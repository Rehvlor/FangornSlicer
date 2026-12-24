"""Makes resources/images/splash.png, the picture of the splash screen, from the program's logo.

Usage: python scripts/make_splash.py <logo.png>
Needs Pillow, NumPy and the Segoe UI fonts of Windows. The version and the progress are drawn over it by GUI_App.cpp.
"""
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 1920, 1080
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fonts = os.path.join(os.environ.get("WINDIR", r"C:\Windows"), "Fonts")

# Dark blue, lighter behind the logo.
y, x = np.mgrid[0:H, 0:W]
glow = np.exp(-(((x - 560) / 620.0) ** 2 + ((y - 520) / 480.0) ** 2))[..., None]
picture = Image.fromarray((np.array([4, 8, 18]) + glow * np.array([10, 28, 72])).astype(np.uint8))

# The grid of a build plate.
grid = Image.new("RGBA", (W, H))
draw = ImageDraw.Draw(grid)
for step, alpha in ((40, 22), (240, 34)):
    for i in range(0, W, step):
        draw.line((i, 0, i, H), fill=(90, 140, 220, alpha))
    for i in range(0, H, step):
        draw.line((0, i, W, i), fill=(90, 140, 220, alpha))
picture = Image.alpha_composite(picture.convert("RGBA"), grid)

logo = Image.open(sys.argv[1]).convert("RGBA")
logo = logo.crop(logo.getchannel("A").getbbox())
# Premultiplied while it is resized, or the colour under its clear pixels shows at the edges.
logo = logo.convert("RGBa").resize((round(logo.width * 780 / logo.height), 780), Image.LANCZOS).convert("RGBA")
at = (560 - logo.width // 2, (H - logo.height) // 2)
halo = Image.new("RGBA", (W, H))
halo.paste((25, 118, 210, 110), at, logo.getchannel("A"))
picture = Image.alpha_composite(picture, halo.filter(ImageFilter.GaussianBlur(45)))
picture.alpha_composite(logo, at)

draw = ImageDraw.Draw(picture)
draw.text((1066, 490), "Fangorn", font=ImageFont.truetype(os.path.join(fonts, "seguisb.ttf"), 172), fill="white", anchor="ls")
draw.text((1066, 632), "Slicer", font=ImageFont.truetype(os.path.join(fonts, "segoeuil.ttf"), 124), fill=(144, 202, 249), anchor="ls")
line = Image.new("RGBA", (540, 6), (33, 150, 243, 255))
line.putalpha(Image.fromarray(np.tile(np.linspace(255, 0, 540).astype(np.uint8), (6, 1))))
picture.alpha_composite(line, (1070, 680))

picture.convert("RGB").save(os.path.join(root, "resources", "images", "splash.png"), optimize=True)
