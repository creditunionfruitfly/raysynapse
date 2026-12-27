# SPDX-License-Identifier: MIT
"""Makes voice/*.mp3 from three recordings of the VCTK corpus. sources.json says where they are from.

    uv run --with numpy --with soundfile examples/first-words/author/voice.py <folder with p257_006.flac, p257_009.flac, p257_010.flac>
"""
import pathlib, sys
import numpy as np, soundfile as sf

here = pathlib.Path(__file__).parent.parent
for number, name in (("006", "rainbow"), ("009", "gold"), ("010", "nobody")):
    x, rate = sf.read(pathlib.Path(sys.argv[1]) / f"p257_{number}.flac")
    # Nothing below 80 Hz, which is the room and not the voice.
    f = np.fft.rfft(x, 2 * len(x))
    hz = np.fft.rfftfreq(2 * len(x), 1 / rate)
    x = np.fft.irfft(f * np.clip((hz - 60) / 40, 0, 1))[: len(x)]
    # A quarter of a second of room before the first word and after the last, and every line as loud as the others.
    n = rate // 100
    level = np.sqrt(np.convolve(x**2, np.ones(n) / n, "same"))
    spoken = np.flatnonzero(level > 0.05 * level.max())
    pad = rate // 4
    x = np.pad(x, pad)[spoken[0] : spoken[-1] + 2 * pad]
    fade = np.minimum(1, np.arange(len(x)) / (0.03 * rate))
    x = x * fade * fade[::-1]
    loud = np.sqrt(np.mean(x[np.abs(np.convolve(x**2, np.ones(n) / n, "same")) > (0.05 * level.max()) ** 2] ** 2))
    x = np.tanh(1.3 * x * 0.12 / loud) / 1.3 # -18 dB, with the loudest peaks rounded.
    sf.write(here / "voice" / f"{name}.mp3", x, rate, format="MP3", subtype="MPEG_LAYER_III", bitrate_mode="VARIABLE", compression_level=0.35)
    print(name, round(len(x) / rate, 2), "seconds, peak", round(float(np.abs(x).max()), 2))
