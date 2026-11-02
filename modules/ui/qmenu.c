/*
 * qmenu.c — QM1: RYCHLE MENU NA TLACITKU RATE v movie LV (modul ui, 02.11.2026).
 *
 * User 01.11.: „Crop mood preset bych nechal do menu RATE. Rate menu bude vertikalni: mody, WB, cas, ISO, dual ISO, pripadne dalsi.“
 * User 02.11. (rozlozeni „L“): „Svisle vlevo bude menu polozek, a nastaveni pak bude nahore, vzdy vybrana polozka bude jakoby vlevo v rohu,
 * aby bylo videt na obraz, menu bude sloupec a menu polozek radek.“ Memory project_RATE_menu_QM1_plan_2026_11_01, research_2026_10_27_noc/R1_RATE_MENU.md,
 * research_2026_11_02_qm1/QM1_IMPLEMENTACE.md.
 *
 * Kresleni (BMP, pozadi COLOR_TRANSPARENT_BLACK, zbytek obrazu se nezakryva):
 *   - levy horni roh = VZDY vybrana polozka (cerne na zlute); pod ni uzky sloupec ostatnich polozek (poradi rotuje: ▼ posune dalsi do rohu);
 *   - horni pruh vpravo od rohu (vyska 1 radku FONT_MED) = hodnoty vybrane polozky: aktualni cerne na bile, Mode vybrany a NEpotvrzeny cerne na zlute;
 *     radek se posouva, aby vybrana hodnota byla videt.
 *   - y0 = 4 (nad obrazem 3.3K 16:9 y 40+, v cernem pruhu 2.46 y 0–98); s Global Draw, kdyz je ML horni lista nahore (y < 40), tesne pod ni (lvinfo
 *     se prekresluje kazdych ~100 smycek, cast. pri zmene props ⇒ jinak by se pralo).
 * Ovladani (hak CBR_KEYPRESS_RAW v ui.c, typ 0): RATE 0x21 otevre/zavre; joystick ▲ 0x36 / ▼ 0x3D polozka, ◀ 0x3A / ▶ 0x39 hodnota; SET 4 / stred 0x3E
 *   potvrdi Mode; MENU 6 / PLAY 0xB / Q 0x1D / INFO 7 zavre a klavesu propusti; sikme smery, uvolneni (0x35, 5) jen spolknout; ostatni propustit.
 *   RATE v movie LV (Quick menu) se spolkne vzdy (jinak jadro tweaks.c prepne arrow shortcuts ISO/Kelvin); za REC / v Canon dialogu se neotevre.
 *   Kolecka v LV do modulu nechodi (Canon je bere sam: horni = cas) ⇒ zmenu vidi radek pri dalsi kontrole (200 ms).
 * Pravidla: v haku jen fronta + shoot_task_redraw (pravidlo 4); props (iso/shutter/kelvin_toggle), Mode (crop_qm_set, restart LV) a kresleni jen z
 *   ui rb_tick = CBR_SHOOT_TASK (zadna nova uloha); po vypinaci nic (rb_tick konci driv); nekreslit pod kryty lvfix (a1 kryt, cerne kryty pres celou
 *   obrazovku — kontrolni body uvodni obrazovky (620,240) + (360,440)), fatalni hlaskou, prehravacem, ML menu, zhasnutym displejem; zadny patch.
 * Mode = API crop_rec crop_qm_* (radky z tabulek presetu Crop mood, v1.0 jen overene; TEST radky cm_qm_test v crop_rec). ◀▶ jen vybira, SET aplikuje
 *   (crop_rec: priprava 1x3 + zoom bounce pod prekryvem „Applying“), pak se menu zavre. Ostatni polozky se aplikuji hned (◀▶).
 * Log (UI.TXT, jen s debug kitem, pres fio_ok): radek „qm1“ pri zavreni / aplikaci / kontrole zdravi 3 s po aplikaci. UI anglicky, logy a komentare cesky.
 * ⚠️ ML snprintf: jen %d %x %s (zadne %u, %c, %%, %-Ns); 1 snprintf = 1 radek.
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <bmp.h>
#include <property.h>
#include <propvalues.h>
#include <lens.h>
#include <fps.h>
#include "../lvfix/lvfix_api.h"

#ifndef UI_BUILD
#define UI_BUILD "dev"
#endif

extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
extern volatile int __attribute__((weak)) lvfix_dbgkit;
extern volatile int __attribute__((weak)) lvfix_a1cover;
extern volatile int __attribute__((weak)) ml_fatal_state;
extern int crop_qm_count(void) __attribute__((weak));
extern const char * crop_qm_name(int i) __attribute__((weak));
extern int crop_qm_mode(int i) __attribute__((weak));
extern int crop_qm_get(void) __attribute__((weak));
extern int crop_qm_set(int i) __attribute__((weak));
extern int crop_qm_diso(int k) __attribute__((weak));
extern int crop_qm_info(int cfg) __attribute__((weak));
extern int crop_mood_bitget(void) __attribute__((weak));
extern void crop_mood_bitset(int cfg) __attribute__((weak));
extern int liveview_display_idle(void);
extern int get_global_draw(void);
extern int get_ml_topbar_pos(void);
extern int display_is_on(void);
extern void redraw(void);
extern void shoot_task_redraw(void);
extern int get_digic_iso_gain_movie(void);
extern uint8_t bmp_getpixel(int x, int y);

enum { QI_MODE, QI_WB, QI_SHUT, QI_ISO, QI_DISO, QI_BITS, QI_N };
static const char * const qi_name[QI_N] = { "Mode", "WB", "Shutter", "ISO", "Dual ISO", "Bit depth" };
enum { QK_RATE = 1, QK_UP, QK_DOWN, QK_LEFT, QK_RIGHT, QK_SET, QK_MENU, QK_PLAY, QK_Q, QK_INFO };
enum { QC_RATE, QC_MENU, QC_PLAY, QC_Q, QC_INFO, QC_REC, QC_LOST, QC_MODE, QC_CFG, QC_N };   /* duvod zavreni (log) */

/* ── hak (GUI uloha): jen fronta ─────────────────────────────────────────────────────────────────────── */
static volatile int qm_want = 0;                       /* klavesy patri QM1 (hak: RATE otevre / zavre, MENU/PLAY/Q/INFO nuluje; tick pri vynucenem zavreni) */
static volatile uint8_t qm_q[16];
static volatile uint32_t qm_qw = 0, qm_qr = 0;         /* 1 zapisovatel (hak) / 1 ctenar (tick) */
static volatile uint32_t qm_nkey = 0, qm_nrej = 0, qm_nqdrop = 0;   /* spolknuto pri otevrenem / RATE spolknuto bez otevreni (REC, dialog) / fronta plna */
static void qm_push(int k)
{
    if (qm_qw - qm_qr >= 16u) { qm_nqdrop++; return; }
    qm_q[qm_qw & 15u] = (uint8_t)k;
    qm_qw = qm_qw + 1;
}
/* navrat 0 = spolknout, 1 = propustit; on = volba Prefs → Button shortcuts → RATE in LiveView je Quick menu */
int ui_qm_key(int p, int on)
{
    if (!on) return 1;
    if (ml_shutdown_requested) return 1;               /* pravidlo 1 (lvfix_pwr_ev kontroluje ui.c pred volanim) */
    if (!qm_want) {
        if (p != 0x21 || !lv || gui_menu_shown() || !is_movie_mode()) return 1;
        if (!RECORDING && liveview_display_idle()) { qm_want = 1; qm_push(QK_RATE); shoot_task_redraw(); }
        else qm_nrej++;
        return 0;                                      /* RATE v movie LV vzdy spolknout (jinak jadro: arrow shortcuts) */
    }
    int k = 0, pass = 0;
    switch (p) {
        case 0x21: k = QK_RATE; qm_want = 0; break;
        case 0x36: k = QK_UP; break;
        case 0x3D: k = QK_DOWN; break;
        case 0x3A: k = QK_LEFT; break;
        case 0x39: k = QK_RIGHT; break;
        case 0x04: case 0x3E: k = QK_SET; break;
        case 0x05: case 0x35: case 0x37: case 0x38: case 0x3B: case 0x3C: break;   /* uvolneni SET / joysticku, sikme smery */
        case 0x06: k = QK_MENU; pass = 1; qm_want = 0; break;
        case 0x0B: k = QK_PLAY; pass = 1; qm_want = 0; break;
        case 0x1D: k = QK_Q;    pass = 1; qm_want = 0; break;
        case 0x07: k = QK_INFO; pass = 1; qm_want = 0; break;
        default: return 1;
    }
    if (k) { qm_push(k); shoot_task_redraw(); }
    if (!pass) qm_nkey++;
    return pass;
}

/* ── stav (jen tick = CBR_SHOOT_TASK) ───────────────────────────────────────────────────────────────── */
static int qm_open = 0, qm_item = QI_MODE, qm_mpend = 0, qm_dirty = 0, qm_drawn = 0, qm_cov = 0;
static uint32_t qm_lost_t = 0, qm_chk_t = 0, qm_hchk_t = 0, qm_sig_last = 0;
static int qm_y0d = 0, qm_rhd = 0, qm_cw = 0, qm_xend = 0;           /* geometrie posledniho kresleni */
static int qm_spx[2] = { 0, 0 }, qm_spy = 0, qm_spc[2] = { -1, -1 };  /* kontrolni pixely (roh, zvyraznena hodnota) + ocekavana barva */
static int qm_nopen = 0, qm_nclose[QC_N], qm_nchg[QI_N], qm_nset = 0, qm_nset0 = 0, qm_napply = 0, qm_napply0 = 0, qm_napplyerr = 0;
static int qm_ndraw = 0, qm_nerase = 0, qm_ncov = 0;
static int qm_last_row = -1, qm_last_ret = -99, qm_last_ms = 0;
static void qm_log(const char *what);

#define QM_PADX 6
#define QM_GAP  4
#define QL_MAX  32
static char qm_lab[QL_MAX][28];
static int qm_ln = 0, qm_lsel = -1, qm_lact = -1;      /* pocet hodnot / vybrana (Mode: prochazena) / aktualni */

static const int qm_b_ui2cfg[5] = { 0, 4, 3, 2, 1 };    /* poradi 14/12/10/9/8 bit ↔ bitdepth_cfg (jako crop_rec cm_b_ui2cfg) */
static const char * const qm_bits_lab[5] = { "14 bit", "12 bit", "10 bit", "9 bit", "8 bit" };
static const char * const qm_diso_lab[4] = { "OFF", "Clean preview", "Always dual", "Stock" };

static int qm_covered(void)   /* cizi obrazovka drzi BMP ⇒ nekreslit, nemazat */
{
    if (&ml_fatal_state && ml_fatal_state) return 1;
    if (&lvfix_a1cover && lvfix_a1cover) return 1;
    if (!display_is_on()) return 1;
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (lf && (lf->ps->on || lf->ps->ui_lock || lf->fb_bounce())) return 1;
    return bmp_getpixel(620, 240) == COLOR_BLACK && bmp_getpixel(360, 440) == COLOR_BLACK;   /* cerny kryt pres celou obrazovku (intro, a1, „Applying“, r0) */
}
static int qm_y0(void)
{
    if (get_global_draw()) { const int t = get_ml_topbar_pos(); if (t >= 0 && t < 40) return t + 34; }
    return 4;
}
static int qm_mn(void) { return &crop_qm_count && &crop_qm_name && &crop_qm_get && &crop_qm_set && &crop_qm_mode ? crop_qm_count() : 0; }
static int qm_bits_ui(void)
{
    const int c = &crop_mood_bitget ? crop_mood_bitget() : -1;
    for (int u = 0; u < 5; u++) if (qm_b_ui2cfg[u] == c) return u;
    return -1;
}
static int qm_wb_k(void)   /* teplota, od ktere krokuje kelvin_toggle (shoot.c) */
{
    switch (lens_info.wb_mode) {
        case WB_SUNNY: return 5200;
        case WB_SHADE: return 7000;
        case WB_CLOUDY: return 6000;
        case WB_TUNGSTEN: return 3200;
        case WB_FLUORESCENT: return 4000;
        case WB_FLASH: return 6500;
    }
    return (int)lens_info.kelvin;
}
static int qm_wb_step(int k, int s)   /* = kelvin_toggle((void*)-1, s) bez zapisu */
{
    int step = KELVIN_STEP;
    if (k + s * step > 7000) step *= 5;
    k = (k / step) * step;
    return COERCE(k + s * step, KELVIN_MIN, KELVIN_MAX);
}
static int qm_iso_ok(int i)   /* = filtr iso_toggle v movie (DIGIC zisk ≠ 1024 ⇒ jen nativni) */
{
    if (i <= 0 || i >= (int)COUNT(codes_iso) || codes_iso[i] > MAX_ISO) return 0;
    return get_digic_iso_gain_movie() != 1024 ? is_native_iso(values_iso[i]) : is_round_iso(values_iso[i]);
}
static int qm_sh_ok(int c) { const int r = c & 7; return c >= SHUTTER_1_25 && c <= SHUTTER_MAX && (r == 0 || r == 3 || r == 5); }   /* Canon 1/3 EV v movie */
static void qm_lab_add(const char *s) { if (qm_ln < QL_MAX) { snprintf(qm_lab[qm_ln], sizeof(qm_lab[0]), "%s", s); qm_ln++; } }

/* hodnoty vybrane polozky ⇒ qm_lab (aktualni = qm_lact, Mode prochazeny = qm_lsel) */
static void qm_labels(void)
{
    char t[28];
    qm_ln = 0; qm_lsel = -1; qm_lact = -1;
    switch (qm_item) {
    case QI_MODE: {
        const int n = qm_mn();
        if (n <= 0) { qm_lab_add("no crop_rec"); return; }
        for (int i = 0; i < n && qm_ln < QL_MAX; i++) {
            const int m = crop_qm_mode(i), mm = m & 0xFF;
            snprintf(t, sizeof(t), "%s %s%s", crop_qm_name(i), mm == 1 ? "1x3" : mm == 2 ? "3x3" : "1x1", (m & 0x100) ? " test" : "");
            qm_lab_add(t);
        }
        qm_lact = crop_qm_get();
        qm_lsel = (qm_mpend >= 0 && qm_mpend < qm_ln) ? qm_mpend : 0;
        return; }
    case QI_WB: {
        const int k = qm_wb_k();
        int l[3], nl = 0, r[3], nr = 0, x = k;
        for (int j = 0; j < 3; j++) { const int y = qm_wb_step(x, -1); if (y == x) break; l[nl++] = x = y; }
        x = k;
        for (int j = 0; j < 3; j++) { const int y = qm_wb_step(x, 1); if (y == x) break; r[nr++] = x = y; }
        for (int j = nl - 1; j >= 0; j--) { snprintf(t, sizeof(t), "%dK", l[j]); qm_lab_add(t); }
        static const char * const wbn[10] = { "AWB", "Daylight", "Cloudy", "Tungsten", "Fluor.", "Flash", "Custom", "WB 7", "Shade", "" };
        const int wm = (int)lens_info.wb_mode;
        if (wm == WB_KELVIN) snprintf(t, sizeof(t), "%dK", (int)lens_info.kelvin);
        else if (wm >= 0 && wm < 9) snprintf(t, sizeof(t), "%s", wbn[wm]);
        else snprintf(t, sizeof(t), "WB %d", wm);
        qm_lact = qm_lsel = qm_ln; qm_lab_add(t);
        for (int j = 0; j < nr; j++) { snprintf(t, sizeof(t), "%dK", r[j]); qm_lab_add(t); }
        return; }
    case QI_SHUT: {
        const int raw = lens_info.raw_shutter;
        if (!raw) { qm_lact = qm_lsel = 0; qm_lab_add("Auto"); return; }
        int l[3], nl = 0, c = raw;
        while (nl < 3 && --c >= SHUTTER_1_25) if (qm_sh_ok(c)) l[nl++] = c;
        for (int j = nl - 1; j >= 0; j--) { snprintf(t, sizeof(t), "1/%d", values_shutter[l[j] - 15]); qm_lab_add(t); }
        const int s = get_current_shutter_reciprocal_x1000(), f = fps_get_current_x1000();
        const int deg = s > 0 ? (3600 * f / s + 5) / 10 : 0;
        if (raw >= 70 && raw - 15 < (int)COUNT(values_shutter)) snprintf(t, sizeof(t), "1/%d %d" SYM_DEGREE, values_shutter[raw - 15], deg);
        else snprintf(t, sizeof(t), "raw %d", raw);
        qm_lact = qm_lsel = qm_ln; qm_lab_add(t);
        for (int j = 0, d = raw; j < 3 && ++d <= SHUTTER_MAX; ) if (qm_sh_ok(d)) { snprintf(t, sizeof(t), "1/%d", values_shutter[d - 15]); qm_lab_add(t); j++; }
        return; }
    case QI_ISO: {
        const int raw = lens_info.raw_iso;
        int ci = 0;
        for (int i = 1; i < (int)COUNT(codes_iso); i++) if (codes_iso[i] <= raw) ci = i;   /* posledni kod <= raw (Auto ⇒ 0) */
        int l[3], nl = 0;
        for (int i = ci - 1; i > 0 && nl < 3; i--) if (qm_iso_ok(i)) l[nl++] = i;
        if (raw) for (int j = nl - 1; j >= 0; j--) { snprintf(t, sizeof(t), "%d", values_iso[l[j]]); qm_lab_add(t); }
        if (raw) snprintf(t, sizeof(t), "ISO %d", raw2iso(raw)); else snprintf(t, sizeof(t), "ISO Auto");
        qm_lact = qm_lsel = qm_ln; qm_lab_add(t);
        for (int i = ci + 1, j = 0; i < (int)COUNT(codes_iso) && j < 3; i++) if (qm_iso_ok(i)) { snprintf(t, sizeof(t), "%d", values_iso[i]); qm_lab_add(t); j++; }
        return; }
    case QI_DISO: {
        const int k = &crop_qm_diso ? crop_qm_diso(-1) : -1;
        if (k < 0) { qm_lab_add("no dual_iso.mo"); return; }
        for (int j = 0; j < 4; j++) qm_lab_add(qm_diso_lab[j]);
        qm_lact = qm_lsel = k;
        return; }
    case QI_BITS: {
        const int u = qm_bits_ui();
        if (u < 0 || !&crop_mood_bitset) { qm_lab_add("n/a"); return; }
        for (int j = 0; j < 5; j++) qm_lab_add(qm_bits_lab[j]);
        qm_lact = qm_lsel = u;
        return; }
    }
}

/* horni radek hodnot od x0; navrat konec kresleni (x) */
static int qm_row(int x0, int y0, int rh)
{
    const int fn = FONT(FONT_MED, COLOR_WHITE, COLOR_TRANSPARENT_BLACK);
    int w[QL_MAX];
    for (int i = 0; i < qm_ln; i++) w[i] = bmp_string_width(fn, qm_lab[i]) + 2 * QM_PADX;
    int s = qm_lsel >= 0 ? qm_lsel : qm_lact >= 0 ? qm_lact : 0;
    if (s >= qm_ln) s = qm_ln - 1;
    const int avail = 718 - x0;
    int f = s > 2 ? s - 2 : 0;
    for (;;) {   /* vybrana hodnota musi byt videt: zleva ubirat, dokud se f..s nevejde */
        int sum = 0;
        for (int i = f; i <= s && i < qm_ln; i++) sum += w[i] + QM_GAP;
        if (sum <= avail || f >= s) break;
        f++;
    }
    int x = x0;
    qm_spc[1] = -1;
    for (int i = f; i < qm_ln && x + w[i] <= 718; i++) {
        const int act = i == qm_lact, pend = i == qm_lsel && !act;
        const int bg = act ? COLOR_WHITE : pend ? COLOR_YELLOW : COLOR_TRANSPARENT_BLACK, fg = (act || pend) ? COLOR_BLACK : COLOR_WHITE;
        bmp_fill(bg, x, y0, w[i], rh);
        bmp_printf(FONT(FONT_MED, fg, bg), x + QM_PADX, y0 + 2, "%s", qm_lab[i]);
        if (i == s && (act || pend)) { qm_spx[1] = x + 1; qm_spc[1] = bg; }
        x += w[i];
        if (i + 1 < qm_ln && x + QM_GAP <= 718) { bmp_fill(COLOR_TRANSPARENT_BLACK, x, y0, QM_GAP, rh); x += QM_GAP; }
    }
    return x;
}
static void qm_erase(void)   /* smazat nase obdelniky (jen kdyz BMP nedrzi cizi kryt / menu) */
{
    if (!qm_drawn) return;
    qm_drawn = 0;
    if (qm_covered() || gui_menu_shown()) return;
    BMP_LOCK(
        bmp_fill(COLOR_EMPTY, 0, qm_y0d, qm_xend, qm_rhd);
        bmp_fill(COLOR_EMPTY, 0, qm_y0d + qm_rhd, qm_cw, qm_rhd * (QI_N - 1));
    )
}
static void qm_draw(void)
{
    const int fn = FONT(FONT_MED, COLOR_WHITE, COLOR_TRANSPARENT_BLACK), fs = FONT(FONT_MED, COLOR_BLACK, COLOR_YELLOW);
    const int rh = fontspec_height(fn) + 4, y0 = qm_y0();
    if (!qm_cw) { for (int i = 0; i < QI_N; i++) { const int w = bmp_string_width(fn, qi_name[i]) + 2 * QM_PADX; if (w > qm_cw) qm_cw = w; } }
    if (qm_drawn && (y0 != qm_y0d || rh != qm_rhd)) qm_erase();   /* GD zapnut / vypnut ⇒ jinde */
    qm_labels();
    BMP_LOCK(
        bmp_fill(COLOR_YELLOW, 0, y0, qm_cw, rh);
        bmp_printf(fs, QM_PADX, y0 + 2, "%s", qi_name[qm_item]);
        bmp_fill(COLOR_TRANSPARENT_BLACK, 0, y0 + rh, qm_cw, rh * (QI_N - 1));
        for (int j = 1; j < QI_N; j++) bmp_printf(fn, QM_PADX, y0 + rh * j + 2, "%s", qi_name[(qm_item + j) % QI_N]);
        bmp_fill(COLOR_TRANSPARENT_BLACK, qm_cw, y0, QM_GAP, rh);
        const int xe = qm_row(qm_cw + QM_GAP, y0, rh);
        if (qm_drawn && xe < qm_xend) bmp_fill(COLOR_EMPTY, xe, y0, qm_xend - xe, rh);   /* kratsi radek nez minule */
        qm_xend = xe;
    )
    qm_y0d = y0; qm_rhd = rh; qm_drawn = 1; qm_dirty = 0; qm_ndraw++;
    qm_spx[0] = 1; qm_spc[0] = COLOR_YELLOW; qm_spy = y0 + 1;
}
static int qm_erased(void)   /* kontrolni pixely (zlute / bile pole — cropmarks prepisuji jen 0 / 0x14 / 0x03) */
{
    for (int k = 0; k < 2; k++) if (qm_spc[k] >= 0 && bmp_getpixel(qm_spx[k], qm_spy) != qm_spc[k]) return 1;
    return 0;
}
static uint32_t qm_sig(void)   /* zmena ⇒ prekreslit (kolecko Canonu, jina uloha, GD) */
{
    uint32_t h = (uint32_t)qm_y0();
    h = h * 31u + (uint32_t)lens_info.raw_iso; h = h * 31u + (uint32_t)lens_info.raw_shutter;
    h = h * 31u + (uint32_t)lens_info.kelvin; h = h * 31u + (uint32_t)lens_info.wb_mode;
    h = h * 31u + (uint32_t)(&crop_qm_get ? crop_qm_get() : -1);
    h = h * 31u + (uint32_t)(&crop_qm_diso ? crop_qm_diso(-1) : -1);
    h = h * 31u + (uint32_t)qm_bits_ui();
    if (qm_item == QI_SHUT) h = h * 31u + (uint32_t)get_current_shutter_reciprocal_x1000();
    return h;
}
static void qm_close(int why, int redraw_after)
{
    if (!qm_open) return;
    qm_open = 0; qm_want = 0; qm_lost_t = 0;
    if ((unsigned)why < QC_N) qm_nclose[why]++;
    if (why == QC_MODE && qm_last_ret > 0) qm_drawn = 0;   /* restart LV: „Applying“ (cm_ov_stop) uz BMP vycistil */
    else {
        const int was = qm_drawn;
        qm_erase();
        if (was && redraw_after && !RECORDING && !gui_menu_shown()) redraw();   /* cropmarks / lvinfo pod sloupcem zpet (jako KEY4 toast) */
    }
    qm_log(why == QC_RATE ? "zavreno rate" : why == QC_MENU ? "zavreno menu" : why == QC_PLAY ? "zavreno play" : why == QC_Q ? "zavreno q" : why == QC_INFO ? "zavreno info"
           : why == QC_REC ? "zavreno rec" : why == QC_LOST ? "zavreno lost" : why == QC_MODE ? "zavreno mode" : "zavreno cfg");
}
static void qm_try_open(void)
{
    if (!lv || RECORDING || gui_menu_shown() || !is_movie_mode() || !liveview_display_idle()) { qm_want = 0; qm_nrej++; return; }
    qm_open = 1; qm_nopen++; qm_dirty = 1; qm_drawn = 0; qm_lost_t = 0; qm_chk_t = 0; qm_cov = 0;
    const int a = &crop_qm_get ? crop_qm_get() : -1;
    if (a >= 0) qm_mpend = a; else if (qm_mpend < 0 || qm_mpend >= qm_mn()) qm_mpend = 0;
    qm_sig_last = qm_sig();
}
static void qm_value(int d)   /* ◀▶: Mode jen vybira, ostatni aplikuje hned (props jen tady v uloze, pravidlo 4) */
{
    switch (qm_item) {
        case QI_MODE: { const int n = qm_mn(); if (n > 0) qm_mpend = (qm_mpend + d + n) % n; break; }
        case QI_WB:   kelvin_toggle((void*)-1, d); break;
        case QI_SHUT: shutter_toggle((void*)-1, d); break;
        case QI_ISO:  iso_toggle((void*)-1, d); break;
        case QI_DISO: { const int k = &crop_qm_diso ? crop_qm_diso(-1) : -1; if (k >= 0) crop_qm_diso((k + d + 4) % 4); break; }
        case QI_BITS: { const int u = qm_bits_ui(); if (u >= 0 && &crop_mood_bitset) crop_mood_bitset(qm_b_ui2cfg[(u + d + 5) % 5]); break; }
    }
    qm_nchg[qm_item]++; qm_dirty = 1;
}
static void qm_apply(void)   /* SET na Mode: crop_rec prepne preset (prekryv „Applying“, restart LV, ≤ ~3 s), pak zavrit */
{
    if (qm_item != QI_MODE || qm_mn() <= 0) return;
    if (qm_mpend == crop_qm_get()) { qm_nset0++; return; }
    qm_nset++;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    const int r = crop_qm_set(qm_mpend);
    qm_last_row = qm_mpend; qm_last_ret = r; qm_last_ms = (int)((uint32_t)get_ms_clock() - t0);
    if (r > 0) qm_napply++; else if (r == 0) qm_napply0++; else qm_napplyerr++;
    if (r > 0) { qm_hchk_t = (uint32_t)get_ms_clock() | 1u; qm_close(QC_MODE, 0); }   /* BMP vycistil „Applying“ (cm_ov_stop + redraw) */
    else if (r == 0) qm_close(QC_MODE, 1);                                             /* bez restartu (jen volby mlv_lite): smazat + prekreslit */
    else { qm_dirty = 1; qm_log("mode nelze"); }
}
static void qm_do(int k)
{
    switch (k) {
        case QK_RATE:  if (!qm_open) qm_try_open(); else qm_close(QC_RATE, 1); break;
        case QK_MENU:  qm_close(QC_MENU, 0); break;
        case QK_PLAY:  qm_close(QC_PLAY, 0); break;
        case QK_Q:     qm_close(QC_Q, 0); break;
        case QK_INFO:  qm_close(QC_INFO, 0); break;
        case QK_UP:    if (qm_open) { qm_item = (qm_item + QI_N - 1) % QI_N; qm_dirty = 1; } break;
        case QK_DOWN:  if (qm_open) { qm_item = (qm_item + 1) % QI_N; qm_dirty = 1; } break;
        case QK_LEFT:  if (qm_open) qm_value(-1); break;
        case QK_RIGHT: if (qm_open) qm_value(1); break;
        case QK_SET:   if (qm_open) qm_apply(); break;
    }
}
/* rb_tick (CBR_SHOOT_TASK; po vypinaci se nevola). on = volba Quick menu. */
void ui_qm_tick(uint32_t now, int on)
{
    while (qm_qr != qm_qw) { const int k = qm_q[qm_qr & 15u]; qm_qr = qm_qr + 1; qm_do(k); }
    if (qm_hchk_t && now - qm_hchk_t >= 3000u) { qm_hchk_t = 0; qm_log("zdravi 3 s po aplikaci"); }
    if (!qm_open) return;
    if (!on) { qm_close(QC_CFG, 1); return; }
    if (RECORDING) { qm_close(QC_REC, 0); return; }
    if (!lv || gui_menu_shown() || !is_movie_mode()) { qm_close(QC_LOST, 0); return; }
    if (!liveview_display_idle()) { if (!qm_lost_t) qm_lost_t = now | 1u; else if (now - qm_lost_t >= 400u) { qm_close(QC_LOST, 0); return; } }
    else qm_lost_t = 0;
    if (qm_covered()) { if (!qm_cov) { qm_cov = 1; qm_ncov++; } qm_drawn = 0; return; }   /* kryt BMP smaze sam; po nem znovu cele */
    if (qm_cov) { qm_cov = 0; qm_dirty = 1; }
    if (!qm_drawn) qm_dirty = 1;
    if (!qm_dirty && now - qm_chk_t >= 200u) {
        qm_chk_t = now;
        const uint32_t s = qm_sig();
        if (s != qm_sig_last) qm_dirty = 1;
        else if (qm_erased()) { qm_nerase++; qm_dirty = 1; }
    }
    if (qm_dirty) { qm_sig_last = qm_sig(); qm_draw(); }
}
int ui_qm_items(void) { return QI_N; }
int ui_qm_presets(void) { return qm_mn() > 0 ? qm_mn() : -1; }

static void qm_log(const char *what)
{
    static char b[720];
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!lf || !lf->fio_ok() || !(&lvfix_dbgkit && lvfix_dbgkit)) return;   /* pravidlo 2: jen pres branu lvfix (ne za REC, ne po vypinaci), jen s debug kitem */
    const int fon = lf->fire_on(), hl = lf->healthy();
    int n = snprintf(b, sizeof(b), "qm1 %s | %s | polozek %d presetu %d test %d | otevreni %d odmitnuto %d spolknuto %d fronta plna %d"
                     " | zavreni rate/menu/play/q/info/rec/lost/mode/cfg %d/%d/%d/%d/%d/%d/%d/%d/%d | zmeny Mode/WB/Shut/ISO/DISO/Bits %d/%d/%d/%d/%d/%d"
                     " | SET %d stejny %d aplikace %d bez restartu %d nelze %d posl radek %d ret %d %d ms crop %d/%d ms | kresleni %d smazano %d kryt %d"
                     " | stav polozka %d mode %d vyber %d iso %d shut %d kelvin %d wb %d diso %d bits %d fire %d zdravy %d zoom %d | t %d ms\n",
                     UI_BUILD, what, QI_N, qm_mn(), &crop_qm_info ? crop_qm_info(2) : -1, qm_nopen, (int)qm_nrej, (int)qm_nkey, (int)qm_nqdrop,
                     qm_nclose[QC_RATE], qm_nclose[QC_MENU], qm_nclose[QC_PLAY], qm_nclose[QC_Q], qm_nclose[QC_INFO], qm_nclose[QC_REC], qm_nclose[QC_LOST], qm_nclose[QC_MODE], qm_nclose[QC_CFG],
                     qm_nchg[QI_MODE], qm_nchg[QI_WB], qm_nchg[QI_SHUT], qm_nchg[QI_ISO], qm_nchg[QI_DISO], qm_nchg[QI_BITS],
                     qm_nset, qm_nset0, qm_napply, qm_napply0, qm_napplyerr, qm_last_row, qm_last_ret, qm_last_ms,
                     &crop_qm_info ? crop_qm_info(0) : -1, &crop_qm_info ? crop_qm_info(1) : -1, qm_ndraw, qm_nerase, qm_ncov,
                     qm_item, &crop_qm_get ? crop_qm_get() : -2, qm_mpend, (int)lens_info.raw_iso, (int)lens_info.raw_shutter, (int)lens_info.kelvin, (int)lens_info.wb_mode,
                     &crop_qm_diso ? crop_qm_diso(-1) : -2, qm_bits_ui(), fon, hl, (int)lv_dispsize, (int)get_ms_clock());
    if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/UI.TXT");
    if (f) { FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
}
