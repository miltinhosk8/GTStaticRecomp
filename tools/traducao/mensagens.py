# Tradução dos textos da carteira (MESSAGES.DAT): título e parágrafos de cada teste.
#
#   py -3 tools/traducao/mensagens.py extrair <MESSAGES.DAT do disco> <saida.txt> [--bloco 19]
#   py -3 tools/traducao/mensagens.py montar  <MESSAGES.DAT do disco> <texto.txt> <saida MESSAGES.DAT> [--bloco 19]
#
# MESSAGES.DAT é um pacote "GT-ARC": 24 blocos (offset, tamanho, tamanho) em setores de 2 KB, os
# mesmos textos em 6 idiomas; as carteiras são os blocos 18-23 (18 = inglês americano, o do jogo
# USA; 19 = inglês britânico). Um bloco: tabela de u16 (posição de cada mensagem), e cada mensagem =
# n (parágrafos depois do título), e para o título e cada parágrafo: nº de palavras, e cada palavra
# = tamanho (com o 0 do fim) + texto + 0. O jogo quebra as linhas e justifica sozinho.
# Texto em Latin-1 (é á ã ç...).
#
# Formato do .txt: "### NN" antes de cada mensagem; a 1ª linha é o título, cada linha seguinte é um
# parágrafo (linhas vazias são ignoradas).
import struct
import sys


def entradas(d):
    n = struct.unpack_from('<H', d, 0x0E)[0]
    return [list(struct.unpack_from('<III', d, 0x10 + 12 * i)) for i in range(n)]


def ler_bloco(e):
    n = struct.unpack_from('<H', e, 0)[0] // 2
    offs = [struct.unpack_from('<H', e, 2 * i)[0] for i in range(n)]
    msgs = []
    for o in offs:
        np_ = e[o]; o += 1
        paras = []
        for _ in range(np_ + 1):
            c = e[o]; o += 1
            ws = []
            for _ in range(c):
                l = e[o]
                ws.append(e[o + 1:o + l].rstrip(b'\0').decode('latin1'))
                o += 1 + l
            paras.append(' '.join(ws))
        msgs.append(paras)
    return msgs


def montar_bloco(msgs):
    corpo = bytearray()
    offs = []
    base = 2 * len(msgs)
    for paras in msgs:
        offs.append(base + len(corpo))
        corpo.append(len(paras) - 1)
        for k, p in enumerate(paras):
            ws = [p] if k == 0 else p.split()  # o título é uma "palavra" só (com espaços dentro)
            if len(ws) > 255:
                raise SystemExit('parágrafo com mais de 255 palavras')
            corpo.append(len(ws))
            for w in ws:
                b = w.encode('latin1') + b'\0'
                if len(b) > 255:
                    raise SystemExit('palavra grande demais: ' + w)
                corpo.append(len(b))
                corpo += b
        if len(corpo) % 2:  # cada mensagem termina em posição par, como no original
            corpo.append(0)
    tab = b''.join(struct.pack('<H', o) for o in offs)
    return bytes(tab + corpo)


def ler_txt(path):
    msgs, cur = [], None
    for linha in open(path, encoding='utf-8'):
        linha = linha.rstrip('\n').rstrip('\r')
        if linha.startswith('###'):
            if cur is not None:
                msgs.append(cur)
            cur = []
        elif linha.strip() and cur is not None:
            cur.append(linha.strip())
    if cur is not None:
        msgs.append(cur)
    return msgs


def main():
    a = sys.argv[1:]
    bloco = int(a[a.index('--bloco') + 1]) if '--bloco' in a else 18
    d = open(a[1], 'rb').read()
    ents = entradas(d)
    off, sz, _ = ents[bloco]
    if a[0] == 'extrair':
        msgs = ler_bloco(d[off:off + sz])
        with open(a[2], 'w', encoding='utf-8') as f:
            f.write('# Textos da carteira (bloco %d do MESSAGES.DAT). Traduza cada linha; a 1ª de cada\n'
                    '# mensagem é o título, as outras são parágrafos. Não apague as linhas "###".\n\n' % bloco)
            for i, m in enumerate(msgs, 1):
                f.write('### %02d\n' % i + '\n'.join(m) + '\n\n')
        print('%d mensagens -> %s' % (len(msgs), a[2]))
    elif a[0] == 'montar':
        msgs = ler_txt(a[2])
        orig = ler_bloco(d[off:off + sz])
        if len(msgs) != len(orig):
            raise SystemExit('o texto tem %d mensagens, o original %d' % (len(msgs), len(orig)))
        novo = montar_bloco(msgs)
        out = bytearray(d)
        # espaço: até o próximo bloco; se crescer, ocupa também o lugar do bloco seguinte (o inglês
        # britânico, que o jogo americano não usa)
        fim = ents[bloco + 1][0] if bloco + 1 < len(ents) else len(d)
        if off + len(novo) > fim:
            fim = ents[bloco + 2][0] if bloco + 2 < len(ents) else len(d)
            if off + len(novo) > fim:
                raise SystemExit('a tradução ficou grande demais (%d bytes, cabem %d)' % (len(novo), fim - off))
        out[off:off + len(novo)] = novo
        struct.pack_into('<III', out, 0x10 + 12 * bloco, off, len(novo), len(novo))
        open(a[3], 'wb').write(out)
        print('montado: %s (bloco %d em 0x%x, %d bytes)' % (a[3], bloco, off, len(novo)))


if __name__ == '__main__':
    main()
