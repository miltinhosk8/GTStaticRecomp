# Gera e instala as telas da oficina traduzidas em 4x: para cada traducao/oficina/<peça>.py
# (TELA = captura feita com Delete, ITENS = textos), monta a página, amplia, escreve o português e
# corta nos 6 pedaços em textures/replace/traducao/oficina/<peça>/ (com os originais .orig.png, que
# fazem a tradução valer também nas outras marcas).
#   py -3 tools/traducao/oficina.py [peça ...]     (sem nada: todas)
import importlib.util
import glob
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pagina import montar, cortar
from pagina_hd import gerar, itens_de_blocos
from blocos import detectar
import json

# rótulos que se repetem em quase todas as telas: use '@nome' no lugar do texto
COMUM = {
    '@preco': 'Preço', '@potatual': 'Potência atual', '@potnova': 'Nova potência',
    '@comprar': {'texto': 'COMPRAR', 'alinhar': 'centro', 'tam': 13},
    '@esp': {'texto': 'Esportivo', 'alinhar': 'centro'},
    '@semi': {'texto': 'Semi-\ncompetição', 'alinhar': 'centro'},
    '@comp': {'texto': 'Competição', 'alinhar': 'centro'},
    '@filtro': 'FILTRO DE AR',
    '@pecas': 'PEÇAS DISPONÍVEIS',
    '@nivel': {'texto': 'Nível', 'alinhar': 'centro'},
    '@ajuste': {'texto': 'Ajuste\ncompetição', 'alinhar': 'centro'},
    '@cambio': 'CÂMBIO',
    '@h_trans': 'PREPARAÇÃO/TRANSMISSÃO',
}

pecas = sys.argv[1:] or [os.path.basename(f)[:-3] for f in sorted(glob.glob('traducao/oficina/*.py'))
                         if not os.path.basename(f).startswith('_')]
for p in pecas:
    spec = importlib.util.spec_from_file_location(p, 'traducao/oficina/%s.py' % p)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    # a mesma tela capturada em vários estados (outro botão aceso): TELAS = [...], mesmos TEXTOS
    # PAGINAS = {tela: itens}: telas diferentes no mesmo arquivo, cada uma com seus itens fixos
    for tela, its in getattr(m, 'PAGINAS', {}).items():
        montar(tela)
        out = os.path.join(tela, 'pagina_pt.png')
        gerar(tela, its, out)
        cortar(tela, out, 'textures/replace/traducao/oficina/' + p)
    for tela in getattr(m, 'TELAS', [getattr(m, 'TELA', None)]):
        if not tela:
            continue
        montar(tela)
        out = os.path.join(tela, 'pagina_pt.png')
        if hasattr(m, 'TEXTOS'):  # por número de bloco (tools/traducao/blocos.py)
            blocos = detectar(tela)
            tx = m.TEXTOS(tela, blocos) if callable(m.TEXTOS) else m.TEXTOS  # pode ser calculado pela tela
            textos = {k: COMUM.get(v, v) if isinstance(v, str) else v for k, v in tx.items()}
            itens = itens_de_blocos(blocos, textos, os.path.join(tela, 'pagina.png')) + list(getattr(m, 'ITENS', []))
        else:
            itens = m.ITENS
        gerar(tela, itens, out)
        cortar(tela, out, 'textures/replace/traducao/oficina/' + p)
