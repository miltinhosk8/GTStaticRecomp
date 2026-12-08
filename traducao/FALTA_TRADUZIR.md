# O que falta traduzir (levantamento de 20/11/2026)

## Já traduzido (texto do disco)
- MESSAGES.DAT: carteiras (bloco 18), frases de corrida, menus, memory card, ajustes e campeonatos (blocos 0, 6, 12).
- ARCADE.DAT e ARCADE2.DAT: o modo Arcade tem cópia própria do bloco 6 (entradas 92 / 11) e uma tabela só
  dele (entradas 91 / 10): Replay Theater, menus do Arcade, Opções, configuração do controle, voltas.
  Gerar de novo: `py -3 traducao/tabela_arcade_pt.py` (depois do `tabelas_pt.py`).

## Falta: texto do disco
- MESSAGES.DAT: 109 frases ficaram em branco nas tabelas (`traducao/tabela_*_pt.txt`, 4ª coluna vazia):
  siglas, números, nomes de pista e de carro, e algumas que não couberam.
- PITMENU.DAT e GAMEMENU.DAT: GT-ARC comprimidos; não achei texto de menu legível neles (são imagens).
  Ferramenta para abrir e montar qualquer GT-ARC: `tools/traducao/gtarc.py`.

## Falta: texto em imagem (vai para a pasta `tela/`)
- Descrições dos carros (tela de detalhes, ex.: "1996 Corvette ...") — CARINF.DAT é só imagem
  (só o Viper GTS foi feito, em `textures/replace/traducao/viper_gts`).
- Descrições das peças da oficina (Turbo Kit, Brake Balance Controller...).
- Textos dos eventos (ex.: "Pit yourself against top-class drivers..." do GT Cup) e "License holder...".
- Botões das concessionárias (NEW CAR, USED CAR, SPECIAL MODEL), títulos (LINE UP, MY HOME, LOAD&SAVE,
  GO RACE...), "Loads game data" / "Saves game data".
- Lista de testes da carteira (os nomes na tabela laranja são imagem).

Como separar essas telas: no jogo, F4 até "MENUS", passe pelas telas e aperte PrintScreen em cada uma
em inglês; depois `py -3 tools/traducao/separar_telas.py` cria `tela/<NN_quadro>/` com o print e as
texturas dela. A tradução vai em `textures/replace/traducao/...` (só aparece com o idioma Português).
