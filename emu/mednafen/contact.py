#!/usr/bin/env python3
"""Tile run screenshots into one PNG: one row per run dir, one column per shot.

    contact.py out.png runs/a-stock runs/a-saroo ...
"""
import sys
from pathlib import Path
from PIL import Image, ImageDraw

out, dirs = sys.argv[1], [Path(d) for d in sys.argv[2:]]
rows = [sorted(d.glob('shot_*.png')) for d in dirs]
cols = max(len(r) for r in rows)
W, H, L = 330, 240, 16
sheet = Image.new('RGB', (cols * W, len(rows) * (H + L)), 'white')
draw = ImageDraw.Draw(sheet)
for y, (d, shots) in enumerate(zip(dirs, rows)):
    for x, p in enumerate(shots):
        im = Image.open(p).convert('RGB').resize((W, H))
        sheet.paste(im, (x * W, y * (H + L) + L))
        draw.text((x * W + 4, y * (H + L) + 2), '%s  t=%s s' % (d.name, p.stem[5:]), fill='black')
sheet.save(out)
