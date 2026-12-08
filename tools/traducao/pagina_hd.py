# Página de menu traduzida em 4x: amplia a página original com IA (Real-ESRGAN), apaga os textos em
# inglês e escreve o português com fonte nítida nas mesmas posições.
#
#   from pagina_hd import gerar
#   gerar('tela/20_004505', itens, 'saida.png')
#
# itens: lista de dicts, coordenadas na página 640x480:
#   {'apagar': (x0, y0, x1, y1)}                       pinta de preto (some o texto antigo)
#   {'texto': '...', 'caixa': (x0, y0, x1, y1), 'fonte': 'regular'|'negrito', 'tam': 13,
#    'cor': (200,200,200), 'alinhar': 'esq'|'dir'|'centro', 'linha': 16, 'apagar': True}
#   O texto quebra sozinho na largura da caixa; se não couber na altura, a fonte diminui.
import os
import subprocess
import tempfile

from PIL import Image, ImageDraw, ImageFont

S = 4
RAIZ = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ESRGAN = os.path.join(RAIZ, 'tools', 'realesrgan', 'realesrgan-ncnn-vulkan.exe')
FONTES = {'regular': 'C:/Windows/Fonts/arial.ttf', 'negrito': 'C:/Windows/Fonts/arialbd.ttf',
          'preto': 'C:/Windows/Fonts/ariblk.ttf'}


def ampliar(pagina):
    with tempfile.TemporaryDirectory() as t:
        src, dst = os.path.join(t, 'in.png'), os.path.join(t, 'out.png')
        Image.open(pagina).convert('RGB').save(src)
        subprocess.run([ESRGAN, '-i', src, '-o', dst, '-s', '4', '-n', 'realesrgan-x4plus'],
                       check=True, capture_output=True, cwd=os.path.dirname(ESRGAN))
        return Image.open(dst).convert('RGB')


def quebrar(txt, fonte, larg):
    linhas = []
    for par in txt.split('\n'):
        atual = ''
        for p in par.split():
            t = (atual + ' ' + p).strip()
            if fonte.getlength(t) <= larg or not atual:
                atual = t
            else:
                linhas.append(atual)
                atual = p
        linhas.append(atual)
    return linhas


def escrever(d, it):
    x0, y0, x1, y1 = [v * S for v in it['caixa']]
    tam = it.get('tam', 13)
    linha = it.get('linha', tam + 3)
    while True:
        f = ImageFont.truetype(FONTES[it.get('fonte', 'regular')], tam * S)
        ls = quebrar(it['texto'], f, x1 - x0)
        alt = linha * S * (len(ls) - 1) + tam * S
        largura_ok = all(f.getlength(l) <= x1 - x0 for l in ls)
        if (alt <= y1 - y0 + 2 * S and largura_ok) or tam <= 7:
            break
        tam -= 0.5
        linha = max(tam + 2, linha - 0.5)
    cor = tuple(it.get('cor', (200, 200, 200)))
    y = y0
    if it.get('meio'):  # centraliza na altura da caixa
        y = y0 + ((y1 - y0) - alt) // 2
    for l in ls:
        w = f.getlength(l)
        x = x0 if it.get('alinhar', 'esq') == 'esq' else (x1 - w if it['alinhar'] == 'dir' else x0 + (x1 - x0 - w) / 2)
        d.text((x, y), l, font=f, fill=cor, anchor='la')
        y += linha * S


def botao(im, d, it):
    """texto escuro sobre um botão colorido (círculo laranja): pinta a caixa com a cor do botão e
    escreve por cima na cor do texto original"""
    import numpy as np
    x0, y0, x1, y1 = [int(v * S) for v in it['botao']]
    a = np.asarray(im.crop((x0, y0, x1, y1)), dtype=np.int16).reshape(-1, 3)
    lum = a.sum(axis=1)
    fundo = tuple(int(v) for v in np.median(a[lum >= np.percentile(lum, 55)], axis=0))
    letra = tuple(int(v) for v in np.median(a[lum <= np.percentile(lum, 12)], axis=0))
    # pinta só dentro da forma laranja (círculo, botão arredondado): pixel com laranja à esquerda e à
    # direita na mesma linha, e acima e abaixo na mesma coluna
    # (com folga de 12 px: a letra antiga pode passar da caixa e ainda estar dentro do círculo)
    g = 12 * S
    x0, y0 = max(0, x0 - g), max(0, y0 - g)
    x1, y1 = min(im.width, x1 + g), min(im.height, y1 + g)
    reg = np.asarray(im.crop((x0, y0, x1, y1))).astype(np.int16)
    lar = (reg[..., 0] > 60) & (reg[..., 0] - reg[..., 2] > 40)
    h, w = lar.shape
    esq = np.maximum.accumulate(lar, axis=1)
    dir_ = np.maximum.accumulate(lar[:, ::-1], axis=1)[:, ::-1]
    cima = np.maximum.accumulate(lar, axis=0)
    baixo = np.maximum.accumulate(lar[::-1], axis=0)[::-1]
    dentro = esq & dir_ & cima & baixo
    out = reg.copy()
    out[dentro] = fundo
    im.paste(Image.fromarray(out.astype(np.uint8)), (x0, y0))
    d = ImageDraw.Draw(im)
    tam = it.get('tam', 13)
    while True:
        f = ImageFont.truetype(FONTES['negrito'], tam * S)
        if max(f.getlength(l) for l in it['texto'].split('\n')) <= (x1 - x0) * 0.95 or tam <= 6:
            break
        tam -= 0.5
    d.multiline_text(((x0 + x1) / 2, (y0 + y1) / 2), it['texto'], font=f, fill=letra, anchor='mm',
                     align='center', spacing=0)


def trocar(im, d, it):
    """texto claro sobre preto numa caixa fixa: usa a cor mais clara do original (aceso ou apagado)"""
    import numpy as np
    x0, y0, x1, y1 = [int(v * S) for v in it['trocar']]
    a = np.asarray(im.crop((x0, y0, x1, y1)), dtype=np.int16).reshape(-1, 3)
    lum = a.sum(axis=1)
    cor = tuple(int(v) for v in np.median(a[lum >= np.percentile(lum, 97)], axis=0))
    d.rectangle([x0, y0, x1, y1], fill=(0, 0, 0))
    tam = it.get('tam', 14)
    f = ImageFont.truetype(FONTES['negrito'], tam * S)
    d.text((x0 + 2 * S, (y0 + y1) / 2), it['texto'], font=f, fill=cor, anchor='lm')


def apagar(im, r):
    """apaga o texto (cinza/branco) na caixa sem tocar no laranja (anéis dos botões, barras, caixas)"""
    import numpy as np
    x0, y0, x1, y1 = [int(round(v * S)) for v in r]
    x0, y0 = max(0, x0), max(0, y0)
    x1, y1 = min(im.width, x1), min(im.height, y1)
    if x1 <= x0 or y1 <= y0:
        return
    a = np.asarray(im.crop((x0, y0, x1, y1))).astype(np.int16)
    lar = (a[..., 0] > 70) & (a[..., 0] - a[..., 2] > 45)
    # cresce o laranja 1 pixel para não deixar halo cinza na borda do anel
    from scipy import ndimage
    lar = ndimage.binary_dilation(lar, iterations=1) & (a[..., 0] - a[..., 2] > 20)
    out = a.copy()
    # fundo de foto (não preto) em volta da caixa: preenche com a imagem ao redor em vez de preto
    m = 3 * S
    bx0, by0 = max(0, x0 - m), max(0, y0 - m)
    bx1, by1 = min(im.width, x1 + m), min(im.height, y1 + m)
    big = np.asarray(im.crop((bx0, by0, bx1, by1))).astype(np.float32)
    borda = np.ones(big.shape[:2], bool)
    borda[y0 - by0:y1 - by0, x0 - bx0:x1 - bx0] = False
    laranja = (big[..., 0] > 70) & (big[..., 0] - big[..., 2] > 45)
    fonte = borda & ~laranja
    if fonte.sum() > 20 and big[fonte].mean() > 12:
        buraco = ~borda
        buraco[y0 - by0:y1 - by0, x0 - bx0:x1 - bx0] &= ~lar
        f = big.copy()
        f[borda & laranja] = big[fonte].mean(axis=0)  # o anel laranja não escorre para dentro
        f[buraco] = big[fonte].mean(axis=0)
        # difusão: cada pixel do buraco vira a média dos vizinhos (vai da borda para dentro)
        from scipy import ndimage
        k = np.array([[0, 1, 0], [1, 0, 1], [0, 1, 0]], np.float32) / 4
        for _ in range(int(max(y1 - y0, x1 - x0) * 1.2)):
            for c in range(3):
                viz = ndimage.convolve(f[..., c], k, mode='nearest')
                f[..., c][buraco] = viz[buraco]
        out = f[y0 - by0:y1 - by0, x0 - bx0:x1 - bx0]
        out[lar] = a[lar]
    else:
        out[~lar] = 0
    im.paste(Image.fromarray(np.clip(out, 0, 255).astype(np.uint8)), (x0, y0))


def caixas_de(itens):
    """caixas (na página 640x480) onde o texto foi trocado: o jogo compara só elas nas outras marcas"""
    out = []
    for it in itens:
        for k in ('apagar', 'botao', 'trocar'):
            r = it.get(k)
            if isinstance(r, (tuple, list)):
                g = 5 if k == 'botao' else 0  # o botão inteiro (o texto antigo pode passar da caixa)
                out.append([float(r[0]) - g, float(r[1]) - g, float(r[2]) + g, float(r[3]) + g])
        if 'texto' in it and 'caixa' in it and 'botao' not in it and 'trocar' not in it:
            out.append([float(v) for v in it['caixa']])
    return out


def gerar(pasta, itens, saida, base=None):
    import json
    json.dump(caixas_de(itens), open(os.path.splitext(saida)[0] + '_caixas.json', 'w'))
    im = base if base is not None else ampliar(os.path.join(pasta, 'pagina.png'))
    d = ImageDraw.Draw(im)
    for it in itens:
        if 'botao' in it:
            botao(im, d, it)
        elif 'trocar' in it:
            trocar(im, d, it)
    for it in itens:
        r = it.get('apagar')
        if isinstance(r, tuple) or isinstance(r, list):
            apagar(im, r)
        elif r and 'caixa' in it:
            apagar(im, it['caixa'])
    for it in itens:
        if 'texto' in it and 'botao' not in it and 'trocar' not in it:
            escrever(d, it)
    im.save(saida)
    return im


def limite_direita(pag, x, y0, y1):
    """primeiro elemento laranja (caixa, barra, círculo) à direita de x nas linhas y0..y1"""
    import numpy as np
    a = pag[int(y0):int(y1) + 1, int(x):]
    lar = (a[..., 0] > 120) & (a[..., 1] > 50) & (a[..., 2] < 60) & (a[..., 0] - a[..., 2] > 80)
    cols = np.where(lar.any(axis=0))[0]
    return x + cols[0] - 5 if len(cols) else 634


def itens_de_blocos(blocos, textos, pagina=None):
    """textos: {nº do bloco: 'português'} ou {nº: {'texto':..., 'tam':..., 'fonte':..., 'caixa':...}}.
    Tamanho, alinhamento e quebra saem do bloco original (pagina_blocos.json de blocos.py)."""
    import numpy as np
    pag = np.asarray(Image.open(pagina).convert('RGB'), dtype=np.int16) if pagina else None
    itens = []
    for n, v in textos.items():
        b = blocos[int(n) - 1]
        v = {'texto': v} if isinstance(v, str) else dict(v)
        x0, y0, x1, y1 = b['caixa']
        x0, y0, x1, y1 = x0 + 3, y0 + 1, x1 - 3, y1 - 1  # tira a margem da dilatação
        linhas = b['linhas']
        # texto apagado (escuro) pode ter letras abaixo do limiar do detector: estende para os lados
        # enquanto houver cinza (mesmo escuro) encostado
        ex0, ex1 = x0 - 2, x1 + 2
        if pag is not None and len(linhas) < 3:
            def cinza(x):
                c = pag[int(y0):int(y1) + 1, int(x)]
                mn, mx = c.min(axis=1), c.max(axis=1)
                return ((mn > 22) & (mx - mn < 22)).any()
            vazio = 0
            while ex0 > 1 and vazio < 4 and x0 - ex0 < 30:
                ex0 -= 1
                vazio = 0 if cinza(ex0) else vazio + 1
            vazio = 0
            while ex1 < 638 and vazio < 4 and ex1 - x1 < 30:
                ex1 += 1
                vazio = 0 if cinza(ex1) else vazio + 1
        itens.append({'apagar': (ex0, y0 - 2, ex1, y1 + 2)})
        if ex0 < x0 - 6:  # o texto começa onde começava o original (a parte escura também)
            x0 = ex0 + 4
        hl = (linhas[0][3] - linhas[0][1]) - 2 if len(linhas) > 1 else (y1 - y0)
        caps = v['texto'] == v['texto'].upper()
        if len(linhas) >= 3:  # parágrafo de descrição
            passo = (linhas[-1][1] - linhas[0][1]) / (len(linhas) - 1)
            it = {'caixa': (x0, y0, max(x1, 630), y1 + 8), 'tam': passo * 0.82, 'linha': passo, 'fonte': 'regular'}
        else:
            nl = v['texto'].count('\n') + 1
            passo = (linhas[-1][1] - linhas[0][1]) / (len(linhas) - 1) if len(linhas) > 1 else hl + 4
            tam = hl / (0.78 if caps else 0.98)
            larg = x1 - x0
            centro = x0 + larg / 2
            if x1 > 560 and y1 < 50:  # cabeçalho da direita
                it = {'caixa': (x1 - max(larg * 1.6, 230), y0, x1, y1 + 2), 'alinhar': 'dir'}
            elif v.get('alinhar') == 'centro' or b.get('centro'):
                w = larg * 1.12
                it = {'caixa': (centro - w / 2, y0, centro + w / 2, y1 + 2), 'alinhar': 'centro'}
            else:
                dir_ = x0 + max(larg * 1.6, larg + 40)
                if pag is not None:
                    dir_ = min(dir_, limite_direita(pag, x1 + 2, y0, y1))
                # cabe em até uma linha a mais (quebra sozinho se for comprido)
                it = {'caixa': (x0, y0, max(dir_, x1), y1 + 2 + max(nl - len(linhas), 1) * passo)}
            if x0 > 300 and 50 < y0 < 100 and len(linhas) == 1:  # título da peça: mesmo tamanho em todas
                tam = 16.5
            it.update({'tam': tam, 'linha': passo, 'fonte': 'negrito'})
        cor = tuple(min(255, int(c * 1.05)) for c in b['cor'])
        it['cor'] = cor
        it.update({k: v[k] for k in v if k != 'texto'})
        it['texto'] = v['texto']
        itens.append(it)
    return itens
