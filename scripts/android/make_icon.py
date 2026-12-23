#!/usr/bin/env python3
# SpeedBreaker. GPL-3.0-or-later (see COPYING).
#
# make_icon.py: the Android app's launcher icon (needs Pillow), from the iOS
# one (scripts/ios/.../AppIcon.png, scripts/ios/make_icon.py's drawing), as
# an adaptive icon in scripts/android/app/res:
#   mipmap-anydpi-v26/ic_launcher.xml   background colour + foreground image
#   mipmap-xxxhdpi/ic_launcher_foreground.png  432x432 (108 dp)
#   values/ic_launcher.xml              the background colour
# The launcher masks a 108 dp square to its shape (a circle on a Pixel)
# inside the middle 72 dp: the iOS square is scaled to those 72 dp (the dial
# fits the circle; only the tile's dark corners are cut) with its edge
# faded into the background colour, which is the tile's own. Kept in the
# repo, so building the APK needs no Pillow.
import os
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '..', 'ios', 'SpeedBreaker', 'Assets.xcassets', 'AppIcon.appiconset', 'AppIcon.png')
RES = os.path.join(HERE, 'app', 'res')
FULL, INNER = 432, 288  # 108 dp and 72 dp at xxxhdpi (4 px a dp)

icon = Image.open(SRC).convert('RGB')
# The tile's colour: the mean of its border.
w, h = icon.size
border = [icon.getpixel((x, y)) for x in range(0, w, 8) for y in (0, h - 1)] + \
         [icon.getpixel((x, y)) for y in range(0, h, 8) for x in (0, w - 1)]
bg = tuple(sum(c[i] for c in border) // len(border) for i in range(3))

tile = icon.resize((INNER, INNER), Image.LANCZOS).convert('RGBA')
fade = Image.new('L', (INNER, INNER), 0)
ImageDraw.Draw(fade).rectangle((10, 10, INNER - 11, INNER - 11), fill=255)
tile.putalpha(fade.filter(ImageFilter.GaussianBlur(5)))
fg = Image.new('RGBA', (FULL, FULL), (0, 0, 0, 0))
off = (FULL - INNER) // 2
fg.paste(tile, (off, off), tile)

os.makedirs(os.path.join(RES, 'mipmap-xxxhdpi'), exist_ok=True)
os.makedirs(os.path.join(RES, 'mipmap-anydpi-v26'), exist_ok=True)
fg.save(os.path.join(RES, 'mipmap-xxxhdpi', 'ic_launcher_foreground.png'), optimize=True)
with open(os.path.join(RES, 'values', 'ic_launcher.xml'), 'w') as f:
    f.write('<?xml version="1.0" encoding="utf-8"?>\n<!-- scripts/android/make_icon.py -->\n<resources>\n'
            '    <color name="ic_launcher_background">#%02X%02X%02X</color>\n</resources>\n' % bg)
with open(os.path.join(RES, 'mipmap-anydpi-v26', 'ic_launcher.xml'), 'w') as f:
    f.write('<?xml version="1.0" encoding="utf-8"?>\n<!-- scripts/android/make_icon.py -->\n'
            '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
            '    <background android:drawable="@color/ic_launcher_background" />\n'
            '    <foreground android:drawable="@mipmap/ic_launcher_foreground" />\n'
            '</adaptive-icon>\n')
print('background #%02X%02X%02X' % bg)
