# Traduções das tabelas de frases (blocos 0, 6 e 12 do MESSAGES.DAT).
# Cada inglês -> uma ou mais versões separadas por "||" (a primeira que couber no espaço é usada).
# Para aplicar: py -3 traducao/tabelas_pt.py   (gera traducao/disco/MESSAGES.DAT a partir do
# arquivo com a carteira já traduzida)
import os
import subprocess
import sys

T = {
    # bloco 0: corrida e menus
    '2P BATTLE': '2 JOGADORES||2P BATALHA', 'ARCADE': 'ARCADE', 'CHAMPIONSHIP': 'CAMPEONATO',
    'Changing Tires': 'Trocando pneus', 'Continue': 'Continuar', 'Fastest Lap': 'Melhor volta',
    'Finals': 'Final', 'Finals Results': 'Resultado final', 'Finish': 'Chegada', 'Rev Up!': 'Acelere!',
    'End': 'Fim', 'Exit': 'Sair', 'Ghost': 'Fantasma', 'GO!': 'VAI!', 'Goal Time': 'Tempo final||Chegada',
    'Lap': 'Volta', 'Lap Time': 'Tempo volta||Volta', 'License': 'Carteira', 'License Test': 'Teste de carteira',
    'Loading...': 'Carregando...', 'Max %dmph': 'Máx %dmph', 'Max Speed': 'Vel. máxima', 'NEXT': 'PRÓXIMO',
    'Pit in': 'Box', 'PTS': 'PTS', 'Point Ranking': 'Pontuação', 'Press Any Button': 'Aperte um botão',
    'Qualify': 'Classificação||Classif.', 'Ready...': 'Pronto...', 'Replay': 'Replay', 'Results': 'Resultado',
    'Running...': 'Correndo...', 'SINGLE RACE': 'CORRIDA', 'Skip qualify': 'Pular classificação',
    'START': 'LARGADA', 'Start finals': 'Correr a final', 'Start qualify': 'Iniciar classificação||Classificação',
    'Session': 'Sessão', 'TIME TRIAL': 'CONTRA-RELÓGIO', 'Test Results': 'Resultado do teste',
    'Test Run': 'Teste livre', 'Time Trial': 'Contra-relógio', 'Total Record': 'Recorde total',
    'Total Time': 'Tempo total', 'Winner': 'Vencedor', 'Wrong Way': 'Contramão', 'Fail': 'Reprovado',
    'Pass': 'Aprovado', '1st.': '1º', '2nd.': '2º', '3rd.': '3º', '4th.': '4º', '5th.': '5º', '6th.': '6º',
    # bloco 6: replay, memory card, opções
    'Off': 'Não', 'On': 'Sim', 'Save Replay': 'Salvar replay', 'Delete Replay': 'Apagar replay',
    'Edit Replay Title': 'Editar título do replay', 'Load Replay': 'Carregar replay',
    'Load Ghost': 'Carregar fantasma', 'Slot 1': 'Entrada 1', 'Slot 2': 'Entrada 2',
    'Change Slot': 'Trocar entrada||Trocar ent.', 'Yes': 'Sim', 'No': 'Não', 'Memory Card 1': 'Memory card 1',
    'Memory Card 2': 'Memory card 2', 'Choose Slot': 'Escolha a entrada', 'Choose Other Slot': 'Escolha outra entrada',
    'Checking...': 'Verificando...', 'Cannot Find Memory Card': 'Memory card não encontrado',
    'Memory Card Data is Corrupt': 'Dados do memory card ruins||Memory card corrompido',
    'Memory Card is Unformatted': 'Memory card não formatado', 'Format Memory Card?': 'Formatar o memory card?',
    'Formatting...': 'Formatando...', 'Formatting Failed': 'Falha ao formatar', 'Format': 'Formatar',
    'Not Enough Empty Blocks': 'Blocos livres insuficientes', 'Saving Data Failed': 'Falha ao salvar',
    'Save Data Again?': 'Salvar de novo?', 'Game Data Already Exists': 'Já existe um jogo salvo',
    'Overwrite Data?': 'Gravar por cima?', 'Saving...': 'Salvando...', 'Saved': 'Salvo', 'Changed': 'Alterado',
    'Deleted': 'Apagado', 'Save Again': 'Salvar de novo', 'Cancel': 'Cancelar||Cancela', 'Load Data?': 'Carregar dados?',
    'Load': 'Carregar', 'Cannot Find Replay Data': 'Replay não encontrado',
    'Cannot Find Settings Data': 'Ajustes não encontrados', 'Cannot Find Game Data': 'Jogo salvo não encontrado',
    'Loading Data Failed': 'Falha ao carregar', 'Incorrect Replay Data': 'Dados de replay inválidos',
    'Incorrect Settings Data': 'Dados de ajuste inválidos', 'Incorrect Game Data': 'Jogo salvo inválido',
    'Load Again?': 'Carregar de novo?', 'Loaded': 'Carregado', 'Load Again': 'Carregar de novo',
    'Canceled': 'Cancelado', 'Checking Memory Card...': 'Verificando memory card...',
    'Do Not Remove Memory Card': 'Não retire o memory card', 'Complete': 'Concluído||Pronto',
    'Checking Data...': 'Verificando dados...', 'Replay Data may be Corrupt': 'Replay pode estar ruim',
    'Settings Data may be Corrupt': 'Ajustes podem estar ruins', 'Game Data may be Corrupt': 'Jogo salvo pode estar ruim',
    'Check Again?': 'Verificar de novo?', 'Try Again': 'Tentar de novo', 'Settings Data is Corrupt': 'Ajustes corrompidos',
    'Replay Data is Corrupt': 'Replay corrompido', 'Overwrite Using New Data?': 'Gravar por cima com os novos dados?',
    'Overwrite': 'Gravar por cima||Sobrepor', 'Deleting Corrupt Data': 'Apagando dados ruins',
    'Deleting...': 'Apagando...', 'Changing...': 'Alterando...', 'END': 'FIM', 'Single Race': 'Corrida avulsa',
    '2 Player Battle': '2 jogadores', 'Hi-res Arcade': 'Arcade alta res.||Arcade HD', 'Hi-res GT': 'GT alta||GT HD',
    'New Record!': 'Novo recorde!', 'Enter Your Name': 'Digite seu nome', 'Player 1 WINS!': 'Jogador 1 VENCEU!',
    'Player 2 WINS!': 'Jogador 2 VENCEU!', 'Draw': 'Empate', 'Bonus Item Acquired!': 'Ganhou um prêmio!',
    'Start': 'Correr', 'Change Car': 'Trocar carro', 'Change Course': 'Trocar pista', 'Records': 'Recorde',
    'Records ...': 'Recordes...', 'Save Replay ...': 'Salvar replay...', 'Load Ghost Replay ...': 'Carregar fantasma...',
    'Starting Line-up ...': 'Grid de largada...', 'Starting Line-up': 'Grid de largada', 'Car': 'Carro',
    '- No Entry -': '- Vazio -', 'You Are The': 'Você é o', 'Series Champion!': 'Campeão da série!',
    'GOLD PRIZE!': 'PRÊMIO OURO!', 'SILVER PRIZE!': 'PRÊMIO PRATA!', 'BRONZE PRIZE!': 'PRÊMIO BRONZE!',
    'FAILED': 'REPROVADO', 'Congratulations!': 'Parabéns!', 'B License Acquired!': 'Carteira B obtida!',
    'A License Acquired!': 'Carteira A obtida!', 'IA License Acquired!': 'Carteira IA obtida!',
    'Try Session   ': 'Sessão treino', 'Session %d': 'Sessão %d', 'You Have a New Car!': 'Você ganhou um carro!',
    'Check Your Garage': 'Veja na sua garagem', 'Bonus Credits': 'Créditos bônus', 'Total Credits': 'Créditos total||Total',
    'Pole Position': 'Pole position', 'You Win!!': 'Você venceu!!', 'Championship Bonus': 'Bônus do campeonato',
    '0-400m Challenge': 'Desafio 0-400m', '0-1000m Challenge': 'Desafio 0-1000m',
    'Max Speed Challenge': 'Desafio vel. máxima', '0-400m Records': 'Recordes 0-400m',
    '0-1000m Records': 'Recordes 0-1000m', 'Max Speed Records': 'Recordes vel. máxima', 'Time': 'Tempo',
    'Ranking': 'Ranking', 'Out of Rankings': 'Fora do ranking', '%dth': '%dº', 'Championship': 'Campeonato',
    'Next Session': 'Próxima sessão', 'Transmission': 'Câmbio', 'CHANGE PARTS': 'TROCAR PEÇAS',
    'PARTS SETTINGS': 'AJUSTE PEÇAS', 'Start Qualify?': 'Iniciar classificação?', 'Start Race?': 'Iniciar corrida?',
    'Skip Qualify?': 'Pular classificação?', 'Exit Championship?': 'Sair do campeonato?', 'Max Power': 'Potência máx.',
    'Max Torque': 'Torque máx.', '%d/%d Free': '%d/%d livres', 'Car Settings..': 'Ajustes do carro..',
    'Start Qualify': 'Iniciar classificação||Classificação', 'Start Race': 'Iniciar corrida', 'End Race': 'Encerrar corrida',
    'Entry List..': 'Inscritos..', 'Starting Line-up...': 'Grid de largada...', 'Settings...': 'Ajustes...',
    'Change Parts...': 'Trocar peças...', 'Save Settings...': 'Salvar ajustes...', 'Load Settings...': 'Carregar ajustes...',
    'Return': 'Voltar', 'SUSPENSION': 'SUSPENSÃO', 'ENGINE': 'MOTOR', 'AERODYNAMICS': 'AERODINÂMICA',
    'DRIVETRAIN': 'TRANSMISSÃO||TRAÇÃO', 'ASPIRATION': 'ASPIRAÇÃO', 'Front': 'Dianteira||Diant.', 'Rear': 'Traseira',
    'Balance': 'Equilíbrio', 'Spring Rate': 'Molas', 'Ride Height': 'Altura', 'Damper': 'Amortecedor',
    'Stabilizer': 'Estabilizador', 'Camber': 'Cambagem', 'Brakes': 'Freios', 'Turbo Boost': 'Pressão turbo',
    'Gear Ratio': 'Relação marchas', 'Downforce': 'Downforce', 'Tires': 'Pneus', 'Wheels': 'Rodas',
    'Brake Type': 'Tipo de freio', 'Brake Controller': 'Controle de freio', 'Suspension Type': 'Tipo suspensão',
    'Computer': 'Central', 'Turbine Type': 'Tipo de turbo', 'NA Tuning': 'Preparação NA', 'Aerodynamic Parts': 'Peças aerodinâmicas',
    'Gear Type': 'Tipo câmbio', 'Flywheel': 'Volante', 'Clutch': 'Embreagem', 'Drive Shaft': 'Cardã',
    'Muffler, Air Filter': 'Escape, filtro ar', 'Intercooler': 'Intercooler', 'Final': 'Final', 'Boost': 'Pressão',
    'Front Stabilizer': 'Estabilizador diant.||Estabiliz. diant.', 'Rear Stabilizer': 'Estabilizador tras.', 'Normal': 'Normal',
    'Racing': 'Corrida', 'Sports': 'Esportivo||Esporte', 'Semi Racing': 'Semi-corrida', 'Racing Support': 'Apoio corrida',
    'Soft': 'Macio', 'Medium': 'Médio', 'Hard': 'Duro', 'Tuned ROM': 'ROM preparada', 'Close': 'Curto',
    'Super Close': 'Super curto', 'Single': 'Simples', 'Twin': 'Duplo', 'Triple': 'Triplo', 'Carbon': 'Carbono',
    'Save Game': 'Salvar jogo', 'Load Game': 'Carregar jogo', '- New File -': '- Novo arquivo -', '- Exit -': '- Sair -',
    'MAX SPEED': 'VEL. MÁXIMA', 'TEST COURSE': 'PISTA DE TESTE', 'LICENSE': 'CARTEIRA', 'LICENSE B-%d': 'CARTEIRA B-%d',
    'LICENSE A-%d': 'CARTEIRA A-%d', 'LICENSE IA-%d': 'CARTEIRA IA-%d', 'Settings not for this Car': 'Ajustes de outro carro',
    'Missing Parts': 'Faltam peças', 'New File': 'Novo arquivo', 'Execute': 'Executar', 'Delete': 'Apagar',
    'Change Name': 'Trocar nome', 'Play': 'Assistir', 'Incorrect Course/Game Mode': 'Pista ou modo de jogo errado',
    'Create Replay Data': 'Criar dados de replay', 'Choose Number of Blocks': 'Escolha o nº de blocos',
    'Press L1+R1 for Delete Mode': 'L1+R1 para apagar', 'Press L+R for Delete Mode': 'L+R para apagar',
    'sector': 'setor', 'NORMAL CAR': 'CARRO NORMAL', 'TUNED CAR': 'CARRO PREPARADO', 'LIGHT WEIGHT': 'LEVES',
    # bloco 12: ajuste do carro, campeonato, garagem
    'Engine Balance Adjustment': 'Balanceamento do motor', 'Displacement Increase': 'Aumento de cilindrada',
    'Intake/Exhaust Port Polish': 'Polimento de dutos', 'Day %4d': 'Dia %4d', 'CHAMPIONSHIP INFO': 'INFO DO CAMPEONATO',
    '- Courses -': '- Pistas -', '- P.P. Bonus -': '- Bônus P.P. -', '- Champion Bonus -': '- Bônus campeão -',
    '- Race Bonus -': '- Bônus corrida -', 'Turbines': 'Turbinas', 'Suspension': 'Suspensão', 'Stabilizers': 'Estabilizadores',
    'LENGTH': 'COMPRIM.', 'WIDTH': 'LARGURA', 'HEIGHT': 'ALTURA', 'TREAD.F': 'BITOLA D.', 'TREAD.R': 'BITOLA T.',
    'WHEELBASE': 'ENTRE-EIXOS', 'CURB WEIGHT': 'PESO', 'POWER': 'POTÊNCIA', 'TORQUE': 'TORQUE',
    'FRONT SUSPENSION': 'SUSPENSÃO DIANT.', 'REAR SUSPENSION': 'SUSPENSÃO TRAS.', 'FRONT TIRE': 'PNEU DIANT.',
    'REAR TIRE': 'PNEU TRAS.', 'DISPLACEMENT': 'CILINDRADA', 'ENGINE TYPE': 'TIPO MOTOR', 'PRICE:': 'PREÇO:',
    'Incomplete': 'Incompleto', 'Select Gear': 'Escolha o câmbio', 'Selection Complete': 'Escolha concluída',
    'One Moment...': 'Um momento...', 'Select Course': 'Escolha a pista', 'Failed in Accessing Memory Card': 'Falha ao acessar o memory card',
    'Loading Game Data...': 'Carregando jogo...', 'Cannot Find Game Data...': 'Jogo salvo não encontrado',
    'Could Not Load Game Data...': 'Não foi possível carregar o jogo...', 'Game Data is Corrupt': 'Jogo salvo corrompido',
    'Try Loading from Another Memory Card?': 'Tentar outro memory card?', 'No Cars in Garage': 'Nenhum carro na garagem',
    'YES': 'SIM', 'EXIT': 'SAIR', 'None': 'Nenhum', 'Strut': 'Strut', 'Trailing Twist Beam': 'Eixo de torção',
    'Double Wishbone': 'Duplo A', 'Multilink': 'Multibraço', 'Parallel-link Strut': 'Strut paralelo',
    'Multilink Beam': 'Eixo multibraço', 'MacPherson Strut': 'McPherson', 'Semi Trailing Arm': 'Semi-arrastado',
    'Torque Arm': 'Braço de torque', 'Mechanical': 'Mecânico', 'Rotary': 'Rotativo', 'Street Flywheel': 'Volante de rua',
    'Semi-Racing Flywheel': 'Volante semi-corrida', 'Ultra-light Racing Flywheel': 'Volante ultraleve de corrida',
    'Muffler,Air cleaner': 'Escape, filtro ar', 'High Capacity Intercooler': 'Intercooler grande', 'ROM Tuning': 'Chip (ROM)',
    'Weight Reduction Stage 1': 'Redução de peso 1', 'Weight Reduction Stage 2': 'Redução de peso 2',
    'Weight Reduction Stage 3': 'Redução de peso 3', 'Racing Modify': 'Modificação corrida', 'Purchased': 'Comprado',
    'Stage 1': 'Nível 1', 'Stage 2': 'Nível 2', 'Stage 3': 'Nível 3',
}

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, 'tools', 'traducao', 'tabelas.py')


def preencher(bloco):
    src = os.path.join(ROOT, 'traducao', 'tabela_%d.txt' % bloco)
    dst = os.path.join(ROOT, 'traducao', 'tabela_%d_pt.txt' % bloco)
    falta = []
    with open(dst, 'w', encoding='utf-8') as out:
        for linha in open(src, encoding='utf-8'):
            if linha.startswith('#'):
                out.write(linha)
                continue
            pos, esp, en, _ = linha.rstrip('\n').split('|', 3)
            pt = ''
            if en in T:
                for alt in T[en].split('||'):
                    if len(alt.replace('...', '\x85').encode('latin1')) <= int(esp):
                        pt = alt
                        break
                else:
                    falta.append('%s (%s letras)' % (en, esp))
            out.write('%s|%s|%s|%s\n' % (pos, esp, en, pt))
    return dst, falta


if __name__ == '__main__':
    entrada = os.path.join(ROOT, 'traducao', 'disco', 'MESSAGES.DAT')
    for b in (0, 6, 12):
        txt, falta = preencher(b)
        for f in falta:
            print('bloco %d: não coube nenhuma versão: %s' % (b, f))
        subprocess.run([sys.executable, TOOL, 'aplicar', entrada, str(b), txt, entrada], check=True)
