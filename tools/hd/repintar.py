# Repintar texturas com IA geradora (Gemini, etc.), mantendo o recorte de cada peça.
#
#   py -3 tools/hd/repintar.py preparar <nome> <textura.png ...>   (ex.: as do textures/replace)
#   py -3 tools/hd/repintar.py instalar <nome>
#
# "preparar" cria hd_repintar/<nome>/:
#   <key>.png          a textura (a versão HD atual), para você editar/repintar
#   <key>_guia.png     a mesma com o contorno de cada peça e números (só para orientar: não edite)
#   PROMPT.txt         o texto para colar na IA junto com a imagem
# "instalar" copia de volta para textures/replace as imagens editadas (com backup das atuais),
# conferindo o tamanho e devolvendo a transparência original (fora das peças continua vazio).
import os
import shutil
import sys
import time

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REPLACE = os.path.join(ROOT, 'textures', 'replace')

PROMPT = """Repinte esta textura de carro de videogame (Gran Turismo de PS1) para ficar o mais realista possível.

REGRAS OBRIGATÓRIAS:
- Mantenha EXATAMENTE o mesmo tamanho da imagem ({w}x{h} pixels).
- Não mova, não gire, não redimensione nenhuma peça: cada parte (lateral, frente, traseira, rodas,
  faróis, lanternas, vidros, logos) deve ficar no mesmo lugar e com o mesmo contorno.
- As áreas transparentes/vazias devem continuar vazias.
- Mantenha as mesmas cores principais (a cor da pintura do carro).

O QUE MELHORAR:
- Pintura automotiva metálica com reflexos suaves e brilho.
- Faróis e lanternas com aparência de vidro e lentes.
- Rodas com raios e aro definidos, pneus de borracha.
- Vidros escuros com reflexo.
- Logos, faixas e letras limpos e nítidos.
- Painéis, frisos e grades com detalhe fino.

A imagem "_guia" mostra o contorno de cada peça só como referência: não copie as linhas para o resultado.
"""


def contornos(img):
    # peças = regiões não transparentes; o guia desenha a borda (alfa muda) em vermelho
    a = img.split()[3]
    w, h = img.size
    px = a.load()
    guia = img.copy()
    d = guia.load()
    for y in range(1, h - 1):
        for x in range(1, w - 1):
            on = px[x, y] > 0
            if on and (px[x - 1, y] == 0 or px[x + 1, y] == 0 or px[x, y - 1] == 0 or px[x, y + 1] == 0):
                d[x, y] = (255, 0, 0, 255)
    return guia


def preparar(nome, arquivos):
    out = os.path.join(ROOT, 'hd_repintar', nome)
    os.makedirs(out, exist_ok=True)
    tam = None
    for f in arquivos:
        key = os.path.splitext(os.path.basename(f))[0]
        img = Image.open(f).convert('RGBA')
        tam = img.size
        img.save(os.path.join(out, key + '.png'))
        g = Image.new('RGBA', img.size, (40, 40, 40, 255))
        g.alpha_composite(contornos(img))
        g.convert('RGB').save(os.path.join(out, key + '_guia.png'))
        print('preparado', key, img.size)
    with open(os.path.join(out, 'PROMPT.txt'), 'w', encoding='utf-8') as fp:
        fp.write(PROMPT.format(w=tam[0] if tam else 1024, h=tam[1] if tam else 1024))
    print('pasta:', out)


def instalar(nome):
    pasta = os.path.join(ROOT, 'hd_repintar', nome)
    backup = os.path.join(ROOT, 'textures', 'replace_backup', time.strftime('%Y-%m-%d_%H-%M-%S'))
    n = 0
    existentes = {}
    for d, _, fs in os.walk(REPLACE):
        for f2 in fs:
            existentes.setdefault(os.path.splitext(f2)[0][-16:], os.path.join(d, f2))
    for f in sorted(os.listdir(pasta)):
        key, ext = os.path.splitext(f)
        key = key[-16:]  # o nome pode ter um número na frente: roxo_01_<código>
        if ext.lower() not in ('.png', '.jpg', '.jpeg', '.jfif', '.webp') or len(key) != 16:
            continue
        dst = existentes.get(key, os.path.join(REPLACE, key + '.png'))
        if not os.path.exists(dst):
            print('pulando %s: não há textura com esse código em textures/replace' % f)
            continue
        atual = Image.open(dst).convert('RGBA')
        novo = Image.open(os.path.join(pasta, f)).convert('RGBA')
        if novo.size != atual.size:
            print('%s: a IA mudou o tamanho (%dx%d), ajustando para %dx%d' % (f, *novo.size, *atual.size))
            novo = novo.resize(atual.size, Image.LANCZOS)
        # a transparência é a da textura atual: as peças não podem mudar de contorno
        novo.putalpha(atual.split()[3])
        if novo.tobytes() == atual.tobytes():
            continue
        os.makedirs(backup, exist_ok=True)
        shutil.copy2(dst, os.path.join(backup, key + '.png'))
        novo.save(dst)
        n += 1
        print('instalado', key)
    print('%d texturas instaladas%s; no jogo: F12' % (n, ('; backup em ' + backup) if n else ''))


if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) >= 3 and a[0] == 'preparar':
        preparar(a[1], a[2:])
    elif len(a) == 2 and a[0] == 'instalar':
        instalar(a[1])
    else:
        sys.exit('uso: repintar.py preparar <nome> <texturas.png ...> | instalar <nome>')
