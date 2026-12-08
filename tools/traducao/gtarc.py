# Pacotes "GT-ARC" do disco (ARCADE.DAT, ARCADE2.DAT, GAMEMENU.DAT, PITMENU.DAT...): cabeçalho
# "@(#)GT-ARC\0\0", u16 flags (0x8000 = entradas comprimidas), u16 nº de entradas, e para cada uma
# (posição, tamanho no arquivo, tamanho descomprimido); os dados vêm logo em seguida, sem alinhamento.
#
# Compressão LZ do jogo (a mesma do PSLZ dos executáveis, mas para a frente): um byte de flags
# (bit 0 primeiro); bit 0 = 1 byte literal; bit 1 = cópia: n = byte + 3, d = byte (se d & 0x80:
# d = (d & 0x7F) << 8 | próximo byte), copia n bytes de d + 1 para trás.
#
#   py -3 tools/traducao/gtarc.py listar <arquivo>
#   py -3 tools/traducao/gtarc.py extrair <arquivo> <entrada> <saida.bin>
#   py -3 tools/traducao/gtarc.py trocar <arquivo> <entrada> <dados.bin> <saida>
#       (o arquivo novo não pode passar do tamanho do original: o jogo lê o tamanho do disco)
import struct
import sys

MAGIC = b'@(#)GT-ARC\0\0'


def dec(c):
    o = bytearray()
    i, n = 0, len(c)
    while i < n:
        fl = c[i]
        i += 1
        for b in range(8):
            if i >= n:
                break
            if not (fl >> b) & 1:
                o.append(c[i])
                i += 1
            else:
                if i + 1 >= n:
                    return bytes(o)
                ln = c[i] + 3
                d = c[i + 1]
                i += 2
                if d & 0x80:
                    d = ((d & 0x7F) << 8) | c[i]
                    i += 1
                src = len(o) - d - 1
                for k in range(ln):
                    o.append(o[src + k])
    return bytes(o)


def enc(data):
    # guloso com busca nas posições anteriores do mesmo par de bytes (janela de 32 KB, até 258)
    out = bytearray()
    pos = {}
    i, n = 0, len(data)
    flag_at, bit = -1, 8
    while i < n:
        if bit == 8:
            flag_at = len(out)
            out.append(0)
            bit = 0
        best_len, best_d = 0, 0
        if i + 2 < n:
            key = data[i:i + 3]
            for p in reversed(pos.get(key, [])):
                d = i - p - 1
                if d > 0x7FFF:
                    break
                ln = 3
                while ln < 258 and i + ln < n and data[p + ln] == data[i + ln]:
                    ln += 1
                if ln > best_len or (ln == best_len and d < best_d):
                    best_len, best_d = ln, d
                    if ln == 258:
                        break
        cost = 3 if best_d > 0x7F else 2
        if best_len >= 3 and best_len > cost:
            out[flag_at] |= 1 << bit
            out.append(best_len - 3)
            if best_d > 0x7F:
                out.append(0x80 | (best_d >> 8))
                out.append(best_d & 0xFF)
            else:
                out.append(best_d)
            step = best_len
        else:
            out.append(data[i])
            step = 1
        for k in range(step):
            if i + k + 2 < n:
                pos.setdefault(data[i + k:i + k + 3], []).append(i + k)
        i += step
        bit += 1
    assert dec(bytes(out)) == bytes(data)
    return bytes(out)


def ler(d):
    assert d[:12] == MAGIC, 'não é GT-ARC'
    fl, n = struct.unpack_from('<HH', d, 12)
    es = [struct.unpack_from('<III', d, 16 + 12 * i) for i in range(n)]
    return fl, es


def entrada(d, k):
    fl, es = ler(d)
    o, a, b = es[k]
    e = d[o:o + a]
    return dec(e)[:b] if (fl & 0x8000) and a != b else e


def trocar(d, k, novo):
    fl, es = ler(d)
    partes = [d[o:o + a] for o, a, b in es]
    tams = [b for o, a, b in es]
    c = enc(novo) if fl & 0x8000 else novo
    if (fl & 0x8000) and len(c) >= len(novo):
        c = novo  # não comprimiu: guarda sem compressão (tamanho = tamanho descomprimido)
    partes[k], tams[k] = c, len(novo)
    if fl & 0x8000 and es[0][0] + sum(len(p) for p in partes) > len(d):
        # não coube: recomprime as outras entradas (o compressor daqui costuma ganhar do original)
        for i, (o, a, b) in enumerate(es):
            if i != k and a != b:
                r = enc(dec(partes[i])[:b])
                if len(r) < len(partes[i]):
                    partes[i] = r
    out = bytearray(d[:16 + 12 * len(es)])
    pos = es[0][0]
    out += b'\0' * (pos - len(out))
    for i, p in enumerate(partes):
        struct.pack_into('<III', out, 16 + 12 * i, len(out), len(p), tams[i])
        out += p
    if len(out) > len(d):
        raise SystemExit('ficou %d bytes maior que o original (%d)' % (len(out) - len(d), len(d)))
    out += b'\0' * (len(d) - len(out))
    return bytes(out)


def main():
    a = sys.argv[1:]
    d = open(a[1], 'rb').read()
    if a[0] == 'listar':
        fl, es = ler(d)
        print('flags 0x%x, %d entradas' % (fl, len(es)))
        for i, e in enumerate(es):
            print(i, *e)
    elif a[0] == 'extrair':
        open(a[3], 'wb').write(entrada(d, int(a[2])))
    elif a[0] == 'trocar':
        open(a[4], 'wb').write(trocar(d, int(a[2]), open(a[3], 'rb').read()))
        print('-> ' + a[4])


if __name__ == '__main__':
    main()
