/*
 * lvdbg_lvplay.c — prijemce logu prehravace lvplay (FW1, 24.11.2026; F plan D5): souhrn sezeni PnnSUM.TXT a denik PLWAIT.TXT.
 *
 * Driv formatoval a zapisoval lvplay sam (makra SP / pl_wlog). Ted lvplay vola jen lvplay_dl (modules/lvplay/lvplay_dlog.h) s id radku
 * a hodnotami; formaty jsou DOSLOVA v lvdbg_lvplay_fmt.h (generovano z lvplay.c), buffer souhrnu (48 kB) alokuje kit ve stejnou chvili
 * jako driv lvplay (1. prehravani, pl_mem_once) a do tehoz bufferu dal pisou lvfix (client.log) a lvtest (tframe.log).
 * Vysledny text je bajtove stejny: ML snprintf(b, n, …) = vsnprintf(b, n - 1, …) (src/stdio.c), stejne orezy (PL_LOG_SZ - 2, t[N], b[256]).
 * Zapis na kartu jen pres branu lvfix fio_ok (pravidlo 2); lvplay po vypinaci nic nevola (pl_shut / pl_pwr_ev kontroluje on).
 * Menu Debug → 1x3 MLV player (FM1): drive v lvplay (skryte bez kitu); ted jen tady, pres lvplay tapi v11 .menu (promenne a akce v lvplay).
 * UI anglicky, komentare cesky. ⚠️ ML snprintf umi jen %d %x %08x %s.
 */

#include <module.h>
#include <dryos.h>
#include <bmp.h>
#include <menu.h>
#include "../lvfix/lvfix_api.h"
#include "../lvplay/lvplay_dlog.h"
#include "../lvplay/lvplay_tapi.h"
#include "lvdbg_lvplay_fmt.h"

extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
static const struct lvfix_api *lp_lf(void) { return &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0; }

static char *lp_buf = 0; static int lp_cap = 0; static int *lp_len = 0;   /* buffer souhrnu (delka zije v lvplay: ser_sn) */

static char *lp_alloc(int size, int *len)
{
    if (!lp_buf) { lp_buf = malloc(size); lp_cap = lp_buf ? size : 0; }
    lp_len = len;
    return lp_buf;
}
static void lp_log(int id, ...)   /* = driv SP: ser_sn += snprintf(pl_log + ser_sn, PL_LOG_SZ - ser_sn, …); strop PL_LOG_SZ - 2 */
{
    if (!lp_buf || !lp_len || id < 0 || id >= PLD_N) return;
    int n = *lp_len;
    va_list ap;
    va_start(ap, id);
    n += vsnprintf(lp_buf + n, lp_cap - n - 1, pld_fmt[id], ap);
    va_end(ap);
    if (n > lp_cap - 2) n = lp_cap - 2;
    *lp_len = n;
}
static int lp_next_idx(void)   /* = driv pl_session: prvni volne cislo PnnSUM */
{
    uint32_t sz; int i; char fn[32];
    for (i = 0; i < 99; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    return i;
}
static void lp_flush(int idx)   /* = driv ser_flush (FIO_CreateFile pres branu lvfix pl_fcreate) */
{
    if (!lp_buf || !lp_len) return;
    const struct lvfix_api *lf = lp_lf();
    if (lf && !lf->fio_ok()) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", idx);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    FIO_WriteFile(f, lp_buf, *lp_len); FIO_CloseFile(f);
}
static int lp_wready(void) { const struct lvfix_api *lf = lp_lf(); return lf && lf->fio_ok(); }
static void lp_wlog(const char *t)   /* = driv pl_wlog po brane (lvplay kontroluje kit / lf / vypinac / wready) */
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/PLWAIT.TXT"); if (!f) return;
    char b[256]; int n = snprintf(b, sizeof(b), "t=%d %s\n", (int)get_ms_clock(), t); if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }   /* FX565 [M]: 128 B uriznul radek PH3 i s koncem radku */
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void lp_wlogf(int id, ...)   /* = driv { char t[N]; snprintf(t, sizeof(t), …); pl_wlog(t); } v lvplay */
{
    if (id < 0 || id >= PWD_N) return;
    char t[256];
    va_list ap;
    va_start(ap, id);
    vsnprintf(t, pwd_fmt[id].sz - 1, pwd_fmt[id].fmt, ap);
    va_end(ap);
    lp_wlog(t);
}

static const struct lvplay_dlog lp_dl = { .alloc = lp_alloc, .log = lp_log, .next_idx = lp_next_idx, .flush = lp_flush, .wready = lp_wready, .wlog = lp_wlog, .wlogf = lp_wlogf };
extern const struct lvplay_dlog *lvplay_dl __attribute__((weak));

void lvdbg_lvplay_init(void)   /* volano z lvdbg_mods_init */
{
    if (&lvplay_dl) lvplay_dl = &lp_dl;
}

/* ── menu Debug → 1x3 MLV player (vyvoj; texty doslova jako drive v lvplay) ── */
extern const struct lvplay_tapi *lvplay_get_tapi(int ver) __attribute__((weak));
extern int show_cpu_usage_flag;
static const struct lvplay_tmenu *lp_m = 0;

static MENU_UPDATE_FUNC(lp_menu_upd)
{
    const int a = lp_m->avail();
    if (a == 1) { MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs the lvfix module (1x3 LV fix)."); return; }
    if (a == 2) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs 1x3 LiveView (LV fix ON) or 1080p LiveView (crop OFF).");
    MENU_SET_RINFO("%s", lp_m->state());
}
static MENU_UPDATE_FUNC(lp_sel_upd)
{
    const char *nm = 0; int mb = 0, span = 0; const int r = lp_m->clip(&nm, &mb, &span);
    if (r <= 0) { MENU_SET_VALUE("%s", r ? "?" : "no MLV on CF"); return; }
    MENU_SET_VALUE("%s", nm);
    MENU_SET_RINFO("%d MB%s", mb, span ? " +SD" : "");
}
static MENU_SELECT_FUNC(lp_sel_sel) { lp_m->clip_sel(delta); }
static MENU_SELECT_FUNC(lp_gal_sel) { lp_m->gallery(); }
static MENU_SELECT_FUNC(lp_play_sel) { lp_m->play(); }
static struct menu_entry lp_items[] = {
    { .name = "Play",  .select = lp_play_sel, .update = lp_menu_upd, .help = "Closes the menu and plays the selected clip.", .help2 = "During playback: MENU / PLAY = exit, trash = delete clip (twice = exit)." },
    { .name = "Gallery", .select = lp_gal_sel, .update = lp_menu_upd, .help = "Opens the clip gallery (previews). Also: zoom button during playback." },
    { .name = "PLAY button", .max = 1, .choices = CHOICES("Canon playback", "MLV player"), .help = "In movie LiveView the PLAY button starts the MLV player.", .help2 = "LV switches to the clip's mode and back (also from 5.8K)." },
    { .name = "HDMI output", .max = 1, .choices = CHOICES("LCD only", "ON"), .help = "ON: MLV player also on an HDMI 1080 monitor (1x3, 3x3 and 1x1 clips).",
      .help2 = "1x3: HDMI preview = Same as LCD / Fill width. 1x1: 1x1 Full on HDMI." },
    { .name = "Clip",     .select = lp_sel_sel, .update = lp_sel_upd, .help = "Clips on CF, newest first. +SD = card spanning (.M00 on SD)." },
    { .name = "Speed", .max = 1, .choices = CHOICES("all frames", "real time"), .help = "Real time: skips frames the decoder can't keep up with." },
    { .name = "Mute",   .max = 1, .choices = CHOICES("OFF", "ON"), .help = "Mutes the player until you unmute it (kept after power off).", .help2 = "Creative photo button (above RATE). HFR: real time / slow motion." },
    { .name = "Sound",  .max = 5, .choices = CHOICES("OFF", "1", "2", "3", "4", "5"), .help = "Clip sound through the speaker, or headphones when connected.", .help2 = "Real time speed only. Volume 1-5 (5 = Canon playback level)." },
    { .name = "Loop",   .max = 1, .choices = CHOICES("OFF", "ON"), .help = "OFF: stops on the last frame (SET = play again)." },
    { .name = "CPU usage", .priv = &show_cpu_usage_flag, .max = 3, .choices = CHOICES("OFF", "Percentage", "Busy tasks (ABS)", "Busy tasks (REL)"), .help = "Same as Debug > Show CPU usage." },
    { .name = "OSD",      .max = 2, .choices = CHOICES("auto hide", "basic", "+ help"), .help = "INFO during playback cycles: basic, + help, auto hide.", .help2 = "Auto hide: bars on key or pause, fade after 2.5 s, gone at 4 s." },
    MENU_EOL
};
static struct menu_entry lp_menu[] = {
    { .name = "1x3 MLV player", .select = menu_open_submenu, .update = lp_menu_upd,
      .help = "Plays MLV clips. LV switches to the clip's mode and back after.",
      .help2 = "SET pause, <> frame, ^v clip, rear dial +-5 s, trash delete, MENU exit.",
      .children = lp_items },
};
void lvdbg_lvplay_menu(void)   /* volano z lvdbg_init po menu lvdbg (stejne poradi v Debug jako drive) */
{
    const struct lvplay_tapi *t = &lvplay_get_tapi ? lvplay_get_tapi(LVPLAY_TAPI_VER) : 0;
    if (!t || !t->menu) return;
    lp_m = t->menu;
    lp_items[2].priv = lp_m->playbtn; lp_items[3].priv = lp_m->hdmi; lp_items[5].priv = lp_m->rt; lp_items[6].priv = lp_m->mute;
    lp_items[7].priv = lp_m->snd; lp_items[8].priv = lp_m->loop; lp_items[10].priv = lp_m->osd;
    menu_add("Debug", lp_menu, COUNT(lp_menu));
}
int lvdbg_pl_c2_take(void)   /* PL-C2 citac prehravace (radek GD1 v lvdbg_lvfix.c); -1 = bez lvplay */
{
    const struct lvplay_tapi *t = &lvplay_get_tapi ? lvplay_get_tapi(LVPLAY_TAPI_VER) : 0;
    return t && t->c2_take ? (int)*t->c2_take : -1;
}
