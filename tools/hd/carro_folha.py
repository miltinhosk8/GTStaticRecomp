# Folha "real" de um carro: no GT1 o carro é UMA página de textura desenhada com várias paletas,
# uma por parte (roda, lateral, faróis...); cada código de textura (página + paleta) só mostra a
# sua parte. Esta ferramenta monta a folha como ela aparece no jogo (cada parte com a sua paleta),
# para repintar, e instala a folha repintada em TODOS os códigos daquela cor.
#
#   py -3 tools/hd/carro_folha.py listar  <captura>                (F4 no modo CARRO, jogo ao vivo)
#   py -3 tools/hd/carro_folha.py juntar  <captura> <grupo> <saida.png>
#   py -3 tools/hd/carro_folha.py instalar <folha.png> --pasta carros/<nome>
#   py -3 tools/hd/carro_folha.py ampliar <saida.png>               (amplia a folha 4x com a IA)
#
# Um "grupo" é uma cor do carro: as paletas ficam em blocos de 4 linhas na VRAM (ex.: y 280-283).
import csv
import json
import os
import shutil
import subprocess
import sys
import time
from collections import defaultdict

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, 'tools', 'realesrgan', 'realesrgan-ncnn-vulkan.exe')


def grupos(captura):
    rows = list(csv.DictReader(open(os.path.join(captura, 'catalog.csv'), encoding='utf-8')))
    g = defaultdict(list)
    for r in rows:
        if int(r['draws_3d'] or 0) <= 0 or r['format'] not in ('CLUT4', 'CLUT8'):
            continue
        g['%s,%s:%d' % (r['texpage_x'], r['texpage_y'], int(r['clut_y']) // 4)].append(r)
    return g


def listar(captura):
    for k, rs in sorted(grupos(captura).items(), key=lambda kv: -sum(int(r['draws']) for r in kv[1])):
        print('%-14s %2d paletas  %6d desenhos  primeiro quadro %s' %
              (k, len(rs), sum(int(r['draws']) for r in rs), min(int(r['first_frame']) for r in rs)))


def juntar(captura, grupo, saida):
    rs = grupos(captura)[grupo]
    if not rs:
        sys.exit('grupo não encontrado (veja "listar")')
    w, h = int(rs[0]['w']), int(rs[0]['h'])
    folha = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    # as partes mais desenhadas por último (ficam por cima onde duas paletas usam o mesmo lugar)
    for r in sorted(rs, key=lambda r: int(r['draws'])):
        t = Image.open(os.path.join(captura, r['file'])).convert('RGBA')
        u, v, uw, uh = int(r['used_u']), int(r['used_v']), int(r['used_w']), int(r['used_h'])
        folha.alpha_composite(t.crop((u, v, u + uw, v + uh)), (u, v))
    folha.save(saida)
    json.dump({'chaves': [r['key'] for r in rs], 'w': w, 'h': h},
              open(os.path.splitext(saida)[0] + '.json', 'w', encoding='utf-8'), indent=1)
    print('folha: %s (%dx%d, %d paletas)' % (saida, w, h, len(rs)))


def ampliar(folha):
    out = os.path.splitext(folha)[0] + '_4x.png'
    subprocess.run([EXE, '-i', folha, '-o', out, '-n', 'realesrgan-x4plus', '-s', '4'], check=True,
                   capture_output=True)
    shutil.copy(os.path.splitext(folha)[0] + '.json', os.path.splitext(out)[0] + '.json')
    print('ampliada:', out)


def instalar(folha, pasta):
    meta_path = os.path.splitext(folha)[0] + '.json'
    if not os.path.exists(meta_path):
        base = folha.replace('_4x', '').replace('_pintada', '')
        meta_path = os.path.splitext(base)[0] + '.json'
    meta = json.load(open(meta_path, encoding='utf-8'))
    img = Image.open(folha).convert('RGBA')
    k = max(1, round(img.width / meta['w']))
    img = img.resize((meta['w'] * k, meta['h'] * k), Image.LANCZOS)
    replace = os.path.join(ROOT, 'textures', 'replace')
    destino = os.path.join(replace, pasta)
    os.makedirs(destino, exist_ok=True)
    existentes = {os.path.splitext(f)[0][-16:]: os.path.join(d, f) for d, _, fs in os.walk(replace) for f in fs}
    backup = os.path.join(ROOT, 'textures', 'replace_backup', time.strftime('%Y-%m-%d_%H-%M-%S'))
    for key in meta['chaves']:
        dst = existentes.get(key, os.path.join(destino, key + '.png'))
        if os.path.exists(dst):
            os.makedirs(backup, exist_ok=True)
            shutil.copy2(dst, os.path.join(backup, key + '.png'))
        img.save(dst)
    print('instalada em %d códigos (%dx%d); no jogo: F12' % (len(meta['chaves']), img.width, img.height))


if __name__ == '__main__':
    a = sys.argv[1:]
    if a[:1] == ['listar']:
        listar(a[1])
    elif a[:1] == ['juntar']:
        juntar(a[1], a[2], a[3])
    elif a[:1] == ['ampliar']:
        ampliar(a[1])
    elif a[:1] == ['instalar']:
        instalar(a[1], a[a.index('--pasta') + 1] if '--pasta' in a else 'carros')
    else:
        sys.exit(__doc__)
