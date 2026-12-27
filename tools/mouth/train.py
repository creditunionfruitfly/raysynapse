# SPDX-License-Identifier: MIT
"""Trains the network on what vary.py made.

    python -I train.py DATA_FOLDER OUT.pt '{"minutes": 9, "copies": 3, ...}' [START.pt]

With "plan": 9500 it makes that many steps in runs of so many minutes: call it again until it says "done".
"""
import copy
import json
import os
import sys
import time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import torch  # noqa: E402
from torch.nn import functional as F  # noqa: E402

from data import Heard, held_out  # noqa: E402
from listen import BANDS, FLOOR, beside, loud  # noqa: E402
from measure import Score  # noqa: E402
from net import AHEAD, Mouth, numbers  # noqa: E402
from pack import Speech  # noqa: E402
from shapes import GROUP, Truth  # noqa: E402

OTHERS = ["cv-" + n for n in "es fr it pl ru tr pt hi cs hu".split()]
ENGLISH = ["libri-dev-other", "libri-test-other", "libri-train-clean-100"]


def judge(net, folder, name, most=120):
    """On speech for tests, by the network as it is here. judge.py does it with mouth.cpp."""
    speech, score = Speech(os.path.join(folder, "packs", name + ".npz")), Score()
    net.eval()
    for i in range(0, len(speech), max(1, len(speech) // most)):
        x = speech.clip(i)
        steps = int(np.ceil(len(x) / 320))
        level = loud(x)[: steps * 2]
        level = np.concatenate([level, np.full((steps * 2 + AHEAD - len(level), BANDS), np.log(FLOOR), np.float32)])
        with torch.no_grad():
            p = torch.softmax(net(torch.from_numpy(beside(level))[None]), 2)[0, AHEAD // 2 :].numpy()
        p = 0.25 * np.concatenate([p[:1], p[:-1]]) + 0.5 * p + 0.25 * np.concatenate([p[1:], p[-1:]])  # As mouth.cpp.
        score.add(p, Truth(speech.phones[i], str(speech.who[i]).split(":")[0], len(x) / 16000))
    return score


def main(folder, out, options="{}", start=None):
    o = dict(minutes=9, copies=3, batch=48, steps=150, rate=3e-3, net={}, seed=1, lips=2.0, silence=0.7, group=1.0, fine=0.6, threads=4, plan=None, tight=0.0)
    o.update(json.loads(options))
    torch.set_num_threads(o["threads"])
    torch.manual_seed(o["seed"])
    rng = np.random.default_rng(o["seed"])
    began, files = time.time(), []
    for name in ENGLISH + OTHERS:
        for turn in range(o["copies"]):
            if os.path.exists(os.path.join(folder, "heard", f"{name}.{turn}.npz")):
                keep = (lambda who: not held_out(who)) if name.startswith("cv") else (lambda who: True)
                files.append((name, Heard(folder, name, turn, keep, o["tight"])))
    clips = [(h, j) for _, h in files for j in range(len(h.x)) if len(h.y[j]) > 60]
    share = np.array([len(h.y[j]) * (1.0 if n.startswith("libri") else 0.8) for n, h in files for j in range(len(h.x)) if len(h.y[j]) > 60], float)
    print(f"{len(files)} files, {sum(h.starts[-1] for _, h in files) / 180000:.1f} hours, read in {time.time() - began:.0f} s", flush=True)
    share /= share.sum()
    net = Mouth(**o["net"])
    if start:
        net.load_state_dict(torch.load(start, weights_only=True)["net"])
    print(sum(p.numel() for p in net.parameters()), "numbers,", numbers(net), "bytes", flush=True)
    mean = copy.deepcopy(net)  # An average of the last few hundred steps, which is better than the last one.
    weights = torch.ones(15)
    weights[1] = weights[2] = o["lips"]
    weights[0] = o["silence"]
    member = F.one_hot(torch.from_numpy(GROUP), 7).float()
    groups = torch.ones(7)
    groups[0], groups[1], groups[2] = o["silence"], o["lips"], o["lips"]
    decay = [p for p in net.parameters() if p.dim() > 1]
    adam = torch.optim.AdamW([{"params": decay, "weight_decay": 0.01}, {"params": [p for p in net.parameters() if p.dim() <= 1], "weight_decay": 0}], o["rate"], betas=(0.9, 0.98))
    steps, began, i, total = o["steps"], time.time(), 0, 0.0
    ahead = AHEAD // 2
    count = o["plan"]
    if count and os.path.exists(out + ".half"):
        half = torch.load(out + ".half", weights_only=True)
        net.load_state_dict(half["net"]), mean.load_state_dict(half["mean"]), adam.load_state_dict(half["adam"])
        i, total = half["i"], half["total"]
        rng = np.random.default_rng(o["seed"] + i)
    while True:
        spent = time.time() - began
        if o["plan"] and spent > o["minutes"] * 60 and i < count:
            torch.save(dict(net=net.state_dict(), mean=mean.state_dict(), adam=adam.state_dict(), i=i, total=total), out + ".half")
            print(i, "of", count, f"loss {total:.4f}", flush=True)
            return
        if count is None and i == 30:  # A plan by the clock: the rate has to know the end.
            count = max(60, int(o["minutes"] * 60 / (spent / 30)))
            print("steps", count, flush=True)
        if count and i >= count:
            break
        turn = i / count if count else 0
        rate = float(o["rate"] * (min(1, (i + 1) / 200) if not start else 1) * (0.5 * (1 + np.cos(np.pi * turn)) * 0.99 + 0.01))
        for g in adam.param_groups:
            g["lr"] = rate
        x, y, k = np.zeros((o["batch"], (steps + ahead) * 2, 30), np.float32), np.zeros((o["batch"], steps, 15), np.float32), np.zeros((o["batch"], steps), np.float32)
        for b, c in enumerate(rng.choice(len(clips), o["batch"], p=share)):
            h, j = clips[c]
            n = len(h.y[j])
            s = 0 if rng.random() < (0.6 if h.tight[j] else 0.25) else int(rng.integers(0, max(1, n - steps + 1)))
            m = min(steps, n - s)
            piece = h.x[j][s * 2 : (s + m + ahead) * 2]
            x[b, : len(piece)] = piece.astype(np.float32) / 100 - 1.5
            y[b, :m], k[b, :m] = h.y[j][s : s + m] / 255.0, h.known[j][s : s + m]
            if s:
                k[b, :10] = 0  # It has not heard what was before.
            if rng.random() < 0.3:  # Some bands are missing.
                a = int(rng.integers(0, 26))
                x[b, :, a : a + int(rng.integers(1, 5))] = -1.5
        net.train()
        say = net(torch.from_numpy(x))[:, ahead:]
        want, known = torch.from_numpy(y), torch.from_numpy(k)
        ln = F.log_softmax(say, 2)
        fine = -(want * weights * ln).sum(2)
        ln_group = torch.log(torch.exp(ln) @ member + 1e-7)
        group = -((want @ member) * groups * ln_group).sum(2)
        loss = ((o["fine"] * fine + o["group"] * group) * known).sum() / known.sum()
        adam.zero_grad()
        loss.backward()
        torch.nn.utils.clip_grad_norm_(net.parameters(), 1.0)
        adam.step()
        with torch.no_grad():
            part = max(0.003, 1 / (1 + i / 8))
            for a, b in zip(mean.state_dict().values(), net.state_dict().values()):
                a.lerp_(b, part) if a.is_floating_point() else a.copy_(b)
        total = loss.item() if not i else 0.98 * total + 0.02 * loss.item()
        i += 1
        if i % 500 == 0:
            print(f"{i} loss {total:.4f} {(time.time() - began):.0f} s", flush=True)
    torch.save(dict(net=mean.state_dict(), options=o), out)
    if os.path.exists(out + ".half"):
        os.remove(out + ".half")
    for name in ("choose-plain", "choose-street", "choose-music", "choose-child", "known-es", "known-pl"):
        print(f"{name} {judge(mean, folder, name).line()}", flush=True)
    print("done", flush=True)


if __name__ == "__main__":
    main(*sys.argv[1:])
