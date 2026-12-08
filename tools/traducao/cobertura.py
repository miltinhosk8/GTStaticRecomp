# Quais telas capturadas (tela/NN_quadro) já saem em português: para cada pedaço, se tem tradução
# direta (mesma chave) ou se o jogo reaproveita uma tradução (mesma regra de runtime/gpu.cpp,
# trans_reuse). Mostra as telas com pedaços faltando.
#   py -3 tools/traducao/cobertura.py [primeira última]
import glob
import json
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

R = 'textures/replace/traducao'
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pagina import montar


def carregar_refs():
    direto, refs = set(), []
    for f in glob.glob(R + '/**/*.png', recursive=True):
        b = os.path.basename(f)
        if b.endswith('.orig.png'):
            continue
        direto.add(b[-20:-4])
    for f in glob.glob(R + '/**/*.orig.png', recursive=True):
        k = os.path.basename(f)[:16]
        tr = glob.glob(os.path.join(os.path.dirname(f), '*_' + k + '.png'))
        if not tr:
            continue
        o = np.asarray(Image.open(f).convert('RGBA'), dtype=np.int16)
        o[o[..., 3] < 128] = 0
        t = np.asarray(Image.open(tr[0]).convert('RGBA'), dtype=np.int16)
        h, w = o.shape[:2]
        s = t.shape[0] // h
        down = t.reshape(h, s, w, s, 4).mean(axis=(1, 3))
        mf = f[:-len('.orig.png')] + '.mask.png'
        if os.path.exists(mf):
            blk, nb = ndimage.label(np.asarray(Image.open(mf)) >= 128)
        else:
            ed = (np.abs(down[..., :3] - o[..., :3]) > 40).any(axis=2)
            blk, nb = ndimage.label(ndimage.binary_dilation(ed, np.ones((13, 13))))
        refs.append((o, blk, nb, f))
    return direto, refs


def strong(a, b):
    d = (np.abs(a[..., :3] - b[..., :3]) > 64).any(axis=2) | ((a[..., 3] > 0) != (b[..., 3] > 0))
    n = ndimage.convolve(d.astype(int), np.ones((3, 3)), mode='constant')
    return d & (n >= 3)


def ink(a):
    return (a[..., 3] > 0) & (a[..., :3].max(axis=2) > 40)


def reuso(cur, refs):
    best = None
    for o, blk, nb, f in refs:
        if o.shape != cur.shape:
            continue
        sk = 48 if o.shape[0] == 256 else 0  # faixa do cabeçalho fora da conta
        i = (ink(cur) | ink(o))[sk:].sum()
        if i < 64:
            continue
        d = strong(cur, o)
        r = d[sk:].sum() / i
        if r < 0.25 and (best is None or r < best[0]):
            best = (r, o, blk, nb, d, f)
    if best is None:
        return None
    r, o, blk, nb, d, f = best
    h = o.shape[0]
    for b in range(1, nb + 1):
        m = blk == b
        if d[m].sum() > max(8, (ink(cur) | ink(o))[m].sum() // 10):
            vmin = np.where(m.any(axis=1))[0].min()
            if not (h == 256 and vmin < 40):
                return None
    return f


def main():
    a = [int(x) for x in sys.argv[1:3]] or [0, 10 ** 9]
    direto, refs = carregar_refs()
    num = lambda n: int(n.split('_')[0])
    faltam = []
    for n in sorted(os.listdir('tela'), key=num):
        if not (a[0] <= num(n) <= a[1]):
            continue
        p = 'tela/' + n
        try:
            info = montar(p) if not os.path.exists(p + '/pagina.json') else (None, json.load(open(p + '/pagina.json')))
        except SystemExit:
            continue
        info = info[1]
        ok = 0
        for t in info:
            k = t['chave']
            if k in direto:
                ok += 1
                continue
            cur = np.asarray(Image.open('%s/%s.png' % (p, k)).convert('RGBA'), dtype=np.int16)
            cur[cur[..., 3] < 128] = 0
            if reuso(cur, refs):
                ok += 1
        if ok < 6:
            faltam.append((n, ok))
        print('%s: %d/6' % (n, ok))
    print('telas com pedaços faltando:', len(faltam))


if __name__ == '__main__':
    main()
