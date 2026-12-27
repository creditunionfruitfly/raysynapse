# SPDX-License-Identifier: MIT
"""The network. Everything in it looks back only, so it can run on a stream. The mouth of a moment is asked for
AHEAD frames of 10 ms later."""

import torch
from torch import nn
from torch.nn import functional as F

from listen import BANDS

AHEAD = 8


def top(w, bits):
    """The largest weight of each output that 8 or 4 bits can say. With 4 bits a few large ones are cut."""
    flat = w.abs().flatten(1)
    return (flat.amax(1) if bits == 8 else flat.mean(1) * 5.3).clamp_min(1e-8)


class Round(torch.autograd.Function):
    @staticmethod
    def forward(ctx, w, bits):
        most = 2 ** (bits - 1) - 1
        unit = (top(w, bits) / most).view(-1, *[1] * (w.dim() - 1))
        return torch.round(w / unit).clamp(-most, most) * unit

    @staticmethod
    def backward(ctx, g):
        return g, None


class Few(nn.Module):
    """Weights as the table has them: 8 or 4 bits and a scale for each output."""

    def __init__(self, bits):
        super().__init__()
        self.bits = bits

    def forward(self, w):
        return Round.apply(w, self.bits)


def eight(layer, bits=8):
    nn.utils.parametrize.register_parametrization(layer, "weight", Few(bits))
    return layer


class Block(nn.Module):
    """Every channel looks along time by itself, then the channels mix."""

    def __init__(self, width, kernel, apart, bits=8):
        super().__init__()
        self.back = (kernel - 1) * apart
        self.long = eight(nn.Conv1d(width, width, kernel, dilation=apart, groups=width, bias=False))
        self.n1 = nn.BatchNorm1d(width)
        self.mix = eight(nn.Conv1d(width, width, 1, bias=False), bits)
        self.n2 = nn.BatchNorm1d(width)

    def forward(self, x):
        y = F.relu(self.n1(self.long(F.pad(x, (self.back, 0)))))
        return x + self.n2(self.mix(y))


class Mouth(nn.Module):
    def __init__(self, width=64, first=8, second=16, blocks=((5, 1), (5, 2), (5, 4), (5, 8)), bits=8, drop=0.05):
        super().__init__()
        self.c1 = eight(nn.Conv2d(1, first, (5, 3), stride=(2, 1), padding=(2, 0), bias=False))
        self.b1 = nn.BatchNorm2d(first)
        self.c2 = eight(nn.Conv2d(first, second, (3, 3), stride=(2, 2), padding=(1, 0), bias=False))
        self.b2 = nn.BatchNorm2d(second)
        rows = ((BANDS + 1) // 2 + 1) // 2
        self.join = eight(nn.Conv1d(second * rows + 2, width, 1, bias=False), bits)
        self.b3 = nn.BatchNorm1d(width)
        self.blocks = nn.ModuleList(Block(width, k, d, bits) for k, d in blocks)
        self.drop = nn.Dropout(drop)
        self.out = eight(nn.Conv1d(width, 15, 1))

    def forward(self, x):
        """x: batch x frames x (BANDS + 2), an even number of frames. Gives batch x frames / 2 x 15, before the softmax.
        Number m knows the frames up to 2m, and is the mouth of step m - AHEAD / 2."""
        x = F.pad(x, (0, 0, 4, 0)).transpose(1, 2)  # Zeros before the first frame. The first two layers look 4 back.
        bands, more = x[:, None, :BANDS], x[:, BANDS:]
        y = F.relu(self.b1(self.c1(bands)))
        y = F.relu(self.b2(self.c2(y)))
        y = torch.cat([y.transpose(1, 2).flatten(1, 2), more[:, :, 4::2]], 1)  # Row by row.
        y = F.relu(self.b3(self.join(y)))
        for b in self.blocks:
            y = b(y)
        return self.out(self.drop(y)).transpose(1, 2)


def numbers(net):
    """Bytes in the table: the weights, and two for a scale and two for an offset of each output."""
    layers = [m for m in net.modules() if isinstance(m, (nn.Conv1d, nn.Conv2d))]
    return sum(m.weight.numel() * m.parametrizations.weight[0].bits // 8 + 4 * m.weight.shape[0] for m in layers)
