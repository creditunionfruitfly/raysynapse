# SPDX-License-Identifier: MIT
"""Makes changed copies of the speech, as games have it, and keeps what the network hears of them.

    python -I vary.py DATA_FOLDER pack copies [first copy]

Voice size and pitch, speed, whisper, rooms, colour, narrow band, noise, music, other voices, compressors, codecs, volume.
Copy 0 is the sound as it is.
"""
import copy
import io
import multiprocessing as mp
import os
import sys
import zlib

import numpy as np
import soundfile as sf
from scipy.ndimage import maximum_filter1d
from scipy.signal import fftconvolve, lfilter, resample

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from listen import loud  # noqa: E402
from pack import Speech  # noqa: E402
from shapes import Truth  # noqa: E402

RATE = 16000


def waves(x, change, size=512, hop=128):
    """Short pieces of the sound as spectra, changed and put together again."""
    window = np.hanning(size + 1)[:-1].astype(np.float32)
    padded = np.concatenate([np.zeros(size, np.float32), x, np.zeros(2 * size, np.float32)])
    cut = np.lib.stride_tricks.sliding_window_view(padded, size)[::hop]
    parts = np.fft.irfft(change(np.fft.rfft(cut * window)), size).astype(np.float32) * window
    out, count = np.zeros(len(padded), np.float32), len(parts)
    for k in range(size // hop):  # Pieces that do not overlap go in at once.
        some = parts[k::4]
        out[k * hop : k * hop + some.size] += some.reshape(-1)
    return out[size : size + len(x)] / 1.5


def envelope(spectra, keep):
    """Smooth ln of the spectrum: the throat without the voice."""
    ln = np.log(np.abs(spectra) + 1e-5)
    parts = np.fft.irfft(ln, axis=1)
    parts[:, keep : parts.shape[1] - keep + 1] = 0
    return np.fft.rfft(parts, axis=1).real


def throat(x, size, keep):
    def change(s):
        ln = envelope(s, keep)
        bins = np.arange(s.shape[1])
        at = np.minimum(bins / size, bins[-1])
        low = at.astype(int)
        high = np.minimum(low + 1, bins[-1])
        moved = ln[:, low] * (1 - (at - low)) + ln[:, high] * (at - low)
        return s * np.exp(np.clip(moved - ln, -4, 4))

    return waves(x, change)


def whisper(x, rng):
    def change(s):
        noise = rng.normal(size=s.shape) + 1j * rng.normal(size=s.shape)
        tilt = np.linspace(-1.5, 0.5, s.shape[1])  # Less of the lowest tones than a voice.
        return noise * np.exp(envelope(s, 24) + tilt)

    return waves(x, change)


def stretch(x, by):
    """Other speed, same pitch: pieces of 32 ms are laid where they fit best."""
    size, hop, look = 512, 256, 128
    window = np.hanning(size + 1)[:-1].astype(np.float32)
    count = int(len(x) * by) // hop + 1
    padded = np.concatenate([np.zeros(size, np.float32), x, np.zeros(size * 4, np.float32)])
    out = np.zeros(count * hop + size, np.float32)
    at = size - hop
    for i in range(count):
        want = int(i * hop / by) + size - hop
        if i:
            follow = padded[at + hop : at + hop + size]
            around = padded[want - look : want + look + size]
            if len(around) < 2 * look + size:
                break
            fit = np.correlate(around, follow, "valid")
            at = want - look + int(fit.argmax())
        else:
            at = want
        out[i * hop : i * hop + size] += padded[at : at + size] * window
    return out[hop : hop + int(len(x) * by)]


def room(x, rng):
    long = rng.uniform(0.12, 0.9)
    count = int(long * RATE)
    tail = rng.normal(size=count).astype(np.float32) * np.exp(-6.9 * np.arange(count) / count)
    first = int(rng.uniform(0.002, 0.02) * RATE)
    tail[:first] = 0
    for _ in range(rng.integers(3, 9)):  # Walls close by.
        tail[min(count - 1, first + int(rng.exponential(0.008) * RATE))] += rng.normal() * 6
    tail = lfilter([1 - (a := rng.uniform(0, 0.7))], [1, -a], tail)
    tail *= 10 ** (-rng.uniform(-3, 15) / 20) / np.sqrt((tail**2).sum())
    tail[0] = 1
    return fftconvolve(x, tail.astype(np.float32))[: len(x)].astype(np.float32)


def colour(x, rng, low=0.0, high=8000.0):
    hertz = np.arange(33) * 250.0
    curve = np.interp(np.log2(hertz + 60), np.linspace(5.9, 13, 9), rng.normal(size=9) * rng.uniform(0, 5))  # dB
    size = len(x) + 512
    at = np.fft.rfftfreq(size, 1 / RATE)
    gain = 10 ** (np.interp(at, hertz, curve) / 20)
    if low:
        gain *= 1 / (1 + (low / np.maximum(at, 1)) ** 6)
    if high < 8000:
        gain *= 1 / (1 + (at / high) ** 24)
    return np.fft.irfft(np.fft.rfft(x, size) * gain, size)[: len(x)].astype(np.float32)


def music(length, rng):
    """Chords, a tune and drums. Nothing recorded."""
    out, beat = np.zeros(length + RATE, np.float32), int(RATE * rng.uniform(0.2, 0.5))
    base, scale = rng.uniform(80, 220), np.array([0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17, 19])
    parts, fall, drums = rng.integers(3, 12), rng.uniform(0.5, 6), rng.uniform(0, 1)
    for start in range(0, length, beat):
        notes = [rng.choice(scale) + 12 * rng.integers(0, 3)] if rng.random() < 0.8 else []
        if start // beat % 4 == 0:
            root = rng.integers(0, 5)
            notes += [scale[root], scale[root + 2], scale[root + 4]]
        hold = int(beat * rng.uniform(1, 4))
        t = np.arange(hold) / RATE
        for n in notes:
            hertz = base * 2 ** (n / 12)
            shape = np.minimum(t / 0.01, 1) * np.exp(-fall * t) * np.minimum((t[-1] - t) / 0.01, 1)
            tone = sum(np.sin(2 * np.pi * hertz * k * t + rng.uniform(0, 6)) / k for k in range(1, parts) if hertz * k < 7500)
            out[start : start + hold][: len(out) - start] += (tone * shape * rng.uniform(0.3, 1))[: len(out) - start].astype(np.float32)
        if rng.random() < drums:
            hit = rng.normal(size=beat).astype(np.float32) * np.exp(-np.arange(beat) / RATE * rng.uniform(10, 60))
            out[start : start + beat] += lfilter([1 - (a := rng.uniform(-0.6, 0.95))], [1, -a], hit) * rng.uniform(0.5, 3)
    return out[:length]


def noise(length, rng, others, rooms):
    kind = rng.random()
    if kind < 0.3 or (kind < 0.65 and not rooms):  # Hiss to rumble.
        hertz = np.fft.rfftfreq(length, 1 / RATE)
        spectrum = (rng.normal(size=len(hertz)) + 1j * rng.normal(size=len(hertz))) / np.maximum(hertz, 40) ** rng.uniform(0, 1.2)
        return np.fft.irfft(spectrum, length).astype(np.float32), 0.0
    if kind < 0.65:
        r = rooms[rng.integers(len(rooms))]
        at = rng.integers(0, len(r) - length)
        return r[at : at + length].astype(np.float32), 0.0
    if kind < 0.8:  # Other people. Never as loud as the voice.
        out = np.zeros(length, np.float32)
        for _ in range(rng.integers(3, 9)):
            o = others(rng)
            out += np.resize(np.roll(o, rng.integers(len(o))), length) * rng.uniform(0.3, 1)
        return out, 6.0
    return music(length, rng), 2.0


def press(x, rng):
    """A compressor."""
    level = np.sqrt(lfilter([0.01], [1, -0.99], maximum_filter1d(x, 160) ** 2) + 1e-9)
    ratio, top = rng.uniform(0.3, 0.8), level.max()
    return (x * np.maximum(level / top, 10 ** -rng.uniform(1, 2)) ** -ratio).astype(np.float32)


def codec(x, rng):
    file, kind = io.BytesIO(), rng.random()
    quality = rng.uniform(0.6, 1.0)  # Of libsndfile: 1 is the smallest file.
    peak = np.abs(x).max() + 1e-9
    if kind < 0.5:
        sf.write(file, x / peak * 0.8, RATE, format="OGG", subtype="VORBIS", compression_level=quality)
    else:
        sf.write(file, x / peak * 0.8, RATE, format="OGG", subtype="OPUS", compression_level=quality)
    file.seek(0)
    out = sf.read(file, dtype="float32")[0]
    return np.resize(out, len(x)) if len(out) >= len(x) else np.pad(out, (0, len(x) - len(out)))


def cut(x, truth, rng):
    """Long vowels, as in a shout, and pauses in the middle of a sentence. An editor or a noise gate makes them silent."""
    long, pauses, gate = (rng.uniform(0.05, 0.4) if rng.random() < 0.2 else 0), (rng.uniform(0.02, 0.15) if rng.random() < 0.25 else 0), rng.random() < 0.3
    if not (long or pauses or gate):
        return x, truth
    parts, runs, now = [], [], 0.0

    def add(sound, shape, phone):
        nonlocal now
        fade = min(48, len(sound) // 4)
        if fade and shape != "silence":
            sound = sound.copy()
            sound[:fade] *= np.linspace(0.3, 1, fade, dtype=np.float32)
            sound[-fade:] *= np.linspace(1, 0.3, fade, dtype=np.float32)
        parts.append(sound)
        if runs and isinstance(shape, str) and isinstance(runs[-1][2], str) and shape == runs[-1][2]:
            runs[-1][1] = now + len(sound) / RATE
        else:
            runs.append([now, now + len(sound) / RATE, shape, phone])
        now += len(sound) / RATE

    def pause():
        length = int(rng.choice([rng.uniform(0.1, 0.3), rng.uniform(0.2, 1)]) * RATE)
        add(np.zeros(length, np.float32) if rng.random() < 0.6 else (rng.normal(size=length) * 10 ** -rng.uniform(2.5, 5)).astype(np.float32), "silence", "")

    for a, b, shape, phone in truth.runs:
        sound = x[int(a * RATE) : int(b * RATE)]
        if len(sound) < 32:
            continue
        vowel = not isinstance(shape, str) and shape[0][10:].sum() > 0.9
        if vowel and len(sound) > 1000 and rng.random() < long:
            sound = stretch(sound, rng.uniform(1.5, 5))
        if gate and isinstance(shape, str) and shape == "silence" and len(sound) > 1600:
            sound = np.concatenate([sound[:320] * np.linspace(1, 0, 320, dtype=np.float32), np.zeros(len(sound) - 480, np.float32), sound[-160:]])
        if vowel and rng.random() < pauses:  # In the middle of a vowel too.
            at = int(len(sound) * rng.uniform(0.3, 0.7))
            add(sound[:at], shape, phone), pause(), add(sound[at:], shape, phone)
        else:
            add(sound, shape, phone)
            if rng.random() < pauses:
                pause()
    other = copy.copy(truth)
    other.runs, other.length = runs, now
    return np.concatenate(parts), other


def vary(x, truth, rng, others, rooms):
    """The changed sound, and what the mouth does in it."""
    x, truth = cut(x, truth, rng)
    speed = 1.0
    if rng.random() < 0.6:
        pitch = 2 ** rng.uniform(-0.3, 0.45)  # A smaller head sounds higher, in voice and throat.
        x = resample(x, int(len(x) / pitch)).astype(np.float32)
        speed /= pitch
    if rng.random() < 0.35:
        x = throat(x, rng.uniform(0.84, 1.2), int(rng.integers(20, 36)))
    if rng.random() < 0.4 or not 0.8 < speed < 1.25:
        by = rng.uniform(0.78, 1.25) / speed
        x = stretch(x, by)
        speed *= by
    if rng.random() < 0.05:
        x = whisper(x, rng)
    shapes, known = truth.shapes(speed)
    # Quiet before and after, often none.
    before, after = (int(max(0, rng.uniform(-0.6, 1.2)) * 50) for _ in range(2))
    quiet = np.zeros((1, 15), np.float32)
    quiet[0, 0] = 1
    shapes = np.concatenate([np.repeat(quiet, before, 0), shapes, np.repeat(quiet, after, 0)])
    known = np.concatenate([np.ones(before), known, np.ones(after)])
    x = np.concatenate([np.zeros(before * 320, np.float32), x, np.zeros(after * 320, np.float32)])
    if rng.random() < 0.35:
        x = room(x, rng)
    band = rng.random()
    low, high = (rng.uniform(150, 400), rng.uniform(3000, 3900)) if band < 0.1 else (0, rng.uniform(3500, 7500)) if band < 0.25 else (rng.uniform(0, 250), 8000)
    late = rng.random() < 0.5  # The narrow band is of the microphone, or of the line that also has the noise.
    if not late:
        x = colour(x, rng, low, high)
    speech = np.sqrt((x**2).mean() + 1e-12)
    if rng.random() < 0.6:
        n, least = noise(len(x), rng, others, rooms)
        x = x + n * speech / np.sqrt((n**2).mean() + 1e-12) * 10 ** (-(least + rng.uniform(0, 1) ** 0.7 * 40) / 20)
    if late:
        x = colour(x, rng, low, high)
    if rng.random() < 0.3:
        x = press(x, rng)
    if rng.random() < 0.08:
        x = np.tanh(x / np.abs(x).max() * rng.uniform(2, 8))
    if rng.random() < 0.25:
        x = codec(x, rng)
    x = x / (np.abs(x).max() + 1e-9) * 10 ** (-rng.uniform(0, 36) / 20)
    return np.round(x * 32767).astype(np.float32) / 32768, shapes, known


def nothing(length, rng, others, rooms):
    """No voice: the mouth stays shut."""
    n = music(length, rng) if rng.random() < 0.4 else noise(length, rng, others, rooms)[0]
    x = n / (np.abs(n).max() + 1e-9) * 10 ** (-rng.uniform(0, 50) / 20)
    return np.round(x * 32767).astype(np.float32) / 32768


speech = rooms = None


def work(job):
    index, copy = job
    rng = np.random.default_rng(zlib.crc32(f"{speech.names[index]} {copy}".encode()))
    x = speech.clip(index)
    truth = Truth(speech.phones[index], str(speech.who[index]).split(":")[0], len(x) / RATE)
    if copy:
        others = lambda rng: speech.clip(rng.integers(len(speech)))  # noqa: E731
        x, shapes, known = vary(x, truth, rng, others, rooms)
        if index % 25 == copy:
            y = nothing(6 * RATE, rng, others, rooms)
            quiet = np.zeros((300, 15), np.float32)
            quiet[:, 0] = 1
            x, shapes, known = np.concatenate([x[: len(x) // 320 * 320], y]), np.concatenate([shapes[: len(x) // 320], quiet]), np.concatenate([known[: len(x) // 320], np.ones(300)])
    else:
        shapes, known = truth.shapes()
    steps = min(len(x) // 320, len(shapes))
    level = loud(x)[: steps * 2]
    return np.clip((level + 28) * 7.5, 0, 255).round().astype(np.uint8), (shapes[:steps] * 255).round().astype(np.uint8), known[:steps] > 0


def start(folder, name):
    global speech, rooms
    speech = Speech(os.path.join(folder, "packs", name + ".npz"))
    path = os.path.join(folder, "packs", "noise.npz")
    rooms = list(np.load(path).values()) if os.path.exists(path) else []


def main(folder, name, copies, first=0):
    start(folder, name)
    os.makedirs(os.path.join(folder, "heard"), exist_ok=True)
    with mp.Pool(4, start, (folder, name)) as pool:
        for copy in range(int(first), int(first) + int(copies)):
            made = pool.map(work, [(i, copy) for i in range(len(speech))], chunksize=8)
            np.savez(os.path.join(folder, "heard", f"{name}.{copy}.npz"), level=np.concatenate([m[0] for m in made]), shapes=np.concatenate([m[1] for m in made]),
                     known=np.concatenate([m[2] for m in made]), steps=np.array([len(m[1]) for m in made]), who=speech.who)  # fmt: skip
            print(name, copy, sum(len(m[1]) for m in made) / 3000, "minutes", flush=True)


if __name__ == "__main__":
    main(*sys.argv[1:])
