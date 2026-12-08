// GT1 Launcher: starts gt.exe and edits gt.cfg. Win32 + GDI+, every pixel custom-drawn (no Win32
// controls), in the style of the GT4Recomp launcher: a full-window picture with the logo, PLAY
// button and a "what's new" panel, and a settings page with a category sidebar and
// "label (i)  < value >" rows.
//
// Files (next to the launcher): gt.exe, gt.cfg (game settings, shared with the game's F1 menu),
// gt_disc.txt (disc image), launcher.cfg (launcher's own preferences), ui/launcher_bg.jpg.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

using namespace Gdiplus;

static const wchar_t* kVersion = L"1.0";

// ---- paths and config files -------------------------------------------------------------------
static std::wstring g_dir;  // folder of the launcher (= the game's folder)

static std::wstring path(const std::wstring& name) { return g_dir + L"\\" + name; }

static std::string narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
    return s;
}
static std::wstring widen(const std::string& s, UINT cp = CP_UTF8) {
    int n = MultiByteToWideChar(cp, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(cp, 0, s.c_str(), -1, w.data(), n);
    return w;
}

// key=value file, order and unknown keys preserved
struct Cfg {
    std::wstring file;
    std::vector<std::pair<std::string, std::string>> kv;
    void load() {
        kv.clear();
        FILE* f = _wfopen(file.c_str(), L"r");
        if (!f) return;
        char line[512];
        while (fgets(line, sizeof line, f)) {
            std::string l = line;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            size_t e = l.find('=');
            if (e == std::string::npos) continue;
            kv.push_back({l.substr(0, e), l.substr(e + 1)});
        }
        fclose(f);
    }
    void save() const {
        FILE* f = _wfopen(file.c_str(), L"w");
        if (!f) return;
        for (auto& p : kv) fprintf(f, "%s=%s\n", p.first.c_str(), p.second.c_str());
        fclose(f);
    }
    std::string get(const std::string& k, const std::string& def) const {
        for (auto& p : kv)
            if (p.first == k) return p.second;
        return def;
    }
    void set(const std::string& k, const std::string& v) {
        for (auto& p : kv)
            if (p.first == k) { p.second = v; return; }
        kv.push_back({k, v});
    }
};
static Cfg g_cfg, g_lcfg;  // gt.cfg, launcher.cfg

// defaults the game uses when a key is missing (runtime/main.cpp)
static std::string cfgv(const std::string& k) {
    static const std::pair<const char*, const char*> defs[] = {
        {"widescreen", "0"}, {"scale", "4"}, {"pgxp", "1"}, {"dither", "1"}, {"display", "0"}, {"gl", "0"},
        {"present", "auto"}, {"osd", "0"}, {"fullscreen", "1"}, {"hudfix", "2"}, {"screen", "0x0"},
        {"texfilter", "0"}, {"texfilter_sprites", "0"}, {"vsync", "1"}, {"idioma", "pt"}};
    for (auto& d : defs)
        if (k == d.first) return g_cfg.get(k, d.second);
    return g_cfg.get(k, "");
}

static std::wstring disc_path() {
    FILE* f = _wfopen(path(L"gt_disc.txt").c_str(), L"rb");
    if (!f) return L"";
    char buf[1024] = {};
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    std::string s(buf, n);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    std::wstring w = widen(s, CP_UTF8);
    if (w.find(L'\xFFFD') != std::wstring::npos) w = widen(s, CP_ACP);
    return w;
}

// ---- monitors (same order as SDL: primary first, then the others) -----------------------------
struct Monitor { std::wstring name; int w, h; std::wstring device; };
static std::vector<Monitor> list_monitors() {
    std::vector<Monitor> prim, rest;
    DISPLAY_DEVICEW ad{};
    ad.cb = sizeof ad;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &ad, 0); i++, ad.cb = sizeof ad) {
        if (!(ad.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DEVMODEW dm{};
        dm.dmSize = sizeof dm;
        EnumDisplaySettingsW(ad.DeviceName, ENUM_CURRENT_SETTINGS, &dm);
        DISPLAY_DEVICEW md{};
        md.cb = sizeof md;
        std::wstring name = EnumDisplayDevicesW(ad.DeviceName, 0, &md, 0) ? md.DeviceString : ad.DeviceString;
        Monitor m{name, (int)dm.dmPelsWidth, (int)dm.dmPelsHeight, ad.DeviceName};
        (ad.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE ? prim : rest).push_back(m);
    }
    prim.insert(prim.end(), rest.begin(), rest.end());
    return prim;
}

// resolutions a monitor offers (each size once, largest first), as the game's SCREEN option
static std::vector<std::pair<int, int>> monitor_modes(const std::wstring& device) {
    std::vector<std::pair<int, int>> out;
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    for (DWORD i = 0; EnumDisplaySettingsW(device.empty() ? nullptr : device.c_str(), i, &dm); i++, dm.dmSize = sizeof dm) {
        std::pair<int, int> m{(int)dm.dmPelsWidth, (int)dm.dmPelsHeight};
        if (m.first < 640 || m.second < 480) continue;
        if (std::find(out.begin(), out.end(), m) == out.end()) out.push_back(m);
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.first * a.second > b.first * b.second; });
    return out;
}

// ---- settings model ------------------------------------------------------------------------------
struct Choice { std::string value; std::wstring label; };
struct Row {
    std::wstring label, info;
    std::string key;                                // gt.cfg key (choices) or empty
    std::function<std::vector<Choice>()> choices;   // stepper
    std::wstring action;                            // button text (actions)
    std::function<void()> run;                      // action
    std::function<std::wstring()> text;             // read-only value
    std::wstring group;                             // group header shown above this row (if set)
};
struct Category { std::wstring name, title, subtitle; std::vector<Row> rows; };
static std::vector<Category> g_cats;

static std::vector<Choice> on_off(const wchar_t* on = L"Ligado", const wchar_t* off = L"Desligado") {
    return {{"1", on}, {"0", off}};
}

static void open_folder(const std::wstring& rel) {
    std::wstring p = path(rel);
    CreateDirectoryW(p.c_str(), nullptr);
    ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

static std::wstring g_toast;  // short message at the bottom (e.g. "Backup feito")
static DWORD g_toast_until = 0;
static void toast(const std::wstring& s) {
    g_toast = s;
    g_toast_until = GetTickCount() + 3000;
}

static std::wstring file_info(const std::wstring& rel) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path(rel).c_str(), GetFileExInfoStandard, &a)) return L"não encontrado";
    SYSTEMTIME st, lt;
    FileTimeToSystemTime(&a.ftLastWriteTime, &st);
    SystemTimeToTzSpecificLocalTime(nullptr, &st, &lt);
    wchar_t b[96];
    swprintf(b, 96, L"%u KB · %02u/%02u/%04u %02u:%02u", (unsigned)(a.nFileSizeLow / 1024), lt.wDay, lt.wMonth,
             lt.wYear, lt.wHour, lt.wMinute);
    return b;
}

static void backup_cards() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t sub[64];
    swprintf(sub, 64, L"backup_memcards\\%04u-%02u-%02u_%02u-%02u-%02u", t.wYear, t.wMonth, t.wDay, t.wHour,
             t.wMinute, t.wSecond);
    CreateDirectoryW(path(L"backup_memcards").c_str(), nullptr);
    CreateDirectoryW(path(sub).c_str(), nullptr);
    int n = 0;
    for (const wchar_t* c : {L"memcard1.mcd", L"memcard2.mcd"})
        if (CopyFileW(path(c).c_str(), (path(sub) + L"\\" + c).c_str(), FALSE)) n++;
    toast(n ? L"Backup dos memory cards salvo em " + std::wstring(sub) : L"Nenhum memory card encontrado");
}

static void choose_disc() {
    wchar_t file[MAX_PATH] = {};
    std::wstring cur = disc_path();
    wcsncpy(file, cur.c_str(), MAX_PATH - 1);
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.lpstrFilter = L"Imagem do Gran Turismo (*.cue;*.bin)\0*.cue;*.bin\0Todos os arquivos\0*.*\0";
    of.lpstrFile = file;
    of.nMaxFile = MAX_PATH;
    of.lpstrTitle = L"Escolha a imagem do Gran Turismo (USA)";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return;
    if (FILE* f = _wfopen(path(L"gt_disc.txt").c_str(), L"wb")) {
        std::string s = narrow(file);
        fwrite(s.data(), 1, s.size(), f);
        fclose(f);
        toast(L"Disco escolhido");
    }
}

static void build_model() {
    g_cats.clear();
    // Geral
    {
        Category c{L"Geral", L"Geral", L"Arquivos do jogo e o comportamento do launcher.", {}};
        Row r;
        r.group = L"JOGO";
        r.label = L"Disco do jogo";
        r.info = L"Imagem do Gran Turismo (USA) em .cue ou .bin. Fica guardada no gt_disc.txt.";
        r.text = [] {
            std::wstring d = disc_path();
            size_t s = d.find_last_of(L"\\/");
            return d.empty() ? std::wstring(L"não escolhido") : d.substr(s == std::wstring::npos ? 0 : s + 1);
        };
        r.action = L"Escolher";
        r.run = choose_disc;
        c.rows.push_back(r);
        Row l;
        l.group = L"LAUNCHER";
        l.label = L"Ao jogar";
        l.info = L"O que o launcher faz enquanto o jogo roda. Escondido, ele volta quando o jogo fecha.";
        l.key = "launcher:on_play";
        l.choices = [] { return std::vector<Choice>{{"hide", L"Esconder o launcher"}, {"close", L"Fechar o launcher"}}; };
        c.rows.push_back(l);
        g_cats.push_back(c);
    }
    // Gráficos
    {
        Category c{L"Gráficos", L"Gráficos", L"As mudanças valem na próxima vez que você jogar.", {}};
        Row r;
        r.group = L"TELA";
        r.label = L"Monitor";
        r.info = L"Em qual monitor o jogo abre.";
        r.key = "display";
        r.choices = [] {
            std::vector<Choice> v;
            auto ms = list_monitors();
            for (size_t i = 0; i < ms.size(); i++) {
                wchar_t b[160];
                swprintf(b, 160, L"%zu: %ls · %dx%d", i + 1, ms[i].name.c_str(), ms[i].w, ms[i].h);
                v.push_back({std::to_string(i), b});
            }
            if (v.empty()) v.push_back({"0", L"Principal"});
            return v;
        };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"Tela cheia";
        r.info = L"Abre em tela cheia na resolução do monitor. No jogo, F11 ou Alt+Enter alterna e é lembrado.";
        r.key = "fullscreen";
        r.choices = [] { return on_off(); };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"Resolução da tela cheia";
        r.info = L"Área de trabalho: tela cheia sem borda, na resolução do Windows. Uma resolução: tela cheia de "
                 L"verdade nela (as maiores que o monitor aparecem com o DSR da NVIDIA ou o VSR da AMD). "
                 L"No jogo: menu F1, SCREEN.";
        r.key = "screen";
        r.choices = [] {
            std::vector<Choice> v{{"0x0", L"Área de trabalho"}};
            auto ms = list_monitors();
            int di = std::clamp(atoi(cfgv("display").c_str()), 0, std::max(0, (int)ms.size() - 1));
            for (auto& m : monitor_modes(ms.empty() ? std::wstring() : ms[di].device)) {
                char k[32];
                wchar_t b[48];
                snprintf(k, sizeof k, "%dx%d", m.first, m.second);
                const wchar_t* tag = m.second == 2160 ? L" · 4K" : m.second == 1440 ? L" · 2K" : m.second == 1080 ? L" · Full HD" : L"";
                swprintf(b, 48, L"%dx%d%ls", m.first, m.second, tag);
                v.push_back({k, b});
            }
            return v;
        };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"Widescreen 16:9";
        r.info = L"Mostra mais da pista dos lados, em 16:9. Desligado, a imagem fica em 4:3 como no PS1.";
        r.key = "widescreen";
        r.choices = [] { return on_off(); };
        c.rows.push_back(r);

        r = Row{};
        r.label = L"HUD no widescreen";
        r.info = L"No widescreen, o HUD da corrida (tempos, posição, conta-giros, nome da pista) sai 33% mais largo. "
                 L"Cantos: proporção certa, HUD nos cantos e cada parte dos menus no seu lugar. 4:3: proporção certa, "
                 L"tudo no centro. "
                 L"Só com o renderizador GPU.";
        r.key = "hudfix";
        r.choices = [] {
            return std::vector<Choice>{{"2", L"Ajustado, nos cantos"}, {"1", L"Ajustado, 4:3 no centro"}, {"0", L"Esticado"}};
        };
        c.rows.push_back(r);

        r = Row{};
        r.group = L"GRÁFICOS";
        r.label = L"Renderizador";
        r.info = L"GPU (OpenGL): desenha na placa de vídeo, até 8x, com anti-serrilhado e bem menos uso da CPU. "
                 L"CPU: o renderizador original por software, até 4x. No jogo, a tecla Insert alterna.";
        r.key = "gl";
        r.choices = [] { return std::vector<Choice>{{"1", L"GPU (OpenGL)"}, {"0", L"CPU (software)"}}; };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"Resolução interna";
        r.info = L"Quantas vezes a resolução do PS1 (320x240). Automática: a que cobre a altura do seu monitor. "
                 L"Com GPU vai de 720p a 8K; uma imagem maior que a tela é reduzida pela placa de vídeo, o que "
                 L"suaviza as bordas (anti-serrilhado). Com CPU: até 4x. No jogo: F10.";
        r.key = "scale";
        r.choices = [] {
            // automatic: as the game computes it, from the chosen monitor's height
            auto ms = list_monitors();
            int di = std::clamp(atoi(cfgv("display").c_str()), 0, std::max(0, (int)ms.size() - 1));
            int mh = ms.empty() ? 1080 : ms[di].h;
            int as = (mh + 239) / 240;
            bool gl = cfgv("gl") == "1";
            if (!gl) { int p = 1; while (p * 2 <= std::min(as, 4)) p *= 2; as = p; }
            wchar_t a[96];
            swprintf(a, 96, L"Automática · %dx (monitor %dp)", std::min(as, 18), mh);
            std::vector<Choice> v{{"0", a}, {"1", L"1x · 320x240"}, {"2", L"2x · 640x480"}};
            if (gl) v.push_back({"3", L"720p · 3x"});
            v.push_back({"4", L"4x · 1280x960"});
            if (gl) {
                v.push_back({"5", L"1080p · 5x"});
                v.push_back({"6", L"1440p · 6x"});
                v.push_back({"8", L"8x · 2560x1920"});
                v.push_back({"9", L"4K · 9x"});
                v.push_back({"12", L"5K · 12x"});
                v.push_back({"18", L"8K · 18x"});
            }
            return v;
        };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"Apresentação";
        r.info = L"Quem mostra a imagem pronta na janela. O desenho do jogo continua no renderizador acima. "
                 L"Troque se aparecer tela preta ou engasgos.";
        r.key = "present";
        r.choices = [] {
            return std::vector<Choice>{{"auto", L"Automático"}, {"direct3d", L"Direct3D 9"}, {"direct3d11", L"Direct3D 11"},
                                       {"direct3d12", L"Direct3D 12"}, {"opengl", L"OpenGL"},
                                       {"opengles2", L"OpenGL ES 2"}};
        };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"PGXP";
        r.info = L"Posições dos polígonos com precisão de sub-pixel: some a tremedeira dos modelos 3D do PS1. No jogo: F8.";
        r.key = "pgxp";
        r.choices = [] { return on_off(); };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"Dither";
        r.info = L"O granulado do PS1 que disfarça as faixas de cor. Desligado com GPU, as cores ficam em 24 bits, "
                 L"lisas e sem faixas. No jogo: F7.";
        r.key = "dither";
        r.choices = [] { return std::vector<Choice>{{"1", L"Ligado (original)"}, {"0", L"Desligado (cores 24 bits)"}}; };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"Filtro de textura";
        r.info = L"Tira o quadriculado das texturas em alta resolução. Bilinear: o mais suave, borra um pouco. "
                 L"JINC2: suave e mais nítido. xBR: contornos firmes e diagonais arredondadas. "
                 L"Texturas suas (textures\\replace) têm prioridade. Só com GPU. No jogo: menu F1, TEXTURE.";
        r.key = "texfilter";
        r.choices = [] {
            return std::vector<Choice>{{"0", L"Original (nearest)"}, {"1", L"Bilinear"}, {"2", L"JINC2"}, {"3", L"xBR"}};
        };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"VSync (60 cravado)";
        r.info = L"Mostra cada quadro junto com a atualização do monitor: 60 quadros cravados, sem travadinhas "
                 L"nem imagem rasgada (em monitor de 60 Hz o jogo roda a 60,00 em vez de 59,83: 0,3%, "
                 L"imperceptível). Em monitores de 75 ou 144 Hz só tira o rasgado. No jogo: menu F1, VSYNC.";
        r.key = "vsync";
        r.choices = [] { return on_off(); };
        c.rows.push_back(r);
        r = Row{};
        r.label = L"Filtro no HUD e nas letras";
        r.info = L"Aplica o filtro de textura também ao HUD, às letras e aos menus. Desligado, eles ficam com os pixels "
                 L"originais. No jogo: menu F1, SPRITES.";
        r.key = "texfilter_sprites";
        r.choices = [] { return on_off(); };
        c.rows.push_back(r);
        r = Row{};
        r.group = L"DESEMPENHO";
        r.label = L"Overlay de desempenho";
        r.info = L"Painel no canto da tela com FPS, uso da CPU e da GPU, temperatura e memória de vídeo. No jogo: Home.";
        r.key = "osd";
        r.choices = [] { return on_off(); };
        c.rows.push_back(r);
        g_cats.push_back(c);
    }
    // Controles
    {
        Category c{L"Controles", L"Controles", L"Teclado e controle (qualquer controle conectado funciona).", {}};
        auto ro = [&](const wchar_t* group, const wchar_t* label, const wchar_t* value) {
            Row r;
            if (group) r.group = group;
            r.label = label;
            std::wstring v = value;
            r.text = [v] { return v; };
            c.rows.push_back(r);
        };
        ro(L"BOTÕES DO PS1", L"X (cruz)", L"C · A no controle Xbox");
        ro(nullptr, L"O (círculo)", L"V · B");
        ro(nullptr, L"Quadrado", L"X · X");
        ro(nullptr, L"Triângulo", L"Z · Y");
        ro(nullptr, L"Start / Select", L"Enter / Espaço · Start / Back");
        ro(nullptr, L"Direcional", L"Setas · direcional ou analógico esquerdo");
        ro(nullptr, L"L1 / R1", L"Shift esq. / Shift dir. · LB / RB");
        ro(nullptr, L"L2 / R2", L"Ctrl esq. / Ctrl dir. · LT / RT");
        ro(L"ATALHOS NO JOGO", L"F1", L"Menu de vídeo");
        ro(nullptr, L"F5 / F6", L"Salvar / carregar estado (F2 / F3 troca o slot)");
        ro(nullptr, L"Insert / Home", L"Renderizador GPU ou CPU / overlay de desempenho");
        ro(nullptr, L"F7 / F8 / F9 / F10", L"Dither / PGXP / widescreen / resolução");
        ro(nullptr, L"F11", L"Tela cheia");
        ro(nullptr, L"F4 / F12", L"Capturar texturas / texturas novas");
        ro(nullptr, L"Tab / Pause", L"Acelerar / pausar");
        g_cats.push_back(c);
    }
    // Saves
    {
        Category c{L"Saves", L"Saves", L"Memory cards e estados salvos.", {}};
        for (int i = 1; i <= 2; i++) {
            Row r;
            if (i == 1) r.group = L"MEMORY CARDS";
            r.label = i == 1 ? L"Memory card 1" : L"Memory card 2";
            r.info = L"Arquivo do memory card (memcard1.mcd / memcard2.mcd), onde ficam o progresso e os carros.";
            std::wstring f = i == 1 ? L"memcard1.mcd" : L"memcard2.mcd";
            r.text = [f] { return file_info(f); };
            c.rows.push_back(r);
        }
        Row b;
        b.label = L"Backup";
        b.info = L"Copia os dois memory cards para uma pasta nova em backup_memcards, com data e hora.";
        b.action = L"Fazer backup";
        b.run = backup_cards;
        c.rows.push_back(b);
        Row o;
        o.label = L"Pasta de backups";
        o.action = L"Abrir pasta";
        o.run = [] { open_folder(L"backup_memcards"); };
        c.rows.push_back(o);
        Row s;
        s.group = L"ESTADOS SALVOS";
        s.label = L"Save states";
        s.info = L"Estados salvos com F5 (slots 1 a 9). Só funcionam na mesma versão do gt.exe em que foram feitos.";
        s.action = L"Abrir pasta";
        s.run = [] { open_folder(L"states"); };
        c.rows.push_back(s);
        g_cats.push_back(c);
    }
    // Texturas
    {
        Category c{L"Texturas", L"Texturas", L"Captura e troca de texturas.", {}};
        Row v;
        v.group = L"FERRAMENTAS";
        v.label = L"Visualizador de texturas";
        v.info = L"Abre o visualizador no navegador, para dar nome, agrupar e exportar as texturas capturadas.";
        v.action = L"Abrir";
        v.run = [] { ShellExecuteW(nullptr, L"open", path(L"Visualizador_Texturas.bat").c_str(), nullptr, g_dir.c_str(), SW_SHOWMINNOACTIVE); };
        c.rows.push_back(v);
        Row cap;
        cap.label = L"Capturas (F4)";
        cap.info = L"No jogo, F4 alterna a captura: CARRO, PISTA, MENUS. As texturas vão para textures/GranTurismo.";
        cap.action = L"Abrir pasta";
        cap.run = [] { open_folder(L"textures\\GranTurismo"); };
        c.rows.push_back(cap);
        Row rep;
        rep.label = L"Texturas novas (F12)";
        rep.info = L"Coloque aqui as texturas melhoradas (nome = chave da textura). No jogo, F12 liga, desliga e recarrega.";
        rep.action = L"Abrir pasta";
        rep.run = [] { open_folder(L"textures\\replace"); };
        c.rows.push_back(rep);
        g_cats.push_back(c);
    }
    // Sobre
    {
        Category c{L"Sobre", L"Sobre", L"", {}};
        auto ro = [&](const wchar_t* group, const wchar_t* label, const wchar_t* value) {
            Row r;
            if (group) r.group = group;
            r.label = label;
            std::wstring v = value;
            r.text = [v] { return v; };
            c.rows.push_back(r);
        };
        ro(L"GTSTATICRECOMP", L"Jogo", L"Gran Turismo (USA) recompilado para Windows");
        ro(nullptr, L"Launcher", (std::wstring(L"Versão ") + kVersion).c_str());
        ro(nullptr, L"Renderizadores", L"Software (CPU) e OpenGL (GPU)");
        ro(nullptr, L"Aviso", L"Projeto de fã, sem relação com a Sony ou a Polyphony Digital");
        g_cats.push_back(c);
    }
}

// ---- what's new ----------------------------------------------------------------------------------
struct News { std::wstring version, summary; std::vector<std::wstring> items; };
static const std::vector<News> kNews = {
    {L"1.0",
     L"Renderizador próprio na placa de vídeo, até 8x com anti-serrilhado; Exit no menu inicial; "
     L"overlay de desempenho; e este launcher.",
     {L"Renderizador OpenGL: o jogo é desenhado pela placa de vídeo, com cerca de 5x menos uso da CPU a 4x. "
      L"Escolha em Configurações > Gráficos ou com a tecla Insert.",
      L"Resolução até 8x com GPU. A imagem é reduzida pela placa de vídeo para o tamanho da tela, o que "
      L"suaviza as bordas (anti-serrilhado por supersampling).",
      L"Dither desligado com GPU: cores em 24 bits, lisas e sem faixas.",
      L"Apresentação em Direct3D 9, 11, 12 ou OpenGL.",
      L"Overlay de desempenho (tecla Home): FPS, CPU, GPU, temperatura e memória de vídeo.",
      L"Item Exit no menu inicial, à direita de Options, com o som e o pisca do próprio jogo.",
      L"O jogo lembra a tela cheia (F11) e a janela cabe no monitor.",
      L"Tabela das fontes do jogo, com todos os acentos, para uma futura tradução."}},
};

// ---- window state ----------------------------------------------------------------------------
enum Page { MAIN, SETTINGS };
static HWND g_wnd;
static Page g_page = MAIN;
static int g_cat = 1;  // Gráficos
static float g_scroll = 0, g_news_scroll = 0;
static std::unique_ptr<Bitmap> g_bg, g_bg_scaled;
static int g_bg_w = 0, g_bg_h = 0;
static HANDLE g_game = nullptr;  // running game process

struct Hit { RectF r; int id; };
static std::vector<Hit> g_hits;
static int g_hover = -1, g_info = -1;  // hovered hit id; row whose (i) is hovered
static PointF g_mouse;

// hit ids
enum {
    H_PLAY = 1, H_GEAR, H_SEL_PREV, H_SEL_NEXT, H_LANG_PREV, H_LANG_NEXT, H_BACK, H_NEWS,
    H_CAT = 100,        // + category index
    H_PREV = 1000,      // + row index
    H_NEXT = 2000,
    H_ACTION = 3000,
    H_INFO = 4000,
};

static Color rgba(int r, int g, int b, int a = 255) { return Color((BYTE)a, (BYTE)r, (BYTE)g, (BYTE)b); }

static Font* font(float px, int style = FontStyleRegular, const wchar_t* fam = L"Bahnschrift") {
    // "Bahnschrift SemiBold" is already a heavier face: asking for bold on top of it makes Windows
    // embolden it artificially, which distorts letters such as T and R
    if (wcscmp(fam, L"Bahnschrift SemiBold") == 0) style &= ~FontStyleBold;
    static std::vector<std::unique_ptr<Font>> cache;
    static std::vector<std::tuple<float, int, std::wstring>> keys;
    for (size_t i = 0; i < keys.size(); i++)
        if (std::get<0>(keys[i]) == px && std::get<1>(keys[i]) == style && std::get<2>(keys[i]) == fam) return cache[i].get();
    FontFamily ff(fam);
    std::unique_ptr<Font> f(ff.IsAvailable() ? new Font(&ff, px, style, UnitPixel) : new Font(L"Segoe UI", px, style, UnitPixel));
    keys.push_back({px, style, fam});
    cache.push_back(std::move(f));
    return cache.back().get();
}

static SizeF measure(Graphics& g, const std::wstring& s, Font* f) {
    RectF out;
    g.MeasureString(s.c_str(), -1, f, PointF(0, 0), StringFormat::GenericTypographic(), &out);
    return SizeF(out.Width, out.Height);
}

// text with extra letter spacing (the GT4 launcher's uppercase headings)
static float tracked(Graphics& g, const std::wstring& s, Font* f, float x, float y, const Color& c, float track,
                     bool measure_only = false) {
    SolidBrush b(c);
    float start = x;
    for (wchar_t ch : s) {
        wchar_t one[2] = {ch, 0};
        SizeF sz = measure(g, one, f);
        if (ch == L' ') sz.Width = f->GetSize() * 0.3f;
        // whole-pixel positions: every letter is fitted to the pixel grid the same way
        if (!measure_only) g.DrawString(one, 1, f, PointF(std::round(x), std::round(y)), StringFormat::GenericTypographic(), &b);
        x += sz.Width + track;
    }
    return x - track - start;
}

static void text(Graphics& g, const std::wstring& s, Font* f, float x, float y, const Color& c) {
    SolidBrush b(c);
    g.DrawString(s.c_str(), -1, f, PointF(std::round(x), std::round(y)), StringFormat::GenericTypographic(), &b);
}

static float wrapped(Graphics& g, const std::wstring& s, Font* f, RectF r, const Color& c, bool draw = true) {
    StringFormat sf;
    sf.SetTrimming(StringTrimmingWord);
    RectF out;
    g.MeasureString(s.c_str(), -1, f, RectF(r.X, r.Y, r.Width, 10000), &sf, &out);
    if (draw) {
        SolidBrush b(c);
        g.DrawString(s.c_str(), -1, f, RectF(r.X, r.Y, r.Width, out.Height + 4), &sf, &b);
    }
    return out.Height;
}

static void add_hit(RectF r, int id) { g_hits.push_back({r, id}); }

static void round_rect(GraphicsPath& p, RectF r, float rad) {
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}

// ---- logo ------------------------------------------------------------------------------------------
// ui/logo.png when present (any PNG with a transparent background, placed by the user); otherwise
// a drawn emblem and lettering. The logo block is 1.5 x h tall.
static std::unique_ptr<Bitmap> g_logo;

static void draw_logo(Graphics& g, float x, float y, float h, bool subtitle = true) {
    if (g_logo) {
        float lh = h * 1.5f;
        float lw = lh * g_logo->GetWidth() / (float)g_logo->GetHeight();
        InterpolationMode im = g.GetInterpolationMode();
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.DrawImage(g_logo.get(), RectF(x, y, lw, lh));
        g.SetInterpolationMode(im);
        return;
    }
    float s = h / 100.f;
    // blue "G": a thick arc with an inner bar
    {
        SolidBrush blue(rgba(20, 40, 210));
        GraphicsPath p;
        p.AddArc(x + 0 * s, y + 0 * s, 120 * s, 100 * s, 120, 160);
        p.AddArc(x + 34 * s, y + 26 * s, 64 * s, 50 * s, 280, -160);
        p.CloseFigure();
        g.FillPath(&blue, &p);
        // inner bar of the G (slanted)
        PointF bar[4] = {PointF(x + 60 * s, y + 52 * s), PointF(x + 96 * s, y + 52 * s), PointF(x + 88 * s, y + 96 * s),
                         PointF(x + 52 * s, y + 96 * s)};
        g.FillPolygon(&blue, bar, 4);
    }
    // red "T": top bar and slanted stem
    {
        SolidBrush red(rgba(200, 10, 20));
        PointF top[4] = {PointF(x + 108 * s, y + 0 * s), PointF(x + 196 * s, y + 0 * s), PointF(x + 190 * s, y + 24 * s),
                         PointF(x + 102 * s, y + 24 * s)};
        g.FillPolygon(&red, top, 4);
        PointF stem[4] = {PointF(x + 122 * s, y + 24 * s), PointF(x + 154 * s, y + 24 * s), PointF(x + 136 * s, y + 96 * s),
                          PointF(x + 104 * s, y + 96 * s)};
        g.FillPolygon(&red, stem, 4);
    }
    // GRAN TURISMO
    Font* big = font(34 * s, FontStyleBoldItalic, L"Arial Black");
    Font* small = font(11.5f * s, FontStyleBold, L"Arial");
    SolidBrush shadow(rgba(0, 0, 0, 160));
    g.DrawString(L"GRAN TURISMO", -1, big, PointF(x + 2 * s + 2, y + 98 * s + 2), StringFormat::GenericTypographic(), &shadow);
    SolidBrush white(rgba(255, 255, 255));
    g.DrawString(L"GRAN TURISMO", -1, big, PointF(x + 2 * s, y + 98 * s), StringFormat::GenericTypographic(), &white);
    if (subtitle) tracked(g, L"THE REAL DRIVING SIMULATOR", small, x + 6 * s, y + 140 * s, rgba(235, 235, 235), 1.2f * s);
}

// ---- painting --------------------------------------------------------------------------------
static void draw_bg(Graphics& g, int W, int H) {
    if (g_bg && (g_bg_w != W || g_bg_h != H || !g_bg_scaled)) {
        g_bg_scaled.reset(new Bitmap(W, H, PixelFormat32bppPARGB));
        Graphics bg(g_bg_scaled.get());
        bg.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        float iw = (float)g_bg->GetWidth(), ih = (float)g_bg->GetHeight();
        float k = std::max(W / iw, H / ih);  // cover
        float dw = iw * k, dh = ih * k;
        bg.DrawImage(g_bg.get(), RectF((W - dw) / 2, (H - dh) / 2, dw, dh));
        g_bg_w = W;
        g_bg_h = H;
    }
    if (g_bg_scaled) g.DrawImage(g_bg_scaled.get(), 0, 0);
    else {
        SolidBrush b(rgba(20, 22, 28));
        g.FillRectangle(&b, 0, 0, W, H);
    }
}

static void gear(Graphics& g, float cx, float cy, float r, const Color& c) {
    Pen p(c, r * 0.22f);
    g.DrawEllipse(&p, cx - r * 0.55f, cy - r * 0.55f, r * 1.1f, r * 1.1f);
    SolidBrush b(c);
    for (int i = 0; i < 8; i++) {
        float a = i * 3.14159265f / 4;
        GraphicsState st = g.Save();
        g.TranslateTransform(cx, cy);
        g.RotateTransform(a * 180 / 3.14159265f);
        g.FillRectangle(&b, -r * 0.14f, -r, r * 0.28f, r * 0.42f);
        g.Restore(st);
    }
}

static void chevron(Graphics& g, float cx, float cy, float sz, bool left, const Color& c) {
    Pen p(c, 1.6f);
    p.SetLineJoin(LineJoinRound);
    float d = left ? 1 : -1;
    PointF pts[3] = {PointF(cx + d * sz * 0.5f, cy - sz), PointF(cx - d * sz * 0.5f, cy), PointF(cx + d * sz * 0.5f, cy + sz)};
    g.DrawLines(&p, pts, 3);
}

static std::wstring choice_label(const Row& r) {
    std::string cur = r.key.rfind("launcher:", 0) == 0 ? g_lcfg.get(r.key.substr(9), "hide") : cfgv(r.key);
    for (auto& c : r.choices())
        if (c.value == cur) return c.label;
    return widen(cur);
}

static void paint_main(Graphics& g, int W, int H) {
    draw_bg(g, W, H);
    // darken the left and the bottom so the text reads
    {
        // GDI+ gradients repeat past their end points: fill exactly the gradient's span
        float lw = W * 0.55f;
        LinearGradientBrush lb(PointF(-1, 0), PointF(lw + 1, 0), rgba(0, 0, 0, 170), rgba(0, 0, 0, 0));
        g.FillRectangle(&lb, RectF(0, 0, lw, (float)H));
        float y0 = H * 0.45f;
        LinearGradientBrush bb(PointF(0, y0 - 1), PointF(0, H + 1.f), rgba(0, 0, 0, 0), rgba(0, 0, 0, 200));
        g.FillRectangle(&bb, RectF(0, y0, (float)W, H - y0));
    }
    // settings gear
    bool hg = g_hover == H_GEAR;
    gear(g, 56, 56, 13, hg ? rgba(255, 255, 255) : rgba(220, 220, 220, 220));
    add_hit(RectF(36, 36, 40, 40), H_GEAR);

    // bottom left, top to bottom: logo, renderer selector, language, PLAY
    // the logo block is 1.5 x lh tall (emblem + lettering + subtitle)
    float bw = 250, bh = 54, bx = 90, by = H - 110.f;
    float lh = std::clamp(H * (g_logo ? 0.16f : 0.11f), 56.f, 160.f);
    float lx = bx - 4, ly = by - 96 - lh * 1.5f;
    if (g_logo) {  // centred above PLAY, like the GT4 launcher
        float lw = lh * 1.5f * g_logo->GetWidth() / (float)g_logo->GetHeight();
        lx = std::max(24.f, bx + bw / 2 - lw / 2);
    }
    // language (just above PLAY): flag and name, arrows to the sides change it
    {
        static std::unique_ptr<Bitmap> fl[2];
        static bool tried = false;
        if (!tried) {
            tried = true;
            const wchar_t* fn[2] = {L"screens/menu_inicial/flag_pt.png", L"screens/menu_inicial/flag_en.png"};
            for (int i = 0; i < 2; i++) {
                fl[i].reset(Bitmap::FromFile(path(fn[i]).c_str()));
                if (fl[i] && fl[i]->GetLastStatus() != Ok) fl[i].reset();
            }
        }
        int en = cfgv("idioma") == "en" ? 1 : 0;
        const wchar_t* nome = en ? L"ENGLISH" : L"PORTUGUÊS";
        Font* lf = font(13, FontStyleBold, L"Bahnschrift SemiBold");
        float nw = tracked(g, nome, lf, 0, 0, Color(), 2.5f, true);
        float fw = 30, fh = 20, gap = 10, tot = fw + gap + nw;
        float cx = bx + bw / 2, cy = by - 26;
        float x0 = cx - tot / 2;
        if (fl[en]) g.DrawImage(fl[en].get(), RectF(x0, cy - fh / 2, fw, fh));
        tracked(g, nome, lf, x0 + fw + gap, cy - 8, rgba(235, 235, 235), 2.5f);
        float ax = x0 - 22, bx2 = x0 + tot + 22;
        chevron(g, ax, cy, 5, true, g_hover == H_LANG_PREV ? rgba(255, 255, 255) : rgba(180, 180, 180));
        chevron(g, bx2, cy, 5, false, g_hover == H_LANG_NEXT ? rgba(255, 255, 255) : rgba(180, 180, 180));
        add_hit(RectF(ax - 14, cy - 14, 28, 28), H_LANG_PREV);
        add_hit(RectF(bx2 - 14, cy - 14, 28, 28), H_LANG_NEXT);
    }
    draw_logo(g, lx, ly, lh);
    bool hp = g_hover == H_PLAY;
    if (hp) {
        SolidBrush f(rgba(255, 255, 255, 40));
        g.FillRectangle(&f, bx, by, bw, bh);
    }
    Pen border(rgba(255, 255, 255, hp ? 255 : 220), 1.5f);
    g.DrawRectangle(&border, bx, by, bw, bh);
    Font* pf = font(17, FontStyleBold, L"Bahnschrift SemiBold");
    float tw = tracked(g, L"JOGAR", pf, 0, 0, Color(), 4, true);
    tracked(g, L"JOGAR", pf, bx + (bw - tw) / 2, by + (bh - 17) / 2 - 1, rgba(255, 255, 255), 4);
    add_hit(RectF(bx, by, bw, bh), H_PLAY);
    // selector above the language: renderer + resolution
    {
        std::wstring sel = cfgv("gl") == "1" ? L"GPU" : L"CPU";
        int sc = atoi(cfgv("scale").c_str());
        if (cfgv("gl") != "1") sc = std::min(sc, 4);
        static const std::pair<int, const wchar_t*> names[] = {{0, L"AUTO"}, {3, L"720P"}, {5, L"1080P"}, {6, L"1440P"},
                                                               {9, L"4K"},   {12, L"5K"},  {18, L"8K"}};
        std::wstring res = std::to_wstring(std::max(sc, 1)) + L"X";
        for (auto& n : names)
            if (n.first == sc) res = n.second;
        sel += L"  ·  " + res;
        Font* sf = font(13, FontStyleBold, L"Bahnschrift SemiBold");
        float sw = tracked(g, sel, sf, 0, 0, Color(), 2.5f, true);
        float cy = by - 62;
        tracked(g, sel, sf, bx + (bw - sw) / 2, cy - 8, rgba(230, 230, 230), 2.5f);
        float ax = bx + (bw - sw) / 2 - 28, bx2 = bx + (bw + sw) / 2 + 28;
        chevron(g, ax, cy, 5, true, g_hover == H_SEL_PREV ? rgba(255, 255, 255) : rgba(180, 180, 180));
        chevron(g, bx2, cy, 5, false, g_hover == H_SEL_NEXT ? rgba(255, 255, 255) : rgba(180, 180, 180));
        add_hit(RectF(ax - 14, cy - 14, 28, 28), H_SEL_PREV);
        add_hit(RectF(bx2 - 14, cy - 14, 28, 28), H_SEL_NEXT);
    }

    // what's new panel (right)
    float pw = std::min(420.f, W * 0.34f), px = W - pw - 60, py = 90, ph = H - py - 80;
    if (pw > 260 && ph > 200) {
        SolidBrush pb(rgba(14, 15, 20, 225));
        g.FillRectangle(&pb, px, py, pw, ph);
        Pen pbr(rgba(255, 255, 255, 30), 1);
        g.DrawRectangle(&pbr, px, py, pw, ph);
        const News& n = kNews[0];
        Font* hf = font(13, FontStyleBold, L"Bahnschrift SemiBold");
        tracked(g, L"NOVIDADES", hf, px + 22, py + 22, rgba(235, 235, 235), 2.5f);
        float vw = measure(g, n.version, hf).Width;
        text(g, n.version, hf, px + pw - 22 - vw, py + 22, rgba(200, 200, 200));
        Region clip(RectF(px + 1, py + 54, pw - 2, ph - 56));
        g.SetClip(&clip);
        float y = py + 60 - g_news_scroll;
        float tw2 = pw - 44;
        y += wrapped(g, n.summary, font(14.5f, FontStyleBold, L"Bahnschrift SemiBold"), RectF(px + 22, y, tw2, 0),
                     rgba(255, 255, 255)) + 18;
        tracked(g, L"NOVIDADES", font(12, FontStyleBold, L"Bahnschrift SemiBold"), px + 22, y, rgba(220, 220, 220), 2.2f);
        y += 24;
        Font* bf = font(14);
        for (auto& it : n.items) {
            SolidBrush dot(rgba(220, 220, 220));
            g.FillEllipse(&dot, px + 26, y + 7, 4.f, 4.f);
            y += wrapped(g, it, bf, RectF(px + 40, y, tw2 - 18, 0), rgba(215, 215, 215)) + 8;
        }
        float content = y + g_news_scroll - (py + 60);
        float view = ph - 66;
        g_news_scroll = std::clamp(g_news_scroll, 0.f, std::max(0.f, content - view));
        g.ResetClip();
        add_hit(RectF(px, py, pw, ph), H_NEWS);
    }
    // footer
    Font* ff = font(12);
    std::wstring foot = std::wstring(L"GTStaticRecomp · launcher ") + kVersion;
    float fw = measure(g, foot, ff).Width;
    text(g, foot, ff, W - 60 - fw, H - 34.f, rgba(200, 200, 200, 200));
}

static void paint_settings(Graphics& g, int W, int H) {
    SolidBrush bg(rgba(24, 25, 31));
    g.FillRectangle(&bg, 0, 0, W, H);
    // sidebar
    float sw = 240;
    SolidBrush sb(rgba(14, 15, 20));
    g.FillRectangle(&sb, 0.f, 0.f, sw, (float)H);
    bool hb = g_hover == H_BACK;
    chevron(g, 40, 56, 4, true, hb ? rgba(255, 255, 255) : rgba(200, 200, 200));
    tracked(g, L"VOLTAR", font(12, FontStyleBold, L"Bahnschrift SemiBold"), 52, 49, hb ? rgba(255, 255, 255) : rgba(210, 210, 210), 2);
    add_hit(RectF(28, 40, 110, 32), H_BACK);
    draw_logo(g, 36, 92, 42, true);
    float cy = 190;
    for (size_t i = 0; i < g_cats.size(); i++) {
        bool sel = (int)i == g_cat, hov = g_hover == H_CAT + (int)i;
        if (sel) {
            SolidBrush acc(rgba(40, 110, 255));
            g.FillRectangle(&acc, 20.f, cy - 4, 3.f, 28.f);
        }
        text(g, g_cats[i].name, font(16), 40, cy, sel || hov ? rgba(255, 255, 255) : rgba(170, 172, 180));
        add_hit(RectF(20, cy - 6, sw - 30, 32), H_CAT + (int)i);
        cy += 38;
    }
    text(g, std::wstring(L"Launcher ") + kVersion, font(12), 40, H - 46.f, rgba(140, 142, 150));

    // content
    const Category& c = g_cats[g_cat];
    float x0 = sw + 48, x1 = W - 56.f, top = 0;
    Region clip(RectF(sw, 0, W - sw, (float)H));
    g.SetClip(&clip);
    float y = 44 - g_scroll;
    text(g, c.title, font(30, FontStyleRegular, L"Bahnschrift"), x0, y, rgba(255, 255, 255));
    y += 44;
    if (!c.subtitle.empty()) text(g, c.subtitle, font(13), x0, y, rgba(140, 142, 150));
    y += 40;
    Pen sep(rgba(255, 255, 255, 22), 1);
    Font* lf = font(15);
    Font* vf = font(14.5f, FontStyleBold, L"Bahnschrift SemiBold");
    float vw = std::min(330.f, (x1 - x0) * 0.45f);  // value column width
    for (size_t i = 0; i < c.rows.size(); i++) {
        const Row& r = c.rows[i];
        if (!r.group.empty()) {
            y += i ? 22 : 0;
            tracked(g, r.group, font(12, FontStyleBold, L"Bahnschrift SemiBold"), x0, y, rgba(170, 172, 180), 2.5f);
            y += 26;
            g.DrawLine(&sep, x0, y, x1, y);
        }
        float rh = 44, ry = y;
        bool hov_row = g_mouse.Y >= ry && g_mouse.Y < ry + rh && g_mouse.X >= x0 && g_mouse.X < x1;
        if (hov_row) {
            SolidBrush hb2(rgba(255, 255, 255, 8));
            g.FillRectangle(&hb2, x0 - 10, ry, x1 - x0 + 20, rh);
        }
        text(g, r.label, lf, x0, ry + 13, rgba(230, 230, 235));
        if (!r.info.empty()) {
            float ix = x0 + measure(g, r.label, lf).Width + 12, iy = ry + 14;
            bool hi = g_hover == H_INFO + (int)i;
            Pen ip(hi ? rgba(255, 255, 255) : rgba(160, 162, 170), 1.2f);
            g.DrawEllipse(&ip, ix, iy, 15.f, 15.f);
            text(g, L"i", font(11, FontStyleBold, L"Bahnschrift SemiBold"), ix + 5.5f, iy + 1.5f, hi ? rgba(255, 255, 255) : rgba(170, 172, 180));
            add_hit(RectF(ix - 3, iy - 3, 21, 21), H_INFO + (int)i);
        }
        float vx = x1 - vw;
        if (r.choices) {
            std::wstring v = choice_label(r);
            float w = measure(g, v, vf).Width;
            text(g, v, vf, vx + (vw - w) / 2, ry + 14, rgba(255, 255, 255));
            bool hl = g_hover == H_PREV + (int)i, hr = g_hover == H_NEXT + (int)i;
            chevron(g, vx + 8, ry + rh / 2, 4.5f, true, hl ? rgba(255, 255, 255) : rgba(160, 162, 170));
            chevron(g, x1 - 8, ry + rh / 2, 4.5f, false, hr ? rgba(255, 255, 255) : rgba(160, 162, 170));
            add_hit(RectF(vx - 6, ry, 30, rh), H_PREV + (int)i);
            add_hit(RectF(x1 - 24, ry, 30, rh), H_NEXT + (int)i);
            add_hit(RectF(vx + 24, ry, vw - 48, rh), H_NEXT + (int)i);
        } else {
            float right = x1;
            if (r.run) {
                Font* af = font(13, FontStyleBold, L"Bahnschrift SemiBold");
                float aw = measure(g, r.action, af).Width + 32;
                RectF ar(x1 - aw, ry + 8, aw, rh - 16);
                bool ha = g_hover == H_ACTION + (int)i;
                SolidBrush ab(ha ? rgba(255, 255, 255, 40) : rgba(255, 255, 255, 14));
                g.FillRectangle(&ab, ar);
                Pen ap(rgba(255, 255, 255, ha ? 200 : 90), 1);
                g.DrawRectangle(&ap, ar);
                text(g, r.action, af, ar.X + 16, ar.Y + 7, rgba(255, 255, 255));
                add_hit(ar, H_ACTION + (int)i);
                right = ar.X - 18;
            }
            if (r.text) {
                std::wstring v = r.text();
                float w = measure(g, v, font(14)).Width;
                text(g, v, font(14), right - w, ry + 14, rgba(200, 202, 210));
            }
        }
        y += rh;
        g.DrawLine(&sep, x0, y, x1, y);
    }
    float content = y + g_scroll + 40;
    g_scroll = std::clamp(g_scroll, 0.f, std::max(0.f, content - H));
    g.ResetClip();

    // info tooltip of the hovered (i)
    if (g_hover >= H_INFO && g_hover < H_INFO + 1000) {
        const Row& r = c.rows[g_hover - H_INFO];
        float tw = 380;
        Font* tf = font(13.5f);
        float th = wrapped(g, r.info, tf, RectF(0, 0, tw - 28, 0), Color(), false) + 24;
        float tx = std::min(g_mouse.X + 14, W - tw - 12), ty = g_mouse.Y + 18;
        if (ty + th > H - 10) ty = g_mouse.Y - th - 10;
        SolidBrush tb(rgba(8, 9, 12, 245));
        g.FillRectangle(&tb, tx, ty, tw, th);
        Pen tp(rgba(255, 255, 255, 45), 1);
        g.DrawRectangle(&tp, tx, ty, tw, th);
        wrapped(g, r.info, tf, RectF(tx + 14, ty + 12, tw - 28, 0), rgba(230, 230, 235));
    }
}

static void paint(HDC dc) {
    RECT rc;
    GetClientRect(g_wnd, &rc);
    int W = rc.right, H = rc.bottom;
    if (W <= 0 || H <= 0) return;
    Bitmap buf(W, H, PixelFormat32bppRGB);  // opaque: lets ClearType work
    Graphics g(&buf);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    // ClearType, like Windows' own text (the buffer is fully opaque, which ClearType needs)
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g_hits.clear();
    if (g_page == MAIN) paint_main(g, W, H);
    else paint_settings(g, W, H);
    if (!g_toast.empty() && GetTickCount() < g_toast_until) {
        Font* f = font(14);
        float w = measure(g, g_toast, f).Width + 40;
        RectF r((W - w) / 2, H - 70.f, w, 38);
        SolidBrush b(rgba(10, 10, 14, 235));
        g.FillRectangle(&b, r);
        Pen p(rgba(40, 110, 255), 1);
        g.DrawRectangle(&p, r);
        text(g, g_toast, f, r.X + 20, r.Y + 11, rgba(240, 240, 245));
    }
    Graphics out(dc);
    out.DrawImage(&buf, 0, 0);
}

// ---- actions -------------------------------------------------------------------------------------
static void step_choice(const Row& r, int dir) {
    auto ch = r.choices();
    if (ch.empty()) return;
    bool launcher = r.key.rfind("launcher:", 0) == 0;
    std::string cur = launcher ? g_lcfg.get(r.key.substr(9), "hide") : cfgv(r.key);
    size_t i = 0;
    for (size_t k = 0; k < ch.size(); k++)
        if (ch[k].value == cur) i = k;
    i = (i + ch.size() + (dir > 0 ? 1 : ch.size() - 1)) % ch.size();
    if (launcher) {
        g_lcfg.set(r.key.substr(9), ch[i].value);
        g_lcfg.save();
    } else {
        g_cfg.set(r.key, ch[i].value);
        // the software renderer stops at 4x
        if (r.key == "gl" && ch[i].value == "0") {
            int s = atoi(cfgv("scale").c_str());
            if (s > 4) g_cfg.set("scale", "4");
            else if (s == 3) g_cfg.set("scale", "2");
        }
        g_cfg.save();
    }
}

static DWORD WINAPI wait_game(LPVOID) {
    WaitForSingleObject(g_game, INFINITE);
    PostMessageW(g_wnd, WM_APP + 1, 0, 0);
    return 0;
}

static void play() {
    if (g_game && WaitForSingleObject(g_game, 0) == WAIT_TIMEOUT) {
        toast(L"O jogo já está aberto");
        return;
    }
    if (disc_path().empty()) {
        toast(L"Escolha o disco do jogo em Configurações > Geral");
        return;
    }
    g_cfg.save();
    std::wstring exe = path(L"gt.exe");
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe + L"\"";
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, g_dir.c_str(), &si, &pi)) {
        toast(L"Não foi possível abrir o gt.exe");
        return;
    }
    CloseHandle(pi.hThread);
    if (g_game) CloseHandle(g_game);
    g_game = pi.hProcess;
    if (g_lcfg.get("on_play", "hide") == "close") {
        PostQuitMessage(0);
        return;
    }
    ShowWindow(g_wnd, SW_HIDE);
    CreateThread(nullptr, 0, wait_game, nullptr, 0, nullptr);
}

static void click(int id) {
    if (id == H_PLAY) play();
    else if (id == H_GEAR) { g_page = SETTINGS; g_scroll = 0; }
    else if (id == H_BACK) g_page = MAIN;
    else if (id == H_LANG_PREV || id == H_LANG_NEXT) {
        g_cfg.set("idioma", cfgv("idioma") == "en" ? "pt" : "en");
        g_cfg.save();
    } else if (id == H_SEL_PREV || id == H_SEL_NEXT) {
        // quick selector: GPU auto / 1080p / 1440p / 4K / 8K, CPU auto / 4x
        const char* presets[][2] = {{"1", "0"}, {"1", "5"}, {"1", "6"}, {"1", "9"}, {"1", "18"}, {"0", "0"}, {"0", "4"}};
        const int np = (int)(sizeof presets / sizeof *presets);
        int cur = 0;
        for (int i = 0; i < np; i++)
            if (cfgv("gl") == presets[i][0] && cfgv("scale") == presets[i][1]) cur = i;
        cur = (cur + (id == H_SEL_NEXT ? 1 : np - 1)) % np;
        g_cfg.set("gl", presets[cur][0]);
        g_cfg.set("scale", presets[cur][1]);
        g_cfg.save();
    } else if (id >= H_CAT && id < H_CAT + 100) { g_cat = id - H_CAT; g_scroll = 0; }
    else if (id >= H_PREV && id < H_PREV + 1000) step_choice(g_cats[g_cat].rows[id - H_PREV], -1);
    else if (id >= H_NEXT && id < H_NEXT + 1000) step_choice(g_cats[g_cat].rows[id - H_NEXT], +1);
    else if (id >= H_ACTION && id < H_ACTION + 1000) g_cats[g_cat].rows[id - H_ACTION].run();
}

static int hit_at(float x, float y) {
    for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
        if (it->r.Contains(x, y)) return it->id;
    return -1;
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paint(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)l;
        mm->ptMinTrackSize = {960, 600};
        return 0;
    }
    case WM_MOUSEMOVE: {
        g_mouse = PointF((float)(short)LOWORD(l), (float)(short)HIWORD(l));
        int id = hit_at(g_mouse.X, g_mouse.Y);
        g_hover = id;
        SetCursor(LoadCursor(nullptr, id > 0 && id != H_NEWS ? IDC_HAND : IDC_ARROW));
        InvalidateRect(h, nullptr, FALSE);
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: g_hover = -1; g_mouse = PointF(-1, -1); InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) return TRUE;
        break;
    case WM_LBUTTONUP: {
        int id = hit_at((float)(short)LOWORD(l), (float)(short)HIWORD(l));
        if (id > 0) click(id);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        float d = -(short)HIWORD(w) / 120.f * 60;
        if (g_page == SETTINGS) g_scroll += d;
        else g_news_scroll += d;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_RETURN && g_page == MAIN) play();
        if (w == VK_ESCAPE && g_page == SETTINGS) g_page = MAIN;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_TIMER: {  // hide the toast when it expires
        static bool shown = false;
        bool now = !g_toast.empty() && GetTickCount() < g_toast_until;
        if (now != shown) InvalidateRect(h, nullptr, FALSE);
        shown = now;
        return 0;
    }
    case WM_APP + 1:  // the game closed: show the launcher again with the settings it may have changed
        g_cfg.load();
        ShowWindow(h, SW_SHOW);
        SetForegroundWindow(h);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int show) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_dir = exe;
    g_dir = g_dir.substr(0, g_dir.find_last_of(L"\\/"));
    g_cfg.file = path(L"gt.cfg");
    g_lcfg.file = path(L"launcher.cfg");
    g_cfg.load();
    g_lcfg.load();
    build_model();

    SetProcessDPIAware();
    GdiplusStartupInput gsi;
    ULONG_PTR tok;
    GdiplusStartup(&tok, &gsi, nullptr);
    g_bg.reset(Bitmap::FromFile(path(L"ui\\launcher_bg.jpg").c_str()));
    if (g_bg && g_bg->GetLastStatus() != Ok) g_bg.reset();
    if (GetFileAttributesW(path(L"ui\\logo.png").c_str()) != INVALID_FILE_ATTRIBUTES) {
        g_logo.reset(Bitmap::FromFile(path(L"ui\\logo.png").c_str()));
        if (g_logo && g_logo->GetLastStatus() != Ok) g_logo.reset();
    }

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"GT1Launcher";
    RegisterClassExW(&wc);
    // 16:9, about 85% of the work area
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int ww = (wa.right - wa.left) * 85 / 100, wh = ww * 9 / 16;
    if (wh > (wa.bottom - wa.top) * 90 / 100) { wh = (wa.bottom - wa.top) * 90 / 100; ww = wh * 16 / 9; }
    g_wnd = CreateWindowExW(0, wc.lpszClassName, L"Gran Turismo · Launcher", WS_OVERLAPPEDWINDOW,
                            wa.left + ((wa.right - wa.left) - ww) / 2, wa.top + ((wa.bottom - wa.top) - wh) / 2, ww, wh,
                            nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    ShowWindow(g_wnd, show);
    SetTimer(g_wnd, 1, 500, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    GdiplusShutdown(tok);
    return 0;
}
