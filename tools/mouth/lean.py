# SPDX-License-Identifier: MIT
"""How a small push towards closed lips, lip on teeth and rest changes the mouth, on the speakers kept to choose with. Lips that
stay open on a p are seen at once. A push that is too large closes them where nothing was said.

    python -I lean.py DATA_FOLDER NET.pt PP,FF,sil PP,FF,sil ...     such as 0,0,0 0.5,0.7,0
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import torch  # noqa: E402

from listen import BANDS, FLOOR, beside, loud  # noqa: E402
from measure import Score  # noqa: E402
from net import AHEAD, Mouth  # noqa: E402
from pack import Speech  # noqa: E402
from shapes import Truth  # noqa: E402


def main(folder, source, *pushes):
    torch.set_num_threads(1)
    kept = torch.load(source, weights_only=True)
    net = Mouth(**kept["options"]["net"])
    net.load_state_dict(kept["net"])
    net.eval()
    for name, every in (("choose-plain", 5), ("choose-street", 2), ("choose-child", 2), ("known-es", 1), ("known-it", 1), ("known-ru", 1)):
        speech, scores = Speech(os.path.join(folder, "packs", name + ".npz")), {p: Score() for p in pushes}
        for i in range(0, len(speech), every):
            x = speech.clip(i)
            steps = int(np.ceil(len(x) / 320))
            level = loud(x)[: steps * 2]
            level = np.concatenate([level, np.full((steps * 2 + AHEAD - len(level), BANDS), np.log(FLOOR), np.float32)])
            with torch.no_grad():
                say = net(torch.from_numpy(beside(level))[None])[0, AHEAD // 2 :].numpy()
            truth = Truth(speech.phones[i], str(speech.who[i]).split(":")[0], len(x) / 16000)
            for push, score in scores.items():
                pp, ff, sil = map(float, push.split(","))
                more = np.zeros(15, np.float32)
                more[:3] = sil, pp, ff
                p = np.exp(say + more)
                p /= p.sum(1, keepdims=True)
                score.add(0.25 * np.concatenate([p[:1], p[:-1]]) + 0.5 * p + 0.25 * np.concatenate([p[1:], p[-1:]]), truth)
        for push, score in scores.items():
            print(f"{name} {push}: {score.line()}", flush=True)


main(*sys.argv[1:])
