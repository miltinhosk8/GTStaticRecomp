# Tradução da tabela do modo Arcade / Replay Theater / Opções (ARCADE.DAT entrada 91 e ARCADE2.DAT
# entrada 10, iguais). Gera traducao/tabela_arcade_pt.txt e grava as duas entradas nos arquivos
# traducao/disco/ARCADE.DAT e ARCADE2.DAT (que já levam o bloco 6 traduzido do MESSAGES.DAT).
#   py -3 traducao/tabela_arcade_pt.py
import struct
import sys
sys.path.insert(0, 'tools/traducao')
from gtarc import entrada, trocar

T = {
    'Demonstration': 'Demonstração', 'Demonstration ...': 'Demonstração ...',
    'Load Replay': 'Carregar replay', 'Edit Replay Title': 'Editar título do replay',
    'Delete Replay': 'Apagar replay', 'Load Replay ...': 'Carregar replay ...',
    'Edit Replay Title ...': 'Editar título do replay ...', 'Delete Replay ...': 'Apagar replay ...',
    'Watch Replays': 'Ver replays', 'Change Replay Data Names': 'Mudar nomes dos replays',
    'Delete Replay Data': 'Apagar dados de replay', 'End': 'Fim', 'Play Demo Replay': 'Ver replay demo',
    'Arcade Mode': 'Modo Arcade', 'Manufacturer': 'Fabricante', 'Car': 'Carro', 'Course': 'Pista',
    'Acquired Items': 'Itens obtidos', 'Starting Line-up': 'Grid de largada',
    'Replay Theater': 'Replays', 'Options': 'Opções', 'Bonus Items': 'Itens bônus', 'Class': 'Classe',
    'Max Speed': 'Vel. máxima', 'Acceleration': 'Aceleração', 'Handling': 'Controle',
    'Driving Style': 'Estilo', 'Drift': 'Drift', 'Standard': 'Normal', 'Transmission': 'Câmbio',
    'AT': 'AT', 'MT': 'MT', 'Change Color': 'Mudar cor',
    'TOTAL RECORD': 'RECORDE TOTAL', 'FASTEST LAP': 'MELHOR VOLTA', 'PLAYER 1': 'JOGADOR 1',
    'PLAYER 2': 'JOGADOR 2', 'No Records': 'Sem recordes',
    'Configuration': 'Configuração', 'Configuration 1': 'Configuração 1', 'Car Status': 'Carro',
    'Tire Damage': 'Desgaste pneu', 'Laps': 'Voltas', 'Handicap': 'Handicap',
    'Music/Sound Effects': 'Música/Efeitos', 'Music': 'Música', 'SE': 'Efeitos',
    'Dual Shock': 'Dual Shock', 'Vibration': 'Vibração', 'Configuration 2': 'Configuração 2',
    'View Status': 'Visão', 'View Position': 'Posição câmera', 'Chase View': 'Câmera externa',
    'Course Map': 'Mapa pista', 'View Angle': 'Ângulo', 'Wide': 'Aberto', 'Narrow': 'Fechado',
    'Normal': 'Normal', 'Tight': 'Justa', 'Loose': 'Solta', 'Chase 1': 'Externa 1', 'Chase 2': 'Externa 2',
    'None': 'Nenhum', 'Slow': 'Lento', 'Fast': 'Rápido', 'Low': 'Baixo', 'High': 'Alto',
    'Driver': 'Piloto', 'Change Views': 'Mudar câmera',
    'Hold Down START When Assigning D-pad': 'Segure START para configurar o direcional',
    'Default': 'Padrão', 'Digital': 'Digital', 'Check Key Response': 'Testar botões',
    'Center': 'Centro', 'Idle Position': 'Posição solta', 'Min': 'Mín', 'Max': 'Máx',
    'Steering': 'Direção', 'Rear View': 'Retrovisor', 'Reverse': 'Ré', 'Emergency Brake': 'Freio de mão',
    'Shift Up': 'Subir marcha', 'Shift Down': 'Descer marcha', 'Configuration 3': 'Configuração 3',
    'Analog Setting 1P': 'Analógico 1P', 'Analog Setting 2P': 'Analógico 2P',
    'Push R BUTTON to Set Position': 'Aperte o botão R para marcar a posição', 'N/A': 'N/D',
    'Turn Wheel to Far Right and Press R': 'Vire tudo à direita e aperte R',
    'Turn Wheel to Far Left and Press R': 'Vire tudo à esquerda e aperte R',
    'Determine the Center of Steering': 'Defina o centro da direção',
    'Determine the Idle Position of Steering': 'Defina a posição solta da direção',
    'Determine the Max Position of Steering': 'Defina a posição máxima da direção',
    'Determine the Idle Position of Acceleration': 'Defina a posição solta do acelerador',
    'Determine the Max Position of Acceleration': 'Defina a posição máxima do acelerador',
    'Determine the Idle Position of Braking': 'Defina a posição solta do freio',
    'Determine the Max Position of Braking': 'Defina a posição máxima do freio',
    'Exit': 'Sair', 'Ending Movie': 'Vídeo final', 'Press Cancel Button': 'Aperte o botão de cancelar',
    '1 LAP': '1 VOLTA', '2 LAPS': '2 VOLTAS', '3 LAPS': '3 VOLTAS', '5 LAPS': '5 VOLTAS',
    '7 LAPS': '7 VOLTAS', '10 LAPS': '10 VOLTAS', '15 LAPS': '15 VOLTAS', '20 LAPS': '20 VOLTAS',
    '30 LAPS': '30 VOLTAS', 'FREE': 'LIVRE',
}


def main():
    orig = open('traducao/original/ARCADE.DAT', 'rb').read()
    tab = bytearray(entrada(orig, 91))
    linhas = ['# ARCADE.DAT entrada 91 / ARCADE2.DAT entrada 10: posição | espaço | inglês | português']
    import re
    ms = list(re.finditer(rb'[^\x00]+', bytes(tab)))
    for i, m in enumerate(ms):
        fim = ms[i + 1].start() if i + 1 < len(ms) else len(tab)
        esp = fim - m.start() - 1
        en = m.group().decode('latin1').replace('\x85', '...')
        pt = T.get(en, '')
        if pt:
            b = pt.replace('...', '\x85').encode('latin1')
            if len(b) > esp:
                print('não cabe (%d de %d): %s -> %s' % (len(b), esp, en, pt))
                pt = ''
            else:
                tab[m.start():m.start() + esp + 1] = b + b'\0' * (esp + 1 - len(b))
        linhas.append('%d|%d|%s|%s' % (m.start(), esp, en, pt))
    open('traducao/tabela_arcade_pt.txt', 'w', encoding='utf-8').write('\n'.join(linhas) + '\n')
    m = open('traducao/disco/MESSAGES.DAT', 'rb').read()
    o, s, _ = struct.unpack_from('<III', m, 16 + 12 * 6)
    b6 = m[o:o + s]
    for f, kb, kt in (('ARCADE.DAT', 92, 91), ('ARCADE2.DAT', 11, 10)):
        d = open('traducao/original/' + f, 'rb').read()
        n = trocar(trocar(d, kb, b6), kt, bytes(tab))
        assert entrada(n, kb) == b6 and entrada(n, kt) == bytes(tab)
        open('traducao/disco/' + f, 'wb').write(n)
        print('-> traducao/disco/' + f)


main()
