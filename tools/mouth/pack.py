# SPDX-License-Identifier: MIT
"""Speech at 16 kHz in one array, with who speaks and the phonemes of each clip."""
import re

import numpy as np

SPACE = re.compile(r'xmin = ([\d.]+)\s+xmax = ([\d.]+)\s+text = "(.*?)"\s*$', re.M)


def text_grid(text):
    """[(from, to, phoneme)] in seconds, of the tier named phones."""
    for tier in re.split(r"item \[\d+\]:", text)[1:]:
        name = re.search(r'name = "(.*?)"', tier)
        if name and name[1].endswith("phones"):
            return [(float(a), float(b), p) for a, b, p in SPACE.findall(tier)]
    return []


class Pack:
    def __init__(self):
        self.sound, self.who, self.names, self.phones = [], [], [], []

    def __len__(self):
        return len(self.sound)

    def seconds(self):
        return sum(map(len, self.sound)) / 16000

    def add(self, sound, who, name, phones):
        self.sound.append((np.clip(sound, -1, 1) * 32767).astype(np.int16))
        self.who.append(who)
        self.names.append(name)
        self.phones.append(phones)

    def save(self, path):
        starts = np.cumsum([0] + [len(s) for s in self.sound])
        clip = np.concatenate([np.full(len(p), i) for i, p in enumerate(self.phones)])
        rows = [q for p in self.phones for q in p]
        np.savez(path, sound=np.concatenate(self.sound), starts=starts, who=np.array(self.who), names=np.array(self.names), clip=clip,
                 begin=np.array([r[0] for r in rows]), end=np.array([r[1] for r in rows]), phone=np.array([r[2] for r in rows]))


class Speech:
    """What save() wrote."""

    def __init__(self, path):
        f = np.load(path, allow_pickle=False)
        self.sound, self.starts, self.who, self.names = f["sound"], f["starts"], f["who"], f["names"]
        first = np.searchsorted(f["clip"], np.arange(len(self.who) + 1))
        begin, end, phone = f["begin"], f["end"], f["phone"]
        self.phones = [list(zip(begin[a:b], end[a:b], phone[a:b])) for a, b in zip(first[:-1], first[1:])]

    def __len__(self):
        return len(self.who)

    def clip(self, i):
        return self.sound[self.starts[i] : self.starts[i + 1]].astype(np.float32) / 32768
