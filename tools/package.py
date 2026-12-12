r"""Builds the archive "Responsive Foliage <version>.zip" (the version is the target's set_version in xmake.lua, a
trailing ".0" left out): SKSE\Plugins\ResponsiveFoliage.dll and everything under res. Settings live in
Data\SKSE\Plugins\ResponsiveFoliage_User.json, written by the menu (not shipped, so Mod Organizer keeps it in overwrite).
usage: python package.py [build dir] [output dir]"""
import re
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build"
OUTPUT = Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT / "dist"


def version() -> str:
    text = (ROOT / "xmake.lua").read_text(encoding="utf-8")
    match = re.search(r'target\("ResponsiveFoliage"\)\s*\n\s*set_version\("([^"]+)"\)', text)
    return re.sub(r"\.0$", "", match.group(1) if match else "0.0.0")


def main():
    dlls = sorted(BUILD.rglob("ResponsiveFoliage.dll"), key=lambda p: p.stat().st_mtime)
    if not dlls:
        sys.exit(f"no ResponsiveFoliage.dll under {BUILD}")
    files = {"SKSE/Plugins/ResponsiveFoliage.dll": dlls[-1]}
    for path in sorted((ROOT / "res").rglob("*")):
        if path.is_file():
            files[path.relative_to(ROOT / "res").as_posix()] = path
    OUTPUT.mkdir(parents=True, exist_ok=True)
    out = OUTPUT / f"Responsive Foliage {version()}.zip"
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name, path in files.items():
            z.write(path, name)
    print(f"{out}: {len(files)} files (dll from {dlls[-1]}, {dlls[-1].stat().st_size} bytes)")
    for name in files:
        print("  " + name)


if __name__ == "__main__":
    main()
