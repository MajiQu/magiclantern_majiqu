/*
 * ui — UPRAVY UI v LV pro 5D3.123 (samostatny modul od 07.10.2026; nezavisly na lvfix/lvplay).
 *
 * UI1: CANON 16:9 PRUHY VYP. Canon je kresli dialogem LiveViewBackground (handle MEM(0x3789C)): ramy 0x19–0x1C (cerna
 * idx 02) + linky 4 px 0x1D–0x20 (seda idx 2D). Jediny, kdo je ZOBRAZUJE, je SubMovieAspect 0xFF65AC38 (jediny volajici
 * bl na 0xFF65B738 v masteru 0xFF65B300; ve fn jen DlgItem visible 1/0 + move/resize + flush, nic jineho).
 * ⇒ vstup 0xFF65AC38 = `bx lr` (1 cache slot, index 0x420) ⇒ polozky zustanou skryte (pri vzniku dialogu skryte jsou:
 * CBAR00 — prvni ~4 s LV pruhy nejsou). Plati pro Global Draw ON i OFF, nulova cena za snimek, zadna uloha.
 * Kdyz uz Canon pruhy rozvrhl pred nactenim modulu (cache masteru 0x37898+0x14 ≠ 0), skryjeme 8 polozek jednou
 * stejne jako Canon ve vetvi HDMI (0xFF359328(dlg,item,0) + flush 0xFF453EF8).
 * Zdroj: research_canon_169_listy_kdo_kresli_2026_10_03 + ddecomp 0xFF65AC38 / 0xFF65B300 (07.10.).
 *
 * UI anglicky, logy a komentare cesky. ⚠️ ML snprintf umi jen %d %x %08x %s.
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <config.h>
#include <patch.h>
#include <mem.h>

#ifndef UI_BUILD
#define UI_BUILD "dev"
#endif

#define CB_FN       0xFF65AC38u   /* SubMovieAspect: rozmisti a zobrazi ramy/linky */
#define CB_FN_ORIG  0xE92D4FFFu   /* push {r0-r11,lr} */
#define CB_BXLR     0xE12FFF1Eu
#define CB_DLG      0x0003789Cu   /* MEM = handle dialogu LiveViewBackground (0 = neni) */
#define CB_LAID     0x000378ACu   /* 0x37898+0x14: cache masteru (≠ 0 = rozvrzeno) */
#define CB_SHOW     0xFF359328u   /* (dlg, item, on) = DlgItem prop 1 */
#define CB_FLUSH    0xFF453EF8u   /* (dlg) = flush dirty obdelniku */

static CONFIG_INT("ui.cbars", cb_hide, 1);   /* 1 = Canon 16:9 pruhy skryte, 0 = Canon */
static int cb_ret = -99;                     /* navrat patch_instruction (0 = aktivni) */
static int cb_hid = 0;                       /* kolikrat jsme skryli uz zobrazene polozky */

static void ui_log(const char *what)
{
    char b[256];
    int n = snprintf(b, sizeof(b), "ui %s | %s | KONFIG cbars %d | patch 0x%08x ret %d (ROM 0x%08x) | dlg 0x%08x laid %d | hid %d | t %d ms\n",
                     UI_BUILD, what, cb_hide, CB_FN, cb_ret, MEM(CB_FN), MEM(CB_DLG), MEM(CB_LAID), cb_hid, (int)get_ms_clock());
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/UI.TXT");
    if (f) { FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
}

/* skryt 8 polozek jako Canon ve vetvi HDMI (0xFF65AC38: par ram+linka, flush) */
static void cb_hide_now(void)
{
    uint32_t dlg = MEM(CB_DLG);
    if (!dlg || !MEM(CB_LAID)) return;
    for (int it = 0x19; it <= 0x1C; it++) {
        ((void (*)(uint32_t, int, int))CB_SHOW)(dlg, it, 0);
        ((void (*)(uint32_t, int, int))CB_SHOW)(dlg, it + 4, 0);
        ((int (*)(uint32_t))CB_FLUSH)(dlg);
    }
    cb_hid++;
}

static void cb_apply(void)
{
    if (cb_hide && cb_ret != 0) {
        cb_ret = patch_instruction(CB_FN, CB_FN_ORIG, CB_BXLR, "ui: Canon 16:9 bars off");
        if (cb_ret == 0) cb_hide_now();
    } else if (!cb_hide && cb_ret == 0) {
        unpatch_memory(CB_FN);   /* pruhy se vrati pri dalsim rozvrzeni Canonu (start LV, DISP, zoom) */
        cb_ret = -99;
    }
}

static MENU_SELECT_FUNC(cb_select)
{
    cb_hide = !cb_hide;
    cb_apply();
    ui_log("menu");
}

static MENU_UPDATE_FUNC(cb_update)
{
    if (cb_hide && cb_ret != 0) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Patch failed (%d), see ML/LOGS/UI.TXT.", cb_ret);
    else if (!cb_hide) MENU_SET_HELP("Canon bars come back at the next LV layout change (LV start, DISP, zoom).");
}

static struct menu_entry ui_menu[] = {
    {
        .name    = "Canon 16:9 bars",
        .priv    = &cb_hide,
        .select  = cb_select,
        .update  = cb_update,
        .max     = 1,
        .choices = CHOICES("Show", "Hide"),
        .help    = "Hide Canon black 16:9 frames and grey lines in LiveView (GD ON and OFF).",
    },
};

static unsigned int ui_init(void)
{
    cb_apply();
    ui_log("init");
    menu_add("Overlay", ui_menu, COUNT(ui_menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(ui_init)
MODULE_INFO_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(cb_hide)
MODULE_CONFIGS_END()
