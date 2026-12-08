# Páginas de menu (640x480 em 6 pedaços: 256x256, 256x256, 128x256 em cima; 256x224, 256x224,
# 128x224 embaixo) capturadas com a tecla Delete (tela/NN_quadro/).
#
#   py -3 tools/traducao/pagina.py montar <tela/NN_quadro>
#       -> pagina.png (640x480) e pagina.json (chave de cada pedaço e onde ele fica)
#   py -3 tools/traducao/pagina.py cortar <tela/NN_quadro> <pagina_traduzida.png> <pasta de saída>
#       a página traduzida em 640x480 x N (2x, 4x...) é cortada de volta nos 6 pedaços:
#       <pasta>/<NN>_<chave>.png e o original <chave>.orig.png (para o reaproveitamento nas outras marcas)
import itertools
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

SLOTS = [(0, 0, 256, 256), (256, 0, 256, 256), (512, 0, 128, 256),
         (0, 256, 256, 224), (256, 256, 256, 224), (512, 256, 128, 224)]


def print_nativo(pasta):
    im = Image.open(os.path.join(pasta, 'print.bmp')).convert('RGB')
    w, h = im.size
    pw = h * 4 // 3  # a página é mostrada em 4:3 no centro
    x0 = (w - pw) // 2
    return np.asarray(im.crop((x0, 0, x0 + pw, h)).resize((640, 480), Image.BILINEAR), dtype=np.int16)


def montar(pasta):
    tex = {}
    for f in os.listdir(pasta):
        if f.endswith('.png') and len(f) == 20:
            im = Image.open(os.path.join(pasta, f)).convert('RGBA')
            tex[f[:-4]] = im
    ref = print_nativo(pasta)
    por_tam = {}
    for k, im in tex.items():
        por_tam.setdefault(im.size, []).append(k)
    escolha = {}
    for tam in {(s[2], s[3]) for s in SLOTS}:
        slots = [i for i, s in enumerate(SLOTS) if (s[2], s[3]) == tam]
        cands = por_tam.get(tam, [])
        if len(cands) < len(slots):
            raise SystemExit('faltam pedaços %dx%d em %s' % (tam[0], tam[1], pasta))
        melhor = None
        for perm in itertools.permutations(cands, len(slots)):
            err = 0
            for i, k in zip(slots, perm):
                x, y, w, h = SLOTS[i]
                a = np.asarray(tex[k].convert('RGB'), dtype=np.int16)
                err += np.abs(a - ref[y:y + h, x:x + w]).mean()
            if melhor is None or err < melhor[0]:
                melhor = (err, perm)
        for i, k in zip(slots, melhor[1]):
            escolha[i] = k
    pag = Image.new('RGBA', (640, 480), (0, 0, 0, 255))
    info = []
    for i, (x, y, w, h) in enumerate(SLOTS):
        k = escolha[i]
        pag.paste(tex[k], (x, y))
        info.append({'chave': k, 'x': x, 'y': y, 'w': w, 'h': h})
    pag.save(os.path.join(pasta, 'pagina.png'))
    json.dump(info, open(os.path.join(pasta, 'pagina.json'), 'w'), indent=1)
    return pag, info


def cortar(pasta, trad, saida):
    info = json.load(open(os.path.join(pasta, 'pagina.json')))
    im = Image.open(trad).convert('RGBA')
    s = im.width // 640
    if im.width != 640 * s or im.height != 480 * s:
        raise SystemExit('a página traduzida tem de ser 640x480 vezes um número inteiro')
    os.makedirs(saida, exist_ok=True)
    nome = os.path.basename(os.path.normpath(pasta)).split('_')[0]
    cx = os.path.splitext(trad)[0] + '_caixas.json'
    caixas = json.load(open(cx)) if os.path.exists(cx) else []
    for p in info:
        x, y, w, h = p['x'], p['y'], p['w'], p['h']
        im.crop((x * s, y * s, (x + w) * s, (y + h) * s)).save(os.path.join(saida, '%s_%s.png' % (nome, p['chave'])))
        Image.open(os.path.join(pasta, p['chave'] + '.png')).save(os.path.join(saida, p['chave'] + '.orig.png'))
        # máscara das caixas de texto trocado (branco), no tamanho do pedaço original
        m = Image.new('L', (w, h), 0)
        d = ImageDraw.Draw(m)
        for c in caixas:
            x0, y0, x1, y1 = c[0] - x, c[1] - y, c[2] - x, c[3] - y
            if x1 > 0 and y1 > 0 and x0 < w and y0 < h:
                d.rectangle([int(x0), int(y0), int(x1), int(y1)], fill=255)
        m.save(os.path.join(saida, p['chave'] + '.mask.png'))
    print('6 pedaços -> ' + saida)


if __name__ == '__main__':
    a = sys.argv[1:]
    if a[0] == 'montar':
        montar(a[1])
        print('-> ' + os.path.join(a[1], 'pagina.png'))
    elif a[0] == 'cortar':
        cortar(a[1], a[2], a[3])
