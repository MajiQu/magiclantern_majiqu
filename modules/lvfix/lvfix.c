/*
 * lvfix -- live view preview fix for the Canon 5D Mark III 1.2.3 (Magic Lantern module).
 *
 * Makes the anamorphic 1x3 (5.7K) live view preview usable (whole scene, HW desqueeze, black bars: the "FIRE" preview set)
 * and hosts the related preview paths of the Crop mood modes: x5, preview from RAM (open gate / full-res), HDMI / AV handling,
 * boot screen and the covers shown during transitions. Works with crop_rec (sensor readout, mode choice), mlv_lite (recording)
 * and lvplay (in-camera player, interface lvfix_api.h). Diagnostics live in the separate debug kit (lvdbg / lvtest), which reads
 * lvfix state through lvfix_diag.h and the generated table lvfix_dst.h.
 *
 * Switch "1x3 LV fix" (config lvfix.on39): OFF = all hooks passive (native asintes_orig behaviour).
 *
 * Addresses used throughout:
 *   0x01E8053C +0x28 / +0x2c = req / app (lv_path_transition_busy() is req != app); +0x10 = mi1 mode index (x1 = 1, x5 = 5, x10 = 6)
 *   C0F06804 = readout (3x3 = 0528011b, 1x3 = 0962011b, x5 = 056601eb); C0F08184 = HIV window V; C0F38024 = preview window on the RAW buffer
 *   C0F11394 = develop OUT; C0F1A00C = resizer input; C0F11548/4C/5C = LESRSZ instance 4 (state / ratio / size);
 *   C0F11AC8/CC = display resizer (bypass in x1); C0F3B054 = compositor window; g_config[0]/[1] = gate of the EEKO quad.
 *
 * Note: ML snprintf supports only %d %x %08x %s -- no %u and no widths such as %-8d.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <mem.h>
#include <exmem.h>
#include <menu.h>
#include <config.h>
#include <vram.h>
#include "boot_screen.h"   /* core boot screen (take-over, release name, palette) */
#include "lvfix_api.h"   /* interface for lvplay (player); task / ld_dots helpers */
#include "lvfix_mode.h"  /* preview mode descriptor */
/* Two 1x3 modes: 24p (lm_1x3_24) and exactly 25.000 fps (lm_1x3_25, 2296 readout lines). The active one follows crop_rec crop_p25
 * (the setting applied at LV start / zoom; crop_rec writes 6804 / HEAD3 / timers from the same value => descriptor and live readout
 * never diverge); without crop_rec (weak symbol) = 24p.
 * The te2 LCD lines (EEKO reads them only at path init) are prepared for the TARGET setting (crop_p25_req) while LV is still running
 * => lm_te2 + export lvfix_te2m (crop_rec waits for it before the re-init). */
extern int __attribute__((weak)) crop_p25, __attribute__((weak)) crop_p25_req;
static inline const struct lvfix_mode *lm_app(void) { return (&crop_p25 && crop_p25 == 1) ? &lm_1x3_25 : &lm_1x3_24; }       /* applied mode (substituted in the hooks) */
static inline const struct lvfix_mode *lm_req(void) { return (&crop_p25_req && crop_p25_req == 1) ? &lm_1x3_25 : &lm_1x3_24; }   /* target setting (te2 before the re-init) */
/* LM = cached copy of lm_app(): lm_sync() at the entry of every hook (rov_hook_b, engio_hook_b, edo/sed/ssd/sslt, display filter -- after
 * the fast returns during REC) and at the top of the ctl_task / rl_task loops and the API => one pointer load per use (otherwise crop_p25 +
 * the selection were expanded at every use: hooks +24 % code). */
static const struct lvfix_mode * lm_c = &lm_1x3_24;
static inline void lm_sync(void) { lm_c = lm_app(); }
#define LM (lm_c)
static const struct lvfix_mode * volatile lm_te2 = &lm_1x3_24;   /* mode the te2 LCD lines are written for (= next path init) */
volatile uint32_t lvfix_te2m = 0xFFu;   /* export for crop_rec: 0 = te2 for 1x3 24p, 1 = for 25 fps, 0xFF = te2 native / not prepared */
static volatile uint32_t p25x_te2n = 0;  /* how many times te2 was rewritten for the other 1x3 mode (KONFIG line) */

static volatile uint32_t pm_n = 0, hd_lastwin = 0;
 

/* Preview recovery after recording. mlv_lite restarts LV after every clip (cleanup: hack_liveview(1) + ResumeLiveView); after an LV
 * start the 1x3 preview may come up unhealthy (BOOTFIX: develop ~6 full fps). At power-on the boot screen fixes this with a reinit,
 * after REC nothing did (preview watchdog off) => the 2nd clip with spanning was broken (also without SD overclock).
 * After MLV_REC_EVENT_STOPPED measure the health (same criterion as the boot screen) and reinit an unhealthy preview (lv_bounce).
 * The result goes to the LVR line of the clip. */
static volatile uint32_t pr_state = 0, pr_t = 0, pr_cbr = 0, pr_n = 0, pr_bounce = 0, pr_full0 = 0, pr_rows0 = 0, pr_full1 = 0, pr_why = 0;
static volatile uint32_t pr_pyr0 = 0, pr_pyr1 = 0;   /* pyramid repeats per second at the 1st check / after the last reinit */
static volatile uint32_t rr_recend = 0;   /* end time of the last REC ("Please wait" lock) */
/* Clip-end state for REC_READY: the mlv_lite callbacks only count / store the time (evaluated by rr_why / rr_tick in rr_busy). Counters
 * instead of flags: neither a failed start (Raw detect error = PREPARING + STOPPED without REC) nor Movie Restart (PREPARING before the
 * STOPPED of the previous clip) can confuse them. */
static volatile uint32_t rr_np = 0, rr_ns = 0, rr_npl = 0, rr_raw = 0, rr_stop_t = 0, rr_m0 = 0;   /* PREPARING / STOPPED since power-on, rr_np at REC end, clip was RAW, time of STOPPED, mlvl_mem[0] at STOPPED */
static volatile uint32_t lvfix_rrs[RRS_N] = { 0 };   /* state of the last post-REC lock episode (lvfix_api.h RRS_*) -- RAM only, read by lvtest */
#include <raw.h>
/* Menu switch: LV fix 1x3 ON/OFF. OFF = all hooks passive, te2 lines + histogram window restored => native asintes_orig
 * behaviour (for comparing recordings). The change takes full effect after an LV restart. */
static CONFIG_INT("lvfix.on39", lvfix_cfg, 1);   /* config key "lvfix.on39", default ON */
/* lvfix is active ONLY when crop_rec targets 1x3 (crop_preset_index = effective preset of Crop mood / Presets, 1 = 1x3 5.7K).
 * Measured: an LV restart from 1x3 into 3x3 with lvfix active => display frozen (vram); with lvfix switched OFF in the menu the same
 * restart is clean. So a target change does exactly what a manual "1x3 LV fix" OFF does: lvfix_off_tick restores the RAM changes,
 * the hooks are gated by lvfix_on, ctl_apply does not arm (no re-arm in native = 3x3 without desqueeze).
 * Without crop_rec (weak symbol 0) see lvfix_tgt13. */
/* === External output (HDMI / AV) => lvfix passive ===
 * Everything lvfix changes in LV assumes the LCD: te2 LCD line, bars_fill into 4 fixed LCD buffers, LAD watches LCD EDMAC ch5,
 * histogram window 720; none of it was validated on HDMI. Detection = RAW Canon properties (the ML core zeroes ext_monitor_hdmi and
 * hdmi_code while mirroring on 1.2.3): PROP_HDMI_CHANGE buf[0] (connected), PROP_USBRCA_MONITOR buf[0] (AV output) + core
 * ext_monitor_hdmi (in case the module did not get the initial value); PROP_HDMI_CHANGE_CODE and PROP_HOUTPUT_TYPE only for the HDMI1
 * log line. The handler only stores + recomputes (never block the Canon property task); nothing after the power switch.
 *   ho_ext    = raw flag, valid immediately, also during REC: CPU LCD writes (bars_fill, x5 bars) and LAD / ch5 safety.
 *   lvfix_ext = effective gate (lvfix_on = 1x3 FIRE, crop_rec 1x1 => Centre = native x5, lvplay): connect applies immediately but NOT
 *               during REC (the clip settings must not change mid-clip); disconnect only when LV is stopped (Canon MENU / PLAY / mode
 *               change) => the next LV start behaves like "1x3 LV fix" OFF -> ON. */
static volatile uint32_t ho_conn = 0, ho_code = 0, ho_hout = 0, ho_rca = 0, ho_ev = 0, ho_ext = 0, ho_lad = 0, ho_bars = 0;   /* ho_lad/ho_bars: LAD ticks and bar clears suppressed */
volatile uint32_t lvfix_ext = 0;   /* export (crop_rec, lvplay); bit 0 HDMI, 1 AV, 2 ML ext_monitor_hdmi, 3 EEKO/Evf path, 4 HPD HDMI, 5 HPD AV */
/* === Output verified from the te2 line ===
 * Measured (197 starts): the module does NOT receive PROP_HDMI_CHANGE at start-up (0 events -- Canon does not resend the initial value to
 * a late registration) and the core zeroes ext_monitor_hdmi while mirroring => with HDMI connected already at power-on lvfix_ext could be
 * 0 and crop_rec entered x5 with the X5T1 set (te2 and HDMI lines); a 1st start with HDMI froze in 1x1 3.3K.
 * Independent check: the te2 line EEKO currently uses (state 0x01E8053C +0x10/+0x14 = mi1/mi2, uncached; LCD measured x1 1/4, x5 5/0,
 * x10 6/0; ROM: VramType => mi2: HDMI 1080 x1 0, HDMI info 1, 480p/AV 2/3). hp_ext: x1 with mi2 != 4, or magnified with mi2 1..3
 * (magnified with 0 = LCD and HDMI 1080 alike => no change). hp_lcd: verified x1 (1,4). A change needs 2 equal reads (100 ms; no torn
 * pair during x1 <-> x5). An output property event => verify again.
 * Further sources (ROM): HPD = storage of the Canon master property [FF0CB824..888 registers 0x80030018 -> 0x23E6C, 0x8003002C -> 0x23E74;
 * HPD task from 70 ms after power-on, GPIO once per 50 ms] => physical HDMI / AV even BEFORE the LV start and also while mirroring
 * (bit 4/5, only value exactly 1); OutputType of the Evf path PathDriveMode+0x28 = 0x5643C [ROM ff180fbc; measured 5111x 0 on LCD]
 * (bit 3, only when +0x10 is 0x10000/0x50000/0xA0000). The LCD check does not depend on PDM (external leg only). gmt+0x120 (GUI request)
 * is only logged. */
static volatile uint32_t hp_ext = 0, hp_lcd = 0, hp_hw = 0, hp_mi = 0xFFFFFFFFu, hp_cand = 0xFFFFFFFFu, hp_n = 0, hp_logq = 0, hp_bad = 0;
#define HP_HPD_HDMI 0x23E74u   /* master PROP_HDMI_CHANGE (1 = connected) */
#define HP_HPD_AV   0x23E6Cu   /* master PROP_USBRCA_MONITOR */
#define HP_PDM_ZOOM 0x56424u   /* PathDriveMode+0x10 */
#define HP_PDM_OUT  0x5643Cu   /* PathDriveMode+0x28 = OutputType of the path (0 LCD, 1/2 AV, 3/4 HDMI 1080, 7/8 480p/576p) */
static inline uint32_t hp_phys(void) { return (MEM(HP_HPD_HDMI) == 1u ? 0x10u : 0u) | (MEM(HP_HPD_AV) == 1u ? 0x20u : 0u); }
static inline uint32_t hp_pdm(void) { const uint32_t z = MEM(HP_PDM_ZOOM), o = MEM(HP_PDM_OUT); return ((z == 0x10000u || z == 0x50000u || z == 0xA0000u) && o <= 9u) ? o : 0xFFu; }
int lvfix_out_lcd(void);   /* export (defined at hp_tick) */
/* === Crop mood -> "HDMI preview": Native (default) / Same as LCD (TEST) ===
 * ROM VRAM_SetVramPathParam FF343F98: EEKO cmd2 ALWAYS gets TFT = 1 and HDMI = 1; the HDMI image = CANVAS branch (+0x1C, FUN_01e1744c,
 * source st+0x64) of the te2 line (mi1, mi2), mi2 from VramType: 0/9 -> 4 (TFT), 3 -> 0 (1620x1080 @150,0), 4 -> 1 (1320x880 @300,48),
 * 1/7 -> 2 (656x388 @32,24), 2/8 -> 3 (656x466 @32,36).
 * Same as LCD (TEST): the 1x3 preview stays on with HDMI (lvfix_ext13 without the HDMI bit); when the 1x3 preview is prepared (ctl_apply)
 * the lines (1,0..3) are prepared EXACTLY like LCD (1,4) + canvas ratios (h2_canvas; emulation: 0 asserts, canvas inside the native
 * rectangle). Placement (+0xD8..+0xE0) and H direction (+0x4C >= +0x48) stay native -- EEKO reads them EVERY frame (FUN_01e1827e /
 * FUN_01e1866a) => a write while running would miss the init. 1x1 (x5) and AV stay Native; mirroring on 1.2.3 = (1,4). */
extern int __attribute__((weak)) crop_mood_hdmi2(void);   /* crop_rec Crop mood -> HDMI preview: 0 Native, 1 Same as LCD, 2 Fill width */
static volatile uint32_t h2_on = 0;          /* setting captured in h2_tick (only when nothing is prepared: te2p_n 0) */
static volatile uint32_t te2p_n, h2_n;       /* defined below (te2 / HDMI line preparation) */
static volatile uint32_t h2_bad = 0;         /* preparation did not find all 4 HDMI lines (key) => Native until the setting changes (no prepare <-> restore loop) */
static volatile uint32_t lvfix_ext13 = 0;    /* gate of the 1x3 preview: = lvfix_ext; with Same as LCD without the HDMI bits (0, 2) */
volatile uint32_t lvfix_h2 = 0;              /* export for crop_rec (message): 1 = HDMI with the 1x3 preview (Same as LCD) */
static void ho_upd(void)   /* from the prop handler (RAM only) and from rl_task 10x/s */
{
    const uint32_t e = (ho_conn ? 1u : 0u) | (ho_rca ? 2u : 0u) | (ext_monitor_hdmi ? 4u : 0u) | (hp_ext ? 8u : 0u) | hp_hw;
    ho_ext = e;
    if (RECORDING) return;
    if (e) lvfix_ext = e;
    else if (lvfix_ext && (!lv || LV_PAUSED)) lvfix_ext = 0;
    lvfix_ext13 = (h2_on && !h2_bad && (!te2p_n || h2_n == 4u)) ? (lvfix_ext & ((lvfix_ext & 0x15u) ? 0x22u : 0x2Au)) : lvfix_ext;   /* Same as LCD: HDMI keeps the 1x3 preview (AV does not), but only when
                    * the preview is prepared with ALL 4 HDMI lines (otherwise (1,j) native + EEKO crop patch => LCD branch 0x0 => Native);
                    * HDMI certain (bits 0/2/4) => only AV (1/5) remains; path only (bit 3) without HDMI (may be AV) => Native */
    lvfix_h2 = (h2_on && (lvfix_ext & 0x15u) && !(lvfix_ext & 0x22u)) ? 1u : 0u;
}
#define lvfix_on (lvfix_cfg && !lvfix_ext13 && lvfix_tgt13())
/* Player in NATIVE 1080p (Crop mood 3x3 "1080p 3:2" = crop_rec OFF, 6804 0x0528011B, lvfix_on 0).
 * Same HW path as 1x3 (decode => DSUNPACK => Shrek IN-A => SSLT => develop => LCD), but the geometry is NOT the 1x3 FIRE constants:
 * IN-A pad = native shadow + 3 lines (same relation as 1x3: 0x08E50002 -> 0x08E80002, 0x08E80000 -> 0x08EB0000),
 * RD lines = H + 62 (1x3: 2280 + 62 = 2342), pyramid sets A/B learned from the develop messages before the test (no FIRE pool in native).
 * hw_nat = the session runs in native; all 1x3 path values stay unchanged when hw_nat == 0. */
static volatile int pn_learn = 0;
static volatile uint32_t pn_80 = 0, pn_88 = 0, pn_90 = 0, pn_94 = 0;   /* native IN-A shadow before the test */
static volatile uint32_t pn_L0[2], pn_nL = 0, pn_span = 0;             /* L0 addresses of sets A/B (develop message +0x1C) */
/* Substituting every frame (~4 fields) caused strobing. In native Canon ALTERNATES the sets (Shrek writes one, develop reads the finished
 * one from the previous frame) => substitute only when Shrek writes the same set twice in a row (as in 1x3 FIRE). Per-frame log for checks. */
static volatile uint32_t pn_prev = 0, pn_same = 0, pn_chg = 0, pn_eq = 0;
/* PN2 (07.12.2026): per-session decision from the first PN_STUCK_N classified STOPs. 1 = Shrek writes the SAME set every frame (Canon 720p
 * HFR / HP1 B: same 285-351x, change 0-2x [M FX923 P00-P04]; develop kept reading the other set 0x0CE00000 while Shrek wrote 0x12000000 =>
 * the LCD showed one still frame for the whole playback, PB2D 0 changes in 6/6 sessions = observed 6/6) => substitute every frame like
 * 1x3 FIRE. 2 = the sets alternate (native 1080p: same 0-3x, change 141-145x [M FX919 / FX922]; native 720p) => never substitute
 * (PL90: substituting on the few isolated "same" STOPs of an alternating session = blink of an old frame). 0 = undecided. */
#define PN_STUCK_N 8u
static volatile uint32_t pn_stuck = 0;
/* PN3 (07.12.2026, FX925 dumps LVP00–03 [M]): develop message of a native set = L0 Y/C +0x1C/+0x20, L1..L4 +0x24..+0x40 BELOW L0 (0x0AE00000..0x0B148000
 * for L0 0x0CE00000; 0x10000000..0x10348000 for L0 0x12000000), +0x4C = L0 + 0x500000, +0x50 = set index 1 / 2; the other set = all of them + 0x5200000.
 * FX924 matched only [L0, L0 + span) => 2 of 11 fields moved, L1..L4 stayed on the still frame (still frame dominant, the motion an overlay).
 * pn_lo = L0 - lowest field of the learned message: the set window starts there. +0x44 / +0x48 (DEV) alternate by themselves and are not touched. */
static volatile uint32_t pn_lo = 0;
#define PN_DN 96
static uint32_t pn_dt[PN_DN], pn_dv[PN_DN], pn_dx[PN_DN]; static volatile uint32_t pn_dn = 0;   /* t_us | type<<31 (1 = develop message), value, set|nsub<<8|same<<16 */
static inline void pn_d(uint32_t typ, uint32_t v, uint32_t x) { uint32_t i = pn_dn; if (i < PN_DN) { pn_dt[i] = ((uint32_t)get_us_clock() & 0x7FFFFFFFu) | (typ << 31); pn_dv[i] = v; pn_dx[i] = x; pn_dn = i + 1; } }
/* HW path geometry by the LV mode of the player session (hw_geo; the UI part of the descriptor is in lvplay).
 * hg_13 = 1x3 FIRE (constants), hg_nat = native 1080p (IN-A shadow + 3 lines, RD H + 62). Outside a session hg_13;
 * the mode is set by lvplay through the API hw_mode. */
enum { LGP_80, LGP_88, LGP_94HI, LGR_80, LGR_88, LGR_90, LGR_94 };   /* IN-A pad (LGP_*) and restore (LGR_*) */
#define PN_H() ((pn_94 >> 16) & 0x1FFFu)
struct hw_geo {
    int kind;                                          /* LVM_13 / LVM_NAT */
    uint32_t (*pad)(int k);                            /* IN-A values (LGP_* / LGR_*) */
    uint32_t (*rd_yb)(uint32_t yb);                    /* RD lines for e2_hook (yb = 1x3 value of the build) */
};
static uint32_t hg_13_pad(int k) { static const uint32_t v[7] = { 0x08E80002u, 0x00020130u, 0x08EB0000u, 0x08E50002u, 0x00020030u, 0u, 0x08E80000u }; return v[k]; }   /* FIRE values */
static uint32_t hg_nat_pad(int k)   /* native shadow + 3 lines (same relation as 1x3: 0x08E50002 -> 0x08E80002, 0x08E80000 -> 0x08EB0000) */
{
    switch (k) { case LGP_80: return pn_80 + 0x30000u; case LGP_88: return pn_88 | 0x100u; case LGP_94HI: return (PN_H() + 3u) << 16;
                 case LGR_80: return pn_80; case LGR_88: return pn_88; case LGR_90: return pn_90; default: return pn_94; }
}
static uint32_t hg_13_yb(uint32_t yb) { return yb; }
static uint32_t hg_nat_yb(uint32_t yb) { (void)yb; return PN_H() + 61u; }   /* H + 62 lines */
static const struct hw_geo hg_13 = { LVM_13, hg_13_pad, hg_13_yb }, hg_nat = { LVM_NAT, hg_nat_pad, hg_nat_yb };
/* === Path a1 in x5: player HW path (TB = port 2 -> IN-A) with source = the WHOLE RAW frame in RAM ===
 * Window 383D4/DC = RAW coordinates 1:1.
 * Measured (x5 2048 shadows): IN-A input 38024 = 0x05630357 = 3424 px x 1380 lines = a WHOLE RAW line (raw_info.pitch 5992 = 3424 x 14/8,
 * ch4 xb 5992); window 383D4/DC (x 736..2828, y 554..1346) crops INSIDE IN-A => source from RAM = the whole RAW from line dy, pitch 5992,
 * IN-A/window/SSLT/develop NATIVE (same as the 1x3 player: 38024 0x09050207 = 2080 x 2310, RD 2342 lines = input + 32, window 383D4
 * 0x001D0020 measured).
 * IN-A pad = shadow + 3 lines (38080 0x03150002 -> 0x03180002 ..., same relation as 1x3/native). RD lines = input (38024 hi + 1) + 32.
 * ROM: STOP list x5 0xFF95FD6C = bitwise the same content as x1 0xFF95C360 (12 pairs) => a rollback on it = the same point as in x1;
 * SSLT_DRV_Start/Stop FF344F84/FF344FE0 are shared by x1/x5 (5 LVx callers), latch C0F380F0 = 0 and C0F42000 = 1 go through _EngDrvOut
 * FF290C80 (emulation: state 2D324 x5 2048, 0 asserts; p1 2 -> 4 only changes 38800=1 -> 38808=1).
 * All runtime: x5a1_on = 0 outside the tester step => nothing changes outside the test. LVM_X5 = 3 in lvfix_api.h (lvplay uses it for
 * 1x1 clips). */
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_on = 0;      /* gate: tester step with the HW path from RAM in x5 */
static const uint32_t x5a1_rtop = 60;   /* RAW line for window line 0 (even = same phase as window y1 554) */
static volatile uint32_t x5a1_wt = 2048u;   /* target width of step a1 (2048 / 1632) */
static volatile uint32_t x5a1_xb = 0, x5a1_rows = 0, x5a1_step = 1, x5a1_stop = 0, x5a1_rd_bad = 0;
static volatile int32_t x5a1_r0 = 0;
/* Open gate / anamorphic full-res preview from RAM (state machine in lvfix_og.inc).
 * og2_en = switch, 0 = Auto by Crop mood (see og2_req). og2_r0 = RAW line for IN-A input line 0 (native active line 28 <-> RAW 61 = 3*28 - 23;
 * with r0 -24 ("even = parity") a pink cast over the whole image was measured = vertical Bayer phase off by 1 line -- R/B positions carried G,
 * after WB R x1.9 purple; 1 line lower the colours are natural => -23; Centre line 1323 for the same reason),
 * og2_c0 = byte offset of the line start, open gate only (-296 px = -37 tiles of 14 B: native column 146 <-> RAW 138). Outside a session
 * (og2_on 0) nothing changes. */
static const int og2_en = 0;   /* fixed: 0 = Auto by Crop mood */
static const int32_t og2_r0 = -23;   /* Bayer phase, see og2_r0 above */
static const int32_t og2_c0 = -518;
static volatile uint32_t og2_on = 0, og2_k = 0, og2_pitch = 0, og2_rdbad = 0, og2_kreq = 0;   /* og2_k: 1 = open gate (tiles 8 of 24 px), 2 = anamorphic full-res (full lines, step 3), 3 = 5.7K 2.46 test (step 3 + black tail) */
/* Preview request = og2_en (1 Full, 2 Centre, 3 OFF = force off), otherwise (0 Auto) the Crop mood choice 5.8K / 5.7K 1.53
 * (crop_rec crop_mood_og(1): 1 Full, 2 Centre, 0 = Crop mood does not want the preview -- incl. old Presets 12/13).
 * og2_pv = request CAPTURED at session start (og2_begin) -- the RD hook reads it every frame, a menu change applies from the next session
 * (the menu stops the session).
 * During REC 5.8K 7.4 fps og2_rec_prep switches og2_pv to Centre (og2_pvs = original, restored after the clip) -- Full RD does not fit
 * before the compression deadline. */
extern int crop_mood_og(int cfg) __attribute__((weak));
static volatile uint32_t og2_pv = 0;
/* Measured: after a late slurp (7.4 fps, HEAD3 0xF92) ML re-arms the LIVE ch4 every vsync => ch4 stays armed at the start of a buffer
 * without data (during the slurp and in STOP 0 lines, 3930 missing) -- across fps changes, preview off and LV restart, until the camera is
 * switched off (same failure type as in 1x3). og2_slw = 5.8K / 5.7K 1.53 (og2_mode, rl_task) => clean re-arm (abort the live ch4 before
 * the ML slurp) here too, also during REC (in OG no other path aborts ch4; a frame with live ch4 during the slurp is already bad, the abort
 * saves the next ones). og2_slwab = number of such aborts (BOOTFIX OG2 STOP). */
static volatile uint32_t og2_slw = 0, og2_slwab = 0;   /* og2_slw: 1 = also during REC (5.8K / 5.7K 1.53), 2 = outside REC only (5.7K 2.46 test, as the 1x3 live preview) */
extern volatile int __attribute__((weak)) crop_rt_ram_lv;   /* crop_rec REC test: 5.7K 2.46 with the preview from RAM (og2 mode 3) instead of the live preview, applied value */
#define RT_RAM (&crop_rt_ram_lv && crop_rt_ram_lv)
/* 5.7K 2.46 test (og2 mode 3, frame 2080 x 2400 in the 13.5 MB Canon default RAW buffer): IN-A rows 0..2*OG2_A3_YN-1 = RAW og2_r0 + 3j
 * (RAW -23..2422 = whole frame), the remaining 534 rows read RAW 2425..2958 contiguously (black tail) => last row OG2_A3_LAST, 10.8 MB. */
#define OG2_A3_YN   408u
/* Centred variant (lever lvfix_og2c, default 0 until measured): IN-A 0..T-1 black (tail RAW Z + 3j), T..T+779 image RAW R0 + 3k,
 * then the tail (step 3) => active IN-A 28..1315 = 254 black / 780 image / 254 black (emulated EDMAC model R7: 1350 rows, Bayer
 * parity 0 errors, black only from RAW >= 2400, nothing before the buffer). One descriptor: group 0 = A0 (T black rows) + off2a back
 * to RAW R0 + B0, group 1 = A1 + B1 (negative off2a: as Canon's ch 0x0A lists; measured negative off2b on 0x2A = O4 R1).
 * Outside REC the RD reads the image ~2.3..3.1 ms later than today => the top ~3..6 % of the image can come from the next frame
 * (single buffer) - a seam visible only with motion. During REC the RD reads the completed buffer of the double buffer (no race). */
#define OG2_A3_T    282u    /* 1st image IN-A row = 28 + (1288 - 780) / 2; even = Bayer phase of RAW 61 (as IN-A 28 today) */
#define OG2_A3_R0   61u     /* 1st image RAW row (= top edge on the LCD today) */
#define OG2_A3_Z    2401u   /* black top band: RAW Z + 3j, j < T (black tail >= 2400) */
#define OG2_A3_LAST 3262u   /* = R0 + 3 * (1350 - T - 1); 11.88 MB < 13.52 MB Canon default RAW buffer (both shapes read <= this) */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og2c = 1;   /* lever (lvtest): 1 = centred RD shape (default 1: measured centred 46..192 of 240, RD time unchanged, 0 lost frames) */
static volatile uint32_t og2_t3ok = 0;   /* og2_clear_tail3 filled RAW 2400..OG2_A3_LAST with black in this session */
static volatile uint32_t og2c_pend = 0, og2c_miss = 0, og2c_off = 0;   /* guard: 3 centred RD starts in a row without completion (outside REC) => today's shape */
static volatile uint32_t og2c_c[8];   /* [0] centred RD starts [1] of them completed [2] started without completion of the previous [3] guard active
                                       * [4..7] readback of the 1st centred descriptor: +0x0C (xn/ya? as written), +0x10, +0x14, +0x24 (off2a) */
static inline uint32_t og2_req(void) { return og2_en == 3 ? 0u : og2_en ? (uint32_t)og2_en : (RT_RAM && !lvfix_ext) ? 1u : (&crop_mood_og ? (uint32_t)crop_mood_og(1) : 0u); }   /* 5.7K 2.46 test: Full, LCD only */
static void og2_tick(uint32_t now);
static void og2_rec_prep(uint32_t ev);
/* === HDOG: preview from RAM (5.8K 3:2 / 5.7K 1.53) also on HDMI 1080 ===
 * Switch + counters here (og2_tick in lvfix_og.inc counts sessions); the check lvfix_hdog_ok() follows lvfix_og.inc (needs x5h_hdmi_ver).
 * Description at lvfix_hdog_ok. Measured on the camera (lvtest part "HDMI full", A/B twice per mode): RAM preview on HDMI in 5.8K and
 * 5.7K 1.53 = natural colours (U/V ~0 instead of the pink noise), 0 refused, recording full, playback OK, no freeze => ON by default. */
volatile int __attribute__((used, section(".data"))) lvfix_hdog_on = 1;   /* 1 = preview from RAM on a verified HDMI 1080 (default); 0 = TEST ONLY (lvtest arm A): Canon preview on HDMI as before */
volatile uint32_t lvfix_hdog_n[4] = { 0u, 0u, 0u, 0u };   /* export (lvtest, kit): [0] queries allowed, [1] refused (lever 1, output not verified), [2] OG2 sessions started with an external output, [3] frames (e3_done) of the running one */
/* Preview from RAM also DURING REC -- 5.8K open gate (og2_k 1) at 5 / 6 fps (>= OG5_PMIN), 7.4 fps Centre only (OG5_PMINC),
 * 5.7K 1.53 at 15 fps (og2_k 2, OG5_PMIN_AF). The session runs through REC (og2_rec = clip in this mode). Measured at 5 fps:
 * STOPs 131 / reservations 131 / RD end 130 / compression 128, errors 0.
 * RD and TTL compression share read conn 1 => SERIAL (same pattern as x5): native STOP list (og2_nstop) = reservation r4b_pend + deadline
 * og2_dl (HP timer og2_dltick); compression (lvfix_ttl_wait -> og2_ttl_wait) waits for the RD end at most until STOP + og2_dl = period - T_c
 * - margin => TTL ends before the next STOP; RD only in e11 and only when TTL is not running (og2_cpend); e2_rd_done stops 08060/37270 at
 * once; RD source = target of the last ML slurp before STOP (og2_done = completed buffer of the mlv_lite double buffer, the same one TTL
 * compresses). H_LATCH (measured 7/7: writing C0F37/C0F08 while TTL runs => compression hangs): while TTL runs, latch / rollback / session
 * end write nothing to C0F37/C0F08.
 * og2_rc = per-clip counters (PREPARING..next PREPARING) for the debug kit LVR line: see the OG5_* indices in lvfix_og.inc. */
static volatile uint32_t og2_rec = 0, og2_skipn = 0, og2_rdrun = 0, og2_cpend = 0, og2_fpend = 0, og2_slr = 0, og2_sln = 0, og2_sln0 = 0, og2_done = 0;
static volatile uint32_t og2_tst = 0, og2_per = 0, og2_dl = 0, og2_dlgen = 0, og2_ttid = 0;
enum { OG5_ACT = 0, OG5_STOPS, OG5_RES, OG5_SKTTL, OG5_SKWAIT, OG5_RDS, OG5_RDD, OG5_RDSUM, OG5_RDMAX, OG5_WN, OG5_WSUM, OG5_WMAX, OG5_GRD, OG5_GDL,
       OG5_ABORT, OG5_RBSKIP, OG5_LSKIP, OG5_E11SK, OG5_TRMIN, OG5_TRN, OG5_TEAR, OG5_SRC, OG5_DL, OG5_FPEND, OG5_KDEF, OG5_HPBAD, OG5_PER, OG5_TCMAX, OG5_NW, OG5_WHY, OG5_C4STOP, OG5_C4SES, OG5_N };   /* og2_rc[] -- described at og2_rclip (lvfix_og.inc) */
static volatile uint32_t og2_rc[OG5_N];
static volatile uint32_t og5_tmo = 0, og5_tme = 0, og2_dlok = 0;   /* clip: compression waits ended by the semaphore timeout / of them before the deadline; HP deadline armed for this frame */
static volatile uint32_t og5_skdl = 0;   /* clip: frames without an RD reservation (lvfix_og5sk; og2_rc is shared with lvdbg, fixed size) */
static volatile uint32_t og5_htc[16], og5_hts[16];   /* clip (og2_rclip): T_c of finished compressions in 1 ms bins from 18 ms (0 = below 19, 15 = from 33);
                                                      * compression start after the STOP of its frame in 1 ms bins (0 = below 1 ms, 15 = from 15 ms) */
static int og2_ttl_wait(void);
static int og2_boot_hold(void);   /* boot screen holds until the preview from RAM (5.8K) has an image (lvfix_og.inc) */
static int og2_kryt(void);   /* cover: 0 = no preview from RAM, 1 = it will come and the 1st frame is not there yet, 2 = 1st frame done / FAULT (lvfix_og.inc) */
static void og2_nstop(void);
static void og2_rddone(void);
/* Player 1x1 inside the running a1 path (Full / Full REC / 2K sets). With pa_x5 the a1 RD source is ps.show (the slot is
 * a replica of the RAW buffer, clip image at cropPos) instead of the live RAW; everything else (window, O4, copy, pyramid, LCD)
 * is unchanged. pa_en 0 = off. */
static const uint32_t pa_en = 1;
static volatile uint32_t pa_keep = 0;   /* the player holds a1 (session start, source still live); ps.on is not reason 32 */
static volatile uint32_t pa_set = 0, pa_rawrel = 0; static uint32_t pa_g[5];   /* a1 geometry at reservation (RAW is then off => raw_info.buffer 0); RAW state machine request released by the player */
static volatile uint32_t pa_x5 = 0, pa_n = 0, pa_t0 = 0, pa_off_t = 0, pa_off_n = 0, pa_s[6];
static volatile uint32_t dec_x5 = 0, dec_x5n[3];   /* decode in x5: substituted STOP x5 / START x5 (RAM) without PACK32, list seen with C0F08090 */
/* During 1x1 playback the R copy lock was measured up to 49.9 ms and the right half tore: the decoder wrote WR 0x21 =
 * the same channel as the R copy (R5_WCH). Moving the decoder to WR 0x06 (free per edmac-memcpy.c 5D3: write 0x06 0x11 0x21;
 * 0x11 = ML memcpy) made the clip stutter and playback froze after ~9 s, so the decoder stays on WR 0x21.
 * Instead, during 1x1 playback the R copy goes through ML memcpy 0x19 -> 0x11
 * (RAW is off, TTL does not run, no gallery in 1x1) => no shared resource with the decoder (WR 0x21 + RD 0x2B).
 * pa_cpml 0 = own channels 0x1D/0x21. */
static volatile uint32_t pa_wr6n[2];   /* decodes with WR 0x06 (always 0 now) / with 0x21 */
static const uint32_t pa_cpml = 1;
static volatile uint32_t pa_cpmln = 0;   /* R copies through ML memcpy during playback */
static uint32_t hg_x5_yb(uint32_t yb) { (void)yb; return x5a1_rows ? x5a1_rows - 1u : 0u; }
static const struct hw_geo hg_x5 = { LVM_X5, hg_nat_pad, hg_x5_yb };
static const struct hw_geo * volatile hg = &hg_13;
#define hw_nat (hg->kind == LVM_NAT)
#define PL_HW_ON (lvfix_on || hw_nat || x5a1_on)
/* ply_hook (develop message of frame n) only records the level addresses + counter + time;
 * with x5g_arm == 2 it wakes the tester task (no write) */
static volatile uint32_t x5g_arm = 0;
static void *x5g_sem = 0;
static inline uint32_t tb_80(void)   { return hg->pad(LGP_80); }      /* pad IN-A (H) */
static inline uint32_t tb_88(void)   { return hg->pad(LGP_88); }
static inline uint32_t tb_94hi(void) { return hg->pad(LGP_94HI); }    /* H + 3 */
static inline uint32_t tbr_80(void)  { return hg->pad(LGR_80); }      /* return */
static inline uint32_t tbr_88(void)  { return hg->pad(LGR_88); }
static inline uint32_t tbr_90(void)  { return hg->pad(LGR_90); }
static inline uint32_t tbr_94(void)  { return hg->pad(LGR_94); }
/* FIRE also for 1x3 with aspect ratio (2.39/2.35/16:9) 24p: crop_rec writes 6804 = 0x093A011B (readout 2362 rows, same width
 * 0x11B = 2080 px, same Timer B 0xA27) and HEAD3 713C = 0x93A. The FIRE set (08184 2309, SSLT 2272, DEV 2266, HEAD3 0x930) lies
 * entirely below 2362 => unchanged. Not 25p (0x08D6/0x08F8, 2262/2296 rows): 08184 2309 is above the readout. */
#define IS13V(v)  (lm_is(&lm_1x3_24, (uint32_t)(v)) || lm_is(&lm_1x3_25, (uint32_t)(v)))   /* live readout = one of the 1x3 FIRE modes (24p / 25x) */
#include <patch.h>
#include <notify_box.h>
#include <beep.h>
#include <lens.h>
#include <edmac.h>                     /* edmac_get_info() parses the descriptor */
static volatile int lvfix_blocked = 0;   /* 1 = cam_dump loaded => lvfix inactive */

/* === DBG: debug switches (debug menu lives in a separate module, release/debug split). Values are set ONLY by the lvdbg module
 * (menu Debug -> "1x3 debug" is entirely in lvdbg; values via the lvfix_dst state table). Without lvdbg = RELEASE: all 0 => no logs/dumps
 * to the card, no watchdogs, no OSD. */
#include "lvfix_diag.h"   /* diag API (kit: lvdbg slot 0, lvtest slot 1) */
/* diag API (lvfix_diag.h): kit clients and precomputed taps (1 load + branch; without the kit 0 => nothing runs in prod). */
static const struct lvfix_diag_hooks *volatile dh[LVFIX_DIAG_NSLOT];
static void (*volatile dh_engio)(const uint32_t *regs) = 0, (*volatile dh_edo)(const uint32_t *regs) = 0, (*volatile dh_rov)(const uint32_t *regs) = 0;
static void (*volatile dh_ev)(int ev, uint32_t now) = 0;                            /* log events (LVR / REC 1x1 / O4) from rl_task and a1 */
static void (*volatile dh_stop)(uint32_t fl, uint32_t r, uint32_t w) = 0;           /* STOP list (sw_stop_wait), LVR per frame */
static void (*volatile dh_win)(void) = 0, (*volatile dh_start)(uint32_t t_us) = 0;  /* STOP -> START window and START list */
static void (*volatile dh_ev2)(uint32_t code, uint32_t arg) = 0;                    /* event with argument from hooks and tasks */
static void (*volatile dh_log)(int kind, uint32_t a0, uint32_t a1, uint32_t a2) = 0;   /* log line from a product function (the kit formats it) */
#define DIAG_EV(e, t)       do { void (*const t_)(int, uint32_t) = dh_ev; if (t_) t_((e), (t)); } while (0)
#define DIAG_STOP(f, r, w)  do { void (*const t_)(uint32_t, uint32_t, uint32_t) = dh_stop; if (t_) t_((f), (r), (w)); } while (0)
#define DIAG_WIN()          do { void (*const t_)(void) = dh_win; if (t_) t_(); } while (0)
#define DIAG_START(t)       do { void (*const t_)(uint32_t) = dh_start; if (t_) t_(t); } while (0)
#define DIAG_EV2(c, a)      do { void (*const t_)(uint32_t, uint32_t) = dh_ev2; if (t_) t_((c), (a)); } while (0)
#define DIAG_LOG(k, a, b, c) do { void (*const t_)(int, uint32_t, uint32_t, uint32_t) = dh_log; if (t_) t_((k), (a), (b), (c)); } while (0)
enum { DBG_LOG, DBG_LCDDUMP, DBG_SHREK, DBG_LAT, DBG_TASKS, DBG_FIRE, DBG_SMOOTH, DBG_FREEZE, DBG_M0, DBG_RECLOG, DBG_OSD, DBG_N };
static int dbg_v[DBG_N];
#define DBG(i) (dbg_v[(i)])

/* Card write guard for the whole lvfix. Our FIO write concurrent with mlv_lite (CF+SD) => "busy", REC can be neither stopped nor
 * switched off => battery pull. The boot screen (bs) also wrote BOOTFIX during REC. Instead of a gate in every function, every
 * lvfix file creation goes through fio_ok(): during REC and for 6 s after the record key (PREPARING, mlv_lite creates its files)
 * nothing is written, only counted. */
static volatile uint32_t hm_kt = 0;           /* time of the last record key press (LV/REC), see hm_key() */
static volatile uint32_t r0_hold = 0;         /* REC 1x1: from mlv_lite PREPARING to STOPPED; a1 is down, lvfix writes nothing (see r0_rec_cbr) */
static volatile int r0_en = 1;                /* switch: 0 = REC in 1x1 blocked */
static volatile uint32_t r0_cbr = 0;          /* PREPARING/STOPPED callback registered */
extern WEAK_FUNC(ret_0) int mlvl_rec_cf(void);
extern WEAK_FUNC(ret_0) int crop_rec_ycut(void);   /* crop_rec: how many rows shorter the readout is at the BOTTOM (0 = full readout) */
extern volatile int __attribute__((weak)) crop_x5_h169;   /* crop_rec: Half 1637 in 3.3K 16:9 (OB50), applied at LV init */
extern volatile int __attribute__((weak)) crop_x0_top_ap;   /* crop_rec OB shift of X0 Full (applied) */
extern volatile int __attribute__((weak)) crop_33k_top, crop_33k_top_ap, crop_k9;   /* crop_rec shift of the 3.3K 16:9 capture start (switch / applied) */
extern volatile uint32_t __attribute__((weak)) mlvl_ttl[4];      /* mlv_lite TTL running / start / end / count */
extern volatile uint32_t __attribute__((weak)) mlvl_cpk[7];      /* mlv_lite FS5 counters (hook readback without return per clip) */
extern volatile uint32_t __attribute__((weak)) lossless_seg[8], lossless_seg_on, mlvl_wbusy[2];   /* compression steps (lossless.c), card write in progress (mlv_lite) */
extern volatile uint32_t __attribute__((weak)) lossless_cbr_t;   /* compress_task priority (raise/restore/errors/ret/run_prio), SW - HW compression end, HW end (CBR) */
     /* moving the CAPTURING slot forward (switch, count) */
extern volatile uint32_t __attribute__((weak)) mlvl_tc[16];       /* mlv_lite T_c (lossless compression time), described at mlvl_tc_note */
extern volatile uint32_t __attribute__((weak)) mlvl_mem[11];      /* mlv_lite memory (reallocation, release, restore, REC without buffer), described at the declaration in mlv_lite */
extern volatile uint32_t __attribute__((weak)) mlvl_bits[5];      /* clip bit depth (container, effective, analog, white, format), described at the declaration in mlv_lite */
static volatile uint32_t fio_blk = 0, fio_blk_rec = 0;
static volatile uint32_t fx_pwr_ev;   /* first GUI power switch event (95/91/89); defined at fx_pwr_hook */
static int fio_ok(void)
{
    if (ml_shutdown_requested) { fio_blk++; return 0; }   /* nothing to the card while shutting down (card LED hang / shutdown loop) */
    if (fx_pwr_ev) { fio_blk++; return 0; }                /* nothing after the first power switch event: ml_shutdown_requested arrives only ~2 s after it */
    if (RECORDING) { fio_blk++; fio_blk_rec++; return 0; }
    if (r0_hold) { fio_blk++; return 0; }   /* PREPARING..STOPPED of a 1x1 clip (mlv_lite creates / finishes its files) */
    if (hm_kt && (uint32_t)get_ms_clock() - hm_kt < 6000u) { fio_blk++; return 0; }
    return 1;
}
/* DBG: every lvfix file is diagnostics => only with "Log to card" (lvdbg). api->fio_ok for lvplay (index, thumbnails) stays without DBG. */
/* NO card write after the first power switch event: a write after it corrupted the SD exFAT (duplicate \ML\SETTINGS, bad bitmap).
 * fio_ok() above checks fx_pwr_ev; every place in lvfix goes through the FIO_CreateFile* macros => fio_create/fio_append below. */
static FILE *fio_create(const char *p)        { return (DBG(DBG_LOG) && fio_ok()) ? FIO_CreateFile(p) : 0; }
static FILE *fio_append(const char *p)        { return (DBG(DBG_LOG) && fio_ok()) ? FIO_CreateFileOrAppend(p) : 0; }
#define FIO_CreateFile(p)         fio_create(p)
#define FIO_CreateFileOrAppend(p) fio_append(p)
/* delete / rename / mkdir through the same gate (without DBG: ML/DATA and SERIE are not logs) */
static int fio_remove(const char *p)                { return fio_ok() ? FIO_RemoveFile(p) : -1; }
static int fio_mkdir(const char *p)                 { return fio_ok() ? FIO_CreateDirectory(p) : -1; }
static int __attribute__((unused)) fio_rename(const char *a, const char *b) { return fio_ok() ? FIO_RenameFile(a, b) : -1; }   /* currently no caller; the gate stays */
#define FIO_RemoveFile(p)         fio_remove(p)
#define FIO_RenameFile(a, b)      fio_rename(a, b)
#define FIO_CreateDirectory(p)    fio_mkdir(p)

/* DryOS task count. The player error "cannot start player tasks (5)" = task table FULL (104/104, ML 24 / Canon 80); the player
 * needs 4 tasks. The count is logged in BOOTFIX (end of the boot screen), in the header of each LVR and at player start.
 * struct = task_attr_str (src/tasks.h), read only. */
/* tattr_t, task_is_ml, tasks_count: lvfix_api.h (also for lvplay) */

/* === Live LV buffer ===
 * Do not read the global `vram_lv.vram` directly: it is only filled by `get_yuv422_vram()` (src/vram.c), so it can hold
 * a stale value written by someone else long ago (it was always `0x0715E000` = CACHEABLE(YUV422_LV_BUFFER_1)).
 * LV on 5D3 is QUAD-buffered (`YUV422_LV_BUFFER_1..4`, platform/5D3.123/consts.h) and the displayed buffer is given by
 * `YUV422_LV_BUFFER_DISPLAY_ADDR`; hashing / dumping one fixed buffer that Canon may not be writing gives a "constant hash",
 * a "frozen image" and byte-identical dumps that are not camera behaviour.
 * So the CURRENTLY DISPLAYED buffer is taken before every read. */

/* ===== Ramp 1: raising the preview window at the SOURCE ==============================
 * Lever: `param_1[+0x1c]` at the input of `FUN_00344BD0` (SSLT dispatcher), BEFORE its
 * `memcpy(0x000567C8, param_1, 0x11c)`. Native **1280**.
 * Chain (from Ghidra, verified on a clean baseline):
 *     +0x1c=1280 -> FUN_0050AAFC: p[8] = 1280 + 38 = 1318
 *                -> FUN_0050A688: out[0x14] = 1317
 *                -> C0F38024 = 0x05250207     <- measured native
 * In 1x3 the sensor delivers 2402 rows, the window takes 1318 => ~45 % of the bottom is lost.
 *
 * Lowering this lever (1280 -> 1170) held, reached the display, no freeze, only tearing at the bottom
 * (out < compositor window). Raising: +0x1c = 1440 -> p[8] = 1478 -> C0F38024 = 0x05C50207 (hi16 = 1477 = 0x5C5);
 * C0F08184 does not simply follow (not plain mirrors), C0F3B054 stays 0x4ff0777 (1280).
 * ============================================================================= */
#define SSLT_HOOK_ADDR 0xFF344BD0
#define SSLT_HOOK_ORIG 0xE92D5FFF        /* stmdb sp!,{r0-r12,lr} */
/* ===== Matched set: both branches of the plane at once =========================
 * The 1317 plane has TWO independent sources:
 *   A) ROM pair-list 0xFF95BCD0:  C0F08184, C0F37A70, C0F37AD0, C0F37B8C
 *   B) SSLT struct +0x1c (RAM):   -> C0F38024, C0F383DC
 * Raising only one of them does not work:
 *   only B (+0x1c=1440)  -> register set, image UNCHANGED
 *   only A (08184=2117)  -> register set, image FROZE
 * So both are written together as one set.
 *
 * Target N = 1478 rows (native 1318, i.e. +12 %): branch B is known to carry this value with a live image.
 *     SSLT +0x1c = N - 38 = 1440
 *     C0F08184   = N - 1  = 1477 = 0x5C5
 *     C0F37A70/37AD0/37B8C = ((N-1)<<16) | 0x207 = 0x05C50207
 * The low value is deliberate: it verifies COHERENCE, not FOV.
 *
 * The buffer is not an obstacle: the HD buffer is written by EDMAC C0F04A00 and Canon elsewhere
 * programs it up to 3840x2881 B = 11.1 MB; our target at full height is 8.72 MB.
 * ========================================================================== */
/* Develop height as one number. Canon DM log: the SSLT pyramid (SHREK) finishes
 * 0.2-0.5 ms AFTER the next frame starts => NotifyHeadErrorCBR => every 2nd frame dropped.
 * 2352 -> 2256 SSLT rows = pyramid ends ~1.5 ms earlier (62 rows/ms), FOV -4 %.
 * Derived like native: SSLT = ceil16(DEV_V+6), 08184 = SSLT+37, Preview_V = DEV_V+4. */
/* Pyramid parity (presumably): SSLT 2256 => L4 = 2256/16 = 141 (ODD), native 1280 => 80,
 * previously 2352 => 147 (odd) => the last L4 row waits for its pair from the next frame (Shrek done always at
 * row ~15 of the next frame, independent of height). SSLT divisible by 32 => 2272 (L4 = 142). */
#define DEV_V          (LM->dev_v)   /* = 2266, CEILING: 2336 DeadLine 96 pct, 2304 DeadLine 51 pct, 2272 ~4 pct */
#define DSQ_NUM        (LM->dsq_num)  /* 16; LCD desqueeze (was 16/39 = 464 rows) */
#define DSQ_DEN        (LM->dsq_den)  /* 64; 16/32 (0.5, safe range; 16/39 OK, 16/64+16/63 = stall) */
#define DSQ_DECIM      (LM->dsq_decim) /* 1; te2 +0x34 V decimation: 1 = /2 (native), 3 = /4 (/4*32/39 = 480 rows was live) */
#define SSLT_SH_V      lm_sslt(LM)    /* = ceil32(DEV_V+6) = 2272 = 71*32 (L4 142) */
static uint32_t __attribute__((aligned(32))) sslt_sh[0x120 / 4];
#define SSL_N 8
static uint32_t ssl_t[SSL_N], ssl_68[SSL_N], ssl_ds[SSL_N], ssl_src[SSL_N], ssl_w[SSL_N][24];
static volatile uint32_t ssl_n = 0;

extern int __attribute__((weak)) crop_preset_index;   /* original crop_rec: 1 = 1x3 */
extern int crop_mood_hflat(void) __attribute__((weak));   /* crop_rec: 1 = replace the Hivshd H tables with a flat one during REC at 10/12 bit (preview only) */
extern int __attribute__((weak)) crop_lv_target;   /* mode that crop_rec actually applies in LV */
static inline int lvfix_tgt13(void)   /* active only for 1x3; target = applied mode (it switches while the display is blanked) */
{
    /* Active when 1x3 RUNS (crop_lv_target) OR is SELECTED (crop_preset_index). Switch on right at selection: the preparation
     * (Hiv-V table 1x/s, arming, te2) is safe in live native and needs time; switching on only with crop_lv_target
     * (300 ms before the restart) came up half-ready after boot in 3x3 FIRE => scrambled image, MENU => ERR70 Memory.c:568.
     * Switch off only when applied (crop_lv_target) => 1x3 -> 3x3 without noise under the menu. */
    /* The FIRE set is for 1080p only. crop_rec applies 1x3 also in Canon 720p (is_supported_mode: 1080p || 720p)
     * => preset 1x3 + video 1280x720 + lvfix => LV freezes at every start (battery pull only). Outside 1080p video lvfix does NOTHING. */
    if (video_mode_resolution != 0) return 0;   /* load+cmp only: tgt13 is inlined in the REC hooks (rov/engio) */
    if (RT_RAM) return 0;   /* REC test 5.7K 2.46 preview from RAM: native set (= target change), applied with the LV restart */
    if (!&crop_preset_index) return 1;
    if (crop_preset_index == 1) return 1;
    return &crop_lv_target && crop_lv_target == 1;
}

/* === 3.3K (x5): wider preview develop, a step towards the full frame ===
 * crop_rec Crop mood 1x1 preview width: crop_x5_w_req (choice) / crop_x5_w (applied before the LV restart). Coherent set at init:
 *   SSLT shadow S (0xFF9600BC) +0x14 = W+16 and master cfg (0xFF960060) +0x20/+0x3C = W+44; Canon derives 38070/78/7C/80/84/94/A0/A4,
 *   42014/4C/194 and the SSLT pyramid from them; window 383D4/DC (W+44, center 1784) is written by crop_rec; 38024 already reads
 *   the full width (0x357); SSDEV x5 slot (word0 5) H fields +0x13C/+0x150/+0x15C/+0x170/+0x1E4 = W, pyramid H by halving
 *   (= x1 slot k1 at W 1904), +0x178 lo = W/2+8;
 *   te2 rows x5 (LCD 720x480, key 1152/768/5:8) => W, H /2*90/119, V /2*3/4 => 720x288, canvas inst2 1/1; histogram window 0,0,720,287.
 *   Develop 1904x768x2 = 2.9 MB < 0x4A2000; pyramid L0 1904x784 < VBT sel 7 0x500000 (x1 native 1904x1280) => no relocation.
 * Gate x5_act(): applied width == width written to te2 (otherwise NOTHING, e.g. after power-on). Outside 3.3K / native = unchanged. */
extern int __attribute__((weak)) crop_x5_w;
extern int __attribute__((weak)) crop_x5_w_req;
extern int __attribute__((weak)) crop_cm_norec;
extern volatile int __attribute__((weak)) crop_rt_prio, crop_rt_ppr;   /* crop_rec REC test levers (Crop mood > Hacks), runtime, default 0 - see rt13() */
extern volatile int __attribute__((weak)) mlvl_rx, mlvl_ry, mlvl_sx, mlvl_sy;   /* mlv_lite res_x/res_y/skip_x/skip_y (passive export), framing check in the log */
static volatile uint32_t x5t_w = 0;   /* width for which the te2 rows are rewritten */
volatile uint32_t lvfix_te2w = 0;     /* mirror of x5t_w for crop_rec (the transition to native 5x waits for te2 native) */
/* Exact previews: by design the preview shows exactly the recorded frame. LCD crop of te2 to the EXACT mlv_lite recording
 * rectangle (3.3K x5: columns 152 + (3264 - w)/2, rows 60 + (1836 - h)/2, focus box delta 0 = "centered zoom mode" shoot.c).
 * Crop +0x20 x0 / +0x24 y0 / +0x28 w / +0x2C h = native crop block of the x5 LCD path (C0F11930 = y0<<16|x0, C0F11934 = y1<<16|x1),
 * H decimation + fraction to 720 px, V fraction with the same scale per RAW row => 2.39/2.35 letterbox (bars x5_bars_fill),
 * 3K/2.8K/2.5K recording width only. Key = set x recording width x height (crop_rec crop_x5_rec_req = w<<16 | h; 0 = unchanged).
 * Table generated offline: 25 rows (+ 12 rows for 1637), LCD chain emulation 0 asserts, output 720, height = out.
 * SSLT/pyramid/develop/RD UNCHANGED. */
typedef struct { uint16_t set, w, h, x0, y0, cw, ch; uint8_t hd, hn, hdn, vd, vn, vdn; uint16_t out; } x5rc_t;
static const x5rc_t x5rc_tab[] = {
    { 1635u, 3264u, 1366u,    0u,   76u, 1632u,  456u, 1u,  15u,  17u, 0u,   2u,   3u, 304u },   /* 3.3K 2.39: RAW 160..3423 x 294..1661, recording 152..3415 x 294..1659 (emulated: 0 asserts, 720x304) */
    { 1639u, 3264u, 1366u,    0u,   76u, 3264u,  456u, 3u,  15u,  17u, 0u,   2u,   3u, 304u },   /* 3.3K 2.39: RAW 142..3405 x 294..1661, recording 152..3415 x 294..1659 (emulated: 0 asserts, 720x304) */
    { 1635u, 3264u, 1388u,    0u,   73u, 1632u,  462u, 1u,  15u,  17u, 0u,   2u,   3u, 308u },   /* 3.3K 2.35: RAW 160..3423 x 285..1670, recording 152..3415 x 284..1671 (emulated: 0 asserts, 720x308) */
    { 1639u, 3264u, 1388u,    0u,   73u, 3264u,  462u, 3u,  15u,  17u, 0u,   2u,   3u, 308u },   /* 3.3K 2.35: RAW 142..3405 x 285..1670, recording 152..3415 x 284..1671 (emulated: 0 asserts, 720x308) */
    { 1635u, 3072u, 1728u,   44u,   16u, 1536u,  576u, 1u,  15u,  16u, 0u,  45u,  64u, 405u },   /* 3K 16:9: RAW 248..3319 x 114..1841, recording 248..3319 x 114..1841 (emulated: 0 asserts, 720x405) */
    { 1639u, 3072u, 1728u,  106u,   16u, 3072u,  576u, 3u,  15u,  16u, 0u,  45u,  64u, 405u },   /* 3K 16:9: RAW 248..3319 x 114..1841, recording 248..3319 x 114..1841 (emulated: 0 asserts, 720x405) */
    { 1635u, 3072u, 1286u,   44u,   90u, 1536u,  428u, 1u,  15u,  16u, 0u,  45u,  64u, 300u },   /* 3K 2.39: RAW 248..3319 x 336..1619, recording 248..3319 x 334..1619 (emulated: 0 asserts, 720x300) */
    { 1639u, 3072u, 1286u,  106u,   90u, 3072u,  428u, 3u,  15u,  16u, 0u,  45u,  64u, 300u },   /* 3K 2.39: RAW 248..3319 x 336..1619, recording 248..3319 x 334..1619 (emulated: 0 asserts, 720x300) */
    { 1635u, 3072u, 1308u,   44u,   86u, 1536u,  436u, 1u,  15u,  16u, 0u,  45u,  64u, 306u },   /* 3K 2.35: RAW 248..3319 x 324..1631, recording 248..3319 x 324..1631 (emulated: 0 asserts, 720x306) */
    { 1639u, 3072u, 1308u,  106u,   86u, 3072u,  436u, 3u,  15u,  16u, 0u,  45u,  64u, 306u },   /* 3K 2.35: RAW 248..3319 x 324..1631, recording 248..3319 x 324..1631 (emulated: 0 asserts, 720x306) */
    { 1635u, 2880u, 1620u,   92u,   34u, 1440u,  540u, 0u,   2u,   4u, 0u,   3u,   4u, 405u },   /* 2.8K 16:9: RAW 344..3223 x 168..1787, recording 344..3223 x 168..1787 (emulated: 0 asserts, 720x405) */
    { 1639u, 2880u, 1620u,  202u,   34u, 2880u,  540u, 1u,   2u,   4u, 0u,   3u,   4u, 405u },   /* 2.8K 16:9: RAW 344..3223 x 168..1787, recording 344..3223 x 168..1787 (emulated: 0 asserts, 720x405) */
    { 1635u, 2880u, 1206u,   92u,  103u, 1440u,  402u, 0u,   2u,   4u, 0u,   3u,   4u, 301u },   /* 2.8K 2.39: RAW 344..3223 x 375..1580, recording 344..3223 x 374..1579 (emulated: 0 asserts, 720x301) */
    { 1639u, 2880u, 1206u,  202u,  103u, 2880u,  402u, 1u,   2u,   4u, 0u,   3u,   4u, 301u },   /* 2.8K 2.39: RAW 344..3223 x 375..1580, recording 344..3223 x 374..1579 (emulated: 0 asserts, 720x301) */
    { 1635u, 2880u, 1226u,   92u,  100u, 1440u,  408u, 0u,   2u,   4u, 0u,   3u,   4u, 306u },   /* 2.8K 2.35: RAW 344..3223 x 366..1589, recording 344..3223 x 364..1589 (emulated: 0 asserts, 720x306) */
    { 1639u, 2880u, 1226u,  202u,  100u, 2880u,  408u, 1u,   2u,   4u, 0u,   3u,   4u, 306u },   /* 2.8K 2.35: RAW 344..3223 x 366..1589, recording 344..3223 x 364..1589 (emulated: 0 asserts, 720x306) */
    { 1635u, 2560u, 1440u,  172u,   64u, 1280u,  480u, 0u,   9u,  16u, 0u,  27u,  32u, 405u },   /* 2.5K 16:9: RAW 504..3063 x 258..1697, recording 504..3063 x 258..1697 (emulated: 0 asserts, 720x405) */
    { 1639u, 2560u, 1440u,  362u,   64u, 2560u,  480u, 1u,   9u,  16u, 0u,  27u,  32u, 405u },   /* 2.5K 16:9: RAW 504..3063 x 258..1697, recording 504..3063 x 258..1697 (emulated: 0 asserts, 720x405) */
    { 1635u, 2560u, 1072u,  172u,  126u, 1280u,  356u, 0u,   9u,  16u, 0u,  27u,  32u, 300u },   /* 2.5K 2.39: RAW 504..3063 x 444..1511, recording 504..3063 x 442..1513 (emulated: 0 asserts, 720x300) */
    { 1639u, 2560u, 1072u,  362u,  126u, 2560u,  356u, 1u,   9u,  16u, 0u,  27u,  32u, 300u },   /* 2.5K 2.39: RAW 504..3063 x 444..1511, recording 504..3063 x 442..1513 (emulated: 0 asserts, 720x300) */
    { 1635u, 2560u, 1090u,  172u,  122u, 1280u,  364u, 0u,   9u,  16u, 0u,  27u,  32u, 307u },   /* 2.5K 2.35: RAW 504..3063 x 432..1523, recording 504..3063 x 432..1521 (emulated: 0 asserts, 720x307) */
    { 1639u, 2560u, 1090u,  362u,  122u, 2560u,  364u, 1u,   9u,  16u, 0u,  27u,  32u, 307u },   /* 2.5K 2.35: RAW 504..3063 x 432..1523, recording 504..3063 x 432..1521 (emulated: 0 asserts, 720x307) */
    /* Half = true crop of the centre, no artificial letterbox: 1984 RAW columns (x0 24, /2 * 45/62 = 720; the width is limited
     * by develop ~2048 px) x the whole 1152 RAW row window (DEV 0..383 = RAW 402..1553), square pixel V 135/124 => 720x418
     * (measured: registers match the prediction, no freeze). Crop only where the recording really ends inside the window
     * (2.5K 2.39 / 2.35: 1072 / 1090 rows < 1152) => 720x387 / 720x394. Never crop rows that are recorded.
     * Emulated: out = floor(ch * 135/124), 720 px wide, 0 asserts. */
    { 1637u, 3264u, 1836u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 3.3K 16:9: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 3264u, 1366u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 3.3K 2.39: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 3264u, 1388u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 3.3K 2.35: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 3072u, 1728u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 3K 16:9: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 3072u, 1286u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 3K 2.39: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 3072u, 1308u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 3K 2.35: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 2880u, 1620u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 2.8K 16:9: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 2880u, 1206u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 2.8K 2.39: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 2880u, 1226u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 2.8K 2.35: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 2560u, 1440u,   24u,    0u, 1984u,  384u, 1u,  45u,  62u, 0u, 135u, 124u, 418u },   /* 2.5K 16:9: whole Half window RAW 790..2773 x 402..1553 (recording is larger) [emulated, 720x418] */
    { 1637u, 2560u, 1072u,   24u,   14u, 1984u,  356u, 1u,  45u,  62u, 0u, 135u, 124u, 387u },   /* 2.5K 2.39: recording ends inside the window => real edge, RAW 790..2773 x 444..1511 [emulated, 720x387] */
    { 1637u, 2560u, 1090u,   24u,   10u, 1984u,  362u, 1u,  45u,  62u, 0u, 135u, 124u, 394u },   /* 2.5K 2.35: recording ends inside the window => real edge, RAW 790..2773 x 432..1517 [emulated, 720x394] */
    { 1641u, 1920u, 1080u,   58u,   44u, 1920u, 1080u, 1u,   3u,   4u, 1u,   3u,   4u, 405u },   /* 2K 16:9: RAW 824..2743 x 438..1517, recording 824..2743 x 438..1517 [emulated, 720x405] */
    /* 3.5K (CENTER_Z, set 1795, DEV 1792x576 <-> RAW 152 + 2c, 60 + 3r, r0 -75): H /2 * 9/11, V 27/44 = 3 * 720/3520 (square pixel) */
    /* crop_rec reads 1730 rows in 3.5K Fast/Full (crop_cz_cut 60) => at most 1670 recorded rows => recording 2.39 rows 158..1629,
     * 2.35 rows 146..1643 => y0 43 -> 33, 39 -> 29 [emulated, 720x300 / 720x305] */
    { 1795u, 3520u, 1472u,   16u,   33u, 1760u,  490u, 1u,   9u,  11u, 0u,  27u,  44u, 300u },   /* 3.5K 2.39: RAW 184..3703 x 159..1628, recording 184..3703 x 158..1629 [emulated, 720x300] */
    { 1795u, 3520u, 1498u,   16u,   29u, 1760u,  498u, 1u,   9u,  11u, 0u,  27u,  44u, 305u },   /* 3.5K 2.35: RAW 184..3703 x 147..1640, recording 184..3703 x 146..1643 [emulated, 720x305] */
    /* 3.5K Full (set 1799, LCD 3584 x 576 <-> RAW 138 + c, 60 + 3r): H /4 * 9/11, V 27/44 */
    { 1799u, 3520u, 1472u,   46u,   33u, 3520u,  490u, 3u,   9u,  11u, 0u,  27u,  44u, 300u },   /* 3.5K 2.39: RAW 184..3703 x 159..1628 [emulated, 720x300] */
    { 1799u, 3520u, 1498u,   46u,   29u, 3520u,  498u, 3u,   9u,  11u, 0u,  27u,  44u, 305u },   /* 3.5K 2.35: RAW 184..3703 x 147..1640 [emulated, 720x305] */
    /* 3.5K Full REC (set 1803 = 1799 with step 5, DEV 3584 x 320 <-> RAW 138 + c, 60 + 5r): H /4 * 9/11, V 1:1 (no code 9, measured) */
    { 1803u, 3520u, 1472u,   46u,   19u, 3520u,  296u, 3u,   9u,  11u, 0u,   1u,   1u, 296u },   /* 3.5K 2.39: RAW 184..3703 x 155..1634, recording 184..3703 x 158..1629 [emulated, 720x296, -1.7 %] */
    { 1803u, 3520u, 1498u,   46u,   17u, 3520u,  300u, 3u,   9u,  11u, 0u,   1u,   1u, 300u },   /* 3.5K 2.35: RAW 184..3703 x 145..1644, recording 184..3703 x 146..1643 [emulated, 720x300, -2.0 %] */
    /* K5: set 1643 = O4 with step 5 (block 368 rows), LCD V code 9 (x2) + fraction [emulated] */
    /* K9: set 1649 = K5 with RD step 9 (block 208 rows), 3.3K 16:9 Full only;
     * DEV 16:9 needs 203 rows (RAW 66..1884 before OB50) => ch 202 (like K5 364 of 366); LCD V variant 4: magnification fraction
     * 9 * 720/3264 = 135/68 => 202 -> 401 [emulated]. */
    { 1649u, 3264u, 1836u,    0u,    0u, 3264u,  201u, 3u,  15u,  17u, 9u, 135u, 136u, 399u },   /* ch 202 -> 201, out 401 -> 399: the 2 rows below the last DEV row are image [emulated, 720x399] */
    { 1643u, 3264u, 1836u,    0u,    0u, 3264u,  364u, 3u,  15u,  17u, 9u,  31u,  56u, 405u },   /* K5 3.3K 16:9: RAW 142..3405 x 66..1885, recording 152..3415 x 60..1895 [emulated, 720x405]; ch 366 -> 364: the last rows of the 368-row block showed a 1 px red-grey line at the bottom (measured) */
    { 1643u, 3264u, 1366u,    0u,   45u, 3264u,  274u, 3u,  15u,  17u, 9u,  11u,  20u, 301u },   /* K5 3.3K 2.39: RAW 142..3405 x 291..1660, recording 152..3415 x 294..1659 [emulated, 720x301] */
    { 1643u, 3264u, 1388u,    0u,   43u, 3264u,  278u, 3u,  15u,  17u, 9u,  16u,  29u, 306u },   /* K5 3.3K 2.35: RAW 142..3405 x 281..1670, recording 152..3415 x 284..1671 [emulated, 720x306] */
    { 1643u, 3072u, 1728u,  106u,    9u, 3072u,  346u, 3u,  15u,  16u, 9u,  17u,  29u, 405u },   /* K5 3K 16:9: RAW 248..3319 x 111..1840, recording 248..3319 x 114..1841 [emulated, 720x405] */
    { 1643u, 3072u, 1286u,  106u,   53u, 3072u,  258u, 3u,  15u,  16u, 9u,   7u,  12u, 301u },   /* K5 3K 2.39: RAW 248..3319 x 331..1620, recording 248..3319 x 334..1619 [emulated, 720x301] */
    { 1643u, 3072u, 1308u,  106u,   51u, 3072u,  262u, 3u,  15u,  16u, 9u,  17u,  29u, 307u },   /* K5 3K 2.35: RAW 248..3319 x 321..1630, recording 248..3319 x 324..1631 [emulated, 720x307] */
    { 1643u, 2880u, 1620u,  202u,   20u, 2880u,  326u, 2u,   3u,   4u, 9u,  23u,  37u, 405u },   /* K5 2.8K 16:9: RAW 344..3223 x 166..1795, recording 344..3223 x 168..1787 [emulated, 720x405] */
    { 1643u, 2880u, 1206u,  202u,   61u, 2880u,  242u, 2u,   3u,   4u, 9u,   5u,   8u, 302u },   /* K5 2.8K 2.39: RAW 344..3223 x 371..1580, recording 344..3223 x 374..1579 [emulated, 720x302] */
    { 1643u, 2880u, 1226u,  202u,   59u, 2880u,  246u, 2u,   3u,   4u, 9u,   5u,   8u, 307u },   /* K5 2.8K 2.35: RAW 344..3223 x 361..1590, recording 344..3223 x 364..1589 [emulated, 720x307] */
    /* K5 2.5K: with cw 2560 the preview froze immediately (16:9 and 2.39, measured). These are the only rows where H decimation /3
     * (code 2) gets a width not divisible by 3 (2560/3 = 853.3) and the fraction is not exactly 720 (38/45 => 720.4); all verified
     * rows give exactly 720 (3.3K 816 * 15/17, 3K 768 * 15/16, 2.8K 960 * 3/4) - presumably the cause.
     * => cw 2556 (= 3 x 852), 852 * 60/71 = 720 exactly, x0 364 (centred, preview 2 px narrower than the recording on each side). */
    { 1643u, 2560u, 1440u,  364u,   38u, 2556u,  290u, 2u,  60u,  71u, 9u,  44u,  63u, 405u },   /* K5 2.5K 16:9: RAW 504..3063 x 256..1705, recording 504..3063 x 258..1697 [emulated, 720x405] */
    { 1643u, 2560u, 1072u,  364u,   75u, 2556u,  216u, 2u,  60u,  71u, 9u,   7u,  10u, 302u },   /* K5 2.5K 2.39: RAW 504..3063 x 441..1520, recording 504..3063 x 442..1513 [emulated, 720x302] */
    { 1643u, 2560u, 1090u,  364u,   73u, 2556u,  218u, 2u,  60u,  71u, 9u,  12u,  17u, 307u },   /* K5 2.5K 2.35: RAW 504..3063 x 431..1520, recording 504..3063 x 432..1521 [emulated, 720x307] */
    { 1643u, 1920u, 1080u,  682u,   74u, 1920u,  218u, 1u,   3u,   4u, 9u,  27u,  29u, 405u },   /* K5 2K 16:9 (Preview Full): RAW 824..2743 x 436..1525, recording 824..2743 x 438..1517 [emulated, 720x405; V4 15/8 -> 408] */
    /* 2K 3:2: ch 256 = 1280/5 => V4 (k5_lcdv 4) 256 * 15/8 = 480 exactly (covering 258 => 483 > 480); code 9 2 * 256 * 15/16 = 480 [emulated] */
    { 1643u, 1920u, 1280u,  682u,   54u, 1920u,  256u, 1u,   3u,   4u, 9u,  15u,  16u, 480u },   /* K5 2K 3:2: RAW 824..2743 x 336..1615, recording 824..2743 x 338..1617 [emulated, 720x480] */
    /* 3.5K 2.20: kept at the end of the table so that a debug kit with an older header still sees the first 56 rows unchanged.
     * Recording 3520x1600 = rows 60..1659 in every Preview (crop_rec C35_HCEN => readout 1803 for the whole family);
     * preview RAW only up to row 1659 (end of readout; red-grey line below) => 1795/1799 ch 532 (rows 60..1655),
     * 1803 ch 320 (rows 60..1659) [emulated] */
    { 1795u, 3520u, 1600u,   16u,    0u, 1760u,  532u, 1u,   9u,  11u, 0u,  27u,  44u, 326u },   /* 3.5K 2.20 Fast: RAW 184..3703 x 60..1655, recording x 60..1659 [emulated, 720x326, -0.3 %] */
    { 1799u, 3520u, 1600u,   46u,    0u, 3520u,  532u, 3u,   9u,  11u, 0u,  27u,  44u, 326u },   /* 3.5K 2.20 Full (O4): RAW 184..3703 x 60..1655 [emulated, 720x326, -0.3 %] */
    { 1803u, 3520u, 1600u,   46u,    0u, 3520u,  320u, 3u,   9u,  11u, 0u,   1u,   1u, 320u },   /* 3.5K 2.20 Full REC: RAW 184..3703 x 60..1659 = recording [emulated, 720x320, -2.1 %] */
    /* X0 Full: DEV column c <-> RAW 138 + c (B0 64 + window x1 13 * 4 + 22), DEV row r <-> RAW 66 + 5r; X0 recording starts at column 152, row 60 (measured) */
    { 1905u, 3840u, 1536u,   14u,    0u, 3840u,  304u, 3u,   3u,   4u, 0u,  15u,  16u, 285u },   /* UHD 2.50 Full: RAW 152..3991 x 66..1585 (recording 60..1595, 98.96 %) [emulated, 720x285, +-0.0 %] */
    { 1545u, 3072u, 1920u,   14u,    0u, 3072u,  381u, 3u,  15u,  16u, 0u,  75u,  64u, 446u },   /* 3K 1.60 Full: RAW 152..3223 x 66..1970 (99.22 %), V magnification 75/64 without code 9 (= k5_lcdv 4, measured) [emulated, 720x446, -0.1 %] */
    { 1909u, 3840u, 1536u,   14u,    0u, 3840u,  168u, 3u,   3u,   4u, 0u,  27u,  16u, 283u },   /* UHD Full half: RAW 152..3991 x 70..1581 (98.4 %), V magnification 27/16 without code 9 [emulated, 720x283, -0.2 %] */
    { 1549u, 3072u, 1920u,   14u,    0u, 3072u,  211u, 3u,  15u,  16u, 0u, 135u,  64u, 445u },   /* 3K Full half: RAW 152..3223 x 70..1968 (98.9 %), V 135/64 (x2.11 > K9 x1.99, measured) [emulated, 720x445] */
    /* X0 Half: DEV column c <-> RAW RX + c (RX = C + 4 * 18 + 22: UHD 1054, 3K 670), DEV row r <-> RAW 252 / 372 + 3r;
     * 1984 px window (cx 24) centred on the recording with the same aspect, square pixel V 135/124 as set 1637 (measured) */
    { 1907u, 3840u, 1536u,   24u,   60u, 1984u,  264u, 1u,  45u,  62u, 0u, 135u, 124u, 287u },   /* UHD 2.50 Half: RAW 1078..3061 x 432..1223 (1984 x 792, aspect 2.505) [emulated, 720x287] */
    { 1547u, 3072u, 1920u,   24u,    9u, 1984u,  414u, 1u,  45u,  62u, 0u, 135u, 124u, 450u },   /* 3K 1.60 Half: RAW 694..2677 x 399..1640 (1984 x 1242, aspect 1.597) [emulated, 720x450] */
    /* 4K 2.71: recording 4096 x 1510 = RAW columns 152..4247 x buffer rows 2..1511 (OB offset 58); Full / Full half
     * DEV column c <-> RAW 214 + c (RX = B0 64 px + 4 * 32 + 22), DEV row r <-> buffer 10 + 5r / 18 + 9r; Half RX 1182, DEV row r <-> 182 + 3r
     * [emulated, width 720] */
    { 2025u, 4096u, 1510u,    0u,    0u, 3968u,  299u, 3u,  45u,  62u, 0u, 225u, 248u, 271u },   /* 4K Full: RAW 214..4181 (96.9 %) x buffer 10..1504 (99.0 %), V 225/248 = 5 * 720/3968 [emulated, 720x271, -0.1 %] */
    { 2029u, 4096u, 1510u,    0u,    0u, 3968u,  164u, 3u,  45u,  62u, 0u,  49u,  30u, 267u },   /* 4K Full half: RAW 214..4181 x 18..1493 (97.7 %), V magnification 49/30 (x1.63 < K9 x1.99, measured) without code 9 [emulated, 720x267, -0.3 %] */
    { 2031u, 4096u, 1510u,    0u,    0u, 3968u,  212u, 3u,  45u,  62u, 0u,  47u,  37u, 269u },   /* 4K Full 3/4: RAW 214..4181 x buffer 14..1497 (98.3 %), V 47/37 ~ 7 * 720/3968 (x1.27, 2029 x1.63, measured) without code 9 [emulated, 720x269, -0.1 %] */
    { 2027u, 4096u, 1510u,   24u,   70u, 1984u,  244u, 1u,  45u,  62u, 0u, 135u, 124u, 265u },   /* 4K Half: RAW 1206..3189 x 392..1123 (1984 x 732 = 2.710, recording 2.713), V 135/124 as the Half rows above [emulated, 720x265, -0.2 %] */
};
#define X5RC_N ((int)(sizeof(x5rc_tab) / sizeof(x5rc_tab[0])))
static inline const x5rc_t *x5rc_find(uint32_t set, uint32_t rec) { if (!rec) return 0; for (int i = 0; i < X5RC_N; i++) if (x5rc_tab[i].set == set && x5rc_tab[i].w == (rec >> 16) && x5rc_tab[i].h == (rec & 0xFFFFu)) return &x5rc_tab[i]; return 0; }
extern int __attribute__((weak)) crop_x5_rec_req;   /* crop_rec: recording w<<16 | h, 0 = unchanged; menu choice */
extern int __attribute__((weak)) crop_x5_rec;       /* crop_rec: applied just before the LV restart */
static volatile uint32_t x5t_rec = 0, x5t_out = 0, x5t_out_run = 0, x5rc_n = 0, x5rc_miss = 0;   /* recording geometry in the te2 rows, height of the LCD output (te2 rows / running LV) */
volatile uint32_t lvfix_pwr_ev = 0;   /* mirror of fx_pwr_ev for crop_rec: no card write after the power switch */
static volatile uint32_t lvfix_tev[LT_N] = { 0 };   /* event counters for lvtest (lvfix_api.h LT_*), only incremented */
/* Probe for a frozen LCD after a Half -> Half switch - see HZ_* in lvfix_api.h. Active only with the debug kit (without the kit nothing).
 * lvtest writes the log; it is the freeze detector of the T2 part "Half switch fast". Events go only through the DIAG_EV2 tap
 * (ring buffer and timing live in lvtest). */
extern volatile int lvfix_dbgkit;
static volatile uint32_t lvfix_hz[HZ_NL] = { 0 };   /* hook counters only; samples K1..K4 and DS/LV edges are taken by lvtest (hooks.tick) */
static inline int hz_ok(void) { return lvfix_dbgkit; }
static void hz_ev(uint32_t code, uint32_t arg)   /* called from hooks and tasks: kit tap (client is RAM only, short cli/sei) */
{
    if (!hz_ok()) return;
    DIAG_EV2(code, arg);
}
/* EEKO stage FACE (LESRSZ i0 C0F11344 + channel C0F04600) scales the develop OUTPUT by the ratios in the slot row of table
 * 0x01E4C284 (+0x20 fraction H large/small, V large/small, +0x30 decim H, +0x34 decim V) into the FaceYuv image for lvface.
 * Canon sets them for native x1 (1904x1274) and x5 (1152x768) so that the result is EXACTLY 428x286 = 183 612 B
 * (= W * H * 3/2 of the lvface buffer with 0x0BADFACE markers).
 * Our x5 sets deliver a different develop size (measured) => Half 1637 754x143 = 161 590 B (end not overwritten => lvface "Bad Face"
 * forever => ALO_TARGET hangs => Half freezes, measured: markers + 0/69 detections in x5); Full/Fast/3.5K 205..490 kB (write PAST the buffer).
 * This is an input of the EEKO derivation: at init of our set (x5_ssd_hook) FACE row 5 = values that give the native 428x286 for the
 * develop output of the set [emulated 9/9, FACE registers only]; native / unknown size => ROM values. */
/* Always on (measured: Half switch fast 0/72 freezes, All 100/100 + 30/30). */
static volatile uint32_t face1_set = 0, face1_rest = 0, face1_bad = 0, face1_miss = 0, face1_cur = 0, face1_rb = 0, face1_rb2 = 0;
volatile uint32_t lvfix_te2rec = 0;   /* mirror of x5t_rec for crop_rec (waits before the x5 init like lvfix_te2w) */
static inline uint32_t x5_out_eff(void)   /* LCD output height for the histogram window / bars; while waiting for the LV restart (menu choice) the smaller of running and new - the window must not exceed the output (LCD hang) */
{
    uint32_t o = x5t_out;
    int pend = (&crop_x5_w && &crop_x5_w_req && crop_x5_w != crop_x5_w_req) || (&crop_x5_rec && &crop_x5_rec_req && crop_x5_rec != crop_x5_rec_req);
    if (!pend) { x5t_out_run = o; return o; }   /* called by ticks 10x/s => running geometry = the last one without a pending change */
    if (x5t_out_run && x5t_out_run < o) o = x5t_out_run;
    return o;
}
/* Supported develop widths (emulation of Canon FUN_0050c464 for SSLT W+16). 3264 = whole recording: develop 769 * 6528 B = 5.0 MB
 * > native sel 0xD 0x4A2000 => pya_apply moves A/B to the areas DEVA_BASE 0x4C580000 / DEVB_BASE 0x51680000 (0x880000, canary):
 * l1 = +0x178 lo (lvlW1 - 12), pad = words +0x60/+0x94/+0xC8/+0xFC/+0x130 of slot SSDEV, te2 H decim/fraction, V decim/fraction,
 * canvas inst2, LCD output. */
/* sw = width of SSLT/pyramid/LCD (whole row), wd = width of the develop pass (slot +0x13C/+0x15C), wp = output pitch (slot +0x150/+0x170),
 * tile = 0 single pass, 1 right tile only (fixed), 2 tiles alternating per frame. */
typedef struct { uint32_t w, l1, pad[5], hd, hn, hdn, vd, vn, vdn, i2n, i2d, out, sw, wd, wp, tile, lw, rz, ab, l1b, h, at, cx; } x5w_t;   /* cx = LCD crop of cx develop columns on each side (te2 +0x20 = cx, +0x28 = sw - 2*cx), default path only (no x5rc row) */   /* at = time tiles L/R from RAW (tile 0!) */   /* h = SSLT/L0 height of the height set (0 = native 784) */   /* l1b = develop from pyramid L1 (1 = +0x178 L2, 2 = +0x178 unchanged) */   /* ab = stream B L0/L1 at A+0xB80 */   /* lw = row width for the LCD (0 = sw); rz = inst1 H 2:1 */
#define X5WT_N 50   /* K9 1649, X0 UHD 1905, 3K 1545, Full half 1909, 1549, Half 1907, 1547, 4K 2025, 2029, 2027, 4K Full 3/4 2031 */
static const x5w_t x5wt[X5WT_N] = {
    /* 2048 = HW width of one develop pass on the 5D3 (measured: data only in columns 0..2047; EOSM 2868). Pads = native x5,
     * l1 = lvlW1 1044 - 12; LCD H /2 -> 1024 * 45/64 -> 720, V /1 * 45/128 -> 270; canvas 15/16 (1920x720); develop 3.1 MB without
     * relocation; Black_Bar 2 (clean right edge). */
    { 2048u, 1032u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  45u,  64u, 0u,  45u, 128u, 15u, 16u, 270u, 2048u, 2048u, 2048u, 0u },
    { 1904u,  960u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  90u, 119u, 1u,   3u,   4u, 1u, 1u, 288u, 1904u, 1904u, 1904u, 0u },   /* works live */
    { 2560u, 1288u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,   9u,  16u, 0u,   9u,  32u, 3u, 4u, 216u, 2560u, 2560u, 2560u, 0u },   /* LCD shows only ~80 % => disabled in the menu */
    /* The 63 % band is the line memory of the V decimation (/4 <= 512 px; 512/816) or the 2048 px input => V /1 and the whole vertical
     * scaling by the fraction: H /4 -> 816 * 15/17 -> 720, V /1 * 15/68 -> 169 (a V fraction of 0.176 works live).
     * If it stays at 63 % => the 2048 limit is at the input of the crop/H decimation. */
    { 3264u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 3264u, 3264u, 0u },   /* develop 5.0 MB > 0x4A2000 => relocation (pya sel 0xD) */
    /* Tiles: pyramid/LCD full 3264 (as 3264), develop 1984 px (< 2048), output pitch 3264 (like the Canon slot k7 816/1716),
     * pads for 1984 = pads of 3264, l1 1000; shared buffer X = DEVA_BASE + 0x2000; right tile x0 = 1280 (overlap 704 px). */
    { 3265u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 1u },   /* right tile only, fixed */
    { 3266u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 2u },   /* alternating */
    /* Tile modes 1/2 gave noise on the left 0..1983 and an output that is NOT shifted (measured); split into one variable each:
     * 3267 without shift (does a geometry width != pitch give an image?), 3268 only shifts the OUTPUT job+0x18 (+2560 B). */
    { 3267u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 3u },   /* without shift */
    { 3268u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 4u },   /* output shift only */
    /* Develop narrower than the pyramid = noise, and shifting the job+0x18 output does NOT move it (measured) => the tile is selected by the
     * readout WINDOW (crop_rec 383D4/DC on the right), the whole chain 1984 px (like the live 1904/2048), output pitch 3264, output
     * shifted via MEMNAVI AllocateWrite sel 0xD (+2560 B), LCD reads GetRead X 3264. */
    { 3269u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 5u, 3264u },   /* right tile by the window (works live) */
    /* Window tiles ALTERNATE per frame: clock = develop job (0xFF34310C, 1x/frame), window 383D4/DC (the lvfix engio hook replaces the
     * crop_rec write) and the AllocateWrite sel 0xD write shift in the same rhythm; the phase (0..3, menu) compensates the window -> develop delay. */
    { 3270u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 6u, 3264u },   /* alternating by the window */
    /* Phase 0 swaps the tiles, other phases work, but the window <-> develop relation by job counting can drift between sessions (measured)
     * => tile BOUND TO THE PYRAMID SET. 3271 = L R L R, shared buffer X (like 3270, no phase); 3272 = L L R R + output A/B (DEVA/DEVB)
     * => each buffer alternately gets both tiles, the LCD never reads a buffer being written. */
    { 3271u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 7u, 3264u },   /* sync */
    { 3272u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 8u, 3264u },   /* sync + 2 buffers */
    /* 2 buffers are clean, but the edges "warp": each buffer has its second half 2 frames older => the display jumps back and forth in time;
     * tiles sync = tearing (measured). L R L R + output A/B + after the job starts an EDMAC copy of the unwritten part (1280 px) from the
     * previous buffer => each buffer has both newest halves, the LCD never reads a buffer being written. */
    { 3273u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 1984u, 1984u, 3264u, 9u, 3264u },   /* 2 buffers + copy */
    /* ONE pass, develop LESRSZ inst1 SCALES horizontally 2:1 AFTER the core. The only difference against "3264" = inst1 H ratio
     * (EEKO table 0x01E4C284 row 5 [0]/[1] 1/1 -> 160/80) + slot output field 1632. EEKO cmd2 FUN_01e15178: core input = tab[0] * slot+0x15C / tab[1]
     * = 160 * 1632/80 = 3264 (1A00C as "3264"); inst1 FUN_01e14bd6/01e05b70: 3264 * 80/160 = 1632, d 80 => p 6 / 819 (= Canon 720p 119/80).
     * Pyramid/SSLT/window/pads = "3264" (rz => pyramid H from sw, not from wd); LCD 1632 /2 -> 816 * 15/17 -> 720, V /1 * 15/68 -> 169,
     * canvas 1/1; output DEVA/DEVB as "3264". */
    { 3274u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  15u,  17u, 0u,  15u,  68u,  1u,  1u, 169u, 3264u, 1632u, 1632u, 0u, 1632u, 1u },   /* inst1 H 2:1 */
    /* The inst1 H 2:1 pass hits a limit in the core => tiles. Why "tile 0-shift" (3267) gave noise: off1b of the level reader
     * (slot block l +0x1C) stayed at width 1984 => read pitch 1792+0xBA0 = 4768 B, while SSLT 3264 writes 2912+0xBA0 = 5888 B. The only change
     * against 3267: off1b_l += ((sw>>l) - (wd>>l)) * bpp_l/8 = 1120/1120/1280/640/320 => a 1984 px crop of the FULL pyramid. tile 10 = left
     * (no shift), tile 11 = right (job[0..4] += x5j_off, output AW sel 0xD +2560). Step towards 2 jobs per frame from the same set (no time seam). */
    { 3275u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 10u },   /* left */
    { 3276u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 11u },   /* right */
    /* 3277/3278: geometry of 3276 (full pyramid, develop 1984, pitch 3264, off1b), outputs A/B to DEVA/DEVB like 3264 (no shared X).
     * SsDevelopStage (DryOS state object, ROM matrix 0xFF8055BC 5x5): the cell (input 2 "path done", state 3 "running") = Canon
     * ssdevPathComplete 0xFF184450, redirected to x5d_done (RAM copy of the matrix, obj+0x10). tile 12 = passive (only measures and calls Canon),
     * tile 13 = after the left tile a 2nd SSDEV_StartSsDevelopPath 0xFF34310C with the right one (job[0..4] += x5j_off, job[6]/[7] += 2560);
     * Canon completes only after the right one => both halves from the SAME frame. */
    { 3277u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 12u },   /* two jobs, passive */
    { 3278u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 13u },   /* two jobs per frame */
    /* Measured: single job, right tile clean; left tile bad ~940 px from the left edge; two jobs per frame froze the camera without a log.
     * 3279 = 3275 + level L0/L1 stream B at A+0xB80 instead of A+0x800: SSLT writes B at A+0x800 (S+0xA4/+0xA8, ROM 0xFF9600BC), develop reads
     * B at A+0x800 (ROM table 0xFF93F870) => a full-width row of 2912 B > 0x800 => A overwrites the first 864 B of row B (columns 0..~987).
     * 0xB80: A [0,2912), B [2944,5856) < pitch 5888.
     * Write: x5_sslt (shadow S), read: ply_hook (message cmd3 FF511004, L0B +0x20 / L1B +0x28), only when the live S (0x567C8) has B - A = 0xB80.
     * 3280 = two-job diagnostics: 2nd job only ONCE (>= 48 jobs after activation), event timeline + EEKO LV path state (0x41E806F0 +0x38),
     * 150 ms guard => post "path done" via handle[0x7F] (FF183D5C) => Canon completes; without the AB fix (one variable vs 3278). */
    { 3279u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 10u, 0u, 0u, 1u },   /* single job, left tile + AB */
    { 3280u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 14u },   /* two jobs, one-shot diagnostics */
    /* A 2nd kick right after 0x30e is lost in EEKO: FUN_01e1b7d0 clears bit 8 only after the reply, case 0x20 in state 8 only "defers" the kick
     * without re-posting it. 3281 = right tile + AB, 3282 = two jobs passive + AB (+ start detector probe), 3283 = two jobs, DEFERRED kick once
     * (delay x5k_delay, HP timer -> task lvfix_x5k, detector ch 0x0A C0F04A00 bit0 / C0F04A08, up to 4 attempts),
     * 3284 = two jobs, deferred kick every frame (+ AB). */
    { 3281u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 11u, 0u, 0u, 1u },   /* right tile + AB */
    { 3282u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 12u, 0u, 0u, 1u },   /* two jobs passive + AB */
    { 3283u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 15u, 0u, 0u, 1u },   /* two jobs, deferred kick once + AB */
    { 3284u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  15u,  17u, 0u,  15u,  68u, 10u, 17u, 169u, 3264u, 1984u, 3264u, 16u, 0u, 0u, 1u },   /* two jobs, deferred kick every frame + AB */
    /* Like FIRE: develop from pyramid level L1 (half resolution, 1632 < core limit 2037) = 1 pass, full width, no seam, Canon A/B,
     * 0.61 Mpx/frame (< native 0.88). SSLT/window/pyramid = 3264 + AB (stream B of L1 has the same overlap). Slot: level count +0x28 = 0,
     * block 0 <- block 1 (p1 1, fmt 2, xb 1632, yb 392, off1b 0xBA0), block 0 pads 8/8 (row 14*(8+1632+8+16)/8 = 2912 B = SSLT pitch),
     * +0x178 = L2 dimensions (3285) / unchanged (3286), output 1632x376; message cmd3 (ply_hook, after AB): level addresses shifted by 1
     * (L1 -> block 0). LCD 1632 /2*15/17 x /1*15/34 => 720x166. */
    { 3285u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  15u,  17u, 0u,  15u,  34u,  1u,  1u, 166u, 3264u, 1632u, 1632u, 0u, 1632u, 0u, 1u, 1u },   /* L1 base */
    { 3286u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  15u,  17u, 0u,  15u,  34u,  1u,  1u, 166u, 3264u, 1632u, 1632u, 0u, 1632u, 0u, 1u, 2u },   /* L1 base, +0x178 unchanged */
    /* 3285 measured: cmd2 OK, 0 jobs. EEKO emulation (20/20 vs M0) => the only out-of-range value = L0 reader crop C0F3AC04/AC38 = 0x7FFD7FFD
     * = (pad 8 - border 14) >> 1 (block 0 border = 14, FUN_01e130ee). One variable: develop width 1632 -> 1620 (Canon k4 1620x1080)
     * => block 0 pads 14/14 (x5_ssd_hook), reader row still 14+1620+14+16 = 1664 px = 2912 B = SSLT L1 row; output 1620x376 (pitch 3240 B
     * like k4), LCD 1620 /2*15/17 -> 714 (width like FIRE). Pyramid/SSLT/window/AB/+0x178/+0x188 = 3285. */
    { 3287u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  15u,  17u, 0u,  15u,  34u,  1u,  1u, 166u, 3264u, 1620u, 1620u, 0u, 1620u, 0u, 1u, 1u },   /* L1 1620, pads 14/14 */
    /* Measured: the LCD reads a 1620 px output (3240 B, not 16 px aligned) with ~6 px/row skew => rainbow diagonal stripe; 1904/2048 work on the LCD.
     * 3288 = L1 width 1600 (3200 B, 64 B aligned), block 0 pads 24/24 (reader row still 24+1600+24+16 = 1664 px = 2912 B,
     * crop (24-14)>>1 = 5, emulation OK), LCD 1600 /2*9/10 -> 720, V 376*9/20 -> 169. */
    { 3288u, 1640u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,   9u,  10u, 0u,   9u,  20u,  1u,  1u, 169u, 3264u, 1600u, 1600u, 0u, 1600u, 0u, 1u, 1u },   /* L1 1600, pads 24/24 */
    /* Set 1632 for G8 (RD gather 8/8 => 1 pass over the full recorded width, 24 fps).
     * SSLT S+0x14 1648 / mcfg 1676 (W+16 / W+44), pads from the pyramid emulator (lvlW 1672/836/412/206/103), l1 = 836 - 12;
     * LCD H /2 -> 816 * 15/17 -> 720, V /1 * 15/68 -> 169.
     * EEKO cmd2 emulation: 0 asserts, C0F1A00C 0x02FF065F, C0F04A10 0x03000CC0 (emulator validated on live 2048: 25/26 registers = camera). */
    { 1632u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 1u,  15u,  17u, 0u,  15u,  68u,  1u,  1u, 169u, 1632u, 1632u, 1632u, 0u },
    /* Height sets for a1 (G8 1632 + vertical step 3 => the whole 3.3K frame). Width = 1632 (measured), h = SSLT/L0 height:
     * 1635 = V624 (DEV 1632x608 <-> RAW 160..3415 x 66..1889 = 99.3 %, LCD V /1*2/3 -> 720x405; the main set by design),
     * 1634 = V608 (DEV 1632x592 <-> RAW 86..1861 = 96.7 %, 720x394; L4 even = fallback).
     * Emulation SSLT 24/29 + EEKO cmd2..cmd3 25/26 + LCD 11/11 vs camera => 0 asserts. */
    { 1634u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 1u,  15u,  17u, 0u,   2u,   3u,  1u,  1u, 394u, 1632u, 1632u, 1632u, 0u, 0u, 0u, 0u, 0u, 608u, 0u },   /* V608 */
    { 1635u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 1u,  15u,  17u, 0u,   2u,   3u,  1u,  1u, 405u, 1632u, 1632u, 1632u, 0u, 0u, 0u, 0u, 0u, 624u, 0u },   /* V624 */
    /* a1 alternating halves: = 1635 (SSLT/pyramid/develop core 1632 x V624) + develop output at pitch 3264 (wp) and the LCD reads the full
     * 3264 row (lw), H /4*15/17, V /1*2/3 -> 405, canvas 10/17 (like 3273); tile 0 (tile >= 12 = two-job matrix, other tiles overwrite the job),
     * at 1 = a1 reads the RAW L/R half alternately, the other half is copied (x5cp). Emulated: LCD + cmd2 0 asserts. */
    { 1636u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 0u,   2u,   3u, 10u, 17u, 405u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 624u, 1u },   /* a1 alternating halves */
    /* Half: centre 2032 px (< core limit ~2037) 1:1 without G8, vertical step 3 (h 400 => DEV 2032x384 = 1152 RAW rows),
     * pads/l1 from the pyramid emulator Ws 2048 (= row 1904, l1 1024), LCD H /2*2/3 -> 677, V /1 bypass -> 384 (exact ratio 1.764),
     * no relocation (native sel 0xD 1.56 MB). Emulated: LCD + cmd2 0 asserts. */
    { 1637u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  45u,  62u, 0u,  31u,  32u,  1u,  1u, 372u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 400u, 0u, 24u },   /* Half: DEV columns 0..17 have no chroma (green stripe on the left, measured) => LCD crop 24|1984|24, /2*45/62 => 720x372; V 31/32 (VRAM is always 720/row) */
    /* O4: = 1636 (width 1632, wp 3264, LCD 3264, H /4*15/17, V /1*2/3, canvas 10/17) + height h 1280 => develop 1632 x 1264
     * = L half (DEV 0..607) + border 2 x 24 + R half (DEV 656..1263) stacked; at 2 = a1 reads both blocks in 1 frame, R copied to the
     * upper right; LCD V = O4_H (608), not h - 16. Emulated: SSLT / EEKO cmd2..kick2 / LCD 0 asserts (h 1248..1344); pyramid in native
     * slots 73-81 %; output 7.88 MB in DEVA/DEVB (646 kB spare). */
    { 1639u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 0u,   2u,   3u, 10u, 17u, 405u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 1280u, 2u },   /* O4 */
    /* K5: = 1639 with RD step 5 - block h 368 + border 24 => develop 1632 x 784, SSLT h 800 (/32, L4 even); pads/l1 = 1639 (independent of height);
     * LCD 3264 x 368, H /4*15/17, V code 9 (x2)*11/20 => 720 x 404 (16:9 via x5rc 31/56 => 405), emulated 0 asserts;
     * Canon never uses code 9 in te2 = risk (switch k5_lcdv). */
    { 1643u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 9u,  11u,  20u, 10u, 17u, 404u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 800u, 2u },   /* K5 */
    /* K9: = 1643 with RD step 9 - block h 208 + border 24 => develop 1632 x 464, SSLT h 480 (/32); pads/l1 = 1643 (independent of height);
     * emulated sslt 0 asserts: 38070 0x01E701A2, 3844C 0x01DF01A1; cmd2 0 asserts: 1A00C 0x01CF065F, 04A10 0x01D00CC0, 3ADB4 0x00F00346.
     * LCD V code 9 is replaced by variant 4 (k5_lcdv). */
    { 1649u,  824u, { 0x00780018u, 0x003C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  15u,  17u, 9u, 135u, 136u, 10u, 17u, 412u, 1632u, 1632u, 3264u, 0u, 3264u, 0u, 0u, 0u, 480u, 2u },   /* K9 */
    /* 2K 16:9: 1 block 2032 px (= 1637 Half: pads/l1 Ws 2048, window x 186..705) STEP 1 (every row), h 1184 => develop 2032x1168
     * (emulated cmd2 0 asserts: 1A00C 048F07EF, 04A10 04900FE0), LCD H /2*90/127, V /2*25/36 -> 720x405 (emulated LCD 0 asserts:
     * 11308 000A1924, 11314 024702CF, 1192C 048F07EF); native output buffers sel 0xD (4 750 816 <= 4 857 856 B), pyramid in the FIRE
     * slots (L1 3.57 MB > 2.62 MB), no copy and no RAW2 (RD always before ch4). */
    { 1641u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  90u, 127u, 1u,  25u,  36u,  1u,  1u, 405u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 1184u, 0u },   /* 2K */
    /* 3.5K Fast: CENTER_Z x5 (RAW 3744x1790, pitch 6552 B) = 1635 with width 1792 (G8 half of 3744 = 1872 covers the window 52..1888 - pad),
     * h 592 => DEV 1792x576 <-> RAW 60..1785 (step 3, r0 -75); pads/l1 from the pyramid emulator Ws 1808 (pad 88/44/0/2/3, lvlW1 916 - 12);
     * LCD H /2*45/56, V 29/48 -> 720x348; emulated cmd2 0 asserts: 1A00C 023F06FF, 04A10 02400E00, 3ADB4 01280396;
     * output 2.06 MB in native sel 0xD, pyramid in native slots (L0 56 % / L1 60 %). */
    { 1795u,  904u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 1u,  45u,  56u, 0u,  29u,  48u,  1u,  1u, 348u, 1792u, 1792u, 1792u, 0u, 0u, 0u, 0u, 0u, 592u, 0u },   /* 3.5K Fast */
    /* 3.5K Full (O4 like 1639): 2 x 1792 stacked (L DEV 0..575, border 2 x 24, R 624..1199), h 1216, wp 3584
     * (output 7168 B x 1201 = 8 608 768 <= DEVA - 0x2000), LCD reads 3584 x 576 (H /4*45/56, V 29/48 -> 720x348, canvas 15/28);
     * pads/l1 = 1795 (Ws 1808). Emulated cmd2 1799 h1216 0 asserts: 1A00C 04AF06FF, 04A10 04B00E00; LCD 0 asserts.
     * Pyramid in the FIRE slots (62 % / 67 %), RAW2 fs0 11 741 184 >= RAW 11 728 080 (measured), DEVA/DEVB/pyrA/pyrB not live in
     * CENTER_Z, no overlap with RAW (measured). */
    { 1799u,  904u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  56u, 0u,  29u,  48u, 15u, 28u, 348u, 1792u, 1792u, 3584u, 0u, 3584u, 0u, 0u, 0u, 1216u, 2u },   /* 3.5K Full */
    /* 3.5K Full REC: = 1799 with RD step 5 - block h 320 + border 24 => develop 1792 x 688, SSLT h 704 (/32, L4 44 even);
     * pads/l1 = 1799 (independent of height); LCD 3584 x 320, H /4*45/56, V 1:1 (no code 9) => 720 x 320, 2.39/2.35 via x5rc 296/300
     * (emulated cmd2/sslt/lcd 0 asserts). */
    { 1803u,  904u, { 0x00580018u, 0x002C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  56u, 0u,   1u,   1u, 15u, 28u, 320u, 1792u, 1792u, 3584u, 0u, 3584u, 0u, 0u, 0u, 704u, 2u },   /* 3.5K Full REC */
    /* X0 Full: = 1803 with block width 1952 (UHD) / 1568 (3K; block 384, h 832) - wd = smallest multiple of 32 covering the recording
     * from RAW 138 (RX = 2 mod 4); pads/l1 from the pyramid emulator (Ws = wd + 16; l1 = lvlW1 - 12), L0 1952 + pad = 2048 like 1904 (measured);
     * LCD H /4*45/61 / /4*45/49, V 1:1 (default without x5rc), canvas 1920/lw (emulated sslt/cmd2/lcd 0 asserts) */
    { 1905u,  984u, { 0x00380018u, 0x001C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  45u,  61u, 0u,   1u,   1u, 30u, 61u, 320u, 1952u, 1952u, 3904u, 0u, 3904u, 0u, 0u, 0u, 704u, 2u },   /* X0 UHD 2.50 Full */
    { 1545u,  792u, { 0x00380018u, 0x001C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  45u,  49u, 0u,   1u,   1u, 30u, 49u, 384u, 1568u, 1568u, 3136u, 0u, 3136u, 0u, 0u, 0u, 832u, 2u },   /* X0 3K 1.60 Full */
    /* X0 Full half: = Full with the block width, RD step 9 (like K9 1649), block 176 / 224 rows, SSLT h 416 / 512 (emulated sslt/cmd2/lcd 0 asserts) */
    { 1909u,  984u, { 0x00380018u, 0x001C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  45u,  61u, 0u,   1u,   1u, 30u, 61u, 176u, 1952u, 1952u, 3904u, 0u, 3904u, 0u, 0u, 0u, 416u, 2u },   /* X0 UHD 2.50 Full half */
    { 1549u,  792u, { 0x00380018u, 0x001C000Cu, 0x000C000Cu, 0x000A0008u, 0x00050004u }, 3u,  45u,  49u, 0u,   1u,   1u, 30u, 49u, 224u, 1568u, 1568u, 3136u, 0u, 3136u, 0u, 0u, 0u, 512u, 2u },   /* X0 3K 1.60 Full half */
    /* X0 Half: = row 1637 (2032 px 1 pass, pads/l1 Ws 2048, LCD cx 24 /2*45/62, V 31/32 = fallback without x5rc); UHD h 400 = 1637
     * (h < 400 at width 2032 = EEKO assert EekoOhyearKiPrm.c:167 in emulation), 3K h 448 (DEV 432 covers the 1242-row crop)
     * (emulated sslt/cmd2/lcd 0 asserts) */
    { 1907u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  45u,  62u, 0u,  31u,  32u,  1u,  1u, 372u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 400u, 0u, 24u },   /* X0 UHD 2.50 Half */
    { 1547u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  45u,  62u, 0u,  31u,  32u,  1u,  1u, 418u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 448u, 0u, 24u },   /* X0 3K 1.60 Half */
    /* X0 4K 2.71: Full / Full half = O4 two blocks of 1984 (not 2016: chroma limit L0 lvlW + pad <= 2048, measured with tile 1984) - pads/l1
     * = tile 1984 (measured), LCD H /4*45/62, V 1:1, canvas 15/31 (3968*15/31 = 1920), SSLT h 672 / 416; Half 2027 = row 1637
     * (h 400 = lowest without assert EekoOhyearKiPrm.c:167, emulated + measured) (emulated sslt/cmd2/lcd 0 asserts; cmd2 of 2027 bit-identical to 1637) */
    { 2025u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  62u, 0u,   1u,   1u, 15u, 31u, 304u, 1984u, 1984u, 3968u, 0u, 3968u, 0u, 0u, 0u, 672u, 2u },   /* X0 4K Full */
    { 2029u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  62u, 0u,   1u,   1u, 15u, 31u, 176u, 1984u, 1984u, 3968u, 0u, 3968u, 0u, 0u, 0u, 416u, 2u },   /* X0 4K Full half */
    { 2031u, 1000u, { 0x00180018u, 0x000C000Cu, 0x000C000Cu, 0x000A0008u, 0x00070004u }, 3u,  45u,  62u, 0u,   1u,   1u, 15u, 31u, 224u, 1984u, 1984u, 3968u, 0u, 3968u, 0u, 0u, 0u, 512u, 2u },   /* 4K Full 3/4: width = 2025, h 512 = 1549 (measured; SSLT 38070 0x020701FA, cmd2 0 new writes in emulation) */
    { 2027u, 1024u, { 0x00680018u, 0x0034000Cu, 0x000C000Cu, 0x00080008u, 0x00040004u }, 1u,  45u,  62u, 0u,  31u,  32u,  1u,  1u, 372u, 2032u, 2032u, 2032u, 0u, 0u, 0u, 0u, 0u, 400u, 0u, 24u },   /* X0 4K Half (= 1637) */
};
static inline const x5w_t *x5w_find(uint32_t w) { for (int i = 0; i < X5WT_N; i++) if (x5wt[i].w == w) return &x5wt[i]; return 0; }
/* tile clock */
static volatile uint32_t x5_fc = 0, x5_wsub = 0, x5_aw_r = 0, x5_aw_l = 0;
static inline uint32_t x5_win_tile(void) { return x5_fc & 1u; }                                                   /* window tile */
static inline uint32_t x5_dev_tile(void) { return x5_fc & 1u; }   /* develop tile (phase 0) */
/* The tile is bound to the PYRAMID SET, not to frame counting. ROM: evfReadOutDoneInterrupt FF16C220 allocates the pyramid sel 7..B
 * (AllocateWrite) BEFORE the SSLT start (FUN_00331178/00331750, new set ctx+0x78..); FUN_00183fc8 writes the frame's pyramid addresses into
 * job 0x46690[0..4] BEFORE AllocateWrite sel 0xD (develop output). => at AllocateWrite sel 7 pick the tile and write the window AT ONCE
 * (MMIO + shadow like Canon EngDrvOut), remember the tile for the set (A/B); at AllocateWrite sel 0xD read it back by the set of job[0].
 * Phase (x5_ph, fixed 0): bit0 = window one allocation late, bit1 = swap. */
static volatile uint32_t x5_wt = 0, x5_tprev = 0, x5_c7 = 0, x5_tof[2], x5_w7[2], x5_dq[2][2], x5_j0bad = 0, x5_t7 = 0, x5_dtmin = 0xFFFFFFFFu, x5_dtmax = 0, x5_evn = 0;
static volatile uint8_t x5_ev[32];   /* last events: 0x80|set<<1|tile = AW sel 7, 0x40|output<<2|set of job[0]<<1|tile = AW sel 0xD */
static inline uint32_t x5_ph(void) { return 0u; }   /* window phase relative to the allocation: fixed 0 */
#define DEVA_BASE_X5 0x4C580000u   /* = DEVA_BASE / DEVB_BASE (defined later at pya_apply) */
#define DEVB_BASE_X5 0x51680000u
/* Copy: ML edmac_copy_rectangle_adv (channels 0x19/0x11 like mlv_lite during REC), in its own task (a semaphore cannot be taken from
 * an interrupt); not during REC (mlv_lite holds the channels). */
/* Without a lock EVERY copy hit "EDMAC timeout" 1 s (measured, SetEDmac 0x19/0x11 correct) => like mlv_lite: lock the EDMAC resources
 * (edmac_memcpy_res_lock = LockEngineResources of channels 0x19/0x11 + connection 6) AROUND each copy (held only ~ms => mlv_lite is not
 * blocked during REC), own 100 ms wait without NotifyBox, on timeout AbortEDmac on both channels (otherwise they stay hung). */
extern void *edmac_copy_rectangle_cbr_start(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h, void (*cbr_r)(void *), void (*cbr_w)(void *), void *cbr_ctx) __attribute__((weak));
extern void edmac_copy_rectangle_adv_cleanup(void) __attribute__((weak));
extern void edmac_memcpy_res_lock(void) __attribute__((weak));
extern void edmac_memcpy_res_unlock(void) __attribute__((weak));
static volatile uint32_t x5cp_pitch = 6528u;   /* copy pitch (3.3K 6528, 3.5K Full 7168) */
static volatile uint32_t x5_cur_t = 0, x5_cur_po = 0, x5cp_src = 0, x5cp_dst = 0, x5cp_x = 0, x5cp_busy = 0, x5cp_n = 0, x5cp_skip = 0, x5cp_fail = 0, x5cp_last = 0, x5cp_max = 0;
static volatile uint32_t x5cp_req_t = 0, x5cp_stale = 0, x5_wm = 0, x5cp_flag = 0, x5cp_to = 0, x5cp_lk_last = 0, x5cp_lk_max = 0, x5cp_min = 0xFFFFFFFFu;
static void *x5cp_sem = 0, *x5cp_done = 0;
/* a1 alternating halves: a1t_en 1 = L/R tile in set 1636, a1t_b0 = base offset of the RD source in B (112 = 64 px => RAW 142..3405).
 * Counters: RD L/R, order AW sel 7 -> RD (ord), output A/B x L/R/live (dq). */
static const uint32_t a1t_en = 1, a1t_b0 = 112;
static volatile uint32_t a1t_pi = 0, a1t_c = 0, a1t_n7 = 0, a1t_t7 = 0, a1t_ord_ok = 0, a1t_ord_bad = 0, a1t_dtmin = 0xFFFFFFFFu, a1t_dtmax = 0, a1t_rd[2], a1t_dq[2][3];
/* Copy geometry from the table (3273 = 2560 B x 768 unchanged, 1636 = 3264 B x 608); task lvfix_x5cp returns 2 s after leaving
 * 3273/1636 (frees its task slot) */
static volatile uint32_t x5cp_w = 2560u, x5cp_h = 768u, x5cp_quit = 0, x5cp_alive = 0, x5cp_off_t = 0, x5cp_nq = 0;
static uint32_t x5cp_tf_t = 0;   /* time of the last task_create failure (0 = none) */
volatile uint32_t lvfix_x5cp_tfail = 0;   /* export (lvplay/lvdbg weak): task_create lvfix_x5cp failed since power-on */
/* PZ7: diagnoses a frozen image during playback with the zoom copy to HDMI (audio and decoder keep running).
 * PASSIVE fingerprint of the SOURCE of the zoom copy to HDMI during playback (pml) - 32 words of a source row in the develop buffer (uncached).
 * If the content stands still while the decoder runs => the image freezes before the copy (a1 / develop); if it changes => after the copy.
 * [0] samples [1] changes [2] longest run without change (copies) [3] t start of the longest run (ms) [4] current run [5] last fingerprint
 * [6] t start of the current run. Read by lvplay (weak) into P*SUM. */
volatile uint32_t lvfix_pz7[8] = { 0 };
/* Copy timing in 1636: late (at the start of job k); an early copy measured no difference in motion blur.
 * Counters: a1t_gr = GetRead sel 0xD (LCD reads the output), a1t_race = of those, the buffer the copy is currently running into. */
static volatile uint32_t a1t_mode = 0, a1t_gr = 0, a1t_race = 0, a1t_grdmin = 0xFFFFFFFFu, a1t_grdmax = 0, a1t_taw = 0, a1t_kne = 0, a1t_nclr = 0;
/* By design no image switching at the start: in 3.3K 16:9 (1635/1636) the LCD reads a BLACK frame in the live x5 phase (before a1 delivers
 * frames) - GetRead sel 0xD redirected to A1T_BLK (UYVY black 0x3DC000 B = 6528 x 608 for 1636 and 3264 x 608 for 1635; DEVA + 0x4A4000
 * = after the 1636 output (+0x3CE000) and after the relocated x1 (+0x4A26C0), before pyramid A 0x4CE00000). Safety: at most 8 s from the
 * start of the x5 live phase / closing the ML menu (a1 does not start => live image). Switch a1t_blank. */
#define A1T_BLK (DEVA_BASE_X5 + 0x4A4000u)
#define A1T_BLK_SZ 0x3DC000u
static const uint32_t a1t_blank = 1;
static volatile uint32_t a1t_blk_kind = 0;   /* 0 = A1T_BLK (4 MB), 1 = 2K (DEVA + 0x2000, 4.75 MB) */
static volatile uint32_t a1t_blk_ok = 0, a1t_blk_until = 0, a1t_full_ok = 0, a1t_nblk = 0, a1t_nfill = 0, a1t_ninv = 0;
/* Recon (O4 1639/1643/1799/1803 have no black start: A1T_BLK collides with the O4 output): in the O4 live phase (a1 not running)
 * passively at GetRead sel 0xD - original address + size of the LCD buffer, pool, and the furthest develop pointer (ch 0x0A) from the
 * DEV start in the live phase / in a1 => free space for the black frame. */
static volatile uint32_t lgr_n = 0, lgr_a = 0, lgr_sz = 0, lgr_szmax = 0, lgr_pool = 0, lgr_dmax[2];
/* Recon (address/size from GetRead = 0: the hook runs before they are filled): in the O4 live phase (10th GetRead) scan EDMAC channels
 * 0x00-0x2F that have an address in DEVA/DEVB (other than the develop write 0x0A) => the channel the LCD reads through, and its registers
 * +0/+8/+C/+10/+14/+18 (read size => space for the black frame). MMIO reads only. */
static volatile uint32_t ecs_n = 0, ecs_done = 0; static uint32_t ecs_r[4][7];
static void ecs_scan(void)
{
    ecs_n = 0;
    for (uint32_t ch = 0; ch < 0x30u && ecs_n < 4u; ch++) {
        if (ch == 0x0Au) continue;
        const uint32_t base = (ch < 0x10u) ? 0xC0F04000u + ch * 0x100u : (ch < 0x20u) ? 0xC0F26000u + (ch - 0x10u) * 0x100u : 0xC0F30000u + (ch - 0x20u) * 0x100u;
        const uint32_t a = MEM(base + 8u) & 0x1FFFFFFFu, da = DEVA_BASE_X5 & 0x1FFFFFFFu, dbb = DEVB_BASE_X5 & 0x1FFFFFFFu;
        if ((a >= da && a < da + 0x1000000u) || (a >= dbb && a < dbb + 0x1000000u)) {
            uint32_t *e = ecs_r[ecs_n++]; e[0] = ch; e[1] = MEM(base); e[2] = MEM(base + 8u); e[3] = MEM(base + 0xCu); e[4] = MEM(base + 0x10u); e[5] = MEM(base + 0x14u); e[6] = MEM(base + 0x18u);
        }
    }
    ecs_done++;
}
/* O4 "stacking": set 1639 = L and R half stacked (1632 x 1264, border O4_M rows), 1 develop pass per frame, the R block
 * (DEV rows O4_H + 2*O4_M ..) is copied to the upper right of the same buffer (x5cp) => LCD 3264 x 608 like 1636.
 * o4_rd (1 = R1: one descriptor xn 1 with an off2b jump back, 2 = R2: two flat RD starts - the 2nd from the CBR of block A + HP 50 us). */
/* O4 parametric - 1639 = 3.3K (measured), 1799 = 3.5K CENTER_Z (2 x 1792, h 1216, RAW 3744 x 1790 pitch 6552, measured).
 * h = DEV rows per block = LCD V (te2), m = border per block, nb = RD rows per block = (h + 73 + 1) / 2 (rows = y2 + 35, y2 = 30 + h + 8),
 * xb = RAW pitch, db = sB - sA = (rB - rA)*xb + R half in RAW (wd*14/8); rB - rA = 3*(nb - h - 2m) = 63 in both;
 * cpw = copy / half of the output (wd*2 B), wpb = output pitch (wp*2 B). */
typedef struct { uint16_t set, h, m, nb; uint32_t xb, db, cpw, wpb, st; } o4p_t;   /* st = RD step (vertical) */
static const o4p_t o4p_tab[12] = {
    { 1639u, 608u, 24u, 677u, 5992u, 63u * 5992u + 2856u, 3264u, 6528u, 3u },   /* rA -69 / rB -6, R1 off2b 0xFF4C4A78 (measured) */
    { 1799u, 576u, 24u, 645u, 6552u, 63u * 6552u + 3136u, 3584u, 7168u, 3u },   /* rA -75 / rB -12, R1 off2b 0xFF4517F0 (geometry) */
    { 1643u, 368u, 24u, 437u, 5992u, 105u * 5992u + 2856u, 3264u, 6528u, 5u },   /* K5: rA -159 / rB -54 (rB - rA = 5*(nb - h - 2m) = 105), lean off2b 0xFF424728 (emulated) */
    { 1803u, 320u, 24u, 389u, 6552u, 105u * 6552u + 3136u, 3584u, 7168u, 5u },   /* 3.5K Full REC: rA -165 / rB -60, lean (3360 B) off1 29400, off2b 0xFF488A98 (emulated) */
    { 1649u, 208u, 24u, 277u, 5992u, 189u * 5992u + 2856u, 3264u, 6528u, 9u },   /* K9: rA -339 / rB -150 (rB - rA = 9*(nb - h - 2m) = 189), RD 554 rows 1.63 MB, lean off1 50848 off2b 0xFF2E29C8 (emulated) */
    { 1905u, 320u, 24u, 389u, 7000u, 105u * 7000u + 3416u, 3904u, 7808u, 5u },   /* X0 UHD Full: rA -159 / rB -54 (= K5), lean (3640 B) off1 31360, off2b 0xFF3BFF58 (emulated) */
    { 1545u, 384u, 24u, 453u, 5656u, 105u * 5656u + 2744u, 3136u, 6272u, 5u },   /* X0 3K Full: rA -159 / rB -54, lean (2968 B) off1 25312, off2b 0xFF460318 */
    { 1909u, 176u, 24u, 245u, 7000u, 189u * 7000u + 3416u, 3904u, 7808u, 9u },   /* X0 UHD Full half: rA -335 / rB -146 (= K9), lean off1 59360, off2b 0xFF29A038, RD 490 x 3640 B */
    { 1549u, 224u, 24u, 293u, 5656u, 189u * 5656u + 2744u, 3136u, 6272u, 9u },   /* X0 3K Full half: rA -335 / rB -146, lean off1 47936, off2b 0xFF2D8078, RD 586 x 2968 B */
    { 2025u, 304u, 24u, 373u, 7448u, 105u * 7448u + 3472u, 3968u, 7936u, 5u },   /* X0 4K Full: rA -215 / rB -110 (OB 58; base -157), lean (3864 B) off1 33376, off2b 0xFF388AF0, RD 746 x 3864 B */
    { 2029u, 176u, 24u, 245u, 7448u, 189u * 7448u + 3472u, 3968u, 7936u, 9u },   /* X0 4K Full half: rA -387 / rB -198 (OB 58; base -329), lean off1 63168, off2b 0xFF1BE750, RD 490 x 3864 B */
    { 2031u, 224u, 24u, 293u, 7448u, 147u * 7448u + 3472u, 3968u, 7936u, 7u },   /* X0 4K Full 3/4: rA -301 / rB -154 (OB 58; base -243), step 7, lean off1 48272 off2b 0xFF2867A0, RD 586 x 3864 B = 2.16 MiB (3.6-3.9 ms) */
};
static inline const o4p_t *o4p_of(uint32_t w) { for (uint32_t i = 1; i < sizeof(o4p_tab) / sizeof(o4p_tab[0]); i++) if (o4p_tab[i].set == w) return &o4p_tab[i]; return &o4p_tab[0]; }   /* table lookup; unknown set => entry 0 (1639 parameters) */
static const o4p_t *volatile o4q = &o4p_tab[0];   /* O4 set of the running a1 session (set by a1a_begin; te2 rows are prepared from o4p_of(choice) before the set runs) */
/* X0 Full preview (wider / taller CENTER_Z, crop_rec czw) via the 3.5K Full REC path 1803: O4 two blocks side by side, RD step 5, lean;
 * 1905 = UHD 2.50 (RAW 4000 x 1596, pitch 7000, measured), 1545 = 3K 1.60 (3232 x 1980, pitch 5656, measured).
 * Preview during REC needs the OB shift in CENTER_Z (crop_rec CROP_X0_TOP): without it the data gap after HEAD3 (UHD 5.29 / 3K 4.70 ms,
 * estimated) is below the 5.37 ms needed. On HDMI 1080 these sets use X5HC (X0 rows at the end of x5h_tab, lvfix_m0.inc). */
#define X5_X0(w) ((w) == 1905u || (w) == 1545u || (w) == 1909u || (w) == 1549u || (w) == 2025u || (w) == 2029u || (w) == 2031u)   /* X0 sets: Full (step 5), Full half (step 9), 4K Full / Full half, 4K Full 3/4 */
/* X0 Preview Half = pattern of 1637 (centre of the recording 1:1, one develop pass 2032, RD step 3, Half-lean, FACE1, preview also during REC
 * with the OB shift): 1907 UHD 2.50 (h 400 = 1637 => SSLT/develop/LCD/FACE same as the measured 1637), 1547 3K 1.60 (h 448).
 * 1984 px crop at the centre of the recording, aspect = recording (x5rc). Half-lean: IN-A W 2176 / window 18..537 / row 3808 B as 1637,
 * RD start +C (UHD 960 px, 3K 576 px => hl_c). */
#define X5_X0H(w) ((w) == 1907u || (w) == 1547u || (w) == 2027u)   /* X0 Half sets: UHD, 3K, 4K */
#define X5_HALF(w) ((w) == 1637u || X5_X0H(w))   /* Half sets (one block without the R copy, Half-lean, common fallback hl_off) */
/* X0 4K 2.71 (czw 2, RAW 4256 x 1512 with an OB shift of 58 rows, pitch 7448 B): Full 2025 / Full half 2029 = O4 like X0 Full,
 * block 1984 (96.88 % coverage); Half 2027 = 1637 with Half-lean from RAW column 1088 (HL_C4K). OB shift 58 (crop_rec CROP_X0_TOP4K;
 * UHD/3K 50, CROP_X0_TOP) => data gap after HEAD3 3.92 -> 5.31 ms (estimated); r0 has its own base (x0_r0). Full during REC exceeds
 * the budget (RD + T_c typ. 39.1 > 38.7 ms, estimated) => FS6 skips a1 in the latch and the recording stays clean. */
/* 2025 during REC is over budget (measured RD 4.85-5.5 + T_c 34 ms => compression runs past STOP, FS5 tail => Canon START late => DeadLine
 * => incomplete frames). 2031 "Full 3/4" = 2025 unchanged horizontally, vertically RD step 7 and block H 224 (= 1549, measured) => RD 586 rows
 * (2.16 MiB, 3.6-3.9 ms) => median budget margin -0.8 (14 bit) / -1.1 (12 bit) ms (estimated from 2029 measurements); develop 212 rows
 * (71 % of Full). Preview Full in 4K = 2031; 2025 is not reachable from the menu. */
#define X5_4K(w) ((w) == 2025u || (w) == 2029u || (w) == 2027u || (w) == 2031u)
static inline int x0_r0(uint32_t w)   /* a1 r0 base of the X0 sets (DEV row 0 <-> RAW row without the OB shift; a1a_begin subtracts crop_x0_top_ap) */
{
    return (w == 2025u) ? -157 : (w == 2029u) ? -329 : (w == 2027u) ? 105   /* 4K (OB 58 => DEV 0 <-> buffer 10 / 18 / 182: neighbour d2 in the image) */
         : (w == 2031u) ? -243                                          /* 4K Full 3/4, step 7 (DEV 0 <-> buffer 14, d2 = OB row 0) */
         : (w == 1907u) ? 117 : (w == 1547u) ? 237                       /* X0 Half, step 3 (DEV 0 <-> sensor 252 / 372) */
         : (o4p_of(w)->st == 9u) ? -335 : -159;                         /* X0 Full half step 9 (= K9) / X0 Full step 5 (DEV 0 <-> RAW 66 = K5) */
}
static inline uint32_t x5_o4(uint32_t w) { return (w == 1639u || w == 1799u || w == 1643u || w == 1803u || w == 1649u || X5_X0(w)) ? 1u : 0u; }   /* O4 sets: Full 1639, 3.5K 1799, 3.5K Full REC 1803, K5 1643, K9 1649, X0 Full */
#define O4L_SET(w) ((w) == 1639u || (w) == 1643u || (w) == 1803u || (w) == 1649u || X5_X0(w) || (X5_HALF(w) && !hl_off))   /* O4-lean sets: 1639/K5/K9 W 1760 (row 3080 B), 1803 W 1920 (3360 B), X0 Full (lean as 1803), Half 1637 + X0 Half (W 2176) until fallback hl_off */
#define X5_35(w) ((w) == 1795u || (w) == 1799u || (w) == 1803u || X5_X0(w) || X5_X0H(w))   /* CENTER_Z sets: 3.5K 1795/1799/1803, X0 Full and X0 Half (CENTER_Z readout, A1H_N35) */
#define K5_LCD(w) ((w) == 1643u || (w) == 1649u)   /* sets with the LCD V variant k5_lcdv (RD step from o4p) */
/* Half 1637 (1 block, no R copy) is a REC set with preview: same R5 path as Full (budget/ES2, keep, RD source r5_done, OB50,
 * shortened readout). Always on (KONFIG logs HALF1 1). */
/* Half in 3.3K 16:9 with full-row RD does not work during REC (measured: RD of whole rows + compression: T_c mean 42-84 ms, TTL at STOP
 * 75-78 % (Full K9 0 %), Compression error -2/-3, ASSERT slots[].size) => without Half-lean (after fallback hl_off) REC there runs without
 * preview (longest clips); 2.39/2.35/3K/2.8K/2.5K with preview (measured clean).
 * OB50 (crop_rec 6800 + a1 r0 -ap) must stay on for Half in 3.3K 16:9 also outside REC: without it a1 V1 covers 1/263, V end 1733 => mosaic/noise. */
/* Half-lean = O4-lean for set 1637, so Half keeps a preview also during REC in 3.3K 16:9: IN-A W 2176 (HL_W), window x 18..537 (crop_rec),
 * RD of the crop columns only (start +HL_C, row HL_RL) => RD 2.83 -> ~1.80 MB/frame (during REC ~2.9 ms, like K9 2.83 ms; full Half RD 4.58 ms
 * => compression ends at 40.4-40.8 ms, TTL at STOP 75 %, measured). Same geometry outside and during REC (develop gets the same RAW columns 766..2797).
 * Measured with lean: RD 100 %, RD 2.8-3.0 ms, TTL at STOP 0. Fallback state hl_off (0 -> 1 at most once per power-on): after 12 unfinished
 * lean RDs in a 1637 session (o4l_stl) hl_off = 1 => next Half sessions without lean, and 3.3K 16:9 Half during REC is covered without preview
 * (instead of full RD, which cascades into compression failures). */
static volatile uint32_t hl_barm = 0, hl_off = 0;
#define HL_W  0x0563021Fu   /* IN-A W 2176 (multiple of 32 px => row 3808 B = 68 x 56 B) */
#define HL_RL 3808u
#define HL_C  1176u         /* RD start +RAW column 672 (x 14 bit / 8 B): IN-A window shifted 672 px left => the same RAW columns */
#define HL_X1 18u
#define HL_C4K 1904u        /* 4K Half 2027: RD start +RAW column 1088 (IN-A window 18..537 as 1637) => DEV <-> RAW 1182.. (recording centre -2 px) */
static inline uint32_t hl_c(uint32_t w) { return (w == 1907u) ? 1680u : (w == 1547u) ? 1008u : (w == 2027u) ? HL_C4K : HL_C; }   /* Half-lean RD start per set: X0 UHD +960 px, 3K +576 px (window 18 => RAW 1032 / 648 = recording centre; start = 0 mod 8) */
#define R5_SET(w) ((w) == 1643u || (w) == 1803u || (w) == 1649u || X5_X0(w) || (X5_X0H(w) && !hl_off) || ((w) == 1637u && (!hl_off || !(&crop_x5_h169 && crop_x5_h169))))   /* REC with preview: K5 1643, 3.5K Full REC 1803, K9 1649, X0 Full; X0 Half and 3.3K 16:9 Half only until fallback hl_off (then r0_rec_no) */   /* Full 1639 is not in the set: during REC it is the heavy O4 without shortened readout (measured) */
/* K5 LCD vertical (368 -> 404/405) variants: 0 = V code 9 (x2) + fraction, 1 = fraction only (magnification x2*vn/vdn),
 * 2 = no V scaling 720x368, 3 = no code 9, V 1:1 (bypass 11308/11310/11314 = 0, as Half) for ALL 1643 rows. Code 9 froze the display (measured).
 * Downscaling is impossible everywhere: DEV crop rows = recording/5, LCD target = recording*720/width (3.3K 0.2206*recording) => always
 * magnification x1.10+ => variant 2 = 720 x crop (aspect 3.3K -9 %, 3K -14 %, 2.8K -20 %, 2.5K -29 %; emulated 13 rows, 118B0 = 720 x crop).
 * 3 = 2 + x5t_out (bars/histogram) = real height. */
static const uint32_t k5_lcdv = 4;   /* 4 = V fraction magnification (no code 9); 3 = V 1:1 (vertically squashed) */
static volatile uint32_t k5_vup_n = 0, k5_vup_nd = 0;
/* Aspect: V 1:1 with RD step 5 squashes the preview vertically by 5*720/cw (2.5K -29 % ... 3.3K -10 %, measured).
 * Code 9 (V x2) froze the LCD (measured). H stays a downscale to exactly 720 and only the V fraction magnifies:
 * n/d = step*720/cw (11304 0x11 = magnification mode, the V stage sees 720 px; emulated with 0 asserts in 12 rows, calibrated on camera 5/5).
 * Canon itself uses V magnification 5/4 in the LCD fraction in x10 (measured); more than 1.25 (2.5K 1.41) is not verified. */
static int k5_vfrac(uint32_t cw, uint32_t st, uint32_t *n, uint32_t *d)   /* st = RD step of the set (K5 5, K9 9) */
{
    uint32_t a = st * 720u, b = cw, x = a, y = b;
    if (!cw) return 0;
    while (y) { const uint32_t t = x % y; x = y; y = t; }
    a /= x; b /= x;
    if (a < 2u || b < 2u || a > 255u || b > 255u || a <= b) return 0;   /* magnification only, terms 2..255 */
    *n = a; *d = b; return 1;
}
#define O4_H  ((uint32_t)o4q->h)
#define O4_M  ((uint32_t)o4q->m)
#define O4_NB ((uint32_t)o4q->nb)
#define O4_DB (o4q->db)
static const uint32_t o4_rd = 1, o4_pyr = 1;   /* R1 permanently (R1 = R2, measured), o4_pyr = pyramid into the FIRE slot */
/* O4-lean: input IN-A W (O4L_W, C0F38024 via crop_rec crop_x5_8024, written in STOP x5 like window P1S) + RD of only the needed part
 * of each row (full row 5992 B, IN-A takes 1632 px of it). Lean RD ONLY when the readback of 38024 lo equals the requested W (W and RD always
 * from the same frame). Window 383D4/DC, SSLT, pyramid, develop, te2 and copy unchanged. Lean is permanent (measured RD 18.4 -> 11.0 ms, same image). */
#define O4L_W  0x056301B7u   /* W 1760 (multiple of 16 px => row 3080 B = 110 x 28 B, = 0 mod 8); with W 1736 / 3038 B the RD never finished, the pointer stopped exactly at the end of data */
#define O4L_RL 3080u
#define O4L_W35  0x056301DFu   /* 3.5K Full REC (1803) W 1920 = end of IN-A window 13..472 x4 px (1888) + 32 px reserve (3.3K 1760 vs 1732); multiple of 32 px => row 3360 B = 120 x 28 B */
#define O4L_RL35 3360u
#define O4L_WUHD  0x05630207u   /* UHD Full (1905) W 2080 = end of IN-A window 13..512 x4 px (2048) + 32 px; row 3640 B = 130 x 28 B */
#define O4L_RLUHD 3640u
#define O4L_W3K   0x056301A7u   /* 3K 1.60 Full (1545) W 1696 = end of window 13..416 (1664) + 32 px; row 2968 B = 106 x 28 B */
#define O4L_RL3K  2968u
#define O4L_W4K   0x05630227u   /* 4K Full / Full half / Full 3/4 (2025 / 2029 / 2031) W 2208 = end of IN-A window 32..539 x4 px (2156) + 52 px; row 3864 B = 138 x 28 B */
#define O4L_RL4K  3864u
static inline uint32_t o4l_w(uint32_t w) { return (w == 1803u) ? O4L_W35 : (w == 1905u || w == 1909u) ? O4L_WUHD : (w == 1545u || w == 1549u) ? O4L_W3K : (w == 2025u || w == 2029u || w == 2031u) ? O4L_W4K : X5_HALF(w) ? HL_W : O4L_W; }   /* lean IN-A W per set */
static inline uint32_t o4l_rl(uint32_t w) { return (w == 1803u) ? O4L_RL35 : (w == 1905u || w == 1909u) ? O4L_RLUHD : (w == 1545u || w == 1549u) ? O4L_RL3K : (w == 2025u || w == 2029u || w == 2031u) ? O4L_RL4K : X5_HALF(w) ? HL_RL : O4L_RL; }
static volatile uint32_t o4l_req = 0, o4l_sw = 0, o4l_nl = 0, o4l_mis = 0, o4l_bad = 0, o4l_rdn = 0, o4l_rdsum = 0, o4l_rdmin = 0xFFFFFFFFu, o4l_rdmax = 0, o4l_rbf = 0xFFFFFFFFu, o4l_rbq = 0, o4l_rb[4];
/* A lean RD that does not finish before STOP is NOT counted in o4_unf (that switches the rest of the power-on to R2 via STOP 0x800 + o4_r1bad):
 * own counter, after 12 unfinished in a session back to full readout (o4l_stl). o4l_end = end of lean RD data (C0F30A08 pointer at rollback => o4l_unfend). */
static volatile uint32_t o4l_ph = 0, o4l_cur = 0, o4l_unf = 0, o4l_unfend = 0, o4l_stl = 0, o4l_end = 0;
/* R5: O4 (Full 1639, lean) also during REC. REC is allowed also in Full; in PREPARING a1 is NOT stopped, only the RAW side goes into
 * "REC mode" (r5_rm: neither branch 0x12 nor P/H/RAW2 are written => native RAW 0x10 for mlv_lite raw detect and the recording), RD source = target
 * of the last slurp (mlv_lite alternates buffers), protocol "RD first" (reservation in STOP x5, compression waits for the end of RD, deadline
 * relative to STOP (R5_DLB) => the recording has priority), a1 window also during REC (crop_rec crop_x5_a1rec), copy of the R block on own
 * channels 0x1D -> 0x21 (connection 6; 0x19/0x11 are held by compression during REC). Brightness during REC ~0.65x (without 0x12/P/H). */
static volatile uint32_t r5_keep = 0, r5_rm = 0, r5_slr = 0, r5_done = 0, r5_srcn = 0, r5_srcno = 0, r5_ch4 = 0, r5_v1 = 0, r5_dl = 0, r5_tc = 0;
static volatile uint32_t r5_rdgive = 0, r5_dlgive = 0, r5_rmstops = 0, r5_res = 0, r5_twait = 0, r5_eng = 0;
static volatile uint32_t r5cp_n = 0, r5cp_busy = 0, r5cp_lkfail = 0;
/* During REC attach RD to read conn 1 only in e11 and only when TTL (mlv_lite mlvl_ttl[0]) is not running; otherwise wait (<= STOP + 22 ms),
 * then the frame goes without RD; skip RD when slurp N+1 has already gone into the buffer we would read. Without this: TTL timeout -2 / mosaic
 * (measured). The REC timeline logs the first 40 STOPs + the last 8. */
/* Starting RD only after the slurp during REC does not help (measured: slurp still 3.5-4.6 ms, ch4 does not finish writing). */
/* During REC with R5: when ML wants to prearm ch4 (slurp) while ch4 is still writing the previous frame, wait (max 2 ms) so the running channel
 * is not re-armed (a frame after an incomplete one = 9-61 rows of garbage => incompressible => TTL timeout, measured). Also measures the ch4 delay
 * (how far the bus is behind). */
static volatile uint32_t r5_c4w = 0, r5_c4wsum = 0, r5_c4wmax = 0, r5_c4wto = 0;
/* RD #29 16 ms => compression released by the deadline during RD => ch4 #30 only 1666/1776 rows even after the 2 ms wait => ML re-armed a LIVE ch4
 * (ConnectWriteEDmac(4,0)+Start without a check) => the sensor path hung: ch4 runs with 0 rows at every STOP until the end, clip and preview frozen
 * even after REC (measured). After the wait timeout abort ch4 (<= 200 us), same as outside REC. */
static volatile uint32_t r5_c4abn = 0, r5_c4abf = 0;
static volatile uint32_t r5_xoffn = 0;
/* When TTL is still running at STOP during REC (measured: 7/7 hanging compressions were still running at the next STOP, 0 of the others), nothing
 * goes to C0F37/C0F08 in the next frame: rollback without 08060/37270/08070, latch without e2_hookA (a1 frame skipped, SSLT live), no lean W,
 * no reservation. */
static volatile uint32_t r5_skipn = 0, r5_lskip = 0, r5_rbskip = 0, r5_ttlstop = 0;
/* REC with preview: RD -> compression (TTL) budget per frame:
 * - Compression never runs concurrently with our RD (shared read conn 1; overlap = corrupted recording, measured): the deadline (r4b_tick) is
 *   postponed by 1 ms (max R5_DLMAX) until the end of RD or the next STOP. A stuck RD (channel pointer unchanged for 2 ms) is aborted and
 *   compression starts at once (measured: it always stalls at output row 41); the deadline during REC is at most STOP + R5_DLSTK, so the
 *   compression still finishes before the next STOP after an abort.
 * - Clip policy for REC with preview (r5_fsc = keep from PREPARING), in all 1x1 modes including ES2:
 *   (1) compress_task above Evf from waiting for RD until TTL_Start (lvfix_ttl_prio -> mlv_lite cprio_*); otherwise it waits ~1 ms for Evf (measured);
 *   (2) FS5: the compression tail above Evf too (TTL_Stop/Finish, lvfix_ttl_keep) => SW end ~0.75 ms after HW, before the next STOP
 *       (measured: frames without preview 30 -> 1.5 %);
 *   (3) FS6: if compression of the previous frame is still running at STOP, the latch decides about a1 (e2_hookA, ~STOP + 2.4 ms; r5_ltdp):
 *       TTL finished => a1 normally (RD after the tail), not finished => no a1 and the compression reservation is released at once
 *       (measured: no frames without preview, a1 in latch 11/11).
 *   Do not release a1 at the HW end of compression + input stop (C0F371F0/C0F375A0): it hung in K5 (Compression error + ASSERT) and was risky
 *   elsewhere (Half 3/111, K9 incomplete after release x4.8). */
#define R5_DLMAX 45u      /* ms: postpone the compression deadline while RD runs (in practice until STOP, which resets the postponement) */
#define R5_CPRIO 0x0E     /* compress_task priority from waiting for RD until TTL_Start (Evf 0x0F, mlvl_cprio 0x10) */
#define R5_DLSTK 10000u   /* us: compression deadline during REC at most STOP + 10 ms (normal RD ends by ~7.7 ms, max 10.1 ms, measured) */
static volatile uint32_t r5_cpbn = 0, r5_hws = 0, r5_hwr = 0, r5_hwsmax = 0, r5_hwl = 0, r5_hwlr = 0, r5_hwp = 0;   /* probe: priority queries; HW end of compression at STOP / latch */
/* stuck-RD probe: [0] RD start after STOP us, [1] latch, [2] START (10 us), [3] ctx+0x3C at RD start, [4] RD channel progress at the deadline (B),
 * [5] progress in STOP / at abort, [6] RD channel running, [7] aborted, [8]/[9] ch 0x13/0x14 running, [10] RD source, [11] frame in clip,
 * [12] ch4 running, [13] ch4 write vs slurp target, [14] slurp target */
#define R5H_N 4
#define R5S_N 4
static volatile uint32_t r5s_a[R5S_N], r5s_c[R5S_N], r5s_x = 0;   /* probe: RD sources during REC (up to 4 distinct addresses + counts, x = others) */
static volatile int32_t r5h[R5H_N][15]; static volatile uint32_t r5h_n = 0, r5h_k = 0, r5h_p = 0, r5_vdrd = 0, r5h_ptr = 0, r5h_same = 0;
static void r5h_note(void);
static void r5h_stop(void);
static volatile uint32_t r5_rdstkn = 0;
static uint32_t r5h_stuck(void);
static volatile uint32_t r5_ttlq[4], r5_dlremax = 0, r5_dlstop = 0, r5_dlrd = 0, r5_gn = 0, r5_gs = 0, r5_gmax = 0, r5_g1 = 0;
/* The deadline is counted from the next STOP (41 700 us), not from the next RD: compression released by the deadline then ends before STOP
 * (measured: otherwise TTL was still running at the next STOP and the next frame went without a1). R5_DLB in us. */
#define R5_DLB 41700u
/* 25p (crop_rec Frame rate 25 in Crop mood 1x3 / 1x1): crop_p25 = code applied at LV start (0 = 23.976, 1 = 1x3 25.000 (disabled,
 * crop_rec p25_cap), 3 = 1x1 33K A 480 / B 2000 + readout 1712 rows), _req = choice, crop_p25_sub = writes of timer B 25p in the crop_rec hook.
 * 1x1 25p: frame 40 000 us instead of 41 713 (472 x 2121 / 24) => R5 deadlines from STOP (R5_DLB, R5_TTLMAX) are P25_X5_DT earlier;
 * 1x3 has no such deadlines. */
extern int crop_p25 __attribute__((weak)), crop_p25_req __attribute__((weak));
#define P25_X5_DT 1713u
static inline uint32_t p25_dt(void) { return (&crop_p25 && crop_p25 == 3) ? P25_X5_DT : 0u; }
static volatile uint32_t r5_dlbe = R5_DLB;   /* R5_DLB - p25_dt() for this clip (PREPARING); the STOP x5 hook reads only this variable (hook code size unchanged) */
#define R5_DLMIN 8500u   /* deadline never before the end of RD (~7.8 ms); 16:9 formula 5 874 */
static inline uint32_t r5_ttl_on(void) { return (&mlvl_ttl[0] != 0 && mlvl_ttl[0]) ? 1u : 0u; }   /* compression (SW) is running => gate for a1 / RD */
/* TTL watchdog (measured: compression #5 hung although the RAW frame was complete and our RD ended before its start): when TTL runs > 36 ms
 * during REC, 2 state snapshots (A at STOP, B 3 ms later): TTL read 0x19 / write 0x11 (state, read/written B, length), our RD 0x2A, ch4,
 * copy 0x1D/0x21, SSLT ch13/14, DSUNPACK 08060, 37270. Input stalled (0x19 pointer not moving, 0x11 below limit) => TTL gets no data;
 * output at the end of the buffer => overflow (incompressible). MMIO reads only. */
#define R5W_N 3u
static volatile uint32_t r5w_n = 0, r5w_id = 0xFFFFFFFFu, r5w_k = 0, r5w[R5W_N][16];
static volatile uint32_t r5_cpend = 0, r5_tfl = 0, r5_tw = 0, r5_twmax = 0, r5_rdskip = 0, r5_bufskip = 0, r5_tear = 0, r5_slrn0 = 0, r5_slrnrd = 0, r5_trn = 0, r5_tprev = 0;
#define R5_TRN 48u
static volatile uint32_t r5_tear_st = 0, r5_ttlp = 0;   /* torn frame without TTL running since the previous RD (= end of clip, compression no longer running): passive */
typedef struct { uint16_t sl, c4, rg, re, ts, te, c4r, hw, c4e, kc, st, la; uint8_t fl, x, n7, a7, ds, sd, x3; } r5t_t;   /* st/la = Canon START (C0F42000=1) / latch (C0F380F0=0) after STOP (10 us); ds = STOP hook - ISR ch4 (10 us); sd = duration of our STOP hook (10 us); x3 = ctx of evfReadOutDone: 1 +3C at the LCD copy (after VD), 2 +38 at the copy, 8 +38 in the STOP hook, 0x10 cleared by aw7_dl, 0x20 +3C already at the START hook, 0x40 +3C at RD start, 0x80 ctx not verified */   /* kc = end of the R copy to LCD after STOP (10 us), n7 = number of AW7 (pyramid set) since the last RD, a7 = AW7->RD (0.1 ms); c4e = ch4 lines of the new frame at RD END; times after STOP in 10 us (0xFFFF = none), c4 = ch4 lines at STOP; c4r = ch4 lines of the new frame at RD start, hw = RD start - last ch4 completion ISR (HW end of frame; 10 us); fl: 1 TTL running at the next STOP,
                                                                              * 2 RD skipped (TTL), 4 RD skipped (buffer), 8 torn (slurp into the buffer being read during RD), 16 RD waited for TTL, 32 RD waited for the slurp, 64 ch4 running at STOP, 128 rewind */
static r5t_t r5_tr[R5_TRN];
static inline r5t_t *r5_tre(uint32_t i) { return &r5_tr[i < 40u ? i : 40u + ((i - 40u) & 7u)]; }
static inline r5t_t *r5_trc(void) { return (r5_keep && r5_trn) ? r5_tre(r5_trn - 1u) : 0; }
/* Whole-clip REC counters with preview (R5T samples only 40 + 8 frames) - only RAM and times the existing hooks already have (no extra MMIO reads, nothing in the
 * crop_rec engio hook). Clip = PREPARING (reset in r0_rec_cbr) .. STOPPED (log line "KC1" in the kit).
 * kc_c: [0] DeadLine (+3C after VD at the LCD copy, x3 & 1), [1] incomplete (ES2b / CB1 abort) with DL in the previous interval, [2] incomplete without DL, [3] incomplete
 *       without copy / ctx (DL unknown), [4] compression measured, [5] c > 0 (SW end via STOP), [6] compression not measured (2 completions in 1 interval), [7] RD n,
 *       [8] RD sum us, [9] RD max us
 * c = SW end of compression - nearest STOP (us): kc_ch[14] bins < -2.0 | -2.0 ... +1.0 in 0.25 ms steps | >= +1.0; H = ISR ch4 -> START: kc_hh[8] < 3.5 | 3.5 ... 5.0
 * in 0.25 steps | >= 5.0 ms. */
static volatile uint32_t kc_c[10], kc_ch[14], kc_hh[8], kc_tid = 0, kc_sp = 0;
static volatile int32_t kc_cmax = -100000;
static inline void kc_ab(const r5t_t *pe) { if (!pe || (pe->x3 & 0x80u) || pe->kc == 0xFFFFu) kc_c[3]++; else if (pe->x3 & 1u) kc_c[1]++; else kc_c[2]++; }   /* incomplete k+1 vs DL(k) */
static inline void kc_cnote(int32_t c) { kc_c[4]++; if (c > 0) kc_c[5]++; if (c > kc_cmax) kc_cmax = c; kc_ch[(c < -2000) ? 0 : (c >= 1000) ? 13 : 1 + (c + 2000) / 250]++; }
static inline void kc_hnote(uint32_t h) { kc_hh[(h < 3500u) ? 0 : (h >= 5000u) ? 7 : 1 + (h - 3500u) / 250u]++; }
/* Measured: in 3.3K 16:9 Full REC the AW7 (pyramid set) is missing every other frame, predicted by hw(k) >= ~4.0 ms (RD start after ISR ch4)
 * => suspected Blanking DeadLine (ROM): the VD CBR FF16AB00 sets ctx+0x3C while evfReadOutDone FF16C1F4 is still running (ctx+0x38 = 1, C218 -> C56C),
 * and the next evfReadOutDone at C240 skips assigning sets 7-0xB (AW7) => develop reads the old set. NotifyHeadErrorCBR FF16AB64 does the same unconditionally.
 * Passive (only RAM reads of ctx, measured 0x006A2B90 with +0x30 = 4 / +0x40 = 0x14, and times in existing hooks): when the handler ends (START/latch)
 * relative to the ISR, how much of it is our STOP hook, whether +0x3C is set after VD => match with the missing AW7 in the next frame. */
/* ctx changes from run to run (measured 0x6A2B1C..0x6A2EB8; a fixed 0x6A2B90 failed verification 260/260). The VD CBR FF16AB00 registers ff16c588/ff16b3e0
 * via ff33126c(handle, cbr, priv = ctx) -> ff33f9b4: table 0x5670C, 5 x {cbr, priv} => ctx = priv of the entry with cbr FF16AB00 (RAM read only).
 * Check before writing (aw7_dl): +0x30 == 4 (measured in all x5 modes). */
#define EVF_CBRT 0x0005670Cu
static volatile uint32_t evf_ctx = 0, evf_ctx_m = 0;   /* evf_ctx_m = number of entries with cbr FF16AB00 (expected 1; more = possibly a stale registration => ctx 0, write nothing) */
static uint32_t evf_ctx_find(void)
{
    uint32_t r = 0u, m = 0u;
    for (uint32_t i = 0; i < 5u; i++) { const uint32_t c = MEM(EVF_CBRT + 8u * i), p = MEM(EVF_CBRT + 8u * i + 4u);
        if (c == 0xFF16AB00u) { m++; if (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) r = p; } }
    evf_ctx_m = m;
    return m == 1u ? r : 0u;
}
#define EVF_CTX evf_ctx
static inline uint32_t evf_ctx_ok(void) { return evf_ctx != 0u; }
/* aw7_dl (every ES2 clip; measured: AW7 present in even clips 40/40, cleared 103/140, no freeze). Measured: the next frame lacks AW7 <=> H = ISR ch4 -> Canon START
 * >= ~3.7 ms (VD arrived while the handler was still running => Blanking DeadLine set +0x3C => the next handler at C240 skips assigning sets 7-0xB). In a1 the SSLT
 * reads our RD from RAM after START (not the live sensor) => for our path the skip is spurious. After the R copy (~16 ms after STOP, after VD, before the next
 * handler): +0x3C == 1, +0x38 == 0, H >= AW7_HMIN (DeadLine, not HeadError with a timely handler end) and +0x30 == 4 => +0x3C = 0 (under cli).
 * Counters: cleared / kept (H < AW7_HMIN = suspected HeadError) / ctx not verified. */
#define AW7_HMIN 350u   /* 10 us units (3.5 ms) */
static volatile uint32_t aw7_act = 0, aw7_clr = 0, aw7_keep = 0, aw7_nv = 0;
/* Sampled times (every 4th frame of an ES2 clip, otherwise no clock reads): how much of the ISR->START window is ours */
static volatile uint32_t es2_ref_req = 0;   /* sample the whole-frame slot reference only in the copy task */
static volatile int32_t es2_ref[4];   /* forward declaration (defined further below) */
static void es2_rsample(volatile int32_t *q, uint32_t base, int32_t c4);
/* Measured (R5T, 4 clips): in ES2 REC the RD starts 0.2-0.35 ms after our START hook, but 0.7-0.95 ms when the START hook came >= ~4.03 ms after ISR ch4
 * (12/42 frames of one clip) => RD 4.8-5.2 ms => ch4 loses lines; the handler ends after VD => DeadLine.
 * Our share of the STOP->START window (measured): engio hook ~148 calls x ~2.9 us (with measurement) = ~0.43 ms, e2_hookA 0.05, STOP hook 0.11;
 * e2_hook (before writing START) ~0.11 (measured outside REC).
 * ROM: _EngDrvOut FF290C80 = write + shadow; shamem_read FF290D1C = 1 shadow read (cheap); SSLT_DRV_Start FF344F84: p1/p2 0x2D324+0x24/+0x28 reads ff509c6c
 * BEFORE writing C0F42000=1 (=> e2_hookA at latch must stay synchronous: registers read live by the HW are written only synchronously), then 11 writes
 * ff507ad4 and StartEDmac 0x13/0x14 => RD (e11) only after them.
 * In ES2 REC no diagnostics in the STOP->START window: the RD RAW source fingerprint (o4_hash, 2 x 24 uncached reads) and v1_stop (ch4 at STOP) only outside REC. */
static volatile uint32_t g1_hashn = 0, g1_v1n = 0, o4_hon = 0;
static volatile uint32_t g1_hn = 0, g1_h35 = 0, g1_h37 = 0, g1_h40 = 0, g1_hmax = 0, g1_rdn = 0, g1_rd45 = 0, g1_rd48 = 0, g1_rdmax = 0;   /* H and RD after ISR ch4 over the whole clip */
static volatile uint32_t aw_ag = 0, aw_d1 = 0, aw_d0 = 0, aw_ok = 0, aw_nv = 0;   /* +3C(k) vs AW7(k+1): match / 3C but AW7 / no 3C no AW7 / both ok / ctx not verified */
static inline uint16_t r5_t10(uint32_t t, uint32_t t0) { uint32_t d = t - t0; return (d < 655340u) ? (uint16_t)(d / 10u) : (uint16_t)0xFFFFu; }
#define R5_RCH 0x1Du
#define R5_WCH 0x21u
static struct LockEntry *r5cp_lk = 0;
static volatile uint32_t o4_r1bad = 0, o4_cur = 0, o4_barm = 0, o4_bsrc = 0, o4_sb = 0, o4_bfr = 0, o4_tA = 0, o4_bgap = 0, o4_rawb = 0, o4_rbn = 0;
static volatile uint32_t o4_nfr = 0, o4_nA = 0, o4_nB = 0, o4_nBd = 0, o4_bskip = 0, o4_unf = 0, o4_geo_bad = 0, o4_cpdv = 0, o4_rb[7];
static volatile int32_t o4_c4[2][3];      /* ch4 (ML slurp of frame N+1) at the RD CBR: [0] end of block A, [1] end of RD - RAW line: last, min, max */
static volatile uint32_t o4_c4n[2][2];    /* number of samples (ch4 running), ch4 idle */
static volatile uint32_t o4_pyn[5], o4_pyskip = 0, o4_job[5];   /* redirect of sel 7..B (AW + GR) to a level, outside the pool; job[0..4] of the develop at AW sel 0xD (readback) */
/* RAW2: second RAW buffer = mlv_lite fullsize_buffers[0] (passive export, 11 372 816 B at 3.3K 14 bit; idle outside REC).
 * v1_stop (STOP x5): r2_done = target of the last slurp (finished frame N); slr_hook: slurp N+1 into r2_done ^ 1 (only from the default RAW1, !REC, a1, 1639);
 * e2_hook_in: RD from r2_done. Independent of the order slurp x e2_hook_in (0.3-0.7 ms, not guaranteed). RAW2 is valid only after the 1st complete write
 * (r2_ok bit 1). Switch raw2_on. */
extern volatile uint32_t __attribute__((weak)) mlvl_fs0, mlvl_fs0_sz, mlvl_fs0_gen;
static const uint32_t raw2_on = 1;
static volatile uint32_t r2_act = 0, r2_fs = 0, r2_gen = 0, r2_tgt = 0, r2_done = 0, r2_wr = 0, r2_ok = 1, r2_n[2], r2_skip = 0, r2_inv = 0, r2_rd[2];
static volatile uint32_t o4_c4x[2];   /* ch4 at the RD CBR outside the buffer being read (= RAW2 works) */
/* R copy timing: LATE copy (A, from e2_hook_in of frame k+1) vs EARLY copy (B, HP timer after AW sel 0xD of develop k, right after the write ends);
 * the product uses EARLY (o4_ck 1 in every O4 session).
 * Counters: copy start after AW, margin copy end -> GetRead (LCD) of the same buffer, race (GetRead during the copy into it), no copy (GetRead of a buffer
 * without a fresh copy); RD RAW source fingerprint at start (e2_hook_in) and at RD end (CBR): a change = buffer overwritten during the read (RAW tear),
 * RAW1 / RAW2 separately. */
static volatile uint32_t o4_ck = 0, o4_cpbuf = 0, o4_cpend_buf = 0, o4_cpend_t = 0, o4_race = 0, o4_nocp = 0, o4_mgmin = 0xFFFFFFFFu, o4_mgmax = 0;
static volatile uint32_t o4_csmin = 0xFFFFFFFFu, o4_csmax = 0, o4_epo = 0, o4_etaw = 0, o4_etry = 0, o4_etmax = 0, o4_eto = 0, o4_erun = 0, o4_ekick = 0, o4_midl = 0;
static volatile uint32_t o4_h0 = 0, o4_hsrc = 0, o4_rch[2], o4_rsm[2];
/* Occasional tear: a bad O4 frame = RD did not report its end before STOP (o4_unf). Record (max 12 per power-on) + a line to BOOTFIX directly from rl_task. */
typedef struct { uint32_t t, fr, age, st, rds, rdp, src, c13, c14, to, hpr, sl, cpb, rw, tk, t1, xs, old, dd, hb; } o4ev_t;   /* + e11 ticks / 1st tick / silent / stale, HPTimer dropped in the frame, bits */
static o4ev_t o4_ev[12];
static volatile uint32_t o4_evn = 0, o4_evp = 0, o4_thk = 0, o4_hpr = 0, o4_sl0 = 0, o4_rwn = 0, o4_rwunf = 0, o4_rwage = 0, o4_rwrd = 0, o4_hpbad = 0;
static void o4_rwnote(void)   /* e6_rewind in 1639 (ch13/14 running at SSLT stop) - when and whether RD was running */
{
    o4_rwn++; o4_rwage = (uint32_t)get_us_clock() - o4_thk; o4_rwrd = MEM(0xC0F30A00u) & 1u; if (o4_barm) o4_rwunf++;
}
static volatile uint32_t a1t_zb = 0, a1t_zb_t0 = 0, a1t_nzb = 0, a1t_nzbg = 0;   /* black during the full view -> 5x transition (from the zoom press until crop_zm_done + 200 ms) */   /* a1t_ninv = black frame dropped (LV off) */   /* a1t_nclr = black right halves (live phase 1636) */
/* Breakdown of the O4 R block copy (symptom: the right side occasionally slows down + horizontal tear on the right only; measured stale/race/no copy ~1 %,
 * copy duration max 128 ms): kick -> task wake-up (wake) -> lock (lock) -> EDMAC start -> CBR (edma) -> task notices (post). A race at GetRead is split into
 * RIGHT (EDMAC still running = tear) and LATE WAKE-UP (EDMAC done, task not yet = image OK, a counting artefact); no copy: requested (unfinished) / not requested.
 * Only reads times and counters, changes nothing (passive). */
static volatile uint32_t x5cp_cbr_t = 0, o4_cbr_buf = 0, o4_race_t = 0, o4_race_l = 0, o4_nocp_k = 0, o4_nocp_s = 0, cpx_kaw = 0;
static volatile uint32_t o4_race_tm = 0, cpx_menu = 0;   /* right race while the ML menu is open (measured: most races happen with the menu open) */
/* Symptom: the right part jumps in the middle (in REC; not correlated with race/skip/stale). After every R copy (O4), passively:
 * (1) premature kick: develop still wrote into buffer b AFTER the kick (ch 0x0A running / pointer moved inside b) => R block from the previous content of b
 *     (2 frames old);
 * (2) L/R seam: Y of the last column of block A (B cpw-1) vs the 1st column of R (B cpw+1), lines 8..h-8 step 8; baseline = neighbouring columns inside the halves;
 *     best vertical shift of R -3..+3 lines => jump = seam >= 3x baseline and >= 6/sample. Outside REC / REC separately; ring of the last 12 jumps.
 *     ~0.6k uncached reads per copy. */
/* JAS: in REC the 0x10 branch => preview 0.65x (measured) => SSLT gain C0F42748 (0x400 = 1.0; after Shrek, RAW for MLV untouched)
 * = round(0x400*g_reg) in REC mode O4, restored on exit. Passive Y of block A of the develop (16x16 grid): mean + dark (mean of the 8 lowest),
 * 24 frames before REC vs frames 48-72 in REC.
 * Nothing writes 42748/42744: measured ON 0.935 = OFF 0.935 => 42748 has no effect on the measured Y. Only the passive measurement stays
 * (g_reg, Y of block A, shadow 42748). */
static volatile uint32_t jas_g = 0, jas_rb = 0, jas_klip = 0;
static volatile uint32_t jy_rs = 0, jy_rt = 0, jy_rk = 0, jy_ps = 0, jy_pt = 0;
/* Symptom: slightly darker in REC after pressing (measured OFF clip 1 0.807 / clip 2 1.00): Y x10 per 0.5 s (12 frames) - 6 bins before REC, 16 bins (8 s) in REC. */
static uint32_t jt_pfz[6], jt_racc[16], jt_rn[16];
static uint32_t jb_pfz[6], jb_racc[16];   /* same for the bottom half of block A */
static volatile uint32_t jrm_t = 0, jrec_t = 0;   /* time of the first REC mode (r5_rm) and of the first frame in RECORDING => offset */
/* Measured: in REC 37 R copy kicks came 1 ms after AW, all 37 "premature", and they caused ALL 7 L/R seam jumps.
 * The 1st o4_etick check passes because the ch 0x0A pointer STANDS at the end of buffer b from the develop 2 frames earlier (develop k has not started yet).
 * Now: if the pointer has not moved since AW and the develop was not seen running, keep waiting (develop k must run). Switch pk_on: 0 = original condition. */
static const uint32_t pk_on = 1;
static volatile uint32_t o4_ep0 = 0, o4_estf = 0, o4_estale = 0;
static volatile uint32_t sm_n[2], sm_pre[2], sm_jmp[2], sm_sh[2], sm_k3[2], sm_k8[2], sm_tex[2], sm_jn = 0;
typedef struct { uint32_t t, kaw, seam, base; uint8_t rec, pre, sh, n; } smj_t;
static smj_t sm_j[12];
/* Hair line: the last line the LCD writes into VRAM = (last crop line + zero line)/2 computed per byte WITHOUT sign (measured in VRAM 24/24: Y, U, V = half
 * of the line above) => negative U chroma (0xEE) -> 0x77 = a coloured hair line at the bottom edge of the letterbox.
 * Fixed only via an input (develop buffer; outputs of the EEKO derivation are not forced): after the R copy blacken the last LCD crop line
 * (y0 + ch - 1, columns x0..x0+cw) => blending 0 with 0 = black. Loses 1 image line (~0.3 %). Switch vl_on: 0 = unchanged. */
static const uint32_t vl_on = 1;
static volatile uint32_t vl_n = 0, vl_r = 0, vl_skip = 0;
static void vl_black(uint32_t b, uint32_t pitch, uint32_t h, uint32_t zbot)   /* zbot > 0 = bottom of the crop after scaling in the copy (X5HZ), otherwise y0 + ch */
{
    if (!vl_on || !b || x5t_w != x5_wm) return;
    const x5rc_t *q = x5rc_find(x5t_w, x5t_rec);
    if (!q || !q->ch || (q->x0 & 1u) || (q->cw & 1u)) { vl_skip++; return; }
    if (zbot) h = zbot + 1u;
    const uint32_t r = zbot ? zbot - 1u : (uint32_t)q->y0 + (uint32_t)q->ch - 1u;
    if (r >= h || r < 2u) { vl_skip++; return; }
    for (uint32_t k = 0; k < 2u; k++) {   /* 2 lines (measured: VRAM bot-2 gave half of the line above => the LCD does not read 1 line; with 1 line a residue remained at the bottom right in 3.3K) */
        volatile uint32_t *p = (volatile uint32_t *)(b + (r - k) * pitch + 2u * (uint32_t)q->x0);
        for (uint32_t i = 0; i < (uint32_t)q->cw / 2u; i++) p[i] = 0u; }   /* UYVY: 2 px = 4 B, signed black = 0 */
    vl_n++; vl_r = r;
}
static volatile uint32_t cpx_n = 0, cpx_wmax = 0, cpx_lmax = 0, cpx_emax = 0, cpx_pmax = 0, cpx_w5 = 0, cpx_e5 = 0, cpx_p5 = 0;
typedef struct { uint32_t t, wake, lock, edma, post, kaw, fl; } cpx_t;
static cpx_t cpx_w[6];   /* 6 worst by kick -> CBR */
static void cpx_note(uint32_t wake, uint32_t lock, uint32_t edma, uint32_t post, uint32_t fl)
{
    cpx_n++;
    if (wake > cpx_wmax) cpx_wmax = wake;
    if (wake > 5000u) cpx_w5++;
    if (lock > cpx_lmax) cpx_lmax = lock;
    if (!(fl & 4u)) { if (edma > cpx_emax) cpx_emax = edma; if (edma > 5000u) cpx_e5++; if (post > cpx_pmax) cpx_pmax = post; if (post > 5000u) cpx_p5++; }
    const uint32_t tot = wake + lock + ((fl & 4u) ? 100000u : edma);
    int mi = 0; for (int i = 1; i < 6; i++) if (cpx_w[i].wake + cpx_w[i].lock + cpx_w[i].edma < cpx_w[mi].wake + cpx_w[mi].lock + cpx_w[mi].edma) mi = i;
    if (tot > cpx_w[mi].wake + cpx_w[mi].lock + cpx_w[mi].edma) { cpx_t *e = &cpx_w[mi]; e->t = (uint32_t)get_ms_clock(); e->wake = wake; e->lock = lock; e->edma = (fl & 4u) ? 100000u : edma; e->post = post; e->kaw = cpx_kaw; e->fl = fl; }
}
/* CPS1: measured in 1x1 playback the R copy transfer 0x19->0x11 took up to 62.8 ms (112x > 5 ms) = the whole decode time, 149 right races => the right half
 * tears; otherwise always <= 3 ms with the same clip/set. PASSIVE during playback (pml): was the decoder running when the copy started? and at the 1st wake-up
 * without completion a state snapshot: decoder MEM(0x31318), channels 0x19/0x11 (state + transferred B), decoder 0x21/0x2B.
 * Transfer 0 B = the copy did not start (someone else holds the resource). */
static volatile uint32_t cps_n = 0, cps_d0n = 0, cps_slow = 0, cps_slowd0 = 0, cps_s[8];
/* CPS2: edmac_get_address = SHADOW +8 (SetEDmac need not write it) => transferred B relative to the known copy addresses;
 * once at the 1st block per session: running channels 0x00-0x2F (mask per 16), connection shadow C0F05000-0501C / 05020-0511C / 05200-0523C, PACK32. */
static volatile uint32_t cps_cn_ok = 0, cps_run[3], cps_cn[88], cps_pk[8];
static const uint32_t cps_pkr[8] = { 0xC0F08090u, 0xC0F08094u, 0xC0F08264u, 0xC0F08268u, 0xC0F08100u, 0xC0F08114u, 0xC0F08398u, 0xC0F082D4u };
static void cps_note(uint32_t d0, uint32_t el)
{
    if (el <= 5000u) return;
    cps_slow++; cps_slowd0 += d0;
    cps_s[0] = el; cps_s[1] = MEM(0x31318u); cps_s[2] = edmac_get_state(0x19u); cps_s[3] = (edmac_get_pointer(0x19u) & 0x1FFFFFFFu) - ((x5cp_src & 0x1FFFFFFFu) + x5cp_x);
    cps_s[4] = edmac_get_state(0x11u); cps_s[5] = (edmac_get_pointer(0x11u) & 0x1FFFFFFFu) - ((x5cp_dst & 0x1FFFFFFFu) + x5cp_x); cps_s[6] = edmac_get_state(0x21u); cps_s[7] = edmac_get_state(0x2Bu);
    if (!cps_cn_ok) {   /* CPS2: once per session (copy task, not a hook) */
        cps_cn_ok = 1; cps_run[0] = cps_run[1] = cps_run[2] = 0;
        for (uint32_t c = 0; c < 48u; c++) if (edmac_get_state(c) & 1u) cps_run[c >> 4] |= 1u << (c & 15u);
        for (int i = 0; i < 8; i++) cps_cn[i] = (uint32_t)shamem_read(0xC0F05000u + 4u * (uint32_t)i);
        for (int i = 0; i < 64; i++) cps_cn[8 + i] = (uint32_t)shamem_read(0xC0F05020u + 4u * (uint32_t)i);
        for (int i = 0; i < 16; i++) cps_cn[72 + i] = (uint32_t)shamem_read(0xC0F05200u + 4u * (uint32_t)i);
        for (int i = 0; i < 8; i++) cps_pk[i] = (uint32_t)shamem_read(cps_pkr[i]);
    }
}
/* Priority of the R copy task: kp_hi 0x15 (above all ML tasks 0x16-0x1f, below compress_task 0x0F).
 * Measured: EDMAC <= 4.9 ms, but the task wake-up after the kick took up to 22 ms (> 5 ms for 3-5 % of copies), 4 right races in REC. At 0x1a run
 * menu_task / menu_redraw_task / shoot_task / cls_task / crop_rec cm_overlay (same priority = no preemption), above it livev_hiprio / focus / audio 0x18,
 * fps 0x17, write_q 0x16. DryOS/ML cannot change a priority at runtime => at session start the task exits and m0_tick recreates it with kp_want.
 * The task runs ~1x/frame for < 0.5 ms CPU (lock, SetEDmac, StartEDmac, then waits for the CBR) => starves nobody.
 * Always kp_hi: measured wake-up max 6.5 ms at 0x15 vs 12.6 ms at 0x1a in REC, races 0 vs 2/clip.
 * Initial kp_want/kp_cur = 0x1a (= kp_lo): the task created in m0_tick BEFORE the 1st O4 session start after boot runs at 0x1a, the session start then
 * restarts it with kp_hi (kp_rst++). kp_lo now only labels arm [0] of the accumulation in the copy-priority log line (task outside kp_hi). */
static const uint32_t kp_hi = 0x15;
static const uint32_t kp_lo = 0x1a;
static volatile uint32_t kp_want = 0x1a, kp_cur = 0x1a, kp_nses = 0, kp_rst = 0;
static volatile uint32_t kp_n[2], kp_w5[2], kp_wmax[2], kp_rt[2], kp_nc[2];   /* cumulative per arm [0] kp_lo, [1] kp_hi (from finished sessions) */
static void x5cp_rcbr(void *c) { (void)c; x5cp_cbr_t = (uint32_t)get_us_clock(); o4_cbr_buf = o4_cpbuf; x5cp_flag = 1; give_semaphore(x5cp_done); }   /* EDMAC end time + buffer */
static void x5cp_wcbr(void *c) { (void)c; }
static void *r5cp_start(void)   /* like ML edmac_copy_rectangle_cbr_start (16 B/transfer, connection 6), but channels 0x1D -> 0x21 (free on 5D3 per edmac-memcpy.c); the channels must be idle */
{
    if ((x5cp_w * x5cp_h) & 15u) return 0;   /* ML: w*h mod 16 (otherwise EDMAC cannot be stopped) */
    if (edmac_get_state(R5_RCH) || edmac_get_state(R5_WCH)) { r5cp_busy++; return 0; }
    const uint32_t s = (x5cp_src & 0x1FFFFFFFu) + x5cp_x, d = (x5cp_dst & 0x1FFFFFFFu) + x5cp_x;
    RegisterEDmacCompleteCBR(R5_RCH, x5cp_rcbr, 0); RegisterEDmacAbortCBR(R5_RCH, x5cp_rcbr, 0); RegisterEDmacPopCBR(R5_RCH, x5cp_rcbr, 0);
    RegisterEDmacCompleteCBR(R5_WCH, x5cp_wcbr, 0); RegisterEDmacAbortCBR(R5_WCH, x5cp_wcbr, 0); RegisterEDmacPopCBR(R5_WCH, x5cp_wcbr, 0);
    ConnectWriteEDmac(R5_WCH, 6u); ConnectReadEDmac(R5_RCH, 6u);
    struct edmac_info si; memset(&si, 0, sizeof(si)); si.xb = x5cp_w; si.yb = x5cp_h - 1u; si.off1b = x5cp_pitch - x5cp_w;
    struct edmac_info di = si;
    SetEDmac(R5_RCH, (void *)s, &si, 0x40001000);   /* EDMAC_16_BYTES_PER_TRANSFER (= ML edmac_memcpy_flags 5D3) */
    SetEDmac(R5_WCH, (void *)d, &di, 0x40001000);
    StartEDmac(R5_WCH, 0); StartEDmac(R5_RCH, 2);
    return (void *)d;
}
static void r5cp_cleanup(void)
{
    UnregisterEDmacCompleteCBR(R5_RCH); UnregisterEDmacAbortCBR(R5_RCH); UnregisterEDmacPopCBR(R5_RCH);
    UnregisterEDmacCompleteCBR(R5_WCH); UnregisterEDmacAbortCBR(R5_WCH); UnregisterEDmacPopCBR(R5_WCH);
}
/* X5HZ: 1x1 Full on HDMI 1620 px. Measured: the V filter inst2 (H -> V) has a 1280 px line memory for both upscaling AND downscaling (beyond column 1280
 * the output = f*line => venetian-blind pattern) => V stage 1:1 (bypass) and this copy does all vertical scaling by repeating lines (nearest neighbour):
 * pattern p source -> q output lines, class A = first nA lines of the period with cA = cB + 1 copies, class B = the remaining p - nA with cB
 * (q = nA*cA + (p - nA)*cB).
 * Order: R classes A/B -> right half of lines y0..y0+H-1 (source on the left, no overlap), move L below the output (lines y0+H..), L classes A/B from the
 * moved copy -> left half.
 * Each transfer = 1 EDMAC pattern: yn = periods, xn = lines of the class per period, ya = yb = repeats-1 (off1 -W = the same line again), off2 = next line,
 * off3 = next period (size model as in edmac_get_total_size). The geometry is captured by x5_te2_tick (x5z_p*) and taken over by x5z_tick at the restart
 * boundary; copy only when gate C0F04010 = canvas (x5z_gate). */
static volatile uint32_t x5z_p = 0, x5z_q = 0, x5z_y0 = 0, x5z_ch = 0, x5z_H = 0;   /* q > 0 = te2 with zoom (active copy geometry) */
static volatile uint32_t x5z_n = 0, x5z_fail = 0, x5z_err = 0, x5z_bad = 0, x5z_tmin = 0xFFFFFFFFu, x5z_tmax = 0, x5z_tlast = 0, x5cp_o4b = 0;
static volatile uint32_t x5z_gate = 0, x5z_gmis = 0;   /* gate C0F04010 of the zoom canvas - the copy triples lines only when EEKO really runs with this canvas (te2 reads only cmd2) */
/* X5HF: the X5HZ path with a canvas up to 1920 px (rows x5f_tab in lvfix_m0.inc).
 * Default (0): X5HF only for the rows verified on the camera (x5f_ver in lvfix_m0.inc), the other sets X5HZ 1620 / X5HC 1280.
 * TEST switch bits: bit 0 = all X5HF rows of the 1x1 Full sets, bit 1 = X5HF rows of the X0 Full / Full half sets (predicted REC cost much
 * larger), bit 2 = no X5HF at all (arm A of the REC A/B parts). Applies like the X5HZ choice: at the next te2 write that is not held
 * (set / recording change = LV restart; never during REC or in a running a1 of the same set). Counters (export, lvtest part 33 / kit), indices X5F_*
 * in lvfix_api.h; RAM only. */
volatile int __attribute__((used, section(".data"))) lvfix_x5hf_on = 0;   /* 0 = verified rows only (default); TEST: bit 0 all 1x1 Full rows, bit 1 X0 rows, bit 2 none */
volatile uint32_t lvfix_x5hf_n[X5F_N] = { 0u };
static volatile uint32_t x5z_f = 0;   /* the active copy geometry (taken over by x5z_tick) comes from an X5HF row */
static volatile uint32_t r5z_rd = 0, r5z_wd = 0;
/* PH5: PASSIVE X5HZ copy during 1x1 playback (pml = ML channels 0x19/0x11, never in LV) - counter snapshot when a1 attaches (api_x5_attach 1),
 * per session max time and number of copies > 25 ms (measured: transfer 0x19 during decode up to 62.8 ms), last error code. RAM only, no MMIO. */
static volatile uint32_t pz_s[4], pz_tmax = 0, pz_slow = 0, pz_err = 0, pz_pml = 0;
#define X5Z_DEV_USABLE 8904704u   /* DEVA/DEVB from +0x2000 */
static void r5z_rcbr(void *c) { (void)c; r5z_rd = 1; }
static void r5z_wcbr(void *c) { (void)c; r5z_wd = 1; if (x5cp_done) give_semaphore(x5cp_done); }
static void r5z_set(struct edmac_info *e, uint32_t yn, uint32_t xn, uint32_t W, uint32_t y, int32_t off1, int32_t off2, int32_t off3)   /* ya = yb, off1a = off1b, off2a = off2b */
{
    memset(e, 0, sizeof(*e)); e->yn = yn; e->xn = xn; e->xa = W; e->xb = W; e->ya = y; e->yb = y;
    e->off1a = (uint32_t)off1; e->off1b = (uint32_t)off1; e->off2a = (uint32_t)off2; e->off2b = (uint32_t)off2; e->off3 = (uint32_t)off3;
}
static int r5z_xfer(uint32_t rch, uint32_t wch, uint32_t s, struct edmac_info *si, uint32_t d, struct edmac_info *di)   /* 0 = read and write finished (CBR), 1 channel busy, 2 timeout */
{
    if (edmac_get_state(rch) || edmac_get_state(wch)) return 1;
    r5z_rd = 0; r5z_wd = 0;
    RegisterEDmacCompleteCBR(rch, r5z_rcbr, 0); RegisterEDmacAbortCBR(rch, r5z_rcbr, 0); RegisterEDmacPopCBR(rch, r5z_rcbr, 0);
    RegisterEDmacCompleteCBR(wch, r5z_wcbr, 0); RegisterEDmacAbortCBR(wch, r5z_wcbr, 0); RegisterEDmacPopCBR(wch, r5z_wcbr, 0);
    ConnectWriteEDmac(wch, 6u); ConnectReadEDmac(rch, 6u);
    SetEDmac(rch, (void *)(s & 0x1FFFFFFFu), si, 0x40001000); SetEDmac(wch, (void *)(d & 0x1FFFFFFFu), di, 0x40001000);   /* 16 B/transfer like r5cp_start */
    StartEDmac(wch, 0); StartEDmac(rch, 2);
    const uint32_t t0 = (uint32_t)get_us_clock();
    while (!(r5z_rd && r5z_wd) && (uint32_t)get_us_clock() - t0 < 100000u) { if (x5cp_done) take_semaphore(x5cp_done, 20); else msleep(1); }
    const int ok = r5z_rd && r5z_wd;
    if (!ok) { AbortEDmac(rch); AbortEDmac(wch); }
    UnregisterEDmacCompleteCBR(rch); UnregisterEDmacAbortCBR(rch); UnregisterEDmacPopCBR(rch);
    UnregisterEDmacCompleteCBR(wch); UnregisterEDmacAbortCBR(wch); UnregisterEDmacPopCBR(wch);
    return ok ? 0 : 2;
}
/* 1 class: source = line sr (period 0, 1st line of the class), k lines of the class per period with c copies each; target = line dr (1st output line of the class in period 0) + half offset off; n periods */
static int x5z_class(uint32_t rch, uint32_t wch, uint32_t b, uint32_t W, uint32_t P, uint32_t sr, uint32_t dr, uint32_t off, uint32_t n, uint32_t p, uint32_t q, uint32_t k, uint32_t c)
{
    if (!k) return 0;
    struct edmac_info si, di;
    r5z_set(&si, n - 1u, k - 1u, W, c - 1u, -(int32_t)W, (int32_t)(P - W), (int32_t)((p - k + 1u) * P) - (int32_t)W);   /* next line of the class / jump to the next period */
    r5z_set(&di, n - 1u, 0u, W, k * c - 1u, (int32_t)(P - W), 0, (int32_t)((q - k * c + 1u) * P) - (int32_t)W);         /* k*c contiguous lines, then the period jump */
    return r5z_xfer(rch, wch, b + sr * P, &si, b + dr * P + off, &di);
}
/* Scaling in buffer b (line 0 = b, pitch P, half W B): L crop lines y0..y0+ch-1 (left), R crop from line rb0 + y0 (left) => lines y0..y0+H-1
 * (H = ch*q/p) complete. Returns 0 = OK, otherwise 10*step + r5z_xfer code (step 1 R-A, 2 R-B, 3 move L, 4 L-A, 5 L-B).
 * Shared by the Z-test (x5z_ztest) and the frame copy (x5z_copy). */
static int x5z_copy_buf(uint32_t rch, uint32_t wch, uint32_t b, uint32_t W, uint32_t P, uint32_t rb0, uint32_t y0, uint32_t ch, uint32_t p, uint32_t q)
{
    const uint32_t n = ch / p, cB = q / p, nA = q - p * cB, H = ch * q / p, lo = y0 + H;
    int e;
    if ((e = x5z_class(rch, wch, b, W, P, rb0 + y0, y0, W, n, p, q, nA, cB + 1u))) return 10 + e;
    if ((e = x5z_class(rch, wch, b, W, P, rb0 + y0 + nA, y0 + nA * (cB + 1u), W, n, p, q, p - nA, cB))) return 20 + e;
    {   struct edmac_info si; r5z_set(&si, 0u, 0u, W, ch - 1u, (int32_t)(P - W), 0, 0);   /* move L: plain copy (disjoint - lo >= y0 + ch) */
        if ((e = r5z_xfer(rch, wch, b + y0 * P, &si, b + lo * P, &si))) return 30 + e; }
    if ((e = x5z_class(rch, wch, b, W, P, lo, y0, 0u, n, p, q, nA, cB + 1u))) return 40 + e;
    if ((e = x5z_class(rch, wch, b, W, P, lo + nA, y0 + nA * (cB + 1u), 0u, n, p, q, p - nA, cB))) return 50 + e;
    return 0;
}
static int x5z_copy(uint32_t own)   /* from x5cp_task (channel lock held): copy of the O4 frame with scaling per the active geometry */
{
    const uint32_t b = x5cp_o4b, W = x5cp_w, P = x5cp_pitch, y0 = x5z_y0, ch = x5z_ch, p = x5z_p, q = x5z_q;
    if (!b || !P || W > P || !p || q <= p || ch % p || x5cp_src <= b || (x5cp_src - b) % P || (y0 + ch * q / p + ch) * P > X5Z_DEV_USABLE || (x5cp_src - b) / P < y0 + ch) { x5z_bad++; return 1; }
    const uint32_t t0 = (uint32_t)get_us_clock();
    const int e = x5z_copy_buf(own ? R5_RCH : 0x19u, own ? R5_WCH : 0x11u, b, W, P, (x5cp_src - b) / P, y0, ch, p, q);
    const uint32_t dt = (uint32_t)get_us_clock() - t0;
    if (!e) { x5z_n++; x5z_tlast = dt; if (dt < x5z_tmin) x5z_tmin = dt; if (dt > x5z_tmax) x5z_tmax = dt;
              lvfix_x5hf_n[X5F_ZN]++; lvfix_x5hf_n[X5F_ZUS] += dt; if (dt > lvfix_x5hf_n[X5F_ZMX]) lvfix_x5hf_n[X5F_ZMX] = dt; if (x5z_f) lvfix_x5hf_n[X5F_CPN]++; }   /* X5HF counters (X5HZ and X5HF copies) */
    return e;
}
static void pz7_sample(void)   /* PZ7: from x5cp_task after the copy (channel lock held, RAM reads only, ~32 uncached words) */
{
    const uint32_t b = x5cp_o4b, P = x5cp_pitch, W = x5cp_w, ch = x5z_ch;
    if (!b || !P || !W || !ch || x5cp_src <= b) return;
    const uint32_t r0 = (x5cp_src - b) / P, u = (b & 0x1FFFFFFFu) | 0x40000000u;
    uint32_t h = 0;
    for (uint32_t i = 0; i < 32u; i++) { const uint32_t a = u + (r0 + 2u + i * (ch - 4u) / 32u) * P + ((i * 131u) % (W - 8u) & ~3u); h = (h << 5 | h >> 27) ^ MEM(a); }
    const uint32_t now = (uint32_t)get_ms_clock();
    lvfix_pz7[0]++;
    if (lvfix_pz7[0] > 1u && h == lvfix_pz7[5]) { if (!lvfix_pz7[4]) lvfix_pz7[6] = now; lvfix_pz7[4]++; if (lvfix_pz7[4] > lvfix_pz7[2]) { lvfix_pz7[2] = lvfix_pz7[4]; lvfix_pz7[3] = lvfix_pz7[6]; } }
    else { if (lvfix_pz7[0] > 1u) lvfix_pz7[1]++; lvfix_pz7[4] = 0; }
    lvfix_pz7[5] = h;
}
static void x5cp_task(void)
{
    while (1) {
        if (take_semaphore(x5cp_sem, 0) != 0) continue;   /* no timeout: no activity after the power switch (the job hook checks fx_pwr_ev) */
        if (x5cp_quit) { x5cp_alive = 0; return; }   /* end of the task (m0_tick, outside 3273/1636 for >= 2 s, no copy in progress) */
        uint32_t t0 = (uint32_t)get_us_clock();
        const uint32_t pml = (pa_cpml && pa_x5 && !RECORDING) ? 1u : 0u;   /* in 1x1 playback use ML memcpy (WR 0x21 is held by the decoder) */
        const uint32_t own = (r5cp_lk && !pml) ? 1u : 0u;   /* own channels 0x1D/0x21 (channel lock + connection 6) - outside the TTL channels */
        if (pml) pa_cpmln++;
        if (own) { if (LockEngineResources(r5cp_lk) & 1u) { r5cp_lkfail++; x5cp_busy = 0; continue; } }
        else edmac_memcpy_res_lock();
        uint32_t t1 = (uint32_t)get_us_clock(); x5cp_lk_last = t1 - t0; if (x5cp_lk_last > x5cp_lk_max) x5cp_lk_max = x5cp_lk_last;
        /* mlv_lite takes the lock BEFORE RECORDING => we may wait the whole REC and afterwards copy stale data just before PauseLiveView
         * => re-check after taking the lock: LV running, not recording, mode 3273, request younger than 50 ms. */
        if ((RECORDING && !(own && r5_keep)) || !lv || LV_PAUSED || (x5_wm != 3273u && x5_wm != 1636u && !x5_o4(x5_wm)) || t1 - x5cp_req_t > 50000u) { x5cp_stale++; if (own) UnLockEngineResources(r5cp_lk); else edmac_memcpy_res_unlock(); x5cp_busy = 0; continue; }   /* in REC only own channels */
        x5cp_flag = 0;
        const uint32_t ts = (uint32_t)get_us_clock();
        const uint32_t cps_d0 = (pml && MEM(0x31318u)) ? 1u : 0u;   /* CPS1: decoder running at copy start */
        void *r = 0;
        const uint32_t zc = (x5z_q && x5cp_o4b) ? (((uint32_t)shamem_read(0xC0F04010u) == x5z_gate) ? 1u : 2u) : 0u;   /* 2 = EEKO still runs with the old canvas => normal copy */
        if (zc == 2u) x5z_gmis++;
        if (zc == 1u) {   /* X5HZ: line tripling (both transfers synchronous; write CBR = data in memory) */
            const int e = x5z_copy(own);
            if (pml) { pz_pml++; if (!e) { if (x5z_tlast > pz_tmax) pz_tmax = x5z_tlast; if (x5z_tlast > 25000u) pz_slow++; } else pz_err = (uint32_t)e; }   /* PH5 counters */
            if (pml && !e) pz7_sample();   /* PZ7 */
            if (!e) { r = (void *)1; x5cp_flag = 1; x5cp_cbr_t = (uint32_t)get_us_clock(); o4_cbr_buf = o4_cpbuf; x5cp_n++; if (own) r5cp_n++; }
            else { x5z_fail++; x5z_err = (uint32_t)e; x5cp_fail++; }
        } else if ((r = own ? r5cp_start() : edmac_copy_rectangle_cbr_start((void *)x5cp_dst, (void *)x5cp_src, (int)x5cp_pitch, (int)x5cp_x, 0, (int)x5cp_pitch, (int)x5cp_x, 0, (int)x5cp_w, (int)x5cp_h, x5cp_rcbr, x5cp_wcbr, 0))) {   /* pitch of the set */
            uint32_t tw = (uint32_t)get_us_clock(), sn = 0;
            if (pml) { cps_n++; cps_d0n += cps_d0; }   /* CPS1 */
            while (!x5cp_flag && (uint32_t)get_us_clock() - tw < 100000u) {
                take_semaphore(x5cp_done, 20);   /* a stale "give" only wakes the loop */
                if (pml && !x5cp_flag && !sn) { sn = 1; cps_note(cps_d0, (uint32_t)get_us_clock() - ts); }   /* CPS1: 1st wake-up without completion */
            }
            if (!x5cp_flag) { if (own) { AbortEDmac(R5_RCH); AbortEDmac(R5_WCH); } else { AbortEDmac(0x19u); AbortEDmac(0x11u); } x5cp_to++; }
            else { x5cp_n++; if (own) r5cp_n++; }
            if (own) r5cp_cleanup(); else edmac_copy_rectangle_adv_cleanup();
        } else x5cp_fail++;
        if (own) UnLockEngineResources(r5cp_lk); else edmac_memcpy_res_unlock();
        uint32_t dt = (uint32_t)get_us_clock() - t1;
        x5cp_last = dt; if (dt > x5cp_max) x5cp_max = dt; if (dt < x5cp_min) x5cp_min = dt;
        if (x5_o4(x5_wm)) { o4_cpend_buf = o4_cpbuf; o4_cpend_t = (uint32_t)get_us_clock();   /* copy into o4_cpbuf done */
            if (r && x5cp_flag && RECORDING && r5_keep) { r5t_t *e = r5_trc(); if (e && r5_tprev) { e->kc = r5_t10(o4_cpend_t, r5_tprev);   /* new image on the LCD (preview cadence during REC) */
                if (!(e->x3 & 0x80u) && evf_ctx_ok()) e->x3 |= (MEM(EVF_CTX + 0x3Cu) ? 1u : 0u) | (MEM(EVF_CTX + 0x38u) ? 2u : 0u); else e->x3 |= 0x80u;   /* +0x3C after VD */
                if ((e->x3 & 0x81u) == 1u) { kc_c[0]++; lvfix_x5hf_n[X5F_DL]++; }   /* DeadLine count (whole clip; X5HF: cumulative for lvtest) */
                if (es2_ref_req) { es2_rsample(es2_ref, es2_ref_req, -1); es2_ref_req = 0; }   /* moved here from the STOP hook */
                if (aw7_act && !fx_pwr_ev && (e->x3 & 1u) && !(e->x3 & 0x82u)) {   /* aw7_dl (nothing after the power switch) */
                    if (MEM(EVF_CTX + 0x30u) != 4u) aw7_nv++;
                    else if ((uint32_t)e->ds + (uint32_t)e->st < AW7_HMIN || !e->st) aw7_keep++;
                    else { const int o = cli(); if (MEM(EVF_CTX + 0x3Cu) == 1u && !MEM(EVF_CTX + 0x38u)) { MEM(EVF_CTX + 0x3Cu) = 0u; aw7_clr++; e->x3 |= 0x10u; } sei(o); } } } }
            if (r) { const uint32_t fl = (RECORDING ? 1u : 0u) | (gui_menu_shown() ? 2u : 0u) | (x5cp_flag ? 0u : 4u) | (kp_cur == kp_hi ? 8u : 0u);   /* breakdown (passive); bit 8 = arm kp_hi */
                cpx_menu = (fl & 2u) ? 1u : 0u;
                cpx_note(t0 - x5cp_req_t, t1 - t0, x5cp_flag ? x5cp_cbr_t - ts : 0u, x5cp_flag ? o4_cpend_t - x5cp_cbr_t : 0u, fl);
                if (x5cp_flag) {
                    vl_black(x5cp_dst - x5cp_w, x5cp_pitch, x5cp_h, zc == 1u ? x5z_y0 + x5z_H : 0u); }   /* with zoom: bottom of the magnified crop */ } }   /* recon; brightness */
        x5cp_busy = 0;
    }
}
static void x5cp_kick(void)   /* from the develop-job start hook of frame k: develop k-1 is done; copies the half not written (buffer k-1 -> buffer k) */
{
    if (RECORDING || !x5cp_sem || !x5cp_alive || x5cp_busy || !&edmac_copy_rectangle_cbr_start || !&edmac_memcpy_res_lock) { x5cp_skip++; return; }
    uint32_t po = x5_cur_po & 1u;
    x5cp_dst = (po ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u;
    x5cp_src = (po ? DEVA_BASE_X5 : DEVB_BASE_X5) + 0x2000u;
    {   const x5w_t *e = x5w_find(x5_wm); uint32_t wd = e ? e->wd : 1984u, wp = e ? e->wp : 3264u;   /* from the table (3273: 0/3968, 2560 x 768 = unchanged) */
        x5cp_x = x5_cur_t ? 0u : wd * 2u;   /* right tile [wp-wd,wp) => copy [0,wp-wd); left [0,wd) => copy [wd,wp) */
        x5cp_w = (wp - wd) * 2u; x5cp_h = (e && e->h) ? e->h - 16u : 768u; }
    x5cp_pitch = 6528u; x5cp_o4b = 0;
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; give_semaphore(x5cp_sem);
}
static void x5cp_kick_e(void)   /* Early copy (start of SSLT frame k, a1T): the fresh half of develop k-1 (buffer cur_po) into the other
                                 * buffer (k) at the same position; develop k then writes the other half. The LCD is not showing buffer k
                                 * now (it shows k-1 from the end of develop k-1, ~35 ms) => the copy is done before the LCD takes it. */
{
    if (RECORDING || !x5cp_sem || !x5cp_alive || x5cp_busy || !&edmac_copy_rectangle_cbr_start || !&edmac_memcpy_res_lock) { x5cp_skip++; return; }
    const x5w_t *e = x5w_find(x5_wm); uint32_t wd = e ? e->wd : 1632u, wp = e ? e->wp : 3264u, po = x5_cur_po & 1u;
    x5cp_src = (po ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u;
    x5cp_dst = (po ? DEVA_BASE_X5 : DEVB_BASE_X5) + 0x2000u;
    x5cp_x = x5_cur_t ? (wp - wd) * 2u : 0u; x5cp_w = wd * 2u; x5cp_h = (e && e->h) ? e->h - 16u : 768u; x5cp_pitch = 6528u; x5cp_o4b = 0;   /* fresh half: L [0,wd), R [wp-wd,wp) */
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; a1t_kne++; give_semaphore(x5cp_sem);
}
static void x5cp_kick_o4p(uint32_t po, uint32_t taw)   /* buffer po + AW time of its develop */   /* O4: from e2_hook_in a1 of frame k+1 -- develop k (buffer cur_po) is done => R block (DEV row
                                 * O4_H + 2*O4_M .., left 3264 B) into the right half of rows 0..O4_H-1 of the same buffer; the LCD reads
                                 * it ~41 ms after AW k (measured) => window ~17-30 ms, copy measured 2.9-14 ms */
{
    if ((RECORDING && !(r5_keep && r5cp_lk)) || !x5cp_sem || !x5cp_alive || x5cp_busy || !&edmac_copy_rectangle_cbr_start || !&edmac_memcpy_res_lock) { x5cp_skip++; return; }   /* during REC only our own channels */
    if (MEM(0xC0F04A00u) & 1u) { o4_cpdv++; return; }   /* develop output (ch 0x0A) still running => R block incomplete, skip the copy */
    uint32_t b = ((po & 1u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, d = (uint32_t)get_us_clock() - taw;
    if (d < o4_csmin) o4_csmin = d;
    if (d > o4_csmax) o4_csmax = d;
    o4_cpbuf = b; o4_cbr_buf = 0; cpx_kaw = d;   /* no CBR for this copy yet */
    x5cp_pitch = o4q->wpb; x5cp_src = b + (O4_H + 2u * O4_M) * o4q->wpb; x5cp_dst = b + o4q->cpw; x5cp_x = 0u; x5cp_w = o4q->cpw; x5cp_h = O4_H; x5cp_o4b = b;   /* buffer base => tripling */   /* 1639 +0x415800 -> +3264, 3264 B x 608; 1799 +0x444000 -> +3584, 3584 B x 576 (w*h mod 16 = 0) */
    x5cp_req_t = (uint32_t)get_us_clock(); x5cp_busy = 1; a1t_kne++; give_semaphore(x5cp_sem);
}
/* HP timers of the preview chain WITH a return-code check. Measured: "RD did not start" in 0.3 % of frames outside REC / 2.2 % during
 * REC = bottom of the right half one frame old (the right side lags, horizontal jerk to the right). Return 0x15 = OVERRUN (src/timer.h);
 * chain e11 is re-armed up to ~74x per frame from interrupt context and the return code was not checked => one OVERRUN = RD of that
 * frame never starts. On error retry with +100 us, then run the handler RIGHT AWAY (the time has already passed). hpk_on 0 = old
 * behaviour. Cumulative counters: [0] e11 RD, [1] o4_etick copy R, [2] e38, [3] cz10. */
static const uint32_t hpk_on = 1;
/* DryOS HPTimer structure in RAM (base 0x24CC0 = ROM literal FF9F7A5C): -8 dropped interrupts of a non-head channel,
 * -4 their bits, -0x14 channel mask */
#define HPT_DISC (*(volatile uint32_t *)0x00024CB8u)
#define HPT_BITS (*(volatile uint32_t *)0x00024CBCu)
static volatile uint32_t hpk_ovr[4], hpk_err[4], hpk_now[4], hpk_last = 0;
static const uint32_t r0_np = 1;   /* REC without preview (3.3K 16:9 Full REC, 2K); see r0_rec_no */
static volatile uint32_t r0_np_now = 0, r0_np_n = 0;
/* REC WITHOUT preview (r0_np, a1 down from PREPARING): the LCD shows the Canon output of set K5 without a1 = garbage (mosaic,
 * pink noise, irregular jumps) => for the duration of the clip cover the image with black BMP (band y 32..447; top/bottom bar left
 * free for the ML indicators), check 6 points 10x per second, redraw if erased. Uncover (COLOR_EMPTY) once after REC ends; nothing
 * after the power switch. r0_npblk: 0 nothing, 1 only K5 (1643/1803) without preview, 2 all clips without preview (also 2K). */
uint8_t bmp_getpixel(int x, int y);
static const uint32_t r0_npblk = 2;   /* 2 = also 2K 1:1 (1641) black during REC (1 = only K5) */
static volatile uint32_t r0_npcur = 0, r0_blk_on = 0, r0_blk_n = 0, r0_blk_re = 0, r0_hand = 0;   /* r0_hand = cover handed over to a1c without uncovering */
static volatile uint32_t vr_out = 0, vr_n = 0, vr_bot = 0; static uint8_t vr_y[2][8], vr_u[2][8], vr_v[2][8];   /* recon of the VRAM bottom edge (filled by x5_vram_probe in lvfix_m0.inc) */
static volatile int hpk_depth = 0;
/* ROM SetHPTimerAfterNow FF9F79D8: on 0x15 (OVERRUN) the ROM itself calls the overrun cbr (= cb) synchronously and returns 0x15,
 * so a retry would start a 2nd parallel chain (e11: 2x e11_go, copy R: 2x kick). 0x15 = counter only; retry only other errors
 * (0x05 memory, 0x17), when cb does not run. */
static void hpk_arm(int us, timerCbr_t cb, int k, void *pv)
{
    if (!hpk_on) { SetHPTimerAfterNow(us, cb, cb, pv); return; }
    for (int i = 0; i < 3; i++) {
        const uint32_t r = (uint32_t)SetHPTimerAfterNow(us, cb, cb, pv);
        if (!(r & 1u)) return;
        hpk_last = r;
        if (r == 0x15u) { hpk_ovr[k]++; return; }   /* cb already ran in the ROM */
        hpk_err[k]++;
        us += 100;
    }
    if (hpk_depth < 2) { hpk_depth++; hpk_now[k]++; cb(0, pv); hpk_depth--; }   /* timer cannot be set (memory) => run the handler now */
}
/* Early copy: HP timer from AW sel 0xD of develop k (O4) -- waits until the develop output (ch 0x0A) finishes, then copies the
 * R block at once (~15-20 ms earlier than from e2_hook_in k+1). Done = channel stopped and (seen running or pointer past row 1200
 * of the buffer). Max 60 x 300 us. Nothing after the power switch / outside a1 / during REC without r5_keep. */
static void o4_etick(int last_expiry, void *priv)
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || !x5a1_on || !x5_o4(x5_wm) || (RECORDING && !r5_keep)) return;   /* also 1799; during REC only with R5 (r5_keep) */
    uint32_t b = ((o4_epo & 1u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, run = MEM(0xC0F04A00u) & 1u, p = (MEM(0xC0F04A08u) & 0x1FFFFFFFu) | 0x40000000u;
    if (run) o4_erun = 1u;
    const uint32_t inend = (p >= b + (2u * O4_H + 2u * O4_M - 64u) * o4q->wpb && p < b + 0x880000u) ? 1u : 0u;   /* end of output - 64 rows (1639: 1200 rows x 6528) */
    const uint32_t stale = (pk_on && !o4_erun && inend && p == o4_ep0) ? 1u : 0u;   /* pointer has not moved since AW (end of b from develop k-2) => develop k has not run yet */
    if (stale && !o4_estf) { o4_estf = 1u; o4_estale++; }
    if (run || stale || !(o4_erun || inend)) {
        if (++o4_etry < 60u) { hpk_arm(300, o4_etick, 1, 0); return; }
        o4_eto++; return;
    }
    if (o4_etry > o4_etmax) o4_etmax = o4_etry;
    o4_ekick++; x5cp_kick_o4p(o4_epo, o4_etaw);   /* develop pointer at kick time */
}
static void x5_win_write(uint32_t t)   /* window 383D4/DC now (MMIO + shadow, like x4_force / Canon FUN_ff290c80) */
{
    uint32_t x1 = t ? 349u : 29u, v1 = 0x822A8000u | x1, v2 = 0x85428000u | (x1 + 507u), sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
    *(volatile uint32_t *)0xC0F383D4u = v1; *(volatile uint32_t *)0xC0F383DCu = v2;
    if (sb) { *(volatile uint32_t *)((0xC0F383D4u & 0x3FFFFu) | sb) = v1; *(volatile uint32_t *)((0xC0F383DCu & 0x3FFFFu) | sb) = v2; }
}
static inline uint32_t x5_act(void)
{
    if (!&crop_preset_index || (crop_preset_index != 3 && crop_preset_index != 5) || !&crop_x5_w) return 0;
    uint32_t w = (uint32_t)crop_x5_w;
    if ((crop_preset_index == 5) != X5_35(w)) return 0;   /* sets 1795/1799/1803 only in CENTER_Z (3.5K), 33K sets only in 3.3K */
    return (x5w_find(w) && w == x5t_w) ? w : 0u;
}
static inline uint32_t x5_full(uint32_t a) { return (a == 1635u || a == 1636u || a == 1637u || a == 1639u || a == 1641u || a == 1643u || a == 1649u || a == 1795u || a == 1799u || a == 1803u || X5_X0(a) || X5_X0H(a)) ? 1u : 0u; }   /* sets: 3.3K full (1635), full sharp (1636 a1T), Half, O4, 2K, K9, 3.5K Fast/Full, X0 Full/Half */
static uint32_t __attribute__((aligned(32))) x5_S[0x120 / 4], x5_M[0x60 / 4];
/* counters + readback of the height set: SSLT shadow (x5_sslt), SSDEV slot (x5_ssd_hook), te2 rows (x5_te2_tick) */
static volatile uint32_t x5hh_sl = 0, x5hh_sd = 0, x5hh_te2 = 0, x5hh_rb[4];
#define X5AB_OFF 0xB80u   /* offset of stream B L0/L1 (Canon 0x800) */
static volatile uint32_t x5ab_sl = 0, x5ab_n = 0, x5ab_bad = 0, x5ab_skip = 0;
static volatile uint32_t x5l1_live = 0, x5l1_sub = 0, x5l1_n = 0, x5j_all = 0;   /* the slot passed to EEKO is the "L1 base" (ply_hook shifts the level addresses) */
static volatile uint32_t x5l1_rb[4];   /* slot readback after write: block 0 +0x40 (xb), +0x60 (pads), +0x13C (wd), +0x150 (wp) */
static volatile uint32_t x5py_adr[10], x5py_n = 0;
static volatile uint32_t x5_sl_n = 0, x5_sl_ign = 0, x5_dev_mv = 0;
/* SUSAN-0 "next level" of slot L1 = L2 196x824 (+0x17C from the fresh Canon slot).
 * Only at init (x5_ssd_hook): writing the set while the develop runs kills it. */
static volatile uint32_t x5_vnx_o17c = 0x00200020u, x5_vnx_have = 0;
static volatile uint32_t x5_iw = 0;   /* set used for the last init of the x5 path (0 = native); black 3.5K start only after an init with the set */
static void x5_sslt(uint32_t *regs, uint32_t *stack)
{
    if (regs[0] != 0xFF9600BCu) return;   /* x5 descriptor S (x10 = 0xFF961DFC: do not touch) */
    uint32_t w = x5_act();
    hz_ev(HZE_SSLT, w ? 1u : 0u);   /* x5 init (SSLT) event: catches a short x5 session on zoom bounce */
    x5_iw = (w && regs[2] == 0xFF960060u) ? w : 0u;
    if (!w || regs[2] != 0xFF960060u) { if (w) x5_sl_ign++; return; }
    for (int k = 0; k < (int)(0x11Cu / 4u); k++) x5_S[k] = MEM(regs[0] + 4u * (uint32_t)k);
    for (int k = 0; k < (int)(0x5Cu / 4u); k++) x5_M[k] = MEM(regs[2] + 4u * (uint32_t)k);
    const x5w_t *e5 = x5w_find(w); if (e5) w = e5->sw;   /* SSLT/pyramid always the full row */
    if (e5 && e5->ab) { x5_S[0xA4 / 4] = X5AB_OFF; x5_S[0xA8 / 4] = X5AB_OFF; x5ab_sl++; }   /* stream B L0/L1 (ROM 0x800) */
    x5_S[0x14 / 4] = w + 16u;                       /* Ws: 1168 -> 1920 */
    x5_M[0x20 / 4] = w + 44u; x5_M[0x3C / 4] = w + 44u;   /* window: 1196 -> 1948 */
    if (e5 && e5->h) { x5_S[0x1C / 4] = e5->h; x5_M[0x24 / 4] = e5->h + 8u; x5_M[0x40 / 4] = e5->h + 7u; x5hh_sl++; }   /* height (ROM 784 / 792 / 791), only height sets */
    regs[0] = (uint32_t)x5_S; regs[2] = (uint32_t)x5_M;
    x5_sl_n++; 
}

/* HOOK ON THE DEVELOP JOB START (SSDEV_StartSsDevelopPath 0xFF34310C, orig 0xE92D4070 push {r4,r5,r6,lr}; r0 handle, r1 job 0x46690,
 * once per frame; cmd3 carries only addresses: job[0..4] = pyramid L0..L4 (L0 B = job[0] + 0x800), job[6] (+0x18) = develop OUT).
 * Right tile (x0 = 1280): inputs += 1280*0.875 / 640*1.75 / 320*4 / 160*4 / 80*4 B = 1120/1120/1280/640/320, output += 2*1280 = 2560 B.
 * Alternation (tile 2): parity = L0 pool of the set (job[0] in pool B => right). A job not rewritten (Canon did not refresh it) is
 * recognized by our last value and restored. */
static const uint32_t x5j_off[7] = { 1120u, 1120u, 1280u, 640u, 320u, 0u, 2560u };
static uint32_t x5j_org[7], x5j_wr[7] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
static volatile uint32_t x5j_n = 0, x5j_r = 0, x5j_l = 0, x5j_undo = 0, x5j_j0 = 0, x5j_j6 = 0, x5j_h85 = 0;
static volatile int x5j_ret = -99;
/* 2 develop jobs per frame through the SsDevelopStage matrix (ROM: matrix 0xFF8055BC cell 13 = {1, 0xFF184450}; dispatcher
 * FFA080AC sets state = next BEFORE the call (BLX r3) => SetState 3 in the handler wins; PathComplete returns *(ctx[1]+8) = obj;
 * type obj[0] == MEM(0x22F08); StartSsDevelopPath with handle[0x85] == 1 only sends cmd3 + kick, no "running" flag).
 * ctx 0x26408: [1]+8 = obj, [3] = handle. */
#define X5D_MAT_ROM 0xFF8055BCu
#define X5D_PC_ROM  0xFF184450u
static uint32_t x5d_mat[50];
static volatile uint32_t x5d_obj = 0, x5d_inst = 0, x5d_uninst = 0, x5d_bad = 0, x5d_pass = 0, x5d_inner = 0, x5d_h = 0, x5d_t0 = 0, x5d_t1 = 0;
static volatile uint32_t *x5d_job = 0;
static volatile uint32_t x5d_js = 0, x5d_n = 0, x5d_n2 = 0, x5d_fail = 0, x5d_skip = 0, x5d_hang = 0;
static volatile uint32_t x5d_dl = 0, x5d_dlmin = 0xFFFFFFFFu, x5d_dlmax = 0, x5d_dr = 0, x5d_drmin = 0xFFFFFFFFu, x5d_drmax = 0, x5d_r = 0;
/* One-shot diagnostics: timeline (t us, event, value) -- 1 L done, 2 before kick, 3 after kick, 4 start return, 5 R done, 6 EEKO state
 * change (engio hook), 7 watchdog post, 8 job start, 9 handle[0x85]; state = MEM(0x41E806F0 + 0x38) (FUN_01e1b938: 4 kick, 8 running,
 * 0x10 case 0x22, 1/2 sub-tasks). */
#define X5D_EK 0x41E806F0u
static volatile uint32_t x5d_shot = 0, x5d_trk = 0, x5d_mode = 0, x5d_resc = 0, x5d_tl_n = 0, x5d_eklast = 0xFFFFFFFFu;
static uint32_t x5d_tl[48][3], x5d_ek1[16], x5d_ek3[16], x5d_ekw[16];
static void x5d_ev(uint32_t ev, uint32_t v) { uint32_t i = x5d_tl_n; if (i < 48u) { x5d_tl[i][0] = (uint32_t)get_us_clock(); x5d_tl[i][1] = ev; x5d_tl[i][2] = v; x5d_tl_n = i + 1u; } }
static void x5d_snap(uint32_t *b) { for (int k = 0; k < 16; k++) b[k] = MEM(X5D_EK + 4u * (uint32_t)k); }
static void x5d_poll(void) { uint32_t st = MEM(X5D_EK + 0x38u); if (st != x5d_eklast) { x5d_eklast = st; x5d_ev(6u, st); } }
/* Delayed kick of the right tile: L done => state 3 + HP timer x5k_delay us => semaphore => task lvfix_x5k: start with the shifted job,
 * then up to 3 ms detector on ch 0x0A (C0F04A00 bit0 running or a change of address C0F04A08 = EEKO programmed the channel => the path
 * started); no start => another try (max 4). A lost kick (state 0xC) turns into 4 after bit 8 is cleared => the next kick (4|4 == 4)
 * starts it. */
#define X5K_E0 0xC0F04A00u
#define X5K_E8 0xC0F04A08u
static volatile uint32_t x5k_rty = 0;   /* x5k_rty: retry the kick only with a verified detector */
static const uint32_t x5k_delay = 3000u;
static volatile uint32_t x5k_pend = 0, x5k_arm = 0, x5k_lat = 0, x5k_latmax = 0;
static void *x5k_sem = 0;
static void x5k_cb(int last_expiry, void *priv) { (void)last_expiry; (void)priv; if (x5k_sem) give_semaphore(x5k_sem); }
static int x5d_done(int a, int b, int c, int d)   /* cell (input 2, state 3); runs in the stage task (the same place Canon calls start from) */
{
    uint32_t now = (uint32_t)get_us_clock();
    x5d_n++;
    const x5w_t *e = x5w_find(x5_wm);   /* precomputed mode (m0_tick) -- no x5_act() in the completion path */
    if (x5d_pass) {   /* RIGHT tile done => Canon once per frame */
        uint32_t dt = now - x5d_t1; x5d_dr = dt; if (dt < x5d_drmin) x5d_drmin = dt; if (dt > x5d_drmax) x5d_drmax = dt;
        x5d_pass = 0; x5d_n2++;
        if (x5d_trk) x5d_ev(5u, MEM(X5D_EK + 0x38u));
    } else {
        uint32_t dt = now - x5d_t0; x5d_dl = dt; if (dt < x5d_dlmin) x5d_dlmin = dt; if (dt > x5d_dlmax) x5d_dlmax = dt;
        volatile uint32_t *job = x5d_job;
        int one = (e && e->tile == 14u && !x5d_shot && x5d_js >= 48u) ? 1 : 0;   /* one-shot */
        int dly = (e && (e->tile == 16u || (e->tile == 15u && x5k_arm))) ? 1 : 0;   /* delayed kick */
        if (dly && !fx_pwr_ev && lv && !LV_PAUSED && !RECORDING && job && x5d_h && x5d_obj && x5k_sem && !x5k_pend) {
            if (e->tile == 15u) x5k_arm = 0;
            x5d_pass = 1; x5k_pend = 1; x5d_t1 = now; 
            MEM(x5d_obj + 0x1Cu) = 3u;   /* state "running" => the next "path done" (right tile) comes here */
            SetHPTimerAfterNow((int)x5k_delay, x5k_cb, x5k_cb, 0);
            return (int)x5d_obj;
        }
        if (x5d_trk) x5d_ev(1u, MEM(X5D_EK + 0x38u));
        if (!fx_pwr_ev && e && (e->tile == 13u || one) && lv && !LV_PAUSED && !RECORDING && job && x5d_h && x5d_obj) {
            if (one) { x5d_shot = 1; x5d_trk = 12; x5d_tl_n = 0; x5d_eklast = 0xFFFFFFFFu; x5d_ev(1u, MEM(X5D_EK + 0x38u)); x5d_ev(9u, MEM(x5d_h + 0x214u)); x5d_snap(x5d_ek1); x5d_ev(2u, MEM(X5D_EK + 0x38u)); }
            uint32_t sv[8];
            for (int k = 0; k < 8; k++) sv[k] = job[k];
            for (int k = 0; k < 5; k++) job[k] = sv[k] + x5j_off[k];   /* L0..L4 + 1280 px */
            job[6] = sv[6] + 2560u; job[7] = sv[7] + 2560u;            /* reference (GetRead, ch 0x0A) and write (AllocateWrite, OUT1) */
            x5d_pass = 1; x5d_inner = 1; x5d_t1 = (uint32_t)get_us_clock();
            x5d_r = (uint32_t)((int (*)(void *, void *))0xFF34310Cu)((void *)x5d_h, (void *)job);   /* cmd3 + kick (the payload is copied) */
            x5d_inner = 0;
            if (x5d_trk) { x5d_ev(3u, MEM(X5D_EK + 0x38u)); x5d_ev(4u, x5d_r); x5d_snap(x5d_ek3); }
            for (int k = 0; k < 8; k++) job[k] = sv[k];
            if (x5d_r == 0u) { MEM(x5d_obj + 0x1Cu) = 3u; return (int)x5d_obj; }   /* state back to "running" => the next "path done" comes here */
            x5d_pass = 0; x5d_fail++;   /* start failed => normal completion */
        } else if (e && (e->tile == 13u || one)) x5d_skip++;
    }
    return ((int (*)(int, int, int, int))X5D_PC_ROM)(a, b, c, d);
}
/* Probe (read only): ctx 0x26408 (ROM FF1839E0): [0] = job queue (FF4855E4(5): +8 capacity, +0xC count), [1]+8 = obj SsDevelopStage
 * (+0x1C state, type obj[0] == MEM(0x22F08)). Expected for 3285: state 3 permanently, queue up to 5; working mode: state 1<->3,
 * queue 0-1. 0xFFFFFFFF = invalid pointer. */
static uint32_t x5_stage(uint32_t *ty)
{
    uint32_t c1 = MEM(0x26408u + 4u); *ty = 0;
    if (c1 < 0x1000u || c1 >= 0x20000000u || (c1 & 3u)) return 0xFFFFFFFFu;
    uint32_t o = MEM(c1 + 8u);
    if (o < 0x1000u || o >= 0x20000000u || (o & 3u)) return 0xFFFFFFFFu;
    *ty = (MEM(o) == MEM(0x22F08u)) ? 1u : 0u;
    return MEM(o + 0x1Cu);
}
static uint32_t x5_jobq(uint32_t *cap)
{
    uint32_t q = MEM(0x26408u); *cap = 0;
    if (q < 0x1000u || q >= 0x20000000u || (q & 3u)) return 0xFFFFFFFFu;
    *cap = MEM(q + 8u);
    return MEM(q + 0xCu);
}
static void x5d_install(int want)   /* from x5_job_hook (stage task, once per frame); one word obj+0x10 = atomic */
{
    uint32_t c1 = MEM(0x26408u + 4u);
    if (c1 < 0x1000u || c1 >= 0x20000000u || (c1 & 3u)) return;
    uint32_t o = MEM(c1 + 8u);
    if (o < 0x1000u || o >= 0x20000000u || (o & 3u)) return;
    uint32_t m = MEM(o + 0x10u);
    if (want) {
        if (m == (uint32_t)x5d_mat) return;
        if (MEM(o) != MEM(0x22F08u) || MEM(o + 0x14u) != 5u || MEM(o + 0x18u) != 5u || m != X5D_MAT_ROM) { x5d_bad++; return; }
        for (int i = 0; i < 50; i++) x5d_mat[i] = MEM(X5D_MAT_ROM + 4u * (uint32_t)i);
        if (x5d_mat[26] != 1u || x5d_mat[27] != X5D_PC_ROM) { x5d_bad++; return; }
        x5d_mat[27] = (uint32_t)&x5d_done;
        x5d_obj = o; MEM(o + 0x10u) = (uint32_t)x5d_mat; x5d_inst++;
    } else if (m == (uint32_t)x5d_mat) { MEM(o + 0x10u) = X5D_MAT_ROM; x5d_uninst++; }
}
static void x5d_watch(void)   /* watchdog (rl_task 10x/s): right tile not done within 150 ms => post "path done" as IPC callback (FF342C3C -> handle[0x7F]) */
{
    if (!x5d_pass || fx_pwr_ev || !x5d_h) return;
    if ((uint32_t)get_us_clock() - x5d_t1 < 150000u) return;
    uint32_t f = MEM(x5d_h + 0x1FCu), a = MEM(x5d_h + 0x200u);
    x5d_snap(x5d_ekw); x5d_ev(7u, MEM(X5D_EK + 0x38u));
    if (f == 0xFF183D5Cu && !x5d_resc) { x5d_resc++; ((void (*)(uint32_t, uint32_t))f)(a, 0u); }
}
static void x5k_task(void)   /* task of the delayed right-tile kick */
{
    while (1) {
        if (take_semaphore(x5k_sem, 0) != 0) continue;
        if (!x5k_pend) continue;
        volatile uint32_t *job = x5d_job; uint32_t h = x5d_h;
        if (fx_pwr_ev || !job || !h || !x5d_pass || !x5d_obj || !lv || LV_PAUSED || RECORDING || MEM(x5d_obj + 0x1Cu) != 3u) { x5k_pend = 0; continue; }   /* cancelled (Cancel / LV restart) => no kick */
        uint32_t sv[8], att, st = 0;
        for (int k = 0; k < 8; k++) sv[k] = job[k];
        for (att = 0; att < 4u && !st; att++) {
            uint32_t a0 = MEM(X5K_E8);
            for (int k = 0; k < 5; k++) job[k] = sv[k] + x5j_off[k];
            job[6] = sv[6] + 2560u; job[7] = sv[7] + 2560u;
            x5d_inner = 1; uint32_t tk = (uint32_t)get_us_clock(); x5d_t1 = tk;
            x5d_r = (uint32_t)((int (*)(void *, void *))0xFF34310Cu)((void *)h, (void *)job);
            x5d_inner = 0;
            for (int k = 0; k < 8; k++) job[k] = sv[k];
            if (x5d_r != 0u) break;
            while ((uint32_t)get_us_clock() - tk < 3000u) { if ((MEM(X5K_E0) & 1u) || MEM(X5K_E8) != a0) { st = 1; x5k_lat = (uint32_t)get_us_clock() - tk; break; } }
            if (!st) { if (!x5k_rty) { att++; break; } }   /* without a verified detector: 1 kick, success = R done */
        }
        
        if (st) { if (x5k_lat > x5k_latmax) x5k_latmax = x5k_lat; }
        x5k_pend = 0;
    }
}
static void x5k_need(void) { if (!x5k_sem) { x5k_sem = create_named_semaphore("lvfix_x5k", 0); if (x5k_sem) task_create("lvfix_x5k", 0x17, 0x800, x5k_task, 0); } }
extern int __attribute__((weak)) crop_x5_cm(int m);
extern volatile int __attribute__((weak)) crop_a1_hold, crop_a1_live;   /* crop_rec requests a1 stop / lvfix reports a1 running */
extern volatile int __attribute__((weak)) crop_x5_a1rec;
extern volatile int __attribute__((weak)) crop_x5_8024, crop_x5_a1win;   /* lever B, test y1 of the window (crop_rec) */   /* window writes once per engio_write hook (crop_rec) */
extern int GetBatteryLevel(void);
extern volatile int __attribute__((weak)) crop_zm, crop_zm_req, crop_zm_n, crop_zm_t, crop_nb_n, crop_zm_done, crop_zm_xreq, crop_zm_xn, crop_zm_xt;   /* zoom mode, menu without bounce (crop_rec) */   /* hiding of the Canon zoom indicator in 1x1 (crop_rec) */   /* window X5C1 in x10, counter of hooks with the set suppressed (crop_rec) */
/* a1_fast + WINDOW STOP->START.
 * Measured in a1: SSTOP 0.19 -> LATCH 4.45 -> SSTART 4.70 ms (live 0.09 / 2.95 / 3.03), VD 3.89 => DeadLine => ctx+0x3C
 * => frozen output. Lever a1_fast (runtime .data, default 0, tester only) = moves OUR non-essential work out of the
 * Stop->Start window:
 *  F1 e38 (HP timer 5 kHz; in a1 SV_NO_CH4AB only counts ser_ch4_seen) OFF
 *  | F2 diagnostic MMIO reads (e7_regs/e7_block, ch13/14/RD/Shrek int, MEMNAVI, e32) OFF
 *  | F3 in TB the copy of Shrek block A->B + pad B OFF (TB: IN-B is not started, output A <- input A)
 *  | F4 e12 (engio + e12_list) from the 4th frame OFF (e2_hookA rewrites the whole mapped TB set at latch;
 *    measured in player x1/1x3: e12 subst 1 per session). */
static volatile uint32_t __attribute__((used, section(".data"))) a1_fast = 0;
#define A1F() (x5a1_on || og2_on)   /* also open gate preview (TB, live RAW): no e38/e7/e32 diagnostics, e12 from 4th frame; F1-F4 always in a1; a1_fast only logged */
/* RAW ch4 in a1: per-frame measurement + lever V1.
 * Measured: ch4 writes 19.75 us/row even during RD (RD does not slow it), end of data t_e 41.1-41.3 ms after STOP (= RO); the frame stream
 * starts at t_s = VD - 0.135 ms (3.7-3.9 ms after STOP). Live: ML slurp (prearm ch4) 3.0-3.6 ms < t_s => ch4 complete. a1: slurp
 * 3.5-4.0 ms + the wait of 150 us and abort => prearm AFTER t_s => the new transfer starts in the middle of the stream (k rows + rem B)
 * => the frame is shifted (k odd => Bayer => purple; rem % 14 => mosaic) and at STOP exactly that much is missing => ch4 "running" =>
 * the wait-and-abort is late again => CHAIN (same mechanism as in 1x3 REC).
 * Lever V1 (runtime .data, default 0, a1 tester steps only): at STOP x5 in a1, if ch4 runs (the rest will not come: the stream ended
 * ~0.3-0.5 ms before STOP, measured), AbortEDmac(4) AT ONCE, no waiting in the window => ch4 is idle in the slurp => no wait => ML
 * prearms at once (~3.6 ms < t_s) => the next frame is complete.
 * Measurement (passive, with x5a1_on): at STOP is ch4 running? + offset => missing bytes sf (0 = complete) + entry/exit times of the
 * slurp that armed that transfer. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_v1 = 0;
/* a1 measured 0.65x darker = RAW tap C0F37014 0x10 (CCD) is BEFORE the digital gain of prepro (SHAD_GAIN C0F08030 x C0F37AE4..)
 * (ML raw.c, ROM FF494248); the live develop has it. In slr_hook (after ML writes 0x10 in raw_lv_vsync, before ch4 is armed)
 * write a1_tap (a1a: 0x12 = tap after the gain, like ML lv_raw_gain); only x5a1_on, never RECORDING; ML restores 0x10 every vsync. */
/* Tap 0x12 stream = prepro area 3744x1380 px counted 1D (9 041 760 B; ch4 floor 128 B = 9 041 664, measured) => RAW rows >= 1509
 * stay frozen in a1. Lever a1_p = area 37A70/37B8C/37AD0 (carriers: init list FF95F6E4; the STOP list FF95FD6C resets their units
 * 37A60/37B7C every frame, START FF95FD04 starts them => a write at the STOP list applies from the next frame) -- 0x06C403A7 =
 * 3744 x 1733 (max without ch4 overflow: 1734 => 11 361 168 B > 11 360 832).
 * Written like Canon EngDrvOut (MMIO + shadow) only when x5a1_on, IN-A from port 2 (3801C 0x22), !REC, !fx_pwr_ev; the first STOP
 * list without the condition restores the saved native values.
 * a1_tap = value of tap C0F37014 in a1 (0 = original; 0x10 CCD, 0x12 DEFCORRE, 0x04 SHADE, 0x08 HIVSHD -- SetRawType FF33B07C).
 * Both default 0, tester only. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_tap = 0;
static volatile uint32_t __attribute__((used, section(".data"))) a1_p = 0;
static volatile uint32_t a1p_on = 0, a1p_bad = 0, a1p_pre[3];   /* readback separately at the 1st write (pon) and at restore (prst): the post value was overwritten by the restore */
static const uint32_t a1p_reg[3] = { 0xC0F37A70u, 0xC0F37B8Cu, 0xC0F37AD0u };
static inline void a1p_w(uint32_t r, uint32_t v) { uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u); *(volatile uint32_t *)r = v; if (sb) *(volatile uint32_t *)((r & 0x3FFFFu) | sb) = v; }
/* H (measured: P alone has no effect, ch4 short also with taps 0x04/0x08 => the common carrier of the height = HIV):
 * HIV x5 = 08184 (V-1 = 0x563, init list only) + V-table ch 0x18 (desc RAM 0x329D8 xb 8 / yb 0x563 = 1380 x 8 B, SetEDmac every frame
 * AFTER the START list).
 * Set for 1733 rows, a1 only: P + 08184 0x6C4 (MMIO + shadow at the STOP list) + copy of the descriptor yb 0x6C4 and our own table
 * 1733 x 8 B (sed hook, key desc 0x329D8).
 * Measured: 08184 > rows of ch 0x18 => HIV starves => the whole stream stops => the sed hook substitutes ONLY with shadow 08184 == 0x6C4
 * (never 08184 != yb).
 * a1_h 0 off; 1 = I+M (rows 0..1379 copy of Canon, then mirror 2*1379 - r); 2 = I+R (then rows 1378/1379 by parity). Default 0,
 * tester only; P is written only with H. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_h = 0;
#define A1H_N0   1380u
#define A1H_N    1733u
#define A1H_N35  1700u   /* 3.5K: stream 0x12 3744 x 1700 = 11 138 400 B (89 rows before the end of RAW). Measured with 1789 rows (margin ~2 rows
                          * to HEAD3 0x700): in every 2nd frame the stream was still running at STOP x5 (~30-38 rows missing) => V1 abort
                          * in the middle of the stream => the rest at the start of the next frame => shift (noise / rolled image with a
                          * purple part); 1700 rows => stream ends ~1.9 ms before STOP; rows 1700..1789 are not refreshed in a1 (the LCD
                          * crop ends at row 1670, REC does not use a1). */
#define A1H_NUHD 1705u   /* UHD 1905: stream 0x12 = whole RAW 7000 x 1596 = 11 172 000 B / 6552 (like 3.3K, n = RAW, measured) */
#define A1H_N3K  1709u   /* 3K 1.60 1545: 5656 x 1980 / 6552 (1700 would leave RAW rows >= 1969 not refreshed in a1) */
#define A1H_N4K  1784u   /* 4K (2025/2029/2027): 7448 x 1570 / 6552 (RAW not shifted, like OB50 UHD/3K; OB 58 66 units past data) => P 0x06F703A7, 08184 0x6F7 */
#define A1H_NMAX 1789u   /* alloc size / upper bound of n = max(3.3K 1733, 3.5K 1789); not A1H_N35 (1700): a1h_prep(1733) would fail => 3.3K without P+H */
static volatile uint32_t a1h_n = A1H_N;   /* rows of our own V-table / HIV (1733 3.3K, 3.5K A1H_N35 = 1700); changed only by a1h_prep (a1h_on 0) */
#define A1H_DESC 0x000329D8u   /* desc of V-table ch 0x18 (ROM literal FF494960); H1st/H2nd use 0x329AC => untouched */
static volatile uint32_t a1h_on = 0, a1h_notab = 0, a1h_vsub = 0;
static volatile uint32_t a1h_src = 0, a1h_csrc = 0, a1h_tab = 0, a1h_mode = 0, a1h_pre84 = 0;
static volatile uint32_t a1h_curad = 0, a1h_e1733 = 0, a1h_e1380 = 0, a1h_eoth = 0;
static uint32_t a1h_desc[11];
static void *a1h_mem = 0;
/* a1_p1s = window P1 (crop_x5_hy1 0 => y1 30) and e2_arm only in the hook of the x5 STOP list (crop_rec hook 0xFF290F98 then writes
 * the window in the next lists of the SAME STOP->START window); the 1st latch checks shadow 383D4 (y1 30, else waits a frame = wmiss);
 * end: window back in e2_finish (hook). a1_nore = end of a1 without Pause/Resume. Tester only. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_p1s = 0, a1_nore = 0;
/* a1 automation in preset "3.3K full 16:9" (a1a_*, engine code a1e_*). A1A_SETTLE = ms of LV quiet before the a1 start. */
#define A1A_SETTLE 400u
/* After the player returns to 1x1, RAW video is enabled only in the target 1x1, so until then ML raw_info.buffer differs from the live
 * Canon buffer and the start check fails (a1e_begin -2, raw gate 0). WAIT therefore does not count quiet until
 * this member of the g_raw gate is valid (bit 0x10000 in the WAIT block). Quiet is counted from LV x5 IN PARALLEL with the RAW
 * preparation; RAW only gates the start (after settle wait for a1a_rawok, quiet is not reset) => start = max(settle, RAW). */
/* 1 = a PLAY press taken by lvplay (lvplay_takes_play: player start / cancel, under the Loading cover) does not stop a1:
 * Canon does not end LV for it and the player attaches to the running a1. 0 = stop a1 on every PLAY. */
static const uint32_t a1k_play = 1;
static volatile uint32_t a1a_sset = 1000;   /* settle time used for the last start (log line A1 ON) */
static volatile uint32_t a1k_pn = 0;   /* PLAY taken over by lvplay without stopping a1 */
extern int __attribute__((weak)) lvplay_takes_play(void);
#define A1A_OFF 0u
#define A1A_WAIT 1u
#define A1A_ON 2u
#define A1A_STOP 3u
#define A1A_FAULT 4u
static volatile uint32_t a1a_st = 0, a1a_kreq = 0, a1a_tk = 0, a1a_why = 0, a1a_non = 0, a1a_nstop = 0, a1a_nkill = 0, a1a_nrec = 0;
static volatile uint32_t a1a_s8180n = 0;   /* a1a_kreq/tk/kkey: set by lvfix_keypress (flags only) */
static volatile uint32_t a1s_req = 0, a1s_ok = 0, a1s_wmiss = 0, a1s_rb0 = 0, a1s_rb1 = 0, a1s_end = 0, a1s_tarm = 0, a1s_dl = 0;
static volatile uint32_t e2_rdab = 0, a1_late = 0, a1_latemax = 0;   /* RD still running at STOP (abort) / latch > 3.5 ms after the x5 STOP */
/* Latch / slurp maxima of a1 (O4L log line). Reading RD only every k-th frame does not work: k = 2 freezes a frame,
 * k = 3 ghosts (measured). */
static volatile uint32_t r4a_latmax = 0, r4a_slmax = 0;
/* a0_*: alternative input path for the preview during REC: RD a1 on READ CONN 0 + UNPACK24 unpacker 08070
 * (08BB8 1, 08074 0x20, 08260 0, 08BC0 1) instead of conn 1 + DSUNPACK 08060 (conn 1 = lossless TTL during REC).
 * The choice is latched once per frame in e2_hookA (a0_fb). The A/B session switching was removed; a0_b is always 0. */
static volatile uint32_t a0_b = 0, a0_fb = 0, a0_used = 0, a0_rdmin = 0xFFFFFFFFu, a0_rdmax = 0;
/* a0_37070: Canon's UNPACK24 path also sets crossbar 37070[29:24] = 0x0E (memory input, ROM constant 0xFF9505E4);
 * DSUNPACK uses 37074[13:8] = 0x0E. Without it the UNPACK24 data is read (RD 240/240) but nothing reaches Shrek (measured). */
static volatile uint32_t a0_37070 = 0, a0_70w = 0, a0_70sv = 0;
/* a0_78*: with the crossbar set, the image was shifted by a constant ~372 RAW px (wrapping into the next row, magenta; measured).
 * UNPACK24 register quartet in ROM: {08074 mode, 08078 ?, 08260, 08BC0} (DSUNPACK: {08064, 08068, 08274, 08BA8}). EEKO never
 * writes 08078 (init FF722374 sets 0), so 08078 is presumably nonzero in HW => this variant writes 08078 = 0. */
static volatile uint32_t a0_78sv = 0, a0_78 = 0, a0_78w = 0;
/* The shift then rolled over time (99/250/42/47 LCD px; 08078 = 0 did not help): presumably a remainder in the UNPACK24 output
 * carries into the next frame (DSUNPACK is cleared by reset 37270 + 08060 at STOP). Did not help either: Canon's stop list
 * FFA203A4 (08BC0 0, 08BB8 0, 37070 LV) before stopping 08070 at STOP, or RD only to the end of the IN-A window
 * (y2 + 3 rows instead of y2 + 35). */
/* a0_b8*: the B phase starts clean (same as A), then the shift accumulates by ~1-3 px per frame (measured). Variants: UNPACK24
 * idle at STOP like path A (08074 0, C0F05020 0), or the full Canon "open" from EEKO FUN_01e13a72 case 0: 08654 1, 08DB8 1,
 * 08580 |= 0x11 (08214/08DB0 are already 0); the saved values are restored afterwards. */
static volatile uint32_t a0_b8sv = 0, a0_580 = 0, a0_654 = 0, a0_db8 = 0, a0_b8w = 0;
/* a0_s3: path B (UNPACK24 -> IN-A) jumps randomly every frame (measured). In ROM Canon never feeds UNPACK24 into IN-A, always
 * into IN-B, with the start order receiver -> 08BB8 -> 08070 -> RD. Variant: the exact Canon set for a whole a1 session
 * (ser_fl without SV_TB = non-TB branch of PLAY: copy of block A->B, pad B, 3881C 0x22 / 38120 2 / 38018 1, p2 0x40002)
 * plus the IN-B input taken from EEKO emulation of core 01E1377C (Half 3424x473 -> 2076x408). */
static volatile uint32_t a0_s3 = 0;
static uint32_t x5a1_y1 = 0, x5a1_y2 = 0, x5a1_rawb = 0, x5a1_c4full = 0;   /* full ch4 transfer = xb x (yb + 1) */

static inline void a1h_endnote(void)   /* end of the V-table of the frame that just ended (ch 0x18 address vs its table); 1 MMIO read; Canon aborts ch 0x18 only in StopPreproPath after the STOP list (FF494A04) */
{
    uint32_t b = a1h_curad & 0x1FFFFFFFu; a1h_curad = 0;
    if (!b) return;
    uint32_t a = MEM(0xC0F26808u) & 0x1FFFFFFFu, o = a - b;
    
    if (o == a1h_n * 8u) a1h_e1733++; else if (o == A1H_N0 * 8u) a1h_e1380++; else { a1h_eoth++; }   /* e1733 = end of the whole table (a1h_n) */
}
static void a1p_ph(uint32_t nx)   /* P (+ H): area 37A70/37B8C/37AD0 and HIV 08184; armed only from native values, restores the saved ones */
{
    uint32_t want = (a1_p && nx && !RECORDING && !r5_rm) ? 1u : 0u;   /* REC RAW mode (PREPARING..STOPPED) => native */
    if (want && a1_h && !(a1h_tab && a1h_mode == a1_h)) { a1h_notab++; want = 0u; }   /* H without a table = incoherent set => no P either */
    if (want) {
        if (!a1p_on) {
            for (int k = 0; k < 3; k++) a1p_pre[k] = (uint32_t)shamem_read(a1p_reg[k]);
            if (a1p_pre[0] != 0x056303A7u || a1p_pre[1] != 0x056303A7u || a1p_pre[2] != 0x056303A7u) { a1p_bad++; return; }   /* only from native values */
            if (a1_h) { a1h_pre84 = (uint32_t)shamem_read(0xC0F08184u); if (a1h_pre84 != 0x563u) { return; } }   /* H only from native 1380 rows */
        }
        for (int k = 0; k < 3; k++) a1p_w(a1p_reg[k], a1_p);
        if (a1_h) { a1p_w(0xC0F08184u, a1h_n - 1u); a1h_on = 1; }   /* 0x6C4 / 0x6FC */
        a1p_on = 1; 
    } else if (a1p_on) {
        for (int k = 0; k < 3; k++) a1p_w(a1p_reg[k], a1p_pre[k]);
        if (a1h_on) { a1p_w(0xC0F08184u, 0x563u); a1h_on = 0; }   /* => sed hook stops substituting => Canon 1380 rows */
        a1p_on = 0; 
    }
}
static void a1p_stop(int nx)   /* from sw_stop_wait at the x5 STOP list (x5a1_stop), synchronously in the engio hook; nx = next frame is a1 (HW path state) */
{
    if (fx_pwr_ev) return;   /* nothing after the power switch (the init list at the next LV start restores native values) */
    /* Do not gate on the shadow of 3801C: a1 switches it through hw_w (MMIO only), so its shadow stays 0x21 during a1
     * (measured 17/17) and P would never be written. */
    a1h_endnote();   /* also in live / native steps (x5a1_stop): reference 1380 */
    a1p_ph(nx ? 1u : 0u);
}
static void __attribute__((noinline)) a1h_sed(uint32_t *regs)   /* from sed_hook: only the ch 0x18 V-table (desc 0x329D8, flag 0x40000000); lvfix_on is 0 in 3.3K => outside sed_hook_b */
{
    if (regs[0] != 0x18u || regs[2] != A1H_DESC || regs[3] != 0x40000000u) return;
    
    uint32_t sa = regs[1] & ~0x40000000u;
    if (!a1h_on) { a1h_src = sa; a1h_curad = sa; return; }                                                       /* passive: last Canon V-table */
    if (!a1h_tab || (uint32_t)shamem_read(0xC0F08184u) != a1h_n - 1u) { a1h_curad = sa; return; }      /* coherence 08184 == yb, otherwise Canon */
    regs[1] = a1h_tab | 0x40000000u; regs[2] = (uint32_t)&a1h_desc[0]; a1h_vsub++; a1h_curad = a1h_tab;
}
volatile uint32_t lvfix_hf5[2];   /* x5 Hivshd H Flat: [0] tables seen [1] replaced (lvtest REC line, rule 14) */
extern volatile uint32_t __attribute__((weak)) crop_ad0_n[3];
/* G8: the develop limit (~2037 px) is the core input and there is no HW scaler before it => horizontal selection in our reading
 * EDMAC: of every 16 RAW px keep 8 (8 px = 14 B = smallest even unit of the 14-bit packing => Bayer phase unchanged), pad each
 * row with filler (the first 2996 B of the next row) to 5992 B => IN-A 3424 px and read volume unchanged; the develop window
 * selects the image. Descriptor: xn 214, xa 14, off2a = off2b = 14, ya = yb = 0, xb 2996, off3 -2996 (+ (step-1)*5992),
 * yn = rows - 1, off1a = off1b = 0. Default 0, tester steps only; readback 0x0C/10/14/1C/24/28. */
static volatile uint32_t __attribute__((used, section(".data"))) a1_g8 = 0;
/* x5a1_rdw 1 = RD of y2 + 3 + 32 rows (window end + dHW + flush) instead of IN-A input + 32 (1412): V624 697, V608 681
 * => RD with G8 ~21 ms. a1a sets it to 1. */
static volatile uint32_t __attribute__((used, section(".data"))) x5a1_rdw = 0;
/* x5_a1sw 1 = for the a1 step move the window to the top (crop_x5_hy1 0 => y1 30) at runtime before the a1 gate, back to the
 * live x5_hy1 after a1 (before Pause/Resume), like Canon's x5 zoom pan (position changes at runtime, size and set do not).
 * Live y1 30 gives SMO FIFO errors, y1 714 is OK (measured). Default 0, tester only. */
static volatile uint32_t __attribute__((used, section(".data"))) x5_a1sw = 0;
#define V1_N 400u
typedef struct { uint32_t f; uint16_t tin, tout; } v1_e;   /* f: b0..23 sf B (0xFFFFFF = other state) | b24 ch4 running at STOP | b25 abort V1 | b26 slurp: ch4 was running | b27 slurp: re-arm abort | b28 slurp seen */
static v1_e v1_a[V1_N];
static volatile uint32_t v1_cnt[3];   /* ch4 at STOP: full / short by 6336 (P+H) / other, over the whole step */
static volatile uint32_t cz8_tstop = 0, cz8_n = 0, cz8_run = 0; static volatile int32_t cz8_so[16];   /* cz8: time of the x5 STOP (always), ch4 - base at STOP (always, native too) */
/* cz9: passive per-frame timeline in us since the x5 STOP: SSLT stop, latch (C0F380F0 = 0), SSLT start (C0F42000 = 1),
 * end of e2_hook_in, RD start, ML slurp; plus ch4 - base at STOP. 16 frames, printed in the CZ5 log line. Only get_us_clock
 * and RAM writes. The ML slurp comes ~3.0-3.4 ms after STOP, so the frame misses its start (measured). */
typedef struct { uint16_t ss, la, st, eo, rd, sl; int32_t c4; } cz9_t;
static cz9_t cz9_r[16];
#define CZ9_EV(f) do { if (cz8_tstop) { uint32_t _d = (uint32_t)get_us_clock() - cz8_tstop; cz9_t *_e = &cz9_r[cz8_n & 15u]; if (!_e->f) _e->f = (uint16_t)(_d > 65535u ? 65535u : (_d ? _d : 1u)); } } while (0)
static volatile int32_t v1_so[16]; static volatile uint32_t v1_son = 0, v1_srun = 0;   /* ch4 - RAW base at the x5 STOP (last 16 a1 frames) + running bits (CZ5 log line) */
static volatile uint32_t v1_n = 0, v1_ts = 0, v1_full4 = 0, v1_rb = 0, v1_abmax = 0, v1_pin = 0xFFFFu, v1_pout = 0xFFFFu, v1_pfl = 0, v1_sfh = 6336u;   /* v1_sfh = expected short ch4 with P+H */
static void v1_reset(uint32_t full, uint32_t rb)   /* only from the tester task, BEFORE x5a1_on */
{
    v1_n = 0; v1_ts = 0; v1_abmax = 0; v1_pin = 0xFFFFu; v1_pout = 0xFFFFu; v1_pfl = 0; v1_full4 = full; v1_rb = rb & 0x1FFFFFFFu; 
    v1_sfh = (full > 6552u * a1h_n) ? full - ((6552u * a1h_n) & ~127u) : 0u;   /* stream 0x12 = area 3744 px (6552 B) x a1h_n, ch4 reports floor128 => 3.3K 6336, 3.5K 6608 */
}
static void v1_stop(void)   /* from sw_stop_wait (x5 STOP list) only with x5a1_on && !fx_pwr_ev: 2 MMIO reads + get_us_clock; AbortEDmac only with a1_v1 and only while ch4 runs */
{
    uint32_t t = (uint32_t)get_us_clock(), run = MEM(0xC0F04400u) & 1u, a = MEM(0xC0F04408u) & 0x1FFFFFFFu, full = v1_full4, rb = (r2_act && r2_tgt) ? r2_fs : v1_rb, sf = 0xFFFFFFu;   /* base = ch4 target */
    if (full && rb && a >= rb && a - rb <= full) { uint32_t o = a - rb; if (!run && o == full) sf = 0; else if (run && o < full) sf = full - o; }
    { uint32_t k = v1_son++ & 15u; v1_so[k] = (int32_t)(a - rb); if (run) v1_srun |= 1u << k; else v1_srun &= ~(1u << k); }   /* CZ5 */   /* missing bytes of frame N at the RD start of frame N (e2_hook); last "other" offset */
    if (!sf) v1_cnt[0]++; else if (sf == v1_sfh) v1_cnt[1]++; else v1_cnt[2]++;   /* full / short by v1_sfh (6336 / 6608) / other */
    uint32_t fl = (sf & 0xFFFFFFu) | (run << 24) | v1_pfl, i = v1_n;
    if (a1_v1 && run && (RECORDING || r5_rm)) r5_v1++;
    if (a1_v1 && run && !RECORDING && !r5_rm) { uint32_t ta = (uint32_t)get_us_clock(); AbortEDmac(4u); uint32_t d = (uint32_t)get_us_clock() - ta; if (d > v1_abmax) v1_abmax = d; fl |= 1u << 25; }
    if (i < V1_N) { v1_a[i].f = fl; v1_a[i].tin = (uint16_t)(v1_pin > 0xFFFFu ? 0xFFFFu : v1_pin); v1_a[i].tout = (uint16_t)(v1_pout > 0xFFFFu ? 0xFFFFu : v1_pout); }
    v1_n = i + 1u; v1_pin = 0xFFFFu; v1_pout = 0xFFFFu; v1_pfl = 0; v1_ts = t;
    if (r2_act && r2_wr) { r2_done = r2_tgt & 1u; r2_ok |= 1u << r2_done; }   /* ch4 has written frame N into the target of the last slurp => RD reads it */
    r2_wr = 0;
}
#define V1_OUT(b) do { if (x5a1_on && v1_ts) { v1_pout = (uint32_t)get_us_clock() - v1_ts; v1_pfl |= (b); } } while (0)
static volatile uint32_t a1f_e12skip = 0;
void display_on(void);   /* ML core (otherwise declared only further below) */
typedef struct { uint32_t n, ms, al, c3c, run13, run14, st13, st14, o13, o14, lf, l13, l14, f[4], p13[4], c13[4], p14[4], c14[4]; } x5q_t;
static uint32_t x5r_ptr(uint32_t s)   /* *(*(s+8)+0x14) with a pointer check (RAM or ROM) */
{
    uint32_t q = MEM(s + 8u);
    return (q >= 0x1000u && (q < 0x20000000u || q >= 0xFF000000u) && !(q & 3u)) ? MEM(q + 0x14u) : 0u;
}
/* X5W: slurp re-arm abort (slr_hook) also for x5 (switch slw_x5) + RAW integrity + vertical geometry.
 * The "garbage" in the x5 RAW buffer is valid 14-bit RAW shifted by a few bytes: ML edmac_raw_slurp re-arms the LIVE ch4 every
 * vsync and the abort was only done in 1x3 (measured + ROM).
 * Integrity without copies: 10x/s the 8 px OB border (px 32..39) on 4 rows read directly from uncached RAM => packing shift
 * s in {0,2,..,12} B (all 8 px = black 2047 +- 400); plus a 64 B checksum (row 600, px 1000) = RAW liveness. slr_hook counters
 * (slr_n, slw_busy, slw_ab, slw_to, slw_max) per step window.
 * Geometry (2048, slw_x5 1): strips from the same frame (ply_hook): RAW rows 0..1399 x 336 B (px 992..1183) and L0 stream A
 * 784 rows x 392 B (bytes 224..615 = values 128..351 <-> RAW px 996..1442; L0 column 0 = RAW px 740), in pieces <= 120 kB
 * (fio_malloc of 2.4 MB returns NULL). L0 pitch for 2048 = 4880 B (measured). */
static volatile uint32_t slr_n, slw_busy, slw_ab, slw_to, slw_max;   /* tentative declaration; defined at slr_hook */
static volatile int slw_x5;
#define X5W_NR 4
typedef struct { uint32_t n, smp, al, mis, unk, chg, run4, sh[7], mr[X5W_NR]; } x5w_st;
static void a1a_tick(uint32_t now);   /* a1 state machine (defined with the a1e_* engine) */
static void a1c_tick(uint32_t now);   /* black cover of the live phase until a1 starts (defined after a1a_tick) */
static volatile int ky_st;   /* a cover episode of the service is running (defined in lvfix_kryt.inc) */
/* Global Draw ON = our HW preview + ML overlays. mlv_lite asks lvfix_native_preview() (Framing gate, auto-kill of GD during REC,
 * not Frozen LV) and lvfix_gd_rect() (recorded area on the LCD => ML default cropmarks + mirror 0x80 => zebras / peaking /
 * false color only inside the image). No effect with GD OFF. Switches: gd1_on 0 = mlv_lite Framing only, gd1_rect 0 = ML
 * rectangle from Canon geometry, gd1_msk 0 = lvfix 1x3 masks / lines even with GD. */
static const uint32_t gd1_on = 1, gd1_rect = 1, gd1_msk = 1;
static volatile uint32_t gd1_q = 0, gd1_nat = 0, gd1_why = 0, gd1_rq = 0, gd1_rok = 0, gd1_lx = 0, gd1_ly = 0, gd1_lw = 0, gd1_lh = 0;
extern volatile int kib_pwr_off __attribute__((weak));              /* defined in the ML core (falsecolor.c) */
volatile int lvfix_a1cover = 0;   /* cover active => lvplay / bs_end do not clear the BMP to transparent (lvplay: weak extern) */
volatile int lvfix_nobnc = 0;   /* set by lvplay (weak) before stream_end when a playback phase or a restart into a non-1x3 mode follows => ser_var_end without lv_bounce (ser_var_end clears it) */
volatile uint32_t lvfix_ctl_n = 0;   /* crop_rec (weak): copy of ctl_loops - handshake "ctl_task has processed the new crop_lv_target" instead of a fixed 300 ms before the restart */
static uint32_t fx298_nbn = 0;   /* count of stream_end without bounce */
static const uint32_t a1c_on = 1;   /* 1 = black cover of the live phase until a1 starts (a1c_tick) */
static uint32_t a1c_t0 = 0, a1c_cap = 0, a1c_n = 0, a1c_rd = 0, a1c_last = 0, a1c_ncap = 0;   /* episode, cap, counters, duration of the last cover */
/* ZC1: zoom transition in 1x1 (magnifier full frame -> 5x, 10x -> full frame, half-shutter 10x). Measured FX783: the image froze and broke up
 * before the reconfiguration (a1 stops, crop_rec releases our set while LV still runs; the FX179 black of the LCD read did not trigger in
 * set 1643, 0 frames); FX784: a plain black BMP cover was repainted 3-6x per transition (Canon redraws the BMP on a zoom change) => gaps.
 * The request is deferred: the key hook / hz_step only sets flags, kryt_tick (rl_task) starts the KRYT2 cover KE_ZOOM (palette isolation,
 * Canon gate closed, GD OFF, no text) and only then hands the request to crop_rec (and stops a1). The cover lifts on LV_COMPOSED of the
 * target (native zoom: ds 5/10 stable + live; full frame: a1 live), only after crop_rec finished. zc_pend: 1 = 5x, 2 = 10x, 3 = 10x -> full,
 * 4 = native 5x -> full (HZ5 half-shutter 5x released). */
static volatile uint32_t zc_pend = 0, zc_t0 = 0, zc_td = 0, zc_kind = 0, zc_n = 0, zc_cov = 0, zc_tend = 0;
static inline void zc_req(uint32_t k) { a1t_zb = 1; a1t_zb_t0 = (uint32_t)get_ms_clock(); zc_t0 = a1t_zb_t0; zc_pend = k; }   /* flags only (key hook) */
static void a1_ticks(void)   /* from rl_task (m0_tick): product ticks */
{
    a1a_tick((uint32_t)get_ms_clock());   /* a1 state machine */
    a1c_tick((uint32_t)get_ms_clock());   /* black cover until a1 starts */
    DIAG_EV(LVFIX_EV_GD1, (uint32_t)get_ms_clock());   /* debug kit only */
    DIAG_EV(LVFIX_EV_KIBOV, (uint32_t)get_ms_clock());   /* debug kit only */
    DIAG_EV(LVFIX_EV_OB, (uint32_t)get_ms_clock());   /* debug kit only */
    DIAG_EV(LVFIX_EV_FX297, (uint32_t)get_ms_clock());   /* debug kit only */
    DIAG_EV(LVFIX_EV_X5SESS, (uint32_t)get_ms_clock());   /* debug kit only */
}
/* X5H on HDMI in x5 (mi 3050000 = (5,0)): the X5H canvas was set up (C0F04008 0x0B3CF6D4) but stalled (measured). Presumably
 * Canon's histogram window {0,0,1620,1080} lies outside the X5H canvas and the rl_task tick corrects it too late (race). So it is
 * corrected here, synchronously in the develop job hook FF34310C (after Canon writes the window in ssdevInit, before the window
 * is copied into the frame message): RAM ctx MEM(0x2D30C)+0xA0 only, order h -> w -> y0 -> x0 (every intermediate state stays
 * inside; emulated 56/56). Armed only for X5H on HDMI (x5hb_H != 0, set by x5_te2_tick), EEKO row (5,0). No waiting, no MMIO. */
static volatile uint32_t x5hb_W = 0, x5hb_H = 0, x5hb_y1 = 0, x5hb_jn = 0, x5hb_fix = 0, x5hb_pre = 0;
static void x5hb_job(void)
{
    const uint32_t H = x5hb_H;
    if (!H) return;
    if (*(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u) != 5u || *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u) != 0u) return;
    const uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c >= 0x20000000u || (c & 3u)) return;
    volatile uint32_t *hw = (volatile uint32_t *)(c + 0xA0u);
    x5hb_jn++;
    if (hw[0] + hw[2] > x5hb_W || hw[1] + hw[3] > H) {
        x5hb_pre = (hw[2] << 16) | (hw[3] & 0xFFFFu);
        const int o = cli(); hw[3] = x5hb_y1; hw[2] = 720u; hw[1] = 0u; hw[0] = 0u; sei(o);
        x5hb_fix++;
    }
}
static void x5_job_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    const x5w_t *e = x5w_find(x5_act());
    uint32_t *job = (uint32_t *)regs[1];
    if (x5d_inner) return;   /* our own 2nd start (right half): do not shift anything */
    x5j_all++;   /* Canon develop jobs (tester fps) */
    { int vb = (e && e->tile >= 12u) ? 1 : 0;   /* matrix only in V0b, otherwise restore ROM */
      if (vb || x5d_inst != x5d_uninst) x5d_install(vb);
      if (vb) { if (e->w != x5d_mode) { x5d_mode = e->w; x5d_js = 0; x5d_shot = 0; x5d_trk = 0; x5d_tl_n = 0; }   /* new activation */
                if (x5d_trk) { x5d_ev(8u, MEM(X5D_EK + 0x38u)); x5d_trk--; }
                if (x5d_pass) { x5d_hang++; }
                x5d_pass = 0; x5d_job = job; x5d_h = regs[0]; x5d_t0 = (uint32_t)get_us_clock(); x5d_js++;
                return; } }
    if (e && e->at) { if (e->at == 1u && !a1t_mode && x5_cur_t <= 1u && a1t_en && x5cp_alive) x5cp_kick(); return; }   /* O4 (at 2) copies from e2_hook_in */   /* late copy only in mode 0 */   /* job unchanged; develop k-1 done => copy the unwritten half into buffer k */
    if (e && e->tile == 10u) return;   /* single-job left tile: job unchanged (reads the left 1984 px of the full pyramid) */
    if (e && e->tile >= 6u && e->tile <= 9u) { if (e->tile == 6u) x5_fc++; if (e->tile == 9u) x5cp_kick(); return; }   /* alternation clock (1 develop job = 1 frame); job unchanged */
    if (!e || !e->tile || e->tile == 5u || (uint32_t)job < 0x1000u || ((uint32_t)job & 3u)) return;   /* tile 5 = window, job unchanged */
    x5j_n++;
    for (int k = 0; k < 7; k++) if (x5j_off[k] && job[k] == x5j_wr[k]) { job[k] = x5j_org[k]; x5j_undo++; }   /* job not refreshed => restore */
    int right = (e->tile == 1 || e->tile == 4 || e->tile == 11) ? 1 : (e->tile == 3) ? 0 : (((job[0] & 0x0FFFFFFFu) >= 0x10000000u) ? 1 : 0);
    for (int k = 0; k < 7; k++) {
        if (!x5j_off[k] || (e->tile == 4 && k != 6) || (e->tile == 11 && k == 6)) continue;   /* tile 4 = output only (k 6); tile 11 = output via AW, not job+0x18 */
        if (right) { x5j_org[k] = job[k]; job[k] = x5j_org[k] + x5j_off[k]; x5j_wr[k] = job[k]; }
        else x5j_wr[k] = 0xFFFFFFFFu;
    }
    if (right) x5j_r++; else x5j_l++;
    x5j_j0 = job[0]; x5j_j6 = job[6];
    if (regs[0] >= 0x1000u && !(regs[0] & 3u)) x5j_h85 = MEM(regs[0] + 0x85u * 4u);
}
static void rt_ppr_job(uint32_t *job);   /* REC test lever PPR (at is13_cache) */
static void x5_job_hook_w(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; x5hb_job(); rt_ppr_job((uint32_t *)regs[1]); x5_job_hook(regs, stack, pc); }   /* fix the histogram window (x5hb_job) before the original hook */

static volatile int      sslt_ret     = -1;

#define ENGIO_HOOK_ADDR 0xFF290C80
#define ENGIO_HOOK_ORIG 0xE5801000       /* str r1,[r0,#0x0] */


static volatile int      engio_ret  = -1;
static volatile uint32_t prod_seen = 0;


 

 






 


 



/* EngDrvOuts block-write hook (EDO_HOOK_ADDR). The EDMAC descriptor registers read back as zeros from the CPU (write-only);
 * EngDrvOuts gets the source word buffer in regs[1] (e.g. 8 words for C0F0490C). */


#define EDO_HOOK_ADDR 0xFF290DA4
#define EDO_HOOK_ORIG 0xE92D47FC

static volatile int      edo_ret  = -1;
static volatile uint32_t edo_hits = 0;





/* LESRSZ instance 1 (octet C0F11548..C0F11564, ratio 637/640 -> 637/1170) is not substituted here: its block write
 * does not go through EngDrvOuts (measured 0 hits on that octet while the EngDrvOuts hook had 16243 hits),
 * so a substitution in that hook would be a no-op. Do not add one until the real writer is known. */

static void edo_fast(uint32_t *regs);   /* defined after rov_fast */
static void edo_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (!lvfix_on) return;   /* menu switch LV fix 1x3 */
    if (RECORDING) return;   /* no substitution during REC (same as the engio hook) */
    edo_fast(regs); return;
}

/* ===== WHO WRITES THE PLANE: PAIR-LIST SNIFFER =========================
 * Decompiling `LVx1_StartPreproPath` (0xFF49175C) shows that the per-frame rebuild does NOT write the plane;
 * it only pours shading (`C0F37AE4/AF0/AFC/B08`) and Hivshd/DEFM.
 *
 * Measured: the plane comes through neither of the paths we hook:
 *     P37 seen=0   (single write, `_EngDrvOut` 0xFF290C80)
 *     PLA n=0 PLB n=0  (block, `EngDrvOuts` 0xFF290DA4)
 * while both hooks demonstrably fire (`pan_seen=8`, `edo_hits=11482`).
 * => The remaining path is the PAIR-LIST through `engio_write` 0xFF290F98, which is exactly the format
 *   the lists have in ROM (`c0f37a6c 00000002 c0f37a70 05250207 ...`).
 *
 * 0xFF290F98 itself must not be hooked: it collides with the `crop_rec` hook (two runs stayed in 3x3).
 * So we hook the FOLLOWING instruction:
 *     ff290f98: e51fc15c  ldr ip,[pc,#-0x15c]
 *     ff290f9c: e8900006  ldm r0,{r1,r2}      <- r0 is still the pair list
 * At `+4` r0 = the list and `LR` = the caller still hold (no BL in between).
 * The instruction is not PC-relative, so it is safe to relocate into the trampoline.
 * crop_rec keeps F98, we take F9C: no collision, both run.
 *
 * `rov_hits` counts ALL commits, so a zero in `rov_seen` is evidence, not silence. The hook only reads. */
/* === DECLARATION THE BILAL WAY: SUBSTITUTION, NOT A WRITE ==========
 * The te2 rows alone do not freeze; the declaration does (`engio_write(t4_edmac)` + `engio_write(t4_prod)`
 * from the poll).
 *
 * Bilal's `crop_rec.c` does it differently, in his own words:
 *   "EDMAC_24_Redirect is required BEFORE increasing 0xC0F08184 value,
 *    otherwise RAW data would be corrupted"
 *   `switch (reg) { case 0xC0F08184: return (RAW_V - 1) + Preview_V_Recover; }`
 * I.e. **substitution at the moment Canon writes** (via the hook's return value),
 * and **the redirect MUST be in effect before** `08184` is raised.
 *
 * The 5D3 ROM confirms it: `LVx1_StartPreproPath` (0xFF491720) calls `SetEDmac(0x18,...)`
 * **several times** (Hiv H1st / H2nd) with the fourth argument `0x40000000`, the same marker
 * Bilal waits for. A one-shot write from the poll therefore necessarily hits the wrong pass.
 *
 * The value is NOT hardcoded: `RAW_V` is read from `C0F06804` (hi16) and Bilal's formula
 * `(RAW_V - 1) + PREVIEW_RECOVER` is used. On 5D3 in 1x3 `RAW_V = 0x962 = 2402` => base 2401.
 * `PREVIEW_RECOVER` is pure trial-and-error in his code (171/284/22/820) and is a second variable;
 * here it is 0.
 *
 * The substitution is tried on ALL THREE paths (single engio, pair-list, SetEDmac),
 * each with its own counter => the log shows which one Canon really uses. */
/* Runtime gate, not `#define`: a `#define` changes codegen across the whole module, so two variants
 * would no longer differ by a single byte. The macro name stays; all its uses are in `if`/printf,
 * none in `#if`. */
/* == MASTER GATE OF THE WHOLE SET =======================================
 * Controls the te2 write, develop V and opening of the ingest (E24). It must be declared
 * before the first use of `E24_ON`, otherwise it does not compile. */
#define TE2R_RUN_INIT 1   /* ON, but the te2 row is written only BEFORE init (TE2_PREINIT), not at runtime */
static volatile uint32_t te2p_n = 0, te2p_rows = 0;
static const uint32_t te2r_run = TE2R_RUN_INIT;

#define E24_RUN_INIT 1   /* ON. Measured: capture ch 0x04 = 2399, prepro ch 0x17
                          * reads 2339, but ch 0x16 (= C0F08184) is 1317 => the crop
                          * is at the prepro output, not in the resizers (they only
                          * scale; changing instance 1 did not move the crop).
                          * E24 raises exactly this field (SetEDmac(0x18) -> prod_v()
                          * = 2401); measured to land (ch 0x16 = 0x9610010). */
static const uint32_t e24_run = E24_RUN_INIT;
/* E24 has its own gate, independent of `te2r_run`, so it can be tested alone: the measured limit is
 * `C0F08184 = 1317`, so only the producer + `08184` need raising. */
#define E24_ON  (e24_run)
/* ON. Measured over 69 runs: every run where `C0F1155C` went natively to 0x0923076F (2340) and the
 * resizer to 637/1170 had `E24 size sub=2` and at the same time `PROD subs=0`.
 * => That transition is not done by crop_rec nor by a write to 08184 but by THIS lever
 * (vertical size in `SetEDmac(0x18)` -> prod_v() = 2401); Canon derives `08184 = 2401` and
 * `1155C = 2339` by itself. Without E24 the transition never happens (`08184` = 525 for the whole run).
 * ERR70 at V=1300 came from the producer not being raised: here the producer is raised FIRST and
 * develop V only after it. Of the 1317 RAW lines only ~1274 are usable for develop (the rest is
 * OB/overhead), so develop waits for lines that never come -> `TakeSemaphore(hAbortSem)` times out
 * -> abort. => Never go up without a RAISED PRODUCER.
 * A run with `PROD_ON=1` where `08184` stays at native 525 (the write did not land) is not a valid test. */
/* === RAISE THE PRODUCER FIRST, ONLY THEN `C0F08184` ================
 * Measured: the capture buffer declares `yb = 2399`, but its content STRUCTURALLY has 1317 lines
 * (two passes in time: 1375 and 1374 lines above threshold, contiguous range src 324..1636 / 333..1673).
 * That matches `C0F08184 = 1317` (`0x525`) => **the limit is the prepro window, not develop.**
 *
 * BEWARE OF CHANNEL CONFUSION (measured positionally on `StartMem1Edmac`):
 *     EOSM: SetEDmac(0x12,...) SetEDmac(9,   r4[0xd],...,0x40000000) SetEDmac(8,   ...)
 *     5D3 : SetEDmac(0x12,...) SetEDmac(0x18,r4[0xd],...,0x40000000) SetEDmac(0x0B,...)
 * Our "EDMAC#24 redirect" (`C0F26808`) targets `ch 0x18`, the 5D3 equivalent of Bilal's **#9**,
 * not his #24; redirecting it to the photo buffer hits the darkframe/HIV channel and causes a PINK TINT.
 * Bilal's order is kept: the `08184` write is gated on `e24_s_sub`, so **the producer must land FIRST**.
 *
 * Measured combinations: E24 + develop V + te2 without `08184` -> `08184` stays 1317;
 * E24 + develop V + te2 + `08184` -> lands but freezes. With only E24 + `08184` (develop V native,
 * te2 untouched) develop stays on its native ~1274 usable lines and does not wait for lines that never come. */
#define PROD_RUN_INIT    1
static const uint32_t prod_run = PROD_RUN_INIT;
#define PROD_ON          prod_run
/* E24_ADDR is not the photo buffer 0x0188F800 (different line format => pink),
 * but OUR Hiv-V table 16 B x 2402, see the block below. */
/* === NO ADDRESS REDIRECT TO THE PHOTO BUFFER: it is the wrong channel =========
 * Positional comparison of `StartMem1Edmac` in both bodies (arguments and flags match):
 *     EOSM: SetEDmac(0x12,*r4,...)  SetEDmac(**9**,r4[0xd],...,0x40000000)  SetEDmac(**8**,r4[0xf],...)
 *     5D3 : SetEDmac(0x12,*r4,...)  SetEDmac(**0x18**,r4[0xd],...,0x40000000) SetEDmac(**0x0B**,r4[0xf],...)
 * => **5D3 ch `0x18` = EOSM ch `9`** (same argument `r4[0xd]`, same flags)
 *   and **5D3 ch `0x0B` = EOSM ch `8`** (his `_2`, about which he wrote
 *   "tweaking it has no effect?").
 *
 * Consequence: our "EDMAC#24 redirect" (`C0F26808`) targets channel `0x18`, which on 5D3 is the
 * **equivalent of his EDMAC#9**, not his EDMAC#24. His `EDMAC_24_Redirect` is a **different channel**
 * on EOSM (programmed through engio, not `SetEDmac`) and it is the RAW producer. Redirecting the ch 0x18
 * buffer to the photo buffer therefore hits the darkframe/HIV channel, which explains the PINK TINT
 * seen with that redirect.
 * => The vertical size (`struct+0x20`) is still changed, because that is exactly what Bilal does on
 *   channel 9; it lands (`C0F26810` 0x0525_0010 -> 0x0961_0010). */
/* === OWN Hiv-V TABLE 16 B x 2402 (derived from measurement) =====
 * Measured: Canon's ch 0x18 table is an allocation of EXACTLY 1318 rows (heap header
 * 0x5268 = 1318*16+8 at row 1318), followed by a NEIGHBOURING table shifted by 8 B.
 * After raising the size to 2402 the engine reads rows 1318+ from a foreign allocation.
 * The table is static (dump at 8.7 s == 31 s) => it can be extended:
 *   rows 0..1317 = copy of Canon's, 1318..2401 = repetition of rows 1316/1317
 *   (the table alternates in pairs, even/odd).
 * Buffer from fio_malloc (DMA, uncached). C0F26808 is substituted ONLY for the value
 * 0x01BD2C78 (value key), on all 3 paths (pair-list, engio, SetEDmac).
 * Order: table -> redirect lands (e24_a_sub) -> only then 08184. */
#define HIVT_ROWS        (LM->hivt_rows)   /* 2402 */
#define HIVT_NAT         (LM->nat->hivt)   /* 0x01BD2C78 */
#define HIVT_KEY(v)      ((((uint32_t)(v)) & ~0x40000000u) == HIVT_NAT)
static volatile uint32_t hivt_ready = 0, hivt_addr = 0, hivt_try = 0;
static volatile uint32_t hivt_hdr = 0;
static volatile uint32_t hivt_last_try = 0;
#define E24_REDIR_ADDR   (hivt_ready)
#define HIVT_NEW(old)    (hivt_addr | (((uint32_t)(old)) & 0x40000000u))

/* === PREPRO SET 1318 -> 2402 TOGETHER WITH `08184` =====================
 * With a valid Hiv table and `08184 = 2401` landed, LV still froze ~15 s after the write:
 * everything else in prepro stayed at 1318 (H-1 = 0x525).
 * Carriers of 0x525 (Ghidra 5D3 + byte grep of ROM1.BIN):
 *   C0F37A70 / C0F37B8C / C0F37AD0 = 0x05250207  (ROM list 0x95bcd0: 0x95bf98/bfd8/c160)
 *   C0F2E02C = 0x05250207  (OhyITG, param block ROM 0x95c890 +0x10 = 0x526)
 *   C0F08548 = 0x0525081C  (RSHD FUN_ff345680(0x820,0x526); lit 0x491a20 = 0x526)
 *   C0F08B64 = 0x05250207  (ROM 0x93f698)   C0F080B0 = 0x0525081F (ROM 0x963f4c)
 * Mem1 ch 0x12 left out: absent in the EDMAC recon (addr=0, yb=0).
 * Mechanism: VALUE KEY on hi16 (native 0x525), lo16 stays Canon's.
 *   (1) one engio list TOGETHER with `08184` (all at once), only registers whose live
 *       hi16 is 0x525; (2) then substitution on the pair-list and engio hook in case
 *       Canon rewrites them. C0F08548 is shared with AeWb (0x0f6f1854); the hi16 0x525
 *       key makes sure only the RSHD configuration is touched. */
/* + DEVELOP INPUT. Measured (content hash every 100 ms): after writing the set,
 * capture keeps producing NEW content (43/43 unique), but the develop output only
 * cycles 9 old frames (22/22 before the write) => DEVELOP freezes. Its input
 * block stayed at 1318: C0F38024 = C0F383DC = 0x05250207 (writer FUN_0068deb0,
 * hi = input H-1; Ghidra and a live read of 38024/383dc agree).
 * The output side 38070/80/94 is handled by the separate DSET set below. */
#define PSET_N    9
static const uint32_t pset_reg[PSET_N] = { 0xC0F37A70u, 0xC0F37B8Cu, 0xC0F37AD0u,
    0xC0F2E02Cu, 0xC0F08548u, 0xC0F08B64u, 0xC0F080B0u, 0xC0F38024u, 0xC0F383DCu };
static volatile uint32_t pset_armed = 0;
static volatile uint32_t ps_rov = 0, ps_eng = 0, in_win = 0, eng_win = 0, rov_win = 0, sed_win = 0;
static volatile uint32_t pset_seen[PSET_N], pset_subn[PSET_N];
static inline int pset_idx(uint32_t r)
{
    for (int i = 0; i < PSET_N; i++) if (pset_reg[i] == r) return i;
    return -1;
}
/* STAIRCASE: the value changes in steps; key = hi16 within the range of
 * our values (0x524..0x961), target = current step `stair_cur`. */
#define stair_cur (lm_p84(LM))   /* 08184 of the active mode, read live: a copy of ARM_ROWS - 1 taken at arming would go stale on a 24p <-> 25x switch */
/* === DEVELOP OUTPUT BLOCK (number of produced rows) ===============
 * With the whole input set + declaration 2340 (hdsz/11394/1A00C/1155C/1154C) at init,
 * develop RUNS, but the frame has the scene only in the top ~54 % = develop still PRODUCES 1274.
 * Bilal's formulas match native 5D3 on 4 registers with Preview_V = 1278:
 *   38070 = (V+9)<<16|..  -> 0x0507 . 38080 = (V+7)<<16|2 -> 0x0505
 *   38094 = (V+10)<<16    -> 0x0508 . 42014 = (V+9)<<16|.. -> 0x0507 (measured)
 * Output 2340 => Preview_V 2344 => hi += 0x42A, lo16 stays Canon's.
 * Key: hi16 within the native band of the mode (1x3: 0x500..0x510; x5 has 0x2xx => not caught). */
#define DSET_N 5
static const uint32_t dset_reg[DSET_N] = { 0xC0F38070u, 0xC0F38080u, 0xC0F38094u, 0xC0F42014u, 0xC0F4204Cu };
static volatile uint32_t dset_subn[DSET_N];
#define DSET_DELTA lm_dset_delta(LM)   /* per-mode delta; 0x42A = 2344 - 1278 gives a 2340-row output */
#define DSET_KEY(v)  (((((uint32_t)(v)) >> 16) >= LM->nat->dset_lo) && ((((uint32_t)(v)) >> 16) <= LM->nat->dset_hi))
#define DSET_MAP(v)  (((((uint32_t)(v)) >> 16) + DSET_DELTA) << 16 | (((uint32_t)(v)) & 0xFFFFu))
static inline int dset_idx(uint32_t r)
{
    for (int i = 0; i < DSET_N; i++) if (dset_reg[i] == r) return i;
    return -1;
}
#define H3_KEY(v) lm_h3_key(LM, (v))   /* 1x3 with the 24p ratio has HEAD3 0x93A (= RAW_V 2362) */
/* Measured: HEAD3 0x963 (+25 rows) is WORSE: capture only every 3rd frame (125 ms) + mosaic
 * => the dependency is monotonic and we are at the timing edge => HEAD3 goes EARLIER, not later. */
#define H3_NEW  lm_h3(LM)   /* = 08184 + 43 = 0x930 */
static volatile uint32_t h3_seen = 0, h3_sub = 0;
#define H4_NAT  (LM->nat->h4)   /* 0x527 */
/* HEAD4 must stay below HEAD3: HEAD4 0x957 behind HEAD3 (0x94A) froze 1x3 init completely
 * (Bilal: HEAD3 = ceiling, above it the pipeline freezes) => the HEAD4 event never came. */
/* NATIVE RELATION HEAD4 = 08184 + 2 (native 0x525 -> 0x527). With 08184 = ARM_ROWS-1 = 2293
 * this gives HEAD4 = 2295 < HEAD3 2378.
 * Presumably HEAD4 = "end of the LV window" => the pyramid (SHREK) finishes before Stop. */
#define H4_NEW  lm_h4(LM)   /* = ARM_ROWS+1 = 08184+2 = 2295 */
static volatile uint32_t l13_ms = 0;   /* time of the last 1x3 list (rov) */
static volatile uint32_t h4_seen = 0, h4_sub = 0, h4_eseen = 0, h4_esub = 0;
#define PSET_KEY(v)  lm_pset_key(LM, (uint32_t)(v))   /* hi16 0x524..0x961 */
#define PSET_MAP(v)  ((stair_cur << 16) | (((uint32_t)(v)) & 0xFFFFu))

static volatile uint32_t e24_a_seen = 0, e24_a_sub = 0;   /* C0F26808 address */
static volatile uint32_t e24_s_seen = 0, e24_s_sub = 0;   /* C0F26810 size */
static volatile uint32_t e24_sed_seen = 0; /* SetEDmac(0x18) */
static volatile uint32_t p84_seen = 0, p84_sub = 0;
static uint32_t e24_st[12]; static volatile uint32_t e24_st_addr = 0;
static volatile int e24_st_cap = 0;
static uint32_t e24_pp[4], e24_pw[4][16];
static volatile uint32_t e24_np = 0;
static volatile uint32_t hd10_calls = 0;
static uint32_t hd10_r2[4];
static uint32_t hd10_cw[2][16], hd10_ca[2];
static volatile uint32_t hd10_ncap = 0;
static volatile int hd10_cap = 0;
static uint32_t hd10_w[16];
static uint32_t sedh_r2[32], sedh_fl[32];
static uint32_t e24_pc[4];

/* Bilal's formula, RAW_V from the live readout */
static inline uint32_t prod_v(void)
{
    uint32_t rawv = (uint32_t)shamem_read(0xC0F06804u) >> 16;
    if (rawv < 0x400u || rawv > 0x1000u) return 0;      /* sanity check */
    return rawv - 1u;   /* Bilal: (RAW_V - 1) + PREVIEW_RECOVER; on 5D3 the recover term is always 0 */
}
/* SIZE of the Hiv channel ch 0x18 MUST equal 08184 (natively 0x525/0x525; Bilal:
 * EDMAC_9_Vertical == 08184 == RAW_V-1+recover). With 08184 = stair_cur
 * (ARM_ROWS-1 = 0x955 = 2389) but ch 0x18 still at prod_v() = 0x961 (2401), Hiv waited
 * for 12 rows that prepro never requests => presumably the unfinished Hiv drops every 2nd
 * frame (measured capture 83 ms; native 41.7 ms). The stutter appeared exactly with that
 * mismatch; with 08184 = 2401 for both, develop changed on every frame. */
static inline uint32_t hiv_v(void) { return pset_armed ? stair_cur : prod_v(); }
/* gate: live 1x3 readout in x1 only (decided by the readout register, not by the menu item) */
static inline int decl_gate(void)
{
    return lv && lv_dispsize == 1 && IS13V((uint32_t)shamem_read(0xC0F06804u));
}
/* Gate for the PREPARED substitutions at init: only 6804 == 1x3.
 * In x5/x10, 6804 differs (1x3 flag 0), and on return 6804 switches back
 * BEFORE lv_dispsize drops to 1 => decl_gate() failed at the 2nd init (08184=525).
 * 6804 alone reliably tells 1x3 from x5/x10. */
static inline int init_gate(void)
{
    return lv && IS13V((uint32_t)shamem_read(0xC0F06804u));
}

static volatile uint32_t geo_lists = 0;

#define ROV_HOOK_ADDR 0xFF290F9Cu
#define ROV_HOOK_ORIG 0xE8900006u        /* ldm r0,{r1,r2} */
#define ROV_MAXPAIR   512                /* ROM list 0xFF95BCD0 has 196 pairs and C0F37AD0 is at position 146: a limit of 128 never substituted it */

static volatile int      rov_ret  = -1;
static volatile uint32_t rov_hits = 0;   /* all pair-list commits */

/* Fast hooks. With our hooks active, capture dropped every 2nd frame and raised HeadError even in native mode, while
 * without them it ran smoothly => the hooks delayed Canon's frame preparation (StartPreproPath sends several pair lists;
 * the old rov_hook called init_gate() = shamem_read + dozens of checks and logging for EVERY pair). Fast path = only the
 * registers we actually change, gate once per list, no logging. */
/* 4 registers that hold the NATIVE line count in the full set (shamem scan, 1x3):
 *   C0F08B64 05250207 (=08184, in PSET, but never arrived - Canon writes it via EngDrvOuts)
 *   C0F37AD0 05250207 (=08184, same)   C0F08B6C 051E0024 (=08184-7)   C0F2E03C 051D0204 (=08184-8)
 * Key hi16 = native value, target = stair_cur (08184) - same offset. */
static volatile uint32_t x4_sub[4] = {0,0,0,0}, x4_seen[4] = {0,0,0,0};
static inline int x4_map(uint32_t r, uint32_t *pv)
{
    uint32_t v = *pv, hi = v >> 16; int k; uint32_t nat, off;
    switch (r) {
    case 0xC0F08B64u: k = 0; nat = 0x525u; off = 0; break;
    case 0xC0F37AD0u: k = 1; nat = 0x525u; off = 0; break;
    case 0xC0F08B6Cu: k = 2; nat = 0x51Eu; off = 7; break;
    case 0xC0F2E03Cu: k = 3; nat = 0x51Du; off = 8; break;
    default: return 0;
    }
    x4_seen[k]++;
    if (hi == nat) { *pv = ((stair_cur - off) << 16) | (v & 0xFFFFu); x4_sub[k]++; }
    return 1;
}
/* 08B64/37AD0/08B6C were seen by NO hook (seen 0/0/0) and already hold the same value in 3x3 => Canon writes them ONCE at
 * LV start (before arming) and not again at 1x3 init. => write them ourselves EXACTLY when the 1x3 list passes (synchronous
 * with Canon's init), the same way as Canon's EngDrvOut FUN_ff290c80: MMIO + shadow ((reg&0x3FFFF) | MEM(0x29B7C+8)). */
static void x4_force(void)
{
    static const uint32_t rr[4] = { 0xC0F08B64u, 0xC0F37AD0u, 0xC0F08B6Cu, 0xC0F2E03Cu };
    static const uint32_t nat[4] = { 0x525u, 0x525u, 0x51Eu, 0x51Du }, off[4] = { 0, 0, 7, 8 };
    uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
    
    if (!sb) return;
    for (int k = 0; k < 4; k++) {
        uint32_t v = (uint32_t)shamem_read(rr[k]);
        if ((v >> 16) != nat[k]) continue;
        uint32_t nv = ((stair_cur - off[k]) << 16) | (v & 0xFFFFu);
        *(volatile uint32_t *)rr[k] = nv;
        *(volatile uint32_t *)((rr[k] & 0x3FFFFu) | sb) = nv;
        
    }
}
/* EDMAC arbitration table C0F30E00..E90 (LVx1 list 0xFF95BCD0 pair 17). E0C 0x1f2b1f2a: 2 empty slots (0x1F)
 * => 0x242b242a = add 2 slots for channel ch4 (ID 0x24, inferred). Only with arb_on (menu, default OFF), applied at LV init. */
static volatile uint32_t arb_seen = 0;   /* arb_sub removed (it had no writer) => logs show 0 */
/* ===== During REC skip quiet engio lists in rov_fast =====
 * FIRE vs native: the extra time in the STOP->START window up to the last list (+202 us) is practically all our rov_fast
 * (~175 us/window; big uncached lists 40453160/40452fa8 ~30 us each - the whole list scanned twice). During REC the only
 * substitutions are PSET (2/frame). => while RECORDING && lvfix_on, a list that (a) contains no sensitive register
 * (HEAD3/HEAD4/08184/C0F06804 key/arbitration) and (b) passed RC_LEARN times without substitution is skipped from then on.
 * RECORDING is cleared by mlv_lite BEFORE the final LV reinit. */
#define RC_N 32
#define RC_LEARN 2u   /* not 8: with 8 the last timeout hit frame 8 (learning phase, our hooks 320 us) */
static uint32_t rc_a[RC_N], rc_scan[RC_N], rc_sub[RC_N], rc_crit[RC_N];
/* Lists with a PSET substitution (big uncached 40453160/40452fa8, 49+36 us) => during REC only the learned positions */
#define RC_P 6
static uint32_t rc_oth[RC_N], rc_np[RC_N], rc_pos[RC_N][RC_P], rc_hard[RC_N];
static volatile uint32_t rc_fast = 0, rc_relearn = 0;
static inline uint32_t pset_sum(void) { uint32_t t = 0; for (int i = 0; i < PSET_N; i++) t += pset_subn[i]; return t; }
static volatile uint32_t rc_used = 0, rc_skip = 0, rc_rec = 0;
static inline uint32_t rov_subsum(void)
{
    uint32_t t = h4_sub + h3_sub + p84_sub + e24_a_sub + e24_s_sub;
    for (int i = 0; i < PSET_N; i++) t += pset_subn[i];
    for (int i = 0; i < DSET_N; i++) t += dset_subn[i];
    for (int i = 0; i < 4; i++) t += x4_sub[i];
    return t;
}
static uint32_t rc_is_crit(uint32_t *b)
{
    for (uint32_t n = 0; n < ROV_MAXPAIR && b[2 * n] != 0xFFFFFFFFu; n++) {
        uint32_t r = b[2 * n];
        if (r == 0xC0F0713Cu || r == 0xC0F07150u || r == 0xC0F08184u || r == 0xC0F06804u || r == 0xC0F30E0Cu) return 1;
    }
    return 0;
}
static uint32_t rc_is_hard(uint32_t *b)   /* geometry key / arbitration => always a full scan */
{
    for (uint32_t n = 0; n < ROV_MAXPAIR && b[2 * n] != 0xFFFFFFFFu; n++)
        if (b[2 * n] == 0xC0F06804u || b[2 * n] == 0xC0F30E0Cu) return 1;
    return 0;
}
static inline int rc_poskind(uint32_t r) { return (pset_idx(r) >= 0 || r == 0xC0F0713Cu || r == 0xC0F07150u || r == 0xC0F08184u || r == 0xC0F06804u); }   /* incl. 6804 */
/* During REC even the "hard" lists (6804) take the fast path: a full scan of the big uncached list 40453160 cost up to 98 us
 * under bus load (spanning) in the STOP->START window; the bad windows exceed the threshold by only 30-110 us. 6804 does not
 * change during REC => watch the value at the learned position (change => full scan + relearn). E0C (arbitration) only when
 * RAW priority is OFF. */
static uint32_t rc_val[32][6];
/* HP: in 1x3 REC the STOP->START window was ~150 us longer than in an earlier build, rov 4.5 -> 8.3 us per call with the SAME
 * logic (rov_fast/hd_start_note unchanged) => the call cost comes from code/data layout; torn 1x3 REC frames (-25 rows)
 * follow the longest windows. During REC in 1x3 the lists that rov_fast already skips as learned (rc_skip: no PSET/HEAD/6804,
 * no substitution) return right at the start of rov_hook (rq, 2 data cache lines, no further calls). Never the STOP/START
 * lists (sw_stop_wait / hd_start_note). Semantics = rc_skip; only the rov_win/hk_t* counters are skipped.
 * Always on (measured ON median 2555 / max 2729 / 0 bad vs OFF 2645 / 2890 / 4 + ASSERT); rq.on = 1 at clip start. */
#define RQ_N 12u
static struct { volatile uint32_t on, n, a[RQ_N], hit; } rq __attribute__((aligned(32)));
static volatile uint32_t hp_clip = 0, hp_log_on = 0, hp_log_n = 0, rs_tear = 0;   /* state captured before it is cleared (LVR log ~3 s after REC); torn frames over the whole clip */
static uint8_t rc_rq[RC_N];
static volatile uint32_t eng_rwin = 0;   /* EngDrvOut writes in the window during REC (engio_hook returns immediately) */
/* STOP->START window OUTSIDE REC per second (max, count > 2.6 ms, > 2.7 ms = wd_late, pyramid repeats) - 16 s before REC into LVR */
static volatile uint32_t ow_max = 0, ow_26 = 0, ow_i = 0, ow_snap_ok = 0, ow_sum = 0, ow_n = 0, ow_mean_last = 0;   /* sum/count for the per-second window mean */
static uint16_t ow_r[16][4], ow_snap[16][4];
/* crop_rec adtg_hook cache (~340-446 us in the window) outside REC only in 1x3 (lvfix_on, LV, not menu) - ON by design
 * (measured ABAB: ON 0.55 pyramid repeats/s vs OFF 7-11/s); outside 1x3 / during REC / in menu crop_aclive = 0. After each
 * 20 s phase: seconds, pyramid repeats, windows > 2.7 ms, max window, hits / full computations / check mismatches + reasons
 * for the full computations => LVR (last 12) + BOOTFIX in pairs. */
extern volatile int crop_aclive __attribute__((weak));
/* AC720 (03.12.2026, FX873 experiment => FX875 constant): the Canon 720p HFR STOP->START window (2.5-2.75 ms) is ~70 % CPU, part of it ours;
 * the crop_rec adtg_hook runs there WITHOUT its cache (crop_aclive is 1 only in 1x3) - in 1x3 LV it cost 340-446 us/frame and the cache cut it to ~107 [M CM7/CM8].
 * The HFR skip rate follows the STOP->START time (R1: rho 1.0, ~1.3-1.5 skips/us above ~2620 us at 59.94). wd_step therefore keeps the cache
 * also in Canon 720p HFR LV x1 outside REC / menu / player session (same crop_rec flush rules: preset / ISO / zoom signature, gap > 300 ms, menu). Applied 5x/s.
 * CONSTANT since FX875 (lever lvfix_ac720_on removed): [M FX873 ABAB 59.94 + 48] STOP->START -352 / -400 us, PL1 490 -> 993-1000 / 485 -> 987-991, 0 mismatches;
 * [M FX874 ABAB 59.94 + 50] PL1 445-753 -> 1000, START -320..-345 us, TK2: free CPU +14..+16 ms/s, Evf -18..-19 ms/s.
 * Return: tag fx874 (lever) or drop the hfr720 arm below. */
extern int crop_mood_hfr(int cfg) __attribute__((weak));   /* crop_rec: fps x1000 of the HFR preset it targets (0 = Canon fps; 3x3 39 = 38977); cfg 1 = menu choice (KONFIG);
                                                           * cfg 2 = A << 16 | B, 3 = HEAD3 << 16 | HEAD4 of the running Frame rate row (0 = preset 14 inactive), 4 = capture count */
extern volatile uint32_t crop_ac_lhit __attribute__((weak)), crop_ac_lmiss __attribute__((weak)), crop_ac_mism __attribute__((weak));
extern volatile uint32_t crop_ac_mnew __attribute__((weak)), crop_ac_mfull __attribute__((weak)), crop_ac_mchg __attribute__((weak)), crop_ac_mlong __attribute__((weak)), crop_ac_fl __attribute__((weak));
#define CM_PH_S 20u
#define CM_RN 24u
typedef struct { uint8_t post, s; uint16_t pyr, n27, wmax, hit, miss, mism, mnew, mfull, mchg, mlong, fl; } cmph_t;
static uint32_t cm_c0[5];   /* crop_rec counters at phase start (new key, full cache, content change, long list, flush) */
static inline uint32_t cm_cc(int i) { return !&crop_ac_mnew ? 0u : i == 0 ? crop_ac_mnew : i == 1 ? crop_ac_mfull : i == 2 ? crop_ac_mchg : i == 3 ? crop_ac_mlong : crop_ac_fl; }
static cmph_t cm_r[CM_RN];
static volatile uint32_t cm_n = 0, cm_s = 0, cm_pyr = 0, cm_n27 = 0, cm_wmax = 0, cm_h0 = 0, cm_m0 = 0, cm_x0 = 0, cm_post = 0;   /* cm_post: phase started within 5 s after REC end (on |= 2) */
static void cm_close(uint32_t now, uint32_t ch, uint32_t cmi, uint32_t cx)   /* close the phase (also an interrupted one >= 5 s), the pair goes straight to BOOTFIX */
{
    cmph_t *e = &cm_r[cm_n % CM_RN]; cm_n++;
    e->post = (uint8_t)cm_post; e->s = (uint8_t)cm_s; e->pyr = (uint16_t)(cm_pyr > 65535u ? 65535u : cm_pyr); e->n27 = (uint16_t)(cm_n27 > 65535u ? 65535u : cm_n27);
    e->wmax = (uint16_t)(cm_wmax > 65535u ? 65535u : cm_wmax); e->hit = (uint16_t)((ch - cm_h0) > 65535u ? 65535u : ch - cm_h0);
    e->miss = (uint16_t)((cmi - cm_m0) > 65535u ? 65535u : cmi - cm_m0); e->mism = (uint16_t)((cx - cm_x0) > 65535u ? 65535u : cx - cm_x0);
    {   uint16_t *cc[5] = { &e->mnew, &e->mfull, &e->mchg, &e->mlong, &e->fl };   /* crop_rec cache counters */
        for (int i = 0; i < 5; i++) { const uint32_t d = cm_cc(i) - cm_c0[i]; *cc[i] = (uint16_t)(d > 65535u ? 65535u : d); } }
    cm_s = 0;
    DIAG_LOG(LVFIX_LOG_MISC | (3 << 8), now, 0, 0);   /* CM53 log line after the phase pair (kit) */
}
static void rov_fast_b(uint32_t *regs);
static void rov_fast(uint32_t *regs)
{
    uint32_t *b = (uint32_t *)regs[0];
    int rec = (RECORDING && lvfix_on) ? 1 : 0;
    if (rec != (int)rc_rec) { rc_rec = (uint32_t)rec; rc_used = 0; rq.n = 0; }      /* new REC / end of REC => forget; also the fast rq path */
    if (!rec || !b || ((uint32_t)b & 3)) { rov_fast_b(regs); return; }
    int ri = -1;
    for (uint32_t i = 0; i < rc_used; i++) if (rc_a[i] == (uint32_t)b) { ri = (int)i; break; }
    if (ri >= 0 && !rc_crit[ri] && rc_scan[ri] >= RC_LEARN && !rc_sub[ri]) { rc_skip++;
        if (!rc_rq[ri]) { rc_rq[ri] = 1; const uint32_t a = (uint32_t)b & 0x0FFFFFFFu, n = rq.n;   /* learn the fast path (once per list and REC) */
            if (n < RQ_N && a != (0xFF95C360u & 0x0FFFFFFFu) && a != (0xFF95C2F8u & 0x0FFFFFFFu) && a != (0xFF95FD6Cu & 0x0FFFFFFFu)) { rq.a[n] = (uint32_t)b; rq.n = n + 1u; } }
        return; }
    if (ri >= 0 && rc_scan[ri] >= RC_LEARN && !rc_oth[ri] && rc_np[ri]) {   /* fast path (substitution or sensitive register), also the hard lists */
        int ok = 1, ig = init_gate();
        for (uint32_t j = 0; j < rc_np[ri]; j++) {
            uint32_t m = rc_pos[ri][j], r = b[2 * m], v = b[2 * m + 1];
            int k = pset_idx(r);
            if (k >= 0) { pset_seen[k]++; if (ig && PSET_KEY(v)) { b[2 * m + 1] = PSET_MAP(v); pset_subn[k]++; } continue; }
            if (r == 0xC0F0713Cu) { h3_seen++; if (pset_armed && ig && H3_KEY(v)) { b[2 * m + 1] = H3_NEW; h3_sub++; } continue; }
            if (r == 0xC0F07150u) { h4_seen++; if (pset_armed && ig && v == H4_NAT) { b[2 * m + 1] = H4_NEW; h4_sub++; } continue; }
            if (r == 0xC0F06804u) { if (v != rc_val[ri][j]) { ok = 0; break; } continue; }   /* geometry unchanged */
            if (r == 0xC0F08184u) { p84_seen++;
                if (PROD_ON && pset_armed && ig) { uint32_t t = stair_cur; if (t && v != t) { b[2 * m + 1] = t; p84_sub++; } }
                continue; }
            ok = 0; break;                                   /* list changed => full scan + learn again */
        }
        if (ok) { rc_fast++; return; }
        rc_relearn++; rc_scan[ri] = 0; rc_sub[ri] = 0; rc_np[ri] = 0;
    }
    if (ri < 0 && rc_used < RC_N) { ri = (int)rc_used; rc_a[ri] = (uint32_t)b; rc_scan[ri] = 0; rc_sub[ri] = 0; rc_crit[ri] = rc_is_crit(b); rc_hard[ri] = rc_is_hard(b); rc_oth[ri] = 0; rc_np[ri] = 0; rc_rq[ri] = 0; rc_used++; }
    uint32_t s0 = rov_subsum(), p0 = pset_sum();
    rov_fast_b(regs);
    if (ri >= 0) {
        uint32_t ds = rov_subsum() - s0, dp = pset_sum() - p0;
        rc_scan[ri]++; if (ds) rc_sub[ri]++; if (ds != dp) rc_oth[ri] = 1;
        if (rc_scan[ri] == RC_LEARN && !rc_oth[ri] && (rc_sub[ri] || rc_crit[ri])) {   /* learn the positions of PSET/HEAD/08184/6804 (once per REC) */
            uint32_t np = 0;
            for (uint32_t m = 0; m < ROV_MAXPAIR && b[2 * m] != 0xFFFFFFFFu; m++)
                if (rc_poskind(b[2 * m])) { if (np < RC_P) { rc_pos[ri][np] = m; rc_val[ri][np] = b[2 * m + 1]; } np++; }
            rc_np[ri] = (np <= RC_P) ? np : 0;
        }
    }
}
static void rov_fast_b(uint32_t *regs)
{
    rov_hits++;
    uint32_t *b = (uint32_t *)regs[0];
    if (!b || ((uint32_t)b & 3)) return;
    if (!pset_armed && !(E24_ON && E24_REDIR_ADDR)) return;          /* native: nothing */
    uint32_t n = 0; int l13 = 0;
    while (n < ROV_MAXPAIR && b[2 * n] != 0xFFFFFFFFu) {
        if (b[2 * n] == 0xC0F06804u && IS13V(b[2 * n + 1])) l13 = 1;
        n++;
    }
    uint32_t now = (uint32_t)get_ms_clock();
    if (l13) { geo_lists++; l13_ms = now | 1u; if (pset_armed) x4_force(); }   /* registers Canon sets only at LV start (x4_force) */
    int ig = init_gate(), dg = (ig && lv_dispsize == 1);
    int w13 = pset_armed && l13_ms && (now - l13_ms < 1000u);
    for (uint32_t m = 0; m < n; m++) {
        uint32_t r = b[2 * m], v = b[2 * m + 1];
        switch (r) {
        case 0xC0F07150u:
            h4_seen++; 
            if (pset_armed && (l13 || ig) && v == H4_NAT) { b[2*m+1] = H4_NEW; h4_sub++; }
            break;
        case 0xC0F0713Cu:
            h3_seen++; 
            if (pset_armed && (l13 || ig) && H3_KEY(v)) { b[2*m+1] = H3_NEW; h3_sub++; }
            break;
        case 0xC0F30E0Cu:                                   /* EDMAC arbitration */
            arb_seen++;
            break;
        case 0xC0F08184u:
            p84_seen++;
            if (PROD_ON && ((dg) || (pset_armed && (l13 || ig)) || (w13 && v == 0x525u)) && (e24_s_sub || pset_armed)) {
                uint32_t t = pset_armed ? stair_cur : prod_v();
                if (t && v != t) { b[2*m+1] = t; p84_sub++; }
            }
            break;
        case 0xC0F26808u:
            if (E24_ON) { e24_a_seen++; if (E24_REDIR_ADDR && dg && HIVT_KEY(v)) { b[2*m+1] = HIVT_NEW(v); e24_a_sub++; } }
            break;
        case 0xC0F26810u:
            if (E24_ON && dg && e24_a_sub) {
                e24_s_seen++;
                uint32_t t = hiv_v();
                if (t && (v >> 16) != t) { b[2*m+1] = (t << 16) | (v & 0xFFFFu); e24_s_sub++; }
            }
            break;
        default: {
            if (!pset_armed) break;
            {   uint32_t bk = r & 0xFFFFF000u;                   /* block prefilter */
                if (bk != 0xC0F08000u && bk != 0xC0F2E000u && bk != 0xC0F37000u && bk != 0xC0F38000u && bk != 0xC0F42000u) break; }
            if ((ig || l13) && x4_map(r, &b[2*m+1])) break;   /* native line-count registers */
            int k = pset_idx(r);
            if (k >= 0) { pset_seen[k]++; if (ig && PSET_KEY(v)) { b[2*m+1] = PSET_MAP(v); pset_subn[k]++; ps_rov++; } break; }
            int q = dset_idx(r);
            if (q >= 0) { if ((ig || l13) && DSET_KEY(v)) { b[2*m+1] = DSET_MAP(v); dset_subn[q]++; } }
        } }
    }
}
static volatile uint32_t edo_fsub = 0;
static void edo_fast(uint32_t *regs)
{
    edo_hits++;
    if (!pset_armed) return;
    uint32_t base = regs[0], cnt = regs[2];
    uint32_t *b = (uint32_t *)regs[1];
    if (!b || ((uint32_t)b & 3) || cnt == 0 || cnt > 256u) return;
    if (!init_gate()) return;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t r = base + 4u * i;
        if (x4_map(r, &b[i])) { edo_fsub++; continue; }
        int k = pset_idx(r);
        if (k >= 0) { pset_seen[k]++; if (PSET_KEY(b[i])) { b[i] = PSET_MAP(b[i]); pset_subn[k]++; edo_fsub++; } continue; }
        int q = dset_idx(r);
        if (q >= 0) { if (DSET_KEY(b[i])) { b[i] = DSET_MAP(b[i]); dset_subn[q]++; edo_fsub++; } }
    }
}
/* ===== Wait for RAW to finish before Canon's prepro STOP list =====
 * HEAD3 => EV_READOUTDONE => ff331750 StopAll => LVx1_StopPreproPath (ff491ee8) writes the STOP list
 * ff95c360 (C0F08020/08090/08130/08180/... = 0x80000000) => prepro input in reset; RAW rows that have not passed yet
 * get stuck in the Start of the next frame (~43 ms). Canon assumes RAW is done before HEAD3 (check CRAW[W]).
 * FIRE (HEAD3 0x930) => Stop ~39.1 ms, RAW ends at 39.37 ms. Here: when the STOP list arrives and the ML RAW slurp (ch4) is
 * still finishing the last rows (2200..2399), wait (max 800 us) => RAW complete, nothing changed in RAW/crop_rec. */
static volatile uint32_t sw_dst4 = 0, sw_n = 0, sw_w = 0, sw_max = 0, sw_to = 0, sw_low = 0, sw_ab = 0, sw_abf = 0;   /* ch4 abort / abort failed */
/* REC 1x1 passive: STOP list x5 0xFF95FD6C during REC - ch4 at STOP (running / rows from the slurp target vs RAW height)
 * and the ML slurp after STOP (time; ch4 still running = risk of a forced ch4 abort in x5); read-only, no lever in the
 * STOP->START window; summary 1 line to BOOTFIX after the clip (r0_tick). */
static volatile uint32_t r0_n = 0, r0_run = 0, r0_inv = 0, r0_rmin = 0, r0_rmax = 0, r0_b[4], r0_tstop = 0;
static volatile uint32_t r0_sln = 0, r0_slmin = 0, r0_slmax = 0, r0_sllate = 0, r0_slb = 0;
/* PASSIVE recording test for "RD first": during REC in 1x1 x5 a "fictitious RD" => mlv_lite compress_task waits before
 * compression (lvfix_ttl_wait, max 8 ms = deadline, recording has priority). Verifies that recording tolerates delaying the
 * compression by the RD (Half 5-7 ms). Used only through R5 (r5_keep).
 * An earlier "mean wait 9 us" result was INVALID: (1) the counting semaphore accumulated gives from frames before the first
 * compression (arm 213 / compression 195), (2) CBR_VSYNC (mlv_lite posts the compression) runs BEFORE raw_lv_vsync (slurp;
 * state-object.c lines 83/87) => a timer started at the slurp started only after the compression began. Now: reservation in
 * STOP x5 (r4b_pend, like c1_res), end of the fictitious RD = STOP + 8.9 ms (RD a1 starts ~2.9 ms after STOP, measured,
 * + 6 ms); give only when the compression really waits (r4b_wait under cli). */
static void *r4b_sem = 0;
static volatile uint32_t r4b_arm = 0, r4b_give = 0, r4b_hpbad = 0, r4b_n = 0, r4b_sum = 0, r4b_max = 0, r4b_to = 0, r4b_pend = 0, r4b_wait = 0, r4b_nw = 0;
/* Measured: 7/8 incomplete frames came after an interval where the compression deadline (r4b_tick, STOP + r5_dl ~8.5 ms)
 * released TTL before the preview RD finished (end 8.6-9.9 ms); without overlap 0 of ~180. RD and TTL also share read conn 1.
 * => in an ES2 clip the TTL deadline does not release while RD runs (r5_rdrun); the end of RD releases it (e2_rd_done).
 * Fallback: semaphore lvfix_ttl_wait 45 ms; r5_rdrun is also cleared in STOP. */
static volatile uint32_t r5_rdrun = 0, r5_dldefer = 0, r5_dlre = 0, r5_dlforce = 0;   /* defer the deadline by 1 ms at most 4x (RD without e2_rd_done = rewind/abort), then the compression runs */
/* ch4 pitch from the slurp descriptor (SetEDmac(4) xb = raw_info.pitch). A fixed 0xE38 = 2080 * 14/8 with uncompressed
 * 12/10 bit (PACK32 during REC: 3120 / 2600 B) would give r 0.857x / 0.714x => r < ch4_early 2375 => ch4 abort EVERY frame.
 * 14 bit unchanged. */
static volatile uint32_t sw_pitch4 = 0xE38u, sw_p4n = 0, sw_p4clip = 0;
volatile int lvfix_ld_ok = 0;   /* export for mlv_lite - 1x3 FIRE with the full prepro set (digital gain 0x12 covers the full height) */
static const uint32_t ld_fire_on = 1;   /* switch: 0 = old mlv_lite heuristic (LD silently 14 bit in FIRE) */
extern void AbortEDmac(unsigned int channel);
static inline uint32_t sw_rows(void)
{
    uint32_t d = sw_dst4 & 0x3FFFFFFFu, p = MEM(0xC0F04408u) & 0x3FFFFFFFu;
    return (d && p >= d && p - d < 0x01000000u) ? (p - d) / sw_pitch4 : 0xFFFFu;   /* rows = offset / ch4 pitch */
}
/* ===== How much time our hooks take in the STOP->START window =====
 * Canon STOP->START (without our wait) < 2.7 ms => 0 timeouts (201 frames); >= 2.9 ms => 4/4 timeouts => the cause is timing.
 * Measures the time in each of our hooks between the STOP and START list (without the RAW wait), plus the engio list
 * timeline for 2 slow and 1 fast window. */
#define HK_N 14
static volatile uint32_t win_on = 0, win_t0 = 0, hk_acc = 0, hk_cnt = 0, sw_lastw = 0;
static volatile uint32_t hk_cur[HK_N], hk_calls[HK_N];   /* call count of each hook */
#define WL_N 64
typedef struct { uint32_t n, canon, hk; uint32_t b[WL_N], t[WL_N], d[WL_N]; } wl_t;
  static wl_t wl_cur;
static inline uint32_t hk_t0(void) { return win_on ? (uint32_t)get_us_clock() : 0u; }
static inline void hk_t1(uint32_t t, int id, uint32_t *regs)
{
    if (!t || !win_on) return;
    uint32_t now = (uint32_t)get_us_clock(), d = now - t;
    if (id == 5) { d = (d > sw_lastw) ? d - sw_lastw : 0; sw_lastw = 0;
        if (wl_cur.n < WL_N) { wl_cur.b[wl_cur.n] = regs ? regs[0] : 0; wl_cur.t[wl_cur.n] = t - win_t0; wl_cur.d[wl_cur.n] = d; wl_cur.n++; } }
    hk_acc += d; hk_cnt++; hk_cur[id] += d;
}
static volatile uint32_t wd_have, wd_n, wd_fps, wd_why, wd_why_reg, wd_mask;
static volatile uint32_t wd_late = 0, wd_late_max = 0;
static volatile uint32_t dv_lastp = 0, dv_lastrows = 0, dv_full = 0, dv_part = 0, dv_drop = 0, dv_other = 0;   /* develop per frame */
/* FIRE per frame - epoch = first STOP x1 after a gap > 120 ms (restart / bounce / Pause-Resume); from it the time of the
 * 1st full develop frame and of the 1st run of 3 / 6 full frames in a row (STOP hook, counters only) vs the 1st fire_healthy
 * (tick) => basis for an "N full frames" criterion instead of min 1200 ms + 1 s window.
 * Times stored +1 (0 = not seen). The epoch mode (lvfix_on) is read only by the tick - no crop_rec call in the hook. */
static volatile uint32_t e2f_tl = 0, e2f_t0 = 0, e2f_ep = 0, e2f_nfr = 0, e2f_run = 0, e2f_f1 = 0, e2f_n1 = 0, e2f_f3 = 0, e2f_f6 = 0, e2f_n6 = 0;
static inline void e2f_frame(uint32_t full)
{
    const uint32_t tu = (uint32_t)get_us_clock();
    if (!e2f_tl || tu - e2f_tl > 120000u) { e2f_t0 = tu; e2f_ep++; e2f_nfr = 0; e2f_run = 0; e2f_f1 = 0; e2f_n1 = 0; e2f_f3 = 0; e2f_f6 = 0; e2f_n6 = 0; }
    e2f_tl = tu; e2f_nfr++;
    if (!full) { e2f_run = 0; return; }
    e2f_run++;
    const uint32_t dt = (tu - e2f_t0) / 1000u + 1u;
    if (!e2f_f1) { e2f_f1 = dt; e2f_n1 = e2f_nfr; }
    if (e2f_run == 3u && !e2f_f3) e2f_f3 = dt;
    if (e2f_run == 6u && !e2f_f6) { e2f_f6 = dt; e2f_n6 = e2f_nfr; }
}
/* PASSIVE per-frame smoothness measurement (STOP list); "mini stutters" in 16:9 crop = dropped frames. Cumulative develop
 * drops (ch 0x0A pointer unchanged) and new LCD frames (ch5 C0F04508 moved to another of the 4 display buffers). 1x/s in ht[]. */
static volatile uint32_t fx36_dvd = 0;   /* fx36_lcd removed (it had no writer) => ht.lcd 0 */
static volatile uint32_t is13_cache = 0;   /* live 6804 = 1x3 mode (ctl task) - declared early for the STOP hook */
/* REC performance test in 5.7K 1x3 (temporary; levers in crop_rec Crop mood > Hacks, runtime, default OFF; counters shown there).
 * Active only while recording in the armed 1x3 FIRE preview with "1x3 LV fix" ON (RAM flags only, no crop_rec call: safe in hooks).
 * lvfix_rtc: [0] PPR develop jobs seen, [1] already 0 (Canon's own), [2] set to 0, [3] readback != 0 after the write,
 * [4] lvfix_ttl_prio returned the test priority, [5] lvfix_ttl_keep returned keep, [6] us clock of the last PPR write (| 1). */
volatile uint32_t lvfix_rtc[8] = { 0 };
#define RT_CPRIO 0x0F   /* original ML compress_task priority (= Evf); lvfix sets mlvl_cprio 0x10 at load */
static inline int rt13(void) { return lvfix_cfg && is13_cache && pset_armed && RECORDING && !fx_pwr_ev; }
static inline int rt_prio_on(void) { return &crop_rt_prio && crop_rt_prio && rt13() && !r5_keep && !og2_rec; }
/* PPR: the develop job runs without the Postpro reference (temporal noise reduction reads the previous develop output). This is
 * Canon's own branch for the first 2 frames after LV start: EvfSetJobParam FF34681C/FF346834 sets desc+0x18 = 1, = 0 for frames 0..1;
 * ssdevProcessPath FF1840F8 copies desc+0x18 to job 0x46690 +0x50 every frame; SSDEV_StartSsDevelopPath reads job+0x50 at FF3431E4,
 * after this hook (entry FF34310C). Job parameter = input of the derivation, RAM only; Canon rewrites it every frame => it returns by
 * itself after REC. The develop pointer C0F04A08 then stands still => the preview guard is held 2.5 s after the last write (rt_ppr_quiet). */
static void rt_ppr_job(uint32_t *job)
{
    if (!(&crop_rt_ppr && crop_rt_ppr) || !rt13() || (uint32_t)job != 0x46690u) return;
    volatile uint32_t *vj = job;   /* volatile: the readback must really read the job */
    lvfix_rtc[0]++;
    if (!vj[0x14]) { lvfix_rtc[1]++; return; }
    vj[0x14] = 0;
    lvfix_rtc[vj[0x14] ? 3 : 2]++;
    lvfix_rtc[6] = (uint32_t)get_us_clock() | 1u;
}
static inline int rt_ppr_quiet(void) { const uint32_t t = lvfix_rtc[6]; return t && (uint32_t)get_us_clock() - t < 2500000u; }
/* 16:9 ran smooth for 30 s (lcd = sw, dvd 0), then froze with a HEALTHY ch4 and develop at 25 full frames/s => develop
 * processes STALE data. Develop input = pyramid/Shrek write channels 0x13/0x14 (C0F26308/C0F26408; SHREK1[W]/SHREK2[W]
 * did not finish). Per frame: pointer unchanged = channel stalled. */
static volatile uint32_t fx37_s13 = 0, fx37_s14 = 0;
/* Pyramid repeats in the last second are the FIRE health criterion: in a "laggy" run the pyramid sets A/B repeat in pairs
 * (s13 6-12/s), later Shrek hangs; a smooth run has s13 0/s (246 s without stutter); healthy FIRE ~0-0.6/s.
 * > PYR_REP_MAX => unhealthy => boot screen / LV reinit (as with too few full frames). */
static volatile uint32_t pyr_rep_s = 0, pyr_bad_s = 0;   /* pyr_bad_s = consecutive seconds with repeats > PYR_REP_MAX */
#define PYR_REP_MAX 3u
#define PYR_BAD_SEC 3u
/* At a freeze 0x13/0x14 stop in the same second as ch4, p13 = EXACT end of L0 (0x8DFF00 = 2272 rows x 4096) => the channel
 * finished the frame and was not restarted. Per frame at STOP: whether 0x13/0x14 run (C0F26300/C0F26400 bit 0) and whether
 * the prepro input ch 0x18 (C0F26808) moved. */
/* + Canon's pyramid write completion flags MEM(0x2D328)/(0x2D32C) (CBR FF344BA8/FF344B80; START FF34554C clears them and
 * reports SHREK1/2[W] when 0). Counters fx38_r13/r14/m18/c13/c14 had no writer => removed, ht.r13/r14/m18/c13/c14 = 0. */
/* K4: watchdog of the RAW channel ch4 (ML slurp).
 * Measured: in 3x3 40p 8 bit after REC stop / player / mode switch the ch4 transfer sometimes stops completing (bit0 stays
 * set, ML re-arms it live every frame); aborting such a channel (ch4 abort in FIRE, es_gate) sets +0x34 = 3, which nobody
 * clears again => REC does not start until power-off.
 * The final sequence of Canon's write ISR (+4 := 0, +0x34 := 0, +0 := 4, driver state 4EE20 := 0) stops ch4 within <= 1 us
 * (measured 32/32).
 * Triggers (only outside REC and the player, nothing after the power switch; max once per 2 s):
 *  (a) x1 outside FIRE: ch4 running at K4_N x1 STOPs in a row (type 2: data flows, the transfer never completes);
 *      natural runs <= 7 (measured over 55 491 runs);
 *  (b) anywhere: shadow +0x34 != 0 with ch4 running in 3 STOPs in a row (stuck; a healthy abort is finished by the ISR in us);
 *  (c) x1 outside FIRE: at the ML slurp a live ch4 with 0 B (pointer = address) in K4_Z slurps in a row (type 1) - never in
 *      healthy LV (measured ~60 000 slurps); 4/4 episodes caught after 2 slurps without repeated frames (with trigger (a)
 *      alone at 20: 6x "LV repeats frames").
 * The root cause of the onset (branch 0x12 in 40p) is not addressed here. State in RAM only (lvtest, KONFIG):
 * lvfix_k4 [0] hits, [1] ok (bit0 0 within 200 us), [2] fail, [3] a, [4] b, [5] ms of the last, [6] pre bit0 | 0x34<<8 |
 * state<<16, [7] post, [8] pre pointer - address, [9] us until bit0 0, [10] c, [11] runs >= 40 STOPs (K4 did not help);
 * lvfix_k4h: natural ends of ch4 runs outside FIRE of length 1-3 / 4-7 / 8-11 / (12+ = K4 a). */
#define K4_N 12u
#define K4_Z 2u
static volatile uint32_t lvfix_k4[12] = { 0 }, lvfix_k4h[4] = { 0 };
/* K4R: a dead ch4 during REC = the same HW state as K4 type 1 in LV (ch4 armed, 0 B, pointer = address), created on the
 * LV->REC transition; K4 (a/b/c) is gated by !RECORDING => it survives the whole clip (measured 2 of 1 769 clips: rows 0
 * from STOP 0, E40 ISR 0, stale content into the compression). Detector (i) x1 STOP during REC in an E40 clip: ch4 running,
 * E40 not armed, 0 rows (measured 0 of ~285 000 clean STOPs); (ii) the following ML slurp: ch4 running and pd 0 (K4
 * criterion c). Action: drop frame (i) WITHOUT abort (abort => 0x34 := 3); in (ii) the K4 sequence (final sequence of
 * Canon's write ISR, 348/348 in LV within <= 2 us) BEFORE ML re-arms => ML arms a stopped channel, E40 recovers by itself.
 * Own budget 3/clip, >= 2 frames between hits. Always on (measured with provocation: off => 3/3 dead, on => 1/1 recovered,
 * 0 false hits). Nothing after the power switch. */
static volatile uint32_t lvfix_k4r[16] = { 0 };   /* per clip: [0] 1 = active (constant) [1] STOP with (i) [2] slurp with (ii) [3] hits [4] ok [5] fail [6] max us until bit0 0 [7] dropped [8] pre-state
                                             (bit0 | 0x34 << 8 | 4EE20 << 16) [9] frame of the last hit [10] stuck again within 8 frames [11] budget exhausted
                                             TOTAL: [12] [13] reserved [14] clips with (i) [15] reserved */
static volatile uint32_t k4r_i = 0, k4r_n = 0, k4r_last = 0, k4r_clip = 0;
static volatile uint32_t rs_n;   /* forward declaration (defined below) - clip frame counter for the budget */
static inline uint32_t k4_st(void) { return (MEM(0xC0F04400u) & 1u) | (((uint32_t)shamem_read(0xC0F04434u) & 0xFFu) << 8) | ((MEM(0x4EE20u) & 0xFFu) << 16); }
static void k4_stop(int why)   /* why: 0 = a, 1 = b, 2 = c */
{
    const uint32_t now = (uint32_t)get_ms_clock();
    if (lvfix_k4[5] && now - lvfix_k4[5] < 2000u) return;
    lvfix_k4[0]++; lvfix_k4[why == 2 ? 10 : why ? 4 : 3]++; lvfix_k4[5] = now;
    lvfix_k4[6] = k4_st(); lvfix_k4[8] = MEM(0xC0F04408u) - (uint32_t)shamem_read(0xC0F04408u);
    const int o = cli(); EngDrvOut(0xC0F04404u, 0u); EngDrvOut(0xC0F04434u, 0u); EngDrvOut(0xC0F04400u, 4u); MEM(0x4EE20u) = 0u; sei(o);
    const uint32_t t0 = (uint32_t)get_us_clock(); uint32_t d = 0;
    while ((MEM(0xC0F04400u) & 1u) && (d = (uint32_t)get_us_clock() - t0) < 200u) { }
    lvfix_k4[9] = (uint32_t)get_us_clock() - t0; lvfix_k4[7] = k4_st();
    if (MEM(0xC0F04400u) & 1u) lvfix_k4[2]++; else lvfix_k4[1]++;
}
static uint32_t k4_seq(uint32_t *dt)   /* K4 sequence on a running ch4 (EDMAC is not a locked block); 1 = stopped within 200 us */
{
    const int o = cli(); EngDrvOut(0xC0F04404u, 0u); EngDrvOut(0xC0F04434u, 0u); EngDrvOut(0xC0F04400u, 4u); MEM(0x4EE20u) = 0u; sei(o);
    const uint32_t t0 = (uint32_t)get_us_clock();
    while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - t0) < 200u) { }
    *dt = (uint32_t)get_us_clock() - t0;
    return (MEM(0xC0F04400u) & 1u) ? 0u : 1u;
}
static void k4r_fix(void)   /* K4R (ii): K4 sequence during REC (like k4_stop, own budget and counters) */
{
    if (k4r_n >= 3u || (k4r_n && rs_n - k4r_last < 2u)) { lvfix_k4r[11]++; return; }
    if (k4r_n && rs_n - k4r_last <= 8u) lvfix_k4r[10]++;
    k4r_n++; k4r_last = rs_n; lvfix_k4r[3]++; lvfix_k4r[9] = rs_n; lvfix_k4r[8] = k4_st();
    uint32_t d = 0; const uint32_t ok = k4_seq(&d);
    if (d > lvfix_k4r[6]) lvfix_k4r[6] = d;
    lvfix_k4r[ok ? 4 : 5]++;
}
/* Passive snapshot of the register blocks of ch 0x13/0x14 (C0F26300..7C, C0F26400..7C) + 0x2D328/2C + C0F26808:
 * [0] healthy STOP (~20 s), [1] first hanging STOP (before rewind) => look for a remainder counter (tails L1-L4) and the
 * final healthy p13. */
/* Hang type B (without a late STOP): at the FIRST hanging frame ch4 runs (3/3) and sits at the START of the raw buffer
 * d31a000..d31ae20, while healthy frames with ch4 running are at ~db3xxxx = almost the whole frame => RAW SLURP TIMING MONITOR
 * (ML raw.c raw_lv_vsync => edmac_raw_slurp => ch4): hook on the entry of edmac_raw_slurp (&symbol of the core) = ch4 start
 * time + count; in the STOP ring buffer at every STOP "sl" = us since the last slurp start and "sln" = number of starts since
 * the previous STOP (healthy 1). */
extern void edmac_raw_slurp(void *dst, int w, int h);
static volatile uint32_t slr_t = 0, slr_n = 0; static int slr_ret = -99, slr_inst = 0;
/* ES "early slurp": during REC with preview the ML slurp comes 2.7-4.1 ms after STOP (measured) - state-object vsync_func calls
 * module_exec_cbr(CBR_VSYNC) BEFORE raw_lv_vsync; the stream of the next 3.3K frame starts ~3.7 ms after STOP => a late slurp
 * = shifted RAW / mosaic; 16:9 has no rows to shorten the readout. So during REC (R5) ch4 is armed for the next frame RIGHT in
 * STOP x5 (edmac_raw_slurp into the mlv_lite target buffer = mlvl_next_raw) and the late ML slurp is skipped - the BL
 * edmac_raw_slurp call in raw_lv_vsync is redirected to es_gate. Without early arming es_gate = slr_hook + edmac_raw_slurp. */
extern void raw_lv_vsync(void);
extern WEAK_FUNC(ret_0) uint32_t mlvl_next_raw(void);
/* ES during REC is always on; ES arms only with es_ok (edmac_raw_slurp hook installed). */
#define R5_TTLMAX 39500u   /* REC with preview only when RD end + T_c <= this (us after STOP); measured: 16:9 3.3K breaks from 41.2 ms, OK <= 40.4 */   /* 16:9 Full REC with preview during REC overloads the bus (measured) - experiment only */
static volatile uint32_t es_site = 0, es_ok = 0, es_dst = 0, es_w = 0, es_h = 0, es_ing = 0;
static volatile uint32_t es_arm = 0, es_skip = 0, es_flow = 0, es_lost = 0, es_mis = 0, es_mab = 0, es_busy = 0, es_tmin = 0, es_tmax = 0;
static int es_ret = -99;
/* ES2: 3.3K 16:9 Full REC with preview breaks in CAPTURE: ch4 for the next frame is armed by ES (STOP hook) or by the ML slurp
 * (vsync), both in the Evf task; with a1 they come 0.6-2.3 ms later (slurp measured up to 5.4 ms). With a 4.42 ms blanking ch4
 * misses the start of the frame and the following frames chain up (ES does not arm because ch4 is still running).
 * ES2 = arm ch4 for the next slot right in the ch4 completion ISR (WriteDMACInterrupt FFA028C8 calls the complete CBR in the ISR
 * and restarts channels there itself; Connect/Set/StartEDmac are MMIO only) => arming time = HW end of frame, independent of
 * Evf / vsync / compress_task.
 * Phase: completion >= 20 ms after the last STOP hook (otherwise the frame is shifted => fallback ES / slurp), vsync of the
 * previous frame done (mlvl_next_raw valid), ch4 stopped.
 * ES2b: if ch4 is still writing the old (incomplete) target in the STOP hook, the stream has already ended => abort at once =>
 * ES arms the next frame => only 1 frame is lost instead of a cascade.
 * ES2 + ES2b are always on in 3.3K 16:9 Full clips. Only during REC in R5 (r5_keep); nothing after the power switch. */
static volatile uint32_t es2_n = 0, es2_late = 0, es2_nov = 0, es2_busy = 0, es2_reg = 0, es2_nd0 = 0, es2_vsn = 0xFFFFFFFFu, es2_tarm = 0, es2_dtn = 0, es2_ab_n = 0, es2_ab_f = 0, es2_ab_mv = 0;
static volatile int32_t es2_dtmin = 0, es2_dtmax = 0;
static volatile uint32_t es2_now = 0, es2_act = 0;   /* es2_now = r0_rec_no selected 16:9 full readout with preview (only via ES2); es2_act = this clip (PREPARING -> STOPPED) */
static volatile uint32_t es2_ivn = 0, es2_ivbad = 0, es2_tprev = 0; static volatile int32_t es2_ivmin = 0, es2_ivmax = 0;   /* R2: interval STOP->STOP minus 41 708 us (Evf delay) */
static volatile uint32_t es2_tisr = 0;   /* time of the last ch4 completion ISR (= HW end of frame), reference axis for RD vs. the stream (R5T hw) */
/* Passive probe (1 RAM read of ctx): is VD (Blanking DeadLine sets ctx+0x3C while its handler runs) already set before our
 * START hook? Measured: RD +0.5 ms only when the START hook comes >= ~4.03 ms after the ISR. x3 0x20 = +3C set already at the
 * START hook, 0x40 = +3C set at RD start; counters: VD before START x RD late (> 4.5 ms). */
static volatile uint32_t g1_vdst = 0, g1_vdrd = 0, g1_lvd = 0, g1_lnvd = 0;
static void g1_hnote(uint32_t now, r5t_t *e)   /* called from the engio START hook (once per frame during REC): H = ch4 ISR -> our START hook (us) */
{
    const uint32_t h = now - es2_tisr;
    if (!es2_tisr || h >= 20000u) return;
    g1_hn++; if (h > 3500u) g1_h35++; if (h > 3700u) g1_h37++; if (h > 4000u) g1_h40++; if (h > g1_hmax) g1_hmax = h;
    kc_hnote(h);   /* KC1: histogram of H in 0.25 ms bins */
    if (evf_ctx_ok() && MEM(EVF_CTX + 0x3Cu)) { e->x3 |= 0x20u; g1_vdst++; }
}
static void g1_rdnote(uint32_t now, r5t_t *e)   /* called from e11 at RD start during REC: RD start after the ch4 ISR (us); the next frame's stream starts at ~5.37 ms (measured) */
{
    const uint32_t d = now - es2_tisr;
    if (!es2_tisr || d >= 20000u) return;
    g1_rdn++; if (d > 4500u) g1_rd45++; if (d > 4800u) g1_rd48++; if (d > g1_rdmax) g1_rdmax = d;
    if (!e) return;
    if (evf_ctx_ok() && MEM(EVF_CTX + 0x3Cu)) { e->x3 |= 0x40u; g1_vdrd++; }
    if (d > 4500u) { if (e->x3 & 0x20u) g1_lvd++; else g1_lnvd++; }
}
static volatile uint32_t r0_keepm = 0, r0_lost = 0, r0_lostm = 0; static volatile int32_t r0_ka1 = -1;   /* keep conditions at PREPARING, lost R0 summary */
/* Measured: with the OB 50 shift the stream starts 5.37 ms after the HW end of frame; RD start <= 5.0 ms => frame complete (n 54),
 * 5.1-5.2 ms => ch4 lost 3-12 rows (3/3). => RD starting later than R5_RDLATE us after the ch4 completion ISR = frame without RD
 * (same path as TTL: rollback + rewind, compression does not wait). Only ES2 clips (3.3K 16:9 Full). 0 = off. */
#define R5_RDLATE 5000u   /* us: frames went incomplete (10/10) with RD 5.09-5.16 ms after the ISR, normal clips max 4.45 ms => recording safeguard */
static volatile uint32_t r5_rdlate_n = 0;
/* Pink flash in the preview = preview of a frame that ES2b found incomplete at STOP (ch4 lost 6-12 rows; an odd loss swaps the
 * Bayer phase). RD of this interval reads exactly its slot (r5_done) => incomplete frame without a1 (the preview keeps the last
 * complete frame). Rarer a1 (every 3rd) gave only +5 % write throughput => rejected. Passive: for the first 4 incomplete frames
 * the mean of RAW row 9 (last OB row with OB50) and row 10 (1st image row) + left OB => row 9 looks like image = frame shifted
 * (loss at the start), row 9 black = end missing; reference = 1 complete frame of the clip. */
static volatile uint32_t es2_skrd_n = 0, es2_clip = 0, es2_pk_n = 0, es2_ref_ok = 0, es2_done_dst = 0;
static volatile int32_t es2_pk[4][4], es2_ref[4];   /* [c4 / -1, mean of row 9, row 10, left OB row 300] */
static volatile int32_t es2_pc[4][5]; static volatile uint32_t es2_pc_n = 0, es2_pc_late = 0;   /* incomplete frame: [frame, RD after previous ISR (10 us), START (10 us), HW gate (always 0), fl]; late = RD >= 4.8 ms */
static int es2_rmean(uint32_t base, int y, int x0, int x1, int dx)
{
    if (!base || y < 0 || y >= (int)raw_info.height || x1 > (int)raw_info.width || x1 <= x0 || dx <= 0) return -1;
    uint32_t sum = 0, n = 0; void *b = (void *)((base & 0x1FFFFFFFu) | 0x40000000u);   /* uncached alias (the slot was written by DMA) */
    for (int x = x0; x < x1; x += dx) { sum += (uint32_t)raw_get_pixel_ex(b, x, y); n++; }
    return n ? (int)(sum / n) : -1;
}
static void es2_rsample(volatile int32_t *q, uint32_t base, int32_t c4) { q[0] = c4; q[1] = es2_rmean(base, 9, 200, 3200, 100); q[2] = es2_rmean(base, 10, 200, 3200, 100); q[3] = es2_rmean(base, 300, 16, 136, 8); }
static void es2_cbr(void *ctx)   /* ISR WriteDMACInterrupt(4): ch4 finished a frame */
{
    (void)ctx;
    if (!es2_act || fx_pwr_ev || !es_ok || !r5_keep || !RECORDING || !es_w || !es_h) return;
    const uint32_t now = (uint32_t)get_us_clock();
    es2_tisr = now | 1u;
    if (!r0_tstop || (int32_t)(now - r0_tstop) < 20000) { es2_late++; return; }   /* completed only AFTER this frame's STOP hook => shifted => fallback path */
    if (es2_vsn != r0_n) { es2_nov++; return; }   /* previous frame's vsync not done yet => mlv_lite target unknown */
    if (MEM(0xC0F04400u) & 1u) { es2_busy++; return; }   /* never re-arm a running ch4 (it can freeze LV, see the edmac_raw_slurp hook note) */
    const uint32_t nd = mlvl_next_raw();
    if (!nd) { es2_nd0++; return; }   /* buffer_full / end of REC */
    struct edmac_info in; memset(&in, 0, sizeof(in)); in.xb = es_w; in.yb = es_h - 1u;   /* same as ML edmac_raw_slurp (without its CBR) */
    ConnectWriteEDmac(4u, 0u); SetEDmac(4u, (void *)nd, &in, EDMAC_8_BYTES_PER_TRANSFER); StartEDmac(4u, 0);
    es2_done_dst = sw_dst4;   /* slot of the frame just completed (complete) = reference */
    es_dst = nd & 0x1FFFFFFFu; sw_dst4 = nd; es2_tarm = now | 1u; es2_n++;   /* es_gate: ch4 = our target => the ML slurp skips; sw_rows measures against it */
}
static inline void es2_reg_cbr(void) { if (es2_act && r5_keep && RECORDING && !fx_pwr_ev) { RegisterEDmacCompleteCBR(4, es2_cbr, 0); es2_reg++; } }   /* ML overwrites it on each of its slurps */
/* E40: 3x3 40p (crop_rec row id 1, 39 fps: A 397 / B 1551; lvfix_on 0) during REC: broken frames = ch4 armed LATE (the ML slurp
 * comes only after the stream starts: slurp median 2.65 ms after STOP for fl4 frames vs 2.26 ms, above 2.63 ms 100 % fl4; the tail
 * grows with bit depth) => frame without its start.
 * E40 = ES2 for x1: arm ch4 for the next mlv_lite slot (mlvl_next_raw = target of the next vsync, double buffer) right in the ch4
 * completion ISR; es_gate then makes the ML slurp skip. Target and moment of the data write stay the same (the stream starts only
 * after STOP), only WHEN ch4 is programmed changes. Phase: completion >= 20 ms after the x1 STOP (otherwise late frame => fallback
 * ML slurp), vsync of this frame done (e40_vsn), ch4 stopped. Height = Canon lv_raw_height = stream height (src/raw.c).
 * Always on (constant). Measured ABAB: fl4 1/10 293 vs 169/9 491 STOPs, compression 0/65 vs 3/59 clips, LCD Y 46/46.
 * E40 does not remove the phase-1/2 lock (see F-E below); the HeadError itself is fixed by the 39 fps timing (B 1551).
 * Counters lvfix_e40[] = read-only state for lvtest (REC+ E40, phase-1/2 detector) and lvdbg. Nothing after the power switch
 * (fx_pwr_ev). */
static volatile uint32_t lvfix_e40[20] = { 0 };   /* [0] 1 = E40 constant [1] E40 clip [2] ISR [3] armed [4] late (< 20 ms after STOP) [5] no vsync [6] ch4 running [7] nd 0
                                               [8] x1 STOPs during REC [9] STOP with our arming (ch4 waiting)
                                               [10] STOP with arming, ch4 stopped [11] ML slurp skipped [12] ML slurp normal
                                               [13] min arming after STOP (us) [14] max
                                               [15] STOP with ch4 without our arming (fl 4 / 8)
                                               [16] F-E: ISR rejected (last STOP fl 4/8) [17..19] reserved */
/* F-E: E40 assumes that ch4 completion = end of frame. In the phase-1/2 lock (Canon HeadError 2-cycle) this does not hold: a
 * capture armed by the ML slurp after the stream start is skewed and ends in the MIDDLE of the next frame => E40 armed from a
 * completion 20.0-24.24 ms after STOP => the next capture spans two frames => BROKEN in 2/3 of the lock (measured). Clean arming
 * is always >= 24 016 us and always after a STOP "E" (our arming waits) or "H" (ch4 stopped) (measured, 331 clips); time alone
 * cannot separate them (overlap 24.0-24.24) => the state of the last STOP decides: after a STOP with ch4 running without our
 * arming (fl 4/8) do not arm in this interval (ML slurp as L0). The lock does not go away (F_LATE still CHYBA), only the clip is
 * not BROKEN. */
static volatile uint32_t e40_act = 0, e40_sn = 0, e40_vsn = 0xFFFFFFFFu, e40_tstop = 0, e40_tarm = 0, e40_ok = 0;
/* ES720 (FX831): ES for the Canon 720p 3x3 HFR presets during REC — arm ch4 for the next mlv_lite slot
 * right at the 720p STOP list instead of the late ML slurp (vsync_func runs only after Canon's whole ReadOutDone handler [K state-object.c:194-210], 1.8-3.4 ms
 * after STOP, while the next stream starts T_d 3.02 (59.94) / 3.11 (48) / 3.18 (50) / > 3.24 (45) ms after STOP [M FX822 TIM fit, 2 estimates]; LV share of late
 * slurps vs clips with -3: < 0.15 0/24, > 0.40 25/32 + all 4 dead clips [M 100 clips FX827-FX830]). Constant since FX835: FX831-FX834 [M] ABAB 48p -3 5/0/7 (live re-arms
 * 5/0/6), with ES720 0 errors / 0 live re-arms / 0 dead clips in all four presets incl. the 59.94 20 s REC (1 235 frames), our ch4 running at the next STOP 0 of > 3 600
 * armings. The same arming in LV (ES720-LV, FX834) hurt the LCD (DEAD END #59) => REC only. */
volatile uint32_t lvfix_es720[20];   /* per clip (PREPARING): [0] 1 = constant [1] clip active [2] 720p STOPs during REC [3] no vsync since the last STOP [4] OUR ch4 still running
                                      * at STOP (premise "done at STOP" fails) [5] foreign ch4 running at STOP (late ML slurp / lock) [6] nd 0 [7] armed at STOP [8] max / [9] sum us of
                                      * the arming [10] shadow 04408 != target after arming [11] ML slurp skipped (es_gate) [12] running ch4 finished within the wait
                                      * [13] aborted (stood still) [14] abort did not take [15] 0 B ch4 at STOP (left to K4 in the ML slurp) [16] K4 at the ML slurp [17] of them stopped
                                      * [18] K4 budget exhausted [19] max us of c4_stop_abort at STOP; lvtest declares the same size */
static volatile uint32_t es720_act = 0, es720_sn = 0, es720_vsn = 0xFFFFFFFFu, es720_armed = 0, es720_k4n = 0, es720_k4l = 0;
static void e40_cbr(void *ctx)   /* ISR WriteDMACInterrupt(4): ch4 finished a frame (3x3 40p during REC), like es2_cbr */
{
    (void)ctx;
    if (!e40_act || fx_pwr_ev || !es_ok || !RECORDING || !es_w || !es_h) return;
    const uint32_t now = (uint32_t)get_us_clock();
    lvfix_e40[2]++;
    if (!e40_tstop || now - e40_tstop < 20000u) { lvfix_e40[4]++; return; }   /* completed only after this frame's STOP => late => ML slurp */
    if (!e40_ok) { lvfix_e40[16]++; return; }   /* F-E: last STOP fl 4/8 => a skewed capture is completing => do not arm (ML slurp) */
    if (e40_vsn != e40_sn) { lvfix_e40[5]++; return; }   /* this frame's vsync not done yet => mlv_lite target unknown */
    if (MEM(0xC0F04400u) & 1u) { lvfix_e40[6]++; return; }   /* never re-arm a running ch4 */
    const uint32_t nd = mlvl_next_raw();
    if (!nd) { lvfix_e40[7]++; return; }   /* buffer_full / end of REC */
    struct edmac_info in; memset(&in, 0, sizeof(in)); in.xb = es_w; in.yb = es_h - 1u;   /* same as ML edmac_raw_slurp (without its empty CBR) */
    ConnectWriteEDmac(4u, 0u); SetEDmac(4u, (void *)nd, &in, EDMAC_8_BYTES_PER_TRANSFER); StartEDmac(4u, 0);
    es_dst = nd & 0x1FFFFFFFu; sw_dst4 = nd; e40_tarm = now | 1u; lvfix_e40[3]++;   /* es_gate: ch4 = our target => the ML slurp skips; sw_rows measures against it */
    { const uint32_t d = now - e40_tstop; if (d < lvfix_e40[13]) lvfix_e40[13] = d; if (d > lvfix_e40[14]) lvfix_e40[14] = d; }
}
static inline void e40_reg_cbr(void) { if (e40_act && RECORDING && !fx_pwr_ev) RegisterEDmacCompleteCBR(4, e40_cbr, 0); }   /* ML overwrites it on each of its slurps */
/* A3 (5.7K 2.46 at 23.976 outside REC, with the Canon preview, the 1x3 live preview or the preview from RAM): crop_rec 2.46 has
 * HEAD3 = RAW end - 24 rows and B 2600 (row 16.04 us). Measured per x1 STOP: the next sensor stream starts ~2.95 ms after the STOP;
 * with the Canon preview the ML slurp (ch4 arming) comes 2.8..3.1 ms after the STOP and an aligned capture completes ~0.17 ms before
 * the next STOP (ch4 stopped at the STOP). With the preview from RAM our START hook and RD start run first and the slurp comes
 * 3.25..4.06 ms after the STOP: ch4 starts inside the stream, holds 2309..2359 of 2400 rows at the next STOP (rows lost correlate
 * with the slurp time, r = -0.96, ~1 row per 20 us) and SLW aborts it at the slurp => every frame shifted by a varying number of
 * rows (odd = Bayer phase) => flickering colour mosaic.
 * Passive timeline per x1 STOP (ring a3_r, read by lvtest): ch4 rows at the STOP and at the slurp, and the times after the STOP of
 * our START hook, RD start / end, the ML slurp and the ch4 completion (ISR).
 * Lever lvfix_a3_arm (default 0, set by lvtest): with the preview from RAM arm ch4 at the x1 STOP itself (no stream flows until
 * ~2.95 ms later), like ML edmac_raw_slurp to the target of its last slurp; a capture still running at the STOP started inside
 * the stream and is aborted first. es_gate then skips the ML slurp (ch4 = our arming), so SLW does not touch it.
 * Nothing after the power switch. */
#define A3_TAIL 32u     /* rows: counted as aligned at the x1 STOP (1x3 REC measured: normal >= 2375 of 2400) */
#define A3_WIN  1500u   /* us: completion right after the x1 STOP */
#define A3_RN   64u
typedef struct { uint16_t r0, rsl, tin, trd, trde, tsl, tc; uint8_t fl, nc; } a3e_t;   /* times in us after the x1 STOP, 0xFFFF = none */
#define A3F_RUN0  1u   /* ch4 running at the STOP */
#define A3F_RUNSL 2u   /* ch4 running at the ML slurp */
#define A3F_SLWAB 4u   /* SLW aborted ch4 at the slurp */
#define A3F_OG2   8u   /* preview from RAM running */
#define A3F_FIRE 16u   /* 1x3 live preview (FIRE) running */
#define A3F_ARM  32u   /* ch4 armed by us at this STOP (lvfix_a3_arm) */
#define A3F_ABST 64u   /* a capture still running at the STOP was aborted before arming */
#define A3F_REC 128u   /* x1 STOP during REC */
static volatile uint32_t a3_on = 0;   /* og2_tick: 2.46 23.976 mode, LV x1, no live 1x3 preview, no player */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_a3_arm = 1;   /* arm ch4 at the x1 STOP with the 2.46 preview from RAM (decided [M FX951 + FX952]: with OG2PF 0/693 lost) */
/* ES246 (lever lvfix_es246, default 0, set by lvtest): during REC with the 2.46 preview from RAM held over REC (og2_rec) the late ML
 * slurp has the same problem as outside REC (capture starting inside the stream => shifted frame IN THE CLIP, the RD previews the same
 * buffer). ES246 = ES720 for this mode: at the x1 STOP arm ch4 for the next mlv_lite slot (mlvl_next_raw, vsync since the last STOP
 * done), a capture still running at the STOP goes through c4_stop_abort (counted as a torn record), es_gate skips the ML slurp;
 * the same lever enables OG2PF during REC (earlier Canon START). The fl logic of sw_stop_wait is skipped for an armed STOP (it
 * would abort our fresh arming as "too early"). */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og5sk = 0;   /* lever (lvtest): 2.46 during REC no RD reservation when the deadline is before OG5_RDNEED */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og5to = 1;   /* default 1 (measured: 0 waits ended before the deadline, the preview RD is cut only in the bottom black band) */
/* OG5RZ (lever lvfix_og5rz, 2.46 only): reserve between the compression end and the next STOP OG5_REZ_A3 instead of OG5_REZ => the RD
 * deadline ~1.5 ms later. Measured (2.46 during REC): with the 12.7 ms deadline the RD reaches its end in only ~10 % of frames (cut in the
 * bottom black band); after a cut RD (and with no RD at all) the next Canon START comes 150-500 us later (median, 12 of 12 clips) - the
 * SSLT start waits for the unfinished pyramid write - and a START later than ~2.2 ms (START hook after the x1 STOP) loses the first rows
 * of the next capture (odd loss = Bayer phase swap = pink frame, in the preview and in the clip). */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og5rz = 0;
/* OG5RS (lever lvfix_og5rs, 2.46 during REC only): the RD start chain (e11) is armed from the START list (rov hook FF95C2F8, one HP
 * timer OG5RS_US later) instead of the 50 us HP poll from C0F42000=1. Measured (RAM preview vs Canon preview, same run): x1 STOP -> list
 * 452FA8 costs the RAM preview only +40 us (Canon waits on hardware there and absorbs our delay), 452FA8 -> START list +440..560 us
 * every frame: our latch and START hook bodies ~160 us, the rest Canon code running slower while the e11 poll ticks and the RD runs
 * (START list = RD start + 142 us, correlation 0.99). Canon does not wait between C0F42000=1 and the START list and StartEDmac(0x13)
 * comes before the START list (ROM) => ch13 already runs when the timer fires; the Canon start order (ch13 -> Shrek -> RD) is kept. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og5rs = 0;
#define OG5RS_US 40u
/* OG2PFS (lever lvfix_og2pfs, during REC only): the OG2PF prefilter continues after C0F42000=1 until the START list for the registers our
 * engio path never rewrites; C0F38 / C0F08 / C0F05 / E14 (e12 mapping) and C0F42000 / C0F380F0 still pass => only the overhead goes. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og2pfs = 0;
/* OG5RV (lever lvfix_og5rv, with og5rs): the RD start chain is armed from the VD list 33C38 instead of the START list. Measured: a skipped
 * frame (Blanking DeadLine) is preceded by the evfReadOutDone handler still running at list 33C38 (47 of 54, otherwise 0 of 198), and the
 * handler still runs at our RD start in every frame => the RD start (ISR + RAW read competing for memory) moves out of the handler. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og5rv = 0;
static volatile uint32_t og5rv_c = 0;   /* RD chains armed at list 33C38 */
/* OG6RW (lever lvfix_og6rw, 2.46 during REC): when the deadline cancels the RD (og2_ttl_wait, compression task), ch13/14 (Shrek output, left
 * waiting for the rest of the frame) are rewound right there instead of at the next SSLT stop. Measured: our SSLT stop hook costs 136 us
 * in steady REC (14 us in the first frames, before the deadline cuts start), inside the Canon handler whose overrun skips the frame. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og6rw = 0;
/* OG7ED (lever lvfix_og7ed, 2.46 during REC with og5rs): SetEDmac of the RD channel moves from the START hook (50 us inside the Canon
 * handler, measured) to the RD start (e11_go, after the START list or at the VD list with og5rv), right before StartEDmac. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og7ed = 0;
static volatile uint32_t og7_pend = 0, og7_src = 0, og7_c[3];   /* [0] deferred at the START hook [1] set at the RD start [2] overwritten unused */
static struct edmac_info *volatile og7_inf = 0;
/* OG8C4 (lever lvfix_og8c4, 2.46 during REC, es246_arm): ch4 setup without the Canon calls, writing only what differs.
 * ConnectWriteEDmac(4, 0) (ROM FFA02E64) writes 0 to C0F05010; SetEDmac (FFA02DB8 -> FFA02C84) writes the 8 size registers
 * base+0x0C..0x28 computed from edmac_info, the flags base+4 = (table word & ~0xE0001007) | flags (table word 0x4EDA0 + ch * 32 + 4
 * updated) and the address base+8 (bit 30 cleared), each through FF290C80 = the register and its shadow MEM(0x29B84) | (reg & 0x3FFFF),
 * then clears the state word 0x4EDA0 + ch * 32. The replica computes the same values and writes a register (+ shadow) only where its
 * shadow differs; the address and the state word always. The register writes are the cost (~2 us each through the bus). */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og8c4 = 0;
/* OG9PF (lever lvfix_og9pf, 2.46 preview from RAM during REC): the engio hook returns at once for Canon writes that engio_hook_b does
 * not use during REC (it maps only C0F38xxx / C0F08xxx / C0F05xxx / E14 and acts on C0F42000; everything else ends at its RECORDING
 * return). Measured (A3G, Canon preview vs preview from RAM): each Canon write after C0F42000=1 costs ~3 us more through the full path. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og9pf = 0;
static volatile uint32_t og9_c[2];   /* [0] returned at once [1] passed (REC, og2) */
/* OG10LS (lever lvfix_og10ls, 2.46 preview from RAM during REC): the latch hook rewrites its register set every frame (~26 MMIO writes,
 * ~2 us each, inside the STOP->START window). With the lever a config register is written only when our value changed, Canon wrote it
 * since our last write (single writes: mark in the engio hook; any path with a new value: Canon shadow changed) or the table is new
 * (activation, gap > 150 ms = LV restart / skipped frames). Command registers are always written (wl_w). */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og10ls = 0;
#define OGL_N 64u
static uint32_t ogl_a[OGL_N], ogl_v[OGL_N], ogl_s[OGL_N], ogl_n[OGL_N]; static uint8_t ogl_d[OGL_N];
static volatile uint32_t ogl_c[6];   /* [0] latch frames [1] written [2] skipped [3] Canon marks (engio) [4] Canon shadow changed [5] table clears */
static volatile uint32_t ogl_was = 0, ogl_on = 0, ogl_t = 0;
static void ogl_clear(void) { for (uint32_t i = 0; i < OGL_N; i++) { ogl_a[i] = 0; ogl_v[i] = 0; ogl_s[i] = 0; ogl_d[i] = 0; } }
static inline void ogl_mark(uint32_t a)   /* engio: Canon writes a register of the set => dirty */
{
    uint32_t h = ((a >> 2) ^ (a >> 9)) & (OGL_N - 1u);
    for (uint32_t k = 0; k < 8u; k++, h = (h + 1u) & (OGL_N - 1u)) {
        if (ogl_a[h] == a) { ogl_d[h] = 1u; ogl_n[h]++; ogl_c[3]++; return; }
        if (!ogl_a[h]) return; }
}
static volatile uint32_t og8_c[4];    /* [0] arms by the replica [1] of them with a register rewritten [2] OR mask of rewritten indices [3] max us */
static volatile uint32_t og8_n[10];   /* rewrites per register: 0x0C 0x10 0x14 0x18 0x1C 0x20 0x24 0x28, 0x04 flags, C0F05010 connection */
static volatile uint32_t og6rw_c[4];   /* [0] rewinds at the deadline [1] of them failed (still running) [2] max us [3] rewinds at the SSLT stop during REC */
static volatile uint32_t og2pfs_c[2];   /* [0] engio filtered after C0F42000=1 [1] passed (mapped registers) */
static volatile uint32_t og5rs_pend = 0, og5rs_c[4];   /* e11 frame tag waiting for the START list; [0] pending set in the START hook
                                                        * [1] timer armed at the START list [2] dropped (x1 STOP / stale tag) [3] HP timer error */
void lvfix_og5rs_stat(uint32_t *o) { for (int k = 0; k < 4; k++) o[k] = og5rs_c[k]; o[4] = lvfix_og5rs; o[5] = og2pfs_c[0]; o[6] = og2pfs_c[1]; o[7] = lvfix_og2pfs; o[8] = og5rv_c; o[9] = lvfix_og5rv; for (int k = 0; k < 4; k++) o[10 + k] = og6rw_c[k]; o[14] = lvfix_og6rw; for (int k = 0; k < 3; k++) o[15 + k] = og7_c[k]; o[18] = lvfix_og7ed; for (int k = 0; k < 4; k++) o[19 + k] = og8_c[k]; o[23] = lvfix_og8c4; for (int k = 0; k < 10; k++) o[24 + k] = og8_n[k]; o[34] = og9_c[0]; o[35] = og9_c[1]; o[36] = lvfix_og9pf;
    o[37] = lvfix_og10ls; for (int k = 0; k < 6; k++) o[38 + k] = ogl_c[k];
    uint32_t used = 0; for (uint32_t i = 0; i < OGL_N; i++) if (ogl_n[i]) used++;
    o[44] = used; for (int k = 0; k < 8; k++) { uint32_t b = OGL_N; for (uint32_t i = 0; i < OGL_N; i++) { int dup = 0; for (int m = 0; m < k; m++) if (o[45 + 2 * m] == ogl_a[i]) dup = 1;
        if (!dup && ogl_n[i] && (b == OGL_N || ogl_n[i] > ogl_n[b])) b = i; }   /* 8 registers with the most Canon marks */
        o[45 + 2 * k] = b < OGL_N ? ogl_a[b] : 0u; o[46 + 2 * k] = b < OGL_N ? ogl_n[b] : 0u; } }   /* lvtest (61 words) */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_es246 = 1;   /* default 1: without it the late ML slurp tears recorded frames (2 per 5 s clip, measured) */
static volatile uint32_t es246_sn = 0, es246_vsn = 0xFFFFFFFFu;   /* x1 STOPs in the 2.46 mode / value at the last vsync (es_gate) */
static volatile uint32_t a3_cr[12];   /* during REC (reset with A3): [0] STOPs during REC with ES246 [1] armed [2] torn = our capture still waiting at the STOP => aborted
                                       * [3] running capture finished within the wait [4] abort did not take [5] no vsync since the last STOP [6] nd 0 / no ML slurp yet
                                       * [7] 0 B ch4 at the STOP (normal logic) [8] max us of the arming [9] STOPs during REC (all) [10] ch4 running at a REC STOP [11] reserved */
static volatile uint32_t a3_reconly = 0, a3_sawrec = 0, a3_hold = 0;   /* lvtest REC mode: timeline of the first A3_RN REC frames only, frozen until the next reset */
static volatile a3e_t a3_dummy;   /* entry for arming while the ring is not written */
static uint32_t es246_arm(volatile a3e_t *e, uint32_t run, uint32_t t0, uint32_t vs);   /* defined before sw_stop_wait (needs c4_stop_abort) */
/* ES246P (lever lvfix_es246p): arm ch4 for the next mlv_lite slot already in the ch4 completion ISR (~0.3 ms before STOP), as ES2 / E40 do.
 * Measured (2.46 during REC): a capture loses the first 1-51 rows of the stream when Canon START comes later than ~2.83-2.9 ms after STOP
 * (an odd loss swaps the Bayer phase = pink frame); our STOP processing incl. the ES246 arming adds 145-180 us (median) before Canon
 * runs its STOP->START window. The STOP hook then only checks that the pre-armed ch4 still waits with 0 rows. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_es246p = 0;   /* measured: no earlier Canon START, more torn captures (79 vs 43 in 4 clips) => stays 0 */
static volatile uint32_t es246p_arm = 0, es246p_tstop = 0;   /* ch4 armed by the completion ISR for the coming STOP (cleared in a3_stop) / time of the last x1 STOP */
static volatile uint32_t es246p_c[8];   /* [0] ISR arms [1] completion < 20 ms after STOP [2] no vsync [3] ch4 running [4] no target [5] pre-armed ch4 had rows at the STOP
                                       * [6] pre-armed ch4 stopped at the STOP [7] pre-armed ch4 waiting at the STOP (OK); reset with A3 */
static void es246p_isr(void);   /* defined after es246_arm */
static volatile uint32_t a3_dst = 0;  /* target of the last ML slurp in this mode (es_gate); 0 = not known (og2_tick clears it outside the mode) */
static volatile uint32_t a3_c[20];    /* [0] x1 STOPs [1] aligned (rows >= h - A3_TAIL) [2] fewer rows [3] ch4 stopped at STOP [4] rows invalid [5] slurps
                                       * [6] min / [7] max slurp us after STOP [8] ch4 running at the slurp [9] completions [10] of them < A3_WIN after STOP
                                       * [11] SLW aborts [12] completions before the slurp [13] reserved [14] min / [15] max rows at STOP
                                       * [16] armed by us at the STOP [17] of them after aborting a running capture [18] arming not possible
                                       * [19] ML slurps skipped (ch4 = our arming) */
static volatile a3e_t a3_r[A3_RN];
static volatile uint32_t a3_ri = 0, a3_tstop = 0;
/* A3X (passive recon): axis of the Canon engio lists in the STOP->START window per ring entry (time after the x1 STOP of every list
 * passing rov_hook, also the ones OG2PF filters) + evf ctx bits at our START hook; RAM reads only. Goal: where the ~0.4 ms that the RAM
 * session adds to the Canon window goes (fast frames 1-4 of a clip vs the rest; torn captures = Blanking DeadLine, 16 clips 1:1). */
#define A3X_N    32u     /* lists per frame (+ marks of our hooks: 0xA0 end of our x1 STOP hook, 0xA1 / 0xA2 latch hook e2_hookA start / end, 0xA3 end of our START hook;
                          * 0xA4 latch C0F380F0=0 / 0xA5 C0F42000=1 / 0xA6 SSLT stop C0F42000=0x80000000 at the entry of engio_hook, also with
                          * the Canon preview; 0xA7 end of our hook of the SSLT stop during REC; 0xA8 / 0xA9 around es246_arm in the STOP
                          * hook, 0xAA after the block A->B copy in the latch hook, 0xAB / 0xAC around SetEDmac(E18) in the START hook,
                          * 0xAD / 0xAE around it at the RD start with og7ed, 0xAF / 0xB0 around the ch4 setup in es246_arm) */
#define A3X_LN   32u     /* distinct list addresses (id 255 = table full) */
#define A3X_TMAX 6000u   /* us after the x1 STOP */
static volatile uint16_t a3x_t[A3_RN][A3X_N];
static volatile uint8_t a3x_id[A3_RN][A3X_N], a3x_n[A3_RN], a3x_k[A3_RN];
static volatile uint32_t a3x_ec = 0, a3x_e0 = 0;   /* engio calls (every call of engio_hook) / value at the last x1 STOP */
static volatile uint8_t a3x_tk[A3_RN];   /* e11 ticks of the frame chain at the RD start (255 = more) */
static volatile uint8_t a3x_ein[A3_RN], a3x_est[A3_RN];   /* engio calls from the x1 STOP to our START hook / to the START list (255 = more) */
static volatile uint8_t a3x_w[A3_RN];   /* card write running (mlv_lite write_frames): 1 CF / 2 SD at the x1 STOP, 4 CF / 8 SD at the START list;
                                         * Canon handler running (EVF ctx+0x38) 16 at our RD start / 32 at list 33C38; SSLT done flags 64 / 128 at our START hook */
static volatile uint32_t a3x_la[A3X_LN], a3x_lan = 0, a3x_ctx = 0;
static inline void a3x_note(uint32_t a)   /* rov_hook: every engio list (RAM only) */
{
    if (!a3_on || a3_hold || !a3_ri || !a3_tstop) return;
    const uint32_t d = (uint32_t)get_us_clock() - a3_tstop;
    if (d >= A3X_TMAX) return;
    const uint32_t i = (a3_ri - 1u) % A3_RN, n = a3x_n[i];
    if (((a ^ 0xFF95C2F8u) & 0x0FFFFFFFu) == 0u) {   /* START list: card write, engio calls since the x1 STOP */
        if (&mlvl_wbusy[0] != 0) a3x_w[i] |= (uint8_t)((mlvl_wbusy[0] ? 4u : 0u) | (mlvl_wbusy[1] ? 8u : 0u));
        if (!a3x_est[i]) { const uint32_t c = a3x_ec - a3x_e0; a3x_est[i] = (uint8_t)(c > 255u ? 255u : c ? c : 1u); } }
    else if ((a & 0x0FFFFFFFu) == 0x00033C38u && a3x_ctx && (MEM(a3x_ctx + 0x38u) & 1u)) a3x_w[i] |= 32u;   /* list 33C38: Canon handler still running */
    if (n >= A3X_N) return;
    a &= 0x0FFFFFFFu;
    uint32_t k = 0;
    while (k < a3x_lan && a3x_la[k] != a) k++;
    if (k == a3x_lan) { if (k < A3X_LN) { a3x_la[k] = a; a3x_lan = k + 1u; } else k = 255u; }
    a3x_id[i][n] = (uint8_t)k; a3x_t[i][n] = (uint16_t)d; a3x_n[i] = (uint8_t)(n + 1u);
}
/* A3G (passive, A3 measurement on): every Canon engio write (EngDrvOut = our engio hook entry) from the latch (C0F380F0 = 0) to the START
 * list, every 4th x1 STOP; 16 sampled frames x 64 writes: us after the x1 STOP + register. Same time base as A3X. */
#define A3G_S 16u
#define A3G_N 64u
static volatile uint16_t a3g_t[A3G_S][A3G_N], a3g_n[A3G_S];
static volatile uint32_t a3g_r[A3G_S][A3G_N], a3g_sq[A3G_S], a3g_on = 0, a3g_cur = 0;
static inline void a3g_note(uint32_t r, uint32_t v)   /* engio hook entry */
{
    if (!a3g_on) {
        if (r != 0xC0F380F0u || v != 0u || !a3_on || a3_hold || !a3_ri || !a3_tstop || ((a3_ri - 1u) & 3u)) return;
        const uint32_t s = ((a3_ri - 1u) >> 2) % A3G_S; a3g_n[s] = 0; a3g_sq[s] = a3_ri; a3g_cur = s; a3g_on = 1u;   /* latch of a sampled frame */
    }
    const uint32_t s = a3g_cur, n = a3g_n[s];
    if (n >= A3G_N) return;
    const uint32_t d = (uint32_t)get_us_clock() - a3_tstop;
    if (d >= 0xFFFFu) { a3g_on = 0; return; }
    a3g_t[s][n] = (uint16_t)d; a3g_r[s][n] = r; a3g_n[s] = (uint16_t)(n + 1u);
}
static volatile uint32_t a3_hin[16], a3_hrd[16], a3_hrl[16];   /* A3H (all x1 STOPs since the reset): our START hook / RD start after the STOP in bins of
                                                                * 75 us from 2000 us (0 = below 2075, 15 = from 3125); a3_hrl = RD bin of a frame whose capture
                                                                * armed by us at its STOP was still running at the next STOP (lost the start of the stream) */
static inline uint32_t a3_bin(uint32_t t) { return t < 2000u ? 0u : t >= 3125u ? 15u : (t - 2000u) / 75u; }
static void a3_reset(void)
{
    const int o = cli();
    for (int k = 0; k < 20; k++) a3_c[k] = 0;
    for (int k = 0; k < 16; k++) { a3_hin[k] = 0; a3_hrd[k] = 0; a3_hrl[k] = 0; }
    for (int k = 0; k < 12; k++) a3_cr[k] = 0;
    for (int k = 0; k < 8; k++) es246p_c[k] = 0;
    a3_reconly = 0; a3_sawrec = 0; a3_hold = 0;
    a3_c[6] = 0xFFFFFFFFu; a3_c[14] = 0xFFFFFFFFu; a3_tstop = 0; a3_ri = 0;
    memset((void *)a3_r, 0, sizeof(a3_r));
    for (uint32_t k = 0; k < A3_RN; k++) { a3x_n[k] = 0; a3x_k[k] = 0; a3x_w[k] = 0; a3x_ein[k] = 0; a3x_est[k] = 0; a3x_tk[k] = 0; }
    for (int k = 0; k < 4; k++) og5rs_c[k] = 0;
    og2pfs_c[0] = 0; og2pfs_c[1] = 0; og5rv_c = 0; for (int k = 0; k < 4; k++) og6rw_c[k] = 0; for (int k = 0; k < 3; k++) og7_c[k] = 0; for (int k = 0; k < 4; k++) og8_c[k] = 0; for (int k = 0; k < 10; k++) og8_n[k] = 0; og9_c[0] = 0; og9_c[1] = 0; for (int k = 0; k < 6; k++) ogl_c[k] = 0; for (uint32_t i = 0; i < OGL_N; i++) ogl_n[i] = 0;
    a3x_lan = 0; a3x_ctx = evf_ctx_find();   /* A3X: ctx of the VD CBR FF16AB00 (RAM table 0x5670C, read only) */
    sei(o);
}
static inline volatile a3e_t *a3_cur(uint32_t now, uint32_t *d)   /* entry of the last x1 STOP and the time since it (0 = none / older than 60 ms) */
{
    if (!a3_tstop || !a3_ri) return 0;
    const uint32_t t = now - a3_tstop;
    if (t >= 45000u) return 0;   /* period 41.7 ms: older = a STOP that was not logged (REC mode / hold) */
    *d = t;
    return &a3_r[(a3_ri - 1u) % A3_RN];
}
static void a3_cbr(void *ctx)   /* ISR WriteDMACInterrupt(4): ch4 finished a capture (count only) */
{
    (void)ctx;
    if (lvfix_es246p && lvfix_es246 && og2_on && og2_rec && RECORDING && a3_on && !fx_pwr_ev) es246p_isr();   /* before the ring hold: every frame of the clip */
    if (fx_pwr_ev || !a3_on || a3_hold) return;   /* also during REC (passive) */
    uint32_t d = 0;
    volatile a3e_t *e = a3_cur((uint32_t)get_us_clock(), &d);
    a3_c[9]++;
    if (!e) return;
    if (d < A3_WIN) a3_c[10]++;
    if (e->tc == 0xFFFFu) { e->tc = (uint16_t)d; if (e->tsl == 0xFFFFu) a3_c[12]++; }
    if (e->nc < 255u) e->nc++;
}
static inline void a3_reg_cbr(void) { if (a3_on && !fx_pwr_ev) RegisterEDmacCompleteCBR(4, a3_cbr, 0); }   /* ML overwrites it on each of its slurps (its own CBR is empty) */
static inline void a3_mark(int k)   /* 0 = our START hook (e2_hook_in), 1 = RD start, 2 = RD end */
{
    if (!a3_on || fx_pwr_ev || a3_hold) return;
    uint32_t d = 0;
    volatile a3e_t *e = a3_cur((uint32_t)get_us_clock(), &d);
    if (!e) return;
    volatile uint16_t *f = k == 0 ? &e->tin : k == 1 ? &e->trd : &e->trde;
    if (*f != 0xFFFFu) return;
    *f = (uint16_t)d;
    if (k == 0 && a3x_ctx) { const uint32_t c = a3x_ctx, h = MEM(c + 0x2Cu);   /* A3X: handler running / DeadLine flag / skip history b0 b1 */
        a3x_k[(a3_ri - 1u) % A3_RN] = (uint8_t)(0x80u | (MEM(c + 0x38u) & 1u) | ((MEM(c + 0x3Cu) & 1u) << 1) | ((h & 3u) << 2)); }
    if (k == 0) { const uint32_t i = (a3_ri - 1u) % A3_RN, c = a3x_ec - a3x_e0;   /* A3X: engio calls since the x1 STOP; SSLT ch 0x13 / 0x14 done flags (RAM) */
        a3x_ein[i] = (uint8_t)(c > 255u ? 255u : c ? c : 1u); a3x_w[i] |= (uint8_t)((MEM(0x0002D328u) ? 64u : 0u) | (MEM(0x0002D32Cu) ? 128u : 0u)); }
}
static inline void a3_slurp_note(void *dst)   /* es_gate (ML vsync): slurp target, time after the x1 STOP, ch4 state */
{
    if (!a3_on || fx_pwr_ev) return;
    if (!RECORDING) a3_dst = (uint32_t)dst;   /* outside REC only: during REC the targets are mlv_lite slots (freed after the clip) */
    if (a3_hold) return;
    if (es_dst && (MEM(0xC0F04400u) & 1u) && ((uint32_t)dst & 0x1FFFFFFFu) == es_dst) a3_c[19]++;   /* es_gate will skip it (our arming) */
    uint32_t d = 0;
    volatile a3e_t *e = a3_cur((uint32_t)get_us_clock(), &d);
    if (!e || e->tsl != 0xFFFFu) return;
    const uint32_t run = MEM(0xC0F04400u) & 1u, r = sw_rows();
    e->tsl = (uint16_t)d; e->rsl = (uint16_t)(r > 0xFFFEu ? 0xFFFFu : r);
    if (run) e->fl |= A3F_RUNSL;
    a3_c[5]++; if (d < a3_c[6]) a3_c[6] = d; if (d > a3_c[7]) a3_c[7] = d;
    if (run) a3_c[8]++;
}
static inline void a3_slw_note(void)   /* slr_hook: SLW aborted ch4 */
{
    if (!a3_on || a3_hold) return;
    uint32_t d = 0;
    volatile a3e_t *e = a3_cur((uint32_t)get_us_clock(), &d);
    a3_c[11]++;
    if (e) e->fl |= A3F_SLWAB;
}
static void a3_arm(volatile a3e_t *e, uint32_t run)   /* x1 STOP with the preview from RAM and lvfix_a3_arm: arm ch4 for the next frame now */
{
    if (!es_ok || !a3_dst || !es_w || !es_h) { a3_c[18]++; return; }
    if (run) {   /* still capturing at the STOP = started inside the stream (the next stream would complete it skewed) => abort; nothing flows now */
        AbortEDmac(4u);
        const uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        if (MEM(0xC0F04400u) & 1u) { a3_c[18]++; return; }
        a3_c[17]++; e->fl |= A3F_ABST;
    }
    struct edmac_info in; memset(&in, 0, sizeof(in)); in.xb = es_w; in.yb = es_h - 1u;   /* same as ML edmac_raw_slurp (without its empty CBR) */
    ConnectWriteEDmac(4u, 0u); SetEDmac(4u, (void *)a3_dst, &in, EDMAC_8_BYTES_PER_TRANSFER); StartEDmac(4u, 0);
    es_dst = a3_dst & 0x1FFFFFFFu; sw_dst4 = a3_dst; a3_c[16]++; e->fl |= A3F_ARM;   /* es_gate: ch4 = our target => the ML slurp skips */
}
static uint32_t a3_stop(void)   /* x1 STOP in the 2.46 mode: timeline entry (+ arming: outside REC lvfix_a3_arm, during REC ES246); 1 = ES246 armed ch4 during REC */
{
    const uint32_t now = (uint32_t)get_us_clock(), run0 = MEM(0xC0F04400u) & 1u, h = (uint32_t)raw_info.height, rec = RECORDING ? 1u : 0u;
    const uint32_t c4r = run0 ? sw_rows() : 0xFFFFu;
    const uint32_t pre = es246p_arm; es246p_arm = 0u; es246p_tstop = now | 1u;
    const uint32_t pok = (pre && run0 && c4r == 0u) ? 1u : 0u;   /* ES246P: ch4 pre-armed by the completion ISR, waiting for the stream = not a running capture */
    const uint32_t run = pok ? 0u : run0, r = pok ? 0xFFFFu : c4r;
    const uint32_t vs = es246_vsn == es246_sn; es246_sn++;   /* ES246: vsync of the previous frame done (mlvl_next_raw = target of the next vsync) */
    if (rec) { a3_sawrec = 1u; a3_cr[9]++; if (run) a3_cr[10]++; if (a3_reconly && a3_ri >= A3_RN) a3_hold = 1u; }   /* REC mode: ring = first A3_RN frames of the clip (torn captures sit at the start); clip counters go on */
    else if (a3_reconly && a3_sawrec) a3_hold = 1u;
    volatile a3e_t *e = &a3_dummy;
    if (!a3_hold && (!a3_reconly || rec)) {
        if (a3_ri && a3_tstop && now - a3_tstop < 60000u) {   /* A3H: the previous frame (its capture is judged at this STOP) */
            const volatile a3e_t *p = &a3_r[(a3_ri - 1u) % A3_RN];
            if (p->tin != 0xFFFFu) a3_hin[a3_bin(p->tin)]++;
            if (p->trd != 0xFFFFu) { const uint32_t k = a3_bin(p->trd); a3_hrd[k]++; if ((p->fl & A3F_ARM) && run) a3_hrl[k]++; }
        }
        e = &a3_r[a3_ri % A3_RN]; a3x_n[a3_ri % A3_RN] = 0u; a3x_k[a3_ri % A3_RN] = 0u;
        a3x_ein[a3_ri % A3_RN] = 0u; a3x_est[a3_ri % A3_RN] = 0u; a3x_tk[a3_ri % A3_RN] = 0u; a3x_e0 = a3x_ec;
        a3x_w[a3_ri % A3_RN] = (uint8_t)((&mlvl_wbusy[0] != 0) ? ((mlvl_wbusy[0] ? 1u : 0u) | (mlvl_wbusy[1] ? 2u : 0u)) : 0u);   /* card write at the x1 STOP */
        e->r0 = (uint16_t)(r > 0xFFFEu ? 0xFFFFu : r); e->rsl = 0xFFFFu; e->tin = 0xFFFFu; e->trd = 0xFFFFu; e->trde = 0xFFFFu; e->tsl = 0xFFFFu; e->tc = 0xFFFFu;
        e->fl = (uint8_t)((run ? A3F_RUN0 : 0u) | (og2_on ? A3F_OG2 : 0u) | (lvfix_on ? A3F_FIRE : 0u) | (rec ? A3F_REC : 0u)); e->nc = 0;
        a3_ri++; a3_tstop = now | 1u; a3_c[0]++;
        if (!run) a3_c[3]++;
        else if (r == 0xFFFFu || !h || r >= h) a3_c[4]++;
        else { if (r < a3_c[14]) a3_c[14] = r; if (r > a3_c[15]) a3_c[15] = r; if (r + A3_TAIL >= h) a3_c[1]++; else a3_c[2]++; }
    }
    if (rec) {
        if (!(lvfix_es246 && og2_on && og2_rec)) return 0u;
        if (pok) { es246p_c[7]++; a3_cr[0]++; a3_cr[1]++; e->fl |= A3F_ARM; return 1u; }   /* ES246P: armed already, nothing in the STOP->START window */
        if (pre) es246p_c[run0 ? 5u : 6u]++;   /* pre-armed ch4 took rows / was stopped => arm at the STOP as before */
        a3x_note(0xA8u); const uint32_t ar = es246_arm(e, run0, now, vs); a3x_note(0xA9u); return ar;   /* A3X: cost of the arming */
    }
    if (lvfix_a3_arm && og2_on) a3_arm(e, run);
    return 0u;
}
static void e40_prep(void)   /* MLV PREPARING (task): E40 clip policy, every 3x3 39 fps clip (row id 1 = A 397 / B 1551, x1, no FIRE) */
{
    const int r40 = &crop_mood_hfr ? crop_mood_hfr(10) == 1 : 0;   /* 3x3 39 fps detected by row id 1 (A 397 / B 1551), not by B */
    for (uint32_t k = 0; k < 20u; k++) lvfix_e40[k] = 0;
    lvfix_e40[13] = 0xFFFFFFFFu;
    e40_sn = 0; e40_vsn = 0xFFFFFFFFu; e40_tstop = 0; e40_tarm = 0; e40_ok = 0;
    k4r_i = 0; k4r_n = 0; k4r_last = 0; k4r_clip = 0; for (uint32_t k = 1; k <= 11u; k++) lvfix_k4r[k] = 0; lvfix_k4r[0] = 1u;   /* K4R: clip counters, [0] = 1 active */
    e40_act = (es_ok && !lvfix_on && lv_dispsize == 1 && r40) ? 1u : 0u;
    lvfix_e40[0] = 1u; lvfix_e40[1] = e40_act;   /* clip policy readback: 1 = E40 runs in this clip */
    if (e40_act) { es_dst = 0; es_skip = 0; es_flow = 0; es_lost = 0; es_mis = 0; es_mab = 0; }
}
/* LVF1: 3x3 40p in LV has a VD-START margin of only 0.30 ms (0.86 during REC) and the whole difference is in the STOP->START
 * window (+0.55 ms, measured); the thin margin => Canon 2-cycle AW7 skip in LV (L0 8 % of frames, with +0.65 ms margin 0 %,
 * measured); ABAB at REC start = phase-1/2 lock for the whole clip (5/5, 0/328 clean, measured). Candidate (causality not proven):
 * outside REC the lvfix engio_hook / edo_hook go through the wrapper + hfr_eng + engio_hook_b (~142 _EngDrvOut in the window),
 * during REC they return at once. LVF1 = prefilter at the top of the hook OUTSIDE REC, only in 3x3 40p, when lvfix substitutes
 * nothing and nothing is armed (PL_HW_ON 0 = lvfix_on/hw_nat/x5a1_on 0, player ps.on 0, e2/e3 0, x5d_trk 0, diag taps 0,
 * HFR60 0); it passes C0F42000 / C0F380F0 / C0F383D4 / C0F383DC (used by CZ9, e2_hook and the x5 path). Decided once per frame
 * in the x1 STOP hook (lvf1_upd); the hook itself only does live RAM checks (a stale act during a mode change / arming blocks
 * nothing).
 * Always on (constant). Measured ABAB: s13 0.36 -> 0.08 /s, pyramid at entry mean 0.42 -> 0.07 (CHYBA 1 -> 0), windows
 * > 2 600 us 3.2 -> 1.1 /s; median STOP->START only -49 us (so the hook does not explain the 0.55 ms).
 * Counters are RAM only (the engio hook reads no crop_rec state). Nothing after the power switch (fx_pwr_ev is checked in the
 * hook before the filter). */
static volatile uint32_t lvfix_lvf1[16] = { 0 };   /* [0] 1 = LVF1 constant [1] act of this frame [2] eligible 3x3 40p LV STOPs [3] of them with act 1
                                               [4] engio seen with act [5] engio filtered [6] engio passed (4 registers)
                                               [7] edo filtered [8] act cancelled by a live condition
                                               [9..15] = [2..8] for the span since the previous PREPARING
                                               up to this one (LVR "R40F LVF1") */
static volatile uint32_t lvf1_act = 0;
static void lvf1_upd(void);   /* defined before engio_hook (all conditions already declared) */
static void og2pf_upd(void);   /* OG2PF: the same for the 2.46 preview from RAM (defined before engio_hook) */
static void lvf1_prep(void)   /* MLV PREPARING (task): LV span before this REC = counters since the previous PREPARING */
{
    static uint32_t l[7] = { 0 };
    for (uint32_t k = 0; k < 7u; k++) { const uint32_t c = lvfix_lvf1[2u + k]; lvfix_lvf1[9u + k] = c - l[k]; l[k] = c; }
}
/* Cause of a freeze (type B): the ML core edmac_raw_slurp (src/edmac-memcpy.c) does ConnectWriteEDmac(4,0) + SetEDmac +
 * StartEDmac on EVERY vsync WITHOUT checking whether ch4 is still running. In 1x3 FIRE the last RAW rows arrive only AFTER
 * vsync => ch4 is often reprogrammed in the middle of the data stream. Evidence (ring buffer): a frame "ch4 running near the end"
 * (db3a618, 0x10E28 B missing) is followed by a frame "ch4 stopped at the start" by EXACTLY the same remainder
 * (d32ae28 = d31a000 + 0x10E28; db397e0 -> d32bc60 = 0x11C60) => the channel wrote the rest of the old data to the new address
 * and the new transfer did not start. Sometimes reconnecting connection 0 in the middle of the stream stalls the path from the
 * sensor (frame before the hang only 608 rows) => prepro stops => Shrek gets no data => 0x13/0x14 hang forever (400 us wait at
 * the hung STOP: 4/4 timeout).
 * During REC the same effect is handled in sw_stop_wait: after the timeout (~45 rows) RAW no longer flows, ch4 would keep running
 * => mlv_lite would re-arm it live => torn buffer; abort => clean re-arm. Outside REC nobody aborted ch4 => ML re-armed it live
 * => occasional hang.
 * => hook on ENTRY of edmac_raw_slurp (vsync, not STOP => the STOP->START window is unchanged): if ch4 is running, wait briefly
 * (SLW_WAIT_US), then AbortEDmac(4) and wait for it to stop (<= 200 us, like sw_stop_wait) => ML reprograms it already STOPPED.
 * Nothing during REC (handled at STOP). Canon 720p HFR REC (FX828 CZ3, tag fx828) [M]: a ch4 still running at the ML slurp was in its last quarter
 * (1-9 rows short) and never finished within 250 us (0/11); aborting it did not change the -3 errors (12 vs 11) => no wait / abort there. */
#define SLW_WAIT_US 150u
static struct lvfix_play_state ps;   /* forward declaration (defined below with the player) */
/* the clean ch4 re-arm above is always on */
/* Same clean re-arm in x5 1x1 (3.3K / 2048): lvfix_on is 0 there => ML re-arms a LIVE ch4 => the frame in the RAW buffer is
 * shifted by a few bytes (measured: the "garbage" = valid 14-bit RAW shifted by 4-6 B). Runtime tester switch (ABAB), default
 * 0 = unchanged behaviour; outside REC and player like 1x3. */
static volatile int slw_x5 = 0;
static volatile uint32_t slr_b = 0, slw_busy = 0, slw_to = 0, slw_max = 0, slw_ab = 0;
/* SLW (FX821) counters of slr_hook - no condition, wait or write of the slurp path depends on them. lvfix_slw[6] (lvtest declares the same size):
 * [0]/[1] slr_hook calls outside / during REC (= slr_n), [2]/[3] a running ch4 re-armed live by the ML slurp outside / during REC (none of the
 * guards below applied), [4]/[5] a running ch4 aborted before the ML re-arm (slw_ab). The passive bins of the running ch4 (R720 lever, FX828:
 * with them on -3 in 720p REC) and the CH4R snapshots at PREPARING answered FX821 / FX828 and were removed 02.12. (code under tag fx840). */
volatile uint32_t lvfix_slw[6];   /* lvtest declares the same size */
/* SLW720 (FX835): the FX59 guard also in Canon 720p HFR LV (not REC = ES720). [M] HP1 B LCD stall = the develop
 * repeats the same input (LCD snapshots L == M bitwise 9/9 stalls, the whole path keeps cycling) and the "disco mosaic" = develop with a shifted Bayer phase (corr(U,V) 0.86-0.98)
 * + rolled tiles; dose-response with the LV share of live ML re-arms of a running ch4 (45p B 0 => 0/33 stalls, 50p 0.37 1/32, 48p 0.49 8/22, 59.94 0.56 6/17); intervening in a
 * running ch4 in LV (ES720-LV aborts at STOP) made both worse [M FX834] = rule 1 of freeze #8 (08.10.): never re-arm / cut a live connection-0 stream.
 * At the ML LV slurp a running ch4 is watched <= 20 us: its address moves => the stream still flows => leave it and skip this ML slurp (es_gate); it stands => the rest
 * never comes => AbortEDmac(4) and ML arms a stopped ch4. CONSTANT since LCW1 (02.12.; lever lvfix_slw720_on removed, code of the lever under tag fx836): FX835 + FX836 [M]
 * live re-arms of a running ch4 in LV 0 with the guard (S0 414 per mille of the slurps), HP1 B stall onsets S1 0 / 41 windows vs S0 1 / 23, no regression in the A arms,
 * 45p, REC (15/15 clips clean) = the freeze #8 rule 1 now holds in Canon 720p HFR too. Counters lvfix_s720[8] cumulative: [0] 1 = the guard ran [1] running at the slurp
 * [2] aborted [3] flowing => slurp skipped [4] abort did not take [5] finished within 20 us [6] max / [7] sum us in the hook. Nothing during REC, nothing after the power switch. */
volatile uint32_t lvfix_s720[8];   /* lvtest declares the same size */
static volatile uint32_t slr_skip = 0;   /* slr_hook => es_gate: skip this ML slurp (SLW720 flowing ch4) */
/* R59 (02.12.2026, DIAGNOSTICS behind the switch lvfix_r59_on, .data, 0 = product: no stamp, no clock read; lvtest part 24 sets 1). Rule [M FX847]:
 * every hook in the Canon 720p HFR ReadOutDone handler must be O(1) outside init; new code in
 * this hot path => measure the 720p START list time in HP1 B before and after. In Canon 720p HFR LV (x1, no REC, no player): dt 720p STOP list FF966940 ->
 * START list FF9668D8 [M FX847: B 2741 us with the old full scan, 2662-2696 with HP1F; A ~2580], and on timing frames (every 8th STOP; no START stamp
 * there, the timing itself costs) the us spent in the HP1 rov hook (raw counter C0242014). RAM counters only; nothing after the power switch.
 * lvfix_r59[8] (lvtest declares the same size): [0] 1 = active [1] 720p STOPs [2] STARTs stamped [3] last dt STOP->START (us) [4] sum dt STOP->START
 * [5] timing frames [6] sum us in the HP1 rov hook over the timing frames [7] last of them. The slurp / SetEDmac(0x18) / SSLT stamps, hook call counts and
 * the engio timing of R5994 / R59B answered FX839-FX847 and were removed (tag fx847).
 * R59-lite (FX872, value 2): STOP -> START stamps only, no timing frames — the Canon STOP->START time predicts
 * the HFR skip rate between boots (rho 1.0, 6 runs) => lvtest arms it only for the first 1.5 s of each 720p LV window (inside its 3 s grace). */
volatile int __attribute__((used, section(".data"))) lvfix_r59_on = 0;
volatile uint32_t lvfix_r59[8];
static volatile uint32_t r59_ts = 0, r59_st = 0, r59_hp = 0, r59_tf = 0;   /* 720p STOP time (us | 1) / START seen / us in the rov hook / timing frame (STOP..START) */
#define R59_US() MEM(0xC0242014u)   /* raw 20-bit us counter (timing frames) */
static inline int hfr720(void) { return video_mode_resolution == 1 && &crop_preset_index && crop_preset_index >= 6 && crop_preset_index <= 9; }   /* Canon 720p 3x3 HFR presets 45 / 48 / 50 / 59.94 (F1) */
static inline int r59_on(void) { return !RECORDING && !ps.on && lv_dispsize == 1 && hfr720(); }   /* R5994: Canon 720p HFR LV x1, no REC, no player */
static void r4b_tick(int last_expiry, void *priv)   /* R4b1: end of the fictitious RD (STOP + 8.9 ms), give only to a waiting compression */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || !r4b_sem) return;
    if (r5_rdrun && r5_keep) {   /* RD still running => compression is released only at its end (r4b_pend stays); all REC modes with preview */
        if (!r5_dlre) r5h_note();   /* probe of a hung RD (1st deferral) */
        if (r5_dlre && r5h_stuck()) r5_rdstkn++;   /* RD stuck => cancelled, compression at once (r5_rdrun 0) */
        else { if (r5_dlre < R5_DLMAX) { if (r5_dlre >= r5_dlremax) r5_dlremax = r5_dlre + 1u; r5_dlre++; r5_dldefer++; const uint32_t hr = (uint32_t)SetHPTimerAfterNow(1000, r4b_tick, r4b_tick, 0); if (!(hr & 1u) || hr == 0x15u) return; }   /* RD without end: else compression waits for the 45 ms safeguard (5-7 frames no preview); 0x15 = cb ran, other error => go */
        r5_dlforce++; }   /* RD hangs > 4 ms past the deadline => compression goes */
    }
    if (r5_dlre && !r5_rdrun) r5_dlrd++;   /* deferral ended by the end of RD after the deadline (STOP counts r5_dlstop) */
    r5_dlre = 0;
    r4b_pend = 0;
    if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; if (r5_keep) r5_dlgive++; }   /* deadline (RD missed it / did not run) */
}
int lvfix_ttl_wait(uint32_t ms)   /* R4b1: mlv_lite compress_task before compressing a frame; 0 = no wait / RD done, 1 = deadline (compression runs anyway) */
{
    if (og2_rec) return og2_ttl_wait();   /* 5.8K with the og2 preview during REC (lvfix_og.inc) */
    if (!r5_keep || !r4b_sem || !RECORDING || !r0_tstop || !(&crop_cm_norec && crop_cm_norec) || fx_pwr_ev) return 0;
    uint32_t t0 = (uint32_t)get_us_clock();
    int o = cli();
    if (!r4b_pend) { sei(o); r4b_nw++; return 0; }   /* the fictitious RD of this frame already finished (or there is no reservation) */
    r4b_wait = 1; sei(o);
    int r = take_semaphore(r4b_sem, r5_keep ? 60 : (int)ms);   /* defer up to the next STOP (~42 ms) */   /* the deadline is watched by the HP timer (r5_dl); the semaphore is only a safeguard */
    if (r) { o = cli(); const uint32_t late = r4b_wait ? 0u : 1u; r4b_wait = 0; sei(o); if (late) take_semaphore(r4b_sem, 10); }   /* give between the deadline and cli => consume it so nothing accumulates */
    uint32_t d = (uint32_t)get_us_clock() - t0; r4b_n++; r4b_sum += d; if (d > r4b_max) r4b_max = d; if (r) r4b_to++;
    return r ? 1 : 0;
}
/* Clip policy for REC with preview (overview at R5_DLMAX): r5_fsc = keep of the clip (PREPARING), valid until the next 1x1
 * PREPARING. FS5: see mlv_lite FS5. FS6 at STOP when deferred: rollback still without C0F37/08 (08060/37270 already stop after
 * RD), O4L lean W and the r5res reservation like a frame with a1; recording stays protected by R5_RDLATE (RD late => no RD) and
 * e11 (RD waits while TTL runs). */
static volatile uint32_t r5_fsc = 0, r5_ltdp = 0;   /* clip with policy; FS6: frame deferred at STOP (decided by the latch) */
/* K-B: FS5 only if the compression tail ends before the next STOP. Otherwise the tail above Evf pushes the Canon START (+0.8 ms,
 * measured in 4K) past VD => DeadLine => incomplete next frame and a self-sustaining loop. FS5 stays wherever the tail ends
 * before STOP (= the only case where FS5 was verified); K-B changes only the case "the tail would overflow anyway", where FS5
 * never showed a gain.
 * Decided once per compression: the 1st call (mlv_lite cprio_started right after TTL_Start) is keyed by mlvl_ttl[1]
 * (compression start); the 2nd call (readback after compression) returns the same.
 * Estimate: margin = r5_dlbe - ((compression start - STOP) + HW length of the previous compression (lossless_cbr_t - its
 * start) + KB_TAIL + KB_REZ); margin < 0 => drop (mlv_lite returns the priority at once, tail below Evf; a1 of the next frame
 * is decided by the FS6 latch). No estimate (1st compression of the clip, invalid HW time) => keep = FS5.
 * Only 4K sets X5_4K (kb_arm armed in PREPARING). RAM + clock only, nothing blocks, nothing after the power switch (fx_pwr_ev). */
#define KB_TAIL 750u   /* us: SW tail after the HW end of compression with FS5 (measured "SW end - HW" ~0.72 ms) */
#define KB_REZ  200u   /* us: margin */
static volatile uint32_t kb_arm = 0, kb_key = 0, kb_val = 1, kb_cpk0 = 0;
static volatile uint32_t kb_c[8];   /* clip: [0] decisions, [1] keep, [2] drop, [3] keep without estimate, [4] 2nd call (readback),
                                    * [5] HW length of the last used compression us,
                                    * [6] sum / [7] max (hook after TTL_Start - tc0) us = compression preparation */
static volatile int32_t kb_mmin = 100000, kb_mlast = 0;   /* estimate margin (us): min per clip, last */
int lvfix_ttl_keep(void)   /* FS5: mlv_lite cprio_started, do not return the priority after TTL_Start; K-B */
{
    if (rt_prio_on()) { lvfix_rtc[5]++; return 1; }   /* REC test lever prio: the whole compression at RT_CPRIO (as original ML) */
    if (!(r5_fsc && r5_keep && RECORDING && !fx_pwr_ev)) return 0;
    if (!kb_arm || &mlvl_ttl[0] == 0) return 1;   /* FS5 unchanged */
    const uint32_t k = mlvl_ttl[1];
    if (k == kb_key) { kb_c[4]++; return (int)kb_val; }   /* 2nd call of the same compression run = readback */
    const uint32_t now = (uint32_t)get_us_clock(), pk = kb_key, hw = (&lossless_cbr_t != 0) ? lossless_cbr_t - pk : 0u;
    kb_key = k; kb_c[0]++;
    { const uint32_t s = now - k; if (s < 20000u) { kb_c[6] += s; if (s > kb_c[7]) kb_c[7] = s; } }   /* compression preparation tc0 -> hook (passive) */
    if (!pk || !r0_tstop || hw < 20000u || hw > 60000u) { kb_c[3]++; kb_c[1]++; kb_val = 1u; return 1; }   /* no estimate => FS5 */
    const int32_t m = (int32_t)r5_dlbe - (int32_t)((k - r0_tstop) + hw + KB_TAIL + KB_REZ);   /* base tc0 (= base of hw); using "now" counted the preparation twice (measured: drop 25-55 % at c <= -0.8) */
    kb_c[5] = hw; kb_mlast = m; if (m < kb_mmin) kb_mmin = m;
    kb_val = (m >= 0) ? 1u : 0u; kb_c[kb_val ? 1 : 2]++;
    return (int)kb_val;
}
/* FS6 counters (clip): [0] deferred at STOP, [1] a1 in the latch, [2] no a1 in the latch (TTL running),
 * [3] reservation released in the latch, [4] SW end - STOP max us (a1),
 * [5..9] SW end after STOP <= 0.5 / <= 1 / <= 1.5 / <= 2 / > 2 ms (a1), [10] latch - STOP max us,
 * [11]/[12] last a1: frame / SW end us, [13]/[14] last without a1: frame / latch us,
 * [15] readback of the clip policy (bits: 1 policy, 8 ES2, 16 FS5, 32 FS6; 2 "K5 16:9" added by the kit from R0,
 * 4 HW gate = always 0) */
static volatile uint32_t __attribute__((used)) r5_ltdc[16] = { 0 };   /* FS6: read by the kit (state table) */
int lvfix_ttl_prio(void)   /* mlv_lite compress_task before waiting for RD: priority until TTL_Start (0 = unchanged); clip with policy */
{
    if (rt_prio_on()) { lvfix_rtc[4]++; return RT_CPRIO; }   /* REC test lever prio (1x3 FIRE, REC) */
    if (!r5_keep || !r5_fsc || !RECORDING || fx_pwr_ev) return 0;   /* es2_act => r5_fsc (both from keep in PREPARING) */
    r5_cpbn++;
    return R5_CPRIO;
}
static void slr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (fx_pwr_ev) return;   /* nothing after the power switch (see fx_pwr_hook) */
    if (!RECORDING && !lvfix_on && !es_ing) {   /* K4 (c): before ML re-arms (intervention => ML then arms a stopped channel) */
        static uint32_t z0 = 0;
        const uint32_t run = MEM(0xC0F04400u) & 1u, pd = MEM(0xC0F04408u) - (uint32_t)shamem_read(0xC0F04408u);
        if (run && !pd) { if (++z0 >= K4_Z && lv_dispsize == 1 && !ps.on) { k4_stop(2); if (!(MEM(0xC0F04400u) & 1u)) z0 = 0; } } else z0 = 0;
    }
    if (k4r_i && RECORDING && e40_act && lv_dispsize == 1 && !ps.on && !es_ing) {   /* K4R (ii): ML slurp after a STOP with (i), release BEFORE ML re-arms */
        const uint32_t run = MEM(0xC0F04400u) & 1u, pd = MEM(0xC0F04408u) - (uint32_t)shamem_read(0xC0F04408u);
        k4r_i = 0u;
        if (run && !pd) { lvfix_k4r[2]++; k4r_fix(); }
    }
    if (es720_act && RECORDING && !es_ing && (MEM(0xC0F04400u) & 1u) && MEM(0xC0F04408u) == (uint32_t)shamem_read(0xC0F04408u)) {   /* ES720: dead ch4 (0 B) => K4 before ML re-arms */
        if (es720_k4n < 8u && es720_sn - es720_k4l >= 2u) { uint32_t d = 0; es720_k4n++; es720_k4l = es720_sn; lvfix_es720[16]++; if (k4_seq(&d)) lvfix_es720[17]++; }
        else lvfix_es720[18]++;
    }
    if (r5_keep && RECORDING && !es_ing && (MEM(0xC0F04400u) & 1u)) {   /* not with ES (ch4 = our early arming) */   /* ch4 still writing => wait before ML re-arms it (vsync task, max 2 ms) */
        const uint32_t tw0 = (uint32_t)get_us_clock(); uint32_t tw = 0;
        while ((MEM(0xC0F04400u) & 1u) && (tw = (uint32_t)get_us_clock() - tw0) < 2000u) { }
        tw = (uint32_t)get_us_clock() - tw0; r5_c4w++; r5_c4wsum += tw; if (tw > r5_c4wmax) r5_c4wmax = tw; if (MEM(0xC0F04400u) & 1u) r5_c4wto++;
        { r5t_t *e = r5_trc(); if (e) e->x = (uint8_t)(tw / 10u > 255u ? 255u : tw / 10u); }
        if (MEM(0xC0F04400u) & 1u) {   /* not done after 2 ms => clean abort so ML re-arms a STOPPED ch4 (like slw outside REC and sw_stop_wait in 1x3 REC) */
            AbortEDmac(4u); r5_c4abn++;
            const uint32_t ta = (uint32_t)get_us_clock();
            while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
            if (MEM(0xC0F04400u) & 1u) r5_c4abf++;
        }
    }
    if (x5a1_on && !RECORDING && !r5_rm) { uint32_t tp = a1_tap; if (tp) { EngDrvOut(0xC0F37014u, tp); } }   /* a1_tap: RAW tap (a1 only, never REC) */
    uint32_t t0 = (uint32_t)get_us_clock();
    slr_t = t0; slr_n++; lvfix_slw[RECORDING ? 1 : 0]++;   /* SLW (FX821) */
    if (r5_rm) r5_slr = regs[0] & 0x1FFFFFFFu;   /* actual slurp target (after the mlv_lite redirect during REC) */
    if (og2_rec) { og2_slr = regs[0] & 0x1FFFFFFFu; og2_sln++; }   /* og2 slurp target (double buffer redirected by mlv_lite during REC) */
    if (RECORDING) { r5t_t *e = r5_trc(); if (e && !e->sl && r0_tstop) e->sl = r5_t10(t0, r0_tstop); }   /* time axis: slurp after STOP */
    if (raw2_on && x5a1_on && x5_o4(x5_wm) && !RECORDING && !r5_rm && &mlvl_fs0) {   /* RAW2: slurp target = the buffer RD is not reading (r2_done ^ 1) */
        uint32_t fs = mlvl_fs0 & 0x1FFFFFFFu, g = &mlvl_fs0_gen ? mlvl_fs0_gen : 0u, fsz = &mlvl_fs0_sz ? mlvl_fs0_sz : 0u, d = regs[0] & 0x1FFFFFFFu, r1 = v1_rb;
        if (fs && r1 && fs != r1 && v1_full4 && fsz >= v1_full4 && d == r1) {   /* only from the default RAW1 (never override the mlv_lite redirect) */
            if (g != r2_gen || fs != r2_fs) { r2_gen = g; r2_fs = fs; r2_ok = 1u; r2_inv++; if (r2_done) r2_done = 0; }   /* new fs0 => RAW2 invalid until the 1st write */
            uint32_t nt = (r2_done & 1u) ^ 1u;
            regs[0] = nt ? fs : r1; r2_tgt = nt; r2_wr = 1u; r2_n[nt]++; r2_act = 1u;
        } else { r2_skip++; r2_tgt = 0; r2_wr = 1u; }
    }
    slr_b = es_ing ? 0u : (MEM(0xC0F04400u) & 1u);   /* is ch4 (raw_write_chan 4 on 5D3.123) still running? With ES our own arming runs => 0 */
    if (x5a1_on && cz8_tstop) { uint32_t d = t0 - cz8_tstop; if (d < 20000u && d > r4a_slmax) r4a_slmax = d; }   /* R4a: slurp after x5 STOP in a1 (max per phase) */
    /* R4b1: the fictitious-RD reservation is made at the x5 STOP (sw_stop_wait), because the slurp comes only after the
     * compression post (CBR_VSYNC before raw_lv_vsync) */
    if (RECORDING && r0_tstop) { uint32_t d = t0 - r0_tstop; r0_sln++; if (d < r0_slmin) r0_slmin = d; if (d > r0_slmax) r0_slmax = d; if (d > 3800u) r0_sllate++; if (slr_b) r0_slb++; }   /* R0 */
    CZ9_EV(sl);
    if (x5a1_on && v1_ts) { v1_pin = t0 - v1_ts; v1_pfl = (1u << 28) | (slr_b << 26); }   /* slurp in a1 (time since x5 STOP) */
    if (!slr_b) { V1_OUT(0u); return; }
    slw_busy++;
    if (!RECORDING && !lvfix_on && !ps.on && lv_dispsize == 1 && hfr720()) {   /* SLW720 (constant): never re-arm a running ch4 in 720p HFR LV */
        volatile uint32_t *const c = lvfix_s720;
        c[0] = 1u; c[1]++;
        const uint32_t a0 = MEM(0xC0F04408u), tw = (uint32_t)get_us_clock(); uint32_t mv = 0;
        while (MEM(0xC0F04400u) & 1u) { if (MEM(0xC0F04408u) != a0) { mv = 1u; break; } if ((uint32_t)get_us_clock() - tw >= 20u) break; }
        if (!(MEM(0xC0F04400u) & 1u)) c[5]++;   /* finished within 20 us => ML arms a stopped ch4 */
        else if (mv) { c[3]++; if (es_ok) slr_skip = 1u; else lvfix_slw[2]++; }   /* flowing => leave it, es_gate skips this ML slurp (without es_gate: live re-arm as before) */
        else {   /* standing => the rest never comes => clean abort, ML arms a stopped ch4 */
            AbortEDmac(4u);
            const uint32_t ta = (uint32_t)get_us_clock(); while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
            c[(MEM(0xC0F04400u) & 1u) ? 4u : 2u]++;
        }
        const uint32_t d = (uint32_t)get_us_clock() - t0; c[7] += d; if (d > c[6]) c[6] = d;
        V1_OUT(0u); return;
    }
    if (!(lvfix_on || (slw_x5 && x5_act()) || og2_slw) || (RECORDING && og2_slw != 1u) || (ps.on && !pa_x5 && !pa_keep)) { lvfix_slw[RECORDING ? 3 : 2]++; V1_OUT(0u); return; }   /* x5 1x1 only with slw_x5; player in a1 = live RAW keeps flowing; 5.8K / 5.7K 1.53 also while recording; SLW: live re-arm counted */
    uint32_t d = 0, ab = 0;
    while ((MEM(0xC0F04400u) & 1u) && (d = (uint32_t)get_us_clock() - t0) < SLW_WAIT_US) { }
    if (MEM(0xC0F04400u) & 1u) {   /* the rest of the RAW will not arrive => clean abort */
        AbortEDmac(4u); slw_ab++; lvfix_slw[RECORDING ? 5 : 4]++; ab = 1u; if (og2_slw) { og2_slwab++; a3_slw_note(); }
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        if (MEM(0xC0F04400u) & 1u) { slw_to++; ab |= 2u; }   /* abort did not take effect */
    }
    d = (uint32_t)get_us_clock() - t0; if (d > slw_max) slw_max = d;
    V1_OUT((ab & 1u) << 27);
}
static void es_gate(void *dst, int w, int h)   /* replaces the BL edmac_raw_slurp in raw_lv_vsync (ML vsync task, after CBR_VSYNC) */
{
    uint32_t rg[16] = { (uint32_t)dst, (uint32_t)w, (uint32_t)h };
    es_w = (uint32_t)w; es_h = (uint32_t)h;
    a3_slurp_note(dst);   /* A3: 2.46 timeline + target for lvfix_a3_arm */
    es2_vsn = r0_n;   /* ES2: vsync of this frame has run (mlvl_next_raw points to the next frame) */
    e40_vsn = e40_sn;   /* E40: the same for the x1 STOP */
    es720_vsn = es720_sn;   /* ES720: the same for the 720p STOP */
    es246_vsn = es246_sn;   /* ES246: the same for the x1 STOP in the 2.46 mode */
    const uint32_t a = es_dst; es_dst = 0;
    if (a && !fx_pwr_ev) {
        const uint32_t run = MEM(0xC0F04400u) & 1u, d = (uint32_t)dst & 0x1FFFFFFFu, p = MEM(0xC0F04408u) & 0x1FFFFFFFu;
        if (run && d == a) { es_skip++; if (e40_act) lvfix_e40[11]++; if (es720_act) lvfix_es720[11]++; if (p != a) es_flow++; es_ing = 1u; slr_hook(rg, 0, 0); es_ing = 0; return; }   /* ch4 = our arming (waiting / already writing) => do not re-arm */
        if (!run) es_lost++;   /* arming was cancelled by someone else (or already finished) => normal slurp */
        else if (p == a) { es_mis++; es_mab++; AbortEDmac(4u); const uint32_t t = (uint32_t)get_us_clock(); while ((MEM(0xC0F04400u) & 1u) && (uint32_t)get_us_clock() - t < 200u) { } }   /* different target, stream not flowing => abort, arm the ML target */
        else { es_mis++; es_ing = 1u; slr_hook(rg, 0, 0); es_ing = 0; return; }   /* different target and the stream already flows into ours => leave it */
    }
    slr_hook(rg, 0, 0);
    if (slr_skip) { slr_skip = 0; return; }   /* SLW720: ch4 still flowing in LV => leave it, skip this ML slurp */
    edmac_raw_slurp((void *)rg[0], (int)rg[1], (int)rg[2]);
    if (e40_act && RECORDING) lvfix_e40[12]++;   /* E40: normal ML slurp (first frames / fallback path) */
    es2_reg_cbr();
    e40_reg_cbr();
    a3_reg_cbr();
}
/* DBG TASKS - TASK SWITCH RECORDER:
 * an ML hook on the DryOS dispatcher (task_dispatch_hook, chained to the previous one) writes (us, name of the new task) into a
 * 64-entry ring; on a LATE STOP (dv > +400 us) the last 24 switches are copied => BOOTFIX "TASKS LAT": who ran in the ~2 ms
 * before the late STOP (to catch the task causing the delay). */
extern void (*task_dispatch_hook)();
 
 
/* Threshold of a healthy FIRE (complete develop frames per second). ~110 "after REC" records: healthy is 24..34, never less;
 * a return to 1x3 that passed with 13 was laggy and then stuck => 20. */
#define FIRE_FULL_MIN 20u
static volatile uint32_t dv_s_full = 0, dv_s_part = 0, dv_s_drop = 0, dv_s_other = 0;                            /* last second */
/* === PREVIEW GUARD ===
 * By design the product must have a preview recovery mechanism.
 * One arbiter of all LV reinits (lvg_bounce: boot screen, recovery after REC / LV start, LAD, LAD-OFF, watchdog, player, tests) with a
 * shared budget + a continuous watchdog of the settled 1x3 (wd_step).
 * Watchdog mode (watchdog only; the other mechanisms run unchanged): 0 Auto = ON without the debug kit (release), Log-only with lvdbg
 * (in dev do not mask errors; also measure the natural behaviour before intervening), 1 OFF, 2 Log-only (detection + log, no reinit), 3 ON.
 * All runtime .data (not saved, lvdbg persist 0) => always the default after a camera restart. */
static volatile int __attribute__((used, section(".data"))) lvg_mode = 3;   /* watchdog ON also with the debug kit (preview recovery is required in the product); 0 = Auto */
#define LVG_GAP_MS 5000u    /* a source other than the last reinit (and the watchdog always) only after 5 s = the same failure is not repaired twice */
#define LVG_MAX_MIN 6u      /* cap of reinits per 60 s from all sources (1..8; loop guard); currently max bs 2 + LAD 3 or PR 3 */
#define LVG_WD_MAX 3u       /* watchdog: cap of reinits per LV session (lv edge 0->1 / Crop mood change) => GIVEUP */
#define LVG_CHK_MS 3000u    /* FIRE health check after a reinit */
enum { LVG_BOOT = 0, LVG_PR, LVG_LAD, LVG_OFF, LVG_WD, LVG_PLAY, LVG_TEST, LVG_SRC_N };
static volatile uint32_t lvg_n[LVG_SRC_N], lvg_dn[LVG_SRC_N];   /* reinits done / refused by the budget (every call), per source */
static volatile uint32_t lvg_relearn = 0, lvg_bad = 0, lvg_fail_run = 0, lvg_held = 0;   /* fail_run = consecutive reinits without recovery; held = the watchdog only logs from now on */          /* watchdog: relearn after a mode change / checks after a reinit that were UNHEALTHY */
extern volatile int lvfix_dbgkit;   /* lvdbg present (defined at diag_attach) */
static inline int lvg_eff(void) { const int m = lvg_mode; return m == 1 ? 0 : m == 2 ? 1 : m == 3 ? 2 : (lvfix_dbgkit ? 1 : 2); }   /* 0 OFF / 1 Log-only / 2 ON */
static int lvg_konfig(char *b, int n);   /* KONFIG / LVR segment (defined at the lvg_bounce arbiter) */
/* LOG-ONLY liveness probe of the DISPLAYED buffer (LCD and HDMI according to ho_ext).
 * Why: in 1x1 2.8K 2.35 Half the preview froze for 4983 ms while the guard detected nothing: health is measured from lvfix counters
 * and the MMIO set (wd_reg), not from what is visible. This probe measures exactly that: every ~100 ms a fingerprint of 64 samples
 * + the buffer address; no change = frozen.
 * NO INTERVENTION (automatic action only after the natural behaviour has been measured) - only counters in the guard line of KONFIG/LVR.
 * Cost: 64 uncached 4-byte reads / 100 ms outside the window (ctl_task), during and outside REC. lvg2_on is a constant. */
static const int lvg2_on = 1;
static volatile uint32_t lvg2_n = 0, lvg2_ge1s = 0, lvg2_max = 0, lvg2_last_ms = 0, lvg2_last_t = 0, lvg2_last_w = 0, lvg2_last_rec = 0, lvg2_noaddr = 0;
static volatile uint32_t wd_test_n = 0, wd_inj_until = 0;   /* watchdog test - injection D1 (diag API v3 inject, triggered by the kit) */
static volatile uint32_t ply_arm, ply_n;   /* forward declaration (player) */
static volatile uint32_t e2_state, e2_rows_i; static volatile uint32_t e2_rows_after[4];
static void e2_rollback(void);
static int e2_ret; static volatile uint32_t e2_arm, e2_kick, e2_rd_n;   /* forward declaration (player) */
static volatile uint32_t wd_frozen = 0, e3_left, e2_arm;
/* Healthy FIRE = armed, live mode, last second >= FIRE_FULL_MIN complete develop frames, last frame complete, image running.
 * The single criterion for the boot screen, recovery after REC (pr_state) and api healthy. */
static inline int fire_healthy(void)
{
    return pset_armed && decl_gate() && dv_s_full >= FIRE_FULL_MIN && dv_lastrows >= LM->rows_full && dv_lastrows != 0xFFFFu && !wd_frozen
        && pyr_bad_s < PYR_BAD_SEC;   /* only PERSISTENT repetition (>= 3 s in a row) - short dropouts under load (saving after REC, writing to card) do not count */
}
/* Exported (lvplay weak): FIRE armed and live + the last n develop frames complete in a row (E2 counter of the STOP hook) + a frame
 * in the last 100 ms (an old run from before a restart during a gap does not count). Complements fire_healthy (which still decides
 * the boot screen and recovery after REC). */
int lvfix_fire_run_ok(int n)
{
    lm_sync();   /* API (lvplay task) */
    return pset_armed && decl_gate() && !wd_frozen && pyr_bad_s < PYR_BAD_SEC && dv_lastrows >= LM->rows_full && dv_lastrows != 0xFFFFu
        && n > 0 && e2f_run >= (uint32_t)n && (uint32_t)get_us_clock() - e2f_tl < 100000u;
}
/* E1 lines (zoom bounce axis from crop_rec cm_lv_apply_menu) and E2 lines (FIRE per frame) into BOOTFIX - own cap 40, not during
 * REC, nothing after the power switch. */
extern volatile uint32_t __attribute__((weak)) crop_e1[32];   /* crop_rec E1: [0] order, times from req5 +1 (0 = not seen) - described at crop_e1 */
static volatile uint32_t fz_half = 0;   /* 1 = upper part frozen (row < 1318), 2 = lower part frozen (>= 1318) - watchdog only */
/* A bad (torn) frame is dropped in mlv_lite BEFORE compression - mlv_rec_skip_frames is exported (mlv_snd calls it),
 * process_frame tests it before it picks a slot / sends it to compression. Dynamic (lvfix loads before mlv_lite). */
/* module_get_symbol does not work on 5D3 (CONFIG_TCC_UNLOAD => module_state NULL) => weak import at link time
 * (modules are linked together; silent.c imports mlv_fill_* from mlv_lite the same way). Without mlv_lite it stays ret_0 => nothing. */
extern WEAK_FUNC(ret_0) void mlv_rec_skip_frames(uint32_t count);
extern WEAK_FUNC(ret_0) uint32_t * crop_rec_sio_stats(void);   /* CM7 measurement (ADTG/CMOS hooks in the window) */
extern WEAK_FUNC(ret_0) uint32_t mlv_rec_register_cbr(uint32_t event, void *cbr, void *ctx);
static void pr_stopped_cbr(uint32_t ev, void *ctx, void *hdr)   /* MLV_REC_EVENT_STOPPED (1<<3), end of mlv_lite cleanup (after ResumeLiveView) */
{
    if (ev & (1u << 3)) { pr_state = 1; pr_t = (uint32_t)get_ms_clock(); pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }
}
static void (* volatile sk_fn)(uint32_t) = 0;
/* By design no frames are dropped in the middle of a clip (steady state measured with 0 timeouts). */
/* ASSERT mlv_lite.c:2828 on REC = start of recording: the 1st frame gets only ~38 RAW rows (fl4), the next fl0/r4095,
 * then "Compression error -3 at frame 1" (random clip, not "the 3rd clip").
 * Drop a bad frame ONLY within the first RS_START_N frames of a clip (= recording starts one frame later; nothing is dropped
 * in the middle of a clip). */
#define RS_START_N 4u
#ifndef LVFIX_BUILD
#define LVFIX_BUILD "dev"   /* the build ID is supplied by the Makefile from `git describe` */
#endif
static volatile uint32_t rs_n = 0, rs_was = 0, rs_sk = 0, sw_early = 0;   /* sw_early = premature aborts r<2375 */   /* frames (STOP lists) since REC start, dropped at start */
#define SK_OK() (rs_n <= RS_START_N)
/* Dropping bad frames at clip START also in the NATIVE mode (Crop mood 3x3 = crop_rec OFF, x1):
 * 3x3 clips (lvfix off, fix=0) - frames 1 and 3 have only 38 RAW rows (ch4 running at STOP, fl4), the rest complete => CE -3 /
 * ASSERT mlv_lite.c:2828 = the SAME clip start failure as in 1x3, only the gate was lvfix_on. Other crop modes (3K, 3.5K...) no -
 * the row thresholds come from 1x3 and are not verified there.
 * Also 3x3 40p (crop_rec timers only, 6804 / STOP list 0xFF95C360 / RAW 1920x1290 native => the r < ch4_low branch unchanged);
 * dropping still only within the first RS_START_N frames of a clip (SK_OK), nothing in the middle of a clip. */
#define SK_MODE() (lvfix_on || (&crop_preset_index && lv_dispsize == 1 && (crop_preset_index == 0 || (&crop_mood_hfr && crop_mood_hfr(0)))))
static volatile uint32_t sk_n = 0;
/* Who calls SetEDmac(4, ...)? During REC the Cartridge Rec_HD table is 0xFF93F490 (+4 = stub) and still
 * SetEDmac(4, 0x16000064) keeps coming => a path other than Flicker_StartPath. Unique (callers) + counts, separately during REC. */
#define S4_N 12
static volatile uint32_t s4_ca[S4_N], s4_d[S4_N], s4_n[S4_N], s4_nrec[S4_N], s4_used = 0, s4_over = 0;
static inline void s4_note(uint32_t ca, uint32_t dst, int rec)
{
    uint32_t i;
    for (i = 0; i < s4_used; i++) if (s4_ca[i] == ca) break;
    if (i == s4_used) { if (s4_used >= S4_N) { s4_over++; return; } s4_ca[i] = ca; s4_d[i] = dst; s4_n[i] = 0; s4_nrec[i] = 0; s4_used++; }
    s4_n[i]++; if (rec) s4_nrec[i]++;
    s4_d[i] = dst;
}
/* timing of the Canon ReadOutDone handler (STOP list -> START list) + dropped frames (START gap > 60 ms) */
static volatile uint32_t hd_tstop = 0, hd_tstart = 0, hd_max = 0, hd_skip = 0, hd_n = 0, hd_gapmax = 0;
static volatile uint32_t tm_run = 0;   /* STOP lists while the TTL (mlvl_ttl[0]) was still running (RAM reads only) */
static volatile uint32_t fr_on = 0, fr_n = 0;
static void hd_start_note(uint32_t *b)
{
    if ((((uint32_t)b) & 0x0FFFFFFFu) != (0xFF95C2F8u & 0x0FFFFFFFu)) return;   /* START list of the preview */
    uint32_t t = (uint32_t)get_us_clock();
    if (hd_tstop) { uint32_t d = t - hd_tstop; hd_lastwin = d; if (d < 100000u && d > hd_max) hd_max = d; }
    if (hd_tstart) { uint32_t g = t - hd_tstart; if (g < 2000000u) { if (g > 60000u) hd_skip++; if (g > hd_gapmax) hd_gapmax = g; } }
    hd_tstart = t; hd_n++;
    if (!RECORDING && hd_tstop) { const uint32_t d = t - hd_tstop; if (d < 100000u) { if (d > 2700u) wd_late++; if (d > 2600u) ow_26++; if (d > ow_max) ow_max = d; ow_sum += d; ow_n++; } }   /* info; + sum/count (RAM only, no reads); window outside REC per second */
    DIAG_START(t);   /* moved to the kit */
    in_win = 0;
}
int lvfix_ttlm_pre(void) { DIAG_LOG(LVFIX_LOG_TTLM, 0, 0, 0); return 0; }   /* TTLM (mlv_lite compress_task): measurement lives in the kit */
void lvfix_ttlm_post(uint32_t t_end, int sz) { DIAG_LOG(LVFIX_LOG_TTLM, 1, t_end, (uint32_t)sz); }
/* === TB PROBE AFTER A TIMEOUT (diagnostic) ===
 * Aborting ch4 -3 did not cancel it, frame k+1 still had rows 0. AbortEDmac is ASYNCHRONOUS (+0x34, completion only in the
 * interrupt) => an mlv_lite prearm right after the abort is a race. Question: are the last ~25..45 rows of frame k LOST,
 * or STUCK and they flow in with the Start of the next frame (natively 3..6 rows)? => HP timer 100 us x 400
 * (40 ms) from the timeout: ch4 pointer (C0F04408), running (C0F04400 b0), current target from SetEDmac(4) and the prearm time.
 * Read only. ABORT_ON 0 => behaviour unchanged. malloc allocation in rl_task (task context), not while LV runs. */
/* === CHANNEL TIMELINE DURING REC (ring buffer, frozen on a timeout) ===
 * Question: is it really the FIRE load (develop/pyramid) at the end of the RAW frame, and can it be shifted in time?
 * HP timer 150 us CONTINUOUSLY during REC: pointer (+8) and running (+0 b0) of channel 4 RAW, 0x0A develop-OUT, 0x0B, 0x12 CRAW,
 * 0x13/0x15 pyramid SSLT, 0x18 Hiv + ch4 target. Frozen 6 ms after the event: #ref = normal frame (fr 60), the rest = timeouts.
 * Read only. 3 records x 450 samples (67 ms). */
#define RG_N   450u
#define RG_CH  7u
typedef struct { uint32_t kind, fi, trig, end, tot; uint32_t dt[RG_N]; uint32_t p[RG_N][RG_CH + 1]; uint8_t a[RG_N]; } rg_t;
static rg_t * volatile rg = 0;
static volatile int rg_run = 0, rg_ref = 0;
static volatile uint32_t rg_post = 0;   /* rg_cur / rg_idx had no writer and were removed (the ring is never filled => an event is never recorded) */
static void rg_trigger(uint32_t kind)   /* 0 = normal reference, 1 = timeout */
{
    if (!rg_run || !rg || rg_post) return;
    if (kind == 0) { if (rg_ref || fr_n != 60u) return; rg_ref = 1; }
}
static volatile uint32_t sk_n0 = 0, sk_n4 = 0, sk_prev = 0;   /* sk_prev: the previous frame was bad */
static void sk_bad(int ab)   /* bad frame outside a timeout - (abort ch4 when running) + drop in mlv_lite */
{
    if (!RECORDING || !sk_fn || !SK_MODE() || !SK_OK()) return;   /* clip start only (SK_OK); SK_MODE */
    sk_prev = 1; rs_sk++;
    if (ab && (MEM(0xC0F04400u) & 1u)) {
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++; if (MEM(0xC0F04400u) & 1u) sw_abf++;
    }
    sk_fn(1); sk_n++; if (ab) sk_n4++; else sk_n0++;
}
/* PLAYBACK TEST SERIES within one power-on. Outside the series ser_on = 0 => normal behaviour. */
#define SV_NO_CH4AB 8u   /* no ch4 abort (raw OFF) - only count when ch4 is running */
#define SV_NO_870   16u  /* do not write 38870/3887C (copy A->B) - skew 0 */
#define SV_TB     1024u  /* recipe S0 (DSUNPACK 08060, port 2), only Shrek IN-B -> IN-A (3801C=0x22, fall back to A) */
#define TB_ON() (ser_on && (ser_fl & SV_TB))
#define SV_SEQ    4096u  /* source = sequence of decoded frames (ser_seq[e3_done % ser_seq_n]) */
/* SERIES D: vertical DECIMATION of the preview in the read descriptor RD 0x2A (the only coherent lever before develop).
 * Shrek/develop geometry UNCHANGED, only off1b/ya/yn/off3 change. */
#define SV_LIVE   8192u   /* source = ML RAW buffer from row 0 (last live frame, real colours) - no checkerboard */
static volatile uint32_t hr_step = 1, hr_n = 0, hr_skip = 0; static volatile int32_t hr_row0 = 0;   /* decimation of the player session (api hw_rd) */   /* readback of RD 0x2A after SetEDmac: +0x0C (xb/yb), +0x14 (ya/yn?), +0x28 (off3) */
static uint8_t *ser_seq[32]; static volatile uint32_t ser_seq_n = 0, ser_seq_hold = 1;
/* player session state (display source ps.show = last decoded frame, uncached address) - shared with lvplay */
static struct lvfix_play_state ps;
static const struct lvfix_client *cl = 0;   /* registered player (lvplay) */
#define SV_EXT_SRC  32u  /* source = decoded MLV frame (ser_ext), not the checkerboard */
static volatile uint32_t ser_on = 0, ser_fl = 0, ser_alt_sub = 0, ser_ch4_seen = 0, ser_conn1_bad = 0;
static volatile uint32_t ser_cf = 0, ser_cs = 0;
static const uint32_t *dlv_excl = 0;   /* registers additionally excluded from the START/STOP copy */   /* record of Canon writes (m15) during decoding in LV */
static volatile int ser_idx = 0; static volatile uint32_t ser_vi = 0;
static volatile uint32_t ser_xreg = 0, ser_xval = 0; static const uint32_t *volatile ser_xl = 0;
static volatile uint32_t ser_r38870 = 0x08E70207u, ser_r3887C = (16u + 486u) << 16 | 16u;
static uint32_t ser_bp1 = 0, ser_bp2 = 0;
static volatile uint32_t e3_done, e3_route;
#define SER_ALTREG(r) ((r) == 0xC0F3845Cu || (r) == 0xC0F3847Cu || (r) == 0xC0F3848Cu || (r) == 0xC0F384ACu || (r) == 0xC0F384BCu || \
                       (r) == 0xC0F384DCu || (r) == 0xC0F384ECu || (r) == 0xC0F3850Cu || (r) == 0xC0F3851Cu || (r) == 0xC0F3853Cu)
static void r5w_snap(uint32_t *w, uint32_t t0)
{
    w[0] = (uint32_t)get_us_clock() - t0;
    w[1] = edmac_get_state(0x19u); w[2] = edmac_get_pointer(0x19u) - edmac_get_address(0x19u); w[3] = edmac_get_length(0x19u);
    w[4] = edmac_get_state(0x11u); w[5] = edmac_get_pointer(0x11u) - edmac_get_address(0x11u); w[6] = edmac_get_length(0x11u);
    w[7] = (edmac_get_state(0x2Au) ? 1u : 0u) | ((MEM(0xC0F04400u) & 1u) << 1) | (edmac_get_state(0x1Du) ? 4u : 0u) | (edmac_get_state(0x21u) ? 8u : 0u)
         | ((MEM(0xC0F26300u) & 1u) << 4) | ((MEM(0xC0F26400u) & 1u) << 5);
    w[8] = edmac_get_pointer(0x2Au) - edmac_get_address(0x2Au); w[9] = (MEM(0xC0F04408u) & 0x1FFFFFFFu) - (sw_dst4 & 0x1FFFFFFFu);
    w[10] = MEM(0xC0F08060u); w[11] = MEM(0xC0F37270u); w[12] = (&mlvl_ttl[0] != 0) ? mlvl_ttl[3] : 0u;
}
static void r5w_tick(int last_expiry, void *priv)   /* frame B (3 ms after A) - read only */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || r5w_k >= R5W_N) return;
    uint32_t b[16]; r5w_snap(b, (&mlvl_ttl[0] != 0) ? mlvl_ttl[1] : 0u);
    r5w[r5w_k][13] = b[2]; r5w[r5w_k][14] = b[5]; r5w[r5w_k][15] = b[1] | (b[4] << 1) | (b[7] << 2);
    r5w_k = R5W_N;   /* B done */
}
/* One late compression => from then on ch4 is not finished at STOP (c4 1755..1822 < 1846) in 89/99 STOPs => ES does not arm
 * (ch4 running, es_busy 76), the ML slurp waits 2 ms => ch4 is armed only after the stream started => the next frame is incomplete
 * again = a CHAIN until the end of the clip => 52x Compression -3 => ASSERT mlv_lite 3067. In 3.3K 16:9 the chain is broken by
 * ES2b; the other Full REC modes (3K/2.8K/2.5K 16:9, 2.39/2.35, 3.5K) had no breaker.
 * Normally ch4 is finished at STOP (measured 0/101) => it acts only on a failure (measured 0 interventions in 32 clips) => always on. */
static volatile uint32_t cb1_n = 0, cb1_ab = 0, cb1_f = 0, cb1_mv = 0;
/* Frame budget recon:
 * passive during REC with preview, ONLY with the debug kit (rb_on = kit attached && clip with a policy, set in PREPARING; nothing
 * without the kit). Behaviour unchanged: no extra MMIO reads or writes,
 * extra clock reads: 4x per compression (lossless_seg in compress_task, 2 of them in the tail) + pk 1x + eh 1x per frame (observer
 * effect ~6 us/frame, of which ~2 us in the tail and ~1 us after START).
 * rb_u[] = record parallel to r5_tr (same indices, 40 + last 8): tp preparation tc0 -> after TTL_Start, tq tc0 -> after TTL_Prepare,
 * tl tail SW end - CBR (all 10 us),
 * ee E = SW end of compression of the interval - ch4 ISR of the next frame (10 us, signed; 0x7FFF = invalid / compression running),
 * pk START list (FF95FD04) after STOP (10 us),
 * eh length of e2_hook (10 us), ne / nl = engio / pair-list calls STOP -> START, rb: 1 W (TTL_Prepare waited in the lock),
 * 2 CF write running at STOP, 4 SD write running at STOP,
 * 8 segments valid, 16 START list recognised by content (not by ROM address), 32 tail above Evf (run_prio 0x0E in the tail). */
typedef struct { uint16_t tp, pk; int16_t ee; uint8_t tq, tl, eh, ne, nl, rb; } rbu_t;
static rbu_t rb_u[R5_TRN];
static volatile uint32_t rb_on = 0, rb_sid = 0, rb_eng0 = 0, rb_rov0 = 0, rb_tst = 0;
/* rb_sg (clip): [0] measured, [1] W, [2..7] sum/max A (tc0 -> after Prepare), B (after Prepare -> before Start = our
 * EngDrvOut/SetEDmac/CBR/SetFlags), C (TTL_Start),
 * [8] n tail above Evf, [9..14] sum/max D (CBR -> wakeup), E (TTL_Stop), F (TTL_Finish + return to mlv_lite), [15] n tail below Evf,
 * [16..18] sum D/E/F below Evf, [19] F max below Evf,
 * [20..22] HW (CBR - after Start) sum/min/max, [23] inconsistent times, [24] not measured (running at STOP / no new compression /
 * 2 completions in 1 interval),
 * [25] n without RD, [26] preparation sum without RD, [27] preparation sum with RD, [28..35] n / preparation sum by compression start
 * after STOP (< 5 / 5..6.5 / 6.5..7.5 / > 7.5 ms).
 * rb_ehk: E bins < -1 | -1 ... +1.5 in 0.25 steps | >= +1.5 ms | invalid; rb_e2: eh n/sum/max us; rb_pk: [0] START list by ROM
 * address, [1] by content, [2] n with st, [3] sum pk - st (10 us), [4] max;
 * rb_nn: n, ne sum/max, nl sum/max; rb_wst: st by write at STOP (none / CF / SD / both): n, sum (10 us). */
static volatile uint32_t rb_sg[36], rb_ehk[13], rb_e2[3], rb_pk[5], rb_nn[5], rb_wst[8];
static volatile int32_t rb_emax = -1000000;
#define RB_ACC(s, m, v) do { (s) += (v); if ((v) > (m)) (m) = (v); } while (0)
static inline uint8_t rb_s8(uint32_t v) { return (uint8_t)(v > 255u ? 255u : v); }
static inline rbu_t *rb_ue(uint32_t i) { return &rb_u[i < 40u ? i : 40u + ((i - 40u) & 7u)]; }
static inline rbu_t *rb_uc(void) { return (r5_keep && r5_trn) ? rb_ue(r5_trn - 1u) : 0; }
static void rb_fin(uint32_t i, uint32_t a, uint32_t z)   /* STOP hook: finish the record of interval i (r5_tprev = its STOP); RAM only, no clock reads */
{
    rbu_t *u = rb_ue(i);
    const uint32_t run = (&mlvl_ttl[0] != 0) ? mlvl_ttl[0] : 1u;
    if (!run && z && es2_tisr && (uint32_t)(z - r5_tprev) < 90000u) {   /* E relative to the ch4 ISR of this (next) frame */
        const int32_t E = (int32_t)(z - es2_tisr);
        u->ee = (E <= -327670 || E >= 327670) ? (int16_t)0x7FFF : (int16_t)(E / 10);
        rb_ehk[(E < -1000) ? 0 : (E >= 1500) ? 11 : 1 + (E + 1000) / 250]++; if (E > rb_emax) rb_emax = E;
    } else rb_ehk[12]++;
    if (run || !a || &lossless_seg[0] == 0 || (uint32_t)(a - r5_tprev) > 45000u) { rb_sg[24]++; return; }
    const uint32_t id = lossless_seg[6];
    if (id == rb_sid) { rb_sg[24]++; return; }
    if (id - rb_sid > 1u) rb_sg[24] += id - rb_sid - 1u;   /* 2+ completions in 1 interval: only the last one is measured */
    rb_sid = id;
    const uint32_t s0 = lossless_seg[0], s1 = lossless_seg[1], s2 = lossless_seg[2], s3 = lossless_seg[3], s4 = lossless_seg[4], cb = (&lossless_cbr_t != 0) ? lossless_cbr_t : 0u;
    if (!(s0 - a < 20000u && s1 - s0 < 20000u && s2 - s1 < 20000u && cb - s2 < 60000u && s3 - cb < 20000u && s4 - s3 < 20000u && z - s4 < 20000u)) { rb_sg[23]++; return; }
    const uint32_t A = s0 - a, B = s1 - s0, C = s2 - s1, D = s3 - cb, E2 = s4 - s3, F = z - s4, hw = cb - s2, P = s2 - a, kp = (lossless_seg[7] == R5_CPRIO) ? 1u : 0u, w = lossless_seg[5] ? 1u : 0u;
    volatile uint32_t *g = rb_sg;
    u->rb |= (uint8_t)(8u | w | (kp ? 32u : 0u)); u->tp = (uint16_t)(P / 10u); u->tq = rb_s8(A / 10u); u->tl = rb_s8((z - cb) / 10u);
    g[0]++; g[1] += w; RB_ACC(g[2], g[3], A); RB_ACC(g[4], g[5], B); RB_ACC(g[6], g[7], C);
    if (kp) { g[8]++; RB_ACC(g[9], g[10], D); RB_ACC(g[11], g[12], E2); RB_ACC(g[13], g[14], F); }
    else { g[15]++; g[16] += D; g[17] += E2; g[18] += F; if (F > g[19]) g[19] = F; }
    g[20] += hw; if (hw < g[21]) g[21] = hw; if (hw > g[22]) g[22] = hw;
    { const r5t_t *e = r5_tre(i); if (e->rg == 0xFFFFu || !e->rg) { g[25]++; g[26] += P; } else g[27] += P; }   /* preparation without RD vs with RD */
    { const uint32_t ts = a - r5_tprev, b = ts < 5000u ? 0u : ts < 6500u ? 1u : ts < 7500u ? 2u : 3u; g[28u + 2u * b]++; g[29u + 2u * b] += P; }   /* preparation by frame phase */
}
static void rb_new(uint32_t i)   /* STOP hook: new record (RAM only) */
{
    rbu_t *u = rb_ue(i); memset(u, 0, sizeof(*u)); u->ee = (int16_t)0x7FFF;
    if (&mlvl_wbusy[0] != 0) u->rb = (uint8_t)((mlvl_wbusy[0] ? 2u : 0u) | (mlvl_wbusy[1] ? 4u : 0u));
    rb_eng0 = r5_eng; rb_rov0 = hk_calls[5]; rb_tst = 0;
}
static void rb_stn(uint32_t tn, uint16_t st)   /* engio hook, 1st START (C0F42000=1) of the interval: ne / nl, st by write, time for eh */
{
    rbu_t *u = rb_uc(); if (!u) return;
    const uint32_t ne = r5_eng - rb_eng0, nl = hk_calls[5] - rb_rov0, c = (u->rb >> 1) & 3u;
    u->ne = rb_s8(ne); u->nl = rb_s8(nl);
    rb_nn[0]++; RB_ACC(rb_nn[1], rb_nn[2], ne); RB_ACC(rb_nn[3], rb_nn[4], nl);
    rb_wst[2u * c]++; rb_wst[2u * c + 1u] += st;
    rb_tst = tn | 1u;
}
static void rb_ehn(void)   /* engio hook right after e2_hook (1 clock read) */
{
    const uint32_t d = (uint32_t)get_us_clock() - rb_tst; rb_tst = 0;
    rbu_t *u = rb_uc(); if (u) u->eh = rb_s8(d / 10u);
    rb_e2[0]++; RB_ACC(rb_e2[1], rb_e2[2], d);
}
static void rb_pkn(const uint32_t *b)   /* rov hook (pair-list): START list of the RAW x5 path FF95FD04 = 12 pairs, first C0F37270=1, last C0F08090=1 (from ROM) */
{
    if (!r5_keep || !r5_tprev) return;
    rbu_t *u = rb_uc(); if (!u || u->pk) return;
    const uint32_t a = (uint32_t)b; uint32_t how;
    if ((a & 0x0FFFFFFFu) == (0xFF95FD04u & 0x0FFFFFFFu)) how = 0u;
    else if (a >= 0x1000u && !(a & 3u) && b[0] == 0xC0F37270u && b[1] == 1u && b[22] == 0xC0F08090u && b[23] == 1u) how = 16u;
    else return;
    u->pk = r5_t10((uint32_t)get_us_clock(), r5_tprev); u->rb |= (uint8_t)how; rb_pk[how ? 1 : 0]++;
    { const r5t_t *e = r5_trc(); if (e && e->st) { const uint32_t d = u->pk >= e->st ? (uint32_t)(u->pk - e->st) : 0u; rb_pk[2]++; RB_ACC(rb_pk[3], rb_pk[4], d); } }
}
/* STOP->START makes 112..117 engio hook calls, each a full engio_hook_b (measured); an SD write during
 * spanning delays the window by another 0.15 ms (measured): prefilter at the TOP of engio_hook during REC a1 - passes only C0F42000
 * (e2_hook, e6_sslt_stop, st/ss), C0F380F0 (e2_hookA, la) and C0F383D4/DC (X5T12 window), everything else r5_eng++ and straight back.
 * Equivalence: during REC in a1 (A1F, e3_done >= 4) engio_hook_b only does diagnostics for other
 * registers (lm_sync = mode pointer, a1w/x5s/CZ9/a1o only for passed registers, e12 -> only the a1f_e12skip counter, e9 counter).
 * Tester levers (x5d_trk) turn the prefilter off. g1_pf never ran because of the !ser_on gate - here the gate has no ser_on.
 * Always on for every clip with a preview policy (kd1_arm = keep in PREPARING); measured ABAB: 2031 DL 0/0 vs 47/69, st -0.33 ms.
 * Decided once per frame in the STOP hook (kd1_upd).
 * Clip counters kd1_c: [0] frames with prefilter, [1] skipped, [2] passed (with kd1_act), [3] readback of kd1_arm in PREPARING.
 * Nothing after the power switch (fx_pwr_ev in the hook). */
static volatile uint32_t kd1_arm = 0, kd1_act = 0, kd1_c[4];
static void kd1_upd(void);   /* defined after e3_done */
/* ch4 still running at STOP => if it is writing the remaining rows, leave it (max 300 us, stall 50 us); if it stands still, the stream
 * ended and ch4 waits for rows of the next frame => clean abort at once, so ES / the ML slurp arms the next frame in time.
 * Returns 0 = finished / not running, 1 = abort, 2 = abort did not take effect within 200 us. */
static uint32_t c4_stop_abort(uint32_t t0, volatile uint32_t *mv)
{
    uint32_t lp = MEM(0xC0F04408u), tl = t0, now = t0;
    while (MEM(0xC0F04400u) & 1u) { now = (uint32_t)get_us_clock(); const uint32_t q = MEM(0xC0F04408u); if (q != lp) { lp = q; tl = now; (*mv)++; } else if (now - tl > 50u || now - t0 > 300u) break; }
    if (!(MEM(0xC0F04400u) & 1u)) return 0u;
    AbortEDmac(4u);
    const uint32_t ta = (uint32_t)get_us_clock(); while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
    return (MEM(0xC0F04400u) & 1u) ? 2u : 1u;
}
#define OG8_SH(r) (*(volatile uint32_t *)(MEM(0x29B84u) | ((r) & 0x3FFFFu)))   /* Canon register shadow (ROM FF290D1C) */
static const uint32_t og8_r[10] = { 0xC0F0440Cu, 0xC0F04410u, 0xC0F04414u, 0xC0F04418u, 0xC0F0441Cu, 0xC0F04420u, 0xC0F04424u, 0xC0F04428u,
                                    0xC0F04404u, 0xC0F05010u };
static void og8_set(uint32_t nd, const struct edmac_info *in, uint32_t fl)   /* OG8C4: = ConnectWriteEDmac(4, 0) + SetEDmac(4, nd, in, fl) */
{
    volatile uint32_t *const t = (volatile uint32_t *)(0x4EDA0u + 4u * 32u);   /* Canon channel table entry of ch4 */
    uint32_t v[10];
    v[0] = (in->xn | (in->yn << 16)) & ~0xF000E000u; v[1] = (in->xb | (in->yb << 16)) & ~0x80000001u; v[2] = (in->xa | (in->ya << 16)) & ~0x80000001u;
    v[3] = in->off1b & ~0xFFF80001u; v[4] = in->off2b & ~1u; v[5] = in->off1a & ~0xFFF80001u; v[6] = in->off2a & ~1u; v[7] = in->off3 & ~1u;
    v[8] = (t[1] & ~0xE0001007u) | fl; t[1] = v[8];   /* FFA02D5C..D70 */
    v[9] = 0u;                                        /* connection: write ch4 <- port 0 */
    uint32_t m = 0;
    static const uint8_t ord[10] = { 9, 0, 1, 2, 3, 4, 5, 6, 7, 8 };   /* Canon order: connection, sizes 0x0C..0x28, flags */
    for (int i = 0; i < 10; i++) { const uint32_t k = ord[i], r = og8_r[k]; if (OG8_SH(r) != v[k]) { MEM(r) = v[k]; OG8_SH(r) = v[k]; m |= 1u << k; og8_n[k]++; } }
    const uint32_t a = nd & ~0x40000000u;
    MEM(0xC0F04408u) = a; OG8_SH(0xC0F04408u) = a;   /* as FF290C80 */
    t[0] = 0u;                                        /* as the SetEDmac wrapper */
    og8_c[0]++; if (m) { og8_c[1]++; og8_c[2] |= m; }
}
static uint32_t es246_arm(volatile a3e_t *e, uint32_t run, uint32_t t0, uint32_t vs)   /* a3_stop during REC (lever lvfix_es246, og2_rec); 1 = armed; nothing after the power switch (caller) */
{
    volatile uint32_t *const c = a3_cr;
    c[0]++;
    if (!vs) { c[5]++; return 0u; }   /* the previous frame's vsync did not run => mlv_lite target unknown => ML slurp path */
    if (run) {   /* our capture of the previous frame should have completed ~0.2 ms before this STOP */
        if (MEM(0xC0F04408u) == (uint32_t)shamem_read(0xC0F04408u)) { c[7]++; return 0u; }   /* 0 B = dead ch4: normal logic / K4 */
        uint32_t mv = 0; const uint32_t ab = c4_stop_abort(t0, &mv);   /* writing its tail => wait <= 300 us; stands still = lost the start of the stream => abort */
        if (ab == 0u) c[3]++;
        else { c[2]++; e->fl |= A3F_ABST; }   /* torn record (no drop: SK_MODE() is 0 in 2.46 without the live preview) */
        if (ab == 2u) { c[4]++; return 0u; }
    }
    const uint32_t nd = mlvl_next_raw();
    if (!nd || !es_w || !es_h) { c[6]++; return 0u; }   /* buffer_full / end of REC / no ML slurp yet */
    struct edmac_info in; memset(&in, 0, sizeof(in)); in.xb = es_w; in.yb = es_h - 1u;   /* same as ML edmac_raw_slurp, ES720 and E40 */
    a3x_note(0xAFu);   /* A3X: cost of the ch4 setup (0xAF -> 0xB0) and of StartEDmac (0xB0 -> 0xA9) */
    if (lvfix_og8c4) { const uint32_t tf = (uint32_t)get_us_clock(); og8_set(nd, &in, EDMAC_8_BYTES_PER_TRANSFER);
                       const uint32_t d = (uint32_t)get_us_clock() - tf; if (d > og8_c[3]) og8_c[3] = d; }
    else { ConnectWriteEDmac(4u, 0u); SetEDmac(4u, (void *)nd, &in, EDMAC_8_BYTES_PER_TRANSFER); }
    a3x_note(0xB0u);
    StartEDmac(4u, 0);
    es_dst = nd & 0x1FFFFFFFu; sw_dst4 = nd; c[1]++; e->fl |= A3F_ARM;   /* es_gate: ch4 = our target => the ML slurp skips; sw_rows measures against it */
    { const uint32_t d = (uint32_t)get_us_clock() - t0; if (d > c[8]) c[8] = d; }
    return 1u;
}
static void es246p_isr(void)   /* ch4 completion ISR during REC (lever lvfix_es246p); Connect/Set/StartEDmac are MMIO only (ES2) */
{
    volatile uint32_t *const c = es246p_c;
    const uint32_t now = (uint32_t)get_us_clock();
    if (!es246p_tstop || now - es246p_tstop < 20000u) { c[1]++; return; }   /* completion right after a STOP (shifted frame / abort) => STOP path */
    if (es246_vsn != es246_sn) { c[2]++; return; }   /* vsync of this frame not done => mlv_lite target unknown */
    if (MEM(0xC0F04400u) & 1u) { c[3]++; return; }   /* never re-arm a running ch4 */
    const uint32_t nd = mlvl_next_raw();
    if (!nd || !es_w || !es_h) { c[4]++; return; }   /* buffer_full / end of REC / no ML slurp yet */
    struct edmac_info in; memset(&in, 0, sizeof(in)); in.xb = es_w; in.yb = es_h - 1u;   /* same as es246_arm */
    ConnectWriteEDmac(4u, 0u); SetEDmac(4u, (void *)nd, &in, EDMAC_8_BYTES_PER_TRANSFER); StartEDmac(4u, 0);
    es_dst = nd & 0x1FFFFFFFu; sw_dst4 = nd; es246p_arm = 1u; c[0]++;   /* es_gate: ch4 = our target => the ML slurp skips; sw_rows measures against it */
}
static void sw_stop_wait(uint32_t *b)
{
    if (RECORDING && (((uint32_t)b) & 0x0FFFFFFFu) == (0xFF95FD6Cu & 0x0FFFFFFFu)) {   /* x5 STOP during REC (passive, 3 reads) */
        uint32_t run = MEM(0xC0F04400u) & 1u, r = sw_rows(), h = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u;
        r0_n++; if (run) r0_run++;
        if (r == 0xFFFFu) r0_inv++;
        else { if (r < r0_rmin) r0_rmin = r; if (r > r0_rmax) r0_rmax = r; uint32_t d = h > r ? h - r : 0u; r0_b[d <= 2u ? 0 : d < 32u ? 1 : d < 256u ? 2 : 3]++; }
        r0_tstop = (uint32_t)get_us_clock();
        if (es2_act && r5_keep && !fx_pwr_ev) {   /* R2 interval STOP->STOP; ES2 dt (arming - STOP hook, negative = before STOP); ES2b */
            if (es2_tprev) { const int32_t iv = (int32_t)(r0_tstop - es2_tprev) - 41708; es2_ivn++; if (iv < es2_ivmin) es2_ivmin = iv; if (iv > es2_ivmax) es2_ivmax = iv; if (iv > 300 || iv < -300) es2_ivbad++; }
            es2_tprev = r0_tstop;
            const uint32_t armed = es2_tarm ? 1u : 0u;   /* ES2 armed the next frame before this STOP => a running ch4 = waiting for the new stream (OK) */
            if (es2_tarm) { const int32_t dt = (int32_t)(es2_tarm - r0_tstop); es2_dtn++; if (dt < es2_dtmin) es2_dtmin = dt; if (dt > es2_dtmax) es2_dtmax = dt; es2_tarm = 0; }
            if (run && !armed) {   /* ES2b: at STOP ch4 is still writing a frame armed late (ES / ML slurp) = incomplete => the cascade would continue */
                const uint32_t ab = c4_stop_abort(r0_tstop, &es2_ab_mv);
                if (ab) {   /* stands still => stream ended => abort at once */
                    es2_ab_n++; if (ab == 2u) es2_ab_f++; kc_ab(r5_trc());   /* KC1: DL(k) -> incomplete k+1 */
                    r5_skipn = 1u; es2_skrd_n++;   /* an incomplete frame never goes to the preview */
                    if (es2_pk_n < 4u) es2_rsample(es2_pk[es2_pk_n++], sw_dst4, (int32_t)r);   /* passive: where rows are missing */
                    { const r5t_t *pe = r5_trc(); const int32_t hw = (pe && pe->hw != 0xFFFFu) ? (int32_t)pe->hw : -1; if (hw >= 480) es2_pc_late++;   /* RD of the preceding interval */
                      if (es2_pc_n < 4u) { volatile int32_t *q = es2_pc[es2_pc_n++]; q[0] = (int32_t)r0_n; q[1] = hw; q[2] = pe ? (int32_t)pe->st : -1; q[3] = 0; q[4] = pe ? (int32_t)pe->fl : -1; } }
                }
            }
            else if (armed && !es2_ref_ok && r0_n > 5u && es2_done_dst) { es2_ref_req = es2_done_dst; es2_ref_ok = 1u; }   /* reference = complete frame; ~80 uncached reads only after the R copy (outside the ISR->START window) */
        }
        if (r5_keep && !es2_act && run && !fx_pwr_ev) {   /* other Full REC modes - break the chain of incomplete frames like ES2b (before ES below) */
            cb1_n++;
            const uint32_t ab = c4_stop_abort(r0_tstop, &cb1_mv);
            if (ab) { cb1_ab++; if (ab == 2u) cb1_f++; r5_skipn = 1u; kc_ab(r5_trc()); }   /* incomplete frame not to the preview; KC1 */
        }
        if (r5_keep && &mlvl_ttl[0] != 0 && mlvl_ttl[0] && r0_tstop - mlvl_ttl[1] > 36000u && r5w_n < R5W_N && mlvl_ttl[3] != r5w_id && !fx_pwr_ev) {   /* TTL watchdog */
            const uint32_t k = r5w_n++; r5w_id = mlvl_ttl[3]; r5w_snap((uint32_t *)r5w[k], mlvl_ttl[1]); r5w_k = k;
            SetHPTimerAfterNow(3000, r5w_tick, r5w_tick, 0);
        }
        if (r5_keep && &mlvl_ttl[0] != 0) {   /* KC1: c = SW end of the last finished compression - nearest STOP (compression takes ~34 ms => |c| < 20 ms is unambiguous) */
            const uint32_t tid = mlvl_ttl[3], z = mlvl_ttl[2];
            if (tid != kc_tid && kc_sp) { if (tid - kc_tid > 1u) kc_c[6] += tid - kc_tid - 1u; kc_cnote(((int32_t)(z - kc_sp) > 20000) ? (int32_t)(z - r0_tstop) : (int32_t)(z - kc_sp)); }
            kc_tid = tid; kc_sp = r0_tstop; }
        if (r5_keep) {   /* timeline - finish the previous frame (TTL start/end relative to its STOP), start a new one */
            if (r5_trn) { r5t_t *e = r5_tre(r5_trn - 1u); const uint32_t a = (&mlvl_ttl[0] != 0) ? mlvl_ttl[1] : 0u, z = (&mlvl_ttl[0] != 0) ? mlvl_ttl[2] : 0u;
                e->ts = a ? r5_t10(a, r5_tprev) : 0xFFFFu; e->te = z ? r5_t10(z, r5_tprev) : 0xFFFFu; if (&mlvl_ttl[0] != 0 && mlvl_ttl[0]) e->fl |= 1u; e->fl |= (uint8_t)r5_tfl;
                if (e->ts != 0xFFFFu && e->re && e->re != 0xFFFFu && e->ts >= e->re) { const uint32_t g = (uint32_t)(e->ts - e->re); r5_gn++; r5_gs += g; if (g > r5_gmax) r5_gmax = g; if (g > 100u) r5_g1++; } }   /* TTL start - RD end (10 us) */
            kd1_upd();   /* decision for the window of this frame */
            if (rb_on) { if (r5_trn) rb_fin(r5_trn - 1u, (&mlvl_ttl[0] != 0) ? mlvl_ttl[1] : 0u, (&mlvl_ttl[0] != 0) ? mlvl_ttl[2] : 0u); rb_new(r5_trn); }
            r5t_t *n = r5_tre(r5_trn); memset(n, 0, sizeof(*n)); n->kc = 0xFFFFu; n->c4 = (uint16_t)(r > 0xFFFFu ? 0xFFFFu : r); if (run) n->fl |= 64u;   /* kc -1 = interval without a copy */
            { const uint32_t d = es2_tisr ? r0_tstop - es2_tisr : 0xFFFFFFFFu; n->ds = (uint8_t)(d / 10u > 255u ? 255u : d / 10u);   /* ch4 ISR -> our STOP hook */
              if (!evf_ctx_ok()) n->x3 = 0x80u; else if (MEM(EVF_CTX + 0x38u)) n->x3 = 8u; }
            if (r5_dlre) { r5_dlstop++; r5h_stop(); }   /* RD ran until STOP => STOP releases the compression; r5h_stop probe */
            r5_trn++; r5_tprev = r0_tstop; r5_tfl = 0; r5_cpend = 0; r5_slrn0 = slr_n; r5_rdrun = 0; r5_dlre = 0;   /* RD of the previous interval is no longer valid */
        }
        if (r5_keep && !r5_dl && &mlvl_rx && &mlvl_ry && mlvl_rx > 0 && mlvl_ry > 0) {   /* compression deadline = STOP + 44.6 ms - T_c - 0.7 ms (T_c ~ 1.8 + 5.17 ms/Mpx, measured) */
            const uint32_t kp = (uint32_t)mlvl_rx * (uint32_t)mlvl_ry / 1000u; r5_tc = 1800u + kp * 517u / 100u;
            { const uint32_t tcl = r5_tc + r5_tc / 16u; r5_dl = (tcl + 4000u < r5_dlbe) ? r5_dlbe - 1000u - tcl : 1u; } if (r5_dl > 30000u) r5_dl = 30000u; if (r5_dl >= 3000u && r5_dl < R5_DLMIN) r5_dl = R5_DLMIN; if (r5_dl > R5_DLSTK) r5_dl = R5_DLSTK; }   /* deadline max STOP + R5_DLSTK; T_c x1.06 + 1 ms (measured 2.39 T_c 25.9 vs estimate 24.85) */
        r5_hwp = 0; r5_ltdp = 0;
        if (r5_keep && r5_ttl_on()) { r5_ttlstop++; r5_ttlq[(r0_n >> 6) > 3u ? 3u : (r0_n >> 6)]++;   /* position in the clip (per 64 frames) */
            { const uint32_t hw = &lossless_cbr_t ? lossless_cbr_t : 0u;   /* has the HW end of this compression (CBR) already happened? */
              if (hw && (int32_t)(hw - mlvl_ttl[1]) > 0) { r5_hws++; const int32_t d = (int32_t)(r0_tstop - hw); if (d > (int32_t)r5_hwsmax) r5_hwsmax = (uint32_t)d; } else { r5_hwr++; r5_hwp = 1u; } }
            if (r5_fsc && RECORDING && !fx_pwr_ev && !r5_skipn) { r5_ltdp = 1u; r5_ltdc[0]++; }   /* the latch decides (TTL tests again there) */
            else r5_skipn = 1u; }   /* compression still running => next frame without a1 (no C0F37/C0F08 writes) */
        const uint32_t r5res = (r5_keep && x5a1_on && e3_left > 1u && r5_dl >= 3000u && !r5_skipn) ? 1u : 0u;   /* RD of this frame will run => compression waits for its end */
        if (r5res && r4b_sem && &crop_cm_norec && crop_cm_norec && !fx_pwr_ev) {   /* fictive RD of the frame = STOP + 2.9 ... 8.9 ms (compression of the previous frame waits) */
            r4b_arm++; r4b_pend = 1; if (r5res) r5_res++;
            if ((uint32_t)SetHPTimerAfterNow(r5res ? (int)r5_dl : 8900, r4b_tick, r4b_tick, 0) & 1u) { r4b_hpbad++; r4b_pend = 0; }
        }
    }
    if (x5a1_stop && (((uint32_t)b) & 0x0FFFFFFFu) == (x5a1_stop & 0x0FFFFFFFu)) {   /* x5 STOP list (0xFF95FD6C, same content as x1 0xFF95C360) */
        DIAG_LOG(LVFIX_LOG_CZ8, 0, 0, 0);   /* CZ8/CZ9 passive (debug kit): ch4 at x5 STOP + STOP time for the slurp */
        if (a1s_end == 1u) { a1s_rb1 = (uint32_t)shamem_read(0xC0F383D4u); a1s_end = 2u; }   /* window shadow at the 1st STOP after a1 ends (crop_rec has already written it) */
        a1p_stop(x5a1_on && (TB_ON() || a0_s3) && e2_state == 2u && e3_left > 1u);   /* prepro area in a1 / restore; gate = an a1 frame runs and the next one will be a1 (before e2_rollback); also outside TB: P+H are on the RAW side, not the Shrek input */
        if (x5a1_on && !fx_pwr_ev) {   /* as in x1: end of the test frame (nothing after the power switch) */
            
            if (!RECORDING || !r5_keep || !es2_act) v1_stop();   /* ch4 per frame + V1 switch (abort only while a1_v1 and ch4 run) - before the HW path rollback */
            else { v1_ts = (uint32_t)get_us_clock(); g1_v1n++; }   /* during REC only the STOP time (latch latency in e2_hookA); ch4 statistics at STOP are in R0 */
            if (e2_state == 2u) e2_rollback();
            else if (e2_state == 3u && e2_rows_i < 4u) e2_rows_after[e2_rows_i++] = dv_lastrows;
            if (r5_rm) { r5_done = r5_slr; if (!a1p_on && !a1h_on) r5_rmstops++; }   /* frame N is in the target of the last slurp; RAW REC mode confirmed (P/H restored) */
            if (a1s_req) { if (&crop_x5_a1win) crop_x5_a1win = 1; a1s_req = 0; a1s_tarm = (uint32_t)get_us_clock(); e2_arm = 1; }   /* a1 window + start in the SAME hook (registers read live by HW are written only synchronously from the hook) */
            if (O4L_SET(x5a1_wt) && &crop_x5_8024) { const int v = (o4l_req && (!RECORDING || r5_keep) && e3_left > 1u && !r5_skipn) ? (int)o4l_w(x5a1_wt) : 0; if (crop_x5_8024 != v) { crop_x5_8024 = v; o4l_sw++; } }   /* O4L: IN-A W from the next frame (crop_rec writes it in the STOP->START window, like the a1 window) */
        }
        if (es_ok && r5_keep && RECORDING && x5a1_on && !fx_pwr_ev && es_w && es_h) {   /* ES: arm ch4 for the next frame right away (the stream starts ~3.7 ms after STOP) */
            const uint32_t nd = mlvl_next_raw();
            if (nd && !(MEM(0xC0F04400u) & 1u)) {
                edmac_raw_slurp((void *)nd, (int)es_w, (int)es_h); es_dst = nd & 0x1FFFFFFFu; es_arm++; es2_reg_cbr();   /* ML replaced the CBR => register ours again */
                const uint32_t dt = (uint32_t)get_us_clock() - r0_tstop; if (!es_tmin || dt < es_tmin) es_tmin = dt; if (dt > es_tmax) es_tmax = dt;
            } else if (nd) es_busy++;
        }
        if (r5_keep) { r5t_t *e = r5_trc(); if (e) { const uint32_t d = (uint32_t)get_us_clock() - r0_tstop; e->sd = (uint8_t)(d / 10u > 255u ? 255u : d / 10u); } }   /* duration of our STOP hook during REC */
        return;
    }
    if ((((uint32_t)b) & 0x0FFFFFFFu) == (0xFF95C360u & 0x0FFFFFFFu)) hd_tstop = (uint32_t)get_us_clock();
    if ((((uint32_t)b) & 0x0FFFFFFFu) != (0xFF95C360u & 0x0FFFFFFFu)) return;
    sw_n++;
    lvf1_upd();   /* prefilter decision for the window of this frame (RAM only) */
    og2pf_upd();   /* OG2PF: the same for the 2.46 preview from RAM (lever lvfix_og2pf) */
    if (&mlvl_ttl[0] && mlvl_ttl[0]) tm_run++;
    {   /* rows the develop (ch 0x0A, C0F04A08) produced in this frame - A 0x4C580000 / B 0x51680000, 3808 B/row (1 read) */
        uint32_t p = MEM(0xC0F04A08u) & 0x3FFFFFFFu, rows = 0xFFFFu;
        if (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) rows = (p - 0x0C580000u) / 3808u;
        else if (p >= 0x11680000u && p < 0x11680000u + 0x880000u) rows = (p - 0x11680000u) / 3808u;
        const uint32_t e2full = (p != dv_lastp && rows != 0xFFFFu && rows >= LM->rows_full) ? 1u : 0u;   /* same class as dv_full */
        if (p == dv_lastp) { dv_drop++; fx36_dvd++; } else if (rows == 0xFFFFu) dv_other++; else if (rows >= LM->rows_full) { dv_full++; ser_cf++; } else dv_part++;
        dv_lastp = p; dv_lastrows = rows; ser_cs++;   /* cumulative (full develop frames / STOPs) */
        e2f_frame(e2full);
    }
    {   static uint32_t l13 = 0, l14 = 0; uint32_t a = MEM(0xC0F26308u), c = MEM(0xC0F26408u);
        if (a == l13) fx37_s13++;
        if (c == l14) fx37_s14++;
        l13 = a; l14 = c; }
    {   static uint32_t c4run = 0;   /* K4 (a): run of x1 STOPs with ch4 still running outside FIRE (in FIRE ch4 running at STOP is normal, measured 98 %) */
        if (MEM(0xC0F04400u) & 1u) {
            if (lvfix_on || (RECORDING && e40_act) || og2_slw == 2u || a3_on) c4run = 0;   /* E40: during REC ch4 running at STOP = our arming of the next frame;
                                                                                 * 2.46 23.976 without the live 1x3 preview: 1x3 timing (HEAD3 = RAW end - 24) => running at STOP is normal, as in FIRE */
            else {
                if (++c4run == 40u) lvfix_k4[11]++;
                if (c4run >= K4_N && lv_dispsize == 1 && !ps.on && !RECORDING && !fx_pwr_ev) { k4_stop(0); if (!(MEM(0xC0F04400u) & 1u)) c4run = 0; }
            }
        } else { if (!lvfix_on && c4run && c4run < K4_N) lvfix_k4h[c4run < 4u ? 0 : c4run < 8u ? 1 : c4run < 12u ? 2 : 3]++; c4run = 0; }   /* K4: natural ends of the runs */
        {   static uint32_t w34 = 0;   /* K4 (b): stuck = shadow +0x34 != 0 with ch4 running in 3 consecutive STOPs (anywhere outside REC / player) */
            if ((MEM(0xC0F04400u) & 1u) && shamem_read(0xC0F04434u) && !RECORDING && !ps.on && !fx_pwr_ev) { if (++w34 >= 3u) { k4_stop(1); if (!(MEM(0xC0F04400u) & 1u)) w34 = 0; } } else w34 = 0;
        }
    }
    if (ser_on) { uint32_t c1 = (uint32_t)shamem_read(0xC0F05024u); if (c1 == 0x0Eu && !e3_route) ser_conn1_bad++; }   /* conn 1 outside the test */
    if (e2_state == 2u) e2_rollback();
    else if (e2_state == 3u && e2_rows_i < 4u) e2_rows_after[e2_rows_i++] = dv_lastrows;
    if (og2_on && !fx_pwr_ev) og2_nstop();
    const uint32_t a3r = (a3_on && !fx_pwr_ev) ? a3_stop() : 0u;   /* A3 timeline (recon); 1 = ES246 armed ch4 for the next mlv_lite slot during REC */   /* STOP period (also outside REC); during REC the RD reservation -> compression or next frame without a1 (lvfix_og.inc) */
    /* Wait for RAW + abort ONLY during REC. Running the wait/abort on every frame also outside REC caused preview lag after REC
     * and after reinit; the preview does not need RAW => outside REC the STOP list behaves as in FIRE. */
    if (!RECORDING) { rs_was = 0; return; }
    if (!rs_was) { rs_was = 1; rs_n = 0; rs_sk = 0; sk_prev = 0; pm_n = 0; sw_p4clip = sw_pitch4; hp_clip++; rq.hit = 0; eng_rwin = 0; rs_tear = 0; hp_log_on = 0; hp_log_n = 0; rq.on = 1u; }   /* new clip: reset the clip counters, pm, ch4 pitch of the clip */
    rs_n++;
    if (a3r) { DIAG_STOP(0, 0xFFDu, 0); sk_prev = 0; in_win = 1; DIAG_WIN(); return; }   /* ES246: ch4 = our arming (the fl logic below would abort it as "RAW too early") */
    if (e40_act && !fx_pwr_ev) {   /* E40: x1 STOP during REC - time + counter for the ISR phase; with our arming ch4 waits for the next frame's stream = OK (not fl 4) */
        const uint32_t armed = e40_tarm ? 1u : 0u, run = MEM(0xC0F04400u) & 1u;
        e40_tstop = (uint32_t)get_us_clock() | 1u; e40_sn++; e40_tarm = 0; lvfix_e40[8]++;
        e40_ok = (run && !armed) ? 0u : 1u;   /* E (our arming waits) / H (ch4 stopped) = aligned capture; fl 4/8 = skewed => the ISR does not arm in this interval */
        if (armed && run) { lvfix_e40[9]++; DIAG_STOP(0, 0xFFEu, 0); sk_prev = 0; in_win = 1; DIAG_WIN(); return; }   /* fl 0, r 0xFFE = armed by E40 */
        if (armed) lvfix_e40[10]++;   /* the arming was cancelled elsewhere => normal logic below */
        else if (run) lvfix_e40[15]++;   /* ch4 runs without our arming (late ML slurp) => normal logic (fl 4) */
        if (run && !armed && sw_rows() == 0u) {   /* K4R (i): ch4 armed by the ML slurp and 0 B over the whole interval = stuck (measured: 0 of 285000 clean STOPs) */
            lvfix_k4r[1]++; if (!k4r_clip) { k4r_clip = 1u; lvfix_k4r[14]++; }
            k4r_i = 1u;
            if (sk_fn && SK_MODE()) { sk_fn(1); sk_n++; lvfix_k4r[7]++; }   /* a 0 B frame is not a recording (old content = garbage) => drop it; WITHOUT abort (=> 0x34 := 3) */
            DIAG_STOP(4, 0, 0); sk_prev = 0; in_win = 1; DIAG_WIN(); return;
        }
    }
    /* A normal frame is ALWAYS fl=1 (ch4 still running, finishes within 400 us; measured over 5 runs); fl 4 (ch4 runs with ~30 rows)
     * and fl 0 (ch4 ended BEFORE STOP) appear only in failure sequences and do not finish clean => drop those too. */
    /* fl 0 = RAW already done before STOP: natively / at lower fps the NORMAL state => drop ONLY right after a bad frame */
    if (!(MEM(0xC0F04400u) & 1u)) { DIAG_STOP(0, 0xFFFu, 0); if (sk_prev) sk_bad(0); sk_prev = 0; in_win = 1; DIAG_WIN(); return; }   /* only 1 frame after a failure, do not chain */
    sk_prev = 0;
    uint32_t r = sw_rows();
    if (r == 0xFFFFu || r >= LM->ch4_max) { DIAG_STOP(8, 0xFFFu, 0); sk_bad(1); in_win = 1; DIAG_WIN(); return; }
    if (r < LM->ch4_low) { sw_low++; DIAG_STOP(4, r, 0); sk_bad(1); in_win = 1; DIAG_WIN(); return; }   /* RAW too early: abort + drop */
    /* r < 2375 at STOP => the frame NEVER completes (measured 290/290 fl3, waits 470-640 us) because its beginning is missing
     * (late START of the previous frame). Waiting for the pointer to stop delays START => the next frame loses its beginning too =>
     * a CHAIN of timeouts (series of 8-26 frames, CE -3). => no wait, abort at once (like a timeout) => START on time => next frame whole. */
    if (r < LM->ch4_early) {
        uint32_t fl = 3u;
        sw_to++; sw_early++; rs_tear++;
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++;
        if (MEM(0xC0F04400u) & 1u) { sw_abf++; fl |= 16u; }
        if (sk_fn && RECORDING && SK_MODE() && SK_OK()) { sk_fn(1); sk_n++; sk_prev = 1; rs_sk++; }   /* like a timeout: drop only at the start of the clip */
        DIAG_STOP(fl, r, 0);
        in_win = 1; DIAG_WIN();
        return;
    }
    uint32_t t0 = (uint32_t)get_us_clock(), w = 0, lp = MEM(0xC0F04408u), tl = t0;
    /* Wait only while RAW is FLOWING: if the pointer stands still for 300 us the data are lost (measured: it does not move within 3 ms);
     * waiting longer only pushes the Canon Start past the DeadLine => Canon misses the next frame as well. Cap 1.5 ms. */
    while (MEM(0xC0F04400u) & 1u) {
        uint32_t now = (uint32_t)get_us_clock(), p = MEM(0xC0F04408u);
        w = now - t0;
        if (w >= 1500u) break;
        if (p != lp) { lp = p; tl = now; } else if (now - tl >= 300u) break;
    }
    sw_w++; if (w > sw_max) sw_max = w;
    int to = (MEM(0xC0F04400u) & 1u) ? 1 : 0;
    uint32_t fl = 1u;
    rg_trigger(to ? 1u : 0u);
    if (to) {
        sw_to++; fl |= 2u; rs_tear++;
        /* Measured: after a timeout at ~45 rows RAW no longer flows but ch4 would stay running => mlv_lite re-arms it live =>
         * a torn 11-13 MB buffer overflows the slot => -3 in pairs. Abort => clean re-arm; cost = bottom of this frame is stale. */
        AbortEDmac(4);
        uint32_t ta = (uint32_t)get_us_clock();
        while ((MEM(0xC0F04400u) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
        sw_ab++;
        if (MEM(0xC0F04400u) & 1u) { sw_abf++; fl |= 16u; }
        if (sk_fn && RECORDING && SK_MODE() && SK_OK()) { sk_fn(1); sk_n++; sk_prev = 1; rs_sk++; }   /* only at the start of the clip */   /* keep a torn frame out of compression (whole REC, not only the 15 s log window) */
    }
    DIAG_STOP(fl, r, w);
    in_win = 1; DIAG_WIN();   /* window; measurement = debug kit */
}
/* The shadow showed that during the test Canon writes the IN-B enable (38804/08/60=1) while the routing in the shadow stays LV
 * (3801C=0x21, 3881C=0, 38120=0, 38018=0) => presumably Canon rewrites the routing back after our W(). Hence SYNCHRONOUS
 * substitution in all write paths (engio _EngDrvOut and pair-list engio_write) + a record of every Canon C0F38xxx write during
 * the test (address, old, new, path). */
static volatile uint32_t e3_route;   /* defined below */
static volatile uint32_t e2_arm, e3_left, d4_n;
#define E12_N 1200
static uint32_t *e12_a, *e12_v, *e12_nv; static uint8_t *e12_src, *e12_fr;   /* pool (instead of 16.8 kB of .bss) */ static volatile uint32_t e12_n = 0, e12_sub = 0;
#define E14_REG(r) ((r) == 0xC0F37000u || (r) == 0xC0F37004u || (r) == 0xC0F37008u || (r) == 0xC0F37010u || (r) == 0xC0F3702Cu || (r) == 0xC0F37074u)
static uint32_t e12_map(uint32_t r, uint32_t v)
{
    if (!e3_route) return v;
    if (TB_ON()) {   /* input A from port 2 + pad A; no IN-B routing; 37xxx port-2 selector as S0 */
        switch (r) {
            case 0xC0F3801Cu: return 0x22u;
            case 0xC0F38088u: return tb_88();
            case 0xC0F38080u: return tb_80();
            case 0xC0F38090u: return 0x00030000u;
            case 0xC0F38094u: return tb_94hi() | (v & 0xFFFFu);
            case 0xC0F37010u: return (v & ~0x1C0u) | 0x81u;
            case 0xC0F37000u: case 0xC0F37004u: case 0xC0F37008u: return 0u;
            case 0xC0F3702Cu: return (v & ~0x3Fu) | 1u;
            case 0xC0F37074u: return (v & ~0x3F00u) | 0xE00u;
        }
        return v;
    }
    switch (r) {
        case 0xC0F3881Cu: return 0x22u;
        case 0xC0F38120u: return 2u;
        case 0xC0F38018u: return 1u;
        case 0xC0F38124u: return 0u;
        case 0xC0F37010u: return (v & ~0x1C0u) | 0x81u;   /* as Canon RAW processing (0x5040081), incl. bit 0 */
        case 0xC0F37000u: case 0xC0F37004u: case 0xC0F37008u: return 0u;   /* whole set ff512f78 */
        case 0xC0F3702Cu: return (v & ~0x3Fu) | 1u;
        case 0xC0F37074u: return (v & ~0x3F00u) | 0xE00u;
    }
    return v;
}
static void e12_note(uint32_t r, uint32_t v, uint32_t nv, uint8_t src)
{
    if (nv != v) e12_sub++;
    uint32_t i = e12_n; if (i >= E12_N || !e12_a) return; e12_n = i + 1;   /* record only with the debug kit pool */
    e12_a[i] = r; e12_v[i] = v; e12_nv[i] = nv; e12_src[i] = src; e12_fr[i] = (uint8_t)d4_n;
}
static void e12_list(uint32_t *b)   /* pair-list: {reg,val}..., 0xFFFFFFFF */
{
    if (!b || ((uint32_t)b & 3)) return;
    for (uint32_t q = 0; q < 512u && b[2*q] != 0xFFFFFFFFu; q++) {
        uint32_t r = b[2*q];
        if ((r & 0xFFFFF000u) != 0xC0F38000u && (r & 0xFFFFF000u) != 0xC0F08000u && (r & 0xFFFFF000u) != 0xC0F05000u && !E14_REG(r)) continue;
        uint32_t v = b[2*q+1], nv = e12_map(r, v);
        if (nv != v) b[2*q+1] = nv;
        e12_note(r, v, nv, 2);
    }
}
static volatile uint32_t dec_sup = 0;
static uint32_t dec_sup_stop[64], dec_sup_start[64];
/* === HP1 (28.11.2026): preview of the 3x3 50 fps preset (original crop_rec 720p preset, Canon 1280x720) in the right aspect ratio ===
 * Canon 720p develops only 642 rows (slot 2 +0x164 720 x 107/120) and the LCD
 * shows them stretched x5/3 (top 67 % of the 960 recorded rows). L2 = higher canvas 1280 x C with a coherent INPUT set (emulated, 0 asserts):
 *   S (SSLT) 928, P84 (prepro rows - 1) 966; canvas C 960 => develop 856 rows (89 % of the recording), LCD 720x324.
 *   FX815 (30.11.): the canvas MUST be a multiple of 120 in Canon 720p: develop DEV = floor(C * 107/120) and i1 writes floor(DEV * 120/107) rows into the
 *   canvas, the canvas write channel (EDMAC C0F26500, size from V144) waits for C rows. C 1025 => i1 1023 rows => the develop path never completes
 *   [M FX813/FX814: SsDevelop state 3 100 %, C0F26500 size 0x04000A00 stuck at 1022 written rows] [E cmd2 emulation calibrated on native 720 (C0F26510
 *   0x02CF0A00 = camera) and on FX814 B (0x04000A00 = camera): only C 960 in 900..1030 gives i1 == C at S 928; analysis_hp1_platno/emu_platno_sweep.py].
 * Where Canon writes the inputs in 720p [M FX795 Canon path log]: every frame pair list 37A70 / 37B8C; at every x1 entry pair list 08184 / 37AD0 and
 * _EngDrvOut 2E02C / 2E03C / 38024 / 38070 / 38080 / 38094 / 383DC / 42014 / 4204C (each re-init rewrites them => no forced write needed); init hooks:
 * SSLT descriptor (+0x1C 656 => S) and SSDEV slot 2 (V144 = V164 = C, V188 = S - 6, pyramid S >> i, +0x178 hi S / 2 = ROM k2 0xFF93FC90 rules);
 * te2 (2,4) +0x08 = C, +0x40 / +0x44 = 27/80 (read by EEKO only in cmd2 at init => ctl_task before the bounce, crop_rec waits). Keys = native 720p x1
 * values (x5 / x10 values differ => untouched). Not changed: 6804, timers, HEAD3 / HEAD4 (DEAD END #24), EEKO outputs (rule 8; 11590 only read back).
 * Lever lvfix_hp1_on (.data, default 1 = product since FX850 (01.12. decision 2d: HP1 without a menu switch, the 3x3 HFR preview);
 * 0 = arm A (Canon preview) only for lvtest; outside Canon 720p 3x3 HFR nothing changes (hp1_tset 0, the hooks only count keys); LCD only, LV fix ON.
 * Substitution only while armed (lever, te2 (2,4) + histogram window ready for C, SSLT and slot keys seen at an earlier init) and live 6804 = 50 fps. */
/* HP1 sets per Canon 720p 3x3 HFR preset (HP4, FX830): emulated 0 asserts in Canon SSLT FF344BD0,
 * EEKO cmd2 slot 2, te2 FUN_01e17834 and SetEDmac ch 0x18; the emulation reproduces the 50 fps set measured on the camera (11/11 FX826/FX827 B2, 7/7 FX828).
 * Rules (all sets): S = 32·k, 08184 = S + 35 (Canon SSLT derives 38024 / 383DC / DSET itself) <= 6804 readout − 3; the HEAD3 − 08184 >= 59 margin is NOT a rule
 * (FX830 [M]: 48 fps with margin 126 had −3 in 5/5 clips, 45 fps with 61 none); the window (B − 08184)·A / 24 MHz is: OK 4.48 / 5.06 / 5.32 ms [M FX825-FX830],
 * develop / LCD stall 3.72 (48 QW) / 3.30 (59.94 QW) ms [M FX831], 2-cycle 3.95 ms (B1, FX822) => keep >= 4.48 ms,
 * canvas C = 120·k (FX815), DEV = ⌊C·107/120⌋ <= S − 14, LCD = ⌊C·27/80⌋ = 720·DEV/1904 (square pixels; the LCD shows the develop = top 80–89 % of the record),
 * te2 (2,4) VIN = C without the /2 decimation (R-B, FX820/FX826), FACE2 num/den for FaceYuv 286 rows from DEV [R FUN_01e04b94 + M 4 points].
 * All four sets verified on the camera for the LCD side in FX830 (INIT MMIO = emulation, F-H 100 % of the STOPs). */
typedef struct { uint8_t idx; uint32_t r6804; uint16_t s, c, lcd, f2d, f2n; } hp1_set_t;
static const hp1_set_t hp1_sets[4] = {
    { 6, 0x0456011Bu, 992, 1080, 364, 240, 143 },   /* 45 fps: 08184 1027 = HEAD3 1088 − 61, DEV 963, F-H 1028 rows [E] */
    { 7, 0x0438011Bu, 896,  960, 324, 212, 142 },   /* 48 fps: = the 50 fps set (82 %); QW S 992 / C 1080 ❌ FX831 [M]: init OK but develop / LCD stalled 4.6-5 s (window B − 08184 3.72 ms) */
    { 8, 0x03DE011Bu, 896,  960, 324, 212, 142 },   /* 50 fps: F2 + R-B [M FX825–FX828: 11590 03BF04FF, 118B0 014302CF, 1A00C 0357076F, 26810 03A30010] */
    { 9, 0x0343011Bu, 656,  720, 243, 160, 143 },   /* 59.94: te2 only (80 %); QW S 768 / C 840 ❌ FX831 [M]: init OK but LCD stalled 5 s (window B − 08184 3.30 ms) */
};
#define HP1_S_NAT  656u            /* native 720p SSLT (+0x1C of ROM 0xFF967D5C) */
#define HP1_VN     27u             /* te2 (2,4) V fraction without the decimation (R-B): C x 27/80 LCD rows */
#define HP1_VD     80u
#define HP1_F2     (0x41E4C284u + 2u * 0x38u + 0x28u)   /* FACE2: EEKO FACE row 2 (slot 2 = 720p x1) +0x28 V large, uncached alias (like FACE1 row 5) */
#define NAT_HP1    3u              /* nat_own: te2 (2,4) owner */
volatile int __attribute__((used, section(".data"))) lvfix_hp1_on = 1;   /* default 1 = product; lvtest part 24 sets 0 for arm A and restores it, not saved */
static const hp1_set_t *hp1_cur = 0;   /* set latched at hp1_on: every hook of one te2 ownership reads only this one */
static inline const hp1_set_t *hp1_tset(void)   /* set of the current preset (Canon 720p 3x3 HFR), 0 = none */
{
    if (!hfr720()) return 0;
    for (uint32_t k = 0; k < 4u; k++) if (hp1_sets[k].idx == (uint32_t)crop_preset_index) return &hp1_sets[k];
    return 0;
}
static inline uint32_t hp1_s(void) { return hp1_cur ? hp1_cur->s : HP1_S_NAT; }
static inline uint32_t hp1_p84(void) { return hp1_s() + 35u; }   /* 08184 / PSET hi = S + 35 (Canon SSLT rule, [E] 11 sets) */
static inline uint32_t hp1_c(void) { return hp1_cur ? hp1_cur->c : 720u; }
static inline uint32_t hp1_lcd(void) { return hp1_cur ? hp1_cur->lcd : 404u; }
static inline int hp1_pre(void) { return hp1_s() != HP1_S_NAT; }   /* the set changes the prepro input (SSLT shadow, slot 2, FACE2, pair lists, EngDrvOut) */
static inline uint32_t hp1_tok(const hp1_set_t *t) { return t ? ((uint32_t)t->idx << 16) | t->c : 0u; }   /* crop_rec handshake (48 / 50 fps share C 960) */
static inline uint32_t hp1_sig(void) { return ((hp1_c() - 1u) << 16) | 0x4FFu; }    /* C0F11590 after an init with the set: LCD input 1280 x C */
static inline uint32_t hp1_sig8(void) { return ((hp1_lcd() - 1u) << 16) | 0x2CFu; }  /* C0F118B0: LCD output 720 x LCD rows (59.94: the only member that differs) */
volatile uint32_t lvfix_hp1_need = 0;   /* HB1 export (crop_rec cm_hb_tick): the HP1 preview needs an LV init: 1 = native keys not seen yet (LV started before lvfix), 2 = set prepared, no slot 2 init since arming; 0 = nothing */
volatile uint32_t lvfix_hp1_want = 0, lvfix_hp1_te2 = 0;   /* export (crop_rec cm_hp1_wait): token idx << 16 | C wanted / prepared (te2 + histogram window), 0 = native */
/* export (lvtest log): [0] SSLT key seen [1] SSLT shadow [2] slot key seen [3] slot written [4] slot read-back OK [5] lists with a key [6] list values
 * written in place [7] ROM list too long [8] ROM lists copied [9] EngDrvOut written [10] te2 on [11] te2 back [12] te2 key miss / foreign write
 * [13] init OK [14] init lost / no init (=> OFF until a mode change) [15] last 11590 | at INIT OK: [16] 1A00C [17] 04A10 [18] 11590 [19] 118B0 [20] 04010
 * [21] 08184 [22] 37A70 [23] 2E03C | [24] list values restored to native by hp1_off [25] in-place list table full
 * [26] FACE2 row 2 set [27] FACE2 restored to ROM [28] FACE2 refused (row 2 not ROM / ours => slot left native) [29] C0F11410 (FACE size) at INIT OK */
volatile uint32_t lvfix_hp1[48];   /* FX812: [30..36] why the init check waits (per tick), [37] last 6804, [38] no slot init, [39] set/signature mismatch, [40]/[41] last 11590/08184 there
                                    * [42] token of the latched set; [43] 08184 of the latched set << 16 | 0x100 (latched at least once) | preset index, at INIT OK: [44] 38024
                                    * [45] 383DC [46] 38070 (Canon derives them from the SSLT shadow), [47] SSLT shadow +0x1C written at the last substitution */
static volatile uint32_t hp1_kseen = 0, hp1_dis = 0, hp1_own = 0, hp1_app = 0, hp1_wt = 0, hp1_t_on = 0, hp1_sub0 = 0;
static uint32_t hp1_sh[0x11Cu / 4u];      /* SSLT descriptor shadow */
static uint32_t hp1_cp[2u * 256u + 2u];
static uint32_t hp1_sv[5];                /* native te2 (2,4) +0x08 / +0x40 / +0x44 / +0x0C / +0x34 */
static uint32_t *hp1_ipl[4]; static uint32_t hp1_ipn = 0;   /* RAM lists rewritten in place (the per-frame list must keep the value also during REC,
                                                              * where rq may skip rov_hook_b) => hp1_off restores them [M FX799: 0x03C60207 stayed in 48 fps] */
static uint32_t hp1_rov(uint32_t *regs);
/* HP1F (constant since FX848): a full hp1_rov
 * scan of EVERY list Canon writes (12 / frame in 720p, <= 256 pairs each) although the keys come only at init (FX839 [M]: lists with a key 10 per session,
 * in place 4, ROM copies 6) - 51 us per frame inside the Canon ReadOutDone handler (STOP -> START) in HP1 B [M FX840 R59B], where the slurp phase vs
 * T_d decides the LCD develop. The full scan (hp1_rov) runs only during a window of HP1F_WIN calls after every init event (SSLT / slot key;
 * HP1F_WIN0 when HP1 is armed again) and for every list address not seen yet; a list seen without a key returns at once; an
 * in-place list checks only its learned pair indices (same rewrite rule, same counters); ROM lists with a key are copied as before (never "known").
 * Canary: 12 calls in every 1024 take the full path; a key found in a list the fast path would skip is counted (miss, prediction 0) and handled as
 * before. WHAT is written is the same as the full scan - only when a list is tested. With HP1 arm B also the engio prefilter in Canon 720p HFR LV (h7f_filt:
 * Canon's EngDrvOut outside the LVF1 set and the HP1 keys return before hp1_eng / engio_hook_b, which in 720p LV without the player only sync the mode).
 * FX847 [M] ABAB lever 0 / 1 in the same boot (2 live switches + restart): 59.94 B develop 59-60 -> 208-239 /s (START list 2741 -> 2662-2696 us), 48 47-48 ->
 * 140-192, 50 178-190 -> 228-255, 45 unchanged; REC and init after a restart OK, canary misses 0 => the lever (lvfix_hp1fast) became this constant.
 * lvfix_hp1f[16] (lvtest declares the same size): [0] window calls left at the last armed call [1] armed rov calls [2] fast returns
 * (known list, no key) [3] in-place index checks [4] full scans (window / unknown / not learned / canary) [5] windows opened [6] canary scans
 * [7] canary misses [8] values rewritten by the index check [9] known lists now [10] known table full [11] 720p frames with the engio prefilter
 * [12] engio calls filtered [13] passed: LVF1 registers [14] prefilter off by state (REC / player / e2 / x5 tracking / kit tap) [15] passed: HP1 keys */
#define HP1F_WIN 2048u   /* full-scan calls after an init event (~170 frames at 12 lists / frame) */
#define HP1F_WIN0 24u    /* full-scan calls when HP1 is armed again (2 frames; the known lists are forgotten) */
#define HP1F_KN  32u     /* list addresses seen without a key (12 lists / frame; room for double-buffered RAM lists) */
volatile uint32_t lvfix_hp1f[16];
static uint32_t hp1f_kl[HP1F_KN], hp1f_kn = 0, hp1f_win = 0, hp1f_cn = 0, hp1f_a0 = 0;
static uint16_t hp1f_ik[4][4]; static uint8_t hp1f_in[4];   /* learned pair indices per hp1_ipl slot: count 1..4, 0 = not learned, 5 = scan fully */
static volatile uint32_t h7f_act = 0;   /* engio prefilter in this 720p frame (decided at the 720p STOP) */
static void hp1f_rov(uint32_t *regs);
static void h7f_upd(void);
static inline int hp1_arm(void) { return lvfix_hp1_on && hp1_cur && lvfix_hp1_te2 == hp1_tok(hp1_cur) && hp1_kseen == 3u && !hp1_dis; }
static inline int hp1_live(void) { return hp1_cur && (uint32_t)shamem_read(0xC0F06804u) == hp1_cur->r6804; }   /* 6804 (not lv_dispsize: the pair list commits 6804 before 08184 / 37AD0 / EngDrvOut [M FX795]) */
static inline int hp1_mode(void) { return hp1_tset() != 0; }   /* init hooks: any 720p HFR preset with a set (order vs the 6804 commit not measured) */
/* === FH1 (01.12.2026): own HIV V-table for HP1 arm B ===
 * Canon 720p (PathDrive LVx1_60fps, Start FF49A678) uploads the HIV V-table EVERY frame after the START list: FF49AD1C
 * SetEDmac(0x18, r4[0x34], desc 0x32F5C, 0x40000000), then StartEDmac(0x18, 2) [R]. r4[0x34] = factory table chosen by ISO / aperture
 * (GetVShadingData FF337C38, 8 property slots; measured 0x01BF75A0) => the address is latched live, never hard-coded.
 * Descriptor 0x32F5C (data image, ROM literal FF49AE08 = its only user) = 0 0 0 0 0 0 0x10 0 0x2B3 0 0 = 692 rows x 16 B, a constant [R].
 * HP1 B raises 08184 to 0x3C3 (HIV wants 964 rows) but ch 0x18 delivers 692 => HIV starves: LCD bottom frozen from row ~314, RAW ch 4
 * never past ~688, raw detect black check fails in 10/10 B starts [M FX814-FX818]. Same class as FX165 "P without H" (x5, fixed by a1h_sed).
 * Fix = the missing member of the coherent input set: own table 964 x 16 B (rows 0..691 = Canon's current table, rows 692..963 mirrored
 * with parity r <- 1382 - r; never a repetition of the edge pair = B1511 pink) + own descriptor copy with yb 0x3C3, swapped in the SetEDmac
 * hook only for the 720p V key (ch 0x18, desc 0x32F5C, flag 0x40000000) while the HP1 lever is on and the 08184 shadow is 0x3C3
 * (coherence 08184 == yb, like a1h_sed), also during REC. A row is 4 x u32 gain (bits 16..23, 205 = neutral), no index => any content
 * is timing-valid; the content only shades rows 692..963. Canon RAM untouched (copies only); return = the next init without HP1 writes
 * 08184 0x2B3 => the hook passes Canon's call. The table is built by ctl_task (the hook runs right before StartEDmac(0x18)), rebuilt when
 * Canon's source address changes (ISO / aperture); meanwhile the hook keeps the previous table (counted as stale). Two buffers: ctl_task builds
 * only into a buffer the EDMAC cannot be reading (neither published nor used by the last substitution) and publishes it; the hook switches
 * to it synchronously at the next SetEDmac (rule 7: nothing HW reads live is rewritten from a tick).
 * Always on (former lever lvfix_fh_on, constant since FX884); effective only with lvfix_hp1_on (HP1 arm B, default 1) and 08184 0x3C3 (HP1 sets only).
 * Export lvfix_fh[] for lvtest (indices FH_*). The passive recon (descriptor / header / gain profile R1 R3, H / Mem1 keys R2 R6, end of ch 0x18 / ch 4
 * at the 720p STOP R5) answered FX819-FX824 and was removed 02.12. (code under tag fx840). */
#define FH_N0    692u                 /* rows of Canon's 720p V-table (desc yb 0x2B3 + 1) */
#define FH_NMAX  1028u                /* buffer rows = max 08184 + 1 of hp1_sets (45 fps 1027); fh_build refuses a larger set */
static inline uint32_t fh_n(void) { return hp1_p84() + 1u; }   /* rows of the table for the latched set (yb = 08184) */
static inline int hp1_fhn(void) { return fh_n() > FH_N0; }   /* F-H needed: prepro taller than Canon's 692-row V-table (59.94: no) */
#define FH_DESC  0x00032F5Cu          /* V descriptor (RAM, data image ROM 0xFFA2371C) */
#define FH_STOP  0xFF966940u          /* 720p STOP list (pointer in RAM 0x33058); Canon aborts ch 0x18 only after it (FF49AE9C) */
enum { FH_SEEN = 0, FH_SUB, FH_LSRC, FH_NOTAB, FH_M84, FH_STALE, FH_BUILD, FH_RES, FH_TAB, FH_CSRC,   /* 0..9 */
       FH_RBBAD, FH_VBAD, FH_PASS, FH_PASSYB, FH_STOPC, FH_DEFER, FH_NIDX };                             /* 10..15 */
/* export (lvtest): [0] V key calls [1] substituted [2] last Canon regs[1] [3] lever on, no table (F2: or a table of the other set) [4] lever on, 08184 not the set's
 * (0x3C3 / F2 0x3A3) [5] substituted while Canon's source differs from the table source [6] build attempts [7] last build result (0 OK, -1 address,
 * -2 descriptor not native, -4 read-back) [8] own table (physical) [9] its source [10] read-back bad words [11] sample check mismatches (1x/s)
 * [12] last passed regs[1] [13] last passed descriptor yb [14] STOP lists matched by content at another address [15] builds deferred (both buffers
 * busy: the published one not yet taken by the hook) */
volatile uint32_t lvfix_fh[FH_NIDX];   /* 16 words (lvtest declares the same size) */
#define FH_WORDS (4u * FH_NMAX + 8u)
static uint32_t *fh_buf[2];   /* 2 x own V-table <= FH_NMAX x 16 B + canary, 64-B aligned; EDMAC reads them => written only through the uncached alias.
                               * v1.0: allocated at init from the heap below MEM1_LOW (fh_alloc, cam_dump_init) instead of 33 kB .bss in the module blob; 0 = none (Canon's table) */
static void *fh_mem[2];
static uint32_t fh_desc[2][11];   /* per buffer: copy of Canon's descriptor with yb = rows - 1 (read by SetEDmac on the CPU) */
static volatile uint32_t fh_tn[2];   /* rows built into each buffer (0 = being built / none); the hook substitutes only a table with rows == 08184 + 1 */
static inline uint32_t fh_phys(uint32_t k) { return (uint32_t)fh_buf[k] & 0x1FFFFFFFu; }
static inline uint32_t fh_bi(uint32_t t) { return t == fh_phys(1u) ? 1u : 0u; }
static volatile uint32_t fh_curn = 0;   /* rows of our table at fh_curad (0 = Canon's table) */
static volatile uint32_t fh_src = 0, fh_curad = 0, fh_tab = 0, fh_utab = 0, fh_csrc = 0, fh_asrc = 0, fh_ta = 0, fh_tv = 0;   /* fh_tab published, fh_utab used by the last substitution */
static void __attribute__((noinline)) fh_sed(uint32_t *regs)   /* sed_hook: 720p V-table ch 0x18 */
{
    const uint32_t ch = regs[0], d = regs[2];
    if (ch != 0x18u || regs[3] != 0x40000000u || d != FH_DESC) return;
    const uint32_t sa = regs[1] & 0x1FFFFFFFu;
    lvfix_fh[FH_SEEN]++; lvfix_fh[FH_LSRC] = regs[1]; fh_src = sa; fh_curad = sa; fh_curn = 0;   /* passive: last Canon V-table */
    if (!lvfix_hp1_on || !hp1_fhn()) return;
    if (!fh_tab) { lvfix_fh[FH_NOTAB]++; return; }
    const uint32_t p84 = hp1_p84();
    if ((uint32_t)shamem_read(0xC0F08184u) != p84) { lvfix_fh[FH_M84]++; return; }   /* coherence 08184 == yb, otherwise Canon */
    const uint32_t t = fh_tab, k = fh_bi(t);
    if (fh_tn[k] != p84 + 1u) { lvfix_fh[FH_NOTAB]++; return; }   /* F2: published table built for the other set (fh_tick rebuilds it) */
    if (sa != fh_csrc) lvfix_fh[FH_STALE]++;
    regs[1] = t | (regs[1] & 0x40000000u); regs[2] = (uint32_t)&fh_desc[k][0];
    fh_curad = t; fh_curn = p84 + 1u; fh_utab = t; lvfix_fh[FH_SUB]++; lvfix_fh[FH_PASS] = regs[1]; lvfix_fh[FH_PASSYB] = ((const uint32_t *)regs[2])[8];
}
static int __attribute__((noinline)) fh_isstop(uint32_t a)   /* rov_hook_b: 720p STOP list (exact address, or the same content elsewhere while a 720p V-table is pending);
                                                                  * noinline: rov_hook keeps its layout (REC timing depends on it) */
{
    if (a == FH_STOP) return 1;
    if (!fh_curad || a < 0x1000u || (a & 3u) || a == 0xFF95C360u || a == 0xFF95FD6Cu) return 0;   /* x1 / x5 STOP lists have the same content */
    const volatile uint32_t *b = (const volatile uint32_t *)a;
    if (b[0] != 0xC0F37450u || b[1] != 0x80000000u || b[14] != 0xC0F08180u || b[15] != 0x80000000u) return 0;
    lvfix_fh[FH_STOPC]++; return 1;
}
static inline int fh_okad(uint32_t sa) { return sa >= 0x00100000u && !(sa & 3u) && sa + FH_N0 * 16u + 8u < 0x1F000000u; }
static inline uint32_t fh_srow(uint32_t r) { return r < FH_N0 ? r : 2u * (FH_N0 - 1u) - r; }   /* mirror with parity: 692 -> 690, 693 -> 689, 963 -> 419 */
static int fh_build(uint32_t sa)   /* ctl_task: own table from Canon's current one; 0 OK, 1 deferred (both buffers busy), -1 address, -2 descriptor not native, -4 read-back, -5 no buffers */
{
    if (!fh_buf[0] || !fh_buf[1]) { fh_tab = 0; return -5; }   /* allocation at init failed => Canon's table */
    const uint32_t n = fh_n(), pt = fh_tab, ut = fh_utab;   /* busy = used by the last substitution (the EDMAC may read it until the next SetEDmac)
                                                              * + published for THIS set (a table of the other set is never taken by fh_sed, F2) */
    const int pb = pt && fh_tn[fh_bi(pt)] == n;
    const int b0 = ut == fh_phys(0u) || (pb && pt == fh_phys(0u)), b1 = ut == fh_phys(1u) || (pb && pt == fh_phys(1u));
    if (b0 && b1) return 1;
    const uint32_t bi = b0 ? 1u : 0u;   /* the free buffer */
    if (pt == fh_phys(bi)) fh_tab = 0;   /* rebuilding the published table of the other set: unpublish first */
    fh_tn[bi] = 0;
    lvfix_fh[FH_BUILD]++;
    if (!fh_okad(sa) || n > FH_NMAX) { fh_tab = 0; return -1; }   /* HP4: set larger than the buffers => no table (Canon) */
    uint32_t dsc[11];
    for (uint32_t k = 0; k < 11u; k++) dsc[k] = MEM(FH_DESC + 4u * k);
    if (dsc[6] != 0x10u || dsc[8] != FH_N0 - 1u) { fh_tab = 0; return -2; }   /* native xb 0x10 / yb 0x2B3 */
    dsc[8] = n - 1u;
    const volatile uint32_t *q = (const volatile uint32_t *)(sa | 0x40000000u);
    volatile uint32_t *d = (volatile uint32_t *)(fh_phys(bi) | 0x40000000u);
    for (uint32_t r = 0; r < n; r++) { const uint32_t s = fh_srow(r); for (uint32_t k = 0; k < 4u; k++) d[4u * r + k] = q[4u * s + k]; }
    for (uint32_t k = 0; k < 8u; k++) d[4u * n + k] = 0xF1F1CAFEu;   /* canary */
    uint32_t bad = 0;
    for (uint32_t r = 0; r < n; r++) { const uint32_t s = fh_srow(r); for (uint32_t k = 0; k < 4u; k++) if (d[4u * r + k] != q[4u * s + k]) bad++; }
    lvfix_fh[FH_RBBAD] = bad;
    if (bad) { fh_tab = 0; return -4; }
    for (uint32_t i = 0; i < 11u; i++) fh_desc[bi][i] = dsc[i];   /* the buffer's own descriptor (the hook reads only the published buffer's copy) */
    __asm__ __volatile__("" ::: "memory");   /* table + descriptor complete before the row count and publishing */
    fh_tn[bi] = n;
    fh_csrc = sa; fh_tab = fh_phys(bi); lvfix_fh[FH_TAB] = fh_tab; lvfix_fh[FH_CSRC] = sa;
    return 0;
}
static void fh_verify(uint32_t sa)   /* ctl_task 1x/s: sample rows + canary against the source (content change / foreign write => rebuild) */
{
    static const uint16_t rr[7] = { 0, 345, 690, 691, 692, 693, 900 };   /* + the last row (963, F2 931) */
    const uint32_t t = fh_tab, n = fh_tn[fh_bi(t)];
    if (!t || n <= 900u) return;
    const volatile uint32_t *q = (const volatile uint32_t *)(sa | 0x40000000u), *d = (const volatile uint32_t *)(t | 0x40000000u);
    uint32_t bad = d[4u * n] != 0xF1F1CAFEu || d[4u * n + 7u] != 0xF1F1CAFEu;
    for (uint32_t i = 0; i < 8u; i++) { const uint32_t r = i < 7u ? rr[i] : n - 1u, s = fh_srow(r); for (uint32_t k = 0; k < 4u; k++) if (d[4u * r + k] != q[4u * s + k]) bad++; }
    if (bad) { lvfix_fh[FH_VBAD]++; fh_csrc = 0; }   /* the table stays in use until the rebuild (next tick) */
}
static void __attribute__((noinline)) fh_tick(uint32_t now)   /* ctl_task 20x/s (after hp1_tick), also during REC; ctl_task only sleeps after the power switch */
{
    const uint32_t sa = fh_src;
    if (!fh_okad(sa)) return;
    if (!lvfix_hp1_on || !hp1_fhn()) return;   /* the table is needed only in HP1 arm B with a prepro taller than 692 rows */
    if (sa != fh_csrc || !fh_tab || fh_tn[fh_bi(fh_tab)] != fh_n()) {   /* F2: rows follow the latched set */
        if (sa == fh_asrc && (int32_t)(now - fh_ta) < 1000) return;   /* failed build of the same source: retry 1x/s */
        const int r = fh_build(sa);
        if (r == 1) { lvfix_fh[FH_DEFER]++; return; }   /* next tick (after the hook took the published table) */
        fh_asrc = sa; fh_ta = now | 1u; lvfix_fh[FH_RES] = (uint32_t)r;
        return;
    }
    if ((int32_t)(now - fh_tv) >= 1000) { fh_tv = now | 1u; fh_verify(sa); }
}
static void __attribute__((noinline)) es720_stop(void)   /* rov_hook_b: 720p STOP list during REC in an ES720 clip (before the list is written); nothing after the power switch */
{
    volatile uint32_t *const c = lvfix_es720;
    const uint32_t t0 = (uint32_t)get_us_clock(), armed = es720_armed;
    es720_armed = 0; c[2]++;
    const uint32_t vs = es720_vsn == es720_sn; es720_sn++;
    if (!vs) { c[3]++; return; }   /* the previous frame's vsync did not run => mlv_lite target unknown => ML slurp path */
    if (MEM(0xC0F04400u) & 1u) {   /* still running at STOP */
        c[armed ? 4u : 5u]++;
        if (MEM(0xC0F04408u) == (uint32_t)shamem_read(0xC0F04408u)) { c[15]++; return; }   /* 0 B = dead ch4: K4 in the ML slurp (slr_hook) */
        uint32_t mv = 0; const uint32_t ab = c4_stop_abort(t0, &mv);   /* writing the tail => wait <= 300 us; stands still => the stream ended => abort (ES2b) */
        c[ab == 0u ? 12u : ab == 1u ? 13u : 14u]++;
        { const uint32_t d = (uint32_t)get_us_clock() - t0; if (d > c[19]) c[19] = d; }
        if (ab == 2u) return;
    }
    const uint32_t nd = mlvl_next_raw();
    if (!nd || !es_w || !es_h) { c[6]++; return; }   /* buffer_full / end of REC / no ML slurp yet */
    struct edmac_info in; memset(&in, 0, sizeof(in)); in.xb = es_w; in.yb = es_h - 1u;   /* same as ML edmac_raw_slurp and E40 */
    ConnectWriteEDmac(4u, 0u); SetEDmac(4u, (void *)nd, &in, EDMAC_8_BYTES_PER_TRANSFER); StartEDmac(4u, 0);
    es_dst = nd & 0x1FFFFFFFu; es720_armed = 1u; c[7]++;   /* es_gate: ch4 = our target => the ML slurp skips */
    if (((uint32_t)shamem_read(0xC0F04408u) & 0x1FFFFFFFu) != (nd & 0x1FFFFFFFu)) c[10]++;
    const uint32_t d = (uint32_t)get_us_clock() - t0; c[9] += d; if (d > c[8]) c[8] = d;
}
static void es720_prep(void)   /* MLV PREPARING (task): ES720 clip policy */
{
    for (uint32_t k = 0; k < 20u; k++) lvfix_es720[k] = 0;
    es720_sn = 0; es720_vsn = 0xFFFFFFFFu; es720_armed = 0; es720_k4n = 0; es720_k4l = 0;
    es720_act = (es_ok && hfr720() && lv_dispsize == 1 && !lvfix_on && !x5a1_on && !og2_on && !e40_act) ? 1u : 0u;
    lvfix_es720[0] = 1u; lvfix_es720[1] = es720_act;
    if (es720_act) { es_dst = 0; es_skip = 0; es_flow = 0; es_lost = 0; es_mis = 0; es_mab = 0; }
}
/* === PL720 (02.12.2026): MLV player (lvplay) in Canon 720p (Movie rec. size 1280x720 50/60) - ===
 * The player plays inside the RUNNING 720p LV (native 720p or a 3x3 HFR preset with HP1) through the native HW path (hg_nat: IN-A pad = shadow
 * + 3 rows, RD H + 62 rows, source = ps.show); lvplay starts such a session only in the 720p modes of its mask lvplay_pl720. The 1080p-only pieces of that
 * path are covered here, all gated by a session in Canon 720p (video_mode_resolution 1), so nothing changes in any other mode:
 *   - end of every HW path frame (e2_rollback) at the 720p STOP list FF966940 (x1 does it at FF95C360 in sw_stop_wait); the list is bitwise the
 *     x1 list [R ROM 02.12.] and the SSLT state is the same (SSLT init FF344BD0 gets r1 = 0 => +0x18 = 0, output A, in all 5 LV modes incl. the
 *     720p caller FF49A604 [R]) => e2_hookA / e2_hook / e2_rollback run unchanged;
 *   - decoder list substitution (dec_sup: list without the C0F08090 PACK32 pair) also on the 720p STOP / START lists FF966940 / FF9668D8
 *     (bitwise copies of x1 FF95C360 / FF95C2F8 [R]);
 *   - LV reinit after the session = full restart Pause/Resume (= closing the Crop mood menu, crop_rec cm_lv_apply), NOT the zoom bounce: the
 *     x1 -> x5 -> x1 bounce in 720p HFR lost the timer override (freeze FX507 [M]) and HP1 + bounce gave the x5 hybrid 3/4 [M]; Pause/Resume
 *     re-inits HP1 [M FX836: 24 restarts];
 *   - nat_enter accepts the 720p IN-A height (38094 hi: native 663, HP1 S + 7 = 663..999 [M M0, FX826]).
 * Counters lvfix_pl7[] (read by lvtest / the kit through a weak symbol). Nothing after the power switch. */
#define PL7_STOP  0xFF966940u   /* 720p STOP list (ROM; pointer in RAM 0x33058) */
#define PL7_START 0xFF9668D8u   /* 720p START list (ROM) */
enum { PL7_SEEN = 0, PL7_SEENC, PL7_RB, PL7_DSUP, PL7_RS, PL7_RSMS, PL7_RSBAD, PL7_H, PL7_STALL, PL7_PROG, PL7_N };
volatile uint32_t lvfix_pl7[PL7_N];   /* [0] 720p STOP lists in a session (ROM address) [1] the same list matched by content elsewhere [2] e2_rollback from them
                                       * [3] dec_sup substitutions of the 720p STOP / START [4] LV restarts Pause/Resume [5] last restart: ms until LV runs again
                                       * [6] restarts refused / LV not back [7] IN-A height H at the last nat_enter in 720p
                                       * [8] reserved = 0 (FX849-FX870: sessions refused by the nat_enter liveness gate, removed in FX871;
                                       *     the index stays because lvtest / lvdbg read [9])
                                       * [9] streams ended by the progress watchdog (no frame end for SV_PROG_MS, any mode) */
static inline int pl7_v720(void) { return video_mode_resolution == 1; }   /* Canon 720p */
static int pl7_isstop(uint32_t a)   /* 720p STOP list: ROM address or the same content elsewhere (x1 / x5 lists are not used in 720p) */
{
    if (a == PL7_STOP) { lvfix_pl7[PL7_SEEN]++; return 1; }
    if (a < 0x1000u || (a & 3u) || a == 0xFF95C360u || a == 0xFF95FD6Cu) return 0;
    const volatile uint32_t *b = (const volatile uint32_t *)a;
    if (b[0] != 0xC0F37450u || b[1] != 0x80000000u || b[14] != 0xC0F08180u || b[15] != 0x80000000u || b[22] != 0xC0F08090u || b[24] != 0xFFFFFFFFu) return 0;
    lvfix_pl7[PL7_SEENC]++; return 1;
}
static void __attribute__((noinline)) pl7_rov(uint32_t *regs)   /* rov_hook_b outside REC, HW path (native) in Canon 720p; the original list address (before the dec_sup chain) */
{
    const uint32_t a = regs[0];
    if ((e2_arm || e3_left || e2_state) && !fx_pwr_ev && pl7_isstop(a)) {   /* end of the frame as sw_stop_wait does at the x1 STOP */
        if (e2_state == 2u) { e2_rollback(); lvfix_pl7[PL7_RB]++; }
        else if (e2_state == 3u && e2_rows_i < 4u) e2_rows_after[e2_rows_i++] = dv_lastrows;
    }
    if (dec_sup == 1u || dec_sup == 2u) {   /* decode in live LV: 720p STOP / START = same content as x1 [R] => the same copies without C0F08090 (dec_sup 3 empties all lists below) */
        static uint32_t empty7[2] = { 0xFFFFFFFFu, 0 };
        const uint32_t m = a & 0x0FFFFFFFu;
        if (m == (PL7_STOP & 0x0FFFFFFFu)) { regs[0] = (uint32_t)(dec_sup == 2u ? empty7 : dec_sup_stop); lvfix_pl7[PL7_DSUP]++; }
        else if (m == (PL7_START & 0x0FFFFFFFu)) { regs[0] = (uint32_t)(dec_sup == 2u ? empty7 : dec_sup_start); lvfix_pl7[PL7_DSUP]++; }
    }
}
static void __attribute__((noinline)) r59_rov(uint32_t a)   /* R59: rov_hook_b in Canon 720p with the switch on (noinline: rov_hook stays small, REC timing depends on its layout) */
{
    if (!r59_on()) { r59_tf = 0; return; }
    volatile uint32_t *const c = lvfix_r59;
    if (a == FH_STOP) {
        const uint32_t n = ++c[1];
        r59_ts = (uint32_t)get_us_clock() | 1u; c[0] = 1u; r59_st = r59_hp = 0;
        r59_tf = lvfix_r59_on == 1 && (n & 7u) == 0u;   /* timing frame (R59-lite 2: never) */
    }
    else if (a == PL7_START && r59_ts && !r59_st) {
        r59_st = 1u;
        if (r59_tf) { r59_tf = 0; c[5]++; c[6] += r59_hp; c[7] = r59_hp; return; }   /* costs only, no stamp */
        const uint32_t d = (uint32_t)get_us_clock() - r59_ts; c[2]++; c[3] = d; c[4] += d;
    }
}
static void __attribute__((noinline)) r59_hp1(uint32_t *regs)   /* R59 timing frame: the HP1 rov hook timed between the 720p STOP and START (HP1 arm B) */
{
    const uint32_t t = R59_US(); hp1f_rov(regs); r59_hp += (R59_US() - t) & 0xFFFFFu;
}
static void __attribute__((noinline)) v720_rov(uint32_t a)   /* rov_hook_b in Canon 720p (noinline: rov_hook stays small, REC timing depends on its layout) */
{
    if (lvfix_r59_on) r59_rov(a);   /* R59 (diagnostics): 720p STOP -> START list time (original address, before dec_sup / HP1 substitutions) */
    if (a == FH_STOP) { lvf1_act = 0; h7f_upd(); }   /* not 3x3 40p: LVF1 is decided only at the x1 STOP, so after 40p -> 720p its decision stayed 1 and filtered
                                                     * the HP1 EngDrvOut keys too; HP1F: engio prefilter decision for this frame */
}
static void rov_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    lm_sync();   /* 1x3 mode (24p / 25x) for the STOP list and the list substitution */
    sw_stop_wait((uint32_t *)regs[0]);
    if (rb_on && RECORDING) rb_pkn((const uint32_t *)regs[0]);
    hd_start_note((uint32_t *)regs[0]);
    if (es720_act && RECORDING && fh_isstop(regs[0])) es720_stop();   /* ES720: arm ch4 at the 720p STOP during REC (clip policy at PREPARING) */
    if (video_mode_resolution == 1) v720_rov(regs[0]);   /* R59 diagnostics + HP1F prefilter decision at the 720p STOP */
    if (!RECORDING) {   /* player / diagnostics only outside REC */
    if (hw_nat && pl7_v720()) pl7_rov(regs);   /* PL720: 720p session (noinline, rov_hook stays small: REC timing depends on its layout) */
    if (dec_sup == 3u) { static uint32_t empty3[2] = { 0xFFFFFFFFu, 0 }; regs[0] = (uint32_t)empty3; }   /* ALL lists empty */
    else if (dec_sup) {   /* while decoding in LV substitute the STOP/START list with a copy WITHOUT the C0F08090 (PACK32) pair; the ROM list cannot be rewritten */
        uint32_t a = regs[0] & 0x0FFFFFFFu;
        static uint32_t empty[2] = { 0xFFFFFFFFu, 0 };
        if (a == (0xFF95C360u & 0x0FFFFFFFu)) { regs[0] = (uint32_t)(dec_sup == 2u ? empty : dec_sup_stop); }
        else if (a == (0xFF95C2F8u & 0x0FFFFFFFu)) { regs[0] = (uint32_t)(dec_sup == 2u ? empty : dec_sup_start); }
        else if (dec_x5 && dec_sup == 1u) {   /* x5: STOP x5 0xFF95FD6C is bit-identical to x1 0xFF95C360 (ROM) => same copy; another list with C0F08090 (START x5 = RAM 0x32A30.., FF494248) => copy without PACK32 */
            if (a == (0xFF95FD6Cu & 0x0FFFFFFFu)) { regs[0] = (uint32_t)dec_sup_stop; dec_x5n[0]++; }
            else if (regs[0] >= 0x1000u && !(regs[0] & 3u)) {
                static uint32_t dl[132]; const uint32_t *b = (const uint32_t *)regs[0]; uint32_t q = 0, hit = 0;
                for (; q < 64u && b[2u * q] != 0xFFFFFFFFu; q++) if (b[2u * q] == 0xC0F08090u) hit = 1u;
                if (hit && q < 64u) { uint32_t m = 0; dec_x5n[2]++;
                    for (uint32_t k = 0; k < q; k++) if (b[2u * k] != 0xC0F08090u) { dl[m++] = b[2u * k]; dl[m++] = b[2u * k + 1u]; }
                    dl[m] = 0xFFFFFFFFu; dl[m + 1u] = 0; regs[0] = (uint32_t)dl; dec_x5n[1]++; }
            }
        }
    }
    if (e2_arm || e3_left || e3_route) { if (A1F() && e3_done >= 4u) a1f_e12skip++; else e12_list((uint32_t *)regs[0]); }
    }
    if (lvfix_hp1_on) { if (r59_tf) r59_hp1(regs); else hp1f_rov(regs); }   /* HP1 (Canon 720p 50 fps): last, also during REC (37A70 / 37B8C every frame); R59 timing frame STOP->START */
    if (!lvfix_on) return;   /* LV fix menu switch */
    rov_fast(regs); return;
}










/* Not used: the native 2:1 vertical decimation branch of LVx1_StartPreproPath (0xFF491720: request >= 0x2000 =>
 * C0F08030 = request >> 1, C0F08038 = 0x400, C0F08024 |= 0x100) was substituted via engio_hook and found inert. */

/* Set at module deinit: ends the control task loop before the module is freed. */
static volatile int      prod_task_stop = 0;


/* te2 row of the EEKO LV path (FUN_01e17758):
 *   row = 0x01E4C52C + MEM(0x01E8053C+0x10)*0x488 + MEM(0x01E8053C+0x14)*0xE8
 *   V instance: p6 = row[+0x18], p5 = row[+0x1C]; builder FUN_01e05c90: output = input * p6 / p5
 *   (p6 < p5 -> C0F11548 = 0 downscale, p5 < p6 -> 1 upscale, p5 == p6 -> 0x80000000 bypass).
 * Native row = { +00:1904  +08:1274  +10:120  +14:119  +18:640  +1C:637 }
 *   V: 1274*640/637 = 1280   H: 1904*120/119 = 1920 (both match the measurement). */
/* te2r_run is defined further up (before the E24 block) */
#define TE2R_BASE 0x01E4C52Cu
#define TE2_LCD_I 1u   /* te2 row of the LCD at x1 = (mi1 1, mi2 4), measured; other j = HDMI / AV outputs (see ctl_apply) */
#define TE2_LCD_J 4u
#define TE2_ZOOM_LCD_J 0u   /* in zoom the LCD reads (5,0) at x5 / (6,0) at x10 (measured; VramType 0 => mi2 0 in zoom);
                             * (5,1) HDMI info, (5,2)/(5,3) 480p / AV */
#define TE2R_VIN  (lm_te2->dev_v)   /* height of the develop output of the mode the te2 row is written for (the selected target) */          /* +0x08 = resizer input (native 1274) */
static volatile uint32_t te2r_row=0;
/* == Working copy of te2 for EEKO in uncached memory ==
 * EEKO reads te2 through the write-back D-cache (MPU region 2 = 0x01E00000-0x01EFFFFF) and nothing invalidates it at runtime, so cmd2
 * may take a stale 32-byte line: this froze the LCD on 1x3 -> 3x3 (LAD-OFF) and on 3x3/player -> 1x3 switches.
 * Fix: a copy of the whole table (i < 7, j < 5 = 0x1FB8 B) in ARM DRAM, which EEKO MPU region 0 maps Normal non-cacheable (Canon passes
 * EEKO buffers the same way, map[14]); the 7 literals 0x01E4C52C in eeko_main (the only readers of the table: 28 LDR in
 * EekoYuvToVramPathCore) are redirected to the PHYSICAL address of the copy, so ARM writes are visible to EEKO immediately.
 * The literal is read by LDR [pc], a data access through the D-cache, not the I-cache; while EEKO still holds the old pool line it reads
 * the original, so te2 is ALWAYS written to BOTH (te2_w) and both tables hold the same content (switching is harmless, reversible anytime).
 * Values stay the same, only the location of the input table changes. eeko_main is copied only at boot (FF21C0B4), so the pools survive
 * player / menu; every EEKO WakeUp invalidates the cache, so from then on the copy is used 100 %. Nothing after the power switch
 * (no task / hook / timer; r1_tick runs in rl_task, which sleeps after the power switch).
 * Measured: redirected during init (t ~1.4 s), 1x3 -> 3x3 LAD-OFF freezes 0/6 (before 6/12), LCD signature without a mixed set. */
#define TE2_SZ 0x1FB8u   /* 6*0x488 + 4*0xE8 + 0xE8 */
static const uint32_t r1_pool[7] = { 0x41E17540u, 0x41E17980u, 0x41E17D94u, 0x41E181D8u, 0x41E185F0u, 0x41E18A70u, 0x41E18D58u };   /* uncached ARM alias */
static uint32_t r1_buf[(TE2_SZ + 31u) / 4u + 8u];   /* .bss; the aligned copy with all its 32-byte lines lies inside the array */
static volatile uint32_t r1_copy = 0;   /* PHYSICAL address of the copy; != 0 => double write */
/* Code + data + bss of ALL modules is ONE contiguous block (core module.c, CONFIG_TCC_UNLOAD: malloc(size)). When AllocateMemory has no
 * contiguous block >= the blob, mem.c puts it into shoot_malloc => Canon LV does not get hJpegMemSuite => ERR70 right after start
 * (measured: te2 copy at 0x1614AB20 instead of 0x00C8xxxx). Therefore large diagnostic buffers are NOT in .bss but in one pool allocated
 * from AllocateMemory at init (a separate block, need not be adjacent to the code; diag_mem, near cam_dump_init). */
#define MEM1_LOW 0x01E00000u   /* physical addresses below the EEKO regions = heap / AllocateMemory; above = Canon image memory (shoot / SRM) */
static uint32_t mem1_pool = 0, mem1_sz = 0, mem1_free0 = 0, mem1_max0 = 0;
static int mem1_low(uint32_t a) { return (a & ~0x40000000u) < MEM1_LOW; }
static volatile uint32_t r1_red = 0, r1_bad = 0, r1_pre = 0, r1_rb = 0, r1_diff = 0, r1_pass = 0, r1_t = 0, r1_n = 0, r1_lost = 0, r1_try = 0, r1_logq = 0;
static inline void te2_w(uint32_t a, uint32_t v)   /* a = uncached alias in the original (0x41E4C52C + o); outside the table only the original */
{
    MEM(a) = v;
    const uint32_t o = (a & ~0x40000000u) - TE2R_BASE, c = r1_copy;
    if (c && o < TE2_SZ) MEM((c | 0x40000000u) + o) = v;
}
/* R1 of the ML core (boot-hack.c kib_r1_poll): the core makes the copy BEFORE the LV start (lvfix comes 20-40 ms after it, too
 * late for the EEKO WakeUp) and owns R1 until it decides (kib_r1_st < 2 => wait); 2 => adopt its copy, other => own copy. */
extern volatile uint32_t kib_r1_st __attribute__((weak));
extern volatile uint32_t kib_r1_copy __attribute__((weak));
static void r1_set(uint32_t now)   /* module init (before the lvfix tasks) and rl_task 5x/s; no waiting */
{
    if (r1_bad || lvfix_blocked || r1_red) return;
    r1_try++;
    if (!r1_copy && &kib_r1_st && &kib_r1_copy) {
        const uint32_t st = kib_r1_st;
        if (st < 2u) return;   /* the core still waits for the EEKO image */
        if (st == 2u && kib_r1_copy) r1_copy = kib_r1_copy;   /* FROM NOW ON double write into the core copy (it is resynced below) */
    }
    uint32_t n = 0, nc = 0;
    for (int k = 0; k < 7; k++) { const uint32_t p = MEM(r1_pool[k]); if (p == TE2R_BASE) n++; else if (r1_copy && p == r1_copy) nc++; }
    r1_pre = n;
    if (n != 7u && nc != 7u) return;   /* EEKO image not loaded yet (or a foreign state) => retry next time */
    if (!r1_copy) {
        const uint32_t a = (((uint32_t)r1_buf & ~0x40000000u) + 31u) & ~31u;
        /* physical address: above the EEKO TCM (ATCM from 0), in DRAM (512 MB), outside EEKO regions 2-4 (0x01E00000-0x01F3FFFF) */
        if (a < 0x00100000u || a + TE2_SZ > 0x20000000u || (a < 0x01F40000u && a + TE2_SZ > 0x01E00000u)) { r1_bad = 1; r1_logq = 1; return; }
        sync_caches();   /* flush the loader's (cached) .bss zeros now => no later write-back over the uncached writes */
        r1_copy = a;     /* FROM NOW ON double write: a write by another task during the copy lands in both (the read-back below verifies it) */
    }
    volatile uint32_t *src = (volatile uint32_t *)(TE2R_BASE | 0x40000000u), *dst = (volatile uint32_t *)(r1_copy | 0x40000000u);
    uint32_t d = 1;
    for (r1_pass = 0; d && r1_pass < 3u; r1_pass++) {
        for (uint32_t i = 0; i < TE2_SZ / 4u; i++) if (dst[i] != src[i]) dst[i] = src[i];
        d = 0; for (uint32_t i = 0; i < TE2_SZ / 4u; i++) if (dst[i] != src[i]) d++;
    }
    r1_diff = d;
    if (d) return;   /* the copy did not match (concurrent write) => retry next time */
    if (nc == 7u) { r1_rb = 7u; r1_red = 1; r1_t = now ? now : 1u; r1_n++; r1_logq = 1; return; }   /* pools already on the core copy */
    for (int k = 0; k < 7; k++) MEM(r1_pool[k]) = r1_copy;
    n = 0; for (int k = 0; k < 7; k++) if (MEM(r1_pool[k]) == r1_copy) n++;
    r1_rb = n;
    if (n != 7u) { for (int k = 0; k < 7; k++) MEM(r1_pool[k]) = TE2R_BASE; r1_bad = 2; r1_logq = 1; return; }
    r1_red = 1; r1_t = now ? now : 1u; r1_n++; r1_logq = 1;
}
static void r1_tick(uint32_t now, int sec)   /* rl_task (wd_step 5x/s) */
{
    if (sec && r1_red && MEM(r1_pool[5]) != r1_copy) { r1_red = 0; r1_lost++; r1_logq = 1; }   /* pool restored (EEKO image reloaded?) => redo */
    r1_set(now);
    DIAG_LOG(LVFIX_LOG_MISC | (0 << 8), now, 0, 0);   /* kit log line for the te2 copy state (after an r1_logq change) */
}
/* Writing C0F08184 = 2401 directly does stick (read-back 1317 -> 2401), but develop still outputs only 1274 lines with white noise
 * below them and LV froze after a few seconds: the limit is in develop, not in the ingest window, so this write only does harm. */
/* Bilal's Preview_V_Recover (crop_rec reg_override_1X1) is two halves of ONE pair:
 *     MEM(EDMAC_9_Vertical_1/2) = (RAW_V - 1) + recover;    // RAM descriptor template
 *     case 0xC0F08184:   return (RAW_V - 1) + recover;      // engio
 * and the value is deliberately ABOVE the real RAW_V (his recover 171/284/22/820).
 * 5D3 counterpart of the template (addresses from ROM): LVx1 @FF491720: descriptor 0x325EC, yb = desc+0x20 = 0x0003260C;
 * layout from FUN_000124C4: +0x20 = yb -> MMIO +0x10 hi ("Size B"), yb = line count - 1, descriptor size 0x2C.
 * Bilal redirects EDMAC_24 BEFORE raising 08184, otherwise RAW gets corrupted. */





/* LV buffer pools (measured): three buffers 4ee00000 / 4f2a2000 / 54000000, all 0x4A2000; the first two are case 0x6 and 0x7 of pool
 * X1 = 0x4AE00000, 0x54000000 = 0x50000000 + 0x4000000 is case 0x6 of the second pool X2 = 0x50000000. */
/* Redirecting LV buffers to addresses that look free in one allocator's map gives scattered noise: the substitution took effect, but
 * the content hash stayed constant (garbage). Holes in one allocator's map are not guaranteed free; another subsystem may own them. */
/* EDMAC ch 0x13 (C0F26500): xb = 3808, yb = 1273 (1274 lines), off1b = 0; step = xb + off1b. off1b at C0F26518 measured
 * s = 1/step exactly (off1b 0 / 1904 / 3808 / 11424 -> step 1 / 1.5 / 2 / 4 lines, s 1.00 / 0.67 / 0.51 / 0.49), but the image is
 * STRETCHED (less scene): off1b spaces the lines on the destination side, so this channel WRITES the display buffer.
 * The other channel of the pair, ch 0x0A (C0F04A00, off1b = C0F04A18), accepts the write but is inert (r = 1.000). */
/* off1b is a 19-bit SIGNED field (bit 18 = sign, bit 0 dropped):
 *  1) src/edmac.c edmac_fix_off1(): CONFIG_DIGIC_V off1_bits = 19 + "off << 13 >> 13" = sign extension
 *  2) src/edmac.h: "off1/off2 are signed on some odd number of bits"
 *  3) Canon ROM engio list 0xFFA1B0C8: c0f30818 = 0007fffc = off1b -4; 0xFFA1B0D8: c0f30820 = 0007fffc = off1a -4
 * The mask & 0x7FFFE in FUN_005067E0 does not mean unsigned.
 * Do not use off1b = -3808 (-xb): the step would be 0 and the same line would be read forever. */
/* EDMAC size model (src/edmac.c edmac_get_total_size()):
 *   data  = xb*(yb+1)                      <- off1b does not appear
 *   span  = (xb+off1b)*yb + xb + off3      <- off1b changes only this
 * Our reader ch 0x13: xa=ya=xn=yn=0, xb=3808, yb=1273, all offsets 0.
 *   off1b = 0      -> span 4 851 392 = data       (contiguous, fits the buffer)
 *   off1b = +3808  -> span 9 698 976 = 2.00x buffer  => overruns into the next ring buffer
 *   off1b = -1736  -> span 2 641 464 = 0.54x buffer  => lines overlap
 *   off1b = -868   -> span 3 746 428 = 0.771x buffer (measured garbage/clean border at line 371/480 = 0.773)
 * => off1b is not a scale but the GAP between lines: alone it can only overlap or overrun, it changes neither the line count (yb+1)
 *   nor the line length (xb). A coherent change must move yb AND off1b together so that span stays equal to the buffer.
 *   Half the lines at double step:
 *     xb=3808 (0x0EE0), yb=636 (0x027C)  ->  0x510 = 0x027C0EE0
 *     off1b = 3808                        ->  0x518 = 0x0EE0
 *     data = 2 425 696 (637 lines), span = 4 847 584 = 0.998x buffer */

static uint32_t vbr_to[3] = { 0, 0, 0 };
static volatile uint32_t vbr_ok = 0, vbr_try = 0;


/* Static VBR target in Canon's image memory range, unused in LV.
 * The image DMA does not write into the srm area (0x04801000) at all: measured, the buffer content did not change
 * in 4 samples although g_config pointed there (gcfg=4801000). It is not a cache or stale-address problem; that
 * memory is simply unusable for this engine (a different region than Canon's 0x4Exxxxxx).
 *
 * From the LV pool map: sel 0xc = X+0x251A000 = 0x4D31A000, size 0x1CAE000 (30 MB). ROM declares it, but in LV modes
 * it was never allocated (0 records across five runs) and it overlaps sel 0xd => a mutually exclusive buffer of the
 * photo / full-res path, idle in LV. It is the only known area that is both:
 *      (a) in the same range as the working 0x4EE00000 (reachable by the DMA)
 *      (b) never allocated in LV
 * Layout (64 kB aligned, ends before sel 0xd at 0x4EE00000):
 *   0x4D320000 + 0x880000 = 0x4DBA0000 + 0x880000 = 0x4E420000 + 0x880000 = 0x4ECA0000
 * In photo mode sel 0xc gets allocated and would collide; acceptable for LV only.
 * srm is not allocated, so half-shutter is not blocked either. */
/* Inputs, not outputs: every non-native output (forcing C0F11394 / C0F1155C) killed the display, while a set with
 * all downstream values native (C0F11394 = 1a00c = 4f9076f, g144/g164/g188 = 4fa, scaler untouched) kept it live
 * (measured 23.3 fps, no Err70). With the ratio 637/1170, outV = 2340 * 637/1170 = 1274 = native, so the target V
 * is set only on the inputs (08184, +0x164) and EEKO derives the output itself, which stays native. */
static void vbr_alloc(void)
{
    if (vbr_ok || vbr_try) return;
    vbr_try = 1;
    vbr_to[0] = 0x4D320000u;
    vbr_to[1] = 0x4DBA0000u;
    vbr_to[2] = 0x4E420000u;
    /* static targets in Canon's image range */
    vbr_ok = 1;
    return;
}



/* ==== Derivation source: develop descriptor 0x1F0 at obj+8 =====================
 * Why here (derived from ROM):
 *   SSDEV_SetSsDevelopPathParam @0xFF342DF4 does for mode 1
 *       memcpy(param_1 + 2, 0xFF93F8B0 + 0x1F0, 0x1F0)     (= slot k1)
 *   and param_1 + 2 is handle + 8 in bytes. Slot k1 holds
 *       +0x144 = +0x164 = +0x188 = 0x4FA = 1274.
 *   The only caller in the whole ROM is the BL @0xFF183EB8 (scan of all BLs):
 *       ff183eb4: e594000c   ldr r0,[r4,#0xC]     <- handle
 *       ff183eb8: eb06fbcd   BL 0xff342df4
 *       ff183ebc: e59d0000   ldr r0,[sp]
 *   SSDEV_StartSsDevelopPath @0xFF34310C sends the full configuration to EEKO only when param_1[0x85] (= +0x214) == 0
 *   and then sets it to 1 => the transfer happens once and this is the only window before it.
 *   Writes to 11394, 1155C, hdsz, PVIN or the ratio table all land after that transfer (downstream).
 * Why te2 and nothing downstream is written here: measured, after an upstream-only change EEKO recomputed
 *   1155C -> 1A00C -> 11394 by itself within 13 s and LV stayed live for 48+ s. The derivation works; the job is to
 *   change its source, not to help it. => one variable = target V. */
#define SSD_HOOK_ADDR 0xFF183EC0u   /* 2nd instruction after BL 0xFF342DF4 (0xFF183EBC is left free for the pyramid write-side hook) */
#define SSD_HOOK_ORIG 0xE5900014u   /* ldr r0,[r0,#20], read from ROM1.BIN; ssd_hook uses only regs[4], which this instruction does not change */
#define SSD_OBJP      0x00026408u   /* literal [0xFF183B44]: fallback pointer to the handle */
#define SSD_NAT_V     1274u         /* slot k1 +0x144, read from ROM */
#define SSD_RUN_INIT  3             /* 0 = passive, 1 = V 1080, 2 = V 2154, 3 = V DEV_V */
static const uint32_t ssd_run = SSD_RUN_INIT;

#define SSD_N 6
#define SSD_F 16
static const uint16_t ssd_off[SSD_F] = {
    0x000,0x004,0x028,0x13C,0x144,0x150,0x15C,0x164,
    0x168,0x16C,0x170,0x184,0x188,0x194,0x19C,0x1DC };
static volatile uint32_t ssd_ns=0;
/* Each probe sample stores its time (ssd_t): without it a zero hit counter is only a snapshot, not a measurement. */
static volatile int      ssd_ret=-99;
static uint32_t ssd_t[SSD_N], ssd_ds[SSD_N], ssd_r68[SSD_N], ssd_r4[SSD_N];
static uint32_t ssd_h1[SSD_N], ssd_h2[SSD_N], ssd_gate[SSD_N], ssd_mode[SSD_N];
static uint32_t ssd_f[SSD_N][SSD_F], ssd_pyr[SSD_N][10];

/* The handle is not guessed: both paths are tried and the one that passes the check is returned.
 * Check = pointer in RAM, descriptor mode 1..3 and height 16..4095. */
static uint32_t ssd_chk(uint32_t h)
{
    if (h < 0x1000u || h >= 0x20000000u || (h & 3u)) return 0;
    uint32_t m = (uint32_t)MEM(h + 8u);
    if (m < 1u || m > 3u) return 0;
    uint32_t v = (uint32_t)MEM(h + 8u + 0x144u);
    if (v < 16u || v > 4095u) return 0;
    return h;
}
static uint32_t ssd_handle(uint32_t r4, uint32_t *o1, uint32_t *o2)
{
    uint32_t h1 = 0, h2 = 0;
    if (r4 >= 0x1000u && r4 < 0x20000000u && !(r4 & 3u)) h1 = (uint32_t)MEM(r4 + 0xCu);
    uint32_t b = (uint32_t)MEM(SSD_OBJP);
    if (b >= 0x1000u && b < 0x20000000u && !(b & 3u))    h2 = (uint32_t)MEM(b + 0xCu);
    *o1 = h1; *o2 = h2;
    uint32_t h = ssd_chk(h1);
    if (!h) h = ssd_chk(h2);
    return h;
}

/* ONE variable = target V. The whole V family is derived from it here, coherently.
 * Do not touch +0x000 (mode), +0x004 (=1, EEKO asserts 1:1:1:1), +0x028, +0x168/+0x16C (=0, assert) or any H field. */
static void ssd_apply(uint32_t d)
{
    /* == Complete coherent set, not only outV =======================================
     * Changing only +0x144/+0x164/+0x188 and leaving the pyramid at 1280 breaks the compositor window.
     * Measured on two independent points (the formula reproduces them bit-exactly):
     *     y_start = ((rec0_H - outV) >> 1) - 3 ;  y_end = outV + y_start - 1
     *   live:   rec0_H=1280 outV=1274 -> 0 / 1273
     *       measured  c0f3b0d8=50      (0)     c0f3b0dc=4f907bf (1273)
     *   frozen: rec0_H=1280 outV=1080 -> 97 / 1176
     *       measured  c0f3b0d8=610050  (97)    c0f3b0dc=49807bf (1176)
     *   => the compositor window started 97 rows after the image start and ended 96 rows after the last produced
     *     row, so the path stopped.
     *
     * Pyramid (hexdump of ROM slot k1 @0xFF93FAA0): 5 levels, stride 0x34, H in hi16 at +0x40, V in hi16 at +0x44;
     * lo16 MUST stay 0.
     *     +0x040 H=1904  +0x044 V=1280
     *     +0x074 H= 952  +0x078 V= 640
     *     +0x0A8 H= 476  +0x0AC V= 320
     *     +0x0DC H= 238  +0x0E0 V= 160
     *     +0x110 H= 119  +0x114 V=  80
     * H is not changed (width untouched), only the V row.
     *
     * rec0_H = ceil16(outV + 6): holds on slots k0, k1, k5, k6, k7 (5/8), NOT on k2/k3/k4; our slot is k1
     *   (1274 + 6 = 1280 = exactly the pyramid).
     * +0x188 = rec0_H - 6: holds on k1 (1280 - 6 = 1274) => for outV = 1080, +0x188 must be 1082, not 1080. */
    /* == Target V = a value the pipeline already knows ===================================
     * Measured over 283 runs: entering 1x3 switches the LESRSZ chain to 2340 by itself (69 runs):
     * C0F1155C = 0x0923076F (height 2340) and the ratio C0F1154C = 0x027D0492 (637/1170 -> 1274) or
     * 0x00400075 (64/117 -> 1280). hdsz stays 1274 in all 2180 samples where it was not written => the
     * production is missing, not the declaration. V = 1080 is not a value this pipeline knows: the ratio phase
     * reacted to it with the x5 template 0x02FF047F (768x1152). */
    uint32_t v = (ssd_run == 3u) ? DEV_V : (ssd_run == 2u) ? 2154u : 1080u;
    if ((uint32_t)MEM(d + 0x144u) != SSD_NAT_V) return;   /* key: native 1x3 slot only */
    uint32_t rec = (((v + 6u) + 15u) / 16u) * 16u;        /* ceil16(outV+6) */
    MEM(d + 0x144u) = v;
    MEM(d + 0x164u) = v;
    MEM(d + 0x188u) = rec - 6u;
    for (uint32_t i = 0, r = rec; i < 5u; i++, r >>= 1)
        MEM(d + 0x44u + i * 0x34u) = r << 16;             /* V row, lo16 = 0 */
    /* == +0x178 hi = rec0_H/2 ==========================================================
     * Diff of all 8 ROM slots: +0x178 hi always equals +0x78, i.e. pyramid level 1 = rec0_H/2
     * (k1 640, k2 328, k3 640, k4 640, k5/k6 392). Leaving it at the native 640 with a larger rec0_H is incoherent.
     * Lo16 (956) is the width branch, left untouched.
     * +0x17C (96:96) is NOT changed: it cannot be derived from the diff (k2 has 160:96 with a SMALLER rec0_H). */
    MEM(d + 0x178u) = ((rec >> 1) << 16) | ((uint32_t)MEM(d + 0x178u) & 0xFFFFu);
    
}

/* HP1 hook helpers (definitions at the HP1 block above rov_hook_b). Keys: native 720p x1 values [M M0 all four HFR presets, FX795 Canon path log]. */
static inline uint32_t hp1_rmap(uint32_t r, uint32_t v)   /* pair list registers */
{
    if (r == 0xC0F08184u) return v == 0x2B3u ? hp1_p84() : v;
    if (r == 0xC0F37A70u || r == 0xC0F37B8Cu || r == 0xC0F37AD0u) return v == 0x02B30207u ? ((hp1_p84() << 16) | 0x0207u) : v;
    return v;
}
static uint32_t __attribute__((noinline)) hp1_rov(uint32_t *regs)   /* rov_hook_b (lever on): substitute in place (RAM list) or in a copy (ROM list); 1 = key in the list */
{
    uint32_t *b = (uint32_t *)regs[0];
    if (!b || ((uint32_t)b & 3u) || !hp1_arm()) return 0;
    uint32_t q = 0, hit = 0;
    for (; q < 256u && b[2u * q] != 0xFFFFFFFFu; q++) if (hp1_rmap(b[2u * q], b[2u * q + 1u]) != b[2u * q + 1u]) hit = 1u;
    if (!hit || !hp1_live()) return hit;
    lvfix_hp1[5]++;
    if ((uint32_t)b >= 0xF0000000u) {   /* ROM list cannot be rewritten => copy (like dec_sup) */
        if (q >= 256u) { lvfix_hp1[7]++; return 1; }
        for (uint32_t k = 0; k < q; k++) { hp1_cp[2u * k] = b[2u * k]; hp1_cp[2u * k + 1u] = hp1_rmap(b[2u * k], b[2u * k + 1u]); }
        hp1_cp[2u * q] = 0xFFFFFFFFu; hp1_cp[2u * q + 1u] = 0u; regs[0] = (uint32_t)hp1_cp; lvfix_hp1[8]++;
        return 1;
    }
    uint32_t i = 0; for (; i < hp1_ipn && hp1_ipl[i] != b; i++) ;
    if (i == hp1_ipn) { if (hp1_ipn < 4u) hp1_ipl[hp1_ipn++] = b; else { lvfix_hp1[25]++; return 1; } }   /* no return path => no rewrite */
    for (uint32_t k = 0; k < q; k++) { const uint32_t n = hp1_rmap(b[2u * k], b[2u * k + 1u]); if (n != b[2u * k + 1u]) { b[2u * k + 1u] = n; lvfix_hp1[6]++; } }
    return 1;
}
static inline uint32_t hp1_rnat(uint32_t r, uint32_t v)   /* inverse of hp1_rmap (only our exact values) */
{
    if (r == 0xC0F08184u) return v == hp1_p84() ? 0x2B3u : v;
    if (r == 0xC0F37A70u || r == 0xC0F37B8Cu || r == 0xC0F37AD0u) return v == ((hp1_p84() << 16) | 0x0207u) ? 0x02B30207u : v;
    return v;
}
static void hp1_unrov(void)   /* hp1_off (ctl_task): in-place lists back to native — a reused buffer is written only at an exact (register, our value) pair */
{
    for (uint32_t i = 0; i < hp1_ipn; i++) {
        uint32_t *b = hp1_ipl[i];
        for (uint32_t q = 0; q < 256u && b[2u * q] != 0xFFFFFFFFu; q++) { const uint32_t n = hp1_rnat(b[2u * q], b[2u * q + 1u]); if (n != b[2u * q + 1u]) { b[2u * q + 1u] = n; lvfix_hp1[24]++; } }
    }
    hp1_ipn = 0; hp1f_kn = 0; for (uint32_t i = 0; i < 4u; i++) hp1f_in[i] = 0;   /* HP1F: nothing learned survives a set change */
}
static void hp1f_open(uint32_t w)   /* HP1F: init event => full scanning window, forget the known lists and the learned indices */
{
    hp1f_win = w; hp1f_kn = 0; for (uint32_t i = 0; i < 4u; i++) hp1f_in[i] = 0;
    lvfix_hp1f[5]++; lvfix_hp1f[9] = 0;
}
static void hp1f_learn(const uint32_t *b, uint32_t i)   /* in-place list: pair indices holding a key (native or our value); none / > 4 => scan fully */
{
    uint32_t m = 0;
    for (uint32_t q = 0; q < 256u && b[2u * q] != 0xFFFFFFFFu; q++) {
        const uint32_t r = b[2u * q], v = b[2u * q + 1u];
        if (hp1_rmap(r, v) == v && hp1_rnat(r, v) == v) continue;
        if (m < 4u) hp1f_ik[i][m] = (uint16_t)q;
        m++;
    }
    hp1f_in[i] = (uint8_t)((m && m <= 4u) ? m : 5u);
}
static void hp1f_full(uint32_t *regs, uint32_t a)   /* full scan (= hp1_rov) + bookkeeping: learn an in-place list, remember a list without a key */
{
    lvfix_hp1f[4]++;
    const uint32_t hit = hp1_rov(regs);
    for (uint32_t i = 0; i < hp1_ipn; i++) if ((uint32_t)hp1_ipl[i] == a) { if (!hp1f_in[i]) hp1f_learn((const uint32_t *)a, i); return; }
    if (hit) return;
    for (uint32_t k = 0; k < hp1f_kn; k++) if (hp1f_kl[k] == a) return;
    if (hp1f_kn < HP1F_KN) { hp1f_kl[hp1f_kn++] = a; lvfix_hp1f[9] = hp1f_kn; } else lvfix_hp1f[10]++;
}
static void hp1f_ipchk(uint32_t *b, uint32_t i)   /* in-place list: only the learned indices (hp1_rov rule: native key => the set's value, only while live) */
{
    uint32_t w = 0;
    lvfix_hp1f[3]++;
    for (uint32_t j = 0; j < hp1f_in[i]; j++) {
        const uint32_t k = hp1f_ik[i][j], v = b[2u * k + 1u], n = hp1_rmap(b[2u * k], v);
        if (n == v) continue;
        if (!hp1_live()) return;
        b[2u * k + 1u] = n; lvfix_hp1[6]++; lvfix_hp1f[8]++; w = 1u;
    }
    if (w) lvfix_hp1[5]++;
}
static void __attribute__((noinline)) hp1f_rov(uint32_t *regs)   /* rov_hook_b (HP1 arm B): O(1) for the lists of a running frame, full scan only after init */
{
    const uint32_t a = regs[0];
    if (!a || (a & 3u) || !hp1_arm()) { hp1f_a0 = 0; return; }
    volatile uint32_t *const c = lvfix_hp1f;
    c[1]++;
    if (!hp1f_a0) { hp1f_a0 = 1u; hp1f_open(HP1F_WIN0); }   /* armed again (set latched / keys seen) */
    c[0] = hp1f_win;
    if (hp1f_win) { hp1f_win--; hp1f_full(regs, a); return; }
    const int cy = (++hp1f_cn & 1023u) < 12u;   /* canary: one frame of full scans every ~85 frames */
    for (uint32_t i = 0; i < hp1_ipn; i++) if ((uint32_t)hp1_ipl[i] == a) {
        if (cy) { c[6]++; hp1f_in[i] = 0; hp1f_full(regs, a); }   /* relearn */
        else if (!hp1f_in[i] || hp1f_in[i] > 4u) hp1f_full(regs, a);
        else hp1f_ipchk((uint32_t *)a, i);
        return;
    }
    for (uint32_t k = 0; k < hp1f_kn; k++) if (hp1f_kl[k] == a) {
        if (!cy) { c[2]++; return; }
        c[6]++;
        if (hp1_rov(regs)) { c[7]++; hp1f_kl[k] = hp1f_kl[--hp1f_kn]; c[9] = hp1f_kn; }   /* key in a "known" list = miss (handled as before) */
        return;
    }
    hp1f_full(regs, a);   /* list not seen yet */
}
static inline uint32_t hp1_emap(uint32_t r, uint32_t v)   /* _EngDrvOut registers (x1 entry) */
{
    switch (r) {
    case 0xC0F2E02Cu: case 0xC0F38024u: return v == 0x02B30207u ? ((hp1_p84() << 16) | 0x0207u) : v;
    case 0xC0F2E03Cu: return v == 0x02AD0204u ? (((hp1_p84() - 6u) << 16) | 0x0204u) : v;
    case 0xC0F383DCu: return v == 0x02B40207u ? (((hp1_p84() + 1u) << 16) | 0x0207u) : v;
    case 0xC0F38070u: case 0xC0F42014u: case 0xC0F4204Cu: return v == 0x029601E6u ? (((hp1_s() + 6u) << 16) | 0x01E6u) : v;
    case 0xC0F38080u: return v == 0x02940002u ? (((hp1_s() + 4u) << 16) | 0x0002u) : v;
    case 0xC0F38094u: return v == 0x02970000u ? ((hp1_s() + 7u) << 16) : v;
    }
    return v;
}
static void __attribute__((noinline)) hp1_eng(uint32_t *regs)   /* engio_hook outside REC (lever on) */
{
    if (!hp1_arm()) return;
    const uint32_t n = hp1_emap(regs[0], regs[1]);
    if (n == regs[1] || !hp1_live()) return;
    regs[1] = n; lvfix_hp1[9]++;
}
static void __attribute__((noinline)) hp1_sslt(uint32_t *regs)   /* sslt_hook_b (init): key counted in every 720p HFR preset with a set, shadow only when armed */
{
    const uint32_t a = regs[0];
    if (!a || (a & 3u) || !hp1_mode()) return;
    const volatile uint32_t *p = (const volatile uint32_t *)a;
    if (p[0] != 6u || p[0x1Cu / 4u] != 656u) return;   /* key: native 720p descriptor (ROM 0xFF967D5C: +00 6, +1C 656) */
    hp1_kseen |= 1u; lvfix_hp1[0]++;
    hp1f_open(HP1F_WIN);   /* HP1F: init => full scanning window */
    if (!hp1_arm() || !hp1_pre()) return;   /* 59.94: native SSLT */
    for (uint32_t k = 0; k < 0x11Cu / 4u; k++) hp1_sh[k] = p[k];
    hp1_sh[0x1Cu / 4u] = hp1_s();
    regs[0] = (uint32_t)hp1_sh; lvfix_hp1[1]++; lvfix_hp1[47] = hp1_sh[0x1Cu / 4u];   /* F2: S of the set Canon derives 38024 / 383DC / DSET from */
}
/* FACE2 (FX802): stage FACE scales the develop output by row 2 of table 0x01E4C284 (slot 2 = 720p x1) into the
 * FaceYuv image for lvface (must be exactly 428x286 = 183 612 B, rule FACE1). Slot V C (taller canvas) with the ROM row gives ~428x407 => FaceYuv never
 * completes => ColorCalc stays in state 3 => CLR request without a response (b 1, fl 0x26 [M FX801]) => AEWB never completes the next
 * zoom => Gmt state 5 = x5 hybrid [M FX799-FX801]. Input of the derivation, switched only in the ssd hook together with slot 2 (cmd2 / cmd3
 * read the row at every job with FaceYuv); back to ROM at every slot 2 init without our set (any 720p preset / Canon native). */
static uint32_t hp1_f2_live = 0, hp1_f2w[2] = { 0, 0 };   /* FACE2 row 2 written by us: denominator / numerator (restore recognises them after a set change) */
static int hp1_f2(int on)   /* 1 = row 2 holds the latched set's value (or restored when on 0) */
{
    const uint32_t v = (uint32_t)MEM(HP1_F2), n = (uint32_t)MEM(HP1_F2 + 4u);   /* +0x28 denominator, +0x2C numerator */
    const int rom = v == 160u && n == 143u, mine = hp1_f2_live && v == hp1_f2w[0] && n == hp1_f2w[1];
    if (!on) { if (mine && !rom) { MEM(HP1_F2) = 160u; MEM(HP1_F2 + 4u) = 143u; lvfix_hp1[27]++; } hp1_f2_live = 0; return 1; }
    const uint32_t wd = hp1_cur ? hp1_cur->f2d : 160u, wn = hp1_cur ? hp1_cur->f2n : 143u;
    if (!rom && !mine) { lvfix_hp1[28]++; return 0; }   /* unexpected content => do not touch (and do not write the slot) */
    if (v != wd || n != wn) { MEM(HP1_F2) = wd; MEM(HP1_F2 + 4u) = wn; lvfix_hp1[26]++; }
    hp1_f2w[0] = wd; hp1_f2w[1] = wn; hp1_f2_live = 1;
    return (uint32_t)MEM(HP1_F2) == wd && (uint32_t)MEM(HP1_F2 + 4u) == wn;
}
static void __attribute__((noinline)) hp1_ssd(uint32_t *regs)   /* ssd_hook_b (init): slot 2 V row + FACE2; key counted in every 720p HFR preset with a set */
{
    if (!hp1_f2_live && !hp1_mode()) return;   /* FACE2 live => every slot 2 init must reach the restore (also other 720p presets) */
    uint32_t h1 = 0, h2 = 0; const uint32_t h = ssd_handle(regs[4], &h1, &h2);
    if (!h) return;
    const uint32_t d = h + 8u;
    if ((uint32_t)MEM(d) != 2u) return;   /* slot 2 = 720p x1 (Canon rewrites it from ROM at every init [M FX800 klic 6 / zapis 2]) */
    const int key = (uint32_t)MEM(d + 0x144u) == 720u && (uint32_t)MEM(d + 0x164u) == 720u && (uint32_t)MEM(d + 0x188u) == 650u;   /* native slot 2 (= ROM k2 [M FX792 HP1R]) */
    if (!key || !hp1_mode()) { hp1_f2(0); return; }
    hp1_kseen |= 2u; lvfix_hp1[2]++;
    hp1f_open(HP1F_WIN);   /* HP1F: init => full scanning window */
    if (!hp1_arm() || !hp1_pre() || !hp1_f2(1)) { hp1_f2(0); return; }   /* slot V C only together with FACE2; 59.94: slot + FACE native */
    MEM(d + 0x144u) = hp1_c(); MEM(d + 0x164u) = hp1_c(); MEM(d + 0x188u) = hp1_s() - 6u;
    for (uint32_t i = 0, r = hp1_s(); i < 5u; i++, r >>= 1) MEM(d + 0x44u + i * 0x34u) = r << 16;   /* pyramid V, lo16 0 (ROM k2 656 >> i) */
    MEM(d + 0x178u) = ((hp1_s() >> 1) << 16) | ((uint32_t)MEM(d + 0x178u) & 0xFFFFu);   /* +0x178 hi = S / 2 (ROM k2 328) */
    lvfix_hp1[3]++;
    if ((uint32_t)MEM(d + 0x144u) == hp1_c() && (uint32_t)MEM(d + 0x164u) == hp1_c() && (uint32_t)MEM(d + 0x188u) == hp1_s() - 6u) lvfix_hp1[4]++;   /* read-back */
}
static void ssd_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    hp1_ssd(regs);           /* HP1: Canon 720p (lvfix_on is 0 there) */
    if (!lvfix_on) return;   /* menu switch */
    (void)stack; (void)pc;
    
    uint32_t h1 = 0, h2 = 0;
    uint32_t h = ssd_handle(regs[4], &h1, &h2);
    if (!h) { return; }
    uint32_t d = h + 8u;
    /* te2r_run is the master gate: it controls both the te2 write and the develop V, so the pair is one byte and the
     * set is switched on/off as a whole. They cannot be split: either half alone gives a mismatch
     * (output 693 vs compositor 1274 => black display). */
    if (ssd_run && te2r_run) ssd_apply(d);     /* the call is always compiled in */
    
    if (ssd_ns < SSD_N) {
        uint32_t i = ssd_ns;
        ssd_t[i]   = (uint32_t)get_ms_clock();
        ssd_ds[i]  = (uint32_t)lv_dispsize;
        ssd_r68[i] = (uint32_t)shamem_read(0xC0F06804u);
        ssd_r4[i]  = regs[4];
        ssd_h1[i]  = h1;  ssd_h2[i] = h2;
        ssd_gate[i]= (uint32_t)MEM(h + 0x214u);
        ssd_mode[i]= (uint32_t)MEM(h + 0x20Cu);
        for (uint32_t k = 0; k < SSD_F; k++) ssd_f[i][k] = (uint32_t)MEM(d + ssd_off[k]);
        for (uint32_t k = 0; k < 10u;   k++) ssd_pyr[i][k] = (uint32_t)MEM(d + 0x40u + 4u*k);
        ssd_ns++;
    }
}

#define DUMP_W 720
#define DUMP_H 480


/* byte at any address (MEM is 32-bit, little-endian) */
static inline uint32_t capd_byte(uint32_t a)
{
    return ((uint32_t)MEM(a & ~3u) >> ((a & 3u) * 8u)) & 0xFFu;
}





static int pya_gr_ret, pya_aw_ret;
static volatile uint32_t pya_gr_n, pya_aw_n;



extern int get_global_draw(void);
extern int gui_state, lv_paused, mirror_down;
/* LCD branch stall fix: EEKO finishes a frame only when the histogram (C0F16xxx) has read its whole window.
 * The window does not come from te2 but from the histogram ICU structure: ctx = MEM(0x2D30C) (literal FF3422A8);
 * FUN_003426f4 copies ctx+0x98 (7 words) -> VRAM_StartVramPath param_1[0x9e..] -> EEKO message at every start.
 * ctx+0xA0 x0, +0xA4 y0, +0xA8 w, +0xAC h. Canon: 0/0x25/0x2D0/0x195 (y1 = 441) > desqueezed output of 283 rows
 * (1x3 aspect 5712:2266 = 2.52:1 at 714 px width) => bit 0x80 stays pending.
 * Fix: window inside the LCD output (0,0,720,out-1); outside 1x3 the original is restored. */
static volatile uint32_t bars_n = 0;   /* black bar fills (bars_fill) */
static volatile uint32_t lcd_out = 0;   /* LCD image height when cropped (16:9 = 399), 0 = descriptor desqueeze */
#define HW_OUT (lcd_out ? lcd_out : lm_hw_out(lm_te2))   /* LCD output height from te2 (= mode of the next / running init) */
/* LCD output width for the histogram window. EEKO waits for the histogram IRQ (bit 0x80 of mask 0x01E80548); a window from ICU
 * (ctx+0xA0) outside the output => the IRQ never comes => LCD stalls. Example: output 510 px, window 720 => stall. */
#define HW_W 720u
static volatile uint32_t hw_orig[4], hw_have, hw_set, hw_bad, hw_now[4], hw_hdmi = 0;
/* HDMI: with H2 the HDMI output runs 1-2 s, then ch0 + ch5 stall at the END of the frame - only bit 0x80 of the histogram
 * is missing (mask 0x01E80548 0x99). On HDMI the histogram is on the CANVAS (FF3444CC [9e] = HDMI ? 2 : 1) and Canon gives it
 * the window 0,84,1620,911 (y1 994) on every init (ssdevInit, formula FF342158 h*27/32 centred) - larger than the H2 canvas
 * of 637 rows => stall on HDMI. Fix: our window on HDMI with H2 too - (0,0,720,out-1) lies inside the TFT output and inside all
 * H2 canvases 1080/INFO (>= 1320x489); 480p lines (1,2)/(1,3) (canvas >= 440x237) => (0,0,440,236).
 * The HDMI window is NEVER saved as the original (only the LCD window is restored) - the HDMI window on the LCD stalls it.
 * When switching back to HDMI, Canon rewrites it itself (ssdevInit). */
static uint32_t lcd_h_run(void);   /* LCD height of the running set (LM) in te2 geometry (0 = desqueeze); defined next to te2_geom */
/* HWO1 (26.11. [M] FX743 part 27 X0 on HDMI): hw_orig was saved as 0,0,720,449 = OUR x5 window (set 1547) taken for Canon's => every exit
 * from FIRE restored 449, and for set 1909 (x5 output 283 = FIRE 1x3 LCD 283) hist_win_tick(0) and x5_hist_tick fought over the window
 * (20x / 10x per s, the log sampled 449). lvfix windows (FIRE and x5) are always 0,0,720,out-1 with out <= 450; Canon's LCD windows are
 * 0,37,720,405 (1x3) and 0,0,720,480 (new ctx) [R comment above; M logs 20.-25.11.] => only a Canon window is saved as an original
 * (here and in x5_hist_tick), and while x5 holds the window (x5t_w) FIRE does not restore it (one owner). Not saving is the safe
 * direction: our window stays, and it always lies inside the output (no stall). */
static int hw_canon_lcd(const volatile uint32_t *w) { return w[2] == 0x2D0u && w[3] <= 480u && !(w[0] == 0u && w[1] == 0u && w[3] < 480u); }
static void hist_win_tick(int want)
{
    if (!lvfix_on) want = 0;   /* master switch */
    uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c > 0x20000000u) { hw_bad++; return; }
    
    volatile uint32_t *w = (volatile uint32_t *)(c + 0xA0u);
    uint32_t ho = HW_OUT; { const uint32_t hl = lcd_h_run(), ha = hl ? hl : lm_hw_out(LM); if (ha < ho) ho = ha; }   /* window inside the output of both modes (te2 already for the target, the old one still runs); also with the 2.46 s crop */
    uint32_t nw[4] = { 0u, 0u, HW_W, ho - 1u };
    const int hd = lvfix_h2 && w[0] < 1920u && w[1] < 1080u && w[2] <= 1920u && w[3] <= 1080u;   /* Canon window of the HDMI canvas */
    if (lvfix_h2) {   /* active 480p line => smaller window */
        const uint32_t mj = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u);
        if (mj == 2u || mj == 3u) { nw[2] = 440u; nw[3] = 236u; }
        if (nw[2] > 720u) nw[2] = 720u;
    }
    int ours = (w[0] == nw[0] && w[1] == nw[1] && w[2] == nw[2] && w[3] == nw[3]);
    if (want) {
        if (!ours) {
            const int lcdw = (w[2] == 0x2D0u && w[3] <= 480u);   /* Canon okno LCD */
            if (!hw_have && !lcdw && !hd) { hw_bad++; }
            else {
                if (!hw_have && hw_canon_lcd(w)) { for (int i = 0; i < 4; i++) hw_orig[i] = w[i]; hw_have = 1; }   /* save the original only from Canon's LCD window, once (HDMI / ours never) */
                if (hd && !lcdw) hw_hdmi++;
                for (int i = 0; i < 4; i++) w[i] = nw[i];
                hw_set++;
            }
        }
    } else if (ours && hw_have && !x5t_w) {   /* x5 holds the window => x5_hist_tick owns it (HWO1) */
        for (int i = 0; i < 4; i++) w[i] = hw_orig[i];
        
    }
    for (int i = 0; i < 4; i++) hw_now[i] = w[i];
}


/* The substitution is moved out of `sed_hook` into its own function: the mere PRESENCE of the block changes the prologue
 * of `sed_hook` even when it never runs (measured in the object):
 *     block absent:   push {r4,r5,r6,r7,r8,lr}        size 0x1b0
 *     block present:  push {r4,r5,r6,r7,r8,r9,sl,lr}  size 0x260 (ERR70)
 * => gcc additionally uses r9 and r10 (sl) in the hook. `sed_hook` runs inside Canon's `SetEDmac`, so what happens with
 *   these registers there matters - it was the only remaining difference between the clean and the crashing build.
 * => The block lives in its own `noinline` function; the hook keeps one condition and the call, so the prologue stays at
 *   6 registers. Check before deploying: `push` in `sed_hook` must be {r4..r8,lr}. */
/* SEDC: contents of the CH19 descriptor AT THE MOMENT SetEDmac is called.
 * `SEDD` prints the structure contents only at the END of the run (`sedh_r2[ch]` holds just the ADDRESS), and ch 0x19 is
 * called ~62x per run => it dumped the contents of the LAST call, not the one from the 1x3 configuration.
 * ROM `FUN_00a02c84` (verified by reading):
 *     MMIO+0x10 = p3[6] | p3[8]<<16   => xb = p3[6], yb = p3[8]
 *     MMIO+0x18 = p3[1] & 0x7FFFE     => off1b = p3[1]
 * Cross-check by measurement on ch 0x18: p3[6]=0x10, p3[8]=0x525 => C0F26810=0x0525_0010.
 * Records what Canon actually passes. Purely passive, no write. */
#define SEDC_W    11u          /* p3[0..10] = exactly the range the worker reads */
#define SEDC_FIX  8            /* first N calls */
#define SEDC_LAST 8            /* last N (ring buffer) */
#define SEDC_SL   (SEDC_FIX + SEDC_LAST)
static volatile uint32_t sedc_n = 0;      /* total number of SetEDmac(0x19) calls */
static uint32_t sedc_w[SEDC_SL][SEDC_W];
static uint32_t sedc_t[SEDC_SL], sedc_p3[SEDC_SL], sedc_a[SEDC_SL], sedc_fl[SEDC_SL];
static uint32_t sedc_g[SEDC_SL], sedc_m10[SEDC_SL], sedc_m18[SEDC_SL];



/* Whole pyramid (L0..L4) of both sets into free memory, read and write.
 * Hook on `cmp rX,#17` in both MEMNAVI functions (GetRead FUN_00166080 @0xFF16609C, AllocateWrite FUN_00165E30 @0xFF165E4C):
 * there ip = set index (ldrsb), r0 = &base, r1 = &size, r3 = sel. For sel 7..0xb we write our own base/size and redirect
 * r0/r1 to scratch variables => Canon's case writes there, the tail (set switch, counter) runs normally. Targets inside the
 * pool of the set (mnavGetMemoryNo: [pool, pool+0x5200000)), verified with a canary. */
#define PYA_GR    0xFF16609Cu      /* cmp r6,#17  (GetRead) */
#define PYA_GR_O  0xE3560011u
/* The AllocateWrite hook moved from 0xFF165E4C (cmp r7,#17; cache idx 0x640 = COLLISION with the mlv_lite dialog timer
 * 0xFF4B7648 => "Hack error") to 0xFF165E3C (ldr r2,[r2]; idx 0x620). There r2 = &global (base = MEM(r2)) and r12 is not
 * loaded yet => pya_aw_hook computes it the same way as the ROM (ldrsb [base + sel*2 + 0x49]). */
#define PYA_AW    0xFF165E3Cu      /* ldr r2,[r2,#0]  (AllocateWrite) */
#define PYA_AW_O  0xE5922000u
static const uint32_t pya_sz[5]  = { 0x930000u, 0x498000u, 0x126000u, 0x49800u, 0x12600u };
static const uint32_t pya_A[5]   = { 0x4B600000u, 0x4BF40000u, 0x4C3E0000u, 0x4C510000u, 0x4C560000u };
static const uint32_t pya_B[5]   = { 0x50700000u, 0x51040000u, 0x514E0000u, 0x51610000u, 0x51660000u };
static volatile uint32_t pya_dummy[2];
#define DEVA_BASE 0x4C580000u      /* free area of pool A (canary GAP 0x4C580000..0x4CE00000) */
#define DEVA_SIZE (LM->dev_buf)       /* >= (2266+1) x 3808 = 0x83B9A0 */
/* Develop buffer B (0x54000000) had pink rows 1280-1397 (past the native end at row 1274 lies 0x544A2000, which something
 * else writes), A was clean after the move => B is moved too, into the free gap of pool B after the pyramid
 * (canary: 0x506E7C00-0x52000000 not written; pyramid B ends at 0x51672600). */
#define DEVB_MV   1
#define DEVB_BASE 0x51680000u
/* Pyramid in properly allocated memory (srm_malloc_suite at module init).
 * With the pyramid in "free" (unallocated) memory of pool A/B it crashed with `hLvJob->hJpegMemSuite` (VramStage.c:891)
 * + `IsSuiteSignature(hSuite)` (PackMem.c:599) = the same assert as ERR70 during REC: it overwrites blocks that Canon
 * allocates later (JPEG/recording) => freezes after 30-70 s, crash during REC. */
static int pya_gr_ret = -1, pya_aw_ret = -1;
static volatile uint32_t pya_gr_n = 0, pya_aw_n = 0;
static void pya_apply(uint32_t *regs, volatile uint32_t *cnt)
{
    uint32_t sel = regs[3];
    if (hz_ok()) lvfix_hz[(cnt == &pya_aw_n ? HZ_AW : HZ_GR) + (sel <= 16u ? sel : 16u)]++;   /* which producer is behind SSLT */
    if (!lvfix_on && sel == 7u && cnt == &pya_aw_n) {   /* AllocateWrite of pyramid L0 = new set for SSLT => tile + window right away */
        uint32_t a = x5_act();
        if (a >= 3271u && a <= 3273u) {
            uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu), pi = (pool == 0x50000000u) ? 1u : 0u, ph = x5_ph();
            uint32_t t = (a != 3272u) ? (x5_c7 & 1u) : ((x5_c7 >> 1) & 1u);   /* 3271/3273 L R L R, 3272 L L R R */
            x5_c7++; x5_w7[pi]++;
            x5_tof[pi] = (((ph & 1u) ? x5_tprev : t) ^ ((ph >> 1) & 1u)) & 1u;
            x5_tprev = t; x5_wt = t; x5_win_write(t); x5_t7 = (uint32_t)get_us_clock();
            x5_ev[x5_evn & 31u] = (uint8_t)(0x80u | (pi << 1) | t); x5_evn++;
        } else if (a == 1636u || x5_o4(a)) {   /* + 1799; + O4 (e2_hook_in adds 0 = composed frame) */   /* a1T: the pyramid set of this frame is "live" (2) until e2_hook_in (SSLT start of the same frame, FF16C220) assigns the L/R half */
            uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu), pi = (pool == 0x50000000u) ? 1u : 0u;
            x5_tof[pi] = 2u; a1t_pi = pi; a1t_n7++; a1t_t7 = (uint32_t)get_us_clock();
        }
    }
    const x5w_t *xe = (!lvfix_on && sel == 0xDu) ? x5w_find(x5_act()) : 0;
    if (cnt == &pya_gr_n && !lvfix_on && sel == 0xDu && regs[0] && regs[1] && x5_o4(x5_wm) && lv_dispsize == 5) {   /* recon (read only) */
        const uint32_t on = (a1a_st == A1A_ON) ? 1u : 0u, pp = (MEM(0xC0F04A08u) & 0x1FFFFFFFu) | 0x40000000u;
        const uint32_t ba = DEVA_BASE_X5 + 0x2000u, bb = DEVB_BASE_X5 + 0x2000u, d = (pp >= ba && pp < ba + 0x1000000u) ? pp - ba : (pp >= bb && pp < bb + 0x1000000u) ? pp - bb : 0u;
        if (d > lgr_dmax[on]) lgr_dmax[on] = d;
        if (!on) { lgr_n++; if (lgr_n == 10u) ecs_scan(); lgr_a = *(volatile uint32_t *)regs[0]; lgr_sz = *(volatile uint32_t *)regs[1]; if (lgr_sz > lgr_szmax) lgr_szmax = lgr_sz; lgr_pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu); }
    }
    if (cnt == &pya_gr_n && !lvfix_on && sel == 0xDu && a1t_blank && a1t_blk_ok && lv_dispsize == 5 && regs[0] && regs[1] && !RECORDING && !r0_hold   /* never black during PREPARING/REC (live image) */
        && ((xe && x5_full(xe->w) && !a1t_full_ok && (int32_t)(a1t_blk_until - (uint32_t)get_ms_clock()) > 0) || a1t_zb)) {   /* + transition to 5x (also the native set) */   /* live phase of 3.3K 16:9 => LCD reads a black frame (click and load) */
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        if (pool == 0x4AE00000u || pool == 0x50000000u) {
            *(volatile uint32_t *)regs[0] = a1t_blk_kind ? (DEVA_BASE_X5 + 0x2000u) : A1T_BLK; *(volatile uint32_t *)regs[1] = a1t_blk_kind ? 0x488000u : A1T_BLK_SZ;
            regs[0] = (uint32_t)&pya_dummy[0]; regs[1] = (uint32_t)&pya_dummy[1];
            if (hz_ok()) {   /* is the LCD already x5 at the moment of redirection? (EEKO line from uncached memory, as in x5hb_job; RAM only) */
                static uint32_t hz_x1 = 0;
                const uint32_t e0 = *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u), e1 = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u);
                if (e0 == 5u && e1 == 0u) { lvfix_hz[HZ_BLK5]++; hz_x1 = 0; }
                else { lvfix_hz[HZ_BLK1]++; if (!hz_x1) { hz_x1 = 1; hz_ev(HZE_BLK1, ((e0 & 0xFFu) << 8) | (e1 & 0xFFu)); } }
            }
            (*cnt)++; a1t_nblk++; if (a1t_zb) a1t_nzbg++; return;
        }
    }
    if (xe && (xe->sw == 3264u || xe->tile || xe->at) && regs[0] && regs[1]) {   /* 3.3K develop 3264 => buffer A/B as in FIRE (x5: pyramid L0 A 0x4CE00000 = end of DEVA, B 0x52000000 > end of DEVB) */
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        if (pool == 0x4AE00000u || pool == 0x50000000u) {   /* tiles: ONE shared buffer X (both sets, read and write) - the tiles are composed */
            uint32_t woff = 0u;
            if (cnt == &pya_aw_n && (xe->tile == 5u || xe->tile == 11u || (xe->tile == 6u && x5_dev_tile()))) woff = 2560u;   /* 11 = right half, fixed */   /* write at +1280 px (right tile) */
            if (cnt == &pya_aw_n && xe->tile == 6u) { if (woff) x5_aw_r++; else x5_aw_l++; }
            if (cnt == &pya_aw_n && xe->tile >= 7u && xe->tile <= 9u) {   /* tile chosen by the pyramid set this develop reads (job[0] is written before this allocation) */
                uint32_t j0 = *(volatile uint32_t *)0x46690u | 0x40000000u, pj = (j0 >= 0x50000000u) ? 1u : 0u, po = (pool == 0x50000000u) ? 1u : 0u;
                if (j0 < 0x4AE00000u || j0 >= 0x55200000u) x5_j0bad++;
                uint32_t t = x5_tof[pj] & 1u, dt = (uint32_t)get_us_clock() - x5_t7;
                if (t) woff = 2560u;
                x5_dq[po][t]++; if (dt < x5_dtmin) x5_dtmin = dt; if (dt > x5_dtmax) x5_dtmax = dt;
                x5_cur_t = t; x5_cur_po = po;   /* for the copy at job start */
                x5_ev[x5_evn & 31u] = (uint8_t)(0x40u | (po << 2) | (pj << 1) | t); x5_evn++;
            }
            if (cnt == &pya_aw_n && xe->at) {   /* a1T: half chosen by the pyramid set the develop reads (job[0]); R => write from column wp - wd (3264 B), live (2) => left edge */
                uint32_t j0 = *(volatile uint32_t *)0x46690u | 0x40000000u, pj = (j0 >= 0x50000000u) ? 1u : 0u, po = (pool == 0x50000000u) ? 1u : 0u, t = x5_tof[pj];
                if (t > 2u) t = 2u;
                if (t == 1u) woff = (xe->wp - xe->wd) * 2u;
                a1t_dq[po][t]++; x5_cur_t = t; x5_cur_po = po; a1t_taw = (uint32_t)get_us_clock();
                if (xe->at == 2u) for (int k = 0; k < 5; k++) o4_job[k] = *(volatile uint32_t *)(0x46690u + 4u * (uint32_t)k);   /* readback: addresses L0..L4 the develop reads */
                if (xe->at == 2u && t == 0u && o4_ck && x5cp_alive && !fx_pwr_ev && (!RECORDING || r5_keep)) { o4_epo = po; o4_etaw = a1t_taw; o4_etry = 0; o4_erun = 0; o4_ep0 = (MEM(0xC0F04A08u) & 0x1FFFFFFFu) | 0x40000000u; o4_estf = 0; hpk_arm(1000, o4_etick, 1, 0); }
            }
            if (cnt == &pya_gr_n && xe->at && x5_cur_t <= 1u) {   /* passive: LCD (GetRead sel 0xD) reads the buffer - is a copy INTO it running right now? (H_COPYLATE) */
                uint32_t b = ((pool == 0x50000000u) ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u, d = (uint32_t)get_us_clock() - a1t_taw;
                a1t_gr++;
                if (x5cp_busy && x5cp_dst == b) a1t_race++;
                if (xe->at == 2u) {   /* LCD takes buffer b - does it hold a fresh R copy? */
                    if (x5cp_busy && o4_cpbuf == b) { o4_race++; if (o4_cbr_buf == b) o4_race_l++; else { o4_race_t++; if (cpx_menu) o4_race_tm++; } }   /* real race / late wake-up; + in menu */
                    else if (o4_cpend_buf == b) { uint32_t m = (uint32_t)get_us_clock() - o4_cpend_t; if (m < o4_mgmin) o4_mgmin = m; if (m > o4_mgmax) o4_mgmax = m; }
                    else { o4_nocp++; if (o4_cpbuf == b) o4_nocp_k++; else o4_nocp_s++; }
                }
                if (d < a1t_grdmin) a1t_grdmin = d;
                if (d > a1t_grdmax) a1t_grdmax = d;
            }
            uint32_t xb = (((xe->tile >= 8u && xe->tile <= 9u) || xe->at) && pool == 0x50000000u) ? DEVB_BASE : DEVA_BASE;   /* a1T = A/B as 3273 */   /* 2buf: set B of the output => DEVB (A/B as 3264) */
            uint32_t xt = ((xe->tile && xe->tile < 12u) || xe->at) ? 1u : 0u;   /* V0b (tile 12/13) = A/B DEVA/DEVB as "3264", not the shared X */
            *(volatile uint32_t *)regs[0] = xt ? (xb + 0x2000u + woff) : (pool == 0x4AE00000u) ? DEVA_BASE : DEVB_BASE;
            *(volatile uint32_t *)regs[1] = xt ? (0x880000u - 0x2000u) : 0x880000u;
            regs[0] = (uint32_t)&pya_dummy[0];
            regs[1] = (uint32_t)&pya_dummy[1];
            (*cnt)++; x5_dev_mv++;
        }
        return;
    }
    if (!lvfix_on && o4_pyr && sel >= 7u && sel <= 0xBu && regs[0] && regs[1] && (x5_o4(x5_act()) || x5_act() == 1641u)) {   /* + 2K (L1 3.57 MB); + 1799 (L1 3.24 MB) */
        /* O4: pyramid h 1280 does not fit into the native x5 slots - L1 (ch 0x14) 3 176 960 B > sel 8 2 621 440 B => it overflowed
         * into L2 ("cartoon" image). All 5 levels of both sets go into the FIRE slots (pya_A/pya_B, sizes pya_sz for 2352 rows)
         * - the same path as 1x3 FIRE (lvfix_on branch below); AW and GR, same predicate as x5_sslt (height set only with x5_act)
         * => write and read always from the same place. Nothing else uses these areas in O4 (measured: 0 changes). */
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        const uint32_t *t = (pool == 0x4AE00000u) ? pya_A : (pool == 0x50000000u) ? pya_B : 0;
        if (t) {
            *(volatile uint32_t *)regs[0] = t[sel - 7u]; *(volatile uint32_t *)regs[1] = pya_sz[sel - 7u];
            regs[0] = (uint32_t)&pya_dummy[0]; regs[1] = (uint32_t)&pya_dummy[1];
            (*cnt)++; o4_pyn[sel - 7u]++;
        } else o4_pyskip++;
        return;
    }
    if (!lvfix_on) return;   /* master switch */
    /* sel 0xD of both sets */
    /* Develop buffer A (sel 0xD, pool A 0x4EE00000) overflowed into sel 0xE @0x4F2A2000 (TA10/JPEG): natively 1274 rows end
     * exactly at 0x4F2A2000; with 2266 rows we write into JPEG memory and JPEG into ours => pink LCD band rows 256-303
     * (develop rows ~1274-1480) only in buffers from A (2 of 4 display buffers) + crashes hJpegMemSuite/IsSuiteSignature,
     * ERR70 during REC. => A goes into the free area of pool A (canary GAP). */
    if (sel == 0xDu && regs[0] && regs[1]) {
        uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
        if ((pool == 0x4AE00000u || (DEVB_MV && pool == 0x50000000u)) && pset_armed) {
            *(volatile uint32_t *)regs[0] = (pool == 0x4AE00000u) ? DEVA_BASE : DEVB_BASE;
            *(volatile uint32_t *)regs[1] = DEVA_SIZE;
            regs[0] = (uint32_t)&pya_dummy[0];
            regs[1] = (uint32_t)&pya_dummy[1];
            (*cnt)++; 
        }
        return;
    }
    if (sel < 7u || sel > 0xBu) return;
    uint32_t pool = *(volatile uint32_t *)(regs[2] + (regs[12] << 2) + 0xCu);
    const uint32_t *t = (pool == 0x4AE00000u) ? pya_A : (pool == 0x50000000u) ? pya_B : 0;
    if (!t || !regs[0] || !regs[1]) return;
    *(volatile uint32_t *)regs[0] = t[sel - 7u];
    *(volatile uint32_t *)regs[1] = pya_sz[sel - 7u];
    regs[0] = (uint32_t)&pya_dummy[0];
    regs[1] = (uint32_t)&pya_dummy[1];
    (*cnt)++;
}
static void pya_gr_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack; (void)pc; pya_apply(regs, &pya_gr_n); }
static void pya_aw_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    (void)stack; (void)pc;
    uint32_t sel = regs[3];
    if (sel > 0x20u) return;                       /* the ROM jumps to default as well (r7 = sel-7 >= 17) */
    uint32_t r[14];
    r[0] = regs[0]; r[1] = regs[1]; r[3] = sel;
    r[2] = *(volatile uint32_t *)regs[2];          /* = ldr r2,[r2] */
    r[12] = (uint32_t)(int32_t)*(volatile int8_t *)(r[2] + (sel << 1) + 0x49u);   /* = ldrsb r12,[r4,#0x49] */
    r[13] = regs[13];   /* caller's LR */
    pya_apply(r, &pya_aw_n);
    regs[0] = r[0]; regs[1] = r[1];
}

static volatile uint32_t engio_calls = 0;   /* load measurement */
static void engio_fast(uint32_t *regs)
{
    engio_calls++;
    uint32_t r = regs[0];
    if (!pset_armed && !(E24_ON && E24_REDIR_ADDR)) return;          /* native: nothing */
    switch (r) {
    case 0xC0F07150u:
        h4_eseen++; 
        if (pset_armed && init_gate() && regs[1] == H4_NAT) { regs[1] = H4_NEW; h4_esub++; }
        return;
    case 0xC0F0713Cu:
        h3_seen++; 
        if (pset_armed && init_gate() && H3_KEY(regs[1])) { regs[1] = H3_NEW; h3_sub++; }
        return;
    case 0xC0F08184u: {
        prod_seen++; p84_seen++;
        if (!PROD_ON) return;
        int ig = init_gate();
        int w13 = pset_armed && l13_ms && ((uint32_t)get_ms_clock() - l13_ms < 1000u) && regs[1] == 0x525u;
        if (((ig && lv_dispsize == 1) || (pset_armed && ig) || w13) && (e24_s_sub || pset_armed)) {
            uint32_t v = pset_armed ? stair_cur : prod_v();
            if (v && regs[1] != v) { regs[1] = v; p84_sub++; }
        }
        return; }
    case 0xC0F26808u:
        e24_a_seen++;
        if (E24_ON && E24_REDIR_ADDR && decl_gate() && HIVT_KEY(regs[1])) { regs[1] = HIVT_NEW(regs[1]); e24_a_sub++; }
        return;
    case 0xC0F26810u:
        e24_s_seen++;
        if (E24_ON && decl_gate() && e24_a_sub) {
            uint32_t v = hiv_v();
            if (v && (regs[1] >> 16) != v) { regs[1] = (v << 16) | (regs[1] & 0xFFFFu); e24_s_sub++; }
        }
        return;
    default: {
        if (!pset_armed) return;
        {   uint32_t bk = r & 0xFFFFF000u;                       /* block prefilter */
            if (bk != 0xC0F08000u && bk != 0xC0F2E000u && bk != 0xC0F37000u && bk != 0xC0F38000u && bk != 0xC0F42000u) return; }
        if (init_gate() && x4_map(r, &regs[1])) return;
        int k = pset_idx(r);
        if (k >= 0) { pset_seen[k]++; if (init_gate() && PSET_KEY(regs[1])) { regs[1] = PSET_MAP(regs[1]); pset_subn[k]++; ps_eng++; } return; }
        int q = dset_idx(r);
        if (q >= 0) { if (init_gate() && DSET_KEY(regs[1])) { regs[1] = DSET_MAP(regs[1]); dset_subn[q]++; } }
        return; }
    }
}
static void e2_hook(uint32_t *regs, uint32_t *stack, uint32_t pc);
static void e7_block(int w);
/* Clean rewind of ch 0x13/0x14: Canon programs them ONLY in the SSLT init ff344bd0 via the RAM helper SetCLC 0x13734
 * (SetEDmac(ch,0,info,0x60001000), CLC size from 0x2D324+0x10/+0x14) + ConnectWrite 0x1f/0x20; at runtime only StartEDmac
 * => after an interruption in the middle nobody restores them. On SSLT stop (ff344fe0 -> ff507b80: _EngDrvOut
 * C0F42000=0x80000000): abort, wait, SetCLC + Connect. */
static volatile uint32_t e6_first = 0, e6_rw = 0, e6_rw_fail = 0, e6_bounce_req = 0;
static void e6_rewind(void)
{
    AbortEDmac(0x13u); AbortEDmac(0x14u);
    uint32_t t0 = (uint32_t)get_us_clock();
    while (((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u) && ((uint32_t)get_us_clock() - t0) < 500u) { }
    if ((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u) { e6_rw_fail++; return; }
    ((void (*)(int, uint32_t))0x00013734u)(0x13, MEM(0x0002D334u)); ConnectWriteEDmac(0x13u, 0x1Fu);
    ((void (*)(int, uint32_t))0x00013734u)(0x14, MEM(0x0002D338u)); ConnectWriteEDmac(0x14u, 0x20u);
    e6_rw++;
}
static void e6_sslt_stop(void)   /* engio: C0F42000=0x80000000 (SSLT stop, every frame) */
{
    if (e2_arm == 1u && !e6_first) { e7_block(1); e6_rewind(); e6_first = 1; return; }                  /* test start: clean beginning */
    if (e6_first && (e3_left || e2_state) && ((MEM(0xC0F26300u) | MEM(0xC0F26400u)) & 1u)) { if (x5_o4(x5_wm)) o4_rwnote(); { r5t_t *e = r5_trc(); if (e && RECORDING) e->fl |= 128u; } if (RECORDING) og6rw_c[3]++; e6_rewind(); }   /* during the test: not finished => rewind */
}
static volatile uint32_t e9_cw = 0, e9_last = 0;
static void e2_hookA(void);
static void e6_sslt_stop(void);
static volatile uint32_t e2_state;
static void engio_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    lm_sync();
    if (ogl_was) ogl_mark(regs[0]);   /* OG10LS: Canon writes a register of the latch set */
    if (regs[0] == 0xC0F380F0u && regs[1] == 0u) CZ9_EV(la);
    else if (regs[0] == 0xC0F42000u) { if (regs[1] == 1u) CZ9_EV(st); else if (regs[1] == 0x80000000u) CZ9_EV(ss); }
    if (!PL_HW_ON) return;   /* master switch; in native mode the player uses only the player lines below */
    /* E2 trigger = SSLT_DRV_Start ff344f84 -> ff507ad4: first _EngDrvOut C0F42000=1 (SSLT start, every frame, before the tail
     * start of EDMAC 0x13/0x14). A ROM hook at 0xFF344FD0 got kick 0 with ret 0 => a ROM patch there has no effect at runtime;
     * the engio hook demonstrably runs. */
    if ((e2_arm || e3_left || e3_route) && ((regs[0] & 0xFFFFF000u) == 0xC0F38000u || (regs[0] & 0xFFFFF000u) == 0xC0F08000u || (regs[0] & 0xFFFFF000u) == 0xC0F05000u || E14_REG(regs[0]))) {
        if (A1F() && e3_done >= 4u) a1f_e12skip++;   /* a1_fast: from the 4th frame on without e12 (at latch e2_hookA rewrites the whole mapped TB set) */
        else { uint32_t v = regs[1], nv = e12_map(regs[0], v); if (nv != v) regs[1] = nv; e12_note(regs[0], v, nv, 1); } }
    if ((regs[0] == 0xC0F08214u || regs[0] == 0xC0F08DB0u) && (e2_arm || e3_left || e2_state)) { e9_cw++; e9_last = regs[0] << 12 | (regs[1] & 0xFFFu); }   /* does Canon overwrite it? */
    if (regs[0] == 0xC0F42000u && regs[1] == 0x80000000u && (e2_arm || e3_left || e2_state)) e6_sslt_stop();
    if (RECORDING && r5_keep && r5_tprev && ((regs[0] == 0xC0F42000u && regs[1] == 1u) || (regs[0] == 0xC0F380F0u && regs[1] == 0u))) {   /* end of the evfReadOutDone handler (latch C568, START) */
        r5t_t *e = r5_trc(); if (e) { const uint32_t tn = (uint32_t)get_us_clock(); const uint16_t t = r5_t10(tn, r5_tprev);
            if (regs[0] == 0xC0F42000u) { if (!e->st) { e->st = t; g1_hnote(tn, e); if (rb_on) rb_stn(tn, t); } } else if (!e->la) e->la = t; } }   /* H = ISR ch4 -> START (whole clip) */
    if (regs[0] == 0xC0F380F0u && regs[1] == 0u && e2_arm == 1u) { a3x_note(0xA1u); e2_hookA(); a3x_note(0xA2u); }   /* before the latch; A3X marks */
    if (regs[0] == 0xC0F42000u && regs[1] == 1u && e2_arm == 1u && !e6_first) e7_block(0);   /* native start */
    if (regs[0] == 0xC0F42000u && regs[1] == 1u) { uint32_t fr[16]; fr[4] = 0x0002D324u; e2_hook(fr, stack, pc); if (rb_tst) rb_ehn(); a3x_note(0xA3u); }   /* A3X: end of our START hook */
    if (!lvfix_on) return;   /* native (hw_nat): no FIRE substitutions */
    /* During REC engio substitutes NOTHING (h3/h4/p84/x4/pset/dset via engio = 0), but between list 40452fa8 and START
     * there are ~80 _EngDrvOut to C0F37/08/38/42 => prefilter + 3x init_gate + pset/dset lookup cost ~+130 us of the
     * STOP->START window. mlv_lite sets RECORDING AFTER the starting LV reinit and clears it BEFORE the final one, so the
     * hook works normally there. */
    if (RECORDING) return;
    engio_fast(regs); return;
}



















static struct memSuite *hd_suite = 0;
static uint32_t hd_via = 0;
static void *hd_ptr = 0;

/* SetEDmac hook: the address cannot be held from a poll.
 * `C0F04A00` has a SINGLE address at `+0x08` and Canon REWRITES it EVERY FRAME (alternating `edff120` / `13fff120`),
 * so a reassert from a poll is always late - it has to be done in the hook (as for EDMAC#24).
 *
 * The chokepoint is a named Canon function. Raw disasm of `SetEDmac` (ROM image 0xFFA02DB8, runs from RAM
 * 0xFFA02DB8 - RAM_OFFSET 0xFF9F07C0):
 *     push {...} ; mov r4,r0 ; mov r5,r1 ; mov r6,r2 ; mov r7,r3
 *     ldr r1,[pc,-0x228]      ; r1 = base table (RAM 0x00022A54)
 *     mov r0,r4,asr #4        ; r0 = ch>>4
 *     ldr r0,[r1,r0,lsl #2]   ; r0 = tbl[ch>>4]
 *     and r1,r4,#0xF          ; r1 = ch&0xF
 *     add r0,r0,r1,lsl #8     ; base = tbl[ch>>4] + (ch&0xF)<<8
 * => r0 = channel, r1 = address.
 *
 * The channel number is DERIVED, not guessed - the formula matches three independently known channels:
 *     ch  9 -> 0xC0F04900   (EDMAC#9)
 *     ch 24 -> 0xC0F26800   (EDMAC#24)
 *     ch 10 -> 0xC0F04A00   (our HD develop-OUT, measured)
 * => HD develop-OUT = EDMAC channel 10.
 *
 * The original instruction is not hard-coded: it is read from RAM at runtime (the RAM copy is relocated at boot and
 * may already be patched). */
#define SED_ADDR 0x000125F8u        /* 0xFFA02DB8 - RAM_OFFSET 0xFF9F07C0 */
#define SED_CH   10u
#define SED_RING 12
static int sed_ret = -1;
static uint32_t sed_orig = 0;
static volatile uint32_t sed_hits = 0, sed_seen = 0;
static uint32_t sed_c[SED_RING], sed_a[SED_RING], sed_ms[SED_RING];

static void sed_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (regs[0] == 0x04u) {
        sw_dst4 = regs[1];   /* target of the ML RAW slurp */
        {   uint32_t ip = regs[2];   /* struct edmac_info (xb = RAW pitch at the current bit depth) */
            if (ip >= 0x1000u && ip < 0x60000000u && !(ip & 3u)) { uint32_t xb = ((volatile uint32_t *)ip)[6]; if (xb >= 1000u && xb <= 8000u) { sw_pitch4 = xb; sw_p4n++; } } }
        s4_note((uint32_t)PATCH_HOOK_CALLER(), regs[1], fr_on ? 1 : 0);
    }
    if (!lvfix_on) return;   /* master switch */
    sed_hits++;
    uint32_t ch = regs[0];
    /* Channel histogram: cross-check of the 5D3 <-> EOSM channel mapping. Verified so far is only channel `0x18`
     * (match in argument `r4[0xd]`, flag `0x40000000`, field `struct+0x20` and the documented effect on `C0F26810`).
     * Records EVERY channel `SetEDmac` gets at runtime, how often, with which flag and with which first `r2`:
     * if 9 and 8 never show up, the 5D3 does not use them and `0x18` carries both roles. Pure measurement, no write. */
    if (ch < 32u) {
        /* Keep the LAST non-zero descriptor: the first call of ch 0x13 has `r2 = 0`, so with "first call only"
         * the consumer descriptor was never seen. */
        if (regs[2] && !(regs[2] & 3u)) { sedh_r2[ch] = regs[2]; sedh_fl[ch] = regs[3]; }
        
    }
    /* Channel 24 (0x18): the ROM programs it several times in `LVx1_StartPreproPath` (Hiv H1st/H2nd), so the address
     * is changed inside Canon's `SetEDmac` and Canon itself does the stop/start around it. */
    /* The right channels are 0x18 / 0x12 / 0x0B, not 9. ROM comparison:
     *   EOSM `LVx5_StartMem1Edmac`: SetEDmac(9, ..., struct=0x5974C, 0x40000000), SetEDmac(8, ..., struct=0x596F4)
     *     => EOSM `EDMAC_9_Vertical_1 = 0x5976C = struct9 + 0x20`, `EDMAC_9_Vertical_2 = 0x5979C = struct9 + 0x50`
     *   5D3 `LVx1_StartMem1Edmac`:  SetEDmac(0x18, ...), SetEDmac(0x12, ...), SetEDmac(0x0B, ...) - no 9 or 8
     * => "EDMAC#9" is EOSM specific; on the 5D3 the equivalent are these three channels. The struct layout is the SAME:
     *   our capture of ch 0x18 had the vertical size at `+0x20` (word[8] = 0x525), as EOSM `_1`. */
    /* Value-keyed substitution is limited to ch 0x18 (and 0x0A below). Do not extend it to ch 0x0B / 0x12 until their
     * field is verified: the ch 0x0B structure @0x32594 holds 0xDF (223) at +0x20, not the line count 1317, so a
     * substitution there overwrote an unrelated field. */
    /* HD develop-OUT (EDMAC ch 0x0A): same technique as ch 0x18.
     * Measured: with C0F11394 = 2340 the LV kept running but the image did not change; hdsz = C0F04A10 stayed
     * 0x04FA0EE0 (1274 lines x 3808 B), i.e. develop still writes only 1274 lines (the top ~54 % of 2340).
     * Writing C0F04A10 directly never took effect (its RAM descriptor is only a mirror). What works on EDMAC is the
     * structure passed to SetEDmac, field +0x20, keyed by value (Bilal's EDMAC_9_Vertical = struct+0x20; on ch 0x18
     * it moved C0F26810 0x05250010 -> 0x09610010).
     * Target 2340 = the value 11394 / 1155C already report, coherent with the develop side. */
    /* ch 0x0A: SetEDmac structure layout (ROM FUN_ffa02c84, the SetEDmac worker):
     *     base+0x0C = p3[9]  | p3[10]<<16      base+0x10 = p3[6] | p3[8]<<16
     *     base+0x14 = p3[5]  | p3[7] <<16      base+0x18 = p3[1]
     *     base+0x1C = p3[3]                    base+0x20 = p3[0]
     *     base+0x24 = p3[2]                    base+0x28 = p3[4]
     * => line count = p3[8] = structure +0x20; matches the value measured on ch 0x18 (+0x18 = 0x10, +0x20 = 0x525
     *   -> C0F26810 = 0x05250010).
     * The worker starts with if (param_3 != NULL): with a NULL structure the whole size block is skipped and only the
     * address and flags are written. Canon passes r2 = 0 for ch 0x0A, so its size is never set through SetEDmac. */
    if (E24_ON && ch == 0x0Au) {
        uint32_t st = regs[2];
        /* Measured r2 = [0, 0x24BD38, 0, 0]: Canon passes the structure only on some calls. When it does, patch +0x20
         * (= p3[8], index from ROM FUN_ffa02c84) in place, keyed by value (only when it holds the current line count). */
        if (st != 0u && decl_gate() && st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
            uint32_t natyn = (uint32_t)shamem_read(0xC0F04A10u) >> 16;
            if (natyn && natyn != DEV_V && (uint32_t)MEM(st + 0x20u) == natyn) {
                MEM(st + 0x20u) = DEV_V;
                
            }
        }
        /* Do not hand SetEDmac a structure of our own for the NULL case: it did not change hdsz (C0F04A10), and a warning
         * appeared on screen as soon as Canon got a pointer into our memory. Only Canon's own structure is read / patched. */
        /* Record r2 (the structure pointer) of the first calls: Canon passes NULL for this channel on some calls. */
        if (hd10_calls < 4u) hd10_r2[hd10_calls] = st;
        /* Capture the content of Canon's structure (no gate, read only) to locate the current line count; it was not
         * found at +0x20. */
        if (st >= 0x1000u && st < 0x50000000u && !(st & 3u) && hd10_ncap < 2u) {
            for (int k = 0; k < 16; k++)
                hd10_cw[hd10_ncap][k] = (uint32_t)MEM(st + 4u * (uint32_t)k);
            hd10_ca[hd10_ncap] = st; hd10_ncap++;
        }
        hd10_calls++;
        uint32_t natyn = (uint32_t)shamem_read(0xC0F04A10u) >> 16;   /* native 1274 */
        if (decl_gate() && natyn && natyn != DEV_V &&
            st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
            if (!hd10_cap) {
                for (int k = 0; k < 16; k++) hd10_w[k] = (uint32_t)MEM(st + 4u*(uint32_t)k);
                hd10_cap = 1;
            }
            for (int k = 0; k < 32; k++) {
                uint32_t a = st + 4u * (uint32_t)k;
                uint32_t w = (uint32_t)MEM(a);
                if (w == natyn) { MEM(a) = DEV_V; }
                else if ((w >> 16) == natyn && (w & 0xFFFFu) < 0x2000u) {
                    MEM(a) = (DEV_V << 16) | (w & 0xFFFFu); 
                }
            }
        }
    }

    if (E24_ON && ch == 0x18u) {
        e24_sed_seen++;
        /* the address redirect applies ONLY to the production channel 24 (0x18) */
        if (E24_REDIR_ADDR && ch == 0x18u && decl_gate() && HIVT_KEY(regs[1])) { regs[1] = HIVT_NEW(regs[1]); }

        /* EDMAC ch 0x18: the size is also set inside SetEDmac, not through engio.
         * Measured: C0F26810 is never written via engio or the pair list (size seen = 0), while the address goes
         * through SetEDmac(0x18). Canon fills the size from the structure in r2. Bilal substitutes it in the engio
         * list on other bodies (data == 0xC0F2680C, *(uint32_t *)(regs[1] + 4)); on 5D3 that path does not exist.
         * The structure layout is unknown => key by value, not by offset (same technique as te2): replace the word
         * that matches the current line count (shamem_read(C0F26810) >> 16, native 0x525 = 1317); the low bits stay
         * Canon's. The first structures are recorded for the log. */
        if (decl_gate()) {
            uint32_t st = regs[2];
            uint32_t natyn = (uint32_t)shamem_read(0xC0F26810u) >> 16;
            uint32_t tgt   = hiv_v();   /* target line count */
            /* LVx1_StartPreproPath calls SetEDmac(0x18, ...) several times (Hiv H1st / H2nd, different param_1[0xc] / [0xd]),
             * each with a different r2: the first structure (@0x325C0: 0 0 0 0 0 410 410 0 0 3 0 0) holds neither
             * 1317 nor 16. => record up to 4 distinct pointers x 16 words and key in three forms:
             *   a) whole word == current C0F26810 (0x05250010)
             *   b) upper half == line count (1317)
             *   c) bare word == 1317 (unpacked yb field)
             * Only the vertical size is replaced; the low bits stay. */
            if (st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
                int known = 0;
                for (uint32_t q = 0; q < e24_np; q++) if (e24_pp[q] == st) known = 1;
                if (!known && e24_np < 4u) {
                    e24_pp[e24_np] = st; e24_pc[e24_np] = ch;
                    for (int k = 0; k < 16; k++)
                        e24_pw[e24_np][k] = (uint32_t)MEM(st + 4u * (uint32_t)k);
                    e24_np++;
                    if (!e24_st_cap) { e24_st_addr = st; e24_st_cap = 1;
                        for (int k = 0; k < 12; k++) e24_st[k] = (uint32_t)MEM(st + 4u*(uint32_t)k); }
                }
                uint32_t nat26810 = (uint32_t)shamem_read(0xC0F26810u);
                if (tgt && natyn && natyn != tgt) {
                    for (int k = 0; k < 32; k++) {
                        uint32_t a = st + 4u * (uint32_t)k;
                        uint32_t w = (uint32_t)MEM(a);
                        if (w == nat26810) {                       /* a) whole word */
                            MEM(a) = (tgt << 16) | (w & 0xFFFFu); e24_s_sub++;
                        } else if ((w >> 16) == natyn && (w & 0xFFFFu) < 0x1000u) {
                            MEM(a) = (tgt << 16) | (w & 0xFFFFu); e24_s_sub++;   /* b) */
                        } else if (w == natyn) {                   /* c) bare field */
                            MEM(a) = tgt; e24_s_sub++;
                        }
                    }
                }
            }
        }
    }
    /* CH19 (ch 0x19): EDMAC latches the descriptor at StartEDmac. Re-asserting C0F26910 / C0F26918 through engio
     * reaches the register but the display does not change; a descriptor change has to go into regs[2] here, inside
     * SetEDmac, before Canon writes it to MMIO and starts the channel. */
    /* Passive record of the CH19 descriptor at each call. Deliberately without decl_gate(): CH19 may be configured
     * before C0F06804 shows the 1x3 signature. */
    if (ch == 0x19u) {
        uint32_t cst = regs[2];
        uint32_t sl  = (sedc_n < (uint32_t)SEDC_FIX)
                     ? sedc_n
                     : (uint32_t)SEDC_FIX + (sedc_n - (uint32_t)SEDC_FIX) % (uint32_t)SEDC_LAST;
        sedc_n++;
        sedc_t[sl]   = (uint32_t)get_ms_clock();
        sedc_p3[sl]  = cst;
        sedc_a[sl]   = regs[1];
        sedc_fl[sl]  = regs[3];
        sedc_g[sl]   = (uint32_t)decl_gate();
        sedc_m10[sl] = (uint32_t)shamem_read(0xC0F26910u);
        sedc_m18[sl] = (uint32_t)shamem_read(0xC0F26918u);
        for (uint32_t cw = 0; cw < SEDC_W; cw++)
            sedc_w[sl][cw] = (cst >= 0x1000u && cst < 0x50000000u && !(cst & 3u))
                           ? (uint32_t)MEM(cst + 4u * cw) : 0u;
    }
    /* Measured CH19 structure (SetEDmac p3[], gate = 1, 3 calls per run):
     *     p3[] = 0 118 0 0 0 0 d20 0 923 0 0  =>  yb = p3[8] = 2339, xb = p3[6] = 3360, off1b = p3[1] = 280
     * and C0F26910 / C0F26918 read 0 at that moment. Never key a substitution on those registers: a key of 0 matches
     * every zero word of a scan window, including memory past the end of the structure. Use the ROM positions
     * (FUN_00a02c84) with a key on the field values instead. */
    if (ch != SED_CH) return;
    
    if (sed_seen < SED_RING) {
        sed_c[sed_seen]  = ch;
        sed_a[sed_seen]  = regs[1];
        sed_ms[sed_seen] = (uint32_t)get_ms_clock();
        sed_seen++;
    }
    /* Never write C0F04A08 / C0F04A10 while ch 10 runs (e.g. from a poll): C0F04A00 dropped from 4 to 1 and the image
     * stopped. A channel change has to happen inside Canon's own programming of the channel, where Canon does the
     * stop/start around it. Canon's SetEDmac(ch10) calls happen early, so arming has to start at live 1x3. */
    /* ch 10 is programmed exclusively by single-register writes, so its substitution lives in the engio hook; here the
     * calls are only recorded (one path per mechanism). */
}


















/* Time of the lvfix init (ms). C0F11548 is already set at t ~876 ms, while the first reader poll runs at t ~990 ms. */
static uint32_t t_init = 0;




static void sslt_hook_b(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    x5_sslt(regs, stack);    /* x5 path (3.3K width) first: lvfix_on is 0 in 3.3K */
    hp1_sslt(regs);          /* HP1: Canon 720p 50 fps (lvfix_on is 0 there) */
    if (!lvfix_on) return;   /* lvfix_on switch */
    
    uint32_t a = regs[0];
    if (!a || (a & 3)) return;
    volatile uint32_t *p = (volatile uint32_t *)a;
    /* always record, even without a write */

    /* Gate on the live readout. Decompiled LVx1_SetPreproPath (FUN_00491470) runs, in this order:
     *     FUN_00290F98(pair list)   <- also commits C0F06804 and C0F08184
     *     FUN_00344BD0(...)         <- this hook
     * So when this hook runs the readout is already switched and 6804 holds the right value (no catch-22 as with
     * the pair-list hook). */
    /* passive record of the descriptor at every call (x1 and x5): +0x00..+0x5C */
    if (ssl_n < SSL_N) {
        uint32_t i = ssl_n;
        ssl_t[i] = (uint32_t)get_ms_clock(); ssl_68[i] = (uint32_t)shamem_read(0xC0F06804u);
        ssl_ds[i] = (uint32_t)lv_dispsize; ssl_src[i] = a;
        for (int k = 0; k < 24; k++) ssl_w[i][k] = p[k];
        ssl_n = i + 1;
    }
    /* shadow also on the 2nd init (gate on C0F06804, not lv_dispsize) */
    if (pset_armed && init_gate() && p[0x1c / 4] == 1280u) {
        for (int k = 0; k < (int)(0x11Cu / 4u); k++) sslt_sh[k] = p[k];
        sslt_sh[0x1c / 4] = SSLT_SH_V;
        /* The pyramid (5 "shrink" levels) has buffers for 1280 lines (VBT: L0 sel7 0x500000, followed by sel f and the
         * capture RAW 0x4D31A000). L0 = S'[0xc] - S[0xf] (FUN_ff50c0a8) with S'[0xc] = S+0x1C + 4, so S[0xf] =
         * 2356 - 1280 = 1076 keeps the pyramid native; 38134 / 38070 (full height) do not depend on S[0xf].
         * Measured: native 1284 - 4 = 1280, live 2356 - 4 = 2352 (3844C). */
        regs[0] = (uint32_t)sslt_sh;
        
        return;
    }
    if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;
    if (lv_dispsize != 1) return;

    /* Do not write C0F08184 here: at SSLT hook time the readout is not 1x3 yet. The pair list carries C0F08184, but not
     * the value 6804 = 0x0962011B, which crop_rec sets through its own override. */

    /* Shadow SSLT descriptor (implemented above).
     * FUN_00344BD0 starts with memcpy(0x567c8, param_1, 0x11c); param_1 is a descriptor in ROM (0xFF95C6E4..), so writing
     * to `p` (RAMP_OUT_V) can never have any effect. S+0x1C = number of rows SSLT reads (X1 1280 = crop; x5 reads the whole
     * frame and decimates). Verified: ROM 0x95C75C = 1280, live nat+0x1c = 1280, 38134/38144/3844C = S+3/+4/-1 (derived
     * from S). Target = develop pyramid rec0_H = 2352.
     * Mechanism: copy the descriptor to RAM, overwrite +0x1C, point regs[0] at the shadow. */
}

/* ===== IMAGE DUMP ==========================================================
 * Two LV VRAM frames at different times after switching to 1x3. The format is kept
 * identical to the old module so the existing analysis scripts work unchanged:
 *   pt<id>_001_B.yuv / .log   ~5 s in 1x3
 *   pt<id>_002_T.yuv / .log   ~15 s in 1x3
 * `.yuv` = raw UYVY 720x480 (691 200 B) from `vram_lv.vram`.
 *
 * WHY TWO: their difference is measurable proof of which part of the image is refreshed.
 * If the bottom band is byte-identical in both and the top differs, "the bottom is
 * frozen" is proven instead of judged by eye.
 * ========================================================================== */
#ifndef DUMP_W
#define DUMP_W 720
#endif
#ifndef DUMP_H
#define DUMP_H 480
#endif



/* == Recon of EDMAC descriptors (CH19 capture read vs CH18 0x41, where the crop happens) ==
 * ROM map: CH19 reads the full 2339 rows from capture (preview side, recording-safe); the crop 2339->1317 happens in the
 * Hiv window into the 0x41 intermediate, and that code is not in the ROM image (relocated) => measure live: walk the
 * channels, print yb/off1b/adr, find the capture read (adr 0x_d3_, yb ~2339) and 0x41 (yb ~1317) and who fills it.
 * Passive, shamem_read only. */

/* == Which caller of the generator that writes C0F11548 runs in X1 ==
 * FUN_ff68b91c(p1, p2, p3, p4, p5=in, p6=out, p7):
 *     FUN_ff68b1f8(buf, p1,p3,p4,p5,p6,p7)   <- generator of the 8-word block
 *     _EngDrvOut(C0F11114, p2)
 *     FUN_ff290da4(C0F11548, buf, 8)         <- block write of the whole instance
 * Generator rules (ROM): out<in => +0x00=0; out==in => BYPASS
 *                        out>in => +0x00=1 (UPSCALE)
 * Live in 1x3 X1: 11548=1, 1154c=27d0280 = 637/640 (reduced by GCD from 1274/1280).
 * It has 12 callers; this hook finds WHICH of them fires in X1 and with which in/out.
 * AAPCS: p1-p4 in r0-r3, p5=stack[0], p6=stack[1], p7=stack[2].
 * PASSIVE: read only, changes nothing. */

extern void gui_uilock(int what);




/* Hiv-V table: the factory table (1318 rows) is a "bowl" profile; odd/even rows differ most at the edges
 * (row 1316: 205 vs 116/112). Repeating the edge rows 1316/1317 for all rows 1318+ gave a strong difference
 * between neighbouring rows = pink color noise from ~56 % of the height.
 * So the profile is stretched vertically 1318 -> HIVT_ROWS, keeping the row parity (Bayer). */
static inline uint32_t hivt_src(uint32_t r)
{
    uint32_t s = (r * (LM->nat->hivt_rows - 1u)) / (HIVT_ROWS - 1u);
    s = (s & ~1u) | (r & 1u);
    if (s > LM->nat->hivt_rows - 1u) s -= 2u;
    return s;
}
/* Save/restore of te2 rows (EEKO RAM) for the switch */
#define TE2S_N 20   /* saved: crop +0x20..+0x2C, H decim/fraction +0x30/+0x38/+0x3C, topology +0xD0, inst1 H +0x10/+0x14, window +0x58..+0x64 */
static const uint32_t te2s_off[TE2S_N] = { 0x08u, 0x18u, 0x1Cu, 0x34u, 0x40u, 0x44u, 0x20u, 0x24u, 0x28u, 0x2Cu, 0x30u, 0x38u, 0x3Cu, 0xD0u, 0x10u, 0x14u, 0x58u, 0x5Cu, 0x60u, 0x64u };
static uint32_t te2s_rw[64], te2s_w[64][TE2S_N];
static volatile uint32_t te2s_n = 0, lvfix_rest = 0;
/* HDMI rows (1,0..3): the row fields go through te2s (te2s_save); the canvas ratios +0x48..+0x54 are handled here as well
 * (full restore in h2_restore).
 * Emulated (cmd2 FUN_01e17834 with lcd 1 / canvas 1; native calibration = ICU/ML 1620x1080 @150,0 ... 656x466 @32,36):
 *   (1,0) 1620 x VIN*9/32 (2266 => 637, 2138 => 601) @150,0; (1,1) 1320 x VIN*11/48 (519 / 489) @300,48; topology 0, canvas from inst1
 *   (independent of the LCD crop);
 *   (1,2)/(1,3) topology 1 = SHARED decimation of the LCD branch (FUN_01e17386/1732e configures only the first caller = LCD) => key = LCD fields;
 *   the H ratio is chosen so that even an uncropped input (1920, EEKO patch not applied) gives <= 656 px: 24p 2.46 650x254, 16:9 453x251,
 *   25p 2.46 625x243, 16:9 440x237; all with 0 asserts, inside the native rectangle. */
#define H2_NROW 4u
static const uint16_t h2_key[H2_NROW][6] = {   /* native row key (1,j): +0x48 +0x4C +0x50 +0x54 (canvas ratios) +0xD8 +0xDC (pitch, x), from an eeko_main.bin dump */
    { 27u, 32u, 27u, 32u, 1920u, 150u }, { 11u, 16u, 11u, 16u, 1920u, 300u }, { 41u, 60u, 97u, 160u, 720u, 32u }, { 41u, 60u, 233u, 320u, 720u, 32u } };
static const uint8_t h2_t0[2][4] = { { 27u, 32u, 9u, 32u }, { 11u, 16u, 11u, 48u } };   /* (1,0)/(1,1): H native, V = H/3 (desqueeze x3) */
static const uint8_t h2_t1[4][8] = {   /* (1,2)/(1,3): key +0x30 +0x34 +0x40 +0x44 (LCD) -> H n/d, V n/d */
    { 1u, 1u, 16u,  64u, 41u, 60u,  9u,  40u },   /* 24p 2.46/2.39/2.35, 25p 2.39/2.35, also when the EEKO crop patch is not applied */
    { 0u, 0u,  3u,  17u,  2u,  6u,  2u,  18u },   /* 24p 16:9 Fit; 2/6 and 2/18 instead of 1/3 and 1/9 (numerator 1 => LESRSZ +8 normalization = 0) */
    { 1u, 1u, 60u, 229u, 41u, 60u, 41u, 180u },   /* 25p 2.46 (25c) */
    { 0u, 0u,  2u,  11u,  2u,  6u,  2u,  18u } }; /* 25p 16:9 Fit; 2/6 and 2/18 */
static uint32_t h2_rw[H2_NROW], h2_sv[H2_NROW][4], h2_pre[H2_NROW], h2_post[H2_NROW];
/* Centering of the HDMI 1080 row canvas (1,0)/(1,1) via the placement field y +0xE0 (without it the canvas sits at y 0 with stale
 * content below, measured). EEKO reads it EVERY frame (FUN_01e1827e, address = buf + 2*(pitch*y + x)) => FIXED y from the largest
 * h2 canvas (VIN 2266: (1,0) 637 rows => y 220, (1,1) 519 rows in 48..928 => y 228): y + h <= 857 / 747 for every h2 canvas height
 * (also 25p, also on a partial VIN restore).
 * Emulated: +0xE0 is read ONLY by the per-frame start (address C0F04008); EEKO takes the canvas height from the LAST cmd2 (cmd2 does not
 * read +0xE0, no assert) => native 1620x1080 at y 220 = +848 340 B into the next buffer. INVARIANT: y != native only when the last cmd2
 * of the active row already used the h2 ratios.
 * Therefore y is written not in h2_canvas but in h2y_tick: when the row is currently inactive (other row / pause / LV stopped => its next
 * activation = cmd2 with the h2 ratios), or when the reinit path was seen after the ratios were written. Restore (h2_restore) does y FIRST.
 * A missed reinit = the image stays at the top (safe direction). 480p rows (1,2)/(1,3) unchanged. */
static const uint16_t h2_yn[H2_NROW] = { 0u, 48u, 24u, 36u };   /* native +0xE0 of rows (1,0..3) (eeko_main.bin dump, emulator calibration) */
static const uint16_t h2_yc[2] = { 220u, 228u };                 /* centered y (1,0)/(1,1) */
static volatile uint32_t h2y_set = 0, h2y_wait = 0;   /* written target placement / waiting for the gate */
/* === HDMI "Same as LCD": 1:1 like the LCD ===========================================================================
 * The HDMI canvas set follows the CROP of the LCD row (key +0x20 x0 / +0x24 y0 / +0x28 w / +0x2C h / +0x08 VIN, written by te2_geom).
 * Emulated with 0 asserts in 18 sets; calibration measured.
 *   24p 2.46: topology 0, H 1/1 (bypass) V 2/6 => 1920x755 @0,162 (h2 set: 1620x637 @150,220).
 *   crops (16:9, 2.39/2.35, 2.20, 2:1, UHD, 25p 2.46/16:9): topology 3 = inst1 -> WINDOW +0x58..+0x64 (= LCD crop x120/119, x0/w even)
 *     -> inst2 -> canvas = only the recorded columns, as on the LCD; H always <= 1 (H upscaling in inst2 is not possible)
 *     => canvas width = window width (sharp, 1:1 pixel develop).
 *   Topology 3 only with RAW video ON (the window is shared with NV12/H.264 OUT2 +0x60/+0x64); otherwise / unknown crop => h2 set
 *     (topology 0, the whole 2.46 frame).
 * PLACEMENT (the only memory hazard): every frame x + W_cmd2 <= 1920, y + H_cmd2 <= 1080 (EDMAC0 size from the LAST cmd2).
 *   1. when writing new ratios, IMMEDIATELY x <- min(x, 1920 - W), y <- min(y, 1080 - H) (valid for both the old and the new size);
 *   2. target (x, y) only once shamem C0F04010 == the set gate ((H-1)<<16 | 2W; measured "04010 27c0ca8" for the h2 set);
 *   3. restore: y native at once, x <- min(x, 300) at once (native 1620 @x<=300 fits), x 150 (1,0) only after the native gate 04370CA8. */
typedef struct { uint16_t kx0, ky0, kw, kh, kvin; uint8_t d0; uint16_t wx, wy, ww, wh; uint8_t hn, hd, vn, vd; uint16_t W, H, x, y; uint32_t gate; } h3s_t;
#define H3_N 8
static const h3s_t h3_t[H3_N][2] = {   /* [mode][row (1,0) / (1,1) INFO] */
    { {   0u,  0u, 1904u, 2266u, 2266u, 0u,   0u, 100u, 1920u, 1080u,   1u,   1u,  2u,   6u, 1920u, 755u,   0u, 162u, 0x02F20F00u },   /* 24p 2.46 */
      {   0u,  0u, 1904u, 2266u, 2266u, 0u,   0u, 100u, 1920u, 1080u,  11u,  16u, 11u,  48u, 1320u, 519u, 300u, 228u, 0x02060A50u } },
    { { 278u,  0u, 1360u, 2266u, 2266u, 3u, 280u,   0u, 1372u, 2266u,   1u,   1u, 39u, 116u, 1372u, 761u, 274u, 159u, 0x02F80AB8u },   /* 24p 16:9 */
      { 278u,  0u, 1360u, 2266u, 2266u, 3u, 280u,   0u, 1372u, 2266u,  51u,  53u, 21u,  65u, 1320u, 732u, 300u, 122u, 0x02DB0A50u } },
    { {  54u,  0u, 1808u, 2266u, 2266u, 3u,  54u,   0u, 1824u, 2266u,  33u,  34u, 15u,  46u, 1770u, 738u,  74u, 171u, 0x02E10DD4u },   /* 2.39 / 2.35 (width cap 1770) */
      {  54u,  0u, 1808u, 2266u, 2266u, 3u,  54u,   0u, 1824u, 2266u,  21u,  29u,  8u,  33u, 1320u, 549u, 300u, 213u, 0x02240A50u } },
    { { 102u,  0u, 1712u, 2266u, 2266u, 3u, 102u,   0u, 1728u, 2266u,   1u,   1u, 39u, 116u, 1728u, 761u,  96u, 159u, 0x02F80D80u },   /* 2.20 */
      { 102u,  0u, 1712u, 2266u, 2266u, 3u, 102u,   0u, 1728u, 2266u,  55u,  72u,  9u,  35u, 1320u, 582u, 300u, 197u, 0x02450A50u } },
    { { 182u,  0u, 1552u, 2266u, 2266u, 3u, 184u,   0u, 1566u, 2266u,   1u,   1u, 34u, 101u, 1566u, 762u, 176u, 159u, 0x02F90C3Cu },   /* 2:1 */
      { 182u,  0u, 1552u, 2266u, 2266u, 3u, 184u,   0u, 1566u, 2266u,  43u,  51u, 15u,  53u, 1320u, 641u, 300u, 167u, 0x02800A50u } },
    { { 318u, 84u, 1280u, 2160u, 2266u, 3u, 320u,  84u, 1292u, 2160u,   1u,   1u, 31u,  92u, 1292u, 727u, 314u, 176u, 0x02D60A18u },   /* UHD */
      { 318u, 84u, 1280u, 2160u, 2266u, 3u, 320u,  84u, 1292u, 2160u,   1u,   1u, 31u,  92u, 1292u, 727u, 314u, 124u, 0x02D60A18u } },
    { {  38u,  0u, 1832u, 2138u, 2138u, 3u,  38u,   0u, 1848u, 2138u,  91u,  95u, 19u,  59u, 1770u, 688u,  74u, 196u, 0x02AF0DD4u },   /* 25p 2.46 (25c) (width cap 1770) */
      {  38u,  0u, 1832u, 2138u, 2138u, 3u,  38u,   0u, 1848u, 2138u,   5u,   7u,  6u,  25u, 1320u, 513u, 300u, 231u, 0x02000A50u } },
    { { 294u,  0u, 1320u, 2138u, 2138u, 3u, 296u,   0u, 1332u, 2138u,   1u,   1u, 38u, 113u, 1332u, 718u, 294u, 181u, 0x02CD0A68u },   /* 25p 16:9 */
      { 294u,  0u, 1320u, 2138u, 2138u, 3u, 296u,   0u, 1332u, 2138u, 110u, 111u,  2u,   6u, 1320u, 712u, 300u, 132u, 0x02C70A50u } },
};
static const uint16_t h3_xn[2] = { 150u, 300u };   /* native x of rows (1,0)/(1,1) (dump) */
static volatile uint32_t h3_m[2] = { 0xFFu, 0xFFu }, h3_tx[2], h3_ty[2], h3_W[2], h3_H[2], h3_gate[2], h3_t3 = 0, h3_xpend = 0, h3_fb = 0, h3_noraw = 0;
static struct config_var *h3_rawv = 0;
static int h3_raw(void)   /* mlv_lite "raw.video.enabled" (persistent setting; not raw_lv_is_enabled, which is briefly 0 during an LV restart) */
{
    if (!h3_rawv) h3_rawv = module_get_config_var("raw.video.enabled");
    return (h3_rawv && h3_rawv->value) ? *h3_rawv->value : 0;
}
/* The topology-3 set (window +0x58..+0x64 shared with NV12/H.264 OUT2) is safe as long as Canon cannot start H.264 REC: RAW video ON,
 * or RAW was turned off by the player, which holds the REC/LV key (lvfix_raw_hold). Measured: playback with RAW OFF in LV - of 14 writing
 * EDMAC channels only ch4 (RAW) disappeared, no new channel => NV12 does not run in LV without REC; T3 with RAW ON runs for hours; NV12
 * reads the window only during H.264. Both the set selection and the placement rule use this one function. */
volatile uint32_t lvfix_raw_hold = 0;   /* exported (lvplay weak): 1 = RAW video turned off by the player, which holds the REC/LV key (Canon H.264 cannot start) */
static uint32_t h3_hold_n = 0;   /* h2_tick ticks in which T3 + RAW OFF was allowed only by the player exception (logged) */
static int h3_t3_ok(void) { return h3_raw() || (lvfix_raw_hold && !RECORDING); }
static inline void h3_clamp(uint32_t rw, uint32_t W, uint32_t H)   /* move the placement inside at once, valid for the new (and the old) size */
{
    const uint32_t x = MEM(rw + 0xDCu), y = MEM(rw + 0xE0u);
    if (W <= 1920u && x > 1920u - W) te2_w(rw + 0xDCu, 1920u - W);
    if (H <= 1080u && y > 1080u - H) te2_w(rw + 0xE0u, 1080u - H);
}
/* === HDMI "Fill width" (Crop mood -> HDMI preview, option 2, h4_on): 16:9 and all 1x3 crops edge to edge =============
 * Row (1,0) of the crop = inst1 V DOWNSCALE 640/d (first, rows 1904 px) + H UPSCALE 120/d (last) => inst1 output 1904*120/d (2021...2856)
 * -> topology 3 window (x0', y0', 1920, H) -> inst2 bypass 32/32, 2/2 -> canvas 1920xH @0,y. Canon's inst1 builder FUN_01e17758 orders
 * V->H for H upscaling and computes the V variant itself (inst2 FUN_01e17186 cannot mix). Emulated: 11 sets, 0 asserts, LCD/TFT bit-identical.
 * Do NOT downscale V in inst1: in the live path it has no effect (measured: 2.39/2.20/2:1 Fill "too zoomed, bottom missing" with the correct
 * gate/EDMAC0; inst1 V 637/1170 set and settled, crop scale 0.96 instead of 0.545; rows pass undecimated) => inst1 only H upscale, V bypass
 * 640/640, all vertical downscaling in inst2 (as for Same as LCD / 2.46). Canvases, gates and EDMAC0 as measured; cost: inst1 H processes
 * all VIN rows (2.39 4.58 ... UHD 6.47 Mpx/frame vs 4.35 for the base 1x3 preview).
 * Width: the window must end in the inst1 output <= 1888 (margin) => Fill = max width with the right crop edge at output <= 1888 (not 1920;
 * full width only by cropping the INPUT, see h8_t). The real limit is the canvas width ~1792 in topology 3 (see h8_t), not the inst1 output.
 * 24p 2.46 = topology 0 1920x755 (bypass written as 640/640, 32/32 for single-word transitions); (1,1) INFO = Same as LCD sets.
 * Fixed numerators: inst1 H 120 (native 120/119), inst1 V 640 (native 640/637). */
typedef struct { uint8_t d0; uint16_t i1hd, i1vd, wx, wy, ww, wh; uint8_t hn, hd, vn, vd; uint16_t W, H, x, y; uint32_t gate; } h4s_t;
static const h4s_t h4_t[H3_N] = {   /* [mode as h3_t] row (1,0) Fill width: the window ends in the inst1 output <= 1888 */
    { 0u, 119u, 640u,   0u, 100u, 1920u, 1080u, 32u, 32u,  2u,   6u, 1920u,  755u,   0u, 162u, 0x02F20F00u },   /* 24p 2.46 (topology 0, same geometry as h3_t) */
    { 3u, 105u, 640u, 318u,   0u, 1554u, 2266u, 32u, 32u, 19u,  50u, 1554u,  861u, 182u, 109u, 0x035C0C24u },   /* 24p 16:9: inst1 120/105, window 318..1872 */
    { 3u, 119u, 640u,  54u,   0u, 1824u, 2266u, 33u, 34u, 15u,  46u, 1770u,  738u,  74u, 171u, 0x02E10DD4u },   /* 2.39 / 2.35 = Same as LCD (window 54..1878, inst2 H 33/34 => 1770) */
    { 3u, 116u, 640u, 106u,   0u, 1770u, 2266u, 32u, 32u, 32u,  93u, 1770u,  779u,  74u, 150u, 0x030A0DD4u },   /* 2.20: 120/116, window 106..1876 */
    { 3u, 111u, 640u, 196u,   0u, 1678u, 2266u, 32u, 32u, 31u,  86u, 1678u,  816u, 120u, 132u, 0x032F0D1Cu },   /* 2:1: 120/111, window 196..1874 */
    { 3u, 102u, 640u, 374u,  84u, 1506u, 2160u, 32u, 32u, 20u,  51u, 1506u,  847u, 206u, 116u, 0x034E0BC4u },   /* UHD: 120/102, window 374..1880 x rows 84.. */
    { 3u, 119u, 640u,  38u,   0u, 1848u, 2138u, 91u, 95u, 19u,  59u, 1770u,  688u,  74u, 196u, 0x02AF0DD4u },   /* 25p 2.46 = Same as LCD (window 38..1886, inst2 H 91/95 => 1770) */
    { 3u, 103u, 640u, 342u,   0u, 1538u, 2138u, 32u, 32u, 19u,  49u, 1538u,  829u, 190u, 125u, 0x033C0C04u },   /* 25p 16:9: 120/103, window 342..1880 */
};
/* === HDMI Fill width SHARP edge to edge (16:9 like 3:2 on the LCD) by shifting the row INPUT =========================
 * The crop must start near 0 at the inst1 OUTPUT => shift the row input by s = x0 & ~15 px:
 * hook on FUN_00512c14 (PathDrvWrap EekoYuvToVramPath; only caller VRAM_StartVramPath FF3444CC, once per frame, measured 595x per run)
 * adds 2s B to r0 (param_1 = msg[0] = input address; EEKO msg 3 -> FUN_01e1827e -> FUN_01e02f24 -> the only per-frame difference C0F04808).
 * Only a REGISTER changes (not Canon memory) => ICU buffer state unchanged. The pitch stays 1904 => row r = columns s..1903 of row r
 * + 0..s-1 of row r+1 (the tail lies past the crop end); the read ends 2s B (<= 608) past the buffer end (read only).
 * Coherent set h8_t (Fill only, row (1,0); emulated 0 asserts, LCD 720x and TFT unchanged): LCD crop +0x20 = x0 - s, inst1 120/d,
 * window (x0-s)*120/d ending <= 1888, inst2 32/32 + V, canvas centered. Shift by GATE: hv8_add = 2s only when C0F04010 = gate of the
 * shifted set (EEKO runs with that set's te2), otherwise 0 (transition, Same as LCD, native, x5); a shift/te2 mismatch is only visual
 * (the input is only read). The hook is armed only with the HDMI row preparation (h2_prep => HDMI only, never LCD); nothing after the
 * power switch. Without the hook (install failed) Fill = h4_t (no shift).
 * Width cap: a "blinds" stripe on the right is caused by the CANVAS WIDTH, not by the shift (the hook shifts every frame, sub = seen):
 * topology 3 + non-integer inst2 V => valid canvas row ~1792 px (measured: c1744-1762 clean / c1824-1836 stripe in 3 sets, stripe from
 * 1794, 2.20 at 1770 clean, 2.39 at 1824 "teeth"; topology 0 2.46 at 1920 clean).
 * => ALL topology-3 sets (h3_t / h4_t / h8_t) are <= 1770 wide (emulated 0 asserts, LCD/TFT unchanged): shift only for 16:9 / 2:1 / UHD /
 * 25p 16:9; 2.39 and 25p 2.46 (crop > 1770 at 1:1) use inst2 H downscale 33/34 and 91/95 (native mechanism, Canon HDMI 27/32);
 * 2.20 = h4_t 1770 (measured). */
static const h4s_t h8_t[H3_N] = {   /* [mode as h3_t] row (1,0) Fill width with input shift; width cap 1770;
                                    * height <= 920: canvas in y 80..1000 between the ML bars (HDMI 12..75 / 1004..1067), so it does not cover ML overlays */
    { 0u, 119u, 640u,   0u, 100u, 1920u, 1080u, 32u, 32u,  2u,   6u, 1920u,  755u,   0u, 162u, 0x02F20F00u },   /* 24p 2.46: no shift (h8_sh 0) */
    { 3u,  99u, 640u,   6u,   0u, 1650u, 2266u, 32u, 32u, 23u,  57u, 1650u,  914u, 134u,  83u, 0x03910CE4u },   /* 16:9: s 272 (544 B), LCD crop 6 (height <= 920) */
    { 0u,   0u,   0u,   0u,   0u,    0u,    0u,  0u,  0u,  0u,   0u,    0u,    0u,   0u,   0u, 0u },            /* 2.39/2.35: no shift => h4_t (inst2 H cap) */
    { 0u,   0u,   0u,   0u,   0u,    0u,    0u,  0u,  0u,  0u,   0u,    0u,    0u,   0u,   0u, 0u },            /* 2.20: h4_t 1770 (measured clean) = same width => no shift */
    { 3u, 106u, 640u,   6u,   0u, 1758u, 2266u, 32u, 32u, 20u,  53u, 1758u,  855u,  80u, 112u, 0x03560DBCu },   /* 2:1: s 176 (352 B), LCD crop 6 */
    { 3u,  94u, 640u,  18u,  84u, 1634u, 2160u, 32u, 32u, 20u,  47u, 1634u,  919u, 142u,  80u, 0x03960CC4u },   /* UHD: s 304 (608 B), LCD crop 14 (height <= 920) */
    { 0u,   0u,   0u,   0u,   0u,    0u,    0u,  0u,  0u,  0u,   0u,    0u,    0u,   0u,   0u, 0u },            /* 25p 2.46: no shift => h4_t (inst2 H cap) */
    { 3u,  93u, 640u,   8u,   0u, 1702u, 2138u, 32u, 32u, 79u, 184u, 1702u,  917u, 108u,  81u, 0x03940D4Cu },   /* 25p 16:9: s 288 (576 B), LCD crop 6 (height <= 920) */
};
static const uint16_t h8_sh[H3_N] = { 0u, 272u, 0u, 0u, 176u, 304u, 0u, 288u };   /* shift only where it adds width (2.39/2.20/25p 2.46 = h4_t) */   /* s = x0 & ~15 (px; input shift 2s B, 32 B alignment) */
#define HV8_ADDR 0xFF512C14u   /* FUN_00512c14: push {r0-fp,lr} (ROM1.BIN); I-cache idx 0x400, not shared with any other ROM patch */
#define HV8_ORIG 0xE92D4FFFu
#define H8B_US 40000u   /* time budget of the band per rl_task tick (us). Smaller budgets stretch the repaint: 2000 => ~5 s, 6000 => 1.0-3.0 s (30-100 MB/s)
                         * with the stale image flickering in bands of different buffers, 20000 => ~0.3-0.8 s, still seen as 1-2 s of flicker after
                         * returning from the trash dialog (repaint + LV restart) => 40 ms. rl_task prio 0x1f, only after a set change, not during REC. */
static volatile int hv8_ret = -99;   /* patch_hook_function result (-99 not tried, -97 after the power switch) */
static volatile uint32_t hv8_add = 0, hv8_seen = 0, hv8_sub = 0, hv8_rej = 0, hv8_pre = 0, hv8_post = 0, hv8_a0 = 0, hv8_a1 = 0, hv8_chg = 0;
static volatile uint32_t hv8_x0w = 0, hv8_x0l = 0, hv8_m = 0xFFu;   /* shifted crop (1,0) +0x20 written by us and its logical key; shift set (gate) */
static volatile uint32_t h2_set_t = 0;   /* time of the last set selection (h2_canvas), for the "set change -> done" timing in the log */
static void hv8_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* per frame, in the VRAM path task: RAM only, no MMIO, no waiting (never block a Canon task) */
{
    (void)stack; (void)pc;
    const uint32_t a = regs[0], add = hv8_add, p = a & ~0x40000000u;
    hv8_seen++; hv8_pre = a;
    if (a != hv8_a0 && a != hv8_a1) { hv8_a1 = hv8_a0; hv8_a0 = a; }   /* last 2 distinct inputs (develop A/B), recon */
    if (add) {
        if (lv && !lv_paused && !(a & 0x1Fu) && p >= 0x01000000u && p < 0x1F000000u) { regs[0] = a + add; hv8_sub++; }
        else hv8_rej++;
    }
    hv8_post = regs[0];
}
static void hv8_ensure(void)   /* h2_prep (ctl_task) and hv8_tick (rl_task): hook once per session, only with HDMI (HPD / lvfix_ext / hdmi_code); without it Fill = h4_t */
{
    if (hv8_ret != -99) return;
    if (fx_pwr_ev) { hv8_ret = -97; return; }   /* nothing after the power switch */
    if (!(hp_phys() & 0x10u) && !(lvfix_ext & 1u) && hdmi_code < 5) return;   /* LCD: never (the HDMI rows are prepared even without HDMI) */
    if (RECORDING) return;
    {   const int o = cli(); const int busy = hv8_ret != -99; if (!busy) hv8_ret = -98; sei(o); if (busy) return; }   /* ctl_task x rl_task: only one of them installs */
    hv8_ret = patch_hook_function(HV8_ADDR, HV8_ORIG, &hv8_hook, "lvfix: HDMI Fill input offset");
}
static int hv8_use(uint32_t m)   /* shifted set for mode m (h2_canvas): the hook is installed and the mode has a shift. HDMI 1080 goes through FUN_00512c14 EVERY
                                  * frame from the start (seen 24.0/s also in 2.46, sub = seen with a shifted set) => no "already called" condition: it kept
                                  * the unshifted Fill set at startup until the first switch (the hook is installed only in h2_prep) */
{
    return hv8_ret == 0 && m < H3_N && h8_sh[m];
}
static volatile uint32_t h4_on = 0, h4_m = 0xFFu, h4_fb = 0;   /* Fill option captured in h2_tick together with h2_on; set (1,0); fallback without a set */
static volatile uint32_t h4_req = 0, h4_live = 0;   /* requested Fill option (h2_tick) / number of live switches Same as LCD <-> Fill width (ctl_apply) */
/* Fill-width write transaction: SAFE WRITE ORDER. te2 = 32-bit words (n and d separately) and cmd2 can arrive between any two writes
 * => every PREFIX must give a coherent path. Greedy: in each step write the first word (in h4w_off order) after which the state is safe
 * by the model of the EEKO builder (FUN_01e17758/17186/05b70/05c90/05b52); if none is safe, the least bad one (soft/hard counters in the log).
 * Emulated: 62/62 transitions, all prefixes. */
#define H4W_N 14u
enum { W_I2VN, W_I2VD, W_I2HN, W_I2HD, W_I1HD, W_I1HN, W_I1VN, W_I1VD, W_VIN, W_D0, W_WX, W_WW, W_WY, W_WH };
static const uint8_t h4w_off[H4W_N] = { 0x50u, 0x54u, 0x48u, 0x4Cu, 0x14u, 0x10u, 0x18u, 0x1Cu, 0x08u, 0xD0u, 0x58u, 0x60u, 0x5Cu, 0x64u };
static volatile uint32_t h4tx_n = 0, h4tx_w = 0, h4tx_soft = 0, h4tx_hard = 0;
static uint32_t h4_rs(uint32_t n, uint32_t d, uint32_t x, uint32_t *sev)   /* LESRSZ output (n/d, input x) as the builder computes it; traps: numerator 1 / > 0x400 */
{
    if (!d) d = 1u;
    if (n == d) return x;
    if (n > 0x400u) { *sev = 2u; return x; }   /* FUN_01e05b52: 0x400/n = 0 => endless loop in cmd2 */
    if (n < 2u && *sev < 1u) *sev = 1u;        /* numerator 1 => normalization +8 = 0 */
    return x * n / d;
}
static uint32_t h4_sev(const uint32_t *v, uint32_t w0, uint32_t x, uint32_t y)   /* 0 safe; 1 soft (numerator 1, row wrap, inst1 H not upscaling); 2 hard */
{
    uint32_t s = 0u;
    const uint32_t W1 = h4_rs(v[W_I1HN], v[W_I1HD], w0, &s), H1 = h4_rs(v[W_I1VN], v[W_I1VD], v[W_VIN], &s);
    if (!W1 || !H1 || W1 > 4096u || H1 > 4096u) return 2u;
    if (v[W_I1HD] >= v[W_I1HN] && s < 1u) s = 1u;   /* the per-frame inst1 order (FUN_01e188b8) would flip */
    uint32_t iw = W1, ih = H1;
    if (v[W_D0] == 3u) {   /* the window must lie inside the inst1 output */
        if (!v[W_WW] || !v[W_WH] || v[W_WX] + v[W_WW] > W1 || v[W_WY] + v[W_WH] > H1) return 2u;
        iw = v[W_WW]; ih = v[W_WH];
    } else if (v[W_D0] != 0u) return 2u;
    if (v[W_I2HN] > v[W_I2HD] || v[W_I2VN] > v[W_I2VD]) return 2u;   /* inst2 upscale = mixed direction / mux 0x1C */
    const uint32_t Wc = h4_rs(v[W_I2HN], v[W_I2HD], iw, &s), Hc = h4_rs(v[W_I2VN], v[W_I2VD], ih, &s);
    if (!Wc || !Hc || Wc > 4096u || Hc > 4096u) return 2u;   /* 0 rows => EDMAC height -1 */
    if ((y + Hc - 1u) * 3840u + 2u * (x + Wc) > 4147200u) return 2u;   /* EDMAC0 end beyond the 1920x1080 frame */
    if (x + Wc > 1920u && s < 1u) s = 1u;
    return s;
}
static void h4_cur(uint32_t rw, uint32_t *v) { for (uint32_t i = 0; i < H4W_N; i++) v[i] = MEM(rw + h4w_off[i]); }
static void h4_tx(uint32_t rw, const uint32_t *t)   /* write the target words t[] in a safe order; placement (+0xDC/+0xE0) was already adjusted by h3_clamp */
{
    uint32_t v[H4W_N], left = 0u;
    const uint32_t w0 = MEM(rw + 0x00u), x = MEM(rw + 0xDCu), y = MEM(rw + 0xE0u);
    h4_cur(rw, v);
    for (uint32_t i = 0; i < H4W_N; i++) if (v[i] != t[i]) left |= 1u << i;
    h4tx_n++;
    while (left) {
        uint32_t pick = 0u, best = 3u;
        for (uint32_t i = 0; i < H4W_N; i++) {
            if (!(left & (1u << i))) continue;
            const uint32_t o = v[i];
            v[i] = t[i];
            const uint32_t sv = h4_sev(v, w0, x, y);
            v[i] = o;
            if (sv < best) { best = sv; pick = i; if (!sv) break; }
        }
        v[pick] = t[pick]; te2_w(rw + h4w_off[pick], t[pick]); left &= ~(1u << pick); h4tx_w++;
        if (best == 1u) h4tx_soft++; else if (best >= 2u) h4tx_hard++;
    }
}
static void h4_tx2(uint32_t rw, const uint32_t *t)   /* topology 0 -> 3: first D0 3 with window = the whole inst1 output, then the target */
{
    if (MEM(rw + 0xD0u) == 0u && t[W_D0] == 3u) {
        uint32_t m[H4W_N], s = 0u;
        h4_cur(rw, m);
        m[W_D0] = 3u; m[W_WX] = 0u; m[W_WY] = 0u;
        m[W_WW] = h4_rs(m[W_I1HN], m[W_I1HD], MEM(rw + 0x00u), &s); m[W_WH] = h4_rs(m[W_I1VN], m[W_I1VD], m[W_VIN], &s);
        h4_tx(rw, m);
    }
    h4_tx(rw, t);
}
/* end of the Fill-width write transaction */
static volatile uint32_t h2_n = 0, h2_seen = 0, h2_sub = 0, h2_miss = 0, h2_rb = 0, h2_fb = 0, h2_set = 0, h2_rest = 0;
static void h2_canvas(uint32_t rw)   /* te2_geom and partial restores: canvas ratios of the HDMI rows from the current LCD branch fields (only fields read by cmd2) */
{
    uint32_t k = 0; while (k < h2_n && h2_rw[k] != rw) k++;
    if (k >= h2_n) return;   /* LCD row (1,4) / x5 / no HDMI row */
    const uint32_t j = ((rw & ~0x40000000u) - TE2R_BASE - TE2_LCD_I * 0x488u) / 0xE8u;
    uint32_t hn = 1u, hd = 4u, vn = 1u, vd = 8u;   /* fallback: small safe canvas (<= 480 x VIN/8) */
    if (j < 2u) { hn = h2_t0[j][0]; hd = h2_t0[j][1]; vn = h2_t0[j][2]; vd = h2_t0[j][3]; }
    else {
        const uint32_t a = MEM(rw + 0x30u), b = MEM(rw + 0x34u), c = MEM(rw + 0x40u), d = MEM(rw + 0x44u);
        int hit = 0;
        for (int i = 0; i < 4 && !hit; i++)
            if (a == h2_t1[i][0] && b == h2_t1[i][1] && c == h2_t1[i][2] && d == h2_t1[i][3]) { hn = h2_t1[i][4]; hd = h2_t1[i][5]; vn = h2_t1[i][6]; vd = h2_t1[i][7]; hit = 1; }
        if (!hit) h2_fb++;
    }
    if (j < 2u) {   /* set by LCD crop (table h3_t), otherwise the h2 set (topology 0, whole 2.46) */
        uint32_t kx = MEM(rw + 0x20u);
        if (j == 0u && hv8_x0w && kx == hv8_x0w) kx = hv8_x0l;   /* LCD crop (1,0) shifted by us => logical key (te2_geom writes the logical one and clears hv8_x0w) */
        const uint32_t ky = MEM(rw + 0x24u), kw = MEM(rw + 0x28u), kh = MEM(rw + 0x2Cu), kv = MEM(rw + 0x08u);
        uint32_t sh = 0u;   /* input shift of the set (px), 0 = none */
        int m = -1;
        for (int q = 0; q < H3_N && m < 0; q++) { const h3s_t *t = &h3_t[q][j];
            if (t->kx0 == kx && t->ky0 == ky && t->kw == kw && t->kh == kh && t->kvin == kv && (!t->d0 || h3_t3_ok())) m = q; }   /* also with the player exception */
        if (m < 0 && kv && (kx || ky || kw != 1904u)) h3_fb++;   /* crop without a set (or RAW OFF) => h2 set */
        uint32_t W, H, x, y, d0 = 0u, gate;
        const uint32_t ow[4] = { 0u, 100u, 1920u, 1080u };   /* native window (shared with NV12) */
        const uint32_t *wv = ow;
        uint32_t tw[4];
        if (m >= 0) { const h3s_t *t = &h3_t[m][j];
            hn = t->hn; hd = t->hd; vn = t->vn; vd = t->vd; W = t->W; H = t->H; x = t->x; y = t->y; d0 = t->d0; gate = t->gate;
            if (d0 == 3u) { tw[0] = t->wx; tw[1] = t->wy; tw[2] = t->ww; tw[3] = t->wh; wv = tw; } }
        else { W = j ? 1320u : 1620u; H = kv * vn / vd; x = h3_xn[j]; y = h2_yc[j]; gate = ((H - 1u) << 16) | (2u * W); }
        uint32_t tv[H4W_N]; h4_cur(rw, tv);   /* target words; inst1/VIN unchanged */
        if (j == 0u && h4_on) {   /* Fill width: row (1,0) from h4_t; fallback = inst1 120/119 x 640/640 (top 0 must not take the 2688 px inst1 output) */
            tv[W_I1HN] = 120u; tv[W_I1HD] = 119u; tv[W_I1VN] = 640u; tv[W_I1VD] = 640u;
            if (m >= 0) { const int u = hv8_use((uint32_t)m); const h4s_t *f = u ? &h8_t[m] : &h4_t[m];   /* shifted set (hv8 switch + hook) */
                if (u) sh = h8_sh[m];
                d0 = f->d0; tw[0] = f->wx; tw[1] = f->wy; tw[2] = f->ww; tw[3] = f->wh; wv = tw; hn = f->hn; hd = f->hd; vn = f->vn; vd = f->vd;
                W = f->W; H = f->H; x = f->x; y = f->y; gate = f->gate; tv[W_I1HD] = f->i1hd; tv[W_I1VD] = f->i1vd; }
            else { wv = ow; h4_fb++; }
            h4_m = m >= 0 ? (uint32_t)m : 0xFFu;
        }
        tv[W_D0] = d0; tv[W_WX] = wv[0]; tv[W_WY] = wv[1]; tv[W_WW] = wv[2]; tv[W_WH] = wv[3];
        tv[W_I2HN] = hn; tv[W_I2HD] = hd; tv[W_I2VN] = vn; tv[W_I2VD] = vd;
        if (j == 0u) {   /* LCD crop (1,0) = logical x0 - shift (LCD/TFT branch only: x0 + w <= 1904 for both values => any write order is safe, emulated) */
            const uint32_t want = kx >= sh ? kx - sh : kx;
            if ((uint32_t)MEM(rw + 0x20u) != want) te2_w(rw + 0x20u, want);
            hv8_x0w = sh ? want : 0u; hv8_x0l = kx; 
        }
        h3_clamp(rw, W, H);
        h4_tx2(rw, tv);       /* safe order (D0 first, then window, inst2 word by word) */
        h3_m[j] = m >= 0 ? (uint32_t)m : 0xFFu; h3_tx[j] = x; h3_ty[j] = y; h3_W[j] = W; h3_H[j] = H; h3_gate[j] = gate;
        if (d0 == 3u) h3_t3 = 1;
    } else { te2_w(rw + 0x48u, hn); te2_w(rw + 0x4Cu, hd); te2_w(rw + 0x50u, vn); te2_w(rw + 0x54u, vd); }   /* 480p (1,2)/(1,3) */
    h2_post[k] = (hn << 24) | (hd << 16) | (vn << 8) | vd; h2_set++; h2_set_t = (uint32_t)get_ms_clock();
}
static void h2_fix(void) { for (uint32_t k = 0; k < h2_n; k++) h2_canvas(h2_rw[k]); }   /* after a partial restore of the LCD fields (fx40 restore, safety net) */
/* Switch Same as LCD <-> Fill width at runtime, without a restart. Both options use the same rows (1,0)/(1,1); they differ only in
 * the target set of (1,0) and in the "family bypass" (Same as LCD: inst1 V 1/1, inst2 H 1/1; Fill: 640/640, 32/32). Changing the
 * family changes two word pairs => only through the intermediate "2.46 current option" state (top 0, native window, inst1 H 120/119,
 * inst2 V 2/6), whose intermediate state with numerator 1 gives a 1-row / 60 px canvas (memory safe, emulated).
 * The same park is used before a VIN change (24p <-> 25p). Run by ctl_task (ctl_apply); EEKO takes the set over at cmd2
 * (crop_rec bounce after the menu closes). */
static uint32_t h2_row_j(uint32_t rw) { return ((rw & ~0x40000000u) - TE2R_BASE - TE2_LCD_I * 0x488u) / 0xE8u; }
static void h4_park(uint32_t rw, uint32_t j)
{
    uint32_t t[H4W_N];
    const int fl = (j == 0u && h4_on);
    const uint32_t hn = fl ? h4_t[0].hn : h3_t[0][j].hn, hd = fl ? h4_t[0].hd : h3_t[0][j].hd, vn = fl ? h4_t[0].vn : h3_t[0][j].vn, vd = fl ? h4_t[0].vd : h3_t[0][j].vd;
    h4_cur(rw, t);
    t[W_D0] = 0u; t[W_WX] = 0u; t[W_WY] = 100u; t[W_WW] = 1920u; t[W_WH] = 1080u; t[W_I1HN] = 120u; t[W_I1HD] = 119u;
    t[W_I1VN] = t[W_I1VD] = fl ? 640u : 1u;
    t[W_I2HN] = hn; t[W_I2HD] = hd; t[W_I2VN] = vn; t[W_I2VD] = vd;
    h3_gate[j] = 0xFFFFFFFFu;   /* h2y_tick: target invalid until h2_canvas rewrites it */
    h3_clamp(rw, fl ? h4_t[0].W : h3_t[0][j].W, fl ? h4_t[0].H : h3_t[0][j].H);
    h4_tx(rw, t);
}
static void h4_switch(void)   /* Same as LCD <-> Fill width at runtime (row (1,0); row (1,1) INFO keeps the same set in both options) */
{
    const uint32_t f = h4_req;
    for (uint32_t k = 0; k < h2_n; k++) {
        const uint32_t rw = h2_rw[k];
        if (h2_row_j(rw) != 0u) continue;
        h4_park(rw, 0u);   /* 1. 2.46 state of the current option */
        uint32_t t[H4W_N];
        h4_cur(rw, t);
        t[W_I1VN] = t[W_I1VD] = f ? 640u : 1u; t[W_I2HN] = t[W_I2HD] = f ? 32u : 1u;   /* 2. bypass of the new option */
        h4_tx(rw, t);
    }
    h4_on = f; if (!f) h4_m = 0xFFu;
    h4_live++;
    for (uint32_t k = 0; k < h2_n; k++) if (h2_row_j(h2_rw[k]) == 0u) h2_canvas(h2_rw[k]);   /* 3. target set of the new option */
}
/* fx40_te2_restore used to write inst1 120/119 x 1/1 and native D0 directly into the HDMI rows: in Fill (inst2 bypass) that gives
 * an intermediate state top 0 with a 1920x2266 canvas (overflow when it coincides with cmd2; measured on a 2.39 -> 2.20 Fill switch).
 * So HDMI rows (1,0)/(1,1) go to park first and inst1/D0 are not overwritten directly; h2_fix sets them after the LCD fields
 * (transaction to the fallback / set). Returns 1 = HDMI row handled. */
static int h4_fx40_row(uint32_t rw)
{
    uint32_t k = 0; while (k < h2_n && h2_rw[k] != rw) k++;
    if (k >= h2_n || h2_row_j(rw) >= 2u) return 0;
    h4_park(rw, h2_row_j(rw));
    return 1;
}
static void h4_native(uint32_t rw, uint32_t k)   /* target = native row words from te2s (saved in h2_prep) + canvas ratios h2_sv */
{
    uint32_t i = 0; while (i < te2s_n && te2s_rw[i] != rw) i++;
    if (i >= te2s_n) { for (int q = 0; q < 4; q++) te2_w(rw + 0x48u + 4u * (uint32_t)q, h2_sv[k][q]); return; }   /* no saved row: restore only the canvas ratios */
    uint32_t t[H4W_N];
    h4_cur(rw, t);
    for (uint32_t q = 0; q < TE2S_N; q++) for (uint32_t w = 0; w < H4W_N; w++) if (te2s_off[q] == h4w_off[w]) t[w] = te2s_w[i][q];
    t[W_I2HN] = h2_sv[k][0]; t[W_I2HD] = h2_sv[k][1]; t[W_I2VN] = h2_sv[k][2]; t[W_I2VD] = h2_sv[k][3];
    h4_tx(rw, t);
}
static void h2_restore(void)   /* full restores (LV fix OFF, native, power switch with fx_pwr_restore): canvas ratios back (te2s restores the other fields) */
{
    for (uint32_t k = 0; k < h2_n; k++) {
        const uint32_t j = ((h2_rw[k] & ~0x40000000u) - TE2R_BASE - TE2_LCD_I * 0x488u) / 0xE8u;
        if (j < H2_NROW) te2_w(h2_rw[k] + 0xE0u, h2_yn[j]);   /* placement FIRST (never native ratios with a shifted y) */
        if (j < 2u && MEM(h2_rw[k] + 0xDCu) > 300u) te2_w(h2_rw[k] + 0xDCu, 300u);   /* x <= 300 right away (native 1620 / 1320 fits) */
        if (j == 0u && MEM(h2_rw[k] + 0xDCu) != h3_xn[0]) h3_xpend = 1;   /* x 150 only after the native gate (h2y_tick) */
        if (j < 2u) h4_native(h2_rw[k], k);   /* canvas, window, inst1, VIN back in a safe order (te2s then writes the same values) */
        else for (int i = 0; i < 4; i++) te2_w(h2_rw[k] + 0x48u + 4u * (uint32_t)i, h2_sv[k][i]);
    }
    if (h2_n) { h2_n = 0; h2_rest++; }
    h3_m[0] = h3_m[1] = 0xFFu; h3_t3 = 0; h4_m = 0xFFu;
    hv8_x0w = 0u;   /* te2s restores crop +0x20 (native); the input shift follows the gate (hv8_tick) => 0 once EEKO no longer runs with the shifted set */
}
/* Canon LCD crop also in x1. EEKO FUN_01e17666 calls the crop (block C0F11928.., source 0x15) only for mi1 5/6 (x5/x10):
 * 0x01E176B6 `cmp r5,#5; beq crop; cmp r5,#6; bne nocrop`. Patch word 0x01E176B8 0x2D06D001 -> 0x2D01D201 (`bcs crop; cmp r5,#1`)
 * => crop for mi1 >= 5 (unchanged) and mi1 == 1. Verified in eeko_main.bin; written via MEM + sync_caches.
 * A crop over the whole image (0,0,+0x00,+0x08) leaves the image unchanged, only the LCD source 110C0 goes 6 -> 0x15.
 * ALWAYS undo the patch before te2 is restored (native x1 with a 0x0 crop = broken LCD). */
/* Frame start FUN_01e188b8 zeroes +0x2C (started blocks) and calls the LCD branch (+0x18 => FUN_01e187f6, topology +0xCC)
 * and the canvas (+0x1C => FUN_01e186ac, topology +0xD0). Canon x10 (crop path): +0xD0 = 0 => the canvas starts the CROP
 * (FUN_01e0617e) and inst2 (FUN_01e1866a). x1 FIRE: +0xD0 = 3 => the canvas starts only block 0x20 (FUN_01e060ec).
 * +0xD0 is the only field in the x1/x10 dump comparison that selects the crop path (+0x04/+0x0C/+0xE4 are HDMI branches only)
 * => optional x1 rows +0xD0 = 0 as in Canon x10. Crop source = Canon 0x10 (source patch FX8_SRC off). */
#define FX17_D0 0   /* 0 = canvas topology stays native; 1 = +0xD0 = 0 as in Canon x10 */
#define FX19_I1 0   /* 0 = inst1 stays active: in x1 the canvas takes its input from inst1 (topology 3, block 0x20); with inst1 bypassed it got no data */
#define FX8_SRC 0   /* 0 = Canon crop source 0x10 (= input EDMAC, not inst2); 1 = source 6 (inst1 H output) */
#define EEKO_CROP_A (0x01E176B8u | 0x40000000u)   /* uncached alias */
#define EEKO_CROP_ORG 0x2D06D001u
#define EEKO_CROP_NEW 0x2D01D201u
/* Optional source patch (FX8_SRC): with the crop patch the EEKO mask stayed at 8 (ch5 not finished) even with a full-image crop,
 * so the source of the crop branch was suspected: 0x01E176BE `movs r0,#16` (source 0x10); the normal x1 path takes source 6/7
 * (inst1 H, 0x01E176E6/EA; +0x14 119 < +0x10 120 => 6) => word 0x01E176BC 0x2010D108 -> 0x2006D108 (`movs r0,#6`).
 * It applies to x5/x10 too => outside x1 the patch is removed at once (fx8_step). */
#define EEKO_SRC_A (0x01E176BCu | 0x40000000u)   /* uncached alias */
#define EEKO_SRC_ORG  0x2010D108u
#define EEKO_SRC_NEW  0x2006D108u
static volatile int eeko_crop_on = 0, fx8_off = 0; static volatile uint32_t eeko_crop_was = 0, eeko_crop_n = 0, eeko_src_was = 0;
static volatile uint32_t c169_own = 0;   /* 1 = the EEKO patch was enabled by c169_tick (3x3 16:9) => the FIRE paths (off_tick, native_tick, fx8 safety net) leave it alone */
/* LCD geometry by aspect ratio (derived: develop column = RAW - 154, desqueeze 3:1). 16:9 (crop_rec ratio 3) crops the recorded
 *   1360 columns at x0 278 (see te2_geom); other ratios crop the whole input and scale H/V by the descriptor desqueeze (714x283).
 *   Never use H fraction 1/1: it bypasses the whole block incl. V. */
extern int __attribute__((weak)) crop_rec_ratio(void);
#define FX7_X0 278u   /* = recorded RAW x 432 - 154; aligning to 288 (multiple of 32) did not help a stalled LCD, so alignment is not the cause */
/* 16:9 preview shows exactly the recorded 1360 columns over the full width (by design: no unrecorded area in the preview).
 * The older crop 1440 (H /2 x 1/1, V /2 x 1/3 => 720x377) showed +-20 px that are not recorded. Constraints:
 * H /1 x 9/17 + V /2 => the V decimator has a 1024 px line limit => bar from x=542; H /2 x 18/17 (upscale) => diagonal 720.74 px/row.
 * For wide crops (x5 1152, 720p 1280) Canon turns the decimators OFF (H /1 + V /1) and scales by the fraction only => no 1024 limit.
 * => crop 278/1360, +0x30 0, +0x34 0, H 9/17 (1360 -> 720), V 3/17 (2266 -> 399). Risk: V fraction 0.176 is below the lowest
 * measured working 0.25; if the LCD stalls, the fx8 safety net restores it. Expected registers: C0F11588 1 -> 0,
 * 11590 -> 0x08D9054F, 11308 -> 0x00550311, 11314 -> 0x08D902CF. Switch fit169 (applied after an LV restart). */
static CONFIG_INT("lvfix.fit169", fit169, 1);
static CONFIG_INT("lvfix.eekocrop", eekocrop_cfg, 1);   /* 0 = do not patch the Canon LCD path (EEKO); A/B switch for the card LED hang after power off */
#define FX7_SCALE 1   /* 1 = 16:9 crop + scaling to 720x399; 0 = crop only, scaling as for the other ratios */
static volatile int te2_geo = -2;   /* ratio for which the te2 rows are written */
/* 1x3 record crops with a real preview crop. Crop mood 1x3 24p crops inside the 5.7K readout; crop_rec_ratio is the geometry key:
 * 1 2.39 / 2 2.35 (1808 @ RAW 208, readout 0x093A011B), 4 2.20 (1712 @ 256), 5 2:1 (1552 @ 336), 6 UHD (1280 x 2160 @ 472,120;
 * readout 0x0962011B). The LCD shows only the recorded columns (and rows for UHD): te2 (1,4) crop x0/y0/w/h (develop column =
 * RAW - 154, measured), desqueeze x3 (V scale = H / 3). Structure "B" (/2 H and V + fraction to 720 px) = native FIRE 2.46
 * (measured): H decimator output w/2 <= 1024, H fraction >= 0.76, V >= 0.25. UHD "A" (/1 + fraction) = the 16:9 scheme (measured;
 * 1280 < 1360, V 3/16 > 3/17), y0 84 = RAW 121 - 37 (develop row = RAW - 37 as in 3x3, measured; 08184 = SSLT + 37).
 * Emulated, 0 cmd2 asserts: LCD 720x300 (2.39/2.35), 720x317 (2.20), 720x350 (2:1), 720x405 (UHD).
 * 24p only (lm_1x3_24, DEV 2266); 1x3 25p has no crops (p25_cap). */
struct c13x { uint16_t x0, y0, w, h, hdec, hn, hd, vdec, vn, vd; };   /* h 0 = whole input (+0x2C = VIN); hdec/vdec = te2 +0x30/+0x34 (1 = /2, 0 = /1) */
static const struct c13x c13x_t[7] = {
    [1] = {  54u,  0u, 1808u,    0u, 1u, 90u, 113u, 1u, 30u, 113u },   /* 5.4K 2.39 1808x2268 */
    [2] = {  54u,  0u, 1808u,    0u, 1u, 90u, 113u, 1u, 30u, 113u },   /* 5.4K 2.35 1808x2300 (record height > DEV 2266 => LCD as 2.39) */
    [4] = { 102u,  0u, 1712u,    0u, 1u, 90u, 107u, 1u, 30u, 107u },   /* 5.1K 2.20 1712x2334 */
    [5] = { 182u,  0u, 1552u,    0u, 1u, 90u,  97u, 1u, 30u,  97u },   /* 4.7K 2:1 1552x2328 */
    [6] = { 318u, 84u, 1280u, 2160u, 0u,  9u,  16u, 0u,  3u,  16u },   /* UHD 1280x2160 */
};
static const struct c13x *c13x_of(const struct lvfix_mode *m, int r) { return (m == &lm_1x3_24 && r > 0 && r < 7 && c13x_t[r].w) ? &c13x_t[r] : 0; }
static uint32_t te2_lcd_h(const struct lvfix_mode *m, int r)   /* LCD height for 16:9, 2.46 with crop and the 1x3 record crops; 0 = from the desqueeze */
{
    if (r == 3 && FX7_SCALE) return fit169 ? m->dev_v * m->c169_vn / m->c169_vd : m->dev_v / 2u / 3u;
    if (r == 0 && m->c246_w) return m->dev_v / 2u * m->c246_vn / m->c246_vd;
    {   const struct c13x *c = c13x_of(m, r);
        if (c) { const uint32_t h = c->h ? c->h : m->dev_v; return (c->vdec ? h / 2u : h) * c->vn / c->vd; } }
    return 0u;
}
static uint32_t te2_lcd169(int r) { return te2_lcd_h(lm_te2, r); }
static uint32_t lcd_h_run(void) { return te2_lcd_h(LM, te2_geo); }
static int fx7_ratio(void) { return &crop_rec_ratio ? crop_rec_ratio() : 0; }
static void te2_geom(uint32_t rw, int r)
{
    if (FX17_D0) te2_w(rw + 0xD0u, 0u);   /* canvas topology as Canon x10 */
    /* FUN_01e17758 + M0 shadow: te2 +0x10/+0x14 (H) and +0x18/+0x1C (V) configure inst1; inst1 input = source 0x10 = input EDMAC.
     * Canon crop modes x5/x10: +0x10..+0x1C = 0 => 11508 and 11548 = 0x80000000 (inst1 bypass), the crop takes source 0x10 directly.
     * x1 FIRE: 11508 = 0x2001 (inst1 H active) => with the crop that is a combination Canon never uses => optional inst1 bypass
     * as in x5/x10 (FX19_I1). */
    if (FX19_I1) { te2_w(rw + 0x10u, 0u); te2_w(rw + 0x14u, 0u); te2_w(rw + 0x18u, 0u); te2_w(rw + 0x1Cu, 0u); }
    if (r == 3 && FX7_SCALE && fit169) {   /* 1360 => 720x399, no decimators (as Canon x5/720p); 25p: from the mode descriptor (1320 => 720x388, emulated) */
        const struct lvfix_mode *m = lm_te2;
        te2_w(rw + 0x20u, m->c169_x0); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, m->c169_w); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        te2_w(rw + 0x30u, 0u); te2_w(rw + 0x38u, m->c169_hn); te2_w(rw + 0x3Cu, m->c169_hd);
        te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, m->c169_vn); te2_w(rw + 0x44u, m->c169_vd);
    } else if (r == 3 && FX7_SCALE) {
        /* crop 1440 (x0 238 = recorded 278/1360 centred, +40 raw px on each side) => only native /2 + downscale (as 2.46):
         * H /2 x 1/1 = 720, V /2 x 1/3 = 1133/3 = 377 rows (4320:2266 = 720:377.7). H /2 x 18/17 (upscale) => HW 720.74 px/row = diagonal;
         * H /1 x 9/17 => dark bar from 1024 px of input. Canon never upscales in the LCD branch (te2 x1/720p/x5 only downscale). */
        te2_w(rw + 0x20u, 238u); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, 1440u); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        te2_w(rw + 0x30u, 1u); te2_w(rw + 0x38u, 1u); te2_w(rw + 0x3Cu, 1u);
        te2_w(rw + 0x34u, 1u); te2_w(rw + 0x40u, 1u); te2_w(rw + 0x44u, 3u);
    } else if (r == 0 && lm_te2->c246_w) {
        /* 2.46 with a record narrower than develop (1x3 25p, 1832 px): crop x0/w as for 16:9, then /2 in both axes as native 2.46
         * (H decimator output w/2 <= 1024, fraction >= 0.25) => LCD 720 x 280 (emulated) */
        const struct lvfix_mode *m = lm_te2;
        te2_w(rw + 0x20u, m->c246_x0); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, m->c246_w); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        te2_w(rw + 0x30u, 1u); te2_w(rw + 0x38u, m->c246_hn); te2_w(rw + 0x3Cu, m->c246_hd);
        te2_w(rw + 0x34u, 1u); te2_w(rw + 0x40u, m->c246_vn); te2_w(rw + 0x44u, m->c246_vd);   /* code 1 = /2 (te2_lcd_h dev_v/2) */
    } else if (r == 3) {   /* crop 278/1360 only (FX7_SCALE 0); crop + H /1 x 9/17 + V 6/17 stalled the LCD */
        /* x0 alignment to 32 (288, as Canon x10) made no difference => exact recorded x0 FX7_X0 */
        te2_w(rw + 0x20u, FX7_X0); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, 1360u); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        /* With a 510 px output the EEKO mask stayed 8 (ch5 not finished, measured): ch5 writes fixed 1440 B rows (720 px)
         * => the output must stay ~720 px wide. */
        te2_w(rw + 0x30u, 0u); te2_w(rw + 0x38u, 9u); te2_w(rw + 0x3Cu, 17u);   /* 1360 x 9/17 = exactly 720 (output = LCD row pitch) */
        te2_w(rw + 0x34u, DSQ_DECIM); te2_w(rw + 0x40u, DSQ_NUM); te2_w(rw + 0x44u, DSQ_DEN);
    } else if (c13x_of(lm_te2, r)) {   /* 1x3 record crop (coherent set from c13x_t, emulated) */
        const struct c13x *c = c13x_of(lm_te2, r);
        te2_w(rw + 0x20u, c->x0); te2_w(rw + 0x24u, c->y0); te2_w(rw + 0x28u, c->w); te2_w(rw + 0x2Cu, c->h ? c->h : MEM(rw + 0x08u));
        te2_w(rw + 0x30u, c->hdec); te2_w(rw + 0x38u, c->hn); te2_w(rw + 0x3Cu, c->hd);
        te2_w(rw + 0x34u, c->vdec); te2_w(rw + 0x40u, c->vn); te2_w(rw + 0x44u, c->vd);
    } else {
        te2_w(rw + 0x20u, 0u); te2_w(rw + 0x24u, 0u); te2_w(rw + 0x28u, MEM(rw + 0x00u)); te2_w(rw + 0x2Cu, MEM(rw + 0x08u));
        for (uint32_t i = 0; i < te2s_n; i++) if (te2s_rw[i] == rw) { te2_w(rw + 0x30u, te2s_w[i][10]); te2_w(rw + 0x38u, te2s_w[i][11]); te2_w(rw + 0x3Cu, te2s_w[i][12]); }
        /* Output width must equal the LCD row pitch (720 px / 1440 B; 714 px gave skewed rows, Canon x10 outputs 720):
         * H fraction 90/119 => 952 x 90/119 = 720 exactly */
        te2_w(rw + 0x38u, 90u); te2_w(rw + 0x3Cu, 119u);   /* crop path (always) */
        te2_w(rw + 0x34u, DSQ_DECIM); te2_w(rw + 0x40u, DSQ_NUM); te2_w(rw + 0x44u, DSQ_DEN);
    }
    if ((rw & ~0x40000000u) == TE2R_BASE + TE2_LCD_I * 0x488u) hv8_x0w = 0u;   /* +0x20 of row (1,0) now holds the logical crop (all branches above write it) */
    h2_canvas(rw);   /* HDMI row => canvas ratios from the LCD fields just written (HDMI handling off / LCD row: nothing) */
}
/* Crop B is released at the END of each frame (C0F11920 <- 0, 11924 <- 1, FUN_01e06dc8) only for mi1 5/6:
 * canvas FUN_01e179d2 (+0xD0 == 0): 0x01E17A28 `cmp r0,#5; beq rel; cmp r0,#6; bne ret`;
 * LCD FUN_01e18aa8 only if +0x1C == 0 (in x1 the canvas is active).
 * Traced: x10 writes 11920/11924 = 0/1 134x (every frame), x1 only 5x => in x1 the crop starts but is never released => it stalls
 * after the 1st frame => ch5 (mask 8). Patch like the start: 0x01E17A28 0xD0012805 -> 0xD2012805 (bcs) and
 * 0x01E17A2C 0xD1252806 -> 0xD1252801 (cmp #1) => release for mi1 >= 5 and == 1. */
#define EEKO_REL_A1 (0x01E17A28u | 0x40000000u)   /* uncached alias */
#define EEKO_REL_O1   0xD0012805u
#define EEKO_REL_N1   0xD2012805u
#define EEKO_REL_A2   (0x01E17A2Cu | 0x40000000u)   /* uncached alias */
#define EEKO_REL_O2   0xD1252806u
#define EEKO_REL_N2   0xD1252801u
#define FX21_REL 0   /* 0: canvas release needs +0xD0 = 0; the canvas then writes its 1920 px output over the LCD (pink stripes) */
/* Crop release in the LCD branch FUN_01e18aa8 (+0xCC 0): @0x01E18B06 `cmp #5; beq; cmp #6; bne ret` and @0x01E18B0E
 * `ldr +0x1C; cmp #0; bne ret` (only when the canvas is not active). In x1 the canvas is active => 0x01E18B08 0x2806D001 ->
 * 0x2801D201 (bcs; cmp #1) and 0x01E18B10 0xD1092800 -> 0xBF002800 (nop) => release for mi1 >= 5 / == 1 even with the canvas.
 * Patch only in x1 (lvfix restores it when lv_dispsize != 1) => x5/x10 untouched. The canvas stays native (+0xD0 = 3). */
#define EEKO_L1_A (0x01E18B08u | 0x40000000u)   /* uncached alias */
#define EEKO_L1_O 0x2806D001u
#define EEKO_L1_N 0x2801D201u
#define EEKO_L2_A (0x01E18B10u | 0x40000000u)   /* uncached alias */
#define EEKO_L2_O 0xD1092800u
#define EEKO_L2_N 0xBF002800u
#define FX25_LREL 1   /* 1 = crop release in the LCD branch */
/* Every disable of the patch also restores te2 (coherent pair) and records the reason in fx40_why (1 off_tick, 2 native_tick,
 * 3 power switch, 4 zoom/shutdown fx8_step, 5 safety net). Patch off with the te2 crop geometry left in place gave an overlaid
 * image + a strip and an 18 fps LCD. */
static volatile uint32_t fx40_why = 0, fx40_t = 0, fx40_n = 0, fx40_geo = 0;
static void fx40_te2_restore(void);
static void eeko_crop_patch(int on)
{
    uint32_t w = MEM(EEKO_CROP_A), w2 = MEM(EEKO_SRC_A);
    if (on && !eeko_crop_on && !fx8_off) { eeko_crop_was = w; eeko_src_was = w2; if (w != EEKO_CROP_ORG || w2 != EEKO_SRC_ORG) return;   /* source always checked (clean state) */
        if (FX21_REL && (MEM(EEKO_REL_A1) != EEKO_REL_O1 || MEM(EEKO_REL_A2) != EEKO_REL_O2)) return;
        if (FX21_REL) { MEM(EEKO_REL_A1) = EEKO_REL_N1; MEM(EEKO_REL_A2) = EEKO_REL_N2; }   /* crop release also for x1 */
        if (FX25_LREL && (MEM(EEKO_L1_A) != EEKO_L1_O || MEM(EEKO_L2_A) != EEKO_L2_O)) return;
        if (FX25_LREL) { MEM(EEKO_L1_A) = EEKO_L1_N; MEM(EEKO_L2_A) = EEKO_L2_N; }   /* LCD branch release */
        if (FX8_SRC) MEM(EEKO_SRC_A) = EEKO_SRC_NEW; MEM(EEKO_CROP_A) = EEKO_CROP_NEW; sync_caches(); eeko_crop_on = 1; eeko_crop_n++; }
    else if (!on && eeko_crop_on) { if (w == EEKO_CROP_NEW) MEM(EEKO_CROP_A) = EEKO_CROP_ORG; if (w2 == EEKO_SRC_NEW) MEM(EEKO_SRC_A) = EEKO_SRC_ORG;
        if (MEM(EEKO_REL_A1) == EEKO_REL_N1) MEM(EEKO_REL_A1) = EEKO_REL_O1; if (MEM(EEKO_REL_A2) == EEKO_REL_N2) MEM(EEKO_REL_A2) = EEKO_REL_O2;   /* canvas release back */
        if (MEM(EEKO_L1_A) == EEKO_L1_N) MEM(EEKO_L1_A) = EEKO_L1_O; if (MEM(EEKO_L2_A) == EEKO_L2_N) MEM(EEKO_L2_A) = EEKO_L2_O;   /* LCD branch release back */
        sync_caches(); eeko_crop_on = 0;
        fx40_t = (uint32_t)get_ms_clock(); fx40_n++; fx40_geo = (uint32_t)te2_geo;
        fx40_te2_restore(); }
}
static void te2s_save(uint32_t rw)
{
    for (uint32_t i = 0; i < te2s_n; i++) if (te2s_rw[i] == rw) return;
    if (te2s_n >= 64u) return;
    te2s_rw[te2s_n] = rw;
    for (int k = 0; k < TE2S_N; k++) te2s_w[te2s_n][k] = (uint32_t)MEM(rw + te2s_off[k]);
    te2s_n++;
}
static void lvfix_off_tick(void)
{
    if (lvfix_on) return;
    if (!c169_own) { fx40_why = 1; eeko_crop_patch(0); }   /* patch off BEFORE the te2 crop goes back to 0; a patch owned by c169_tick is restored only by c169_tick */
    lcd_out = 0; te2_geo = -2;
    h2_restore();   /* HDMI rows: canvas ratios back (other fields below via te2s) */
    if (te2s_n) {
        for (uint32_t i = 0; i < te2s_n; i++)
            for (int k = 0; k < TE2S_N; k++) te2_w(te2s_rw[i] + te2s_off[k], te2s_w[i][k]);
        te2s_n = 0; lvfix_rest++;
    }
    te2p_n = 0;          /* the row is prepared again after enabling */
    lvfix_te2m = 0xFFu;  /* te2 not prepared (export for crop_rec) */
    pset_armed = 0;
    hist_win_tick(0);
}
/* Outside 1x3 apply nothing: register substitutions are gated on 1x3, but permanent RAM changes (te2 LCD scaler row =
 * desqueeze, histogram window) would otherwise stay in native LV (broke 3x3 1080p 3:2). LV x1 with a non-1x3 readout for
 * >= 2.5 s (a 1x3 transition shows a non-1x3 6804 for at most ~1.7 s) => restore as with lvfix OFF; on return to 1x3 the set is
 * prepared again (crop_rec LV refresh). x5/x10 are not touched. */
static volatile uint32_t nat_rest = 0;
static void lvfix_native_tick(uint32_t now)
{
    static uint32_t t_nat = 0;
    static int tgt_l = -2;
    {   const int tg = &crop_lv_target ? crop_lv_target : -1;   /* 2.5 s tolerance counts from applying the mode, not from the start of the native session: otherwise
                                                                  * native_tick fought ctl_apply (patch on/off ~25x in 1.7 s before the bounce) */
        if (tg != tgt_l) { tgt_l = tg; t_nat = 0; } }
    if (!lv || lv_dispsize != 1 || IS13V((uint32_t)shamem_read(0xC0F06804u))) { t_nat = 0; return; }
    if (&crop_preset_index && crop_preset_index == 1 && !(&crop_lv_target && crop_lv_target == 1)) { t_nat = 0; return; }   /* 1x3 selected, not yet
                                       * applied (menu) => keep the preparation (te2 + patch): the apply
                                       * (zoom x1 -> x5 -> x1) still runs in the menu; dropping it here made
                                       * native_tick fight the first pass and delayed the patch past init. */
    if (!t_nat) { t_nat = now ? now : 1; return; }
    if (now - t_nat < 2500u) return;
    if (!te2s_n && !pset_armed && !hw_have && (!eeko_crop_on || c169_own)) return;   /* a native patch owned by c169_tick is restored only by c169_tick */
    if (!c169_own) { fx40_why = 2; eeko_crop_patch(0); }   /* patch off before the te2 crop goes back */
    lcd_out = 0; te2_geo = -2;
    h2_restore();   /* HDMI rows: canvas ratios back */
    if (te2s_n) {
        for (uint32_t i = 0; i < te2s_n; i++)
            for (int k = 0; k < TE2S_N; k++) te2_w(te2s_rw[i] + te2s_off[k], te2s_w[i][k]);
        te2s_n = 0;
    }
    te2p_n = 0; lvfix_te2m = 0xFFu;   /* te2 not prepared (export for crop_rec) */
    pset_armed = 0;
    hist_win_tick(0);
    hw_have = 0;
    nat_rest++;
}
/* Prepare the HDMI rows (1,0..3) at the same moment as the LCD row (ctl_apply, before the path init, outside live 1x3 x1).
 * Key = native row values (inst1 640/637, input 1274, canvas ratios and pitch/x) => te2s_save (restore with all rows) + canvas
 * ratios into h2_sv; write = exactly the LCD row fields (input, inst1 V 1/1, decimation/fraction, te2_geom incl. the full-image
 * crop - otherwise the EEKO crop patch would give a 0x0 LCD in the HDMI row, emulated) + h2_canvas (from te2_geom). */
static void h2_prep(void)
{
    hv8_ensure();   /* input shift hook (HDMI only, once), BEFORE h2_canvas picks the set */
    for (uint32_t j = 0; j < H2_NROW; j++) {
        const uint32_t rw = (TE2R_BASE + TE2_LCD_I * 0x488u + j * 0xE8u) | 0x40000000u;   /* uncached alias */
        h2_seen++;
        int ok = (uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x1Cu) == 637u && (uint32_t)MEM(rw + 0x08u) == 1274u
                 && (uint32_t)MEM(rw + 0xD8u) == h2_key[j][4] && (uint32_t)MEM(rw + 0xE0u) == h2_yn[j]   /* + y placement */
                 && (j < 2u ? ((uint32_t)MEM(rw + 0xDCu) <= 300u && (uint32_t)MEM(rw + 0xD0u) == 0u) : (uint32_t)MEM(rw + 0xDCu) == h2_key[j][5])   /* x 0..300 (after a restore it waits for the gate), native topology */
                 && (uint32_t)MEM(rw + 0x58u) == 0u && (uint32_t)MEM(rw + 0x5Cu) == 100u && (uint32_t)MEM(rw + 0x60u) == 1920u && (uint32_t)MEM(rw + 0x64u) == 1080u;   /* native window */
        for (uint32_t i = 0; i < 4u && ok; i++) if ((uint32_t)MEM(rw + 0x48u + 4u * i) != h2_key[j][i]) ok = 0;
        if (!ok || h2_n >= H2_NROW) { h2_miss++; continue; }
        const uint32_t k = h2_n;
        h2_pre[k] = ((uint32_t)MEM(rw + 0x50u) << 16) | (uint32_t)MEM(rw + 0x54u);   /* log: V canvas ratio before */
        te2s_save(rw);
        for (uint32_t i = 0; i < 4u; i++) h2_sv[k][i] = (uint32_t)MEM(rw + 0x48u + 4u * i);
        h2_rw[k] = rw; h2_n = k + 1u;
        if (j < 2u) te2_w(rw + 0x54u, 2u * (uint32_t)MEM(rw + 0x54u));   /* park: canvas V /2 BEFORE the VIN increase
                                                                              * (native 27/32 x 2276 rows = 1920 rows => overflow with cmd2;
                                                                              * /2 not /4: the inst1 1/637 state = 3 rows must give >= 1 row) */
        te2_w(rw + 0x08u, TE2R_VIN);
        if (h4_on && j == 0u) te2_w(rw + 0x1Cu, 640u);   /* inst1 V bypass 640/640 (numerator 640 = native): a single write from 640/637 */
        else { te2_w(rw + 0x18u, 1u); te2_w(rw + 0x1Cu, 1u); }   /* as the LCD row */
        te2_w(rw + 0x34u, DSQ_DECIM); te2_w(rw + 0x40u, DSQ_NUM); te2_w(rw + 0x44u, DSQ_DEN);
        te2_geom(rw, te2_geo);   /* te2_geom calls h2_canvas */
        const uint32_t rb = ((uint32_t)MEM(rw + 0x48u) << 24) | ((uint32_t)MEM(rw + 0x4Cu) << 16) | ((uint32_t)MEM(rw + 0x50u) << 8) | (uint32_t)MEM(rw + 0x54u);
        if ((uint32_t)MEM(rw + 0x08u) == TE2R_VIN && rb == h2_post[k]) h2_rb++;   /* read-back: input + canvas ratios */
        h2_sub++;
    }
    if (h2_n != H2_NROW) h2_bad = 1;   /* missing HDMI row => HDMI stays passive; the prepared rows are restored by the normal restore path */
}
static void __attribute__((noinline)) ctl_apply(uint32_t now, uint32_t since)   /* noinline: out of line as before HP1 (GCC otherwise inlines it into ctl_task) */
{
    if (!lvfix_on) return;   /* lvfix master switch */
        /* prepare our own Hiv-V table (once, static) */
        /* The table is a factory property at a fixed address => prepare it in ANY mode (guard = heap header 0x5268),
         * at most once per second. */
        if (!hivt_ready && hivt_try < 120u && lv && now - hivt_last_try >= 1000u) {
            hivt_last_try = now;
            hivt_try++;
            volatile uint32_t *src = (volatile uint32_t *)(HIVT_NAT | 0x40000000u);
            hivt_hdr = src[1318u * 4u + 1u];
            if (hivt_hdr != 0x5268u) { }           /* different allocation => do nothing */
            else {
                static void *hp = 0;
                if (!hp) hp = fio_malloc(HIVT_ROWS * 16u + 64u);
                if (!hp) { }
                else {
                    uint32_t a = (((uint32_t)hp & ~0x40000000u) + 31u) & ~31u;
                    volatile uint32_t *d = (volatile uint32_t *)(a | 0x40000000u);
                    for (uint32_t r = 0; r < HIVT_ROWS; r++) {
                        uint32_t sr = hivt_src(r);   /* stretch the profile */
                        for (uint32_t k = 0; k < 4u; k++) d[r * 4u + k] = src[sr * 4u + k];
                    }
                    uint32_t bad = 0;                           /* read-back */
                    for (uint32_t r = 0; r < HIVT_ROWS; r++) {
                        uint32_t sr = hivt_src(r);
                        for (uint32_t k = 0; k < 4u; k++) if (d[r * 4u + k] != src[sr * 4u + k]) bad++;
                    }
                    
                    if (!bad) { hivt_addr = a; hivt_ready = 1; }
                }
            }
        }
        /* Gate on a live read-back of the address, not on hook counters: the redirect can land through SetEDmac
         * (sed_sub) instead of the engio path (e24_a_sub), and then 08184 is not written. */
        /* No writes while the path runs: writing into the running path kills develop irreversibly (returning to 1318 did not
         * recover it, measured), while preparing only the table is harmless. So only the substitutions are armed (pset_armed,
         * stair_cur, hooks) and a zoom bounce x5 -> x1 makes Canon initialize the path again: all registers pass the
         * substitution at once, at init. */
        /* Arm only outside live 1x3 x1 (decl_gate() == 0): in x1 Canon writes 37A70/37B8C every frame and the substitution
         * would become a write while running (kills develop, see above). */
        if (hivt_ready && !pset_armed && lv && !decl_gate()
            && (lvfix_out_lcd() == 1 || (lvfix_ext && !lvfix_ext13))) {   /* arm only on a verified LCD, or on HDMI with Same as LCD (lvfix_ext13 0) */
            pset_armed = 1;
            
        }
        /* te2 row (resizer 2340 -> 1274) BEFORE init: walk all 8x8 table rows and rewrite only those with the x1 1x3 key
         * (640/637/1274). EEKO takes the row over only on the x5 -> x1 transition, i.e. at init (measured). */
        /* Ratio change in 1x3 (2.46 <-> 16:9, Crop mood) => rewrite the saved te2 rows at once (EEKO takes them over at the LCD path init) */
        if (te2p_n && te2s_n && te2_geo != -2) {
            int r = fx7_ratio();
            const struct lvfix_mode *mq = lm_req();   /* target of the Frame rate option */
            if (r != te2_geo || mq != lm_te2) {
                if (mq != lm_te2) { for (uint32_t k = 0; k < h2_n; k++) if (h2_row_j(h2_rw[k]) < 2u) h4_park(h2_rw[k], h2_row_j(h2_rw[k]));   /* park the HDMI canvas BEFORE writing VIN */
                    lm_te2 = mq; for (uint32_t i = 0; i < te2s_n; i++) te2_w(te2s_rw[i] + 0x08u, TE2R_VIN); p25x_te2n++; }   /* VIN before the geometry (+0x2C = VIN) */
                for (uint32_t i = 0; i < te2s_n; i++) te2_geom(te2s_rw[i], r);
                te2_geo = r; lcd_out = te2_lcd169(r); hist_win_tick(1); }
            lvfix_te2m = (lm_te2 == &lm_1x3_25) ? 1u : 0u;
        }
        if (h4_req != h4_on && !RECORDING) {   /* live switch Same as LCD <-> Fill width (menu open; cmd2 only with the crop_rec bounce after the menu closes) */
            if (h2_n && te2p_n && te2_geo != -2) h4_switch();
            else if (!h2_n) { h4_on = h4_req; h4_m = 0xFFu; }
        }
        if (te2r_run && pset_armed && !te2p_n && lv && !decl_gate()) {
            /* Key 640/637/1274 is present in ALL x1 rows (1, 0..4), but the LCD reads only (1, 4) (measured 100/100).
             * (1,0)/(1,1) = HDMI canvas 1620x1080 / 1320x880, (1,2)/(1,3) = 656x388/466.
             * Emulation of cmd2 (FUN_01e17834): rewriting (1,0) gives a 1620x1911 canvas (C0F11450 0x07760653) in a 1080-line
             * buffer (native 1620x1080), (1,1) gives 1320x1557; the LCD (1,4) calibration 720x283 matches the camera => only the LCD row. */
            {   const uint32_t ii = TE2_LCD_I, jj = TE2_LCD_J;
                    uint32_t rw = (TE2R_BASE + ii * 0x488u + jj * 0xE8u) | 0x40000000u;   /* UNCACHED alias: EEKO (another core) reads RAM; cached writes
                                                                       * landed piecewise (32 B cache lines) => EEKO command 2 read a torn row (new crop, +0x2C.. old)
                                                                       * => fraction 540x0 => ch5 0 lines => hang at startup */
                    if ((uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x1Cu) == 637u
                        && (uint32_t)MEM(rw + 0x08u) == 1274u) {
                        te2s_save(rw);   /* original values, restored on OFF */
                        lm_te2 = lm_req();   /* te2 for the Frame rate target */
                        te2_w(rw + 0x08u, TE2R_VIN);
                        /* The LCD branch scales 2340 -> 480 by itself:
                         * measured LCD = DEV x 0.377 (= 1/2 * 3/4) from row 0, 3 points
                         * => the LCD does not go through the vertical scaling of inst1. Its input height is however
                         * derived from the inst1 output (C0F11558+1) => inst1 1:1 (1/1 = BYPASS,
                         * output 2340) and LCD: +0x34 decim 1->2 (/3), +0x40/+0x44 3/4 -> 8/13.
                         * 2340/3 = 780 * 8/13 = 480. Fields verified in Ghidra and by a live dump
                         * of the row (+0x30=1 +0x34=1 +0x38/3C=3/4 +0x40/44=3/4). */
                        /* inst1 not bypassed (1/1 => 11548=80000000). A /4 decimation did not fix the overlay;
                         * the bypass is the main change, natively inst1
                         * is ALWAYS active in X1. 2339/2340 => output 2339, active down. */
                        /* 2339/2340 = ERR70 (EekoSsrawToYuvLvPath.c:617 hAbortSem,
                         * develop did not finish the frame). Small numbers like Canon: 1/2 (active down,
                         * output 1170), then LCD /2 (native mode 1) and 32/39 => 480. */
                        te2_w(rw + 0x18u, 1u);   /* back to 1/1 (bypass): an active inst1 gives ERR70 / frozen LCD */
                        te2_w(rw + 0x1Cu, 1u);
                        /* /4 (case 3, power of 2) instead of /3 (case 2, never used by Canon):
                         * with /3 the right ~25 % of the width had zero chroma
                         * (overlay) + pink noise at the border. EEKO FUN_01e05328:
                         * 0=1:1 1=/2 2=/3 3=/4 4=/8 5=/16 9=x2. 2340/4 = 585 * 32/39 = 480. */
                        te2_w(rw + 0x34u, DSQ_DECIM);   /* (was 1 = /2). With native /2 (and /4 + 3/4) the overlay stayed.
                                                    * Overlay gone => decimation is at fault; it stays => inst1 bypass. */
                        /* fractional V back to NATIVE 3/4: the overlay starts exactly at x=512
                         * of the fractional scaler output with gain 1/4 (verified), always with a non-native
                         * ratio (8/13, 32/39). 2340/4*3/4 = 438 lines (black bars 21+21). */
                        /* native /2 + fraction 16/39 => 1170*16/39 = 480 (/2 + 3/4 = 877 lines
                         * > display buffer => Memory.c:568 ERR). The fractional ratio does not cause the overlay
                         * => this separates the decimation (/3,/4) from the inst1 bypass. */
                        /* DESQUEEZE: 1x3 = each develop px = 3 sensor px horizontally. LCD H: 1904 -> /2 -> 3/4
                         * = 714 (0.375) => for the correct ratio V = 0.375/3 = 0.125 = /2 * 1/4 => fraction 16/64.
                         * 2266/2*16/64 = 283 lines (ratio 5712:2266 = 2.52:1); Canon centers the output itself
                         * (438 lines => black bars 21+21) => black bars ~98/99 lines. */
                        te2_w(rw + 0x40u, DSQ_NUM);
                        te2_w(rw + 0x44u, DSQ_DEN);
                        { int r = fx7_ratio(); te2_geom(rw, r); te2_geo = r; lcd_out = te2_lcd169(r); }   /* output 720 => window 720; histogram window = output width of the crop path (mask 0x80 = histogram, window 720 > output 714) */
                        hist_win_tick(1);   /* histogram window inside the output BEFORE the init */
                        if ((uint32_t)MEM(rw + 0x08u) == TE2R_VIN) te2p_rows++;   /* read-back */
                        lvfix_te2m = (lm_te2 == &lm_1x3_25) ? 1u : 0u;   /* Frame rate target 25 */
                        if (!te2r_row) te2r_row = rw;
                        if (h2_on) h2_prep();   /* HDMI rows (1,0..3) with the same set + canvas ratios (te2_geo already valid) */
                    }
                }
            te2p_n++;
            if (te2r_row) {   /* patch only with the crop in te2 (before the path init) */
                if (eekocrop_cfg) eeko_crop_patch(1);   /* menu switch */
                DIAG_LOG(LVFIX_LOG_MISC | (2 << 8), now, 0, 0);   /* EEKO crop log line (kit) */
            }
            
        }
}

#define TL_N 900u
static uint32_t tl_t[TL_N], tl_a[TL_N], tl_sed[TL_N], tl_p37[TL_N], tl_disp[TL_N];
static uint32_t tl_84[TL_N], tl_808[TL_N], tl_fl[TL_N];
/* Content fingerprint of three stages (hash 3x64 words). Per-frame counters and display buffer
 * rotation kept running while the LCD content was frozen (0 % changed
 * pixels 7 s vs 15 s) => look for the stage that stops producing NEW content. */
static uint32_t tl_hcap[TL_N], tl_hdev[TL_N], tl_hdsp[TL_N], tl_sub[TL_N], tl_r70[TL_N], tl_r94[TL_N], tl_r42[TL_N];
/* CANARY: is the gap 0x50352000..0x52000000 (candidate for larger SSLT pyramid
 * buffers) really free? 8 segments of 0x395C00 B, hash of 256 words, change mask. */
#define GAP_BASE 0x4C580000u   /* rest of the free area of pool A after the new pyramid */   /* candidate for L0 of set A (inside pool A) */
#define GAP_END  0x4CE00000u
#define GAP_N    8u
static uint32_t gap_prev[GAP_N], tl_gap[TL_N], tl_gapz[TL_N];
static uint32_t gap_hash(uint32_t a, uint32_t *zero)
{
    uint32_t h = 0x811C9DC5u, z = 1;
    for (uint32_t k = 0; k < 256u; k++) {
        uint32_t v = *(volatile uint32_t *)(a + k * 0x3800u);
        if (v) z = 0;
        h = (h ^ v) * 0x01000193u;
    }
    *zero = z; return h;
}
static uint32_t tl_hash(uint32_t addr, uint32_t span)
{
    if (!addr) return 0;
    uint32_t a = (addr & ~0x40000000u);
    if (a >= 0x20000000u) return 0xDEAD;
    a |= 0x40000000u;                                  /* uncached: sees DMA */
    uint32_t h = 0x811C9DC5u;
    for (uint32_t r = 0; r < 3u; r++)
        for (uint32_t k = 0; k < 64u; k++) {
            uint32_t off = ((span / 4u) * (r + 1u) + k * 52u) & ~3u;
            h = (h ^ *(volatile uint32_t *)(a + off)) * 0x01000193u;
        }
    return h;
}
static volatile uint32_t tl_n = 0, tl_last = 0, ctl_since_first = 0, ctl_loops = 0;
static void tl_sample(uint32_t now)
{
    if (tl_n >= TL_N || now - tl_last < 100u) return;
    tl_last = now;
    uint32_t i = tl_n;
    uint32_t d = 0, pp = *(volatile uint32_t *)0x24758u;
    if (pp && !(pp & 3u) && (pp & 0x3FFFFFFFu) < 0x20000000u) d = *(volatile uint32_t *)(pp + 4u);
    tl_t[i] = now; tl_a[i] = e24_a_seen; tl_sed[i] = e24_sed_seen; tl_p37[i] = pset_seen[0];
    tl_disp[i] = d;
    tl_hcap[i] = tl_hash((uint32_t)shamem_read(0xC0F04408u), 2399u * 3640u);
    tl_hdev[i] = tl_hash((uint32_t)shamem_read(0xC0F04A08u), 1274u * 3808u);
    tl_hdsp[i] = tl_hash(d, 480u * 1440u);
    { uint32_t su = p84_sub; for (int k = 0; k < PSET_N; k++) su += pset_subn[k]; tl_sub[i] = su; }
    tl_r70[i] = (uint32_t)shamem_read(0xC0F38070u);   /* direct read-back of the output block */
    tl_r94[i] = (uint32_t)shamem_read(0xC0F38094u);
    tl_r42[i] = (uint32_t)shamem_read(0xC0F42014u);
    {   uint32_t m = 0, zm = 0, step = (GAP_END - GAP_BASE) / GAP_N;
        for (uint32_t g = 0; g < GAP_N; g++) {
            uint32_t z = 0, h = gap_hash(GAP_BASE + g * step, &z);
            if (i && h != gap_prev[g]) m |= 1u << g;
            if (z) zm |= 1u << g;
            gap_prev[g] = h;
        }
        tl_gap[i] = m; tl_gapz[i] = zm;
    }
    tl_84[i] = (uint32_t)shamem_read(0xC0F08184u);
    tl_808[i] = (uint32_t)shamem_read(0xC0F26808u);
    tl_fl[i] = (lv ? 1u : 0u) | ((uint32_t)lv_dispsize << 1) | (hivt_ready << 5) | (pset_armed << 6)
             | ((IS13V((uint32_t)shamem_read(0xC0F06804u))) << 8);
    tl_n = i + 1;
}
/* CPU meter (ML tskmon, CONFIG_TSKMON on 5D3). Profiler: free time natively ~61 %, ~23 % in the 1x3 mode.
 * Every 500 ms: total load (tskmon_update_loads, per mille), the 6 most expensive tasks (us)
 * and call counts of our hooks => 025_CPU.txt (written by the poll). */
typedef struct { uint32_t absolute, relative, absolute_avg, relative_avg, microseconds; } cd_tl_t;
static void cpu_sample(uint32_t now)
{
    return;
}
/* PINK NOISE HUNTER. A single LCD snapshot was clean => the noise only flickers. A low-priority task
 * captures 40 LCD frames ~70 ms apart; in each it counts "pink" points per 16-row band
 * (U and V > local band mean by 10+, chroma int8) and copies the worst frame. Written in the poll. */
/* where the band appears: RAW (capture 0x4D31A000, 3640 B/line) lines 1250..1549 = byte mean + variance (64 samples),
 * develop A (DEVA_BASE) and B (0x54000000), 3808 B/line, lines 1280..1459 = pink points (U,V int8 > 8). */

/* BLACK BARS: the LCD branch output is ~287 lines, Canon centers it, but nobody overwrites the top/bottom band
 * of the display buffer => an old image stays there ("VRAM artifacts", Bilal clears them too). After entering 1x3
 * (and again after 1 and 3 s) fill the lines outside the image in all 4 display buffers with black (UYVY, chroma int8 0). */
/* HW desqueeze active => black bars = zero the lines outside the image in the 4 display buffers */
static volatile uint32_t bars_since = 0, bars_step = 0;   /* bars_n is declared with the histogram window */
static void bars_clear(uint32_t out)   /* out = image lines (LCD branch output, centered by Canon); FIRE via bars_fill, C169 / HFR modes via nat_bars_tick */
{
    if (ho_ext) { ho_bars++; return; }   /* the 4 fixed buffers belong to the LCD (720x480); on an external output the memory may be used differently */
    static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
    uint32_t top = (480u - out) / 2u, bot = top + out;
    for (int k = 0; k < 4; k++) {
        volatile uint32_t *p = (volatile uint32_t *)db[k];
        for (uint32_t y = 0; y < 480u; y++) {
            if (y >= top && y < bot) continue;
            for (uint32_t x = 0; x < 360u; x++) p[y * 360u + x] = 0x00000000u;   /* U Y V Y = 0 */
        }
    }
    bars_n++;
}
static void bars_fill(void) { bars_clear(HW_OUT); }   /* FIRE: image lines (HW_OUT) */
/* Clear the bars with an EDMAC copy from a black area (fast), and after every change (start/reinit LV, menu closed, player exit)
 * right away for 1.5 s every 50 ms; otherwise after a reinit Canon content flickered in the bars for ~0.3-2 s. */
void *edmac_copy_rectangle_adv(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h);
static uint8_t *bars_blk = 0; static volatile uint32_t bars_burst_until = 0;
static volatile uint32_t bars_bi = 0;
static void bars_burst(uint32_t now) { bars_bi = 0; bars_burst_until = (now ? now : 1u) + 1500u; }
static void bars_fill_fast(void)
{
    bars_fill(); return;
}
static void bars_tick(uint32_t now)
{
    if (!lvfix_on) return;   /* lvfix switch */
    if (!pset_armed) return;
    if (!is13_cache) { bars_since = 0; bars_step = 0; return; }
    {   static int pm = 0; int ms = gui_menu_shown(); if (pm && !ms) bars_burst(now); pm = ms;   /* menu closed */
        static const uint16_t bt[5] = { 0, 150, 400, 800, 1400 };   /* CPU clear burst 5x (not every 50 ms) */
        if (bars_burst_until && (int32_t)(bars_burst_until - now) > 0) {
            uint32_t t0 = bars_burst_until - 1500u, el = now - t0;
            if (!ms && bars_bi < 5u && el >= bt[bars_bi]) { bars_bi++; bars_fill_fast(); }
            return; }
        bars_burst_until = 0; }
    if (!bars_since) { bars_since = now ? now : 1; bars_burst(now); return; }   /* start / reinit => burst right away */
    uint32_t dt = now - bars_since;
    if ((bars_step == 0 && dt > 300u) || (bars_step == 1 && dt > 1000u) || (bars_step == 2 && dt > 3000u)) { bars_fill_fast(); bars_step++; }
    else if (bars_step >= 3 && dt > 3000u + 2000u * (bars_step - 2u)) { bars_fill_fast(); bars_step++; }   /* then every 2 s */
}
/* RECORDING FRAME for 1x3 with the 24p ratio (6804 0x093A011B). FIRE shows the full readout width (2080 px),
 * crop_rec records only RAW columns skip_left..2080-skip_right (16:9: 426..1798, 2.39/2.35: 206..2018). Canon overwrites
 * the side band of the image every frame => mask in the BMP layer (not YUV like bars_fill), refreshed after 500 ms.
 * RAW column -> LCD x: develop 1904 px (IN-B 1948 - 44) -> LCD /2*3/4 = 714 px. The origin RAW_X0 = 154
 * (146 OB + 8) is NOMINAL, NOT VERIFIED; check against an object edge in the image vs. the recording. */
static volatile int bs_active;
/* Our overlays are drawn only in live LV. The fatal error screen of the core (debug.c ml_fatal_step) is
 * a full black screen: none of our BMP drawing (masks, lines, Saving, a1 cover, intro) may redraw or erase it (COLOR_EMPTY = transparent = live LV shows through). */
extern volatile int __attribute__((weak)) ml_fatal_state;
#define FATAL_UP (&ml_fatal_state && ml_fatal_state)
#define MSK_RAW_X0  154
#define MSK_LCD_X0  3
#define MSK_TOP     ((int)(480u - HW_OUT) / 2)   /* 98 */
#define MSK_H       ((int)HW_OUT)                /* 283 */
static int msk_drawn = 0, msk_l = 0, msk_r = 720;
/* Recording boundary lines in 16:9: with the 16:9 crop (te2_geo 3: develop columns 238..1678 -> LCD /2 = 720 px) only
 * the RAW active_area is recorded (16:9 426..1798) => LCD x = (RAW - MSK_RAW_X0 - 238) / 2 ~ 17 and 703 (+40 raw px on each side => +-20 px).
 * Vertical lines over the image height (lcd_out), black + white 1 px (visible on light and dark), BMP, refresh 500 ms; Movie menu switch. */
static CONFIG_INT("lvfix.reclines", rl_on, 1);
#define RL_CROP_X0 238
static int rl_drawn = 0, rl_l = 0, rl_r = 0, rl_top = 0, rl_h = 0;
static void rl_erase(void)
{
    if (!rl_drawn) return;
    bmp_fill(COLOR_EMPTY, rl_l - 1, rl_top, 2, rl_h); bmp_fill(COLOR_EMPTY, rl_r - 1, rl_top, 2, rl_h);
    rl_drawn = 0;
}
static void rl_tick(uint32_t now)
{
    static uint32_t last = 0;
    int want = rl_on && !fit169 && lvfix_on && pset_armed && lv && lv_dispsize == 1 && !ps.on && !bs_active && eeko_crop_on && te2_geo == 3 && lcd_out
            && !(gd1_msk && gd1_on && gd1_rect && get_global_draw());   /* with Fit the recording = the whole image => no lines */   /* with GD the recording frame is drawn by ML */
    if (gui_menu_shown() || FATAL_UP) { rl_drawn = 0; return; }   /* the menu redraws the BMP itself; nothing while the fatal error screen is up */
    if (!want) { rl_erase(); return; }
    if (rl_drawn && now - last < 500u) return;
    last = now;
    int sl = raw_info.active_area.x1, sx2 = raw_info.active_area.x2;
    if (sl < 100 || sl > 900 || sx2 < 1200 || sx2 > 2080 || sx2 <= sl) return;   /* raw_info not valid yet */
    int l = (sl - MSK_RAW_X0 - RL_CROP_X0) / 2, r = (sx2 - MSK_RAW_X0 - RL_CROP_X0) / 2;
    int h = (int)lcd_out, top = (480 - h) / 2;
    if (l < 1 || r > 719 || r <= l) return;
    if (rl_drawn && (l != rl_l || r != rl_r || top != rl_top)) rl_erase();
    rl_l = l; rl_r = r; rl_top = top; rl_h = h;
    bmp_fill(COLOR_BLACK, l - 1, top, 1, h); bmp_fill(COLOR_WHITE, l, top, 1, h);       /* left: black outside, white inside */
    bmp_fill(COLOR_WHITE, r - 1, top, 1, h); bmp_fill(COLOR_BLACK, r, top, 1, h);       /* right: white inside, black outside */
    rl_drawn = 1;
}
static void mask_tick(uint32_t now)
{
    static uint32_t last = 0;
    rl_tick(now);   /* recording boundary lines */
    int want = lvfix_on && pset_armed && lv && lv_dispsize == 1 && !ps.on && !bs_active
            && (uint32_t)shamem_read(0xC0F06804u) == LM->r6804[1]   /* readout with the ratio (0x093A011B) */
            && te2_geo != 3   /* with the 16:9 crop the image spans the full width => no mask */
            && !c13x_of(lm_te2, te2_geo)   /* 2.39 / 2.35 via the te2 crop => LCD = only the recorded area, no mask needed */
            && !(gd1_msk && gd1_on && gd1_rect && get_global_draw());   /* with GD the mask is drawn by ML (black + mirror 0x80) */
    if (gui_menu_shown() || FATAL_UP) { msk_drawn = 0; return; }   /* the menu redraws the BMP itself; nothing while the fatal error screen is up */
    if (!want) { if (msk_drawn) { bmp_fill(COLOR_EMPTY, 0, MSK_TOP, msk_l, MSK_H); bmp_fill(COLOR_EMPTY, msk_r, MSK_TOP, 720 - msk_r, MSK_H); msk_drawn = 0; } return; }
    if (msk_drawn && now - last < 500u) return;
    last = now;
    /* recorded columns = raw_info.active_area (raw.c takes them from crop_rec calc_skip_offsets); 16:9 426..1798 */
    int sl = raw_info.active_area.x1, sx2 = raw_info.active_area.x2;
    if (sl < 100 || sl > 900 || sx2 < 1200 || sx2 > 2080 || sx2 <= sl) return;   /* raw_info not valid yet */
    int l = (sl - MSK_RAW_X0) * 714 / 1904 + MSK_LCD_X0, r = (sx2 - MSK_RAW_X0) * 714 / 1904 + MSK_LCD_X0;
    if (l < 0) l = 0;
    if (r > 720) r = 720;
    if (msk_drawn && (l != msk_l || r != msk_r)) { bmp_fill(COLOR_EMPTY, 0, MSK_TOP, 720, MSK_H); }
    msk_l = l; msk_r = r;
    if (l > 0) bmp_fill(COLOR_BLACK, 0, MSK_TOP, l, MSK_H);
    if (r < 720) bmp_fill(COLOR_BLACK, r, MSK_TOP, 720 - r, MSK_H);
    msk_drawn = 1;
}
static void hm_lv_step(uint32_t now);   /* preview freeze watchdog (defined with hm_step) */
/* the card watchdog is further down in the file, after ctl_task */
/* POWER-OFF TIMELINE from rl_task (survives the module deinit; ctl_task ends at prod_task_stop, so the card watchdog
 * sees nothing after the deinit). If the camera is still alive >= 6 s after the power switch: times power switch -> shutreq -> lvfix deinit in/out,
 * LV/GUI state, ASIF/SoundDev/AudioIC (the player uses the DAC), SD driver, task table (state/wait). Only with DBG Card guard, whole file ML/LOGS/SHUTSEQ.TXT. */
/* Canon histogram window for the reduced LCD output of the native 3x3 set (C169): state hfr_hw_* (same mechanism as hist_win_tick for FIRE).
 * nat_own = owner of te2 (1,4) in native 3x3 (taken only by whoever finds 0). */
#define NAT_C169 2u
static volatile uint32_t nat_own = 0;   /* owner of te2 (1,4) in native 3x3: 0 nobody, NAT_C169 (c169_tick) */
static volatile uint32_t hfr_hw_have = 0;
static uint32_t hfr_hw_ctx = 0, hfr_hw_o[4];
static void hfr_hist(uint32_t lcd)   /* Canon histogram window (ctx MEM(0x2D30C) + 0xA0) inside the LCD output (like hist_win_tick for FIRE) */
{
    const uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c > 0x20000000u) { return; }
    volatile uint32_t *w = (volatile uint32_t *)(c + 0xA0u);
    const uint32_t nw[4] = { 0u, 0u, 720u, lcd - 1u };
    if (w[0] == nw[0] && w[1] == nw[1] && w[2] == nw[2] && w[3] == nw[3]) return;
    if (!hfr_hw_have) {
        if (w[2] != 0x2D0u || w[3] > 480u) { return; }   /* only from Canon's own window (not foreign state) */
        for (int i = 0; i < 4; i++) hfr_hw_o[i] = w[i];
        hfr_hw_ctx = c; hfr_hw_have = 1;
    }
    for (int i = 0; i < 4; i++) w[i] = nw[i];
    
}
static int hfr_hist_ok(uint32_t lcd)
{
    const uint32_t c = MEM(0x2D30Cu);
    if (!hfr_hw_have || c != hfr_hw_ctx) return 0;
    const volatile uint32_t *w = (const volatile uint32_t *)(c + 0xA0u);
    return w[0] == 0u && w[1] == 0u && w[2] == 720u && w[3] == lcd - 1u;
}
static void hfr_hist_rest(void)
{
    if (!hfr_hw_have) return;
    volatile uint32_t *w = (volatile uint32_t *)(hfr_hw_ctx + 0xA0u);
    for (int i = 0; i < 4; i++) w[i] = hfr_hw_o[i];
    hfr_hw_have = 0; 
}
static void nat_hist_tick(void)   /* ctl_task 20x/s (before c169_tick): restore the histogram window when nobody holds te2 (1,4); unchanged during REC */
{
    if (!RECORDING && hfr_hw_have && !nat_own) hfr_hist_rest();
}

/* === C169: Crop mood 3x3 1080p 16:9 (rows without dev 23.976 / 25 / 40): REAL PREVIEW CROP ===
 * Canon's 16:9 bars are a "simulated" crop => the LCD shows only the recorded rows, black above / below; Canon bars only as the ui.cbars option.
 * Native readout, develop, inst1, canvas and recording unchanged. LCD row te2 (1,4): crop to the recorded rows (develop 96..1175 = RAW 133..1212;
 * develop = RAW - 37, measured in lvplay) + H fraction 90/119 (the crop takes the 1904 px input EDMAC like FIRE) and the SAME EEKO patch as FIRE
 * => LCD 720x405 at lines 37..441 (emulation: 11930 00600000, 11934 0497076F, 110C0 0x15, 11590 021B03B7, 04010 019405A0); a vertical crop with
 * y0 != 0 is used by Canon itself in x10 (te2 (6,x) 288,192,578,385). 3/4 stays native (11308 unchanged), canvas (HD buffer) unchanged.
 * Order (emulated): patch over the native row = LCD 0x0, crop without patch = 726 px => enable: crop + read-back -> patch; disable: patch
 * (fx40_why 7) -> crop back. Owners: patch c169_own (the FIRE paths do not restore it), te2 (1,4) nat_own, histogram window = shared state
 * hfr_hw_* (output 405 => (0,0,720,404)). EEKO reads the LCD fields of te2 only in cmd2 (init) => write from ctl_task before the bounce
 * (like FIRE); crop_rec waits for lvfix_c169 before the zoom bounce. Nothing during REC, nothing after the power switch (ctl_task).
 * Init without the crop_rec zoom bounce (LV start) => 1 reinit LVG_BOOT 0x169 after 1.5 s. ch5 stall (fx8_step) => c169_lreq. */
#define C169_Y0  96u           /* first recorded row in the develop buffer (RAW 133 - 37) */
#define C169_H   1080u         /* recorded rows, 16:9 */
#define C169_W   1904u         /* crop input width = te2 +0x00 native (input EDMAC) */
#define C169_OUT 405u          /* LCD output height (emulated) = 1080 / 2 * 3/4 */
#define C169_SIG 0x021B03B7u   /* C0F11590 after the init with the crop (emulated); shamem_read of the LCD branch matched the emulation in 18/18 logged LAD lines */
extern int __attribute__((weak)) crop_mood_c169(void);   /* crop_rec: 1 = Crop mood 3x3 16:9 with a row without dev (player not overridden) */
static int lvg_bounce(int src, uint32_t why, int nat);
static volatile int __attribute__((used, section(".data"))) c169_cfg = 1;   /* runtime gate (debug kit "3x3 16:9 real crop"), not saved */
volatile uint32_t lvfix_c169 = 0;      /* export (crop_rec cm_c169_wait): 1 = te2 + patch + window ready */
volatile uint32_t lvfix_c169_ok = 1;   /* export (crop_rec): C169 allowed (cfg, LV fix ON, EEKO patch, no HDMI / AV, no safety block); 1 already before the first ctl_task tick (module init order is not defined) */
static const uint8_t c169_fo[6] = { 0x20, 0x24, 0x28, 0x2C, 0x38, 0x3C };   /* crop x, y, w, h + H fraction */
static const uint32_t c169_val[6] = { 0u, C169_Y0, C169_W, C169_H, 90u, 119u };
static uint32_t c169_sv[6];            /* native values of the same fields */
static uint32_t c169_mm[5];            /* MMIO at the last init check: 11930 11934 110C0 11590 04010 */
static volatile uint32_t c169_seen = 0, c169_sub = 0, c169_rb = 0, c169_miss = 0, c169_bad = 0, c169_rest = 0, c169_init = 0, c169_bn = 0, c169_ladn = 0, c169_vyp = 0;
static volatile uint32_t c169_app = 0, c169_wt = 0, c169_nb = 0, c169_dis = 0, c169_lad_t = 0, c169_lreq = 0;
static inline uint32_t c169_rw(void) { return (TE2R_BASE + TE2_LCD_I * 0x488u + TE2_LCD_J * 0xE8u) | 0x40000000u; }   /* uncached alias */
static int c169_rb_ok(void)
{
    const uint32_t rw = c169_rw();
    for (int k = 0; k < 6; k++) if ((uint32_t)MEM(rw + c169_fo[k]) != c169_val[k]) return 0;
    return 1;
}
static uint32_t nat_out(void)   /* LCD output height of a native set with a reduced image (C169), 0 = full 720x480 */
{
    if (c169_own && c169_app) return C169_OUT;
    if (hp1_own && hp1_app) return hp1_lcd();   /* HP1 */
    return 0u;
}
int lvfix_raw_partial(void);   /* BLK1 (below) */
static int c169_text(char *b, int n)   /* KONFIG, LVR and events (RAM only) */
{
    return snprintf(b, n, "C169 3x3 16:9 real crop cfg %d can %d want %d owner %d nat %d | seen %d sub %d rb %d miss %d bad %d back %d | patch %x/%x/%x on %d | win %d"
                    " | init %d (11930 %x 11934 %x 110C0 %x 11590 %x 04010 %x) bounce %d LAD %d off %d | K4 N %d Z %d acts %d (a %d b %d c %d) ok %d fail %d row40 %d | BLK1 40p %d",
                    c169_cfg, (int)lvfix_c169_ok, (&crop_mood_c169 && crop_mood_c169()) ? 1 : 0, (int)c169_own, (int)nat_own,
                    (int)c169_seen, (int)c169_sub, (int)c169_rb, (int)c169_miss, (int)c169_bad, (int)c169_rest,
                    (unsigned)MEM(EEKO_CROP_A), (unsigned)MEM(EEKO_L1_A), (unsigned)MEM(EEKO_L2_A), eeko_crop_on, (c169_own && hfr_hist_ok(C169_OUT)) ? 1 : 0,
                    (int)c169_init, (unsigned)c169_mm[0], (unsigned)c169_mm[1], (unsigned)c169_mm[2], (unsigned)c169_mm[3], (unsigned)c169_mm[4],
                    (int)c169_bn, (int)c169_ladn, (int)c169_vyp,
                    (int)K4_N, (int)K4_Z, (int)lvfix_k4[0], (int)lvfix_k4[3], (int)lvfix_k4[4], (int)lvfix_k4[10], (int)lvfix_k4[1], (int)lvfix_k4[2], (int)lvfix_k4[11], lvfix_raw_partial());   /* K4, BLK1 */
}
#define c169_log(now, what) DIAG_LOG(LVFIX_LOG_C169, (now), (uint32_t)(what), 0)   /* log line = kit (c169_log_k), the product only has the tap */
static int c169_on(uint32_t now)   /* take over the native row (1,4) => crop + read-back => patch; 1 = armed */
{
    const uint32_t rw = c169_rw();
    c169_seen++;
    if ((uint32_t)MEM(rw + 0x00u) != C169_W || (uint32_t)MEM(rw + 0x08u) != 1274u || (uint32_t)MEM(rw + 0x18u) != 640u || (uint32_t)MEM(rw + 0x1Cu) != 637u
        || MEM(rw + 0x20u) || MEM(rw + 0x24u) || MEM(rw + 0x28u) || MEM(rw + 0x2Cu) || (uint32_t)MEM(rw + 0x38u) != 3u || (uint32_t)MEM(rw + 0x3Cu) != 4u) { c169_miss++; return 0; }   /* key = native 3x3 1080p (preset g_state2 = m0, measured) */
    for (int k = 0; k < 6; k++) { c169_sv[k] = (uint32_t)MEM(rw + c169_fo[k]); te2_w(rw + c169_fo[k], c169_val[k]); }
    if (!c169_rb_ok()) { for (int k = 0; k < 6; k++) te2_w(rw + c169_fo[k], c169_sv[k]); c169_bad++; return 0; }
    c169_rb++;
    eeko_crop_patch(1);
    if (!eeko_crop_on) { for (int k = 0; k < 6; k++) te2_w(rw + c169_fo[k], c169_sv[k]); c169_bad++; return 0; }   /* EEKO words not clean => do not leave the crop without the patch (726 px, emulated) */
    c169_own = 1; nat_own = NAT_C169; c169_sub++; c169_app = 0; c169_wt = now | 1u; c169_nb = 0; c169_ladn = 0; c169_lreq = 0;
    return 1;
}
static void c169_off(void)   /* patch off (fx40_why 7) => te2 crop back => histogram window back (reverse order = LCD 0x0, emulated) */
{
    fx40_why = 7; eeko_crop_patch(0);   /* fx40_te2_restore does nothing (te2_geo -2 outside FIRE); the fx40 counter = LAD-OFF window as with FIRE */
    const uint32_t rw = c169_rw();
    for (int k = 0; k < 6; k++) te2_w(rw + c169_fo[k], c169_sv[k]);
    hfr_hist_rest();
    c169_own = 0; c169_app = 0; nat_own = 0; lvfix_c169 = 0; c169_lreq = 0; c169_rest++;
}
/* === C169-H: 3x3 16:9 on HDMI 1080 FULL SCREEN (on the LCD this is done by C169 with row (1,4)) ===
 * HDMI runs row (1,0) (mi2 0); in native 3x3 it is 1620x1080 @150,0 (the full 3:2 frame; C169 LCD is disabled on HDMI). The (1,0) set changes
 * only INPUTS of the EEKO derivation, coherently (emulated, every prefix of the order):
 *  variant 1: VIN 1080 + inst1 V 640/640 + inst2 32/32 * 32/32 (bypass) + NV12 window 0,0,1920,1080 (inside the inst1 output; OUT2 size unchanged)
 *     + x 0 => canvas 1920x1080 @0,0 in TOPOLOGY 0 (width 1920 in topology 0 is clean, measured); the band rows = INPUT shifted by 96 develop
 *     lines (hv8 hook FUN_00512c14 +96*3808 B) => develop lines 96..1175 = RAW 133..1212 = 3x3 16:9 recording (like C169 LCD); the read ends
 *     373 184 B before the end of the buffer.
 *  Topology 3 with the native window (0,100,1920,1080) was a removed test variant; the ~1792 px limit of topology 3 was measured.
 * Order (c169h_wt): x, window, VIN, inst1 V, D0, inst2 V, inst2 H LAST => width 1920 (gate C0F04010 04370F00) only with the full set; restore in
 * reverse, x 150 only after the native gate (h3_xpend, h2y_tick). The variant 1 shift only when the gate is 04370F00 and EEKO runs from (1,0)
 * (hv8_tick); restore: shift 0 atomically with the owner BEFORE restoring VIN (shift with VIN 1274 = read of 96 lines past the buffer end).
 * The EEKO crop patch must be OFF (row without LCD crop + patch = LCD branch 0x0, emulated).
 * Canon histogram window on HDMI (0,84,1620,911, measured) lies inside 1920x1080 => unchanged. Write only from ctl_task before the LV restart (crop_rec
 * waits for lvfix_c169 and restarts LV on a crop_mood_c169 change; player via crop_mood_play 2 | 0x2000). Nothing during REC, nothing after the power switch. */
#define C169H_SHIFT (96u * 3808u)   /* variant 1: input shift = 96 lines x pitch of 1904 px (0x59400 B, 32 B aligned) */
#define C169H_GATE  0x04370F00u     /* C0F04010 of the 1920x1080 canvas (on (1,0) only with the target set; native 04370CA8, measured) */
#define C169H_NW    7
static volatile int __attribute__((used, section(".data"))) c169h_cfg = 1;   /* lever (debug kit "3x3 16:9 on HDMI"): 0 OFF, 1 variant 1; not saved; default 1 (verified; with 0, 3x3 16:9 on HDMI shows the full 3:2 frame) */
volatile uint32_t lvfix_c169h = 0;   /* export (lvplay): 1 = variant 1 set (1,0) written and owned => HDMI image = 16:9 band over the full screen; 0 = native */
static volatile uint32_t c169h_own = 0, c169h_live = 0, c169h_livn = 0, c169h_dis = 0, c169h_wt0 = 0, c169h_nb = 0;
static volatile uint32_t c169h_seen = 0, c169h_sub = 0, c169h_rb = 0, c169h_miss = 0, c169h_bad = 0, c169h_rest = 0, c169h_hookf = 0, c169h_bn = 0;
static const uint16_t c169h_wt[C169H_NW][3] = {   /* { offset, native, variant 1 } in ENABLE order (restore in reverse) */
    { 0xDCu,  150u,    0u },   /* x (per frame): native 1620 fits at x 0; back to 150 only after the native gate */
    { 0x5Cu,  100u,    0u },   /* NV12 window y: 0,0,1920,1080 within the inst1 output of 1080 and 1280 lines */
    { 0x08u, 1274u, 1080u },   /* VIN */
    { 0x1Cu,  637u,  640u },   /* inst1 V bypass 640/640 (numerator 640 = native) */
    { 0xD0u,    0u,    0u },   /* canvas topology */
    { 0x50u,   27u,   32u },   /* inst2 V bypass 32/32 */
    { 0x48u,   27u,   32u } }; /* inst2 H bypass 32/32, LAST */
static inline uint32_t c169h_rw(void) { return (TE2R_BASE + TE2_LCD_I * 0x488u) | 0x40000000u; }   /* row (1,0), uncached alias */
static inline int c169h_row10(void) { return *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u) == TE2_LCD_I && *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u) == 0u; }   /* EEKO runs from (1,0) */
static int c169h_is(uint32_t rw, uint32_t col)   /* table words = column col (1 native, 2 variant 1); x is not checked for native (h2y_tick restores it) */
{
    for (int k = col == 1u ? 1 : 0; k < C169H_NW; k++) if ((uint32_t)MEM(rw + c169h_wt[k][0]) != c169h_wt[k][col]) return 0;
    return 1;
}
static int c169h_key(uint32_t rw)   /* native (1,0) 3x3 (EEKO dump), x 150 and no pending x restore (race with h2y_tick), no h2 rows */
{
    return !h2_n && !h3_xpend && c169h_is(rw, 1u) && (uint32_t)MEM(rw + 0xDCu) == 150u && (uint32_t)MEM(rw + 0x00u) == 1904u && (uint32_t)MEM(rw + 0x10u) == 120u
        && (uint32_t)MEM(rw + 0x14u) == 119u && (uint32_t)MEM(rw + 0x18u) == 640u && (uint32_t)MEM(rw + 0x4Cu) == 32u && (uint32_t)MEM(rw + 0x54u) == 32u
        && (uint32_t)MEM(rw + 0x58u) == 0u && (uint32_t)MEM(rw + 0x60u) == 1920u && (uint32_t)MEM(rw + 0x64u) == 1080u && (uint32_t)MEM(rw + 0xD8u) == 1920u && (uint32_t)MEM(rw + 0xE0u) == 0u;
}
static void c169h_back(uint32_t rw)   /* reverse order back to native (every prefix emulated); x 150 only after the native gate */
{
    for (int k = C169H_NW - 1; k >= 1; k--) if ((uint32_t)MEM(rw + c169h_wt[k][0]) != c169h_wt[k][1]) te2_w(rw + c169h_wt[k][0], c169h_wt[k][1]);
    if ((uint32_t)MEM(rw + 0xDCu) != 150u) h3_xpend = 1;
}
static uint32_t c169h_can(void)   /* lever, HDMI 1080 without AV, Crop mood -> HDMI preview Same as LCD / Fill width, LV fix ON, no safety block; variant 1 only with the shift hook */
{
    if (!c169h_cfg || c169h_dis || !lvfix_cfg || lvfix_blocked || fx8_off || !h2_on || hdmi_code < 5 || !(lvfix_ext & 0x15u) || (lvfix_ext & 0x22u)) return 0u;
    if (hv8_ret != 0 && hv8_ret != -99) return 0u;
    return 1u;   /* variant 1 */
}
#define c169h_log(now, what) DIAG_LOG(LVFIX_LOG_C169H, (now), (uint32_t)(what), 0)   /* log line = kit (c169h_log_k), the product only has the tap */
static int c169h_on(uint32_t var)   /* take over the native (1,0) => set var (1 = variant 1) + read-back; 1 = armed */
{
    const uint32_t rw = c169h_rw();
    c169h_seen++;
    if (!c169h_key(rw)) { c169h_miss++; return 0; }
    if (var == 1u) { hv8_ensure(); if (hv8_ret != 0) { c169h_hookf++; c169h_dis = 1; return 0; } }   /* variant 1 without the shift hook = band shifted by 96 lines => native instead */
    for (int k = 0; k < C169H_NW; k++) if ((uint32_t)MEM(rw + c169h_wt[k][0]) != c169h_wt[k][1u + var]) te2_w(rw + c169h_wt[k][0], c169h_wt[k][1u + var]);
    if (!c169h_is(rw, 1u + var)) { c169h_back(rw); c169h_bad++; c169h_dis = 1; return 0; }
    c169h_rb++; c169h_sub++; c169h_own = var; lvfix_c169h = var; c169h_live = 0; c169h_wt0 = (uint32_t)get_ms_clock() | 1u; c169h_nb = 0;
    return 1;
}
static void c169h_off(void)   /* shift 0 atomically together with the owner (hv8_tick no longer restores it) => words back (reverse order) */
{
    {   const int o = cli(); c169h_own = 0; lvfix_c169h = 0; c169h_live = 0; if (hv8_add == C169H_SHIFT) { hv8_add = 0; hv8_chg++; } sei(o); }
    c169h_back(c169h_rw()); c169h_rest++;
}
static uint32_t c169h_shift(uint32_t g)   /* hv8_tick (rl_task 10x/s): does EEKO run with the whole (1,0) set? => live; T0 => shift the input */
{
    const uint32_t live = (c169h_own && lv && !LV_PAUSED && g == C169H_GATE && c169h_row10()) ? 1u : 0u;
    if (live && !c169h_live) c169h_livn++;
    c169h_live = live;
    return (live && c169h_own == 1u) ? C169H_SHIFT : 0u;
}
static void c169h_tick(uint32_t now, uint32_t want)   /* called from c169_tick (ctl_task, outside REC): want = set (0 none / 1 T0 / 2 T3) */
{
    const uint32_t rw = c169h_rw();
    if (c169h_own) {
        if (want != c169h_own) { c169h_off(); c169h_log(now, "OFF (to native)"); return; }
        if (!c169h_is(rw, 1u + c169h_own)) { c169h_bad++; c169h_dis = 1; c169h_off(); c169h_log(now, "(1,0) foreign write => OFF"); return; }
        if (c169h_live || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || !display_is_on() || ps.on || !c169h_row10()) { c169h_wt0 = now | 1u; return; }
        if (c169h_nb < 2u && now - c169h_wt0 >= 1500u) {   /* LV init ran without our set (set written only after the restart) => reinit through the arbiter, as the C169 LCD path */
            c169h_nb++; c169h_wt0 = now | 1u; c169h_log(now, "INIT lost (other gate) => lv_bounce");
            if (lvg_bounce(LVG_BOOT, 0x16Bu, 1)) c169h_bn++;
        }
        return;
    }
    if (want && !c169_own && !eeko_crop_on && c169h_on(want)) c169h_log(now, want == 1u ? "ON T0 (set (1,0) + input shift before init)" : "ON T3 (topology 3, native win)");
}
static void c169_tick(uint32_t now)   /* ctl_task 20x/s (after nat_hist_tick, before ctl_apply) */
{
    const int tgt = (&crop_mood_c169 && crop_mood_c169()) ? 1 : 0;
    if (!tgt) { c169_dis = 0; c169h_dis = 0; }   /* mode change => retry after being disabled by the ladder (c169_lreq 2); C169-H: the same after an error */
    const int ok_lcd = c169_cfg && eekocrop_cfg && lvfix_cfg && !lvfix_ext && !lvfix_blocked && !fx8_off && !c169_dis;
    const uint32_t ok_h = c169h_can();   /* C169-H: on HDMI 1080 instead of the LCD branch (that one requires !lvfix_ext) */
    lvfix_c169_ok = (ok_lcd || ok_h) ? 1u : 0u;
    if (RECORDING) { c169_lreq = 0; return; }   /* the clip's set does not change during REC; a stall during REC is only logged, reinit during REC is impossible (lvg_bounce) */
    c169h_tick(now, tgt ? ok_h : 0u);   /* before the LCD branch */
    const int want = tgt && ok_lcd;
    if (!c169_own) {
        lvfix_c169 = c169h_own ? 1u : 0u;   /* C169-H: set (1,0) prepared (crop_rec cm_c169_wait) */
        if (want && lv && !nat_own && !eeko_crop_on && !c169h_own && c169_on(now)) c169_log(now, "ON (crop te2 + patch before init)");   /* FIRE restores its patch in off_tick before us */
        return;
    }
    if (!want) { c169_off(); c169_log(now, "OFF (to native)"); return; }
    if (c169_lreq) {   /* fx8_step: ch5 stalled 2 s with the C169 patch (LV x1, outside menu and player) */
        const uint32_t q = c169_lreq; c169_lreq = 0;
        if (q == 1u) { c169_ladn = 1; c169_lad_t = now | 1u; c169_wt = now | 1u; c169_log(now, "LAD: ch5 stuck 2 s => lv_bounce + crop"); if (lvg_bounce(LVG_LAD, 0x169u, 1)) c169_bn++; }
        else { c169_dis = 1; c169_vyp++; c169_off(); c169_log(now, "LAD again => C169 OFF until mode change (native + Canon bars per ui.cbars)"); lvg_bounce(LVG_LAD, 0x16Au, 1); }
        return;
    }
    if (!c169_rb_ok()) { c169_bad++; c169_off(); c169_log(now, "te2 (1,4) foreign write => OFF"); return; }
    if (lv && !LV_PAUSED) hfr_hist(C169_OUT);
    lvfix_c169 = (eeko_crop_on && (hfr_hist_ok(C169_OUT) || (!lv && hfr_hw_have))) ? 1u : 0u;   /* LV stopped (Canon menu): the window stays from before */
    if (!lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || !display_is_on()) { c169_wt = now | 1u; return; }   /* verify the init only in a quiet LV x1 (also under the intro screen: the reinit is hidden as with FIRE LVG_BOOT) */
    const uint32_t s = (uint32_t)shamem_read(0xC0F11590u);
    if (s == C169_SIG) {
        if (!c169_app) {
            c169_app = 1; c169_init++;
            c169_mm[0] = (uint32_t)shamem_read(0xC0F11930u); c169_mm[1] = (uint32_t)shamem_read(0xC0F11934u); c169_mm[2] = (uint32_t)shamem_read(0xC0F110C0u);
            c169_mm[3] = s; c169_mm[4] = (uint32_t)shamem_read(0xC0F04010u);
            c169_log(now, "INIT OK (LCD 720x405)");
        }
        if (c169_ladn && now - c169_lad_t >= 8000u) { c169_ladn = 0; c169_log(now, "LAD solved (8 s, no stall)"); }
        return;
    }
    c169_app = 0;
    if (ps.on) { c169_wt = now | 1u; return; }   /* in a player session only the signature (c169_app for the bars), no reinit */
    if (c169_nb < 2u && now - c169_wt >= 1500u) {   /* LV init ran without our row (LV started directly in 3x3 16:9) => reinit through the arbiter */
        c169_mm[3] = s; c169_nb++; c169_wt = now | 1u;
        c169_log(now, "INIT lost (11590 other) => lv_bounce");
        if (lvg_bounce(LVG_BOOT, 0x169u, 1)) c169_bn++;
    }
}
/* === HD7 (02.12.2026): HDMI 1080 in Canon 720p 3x3 HFR (presets 6..9) in the right aspect ratio ===
 * Canon's HDMI row te2 (2,0) [R eeko_main; E emu_hd720.py]: VIN 1280 x 720 (+00/+04, +08/+0C; p5 = 1 in 720p), LCD part V 101/180 (+40/+44), canvas H 27/32
 * (+48/+4C), V 19/30 (+50/+54), pitch 1280 (+D8), x 100 (+DC), y 42 (+E0) => canvas 1080 x 456 @100,42 in the 1280 x 540 HDMI buffer, gate C0F04010 0x01C70870
 * [M FX507/FX509 = E]; the monitor shows the buffer x1.5 / x2 (Canon's 16:9 rectangle 1620 x 912, buffer pixel 0.75). The 3x3 HFR presets develop 1904 x DEV
 * square pixels (DEV 642 native, HP1 B 856 / 963) and Canon shows them as 16:9 => stretched x1.67 vertically (top 59-80 % of the record).
 * Fix = INPUTS of the EEKO derivation only (rule 8), like Canon's own rows: canvas H 32/32 (1280 = full width; inst2 H bypass as (2,4) H 1/1; "+4C >= +48" kept),
 * V 9/20 => canvas 1280 x VIN·9/20, centred: 720 -> 324 (screen 1920 x 648 = 2.963 vs develop 2.966), HP1 B C 960 -> 432 (2.222 vs 2.224), C 1080 -> 486
 * (1.975 vs 1.977) [E: 0 asserts, p5 0 / 1 equal, LCD branch bit-identical with lever 1]. Lever 2 = HP1 B also on HDMI: (2,0) gets the LCD part of HP1 (2,4)
 * (VIN C, +34 0, 27/80) — the TFT branch runs also on HDMI, so the LCD signature checked by hp1_tick is the same, and VIN C never meets 101/180 (538 rows > 480).
 * EEKO takes VIN / ratios only in cmd2 (init), but the placement x / y EVERY frame (FUN_01e1827e) => x / y are written only when they fit BOTH the running canvas
 * (gate) and the next one (written ratios); target y only after the gate shows our canvas, native x 100 only after our canvas is gone (R3, e2_720p_hdmi.py).
 * Histogram window (on HDMI on the canvas; Canon writes 0,0,1080,456 at every init [M FX507]) => while (2,0) is live ours 0,0,1080,min(running, next) - 1 when
 * Canon's lies outside; never saved / restored. Bands: rows of the displayed HDMI buffers outside our canvas keep the
 * previous native image (Canon writes only the canvas, H2 [M FX485]) => black in verified buffers (hd7_band, rl_task, outside REC).
 * Row (2,0) is read only by HDMI 1080 (LCD = (2,4)) => prepared also without HDMI (an HDMI init then starts with our geometry). Written only outside REC, never
 * after the power switch (ctl_task / rl_task sleep). crop_rec waits for lvfix_hd7_te2 == lvfix_hd7_want before the re-init (like HP1).
 * Lever lvfix_hd7_on (.data, not saved): 0 = Canon (default), 1 = aspect fix of Canon's develop, 2 = + HP1 B also on HDMI (with lvfix_hp1_on). */
volatile int __attribute__((used, section(".data"))) lvfix_hd7_on = 0;
volatile uint32_t lvfix_hd7[HD7_N];   /* export (lvtest), indices HD7_* in lvfix_api.h */
volatile uint32_t lvfix_hd7_want = 0, lvfix_hd7_te2 = 0;   /* export (crop_rec cm_hd7_wait): token 0x07000000 | B << 20 | VIN wanted / prepared, 0 = native */
static volatile uint32_t hd7_own = 0, hd7_vin = 720u, hd7_b = 0, hd7_pend = 0, hd7_dis = 0;   /* hd7_pend: placement not yet at its target (also after the restore) */
#define HD7_W  1280u   /* canvas width = HDMI buffer pitch of (2,0) */
#define HD7_BH 540u    /* HDMI buffer rows in 720p */
#define HD7_VN 9u      /* canvas V fraction: 1280 x 0.75 x DEV / 1904 = VIN x 0.4496 */
#define HD7_VD 20u
static inline uint32_t hd7_rw(void) { return (TE2R_BASE + 2u * 0x488u) | 0x40000000u; }   /* te2 (2,0), uncached alias */
static inline uint32_t hd7_h(uint32_t vin) { return vin * HD7_VN / HD7_VD; }
static inline uint32_t hd7_tok(uint32_t b, uint32_t vin) { return 0x07000000u | (b << 20) | vin; }
static inline int hd7_live(void) { return *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u) == 2u && *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u) == 0u; }   /* EEKO runs row (2,0) */
static inline int hd7_hp1ok(void) { return lvfix_hd7_on == 2 && (lvfix_ext & 0x15u) && !(lvfix_ext & 0x22u); }   /* HP1 B allowed on HDMI 1080 (not AV) */
static int hd7_canvas(uint32_t *w, uint32_t *h)   /* running HDMI canvas from the gate while (2,0) is live; 0 = not live (no constraint) */
{
    if (!hd7_live()) { *w = 0; *h = 0; return 0; }
    const uint32_t g = (uint32_t)shamem_read(0xC0F04010u), w2 = g & 0xFFFFu, hh = (g >> 16) + 1u;
    lvfix_hd7[HD7_LGATE] = g;
    if ((w2 == 2160u || w2 == 2560u) && hh <= HD7_BH) { *w = w2 / 2u; *h = hh; }
    else { *w = HD7_W; *h = HD7_BH; lvfix_hd7[HD7_GODD]++; }   /* unknown => the most conservative placement (0, 0) */
    return 1;
}
static void hd7_geo(uint32_t b, uint32_t vin)   /* ratios + VIN for the next init (placement in hd7_place); never VIN > 720 with the LCD part 101/180 */
{
    const uint32_t rw = hd7_rw();
    te2_w(rw + 0x48u, 32u); te2_w(rw + 0x50u, HD7_VN); te2_w(rw + 0x54u, HD7_VD);
    if (b) { te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, HP1_VN); te2_w(rw + 0x44u, HP1_VD); te2_w(rw + 0x08u, vin); te2_w(rw + 0x0Cu, vin); }   /* LCD part first, then VIN */
    else { te2_w(rw + 0x08u, 720u); te2_w(rw + 0x0Cu, 720u); te2_w(rw + 0x40u, 101u); te2_w(rw + 0x44u, 180u); te2_w(rw + 0x34u, 0u); }   /* VIN first, then the LCD part */
    hd7_b = b; hd7_vin = b ? vin : 720u; hd7_pend = 1; lvfix_hd7[HD7_GEO]++;
}
static int hd7_rb(void)   /* read-back of the written geometry */
{
    const uint32_t rw = hd7_rw();
    return (uint32_t)MEM(rw + 0x08u) == hd7_vin && (uint32_t)MEM(rw + 0x0Cu) == hd7_vin && (uint32_t)MEM(rw + 0x34u) == 0u && (uint32_t)MEM(rw + 0x40u) == (hd7_b ? HP1_VN : 101u)
        && (uint32_t)MEM(rw + 0x44u) == (hd7_b ? HP1_VD : 180u) && (uint32_t)MEM(rw + 0x48u) == 32u && (uint32_t)MEM(rw + 0x4Cu) == 32u && (uint32_t)MEM(rw + 0x50u) == HD7_VN
        && (uint32_t)MEM(rw + 0x54u) == HD7_VD && (uint32_t)MEM(rw + 0xD8u) == HD7_W;
}
static int hd7_take(void)   /* key = native (2,0) (placement may still be on its way back) */
{
    const uint32_t rw = hd7_rw();
    if ((uint32_t)MEM(rw + 0x08u) != 720u || (uint32_t)MEM(rw + 0x0Cu) != 720u || (uint32_t)MEM(rw + 0x34u) != 0u || (uint32_t)MEM(rw + 0x40u) != 101u || (uint32_t)MEM(rw + 0x44u) != 180u
        || (uint32_t)MEM(rw + 0x48u) != 27u || (uint32_t)MEM(rw + 0x4Cu) != 32u || (uint32_t)MEM(rw + 0x50u) != 19u || (uint32_t)MEM(rw + 0x54u) != 30u || (uint32_t)MEM(rw + 0xD8u) != HD7_W) { lvfix_hd7[HD7_KEYMISS]++; return 0; }
    hd7_own = 1; lvfix_hd7[HD7_ON]++;
    return 1;
}
static void hd7_off(void)   /* ratios / VIN native (next init); x 100 / y 42 through hd7_place */
{
    const uint32_t rw = hd7_rw();
    te2_w(rw + 0x08u, 720u); te2_w(rw + 0x0Cu, 720u); te2_w(rw + 0x40u, 101u); te2_w(rw + 0x44u, 180u); te2_w(rw + 0x34u, 0u);
    te2_w(rw + 0x50u, 19u); te2_w(rw + 0x54u, 30u); te2_w(rw + 0x48u, 27u);
    hd7_own = 0; hd7_b = 0; hd7_vin = 720u; hd7_pend = 1; lvfix_hd7_te2 = 0; lvfix_hd7[HD7_OFF]++;
}
static void hd7_place(void)   /* x / y inside the running canvas AND the next one (EEKO reads them every frame) */
{
    const uint32_t rw = hd7_rw(), wn = hd7_own ? HD7_W : 1080u, hn = hd7_own ? hd7_h(hd7_vin) : 456u;
    const uint32_t xt = hd7_own ? 0u : 100u, yt = hd7_own ? (HD7_BH - hn) / 2u : 42u;
    uint32_t wr, hr; hd7_canvas(&wr, &hr);
    const uint32_t mw = wr > wn ? wr : wn, mh = hr > hn ? hr : hn;
    const uint32_t x = xt + mw <= HD7_W ? xt : (HD7_W - mw) & ~1u, y = yt + mh <= HD7_BH ? yt : HD7_BH - mh;
    if ((uint32_t)MEM(rw + 0xDCu) != x) { te2_w(rw + 0xDCu, x); lvfix_hd7[HD7_XW]++; }
    if ((uint32_t)MEM(rw + 0xE0u) != y) { te2_w(rw + 0xE0u, y); lvfix_hd7[HD7_YW]++; }
    hd7_pend = x != xt || y != yt;
}
static int hd7_hist(int wr)   /* (2,0) live: Canon histogram window inside the running AND the next canvas; wr = rewrite when outside */
{
    const uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c > 0x20000000u) return 0;
    volatile uint32_t *w = (volatile uint32_t *)(c + 0xA0u);
    uint32_t wr0, hr; hd7_canvas(&wr0, &hr);
    const uint32_t hn = hd7_own ? hd7_h(hd7_vin) : 456u, hm = hr && hr < hn ? hr : hn;
    if (w[0] + w[2] <= 1080u && w[1] + w[3] <= hm) return 1;
    if (!wr) return 0;
    w[0] = 0u; w[1] = 0u; w[2] = 1080u; w[3] = hm - 1u; lvfix_hd7[HD7_HW]++;
    return 1;
}
static inline int hd7_ready(const hp1_set_t *s)   /* hp1_tick on HDMI: (2,0) prepared for this HP1 set (VIN C + LCD part) and the window fits */
{
    return s && hd7_own && hd7_b && hd7_vin == s->c && lvfix_hd7_te2 == hd7_tok(1u, s->c);
}
static void __attribute__((noinline)) hd7_tick(uint32_t now)   /* ctl_task 20x/s after hp1_tick; nothing during REC, nothing after the power switch (ctl_task) */
{
    (void)now;
    {   const volatile uint32_t *st = (const volatile uint32_t *)(0x01E8053Cu | 0x40000000u);
        lvfix_hd7[HD7_MI] = (st[0x10u / 4u] << 16) | (st[0x14u / 4u] & 0xFFFFu); lvfix_hd7[HD7_P5] = st[0x90u / 4u]; }   /* passive: EEKO row + p5 (log) */
    if (RECORDING) return;   /* the clip's geometry stays; no init during REC */
    const int tgt = lvfix_hd7_on && lvfix_cfg && !lvfix_blocked && hfr720();
    static int tgt0 = 0;
    if (tgt != tgt0) { tgt0 = tgt; hd7_dis = 0; }   /* lever / mode change => retry after a disable */
    const uint32_t b = (tgt && hd7_hp1ok() && hp1_own && hp1_cur) ? 1u : 0u, vin = b ? hp1_c() : 720u;
    lvfix_hd7_want = (tgt && !hd7_dis) ? hd7_tok(b, vin) : 0u;
    if (!lvfix_hd7_want) {
        lvfix_hd7_te2 = 0;
        if (hd7_own) hd7_off();
        if (hd7_pend) hd7_place();
        return;
    }
    lvfix_hd7[HD7_SEEN]++;
    if (!hd7_own) {
        if (!hd7_take()) { hd7_dis = 1; lvfix_hd7_te2 = 0; return; }   /* (2,0) not native (foreign state) => Canon until the next change */
        hd7_geo(b, vin);
    } else if (b != hd7_b || vin != hd7_vin) hd7_geo(b, vin);   /* HP1 set latched / released on HDMI */
    if (!hd7_rb()) { lvfix_hd7[HD7_RB]++; hd7_dis = 1; hd7_off(); hd7_place(); return; }   /* foreign write to (2,0) */
    hd7_place();
    const int win = !hd7_live() || hd7_hist(1);
    lvfix_hd7_te2 = win ? lvfix_hd7_want : 0u;
    if (lvfix_hd7_te2) lvfix_hd7[HD7_TOK] = lvfix_hd7_te2;
}
/* HP1 te2 (2,4) = LCD row of Canon 720p x1 [M M0 50 fps "te2 720p d1dc": +08 720, +0C 720, +38/+3C 9/16, +40/+44 101/180]. The two height fields
 * (+08, +0C), the /2 decimation +34 and the V fraction change (FX811 +0C, FX812 +34 and 27/40, see hp1_on). EEKO reads them only in cmd2 at init. Owner nat_own NAT_HP1 (C169 runs only in 1080p). */
static inline uint32_t hp1_rw(void) { return (TE2R_BASE + 2u * 0x488u + 4u * 0xE8u) | 0x40000000u; }   /* uncached alias */
static int hp1_rb_ok(void) { const uint32_t rw = hp1_rw(); return (uint32_t)MEM(rw + 0x08u) == hp1_c() && (uint32_t)MEM(rw + 0x0Cu) == hp1_c() && (uint32_t)MEM(rw + 0x34u) == 0u
                                && (uint32_t)MEM(rw + 0x40u) == HP1_VN && (uint32_t)MEM(rw + 0x44u) == HP1_VD; }
static void hp1_off(void)
{
    const uint32_t rw = hp1_rw();
    te2_w(rw + 0x44u, hp1_sv[2]); te2_w(rw + 0x40u, hp1_sv[1]); te2_w(rw + 0x34u, hp1_sv[4]); te2_w(rw + 0x0Cu, hp1_sv[3]); te2_w(rw + 0x08u, hp1_sv[0]);
    if (hd7_live()) { hfr_hw_have = 0; lvfix_hd7[HD7_HREST]++; } else hfr_hist_rest();   /* HD7: HDMI row (2,0) runs => never Canon's LCD window on the HDMI canvas (Canon rewrites it at the next init) */
    lvfix_hp1_te2 = 0;   /* FX800: disarm (hp1_arm) before the list restore */
    hp1_unrov();   /* FX800: RAM lists rewritten in place back to native together with te2 */
    hp1_own = 0; hp1_app = 0; nat_own = 0; lvfix_hp1_te2 = 0; lvfix_hp1[11]++;
}
static int hp1_on(uint32_t now, const hp1_set_t *set)   /* take over the native (2,4) row => latch the preset's set, C + 27/80 without decimation + read-back */
{
    const uint32_t rw = hp1_rw();
    if ((uint32_t)MEM(rw + 0x08u) != 720u || (uint32_t)MEM(rw + 0x0Cu) != 720u || (uint32_t)MEM(rw + 0x38u) != 9u || (uint32_t)MEM(rw + 0x3Cu) != 16u
        || (uint32_t)MEM(rw + 0x40u) != 101u || (uint32_t)MEM(rw + 0x44u) != 180u || (uint32_t)MEM(rw + 0x34u) != 0u) { lvfix_hp1[12]++; return 0; }   /* key = native 720p row */
    hp1_sv[0] = 720u; hp1_sv[1] = 101u; hp1_sv[2] = 180u; hp1_sv[3] = 720u; hp1_sv[4] = 0u;
    /* VIN in BOTH height fields: EEKO FUN_01e17834 takes the input W = row[p5], H = row[p5 + 2] (p5 = 5th cmd2 argument, state 0x01E8053C +0x90),
     * row (2,4) carries the pair twice (+00/+08 1280/720 and +04/+0C 1280/720), row (1,4) of 1080p only once (+04/+0C = 0) [R ROM eeko_main].
     * FX810: R1 before the EEKO start (deterministic) and still VIN 720 in 720p => p5 = 1 there (+0x0C), +0x08 alone has no effect [M FX811 p5 1, 11590 040004FF].
     * R-B (FX820, constant since HP4): no /2 decimation (+0x34 0; its line memory of 1024 px leaves a band right of LCD x 576 at width 1280 [M FX817/818]),
     * V 27/80 => LCD = C x 27/80 rows (960 -> 324 [M FX826-FX828], 1080 -> 364, 720 -> 243 [E; 243 M FX802]). */
    hp1_cur = set; lvfix_hp1[42] = hp1_tok(set); lvfix_hp1[43] = (hp1_p84() << 16) | 0x100u | set->idx;   /* latch: all set hooks read hp1_cur */
    te2_w(rw + 0x08u, hp1_c()); te2_w(rw + 0x0Cu, hp1_c()); te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, HP1_VN); te2_w(rw + 0x44u, HP1_VD);
    if (!hp1_rb_ok()) { te2_w(rw + 0x44u, 180u); te2_w(rw + 0x40u, 101u); te2_w(rw + 0x34u, 0u); te2_w(rw + 0x0Cu, 720u); te2_w(rw + 0x08u, 720u); lvfix_hp1[12]++; return 0; }
    hp1_own = 1; nat_own = NAT_HP1; hp1_app = 0; hp1_t_on = now | 1u; hp1_wt = now | 1u; hp1_sub0 = lvfix_hp1[2]; lvfix_hp1[10]++;   /* [2] = slot 2 inits seen (59.94 writes no slot) */
    return 1;
}
static void __attribute__((noinline)) hp1_tick(uint32_t now)   /* ctl_task 20x/s (after c169_tick); nothing during REC, nothing after the power switch (ctl_task) */
{
    const hp1_set_t *const ws = (lvfix_hp1_on && is_movie_mode()) ? hp1_tset() : 0;
    static const hp1_set_t *ws0 = 0;
    if (!ws || ws != ws0) hp1_dis = 0;   /* mode / preset / lever change => retry after a disable */
    ws0 = ws;
    const int ok0 = lvfix_cfg && (!lvfix_ext || hd7_hp1ok()) && !lvfix_blocked && !hp1_dis, ok = ok0 && hp1_kseen == 3u;   /* HD7: on HDMI 1080 only with lever lvfix_hd7_on 2 */
    lvfix_hp1_want = (ws && ok) ? hp1_tok(ws) : 0u;
    /* HB1 (02.12.2026, after power-on in Canon 720p HFR the stretched Canon preview needed "2x trash" twice [M FX858: rect 0x0 until a restart]):
     * the LV starts before lvfix => its init is not seen (hp1_kseen 0); after the keys are seen the set applies only from the NEXT init, and at boot
     * nobody restarts LV (crop_rec RS7 does it at a menu close). crop_rec restarts LV (Pause/Resume) while this says an init is needed. */
    lvfix_hp1_need = (!ws || !ok0 || !lv || LV_PAUSED || lv_dispsize != 1 || RECORDING) ? 0u : hp1_kseen != 3u ? 1u
                   : (hp1_own && !hp1_app && hp1_cur == ws && lvfix_hp1_te2 == hp1_tok(ws) && lvfix_hp1[2] == hp1_sub0) ? 2u : 0u;
    if (RECORDING) return;   /* the clip's set does not change during REC */
    if (!hp1_own) {
        lvfix_hp1_te2 = 0;
        if (lvfix_hp1_want && lv && !LV_PAUSED && lv_dispsize == 1 && !nat_own) hp1_on(now, ws);
        if (!hp1_own) return;
    }
    if (!lvfix_hp1_want || ws != hp1_cur) { hp1_off(); return; }   /* other preset => off; the next tick latches its set (crop_rec waits on the token) */
    if (!hp1_rb_ok()) { lvfix_hp1[12]++; hp1_dis = 1; hp1_off(); return; }   /* foreign write to (2,4) */
    if (lv && !LV_PAUSED && !lvfix_ext) hfr_hist(hp1_lcd());   /* HD7: on HDMI the window belongs to the canvas (hd7_hist) */
    lvfix_hp1_te2 = (lvfix_ext ? hd7_ready(hp1_cur) : (hfr_hist_ok(hp1_lcd()) || (!lv && hfr_hw_have))) ? hp1_tok(hp1_cur) : 0u;   /* LV stopped (Canon menu): the window stays; HDMI: (2,0) + window by hd7_tick */
    {   /* check the init only in a quiet LV x1 with the 50 fps readout (FX802: not in the x5 part of a bounce); FX812: count the reason (passive) */
        const uint32_t why = !lv ? 30u : LV_PAUSED ? 31u : lv_dispsize != 1 ? 32u : gui_menu_shown() ? 33u : (!display_is_on() && !lvfix_ext) ? 34u : ps.on ? 35u : 0u;
        const uint32_t r6804 = why ? 0u : (uint32_t)shamem_read(0xC0F06804u);
        if (why || r6804 != hp1_cur->r6804) { if (why) lvfix_hp1[why]++; else { lvfix_hp1[36]++; lvfix_hp1[37] = r6804; } hp1_wt = now | 1u; return; }
    }
    if (lvfix_hp1[2] == hp1_sub0) {   /* no slot 2 init since arming (crop_rec / lvtest restart LV right after) */
        lvfix_hp1[38]++;
        if ((int32_t)(now - hp1_t_on) >= 8000) { lvfix_hp1[14]++; hp1_dis = 1; hp1_off(); }
        return;
    }
    const uint32_t sg = (uint32_t)shamem_read(0xC0F11590u);
    if ((uint32_t)shamem_read(0xC0F08184u) == hp1_p84() && sg == hp1_sig() && (uint32_t)shamem_read(0xC0F118B0u) == hp1_sig8()) {   /* HP4: + LCD output (59.94: 08184 / 11590 native) */   /* FX803 F2: our 08184 AND the LCD input from the fresh te2 (stale EEKO te2 => 0x02CF04FF
                                                                             * = LCD 243 rows < histogram window 344 = LCD hang [M FX802] => native from the next init) */
        if (!hp1_app) {
            hp1_app = 1; lvfix_hp1[13]++; lvfix_hp1[15] = sg;
            lvfix_hp1[16] = (uint32_t)shamem_read(0xC0F1A00Cu); lvfix_hp1[17] = (uint32_t)shamem_read(0xC0F04A10u); lvfix_hp1[18] = sg;
            lvfix_hp1[19] = (uint32_t)shamem_read(0xC0F118B0u); lvfix_hp1[20] = (uint32_t)shamem_read(0xC0F04010u);
            lvfix_hp1[21] = (uint32_t)shamem_read(0xC0F08184u); lvfix_hp1[22] = (uint32_t)shamem_read(0xC0F37A70u); lvfix_hp1[23] = (uint32_t)shamem_read(0xC0F2E03Cu);
            lvfix_hp1[29] = (uint32_t)shamem_read(0xC0F11410u);   /* FACE output size (h-1 << 16 | w-1): FACE2 => 0x011D01AB (428x286) */
            lvfix_hp1[44] = (uint32_t)shamem_read(0xC0F38024u); lvfix_hp1[45] = (uint32_t)shamem_read(0xC0F383DCu); lvfix_hp1[46] = (uint32_t)shamem_read(0xC0F38070u);   /* F2: Canon's own derivation from S */
        }
        return;
    }
    hp1_app = 0; lvfix_hp1[39]++; lvfix_hp1[40] = sg; lvfix_hp1[41] = (uint32_t)shamem_read(0xC0F08184u);
    if ((int32_t)(now - hp1_wt) >= 1500) { lvfix_hp1[15] = sg; lvfix_hp1[14]++; hp1_dis = 1; hp1_off(); }   /* init ran without the whole set => native from the next init */
}
static void nat_bars_tick(uint32_t now)   /* C169 / HFR60: display buffer bars outside the scaled output are black (Canon does not overwrite them); burst after init / menu, then 1x per 2 s */
{
    static uint32_t nb_out = 0, nb_t0 = 0, nb_k = 0;
    static const uint16_t nb_bt[5] = { 0, 150, 400, 800, 1400 };   /* burst schedule (ms after the output change) */
    const uint32_t out = (lv && !LV_PAUSED && lv_dispsize == 1 && !RECORDING && !gui_menu_shown()) ? nat_out() : 0u;   /* also in a player session (as FIRE bars_tick; otherwise stale VRAM stays in the bar) */
    if (!out) { nb_out = 0; return; }
    if (out != nb_out) { nb_out = out; nb_t0 = now | 1u; nb_k = 0; }
    const uint32_t el = now - nb_t0;
    if (nb_k < 5u ? el >= nb_bt[nb_k] : el >= 1400u + 2000u * (nb_k - 4u)) { nb_k++; bars_clear(out); }
}

/* PHOTO MODE GATE: everything rl_task and ctl_task do is for movie mode LiveView. Measured 05.12.2026 (bisect FX889-FX892): with the ML core
 * and all modules except these two loops the stills mode works (LiveView via START/STOP, shutter, back to movie); with either loop running,
 * VIDEO -> PHOTO froze the camera (START/STOP ignored, Err 80 at the shutter, card LED stuck), and switching off any single part of a loop
 * did not help. So outside movie mode both loops only sleep (rl_task keeps the intro end and the lock file). Runtime switch, default 1. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_photo_gate = 1;
static volatile uint32_t photo_skip_ctl = 0, photo_skip_rl = 0;   /* loops skipped in photo mode (log) */
/* Gate edges (rl_task). While the loops sleep in photo mode they miss the LV stop / start and the mode change, so on the way back the
 * LV start logic did not run [M FX893 05.12.: back in movie no KRYT2 episode and no FIRE check, pink frames uncovered; the kit "HANG A"
 * text came from START/STOP pressed in photo mode]. Closing = software only (no HW: that is what broke the stills mode): forget the
 * pending FIRE check and the record-key guard. Opening (back in movie) = the edge trackers see a fresh LV start (lv_prev = 0). */
static volatile uint32_t photo_close_n = 0, photo_open_n = 0, pg_t_close = 0, pg_t_open = 0, pg_pr_was = 0, pg_log = 0;
/* export (crop_rec weak): 1 from the photo gate closing until the cover of the return to movie is up (kryt_tick) - crop_rec keeps Crop mood 1x1
 * native meanwhile, so Canon's first movie LV frames after the return are not composed with the 1x1 set before the cover draws (FX913 06.12.
 * [M]: "a broken piece flashes, then the cover"); 3 s safety release in movie (kryt_tick). RAM only. */
volatile int lvfix_ph_hold = 0;
static void ctl_task(void *unused)
{
    (void)unused;
    uint32_t since = 0, last_flush = 0;
    int ctl_photo = 0;   /* 1 = the photo gate was closed (see lvfix_photo_gate) */
    while (!prod_task_stop || fx_pwr_ev) {   /* after deinit during power-off the task only sleeps (the loop end used to wait for sq_done, which was never set with fx_cg_window 0) */
        uint32_t now = (uint32_t)get_ms_clock();
        if (prod_task_stop) { msleep(50); continue; }
        /* From the power switch event (89 LOCK_OFF / 91 OPEN_SLOT_COVER / 95 START_AS_CHECK) ctl_task ONLY SLEEPS. Writing to HW / Canon RAM
         * until SHUT_REQ (~2.2 s; hist_win_tick, bars_tick, mask_tick, lvfix_off/native_tick, hm_lv_step) while Canon stops LV and turns
         * off the display made the card LED hang (camera hang) more likely, the more activity after the switch (measured 18/18). */
        if (fx_pwr_ev) { msleep(50); continue; }
        if (lvfix_photo_gate && !is_movie_mode()) { photo_skip_ctl++; ctl_photo = 1; msleep(50); continue; }   /* photo mode: our LV work is for movie mode only (see lvfix_photo_gate) */
        if (ctl_photo) { ctl_photo = 0; since = 0; }   /* back in movie mode: the 1x3 session timing starts again, as after an LV stop */
        lm_sync();      /* refresh the current mode table (LM) */
        DIAG_EV(LVFIX_EV_LVG2, now);   /* LVG2 (kit): log-only liveness of the displayed buffer (after the fx_pwr_ev guard above => never called after the power switch) */
        ctl_loops++; lvfix_ctl_n = ctl_loops;   /* ++ BEFORE lvfix_off_tick => +2 = a whole loop with the new target */
        if (lv && IS13V((uint32_t)shamem_read(0xC0F06804u))) {
            if (!since) since = now ? now : 1;
            if (!ctl_since_first) ctl_since_first = since;
        } else since = 0;
        lvfix_off_tick();   /* 1x3 LV fix */
        lvfix_native_tick(now);
        nat_hist_tick();   /* histogram window back when nobody holds te2 (1,4) (after FIRE te2 is restored, before C169 / FIRE preparation) */
        c169_tick(now);   /* C169: 3x3 16:9 real crop (before FIRE preparation) */
        hp1_tick(now);    /* HP1: 3x3 50 fps preview in Canon 720p (te2 (2,4) + histogram before the bounce, init check) */
        hd7_tick(now);    /* HD7: HDMI row (2,0) in 720p HFR (aspect, placement, canvas histogram window) */
        fh_tick(now);     /* FH1: own HIV V-table for HP1 arm B (also during REC) + passive scan of Canon's 720p table */
        if (lv && !fx_pwr_ev) ctl_apply(now, since);   /* also outside 1x3 (table + arming); nothing is armed after the power switch */
        tl_sample(now);
        cpu_sample(now);
        is13_cache = lv && IS13V((uint32_t)shamem_read(0xC0F06804u));
        if (lv) hist_win_tick(pset_armed ? 1 : 0);
        bars_tick(now);
        nat_bars_tick(now);   /* C169 / HFR60 */
        mask_tick(now);
        hm_lv_step(now);
        (void)last_flush;   /* FIO only from the poll: doing it in this task stalled it for 7.8 s (presumably FIO) */
        msleep(50);
    }
}


/* snapshot of the ML console (21x80 ring buffer) without a hook: console_buffer/index taken from the literals of console_puts */
extern void console_puts(const char *str);
extern const char *get_assert_msg(void);
#define CS_W 80u
#define CS_H 21u
static uint32_t cs_buf = 0, cs_idx = 0;
static uint32_t cs_lit(uint32_t f, uint32_t i)
{
    uint32_t ins = MEM(f + 4u * i);
    if ((ins & 0x0F7F0000u) != 0x051F0000u) return 0;
    uint32_t off = ins & 0xFFFu, la = (ins & 0x00800000u) ? f + 4u * i + 8u + off : f + 4u * i + 8u - off;
    uint32_t a = MEM(la);
    return (a < 0x40000u || a > 0x200000u || (a & 3u)) ? 0 : a;
}
static void cs_find(void)
{
    if (cs_buf && cs_idx) return;
    uint32_t f = (uint32_t)&console_puts;
    for (uint32_t i = 0; i < 400u && !cs_buf; i++) {
        uint32_t a = cs_lit(f, i); if (!a) continue;
        uint32_t pr = 0;
        for (uint32_t k = 0; k < CS_W * CS_H; k++) { uint8_t c = *(volatile uint8_t *)(a + k); if (c >= 0x20u && c < 0x7Fu) pr++; }
        if (pr == CS_W * CS_H) cs_buf = a;
    }
    if (!cs_buf) return;
    for (uint32_t i = 0; i < 400u; i++) {
        uint32_t a = cs_lit(f, i); if (!a || a == cs_buf) continue;
        uint32_t v = MEM(a);
        if (v >= 2u && v < CS_W * CS_H) { cs_idx = a; return; }
    }
}
static void cs_write(FILE *f)
{
    cs_find();
    char h[96]; int hn;
    if (!cs_buf || !cs_idx) { hn = snprintf(h, sizeof(h), "\n=== CONSOLE: not found (buf %x idx %x) ===\n", (unsigned)cs_buf, (unsigned)cs_idx); FIO_WriteFile(f, h, hn); return; }
    hn = snprintf(h, sizeof(h), "\n=== CONSOLE ML (last %d lines, oldest first) ===\n", (int)CS_H);
    FIO_WriteFile(f, h, hn);
    const volatile char *cb = (const volatile char *)cs_buf;
    uint32_t row = (MEM(cs_idx) % (CS_W * CS_H)) / CS_W;
    for (uint32_t r = 1; r <= CS_H; r++) {
        uint32_t rr = (row + r) % CS_H, e = CS_W; char t[CS_W + 2];
        while (e > 0 && cb[rr * CS_W + e - 1u] == ' ') e--;
        if (!e) continue;
        for (uint32_t k = 0; k < e; k++) t[k] = cb[rr * CS_W + k];
        t[e] = '\n'; FIO_WriteFile(f, t, e + 1u);
    }
}
/* On REC start, automatically 15 s of recording (ML console history + counters every 1 s), then one write of ML/LOGS/LVRnn.TXT
 * and a notification. Nothing is written while it runs. */
#define RL_HIST 32768u
#define RL_MS   15000u
static char *rl_hist;   /* in the pool allocated at init (not .bss, 32 kB) */ 
 
static volatile int rl_state = 0, rl_last = -1;   /* 0 waiting, 1 recording */
/* === DISABLE THE CANON FLICKER PATH DURING REC (ch4) ===================================================
 * Measured: 71/71 RAW timeouts = the frame before a Canon flicker frame; Flicker_StartPath (ff33bef0, Cartridge table
 * +4) does SetEDmac(4, flickerbuf)+StartEDmac(4) + C0F08B50=1, but ch4 is the ML RAW slurp. Cartridge_Start ff181160
 * calls `(*(MEM(0x263b4+0x18)+4))()`; LVx1 table ROM 0xFF93F198 (0x98 B). In the other modes Canon itself has at +4
 * the stub 0xFF33BB88 (mov r0,#1; bx lr) => during REC point to a RAM copy with this stub; StopPath (+8) stays.
 * Restore after REC. Applies only when the pointer is exactly the LVx1 table. */
#define FLK_PTR   (0x000263B4u + 0x18u)
#define FLK_NOP   0xFF33BB88u
static uint32_t flk_tab[0x98 / 4];
static volatile uint32_t flk_n = 0, flk_rest = 0, flk_cur = 0, flk_cur4 = 0, flk_orig = 0;
static void flk_apply(void)
{
    volatile uint32_t *pp = (volatile uint32_t *)FLK_PTR;
    uint32_t cur = *pp;
    flk_cur = cur;                                  /* what is really there during REC (the LVx1 table did not match exactly) */
    if (cur == (uint32_t)flk_tab || !cur || (cur & 3u)) return;
    flk_cur4 = MEM(cur + 4u);
    if (flk_cur4 != 0xFF33BEF0u) return;            /* +4 must be Flicker_StartPath, otherwise do nothing */
    for (int i = 0; i < 0x98 / 4; i++) flk_tab[i] = MEM(cur + 4u * i);
    flk_tab[1] = FLK_NOP;
    flk_orig = cur;
    *pp = (uint32_t)flk_tab; flk_n++;
}
static void flk_restore(void)
{
    volatile uint32_t *pp = (volatile uint32_t *)FLK_PTR;
    if (*pp == (uint32_t)flk_tab && flk_orig) { *pp = flk_orig; flk_rest++; }
}
static uint32_t cs_sum(volatile uint32_t *a, int n) { uint32_t t = 0; for (int i = 0; i < n; i++) t += a[i]; return t; }
/* === PREVIEW WATCHDOG (Bilal's CheckPreviewRegsValuesAndForce, the 5D3 way) =============================================
 * Bilal (crop_rec.c:3825): idle 10 Hz compares ~35 preview registers and on a deviation overwrites them DIRECTLY (EngDrvOutLV).
 * On the 5D3 a direct output write => EEKO recomputes / rot=0 => here only WATCH (shadow of our set + develop fps) and FIX with a
 * full LV reinit (x5=>x1, like the crop_rec refresh) => our synchronous substitution sets the set coherently. Runs in rl_task
 * (low priority), 1x/s, NOTHING in the STOP->START window. Only outside REC/menu, 1x3+FIRE; watches only registers that are
 * stable while learning. The watchdog is part of Preview guard (mode lvg_eff, fixes only through the arbiter lvg_bounce below). */
#define WD_NR 19
static const uint32_t wd_reg[WD_NR] = { 0xC0F37A70u, 0xC0F37B8Cu, 0xC0F37AD0u, 0xC0F2E02Cu, 0xC0F08548u, 0xC0F08B64u, 0xC0F080B0u,
    0xC0F38024u, 0xC0F383DCu, 0xC0F38070u, 0xC0F38080u, 0xC0F38094u, 0xC0F42014u, 0xC0F4204Cu, 0xC0F08B6Cu, 0xC0F2E03Cu,
    0xC0F0713Cu, 0xC0F07150u, 0xC0F08184u };
static uint32_t wd_good[WD_NR]; static volatile uint32_t wd_mask = 0;
static volatile uint32_t wd_have = 0, wd_okrun = 0, wd_badrun = 0, wd_n = 0, wd_fps = 0, wd_why = 0, wd_why_reg = 0;
void canon_gui_disable_front_buffer(int); void canon_gui_enable_front_buffer(int); void display_off(void); void display_on(void);
static volatile int fb_by_bounce = 0; static volatile uint32_t fb_bounce_until = 0;   /* hide the Canon zoom icon during a reinit */
static volatile uint32_t lb_ph = 0, lb_n = 0;   /* lv_bounce phase (0 = none), number of completed bounces */
/* === ZB3: x1 REQUEST OF THE ZOOM BOUNCE ONLY AFTER CANON HAS FINISHED x5 ===============================================
 * PropMgr delivers PROP_LV_DISPSIZE to all subscribers immediately (ML ack measured 13-37 ms),
 * but Gmt only SAVES an x1 request during an unfinished x5 change (GMTState 5) (gmtSaveModeChangeEvent, +0xAD4 |= 1) and runs it
 * 4 VD after the done mask 0x13 => crop_rec update_patch and lvfix see ds 1 ~150-250 ms before Canon starts x1 (the only part of
 * the bounce that differs from a native zoom-out).
 * Gate: instead of a fixed 100 ms wait for predicate P_x1 (lvfix_zb.h zb_px1) 2x in a row (every 10 ms), min 100 ms, cap
 * 1000 ms => then x1 anyway (= old behaviour). Only reads Canon RAM (no write, hook or MMIO). Address self-check (zb_adr: state
 * object matrix + COM_ACT handlers from ROM) fails => the gate is not used (plain 100 ms). Waits only where msleep already runs
 * (lvg_bounce in rl_task / lvplay task; crop_rec cm_lv_apply_menu in shoot_task / lvplay task), never in PropMgr / GuiMainTask
 * (a Canon GUI/prop task must not block); power switch / SHUT_REQ => stop waiting at once without further reads,
 * end of LV / REC => stop waiting. Always on (former switch lvfix_zb_gate, constant since FX884 [M ZBS ABAB, STABLE_14 gate]); cap 1000 ms
 * + fallback to the old behaviour.
 * Counters lvfix_zb[] (lvfix_api.h ZB_*), ZB3 segment in KONFIG (lvg_konfig). Bounce phases go to the kit
 * (lvfix_zb_ph -> hooks.ev; nothing without the kit). */
#include "lvfix_zb.h"
volatile uint32_t lvfix_zb[ZB_N] = { 0 };   /* bounce ack/ms + gate counters (read by lvdbg, lvtest ZBS via weak) */
volatile int __attribute__((used, section(".data"))) lvfix_lvg_stress = 0;   /* ZBS test-only: 1 = the LVG_MAX_MIN cap does not apply to source TEST (set only by lvtest ZBS, 0 at the end) */
void lvfix_zb_ph(int src, int ph)   /* export, crop_rec weak: bounce phase 0 before x5, 1 after x5 wait, 2 before x1, 3 after x1 wait => kit (nothing without the kit) */
{
    if (fx_pwr_ev || ml_shutdown_requested) return;   /* nothing after the power switch */
    DIAG_EV(LVFIX_EV_ZB | ((ph & 0xF) << 16) | ((src & 0xF) << 20), (uint32_t)get_ms_clock());
}
int lvfix_zb_wait_x1(int min_ms, int max_ms)   /* ZB3 (export, crop_rec weak): -1 = gate not used (caller waits the old way), otherwise ms waited */
{
    lvfix_zb[ZB_GSEEN]++; lvfix_zb[ZB_GW] = 0;
    if (fx_pwr_ev || ml_shutdown_requested || !lv || RECORDING) { lvfix_zb[ZB_GAB]++; lvfix_zb[ZB_GR] = ZBG_AB; return -1; }
    {   const char *tn = get_current_task_name();
        if (!tn || streq(tn, "PropMgr") || streq(tn, "GuiMainTask")) { lvfix_zb[ZB_GAB]++; lvfix_zb[ZB_GR] = ZBG_TASK; return -1; } }   /* never block a Canon task */
    const uint32_t bad = zb_adr(); lvfix_zb[ZB_ADR] = bad;
    if (bad) { lvfix_zb[ZB_GADR]++; lvfix_zb[ZB_GR] = ZBG_ADR; return -1; }
    lvfix_zb[ZB_GSUB]++;
    const uint32_t t0 = (uint32_t)get_ms_clock(); uint32_t run = 0, dt = 0; int r = ZBG_TO; struct zb_st s;
    for (;;) {
        msleep(10);
        if (fx_pwr_ev || ml_shutdown_requested) { r = ZBG_AB; break; }   /* power switch: leave at once, read nothing more */
        dt = (uint32_t)get_ms_clock() - t0;
        if (!lv || RECORDING) { r = ZBG_AB; break; }
        zb_read(&s, 0); run = zb_px1(&s) ? run + 1u : 0u;
        if (run >= 2u && dt >= (uint32_t)min_ms) { r = ZBG_OK; break; }
        if (dt >= (uint32_t)max_ms) break;
    }
    lvfix_zb[ZB_GW] = dt; lvfix_zb[ZB_GR] = (uint32_t)r;
    if (r == ZBG_OK) lvfix_zb[ZB_GOK]++; else if (r == ZBG_TO) lvfix_zb[ZB_GTO]++; else lvfix_zb[ZB_GAB]++;
    if (dt > lvfix_zb[ZB_GMAX]) lvfix_zb[ZB_GMAX] = dt;
    return (int)dt;
}
static volatile uint32_t lvg_last_t = 0, lvg_last_src = 0xFFu, lvg_ring[8], lvg_ri = 0, lvg_dmask = 0, lvg_chk_t = 0, lvg_chk_src = 0;
#define lvg_log(now, src, why, what) DIAG_LOG(LVFIX_LOG_LVG | (int)(((uint32_t)(src) & 0xFFu) << 8), (now), (why), (uint32_t)(what))   /* the log line is in the kit (lvg_log_k), the product only has the tap */
static int lvg_gate(int src, uint32_t now)   /* budget (without LV state): 1 = allowed; a refusal is counted once per source episode */
{
    const uint32_t bit = 1u << src, k = LVG_MAX_MIN;   /* 1..8 */
    uint32_t r = 0;   /* 1 = gap since the last reinit, 2 = cap per minute */
    if (lvg_last_t && (src != (int)lvg_last_src || src == LVG_WD) && (int32_t)(now - lvg_last_t) < (int32_t)LVG_GAP_MS) r |= 1u;
    if (lvg_ri >= k && (int32_t)(now - lvg_ring[(lvg_ri - k) & 7u]) < 60000) r |= 2u;
    if (src == LVG_TEST && lvfix_lvg_stress) { lvfix_zb[ZB_SSEEN]++; if (r & 2u) { r &= ~2u; lvfix_zb[ZB_SSUB]++; } }   /* ZBS: test-only switch lifts the per-minute cap only for TEST (the 5 s gap from another source still applies) */
    if (!r) { lvg_dmask &= ~bit; return 1; }
    lvg_dn[src]++;
    if (!(lvg_dmask & bit)) { lvg_dmask |= bit; lvfix_tev[LT_LVG_DENY]++; lvg_log(now, src, r, "DEFERRED (budget: 1 gap after reinit, 2 cap per minute)"); }
    return 0;
}
static int lvg_bounce(int src, uint32_t why, int nat)   /* nat = 1 also in native LV without lvfix (ladder off; PL_HW_ON is 0 there) */
{
    if (fx_pwr_ev || ml_shutdown_requested) return 0;   /* nothing after the power switch (fx_pwr_ev or SHUT_REQ) */
    if ((!PL_HW_ON && !nat) || RECORDING || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || lb_ph) return 0;   /* also a reinit after playback in native mode */
    uint32_t now = (uint32_t)get_ms_clock();
    if (!lvg_gate(src, now)) return 0;
    lvg_log(now, src, why, "REINIT (state pre)");
    if (!fb_by_bounce) { canon_gui_disable_front_buffer(0); fb_by_bounce = 1; }
    fb_bounce_until = (uint32_t)get_ms_clock() + 1300u;
    lb_ph = 1; gui_uilock(UILOCK_EVERYTHING);
    lvfix_zb[ZB_SRC] = (uint32_t)src; lvfix_zb[ZB_WHY] = why;
    lb_ph = 2; lvfix_zb_ph(src, 0); uint32_t zt = (uint32_t)get_ms_clock(); int z = 5;   /* bounce ack + ms of both waits + phases for the kit */
    lvfix_zb[ZB_A5] = (uint32_t)prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000); lvfix_zb[ZB_M5] = (uint32_t)get_ms_clock() - zt; lvfix_zb_ph(src, 1);
    lb_ph = 3; if (lvfix_zb_wait_x1(100, 1000) < 0) msleep(100);   /* x1 only after Canon has finished x5 (ZB3; gate off / addresses do not match => fixed 100 ms) */
    lvfix_zb_ph(src, 2);
    lb_ph = 4; zt = (uint32_t)get_ms_clock(); z = 1;
    lvfix_zb[ZB_A1] = (uint32_t)prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000); lvfix_zb[ZB_M1] = (uint32_t)get_ms_clock() - zt;
    lvfix_zb[ZB_TO] += (lvfix_zb[ZB_A5] ? 0u : 1u) + (lvfix_zb[ZB_A1] ? 0u : 1u); lvfix_zb[ZB_N0]++; lvfix_zb_ph(src, 3);
    lb_ph = 5; gui_uilock(UILOCK_NONE); lb_ph = 0; lb_n++;
    wd_have = 0; wd_okrun = 0; wd_badrun = 0;   /* learn again after the reinit */
    now = (uint32_t)get_ms_clock() | 1u;
    lvg_last_t = now; lvg_last_src = (uint32_t)src; lvg_ring[lvg_ri & 7u] = now; lvg_ri++;
    lvg_n[src]++; lvfix_tev[LT_LVG]++; lvg_chk_t = now; lvg_chk_src = (uint32_t)src;
    return 1;
}
static int lvg_api_bounce(void) { return lvg_bounce(LVG_PLAY, 0, 0); }   /* api->lv_bounce (lvplay: return to 1x3 without a healthy FIRE within 3.5 s) */
int lvfix_zbs_bounce(uint32_t why) { return lvg_bounce(LVG_TEST, why, 1); }   /* ZBS (lvtest weak): bounce from source TEST through the arbiter (also in native / 3x3); 1 = done, 0 = refused */
static void lvg_tick(uint32_t now)   /* rl_task: result of the last reinit */
{
    if (!lvg_chk_t || (int32_t)(now - lvg_chk_t) < (int32_t)LVG_CHK_MS) return;
    const int src = (int)lvg_chk_src;
    if (!lv || LV_PAUSED || RECORDING || lv_dispsize != 1 || gui_menu_shown() || ps.on) {
        if ((int32_t)(now - lvg_chk_t) > 10000) { lvg_chk_t = 0; lvg_log(now, src, 0, "after: no result (menu / REC / zoom / player)"); }
        return; }
    lvg_chk_t = 0;
    if (!lvfix_on) { lvg_log(now, src, 0, "after: native (LAD-OFF reports)"); return; }
    if (fire_healthy()) { lvfix_tev[LT_LVG_OK]++; lvg_fail_run = 0; lvg_log(now, src, 0, "after: FIRE OK"); }
    else { lvg_bad++; lvg_fail_run++; lvg_log(now, src, 0, "after: FIRE BAD"); }
}
/* SWP1 (FX885, 04.12.2026, at power-off the sensor-cleaning icon is often missing, sometimes only a black screen - for a long time).
 * PASSIVE: RAM reads only (no MMIO, no Canon writes, no hook, no task, no patch slot),
 * from rl_task 1x/s; nothing after the power switch (rules 1/2: not even a read). Canon state verified in ROM 5D3 1.2.3 (04.12.):
 *   power-off IDLEHandler ev 95 param 2 @FF35EDAC: FF1980E0 = MEM(0x26700 + 0x244) mode == 1, FF198210 = MEM(0x26700 + 0x24C) status == 0,
 *   otherwise no cleaning; base [0xFF197EA0] = 0x26700. IsPossibleActiveSweep FF5D606C -> ASCheckOverrun FF5D5F44: struct [0xFF5D6194] = 0x36300,
 *   [-1] 0x362FC timer state (7 = free; data image ROM 0xFFA26ABC = 7, then 4 / 3 / 10 / 60 = count limit / short s / long s / reset s).
 *   Last cleaning record (prop 0x02070002, GUI_SetASDoneRecord FF19821C from Report_ActiveSweep_End FF5D60E0): T = MEM(0x26B00 + 0x84),
 *   C = MEM(0x26B00 + 0x88); base [0xFF198460] = 0x26B00. Canon clock (seconds, the time base of T): FUN_00008DF0 -> FUN_00008910 reads
 *   ((uint32_t *)MEM(0x890C))[3] - logged as a 6th RAM read only when the pointer is plausible.
 * One BOOTFIX line for the first sample (boot) and one per change of any value, with ms since boot + RTC; events kept in RAM (32) and
 * written when fio_ok() (not during REC / 6 s after the record key) - the time is the sample time. */
#define SWP_N 32u
static const uint32_t swp_adr[5] = { 0x00026944u, 0x0002694Cu, 0x000362FCu, 0x00026B84u, 0x00026B88u };   /* mode, status, overrun timer, T, C */
static uint32_t swp_ev[SWP_N][8];   /* ms, 5 values, Canon clock, RTC ddhhmmss */
static uint32_t swp_seen[5], swp_n = 0, swp_w = 0, swp_t1 = 0, swp_lost = 0;
static uint32_t swp_cclk(void)   /* Canon seconds clock (time base of T), RAM read only; 0xFFFFFFFF = pointer not plausible */
{
    const uint32_t p = MEM(0x0000890Cu);
    return (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? MEM(p + 0xCu) : 0xFFFFFFFFu;
}
static void swp_step(uint32_t now)   /* rl_task */
{
    if (fx_pwr_ev || ml_shutdown_requested) return;   /* rules 1/2: nothing after the power switch (not even a read) */
    if (!swp_t1 || now - swp_t1 >= 1000u) {
        swp_t1 = now | 1u;
        uint32_t v[5]; int chg = !swp_n && !swp_lost;
        for (int k = 0; k < 5; k++) { v[k] = MEM(swp_adr[k]); if (v[k] != swp_seen[k]) chg = 1; swp_seen[k] = v[k]; }
        if (chg) {
            if (swp_n < SWP_N) {
                uint32_t *e = swp_ev[swp_n];
                struct tm t; LoadCalendarFromRTC(&t);
                e[0] = now; for (int k = 0; k < 5; k++) e[1 + k] = v[k]; e[6] = swp_cclk();
                e[7] = (uint32_t)(t.tm_mday * 1000000 + t.tm_hour * 10000 + t.tm_min * 100 + t.tm_sec);
                swp_n++;
            } else swp_lost++;
        }
    }
    if (swp_w < swp_n) {   /* one line per tick */
        FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");   /* fio_append: Log to card + fio_ok() */
        if (!f) return;
        const uint32_t *e = swp_ev[swp_w];
        char b[320];
        int n = snprintf(b, sizeof(b), "t=%d SWP1 %s #%d (cisteni senzoru, jen cteni RAM): rezim %d stav %d pojistka %d | posledni cisteni T %d C %d | Canon cas %d (T pred %d s) | RTC den %d %d:%02d:%02d | ztraceno %d\n",
                               (int)e[0], swp_w ? "zmena" : "boot", (int)swp_w, (int)e[1], (int)e[2], (int)e[3], (int)e[4], (int)e[5], (int)e[6], (int)(e[6] - e[4]),
                               (int)(e[7] / 1000000u), (int)(e[7] / 10000u % 100u), (int)(e[7] / 100u % 100u), (int)(e[7] % 100u), (int)swp_lost);   /* 15 conversions = 15 arguments */
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        FIO_WriteFile(f, b, n); FIO_CloseFile(f);
        swp_w++;
    }
}
static volatile uint32_t hf_kind, hf5_seen, hf5_sub, hf5_reset, hf_nsl, hf_sub, hf_bad;   /* described at hflat_sed (printed in KONFIG) */
static void rov_hook(uint32_t *regs, uint32_t *stack, uint32_t pc); static void engio_hook(uint32_t *regs, uint32_t *stack, uint32_t pc);   /* ADR1 (defined at the install) */
static int lvg_konfig(char *b, int n)   /* LVG1: configuration + counters (KONFIG at start, LVR header) */
{
    int r = snprintf(b, n, " | LVG1 Preview guard mode %d active %d (0 OFF 1 Log-only 2 ON; kit %d) gap %d ms cap %d/min watch %d/LV check %d ms | reinit %d ok %d bad %d deferred %d detect %d giveup %d retrain %d test %d",
                     (int)lvg_mode, lvg_eff(), (int)lvfix_dbgkit, (int)LVG_GAP_MS, (int)LVG_MAX_MIN, (int)LVG_WD_MAX, (int)LVG_CHK_MS,
                     (int)lvfix_tev[LT_LVG], (int)lvfix_tev[LT_LVG_OK], (int)lvg_bad, (int)lvfix_tev[LT_LVG_DENY], (int)lvfix_tev[LT_LVG_DET], (int)lvfix_tev[LT_LVG_GIVEUP], (int)lvg_relearn, (int)wd_test_n);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | LVG2 display liveness (log-only, lever %d): samples %d, stalls >= 1 s %d (last %d ms), max %d ms (set %d, in REC %d, t %d), no address %d",
                  (int)lvg2_on, (int)lvg2_n, (int)lvg2_ge1s, (int)lvg2_last_ms, (int)lvg2_max, (int)lvg2_last_w, (int)lvg2_last_rec, (int)lvg2_last_t, (int)lvg2_noaddr);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | src BOOT/PR/LAD/OFF/WD/PLAY/TEST reinit %d/%d/%d/%d/%d/%d/%d ref %d/%d/%d/%d/%d/%d/%d",
                  (int)lvg_n[0], (int)lvg_n[1], (int)lvg_n[2], (int)lvg_n[3], (int)lvg_n[4], (int)lvg_n[5], (int)lvg_n[6],
                  (int)lvg_dn[0], (int)lvg_dn[1], (int)lvg_dn[2], (int)lvg_dn[3], (int)lvg_dn[4], (int)lvg_dn[5], (int)lvg_dn[6]);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | HP1F fast path: armed calls %d fast %d index %d full %d windows %d canary %d miss %d | engio prefilter frames %d filtered %d",
                  (int)lvfix_hp1f[1], (int)lvfix_hp1f[2], (int)lvfix_hp1f[3], (int)lvfix_hp1f[4], (int)lvfix_hp1f[5], (int)lvfix_hp1f[6], (int)lvfix_hp1f[7],
                  (int)lvfix_hp1f[11], (int)lvfix_hp1f[12]);   /* 9 conversions = 9 arguments */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | R59 diag switch %d: 720p STOP %d START %d (last %d us) timing frames %d (last rov hook %d us)",
                  (int)lvfix_r59_on, (int)lvfix_r59[1], (int)lvfix_r59[2], (int)lvfix_r59[3], (int)lvfix_r59[5], (int)lvfix_r59[7]);   /* 6 conversions = 6 arguments */
    if (r > n - 1) r = n - 1;
    /* ADR1 (FX872): where this boot placed lvfix (the module block shifts per boot: +0xC0 FX836 -> FX841, high layout ~0xCA0000)
     * = only entries whose address is taken anyway (patched hooks / BL target) + a .bss / .data anchor; every other symbol offline: nm lvfix.mo + offset.
     * Cache set (32 B line, 8 kB way: bits 12..5) of each hot entry for the I-cache hypothesis HB. */
    r += snprintf(b + r, n - r, " | ADR1 rov_hook %x engio_hook %x es_gate %x s720 %x hp1_on %x | set %d %d %d",
                  (unsigned)(uint32_t)&rov_hook, (unsigned)(uint32_t)&engio_hook, (unsigned)(uint32_t)&es_gate, (unsigned)(uint32_t)lvfix_s720, (unsigned)(uint32_t)&lvfix_hp1_on,
                  (int)(((uint32_t)&rov_hook >> 5) & 0xFFu), (int)(((uint32_t)&engio_hook >> 5) & 0xFFu), (int)(((uint32_t)&es_gate >> 5) & 0xFFu));   /* 8 conversions = 8 arguments */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | AC720 constant (FX875: crop_rec ADTG cache in 720p HFR LV x1)");
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | AD0 37AB8 width = IN-A (crop_rec FX938, 1x1 33K / CENTER_Z native Centre): lists %d replaced %d direct %d",
                  &crop_ad0_n[0] ? (int)crop_ad0_n[0] : -1, &crop_ad0_n[0] ? (int)crop_ad0_n[1] : -1, &crop_ad0_n[0] ? (int)crop_ad0_n[2] : -1);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | HFLAT5 Hiv H Flat in x5 (X0 / 3.5K + 1x1 33K FX933, 12-8 b in REC): tables seen %d replaced %d slots %d kind %d again %d | x1 replaced %d wrong %d",
                  (int)hf5_seen, (int)hf5_sub, (int)hf_nsl, (int)hf_kind, (int)hf5_reset, (int)hf_sub, (int)hf_bad);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FACE1 image lvface in x5: set %d restored %d ROM mismatch %d size unknown %d | last develop %dx%d row %x / %x",
                  (int)face1_set, (int)face1_rest, (int)face1_bad, (int)face1_miss, (int)(face1_cur >> 16), (int)(face1_cur & 0xFFFFu), (unsigned)face1_rb, (unsigned)face1_rb2);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | ZB3 gate x1 (lvg_stress %d): calls %d used %d ok %d cap %d aborted %d addr mismatch %d (mask %x) | last %d ms result %d max %d ms | stress seen %d cancelled %d | bounce %d timeouts %d last x5 %d/%d ms x1 %d/%d ms",
                  (int)lvfix_lvg_stress, (int)lvfix_zb[ZB_GSEEN], (int)lvfix_zb[ZB_GSUB], (int)lvfix_zb[ZB_GOK], (int)lvfix_zb[ZB_GTO], (int)lvfix_zb[ZB_GAB], (int)lvfix_zb[ZB_GADR],
                  (unsigned)lvfix_zb[ZB_ADR], (int)lvfix_zb[ZB_GW], (int)lvfix_zb[ZB_GR], (int)lvfix_zb[ZB_GMAX], (int)lvfix_zb[ZB_SSEEN], (int)lvfix_zb[ZB_SSUB],
                  (int)lvfix_zb[ZB_N0], (int)lvfix_zb[ZB_TO], (int)lvfix_zb[ZB_A5], (int)lvfix_zb[ZB_M5], (int)lvfix_zb[ZB_A1], (int)lvfix_zb[ZB_M1]);   /* 19 conversions = 19 arguments */
    if (r > n - 1) r = n - 1;
    /* SWP1 at the end: the LVR header line (768 B) is already full, nothing earlier is displaced */
    r += snprintf(b + r, n - r, " | SWP1 pasivni ano (cisteni senzoru, jen cteni RAM): udalosti %d zapsano %d ztraceno %d", (int)swp_n, (int)swp_w, (int)swp_lost);   /* 3 conversions = 3 arguments */
    if (r > n - 1) r = n - 1;
    return r;
}
static volatile uint32_t fx5_n = 0;
static void fx5_step(uint32_t now)
{
    if (!lvfix_on || !pset_armed || RECORDING || !lv || LV_PAUSED || ps.on || ser_on || lv_dispsize != 1) return;
    if (!IS13V((uint32_t)shamem_read(0xC0F06804u))) return;
    static const uint32_t rr[4] = { 0xC0F08B64u, 0xC0F37AD0u, 0xC0F08B6Cu, 0xC0F2E03Cu }, nat[4] = { 0x525u, 0x525u, 0x51Eu, 0x51Du };
    uint32_t bad = 0, v84 = (uint32_t)shamem_read(0xC0F08184u);
    for (int k = 0; k < 4; k++) if (((uint32_t)shamem_read(rr[k]) >> 16) == nat[k]) bad |= 1u << k;
    if (v84 == LM->nat->p84) bad |= 16u;
    if (!bad) return;
    uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
    if (!sb) return;
    if (bad & 15u) x4_force();
    if (bad & 16u) { uint32_t t = stair_cur; *(volatile uint32_t *)0xC0F08184u = t; *(volatile uint32_t *)((0xC0F08184u & 0x3FFFFu) | sb) = t; }
    fx5_n++;
    if (fx5_n <= 20u && fio_ok()) {
        FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
        if (f) { char b[160]; int n = snprintf(b, sizeof(b), "t=%d FX5 fix #%d mask %x (1=08B64 2=37AD0 4=08B6C 8=2E03C 16=08184) 8184 was %x | fz %d full/s %d\n",
                                               (int)now, (int)fx5_n, (unsigned)bad, (unsigned)v84, (int)wd_frozen, (int)dv_s_full);
                 FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
    }
}
/* On the POWER-OFF REQUEST (prop PROP_TERMINATE_SHUT_REQ = 0, the ML core calls it synchronously before LV stops) restore
 * the EEKO patch and all te2 fields the crop path changes (inst1, crop, H decimation/fraction, topology) AT ONCE. Doing it later
 * from fx8_step (5x/s) was too late: LV stopped in a non-standard EEKO configuration and the power-off did not complete (camera hang). */
static void fx40_te2_restore(void)   /* crop geometry in te2 back to the saved FIRE state (from fx_crop_undo) */
{
    if (te2_geo == -2) return;
    for (uint32_t i = 0; i < te2s_n; i++) {
        uint32_t rw = te2s_rw[i];
        const int hd = h4_fx40_row(rw);   /* HDMI row (1,0)/(1,1): canvas in the park position, inst1/D0 set by h2_fix */
        if (!hd) { te2_w(rw + 0x10u, te2s_w[i][14]); te2_w(rw + 0x14u, te2s_w[i][15]); te2_w(rw + 0x18u, 1u); te2_w(rw + 0x1Cu, 1u); }
        te2_w(rw + 0x20u, te2s_w[i][6]); te2_w(rw + 0x24u, te2s_w[i][7]); te2_w(rw + 0x28u, te2s_w[i][8]); te2_w(rw + 0x2Cu, te2s_w[i][9]);
        te2_w(rw + 0x30u, te2s_w[i][10]); te2_w(rw + 0x38u, te2s_w[i][11]); te2_w(rw + 0x3Cu, te2s_w[i][12]); if (!hd) te2_w(rw + 0xD0u, te2s_w[i][13]);
        te2_w(rw + 0x34u, DSQ_DECIM); te2_w(rw + 0x40u, DSQ_NUM); te2_w(rw + 0x44u, DSQ_DEN);   /* V back to the FIRE desqueeze (the crop path also changes V) */
    }
    h2_fix();   /* HDMI row canvas ratios to the restored LCD fields (shared decimation (1,2)/(1,3)) (emulated) */
    te2_geo = -2; lcd_out = 0;
}
/* lvfix owns the POWER SWITCH HOOK (ML allows only 1 hook per address).
 * The power switch event (95/91/89) arrives while LV is still LIVE, before Canon stops LV => restore the EEKO crop + te2 synchronously
 * (RAM writes only, no waiting/FIO: a Canon GUI hook must not block), then the player (cl->power => pl_fast_stop).
 * Doing it from fx8_step at 5x/s via ml_shutdown_requested was too late (camera hang after power-off). */
extern int handle_common_events_startup(struct event * event);
static void rl_task(void *unused);
static volatile uint32_t fx_pwr_ev = 0;
static volatile int fx94_as0 = -1;   /* values before the write => FIOGRD header (the effective configuration is logged) */
extern int config_autosave, module_autoload_disabled;
/* the first instruction must be relocatable (push / str lr / tst imm), otherwise do NOT install the hook (ret -2) */
static int fg_safe(uint32_t ins) { return (ins & 0xFFFF0000u) == 0xE92D0000u || ins == 0xE52DE004u || (ins & 0xFFF00000u) == 0xE3100000u; }
extern int GetBatteryLevel(void), GetBatteryPerformance(void);
static volatile uint32_t apo_seen = 0, apo_last = 0xFFFFFFFFu, apo_zero = 0, apo_93 = 0;   /* auto power off counters (described at fx_pwr_enter) */
/* HDMI stall check (described at bs_hdmi_stall): switch and counters (here because of KONFIG) */
static const uint32_t bs_hdmi_chk = 1;
static volatile uint32_t hv2_live = 0, bs_hdmi_n = 0, bs_hdmi_dead = 0;   /* changes of the EDMAC0 end (ho1_tick, never reset); reinits because of HDMI; checks with dead HDMI */
/* CARD GATE: after the power switch ML must not touch the card. Measured: Auto cleaning Disable (Canon closes the card right
 * after the power switch) + a card write (FIOGRD within 200 ms + HP timer) = 6/6 failures (card LED hang / next boot only top LCD),
 * without that write 1/7; the remaining cases always had ANOTHER source (SD 160 MHz lock / ML core .cfg at SHUT_REQ) => mechanism =
 * ANY ML card operation at the moment Canon closes the card.
 * ALL modules (also lua, mlv_lite, mlv_play, silent...) and the ML core access the card ONLY through the FIO_* of the ML core (nm -u of all .mo)
 * and the core calls Canon FIO EXCLUSIVELY through veneers "ldr pc,[pc,#-4]; .word <stub>": each stub has EXACTLY 1 literal in autoexec.bin
 * (base 0x693B0 = RESTARTSTART 0x69500 - header 0x150). => Rewriting 10 literals to our gates = the only place every ML card access
 * MUST pass. Before the power switch the gate only counts and calls Canon (same registers r0-r3, max 4 arguments);
 * from the power switch on (outside REC) it returns an error WITHOUT calling Canon (open/create PTR_INVALID => the core returns 0;
 * others -1; FindFirst IS_ERROR). CloseFile and FindClose are deliberately NOT blocked (open files must still be cleaned up).
 * No hook/timer/write: only a data patch at boot. */
#define KG_N 10
static const uint32_t kg_tgt[KG_N] = { 0xFF30E470u, 0xFF30E3B4u, 0xFF30E764u, 0xFF30E5C4u, 0xFF30E51Cu,
                                       0xFF30F070u, 0xFF30F638u, 0xFF30F72Cu, 0xFF30E990u, 0xFF30E674u };
static uint32_t kg_lit[KG_N]; static int kg_ret[KG_N] = { -99, -99, -99, -99, -99, -99, -99, -99, -99, -99 };
static volatile uint32_t kg_on = 0;                 /* 1 = from the power switch, 2 = only after SHUT_REQ (fallback / end of REC) */
static volatile void *kg_test_task = 0; static int kg_test = -1, kg_inst = 0;
static volatile uint32_t kg_pass[KG_N], kg_blk[KG_N];
typedef uint32_t (*kg_fn)(uint32_t, uint32_t, uint32_t, uint32_t);
#define KG_GATE(i) static uint32_t kg_g##i(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { \
    if (kg_on || (kg_test_task && (void *)current_task == kg_test_task)) { kg_blk[i]++; return 0xFFFFFFFFu; } \
    kg_pass[i]++; return ((kg_fn)kg_tgt[i])(a, b, c, d); }
KG_GATE(0) KG_GATE(1) KG_GATE(2) KG_GATE(3) KG_GATE(4) KG_GATE(5) KG_GATE(6) KG_GATE(7) KG_GATE(8) KG_GATE(9)
static const kg_fn kg_g[KG_N] = { kg_g0, kg_g1, kg_g2, kg_g3, kg_g4, kg_g5, kg_g6, kg_g7, kg_g8, kg_g9 };
static void kg_install(void)
{
    const uint32_t lo = 0x00069500u, hi = 0x00069500u + 0x80000u;   /* whole ML core image from RESTARTSTART (autoexec <= 512 kB; the core .text size varies by build, so no fixed end
                                                                      * address); uniqueness checked by n == 1 */
    for (int i = 0; i < KG_N; i++) {
        uint32_t hit = 0, n = 0;
        for (uint32_t a = lo + 4u; a < hi; a += 4u) if (MEM(a) == kg_tgt[i] && MEM(a - 4u) == 0xE51FF004u) { hit = a; n++; }
        kg_lit[i] = hit;
        /* DIRECT write of the data word (not patch_memory): the patch manager slots are full ("patch ret 4" = E_PATCH_TOO_MANY_PATCHES);
         * a single 32-bit write is atomic => a concurrent call sees the old or the new address, both valid. The literal is read by a data cycle. */
        if (n == 1u) { MEM(hit) = (uint32_t)kg_g[i]; sync_caches(); kg_ret[i] = (MEM(hit) == (uint32_t)kg_g[i]) ? 0 : -1; }
        else kg_ret[i] = -(int)(n + 10u);   /* -10 = not found, -12 or lower = several matches => do NOT patch */
        if (kg_ret[i] == 0) kg_inst++;
    }
    /* SELF-TEST: the gate blocks only in this task => FIO_GetFileSize must return an error and count a block, Canon is not called */
    if (kg_ret[8] == 0) { uint32_t sz = 0; kg_test_task = (void *)current_task; int r = FIO_GetFileSize("ML/LOGS/BOOTFIX.TXT", &sz);
                          kg_test = (r != 0 && kg_blk[8] == 1u) ? 1 : 0; kg_test_task = 0; kg_blk[8] = 0; }
}
static int fx_pwr_ret = -99; 
static void api_hw_fast_stop(void);   /* forward declaration (defined at the player API) */
/* Canon Auto power off does NOT send GUI event 95/91/89: the MPU sends 0x80030009 = 0, EventMgr mirrors it into
 * PROP_ICU_AUTO_POWEROFF 0x80030024 (registered by the ML core), and only then ICU turns off the display (LV stop) and SHUT_REQ arrives.
 * Without this the card gate would close only from rl_task after SHUT_REQ (measured: deleted crop_rec.cfg, hung power-off).
 * => same path as the power switch: fx_pwr_enter(p) = flags only (called by the GUI hook and by the prop handler in PropMgr:
 * never wait, no FIO). p: 95/91/89 power switch, 0x100 | v Auto power off. */
static void fx_pwr_enter(int p)
{
    if (!kg_on && !RECORDING) kg_on = 1;   /* from here on ML does not touch the card (gate in the ML core): FIRST, before anything else */
    /* fx_pwr_ev != 0 = BYPASS of all FIRE hooks (sslt/engio/edo/rov/sed/ssd/pya/slr/shw). Canon stops LV within 60 ms after the
     * power switch (FIOGRD lv 0), but shutreq never arrived and our tasks no longer ran after ~2 s (a higher-priority Canon loop between
     * the end of LV and power-off); with "1x3 LV fix" OFF the power-off completes, the EEKO patch was ruled out as the cause.
     * As pl_fast_stop in the player: from the power switch Canon gets its own LV (no substitutions), no waiting, no FIO. Valid until restart. */
    fx_pwr_ev = (uint32_t)p; lvfix_pwr_ev = 1u;
    if (&kib_pwr_off) kib_pwr_off = 1;     /* KIB: the core no longer writes the FC palette from now on (nothing after the power switch); only a variable write */
    a1_fast = 0;   /* flag only */
    a1_v1 = 0;                              /* flag only */
    if (fx94_as0 < 0) {   /* the ML core does no file operations at SHUT_REQ (RAM only; autosave FIRST => module.autoload=1 is never saved) */
        fx94_as0 = config_autosave; 
        config_autosave = 0; module_autoload_disabled = 1;
    }
    /* HP timers / arming of the player HW path are stopped by cl->power => pl_fast_stop => api_hw_fast_stop (below) */
    /* on power-off restore NOTHING (let the live, coherent desqueezed state run to the end) */
    if (og2_on) { api_hw_fast_stop(); og2_on = 0; hg = &hg_13; }   /* open gate preview => only register writes + p1/p2, no waiting/FIO/timer */
    if (x5a1_on) { api_hw_fast_stop(); x5a1_on = 0; hg = &hg_13; }   /* x5a1 tester step with the HW path in x5 => in the event hook restore Canon routing AT ONCE
                                                                                  * (= the player's pl_fast_stop: only register writes + p1/p2, no waiting/FIO/timer) */
    if (cl && cl->power) cl->power(p);
}
static void fx_pwr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    struct event *e = (struct event *)regs[0];
    if (!e || e->type != 0) return;
    int p = e->param;
    if (p == 93) apo_93++;   /* GUICMD_PRE_AUTO_POWER_OFF: sender not found in ROM, only counted */
    if (p != 95 && p != 91 && p != 89) return;
    fx_pwr_enter(p);
}
PROP_HANDLER(PROP_ICU_AUTO_POWEROFF)   /* PropMgr: 1 permit, 2 prohibit, 3 prolong (ML menu, mlv_lite REC, lvtest T2) ignored; 0 = expired, 6 = HDMI-CEC power off */
{
    const uint32_t v = buf[0];
    apo_seen++; apo_last = v;
    if (v == 0u || v == 6u) { apo_zero++; fx_pwr_enter(0x100 | (int)v); }
}
/* external output: only store + recompute flags (prop handler: no waiting, no HW); nothing after the power switch */
PROP_HANDLER(PROP_HDMI_CHANGE)      { if (fx_pwr_ev) return; ho_conn = buf[0]; ho_ev++; hp_lcd = 0; ho_upd(); }
/* PH2 probe (FX915, passive, RAM only - rule 4: no waiting in Canon's property task): ring of the last 8 Canon events around photo <-> movie
 * (k 1 = PROP_SHOOTING_TYPE value 4 movie / 3 LV / 0 normal, k 2 = PROP_LV_ACTION 0 start / 1 stop) with ms time; written with the PH1 line after
 * the return to movie (pg_log_step). Question: the ~1 s flash of the image with the AF box BEFORE our return cover - does Canon start
 * the movie LV before is_movie_mode() turns true (gate open)? */
static volatile uint32_t ph2_t[8], ph2_e[8], ph2_n = 0;
static inline void ph2_rec(uint32_t k, uint32_t v) { const uint32_t i = ph2_n & 7u; ph2_t[i] = (uint32_t)get_ms_clock(); ph2_e[i] = (k << 8) | (v & 0xFFu); ph2_n++; }
PROP_HANDLER(PROP_SHOOTING_TYPE)    { if (fx_pwr_ev) return; ph2_rec(1u, buf[0]); }
PROP_HANDLER(PROP_LV_ACTION)        { if (fx_pwr_ev) return; ph2_rec(2u, buf[0]); }   /* 1 = HDMI connected (also when mirroring) */
PROP_HANDLER(PROP_HDMI_CHANGE_CODE) { if (fx_pwr_ev) return; ho_code = buf[0]; ho_ev++; }            /* HDMI mode (ML: 5 = 1080), log only */
PROP_HANDLER(PROP_HOUTPUT_TYPE)     { if (fx_pwr_ev) return; const uint32_t h = (buf[0] & 0xFFu) | (len >= 8u ? (buf[1] & 0xFFu) << 8 : 0u); if ((h ^ ho_hout) & 0x200u) ho_ev++; ho_hout = h; }   /* buf[1] & 2 = mirroring, log only; event only when mirroring changes (DISP/INFO changes bit 0) */
PROP_HANDLER(PROP_USBRCA_MONITOR)   { if (fx_pwr_ev) return; ho_rca = buf[0]; ho_ev++; hp_lcd = 0; ho_upd(); }    /* AV output (te2 rows (1,2)/(1,3)) */
/* FX8 SAFETY (a stuck LCD branch => the camera cannot be powered off): patch on and the ch5 address (C0F04508) unchanged for 2 s
 * => patch off, te2 rows back, fx8_off (until power-off), lv_bounce. Outside x1 (x5/x10) the patch goes off at once (source 6 would break zoom). */
static volatile uint32_t fx8_psn = 0;   /* fx8_psn = safety intervention suppressed in a player session */
/* PASSIVE: state of the EEKO LCD branch (0x01E8053C) on a stall / after 15 s of health, once into BOOTFIX, only when LV runs and is not powering off */
static uint32_t fx17_st[12]; static volatile uint32_t fx17_have = 0, fx17_wt = 0, fx17_done = 0, fx17_t0 = 0;
static void fx17_snap(uint32_t now, int stall)
{
    #define U(a) (*(volatile uint32_t *)((a) | 0x40000000u))
    uint32_t mi1 = U(0x01E8053Cu + 0x10u), mi2 = U(0x01E8053Cu + 0x14u), ar = 0x01E4C52Cu + mi1 * 0x488u + mi2 * 0xE8u;
    fx17_st[0] = (uint32_t)stall; fx17_st[1] = U(0x01E80548u); fx17_st[2] = U(0x01E8053Cu + 0x18u); fx17_st[3] = U(0x01E8053Cu + 0x1Cu);
    fx17_st[4] = U(0x01E8053Cu + 0x20u); fx17_st[5] = U(0x01E8053Cu + 0x28u); fx17_st[6] = U(0x01E8053Cu + 0x2Cu); fx17_st[7] = (mi1 << 16) | mi2;
    fx17_st[8] = U(ar + 0xCCu); fx17_st[9] = U(ar + 0xD0u); fx17_st[10] = U(0x01E81F74u + 4u); fx17_st[11] = U(0x01E81F74u + 0x10u);
    #undef U
    fx17_have = 1; fx17_wt = now + 3000u;
}
static void fx17_write(uint32_t now)
{
    if (!fx17_have || fx17_done || (int32_t)(now - fx17_wt) < 0 || !lv || ml_shutdown_requested || !fio_ok()) return;
    fx17_done = 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[520]; int n = snprintf(b, sizeof(b), "t=%d FX17 %s | mask %x | branch LCD %d canvas %d hdmi %d | +28 config %x +2C started %x | mi %x | row +CC %d +D0 %d | out %dx%d | power hook %d"
        " | FX62 fit %d te2 %d lcd_out %d | 11588 %x 11590 %x 11308 %x 11314 %x 112C8 %x 110C0 %x | hook FX59 slurp %d\n",
        (int)now, fx17_st[0] ? "STALLED" : "HEALTHY 15 s", (unsigned)fx17_st[1], (int)fx17_st[2], (int)fx17_st[3], (int)fx17_st[4], (unsigned)fx17_st[5], (unsigned)fx17_st[6],
        (unsigned)fx17_st[7], (int)fx17_st[8], (int)fx17_st[9], (int)fx17_st[10], (int)fx17_st[11], fx_pwr_ret,
        fit169, te2_geo, (int)lcd_out, (unsigned)MEM(0xC0F11588u), (unsigned)MEM(0xC0F11590u), (unsigned)MEM(0xC0F11308u), (unsigned)MEM(0xC0F11314u),
        (unsigned)MEM(0xC0F112C8u), (unsigned)MEM(0xC0F110C0u), slr_ret);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, "FX76 mem: malloc %d, AllocateMemory %d\n", GetFreeMemForMalloc(), GetFreeMemForAllocateMemory()); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
/* FX8 LAD (ladder): after a 1x1 player session LV returns to 1x3, the patch is applied again and ch5 stalls 2 s (measured 3/3)
 * => the safety => sticky fx8_off => every later 1x3 without the patch = wrongly composed image, and ERR70 after power-off.
 * Measured: 4/4 stalls after the player, ~20 other reapplications without a stall; patching EEKO code at runtime is safe only at an EEKO reset.
 * => ladder instead of the immediate safety: 1) ch5 stall 2 s => lv_bounce WITH the patch (EEKO init as at boot), 2) stall again (or cap
 * FX8_NB bounces per power-on) => the original safety. Waiting 4 s for a spontaneous restart: measured 0/1 (0/4 before) => no waiting
 * (it only prolonged the stall). Measured: 2x per T2 run resolved by the bounce, no safety, no wrong image, no ERR70. */
#define FX8_OK2_MS  8000u   /* stage 2: this long after a bounce without a new stall = resolved (bounce ~1-2 s + 6 s of operation) */
#define FX8_NB      3u      /* cap of reinits with the patch per power-on (protection against a loop) */
/* LAD-OFF: after the crop patch is switched OFF in native x1 (1x3 -> 3x3), measured ~100 ms before the zoom-bounce switch, the displayed
 * buffer can stop changing (0 changes in 12 s, lower half noise until REC) - the mirror of the stall after switching the patch ON. So within
 * FX8_OFFWIN_MS after switch-off, if ch5 stays still for FX8_OFFN ticks (5/s) => one lv_bounce (the EEKO init then runs without the patch). */
#define FX8_OFFWIN_MS 15000u
#define FX8_OFFN      7u   /* ~1.4 s (in native mode ch5 otherwise changes the buffer every frame, measured 77-150 changes per window) */
/* LAD-OFF detects the stall (measured 2.4 s after switch-off), but a plain lv_bounce in native mode did nothing (PL_HW_ON 0) => lv_bounce_x(1),
 * and the result is logged (ch5 5 changes after the bounce = solved / FX8_OFFN ticks still = not) with the EEKO LCD branch state
 * at and after the stall.
 * CAUSE (measured + emulated): EEKO reads the te2 line through the write-back D-cache (MPU region 2) and the ARM does not invalidate it;
 * native cmd2 (FUN_01e17834) takes fragments from a stale 32-byte line (+0x2C..+0x4B) => out 1016x224/225, 112C8 001C0911
 * (healthy 720x480, 00550304).
 * The line drops out only by random eviction (P ~ exp(-lambda*dt), lambda ~ 1/s) => a bounce ~100 ms after restore fails ~57 %, after ~2.5 s 6/6 ok.
 * The deterministic fix is the uncached te2 copy (r1_set / te2_w: EEKO reads a copy of te2 from uncached memory); LAD-OFF stays as a fallback
 * and its counter (LT_OFF) measures that the copy holds. */
static uint32_t fx8_offw = 0, fx8_offb = 0, fx8_offr = 0, fx8_offt = 0;   /* fx8_offr = return value of lv_bounce_x, fx8_offt = time after the bounce (0 = not waiting for a result) */
#define lad_off_log(now, what, p) DIAG_LOG(LVFIX_LOG_LADOFF, (now), (uint32_t)(what), (p))   /* the log line is in the kit (lad_off_log_k); the product only has the tap */
static uint32_t fx8_st = 0, fx8_t = 0, fx8_nb = 0, fx8_ok2 = 0, fx8_fb = 0, fx8_pse = 0, ps_was = 0, fx17s_done = 0;   /* fx8_st: 0 idle, 2 after a bounce with the patch */
#define fx8_lad_log(now, what, p) DIAG_LOG(LVFIX_LOG_FX8LAD, (now), (uint32_t)(what), (p))   /* the log line is in the kit (fx8_lad_log_k); the product only has the tap */
static void fx8_step(uint32_t now)
{
    static uint32_t lp = 0, same = 0, mv = 0;   /* mv: ch5 changes after the LAD-OFF bounce */
    fx17_write(now);
    if (ps.on) fx8_pse = 0u; else if (ps_was) fx8_pse = now | 1u;   /* LAD: end of a player session (for the log) */
    ps_was = ps.on ? 1u : 0u;
    if (ho_ext) { same = 0; mv = 0; fx8_offt = 0u; fx8_st = 0u; ho_lad++; return; }   /* external output: the EEKO LCD branch is still by design (ch5 C0F04508 unchanged) => no LAD bounce (restarts = monitor resync) */
    if (!eeko_crop_on) {   /* LAD-OFF: LCD stall after switching the patch OFF in native x1 (1x3 -> 3x3) */
        fx8_st = 0u;
        if (fx_pwr_ev) { fx8_offt = 0u; same = 0; return; }   /* nothing after the power switch (not even a log) */
        const int ok = lv && !LV_PAUSED && lv_dispsize == 1 && !gui_menu_shown() && !ps.on && !RECORDING && display_is_on()
                       && !(&crop_preset_index && (crop_preset_index == 12 || crop_preset_index == 13));   /* 5.8K / 5.7K 1.53 (7.4-15 fps) = outside the fixed mode => no bounce */
        const uint32_t p = MEM(0xC0F04508u);
        if (fx8_offt) {   /* bounce result: 1 s to start up, then ch5 5 changes = solved / FX8_OFFN ticks still = not / otherwise no result after FX8_OK2_MS */
            if ((int32_t)(now - fx8_offt) < 1000) { lp = p; same = 0; mv = 0; return; }
            if (!ok || (int32_t)(now - fx8_offt) > (int32_t)FX8_OK2_MS) { lvfix_tev[LT_OFF_BAD]++; lad_off_log(now, "no result (menu / REC / cap)", p); fx8_offt = 0u; same = 0; return; }
            if (p == lp) same++; else { same = 0; mv++; }
            lp = p;
            if (mv >= 5u) { lvfix_tev[LT_OFF_OK]++; lad_off_log(now, "SOLVED: ch5 runs post-bounce", p); fx8_offt = 0u; same = 0; }
            else if (same >= FX8_OFFN) { lvfix_tev[LT_OFF_BAD]++; lad_off_log(now, "UNSOLVED: ch5 stuck post-bounce", p); fx8_offt = 0u; same = 0; }
            return;
        }
        if (fx40_n != fx8_offw && now - fx40_t < FX8_OFFWIN_MS && ok) {
            if (p == lp) same++; else same = 0;
            lp = p;
            if (same >= FX8_OFFN && !lvg_gate(LVG_OFF, now)) same = 0;   /* reinit budget exhausted => wait another ~1.4 s (the FX8_OFFWIN_MS window keeps running) */
            if (same >= FX8_OFFN) { same = 0; fx8_offw = fx40_n; fx8_offb++; fx8_offr = 0u; lvfix_tev[LT_OFF]++;
                lad_off_log(now, "ch5 stuck after patch off => lv_bounce", p);
                fx8_offr = (uint32_t)lvg_bounce(LVG_OFF, fx40_n, 1);
                if (fx8_offr) fx8_offt = (uint32_t)get_ms_clock() | 1u;
                else { lvfix_tev[LT_OFF_BAD]++; lad_off_log(now, "bounce NOT DONE", p); } }
        } else same = 0;
        return;
    }
    if (!fx17_t0) fx17_t0 = now ? now : 1u;
    if (!fx17_have && now - fx17_t0 > 15000u && lv && !LV_PAUSED) fx17_snap(now, 0);
    if (ml_shutdown_requested || (FX8_SRC && lv_dispsize != 1)) { if (eeko_crop_on) fx40_why = ml_shutdown_requested ? 6u : 40u + (uint32_t)lv_dispsize; eeko_crop_patch(0); same = 0; return; }
    /* In zoom keep the patch and te2: both patches only widen Canon's condition mi1 == 5/6 (x5/x10) to >= 1, so x5/x10 behave unchanged
     * (the "off outside x1" rule applies to the source patch FX8_SRC). By design, returning to 4.1K 16:9 always gives the fixed variant.
     * crop_rec applies a preset by zooming x1 -> x5 -> x1, so the x1 init (command 2) loads the crop + patch as at boot.
     * In zoom only without the fallback. */
    if (lv_dispsize != 1) { same = 0; return; }   /* also while powering off */
    if (!lv || LV_PAUSED || gui_menu_shown()) { same = 0; return; }
    uint32_t p = MEM(0xC0F04508u);
    if (p == lp) same++; else same = 0;
    lp = p;
    if (fx8_st == 2u && now - fx8_t >= FX8_OK2_MS) { fx8_ok2++; lvfix_tev[LT_LAD_OK]++; fx8_lad_log(now, "SOLVED: no stall after patched bounce", p); fx8_st = 0u; }   /* LAD: FX8_OK2_MS without a new stall */
    if (same < 10u) return;
    same = 0;
    if (ps.on) {   /* player session: the player holds the display, ch5 may stand still; a fallback here made fx8_off stick => only log */
        fx8_psn++;
        if (fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { char b[120]; int n = snprintf(b, sizeof(b), "t=%d FX304 FX8 fallback in player suppressed #%d (ch5 %x stuck 2 s)\n", (int)now, (int)fx8_psn, (unsigned)p); FIO_WriteFile(f, b, n); FIO_CloseFile(f); } }
        return;
    }
    if (!lvg_gate(LVG_LAD, now)) return;   /* another source reinitialized < 5 s ago / per-minute cap => change nothing, next check after 2 s of stall */
    if (c169_own) { if (!c169_lreq) c169_lreq = c169_ladn ? 2u : 1u; return; }   /* C169: own ladder in c169_tick (bounce with crop, then C169 off); FIRE ladder / fallback unchanged */
    if (!fx_pwr_ev) {   /* LAD: stall outside the player => reinit LV WITH the patch (EEKO loads it at init as at boot); the old fallback only if even that fails */
        if (fx8_st == 0u && fx8_nb < FX8_NB) {
            fx8_st = 2u; fx8_t = now; fx8_nb++; lvfix_tev[LT_LAD]++;
            if (fx17_done && !fx17s_done) { fx17s_done = 1u; fx17_have = 0; fx17_done = 0; }   /* fx17 snapshot once also for a stall (the healthy 15 s snapshot after boot used it up) */
            if (!fx17_have) fx17_snap(now, 1);
            fx8_lad_log(now, "ch5 stuck 2 s ⇒ lv_bounce + PATCH", p);
            lvg_bounce(LVG_LAD, 1, 0); return;
        }
        fx8_lad_log(now, fx8_st == 2u ? "stall after patched bounce ⇒ old fallback" : "bounce cap ⇒ old fallback", p);
        fx8_fb++;
    }
    fx8_st = 0u;
    fx8_off = 1; lvfix_tev[LT_LAD_POJ]++;
    if (!fx17_have) fx17_snap(now, 1);   /* fx17 snapshot: state BEFORE reverting the patch */
    fx40_why = 5; eeko_crop_patch(0);
    hist_win_tick(1);   /* histogram window back to 720 (normal path) */
    for (uint32_t i = 0; i < te2s_n; i++) { te2_w(te2s_rw[i] + 0x10u, te2s_w[i][14]); te2_w(te2s_rw[i] + 0x14u, te2s_w[i][15]);
        te2_w(te2s_rw[i] + 0x18u, 1u); te2_w(te2s_rw[i] + 0x1Cu, 1u);   /* inst1 back to the FIRE state (H native, V 1/1) */
        te2_w(te2s_rw[i] + 0x30u, te2s_w[i][10]); te2_w(te2s_rw[i] + 0x38u, te2s_w[i][11]); te2_w(te2s_rw[i] + 0x3Cu, te2s_w[i][12]); }   /* H decimation/fraction back (otherwise the fallback leaves a "mixer" image with 90/119) */
    for (uint32_t i = 0; i < te2s_n; i++) te2_w(te2s_rw[i] + 0xD0u, te2s_w[i][13]);   /* canvas topology back (otherwise a canvas without crop triggers nothing) */   /* do NOT revert te2 (without the patch the crop fields are unused; restoring native rows + an immediate bounce = scrambled image) */
    h2_fix();   /* h2_fix: canvas ratios for the restored LCD H fields */
    if (fio_ok()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { char b[120]; int n = snprintf(b, sizeof(b), "t=%d FX8 FALLBACK: ch5 %x stuck 2 s ⇒ patch off, te2 back, lv_bounce\n", (int)now, (unsigned)p); FIO_WriteFile(f, b, n); FIO_CloseFile(f); } }
    lvg_bounce(LVG_LAD, 2, 0);
}
static volatile int bs_active; static int rr_busy(uint32_t now);   /* the watchdog stays idle during the intro screen and the saving after REC (defined below) */
static void wd_step(uint32_t now, int sec)   /* registers 5x/s, develop statistics 1x/s */
{
    const int ac720 = hfr720() && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && !fx_pwr_ev && lv_dispsize == 1 && !ps.on;   /* AC720 */
    if (&crop_aclive) { if (ac720) { if (!crop_aclive) crop_aclive = 1; } else if (!lvfix_on && crop_aclive) crop_aclive = 0; }   /* AC720: outside 1x3 off as before */
    r1_tick(now, sec);   /* uncached te2 copy (r1_set) */
    if (sec) DIAG_EV(LVFIX_EV_APO, now);   /* kit event, once per second */
    fx8_step(now);    /* LCD stall detector (LAD / LAD-OFF) */
    static uint32_t prev[WD_NR]; static int frames_bad = 0;
    fx5_step(now);
    if (sec) {
        uint32_t late = wd_late; wd_late = 0; wd_fps = late;       /* frames/s with a STOP->START window > 2700 us (info) */
        if (late > wd_late_max) wd_late_max = late;
        {   const uint32_t k = ow_i & 15u, om = ow_max;   /* window outside REC per second; 16 s snapshot at REC start (for the LVR line) */
            ow_r[k][0] = (uint16_t)(om > 65535u ? 65535u : om); ow_r[k][1] = (uint16_t)ow_26; ow_r[k][2] = (uint16_t)late; ow_r[k][3] = (uint16_t)pyr_rep_s;
            ow_mean_last = ow_n ? ow_sum / ow_n : 0u; ow_sum = 0; ow_n = 0;
            ow_i++; ow_max = 0; ow_26 = 0;
            if (&crop_aclive && &crop_ac_lhit && !ac720) {   /* crop_rec live counters, outside REC in 1x3 (AC720: the 720p arm above owns crop_aclive) */
                const uint32_t ch = crop_ac_lhit, cmi = crop_ac_lmiss, cx = crop_ac_mism;
                if (!lvfix_on || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || fx_pwr_ev) { if (crop_aclive) crop_aclive = 0; if (cm_s >= 5u) cm_close(now, ch, cmi, cx); cm_s = 0; }   /* an unfinished phase >= 5 s is counted too (dropping it lost the pairs) */
                else {
                    if (!cm_s) { cm_h0 = ch; cm_m0 = cmi; cm_x0 = cx; cm_pyr = 0; cm_n27 = 0; cm_wmax = 0; cm_post = (rr_recend && now - rr_recend < 5000u) ? 1u : 0u; crop_aclive = 1;
                                 for (int i = 0; i < 5; i++) cm_c0[i] = cm_cc(i); }
                    cm_s++; cm_pyr += pyr_rep_s; cm_n27 += late; if (om > cm_wmax) cm_wmax = om;
                    if (cm_s >= CM_PH_S) cm_close(now, ch, cmi, cx);   /* shared helper */
                }
            }
            if (RECORDING) { if (!ow_snap_ok) { for (uint32_t j = 0; j < 16u; j++) for (int q = 0; q < 4; q++) ow_snap[j][q] = ow_r[(ow_i + j) & 15u][q]; ow_snap_ok = 1; } }
            else { ow_snap_ok = 0; if (rq.n || rq.on) { hp_log_on = rq.on; hp_log_n = rq.n; rq.on = 0; rq.n = 0; } } }
        uint32_t df = dv_full, dp = dv_part, dd = dv_drop, dox = dv_other; dv_full = dv_part = dv_drop = dv_other = 0;
        dv_s_full = df; dv_s_part = dp; dv_s_drop = dd; dv_s_other = dox;
        uint32_t fr = df + dp + dd + dox; frames_bad = (fr >= 10u && df * 2u < fr);   /* < 1/2 of frames complete */
        /* FROZEN IMAGE: develop can run over a stuck pyramid (registers and rows OK, image frozen). Fingerprint of 64 Y samples
         * of the last written develop buffer; a live image always has noise, so the fingerprint changes. 2 s unchanged => frozen (reason 4). */
        {   static uint32_t prev_h = 0, same_s = 0;
            uint32_t p = dv_lastp, base = (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) ? 0x4C580000u : 0x51680000u, h = 0;
            uint32_t hh[2] = { 0, 0 };   /* separately above / below row 1318 (Canon native height / FIRE extension) */
            for (int k = 0; k < 64; k++) { uint8_t v = ((volatile uint8_t *)base)[(uint32_t)(k * 35 + 40) * 3808u + 1u + (uint32_t)(k & 15) * 234u];
                h = h * 31u + v; int q = (k * 35 + 40) >= 1318; hh[q] = hh[q] * 31u + v; }
            if (h == prev_h) same_s++; else same_s = 0;
            prev_h = h; wd_frozen = (same_s >= 2u);
            {   static uint32_t ph[2], ss[2];
                for (int q = 0; q < 2; q++) { if (hh[q] == ph[q]) ss[q]++; else ss[q] = 0; ph[q] = hh[q]; }
                fz_half = (ss[0] >= 2u ? 1u : 0u) | (ss[1] >= 2u ? 2u : 0u); }
        }
    }
    /* Preview guard (LVG watchdog), measured criteria only: D1 develop < 1/2 complete frames per s (why 3), D2 image fingerprint still for 2 s (why 4;
     * fz_half only logged), D4 19 registers against the learned state (why 2). No pyramid check (AABB / type B restart does not change it).
     * Deviation in 2 checks = 0.4 s.
     * Relearning (if only lv_bounce reset wd_have, a Crop mood change left a stale wd_good => one needless reinit per change):
     *   new FIRE epoch (e2f_ep: STOP gap > 120 ms = restart / zoom / Pause-Resume) => learn again;
     *   Crop mood applied (crop_rec crop_e1[0]), preset, 6804, lv edge 0->1 => learn again + new LV session (cap LVG_WD_MAX from zero).
     * Nothing (not even NotifyBox) during REC, in menu, during the intro screen, recovery after REC / LV start (pr_state, saving), player and
     * series; recovery after REC is handled elsewhere. */
    static uint32_t s_ep = 0, s_e1 = 0, s_pi = 0, s_68 = 0, wd_lvn = 0, wd_inc = 0, wd_clr = 0, wd_gave = 0; static int s_lv = 0;
    {   const uint32_t e1 = &crop_e1[0] ? crop_e1[0] : 0u, pi = &crop_preset_index ? (uint32_t)crop_preset_index : 0u,
                       r68 = (lv && !LV_PAUSED && lv_dispsize == 1) ? (uint32_t)shamem_read(0xC0F06804u) : s_68;   /* 6804 only in x1 (when returning from x5 it switches before dispsize) */
        const int lvn = lv ? 1 : 0, sess = (e1 != s_e1) || (pi != s_pi) || (r68 != s_68) || (lvn && !s_lv);
        if (sess || e2f_ep != s_ep) {
            if (wd_have) lvg_relearn++;
            wd_have = 0; wd_okrun = 0; wd_badrun = 0; wd_inc = 0;
            if (sess) { wd_lvn = 0; wd_gave = 0; }
            s_ep = e2f_ep; s_e1 = e1; s_pi = pi; s_68 = r68; }
        s_lv = lvn; }
    const int eff = lvg_eff(), inj = wd_inj_until && (int32_t)(wd_inj_until - now) > 0;   /* inj: lvdbg test (D1 injection) */
    if (wd_inj_until && !inj) wd_inj_until = 0;
    if (!eff || ser_on || !lvfix_on || !lv || LV_PAUSED || lv_dispsize != 1 || gui_menu_shown() || !pset_armed || !init_gate()
        || RECORDING || bs_active || pr_state || ps.on || rr_busy(now) || fx_pwr_ev || ml_shutdown_requested || rt_ppr_quiet())
        { wd_okrun = 0; wd_badrun = 0; return; }
    uint32_t cur[WD_NR]; int same = 1;
    for (int i = 0; i < WD_NR; i++) { cur[i] = shamem_read(wd_reg[i]); if (cur[i] != prev[i]) same = 0; prev[i] = cur[i]; }
    if (!wd_have) {
        if (same && !frames_bad && !inj) { if (++wd_okrun >= 15u) { for (int i = 0; i < WD_NR; i++) wd_good[i] = cur[i]; wd_mask = (1u << WD_NR) - 1u; wd_have = 1; lvg_fail_run = 0; lvg_held = 0; } }   /* 3 s; a stable healthy state releases the watchdog hold */
        else wd_okrun = 0;
        return;
    }
    uint32_t why = (frames_bad || inj) ? 3u : (wd_frozen && !e3_left && !e2_arm ? 4u : 0u), wr = 0;
    for (int i = 0; i < WD_NR && !why; i++) if ((wd_mask & (1u << i)) && cur[i] != wd_good[i]) { why = 2; wr = wd_reg[i]; }
    if (!why) { wd_badrun = 0; if (wd_inc && ++wd_clr >= 10u) { wd_inc = 0; wd_clr = 0; } return; }   /* incident ends after 2 s without deviation */
    wd_clr = 0;
    if (++wd_badrun < 2u) return;                              /* deviation in 2 checks = 0.4 s */
    if (!wd_inc) { wd_inc = 1; wd_why = why; wd_why_reg = wr; lvfix_tev[LT_LVG_DET]++;
        if (lvfix_tev[LT_LVG_DET] <= 24u) lvg_log(now, LVG_WD, (why << 24) | (wr & 0xFFFFFFu), eff == 1 ? "DETECT Log-only, no action (why>>24: 2 reg 3 develop 4 stuck)" : "DETECT (why>>24: 2 reg 3 develop 4 stuck)"); }
    if (eff == 1) return;                                      /* Log-only (debug kit): measure only */
    /* HOLD: 2 reinits in a row without recovery (BOOT, PLAY and WD) => the reinit does not fix the state => only log until FIRE recovers
     * by itself (stable learning 3 s, wd_have). Measured: repeated reinits (15, none ok) gave flicker + a pink image. The counter is
     * INDEPENDENT of the LV session (an LV restart from the player does not reset it). */
    if (lvg_fail_run >= 2u) { if (!lvg_held) { lvg_held = 1; lvfix_tev[LT_LVG_GIVEUP]++; lvg_log(now, LVG_WD, why, "HOLD: 2 reinits in a row without recovery - guard only logs (until stable)"); } return; }
    if (wd_lvn >= LVG_WD_MAX) { if (!wd_gave) { wd_gave = 1; lvfix_tev[LT_LVG_GIVEUP]++; lvg_log(now, LVG_WD, why, "GIVEUP: guard cap per LV session (idle until mode change)"); } return; }
    if (lvg_bounce(LVG_WD, (why << 24) | (wr & 0xFFFFFFu), 0)) { wd_n++; wd_lvn++; wd_inc = 0; }   /* budget (5 s since any reinit) is checked by the arbiter */
}
/* === LOADING SCREEN AFTER POWER-ON + FIRE START CHECK ===
 * Black "Magic Lantern" + "Loading" screen from module load until the FIRE preview is healthy: develop full frames (>= 2200 rows)
 * >= 12/s for 2 s in a row, image not frozen. Outside 1x3 / FIRE OFF: once LV has run for 1 s. Unhealthy for 5 s => LV reinit (max 2x)
 * + write BOOTFIX.TXT with the reason and the registers that differ from the reference ML/DATA/FIREREF.TXT (saved at the first healthy
 * start). Cap 15 s. */
static CONFIG_INT("lvfix.bootscr", bs_on, 1);
void PauseLiveView(void); int ResumeLiveView(void);
extern int kib_global_draw_lv(int on) __attribute__((weak));   /* core (zebra.c): Global Draw in LV on/off, returns the previous value */
static volatile int bs_gd_prev = 0;   /* Global Draw (bit 0) before the intro screen - restored in bs_end */
static volatile int bs_active = 1, bs_closing = 0, bs_ended = 0; static volatile uint32_t bs_close_t = 0; static volatile uint32_t bs_t0 = 0, bs_lv0 = 0, bs_ok_s = 0, bs_fix_n = 0;
int lvfix_bs_over(void) { return !bs_active; }   /* export (ui.mo weak, read only): the intro screen is over (during it lvfix holds up to 9 patch slots) */
#define bs_regs_log(why) DIAG_LOG(LVFIX_LOG_BSREGS, (uint32_t)(why), 0, 0)   /* the log line is in the kit (bs_regs_log_k); the product only has the tap */
#define bs_ref_save() DIAG_LOG(LVFIX_LOG_BSREF, 0, 0, 0)   /* the log line is in the kit (bs_ref_save_k); the product only has the tap */
void canon_gui_disable_front_buffer(int); void canon_gui_enable_front_buffer(int);
static int bs_fb_off = 0;
void bmp_draw_to_idle(int); void bmp_idle_copy(int, int); static void bs_text(uint32_t now);
/* ld_dots / LD_X ("Loading" dots) = lvfix_api.h (shared with lvplay) */
/* FLICKER DIAGNOSTICS - hooks (time stamps only) on ML bmp_off/bmp_on/clrscr/redraw/canon_gui_enable/disable_front_buffer
 * during the boot screen + our events (reinit, redraw by the watchdog, bmp_on by the watchdog, lv change). Written to BOOTFIX.TXT at the end. */
#define BE_N 96
static uint16_t be_t[BE_N]; static uint8_t be_k[BE_N]; static volatile uint32_t be_n = 0;
/* BE2 (02.12.2026 noc, FX864 = smazani nasi vrstvy pri Resume HB1 + 2x o 1,2–1,4 s pozdeji; clrscr / FB enable /
 * NotifyBox jsou pod intrem NOP a BS1 drzi redraw jadra ⇒ pisatel neznamy). Pasivne: pri kazdem „nase_prekresleni“ cas (x10 ms) | maska bodu kontroly, ktere
 * nejsou cerne (8 bodu bs_task) | barva 1. takoveho bodu (index palety: Canon GUI vs. ML). Jen zapis do RAM pod intrem; vypisuje kit (BOOTFIX, radek BOOT SCREEN). */
volatile uint32_t lvfix_bepx[8] = { 0 };   /* [0] pocet, [1..7] prvnich 7: t10 << 16 | maska << 8 | barva */
static void be_add(int k) { if (!bs_active) return; uint32_t i = be_n++; if (i < BE_N) { be_t[i] = (uint16_t)(((uint32_t)get_ms_clock()) / 10u); be_k[i] = (uint8_t)k; } }
static void be_h0(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(0); }
static void be_h1(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(1); }
static void be_h2(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(2); }
static void be_h3(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(3); }
static void be_h4(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(4); }
static void be_h5(uint32_t *r, uint32_t *s, uint32_t pc) { be_add(5); }
/* Addresses from the core SYMBOLS, never hard-coded: with a different autoexec, fixed addresses hit foreign code => ERR70 hJpegMemSuite
 * after start. */
static uint32_t be_addr[6];
static void be_addr_init(void)
{
    be_addr[0] = (uint32_t)&bmp_off;
    be_addr[1] = (uint32_t)&bmp_on;
    be_addr[2] = (uint32_t)&clrscr;
    be_addr[3] = (uint32_t)&redraw;
    be_addr[4] = (uint32_t)&canon_gui_enable_front_buffer;
    be_addr[5] = (uint32_t)&canon_gui_disable_front_buffer;
}
static int be_ret[6] = { -99, -99, -99, -99, -99, -99 };
/* The flicker = ML redraw on NotifyBoxHide (SD overclock message, ~6 s): clrscr x3 + canon_gui_enable_front_buffer.
 * During the boot screen both functions are made empty (1st instruction = bx lr) and restored at the end.
 * Diag hooks only on bmp_off/bmp_on/redraw. */
static int be_nop_ret[3] = { -99, -99, -99 };
#define BE_NOTIFYBOX ((uint32_t)&NotifyBox)   /* sd_uhs message = nop during the boot screen; address from the symbol */
static void be_install(void)
{
    be_addr_init();
    void (*const h[6])(uint32_t *, uint32_t *, uint32_t) = { be_h0, be_h1, be_h2, be_h3, be_h4, be_h5 };
    (void)h;
    be_nop_ret[0] = patch_instruction(be_addr[2], MEM(be_addr[2]), 0xE12FFF1Eu, "lvfix: boot screen, no clrscr");
    be_nop_ret[1] = patch_instruction(be_addr[4], MEM(be_addr[4]), 0xE12FFF1Eu, "lvfix: boot screen, Canon GUI stays off");
    be_nop_ret[2] = patch_instruction(BE_NOTIFYBOX, MEM(BE_NOTIFYBOX), 0xE12FFF1Eu, "lvfix: boot screen, no NotifyBox");
}
static void be_remove(void)
{
    for (int i = 0; i < 6; i++) if (be_ret[i] == 0) { unpatch_memory(be_addr[i]); be_ret[i] = -98; }
    for (int k = 0; k < 2; k++) if (be_nop_ret[k] == 0) { unpatch_memory(be_addr[k ? 4 : 2]); be_nop_ret[k] = -98; }
    if (be_nop_ret[2] == 0) { unpatch_memory(BE_NOTIFYBOX); be_nop_ret[2] = -98; }
}
/* On HDMI 1080 the whole 960x540 BMP is visible (x2) and the core palette isolation covers only the LCD (the background showed at the
 * sides at start) => on an external output the intro covers the whole BMP (fill + copy of the whole BMP); texts at the BMP centre unchanged.
 * LCD unchanged. */
static int bs_hd(void) { return hdmi_code >= 5 || ext_monitor_hdmi; }
static void bs_fill(int c) { if (bs_hd()) bmp_fill(c, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT); else bmp_fill(c, 0, 0, 720, 480); }
static void bs_draw(uint32_t now)
{
    if (gui_menu_shown() || FATAL_UP) return;   /* the intro must not overdraw the fatal error message */
    BMP_LOCK( bmp_draw_to_idle(1); bs_fill(COLOR_BLACK); bs_text(now); bmp_idle_copy(1, bs_hd()); bmp_draw_to_idle(0); )   /* as in EOS M slim: hidden buffer, then all at once */
}
/* INTRO: phase 1 = release name + version, phase 2 = Special thanks.
 * Loading itself takes ~1.2 s from module load (1x1, outside FIRE) / ~2.2-3.2 s (1x3) => the screen stays at least INTRO_MIN_MS (0 = never
 * extend); not for photo mode without LV / Canon playback, nor the 15 s cap. Texts avoid the bs_task watchdog check points (x 100 / 620 at
 * y 240, x 360 at y 40 / 440). */
#define INTRO_THANKS_MS 1500
#define INTRO_MIN_MS    3000
/* Special thanks: block 1 = people who worked on the 5D3 (git + Mercurial ML archive + forum, 5D3 projects), ordered by how much they did for
 * the 5D3 (5D3 commits / platform 5D3 / crop_rec / raw.c, our base branches first, MLV App tools last); block 2 = other ML developers (git, CREDITS.txt).
 * Ozcan Celik (Crop Mor3): the idea of a bit-depth-tuned LJ92 Huffman table (Smaller files; table and algorithm are our own) - ranked like the
 * 5D3 contributors with a single feature-sized share. Layout checked against the RBF font widths and the watchdog check points - recheck when the text changes. */
#define IS " \x87 "   /* name separator: small centred dot (glyph 0x87 of the ML RBF fonts term12 / argnor23); a separate literal, so the hex escape never runs into a name */
static const char *const intro_names1[] = { "a1ex" IS "g3gg0" IS "Danne" IS "Arnaud Sintes" IS "Bilal Fakhouri",
                                            "names_are_hard" IS "Giovanni Condello" IS "Daniel Fort",
                                            "David Milligan" IS "Antony Pavlov" IS "Chris Miller" IS "Pawel Pluciennik",
                                            "Kajetan Krykwinski" IS "Ozcan Celik" IS "Erwin Houtsma" IS "Coutts",
                                            "Audionut" IS "Ilia3101" IS "bouncyball" IS "masc" };
static const char *const intro_names2[] = { "Trammell Hudson" IS "scrax" IS "Takashi Miyake" IS "Pravdomil Toman" IS "Marsu42",
                                            "Mathew Kelly" IS "Albert Shih" IS "coon" IS "jplxpto" IS "Edgar Scholz" IS "Pelican" IS "Gr3g01",
                                            "1%" IS "nikfreak" IS "tecgen" IS "Arm.Indy" IS "Zsolt Sz. Sztupak" IS "Maqs" IS "Rafael Brune",
                                            "Jarno Paananen" IS "Vinicius Atique" IS "GregoryO" IS "Nicholas Sherlock",
                                            "ArcziPL" IS "Alessandro Profiti" IS "Andreas Kotes" };
/* Full names (05.12. evening) only where the person signed commits with it (git / Mercurial ML archive): Arnaud Sintes, Bilal Fakhouri,
 * Daniel Fort, Giovanni Condello, Kajetan Krykwinski (his ASCII form), Takashi Miyake, Pravdomil Toman, Zsolt Sz. Sztupak, Edgar Scholz;
 * everyone else signs with the nickname. names_are_hard only (git author stephen-e until 2025 from the same GitHub account reticulatedpines; the newer
 * name on the forum / Discord). Preview + check points: intro_preview.py (must match this layout). */
#undef IS
static volatile int intro_ph = 0; static volatile uint32_t intro_t0 = 0, intro_t2 = 0;
static volatile uint32_t intro_hd_t = 0;   /* first time the Evf path = HDMI (hp_pdm 3) */
static volatile int ia_cand = 0, ia_on = 0, ia_key = 0, ia_drawn = 0, ia_cl = 0;   /* alternate intro page (see ia_step) */
static int intro_done(uint32_t now)
{
    if (ia_on) return ia_key;   /* alternate page ends on a key */
    if ((int32_t)(now - intro_t0) < INTRO_MIN_MS) return 0;
    /* On an external output the monitor is still syncing (measured: intro 3.3-6.3 s, HDMI path only at 6.0 s, HPD 3.8 s), so Special thanks
     * was not visible: hold until 2.5 s after the HDMI path settles, cap 10 s from intro start; LCD unchanged (lvfix_out_lcd 1 or undetermined
     * => done) */
    if ((int32_t)(now - intro_t0) >= 10000) return 1;
    if (hp_pdm() == 3u) { if (!intro_hd_t) intro_hd_t = now | 1u; return (int32_t)(now - intro_hd_t) >= 2500; }
    return lvfix_out_lcd() != 0;
}
static void intro_center(int f, int y, const char *s) { bmp_printf(f, 360 - bmp_string_width(f, s) / 2, y, "%s", s); }
/* The core draws the ML icon (original colors) in boot_screen_title (from start); lvfix only blinks the LED (500 ms) on the 1st intro page.
 * Weak: with an older core without boot_screen_led the LED does not blink (the module still loads). */
extern void __attribute__((weak)) boot_screen_led(int on);
static void bs_text(uint32_t now)
{
    if (!intro_ph) {
        boot_screen_title();   /* the same as the core drew from start (incl. the ML icon) */
    } else {
        intro_center(FONT(FONT_LARGE, COLOR_WHITE, COLOR_BLACK), 50, "Special thanks");
        for (int i = 0; i < (int)COUNT(intro_names1); i++) intro_center(FONT(FONT_MED, COLOR_GRAY(80), COLOR_BLACK), 95 + 28 * i, intro_names1[i]);
        for (int i = 0; i < (int)COUNT(intro_names2); i++) intro_center(FONT(FONT_SMALL, COLOR_GRAY(60), COLOR_BLACK), 244 + 14 * i, intro_names2[i]);   /* 5 lines y 244..312 */
        intro_center(FONT(FONT_MED, COLOR_GRAY(60), COLOR_BLACK), 322, "and the whole Magic Lantern community");
        intro_center(FONT(FONT_SMALL, COLOR_YELLOW, COLOR_BLACK), 368, "by MajiQu & Claude Opus");   /* yellow like "THE KING IS BACK" */   /* build authors as a signature below the thanks (not on the 1st page) */
    }
    ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now);   /* loading icon at the bottom centre (gray, not bright) */
}
int bmp_is_on(void); uint8_t bmp_getpixel(int x, int y);
/* Alternate second intro page: a 720x480 8-bit image appended after the ELF of this module (the Makefile appends lvfix_tab.bin; TCC loads the .mo
 * section by section, so the appended data is never read or allocated at load). Indices are masked per word (xorshift32) and end with a check word;
 * palette ia_pal is 0x03YYUUVV (like the core PB table: Y 0..235, signed U/V; entries 0 and 2 are black = borders and COLOR_BLACK). Drawn through the
 * idle buffer like bs_draw, palette like the core bs_palette (restored by boot_screen_end). The page stays until any key (lvfix_keypress only sets a flag).
 * LV only; nothing after the first power-off event. Missing data or a bad check word => the normal Special thanks page. Read in 8 kB chunks (fio_malloc). */
#define IA_FILE "ML/MODULES/LVFIX.MO"
#define IA_LEN  (720 * 480 + 4)
static int ia_sel(int m, int d)   /* RTC selector of the alternate page */
{
    uint32_t h = (uint32_t)(m * 32 + d) * 0x9E3779B1u;
    h ^= h >> 15; h *= 0x85EBCA77u; h ^= h >> 13;
    return h == 0xD6A19411u || h == 0xE31D76FDu;
}
static const uint32_t ia_pal[256] = {
    0x03000000, 0x03ea0000, 0x03000000, 0x03e20000, 0x03d002fd, 0x03c301fe, 0x03bbff00, 0x03b3fb05,
    0x03b200ff, 0x03acfe02, 0x03a8f907, 0x03a5fb04, 0x03a2f809, 0x03a0f806, 0x03a2fe01, 0x039efb04,
    0x039cfa05, 0x039bfa05, 0x039af809, 0x0398f807, 0x0397f906, 0x0396fc02, 0x0395f805, 0x0392f909,
    0x0391f905, 0x038df90a, 0x0389f90c, 0x038ffb03, 0x038e01ff, 0x038bfb03, 0x0388fc04, 0x0386fb07,
    0x0384f808, 0x0382fd02, 0x0380f80c, 0x037df909, 0x037dfa05, 0x0378fa09, 0x037a0100, 0x0378fb04,
    0x0374fc05, 0x0372f80c, 0x036ffa09, 0x036ffb05, 0x036cfb07, 0x036af80d, 0x0368fa0a, 0x0364f60f,
    0x036e01fe, 0x0368fd03, 0x0366fb05, 0x0364ff01, 0x0364fc08, 0x0362f70a, 0x0361fc04, 0x035fff00,
    0x035ffa0b, 0x035ef60d, 0x035dfc06, 0x035bf907, 0x035b01ff, 0x035801fe, 0x0359fd02, 0x035802fc,
    0x0359f610, 0x0358f80d, 0x0358f80c, 0x0358fb09, 0x0356f80b, 0x0353f80c, 0x0356ff01, 0x0355fb04,
    0x0352fc07, 0x0351f809, 0x035601ff, 0x035501fe, 0x035201ff, 0x0353fe00, 0x0351ff01, 0x034fff01,
    0x034e0000, 0x034ffc04, 0x034efd01, 0x0350f70e, 0x034cf611, 0x034df90b, 0x0349f70e, 0x034cfc07,
    0x034af80a, 0x0346f80c, 0x034dfd03, 0x034afd04, 0x0349fc04, 0x0347fc07, 0x0345f80a, 0x0342f80b,
    0x034d00ff, 0x034aff00, 0x0348fd03, 0x03470000, 0x0347fd03, 0x0347fc04, 0x0346fc04, 0x0346fc04,
    0x0346ff01, 0x0345fd04, 0x0344fe01, 0x0345fc04, 0x0343fd02, 0x0344fc04, 0x0343fc04, 0x0343fe01,
    0x0343ff00, 0x0342fd05, 0x0341fd03, 0x0340fe02, 0x033efe03, 0x0340fb07, 0x033ffc04, 0x033efc04,
    0x033ffe02, 0x033efd02, 0x033efe01, 0x033dffff, 0x033ff70e, 0x033df90b, 0x033cfa09, 0x033cfc04,
    0x033bfd06, 0x0339fa08, 0x033cff01, 0x033bfd03, 0x033bfd03, 0x033afd03, 0x033afc04, 0x0339fc04,
    0x0337fc05, 0x033afe01, 0x0338ff01, 0x0338fd03, 0x03370001, 0x0336ff02, 0x0338fc02, 0x0336fc04,
    0x0335fd02, 0x0337f811, 0x0334f90b, 0x0335fb07, 0x0330f90c, 0x0335fc04, 0x0334fd05, 0x0333fb06,
    0x032ffa0a, 0x0334fe02, 0x0334fd02, 0x0333fd03, 0x0332fc04, 0x0331fd04, 0x0330fb05, 0x032efb07,
    0x032afa0a, 0x0332ff00, 0x0330fe03, 0x0330ff01, 0x0330fe02, 0x032ffe03, 0x032ffd04, 0x032efe01,
    0x032eff02, 0x032efe03, 0x032dfd04, 0x032cfe01, 0x032cfe04, 0x032cfe02, 0x032cfd04, 0x032aff01,
    0x032bfd04, 0x0329fe06, 0x032afe03, 0x0328fe03, 0x0329fb06, 0x0328fb07, 0x0327fd05, 0x0328ff02,
    0x0328fe02, 0x0327ff02, 0x0327fd03, 0x0326fe03, 0x0326fd04, 0x0325ff00, 0x0327f90d, 0x0324fb09,
    0x0325fd05, 0x0322fa08, 0x0324fe04, 0x0322fc05, 0x0323fe04, 0x0322fd04, 0x0321fd05, 0x0323fe02,
    0x0321fd03, 0x0320fd04, 0x0322ff01, 0x0320ff02, 0x031fff02, 0x0320fd02, 0x031ffd04, 0x031efe02,
    0x031ffb09, 0x031dfd05, 0x031dfd04, 0x031cfc05, 0x031dff01, 0x031cfe02, 0x031bfe04, 0x031bfb08,
    0x031afd05, 0x0319fd04, 0x0316fb09, 0x031c00fe, 0x031aff01, 0x0319ff01, 0x031800ff, 0x0317fe04,
    0x0316ff01, 0x0316fe03, 0x0316fd05, 0x0314ff01, 0x0314ff03, 0x0313ff01, 0x0314fc05, 0x03110000,
    0x0311fd06, 0x0310ff02, 0x030efc07, 0x030fff01, 0x030eff01, 0x030cfe03, 0x030d0000, 0x030b02ff,
    0x030aff01, 0x0309fd06, 0x0307fe04, 0x0306ff02, 0x03040100, 0x03010001, 0x03ea0000, 0x03000000,
    0x035aea69, 0x0350ed5e, 0x0344f150, 0x0337f33f, 0x032af72f, 0x031dfa1f, 0x03000000, 0x03000000
};
static const short ia_px[4][2] = { { 40, 40 }, { 680, 40 }, { 40, 440 }, { 680, 440 } };
static uint8_t ia_chk[4]; static int ia_tries = 0;
static void ia_pal_set(void)
{
    if ((LCD_Palette[0] & 0xF0000000) != 0xC0000000) return;   /* Canon table not filled yet (as in bs_palette) */
    for (int c = 0; c < 0x100; c++) { EngDrvOut(LCD_Palette[3 * c], ia_pal[c]); EngDrvOut(LCD_Palette[3 * c + 0x300], ia_pal[c]); }
}
static int ia_draw(void)
{
    if (fx_pwr_ev || gui_menu_shown() || FATAL_UP || ++ia_tries > 20) return 0;
    uint32_t sz = 0; if (FIO_GetFileSize(IA_FILE, &sz) != 0 || sz < IA_LEN + 0x10000u) return 0;
    FILE *f = FIO_OpenFile(IA_FILE, O_RDONLY | O_SYNC); if (!f) return 0;
    if (FIO_SeekSkipFile(f, sz - IA_LEN, SEEK_SET) != (int64_t)(sz - IA_LEN)) { FIO_CloseFile(f); return 0; }
    uint8_t *b = fio_malloc(8192); if (!b) { FIO_CloseFile(f); return 0; }
    int ok = 1; uint32_t r = 0x6A09E667u;
    BMP_LOCK(
        bmp_draw_to_idle(1); bs_fill(COLOR_BLACK);
        uint8_t *const v = bmp_vram();
        for (int off = 0; v && off < 720 * 480; off += 8192) {
            const int n = MIN(8192, 720 * 480 - off);
            if (FIO_ReadFile(f, b, n) != n) { ok = 0; break; }
            uint32_t *const w = (uint32_t *)b;
            for (int i = 0; i < n / 4; i++) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; w[i] ^= r; }
            for (int i = 0, q = off; i < n; i++, q++) v[(q / 720) * BMPPITCH + q % 720] = b[i];
        }
        if (!v) ok = 0;
        if (ok) { uint32_t t = 0; r ^= r << 13; r ^= r >> 17; r ^= r << 5; ok = FIO_ReadFile(f, &t, 4) == 4 && (t ^ r) == 0x7E3A91C5u; }   /* check word */
        if (ok) { ia_pal_set(); bmp_idle_copy(1, bs_hd()); }
        bmp_draw_to_idle(0);
    )
    fio_free(b); FIO_CloseFile(f);
    if (ok) for (int k = 0; k < 4; k++) ia_chk[k] = bmp_getpixel(ia_px[k][0], ia_px[k][1]);
    return ok;
}
static void ia_step(void)   /* bs_task every 25 ms, only with ia_on */
{
    if (gui_menu_shown()) return;
    if (!bmp_is_on()) bmp_on();
    if (ia_key || bs_closing) {   /* after a key: plain black (COLOR_BLACK is black in both palettes) => no flash when the palette is restored */
        if (!ia_cl) { ia_cl = 1; BMP_LOCK( bmp_draw_to_idle(1); bs_fill(COLOR_BLACK); bmp_idle_copy(1, bs_hd()); bmp_draw_to_idle(0); ) }
        return;
    }
    int bad = !ia_drawn;
    for (int k = 0; k < 4 && !bad; k++) if (bmp_getpixel(ia_px[k][0], ia_px[k][1]) != ia_chk[k]) bad = 1;
    if (bad) { if (ia_draw()) ia_drawn = 1; else if (!ia_drawn || ia_tries > 20) ia_on = 0; return; }   /* file missing / repeated failure => normal intro */
    const uint32_t v0 = (uint32_t)shamem_read(LCD_Palette[0]);
    if (v0 && v0 != ia_pal[0]) ia_pal_set();   /* Canon overwrote the palette */
}
static uint32_t bs_pal0 = 0;   /* palette index 0 at module load (KIB line in BOOTFIX) */
static volatile uint32_t bp_init_end = 0;   /* end of lvfix init (ms) */
static void bs_task(void *unused)   /* watchdog every 25 ms: BMP layer on? check points black? otherwise redraw at once */
{
    static const short px[8][2] = { { 4, 4 }, { 715, 4 }, { 4, 475 }, { 715, 475 }, { 360, 40 }, { 360, 440 }, { 100, 240 }, { 620, 240 } };
    if (!bs_fb_off) { canon_gui_disable_front_buffer(0); bs_fb_off = 1; }   /* Canon does not draw (zoom frame, icons) */
    uint32_t lt = 0;
    while (bs_active && bs_on) {
        uint32_t now = (uint32_t)get_ms_clock();
        if (ia_on) {   /* alternate page */
            if (fx_pwr_ev) break;   /* nothing after the power switch */
            ia_step();
            if (ia_on) { msleep(25); continue; }
            lt = 0;   /* alternate page not shown => normal 2nd phase */
        }
        if (gui_menu_shown()) { msleep(50); continue; }
        if (!bmp_is_on()) { be_add(8); bmp_on(); }
        boot_screen_keep();   /* Canon overwrote the palette => cover black again (counter boot_screen_reiso) */
        int bad = 0, bcol = 0; for (int k = 0; k < 8; k++) { const int c = bmp_getpixel(px[k][0], px[k][1]); if (c != COLOR_BLACK) { if (!bad) bcol = c; bad |= 1 << k; } }   /* BE2: maska + barva (rozhodnuti = bad != 0 jako driv) */
        if (!bad && bs_hd() && (bmp_getpixel(-100, 240) != COLOR_BLACK || bmp_getpixel(820, 240) != COLOR_BLACK)) bad = 1;   /* HDMI detected later / borders overwritten */
        {   static int pl = -1, pp = -1; int l = lv ? 1 : 0, ps = LV_PAUSED ? 1 : 0; if (l != pl) { be_add(l ? 9 : 10); pl = l; } if (ps != pp) { if (pp >= 0) be_add(ps ? 11 : 12); pp = ps; } }
        if (bs_closing) { static int cl = 0; if (!cl) { cl = 1; BMP_LOCK( bmp_draw_to_idle(1); bs_fill(COLOR_BLACK); bmp_idle_copy(1, bs_hd()); bmp_draw_to_idle(0); ) } msleep(25); continue; }   /* plain black without text */
        if (!intro_ph && (int32_t)(now - intro_t0) >= INTRO_THANKS_MS) { intro_ph = 1; intro_t2 = now; lt = 0; if (ia_cand && lv && !fx_pwr_ev) ia_on = 1; }   /* INTRO: phase 2 => redraw everything */
        if (bad || !lt) { if (bad) { be_add(7); if (bs_active) { const uint32_t i = lvfix_bepx[0]++; if (i < 7u) lvfix_bepx[1u + i] = (((now / 10u) & 0xFFFFu) << 16) | (((uint32_t)bad & 0xFFu) << 8) | ((uint32_t)bcol & 0xFFu); } }   /* BE2 */
            bs_draw(now); lt = now; }   /* only when needed (not every 500 ms) */
        else {   /* text only (spinner) */
            ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now); if (!intro_ph && &boot_screen_led) boot_screen_led(!((now / 500u) & 1u));   /* spinner + LED blink */
        }
        msleep(25);
    }
}
static void bs_end(void) {
    DIAG_EV(LVFIX_EV_BOOTEND, 0);   /* the CL6 / KIB / KONFIG / BE log lines are in the kit */
    be_remove(); bs_active = 0; bs_ended = 1; boot_screen_end(); if (&kib_global_draw_lv && bs_gd_prev) { kib_global_draw_lv(1); bs_gd_prev = 0; }   /* restore Global Draw */ if (!gui_menu_shown() && !FATAL_UP) bs_fill(lvfix_a1cover ? COLOR_BLACK : COLOR_EMPTY);   /* in 1x1 Full go smoothly into the black cover (no flash of the live phase) */ if (bs_fb_off) { if (!fb_by_bounce) canon_gui_enable_front_buffer(0); bs_fb_off = 0; } bars_burst((uint32_t)get_ms_clock()); }
/* With HDMI (H2), after the 1st LV start at boot the HDMI path can STALL even when FIRE is healthy (measured: hook FF512C14 3 calls and
 * EDMAC0 canvas 1 change / 74 ticks from ~4 s until the reinit at 32 s; it did not recover by itself in 26 s) => the boot screen takes HDMI
 * into account: canvas H2 dead (in 1 s < 3 EDMAC0 end changes and < 5 hook calls) = unhealthy => the same reinit (Pause/Resume, max 2x).
 * Switch bs_hdmi_chk (.data): 0 = disabled; counter bs_hdmi_n. */
static int bs_hdmi_stall(void)   /* 1x/s from bootscr_step: H2 on HDMI 1080 and the canvas is not rewritten */
{
    static uint32_t c0 = 0, s0 = 0;
    const uint32_t c = hv2_live, sn = hv8_seen;
    const int dead = bs_hdmi_chk && lvfix_h2 && h2_n == H2_NROW && hdmi_code >= 5 && (c - c0) < 3u && (sn - s0) < 5u;
    c0 = c; s0 = sn;
    if (dead) bs_hdmi_dead++;
    return dead;
}
/* Starting directly in 5.8K showed Canon's pink noise after the intro: outside FIRE the intro ends after INTRO_MIN (3 s) (measured: intro end
 * 5463 ms, preview start 7485 ms => ~2.2 s pink noise). With the 5.8K preview from RAM (og2_kryt) hold until the preview has its 1st frame
 * + 3 more (= the OG target of the cover: 1st frame + 3 live display changes); FAULT / no preview => at once. Cap BS_OG_CAP from LV start,
 * total intro cap 15 s unchanged. bs_ogw = extra hold in ms (bit 31 = ended by the cap) => CL6 line in BOOTFIX (kit). */
#define BS_OG_CAP 9000u
static volatile uint32_t bs_ogw = 0; static uint32_t bs_ogt = 0;
static int bs_oghold(uint32_t now)
{
    if (!og2_boot_hold()) { if (bs_ogt) { bs_ogw = now - bs_ogt; bs_ogt = 0; } return 0; }
    if (!bs_ogt) bs_ogt = now | 1u;
    if ((int32_t)(now - bs_lv0) >= (int32_t)BS_OG_CAP) { bs_ogw = (now - bs_ogt) | 0x80000000u; bs_ogt = 0; return 0; }
    return 1;
}
/* HB1 (02.12.2026): starting in Canon 720p HFR the HP1 preview needs
 * 1-2 LV inits, which crop_rec (cm_hb_tick) does UNDER the intro (Pause/Resume, the intro is drawn by bs_task) => hold the intro while
 * lvfix_hp1_need says an init is still needed; cap BS_OG_CAP from the hold start (like 5.8K), total intro cap 15 s unchanged.
 * The hold shows as a later intro end (CL6 INTRO line in BOOTFIX). */
static uint32_t bs_hpt = 0;
static int bs_hp1hold(uint32_t now)
{
    if (!lvfix_hp1_need) { bs_hpt = 0; return 0; }
    if (!bs_hpt) bs_hpt = now | 1u;
    return (int32_t)(now - bs_hpt) < (int32_t)BS_OG_CAP;
}
/* HB2 (03.12.2026, during the intro ("special thanks") the LCD blinks off / on <= 1 s in Canon 720p HFR, not in 1080p):
 * the HB1 restart (crop_rec cm_hb_tick, Pause/Resume) ran in the middle of the intro and Canon turns
 * the display off at PROP_LV_ACTION stop (src/powersave.c) - cm_hb_nd only skipped OUR display_off. [M BOOTFIX 720p: lv=0 5,03 s, resume 5,36 s, intro end 5,9 s.]
 * Now crop_rec waits until the intro would end except for the HP1 hold (lvfix_bs_hb_ready), blanks the display, asks lvfix to end the intro
 * (lvfix_bs_end_req, done here in rl_task) and restarts LV behind the blanked display = one black transition intro -> HFR preview. */
volatile int lvfix_bs_end_req = 0;
volatile int lvfix_hb2_quiet = 0;   /* HB2Q (FX880, 03.12.: after the boot restart no "Loading live view", elsewhere the cover stays): crop_rec holds it for the HB2 restart only => ky_foreign */
int lvfix_bs_hb_ready(void) { const uint32_t now = (uint32_t)get_ms_clock(); return bs_active && !bs_closing && bs_lv0 && now - bs_lv0 >= 1000u && intro_done(now) && !bs_oghold(now); }
static void bootscr_step(uint32_t now)
{
    if (!bs_active) return;
    if (!bs_on) { bs_active = 0; return; }
    if (lvfix_bs_end_req) { lvfix_bs_end_req = 0; bs_end(); return; }   /* HB2: crop_rec blanked the display and restarts LV next */
    if (bs_closing) { if (now - bs_close_t >= 150u) bs_end(); return; }
    if (!bs_t0) bs_t0 = now ? now : 1u;
    if (now - bs_t0 > 15000u && !(ia_on && !ia_key)) { bs_regs_log("CAP 15 s"); bs_end(); return; }   /* alternate page: no time cap until a key */   /* drawing in its own task bs_task (a reinit blocks rl_task ~1 s) */
    if (!lv && (is_play_mode() || now - bs_t0 > 2500u)) { bs_end(); return; }   /* photo mode without LV / Canon playback: do not block */
    if (!lv || LV_PAUSED || RECORDING || gui_menu_shown()) { bs_lv0 = 0; bs_ok_s = 0; return; }
    if (!bs_lv0) { bs_lv0 = now ? now : 1u; return; }
    if (!lvfix_on || lv_dispsize != 1 || (!decl_gate() && now - bs_lv0 > 1500u)) { if (now - bs_lv0 >= 1000u && intro_done(now) && !bs_oghold(now) && !bs_hp1hold(now)) bs_end(); return; }   /* outside FIRE / 1x3; INTRO minimum length; 5.8K: until the preview image */
    {   static uint32_t lastchk = 0; if (now - lastchk < 1000u) return; lastchk = now; }   /* dv_s_* is refreshed 1x/s (wd_step) */
    const int fh = fire_healthy(), hdead = bs_hdmi_stall();
    int healthy = fh && !hdead;   /* with HDMI also a live canvas */
    if (healthy) { if (++bs_ok_s >= 2u && intro_done(now)) { bs_ref_save(); bs_closing = 1; bs_close_t = now; } return; }   /* first erase the text, end only after 150 ms */
    bs_ok_s = 0;
    if (now - bs_lv0 >= 5000u && bs_fix_n < 2u && lvg_gate(LVG_BOOT, now)) {   /* budget before the log (deferred => again in 1 s, without a repeated line) */
        bs_regs_log(fh ? (bs_fix_n ? "UNHEALTHY HDMI - 2. reinit" : "UNHEALTHY HDMI - reinit") : (bs_fix_n ? "UNHEALTHY - 2. reinit" : "UNHEALTHY - reinit"));
        if (fh) bs_hdmi_n++;
        /* reinit without zoom - Pause/Resume LV (while paused LV is black under our screen); display_off gave worse flicker.
         * 2nd attempt via lv_bounce (zoom), in case Pause/Resume did not turn FIRE on. */
        int bb = 0; be_add(6);
        bb = lvg_bounce(LVG_BOOT, bs_fix_n + 1u, 0);
        if (bb) { bs_fix_n++; bs_lv0 = 0; }
    }
}
/* The ML core creates ML/MODULES/LOADING.LCK at module load and deletes it only in module_shutdown at SHUT_REQ, which lvfix disables from
 * the power switch on (module_autoload_disabled = 1, nothing to the card after the power switch) => the lock stayed after every power-off;
 * without module.ignore_crashes = 1 (default 0) every 2nd start said "Camera was not shut down cleanly. Skipping module loading."
 * => delete it here once the start has finished: right when the intro screen ends (it ends only with a healthy LV, median 7.1 s,
 * n 113), or LCK_MIN_MS after boot when the intro screen is OFF. A crash (or power-off) during the start still disables the modules at
 * the next boot (the core protection stays). 27.11.: a fixed 10 s minimum left a ~3 s window with LV already visible (power-off there
 * => "Camera was not shut down cleanly. Skipping module loading." on a clean install, 2 of 5 quick restarts).
 * Only via fio_ok (not during REC, not after the power switch); gate closed => again on the next tick. */
#define LCK_MIN_MS 10000u
static volatile int lck_done = 0, lck_ret = -99;   /* lck_ret = return of FIO_RemoveFile (0 = deleted, otherwise there was no lock) */
/* MP1 (03.12.2026, after power off / on the ML menu does not open where I left it): the ML core saves the config when the menu closes only if a
 * setting changed (menu.c config_dirty); the last top-level tab (CONFIG menu.first, set by menu_move without config_dirty) reaches the card in upstream only
 * through the save at shutdown - which lvfix disables at the power switch since FX94 (no card write after it, rules 1/2). => 1 s after the menu closes,
 * if menu.first differs from the last value we saved / loaded, save the config once (core config_save = the path of any changed setting).
 * Never after the power switch, during REC or when fio_ok() refuses. lvfix_mp1[3]: [0] saves [1] skipped (REC / power / card) [2] last saved value. */
volatile uint32_t lvfix_mp1[3];
static int mp_prev = 0, mp_saved = 0x7FFFFFFF; static uint32_t mp_close_t = 0;
static void mp_step(uint32_t now)
{
    if (mp_saved == 0x7FFFFFFF) mp_saved = get_config_var("menu.first");   /* value loaded at boot = value on the card */
    if (gui_menu_shown()) { mp_prev = 1; mp_close_t = 0; return; }
    if (mp_prev) { mp_prev = 0; mp_close_t = now | 1u; return; }
    if (!mp_close_t || now - mp_close_t < 1000u) return;   /* the core's own save (config_dirty) runs first */
    mp_close_t = 0;
    const int cur = get_config_var("menu.first");
    if (cur == mp_saved) return;
    if (!config_autosave || RECORDING || fx_pwr_ev || ml_shutdown_requested || !fio_ok()) { lvfix_mp1[1]++; return; }
    config_save(); mp_saved = cur; lvfix_mp1[0]++; lvfix_mp1[2] = (uint32_t)cur;
}
static void lck_step(uint32_t now)
{
    if (lck_done || bs_active || (!bs_ended && now < LCK_MIN_MS) || !fio_ok()) return;   /* intro ended => now; intro OFF => after LCK_MIN_MS */
    lck_done = 1; lck_ret = FIO_RemoveFile(MODULE_PATH "LOADING.LCK");
    DIAG_LOG(LVFIX_LOG_MISC | (1 << 8), now, 0, 0);   /* LCK1 line (kit) */
}
/* === DIAGNOSTICS FOR MLV PLAYBACK VIA LV DEVELOP (passive) ===
 * LV develop (EEKO) does not read RAW but the SSLT pyramid L0..L4; the per-frame 0x6C message for EEKO is passed to
 * FUN_ff511004 (r0 = message, stack, BEFORE memcpy/post). Fields: L0 +0x1C/+0x20(+0x800), L1 +0x24/+0x28, L2 +0x2C/+0x30,
 * L3 +0x34/+0x38, L4 +0x3C/+0x40, YUV 0xD +0x44, OUT1 +0x48, HIST +0x14. The hook only copies 6 messages after a button press. */
#define PLY_ADDR 0xFF511004u
#define PLY_ORIG 0xE92D4070u   /* push {r4,r5,r6,lr} - checked against the ROM dump */
static int ply_ret = -1;
static volatile uint32_t ply_calls = 0, ply_arm = 0, ply_n = 0;
static uint32_t ply_msg[6][27], ply_us[6];
static volatile uint32_t e42_sub = 0, e42_msg = 0;   /* develop substitution counters */
static volatile uint32_t e43_set = 0;   /* the set Shrek writes during the test (1 A, 2 B) */
static void ply_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    if (x5g_arm && !fx_pwr_ev) {   /* RAW and L0 of frame n are done => Canon level addresses (before our changes) + time, wake the tester task */
        uint32_t *mq = (uint32_t *)regs[0];
        if (mq && !((uint32_t)mq & 3u)) { }
        if (x5g_arm == 2u) { x5g_arm = 1u; if (x5g_sem) give_semaphore(x5g_sem); }
    }
    {   /* read stream B L0/L1 the way SSLT really writes it (live S 0x567C8: B - A); Canon B = A + 0x800 (ROM table 0xFF93F870) */
        uint32_t d0 = MEM(0x567C8u + 0xA4u) - MEM(0x567C8u + 0x90u), d1 = MEM(0x567C8u + 0xA8u) - MEM(0x567C8u + 0x94u);
        if (d0 == X5AB_OFF && d1 == X5AB_OFF) {
            uint32_t *mm = (uint32_t *)regs[0];
            if (mm && !((uint32_t)mm & 3u) && mm[8] == mm[7] + 0x800u && mm[10] == mm[9] + 0x800u) { mm[8] = mm[7] + X5AB_OFF; mm[10] = mm[9] + X5AB_OFF; x5ab_n++; }
            else x5ab_bad++;
        } else if (d0 == X5AB_OFF || d1 == X5AB_OFF) x5ab_skip++;
        if (x5t_w) {   /* only remember the level addresses (10 words, no write) */
            uint32_t *mm = (uint32_t *)regs[0];
            if (mm && !((uint32_t)mm & 3u)) { for (int k = 0; k < 10; k++) x5py_adr[k] = mm[7 + k]; x5py_n++; }
        }
        if (x5l1_live) {   /* block 0 = L1 => level addresses one up (mm[7..8] L0 A/B <- L1, ...) - also during REC (message every frame) */
            uint32_t *mm = (uint32_t *)regs[0];
            if (mm && !((uint32_t)mm & 3u)) { for (int k = 7; k < 15; k++) mm[k] = mm[k + 2]; x5l1_n++; }
        }
    }
    if (RECORDING) return;   /* develop message every frame - nothing during REC (player/diag) */
    ply_calls++;
    /* DEVELOP SUBSTITUTION - during the test Shrek always writes set B (0x507..), but Canon sends set A to develop => LCD frozen.
     * Message 0x6C: +0x1C..+0x40 = pyramid level addresses L0..L4 (A 0x4B6..0x4C58, B = A + 0x5100000). During the test A -> B. */
    if (pn_learn && !e3_route) {   /* native: learn the L0 addresses of both sets (Canon alternates them in live LV) */
        uint32_t *mm = (uint32_t *)regs[0];
        if (mm && !((uint32_t)mm & 3u)) {
            uint32_t u = mm[7] & ~0x40000000u;
            if (u >= 0x1000u && u < 0x20000000u) {
                if (!pn_lo) { uint32_t lo = u; for (int k = 9; k <= 16; k++) { const uint32_t w = mm[k] & ~0x40000000u; if (w >= 0x1000u && w < lo) lo = w; }
                              if (u - lo < 0x4000000u) pn_lo = u - lo; }   /* PN3: lowest pyramid level below L0 (0x2000000 [M]) */
                if (!pn_nL) { pn_L0[0] = u; pn_nL = 1; }
                else if (pn_nL == 1u && u != pn_L0[0]) { pn_L0[1] = u; pn_nL = 2; }
            }
        }
    }
    if (e3_route && hw_nat) {   /* substitute with the learned sets (1 = pn_L0[0], 2 = pn_L0[1]) - only in a session where Shrek is stuck (PN2) */
        uint32_t *mm = (uint32_t *)regs[0];
        if (mm && !((uint32_t)mm & 3u)) {
            e42_msg++;
            uint32_t m7 = mm[7], ns = 0;
            if (pn_stuck == 1u && pn_nL == 2u && pn_span && pn_same) {   /* PL88 / PN3: Canon's message for the set Shrek completed (e43_set) */
                const uint32_t d = pn_L0[1] - pn_L0[0], b0 = pn_L0[0] - pn_lo, b1 = pn_L0[1] - pn_lo;   /* set windows [L0 - pn_lo, + span) */
                for (int k = 7; k <= 19; k++) {   /* L0..L4 (+0x1C..+0x40) and +0x4C; +0x44 / +0x48 (k 17 / 18) are DEV buffers, never in a set window */
                    if (k == 17 || k == 18) continue;
                    uint32_t v = mm[k], u = v & ~0x40000000u;
                    if (e43_set == 2u && u - b0 < pn_span) { mm[k] = v + d; e42_sub++; ns++; }
                    if (e43_set == 1u && u - b1 < pn_span) { mm[k] = v - d; e42_sub++; ns++; }
                }
                if (ns && (mm[20] == 1u || mm[20] == 2u)) mm[20] = 3u - mm[20];   /* +0x50 = index of the set the message describes (1 / 2 [M LVP00–03]) */
            }
            pn_d(1u, m7, e43_set | ns << 8 | pn_same << 16);
        }
    }
    else if (e3_route && hg == &hg_x5) e42_msg++;   /* x5: Canon allocates/alternates the pyramid sets itself (alloc ~192/s) => NO substitution, only count messages */
    else if (e3_route) {
        uint32_t *mm = (uint32_t *)regs[0];
        if (mm && !((uint32_t)mm & 3u)) {
            e42_msg++;
            for (int k = 7; k <= 16; k++) {   /* to the set Shrek really writes (e43_set from ch13 at STOP: 1 = A, 2 = B) */
                uint32_t v = mm[k], u = v & ~0x40000000u;
                if (e43_set == 2u && u >= 0x0B600000u && u < 0x0C580000u) { mm[k] = v + 0x5100000u; e42_sub++; }
                if (e43_set == 1u && u >= 0x10700000u && u < 0x11680000u) { mm[k] = v - 0x5100000u; e42_sub++; }
            }
        }
    }
    if (!ply_arm || ply_n >= 6u) return;
    uint32_t *m = (uint32_t *)regs[0];
    if (!m || ((uint32_t)m & 3u)) return;
    uint32_t i = ply_n;
    for (int k = 0; k < 27; k++) ply_msg[i][k] = m[k];
    ply_us[i] = (uint32_t)get_us_clock();
    ply_n++;
}
#define E4_EXTRA 32u   /* ch13/14 stop at L0 row ~2271 (0x0BEDFF00) every frame => Shrek waits for more rows (flush) */
#define E3_SHIFT 300u    /* source shift in rows */
static volatile uint32_t e3_left = 0, e3_done = 0, e3_rdmin = 0xFFFFFFFFu, e3_rdmax = 0;
static void kd1_upd(void)   /* STOP hook x5 during REC (r5_keep) - RAM only */
{
    kd1_act = (kd1_arm && r5_keep && RECORDING && x5a1_on && A1F() && e3_done >= 4u && !x5d_trk && !fx_pwr_ev) ? 1u : 0u;
    if (kd1_act) kd1_c[0]++;
}
static int e2_ret = -1;
static volatile uint32_t e2_arm = 0, e2_state = 0, e2_t0 = 0, e2_rd_t = 0, e2_rd_n = 0, e2_src = 0, e2_ch13_stop = 0, e2_ch13_act = 0, e2_rb_t = 0, e2_kick = 0;
static volatile uint32_t e2_rows_after[4], e2_rows_i = 0;
static uint32_t d8_mid13[48], d8_mid14[48]; static volatile uint32_t d4_n;   /* ch13/14 at the moment ch08 completes (mid-frame) */
static struct edmac_info o4_ib;   /* descriptor of block B (= flat block A, different source) */
static uint32_t o4_hash(uint32_t b)   /* fingerprint of the RAW frame in buffer b (phys.): 24 words, rows 100..1100 x columns L/R (ch4 writes it during RD if RD reads the same buffer) */
{
    static const uint16_t rr[6] = { 100u, 300u, 500u, 700u, 900u, 1100u }, cc[4] = { 600u, 1600u, 3400u, 5000u };
    uint32_t h = 0x811C9DC5u;
    for (int i = 0; i < 6; i++) for (int j = 0; j < 4; j++) h = (h ^ *(volatile uint32_t *)((0x40000000u | b) + rr[i] * 5992u + cc[j])) * 0x01000193u;
    return h;
}
static void o4_c4note(uint32_t k)   /* tear probe: RAW row that ch4 (ML slurp of frame N+1) is writing right now; k 0 = end of block A (R2), 1 = end of RD; EDMAC registers (not locked blocks) */
{
    if (!(MEM(0xC0F04400u) & 1u)) { o4_c4n[k][1]++; return; }
    int32_t r = ((int32_t)(MEM(0xC0F04408u) & 0x1FFFFFFFu) - (int32_t)o4_rawb) / (int32_t)o4q->xb;   /* pitch of the RAW set (5992 / 6552) */
    if (r < -80 || r > 2100) { o4_c4x[k]++; return; }   /* ch4 writes a different buffer than RD reads (RAW2) => no tear */
    o4_c4[k][0] = r;
    if (!o4_c4n[k][0] || r < o4_c4[k][1]) o4_c4[k][1] = r;
    if (!o4_c4n[k][0] || r > o4_c4[k][2]) o4_c4[k][2] = r;
    o4_c4n[k][0]++;
}
static void o4_btick(int last_expiry, void *priv)   /* R2: 2nd RD start (block B = right half) 50 us after the block A CBR (same pattern as sp_tick); only within the same frame and RD state */
{
    (void)last_expiry; (void)priv;
    if (fx_pwr_ev || o4_barm != 2u || e2_state != 2u || o4_bfr != e3_done) { o4_bskip++; if (o4_barm == 2u) o4_barm = 0u; return; }   /* nothing after the power switch */
    SetEDmac(0x2Au, (void *)o4_bsrc, &o4_ib, 0x1000); StartEDmac(0x2Au, 2);   /* E18_CH (defined below) */
    uint32_t g = (uint32_t)get_us_clock() - o4_tA; if (g > o4_bgap) o4_bgap = g;
    o4_barm = 3u; o4_nB++;
}
static void o4_cbr(void)   /* from e2_rd_done: R2 end of block A => block B timer; end of RD (R2 block B / R1 whole) => probe */
{
    if (o4_barm == 1u) { o4_tA = (uint32_t)get_us_clock(); o4_c4note(0u); o4_nA++; o4_barm = 2u; SetHPTimerAfterNow(50, o4_btick, o4_btick, 0); }
    else if (o4_barm == 3u || o4_barm == 4u) { o4_c4note(1u); if (o4_barm == 4u) o4_nA++; else o4_nBd++; o4_barm = 0u;
        if (o4_hon) { if (o4_hash(o4_rawb) != o4_h0) o4_rch[o4_hsrc & 1u]++; else o4_rsm[o4_hsrc & 1u]++; } }   /* did the RD source change during the read? Only when a fingerprint was taken at start */
}
static void e2_rd_done(void *ctx) { e2_rd_t = (uint32_t)get_us_clock(); e2_rd_n++; a3_mark(2);
    if (og2c_pend) { og2c_pend = 0u; og2c_miss = 0u; og2c_c[1]++; }   /* centred 2.46 RD completed */
    r5_rdrun = 0;
    if (og2_rec) og2_rddone();   /* during REC stop 08060/37270 immediately, then compression (lvfix_og.inc) */
    if (r5_keep && RECORDING && !fx_pwr_ev) { *(volatile uint32_t *)0xC0F08060u = 0x80000000u; *(volatile uint32_t *)0xC0F37270u = 0x80000000u; r5_xoffn++; }   /* = W() from e2_rollback (hw_w, MMIO) */   /* DSUNPACK + crossbar stop right after RD (not only in STOP): otherwise part of the compression stream (read conn 1) leaks into our path (measured) */
    if (r5_keep && r4b_pend) { r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; r5_rdgive++; } }   /* RD first => compression now */
    if (r5_keep && RECORDING) { r5t_t *e = r5_trc(); if (e) { e->re = r5_t10(e2_rd_t, r0_tstop); e->c4e = (uint16_t)sw_rows();
        if (e->rg && e->rg != 0xFFFFu && e->re != 0xFFFFu && e->re > e->rg) { const uint32_t d = 10u * (uint32_t)(e->re - e->rg); kc_c[7]++; kc_c[8] += d; if (d > kc_c[9]) kc_c[9] = d; } }   /* KC1: RD duration (whole clip) */   /* ch4 rows at the end of RD (FIFO lag) */ if (slr_n != r5_slrnrd && r5_slr == r5_done) { r5_tear++; if (e) e->fl |= 8u; if (&mlvl_ttl[0] && mlvl_ttl[3] == r5_ttlp) r5_tear_st++; }   /* also without TTL */
        r5_ttlp = &mlvl_ttl[0] ? mlvl_ttl[3] : 0u; }
    { uint32_t d = e2_rd_t - e2_t0; if (d < a0_rdmin) a0_rdmin = d; if (d > a0_rdmax) a0_rdmax = d; }   /* A0: RD duration per phase */
    if (O4L_SET(x5a1_wt)) { uint32_t d = e2_rd_t - e2_t0; o4l_rdn++; o4l_rdsum += d; if (d < o4l_rdmin) o4l_rdmin = d; if (d > o4l_rdmax) o4l_rdmax = d; }   /* O4L: RD duration per phase */
    if (o4_barm) o4_cbr();   /* O4 */
    hl_barm = 0u;   /* HL1: lean RD finished */
    if (d4_n < 48u) { d8_mid13[d4_n] = (MEM(0xC0F26308u) & 0x3FFFFFFFu) | ((MEM(0xC0F26300u) & 1u) << 31); d8_mid14[d4_n] = (MEM(0xC0F26408u) & 0x3FFFFFFFu) | ((MEM(0xC0F26400u) & 1u) << 31); } }
/* Memory path (Canon EEKO RshdShrek/RawToSsraw set): memory (port 2 = UNPACK24 08070) goes to INPUT B
 * (38804/38860, route 3881C=0x22, config block B = block A +0x800); output A (ch 0x13/0x14) reads input B via 38120=2 (+38018=1).
 * Input A stays on prepro (3801C=0x21, 38800) => prepro has a consumer. Routing BEFORE the per-frame latch 380F0 0->1 (ff50a2f0,
 * _EngDrvOut => engio hook on the write 380F0=0), memory start at C0F42000=1 (after the Canon enables). STOP: stop input B/port 2;
 * after the last frame route back BEFORE the next latch. */
/* journal of our writes (the shamem shadow does not show our W()): hash 256, last value + count; only while a series runs */
#define JR_N 256u
static uint32_t jr_a[JR_N], jr_v[JR_N], jr_c[JR_N]; static volatile uint32_t jr_n = 0, jr_full = 0;
static inline void hw_w(uint32_t a, uint32_t v)
{
    *(volatile uint32_t *)a = v;
    if (!ser_on) return;
    uint32_t h = ((a >> 2) ^ (a >> 11)) & (JR_N - 1u);
    for (uint32_t k = 0; k < 16u; k++, h = (h + 1u) & (JR_N - 1u)) {
        if (jr_a[h] == a) { jr_v[h] = v; jr_c[h]++; return; }
        if (!jr_a[h]) { jr_a[h] = a; jr_v[h] = v; jr_c[h] = 1; jr_n++; return; }
    }
    jr_full++;
}
#define W(a, v) hw_w((uint32_t)(a), (uint32_t)(v))
static void __attribute__((noinline)) wl_w(uint32_t a, uint32_t v)   /* OG10LS: latch-set write, skipped when the register still holds our value (one copy: 72 call sites) */
{
    if (!ogl_on || (v & 0x80000000u) || a == 0xC0F38804u || a == 0xC0F38860u || (a >= 0xC0F37000u && a <= 0xC0F37008u)
        || ((a & 0xFFFFF000u) == 0xC0F37000u && !E14_REG(a))) { hw_w(a, v); if (ogl_on) ogl_c[1]++; return; }   /* commands / not visible in engio */
    uint32_t h = ((a >> 2) ^ (a >> 9)) & (OGL_N - 1u), f = 0;
    for (uint32_t k = 0; k < 8u; k++, h = (h + 1u) & (OGL_N - 1u)) { if (ogl_a[h] == a) { f = 1u; break; } if (!ogl_a[h]) { ogl_a[h] = a; f = 2u; break; } }
    if (f == 1u && ogl_v[h] == v && !ogl_d[h]) { if ((uint32_t)shamem_read(a) == ogl_s[h]) { ogl_c[2]++; return; } ogl_c[4]++; }
    hw_w(a, v); ogl_c[1]++;
    if (f) { ogl_v[h] = v; ogl_d[h] = 0u; ogl_s[h] = (uint32_t)shamem_read(a); }
}
#define WL(a, v) wl_w((uint32_t)(a), (uint32_t)(v))
static volatile uint32_t e3_route = 0;   /* routing to input B active */
static volatile uint32_t e3_p1 = 0, e3_p2 = 0, e3_p_saved = 0;   /* original SSLT p1/p2 */
/* per-frame test diagnostics: ch13/ch14 pointer + running at STOP, ch08 finished + time, number of develop jobs (ply_calls) */
#define D4_N 48
static uint32_t d4_c13[D4_N], d4_c14[D4_N], d4_rd[D4_N], d4_ply[D4_N], d4_c08[D4_N], d4_fl[D4_N], d4_int[D4_N]; static volatile uint32_t d4_ply0 = 0;
/* Diagnostics only:
 *  (a) trace of ~24 MMIO registers Shrek/UNPACK/ch13/14/08 in EVERY test frame: at start (C0F42000=1) and at STOP
 *  (b) full Shrek A/B blocks (C0F38000/38800, 0x200 B) at 4 moments: native start, native SSLT stop, test start frame 10, test STOP frame 10
 *  (c) LCD snapshots (displayed YUV buffer) to LVEnnVk.422 before/during/after the test + whole develop buffer to LVEnnDk.422 (before, middle) */
#define E18_CH 0x2Au   /* Canon uses 0x28 in LV (C0F05040=0xC every frame) => free idx 14 (edmac-memcpy.c 5D3: read 0 5 7 11 14 15) */
#define E18_BASE 0xC0F30A00u
static const uint32_t e7_r[] = { 0xC0F38004u, 0xC0F38008u, 0xC0F38018u, 0xC0F3801Cu, 0xC0F38060u, 0xC0F380E8u, 0xC0F380F0u, 0xC0F38120u,
    0xC0F38124u, 0xC0F38804u, 0xC0F38808u, 0xC0F3881Cu, 0xC0F38824u, 0xC0F38860u, 0xC0F388E8u, 0xC0F38888u,
    0xC0F08070u, 0xC0F08BB8u, 0xC0F26300u, 0xC0F26308u, 0xC0F26400u, 0xC0F26408u, 0xC0F30800u, 0xC0F30808u };
#define E7_NR (sizeof(e7_r) / 4)
static uint32_t (*e7_st)[E7_NR], (*e7_sp)[E7_NR];   /* start / STOP; MEM1: pool */
static uint32_t (*e7_blk)[2][128]; static volatile uint32_t e7_bt[4];   /* 0 native start, 1 native stop, 2 test start frame 10, 3 test STOP frame 10 */
static volatile int e7_idx = -1; 
static void e7_regs(uint32_t (*t)[E7_NR], uint32_t i) { if (!t || i >= D4_N) return; uint32_t *o = t[i]; for (unsigned k = 0; k < E7_NR; k++) o[k] = MEM(e7_r[k]); }   /* only with the kit pool */
static void e7_block(int w)
{
    if (e7_bt[w] || !e7_blk) return;   /* only with the kit pool */
    for (int k = 0; k < 128; k++) { e7_blk[w][0][k] = (uint32_t)shamem_read(0xC0F38000u + 4u * k); e7_blk[w][1][k] = (uint32_t)shamem_read(0xC0F38800u + 4u * k); }   /* MMIO C0F38 reads 0 (write-only) => shadow */
    e7_bt[w] = (uint32_t)get_us_clock() | 1u;
}
/* UNMISTAKABLE PATTERN instead of a shifted scene: 1 RAW row (3640 B, 14 bit) with vertical stripes 0x00/0xFF every 140 B (80 px);
 * RD ch08 reads the SAME row 2342x (off1b = -xb) => if Shrek takes memory, pyramid and LCD = VERTICAL BLACK/WHITE STRIPES. */
#define E10_PAT 4   /* 4 = checkerboard (e39_buf); 3 = 4 packings x 2 brightness levels; 2 = diagnostic pattern (13 brightness bands in 5D3 packing); 1 = stripes 0x00/0xFF; 0 = live RAW +300 rows */
static uint8_t e10_pat[3648] __attribute__((aligned(64)));
/* pattern 3: 4 packings of 14 bit side by side (bands of 448 B = 256 px), each in 2 brightness levels: 0 ML (BE stream, bytes swapped in 16-bit words),
 * 1 BE stream (MSB-first), 2 LSB-first stream, 3 BE stream with swapped 32-bit words. A smooth band = correct packing. */
/* OWN SOURCE: checkerboard 160 px x 160 rows (14-bit ML packing, 2080 x 2280) written into the ML RAW buffer (e39_fill); live RAW data are not valid during the test. */
static uint8_t *e39_buf = 0;
static void e39_block(uint8_t *o, uint32_t v)
{
    struct raw_pixblock *pb = (struct raw_pixblock *)o;
    pb->a = v; pb->b_hi = v >> 12; pb->b_lo = v & 0xFFFu; pb->c_hi = v >> 10; pb->c_lo = v & 0x3FFu; pb->d_hi = v >> 8; pb->d_lo = v & 0xFFu;
    pb->e_hi = v >> 6; pb->e_lo = v & 0x3Fu; pb->f_hi = v >> 4; pb->f_lo = v & 0xFu; pb->g_hi = v >> 2; pb->g_lo = v & 3u; pb->h = v;
}
static int e39_fill(void)
{
    e39_buf = (uint8_t *)(MEM(0x25F1Cu + 0x34u) + 50u * 3640u);   /* from row 50 (2342 rows fit into 2400) */ //   /* alternative: ML RAW buffer (already allocated, 3640 x 2400) from row 100; srm_malloc in LV returns NULL */
    if (!MEM(0x25F1Cu + 0x34u)) { e39_buf = 0; return 0; }
    static uint8_t t[2][3640] __attribute__((aligned(8)));
    for (int k = 0; k < 260; k++) { int sq = k / 20; e39_block(t[0] + 14 * k, (sq & 1) ? 12000u : 1500u); e39_block(t[1] + 14 * k, (sq & 1) ? 1500u : 12000u); }
    uint8_t *c = (uint8_t *)((uint32_t)e39_buf & ~0x40000000u);   /* cached alias for fast writes */
    for (int r = 0; r < 2342; r++) memcpy(c + 3640u * r, t[(r / 160) & 1], 3640);
    sync_caches();
    return 1;
}
static void e10_fill(void)
{
    for (int i = 0; i < 3648; i++) e10_pat[i] = ((i / 140) & 1) ? 0xFFu : 0x00u;
    sync_caches();
}
static volatile uint32_t e13_saved = 0;
#define E21_DS 1   /* 1 = unpacker 08060 (Canon RAW processing), 0 = UNPACK24 08070 */
#define E23_FMT 0x20u   /* raw_twk.c MODE_14BIT=0x20 (ML raw buffer); 0x30 = output of the lossless decoder */
static volatile uint32_t e21_o37274 = 0, e21_saved = 0;
static const uint32_t e14_r[6] = { 0xC0F37000u, 0xC0F37004u, 0xC0F37008u, 0xC0F37010u, 0xC0F3702Cu, 0xC0F37074u }; static uint32_t e14_o[6];
static void e2_hookA(void)   /* engio: before the write C0F380F0=0 (latch) */
{
    if (e2_arm != 1u || !e6_first) return;   /* only after the first rewind */
    if (MEM(0x0002D324u + 0x18u) != 0u) return;                 /* only the LV mode with output A */
    if (og2_rec && RECORDING && (og2_skipn || r5_ttl_on())) {   /* H_LATCH: TTL running (or STOP decided without a1) => this frame without a1, no write to C0F37/C0F08 (e2_arm stays 1) */
        og2_skipn = 0; og2_rc[OG5_LSKIP]++;
        uint32_t g = 0; { const int o = cli(); r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; g = 1u; } sei(o); }   /* reservation without RD => compression immediately */
        if (g) { give_semaphore(r4b_sem); r4b_give++; }
        return; }
    if (r5_hwp) { r5_hwp = 0; const uint32_t hw = &lossless_cbr_t ? lossless_cbr_t : 0u; if (hw && &mlvl_ttl[0] && (int32_t)(hw - mlvl_ttl[1]) > 0) r5_hwl++; else r5_hwlr++; }   /* HW compression at the latch */
    if (r5_skipn || (r5_keep && RECORDING && r5_ttl_on())) { r5_skipn = 0; r5_lskip++; { r5t_t *e = r5_trc(); if (e) e->fl |= 4u; }   /* TTL running => this frame without a1 (e2_arm stays 1) */
        if (r5_ltdp) { r5_ltdp = 0; r5_ltdc[2]++; r5_ltdc[13] = r0_n; r5_ltdc[14] = (uint32_t)get_us_clock() - r0_tstop;   /* FS6: TTL did not finish even by the latch */
            uint32_t g = 0; { const int o = cli(); if (r4b_pend) { r4b_pend = 0; r5_ltdc[3]++; if (r4b_wait) { r4b_wait = 0; g = 1u; } } sei(o); }   /* RD reservation without RD => compression immediately */
            if (g) { give_semaphore(r4b_sem); r4b_give++; } }
        return; }
    if (r5_ltdp) { r5_ltdp = 0; r5_ltdc[1]++;   /* FS6: TTL finished before the latch => frame with a1 */
        const uint32_t dl = (uint32_t)get_us_clock() - r0_tstop; if (dl > r5_ltdc[10]) r5_ltdc[10] = dl;
        const int32_t z = (&mlvl_ttl[0] != 0) ? (int32_t)(mlvl_ttl[2] - r0_tstop) : 0; const uint32_t d = z > 0 ? (uint32_t)z : 0u;
        r5_ltdc[d <= 500u ? 5 : d <= 1000u ? 6 : d <= 1500u ? 7 : d <= 2000u ? 8 : 9]++; r5_ltdc[11] = r0_n; r5_ltdc[12] = d;
        if (d > r5_ltdc[4]) r5_ltdc[4] = d; }
    if (x5a1_on) {   /* 1st a1 frame = window shadow (a1_p1s: y1 30, otherwise wait a frame); every frame latch from the x5 STOP (v1_ts) */
        uint32_t tn = (uint32_t)get_us_clock();
        if (e3_done == 0u && !a1s_ok) {
            uint32_t y = (uint32_t)shamem_read(0xC0F383D4u); a1s_rb0 = y;
            if (a1_p1s && (y >> 16) != 0x801Eu) { a1s_wmiss++; return; }   /* window still live => e2_arm stays 1, routing only on the next frame */
            a1s_ok = 1; a1s_dl = a1s_tarm ? tn - a1s_tarm : 0u;
        }
        if (v1_ts) { uint32_t d = tn - v1_ts; if (d > 3500u) a1_late++; if (d > a1_latemax) a1_latemax = d; if (d > r4a_latmax) r4a_latmax = d; }   /* R4a: max per phase */
    }
    { const uint32_t act = (lvfix_og10ls && og2_rec && RECORDING) ? 1u : 0u, tn = (uint32_t)get_us_clock();   /* OG10LS */
      if (act && (!ogl_was || tn - ogl_t > 150000u)) { ogl_clear(); ogl_c[5]++; }
      ogl_was = act; ogl_on = act; ogl_t = tn; if (act) ogl_c[0]++; }
    static const uint16_t blk[] = { 0x20, 0x24, 0x28, 0x2C, 0x64, 0x68, 0x6C, 0x70, 0x74, 0x78, 0x7C, 0x80, 0x84, 0x88, 0x8C, 0x90, 0x94, 0x98, 0x9C, 0xA0, 0xA4,
                                    0x3D0, 0x3D4, 0x3D8, 0x3DC,
                                    /* EEKO FUN_01e0d8a8 = IN-B processing block 0x830..0x858 + 0xBC0..0xBCC: gains 3C/40, clip 50/54, 5C */
                                    0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x58, 0x5C, 0x3C0, 0x3C4, 0x3C8, 0x3CC };
    if (!(A1F() && TB_ON()))   /* in TB IN-B is not started (e11) and output A <- input A => the A->B copy is skipped in a1_fast */
    for (unsigned i = 0; i < sizeof(blk) / 2; i++) WL(0xC0F38000u + 0x800u + blk[i], (uint32_t)shamem_read(0xC0F38000u + blk[i]));   /* block A -> B */
    a3x_note(0xAAu);   /* A3X: end of the A->B copy */
    /* LV block A = NON-pad mode (38888=0x20030, 38880 H-3): the last rows are pushed out by the next sensor frame; from memory nothing
     * comes => ch13/14 stall at L0 row 2271. Pad mode (Canon memory path): IN generates 3 extra rows => the frame completes. */
    if (TB_ON()) { WL(0xC0F38088u, tb_88()); WL(0xC0F38080u, tb_80()); WL(0xC0F38090u, 0x00030000u);
                   WL(0xC0F38094u, tb_94hi() | ((uint32_t)shamem_read(0xC0F38094u) & 0xFFFFu)); }   /* pad into A; native value from the shadow */
    if (!(A1F() && TB_ON())) {   /* pad B only outside a1_fast+TB */
    WL(0xC0F38888u, tb_88()); WL(0xC0F38880u, tb_80()); WL(0xC0F38890u, 0x00030000u);
    WL(0xC0F38894u, tb_94hi() | ((uint32_t)shamem_read(0xC0F38094u) & 0xFFFFu)); }
    if (!e13_saved) { for (int k = 0; k < 6; k++) e14_o[k] = (uint32_t)shamem_read(e14_r[k]); e13_saved = 1; }
    WL(0xC0F37000u, 0); WL(0xC0F37004u, 0); WL(0xC0F37008u, 0);                              /* ARM ff512f78 set in Canon order */
    WL(0xC0F37010u, (e14_o[3] & ~0x1C0u) | 0x80u);
    WL(0xC0F3702Cu, (e14_o[4] & ~0x3Fu) | 1u);
    WL(0xC0F37074u, (e14_o[5] & ~0x3F00u) | 0xE00u);   /* ARM ff512f78/ff3c2f34: port 2 source selector [8:6]=2 */
    /* input B: q = W/4 = 520 (W = 2080 = full RAW row, xb 3640, no off1b gap), H = 2280; formulas from EEKO 09e08 */
    /* input 2080 px (38870 q_in-1 = 519), crop 3887C = start 16 | end 16+486 (output q=487 as output A); 38878/38884/388A0/388A4 = LV (copy of A) */
    if (!(ser_on && (ser_fl & SV_NO_870))) { WL(0xC0F38870u, ser_on ? ser_r38870 : 0x08E70207u); WL(0xC0F3887Cu, ser_on ? ser_r3887C : ((16u + 486u) << 16 | 16u)); }   /* series values when ser_on */
    if (ser_on && ser_xreg) WL(ser_xreg, ser_xval);   /* one IN-B variable (PA/PB/PC/BC) after the A->B copy and pad */
    if (ser_on && ser_xl) for (const uint32_t *xp = ser_xl; xp[0]; xp += 2) WL(xp[0], xp[1]);   /* coherent set */
    WL(0xC0F08214u, 0); WL(0xC0F08DB0u, 0);   /* EEKO FUN_01e13a72: open the port 2 feed; LV has 1 */
    if (a0_fb == 9u && !TB_ON()) {   /* a0_fb 9: Canon IN-B input (EEKO core emulation, Half): after the block A->B copy and pad B, before routing */
        WL(0xC0F38820u, 0u); WL(0xC0F38824u, ((x5a1_rows - 1u) << 16) | 0x357u); WL(0xC0F38828u, 0u);   /* do NOT overwrite 3882C (CFA phase table 16x2 b): the A->B copy 0xDDDD8888 is right; 0xDDDFFFE8 (emulation artifact) gave white + lines */
        WL(0xC0F38864u, 0x21u); WL(0xC0F38868u, 0x100020A0u); WL(0xC0F3886Cu, 0u);
        WL(0xC0F38870u, 0x01970206u); WL(0xC0F38874u, 1u); WL(0xC0F38878u, 0x02070001u); WL(0xC0F3887Cu, 0x02060000u);
        WL(0xC0F38880u, 0x01980000u); WL(0xC0F38884u, 0x01730000u); WL(0xC0F388A0u, 0x02070000u); WL(0xC0F388A4u, 0x02080000u);
        
    }
    WL(0xC0F38804u, 0x80000000u); WL(0xC0F38860u, 0);                                   /* reset input B */
    if (TB_ON()) WL(0xC0F3801Cu, 0x22u);   /* A <- port 2 (DSUNPACK); output A <- input A (native) */
    else { WL(0xC0F3881Cu, 0x22u); WL(0xC0F38120u, 2); WL(0xC0F38018u, 1); WL(0xC0F38124u, 0); }    /* B <- port 2; output A <- input B */
    a0_fb = (a0_b && x5a1_on && !RECORDING) ? a0_b : 0u;   /* A0: input variant for this frame (1 = B1, 2 = B2, 4 = B4) */
    if (a0_70w && a0_fb < 2u) { WL(0xC0F37070u, a0_37070); a0_70w = 0u; }   /* B2/B4 -> A/B1: 37070 back to the LV value */
    if (a0_78w && a0_fb != 4u) { WL(0xC0F08078u, a0_78); a0_78w = 0u; }      /* B4 -> other: 08078 back (shadow) */
    if (a0_b8w && a0_fb != 8u) { WL(0xC0F08654u, a0_654); WL(0xC0F08DB8u, a0_db8); WL(0xC0F08580u, a0_580); a0_b8w = 0u; }   /* B8 -> other: "open" bits back (shadow) */
    if (a0_fb == 8u) {   /* B8: full Canon open (FUN_01e13a72 case 0) */
        if (!a0_b8sv) { a0_580 = (uint32_t)shamem_read(0xC0F08580u); a0_654 = (uint32_t)shamem_read(0xC0F08654u); a0_db8 = (uint32_t)shamem_read(0xC0F08DB8u); a0_b8sv = 1u; }
        WL(0xC0F08654u, 1u); WL(0xC0F08DB8u, 1u); WL(0xC0F08580u, a0_580 | 0x11u); a0_b8w = 1u; 
    }
    if (a0_fb == 4u) { if (!a0_78sv) { a0_78 = (uint32_t)shamem_read(0xC0F08078u); a0_78sv = 1u; } WL(0xC0F08078u, 0u); a0_78w = 1u; }   /* B4: + 08078 = 0 */
    if (a0_fb >= 2u) {   /* B2: + crossbar 37070[29:24] = 0x0E (target UNPACK24 <- memory input) as in Canon RawToSsrawToYuv */
        if (!a0_70sv) { a0_37070 = (uint32_t)shamem_read(0xC0F37070u); a0_70sv = a0_37070 ? 1u : 2u; }   /* LV 0xE12 (measured); shadow 0 => unknown value => B2 does not write (= B1) */
        if (a0_70sv == 1u) { WL(0xC0F37070u, (a0_37070 & ~0x3F000000u) | 0x0E000000u); a0_70w = 1u; }
    }
    if (a0_fb) {   /* A0 B: UNPACK24 08070 on read conn 0 (EEKO RawToSsraw core, emulated: 08BB8 1, 08074 fmt, 08260 0, 08BC0 1); DSUNPACK/37270 stopped */
        WL(0xC0F37270u, 0x80000000u); WL(0xC0F08060u, 0x80000000u); WL(0xC0F08070u, 0x80000000u);
        WL(0xC0F08BB8u, 1u); WL(0xC0F08074u, E23_FMT); WL(0xC0F08260u, 0u); WL(0xC0F08BC0u, 1u); a0_used = 1u;
    } else {
    if (a0_used) { WL(0xC0F08BC0u, 0u); WL(0xC0F08BB8u, 0u); WL(0xC0F08074u, 0u); WL(0xC0F05020u, 0u); }   /* A0: frame A after B => LV values of UNPACK24 + conn 0 (measured 0) */
    {   /* Canon "RAW processing" path: unpacker 08060 on conn 1, 37270/37274, 37010 bit0 */
        if (!e21_saved) { e21_o37274 = (uint32_t)shamem_read(0xC0F37274u); e21_saved = 1; }
        WL(0xC0F37010u, ((e14_o[3] & ~0x1C0u) | 0x80u) | 1u);
        WL(0xC0F37270u, 0x80000000u); WL(0xC0F37274u, 2u);
        WL(0xC0F08060u, 0x80000000u); WL(0xC0F08064u, E23_FMT); WL(0xC0F08068u, 0); WL(0xC0F08104u, 0); WL(0xC0F08274u, 0); WL(0xC0F08BA8u, 1);   /* access mode p7=2 (Canon RawToSsraw: DM_EN 0, mode2 1) */
    }
    }
    /* LV per frame ff509c6c(p1=2 port1, p2=0x10011 IN-A) => port1/IN-A without consumer => backpressure => stall.
     * Canon memory path: p1=4 (port2), p2=0x40002 (IN-B + output A source = IN-B) => overwrite the SSLT state, Canon start/stop does the rest. */
    if (!e3_p_saved) { e3_p1 = MEM(0x0002D324u + 0x24u); e3_p2 = MEM(0x0002D324u + 0x28u); e3_p_saved = 1; }
    if (TB_ON()) { MEM(0x0002D324u + 0x24u) = 4u; MEM(0x0002D324u + 0x28u) = 0x10011u; }   /* port 2 + IN-A */
    else { MEM(0x0002D324u + 0x24u) = 4u; MEM(0x0002D324u + 0x28u) = 0x40002u; }
    ogl_on = 0u;
    e3_route = 1; e2_arm = 3;                                                          /* => Canon now does the latch 380F0 0->1 */
}
/* START ORDER as Canon (EEKO 1ad9a/c9fe case 6): StartEDmac wA/wB (ch13/14) -> Shrek enable
 * (38804/38860/38808) -> 08070=1 -> StartEDmac RD LAST. Doing all of it at C0F42000=1 is too early (BEFORE Canon starts ch13).
 * HP timer 50 us poll: as soon as ch13 runs => enable + start ch08; cap 4 ms => start anyway (e11_to). */
static volatile uint32_t e11_t = 0, e11_to = 0, e11_ok = 0; static uint32_t e11_w[48];
/* "RD did not start" counters (passive): the e11 chain carries a frame tag (priv = e11_gen) => ticks of this frame, 1st tick after arming,
 * silent ends (e2_state != 2), stale ticks (tag of another frame). The DryOS HPTimer ISR (ROM FF9F723C, base 0x24CC0) services ONLY the
 * head timer of the list and drops an interrupt of another channel (counter base-8, bits base-4, channel mask base-0x14) => that timer
 * does not fire (presumably only after the 20-bit counter wraps, ~1.05 s). */
static volatile uint32_t e11_gen = 0, e11_tk = 0, e11_t1 = 0, e11_xs = 0, e11_old = 0, e11_oldage = 0, e11_tkmax = 0, e11_d0 = 0, hpt_d0 = 0;
/* RD consumption timeline (bytes read) in 1 test frame (frame 10): HP timer 2 ms x 22 from RD start */
static uint32_t e32_t[24], e32_p[24], e32_run[24]; static volatile uint32_t e32_n = 0, e32_on = 0, e32_t0 = 0, e32_src = 0;
static void e32_tick(int last_expiry, void *priv)
{
    uint32_t i = e32_n; if (i >= 24u || !e32_on || fx_pwr_ev) { e32_on = 0; return; }   /* nothing after the power switch (no HP timer) */
    e32_t[i] = (uint32_t)get_us_clock() - e32_t0; e32_p[i] = MEM(E18_BASE + 8u) & 0x3FFFFFFFu; e32_run[i] = MEM(E18_BASE) & 1u; e32_n = i + 1;
    SetHPTimerAfterNow(2000, e32_tick, e32_tick, 0);
}
/* SOURCE PROTECTION: during the test the ML slurp (ch4) overwrites the RAW buffer with broken data (our prepro changes 37xxx/08214), so the
 * test read its own garbage (upper ~45 % noise). Every test frame: HP timer 200 us x 30 from RD start; if ch4 runs => AbortEDmac(4). */
static volatile uint32_t e38_n = 0, e38_ab = 0, e38_on = 0, e38_cont = 0, e38_loop = 0;
static void e38_tick(int last_expiry, void *priv)
{
    if ((!e38_on && !e38_cont) || fx_pwr_ev) { e38_loop = 0; return; }   /* nothing after the power switch */
    /* e38 ticks (cost in the Stop->Start window) */
    if (MEM(0xC0F04400u) & 1u) { if (RECORDING || r5_rm) r5_ch4++; else if (ser_on && (ser_fl & SV_NO_CH4AB)) ser_ch4_seen++; else { AbortEDmac(4u); e38_ab++; } }   /* series (SV_NO_CH4AB): count only; during REC ch4 = recording => never abort */
    if (e38_cont || ++e38_n < 30u) hpk_arm(200, e38_tick, 2, 0); else { e38_on = 0; e38_loop = 0; }
}
static void e11_go(uint32_t now, int run13);
static void e11_tick(int last_expiry, void *priv)
{
    if (fx_pwr_ev) return;   /* after the 1st power-switch event no RD start and no timer re-arm */
    uint32_t now = (uint32_t)get_us_clock();
    if ((uint32_t)priv != e11_gen) { e11_old++; e11_oldage = now - e11_t; }   /* tick of a stale frame's chain (counter only) */
    else { if (!e11_tk) e11_t1 = now - e11_t; if (++e11_tk > e11_tkmax) e11_tkmax = e11_tk; }
    int run13 = (MEM(0xC0F26300u) & 1u) != 0;
    if (!run13 && now - e11_t < 4000u && e2_state == 2u) { hpk_arm(50, e11_tick, 0, priv); return; }   /* frame tag passed on */
    if (e2_state != 2u) { e11_xs++; return; }   /* silent end of the chain */
    if (r5_cpend) {   /* RD during REC */
        const uint32_t ttl = r5_ttl_on(), ds = now - r0_tstop;
        r5t_t *e = r5_trc();
        if (ttl && ds < 22000u) { if (!(r5_tfl & 16u)) { r5_tw++; r5_tfl |= 16u; if (e) e->fl |= 16u; } hpk_arm(100, e11_tick, 0, priv); return; }
        r5_cpend = 0;
        const uint32_t bufc = (slr_n != r5_slrn0 && r5_slr == r5_done) ? 1u : 0u;
        const int32_t dh = (int32_t)(now - es2_tisr); const uint32_t late = (es2_act && es2_tisr && dh > (int32_t)R5_RDLATE && dh < 20000) ? 1u : 0u;   /* signed time */
        if (ttl || bufc || late) {   /* frame without RD: SSLT without data => rollback + rewind in STOP (as R4a); do not wait for compression any more */
            if (ttl) { r5_rdskip++; if (e) e->fl |= 2u; } else if (bufc) { r5_bufskip++; if (e) e->fl |= 4u; } else { r5_rdlate_n++; if (e) { e->fl |= 4u; e->hw = r5_t10(now, es2_tisr); } }   /* rd 0..0 + hw = skipped late */
            o4_barm = 0;
            if (r4b_pend) { r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; } }
            return;
        }
        if ((r5_tfl & 16u) && ds > r5_twmax) r5_twmax = ds;
        ConnectReadEDmac(E18_CH, 1u);
        if (es2_act) g1_rdnote(now, e);
        r5_slrnrd = slr_n; if (e) { e->rg = r5_t10(now, r0_tstop); const uint32_t c = sw_rows(); e->c4r = (uint16_t)c; e->hw = es2_tisr ? r5_t10(now, es2_tisr) : 0xFFFFu; }   /* how many rows of the new frame ch4 already has at RD start (0 = RD before the stream) */
    }
    if (og2_cpend) {   /* OG5: RD during REC: read conn 1 only here (HP timer interrupt => atomic vs compress_task) and only when TTL is not running and the reservation holds */
        og2_cpend = 0;
        if (r5_ttl_on() || !r4b_pend) {   /* TTL already running / deadline passed => frame without RD (SSLT without data => STOP rollback + rewind, LCD keeps the previous one), no write to C0F37/C0F08 */
            og2_rc[OG5_E11SK]++;
            r4b_pend = 0; if (r4b_wait) { r4b_wait = 0; give_semaphore(r4b_sem); r4b_give++; }
            return;
        }
        ConnectReadEDmac(E18_CH, 1u);
        og2_sln0 = og2_sln; og2_rdrun = 1u; og2_rc[OG5_RDS]++;   /* until e2_rd_done / abort */
    }
    e11_go(now, run13);
}
static void r5h_note(void)   /* from r4b_tick on the 1st deadline postponement (RD still running) */
{
    r5h_n++;
    if (r5h_k >= R5H_N) return;
    volatile int32_t *h = r5h[r5h_k];
    r5t_t *e = r5_trc();
    h[0] = (int32_t)(e2_t0 - r0_tstop); h[1] = e ? (int32_t)e->la : -1; h[2] = e ? (int32_t)e->st : -1; h[3] = (int32_t)r5_vdrd;
    h[4] = (int32_t)((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) - (e2_src & 0x1FFFFFFFu)); h[5] = -1; h[6] = -1; h[7] = 0; h[8] = -1; h[9] = -1; h[10] = (int32_t)(e2_src & 0x1FFFFFFFu); h[11] = (int32_t)r0_n; h[12] = -1; h[13] = 0; h[14] = 0; r5h_p = 1u;
    r5h_ptr = MEM(E18_BASE + 8u); r5h_same = 0;
}
static void r5h_stop(void)   /* in STOP, when the postponement lasted until here */
{
    if (!r5h_p || r5h_k >= R5H_N) return;
    volatile int32_t *h = r5h[r5h_k];
    h[6] = (MEM(E18_BASE) & 1u) ? 1 : 0; h[5] = (int32_t)((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) - (e2_src & 0x1FFFFFFFu));
    r5h_p = 0; r5h_k++;
}
static uint32_t r5h_stuck(void)   /* from r4b_tick (HP timer) after every 1 ms postponement: 1 = RD was stuck and is cancelled */
{
    if (!(MEM(E18_BASE) & 1u)) return 0;
    const uint32_t p = MEM(E18_BASE + 8u);
    if (p != r5h_ptr) { r5h_ptr = p; r5h_same = 0; return 0; }
    if (++r5h_same < 2u) return 0;
    const int32_t c13 = (MEM(0xC0F26300u) & 1u) ? 1 : 0, c14 = (MEM(0xC0F26400u) & 1u) ? 1 : 0, c4r = (MEM(0xC0F04400u) & 1u) ? 1 : 0;   /* + ch4 (write of the next frame) */
    const uint32_t c4p = MEM(0xC0F04408u) & 0x1FFFFFFFu;
    AbortEDmac(E18_CH);
    const uint32_t ta = (uint32_t)get_us_clock();
    while ((MEM(E18_BASE) & 1u) && ((uint32_t)get_us_clock() - ta) < 200u) { }
    W(0xC0F08060u, 0x80000000u); W(0xC0F37270u, 0x80000000u);   /* as in e2_rd_done: the compression stream (read conn 1) must not leak into our path */
    r5_rdrun = 0;
    { r5t_t *e = r5_trc(); if (e) e->x3 |= 0x04u; }   /* R5T x3 4 = RD cancelled at the deadline (stuck) */
    if (r5h_p && r5h_k < R5H_N) { volatile int32_t *h = r5h[r5h_k]; h[7] = 1; h[8] = c13; h[9] = c14; h[12] = c4r; h[13] = (int32_t)(c4p - (r5_slr & 0x1FFFFFFFu)); h[14] = (int32_t)(r5_slr & 0x1FFFFFFFu); h[5] = (int32_t)((p & 0x1FFFFFFFu) - (e2_src & 0x1FFFFFFFu)); h[6] = (MEM(E18_BASE) & 1u) ? 1 : 0; r5h_p = 0; r5h_k++; }
    return 1;
}
static void e11_go(uint32_t now, int run13)   /* RD start */
{
    if (r5_keep && RECORDING) r5_vdrd = (evf_ctx_ok() && MEM(EVF_CTX + 0x3Cu)) ? 1u : 0u;   /* probe: ctx+0x3C at RD start */
    if (r5_keep && RECORDING) r5_rdrun = 1u;   /* RD during REC running (until e2_rd_done / STOP) */
    if (r5_keep && RECORDING) { const uint32_t a = e2_src & 0x1FFFFFFFu; uint32_t k = 0; while (k < R5S_N && r5s_a[k] && r5s_a[k] != a) k++; if (k < R5S_N) { r5s_a[k] = a; r5s_c[k]++; } else r5s_x++; }   /* probe */
    if (run13) e11_ok++; else e11_to++;
    if (d4_n < 48u) e11_w[d4_n] = (now - e11_t) | (run13 ? 0 : 0x80000000u);
    if (a0_fb == 9u) { W(0xC0F08BB8u, 0u); W(0xC0F08BB8u, 1u); }   /* a0_fb 9: EEKO order: 08BB8 0->1 before the IN-B start */
    if (!TB_ON()) { W(0xC0F38804u, 1); W(0xC0F38860u, 1); W(0xC0F38808u, 1); }   /* via the journal (W); TB: do not start IN-B */
    if (a0_fb) { if (a0_fb != 9u) { W(0xC0F08BB8u, 0u); W(0xC0F08BB8u, 1u); } W(0xC0F08070u, 1u); }   /* A0 B: EEKO start order: 08BB8 0->1, UNPACK24 before RD (a0_fb 9: 08BB8 already before IN-B) */
    else { W(0xC0F37270u, 1); W(0xC0F08060u, 1); }
    e2_t0 = (uint32_t)get_us_clock();
    if (og7_pend) { og7_pend = 0u; a3x_note(0xADu); SetEDmac(E18_CH, (void *)og7_src, og7_inf, 0x1000); a3x_note(0xAEu); og7_c[1]++; }   /* OG7ED */
    StartEDmac(E18_CH, 2); a3_mark(1); a3x_tk[(a3_ri - 1u) % A3_RN] = (uint8_t)(e11_tk > 255u ? 255u : e11_tk);   /* A3X: e11 ticks before the RD start */
    if (a3x_ctx && (MEM(a3x_ctx + 0x38u) & 1u)) a3x_w[(a3_ri - 1u) % A3_RN] |= 16u;   /* A3X: Canon handler still running at our RD start */
    if (MEM(0xC0F04400u) & 1u) { if (RECORDING || r5_rm) r5_ch4++; else if (ser_on && (ser_fl & SV_NO_CH4AB)) ser_ch4_seen++; else { AbortEDmac(4u); e38_ab++; } }   /* series (SV_NO_CH4AB): count only; during REC ch4 = recording => never abort */
    CZ9_EV(rd);
    if (!A1F()) { e38_n = 0; e38_on = 1; if (!e38_loop) { e38_loop = 1; hpk_arm(200, e38_tick, 2, 0); } }   /* e38: the only timer; a1_fast without e38 */
    if (d4_n == 10u && !e32_n && !A1F()) { e32_t0 = e2_t0; e32_src = e2_src; e32_on = 1; SetHPTimerAfterNow(500, e32_tick, e32_tick, 0); }   /* RD consumption timeline (e32), not in a1_fast */
}
static void e2_hook_in(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* engio: C0F42000=1 (after the Canon enables); body, wrapper e2_hook below */
{
    e2_kick++; a3_mark(0);
    if (e2_arm != 3u) return;
    e2_arm = 2;
    uint32_t src = MEM(0x25F1Cu + 0x34u);
    if (src) src += E3_SHIFT * 3640u;
    src = e39_buf ? (0x40000000u | (uint32_t)e39_buf) : 0;
    if (ser_on && (ser_fl & SV_SEQ) && ser_seq_n) src = 0x40000000u | (uint32_t)ser_seq[(e3_done / (ser_seq_hold ? ser_seq_hold : 1u)) % ser_seq_n];   /* next frame of the clip */
    if (ser_on && (ser_fl & SV_SEQ) && ps.show) { src = 0x40000000u | ps.show; ps.shown_n++; if (ps.show != ps.show_last) { ps.show_last = ps.show; ps.show_new++; } }   /* stream: last decoded frame */
    e2_src = src;
    if (!src) { e3_left = 1; e2_state = 2; return; }   /* no source => 1 empty frame + NORMAL cleanup (state 9 left p1/p2 in memory mode => freeze even after reinit) */
    static struct edmac_info inf; memset(&inf, 0, sizeof(inf)); inf.xb = 3640u; inf.yb = 2309u + E4_EXTRA; 
    inf.xb = 3640u; inf.off1b = 0u; inf.yb = (E10_PAT == 4) ? 2341u : 2279u;
    inf.yb = hg->rd_yb(inf.yb);   /* native H + 62 rows (1x3: 2280 + 62 = 2342) */
    if (a0_fb == 6u && hg == &hg_x5 && x5a1_y2 > 16u) { inf.yb = x5a1_y2 + 2u; }   /* A0 B6: RD to the window end + 3 rows (y2 + 3 - 1) */
    if (src && hg == &hg_x5) {   /* x5: row = full RAW row (38024 x 14 b = RAW pitch), IN-A crops the window itself; step/shift only in the read descriptor (0 CPU, RAW unchanged) */
        uint32_t st = x5a1_step ? x5a1_step : 1u, xb = x5a1_xb, rows = inf.yb + 1u, ks = 0u;   /* no K in this path (ks = 0) */
        if (pa_x5 && ps.on && ps.show) { src = 0x40000000u | ps.show; pa_n++; ps.shown_n++; if (ps.show != ps.show_last) { ps.show_last = ps.show; ps.show_new++; } }   /* player 1x1: slot = RAW replica (row 0 = ps.show), x5 shifts unchanged */
        else if ((x5_o4(x5_wm) || X5_HALF(x5_wm)) && r5_rm) { if (r5_done) { src = 0x40000000u | r5_done; r5_srcn++; } else r5_srcno++; }   /* REC mode: frame N in the target of the last slurp (mlv_lite) */
        else if (x5_o4(x5_wm) && r2_act && r2_done == 1u && (r2_ok & 2u)) { src = 0x40000000u | r2_fs; r2_rd[1]++; }   /* RAW2: finished frame N is in RAW2 */
        else if (x5_o4(x5_wm)) r2_rd[0]++;
        uint32_t s2 = (uint32_t)((int32_t)src + x5a1_r0 * (int32_t)xb) - ks, span = ((rows - 1u) * st + 1u) * xb, g8 = (a1_g8 && (xb == 5992u || xb == 6552u)) ? 1u : 0u;   /* + 3.5K (RAW 3744 px) */
        if (g8) span += xb / 2u;   /* g8: the last row reads padding = first xb/2 B of the next row (3.3K 2996) */
        if (x5_wm == 1636u && a1t_en && !g8) {   /* a1T: flat RD (no g8), source +B0 (L, RAW 142..1773) / +B0 + 2856 B (R = +1632 px, 1774..3405); CFA phase unchanged */
            uint32_t t = a1t_c & 1u, dt = (uint32_t)get_us_clock() - a1t_t7;
            a1t_c++; s2 += a1t_b0 + (t ? 2856u : 0u);
            x5_tof[a1t_pi & 1u] = t; a1t_rd[t]++;   /* pyramid set of this frame (AW sel 7 before the SSLT start) => the develop that reads it writes half t */
            if (a1t_n7 == 1u && dt < 5000u) a1t_ord_ok++;
            else a1t_ord_bad++;
            if (dt < a1t_dtmin) a1t_dtmin = dt;
            if (dt > a1t_dtmax) a1t_dtmax = dt;
            a1t_n7 = 0;
            if (a1t_mode && x5_cur_t <= 1u && x5cp_alive) x5cp_kick_e();   /* early copy: x5_cur_t/po = develop k-1 (AW sel 0xD of the previous frame) */
        }
        uint32_t o4 = 0u;
        if (x5_o4(x5_wm) && !g8) {   /* + 1799 (o4q); O4: block A = left half (source +B0, RAW 142..1773), block B = right (+63 RAW rows + 2856 B), each O4_NB rows of step 3 over the full RAW height */
            uint32_t dt = (uint32_t)get_us_clock() - a1t_t7;
            o4_rawb = src & 0x1FFFFFFFu;   /* start of RAW before r0 (= target of the ML slurp ch4) */
            s2 += a1t_b0;
            if (rows == 2u * O4_NB - 1u && st == o4q->st && xb == o4q->xb) { o4 = 1u; o4_sb = s2 + O4_DB; span = O4_DB + ((O4_NB - 1u) * st + 1u) * xb; x5_tof[a1t_pi & 1u] = 0u; o4_nfr++; }
            else o4_geo_bad++;   /* window/step differs from the plan => flat read L, output "live" (2) without copy */
            if (RECORDING && r5_keep) { r5t_t *e = r5_trc(); if (e) { e->n7 = (uint8_t)(a1t_n7 > 255u ? 255u : a1t_n7); e->a7 = (uint8_t)(dt / 100u > 255u ? 255u : dt / 100u); }   /* pyramid set for this RD */
                const r5t_t *p = (r5_trn >= 2u) ? r5_tre(r5_trn - 2u) : 0;   /* +3C of the previous interval (after VD) => AW7 of this frame? */
                if (p && p->kc != 0xFFFFu) { if (p->x3 & 0x80u) aw_nv++; else if (p->x3 & 1u) { if (!a1t_n7) aw_ag++; else aw_d1++; } else { if (!a1t_n7) aw_d0++; else aw_ok++; } } }
            if (a1t_n7 == 1u && dt < 5000u) a1t_ord_ok++;
            else a1t_ord_bad++;
            if (dt < a1t_dtmin) a1t_dtmin = dt;
            if (dt > a1t_dtmax) a1t_dtmax = dt;
            a1t_n7 = 0;
            if (!o4_ck && x5_cur_t == 0u && x5cp_alive) x5cp_kick_o4p(x5_cur_po, a1t_taw);   /* develop k-1 = O4 frame (AW sel 0xD) => copy of the R block to the upper right */
            if (o4) { o4_thk = (uint32_t)get_us_clock(); o4_sl0 = slr_n; o4_hsrc = (r2_fs && o4_rawb == r2_fs) ? 1u : 0u;
                      o4_hon = (!RECORDING || !es2_act) ? 1u : 0u; if (o4_hon) o4_h0 = o4_hash(o4_rawb); else g1_hashn++; }   /* during REC no fingerprint (24 uncached reads before the START write) */   /* + e2_hook_in time, slurps */   /* fingerprint of the RAW source at RD start */
        }
        if (xb && rows > 1u && s2 >= 0x40001000u && s2 < 0x60000000u && span < 0x60000000u - s2) {
            src = s2; e2_src = s2; inf.xb = xb; inf.off1b = xb * (st - 1u); 
            if (g8) {   /* g8: xb/28 tiles of 14 B with a 14 B skip + padding xb/2, skip back -xb/2 (+ step DC2); 3.3K 214 / 2996, 3.5K 234 / 3276 */
                inf.xa = 14u; inf.xn = xb / 28u; inf.off2a = 14u; inf.off2b = 14u; inf.ya = 0u; inf.yb = 0u; inf.xb = xb / 2u;
                inf.off3 = (uint32_t)((int32_t)(xb * (st - 1u)) - (int32_t)(xb / 2u)); inf.yn = rows - 1u; inf.off1a = 0u; inf.off1b = 0u; 
            }
            if (o4 && o4_cur == 1u) {   /* R1: 1 start, 2 tiles (xn 1, yn 0): A O4_NB rows from sA, skip off2b, B O4_NB rows from sB (emulated o4_geom model); xn 0 + yn (negative off3) finished only 2/48 */
                const uint32_t i24 = (O4L_SET(x5a1_wt) && xb == o4q->xb && st == o4q->st) ? ((uint32_t)shamem_read(0xC0F38024u) & 0xFFFFu) : 0u, rl = (i24 == (o4l_w(x5a1_wt) & 0xFFFFu)) ? o4l_rl(x5a1_wt) : xb;   /* W/row per set (3.5K 1920 / 3360 B) */   /* O4L: read length per IN-A W of this frame */
                if (O4L_SET(x5a1_wt)) { if (o4l_rbf == 0xFFFFFFFFu) o4l_rbf = (uint32_t)shamem_read(0xC0F38024u); if (rl != xb) o4l_nl++; if (o4l_req && rl == xb) o4l_mis++; if (!o4l_req && rl != xb) o4l_bad++; }
                o4l_cur = (rl != xb) ? 1u : 0u; o4l_end = (o4_sb + (O4_NB - 1u) * st * xb + rl) & 0x1FFFFFFFu;
                inf.xn = 1u; inf.xa = rl; inf.xb = rl; inf.ya = 0u; inf.yb = O4_NB - 1u; inf.off1b = xb * st - rl; inf.off1a = inf.off1b; inf.off2a = 0u; inf.yn = 0u; inf.off3 = 0u;   /* rl = xb => same as the plain flat read (off1 xb*(st-1)) */
                inf.off2b = (uint32_t)((int32_t)o4_sb - (int32_t)(s2 + (O4_NB - 1u) * st * xb + rl));   /* -11 777 416 = 0xFF4C4A78 (rl = xb); O4L rl 3038 => 0xFF4C5602 (emulated o4_lean_geom) */
                o4_barm = 4u;
            } else if (o4) { o4l_cur = 0u; inf.yb = O4_NB - 1u; o4_bsrc = o4_sb; o4_bfr = e3_done; o4_barm = 1u; }   /* R2: block A now, block B from the CBR (o4_btick) */
            else if (X5_HALF(x5_wm) && !hl_off && !g8) {   /* + X0 Half (start +hl_c) */   /* HL1 Half-lean: lean RD ONLY when the readback of IN-A W and window x of this frame = lean (W and window from one crop_rec write) */
                const uint32_t i24 = (uint32_t)shamem_read(0xC0F38024u) & 0xFFFFu, w1 = (uint32_t)shamem_read(0xC0F383D4u) & 0x7FFFu;
                if (o4l_rbf == 0xFFFFFFFFu) o4l_rbf = (uint32_t)shamem_read(0xC0F38024u);
                if (i24 == (HL_W & 0xFFFFu) && w1 == HL_X1) { src = s2 + hl_c(x5_wm); e2_src = src; inf.xb = HL_RL; inf.off1b = xb * st - HL_RL; o4l_nl++; o4l_cur = 1u; hl_barm = 1u;
                                                              o4l_end = (src + (rows - 1u) * st * xb + HL_RL) & 0x1FFFFFFFu; }
                else { o4l_cur = 0u; if (o4l_req) o4l_mis++; if (i24 == (HL_W & 0xFFFFu)) o4l_bad++; }
            }
        } else { x5a1_rd_bad++; e2_src = 0; e3_left = 1; e2_state = 2; return; }   /* outside RAM => 1 empty frame + normal cleanup */
    }
    if (src && ps.on && hg == &hg_nat && hr_step > 1u) {   /* 1x3 clip in native: reader only; Shrek/develop geometry native */
        uint32_t s2 = src + (uint32_t)(hr_row0 * (int32_t)inf.xb), hi = s2 + (inf.yb * hr_step + 1u) * inf.xb;
        if ((s2 & 0xE0000000u) == 0x40000000u && hi < 0x5F000000u && hi > s2) { src = s2; inf.off1b = (hr_step - 1u) * inf.xb; hr_n++; }
        else hr_skip++;
    }
    uint32_t og2c_cur = 0u;   /* this frame's RD uses the centred 2.46 shape */
    if (src && og2_on && hg == &hg_nat) {   /* live RAW open gate / anamorphic full-res; Shrek/develop/LCD geometry native (H + 62 rows) */
        if (og2_rec && RECORDING && og2_done) { src = 0x40000000u | og2_done; og2_rc[OG5_SRC]++; }   /* OG5: during REC the completed buffer of the mlv_lite double buffer (slurp target before this STOP; TTL compresses the same one), not raw_info.buffer */
        const uint32_t p = og2_pitch, rows = inf.yb + 1u, ctr = (og2_k == 1u && og2_pv == 2u) ? 1u : 0u;   /* request captured at session start */
        /* Full: row j of input IN-A = RAW og2_r0 + 3j (+ og2_c0 B only OG); Centre (only OG): 1:1 centre of the area, RAW columns 1920..3999
         * (3360 B), rows 1323..2672 (native active centre 1111.5 / 672.5 <-> RAW 3035.5 / 1994.5; even => CFA parity), step 1 */
        const uint32_t s2 = ctr ? src + 1323u * p + 3360u : (uint32_t)((int32_t)src + og2_r0 * (int32_t)p + (og2_k == 1u ? og2_c0 : 0));   /* Centre row 1323 (Bayer phase) */
        const uint32_t span = ctr ? (rows - 1u) * p + 3640u : ((rows - 1u) * 3u + 1u) * p + 1024u;   /* farthest byte read from s2 */
        if (p && rows > 1u && s2 >= 0x40001000u && s2 < 0x60000000u && span < 0x60000000u - s2) {   /* as in x5: read only within RAM (uncached alias) */
            src = s2; e2_src = s2; 
            if (ctr) inf.off1b = p - 3640u;   /* 6748 B = rest of the RAW row; xb 3640 (2080 px) */
            else if (og2_k == 1u) {   /* 259 tiles of 14 B with a 28 B skip + last 14 B = 3640 B (2080 px) per row; next by 3 RAW rows: off3 = 3*10388 - (259*42 + 14) = 20 272 */
                inf.xa = 14u; inf.xn = 259u; inf.off2a = 28u; inf.off2b = 28u; inf.xb = 14u; inf.ya = 0u; inf.yb = 0u;
                inf.yn = rows - 1u; inf.off1a = 0u; inf.off1b = 0u; inf.off3 = 3u * p - (259u * 42u + 14u);
            } else if (og2_k == 3u && lvfix_og2c && og2_t3ok && !og2c_off && rows == 1350u) {   /* centred (OG2_A3_T): group 0 = A0 black tail step 3,
                                     * off2a back to RAW R0, B0 image; group 1 = A1 + B1 image step 3 continuing into the black tail */
                const uint32_t b0 = (uint32_t)((int32_t)s2 - og2_r0 * (int32_t)p);   /* RAW row 0 of this frame's buffer */
                src = b0 + OG2_A3_Z * p; e2_src = src;
                inf.xa = p; inf.xb = p; inf.xn = 1u; inf.yn = 1u; inf.ya = OG2_A3_T - 1u; inf.yb = rows / 2u - OG2_A3_T - 1u;
                inf.off1a = 2u * p; inf.off1b = 2u * p; inf.off2b = 2u * p; inf.off3 = 2u * p;
                inf.off2a = (uint32_t)((int32_t)(OG2_A3_R0 * p) - (int32_t)((OG2_A3_Z + 3u * (OG2_A3_T - 1u) + 1u) * p));   /* -11 589 760 = 0xFF4F2780 */
                og2c_cur = 1u;
            } else if (og2_k == 3u) {   /* 5.7K 2.46 (OG2_A3_YN, lvfix_og.inc): yn iterations of row a + off2a 2p, row b + off3 2p = image rows step 3, then the final
                                     * block 2 x (yb + 1) contiguous rows of the black tail (off1a = off1b = off2b = 0) => last RAW row 2958, inside the 13.5 MB
                                     * Canon default RAW buffer (a plain step 3 over H + 62 rows would read up to row 4024 = 14.65 MB) */
                inf.xa = p; inf.xb = p; inf.xn = 1u; inf.ya = 0u; inf.yn = OG2_A3_YN; inf.yb = rows / 2u - OG2_A3_YN - 1u;
                inf.off1a = 0u; inf.off1b = 0u; inf.off2a = 2u * p; inf.off2b = 0u; inf.off3 = 2u * p;
            } else inf.off1b = 2u * p;   /* full rows of 3640 B, step 3 (same shape as the 1x3 clip) */
        } else { og2_rdbad++; e2_src = 0; e3_left = 1; e2_state = 2; return; }   /* outside RAM => 1 empty frame + normal cleanup */
    }
    og2_cpend = 0u;   /* OG5: flag only for the e11 chain of this frame */
    if (r5_keep && RECORDING && !a0_fb && E21_DS) r5_cpend = 1u;   /* during REC connect conn 1 only at RD start, only when TTL is not running (e11_tick) */
    else if (og2_rec && RECORDING) og2_cpend = 1u;   /* OG5: the same rule for og2 during REC (e11_tick) */
    else ConnectReadEDmac(E18_CH, a0_fb ? 0u : (E21_DS ? 1u : 0u));   /* A0 B: read conn 0 (C0F05020 = idx 0xE, emulated) */
    /* Canon RAW processing C0F05024=0xD => conn 1 */   /* ConnectRead base = C0F05020 (ROM literal ffa03098) => Canon C0F05020=0xC = CONN 0 <- ch 0x28; conn 8 = live chain */
    if (o4_barm == 1u) o4_ib = inf;   /* R2: block B = the same flat descriptor */
    a3x_note(0xABu);   /* A3X: cost of the RD channel setup */
    if (lvfix_og7ed && lvfix_og5rs && og2_rec && RECORDING) { if (og7_pend) og7_c[2]++; og7_src = src; og7_inf = &inf; og7_pend = 1u; og7_c[0]++; }   /* OG7ED: set at the RD start */
    else { og7_pend = 0u; SetEDmac(E18_CH, (void *)src, &inf, 0x1000); }   /* never a stale REC source outside the lever */
    a3x_note(0xACu);
    if (og2c_cur) {   /* centred 2.46: readback of the 1st descriptor; guard outside REC (RD cancelled at the deadline during REC is normal) */
        if (!og2c_c[0]) { og2c_c[4] = (uint32_t)shamem_read(E18_BASE + 0x0Cu); og2c_c[5] = (uint32_t)shamem_read(E18_BASE + 0x10u); og2c_c[6] = (uint32_t)shamem_read(E18_BASE + 0x14u); og2c_c[7] = (uint32_t)shamem_read(E18_BASE + 0x24u); }
        og2c_c[0]++;
        if (!RECORDING) { if (og2c_pend) { og2c_c[2]++; if (++og2c_miss >= 3u) { og2c_off = 1u; og2c_c[3] = 1u; } } og2c_pend = 1u; }
    } else og2c_pend = 0u;
    if (o4_barm && o4_rbn < 3u) { static const uint8_t ro[7] = { 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x28 }; o4_rbn++;   /* O4 readback, 3 frames per session */
        for (int k = 0; k < 7; k++) o4_rb[k] = (uint32_t)shamem_read(E18_BASE + ro[k]); }
    if (o4l_rbq && (o4_barm || hl_barm) && --o4l_rbq == 0u) { o4l_rb[0] = shamem_read(E18_BASE + 0x10u); o4l_rb[1] = shamem_read(E18_BASE + 0x14u); o4l_rb[2] = shamem_read(E18_BASE + 0x18u); o4l_rb[3] = shamem_read(E18_BASE + 0x1Cu); }   /* O4L readback */
    /* +4 bit12 (p7=2, EEKO FUN_01e02d34); 0x20000 = effectively 0 (StartEDmac overwrites b16..18) */
    e11_t = (uint32_t)get_us_clock(); e11_gen++; e11_tk = 0; e11_d0 = HPT_DISC;   /* e11 chain counters */
    e2_state = 2;   /* BEFORE arming (ROM FF9F79D8): on 0x15 the ROM calls e11_tick synchronously; with e2_state 0 the chain ended silently */
    if (lvfix_og5rs && og2_cpend && og2_k == 3u) { og5rs_pend = e11_gen; og5rs_c[0]++; }   /* OG5RS: the chain starts from the START list */
    else { o4_hpr = (uint32_t)SetHPTimerAfterNow(50, e11_tick, e11_tick, (void *)e11_gen); if (o4_hpr & 1u) { o4_hpbad++; if (hpk_on) { if (o4_hpr == 0x15u) hpk_ovr[0]++; else { hpk_err[0]++; hpk_arm(150, e11_tick, 0, (void *)e11_gen); } } } }   /* 0x15 = callback already ran, do not repeat */   /* return value (DryOS error = bit 0) */   /* start only after Canon's StartEDmac(0x13) (EEKO order 1ad9a) */
    e2_state = 2;
    if (!A1F()) e7_regs(e7_st, d4_n);   /* a1_fast: no diagnostic MMIO reads */
    if (d4_n == 10u && !A1F()) e7_block(2);
}
static void e2_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)   /* wrapper */
{
    if (e2_arm != 3u) { e2_hook_in(regs, stack, pc); return; }
    e2_hook_in(regs, stack, pc); CZ9_EV(eo);
}
static void og5rs_go(void)   /* OG5RS: START list (rov hook, Canon task): the e11 chain of this frame fires OG5RS_US later (ch13 already runs) */
{
    const uint32_t g = og5rs_pend; og5rs_pend = 0;
    if (g != e11_gen || e2_state != 2u) { og5rs_c[2]++; return; }   /* stale tag / chain already ended */
    og5rs_c[1]++;
    o4_hpr = (uint32_t)SetHPTimerAfterNow(OG5RS_US, e11_tick, e11_tick, (void *)g);
    if (o4_hpr & 1u) { o4_hpbad++; og5rs_c[3]++; if (hpk_on) { if (o4_hpr == 0x15u) hpk_ovr[0]++; else { hpk_err[0]++; hpk_arm(150, e11_tick, 0, (void *)g); } } }
}
static uint32_t ser_mb[D4_N][3];
static void o4_evcap(void)   /* from e2_rollback (STOP) only in a bad O4 frame: a few MMIO reads */
{
    uint32_t i = o4_evn, now = (uint32_t)get_us_clock(), d0 = e2_t0 - o4_thk;
    o4_evn = i + 1u;
    if (i >= 12u) return;
    o4ev_t *e = &o4_ev[i];
    e->t = (uint32_t)get_ms_clock(); e->fr = e3_done; e->age = now - o4_thk; e->st = (d0 < 60000u) ? d0 : 0xFFFFFFFFu;
    e->rds = MEM(E18_BASE); e->rdp = MEM(E18_BASE + 8u); e->src = o4_rawb; e->c13 = MEM(0xC0F26300u); e->c14 = MEM(0xC0F26400u);
    e->to = e11_to; e->hpr = o4_hpr; e->sl = slr_n - o4_sl0; e->cpb = x5cp_busy; e->rw = o4_rwn;
    e->tk = e11_tk; e->t1 = e11_tk ? e11_t1 : 0xFFFFFFFFu; e->xs = e11_xs; e->old = e11_old; e->dd = HPT_DISC - e11_d0; e->hb = HPT_BITS;
}
static void e2_finish(void);
static void e2_rollback(void)   /* STOP list of every test frame */
{
    const int f2 = A1F();   /* a1_fast without diagnostic MMIO reads (ch13/14/RD/Shrek int, e7, MEMNAVI); e43_set only x1 (x5 without substitution) */
    if (!f2) {
    e2_ch13_stop = MEM(0xC0F26308u); e2_ch13_act = MEM(0xC0F26300u) & 1u;
    { uint32_t c13 = MEM(0xC0F26308u) & 0x3FFFFFFFu;
      if (hw_nat) { uint32_t st = 0;
          if (pn_nL == 2u && pn_span) { if (c13 - (pn_L0[0] - pn_lo) < pn_span) st = 1; else if (c13 - (pn_L0[1] - pn_lo) < pn_span) st = 2; }   /* PN4: set windows from the
                                     * lowest level (as the substitution): ch13 at STOP may still be in L1..L4 of the set (0x102EFFB0 = set B L2) - the old window [L0, + span)
                                     * took it for the other set => false "change" => 2 messages without substitution = the first frame blinked [M FX924 P03 journal, FX926] */
          if (st) { if (pn_prev == st) { pn_eq++; pn_same = 1; } else if (pn_prev) { pn_chg++; pn_same = 0; } pn_prev = st; e43_set = st;
                    if (!pn_stuck && pn_eq + pn_chg >= PN_STUCK_N) pn_stuck = pn_chg ? 2u : 1u; }   /* PN2: decided once per session */
          pn_d(0u, c13, st | pn_same << 16); }
      else if (c13 >= 0x0B600000u && c13 < 0x0C580000u) e43_set = 1; else if (c13 >= 0x10700000u && c13 < 0x11680000u) e43_set = 2; }
    }
    if (d4_n < D4_N) { uint32_t i = d4_n++;
        if (!f2) { e7_regs(e7_sp, i); if (i == 10u) e7_block(3);
        d4_c13[i] = (MEM(0xC0F26308u) & 0x3FFFFFFFu) | ((MEM(0xC0F26300u) & 1u) << 31);
        d4_c14[i] = (MEM(0xC0F26408u) & 0x3FFFFFFFu) | ((MEM(0xC0F26400u) & 1u) << 31);
        d4_c08[i] = (MEM(E18_BASE + 8u) & 0x3FFFFFFFu) | ((MEM(E18_BASE) & 1u) << 31); }
        else { d4_c13[i] = 0u; d4_c14[i] = 0u; d4_c08[i] = 0u; }   /* a1_fast: no reads */
        d4_rd[i] = e2_rd_n ? (e2_rd_t - e2_t0) : 0xFFFFFFFFu;
        d4_ply[i] = ply_calls - d4_ply0; d4_ply0 = ply_calls;
        d4_fl[i] = (MEM(0x0002D324u + 4u) & 0xFFFFu) | (MEM(0x0002D324u + 8u) << 16);
        if (!f2) { d4_int[i] = (MEM(0xC0F380E8u) & 0xFFFFu) | (MEM(0xC0F388E8u) << 16);
        {   uint32_t S = MEM(0x25E50u);   /* series: MEMNAVI alloc/free counters + sets (do sets A/B alternate?) */
            if (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) { ser_mb[i][0] = MEM(S + 0xCCu); ser_mb[i][1] = MEM(S + 0xD0u); ser_mb[i][2] = MEM(S + 0x54u); }
            else ser_mb[i][0] = ser_mb[i][1] = ser_mb[i][2] = 0xDEADu; } }
        else d4_int[i] = 0u; }   /* a1_fast: no reads */
    if (hl_barm) { o4l_unf++; if ((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) == o4l_end) o4l_unfend++; hl_barm = 0u; }   /* HL1: lean RD Half did not finish by STOP */
    if (o4_barm) { if (x5_o4(x5_wm)) o4_evcap(); if (o4l_cur) { o4l_unf++; if ((MEM(E18_BASE + 8u) & 0x1FFFFFFFu) == o4l_end) o4l_unfend++; } else o4_unf++; o4_barm = 0u; }   /* lean did not finish => own counter (not counted as a bad R1) */   /* RD O4 did not finish before STOP (R1 or block B) */
    if (MEM(E18_BASE) & 1u) { AbortEDmac(E18_CH); e2_rdab++; }   /* ch 0x08 base C0F04800; abort counter */
    og2_rdrun = 0u;   /* OG5: RD of this frame finished / cancelled */
    if (og2_rec && RECORDING && r5_ttl_on() && e3_left <= 1u) {   /* OG5 H_LATCH: session ends but TTL is running => e2_finish (writes C0F37/C0F08) only in STOP after TTL (og2_nstop) */
        if (TB_ON()) { W(0xC0F3801Cu, 0x21u); W(0xC0F38088u, tbr_88()); W(0xC0F38080u, tbr_80()); W(0xC0F38090u, tbr_90()); W(0xC0F38094u, tbr_94()); }   /* C0F38 may be written here */
        W(0xC0F38808u, 0); W(0xC0F38804u, 0x80000000u); W(0xC0F38860u, 0);
        e2_rb_t = (uint32_t)get_us_clock(); e2_arm = 0; e2_state = 0; og2_fpend = 1u; og2_rc[OG5_FPEND]++;
        return;
    }
    if (TB_ON() && e3_left <= 1u) { W(0xC0F3801Cu, 0x21u); W(0xC0F38088u, tbr_88()); W(0xC0F38080u, tbr_80()); W(0xC0F38090u, tbr_90()); W(0xC0F38094u, tbr_94()); }   /* restore native C0F38 values (saved) */
    /* Abort-only replaced by rewinding ch13/14 to the SSLT stop (e6_rewind) */
    if (a0_fb == 5u || a0_fb == 7u) { W(0xC0F08BC0u, 0u); W(0xC0F08BB8u, 0u); if (a0_70sv == 1u) W(0xC0F37070u, a0_37070); 
        if (a0_fb == 7u) { W(0xC0F08074u, 0u); W(0xC0F05020u, 0u); } }   /* fb 7: also UNPACK24 idle and conn 0 disconnected as in A (next frame e2_hookA + ConnectRead again) */   /* A0 fb 5: stop list UNPACK24 (ROM FFA203A4) before the 08070 stop; e2_hookA sets it again next frame */
    if (r5_keep && RECORDING && r5_ttl_on()) r5_rbskip++;   /* TTL running => leave C0F37/C0F08 (08060/37270 already stopped after RD) */
    else if (og2_rec && RECORDING && r5_ttl_on()) og2_rc[OG5_RBSKIP]++;   /* OG5: same guard (08060/37270 stopped after RD in og2_rddone) */
    else { W(0xC0F08060u, 0x80000000u); W(0xC0F37270u, 0x80000000u); W(0xC0F08070u, 0x80000000u); }
    W(0xC0F38808u, 0); W(0xC0F38804u, 0x80000000u); W(0xC0F38860u, 0);
    e2_rb_t = (uint32_t)get_us_clock();
    e2_state = 3;
    {   uint32_t d = e2_rd_n ? e2_rd_t - e2_t0 : 0xFFFFFFFFu;
        if (e2_rd_n && d < e3_rdmin) e3_rdmin = d;
        if (e2_rd_n && d > e3_rdmax) e3_rdmax = d;
        e3_done++;
        if (e3_left > 1u) { e3_left--; e2_rd_n = 0; e2_arm = 1; e2_state = 0; e2_rows_i = 0; }   /* next frame (routing stays) */
        else e2_finish();
    }
}
static void e2_finish(void)   /* end of the test (STOP list of the last frame; also as emergency from rl_task) */
{
        {
            if (x5a1_on) { if (a1_p1s && &crop_x5_a1win) { crop_x5_a1win = 0; a1s_end = 1u; } }   /* P1S: live window from the next frame */
            if (&crop_x5_8024 && (crop_x5_8024 == (int)O4L_W || crop_x5_8024 == (int)O4L_W35 || crop_x5_8024 == (int)O4L_WUHD || crop_x5_8024 == (int)O4L_W3K || crop_x5_8024 == (int)O4L_W4K || crop_x5_8024 == (int)HL_W)) crop_x5_8024 = 0;   /* + HL_W, X0, 4K */   /* O4L: live frames back to W 3424 */
            e3_left = 0;
            W(0xC0F38120u, 0); W(0xC0F38018u, 0); W(0xC0F3881Cu, 0);   /* end: routing back BEFORE the next latch */
            if (e3_p_saved) { MEM(0x0002D324u + 0x24u) = e3_p1; MEM(0x0002D324u + 0x28u) = e3_p2; e3_p_saved = 0; }   /* SSLT p1/p2 restored */
            e6_first = 0; e6_bounce_req = 1;   /* after the test a full LV reinit (Canon sets everything up clean) */
            W(0xC0F08BA8u, 0); if (e21_saved) { W(0xC0F37274u, e21_o37274); e21_saved = 0; }
            W(0xC0F08214u, 1); W(0xC0F08DB0u, 1);
            if (a0_used) { W(0xC0F08BC0u, 0u); W(0xC0F08BB8u, 0u); W(0xC0F08074u, 0u); W(0xC0F05020u, 0u); a0_used = 0u; }   /* A0: UNPACK24 + conn 0 back to LV values (measured) */
            if (a0_70w) { W(0xC0F37070u, a0_37070); a0_70w = 0u; }   /* A0: 37070 back to the LV value */
            if (a0_78w) { W(0xC0F08078u, a0_78); a0_78w = 0u; }      /* A0: 08078 back to the shadow value */
            if (a0_b8w) { W(0xC0F08654u, a0_654); W(0xC0F08DB8u, a0_db8); W(0xC0F08580u, a0_580); a0_b8w = 0u; }   /* A0: open bits back to the shadow values */
            if (e13_saved) { for (int k = 5; k >= 0; k--) W(e14_r[k], e14_o[k]); e13_saved = 0; }   /* restore e14 registers (reverse order) */   /* back to LV (EEKO FUN_01e13acc) */
            e3_route = 0;
        }
}
#undef W
/* Objective check: vertical luma profile of the develop output (Y from UYVY, 3808 B/row, 2266 rows, bands of 8 rows,
 * 60 samples/band) before and in the middle of E3. Offline correlation showed a shift of ~300 rows => Shrek takes the memory.
 * Reads the finished (last written) buffer A/B. */
#define PF_N 283
static uint16_t pf_pre[PF_N], pf_mid[PF_N]; static volatile uint32_t pf_have = 0, pf_base_pre = 0, pf_base_mid = 0;
static uint32_t pf_take(uint16_t *out)
{
    uint32_t p = dv_lastp;   /* last pointer of ch 0x0A (cached alias) => the buffer develop has just finished */
    uint32_t base = (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) ? 0x4C580000u : 0x51680000u;
    for (int band = 0; band < PF_N; band++) {
        uint32_t sum = 0;
        for (int r = 0; r < 8; r += 4) {
            volatile uint8_t *row = (volatile uint8_t *)(base + (uint32_t)(band * 8 + r) * 3808u);
            for (int x = 1; x < 3808; x += 128) sum += row[x];   /* Y bytes (UYVY: odd) */
        }
        out[band] = (uint16_t)sum;
    }
    return base;
}
/* Playback test variants (ser_var_t): HW path parameters for one test variant / player stream (ser_var_begin / poll / end). */
typedef struct { const char *name; uint32_t fl, frames, r70, r7C, xreg, xval; const uint32_t *xl; } ser_var_t;   /* xreg/xval: one extra register; xl = {reg,val}...,0 */
#define R7C_P43 ((16u + 486u) << 16 | 16u)
#define R70_T1  0x08E701E6u
static const ser_var_t ser_TB1 = { "TB1 IN-A from port 2", SV_NO_870 | SV_EXT_SRC | SV_TB, 48u, R70_T1, R7C_P43, 0, 0, 0 };
static char ser_stat[48] = "inactive";
static char ser_ph[40] = ""; static volatile uint32_t ser_t_start = 0, ser_nv = 0;
#define SER_PH(...) snprintf(ser_ph, sizeof(ser_ph), __VA_ARGS__)
static volatile int sp_cl = 0;   /* player session with a client (the kit formats the summary lines) */
#define OT_MAX 224
static uint32_t ot_r[OT_MAX], ot_base[OT_MAX], ot_cur[OT_MAX]; static uint8_t ot_vol[OT_MAX]; static int ot_n = 0;
static void ot_take(uint32_t *o) { for (int i = 0; i < ot_n; i++) o[i] = (uint32_t)shamem_read(ot_r[i]); }
static int ot_find(uint32_t a) { for (int i = 0; i < ot_n; i++) if (ot_r[i] == a) return i; return -1; }
static int ot_diff(void) { int d = 0; ot_take(ot_cur); for (int i = 0; i < ot_n; i++) if (!ot_vol[i] && ot_cur[i] != ot_base[i]) d++; return d; }
/* -- capture to RAM (allocated only at init) -- */
#define CAP_L0  (2368u * 512u)
#define CAP_DEV (142u * 3808u)
#define CAP_V   (1440u * 486u)
static uint8_t *ser_ext = 0;   /* external source: decoded frame (cached alias, pitch 3640 B) */
static uint8_t *cap_l0a = 0, *cap_l0b = 0, *cap_dev = 0, *cap_v = 0;
static uint32_t cap_have = 0, cap_vw = 0, cap_vp = 0, cap_vh = 0, cap_vsz = 0, cap_fr = 0, cap_set = 0;
static void ser_capture(void)   /* in the middle of the test, from ser_task: memory reads only */
{
    cap_have = 0; cap_fr = e3_done; cap_set = e43_set;
    if (cap_l0a) for (uint32_t r = 0; r < 2368u; r++) memcpy(cap_l0a + r * 512u, (void *)(0x4B600000u + r * 4096u), 512);
    if (cap_l0b) for (uint32_t r = 0; r < 2368u; r++) memcpy(cap_l0b + r * 512u, (void *)(0x50700000u + r * 4096u), 512);
    if (cap_dev) for (uint32_t r = 0; r < 142u; r++) { memcpy(cap_dev + r * 3808u, (void *)(0x4C580000u + r * 16u * 3808u), 3808);
                                                    memcpy(cap_dev + CAP_DEV + r * 3808u, (void *)(0x51680000u + r * 16u * 3808u), 3808); }
    struct vram_info *v = get_yuv422_vram();
    if (cap_v && v && v->vram) { cap_vw = v->width; cap_vp = v->pitch; cap_vh = v->height; cap_vsz = v->pitch * v->height; if (cap_vsz > CAP_V) cap_vsz = CAP_V; memcpy(cap_v, v->vram, cap_vsz); }
    cap_have = 1;
}
static void ser_wfile(const char *suf, const void *a, uint32_t na, const void *b, uint32_t nb)
{
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/S%02dV%X%s", ser_idx, (unsigned)ser_vi, suf);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    if (a && na) FIO_WriteFile(f, a, na);
    if (b && nb) FIO_WriteFile(f, b, nb);
    FIO_CloseFile(f);
}
static uint32_t ser_dev_hash(void)   /* as wd_step: 64 Y samples of the last written develop buffer */
{
    uint32_t p = dv_lastp, base = (p >= 0x0C580000u && p < 0x0C580000u + 0x880000u) ? 0x4C580000u : 0x51680000u, h = 0;
    for (int k = 0; k < 64; k++) h = h * 31u + ((volatile uint8_t *)base)[(uint32_t)(k * 35 + 40) * 3808u + 1u + (uint32_t)(k & 15) * 234u];
    return h;
}
static int ser_ok_lv(void) { return lv && !LV_PAUSED && !RECORDING && (lv_dispsize == 1 || (x5a1_on && lv_dispsize == 5)) && !gui_menu_shown() && PL_HW_ON; }   /* x5 only during a tester step */
static int ser_wait_lv(uint32_t ms) { uint32_t t = (uint32_t)get_ms_clock(); while (!ser_ok_lv()) { if ((uint32_t)get_ms_clock() - t > ms) return 0; msleep(100); } return 1; }
/* Full LV restart like closing the Crop mood menu (crop_rec cm_lv_apply: uilock, Pause, Resume, unlock in ONE call), then wait for LV
 * (max 3 s) and the first frames (700 ms, as crop_rec). Task context only. -1 = not allowed now, 0 = LV did not come back, 1 = OK;
 * *ms = time until LV ran again. Used by PL720 and by the return from photo mode (pg_rs_step). */
static int lv_restart_full(uint32_t *ms)
{
    if (fx_pwr_ev || ml_shutdown_requested || RECORDING || !lv || LV_PAUSED || gui_menu_shown()) return -1;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    gui_uilock(UILOCK_EVERYTHING); PauseLiveView(); ResumeLiveView(); gui_uilock(UILOCK_NONE);
    for (int i = 0; i < 30 && (!lv || LV_PAUSED) && !fx_pwr_ev; i++) msleep(100);
    if (ms) *ms = (uint32_t)get_ms_clock() - t0;
    if (!lv || LV_PAUSED) return 0;
    msleep(700);   /* first frames after the re-init (as crop_rec) */
    return 1;
}
static int pl7_restart(void)   /* PL720: full LV restart (lv_restart_full) + PL7 counters */
{
    uint32_t ms = 0;
    const int r = lv_restart_full(&ms);
    if (r < 0) return 0;
    lvfix_pl7[PL7_RS]++; lvfix_pl7[PL7_RSMS] = ms;
    if (!r) { lvfix_pl7[PL7_RSBAD]++; return 0; }
    return 1;
}
static int ser_bounce(void)
{
    if (pl7_v720()) {   /* PL720: in Canon 720p never the zoom bounce (FX507 freeze, HP1 x5 hybrid) => Pause/Resume */
        for (int k = 0; k < 8; k++) { if (fx_pwr_ev || ml_shutdown_requested) return 0; if (ser_ok_lv() && pl7_restart()) return 1; msleep(250); }
        lvfix_pl7[PL7_RSBAD]++; return 0; }
    for (int k = 0; k < 20; k++) { if (ser_ok_lv() && lvg_bounce(LVG_TEST, 1, 0)) return 1; msleep(250); }
    return 0;
}
/* LV health: develop full-frame fps over 2 s, frozen image?, p1/p2 = baseline */
static uint32_t ck_fps10 = 0, ck_frozen = 0, ck_p = 0, ck_ot = 0, ck_rows = 0;
static int ser_check(void)
{
    msleep(1500);
    uint32_t c0 = ser_cf, t0 = (uint32_t)get_ms_clock(), h0 = ser_dev_hash();
    msleep(2000);
    uint32_t dt = (uint32_t)get_ms_clock() - t0; if (!dt) dt = 1;
    ck_fps10 = (ser_cf - c0) * 10000u / dt; ck_frozen = (ser_dev_hash() == h0); ck_rows = dv_lastrows;
    ck_p = (MEM(0x0002D324u + 0x24u) == ser_bp1 && MEM(0x0002D324u + 0x28u) == ser_bp2);
    ck_ot = (uint32_t)ot_diff();
    return ck_fps10 >= 180u && !ck_frozen && !e3_route;   /* p1/p2 only reported (Canon may set them differently after the reinit) */
}
static void ser_emergency(void)   /* test did not finish => cleanup from the task (order: stop arming, RD, input B, then e2_finish) */
{
    e2_arm = 0; e3_left = 0;
    if (MEM(E18_BASE) & 1u) AbortEDmac(E18_CH);
    if (TB_ON()) { hw_w(0xC0F3801Cu, 0x21u); hw_w(0xC0F38088u, tbr_88()); hw_w(0xC0F38080u, tbr_80()); hw_w(0xC0F38090u, tbr_90()); hw_w(0xC0F38094u, tbr_94()); }
    hw_w(0xC0F08060u, 0x80000000u); hw_w(0xC0F37270u, 0x80000000u); hw_w(0xC0F08070u, 0x80000000u);
    hw_w(0xC0F38808u, 0); hw_w(0xC0F38804u, 0x80000000u); hw_w(0xC0F38860u, 0);
    e2_finish();
    e2_state = 0; e38_cont = 0; e38_on = 0; e6_first = 0; e6_bounce_req = 0;
}
/* Test variant / player stream (lvplay through the API): begin arms the HW path, poll (~every 20 ms) watches for the end,
 * end = verdict + LV reinit. Split so that the player can drive the stream from its own decoder loop (one task less). */
static struct { const ser_var_t *v; int have_src; uint32_t cf0, cs0, t_arm, tmo, ok; } svx;
/* Progress watchdog (ser_var_poll): after the 1st frame only the 2.8 h timeout remained and the end after quit waits for 2 more frames -
 * without a STOP (LV stalled / paused) the session hung [M FX838 P02, 59.94 HP1 B stall]. No frame end (e2_rollback sets e2_rb_t, us)
 * for SV_PROG_MS => emergency cleanup from the session task. The 1st frame stays under the 4 s check. */
#define SV_PROG_MS 2000u   /* >= 14 frames at 7.4 fps, 120 at 59.94 */
static int ser_var_begin(const ser_var_t *v)   /* 0 = LV not ready (nothing armed) */
{
    ser_vi++;
    snprintf(ser_stat, sizeof(ser_stat), "V%X/%d %s", (unsigned)ser_vi, (int)ser_nv, v->name); SER_PH("prepare");
    if (!ser_wait_lv(15000)) { DIAG_LOG(LVFIX_LOG_SP | (0 << 8), (uint32_t)v, 0, 0); return 0; }
    memset(jr_a, 0, sizeof(jr_a)); jr_n = 0; jr_full = 0;
    ser_fl = v->fl; ser_r38870 = v->r70; ser_r3887C = v->r7C; ser_xreg = v->xreg; ser_xval = v->xval; ser_xl = v->xl;
    ser_alt_sub = 0; ser_ch4_seen = 0; e38_ab = 0; e42_sub = 0; e42_msg = 0; e11_ok = 0; e11_to = 0; e12_sub = 0; e12_n = 0; e32_n = 0;
    cap_have = 0;
    /* arming as in PLAY43 (rl_task E2 block), without dump */
    e7_idx = -1;
    e10_fill();
    e38_cont = 1; if (!e38_loop) { e38_loop = 1; hpk_arm(200, e38_tick, 2, 0); }
    msleep(100);
    int have_src;
    if (v->fl & SV_EXT_SRC) { e39_buf = ser_ext; have_src = (ser_ext != 0); }   /* external source (ser_ext) */
    else if (v->fl & SV_LIVE) { e39_buf = (uint8_t *)MEM(0x25F1Cu + 0x34u); have_src = (e39_buf != 0); }   /* last live RAW frame */
    else have_src = e39_fill();
    DIAG_LOG(LVFIX_LOG_SP | (1 << 8), 0, 0, 0);   /* kit: source CRC before the test */
    pf_base_pre = pf_take(pf_pre); pf_have = 1;
    RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0);
    e2_rows_i = 0; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0;
    hd_max = 0;
    svx.v = v; svx.have_src = have_src; svx.cf0 = ser_cf; svx.cs0 = ser_cs; svx.t_arm = (uint32_t)get_ms_clock(); svx.tmo = v->frames * 50u + 3000u; svx.ok = 1;
    e3_left = v->frames; if (a1_p1s && x5a1_on) a1s_req = 1; else e2_arm = 1;   /* P1S: e2_arm only in the STOP x5 hook, together with the window */
    return 1;
}
static int ser_var_poll(uint32_t now)   /* 1 = finished */
{
    const ser_var_t *v = svx.v;
    SER_PH("test frame %d/%d", (int)e3_done, (int)v->frames);
    if (!ps.on && !cap_have && e3_done >= v->frames / 2u && e3_left) ser_capture();
    if (ps.on && ps.quit && e3_left > 2u) e3_left = 2u;   /* end of playback => run 2 more frames, then the normal cleanup */
    if (e2_state == 3u && !e3_left) {   /* last frame done => 4 develop frames after the test (as in PLAY43) */
        uint32_t tw = now; while (e2_rows_i < 4u && (uint32_t)get_ms_clock() - tw < 600u) msleep(20);
        return 1;
    }
    if (now - svx.t_arm > svx.tmo) { svx.ok = 0; ser_emergency(); return 1; }
    if ((hw_nat || hg == &hg_x5) && !e3_done && now - svx.t_arm > 4000u) {   /* the test did not start in native mode (or in x5) => emergency cleanup (otherwise the timeout would be hours) */
        DIAG_LOG(LVFIX_LOG_SP | (2 << 8), 0, 0, 0);
        svx.ok = 0; ser_emergency(); return 1; }
    if (ps.on && ps.shut) { svx.ok = 0; return 1; }   /* power-off: deinit has already cancelled the routing (ser_emergency) */
    {   const uint32_t rb = e2_rb_t, d = (uint32_t)get_us_clock() - rb;   /* rb read before the clock (written in the STOP hook) */
        if (e3_done && !fx_pwr_ev && (int32_t)d > (int32_t)(SV_PROG_MS * 1000u)) {   /* also while waiting for the last frames after quit */
            lvfix_pl7[PL7_PROG]++;   /* summary: V1 "NOUZOVY UKLID (timeout)" without the 4 s line */
            svx.ok = 0; ser_emergency(); return 1; } }
    return 0;
}
static void ser_var_end(void)
{
    const ser_var_t *v = svx.v;
    DIAG_LOG(LVFIX_LOG_SP | (3 << 8), 0, 0, 0);   /* kit: time of the test end */
    UnregisterEDmacCompleteCBR(E18_CH);
    e38_cont = 0;
    /* verdict BEFORE e2_write (it clears the counters) */
    uint32_t n = d4_n < D4_N ? d4_n : D4_N;
    DIAG_LOG(LVFIX_LOG_SP | (4 << 8), 0, 0, 0);   /* kit: verdict snapshot (before e2_write / counter reset) */
    SER_PH("log write");
    if (ps.on) { e12_n = 0; e12_sub = 0; pf_have = 0; } else DIAG_EV(LVFIX_EV_E2W, 0);   /* player: no E2 log; the log is written by the kit */
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0;
    /* captured images (only now, outside the test) */
    if (cap_have && !ps.on) {
        ser_wfile("L.BIN", cap_l0a, cap_l0a ? CAP_L0 : 0, cap_l0b, cap_l0b ? CAP_L0 : 0);
        if (cap_dev) ser_wfile("D.BIN", cap_dev, 2u * CAP_DEV, 0, 0);
        if (cap_v && cap_vsz) ser_wfile("C.422", cap_v, cap_vsz, 0, 0);
    }
    /* meta: MB per frame + write journal */
    if (!ps.on) {   static char mb[8192]; int m = 0;
        m += snprintf(mb + m, sizeof(mb) - m, "SER1 %s fl %x frames %d | cap fr %d set %d L0a %x L0b %x dev %x V %x w %d pitch %d h %d\nMB i S+CC S+D0 S+54\n",
                      v->name, (unsigned)v->fl, (int)v->frames, (int)cap_fr, (int)cap_set, (unsigned)cap_l0a, (unsigned)cap_l0b, (unsigned)cap_dev, (unsigned)cap_v, (int)cap_vw, (int)cap_vp, (int)cap_vh);
        for (uint32_t i = 0; i < n && m < (int)sizeof(mb) - 64; i++) m += snprintf(mb + m, sizeof(mb) - m, "MB %d %x %x %x\n", (int)i, (unsigned)ser_mb[i][0], (unsigned)ser_mb[i][1], (unsigned)ser_mb[i][2]);
        ser_wfile("M.TXT", mb, m, 0, 0); m = 0;
        m += snprintf(mb + m, sizeof(mb) - m, "JR (our writes: reg last count T0stin) n=%d full=%d\n", (int)jr_n, (int)jr_full);
        for (uint32_t h = 0; h < JR_N && m < (int)sizeof(mb) - 64; h++) if (jr_a[h]) {
            int i = ot_find(jr_a[h]);
            if (i >= 0) m += snprintf(mb + m, sizeof(mb) - m, "JR %x %x %d %x%s\n", (unsigned)jr_a[h], (unsigned)jr_v[h], (int)jr_c[h], (unsigned)ot_base[i], jr_v[h] != ot_base[i] ? " !=" : "");
            else m += snprintf(mb + m, sizeof(mb) - m, "JR %x %x %d -\n", (unsigned)jr_a[h], (unsigned)jr_v[h], (int)jr_c[h]);
        }
        char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/S%02dV%XM.TXT", ser_idx, (unsigned)ser_vi);
        FILE *f = FIO_CreateFileOrAppend(fn); if (f) { FIO_WriteFile(f, mb, m); FIO_CloseFile(f); }
    }
    DIAG_LOG(LVFIX_LOG_SP | (5 << 8), 0, 0, 0);   /* kit: verdict lines + summary write */
    /* LV cleanup: reinit + check, on contamination a 2nd attempt, then ABORT */
    ser_fl = 0; ser_xreg = 0; ser_xl = 0;
    if (ps.on && ps.shut) { ser_fl = 0; ser_xreg = 0; ser_xl = 0; return; }   /* power-off: no LV reinit */
    if (ps.on && cl && cl->release) cl->release();
    SER_PH("reinit LV + check");
    const int nb = (ps.on && lvfix_nobnc) ? 1 : 0; lvfix_nobnc = 0; if (nb) fx298_nbn++;   /* player restarts right away => reinit here is not needed (CBR unregistered, e2 stopped, RAW off) */
    int b1 = nb ? 1 : ser_bounce(), h = ps.on ? (ck_fps10 = 0, ck_frozen = 0, ck_rows = 0, ck_p = 1, ck_ot = 0, 1) : ser_check();   /* player: skip the 3.5 s check (LV was clean on the first attempt in 7/7 runs) */
    DIAG_LOG(LVFIX_LOG_SP | (6 << 8), (uint32_t)nb, (uint32_t)b1, 0);
    if (!h) {
        int b2 = ser_bounce(); h = ser_check();
        DIAG_LOG(LVFIX_LOG_SP | (7 << 8), (uint32_t)b2, (uint32_t)h, 0);
    }
    DIAG_LOG(LVFIX_LOG_SP | (8 << 8), (uint32_t)h, 0, 0);   /* kit: reinit result + fingerprint + summary write */
    ser_conn1_bad = 0;
}
/* x5a1_y1/y2/rawb/c4full are declared with the A0 variables (e2_hook_in reads them) */
static uint32_t x5a1_pre[10];   /* shadow registers before step a1 (return check after Pause/Resume) */
static const uint32_t x5a1_prr[10] = { 0xC0F3801Cu, 0xC0F38080u, 0xC0F38088u, 0xC0F38090u, 0xC0F38094u, 0xC0F38024u, 0xC0F383D4u, 0xC0F383DCu, 0xC0F37010u, 0xC0F37074u };
typedef struct { uint32_t n, ms, al, jobs, c3c, f[4], run13, run14, run4, smp, alg, mis, unk, chg, d_n, d_0a, d_13, d_2a, d_4, sl_n, sl_b, sl_a, sl_t; } x5a_st;
/* === Tester functions (only from the tester task, never from a hook): H (HIV 1733 rows), L2K (gain IN-A), L1C (grab L0/L1) === */
static void a1h_reset(void)   /* counters H / L2 / readback P per step */
{
    a1h_notab = 0; a1h_vsub = 0;
    a1h_e1733 = 0; a1h_e1380 = 0; a1h_eoth = 0; a1h_pre84 = 0;
}
static inline uint32_t a1h_srow(uint32_t r, uint32_t mode)   /* source row of the table: r < 1380 copy; I+R 1378/1379 by parity; I+M mirror 2*1379 - r (parity kept) */
{
    return r < A1H_N0 ? r : (mode == 2u ? (A1H_N0 - 2u) + (r & 1u) : 2u * (A1H_N0 - 1u) - r);
}
static int a1h_prep(uint32_t mode, uint32_t n)   /* own V table n x 8 B (1733 3.3K / 1700 3.5K); 0 OK, -1 no Canon table, -2 descriptor not native, -3 memory, -4 copy, -5 n */
{
    a1h_tab = 0; a1h_mode = 0; 
    if (n < A1H_N0 || n > A1H_NMAX) return -5;
    a1h_n = n;   /* caller: only when a1h_on is 0 (the sed hook is not using the table right now) */
    uint32_t sa = a1h_src & 0x1FFFFFFFu;
    if (!sa || (sa & 7u) || sa < 0x00100000u || sa + A1H_N0 * 8u + 8u > 0x1F000000u) return -1;
    for (uint32_t k = 0; k < 11u; k++) a1h_desc[k] = MEM(A1H_DESC + 4u * k);
    if (a1h_desc[6] != 8u || a1h_desc[8] != A1H_N0 - 1u) return -2;   /* native xb 8 / yb 0x563 (measured descriptor: 0 0 0 0 0 0 8 0 563 0 0) */
    a1h_desc[8] = n - 1u;
    if (!a1h_mem) a1h_mem = fio_malloc(A1H_NMAX * 8u + 64u);   /* max size (3.5K), allocated once per module load */   /* -> AllocateMemory (_alloc_dma_memory), not shoot_malloc (src/mem.c) */
    if (!a1h_mem) return -3;
    uint32_t a = (((uint32_t)a1h_mem & 0x1FFFFFFFu) + 31u) & ~31u, bad = 0, crc = 0;
    const volatile uint32_t *q = (const volatile uint32_t *)(sa | 0x40000000u);
    volatile uint32_t *d = (volatile uint32_t *)(a | 0x40000000u);
    /* expected 0x2B28 (x1: 0x5268), log only */
    { uint32_t nz = 0, cc = 0; for (uint32_t k = 0; k < 2u * A1H_N0; k++) { uint32_t v = q[k]; if (v) nz++; cc = cc * 31u + v; } }
    if (mode == 3u) {   /* "Zero" test: own table n x 8 B of zeros (3.3K: the Canon table is zeros, measured => same input value) */
        for (uint32_t r = 0; r < 2u * n; r++) d[r] = 0u;
    } else
    for (uint32_t r = 0; r < n; r++) { uint32_t sr = a1h_srow(r, mode); d[2u * r] = q[2u * sr]; d[2u * r + 1u] = q[2u * sr + 1u]; }
    d[2u * n] = 0xA1A1CAFEu; d[2u * n + 1u] = 0xA1A1CAFEu;   /* canary */
    for (uint32_t r = 0; r < n; r++) { uint32_t sr = a1h_srow(r, mode); if (mode != 3u && (d[2u * r] != q[2u * sr] || d[2u * r + 1u] != q[2u * sr + 1u])) bad++; crc = crc * 31u + d[2u * r] + d[2u * r + 1u]; }
    
    if (bad) return -4;
    a1h_csrc = sa; a1h_tab = a; a1h_mode = mode; return 0;
}
/* === Start probe P1/P1S and per-second collection (tester task only) === */
static void a1s_reset(void)
{
    a1s_req = 0; a1s_ok = 0; a1s_wmiss = 0; a1s_rb0 = 0; a1s_rb1 = 0; a1s_end = 0; a1s_tarm = 0; a1s_dl = 0;
    e2_rdab = 0; a1_late = 0; a1_latemax = 0; v1_cnt[0] = 0; v1_cnt[1] = 0; v1_cnt[2] = 0;
}
/* GEOMETRY + STATE BEFORE step a1 (reads only): input IN-A 38024 = RAW pitch, window, pad, 3801C, SSLT p1/p2/output,
 * STOP list x5 (address + content = x1), RAW buffer */
static int x5a1_prep(char *t, int sz, const char *tag)
{
    pn_80 = (uint32_t)shamem_read(0xC0F38080u); pn_88 = (uint32_t)shamem_read(0xC0F38088u); pn_90 = (uint32_t)shamem_read(0xC0F38090u); pn_94 = (uint32_t)shamem_read(0xC0F38094u);
    for (int i = 0; i < 10; i++) x5a1_pre[i] = (uint32_t)shamem_read(x5a1_prr[i]);
    uint32_t i24 = x5a1_pre[5], win = ((i24 & 0xFFFFu) + 1u) * 4u, hin = ((i24 >> 16) & 0x1FFFu) + 1u, xb = win * 14u / 8u;
    uint32_t d4 = x5a1_pre[6], dc = x5a1_pre[7], x1 = (d4 & 0x7FFFu) * 4u, y1 = (d4 >> 16) & 0x7FFFu, x2 = (dc & 0x7FFFu) * 4u, y2 = (dc >> 16) & 0x7FFFu;
    if (a1_p1s && x5_a1sw && y1 > 30u && y2 > y1) { y2 = 30u + (y2 - y1); y1 = 30u; }   /* P1S: the a1 window is set only by the STOP hook => RD rows from the a1 window */
    uint32_t i70 = (uint32_t)shamem_read(0xC0F38070u), r1c = x5a1_pre[0];
    struct edmac_info i4 = edmac_get_info(4u);
    uint32_t rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u, rh = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u, rw = (int)raw_info.width > 0 ? (uint32_t)raw_info.width : 0u;
    uint32_t rb = MEM(0x25F1Cu + 0x34u), rbi = (uint32_t)raw_info.buffer;
    uint32_t q5 = x5r_ptr(0x32958u), same = 0;
    if (q5 >= 0xFF000000u && !(q5 & 3u)) { same = 1; for (uint32_t k = 0; k < 24u; k++) if (MEM(q5 + 4u * k) != MEM(0xFF95C360u + 4u * k)) { same = 0; break; } if (same && MEM(q5 + 96u) != 0xFFFFFFFFu) same = 0; }
    uint32_t o18 = MEM(0x0002D324u + 0x18u), p1 = MEM(0x0002D324u + 0x24u), p2 = MEM(0x0002D324u + 0x28u), rows = (x5a1_rdw && y2) ? y2 + 35u : hin + 32u;   /* rdw: window end + 3 + 32 */
    int g_raw = (win == rw && xb == rp && xb == (uint32_t)i4.xb && (uint32_t)i4.yb + 1u == rh && rb >= 0x40100000u && rb < 0x5F000000u && (rb & 0x1FFFFFFFu) == (rbi & 0x1FFFFFFFu)) ? 1 : 0;
    int g_win = (x2 > x1 && y2 > y1 && (i70 & 0xFFFFu) + 1u == (x2 - x1) / 4u && ((i70 >> 16) & 0x1FFFu) + 1u == y2 - y1 && PN_H() == y2 - y1 && y2 + 3u <= rows && rows <= rh) ? 1 : 0;
    int g_pad = ((pn_80 >> 16) + 3u == (pn_94 >> 16) && (pn_80 & 0xFFFFu) == 2u && pn_88 == 0x00020030u && pn_90 == 0u && (pn_94 & 0xFFFFu) == 0u && r1c == 0x21u) ? 1 : 0;
    int g_st = (o18 == 0u && p1 == 2u && p2 == 0x10011u && q5 == 0xFF95FD6Cu && same) ? 1 : 0;
    int ok = g_raw && g_win && g_pad && g_st && x5_act() == x5a1_wt;   /* target width */
    x5a1_c4full = g_raw ? (uint32_t)i4.xb * ((uint32_t)i4.yb + 1u) : 0u;
    x5a1_xb = xb; x5a1_rows = rows; x5a1_y1 = y1; x5a1_y2 = y2; x5a1_rawb = rb; x5a1_stop = (q5 == 0xFF95FD6Cu && same) ? q5 : 0u;
    snprintf(t, sz, "  %s a1 prep: 38024 %x (in %dx%d, row %d B) | RAW %x %dx%d pitch %d ch4 xb %d yb %d | win %d..%d x %d..%d 38070 %x | RD rows %d (rdw ? y2+35 : in+32) dy %d rtop %d | pad 80 %x 88 %x 90 %x 94 %x 801C %x | SSLT out %d p1 %x p2 %x | STOP x5 %x data=x1 %d | gate raw %d win %d pad %d state %d ⇒ %s\n",
             tag, (unsigned)i24, (int)win, (int)hin, (int)xb, (unsigned)rb, (int)rw, (int)rh, (int)rp, (int)i4.xb, (int)i4.yb, (int)x1, (int)x2, (int)y1, (int)y2, (unsigned)i70, (int)rows, 0, (int)x5a1_rtop,
             (unsigned)pn_80, (unsigned)pn_88, (unsigned)pn_90, (unsigned)pn_94, (unsigned)r1c, (int)o18, (unsigned)p1, (unsigned)p2, (unsigned)q5, (int)same, g_raw, g_win, g_pad, g_st, ok ? "OK" : "NO");
    return ok;
}
/* === "a1 engine": product HW path for 3.3K full (a1) without the tester diagnostics ===
 * a1e_begin = gate x5a1_prep + levers + arming from ser_var_begin without e10_fill / e38 HP timer / msleep(100) /
 * ser_src_crc / pf_take / SER_PH; a1e_poll = frame end / timer / "did not start within 4 s" (from ser_var_poll without
 * ser_capture and the player); a1e_stop_req = run out (e3_left 1, as api_hw_finish_soon); a1e_end = cleanup from the task
 * WITHOUT Pause/Resume (H_NOREINIT; measured: P1S start/end without SMO FIFO 3/3); a1e_kill = emergency (ser_emergency).
 * Start and end of the P1S window happen in the hooks. Called only from a task (tester x5a1_run, automaton in rl_task),
 * never from a hook. Nothing after the power switch (fx_pwr_hook does api_hw_fast_stop). */
typedef struct { uint32_t frames, step, v1, g8, tap, p, h, p1s; int32_t r0; } a1e_cfg_t;
static volatile uint32_t a1e_on = 0, a1e_nbeg = 0, a1e_nend = 0, a1e_nkill = 0, a1e_fail = 0;
static void a1e_kill(void)   /* emergency (timer / did not start): routing away from the task, same order as ser_emergency */
{
    ser_emergency(); a1e_nkill++;
}
static int a1e_begin(const a1e_cfg_t *c, char *t, int sz, const char *tag)   /* 1 = armed (P1S: start in the next STOP x5); -1 no LV, -2 gate, -3 no RAW */
{
    if (fx_pwr_ev || RECORDING || !lv || LV_PAUSED || lv_dispsize != 5 || x5_act() != x5a1_wt || a1e_on) {
        snprintf(t, sz, "  %s a1e: LV not ready (pwr %d rec %d lv %d pause %d ds %d x5_act %d on %d)\n", tag, (int)fx_pwr_ev, (int)RECORDING, (int)lv, (int)LV_PAUSED, (int)lv_dispsize, (int)x5_act(), (int)a1e_on);
        a1e_fail++; return -1; }
    if (!x5a1_prep(t, sz, tag)) { a1e_fail++; return -2; }
    uint8_t *src = (uint8_t *)MEM(0x25F1Cu + 0x34u);   /* last live RAW frame (SV_LIVE) */
    if (!src) { a1e_fail++; return -3; }
    x5a1_step = c->step; x5a1_r0 = c->r0; x5a1_rd_bad = 0; 
    sp_cl = 0; ser_xreg = 0; ser_xl = 0; e13_saved = 0; e21_saved = 0; e3_p_saved = 0;
    e2_kick = 0; e12_sub = 0; e12_n = 0; e6_rw = 0; e6_rw_fail = 0; e42_msg = 0; a1f_e12skip = 0;
    slw_x5 = 1; slw_max = 0;   /* slw in x5 */
    a1_fast = 1;               /* log only (A1F = x5a1_on) */
    v1_reset(x5a1_c4full, x5a1_rawb); a1_v1 = c->v1 ? 1u : 0u; a1_g8 = c->g8 ? 1u : 0u;
    a1_tap = c->tap; a1_p = c->p; a1_h = c->h; a1_p1s = c->p1s ? 1u : 0u;   /* luma = tap + P + H */
    hg = &hg_x5; x5a1_on = 1; ser_on = 1;
    /* arming = ser_var_begin (SV_NO_870 | SV_TB | SV_LIVE | SV_NO_CH4AB) without diagnostics */
    memset(jr_a, 0, sizeof(jr_a)); jr_n = 0; jr_full = 0;
    ser_fl = SV_NO_870 | (a0_s3 ? 0u : SV_TB) | SV_LIVE | SV_NO_CH4AB; ser_r38870 = 0;   /* non-TB (IN-B) only in session B3 */ ser_r3887C = 0; ser_xreg = 0; ser_xval = 0; ser_xl = 0;
    ser_alt_sub = 0; ser_ch4_seen = 0; e38_ab = 0; e42_sub = 0; e42_msg = 0; e11_ok = 0; e11_to = 0; e12_sub = 0; e12_n = 0; e32_n = 0; cap_have = 0;
    e7_idx = -1; e38_cont = 0; e38_on = 0;   /* e38 is not armed */
    e39_buf = src;
    RegisterEDmacCompleteCBR(E18_CH, e2_rd_done, 0);
    e2_rows_i = 0; e3_done = 0; d4_n = 0; d4_ply0 = ply_calls; e3_rdmin = 0xFFFFFFFFu; e3_rdmax = 0; hd_max = 0;
    a1e_on = 1; a1e_nbeg++;
    e3_left = c->frames; if (a1_p1s) a1s_req = 1; else e2_arm = 1;   /* P1S: e2_arm + window only in the STOP x5 hook */
    return 1;
}
static void a1e_stop_req(void) { if (e3_left > 1u) e3_left = 1u; }   /* run out: the STOP x5 hook does e2_finish (+ P1S window back); repeat until a1e_poll (race with e3_left-- in the hook) */
static void a1e_end(void)   /* cleanup from the task after a1e_poll == 1 (WITHOUT Pause/Resume, H_NOREINIT, measured) */
{
    UnregisterEDmacCompleteCBR(E18_CH); e38_cont = 0; a1s_req = 0;
    e2_state = 0; e2_arm = 0; e39_buf = 0; e6_bounce_req = 0; pf_have = 0; ser_fl = 0; ser_xreg = 0; ser_xl = 0; e12_n = 0; e12_sub = 0; cap_have = 0;
    x5a1_on = 0; a1_fast = 0; a1_v1 = 0; a1_g8 = 0; hg = &hg_13; ser_on = 0;
    a1e_on = 0; a1e_nend++;
}
/* === a1 automaton in the "3.3K full 16:9" preset ===
 * rl_task 10x/s (a1_ticks). OFF -> WAIT (x5_act 1635: raw_lv_request + slw_x5) -> after A1A_SETTLE ms of calm (LV x5 without
 * pause and REC, no ML menu, crop_a1_hold 0, no player and tester, no MENU/PLAY/zoom key) a1e_begin: luma 0x12 + P + H
 * (without table H 0x10), P1S = a1 window and start in the STOP x5 hook -> ON (endless stream) -> STOP (a1e_stop_req repeated;
 * the hook finishes the frame, restores routing, P/H and the window) -> a1e_end WITHOUT Pause/Resume (H_NOREINIT, measured)
 * -> WAIT. KILL only when LV disappears (pause / !lv / zoom != x5 / REC: api_hw_fast_stop, as on the power switch) or when
 * STOP does not finish within 500 ms / a1 does not start within 4 s (a1e_kill = ser_emergency). 5 gate failures per LV session
 * => FAULT until the next LV start. Nothing after the power switch (fx_pwr_hook does api_hw_fast_stop itself).
 * BOOTFIX: line ON (~1 s after the a1 start), STOP (reason, time, counters), START NELZE; max 30 per power-on.
 * Reason (bits a1a_why): 1 ML menu, 2 crop_rec hold (LV restart / zoom bounce), 4 key MENU/PLAY/zoom, 8 mode left, 16 tester,
 * 32 player, 64 LV gone (KILL), 128 REC (KILL), 256 STOP > 500 ms (KILL), 512 not started within 4 s (KILL), 1024 hook finished
 * without a known request, 2048 O4 R1 RD did not finish 24x, 4096 other 3.5K test variant, 8192 PREPARING of an mlv_lite clip
 * (R0), 16384 end of the 10 s A0 A/B3 session. */
static uint32_t a1a_tc = 0, a1a_tlv = 0, a1a_lvok = 0, a1a_raw = 0, a1a_slw = 0, a1a_nfail = 0, a1a_t0 = 0, a1a_tsr = 0, a1a_logon = 0;
static uint32_t a1a_bb = 0, a1a_bl = 0, a1a_btl = 0, a1a_sbb = 0, a1a_sbl = 0, a1a_sbt = 0;   /* WAIT markers: what blocked the calm since LV x5 (bits as a1a_why), the last one, when last; s* = snapshot at the a1 start */
static uint32_t a1a_al0 = 0, a1a_tf = 0, a1a_jok = 0, a1a_hp = 0, a1a_lst = 0, a1a_lkill = 0, a1a_lv[16];
static char a1a_tb[640];
static uint32_t a1a_alloc(void) { uint32_t S = MEM(0x25E50u); return (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) ? MEM(S + 0xCCu) : 0u; }   /* MEMNAVI alloc */
static void a1a_off(void)   /* mode left: RAW LV and slw_x5 back (only what the automaton itself enabled) */
{
    if (a1a_raw) { raw_lv_release(); a1a_raw = 0; }
    if (a1a_slw) { slw_x5 = 0; a1a_slw = 0; }
    a1a_st = A1A_OFF; a1a_tc = 0; a1a_lvok = 0; a1a_nfail = 0;
}
static void a1a_begin(uint32_t now)
{
    x5a1_wt = x5_act(); x5a1_rdw = 1u; x5_a1sw = 1u; a1_p1s = 1u; a1_nore = 1u;
    a0_s3 = 0u; a0_b = 0u;   /* A0: sessions A / B3 off */
    a1t_c = 0; a1t_n7 = 0; a1t_ord_ok = 0; a1t_ord_bad = 0; a1t_dtmin = 0xFFFFFFFFu; a1t_dtmax = 0; a1t_rd[0] = 0; a1t_rd[1] = 0;   /* counters per ON session */
    for (int q = 0; q < 6; q++) a1t_dq[q / 3][q % 3] = 0;
    a1t_gr = 0; a1t_race = 0; a1t_grdmin = 0xFFFFFFFFu; a1t_grdmax = 0; a1t_kne = 0;
    a1t_mode = 0u;   /* late copy (the early copy is gone) */
    o4q = o4p_of(x5a1_wt);
    o4_cur = x5_o4(x5a1_wt) ? (o4_r1bad ? 2u : o4_rd) : 0u;   /* R1 (o4_rd); after an R1 failure only R2 */
    for (int q = 0; q < 5; q++) { o4_pyn[q] = 0; o4_job[q] = 0; } o4_pyskip = 0;
    o4_ck = x5_o4(x5a1_wt);   /* early copy (B) in every O4 session: measured race 0 */
    {   const int ka = (kp_cur == kp_hi) ? 1 : 0;   /* previous session into the totals of its arm (before the reset) */
        kp_n[ka] += cpx_n; kp_w5[ka] += cpx_w5; if (cpx_wmax > kp_wmax[ka]) kp_wmax[ka] = cpx_wmax; kp_rt[ka] += o4_race_t; kp_nc[ka] += o4_nocp; }
    if (x5_o4(x5a1_wt)) { kp_nses++; kp_want = kp_hi;   /* always kp_hi */
        if (x5cp_alive && x5cp_sem && kp_cur != kp_want && !x5cp_quit) { x5cp_quit = 1; kp_rst++; give_semaphore(x5cp_sem); } }   /* the task ends, m0_tick recreates it with kp_want */
    o4_race_tm = 0; hpt_d0 = HPT_DISC; e11_xs = 0; e11_old = 0; e11_oldage = 0; e11_tkmax = 0;
    o4_estale = 0;
    for (int q = 0; q < 2; q++) { sm_n[q] = 0; sm_pre[q] = 0; sm_jmp[q] = 0; sm_sh[q] = 0; sm_k3[q] = 0; sm_k8[q] = 0; sm_tex[q] = 0; } sm_jn = 0; memset(sm_j, 0, sizeof(sm_j));
    o4_cbr_buf = 0; o4_race_t = 0; o4_race_l = 0; o4_nocp_k = 0; o4_nocp_s = 0; cpx_n = 0; cpx_wmax = 0; cpx_lmax = 0; cpx_emax = 0; cpx_pmax = 0; cpx_w5 = 0; cpx_e5 = 0; cpx_p5 = 0; memset(cpx_w, 0, sizeof(cpx_w));
    cps_n = 0; cps_d0n = 0; cps_slow = 0; cps_slowd0 = 0; memset((void *)cps_s, 0, sizeof(cps_s)); cps_cn_ok = 0;   /* CPS1/CPS2 */
    o4_cpbuf = 0; o4_cpend_buf = 0; o4_race = 0; o4_nocp = 0; o4_mgmin = 0xFFFFFFFFu; o4_mgmax = 0; o4_csmin = 0xFFFFFFFFu; o4_csmax = 0; o4_etmax = 0; o4_eto = 0; o4_ekick = 0; o4_midl = 0;
    o4_rch[0] = o4_rch[1] = 0; o4_rsm[0] = o4_rsm[1] = 0;
    r2_act = 0; r2_tgt = 0; r2_done = 0; r2_wr = 0; r2_ok = 1u; r2_n[0] = r2_n[1] = 0; r2_rd[0] = r2_rd[1] = 0; r2_skip = 0; r2_inv = 0; o4_c4x[0] = o4_c4x[1] = 0;
    o4_barm = 0; hl_barm = 0; o4_rbn = 0; o4_nfr = 0; o4_nA = 0; o4_nB = 0; o4_nBd = 0; o4_bskip = 0; o4_unf = 0; o4_geo_bad = 0; o4_cpdv = 0; o4_bgap = 0;
    for (int q = 0; q < 6; q++) o4_c4[q / 3][q % 3] = 0;
    for (int q = 0; q < 4; q++) o4_c4n[q / 2][q % 2] = 0;
    for (int q = 0; q < 7; q++) o4_rb[q] = 0;
    x5_cur_t = 2u; x5cp_n = 0; x5cp_to = 0; x5cp_skip = 0; x5cp_fail = 0; x5cp_stale = 0; x5cp_min = 0xFFFFFFFFu; x5cp_max = 0; x5cp_last = 0; x5cp_lk_max = 0;
    a1a_s8180n = 0;
    int hp = a1h_on ? -9 : a1h_prep(1u, (x5a1_wt == 1905u || x5a1_wt == 1909u || x5a1_wt == 1907u) ? A1H_NUHD : (x5a1_wt == 1545u || x5a1_wt == 1549u || x5a1_wt == 1547u) ? A1H_N3K : X5_4K(x5a1_wt) ? A1H_N4K : X5_35(x5a1_wt) ? A1H_N35 : A1H_N);   /* + X0 */   /* own V table H (1733 rows / 3.5K 1789 rows) only while the sed hook is not using it */
    a1a_hp = (uint32_t)hp; a1a_jok = hp == 0 ? 1u : 0u;
    a1e_cfg_t c; c.frames = 0x7FFFFFFFu; c.step = (x5a1_wt == 1641u) ? 1u : X5_X0(x5a1_wt) ? o4p_of(x5a1_wt)->st : (x5a1_wt == 1643u || x5a1_wt == 1803u) ? 5u : (x5a1_wt == 1649u) ? 9u : 3u; c.r0 = (x5a1_wt == 1637u) ? 267 - (&crop_33k_top_ap ? crop_33k_top_ap : 0) : (x5a1_wt == 1641u) ? 349 : (x5a1_wt == 1643u) ? -159 - (&crop_33k_top_ap ? crop_33k_top_ap : 0) : (x5a1_wt == 1649u) ? -335 - (&crop_33k_top_ap ? crop_33k_top_ap : 0) : (x5a1_wt == 1803u) ? -165 : (X5_X0(x5a1_wt) || X5_X0H(x5a1_wt)) ? x0_r0(x5a1_wt) - (&crop_x0_top_ap ? crop_x0_top_ap : 0) : (x5a1_wt == 1795u || x5a1_wt == 1799u) ? -75 : -69;   /* X0 r0 = base x0_r0 (4K own: 2025 -157, 2029 -329, 2027 105) - OB shift */   /* X0 Half r0 117 / 237 (step 3, DEV 0 <-> sensor 252 / 372 = DEV block centred on the recording) */   /* 2K step 1, r0 349 (DEV 0 <-> RAW 394); 3.5K -75 (DEV 0 <-> RAW 60 = r0 + 45*3) */ c.v1 = 1u; c.g8 = (x5a1_wt == 1636u || X5_HALF(x5a1_wt) || x5_o4(x5a1_wt) || x5a1_wt == 1641u) ? 0u : 1u; c.tap = a1a_jok ? 0x12u : 0x10u; c.p = a1a_jok ? (((a1h_n - 1u) << 16) | 0x3A7u) : 0u;   /* prepro area 3744 x a1h_n: 3.3K 0x06C403A7, 3.5K 0x06FC03A7 */ c.h = a1a_jok ? 1u : 0u; c.p1s = 1u;
    a1s_reset(); a1h_reset(); a1p_bad = 0;
    a1a_al0 = a1a_alloc();
    if (&crop_a1_live) crop_a1_live = 1;   /* BEFORE arming: crop_rec waits for 0 before an LV restart */
    int r = a1e_begin(&c, a1a_tb, sizeof(a1a_tb), "FX170");
    if (r <= 0) {
        if (&crop_a1_live) crop_a1_live = 0;
        a1a_nfail++; a1a_tc = 0;
        if (a1a_nfail >= 5u) a1a_st = A1A_FAULT;
        DIAG_LOG(LVFIX_LOG_MISC | (4 << 8), now, (uint32_t)r, (uint32_t)hp);   /* line A1 START NELZE + a1e_begin text (kit) */
        return;
    }
    a1a_st = A1A_ON; a1a_t0 = now; a1a_tf = 0; a1a_logon = 0; a1a_why = 0; a1a_non++;
}
/* === O4L: lean read permanently, 1 log line per session (phase 7, a1a_end) === */
static uint32_t o4l_ts = 0, o4l_s[12];
static void o4l_snap(uint32_t now)
{
    o4l_ts = now; o4l_s[0] = e3_done; o4l_s[1] = e6_rw; o4l_s[2] = e6_rw_fail; o4l_s[3] = a1a_alloc(); o4l_s[4] = a1t_ord_ok; o4l_s[5] = a1t_ord_bad; o4l_s[6] = o4_geo_bad;
    o4l_s[7] = o4l_nl; o4l_s[8] = o4l_mis; o4l_s[9] = o4l_bad; o4l_s[10] = o4l_unf; o4l_s[11] = o4l_unfend;
    o4l_stl = 0;
    o4l_rdn = 0; o4l_rdsum = 0; o4l_rdmin = 0xFFFFFFFFu; o4l_rdmax = 0; o4l_rbf = 0xFFFFFFFFu; o4l_rbq = 3u; for (int q = 0; q < 4; q++) o4l_rb[q] = 0;
    r4a_latmax = 0; r4a_slmax = 0;
}
#define o4l_log(now, end) DIAG_LOG(LVFIX_LOG_O4L, (now), (end), 0)   /* the line is formatted by the kit (o4l_log_k), the product only taps */
static void o4l_tick(uint32_t now)   /* a1a_tick in ON: lean read from the 1st tick (phase 7); after 12 unfinished lean RDs per session back to full read (o4l_stl) */
{
    if (O4L_SET(x5a1_wt) && (o4_cur == 1u || !x5_o4(x5a1_wt)) && !o4l_ph) { o4l_ph = 7u; o4l_snap(now); }   /* Half has no R1/R2 mode */
    if (o4l_ph == 7u && !o4l_stl && o4l_unf - o4l_s[10] >= 12u) { o4l_stl = 1u; if (X5_HALF(x5a1_wt) && !hl_off) hl_off = 1u; }   /* + X0 Half (shared fallback) */   /* fallback: lean keeps not finishing => next clips without lean (cover), not a full RD during REC */
    o4l_req = (o4l_ph == 7u && O4L_SET(x5a1_wt) && (o4_cur == 1u || !x5_o4(x5a1_wt)) && (!RECORDING || r5_keep) && !o4l_stl) ? 1u : 0u;
}
static void a1a_end(uint32_t now, uint32_t kill)   /* from a task: after the hook finished (kill 0) / after the emergency cleanup (kill 1) */
{
    o4l_req = 0u; if (o4l_ph) o4l_log(now, 1u); o4l_ph = 0;   /* O4L: session line to the log */
    a0_b = 0u; a0_s3 = 0u;   /* A0 (e2_finish restored the LV values) */
    uint32_t dt = now - a1a_t0;
    a1a_lv[0] = e3_done; a1a_lv[1] = dt; a1a_lv[2] = a1a_tsr ? now - a1a_tsr : 0u; a1a_lv[3] = e2_rdab; a1a_lv[4] = e6_rw; a1a_lv[5] = a1_late; a1a_lv[6] = a1_latemax;
    a1a_lv[7] = v1_cnt[0]; a1a_lv[8] = v1_cnt[1]; a1a_lv[9] = v1_cnt[2]; a1a_lv[10] = a1h_e1733; a1a_lv[11] = a1h_e1380 + a1h_eoth; a1a_lv[12] = dt >= 100000u ? (a1a_alloc() - a1a_al0) / (dt / 1000u) : dt ? (a1a_alloc() - a1a_al0) * 1000u / dt : 0u;   /* no overflow even over hours */
    a1a_lv[13] = a1a_why; a1a_lv[14] = a1s_wmiss; a1a_lv[15] = a1p_on;
    a1e_end();
    if (&crop_a1_live) crop_a1_live = 0;
    if (kill) { a1a_nkill++; hz_ev(HZE_KILL, a1a_why); } else a1a_nstop++;   /* KILL on a mode switch: time relative to the ds edges */
    a1a_lkill = kill; a1a_lst = now | 1u;   /* STOP line only after 200 ms (window shadow after the end = 1st STOP x5 after a1, a1s_rb1) */
    a1a_st = A1A_WAIT; a1a_tc = 0; a1a_tsr = 0;
}
#define a1a_log_on(now) DIAG_LOG(LVFIX_LOG_A1ALON, (now), 0, 0)   /* the line is formatted by the kit (a1a_log_on_k), the product only taps */
/* The live phase 1636 (start of an LV session, before a1 kicks in) writes only the left half (measured: left part live,
 * right part noise) => the right half of both output buffers (DEVA/DEVB + 0x2000 + 3264 B, 608 rows of 3264 B, pitch 6528)
 * is cleared to 0x00000000 words. CPU write to uncached memory (~4 MB), from rl_task, only in 1636 outside a1. */
static void a1t_fill_blk(void)   /* black frame for the LCD in the live phase (0x00000000 words), ~4 MB uncached, from rl_task; nobody else uses the area in 3.3K */
{
    volatile uint32_t *p = (volatile uint32_t *)(a1t_blk_kind ? (DEVA_BASE_X5 + 0x2000u) : A1T_BLK);   /* 2K: own location */
    const uint32_t hz_t0 = (uint32_t)get_us_clock(); hz_ev(HZE_FILL0, (uint32_t)lv_dispsize);   /* event: fill in the middle of a transition? */
    for (uint32_t k = 0; k < (a1t_blk_kind ? 0x488000u : A1T_BLK_SZ) / 4u; k++) p[k] = 0x00000000u;
    a1t_nfill++;
    if (hz_ok()) { const uint32_t d = (uint32_t)get_us_clock() - hz_t0; lvfix_hz[HZ_FILL_US] = d; hz_ev(HZE_FILL1, d / 1000u); }
}
static void a1t_clear_r(void)   /* right half of the output (live phase writes only the left): 1636/1639 3264 B x 608 rows, pitch 6528; 1799 3584 B x 576, pitch 7168 */
{
    const x5w_t *e = x5w_find(x5_wm); if (!e || e->wp < 2u * e->wd) return;
    const uint32_t hw = e->wd * 2u, pb = e->wp * 2u, nr = (e->at == 2u) ? (uint32_t)o4p_of(e->w)->h : e->h - 16u;
    if (nr * pb + 0x2000u > 0x880000u) return;
    for (uint32_t b = 0; b < 2u; b++) {
        volatile uint32_t *p = (volatile uint32_t *)((b ? DEVB_BASE_X5 : DEVA_BASE_X5) + 0x2000u + hw);
        for (uint32_t r = 0; r < nr; r++, p += pb / 4u)
            for (uint32_t k = 0; k < hw / 4u; k++) p[k] = 0x00000000u;
    }
    a1t_nclr++;
}
/* === R0: 1x1 REC allowed, with passive measurement ===
 * Allowed only: sets with a safe live window 1635 (Fast) / 1637 (Half) in presets reading 3.3K and 3.5K Centre (native CENTER_Z,
 * without a1); Full 1639 (live window y1 44 = SMO FIFO), 3.5K Fast/Full, 2K and zoom stay blocked. Only CF or spanning CF+SD,
 * never SD alone (protects the SD card).
 * PREPARING (raw_rec_task, may wait): a1 down BEFORE raw_update_params of mlv_lite (black from OB with tap 0x10, P/H back;
 * wait <= 1.5 s), kept down until STOPPED; lvfix writes nothing the whole time (fio_ok). During REC passive STOP x5 (ch4) +
 * slurp (sw_stop_wait / slr_hook), T_c from mlv_lite; 1 line to BOOTFIX ~3 s after the clip. */
static volatile uint32_t r0_tprep = 0, r0_wait = 0, r0_was = 0, r0_npre = 0, r0_nto = 0, r0_tstopped = 0, r0_logp = 0, r0_trec = 0, r0_nhto = 0, r0_mode = 0;
static volatile uint32_t r0_nok = 0, r0_nno = 0, r0_nlog = 0, r0_tcm = 0;
int lvfix_a1_active(void) { return (x5a1_on || og2_on) ? 1 : 0; }   /* mlv_lite: ratio measurement in the menu not concurrent with the a1 RD (read conn 1 = lossless TTL); also the OG2 preview */
/* BLK1: FIRE 1x3 waits for the RAW write-out only during REC (sw_stop_wait) => outside REC the RAW buffer is shifted by the rest
 * of the previous frame => OB is not valid for black-level autodetection; mlv_lite measures it at REC start, still before
 * RECORDING => a fixed black goes to RAWI.
 * Also the live 3x3 line id 1 (40p preset, B 1551 = 39 fps): ch4 at STOP 30-48 % (measured) => RAW outside REC is incomplete;
 * measured RAWI black at 40p: 93..8212 (14 bit) in 31/45 clips, 6665-9128 in 9/24; other modes 2047.
 * 3x3 720p HFR 45-59.94 fps (presets 6..9, Canon 720p): ML re-arms a running ch4 live => RAWI 2132..12702 in 10/26 clips, real black 2047 +- 4 [M FX817-FX822]. */
int lvfix_raw_partial(void)
{
    const int r40 = &crop_mood_hfr ? crop_mood_hfr(10) == 1 : 0;   /* running line id 1 of the 3x3 preset (39 fps) */
    return (lvfix_on || r40 || hfr720()) ? 1 : 0;   /* F1 (FX825) */
}
/* GD1: is our HW preview running? (mlv_lite: no Framing, kill GD during REC, no Frozen LV). Reason bits: 1 FIRE 1x3,
 * 2 lvfix 1x1 set, 4 a1, 8 player, 16 Crop mood (incl. 3x3 / 3.5K Centre).
 * 0 = Crop mood OFF without FIRE => ML behaviour. Also called from LiveViewHiPrio (display_filter_enabled) => variable reads only. */
int lvfix_native_preview(void)
{
    if (!gd1_on || fx_pwr_ev) return 0;
    uint32_t r = 0;
    if (lvfix_on) r |= 1u;
    if (x5_act()) r |= 2u;
    if (x5a1_on) r |= 4u;
    if (ps.on || hw_nat) r |= 8u;
    if (&crop_x5_cm && crop_x5_cm(-1) > 0) r |= 16u;   /* m < 0 = only reads cm_mode (crop_rec) */
    gd1_q++; if (r) { gd1_nat++; gd1_why |= r; }
    return (int)r;
}
/* GD1: rectangle of the RECORDED area on the LCD (BMP coordinates = LCD 1:1 on the built-in display) for mlv_lite
 * refresh_cropmarks => ML default cropmarks (black outside + mirror 0x80).
 * 0 = unknown (3x3 native, 3.5K Centre, x10, player, HDMI) => ML from the Canon geometry. 1x3: height HW_OUT, columns as
 * mask_tick (2.46) / rl_tick (16:9 without Fit); 1x1: 720 x output. */
/* HV3: te2 line of the active LCD/HDMI row (j) whose HDMI canvas is exactly our HV3 set (crop 1:1 / 2.46 full); -1 = set not valid */
static int hv3_live_row(void)
{
    const uint32_t mj = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u), j = mj < 2u ? mj : 0u;   /* HV3: rectangle of the active row */
    const uint32_t rw = (TE2R_BASE + TE2_LCD_I * 0x488u + j * 0xE8u) | 0x40000000u;
    return (h3_m[j] != 0xFFu && (uint32_t)MEM(rw + 0xDCu) == h3_tx[j] && (uint32_t)MEM(rw + 0xE0u) == h3_ty[j]) ? (int)j : -1;
}
/* Core HDMI-full functions (WEAK: lvfix also loads with an older core; then HF1 does nothing and the log shows 0/-1) */
extern WEAK_FUNC(ret_0) void kib_hdmi_full_set(int on);
extern WEAK_FUNC(ret_0) int kib_hdmi_full_on(void);
extern WEAK_FUNC(ret_0) int kib_hdmi_full_count(void);
extern WEAK_FUNC(ret_0) int kib_cropmarks_cfg(void);
extern WEAK_FUNC(ret_0) int kib_menu_hdmi_fit_count(void);
static uint32_t hf1_state = 0, hf1_off_tk = 0, hf1_on_n = 0;
/* HF2: row with the SELECTED HV3 set (h2_canvas wrote it to te2). Without it the frame sat top-left after a ratio change:
 * hv3_live_row also wants te2 x/y = target, but y is filled in by h2y_tick only after cmd2 => for 1-6 s after a ratio change
 * (measured: x 0 y 159 != 162) HF1 dropped (core: os -45..765 => Dim + lines 150/1770 over the sides of the 2.46 image) and
 * lvfix_gd_rect returned the fallback rectangle (HDMI 150..1770 x 220..856). The set is the target the canvas settles on
 * => rectangle and HF1 follow the set; the fallback only without a set (h3_m 0xFF). */
static int hv3_set_row(void)
{
    const uint32_t mj = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u), j = mj < 2u ? mj : 0u;   /* as hv3_live_row */
    return h3_m[j] != 0xFFu ? (int)j : -1;
}
/* HF2: transition ticks (set selected, te2 not yet); source of the last lvfix rectangle 0 none / 1 HV3 / 2 FX489 / 3 C169-H;
 * hiding of the default cropmarks on HDMI (state / switch) */
static volatile uint32_t hf2_tr = 0, hf2_src = 0, hf2_hide = 0, hf2_hide_n = 0;
/* H2 on HDMI 1080 with the selected HV3 set (same conditions as the HDMI branch of lvfix_gd_rect) */
static int hv3_hdmi_active(void)
{
    if (!lvfix_h2 || !lvfix_on || !pset_armed || !lv || lv_dispsize != 1 || hdmi_code < 5 || !h2_n) return -1;
    return hv3_set_row();
}

/* In the manual magnifier (1x3 zoom 1 -> 5) the cropmarks Dim stayed ~0.4-0.5 s with the old 1x3 rectangle y 98..381.
 * By design the ML overlay is not needed in 5x zoom, but ONLY in the manual magnifier: zoom 5 / 10 outside our x5 sets
 * (x5_act 0) and outside native Centre 1x1 (3.3K / 3.5K Centre = product preview in x5, magnifier crop_zm not). */
extern volatile int __attribute__((weak)) lvinfo_zoom_hide;   /* core (lvinfo.c) */
extern void __attribute__((weak)) lvinfo_zoom_clear(void);     /* core: clear the bar area right away */
/* Magnifier (zm2_*): without it the bars / audio meter stay for a while in the magnifier (measured: bottom bar gone only at the 3rd sample, top bar
 * (audio meter) for the whole magnifier); by design they disappear right after the click: magnifier press in 1x outside
 * the x5 sets => the key hook sets ONLY flags + the cropmarks rectangle (4 int reads; no blocking in a GUI hook); clearing
 * the bars, meter and Dim letterbox (outside the recorded rectangle) is done by rl_task on the next tick (<= 100 ms);
 * zm2_t keeps them hidden until Canon zoom really switches (cap 700 ms). */
static volatile uint32_t zm2_t = 0, zm2_clr = 0; static volatile int zm2_y1 = 0, zm2_y2 = 480;
int get_movie_cropmarks_rect(int *x1, int *x2, int *y1, int *y2);   /* core (cropmarks.c); prototype also in lvfix_m0.inc */
static int gd1_lupa(void)
{
    if (zm2_t && lv_dispsize == 1) return 1;   /* magnifier pressed, Canon not switched yet => cropmarks rect = full display (mlv_lite <= 50 ms), core Dim does not redraw */
    if (lv_dispsize <= 1 || x5_act()) return 0;
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    if (lv_dispsize == 5 && (cpi == 3 || cpi == 5) && !(&crop_zm && crop_zm)) return 0;
    return 1;
}
int lvfix_gd_rect(int *x, int *y, int *w, int *h)
{
    gd1_rq++; hf2_src = 0;
    if (!gd1_on || !gd1_rect || fx_pwr_ev || !lv || ps.on) return 0;
    if (hdmi_code >= 5 || ext_monitor_hdmi) {   /* the core does not export _ext_monitor_rca (5D3_123.sym) */
        /* lvfix_h2: HDMI 1080 with FIRE 1x3 => image of row (1,0) = 1620 x VIN*9/32 at 150,220 (emulated); BMP on HDMI = ML axes
         * (x0 -45 = 150/2 - 120, y0 -30, scale 2, see src/vram.c). Recorded columns (raw_info) as in the LCD mask, only scaled
         * 1620/1904. Otherwise (other HDMI modes, VGA, x5) ML takes the frame from the Canon geometry. */
        if (x5hb_H && lv_dispsize == 5 && hdmi_code >= 5) {   /* x5 on HDMI: the Canon x5 Centre geometry leaves the right side uncovered => canvas 1x1 Full = whole recording => rectangle = canvas (5,0) x/y from te2, WxH from x5hb; BMP = HDMI/2 - (120, 30) */
            const uint32_t rw5 = (TE2R_BASE + 5u * 0x488u) | 0x40000000u, tx = MEM(rw5 + 0xDCu), ty = MEM(rw5 + 0xE0u);
            if (tx + x5hb_W <= 1920u && ty + x5hb_H <= 1080u) {
                *x = (int)tx / 2 - 120; *y = (int)ty / 2 - 30; *w = (int)x5hb_W / 2; *h = (int)x5hb_H / 2; hf2_src = 4;
                gd1_rok++; gd1_lx = (uint32_t)*x; gd1_ly = (uint32_t)*y; gd1_lw = (uint32_t)*w; gd1_lh = (uint32_t)*h;
                return 1;
            }
        }
        if (c169h_live && lv_dispsize == 1 && hdmi_code >= 5) {   /* c169h: canvas 1920x1080 at 0,0 = the 3x3 16:9 recorded band => whole BMP 960x540 */
            *x = -120; *y = -30; *w = 960; *h = 540; hf2_src = 3;
            gd1_rok++; gd1_lx = (uint32_t)*x; gd1_ly = (uint32_t)*y; gd1_lw = (uint32_t)*w; gd1_lh = (uint32_t)*h;
            return 1;
        }
        if (!lvfix_h2 || !lvfix_on || !pset_armed || lv_dispsize != 1 || hdmi_code < 5 || !h2_n) return 0;
        {   const int j = hv3_set_row();   /* target of the set (also during a te2 transition), not the settled canvas */
            if (j >= 0) {   /* HV3 set: the canvas is exactly the recording (crop 1:1 / 2.46 whole) */
                *x = (int)h3_tx[j] / 2 - 120; *y = (int)h3_ty[j] / 2 - 30; *w = (int)h3_W[j] / 2; *h = (int)h3_H[j] / 2;   /* BMP 960x540 x2, tx 240 (src/vram.c) */
                gd1_rok++; gd1_lx = (uint32_t)*x; gd1_ly = (uint32_t)*y; gd1_lw = (uint32_t)*w; gd1_lh = (uint32_t)*h;
                hf2_src = 1;
                return 1;
            }
        }
        hf2_src = 2;   /* without an HV3 set */
        const int sl = raw_info.active_area.x1, sx2 = raw_info.active_area.x2;
        int c0 = 0, c1 = 1904;
        if (sl >= 100 && sl <= 900 && sx2 >= 1200 && sx2 <= 2080 && sx2 > sl) { c0 = sl - MSK_RAW_X0; c1 = sx2 - MSK_RAW_X0; }
        if (c0 < 0) c0 = 0;
        if (c1 > 1904) c1 = 1904;
        const int px0 = 150 + c0 * 1620 / 1904, px1 = 150 + c1 * 1620 / 1904;
        *x = px0 / 2 - 120; *w = (px1 - px0) / 2; *y = -30 + (int)h2_yc[0] / 2; *h = (int)(TE2R_VIN * 9u / 32u) / 2;   /* + centering */
        gd1_rok++; gd1_lx = (uint32_t)*x; gd1_ly = (uint32_t)*y; gd1_lw = (uint32_t)*w; gd1_lh = (uint32_t)*h;
        return 1;
    }
    int rx = 0, ry = 0, rw = 0, rh = 0;
    if (gd1_lupa()) { rw = 720; rh = 480; hf2_src = 5; }   /* magnifier (gd1_lupa) => rectangle = whole display => no area outside (cropmarks Dim / Black draw nothing) */
    else if (lvfix_on && pset_armed && lv_dispsize == 1) {   /* 1x3 FIRE */
        rh = (int)HW_OUT; ry = (480 - rh) / 2; rx = 0; rw = 720;
        const int sl = raw_info.active_area.x1, sx2 = raw_info.active_area.x2;
        const int rok = sl >= 100 && sl <= 900 && sx2 >= 1200 && sx2 <= 2080 && sx2 > sl;
        if (c13x_of(lm_te2, te2_geo)) {   /* c13x: te2 crop = recorded columns (for UHD also rows) => whole output 720 x HW_OUT */
        } else if (te2_geo != 3) {   /* 2.46: recorded columns = mask_tick */
            if (!rok) return 0;
            rx = (sl - MSK_RAW_X0) * 714 / 1904 + MSK_LCD_X0; rw = (sx2 - MSK_RAW_X0) * 714 / 1904 + MSK_LCD_X0 - rx;
            if (rx < 0) { rw += rx; rx = 0; }
            if (rx + rw > 720) rw = 720 - rx;
        } else if (!fit169) {   /* 16:9 crop without Fit: recording narrower than the image (rl_tick lines) */
            if (!rok) return 0;
            rx = (sl - MSK_RAW_X0 - RL_CROP_X0) / 2; rw = (sx2 - MSK_RAW_X0 - RL_CROP_X0) / 2 - rx;
        }
    } else if (lv_dispsize == 1 && nat_out()) {   /* C169 / HFR60: output 720 x out, centred by Canon */
        rh = (int)nat_out(); ry = (480 - rh) / 2; rw = 720;
    } else if (x5_act() && lv_dispsize == 5) {   /* 1x1: output 720 x out, centred by Canon */
        const uint32_t o = x5_out_eff();
        if (o >= 100u && o <= 480u) { rh = (int)o; ry = (480 - rh) / 2; rw = 720; }
    }
    if (rw < 100 || rh < 100 || ry < 0) return 0;
    *x = rx; *y = ry; *w = rw; *h = rh;
    gd1_rok++; gd1_lx = (uint32_t)rx; gd1_ly = (uint32_t)ry; gd1_lw = (uint32_t)rw; gd1_lh = (uint32_t)rh;
    return 1;
}
/* Passive check, once per LV session in 3.3K 16:9 Full (a1 running >= 2 s, not in REC): switch / applied, 6800/6804 readback,
 * RAW geometry, black level (left OB vs ML), mean of RAW rows 0..9 (top OB remainder?) vs image, Canon ObInteg window
 * (RAM 0x2D1D4 -> 6x u16, flag 0x2D1C8), a1 r0, mlv_lite skip_y. At most 10 lines per start. */
static int ob_mean(int y0, int y1, int x0, int x1, int dx)
{
    if (!raw_info.buffer || y0 < 0 || y1 > raw_info.height || x0 < 0 || x1 > raw_info.width || y1 <= y0 || x1 <= x0 || dx <= 0) return -1;
    uint32_t s = 0, n = 0;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x += dx) { s += (uint32_t)raw_get_pixel(x, y); n++; }
    return n ? (int)(s / n) : -1;
}
/* === Frame rate 25 in Crop mood 1x3 / 1x1: PASSIVE check ===
 * No HW writes, only rl_task (not a hook). (1) p25_tick: one BOOTFIX line per LV session (also at 23.976 = baseline for A/B),
 *   outside REC / menu, 4 s after settling + 3 s of measuring: timer code and prediction vs readback (shamem) => timer verdict;
 *   measured fps (1x3: x1 STOP bars and STOP time, 1x1: a1 frames); 1x3 STOP->START window of the last second, develop/s,
 *   pyramid repeats; RAW bands of 48 columns left / centre / right minus black (1x3 with A below 385 never measured => risk
 *   of a black bar on the right, see fps-engio.c x5); crop_rec_ycut, mlv_lite framing.
 * (2) p25_rec (rs1_cap): count and time of STOP at REC start and end => LVR line "P25 klip" (fps x1000 vs prediction). */
typedef struct { int a, b, h3, hi; } p25p_t;
static void p25_pred(int c, int x5, p25p_t *p)   /* prediction from the crop_p25 code (h3 / hi -1 = depends on the ratio / set, not checked) */
{
    p->hi = -1; p->h3 = 0x930;   /* 1x3: HEAD3 of the FIRE set (measured, M0 24p) */
    if (c == 1) { p->a = 384; p->b = 2500; p->h3 = (int)lm_h3(&lm_1x3_25); p->hi = 0x8F8; }   /* 25 fps: exactly 25.000, readout 2296 rows, HEAD3 FIRE 0x8C6 */
    else if (c == 3) { p->a = 480; p->b = 2000; p->h3 = 1712; p->hi = 1712; }
    else if (x5) { p->a = 472; p->b = 2121; p->h3 = -1; }
    else { p->a = 385; p->b = 2600; }
}
static int p25_fps1k(uint32_t a, uint32_t b) { const uint32_t ab = a * b; return ab ? (int)((2400000000u / ab) * 10u + ((2400000000u % ab) * 10u) / ab) : 0; }   /* 24e9 / (A*B) without 64-bit division */
static int p25_fpsm(uint32_t dn, uint32_t dt_us) { if (!dn || dt_us < 100000u) return 0; const uint32_t per = (dt_us + dn / 2u) / dn; return per ? (int)((1000000000u + per / 2u) / per) : 0; }   /* fps x1000 from the period */
static int gd1_yrow(int y, int x0, int w)   /* mean Y of 16 samples of one row of the displayed buffer (UYVY, pitch 1440), -1 = not possible */
{
    const uint32_t b = *(volatile uint32_t *)(*(volatile uint32_t *)0x24758u + 4u);   /* YUV422_LV_BUFFER_DISPLAY_ADDR */
    if (b < 0x40000000u || b >= 0x60000000u || y < 0 || y > 479 || w < 16) return -1;
    uint32_t sum = 0;
    for (int k = 0; k < 16; k++) sum += *(volatile uint8_t *)(b + (uint32_t)y * 1440u + (uint32_t)(x0 + k * w / 16) * 2u + 1u);
    return (int)(sum / 16u);
}
/* Where REC with preview is not possible, record WITHOUT preview (a1 down in PREPARING, as for Fast/Half - verified path):
 * 3.3K 16:9 Full REC (recording = full readout of 1896 rows, blanking 4.4 ms measured) and 2K (set 1641 outside R5).
 * Switch r0_np (.data) = 0 => refuse with a message instead. */
static const char *r0_rec_no(void)   /* NULL = REC in 1x1 allowed; otherwise the message (UI text in English) */
{
    r0_np_now = 0u; es2_now = 0u;
    if (!r0_en) return "1x1: REC not available yet";
    const uint32_t a = x5_act();
    const int c35 = (a == 0u && &crop_preset_index && crop_preset_index == 5 && lv_dispsize == 5) ? 1 : 0;   /* 3.5K Centre */
    const int c33 = (a == 0u && &crop_preset_index && crop_preset_index == 3 && lv_dispsize == 5 && &crop_x5_w_req && crop_x5_w_req == 0 && !(&crop_zm && crop_zm)) ? 1 : 0;   /* 3.3K Centre (not the crop_zm magnifier) (Preview Centre = native x5 centre, without a1 - as 3.5K Centre) */
    if (r0_np && a == 1641u) { if (!mlvl_rec_cf()) return "1x1 REC needs a CF card (RAW video: Preferred card OFF/CF)"; r0_np_now = 1u; return 0; }   /* 2K without preview */
    if (r0_np && X5_X0H(a) && hl_off) { if (!mlvl_rec_cf()) return "1x1 REC needs a CF card (RAW video: Preferred card OFF/CF)"; r0_np_now = 1u; return 0; }   /* X0 Half after the hl_off safeguard = REC without preview (full UHD RD 3.2 MB ~5.3-5.8 ms during REC not verified) */
    if (a != 1635u && a != 1637u && !c35 && !c33 && !R5_SET(a)) return "1x1 REC: use Preview Full, Half or Centre";   /* allowed: sets 1635 / 1637, 3.5K / 3.3K Centre, R5 sets (Full REC) */
    if (!mlvl_rec_cf()) return "1x1 REC needs a CF card (RAW video: Preferred card OFF/CF)";
    if (r0_np && a == 1637u && &crop_x5_h169 && crop_x5_h169 && hl_off) { r0_np_now = 1u; return 0; }   /* cover only after the hl_off safeguard */   /* Half 3.3K 16:9 = REC without preview (measured) => cover with text; without it the LCD shows native x5 through the te2 Half rows after a1 goes down (stretched) */
    if (R5_SET(a)) {   /* Full REC (K5 1643 / 3.5K 1803): REC with preview is decided by the compression budget, not by the aspect ratio (not only h*100 <= w*45 = 2.39/2.35) */
        const uint32_t rq = (&crop_x5_rec_req && crop_x5_rec_req) ? (uint32_t)crop_x5_rec_req : 0u;
        const uint32_t rw = rq ? (rq >> 16) : (&mlvl_rx && mlvl_rx > 0) ? (uint32_t)mlvl_rx : 0u, rh = rq ? (rq & 0xFFFFu) : (&mlvl_ry && mlvl_ry > 0) ? (uint32_t)mlvl_ry : 0u;
        const uint32_t tc = 1800u + (rw * rh / 1000u) * 517u / 100u;   /* T_c model (measured: 2.39 25.2 / 3.5K 29.0 / 16:9 32.8 ms) */
        const uint32_t shortr = (a == 1803u || rh <= 1400u || ((a == 1643u || a == 1637u) && crop_rec_ycut() > 0)) ? 1u : 0u;   /* HALF1: + Half */   /* + 16:9 3K/2.8K/2.5K with shortened readout (crop_rec) */
        const uint32_t rde = shortr ? 8400u : 9000u;   /* end of RD: with shortened readout <= 8.4 ms, full readout <= 8.9 ms (measured, 16:9) */
        if (!rw || !rh) return "1x1 REC: recording size unknown - reopen LiveView";
        const int es169 = es_ok;   /* ES2 arms ch4 in the ISR => 3.3K 16:9 (full readout, blanking 4.42 ms) with preview */
        es2_now = (!shortr && es169) ? 1u : 0u;   /* ES2 only where needed (other Full REC unchanged = ES in STOP) */
        if (!shortr && !es169) { if (r0_np) { r0_np_now = 1u; return 0; } return "1x1 REC: this size cannot record with live preview.\nUse Preview Centre."; }   /* 3.3K 16:9 without preview */   /* measured: 2.8K 16:9 117 errors (model 35.7 ms), 3K 16:9 18 errors - full readout 1896 rows (not shortened like 2.39/2.35/3.5K) => without ES2 only 2.39/2.35 */
        if (rde + tc + tc / 32u > R5_TTLMAX - p25_dt() && !es169) return "1x1 REC: this size is too large to record with preview.\nUse Preview Centre.";   /* 3.3K 16:9 (42.8 ms) */
    }
    return 0;
}
static void r0_rec_cbr(uint32_t ev, void *ctx, void *hdr)   /* MLV_REC_EVENT_PREPARING (1<<7) / STOPPED (1<<3) */
{
    (void)ctx; (void)hdr;
    if (fx_pwr_ev) return;   /* nothing after the power switch */
    if (ev & (1u << 7)) { r0_npcur = 0u; rr_np++; }   /* PREPARING = RAW clip (the lock after REC waits for its STOPPED) */
    if (ev & (1u << 3)) { rr_stop_t = (uint32_t)get_ms_clock() | 1u; rr_m0 = &mlvl_mem[0] ? mlvl_mem[0] : 0u; rr_ns = rr_np; }   /* mlv_lite finished the end of the clip (time, reallocation count); STOPPED closes all PREPARING (counters stay in sync) */
    if (ev & (1u << 7)) { e40_prep(); es720_prep(); lvf1_prep(); }   /* es720 after e40 (exclusive) */   /* e40: clip policy for 3x3 40p; lvf1: LV segment before REC */
    if (ev & (1u << 3)) e40_act = 0;
    og2_rec_prep(ev);   /* og2: open gate preview down before compression starts (read conn 1); STOPPED => allowed again */
    if ((ev & (1u << 7)) && &crop_cm_norec && crop_cm_norec) {   /* only 1x1 (1x3 / 3x3 unchanged) */
        uint32_t t0 = (uint32_t)get_ms_clock();
        r0_n = 0; r0_run = 0; r0_inv = 0; r0_rmin = 0xFFFFFFFFu; r0_rmax = 0; r0_b[0] = r0_b[1] = r0_b[2] = r0_b[3] = 0; r0_tstop = 0;
        r0_sln = 0; r0_slmin = 0xFFFFFFFFu; r0_slmax = 0; r0_sllate = 0; r0_slb = 0;
        r4b_arm = 0; r4b_give = 0; r4b_hpbad = 0; r4b_n = 0; r4b_sum = 0; r4b_max = 0; r4b_to = 0; r4b_nw = 0; r4b_pend = 0; r4b_wait = 0;
        r0_mode = x5_act() | ((&crop_preset_index ? (uint32_t)crop_preset_index : 99u) << 16);
        r0_was = (a1a_st == A1A_ON || a1a_st == A1A_STOP) ? 1u : 0u;
        const uint32_t np = (r0_rec_no() == 0 && r0_np_now) ? 1u : 0u; if (np) { r0_np_n++; lvfix_tev[LT_NOPRV]++; }   /* REC without preview */
        r0_npcur = np ? (x5_act() == 1641u ? 2u : x5_act() == 1637u ? 3u : X5_X0H(x5_act()) ? 5u : X5_X0(x5_act()) ? 4u : 1u) : 0u;   /* 1 = K5 without preview (black BMP), 2 = 2K, 3 = Half 3.3K 16:9, 4 = X0 Full, 5 = X0 Half (hl_off) */ r0_blk_n = 0; r0_blk_re = 0; r0_hand = 0;
        const uint32_t keep = (!np && a1a_st == A1A_ON && R5_SET(x5a1_wt) && x5_act() == x5a1_wt && (!x5_o4(x5a1_wt) || o4_cur == 1u) && x5a1_on) ? 1u : 0u;   /* only Full REC; o4_cur only for O4 (Half has no R1/R2 mode) */
        if (r0_logp) { r0_lost++; r0_lostm = r0_keepm; }   /* the summary of the previous clip is not written yet (rr_busy) and is overwritten now */
        r0_keepm = (np ? 1u : 0u) | (a1a_st == A1A_ON ? 0u : 4u) | (R5_SET(x5a1_wt) ? 0u : 8u) | (x5_act() == x5a1_wt ? 0u : 16u) | ((!x5_o4(x5a1_wt) || o4_cur == 1u) ? 0u : 32u) | (x5a1_on ? 0u : 64u) | (keep ? 0x100u : 0u);
        r0_ka1 = (a1a_st == A1A_ON) ? (int32_t)(t0 - a1a_t0) : -1;   /* ms from A1 ON at PREPARING */
        es_arm = 0; es_skip = 0; es_flow = 0; es_lost = 0; es_mis = 0; es_mab = 0; es_busy = 0; es_tmin = 0; es_tmax = 0; es_dst = 0;
        cb1_n = 0; cb1_ab = 0; cb1_f = 0; cb1_mv = 0;
        es2_n = 0; es2_late = 0; es2_nov = 0; es2_busy = 0; es2_reg = 0; es2_nd0 = 0; es2_vsn = 0xFFFFFFFFu; es2_tarm = 0; es2_dtn = 0; es2_dtmin = 0; es2_dtmax = 0; es2_ab_n = 0; es2_ab_f = 0; es2_ab_mv = 0; es2_tisr = 0; r5_rdlate_n = 0;
        es2_ivn = 0; es2_ivbad = 0; es2_tprev = 0; es2_ivmin = 0; es2_ivmax = 0;
        r5_dl = 0; r5_tc = 0; r5_rmstops = 0; r5_res = 0; r5_eng = 0; r5w_n = 0; r5w_id = 0xFFFFFFFFu; r5w_k = R5W_N; r5_xoffn = 0; r5_skipn = 0; r5_lskip = 0; r5_rbskip = 0; r5_ttlstop = 0; r5_ttlq[0] = r5_ttlq[1] = r5_ttlq[2] = r5_ttlq[3] = 0; r5_dlremax = 0; r5_dlstop = 0; r5_dlrd = 0; r5_gn = 0; r5_gs = 0; r5_gmax = 0; r5_g1 = 0; r5_cpend = 0; r5_tfl = 0; r5_c4w = 0; r5_c4wsum = 0; r5_c4wmax = 0; r5_c4wto = 0; r5_c4abn = 0; r5_c4abf = 0; r5_tw = 0; r5_twmax = 0; r5_rdskip = 0; r5_bufskip = 0; r5_tear = 0; r5_tear_st = 0; r5_ttlp = 0; r5_trn = 0; r5_rdgive = 0; r5_dlgive = 0; r5_srcn = 0; r5_srcno = 0; r5_ch4 = 0; r5_v1 = 0; r5_twait = 0; r5cp_n = 0; r5cp_busy = 0;
        es2_act = (keep && es2_now) ? 1u : 0u;
        r5_dldefer = 0; r5_rdrun = 0; r5_dlre = 0; r5_dlforce = 0;
        r5_dlbe = R5_DLB - p25_dt();   /* p25: compression deadline from STOP by the frame length of the clip (25p: 1713 us earlier) */
        r5_cpbn = 0; r5_hws = 0; r5_hwr = 0; r5_hwsmax = 0; r5_hwl = 0; r5_hwlr = 0; r5_hwp = 0;
        r5h_n = 0; r5h_k = 0; r5h_p = 0; r5_rdstkn = 0;
        for (uint32_t k = 0; k < R5S_N; k++) { r5s_a[k] = 0; r5s_c[k] = 0; } r5s_x = 0;
        aw_ag = 0; aw_d1 = 0; aw_d0 = 0; aw_ok = 0; aw_nv = 0;
        evf_ctx = evf_ctx_find(); es2_ref_req = 0; aw7_clr = 0; aw7_keep = 0; aw7_nv = 0;
        g1_hashn = 0; g1_v1n = 0; g1_hn = 0; g1_h35 = 0; g1_h37 = 0; g1_h40 = 0; g1_hmax = 0; g1_rdn = 0; g1_rd45 = 0; g1_rd48 = 0; g1_rdmax = 0; g1_vdst = 0; g1_vdrd = 0; g1_lvd = 0; g1_lnvd = 0;
        es2_pc_n = 0; es2_pc_late = 0;
        es2_skrd_n = 0; es2_pk_n = 0; es2_ref_ok = 0; es2_done_dst = 0; memset((void *)es2_pk, 0, sizeof(es2_pk));   /* per-clip samples from zero */
        if (es2_act) es2_clip++;
        r5_fsc = keep; r5_ltdp = 0; memset((void *)r5_ltdc, 0, sizeof(r5_ltdc));   /* clip policy of REC with preview (FS5 + FS6), overview at R5_DLMAX */
        kb_arm = (keep && X5_4K(x5_act())) ? 1u : 0u; kb_key = 0; kb_val = 1u; kb_mmin = 100000; kb_mlast = 0;
        memset((void *)kb_c, 0, sizeof(kb_c)); kb_cpk0 = (&mlvl_cpk[0] != 0) ? mlvl_cpk[0] : 0u;
        memset((void *)kc_c, 0, sizeof(kc_c)); memset((void *)kc_ch, 0, sizeof(kc_ch)); memset((void *)kc_hh, 0, sizeof(kc_hh)); kc_cmax = -100000; kc_sp = 0; kc_tid = (&mlvl_ttl[0] != 0) ? mlvl_ttl[3] : 0u;
        rb_on = (keep && dh_ev) ? 1u : 0u; if (&lossless_seg_on != 0) lossless_seg_on = rb_on;   /* only with the debug kit */
        memset((void *)rb_sg, 0, sizeof(rb_sg)); rb_sg[21] = 0xFFFFFFFFu; memset((void *)rb_ehk, 0, sizeof(rb_ehk)); rb_emax = -1000000; memset((void *)rb_e2, 0, sizeof(rb_e2));
        memset((void *)rb_pk, 0, sizeof(rb_pk)); memset((void *)rb_nn, 0, sizeof(rb_nn)); memset((void *)rb_wst, 0, sizeof(rb_wst)); rb_tst = 0; rb_sid = (&lossless_seg[0] != 0) ? lossless_seg[6] : 0u;
        r5_ltdc[15] = (keep ? 0x31u : 0u) | (es2_act ? 8u : 0u);   /* clip policy readback: 1 policy, 16 FS5, 32 FS6, 8 ES2 */
        aw7_act = (es2_act && evf_ctx) ? 1u : 0u;   /* aw7_dl = every ES2 clip (constant; measured AW7 40/40, no freeze) */
        if (keep) { r2_act = 0; r2_ok = 0; r5_done = 0; r5_slr = 0; r5_rm = 1u; if (&crop_x5_a1rec) crop_x5_a1rec = 1; r5_keep = 1u; }   /* RAW side into REC mode from the next STOP (synchronous) */
        r0_hold = 1u; r0_tprep = t0 | 1u; r0_trec = 0; r0_npre++;
        kd1_act = 0; memset((void *)kd1_c, 0, sizeof(kd1_c)); kd1_arm = keep; kd1_c[3] = kd1_arm;   /* kd1: no switch = every clip with the preview policy */
        /* min. 150 ms (> 1 rl_task tick): otherwise a1a_begin in progress in rl_task would set ON only after our test;
         * then wait for STOP (reason 8192 -> hook -> a1a_end) */
        if (keep) {   /* wait (raw_rec_task may block here) until 3 a1 STOPs ran in REC mode (P/H restored, native branch) => mlv_lite raw detect sees native RAW */
            while (r5_rmstops < 3u && (uint32_t)get_ms_clock() - t0 < 700u && !fx_pwr_ev && x5a1_on) msleep(20);
            r0_wait = (uint32_t)get_ms_clock() - t0;
            if (r5_rmstops < 3u) r5_twait++;
        } else {
        while (((a1a_st == A1A_ON || a1a_st == A1A_STOP) || (uint32_t)get_ms_clock() - t0 < 150u) && (uint32_t)get_ms_clock() - t0 < 1500u && !fx_pwr_ev) msleep(20);
        r0_wait = (uint32_t)get_ms_clock() - t0;
        if (a1a_st == A1A_ON || a1a_st == A1A_STOP) r0_nto++;   /* not finished => the clip goes on, the a1 state machine kills it with reason 128 */
        }
    }
    if ((ev & (1u << 3)) && r0_hold) { r0_hold = 0; r0_tstopped = (uint32_t)get_ms_clock() | 1u; r0_logp = 1u; r5_rm = 0;   /* RAW side back (r5_keep only after !RECORDING in r0_tick) */
        lvfix_tev[LT_CLIP11]++; lvfix_tev[LT_PART] += es2_act ? es2_ab_n : r0_b[1] + r0_b[2] + r0_b[3];   /* incomplete frames: es2_ab_n (ES2) or R0 rows at STOP */
        if (r5_keep) lvfix_tev[LT_PSKIP] += r5_lskip + r5_rdskip + r5_bufskip; }
}
static int rr_busy(uint32_t now);
static void r0_tick(uint32_t now)   /* rl_task 10x/s (a1a_tick) */
{
    if (RECORDING) r0_trec = now | 1u;
    if (r5_keep && !r0_hold && !RECORDING) { r5_keep = 0; r5_rm = 0; if (&crop_x5_a1rec) crop_x5_a1rec = 0; }   /* end of clip */
    if (r0_hold && !RECORDING) {   /* safeguard: STOPPED did not arrive => release after 20 s without REC */
        uint32_t tl = (r0_trec && (int32_t)(r0_trec - r0_tprep) > 0) ? r0_trec : r0_tprep;
        if ((int32_t)(now - tl) > 20000) { r0_hold = 0; r0_nhto++;   /* signed: now from a1_ticks can be older than r0_tprep = t0 | 1 (raw_rec_task) => unsigned would fire the safeguard at once */
            r0_tstopped = now | 1u; r0_logp = 1u; r5_rm = 0; }
    }
    /* Cover from PREPARING (a1 goes down before REC starts) through FINISHING up to STOPPED (r0_hold); with RECORDING only, the
     * mosaic was visible before the 1st REC tick and after STOP. At the end the a1c cover takes over (no uncover => no flash between covers). */
    {   const uint32_t want = ((RECORDING || r0_hold) && r0_npcur && r0_npblk && (r0_npblk >= 2u || r0_npcur == 1u) && lv && !gui_menu_shown()) ? 1u : 0u;
        if (want) {
            static const uint16_t px[6][2] = { { 100, 100 }, { 360, 240 }, { 620, 380 }, { 200, 300 }, { 520, 150 }, { 360, 420 } };
            int bad = r0_blk_on ? 0 : 1;
            for (int i = 0; i < 6 && !bad; i++) if (bmp_getpixel(px[i][0], px[i][1]) != COLOR_BLACK) bad = 1;
            if (bad) { if (bs_hd()) bmp_fill(COLOR_BLACK, BMP_W_MINUS, 32, BMP_TOTAL_WIDTH, 416); else bmp_fill(COLOR_BLACK, 0, 32, 720, 416); if (r0_blk_on) r0_blk_re++;   /* on HDMI the full width */ r0_blk_on = 1u; r0_blk_n++;
                /* Once, with the cover, tell what the preview does during REC (plain black is not usable); text y 176..227 avoids the
                 * check points (y 150 / 240) */
                const uint32_t fc = FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK) | FONT_ALIGN_CENTER;
                bmp_printf(fc, 360, 176, r0_npcur == 2u ? "No preview while recording (2K 1:1)" : r0_npcur == 3u ? "No preview while recording (3.3K 16:9 Half)" : r0_npcur == 4u ? "No preview while recording (Full)" : r0_npcur == 5u ? "No preview while recording (Half)" : "No preview while recording (3.3K 16:9 Full)");
                bmp_printf(fc, 360, 204, r0_npcur == 2u ? "Preview Full: live view while recording" : (r0_npcur == 3u || r0_npcur == 5u) ? "Preview Full or Centre: live view while recording" : "Preview Centre: live view while recording"); }
        } else if (r0_blk_on && !RECORDING && !r0_hold) {
            const int take = (a1c_on && x5_full(x5_act()) && lv && !LV_PAUSED && !ps.on) ? 1 : 0;   /* a1c in the same tick (a1_ticks: a1a_tick -> a1c_tick) keeps covering */
            if (take) r0_hand++; else if (!gui_menu_shown()) { if (bs_hd()) bmp_fill(COLOR_EMPTY, BMP_W_MINUS, 32, BMP_TOTAL_WIDTH, 416); else bmp_fill(COLOR_EMPTY, 0, 32, 720, 416); }   /* on HDMI the full width */
            r0_blk_on = 0u;
        }
    }
    if (r0_nlog >= 30u || r0_hold || RECORDING) return;
    if (r0_logp && (int32_t)(now - r0_tstopped) >= 3000 && !rr_busy(now)) { r0_logp = 0; DIAG_EV(LVFIX_EV_R0LOG, now); return; }   /* the R0 line is written by the kit */
    if (&mlvl_tc[0] != 0 && mlvl_tc[0] != r0_tcm && !gui_menu_shown() && lv && !LV_PAUSED && &crop_cm_norec && crop_cm_norec) { r0_tcm = mlvl_tc[0]; DIAG_EV(LVFIX_EV_R0MENU, now); }
}
static int a1a_rawok(void)   /* part of the g_raw gate (x5a1_prep) that does not hold after an LV restart with RAW video OFF: ML raw_info.buffer = live Canon RAW buffer */
{
    const uint32_t rb = MEM(0x25F1Cu + 0x34u), rbi = (uint32_t)raw_info.buffer;
    return rb >= 0x40100000u && rb < 0x5F000000u && (rb & 0x1FFFFFFFu) == (rbi & 0x1FFFFFFFu);
}
static void a1a_tick(uint32_t now)
{
    if (fx_pwr_ev) return;   /* nothing after the power switch (rl_task sleeps anyway; fx_pwr_hook already restored the routing) */
    r0_tick(now);   /* R0 */
    DIAG_EV(LVFIX_EV_F10, now);   /* kit */
    {   static uint32_t clr_on = 0;   /* once per LV session in 1636 (rising edge), only while a1 is not running */
        const uint32_t on = (lv && !LV_PAUSED && lv_dispsize == 5 && !RECORDING && (x5_wm == 1636u || x5_o4(x5_wm))) ? 1u : 0u;   /* + O4 (the live phase writes only the left half); + 1799 */
        if (on && !clr_on && a1a_st != A1A_ON && a1a_st != A1A_STOP) a1t_clear_r();
        clr_on = on; }
    {   const uint32_t full = x5_full(x5_wm), lvrun = (lv && !LV_PAUSED) ? 1u : 0u;
        /* The DEVA area is ours only while LV runs - outside LV Canon uses it (measured: after the Canon MENU green = overwritten black
         * frame) => at lv 0 / pause drop the black frame and do NOT write; another mode (1x3 FIRE) overwrites it too => refill only
         * while LV runs in 3.3K. */
        const uint32_t in33 = (&crop_preset_index && (crop_preset_index == 3 || (crop_preset_index == 5 && x5_wm == 1795u && x5_iw == 1795u))) ? 1u : 0u; (void)full;   /* valid in all of 3.3K (native / zoom do not use DEVA); 3.5K only with set Fast 1795 after an LV init with it (x5_iw); measured: DEVA/BLK not live in Fast, no overlap with RAW 0x0D31A000..0x0DE494D0; Centre not measured => excluded */
        if (!in33 || !lvrun) { if (a1t_blk_ok) a1t_ninv++; a1t_blk_ok = 0; }
        else if (x5_o4(x5_wm)) { if (a1t_blk_ok) a1t_ninv++; a1t_blk_ok = 0; }   /* O4 output (DEV row 744+) overwrites the black frame at DEVA + 0x4A4000 => no black start in 1639 */
        else if (a1t_blk_ok && a1t_blk_kind != (x5_wm == 1641u ? 1u : 0u)) { a1t_ninv++; a1t_blk_ok = 0; }   /* different kind of black => refill */
        else if (!a1t_blk_ok && a1t_blank) { a1t_blk_kind = (x5_wm == 1641u) ? 1u : 0u; a1t_fill_blk(); a1t_blk_ok = 1; }
        {   static uint32_t on5p = 2u;   /* 2 = unknown (1st tick) - at camera start the first tick comes only in the live x5 phase (measured) */
            const uint32_t on5 = (lv && !LV_PAUSED && lv_dispsize == 5) ? 1u : 0u;   /* without !RECORDING: during REC the black-start window is NOT renewed (measured: black for the whole clip) */
            if (!on5 || on5p != 1u) a1t_blk_until = now + 8000u;   /* 8 s window from the start of the live x5 phase (also the 1st tick inside it) */
            on5p = on5; }
        a1t_full_ok = (a1a_st == A1A_ON && e3_done >= 2u) ? 1u : 0u;
        if (a1t_zb) {   /* end of black 200 ms after the transition in crop_rec finished (or 2.5 s safeguard) */
            const int dn = &crop_zm_done ? crop_zm_done : 0;
            if ((dn && (int32_t)((uint32_t)dn - a1t_zb_t0) >= 0 && (int32_t)(now - (uint32_t)dn) >= 200) || now - a1t_zb_t0 > 2500u) { a1t_zb = 0; a1t_nzb++; }
        } }
    if (a1a_lst && now - a1a_lst >= 200u && !r0_hold) { a1a_lst = 0; DIAG_EV(LVFIX_EV_A1STOP, now); }   /* R0: during a 1x1 clip only after STOPPED */
    const uint32_t lvok = (lv && !LV_PAUSED && lv_dispsize == 5 && (!RECORDING || r5_keep)) ? 1u : 0u;   /* with R5, a1 also during REC */
    const uint32_t mode = (is_movie_mode() && x5_full(x5_act())) ? 1u : 0u;
    const uint32_t hold = (&crop_a1_hold && crop_a1_hold) ? 1u : 0u;
    if (a1a_st == A1A_ON || a1a_st == A1A_STOP) {
        if (!x5a1_on) { a1a_why |= 64u; a1a_end(now, 1u); return; }   /* engine already stopped by the LV-end hook (dg_hook, e.g. VIDEO -> FOTO) => cleanup only */
        if (e2_state == 3u && !e3_left) {   /* hook finished (e2_finish: routing + window restored) => clean up from the task */
            if (!a1a_why) {   /* stop from a key (lvfix_keypress -> a1e_stop_req): the hook finished before the tick saw kreq (reason 0) => fill in reason + request time */
                a1a_why = (gui_menu_shown() ? 1u : 0u) | (hold ? 2u : 0u) | (a1a_kreq ? 4u : 0u) | (!mode ? 8u : 0u) | ((ps.on && !pa_x5 && !pa_keep) ? 32u : 0u);   /* 32 = player */
                if (!a1a_why) a1a_why = 1024u;
                if (a1a_kreq && a1a_tk) a1a_tsr = a1a_tk;
                a1a_kreq = 0; a1a_tk = 0;
            }
            a1a_end(now, 0u); return;
        }
        uint32_t k = !lvok ? (RECORDING ? 128u : 64u) : (a1a_st == A1A_STOP && now - a1a_tsr > 500u) ? 256u : (a1a_st == A1A_ON && !e3_done && now - a1a_t0 > 4000u) ? 512u : 0u;
        if (k) {
            a1a_why |= k;
            if (!lvok) { api_hw_fast_stop(); a1e_nkill++; } else a1e_kill();   /* LV going away => register writes only; LV running => ser_emergency (+ abort RD) */
            a1a_end(now, 1u); return;
        }
        if (a1a_st == A1A_ON) {
            o4l_tick(now);
            if (!a1a_tf && e3_done) a1a_tf = now;
            uint32_t w = 0u | (hold ? 2u : 0u) | (a1a_kreq ? 4u : 0u) | (!mode ? 8u : 0u) | ((ps.on && !pa_x5 && !pa_keep) ? 32u : 0u)   /* 32 = player */
                       | ((x5_o4(x5a1_wt) && o4_cur == 1u && o4_unf >= 24u) ? 2048u : 0u)   /* R1 RD did not finish 24x => STOP, next session only R2 */
                       | ((r0_hold && !r5_keep) ? 8192u : 0u);   /* R0: clip PREPARING => a1 down before mlv_lite raw_update_params (not with R5) */
            if (w & 2048u) o4_r1bad = 1u;
            if (w) { a1a_why = w; a1a_st = A1A_STOP; a1a_tsr = (a1a_kreq && a1a_tk) ? a1a_tk : now; a1a_kreq = 0; a1a_tk = 0; }
            else if (!a1a_logon && e3_done >= 24u) { a1a_logon = 1; a1a_log_on(now); }
            else if (!a1a_s8180n && e3_done >= 48u) { a1a_s8180n = 1; }   /* HIV state in a1 (native 3.5K 0x80000000, 3.3K 1) */
            else if ((x5_o4(x5a1_wt) || x5a1_wt == 1641u) && !o4_midl && e3_done >= 720u) { o4_midl = 1; DIAG_EV(LVFIX_EV_O4LOG, now); }   /* O4 lines after 30 s (also when it is turned off without a STOP) */
            else if (o4_evp < o4_evn && o4_evp < 12u) { DIAG_EV(LVFIX_EV_O4EV | (int)(o4_evp << 16), now); o4_evp++; }   /* bad frame logged at once */
        }
        if (a1a_st == A1A_STOP) a1e_stop_req();   /* repeat (race with e3_left-- in the hook) */
        return;
    }
    if (!mode) { if (a1a_st != A1A_OFF) a1a_off(); return; }
    if (a1a_st == A1A_OFF) {
        if (!a1a_raw) { raw_lv_request(); a1a_raw = 1; }   /* RAW in LV (ch4) = a1 source; released by a1a_off */
        slw_x5 = 1; slw_max = 0; a1a_slw = 1;   /* slow mode (slw) also in x5 (a1e_begin sets it as well); in the mode the state machine owns it, a1a_off returns 0 */
        a1a_st = A1A_WAIT; a1a_tc = 0; a1a_lvok = 0;
    }
    if (!lvok) { a1a_tc = 0; a1a_lvok = 0; a1a_nfail = 0; if (a1a_st == A1A_FAULT) a1a_st = A1A_WAIT; return; }
    if (!a1a_lvok) { a1a_lvok = 1; a1a_tlv = now; a1a_bb = 0; a1a_bl = 0; a1a_btl = 0; }
    if (a1a_st == A1A_FAULT) return;
    {   const uint32_t wb = 0u | (hold ? 2u : 0u) | (a1a_kreq ? 4u : 0u) | ((ps.on && !pa_x5 && !pa_keep) ? 32u : 0u) | (r0_hold ? 8192u : 0u)   /* the same conditions, bits as in a1a_why */
                         ;   /* RAW is only a start gate (below) */
        if (wb) { a1a_bb |= wb; a1a_bl = wb; a1a_btl = now; a1a_kreq = 0; a1a_tk = 0; a1a_tc = 0; return; } }   /* with the player attached a1 may start again */   /* start also under the menu; R0: not from PREPARING to STOPPED */
    if (!a1a_tc) { a1a_tc = now ? now : 1u; return; }
    const uint32_t st = A1A_SETTLE;   /* 400 ms */
    if ((int32_t)(now - a1a_tc) < (int32_t)st) return;   /* signed (a1a_tc = now ? now : 1 - no risk here, same rule as elsewhere) */
    if (!a1a_rawok()) { a1a_bb |= 0x10000u; a1a_bl = 0x10000u; a1a_btl = now; return; }   /* the settle time already ran in parallel with RAW => RAW is only a start gate (settle not reset; mark bit 0x10000 as in a1a_bb) */
    a1a_sbb = a1a_bb; a1a_sbl = a1a_bl; a1a_sbt = a1a_btl ? a1a_btl - a1a_tlv : 0u; a1a_bb = 0; a1a_bl = 0; a1a_btl = 0;   /* mark for the A1 ON log line */
    a1a_sset = st;
    a1a_begin(now);
}
/* Black cover over the BMP from the live LV phase (x1 after a restart, x5 before a1 - the live O4 phase draws only the left half)
 * until the 3rd a1 frame (it also hides the start flash). Without it 1x1 visibly configures twice: first only the left half, then
 * a flash, then the whole image. A black start in DEV memory is not possible (the LCD reads ch 0x15 up to the end of the O4 output
 * => >= 4.9 MB, ~3.4 MB free). Only in a1 mode (Full), not in REC / PREPARING, player (ps.on - lvplay draws), tester, FAULT;
 * the ML menu and boot screen are not covered (they cover themselves); nothing after the power switch; at most 5 s per episode
 * (a1 did not start => uncover, again only after a new LV / live a1). Switch a1c_on = 0 disables it. */
static void zc_go(uint32_t now, uint32_t cov)   /* ZC1 (rl_task): hand the deferred zoom to crop_rec; cov 1 = our KRYT2 cover is up, 2 = another cover, 0 = none */
{
    const uint32_t k = zc_pend;
    zc_pend = 0; zc_kind = k; zc_td = now; zc_cov = cov; zc_n++;
    if (k >= 3u) { if (&crop_zm_xreq) crop_zm_xreq = (int)k - 2; return; }   /* 3: 10x -> full frame (xreq 1); 4: native 5x -> full frame (xreq 2, HZ5) */
    if (&crop_zm_req) crop_zm_req = (int)k;
    a1a_tk = now | 1u; a1a_kreq = 1;
    if (a1e_on) a1e_stop_req();
}
static void a1c_tick(uint32_t now)
{
    if (FATAL_UP) return;   /* a black cover would erase the fatal message text (the 4 check points include the centre) */
    if (fx_pwr_ev) { lvfix_a1cover = 0; return; }   /* nothing after the power switch, not even drawing */
    if (gui_menu_shown()) { a1c_t0 = 0; lvfix_a1cover = 0; return; }   /* the menu covers itself; the episode (and its limit) restarts after closing */
    const int lvrun = lv && !LV_PAUSED ? 1 : 0;
    const int a1live = (a1a_st == A1A_ON && e3_done >= 3u) ? 1 : 0;
    if (!lvrun || a1live) a1c_cap = 0;
    const int want = a1c_on && is_movie_mode() && x5_full(x5_act()) && lvrun && (lv_dispsize == 5 || lv_dispsize == 1) && !RECORDING && !r0_hold
                     && !ps.on && !ps.ui_lock && a1a_st != A1A_FAULT && !a1live && !a1c_cap;   /* ui_lock = the black Loading screen of the player (xs) covers itself */
    if (want && !a1c_t0) { a1c_t0 = now ? now : 1u; a1c_n++; }
    if (want && (int32_t)(now - a1c_t0) > 5000) { a1c_cap = 1; a1c_ncap++; }   /* limit: a1 did not start */
    lvfix_a1cover = want && !a1c_cap;
    if (lvfix_a1cover) {
        if (bs_active || ky_st) return;   /* boot screen / transition cover (ky_st) cover themselves (the end of the cover goes straight to black) */
        static const short px[4][2] = { { 4, 4 }, { 715, 475 }, { 360, 240 }, { 100, 300 } };
        int bad = 0; for (int k = 0; k < 4 && !bad; k++) if (bmp_getpixel(px[k][0], px[k][1]) != COLOR_BLACK) bad = 1;
        if (bad) { BMP_LOCK( bmp_draw_to_idle(1); bs_fill(COLOR_BLACK); bmp_idle_copy(1, bs_hd()); bmp_draw_to_idle(0); ) a1c_rd++; }   /* on HDMI the whole BMP (bs_fill) */   /* as bs_draw: hidden buffer, then at once */
        return;
    }
    if (a1c_t0) {   /* end of the episode (a1 live / limit / REC / player / other mode) => uncover */
        a1c_last = now - a1c_t0; a1c_t0 = 0;
        if (!bs_active && !ps.on && !ps.ui_lock && !RECORDING) { bs_fill(COLOR_EMPTY); bars_burst(now); }   /* on HDMI the whole BMP */
    }
}

/* -- Canon HW lossless decoder during LV (call sequence as in ML silent/lossless.c, 5D3 1.2.3) --
 * The decoder in LV = permanent lock (RD0A/WR02/WCon0/9:0 are held by LV) => own ResLock {WR21, RD2B, RCon53|5, 23:0, 5:1b, 5:11, 5:1e},
 * TryLock (non-blocking 0xFF2958CC), overwrite MEM(0x31314/24/28), Setup (Lock returns 1), SetEDmac(0x21) with a pitch of 3640 B
 * (= PLAY source geometry), Start, semaphore with 500 ms timeout, ALWAYS Cleanup, restore MEM. Only with raw OFF (memory + WCon0
 * shared with RAW). */
void PauseLiveView(void); int ResumeLiveView(void);
typedef struct { void *address; int depth_type, is_not_16bpp, x_2, x_1, x_mul, y_2, ysize_raw, y_mul; } dec_args_t;
#define DEC_SETUP   ((void (*)(dec_args_t *, void (*)(int *), void (*)(int *), int *, int *))0xFF3D3F04u)
#define DEC_START   ((int (*)(struct memSuite *))0xFF3D3FCCu)
#define DEC_CLEANUP ((int (*)(void))0xFF3D4130u)
#define RES_TRYLOCK ((int (*)(void *))0xFF2958CCu)
#define D_PITCH 3640u
#define D_ROWS  2342u
static struct semaphore *dec_sem = 0; static void *dec_lock = 0; static volatile uint32_t dec_done_t = 0, dec_rd_n = 0, dec_done_n = 0;
/* MMIO sampling during decode (paused vs live LV) - what changes / differs in LV */
static int dec_samp = 0;
#define SMP_N 112
static uint32_t smp_reg(int i) { return i < 64 ? 0xC0F37000u + 4u * (uint32_t)i : i < 96 ? 0xC0F08080u + 4u * (uint32_t)(i - 64) : 0xC0F05000u + 4u * (uint32_t)(i - 96); }
static uint32_t smp_f[SMP_N], smp_mn[SMP_N], smp_mx[SMP_N], smp_ch[SMP_N], smp_pass = 0;
static void dec_done_cbr(int *c) { dec_done_t = (uint32_t)get_us_clock(); dec_done_n++; give_semaphore(dec_sem); }
static void dec_read_cbr(int *c) { dec_rd_n++; }
static volatile uint32_t dec_mask, dec_wrp, dec_wrr, dec_rdp, dec_rdr;
/* Where the decoder really wrote (the RAW of the displayed slot was 0/0/0 and the LCD black although the decoder reported OK after
 * a full 48 ms): target, WR channel, WR pointer after SetEDmac (before START) and after completion, WR state; + TryLock attempts /
 * time (overhead inside dec_live). Behaviour unchanged. */
static volatile uint32_t dec_dst, dec_wrch_used, dec_wrp0, dec_tl_n, dec_tl_us;
/* Restoring the read connection C0F050F4 after decode and restoring RABBIT C0F13050/54/100/104/108/10C before Cleanup had no
 * effect on empty recordings after playback; the fix is in lvplay (Pause/Resume LV at the end of a session). Only diagnostics
 * remain: RABBIT shadow before Setup / after decode (rb71_*) and counters 0x4F320.. (rc72_*), session summary in BOOTFIX (DBG only).
 * Ghidra: decoder Setup (FUN_ff3d4248) writes 13050=0x10, 13054=0, 13100=0x10, 13104=1, 13108=0, 1310C=0; Cleanup (ff420508)
 * restores only 13048/130FC/13060. RABBIT/JP57 blocks outside the lock must NOT be read directly (freeze) - only the shamem_read shadow. */
/* Power/lock counters of the block in RAM 0x4F320.. (different in an empty REC than in a good one: rc4f328 2(1), rc4f330 20(17))
 * before Setup and after Cleanup of each decode - does the decode leave the counter different? Session summary to BOOTFIX
 * (written only after ser_flush). */
static uint32_t rc72_pre[16], rc72_post[16]; static volatile uint32_t rc72_dec = 0, rc72_leak = 0;
void enter_play_mode(void); void exit_play_qr_mode(void); void force_liveview(void); int is_play_mode(void);
/* own = own lock + RD2B/WR21 (otherwise exactly as ML mlv_play: Canon lock + RD0A/WR2, but locked with TryLock => cannot get stuck);
 * pitch = 0 => pitch from Setup (W*14/8), otherwise SetEDmac(WR) with off1b = pitch - xb */
static uint32_t dec_rdch = 0x2Bu, dec_wrch = 0x21u;   /* channels for own = 1 */
static int dec_full = 0; static uint32_t dec_w37074 = 0;
/* shadows after Setup (C0F37000-373FC, C0F08000-085FC, C0F13000-130FC) + applying the {reg,val} list right after Setup */
#define SN_N 704
static uint32_t sn_reg(int i) { return i < 256 ? 0xC0F37000u + 4u * (uint32_t)i : i < 640 ? 0xC0F08000u + 4u * (uint32_t)(i - 256) : 0xC0F13000u + 4u * (uint32_t)(i - 640); }
static uint32_t *dec_snap = 0; 
static uint32_t dec_ap_r[SN_N], dec_ap_v[SN_N]; static int dec_ap_n = 0;   /* own lock = Canon list including WCon0 (0x20000) and 9:0 (0x90000, block 2) */
static uint32_t p0v[3][4];   /* P0: shadow of 5008/5010/521C + MEM(0x4F328) before / after Setup / after Cleanup */
static void p0_take(int k) { p0v[k][0] = (uint32_t)shamem_read(0xC0F05008u); p0v[k][1] = (uint32_t)shamem_read(0xC0F05010u); p0v[k][2] = (uint32_t)shamem_read(0xC0F0521Cu); p0v[k][3] = MEM(0x4F328u); }
static void *dec_lk[4]; static uint32_t dec_lk_key[4];
static void *ser_lock_for(uint32_t rd, uint32_t wr)   /* own ResLock for a channel pair (cached) */
{
    uint32_t key = rd << 8 | wr | (dec_full ? 0x10000u : 0u);
    for (int i = 0; i < 4; i++) if (dec_lk[i] && dec_lk_key[i] == key) return dec_lk[i];
    for (int i = 0; i < 4; i++) if (!dec_lk[i]) {
        uint32_t ids[9] = { edmac_channel_to_index(wr), 0x10000u | edmac_channel_to_index(rd), MEM(0x31D9Cu) ? 0x30035u : 0x30005u, 0x230000u, 0x5001Bu, 0x50011u, 0x5001Eu, 0x20000u, 0x90000u };
        dec_lk[i] = CreateResLockEntry(ids, dec_full ? 9 : 7); dec_lk_key[i] = key; return dec_lk[i];
    }
    return 0;
}
static int ser_decode(uint8_t *src_unc, uint32_t src_sz, uint8_t *dst_unc, uint32_t W, uint32_t H, int own, uint32_t pitch, uint32_t *t_us, int *err_out, int *tl_out, uint32_t *lk_out)
{
    if (!dec_sem) dec_sem = create_named_semaphore("ser_dec", 0);
    if (own == 1) dec_lock = ser_lock_for(dec_rdch, dec_wrch);
    p0_take(0);
    *t_us = 0; *err_out = 0; *tl_out = -99; *lk_out = 0;
    if (!dec_sem || (own == 1 && !dec_lock)) return -10;
    if (MEM(0x31318u) != 0u) return -11;                       /* decoder is not idle (state +0x14) */
    struct memSuite *su = CreateMemorySuite(src_unc, (src_sz + 0xFFFu) & ~0xFFFu, 0);
    if (!su) return -12;
    void *lock = own == 1 ? dec_lock : (void *)MEM(0x31314u);
    uint32_t tlt0 = (uint32_t)get_us_clock(); int tl = -1, tk = 0;
    for (; tk < 50; tk++) { tl = RES_TRYLOCK(lock); if (tl == 0 || tl == 1) break; msleep(1); }
    dec_tl_n = (uint32_t)tk; dec_tl_us = (uint32_t)get_us_clock() - tlt0;
    *tl_out = tl;
    if (tl != 0 && tl != 1) { DeleteMemorySuite(su); return -13; }
    uint32_t m14 = MEM(0x31314u), m24 = MEM(0x31324u), m28 = MEM(0x31328u);
    if (own == 1) { MEM(0x31314u) = (uint32_t)dec_lock; MEM(0x31324u) = dec_rdch; MEM(0x31328u) = dec_wrch; }
    if (own == 2) MEM(0x31328u) = dec_wrch;   /* Canon lock + RD 0x0A, only the WR channel */
    uint32_t wr = MEM(0x31328u), rd = MEM(0x31324u);
    uint32_t wb = (wr >> 4 == 0 ? 0xC0F04000u : wr >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((wr & 0xFu) << 8);
    uint32_t rb = (rd >> 4 == 0 ? 0xC0F04000u : rd >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((rd & 0xFu) << 8);
    dec_dst = (uint32_t)dst_unc; dec_wrch_used = wr;
    uint32_t rc_pre[16]; for (int k = 0; k < 16; k++) rc_pre[k] = MEM(0x4F320u + 4u * (uint32_t)k);   /* counters 0x4F320.. before decode */
    dec_args_t a = { dst_unc, 4, 1, 0, (int)W, 0, 0, (int)H, 0 };
    int ctx = 0, err = 0;
    dec_rd_n = 0;
    DEC_SETUP(&a, dec_read_cbr, dec_done_cbr, &ctx, &err);
    if (dec_w37074) EngDrvOut(0xC0F37074u, dec_w37074);   /* LV value right after Setup */
    if (dec_snap) for (int i = 0; i < SN_N; i++) dec_snap[i] = (uint32_t)shamem_read(sn_reg(i));   /* shadow after Setup */
    for (int i = 0; i < dec_ap_n; i++) EngDrvOut(dec_ap_r[i], dec_ap_v[i]);                      /* apply the {reg,val} list */
    if (pitch) {
        static struct edmac_info inf; memset(&inf, 0, sizeof(inf));
        inf.xb = W * 14u / 8u; inf.off1b = pitch - inf.xb; inf.yb = H - 1u;
        SetEDmac(wr, dst_unc, &inf, 0);
    }
    p0_take(1);
    dec_wrp0 = MEM(wb + 8u);   /* WR pointer just before START */
    uint32_t t0 = (uint32_t)get_us_clock();
    DEC_START(su);
    int r;
    if (dec_samp) {
        uint32_t n0 = dec_done_n; smp_pass = 0;
        for (int i = 0; i < SMP_N; i++) { uint32_t v = MEM(smp_reg(i)); smp_f[i] = smp_mn[i] = smp_mx[i] = v; smp_ch[i] = 0; }
        uint32_t last[SMP_N]; for (int i = 0; i < SMP_N; i++) last[i] = smp_f[i];
        while (dec_done_n == n0 && (uint32_t)get_us_clock() - t0 < 400000u) {
            for (int i = 0; i < SMP_N; i++) { uint32_t v = MEM(smp_reg(i)); if (v < smp_mn[i]) smp_mn[i] = v; if (v > smp_mx[i]) smp_mx[i] = v; if (v != last[i]) { smp_ch[i]++; last[i] = v; } }
            smp_pass++;
        }
        r = take_semaphore(dec_sem, 200);
    } else r = take_semaphore(dec_sem, 500);
    uint32_t t1 = (uint32_t)get_us_clock();
    dec_mask = MEM(0x3131Cu); dec_wrp = MEM(wb + 8u); dec_wrr = MEM(wb); dec_rdp = MEM(rb + 8u); dec_rdr = MEM(rb);
    DEC_CLEANUP();
    {   int lk = 0;   /* counters 0x4F320.. after Cleanup */
        for (int k = 0; k < 16; k++) { uint32_t v = MEM(0x4F320u + 4u * (uint32_t)k); if (v != rc_pre[k]) lk = 1; if (!rc72_dec) { rc72_pre[k] = rc_pre[k]; rc72_post[k] = v; } }
        rc72_leak += (uint32_t)lk; rc72_dec++; }
    MEM(0x31314u) = m14; MEM(0x31324u) = m24; MEM(0x31328u) = m28;
    p0_take(2);
    *lk_out = ((uint32_t *)lock)[1];                              /* 2 = locked, 3 = free */
    DeleteMemorySuite(su);
    *t_us = r == 0 ? dec_done_t - t0 : t1 - t0; *err_out = err;
    return r;
}

/* -- decode in LIVE LV -- */
/* Registers restored after decode from the shadow (the last one, 0521C, is only read, not restored).
 * C0F085B0 (PACK32_ILIM = upper clip of LV RAW) is NOT restored: the shadow holds a value around black => the 1st REC after the
 * player was empty (constant frame, 5 b/px) and only Pause/Resume fixed it (block 4 reset). The decoder leaves 0x3FFF = the Canon
 * value (photo path, ROM); the LV list does not write 085B0. Measured: full REC without Pause/Resume. */
static const uint32_t dlv_r[8] = { 0xC0F08094u, 0xC0F08264u, 0xC0F08268u, 0xC0F082BCu, 0xC0F37014u, 0xC0F37074u, 0xC0F370A4u, 0xC0F0521Cu };
static void dec_sup_build(uint32_t *d, uint32_t rom)
{
    uint32_t *b = (uint32_t *)rom; int n = 0;
    for (int q = 0; q < 30 && b[2*q] != 0xFFFFFFFFu && n < 60; q++) {
        int ex = (b[2*q] == 0xC0F08090u);
        if (dlv_excl) for (const uint32_t *xp = dlv_excl; *xp; xp++) if (b[2*q] == *xp) ex = 1;
        if (!ex) { d[n++] = b[2*q]; d[n++] = b[2*q+1]; }
    }
    d[n] = 0xFFFFFFFFu; d[n + 1] = 0;
}
static int ser_dec_live(uint8_t *src_unc, uint32_t sz, uint8_t *dst_unc, uint32_t W, uint32_t H, uint32_t pitch, uint32_t *tus)   /* decode in live LV, 1 = OK */
{
    static int built = 0; if (!built) { dec_sup_build(dec_sup_stop, 0xFF95C360u); dec_sup_build(dec_sup_start, 0xFF95C2F8u); built = 1; }
    uint32_t sv[8]; for (int q = 0; q < 8; q++) sv[q] = (uint32_t)shamem_read(dlv_r[q]);
    uint32_t bf0 = (uint32_t)shamem_read(0xC0F08BF0u);
    dec_ap_r[0] = 0xC0F08BF0u; dec_ap_v[0] = 0u; dec_ap_n = 1;
    dec_x5 = (pa_x5 || hg == &hg_x5 || lv_dispsize == 5) ? 1u : 0u;   /* in x5 different STOP/START lists (x1 path unchanged: dec_x5 0) */
    dec_sup = 1u; dec_w37074 = 0; dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 0;
    if (dec_x5 && pa_x5) pa_wr6n[1]++;   /* always WR 0x21; WR 0x21 is shared with the R copy (0x1D->0x21) => during decode (45 ms) the copy waited for the lock => the right half tore */
    int err, tl; uint32_t lk;
    int dr = ser_decode(src_unc, sz, dst_unc, W, H, 1, pitch, tus, &err, &tl, &lk);
    EngDrvOut(0xC0F08BF0u, bf0); dec_ap_n = 0;
    for (int q = 0; q < 7; q++) EngDrvOut(dlv_r[q], sv[q]);
    dec_sup = 0; dec_x5 = 0;
    if (dr == 0 && dec_mask == 0u) return 1;
    return dr ? dr : -100;
}
/* LOCK AFTER RECORDING: REC right after the previous clip was sometimes broken (ASSERT mlv_lite.c:3907 slots[].size <
 * max_frame_size = a frame with bad RAW data inflates during compression). A new clip must not start into the unfinished end of
 * the previous one (mlv_lite cleanup + Resume LV, memory reallocation, FIRE restore). The record key (LV/REC) is swallowed for that
 * time (lvfix runs before mlv_lite - modules load in alphabetical order, module.c), message via NotifyBox (no NotifyBoxHide:
 * hide = flash). The limit is a safeguard, never permanent. Released by REC_READY below (state based, not a fixed minimum;
 * measured cover 1x3 2.0 s, 3x3 3.6 s, 1x1 2.3-3.1 s instead of 5.9 s). */
#define RR_TEXT "Saving..."   /* TODO: replace with an icon */
/* REC_READY is derived from state, not from a fixed time. A fixed 6 s wait was empirical; everything that must finish after
 * a clip now has its own signal:
 *   MLV  mlv_lite finished the clip end = cbr STOPPED for the last PREPARING (slot flush, SD writer, free_buffers, bits, UI,
 *        Resume LV, RAW_IDLE) [+ export mlvl_rec_state: not FINISHING, SD writer not running (30 s timeout), no Movie Restart
 *        pending]; otherwise mlv_lite ignores the REC key anyway (it starts only from IDLE)
 *   MEM  memory is back after REC: the ShootTask reallocation (lv 0 -> 1 via Pause/Resume) finished = mlvl_mem[10] != 0, or
 *        the attempt ran (mlvl_mem[0] differs from the value at STOPPED) [+ export: no reallocation pending]. REC before it
 *        would run a second reallocation in PREPARING under the slots.
 *   LV   LV running, not paused, no lv_bounce
 *   FIRE pr_state: with pr_state 1, healthy frames of the epoch (rr_fire_fast) no longer hold it (the pr_state logic finishes
 *        and reinits on its own if needed)
 * Logs are not a member: concurrency of our FIO with mlv_lite is guarded by fio_ok (during REC, r0_hold, 6 s after the REC key);
 * the LVR / R0 / KRYT2 log line is only postponed (r0_lost).
 * The REC cover (KRYT2) ends only at REC_READY and LV assembled (lvfix_kryt.inc); under the cover kryt_keylock swallows keys,
 * outside the cover rr_busy does (lvfix_keypress). */
#define RR_CAP_MS     15000u   /* cap (safety limit) */
#define RR_CAP_FIN_MS 35000u   /* cap while mlv_lite has not finished the clip end (SD writer up to 30 s); mlv_lite would not start REC anyway (key only from RAW_IDLE) */
#define RR_FIRE_N     12u      /* full develop frames in a row (12 / 23.976 fps = 0.5 s) instead of the 1 s window of pr_state (2.2 s) */
extern int mlvl_rec_state(void) __attribute__((weak));   /* mlv_lite: bits 0-2 RAW state, 8 SD writer, 16 Movie Restart pending, 32 reallocation pending, 64 memory held */
static int rr_fire_fast(void)   /* = fire_healthy without the 1 s window: armed, live, n full in a row, frame < 100 ms and >= FIRE_FULL_MIN fps since epoch start (e2f, STOP hook) */
{
    if (!lvfix_fire_run_ok((int)RR_FIRE_N)) return 0;
    const uint32_t n = e2f_nfr, dt = e2f_tl - e2f_t0;   /* frames of the epoch, us from the 1st frame of the epoch to the last */
    return n > RR_FIRE_N && dt <= (n - 1u) * (1000000u / FIRE_FULL_MIN);
}
static uint32_t rr_why(uint32_t now)   /* REC_READY: 0 = ready, otherwise RRW_* mask (RAM reads only; called from keys, rl_task and ctl_task) */
{
    uint32_t w = 0;
    if (rr_recend && now - rr_recend < RR_CAP_FIN_MS) {   /* episode after the clip end */
        if (rr_raw) {
            const int st = &mlvl_rec_state ? mlvl_rec_state() : -1;
            if ((int32_t)(rr_ns - rr_npl) < 0 || (st >= 0 && ((st & 7) == 3 || (st & 0x18)))) w |= RRW_MLV;   /* STOPPED missing / FINISHING / SD writer / Movie Restart */
            else if ((&mlvl_mem[0] && !mlvl_mem[10] && mlvl_mem[0] == rr_m0) || (st >= 0 && (st & 0x20))) w |= RRW_MEM;   /* reallocation after REC not done yet / pending */
        }
        if (!lv || LV_PAUSED || lb_ph) w |= RRW_LV;
    }
    if (pr_state && lv && !LV_PAUSED && !(pr_state == 1u && rr_fire_fast())) w |= RRW_FIRE;   /* pr_state: FIRE recovery after LV start */
    return w;
}
static int rr_busy(uint32_t now)   /* 1 = camera not ready after REC => swallow REC / LV key, keep the REC cover; the single source of truth (cover, key lock, keys, OSD) */
{
    if (RECORDING || !is_movie_mode()) return 0;   /* nothing during REC (stopping a clip is never blocked), nothing outside movie mode */
    const uint32_t w = rr_why(now);
    if (!w) return 0;
    if (w & RRW_FIRE) return 1;                                                  /* pr_state holds as before (own cap 10 s / 3 reinits) */
    return now - rr_recend < ((w & RRW_MLV) ? RR_CAP_FIN_MS : RR_CAP_MS);        /* cap = safety limit (rr_tick: RRS_END 2, RRS_NCAP) */
}
static int rr_saving(uint32_t now)   /* lock holds the clip end (not only pr_state after LV start); the single place for the cap */
{
    return rr_recend && now - rr_recend < RR_CAP_FIN_MS && rr_busy(now);
}
static void rr_tick(uint32_t now)   /* rl_task before kryt_tick (not called after the power switch); episode state into lvfix_rrs, RAM only, no FIO */
{
    volatile uint32_t *r = lvfix_rrs;
    if (rr_recend != r[RRS_T0]) {   /* new episode = clip end */
        for (int k = RRS_T0; k < RRS_NCAP; k++) r[k] = 0;
        r[RRS_EP]++; r[RRS_T0] = rr_recend; r[RRS_RAW] = rr_raw;
    }
    if (!rr_recend || r[RRS_END]) return;
    if (RECORDING) { r[RRS_END] = 3u; r[RRS_REL] = now | 1u; return; }   /* new clip before release (Movie Restart / external start) */
    const uint32_t w = rr_why(now);
    if (!rr_raw || (int32_t)(rr_ns - rr_npl) >= 0) {   /* members only after STOPPED (for a RAW clip) */
        if (!r[RRS_STOP]) r[RRS_STOP] = rr_raw ? rr_stop_t : now | 1u;
        if (!(w & RRW_MEM) && !r[RRS_MEM]) r[RRS_MEM] = now | 1u;
        if (!(w & RRW_LV) && !r[RRS_LV]) r[RRS_LV] = now | 1u;
        if (!r[RRS_FFAST] && (!lvfix_on || rr_fire_fast())) r[RRS_FFAST] = now | 1u;
        if (!r[RRS_PR0] && !pr_state) r[RRS_PR0] = now | 1u;
    }
    if (w) r[RRS_WHY] = w;
    if (!rr_busy(now)) {
        r[RRS_REL] = now | 1u; r[RRS_END] = w ? 2u : 1u;
        if (w) r[RRS_NCAP]++;
        r[RRS_MST] = &mlvl_rec_state ? (uint32_t)mlvl_rec_state() : 0xFFFFFFFFu;
    }
}
#include "lvfix_kryt.inc"   /* KRYT2: dynamic cover of transitions into LV (automatic inputs REC / LV / RESUME) */
/* REC hang monitor (reads only, writes nothing). In 1x3 a REC start could hang: time does not run, "busy", REC cannot be
 * stopped => battery pull; no log is written. It draws ONLY in the hang state (periodic drawing during REC = ASSERT):
 *   A start: record key outside REC and RECORDING still 0 after 4 s      B frames: RECORDING, but no STOP list for 2 s (sw_n stalls)
 *   C stop:  key during REC and RECORDING still 1 after 6 s
 * Lines: GUI/lock state, frame counters and lvfix actions at clip start, ch4/develop, SD lock + FIO guard.
 * The "HANG" text is drawn only with the debug kit (lvfix_dbgkit), prod draws nothing; the state machine (hm_kt/hm_ks = FIO
 * guard window in fio_ok) always runs. hm_step never writes to a file. */
static volatile uint32_t hm_ks = 0, hm_sw0 = 0, hm_lk = 0;   /* last record key + episode written to the log */
static void hm_key(unsigned int key)   /* from lvfix_keypress, only after the "Saving" lock (a swallowed press is not counted) */
{
    if (key != MODULE_KEY_LV && key != MODULE_KEY_REC) return;
    uint32_t now = (uint32_t)get_ms_clock();
    hm_lk = key;
    if (RECORDING) hm_ks = now ? now : 1u;          /* stop */
    else { hm_kt = now ? now : 1u; hm_ks = 0; }     /* start (also opens the 6 s FIO guard window) */
    hm_sw0 = sw_n;
}
static void hm_step(uint32_t now)   /* end of the key guard window (hm_kt / hm_ks read by fio_ok); the HANG text and its log line are in the kit (hm_draw) */
{
    DIAG_EV(LVFIX_EV_HM, now);
    if (RECORDING && hm_kt) hm_kt = 0;               /* start happened */
    if (!RECORDING && hm_ks) hm_ks = 0;              /* stop happened */
}
/* Preview freeze monitor (D). In 1x3 LV could freeze on its own after a few good clips (mosaic + scattered halves); the REC
 * monitor saw nothing (outside REC) and the camera could not be switched off => battery pull. The LVG monitor (wd_step) is
 * log-only with the debug kit. Runs in ctl_task (50 ms, independent of rl_task, which can hang in lv_bounce under
 * gui_uilock(EVERYTHING)). Counters come from cumulative values (sw_n, ser_cf, hd_n), not from wd_step.
 * D = 1x3 LV outside REC/menu/player/intro screen, for 3 s in a row: STOP lists stall, or < 1/2 of frames develop full,
 * or the image fingerprint stalls (wd_frozen), or rl_task without heartbeat for 3 s. Draws once per 500 ms; rl_task (if
 * alive) appends the state + registers differing from the reference (bs_regs_log) to BOOTFIX.TXT once after 5 s; only
 * outside REC (fio_ok). */
static volatile uint32_t rl_beat = 0, hd_since = 0, hd_log = 0, hd_shown = 0;
static char hd_line[5][96];
/* Time line once per second (30 s ring) for freezes after the ML menu: just opening and closing the ML menu (no change =>
 * crop_rec does not restart LV) could break the image; fz 1 at 25 full fps, FIRE registers = reference, ch4 then "keeps
 * running" (RAW cannot be stopped). On a freeze the ring is written to BOOTFIX: menu/GUI mode, lv/pause, sw/full per s, fz,
 * ch4 state/pointer/size (C0F04410 yb<<16|xb), 6804. */
#define HT_N 30
typedef struct { uint32_t t, ch4st, ch4p, ch4sz, r6804; uint16_t sw, full; uint8_t menu, gm, lvp, fz, lcd, dvd, s13, s14, r13, r14, m18, c13, c14; uint32_t p13, p14, h18; uint16_t lmax; } ht_t;   /* lcd, dvd per s; 0x13/0x14 stalls per s, pointer of 0x13 */
static ht_t ht[HT_N]; static volatile uint32_t ht_n = 0;
static void hm_lv_step(uint32_t now)
{
    static uint32_t t1 = 0, sw1 = 0, cf1 = 0, hd1 = 0, sws = 0, cfs = 0, hds = 0, drawn = 0, bad_since = 0, dd1 = 0, a1 = 0, c1 = 0;
    if (now - t1 >= 1000u) { sws = sw_n - sw1; cfs = ser_cf - cf1; hds = hd_n - hd1; sw1 = sw_n; cf1 = ser_cf; hd1 = hd_n; t1 = now;
        ht_t *e = &ht[ht_n % HT_N]; ht_n++;
        e->t = now; e->ch4st = MEM(0xC0F04400u); e->ch4p = MEM(0xC0F04408u); e->ch4sz = MEM(0xC0F04410u); e->r6804 = (uint32_t)shamem_read(0xC0F06804u);
        e->sw = (uint16_t)sws; e->full = (uint16_t)cfs; e->menu = (uint8_t)gui_menu_shown(); e->gm = (uint8_t)MEM(0x26574u);   /* CURRENT_GUI_MODE (platform/5D3.123/consts.h, Canon RAM) */
        e->lvp = (uint8_t)((lv ? 1 : 0) | (LV_PAUSED ? 2 : 0) | (RECORDING ? 4 : 0)); e->fz = (uint8_t)(wd_frozen | (fz_half << 1));   /* 8 = lcd being measured (DIAG only) */
        e->lcd = 0; e->dvd = (uint8_t)(fx36_dvd - dd1); dd1 = fx36_dvd;
        e->s13 = (uint8_t)(fx37_s13 - a1); e->s14 = (uint8_t)(fx37_s14 - c1); a1 = fx37_s13; c1 = fx37_s14; e->p13 = MEM(0xC0F26308u);
        pyr_rep_s = e->s13;   /* health criterion */
        if (pyr_rep_s > PYR_REP_MAX && !RECORDING && !rr_saving(now)) pyr_bad_s++; else pyr_bad_s = 0;   /* not during REC / saving after REC */
        e->r13 = 0; e->r14 = 0; e->m18 = 0; e->c13 = 0; e->c14 = 0;   /* counters without a writer removed */
        e->lmax = 0;   /* lat_smax_s without a writer removed */
        e->p14 = MEM(0xC0F26408u); e->h18 = MEM(0xC0F26808u); }   /* bit0 whole, bit1 top, bit2 bottom */
    uint32_t rl_age = rl_beat ? now - rl_beat : 0;
    int scope = lvfix_on && lv && !RECORDING && !LV_PAUSED && !gui_menu_shown() && !ps.on && !ser_on && !bs_active && lv_dispsize == 1;
    int bad = scope && (sws == 0u || cfs * 2u < sws || wd_frozen || fz_half || rl_age >= 3000u);   /* also half of the image */
    if (!bad) { bad_since = 0; if (hd_since) { hd_since = 0; hd_log = 0; if (hd_shown && !gui_menu_shown()) bmp_fill(COLOR_EMPTY, 0, 60, 720, 150); hd_shown = 0; } return; }
    if (!bad_since) bad_since = now ? now : 1u;
    if (now - bad_since < 3000u) return;
    if (!hd_since) hd_since = bad_since;
    if (now - drawn < 500u) return;
    drawn = now; hd_shown = DBG(DBG_OSD) ? 1 : 0;   /* "LV FREEZE" text only with the debug kit (On-screen stats) */
    uint32_t dev = MEM(0x39960u + 4u), s50 = 0xFFu, s4c = 0xFFu;
    if (dev >= 0x1000u && dev < 0x20000000u) { s50 = MEM(dev + 0x50u); s4c = MEM(dev + 0x4Cu); }
    char d[64]; int n = 0; d[0] = 0;
    if (wd_have) for (int i = 0; i < WD_NR && n < 48; i++) { uint32_t v = (uint32_t)shamem_read(wd_reg[i]);
        if (v != wd_good[i]) n += snprintf(d + n, sizeof(d) - n, " %x:%x", (unsigned)(wd_reg[i] & 0xFFFFFu), (unsigned)v); }
    snprintf(hd_line[0], sizeof(hd_line[0]), "%s LV FREEZE %ds rl %dms lb %d/%d", LVFIX_BUILD, (int)((now - hd_since) / 1000u), (int)rl_age, (int)lb_ph, (int)lb_n);
    snprintf(hd_line[1], sizeof(hd_line[1]), "sw/s %d full/s %d hd/s %d rows %d fz %d half %d", (int)sws, (int)cfs, (int)hds, (int)dv_lastrows, (int)wd_frozen, (int)fz_half);
    snprintf(hd_line[2], sizeof(hd_line[2]), "lvg %d have %d n %d why %d bad %d | pr %d", lvg_eff(), (int)wd_have, (int)wd_n, (int)wd_why, (int)wd_badrun, (int)pr_state);
    snprintf(hd_line[3], sizeof(hd_line[3]), "ch4 %x p %x sz %x 0A %x 6804 %x SD %x/%x", (unsigned)MEM(0xC0F04400u), (unsigned)MEM(0xC0F04408u), (unsigned)MEM(0xC0F04410u),
             (unsigned)MEM(0xC0F04A08u), (unsigned)shamem_read(0xC0F06804u), (unsigned)s50, (unsigned)s4c);
    snprintf(hd_line[4], sizeof(hd_line[4]), "diff%s", wd_have ? (n ? d : " none") : " (wd not learned)");
    int fnt = FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK);
    if (hd_shown) for (int k = 0; k < 5; k++) bmp_printf(fnt, 0, 60 + 24 * k, "%s            ", hd_line[k]);
}

/* Passive recon, debug kit only. Measured: the heavy pyramid state (frame repeats ~12/s) toggles in 1x3 WITHIN one session
 * after 30-90 s (342, 89, 371, 255, 99, 17, 12, 388... repeats / 30 s) => it is not latched at boot, a restart does not help.
 * Goal: a continuous per-second time series around the moment of the toggle: STOP->START window (max, mean, count > 2.6 ms
 * and > 2.7 ms), pyramid/s, K1 (popcount of the skip history ctx+0x2C), K3 (SSLT delta/s), temperature (raw efic_temp),
 * flags (REC, menu, 1x3 idle). No switch, no extra hook (window: only 2 RAM additions in the existing hd_start_note).
 * Lines to BOOTFIX every 100 s (only when ab1_okf), format 't_s:max/mean/o26/late/pyr/k1/k3/tmp/fl' (fl: 1 REC, 2 menu,
 * 4 idle 1x3, 8 dispsize 1). */
#define TSR_N 256
typedef struct { uint32_t t; uint16_t om, mean; uint8_t o26, late, pyr, k1, k3, tmp, fl, pad; } tsr_e;
static tsr_e *tsr_r;   /* pool */
#define TSR_BUF_SZ 5400
static char *tsr_buf;   /* pool */
/* By design the Canon focus box behaves as in the original firmware, except while OUR overlay is shown (intro, black cover,
 * resolution change / LV restart, message), where it would fight with our image. In those states the half-shutter is not
 * passed to Canon (the box is not drawn); ML menu and REC untouched (the menu has no box, the original has none in REC).
 * Flag + counter only (no blocking in the key hook). */
static volatile uint32_t lvfix_hs_blk = 0;
/* Passive probe: the Canon "Creative picture" dialog (GUI 86) could flash when switching clips in the player.
 * The Canon GUI 86 dialog reaches the BMP only through the compositor while the gate MEM(0x32334+0x2C) == 0, and ROM never
 * opens that gate => ML opens it.
 * (1) Each MLEV_REDRAW (-7) in the raw cbr: the core _redraw_do already ran (handle_tricky_canon_calls BEFORE modules) and
 *     returns the gate to its original value => state after = state before.
 *     L1 = GUI 86 + menu closed + enable not patched + gate closed (A: _redraw_do temporarily opened it and drew 86),
 *     L0 = the same with the gate open (B), P = 86 and enable patched (Loading xs / Applying cm_ov, protected),
 *     M = 86 in ML menu, N = other GUI mode; times of the last 4 L (ms since power-on).
 * (2) kib_ov_tick: GUI 86 + menu closed + gate open (B permanently) => samples, longest run, last time.
 * BOOTFIX line "CR86" on change of L1/L0/FBW (cap 30). RAM reads only (no blocking in the hook), nothing after the power switch. */
volatile uint32_t lvfix_cr86[16] = { 0 };   /* 0 L1, 1 L0, 2 P, 3 M, 4 N, 5..8 last L times, 9 FBW samples, 10 FBW longest run ms, 11 FBW last t,
                                             * 12 gate openings by the core, 13 of them at GUI 86 outside menu, 14 last t (13), 15 reserved */
static uint32_t cr86_li = 0;
#define CR86_GM() (*(volatile int *)0x26574)   /* 5D3 consts.h CURRENT_GUI_MODE (= lvplay PL_GUIMODE; measured 86 for the whole session) */
int canon_gui_front_buffer_disabled(void);
static unsigned int lvfix_keypress_raw(unsigned int raw)
{
    const struct event *e = (const struct event *)raw;
    if (!e || e->param != -7 || fx_pwr_ev) return 1;   /* only MLEV_REDRAW (gui-common.h); everything else passes unchanged */
    const int gm = CR86_GM(), mn = gui_menu_shown() ? 1 : 0, pt = MEM((uint32_t)&canon_gui_enable_front_buffer) == 0xE12FFF1Eu, fb = canon_gui_front_buffer_disabled();
    const int k = gm != 86 ? 4 : pt ? 2 : mn ? 3 : fb ? 0 : 1;
    lvfix_cr86[k]++;
    if (k <= 1) lvfix_cr86[5u + (cr86_li++ & 3u)] = (uint32_t)get_ms_clock();
    return 1;
}
static void zm2_enter(void)   /* entering the user magnifier from x1 (zoom key or half-shutter zoom): hide the ML bars at once (flags only) */
{
    int x1 = 0, x2 = 720, y1 = 0, y2 = 480; get_movie_cropmarks_rect(&x1, &x2, &y1, &y2);
    zm2_y1 = y1; zm2_y2 = y2; lvinfo_zoom_hide = 1; zm2_t = (uint32_t)get_ms_clock() | 1u; zm2_clr = 1;
}
static unsigned int lvfix_keypress(unsigned int key)   /* "Saving" lock + REC hang monitor; player keys are handled by lvplay (runs after lvfix) */
{
    if (ia_on && !ia_key && key) { ia_key = 1; return 0; }   /* alternate intro page: any key ends it (flag only) */
    if (lvfix_photo_gate && !is_movie_mode())   /* photo mode: covers, "Saving", REC guards and zoom logic are for movie LV (their state is not tracked here); only the intro screen keeps keys */
        return (key && !kl_unpress(key) && bs_active && !RECORDING && !gui_menu_shown()) ? 0 : 1;
    if (ps.on || (ps.ui_lock && key)) return 1;   /* player session / Loading screen: keys belong to lvplay */
    {   const int kl = key && !kl_unpress(key) ? kryt_keylock() : 0;   /* key lock: KRYT2 cover + intro screen + a1c */
        if (kl) { if (kl == 1) ky_keys++; kl_eat[kl - 1]++; return 0; } }   /* KRYT2: under the cover nothing can be clicked (incl. REC / PLAY / MENU);
                                     * button releases pass (Canon would otherwise "hold" the half-press); the power switch never comes here (gui-common.c passes it before modules) */
    if (key == MODULE_KEY_PRESS_HALFSHUTTER && !RECORDING && !gui_menu_shown() && (bs_active || lvfix_a1cover || lb_ph || pr_state || fb_by_bounce || a1t_zb || FATAL_UP)) { lvfix_hs_blk++; return 0; }   /* Canon focus box hidden under our overlay (see lvfix_hs_blk) */
    if ((key == MODULE_KEY_LV || key == MODULE_KEY_REC) && !gui_menu_shown() && rr_busy((uint32_t)get_ms_clock())) { lvfix_rrs[RRS_NEAT]++; NotifyBox(1200, RR_TEXT); return 0; }   /* "Saving" lock; counter (lvtest) */
    if ((key == MODULE_KEY_LV || key == MODULE_KEY_REC) && RECORDING) { hm_key(key); return 1; }   /* stopping a clip is never blocked (1x1 and elsewhere) */
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_zm && crop_zm && &crop_zm_xreq && lv_dispsize == 10 && key == MODULE_KEY_PRESS_ZOOMIN) {   /* 10x + magnifier key => straight to the whole frame */
        zc_req(3u); return 0;   /* flags only (no blocking in the key hook); under the black cover crop_rec does 10x -> 5x in its polling (ZC1) */
    }
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_zm && crop_zm && (key == MODULE_KEY_LV || key == MODULE_KEY_REC)) { a1a_nrec++; NotifyBox(2000, "3.3K zoom view: exit the zoom to record"); return 0; }   /* 5x/10x */
    if (lv && !gui_menu_shown() && is_movie_mode() && &crop_cm_norec && crop_cm_norec && (key == MODULE_KEY_LV || key == MODULE_KEY_REC)) {   /* 1x1; test REC only with Fast/Half + 3.5K Centre, CF only */
        const char *no = r0_rec_no();
        if (no) { a1a_nrec++; r0_nno++; NotifyBox(3000, "%s", no); return 0; }
        r0_nok++; hm_key(key); return 1;   /* mlv_lite starts the clip; a1 goes down in PREPARING (r0_rec_cbr) */
    }
    if (og2_on && (key == MODULE_KEY_MENU || key == MODULE_KEY_PLAY || key == MODULE_KEY_PRESS_ZOOMIN)) { og2_kreq = 1; if (e3_left > 1u) e3_left = 1u; }   /* the STOP hook finishes the frame (flags only, no blocking in the key hook) */
    if (key == MODULE_KEY_PRESS_ZOOMIN && lv && !gui_menu_shown() && !RECORDING && lv_dispsize == 1 && !x5_act() && &lvinfo_zoom_hide) zm2_enter();   /* entering the user magnifier: flags only */
    if (lv && !gui_menu_shown() && is_movie_mode() && x5_full(x5_act())) {   /* "3.3K full": flags only (no blocking in the key hook); waiting and cleanup are done by the state machine in rl_task */
        if (key == MODULE_KEY_PRESS_ZOOMIN && lv_dispsize == 5 && &crop_zm_req && &crop_zm && !crop_zm) {   /* whole frame => native 5x (crop_rec); the Canon key does NOT pass */
            zc_req(1u);   /* ZC1: black cover first (a1c_tick), then crop_zm_req + a1 stop */
            return 0;
        }
        if (key == MODULE_KEY_PLAY && a1k_play && &lvplay_takes_play && lvplay_takes_play()) a1k_pn++;   /* lvplay swallows PLAY => LV keeps running, the player attaches to the running a1 */
        else if (key == MODULE_KEY_MENU || key == MODULE_KEY_PLAY || key == MODULE_KEY_PRESS_ZOOMIN) {
            a1a_tk = (uint32_t)get_ms_clock() | 1u; a1a_kreq = 1;
            if (a1e_on) a1e_stop_req();   /* the x5 STOP hook finishes the frame (e2_finish) before Canon stops LV / switches zoom */
        }
    }
    hm_key(key);
    return 1;
}
static void api_set_client(const struct lvfix_client *c) { cl = c; }
static int api_fire_on(void) { return lvfix_on; }
static int api_fire_cfg(void) { return lvfix_cfg; }
static int api_tgt13(void) { return lvfix_tgt13(); }
static int api_armed(void) { return pset_armed; }
static int api_healthy(void) { return fire_healthy(); }
static int api_fire_mode(uint32_t r6804) { return IS13V(r6804); }
static int api_hivt_ready(void) { return hivt_ready; }
static void api_fire_stats(uint32_t *full, uint32_t *rows, uint32_t *armed) { *full = dv_s_full; *rows = dv_lastrows; *armed = pset_armed; }
static int api_fb_bounce(void) { return fb_by_bounce; }
static int api_fio_ok(void) { return fio_ok(); }
static void api_hw_mode(int kind) { if (a1e_on && hg == &hg_x5) { hr_step = 1; return; } hg = kind == LVM_NAT ? &hg_nat : &hg_13; hr_step = 1; }   /* a1 owns hg_x5 (LVM_X5 / session end in x5 changes nothing) */
static void api_hw_rd(uint32_t step, int32_t row0)
{
    if (step < 1u || step > 5u) step = 1u;
    DIAG_LOG(LVFIX_LOG_SP | (9 << 8), step, (uint32_t)row0, 0);
    hr_row0 = row0; hr_step = step;
}
static int api_nat_enter(char *msg, int n)   /* native geometry from the shadow (BEFORE any write of ours) + learning the pyramid sets from develop messages */
{
    pn_80 = (uint32_t)shamem_read(0xC0F38080u); pn_88 = (uint32_t)shamem_read(0xC0F38088u); pn_90 = (uint32_t)shamem_read(0xC0F38090u); pn_94 = (uint32_t)shamem_read(0xC0F38094u);
    uint32_t H = PN_H();
    const int v720 = pl7_v720();   /* PL720: Canon 720p IN-A height = native 663 / HP1 S + 7 (663..999) */
    DIAG_LOG(LVFIX_LOG_SP | (10 << 8), 0, 0, 0);
    if (H < (v720 ? 600u : 1000u) || H > (v720 ? 1100u : 1400u) || (pn_80 >> 16) + 3u != H || (pn_80 & 0xFFFFu) != 2u || pn_90 != 0u) {   /* other relation than in 1x3 => do not touch LV */
        snprintf(msg, n, "%s LiveView: unexpected IN-A %x/%x", v720 ? "720p" : "1080p", (unsigned)pn_80, (unsigned)pn_94); return 0; }
    if (v720) lvfix_pl7[PL7_H] = H;
    /* The pyramid sets classify the Shrek set at every STOP; the develop message is substituted only in a session where Shrek is stuck on one
     * set (PN2: Canon 720p HFR); alternating sessions (native 1080p / 720p: dev subst 0 in 269/269 sessions [M]) never substitute.
     * The MEMNAVI alloc / VD rate of the learning window are diagnostics only. PL720 has NO liveness gate here (FX871): the FX849 gate "alloc <= VD + 2 => refuse" refused
     * healthy LV - during the player preparation alloc ~= VD in every 720p session, also in those that then played [M FX864-FX869 nat_enter
     * windows: VD 75-92 alloc 75-92 refused, VD 50/72 alloc 57/79 played; HR1 and LZ1 healthy right before and after], HP1 B runs with
     * alloc = fps and a live LCD [M FX847 59.94 3 windows x 5 s, LZ1 0 repeats] - and it missed the only real stall (FX838 59.94: alloc
     * 79-105/s, LZ1 14/45 repeats [M]). A session that makes no progress is ended by the progress watchdog (ser_var_poll, PL7_PROG) and the
     * reveal watchdog (lvplay PL9). */
    const uint32_t t0 = (uint32_t)get_ms_clock(), vd0 = MEM(0x25EF4u), al0 = a1a_alloc();
    pn_nL = 0; pn_span = 0; pn_prev = pn_same = pn_chg = pn_eq = 0; pn_dn = 0; pn_stuck = 0; pn_lo = 0; pn_learn = 1;
    for (;;) { const uint32_t t = (uint32_t)get_ms_clock() - t0; if (t >= 1500u || pn_nL == 2u) break; msleep(20); }
    pn_learn = 0;
    if (pn_nL == 1u && (pn_L0[0] == 0x0CE00000u || pn_L0[0] == 0x12000000u)) { pn_L0[1] = pn_L0[0] == 0x0CE00000u ? 0x12000000u : 0x0CE00000u; pn_nL = 2u; }   /* PN2: the develop
                                     * messages showed one set only (720p 48p: "learned 1, A 0x0CE00000" [M FX923 P05]) - the native pair is 0x0CE00000 / 0x12000000 in every
                                     * native session measured (1080p, 720p, HFR) => the other one completes it, otherwise the stuck set is never classified */
    const uint32_t dvd = MEM(0x25EF4u) - vd0, dal = a1a_alloc() - al0;
    if (pn_nL == 2u) { uint32_t d = pn_L0[1] > pn_L0[0] ? pn_L0[1] - pn_L0[0] : pn_L0[0] - pn_L0[1]; pn_span = d <= 0x6000000u ? d : 0u; }
    DIAG_LOG(LVFIX_LOG_SP | (11 << 8), dvd, dal, (uint32_t)get_ms_clock() - t0);
    return 1;
}
static uint32_t api_nat_H(void) { return PN_H(); }
static void api_nat_report(void)   /* set journal (STOP = c13 => Shrek set; DEV = develop message L0 => which set, substitution) */
{
    DIAG_LOG(LVFIX_LOG_SP | (12 << 8), 0, 0, 0);
}
static void api_session(int on)   /* player session: "series" HW path (ser_on), logs into the lvplay summary */
{
    if (on) { ser_vi = 0; ser_nv = 1; ser_t_start = (uint32_t)get_ms_clock(); e43_set = 0; hr_step = 1; hr_n = 0; hr_skip = 0; hr_row0 = 0; sp_cl = cl != 0; ser_on = 1; }   /* do not inherit e43 from the previous session */
    else { DIAG_LOG(LVFIX_LOG_SP | (13 << 8), 0, 0, 0);
           rc72_dec = 0; rc72_leak = 0;
           hr_step = 1; ser_on = a1e_on ? 1u : 0u; sp_cl = 0; }   /* a1 (x5) keeps running => keep its ser_on */
}
static ser_var_t api_v;
static int api_stream_begin(const char *name, uint32_t frames) { api_v = ser_TB1; api_v.fl |= SV_SEQ; api_v.frames = frames; api_v.name = name; return ser_var_begin(&api_v); }
static void api_hw_status(uint32_t *arm, uint32_t *st, uint32_t *left, uint32_t *bounce_req) { *arm = e2_arm; *st = e2_state; *left = e3_left; *bounce_req = e6_bounce_req; }
static void api_hw_finish_soon(void) { if (e3_left > 1u) e3_left = 1u; }
static void api_hw_fast_stop(void)   /* IMMEDIATELY turn off all our redirections (no waiting, no EDMAC abort, no FIO).
                                      * With only e3_left = 1 the engio substitution + HP timer 200 us (AbortEDmac ch4) kept running while Canon
                                      * stopped LV => camera "off" but hung (could not be switched on again without a battery pull). */
{
    e38_cont = 0; e38_on = 0; e32_on = 0;   /* the source protection HP timer (AbortEDmac(4) every 200 us) stops on its own */
    pa_x5 = 0; pa_keep = 0; pa_set = 0;   /* do NOT restore the RAW request after the power switch */
    e2_arm = 0;
    if (TB_ON()) { hw_w(0xC0F3801Cu, 0x21u); hw_w(0xC0F38088u, tbr_88()); hw_w(0xC0F38080u, tbr_80()); hw_w(0xC0F38090u, tbr_90()); hw_w(0xC0F38094u, tbr_94()); }   /* restore the IN-A registers (C0F380xx) from the native shadow */
    if (e3_route || e3_left || e2_state) {
        hw_w(0xC0F08060u, 0x80000000u); hw_w(0xC0F37270u, 0x80000000u); hw_w(0xC0F08070u, 0x80000000u);
        hw_w(0xC0F38808u, 0); hw_w(0xC0F38804u, 0x80000000u); hw_w(0xC0F38860u, 0);
        e2_finish();   /* register writes + SSLT p1/p2 in RAM only */
    }
    e2_state = 0; e3_left = 0; e3_route = 0; ser_fl = 0; ps.show = 0; ser_on = 0;
}
static int api_dec_paused(uint8_t *src_unc, uint32_t sz, uint8_t *dst_unc, uint32_t W, uint32_t H, uint32_t *tus, uint32_t *mask)   /* calibration: full lock, pitch from Setup */
{
    uint32_t lk; int err, tl;
    dec_rdch = 0x2Bu; dec_wrch = 0x21u; dec_full = 1;
    int r = ser_decode(src_unc, sz, dst_unc, W, H, 1, 0, tus, &err, &tl, &lk);
    dec_full = 0; *mask = dec_mask;
    return r;
}
static uint32_t api_lv_sec(uint32_t k, uint32_t *o, int n)   /* per-second LV record (ht ring from hm_lv_step); diag API lv_sec (lvfix_diag.h) */
{
    uint32_t hn = ht_n;
    if (o && n > 0 && k + 1u < hn && hn - k <= HT_N) {   /* the last record (hn - 1) may be being filled => only older ones */
        const ht_t *e = &ht[k % HT_N];
        const uint32_t v[12] = { e->t, e->sw, e->full, e->lcd, e->s13, 0u, 0u, e->fz, e->lvp, e->r6804, 0u, e->s14 };   /* [10] counter without a writer removed => 0 */   /* [5]/[6] HeadError/DeadLine: measurement removed => 0 */
        for (int i = 0; i < n && i < 12; i++) o[i] = v[i];
    }
    return hn;
}
static void api_dec_diag(uint32_t *o, int n)   /* last decode; see lvfix_api.h */
{
    const uint32_t v[10] = { dec_dst, dec_wrch_used, dec_wrp0, dec_wrp, dec_wrr, dec_rdp, dec_rdr, dec_mask, dec_tl_n, dec_tl_us };
    for (int i = 0; i < n && i < 10; i++) o[i] = v[i];
}
/* === 1x1 player in a1 (lvfix_api.h x5_geo / x5_attach / x5_poll) ===
 * RD read range relative to the source (row 0 = ps.show) from the parameters of the running a1: block A from r0 (step st,
 * nb rows), block B from r0 + db/xb (O4) (e2_hook_in). */
static uint32_t api_x5_geo(uint32_t *o, int n)
{
    if (!pa_en || a1a_st != A1A_ON || !a1e_on || hg != &hg_x5 || e3_done < 2u || !x5a1_xb || fx_pwr_ev) return 0;
    if (pa_keep && pa_set) { for (int i = 0; o && i < n && i < 5; i++) o[i] = pa_g[i]; return pa_set; }   /* during a session: frame from the reservation (RAW OFF) */
    const int32_t r0 = x5a1_r0, st = (int32_t)(x5a1_step ? x5a1_step : 1u), xb = (int32_t)x5a1_xb;
    int32_t hi;
    if (x5_o4(x5a1_wt)) { const int32_t rb = r0 + (int32_t)(o4q->db / (uint32_t)xb); hi = (rb > r0 ? rb : r0) + ((int32_t)o4q->nb - 1) * st + 2; }
    else hi = r0 + ((int32_t)x5a1_rows - 1) * st + 2;   /* +1 row padding (RD gather 8/8) / partial row */
    const uint32_t top = r0 < 0 ? (uint32_t)(-r0) + 2u : 0u, bot = hi > 0 ? (uint32_t)hi : 0u;
    const uint32_t v[5] = { (uint32_t)xb, (uint32_t)raw_info.height, (uint32_t)raw_info.width, top, bot };
    for (int i = 0; o && i < n && i < 5; i++) o[i] = v[i];
    return x5a1_wt;
}
static void pa_release(void)   /* end of the reservation: source live, RAW request of the state machine back (from a task / rl_task, not after the power switch) */
{
    pa_x5 = 0; pa_keep = 0; pa_set = 0;
    if (pa_rawrel) { pa_rawrel = 0; if (!a1a_raw && a1a_st != A1A_OFF && !fx_pwr_ev) { raw_lv_request(); a1a_raw = 1; } }
}
static int api_x5_attach(int on)   /* 1 attach, 0 detach, -1 = detach + stop a1 and wait (<= 1.5 s; before Pause/Resume, LV must not vanish under our routing) */
{
    if (on < 0) {
        pa_release();
        if (a1a_st == A1A_ON) { a1a_tk = (uint32_t)get_ms_clock() | 1u; a1a_kreq = 1; }   /* like the MENU/PLAY key (reason 4): the hook finishes the frame, the state machine cleans up */
        uint32_t t = (uint32_t)get_ms_clock(); while ((a1a_st == A1A_ON || a1a_st == A1A_STOP) && (uint32_t)get_ms_clock() - t < 1500u) msleep(50);
        DIAG_LOG(LVFIX_LOG_SP | (14 << 8), t, 0, 0);
        return (a1a_st == A1A_ON || a1a_st == A1A_STOP) ? 0 : 1;
    }
    if (!on) {
        DIAG_LOG(LVFIX_LOG_SP | (15 << 8), 0, 0, 0);
        pa_release(); return 1;
    }
    if (on == 2) {   /* session start: do not stop a1 because of ps.on; release RAW of the state machine (the decoder shares PACK32 with live RAW: C0F37014 = RAW_TYPE is written by ML raw_lv_vsync + slr_hook every frame, ML raw.c) */
        if (RECORDING || !api_x5_geo(pa_g, 5)) return 0;
        pa_set = x5a1_wt; pa_keep = 1;
        if (a1a_raw) { raw_lv_release(); a1a_raw = 0; pa_rawrel = 1; }
        DIAG_LOG(LVFIX_LOG_SP | (16 << 8), 0, 0, 0);
        return 1; }
    uint32_t g[5] = { 0 };
    if (RECORDING || !api_x5_geo(g, 5)) return 0;
    pa_n = 0; pa_off_t = 0; pa_off_n = 0; pa_t0 = (uint32_t)get_ms_clock(); dec_x5n[0] = dec_x5n[1] = dec_x5n[2] = 0; pa_wr6n[0] = pa_wr6n[1] = 0; pa_cpmln = 0;
    pa_s[0] = e3_done; pa_s[1] = o4_unf; pa_s[2] = x5a1_rd_bad; pa_s[3] = a1e_nkill;
    pz_s[0] = x5z_n; pz_s[1] = x5z_fail; pz_s[2] = x5z_gmis; pz_s[3] = x5z_bad; pz_tmax = 0; pz_slow = 0; pz_err = 0; pz_pml = 0;
    DIAG_LOG(LVFIX_LOG_SP | (17 << 8), (uint32_t)g, 0, 0);
    pa_x5 = 1; pa_keep = 1; return 1;
}
static int api_x5_poll(uint32_t now)   /* ~every 20 ms from the lvplay decoder; 1 = end */
{
    if (!pa_x5 || ps.shut || ps.quit || fx_pwr_ev) return 1;
    if (a1a_st == A1A_ON && a1e_on) { pa_off_t = 0; return 0; }
    if (!pa_off_t) { pa_off_t = now | 1u; pa_off_n++; }
    return (now - pa_off_t > 4000u) ? 1 : 0;   /* a1 not running for 4 s (measured: a1 restarts ~1-2 s after an interruption) => end */
}
static const struct lvfix_api lvfix_api_v1 = {
    .ver = LVFIX_API_VER, .ps = &ps, .set_client = api_set_client,
    .fire_on = api_fire_on, .fire_cfg = api_fire_cfg, .tgt13 = api_tgt13, .armed = api_armed, .healthy = api_healthy, .hivt_ready = api_hivt_ready,
    .fire_stats = api_fire_stats, .fb_bounce = api_fb_bounce, .lv_bounce = lvg_api_bounce, .bars_burst = bars_burst, .fio_ok = api_fio_ok,
    .hw_mode = api_hw_mode, .nat_enter = api_nat_enter, .nat_H = api_nat_H, .nat_report = api_nat_report, .session = api_session,
    .stream_begin = api_stream_begin, .stream_poll = ser_var_poll, .stream_end = ser_var_end,
    .hw_status = api_hw_status, .hw_finish_soon = api_hw_finish_soon, .hw_emergency = ser_emergency, .hw_fast_stop = api_hw_fast_stop,
    .lv_check = ser_check, .lv_reinit = ser_bounce, .dec_live = ser_dec_live, .dec_paused = api_dec_paused,
    .hw_rd = api_hw_rd, .fire_mode = api_fire_mode, .dec_diag = api_dec_diag,
    .x5_geo = api_x5_geo, .x5_attach = api_x5_attach, .x5_poll = api_x5_poll,
};
const struct lvfix_api *lvfix_get_api(int ver) { return ver == LVFIX_API_VER && !lvfix_blocked ? &lvfix_api_v1 : 0; }
static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc);
static uint32_t e7_tv = 0, e7_post = 0;
/* RscMgr Memory.c:568 crash = ExMem1 heap header overwritten after LV end (Add).
 * (a) Heap watchdog (reads only, in the debug kit): signature +0x28 == MEM(MEM(0x24D3C)+4); ExMem1 U0-U3 only with lv == 0,
 *     mlv_lite heaps always; mismatch after a match => beep + ML/LOGS/HEAPBAD.TXT (16 header words + pointers of channels
 *     04/0A/13/14/15/18); the content reveals the culprit.
 * (b) DMA guard: hook on AddExMem1UnitToShootMemoryObject 0xFF1FA244 (RscMgr, before the heap is created) => AbortEDmac of
 *     channels pointing into 0x4AE00000-0x55000000, short wait without msleep (<= 5 ms). */
/* Measured: ERR70 RscMgr Memory.c:568 on the 1x3 -> 1x1 transition from the player while the guard was not running => the
 * guard is always on; nothing after the power switch. Each Add writes 1 line to BOOTFIX from rl_task (channels that were
 * still running into ExMem1 = culprit). */
static int dg_ret = -99; static volatile uint32_t dg_last_lo = 0, dg_last_hi = 0, dg_last_n = 0;   /* DMA guard always on */
static volatile uint32_t dg_calls = 0, dg_aborts = 0, dg_mask_lo = 0, dg_mask_hi = 0, dg_wait_max = 0;
static volatile uint32_t dg_estop = 0, dg_emm = 9;   /* LV end stopped our RAM preview (count, is_movie_mode at the last one; 9 = never) - PH1 line */
/* Measured: all 3 ERR70 hAbortSem EekoSsrawToYuvLvPath.c:617 cases had the CANON channel 6 running at Add (EEKO develop in
 * x5 = g_state2+0x4C, FencingMan 0xFF0FDF60 in ROM) and the guard aborted it; when EEKO cancels the job (FUN_01E15886) it
 * also waits for that channel's bit => the 0x30f answer never came => assert.
 * In 1005 Adds over 50 sessions otherwise only ch4 (822x) or nothing (179x). => abort ONLY OUR channels; Canon stops its LV
 * channels at LV end itself (including the ones lvfix only reprograms for FIRE: 0x0A/0x0B/0x12/0x18/8/9/0x13/0x14).
 * A foreign channel running into ExMem1 is only recorded in the guard log line. */
static volatile uint32_t dg_last_lv = 0, dg_last_flo = 0, dg_last_fhi = 0, dg_last_rlo = 0, dg_last_rhi = 0, dg_f6p = 0, dg_fn = 0;   /* lv in the hook, foreign left alone, foreign still running after the wait, ch6 pointer, Adds with a foreign channel */
static uint32_t edm_base(uint32_t ch) { return (ch >> 4 == 0 ? 0xC0F04000u : ch >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((ch & 0xFu) << 8); }
static inline int dg_inrange(uint32_t p) { p &= 0x3FFFFFFFu; return p >= 0x0AE00000u && p < 0x15000000u; }
static inline int dg_ours(uint32_t ch)   /* channels programmed by our code (ML core, lvfix, mlv_lite via ML memcpy) */
{
    switch (ch) {
        case 0x04u:              /* RAW slurp (ML edmac_raw_slurp, lvfix ES/ES2); the original culprit of Memory.c:568 */
        case 0x11u: case 0x19u:  /* ML edmac_memcpy write / read (5D3: src/edmac-memcpy.c); lvfix x5cp, mlv_lite */
        case 0x1Du: case 0x21u:  /* lvfix own copy R5_RCH / R5_WCH, player decode write */
        case 0x2Au: case 0x2Bu:  /* lvfix E18_CH, player decode read */
            return 1;
    }
    return 0;
}
static void dg_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    dg_calls++;
    if (fx_pwr_ev) return;   /* nothing after the power switch */
    /* LV end with our preview from RAM still on (a1 1x1 Full / OG2 5.8K, 5.7K 1.53): turn it off HERE, as fx_pwr_enter does on the power
     * switch (api_hw_fast_stop = register writes + p1/p2 only, no waiting / FIO / timer). FX911 06.12. [M]: VIDEO -> FOTO, the photo gate
     * stopped rl_task 45 ms after this Add, before a1a_tick saw the LV end => a1 kept drawing through the whole photo LV (1443 frames,
     * 800 late latches) = scrambled photo preview; OG2 = frozen frame. In movie only when the engine has NOT finished yet (a graceful
     * stop from the menu / a key ends with e2_state 3 before the LV restart => unchanged); the tasks clean up (a1a_tick / og2_tick). */
    {   const uint32_t mm = is_movie_mode() ? 1u : 0u, fin = (e2_state == 3u && !e3_left) ? 1u : 0u;
        if ((x5a1_on || og2_on) && (!mm || !fin)) {
            if (!fin) api_hw_fast_stop();
            og2_on = 0; x5a1_on = 0; a1s_req = 0; hg = &hg_13;
            dg_estop++; dg_emm = mm;
        } }
    DIAG_EV(LVFIX_EV_DGSNAP, 0);   /* snapshot of ch6 + develop channels BEFORE our abort = kit (reads only; nothing without the kit) */
    dg_last_lv = lv ? 1u : 0u;
    uint32_t lo = 0, hi = 0, na = 0, flo = 0, fhi = 0;
    for (uint32_t ch = 0; ch < 0x30u; ch++) {
        const uint32_t b = edm_base(ch);
        if (!(MEM(b) & 1u) || !dg_inrange(MEM(b + 8u))) continue;
        if (dg_ours(ch)) { AbortEDmac(ch); dg_aborts++; na++; if (ch < 32u) lo |= 1u << ch; else hi |= 1u << (ch - 32u); }
        else { if (ch < 32u) flo |= 1u << ch; else fhi |= 1u << (ch - 32u); if (ch == 6u) dg_f6p = MEM(b + 8u); }   /* leave foreign channels alone */
    }
    dg_mask_lo |= lo; dg_mask_hi |= hi; dg_last_lo = lo; dg_last_hi = hi; dg_last_n = na;
    dg_last_flo = flo; dg_last_fhi = fhi; if (flo | fhi) dg_fn++;
    uint32_t t0 = (uint32_t)get_us_clock(), busy = (lo | hi) ? 1u : 0u;   /* wait only for ours */
    while (busy && (uint32_t)get_us_clock() - t0 < 5000u) { busy = 0; for (uint32_t ch = 0; ch < 0x30u; ch++) { const uint32_t b = edm_base(ch); if (dg_ours(ch) && (MEM(b) & 1u) && dg_inrange(MEM(b + 8u))) { busy = 1; break; } } }
    uint32_t w = (uint32_t)get_us_clock() - t0; if (w > dg_wait_max) dg_wait_max = w;
    uint32_t rlo = 0, rhi = 0;   /* which foreign channels are still running after the wait (state reads only) */
    for (uint32_t ch = 0; ch < 0x30u && (flo | fhi); ch++) { const uint32_t m = ch < 32u ? (flo & (1u << ch)) : (fhi & (1u << (ch - 32u))); if (m && (MEM(edm_base(ch)) & 1u)) { if (ch < 32u) rlo |= m; else rhi |= m; } }
    dg_last_rlo = rlo; dg_last_rhi = rhi;
}
static volatile uint32_t hw_checks = 0, hpw_bad = 0, hw_bad_h = 0, hw_bad_lv = 0;
/* DIAG of the Canon bars (Global Draw OFF: Canon draws the top/bottom bar with the audio meter into the BMP layer).
 * Reads only: which palette indices lie in the bar rows (dominant index per row = where the background and the edge are)
 * + the 4 most frequent indices in the area with their palette value. Snapshot taken in LV outside the menu, shown in the menu. */
extern uint32_t LCD_Palette[];
/* AUTOMATIC write of ML/LOGS/CBARnn.TXT after 3 s and 12 s of continuous LV outside the menu.
 * One-shot write while running (not at power-off). Reads only the BMP layer and the palette. */
int get_global_draw(void);
  

/* Canon 16:9 bars (video, 3:2 display): CBAR00 = rows 0-33 idx 02 (03000000 opaque black) + 34-37 idx 2D
 * (03370000 grey line), mirrored at the bottom 442-445 / 446-479. By design: remove the line, background ~30 % opacity.
 * Palette 02/2D is shared with other UI => do NOT change the palette, recolour the pixels in the bars instead (Canon restores
 * them on redraw, we recolour them again). Trigger = grey line 2D in column x=2 (Canon bar signature), first/last 120 rows only. */
static CONFIG_INT("lvfix.cbars", cbars_mode, 1);
/* lvfix options and switches in ONE table (KONFIG segment CFG/PAKY and diag API cfg); a new switch = 1 line here */
static const struct lvfix_cfg_item uk_cfg_tab[] = {
    { "on39", &lvfix_cfg, 1 }, { "eekocrop", &eekocrop_cfg, 1 }, { "fit169", &fit169, 1 }, { "reclines", &rl_on, 1 }, { "cbars", &cbars_mode, 1 },
    { "bootscr", &bs_on, 1 },
    { "vl", (const volatile int *)&vl_on, 0 },
    { "lvg2", (const volatile int *)&lvg2_on, 0 }, { "kit", &lvfix_dbgkit, 0 },
    { "lvg_stress", &lvfix_lvg_stress, 0 },   /* ZBS test-only (default 0) */
};
 
/* bar geometry after the first detection (end of top / start of bottom) => watch partial redraws too */

#include "lvfix_m0.inc"   /* M0 passive mode recorder */
#include "lvfix_og.inc"   /* open gate / anamorphic full-res preview from RAM */
/* === HDOG: preview from RAM (5.8K 3:2 / 5.7K 1.53) also on HDMI 1080 (lever lvfix_hdog_on, declared at og2_req) ===
 * Before: crop_rec crop_mood_og(1) = 0 with any external output => on HDMI the Canon preview of a non-native read-out (5.8K pink noise,
 * 5.7K 1.53 stretched / top part only; measured FX529 07.11.). Why the RAM preview should also work on HDMI: it replaces only the
 * develop INPUT (RD from the RAW buffer -> IN-A of the Canon native 1080p set, lvfix_og.inc); EEKO builds the LCD row (1,4) and the
 * HDMI row (1,0) from the same developed YUV. Measured with HDMI in 5.8K / 5.7K 1.53 (FX529, BOOTFIX HDMI1/HDMI2): Canon native row
 * (1,0) mi 1/0, VIN 1274, inst2 27/32 27/32, gate C0F04010 04370CA8 = canvas 1620x1080 @150,0 (the whole 3:2 frame), Canon histogram
 * window 0,84,1620,911 inside the canvas, EDMAC0 live; lvfix writes no te2 row and no window in these modes (lvfix_on 0)
 * => with the RAM preview the HDMI canvas should show the whole developed frame (prediction, not measured yet).
 * Lever 1: crop_rec allows the RAM preview only on a VERIFIED HDMI 1080 output (x5h_hdmi_ver: HPD HDMI 1, AV 0, Evf path 3, te2 row
 * (1,0) / (5,0)); AV, HDMI 480p and mirroring keep the Canon preview. Takes effect at the next og2_tick (no LV restart): lever 1 => the
 * session starts after the usual 1.5 s of calm, lever 0 => og2_why_now (request gone) stops it. Called from crop_rec (GUI / rl_task):
 * RAM reads only, no waiting. */
int lvfix_hdog_ok(void)   /* export (crop_rec weak) */
{
    if (lvfix_hdog_on != 1) return 0;   /* 0 only from the test (arm A) */
    if (!(lvfix_ext & 0x22u) && x5h_hdmi_ver()) { lvfix_hdog_n[0]++; return 1; }
    lvfix_hdog_n[1]++;
    return 0;
}
static uint32_t ho1_disp(uint32_t a) { const uint32_t p = MEM(a); return (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? MEM(p + 4u) : 0u; }   /* displayed buffer (consts.h 5D3) */
static volatile uint32_t h2_lat = 0;   /* number of captures of the option */
/* Measured: boot in 1x3 16:9 Fill (D0 3) => switch to 2.46 (D0 0) => HDMI "top3 1" for another 50 s => the player turned RAW
 * off => h2_bad => FIRE lost (313 ms after session start) => "LV not ready 15 s". Cause: h3_t3 was set when writing a set
 * with topology 3 and cleared only in h2_restore => it stayed 1 even after rewriting to topology 0 (h2_canvas / h4_park write
 * the native window 0,100,1920,1080). The rule protecting the NV12/H.264 window => the topology JUST written to the HDMI rows
 * decides. */
static uint32_t h3_t3_now(void)
{
    for (uint32_t k = 0; k < h2_n; k++) if (h2_row_j(h2_rw[k]) < 2u && MEM(h2_rw[k] + 0xD0u) == 3u) return 1u;
    return 0u;
}
static void h2_tick(void)   /* rl_task 10x/s: adopt the choice only when nothing is prepared (te2p_n 0); HDMI rows come and go only with FIRE prep/restore */
{
    const int c = &crop_mood_hdmi2 ? crop_mood_hdmi2() : 0;
    const uint32_t q = (c == 1 || c == 2) ? 1u : 0u, f = (c == 2) ? 1u : 0u;   /* 2 = Fill width (H2 + crops (1,0) across 1920) */
    if ((q != h2_on || f != h4_on) && !RECORDING && !te2p_n) { h2_on = q; h4_on = f; h4_req = f; h2_lat++; h2_bad = 0; }
    else if (q && h2_on) h4_req = f;   /* Same as LCD <-> Fill width at runtime is done by ctl_apply (ctl_task); Native <-> H2 only without preparation (restart) */
    h3_t3 = h3_t3_now();   /* row state, not "since preparation" (same value as "top3" in the HDMI2 log) */
    if (h3_t3 && h2_n && !RECORDING && !h3_raw()) { if (h3_t3_ok()) h3_hold_n++; else { h2_bad = 1; h3_noraw++; } }   /* player exception (lvfix_raw_hold) */   /* RAW video OFF with topology 3 (window shared with NV12/H.264) => H1 (FIRE off on HDMI, te2 restored) */
}
/* H2 - HDMI2 log line (together with HDMI1): choice, preparation counters, HDMI row canvas ratios (before -> after), active row,
 * output EDMAC canvas (ch 0, measured) and LCD (ch 5), Y luma of the displayed HDMI buffer at 3 points (image / band below
 * the image / left column) - DRAM reads only, address checked (range, alignment). */
static uint32_t h2_y(uint32_t buf, uint32_t x, uint32_t y)   /* Y (UYVY) of a pixel of the 1920x1080 buffer via the uncached alias; 0xFFFF = invalid address */
{
    const uint32_t a = buf & ~0x40000000u;
    if (a < 0x1000u || (a & 3u) || a + 1920u * 1080u * 2u > 0x20000000u) return 0xFFFFu;
    return *(volatile uint8_t *)(((a + (y * 1920u + x) * 2u + 1u)) | 0x40000000u);
}
/* Black bands - state (logic in h2b_tick below) */
static volatile uint32_t hv2_chg = 0, hv2_tk = 0, hv2_prev = 0;   /* changes of the EDMAC0 end (HDMI canvas) / ticks - live HDMI image (log window) */
static volatile uint32_t h2b_n = 0, h2b_key = 0xFFFFFFFFu, h2b_done = 0, h2b_skip = 0, h2b_rows = 0;
/* HDMI buffer identity for the Fill canvas bands - base = MEM(C0F04008) (EDMAC0 end after a frame, measured: buf + end) - set end;
 * a sample taken mid-transfer is not aligned to 0x800 => dropped; the base is valid after >= 2 matches. Reads EDMAC registers only
 * (not the locked blocks). */
#define H4B_N 6u
static uint32_t h4b_a[H4B_N], h4b_c[H4B_N]; static volatile uint32_t h4b_n = 0, h2b_fill = 0xFFFFFFFFu;   /* last black of the band (Canon word from (1860,1000)) */
/* After start in Fill the bands showed the old "zoomed" native image for several seconds (measured: 33 skipped ~ 3.3 s learning the base
 * (>= 2 matches), done after 4..10 s at 160 rows/tick of the DISPLAYED buffer only) => bands of ALL verified buffers every tick, with the
 * time cap H8B_US. Verified base: from the KNOWN list of 4 rotating 1920x1080 HDMI buffers (measured on EDMAC0) after 1 confirmation
 * (EDMAC0 end - set end aligned to 0x800, OR Canon's displayed-buffer pointer); outside the list as before (>= 2 EDMAC0 matches AND also
 * seen as the displayed buffer). Writes only 1920x1080x2 from a verified base. */
static const uint32_t h8b_kn[4] = { 0x0B152000u, 0x15207800u, 0x15617800u, 0x15A27800u };
static uint32_t h4b_d[H4B_N], h8b_cur[H4B_N], h8b_fw[H4B_N];   /* base seen as the displayed buffer; band row; fill word (Same as LCD = Canon black) */
static volatile uint32_t h8b_redo = 0;   /* repaint the bands after an image was found in a band */
static volatile uint32_t h8b_t0 = 0, h8b_ms = 0xFFFFFFFFu, h8b_ms_set = 0xFFFFFFFFu, h8b_us = 0, h8b_us_max = 0, h8b_bytes = 0;
static int h8b_kn_has(uint32_t a) { for (uint32_t i = 0; i < 4u; i++) if (h8b_kn[i] == a) return 1; return 0; }
static void h4b_add(uint32_t a, int disp)   /* a = physical base (without 0x40000000) */
{
    for (uint32_t k = 0; k < h4b_n; k++) if (h4b_a[k] == a) { if (disp) h4b_d[k] = 1u; else if (h4b_c[k] < 1000000u) h4b_c[k]++; return; }
    if (disp && !h8b_kn_has(a)) return;   /* a displayed buffer outside the list does not create a base by itself */
    if (h4b_n < H4B_N) { h4b_a[h4b_n] = a; h4b_c[h4b_n] = disp ? 0u : 1u; h4b_d[h4b_n] = disp ? 1u : 0u; h8b_cur[h4b_n] = 0u; h8b_fw[h4b_n] = 0xFFFFFFFFu; h4b_n++; }
}
static void h4b_learn(uint32_t end)
{
    const uint32_t e = MEM(0xC0F04008u) & ~0x40000000u;
    if (e <= end || ((e - end) & 0x7FFu)) return;
    h4b_add(e - end, 0);
}
static int h4b_ver(uint32_t k)
{
    const uint32_t a = h4b_a[k];
    if ((a & 0x7FFu) || a < 0x08000000u || a + 1920u * 1080u * 2u > 0x20000000u) return 0;
    return h8b_kn_has(a) ? (h4b_c[k] >= 1u || h4b_d[k]) : (h4b_c[k] >= 2u && h4b_d[k]);
}
    /* crop_rec: restores the 1x1 set after HDMI verification (counter, switch) */   /* crop_rec: x5 entry deferred (output unverified) / set -> Centre (external output) */
static void hp_tick(void)   /* rl_task 10x/s - HPD always; te2 EEKO row + OutputType path only in running LV (see hp_ext) */
{
    {   const uint32_t h = MEM(HP_HPD_HDMI), a = MEM(HP_HPD_AV), w = hp_phys();
        if (h > 1u || a > 1u) hp_bad++;   /* a value other than 0/1 => not a bool master property - not counted (log only) */
        if (w != hp_hw) { hp_hw = w; hp_lcd = 0; hp_logq = 1; } }   /* physical change => verify the LCD again */
    if (!lv || LV_PAUSED || RECORDING) { hp_cand = 0xFFFFFFFFu; return; }
    const uint32_t i = *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u), j = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u), o = hp_pdm();
    if (i >= 7u || j >= 5u) { hp_cand = 0xFFFFFFFFu; return; }
    const uint32_t v = (o << 24) | (i << 16) | j;
    if (v != hp_cand) { hp_cand = v; return; }
    if (v == hp_mi) return;
    hp_mi = v; hp_n++;
    const uint32_t x0 = hp_ext, l0 = hp_lcd, po = (o != 0xFFu && o != 0u) ? 1u : 0u;   /* cesta Evf != LCD */
    if (i == TE2_LCD_I) { hp_ext = (j != TE2_LCD_J || po) ? 1u : 0u; hp_lcd = (hp_ext || hp_hw) ? 0u : 1u; }
    else if (po || ((i == 5u || i == 6u) && j != TE2_ZOOM_LCD_J)) { hp_ext = 1u; hp_lcd = 0u; }
    if (hp_ext != x0 || hp_lcd != l0) hp_logq = 1;
}
/* Export for crop_rec: 1 = LCD verified, 0 = external output, -1 = not verified yet (after power-on before the 1st x1 read, after an output event) */
/* At start on the LCD, the LCD used to be verified only after 4.8 s (measured), so FIRE did not arm at start (armed 0; preparation runs in
 * the x5 phase, where row (5,0) does not prove the LCD) => LVG reinit. So the LCD is also verified by the Evf OutputType 0 path (0x5643C,
 * zoom canvas 0x56424) with HPD 0 - measured: 5111x 0 on LCD x1/x5/x10, 3 on HDMI. */
int lvfix_out_lcd(void) { return (ho_ext || lvfix_ext || hp_ext || hp_phys()) ? 0 : (hp_lcd || hp_pdm() == 0u) ? 1 : -1; }   /* HPD and path read live (crop_rec init runs before LV) */
/* BLACK BANDS on HDMI with H2: EEKO writes only the canvas rows (y 220..857 / 228..747); the rest of the displayed buffer keeps the last
 * native frame (measured on HDMI2: Y band 30..85 > image 13..24). Each displayed HDMI buffer (MEM(MEM(0x24758+4)+4), 3..4 rotate, measured)
 * is filled once after 1x3 x1 settles, outside the canvas rows, with the word from Canon's native column (x 60 - columns 0..149 are written
 * neither by native nor by H2). Safeguards: address aligned and in RAM, 3 column points Y <= 16 (otherwise the buffer is not 1920x1080 with
 * a black column => nothing). A change (zoom, pause, REC, new preparation, INFO row) => again.
 * rl_task only: all verified buffers with the time cap H8B_US per tick; nothing during REC. */
static inline uint32_t h2b_y(uint32_t b, uint32_t x, uint32_t y) { return *(volatile uint8_t *)(b + (y * 1920u + x) * 2u + 1u); }   /* UYVY: Y = odd byte */
static int h2b_dirty(uint32_t b, uint32_t x0, uint32_t y0, uint32_t W, uint32_t H)   /* 1 = image in the bands (outside the canvas) (Y > 24) */
{
    static const uint16_t bx[3] = { 200u, 960u, 1720u };
    int n = 0;
    if (y0 >= 8u) for (int i = 0; i < 3; i++) n += h2b_y(b, bx[i], y0 / 2u) > 24u;
    if (y0 + H + 8u <= 1080u) for (int i = 0; i < 3; i++) n += h2b_y(b, bx[i], (y0 + H + 1080u) / 2u) > 24u;
    if (x0 >= 8u) for (uint32_t i = 1; i <= 3u; i++) n += h2b_y(b, x0 / 2u, y0 + H * i / 4u) > 24u;
    if (x0 + W + 8u <= 1920u) for (uint32_t i = 1; i <= 3u; i++) n += h2b_y(b, (x0 + W + 1920u) / 2u, y0 + H * i / 4u) > 24u;
    return n > 0;
}
static void h2y_tick(void)   /* rl_task 10x/s: target placement of rows (1,0)/(1,1) only after the C0F04010 gate (see h3_t) */
{
    const uint32_t g = (uint32_t)shamem_read(0xC0F04010u);   /* EDMAC0 canvas size from the last cmd2 */
    if (h2_n != H2_NROW) {   /* after restore: x (1,0) 150 only after the native gate */
        if (h3_xpend && g == 0x04370CA8u) { te2_w((TE2R_BASE + TE2_LCD_I * 0x488u + 0xDCu) | 0x40000000u, h3_xn[0]); h3_xpend = 0; }
        return;
    }
    h3_xpend = 0;
    for (uint32_t j = 0; j < 2u; j++) {
        const uint32_t rw = (TE2R_BASE + TE2_LCD_I * 0x488u + j * 0xE8u) | 0x40000000u;
        if ((uint32_t)MEM(rw + 0xDCu) == h3_tx[j] && (uint32_t)MEM(rw + 0xE0u) == h3_ty[j]) continue;
        if (g != h3_gate[j] || h3_tx[j] + h3_W[j] > 1920u || h3_ty[j] + h3_H[j] > 1080u) { h2y_wait++; continue; }   /* active canvas still has the old size */
        te2_w(rw + 0xE0u, h3_ty[j]); te2_w(rw + 0xDCu, h3_tx[j]); h2y_set++;
    }
}
static void h8b_fill(uint32_t *d, uint32_t n, uint32_t f)   /* fill n words (uncached); 0 => memset (block writes) */
{
    if (!f) memset(d, 0, n * 4u);
    else for (uint32_t q = 0; q < n; q++) ((volatile uint32_t *)d)[q] = f;
}
static void hv8_tick(void)   /* rl_task 10x/s, after h2y_tick: input shift = 2s only when EEKO runs with the shifted set (gate C0F04010 = gate h8_t) */
{
    if (fx_pwr_ev) return;   /* nothing after the power switch (the shift stays coherent with te2, LV ends) */
    if (hv8_ret == -99 && h2_n == H2_NROW && lv && !LV_PAUSED) hv8_ensure();   /* HPD not known yet at h2_prep => shifted set only at the next preparation/switch */
    uint32_t add = 0u, m = 0xFFu, ch = 0u;
    if (c169h_own) ch = c169h_shift((uint32_t)shamem_read(0xC0F04010u));   /* C169-H: liveness of set (1,0) (also T3 without hook); T0 => shift 96 rows */
    else c169h_live = 0u;
    if (hv8_ret == 0 && lv && !LV_PAUSED) {
        const uint32_t g = (uint32_t)shamem_read(0xC0F04010u);   /* EDMAC0 canvas - EEKO writes it every frame from the last cmd2 (emulated) */
        for (uint32_t q = 1; q < H3_N; q++) if (h8_sh[q] && h8_t[q].gate == g) { add = 2u * h8_sh[q]; m = q; break; }
        if (!add) add = ch;   /* gates h8_t (1x3 Fill) and C169-H (04370F00) do not overlap */
    }
    if (add == C169H_SHIFT || hv8_add == C169H_SHIFT) {   /* C169-H: atomic with the owner - c169h_off (ctl_task, higher priority) clears the shift before the VIN restore */
        const int o = cli(); if (add == C169H_SHIFT && c169h_own != 1u) add = 0u; if (add != hv8_add) { hv8_add = add; hv8_chg++; } sei(o);
    } else if (add != hv8_add) { hv8_add = add; hv8_chg++; }
    hv8_m = m;
}
static void h2b_tick(void)   /* black bands outside the canvas rectangle (see h2b_buf) */
{
    const uint32_t i = *(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u), j = *(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u);
    /* Entering the ML menu and back made the bands above/below the image flicker (measured: ML menu => native gate 4370ca8 => Canon also wrote
     * the native image into the bands; after return the key was unchanged => bands not repainted): every unsettled state invalidates the key. */
    /* X5H: canvas (5,0) 1620xH at the top, below it the old content of the rotating HDMI buffers (flickering white noise at the bottom
     * in 5x zoom) => bands black (fill 0) */
    /* no condition on row (i,j): in settled a1 EEKO reports (1,0) (mi 3010000) while the canvas is X5H (gate 02A70CA8, end +2 610 900),
     * measured => key = set gate */
    const uint32_t x5h_h = (x5hb_H && !RECORDING && lv && !LV_PAUSED && lv_dispsize == 5 && hdmi_code >= 5
                            && (uint32_t)shamem_read(0xC0F04010u) == (((x5hb_H - 1u) << 16) | (x5hb_W * 2u))) ? x5hb_H : 0u;   /* settled set gate only */
    if (!x5h_h && (!lvfix_h2 || h2_n != H2_NROW || !pset_armed || !lv || LV_PAUSED || RECORDING || lv_dispsize != 1 || hdmi_code < 5 || i != TE2_LCD_I || j > 1u)) { h2b_n = 0; h2b_key = 0xFFFFFFFFu; return; }
    const uint32_t rw = x5h_h ? ((TE2R_BASE + 5u * 0x488u) | 0x40000000u) : ((TE2R_BASE + TE2_LCD_I * 0x488u + j * 0xE8u) | 0x40000000u);
    const uint32_t x0 = MEM(rw + 0xDCu), y0 = MEM(rw + 0xE0u), W = x5h_h ? x5hb_W : h3_W[j], H = x5h_h ? x5h_h : h3_H[j];
    const int fl = x5h_h || (j == 0u && h4_on && h4_m != 0xFFu);   /* X5H: fill 0 (black) */   /* Fill canvas (width >= 1908, rows up to 0..1079) => check column 1860 / rows >= 1000 is image; HFR60-H: fill 0 */
    if (x5h_h ? (x0 + W > 1920u || y0 + H > 1080u)
           : (x0 != h3_tx[j] || y0 != h3_ty[j] || (uint32_t)shamem_read(0xC0F04010u) != h3_gate[j] || x0 + W > 1920u || (!fl && y0 + H > 1000u))) { h2b_n = 0; h2b_key = 0xFFFFFFFFu; return; }   /* settled set only (check rows >= 1000 outside the canvas) */
    h4b_learn((y0 + H - 1u) * 3840u + 2u * (x0 + W));   /* HDMI buffer base = EDMAC0 end - set end (also for Same as LCD - the base does not depend on the set) */
    {   const uint32_t bd = ho1_disp(0x24758u + 4u);   /* Canon's displayed-buffer pointer = 2nd independent confirmation of the base */
        if ((bd & 0x40000000u) && !(bd & 0x7FFu)) h4b_add(bd & ~0x40000000u, 1); }
    const uint32_t key = x5h_h ? (0x40000000u | ((x5t_set & 0x7Fu) << 23) | ((x0 & 0x3FEu) << 13) | ((y0 & 0x3FEu) << 2) | (x5h_h & 3u)) : ((h2_set << 16) | ((h2y_set & 0x7FFFu) << 1) | j);   /* new preparation / written placement / INFO row => again; HFR60-H has its own key */   /* X5HC: + placement x/y (centre only after the gate => bands again) */
    const uint32_t now = (uint32_t)get_ms_clock();
    if (key != h2b_key) {
        h2b_key = key;
        for (uint32_t k = 0; k < h4b_n; k++) { h8b_cur[k] = 0u; h8b_fw[k] = 0xFFFFFFFFu; }
        h8b_t0 = now | 1u; h8b_ms = h8b_ms_set = 0xFFFFFFFFu;
    }
    /* Same as LCD check = RIGHT native black column of Canon (x >= 1770, outside the native canvas 150..1769) in rows >= 1000: the sets
     * end at <= 921, the native canvas during the transition (before the gate) lies at x 0 / 150 (end 1619 / 1769) => column 1860 is never
     * written with H2, nor by INFO native 300..1619. Fill: fill 0 - LV/HDMI chroma is SIGNED (ML imgconv int8_t U/V) => 0x80 = -128 = green,
     * 0 = black (both measured). */
    const uint32_t xa = x0 & ~1u, xb = (x0 + W + 1u) & ~1u;   /* side bands by pixel pairs (word = 2 px) */
    const uint32_t t0 = (uint32_t)get_us_clock();
    uint32_t nver = 0, ndone = 0, rows = 0, bytes = 0, act = 0;   /* act = verified buffers with unfinished bands (bit k) */
    for (uint32_t k = 0; k < h4b_n; k++) {
        if (!h4b_ver(k)) continue;
        nver++;
        const uint32_t b = h4b_a[k] | 0x40000000u;   /* uncached alias of the verified 1920x1080x2 buffer */
        if (h8b_cur[k] >= 1080u) { ndone++; continue; }
        if (h8b_fw[k] == 0xFFFFFFFFu) {
            if (fl) h8b_fw[k] = 0u;
            else if (h2b_y(b, 1860u, 1000u) > 16u || h2b_y(b, 1860u, 1060u) > 16u || h2b_y(b, 1900u, 1040u) > 16u) { h2b_skip++; h8b_cur[k] = 1080u; ndone++; continue; }
            else h8b_fw[k] = *(volatile uint32_t *)(b + (1000u * 1920u + 1860u) * 2u);   /* Canon black (U Y V Y) */
        }
        h2b_fill = h8b_fw[k];
        act |= 1u << k;
    }
    /* LOCKSTEP: painting the buffers one after another made the top/bottom flicker (4 buffers rotate 24x/s => ~5 s of alternating
     * finished / old bands). Step = row r (the lowest in progress) in ALL buffers that stand on it => a late-verified buffer catches up,
     * then all advance together; displayed buffers differ by at most 1 step => a one-time "wiper" instead of flicker.
     * Cap H8B_US per tick (rl_task priority 0x1f - anyone can preempt it). */
    while (act) {
        if ((uint32_t)get_us_clock() - t0 >= H8B_US) break;   /* tick time cap (rl_task) */
        uint32_t r = 1080u;
        for (uint32_t k = 0; k < h4b_n; k++) if ((act & (1u << k)) && h8b_cur[k] < r) r = h8b_cur[k];
        for (uint32_t k = 0; k < h4b_n; k++) {
            if (!(act & (1u << k)) || h8b_cur[k] != r) continue;
            uint32_t *d = (uint32_t *)((h4b_a[k] | 0x40000000u) + r * 3840u);
            const uint32_t fill = h8b_fw[k];
            if (r >= y0 && r < y0 + H) {   /* canvas row: sides only */
                if (xa || xb < 1920u) { h8b_fill(d, xa / 2u, fill); h8b_fill(d + xb / 2u, 960u - xb / 2u, fill); bytes += 2u * (xa + 1920u - xb); }
            } else { h8b_fill(d, 960u, fill); bytes += 3840u; }
            rows++;
            if (++h8b_cur[k] >= 1080u) { act &= ~(1u << k); ndone++; h2b_done++; }
        }
    }
    /* Band watchdog: 1 finished buffer per tick (round robin) - image in a band (Y > 24 at 1 of up to 12 points) => repaint (Canon/EEKO
     * wrote a different geometry that the 10x/s gate did not catch). Reads uncached buffer RAM only. */
    {   static uint32_t rr = 0;
        for (uint32_t n = 0; n < h4b_n; n++) {
            const uint32_t k = (rr + n) % h4b_n;
            if (!h4b_ver(k) || h8b_cur[k] < 1080u) continue;
            rr = k + 1u;
            if (h2b_dirty(h4b_a[k] | 0x40000000u, x0, y0, W, H)) { h8b_cur[k] = 0u; h8b_redo++; }
            break;
        } }
    const uint32_t us = (uint32_t)get_us_clock() - t0;
    if (rows) { h8b_us = us; if (us > h8b_us_max) h8b_us_max = us; h8b_bytes = bytes; }
    h2b_n = nver; h2b_rows += rows;
    if (!nver) h2b_skip++;
    if (ndone >= 4u && h8b_ms == 0xFFFFFFFFu && h8b_t0) { h8b_ms = now - h8b_t0; h8b_ms_set = h2_set_t ? now - h2_set_t : 0xFFFFFFFFu; }
}
/* With an HV3 set valid on HDMI, the core extends the ML os to the full HDMI screen (cropmarks/zebras/bars up to the image edges), so menu
 * and overlays fit the image (otherwise a grey frame + hairlines at HDMI 150/1770). Switch on at once, off after 1 s unconditionally
 * (aspect switch without a blink). Core RAM flag only (WEAK - older core = nothing); no MMIO/FIO; nothing after the power switch. */
static void hf1_tick(void)
{
    if (fx_pwr_ev) return;
    if (hv3_hdmi_active() >= 0 || (c169h_live && lv_dispsize == 1 && hdmi_code >= 5)) {   /* C169-H: image across the full HDMI width */
        hf1_off_tk = 0;
        if (hv3_live_row() < 0) hf2_tr++;   /* set transition (te2 x/y not at target yet): keep HF1 on, only count */
        if (!hf1_state) { hf1_state = 1; hf1_on_n++; kib_hdmi_full_set(1); }
    } else if (hf1_state && ++hf1_off_tk >= 10u) {
        hf1_state = 0; kib_hdmi_full_set(0);
    }
}
/* HF2 diag (passive, RAM only): last changes of the cropmarks rectangle in the CORE (what ML really draws) + os + lvfix source + HF1
 * => log GD1. Shows where the frame was when it appeared at the top left (not explained by the geometry). Nothing after the power switch. */
extern WEAK_FUNC(ret_0) int get_movie_cropmarks_rect(int *x1, int *x2, int *y1, int *y2);
extern WEAK_FUNC(ret_0) void kib_cropmarks_hide_set(int on);
static void hf2_tick(uint32_t now)
{
    if (fx_pwr_ev) return;
    {   const int h2on = lvfix_h2 && lvfix_on && pset_armed && lv && lv_dispsize == 1 && hdmi_code >= 5 && h2_n;
        const uint32_t hide = (h2on && hv3_live_row() < 0) ? 1u : 0u;
        if (hide != hf2_hide) { hf2_hide = hide; hf2_hide_n++; }
        kib_cropmarks_hide_set((int)hide); }   /* the core changes it only on a change (crop_set_dirty) */
    DIAG_EV(LVFIX_EV_HF2, now);   /* HF2 diag: ring of changes of the core cropmarks rectangle (kit, log GD1) */
}

/* HD7 bands: displayed HDMI buffers of 720p (pitch 2560 B, 540 rows) keep the previous native image outside our canvas (rows 42..497 of the native 1080 x 456 @42).
 * Base = EDMAC0 end (C0F04008 after the canvas) - canvas end, aligned 0x800 (as h4b_learn); verified = >= 2 EDMAC matches AND Canon's displayed-buffer pointer once,
 * or 1 match of a KNOWN HDMI buffer (h8b_kn). Fill 0 (black, signed chroma) of rows [0, y) and [y + H, 540) once per buffer and canvas; before the fill 6 band
 * pixels are sampled (Y > 24 = image there = Canon does not clear => HD7_BDIRTY, else HD7_BCLEAN). Writes only <= 1280 x 540 x 2 B from a verified base. */
#define HD7_NB 6u
static uint32_t hd7_ba[HD7_NB], hd7_bc[HD7_NB], hd7_bd[HD7_NB], hd7_bk[HD7_NB]; static volatile uint32_t hd7_bn = 0, hd7_eprev = 0;
static void hd7_badd(uint32_t a, int disp)
{
    for (uint32_t k = 0; k < hd7_bn; k++) if (hd7_ba[k] == a) { if (disp) hd7_bd[k]++; else if (hd7_bc[k] < 1000000u) hd7_bc[k]++; return; }
    if (disp && !h8b_kn_has(a)) return;   /* a displayed pointer alone does not create a base */
    if (hd7_bn < HD7_NB) { hd7_ba[hd7_bn] = a; hd7_bc[hd7_bn] = disp ? 0u : 1u; hd7_bd[hd7_bn] = disp ? 1u : 0u; hd7_bk[hd7_bn] = 0u; hd7_bn++; }
}
static int hd7_bver(uint32_t k)
{
    const uint32_t a = hd7_ba[k];
    if ((a & 0x7FFu) || a < 0x08000000u || a + HD7_W * 2u * HD7_BH > 0x20000000u) return 0;
    return h8b_kn_has(a) ? (hd7_bc[k] >= 1u || hd7_bd[k]) : (hd7_bc[k] >= 2u && hd7_bd[k]);
}
static void hd7_band(void)   /* rl_task 10x/s (ho1_tick): liveness counters while (2,0) runs + black bands of our settled canvas; nothing during REC */
{
    if (!hd7_live()) return;
    {   const uint32_t e = MEM(0xC0F04008u); lvfix_hd7[HD7_TK]++; if (e != hd7_eprev) { hd7_eprev = e; lvfix_hd7[HD7_EDCH]++; } }   /* EDMAC0 (canvas) changes = HDMI image live */
    if (!hd7_own || hd7_pend || RECORDING || !lv || LV_PAUSED || lv_dispsize != 1) return;
    const uint32_t H = hd7_h(hd7_vin), y0 = (HD7_BH - H) / 2u, g = ((H - 1u) << 16) | (2u * HD7_W);
    if ((uint32_t)shamem_read(0xC0F04010u) != g || (uint32_t)MEM(hd7_rw() + 0xE0u) != y0 || (uint32_t)MEM(hd7_rw() + 0xDCu) != 0u) {   /* our canvas runs, centred */
        for (uint32_t k = 0; k < hd7_bn; k++) hd7_bk[k] = 0u;   /* another canvas ran (native / restart) => it may have drawn into the bands => fill again */
        return;
    }
    {   const uint32_t e = MEM(0xC0F04008u) & ~0x40000000u, end = (y0 + H) * 2u * HD7_W;   /* x 0, W 1280 => end of the last canvas row */
        if (e > end && !((e - end) & 0x7FFu)) hd7_badd(e - end, 0); }
    {   const uint32_t bd = ho1_disp(0x24758u + 4u); lvfix_hd7[HD7_DISP] = bd; if ((bd & 0x40000000u) && !(bd & 0x7FFu)) hd7_badd(bd & ~0x40000000u, 1); }
    uint32_t nv = 0, nf = 0;
    for (uint32_t k = 0; k < hd7_bn; k++) {
        if (!hd7_bver(k)) continue;
        nv++; if (!lvfix_hd7[HD7_BASE0]) lvfix_hd7[HD7_BASE0] = hd7_ba[k];
        if (hd7_bk[k] == g || nf >= 2u) continue;   /* filled for this canvas / <= 2 buffers per tick */
        const uint32_t b = hd7_ba[k] | 0x40000000u, ya = y0 / 2u, yb = (y0 + H + HD7_BH) / 2u;
        uint32_t n = 0;
        for (uint32_t i = 0; i < 3u; i++) { const uint32_t x = 160u + 480u * i;   /* Y = odd byte of UYVY */
            n += *(volatile uint8_t *)(b + (ya * HD7_W + x) * 2u + 1u) > 24u; n += *(volatile uint8_t *)(b + (yb * HD7_W + x) * 2u + 1u) > 24u; }
        lvfix_hd7[n ? HD7_BDIRTY : HD7_BCLEAN]++;
        h8b_fill((uint32_t *)b, y0 * HD7_W / 2u, 0u); h8b_fill((uint32_t *)(b + (y0 + H) * 2u * HD7_W), (HD7_BH - y0 - H) * HD7_W / 2u, 0u);
        hd7_bk[k] = g; lvfix_hd7[HD7_BFILL]++; nf++;
    }
    lvfix_hd7[HD7_BN] = hd7_bn; lvfix_hd7[HD7_BVER] = nv;
}
static void ho1_tick(uint32_t now)   /* rl_task 10x/s */
{
    h2_tick();  /* Crop mood choice -> HDMI preview (before ho_upd: lvfix_ext13 from the adopted choice) */
    hp_tick();  /* Canon te2 row (before ho_upd: bit 3 of lvfix_ext) */
    ho_upd();   /* end of REC / LV stop => effective gate (disconnect applies only with LV stopped) */
    DIAG_EV(LVFIX_EV_HP1, now);   /* HP1 log line (kit) */
    {   const uint32_t a = MEM(0xC0F04008u); if (a != hv2_prev) { hv2_prev = a; hv2_chg++; hv2_live++; } hv2_tk++; }   /* EDMAC0 end (canvas) changes = HDMI image is live (hv2_live) */
    h2y_tick();   /* HDMI canvas centring (y only after cmd2 with the H2 ratios) */
    hv8_tick();   /* Fill input shift by gate */
    h2b_tick();   /* HDMI black bands (H2) */
    hd7_band();   /* HD7: 720p HFR HDMI canvas - liveness + black bands */
    hf1_tick();   /* ML os across the full HDMI screen while an HV3 set is valid */
    hf2_tick(now);   /* HF2 diag: changes of the core cropmarks rectangle (log GD1) */
    DIAG_EV(LVFIX_EV_HD1, now);   /* HDMI1/HDMI2 recon (kit) */
}
/* HZ1 (27.11.2026): Prefs > Button shortcuts > Half-shutter in LV = Zoom (ui_hszoom in ui.mo, default on): half-shutter held
 * >= HZ_MS with manual focus, LV idle, not REC / menu / our covers => 10x zoom in ALL modes, release => back. The core "Zoom on
 * HalfShutter" calls set_lv_zoom only from x1, so it never worked in 1x1 (our x5 sets). x1 modes (1x3, 3x3): set_lv_zoom 10 / 1 as the
 * core does. 1x1 (x5_full sets): the magnifier-key path - flags here + crop_rec crop_zm_req = 2 (native set, set_zoom 1 -> 10);
 * release = the magnifier key in 10x (crop_zm_xreq: 10x -> our x5 set). Native x5 (Preview Centre): not handled (Canon zoom cycle).
 * HZ5 (28.11.2026): zoom level 5x / 10x (ui_hszlvl 0 / 1, default 10x). 1x1 5x = native 5x as the magnifier key (crop_zm_req 1);
 * its release = crop_zm_xreq 2 (native 10x, then the 10x -> full frame path). The release waits until crop_rec has finished the request
 * (crop_zm_done; in 1x1 the full frame is ds 5 as well). */
extern volatile int __attribute__((weak)) ui_hszoom, ui_hszlvl;
extern void set_lv_zoom(int zoom);      /* core shoot.h */
extern int is_manual_focus(void);       /* core focus.h */
extern int liveview_display_idle(void); /* core zebra.h */
#define HZ_MS 400u
static volatile uint32_t hz_t0 = 0, hz_mode = 0, hz_zt = 0, hz_t = 0, hz_n1 = 0, hz_n5 = 0, hz_nback = 0, hz_ndrop = 0, hz_why = 0, hz_nblk = 0, hz_tb = 0, hz_bl = 0;   /* hz_why = reason bits of the last blocked press (hz_nblk: once per press, kit log HZ1) */   /* hz_mode 1 = x1 -> zoom by us, 5 = 1x1 -> native zoom by us; hz_zt = its target ds 5 / 10; hz_ndrop = request given up (kit log HZ1) */
static uint32_t __attribute__((noinline)) hz_why_get(uint32_t now)   /* reason bits of a blocked press (kit log HZ1); only once per press */
{
    return (!lv ? 1u : 0u) | (LV_PAUSED ? 2u : 0u) | (RECORDING ? 4u : 0u) | (gui_menu_shown() ? 8u : 0u) | (!is_movie_mode() ? 0x10u : 0u)
        | (!is_manual_focus() ? 0x20u : 0u) | (!liveview_display_idle() ? 0x40u : 0u) | (bs_active ? 0x80u : 0u) | (lvfix_a1cover ? 0x100u : 0u)
        | (lb_ph ? 0x200u : 0u) | (pr_state ? 0x400u : 0u) | (fb_by_bounce ? 0x800u : 0u) | (a1t_zb ? 0x1000u : 0u) | (FATAL_UP ? 0x2000u : 0u)
        | ((ps.on || ps.ui_lock) ? 0x4000u : 0u) | (rr_busy(now) ? 0x8000u : 0u);
}
static inline __attribute__((always_inline)) void hz_step(uint32_t now)   /* always_inline: same rl_task inlining as FX780 (out of line, GCC reshuffles m0_tick etc.) */
{
    const int hs = get_halfshutter_pressed() ? 1 : 0;
    if (hz_mode) {   /* our zoom: back on release; wait for a request still in progress (up to 3 s), then give up */
        if (hs) return;
        if (!lv || RECORDING) { hz_mode = 0; hz_ndrop++; return; }
        const int in = lv_dispsize == (int)hz_zt && (hz_mode == 1u || (&crop_zm && crop_zm && &crop_zm_done && (int32_t)((uint32_t)crop_zm_done - hz_t) >= 0));
        if (!in) { if (now - hz_t > 3000u) { hz_mode = 0; hz_ndrop++; } return; }   /* target not reached / crop_rec still busy */
        if (hz_mode == 1u) set_lv_zoom(1);
        else if (&crop_zm_xreq) zc_req(hz_zt == 10u ? 3u : 4u);   /* ZC1: 10x -> full frame; HZ5: native 5x -> full frame */
        hz_mode = 0; hz_nback++;
        return;
    }
    if (!(&ui_hszoom && ui_hszoom) || !hs) { hz_t0 = 0; hz_tb = 0; hz_bl = 0; return; }
    if (!lv || LV_PAUSED || RECORDING || gui_menu_shown() || !is_movie_mode() || !is_manual_focus() || !liveview_display_idle()
        || bs_active || lvfix_a1cover || lb_ph || pr_state || fb_by_bounce || a1t_zb || FATAL_UP || ps.on || ps.ui_lock || rr_busy(now)) {
        /* player session = ps (as the magnifier key); NOT ser_on (1 during the whole 1x1 preview, FX780). Blocked: retry while held,
         * the reason is counted once per press after HZ_MS */
        hz_t0 = 0;
        if (!hz_tb) hz_tb = now | 1u;
        else if (!hz_bl && now - hz_tb >= HZ_MS) { hz_bl = 1; hz_why = hz_why_get(now); hz_nblk++; }
        return;
    }
    hz_tb = 0;
    if (!hz_t0) { hz_t0 = now | 1u; return; }
    if (now - hz_t0 < HZ_MS) return;
    hz_t0 = 0;
    const uint32_t zt = (&ui_hszlvl && !ui_hszlvl) ? 5u : 10u;   /* HZ5 */
    if (lv_dispsize == 1 && !x5_act()) {
        if (&lvinfo_zoom_hide) zm2_enter();
        hz_mode = 1; hz_zt = zt; hz_t = now; hz_n1++; set_lv_zoom((int)zt);
    } else if (lv_dispsize == 5 && x5_full(x5_act()) && &crop_zm_req && &crop_zm && !crop_zm) {
        zc_req(zt == 10u ? 2u : 1u);   /* ZC1: black cover first, then crop_zm_req = 2 (native 10x) / 1 (native 5x, as the magnifier key) */
        hz_mode = 5; hz_zt = zt; hz_t = now; hz_n5++;
    } else if (!hz_bl) {   /* no path for this state (native x5, zoom already on): reason once per press */
        hz_bl = 1; hz_nblk++;
        hz_why = 0x10000u | ((uint32_t)lv_dispsize << 20) | ((&crop_zm && crop_zm) ? 0x20000u : 0u) | (x5_act() ? 0x40000u : 0u);
    }
}
/* Recon (PL9): rl_task phase and the time of the last loop pass, read by lvplay (session task) while the image is not revealed (the reveal,
 * the player tick and the test tick run here; FX838 59.94: none of them ran for >= 60 s). [0] 0 sleeping, 1 start (logs, E2 cleanup),
 * 2 lvfix steps (boot screen .. 13X), 3 FIRE / REC / cover, 4 player tick and the rest of the loop; [1] ms | 1. RAM only. */
volatile uint32_t lvfix_rl_ph[2];
/* photo gate edges (see photo_close_n): RAM only */
static void pg_close(uint32_t now) { photo_close_n++; pg_t_close = now | 1u; lvfix_ph_hold = 1; pg_pr_was = pr_state; pr_state = 0; rl_beat = 0; hm_kt = 0; hm_ks = 0; }
static volatile uint32_t pg_rs_req = 0;   /* full LV re-init requested by the return from photo mode (pg_rs_step); the photo cover (kryt) waits for it */
static void pg_open(uint32_t now)  { photo_open_n++; pg_t_open = now | 1u; hm_kt = 0; hm_ks = 0; pg_log = 1; pg_rs_req = now | 1u; pg_rs_t = 0; }   /* pg_rs_t 0: the photo cover cap (6 s after THIS return's re-init) must not use the previous return's re-init time - FX915 06.12. [M]: 2nd+ return without power-off => cover ended by CAP after ~0.3 s (LV flashed under it) */
/* Return from photo mode = full LV re-init (FX895). FX894 [M 05.12.]: after VIDEO -> FOTO -> VIDEO the 1x3 preview stayed broken (shifted
 * tiles, wide pink band, "ghost" below) although every lvfix check reported it healthy (FIRE 29 full/s 2266 rows, EEKO config 17 mi 1/4,
 * te2 / 6804 as after power-on); the full LV restart that mlv_lite does after a clip fixed it. Exact cause not found (all lvfix
 * state looked as after power-on) => once per return, when movie LV has run 1.5 s outside menu / REC / player / intro / zoom bounce, the
 * same full LV restart as closing the Crop mood menu (lv_restart_full). Only with a Crop mood mode (lvfix 1x3 / x5, or crop_rec preset).
 * FX896: the re-init starts after 300 ms of movie LV (was 1.5 s) and the LV cover of this return is plain black until it is done (lvfix_kryt.inc ky_photo).
 * FX897: FX896 [M 05.12.] re-init at +450 ms after the return => LV stuck (develop stuck, FIRE rows 1790 < 2266, our bounces did not help, only the Canon
 * menu did); FX895 at 1.5 s fixed the image. At the start of movie LV mlv_lite reallocates ALL shoot + SRM memory (realloc_buffers, 1-2 s, under
 * UILOCK_EVERYTHING) - a Pause / Resume in the middle of it is the suspected collision [O]. So the re-init waits: >= 1.0 s of movie LV, never while
 * that realloc runs (mlvl_e80[1] < mlvl_e80[0]), 200 ms after it ended; no realloc seen => at 1.5 s (FX895 timing); waiting for a running realloc
 * at most 4 s. After the re-init: if the 1x3 FIRE is not healthy within 3 s, ONE more full re-init (same path; the Canon menu path needs the
 * Canon GUI). Runtime switch lvfix_photo_rs (.data, default 1); counters in the PH1 line. Gives up after 20 s (menu / REC held). */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_photo_rs = 1;
static volatile uint32_t pg_rs_lv0 = 0, pg_rs_n = 0, pg_rs_bad = 0, pg_rs_skip = 0, pg_rs_ms = 0, pg_rs_t = 0, pg_rs_t0 = 0;
static volatile uint32_t pg_rs_rdy = 0, pg_rs_why = 0, pg_rs_try = 0, pg_rs_chk = 0, pg_rs_ok = 0, pg_rs_rows = 0;   /* ready time, reasons waited (1 realloc running, 2 no realloc seen), attempts, health check after the re-init, time healthy, rows */
extern int crop_preset_index __attribute__((weak));   /* crop_rec: effective preset (0 = OFF) */
extern volatile uint32_t mlvl_e80[18] __attribute__((weak));   /* mlv_lite: [0] start, [1] end of the last realloc_buffers (ms | 1) */
static void pg_rs_step(uint32_t now)
{
    static uint32_t open_seen = 0;   /* per return from photo mode: attempts and the result start from zero */
    if (open_seen != photo_open_n) { open_seen = photo_open_n; pg_rs_try = 0; pg_rs_chk = 0; pg_rs_ok = 0; pg_rs_rows = 0; pg_rs_why = 0; pg_rs_rdy = 0; }
    if (pg_rs_chk) {   /* after the re-init: wait for a healthy 1x3 FIRE (rows >= the mode's full height) */
        if (fire_healthy()) { pg_rs_chk = 0; pg_rs_ok = now | 1u; pg_rs_rows = dv_lastrows; pg_log = 1; }
        else if (now - pg_rs_t > 3000u) {
            pg_rs_chk = 0; pg_rs_rows = dv_lastrows; pg_log = 1;
            if (pg_rs_try < 2u && lvfix_on) pg_rs_req = now | 1u;   /* ONE more full re-init (the cover keeps the black while pg_rs_req is set) */
        }
    }
    if (!pg_rs_req) return;
    const int ours = lvfix_on || x5_act() || (&crop_preset_index && crop_preset_index > 0) || og2_req();   /* PH3: + the Crop mood 5.8K / 5.7K 1.53 choice:
                                     * right after the return crop_rec may not have re-applied its preset yet (5.8K FX927 #9 [M]: request dropped at once - "skip 5 try 0
                                     * ready 0" 9 s after the open - LV stayed native 528011b => "Full-res preview: unexpected RAW size"; 5.7K 1.53 #8 won the race) */
    if (!lvfix_photo_rs || !ours) { pg_rs_req = 0; pg_rs_skip++; return; }
    if (RECORDING || !lv || LV_PAUSED || (lv_dispsize != 1 && lv_dispsize != 5) || gui_menu_shown() || bs_active || lb_ph || ps.on) {
        pg_rs_lv0 = 0;
        if (now - pg_rs_req > 20000u) { pg_rs_req = 0; pg_rs_skip++; pg_log = 1; }
        return; }
    if (!pg_rs_lv0) { pg_rs_lv0 = now | 1u; return; }
    const uint32_t run = now - pg_rs_lv0;
    if (run < 1000u) return;   /* never earlier than 1.0 s of movie LV (FX896: +450 ms => LV stuck) */
    const int ml = &mlvl_e80[0] != 0;
    const uint32_t r0 = ml ? mlvl_e80[0] : 0u, r1 = ml ? mlvl_e80[1] : 0u;
    const int busy = ml && r0 && (int32_t)(r1 - r0) < 0;                     /* mlv_lite realloc_buffers running now */
    const int done = ml && r1 && (int32_t)(r1 - pg_rs_req) > 0 && !busy;      /* a realloc ended after this request */
    if (busy) { pg_rs_why |= 1u; if (run < 4000u) return; }                     /* wait for it (max 4 s of movie LV) */
    else if (done) { if (now - r1 < 200u) return; }                           /* 200 ms after it ended */
    else if (run < 1500u) { pg_rs_why |= 2u; return; }                         /* none seen (RAW video off?): the FX895 timing */
    pg_rs_rdy = now | 1u; pg_rs_req = 0; pg_rs_lv0 = 0; pg_rs_try++;
    uint32_t ms = 0;
    pg_rs_t0 = (uint32_t)get_ms_clock() | 1u;
    const int r = lv_restart_full(&ms);
    pg_rs_ms = ms; pg_rs_t = (uint32_t)get_ms_clock() | 1u;
    if (r > 0) { pg_rs_n++; pg_rs_chk = lvfix_on ? 1u : 0u; } else if (r == 0) pg_rs_bad++; else pg_rs_skip++;
    pg_log = 1;   /* PH1 line again, with the result */
}
static void pg_log_step(uint32_t now)   /* rl_task (movie mode): 1 BOOTFIX line per return from photo mode (Log to card + fio_ok) */
{
    if (!pg_log) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[440];
    int n = snprintf(b, sizeof(b), "t=%d PH1 foto hradlo: zavreno #%d t %d, otevreno #%d t %d (FOTO %d ms) | preskoceno rl %d ctl %d | pr_state pri zavreni %d | reinit LV ok %d spatne %d vynech %d pokus %d pripraveno t %d cekal %d start t %d posl %d ms konec t %d | zdravy t %d radku %d | kryt cerny #%d %d ms konec t %d | konec LV vypnul nahled %d (movie %d)\n",
                     (int)now, (int)photo_close_n, (int)pg_t_close, (int)photo_open_n, (int)pg_t_open, (int)(pg_t_open - pg_t_close), (int)photo_skip_rl, (int)photo_skip_ctl, (int)pg_pr_was,
                     (int)pg_rs_n, (int)pg_rs_bad, (int)pg_rs_skip, (int)pg_rs_try, (int)pg_rs_rdy, (int)pg_rs_why, (int)pg_rs_t0, (int)pg_rs_ms, (int)pg_rs_t, (int)pg_rs_ok, (int)pg_rs_rows,
                     (int)ky_ph_n, (int)ky_ph_ms, (int)ky_ph_end, (int)dg_estop, (int)dg_emm);   /* 25 conversions = 25 arguments (cekal: 1 realloc mlv_lite bezel, 2 zadny realloc) */
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FIO_WriteFile(f, b, n);
    {   uint32_t t[8], e[8]; const uint32_t c = ph2_n; for (uint32_t k = 0; k < 8u; k++) { const uint32_t i = (c + k) & 7u; t[k] = ph2_t[i]; e[k] = ph2_e[i]; }   /* oldest first */
        n = snprintf(b, sizeof(b), "t=%d PH2 udalosti Canonu (k:hodnota@ms; 1 typ 4=movie, 2 LV 0=start 1=stop) n %d | %x@%d %x@%d %x@%d %x@%d %x@%d %x@%d %x@%d %x@%d | hradlo zavreno %d otevreno %d\n",
                     (int)now, (int)c, (int)e[0], (int)t[0], (int)e[1], (int)t[1], (int)e[2], (int)t[2], (int)e[3], (int)t[3], (int)e[4], (int)t[4], (int)e[5], (int)t[5], (int)e[6], (int)t[6], (int)e[7], (int)t[7],
                     (int)pg_t_close, (int)pg_t_open);   /* 20 conversions = 20 arguments */
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        FIO_WriteFile(f, b, n); }
    FIO_CloseFile(f);
    pg_log = 0;
}
static void rl_task(void *unused)
{
    int was = 0, rl_photo = 0;
    for (;;) {
        lvfix_rl_ph[0] = 0u;
        msleep(100);
        /* After the power switch rl_task ONLY sleeps (no FIRE health check / lv_bounce / watchdogs / lvplay client / logs / hook install);
         * the only exception: close the card gate once REC ends (power switch during REC). */
        if (fx_pwr_ev) { if (!kg_on && !RECORDING) kg_on = 1; continue; }
        if (lvfix_photo_gate && !is_movie_mode()) {   /* photo mode (lvfix_photo_gate): only the intro end and the lock file */
            const uint32_t t = (uint32_t)get_ms_clock();
            photo_skip_rl++; if (!rl_photo) { rl_photo = 1; pg_close(t); }
            /* NO og2_tick here: stopping the preview from RAM (5.8K / 5.7K 1.53) in photo mode writes HW (api_hw_fast_stop / ser_emergency,
             * routing restore) outside movie mode => Err 80 [M FX907 06.12., the only change on that path; FX906 without it: no Err]. Known
             * limitation: in photo mode the preview from RAM keeps drawing the last frame (photos are fine), it stops after the return to movie. */
            bootscr_step(t); lck_step(t); continue; }
        if (rl_photo) { rl_photo = 0; pg_open((uint32_t)get_ms_clock()); }   /* back in movie mode */
        lvfix_rl_ph[1] = (uint32_t)get_ms_clock() | 1u; lvfix_rl_ph[0] = 1u;
        lm_sync();
        DIAG_EV(LVFIX_EV_OSD, (uint32_t)get_ms_clock());   /* On-screen stats (kit) */
        DIAG_EV(LVFIX_EV_CON, (uint32_t)get_ms_clock());   /* ML console snapshot (only after the power-switch check above) = kit */
        int rec = RECORDING ? 1 : 0;
        uint32_t now = (uint32_t)get_ms_clock();
        if (rec && lvfix_on) flk_apply(); else flk_restore();
        if (ply_arm && ply_n >= 6u) { ply_arm = 0; DIAG_EV(LVFIX_EV_PLY, now); }   /* PLAY1 log line (kit) */
        /* cleanup after E2/a1e (state 3 = last frame done) */
        {
          if (!ser_on && pf_have == 1u && e3_done >= 24u && e3_left) { pf_base_mid = pf_take(pf_mid); pf_have = 2; DIAG_EV(LVFIX_EV_E2DUMP, now); }
          if ((e2_arm || e3_left) && now - e7_tv >= 250u) { e7_tv = now; DIAG_EV(LVFIX_EV_E7V, now); }   /* LCD during the test */
          if (e7_post && now - e7_post >= 1500u) { e7_post = 0; DIAG_EV(LVFIX_EV_E7V, now); e7_idx = -1; }   /* LCD 1.5 s after the reinit */   /* in the middle of E3 */
          if (!ser_on && e2_state == 3u && e2_rows_i >= 4u) { UnregisterEDmacCompleteCBR(E18_CH); DIAG_EV(LVFIX_EV_E7V, now); DIAG_EV(LVFIX_EV_E2W, now); e2_state = 0; e2_arm = 0; e39_buf = 0; e38_cont = 0;
              if (e6_bounce_req) { e6_bounce_req = 0; msleep(200); lvg_bounce(LVG_TEST, 6, 0); } e7_post = (uint32_t)get_ms_clock(); }
          if (!ser_on && e2_state == 9u) { DIAG_EV(LVFIX_EV_E2W, now); e2_state = 0; e2_arm = 0; }
        }
        DIAG_EV(LVFIX_EV_HEAPW, now);   /* heap header check (kit) */
        DIAG_EV(LVFIX_EV_DG1, now);   /* DG1 line for each Add (DMA guard) = kit */
        lvfix_rl_ph[0] = 2u;
        bootscr_step(now);
        lck_step(now);
        pg_log_step(now);    /* PH1: return from photo mode (kit / Log to card) */
        pg_rs_step(now);     /* return from photo mode: one full LV re-init (lvfix_photo_rs) */
        now = (uint32_t)get_ms_clock();   /* pg_rs_step can block ~1.7-2.2 s in lv_restart_full: the steps below (FIRE check re-arm pr_t,
                                           * cover) need the time AFTER it - FX918 07.12. [M]: re-init 2222 ms >= 2200 => the check re-armed
                                           * with the stale now ran right away on the restart's frame stats => LVG PR reinit +160 ms (LV flash) */
        mp_step(now);        /* MP1: last ML menu tab saved after the menu closes */
        hz_step(now);        /* HZ1 half-shutter 10x zoom */
        hm_step(now);        /* REC stall watchdog */
        rl_beat = now ? now : 1u; DIAG_EV(LVFIX_EV_HDLOG, now);   /* CL3 line (LV FREEZE) = kit */
        m0_tick(now);        /* log each new LV mode once */
        swp_step(now);       /* SWP1: Canon sensor-cleaning state (RAM reads only), BOOTFIX on change */
        ho1_tick(now);                /* external output gate (end of REC, LV stop) + HDMI1 recon */
        DIAG_EV(LVFIX_EV_P25, now);   /* P25 (kit): passive Frame rate 25 check (1 BOOTFIX line per LV session; call placed after the hot hooks in .text) */
        DIAG_EV(LVFIX_EV_C13X, now);  /* 13X (kit): passive check of the 1x3 preview crop (1 BOOTFIX line per LV session and geometry) */
        lvfix_rl_ph[0] = 3u;
        /* FIRE restore after REC - 1: wait for running LV; 2 s measurement (dv_s_* 1x/s); unhealthy => lv_bounce (MENU => retry up to 10 s) */
        if (!pr_cbr && was && !RECORDING) { pr_state = 1; pr_t = now; pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }   /* without callback: end of RECORDING */
        /* The same FIRE health check also after EVERY other LV start (Crop mood restart 3x3 -> 1x3, Canon MENU), not only after boot and REC:
         * after switching to 1x3 the preview stuttered = FIRE came up unhealthy (boot: 7..8 fps => 1 reinit). At boot bs handles it
         * (bs_active), after REC the callback; here the lv 0 -> 1 edge outside those. */
        {   static int lv_prev = 1; static uint32_t po_seen = 0;
            if (po_seen != photo_open_n + pg_rs_n) { po_seen = photo_open_n + pg_rs_n; lv_prev = 0; if (pr_state == 1) pr_state = 0; }   /* back from photo mode / after its LV re-init = fresh LV start;
                                     * pr_state 1 armed at the return's first LV edge would be evaluated right after our re-init (rl_task was blocked in it)
                                     * with the old pr_t and the frame stats of the restart (full/s 5 / 0) => needless LVG PR reinit 100-170 ms after ours
                                     * (LV flash between two covers) [M FX916 06.12. 1x3 returns #5 #6; also the "1st return after boot ~5 s" case] => re-arm fresh */
            if (lv && !lv_prev && !bs_active && !RECORDING && !ps.on && lvfix_on && !pr_state) { pr_state = 1; pr_t = now; pr_n++; pr_bounce = 0; pr_full0 = pr_rows0 = pr_full1 = 0; pr_why = 0; }
            lv_prev = lv; }
        if (pr_state && RECORDING) pr_state = 0;                       /* new clip before the restore => leave it */
        if (pr_state && !lvfix_on) pr_state = 0;                       /* outside 1x3 (3x3, OFF) there is no FIRE to check; otherwise pr_state hung up to 10 s => "Saving" lock and LVR write ~10 s */
        if (pr_state == 1 && now - pr_t >= 2200u && lv && !LV_PAUSED && lvfix_on && lv_dispsize == 1) {
            int healthy = fire_healthy();
            if (!pr_full0) { pr_full0 = dv_s_full | 0x10000u; pr_rows0 = dv_lastrows; pr_why = (uint32_t)(!pset_armed) | ((uint32_t)!decl_gate() << 1) | ((uint32_t)(dv_s_full < FIRE_FULL_MIN) << 2) | ((uint32_t)(dv_lastrows < 2200u || dv_lastrows == 0xFFFFu) << 3) | ((uint32_t)wd_frozen << 4) | ((uint32_t)(pyr_bad_s >= PYR_BAD_SEC) << 5); pr_pyr0 = pyr_rep_s; }
            if (healthy) pr_state = 0;
            else if (lvg_bounce(LVG_PR, pr_why, 0)) { pr_bounce = 1; pr_state = 2; pr_t = now; }
            else if (now - pr_t >= 10000u) pr_state = 0;              /* menu open etc. => give up */
        }
        /* After EVERY REC the reason was 20 = pyramid in pairs => 1 reinit; checking only fps after it left the preview lagging.
         * After the reinit check the full health again (incl. pyramid); unhealthy => another reinit, max 3. */
        if (pr_state == 2 && now - pr_t >= 3000u) {
            pr_full1 = dv_s_full | 0x10000u; pr_pyr1 = pyr_rep_s;
            if (!fire_healthy() && pr_bounce < 3u && lv && !LV_PAUSED && !RECORDING && lvfix_on && lvg_bounce(LVG_PR, 0x100u | pr_bounce, 0)) { pr_bounce++; pr_t = now; }
            else pr_state = 0;
        }
        if (pr_state == 1 && now - pr_t >= 10000u) pr_state = 0;
        rr_tick(now);     /* post-REC lock episode state (RAM only) - before the cover, which reads the end of "Saving" from it */
        kryt_tick(now);   /* (after fx_pwr_ev rl_task only sleeps => not called after the power switch) */
        if (&lvinfo_zoom_hide) {   /* in magnification the core draws neither the ML info bars nor the audio meter; applied right on the magnify key press */
            const int hold = zm2_t && lv_dispsize == 1 && (int32_t)(now - zm2_t) < 700;   /* magnify key pressed, Canon zoom not switched yet */
            if (!hold) zm2_t = 0;
            const int prev = lvinfo_zoom_hide;
            lvinfo_zoom_hide = hold || gd1_lupa();
            if (zm2_clr || (!prev && lvinfo_zoom_hide)) {   /* bar area at once; letterbox Dim only on the key press (rectangle before magnification) and only on the LCD */
                const int lb = zm2_clr && hdmi_code < 5, y1 = zm2_y1, y2 = zm2_y2;
                zm2_clr = 0; 
                BMP_LOCK( if (&lvinfo_zoom_clear) lvinfo_zoom_clear();
                          if (lb && y1 > 0 && y1 < 240) bmp_fill(COLOR_EMPTY, 0, 0, 720, y1);
                          if (lb && y2 > 240 && y2 < 480) bmp_fill(COLOR_EMPTY, 0, y2, 720, 480 - y2); )
            }
        }
        /* By design no yellow "Saving..." message at the top right: the end of a clip is covered by the "Saving clip" cover; outside the cover
         * (e.g. the FIRE check after an LV restart within 35 s after a clip) it was drawn without saving and drifted right on HDMI. */
        if (fb_by_bounce && (int32_t)(now - fb_bounce_until) > 0) { fb_by_bounce = 0; if (!bs_active && !ps.gui_grab && !ky_st) { canon_gui_enable_front_buffer(0);   /* with a cover active, the end of the cover opens the gate */
                lvfix_cr86[12]++; if (CR86_GM() == 86 && !gui_menu_shown()) { lvfix_cr86[13]++; lvfix_cr86[14] = now; } } }   /* CR86: who opens the gate at GUI 86 */
        {   static uint32_t fbw_t = 0;   /* CR86 FBW: here (runs in all modes incl. the player session), not in kib_ov_tick (which stops in 1x3/3x3) */
            if (lv && CR86_GM() == 86 && !gui_menu_shown() && !canon_gui_front_buffer_disabled()) {
                lvfix_cr86[9]++; lvfix_cr86[11] = now;
                if (!fbw_t) fbw_t = now | 1u; else if (now - fbw_t > lvfix_cr86[10]) lvfix_cr86[10] = now - fbw_t;
            } else fbw_t = 0; }
        if (!kg_on && ml_shutdown_requested && !RECORDING) kg_on = 2;   /* fallback: SHUT_REQ without a power-switch event / end of REC */
        lvfix_rl_ph[0] = 4u;
        if (cl && cl->tick) cl->tick(now);   /* player (lvplay) - pl_step + pl_draw */
        for (int k = 0; k < LVFIX_DIAG_NSLOT; k++) { const struct lvfix_diag_hooks *h = dh[k]; if (h && h->tick) h->tick(now); }   /* kit (lvdbg/lvtest); prod: dh = 0 */
        { static uint32_t wt = 0, ws = 0; if (now - wt >= 200u) { wt = now; int sec = (now - ws >= 1000u); if (sec) ws = now; wd_step(now, sec); } }   /* 5x/s */
        lvg_tick(now);   /* check 3 s after a reinit */
        DIAG_EV(LVFIX_EV_AB1, now);   /* AB1: slow-session recon (kit, passive) */
        DIAG_EV(LVFIX_EV_TSR, now);   /* TS1: per-second time series (kit, passive) */
        if (was && !rec) { rr_raw = rr_np != rr_npl ? 1u : 0u; rr_npl = rr_np; rr_recend = now ? now : 1u; }   /* RAW clip = PREPARING since the previous end */
        was = rec;
        DIAG_EV(LVFIX_EV_RLS | (rec ? LVFIX_EV_F_REC : 0), now);   /* REC log state machine LVR (rl_state) + LVR collection and write = kit (nothing without the kit) */
    }
}
/* Debug kit present (lvdbg attached as slot 0 of the diag API) => other modules show their test menu items (lvplay); without lvdbg = release.
 * Stays 1 after detach (the kit detaches only at deinit). */
volatile int lvfix_dbgkit = 0;
/* diag API: attach = store the client pointer and precompute the taps (max 1 client per tap). Slot 0 = lvdbg (sets lvfix_dbgkit), 1 = lvtest. */
static int diag_attach(int slot, const struct lvfix_diag_hooks *h)
{
    if (slot < 0 || slot >= LVFIX_DIAG_NSLOT || lvfix_blocked) return -1;
    if (slot == LVFIX_DIAG_SLOT_DBG && h) lvfix_dbgkit = 1;
    const struct lvfix_diag_hooks *o = dh[slot ^ 1];
    if (h && o && ((h->engio && o->engio) || (h->edo && o->edo) || (h->rov && o->rov) || (h->ev && o->ev) || (h->stop && o->stop) || (h->win && o->win) || (h->start && o->start)
                   || (h->ev2 && o->ev2) || (h->log && o->log))) return -2;
    dh_engio = 0; dh_edo = 0; dh_rov = 0; dh_ev = 0; dh_stop = 0; dh_win = 0; dh_start = 0; dh_ev2 = 0; dh_log = 0;   /* switch: turn the taps off first (the hook reads the pointer once) */
    dh[slot] = h;
    const struct lvfix_diag_hooks *a = dh[0], *b = dh[1];
    dh_engio = (a && a->engio) ? a->engio : (b && b->engio) ? b->engio : 0;
    dh_edo   = (a && a->edo)   ? a->edo   : (b && b->edo)   ? b->edo   : 0;
    dh_rov   = (a && a->rov)   ? a->rov   : (b && b->rov)   ? b->rov   : 0;
    dh_ev    = (a && a->ev)    ? a->ev    : (b && b->ev)    ? b->ev    : 0;
    dh_stop  = (a && a->stop)  ? a->stop  : (b && b->stop)  ? b->stop  : 0;
    dh_win   = (a && a->win)   ? a->win   : (b && b->win)   ? b->win   : 0;
    dh_start = (a && a->start) ? a->start : (b && b->start) ? b->start : 0;
    dh_ev2   = (a && a->ev2)   ? a->ev2   : (b && b->ev2)   ? b->ev2   : 0;
    dh_log   = (a && a->log)   ? a->log   : (b && b->log)   ? b->log   : 0;
    return 0;
}
/* OG2PF (5.7K 2.46 preview from RAM, lever lvfix_og2pf, default 0, set by lvtest): measured - ch4 armed at the x1 STOP loses the first
 * rows of the sensor stream (~2.975 ms after the STOP) when the RD start (our START hook C0F42000=1 + ~215 us, it waits for Canon ch13)
 * comes later than ~2.75 ms (loss 0/45 below 2.75 ms, 5/10 above 2.85 ms) => flashes of a shifted magenta frame. Canon's START is the
 * end of the chain STOP list -> StopPreproPath -> StartPreproPath -> SSLT start, so every us our hooks spend in that window delays it
 * (same class as K-D1 during REC, HP1F in 720p, LVF1 in 40p). In this mode og2 needs in the window only C0F380F0 (latch -> e2_hookA),
 * C0F42000 (0x80000000 SSLT stop -> e6, 1 = START -> e2_hook_in) and the x1 STOP / START lists (rov); from the 4th frame (e3_done >= 4,
 * e6_first) the TB set is no longer substituted (a1f_e12skip). OG2PF = from the x1 STOP list until C0F42000=1 the engio hook returns at
 * once except that set, edo returns at once, rov returns at once except the x1 STOP / START list. RAM only, live checks in the hooks. */
volatile uint32_t __attribute__((used, section(".data"))) lvfix_og2pf = 1;   /* decided [M FX952 ABAB: START -280 us, 0/693 lost]; during REC only with lvfix_es246 */
static volatile uint32_t og2pf_act = 0;
static volatile uint32_t og2pf_c[10];   /* [0] x1 STOPs with the window active [1] engio filtered [2] engio passed (set) [3] edo filtered
                                        * [4] rov lists filtered [5] window ended by C0F42000=1 [6] window ended by the live state [7] x1 STOPs with the lever on
                                        * [8] windows active during REC [9] engio filtered during REC */
static void og2pf_upd(void)   /* x1 STOP list (every frame), RAM only */
{
    og2pf_act = 0;
    if (!lvfix_og2pf) return;
    og2pf_c[7]++;
    if ((RECORDING && !(og2_rec && lvfix_es246)) || fx_pwr_ev || !a3_on || !og2_on || lvfix_on || ps.on || lv_dispsize != 1 || e3_done < 4u || !e6_first || dh_engio || dh_edo || dh_rov) return;
    og2pf_act = 1u; og2pf_c[0]++; if (RECORDING) og2pf_c[8]++;
}
static inline int og2pf_live(void) { return (!RECORDING || (og2_rec && lvfix_es246)) && a3_on && og2_on && e3_done >= 4u; }   /* during REC only with ES246 (same lever) */
static int __attribute__((noinline)) og2pf_filt(const uint32_t *regs)   /* 1 = filter out _EngDrvOut in the window */
{
    if (!og2pf_live()) { og2pf_act = 0; og2pf_c[6]++; return 0; }
    const uint32_t r = regs[0];
    if (r == 0xC0F42000u) { og2pf_c[2]++; if (regs[1] == 1u) { og2pf_act = (lvfix_og2pfs && RECORDING) ? 2u : 0u; og2pf_c[5]++; } return 0; }   /* SSLT stop (e6) / START (e2_hook_in) = end of the window */
    if (r == 0xC0F380F0u) { og2pf_c[2]++; return 0; }   /* latch -> e2_hookA */
    if (og2pf_act == 2u) {   /* OG2PFS: after C0F42000=1 until the START list */
        if ((r & 0xFFFFF000u) == 0xC0F38000u || (r & 0xFFFFF000u) == 0xC0F08000u || (r & 0xFFFFF000u) == 0xC0F05000u || E14_REG(r)) { og2pfs_c[1]++; return 0; }
        og2pfs_c[0]++; return 1; }
    og2pf_c[1]++; if (RECORDING) og2pf_c[9]++; return 1;
}
static int __attribute__((noinline)) og2pf_rov(uint32_t a)   /* 1 = filter out this list in the window (all except the x1 STOP / START list) */
{
    if (!og2pf_live()) { og2pf_act = 0; og2pf_c[6]++; return 0; }
    a &= 0x0FFFFFFFu;
    if (a == (0xFF95C360u & 0x0FFFFFFFu) || a == (0xFF95C2F8u & 0x0FFFFFFFu)) return 0;
    og2pf_c[4]++; return 1;
}
void lvfix_og2pf_stat(uint32_t *o) { for (int k = 0; k < 10; k++) o[k] = og2pf_c[k]; }   /* lvtest (10 words) */
void lvfix_og2pf_reset(void) { for (int k = 0; k < 10; k++) og2pf_c[k] = 0; }
static void lvf1_upd(void)   /* x1 STOP (every frame) - decision for this frame's window; RAM only + crop_mood_hfr(2) (crop_rec, RAM) */
{
    lvfix_lvf1[0] = 1u;
    if (RECORDING || fx_pwr_ev || PL_HW_ON || lv_dispsize != 1 || ps.on || (e2_arm | e3_left | e3_route | e2_state) || x5d_trk || dh_engio || dh_edo
        || !&crop_mood_hfr || crop_mood_hfr(10) != 1) { lvf1_act = 0; lvfix_lvf1[1] = 0; return; }   /* 3x3 40p LV only (row id 40) */
    lvfix_lvf1[2]++;
    lvf1_act = 1u; lvfix_lvf1[1] = 1u; lvfix_lvf1[3]++;
}
static void __attribute__((noinline)) h7f_upd(void)   /* HP1F: 720p STOP (every frame) - prefilter decision for this frame's engio calls (HP1 arm B, as measured in FX847); RAM only */
{
    if (!lvfix_hp1_on || RECORDING || fx_pwr_ev || PL_HW_ON || lv_dispsize != 1 || ps.on || (e2_arm | e3_left | e3_route | e2_state) || x5d_trk || dh_engio || !hfr720()) { h7f_act = 0; return; }
    h7f_act = 1u; lvfix_hp1f[11]++;
}
static int __attribute__((noinline)) h7f_filt(const uint32_t *regs)   /* 1 = filter out _EngDrvOut (Canon 720p HFR LV, HP1 arm B); live state RAM only, like lvf1_filt */
{
    if (RECORDING) { h7f_act = 0; return 0; }
    if (PL_HW_ON || (e2_arm | e3_left | e3_route | e2_state) || x5d_trk || dh_engio) { h7f_act = 0; lvfix_hp1f[14]++; return 0; }
    switch (regs[0]) {
    case 0xC0F42000u: case 0xC0F380F0u: case 0xC0F383D4u: case 0xC0F383DCu: lvfix_hp1f[13]++; return 0;   /* the LVF1 set (e2_hook / x5 window registers) */
    case 0xC0F2E02Cu: case 0xC0F38024u: case 0xC0F2E03Cu: case 0xC0F38070u: case 0xC0F42014u: case 0xC0F4204Cu: case 0xC0F38080u: case 0xC0F38094u:
        lvfix_hp1f[15]++; return 0;   /* HP1 keys (hp1_emap): always reach hp1_eng */
    }
    lvfix_hp1f[12]++; return 1;
}
static int __attribute__((noinline)) lvf1_filt(const uint32_t *regs)   /* 1 = filter out _EngDrvOut; live state RAM only - REC / arming / mode change between STOPs => act 0 until the next STOP */
{
    if (RECORDING) { lvf1_act = 0; return 0; }
    if (PL_HW_ON || (e2_arm | e3_left | e3_route | e2_state) || x5d_trk || dh_engio) { lvf1_act = 0; lvfix_lvf1[8]++; return 0; }
    const uint32_t r = regs[0]; lvfix_lvf1[4]++;
    if (r != 0xC0F42000u && r != 0xC0F380F0u && r != 0xC0F383D4u && r != 0xC0F383DCu) { lvfix_lvf1[5]++; return 1; }   /* pass C0F42000 / e2_hook / x5 window registers (same set as the REC prefilter) */
    lvfix_lvf1[6]++; return 0;
}
/* hook wrappers (time measurement in the STOP->START window) */
static void sslt_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; lm_sync(); hk_calls[0]++; sslt_hook_b(regs, stack, pc); }
static void engio_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; a3x_ec++;   /* A3X: engio calls per window (RAM) */
    a3g_note(regs[0], regs[1]);   /* A3G: Canon writes latch -> START list (sampled frames) */
    if (regs[0] == 0xC0F380F0u) { if (regs[1] == 0u) a3x_note(0xA4u); }
    else if (regs[0] == 0xC0F42000u) { if (regs[1] == 1u) a3x_note(0xA5u); else if (regs[1] == 0x80000000u) a3x_note(0xA6u); }   /* A3X: latch / SSLT start / stop (both previews) */
    if (kd1_act && RECORDING && regs[0] != 0xC0F42000u && regs[0] != 0xC0F380F0u && regs[0] != 0xC0F383D4u && regs[0] != 0xC0F383DCu) { r5_eng++; kd1_c[1]++; return; }   /* REC prefilter */
    if (RECORDING) {
        if (!r5_keep && !og2_rec) { if (in_win) eng_rwin++; return; }   /* during REC return at once (x5 tracking/window only outside REC); counts EDO in the window during REC; except og2_rec (OG2 path in a1) */
    }
    if (lvfix_og9pf && og2_rec && RECORDING) {   /* OG9PF: only what engio_hook_b uses during REC */
        const uint32_t r = regs[0], b = r & 0xFFFFF000u;
        if (b != 0xC0F38000u && b != 0xC0F08000u && b != 0xC0F05000u && r != 0xC0F42000u && !E14_REG(r)) { og9_c[0]++; return; }
        og9_c[1]++; }
    if (og2pf_act && og2pf_filt(regs)) return;   /* OG2PF: 2.46 preview from RAM, window x1 STOP -> START outside REC (lever lvfix_og2pf) */
    if (lvf1_act && lvf1_filt(regs)) return;   /* prefilter outside REC in 3x3 40p - only AFTER the REC returns (REC path unchanged); body noinline (keeps the REC path registers) */
    if (h7f_act && h7f_filt(regs)) return;   /* HP1F: prefilter in Canon 720p HFR LV (HP1 arm B) */
    if (x5d_trk) x5d_poll();   /* x5 tracking poll */
    uint32_t xa;
    if ((regs[0] == 0xC0F383D4u || regs[0] == 0xC0F383DCu) && (xa = x5_wm) >= 3270u && xa <= 3273u
        && crop_preset_index == 3 && (uint32_t)crop_x5_w == xa) {   /* precomputed mode (m0_tick) + cheap live check (preset switch), not x5_act() ~470x/frame */   /* left/right tile window (crop_rec writes the left one); x5_wt */
        uint32_t x1 = ((xa == 3270u) ? x5_win_tile() : x5_wt) ? 349u : 29u, x2 = x1 + 507u;
        regs[1] = (regs[0] == 0xC0F383D4u) ? (0x822A8000u | x1) : (0x85428000u | x2); x5_wsub++; }
    if (RECORDING) { if (r5_keep || og2_rec) { r5_eng++; hk_calls[1]++; if (kd1_act) kd1_c[2]++;
            engio_hook_b(regs, stack, pc); if (regs[0] == 0xC0F42000u && regs[1] == 0x80000000u) a3x_note(0xA7u); }   /* A3X: end of our SSLT stop hook */
        return; }   /* during REC return at once (Canon window measured +130 us otherwise); r5: a1 hook also during REC (no m15; x5: lvfix_on 0 => no engio_fast) */
    { void (*const t)(const uint32_t *) = dh_engio; if (t) t(regs); }   /* diag tap (lvtest Canon path log); 0 without the kit */
    if (lvfix_hp1_on) hp1_eng(regs);   /* HP1 (Canon 720p 50 fps, x1 entry) after the tap: the kit sees Canon's values */
    hk_calls[1]++; if (in_win) eng_win++; engio_hook_b(regs, stack, pc); }
static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; if (RECORDING) return;
    if (og2pf_act && og2pf_live()) { og2pf_c[3]++; return; }   /* OG2PF: og2 needs nothing from edo */
    if (lvf1_act && !PL_HW_ON && !(e2_arm | e3_left | e3_route | e2_state) && !dh_edo) { lvfix_lvf1[7]++; return; }   /* prefilter outside REC in 3x3 40p */
    lm_sync();
    { void (*const t)(const uint32_t *) = dh_edo; if (t) t(regs); }   /* diag tap */ hk_calls[3]++; edo_hook_b(regs, stack, pc); }
static void rov_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return;
    a3x_note(regs[0]);   /* A3X: list axis in the window (RAM only) */
    if (a3g_on && (((regs[0] ^ 0xFF95C2F8u) & 0x0FFFFFFFu) == 0u || ((regs[0] ^ 0xFF95C360u) & 0x0FFFFFFFu) == 0u)) a3g_on = 0;   /* A3G: START list (or a STOP) ends */
    if (og2pf_act == 2u && (regs[0] & 0x0FFFFFFFu) == 0x0F95C2F8u) og2pf_act = 0;   /* OG2PFS: START list = end of the window */
    if (og5rs_pend) { const uint32_t la = regs[0] & 0x0FFFFFFFu;   /* OG5RS: START list => RD chain; x1 STOP without a START list => drop */
        if (lvfix_og5rv ? la == 0x00033C38u : la == 0x0F95C2F8u) { if (lvfix_og5rv) og5rv_c++; og5rs_go(); }   /* OG5RV: VD list 33C38 */
        else if (la == 0x0F95C360u) { og5rs_pend = 0; og5rs_c[2]++; } }
    if (og2pf_act && og2pf_rov(regs[0])) return;   /* OG2PF: only the x1 STOP / START list in the window */
    if (rq.on && RECORDING) { const uint32_t b = regs[0], n = rq.n; for (uint32_t i = 0; i < n; i++) if (rq.a[i] == b) { rq.hit++; return; } }   /* learned rc_skip list => return at once */
    { void (*const t)(const uint32_t *) = dh_rov; if (t && !RECORDING) t(regs); }   /* diag tap (outside REC) */ hk_calls[5]++; if (in_win) rov_win++; uint32_t t = hk_t0(); const uint32_t a3l = regs[0]; rov_hook_b(regs, stack, pc); hk_t1(t, 5, regs);
    if (((a3l ^ 0xFF95C360u) & 0x0FFFFFFFu) == 0u) a3x_note(0xA0u); }   /* A3X: end of our x1 STOP hook */
/* Vertical stripes 10/12 bit in the preview during REC (RAW clean, player clean) are presumably the Hivshd H table (the only column table
 * between the RAW tap 0x10 and the push; Canon uploads it EVERY frame: SetEDmac(0x18, r4[0x30]+0x1040, desc 0x325C0, 0x40000000) = H1st,
 * then r4[0x30] = H2nd; 2080 x u16). Replacing it with a flat table of the same size (median of even and odd columns separately) is an
 * INPUT of the derivation via SetEDmac (pattern a1h_sed), only during REC in 1x3 with analog bit depth 10/12/9/8 bit and the option On;
 * otherwise Canon unchanged. Passively (also with Off) the content is copied to the log once per source address / signature change
 * (8 words) (min/max/median/head). No reads outside the RAM table, no MMIO. */
#define HF_N 2080u
#define HF_SL 4u   /* measured: bad 6076/6486 = Canon reads the table from more than 2 addresses => key by CONTENT (signature), 4 slots */
static uint16_t *hf_buf;   /* HF_SL x HF_N u16 (x5: 2 x HF_N5), 64-B aligned; v1.0: allocated at init (fh_alloc) instead of 16.6 kB .bss in the module blob; 0 = no flat table (Canon) */
static volatile uint32_t hf_nsl = 0;
/* In x5 (X0 4K/UHD/3K, 3.5K = crop_preset_index 5) Canon uploads the Hivshd H table THE SAME way, only with another descriptor and length:
 * SetEDmac(0x18, r4[0x30]+0x1D40 / r4[0x30], desc 0x329AC, 0x40000000), 7488 B = 3744 u16 (ROM FF4942B4..C8, FF4943C4..D4) => in X0 12 bit
 * during REC push x4 + lift G+8 WITHOUT Flat = the "OFF G+8" configuration that had stripes in 1x3 (measured); hf_sub in X0 0 (measured).
 * x5 slots (2 x 3744) in the same buffer (X0 and 1x3 never at the same time); slots only for the table kind of the ACTIVE preset
 * (1x3 = x1, index 5 = x5) => an occasional x1 table in X0 (measured: seen +12 / 68 s) does not break them. */
#define HF_N5 3744u
static volatile uint32_t hf_kind = 0, hf5_seen = 0, hf5_sub = 0, hf5_reset = 0;
static inline uint16_t *hf_slot(uint32_t k) { return hf_buf + k * (hf_kind == 5u ? HF_N5 : HF_N); }   /* x5: slot 1 starts at 7488 B (64 B alignment) */
static uint16_t hf_tmp[HF_N5 / 2u];
static volatile uint32_t hf_src[HF_SL], hf_sig[HF_SL], hf_seen, hf_sub, hf_bad, hf_chg;
static uint32_t hf_med[HF_SL][2], hf_min[HF_SL], hf_max[HF_SL], hf_dist[HF_SL];
static uint16_t hf_head[HF_SL][8];
static void hf_sort(uint16_t *a, uint32_t n) { for (uint32_t gap = n / 2u; gap; gap /= 2u) for (uint32_t i = gap; i < n; i++) { uint16_t v = a[i]; uint32_t j = i; while (j >= gap && a[j - gap] > v) { a[j] = a[j - gap]; j -= gap; } a[j] = v; } }
static uint8_t hf_bm[HF_SL];   /* mode the slot was built for (1 Smooth, 2 Flat) */
static void hf_build(uint32_t k, uint32_t sa, uint32_t mode, uint32_t n)   /* n = table length (x1 2080, x5 3744) */
{
    volatile const uint16_t *s = (volatile const uint16_t *)(sa | 0x40000000u);
    volatile uint16_t *w = (volatile uint16_t *)((uint32_t)hf_slot(k) | 0x40000000u);
    uint32_t mn = 0xFFFFu, mx = 0;
    for (uint32_t i = 0; i < n; i++) { uint32_t v = s[i]; if (v < mn) mn = v; if (v > mx) mx = v; }
    for (uint32_t ph = 0; ph < 2u; ph++) {
        for (uint32_t i = 0; i < n / 2u; i++) hf_tmp[i] = s[2u * i + ph];
        hf_sort(hf_tmp, n / 2u);
        hf_med[k][ph] = hf_tmp[n / 4u];
        if (ph == 0) { uint32_t d = 1; for (uint32_t i = 1; i < n / 2u; i++) if (hf_tmp[i] != hf_tmp[i - 1u]) d++; hf_dist[k] = d; }
    }
    if (mode == 2u) for (uint32_t i = 0; i < n; i++) w[i] = (uint16_t)hf_med[k][i & 1u];   /* Flat: green tint over the whole image (measured) - loss of the slow colour gradient */
    else {   /* Smooth: a running MEDIAN tints green where the stripes were strongest. Canon expresses a fractional gain by alternating 1 step
         * between neighbouring columns (= the stripes; step 1/512 x pedestal ~2047 ~ 4 LSB); a median drops the fraction => the pedestal
         * shifts per phase (tint). Instead: blocks of 32 samples of one phase keep the EXACT block mean (integer: r samples 1 higher in
         * a contiguous run, the rest base; the run alternates start/end per block); zeros (OB columns) stay 0 and are not averaged =>
         * the fine alternation is gone, at most one step per block, the local mean gain (colour, brightness) is unchanged. */
        for (uint32_t ph = 0; ph < 2u; ph++) {
            for (uint32_t i = 0; i < n / 2u; i++) hf_tmp[i] = s[2u * i + ph];
            for (uint32_t b0 = 0, bi = 0; b0 < n / 2u; b0 += 32u, bi++) {
                const uint32_t b1 = b0 + 32u < n / 2u ? b0 + 32u : n / 2u;
                uint32_t sum = 0, n = 0;
                for (uint32_t i = b0; i < b1; i++) if (hf_tmp[i]) { sum += hf_tmp[i]; n++; }
                if (!n) { for (uint32_t i = b0; i < b1; i++) w[2u * i + ph] = 0; continue; }
                const uint32_t base = sum / n, r = sum - base * n;   /* r samples get base + 1 */
                uint32_t seen = 0;
                for (uint32_t i = b0; i < b1; i++) {
                    if (!hf_tmp[i]) { w[2u * i + ph] = 0; continue; }
                    const uint32_t hi = (bi & 1u) ? (seen >= n - r) : (seen < r);   /* even block: +1 at the start, odd block: at the end */
                    w[2u * i + ph] = (uint16_t)(base + (hi ? 1u : 0u)); seen++;
                }
            }
        }
    }
    hf_bm[k] = (uint8_t)mode;
    for (uint32_t i = 0; i < 8u; i++) hf_head[k][i] = s[i];
    hf_min[k] = mn; hf_max[k] = mx; hf_src[k] = sa;
}
static int lvfix_hflat_sub(void) { return (int)(hf_sub + hf5_sub); }   /* number of substitutions (lvtest, tel), x1 + x5 */
static void hflat_sed(uint32_t *regs)
{
    if (regs[0] != 0x18u || regs[3] != 0x40000000u) return;
    const uint32_t kind = regs[2] == 0x325C0u ? 1u : regs[2] == 0x329ACu ? 5u : 0u;   /* x1 H (2080) / x5 H (3744) */
    if (!kind) return;
    if (kind == 1u) hf_seen++; else { hf5_seen++; lvfix_hf5[0] = hf5_seen; }
    if (!hf_buf) return;   /* allocation at init failed => Canon's table, no passive copy */
    const int pi = &crop_preset_index ? crop_preset_index : -1;
    if (kind == 5u ? (pi != 5 && pi != 3) : pi != 1) return;   /* FX933: x5 also for the 1x1 33K presets (index 3: 3.3K/3K/2.8K/2.5K) - their Centre preview
                                                                * during REC at 10/9/8 bit had the 30.10. stripes (Canon H table x push) [M STABLE_14 + FX928] */   /* slots only for the table kind of the active preset (1x3 x1, index 5 x5); elsewhere Canon tables stay unchanged */
    if (kind != hf_kind) { hf_kind = kind; hf_nsl = 0; }   /* shared buffer => a different kind rebuilds the slots */
    const uint32_t n = kind == 5u ? HF_N5 : HF_N, nsl = kind == 5u ? 2u : HF_SL;
    const uint32_t sa = regs[1] & ~0x40000000u;
    volatile const uint16_t *s = (volatile const uint16_t *)(sa | 0x40000000u);
    const uint32_t sig = s[2] * 31u + s[100] * 17u + s[517] * 13u + s[1034] * 7u + s[1301] * 5u + s[1700] * 3u + s[2002] * 11u + s[2078];
    const uint32_t mode = &crop_mood_hflat && crop_mood_hflat() == 2 ? 2u : 1u;   /* Off (0) and Smooth (1) build Smooth (passive dump), 2 = Flat */
    uint32_t k = 0; while (k < hf_nsl && hf_sig[k] != sig) k++;
    if (k == hf_nsl && hf_nsl >= nsl && kind == 5u && !RECORDING) { hf_nsl = 0; k = 0; hf5_reset++; }   /* x5 has only 2 slots => new content outside REC rebuilds the slots */
    if (k == hf_nsl) { if (hf_nsl >= nsl) { hf_bad++; return; } hf_build(k, sa, mode, n); hf_sig[k] = sig; hf_nsl = k + 1u; hf_chg++; }   /* new table (content) => own slot */
    else if (hf_bm[k] != mode && !RECORDING) { hf_build(k, sa, mode, n); hf_chg++; }   /* mode changed in the menu (outside REC) => rebuild */
    const int act = &crop_mood_hflat && crop_mood_hflat() && RECORDING
        && &mlvl_bits[0] && mlvl_bits[2] != 0 && mlvl_bits[2] < 5u && hf_max[k] != hf_min[k];   /* preset already checked above */
    if (!act) return;
    regs[1] = ((uint32_t)hf_slot(k)) | 0x40000000u; if (kind == 5u) { hf5_sub++; lvfix_hf5[1] = hf5_sub; } else hf_sub++;
}
static void sed_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; lm_sync(); hk_calls[6]++; if (in_win) sed_win++; hflat_sed(regs); a1h_sed(regs); fh_sed(regs); x5t0_sed(regs); sed_hook_b(regs, stack, pc); }   /* a1h_sed (x5) / fh_sed (720p HP1 B): HIV V table, before the M0 record */
static void ssd_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; lm_sync(); hk_calls[7]++; x5_ssd_hook(regs); DIAG_LOG(LVFIX_LOG_SSD, (uint32_t)regs, 0, 0); ssd_hook_b(regs, stack, pc); }   /* x5_ssd_hook: k1 slot V row (after the passive capture) */   /* x5; x1 3x3 slot (passive) */
static void pya_gr_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; hk_calls[9]++; pya_gr_hook_b(regs, stack, pc); }
static void pya_aw_hook(uint32_t *regs, uint32_t *stack, uint32_t pc) { if (fx_pwr_ev) return; hk_calls[10]++; pya_aw_hook_b(regs, stack, pc); }
extern int GetSizeOfMaxRegion(int *max_region);   /* Canon (core: mem.c GetMaxRegionForAllocateMemory) */
/* lvfix does NOT allocate the diag pool (LVR history, player E12/E7 records, TS1): in prod there is no diagnostic memory and lvfix
 * does not depend on it. The kit (lvdbg) in hooks.init: n = mem(0, 0), allocates, mem(p, n); lvfix only splits it.
 * Without the pool the pointers are 0 and the writers record nothing (rl_add, e12_note, e7_*, tsr_tick). */
static uint32_t diag_mem(void *pv, uint32_t got)   /* p = 0 => required size; otherwise 0 = accepted, 1 = rejected (too small / Canon image memory) */
{
    uint32_t o[9], n = 0;
#define MEM1_ADD(i, b) do { n = (n + 31u) & ~31u; o[i] = n; n += (uint32_t)(b); } while (0)
    MEM1_ADD(0, RL_HIST);
    MEM1_ADD(4, E12_N * 4u * 3u + E12_N * 2u); MEM1_ADD(5, D4_N * E7_NR * 4u * 2u); MEM1_ADD(6, 4u * 2u * 128u * 4u);
    MEM1_ADD(7, TSR_N * sizeof(tsr_e)); MEM1_ADD(8, TSR_BUF_SZ);
#undef MEM1_ADD
    n = (n + 31u) & ~31u;
    if (!pv) return n + 32u;
    uint8_t *p = pv;
    if (got < n + 32u || !mem1_low((uint32_t)p) || mem1_pool || lvfix_blocked) return 1;   /* never into Canon image memory */
    memset(p, 0, n + 32u);
    uint8_t *b = (uint8_t *)(((uint32_t)p + 31u) & ~31u);
    rl_hist = (char *)(b + o[0]);
    e12_a = (uint32_t *)(b + o[4]); e12_v = e12_a + E12_N; e12_nv = e12_v + E12_N; e12_src = (uint8_t *)(e12_nv + E12_N); e12_fr = e12_src + E12_N;
    e7_st = (void *)(b + o[5]); e7_sp = e7_st + D4_N; e7_blk = (void *)(b + o[6]);
    tsr_r = (tsr_e *)(b + o[7]); tsr_buf = (char *)(b + o[8]);
    mem1_pool = (uint32_t)p; mem1_sz = n + 32u;
    return 0;
}
static void *hf_mem;
static void fh_alloc(void)   /* F-H buffers at init (like the kit's diag pool): heap only (below MEM1_LOW), never Canon image memory; + the H flat slots */
{
    {   void *m = malloc(HF_SL * HF_N * 2u + 64u);
        if (m && !mem1_low((uint32_t)m)) { free(m); m = 0; }
        hf_mem = m; hf_buf = m ? (uint16_t *)(((uint32_t)m + 63u) & ~63u) : 0; }
    for (int k = 0; k < 2; k++) {
        void *m = malloc(FH_WORDS * 4u + 64u);
        if (m && !mem1_low((uint32_t)m)) { free(m); m = 0; }
        fh_mem[k] = m; fh_buf[k] = m ? (uint32_t *)(((uint32_t)m + 63u) & ~63u) : 0;
    }
    sync_caches();   /* no dirty cache line over the buffers: they are written only through the uncached alias and read by EDMAC */
}
static unsigned int cam_dump_init(void)
{
    if (!is_camera("5D3", "1.2.3")) { lvfix_blocked = 1; printf("lvfix: only for 5D3 1.2.3 => disabled\n"); return 1; }   /* ROM patches and MMIO only for 5D3 1.2.3; init error => ML disables the cbr + prop handlers, API returns 0 */
    {   int mx = 0; mem1_free0 = (uint32_t)GetFreeMemForAllocateMemory(); if (!GetSizeOfMaxRegion(&mx)) mem1_max0 = (uint32_t)mx;   /* AllocateMemory state right after module load */
        const struct lvfix_diag_hooks *k = dh[LVFIX_DIAG_SLOT_DBG]; if (k && k->init) k->init(); }   /* the kit allocates its diag pool (nothing in prod) */
    fh_alloc();   /* F-H (HP1 B 720p) buffers, 2 x ~16.5 kB */
    sk_fn =((void *)mlv_rec_skip_frames != (void *)ret_0) ? mlv_rec_skip_frames : 0;   /* frames are dropped only at clip start (SK_OK) */
    if ((void *)mlv_rec_register_cbr != (void *)ret_0) pr_cbr = mlv_rec_register_cbr(1u << 3, (void *)pr_stopped_cbr, 0) ? 1u : 0u;   /* MLV_REC_EVENT_STOPPED (1 << 3) */
    if ((void *)mlv_rec_register_cbr != (void *)ret_0) r0_cbr = mlv_rec_register_cbr((1u << 7) | (1u << 3), (void *)r0_rec_cbr, 0) ? 1u : 0u;
    r4b_sem = create_named_semaphore("lvfix_r4b", 0);
    ky_sem = create_named_semaphore("lvfix_kryt", 1);   /* palette lock (tick vs kryt_yield) */   /* r0_rec_cbr above: PREPARING / STOPPED */
    bs_pal0 = (uint32_t)shamem_read(LCD_Palette[0]);   /* palette index 0 at load (cover black = the core isolation holds) */
    if (bs_on) { { struct tm t; LoadCalendarFromRTC(&t); ia_cand = ia_sel(t.tm_mon, t.tm_mday); }   /* alternate intro page */
        intro_t0 = (uint32_t)get_ms_clock() | 1u; bs_active = 1; be_install();
        /* The core draws the screen from the start (boot_screen.h; no "Config" message, the palette covers the live image) => just take it over;
         * own black background only when the core did not show the screen */
        if (boot_screen_active()) boot_screen_claim(); else bs_fill(COLOR_BLACK);
        /* Global Draw OFF during the intro screen (with GD ON the ML overlay showed over the intro and the live image flashed); bs_end restores it */
        if (&kib_global_draw_lv) bs_gd_prev = kib_global_draw_lv(0) & 1;
        /* Priority 0x1d, not 0x1e: the core ml_init (0x1e) calls scan_A5A5 ~1.9 s after start (5D3: 16 MB ROM1 word by word, ~1.6 s of
         * full CPU, then the task ends); bs_task at the same priority waited 3.3-3.4 s in msleep (phase 2 only at +3.9 s), while
         * ctl_task (0x1d) kept getting CPU (measured). The boot screen UI task runs above that (~0.1 s for the whole intro). */
        task_create("lvfix_boot", 0x1d, 0x1000, bs_task, 0); }   /* right at module load */
    {   void *bb = fio_malloc(1440u * 100u + 64u);   /* black area for DMA clearing of the bars (UYVY 0) */
        if (bb) { bars_blk = (uint8_t *)((((uint32_t)bb + 31u) & ~31u) | 0x40000000u); memset(bars_blk, 0, 1440u * 100u); } }
    task_create("lvfix_rlog", 0x1f, 0x2000, rl_task, 0);   /* 15 s REC log; 8 kB stack (strings up to ~3.5 kB; heap is scarce). rl_task also runs the player tick (pl_tick)
                                                            * and the autotest tick (lvtest t0_tick 588 B + clip header reads + FIO); 4 kB gave ML "stack overflow" (tskmon, free < 256) */
    for (int m = module_get_next_loaded(-1); m >= 0; m = module_get_next_loaded(m)) {
        const char *mn = module_get_name(m);
        if (mn && !strcmp(mn, "cam_dump")) { lvfix_blocked = 1; break; }
    }
    if (lvfix_blocked) { printf("lvfix: cam_dump loaded => lvfix INACTIVE\n"); return 0; }
    r1_set((uint32_t)get_ms_clock());   /* r1_set right at load, before ctl_task (if the EEKO image is not there yet, rl_task completes it) */
    vbr_alloc();      /* memory at module load, NOT while LV runs */
    t_init = (uint32_t)get_ms_clock();
    /* Created without a gate: a gated task that silently does not run leaves its log data empty. */
    task_create("b1455_ctl", 0x1d, 0x2000, ctl_task, 0);   /* control task, 50 ms */

    fx_pwr_ret = patch_hook_function((uint32_t)&handle_common_events_startup, MEM((uint32_t)&handle_common_events_startup), &fx_pwr_hook, "lvfix: power switch (crop + player)");
    sslt_ret = patch_hook_function(SSLT_HOOK_ADDR, SSLT_HOOK_ORIG, &sslt_hook,
                                   "cam_dump RAMP: SSLT out-window +0x1c");
    engio_ret = patch_hook_function(ENGIO_HOOK_ADDR, ENGIO_HOOK_ORIG, &engio_hook,
                                    "cam_dump PAN: preview window corners");
    /* Do NOT hook 0xFF290F98: crop_rec installs its own hook at the same address ("crop_rec: video timers hook") and applies the
     * 1x3 preset through it. Ours was installed first (at module load), crop_rec only when the preset is enabled => its hook did
     * not take and the preset was never applied (measured: 3x3 stayed, 528011b instead of 962011b, even with no writes from us). */
    
    edo_ret = patch_hook_function(EDO_HOOK_ADDR, EDO_HOOK_ORIG, &edo_hook,
                                  "cam_dump EDO: EngDrvOuts EDMAC#9 descriptor");


    ply_ret = patch_hook_function(PLY_ADDR, PLY_ORIG, &ply_hook, "lvfix: player ssdev message");   /* passive */
    dg_ret = patch_hook_function(0xFF1FA244u, 0xE92D4FF8u, &dg_hook, "lvfix: AddExMem1Unit DMA guard");   /* expected instruction push {r3-fp,lr} (checked in ROM1.BIN) */   /* DMA guard (always active) */
    e2_ret = 0;   /* ROM hook E2 not installed (it had no effect at runtime); triggered through the engio hook (C0F42000 = 1) */
    /* 0xFF290F9C, not F98: crop_rec hooks F98, a collision would break the 1x3 preset. */
    rov_ret = patch_hook_function(ROV_HOOK_ADDR, ROV_HOOK_ORIG, &rov_hook,
                                  "lvfix ROV: who commits the plane (pair-list)");
    /* SetEDmac (RAM copy); the original instruction is read, not hard-coded */
    sed_orig = (uint32_t)MEM(SED_ADDR);
    sed_ret  = patch_hook_function(SED_ADDR, sed_orig, &sed_hook,
                                   "cam_dump SED: SetEDmac ch10 = HD develop-OUT");

    /* SSD: develop descriptor at obj+8, right after SetSsDevelopPathParam.
     * Always installed (even with ssd_run == 0): the gate is a runtime variable, not a #define (that would change the code generation). */
    x5j_ret = patch_hook_function(0xFF34310Cu, 0xE92D4070u, &x5_job_hook_w, "lvfix: 3.3K develop tiles");   /* passive when not tiling */
    ssd_ret = patch_hook_function(SSD_HOOK_ADDR, SSD_HOOK_ORIG, &ssd_hook,
                                  "lvfix SSD: develop descriptor 0x1F0 @obj+8");

    /* pyramid hooks (pya_*): read and write side */
    pya_gr_ret = patch_hook_function(PYA_GR, PYA_GR_O, &pya_gr_hook, "lvfix: pyramid read");
    pya_aw_ret = patch_hook_function(PYA_AW, PYA_AW_O, &pya_aw_hook, "lvfix: pyramid write");
    {   uint32_t a = (uint32_t)&edmac_raw_slurp, ins = MEM(a); slr_inst = 1;   /* a fix, not diagnostics => always, installed in init with the other hooks */
        uint32_t v = (uint32_t)&raw_lv_vsync, site = 0, ns = 0;   /* exactly 1 BL edmac_raw_slurp in raw_lv_vsync => redirected to es_gate (a patch slot instead of the slr_hook hook) */
        for (uint32_t i = 0; i < 96u; i++) { const uint32_t pc = v + 4u * i; if (MEM(pc) == BL_INSTR(pc, a)) { site = pc; ns++; } }
        const int32_t off = (int32_t)((uint32_t)&es_gate - site - 8u);
        if (ns != 1u) es_ret = -10 - (int)ns;
        else if (off < -0x2000000 || off >= 0x2000000) es_ret = -20;
        else { es_ret = patch_instruction(site, MEM(site), BL_INSTR(site, &es_gate), "lvfix: slurp gate"); if (!es_ret) { es_site = site; es_ok = 1u; slr_ret = 0; } }
        if (!es_ok) slr_ret = fg_safe(ins) ? patch_hook_function(a, ins, slr_hook, "lvfix: wait for RAW channel 4") : -2; }
    kg_install();   /* card write gate: data patch of 10 literals in the ML core veneers + self-test */

    bp_init_end = (uint32_t)get_ms_clock();   /* reported in the BOOTFIX log line (bs_end) */
    return 0;
}
static unsigned int cam_dump_deinit(void)
{
    /* Do NOT stop the player from deinit: with playback running at power-off the card LED stayed on (camera hang); without this call it
     * went off. Playback at power-off is stopped earlier by the power-switch hook (pl_evt_hook => pl_fast_stop), before deinit. */
    (void)0;
    prod_task_stop = 1;   /* ctl_task ends before the module is freed */
    if (hd_suite) {
        if (hd_via == 1) srm_free_suite(hd_suite); else shoot_free_suite(hd_suite);
        hd_suite = 0;
    }
    if (hd_ptr) { free(hd_ptr); hd_ptr = 0; }
    return 0;
}

/* lvfix state table for the debug kit (GENERATED by kitgen.py: lvfix_dst.h + lvfix_dst_init.inc); at the end, after all definitions */
#include "lvfix_dst.h"
#include "lvfix_dst_init.inc"
/* diag API v1 (diag_attach is defined next to lvfix_dbgkit) */
static int diag_attach(int slot, const struct lvfix_diag_hooks *h);
static uint32_t diag_mem(void *pv, uint32_t got);   /* defined at cam_dump_init */
/* Watchdog test from the kit: injects D1 (develop "< 1/2 full") for ms milliseconds: path detection -> arbiter ->
 * reinit -> check without a real fault; only once the watchdog has learned (wd_have). Call only from hooks.tick (rl_task: lvg_log writes from rl_task). */
static int diag_inject(int kind, uint32_t ms)
{
    if (kind != LVFIX_INJ_D1 || !ms || ms > 10000u || lvfix_blocked || fx_pwr_ev || !wd_have) return -1;
    const uint32_t now = (uint32_t)get_ms_clock();
    wd_inj_until = (now + ms) | 1u; wd_test_n++; lvg_log(now, LVG_TEST, 1, "TEST: inject D1 for 3 s");
    return 0;
}
static const struct lvfix_tel lvfix_tel_v3 = {   /* telemetry exports */
    .rrs = lvfix_rrs, .hz = lvfix_hz, .k4 = lvfix_k4, .k4h = lvfix_k4h, .k4r = lvfix_k4r, .e40 = lvfix_e40, .hs_blk = &lvfix_hs_blk,
    .hflat_sub = lvfix_hflat_sub,
};
static const struct lvfix_diag lvfix_diag_v1 = {
    .ver = LVFIX_DIAG_VER, .size = (int)sizeof(struct lvfix_diag), .attach = diag_attach, .fio_ok = api_fio_ok, .build_id = LVFIX_BUILD,
    .tev = lvfix_tev, .tev_n = LT_N, .hk = hk_calls, .hk_n = HK_N, .lv_sec = api_lv_sec, .cfg = uk_cfg_tab, .cfg_n = (int)COUNT(uk_cfg_tab),
    .mem = diag_mem, .dst = &lvfix_dst, .dst_hash = LVFIX_DST_HASH, .dst_n = LVFIX_DST_N, .inject = diag_inject, .tel = &lvfix_tel_v3,
};
const struct lvfix_diag *lvfix_get_diag(int ver) { return (ver == LVFIX_DIAG_VER && !lvfix_blocked) ? &lvfix_diag_v1 : 0; }

MODULE_CONFIGS_START()
    MODULE_CONFIG(lvfix_cfg)
    MODULE_CONFIG(bs_on)
    MODULE_CONFIG(rl_on)
    MODULE_CONFIG(fit169)
    MODULE_CONFIG(eekocrop_cfg)
MODULE_CONFIGS_END()

/* No PROP_TERMINATE_SHUT_REQ handler in this module: with one, the card LED stayed on at power-off, even without crop mode. */
MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW, lvfix_keypress_raw, 0)   /* before CBR_KEYPRESS (MLEV_REDRAW = key 0) */
    MODULE_CBR(CBR_KEYPRESS, lvfix_keypress, 0)   /* key lock under the Saving cover; card write guard */
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()   /* Canon auto power off (0 = expired) => fx_pwr_enter */
    MODULE_PROPHANDLER(PROP_ICU_AUTO_POWEROFF)
    MODULE_PROPHANDLER(PROP_HDMI_CHANGE)        /* external output */
    MODULE_PROPHANDLER(PROP_HDMI_CHANGE_CODE)
    MODULE_PROPHANDLER(PROP_HOUTPUT_TYPE)
    MODULE_PROPHANDLER(PROP_USBRCA_MONITOR)
    MODULE_PROPHANDLER(PROP_SHOOTING_TYPE)      /* PH2 probe (photo <-> movie), RAM only */
    MODULE_PROPHANDLER(PROP_LV_ACTION)
MODULE_PROPHANDLERS_END()

MODULE_INFO_START()
    MODULE_INIT(cam_dump_init)
    MODULE_DEINIT(cam_dump_deinit)
MODULE_INFO_END()
