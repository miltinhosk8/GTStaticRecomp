# Amplia texturas capturadas (F4 no jogo) com IA (Real-ESRGAN) e instala em textures/replace.
#
#   py -3 tools/hd/ampliar_ia.py <pasta da captura | arquivos .png ...> --pasta carros/<nome do carro>
#                                [--modelo realesrgan-x4plus] [--so-existentes]
#
# - --pasta: subpasta de textures/replace onde as novas ficam (ex.: carros/toyota_supra, pistas/...)
#   (o jogo lê todas as subpastas); uma textura que já existe em outra subpasta é trocada lá mesmo.
#
# - Cada textura é ampliada 4x (o jogo aceita qualquer múltiplo inteiro do tamanho original).
# - Antes de trocar, a textura que já estava em textures/replace vai para
#   textures/replace_backup/<data-hora>/.
# - --so-existentes: amplia só as texturas que já têm troca em textures/replace (refazer com IA).
# - Modelos (tools/realesrgan/models): realesrgan-x4plus (geral, carros e pistas),
#   realesrgan-x4plus-anime (desenhos, letras), realesr-animevideov3-x4.
import os
import shutil
import subprocess
import sys
import time

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, 'tools', 'realesrgan', 'realesrgan-ncnn-vulkan.exe')


def main():
    a = sys.argv[1:]
    modelo = 'realesrgan-x4plus'
    replace = os.path.join(ROOT, 'textures', 'replace')
    so_exist = False
    sub = ''
    srcs = []
    i = 0
    while i < len(a):
        if a[i] == '--modelo':
            modelo = a[i + 1]; i += 2; continue
        if a[i] == '--pasta-replace':
            replace = a[i + 1]; i += 2; continue
        if a[i] == '--pasta':
            sub = a[i + 1]; i += 2; continue
        if a[i] == '--so-existentes':
            so_exist = True; i += 1; continue
        p = a[i]
        if os.path.isdir(p):
            srcs += [os.path.join(p, f) for f in sorted(os.listdir(p)) if f.lower().endswith('.png')]
        else:
            srcs.append(p)
        i += 1
    if not srcs:
        sys.exit('uso: ampliar_ia.py <pasta da captura | arquivos .png> [--modelo ...] [--so-existentes]')
    if not os.path.exists(EXE):
        sys.exit('não achei %s (baixe o Real-ESRGAN para tools/realesrgan)' % EXE)
    os.makedirs(replace, exist_ok=True)
    existentes = {}
    for d, _, fs in os.walk(replace):
        for f in fs:
            existentes.setdefault(os.path.splitext(f)[0][-16:], os.path.join(d, f))
    backup = os.path.join(ROOT, 'textures', 'replace_backup', time.strftime('%Y-%m-%d_%H-%M-%S'))
    feitos = 0
    for src in srcs:
        key = os.path.splitext(os.path.basename(src))[0]
        if len(key) != 16:
            continue  # não é uma textura capturada (catalog, etc.)
        dst = existentes.get(key) or os.path.join(replace, sub, key + '.png')
        if os.sep + 'traducao' + os.sep in dst or '/traducao/' in dst:
            print('pulando %s: é uma textura traduzida (textures/replace/traducao)' % key)
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if so_exist and not os.path.exists(dst):
            continue
        if os.path.exists(dst):
            os.makedirs(backup, exist_ok=True)
            shutil.copy2(dst, os.path.join(backup, key + '.png'))
        w, h = Image.open(src).size
        tmp = dst + '.tmp.png'
        r = subprocess.run([EXE, '-i', src, '-o', tmp, '-n', modelo, '-s', '4'], capture_output=True, text=True)
        if r.returncode != 0 or not os.path.exists(tmp):
            print('falhou:', key, r.stderr[-200:])
            continue
        out = Image.open(tmp)
        if out.size != (w * 4, h * 4):  # o jogo exige um múltiplo inteiro exato
            out = out.resize((w * 4, h * 4), Image.LANCZOS)
        out.save(dst)
        os.remove(tmp)
        feitos += 1
        print('ok %s %dx%d -> %dx%d' % (key, w, h, w * 4, h * 4))
    print('%d texturas ampliadas em %s%s' % (feitos, replace,
                                              ('; backup em ' + backup) if os.path.exists(backup) else ''))
    print('no jogo: F12 recarrega (se aparecer "desligada", aperte de novo)')


if __name__ == '__main__':
    main()
