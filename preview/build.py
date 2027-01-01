"""Makes the live picture from the real glass formula: python build.py out.html [test line of script]"""
import base64, io, sys
from PIL import Image
im = Image.open(r'C:\Windows\Web\Wallpaper\Windows\img0.jpg').convert('RGB'); im.thumbnail((1600, 1600), Image.LANCZOS)
b = io.BytesIO(); im.save(b, 'JPEG', quality=82)
h = open('page.html', encoding='utf-8').read().replace('/*CORE*/', open('../OpenGlass/Liquid.hlsli', encoding='utf-8').read()).replace('/*WALL*/', base64.b64encode(b.getvalue()).decode())
open(sys.argv[1], 'w', encoding='utf-8').write(h.replace('/*TEST*/', sys.argv[2] if len(sys.argv) > 2 else '')); print(len(h) // 1024, 'KB')
