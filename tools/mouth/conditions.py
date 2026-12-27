# SPDX-License-Identifier: MIT
"""Speech for tests: speakers that are in no training, as recorded and under conditions of games.

    python -I conditions.py DATA_FOLDER set ...       writes DATA_FOLDER/packs/test-*.npz, choose-*.npz

Sets: test and choose (English), nl sv-SE ja (languages that are in no training), known (other speakers of trained ones).
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from scipy.signal import resample  # noqa: E402

import vary  # noqa: E402
from data import held_out  # noqa: E402
from pack import Pack, Speech  # noqa: E402


ROOMS = {}


def child(x, rng, by=1.35):
    return vary.stretch(resample(x, int(len(x) / by)).astype(np.float32), by * 0.95), 0.95


def deep(x, rng):
    return child(x, rng, 0.84)


def mixed(x, n, quieter):
    return x + n * np.sqrt((x**2).mean() / ((n**2).mean() + 1e-12)) * 10 ** (-quieter / 20)


def street(x, rng):
    rooms = list(ROOMS.values())  # Rooms that are in no training.
    r = rooms[rng.integers(len(rooms))].astype(np.float32)
    at = rng.integers(0, len(r) - len(x))
    return mixed(x, r[at : at + len(x)], 12), 1


def music(x, rng):
    return mixed(x, vary.music(len(x), rng), 12), 1


def echo(x, rng):
    return vary.room(x, rng), 1


def phone(x, rng):
    return vary.codec(vary.colour(x, rng, 300, 3400), rng), 1


def pressed(x, rng):
    x = vary.press(x, rng)
    return np.tanh(x / np.abs(x).max() * 4), 1


def quiet(x, rng):
    return np.round(x * 0.01 * 32767) / 32767, 1  # 40 dB down, with the hiss of 16 bits.


WAYS = dict(child=child, deep=deep, street=street, music=music, echo=echo, phone=phone, pressed=pressed, quiet=quiet)


def write(folder, out, speech, clips, way):
    pack = Pack()
    for i in clips:
        x, scale = speech.clip(i), 1
        if way:
            x, scale = WAYS[way](x, np.random.default_rng(1000 + i))
            if way != "quiet":
                x = x / (np.abs(x).max() + 1e-9) * 0.7
        pack.add(x, str(speech.who[i]), str(speech.names[i]), [(a * scale, b * scale, p) for a, b, p in speech.phones[i]])
    pack.save(os.path.join(folder, "packs", out + ".npz"))
    print(out, len(pack), "clips", round(pack.seconds() / 60, 1), "minutes", flush=True)


def main(folder, sets):
    ROOMS.update(np.load(os.path.join(folder, "packs", "noise-tests.npz")))
    for name in sets:
        if name in ("test", "choose"):
            pack = "libri-test-clean" if name == "test" else "libri-dev-clean"
            vary.start(folder, pack)
            every = range(len(vary.speech))
            write(folder, name + "-plain", vary.speech, every, None)
            for way in WAYS:
                write(folder, f"{name}-{way}", vary.speech, list(every)[:: 3 if name == "test" else 5], way)
        elif name == "known":
            for language in "es fr it pl ru tr pt hi cs hu".split():
                speech = Speech(os.path.join(folder, "packs", f"cv-{language}.npz"))
                write(folder, "known-" + language, speech, [i for i in range(len(speech)) if held_out(speech.who[i])][:40], None)
        else:
            speech = Speech(os.path.join(folder, "packs", f"cv-{name}.npz"))
            write(folder, "test-" + name, speech, range(min(len(speech), 200)), None)


main(sys.argv[1], sys.argv[2:])
