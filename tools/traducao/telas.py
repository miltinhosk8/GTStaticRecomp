# Tradução das telas que são imagens (descrição dos carros, menus com texto desenhado).
#
# Muitas telas do GT1 são uma figura de 640x480 montada com várias páginas de textura (256x256).
# Esta ferramenta junta as páginas de uma captura (F4 no jogo, pasta textures/GranTurismo/<captura>)
# numa imagem só, para você editar/traduzir, e depois corta a imagem editada de volta nas páginas,
# já com o nome certo em textures/replace (F12 no jogo recarrega).
#
#   py -3 tools/traducao/telas.py listar  <pasta da captura>
#   py -3 tools/traducao/telas.py juntar  <pasta da captura> <saida.png> [--paleta X,Y]
#   py -3 tools/traducao/telas.py separar <imagem traduzida.png> [--pasta-replace textures/replace]
#
# "juntar" grava <saida.png> e <saida.json> (de onde veio cada pedaço). A imagem traduzida pode ser
# maior (2x, 4x...: o mesmo múltiplo na largura e na altura) para ficar nítida; o fundo transparente
# (alfa 0) continua transparente no jogo.
import csv
import json
import os
import sys
from collections import defaultdict

from PIL import Image


def ler_catalogo(pasta):
    with open(os.path.join(pasta, 'catalog.csv'), newline='', encoding='utf-8') as f:
        # 'page' (capturada de um F5: página inteira) ou 'upload' (jogo ao vivo: a área que o jogo
        # carregou; o código da textura muda conforme o caso, então use a captura do jogo ao vivo)
        return [r for r in csv.DictReader(f) if r['source'] in ('page', 'upload') and r['format'] == 'CLUT4']


def grupos(rows):
    # páginas desenhadas com a mesma paleta formam uma tela
    g = defaultdict(list)
    for r in rows:
        g[(int(r['clut_x']), int(r['clut_y']))].append(r)
    return g


def listar(pasta):
    for (cx, cy), rs in sorted(grupos(ler_catalogo(pasta)).items(), key=lambda kv: -len(kv[1])):
        pages = sorted({(int(r['texpage_x']), int(r['texpage_y'])) for r in rs})
        print('paleta %d,%d: %d páginas %s' % (cx, cy, len(rs), pages))


def juntar(pasta, saida, paleta=None):
    g = grupos(ler_catalogo(pasta))
    if paleta is None:
        paleta = max(g, key=lambda k: len(g[k]))  # a paleta com mais páginas
    rs = g[paleta]
    x0 = min(int(r['texpage_x']) for r in rs)
    y0 = min(int(r['texpage_y']) for r in rs)
    pecas, W, H = [], 0, 0
    for r in rs:
        # 4 bits: 64 pixels de VRAM = 256 texels na tela
        px = (int(r['texpage_x']) - x0) * 4 + int(r['page_u'])
        py = (int(r['texpage_y']) - y0) + int(r['page_v'])
        uw, uh = int(r['used_w']), int(r['used_h'])
        pecas.append({'key': r['key'], 'file': os.path.join(pasta, r['file']), 'x': px, 'y': py,
                      'used_u': int(r['used_u']), 'used_v': int(r['used_v']), 'w': uw, 'h': uh,
                      'tex_w': int(r['w']), 'tex_h': int(r['h'])})
        W, H = max(W, px + uw), max(H, py + uh)
    img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    for p in pecas:
        t = Image.open(p['file']).convert('RGBA')
        img.alpha_composite(t.crop((p['used_u'], p['used_v'], p['used_u'] + p['w'], p['used_v'] + p['h'])),
                            (p['x'], p['y']))
    img.save(saida)
    base = os.path.splitext(saida)[0]
    with open(base + '.json', 'w', encoding='utf-8') as f:
        json.dump({'paleta': list(paleta), 'largura': W, 'altura': H, 'pecas': pecas}, f, indent=1)
    print('juntado: %s (%dx%d, %d páginas, paleta %d,%d)' % (saida, W, H, len(pecas), paleta[0], paleta[1]))


def separar(imagem, pasta_replace):
    base = os.path.splitext(imagem)[0]
    meta_path = base + '.json'
    if not os.path.exists(meta_path):  # imagem traduzida com outro nome: procura o .json da original
        cands = [f for f in os.listdir(os.path.dirname(imagem) or '.') if f.endswith('.json')]
        if len(cands) != 1:
            sys.exit('não achei o .json da imagem (deixe <nome>.json ao lado, gerado pelo "juntar")')
        meta_path = os.path.join(os.path.dirname(imagem) or '.', cands[0])
    meta = json.load(open(meta_path, encoding='utf-8'))
    img = Image.open(imagem).convert('RGBA')
    k = img.width / meta['largura']
    if abs(k - round(k)) > 1e-6 or abs(img.height / meta['altura'] - k) > 1e-6:
        sys.exit('a imagem precisa ter %dx%d vezes um número inteiro (está %dx%d)' %
                 (meta['largura'], meta['altura'], img.width, img.height))
    k = int(round(k))
    os.makedirs(pasta_replace, exist_ok=True)
    for p in meta['pecas']:
        # a página inteira, ampliada; o pedaço usado vem da imagem traduzida
        orig = Image.open(p['file']).convert('RGBA').resize((p['tex_w'] * k, p['tex_h'] * k), Image.NEAREST)
        parte = img.crop((p['x'] * k, p['y'] * k, (p['x'] + p['w']) * k, (p['y'] + p['h']) * k))
        orig.paste(parte, (p['used_u'] * k, p['used_v'] * k))
        out = os.path.join(pasta_replace, p['key'] + '.png')
        orig.save(out)
        print('gravado', out)
    print('pronto: aperte F12 no jogo para recarregar as texturas')


def main():
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__ if __doc__ else 'uso: listar | juntar | separar')
    if a[0] == 'listar':
        listar(a[1])
    elif a[0] == 'juntar':
        pal = None
        if '--paleta' in a:
            x, y = a[a.index('--paleta') + 1].split(',')
            pal = (int(x), int(y))
        juntar(a[1], a[2], pal)
    elif a[0] == 'separar':
        nome = os.path.splitext(os.path.basename(a[1]))[0].replace('_pt', '')
        pr = a[a.index('--pasta-replace') + 1] if '--pasta-replace' in a else os.path.join('textures', 'replace', 'traducao', nome)
        separar(a[1], pr)
    else:
        sys.exit('comando desconhecido: ' + a[0])


if __name__ == '__main__':
    main()
