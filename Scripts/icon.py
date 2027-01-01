"""Cuts the round corners of the drawn icon and packs it: python Scripts/icon.py <icon.png>  (needs Pillow)."""
import os, sys
from PIL import Image, ImageDraw

picture = Image.open(sys.argv[1]).convert("RGB").resize((1024, 1024), Image.LANCZOS)
mask = Image.new("L", (2048, 2048))
ImageDraw.Draw(mask).rounded_rectangle((40, 40, 2007, 2007), 460, fill=255)
picture.putalpha(mask.resize((1024, 1024), Image.LANCZOS))
out = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "LiquidWindows", "LiquidWindows.ico")
picture.save(out, sizes=[(n, n) for n in (16, 20, 24, 32, 40, 48, 64, 128, 256)])
