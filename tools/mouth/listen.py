# SPDX-License-Identifier: MIT
"""What the network hears: how loud 28 bands are, 100 times a second, beside how loud the voice is. mouth.cpp does the same."""
import numpy as np

RATE, HOP, WINDOW, SIZE, BANDS = 16000, 160, 400, 512, 28
LOW, HIGH = 80.0, 7200.0
FLOOR = 1e-12  # Power of a band that counts as nothing, for sound up to 1. Below the hiss of 16 bits.


def mel(hertz):
    return 1127 * np.log1p(np.asarray(hertz, float) / 700)


def bands():
    """Triangles, BANDS x bins, each with sum 1."""
    edge = np.linspace(mel(LOW), mel(HIGH), BANDS + 2)
    bins = mel(np.arange(SIZE // 2 + 1) * RATE / SIZE)[None]
    a, b, c = edge[:-2, None], edge[1:-1, None], edge[2:, None]
    tri = np.maximum(0, np.minimum((bins - a) / (b - a), (c - bins) / (c - b)))
    return (tri / tri.sum(1, keepdims=True)).astype(np.float32)


FILTERS = bands()
WAVE = np.hanning(WINDOW + 1)[:-1].astype(np.float32)
WAVE = WAVE / np.sqrt((WAVE**2).sum())


def loud(sound):
    """ln of the power of the bands for frames at 0, 10, 20 ms ... Each looks at 12.5 ms to both sides."""
    frames = int(np.ceil(len(sound) / HOP)) + 1
    padded = np.concatenate([np.zeros(WINDOW // 2, np.float32), sound, np.zeros(WINDOW + HOP, np.float32)])
    cut = np.lib.stride_tricks.sliding_window_view(padded, WINDOW)[::HOP][:frames]
    power = np.abs(np.fft.rfft(cut * WAVE, SIZE)) ** 2
    return np.log(power.astype(np.float32) @ FILTERS.T + FLOOR)


FALL, SLOW, RISE = 0.012, 0.002, 0.01  # In ln of power for a frame: 5, 0.9 and 4 dB a second.
NOTHING = float(np.log(FLOOR)) + 2.0


def beside(level):
    """Bands beside the loudest the voice was lately, and two more numbers: how much that changed, and how far the
    quietest was below it. A change of volume adds the same to everything and falls out."""
    whole = level.max(1)
    top, low = NOTHING, None  # Quiet that lasts is a pause, and a pause does not make the voice quieter.
    tops, lows = np.empty(len(level), np.float32), np.empty(len(level), np.float32)
    for i, e in enumerate(whole):
        low = e if low is None else min(e, low + RISE)
        top = max(e, top - (FALL if e > low + 2.5 else SLOW), NOTHING)
        tops[i], lows[i] = top, low
    moved = np.diff(tops, prepend=tops[:1])
    out = np.empty((len(level), BANDS + 2), np.float32)
    out[:, :BANDS] = np.maximum(level - tops[:, None], -10) * 0.25 + 1
    out[:, BANDS] = np.minimum(moved, 6) * 0.25
    out[:, BANDS + 1] = np.maximum(lows - tops, -10) * 0.25 + 1
    return out


def heard(sound):
    return beside(loud(sound))
