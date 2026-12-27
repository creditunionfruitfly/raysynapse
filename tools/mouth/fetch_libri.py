# SPDX-License-Identifier: MIT
"""Fetches LibriSpeech (CC BY 4.0) with the phoneme alignments of Lugosch and others (CC BY 4.0) and packs a little of
every speaker.

    python -I fetch_libri.py DATA_FOLDER part ...

An archive goes past in a stream and is never written to the disk, unless it is there already.
"""
import hashlib
import io
import json
import os
import re
import sys
import tarfile
import urllib.request
import zipfile

import numpy as np
import soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pack import Pack, text_grid  # noqa: E402


class Seen:
    """A stream that adds up what passes."""

    def __init__(self, stream):
        self.stream, self.sum = stream, hashlib.sha256()

    def read(self, size=-1):
        block = self.stream.read(size)
        self.sum.update(block)
        return block


def open_url(url):
    return urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "python"}), timeout=60)


def main(folder, parts):
    s = json.load(open(os.path.join(HERE, "sources.json")))["librispeech"]
    grids = os.path.join(folder, "raw", "libri-align", "librispeech_alignments.zip")
    if not os.path.exists(grids):
        os.makedirs(os.path.dirname(grids), exist_ok=True)
        with open_url(s["grids"]) as answer, open(grids + ".part", "wb") as out:
            while block := answer.read(1 << 20):
                out.write(block)
        os.rename(grids + ".part", grids)
    assert hashlib.file_digest(open(grids, "rb"), "sha256").hexdigest() == s["grids_sha256"]
    z = zipfile.ZipFile(grids)
    named = {os.path.basename(n)[:-9]: n for n in z.namelist() if n.endswith(".TextGrid") and "MACOSX" not in n}
    for part in parts:
        about, there = s["parts"][part], os.path.join(folder, "raw", "libri", part + ".tar.gz")
        stream = Seen(open(there, "rb") if os.path.exists(there) else open_url(f"{s['sound']}/{part}.tar.gz"))
        pack, count = Pack(), {}
        with tarfile.open(fileobj=stream, mode="r|gz") as tar:
            for file in tar:
                name = re.fullmatch(r"(\d+)-\d+-\d+\.flac", os.path.basename(file.name))
                if not name or count.get(name[1], 0) >= about["seconds"]:
                    continue
                full = name[0][:-5]
                if full not in named:
                    continue
                sound, rate = sf.read(io.BytesIO(tar.extractfile(file).read()), dtype="float32")
                assert rate == 16000
                if len(sound) > 16000 * 25:
                    continue
                count[name[1]] = count.get(name[1], 0) + len(sound) / 16000
                pack.add(sound / np.abs(sound).max() * 0.7, "en:" + name[1], full, text_grid(z.read(named[full]).decode("utf-8")))
        while stream.read(1 << 20):
            pass
        found = stream.sum.hexdigest()
        print(part, len(pack), "clips", len(count), "speakers", round(pack.seconds() / 60, 1), "minutes", found, flush=True)
        assert found == about["sha256"], "Another file than the pinned one"
        pack.save(os.path.join(folder, "packs", f"libri-{part}.npz"))


main(sys.argv[1], sys.argv[2:])
