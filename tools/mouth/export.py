# SPDX-License-Identifier: MIT
"""Writes the network as mouth-weights.inc.

    python -I export.py NET.pt mouth-weights.inc [PP,FF,sil]

PP,FF,sil: a push towards closed lips, lip on teeth and a mouth at rest, added before the shares are made. lean.py shows what it does.
"""
import hashlib
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import torch  # noqa: E402

from listen import BANDS, HIGH, LOW  # noqa: E402
from net import AHEAD, Mouth, top  # noqa: E402

OFFSET = 1 / 1024


def table(net):
    """[(bytes of the weights by input and then output, scale, offset)] of every layer in the order they run."""
    rows = []

    def add(layer, norm=None, along=False):
        w, bits = layer.parametrizations.weight.original.detach(), layer.parametrizations.weight[0].bits
        most = 2 ** (bits - 1) - 1
        unit = top(w, bits) / most
        whole = torch.round(w / unit.view(-1, *[1] * (w.dim() - 1))).clamp(-most, most).numpy().astype(int)
        if norm:
            gain = norm.weight / torch.sqrt(norm.running_var + norm.eps)
            offset = norm.bias - norm.running_mean * gain
        else:
            gain, offset = torch.ones(len(unit)), layer.bias
        # [out, in, ...] to: input channel fastest inside of a place, and all outputs of one input together.
        if whole.ndim == 4:
            whole = whole.transpose(0, 2, 3, 1)
        if along:
            whole = whole[:, 0]
        flat = whole.reshape(len(whole), -1).T.reshape(-1)
        packed = flat & 255 if bits == 8 else (flat[::2] & 15) | (flat[1::2] & 15) << 4
        rows.append((packed, (unit * gain).detach().numpy().astype(float), offset.detach().numpy().astype(float)))

    add(net.c1, net.b1), add(net.c2, net.b2), add(net.join, net.b3)
    for b in net.blocks:
        add(b.long, b.n1, True), add(b.mix, b.n2)
    add(net.out)
    return rows


def lines(values, width=140):
    out, line = [], "    "
    for v in values:
        if len(line) + len(str(v)) + 1 > width:
            out.append(line)
            line = "    "
        line += f"{v},"
    return "\n".join([*out, line])


def main(source, target, push="0,0,0"):
    kept = torch.load(source, weights_only=True)
    net = Mouth(**kept["options"]["net"])
    net.load_state_dict(kept["net"])
    net.eval()
    with torch.no_grad():
        lips, teeth, rest = map(float, push.split(","))
        net.out.bias[:3] += torch.tensor([rest, lips, teeth])
    rows = table(net)
    weights = np.concatenate([r[0] for r in rows])
    scale, offset = (np.concatenate([r[i] for r in rows]) for i in (1, 2))
    unit = np.abs(scale).max() / 32767
    s, o = np.round(scale / unit).astype(int), np.round(offset / OFFSET).astype(int)
    assert np.abs(o).max() < 32768
    size = len(weights) + 2 * len(s) + 2 * len(o)
    first, second, width = net.c1.out_channels, net.c2.out_channels, net.join.out_channels
    blocks = ", ".join(f"{{{b.long.kernel_size[0]}, {b.long.dilation[0]}}}" for b in net.blocks)
    with open(target, "w") as f:
        f.write(f"""// Made by tools/mouth/export.py from LibriSpeech, Common Voice and DEMAND, see tools/mouth/README.md. Do not edit. {size} bytes.
constexpr unsigned BANDS = {BANDS}, AHEAD = {AHEAD}; // AHEAD: frames of 10 ms that a shape waits for.
constexpr double LOW = {LOW:g}, HIGH = {HIGH:g}; // Hertz.
constexpr unsigned FIRST = {first}, SECOND = {second}, WIDTH = {width}, BITS = {kept['options']['net'].get('bits', 8)};
struct Block {{
    unsigned taps, apart;
}};
constexpr Block blocks[]{{{blocks}}};
constexpr float SCALE = {unit:.9g}f, OFFSET = {OFFSET:.9g}f;
constexpr std::uint8_t weights[]{{
{lines(weights)}
}};
constexpr std::int16_t scales[]{{
{lines(s)}
}};
constexpr std::int16_t offsets[]{{
{lines(o)}
}};
""")
    print(target, size, "bytes, SHA-256 of the numbers", hashlib.sha256(weights.astype(np.uint8).tobytes() + s.astype("<i2").tobytes() + o.astype("<i2").tobytes()).hexdigest(),
          "smallest scale", np.abs(s).min())  # fmt: skip


if __name__ == "__main__":
    main(*sys.argv[1:])
