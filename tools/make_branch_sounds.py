"""Cuts the branch crack recording into a few snaps: res/Sound/fx/ResponsiveFoliage/Branch01..04.wav.
Usage: python make_branch_sounds.py <source.mp3>   (needs soundfile + numpy)"""
import sys
from pathlib import Path

import numpy as np
import soundfile as sf

OUT = Path(__file__).resolve().parent.parent / "res" / "Sound" / "fx" / "ResponsiveFoliage"
CUTS = [  # seconds: start, end
    (0.10, 1.00),  # crackle, then the snap
    (0.62, 1.00),  # the snap
    (0.10, 0.42),  # crackle
    (0.47, 1.00),  # a twig, then the snap
]

x, sr = sf.read(sys.argv[1], always_2d=False)
if x.ndim > 1:
    x = x.mean(axis=1)
OUT.mkdir(parents=True, exist_ok=True)
for i, (a, b) in enumerate(CUTS, 1):
    y = x[int(a * sr):int(b * sr)].copy()
    y -= y.mean()
    fade_in, fade_out = int(0.004 * sr), int(0.06 * sr)
    y[:fade_in] *= np.linspace(0, 1, fade_in)
    y[-fade_out:] *= np.linspace(1, 0, fade_out)
    y *= 0.8 / max(np.abs(y).max(), 1e-6)
    sf.write(OUT / f"Branch{i:02}.wav", y, sr, subtype="PCM_16")
    print(OUT / f"Branch{i:02}.wav", f"{len(y) / sr:.2f}s")
