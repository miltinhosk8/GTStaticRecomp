# Transfere o detalhe de folhas repintadas (Gemini etc.) para as outras paletas e cores do mesmo
# carro, sem mudar as cores delas. Todas as paletas usam a mesma página de textura, então o detalhe
# (bordas, frisos, lentes, textura da pintura) vale para todas; só as cores mudam.
#
#   py -3 tools/hd/transferir_detalhe.py --fontes <folhas repintadas...> --alvos <pasta ou arquivos...>
#                                       [--forca 1.0] [--raio 3]
#
# Detalhe = luminosidade da fonte menos a mesma desfocada (passa-alta), média de todas as fontes;
# é somado à luminosidade de cada alvo (cor e transparência do alvo ficam como estão).
# Backup dos alvos em textures/replace_backup/<data-hora>_detalhe.
import os
import shutil
import sys
import time

from PIL import Image, ImageChops, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def args():
    a = sys.argv[1:]
    fontes, alvos, forca, raio, modo = [], [], 1.0, 3.0, None
    i = 0
    while i < len(a):
        if a[i] == '--fontes': modo = 'f'
        elif a[i] == '--alvos': modo = 'a'
        elif a[i] == '--forca': forca = float(a[i + 1]); i += 1
        elif a[i] == '--raio': raio = float(a[i + 1]); i += 1
        else:
            lst = fontes if modo == 'f' else alvos
            if os.path.isdir(a[i]):
                lst += [os.path.join(d, f) for d, _, fs in os.walk(a[i]) for f in fs if f.lower().endswith('.png')]
            else:
                lst.append(a[i])
        i += 1
    return fontes, alvos, forca, raio


def main():
    fontes, alvos, forca, raio = args()
    if not fontes or not alvos:
        sys.exit('uso: transferir_detalhe.py --fontes <repintadas...> --alvos <pasta/arquivos> [--forca 1] [--raio 3]')
    alvos = [p for p in alvos if os.path.abspath(p) not in {os.path.abspath(f) for f in fontes}]
    size = Image.open(alvos[0]).size
    # detalhe médio das fontes (valores em torno de 128)
    acc = None
    for f in fontes:
        y = Image.open(f).convert('L').resize(size, Image.LANCZOS)
        hp = ImageChops.subtract(y, y.filter(ImageFilter.GaussianBlur(raio)), scale=1, offset=128)
        acc = hp if acc is None else ImageChops.blend(acc, hp, 1.0 / (fontes.index(f) + 1))
    det = acc.point(lambda v: max(0, min(255, int(128 + (v - 128) * forca))))
    backup = os.path.join(ROOT, 'textures', 'replace_backup', time.strftime('%Y-%m-%d_%H-%M-%S') + '_detalhe')
    os.makedirs(backup, exist_ok=True)
    for p in alvos:
        img = Image.open(p).convert('RGBA')
        if img.size != size:
            d2 = det.resize(img.size, Image.LANCZOS)
        else:
            d2 = det
        shutil.copy2(p, backup)
        r, g, b, a = img.split()
        # soma o detalhe em cada canal (mantém a cor: mesma soma nos três)
        out = [ImageChops.add(ImageChops.subtract(c, d2.point(lambda v: max(0, 128 - v))),
                              d2.point(lambda v: max(0, v - 128))) for c in (r, g, b)]
        Image.merge('RGBA', (*out, a)).save(p)
        print('detalhe ->', os.path.relpath(p, ROOT))
    print('%d texturas; backup em %s; no jogo: F12' % (len(alvos), backup))


if __name__ == '__main__':
    main()
