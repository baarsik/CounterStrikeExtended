"""Copy named functions, and single lines that match "line:<regular expression>", from an engine source file."""
from pathlib import Path
import re
import sys

output, source, *wanted = sys.argv[1:]
text = Path(source).read_bytes().decode("cp1252").replace("\r\n", "\n")
# Braces in comments and strings do not count.
masked = re.sub(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'',
                lambda item: re.sub(r"[^\n]", " ", item.group()), text)
parts = []
for name in wanted:
    if name.startswith("line:"):
        lines = [line for line in text.split("\n") if re.search(name[len("line:"):], line)]
        if not lines:
            sys.exit(f"{source} has no line that matches {name}")
        parts.append("\n".join(lines))
        continue
    start = re.search(r"(?m)^[A-Za-z_\[][\w \t*\[\]]*\b" + name + r"\([^;{}]*\)\s*\{", masked)
    if not start:
        sys.exit(f"{source} has no function {name}")
    end = start.end()
    depth = 1
    while depth:
        depth += {"{": 1, "}": -1}.get(masked[end], 0)
        end += 1
    parts.append(text[start.start():end])
Path(output).write_text("\n\n".join(parts) + "\n", encoding="utf-8")
