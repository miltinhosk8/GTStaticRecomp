# Telas principais e de usados das concessionárias (capturadas pelo roteiro de teste no mapa).
# Coordenadas na página 640x480.
B = (205, 205, 205)


def t(txt, caixa, tam, fonte='negrito', cor=B, alinhar='centro', linha=None, apagar=None):
    it = {'texto': txt, 'caixa': caixa, 'tam': tam, 'fonte': fonte, 'cor': cor, 'alinhar': alinhar}
    if linha:
        it['linha'] = linha
    return [{'apagar': apagar or caixa}, it]


def circulos(nv, us, esp=None, tam=15):
    out = t('CARRO\nNOVO', nv, tam, linha=tam + 4) + t('CARRO\nUSADO', us, tam, linha=tam + 4)
    if esp:
        out += t('MODELO\nESPECIAL', esp, tam - 2, linha=tam + 2)
    return out


PRINCIPAL = t('PRINCIPAL', (480, 25, 606, 46), 17.5, alinhar='dir', cor=(215, 215, 215), apagar=(538, 24, 608, 46))

PAGINAS = {
    # Honda/Acura: principal
    'tela/448_004445': (PRINCIPAL + circulos((110, 111, 178, 157), (240, 110, 314, 158), (362, 112, 458, 154))),
    # Honda/Acura: usados (COMPRAR / VENDER e o título grande sobre a foto)
    'tela/449_004555': (t('USADOS', (480, 23, 607, 44), 17.5, cor=(215, 215, 215), alinhar='dir', apagar=(537, 21, 609, 44))
                        + t('COMPRAR', (129, 114, 224, 147), 13.5) + t('VENDER', (478, 112, 576, 143), 14)
                        + t('CARRO USADO', (105, 336, 600, 394), 34, fonte='preto', cor=(215, 215, 215), apagar=(105, 334, 600, 394))),
    # Mazda: principal (o quarto círculo, MAZDA SPEED, é marca: fica)
    'tela/588_010162': (PRINCIPAL + t('CARRO\nNOVO', (110, 288, 178, 334), 15, fonte='preto', linha=19)
                        + t('CARRO\nUSADO', (240, 289, 315, 336), 15, fonte='preto', linha=19)
                        + t('MODELO\nESPECIAL', (360, 290, 461, 331), 13.5, fonte='preto', linha=18)),
    # Dodge: principal
    'tela/450_004820': (PRINCIPAL + t('CARRO\nNOVO', (110, 288, 178, 334), 15, linha=19)
                        + t('PREPA-\nRAÇÃO', (240, 288, 312, 334), 14, linha=18)
                        + t('VENDER\nCARRO', (378, 285, 445, 333), 14, linha=18)),
}
