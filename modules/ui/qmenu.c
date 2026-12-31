/*
 * qmenu.c -- Quick menu on the RATE button in movie live view (part of the ui module).
 *
 * Layout ("L" shape; BMP overlay on COLOR_TRANSPARENT_BLACK, the centre of the image stays free; colours as in the ML menu):
 *   - top-left corner = ALWAYS the selected item: its icon on a blue cell (MENU_BAR_COLOR of the ML menu = COLOR_BLUE);
 *   - below the corner a narrow column with the icons of the other items (thin grey separators; it rotates: DOWN moves the
 *     next item into the corner); an item with an unconfirmed change is drawn yellow;
 *   - top row right of the corner = values of the selected item: other values light grey, the current one white in a white
 *     frame, an unconfirmed one (Mode / Resolution / Aspect / Frame rate) yellow in a yellow frame; the row scrolls so the
 *     selected value stays visible;
 *   - bottom bar over the full width: name of the selected item, the resulting recording format for Mode..Frame rate, and the
 *     controls when needed (arrows, yellow "SET apply" while something is unconfirmed);
 *   - cell height 32 px = height of the ML lvinfo bars; top row at y 2 (the 3.3K 16:9 image starts at y 40), with Global Draw
 *     and the ML top bar at the top just below it; on HDMI the whole BMP (960x540) is used in all modes;
 *   - icons 28x28 = bitmaps in qm_ico, drawn with one bmp_fill per run (no file on the card).
 * Keys (CBR_KEYPRESS_RAW hook in ui.c, type 0): RATE 0x21 opens / closes; joystick UP 0x36 / DOWN 0x3D = item, LEFT 0x3A /
 *   RIGHT 0x39 = value; SET 4 / joystick centre 0x3E = apply the unconfirmed Mode / Resolution / Aspect / Frame rate (one LV
 *   restart); MENU 6 / PLAY 0xB / Q 0x1D / INFO 7 close the menu and are passed on; diagonals and releases (0x35, 5, ...) are
 *   swallowed; everything else is passed on. RATE in movie LV is always swallowed (otherwise the core tweaks.c toggles the arrow
 *   shortcuts); the menu does not open during REC. Closing without SET drops the unconfirmed choice (config unchanged).
 * Items: Mode (1x1 / 1x3 / 3x3), Resolution, Aspect (only combinations from crop_qm_* = verified Crop mood presets), Frame rate
 *   (crop_qm_fps), Aperture (aperture_toggle; "--" without an electronic lens), Shutter (shutter_toggle, Canon 1/3 EV steps),
 *   ISO (Canon 1/3 EV steps 100 ... 12800 via lens_set_rawiso = PROP_ISO, the same property as the Canon menu), Recovery ISO
 *   (only while Dual ISO is on: Expo > Dual ISO > Recovery ISO as a gap of ±1..6 EV to the Canon ISO, REL1), WB (kelvin_toggle), Dual ISO
 *   (crop_qm_diso; Q on this row = Dual ISO setup while Dual ISO is on, see qd_start; SET there does nothing), Bit depth (crop_mood_bitset) and the LV overlays
 * Global Draw, Zebras, Focus peak, False color, Histogram, Cropmarks. Saving: a config change (Mode / Resolution / Aspect / Frame rate, Dual ISO, Bit depth,
 * overlays) => config_save() 1.5 s after the menu closes -- the same function menu_task calls after the ML menu closes with a change, under the same conditions
 *   (config_autosave, not REC, not shutting down) plus the lvfix card-write gate fio_ok and never after the power switch.
 *   See ui_qm_cfg_tick for why the menu has to save by itself.
 * Constraints: the key hook only queues the key and calls shoot_task_redraw (a Canon GUI task must never block); props, mode
 *   changes (crop_qm_set2, LV restart), config_save and drawing run only from ui rb_tick = CBR_SHOOT_TASK (no new task);
 *   nothing after the power switch (rb_tick stops earlier); no drawing under lvfix covers (a1 cover, full-screen black covers --
 *   probe pixels (620,240) + (360,440)), the fatal error screen, the player, the ML menu or a blanked display; no patch.
 * Log (UI.TXT, formatted and written by the debug kit via ui_dlog.h): line "qm1" on close / apply / config save / health check
 *   3 s and 8 s after an apply.
 * ML snprintf supports only %d %x %s (no %u, %c, %%, %-Ns); one snprintf = one line.
 * SPDX-License-Identifier: GPL-2.0-or-later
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
#include "ui_dlog.h"         /* debug kit: qm1 log line */

#ifndef UI_BUILD
#define UI_BUILD "dev"
#endif

extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
extern volatile int __attribute__((weak)) lvfix_a1cover;
extern volatile uint32_t __attribute__((weak)) canon_gui_hold_c[12];   /* core: [3] = how many times the focus box was erased */
#include "../lvfix/pwr_ev.h"
extern volatile int __attribute__((weak)) ml_fatal_state;
extern int crop_qm_count(void) __attribute__((weak));
extern const char * crop_qm_name(int i) __attribute__((weak));
extern int crop_qm_mode(int i) __attribute__((weak));
extern int crop_qm_get(void) __attribute__((weak));
extern int crop_qm_set(int i) __attribute__((weak));
extern int crop_qm_modrow(int m) __attribute__((weak));
extern int crop_qm_fps(int i, int k) __attribute__((weak));        /* Frame rate choices of a row */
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
extern int hist_draw;                              /* histogram.c CONFIG_INT "hist.draw" (exported) */
extern int get_global_draw_setting(void);
extern int menu_get_value_from_script(const char* name, const char* entry_name);

/* QI_GD..QI_CROP = LV overlays */
enum { QI_MODE, QI_RES, QI_AR, QI_FR, QI_AV, QI_TV, QI_ISO, QI_RISO, QI_WB, QI_DISO, QI_BITS, QI_GD, QI_ZEB, QI_PEAK, QI_FC, QI_HIST, QI_CROP, QI_N };
static const char *const qi_name[QI_N] = { "Mode", "Resolution", "Aspect", "Frame rate", "Aperture", "Shutter", "ISO", "Recovery ISO", "WB", "Dual ISO",
    "Bit depth", "Global Draw", "Zebras", "Focus peak", "False color", "Histogram", "Cropmarks" };
#define QIC 28   /* icons 28x28 in a 32 px cell (items as high as the ML bars), 2 px lines; built into the module, no file on the card */
static const uint32_t qm_ico[QI_N][QIC] = {   /* 28x28 bitmaps, 2 px lines; bit 31 = leftmost pixel */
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
    { 0x00000000, 0x00060000, 0x000F0000, 0x001F8000, 0x003FC000, 0x007FE000, 0x00000000, 0x7E7F0F80, 0x7E7F1FC0, 0x18603060,
      0x18603060, 0x18603060, 0x18603060, 0x18603060, 0x187FB060, 0x187FB060, 0x1801B060, 0x1801B060, 0x18FFB060, 0x18FF9FC0,
      0x7E000F80, 0x7E000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000 },   /* Recovery ISO (ISO + arrow up) */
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
enum { QK_RATE = 1, QK_UP, QK_DOWN, QK_LEFT, QK_RIGHT, QK_SET, QK_MENU, QK_PLAY, QK_Q, QK_INFO, QK_QSET };   /* QK_QSET = Q on the Dual ISO row (setup) */
enum { QC_RATE, QC_MENU, QC_PLAY, QC_Q, QC_INFO, QC_REC, QC_LOST, QC_MODE, QC_CFG, QC_N };   /* close reason (log) */

/* -- key hook (Canon GUI task): queue only --------------------------------------------------------------------------- */
/* keys belong to the Quick menu (hook: RATE opens / closes, MENU/PLAY/Q/INFO clear it; tick on a forced close) */
static volatile int qm_want = 0;
static volatile int qm_same = 0;                       /* NSI1: Dual ISO on and Canon ISO = Recovery ISO (set by the tick) => hint "Same ISO: Q setup" */
/* QS1: Dual ISO row selected, Dual ISO on, no setup running (set by the tick, read by the hook) => Q = setup */
static volatile int qm_qsetup = 0;
static volatile uint8_t qm_q[16];
static volatile uint32_t qm_qw = 0, qm_qr = 0;         /* 1 writer (hook) / 1 reader (tick) */
static volatile uint32_t qm_nkey = 0, qm_nrej = 0, qm_nqdrop = 0;   /* swallowed while open / RATE swallowed without opening (REC, dialog) / queue full */
/* close time (hook and tick) => ui_qm_busy stays 1 for another 500 ms (no shortcut action, no x2 detection) */
static volatile uint32_t qm_close_t = 0;
static void qm_push(int k)
{
    if (qm_qw - qm_qr >= 16u) { qm_nqdrop++; return; }
    qm_q[qm_qw & 15u] = (uint8_t)k;
    qm_qw = qm_qw + 1;
}
/* returns 0 = swallow, 1 = pass on; on = Prefs -> Button shortcuts -> RATE in LiveView is Quick menu */
int ui_qm_key(int p, int on)
{
    if (!on) return 1;
    if (ml_shutdown_requested) return 1;               /* nothing after the power switch (ui.c checks lvfix_pwr_ev before calling) */
    if (!qm_want) {
        if (p != 0x21 || !lv || gui_menu_shown() || !is_movie_mode()) return 1;
        if (!RECORDING && liveview_display_idle()) { qm_want = 1; qm_push(QK_RATE); shoot_task_redraw(); }
        else qm_nrej++;
        return 0;                                      /* always swallow RATE in movie LV (otherwise the core toggles the arrow shortcuts) */
    }
    int k = 0, pass = 0;
    switch (p) {
        case 0x21: k = QK_RATE; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        case 0x36: k = QK_UP; break;
        case 0x3D: k = QK_DOWN; break;
        case 0x3A: k = QK_LEFT; break;
        case 0x39: k = QK_RIGHT; break;
        case 0x04: case 0x3E: k = QK_SET; break;
        case 0x05: case 0x35: case 0x37: case 0x38: case 0x3B: case 0x3C: break;   /* release of SET / joystick, diagonals */
        case 0x06: k = QK_MENU; pass = 1; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        case 0x0B: k = QK_PLAY; pass = 1; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        case 0x1D: if (qm_qsetup) { k = QK_QSET; break; }   /* QS1: Q on the Dual ISO row = setup (swallowed, the menu stays open) */
                   k = QK_Q;    pass = 1; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        case 0x07: k = QK_INFO; pass = 1; qm_want = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u; break;
        default: return 1;
    }
    if (k) { qm_push(k); shoot_task_redraw(); }
    if (!pass) qm_nkey++;
    return pass;
}

/* -- state (tick only = CBR_SHOOT_TASK) ------------------------------------------------------------------------------- */
static int qm_open = 0, qm_item = QI_MODE, qm_dirty = 0, qm_drawn = 0, qm_cov = 0;
/* In movie LV the MPU reports the scroll wheels only as an anonymous 0x52 event (no code 0-3 in the key ring), so the
 * "M-Fn / LIGHT x2" shortcut detector in ui.c (two isolated 0x52 within 500 ms) took wheel turns while the Quick menu was open
 * as a double press and ran the shortcut action (x2 = Global Draw toggled, observed). Therefore, while the menu runs and for
 * 500 ms after it closes, ui.c does not feed 0x52 into the detector and runs no shortcut action (Q, Creative, x2); the key
 * still goes on to Canon. Called from the hook (read only) and from the tick. */
int ui_qm_busy(uint32_t now) { return qm_want || qm_open || (qm_close_t && now - qm_close_t < 500u); }
static uint32_t qm_lost_t = 0, qm_chk_t = 0, qm_hchk_t = 0, qm_hchk2_t = 0, qm_sig_last = 0;
/* + horizontal origin / width (HDMI) */
/* geometry of the last draw (top row + column, bottom bar) */
static int qm_y0d = 0, qm_rhd = 0, qm_cw = 0, qm_xend = 0, qm_ybd = 0, qm_hbd = 0, qm_oxd = 0, qm_wd = 720;
/* probe pixels (corner, value frame, bottom bar) + expected colour */
static int qm_spx[3] = { 0, 0, 0 }, qm_spy[3] = { 0, 0, 0 }, qm_spc[3] = { -1, -1, -1 };
static int qm_nopen = 0, qm_nclose[QC_N], qm_nchg[QI_N], qm_nset = 0, qm_nset0 = 0, qm_napply = 0, qm_napply0 = 0, qm_napplyerr = 0;
static int qm_ndraw = 0, qm_nerase = 0, qm_ncov = 0;
static int qm_last_row = -1, qm_last_ret = -99, qm_last_ms = 0;
static int qm_cfg_dirty = 0, qm_nsave = 0, qm_save_ms = 0, qm_nsave_skip = 0;   /* config to save / saves / duration / postponed (REC, menu, fio) */
static uint32_t qm_cfg_t = 0;
static void qm_log(const char *what);

#define QM_PADX 6
#define QM_GAP  4
#define QM_CELL 32               /* corner, top value row and bottom bar = height of the ML lvinfo bars (32 px), so the items match the ML overlay;
                                  * icon 28; column cells spread evenly between top row and bottom bar (~31-34 px, see qm_draw) */
#define QL_MAX  80               /* full value lists (WB has 72 values) */
static char qm_lab[QL_MAX][20];
static int qm_ln = 0, qm_lsel = -1, qm_lact = -1;      /* number of values / selected (unconfirmed) / current */

/* Mode/Resolution/Aspect rows from crop_rec (verified presets only; TEST presets only with cm_qm_test in crop_rec): mode, resolution, ratio, width for sorting
 */
#define QR_MAX 32
static int qr_n = 0, qr_m[QR_MAX], qr_w[QR_MAX];
static char qr_res[QR_MAX][8], qr_ar[QR_MAX][10];
static int qm_prow = -1, qm_arow = -1;                 /* unconfirmed / running (config) row */
/* unconfirmed Frame rate choice (crop_qm_fps; -1 = config unchanged) / fps x1000 chosen by the user (0 = none) */
static int qm_pfk = -1, qm_fps_want = 0;
/* last chosen ratio (like cm_want in Crop mood: stepping through resolutions without it does not lose it) */
static char qm_want_ar[10] = "";
static const int qm_modes[3] = { 3, 1, 2 };            /* order as in the Crop mood menu: 1x1, 1x3, 3x3 */
static const char * const qm_mode_lab[4] = { "OFF", "1x3", "3x3", "1x1" };

static const int qm_b_ui2cfg[5] = { 0, 4, 3, 2, 1 };    /* order 14/12/10/9/8 bit <-> bitdepth_cfg (same as cm_b_ui2cfg in crop_rec) */
static const char * const qm_bits_lab[5] = { "14 bit", "12 bit", "10 bit", "9 bit", "8 bit" };
#define QM_DISO_N 3   /* as Crop mood > Dual ISO (crop_qm_diso 0..2) */
static const char * const qm_diso_lab[QM_DISO_N] = { "OFF", "Clean preview", "Always dual" };

static int qm_covered(void)   /* another screen owns the BMP => do not draw, do not erase */
{
    if (&ml_fatal_state && ml_fatal_state) return 1;
    if (&lvfix_a1cover && lvfix_a1cover) return 1;
    if (!display_is_on()) return 1;
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (lf && (lf->ps->on || lf->ps->ui_lock || lf->fb_bounce())) return 1;
    return bmp_getpixel(620, 240) == COLOR_BLACK && bmp_getpixel(360, 440) == COLOR_BLACK;   /* full-screen black cover (intro, a1, "Applying", r0) */
}
/* Geometry: on HDMI 1080 the BMP (960x540) always covers the whole screen, so the menu is drawn from the left BMP edge over the
 * full width and height in all modes (BMP -120,-30, 960x540), below the ML top bar. Tying this to the full-width image of 1x3 /
 * 3x3 was not enough: in 1x1 with zoom the overlay area is only the 1620 px image (-45..765), which put the menu at x 240 /
 * bottom y 1020 of the monitor instead of the screen edge. LCD (hdmi_code < 5): unchanged 0..720 x 0..480. */
static int qm_hd(void) { return hdmi_code >= 5; }
static int qm_ox(void) { return qm_hd() ? BMP_W_MINUS : 0; }
static int qm_w(void)  { return qm_hd() ? BMP_TOTAL_WIDTH : 720; }
static int qm_y0(void)
{
    if (get_global_draw()) { const int t = get_ml_topbar_pos(); if (t >= (qm_hd() ? BMP_H_MINUS : 0) && t < 40) return t + 34; }
    return qm_hd() ? BMP_H_MINUS + 2 : 2;   /* top row y 2-36 (the 3.3K 16:9 image starts at y 40) */
}
static int qm_api(void)
{
    return &crop_qm_count && &crop_qm_name && &crop_qm_get && &crop_qm_set && &crop_qm_mode && &crop_qm_modrow && &crop_qm_fps && &crop_qm_fpscur &&
           &crop_qm_set2 && &crop_qm_dims;
}
static int qm_mn(void) { return qm_api() ? crop_qm_count() : 0; }
static int qm_resw(const char *r)   /* "5.7K" => 57, "3K" => 30, "UHD" => 38, "1080p" => 19 (resolutions sorted widest first, as in the menu) */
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
static void qm_rows(void)   /* "2.8K 2.39" => resolution "2.8K" + ratio "2.39" (no ":1") */
{
    qr_n = 0;
    const int n = qm_mn();
    for (int i = 0; i < n && qr_n < QR_MAX; i++) {
        const char *s = crop_qm_name(i);
        if (!s) break;
        char *r = qr_res[qr_n], *a = qr_ar[qr_n];
        int k = 0, j = 0;
        while (s[k] && s[k] != ' ' && k < 7) { r[k] = s[k]; k++; }
        r[k] = 0;
        while (s[k] && s[k] != ' ') k++;
        while (s[k] == ' ') k++;
        while (s[k] && j < 7) a[j++] = s[k++];
        a[j] = 0;
        qr_m[qr_n] = crop_qm_mode(i) & 0xFF;
        qr_w[qr_n] = qm_resw(r);
        qr_n++;
    }
}
static int qm_find(int m, const char *res, const char *ar)   /* row (mode, resolution, ratio); ar 0 = first row with that resolution */
{
    for (int i = 0; i < qr_n; i++) if (qr_m[i] == m && !strcmp(qr_res[i], res) && (!ar || !strcmp(qr_ar[i], ar))) return i;
    return -1;
}
static int qm_res_list(int m, int *out)   /* row indices with distinct resolutions of mode m, widest first */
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
static int qm_ar_list(int m, const char *res, int *out)   /* rows (m, res) in table order = ratios */
{
    int n = 0;
    for (int i = 0; i < qr_n && n < QL_MAX; i++) if (qr_m[i] == m && !strcmp(qr_res[i], res)) out[n++] = i;
    return n;
}
static int qm_mode_ok(int m) { for (int i = 0; i < qr_n; i++) if (qr_m[i] == m) return 1; return 0; }
static int qm_pend(int it)   /* item has an unconfirmed change (Mode / Resolution / Aspect / Frame rate only) */
{
    if (qm_prow < 0 || qm_prow >= qr_n) return 0;
    if (it == QI_FR) return qm_pfk >= 0 && qm_pfk != crop_qm_fpscur(qm_prow);
    if (qm_arow < 0 || qm_arow >= qr_n) return it == QI_MODE || it == QI_RES || it == QI_AR;
    if (it == QI_MODE) return qr_m[qm_prow] != qr_m[qm_arow];
    if (it == QI_RES) return qr_m[qm_prow] != qr_m[qm_arow] || strcmp(qr_res[qm_prow], qr_res[qm_arow]);
    if (it == QI_AR) return qm_prow != qm_arow;
    return 0;
}
static void qm_fps_lab(int f, char *t, int n)   /* fps x1000 => "23.976" / "25" / "7.4"; 38977 => "39" as in the Crop mood menu */
{
    if (f == 38977) { snprintf(t, n, "39"); return; }
    if (f % 1000 == 0) { snprintf(t, n, "%d", f / 1000); return; }
    int fr = f % 1000, dg = 3; while (dg > 1 && fr % 10 == 0) { fr /= 10; dg--; }
    snprintf(t, n, dg == 3 ? "%d.%03d" : dg == 2 ? "%d.%02d" : "%d.%d", f / 1000, fr);
}
static void qm_pfk_fix(void)   /* after a row change: keep the user's choice if the row offers it, otherwise the row's config */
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
static int qm_wb_k(void)   /* temperature from which kelvin_toggle (shoot.c) steps */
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
static int qm_third(int c) { const int r = c & 7; return r == 0 || r == 3 || r == 5; }   /* Canon code on a 1/3 EV step (shutter, ISO, aperture) */
static int qm_sh_ok(int c) { return c >= SHUTTER_1_25 && c <= SHUTTER_MAX && qm_third(c); }
/* Canon shutter code closest to 180 degrees at the current frame rate (Shutter Lock in ui.c); 0 = frame rate not known. With other
 * timers than Canon's (slow full sensor modes) the real exposure differs from the nominal one: k = real / nominal x1000. */
int ui_sh180(void)
{
    const uint32_t f = (uint32_t)fps_get_current_x1000(), sr = (uint32_t)get_current_shutter_reciprocal_x1000();
    const int raw = lens_info.raw_shutter;
    if (f < 1000u || f > 120000u) return 0;
    uint32_t k = 1000u;
    if (qm_sh_ok(raw) && values_shutter[raw - 15] * 1000u > f + f / 8u) {   /* only when the exposure is not limited by the frame time */
        k = sr / values_shutter[raw - 15];
        if (k < 100u || k > 10000u || (k > 970u && k < 1030u)) k = 1000u;
    }
    const uint32_t want = 2u * f / 100u * 1000u / k;   /* nominal 1/N, N x10 */
    int best = 0; uint32_t be = ~0u;
    for (int c = SHUTTER_1_25; c <= SHUTTER_MAX; c++) {
        if (!qm_sh_ok(c)) continue;
        const uint32_t n = values_shutter[c - 15] * 10u, e = n > want ? n * 1000u / want : want * 1000u / n;
        if (e < be) { be = e; best = c; }
    }
    return best;
}
int ui_sh_next(int c, int d)   /* next / previous Canon shutter code (Shutter Lock > Custom), wraps around */
{
    do { c += d > 0 ? 1 : -1; if (c > SHUTTER_MAX) c = SHUTTER_1_25; if (c < SHUTTER_1_25) c = SHUTTER_MAX; } while (!qm_sh_ok(c));
    return c;
}
/* ISO 100 ... 12800 in 1/3 EV steps like Canon (125, 250, 500, 1000, 2000, 4000 ...) */
static int qm_iso_ok(int c) { return c >= 72 && c <= MAX_ISO && qm_third(c); }
static int qm_av_ok(int c)
{
    return c >= (int)lens_info.raw_aperture_min && c <= (int)lens_info.raw_aperture_max &&
           (qm_third(c) || c == (int)lens_info.raw_aperture_min || c == (int)lens_info.raw_aperture_max);
}
static int qd_same(int raw);   /* NSI1 (definition next to the Recovery ISO helpers) */
static void qm_iso_step(
    int d) /* next ISO code in 1/3 EV; lens_set_rawiso = prop_request_change_wait(PROP_ISO) like Canon; rejected => try the next one (max 3);
            * NSI1: with Dual ISO on and an absolute Recovery ISO, codes with the same analog full stop are skipped (1250 / 1600 / 2000 at 1600) */
{
    int c = lens_info.raw_iso, ns = 0;
    if (!c) {   /* Auto => RIGHT gives ISO 100 (NSI1: or the first one that is not the Recovery ISO), LEFT nothing */
        if (d > 0) {
            c = 72;
            while (c <= MAX_ISO && (!qm_iso_ok(c) || qd_same(c))) { if (qm_iso_ok(c)) ns++; c++; }
            if (ns) qm_log("diso same ISO skipped");
            if (c <= MAX_ISO) lens_set_rawiso(c);
        }
        return; }
    for (int k = 0; k < 3; k++) {
        do { c += d; if (qm_iso_ok(c) && qd_same(c)) ns++; } while (c >= 72 && c <= MAX_ISO && (!qm_iso_ok(c) || qd_same(c)));
        if (ns) { qm_log("diso same ISO skipped"); ns = 0; }
        if (!qm_iso_ok(c)) return;
        if (lens_set_rawiso(c) && lens_info.raw_iso == c) return;
    }
}
/* Recovery ISO = dual_iso item Expo > Dual ISO > Recovery ISO (isoless.iso). It is a numeric item without .select, so the menu
 * script API reads / writes the variable directly with the menu range -12..6: 0..6 = absolute ISO 100 ... 6400 (full stops),
 * -12..-1 = relative to the Canon ISO (-12..-7 = -6..-1 EV, -6..-1 = +1..+6 EV; dual_iso.c isoless_recovery_iso_index). The quick
 * menu shows the effective ISO and writes a RELATIVE gap (REL1; absolute full stops only with Canon Auto ISO, where dual_iso cannot use a relative
 * value). dual_iso_set_recovery_iso() is not used: it works only while
 * dual ISO is already active (enabled_lv), i.e. not right after switching it on. */
#define QD_LO 72    /* ISO 100 */
#define QD_HI 120   /* ISO 6400 = Recovery ISO menu limit (absolute index 6) */
#define QD_NONE ((int)0x80000000)   /* menu script API: item not found (dual_iso.mo not loaded) */
static int qd_riso_get(void)   /* without dual_iso.mo crop_qm_diso is -1: no lookup (it would print "Menu not found" every 200 ms) */
{
    if (!&crop_qm_diso || crop_qm_diso(-1) < 0) return QD_NONE;
    return menu_get_value_from_script("Dual ISO", "Recovery ISO");
}
static int qd_rel_ev(int v) { return v < -6 ? v + 6 : v + 7; }   /* relative value => EV (-6..-1, +1..+6) */
static int qd_riso_eff(int v)   /* effective recovery ISO code, computed like dual_iso */
{
    if (v >= 0) return QD_LO + 8 * (v > 6 ? 6 : v);
    if (!lens_info.raw_iso) return QD_LO;   /* relative + Auto ISO => dual_iso falls back to ISO 100 */
    return QD_LO + 8 * COERCE(((int)lens_info.iso_analog_raw - QD_LO) / 8 + qd_rel_ev(v), 0, 8);   /* 5D3 LV up to ISO 25600 */
}
static int qd_riso_set(int c) { return menu_set_value_from_script("Dual ISO", "Recovery ISO", (COERCE(c, QD_LO, QD_HI) - QD_LO) / 8) == 1; }
/* NSI1 (All measured: Canon 1600 + Recovery 1600 ⇒ CMOS[0] 0x443, iso1 = iso2, dual +0 during REC):
 * „the same“ = analog full stop of the Canon ISO code (split_iso like ML lens.c: 1250 / 1600 / 2000 ⇒ 1600) equals the Recovery ISO, as in dual_iso
 * isoless_check („Both ISOs are identical“). Only an ABSOLUTE Recovery ISO can be the same (set in the ML menu; REL1 writes a relative gap). The Canon dial /
 * Canon menu cannot be blocked (Canon property, rule 4: no blocking in Canon GUI hooks) => RATE shows „Same ISO: Q setup“ instead. */
static int qd_same(int raw)
{
    if (!raw || !&crop_qm_diso || crop_qm_diso(-1) <= 0) return 0;
    const int v = qd_riso_get();
    if (v == QD_NONE || v < 0) return 0;
    unsigned a = 0; int dg = 0; split_iso(raw, &a, &dg);
    return (int)a == qd_riso_eff(v);
}
/* REL1: Recovery ISO from RATE = relative gap ±1..±6 EV to the Canon analog ISO (dual_iso menu -12..-1)
 * => it follows every later Canon ISO change, the two ISOs never become the same. Effective Recovery ISO kept within ISO 100 ... 12800 (MAX_ISO;
 * the LV table of dual_iso goes to 25600, dual_iso clamps there => at the very top the gap would shrink). */
static int qd_gap_val(int g) { return g > 0 ? g - 7 : g - 6; }   /* gap in EV (-6..-1, +1..+6) => menu value (inverse of qd_rel_ev) */
static int qd_gap_ok(int ca, int g) { return g && g >= -6 && g <= 6 && ca + 8 * g >= QD_LO && ca + 8 * g <= MAX_ISO; }
static int qm_riso_vis(void) { return &crop_qm_diso && crop_qm_diso(-1) > 0 && qd_riso_get() != QD_NONE; }   /* Recovery ISO row only while Dual ISO is on */
/* nearest full stop 100 ... 6400 (Auto => 100) */
static int qd_snap(int c) { c = c < QD_LO ? QD_LO : QD_LO + (c - QD_LO + 4) / 8 * 8; return c > QD_HI ? QD_HI : c; }
static void qd_iso(int c) { if ((int)lens_info.raw_iso != c) lens_set_rawiso(c); }
static void qd_riso_step(int d)   /* LEFT/RIGHT on Recovery ISO: REL1 = relative gap in EV (0 = the same ISO skipped, an absolute value becomes the gap);
                                 * Canon Auto ISO => absolute full stops as before */
{
    const int v = qd_riso_get();
    if (v == QD_NONE) return;
    const int ca = (int)lens_info.iso_analog_raw;
    if (lens_info.raw_iso && ca >= QD_LO) {
        int g = (qd_riso_eff(v) - ca) / 8 + d;
        if (!g) { g += d; qm_log("diso same ISO skipped"); }   /* NSI1 */
        if (!qd_gap_ok(ca, g)) return;   /* end of the range */
        if (menu_set_value_from_script("Dual ISO", "Recovery ISO", qd_gap_val(g)) == 1) { qm_cfg_dirty = 1; qm_cfg_t = (uint32_t)get_ms_clock(); }
        return; }
    const int e = qd_riso_eff(v), c = COERCE(e + 8 * d, QD_LO, QD_HI);
    if (v >= 0 && c == e) return;   /* end of the range */
    if (qd_riso_set(c)) { qm_cfg_dirty = 1; qm_cfg_t = (uint32_t)get_ms_clock(); }
}
/* Dual ISO setup (QS1: Q on the Dual ISO row while Dual ISO is on; SET on that row does nothing, so OFF stays OFF and changing
 * the mode does not ask for the ISOs again): 1/2 = choose the ISO for the highlights live (LEFT/RIGHT, full
 * stops 100 ... 6400), SET; 2/2 = the ISO for the shadows, SET => Canon ISO = the lower, Recovery ISO = the higher as a relative gap +n EV (REL1),
 * the Crop mood Dual ISO mode stays. While choosing, dual ISO is off, so the preview shows
 * what that one ISO does to the scene. Closing the menu (RATE, MENU, REC, ...) cancels: Canon ISO and the Dual ISO mode as
 * before, Recovery ISO unchanged. Task context only (props via lens_set_rawiso like the ISO row). */
static int qd_step = 0, qd_iso0 = 0, qd_k0 = 0, qd_iso1 = 0;
static uint32_t qd_msg_t = 0;   /* "Same ISO twice" shown for 2 s */
static void qd_start(void)
{
    const int k = &crop_qm_diso ? crop_qm_diso(-1) : -1;
    if (k <= 0 || qd_riso_get() == QD_NONE) return;   /* no dual_iso.mo, or Dual ISO OFF (setup only for Clean preview / Always dual) */
    qd_iso0 = (int)lens_info.raw_iso; qd_k0 = k; qd_msg_t = 0;
    if (k > 0) crop_qm_diso(0);
    qd_iso(qd_snap(qd_iso0));
    qd_step = 1; qm_dirty = 1;
    qm_log("diso setup start");
}
static void qd_cancel(void)
{
    if (!qd_step) return;
    qd_step = 0; qd_msg_t = 0;
    qd_iso(qd_iso0);
    if (qd_k0 > 0 && &crop_qm_diso) crop_qm_diso(qd_k0);
    qm_log("diso setup undone");
}
static void qd_step_iso(int d) { const int c = qd_snap((int)lens_info.raw_iso) + 8 * d; if (c >= QD_LO && c <= QD_HI) qd_iso(c); qd_msg_t = 0; }
static void qd_set(void)   /* SET during the setup */
{
    const int c = qd_snap((int)lens_info.raw_iso);
    if (qd_step == 1) {
        qd_iso1 = c; qd_step = 2; qd_msg_t = 0;
        qd_iso(c + 24 <= QD_HI ? c + 24 : c - 24);   /* the 2nd ISO starts 3 EV away (100 => 800) */
        qm_dirty = 1;
        return;
    }
    if (c == qd_iso1) { qd_msg_t = (uint32_t)get_ms_clock() | 1u; qm_dirty = 1; return; }
    const int lo = c < qd_iso1 ? c : qd_iso1, hi = c < qd_iso1 ? qd_iso1 : c;
    qd_step = 0; qd_msg_t = 0; qm_dirty = 1;
    /* REL1: gap (hi - lo) EV, 1..6 */
    if (menu_set_value_from_script("Dual ISO", "Recovery ISO", qd_gap_val((hi - lo) / 8)) != 1) {
        qd_iso(qd_iso0);
        if (qd_k0 > 0) crop_qm_diso(qd_k0);
        qm_log("diso setup error");
        return;
    }
    qd_iso(lo);
    crop_qm_diso(qd_k0);   /* qd_k0 > 0 (qd_start) */
    qm_cfg_dirty = 1; qm_cfg_t = (uint32_t)get_ms_clock(); qm_nchg[QI_DISO]++;
    qm_log("diso setup ok");
}
static void qm_lab_add(const char *s) { if (qm_ln < QL_MAX) { snprintf(qm_lab[qm_ln], sizeof(qm_lab[0]), "%s", s); qm_ln++; } }

/* value list = candidates ascending, the current value (with its own label) inserted at its place; an equal candidate does not add it twice */
static int qm_ins = 0, qm_curv = 0;
static void qm_lab_begin(int cur) { qm_ins = 0; qm_curv = cur; }
static void qm_lab_val(int v, const char *lab, const char *curlab)
{
    if (!qm_ins && v >= qm_curv) { qm_lact = qm_lsel = qm_ln; qm_lab_add(curlab); qm_ins = 1; if (v == qm_curv) return; }
    qm_lab_add(lab);
}
static void qm_lab_end(const char *curlab) { if (!qm_ins) { qm_lact = qm_lsel = qm_ln; qm_lab_add(curlab); qm_ins = 1; } }
/* LV overlays: state read via the menu script API (zebra_draw / focus_peaking are static in the core), written like the button shortcuts (kib_lv_toggle,
 * kib_global_draw_lv) */
static const char *const qm_ovl_ent[QI_N] = {
    [QI_ZEB] = "Zebras", [QI_PEAK] = "Focus Peak", [QI_FC] = "False color", [QI_HIST] = "Histogram", [QI_CROP] = "Cropmarks"
};
/* id for kib_lv_toggle (zebra.c; 4 = crop_enabled: ON bitmap, OFF default movie cropmarks) */
static const int qm_ovl_kib[QI_N] = { [QI_ZEB] = 1, [QI_PEAK] = 2, [QI_FC] = 3, [QI_CROP] = 4 };
static int qm_ovl_get(int it)   /* 1 ON, 0 OFF, -1 unknown */
{
    if (it == QI_GD) return (get_global_draw_setting() & 1) ? 1 : 0;
    if (it < 0 || it >= QI_N || !qm_ovl_ent[it]) return -1;
    const int v = menu_get_value_from_script("Overlay", qm_ovl_ent[it]);
    return v == (int)0x80000000 ? -1 : v ? 1 : 0;   /* INT_MIN = item not found */
}
/* task context only (never from a GUI hook); an overlay turned ON with GD OFF turns GD on in LV (like the button shortcuts) */
static void qm_ovl_toggle(int it)
{
    if (it == QI_GD) { const int p = kib_global_draw_lv(1); if (p & 1) kib_global_draw_lv(0);
    } else if (it == QI_HIST) {
        hist_draw = !hist_draw;
        if (hist_draw && !(get_global_draw_setting() & 1)) kib_global_draw_lv(1);
    } /* hist_draw (histogram.c, exported); RAW/YUV type unchanged */
    else if (qm_ovl_kib[it]) {
        const int on = kib_lv_toggle(qm_ovl_kib[it]);
        if (on == 1 && !(get_global_draw_setting() & 1)) kib_global_draw_lv(1);
    }
    redraw();   /* like the button shortcuts: removes stale overlay pixels; the Quick menu redraws after the erase check */
}

/* values of the selected item => qm_lab (current = qm_lact, unconfirmed = qm_lsel) */
static void qm_labels(void)
{
    char t[24];
    int ix[QL_MAX];
    qm_ln = 0; qm_lsel = -1; qm_lact = -1;
    switch (qm_item) {
    case QI_MODE: case QI_RES: case QI_AR: {
        if (qr_n <= 0 || qm_prow < 0 || qm_prow >= qr_n) { qm_lab_add("no crop_rec.mo"); return; }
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
    case QI_FR: {   /* choices for the unconfirmed Mode / Resolution / Aspect (crop_qm_fps) */
        if (!qm_api() || qm_prow < 0) { qm_lab_add("no crop_rec.mo"); return; }
        const int n = crop_qm_fps(qm_prow, -1);
        for (int k = 0; k < n; k++) { qm_fps_lab(crop_qm_fps(qm_prow, k), t, sizeof(t)); qm_lab_add(t); }
        qm_lact = (qm_prow == qm_arow) ? crop_qm_fpscur(qm_arow) : -1;
        qm_lsel = qm_pfk;
        return; }
    case QI_AV: {   /* the WHOLE list (a window of +-3 around the current value showed only 3 values at the end of the range) */
        const int a = lens_info.raw_aperture;
        if (!lens_info.lens_exists || !a) { qm_lact = qm_lsel = 0; qm_lab_add("--"); return; }   /* manual lens / no electronics: nothing changes */
        char cl[20]; snprintf(cl, sizeof(cl), "%s", lens_format_aperture(a));   /* lens_format_aperture returns a static buffer */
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
        qm_lab_begin(raw);   /* Auto (0) => first */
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
        qm_lab_begin(qm_wb_k());   /* Canon preset => placed at the temperature from which kelvin_toggle steps */
        for (int k = KELVIN_MIN; k <= KELVIN_MAX; k += (k < 7000 ? KELVIN_STEP : 5 * KELVIN_STEP)) { snprintf(t, sizeof(t), "%dK", k); qm_lab_val(k, t, cl); }
        qm_lab_end(cl);
        return; }
    case QI_RISO: {
        const int v = qd_riso_get();
        if (v == QD_NONE) { qm_lab_add("no dual_iso.mo"); return; }
        const int e = qd_riso_eff(v), r = qd_rel_ev(v);
        char cl[24];
        if (v >= 0) snprintf(cl, sizeof(cl), "ISO %d", raw2iso(e));
        else snprintf(cl, sizeof(cl), "ISO %d (%s%d EV)", raw2iso(e), r < 0 ? "-" : "+", r < 0 ? -r : r);   /* relative value */
        const int ca = (int)lens_info.iso_analog_raw;
        /* REL1: gaps in EV around the Canon analog ISO; the current value at its gap (absolute = its distance, 0 = the same ISO) */
        if (lens_info.raw_iso && ca >= QD_LO) {
            qm_lab_begin(v >= 0 ? (e - ca) / 8 : r);
            for (int g = -6; g <= 6; g++) if (qd_gap_ok(ca, g)) { snprintf(t, sizeof(t), "%s%d EV", g < 0 ? "-" : "+", g < 0 ? -g : g); qm_lab_val(g, t, cl); }
            qm_lab_end(cl);
            return; }
        qm_lab_begin(e);
        for (int c = QD_LO; c <= QD_HI; c += 8) { snprintf(t, sizeof(t), "%d", raw2iso(c)); qm_lab_val(c, t, cl); }
        qm_lab_end(cl);
        return; }
    case QI_DISO: {
        if (qd_step) {   /* setup: full stops, current Canon ISO = selected; in step 2 the 1st ISO keeps the white frame */
            const int c = qd_snap((int)lens_info.raw_iso);
            for (int i = QD_LO; i <= QD_HI; i += 8) {
                if (i == c) qm_lsel = qm_ln;
                if (i == (qd_step == 2 ? qd_iso1 : c)) qm_lact = qm_ln;
                snprintf(t, sizeof(t), "%d", raw2iso(i)); qm_lab_add(t);
            }
            return;
        }
        const int k = &crop_qm_diso ? crop_qm_diso(-1) : -1;
        if (k < 0) { qm_lab_add("no dual_iso.mo"); return; }
        for (int j = 0; j < QM_DISO_N; j++) qm_lab_add(qm_diso_lab[j]);
        qm_lact = qm_lsel = k;
        return; }
    case QI_BITS: {
        const int u = qm_bits_ui();
        if (u < 0 || !&crop_mood_bitset) { qm_lab_add("n/a"); return; }
        for (int j = 0; j < 5; j++) qm_lab_add(qm_bits_lab[j]);
        qm_lact = qm_lsel = u;
        return; }
    case QI_GD: case QI_ZEB: case QI_PEAK: case QI_FC: case QI_HIST: case QI_CROP: {   /* LV overlays OFF / ON */
        const int v = qm_ovl_get(qm_item);
        if (v < 0) { qm_lab_add("n/a"); return; }
        qm_lab_add("OFF"); qm_lab_add("ON");
        qm_lact = qm_lsel = v ? 1 : 0;
        return; }
    }
}

static void qm_icon(int i, int x, int y, int c)   /* icon from the QIC x QIC masks (bit 31 = leftmost pixel): one bmp_fill per run */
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
                                         /* LEFT arrow 8x15 (RIGHT mirrored) */
                                         ".#######", "..######", "...#####", "....####", ".....###", "......##", ".......#" };
static void qm_arrow(int x, int y, int right, int c)
{
    for (int r = 0; r < 15; r++)
        for (int k = 0; k < 8; k++)
            if (qm_arr[r][right ? 7 - k : k] == '#') {
                int e = k;
                while (e < 8 && qm_arr[r][right ? 7 - e : e] == '#') e++;
                bmp_fill(c, x + k, y + r, e - k, 1);
                k = e - 1;
            }
}
static void qm_frame(int c, int x, int y, int w, int h) { bmp_draw_rect(c, x, y, w, h); bmp_draw_rect(c, x + 1, y + 1, w - 2, h - 2); }   /* 2 px frame */

/* top value row from x0 (height rh); returns the x where drawing ended */
static int qm_row(int x0, int y0, int rh)
{
    const int fn = FONT(FONT_MED, COLOR_WHITE, COLOR_TRANSPARENT_BLACK), ty = y0 + (rh - (int)fontspec_height(fn)) / 2;
    int w[QL_MAX];
    for (int i = 0; i < qm_ln; i++) w[i] = bmp_string_width(fn, qm_lab[i]) + 2 * QM_PADX;
    int s = qm_lsel >= 0 ? qm_lsel : qm_lact >= 0 ? qm_lact : 0;
    if (s >= qm_ln) s = qm_ln - 1;
    const int xmax = qm_ox() + qm_w() - 2, avail = xmax - x0;
    /* window [f, l] around the selected value, growing alternately left / right (selected in the middle); at the end of the list it
     * grows on the other side => the row is always full and shows the same number of values (by text width) */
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
/* Bottom bar over the full width, y 480 - hb ... 479. The Canon bottom bar (strip below the image, ~y 443-480, shown for 3 s
 * after a change) may paint over it, so the Quick menu wins only while it is open (erase check => redraw at most once per 200 ms);
 * after closing, redraw(). With GD ON it sits above the ML lvinfo bottom bar (get_ml_bottombar_pos, default layout ~y 446, lens.c);
 * lvinfo redraws periodically, so overlapping it would make the two fight. */
static int qm_yb(int hb)
{
    int yb = (qm_hd() ? BMP_H_PLUS : 480) - hb;   /* on HDMI the bottom BMP edge (510) */
    if (get_global_draw()) { const int b = get_ml_bottombar_pos(); if (b > 240 && b < yb + hb) yb = b - hb - 2; }
    return yb;
}
static int qm_ncold = 1;   /* column cells including the corner (fit between the top row and the bottom bar) */
static int qm_rvd = 0;     /* Recovery ISO row visible at the last draw */
static void qm_erase(void)   /* erase our rectangles (only when no foreign cover / menu owns the BMP) */
{
    if (!qm_drawn) return;
    qm_drawn = 0;
    if (qm_covered() || gui_menu_shown()) return;
    BMP_LOCK(
        bmp_fill(COLOR_EMPTY, qm_oxd, qm_y0d, qm_xend - qm_oxd, qm_rhd);
        bmp_fill(COLOR_EMPTY, qm_oxd, qm_y0d + qm_rhd, qm_cw, qm_ybd - qm_y0d - qm_rhd);   /* column down to the bottom bar */
        bmp_fill(COLOR_EMPTY, qm_oxd, qm_ybd, qm_wd, qm_hbd);
    )
}
static int qm_any_pend(void) { return qm_pend(QI_MODE) || qm_pend(QI_RES) || qm_pend(QI_AR) || qm_pend(QI_FR); }
static void qm_draw_body(int y0, int s, int yb, int hb);
static void qm_draw(void)
{
    const int s = QM_CELL, hb = QM_CELL, y0 = qm_y0(), yb = qm_yb(hb);   /* bottom bar as high as an ML bar */
    /* The column cells below the corner are spread EVENLY over the whole height between the top row and the bottom bar, so no
     * half-empty last cell remains; count = rounded quotient / 32 (if one more item fits, cells are ~31 px), icon 28 + at least
     * 1 px margin; otherwise slightly larger cells. LCD GD OFF 13 + corner, GD ON 11 + corner, HDMI GD OFF 15 + corner.
     * With GD ON (ML bars) there are fewer cells; the rest is reachable by rotation. */
    const int avail = yb - y0 - s;
    int n = avail > 0 ? (avail + s / 2) / s : 0;
    if (n > 0 && avail / n < QIC + 2) n = avail / s;
    qm_rvd = qm_riso_vis();
    const int nv = QI_N - (qm_rvd ? 0 : 1);   /* visible items (Recovery ISO only with Dual ISO on) */
    if (n > nv - 1) n = nv - 1;
    const int nc = n + 1;
    qm_cw = s;
    /* GD switched on / off / HDMI => drawn elsewhere */
    if (qm_drawn && (y0 != qm_y0d || s != qm_rhd || yb != qm_ybd || nc != qm_ncold || qm_ox() != qm_oxd || qm_w() != qm_wd)) qm_erase();
    qm_ncold = nc;
    qm_labels();
    BMP_LOCK( qm_draw_body(y0, s, yb, hb); )
    qm_y0d = y0; qm_rhd = s; qm_ybd = yb; qm_hbd = hb; qm_oxd = qm_ox(); qm_wd = qm_w(); qm_drawn = 1; qm_dirty = 0; qm_ndraw++;
    qm_spx[0] = qm_oxd + 1; qm_spy[0] = y0 + 1; qm_spc[0] = COLOR_BLUE;
    qm_spx[2] = qm_oxd + 2; qm_spy[2] = yb; qm_spc[2] = COLOR_GRAY(30);
}
static void qm_draw_body(int y0, int s, int yb, int hb)   /* under BMP_LOCK (qm_draw) */
{
    const int io = (s - QIC) / 2, ox = qm_ox(), w = qm_w();
    bmp_fill(COLOR_BLUE, ox, y0, s, s);   /* corner = selected item (selection colour of the ML menu) */
    qm_icon(qm_item, ox + io, y0 + io, qm_pend(qm_item) ? COLOR_YELLOW : COLOR_WHITE);
    const int n = qm_ncold - 1, avail = yb - y0 - s;   /* n cells spread evenly over avail (remainder 1 px each into the first cells) */
    int it = qm_item;
    for (int j = 1; j <= n; j++) { /* column: icons only, rotating (DOWN moves the next item into the corner); hidden rows skipped */
        do it = (it + 1) % QI_N; while (it == QI_RISO && !qm_rvd);
        const int y = y0 + s + avail * (j - 1) / n, h = y0 + s + avail * j / n - y;
        bmp_fill(COLOR_TRANSPARENT_BLACK, ox, y, s, h);
        if (j > 1) bmp_fill(COLOR_GRAY(30), ox + 3, y, s - 6, 1);   /* separator */
        qm_icon(it, ox + io, y + (h - QIC) / 2, qm_pend(it) ? COLOR_YELLOW : COLOR_GRAY(80));
    }
    if (n == 0 && avail > 0) bmp_fill(COLOR_TRANSPARENT_BLACK, ox, y0 + s, s, avail);   /* column down to the bottom even without further cells */
    bmp_fill(COLOR_TRANSPARENT_BLACK, ox + s, y0, QM_GAP, s);
    const int xe = qm_row(ox + s + QM_GAP, y0, s);
    if (qm_drawn && xe < qm_xend) bmp_fill(COLOR_EMPTY, xe, y0, qm_xend - xe, s);   /* row shorter than last time */
    qm_xend = xe;
    /* bottom bar: name of the selected item on the left, controls on the right only when needed (arrows with more values, yellow "SET apply" for an unconfirmed
     * Mode/Res/Aspect) */
    bmp_fill(COLOR_TRANSPARENT_BLACK, ox, yb, w, hb);
    bmp_fill(COLOR_GRAY(30), ox, yb, w, 1);
    const int fy = yb + (hb - (int)fontspec_height(FONT(FONT_MED, COLOR_WHITE, COLOR_TRANSPARENT_BLACK))) / 2;   /* text vertically centred in the bar */
    const int qds = qd_step && qm_item == QI_DISO, qdm = qds && qd_msg_t;
    const char *nm = qdm            ? "Same ISO twice - choose another"
                     : !qds         ? qi_name[qm_item]
                     : qd_step == 1 ? "Dual ISO 1/2: ISO for highlights"
                                    : "Dual ISO 2/2: ISO for shadows";
    bmp_printf(FONT(FONT_MED, qm_pend(qm_item) || qdm ? COLOR_YELLOW : COLOR_WHITE, COLOR_TRANSPARENT_BLACK), ox + 8, fy, "%s", nm);
    if (qm_item <= QI_FR && qm_api() && qm_prow >= 0) {   /* resulting recording format of the (unconfirmed) combination, bottom centre */
        /* rw/rh, not w: a local w would shadow the menu width (text of wide resolutions ended up shifted right / wrapped) */
        int rw = 0, rh = 0, sq = 1; char ft[12], ct[48];
        const int f = crop_qm_dims(qm_prow, qm_pfk, &rw, &rh, &sq);
        qm_fps_lab(f, ft, sizeof(ft));
        if (sq > 1) snprintf(ct, sizeof(ct), "%dx%d -> %dx%d  %s", rw, rh, rw * sq, rh, ft); else snprintf(ct, sizeof(ct), "%dx%d  %s", rw, rh, ft);
        const int fc = FONT(FONT_MED, qm_any_pend() ? COLOR_YELLOW : COLOR_WHITE, COLOR_TRANSPARENT_BLACK);
        bmp_printf(fc, ox + w / 2 - bmp_string_width(fc, ct) / 2, fy, "%s", ct);
    }
    int x = ox + w - 8;
    /* NSI1 */
    const char *sh = qds                                 ? (qd_step == 1 ? "SET next" : "SET apply")
                     : qm_any_pend()                     ? "SET apply"
                     : (qm_item == QI_DISO && qm_qsetup) ? (qm_same ? "Same ISO: Q setup" : "Q setup")
                                                         : 0;
    if (sh) {
        const int f =
            FONT(FONT_MED, qds || qm_any_pend() || (qm_item == QI_DISO && qm_qsetup && qm_same) ? COLOR_YELLOW : COLOR_WHITE, COLOR_TRANSPARENT_BLACK);
        x -= bmp_string_width(f, sh);
        bmp_printf(f, x, fy, "%s", sh);
        x -= 18;
    }
    if (qm_ln > 1) {
        const int ay = yb + (hb - 15) / 2;
        qm_arrow(x - 8, ay, 1, COLOR_WHITE);
        qm_arrow(x - 28, ay, 0, COLOR_WHITE);
    }
}
static int qm_erased(void)   /* probe pixels (blue corner, value frame, grey edge of the bottom bar -- cropmarks only overwrite 0 / 0x14 / 0x03) */
{
    for (int k = 0; k < 3; k++) if (qm_spc[k] >= 0 && bmp_getpixel(qm_spx[k], qm_spy[k]) != qm_spc[k]) return 1;
    return 0;
}
static uint32_t qm_sig(void)   /* change => redraw (Canon wheel, another task, GD) */
{
    uint32_t h = (uint32_t)qm_y0() * 512u + (uint32_t)qm_yb(qm_hbd ? qm_hbd : 27);
    h = h * 31u + (uint32_t)lens_info.raw_iso; h = h * 31u + (uint32_t)lens_info.raw_shutter; h = h * 31u + (uint32_t)lens_info.raw_aperture;
    h = h * 31u + (uint32_t)lens_info.kelvin; h = h * 31u + (uint32_t)lens_info.wb_mode;
    h = h * 31u + (uint32_t)(qm_api() ? crop_qm_get() : -1);
    h = h * 31u + (uint32_t)(&crop_qm_diso ? crop_qm_diso(-1) : -1);
    h = h * 31u + (uint32_t)qd_riso_get();   /* Recovery ISO changed in the ML menu */
    h = h * 31u + (uint32_t)qm_bits_ui();
    for (int it = QI_GD; it <= QI_CROP; it++) h = h * 3u + (uint32_t)(qm_ovl_get(it) + 1);   /* overlays changed elsewhere (ML menu, button shortcuts) */
    if (qm_item == QI_TV) h = h * 31u + (uint32_t)get_current_shutter_reciprocal_x1000();
    return h;
}
static void qm_close(int why, int redraw_after)
{
    if (!qm_open) return;
    qd_cancel();   /* Dual ISO setup not finished => Canon ISO and Dual ISO mode as before */
    qm_open = 0; qm_want = 0; qm_lost_t = 0; qm_close_t = (uint32_t)get_ms_clock() | 1u;
    if ((unsigned)why < QC_N) qm_nclose[why]++;
    if (why == QC_MODE && qm_last_ret > 0) qm_drawn = 0;   /* LV restart: "Applying" (cm_ov_stop) has already cleared the BMP */
    else {
        const int was = qm_drawn;
        qm_erase();
        /* cropmarks / lvinfo under the column come back (like the button-shortcut toast) */
        if (was && redraw_after && !RECORDING && !gui_menu_shown()) redraw();
    }
    qm_log(why == QC_RATE   ? "closed rate"
           : why == QC_MENU ? "closed menu"
           : why == QC_PLAY ? "closed play"
           : why == QC_Q    ? "closed q"
           : why == QC_INFO ? "closed info"
           : why == QC_REC  ? "closed rec"
           : why == QC_LOST ? "closed lost"
           : why == QC_MODE ? "closed mode"
                            : "closed cfg");
}
static void qm_try_open(void)
{
    if (!lv || RECORDING || gui_menu_shown() || !is_movie_mode() || !liveview_display_idle()) { qm_want = 0; qm_nrej++; return; }
    qm_open = 1; qm_nopen++; qm_dirty = 1; qm_drawn = 0; qm_lost_t = 0; qm_chk_t = 0; qm_cov = 0; qd_step = 0;
    if (qm_item == QI_RISO && !qm_riso_vis()) qm_item = QI_ISO;
    qm_rows();
    qm_arow = qm_api() ? crop_qm_get() : -1;
    qm_prow = qm_arow >= 0 ? qm_arow : (qm_api() ? crop_qm_modrow(1) : -1);   /* Crop mood OFF => offer the saved 1x3 */
    if (qm_prow >= qr_n) qm_prow = qr_n ? 0 : -1;
    if (qm_prow >= 0) snprintf(qm_want_ar, sizeof(qm_want_ar), "%s", qr_ar[qm_prow]);
    qm_fps_want = 0; qm_pfk_fix();
    qm_sig_last = qm_sig();
}
static void qm_pick2(int d);
static void qm_pick(int d)   /* wrapper: after a row change recompute the unconfirmed Frame rate choice */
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
static void qm_pick2(int d)   /* LEFT/RIGHT on Mode / Resolution / Aspect: selection only (yellow), config and LV unchanged until SET */
{
    if (qm_prow < 0 || qm_prow >= qr_n) return;
    int ix[QL_MAX], n, k;
    const int pm = qr_m[qm_prow];
    if (qm_item == QI_MODE) {
        int cur = 0; for (int j = 0; j < 3; j++) if (qm_modes[j] == pm) cur = j;
        for (int t = 1; t <= 3; t++) {
            const int m = qm_modes[(cur + d * t + 9) % 3];
            if (!qm_mode_ok(m)) continue;
            const int r = (m == (qm_arow >= 0 ? qr_m[qm_arow] : -1)) ? qm_arow : crop_qm_modrow(m);   /* like the menu: each mode keeps its own preset */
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
static void qm_value(int d)   /* LEFT/RIGHT: Mode/Res/Aspect only select, the rest applies at once (props only here in the task, never in the GUI hook) */
{
    if (qd_step) { if (qm_item == QI_DISO) qd_step_iso(d); qm_dirty = 1; return; }   /* Dual ISO setup: Canon ISO in full stops */
    switch (qm_item) {
        case QI_MODE: case QI_RES: case QI_AR: case QI_FR: qm_pick(d); break;
        case QI_AV:   aperture_toggle((void*)-1, d); break;   /* returns at once without an electronic lens (lens_exists / raw_aperture 0) */
        case QI_TV:   shutter_toggle((void*)-1, d); break;
        case QI_ISO:  qm_iso_step(d); break;
        case QI_RISO: qd_riso_step(d); break;
        case QI_WB:   kelvin_toggle((void*)-1, d); break;
        case QI_DISO: {
            const int k = &crop_qm_diso ? crop_qm_diso(-1) : -1;
            if (k >= 0) {
                crop_qm_diso((k + d + QM_DISO_N) % QM_DISO_N);
                qm_cfg_dirty = 1;
                qm_cfg_t = (uint32_t)get_ms_clock();
            }
            break;
        }
        case QI_BITS: {
            const int u = qm_bits_ui();
            if (u >= 0 && &crop_mood_bitset) {
                crop_mood_bitset(qm_b_ui2cfg[(u + d + 5) % 5]);
                qm_cfg_dirty = 1;
                qm_cfg_t = (uint32_t)get_ms_clock();
            }
            break;
        }
        /* saved to magic.cfg */
        case QI_GD:
        case QI_ZEB:
        case QI_PEAK:
        case QI_FC:
        case QI_HIST:
        case QI_CROP:
            if (qm_ovl_get(qm_item) >= 0) {
                qm_ovl_toggle(qm_item);
                qm_cfg_dirty = 1;
                qm_cfg_t = (uint32_t)get_ms_clock();
            }
            break;
    }
    qm_nchg[qm_item]++; qm_dirty = 1;
}
static void qm_apply(void)   /* SET: unconfirmed Mode/Resolution/Aspect => crop_rec ("Applying" overlay, 1 LV restart), then close; otherwise nothing */
{
    if (!qm_api() || qm_prow < 0) return;
    qm_arow = crop_qm_get();
    if (qm_prow == qm_arow && !qm_pend(QI_FR)) { qm_nset0++; return; }
    qm_nset++;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    const int r = crop_qm_set2(qm_prow, qm_pfk);   /* row + Frame rate in one restart */
    qm_last_row = qm_prow; qm_last_ret = r; qm_last_ms = (int)((uint32_t)get_ms_clock() - t0);
    if (r > 0) qm_napply++; else if (r == 0) qm_napply0++; else qm_napplyerr++;
    if (r >= 0) { qm_cfg_dirty = 1; qm_cfg_t = (uint32_t)get_ms_clock(); }   /* Crop mood + mlv_lite config changed => save (ui_qm_cfg_tick) */
    /* health check = log line only (kit) */
    /* "Applying" cleared the BMP (cm_ov_stop + redraw) */
    if (r > 0) { if (ui_dl) { qm_hchk_t = (uint32_t)get_ms_clock() | 1u; qm_hchk2_t = qm_hchk_t; } qm_close(QC_MODE, 0); }
    else if (r == 0) qm_close(QC_MODE, 1);                                             /* no restart (mlv_lite options only): erase + redraw */
    else { qm_dirty = 1; qm_log("mode n/a"); }
}
static void qm_do(int k)
{
    switch (k) {
        case QK_RATE:  if (!qm_open) qm_try_open(); else qm_close(QC_RATE, 1); break;
        case QK_MENU:  qm_close(QC_MENU, 0); break;
        case QK_PLAY:  qm_close(QC_PLAY, 0); break;
        case QK_Q:     qm_close(QC_Q, 0); break;
        case QK_INFO:  qm_close(QC_INFO, 0); break;
        case QK_UP:
            if (qm_open && !qd_step) {
                const int rv = qm_riso_vis();
                do qm_item = (qm_item + QI_N - 1) % QI_N;
                while (qm_item == QI_RISO && !rv);
                qm_dirty = 1;
            }
            break;
        case QK_DOWN:
            if (qm_open && !qd_step) {
                const int rv = qm_riso_vis();
                do qm_item = (qm_item + 1) % QI_N;
                while (qm_item == QI_RISO && !rv);
                qm_dirty = 1;
            }
            break;
        case QK_LEFT:  if (qm_open) qm_value(-1); break;
        case QK_RIGHT: if (qm_open) qm_value(1); break;
        case QK_SET:   if (!qm_open) break;
                       if (qd_step) qd_set();
                       else qm_apply();   /* QS1: SET on the Dual ISO row = nothing (the value applies on LEFT/RIGHT) */
                       break;
        case QK_QSET:  if (qm_open && !qd_step && qm_item == QI_DISO) qd_start(); break;
    }
}
/* Why the Quick menu saves the config itself: at the first power-switch event lvfix sets config_autosave = 0, so
 * config_save_at_shutdown (config.c, called by ml_shutdown in tasks.c on PROP_TERMINATE_SHUT_REQ) saves nothing (on purpose:
 * file I/O during SHUT_REQ leaves the card LED on and hangs the camera). Module config (crop.cm_*, crop.bitdepth, crop.diso_*,
 * isoless.hdr, raw.res_x / raw.aspect.ratio of mlv_lite) is therefore saved ONLY by menu_task after the ML menu closes, when
 * menu_entry_select has set config_dirty (menu.c: config_autosave && config_dirty && NOT_RECORDING && !ml_shutdown_requested
 * => config_save()). Changes made from the Quick menu bypass the ML menu, config_dirty stays 0 and they were never saved
 * (observed: 4.1K chosen here came back as 5.7K after a power cycle). Fix: after a config change call the same config_save()
 * (config_dirty is static in menu.c) under the same conditions + lvfix fio_ok + not after the power switch, 1.5 s after the
 * last change and only with both the Quick menu and the ML menu closed. Canon props (ISO, shutter, aperture, WB) are saved by Canon. */
/* export (crop_rec weak): the user's Canon size to return to was stored after menu_task had saved */
void ui_cfg_save_req(void) { qm_cfg_t = (uint32_t)get_ms_clock(); qm_cfg_dirty = 1; }
volatile int ui_cfg_hold = 0;   /* lvtest (weak): 1 = no saving while a test runs with its own choices (the user's come back at its end) */
static void ui_qm_cfg_tick(uint32_t now)
{
    if (!qm_cfg_dirty || qm_open || ui_cfg_hold || now - qm_cfg_t < 1500u) return;
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!config_autosave || RECORDING || gui_menu_shown() || power_off_started() || (lf && !lf->fio_ok())) {
        qm_nsave_skip++; qm_cfg_t = now; return;       /* retry in 1.5 s (after REC; after the ML menu closes, menu_task saves by itself) */
    }
    const uint32_t t0 = (uint32_t)get_ms_clock();
    config_save();
    qm_cfg_dirty = 0; qm_nsave++; qm_save_ms = (int)((uint32_t)get_ms_clock() - t0);
    qm_log("config saved");
}
/* rb_tick (CBR_SHOOT_TASK; not called after the power switch). on = Quick menu option. */
/* State line for the core crash log (debug.c save_crash_log reads ml_crash_trace): on an error the release writes the crash
 * log plus this one line. Prepared in advance in the ui task (once per 2 s, also during REC -- RAM only, no card write); two
 * buffers used alternately, so the core always reads a complete line. */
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
    qm_trace_tick(now);
    while (qm_qr != qm_qw) { const int k = qm_q[qm_qr & 15u]; qm_qr = qm_qr + 1; qm_do(k); }
    qm_qsetup = qm_open && !qd_step && qm_item == QI_DISO && &crop_qm_diso && crop_qm_diso(-1) > 0;   /* QS1: for the hook (Q) and the hint */
    qm_same = qm_qsetup && qd_same((int)lens_info.raw_iso);   /* NSI1: hint only (menu open on the Dual ISO row) */
    if (qm_hchk_t && now - qm_hchk_t >= 3000u) { qm_hchk_t = 0; qm_log("health 3 s after apply"); }
    if (qm_hchk2_t && now - qm_hchk2_t >= 8000u) { qm_hchk2_t = 0; qm_log("health 8 s after apply"); }
    ui_qm_cfg_tick(now);
    if (!qm_open) return;
    if (!on) { qm_close(QC_CFG, 1); return; }
    if (RECORDING) { qm_close(QC_REC, 0); return; }
    if (!lv || gui_menu_shown() || !is_movie_mode()) { qm_close(QC_LOST, 0); return; }
    if (!liveview_display_idle()) { if (!qm_lost_t) qm_lost_t = now | 1u; else if (now - qm_lost_t >= 400u) { qm_close(QC_LOST, 0); return; } }
    else qm_lost_t = 0;
    if (qm_covered()) { if (!qm_cov) { qm_cov = 1; qm_ncov++; } qm_drawn = 0; return; }   /* the cover erases the BMP itself; draw everything again after it */
    if (qm_cov) { qm_cov = 0; qm_dirty = 1; }
    if (!qm_drawn) qm_dirty = 1;
    /* the core erased Canon's focus box = also our white pixels around it */
    if (&canon_gui_hold_c[0]) { static uint32_t er = 0; const uint32_t e = canon_gui_hold_c[3]; if (e != er) { er = e; qm_dirty = 1; } }
    if (!qm_dirty && now - qm_chk_t >= 200u) {
        qm_chk_t = now;
        const uint32_t s = qm_sig();
        if (s != qm_sig_last) qm_dirty = 1;
        else if (qm_erased()) { qm_nerase++; qm_dirty = 1; }
    }
    if (qm_item == QI_RISO && !qm_riso_vis()) { qm_item = QI_ISO; qm_dirty = 1; }   /* Dual ISO switched off elsewhere */
    if (qd_msg_t && now - qd_msg_t >= 2000u) { qd_msg_t = 0; qm_dirty = 1; }
    if (qm_dirty) { qm_sig_last = qm_sig(); qm_draw(); }
}
int ui_qm_items(void) { return QI_N; }
int ui_qm_presets(void) { return qm_mn() > 0 ? qm_mn() : -1; }

static void qm_log(const char *what)
{
    /* the "qm1" line of UI.TXT is formatted and written by the debug kit (ui_dlog.h); no work without the kit */
    struct ui_dlog *const d = ui_dl;
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (!d || !lf || !d->ready()) return;
    const int fon = lf->fire_on(), hl = lf->healthy();
    d->log(UI_DL_QM1, UI_BUILD, what, QI_N, qm_mn(), qm_nopen, (int)qm_nrej, (int)qm_nkey, (int)qm_nqdrop, qm_nclose[QC_RATE], qm_nclose[QC_MENU],
        qm_nclose[QC_PLAY], qm_nclose[QC_Q], qm_nclose[QC_INFO], qm_nclose[QC_REC], qm_nclose[QC_LOST], qm_nclose[QC_MODE], qm_nclose[QC_CFG], qm_nchg[QI_MODE],
        qm_nchg[QI_RES], qm_nchg[QI_AR], qm_nchg[QI_FR], qm_nchg[QI_AV], qm_nchg[QI_TV], qm_nchg[QI_ISO], qm_nchg[QI_WB], qm_nchg[QI_DISO], qm_nchg[QI_BITS],
        qm_nchg[QI_GD], qm_nchg[QI_ZEB], qm_nchg[QI_PEAK], qm_nchg[QI_FC], qm_nchg[QI_HIST], qm_nchg[QI_CROP], qm_nset, qm_nset0, qm_napply, qm_napply0,
        qm_napplyerr, qm_last_row, qm_last_ret, qm_last_ms, &crop_qm_info ? crop_qm_info(0) : -1, &crop_qm_info ? crop_qm_info(1) : -1, qm_nsave, qm_save_ms,
        qm_nsave_skip, qm_cfg_dirty, config_autosave, qm_ndraw, qm_nerase, qm_ncov, qm_item, qm_api() ? crop_qm_get() : -2, qm_prow, qm_pfk,
        (int)lens_info.raw_aperture, (int)lens_info.raw_iso, (int)lens_info.raw_shutter, (int)lens_info.kelvin, (int)lens_info.wb_mode,
        &crop_qm_diso ? crop_qm_diso(-1) : -2, qm_bits_ui(), fon, hl, (int)lv_dispsize, (int)get_ms_clock());
}
