# SPDX-License-Identifier: MIT
"""Fetches clips of Common Voice 17 (CC0) with the phoneme alignments of VoxCommunis (CC0) and packs what training needs.

    python -I fetch_cv.py DATA_FOLDER language ...

One part of the test clips of each language: a few clips for each speaker. The downloads are deleted once packed.
Both sources are pinned by revision, and every file by its SHA-256 (sources.json).
"""
import hashlib
import io
import json
import os
import random
import sys
import urllib.request
import zipfile

import numpy as np
import pyarrow.parquet as pq
import soundfile as sf
from scipy.signal import resample_poly

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pack import Pack, text_grid  # noqa: E402

CLIPS, EACH = 520, 8  # Clips of a language, and at most this many of one speaker.


def fetch(url, sha, to):
    if not os.path.exists(to):
        seen, request = hashlib.sha256(), urllib.request.Request(url, headers={"User-Agent": "python"})
        with urllib.request.urlopen(request, timeout=60) as answer, open(to + ".part", "wb") as out:
            while block := answer.read(1 << 20):
                seen.update(block)
                out.write(block)
        assert seen.hexdigest() == sha, (url, seen.hexdigest())
        os.rename(to + ".part", to)
    return to


def main(folder, languages):
    sources = json.load(open(os.path.join(HERE, "sources.json")))["common_voice"]
    for language in languages:
        s = sources["languages"][language]
        raw = os.path.join(folder, "raw", "cv-" + language)
        os.makedirs(raw, exist_ok=True)
        grids = fetch(f"{sources['grids']}/{s['grids']}", s["grids_sha256"], os.path.join(raw, "grids.zip"))
        clips = fetch(f"{sources['clips']}/{s['clips']}", s["clips_sha256"], os.path.join(raw, "clips.parquet"))
        with zipfile.ZipFile(grids) as z:
            named = {os.path.basename(n)[:-9]: n for n in z.namelist() if n.endswith(".TextGrid")}
            table = pq.read_table(clips, columns=["client_id", "path", "audio", "gender", "age"]).to_pylist()
            random.Random(1).shuffle(table)
            turn = {}  # One clip of everybody first, then a second one.
            for row in table:
                row["turn"] = turn[row["client_id"]] = turn.get(row["client_id"], 0) + 1
            table.sort(key=lambda row: row["turn"])
            pack, count, missing = Pack(), {}, 0
            for row in table:
                name = os.path.basename(row["path"] or row["audio"]["path"])[:-4]
                who = row["client_id"]
                if name not in named:
                    missing += 1
                    continue
                if count.get(who, 0) >= EACH or len(pack) >= CLIPS:
                    continue
                try:
                    sound, rate = sf.read(io.BytesIO(row["audio"]["bytes"]), dtype="float32", always_2d=True)
                except sf.LibsndfileError:
                    continue
                phones = text_grid(z.read(named[name]).decode("utf-8"))
                if rate % 1000 or len(phones) < 5:
                    continue
                sound = sound.mean(1) if rate == 16000 else resample_poly(sound.mean(1), 16, rate // 1000)
                peak = np.abs(sound).max()
                if peak < 1e-3 or len(sound) > 16000 * 12:
                    continue
                count[who] = count.get(who, 0) + 1
                pack.add(sound / peak * 0.7, language + ":" + who[:16], name, phones)
        pack.save(os.path.join(folder, "packs", f"cv-{language}.npz"))
        print(language, len(pack), "clips", len(count), "speakers", round(pack.seconds() / 60, 1), "minutes; without alignment:", missing, flush=True)
        os.remove(grids), os.remove(clips)


main(sys.argv[1], sys.argv[2:])
