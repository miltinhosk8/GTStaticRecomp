"""Escreve um texto com as fontes do Gran Turismo 1 e salva como PNG.

    python tools/fonte/escrever.py "Sair do jogo? Ação" saida.png [--fonte pequena|media|grande]
                                    [--espaco 1] [--escala 2]

Usa fonte_gt1.json (tabela das letras, tirada da RAM do jogo) e as duas camadas da pagina de
fonte (VRAM 320,0): pagina_fonte_camada_baixa.png (fontes pequena e media) e
pagina_fonte_camada_alta.png (fonte grande).

Como o jogo posiciona cada letra (conferido com as posicoes reais desenhadas pelo jogo):
  - a imagem da letra e o recorte u,v,w,h da pagina;
  - ela e desenhada em (caneta_x, topo_da_linha + y);
  - a caneta anda "avanco" + espacamento (0 ou 1, depende do texto; o padrao do jogo e 1).
Os codigos das letras sao os do Windows-1252 (o mesmo de "Ação", "ç", "õ"...).
"""
import argparse
import json
import os
import struct
import zlib

AQUI = os.path.dirname(os.path.abspath(__file__))


def ler_png(caminho):
    d = open(caminho, 'rb').read()
    i, idat = 8, b''
    while i < len(d):
        n, t = struct.unpack_from('>I4s', d, i)
        corpo = d[i + 8:i + 8 + n]
        if t == b'IHDR':
            w, h, prof, tipo = struct.unpack_from('>IIBB', corpo)
        elif t == b'IDAT':
            idat += corpo
        i += 12 + n
    bpp = 4 if tipo == 6 else 3
    raw = zlib.decompress(idat)
    stride, p, ant, linhas = w * bpp, 0, bytearray(w * bpp), []
    for _ in range(h):
        f = raw[p]; p += 1
        ln = bytearray(raw[p:p + stride]); p += stride
        for x in range(stride):
            a = ln[x - bpp] if x >= bpp else 0
            b = ant[x]
            c = ant[x - bpp] if x >= bpp else 0
            if f == 1: ln[x] = (ln[x] + a) & 255
            elif f == 2: ln[x] = (ln[x] + b) & 255
            elif f == 3: ln[x] = (ln[x] + (a + b) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                ln[x] = (ln[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        linhas.append([tuple(ln[k * bpp:k * bpp + bpp]) + ((255,) if bpp == 3 else ()) for k in range(w)])
        ant = ln
    return linhas


def salvar_png(caminho, img):
    h, w = len(img), len(img[0])
    raw = b''.join(b'\0' + bytes(c for px in linha for c in px) for linha in img)
    def bloco(t, dados):
        return struct.pack('>I', len(dados)) + t + dados + struct.pack('>I', zlib.crc32(t + dados) & 0xffffffff)
    open(caminho, 'wb').write(b'\x89PNG\r\n\x1a\n' + bloco(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
                              bloco(b'IDAT', zlib.compress(raw, 9)) + bloco(b'IEND', b''))


def escrever(texto, fonte='media', espaco=1):
    tab = json.load(open(os.path.join(AQUI, 'fonte_gt1.json')))['fontes'][fonte]
    camada = 'alta' if tab['camada'] == 'high' else 'baixa'
    pagina = ler_png(os.path.join(AQUI, 'pagina_fonte_camada_%s.png' % camada))
    letras = tab['caracteres']
    codigos = texto.encode('cp1252', errors='replace')
    largura = sum(letras[str(c)]['avanco'] + espaco for c in codigos) + 16
    altura = max(g['y'] + g['h'] for g in letras.values()) + 2
    img = [[(0, 0, 0, 0)] * largura for _ in range(altura)]
    img = [list(r) for r in img]
    caneta = 0
    for c in codigos:
        g = letras[str(c)]
        for y in range(g['h']):
            for x in range(g['w']):
                px = pagina[g['v'] + y][g['u'] + x]
                if px[3]:
                    img[g['y'] + y][caneta + x] = px
        caneta += g['avanco'] + espaco
    # corta a sobra da direita
    usado = max((x for linha in img for x, p in enumerate(linha) if p[3]), default=0) + 1
    return [linha[:usado] for linha in img]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('texto')
    ap.add_argument('saida')
    ap.add_argument('--fonte', default='media', choices=['pequena', 'media', 'grande'])
    ap.add_argument('--espaco', type=int, default=1, help='espaco extra entre letras (o jogo usa 0 ou 1)')
    ap.add_argument('--escala', type=int, default=1, help='aumenta a imagem (pixel a pixel) para ver melhor')
    a = ap.parse_args()
    img = escrever(a.texto, a.fonte, a.espaco)
    if a.escala > 1:
        img = [[p for p in linha for _ in range(a.escala)] for linha in img for _ in range(a.escala)]
    salvar_png(a.saida, img)
    print('salvo %s (%dx%d)' % (a.saida, len(img[0]), len(img)))


if __name__ == '__main__':
    main()
