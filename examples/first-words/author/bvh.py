# SPDX-License-Identifier: MIT
# Reads a BVH file: where every joint is and how it is turned in the world, in every frame. Y is up.
import numpy as np


def turn(axis, degrees):
    a = np.radians(np.asarray(degrees, float))
    c, s, o, z = np.cos(a), np.sin(a), np.ones_like(a), np.zeros_like(a)
    rows = {"X": (o, z, z, z, c, -s, z, s, c), "Y": (c, z, s, z, o, z, -s, z, c), "Z": (c, -s, z, s, c, z, z, z, o)}[axis]
    return np.stack(rows, -1).reshape(a.shape + (3, 3))


class Take:
    def __init__(self, path):
        head, _, body = open(path, encoding="latin1").read().partition("MOTION")
        words, names, parents, offsets, channels, stack, ends = head.split(), [], [], [], [], [], {}
        i = 0
        while i < len(words):
            w = words[i]
            if w in ("ROOT", "JOINT"):
                names.append(words[i + 1]), parents.append(stack[-1] if stack else -1), channels.append([])
                stack.append(len(names) - 1)
                i += 2
            elif w == "End":
                stack.append(-2 - stack[-1])
                i += 2
            elif w == "OFFSET":
                v = np.array([float(x) for x in words[i + 1:i + 4]])
                if stack[-1] <= -2:
                    ends[-2 - stack[-1]] = v
                else:
                    offsets.append(v)
                i += 4
            elif w == "CHANNELS":
                n = int(words[i + 1])
                channels[stack[-1]] = words[i + 2:i + 2 + n]
                i += 2 + n
            else:
                if w == "}":
                    stack.pop()
                i += 1
        lines = body.strip().splitlines()
        self.fps = round(1 / float(lines[1].split(":")[1]))
        data = np.array([[float(x) for x in line.split()] for line in lines[2:] if line.strip()])
        self.names, self.parents, self.offsets, self.ends = names, parents, np.array(offsets), ends
        frames, column = len(data), 0
        self.turned, self.at = np.zeros((frames, len(names), 3, 3)), np.zeros((frames, len(names), 3))
        for j, axes in enumerate(channels):
            own, move = np.repeat(np.eye(3)[None], frames, 0), np.repeat(self.offsets[j][None], frames, 0)
            for c in axes:
                if c.endswith("position"):
                    move[:, "XYZ".index(c[0])] = data[:, column]
                else:
                    own = own @ turn(c[0], data[:, column])
                column += 1
            p = parents[j]
            self.turned[:, j] = own if p < 0 else self.turned[:, p] @ own
            self.at[:, j] = move if p < 0 else self.at[:, p] + np.einsum("fij,fj->fi", self.turned[:, p], move)

    def __getitem__(self, name):
        return self.names.index(name)
