"""Checks the translations in res/SKSE/Plugins/ResponsiveFoliage/lang against the texts the menu shows.

The English texts are the keys: the string literals in Menu.cpp except ImGui ids, number formats and file names, and the
plant kinds (Settings.h kKindNames). Reports keys missing from a language file, keys the code no longer uses and broken
{} placeholders.
usage: python check_lang.py [--keys]   (--keys: print the keys as a json template)
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
LANG_DIR = ROOT / "res" / "SKSE" / "Plugins" / "ResponsiveFoliage" / "lang"
LANGUAGES = ["french", "german", "italian", "spanish", "polish", "russian", "japanese", "chinese", "chinese_simplified",
             "ukrainian", "portuguese_brazil", "korean", "turkish"]
LIT = r'"((?:[^"\\]|\\.)*)"'


def not_text(k):
    return (k in {"Responsive Foliage", "SKSEMenuFramework.h", "Menu.h", "Flora.h", "Lang.h", "Settings.h", "%s", "auto",
                  "RenameSection", "language", "plants", "branches", "gusts", "sounds", "movers", "limits", "through", "{}###{}", "{}/{}", "\n{} x {}", "{} %.2fx", "%.1f {}",
                  "SKSE Menu Framework is not installed: no menu (defaults are used, {} still works)",
                  "SKSE Menu Framework {} found, page added", "Perf.h", "nearby", "{:08X}", "{}{}", "", "  ", "{}{:08X}{}{}", "\\/", "\n", "{:.1f}%"}
            or k.startswith("#") or k.startswith("%"))


def literals(text):
    text = re.sub(r"(?m)^\s*//[^\n]*", "", text)
    text = re.sub(r"\s//[^\n\"]*$", "", text, flags=re.M)
    out = []
    for m in re.findall(LIT, text):
        out.append(m.encode("latin-1", "backslashreplace").decode("unicode_escape").encode("latin-1").decode("utf-8"))
    return out


def code_keys():
    keys = []
    menu = (SRC / "Menu.cpp").read_text(encoding="utf-8")
    # adjacent literals ("a" \n "b") are one text
    menu = re.sub(r'"\s*\n\s*"', "", menu)
    keys += [k for k in literals(menu) if not not_text(k)]
    settings = (SRC / "Settings.h").read_text(encoding="utf-8")
    names = re.search(r"kKindNames\{(.*?)\};", settings, re.S).group(1)
    keys += literals(names)
    seen, out = set(), []
    for k in keys:
        if k not in seen:
            seen.add(k)
            out.append(k)
    return out


def placeholders(text):
    return sorted(re.findall(r"\{[^{}]*\}", text))


def main():
    keys = code_keys()
    if "--keys" in sys.argv:
        print(json.dumps({k: "" for k in keys}, ensure_ascii=False, indent=2))
        return
    problems = 0
    for lang in LANGUAGES:
        path = LANG_DIR / f"{lang}.json"
        if not path.exists():
            print(f"{lang}: MISSING FILE")
            problems += 1
            continue
        table = json.loads(path.read_text(encoding="utf-8"))
        missing = [k for k in keys if not table.get(k)]
        unused = [k for k in table if k not in keys]
        broken = [k for k in keys if table.get(k) and (placeholders(table[k]) != placeholders(k) or "%" in table[k])]
        for k in missing:
            print(f"{lang}: missing {k!r}")
        for k in unused:
            print(f"{lang}: unused {k!r}")
        for k in broken:
            print(f"{lang}: placeholders differ {k!r}")
        problems += len(missing) + len(unused) + len(broken)
    print(f"{len(keys)} keys, {len(LANGUAGES)} languages, {problems} problems")
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
