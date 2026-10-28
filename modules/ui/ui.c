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
 * UI2b (08.10.): CANON CLEAN DISPLEJ BEZ BLIKNUTI SPODNI LISTY. UI2 (skryti celeho okna DlgLiveView, patch 0xFF4B4BFC) vyrazen —
 * v tom okne je i Q a INFO (user: „Q a INFO nefunguje“). Canon ma vlastni cisty displej = LvInfoType 3 (INFO tlacitko, ulozeny v property);
 * v nem zbyva jen spodni lista na 3 s po zmene nastaveni: rozhoduje JudgeBottomInfoDispTimerState 0xFF4B7584 (typ 3/5 ⇒ 1/2, jinak 0;
 * vola StartLiveViewApp 0xFF4BC718 a LOCAL_DIALOG_REFRESH_LV 0xFF4BB3B4: +0x60 = vysledek, 0 ⇒ FUN_ff4bd0bc). Patch 1 instrukce
 * 0xFF4B759C `bne 0xFF4B75E0` (0x1A00000F) → `b` (0xEA00000F) ⇒ vzdy vetev `mov r0,r4(=0)` ⇒ lista se v typu 3/5 neukaze.
 * Q, INFO (cykl typu), AF ramecek, vodovaha beze zmeny; v jinych typech INFO Canon ukazuje info normalne. Cache index 0x580 (volny).
 * Ghidra rom1_deep 08.10. Zdroj: research_canon_LV_info_prekryvy_2026_10_07 (M2).
 *
 * UI anglicky, logy a komentare cesky. ⚠️ ML snprintf umi jen %d %x %08x %s.
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <config.h>
#include <patch.h>
#include <mem.h>
#include <bmp.h>                 /* lvfix_api.h: inline pomucky ld_dots */
#include <property.h>
#include <propvalues.h>
#include <tasks.h>
#include <version.h>             /* MNU1: build_version / build_id / build_date / build_user (About) */
#include "../lvfix/lvfix_api.h"   /* CL2 brana zapisu na kartu (fio_ok) */
extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));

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

#define LI_ADDR     0xFF4B759Cu   /* JudgeBottomInfoDispTimerState: bne 0xFF4B75E0 (typ 3/5?) */
#define LI_ORIG     0x1A00000Fu   /* bne */
#define LI_NEW      0xEA00000Fu   /* b ⇒ vzdy return 0 (bez spodni listy) */
#define LI_DLG      0x0003326Cu   /* MEM = handle dialogu DlgLiveView (0 = neni) — jen log */
#define LI_DISP     (0x00033268u + 0x74u)   /* stav Disp (1) / Undisp (0) — jen log */
static CONFIG_INT("ui.lvinfo3", li_hide, 0); /* UI2b: 1 = v cistem displeji (INFO typ 3) bez 3s spodni listy. Default 0 (Show): user 08.10. —
                                             * bez bliknuti neni pri kolecku videt cas zaverky ⇒ Canon chovani je to spravne; novy klic (stary ulozeny 1 se nenacte) */
static int li_ret = -99;                     /* navrat patch_instruction (0 = aktivni) */
static int li_hid = 0;                       /* nepouzito (UI2) */
static uint32_t li_win_vis(void) { uint32_t d = MEM(LI_DLG); return d ? MEM(MEM(d + 4u) + 4u) : 0xFFu; }
static int cb_ret = -99;                     /* navrat patch_instruction (0 = aktivni) */
static int cb_hid = 0;
static int ui_free = -1;                    /* FX177: volne sloty patchu pri initu ui (sonda) */                       /* kolikrat jsme skryli uz zobrazene polozky */

/* RB1 (user 28.10.: „pri REC se obrazovka zesvetli“): podsviceni LCD = PROP_LCD_BRIGHTNESS 1..7 (totez jako Canon menu „LCD brightness“; jadro
 * set_backlight_level / backlight_level, jako ML powersave „dim“). Tick CBR_SHOOT_TASK: 0,7 s po startu REC zvysit (+1 / +2 / 7), 1 s po konci REC
 * vratit; zadny zapis v GUI/prop haku (pravidlo 4), po vypinaci nic (pravidlo 1). Jen pri rucnim jasu (PROP_LCD_BRIGHTNESS_MODE 1; v Auto ho ML neumi
 * vratit, powersave.c). Nastaveni je trvale v Canonu ⇒ vypnuti za REC (navrat nesmi bezet) by nechalo zvyseny jas ⇒ uzivatelska uroven v cfg
 * (ui.rb_user, uklada ML pri zavreni menu) a ≥ 8 s po startu mimo REC navrat, kdyz backlight_level == zvysena hodnota z rb_user a != rb_user. */
static CONFIG_INT("ui.recbright", rb_mode, 0);   /* 0 OFF, 1 +1, 2 +2, 3 Max (7) */
static CONFIG_INT("ui.rb_user", rb_user, 0);     /* posledni uzivatelska uroven mimo REC (0 = nevime) */
extern int backlight_level;
extern void set_backlight_level(int level);
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;   /* lvfix: 1. udalost vypinace / Auto power off */
static int rb_lcdmode = -1;                      /* 0 auto, 1 manual, -1 nevime */
static int rb_on = 0, rb_lvl = 0, rb_boot = 0;   /* zvyseno nami / uroven pred zvysenim / kontrola po startu hotova */
static int rb_up = 0, rb_down = 0, rb_fix = 0;   /* citace: zvyseni, navraty po REC, navrat po startu */
static int rb_tgt(int lvl) { return rb_mode >= 3 ? 7 : (lvl + rb_mode > 7 ? 7 : lvl + rb_mode); }
PROP_HANDLER(PROP_LCD_BRIGHTNESS_MODE) { rb_lcdmode = (int)buf[0]; }   /* jen ulozit */
static unsigned int rb_tick(unsigned int ctx)
{
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return CBR_RET_CONTINUE;
    const uint32_t now = (uint32_t)get_ms_clock();
    const int rec = RECORDING ? 1 : 0, lvl = backlight_level;
    static int prev = -1; static uint32_t edge = 0;
    if (rec != prev) { prev = rec; edge = now; }
    if (lvl < 1 || lvl > 7) return CBR_RET_CONTINUE;
    if (rb_on) {
        if (!rec && (int32_t)(now - edge) >= 1000) { set_backlight_level(rb_lvl); rb_on = 0; rb_down++; }
        return CBR_RET_CONTINUE;
    }
    if (!rb_boot) {
        if (rec || now < 8000u) return CBR_RET_CONTINUE;
        rb_boot = 1;
        if (rb_mode && rb_user >= 1 && rb_user <= 7 && lvl != rb_user && lvl == rb_tgt(rb_user)) { set_backlight_level(rb_user); rb_fix++; return CBR_RET_CONTINUE; }
    }
    if (!rec) { rb_user = lvl; return CBR_RET_CONTINUE; }
    if (rb_mode && rb_lcdmode == 1 && (int32_t)(now - edge) >= 700 && rb_tgt(lvl) > lvl) { rb_lvl = lvl; set_backlight_level(rb_tgt(lvl)); rb_on = 1; rb_up++; }
    return CBR_RET_CONTINUE;
}

static void ui_log(const char *what)
{
    char b[400];
    int n = snprintf(b, sizeof(b), "ui %s | %s | KONFIG cbars %d | patch 0x%08x ret %d (ROM 0x%08x) | dlg 0x%08x laid %d | hid %d"
                     " | UI2 lvinfo %d patch ret %d (0x%08x) dlg 0x%08x disp %d win_vis %d hid %d infotype %d | FX177 sloty volne %d"
                     " | RB1 rec jas %d user %d lcdmode %d lvl %d zvyseni %d navratu %d po startu %d | t %d ms\n",
                     UI_BUILD, what, cb_hide, CB_FN, cb_ret, MEM(CB_FN), MEM(CB_DLG), MEM(CB_LAID), cb_hid,
                     li_hide, li_ret, MEM(LI_ADDR), MEM(LI_DLG), (int)MEM(LI_DISP), (int)li_win_vis(), li_hid, (int)MEM(0x46B54u), ui_free,
                     rb_mode, rb_user, rb_lcdmode, backlight_level, rb_up, rb_down, rb_fix, (int)get_ms_clock());
    if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
    /* Pravidlo 2 (R1 27.10.: driv primo FIO): zapis jen pres branu lvfix — fio_ok = ne za REC, ne 6 s po klavese zaznamu, ne po vypinaci.
     * Bez lvfix (nebo jina verze API) nic: UI.TXT je jen diagnostika. */
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!lf || !lf->fio_ok()) return;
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

/* UI2b: 1 instrukce; ucinek od dalsiho rozhodnuti Canonu (zmena nastaveni / refresh LV) */
static void li_apply(void)
{
    if (li_hide && li_ret != 0) li_ret = patch_instruction(LI_ADDR, LI_ORIG, LI_NEW, "ui: no 3 s bottom bar in clean display");
    else if (!li_hide && li_ret == 0) { unpatch_memory(LI_ADDR); li_ret = -99; }
}

static MENU_SELECT_FUNC(li_select)
{
    li_hide = !li_hide;
    li_apply();
    ui_log("menu lvinfo");
}

static MENU_UPDATE_FUNC(li_update)
{
    if (li_hide && li_ret != 0) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Patch failed (%d), see ML/LOGS/UI.TXT.", li_ret);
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

static MENU_UPDATE_FUNC(rb_update)
{
    if (rb_mode && rb_lcdmode != 1) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Set Canon LCD brightness to Manual (Auto cannot be restored).");
}

static struct menu_entry rb_menu[] = {
    {
        .name    = "REC brightness",
        .priv    = &rb_mode,
        .update  = rb_update,
        .max     = 3,
        .choices = CHOICES("OFF", "+1", "+2", "Max"),
        .help    = "Brighter LCD backlight while recording; your level comes back 1 s after REC stops.",
        .help2   = "Same setting as Canon LCD brightness (Manual only).",
    },
};

/* MNU1 (user 28.10.: info ze stranky „development snapshot“ do menu): Help → About — jen cteni retezcu jadra (version.c, 5D3_123.sym)
 * a build tagu tohoto modulu; zadny soubor, zadna akce. */
static MENU_UPDATE_FUNC(ab_ver_upd)
{
    /* build_version = "KIB.v1.0.5D3123" ⇒ "v1.0" (bez prefixu a modelu) */
    const char *s = build_version; char v[16]; int k = 0;
    if (s[0] == 'K' && s[1] == 'I' && s[2] == 'B' && s[3] == '.') s += 4;
    while (s[k] && k < (int)sizeof(v) - 1 && !(s[k] == '.' && s[k + 1] == '5' && s[k + 2] == 'D')) { v[k] = s[k]; k++; }
    v[k] = 0;
    MENU_SET_VALUE("%s for 5D3 1.2.3", v);
}
static MENU_UPDATE_FUNC(ab_mod_upd)  { MENU_SET_VALUE("%s", UI_BUILD); }
static MENU_UPDATE_FUNC(ab_core_upd) { MENU_SET_VALUE("%s", build_id); }
static MENU_UPDATE_FUNC(ab_date_upd) { MENU_SET_VALUE("%s", build_date); }
static MENU_UPDATE_FUNC(ab_user_upd) { MENU_SET_VALUE("%s", build_user); }
static struct menu_entry ab_menu[] = {
    {
        .name     = "About THE KING IS BACK",
        .select   = menu_open_submenu,
        .help     = "Version, build and credits of this Magic Lantern build.",
        .children = (struct menu_entry[]) {
            { .name = "THE KING IS BACK", .update = ab_ver_upd,  .icon_type = IT_ALWAYS_ON, .help = "Release version (ML core)." },
            { .name = "Modules",          .update = ab_mod_upd,  .icon_type = IT_ALWAYS_ON, .help = "Build tag of the modules (the same tag is in the logs).", .help2 = "Tell it when reporting a problem." },
            { .name = "Core",             .update = ab_core_upd, .icon_type = IT_ALWAYS_ON, .help = "Build tag of the ML core (autoexec.bin)." },
            { .name = "Built on",         .update = ab_date_upd, .icon_type = IT_ALWAYS_ON, .help = "Build date of the ML core." },
            { .name = "Made by",          .update = ab_user_upd, .icon_type = IT_ALWAYS_ON, .help = "Built on the work of the Magic Lantern community." },
            { .name = "Special thanks",   .icon_type = IT_ALWAYS_ON,
              .help  = "a1ex, g3gg0, Danne, asintes, Bilal, Ilia3101, names_are_hard, dfort, nanomad...",
              .help2 = "Full list on the boot screen. And the whole Magic Lantern community." },
            MENU_EOL
        },
    },
};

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
    {
        .name    = "Canon info flash",
        .priv    = &li_hide,
        .select  = li_select,
        .update  = li_update,
        .max     = 1,
        .choices = CHOICES("Show", "Hide"),
        .help    = "Canon clean display (press INFO until the info bars are gone): no bottom bar flash after a setting change.",
        .help2   = "Q and INFO work as usual; other INFO displays show Canon info normally.",
    },
};

/* FX177 (zoom_ux PLAN §2): ui se nacita posledni ⇒ v initu zmerit volne sloty tabulky patchu (MAX_PATCHES 32) sondou patch_memory na vlastni RAM promenne
 * (bez cache lock), hned vratit (unpatch_memory) ⇒ log „sloty volne N“. Rozhodnuti pro dalsi trvale patche: N ≥ 5 (4 prechodne Crop mood „Applying“ + 1). */
static uint32_t ui_probe[32];
static void ui_slots(void)
{
    int n = 0;
    for (; n < 32; n++) if (patch_memory((uintptr_t)&ui_probe[n], 0, 1, "ui: slot probe") != 0) break;
    for (int i = 0; i < n; i++) unpatch_memory((uintptr_t)&ui_probe[i]);
    ui_free = n;
}
static unsigned int ui_init(void)
{
    if (!is_camera("5D3", "1.2.3")) { printf("ui: only for 5D3 1.2.3 => disabled\n"); return 1; }   /* U0: ROM patche (0xFF65AC38, 0xFF4B7584) jen pro 5D3 1.2.3 */
    cb_apply();
    li_apply();   /* UI2 */
    ui_slots();   /* FX177 */
    ui_log("init");
    menu_add("Overlay", ui_menu, COUNT(ui_menu));
    menu_add("Display", rb_menu, COUNT(rb_menu));   /* RB1; MNU1: z Movie do Display (jas LCD) */
    menu_add("Help", ab_menu, COUNT(ab_menu));      /* MNU1 */
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(ui_init)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, rb_tick, 0)   /* RB1 */
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_LCD_BRIGHTNESS_MODE)   /* RB1 */
MODULE_PROPHANDLERS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(cb_hide)
    MODULE_CONFIG(li_hide)
    MODULE_CONFIG(rb_mode)
    MODULE_CONFIG(rb_user)
MODULE_CONFIGS_END()
