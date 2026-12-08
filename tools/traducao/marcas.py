# Reaproveitamento da tradução nas outras marcas, feito aqui (e conferido) em vez de no jogo: para
# cada tela capturada (tela/NN_quadro), cada pedaço sem tradução é comparado com os originais
# traduzidos (*.orig.png + *.mask.png). Se bate (só o cabeçalho com a marca, ou nada, muda), a
# tradução é montada com o cabeçalho da própria marca e gravada como substituta direta em
# textures/replace/traducao/marcas/<tela>/<chave>.png. Gera tela/NN/pagina_marca.png para conferir.
#   py -3 tools/traducao/marcas.py <primeira> <última>
import glob
import json
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cobertura import strong, ink
from pagina import montar

R = 'textures/replace/traducao'
CAB = 48  # faixa do cabeçalho nos pedaços de cima


def carregar():
    direto, refs = {}, []
    for f in glob.glob(R + '/**/*.png', recursive=True):
        b = os.path.basename(f)
        if b.endswith('.orig.png') or b.endswith('.mask.png') or os.sep + 'marcas' + os.sep in f or '/marcas/' in f:
            continue  # (as montagens das marcas são refeitas a cada rodada)
        direto[b[-20:-4]] = f
    for f in glob.glob(R + '/oficina/**/*.orig.png', recursive=True):
        k = os.path.basename(f)[:16]
        mf = f[:-len('.orig.png')] + '.mask.png'
        tr = glob.glob(os.path.join(os.path.dirname(f), '*_' + k + '.png'))
        if not tr or not os.path.exists(mf):
            continue
        o = np.asarray(Image.open(f).convert('RGBA'), dtype=np.int16)
        o[o[..., 3] < 128] = 0
        blk, nb = ndimage.label(np.asarray(Image.open(mf)) >= 128)
        refs.append({'o': o, 'blk': blk, 'nb': nb, 'trad': tr[0]})
    return direto, refs


def escolher(cur, refs):
    h = cur.shape[0]
    sk = CAB if h == 256 else 0
    best = None
    for r in refs:
        o = r['o']
        if o.shape != cur.shape:
            continue
        i = (ink(cur) | ink(o))[sk:].sum()
        if i < 64:
            continue
        d = strong(cur, o)
        q = d[sk:].sum() / i
        if q < 0.12 and (best is None or q < best[0]):
            best = (q, r, d)
    if best is None:
        return None
    q, r, d = best
    o, blk, nb = r['o'], r['blk'], r['nb']
    usar_orig = np.zeros(cur.shape[:2], bool)
    for b in range(1, nb + 1):
        m = blk == b
        tinta = (ink(cur) | ink(o))[m].sum()
        if d[m].sum() <= max(8, tinta // 20):
            continue
        linhas = np.where(m.any(axis=1))[0]
        # cabeçalho: o bloco inteiro dentro da faixa de cima (não um título grudado nele)
        if h == 256 and linhas.max() < CAB + 4:
            usar_orig |= m  # cabeçalho da marca: fica o da própria tela
        else:
            return None  # texto diferente: não serve
    # fora das caixas de texto, o que muda (botão aceso, desenho) também vem da própria tela; mas
    # texto claro diferente fora das caixas é linha de texto em outra posição: não serve
    fora = d & (blk == 0)
    cinza = (cur[..., :3].max(axis=2) > 60) & (cur[..., :3].max(axis=2) - cur[..., :3].min(axis=2) < 40)
    perto = ndimage.binary_dilation(blk > 0, np.ones((25, 25)))
    txt = fora & cinza & perto
    if h == 256:
        txt[:CAB] = False
    if txt.sum() > 20:
        return None
    usar_orig |= ndimage.binary_dilation(fora, np.ones((9, 9))) & (blk == 0)
    cab = bool((usar_orig & (blk > 0))[:CAB].any()) if h == 256 else False
    return r, usar_orig, cab


def compor(cur, r, usar_orig, cab=False, cab_pagina=False):
    t = np.asarray(Image.open(r['trad']).convert('RGBA'), dtype=np.uint8).copy()
    s = t.shape[0] // cur.shape[0]
    if cab_pagina and cur.shape[0] == 256:  # cabeçalho da marca na página toda
        usar_orig = usar_orig.copy()
        usar_orig[:CAB] = True
    big = np.repeat(np.repeat(usar_orig, s, 0), s, 1)
    c = np.repeat(np.repeat(cur.astype(np.uint8), s, 0), s, 1)
    t[big] = c[big]
    return Image.fromarray(t)


def main():
    a, b = int(sys.argv[1]), int(sys.argv[2])
    direto, refs = carregar()
    num = lambda n: int(n.split('_')[0])
    falta = []
    for n in sorted(os.listdir('tela'), key=num):
        if not (a <= num(n) <= b):
            continue
        p = 'tela/' + n
        try:
            info = montar(p)[1]
        except SystemExit:
            continue
        pag = Image.new('RGBA', (2560, 1920), (0, 0, 0, 255))
        ok = 0
        novos = []
        esc = {}
        for t in info:
            k = t['chave']
            if k in direto:
                continue
            cur = np.asarray(Image.open('%s/%s.png' % (p, k)).convert('RGBA'), dtype=np.int16)
            cur[cur[..., 3] < 128] = 0
            esc[k] = escolher(cur, refs)
        cab_pagina = any(e and e[2] for e in esc.values())
        for t in info:
            k = t['chave']
            cur = np.asarray(Image.open('%s/%s.png' % (p, k)).convert('RGBA'), dtype=np.int16)
            cur[cur[..., 3] < 128] = 0
            if k in direto:
                im = Image.open(direto[k]).convert('RGBA')
                ok += 1
            else:
                e = esc.get(k)
                if e:
                    im = compor(cur, e[0], e[1], e[2], cab_pagina)
                    novos.append((k, im))
                    ok += 1
                else:
                    im = Image.fromarray(cur.astype(np.uint8))
            im = im.resize((t['w'] * 4, t['h'] * 4), Image.NEAREST)
            pag.paste(im, (t['x'] * 4, t['y'] * 4))
        pag.convert('RGB').resize((640, 480), Image.LANCZOS).save(p + '/pagina_marca.png')
        # só grava se a tela inteira bate: um texto pode passar de um pedaço para o outro
        dst = os.path.join(R, 'marcas', n)
        for f in glob.glob(os.path.join(dst, 'marca_*.png')):  # resultado anterior desta tela
            os.remove(f)
        if os.path.isdir(dst) and not os.listdir(dst):
            os.rmdir(dst)
        if ok == 6 and novos:
            os.makedirs(dst, exist_ok=True)
            for k, im in novos:
                im.save(os.path.join(dst, 'marca_%s.png' % k))
        if ok < 6:
            falta.append(n)
        print('%s: %d/6' % (n, ok))
    print('faltam:', ' '.join(falta))


if __name__ == '__main__':
    main()
