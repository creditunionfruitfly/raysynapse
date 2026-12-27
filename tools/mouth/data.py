# SPDX-License-Identifier: MIT
"""The changed copies as the network takes them."""
import os
import zlib

import numpy as np

from listen import BANDS, FALL, FLOOR, NOTHING, RISE, SLOW
from net import AHEAD


def beside_many(level):
    """listen.beside() for many clips at once: clips x frames x BANDS."""
    whole = level.max(2)
    top, low = np.full(len(level), NOTHING, np.float32), whole[:, 0].copy()
    tops, lows = np.empty(whole.shape, np.float32), np.empty(whole.shape, np.float32)
    for t in range(whole.shape[1]):
        e = whole[:, t]
        low = np.minimum(e, low + RISE)
        top = np.maximum(np.maximum(e, top - np.where(e > low + 2.5, FALL, SLOW)), NOTHING)
        tops[:, t], lows[:, t] = top, low
    out = np.empty((*whole.shape, BANDS + 2), np.float32)
    out[..., :BANDS] = np.maximum(level - tops[..., None], -10) * 0.25 + 1
    out[..., BANDS] = np.minimum(np.diff(tops, axis=1, prepend=tops[:, :1]), 6) * 0.25
    out[..., BANDS + 1] = np.maximum(lows - tops, -10) * 0.25 + 1
    return out


def held_out(who):
    """An eighth of the speakers of every language is never trained on."""
    return zlib.crc32(str(who).encode()) % 8 == 0


class Heard:
    """One file of vary.py: x holds 100 of the network's inputs a second, times 100 in 8 bits. The share `tight` of the
    clips starts right with the first word, or in the middle of one, as files in games do: no quiet tells before it how
    loud the voice is."""

    def __init__(self, folder, name, copy, keep=lambda who: True, tight=0.0):
        f = np.load(os.path.join(folder, "heard", f"{name}.{copy}.npz"))
        steps, who, level, shapes, known = f["steps"], f["who"], f["level"], f["shapes"], f["known"]
        ends = np.cumsum(steps)
        clips = [i for i in range(len(steps)) if keep(who[i])]
        rng, steps, self.tight = np.random.default_rng(zlib.crc32(f"{name}.{copy}".encode())), steps.copy(), []
        for i in clips:
            speaks = np.flatnonzero(shapes[ends[i] - steps[i] : ends[i], 0] < 128)
            speaks = speaks[speaks < steps[i] - 100]  # Two seconds have to be left.
            self.tight.append(len(speaks) > 0 and rng.random() < tight)
            if self.tight[-1]:
                steps[i] -= speaks[0] if rng.random() < 0.7 else rng.choice(speaks)
        xs, ys, ks, starts = [], [], [], [0]
        order = sorted(clips, key=lambda i: steps[i])
        made = {}
        for a in range(0, len(order), 64):
            some = order[a : a + 64]
            longest = max(steps[i] for i in some) * 2 + AHEAD
            batch = np.full((len(some), longest, BANDS), np.log(FLOOR), np.float32)
            for j, i in enumerate(some):
                b = ends[i] * 2
                batch[j, : steps[i] * 2] = level[b - steps[i] * 2 : b].astype(np.float32) / 7.5 - 28
            x = beside_many(np.maximum(batch, np.log(FLOOR)))
            for j, i in enumerate(some):
                made[i] = np.clip(np.round((x[j, : steps[i] * 2 + AHEAD] + 1.5) * 100), 0, 255).astype(np.uint8)
        for i in clips:
            xs.append(made[i]), ys.append(shapes[ends[i] - steps[i] : ends[i]]), ks.append(known[ends[i] - steps[i] : ends[i]])
            starts.append(starts[-1] + int(steps[i]))
        self.x, self.y, self.known, self.starts = xs, ys, ks, starts
