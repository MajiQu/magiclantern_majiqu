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
#include "../lvfix/lvfix_api.h"   /* CL2 brana zapisu na kartu (fio_ok) */
extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
extern volatile int __attribute__((weak)) lvfix_dbgkit;   /* RC1: UI.TXT je diagnostika ⇒ jen s debug kitem (lvdbg) */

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
static void key_step(uint32_t now);
static unsigned int rb_tick(unsigned int ctx)
{
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return CBR_RET_CONTINUE;
    key_step((uint32_t)get_ms_clock());   /* KEY4 */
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

/* KEY4 (user 01.11.: „dej tam na vyber vsechny polozky z live view — false color, cropmarks atd., dual iso, global draw; Creative dnes
 * default“; nahrazuje KEY2 28.10. = jen Q → False color). 4 tlacitka v LV = volitelna akce (Prefs → Button shortcuts), vychozi Canon.
 * Akce: prepnout LV polozku (jadro kib_lv_toggle = stejne promenne jako ML menu Overlay), Global Draw (prohlednout obraz bez overlayu),
 * Dual ISO (dual_iso.mo; nahled dal podle Crop mood > Dual ISO). Crop mood preset zamerne ne (user: patri do RATE menu).
 * Histogram a Magic Zoom ne (GD ON: histogram zastavi obraz, MZ nejede — project_TODO_GD_ON_histogram_zamrzne_MZ_2026_10_27).
 * Surove kody (CBR_KEYPRESS_RAW typ 0, research_2026_10_28_vecer R8 §5 [R]): Q 0x1D; M-Fn 0x18 (MPU ho posle jen mimo mereni);
 * LIGHT 0x20 (jen stisk; MPU horni LCD rozsviti sam); Creative photo 0x23 pri stisku I pusteni ⇒ akce na 1., 2. do 1,5 s jen spolknout
 * (jinak Canon otevre Picture Style; lvplay AU3 [M]). `*` / AF-ON nejdou (MPU je posila jako „metering start“ 0x4E = pulka spouste, R8).
 * V LV bez Canon dialogu (liveview_display_idle — v prehravaci lvplay GUI rezim 86 ⇒ neplati), mimo ML menu a REC: v haku jen priznak
 * a spolknout (pravidlo 4), prace v rb_tick (CBR_SHOOT_TASK). Overlay zapnuty s GD VYP zapne GD v LV; jeho vypnuti tlacitkem GD vrati.
 * Zpetna vazba: kratka hlaska nahore uprostred kreslena opakovane 1,2 s (NotifyBox v 1x1 Full neni videt — feedback_notifybox). */
#define KEY_N 4
static const int key_code[KEY_N] = { 0x1D, 0x18, 0x20, 0x23 };
static CONFIG_INT("ui.qbtn", qb_mode, 0);       /* 0 Canon, 1 False color (= KEY2), 2.. viz act_name */
static CONFIG_INT("ui.mfnbtn", mfb_mode, 0);
static CONFIG_INT("ui.lightbtn", lb_mode, 0);
static CONFIG_INT("ui.crebtn", crb_mode, 0);
static int * const key_mode[KEY_N] = { &qb_mode, &mfb_mode, &lb_mode, &crb_mode };
enum { A_CANON, A_FC, A_GD, A_ZEB, A_PEAK, A_CROP, A_SPOT, A_WAVE, A_VECT, A_LEVEL, A_GHOST, A_DISO, A_N };
static const char * const act_name[A_N] = { "Canon", "False color", "Global Draw", "Zebras", "Focus peaking", "Cropmarks", "Spotmeter",
                                            "Waveform", "Vectorscope", "Level", "Ghost image", "Dual ISO" };
static const int act_kib[A_N] = { 0, 3, 0, 1, 2, 4, 5, 6, 7, 8, 9, 0 };   /* id pro kib_lv_toggle (zebra.c) */
extern int kib_global_draw_lv(int on);
extern int kib_lv_toggle(int id);
extern int liveview_display_idle(void);
extern void redraw(void);
extern WEAK_FUNC(ret_0) int dual_iso_set_enabled(bool enabled);
extern WEAK_FUNC(ret_0) int dual_iso_is_enabled(void);
static volatile int key_req = -1;                 /* index tlacitka k provedeni (rb_tick) */
static volatile uint32_t key_cre_t = 0;           /* cas 1. udalosti Creative (0 = zadna) */
static volatile int key_seen[KEY_N], key_act[KEY_N];   /* citace: surova udalost videna / provedena akce */
static int key_gd_btn = 0;                        /* GD v LV zapnulo tlacitko (pri vypnuti overlaye ho vratit) */
static int key_last = -1, key_last_on = -1;       /* posledni akce + vysledek (log) */
static char toast_s[40]; static uint32_t toast_t = 0; static int toast_up = 0;
static void ui_log(const char *what);
static unsigned int key_raw(unsigned int ctx)
{
    const struct event *e = (const struct event *)ctx;
    if (!e || e->type != 0) return 1;
    int k = 0;
    while (k < KEY_N && key_code[k] != (int)e->param) k++;
    if (k >= KEY_N) return 1;
    key_seen[k]++;
    if (!*key_mode[k] || *key_mode[k] >= A_N) return 1;
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return 1;
    const uint32_t now = (uint32_t)get_ms_clock();
    if (k == 3 && key_cre_t) { const int dup = now - key_cre_t < 1500u; key_cre_t = 0; if (dup) return 0; }   /* pusteni Creative */
    if (!lv || gui_menu_shown() || RECORDING || !liveview_display_idle()) return 1;
    if (k == 3) key_cre_t = now ? now : 1;
    key_req = k;
    return 0;
}
static void key_step(uint32_t now)   /* rb_tick (CBR_SHOOT_TASK) */
{
    const int k = key_req;
    if (k >= 0) {
        key_req = -1;
        const int a = *key_mode[k];
        int on = -1;
        if (a == A_GD) { const int p = kib_global_draw_lv(1); if (p & 1) kib_global_draw_lv(0); on = !(p & 1); key_gd_btn = 0; }
        else if (a == A_DISO) { if (dual_iso_set_enabled(dual_iso_is_enabled() ? 1 : 0)) { on = !dual_iso_is_enabled(); dual_iso_set_enabled(on); } }
        else if (a > A_CANON && a < A_N) {
            on = kib_lv_toggle(act_kib[a]);
            if (on == 1) { if (!(kib_global_draw_lv(1) & 1)) key_gd_btn = 1; }
            else if (on == 0 && key_gd_btn) { kib_global_draw_lv(0); key_gd_btn = 0; }
        }
        key_act[k]++; key_last = a; key_last_on = on;
        if (a == A_DISO && on < 0) snprintf(toast_s, sizeof(toast_s), "Dual ISO: no module");
        else snprintf(toast_s, sizeof(toast_s), "%s %s", act_name[a], on ? "ON" : "OFF");
        toast_t = now; toast_up = 1;
        redraw();
        ui_log("key");
    }
    static int seen_prev = 0; static uint32_t seen_t = 0;   /* pasivne: dorazi M-Fn / LIGHT / Creative v LV? (i v rezimu Canon) */
    const int seen = key_seen[0] + key_seen[1] + key_seen[2] + key_seen[3];
    if (seen != seen_prev) { seen_prev = seen; seen_t = now ? now : 1; }
    else if (seen_t && now - seen_t >= 3000u && !RECORDING) { seen_t = 0; ui_log("keys"); }
    if (!toast_up) return;
    if (now - toast_t >= 1200u || !lv || gui_menu_shown() || RECORDING) { toast_up = 0; redraw(); return; }
    const int f = FONT(FONT_LARGE, COLOR_WHITE, COLOR_TRANSPARENT_BLACK);
    bmp_printf(f, 360 - bmp_string_width(f, toast_s) / 2, 56, "%s", toast_s);   /* y 56: v hornim pruhu 2.46; mimo testovaci body krytu lvfix */
}

static void ui_log(const char *what)
{
    char b[640];
    int n = snprintf(b, sizeof(b), "ui %s | %s | KONFIG cbars %d | patch 0x%08x ret %d (ROM 0x%08x) | dlg 0x%08x laid %d | hid %d"
                     " | UI2 lvinfo %d patch ret %d (0x%08x) dlg 0x%08x disp %d win_vis %d hid %d infotype %d | FX177 sloty volne %d"
                     " | RB1 rec jas %d user %d lcdmode %d lvl %d zvyseni %d navratu %d po startu %d"
                     " | KEY4 mody Q/MFn/LIGHT/Cre %d/%d/%d/%d videno %d/%d/%d/%d akci %d/%d/%d/%d posl akce %d stav %d gd_btn %d | t %d ms\n",
                     UI_BUILD, what, cb_hide, CB_FN, cb_ret, MEM(CB_FN), MEM(CB_DLG), MEM(CB_LAID), cb_hid,
                     li_hide, li_ret, MEM(LI_ADDR), MEM(LI_DLG), (int)MEM(LI_DISP), (int)li_win_vis(), li_hid, (int)MEM(0x46B54u), ui_free,
                     rb_mode, rb_user, rb_lcdmode, backlight_level, rb_up, rb_down, rb_fix,
                     qb_mode, mfb_mode, lb_mode, crb_mode, key_seen[0], key_seen[1], key_seen[2], key_seen[3],
                     key_act[0], key_act[1], key_act[2], key_act[3], key_last, key_last_on, key_gd_btn, (int)get_ms_clock());
    if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
    /* Pravidlo 2 (R1 27.10.: driv primo FIO): zapis jen pres branu lvfix — fio_ok = ne za REC, ne 6 s po klavese zaznamu, ne po vypinaci.
     * Bez lvfix (nebo jina verze API) nic: UI.TXT je jen diagnostika. */
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!lf || !lf->fio_ok() || !(&lvfix_dbgkit && lvfix_dbgkit)) return;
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

#define KEY_CHOICES CHOICES("Canon", "False color", "Global Draw", "Zebras", "Focus peaking", "Cropmarks", "Spotmeter", "Waveform", "Vectorscope", "Level", "Ghost image", "Dual ISO")
#define KEY_HELP     "Canon: as usual. Other: the button turns that LiveView item on/off (Global Draw comes on with it)."
static struct menu_entry qb_menu[] = {
    {
        .name     = "Button shortcuts",
        .select   = menu_open_submenu,
        .help     = "Extra functions for camera buttons in LiveView.",
        .children = (struct menu_entry[]) {
            { .name = "Q in LiveView",        .priv = &qb_mode,  .max = A_N - 1, .choices = KEY_CHOICES, .help = KEY_HELP,
              .help2 = "Canon = Quick Control screen. Not in menus and not during REC." },
            { .name = "M-Fn in LiveView",     .priv = &mfb_mode, .max = A_N - 1, .choices = KEY_CHOICES, .help = KEY_HELP,
              .help2 = "M-Fn (next to the shutter button) works only while the exposure meter is off." },
            { .name = "LIGHT in LiveView",    .priv = &lb_mode,  .max = A_N - 1, .choices = KEY_CHOICES, .help = KEY_HELP,
              .help2 = "LIGHT (top LCD backlight) - Canon still lights the top LCD." },
            { .name = "Creative photo in LV", .priv = &crb_mode, .max = A_N - 1, .choices = KEY_CHOICES, .help = KEY_HELP,
              .help2 = "Canon = Picture Style screen. Dual ISO preview follows Crop mood > Dual ISO." },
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
    menu_add("Prefs", qb_menu, COUNT(qb_menu));     /* KEY2 */
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(ui_init)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW, key_raw, 0)  /* KEY4: Q / M-Fn / LIGHT / Creative = volitelna akce */
    MODULE_CBR(CBR_SHOOT_TASK, rb_tick, 0)   /* RB1 + KEY4 */
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_LCD_BRIGHTNESS_MODE)   /* RB1 */
MODULE_PROPHANDLERS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(cb_hide)
    MODULE_CONFIG(li_hide)
    MODULE_CONFIG(rb_mode)
    MODULE_CONFIG(rb_user)
    MODULE_CONFIG(qb_mode)
    MODULE_CONFIG(mfb_mode)
    MODULE_CONFIG(lb_mode)
    MODULE_CONFIG(crb_mode)
MODULE_CONFIGS_END()
