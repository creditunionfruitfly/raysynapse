# SPDX-License-Identifier: MIT
"""How good a mouth is: groups a player tells apart, closed lips and their time, opening, calm. Works on the shapes of any
recogniser, 50 a second."""
import numpy as np

from shapes import AT, GROUP, GROUPS, STEP

# How far the mouth is open in each shape, to compare two mouths as one curve.
OPEN = np.array([0, 0, 0.1, 0.2, 0.2, 0.25, 0.2, 0.1, 0.2, 0.25, 1, 0.6, 0.35, 0.7, 0.35])


def runs(on):
    """[(first, last + 1)] of where it is true."""
    edge = np.flatnonzero(np.diff(np.concatenate([[0], on.astype(int), [0]])))
    return list(zip(edge[::2], edge[1::2]))


def crossing(p, i):
    """The time where p passes a half between step i - 1 and i."""
    if i <= 0 or i >= len(p):
        return i * STEP
    a, b = p[i - 1] - 0.5, p[i] - 0.5
    return (i - 1 + (a / (a - b) if a != b else 1)) * STEP


class Score:
    def __init__(self):
        self.table = np.zeros((7, 7))
        self.fine = [0, 0]
        self.closed = {k: dict(all=0, hit=0, depth=[], start=[], end=[], false=0) for k in ("PP", "FF")}
        self.time = self.flips = self.true_flips = self.blips = 0
        self.pause, self.pause_open, self.r, self.lag = [], [], [], []

    def add(self, p, truth):
        """p: steps x 15. truth: shapes.Truth of the clip."""
        hard = truth.hard()
        soft, known = truth.shapes()
        n = min(len(p), len(hard))
        p, hard, soft, known = p[:n], hard[:n], soft[:n], known[:n]
        ok = hard >= 0
        mine = np.stack([p[:, GROUP == g].sum(1) for g in range(7)], 1)
        np.add.at(self.table, (GROUP[hard[ok]], mine[ok].argmax(1)), 1)
        self.fine[0] += (p[ok].argmax(1) == hard[ok]).sum()
        self.fine[1] += ok.sum()
        self.time += n * STEP
        best = mine.argmax(1)
        r = GROUP[np.where(hard < 0, 0, hard)]
        self.flips += (np.diff(best)[ok[1:]] != 0).sum()
        self.true_flips += (np.diff(r)[ok[1:] & ok[:-1]] != 0).sum()
        change = np.flatnonzero(np.diff(best)) + 1
        self.blips += (np.diff(change) == 1).sum()  # A shape that is there for a single step.
        for name, c in self.closed.items():
            q = p[:, AT[name]]
            near = np.zeros(n, bool)
            for a, b, s, _ in truth.runs:
                if isinstance(s, str):
                    if s == "skip":
                        near[max(0, int(a / STEP) - 4) : int(b / STEP) + 5] = True
                    continue
                if s[0][AT[name]] < 0.5:
                    continue
                i, j = max(0, int(np.ceil((a - 0.04) / STEP))), min(n, int((b + 0.04) / STEP) + 1)
                near[max(0, i - 1) : j + 1] = True
                if s[0][AT[name]] < 0.9 or j <= i:
                    continue
                c["all"] += 1
                top = i + int(q[i:j].argmax())
                c["depth"].append(q[top])
                if q[top] > 0.5:
                    c["hit"] += 1
                    first, last = top, top
                    while first > 0 and q[first - 1] > 0.5:
                        first -= 1
                    while last + 1 < n and q[last + 1] > 0.5:
                        last += 1
                    c["start"].append(crossing(q, first) - a)
                    c["end"].append(crossing(q, last + 1) - b)
            c["false"] += sum(not near[a:b].any() for a, b in runs(q > 0.5))
        opened, real = p @ OPEN, soft @ OPEN
        for a, b in runs(hard == 0):
            a, b = a + (3 if a else 0), b - (3 if b < n else 0)  # Without 60 ms at the edges.
            if b - a > 2:
                self.pause.append(p[a:b, 0])
                self.pause_open.append(opened[a:b])
        if n > 60 and known.mean() > 0.8 and opened.std() > 1e-6:
            cs = [np.corrcoef(opened[10 + d : n - 10 + d], real[10 : n - 10])[0, 1] for d in range(-10, 11)]
            self.r.append(cs[10])
            d = int(np.argmax(cs))
            if 0 < d < 20:  # Between two steps by a parabola.
                y = cs[d - 1 : d + 2]
                self.lag.append((d - 10 + 0.5 * (y[0] - y[2]) / (y[0] - 2 * y[1] + y[2] - 1e-12)) * STEP)

    def result(self):
        rows = self.table / np.maximum(self.table.sum(1, keepdims=True), 1)
        out = dict(frames=self.table.trace() / self.table.sum(), balanced=rows.diagonal()[self.table.sum(1) > 0].mean(), fifteen=self.fine[0] / self.fine[1])
        for name, c in self.closed.items():
            s, e = np.array(c["start"] or [0]) * 1000, np.array(c["end"] or [0]) * 1000
            out[name] = dict(hit=c["hit"] / max(c["all"], 1), depth=float(np.mean(c["depth"] or [0])), false_a_minute=c["false"] / self.time * 60,
                             start=np.median(s), start_off=np.median(abs(s)), start_90=np.percentile(abs(s), 90), end=np.median(e), end_off=np.median(abs(e)),
                             within_40=float(np.mean(abs(s) <= 40)))  # fmt: skip
        quiet, opened = np.concatenate(self.pause or [np.ones(1)]), np.concatenate(self.pause_open or [np.zeros(1)])
        out.update(flips=self.flips / self.time, true_flips=self.true_flips / self.time, blips=self.blips / self.time, pause_shut=(quiet > 0.5).mean(),
                   pause_open=opened.mean(), open_r=np.mean(self.r or [0]), open_lag=np.median(self.lag or [0]) * 1000)  # fmt: skip
        self.rows = rows
        return out

    def line(self):
        r = self.result()
        c = lambda n: f"{n} hit {r[n]['hit']:.2f} false/min {r[n]['false_a_minute']:.1f} start {r[n]['start']:+.0f} off {r[n]['start_off']:.0f}/{r[n]['start_90']:.0f} ms"  # noqa: E731
        return (f"groups {r['frames']:.3f} balanced {r['balanced']:.3f} fifteen {r['fifteen']:.3f} | {c('PP')} | {c('FF')} | flips {r['flips']:.1f} of {r['true_flips']:.1f} "
                f"blips {r['blips']:.2f}/s | pause shut {r['pause_shut']:.3f} open {r['pause_open']:.3f} | r {r['open_r']:.3f} lag {r['open_lag']:+.0f} ms")  # fmt: skip

    def show(self):
        self.result()
        print("  true \\ heard " + "".join(f"{g:>9}" for g in GROUPS))
        for g, row in zip(GROUPS, self.rows):
            print(f"  {g:>12} " + "".join(f"{100 * v:9.1f}" for v in row))
