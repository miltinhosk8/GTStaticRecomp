from pathlib import Path
from datetime import datetime
import sys
p=Path('runtime/main.cpp')
if not p.is_file(): sys.exit('ERRO: execute na pasta GTStaticRecomp.')
s=p.read_text(encoding='utf-8-sig')
if 'GT notifications overlay v1' in s: sys.exit('Notificacoes ja instaladas.')
if 'GT overlay menu - SDL2 only' not in s: sys.exit('ERRO: instale primeiro o menu F1.')
backup=p.with_name('main.cpp.bak_notificacoes_'+datetime.now().strftime('%Y%m%d_%H%M%S'))
backup.write_text(s,encoding='utf-8')
def change(old,new,label):
 global s
 n=s.count(old)
 if n!=1: sys.exit(f'ERRO em {label}: encontrei {n} trechos; arquivo original preservado. Backup: {backup}')
 s=s.replace(old,new,1)
insert='''// GT notifications overlay v1
static char gt_notice[100] = {};
static Uint32 gt_notice_until = 0;
static void gt_notify(const char* label) {
    snprintf(gt_notice, sizeof gt_notice, "%s", label);
    gt_notice_until = SDL_GetTicks() + 2200;
}
static void gt_notify_scale() {
    char msg[80];
    snprintf(msg, sizeof msg, "RESOLUTION: %dX", user_scale);
    gt_notify(msg);
}
static void gt_notice_draw() {
    if (!renderer || !gt_notice[0] || SDL_TICKS_PASSED(SDL_GetTicks(), gt_notice_until)) return;
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(renderer, &w, &h);
    if (w < 320 || h < 200) return;
    int scale = (w >= 1200 && h >= 700) ? 2 : 1;
    int chars = (int)strlen(gt_notice);
    int bw = (chars * 10 + 30) * scale;
    int bh = 38 * scale;
    int x = std::max(8, w - bw - 20 * scale);
    int y = 18 * scale;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 12, 22, 35, 215);
    SDL_Rect rect{x, y, bw, bh};
    SDL_RenderFillRect(renderer, &rect);
    SDL_SetRenderDrawColor(renderer, 88, 165, 230, 255);
    SDL_RenderDrawRect(renderer, &rect);
    SDL_Color white{235, 245, 255, 255};
    gt_menu_text(x + 15 * scale, y + 11 * scale, gt_notice, scale, white);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}
'''
change('static void gt_menu_draw() {',insert+'\nstatic void gt_menu_draw() {','funcao desenho')
change('    save_settings();\n}\n\nvoid frontend_poll_input() {','''    save_settings();
    if (gt_menu_selected == 0) gt_notify_scale();
    else if (gt_menu_selected == 1) gt_notify(widescreen() ? "WIDESCREEN: ON" : "WIDESCREEN: OFF");
    else if (gt_menu_selected == 2) gt_notify(g_pgxp ? "PGXP: ON" : "PGXP: OFF");
    else if (gt_menu_selected == 3) gt_notify(gpu_dither() ? "DITHER: ON" : "DITHER: OFF");
}

void frontend_poll_input() {''','mudanca no menu')
change('''                user_scale = user_scale >= 4 ? 1 : user_scale * 2;
                save_settings();''','''                user_scale = user_scale >= 4 ? 1 : user_scale * 2;
                save_settings();
                gt_notify_scale();''','F10')
change('''                g_pgxp = !g_pgxp;
                save_settings();''','''                g_pgxp = !g_pgxp;
                save_settings();
                gt_notify(g_pgxp ? "F8 PGXP: ON" : "F8 PGXP: OFF");''','F8')
change('''                gpu_set_dither(!gpu_dither());
                save_settings();''','''                gpu_set_dither(!gpu_dither());
                save_settings();
                gt_notify(gpu_dither() ? "F7 DITHER: ON" : "F7 DITHER: OFF");''','F7')
change('''                set_widescreen(!widescreen());
                save_settings();''','''                set_widescreen(!widescreen());
                save_settings();
                gt_notify(widescreen() ? "F9 WIDESCREEN: ON" : "F9 WIDESCREEN: OFF");''','F9')
change('''    gt_menu_draw();
    SDL_RenderPresent(renderer);''','''    gt_menu_draw();
    if (!gt_menu_open) gt_notice_draw();
    SDL_RenderPresent(renderer);''','mostrar notificacao')
p.write_text(s,encoding='utf-8')
print('Notificacoes instaladas. Backup:',backup)
print('Compile: cmake --build build/release -j 4')
