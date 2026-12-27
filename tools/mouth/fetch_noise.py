# SPDX-License-Identifier: MIT
"""Fetches the first channel of rooms and streets of DEMAND (CC BY 4.0) out of the archives, without the other channels.

    python -I fetch_noise.py DATA_FOLDER
"""
import hashlib
import io
import json
import os
import sys
import urllib.request
import zipfile

import numpy as np
import soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))


class Remote(io.RawIOBase):
    """A file on a server that is read in pieces."""

    def __init__(self, url):
        self.url, self.at = url, 0
        with self.ask("bytes=0-0") as answer:
            self.size = int(answer.headers["Content-Range"].split("/")[1])

    def ask(self, piece):
        return urllib.request.urlopen(urllib.request.Request(self.url, headers={"User-Agent": "python", "Range": piece}), timeout=60)

    def seekable(self):
        return True

    def readable(self):
        return True

    def tell(self):
        return self.at

    def seek(self, to, how=0):
        self.at = to + (0, self.at, self.size)[how]
        return self.at

    def readinto(self, out):
        count = min(len(out), self.size - self.at)
        if count <= 0:
            return 0
        with self.ask(f"bytes={self.at}-{self.at + count - 1}") as answer:
            data = answer.read()
        out[: len(data)] = data
        self.at += len(data)
        return len(data)


def main(folder):
    s = json.load(open(os.path.join(HERE, "sources.json")))["demand"]
    for rooms, file in (("rooms", "noise"), ("rooms for tests", "noise-tests")):
        fetch(s["url"], s[rooms], os.path.join(folder, "packs", file + ".npz"))


def fetch(url, rooms, out):
    kept = {}
    for name, sha in rooms.items():
        with zipfile.ZipFile(io.BufferedReader(Remote(f"{url}/{name}_16k.zip"), 1 << 20)) as z:
            data = z.read(next(n for n in z.namelist() if n.endswith("ch01.wav") and "MACOSX" not in n))
        found = hashlib.sha256(data).hexdigest()
        sound, rate = sf.read(io.BytesIO(data), dtype="float32")
        assert rate == 16000 and sound.ndim == 1
        print(name, len(sound) / rate, found, flush=True)
        assert sha == found, name
        kept[name] = (sound / np.abs(sound).max() * 32767).astype(np.int16)
    np.savez(out, **kept)


main(sys.argv[1])
