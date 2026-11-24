/*
 * qmenu.c — QM1/QM2: RYCHLE MENU NA TLACITKU RATE v movie LV (modul ui, 02.11.2026).
 *
 * User 01.11.: „Crop mood preset bych nechal do menu RATE. Rate menu bude vertikalni: mody, WB, cas, ISO, dual ISO, pripadne dalsi.“
 * User 02.11. (rozlozeni „L“): „Svisle vlevo bude menu polozek, a nastaveni pak bude nahore, vzdy vybrana polozka bude jakoby vlevo v rohu,
 * aby bylo videt na obraz, menu bude sloupec a menu polozek radek.“
 * User 02.11. po FX478 (QM2): „chybi clona, ISO 2000, mod po vypnuti zpet (4.1K ⇒ 5.7K), resolution a aspect ratio zvlast, ikonky vlevo, lepe vizualne.“
 * Memory project_RATE_menu_QM1_plan_2026_11_01, research_2026_10_27_noc/R1_RATE_MENU.md, research_2026_11_02_qm1/QM1_IMPLEMENTACE.md (sekce QM2).
 *
 * Kresleni (BMP, pozadi COLOR_TRANSPARENT_BLACK, stred obrazu volny; barvy jako ML menu):
 *   - levy horni roh = VZDY vybrana polozka: ikonka + jmeno bile na modrem pruhu (MENU_BAR_COLOR ML menu = COLOR_BLUE);
 *   - pod rohem uzky sloupec ostatnich polozek (ikonka + jmeno, tenke sede oddelovace; rotace: ▼ posune dalsi do rohu); polozka s nepotvrzenou zmenou zlute;
 *   - horni pruh vpravo od rohu (1 radek FONT_MED) = hodnoty vybrane polozky: ostatni svetle sede, aktualni bile v bilem ramecku, nepotvrzena (Mode /
 *     Resolution / Aspect) zlute ve zlutem ramecku; vpravo „SET to apply“, dokud je neco nepotvrzene; radek se posouva, aby vybrana hodnota byla videt.
 *   - y0 = 4 (nad obrazem 3.3K 16:9 y 40+, v cernem pruhu 2.46 y 0–98); s Global Draw a ML horni listou nahore (y < 40) tesne pod ni.
 *   - ikonky 14×14 = ASCII art qm_ico (bmp_fill po behu; zadny soubor na karte); nahled research_2026_11_02_qm1/qm_preview.py cte tuto tabulku.
 * Ovladani (hak CBR_KEYPRESS_RAW v ui.c, typ 0): RATE 0x21 otevre/zavre; joystick ▲ 0x36 / ▼ 0x3D polozka, ◀ 0x3A / ▶ 0x39 hodnota; SET 4 / stred 0x3E
 *   = aplikace nepotvrzeneho Mode/Resolution/Aspect (jeden restart LV); MENU 6 / PLAY 0xB / Q 0x1D / INFO 7 zavre a propusti; sikme smery, uvolneni (0x35, 5)
 *   spolknout; ostatni propustit. RATE v movie LV (Quick menu) se spolkne vzdy (jinak jadro tweaks.c prepne arrow shortcuts); za REC se neotevre.
 *   Zavreni bez SET = nepotvrzena volba zahozena (config beze zmeny).
 * Polozky: Mode (1x1 / 1x3 / 3x3), Resolution, Aspect (jen kombinace z crop_qm_* = overene presety Crop mood), Aperture (aperture_toggle; bez elektronickeho
 *   objektivu „--“), Shutter (shutter_toggle, Canon 1/3 EV), ISO (Canon 1/3 EV: 100 125 160 … 2000 … 12800 pres lens_set_rawiso = PROP_ISO, tataz vlastnost
 *   jako Canon menu), WB (kelvin_toggle), Dual ISO (crop_qm_diso), Bit depth (crop_mood_bitset).
 * Ulozeni (QM2, pricina [K] u ui_qm_cfg_tick): zmena configu (Mode/Res/Aspect, Dual ISO, Bit depth) ⇒ config_save() 1,5 s po zavreni QM1 — tataz funkce, kterou
 *   vola menu_task po zavreni ML menu se zmenou; za stejnych podminek (config_autosave, ne REC, ne vypinani) + brana lvfix fio_ok + ne po vypinaci.
 * Pravidla: v haku jen fronta + shoot_task_redraw (pravidlo 4); props, Mode (crop_qm_set, restart LV), config_save a kresleni jen z ui rb_tick = CBR_SHOOT_TASK
 *   (zadna nova uloha); po vypinaci nic (rb_tick konci driv); nekreslit pod kryty lvfix (a1 kryt, cerne kryty pres celou obrazovku — kontrolni body uvodni
 *   obrazovky (620,240) + (360,440)), fatalni hlaskou, prehravacem, ML menu, zhasnutym displejem; zadny patch.
 * Log (UI.TXT, jen s debug kitem, pres fio_ok): radek „qm1“ pri zavreni / aplikaci / ulozeni configu / kontrole zdravi 3 a 8 s po aplikaci.
 * UI anglicky, logy a komentare cesky. ⚠️ ML snprintf: jen %d %x %s (zadne %u, %c, %%, %-Ns); 1 snprintf = 1 radek.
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
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;
extern volatile int __attribute__((weak)) ml_fatal_state;
extern int crop_qm_count(void) __attribute__((weak));
extern const char * crop_qm_name(int i) __attribute__((weak));
extern int crop_qm_mode(int i) __attribute__((weak));
extern int crop_qm_get(void) __attribute__((weak));
extern int crop_qm_set(int i) __attribute__((weak));
extern int crop_qm_modrow(int m) __attribute__((weak));
extern int crop_qm_fps(int i, int k) __attribute__((weak));        /* QM6 */
extern int crop_qm_fpscur(int i) __attribute__((weak));
extern int crop_qm_set2(int i, int k) __attribute__((weak));
extern int crop_qm_dims(int i, int k, int *w, int *h, int *sq) __attribute__((weak));
extern int crop_qm_diso(int k) __attribute__((weak));
extern int crop_qm_info(int cfg) __attribute__((weak));
extern int crop_mood_bitget(void) __attribute__((weak));
extern void crop_mood_bitset(int cfg) __attribute__((weak));
extern int liveview_display_idle(void);
extern int get_global_draw(void);
extern int get_ml_topbar_pos(void);
extern int get_ml_bottombar_pos(void);
extern int display_is_on(void);
extern void redraw(void);
extern void shoot_task_redraw(void);
extern uint8_t bmp_getpixel(int x, int y);
extern void aperture_toggle(void *priv, int sign);
extern int config_autosave;
extern void config_save(void);
extern int kib_global_draw_lv(int on);
extern int kib_lv_toggle(int id);
extern int hist_draw;                              /* QM5: histogram.c CONFIG_INT „hist.draw“ (export) */
extern int get_global_draw_setting(void);
extern int menu_get_value_from_script(const char* name, const char* entry_name);

enum { QI_MODE, QI_RES, QI_AR, QI_FR, QI_AV, QI_TV, QI_ISO, QI_WB, QI_DISO, QI_BITS, QI_GD, QI_ZEB, QI_PEAK, QI_FC, QI_HIST, QI_CROP, QI_N };   /* QM4: + LV overlaye; QM5: + Histogram, Cropmarks */
static const char * const qi_name[QI_N] = { "Mode", "Resolution", "Aspect", "Frame rate", "Aperture", "Shutter", "ISO", "WB", "Dual ISO", "Bit depth", "Global Draw", "Zebras", "Focus peak", "False color", "Histogram", "Cropmarks" };
#define QIC 28   /* QM7 (user 24.11.: polozky vysoke jako listy ML): ikony 28×28 v bunce 32 px, cary 2 px, generuje research_2026_11_02_qm1/qm_icons.py 28 — zadny soubor na karte */
static const uint32_t qm_ico[QI_N][QIC] = {   /* QM6: generovano qm_icons.py 28 (28x28, cary 2 px; bit 31 = levy pixel) */
    { 0x00000000, 0x00000000, 0x00000000, 0x00C63000, 0x00C63000, 0x00C63000, 0x00C63000, 0x03FFFC00, 0x07FFFE00, 0x06000600,
      0x06000600, 0x067FE600, 0x067FE600, 0x06606600, 0x06606600, 0x067FE600, 0x067FE600, 0x06000600, 0x06000600, 0x06000600,
      0x07FFFE00, 0x03FFFC00, 0x00C63000, 0x00C63000, 0x00C63000, 0x00000000, 0x00000000, 0x00000000 },   /* Mode */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x1FFFFF80, 0x3FFFFFC0, 0x300000C0, 0x300000C0, 0x3003F8C0,
      0x3001F8C0, 0x3000F8C0, 0x3101F8C0, 0x3187B8C0, 0x31CE18C0, 0x31FC08C0, 0x31F000C0, 0x31F800C0, 0x33FC00C0, 0x310000C0,
      0x300000C0, 0x3FFFFFC0, 0x1FFFFF80, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000 },   /* Resolution */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x1FFFFF80, 0x3FFFFFC0, 0x300000C0, 0x37FFFEC0, 0x37FFFEC0, 0x300000C0,
      0x300000C0, 0x300000C0, 0x300000C0, 0x300000C0, 0x300000C0, 0x300000C0, 0x300000C0, 0x300000C0, 0x37FFFEC0, 0x37FFFEC0,
      0x37FFFEC0, 0x300000C0, 0x3FFFFFC0, 0x1FFFFF80, 0x00000000, 0x00000000, 0x00000000, 0x00000000 },   /* Aspect */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x1FFFFF80, 0x3FFFFFC0, 0x300000C0, 0x310200C0, 0x318300C0,
      0x31C380C0, 0x31E3C0C0, 0x31F3F0C0, 0x31FBF8C0, 0x31FFFCC0, 0x31FBF8C0, 0x31F3E0C0, 0x31C3C0C0, 0x318300C0, 0x310200C0,
      0x300000C0, 0x3FFFFFC0, 0x1FFFFF80, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000 },   /* Frame rate */
    { 0x00000000, 0x001F8000, 0x00FFF000, 0x01EC7800, 0x07180E00, 0x0E180700, 0x1C300300, 0x38300180, 0x386FFFC0, 0x3C7E00C0,
      0x3EF9E0C0, 0x66F0F060, 0x63E07060, 0x63C07860, 0x61E03C60, 0x60E07C60, 0x60F0FE60, 0x3079F7C0, 0x3007B3C0, 0x3FFF61C0,
      0x180061C0, 0x0C00C380, 0x0E00C700, 0x07018E00, 0x01E1F800, 0x00FFF000, 0x001F8000, 0x00000000 },   /* Aperture */
    { 0x00000000, 0x001F8000, 0x00FFF000, 0x01E07800, 0x07000E00, 0x0E038700, 0x0C03E300, 0x1803F180, 0x3003F8C0, 0x3003FCC0,
      0x3003FCC0, 0x6003FE60, 0x6003FE60, 0x6003FE60, 0x6003FE60, 0x6003FE60, 0x6003FE60, 0x3003FCC0, 0x3003FCC0, 0x3003F8C0,
      0x1803F180, 0x0C03E300, 0x0E038700, 0x07000E00, 0x01E07800, 0x00FFF000, 0x001F8000, 0x00000000 },   /* Shutter */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x7E7F0F80, 0x7E7F1FC0, 0x18603060,
      0x18603060, 0x18603060, 0x18603060, 0x18603060, 0x187FB060, 0x187FB060, 0x1801B060, 0x1801B060, 0x18FFB060, 0x18FF9FC0,
      0x7E000F80, 0x7E000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000 },   /* ISO */
    { 0x00000000, 0x00060000, 0x00060000, 0x00060000, 0x04060000, 0x0E060400, 0x07000E00, 0x03801C00, 0x010F3800, 0x003FD000,
      0x0070E000, 0x00606000, 0x00C03000, 0x7CC03000, 0x7CC033E0, 0x00C033E0, 0x00606000, 0x0070E000, 0x00BFC000, 0x01CF0800,
      0x03801C00, 0x07000E00, 0x02030700, 0x00030200, 0x00030000, 0x00030000, 0x00030000, 0x00000000 },   /* WB */
    { 0x00000000, 0x00000000, 0x0FFFFF00, 0x1FFFFF80, 0x300000C0, 0x300000C0, 0x33FFFCC0, 0x33FFFCC0, 0x300000C0, 0x300000C0,
      0x300000C0, 0x33FFFCC0, 0x33FFFCC0, 0x33FFFCC0, 0x300000C0, 0x300000C0, 0x300000C0, 0x33FFFCC0, 0x33FFFCC0, 0x33FFFCC0,
      0x300000C0, 0x300000C0, 0x300000C0, 0x300000C0, 0x1FFFFF80, 0x0FFFFF00, 0x00000000, 0x00000000 },   /* Dual ISO */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000E00, 0x00000E00, 0x00000E00, 0x00000E00, 0x0003CE00, 0x0003CE00,
      0x0003CE00, 0x0003CE00, 0x0003CE00, 0x00F3CE00, 0x00F3CE00, 0x00F3CE00, 0x00F3CE00, 0x00F3CE00, 0x1EF3CE00, 0x1EF3CE00,
      0x1EF3CE00, 0x1EF3CE00, 0x1EF3CE00, 0x1EF3CE00, 0x00000000, 0x7FFFFFE0, 0x7FFFFFE0, 0x00000000 },   /* Bit depth */
    { 0x00000000, 0x00000000, 0x00000000, 0x00020000, 0x000F8000, 0x0038E000, 0x00E03800, 0x03800E00, 0x0E000380, 0x3C0001E0,
      0x0E000380, 0x07800F00, 0x01E03C00, 0x0078F000, 0x101DC040, 0x3C0F81E0, 0x0E020380, 0x07800F00, 0x01E03C00, 0x2078F020,
      0x381DC0E0, 0x0E0F8380, 0x03820E00, 0x00E03800, 0x0038E000, 0x000F8000, 0x00020000, 0x00000000 },   /* Global Draw */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x1FFFFF80, 0x3FFFFFC0, 0x300000C0, 0x34E39CC0, 0x31C738C0, 0x338E70C0,
      0x371CE2C0, 0x3639C6C0, 0x34738EC0, 0x30E71CC0, 0x33CE78C0, 0x371CE2C0, 0x3639C6C0, 0x34738EC0, 0x30E71CC0, 0x31CE38C0,
      0x339C70C0, 0x3738E2C0, 0x3FFFFFC0, 0x1FFFFF80, 0x00000000, 0x00000000, 0x00000000, 0x00000000 },   /* Zebras */
    { 0x00000000, 0x00001FC0, 0x3F801FE0, 0x3F800060, 0x30000060, 0x30000060, 0x30000060, 0x30000060, 0x30000060, 0x000F0000,
      0x001F8000, 0x0030C000, 0x00606000, 0x00666000, 0x00666000, 0x00606000, 0x0030C000, 0x001F8000, 0x000F0000, 0x600000C0,
      0x600000C0, 0x600000C0, 0x600000C0, 0x600000C0, 0x60001FC0, 0x7F801FC0, 0x3F800000, 0x00000000 },   /* Focus peak */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x3FFFFFC0, 0x7FFFFFE0, 0x6F54A060,
      0x6F28A060, 0x6F54A060, 0x6F28A060, 0x6F54A060, 0x6F28A060, 0x6F54A060, 0x6F28A060, 0x6F54A060, 0x6F28A060, 0x60000060,
      0x7FFFFFE0, 0x3FFFFFC0, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000 },   /* False color */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00040000, 0x00060000, 0x000E0000, 0x000F0000,
      0x000F8000, 0x000F8000, 0x011FC000, 0x019FC000, 0x019FC000, 0x03FFE000, 0x03FFE000, 0x03FFF000, 0x03FFF000, 0x07FFF800,
      0x07FFFC00, 0x0FFFFE00, 0x1FFFFF80, 0x3FFFFFE0, 0x00000000, 0x7FFFFFE0, 0x7FFFFFE0, 0x00000000 },   /* Histogram */
    { 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x1FFFFF80, 0x3FFFFFC0, 0x302040C0, 0x302040C0, 0x302040C0, 0x302040C0,
      0x3FFFFFC0, 0x302040C0, 0x302040C0, 0x302040C0, 0x302040C0, 0x302040C0, 0x302040C0, 0x3FFFFFC0, 0x302040C0, 0x302040C0,
      0x302040C0, 0x302040C0, 0x3FFFFFC0, 0x1FFFFF80, 0x00000000, 0x00000000, 0x00000000, 0x00000000 },   /* Cropmarks */
};
enum { QK_RATE = 1, QK_UP, QK_DOWN, QK_LEFT, QK_RIGHT, QK_SET, QK_MENU, QK_PLAY, QK_Q, QK_INFO };
enum { QC_RATE, QC_MENU, QC_PLAY, QC_Q, QC_INFO, QC_REC, QC_LOST, QC_MODE, QC_CFG, QC_N };   /* duvod zavreni (log) */

/* ── hak (GUI uloha): jen fronta ─────────────────────────────────────────────────────────────────────── */
static volatile int qm_want = 0;                       /* klavesy patri QM1 (hak: RATE otevre / zavre, MENU/PLAY/Q/INFO nuluje; tick pri vynucenem zavreni) */
static volatile uint8_t qm_q[16];
static volatile uint32_t qm_qw = 0, qm_qr = 0;         /* 1 zapisovatel (hak) / 1 ctenar (tick) */
static volatile uint32_t qm_nkey = 0, qm_nrej = 0, qm_nqdrop = 0;   /* spolknuto pri otevrenem / RATE spolknuto bez otevreni (REC, dialog) / fronta plna */
static volatile uint32_t qm_close_t = 0;               /* QM3: cas zavreni (hak i tick) ⇒ ui_qm_busy jeste 500 ms (KEY5 akce / detektor ×2 nic) */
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
        case 0x21: k = QK_RATE; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        case 0x36: k = QK_UP; break;
        case 0x3D: k = QK_DOWN; break;
        case 0x3A: k = QK_LEFT; break;
        case 0x39: k = QK_RIGHT; break;
        case 0x04: case 0x3E: k = QK_SET; break;
        case 0x05: case 0x35: case 0x37: case 0x38: case 0x3B: case 0x3C: break;   /* uvolneni SET / joysticku, sikme smery */
        case 0x06: k = QK_MENU; pass = 1; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        case 0x0B: k = QK_PLAY; pass = 1; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        case 0x1D: k = QK_Q;    pass = 1; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        case 0x07: k = QK_INFO; pass = 1; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        default: return 1;
    }
    if (k) { qm_push(k); shoot_task_redraw(); }
    if (!pass) qm_nkey++;
    return pass;
}

/* ── stav (jen tick = CBR_SHOOT_TASK) ───────────────────────────────────────────────────────────────── */
static int qm_open = 0, qm_item = QI_MODE, qm_dirty = 0, qm_drawn = 0, qm_cov = 0;
/* QM3 (FX479 [M]: kolecko pri otevrenem QM zapinalo/vypinalo Global Draw): kolecka v movie LV posila MPU jen jako anonymni 0x52 (zadny kod 0–3 v keyringu) ⇒
 * detektor KEY5 „M-Fn / LIGHT x2“ (dve osamocene 0x52 do 500 ms) bral otaceni kolecka jako dvojklik ⇒ akce usera (x2 = Global Draw). ui.c: dokud QM bezi a 500 ms
 * po zavreni, 0x52 se do detektoru nezapisuje a KEY5 akce (Q, Creative, x2) se nespousti (klavesa jde dal Canonu). Volano z haku (jen cteni) i z ticku. */
int ui_qm_busy(uint32_t now) { return qm_want || qm_open || (qm_close_t && now - qm_close_t < 500u); }
static uint32_t qm_lost_t = 0, qm_chk_t = 0, qm_hchk_t = 0, qm_hchk2_t = 0, qm_sig_last = 0;
static int qm_y0d = 0, qm_rhd = 0, qm_cw = 0, qm_xend = 0, qm_ybd = 0, qm_hbd = 0, qm_oxd = 0, qm_wd = 720;   /* + HQ1 vodorovny pocatek / sirka */   /* geometrie posledniho kresleni (horni pruh + sloupec, spodni pruh) */
static int qm_spx[3] = { 0, 0, 0 }, qm_spy[3] = { 0, 0, 0 }, qm_spc[3] = { -1, -1, -1 };   /* kontrolni pixely (roh, ramecek hodnoty, spodni pruh) + ocekavana barva */
static int qm_nopen = 0, qm_nclose[QC_N], qm_nchg[QI_N], qm_nset = 0, qm_nset0 = 0, qm_napply = 0, qm_napply0 = 0, qm_napplyerr = 0;
static int qm_ndraw = 0, qm_nerase = 0, qm_ncov = 0;
static int qm_last_row = -1, qm_last_ret = -99, qm_last_ms = 0;
static int qm_cfg_dirty = 0, qm_nsave = 0, qm_save_ms = 0, qm_nsave_skip = 0;   /* QM2: config k ulozeni / ulozeni / doba / odlozeno (REC, menu, fio) */
static uint32_t qm_cfg_t = 0;
static void qm_log(const char *what);

#define QM_PADX 6
#define QM_GAP  4
#define QM_CELL 32               /* QM7 (user 24.11.: „polozky stejne vysoke jako ML overlay“): roh, horni radek hodnot a spodni pruh = vyska listy ML lvinfo (32 px);
                                  * ikonka 28; bunky sloupce QM8 rovnomerne mezi horni radek a spodni pruh (~31–34 px, viz qm_draw) */
#define QL_MAX  80               /* QM4: cele seznamy (WB 72 hodnot) */
static char qm_lab[QL_MAX][20];
static int qm_ln = 0, qm_lsel = -1, qm_lact = -1;      /* pocet hodnot / vybrana (nepotvrzena) / aktualni */

/* radky Mode/Resolution/Aspect z crop_rec (jen overene presety; TEST jen s cm_qm_test v crop_rec): rezim, rozliseni, pomer, sirka pro razeni */
#define QR_MAX 32
static int qr_n = 0, qr_m[QR_MAX], qr_w[QR_MAX];
static char qr_res[QR_MAX][8], qr_ar[QR_MAX][10];
static int qm_prow = -1, qm_arow = -1;                 /* nepotvrzeny / bezici (config) radek */
static int qm_pfk = -1, qm_fps_want = 0;               /* QM6: nepotvrzena volba Frame rate (crop_qm_fps; -1 = config beze zmeny) / fps×1000 zvolene userem (0 = zadne) */
static char qm_want_ar[10] = "";                       /* naposledy zvoleny pomer (jako cm_want v Crop mood: pruchod rozlisenim bez nej ho neztrati) */
static const int qm_modes[3] = { 3, 1, 2 };            /* poradi jako menu Crop mood: 1x1, 1x3, 3x3 */
static const char * const qm_mode_lab[4] = { "OFF", "1x3", "3x3", "1x1" };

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
/* HQ1 (user 05.11. FX499 na HDMI: „RATE je posunuty na puvodni hranici, neni uplne na strane, zasahuje o par px do horniho pole“): s HF1 (os ML pres
 * celou HDMI: BMP −120..840 × −30..510) kreslit od leveho kraje os pres celou sirku os a pod horni listu ML (HDMI −24..8 BMP); LCD beze zmeny (0, 720). */
/* FX529 (user 07.11.: „RATE je ve vsech modech u strany?“): HQ1 bral geometrii jen s HF1 (obraz pres celou sirku = 1x3 / 3x3); v 1x1 se zoomem je HF1 vyp
 * a os = obraz 1620 px (−45..765) [M FX524–527 GD1] ⇒ qm_hd 0 ⇒ RATE v geometrii LCD = na monitoru od x 240, spodek y 1020 (ne u kraje).
 * Na HDMI 1080 je BMP 960×540 vzdy cela obrazovka ⇒ RATE od leveho kraje BMP pres celou sirku a vysku ve VSECH rezimech
 * (v 1x3 / 3x3 totez co driv os s HF1: −120,−30 960×540 [M]); LCD (hdmi_code < 5) beze zmeny 0..720 × 0..480. */
static int qm_hd(void) { return hdmi_code >= 5; }
static int qm_ox(void) { return qm_hd() ? BMP_W_MINUS : 0; }
static int qm_w(void)  { return qm_hd() ? BMP_TOTAL_WIDTH : 720; }
static int qm_y0(void)
{
    if (get_global_draw()) { const int t = get_ml_topbar_pos(); if (t >= (qm_hd() ? BMP_H_MINUS : 0) && t < 40) return t + 34; }
    return qm_hd() ? BMP_H_MINUS + 2 : 2;   /* QM4: horni pruh y 2–36 (3.3K 16:9 obraz od y 40) */
}
static int qm_api(void) { return &crop_qm_count && &crop_qm_name && &crop_qm_get && &crop_qm_set && &crop_qm_mode && &crop_qm_modrow && &crop_qm_fps && &crop_qm_fpscur && &crop_qm_set2 && &crop_qm_dims; }
static int qm_mn(void) { return qm_api() ? crop_qm_count() : 0; }
static int qm_resw(const char *r)   /* „5.7K“ ⇒ 57, „3K“ ⇒ 30, „UHD“ ⇒ 38, „1080p“ ⇒ 19 (razeni rozliseni od nejsirsiho jako menu) */
{
    if (r[0] == 'U') return 38;
    int v = 0, f = -1;
    for (int k = 0; r[k]; k++) {
        if (r[k] >= '0' && r[k] <= '9') { if (f <= 0) v = v * 10 + (r[k] - '0'); if (f == 0) f = 1; }
        else if (r[k] == '.') f = 0;
        else if (r[k] == 'K') return f > 0 ? v : v * 10;
        else if (r[k] == 'p') return 19;
    }
    return 0;
}
static void qm_rows(void)   /* „2.8K 2.39“ ⇒ rozliseni „2.8K“ + pomer „2.39:1“ */
{
    qr_n = 0;
    const int n = qm_mn();
    for (int i = 0; i < n && qr_n < QR_MAX; i++) {
        const char *s = crop_qm_name(i);
        if (!s) break;
        char *r = qr_res[qr_n], *a = qr_ar[qr_n];
        int k = 0, j = 0, colon = 0;
        while (s[k] && s[k] != ' ' && k < 7) { r[k] = s[k]; k++; }
        r[k] = 0;
        while (s[k] && s[k] != ' ') k++;
        while (s[k] == ' ') k++;
        while (s[k] && j < 7) { if (s[k] == ':') colon = 1; a[j++] = s[k++]; }
        if (!colon && j && j <= 7) { a[j++] = ':'; a[j++] = '1'; }
        a[j] = 0;
        qr_m[qr_n] = crop_qm_mode(i) & 0xFF;
        qr_w[qr_n] = qm_resw(r);
        qr_n++;
    }
}
static int qm_find(int m, const char *res, const char *ar)   /* radek (rezim, rozliseni, pomer); ar 0 = prvni s rozlisenim */
{
    for (int i = 0; i < qr_n; i++) if (qr_m[i] == m && !strcmp(qr_res[i], res) && (!ar || !strcmp(qr_ar[i], ar))) return i;
    return -1;
}
static int qm_res_list(int m, int *out)   /* indexy radku s ruznym rozlisenim rezimu m, od nejsirsiho */
{
    int n = 0;
    for (int i = 0; i < qr_n && n < QL_MAX; i++) {
        if (qr_m[i] != m) continue;
        int k = 0; while (k < n && strcmp(qr_res[out[k]], qr_res[i])) k++;
        if (k == n) out[n++] = i;
    }
    for (int k = 1; k < n; k++) for (int j = k; j > 0 && qr_w[out[j]] > qr_w[out[j - 1]]; j--) { const int t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
    return n;
}
static int qm_ar_list(int m, const char *res, int *out)   /* radky (m, res) v poradi tabulky = pomery */
{
    int n = 0;
    for (int i = 0; i < qr_n && n < QL_MAX; i++) if (qr_m[i] == m && !strcmp(qr_res[i], res)) out[n++] = i;
    return n;
}
static int qm_mode_ok(int m) { for (int i = 0; i < qr_n; i++) if (qr_m[i] == m) return 1; return 0; }
static int qm_pend(int it)   /* polozka ma nepotvrzenou zmenu (jen Mode / Resolution / Aspect) */
{
    if (qm_prow < 0 || qm_prow >= qr_n) return 0;
    if (it == QI_FR) return qm_pfk >= 0 && qm_pfk != crop_qm_fpscur(qm_prow);   /* QM6 */
    if (qm_arow < 0 || qm_arow >= qr_n) return it == QI_MODE || it == QI_RES || it == QI_AR;
    if (it == QI_MODE) return qr_m[qm_prow] != qr_m[qm_arow];
    if (it == QI_RES) return qr_m[qm_prow] != qr_m[qm_arow] || strcmp(qr_res[qm_prow], qr_res[qm_arow]);
    if (it == QI_AR) return qm_prow != qm_arow;
    return 0;
}
static void qm_fps_lab(int f, char *t, int n)   /* fps×1000 ⇒ „23.976“ / „25“ / „7.4“; 38977 ⇒ „39“ jako menu Crop mood (RQ39, nazev usera 23.11.) */
{
    if (f == 38977) { snprintf(t, n, "39"); return; }
    if (f % 1000 == 0) { snprintf(t, n, "%d", f / 1000); return; }
    int fr = f % 1000, dg = 3; while (dg > 1 && fr % 10 == 0) { fr /= 10; dg--; }
    snprintf(t, n, dg == 3 ? "%d.%03d" : dg == 2 ? "%d.%02d" : "%d.%d", f / 1000, fr);
}
static void qm_pfk_fix(void)   /* QM6: po zmene radku: volba usera, kdyz ji radek ma, jinak config pro radek */
{
    if (!qm_api() || qm_prow < 0) { qm_pfk = -1; return; }
    const int n = crop_qm_fps(qm_prow, -1);
    if (qm_fps_want) for (int k = 0; k < n; k++) if (crop_qm_fps(qm_prow, k) == qm_fps_want) { qm_pfk = k; return; }
    qm_pfk = crop_qm_fpscur(qm_prow);
}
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
static int qm_third(int c) { const int r = c & 7; return r == 0 || r == 3 || r == 5; }   /* Canon kod v kroku 1/3 EV (shutter, ISO, clona) */
static int qm_sh_ok(int c) { return c >= SHUTTER_1_25 && c <= SHUTTER_MAX && qm_third(c); }
static int qm_iso_ok(int c) { return c >= 72 && c <= MAX_ISO && qm_third(c); }   /* QM2: ISO 100 … 12800 po 1/3 EV jako Canon (125, 250, 500, 1000, 2000, 4000 …) */
static int qm_av_ok(int c) { return c >= (int)lens_info.raw_aperture_min && c <= (int)lens_info.raw_aperture_max && (qm_third(c) || c == (int)lens_info.raw_aperture_min || c == (int)lens_info.raw_aperture_max); }
static void qm_iso_step(int d)   /* QM2: dalsi kod ISO po 1/3 EV; lens_set_rawiso = prop_request_change_wait(PROP_ISO) jako Canon; odmitnuty ⇒ zkusit dalsi (max 3) */
{
    int c = lens_info.raw_iso;
    if (!c) { if (d > 0) lens_set_rawiso(72); return; }   /* Auto ⇒ ▶ ISO 100, ◀ nic */
    for (int k = 0; k < 3; k++) {
        do c += d; while (c >= 72 && c <= MAX_ISO && !qm_iso_ok(c));
        if (!qm_iso_ok(c)) return;
        if (lens_set_rawiso(c) && lens_info.raw_iso == c) return;
    }
}
static void qm_lab_add(const char *s) { if (qm_ln < QL_MAX) { snprintf(qm_lab[qm_ln], sizeof(qm_lab[0]), "%s", s); qm_ln++; } }

/* QM4: seznam hodnot = kandidati vzestupne, aktualni (s vlastnim popiskem) vlozena na sve misto; stejny kandidat ji nenahradi dvakrat */
static int qm_ins = 0, qm_curv = 0;
static void qm_lab_begin(int cur) { qm_ins = 0; qm_curv = cur; }
static void qm_lab_val(int v, const char *lab, const char *curlab)
{
    if (!qm_ins && v >= qm_curv) { qm_lact = qm_lsel = qm_ln; qm_lab_add(curlab); qm_ins = 1; if (v == qm_curv) return; }
    qm_lab_add(lab);
}
static void qm_lab_end(const char *curlab) { if (!qm_ins) { qm_lact = qm_lsel = qm_ln; qm_lab_add(curlab); qm_ins = 1; } }
/* QM4: LV overlaye — cteni stavu skriptovym API menu (zebra_draw / focus_peaking jsou v jadru static), zapis jako KEY5 (kib_lv_toggle, kib_global_draw_lv) */
static const char * const qm_ovl_ent[QI_N] = { [QI_ZEB] = "Zebras", [QI_PEAK] = "Focus Peak", [QI_FC] = "False color", [QI_HIST] = "Histogram", [QI_CROP] = "Cropmarks" };
static const int qm_ovl_kib[QI_N] = { [QI_ZEB] = 1, [QI_PEAK] = 2, [QI_FC] = 3, [QI_CROP] = 4 };   /* id pro kib_lv_toggle (zebra.c; 4 = crop_enabled: ON bitmapa, OFF vychozi movie cropmarks) */
static int qm_ovl_get(int it)   /* 1 ON, 0 OFF, -1 nezname */
{
    if (it == QI_GD) return (get_global_draw_setting() & 1) ? 1 : 0;
    if (it < 0 || it >= QI_N || !qm_ovl_ent[it]) return -1;
    const int v = menu_get_value_from_script("Overlay", qm_ovl_ent[it]);
    return v == (int)0x80000000 ? -1 : v ? 1 : 0;   /* INT_MIN = polozka nenalezena */
}
static void qm_ovl_toggle(int it)   /* jen z ulohy (pravidlo 4); overlay ZAP s GD VYP zapne GD v LV (jako KEY5) */
{
    if (it == QI_GD) { const int p = kib_global_draw_lv(1); if (p & 1) kib_global_draw_lv(0); }
    else if (it == QI_HIST) { hist_draw = !hist_draw; if (hist_draw && !(get_global_draw_setting() & 1)) kib_global_draw_lv(1); }   /* QM5: hist_draw (histogram.c, export) — typ RAW/YUV beze zmeny */
    else if (qm_ovl_kib[it]) { const int on = kib_lv_toggle(qm_ovl_kib[it]); if (on == 1 && !(get_global_draw_setting() & 1)) kib_global_draw_lv(1); }
    redraw();   /* jako KEY5: stare pixely overlaye pryc; QM se prekresli po kontrole smazani */
}

/* hodnoty vybrane polozky ⇒ qm_lab (aktualni = qm_lact, nepotvrzena = qm_lsel) */
static void qm_labels(void)
{
    char t[24];
    int ix[QL_MAX];
    qm_ln = 0; qm_lsel = -1; qm_lact = -1;
    switch (qm_item) {
    case QI_MODE: case QI_RES: case QI_AR: {
        if (qr_n <= 0 || qm_prow < 0 || qm_prow >= qr_n) { qm_lab_add("no crop_rec"); return; }
        const int pm = qr_m[qm_prow], am = (qm_arow >= 0 && qm_arow < qr_n) ? qr_m[qm_arow] : -1;
        if (qm_item == QI_MODE) {
            for (int j = 0; j < 3; j++) {
                if (!qm_mode_ok(qm_modes[j])) continue;
                if (qm_modes[j] == pm) qm_lsel = qm_ln;
                if (qm_modes[j] == am) qm_lact = qm_ln;
                qm_lab_add(qm_mode_lab[qm_modes[j]]);
            }
        } else if (qm_item == QI_RES) {
            const int n = qm_res_list(pm, ix);
            for (int j = 0; j < n; j++) {
                if (!strcmp(qr_res[ix[j]], qr_res[qm_prow])) qm_lsel = qm_ln;
                if (am == pm && !strcmp(qr_res[ix[j]], qr_res[qm_arow])) qm_lact = qm_ln;
                qm_lab_add(qr_res[ix[j]]);
            }
        } else {
            const int n = qm_ar_list(pm, qr_res[qm_prow], ix);
            for (int j = 0; j < n; j++) {
                if (ix[j] == qm_prow) qm_lsel = qm_ln;
                if (ix[j] == qm_arow) qm_lact = qm_ln;
                qm_lab_add(qr_ar[ix[j]]);
            }
        }
        return; }
    case QI_FR: {   /* QM6: volby podle nepotvrzeneho Mode / Resolution / Aspect (crop_qm_fps) */
        if (!qm_api() || qm_prow < 0) { qm_lab_add("no crop_rec"); return; }
        const int n = crop_qm_fps(qm_prow, -1);
        for (int k = 0; k < n; k++) { qm_fps_lab(crop_qm_fps(qm_prow, k), t, sizeof(t)); qm_lab_add(t); }
        qm_lact = (qm_prow == qm_arow) ? crop_qm_fpscur(qm_arow) : -1;
        qm_lsel = qm_pfk;
        return; }
    case QI_AV: {   /* QM4: CELY seznam (driv okno ±3 kolem aktualni ⇒ u kraje rozsahu 3 hodnoty, pri ▶ pribyvaly) */
        const int a = lens_info.raw_aperture;
        if (!lens_info.lens_exists || !a) { qm_lact = qm_lsel = 0; qm_lab_add("--"); return; }   /* manualni / bez elektroniky: nic se nemeni */
        char cl[20]; snprintf(cl, sizeof(cl), "%s", lens_format_aperture(a));   /* lens_format_aperture vraci staticky buffer */
        qm_lab_begin(a);
        for (int c = (int)lens_info.raw_aperture_min; c <= (int)lens_info.raw_aperture_max; c++) if (qm_av_ok(c)) qm_lab_val(c, lens_format_aperture(c), cl);
        qm_lab_end(cl);
        return; }
    case QI_TV: {
        const int raw = lens_info.raw_shutter;
        if (!raw) { qm_lact = qm_lsel = 0; qm_lab_add("Auto"); return; }
        const int sr = get_current_shutter_reciprocal_x1000(), f = fps_get_current_x1000();
        const int deg = sr > 0 ? (3600 * f / sr + 5) / 10 : 0;
        char cl[20];
        if (raw >= 70 && raw - 15 < (int)COUNT(values_shutter)) snprintf(cl, sizeof(cl), "1/%d %d" SYM_DEGREE, values_shutter[raw - 15], deg);
        else snprintf(cl, sizeof(cl), "raw %d", raw);
        qm_lab_begin(raw);
        for (int c = SHUTTER_1_25; c <= SHUTTER_MAX; c++) if (qm_sh_ok(c)) { snprintf(t, sizeof(t), "1/%d", values_shutter[c - 15]); qm_lab_val(c, t, cl); }
        qm_lab_end(cl);
        return; }
    case QI_ISO: {
        const int raw = lens_info.raw_iso;
        char cl[20];
        if (raw) snprintf(cl, sizeof(cl), "ISO %d", raw2iso(raw)); else snprintf(cl, sizeof(cl), "ISO Auto");
        qm_lab_begin(raw);   /* Auto (0) ⇒ prvni */
        for (int c = 72; c <= MAX_ISO; c++) if (qm_iso_ok(c)) { snprintf(t, sizeof(t), "%d", raw2iso(c)); qm_lab_val(c, t, cl); }
        qm_lab_end(cl);
        return; }
    case QI_WB: {
        static const char * const wbn[9] = { "AWB", "Daylight", "Cloudy", "Tungsten", "Fluor.", "Flash", "Custom", "WB 7", "Shade" };
        const int wm = (int)lens_info.wb_mode;
        char cl[20];
        if (wm == WB_KELVIN) snprintf(cl, sizeof(cl), "%dK", (int)lens_info.kelvin);
        else if (wm >= 0 && wm < 9) snprintf(cl, sizeof(cl), "%s", wbn[wm]);
        else snprintf(cl, sizeof(cl), "WB %d", wm);
        qm_lab_begin(qm_wb_k());   /* Canon preset ⇒ na miste teploty, od ktere krokuje kelvin_toggle */
        for (int k = KELVIN_MIN; k <= KELVIN_MAX; k += (k < 7000 ? KELVIN_STEP : 5 * KELVIN_STEP)) { snprintf(t, sizeof(t), "%dK", k); qm_lab_val(k, t, cl); }
        qm_lab_end(cl);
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
    case QI_GD: case QI_ZEB: case QI_PEAK: case QI_FC: case QI_HIST: case QI_CROP: {   /* QM4/QM5: LV overlaye OFF / ON */
        const int v = qm_ovl_get(qm_item);
        if (v < 0) { qm_lab_add("n/a"); return; }
        qm_lab_add("OFF"); qm_lab_add("ON");
        qm_lact = qm_lsel = v ? 1 : 0;
        return; }
    }
}

static void qm_icon(int i, int x, int y, int c)   /* QM4: ikonka z masek 30×30 (bit 31 = levy pixel): kazdy beh = 1 bmp_fill */
{
    for (int r = 0; r < QIC; r++) {
        const uint32_t m = qm_ico[i][r];
        for (int k = 0; k < QIC; ) {
            if (!(m & (0x80000000u >> k))) { k++; continue; }
            int e = k; while (e < QIC && (m & (0x80000000u >> e))) e++;
            bmp_fill(c, x + k, y + r, e - k, 1);
            k = e;
        }
    }
}
static const char * const qm_arr[15] = { ".......#", "......##", ".....###", "....####", "...#####", "..######", ".#######", "########",
                                         ".#######", "..######", "...#####", "....####", ".....###", "......##", ".......#" };   /* ◀ 8×15 (▶ zrcadlove) */
static void qm_arrow(int x, int y, int right, int c)
{
    for (int r = 0; r < 15; r++) for (int k = 0; k < 8; k++) if (qm_arr[r][right ? 7 - k : k] == '#') { int e = k; while (e < 8 && qm_arr[r][right ? 7 - e : e] == '#') e++; bmp_fill(c, x + k, y + r, e - k, 1); k = e - 1; }
}
static void qm_frame(int c, int x, int y, int w, int h) { bmp_draw_rect(c, x, y, w, h); bmp_draw_rect(c, x + 1, y + 1, w - 2, h - 2); }   /* ramecek 2 px */

/* horni radek hodnot od x0 (vyska rh); navrat konec kresleni (x) */
static int qm_row(int x0, int y0, int rh)
{
    const int fn = FONT(FONT_MED, COLOR_WHITE, COLOR_TRANSPARENT_BLACK), ty = y0 + (rh - (int)fontspec_height(fn)) / 2;
    int w[QL_MAX];
    for (int i = 0; i < qm_ln; i++) w[i] = bmp_string_width(fn, qm_lab[i]) + 2 * QM_PADX;
    int s = qm_lsel >= 0 ? qm_lsel : qm_lact >= 0 ? qm_lact : 0;
    if (s >= qm_ln) s = qm_ln - 1;
    const int xmax = qm_ox() + qm_w() - 2, avail = xmax - x0;   /* HQ1 */
    /* QM4: okno [f, l] kolem vybrane, stridave doleva / doprava (vybrana uprostred); u kraje seznamu se pridava na druhou stranu ⇒ radek vzdy plny,
     * stejny pocet hodnot (podle sirky textu) — zadne „pribyvani“ u kraje rozsahu */
    int f = s, l = s, sum = w[s] + QM_GAP;
    for (;;) {
        const int left_first = (s - f) <= (l - s);
        int grew = 0;
        for (int t = 0; t < 2 && !grew; t++) {
            const int left = t ? !left_first : left_first;
            if (left && f > 0 && sum + w[f - 1] + QM_GAP <= avail) { f--; sum += w[f] + QM_GAP; grew = 1; }
            else if (!left && l + 1 < qm_ln && sum + w[l + 1] + QM_GAP <= avail) { l++; sum += w[l] + QM_GAP; grew = 1; }
        }
        if (!grew) break;
    }
    int x = x0;
    qm_spc[1] = -1;
    for (int i = f; i <= l && x + w[i] <= xmax; i++) {
        const int act = i == qm_lact, pend = i == qm_lsel && !act;
        const int fg = pend ? COLOR_YELLOW : act ? COLOR_WHITE : COLOR_GRAY(80);
        bmp_fill(COLOR_TRANSPARENT_BLACK, x, y0, w[i], rh);
        bmp_printf(FONT(FONT_MED, fg, COLOR_TRANSPARENT_BLACK), x + QM_PADX, ty, "%s", qm_lab[i]);
        if (act || pend) qm_frame(fg, x, y0 + 1, w[i], rh - 2);
        if (i == s && (act || pend)) { qm_spx[1] = x + 3; qm_spy[1] = y0 + 1; qm_spc[1] = fg; }
        x += w[i];
        if (x + QM_GAP <= xmax) { bmp_fill(COLOR_TRANSPARENT_BLACK, x, y0, QM_GAP, rh); x += QM_GAP; }
    }
    return x;
}
/* QM4 (user: „spodni listu pls fakt az na spodek“): spodni pruh pres celou sirku y 480 − hb … 479. Canon spodni lista (pas pod obrazem ≈ y 443–480, 3 s po zmene)
 * ho muze prekreslit ⇒ QM ma prednost jen kdyz je otevrene (kontrola smazani ⇒ prekresleni ≤ 1× za 200 ms), po zavreni redraw. S GD ON nad ML lvinfo spodni listou
 * (get_ml_bottombar_pos, vychozi layout ≈ y 446, lens.c 362–390; lvinfo se prekresluje periodicky ⇒ jinak by se praly). */
static int qm_yb(int hb)
{
    int yb = (qm_hd() ? BMP_H_PLUS : 480) - hb;   /* HQ1/FX529: na HDMI spodni okraj BMP (510) */
    if (get_global_draw()) { const int b = get_ml_bottombar_pos(); if (b > 240 && b < yb + hb) yb = b - hb - 2; }
    return yb;
}
static int qm_ncold = 1;   /* QM4: bunek sloupce vcetne rohu (vejde se mezi horni a spodni pruh) */
static void qm_erase(void)   /* smazat nase obdelniky (jen kdyz BMP nedrzi cizi kryt / menu) */
{
    if (!qm_drawn) return;
    qm_drawn = 0;
    if (qm_covered() || gui_menu_shown()) return;
    BMP_LOCK(
        bmp_fill(COLOR_EMPTY, qm_oxd, qm_y0d, qm_xend - qm_oxd, qm_rhd);
        bmp_fill(COLOR_EMPTY, qm_oxd, qm_y0d + qm_rhd, qm_cw, qm_ybd - qm_y0d - qm_rhd);   /* QM7: sloupec az ke spodnimu pruhu */
        bmp_fill(COLOR_EMPTY, qm_oxd, qm_ybd, qm_wd, qm_hbd);
    )
}
static int qm_any_pend(void) { return qm_pend(QI_MODE) || qm_pend(QI_RES) || qm_pend(QI_AR) || qm_pend(QI_FR); }
static void qm_draw_body(int y0, int s, int yb, int hb);
static void qm_draw(void)
{
    const int s = QM_CELL, hb = QM_CELL, y0 = qm_y0(), yb = qm_yb(hb);   /* QM7: spodni pruh vysoky jako lista ML (drive vyska pisma + 4) */
    /* QM8 (user 24.11. FX724: „posledni okynko jakoby prazdne … vyplnit od shora az dolu“): bunky sloupce pod rohem ROVNOMERNE pres celou vysku mezi horni radek
     * a spodni pruh; pocet = zaokrouhleny podil / 32 (vejde-li se jeste jedna polozka, bunky ~31 px), ikona 28 + aspon 1 px okraj; jinak o malo vetsi bunky.
     * LCD GD OFF 13 + roh, GD ON 11 + roh, HDMI GD OFF 15 + roh. GD ON (pruhy ML) ⇒ mene bunek, zbytek dosazitelny rotaci. */
    const int avail = yb - y0 - s;
    int n = avail > 0 ? (avail + s / 2) / s : 0;
    if (n > 0 && avail / n < QIC + 2) n = avail / s;
    if (n > QI_N - 1) n = QI_N - 1;
    const int nc = n + 1;
    qm_cw = s;
    if (qm_drawn && (y0 != qm_y0d || s != qm_rhd || yb != qm_ybd || nc != qm_ncold || qm_ox() != qm_oxd || qm_w() != qm_wd)) qm_erase();   /* GD zapnut / vypnut / HDMI ⇒ jinde */
    qm_ncold = nc;
    qm_labels();
    BMP_LOCK( qm_draw_body(y0, s, yb, hb); )
    qm_y0d = y0; qm_rhd = s; qm_ybd = yb; qm_hbd = hb; qm_oxd = qm_ox(); qm_wd = qm_w(); qm_drawn = 1; qm_dirty = 0; qm_ndraw++;
    qm_spx[0] = qm_oxd + 1; qm_spy[0] = y0 + 1; qm_spc[0] = COLOR_BLUE;
    qm_spx[2] = qm_oxd + 2; qm_spy[2] = yb; qm_spc[2] = COLOR_GRAY(30);
}
static void qm_draw_body(int y0, int s, int yb, int hb)   /* pod BMP_LOCK (qm_draw) */
{
    const int io = (s - QIC) / 2, ox = qm_ox(), w = qm_w();   /* HQ1 */
    bmp_fill(COLOR_BLUE, ox, y0, s, s);   /* roh = vybrana polozka (barva vyberu ML menu) */
    qm_icon(qm_item, ox + io, y0 + io, qm_pend(qm_item) ? COLOR_YELLOW : COLOR_WHITE);
    const int n = qm_ncold - 1, avail = yb - y0 - s;   /* QM8: n bunek rovnomerne pres avail (zbytek po 1 px do prvnich bunek) */
    for (int j = 1; j <= n; j++) { /* sloupec: jen ikonky, rotuje (▼ posune dalsi do rohu) */
        const int it = (qm_item + j) % QI_N, y = y0 + s + avail * (j - 1) / n, h = y0 + s + avail * j / n - y;
        bmp_fill(COLOR_TRANSPARENT_BLACK, ox, y, s, h);
        if (j > 1) bmp_fill(COLOR_GRAY(30), ox + 3, y, s - 6, 1);   /* oddelovac */
        qm_icon(it, ox + io, y + (h - QIC) / 2, qm_pend(it) ? COLOR_YELLOW : COLOR_GRAY(80));
    }
    if (n == 0 && avail > 0) bmp_fill(COLOR_TRANSPARENT_BLACK, ox, y0 + s, s, avail);   /* QM7: i bez dalsich bunek sloupec az dolu */
    bmp_fill(COLOR_TRANSPARENT_BLACK, ox + s, y0, QM_GAP, s);
    const int xe = qm_row(ox + s + QM_GAP, y0, s);
    if (qm_drawn && xe < qm_xend) bmp_fill(COLOR_EMPTY, xe, y0, qm_xend - xe, s);   /* kratsi radek nez minule */
    qm_xend = xe;
    /* spodni pruh: vlevo jmeno vybrane polozky, vpravo ovladani jen kdyz je potreba (◀ ▶ pri vic hodnotach, zlute „SET apply“ pri nepotvrzenem Mode/Res/Aspect) */
    bmp_fill(COLOR_TRANSPARENT_BLACK, ox, yb, w, hb);
    bmp_fill(COLOR_GRAY(30), ox, yb, w, 1);
    const int fy = yb + (hb - (int)fontspec_height(FONT(FONT_MED, COLOR_WHITE, COLOR_TRANSPARENT_BLACK))) / 2;   /* QM7: text svisle na stred pruhu */
    bmp_printf(FONT(FONT_MED, qm_pend(qm_item) ? COLOR_YELLOW : COLOR_WHITE, COLOR_TRANSPARENT_BLACK), ox + 8, fy, "%s", qi_name[qm_item]);
    if (qm_item <= QI_FR && qm_api() && qm_prow >= 0) {   /* QM6: vysledny zaznam (nepotvrzene) kombinace dole uprostred */
        int rw = 0, rh = 0, sq = 1; char ft[12], ct[48];   /* HQ3: drive „w“ zastinilo sirku menu (HQ1) ⇒ text u sirsich rozliseni vpravo / zalomeny (i LCD) */
        const int f = crop_qm_dims(qm_prow, qm_pfk, &rw, &rh, &sq);
        qm_fps_lab(f, ft, sizeof(ft));
        if (sq > 1) snprintf(ct, sizeof(ct), "%dx%d -> %dx%d  %s", rw, rh, rw * sq, rh, ft); else snprintf(ct, sizeof(ct), "%dx%d  %s", rw, rh, ft);
        const int fc = FONT(FONT_MED, qm_any_pend() ? COLOR_YELLOW : COLOR_WHITE, COLOR_TRANSPARENT_BLACK);
        bmp_printf(fc, ox + w / 2 - bmp_string_width(fc, ct) / 2, fy, "%s", ct);
    }
    int x = ox + w - 8;
    if (qm_any_pend()) {
        const int f = FONT(FONT_MED, COLOR_YELLOW, COLOR_TRANSPARENT_BLACK);
        x -= bmp_string_width(f, "SET apply");
        bmp_printf(f, x, fy, "SET apply");
        x -= 18;
    }
    if (qm_ln > 1) {
        const int ay = yb + (hb - 15) / 2;
        qm_arrow(x - 8, ay, 1, COLOR_WHITE);
        qm_arrow(x - 28, ay, 0, COLOR_WHITE);
    }
}
static int qm_erased(void)   /* kontrolni pixely (modry roh, ramecek hodnoty, sedy okraj spodniho pruhu — cropmarks prepisuji jen 0 / 0x14 / 0x03) */
{
    for (int k = 0; k < 3; k++) if (qm_spc[k] >= 0 && bmp_getpixel(qm_spx[k], qm_spy[k]) != qm_spc[k]) return 1;
    return 0;
}
static uint32_t qm_sig(void)   /* zmena ⇒ prekreslit (kolecko Canonu, jina uloha, GD) */
{
    uint32_t h = (uint32_t)qm_y0() * 512u + (uint32_t)qm_yb(qm_hbd ? qm_hbd : 27);
    h = h * 31u + (uint32_t)lens_info.raw_iso; h = h * 31u + (uint32_t)lens_info.raw_shutter; h = h * 31u + (uint32_t)lens_info.raw_aperture;
    h = h * 31u + (uint32_t)lens_info.kelvin; h = h * 31u + (uint32_t)lens_info.wb_mode;
    h = h * 31u + (uint32_t)(qm_api() ? crop_qm_get() : -1);
    h = h * 31u + (uint32_t)(&crop_qm_diso ? crop_qm_diso(-1) : -1);
    h = h * 31u + (uint32_t)qm_bits_ui();
    for (int it = QI_GD; it <= QI_CROP; it++) h = h * 3u + (uint32_t)(qm_ovl_get(it) + 1);   /* QM4: overlaye zmenene jinde (ML menu, KEY5) */
    if (qm_item == QI_TV) h = h * 31u + (uint32_t)get_current_shutter_reciprocal_x1000();
    return h;
}
static void qm_close(int why, int redraw_after)
{
    if (!qm_open) return;
    qm_open = 0; qm_want = 0; qm_lost_t = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u;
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
    qm_rows();
    qm_arow = qm_api() ? crop_qm_get() : -1;
    qm_prow = qm_arow >= 0 ? qm_arow : (qm_api() ? crop_qm_modrow(1) : -1);   /* Crop mood OFF ⇒ nabidnout ulozeny 1x3 */
    if (qm_prow >= qr_n) qm_prow = qr_n ? 0 : -1;
    if (qm_prow >= 0) snprintf(qm_want_ar, sizeof(qm_want_ar), "%s", qr_ar[qm_prow]);
    qm_fps_want = 0; qm_pfk_fix();   /* QM6 */
    qm_sig_last = qm_sig();
}
static void qm_pick2(int d);
static void qm_pick(int d)   /* QM6: obal — po zmene radku prepocitat nepotvrzenou volbu Frame rate */
{
    if (qm_item == QI_FR) {
        const int n = qm_api() && qm_prow >= 0 ? crop_qm_fps(qm_prow, -1) : 0;
        if (n < 2) return;
        qm_pfk = ((qm_pfk < 0 ? 0 : qm_pfk) + d + n) % n;
        qm_fps_want = crop_qm_fps(qm_prow, qm_pfk);
        return;
    }
    qm_pick2(d);
    qm_pfk_fix();
}
static void qm_pick2(int d)   /* ◀▶ na Mode / Resolution / Aspect: jen vyber (zlute), config a LV beze zmeny do SET */
{
    if (qm_prow < 0 || qm_prow >= qr_n) return;
    int ix[QL_MAX], n, k;
    const int pm = qr_m[qm_prow];
    if (qm_item == QI_MODE) {
        int cur = 0; for (int j = 0; j < 3; j++) if (qm_modes[j] == pm) cur = j;
        for (int t = 1; t <= 3; t++) {
            const int m = qm_modes[(cur + d * t + 9) % 3];
            if (!qm_mode_ok(m)) continue;
            const int r = (m == (qm_arow >= 0 ? qr_m[qm_arow] : -1)) ? qm_arow : crop_qm_modrow(m);   /* jako menu: rezim si drzi svuj preset */
            qm_prow = (r >= 0 && r < qr_n) ? r : qm_find(m, qr_res[qm_prow], 0) >= 0 ? qm_find(m, qr_res[qm_prow], 0) : qm_prow;
            break;
        }
        return;
    }
    if (qm_item == QI_RES) {
        n = qm_res_list(pm, ix);
        for (k = 0; k < n && strcmp(qr_res[ix[k]], qr_res[qm_prow]); k++) ;
        if (n < 2 || k >= n) return;
        const char *nr = qr_res[ix[(k + d + n) % n]];
        int r = qm_find(pm, nr, qm_want_ar);
        if (r < 0) r = qm_find(pm, nr, qr_ar[qm_prow]);
        if (r < 0) r = qm_find(pm, nr, 0);
        if (r >= 0) qm_prow = r;
        return;
    }
    n = qm_ar_list(pm, qr_res[qm_prow], ix);
    for (k = 0; k < n && ix[k] != qm_prow; k++) ;
    if (n < 2 || k >= n) return;
    qm_prow = ix[(k + d + n) % n];
    snprintf(qm_want_ar, sizeof(qm_want_ar), "%s", qr_ar[qm_prow]);
}
static void qm_value(int d)   /* ◀▶: Mode/Res/Aspect jen vyber, ostatni aplikuje hned (props jen tady v uloze, pravidlo 4) */
{
    switch (qm_item) {
        case QI_MODE: case QI_RES: case QI_AR: case QI_FR: qm_pick(d); break;
        case QI_AV:   aperture_toggle((void*)-1, d); break;   /* bez elektronickeho objektivu se vrati hned (lens_exists / raw_aperture 0) */
        case QI_TV:   shutter_toggle((void*)-1, d); break;
        case QI_ISO:  qm_iso_step(d); break;
        case QI_WB:   kelvin_toggle((void*)-1, d); break;
        case QI_DISO: { const int k = &crop_qm_diso ? crop_qm_diso(-1) : -1; if (k >= 0) { crop_qm_diso((k + d + 4) % 4); qm_cfg_dirty = 1; qm_cfg_t = (uint32_t)get_ms_clock(); } break; }
        case QI_BITS: { const int u = qm_bits_ui(); if (u >= 0 && &crop_mood_bitset) { crop_mood_bitset(qm_b_ui2cfg[(u + d + 5) % 5]); qm_cfg_dirty = 1; qm_cfg_t = (uint32_t)get_ms_clock(); } break; }
        case QI_GD: case QI_ZEB: case QI_PEAK: case QI_FC: case QI_HIST: case QI_CROP: if (qm_ovl_get(qm_item) >= 0) { qm_ovl_toggle(qm_item); qm_cfg_dirty = 1; qm_cfg_t = (uint32_t)get_ms_clock(); } break;   /* QM4: magic.cfg */
    }
    qm_nchg[qm_item]++; qm_dirty = 1;
}
static void qm_apply(void)   /* SET: nepotvrzeny Mode/Resolution/Aspect ⇒ crop_rec (prekryv „Applying“, 1 restart LV), pak zavrit; jinak nic */
{
    if (!qm_api() || qm_prow < 0) return;
    qm_arow = crop_qm_get();
    if (qm_prow == qm_arow && !qm_pend(QI_FR)) { qm_nset0++; return; }
    qm_nset++;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    const int r = crop_qm_set2(qm_prow, qm_pfk);   /* QM6: radek + Frame rate jednim restartem */
    qm_last_row = qm_prow; qm_last_ret = r; qm_last_ms = (int)((uint32_t)get_ms_clock() - t0);
    if (r > 0) qm_napply++; else if (r == 0) qm_napply0++; else qm_napplyerr++;
    if (r >= 0) { qm_cfg_dirty = 1; qm_cfg_t = (uint32_t)get_ms_clock(); }   /* QM2: config Crop mood + mlv_lite zmenen ⇒ ulozit (ui_qm_cfg_tick) */
    if (r > 0) { qm_hchk_t = (uint32_t)get_ms_clock() | 1u; qm_hchk2_t = qm_hchk_t; qm_close(QC_MODE, 0); }   /* BMP vycistil „Applying“ (cm_ov_stop + redraw) */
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
/* QM2 — PRICINA neulozeni [K] (FX478: 4.1K z QM1 po vypnuti zpet 5.7K): lvfix FX94 (lvfix.c ~9698–9701, fx_pwr_nofs 1) pri 1. udalosti vypinace nastavi
 * config_autosave = 0 ⇒ config_save_at_shutdown (config.c 932–941, vola tasks.c ml_shutdown pri PROP_TERMINATE_SHUT_REQ) neulozi nic (zamerne: FIO pri SHUT_REQ
 * = dioda). Config modulu (crop.cm_*, crop.bitdepth, crop.diso_*, isoless.hdr, raw.res_x / raw.aspect.ratio mlv_lite) se tedy uklada JEN v menu_task po zavreni
 * ML menu, kdyz menu_entry_select nastavil config_dirty (menu.c 4456, 5605–5612: config_autosave && config_dirty && NOT_RECORDING && !ml_shutdown_requested
 * ⇒ config_save()). QM1 menilo config mimo menu ⇒ config_dirty 0 ⇒ nikdy ulozeno. Oprava: po zmene configu z QM tataz config_save() (config_dirty je static
 * v menu.c), za tychz podminek + fio_ok lvfix + ne po vypinaci, 1,5 s po posledni zmene a jen se zavrenym QM a ML menu. Canon props (ISO, cas, clona, WB) uklada Canon. */
static void ui_qm_cfg_tick(uint32_t now)
{
    if (!qm_cfg_dirty || qm_open || now - qm_cfg_t < 1500u) return;
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!config_autosave || RECORDING || gui_menu_shown() || ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev) || (lf && !lf->fio_ok())) {
        qm_nsave_skip++; qm_cfg_t = now; return;       /* znovu za 1,5 s (po REC, po zavreni menu — tam uklada menu_task samo) */
    }
    const uint32_t t0 = (uint32_t)get_ms_clock();
    config_save();
    qm_cfg_dirty = 0; qm_nsave++; qm_save_ms = (int)((uint32_t)get_ms_clock() - t0);
    qm_log("config ulozen");
}
/* rb_tick (CBR_SHOOT_TASK; po vypinaci se nevola). on = volba Quick menu. */
/* PROD1 (user 03.11.: prod pri chybe = crash log + 1 radek stopy): radek pro crash log jadra (debug.c save_crash_log cte ml_crash_trace).
 * Pripravuje se predem v ulohe ui (1× / 2 s, i za REC — jen RAM, zadny zapis), dva buffery na stridacku ⇒ jadro vzdy cte cely radek. */
extern const char * volatile ml_crash_trace __attribute__((weak));
static char qm_trace[2][128];
static void qm_trace_tick(uint32_t now)
{
    static uint32_t t = 0; static int i = 0;
    if (!&ml_crash_trace || (t && now - t < 2000u)) return;
    t = now | 1u; i ^= 1;
    const int r = qm_api() ? crop_qm_get() : -1, md = r >= 0 ? (crop_qm_mode(r) & 0xFF) : 0, k = r >= 0 ? crop_qm_fpscur(r) : -1, u = qm_bits_ui();
    int w = 0, h = 0, sq = 1; char ft[12] = "?";
    const int f = r >= 0 ? crop_qm_dims(r, k < 0 ? 0 : k, &w, &h, &sq) : 0;
    if (f > 0 && k >= 0) qm_fps_lab(f, ft, sizeof(ft));
    snprintf(qm_trace[i], sizeof(qm_trace[i]), "KIB %s | Crop mood %s %s | %dx%d x%d %s fps | %s | lv %d rec %d gd %d",
             UI_BUILD, md == 1 ? "1x3" : md == 2 ? "3x3" : md == 3 ? "1x1" : "OFF", r >= 0 && crop_qm_name(r) ? crop_qm_name(r) : "-",
             w, h, sq, ft, u >= 0 ? qm_bits_lab[u] : "?", lv ? 1 : 0, RECORDING ? 1 : 0, get_global_draw());
    ml_crash_trace = qm_trace[i];
}
void ui_qm_tick(uint32_t now, int on)
{
    qm_trace_tick(now);   /* PROD1 */
    while (qm_qr != qm_qw) { const int k = qm_q[qm_qr & 15u]; qm_qr = qm_qr + 1; qm_do(k); }
    if (qm_hchk_t && now - qm_hchk_t >= 3000u) { qm_hchk_t = 0; qm_log("zdravi 3 s po aplikaci"); }
    if (qm_hchk2_t && now - qm_hchk2_t >= 8000u) { qm_hchk2_t = 0; qm_log("zdravi 8 s po aplikaci"); }
    ui_qm_cfg_tick(now);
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
    static char b[800];
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!lf || !lf->fio_ok() || !(&lvfix_dbgkit && lvfix_dbgkit)) return;   /* pravidlo 2: jen pres branu lvfix (ne za REC, ne po vypinaci), jen s debug kitem */
    const int fon = lf->fire_on(), hl = lf->healthy();
    int n = snprintf(b, sizeof(b), "qm1 %s | %s | polozek %d presetu %d test %d | otevreni %d odmitnuto %d spolknuto %d fronta plna %d"
                     " | zavreni rate/menu/play/q/info/rec/lost/mode/cfg %d/%d/%d/%d/%d/%d/%d/%d/%d | zmeny Mode/Res/AR/FR/Av/Tv/ISO/WB/DISO/Bits/GD/Zeb/Peak/FC/Hist/Crop %d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d"
                     " | SET %d stejny %d aplikace %d bez restartu %d nelze %d posl radek %d ret %d %d ms crop %d/%d ms | config ulozeni %d (%d ms) odlozeno %d ceka %d autosave %d"
                     " | kresleni %d smazano %d kryt %d | stav polozka %d radek %d vyber %d fps %d av %d iso %d shut %d kelvin %d wb %d diso %d bits %d fire %d zdravy %d zoom %d | t %d ms\n",
                     UI_BUILD, what, QI_N, qm_mn(), &crop_qm_info ? crop_qm_info(2) : -1, qm_nopen, (int)qm_nrej, (int)qm_nkey, (int)qm_nqdrop,
                     qm_nclose[QC_RATE], qm_nclose[QC_MENU], qm_nclose[QC_PLAY], qm_nclose[QC_Q], qm_nclose[QC_INFO], qm_nclose[QC_REC], qm_nclose[QC_LOST], qm_nclose[QC_MODE], qm_nclose[QC_CFG],
                     qm_nchg[QI_MODE], qm_nchg[QI_RES], qm_nchg[QI_AR], qm_nchg[QI_FR], qm_nchg[QI_AV], qm_nchg[QI_TV], qm_nchg[QI_ISO], qm_nchg[QI_WB], qm_nchg[QI_DISO], qm_nchg[QI_BITS], qm_nchg[QI_GD], qm_nchg[QI_ZEB], qm_nchg[QI_PEAK], qm_nchg[QI_FC], qm_nchg[QI_HIST], qm_nchg[QI_CROP],
                     qm_nset, qm_nset0, qm_napply, qm_napply0, qm_napplyerr, qm_last_row, qm_last_ret, qm_last_ms,
                     &crop_qm_info ? crop_qm_info(0) : -1, &crop_qm_info ? crop_qm_info(1) : -1, qm_nsave, qm_save_ms, qm_nsave_skip, qm_cfg_dirty, config_autosave,
                     qm_ndraw, qm_nerase, qm_ncov,
                     qm_item, qm_api() ? crop_qm_get() : -2, qm_prow, qm_pfk, (int)lens_info.raw_aperture, (int)lens_info.raw_iso, (int)lens_info.raw_shutter, (int)lens_info.kelvin, (int)lens_info.wb_mode,
                     &crop_qm_diso ? crop_qm_diso(-1) : -2, qm_bits_ui(), fon, hl, (int)lv_dispsize, (int)get_ms_clock());
    if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/UI.TXT");
    if (f) { FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
}
