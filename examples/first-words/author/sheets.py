# SPDX-License-Identifier: MIT
"""Contact sheets of the speaker: every shape key, the mixes that matter and the clips.

    python3 sheets.py BLENDER WORK SHEETS [SHEET...]

Sheets: shapes-eyes, shapes-mouth, mixes, sounds, walk, stop, idle, talk, head. Without a name it makes all of them.
"""
import os
import subprocess
import sys

from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from base import SHAPES

blender, work, sheets, *only = sys.argv[1:]
both = lambda n, w: f"{n}Left={w}+{n}Right={w}"
EYES = ("eye", "brow", "cheekSquint")
KEYS = {v: [(n, v, a, f"{n}=1", "") for n in SHAPES if n.startswith(EYES) == (v == "eyes") for a in (0, 45)] for v in ("eyes", "mouth")}
MIXES = {
    "jawOpen .4, mouthSmile .6": "jawOpen=.4+" + both("mouthSmile", .6),
    "mouthFunnel 1, jawOpen .3": "mouthFunnel=1+jawOpen=.3",
    "jawOpen 1, mouthClose 1": "jawOpen=1+mouthClose=1",
    "jawOpen .4, mouthClose .4": "jawOpen=.4+mouthClose=.4",
    "a big smile": both("mouthSmile", 1) + "+" + both("cheekSquint", .8) + "+jawOpen=.12",
    "jawOpen .3, tongueOut 1": "jawOpen=.3+tongueOut=1",
    "eyeBlink 1": both("eyeBlink", 1),
    "eyeBlink .5": both("eyeBlink", .5),
    "eyeBlink 1, mouthSmile 1, cheekSquint 1": both("eyeBlink", 1) + "+" + both("mouthSmile", 1) + "+" + both("cheekSquint", 1)}
SOUNDS = {
    "p b m": "jawOpen=.13+mouthClose=.13+" + both("mouthPress", .35) + "+mouthRollLower=.15+mouthRollUpper=.15",
    "f v": "mouthRollLower=.55+mouthShrugUpper=.35+jawOpen=.03+" + both("mouthUpperUp", .15),
    "th": "jawOpen=.10+tongueOut=.45+" + both("mouthLowerDown", .15),
    "s z": both("mouthLowerDown", .45) + "+" + both("mouthUpperUp", .15) + "+" + both("mouthSmile", .2),
    "sh ch": "mouthFunnel=.5+" + both("mouthLowerDown", .35) + "+jawOpen=.03",
    "a": "jawOpen=.42", "e": "jawOpen=.18+" + both("mouthSmile", .3) + "+" + both("mouthLowerDown", .2),
    "i": both("mouthStretch", .4) + "+" + both("mouthSmile", .25) + "+jawOpen=.06+" + both("mouthLowerDown", .25),
    "o": "mouthFunnel=.45+mouthPucker=.35+jawOpen=.25", "u w": "mouthPucker=.75+jawOpen=.08"}
SHEETS = {
    "shapes-eyes": (6, 200, KEYS["eyes"]), "shapes-mouth": (8, 230, KEYS["mouth"]),
    "mixes": (4, 330, [(n, v, a, s, "") for n, s in MIXES.items() for v, a in (("eyes", 0), ("eyes", 40)) if "eyeBlink" in n and "Smile" not in n] +
              [(n, v, a, s, "") for n, s in MIXES.items() for v, a in ((("face", 0), ("face", 45)) if "Smile" in n and "Blink" in n else (("mouth", 0), ("mouth", 45))) if "eyeBlink" not in n or "Smile" in n]),
    "sounds": (4, 300, [(n, "mouth", a, s, "") for n, s in SOUNDS.items() for a in (0, 40)]),
    "walk": (8, 420, [(f"Walk {k / 8:.2f} of a cycle", "body", a, "", f"Walk@{k / 8 * 37 / 30:.3f}") for a in (90, 25) for k in range(8)]),
    "stop": (8, 420, [(f"Stop {k * .28:.2f} s", "body", a, "", f"Stop@{k * .28:.3f}") for a in (90, 25) for k in range(8)]),
    "idle": (8, 420, [(f"Idle {k * 1.2:.1f} s", "body", 15, "", f"Idle@{k * 1.2:.3f}") for k in range(8)]),
    "talk": (8, 420, [(f"Talk {k * .5:.1f} s", "body", 15, "", f"Talk@{k * .5:.3f}") for k in range(8)] + [(f"Talk {k * .5:.1f} s", "bust", 0, "", f"Talk@{k * .5:.3f}") for k in range(8)]),
    "face": (3, 700, [("rest", "face", a, "", "") for a in (0, 30, 70)] + [("a smile", "face", a, both("mouthSmile", .6) + "+" + both("cheekSquint", .4) + "+jawOpen=.12", "") for a in (0, 30, 70)]),
    "head": (4, 440, [(f"head {a}", "head", a, "", "") for a in (0, 45, 90, 135, 180, 225, 270, 315)])}
os.makedirs(sheets, exist_ok=True)
shots = os.path.join(work, "shots")
os.makedirs(shots, exist_ok=True)
for name in only or SHEETS:
    across, high, wanted = SHEETS[name]
    subprocess.run([blender, "-b", "--factory-startup", "-t", "4", "-P", os.path.join(os.path.dirname(os.path.abspath(__file__)), "look.py"), "--", os.path.join(work, "plain.glb"), shots,
                    *[f"{name}{i}/{view}/{angle}/{shapes}" + (f"/{clip}" if clip else "") for i, (_, view, angle, shapes, clip) in enumerate(wanted)]],
                   env={**os.environ, "ENGINE": "BLENDER_EEVEE", "HIGH": str(high)}, stdout=subprocess.DEVNULL, check=True)
    pictures = [Image.open(os.path.join(shots, f"{name}{i}.png")).convert("RGB") for i in range(len(wanted))]
    wide = max(p.width for p in pictures)
    sheet = Image.new("RGB", (across * (wide + 4), -(-len(wanted) // across) * (high + 16)), "white")
    pen = ImageDraw.Draw(sheet)
    for i, (p, (label, view, angle, *_)) in enumerate(zip(pictures, wanted)):
        x, y = i % across * (wide + 4), i // across * (high + 16)
        sheet.paste(p, (x + (wide - p.width) // 2, y))
        pen.text((x + 3, y + high + 1), f"{label}, {angle}°", fill="black")
    sheet.save(os.path.join(sheets, name + ".jpg"), quality=88)
    print(name, sheet.size)
