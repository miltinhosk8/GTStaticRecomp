# Fontes do Gran Turismo 1

Tabela de todas as letras do jogo (fonte do `GAMEFONT.DAT`), tirada da memória do jogo em execução.

## Arquivos

| Arquivo | O que é |
|---|---|
| `fonte_gt1.json` | Tabela das 3 fontes: para cada código de 0 a 255, o recorte da letra e o espaçamento |
| `fonte_gt1_letras.png` | Folha de referência: cada letra no lugar do seu código (linha = 1º dígito hex, coluna = 2º) |
| `pagina_fonte_camada_baixa.png` | Página da fonte, camada de baixo (fontes pequena e média) |
| `pagina_fonte_camada_alta.png` | Página da fonte, camada de cima (fonte grande) |
| `escrever.py` | Escreve qualquer frase com as letras do jogo e salva um PNG |

**Os arquivos de dados** (`fonte_gt1.json` e os `.png`) **não estão no Git**, porque são tirados do jogo. Cada um gera os seus a partir da própria cópia:
1. Grave a RAM e a VRAM durante o jogo com `--dump-at` e `GT_DUMP_EVERY` (o dump grava também `.vram`).
2. A página da fonte sai da VRAM de um quadro de corrida, e as tabelas saem da RAM de um quadro do menu (GTOS).

## As 3 fontes

| Fonte | Tabela na RAM | Altura | Paleta (CLUT) | Camada |
|---|---|---|---|---|
| pequena | 0x80055804 | 9 px | 320,1 | baixa (bits 0-1) |
| media | 0x8005B704 | 15 px | 320,1 | baixa (bits 0-1) |
| grande | 0x80061004 | 21 px | 320,3 | alta (bits 2-3) |

- **Codificação:** Windows-1252, a mesma do Windows ocidental. Tem todos os acentos do português: Ã Õ Ç ç ã õ Á É Í Ó Ú Â Ê Ô À.
- **Página na VRAM:** 320,0, com 4 bits por pixel e **duas imagens de 2 bits sobrepostas** (truque do jogo para caber mais letras).
  - Paletas 320,0 / 320,1 / 320,2 usam os bits 0-1 (branco, transparente, sombra preta; a 320,2 tem um cinza de fundo no lugar do transparente).
  - Paleta 320,3 usa os bits 2-3.
- **As tabelas existem enquanto o GTOS.EXE roda.** O GTMAIN.EXE (corrida) tem as suas próprias tabelas.

## Cada entrada (8 bytes por caractere)

| Byte | Campo | Significado |
|---|---|---|
| 0-3 | u, v, w, h | recorte da letra na página |
| 4 | x | deslocamento horizontal (não entra na posição: as letras já vêm com a margem certa) |
| 5 | y | distância do topo da linha até o topo da letra |
| 6 | avanco | quanto a caneta anda até a próxima letra |
| 7 | b3 | igual à altura |

## Como o jogo posiciona as letras

Conferido com as posições reais de quase 1 milhão de letras desenhadas pelo jogo:

- cada letra é desenhada em `(caneta, topo_da_linha + y)`;
- a caneta anda `avanco + espacamento`, e o espacamento é 0 ou 1 conforme o texto;
- o jogo desenha da direita para a esquerda, mas o resultado é o mesmo.

## Exemplo

```bash
python tools/fonte/escrever.py "Sair do jogo? Ação e Opções" saida.png --fonte media --escala 3
```
