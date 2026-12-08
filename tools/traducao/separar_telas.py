# Separa as telas que têm texto em imagem, para traduzir, numa pasta "tela/": uma subpasta por
# print (PrintScreen / Ctrl+P), com o print e as texturas 2D que apareceram pela primeira vez entre o
# print anterior e esse (captura F4 no modo MENUS ligada enquanto você joga).
#
# Como usar:
#   1. No jogo: F4 até "F4 CAPTURA: MENUS"; ande pelos menus e aperte PrintScreen em cada tela que
#      ainda está em inglês (logo que ela aparece).
#   2. py -3 tools/traducao/separar_telas.py [textures/GranTurismo/menus_NN]   (padrão: a última)
#   3. Em tela/<NN_quadro>/ ficam: print.png e as texturas (<chave>.png). Para traduzir uma, faça a
#      imagem em português do mesmo tamanho (ou 2x, 4x...) e salve em
#      textures/replace/traducao/<tela>/<nome>_<chave>.png (só vale com o idioma Português).
import csv
import glob
import json
import os
import re
import shutil
import sys

from PIL import Image


def origem(lba, disco):
    for nome, (ini, tam) in disco.items():
        if ini <= lba < ini + (tam + 2047) // 2048:
            return nome
    return '?'


def main():
    cap = sys.argv[1] if len(sys.argv) > 1 else sorted(glob.glob('textures/GranTurismo/menus_*'))[-1]
    disco = json.load(open('data/disc.json'))
    tex = []
    with open(os.path.join(cap, 'catalog.csv'), newline='') as f:
        for r in csv.DictReader(f):
            if r['kind'] != '2D':
                continue
            tex.append(r)
    if not tex:
        raise SystemExit('nenhuma textura 2D em ' + cap)
    ff = [int(r['first_frame']) for r in tex]
    lo, hi = min(ff), max(ff)
    # o nº do quadro recomeça a cada vez que o jogo abre: só prints da mesma sessão da captura
    # (feitos entre a criação da pasta da captura e a última gravação do catálogo)
    t0 = min(os.path.getmtime(os.path.join(cap, r['file'])) for r in tex) - 120
    t1 = os.path.getmtime(os.path.join(cap, 'catalog.csv')) + 600
    prints = []
    for p in glob.glob('screens/capturas/tela_*_janela.bmp'):
        m = re.search(r'tela_(\d+)_janela', p)
        q = int(m.group(1))
        if lo <= q <= hi + 600 and t0 <= os.path.getmtime(p) <= t1:
            prints.append((q, p))
    prints.sort()
    if not prints:
        raise SystemExit('nenhum print entre os quadros %d e %d (a captura %s)' % (lo, hi, cap))
    os.makedirs('tela', exist_ok=True)
    ant = lo - 1
    lista = []
    for n, (q, p) in enumerate(prints, 1):
        nome = '%02d_%06d' % (n, q)
        dst = os.path.join('tela', nome)
        os.makedirs(dst, exist_ok=True)
        Image.open(p).convert('RGB').save(os.path.join(dst, 'print.png'))
        sel = [r for r in tex if ant < int(r['first_frame']) <= q]
        with open(os.path.join(dst, 'texturas.txt'), 'w', encoding='utf-8') as f:
            f.write('# chave | tamanho | formato | arquivo do disco de onde veio\n')
            for r in sel:
                shutil.copy(os.path.join(cap, r['file']), os.path.join(dst, r['file']))
                o = origem(int(r['cd_lba_start'] or -1), disco) if r['cd_lba_start'] not in ('', '-1') else '?'
                f.write('%s | %sx%s | %s | %s\n' % (r['key'], r['w'], r['h'], r['format'], o))
        lista.append('%s: %d texturas' % (nome, len(sel)))
        ant = q
    print('\n'.join(lista))
    print('-> tela/')


if __name__ == '__main__':
    main()
