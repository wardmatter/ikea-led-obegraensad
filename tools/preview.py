"""Render the firmware's actual frames at the measured panel proportions."""
from pathlib import Path
import subprocess
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parents[1]
subprocess.run([str(root / 'tools/test.sh'), 'previews'], cwd=root, check=True)
files = sorted((root / 'docs').glob('*.pgm'))
width, height = 180, 260  # 36 cm wide x 52 cm tall
out = Image.new('RGB', (4 * 204, ((len(files) + 3) // 4) * 300), (24, 26, 30))
draw = ImageDraw.Draw(out)
for i, path in enumerate(files):
    # Approximate LED light-output perception before drawing the screen preview.
    levels = [round(255 * (v / 255) ** .5) for v in range(256)]
    frame = Image.open(path).convert('L').point(levels).convert('RGB').resize((width, height), Image.Resampling.NEAREST)
    x, y = (i % 4) * 204 + 12, (i // 4) * 300 + 8
    out.paste(frame, (x, y))
    draw.text((x, y + height + 8), path.stem, fill='white')
out.save(root / 'docs/display-preview.png')
for path in files:
    path.unlink()
