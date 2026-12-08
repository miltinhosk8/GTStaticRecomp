# Renders the main menu items (icon + label) as PNGs with a transparent background, and a preview
# of them over the background picture.
#   py -3 gerar_itens.py <out_dir> <background image> <preview.png> [font.ttf]
import os
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

out_dir, bg_path, preview_path = sys.argv[1], sys.argv[2], sys.argv[3]
os.makedirs(out_dir, exist_ok=True)

H = 64  # item height (pixels, for a 1376x768 picture; scaled with the window)


# font: 4th argument, or Helvetica Black Italic from the user's fonts (close to GT's lettering)
FONT = sys.argv[4] if len(sys.argv) > 4 else os.path.join(
    os.environ.get('LOCALAPPDATA', ''), 'Microsoft', 'Windows', 'Fonts', 'Helvetica-BlackItalic Regular.ttf')
SIZE = float(os.environ.get('MENU_FONT_SCALE', '0.62'))  # letter size relative to the item height


def font(size):
    f = ImageFont.truetype(FONT, size)
    try:
        f.set_variation_by_name('Bold Condensed')  # variable fonts (e.g. Bahnschrift)
    except Exception:
        pass
    return f


def icon(kind, h):
    w = int(h * 1.25)
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    if kind in ('blue', 'red'):
        col = (40, 70, 235, 255) if kind == 'blue' else (210, 30, 40, 255)
        # slanted bar, like the GT logo
        d.polygon([(h * 0.25, h * 0.2), (w, h * 0.2), (w - h * 0.25, h * 0.8), (0, h * 0.8)], fill=col)
    else:  # checkered flag
        n, m = 6, 4
        cw, ch = (w - h * 0.15) / n, (h * 0.6) / m
        for j in range(m):
            for i in range(n):
                x0 = h * 0.15 * (1 - j / m) + i * cw
                y0 = h * 0.2 + j * ch
                c = (245, 245, 245, 255) if (i + j) % 2 == 0 else (25, 25, 25, 255)
                d.polygon([(x0 + 2, y0), (x0 + cw + 2, y0), (x0 + cw, y0 + ch), (x0, y0 + ch)], fill=c)
    return im


def item(label, kind, selected):
    f = font(int(H * SIZE))
    tw = int(f.getlength(label)) + H
    ic = icon(kind, int(H * 0.62))
    w = ic.width + int(H * 0.25) + tw
    layer = Image.new('RGBA', (w, H), (0, 0, 0, 0))
    layer.alpha_composite(ic, (0, (H - ic.height) // 2))
    tx = ic.width + int(H * 0.25)
    d = ImageDraw.Draw(layer)
    fill = (255, 255, 255, 255) if not selected else (255, 222, 90, 255)
    d.text((tx, H / 2), label, font=f, fill=fill, anchor='lm', stroke_width=max(2, H // 20),
           stroke_fill=(10, 14, 30, 255))
    # soft shadow (and a glow when selected)
    shadow = Image.new('RGBA', layer.size, (0, 0, 0, 0))
    a = layer.split()[3].filter(ImageFilter.GaussianBlur(H / 10))
    if selected:
        glow = Image.new('RGBA', layer.size, (255, 190, 40, 0))
        glow.putalpha(a.point(lambda v: int(v * 0.9)))
        shadow = glow
    else:
        shadow.putalpha(a.point(lambda v: int(v * 0.7)))
    out = Image.new('RGBA', layer.size, (0, 0, 0, 0))
    out.alpha_composite(shadow, (3, 3) if not selected else (0, 0))
    out.alpha_composite(layer)
    return out


items = [('arcade', 'Arcade Mode', 'blue'), ('simulation', 'Simulation Mode', 'red'),
         ('replay', 'Replay Theater', 'flag'), ('options', 'Options', 'flag'), ('exit', 'Exit', 'blue')]
imgs = {}
for key, label, kind in items:
    for sel in (False, True):
        im = item(label, kind, sel)
        name = '%s%s.png' % (key, '_sel' if sel else '')
        im.save(os.path.join(out_dir, name))
        imgs[(key, sel)] = im

# preview: 2x2 under the logo, Simulation selected
bg = Image.open(bg_path).convert('RGBA')
pos = {'arcade': (137, 478), 'simulation': (137, 545), 'replay': (675, 478), 'options': (675, 545),
       'exit': (1029, 545)}  # same as the defaults in runtime/screens.cpp
for key, _, _ in items:
    bg.alpha_composite(imgs[(key, key == 'simulation')], pos[key])
bg.convert('RGB').save(preview_path)
print('ok', {k: v.size for k, v in imgs.items() if not k[1]})
