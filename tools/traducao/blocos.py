# Acha os blocos de texto claro (cinza/branco, não laranja) de uma página 640x480 montada por
# pagina.py, para traduzir por número em vez de medir caixas à mão.
#   py -3 tools/traducao/blocos.py <tela/NN_quadro> [...]
#   -> pagina_blocos.json (caixas e linhas de cada bloco) e pagina_blocos.png (página 2x numerada)
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage


def detectar(pasta):
    a = np.asarray(Image.open(os.path.join(pasta, 'pagina.png')).convert('RGB'), dtype=np.int16)
    mx, mn = a.max(axis=2), a.min(axis=2)
    m = (mn > 60) & (mx - mn < 40)  # cinza claro: texto (o laranja tem pouco azul)
    # linhas finas horizontais (divisórias) não são texto
    for y in range(480):
        run = best = 0
        for v in m[y]:
            run = run + 1 if v else 0
            best = max(best, run)
        if best > 150:  # um traço contínuo e longo é divisória
            m[y] = False
    lab, n = ndimage.label(ndimage.binary_dilation(m, np.ones((3, 7))))
    caixas = []
    for i, sl in enumerate(ndimage.find_objects(lab), 1):
        y0, y1, x0, x1 = sl[0].start, sl[0].stop, sl[1].start, sl[1].stop
        if (m[y0:y1, x0:x1] & (lab[y0:y1, x0:x1] == i)).sum() < 6:
            continue
        caixas.append([x0, y0, x1, y1])
    # linhas -> parágrafos: caixas com sobreposição horizontal e distância vertical pequena
    caixas.sort(key=lambda c: (c[1], c[0]))
    blocos = []
    for c in caixas:
        for b in reversed(blocos):
            u = b['linhas'][-1]
            alinhado = abs(c[0] - b['caixa'][0]) < 12 or abs((c[0] + c[2]) / 2 - (u[0] + u[2]) / 2) < 8
            if (0 <= c[1] - u[3] <= 6 and min(c[2], b['caixa'][2]) - max(c[0], b['caixa'][0]) > 0 and alinhado
                    and abs((c[3] - c[1]) - (u[3] - u[1])) <= 3):
                b['linhas'].append(c)
                bc = b['caixa']
                b['caixa'] = [min(bc[0], c[0]), min(bc[1], c[1]), max(bc[2], c[2]), max(bc[3], c[3])]
                break
            # mesma linha (palavras separadas): junta se a distância é de um espaço
            if abs(c[1] - u[1]) <= 3 and min(c[3], u[3]) - max(c[1], u[1]) > 4 and 0 <= c[0] - u[2] <= 10:
                u[2] = max(u[2], c[2])
                u[1] = min(u[1], c[1])
                u[3] = max(u[3], c[3])
                bc = b['caixa']
                b['caixa'] = [min(bc[0], c[0]), min(bc[1], c[1]), max(bc[2], c[2]), max(bc[3], c[3])]
                break
        else:
            blocos.append({'caixa': list(c), 'linhas': [list(c)]})
    for b in blocos:
        sel = a[b['caixa'][1]:b['caixa'][3], b['caixa'][0]:b['caixa'][2]]
        mm = m[b['caixa'][1]:b['caixa'][3], b['caixa'][0]:b['caixa'][2]]
        b['cor'] = [int(v) for v in sel[mm].max(axis=0)] if mm.any() else [200, 200, 200]
    json.dump(blocos, open(os.path.join(pasta, 'pagina_blocos.json'), 'w'), indent=0)
    im = Image.open(os.path.join(pasta, 'pagina.png')).convert('RGB').resize((1280, 960), Image.NEAREST)
    d = ImageDraw.Draw(im)
    f = ImageFont.truetype('C:/Windows/Fonts/arialbd.ttf', 18)
    for i, b in enumerate(blocos, 1):
        x0, y0, x1, y1 = [v * 2 for v in b['caixa']]
        d.rectangle([x0 - 2, y0 - 2, x1 + 2, y1 + 2], outline=(0, 160, 255), width=2)
        d.text((x0 - 2, y0 - 20), str(i), font=f, fill=(0, 255, 255))
    im.save(os.path.join(pasta, 'pagina_blocos.png'))
    return blocos


if __name__ == '__main__':
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from pagina import montar
    for p in sys.argv[1:]:
        if not os.path.exists(os.path.join(p, 'pagina.json')):
            montar(p)
        print(p, len(detectar(p)), 'blocos')
