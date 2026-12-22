"""Extract the production banner loader and its helper, without changing them."""
from pathlib import Path
import sys

source = Path(sys.argv[1]).read_text(encoding='latin1').replace('\r\n', '\n')
start = source.index('void CImageLabel::LoadImage(')
helper = source.rfind('namespace {\n// VGUI1 bitmaps', 0, start)
end = source.index('\n}\n', start) + 3
Path(sys.argv[2]).write_text(source[helper if helper >= 0 else start:end], encoding='latin1')
