# Bandeiras do seletor de idioma da tela inicial (screens/menu_inicial/flag_pt.png e flag_en.png).
# Desenhadas em 2x (208x140): o jogo mostra em 104x70 pixels da imagem da tela inicial.
#   py -3 tools/menu_inicial/bandeiras.py
import math
from PIL import Image, ImageDraw

W, H, S = 208, 140, 4  # desenha em 4x e reduz (bordas suaves)


def estrela(d, cx, cy, r, cor):
    pts = []
    for i in range(10):
        a = -math.pi / 2 + i * math.pi / 5
        rr = r if i % 2 == 0 else r * 0.4
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    d.polygon(pts, fill=cor)


def brasil():
    w, h = W * S, H * S
    im = Image.new('RGBA', (w, h), (0, 151, 57, 255))
    d = ImageDraw.Draw(im)
    m = 0.085
    d.polygon([(w * m, h / 2), (w / 2, h * m * 1.2), (w * (1 - m), h / 2), (w / 2, h * (1 - m * 1.2))],
              fill=(254, 221, 0, 255))
    r = h * 0.25
    d.ellipse([w / 2 - r, h / 2 - r, w / 2 + r, h / 2 + r], fill=(1, 33, 105, 255))
    # faixa branca curva
    d.arc([w / 2 - r * 2.2, h / 2 - r * 0.55, w / 2 + r * 2.2, h / 2 + r * 3.5], 238, 302,
          fill=(255, 255, 255, 255), width=int(h * 0.035))
    im2 = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    mask = Image.new('L', (w, h), 0)
    ImageDraw.Draw(mask).ellipse([w / 2 - r, h / 2 - r, w / 2 + r, h / 2 + r], fill=255)
    base = Image.new('RGBA', (w, h), (0, 151, 57, 255))
    ImageDraw.Draw(base).polygon([(w * m, h / 2), (w / 2, h * m * 1.2), (w * (1 - m), h / 2), (w / 2, h * (1 - m * 1.2))],
                                 fill=(254, 221, 0, 255))
    base.paste(im, (0, 0), mask)
    d = ImageDraw.Draw(base)
    for (x, y) in [(0.47, 0.6), (0.53, 0.66), (0.44, 0.68), (0.56, 0.58), (0.5, 0.72), (0.41, 0.6), (0.59, 0.7)]:
        estrela(d, w * x, h * y, h * 0.018, (255, 255, 255, 255))
    return base


def eua():
    w, h = W * S, H * S
    im = Image.new('RGBA', (w, h), (255, 255, 255, 255))
    d = ImageDraw.Draw(im)
    sh = h / 13
    for i in range(0, 13, 2):
        d.rectangle([0, i * sh, w, (i + 1) * sh], fill=(178, 34, 52, 255))
    cw, ch = w * 0.4, sh * 7
    d.rectangle([0, 0, cw, ch], fill=(60, 59, 110, 255))
    for row in range(9):
        n = 6 if row % 2 == 0 else 5
        for k in range(n):
            x = cw * ((k * 2 + (1 if row % 2 == 0 else 2)) / 12)
            y = ch * ((row + 1) / 10)
            estrela(d, x, y, ch * 0.045, (255, 255, 255, 255))
    return im


def acabamento(im):
    im = im.resize((W, H), Image.LANCZOS)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, W - 1, H - 1], outline=(20, 20, 20, 255), width=2)
    return im


bp, be = acabamento(brasil()), acabamento(eua())
bp.save('screens/menu_inicial/flag_pt.png')
be.save('screens/menu_inicial/flag_en.png')

# idioma da tela inicial: "<  [bandeira] NOME  >" em 2x (o jogo mostra na metade), fundo transparente
import os
from PIL import ImageFont
FONTE = os.path.join(os.environ.get('LOCALAPPDATA', ''), 'Microsoft', 'Windows', 'Fonts', 'Helvetica-BlackItalic Regular.ttf')


def idioma(band, nome, saida):
    f = ImageFont.truetype(FONTE, 58)
    fw, fh = 108, 72
    tw = int(f.getlength(nome))
    seta, gap = 26, 26
    w = seta + gap + fw + 22 + tw + gap + seta + 8
    h = 84
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    cy = h // 2
    d.polygon([(0, cy), (seta, cy - 20), (seta, cy + 20)], fill=(255, 255, 255, 230))
    d.polygon([(w - 1, cy), (w - 1 - seta, cy - 20), (w - 1 - seta, cy + 20)], fill=(255, 255, 255, 230))
    x = seta + gap
    im.paste(band.resize((fw, fh), Image.LANCZOS), (x, cy - fh // 2))
    x += fw + 22
    for dx, dy in ((3, 3),):
        d.text((x + dx, cy + dy), nome, font=f, fill=(0, 0, 0, 180), anchor='lm')
    d.text((x, cy), nome, font=f, fill=(255, 255, 255, 255), anchor='lm')
    im.save(saida)


idioma(bp, 'PORTUGUÊS', 'screens/menu_inicial/idioma_pt.png')
idioma(be, 'ENGLISH', 'screens/menu_inicial/idioma_en.png')
print('ok')
