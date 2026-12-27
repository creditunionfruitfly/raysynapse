# SPDX-License-Identifier: MIT
"""Files that are cut right where the first word starts, as games have them. In the first 0.3 s of the voice: how often the
mouth stays shut although somebody speaks, and how often the group of shapes is right. Beside the same with the quiet that
the recording had before.

    python -I tight.py DATA_FOLDER RUN set ...
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from judge import ours  # noqa: E402
from pack import Speech  # noqa: E402
from shapes import GROUP, STEP, Truth  # noqa: E402


def main(folder, run, *sets):
    for name in sets:
        speech, found = Speech(os.path.join(folder, "packs", name + ".npz")), {"with quiet before": [], "cut tight": []}
        for i in range(len(speech)):
            x = speech.clip(i)
            hard = Truth(speech.phones[i], str(speech.who[i]).split(":")[0], len(x) / 16000).hard()
            at = int(np.argmax(hard > 0))
            want = hard[at : at + 15]
            for how, p in zip(found, (next(ours(run, [x]))[at : at + 15], next(ours(run, [x[at * int(16000 * STEP) :]]))[:15])):
                n = min(len(p), len(want))
                ok = want[:n] > 0
                found[how] += zip(p[:n][ok].argmax(1) == 0, GROUP[p[:n][ok].argmax(1)] == GROUP[want[:n][ok]])
        for how, rows in found.items():
            shut, right = np.mean(rows, 0)
            print(f"{name}, {how}: shut {100 * shut:.1f}%, right {100 * right:.1f}% of {len(rows)} steps", flush=True)


if __name__ == "__main__":
    main(*sys.argv[1:])
