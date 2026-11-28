"""Build the launcher backgrounds for The Fallen King from the upscaled vgn_* menu art plus the game logo:
python tools/make_launcher_backgrounds.py [logo.png]
Writes pc/launcher/assets/{main,graphics,audio,controls}.bmp (embedded by pc/launcher/launcher.rc)."""
import os, sys
from PIL import Image, ImageFilter
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "extracted", "images", "anime_esrgan_bitmaps")
OUT = os.path.join(ROOT, "pc", "launcher", "assets")
LOGO = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "pc", "launcher", "logo_tfk.png")
INSET = 56   # drop the ragged black paper border of the source art
# name, source, size, logo (x, y, width), text panel (x0, y0, x1, y1) darkened for legibility
JOBS = [("main", "vgn_004", (750, 510), (125, 40, 490), None),
        ("graphics", "vgn_030", (630, 450), (22, 20, 240), (150, 75, 575, 435)),
        ("audio", "vgn_048", (630, 450), (22, 20, 240), (150, 75, 575, 435)),
        ("controls", "vgn_050", (630, 450), (22, 20, 240), (150, 75, 575, 435))]
logo = Image.open(LOGO).convert("RGBA")
for name, src, (w, h), (lx, ly, lw), panel in JOBS:
    im = Image.open(os.path.join(SRC, src + ".png")).convert("RGB")
    cw = im.width - 2 * INSET; ch = round(cw * h / w); top = (im.height - ch) // 2
    im = im.crop((INSET, top, INSET + cw, top + ch)).resize((w, h), Image.LANCZOS).convert("RGBA")
    if panel:  # feathered dark panel behind the settings text
        m = Image.new("L", (w, h), 0); m.paste(95, panel); m = m.filter(ImageFilter.GaussianBlur(18))
        im = Image.composite(Image.new("RGBA", (w, h), (0, 0, 0, 255)), im, m)
    else:      # main page: darken the top for the logo and the bottom for the status line
        g = Image.new("L", (1, h)); g.putdata([int(max(150 * max(0, 1 - y / (h * .45)), 130 * max(0, (y / h - .7) / .3))) for y in range(h)])
        im = Image.composite(Image.new("RGBA", (w, h), (0, 0, 0, 255)), im, g.resize((w, h)))
    lh = round(logo.height * lw / logo.width); lg = logo.resize((lw, lh), Image.LANCZOS)
    sh = Image.new("RGBA", (w, h), (0, 0, 0, 0)); a = lg.getchannel("A").point(lambda v: v * 200 // 255)
    sh.paste((0, 0, 0, 255), (lx + 2, ly + 3), a); sh = sh.filter(ImageFilter.GaussianBlur(4))
    im = Image.alpha_composite(Image.alpha_composite(im, sh), Image.new("RGBA", (w, h), (0, 0, 0, 0)))
    layer = Image.new("RGBA", (w, h), (0, 0, 0, 0)); layer.paste(lg, (lx, ly)); im = Image.alpha_composite(im, layer)
    im.convert("RGB").save(os.path.join(OUT, name + ".bmp")); print(name, im.size)
