"""Builds res/meshes/ResponsiveFoliage/Snow.nif: the snow flakes of Responsive Grounds (SnowFlake0-3, little
blended cards, 2 x 2 cells of Snow.dds), pointing at this mod's own copy of the textures
(res/textures/ResponsiveFoliage/Snow.dds and Snow_n.dds, copied from Responsive Grounds).

usage: python make_snow.py [Responsive Grounds tools folder]   (numpy, nifgen: the same Python as Responsive Grounds' make_assets.py)"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RG_TOOLS = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT.parent / "ResponsiveGrounds" / "tools"
sys.argv = sys.argv[:1]  # make_assets reads its own arguments
sys.path.insert(0, str(RG_TOOLS))
import make_assets as ma  # noqa: E402

ma.MATERIALS["flake"] = (r"textures\ResponsiveFoliage\Snow.dds", r"textures\ResponsiveFoliage\Snow_n.dds", True)
flakes = [spec for spec in ma.debris_shapes() if spec[0].startswith("SnowFlake")]
count = ma.write_nif(ROOT / "res" / "meshes" / "ResponsiveFoliage" / "Snow.nif", flakes)
print(f"{count} snow flakes -> res/meshes/ResponsiveFoliage/Snow.nif")
