# Tradução automática das telas das outras marcas que têm o mesmo conteúdo de uma tela já
# traduzida (traducao/oficina/<peça>.py), mas com os textos em posições um pouco diferentes:
# acha a tela traduzida mais parecida, casa cada bloco de texto dela com o bloco na mesma posição
# da tela nova e gera a tradução da tela nova (mesmo processo de oficina.py). O cabeçalho da
# direita (nome do preparador da marca) fica o original.
#   py -3 tools/traducao/auto.py <tela/NN_quadro> ...      (ou um arquivo com uma tela por linha: @lista.txt)
#   -> textures/replace/traducao/auto/<NN_quadro>/  e  tela/NN/pagina_pt.png
import glob
import importlib.util
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from blocos import detectar
from pagina import montar, cortar
from pagina_hd import gerar, itens_de_blocos

COMUM = None


def specs():
    global COMUM
    out = []
    for f in sorted(glob.glob('traducao/oficina/*.py')):
        nome = os.path.basename(f)[:-3]
        sp = importlib.util.spec_from_file_location(nome, f)
        m = importlib.util.module_from_spec(sp)
        sp.loader.exec_module(m)
        if not hasattr(m, 'TEXTOS'):
            continue
        for tela in getattr(m, 'TELAS', [getattr(m, 'TELA', None)]):
            if tela and os.path.exists(os.path.join(tela, 'pagina.png')):
                out.append((nome, m, tela))
    if COMUM is None:
        src = open('tools/traducao/oficina.py', encoding='utf-8').read()
        i0 = src.index('COMUM = {')
        i1 = src.index('}\n', i0) + 2
        ns = {}
        exec(src[i0:i1], ns)
        COMUM = ns['COMUM']
    return out


def cinza(pasta):
    a = np.asarray(Image.open(os.path.join(pasta, 'pagina.png')).convert('RGB'), dtype=np.int16)
    mn, mx = a.min(axis=2), a.max(axis=2)
    m = ((mn > 60) & (mx - mn < 40)).astype(np.float32)
    m[:50] = 0  # sem o cabeçalho
    return m


def parecida(tela, cands):
    t = cinza(tela)
    from scipy import ndimage
    tb = ndimage.uniform_filter(t, 9)
    best = None
    for c in cands:
        r = ndimage.uniform_filter(cinza(c[2]), 9)
        d = np.abs(tb - r).mean()
        if best is None or d < best[0]:
            best = (d, c)
    return best


def casar(bsrc, bdst, tx):
    """bloco da tela traduzida -> bloco na mesma posição da tela nova"""
    out = {}
    usados = set()
    for k, v in tx.items():
        b = bsrc[int(k) - 1]
        x0, y0, x1, y1 = b['caixa']
        if y0 < 50 and x0 > 300 and (str(v).startswith('PREPARAÇÃO') or str(v).startswith('STi') or '@h_' in str(v) or v == ''):
            continue  # cabeçalho do preparador (NISMO, TRD...) ou pedaço dele apagado: fica o original
        melhor = None
        for j, c in enumerate(bdst, 1):
            if j in usados:
                continue
            X0, Y0, X1, Y1 = c['caixa']
            d = abs(x0 - X0) + abs(y0 - Y0) + abs(x1 - X1) * 0.3 + abs(y1 - Y1)
            if melhor is None or d < melhor[0]:
                melhor = (d, j)
        if melhor is None or melhor[0] > 40:
            # o detector pode ter juntado ou partido o bloco: o bloco da tela nova que contém o centro
            cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
            dentro = [j for j, c in enumerate(bdst, 1) if j not in usados and
                      c['caixa'][0] - 3 <= cx <= c['caixa'][2] + 3 and c['caixa'][1] - 3 <= cy <= c['caixa'][3] + 3]
            if len(dentro) == 1 and len(b['linhas']) == len(bdst[dentro[0] - 1]['linhas']):
                melhor = (0, dentro[0])
            else:
                print('  aviso: bloco %s (%s) sem par, pulado' % (k, b['caixa']))
                continue
        usados.add(melhor[1])
        out[melhor[1]] = v
    return out, ''


def juntar_vizinhos(bdst, mapa):
    """o detector às vezes parte uma linha ("Racing" | "Stabilizers (Medium)"): um bloco sem tradução
    colado na mesma linha de um bloco traduzido (fora do cabeçalho) entra nele, para ser apagado junto"""
    for j in list(mapa):
        x0, y0, x1, y1 = bdst[j - 1]['caixa']
        if y0 < 50:
            continue
        for k, c in enumerate(bdst, 1):
            if k in mapa or k == j:
                continue
            X0, Y0, X1, Y1 = c['caixa']
            mesma_linha = min(y1, Y1) - max(y0, Y0) > 0.6 * min(y1 - y0, Y1 - Y0)
            gap = max(X0 - x1, x0 - X1)
            if mesma_linha and gap < 12 and Y1 - Y0 < 30:
                x0, y0, x1, y1 = min(x0, X0), min(y0, Y0), max(x1, X1), max(y1, Y1)
                print('  bloco %d juntado ao %d' % (k, j))
        bdst[j - 1]['caixa'] = [x0, y0, x1, y1]


def main():
    args = sys.argv[1:]
    telas = []
    for a in args:
        if a.startswith('@'):
            telas += ['tela/' + l.strip() for l in open(a[1:]) if l.strip()]
        else:
            telas.append(a)
    cands = specs()
    for tela in telas:
        montar(tela)
        dist, (nome, m, src) = parecida(tela, cands)
        bsrc, bdst = detectar(src), detectar(tela)
        tx = m.TEXTOS(src, bsrc) if callable(m.TEXTOS) else m.TEXTOS
        tx = {k: v for k, v in tx.items()}
        mapa, erro = casar(bsrc, bdst, tx)
        n = os.path.basename(os.path.normpath(tela))
        if mapa is None or dist > 0.06:
            print('%s: NÃO (parecida com %s %s, dif %.3f) %s' % (n, nome, src, dist, erro))
            continue
        juntar_vizinhos(bdst, mapa)
        textos = {k: COMUM.get(v, v) if isinstance(v, str) else v for k, v in mapa.items()}
        itens = itens_de_blocos(bdst, textos, os.path.join(tela, 'pagina.png')) + list(getattr(m, 'ITENS', []))
        out = os.path.join(tela, 'pagina_pt.png')
        gerar(tela, itens, out)
        cortar(tela, out, 'textures/replace/traducao/auto/' + n)
        print('%s: ok como %s (%s, dif %.3f)' % (n, nome, src, dist))


if __name__ == '__main__':
    main()
