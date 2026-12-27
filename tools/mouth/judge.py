# SPDX-License-Identifier: MIT
"""Measures recognisers on speech for tests: ours as built from mouth.cpp, and a mouth that only knows loudness.

    python -I judge.py DATA_FOLDER {ours RUN | loudness} set ...     adds JSON lines to DATA_FOLDER/results.txt
"""
import json
import os
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from measure import Score  # noqa: E402
from pack import Speech  # noqa: E402
from shapes import Truth  # noqa: E402


def ours(run, sounds):
    for x in sounds:
        yield np.frombuffer(subprocess.run([run, "16000", "4096"], input=x.tobytes(), capture_output=True, check=True).stdout, np.float32).reshape(-1, 15)


def loudness(_, sounds):
    """Opens as the voice gets louder, over the 30 dB below the loudest."""
    for x in sounds:
        padded = np.concatenate([np.zeros(320), x, np.zeros(640)])
        level = np.array([(padded[i * 320 : i * 320 + 640] ** 2).mean() for i in range(int(np.ceil(len(x) / 320)))])
        db = 10 * np.log10(level + 1e-10)
        a = np.clip((db - np.percentile(db, 98) + 30) / 30, 0, 1).astype(np.float32)
        out = np.zeros((len(a), 15), np.float32)
        out[:, 0], out[:, 10] = 1 - a, a
        yield out


def main(folder, kind, *words):
    where, sets = (None, words) if kind == "loudness" else (words[0], words[1:])
    with open(os.path.join(folder, "results.txt"), "a") as file:
        for name in sets:
            speech, score = Speech(os.path.join(folder, "packs", name + ".npz")), Score()
            sounds = [speech.clip(i) for i in range(len(speech))]
            for i, p in enumerate({"ours": ours, "loudness": loudness}[kind](where, sounds)):
                score.add(p, Truth(speech.phones[i], str(speech.who[i]).split(":")[0], len(sounds[i]) / 16000))
            print(f"{kind} {name}: {score.line()}", flush=True)
            if name.endswith("plain"):
                score.show()
            r = score.result()
            file.write(json.dumps(dict(kind=kind, set=name, rows=np.round(score.rows, 4).tolist(), **r), default=float) + "\n")


if __name__ == "__main__":
    main(*sys.argv[1:])
