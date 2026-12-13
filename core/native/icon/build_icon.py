"""Baut poltergeist.ico aus den zwei SVGs (bis 32 px die vereinfachte Fassung). Braucht Chrome und Pillow.
Aufruf: py build_icon.py [ORDNER_FUER_VORSCHAU]"""
import io
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

HERE = Path(__file__).parent
CHROME = Path(os.environ["ProgramFiles"]) / "Google/Chrome/Application/chrome.exe"


def render(svg, tmp):
    html, png = Path(tmp) / "i.html", Path(tmp) / f"{svg.stem}.png"
    html.write_text("<style>html,body{margin:0}svg{display:block;width:960px;height:960px}</style>" + svg.read_text(encoding="utf-8"), encoding="utf-8")
    subprocess.run([str(CHROME), "--headless", "--disable-gpu", f"--user-data-dir={tmp}/profil", "--default-background-color=00000000",
                    "--force-device-scale-factor=1", "--window-size=960,960", f"--screenshot={png}", html.as_uri()],
                   check=True, capture_output=True, timeout=60)
    return Image.open(png).convert("RGBA").crop((0, 0, 960, 960))


with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
    big, small = render(HERE / "poltergeist.svg", tmp), render(HERE / "poltergeist-klein.svg", tmp)

frames = []
for size in (16, 20, 24, 32, 40, 48, 64, 256):
    im = (small if size <= 32 else big).resize((size, size), Image.LANCZOS)
    buf = io.BytesIO()
    im.save(buf, "PNG")
    frames.append((size, buf.getvalue(), im))

offset, head, data = 6 + 16 * len(frames), struct.pack("<HHH", 0, 1, len(frames)), b""
for size, png, _ in frames:
    head += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(png), offset + len(data))
    data += png
(HERE / "poltergeist.ico").write_bytes(head + data)

if len(sys.argv) > 1:   # Vorschau auf heller und dunkler Taskleiste, kleine Größen zusätzlich 6-fach vergrößert
    sheet = Image.new("RGBA", (900, 560), "#f3f3f3")
    sheet.paste("#1c1c1c", (0, 280, 900, 560))
    for y in (0, 280):
        x = 12
        for size, _, im in frames:
            if size in (16, 24, 32):
                zoom = im.resize((size * 6, size * 6), Image.NEAREST)
                sheet.alpha_composite(im, (x, y + 230))
                sheet.alpha_composite(zoom, (x, y + 12))
                x += size * 6 + 12
        sheet.alpha_composite(frames[-1][2], (x + 20, y + 12))
    sheet.save(Path(sys.argv[1]) / "icon-vorschau.png")
