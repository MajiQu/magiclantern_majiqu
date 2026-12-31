/* lvfix_overlay.inc - one dynamic cover for every transition back into LV (included by lvfix.c after rr_busy; ticked from rl_task).
 * By design the cover watches whether the preview is configured and composed correctly; once it is, the cover lifts and stops.
 * It is used wherever we return to LV, also after REC: while it is up nothing can be clicked (PLAY ...) and the camera waits.
 * "Loading" is shown immediately (a ~1 s flash on a false episode is acceptable); the cover also covers the player Waiting state.
 *
 * Principle: the cover lifts on the predicate LV_COMPOSED (not on an owner) = BASE && STAB && MODE(target) && LIVE:
 *   BASE  lv, not paused, display on, no ML menu, no lv_bounce (lb_ph), no REC
 *   STAB  6804 and lv_dispsize unchanged for 2 ticks in a row (otherwise readiness and the liveness counter restart from zero)
 *   MODE  target = what Crop mood is supposed to run (not the momentary state => the transient x1 state on entry into 1x1 does not lift it):
 *         C13 1x3 FIRE: lvfix_fire_run_ok(6) (6 full develop frames in a row, measured 333 ms from the epoch); C13N 1x3 without FIRE: readout 1x3;
 *         C11A 1x1 a1: a1 ON && >= 3 frames (= a1c), FAULT => LV only; C11N 1x1 Centre: x5; C33 3x3: x1 && readout not 1x3; LIVE (photo etc.): BASE only
 *         OG 5.8K with preview from RAM (og2_overlay: Crop mood request on LCD && RAW video ON && not FAULT): as C33 && first finished OG2 frame
 *         (FAULT => LV only). Without this, Canon's native pink noise was visible for ~1 s after lifting (measured: C33 ready 1.3-1.4 s,
 *         live 2.2-3.2 s, OG2 start only +3.30-3.36 s after the cover began, settle 1.5 s). OG cap 9 s: 1x3 start -> 5.8K waits for
 *         mlv_lite OG1 (measured: OG1 +3.0 s, OG2 start +5.8 s, first frame ~+6.0 s + LIVE 0.4-0.6 s ~ 6.6 s); after an fps change / after REC
 *         the first frame comes at 3.4-4.1 s (measured).
 *   LIVE  >= 3 changes (address | fingerprint of 64 uncached samples) of the displayed buffer since BASE && STAB && MODE hold (as PC2 lvplay / LVG2)
 * Automatic entries: REC (end of clip: holds while the "Saving" lock rr_busy = !REC_READY is active, then LV_COMPOSED), LV (lv edge 0 -> 1 =
 * return from Canon MENU / PLAY), RESUME (end of an LV pause outside REC: powersave, leaving the ML menu with a change). The player (lvplay),
 * Applying (crop_rec cm_ov) and the boot screen cover the screen themselves: this service does NOT start while they cover and YIELDS as soon as
 * one of them starts - lvplay calls overlay_yield() before its own palette isolation (otherwise it would save our black values as Canon's originals).
 *
 * Mechanism (same as the lvplay cover): palette isolation (registers + Canon's table LCD_Palette[3c+2], which Canon and the core bmp_on reload
 * when the display turns on) => every index except our text KY_W/KY_G (0x1C/0x1D, unused by Canon) is covering black - nothing that ML, Canon
 * or anyone else draws into the BMP is visible and live LV does not shine through. If Canon changes the table under the cover => take it as the
 * original and isolate again. Text goes directly into the displayed BMP (real); full black only at the start, after a flip (real changed) or
 * damage (8 check points). HDMI (isolation does not cover it): full BMP black (bs_fill) + check points. While the cover is up the Canon gate is
 * closed and Global Draw is OFF (as on the boot screen); at the end both are restored + redraw.
 * End order: first the BMP (our text away), then Canon's palette, gate, GD, redraw.
 *
 * Safety: the tick runs only from rl_task BEHIND the power-switch guard (after fx_pwr_ev rl_task only sleeps) and stops itself on
 * ml_shutdown_requested => nothing after the power switch; no new task, no patch (slots are full), nothing in GUI hooks - keys only
 * "return 0" (lvfix_keypress). The power switch is not a key (gui-common.c passes it to Canon before the modules).
 * Log: 1 line per episode via fio_ok (not during REC, not after the power switch).
 * SPDX-License-Identifier: GPL-2.0-or-later */
#define KY_W 0x1C   /* white cover text (index unused by Canon) */
#define KY_G 0x1D   /* grey subtitle */
enum { KE_REC = 0, KE_LV, KE_RESUME, KE_MENU, KE_ZOOM, KE_ZRAM, KE_APPLY, KE_N };   /* KE_ZOOM (ZC1): zoom transition in 1x1 - "Loading 5x / 10x zoom" / "Loading live view";
                                     * KE_ZRAM (ZR1): back to x1 from a Canon zoom with the preview from RAM - "Loading live view" until its first frame;
                                     * KE_APPLY (AP1): takes over from "Applying settings" outside the ML menu */
extern int lvplay_busy(void) __attribute__((weak));   /* lvplay: session / Loading / mode switch by the player */
static struct semaphore *ky_sem = 0;   /* palette: tick (rl_task) vs overlay_yield (lvplay task) */
static volatile int ky_st = 0, ky_iso = 0, ky_ke = 0, ky_hd = 0, ky_gd = 0, ky_fb = 0, ky_drawn = 0, ky_tgt = 0;
static volatile uint32_t ky_t0 = 0, ky_tp = 0, ky_tok = 0, ky_real = 0, ky_ls = 0, ky_recseen = 0;
static volatile uint32_t ky_rdy_t = 0, ky_ziv_t = 0, ky_ziv = 0, ky_la = 0, ky_lh = 0, ky_r6 = 0, ky_ds = 0, ky_stab = 0;
static volatile uint32_t ky_rd = 0, ky_tab = 0, ky_dsp = 0, ky_re = 0, ky_bmpon = 0, ky_keys = 0, ky_ep = 0;
/* HDMI band probe (diagnostics: only with the debug kit "Log to card", RAM reads, no hook / task): on HDMI the BMP is 960x540
 * (x -120..839, y -30..509) but the damage check points (ky_bad) lie inside the LCD window 0..720 x 0..480. Seen on the camera: during
 * Loading the image stayed visible in the top and bottom bands. Each tick of a cover episode on HDMI samples 4 band points and 1 window
 * point in the REAL and the IDLE buffer: band not black in real = punched after our fill (H1); real black but idle not = HDMI shows the
 * idle buffer (H2); no episode at that moment = transition without this cover (H3). Per episode: [0] samples, [1] ticks with a band point
 * not black in real, [2] in idle, [3] window point not black in real, [4] in idle. */
static volatile uint32_t ky_pb[5];
static void ky_probe(void)
{
    static const short pt[4][2] = { { 360, -26 }, { 360, 506 }, { -116, 240 }, { 836, 240 } };
    const uint8_t *r = bmp_vram_real(), *i = bmp_vram_idle();
    if (!r || !i) return;
    uint32_t br = 0, bi = 0;
    for (int k = 0; k < 4; k++) { const int o = pt[k][0] + pt[k][1] * BMPPITCH; if (r[o] != COLOR_BLACK) br = 1; if (i[o] != COLOR_BLACK) bi = 1; }
    const int w = 360 + 100 * BMPPITCH;
    ky_pb[0]++; ky_pb[1] += br; ky_pb[2] += bi; ky_pb[3] += r[w] != COLOR_BLACK; ky_pb[4] += i[w] != COLOR_BLACK;
}
static volatile uint32_t ky_tmax[KE_N];
static volatile uint32_t ky_og_t = 0, ky_ogn = 0, ky_ogcap = 0;   /* OG target: time of the first OG2 frame in the episode (from ky_t0), episodes with target OG, of those ended by the cap (cumulative) */
/* Return from photo mode (lvfix_photo_gate): the LV cover of that return is plain black (no text / icon) and lifts only after the
 * full LV re-init (pg_rs_step) - before it the 1x3 preview was broken for ~1 s (shifted tiles, pink band; FX895 [M]). Cap: 6 s after
 * the (last) re-init, 12 s orphan guard (overlay_tick). */
static volatile int ky_photo = 0, ky_ph_pend = 0;
static volatile uint32_t ky_ph_ms = 0, ky_ph_end = 0, ky_ph_n = 0;
static volatile uint32_t pg_rs_req, pg_rs_t;   /* defined at pg_rs_step (lvfix.c): pending full LV re-init after the photo-mode return, end of the last re-init */
static uint32_t ky_orig[256];   /* Canon palette before isolation (1 kB .bss) */
int overlay_active(void) { return ky_st; }   /* export: ML drawing / lvplay / lvtest; informational only here */
/* Key lock: by design every one of our covers swallows keys, so nothing can be operated (and misused) under it. Covered here in
 * lvfix: this cover (ky_st), the intro screen (bs_active, cap 15 s) and the black 1x1 a1 cover (lvfix_a1cover, cap 5 s). Applying (crop_rec)
 * and Loading / Opening player (lvplay) lock by themselves. Not locked: button releases (otherwise Canon "holds" the half-shutter), anything
 * during REC (stopping a clip must never be blocked), the ML menu (covers yield to it). The power switch is not a key (gui-common.c passes
 * it before the modules). Every cover has its own cap => the lock is never permanent. Export for lvplay: tapi idle (T2 waits for the cover
 * to lift - the REC test uses a key, which the lock would otherwise swallow). */
static volatile uint32_t kl_eat[3];   /* swallowed: this cover / intro screen / a1c */
int overlay_keylock(void) { return ky_st ? 1 : (RECORDING || gui_menu_shown()) ? 0 : bs_active ? 2 : lvfix_a1cover ? 3 : 0; }   /* 0 = free, otherwise which cover */
static int kl_unpress(unsigned int k)
{
    return k == MODULE_KEY_UNPRESS_HALFSHUTTER || k == MODULE_KEY_UNPRESS_FULLSHUTTER || k == MODULE_KEY_UNPRESS_SET || k == MODULE_KEY_UNPRESS_UDLR
        || k == MODULE_KEY_UNPRESS_FLASH_MOVIE || k == MODULE_KEY_UNPRESS_DP;
}
/* MC1 (12.12.): closing the ML menu where the image after the menu is not composed yet (preview from RAM, a1, ...): the cover started
 * only at the first tick after the close (rl_task 10x/s) => 0-100 ms of Canon's native LV between the menu and the cover (seen as a blink).
 * Now the key hook only flags Trash and swallows it (lvfix_keypress); the tick isolates the palette first (whole screen black, the menu
 * too) and only then closes the menu (gui_stop_menu) => menu -> black -> Loading -> image. LCD only (HDMI: the palette does not cover).
 * lvfix_mc1: [0] requests [1] closes under the cover [2] closes without need (image composed) [3] dropped (menu already closed / REC / LV). */
static volatile uint32_t mc_pend = 0, ky_mc = 0;
volatile uint32_t lvfix_mc1[4] = { 0 };
/* ZR2: the ZR1 cover started at the first tick after Canon was back at x1 => ~200 ms of Canon's squeezed 1x3 image [measured 28.12.: x1 at
 * 46490 / 53260 ms, cover at 46690 / 53464 ms]. Now the magnifier key in 10x (swallowed, flag only) and the release of the half-shutter zoom
 * only request the return; the tick covers first and then switches to x1. Only when the x1 preview comes from RAM (zr_og).
 * lvfix_zr2: [0] requests [1] returns under our cover [2] returns without it (another cover) [3] dropped. */
static volatile uint32_t zr_pend = 0, ky_zr2 = 0;   /* ky_zr2 1 = the cover started in the zoom, Canon is not at x1 yet */
volatile uint32_t lvfix_zr2[4] = { 0 };
static inline int zr_og(void) { return og2_overlay() == 1; }
static inline void zr_req(void) { zr_pend = (uint32_t)get_ms_clock() | 1u; lvfix_zr2[0]++; }
/* BL1 (12.12., passive): LV on screen without any cover / menu while the image of the target mode is NOT composed = seen as a
 * blink of raw LV. Counted per tick (10x/s) in movie mode outside REC; episode = consecutive ticks; cause = last transition edge before it
 * (1 menu closed, 2 LV start, 3 LV resumed, 4 zoom back to x1, 5 mode change (6804), 6 another cover ended, 7 preview from RAM restarts, 0 none). lvfix_bl1: [0] ticks [1] episodes [2] longest
 * episode in ticks [3] cause of the last episode [4] episodes by cause bits (1 << cause) OR [5] tick number of the last episode start. */
#define BL_AUTO_MS 6000u   /* AUTO cover only this long after a transition edge (never in the middle of shooting) */
volatile uint32_t lvfix_bl1[10] = { 0 };   /* + [6] AUTO covers started by BL1 [7] MC1 covers forced by the target OG [8] covers ended by their cap [9] covers ended because the user zoomed in */
static int ky_zr_key(unsigned int k) { return ky_st && ky_ke == KE_ZRAM && k == MODULE_KEY_PRESS_ZOOMIN; }   /* ZR1: the magnifier passes under the zoom-return cover
                                     * (focus check again right away); the cover ends as soon as the zoom is on (overlay_tick) */

static uint32_t ky_val(int c) { return c == KY_W ? 0x03EB0000u : c == KY_G ? 0x03930000u : 0x03000000u; }   /* 0xAAYYUUVV: white Y 235, grey Y 147, covering black (as in the lvplay cover) */
static int ky_tab_ok(void) { return ((uint32_t)LCD_Palette[0] & 0xF0000000u) == 0xC0000000u; }   /* Canon table (register, -, value) is filled */
static void ky_pal(int iso)   /* call only under ky_sem; iso 1 = isolate (first time: save originals), 0 = restore Canon's originals */
{
    if (!ky_tab_ok()) return;
    for (int c = 0; c < 0x100; c++) {
        if (iso && !ky_iso) ky_orig[c] = (uint32_t)LCD_Palette[3 * c + 2];
        const uint32_t v = iso ? ky_val(c) : ky_orig[c];
        LCD_Palette[3 * c + 2] = (int)v;   /* Canon's table too: it is reloaded when the display turns on / the core bmp_on loads the same */
        EngDrvOut(LCD_Palette[3 * c], v); EngDrvOut(LCD_Palette[3 * c + 0x300], v);
    }
    ky_iso = iso;
}
static void ky_keep(void)   /* keep the isolation (from the tick): menu / HDMI => Canon palette; Canon changed the table / display / pause / overwritten shadow => again */
{
    static int ld = -1, lp = -1;
    if (!ky_sem || take_semaphore(ky_sem, 100) != 0) return;
    if (!ky_st) { give_semaphore(ky_sem); return; }   /* the episode was just ended by a yield (another task) => never isolate again */
    if (ky_hd || (gui_menu_shown() && !ky_mc) || !ky_tab_ok()) { if (ky_iso) ky_pal(0); give_semaphore(ky_sem); return; }   /* MC1: black also over the closing menu */
    if (!ky_iso) { ky_pal(1); ld = display_is_on() ? 1 : 0; lp = LV_PAUSED ? 1 : 0; give_semaphore(ky_sem); return; }
    int chg = 0;
    for (int c = 0; c < 0x100; c++) { const uint32_t t = (uint32_t)LCD_Palette[3 * c + 2]; if (t != ky_val(c)) { ky_orig[c] = t; chg = 1; } }
    if (chg) { ky_pal(1); ky_tab++; }
    else {
        const int d = display_is_on() ? 1 : 0, pz = LV_PAUSED ? 1 : 0;
        if ((ld >= 0 && d != ld) || (lp >= 0 && pz != lp)) { ky_pal(1); ky_dsp++; }
        else {
            const uint32_t v = (uint32_t)shamem_read(LCD_Palette[0]), vw = (uint32_t)shamem_read(LCD_Palette[3 * KY_W]);
            if ((v && v != ky_val(0)) || (vw && vw != ky_val(KY_W))) { ky_pal(1); ky_re++; }
        }
        ld = d; lp = pz;
    }
    give_semaphore(ky_sem);
}
/* MC2 (13.12.): the core closes the ML menu in LV with bmp_off() = palette_disable(1) (EVERY index transparent) for ~100 ms
 * (close_canon_menu: msleep 100) and bmp_on() after it => 1-2 frames of live LV through our black [M BL2 FX1011: 7 closes, 41-42 ms].
 * Muted beforehand (and isolated again right away) the core bmp_off is a no-op and its bmp_on reloads Canon's table = our black. */
static int ky_pm = 0;   /* MC2: we muted the BMP (only then the cover end may unmute it) */
static void ky_premute(void)
{
    if (!bmp_is_on() || !ky_sem || take_semaphore(ky_sem, 100) != 0) return;
    bmp_off(); ky_pm = 1; if (ky_st) ky_pal(1);
    give_semaphore(ky_sem);
}
static int ky_fg(int g) { return ky_iso ? (g ? KY_G : KY_W) : (g ? COLOR_GRAY(60) : COLOR_WHITE); }
static int ky_bad(void)   /* flip (the other buffer without text is on screen) or damaged check points => redraw everything */
{
    if ((uint32_t)bmp_vram_real() != ky_real) return 1;
    static const short px[8][2] = { { 4, 4 }, { 715, 4 }, { 4, 475 }, { 715, 475 }, { 360, 40 }, { 360, 440 }, { 100, 240 }, { 620, 240 } };
    for (int k = 0; k < 8; k++) if (bmp_getpixel(px[k][0], px[k][1]) != COLOR_BLACK) return 1;
    return bs_band_bad();   /* HDMI: bands outside the 720x480 window */
}
static void ky_draw(int full, uint32_t now)   /* full 1 = full black + subtitle, 0 = dots only; directly into the displayed BMP */
{
    static const char *const tx[KE_N] = { "Saving clip", "Loading live view", "Loading live view", "Loading live view", "Loading live view", "Loading live view", "Loading live view" };   /* generic text for entering LV; "Saving clip" after REC */
    const int f2 = FONT(FONT_MED, ky_fg(1), COLOR_BLACK);
    const char *t = ky_ke != KE_ZOOM ? tx[ky_ke < KE_N ? ky_ke : 0] : zc_kind == 1u ? "Loading 5x zoom" : zc_kind == 2u ? "Loading 10x zoom" : tx[KE_ZOOM];   /* zoom: 28.11. (10x -> full frame = live view) */
    if (full) {   /* by design: smaller grey text in the middle saying what happens; loading icon at the bottom centre */
        BMP_LOCK( bmp_draw_to_idle(0); bs_fill(COLOR_BLACK); )
        ky_real = (uint32_t)bmp_vram_real(); ky_rd++;
    }
    int bad = 0;
    BMP_LOCK( bad = ld_text(f2, 360, LD_TXT_Y, t, now, full); )   /* text + animated dots (without full only on a phase change) */
    if (bad) { if (&canon_gui_hold_c[0]) canon_gui_hold_c[8]++; ky_draw(1, now); return; }   /* text damaged (the check points leave out the middle) => everything again */
    BMP_LOCK( ld_spin(LD_SPIN_X, LD_SPIN_Y, ky_fg(1), ky_iso ? KY_G : COLOR_GRAY(40), now); )   /* grey (the isolated palette has only KY_W/KY_G) */
    ky_ls = now;
}
static int ky_target(void)   /* target = applied Crop mood mode (lvfix_tgt13 / x5_act), not the momentary LV state */
{
    if (!is_movie_mode()) return KT_LIVE;
    if (ky_st && ky_ke == KE_ZOOM && &crop_zm && crop_zm) return KT_ZM;   /* native zoom from the 1x1 full frame */
    if (lvfix_tgt13()) return lvfix_on ? KT_C13 : KT_C13N;
    const uint32_t w = x5_act();
    if (w) return x5_full(w) ? KT_C11A : KT_C11N;
    if (&crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5)) return KT_C11N;   /* 1x1 with Centre preview: there is no x5 set (x5_act 0), measured: target C33 ... ds 5 ... ended by CAP after 4.3 s
                                     * (mode 1x1 crop_preset 3, x5 0) */
    if (og2_overlay()) return KT_OG;   /* 5.8K / 5.7K 1.53 / 1x3 Full with preview from RAM => lift only with the OG2 image */
    return KT_C33;
}
static int c169_pend(void)   /* 1x3 Full from RAM in all ratios but 2.46: 1 = the LCD crop of the set is not applied yet (off on HDMI / after the ladder or 2 lost inits => nothing to wait for) */
{
    return c169_kind() && lvfix_c169_ok && !(c169_own && c169_app && (int)c169_k == c169_kind()) && c169_nb < 2u;
}
static int ky_mode_ok(int t, uint32_t r6)
{
    switch (t) {
        case KT_C13:  return lv_dispsize == 1 && IS13V(r6) && lvfix_fire_run_ok(6);
        case KT_C13N: return lv_dispsize == 1 && IS13V(r6);
        case KT_C11A: return lv_dispsize == 5 && ((a1a_st == A1A_ON && e3_done >= (ky_photo ? 36u : 3u)) || a1a_st == A1A_FAULT);   /* FAULT: a1 does not start => do not block until the cap.
                                     * Photo return: 36 frames (~1.5 s) - after the re-init the 1x1 image still settled for ~1 s after 3 frames
                                     * (new RAW buffer, zoom 1 -> 5) [M FX912 06.12. : ~1 s scrambled after the cover lifted at a1 3 frames] */
        case KT_C11N: return lv_dispsize == 5;
        case KT_C33:  return lv_dispsize == 1 && !IS13V(r6);
        case KT_OG:   return lv_dispsize == 1 && (RAM13 ? IS13V(r6) : !IS13V(r6)) && og2_overlay() == 2   /* readout of the target (1x3 Full from RAM: 1x3); first OG2 frame done (FAULT => do not block until the cap) */
                             && !c169_pend()   /* 1x3 from RAM but 2.46: also the LCD crop of the set applied
                             * (otherwise the cover lifted on the uncropped 2.46 image and the crop followed later - seen when switching by RATE) */
                             && (!ky_photo || (og2_on && e3_done >= (og2_k == 2u ? 30u : 10u)));   /* photo return: ~2 s of a running OG2 session - after the
                             * re-init OG2 stopped after 13 frames (reason 8, new RAW buffer) and Canon's top-only preview showed ~2 s [M FX914 06.12.]; FAULT => photo cap 6 s */
        case KT_ZM:   return lv_dispsize == 5 || lv_dispsize == 10;
        default:      return 1;
    }
}
int overlay_a1_tgt(void) { return ky_target() == KT_C11A; }   /* export (lvplay weak): target 1x1 with a1 (Full / Half ...); in 1x1 Centre a1 does not run (measured) */
int overlay_og(void) { return is_movie_mode() ? og2_overlay() : 0; }   /* export (lvplay weak): 0 = no preview from RAM, 1 = there will be one and the first frame is not done yet, 2 = done / FAULT
                                                                     * (player -> 5.8K: otherwise it lifted ~3.5 s before OG2) */
/* The one condition for the END of every cover (intro, this cover, black 1x1 cover a1c, return from the player, Applying): 1 = the preview of
 * target t will run, but its first frames are not done yet (they can be incomplete) => keep the cover. Preview from RAM: og2_boot_hold.
 * 1x1 (a1): A1_BOOT_N frames (0.5 s), the same margin (3 frames before: the LCD shows a frame a few frames after its capture). */
#define A1_BOOT_N 12u
static int ky_hold(int t)
{
    return t == KT_OG ? og2_boot_hold() : t == KT_C11A ? !(a1a_st == A1A_FAULT || (a1a_st == A1A_ON && e3_done >= A1_BOOT_N)) : 0;
}
int overlay_hold(void) { return is_movie_mode() ? ky_hold(ky_target()) : 0; }   /* export (lvplay weak) */
static uint32_t ky_disp(void) { const uint32_t p = MEM(0x24758u + (ho_ext ? 4u : 0u)); return (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? MEM(p + 4u) : 0u; }   /* displayed buffer (as LVG2) */
static int ky_ready(uint32_t now)   /* LV_COMPOSED; also tracks the readiness and liveness times (only reads RAM / shamem) */
{
    const uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u), ds = (uint32_t)lv_dispsize;
    const int zbusy = (ky_ke == KE_ZOOM && (zc_pend || !(&crop_zm_done && (int32_t)((uint32_t)crop_zm_done - ky_t0) >= 0)))   /* ZC1: crop_rec has not finished the transition yet */
                   || (ky_ke == KE_MENU && &crop_menu_close_relv && crop_menu_close_relv());   /* MC2: the re-init after the menu (bounce ~0.5 s after the close) is still coming */
    const int base = lv && !LV_PAUSED && display_is_on() && !gui_menu_shown() && !lb_ph && !RECORDING && !zbusy;
    if (!base || r6 != ky_r6 || ds != ky_ds) { ky_stab = 0; ky_rdy_t = 0; ky_ziv = 0; ky_la = 0; }
    else if (ky_stab < 1000u) ky_stab++;
    ky_r6 = r6; ky_ds = ds;
    ky_tgt = ky_target();
    if (!base || ky_stab < 2u || !ky_mode_ok(ky_tgt, r6)) { ky_rdy_t = 0; ky_ziv = 0; ky_la = 0; return 0; }
    if (ky_tgt == KT_OG && !ky_og_t) ky_og_t = now | 1u;   /* first OG2 frame in this episode */
    if (!ky_rdy_t) ky_rdy_t = now | 1u;
    const uint32_t a = ky_disp(); if (!a) return 0;
    const volatile uint32_t *q = (const volatile uint32_t *)((a & 0x1FFFFFFFu) | 0x40000000u);
    uint32_t h = 2166136261u; for (uint32_t i = 0; i < 64u; i++) h = (h ^ q[i * 977u]) * 16777619u;
    if (ky_la && (a != ky_la || h != ky_lh) && ky_ziv < 1000u) { ky_ziv++; if (ky_ziv == 3u) ky_ziv_t = now | 1u; }
    ky_la = a; ky_lh = h;
    return ky_ziv >= 3u && !ky_hold(ky_tgt);
}
/* AP1: "Applying settings" (crop_rec) ending outside the ML menu (quick menu) removed its black at once and this cover started at the next tick =>
 * 0-100 ms of raw LV between the two. Now crop_rec asks first (overlay_take): the tick starts this cover while Applying is still on the screen (the
 * isolated palette is black at once) or answers that the image is composed. ky_ap: 1 asked, 2 in work, 3 taken, 4 not needed; ky_ovr 1 = the patched
 * clrscr still belongs to the Applying under this cover (not another owner). */
static volatile uint32_t ky_ap = 0, ky_ovr = 0;
static int ky_foreign(void)   /* another cover / screen owner (they cover by themselves) */
{
    return bs_active || lvfix_hb2_quiet || ps.on || ps.ui_lock || (&lvplay_busy && lvplay_busy()) || (!ky_ovr && MEM((uint32_t)&clrscr) == 0xE12FFF1Eu) || FATAL_UP;   /* lvfix_hb2_quiet: boot restart at the intro end (HB2) is covered by the blanked display */   /* clrscr = bx lr: Applying crop_rec / Loading lvplay;
                                     * lv_bounce (fb_by_bounce, lb_ph) is not: it only closes the gate; post-REC restore runs under the cover */
}
     /* the line of the last episode waits to be written from the tick (the yield runs in the lvplay task) */
/* BL2 (13.12., passive, for lvtest): screen owner and whether the image of the target mode is composed, read once per sensor frame by the
 * lvtest transitions part (its CBR_VSYNC). The predicate part (MODE of the target as the cover lifts on it, target, normal zoom of the target
 * as BL1: not the user's magnifier) is computed in overlay_tick (rl_task, 10x/s) - the frame callback only reads RAM. Bits: [0] composed,
 * [1] this cover, [2] another cover (Applying / player / intro), [3] black a1c / r0 "No preview while recording", [4] normal zoom of the
 * target, [8..11] target KT_*. */
static volatile uint32_t ky_bl2c = 0;
int overlay_bl2(void)
{
    return (int)ky_bl2c | (ky_st ? 2 : 0) | (ky_foreign() ? 4 : 0) | ((lvfix_a1cover || r0_blk_on) ? 8 : 0);
}
#define ky_flush() DIAG_LOG(LVFIX_LOG_OVERLAY | (1 << 8), 0, 0, 0)
#define ky_log(why, now) DIAG_LOG(LVFIX_LOG_OVERLAY | (0 << 8), (uint32_t)(why), (now), 0)
static void ky_begin(int ke, uint32_t now)
{
    ky_ke = ke; ky_t0 = ky_tp = now | 1u; ky_tok = 0; ky_ep++; 
    ky_rdy_t = ky_ziv_t = ky_ziv = ky_la = ky_lh = ky_stab = ky_r6 = ky_ds = 0; ky_og_t = 0;
    ky_rd = ky_tab = ky_dsp = ky_re = ky_bmpon = ky_keys = 0; ky_drawn = 0; ky_tgt = ky_target();
    for (int k = 0; k < 5; k++) ky_pb[k] = 0;
    ky_hd = bs_hd(); ky_gd = 0;
    if (&kib_global_draw_lv) ky_gd = kib_global_draw_lv(0) & 1;   /* GD OFF (as on the boot screen): ML overlays do not draw over the cover (on HDMI they would be visible) */
    canon_gui_disable_front_buffer(0); ky_fb = 1;   /* Canon does not compose the GUI into the BMP (as the lvplay cover / cm_ov) */
    ld_hold(CANON_GUI_HOLD_LV, 2);   /* and nobody opens the gate until the end (the ML menu close, redraw, the end of a RAW clip did: focus box over the text) */
    ky_st = 1;
    ky_keep();   /* isolate BEFORE the first drawing => the whole screen is covering black immediately */
    if (display_is_on() && !gui_menu_shown()) { ky_draw(1, now); ky_drawn = 1; }
}
static void ky_end(const char *why, uint32_t now, int cap)   /* why "USURP" = handover to another owner: do not touch BMP, gate or redraw (the new owner draws) */
{
    if (!ky_st || !ky_sem) return;
    ky_mc = 0; ky_ovr = 0;   /* MC1, AP1 */
    const int yield = why[0] == 'U';
    if (!yield && !gui_menu_shown()) { BMP_LOCK( bmp_draw_to_idle(0); bs_fill(lvfix_a1cover ? COLOR_BLACK : COLOR_EMPTY); ) }   /* first remove our text (a1c in 1x1 keeps the black) */
    if (take_semaphore(ky_sem, 200) != 0) return;   /* (does not happen: only ky_keep / ky_end hold it, briefly) */
    if (!ky_st) { give_semaphore(ky_sem); return; }  /* the other side already ended it (tick vs yield) */
    ky_st = 0;                                        /* state and palette atomic with respect to ky_keep */
    if (ky_iso) ky_pal(0);
    give_semaphore(ky_sem);
    if (ky_pm) { ky_pm = 0; if (!bmp_is_on() && lv && !gui_menu_shown()) bmp_on(); }   /* MC2: our premute and the core did not unmute (menu close without bmp_on) => unmute with Canon's palette */
    ld_hold(CANON_GUI_HOLD_LV, 0);
    if (ky_fb) { if (!yield && !fb_by_bounce && !bs_active) canon_gui_enable_front_buffer(0); ky_fb = 0; }   /* yield: the new owner holds the gate (lvplay / cm_ov close it themselves) */
    if (ky_gd && &kib_global_draw_lv) kib_global_draw_lv(1);
    const uint32_t d = now - ky_t0;
    if (d > ky_tmax[ky_ke]) ky_tmax[ky_ke] = d;
    if (ky_tgt == KT_OG) { ky_ogn++; if (cap) ky_ogcap++; }
    if (cap) lvfix_bl1[8]++;
    if (ky_ke == KE_REC) { volatile uint32_t *r = lvfix_rrs;   /* REC cover result for lvtest (RAM only) */
        r[RRS_KT0] = ky_t0; r[RRS_KMS] = d ? d : 1u; r[RRS_KZIV] = ky_ziv_t ? ky_ziv_t - ky_t0 : 0u; r[RRS_KTOK] = ky_tok ? ky_tok - ky_t0 : 0u;
        r[RRS_KEND] = (uint32_t)(uint8_t)why[0]; r[RRS_KKEYS] = ky_keys; }
    ky_log(why, now); ky_gd = 0;
    if (ky_ke == KE_ZOOM) zc_tend = now;   /* ZC1: end of the zoom cover (kit line ZC1) */
    if (ky_photo) { ky_photo = 0; ky_ph_ms = d ? d : 1u; ky_ph_end = now | 1u; ky_ph_n++; pg_log = 1; }   /* PH1 line with the black time */
    if (!yield && !gui_menu_shown() && !lvfix_a1cover) redraw();   /* ML overlays + Canon GUI again (gate open); a1c keeps the black => no redraw (clrscr would erase it) */
}
/* export (lvplay weak): another screen owner starts - restore Canon's palette NOW (synchronously, under ky_sem), end the episode without drawing */
void overlay_yield(void)
{
    if (!ky_st || fx_pwr_ev || ml_shutdown_requested) return;
    
    ky_end("USURP", (uint32_t)get_ms_clock(), 0);   /* Canon palette under ky_sem => the caller saves the CORRECT originals right after */
}
/* export (crop_rec weak, AP1): called by Applying before it uncovers outside the ML menu (LCD). 1 = this cover has the screen (it ends with the
 * composed image and redraws itself), 0 = the image is composed / no answer within 300 ms => the caller uncovers as before. Blocks: task context only. */
int overlay_take(void)
{
    if (fx_pwr_ev || ml_shutdown_requested || ky_st || !ky_sem) return 0;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    ky_ap = 1u;
    while (ky_ap < 3u && (uint32_t)get_ms_clock() - t0 < (ky_ap == 1u ? 300u : 1000u)) msleep(10);
    const int o = cli(); const uint32_t r = ky_ap; ky_ap = 0; sei(o);
    return r == 2u || r == 3u;
}
static int ky_ap_asked(void) { const int o = cli(); const int q = ky_ap == 1u; if (q) ky_ap = 2u; sei(o); return q; }
#define ky_cfg_log(now) DIAG_LOG(LVFIX_LOG_OVERLAY | (2 << 8), (now), 0, 0)
static void overlay_tick(uint32_t now)   /* rl_task, behind the fx_pwr_ev guard (10x/s) */
{
    if (fx_pwr_ev || ml_shutdown_requested) return;   /* nothing after the power switch (no palette, no drawing, no log) */
    if (lvfix_ph_hold && (ky_st || ((int32_t)(pg_t_open - pg_t_close) > 0 && (int32_t)(now - pg_t_open) > 3000))) lvfix_ph_hold = 0;   /* already covered / 3 s safety (back in movie, no cover) */
    ky_flush();
    ky_cfg_log(now);   /* KRYT2 config line (KR1) = kit */
    static int lv_prev = -1, pz_prev = -1; static uint32_t po_seen = 0;
    if (po_seen != photo_open_n) { po_seen = photo_open_n; lv_prev = 0; pz_prev = 0; ky_ph_pend = 1; }   /* back from photo mode (lvfix_photo_gate) = fresh LV start => LV cover (black, until the re-init) */
    const int lvn = lv ? 1 : 0, pzn = LV_PAUSED ? 1 : 0;
    const int e_lv = lv_prev == 0 && lvn, e_pz = pz_prev == 1 && !pzn;
    int ph = 0; if (e_lv) { ph = ky_ph_pend; ky_ph_pend = 0; }   /* the photo-mode return is consumed by its LV edge (episode started or not) */
    lv_prev = lvn; pz_prev = pzn;
    static int ds_prev = 1; const int dsn = lv_dispsize;   /* ZR1: edge = back to x1 from a zoom (half-shutter zoom, magnifier key, test) in running LV */
    const int e_zr = lvn && !pzn && ds_prev != 1 && dsn == 1; ds_prev = (lvn && !pzn) ? dsn : 1;
    if (dsn == 1 && zm2_k && (int32_t)(now - zm2_k) > 700) zm2_k = 0;   /* magnifier left (700 ms = Canon has not switched yet) */
    static int mn_prev = 0; const int mnn = gui_menu_shown() ? 1 : 0, e_mn = mn_prev && !mnn; mn_prev = mnn;   /* edge: ML menu closed */
    const int e_rec = rr_recend && rr_recend != ky_recseen; if (e_rec) ky_recseen = rr_recend;
    static uint32_t bl_cause = 0, bl_r6 = 0, bl_run = 0, bl_tick = 0, bl_t = 0; static int bl_fg = 0;   /* BL1 */
    int bl_auto = 0;   /* AUTO: raw LV within BL_AUTO_MS after a transition => cover now */
    {   const uint32_t r6n = (uint32_t)shamem_read(0xC0F06804u); const int fg = ky_foreign() ? 1 : 0;
        static int og_prev = 0; const int ogk = og2_overlay(), e_og = og_prev == 2 && ogk == 1; og_prev = ogk;   /* 7: the preview from RAM restarts (LV pause/resume or
                                     * a bounce inside one blocking call is not seen by this 10x/s tick; raw 1x3 showed 2.1 s [M BL2 FX1011 restart LV]) */
        const uint32_t c = e_mn ? 1u : e_lv ? 2u : e_pz ? 3u : e_zr ? 4u : (bl_r6 && r6n != bl_r6) ? 5u : (bl_fg && !fg) ? 6u : e_og ? 7u : 0u;   /* 6 = another cover ended (Applying / player / intro) */
        if (c) { bl_cause = c; bl_t = now | 1u; }
        bl_r6 = r6n; bl_fg = fg; bl_tick++;
        const int t = ky_target(), dsok = (t == KT_C11A || t == KT_C11N) ? lv_dispsize == 5 : (t == KT_ZM) ? 0 : lv_dispsize == 1;   /* the user's zoom (magnifier, focus) is not a blink */
        const int vis = !ky_st && is_movie_mode() && lv && !LV_PAUSED && display_is_on() && !gui_menu_shown() && !RECORDING && !fg && !lvfix_a1cover && !lb_ph && !zc_pend && dsok && !r0_blk_on;   /* r0: black "No preview while recording" (PREPARING..STOPPED) covers */
        const int mok = ky_mode_ok(t, r6n);
        ky_bl2c = (mok && !ky_hold(t) ? 1u : 0u) | (dsok ? 16u : 0u) | ((uint32_t)t << 8);   /* BL2 (lvtest): predicate part, read per frame */
        if (vis && !mok) {   /* raw LV on screen */
            bl_auto = bl_t && (int32_t)(now - bl_t) < (int32_t)BL_AUTO_MS;
            lvfix_bl1[0]++;
            if (!bl_run) { lvfix_bl1[1]++; lvfix_bl1[3] = bl_cause; lvfix_bl1[4] |= 1u << bl_cause; lvfix_bl1[5] = bl_tick; }
            if (++bl_run > lvfix_bl1[2]) lvfix_bl1[2] = bl_run;
        } else bl_run = 0;
    }
    if (mc_pend) {   /* MC1: Trash in the ML menu (key hook flag = its time); the key was swallowed => the menu is closed here in every case */
        const uint32_t tq = mc_pend; mc_pend = 0;
        if (!gui_menu_shown() || (int32_t)(now - tq) > 1000) lvfix_mc1[3]++;   /* menu gone / stale request (rl_task skipped the tick, e.g. photo mode) => nothing */
        else if (lv && !LV_PAUSED && !RECORDING && is_movie_mode() && !ky_st && !ky_foreign() && !bs_hd()
                 && (ky_target() == KT_OG || !ky_mode_ok(ky_target(), (uint32_t)shamem_read(0xC0F06804u))
                     || (&crop_menu_close_relv && crop_menu_close_relv()))) {   /* MC2: crop_rec re-inits LV after the close (change / 1x3 bounce)
                                     * => black first [M BL2: menu -> image 40-380 ms -> black of the re-init -> image] */   /* preview from RAM: it restarts after the menu in any case
                                     * (FX999 T2: composed at the close, then 1.9 s of raw LV) => always covered */
            if (ky_target() == KT_OG) lvfix_bl1[7]++;
            ky_mc = 1; ky_begin(KE_MENU, now); lvfix_mc1[1]++;   /* palette isolated over the menu (ky_keep with ky_mc) => black */
            ky_premute();   /* MC2: the core bmp_off of the menu close must not turn the palette transparent */
            gui_stop_menu();
        } else { gui_stop_menu(); lvfix_mc1[2]++; }
    }
    if (zr_pend) {   /* ZR2: back to x1 from a Canon zoom with the preview from RAM - cover first, then the switch */
        const uint32_t tq = zr_pend; zr_pend = 0;
        if (!lv || LV_PAUSED || !is_movie_mode() || RECORDING || gui_menu_shown() || lv_dispsize == 1 || (int32_t)(now - tq) > 1000) lvfix_zr2[3]++;
        else {
            const int own = !ky_st && !ky_foreign();
            if (own) { ky_begin(KE_ZRAM, now); ky_zr2 = 1; }
            lvfix_zr2[own ? 1 : 2]++;
            int z = 1; prop_request_change(PROP_LV_DISPSIZE, &z, 4);   /* without waiting: the ticks must go on and keep the palette of the cover */
            return;
        }
    }
    if (zc_pend) {   /* ZC1: zoom request from the key hook / hz_step - cover first, then crop_rec */
        if (!lv || !is_movie_mode() || RECORDING || gui_menu_shown() || FATAL_UP) zc_pend = 0;   /* drop (no hand-over) */
        else if (ky_st || ky_foreign()) zc_go(now, 2u);   /* already covered (another episode / another owner) */
        else { zc_kind = zc_pend; ky_begin(KE_ZOOM, now); zc_go(now, ky_drawn ? 1u : 0u); }   /* ky_begin isolates + draws synchronously (text by zc_kind) */
        if (!ky_st) return;
    }
    if (ky_ovr && MEM((uint32_t)&clrscr) != 0xE12FFF1Eu) ky_ovr = 0;   /* AP1: Applying is gone */
    if (!ky_st) {
        if (ky_ap_asked()) {   /* AP1 */
            const int t = ky_target();
            if (lv && is_movie_mode() && !RECORDING && !gui_menu_shown() && (!ky_mode_ok(t, (uint32_t)shamem_read(0xC0F06804u)) || ky_hold(t))) { ky_ovr = 1u; ky_begin(KE_APPLY, now); ky_ap = 3u; return; }
            ky_ap = 4u;
        }
        if (!is_movie_mode() || RECORDING || gui_menu_shown() || ky_foreign()) return;
        if (e_rec) ky_begin(KE_REC, now);
        else if (e_lv) { ky_photo = ph; ky_begin(KE_LV, now); if (ph) lvfix_ph_hold = 0; }   /* photo return: the cover is up => crop_rec may apply 1x1 now */
        else if (e_pz) ky_begin(KE_RESUME, now);
        else if (e_mn && lvn && !pzn && og2_overlay() == 1) ky_begin(KE_MENU, now);   /* after the menu in 5.8K Canon's pink noise showed for ~2 s until OG2 started again (measured): under the menu OG2 stands still
                                     * => cover until the first RAM frame (target OG, cap 9 s); FAULT / no preview => nothing */
        else if (e_zr && og2_overlay() == 1) ky_begin(KE_ZRAM, now);   /* ZR1: the zoom stopped the preview from RAM; until it started again (>= 1.5 s of calm + 1st frame)
                                     * Canon's native squeezed 1x3 image showed => cover until the first RAM frame (target OG, cap 9 s); Full LL / no RAM => nothing */
        else if (bl_auto) { ky_begin(KE_LV, now); lvfix_bl1[6]++; }   /* AUTO (BL1): raw LV after a transition that no entry covered (mode change after Applying,
                                     * menu close via half-shutter, ...) => cover until the image is composed (cap as LV) */
        return;
    }
    /* episode running */
    bl_t = 0;   /* AUTO needs a NEW transition edge after this episode (a cover ended by its cap must not start again on the same edge) */
    if (RECORDING) { ky_end("REC", now, 0); return; }   /* new clip (do not cover the preview during REC; BMP drawing during REC risks an ASSERT) */
    if (ky_foreign()) { overlay_yield(); return; }          /* another cover took over the screen */
    if (gui_menu_shown()) { if (ky_mc && (int32_t)(now - ky_t0) < 1500) { ky_keep(); return; }   /* MC1: the menu is closing under the black */
                            ky_end("MENU", now, 0); return; }   /* the ML menu must be visible */
    ky_mc = 0;   /* MC1: menu closed => normal palette rules again */
    if (ky_ke != KE_ZRAM || lv_dispsize == 1 || (int32_t)(now - ky_t0) > 1000) ky_zr2 = 0;   /* ZR2: at most 1 s for the switch to x1 */
    if (ky_ke == KE_ZRAM && lv_dispsize != 1 && !ky_zr2) { ky_end("ZOOM", now, 0); return; }   /* ZR1: zoomed in again under the cover => show the zoom; new episode on the way back */
    if (bs_hd() != ky_hd) { ky_end("VIDEO", now, 0); return; }   /* HDMI connected / disconnected */
    if (e_lv || e_pz || lb_ph) ky_tp = now | 1u;      /* new reconfiguration trigger => cap counted from it */
    ky_keep();
    if (display_is_on()) {
        if (!bmp_is_on()) { bmp_on(); ky_bmpon++; ky_keep(); }   /* the core bmp_on restores Canon's palette => isolate again right away (ky_keep detects the shadow) */
        const int flip = ky_drawn && (uint32_t)bmp_vram_real() != ky_real, bad = ky_drawn && !flip && ky_bad();
        if (&canon_gui_hold_c[0]) { canon_gui_hold_c[8] += bad; canon_gui_hold_c[9] += flip; }
        if (!ky_drawn || flip || bad) { ky_draw(1, now); ky_drawn = 1; }
        else if (now - ky_ls >= 175u) ky_draw(0, now);
        if (ky_hd && DBG(DBG_LOG) && !gui_menu_shown()) ky_probe();   /* diagnostics only (kit); the tick already stops after the power switch */
    }
    const int rdy = ky_ready(now);
    const int own = ky_ke == KE_REC ? !rr_busy(now) : ky_photo ? !pg_rs_req : 1;   /* REC: the camera is not ready while the "Saving" lock is active;
                                     * photo return: not before the full LV re-init has run (pg_rs_req cleared) */
    if (own && !ky_tok) { ky_tok = now | 1u; if ((int32_t)(ky_tok - ky_tp) > 0) ky_tp = ky_tok; }
    if (own && rdy) { ky_end("LV", now, 0); return; }
    if (own && zm2_k && lv_dispsize != 1 && ky_tgt != KT_C11A && ky_tgt != KT_C11N && ky_tgt != KT_ZM) {   /* the user zoomed in: the x1 image this cover waits for cannot come. The magnifier key stops the
                                     * preview (RAM / FIRE) before Canon switches to 5x, so AUTO (BL1) started a cover in between and it stayed until the cap: 9.2 s of black with locked keys after
                                     * one press (4.1 s with the live preview) [measured]. Targets with a normal zoom of 5x (1x1) are not concerned */
        lvfix_bl1[9]++; ky_end("ZOOM", now, 0); return; }
    if (own && ky_ke == KE_REC && canon_left_lv()) { lvfix_kp1[2]++; ky_end("CANON", now, 0); return; }   /* playback / Canon menu: no live view to wait for */
    if (ky_photo && ((own && pg_rs_t && (int32_t)(now - pg_rs_t) > 6000) || (int32_t)(now - ky_t0) > 12000)) { ky_end("CAP", now, 1); return; }   /* photo return: at most 6 s of black after the (last) re-init; 12 s orphan guard */
    const int32_t cap = ky_tgt == KT_C11A ? 5000 : ky_tgt == KT_OG ? 9000 : 4000;   /* OG 9 s (see KT_OG above) */
    if (own && (int32_t)(now - ky_tp) > cap) { ky_end("CAP", now, 1); return; }
    if ((int32_t)(now - ky_t0) > (ky_ke == KE_REC ? 40000 : 20000)) ky_end("CAP20", now, 1);   /* orphan guard: never permanent (REC: up to RR_CAP_FIN_MS 35 s + 4 s LV) */
}
