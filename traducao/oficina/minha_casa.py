# My Home: menu, Load&Save, escolha do memory card e Trade (capturados pelo roteiro de teste).
# As palavras saem em blocos separados: tudo vai por posição fixa (ITENS), com caixas na página 640x480.
B = (200, 200, 200)
G = (180, 180, 180)


def t(txt, caixa, tam, fonte='negrito', cor=B, alinhar='esq', linha=None):
    it = {'texto': txt, 'caixa': caixa, 'tam': tam, 'fonte': fonte, 'cor': cor, 'alinhar': alinhar}
    if linha:
        it['linha'] = linha
    return [{'apagar': caixa}, it]


TELAS = []  # páginas com conteúdos diferentes: cada uma em PAGINAS
PAGINAS = {
    'tela/443_003690': (t('MINHA CASA', (30, 24, 150, 46), 15.5) + t('CARREGAR/SALVAR', (460, 24, 605, 46), 15.5, alinhar='dir')
                        + t('CARREGAR/SALVAR', (165, 72, 560, 120), 34, fonte='preto')
                        + t('CARREGAR', (339, 176, 520, 205), 20, fonte='preto')
                        + t('Carrega os dados do jogo', (342, 208, 600, 233), 14)
                        + t('SALVAR', (339, 314, 520, 343), 20, fonte='preto')
                        + t('Salva os dados do jogo', (342, 345, 600, 371), 14)),
    'tela/444_003780': (t('SALVAR', (157, 72, 330, 120), 34, fonte='preto')
                        + t('Escolha o memory card.', (156, 152, 492, 181), 17, alinhar='centro')
                        + t('Memory card 1', (150, 297, 310, 320), 13, cor=G, alinhar='centro')
                        + t('Memory card 2', (340, 297, 495, 320), 13, cor=G, alinhar='centro')),
    'tela/445_003960': (t('MINHA CASA', (30, 24, 150, 46), 15.5) + t('PRINCIPAL', (536, 24, 605, 46), 15.5, alinhar='dir')
                        + t('GARAGEM', (112, 357, 210, 375), 10.5, alinhar='centro')
                        + t('CARREGAR/SALVAR', (250, 355, 390, 373), 10.5, alinhar='centro')
                        + t('TROCA', (435, 355, 517, 372), 10.5, alinhar='centro')),
    'tela/446_004050': (t('TROCA', (156, 73, 345, 117), 34, fonte='preto')
                        + t('Troca carros com', (348, 73, 562, 94), 12) + t('um memory card.', (348, 96, 562, 121), 12)
                        + t('Coloque o memory card da garagem que', (103, 229, 540, 254), 13.5, alinhar='centro')
                        + t('você vai trocar no slot 2 de memory card.', (103, 253, 540, 277), 13.5, alinhar='centro')
                        + t('Sim', (162, 321, 237, 356), 19, alinhar='centro')
                        + t('Não', (395, 321, 457, 355), 19, alinhar='centro')),
    'tela/447_004140': (t('TROCA', (156, 73, 345, 117), 34, fonte='preto')
                        + t('Esta é a lista de carros da garagem no memory card 2.', (83, 134, 520, 157), 12.5)
                        + t('Escolha o(s) carro(s) que você quer trocar.', (84, 160, 450, 183), 12.5)),
}
