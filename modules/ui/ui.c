/*
 * ui - live view UI tweaks for the 5D Mark III 1.2.3. Standalone module (does not depend on lvfix or lvplay;
 * uses their exports only through weak symbols). Work runs in the CBR_SHOOT_TASK tick (rb_tick); the raw key hook
 * only sets a request flag and returns.
 *
 * Canon 16:9 bars (Display > Canon screen > "16:9 bars"): Canon draws them with the LiveViewBackground dialog (handle MEM(0x3789C)):
 * frames 0x19-0x1C (black, palette 0x02) and 4 px lines 0x1D-0x20 (grey, palette 0x2D). The only code that SHOWS them is
 * SubMovieAspect 0xFF65AC38 (single caller: bl at 0xFF65B738 in the master 0xFF65B300; the function only sets DlgItem
 * visible 1/0, moves/resizes and flushes). Entry of 0xFF65AC38 patched to `bx lr` (1 cache slot, index 0x420) => the items
 * stay hidden (they are created hidden; during the first ~4 s of LV there are no bars). Works with Global Draw ON and OFF,
 * zero per-frame cost, no task. If Canon already laid the bars out before the module loaded (master cache 0x37898+0x14 != 0),
 * the 8 items are hidden once, the same way Canon does it in its HDMI branch (0xFF359328(dlg, item, 0) + flush 0xFF453EF8).
 *
 * Canon bottom bar (Display > Canon screen > "Bottom bar") in clean display (LvInfoType 3/5, INFO button): all 11 setters of the bottom bar and
 * the OLC blinking go through the visibility gate FUN_ff633970; for type 3/5 it calls `bl 0xFF4BCE54` at 0xFF633AF0 = visible
 * when the OLC state (0x2E6E4+0x3F) is one of {2,4,7,8} (half-shutter / `*` / AF-ON presumably = state 2) OR the 3 s timer after
 * a dial turn runs (+0x60 != 0, Judge 0xFF4B7584). Menu choices:
 *   Canon     = no patch;
 *   On change = `bl 0xFF4B7584` (EBFA0EA3): Judge(type) returns 2 only while the timer runs and the OLC state != 2 => dial
 *               shows the bar for 3 s, half-shutter / `*` / AF-ON show nothing (limitation: while the metering timer after
 *               half-shutter runs, the dial shows nothing either - Judge excludes state 2);
 *   Never     = `mov r0,#0` (E3A00000) => never in type 3/5.
 * One address => 1 patch slot only when not Canon; cache index 0x2E0 (free; inside FUN_ff4bce54 indices 0x640 and 0x660 are
 * used by mlv_lite and sd_uhs). Other INFO types, Q, top dialogs, AF frame and level gauge are unchanged. No hook, nothing per
 * frame; takes effect at the next redraw (refresh 50 ms; during REC with mlv_lite 8192 ms). Instruction words checked in ROM.
 * Do not patch Judge to always 0 at 0xFF4B759C (the dial then never shows the bar) or hide the whole DlgLiveView window
 * (Q and INFO screens become invisible).
 *
 * Quick menu: RATE in movie LV opens the quick menu (qmenu.c - Mode / Resolution / Aspect / Aperture / Shutter / ISO / WB /
 * Dual ISO / Bit depth); Prefs -> Button shortcuts -> RATE in LiveView = Quick menu (default) / Canon. The key_raw hook only
 * queues the code for ui_qm_key; the work runs in rb_tick (ui_qm_tick).
 *
 * Note: ML snprintf supports only %d %x %08x %s.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <config.h>
#include <patch.h>
#include <mem.h>
#include <bmp.h>
#include <property.h>
#include <propvalues.h>
#include <tasks.h>
#include <lens.h>                /* lens_info (exposure signature) */
#include <fps.h>
#include "ui_dlog.h"         /* debug kit: UI.TXT lines */
#define UI_DIAG_IMPL
#include "ui_diag.h"          /* debug kit: telemetry (ui_get_diag) */
struct ui_dlog *ui_dl = 0;    /* set by lvdbg; 0 = release (no log) */

#ifndef UI_BUILD
#define UI_BUILD "dev"
#endif

#define CB_FN       0xFF65AC38u   /* SubMovieAspect: lays out and shows frames/lines */
#define CB_FN_ORIG  0xE92D4FFFu   /* push {r0-r11,lr} */
#define CB_BXLR     0xE12FFF1Eu
#define CB_DLG      0x0003789Cu   /* MEM = handle of the LiveViewBackground dialog (0 = none) */
#define CB_LAID     0x000378ACu   /* 0x37898+0x14: master cache (!= 0 = laid out) */
#define CB_SHOW     0xFF359328u   /* (dlg, item, on) = DlgItem prop 1 */
#define CB_FLUSH    0xFF453EF8u   /* (dlg) = flush dirty rectangles */

static CONFIG_INT("ui.cbars", cb_hide, 1);   /* 1 = Canon 16:9 bars hidden, 0 = Canon */
/* External output (HDMI): a thin light purple rectangle anchored top-left / vertical lines at HDMI x 150 and 1770
 * = LiveViewBackground lines 0x1D-0x20 (4 px, palette 0x2D). The master 0xFF65B300 calls either SubMovieAspect 0xFF65AC38
 * (patched above) OR, via 0xFF65C9EC, the multi-aspect branch 0xFF65A3A0, which shows the lines too (ROM scan of the
 * SHOW/MOVE/RESIZE calls). On HDMI the dialog is 960x540 from the BMP origin (0xFF659F04), so the right/bottom line of the
 * 720x480 area lands at HDMI x 1440 / y 960, of the 1620x1080 @150 area at vertical HDMI 142..150 and 1770..1778 (measured).
 * On the external output the master is patched instead (1 slot instead of SubMovieAspect; the cache 0x37898+0x14.. is read
 * only by the dialog code); LCD unchanged (bit-identical). External output = lvfix_ext (HPD) or hdmi_code >= 5, checked once
 * per power-on (the cable changes only with the camera off). */
#define CB_MASTER      0xFF65B300u   /* bars/lines master: VramArea + VisibleArea => 0xFF65AC38 or 0xFF65A3A0 */
#define CB_MASTER_ORIG 0xE92D4FF0u   /* push {r4-r11,lr} */
extern volatile uint32_t __attribute__((weak)) lvfix_ext;   /* lvfix: != 0 = external output (HPD HDMI / AV) */
static uint32_t cb_at = CB_FN;                /* where the patch is (CB_FN on LCD, CB_MASTER on external output) */
static int cb_ext = 0, cb_mfail = 0;         /* external output seen (until power off) / master patch failed (fallback SubMovieAspect) */

#define HS_ADDR     0xFF633AF0u   /* gate FUN_ff633970, type 3/5: bl 0xFF4BCE54 */
#define HS_ORIG     0xEBFA24D7u   /* bl 0xFF4BCE54 (OLC state in {2,4,7,8} || +0x60) */
static const uint32_t hs_new[3] = { 0, 0xEBFA0EA3u /* bl Judge 0xFF4B7584 */, 0xE3A00000u /* mov r0,#0 */ };
#define LI_DLG      0x0003326Cu   /* MEM = handle of the DlgLiveView dialog (0 = none) - log only */
#define LI_DISP     (0x00033268u + 0x74u)   /* state Disp (1) / Undisp (0) - log only */
static CONFIG_INT("ui.bbar", hs_mode, 2);    /* 0 Canon, 1 On change, 2 Never (default); old key ui.lvinfo3 is no longer read */
static int hs_ret = -99, hs_cur = 0;         /* patch_instruction result (0 = active) + mode applied now */
static uint32_t li_win_vis(void) { uint32_t d = MEM(LI_DLG); return d ? MEM(MEM(d + 4u) + 4u) : 0xFFu; }
static int cb_ret = -99;                     /* patch_instruction result (0 = active) */

static int cb_hid = 0;
                       /* how many times we hid already shown items */

/* REC brightness: the LCD gets brighter during REC. LCD backlight = PROP_LCD_BRIGHTNESS 1..7 (same as the Canon menu
 * "LCD brightness"; core set_backlight_level / backlight_level, as ML powersave "dim"). Tick CBR_SHOOT_TASK: 0.7 s after REC
 * starts raise it (+1 / +2 / 7), 1 s after REC ends restore it; no write from a GUI/prop hook, nothing after the power switch.
 * Only with manual brightness (PROP_LCD_BRIGHTNESS_MODE 1; in Auto ML cannot restore it, see powersave.c). The setting
 * persists in Canon => powering off during REC (the restore cannot run) would leave it raised => the user level is kept in
 * the config (ui.rb_user, saved by ML when the menu closes) and >= 8 s after start, outside REC, it is restored when
 * backlight_level == the raised value derived from rb_user and != rb_user. */
static CONFIG_INT("ui.recbright", rb_mode, 0);   /* 0 OFF, 1 +1, 2 +2, 3 Max (7) */
static CONFIG_INT("ui.rb_user", rb_user, 0);     /* last user level outside REC (0 = unknown) */
extern int backlight_level;
extern void set_backlight_level(int level);
#include "../lvfix/pwr_ev.h"
/* A module PROP_HANDLER on the 5D3 does not get the initial value (module.c prop_update_registration does not re-register
 * the Canon slave without CONFIG_UNREGISTER_PROP); measured: lcdmode always -1, the brightness never raised. So the brightness
 * mode comes from the core (powersave.c lcd_brightness_mode, set at start and on every change). Without the export (older
 * core) -1 = unknown => only a menu warning. */
extern volatile uint32_t __attribute__((weak)) lcd_brightness_mode;
static int rb_lcdmode(void) { return &lcd_brightness_mode ? (int)lcd_brightness_mode : -1; }   /* 0 auto, 1 manual, -1 unknown */
static int rb_on = 0, rb_lvl = 0, rb_boot = 0;   /* raised by us / level before raising / post-start check done */
static int rb_up = 0, rb_down = 0, rb_fix = 0;   /* counters: raises, restores after REC, restore after start */
static int rb_tgt(int lvl) { return rb_mode >= 3 ? 7 : (lvl + rb_mode > 7 ? 7 : lvl + rb_mode); }
static void key_step(uint32_t now);
static CONFIG_INT("ui.rateqm", qm_btn, 0);       /* 0 = Quick menu (default), 1 = Canon (RATE as before: core arrow shortcuts) */
extern int ui_qm_key(int p, int on);             /* qmenu.c */
extern void ui_qm_tick(uint32_t now, int on);
extern int ui_qm_items(void);
extern int ui_sh_next(int c, int d);            /* next / previous Canon shutter code */
extern int ui_sh180(void);                      /* Canon shutter code closest to 180 degrees at the current frame rate */
extern int ui_qm_presets(void);
extern int ui_qm_busy(uint32_t now);             /* quick menu running or closed < 500 ms ago => no button action */
extern int crop_qm_info(int cfg) __attribute__((weak));
static void sh_step(uint32_t now); static void cb_apply(void); static int cb_ext_now(void); static void ui_log(const char *what);   /* called from rb_tick */
static void cb_relaid_tick(uint32_t now);
static void bz_tick(uint32_t now);   /* Half-shutter Zoom: no Canon "BUSY" (defined after the half-shutter config) */
static int cb_det_n, cb_det_hide, cb_det_miss;   /* defined at cb_relaid_tick */
static unsigned int rb_tick(unsigned int ctx)
{
    if (power_off_started()) return CBR_RET_CONTINUE;
    bz_tick((uint32_t)get_ms_clock());   /* after the power-switch guard */
    /* external output: hide the background lines from the multi-aspect branch too (once per power-on) */
    if (!cb_ext && cb_ext_now()) { cb_ext = 1; cb_apply(); ui_log("ext"); }
    cb_relaid_tick((uint32_t)get_ms_clock());   /* external output: hide the LiveViewBackground lines in every NEW instance of the dialog */
    key_step((uint32_t)get_ms_clock());   /* button shortcuts */
    sh_step((uint32_t)get_ms_clock());    /* shutter lock */
    ui_qm_tick((uint32_t)get_ms_clock(), !qm_btn);   /* quick menu */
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
        if (rb_mode && rb_user >= 1 && rb_user <= 7 && lvl != rb_user && lvl == rb_tgt(rb_user)) {
            set_backlight_level(rb_user);
            rb_fix++;
            return CBR_RET_CONTINUE;
        }
    }
    if (!rec) { rb_user = lvl; return CBR_RET_CONTINUE; }
    if (rb_mode && rb_lcdmode() == 1 && (int32_t)(now - edge) >= 700 && rb_tgt(lvl) > lvl) {
        rb_lvl = lvl;
        set_backlight_level(rb_tgt(lvl));
        rb_on = 1;
        rb_up++;
    }
    return CBR_RET_CONTINUE;
}

/* Button shortcuts: buttons in LV with a selectable action (Prefs -> Button shortcuts), default Canon.
 * Actions: toggle an LV overlay (core kib_lv_toggle = the same variables as the ML Overlay menu), Global Draw (view the image
 * without overlays), Dual ISO (dual_iso.mo; preview as set in Crop mood > Dual ISO). Crop mood presets are not offered here
 * (they belong to the RATE quick menu). Histogram and Magic Zoom are not offered (with GD ON the histogram freezes the image
 * and Magic Zoom does not work).
 * Raw codes (CBR_KEYPRESS_RAW type 0): Q 0x1D; M-Fn 0x18 (the MPU sends it only outside metering); LIGHT 0x20 (press only;
 * the MPU lights the top LCD itself); Creative photo 0x23 on press AND release => act on the 1st, swallow the 2nd within
 * 1.5 s (otherwise Canon opens Picture Style). `*` / AF-ON cannot be used (the MPU sends them as "metering start" 0x4E =
 * half-shutter). Active in LV without a Canon dialog (liveview_display_idle - not in the lvplay player, GUI mode 86), outside
 * the ML menu and REC: the hook only sets a flag and swallows the key, the work runs in rb_tick (CBR_SHOOT_TASK). An overlay
 * enabled with GD OFF turns GD on in LV; turning it off by the button restores GD.
 * Feedback: a short message at the top centre redrawn for 1.2 s (NotifyBox is not visible in 1x1 Full). */
/* In LV the MPU does not send M-Fn 0x18 and LIGHT 0x20 in the GUI IDLE state (measured 0 events); it reports only a generic
 * "some button" 0x52 without a parameter, shared by M-Fn / LIGHT / AF point selection => they cannot be told apart.
 * Buttons: Q 0x1D, RATE 0x21 (press only, Canon does nothing with it in LV), Creative 0x23, and a virtual "M-Fn / LIGHT x2"
 * = two ISOLATED 0x52 (no other type-0 event except OLC 0x67 within +-200 ms) within 500 ms (same idea as the upstream
 * zoom trick in tweaks.c, "not reliable" => double press). `*` / AF-ON = half-shutter (not usable through events). */
#define KEY_N 4
enum { K_Q, K_RATE, K_CRE, K_DBL };
static const int key_code[KEY_N] = { 0x1D, 0x21, 0x23, -1 };   /* K_DBL has no code (decided by the tick) */
CONFIG_INT("ui.hszoom", ui_hszoom, 1);   /* HZ1: half-shutter = zoom in all modes (lvfix hz_step reads it, weak) */
CONFIG_INT("ui.hszlvl", ui_hszlvl, 1);   /* HZ5: its zoom level 0 = 5x, 1 = 10x (default 10x as HZ1; lvfix reads it, weak) */
extern int __attribute__((weak)) zoom_tweaks_lock;   /* core shoot.c: 1 = LiveView zoom tweaks zoom triggers off and greyed out */
static void hsz_lock(void) { if (&zoom_tweaks_lock) zoom_tweaks_lock = ui_hszoom ? 1 : 0; }   /* our half-shutter zoom owns the LV zoom */
static MENU_SELECT_FUNC(hsz_select) { ui_hszoom = !ui_hszoom; hsz_lock(); }
static MENU_UPDATE_FUNC(hsz_update);   /* below (shows a failed BUSY patch) */

/* Half-shutter Zoom: Canon "BUSY" at the bottom (from ROM). With RAW video Canon has no memory
 * for a photo, the MPU reports BUSY on the half-shutter (OLC +0x54 == 1) and SetLvTvDataToWinSystem 0xFF6345EC draws "BUSY" in
 * the Tv field, outside the bottom bar gate (so Bottom bar = Never does not hide it). FUN_ff63d07c ("status text instead of Tv / Av",
 * called only by the Tv and Av fields) without the BUSY case => Tv / Av drawn as usual, through the bottom bar gate; PC FULL, card
 * and LOCK stay. Only while Half-shutter in LV = Zoom (the half-shutter is ours then). Applied from the shoot task once the lvfix
 * intro screen is over (it holds up to 9 patch slots), never after the power switch; a failed patch is not retried until the
 * setting changes (menu warning). */
#define BZ_ADDR   0xFF63D0A0u   /* FUN_ff63d07c: beq 0xFF63D0B4 (OLC +0x54 == 1 => status text) */
#define BZ_ORIG   0x0A000003u
#define BZ_NOP    0xE1A00000u
#define BZ_OLC54  (*(volatile uint8_t *)(0x0002E6E4u + 0x54u))   /* MPU state copy (FUN_ff34f254): 1 = BUSY, 5 = PC FULL */
#define BZ_OLC15  (*(volatile uint8_t *)(0x0002E6E4u + 0x15u))
extern int __attribute__((weak)) lvfix_bs_over(void);   /* lvfix: 1 = intro screen over */
static int bz_ret = -99, bz_tried = 0, bz_np = 0, bz_nl = 0;
static void bz_log(const char *what, uint32_t now)   /* kit line "bz1" in UI.TXT (only with the debug kit; max 40 per power-on) */
{
    struct ui_dlog *const d = ui_dl;
    if (!d || bz_nl >= 40 || RECORDING || !d->ready()) return;
    bz_nl++;
    d->log(UI_DL_BZ1, UI_BUILD, what, ui_hszoom, ui_hszlvl, BZ_ADDR, bz_ret, (int)BZ_OLC54, (int)BZ_OLC15,
           &lvfix_bs_over ? lvfix_bs_over() : -1, d->slots_free, bz_np, (int)now);
}
static void bz_tick(uint32_t now)
{
    if (!ui_hszoom) { if (bz_ret == 0) { unpatch_memory(BZ_ADDR); bz_ret = -99; bz_log("off", now); } bz_tried = 0; }
    else if (bz_ret != 0 && !bz_tried && !(&lvfix_bs_over && !lvfix_bs_over())) {
        bz_tried = 1;
        bz_ret = patch_instruction(BZ_ADDR, BZ_ORIG, BZ_NOP, "ui: no BUSY on half-shutter zoom");
        if (ui_dl) ui_dl->init_done();   /* kit only: free patch slots after this patch */
        bz_log("on", now);
    }
    static int hs0 = 0; static uint32_t t_hs = 0;   /* kit: one line ~0.7 s after each half-shutter press in LV (OLC state while held) */
    const int hs = get_halfshutter_pressed() ? 1 : 0;
    if (hs && !hs0) { t_hs = now | 1u; bz_np++; }
    hs0 = hs;
    if (t_hs && (int32_t)(now - t_hs) >= 700) { t_hs = 0; if (lv && ui_dl) bz_log("press", now); }
}
static MENU_UPDATE_FUNC(hsz_update)
{
    MENU_SET_VALUE("%s", !ui_hszoom ? "Canon" : ui_hszlvl ? "Zoom 10x" : "Zoom 5x");
    if (ui_hszoom && bz_tried && bz_ret != 0) MENU_SET_WARNING(MENU_WARN_ADVICE, "Canon BUSY could not be hidden (error %d).", bz_ret);
}
static MENU_UPDATE_FUNC(hszl_update) { if (!ui_hszoom) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Half-shutter is set to Canon."); }
static CONFIG_INT("ui.qbtn", qb_mode, 0);       /* 0 Canon, 1 False color, 2.. see act_name */
static int rtb_mode = 0;                         /* RATE has no button action (old key ui.ratebtn is not read) - only the passive key_seen counter */
static CONFIG_INT("ui.crebtn", crb_mode, 0);
static CONFIG_INT("ui.dblbtn", dbb_mode, 0);
static int * const key_mode[KEY_N] = { &qb_mode, &rtb_mode, &crb_mode, &dbb_mode };
static volatile uint32_t kd_t1 = 0, kd_t2 = 0, kd_oth = 0;   /* times of the last two 0x52 and of the last other type-0 event */
static volatile int kd_b1 = 0, kd_b2 = 0;                     /* 0x52 not isolated (another event within +-200 ms) */
static int kd_hit = 0, kd_miss = 0;                           /* double press recognised / rejected (counted also in Canon mode) */
/* In movie LV the MPU sends dial turns only as isolated 0x52 => turning a dial looks like an M-Fn / LIGHT double press
 * (measured). A dial changes the Canon exposure (shutter / aperture / ISO), M-Fn and LIGHT do not => compare an exposure
 * signature at the 1st 0x52 of the series with the one at decision time; a change = dial, not a double press. */
static volatile uint32_t kd_sc = 0; static int kd_whl = 0;   /* signature at the 1st 0x52 of the series; pairs rejected as a dial */
/* At the end of the range (smallest / widest aperture, shutter limit) a dial click changes nothing, so the signature alone is
 * not enough. All 0x52 closer than KD_SERIES ms to each other belong to one series: a series of more than two, or one in
 * which the exposure changed at any point, is a dial. At the limits the series is judged more strictly (longer silence before
 * and after the pair). Only two single clicks at the limit still look like a double press. */
#define KD_SERIES (kd_at_lim() ? 1500u : 1000u)
#define KD_SILENCE (kd_at_lim() ? 700u : 300u)
static volatile int kd_n = 0, kd_dial = 0;                    /* number of 0x52 in the series / exposure changed during it */
static volatile uint32_t kd_last = 0;                         /* time of the last 0x52 */
/* RAM read only */
static uint32_t kd_sig(void) { return ((uint32_t)lens_info.raw_shutter << 16) ^ ((uint32_t)lens_info.raw_aperture << 8) ^ (uint32_t)lens_info.raw_iso; }
static int kd_at_lim(void)   /* aperture or shutter at the end of its range */
{
    const int a = lens_info.raw_aperture, lo = lens_info.raw_aperture_min, hi = lens_info.raw_aperture_max, s = lens_info.raw_shutter;
    return (a && hi > lo && (a <= lo || a >= hi)) || (s && (s <= (video_mode_fps > 30 ? SHUTTER_1_60 : SHUTTER_1_30) || s >= SHUTTER_MAX));
}
static volatile int kd_qm = 0;                                /* 0x52 / button actions ignored because the quick menu was running (dial = 0x52) */
enum { A_CANON, A_FC, A_GD, A_ZEB, A_PEAK, A_CROP, A_SPOT, A_WAVE, A_VECT, A_LEVEL, A_GHOST, A_DISO, A_SHUT, A_N };
static const char * const act_name[A_N] = { "Canon", "False color", "Global Draw", "Zebras", "Focus peaking", "Cropmarks", "Spotmeter",
                                            "Waveform", "Vectorscope", "Level", "Ghost image", "Dual ISO", "Shutter lock" };
static const int act_kib[A_N] = { 0, 3, 0, 1, 2, 4, 5, 6, 7, 8, 9, 0, 0 };   /* id for kib_lv_toggle (zebra.c) */
extern int kib_global_draw_lv(int on);
extern int kib_lv_toggle(int id);
extern int liveview_display_idle(void);
extern void redraw(void);
extern WEAK_FUNC(ret_0) int dual_iso_set_enabled(bool enabled);
extern WEAK_FUNC(ret_0) int dual_iso_is_enabled(void);
static volatile int key_req = -1;                 /* index of the button to execute (rb_tick) */
/* During REC no button other than REC and the power switch may trigger anything. The key_raw hook does not allow an action
 * during REC, but the executor in rb_tick must check RECORDING too: a press just before REC starts (key_req already set, REC
 * starts before the tick) would otherwise run during REC (e.g. Q toggling Dual ISO, A_DISO below). Hence a second gate in
 * the executor (drop and count). Evidence for the debug kit: ui_k6_n = raw events during REC per code, ui_k6_act = how many
 * actions were dropped (> 0 only if a button was really pressed); lvdbg prints them via ui_get_diag.
 * Swallowing ALL keys during REC is not done: the raw code of the REC button is unknown, and swallowing it would make it
 * impossible to stop recording. */
#define K6_N 6
static volatile uint32_t ui_k6_n = 0, ui_k6_act = 0, ui_k6_eat = 0, ui_k6_code[K6_N], ui_k6_cnt[K6_N];
/* Telemetry for the debug kit: a single exported function instead of loose globals (see ui_diag.h). */
static const struct ui_diag ui_diag_tab = {
    .ver = UI_DIAG_VER, .size = sizeof(struct ui_diag),
    .k6_n = &ui_k6_n, .k6_act = &ui_k6_act, .k6_eat = &ui_k6_eat, .k6_code = ui_k6_code, .k6_cnt = ui_k6_cnt, .k6_len = K6_N,
};
const struct ui_diag *ui_get_diag(int ver) { return (ver >= 1 && ver <= UI_DIAG_VER) ? &ui_diag_tab : 0; }
static void k6_note(uint32_t code)
{
    ui_k6_n++;
    for (int i = 0; i < K6_N; i++) {
        if (ui_k6_cnt[i] && ui_k6_code[i] == code) { ui_k6_cnt[i]++; return; }
        if (!ui_k6_cnt[i]) { ui_k6_code[i] = code; ui_k6_cnt[i] = 1; return; }
    }
}
static volatile uint32_t key_cre_t = 0;           /* time of the 1st Creative event (0 = none) */
static volatile int key_seen[KEY_N], key_act[KEY_N];   /* counters: raw event seen / action executed */
static int key_gd_btn = 0;                        /* GD in LV was turned on by a button (restore it when the overlay is turned off) */
static int key_last = -1, key_last_on = -1;       /* last action + result (log) */
static char toast_s[40]; static uint32_t toast_t = 0; static int toast_up = 0;
static void ui_log(const char *what);
static unsigned int key_raw(unsigned int ctx)
{
    const struct event *e = (const struct event *)ctx;
    if (!e || e->type != 0) return 1;
    if (RECORDING && e->param != 0x67) {   /* record what arrived during REC (0x67 = OLC, internal) */
        k6_note((uint32_t)e->param);
        /* Measured: Q arrived during REC, our action was 0, and the clip still stopped => Canon stops it, because the key was passed
         * on. So during REC swallow the keys we know and that have nothing to do while recording: Q 0x1D, RATE 0x21,
         * Creative 0x23. Everything else is passed on - the REC button (raw code unknown) must never be swallowed, otherwise
         * recording could not be stopped. */
        if (e->param == 0x1D || e->param == 0x21 || e->param == 0x23) { ui_k6_eat++; return 0; }
    }
    if (e->param != 0x67) {
        const uint32_t tn = (uint32_t)get_ms_clock();
        /* dial while the quick menu runs != M-Fn / LIGHT double press (0x52 still goes to Canon) */
        if (e->param == 0x52 && ui_qm_busy(tn)) { kd_qm++; return 1; }
        /* never swallow 0x52; record the exposure signature */
        if (e->param == 0x52) {
            const uint32_t sig = kd_sig();
            if (!kd_n || tn - kd_last >= KD_SERIES) { kd_n = 0; kd_dial = 0; kd_sc = sig; }   /* a new series */
            else if (sig != kd_sc) kd_dial = 1;
            kd_n++;
            kd_last = tn;
            kd_t1 = kd_t2;
            kd_b1 = kd_b2;
            kd_t2 = tn ? tn : 1;
            kd_b2 = kd_oth && tn - kd_oth < 200u;
            return 1;
        }
        kd_oth = tn ? tn : 1; if (kd_t2 && tn - kd_t2 < 200u) kd_b2 = 1;
    }
    if (!power_off_started() && !ui_qm_key((int)e->param, !qm_btn)) return 0;   /* only queues the key (no work in the GUI hook) */
    int k = 0;
    while (k < KEY_N && key_code[k] != (int)e->param) k++;
    if (k >= KEY_N) return 1;
    key_seen[k]++;
    if (!*key_mode[k] || *key_mode[k] >= A_N) return 1;
    if (power_off_started()) return 1;
    const uint32_t now = (uint32_t)get_ms_clock();
    if (k == K_CRE && key_cre_t) { const int dup = now - key_cre_t < 1500u; key_cre_t = 0; if (dup) return 0; }   /* Creative release */
    if (ui_qm_busy(now)) { kd_qm++; return 1; }   /* quick menu running => no button action (Canon key / the quick menu closed it) */
    if (!lv || gui_menu_shown() || RECORDING || !liveview_display_idle()) return 1;
    if (k == K_CRE) key_cre_t = now ? now : 1;
    key_req = k;
    return 0;
}
/* Shutter lock (Movie > Shutter Lock, or the button action, which always takes 180 degrees): a shutter changed by the dial is set
 * back. Custom holds the value chosen in the menu; a shutter set in the ML or RATE menu becomes the new custom value. 180 follows
 * the frame rate. A value Canon does not accept in the current movie size is given up after a few attempts (no endless property
 * requests). */
enum { SH_OFF, SH_CUSTOM, SH_180 };
static CONFIG_INT("ui.shlock", sh_lock, 0);
static CONFIG_INT("ui.shcust", sh_cust, 0);       /* custom value, Canon shutter code; 0 = the shutter at the moment of locking */
static int sh_val = 0;                            /* shutter code to hold; 0 = take it at the next step */
static int sh_mode_ok(void) { return is_movie_mode() && (shooting_mode == SHOOTMODE_M || shooting_mode == SHOOTMODE_TV); }
static void sh_step(uint32_t now)                 /* rb_tick */
{
    static int f0 = 0, tries = 0; static uint32_t t_f = 0, t_set = 0;
    if (!lv) { sh_val = 0; f0 = 0; return; }
    const int f = fps_get_current_x1000();        /* followed with the lock off too, so that the button acts at once */
    if (f != f0) { f0 = f; t_f = now; if (sh_lock == SH_180) sh_val = 0; }
    if (!sh_lock) { sh_val = 0; return; }
    if (now - t_f < 1500u || !sh_mode_ok() || (&lvfix_bs_over && !lvfix_bs_over())) return;   /* a mode change or the intro is running */
    static int in_menu = 0, raw_menu = 0;         /* shutter when the ML / RATE menu opened: changed there => new custom value */
    const int raw = lens_info.raw_shutter;
    if (gui_menu_shown() || ui_qm_busy(now)) { if (!in_menu) { in_menu = 1; raw_menu = raw; } return; }
    if (in_menu) { in_menu = 0; if (sh_lock == SH_CUSTOM && raw && raw != raw_menu) sh_cust = raw; sh_val = 0; }
    if (!raw || !liveview_display_idle()) return;
    if (!sh_val) {
        if (sh_lock == SH_CUSTOM && !sh_cust) sh_cust = raw;
        sh_val = sh_lock == SH_180 ? ui_sh180() : sh_cust;
        tries = 0;
    }
    if (!sh_val || raw == sh_val) { tries = 0; return; }
    if (kd_n) kd_dial = 1;                        /* the restored value hides the dial from the double press detector */
    if (t_set && now - t_set < 300u) return;
    if (tries >= 5) { sh_val = raw; return; }
    tries++;
    t_set = now ? now : 1;
    int v = sh_val;
    prop_request_change_wait(PROP_SHUTTER, &v, 4, 100);
}
static void key_step(uint32_t now)   /* rb_tick (CBR_SHOOT_TASK) */
{
    if (kd_t2 && now - kd_t2 >= KD_SILENCE) {   /* after 0x52, a while of silence => decide the double press (always counted, action only when not Canon) */
        if (kd_sig() != kd_sc) kd_dial = 1;   /* the exposure may follow the click a little later */
        const uint32_t t1 = kd_t1, t2 = kd_t2; const int whl = t1 && (kd_dial || kd_n > 2);
        const int ok = t1 && !kd_b1 && !kd_b2 && !whl && t2 - t1 >= 60u && t2 - t1 <= 500u;
        if (whl) kd_whl++;
        kd_t1 = kd_t2 = 0; kd_b1 = kd_b2 = 0;
        if (ok) { kd_hit++; key_seen[K_DBL]++;
            if (dbb_mode && dbb_mode < A_N && lv && !gui_menu_shown() && !RECORDING && liveview_display_idle() && key_req < 0 && !ui_qm_busy(now))
                key_req = K_DBL;
        } else if (t1) kd_miss++;
    }
    const int k = key_req;
    if (k >= 0) {
        key_req = -1;
        if (RECORDING) { ui_k6_act++; return; }   /* no button action during REC (even if the request was made just before REC started) */
        const int a = *key_mode[k];
        int on = -1;
        if (a == A_GD) { const int p = kib_global_draw_lv(1); if (p & 1) kib_global_draw_lv(0); on = !(p & 1); key_gd_btn = 0; }
        else if (a == A_DISO) { if (dual_iso_set_enabled(dual_iso_is_enabled() ? 1 : 0)) { on = !dual_iso_is_enabled(); dual_iso_set_enabled(on); } }
        else if (a == A_SHUT) { if (sh_mode_ok()) { sh_lock = sh_lock == SH_180 ? SH_OFF : SH_180; sh_val = 0; on = sh_lock != SH_OFF; } }
        else if (a > A_CANON && a < A_N) {
            on = kib_lv_toggle(act_kib[a]);
            if (on == 1) { if (!(kib_global_draw_lv(1) & 1)) key_gd_btn = 1; }
            else if (on == 0 && key_gd_btn) { kib_global_draw_lv(0); key_gd_btn = 0; }
        }
        key_act[k]++; key_last = a; key_last_on = on;
        if (a == A_DISO && on < 0) snprintf(toast_s, sizeof(toast_s), "Dual ISO: no module");
        else if (a == A_SHUT && on < 0) snprintf(toast_s, sizeof(toast_s), "Shutter lock: mode M only");
        else if (a == A_SHUT && on) {
            const int c = ui_sh180();
            snprintf(toast_s, sizeof(toast_s), "Shutter lock 1/%d (180" SYM_DEGREE ")", c ? (int)values_shutter[c - 15] : 0);
        }
        else snprintf(toast_s, sizeof(toast_s), "%s %s", act_name[a], on ? "ON" : "OFF");
        toast_t = now; toast_up = 1;
        redraw();
        ui_log("key");
    }
    /* passive: do M-Fn / LIGHT / Creative arrive in LV? (also in Canon mode) - only for the log line, nothing without the kit */
    static int seen_prev = 0; static uint32_t seen_t = 0;
    if (ui_dl) {
        const int seen = key_seen[0] + key_seen[1] + key_seen[2] + key_seen[3];
        if (seen != seen_prev) { seen_prev = seen; seen_t = now ? now : 1; }
        else if (seen_t && now - seen_t >= 3000u && !RECORDING) { seen_t = 0; ui_log("keys"); }
    }
    if (!toast_up) return;
    if (now - toast_t >= 1200u || !lv || gui_menu_shown() || RECORDING) { toast_up = 0; redraw(); return; }
    const int f = FONT(FONT_LARGE, COLOR_WHITE, COLOR_TRANSPARENT_BLACK);
    /* y 56: inside the top black bar of the 2.46:1 preview; away from the lvfix cover test points */
    bmp_printf(f, 360 - bmp_string_width(f, toast_s) / 2, 56, "%s", toast_s);
}

static void ui_log(const char *what)
{
    /* The "ui" line of UI.TXT is formatted and written by the debug kit (lvdbg, ui_dlog.h) - only when it is attached and may
     * write (lvfix card-write gate fio_ok). Without the kit no work is done (the arguments are not evaluated). */
    struct ui_dlog *const d = ui_dl;
    if (!d || !d->ready()) return;
    d->log(UI_DL_UI, UI_BUILD, what, cb_hide, cb_at, cb_ret, MEM(cb_at), MEM(CB_DLG), MEM(CB_LAID),
           cb_hid, cb_ext, cb_mfail, hs_mode, hs_cur, hs_ret, MEM(HS_ADDR), MEM(LI_DLG),
           (int)MEM(LI_DISP), (int)li_win_vis(), (int)MEM(0x46B54u), d->slots_free, rb_mode, rb_user, rb_lcdmode(), backlight_level,
           rb_up, rb_down, rb_fix, qb_mode, rtb_mode, crb_mode, dbb_mode, key_seen[0],
           key_seen[1], key_seen[2], key_seen[3], key_act[0], key_act[1], key_act[2], key_act[3], key_last,
           key_last_on, key_gd_btn, kd_hit, kd_miss, (int)kd_qm, kd_whl, !qm_btn, ui_qm_items(),
           ui_qm_presets(), (int)get_ms_clock());
}

/* hide the 8 items like Canon does in its HDMI branch (0xFF65AC38: frame + line pairs, flush) */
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
    const uint32_t fn = cb_ext ? CB_MASTER : CB_FN;   /* LCD: SubMovieAspect, external output: master */
    if (cb_ret == 0 && cb_at != fn) { unpatch_memory(cb_at); cb_ret = -99; }   /* LCD -> external output: release the slot, then patch the master */
    if (cb_hide && cb_ret != 0) {
        cb_ret = patch_instruction(fn, fn == CB_MASTER ? CB_MASTER_ORIG : CB_FN_ORIG, CB_BXLR, "ui: Canon 16:9 bars off");
        if (cb_ret != 0 && fn == CB_MASTER) {   /* master patch failed (slot / cache index) => fall back to SubMovieAspect */
            cb_mfail++;
            cb_ret = patch_instruction(CB_FN, CB_FN_ORIG, CB_BXLR, "ui: Canon 16:9 bars off");
            if (cb_ret == 0) cb_at = CB_FN;
        } else if (cb_ret == 0) cb_at = fn;
        if (cb_ret == 0) cb_hide_now();   /* hide frames/lines that are already shown, once (HDMI: also the lines from branch 0xFF65A3A0) */
    } else if (!cb_hide && cb_ret == 0) {
        unpatch_memory(cb_at);   /* the bars come back at the next Canon layout (LV start, DISP, zoom) */
        cb_ret = -99;
    }
}
static int cb_ext_now(void) { return (&lvfix_ext && lvfix_ext) || hdmi_code >= 5; }   /* RAM read only */
/* External output: the purple rectangle = 4 px lines of palette 0x2D in BMP real and idle at BMP x 600..603 / y 450..453
 * = HDMI 1440 / 960 = LiveViewBackground lines 0x1D-0x20 in the DEFAULT 720x480 layout from the BMP origin (measured). They
 * appear after a new instance of the dialog is created (the handle at 0x3789C changes on a mode switch) - the master patch
 * only prevents the re-layout, and cb_hide_now ran only once at start. So on the external output hide the lines again after
 * every change of the dialog handle (and of the layout): 300 ms and 1.5 s after the change. LCD unchanged (cb_ext 0). */
static uint32_t cb_dlg_seen = 0, cb_dlg_t = 0, cb_rh_step = 0;
/* Re-hiding only on a handle change is not enough: the purple frame returns after a resolution switch. The lines are
 * palette 0x2D in BMP, 4 px (measured: real y150 x 600..603, real x100 y 450..453) => every 500 ms a cheap scan of row y150
 * and columns x100/x700 for a thin run of 0x2D (1..8 px) => cb_hide_now. Guard against false hits (ML grey ~GRAY(18) =
 * 0x2D): after 3 hides in a row without effect, only once per 10 s. Only RAM reads of the BMP; the only Canon GUI calls are
 * the existing ones (cb_hide_now from rb_tick). */
static int cb_det_n = 0, cb_det_hide = 0, cb_det_miss = 0;   /* lines found / hides after a find / consecutive hides without effect */
static int cb_thin(const uint8_t *v, int fixed, int horiz)   /* 1 = thin run of palette 0x2D (1..8 px) across a BMP row/column */
{
    if (!v) return 0;
    const int n0 = horiz ? BMP_W_MINUS : BMP_H_MINUS, n1 = horiz ? BMP_W_PLUS : BMP_H_PLUS;
    int run = 0;
    for (int i = n0; i < n1; i++) {
        const int p = horiz ? v[i + fixed * BMPPITCH] : v[fixed + i * BMPPITCH];
        if (p == 0x2D) run++;
        else { if (run >= 1 && run <= 8) return 1; run = 0; }
    }
    return 0;
}
static void cb_relaid_tick(uint32_t now)   /* rb_tick */
{
    static uint32_t tchk = 0, thide = 0;
    if (!cb_ext || !cb_hide || cb_ret != 0) return;
    const uint32_t d = MEM(CB_DLG);
    if (!d || !MEM(CB_LAID)) return;
    if (d != cb_dlg_seen) { cb_dlg_seen = d; cb_dlg_t = now; cb_rh_step = 0; cb_det_miss = 0; return; }
    if (cb_rh_step == 0 && now - cb_dlg_t >= 300u)  { cb_hide_now(); cb_rh_step = 1; return; }
    else if (cb_rh_step == 1 && now - cb_dlg_t >= 1500u) { cb_hide_now(); cb_rh_step = 2; return; }
    if (!lv || RECORDING || gui_menu_shown() || now - tchk < 500u) return;
    tchk = now;
    const uint8_t *v = bmp_vram_real();
    if (!(cb_thin(v, 150, 1) || cb_thin(v, 100, 0) || cb_thin(v, 700, 0))) { cb_det_miss = 0; return; }
    cb_det_n++;
    if (now - thide < (cb_det_miss >= 3 ? 10000u : 500u)) return;
    if (thide && now - thide < 1500u) cb_det_miss++;   /* found right after the previous hide => the hide did not work (or it is not Canon's line) */
    thide = now; cb_hide_now(); cb_det_hide++;
}


/* Canon bottom bar: 1 instruction at 0xFF633AF0; mode change = unpatch + patch; takes effect at the next redraw of the bar */
static void hs_apply(void)
{
    const int m = (hs_mode >= 0 && hs_mode <= 2) ? hs_mode : 0;
    if (hs_ret == 0 && hs_cur == m) return;
    if (hs_ret == 0) { unpatch_memory(HS_ADDR); hs_ret = -99; hs_cur = 0; }
    if (m) {
        hs_ret = patch_instruction(HS_ADDR, HS_ORIG, hs_new[m], m == 1 ? "ui: Canon bottom bar on change" : "ui: Canon bottom bar never");
        if (hs_ret == 0) hs_cur = m;
    }
}

static MENU_SELECT_FUNC(hs_select)
{
    hs_mode += (delta < 0 ? -1 : 1);
    if (hs_mode < 0) hs_mode = 2;
    if (hs_mode > 2) hs_mode = 0;
    hs_apply();
    ui_log("menu bbar");
}

static MENU_UPDATE_FUNC(hs_update)
{
    /* UI.TXT exists only with the debug kit */
    if (hs_mode && hs_ret != 0)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, ui_dl ? "Could not be enabled (error %d), see ML/LOGS/UI.TXT." : "Could not be enabled (error %d).", hs_ret);
    else if ((int)MEM(0x46B54u) != 3 && (int)MEM(0x46B54u) != 5)
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Works in Canon clean display: press INFO until the bars are gone.");
}

static MENU_SELECT_FUNC(cb_select)
{
    cb_hide = !cb_hide;
    cb_apply();
    ui_log("menu");
}

static MENU_UPDATE_FUNC(cb_update)
{
    if (cb_hide && cb_ret != 0)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, ui_dl ? "Could not be enabled (error %d), see ML/LOGS/UI.TXT." : "Could not be enabled (error %d).", cb_ret);
    else if (!cb_hide) MENU_SET_HELP("Canon bars return at next LV layout change (LV start, DISP, zoom).");
}

static MENU_UPDATE_FUNC(rb_update)
{
    if (rb_mode && rb_lcdmode() != 1) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Set Canon LCD brightness to Manual (Auto cannot be restored).");
}

static struct menu_entry rb_menu[] = {
    {
        .name    = "REC brightness",
        .priv    = &rb_mode,
        .update  = rb_update,
        .max     = 3,
        .choices = CHOICES("OFF", "+1", "+2", "Max"),
        .help    = "Brighter LCD during REC; your level returns 1 s after REC stops.",
        .help2   = "Same setting as Canon LCD brightness (Manual only).",
    },
};

#define KEY_CHOICES                                                                                                                                        \
    CHOICES("Canon", "False color", "Global Draw", "Zebras", "Focus peaking", "Cropmarks", "Spotmeter", "Waveform", "Vectorscope", "Level", "Ghost image", \
        "Dual ISO", "Shutter lock")
#define KEY_HELP     "Canon: as usual. Other: toggles that function in LiveView."
static struct menu_entry qb_menu[] = {
    {
        .name     = "Button shortcuts",
        .select   = menu_open_submenu,
        .help     = "Extra functions for camera buttons in LiveView.",
        .children = (struct menu_entry[]) {
            /* icons as the stock ML items (not the cyan IT_DICE slider): grey = Canon as usual, green = our function */
            { .name = "Q in LiveView",        .priv = &qb_mode,  .max = A_N - 1, .choices = KEY_CHOICES, .icon_type = IT_DICE_OFF, .help = KEY_HELP,
              .help2 = "Canon = Quick Control screen. Not in menus and not during REC." },
            /* 0 = Quick menu = ours => green */
            { .name = "RATE in LiveView",     .priv = &qm_btn,   .max = 1, .choices = CHOICES("Quick menu", "Canon"), .icon_type = IT_BOOL_NEG,
              .help = "Quick menu (movie LV): Mode, Resolution, exposure, WB, Dual ISO...",
              .help2 = "Joystick: ^v item, <> value. SET applies. RATE/MENU closes." },
            { .name = "Creative photo in LV", .priv = &crb_mode, .max = A_N - 1, .choices = KEY_CHOICES, .icon_type = IT_DICE_OFF, .help = KEY_HELP,
              .help2 = "Canon = Picture Style screen. Dual ISO preview as in Crop mood." },
            { .name = "M-Fn / LIGHT x2",      .priv = &dbb_mode, .max = A_N - 1, .choices = KEY_CHOICES, .icon_type = IT_DICE_OFF, .help = KEY_HELP,
              .help2 = "Press M-Fn, LIGHT or AF-point twice quickly (Canon: one key in LV)." },
            /* HZ1/HZ5: green = Zoom; SET opens the 2 items (a toggle showed only "Zoom 10x") */
            { .name = "Half-shutter in LV",   .priv = &ui_hszoom, .max = 1, .select = menu_open_submenu, .update = hsz_update, .icon_type = IT_BOOL,
              .help = "Hold half-shutter (MF): 5x or 10x zoom in all modes; release = back.",
              .help2 = "While Zoom: Prefs > LiveView zoom tweaks zoom items are off.",
              .children = (struct menu_entry[]) {
                  { .name = "Half-shutter", .priv = &ui_hszoom, .max = 1, .choices = CHOICES("Canon", "Zoom"), .select = hsz_select, .icon_type = IT_BOOL,
                    .help = "Zoom: hold half-shutter (MF) to zoom, release = back.",
                    .help2 = "Not during REC or in menus. AF lens: switch the lens to MF." },
                  { .name = "Zoom level",   .priv = &ui_hszlvl, .max = 1, .choices = CHOICES("5x", "10x"), .update = hszl_update,
                    .help = "Zoom shown while the half-shutter is held." },
                  MENU_EOL
              } },
            MENU_EOL
        },
    },
};

static struct menu_entry ui_menu[] = {   /* Display > Canon screen (before: two items in Prefs, UI3) */
    {
        .name     = "Canon screen",
        .select   = menu_open_submenu,
        .help     = "Canon LiveView elements: 16:9 bars and bottom bar.",
        .children = (struct menu_entry[]) {
            {
                .name      = "16:9 bars",
                .priv      = &cb_hide,
                .select    = cb_select,
                .update    = cb_update,
                .max       = 1,
                .choices   = CHOICES("Show", "Hide"),
                .icon_type = IT_BOOL,       /* grey = Canon (Show), green = hidden */
                .help      = "Hide Canon black 16:9 bars and grey lines in LV (GD ON and OFF).",
            },
            {
                .name      = "Bottom bar",
                .priv      = &hs_mode,
                .select    = hs_select,
                .update    = hs_update,
                .max       = 2,
                .choices   = CHOICES("Canon", "On change", "Never"),
                .icon_type = IT_DICE_OFF,   /* grey = Canon, green = ours */
                .help      = "Clean display: On change = bar after a wheel/setting change only.",
                .help2     = "Never = no bottom bar at all. Focus box, Q and INFO stay as usual.",
            },
            MENU_EOL
        },
    },
};

static int sh_n(int c) { return c >= SHUTTER_1_25 && c <= SHUTTER_MAX ? (int)values_shutter[c - 15] : 0; }   /* code => N of 1/N */
static int sh_cur(void) { return sh_lock == SH_180 ? ui_sh180() : sh_cust ? sh_cust : (int)lens_info.raw_shutter; }
static MENU_UPDATE_FUNC(sh_update)
{
    if (sh_lock == SH_180) MENU_SET_VALUE("180" SYM_DEGREE ", 1/%d", sh_n(sh_cur()));
    else if (sh_lock == SH_CUSTOM) MENU_SET_VALUE("1/%d", sh_n(sh_cur()));
    else MENU_SET_VALUE("OFF");
    if (sh_lock && !sh_mode_ok()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Works in movie mode with the mode dial on M.");
}
static MENU_SELECT_FUNC(sh_cust_select) { sh_cust = ui_sh_next(sh_cust ? sh_cust : (int)lens_info.raw_shutter, delta); sh_lock = SH_CUSTOM; sh_val = 0; }
static MENU_UPDATE_FUNC(sh_cust_update) { MENU_SET_VALUE("1/%d", sh_n(sh_cust ? sh_cust : (int)lens_info.raw_shutter)); }
static struct menu_entry sh_menu[] = {   /* takes the place reserved for "Shutter Lock" in the Movie menu (movie_menu_raw_only.c) */
    {
        .name      = "Shutter Lock",
        .priv      = &sh_lock,
        .max       = 2,
        .choices   = CHOICES("OFF", "Custom", "180" SYM_DEGREE),
        .update    = sh_update,
        .icon_type = IT_DICE_OFF,
        .help      = "Holds the shutter speed in movie mode (M): a turned dial is undone.",
        .help2     = "Q: custom value. On a button: Prefs > Button shortcuts.",
        .children  = (struct menu_entry[]) {
            { .name = "Lock", .priv = &sh_lock, .max = 2, .choices = CHOICES("OFF", "Custom", "180" SYM_DEGREE), .icon_type = IT_DICE_OFF,
              .help = "Custom: your value. 180" SYM_DEGREE ": follows the frame rate (24p: 1/50).",
              .help2 = "A shortcut button always sets 180" SYM_DEGREE "." },
            { .name = "Custom shutter", .priv = &sh_cust, .select = sh_cust_select, .update = sh_cust_update,
              .help = "Value held by Custom. Choosing one here turns Custom on.",
              .help2 = "A shutter set in the RATE menu becomes the custom value too." },
            MENU_EOL
        },
    },
};

static unsigned int ui_init(void)
{
    /* ROM patches (0xFF65AC38, 0xFF633AF0) are valid only for the 5D3 1.2.3 */
    if (!is_camera("5D3", "1.2.3")) { printf("ui: only for 5D3 1.2.3 => disabled\n"); return 1; }
    cb_ext = cb_ext_now();   /* HDMI already at load => patch the master directly */
    cb_apply();
    hs_apply();   /* Canon bottom bar */
    hsz_lock();   /* config is loaded before init */
    if (ui_dl) ui_dl->init_done();   /* the kit measures the free patch table slots (ui loads last) - without the kit no extra patch/unpatch */
    ui_log("init");
    menu_add("Display", rb_menu, COUNT(rb_menu));   /* REC brightness (LCD) */
    menu_add("Display", ui_menu, COUNT(ui_menu));   /* Canon screen > 16:9 bars, Bottom bar */
    menu_add("Prefs", qb_menu, COUNT(qb_menu));     /* button shortcuts */
    menu_add("Movie", sh_menu, COUNT(sh_menu));     /* Shutter Lock */
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(ui_init)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW, key_raw, 0)  /* Q / RATE / Creative / M-Fn-LIGHT double press = selectable action */
    MODULE_CBR(CBR_SHOOT_TASK, rb_tick, 0)   /* REC brightness + button shortcuts */
MODULE_CBRS_END()


MODULE_CONFIGS_START()
    MODULE_CONFIG(cb_hide)
    MODULE_CONFIG(hs_mode)
    MODULE_CONFIG(rb_mode)
    MODULE_CONFIG(rb_user)
    MODULE_CONFIG(ui_hszoom)
    MODULE_CONFIG(ui_hszlvl)
    MODULE_CONFIG(qb_mode)
    MODULE_CONFIG(qm_btn)
    MODULE_CONFIG(crb_mode)
    MODULE_CONFIG(dbb_mode)
    MODULE_CONFIG(sh_lock)
    MODULE_CONFIG(sh_cust)
MODULE_CONFIGS_END()
