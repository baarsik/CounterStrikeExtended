"""Extract the production banner and voice icon loaders, without changing them."""
from pathlib import Path
import sys


def read(path):
    return Path(path).read_text(encoding='latin1').replace('\r\n', '\n')


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}\n', start) + 3]


banner = read(sys.argv[1])
voice = read(sys.argv[2])
output = Path(sys.argv[3])
(output / 'banner.inc').write_text(function(banner, 'void CImageLabel::LoadImage('), encoding='latin1')
# Reference sources can lack the helpers.
signatures = ['static void LoadIcon(', 'int CVoiceStatus::VidInit()', 'void CVoiceStatus::FreeBitmaps()',
              'void CVoiceStatus::ClearPanelImages()']
parts = [function(voice, signature) for signature in signatures if signature in voice]
(output / 'voice.inc').write_text('\n'.join(parts), encoding='latin1')
