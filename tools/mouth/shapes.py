# SPDX-License-Identifier: MIT
"""Which shape the mouth has for a phoneme, for the phonemes of English (ARPAbet) and of other languages (IPA)."""
import unicodedata

import numpy as np

NAMES = "sil PP FF TH DD kk CH SS nn RR aa E ih oh ou".split()
AT = {n: i for i, n in enumerate(NAMES)}
# What a player tells apart: closed lips, lip on teeth, open, spread and round vowels, narrow consonants, silence.
GROUPS = "silence lips teeth narrow open spread round".split()
GROUP = np.array([0, 1, 2, 3, 3, 3, 3, 3, 3, 3, 4, 5, 5, 6, 6])
STEP = 0.02

# One shape, a mix, or two after each other in a vowel that glides.
ENGLISH = {
    "AA": "aa", "AE": {"aa": 0.7, "E": 0.3}, "AH": {"aa": 0.7, "E": 0.3}, "AO": {"oh": 0.8, "aa": 0.2}, "AW": ("aa", "ou"), "AY": ("aa", "ih"),
    "EH": "E", "ER": {"RR": 0.6, "E": 0.4}, "EY": ("E", "ih"), "IH": "ih", "IY": "ih", "OW": ("oh", "ou"), "OY": ("oh", "ih"), "UH": "ou",
    "UW": "ou", "W": "ou", "Y": "ih", "HH": None, "P": "PP", "B": "PP", "M": "PP", "F": "FF", "V": "FF", "TH": "TH", "DH": "TH", "T": "DD",
    "D": "DD", "K": "kk", "G": "kk", "NG": "kk", "CH": "CH", "JH": "CH", "SH": "CH", "ZH": "CH", "S": "SS", "Z": "SS", "N": "nn", "L": "nn", "R": "RR",
}  # fmt: skip
SCHWA = {"E": 0.4, "aa": 0.3, "ih": 0.3}
OTHERS = {}
for shape, signs in {
    "aa": "a ɑ ɐ ʌ æ", "E": "e ɛ ɜ", "ih": "i ɪ ɨ ɯ j", "oh": "o ɔ ɒ ø œ", "ou": "u ʊ y ʏ ʉ ɵ w ɥ", "PP": "p b m", "FF": "f v ʋ ɸ", "TH": "θ ð",
    "DD": "t d ʈ ɖ", "kk": "k ɡ g c ɟ q x ɣ χ ʁ ŋ ɴ", "CH": "ʃ ʒ ʂ ʐ ɕ ʑ ɧ ç ʝ", "SS": "s z", "nn": "n ɲ ɳ l ʎ r ɾ ɽ",
}.items():  # fmt: skip
    OTHERS.update({s: shape for s in signs.split()})
OTHERS.update({"ə": SCHWA, "β": {"PP": 0.6, "ou": 0.4}, "h": None, "ɦ": None, "ʔ": None})
VOWEL = set("aa E ih oh ou".split())


def one(shape):
    out = np.zeros(15, np.float32)
    for name, share in ({shape: 1} if isinstance(shape, str) else shape).items():
        out[AT[name]] = share
    return out


def shape_of(phone, language):
    """[shape, shape] at the start and end, "silence", None for a breath that takes the shape of what follows, or
    "skip" where nobody knows what was said."""
    if phone in ("", "sil", "sp"):
        return "silence"
    if phone == "spn":
        return "skip"
    if language == "en":
        base = phone.rstrip("012")
        shape = SCHWA if phone == "AH0" else {"ih": 0.7, "E": 0.3} if phone == "IH0" else ENGLISH[base]
        parts = shape if isinstance(shape, tuple) else (shape,)
    else:
        if phone == "r̝":  # Czech, between r and a wide s.
            return [one("CH")] * 2
        signs = [s for s in unicodedata.normalize("NFD", phone) if s in OTHERS]
        if not signs:
            return "skip"
        parts = tuple(OTHERS[s] for s in signs)
        if language == "ja" and phone[0] == "ɯ":
            parts = ({"ou": 0.6, "ih": 0.4},)
        if len(parts) > 1 and signs[0] in "tdɟ" and signs[1] in "szʃʒʂʐɕʑʝ":
            parts = parts[1:]  # ts is an s and tʃ is a ʃ to the eye.
        elif len(parts) > 1 and signs[0] not in "aeiouɛɨɔɑø":
            parts = parts[:1]
    if parts[0] is None:
        return None
    return [one(parts[0]), one(parts[-1])]


class Truth:
    """What the mouth does in a clip, by its phonemes."""

    def __init__(self, phones, language, length):
        runs = []
        for a, b, p in phones:
            s = shape_of(str(p), language)
            if runs and isinstance(s, str) and isinstance(runs[-1][2], str) and runs[-1][2] == s:
                runs[-1][1] = b
            else:
                runs.append([a, b, s, str(p)])
        if runs and runs[-1][1] < length:
            if isinstance(runs[-1][2], str) and runs[-1][2] == "silence":
                runs[-1][1] = length
            else:
                runs.append([runs[-1][1], length, "silence", ""])
        after = "silence"
        for r in reversed(runs):  # An h has the mouth of the next vowel.
            if r[2] is None:
                r[2] = [after[0]] * 2 if isinstance(after, list) and after[0][10:].sum() > 0.5 else [one("kk")] * 2
            after = r[2]
        self.runs, self.length = runs, length

    def shapes(self, scale=1.0, fine=0.005):
        """Soft shapes at every STEP and a weight, zero where the truth is not known. The clip plays scale times as long."""
        count = int(np.ceil(self.length / fine)) + 1
        out, known = np.zeros((count, 15), np.float32), np.ones(count, np.float32)
        time = np.arange(count) * fine
        for i, (a, b, s, _) in enumerate(self.runs):
            here = slice(int(np.ceil(a / fine - 1e-6)), max(int(np.ceil(b / fine - 1e-6)), 0))
            t = time[here]
            if isinstance(s, str) and s == "skip":
                known[here] = 0
                continue
            if isinstance(s, str):  # In a short pause the mouth goes from one shape to the next and does not shut.
                before, after = (self.runs[j][2] if 0 <= j < len(self.runs) else "silence" for j in (i - 1, i + 1))
                sides = isinstance(before, list) and isinstance(after, list)
                shut = np.clip(((b - a) - 0.06) / 0.14, 0, 1) if sides else 1.0
                out[here] = one("sil") * shut
                if shut < 1:
                    turn = ((t - a) / (b - a))[:, None]
                    out[here] += (1 - shut) * ((1 - turn) * before[1] + turn * after[0])
                continue
            turn = np.clip(((t - a) / max(b - a, 1e-3) - 0.35) / 0.4, 0, 1)[:, None] if s[0] is not s[1] else 0
            out[here] = (1 - turn) * s[0] + turn * s[1]
        # An edge is not known better than to about 10 ms, and no mouth jumps.
        soft = np.array([1, 2, 3, 2, 1]) / 9
        padded = np.pad(out, ((2, 2), (0, 0)), "edge")
        out = sum(w * padded[i : i + count] for i, w in enumerate(soft))
        whole = out.sum(1)  # Less beside words that nobody knows.
        known *= whole > 0.5
        out /= np.maximum(whole, 0.5)[:, None]
        steps = int(np.ceil(self.length * scale / STEP - 1e-6))
        at = np.minimum(np.round(np.arange(steps) * STEP / scale / fine).astype(int), count - 1)
        return out[at], known[at]

    def hard(self):
        """The shape at every STEP, -1 where it is not known or in a pause too short to shut the mouth."""
        steps = int(np.ceil(self.length / STEP - 1e-6))
        out = np.full(steps, -1)
        for a, b, s, _ in self.runs:
            here = slice(int(np.ceil(a / STEP - 1e-6)), max(int(np.ceil(b / STEP - 1e-6)), 0))
            if isinstance(s, str):
                out[here] = 0 if s == "silence" and b - a >= 0.13 else -1
            else:
                t = np.arange(steps)[here] * STEP
                out[here] = np.where((t - a) / max(b - a, 1e-3) < 0.55, s[0].argmax(), s[1].argmax())
        return out
