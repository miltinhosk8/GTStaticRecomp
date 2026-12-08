# Escreve a tradução de uma descrição de carro sobre a imagem juntada por telas.py.
#   py -3 tools/traducao/escrever_descricao.py <juntada.png> <texto.txt> <saida.png> [escala]
# texto.txt: 1ª linha = título; depois o texto da coluna da esquerda, uma linha "---", e o da
# direita ("|" no texto força quebra de linha). As áreas e a cor vêm da tela original (640x480).
import sys

from PIL import Image, ImageDraw, ImageFont

src, txt, out = sys.argv[1], sys.argv[2], sys.argv[3]
k = int(sys.argv[4]) if len(sys.argv) > 4 else 4

# áreas na tela original (640x480): título e as duas colunas
TITLE = (58, 224, 330, 256)
COL1 = (58, 257, 330, 440)
COL2 = (337, 257, 615, 440)
# Segoe UI Semibold: nítida e encorpada como a do jogo (DESC_FONT=<arquivo .ttf> troca)
import os
FONT = os.environ.get('DESC_FONT', r'C:\Windows\Fonts\seguisb.ttf')
FONT_TITLE = FONT

base = Image.open(src).convert('RGBA')
# cor do texto original: o pixel mais claro dentro da coluna
px = base.load()
col = max((px[x, y] for x in range(COL1[0], COL1[2]) for y in range(COL1[1], COL1[3]) if px[x, y][3] > 0),
          key=lambda c: c[0] + c[1] + c[2])
col = (col[0], col[1], col[2], 255)

img = base.resize((base.width * k, base.height * k), Image.NEAREST)
d = ImageDraw.Draw(img)
px = base.load()
# cor do fundo: a mais comum na área do texto (o fundo é opaco: por baixo o jogo também envia a
# tela em inglês, que apareceria num fundo transparente)
from collections import Counter
bg = Counter(px[x, y] for x in range(COL1[0], COL1[2]) for y in range(COL1[1], COL1[3])).most_common(1)[0][0]
for a in (TITLE, COL1, COL2):  # apaga o texto em inglês
    d.rectangle([a[0] * k, a[1] * k, a[2] * k, a[3] * k], fill=bg)

lines = open(txt, encoding='utf-8').read().strip().split('\n')
title = lines[0].strip()
rest = '\n'.join(lines[1:])
c1, c2 = [p.strip() for p in rest.split('---')]


def wrap(text, font, width):
    out = []
    for para in text.replace('|', '\n').split('\n'):
        words, cur = para.split(), ''
        for w in words:
            t = (cur + ' ' + w).strip()
            if font.getlength(t) <= width or not cur:
                cur = t
            else:
                out.append(cur)
                cur = w
        out.append(cur)
    return out


def fit(text, area):
    w, h = (area[2] - area[0]) * k, (area[3] - area[1]) * k
    for size in range(15 * k, 9 * k, -1):  # o maior tamanho que cabe
        f = ImageFont.truetype(FONT, size)
        ls = wrap(text, f, w)
        lh = int(size * 1.12)
        if len(ls) * lh <= h:
            return f, ls, lh
    f = ImageFont.truetype(FONT, 9 * k)
    return f, wrap(text, f, w), int(9 * k * 1.12)


def draw(area, f, ls, lh):
    y = area[1] * k
    for l in ls:
        d.text((area[0] * k, y), l, font=f, fill=col)
        y += lh


ft = ImageFont.truetype(FONT_TITLE, 21 * k)
d.text((TITLE[0] * k, TITLE[1] * k), title, font=ft, fill=col)
f1, l1, h1 = fit(c1, COL1)
f2, l2, h2 = fit(c2, COL2)
# as duas colunas com o mesmo tamanho (o menor dos dois)
if f1.size != f2.size:
    s = min(f1.size, f2.size)
    f = ImageFont.truetype(FONT, s)
    l1, l2 = wrap(c1, f, (COL1[2] - COL1[0]) * k), wrap(c2, f, (COL2[2] - COL2[0]) * k)
    f1 = f2 = f
    h1 = h2 = int(s * 1.12)
draw(COL1, f1, l1, h1)
draw(COL2, f2, l2, h2)
img.save(out)
print('ok', out, img.size, 'letra', f1.size // k, 'px', 'linhas', len(l1), len(l2))
