# Tradução das tabelas de frases curtas do MESSAGES.DAT (menus, memory card, ajuste do carro,
# textos da corrida). O jogo acha cada frase pela posição fixa dela no bloco, então a tradução
# tem de caber no espaço da original (o texto mais os zeros que sobram até a próxima frase).
#
#   py -3 tools/traducao/tabelas.py extrair <MESSAGES.DAT original> <bloco> <saida.txt>
#   py -3 tools/traducao/tabelas.py aplicar <MESSAGES.DAT de entrada> <bloco> <texto.txt> <saida MESSAGES.DAT>
#
# Formato do .txt: uma frase por linha:  posição | espaço | inglês | português
# (português vazio = deixa em inglês). "\x85" é o "..." do jogo; "%d", "%4d" etc. devem ficar.
import re
import struct
import sys


def entradas(d):
    n = struct.unpack_from('<H', d, 0x0E)[0]
    return [list(struct.unpack_from('<III', d, 0x10 + 12 * i)) for i in range(n)]


def frases(e):
    out = []
    for m in re.finditer(rb'[^\x00]+', e):
        out.append([m.start(), m.group()])
    for i, f in enumerate(out):
        fim = out[i + 1][0] if i + 1 < len(out) else len(e)
        f.append(fim - f[0] - 1)  # espaço para texto (deixa ao menos um 0)
    return out


def enc(s):
    return s.replace('...', '\x85').encode('latin1')


def dec(b):
    return b.decode('latin1').replace('\x85', '...')


def main():
    a = sys.argv[1:]
    d = open(a[1], 'rb').read()
    bloco = int(a[2])
    off, sz, _ = entradas(d)[bloco]
    e = d[off:off + sz]
    if a[0] == 'extrair':
        with open(a[3], 'w', encoding='utf-8') as f:
            f.write('# bloco %d: posição | espaço (letras) | inglês | português\n' % bloco)
            for pos, txt, esp in frases(e):
                f.write('%d|%d|%s|\n' % (pos, esp, dec(txt)))
        print('%d frases -> %s' % (len(frases(e)), a[3]))
    elif a[0] == 'aplicar':
        out = bytearray(d)
        n = erros = 0
        for linha in open(a[3], encoding='utf-8'):
            if linha.startswith('#') or not linha.strip():
                continue
            pos, esp, en, pt = linha.rstrip('\n').rstrip('\r').split('|', 3)
            pos, esp = int(pos), int(esp)
            if not pt.strip():
                continue
            b = enc(pt)
            if len(b) > esp:
                print('não cabe (%d de %d): %s -> %s' % (len(b), esp, en, pt))
                erros += 1
                continue
            out[off + pos:off + pos + esp + 1] = b + b'\0' * (esp + 1 - len(b))
            n += 1
        open(a[4], 'wb').write(out)
        print('%d frases traduzidas, %d não couberam -> %s' % (n, erros, a[4]))


if __name__ == '__main__':
    main()
