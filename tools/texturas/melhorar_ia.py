"""Aumenta 4x, com IA (Real-ESRGAN), as texturas de uma pasta exportada.

Uso:  python tools/texturas/melhorar_ia.py textures/export/<pasta> [modelo]
      modelo: realesrgan-x4plus (padrao, mais natural) ou realesrgan-x4plus-anime

- So processa arquivos <nome>__<chave>.png (os que voltam para o jogo).
- Guarda as versoes originais em <pasta>/_originais/ antes de substituir.
- A transparencia (alfa) e aumentada sem suavizar, para continuar 0 ou 255 como no PS1.
Depois, use "Importar para o jogo" no visualizador e aperte F12 no jogo.
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools" / "realesrgan"
EXE = TOOL / "realesrgan-ncnn-vulkan.exe"
KEY = re.compile(r"[0-9a-f]{16}$")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    folder = Path(sys.argv[1])
    if not folder.is_absolute():
        folder = ROOT / folder
    model = sys.argv[2] if len(sys.argv) > 2 else "realesrgan-x4plus"
    files = [f for f in sorted(folder.rglob("*.png")) if KEY.search(f.stem.lower()) and "_originais" not in f.parts]
    if not files:
        print("Nenhuma textura <nome>__<chave>.png encontrada em", folder)
        return 1
    backup = folder / "_originais"
    with tempfile.TemporaryDirectory() as tmp:
        tin, tout = Path(tmp) / "in", Path(tmp) / "out"
        tin.mkdir()
        tout.mkdir()
        alphas = {}
        for i, f in enumerate(files):
            im = Image.open(f).convert("RGBA")
            if im.width > 512:  # ja aumentada antes
                print("pulando (ja aumentada):", f.name)
                continue
            alphas[i] = (f, im.getchannel("A"))
            im.convert("RGB").save(tin / f"{i:04d}.png")
        if not alphas:
            return 0
        print(f"Aumentando {len(alphas)} textura(s) com {model}...")
        r = subprocess.run([str(EXE), "-i", str(tin), "-o", str(tout), "-n", model, "-m", str(TOOL / "models"), "-f", "png"],
                           capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stderr[-2000:])
            return 1
        for i, (f, alpha) in alphas.items():
            up = Image.open(tout / f"{i:04d}.png").convert("RGBA")
            a = alpha.resize(up.size, Image.NEAREST)
            up.putalpha(a)
            rel = f.relative_to(folder)
            (backup / rel).parent.mkdir(parents=True, exist_ok=True)
            if not (backup / rel).exists():
                shutil.copyfile(f, backup / rel)
            up.save(f)
            print(f"  {rel}  {alpha.size[0]}x{alpha.size[1]} -> {up.size[0]}x{up.size[1]}")
    print("Pronto. Originais em", backup)
    return 0


if __name__ == "__main__":
    sys.exit(main())
