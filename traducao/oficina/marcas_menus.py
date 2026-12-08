# Telas próprias das outras marcas, com os textos achados pela posição (o número dos blocos muda de
# tela para tela): menu do turbo do preparador, tela principal da concessionária e a pergunta de venda.
C = 'centro'
TELAS = ['tela/295_010400', 'tela/352_030672', 'tela/412_044314',
         'tela/326_023644', 'tela/383_038035', 'tela/387_039104', 'tela/325_021991']


def perto(c, x, y, tol=8):
    return abs(c[0] - x) <= tol and abs(c[1] - y) <= tol


def TEXTOS(tela, blocos):
    t = {}
    for i, b in enumerate(blocos, 1):
        c = b['caixa']
        if c[1] < 50:
            continue  # cabeçalho (marca, preparador): fica o original
        # menu do turbo do preparador
        if perto(c, 258, 131) and c[2] - c[0] > 150:
            t[i] = '@pecas'
        elif perto(c, 184, 135) and c[2] - c[0] < 80:
            t[i] = {'texto': 'TURBO', 'alinhar': C}
        elif perto(c, 208, 256):
            t[i] = 'INTERCOOLER'
        elif perto(c, 434, 255):
            t[i] = 'KIT TURBO'
        # tela principal da concessionária (o 4º círculo é o preparador: fica)
        elif perto(c, 112, 290):
            t[i] = {'texto': 'CARRO\nNOVO', 'alinhar': C, 'tam': 15}
        elif perto(c, 243, 291):
            t[i] = {'texto': 'CARRO\nUSADO', 'alinhar': C, 'tam': 15}
        elif perto(c, 365, 291):
            t[i] = {'texto': 'MODELO\nESPECIAL', 'alinhar': C, 'tam': 13}
        # pergunta de venda
        elif perto(c, 175, 251):
            t[i] = {'texto': 'Sim', 'alinhar': C, 'tam': 17}
        elif perto(c, 265, 244):
            t[i] = {'texto': 'Quer\nvender?', 'alinhar': C, 'tam': 12}
        elif perto(c, 410, 250):
            t[i] = {'texto': 'Não', 'alinhar': C, 'tam': 17}
    return t
