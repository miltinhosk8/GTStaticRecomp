# Oficina: submenu do freio (NISMO, capturado pelo roteiro de teste). O rótulo da esquerda saiu
# partido em blocos estranhos: vai por posição fixa.
TELAS = ['tela/442_002010']
B = (210, 210, 210)
TEXTOS = {
    5: '@pecas', 6: {'texto': 'FREIO', 'alinhar': 'centro'},
    12: 'CONTROLE DE\nBALANÇO DE FREIO',
}
ITENS = [
    {'apagar': (186, 241, 350, 286)},
    {'texto': 'KIT DE FREIO\nESPORTIVO', 'caixa': (189, 243, 352, 288), 'fonte': 'negrito', 'tam': 16.5,
     'linha': 22, 'cor': B},
]
