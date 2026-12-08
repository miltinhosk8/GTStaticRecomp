# Oficina: os 8 jogos de pneus (Aston Martin, telas 74 a 81). A numeração dos blocos muda de tela
# para tela (a grade Hard/Soft), então os textos saem da posição de cada bloco.
PNEUS = {
    'tela/74_016583': ('Slick de competição duro/duro', 'comp', 'Duro', 'Duro',
        'Pneus de competição específicos, sem nenhum sulco. O jogo tem 4 pneus, e os dianteiros e traseiros são '
        'todos de composto duro. Pneus duros não têm tanta aderência quanto os macios, mas gastam menos e por '
        'isso servem para provas longas.'),
    'tela/75_016721': ('Slick de competição duro/macio', 'comp', 'Duro', 'Macio',
        'Neste jogo, os pneus dianteiros são duros e os traseiros macios. Como a traseira tem mais aderência que '
        'a dianteira, o carro tende ao subesterço: a frente escorrega e a traseira segura. É uma boa combinação '
        'para equilibrar carros como os de tração traseira muito potentes, com forte sobre-esterço.'),
    'tela/76_016828': ('Slick de competição macio/duro', 'comp', 'Macio', 'Duro',
        'Este jogo tem pneus dianteiros macios e traseiros duros. Como a dianteira tem mais aderência que a '
        'traseira, o carro tende ao sobre-esterço: a frente segura e a traseira escorrega. É uma boa combinação '
        'para carros com forte subesterço, como os de tração dianteira (FF).'),
    'tela/77_017060': ('Slick de competição macio/macio', 'comp', 'Macio', 'Macio',
        'Jogo de 4 pneus slick de competição, sem sulcos. Os dianteiros e traseiros são de composto macio, de alta '
        'aderência. Pneus macios agarram bem, mas gastam rápido. Por isso servem para provas curtas.'),
    'tela/78_017222': ('Semicompetição macio/macio', 'semi', 'Macio', 'Macio',
        'Jogo de 4 pneus semicompetição. Os dianteiros e traseiros são de composto macio, de alta aderência. Pneus '
        'macios agarram bem, mas gastam rápido. Por isso servem para provas curtas.'),
    'tela/79_017365': ('Semicompetição macio/duro', 'semi', 'Macio', 'Duro',
        'Neste jogo, os pneus dianteiros são macios e os traseiros duros. Como a dianteira tem mais aderência que '
        'a traseira, o carro tende ao sobre-esterço: a frente segura e a traseira escorrega. É uma boa combinação '
        'para carros com forte subesterço, como os de tração dianteira (FF).'),
    'tela/80_017594': ('Semicompetição duro/macio', 'semi', 'Duro', 'Macio',
        'Este jogo tem pneus dianteiros duros e traseiros macios. Como a traseira tem mais aderência que a '
        'dianteira, o carro tende ao subesterço: a frente escorrega e a traseira segura. É uma boa combinação '
        'para equilibrar carros como os de tração traseira muito potentes, com forte sobre-esterço.'),
    'tela/81_017701': ('Semicompetição duro/duro', 'semi', 'Duro', 'Duro',
        'Pneus semicompetição. Vêm em jogo de 4, com os dianteiros e traseiros de composto duro. Pneus duros não '
        'têm tanta aderência quanto os macios, mas gastam menos e servem para provas longas.'),
}
TELAS = list(PNEUS)

FRENTE = ['Duro', 'Duro', 'Macio', 'Macio']
TRAS = ['Duro', 'Macio', 'Duro', 'Macio']
# coluna traseira da grade, linha por linha (a mesma posição em todas as telas de pneus)
ITENS = [{'trocar': (457, y0, 522, y1), 'texto': TRAS[k], 'tam': 15}
         for k, (y0, y1) in enumerate(((220, 240), (246, 265), (272, 291), (299, 319)))]


def TEXTOS(tela, blocos):
    titulo, tipo, f, r, desc = PNEUS[tela]
    t = {}
    for i, b in enumerate(blocos, 1):
        x0, y0, x1, y1 = b['caixa']
        nl = len(b['linhas'])
        if y0 < 50:
            if x0 > 300:
                t[i] = 'PREPARAÇÃO/PNEU'
        elif 212 < y0 < 320 and 345 <= x0 <= 415:
            r0 = min(3, max(0, round((y0 - 216) / 26)))
            t[i] = '\n'.join(FRENTE[r0:r0 + nl])
        elif 212 < y0 < 320 and 415 < x0 <= 520:
            pass  # coluna traseira (às vezes grudada nos traços): vai por posição fixa (ITENS)
        elif nl >= 3 and y0 < 200:
            t[i] = desc
        elif nl == 1 and x0 > 240 and 100 < y0 < 200:  # sobra da descrição (última linha separada)
            t[i] = ''
        elif 45 < y0 < 75 and x0 > 230:
            t[i] = titulo
        elif 45 < y0 < 70 and x0 < 230:
            t[i] = {'texto': 'Escolha o tipo', 'tam': 14}
        elif 60 < y0 < 110 and x0 < 230 and nl == 2:
            t[i] = 'e o composto\ndo pneu'
        elif 190 <= y0 <= 212 and 345 <= x0 <= 405:
            t[i] = {'texto': 'Diant.', 'alinhar': 'centro'}
        elif 190 <= y0 <= 212 and 450 <= x0 <= 500:
            t[i] = {'texto': 'Tras.', 'alinhar': 'centro'}
        elif 288 < y0 < 322 and x0 < 120:
            t[i] = 'PNEUS'
        elif 288 < y0 < 322 and 125 <= x0 < 190:
            t[i] = '@comp'
        elif 288 < y0 < 322 and 205 <= x0 < 270:
            t[i] = '@semi'
        elif 318 < y0 < 350 and 330 <= x0 <= 350:
            t[i] = '@preco'
        elif y0 > 315 and x0 > 520:
            t[i] = '@comprar'
        elif y0 > 355 and x0 < 120:
            t[i] = 'Sua escolha'
        elif y0 > 355 and 180 <= x0 < 300:
            t[i] = {'texto': '/ ' + ('Competição' if tipo == 'comp' else 'Semicompetição'),
                    'caixa': (x0 + 3, y0 + 1, x0 + 125, y1 + 1), 'tam': 12.5}
        elif y0 > 355 and 300 <= x0 < 420:
            t[i] = {'texto': '/ D. %s T. %s' % (f, r), 'caixa': (x0 + 3, y0 + 1, x0 + 185, y1 + 1), 'tam': 12.5}
    return t
