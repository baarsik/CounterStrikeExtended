#!/usr/bin/env python3
"""Keep the number of string calls without a size limit from growing.

    python3 tools/unsafe_string_calls.py            compare the sources with tools/unsafe_string_calls.json
    python3 tools/unsafe_string_calls.py --update   write the list again after removing calls

strcpy, sprintf and their relatives write past the end of a buffer when the text is longer than expected. The original
code has many of them, which stay until someone changes that code. New code uses snprintf or a bounded helper of the
engine.
"""

import argparse
import json
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LIST = Path(__file__).with_suffix(".json")
FUNCTIONS = ("strcpy", "strcat", "sprintf", "vsprintf", "gets", "wcscpy", "wcscat", "Q_strcpy", "Q_strcat", "Q_sprintf",
             "lstrcpy", "lstrcat", "wsprintf")
EXTENSIONS = {".c", ".cc", ".cpp", ".h", ".hpp", ".inl", ".m", ".mm"}
THIRD_PARTY = ("src/external/",)
CALL = re.compile(r"(?<![\w.>])(?:std::)?(" + "|".join(FUNCTIONS) + r")\s*\(")
# Comments and literals can name these functions without calling them.
IGNORED = re.compile(r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", re.DOTALL)
DECLARATION = re.compile(r"(?:^|\n)[^\n;={}()]*\b(?:char|int|void|wchar_t)\s*\*?\s*$")


def count_calls(text):
    text = IGNORED.sub(" ", text)
    return sum(1 for match in CALL.finditer(text) if not DECLARATION.search(text[:match.start()][-200:]))


def scan(root):
    counts = Counter()
    for path in sorted((root / "src").rglob("*")):
        name = path.relative_to(root).as_posix()
        if path.suffix.lower() not in EXTENSIONS or name.startswith(THIRD_PARTY) or not path.is_file():
            continue
        calls = count_calls(path.read_text(encoding="latin-1"))
        if calls:
            counts[name] = calls
    return counts


def problems(counts, allowed):
    for name in sorted(set(counts) | set(allowed)):
        found = counts.get(name, 0)
        expected = allowed.get(name, 0)
        if found > expected:
            yield (f"{name}: {found} string calls without a size limit, {expected} allowed. "
                   "Use snprintf or a bounded helper of the engine")
        elif found < expected:
            yield f"{name}: only {found} of {expected} calls are left. Run tools/unsafe_string_calls.py --update"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--update", action="store_true", help="write the list again")
    counts = scan(ROOT)
    if parser.parse_args().update:
        LIST.write_text(json.dumps(dict(sorted(counts.items())), indent=2) + "\n", encoding="utf-8")
        print(f"{sum(counts.values())} calls in {len(counts)} files")
        return 0
    found = list(problems(counts, json.loads(LIST.read_text(encoding="utf-8"))))
    print("\n".join(found) or f"{sum(counts.values())} calls in {len(counts)} files, as listed")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
