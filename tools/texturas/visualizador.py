"""Visualizador de texturas do GTStaticRecomp (Gran Turismo).

Le as capturas feitas no jogo (tecla F4) em textures/GranTurismo/<captura>/ e abre um
catalogo no navegador: miniaturas, filtros, busca, nomes/grupos, exportacao e importacao.

  textures/GranTurismo/<captura>/   capturas originais (nunca sao alteradas)
  textures/GranTurismo/nomes.json   nome, grupo e categoria de cada textura (vale p/ todas as capturas)
  textures/export/<fase>/           texturas exportadas para editar (+ catalog.json/csv)
  textures/replace/<chave>.png      texturas que o jogo usa no lugar das originais (F12)

Arquivos exportados se chamam <nome>__<chave>.png; a chave (16 digitos hexa no fim do nome)
liga a imagem a textura do jogo. Pode renomear a parte do nome, mas nao a chave.

Uso:  python tools/texturas/visualizador.py   (abre http://127.0.0.1:8765)
"""
import csv
import json
import re
import shutil
import sys
import threading
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import unquote, urlparse

ROOT = Path(__file__).resolve().parents[2]
TEX = ROOT / "textures"
CAPTURES = TEX / "GranTurismo"
NAMES = CAPTURES / "nomes.json"
EXPORT = TEX / "export"
REPLACE = TEX / "replace"
DISC_JSON = ROOT / "data" / "disc.json"
HTML = Path(__file__).with_name("visualizador.html")
PORT = 8765

KEY_RE = re.compile(r"^[0-9a-f]{16}$")
KEY_IN_NAME = re.compile(r"([0-9a-f]{16})$")
NAME_RE = re.compile(r"^[\w\-. ]{1,60}$", re.UNICODE)

ORIGIN_CATEGORY = {
    "CAR.DAT": "Carro", "CARCADE.DAT": "Carro", "CARINF.DAT": "Carro",
    "COURSE.DAT": "Pista",
    "GAMEMENU.DAT": "Menu", "MENU_IMG.ARC": "Menu", "MENU_RAW.ARC": "Menu", "PITMENU.DAT": "Menu",
    "TITLE.DAT": "Menu", "BG.DAT": "Menu", "ARCADE.DAT": "Menu", "ARCADE2.DAT": "Menu",
    "GAMEFONT.DAT": "Fonte/HUD",
}
MODE_CATEGORY = {"CARRO": "Carro", "PISTA": "Pista", "MENUS": "Menu"}

try:
    from PIL import Image
except ImportError:
    Image = None

_lock = threading.Lock()


def load_disc():
    try:
        files = json.loads(DISC_JSON.read_text(encoding="utf-8"))
    except OSError:
        return []
    return sorted(((lba, (size + 2047) // 2048, name, size) for name, (lba, size) in files.items()))


DISC = load_disc()


def origin_of(lba_start, lba_end):
    if lba_start is None or lba_start < 0:
        return {"file": None, "offset": None, "note": "sem leitura de CD registrada"}
    for lba, nsec, name, size in DISC:
        if lba <= lba_start < lba + nsec:
            return {"file": name, "offset": (lba_start - lba) * 2048, "sectors": [lba_start, lba_end],
                    "note": "origem provavel (ultima leitura do CD antes do envio para a VRAM)"}
    return {"file": None, "offset": None, "sectors": [lba_start, lba_end], "note": "fora dos arquivos conhecidos"}


def read_json(path, default):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return default


def write_json(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=1, ensure_ascii=False), encoding="utf-8")
    tmp.replace(path)


def clean_name(s, fallback=""):
    """Nome seguro para arquivo/pasta."""
    s = re.sub(r"[^\w\-. ]+", "_", str(s or ""), flags=re.UNICODE).strip(" ._")
    return s[:60] or fallback


def names():
    return read_json(NAMES, {})


def normalize(t):
    """Catalogos antigos (versao 1) guardavam a pagina inteira 256x256."""
    if "w" not in t:
        t["w"], t["h"] = t.get("page_w", 256), t.get("page_h", 256)
        t["page_uv"] = {"u": 0, "v": 0}
        t["source"] = "page"
    t.setdefault("dynamic", False)
    return t


def capture_list():
    out = []
    if not CAPTURES.is_dir():
        return out
    nm = names()
    for d in sorted(CAPTURES.iterdir()):
        cat = read_json(d / "catalog.json", None) if d.is_dir() else None
        if not cat:
            continue
        meta = read_json(d / "tags.json", {})
        old_tags = meta.get("tags", {})
        texs = []
        for t in cat.get("textures", []):
            t = normalize(t)
            lba = t.get("cd_lba") or [-1, -1]
            org = origin_of(lba[0], lba[1])
            auto = ORIGIN_CATEGORY.get(org["file"] or "") or MODE_CATEGORY.get(cat.get("mode"), "Outro")
            if t.get("kind") == "2D" and auto in ("Carro", "Pista"):
                auto = "Menu/HUD"
            info = nm.get(t["key"], {})
            t["origin"] = org
            t["auto_category"] = auto
            t["category"] = info.get("categoria") or old_tags.get(t["key"]) or auto
            # grupo automatico: mesma imagem em paletas diferentes = mesmo carro/objeto
            ik = t.get("image_key")
            auto_group = ""
            if ik and t.get("kind") != "2D":
                auto_group = f"{'Carro' if t['category'] == 'Carro' else 'Imagem'}_{ik[:6]}"
            t["auto_group"] = auto_group
            t["group"] = info.get("grupo") or auto_group
            t["group_is_auto"] = not info.get("grupo") and bool(auto_group)
            t["name"] = info.get("nome", "")
            t["replaced"] = (REPLACE / f"{t['key']}.png").exists()
            texs.append(t)
        out.append({"capture": d.name, "label": meta.get("label", d.name), "mode": cat.get("mode"), "textures": texs})
    return out


def safe_capture(name):
    p = CAPTURES / name
    if not NAME_RE.match(name) or not p.is_dir():
        raise ValueError(f"captura invalida: {name}")
    return p


def set_names(req):
    """Grava nome/grupo/categoria de varias texturas. Campos ausentes nao mudam.
    rename_group: troca o nome de um grupo (inclusive automatico) em todas as capturas."""
    with _lock:
        nm = names()
        keys = [k for k in req.get("keys", []) if KEY_RE.match(k)]
        old = req.get("rename_group")
        if old:
            keys = sorted({t["key"] for c in capture_list() for t in c["textures"] if t["group"] == old})
            req = {"keys": keys, "group": req.get("group", "")}
        seq = req.get("sequence")  # nomear em sequencia: "<base>_01", "<base>_02"...
        for i, k in enumerate(keys):
            e = nm.setdefault(k, {})
            for field, src in (("grupo", "group"), ("categoria", "category"), ("nome", "name")):
                if src in req:
                    v = clean_name(req[src]) if field != "categoria" else str(req[src])[:40]
                    if v:
                        e[field] = v
                    else:
                        e.pop(field, None)
            if seq:
                e["nome"] = f"{clean_name(seq, 'textura')}_{i + 1:02d}"
            if not e:
                nm.pop(k, None)
        write_json(NAMES, nm)
    return {"ok": True, "count": len(keys)}


def file_stem(t):
    base = t.get("name") or (f"{t['group']}" if t.get("group") else t.get("category") or "textura")
    return f"{clean_name(base, 'textura')}__{t['key']}"


def export_items(dest, items, fmt, crop, folders):
    """Copia texturas para dest (sem tocar nos originais). Retorna as linhas do catalogo."""
    if fmt not in ("png", "bmp"):
        raise ValueError("formato invalido")
    if (fmt == "bmp" or crop) and Image is None:
        raise ValueError("BMP/recorte precisam do Pillow (pip install pillow)")
    caps = {c["capture"]: c for c in capture_list()}
    rows, done = [], set()
    for item in items:
        cap, key = item.get("capture", ""), item.get("key", "")
        if cap not in caps or not KEY_RE.match(key) or key in done:
            continue
        src = safe_capture(cap) / f"{key}.png"
        t = next((x for x in caps[cap]["textures"] if x["key"] == key), None)
        if not src.exists() or t is None:
            continue
        done.add(key)
        sub = dest
        if folders:
            sub = dest / clean_name(t["category"], "Outro") / clean_name(t.get("group") or "_sem_grupo")
        sub.mkdir(parents=True, exist_ok=True)
        out = sub / f"{file_stem(t)}.{fmt}"
        u = t["used"]
        crop_rect = [u["u"], u["v"], u["w"], u["h"]] if crop and (u["w"], u["h"]) != (t["w"], t["h"]) else None
        if fmt == "png" and not crop_rect:
            shutil.copyfile(src, out)
        else:
            im = Image.open(src).convert("RGBA")
            if crop_rect:
                x, y, w, h = crop_rect
                im = im.crop((x, y, x + w, y + h))
            im.save(out)
        rows.append({**t, "capture": cap, "capture_label": caps[cap]["label"],
                     "exported_file": str(out.relative_to(dest)).replace("\\", "/"),
                     "crop": crop_rect,
                     "original_file": str(src.relative_to(ROOT)).replace("\\", "/")})
    return rows


def write_catalog(dest, title, rows):
    cat_path = dest / "catalog.json"
    old = {r["key"]: r for r in read_json(cat_path, {}).get("textures", [])}
    for r in rows:
        old[r["key"]] = r
    allrows = list(old.values())
    write_json(cat_path, {"game": "Gran Turismo (USA)", "fase": title, "textures": allrows})
    with open(dest / "catalog.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["key", "name", "group", "category", "exported_file", "original_file", "capture", "format",
                    "bits", "w", "h", "crop", "used_u", "used_v", "used_w", "used_h", "vram_x", "vram_y",
                    "texpage_x", "texpage_y", "clut_x", "clut_y", "draws", "kind", "dynamic", "origin_file",
                    "origin_offset"])
        for r in allrows:
            u, c, o, v = r.get("used", {}), r.get("clut") or {}, r.get("origin", {}), r.get("vram", {})
            w.writerow([r["key"], r.get("name", ""), r.get("group", ""), r.get("category"), r["exported_file"],
                        r["original_file"], r["capture"], r.get("format"), r.get("bits"), r.get("w"), r.get("h"),
                        " ".join(map(str, r["crop"])) if r.get("crop") else "", u.get("u"), u.get("v"),
                        u.get("w"), u.get("h"), v.get("x", ""), v.get("y", ""), r["texpage"]["x"],
                        r["texpage"]["y"], c.get("x", ""), c.get("y", ""), r.get("draws"), r.get("kind"),
                        r.get("dynamic", False), o.get("file") or "",
                        o.get("offset") if o.get("offset") is not None else ""])
    (dest / "LEIA-ME.txt").write_text(
        "Os arquivos se chamam <nome>__<chave>.png. Pode mudar o nome, mas NAO a chave (16 digitos no fim).\n"
        "Pode aumentar a resolucao, sempre um multiplo inteiro do tamanho original (2x, 4x...).\n"
        "Arquivos recortados (coluna 'crop' no catalogo) sao recolocados na posicao certa ao importar.\n"
        "Pixels com alfa abaixo de 128 ficam transparentes.\n"
        "Depois use 'Importar' no visualizador e aperte F12 no jogo.\n", encoding="utf-8")


def export_selection(req):
    fase = req.get("fase", "").strip()
    if not NAME_RE.match(fase):
        raise ValueError("nome da pasta invalido (use letras, numeros, espaco, - _ .)")
    dest = EXPORT / fase
    rows = export_items(dest, req.get("items", []), req.get("format", "png").lower(), bool(req.get("crop")),
                        bool(req.get("folders", True)))
    write_catalog(dest, fase, rows)
    return {"exported": len(rows), "folder": str(dest.relative_to(ROOT)).replace("\\", "/")}


def organize_all(req):
    """Exporta TODAS as texturas de todas as capturas (sem repetir) separadas em pastas."""
    items = []
    for c in capture_list():
        for t in c["textures"]:
            if req.get("skip_dynamic", True) and t.get("dynamic"):
                continue
            items.append({"capture": c["capture"], "key": t["key"]})
    dest = EXPORT / "_TUDO_organizado"
    rows = export_items(dest, items, req.get("format", "png").lower(), bool(req.get("crop")), True)
    write_catalog(dest, "Tudo organizado", rows)
    return {"exported": len(rows), "folder": str(dest.relative_to(ROOT)).replace("\\", "/")}


def import_fase(req):
    """Valida as texturas editadas de textures/export/<fase>/ (e subpastas) e copia para replace/."""
    fase = req.get("fase", "").strip()
    if not NAME_RE.match(fase) or not (EXPORT / fase).is_dir():
        raise ValueError("pasta exportada nao encontrada")
    if Image is None:
        raise ValueError("importar precisa do Pillow (pip install pillow)")
    REPLACE.mkdir(parents=True, exist_ok=True)
    src_dir = EXPORT / fase
    cat = {r["key"]: r for r in read_json(src_dir / "catalog.json", {}).get("textures", [])}
    ok, problems, unchanged = [], [], 0
    for f in sorted(src_dir.rglob("*")):
        if "_originais" in f.relative_to(src_dir).parts:  # backups do melhorar_ia.py
            continue
        ext = f.suffix.lower()
        m = KEY_IN_NAME.search(f.stem.lower())
        if ext not in (".png", ".bmp") or not m:
            continue
        key = m.group(1)
        r = cat.get(key)
        orig = ROOT / r["original_file"] if r else None
        try:
            im = Image.open(f).convert("RGBA")
            w, h = im.size
            if r and r.get("crop"):
                cx, cy, cw, ch = r["crop"]
                if w % cw or h % ch or w // cw != h // ch:
                    problems.append(f"{f.name}: {w}x{h}, precisa ser {cw}x{ch} vezes um numero inteiro")
                    continue
                k = w // cw
                if not orig or not orig.exists():
                    problems.append(f"{f.name}: original nao encontrado para recolocar o recorte")
                    continue
                base = Image.open(orig).convert("RGBA")
                full = base.resize((base.width * k, base.height * k), Image.NEAREST)
                if k == 1 and base.crop((cx, cy, cx + cw, cy + ch)).tobytes() == im.tobytes():
                    unchanged += 1
                    continue
                full.paste(im, (cx * k, cy * k))
                im, w, h = full, full.width, full.height
            elif r:
                ow, oh = r.get("w", 256), r.get("h", 256)
                if w % ow or h % oh or w // ow != h // oh:
                    problems.append(f"{f.name}: {w}x{h}, precisa ser {ow}x{oh} vezes um numero inteiro")
                    continue
                if orig and orig.exists() and (w, h) == (ow, oh) and Image.open(orig).convert("RGBA").tobytes() == im.tobytes():
                    unchanged += 1
                    continue
            im.save(REPLACE / f"{key}.png")
            ok.append(f"{f.name} -> replace/{key}.png ({w}x{h})")
        except OSError as e:
            problems.append(f"{f.name}: {e}")
    return {"imported": ok, "problems": problems, "unchanged": unchanged}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body, ctype="application/json; charset=utf-8"):
        if isinstance(body, (dict, list)):
            body = json.dumps(body, ensure_ascii=False).encode("utf-8")
        elif isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = unquote(urlparse(self.path).path)
        try:
            if path == "/":
                return self.send(200, HTML.read_bytes(), "text/html; charset=utf-8")
            if path == "/api/captures":
                return self.send(200, capture_list())
            if path == "/api/exports":
                names_ = sorted(p.name for p in EXPORT.iterdir() if p.is_dir()) if EXPORT.is_dir() else []
                return self.send(200, names_)
            m = re.match(r"^/tex/([^/]+)/([0-9a-f]{16})\.png$", path)
            if m:
                f = safe_capture(m.group(1)) / f"{m.group(2)}.png"
                return self.send(200, f.read_bytes(), "image/png")
            m = re.match(r"^/rep/([0-9a-f]{16})\.png$", path)
            if m and (REPLACE / f"{m.group(1)}.png").exists():
                return self.send(200, (REPLACE / f"{m.group(1)}.png").read_bytes(), "image/png")
            self.send(404, {"error": "nao encontrado"})
        except (OSError, ValueError) as e:
            self.send(400, {"error": str(e)})

    def do_POST(self):
        path = urlparse(self.path).path
        try:
            n = int(self.headers.get("Content-Length", 0))
            req = json.loads(self.rfile.read(n) or b"{}")
            if path == "/api/names":
                return self.send(200, set_names(req))
            if path == "/api/label":
                d = safe_capture(req["capture"])
                meta = read_json(d / "tags.json", {})
                meta["label"] = str(req.get("label", ""))[:60] or d.name
                write_json(d / "tags.json", meta)
                return self.send(200, {"ok": True})
            if path == "/api/export":
                return self.send(200, export_selection(req))
            if path == "/api/organize":
                return self.send(200, organize_all(req))
            if path == "/api/import":
                return self.send(200, import_fase(req))
            self.send(404, {"error": "nao encontrado"})
        except (OSError, ValueError, KeyError) as e:
            self.send(400, {"error": str(e)})


def main():
    CAPTURES.mkdir(parents=True, exist_ok=True)
    srv = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    url = f"http://127.0.0.1:{PORT}/"
    print(f"Visualizador de texturas: {url}  (feche esta janela para encerrar)")
    if "--no-browser" not in sys.argv:
        threading.Timer(0.6, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
