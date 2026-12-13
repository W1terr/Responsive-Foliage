"""Cuts the walking-through-bushes recording into a few different leaf rustles: res/Sound/fx/ResponsiveFoliage/Leaves01..06.wav.
Mono, 48 kHz, all at the same loudness (a little under the old ones), soft fades so none clicks.
Usage: python make_leaf_sounds.py <searching-among-bushes.mp3>   (needs soundfile + numpy)"""
import sys
from pathlib import Path

import numpy as np
import soundfile as sf

OUT = Path(__file__).resolve().parent.parent / "res" / "Sound" / "fx" / "ResponsiveFoliage"
RATE = 48000
LOUDNESS = -23.0  # dBFS RMS over the louder half of each cut (the old rustles were about -19)
CUTS = [  # seconds in the recording: start, end
    (1.10, 1.65),  # first push in, light
    (1.45, 2.05),  # a fuller swish
    (1.80, 2.35),  # dense leaves
    (2.25, 2.95),  # long brush along
    (2.45, 3.10),  # a soft pass
    (2.90, 3.70),  # sparse leaves and twigs
]


def resample(x, sr, rate):
    t = np.arange(int(len(x) * rate / sr)) / rate
    return np.interp(t, np.arange(len(x)) / sr, x)


x, sr = sf.read(sys.argv[1], always_2d=False)
if x.ndim > 1:
    x = x.mean(axis=1)
x = resample(x, sr, RATE)
OUT.mkdir(parents=True, exist_ok=True)
for i, (a, b) in enumerate(CUTS, 1):
    y = x[int(a * RATE):int(b * RATE)].copy()
    y -= y.mean()
    # loudness from the louder half of 20 ms windows (silent gaps don't make it louder)
    w = int(0.02 * RATE)
    n = len(y) // w
    rms = np.sqrt((y[:n * w].reshape(n, w) ** 2).mean(axis=1))
    loud = np.sqrt((np.sort(rms)[n // 2:] ** 2).mean())
    y *= 10 ** (LOUDNESS / 20) / max(loud, 1e-9)
    y = np.tanh(y / 0.89) * 0.89  # peaks softly kept under -1 dBFS
    fade_in, fade_out = int(0.015 * RATE), int(0.12 * RATE)
    y[:fade_in] *= np.linspace(0, 1, fade_in) ** 2
    y[-fade_out:] *= np.linspace(1, 0, fade_out) ** 2
    sf.write(OUT / f"Leaves{i:02}.wav", y.astype(np.float32), RATE, subtype="PCM_16")
    print(OUT / f"Leaves{i:02}.wav", f"{len(y) / RATE:.2f}s peak {20 * np.log10(np.abs(y).max()):.1f} dBFS")
