#include <dryos.h>
#include <module.h>
#include <config.h>
#include <menu.h>
#include <beep.h>
#include <property.h>
#include <patch.h>
#include <bmp.h>
#include <lvinfo.h>
#include <powersave.h>
#include <raw.h>
#include <fps.h>
#include <shoot.h>
#include <lens.h>

#undef CROP_DEBUG

#ifdef CROP_DEBUG
#define dbg_printf(fmt,...) { printf(fmt, ## __VA_ARGS__); }
#else
#define dbg_printf(fmt,...) {}
#endif

static int is_digic4 = 0;
static int is_digic5 = 0;
static int is_5D3 = 0;

//Not static so we can get info in mlv_lite regarding crop rec on or off
CONFIG_INT("crop.preset", crop_preset_index, 1);
/* v170 zoom_lock — dual A+B PathDrive hijack (5D3 1.2.3 only).
 * 0=OFF 1=diag 2=A_x5 3=A_x10 4=B_x5 5=B_x10. See globals block ~line 169. */
static CONFIG_INT("crop.zoom_lock", zoom_lock, 0);
/* v175..v179 eeko_override — ACTIVE write to EEKO shadow+MMIO from ICU side.
 * Per-mode values measured (v173/v174 + v177 expanded reader):
 *   IPIPE  x1/x10: 11354=04770770, 11394=04F9076F, 11450=0437077F
 *   IPIPE  x5:     11354=023B0480, 11394=02FF047F, 11450=04370653
 *   04210: x1/x5=018A06F0, x10=0437012C
 *   COMPOSITOR x1: 08578=00000100, 3B028=00000030, 3B070=04FF07C7
 *   COMPOSITOR x5: 08578=00000000, 3B028=00000020, 3B070=030F04DF
 *
 * v179 BREAKTHROUGH: v178 test in x5→x1 transition showed mode 2 freeze in
 * fresh-boot x1 was caused by COMPOSITOR mismatch (x1 compositor vs x5 IPIPE),
 * NOT dispsize PROP. When all 6 regs (IPIPE+compositor) are coherent x5,
 * display renders OK even with dispsize=1. Bilal April 2024 problem fully
 * resolved at functional level.
 *
 * v179 modes:
 *   0 = OFF
 *   1 = v175 single 11354 (diag, kept for history)
 *   2 = FULL coherent x5 (IPIPE + compositor, 6 regs) — primary working mode
 *   3 = x10 04210 only (history)
 *   4 = compositor only (history — useful as building block)
 *   5 = experimental desqueeze (custom V/H for 1x3 anamorphic full-frame) */
/* v194 — clean numbering after refactor.
 *   0 = OFF
 *   1 = PROP zoom5  (was 7) — Canon-coordinated, no freeze
 *   2 = PROP zoom10 (was 8) — Canon-coordinated, no freeze
 *   3 = 3B baseline (was 11) — 3B054/070/074 1.5× H stretch, no freeze, no display change
 * Old modes 1-6, 9, 10, 12, 14 deleted (dead-ends from prior sessions).
 * New per-test toggles below as separate CONFIG_INT items. */
static CONFIG_INT("crop.eeko_override", eeko_override, 0);
/* v194 — separate ON/OFF test toggles. Apply only when eeko_override == 3.
 * Each toggle adds one register to mode 3's coherent compositor set.
 * Default OFF = no risk during menu scrolling. */
static CONFIG_INT("crop.test_3B028", test_3B028, 0);  /* v193 found = freeze trigger */
static CONFIG_INT("crop.test_08578", test_08578, 0);  /* v193 found = safe */
static CONFIG_INT("crop.test_3B0DC", test_3B0DC, 0);  /* v195 — v105 confirmed visual effect */
static CONFIG_INT("crop.stretch_zoom5", stretch_zoom5, 0);  /* v196 — combo PROP zoom5 + 3B0xx stretch */
static CONFIG_INT("crop.bilal_full_z5", bilal_full_z5, 0);  /* v197/198 — kept for backward compat */
/* v199 — group bisect Bilal compositor in zoom5 (each group independent ON/OFF).
 * v198 NATIVE freeze suggests one group has 5D3-incompatible reg.
 * Per memory `project_h1st_group_inert.md`: 38xxx range is 5D3-INERT
 * (writes propagate but downstream ignores). Group g38 likely culprit. */
static CONFIG_INT("crop.bilal_g3B", bilal_g3B, 0);  /* main compositor 3B054/070/074/0DC */
static CONFIG_INT("crop.bilal_g3A", bilal_g3A, 0);  /* mid compositor 3A04C/0A0/0B0 */
static CONFIG_INT("crop.bilal_g38", bilal_g38, 0);  /* preview chain 38070-380A4 (8) — likely 5D3-inert/dangerous */
static CONFIG_INT("crop.bilal_g42", bilal_g42, 0);  /* YUV path 42014/4204C/42194 */
static CONFIG_INT("crop.bilal_g1A", bilal_g1A, 0);  /* YUV resize finalize 1A00C */
/* v203 — IPIPE2/IPIPE3 polling override (11354/11394/11450).
 * Memory project_eeko_ssraw_yuvlvpathcore_breakthrough.md identified
 * FUN_008e37b8 → FUN_008e300e → FUN_008d3ed4 as the active 11354 writer chain.
 * Logs (v202 pt0002_008) show chg_11354=14 over 6809 vsync (~1×/16sec),
 * confirming Canon writes IPIPE only on mode change → polling easily wins.
 * Native zoom5: 11354=0x023B0480, 11394=0x02FF047F, 11450=0x04370653.
 * H stretch via bilal_h_stretch slider (low 16 bits). V high stays native. */
static CONFIG_INT("crop.bilal_ipipe", bilal_ipipe, 0);
/* v204 — Preview_Control RAM modification (path B).
 * v203 result: ICU writing 11354 with non-native H = freeze (downstream cascade
 * inconsistency). Path B targets the SOURCE: 0x01e81c88 = Preview_Control[5][1]
 * = H value used by FUN_008d3ed4 when computing 11354.
 * Modify input → Canon's own writer cascades naturally to all downstream regs.
 * EEKO RAM area (0x01e80000+) — writability per project_eeko_writes_rare.md.
 * If EEKO re-reads per-frame: change takes effect each frame.
 * If EEKO caches at mode-change: need re-trigger via set_lv_zoom toggle. */
static CONFIG_INT("crop.bilal_preview_h", bilal_preview_h, 0);
volatile unsigned int v204_pv_writes  = 0;
volatile unsigned int v204_pv_skips   = 0;
volatile uint32_t     v204_pv_last_w  = 0;
volatile uint32_t     v204_pv_readback = 0;
/* v205 — LV destination override (0xC0F04210/04214).
 * Native zoom5 (per log v202): 04210 = 0x018A06F0 (V=394, H=1776 = LCD related).
 * 04210 is ZOOM-INVARIANT (zoom1/5/10 all 0x018A06F0) — set once during LV init.
 * V174_TM chg_04210=12 over 6809 vsync = polling-friendly.
 * If 04210 is the actual LV destination buffer dim → modifying it controls
 * display geometry rendering. Per init table @ 0x00a1bf30 in ROM1. */
static CONFIG_INT("crop.bilal_lv_dest", bilal_lv_dest, 0);
volatile unsigned int v205_dest_writes  = 0;
volatile unsigned int v205_dest_skips   = 0;
volatile uint32_t     v205_dest_last    = 0;
/* v206 — FB scaler 0xC0F08548 + LCD compositor 0xC0F0B074.
 * Native log values: 08548=0x0F6F1854, B074=0x0DAD0D91.
 * 0x0F6F1854: high=0x0F6F=3951, low=0x1854=6228 (LCD scaler dim?)
 * 0x0DAD0D91: high=0x0DAD=3501, low=0x0D91=3473 (LCD compositor dim?)
 * Both have engio_write tables in ROM — runtime-set values not init defaults.
 * H stretch slider applies to LOW 16 bits (assumed H). */
static CONFIG_INT("crop.bilal_fb_8548", bilal_fb_8548, 0);
static CONFIG_INT("crop.bilal_lcd_b074", bilal_lcd_b074, 0);
volatile unsigned int v206_writes  = 0;
volatile unsigned int v206_skips   = 0;
/* v207 — 0xC0F0Dxxx range polling (40 unique addrs in ROM, untried).
 * Init values: D014=0x000D0270 (V=13, H=624), D01C=0x000D0288 (V=13, H=648).
 * 624/648 are close to LCD scanout widths. Worth trying. */
static CONFIG_INT("crop.bilal_d014", bilal_d014, 0);
volatile unsigned int v207_writes  = 0;
volatile unsigned int v207_skips   = 0;
/* v208 — RAM struct dumper for Bilal-style coherent cascade analysis.
 * Reads:
 *   Preview_Control @ 0x01E81C70 (16 words = 64 bytes)
 *   Preview state @ 0x01E81A80 (sample fields)
 *   Mode-table[2] entry @ 0x01E4C2DC (0x38 = 14 words = 56 bytes)
 * Stores into volatile vars cam_dump can read via shamem-style reader.
 * No MMIO write — pure observation. */
static CONFIG_INT("crop.bilal_dump", bilal_dump, 0);
volatile uint32_t v208_pc[16];   /* Preview_Control 0x01E81C70..C9C, 16 words */
volatile uint32_t v208_ps[8];    /* Preview state samples */
volatile uint32_t v208_mt[14];   /* Mode-table[2] 0x01E4C2DC..0x01E4C314, 14 words */
volatile unsigned int v208_dumps = 0;
/* v210 — Coherent multi-source H stretch (Bilal-style atomic cascade).
 * Per v209 dumps + decompile of FUN_008d31d4 / FUN_008d3ed4 / FUN_008e3216:
 *   0x01E81C88 = H primary (→ 11354 low, 11394 low, V cascade input)
 *   0x01E81C94 = V primary (→ 11354 high, 11394 high)
 *   0x01E81CA0 = H secondary (→ RSZ S1 dim via FUN_008e3216)
 *   0x01E81CA8 = V secondary (→ RSZ S1 V)
 * Modify ALL 4 atomically per polling tick. Native zoom5: H=0x0480, V=0x0300.
 * H stretch slider × native. V stays native (only H stretch). */
static CONFIG_INT("crop.bilal_coherent_h", bilal_coherent_h, 0);
volatile unsigned int v210_writes  = 0;
volatile unsigned int v210_skips   = 0;
volatile uint32_t     v210_h_target = 0;
/* v211 — Coherent H + mode_idx lock to 5 (counter Canon classifier). */
static CONFIG_INT("crop.bilal_lock5", bilal_lock5, 0);
/* v212 — Uniform proportional stretch test.
 * If Canon's safety check is ratio-based (H/V == 1.5 in zoom5), uniform
 * stretch of both H and V preserves ratio → may survive validator.
 * If freezes anyway → safety isn't ratio, must find validator function.
 * For h_stretch=110: H 0x0480→0x04F3, V 0x0300→0x0349 (both ×1.10). */
static CONFIG_INT("crop.bilal_uniform", bilal_uniform, 0);
/* v213 — Modify preview_state TRUE source values (EEKO computes from these).
 * Per EEKO FUN_00015178 decompile:
 *   Preview_Control[+0x30] (H sec) = (mode-table[mode][0] * piVar1[0x57]) / mode-table[mode][1]
 *   Preview_Control[+0x38] (V sec) = (mode-table[mode][2] * piVar1[0x59]) / mode-table[mode][3]
 * For zoom5: mode-table values all 1, so
 *   Preview_Control[+0x30] = piVar1[0x57] = preview_state[+0x15C] @ 0x01E81BDC
 *   Preview_Control[+0x38] = piVar1[0x59] = preview_state[+0x164] @ 0x01E81BE4
 * Modify these → EEKO recomputes Preview_Control on next mode change. */
static CONFIG_INT("crop.bilal_pstate_src", bilal_pstate_src, 0);
volatile uint32_t v213_h_target = 0;
volatile unsigned int v213_writes = 0;
/* v214 — Lock AF box to center. Bilal note (crop_rec.c:3128, 3653):
 * focus box position changes trigger Canon to reconfigure preview pipeline
 * (compositor pos, IPIPE crop), can blacken preview or destabilize cascade.
 * When ON, polling task calls center_lv_afframe() to keep box centered.
 * Lower freeze risk during desqueeze tests. */
static CONFIG_INT("crop.bilal_lock_afframe", bilal_lock_afframe, 0);
volatile unsigned int v214_afframe_centers = 0;
/* v215 — OUTPUT stretch (the cleanest path forward).
 * v213 baseline showed cascade through preview_state inertness without mode change.
 * v214 baseline showed 11450/11588/1A00C ARE per-mode (sources exist in EEKO/ICU).
 * Strategy: leave 11354/11394 native (INPUT — DMA reads source buffer correctly),
 * polling-override OUTPUT regs at scaler exit:
 *   0xC0F11450 H field   (1619 native → stretch for 1.5× desqueeze)
 *   0xC0F11588 (post-RSZ output dimensions)
 *   0xC0F1A00C (chroma sample output)
 * HW interpretation: scaler upscales H by ratio H_out/H_in (UPSAMPLE supported).
 * Slider 100=native; 150=1.5× desqueeze. */
static CONFIG_INT("crop.bilal_out_stretch", bilal_out_stretch, 0);
volatile uint32_t v215_h_target = 0;
volatile unsigned int v215_writes = 0;
volatile unsigned int v215_skips = 0;
/* v217 — Bilal CheckPreviewRegsValuesAndForce port s 5D3-kalibrovanýma values.
 * Empirické native values měřeny v216 2026-05-10 (clean orig baseline x5).
 * Stretch formula: H field škálovaná by slider %, V kept native.
 * Gate: lv_dispsize==5 AND PathDriveMode->zoom==5 (post-transition only).
 * Avoids IPIPE2/3 ENTIRELY (HW DMA freeze path).
 *
 * Per-reg native x5 ground truth (Preview_H=0x480, Preview_V=0x300):
 * Each entry: native_value | mask_for_H_part (16-bit lower for stretch)
 *
 * For stretch by pct:
 *   new_value = (native & 0xFFFF0000) | scale_H(native & 0xFFFF, pct)
 * Where scale_H respects sub-format (some regs use H/4, some H direct). */
static CONFIG_INT("crop.bilal_v217", bilal_v217, 0);
volatile uint32_t v217_h_target = 0;
volatile unsigned int v217_writes = 0;
volatile unsigned int v217_skips = 0;
volatile unsigned int v217_gate_blocks = 0;
/* v218 — Safe subset: drop 3A0xx + 1A00C (v199 g3A/g1A = freeze).
 * Keep 38xxx (g38=SAFE per v199) + 3B0xx (g3B=OK per v199) = 13 regs.
 * Same PDM gate + 5D3 calibrated values + slider H stretch as v217. */
static CONFIG_INT("crop.bilal_v218", bilal_v218, 0);
volatile uint32_t v218_h_target = 0;
volatile unsigned int v218_writes = 0;
volatile unsigned int v218_skips = 0;
volatile unsigned int v218_gate_blocks = 0;
/* v219 — v218 + Bilal full INPUT-side path (extended 38xxx + 42xxx).
 * Per Bilal CheckPreviewRegsValuesAndForce: completes 38xxx subsystem
 * with 38934/38960/389A4/389B4/389D4/389E4/389EC (downstream). Adds 42xxx
 * group (42014/4204C/42194 — v199 g42=SAFE+green = cancels with g38 pink?).
 * Skips 3A0xx + 1A00C + 11Bxx (freeze triggers). Skips 04210 (v211 regress).
 * 22 regs total. Uses Preview_V/H from Preview_Control read live. */
static CONFIG_INT("crop.bilal_v219", bilal_v219, 0);
volatile uint32_t v219_h_target = 0;
volatile unsigned int v219_writes = 0;
volatile unsigned int v219_skips = 0;
volatile unsigned int v219_gate_blocks = 0;
/* v220 — REMOVED. Tried to add IPIPE2/3 output (11354/11394/11450) but hit
 * Bilal April 2024 HW wall: non-native 11354 H = HW DMA size mismatch =
 * Canon safety mode = freeze. Same pattern as v203/v211. Memory entry
 * SESSION_SAVE_2026_05_09_EEKO_COMPLETE explains: TRUE H/V source drives
 * DMA SIZE → non-native value = HW error. Cannot override via ICU/EngDrvOut.
 * Path forward = EEKO_EngDrvOut hook OR BMP overlay OR HDMI scaling.
 * v220 telemetry vars kept for backward compat (always 0). */
volatile uint32_t v220_h_target = 0;
volatile unsigned int v220_writes = 0;
volatile unsigned int v220_skips = 0;
volatile unsigned int v220_gate_blocks = 0;

/* v233 — stripped: v218 12-reg path + direct user H/V controls (Bilal EOSM style).
 * Drops 38934-389EC writes (Canon záměrně 0 v x5 = "disabled compositor stage")
 * and 42xxx writes (Canon píše geometry-coherent, raw Bilal formula rozbije).
 * Per Ghidra disasm FUN_0068FA0C + FUN_00508DFC 2026-05-11.
 *
 * Uses preview_h_x5 + preview_v_x5 directly as Preview_H / Preview_V inputs
 * (no % math). Default 0x480 / 0x300 = native x5 = no-op.
 *
 * Must be paired with cam_dump v230 mode=ACTIVE (EEKO RAM patch) for full
 * geometry coherence — v233 handles downstream ICU side, v230 handles
 * upstream EEKO/IPIPE side. */
static CONFIG_INT("crop.bilal_v233", bilal_v233, 0);
/* Non-static — sharable with cam_dump v230 via WEAK_READ */
CONFIG_INT("crop.preview_h_x5", preview_h_x5, 1152);  /* 0x480 native */
CONFIG_INT("crop.preview_v_x5", preview_v_x5, 768);   /* 0x300 native */
volatile uint32_t v233_h_target = 0;
volatile unsigned int v233_writes = 0;
volatile unsigned int v233_skips = 0;
volatile unsigned int v233_gate_blocks = 0;
/* v222 — EEKO preview path table SOURCE PATCH.
 * Bilal-style: namisto override downstream MMIO (HW wall freeze) modifikujeme
 * source constants v EEKO data section. EEKO recompute 11354/11394/11450 etc.
 * coherently → no HW DMA mismatch.
 * Confirmed v221: 28× 0x480 + 28× 0x300 v 0x01E4DBD0..0x01E4E400 jsou STATIC
 * (zoom1/5/10 invariant) a writable (v172 confirmed).
 * Sensor wall: ROM H=0x4AC, safe stretch ceiling ~104%. Beyond freeze. */
static CONFIG_INT("crop.bilal_v222", bilal_v222, 0);
volatile uint32_t v222_h_target = 0;
volatile unsigned int v222_writes = 0;
volatile unsigned int v222_skips = 0;
volatile unsigned int v222_restores = 0;
static int v222_active_prev = 0;

static const uint32_t v222_h_sites[28] = {
    0x01E4DBD4, 0x01E4DBD8, 0x01E4DBFC, 0x01E4DC84,
    0x01E4DCBC, 0x01E4DCC0, 0x01E4DCE4, 0x01E4DD6C,
    0x01E4DDA4, 0x01E4DDA8, 0x01E4DDCC, 0x01E4DE54,
    0x01E4DE8C, 0x01E4DE90, 0x01E4DEB4, 0x01E4DF3C,
    0x01E4E05C, 0x01E4E060, 0x01E4E10C, 0x01E4E144,
    0x01E4E148, 0x01E4E1F4, 0x01E4E22C, 0x01E4E230,
    0x01E4E2DC, 0x01E4E314, 0x01E4E318, 0x01E4E3C4,
};
/* v223 — preview_state TRUE source patch.
 * Per memory project_eeko_lv_pipeline_reverse: EEKO recomputes Preview_Control
 * from preview_state[+0x15C/+0x164] @ 0x01E81BDC/E4 on mode change.
 * v222 confirmed 0x01E4DBD0+ table is dead (init-time only). preview_state
 * is the live runtime source — patch here propagates through EEKO recompute. */
static CONFIG_INT("crop.bilal_v223", bilal_v223, 0);
volatile uint32_t v223_h_target = 0;
volatile uint32_t v223_v_target = 0;
volatile unsigned int v223_h_writes = 0;
volatile unsigned int v223_v_writes = 0;
volatile unsigned int v223_skips = 0;
volatile unsigned int v223_restores = 0;
static int v223_active_prev = 0;
#define V223_H_SITE 0x01E81BDC
#define V223_V_SITE 0x01E81BE4
#define V223_H_NATIVE 0x00000480
#define V223_V_NATIVE 0x00000300

/* v224 — research snapshot. Capture LV pipeline state per zoom mode (1/5/10),
 * cam_dump emits delta-filtered diff (only regs that change between modes).
 * Broad sweeps; delta filter handles noise. User cycles modes; each mode
 * captured once after V224_STABLE_REQ frames in same dispsize.
 * NO writes — pure read snapshot. Safe to run in all modes/preview modes. */
static CONFIG_INT("crop.bilal_v224", bilal_v224, 0);
static CONFIG_INT("crop.v228_enable", v228_enable, 1);  /* v228 EEKO chokepoint — default ON for v250 sweep coverage */

/* v230 H override (2026-05-11): RAM patch MEM(0x01E81C88) = H_raw → C0F11394.
 * 0=off, 1=write-probe (single-shot write-restore), 2=active override.
 * Non-static for cross-module access from cam_dump polling task. */
volatile int v230_mode  = 0;
volatile int v230_h_pct = 100;
/* v234 — fan-out 1A00C H source patch (MEM(0x01E81BDC)). Active only when
 * v230 ACTIVE writes the 11394 H source. 0=passive sampler only. */
volatile int v234_mode  = 0;
/* v235 — multi-mode LV geometry+MMIO sampler enable (cam_dump side, PASSIVE).
 * 0=disabled (sampler no-op, dump lines empty),
 * 1=enabled (capture per-mode: 23-word geo @ 0x00056910, 12× 42xxx, 16× 38xxx).
 * Reference: project_42xxx_lv_path_caller_chain_2026_05_12,
 *            project_38xxx_lv_field_mapping_2026_05_12. */
volatile int v235_enable = 0;
/* v236 — FUN_00508dfc input hook for C0F42xxx geometry override.
 * 0=OFF (hook installed but no work),
 * 1=LOG only (read native ptr[8]/[9], no write — verify hook fires),
 * 2=PATCH (write padded_H_stretched = native * bilal_h_stretch / 100).
 * Coherent override 12× C0F42xxx via Canon's own writer. Pair with v230
 * mode=2 for 11394 EEKO RAM patch (same bilal_h_stretch slider). */
volatile int v236_mode = 0;
/* v237 — FUN_0068df68 input hook for C0F38xxx geometry override.
 * Coherent 16× 38xxx — pair s v236 pro full 28-reg override (Stage 4). */
volatile int v237_mode = 0;
/* v238 — Bilal-style EARLY hook FUN_00344BD0 entry. Substitute R2 = geometry
 * source ptr → coherent override BEFORE buffer alloc. Use ALONE (disable
 * v236+v237 when testing v238). */
volatile int v238_mode = 0;
volatile int v239_mode = 0;
/* v240 — CONSOLIDATED Bilal-style hybrid (2026-05-17).
 * Single mode flag driving BOTH:
 *   (a) v239 source hook FUN_0050a688 entry → stretch p[10] = preview H field
 *       → coherent downstream luma + chroma slots in auStack_100.
 *   (b) v237 noise-suppression on FUN_0068df68 entry → force-zero
 *       auStack_100[0x3B][0x3C] (these activate C0F380A0=0x149 under
 *       stretched p[10], native=0 → empirical noise source Stage 6B).
 * Replaces 8-toggle matrix (v236+v237+v238+v239+v230+v234+v218+v233).
 * Slider = bilal_h_stretch. PDM zoom==5 gate.
 *   0=OFF, 1=LOG, 2=PATCH. */
volatile int v240_mode = 0;
/* v241 — Bilal CheckPreviewRegsValuesAndForce port pro 5D3 1x3 X1.
 * Idle task 10Hz píše 11 active regs s Preview_V=2340 (true 1x3 capture V)
 * místo native Canon Preview_V=1278. Display compositor pak ukáže celý
 * 1920×2340 frame místo top 65% (bottom 35% momentálně chybí — viz
 * [[project-1x3-visible-diagnosis-2026-05-17]] cmp image).
 * Gate: lv && crop_preset==CROP_PRESET_1x3 && lv_dispsize==1 (X1 zoom).
 *   0=OFF, 1=LOG (count would-write), 2=PATCH (actual EngDrvOutLV) */
volatile int v241_mode = 0;
volatile int v241_writes = 0;
volatile int v241_skips  = 0;
volatile int v241_last_h = 0;
volatile int v241_last_v = 0;

/* === vBILAL — Bilal preview-HEIGHT-recover port (2026-05-24) ===
 * Bilal's ACTUAL anamorphic preview-height lever (magiclantern_bilal crop_rec.c
 * ~line 2037): "increase EDMAC_9_Vertical and C0F08184 *more than actual RAW_V*
 * to recover preview height". NOT EEKO scheduler SIZE (freeze), NOT YUV coef
 * (tear) — a different, never-tried register pair:
 *   0xC0F08184 = RAW_V-1 (EDMAC#9 vertical-related); increase to recover height
 *   0xC0F04910 = EDMAC#9 Size B; set to (RAW_V-1)+Preview_V_Recover
 * mode 0=OFF, 1=LOG (read+log live values only — verify regs exist on 5D3),
 * 2=PATCH (write live+recover). Gate 1x3 X1. Non-static for cam_dump V_OV log. */
volatile int vbilal_mode = 0;
volatile int vbilal_recover = 200;   /* Preview_V_Recover (trial/error, tunable) */
volatile uint32_t vbilal_live_8184 = 0;   /* = captured native base (not runaway read) */
volatile uint32_t vbilal_live_4910 = 0;   /* LOG-only diag; address-like on 5D3 (NOT written) */
volatile int vbilal_writes = 0;
/* base-tracking (defeat C0F08184 read-back runaway, same as v258): capture
 * Canon's native value, always write base+recover, never compound our own write. */
volatile uint32_t vbilal_base_8184  = 0;
volatile uint32_t vbilal_wrote_8184 = 0;

/* === vEEKO_SRC — patch EEKO payload SOURCE g_config @0x01E81A80 (2026-05-24) ===
 * REAL camera dump (V_OV_251_*_GC) proved X1<->X5 differentiator = the DIMENSION
 * fields, NOT YUV coef (+0x38/+0x3C identical all modes -> v256 tore because it
 * forced wrong dedup-noise values). Dimension source:
 *   g_config+0x40 = H<<16 (X1 0x0770=1904 / X5 0x0480=1152)
 *   g_config+0x44 = V<<16 (X1 0x0500=1280 / X5 0x0310=784)   <- desqueeze axis
 * fn_05894 reads these -> C0F11394 SIZE. Patching the SOURCE (not output C0F11394
 * which froze in v249/253/257) should let EEKO recompute SIZE+timing COHERENTLY.
 * mode 0=OFF 1=PATCH. veeko_vpct = V scale percent (300 = 3x desqueeze). Gate 1x3 X1.
 * Base-track to avoid g_config RAM read-back runaway. */
#define VEEKO_GCFG_V   (0x01E81A80 + 0x44)
volatile int veeko_mode = 0;         /* OFF 2026-05-28 — FALSIFIED: g_config+0x44 async write = FREEZE (3rd EEKO struct, same pattern). All idle reassert targets exhausted; pivot to FUN_008e6ef8 entry hook. */
volatile int veeko_vpct = 110;       /* Unused while mode=0. */
volatile uint32_t veeko_base_v  = 0; /* captured native g_config+0x44 */
volatile uint32_t veeko_wrote_v = 0;
volatile int veeko_writes = 0;

/* === vSSDEV — ATOMIC payload V substitute @ ROM 0xFF3432F8 (2026-05-24) ===
 * Agent reverse: SSDEV_StartSsDevelopPath (FUN_0034310C) marshals EEKO LV payload
 * 0x6c struct on stack; V dim stored at 0xFF3432F8 `str r0,[sp,#0x50]` (r0=param_2[6]).
 * The whole struct is then memcpy'd+sent ATOMICALLY -> overriding r0 here gives EEKO
 * a CONSISTENT payload (no async race like vEEKO_SRC -> no safe-mode from torn struct).
 * NO clamp exists -> V propagates to C0F11394. CAVEAT: V>1280 overruns upstream OUT1
 * YUV develop buffer (param_2[7]) -> safe-mode. So ramp vpct to find buffer ceiling.
 * Hook handler in cam_dump (patch_hook_function, v246-style). 0=OFF 1=LOG 2=PATCH. */
volatile int vssdev_mode = 0;        /* OFF — SSLT V-widen EMPIRICALLY NO preview effect (C0F38=develop, NOT LV preview path). Lever = te2 producer chain. */
volatile int vssdev_vpct = 130;      /* V scale % (unused while mode=0). */

/* === vPVCTL — patch EEKO Preview_Control V source (2026-05-24) ===
 * Agent reverse: fn_05894 (SIZE->C0F11394) reads V from struct @0x01E81C84, NOT
 * g_config+0x44 (= why vEEKO_SRC didn't propagate, wrong addr). Candidate V field
 * = 0x01E81C88 or 0x01E81C94 (agent vs v241 label conflict). This idle task READS+LOGS
 * BOTH (the one ==1273 is V, ==1903 is H) and PATCHES the menu-selected one scaled.
 * C0F11394 written ~10Hz (TS phase3) => if we patch the real V source, the periodic
 * SIZE writer re-reads it -> C0F11394 updates coherently. Modest V<=1664 fits buffer.
 * Stable EEKO state struct (0x01E81C70+, already touched by v230/v234/v241).
 * 0=OFF 1=LOG 2=PATCH. addr_sel: 0=0x01E81C88, 1=0x01E81C94. Base-tracked. Gate 1x3 X1. */
#define VPVCTL_C88   0x01E81C88
#define VPVCTL_C94   0x01E81C94
/* === vFINAL — coherent ingest-raise desqueeze (2026-05-24) ===
 * BREAKTHROUGH: scaler FUN_008d42d0 is DOWNSCALE-ONLY. Desqueeze = feed MORE input
 * rows (V_in) + downscale to LCD, NOT upscale. Capture (ch 0x04) already has ~2340
 * rows; preview ingests only ~1280. Raise V_in (te2[X1]+0x00/+0x08) + C0F08030
 * (FUN_00491720 param_1[8]) TOGETHER, set te2 V ratio (+0x50/+0x54) to downscale
 * V_in->LCD, let FUN_008e6ef8 re-apply. te2[X1] entry base = 0x01E4CD54.
 * mode 0=OFF, 1=LOG (read+log full te2[X1] — get native V_in we don't know), 2=PATCH.
 * Default LOG (safe diagnostic first — no guessing native). Gate 1x3 X1. */
#define VFINAL_TE2_X1   0x01E4CD54   /* X1 te2 entry base (v249) */
#define VFINAL_TE2_DW   56           /* dwords to dump (0x00..0xDC, incl +0xd0 mode_flag) */
/* === vAT — RAM areaTable redirect (buffer enlarge step 1, 2026-05-24) ===
 * Buffer enlarge needs redirect, but dual instruction hooks (read FUN_00166080 +
 * write FUN_00165E30) share a cache set (E_PATCH_CACHE_COLLISION). RAM-patch the
 * areaTable entry instead: BOTH getters read MEM(iv4 + idx*4 + 0xc), so ONE RAM
 * write redirects both (no cache). iv4 = MEM(0x00025E50). type-0xd double-buffered:
 * idx=0 → ent[0]@iv4+0xc (SHARED w/ 0xe/0xc), idx=1 → ent[1]@iv4+0x10 (dedicated).
 * base = ent + 0x4000000. STEP 1: redirect ONLY ent[1] (dedicated 0xd-bufB) to
 * Ext1 (0x4A000000): ent[1] = 0x4A000000 - 0x4000000 = 0x46000000. Native size
 * (validate redirect safe + Ext1 free + double-buffer survives). 0=OFF 1=PATCH.
 * Idle reassert, gate 1x3 X1. V_OV_VAT logs iv4 + ent readback. */
volatile int vat_mode = 1;           /* AUTO-ARM Step 1 (clean). mode2 ent0-redirect=TEARING (0xc/0xe collide). 0=OFF 1=ent1 only(VALIDATED) 2=both(TEARS) */
volatile uint32_t vat_ent1 = 0x46000000;  /* -> 0xd-bufB base 0x4A000000 (Ext1) */
volatile uint32_t vat_ent0 = 0x45200000;  /* -> 0xd-bufA base 0x49200000 (Ext2); 0xe follows to 0x496a2000 */
volatile uint32_t vat_iv4 = 0;
volatile uint32_t vat_ent0_live = 0, vat_ent1_live = 0;
volatile int vat_writes = 0;

volatile int vfinal_mode  = 1;       /* default LOG (SAFE — read-only te2 dump, no patch, no crash).
                                      * Captures producer-chain te2 fields (+0x30 IPIPE div, +0x40/+0x44
                                      * RSZ V, +0x58..+0x64) for the coherent build. PATCH(2) over-reads
                                      * -> error 70 until producer raised first. */
volatile int vfinal_vin   = 2340;    /* target V_in (full 1x3 capture height; native +0x08=1274) */
volatile int vfinal_denom = 1274;    /* V scaler DENOM = LCD V_out (keep native 1274) */
volatile int vfinal_numer = 2340;    /* V scaler NUMER = V_in -> downscale 2340->1274 */
volatile uint32_t vfinal_te2[VFINAL_TE2_DW];   /* captured native te2[X1] */
volatile int vfinal_writes = 0;
volatile uint32_t vfinal_iv4 = 0;              /* MEM(0x25E50) = MEMNAVI map struct */
volatile uint32_t vfinal_idx[12];              /* idx bytes for types 0xc..0x17 */
volatile uint32_t vfinal_ent[12];              /* areaTable entries for those types */
/* vCROP — te2 stage-3 crop window un-offset (Ghidra-confirmed: te2+0x5c=Y-start=100,
 * +0x64=V height=1080, in mode=3 X1 the ONLY active V lever). BOUNDED: set +0x5c=0,
 * +0x64=V_in(1274) → stays within valid buffer → NO over-read → crash-safe (unlike vFINAL 2340).
 * Tests if the bottom-cut is recoverable within the 1274 preview space. */
volatile int vcrop_mode = 0;                   /* OFF — stage-3 crop EMPIRICALLY no preview effect (preview locked upstream @1274). */
volatile int vcrop_writes = 0;
volatile uint32_t vcrop_native_5c = 0, vcrop_native_64 = 0;

/* === vFB — FINAL coherent atomic ingest-raise (2026-05-25) ==================
 * Convergence build (per [[project-final-convergence-2026-05-24]]): patch ALL
 * preview-V sources TOGETHER at a MODEST V (<=1664, fits native buffer 0x4A2000
 * ~1664 rows -> NO over-read) and apply ATOMICALLY via Ghidra-verified
 * FUN_008e6ef8 @0xFF8E6EF8 (thumb push{r4,r5,r6,lr}=0x70b5, no param). That fn:
 *   - clears APPLIED state[+0x2c]=0  (forces re-apply)
 *   - recomputes te2 entry = 0x01E4C52C + state[+0x10]*0x488 + state[+0x14]*0xe8
 *     = 0x01E4CD54 for X1 (mi1=1, mi2=4)  -- matches our reversed addr
 *   - runs the path-switch gate (te2+0x14 < te2+0x10) and re-runs ALL stage
 *     inits coherently. This is why it bypasses the v249/vpvctl async freeze:
 *     those flipped ONE gate while downstream stayed in the other path -> desync.
 *
 * Coherent set (3 RAM sources, ALL at the same modest V):
 *   1. te2 @0x01E4CD54: +0x08 V_in, +0x50 DENOM(=LCD V_out 1274), +0x54 NUMER(=V_in -> downscale)
 *   2. EEKO SIZE src @0x01E81C94 (plain V; fn_05894 packs -> C0F11394 = (V-1)<<16|(H-1))
 *   3. Mem1 EDMAC line count @0x00032618 (preview YUV write fills buffer to V rows)
 *   4. (mode 3) trigger FUN_008e6ef8 once -> atomic apply.
 *
 *   0=OFF, 1=LOG (read natives, no write), 2=async (patch all 3 @10Hz, NO trigger
 *   -- tests over-read + natural-reconfigure freeze, option (a)),
 *   3=ATOMIC one-shot (patch all 3 + FUN_008e6ef8, re-armed on menu toggle, option (b)). */
#define VFB_TE2_X1     0x01E4CD54
#define VFB_EEKO_SIZE  0x01E81C94   /* = VPVCTL_C94, plain V value (native 1274) */
#define VFB_MEM1_EDMAC 0x00032618   /* Mem1 EDMAC_INFO line count (logical ch 0x12) */
#define VFB_RECONFIG   0xFF8E6EF8   /* atomic stage reconfigure (thumb -> call with |1) */
volatile int vfb_mode  = 1;         /* AUTO-ARM LOG (read-only recon of SIZE/EDMAC live values, paired with vTE2T PATCH 2026-05-28). */
volatile int vfb_v     = 1600;      /* target preview V (<=1664 fits buffer, ~125% desqueeze) */
volatile int vfb_denom = 1274;      /* LCD V_out (native) */
volatile int vfb_edmac_en = 1;      /* 1 = also patch Mem1 EDMAC line count; 0 = te2+SIZE only */
volatile uint32_t vfb_te2_vin_live = 0, vfb_size_live = 0, vfb_edmac_live = 0;
volatile int vfb_writes = 0, vfb_applied = 0, vfb_trig_done = 0;

/* === vED — SetEDmac WORKER in-flow ya (line-count) substitute (2026-05-25) ====
 * Per subagent SetEDmac reverse: worker FUN_ffa02c84 @0xFFA02C84 packs
 * size = (ya<<16)|xa from EDMAC_INFO; ya=[r2+0x1c]=vertical line count. The
 * preview YUV write = logical channel 0x15 (21) -> buffer 0x4EE00000, native
 * ya=767. The EDMAC_INFO is runtime-allocated (RAM addr not statically
 * determinable) -> patch IN-FLOW at the worker entry instead (Bilal-style
 * register substitute). Worker is RAM-relocated: RAM addr = 0xFFA02C84 -
 * 0xFF9F07C0 = 0x000124C4; first instr stmdb {r4-r9,lr} = 0xe92d43f0.
 * Hook (cam_dump side): if r0==ved_chan, LOG native ya; if PATCH + 1x3 X1,
 * MEM(r2+0x1c)=ved_ya. LOG first (reveals native ya + addr per channel).
 *   0=OFF, 1=LOG, 2=PATCH. ved_chan default 0x15, ved_ya target line count. */
volatile int ved_mode = 0;
volatile int ved_chan = 0x15;     /* target EDMAC channel (0x15=21 preview write) */
volatile int ved_ya   = 1600;     /* PATCH target line count (native ch21=767) */

/* === vSRC — per-mode geometry RECORD V substitute (THE coherent source, 2026-05-25) ==
 * Subagent + verified: static ROM per-mode geom table @0xFF91AFEC (5 recs stride 0xE8,
 * all V@+0x10=1274 / H@+0x08=1904). LV state holder @0x00032570; state[+0x10] = pointer
 * to the ACTIVE per-mode record. ALL consumers deref state[+0x10]: FUN_ff491720 (MARV V
 * ->C0F08030 via work+0x20), FUN_ff492274 (buffer alloc + FUN_ff5128a8 path cfg), and the
 * EEKO IPC payload build -> C0F11394. So record+0x10 (V) is the SINGLE per-mode source
 * fanning out to MARV + buffer + EEKO. patch_memory on ROM = TOXIC (v168/v169, DO NOT).
 * Instead: if state[+0x10] points to a RAM COPY of the record (not ROM 0xFF91..), write
 * MEM(rec+0x10)=V_target (plain RAM write, NOT patch_memory) -> next reconfigure (zoom
 * toggle) rebuilds MARV+buffer+EEKO coherently with raised V. Recon ALWAYS runs (resolves
 * ROM-vs-RAM live); PATCH only if rec is writable RAM + native V sane. Auto-armed, 1x3 X1.
 *   0=OFF, 1=LOG (recon only), 2=PATCH (re-assert rec+0x10). Effect needs a zoom toggle. */
#define VSRC_STATE  0x00032570
volatile int vsrc_mode = 0;        /* OFF: idle-patch DEAD (2026-05-27). rec=0x32704 is NOT the
                                    * geom record (rec+0x10=ROM ptr 0xFF95C454, not 1274) — confirmed
                                    * at firing too via vRECON. Record-chain lead falsified. */
volatile int vsrc_v    = 1600;     /* target preview V (native rec+0x10 = 1274) */
volatile uint32_t vsrc_state = 0, vsrc_rec = 0, vsrc_native_v = 0, vsrc_native_h = 0;
volatile int vsrc_is_ram = 0, vsrc_writes = 0;

/* === vTE2T — te2 entry change-tracker (recon, auto-armed 1x3 any-zoom, 2026-05-27) ===
 * GOAL: te2 X1 entry @0x01E4CD54 +0x08 = preview V_in (=1274, the real desqueeze lever).
 * Its WRITER (table builder) is not statically findable (computed-indexed/memcpy, geom table
 * 0x91AFEC has 0 literal refs). This passive 10Hz poll tracks +0x08 (and the ACTIVE per-dispsize
 * entry) across zoom toggles to answer: is +0x08 write-once per reconfigure (=patch-window exists)
 * or churned? Plus logs active-entry V per dispsize (mi1/mi2 indexed) — data we never cleanly had.
 * te2 cascade (ALL read te2, none write +0x08): 0x008e5xxx appliers (57c6 SCALER +0x50/54 ratio,
 * 58de RSZ, 5894 stage-3, 59c6 IPIPE) + 0x008e6xxx scheduler (6bf2 reads +0xd4 gate + state bitmask).
 * mode: 0=OFF, 1=LOG (recon, default), 2=PATCH (write vte2t_v to X1 entry+0x08 = test-if-clobbered). */
#define VTE2T_BASE     0x01E4CD54u   /* te2 X1 entry (mi1=1, mi2=4) */
#define VTE2T_TBLBASE  0x01E4C52Cu   /* te2 table base */
#define VTE2T_STATE    0x01E8053Cu   /* EEKO state base: mi1@+0x10, mi2@+0x14, REQ@+0x28, APP@+0x2c */
#define VTE2T_RING     32
#define VTE2T_EEKO_SIZE  0x01E81C94u  /* EEKO preview SIZE V (producer dword, native 1274). */
#define VTE2T_MEM1_EDMAC 0x00032618u  /* Mem1 EDMAC_INFO line count (logical ch 0x12). */
volatile int      vte2t_mode = 1;    /* AUTO-ARM LOG (recon during vEEKO_SRC test 2026-05-28). */
volatile int      vte2t_v    = 1290; /* PATCH target (unused while LOG). */
volatile uint32_t vte2t_ring_ms[VTE2T_RING];
volatile uint32_t vte2t_ring_v[VTE2T_RING];
volatile uint32_t vte2t_ring_src[VTE2T_RING];   /* 0 = X1 entry, 1 = active entry */
volatile int      vte2t_ring_idx = 0;
volatile int      vte2t_changes  = 0;
volatile int      vte2t_writes   = 0;
/* last-seen X1 entry snapshot (0x01E4CD54) */
volatile uint32_t vte2t_h=0, vte2t_v_cur=0, vte2t_30=0, vte2t_40=0, vte2t_44=0, vte2t_50=0, vte2t_54=0, vte2t_d0=0;
volatile uint32_t vte2t_v_first=0, vte2t_v_min=0xffffffff, vte2t_v_max=0;
/* active (per-dispsize) entry */
volatile uint32_t vte2t_mi1=0, vte2t_mi2=0, vte2t_active=0, vte2t_active_v=0;
volatile uint32_t vte2t_req=0, vte2t_app=0;   /* state REQUESTED/APPLIED bitmask */
static uint32_t vte2t_last_v = 0xdeadbeef;
static uint32_t vte2t_last_active_v = 0xdeadbeef;

/* === vBUF — YUV develop buffer REDIRECT (Bilal recipe step 3, 2026-05-24) ===
 * Bilal's working EOSM fix redirects the LV dest buffer to a BIGGER one BEFORE
 * raising V (else overrun->safe-mode = our wall). 5D3: FUN_00166080 @0xFF166170
 * (mnavLvAllocateWriteMemory) type-0xd YUV buffer = base 0x4EE00000 size 0x4A2000.
 * Redirect to SSDevelopExt1 (base 0x4A000000, size 0xE00000=14.7MB ~= 3x). Single
 * getter -> all LV consumers follow. Gate r2==0x4EE00000 (isolates 0xd from 0xe).
 * BUILD 1 = redirect ONLY, native V (de-risk: validate Ext1 free + consumers follow
 * before raising V). Auto-armed (default ON), gated crop_preset 1x3. Hook in cam_dump.
 * V_OV_BUF logs calls/redir/bases. CAVEAT: if Ext1 claimed by RAW rec -> crash -> Ext2. */
volatile int vbuf_arm = 0;            /* DISABLED 2026-05-24: dual read+write instr hooks share
                                       * cache set (E_PATCH_CACHE_COLLISION) -> can't install both;
                                       * + modest V<=1664 fits native buffer so redirect not needed.
                                       * Pivot to coherent in-flow V raise instead. */
volatile uint32_t vbuf_ext1_base = 0x4A000000;
volatile uint32_t vbuf_ext1_size = 0x00E00000;

volatile int vpvctl_mode = 0;
volatile int vpvctl_addr_sel = 1;    /* 0=C88, 1=C94 (v241 says C94=Preview_V) */
volatile int vpvctl_vpct = 125;      /* V scale % (<=130 keeps V<=1664 in buffer) */
volatile uint32_t vpvctl_live_c88 = 0;
volatile uint32_t vpvctl_live_c94 = 0;
volatile uint32_t vpvctl_base = 0;
volatile uint32_t vpvctl_wrote = 0;
volatile int vpvctl_writes = 0;
/* v246: LVx1_StartPreproPath V-clamp register substitute hook (cam_dump side).
 * Single-instruction patch_hook_function @ 0xFF491988 (CMP r5, #0x4000).
 * 0=OFF, 1=LOG, 2=PATCH. PATCH writes regs[5]=0x924 (=2340) in 1x3 X1 mode.
 * Effect: MARV C0F08030 V SIZE = 2340 (sensor binned rows) instead of native 4665.
 * See [[project-lvx1-hiv-hook-target-2026-05-17]]. */
volatile int v246_mode = 0;
/* v244: LVGMT gmtUpdateAvailableArea active override (cam_dump side).
 * Re-uses v243 hook on FUN_0016F844, extends with active P0[3]/P0[5] override.
 * 0=OFF (passive v243 only), 1=LOG (count would-fire), 2=PATCH_A match ICU,
 * 3=PATCH_B anamorphic full. Gate: 1x3 + X1.
 * Per [[pipeline-master-5d3]] + [[project-lvgmt-vrampath-2026-05-17]]. */
volatile int v244_mode = 0;
/* True 1x3 capture dims (user empirical: 1920×2340) */
#define V241_PREVIEW_H 1924   /* keep native pad 1924 (close to true 1920) */
#define V241_PREVIEW_V 2340   /* true 1x3 capture V — fix bottom-cut */

/* v249 — EEKO multi-region table data patch pro 1x3 X1 desqueeze.
 * Per [[project-v249-empirical-x1x5x10-baseline-2026-05-18]] +
 * [[project-eeko-yuvtovram-mulexp-full-reverse-2026-05-18]]:
 *   EEKO FUN_008d451a (RAM 0x01E05EDA) is the AC8 cluster writer. It reads
 *   NUMER/DENOM from te2 table entry per LV event via FUN_008e57c6/8e5894/8e73e2.
 *   X1 native: NUMER=DENOM=1 → FUN_008d42d0 produces AC8=0x80000000 (bypass).
 *   Override NUMER=0x0F, DENOM=0x2D → AC8=1, ACC=0x000F002D = 1:3 V stretch.
 *
 * Multi-region table base: 0x01E4C52C, stride 0x488 × 0xE8.
 * X1 entry (mi1=1, mi2=4): te2_base = 0x01E4C52C + 1*0x488 + 4*0xE8 = 0x01E4CD54.
 * Field offsets in te2 entry:
 *   +0x48 DENOM_A88  (A88 cluster — keep matching AC8 for coherence)
 *   +0x4C NUMER_A88
 *   +0x50 DENOM_AC8  (AC8 cluster — primary V scaler)
 *   +0x54 NUMER_AC8
 *
 * Tier 1 strategy (DATA patch, no code modification): idle task @ 10Hz writes
 * override values to te2 entry RAM cells. Next FUN_008d451a invocation picks
 * up new values. If EEKO caches values internally at LV init → Tier 2 fallback
 * = B.W trampoline on FUN_008d451a entry (Thumb-2 shim needed).
 *
 * Why not just hook ICU AC8 write: v241 ICU EngDrvOutLV writes overwritten by
 * EEKO_EngDrvOuts batch within ms (PM8b empirical). Must patch EEKO source.
 *   0=OFF, 1=LOG (count would-write), 2=PATCH (active te2 write) */
volatile int v249_mode = 0;
volatile int v249_writes = 0;
volatile int v249_skips  = 0;
volatile uint32_t v249_te2_base = 0x01E4CD54;  /* X1 multi-region table entry */
volatile uint32_t v249_numer    = 0x0F;        /* override NUMER → 1:3 V stretch */
volatile uint32_t v249_denom    = 0x2D;        /* native denom (from X5/X10 empirical) */
volatile uint32_t v249_te2_pre_numer = 0;      /* sampled before write */
volatile uint32_t v249_te2_pre_denom = 0;

/* v252 — EEKO stage 4 enable replicated v X1 1x3 LV (Ghidra FUN_008d47be).
 * STATUS: empirically FALSIFIED jako desqueeze target. EEKO chokepoint sample
 * (pt0002_011_X) ukázal že C0F11920/24 mají VALUE STEJNOU napříč všemi módy
 * (1, 0). Liší se jen FREKVENCE writes (X1 5×, X5 387×, X10 417×). Naše
 * EngDrvOutLV(11920, 1) = redundant no-op (X1 init už nastaví). Ponecháno
 * pro dokumentaci + diag. PATCH stále možné zapnout (harmless).
 *   0=OFF, 1=LOG (count would-write), 2=PATCH (no-op write) */
volatile int v252_mode   = 0;
volatile int v252_writes = 0;
volatile int v252_skips  = 0;

/* v253 — EEKO scaler-enable swap pair X1→X5 inversion (1x3 desqueeze).
 * Per pt0002_011_X empirical 3-mode sweep (61 regs s X1 != X5 VALUE):
 *   C0F118D0: X1=0  X5=1   ← FLIP
 *   C0F118D4: X1=1  X5=0   ← FLIP
 *   C0F1A000: X1=0  X5=1   ← FLIP
 *   C0F1A004: X1=1  X5=0   ← FLIP
 * Tohle je SKUTEČNÝ Bilal-style swap pair (na rozdíl od 11500/504 atd. které
 * jsou mode-INDEPENDENT). EEKO RAM writers @ pc 0x01e06dbb/0x01e156fb/
 * 0x01e0f883/0x01e15733 — krátké stub fns "movs r1,#X; bl EngDrvOut" pattern.
 * Override = idle reassert na X5-pattern (1,0,1,0).
 * Risk: EEKO ~24Hz race vs náš 10Hz. Pokud lost → next iter EEKO RAM patch
 * v230-style.
 * Gate: lv && crop_preset==CROP_PRESET_1x3 && lv_dispsize==1.
 *   0=OFF, 1=LOG, 2=PATCH (active 4-reg flip) */
volatile int v253_mode   = 0;
volatile int v253_writes = 0;
volatile int v253_skips  = 0;
volatile uint32_t v253_live_118d0 = 0;   /* shamem post-write diag */
volatile uint32_t v253_live_118d4 = 0;
volatile uint32_t v253_live_1a000 = 0;
volatile uint32_t v253_live_1a004 = 0;

/* v253 FULL mode (mode==3) — coherent Bilal-style override.
 * Source: pt0002_017_X.log empirical 3-mode V_OV_250E sweep (v228 EEKO chokepoint).
 * Filter applied: 74 mode-dep regs → 63 safe regs
 *   - SKIP C0F04008/4508/4A08 (ALL! frame buffer ptrs — write = freeze/black)
 *   - SKIP C0F11044, C0F15080/150C0, C0F16008/600C/6010/6014/6018
 *     (X10=0 init-only, c5 sporadic — not steady-state LV regs)
 * Override = X5 value forced in X1 idle reassert @ 10Hz.
 * NOTE: X10 col often = X5 col → writing X5 vals replicates X5/X10 path in X1. */
static const struct { uint32_t reg; uint32_t x5_val; } v253_full_table[] = {
    { 0xC0F04600, 0x00000004 },  /* per-mode counter   X1n=0x1         */
    { 0xC0F04A00, 0x00000004 },  /* per-mode counter   X1n=0x1         */
    { 0xC0F11008, 0x00000000 },  /* enable             X1n=0x1         */
    { 0xC0F111C0, 0x00000001 },  /* mode flag          X1n=0x0         */
    { 0xC0F111C4, 0x00000001 },  /* mode flag          X1n=0x3         */
    { 0xC0F111C8, 0x00000000 },  /* mode data          X1n=0x10000778  */
    { 0xC0F11340, 0x00000001 },  /* mode flag          X1n=0x0         */
    { 0xC0F11380, 0x00000001 },  /* mode flag          X1n=0x0         */
    { 0xC0F11388, 0x00008fc0 },  /* per-mode           X1n=0x2c31      */
    { 0xC0F11394, 0x02ff047f },  /* EEKO SIZE 767×1151  X1n=0x04f9076f */
    { 0xC0F11400, 0x00000001 },  /* mode flag          X1n=0x0         */
    { 0xC0F11404, 0x00000000 },  /* mode flag          X1n=0x1         */
    { 0xC0F116A0, 0x00000001 },  /* mode flag          X1n=0x0         */
    { 0xC0F116A4, 0x00000000 },  /* mode flag          X1n=0x1         */
    { 0xC0F118D0, 0x00000001 },  /* scaler enable A    X1n=0x0  (round1) */
    { 0xC0F118D4, 0x00000000 },  /* scaler enable A'   X1n=0x1  (round1) */
    { 0xC0F1A000, 0x00000001 },  /* scaler enable B    X1n=0x0  (round1) */
    { 0xC0F1A004, 0x00000000 },  /* scaler enable B'   X1n=0x1  (round1) */
    { 0xC0F1D040, 0x80000000 },  /* mode signal        X1n=0x1         */
    { 0xC0F1D04C, 0x02ff047f },  /* SIZE mirror        X1n=0x04f9076f  */
    { 0xC0F1D050, 0x030004a1 },  /* dim chain          X1n=0x04fa0791  */
    { 0xC0F1D064, 0x030104a0 },  /* dim chain          X1n=0x04fb0790  */
    { 0xC0F26500, 0x00000004 },  /* per-mode counter   X1n=0x1         */
    { 0xC0F26508, 0x14000000 },  /* inverse pair       X1n=0x0ee00000  */
    { 0xC0F26A00, 0x00000004 },  /* per-mode counter   X1n=0x1         */
    { 0xC0F26B00, 0x00000004 },  /* per-mode counter   X1n=0x1         */
    { 0xC0F2C004, 0x80000000 },  /* mode signal        X1n=0x1         */
    { 0xC0F2E100, 0x80000000 },  /* mode signal        X1n=0x1         */
    { 0xC0F2E110, 0x00000001 },  /* mode flag          X1n=0x0         */
    { 0xC0F39000, 0x80000000 },  /* RSZ S2 stage       X1n=0x1         */
    { 0xC0F39018, 0x00000000 },  /* RSZ S2 sub         X1n=0x4         */
    { 0xC0F39054, 0xffffffff },  /* RSZ S2 mask        X1n=0x0         */
    { 0xC0F39480, 0x80000000 },  /* RSZ S2 stage       X1n=0x1         */
    { 0xC0F394AC, 0xffffffff },  /* RSZ S2 mask        X1n=0x0         */
    { 0xC0F39900, 0x80000000 },  /* RSZ S2 stage       X1n=0x1         */
    { 0xC0F3992C, 0xffffffff },  /* RSZ S2 mask        X1n=0x0         */
    { 0xC0F39D80, 0x80000000 },  /* RSZ S2 enable      X1n=0x1         */
    { 0xC0F39DB0, 0x000000ff },  /* RSZ S2 cfg         X1n=0x0         */
    { 0xC0F39DB4, 0x000000ff },  /* RSZ S2 cfg         X1n=0x0         */
    { 0xC0F39DB8, 0x00000000 },  /* RSZ S2 cfg         X1n=0x000f0001  */
    { 0xC0F3A05C, 0xffffffff },  /* mid YUV mask       X1n=0x0         */
    { 0xC0F3A700, 0x80000000 },  /* mid YUV stage      X1n=0x1         */
    { 0xC0F3A72C, 0xffffffff },  /* mid YUV mask       X1n=0x0         */
    { 0xC0F3AB80, 0x80000000 },  /* mid YUV stage      X1n=0x1         */
    { 0xC0F3ABB0, 0x0000003f },  /* mid YUV cfg        X1n=0x0         */
    { 0xC0F3ABB4, 0x0000003f },  /* mid YUV cfg        X1n=0x0         */
    { 0xC0F3ABB8, 0x00000000 },  /* mid YUV cfg        X1n=0x00070001  */
    { 0xC0F3AD80, 0x80000000 },  /* mid YUV stage      X1n=0x1         */
    { 0xC0F3AEC0, 0x80000000 },  /* mid YUV stage      X1n=0x1         */
    { 0xC0F3B000, 0x80000000 },  /* disp comp enable   X1n=0x0         */
    { 0xC0F3B014, 0x00000001 },  /* disp comp flag     X1n=0x0         */
    { 0xC0F3B01C, 0x00000000 },  /* disp comp flag     X1n=0x1         */
    { 0xC0F3B054, 0x030f048f },  /* disp comp dim      X1n=0x04ff0777  */
    { 0xC0F3B070, 0x030f04df },  /* disp comp dim      X1n=0x04ff07c7  */
    { 0xC0F3B074, 0x030904df },  /* disp comp dim      X1n=0x04f907c7  */
    { 0xC0F3B0A8, 0x0000000a },  /* disp comp cfg      X1n=0x6         */
    { 0xC0F3B0AC, 0xffff048d },  /* disp comp cfg      X1n=0xffff0779  */
    { 0xC0F3B0B0, 0x00050000 },  /* disp comp cfg      X1n=0x0         */
    { 0xC0F3B0B8, 0x0005000a },  /* disp comp cfg      X1n=0x6         */
    { 0xC0F3B0BC, 0x0304048d },  /* disp comp cfg      X1n=0x04f90779  */
    { 0xC0F3B0D8, 0x00050054 },  /* disp comp cfg      X1n=0x50        */
    { 0xC0F3B0DC, 0x030404d3 },  /* disp comp cfg      X1n=0x04f907bf  */
    { 0xC0F3D000, 0x80000000 },  /* C0F3D enable       X1n=0x0         */
};
#define V253_FULL_COUNT (sizeof(v253_full_table)/sizeof(v253_full_table[0]))

typedef struct { uint32_t base; uint32_t count; const char *tag; } v224_range_t;
const v224_range_t v224_ranges[] = {
    /* MMIO sweeps - all confirmed mapped per ROM strings */
    { 0xC0F03000, 1024, "EDMAC_TOP" },     /* CH0..CH7 scheduler 4 KB (was 1 KB) */
    { 0xC0F04000, 128,  "LV_DEST" },       /* sensor/LV dest 0x200 */
    { 0xC0F06800, 64,   "SENSOR_TIM" },    /* sensor mode/timing */
    { 0xC0F08000, 1024, "MARV_FULL" },     /* full MARV display compositor 4 KB (was 64-dword sub) */
    { 0xC0F0C000, 256,  "C0F0C" },         /* speculative display path */
    { 0xC0F11000, 1024, "IPIPE2_3" },      /* IPIPE2/3 4 KB */
    { 0xC0F12000, 256,  "C0F12" },         /* between IPIPE and CH25 */
    { 0xC0F13000, 64,   "CH25" },          /* CH25 area undocumented */
    { 0xC0F1C000, 256,  "C0F1C" },         /* speculative ext */
    { 0xC0F38000, 256,  "SENS_PREV" },     /* sensor preview compositor 1 KB */
    { 0xC0F3A000, 64,   "MID_COMP" },      /* mid YUV compositor */
    { 0xC0F3B000, 128,  "DISP_COMP" },     /* display compositor 0x200 */
    { 0xC0F42000, 128,  "CANON_OV" },      /* Canon override area */
    /* RAM: preview_state + Preview_Control + EEKO + shadow */
    { 0x01700000, 256,  "EEKO_SHADOW" },   /* shadow buffer base (per v172) */
    { 0x01E80000, 1024, "EEKO_STATE" },    /* EEKO data section 4 KB (was 1 KB) */
    { 0x01E81800, 256,  "PREV_BACK" },     /* before preview_state */
    { 0x01E81A00, 128,  "PREV_STATE" },    /* preview_state struct */
    { 0x01E81C00, 128,  "PREV_CTRL" },     /* Preview_Control */
    { 0x01E81E00, 256,  "PREV_FWD" },      /* after Preview_Control */
    { 0,          0,    0 },               /* sentinel */
};
#define V224_TOTAL 6720  /* sum of counts above; statically allocated 3 modes */
volatile uint32_t v224_snap_x1[V224_TOTAL];
volatile uint32_t v224_snap_x5[V224_TOTAL];
volatile uint32_t v224_snap_x10[V224_TOTAL];
volatile uint8_t  v224_captured = 0;             /* bit0=x1, bit1=x5, bit2=x10 */
volatile unsigned int v224_capture_evts = 0;
volatile unsigned int v224_skips = 0;
volatile uint32_t v224_last_dispsize = 0;
volatile unsigned int v224_stable_frames = 0;
volatile unsigned int v224_total_dwords = V224_TOTAL;
#define V224_STABLE_REQ 30  /* polling ticks (~3 sec at 10 Hz) before capture */

/* v225 (v226 design) — wide windowed RATE-trace.
 * Wider scan than v224 (full C0F0xxxx + key DRAM). Events recorded ONLY during
 * a window opened on each lv_dispsize transition. Per-addr soft cap dampens
 * per-frame noise. 1st double-RATE arms baseline; 2nd disarms. PURE READ. */
typedef struct { uint32_t base; uint32_t count; const char *tag; } v225_range_t;
/* SAFE-ONLY coverage: identical to v224's confirmed-safe ranges. Wider
 * blanket sweep (0xC0F00000+16K) caused polling task hang on unmapped
 * MMIO. Probes will be added incrementally in future iterations. */
const v225_range_t v225_ranges[] = {
    { 0xC0F03000, 1024, "C0F03" },     /* EDMAC top */
    { 0xC0F04000, 128,  "C0F04" },     /* LV dest */
    { 0xC0F06800, 64,   "C0F068" },    /* sensor timing */
    { 0xC0F08000, 1024, "C0F08" },     /* MARV */
    { 0xC0F0C000, 256,  "C0F0C" },     /* speculative display */
    { 0xC0F11000, 1024, "C0F11" },     /* IPIPE2/3 */
    { 0xC0F12000, 256,  "C0F12" },
    { 0xC0F13000, 64,   "C0F13" },     /* CH25 */
    { 0xC0F1C000, 256,  "C0F1C" },
    { 0xC0F38000, 256,  "C0F38" },     /* sensor preview */
    { 0xC0F3A000, 64,   "C0F3A" },
    { 0xC0F3B000, 128,  "C0F3B" },     /* display compositor */
    { 0xC0F42000, 128,  "C0F42" },     /* Canon override */
    { 0x01700000, 256,  "SHDW" },      /* EEKO shadow */
    { 0x01E80000, 1024, "EEKO" },      /* EEKO state */
    { 0x01E81800, 1024, "PSTATE" },    /* preview_state + Preview_Control + neighbors */
    { 0,          0,    0 },
};
#define V225_TOTAL 7168     /* sum of counts: 4672 + 2304 + 192 padding */
#define V225_MAX_EVTS 8192        /* big buffer for 10s auto-trace */
#define V225_PER_ADDR_CAP 4       /* max events per addr per mode (cap resets on mode change) */
#define V225_AUTO_STOP_MS 15000   /* 15 sec real time (polling Hz unknown) */

volatile uint8_t  v225_active = 0;
volatile uint8_t  v225_arm_pending = 0;
volatile uint32_t v225_tick = 0;
volatile uint32_t v225_evt_count = 0;
volatile uint32_t v225_overflow = 0;
volatile uint32_t v225_window_remaining = 0;
volatile uint32_t v225_prev_disp = 0;
volatile uint32_t v225_window_opens = 0;
volatile uint32_t v225_addr_capped = 0;
volatile uint8_t  v225_flush_request = 0;  /* set by polling on auto-stop, cleared by cam_dump */
volatile uint32_t v225_arm_ms = 0;         /* get_ms_clock() at arm time for realtime auto-stop */
volatile uint32_t v225_max_disp_seen = 0;  /* diagnostic: max lv_dispsize observed in polling */
volatile uint32_t v225_disp_seq[16];        /* diagnostic: ring of distinct dispsize values seen */
volatile uint32_t v225_disp_seq_idx = 0;
volatile uint32_t v225_last_seen[V225_TOTAL];
volatile uint8_t  v225_addr_count[V225_TOTAL];
typedef struct {
    uint32_t addr;
    uint32_t new_val;
    uint32_t old_val;
    uint16_t tick;
    uint8_t  mode;
    uint8_t  reserved;
} v225_evt_t;
volatile v225_evt_t v225_evts[V225_MAX_EVTS];

/* ============================================================================
 * v228 — EEKO_EngDrvOut chokepoint hook (Thumb-2 firmware patch)
 *
 * Patches EEKO firmware @ 0x01E02A00 with B.W → custom Thumb hook code
 * loaded into safe shared-RAM gap @ 0x01E50000 (v172 verified writable).
 *
 * Hook captures every (addr, val, caller_pc, lv_dispsize) tuple that EEKO
 * routes through EEKO_EngDrvOut — 1006 BL callers across EEKO firmware.
 *
 * Arming: tied to v225 RATE arm (double-RATE installs both v225 polling
 *         sweep AND v228 chokepoint hook for the same 15 s window).
 * Output: dedicated 8192-event ring, flushed by cam_dump WL task.
 *
 * NOTE: First version. Risk profile: if hook crashes inside EEKO context,
 *       camera locks. Install/uninstall is gated by v228_enable menu flag
 *       so user can disable on next boot via menu in safe mode.
 * ========================================================================== */
#define V228_MAX_EVTS     65536  /* must match movw+movt limit in hook template (0x10000) */
#define V228_HOOK_ADDR    0x01E50000      /* EEKO RAM gap, v172 confirmed safe */
#define V228_PATCH_TGT    0x01E02A00      /* EEKO_EngDrvOut entry */

typedef struct {
    uint32_t addr;        /* MMIO addr (caller r0)                      */
    uint32_t val;         /* value written (caller r1)                  */
    uint32_t caller;      /* LR snapshot = caller PC + 1 (Thumb bit)    */
    uint32_t mode;        /* lv_dispsize at capture time                */
    uint32_t ts;          /* GET_DIGIC_TIMER() 20-bit us @ 0xC0242014   */
} v228_evt_t;

volatile uint8_t  v228_active     = 0;     /* 1 = log events, 0 = pass-through */
volatile uint32_t v228_evt_count  = 0;
volatile uint32_t v228_overflow   = 0;
volatile v228_evt_t v228_evts[V228_MAX_EVTS];

/* v257 — coherent SIZE+YUV substitution at EEKO_EngDrvOut chokepoint.
 * When v257_subst_active && lv_dispsize==1, the hook looks up each written
 * MMIO addr in v257_table and substitutes the X5 value → forces the full
 * coherent dimension+YUV set (fixes v256 partial-set tearing). Default OFF.
 * 24 entries: 10 YUV (C0F39/3A) + 14 SIZE/geometry (C0F11394/C0F1D/C0F3B0xx).
 * Values = empirical X5 native from V228_E logs. Hook scans N=24 (baked).
 * Hook SLOT6 reads &v257_mode LSB (0=OFF,1=PATCH) — menu var below. */
volatile uint32_t v257_table[24][2] = {
    /* [0..9] YUV resampler coef (chan A/B), via fn_12d2c — proven NO freeze (v256) */
    { 0xC0F39E40, 0x10320000 }, { 0xC0F39E74, 0x10320000 },
    { 0xC0F39EA8, 0x10348000 }, { 0xC0F39EDC, 0x10348000 },
    { 0xC0F39F10, 0x10000000 }, { 0xC0F39F44, 0x10000800 },
    { 0xC0F3ABD8, 0x12000000 }, { 0xC0F3AC0C, 0x12000800 },
    { 0xC0F3ACA8, 0x10280000 }, { 0xC0F3ACDC, 0x10280000 },
    /* [10..19] C0F3B0xx compositor geometry/stride (NOT scheduler-coupled) */
    { 0xC0F3B054, 0x030F048F }, { 0xC0F3B070, 0x030F04DF },
    { 0xC0F3B074, 0x030904DF }, { 0xC0F3B0A8, 0x0000000A },
    { 0xC0F3B0AC, 0xFFFF048D }, { 0xC0F3B0B0, 0x00050000 },
    { 0xC0F3B0B8, 0x0005000A }, { 0xC0F3B0BC, 0x0304048D },
    { 0xC0F3B0D8, 0x00050054 }, { 0xC0F3B0DC, 0x030404D3 },
    /* [20..23] scheduler-coupled SIZE — FROZE in v257 FULL; only scanned in mode 2 */
    { 0xC0F11394, 0x02FF047F }, { 0xC0F1D04C, 0x02FF047F },
    { 0xC0F1D050, 0x030004A1 }, { 0xC0F1D064, 0x030104A0 },
};
CONFIG_INT("crop.v257_mode", v257_mode, 0);  /* 0=OFF, 1=PATCH. Non-static so cam_dump V_OV_257_S can read it. */

/* v257 diagnostic: hook increments this on every v257_table match (substituted
 * write). cam_dump reads via weak extern -> V_OV_257_S line. Lets a test log
 * report HOW MANY substitutions fired + (implicitly) which mode was active.
 * Reset to 0 at install (boot) so each power-cycle window starts clean. */
volatile uint32_t v257_subst_count = 0;

/* === v258 — EDMAC line-count stretch (anti-tearing, NON-EEKO layer) ===
 * Hook SetEDmac dispatcher 0xFFA02DB8 (already hooked passively by v183 in
 * cam_dump). When v258_mode && lv_dispsize==1 && channel==v258_chan, multiply
 * the EDMAC_INFO line-count fields ya(+0x1C) and yb(+0x20) by v258_yfactor in
 * the caller's r2 struct BEFORE the worker packs them. The YUV resampler (v257
 * YUV-only) produces v258_yfactor× lines; this makes the output DMA transfer
 * all of them → fixes the tearing without touching EEKO scheduler regs.
 * EDMAC_INFO layout (Ghidra FUN_00a02db8/c84): off1a@0,off1b@4,off2a@8,off2b@c,
 * off3@10, xa@14,xb@18, ya@1c,yb@20, xn@24,yn@28. y fields mask &0x7FFF (15-bit).
 * Cand channels (V183_CH 1x3 X1): 0x0B (ad=41dd9b00) / 0x04 (ad=0d31a000). */
/* Non-static: cam_dump setedmac_hook reads these via weak extern. */
CONFIG_INT("crop.v258_mode",    v258_mode, 0);     /* 0=OFF, 1=PATCH */
CONFIG_INT("crop.v258_chan",    v258_chan, 0x0B);  /* target EDMAC channel */
CONFIG_INT("crop.v258_yfactor", v258_yfactor, 3);  /* line-count multiplier */

volatile uint8_t  v228_installed  = 0;     /* B.W patch is in place */
volatile uint8_t  v228_flush_request = 0;  /* set on auto-stop, cleared by cam_dump */
volatile uint32_t v228_install_calls = 0;  /* diagnostic: install attempts */
volatile uint32_t v228_uninstall_calls = 0;
volatile uint32_t v228_orig_word  = 0;     /* backup of MEM(0x01E02A00) before patch */

/* Hook template — assembled offline (see /tmp/v228_hook.S).
 * Placeholders 0xABABCDEF (split as movw r? #0xCDEF / movt r? #0xABAB pair)
 * are runtime-patched at install via patch_movw_movt(). 138 bytes total.
 *
 * 2026-05-23 dumper P1+P2: event struct grew 16->20 B (+ts), ring limit
 * raised 32768->65536 (movw+movt 0x10000 baked at 0x1a/0x1e), per-event
 * timestamp captured from 20-bit us timer 0xC0242014 (movw/movt @ 0x4a/0x4e).
 * Stride = count*20 via two adds (lsl#4 + lsl#2) @ 0x2e/0x32.
 * Patch-slot movw offsets shifted: SLOT3=0x26 SLOT4=0x3e SLOT5=0x60. */
/* 2026-05-23 eve: extended to v228 logging + v257 substitution (204 B,
 * /tmp/v257_hook.S). First 5 slots IDENTICAL to old v228 (0x02/0x10/0x26/
 * 0x3e/0x60) → logging byte-identical, all V228/v250/v254 diagnostics intact.
 * New slots: SLOT6(&v257_mode)=0x70 SLOT7(&lv_dispsize)=0x7e SLOT8(&v257_table)=0x98.
 * Scan count by mode (2026-05-24): v257_mode==1 → 10 (YUV-only = v256 proven
 * no-freeze stretch), else → 20 (YUV+C0F3B0xx = documents freeze). Scheduler
 * SIZE [20..23] never scanned (froze in FULL). Table order MUST stay
 * [YUV10][C0F3B0xx10][scheduler SIZE 4]. */
/* 2026-05-24: +SLOT9 substitution counter (v257_subst_count++ on table match,
 * offset 0xaa). Template grew 204->218 B. Logging slots (0x02..0x98) unchanged;
 * only 3 forward-branch displacement bytes (0x7c/0x8a/0xa4) shifted +14 B.
 * Round-trip verified: arm-none-eabi-as v257_hook.S == this array. */
static const uint8_t v228_hook_template[218] = {
    0x1f,0xb5,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x13,0x78,
    0x00,0x2b,0x2f,0xd0,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,
    0x13,0x68,0x40,0xf2,0x00,0x04,0xc0,0xf2,0x01,0x04,0xa3,0x42,
    0x1c,0xda,0x4c,0xf6,0xef,0x54,0xca,0xf6,0xab,0x34,0x04,0xeb,
    0x03,0x14,0x04,0xeb,0x83,0x04,0x20,0x60,0x61,0x60,0x05,0x9b,
    0xa3,0x60,0x4c,0xf6,0xef,0x53,0xca,0xf6,0xab,0x33,0x1b,0x68,
    0xe3,0x60,0x42,0xf2,0x14,0x03,0xcc,0xf2,0x24,0x03,0x1b,0x68,
    0x23,0x61,0x13,0x68,0x03,0xf1,0x01,0x03,0x13,0x60,0x07,0xe0,
    0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x13,0x68,0x03,0xf1,
    0x01,0x03,0x13,0x60,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,
    0x14,0x68,0x00,0x2c,0x20,0xd0,0x4c,0xf6,0xef,0x53,0xca,0xf6,
    0xab,0x33,0x1b,0x68,0x01,0x2b,0x19,0xd1,0x01,0x2c,0x01,0xd1,
    0x0a,0x23,0x00,0xe0,0x14,0x23,0x00,0x98,0x4c,0xf6,0xef,0x52,
    0xca,0xf6,0xab,0x32,0x14,0x68,0x84,0x42,0x09,0xd1,0x54,0x68,
    0x01,0x94,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x14,0x68,
    0x01,0x34,0x14,0x60,0x02,0xe0,0x08,0x32,0x01,0x3b,0xef,0xd1,
    0xbd,0xe8,0x1f,0x40,0x42,0xf6,0xd0,0x23,0xc0,0xf2,0xe0,0x13,
    0x1b,0x68,0x1b,0x68,0xc0,0xf3,0x12,0x02,0xd1,0x50,0x01,0x60,
    0x70,0x47,
};

/* Patch a 4-byte Thumb-2 MOVW (Rd, imm16) at hook_base + offset. */
static void v228_patch_movw(uint8_t *p, uint8_t rd, uint16_t imm16)
{
    uint32_t imm4 = (imm16 >> 12) & 0xF;
    uint32_t i    = (imm16 >> 11) & 0x1;
    uint32_t imm3 = (imm16 >> 8)  & 0x7;
    uint32_t imm8 = imm16 & 0xFF;
    uint16_t hw1 = 0xF240 | (i << 10) | imm4;
    uint16_t hw2 = (imm3 << 12) | ((uint16_t)rd << 8) | imm8;
    p[0] = hw1 & 0xFF;  p[1] = (hw1 >> 8) & 0xFF;
    p[2] = hw2 & 0xFF;  p[3] = (hw2 >> 8) & 0xFF;
}

static void v228_patch_movt(uint8_t *p, uint8_t rd, uint16_t imm16)
{
    uint32_t imm4 = (imm16 >> 12) & 0xF;
    uint32_t i    = (imm16 >> 11) & 0x1;
    uint32_t imm3 = (imm16 >> 8)  & 0x7;
    uint32_t imm8 = imm16 & 0xFF;
    uint16_t hw1 = 0xF2C0 | (i << 10) | imm4;
    uint16_t hw2 = (imm3 << 12) | ((uint16_t)rd << 8) | imm8;
    p[0] = hw1 & 0xFF;  p[1] = (hw1 >> 8) & 0xFF;
    p[2] = hw2 & 0xFF;  p[3] = (hw2 >> 8) & 0xFF;
}

static void v228_patch_pair(uint8_t *base, uint32_t off, uint8_t rd, uint32_t abs_addr)
{
    v228_patch_movw(base + off,       rd, (uint16_t)(abs_addr        & 0xFFFF));
    v228_patch_movt(base + off + 4,   rd, (uint16_t)((abs_addr >> 16) & 0xFFFF));
}

/* Encode Thumb-2 B.W (unconditional wide branch) from src to tgt.
 * tgt should be Thumb-bit-clear (caller adds | 1 only for BX/BLX targets). */
static uint32_t v228_encode_b_w(uint32_t src, uint32_t tgt)
{
    int32_t offset = (int32_t)(tgt - (src + 4));     /* PC = src + 4 */
    uint32_t u   = (uint32_t)offset;
    uint32_t S   = (u >> 24) & 1;
    uint32_t I1  = (u >> 23) & 1;
    uint32_t I2  = (u >> 22) & 1;
    uint32_t imm10 = (u >> 12) & 0x3FF;
    uint32_t imm11 = (u >> 1)  & 0x7FF;
    uint32_t J1 = (~(I1 ^ S)) & 1;
    uint32_t J2 = (~(I2 ^ S)) & 1;
    uint16_t hw1 = 0xF000 | (S << 10) | imm10;
    uint16_t hw2 = 0x9000 | (J1 << 13) | (J2 << 11) | imm11;
    return ((uint32_t)hw2 << 16) | hw1;
}

void v228_install(void)
{
    if (v228_installed) return;
    v228_install_calls++;

    /* Safety: verify the EEKO firmware bytes at 0x01E02A00 match what we
     * expect (LDR r3, [pc, #0xCC] = 0x4B33 + UBFX HW1 = 0xF3C0).
     * If they don't, we may be re-entering a patched state from a prior
     * module load — skip patching to avoid clobbering our own B.W as
     * "original". */
    uint32_t expected_orig = 0xF3C04B33;   /* (HW1 of UBFX << 16) | LDR */
    uint32_t current = MEM(V228_PATCH_TGT);
    if (current != expected_orig) return;   /* not in clean state, abort */

    /* 1. Copy hook template to EEKO RAM gap */
    uint8_t *hook = (uint8_t *)V228_HOOK_ADDR;
    for (uint32_t i = 0; i < sizeof(v228_hook_template); i++)
        hook[i] = v228_hook_template[i];

    /* 2. Patch 5 MOVW/MOVT pairs with real global addresses */
    v228_patch_pair(hook, 0x02, /*r2*/ 2, (uint32_t)&v228_active);
    v228_patch_pair(hook, 0x10, /*r2*/ 2, (uint32_t)&v228_evt_count);
    v228_patch_pair(hook, 0x26, /*r4*/ 4, (uint32_t)&v228_evts[0]);
    v228_patch_pair(hook, 0x3e, /*r3*/ 3, (uint32_t)&lv_dispsize);
    v228_patch_pair(hook, 0x60, /*r2*/ 2, (uint32_t)&v228_overflow);
    /* v257 substitution slots */
    v228_patch_pair(hook, 0x70, /*r2*/ 2, (uint32_t)&v257_mode);
    v228_patch_pair(hook, 0x7e, /*r3*/ 3, (uint32_t)&lv_dispsize);
    v228_patch_pair(hook, 0x98, /*r2*/ 2, (uint32_t)&v257_table[0][0]);
    v228_patch_pair(hook, 0xaa, /*r2*/ 2, (uint32_t)&v257_subst_count);
    v257_subst_count = 0;   /* clean window per boot */

    /* 3. Backup orig 4 bytes at EEKO_EngDrvOut entry, then patch B.W */
    v228_orig_word = MEM(V228_PATCH_TGT);
    uint32_t branch = v228_encode_b_w(V228_PATCH_TGT, V228_HOOK_ADDR);
    MEM(V228_PATCH_TGT) = branch;

    /* 4. Sync caches (best effort — EEKO has its own I-cache we can't reach) */
    sync_caches();

    v228_installed = 1;
}

static void v228_uninstall(void)
{
    if (!v228_installed) return;
    v228_uninstall_calls++;
    /* Restore orig 4 bytes — deactivates hook for new callers immediately.
     * Hook RAM at 0x01E50000 stays populated; harmless when not branched to. */
    MEM(V228_PATCH_TGT) = v228_orig_word;
    sync_caches();
    v228_installed = 0;
    v228_active    = 0;
}

/* ============================================================================
 * v255 — EEKO IPC cmd-dispatch logger (Thumb-2 firmware patch)
 *
 * Hooks fn_1B938 entry (0x01E1B938) = EEKO IPC command dispatcher (tbb on cmd
 * code). Reversed 2026-05-23: fn_1A6EA message-pump → type 3 → fn_1B938; the
 * cmd code (msg[1]) lands in r0 and selects the tbb branch (0x23→idx 0x300,
 * 0x25→0x301, ...). The dispatcher-chain memory says the X1-vs-X5 mode
 * differentiator IS this cmd code (per [[project-eeko-ipc-dispatcher-chain-2026-05-23]]).
 * This logger captures (cmd=r0, param=r1, lv_dispsize, ts) per dispatch so we
 * can EMPIRICALLY learn which cmd code each dispsize sends — the one missing
 * fact blocking the architectural fix (substitute X5 cmd in X1). NO GUESSING.
 *
 * Same B.W-trampoline mechanism as v228, separate RAM gap @ 0x01E50100
 * (v228 hook is 138 B @ 0x01E50000, ends 0x01E5008A — no overlap).
 * Trampoline re-executes the displaced original push.w then B.W to tgt+4
 * (fn_1B938 is too large to inline-replicate like EEKO_EngDrvOut). PASSIVE.
 * ========================================================================== */
#define V255_MAX_EVTS     8192            /* cmd dispatch is infrequent (reconfig events) */
#define V255_HOOK_ADDR    0x01E50100      /* EEKO RAM gap, above v228 hook */
#define V255_PATCH_TGT    0x01E1B938      /* fn_1B938 entry */

typedef struct {
    uint32_t cmd;         /* dispatch index = r0 at fn_1B938 entry (msg[1]) */
    uint32_t param;       /* r1 (msg[2])                                    */
    uint32_t mode;        /* lv_dispsize at capture time                    */
    uint32_t ts;          /* GET_DIGIC_TIMER() 20-bit us @ 0xC0242014       */
} v255_evt_t;

volatile uint8_t  v255_active     = 0;
volatile uint32_t v255_evt_count  = 0;
volatile uint32_t v255_overflow   = 0;
volatile v255_evt_t v255_evts[V255_MAX_EVTS];
volatile uint8_t  v255_installed  = 0;
volatile uint32_t v255_install_calls = 0;
volatile uint32_t v255_orig_word  = 0;

/* Hook template — assembled offline (see /tmp/v255_hook.S). 112 bytes.
 * Placeholders 0xABABCDEF (movw #0xCDEF / movt #0xABAB) runtime-patched.
 * movw slot offsets: SLOT1=0x02 SLOT2=0x10 SLOT3=0x22 SLOT4=0x32 SLOT5=0x54.
 * Displaced orig push.w @ 0x68, final B.W placeholder @ 0x6c. */
static const uint8_t v255_hook_template[112] = {
    0x1f,0xb5,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x13,0x78,
    0x00,0x2b,0x29,0xd0,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,
    0x13,0x68,0x42,0xf2,0x00,0x04,0xa3,0x42,0x18,0xda,0x4c,0xf6,
    0xef,0x54,0xca,0xf6,0xab,0x34,0x04,0xeb,0x03,0x14,0x20,0x60,
    0x61,0x60,0x4c,0xf6,0xef,0x53,0xca,0xf6,0xab,0x33,0x1b,0x68,
    0xa3,0x60,0x42,0xf2,0x14,0x03,0xcc,0xf2,0x24,0x03,0x1b,0x68,
    0xe3,0x60,0x13,0x68,0x03,0xf1,0x01,0x03,0x13,0x60,0x07,0xe0,
    0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x13,0x68,0x03,0xf1,
    0x01,0x03,0x13,0x60,0xbd,0xe8,0x1f,0x40,0x2d,0xe9,0xf0,0x47,
    0xff,0xf7,0xfe,0xbf,
};

void v255_install(void)
{
    if (v255_installed) return;
    v255_install_calls++;

    /* fn_1B938 first instruction = push.w {r4-r8,sb,sl,lr} = bytes 2d e9 f0 47
     * → MEM() little-endian = 0x47F0E92D. Abort if not clean. */
    uint32_t expected_orig = 0x47F0E92D;
    uint32_t current = MEM(V255_PATCH_TGT);
    if (current != expected_orig) return;

    uint8_t *hook = (uint8_t *)V255_HOOK_ADDR;
    for (uint32_t i = 0; i < sizeof(v255_hook_template); i++)
        hook[i] = v255_hook_template[i];

    v228_patch_pair(hook, 0x02, /*r2*/ 2, (uint32_t)&v255_active);
    v228_patch_pair(hook, 0x10, /*r2*/ 2, (uint32_t)&v255_evt_count);
    v228_patch_pair(hook, 0x22, /*r4*/ 4, (uint32_t)&v255_evts[0]);
    v228_patch_pair(hook, 0x32, /*r3*/ 3, (uint32_t)&lv_dispsize);
    v228_patch_pair(hook, 0x54, /*r2*/ 2, (uint32_t)&v255_overflow);

    /* Patch the trailing B.W to continue at fn_1B938 + 4 (after displaced push.w) */
    uint32_t back = v228_encode_b_w(V255_HOOK_ADDR + 0x6c, V255_PATCH_TGT + 4);
    *(volatile uint32_t *)(hook + 0x6c) = back;

    /* Backup orig word, then patch entry B.W → hook */
    v255_orig_word = MEM(V255_PATCH_TGT);
    uint32_t branch = v228_encode_b_w(V255_PATCH_TGT, V255_HOOK_ADDR);
    MEM(V255_PATCH_TGT) = branch;

    sync_caches();
    v255_installed = 1;
}

static void v255_uninstall(void)
{
    if (!v255_installed) return;
    MEM(V255_PATCH_TGT) = v255_orig_word;
    sync_caches();
    v255_installed = 0;
    v255_active    = 0;
}

/* ============================================================================
 * v256 — fn_12d2c YUV-coefficient override (desqueeze attempt, 2026-05-23 eve)
 *
 * fn_12d2c @ 0x01E12D2C = EEKO C0F39/C0F3A dual-channel YUV writer (reversed
 * this session: cmd 0x3 → fn_153e6 → g_config @ 0x1E81A80 → fn_12d2c).
 * Writes 5 chanA + 5 chanB regs from valuesA[]/valuesB[] arrays via reg_lut
 * @ 0x1E4C224 → fn_1153c → reg_lut 0x1E4C1EC → C0F39/3A.
 *
 * 10 regs = self-contained group, DOWNSTREAM of mi1/mi2 region scheduler
 * (the X1 dual-pass that froze in v249) → forcing the coefficients does NOT
 * touch the path-switch → should not trigger v249-style freeze.
 *
 * Hook substitutes valuesA[0..4]/valuesB[0..4] with empirical X5 native values
 * (from pt0002 V228_E logs) when lv_dispsize==1. Wins the per-frame race because
 * it runs INSIDE the writer. Menu-gated via v256_mode (default OFF).
 *
 * X5 values in reg_lut i-order:
 *   chanA: i0 C0F3ABD8=12000000  i1 C0F39F10=10000000  i2 C0F3ACA8=10280000
 *          i3 C0F39E40=10320000  i4 C0F39EA8=10348000
 *   chanB: i0 C0F3AC0C=12000800  i1 C0F39F44=10000800  i2 C0F3ACDC=10280000
 *          i3 C0F39E74=10320000  i4 C0F39EDC=10348000
 * ========================================================================== */
#define V256_HOOK_ADDR    0x01E50200      /* EEKO RAM gap, above v255 (ends 0x01E50170) */
#define V256_PATCH_TGT    0x01E12D2C      /* fn_12d2c entry */

volatile uint32_t v256_tableA[5] = { 0x12000000, 0x10000000, 0x10280000, 0x10320000, 0x10348000 };
volatile uint32_t v256_tableB[5] = { 0x12000800, 0x10000800, 0x10280000, 0x10320000, 0x10348000 };
volatile uint8_t  v256_installed = 0;
volatile uint32_t v256_install_calls = 0;
volatile uint32_t v256_orig_word = 0;

/* v256_mode menu var (CONFIG_INT). Hook SLOT1 reads its LSB (0=OFF,1=PATCH). */
static CONFIG_INT("crop.v256_mode", v256_mode, 0);

/* Hook template — assembled offline (/tmp/v256_hook.S). 86 bytes.
 * movw slots: SLOT1(=&v256_mode)=0x02 SLOT2(=&lv_dispsize)=0x10
 *             SLOT3(=&v256_tableA)=0x22 SLOT4(=&v256_tableB)=0x2a.
 * Displaced push.w @ 0x4e, B.W placeholder @ 0x52. */
static const uint8_t v256_hook_template[86] = {
    0x3f,0xb5,0x4c,0xf6,0xef,0x53,0xca,0xf6,0xab,0x33,0x1c,0x78,
    0x00,0x2c,0x1c,0xd0,0x4c,0xf6,0xef,0x53,0xca,0xf6,0xab,0x33,
    0x1c,0x68,0x01,0x2c,0x15,0xd1,0x00,0x98,0x01,0x99,0x4c,0xf6,
    0xef,0x54,0xca,0xf6,0xab,0x34,0x4c,0xf6,0xef,0x55,0xca,0xf6,
    0xab,0x35,0x00,0x22,0x54,0xf8,0x22,0x30,0x40,0xf8,0x22,0x30,
    0x55,0xf8,0x22,0x30,0x41,0xf8,0x22,0x30,0x01,0x32,0x05,0x2a,
    0xf4,0xdb,0xbd,0xe8,0x3f,0x40,0x2d,0xe9,0xf0,0x47,0xff,0xf7,
    0xfe,0xbf,
};

void v256_install(void)
{
    if (v256_installed) return;
    v256_install_calls++;

    /* fn_12d2c first instr = push.w {r4-r8,sb,sl,lr} = 2d e9 f0 47 → MEM = 0x47F0E92D */
    uint32_t expected_orig = 0x47F0E92D;
    if (MEM(V256_PATCH_TGT) != expected_orig) return;

    uint8_t *hook = (uint8_t *)V256_HOOK_ADDR;
    for (uint32_t i = 0; i < sizeof(v256_hook_template); i++)
        hook[i] = v256_hook_template[i];

    v228_patch_pair(hook, 0x02, /*r3*/ 3, (uint32_t)&v256_mode);
    v228_patch_pair(hook, 0x10, /*r3*/ 3, (uint32_t)&lv_dispsize);
    v228_patch_pair(hook, 0x22, /*r4*/ 4, (uint32_t)&v256_tableA[0]);
    v228_patch_pair(hook, 0x2a, /*r5*/ 5, (uint32_t)&v256_tableB[0]);

    uint32_t back = v228_encode_b_w(V256_HOOK_ADDR + 0x52, V256_PATCH_TGT + 4);
    *(volatile uint32_t *)(hook + 0x52) = back;

    v256_orig_word = MEM(V256_PATCH_TGT);
    uint32_t branch = v228_encode_b_w(V256_PATCH_TGT, V256_HOOK_ADDR);
    MEM(V256_PATCH_TGT) = branch;

    sync_caches();
    v256_installed = 1;
}

/* ============================================================================
 * v260 — fn_153e6 ENTRY hook (Thumb EEKO RAM trampoline, 2026-05-28)
 *
 * Architectural pivot after empirical proof: ALL EEKO struct async writes from
 * idle task = FREEZE (te2+SIZE combo, EEKO SIZE C94 alone, g_config+0x44 alone
 * — 3 different addresses, same outcome). Only async-safe lever is te2+0x08
 * alone (cosmetic only — producer fills only 1274 rows, ingest >1274 = noise).
 *
 * Solution: intercept fn_153e6 (EEKO IPC cmd 3 = LV reconfigure event) ENTRY,
 * pre-write target V to all 3 EEKO sources BEFORE fn_153e6 reads them = sync
 * timing with Canon's natural reconfigure = coherent dispatch downstream.
 *
 * Fires on every cmd 3 dispatch (= zoom toggle X1↔X5 = user's existing protocol).
 * Stable X1 idle = NO fires = no clobber risk.
 *
 * Sources patched (all derived from prior reverse, see HANDOFF):
 *   1. te2 X1 +0x08 @ 0x01E4CD5C    (te2 ingest V, proven async-safe lever)
 *   2. EEKO SIZE     @ 0x01E81C94   (producer V → C0F11394 SIZE via fn_05894)
 *   3. scaler-V      @ 0x01E81CA0   (EEKO RSZ engine V → C0F1D04C/050/064 high=V-1;
 *                                    was g_config+0x44, repurposed 2026-06-01 — this is the
 *                                    intra-EEKO V field that v260 left native and froze@1290.
 *                                    NOTE crop_rec.c:142 mislabels 0x01E81CA0 as 'H secondary'; it is V.)
 *
 * Risk: hand-assembled Thumb-2 EEKO RAM trampoline. Any byte wrong = brick.
 * Default v260_mode=0 (=hook installed as no-op pass-through). User enables
 * PATCH mode via menu AFTER verifying boot. Hook installs via target-byte
 * sanity check (abort if MEM(0x01E153E6) != 0x4D67B5F0; the earlier
 * 0x674DB5F0 was a byte-swap error fixed in build #2 — see install code).
 *
 * Template asm @ /tmp/v260_hook.S, 148 bytes. Slot offsets:
 *   0x02=&v260_mode  0x12=&lv_dispsize  0x22=&crop_preset
 *   0x32=&v260_v_target  0x72=&v260_writes  0x90=B.W back-jump
 * Displaced originals: push {r4,r5,r6,r7,lr} @ 0x86, movw/movt r5=0x01E80390 @ 0x88-0x8F.
 * ========================================================================== */
#define V260_HOOK_ADDR    0x01E50300      /* EEKO RAM gap, above v256 (ends ~0x01E50256) */
#define V260_PATCH_TGT    0x01E153E6      /* fn_153e6 entry (Thumb) */
#define V260_BACK_TARGET  0x01E153EA      /* = +4 (post displaced push+ldr) */

volatile int v260_mode     = 0;   /* SAFE BOOT (reverted 2026-06-01): auto-arm froze on boot LV-init.
                                   * Every working V-patch freezes until MARV/EDMAC downstream follows
                                   * (structural desync confirmed). Manual menu arm only; coherent multi-
                                   * branch solution is the real fix in progress. */
volatile int v260_v_target = 1290;/* producer ceiling (1274+16); = the V already proven coherent for
                                   * te2+SIZE → isolates the new scaler-V (0x01E81CA0) write as the only var. */

/* BUILD 4/5 (2026-06-02) — coherent g_config V-INPUT patch at the SOURCE.
 * Hook = cam_dump patch_hook_function @0xFF510FB8 (FUN_00510fb8, the 0x1F0
 * "__PathDrvWrap_EekoSsrawToYuvLvPa" msg builder = g_config source, byte-1:1).
 * Patches param_1 V-words BEFORE the memcpy → g_config raised → EEKO recomputes
 * the WHOLE compositor (FUN_008e34d2, 1280 window→C0F3B0xx) coherently = native-
 * style mode change, NOT output-force. SAFE (no EEKO hand-asm). Coherent set
 * (LOG-confirmed B4): +0x44 high16 + +0x144/+0x164/+0x188 low16 = V. H + te2 ratio
 * untouched. See [[project_final_display_convergence_2026_06_02]]. */
volatile int b4_arm    = 0;        /* 0 = OFF. 1 = PRODUCER (vssdev develop V + vBUF buffer + g_config source patch). */
volatile int b4_target = 1290;     /* staged target V; native 1280/1274. 1290→1456→1664 (<=1664). */
volatile int b4_disp   = 0;        /* DEAD (clobbered live-poke); menu entry removed BUILD 45, var kept for code refs. */
volatile int b4_diag   = 0;        /* BUILD 45 — 1 = write DISTINCT sentinels (propagation probe), needs b4_arm=1. */
volatile int e37_install = 0;      /* BUILD 49 — 1 = plant FUN_008e37b8 Thumb ROM hook (the coherent node). Arm during STABLE X1, then zoom-bounce. b4_arm=PATCH/passthrough, b4_target=V. */
volatile int ch19_skip   = 0;      /* BUILD 55 — 1 = CH19(0x19) off1b 2:1 row-skip (read every other row of full FOV). DECISIVE test: does CH19 feed preview? gated 1x3 X1, full-FOV yb only, reversible (power-cycle). */
/* BUILD 58 — CH19 develop READ decimation, STAGED armed micro-test (record-safe confirmed wf_f4bed673).
 * 0=off, 1=passthrough (intercept Canon develop CH19 + native writeback = confirm interception harmless),
 * 2=mild (yb -= ch19_yb_sub = crop-boundary / crash-boundary probe), 3=full 2:1 (off1b+=pitch, yb/=2).
 * Gated 1x3 X1 + src 0d3 + Canon ROM caller + full-FOV yb. TEST IN LOSSLESS. Reversible (power-cycle). */
volatile int ch19_arm    = 0;      /* BUILD 60 — manual CH19-only arm (left for diagnostics). Coherent test uses dev_dec_arm. */
volatile int ch19_yb_sub = 64;     /* rows subtracted from CH19 yb in ch19_arm=2 (manual) */
/* BUILD 61 — COHERENT develop decimate: patch BOTH C0F13068 (develop expected-count, high16 = per-mode
 * height 2339 X1 / 1079 X10, via engio FUN_00290c80 hook) AND CH19 yb (via setedmac hook) together.
 * BUILD59 proved CH19-alone -> err70 because C0F13068 count stayed 2339. dev_dec_arm: 0=off,
 * 1=log-only (PASSIVE: confirm engio hook stable + C0F13068 write rate/clobber, NO patch),
 * 2=mild coherent (both -= dev_dec_sub, no off1b = does matching count avoid err70?),
 * 3=full 2:1 coherent (C0F13068 high16 -> ~1170 + CH19 off1b 2:1 + yb -> 1170 = real uncrop).
 * Gated 1x3 X1. TEST LOSSLESS. Reversible (volatile, power-cycle). */
/* ===== B997 — AUTO-VOLBA MUSÍ PLATIT UŽ PŘI NAČTENÍ MODULU ========================
 * Běh 2026-08-23 16:38: všechno bylo na 1169, ale `08184` a `38024` zůstaly na 2339,
 * takže předěl v půlce nezmizel. Důvod je POŘADÍ:
 *   `184 = 2/1`  → `C0F08184` se commituje JEDNOU, brzy při rozjezdu LV,
 *   kdežto `dev_dec_arm` se nastavuje až v `crop_rec_polling_cbr` (shoot_task).
 * Ten jeden commit tedy přišel dřív, než bylo co číst → vzal větev „2339".
 * (Počet `C0F13068` se píše opakovaně — `c13s = 8/6` — takže ten pozdější zápisy
 *  chytily a decimoval se správně. Proto seděl počet a nesedělo okno.)
 * ⇒ Volba se inicializuje UŽ PŘI DEKLARACI z `B989_AUTO`, tedy dřív, než se rozběhne
 *   jakýkoli hook nebo CBR. Menu ji pak jen přepíná. */
/* B1089 (2026-08-25): 0 = NIC se nearmuje. Trasa 3 (CH19 2:1 + `C0F13068` na 1169)
 * se vypina, protoze (a) Bilal CH19 nesaha vubec, (b) B84 uz zmerilo, ze CH19
 * decimace preview nezmeni, (c) zapisy do produkcniho retezu bez EDMAC#24
 * redirectu kazi RAW (Bilal ř.1953) — user hlasil rozsypany zaznam.
 * Karta je tim zase bezpecna na natáčení; jede jen recon. */
#define B989_AUTO 0
volatile int dev_dec_arm = (B989_AUTO == 3) ? 3 : 0;      /* BUILD 63 — OFF for clean native OUTPUT-window scan (no decimation interference) */
volatile int dev_dec_sub = 256;    /* rows subtracted in arm=2 (mild coherent probe) */
/* B773 — lossless-raw DECODER V-count -> 1080 (the missing alive/frozen trio member).
 * Own flag on purpose (dev_dec_arm=4 would trip legacy >=2/>=3 branches: CH19 2:1
 * decimation, B82 output-window half, list-path subst). Consumed by cam_dump
 * engio_hook: exact val-match 0x0923077f -> 0x0437077f, additionally gated on the
 * full V2 set armed (rw+sel+hivw+e24). ROM-derived writer chain (2026-08-06):
 * DecodeLosslessRawPath FUN_003d3f04 -> FUN_003d4248(geom) -> FUN_00420454 ->
 * EngDrvOut(0xC0F13068,(W-1)|(V-1)<<16) = the already-hooked engio chokepoint. */
volatile int c13_arm = 0;
/* B774 — FULL SET master switch. 1 = arm the whole coherent V2 package in one
 * click (sel+e24+hivw5+rw+c13). 2 = additionally m578 (C0F08578 0x100->0 =
 * X5-style MARV display mode, consumed by cam_dump). B773 test closed the state
 * matrix: alive NEEDS BOTH 13068=0x0437077f AND 08578=0 (each alone = frozen;
 * B765 "symptom" verdict was an incomplete-set artifact). Mirrored edge-triggered
 * in crop_rec_polling_cbr. */
volatile int fullset_arm = 0;
static int fullset_prev = 0;
/* B811 — decimate-to-fit test (cheap C probe before the g_config-source asm).
 * Same upstream set as fullset level 1 BUT hivw target = 2339 (near-full FOV,
 * under HeadTimer 2378) instead of 1600. Purpose: MEASURE what EEKO does to the
 * compositor (C0F3B054) when the develop window is near-full — confirms the
 * "compositor follows window, not output" mismatch (B806 at 1600 => 1599 pink).
 * If more scene appears (not just pink) the direction holds; the compositor=output
 * fix is then the g_config-source seed. NO display force. */
volatile int d2f_arm = 0;
static int d2f_prev = 0;
/* B882 — BILAL DEVELOP-INGEST PIVOT (2026-08-18). After B865-881 (EEKO display-scaler
 * campaign) hit the architectural wall — x5 te2 quad idx=5 is 1/1 passthrough, an active
 * 1904 scaler → Err70 (EekoSsrawToYuvLvPath abort-timeout, confirmed B881 burst) — the pivot
 * is to Bilal's ACTUAL mechanism: he never fights the display scaler for FOV, he recovers
 * height at DEVELOP-INGEST (his words: "increase EDMAC_9_Vertical and C0F08184 more than
 * actual RAW_V to recover preview height", after EDMAC_24 redirect). B807-814 already tried
 * e24+hivw and rec4 rejected input >1317 (topology) — BUT EDMAC#9 (found 2026-08-18, AFTER
 * B814) was never in that set, and Bilal calls it required. B882 = the B813/814 develop-ingest
 * set (sel rec4 + e24 make-room + hivw 2339 + g_config source seed) PLUS ved9 (EDMAC#9 raise) =
 * the ONE untested variable, assembled coherently (pravidlo balíku). Decisive recon: does rec4
 * HOLD the raised input with EDMAC#9 present, or still fall back to X1-native (mi=1/4)? */
volatile int b882_arm = 0;
static int b882_prev = 0;
/* B887 — PATH A: X1 full-FOV via BUFFER ENLARGE + develop full-read. 7-fork pipeline reverz
 * (2026-08-18, REVERSE_PIPELINE_10TASKS) VALIDOVAL: YUV buffer case8 (FUN_00166080) = fixní
 * 0x280000 (~1376 řádků @1904w, ~1 B/px); develop OŘEZÁVÁ 2402→1318 (Hiv); MEZI develop a
 * bufferem NENÍ decimátor (SSLT crop, RSHD horizontal, core 1:1); 11ACC je ZA bufferem (pozdě).
 * B882 (Hiv 2339) zamrzla na compositor 2301 > buffer-edge. FIX A = ZVĚTŠIT buffer (Bilalův
 * mechanismus, na 5D3 ROM patch): case8 0x280000→0x500000 (drží 2402) + relokovat case9/10 za
 * něj do 29MB mezery (ip+0x500000..0x5c8000, ověřeno volné). 3 verified patch_instruction
 * (capstone-encoded). + B882 develop full-read. Gated X1 1x3. Unpatch na disarm. */
volatile int afull_arm = 0;
static int afull_prev = 0;
static int afull_patched = 0;
/* B890 — display downscale coefs are FIXED ROM-derived (te2 QUAD idx1 +0x20..0x34 = 65/119,
 * 27/49, taps 1/1 → 0.546) in cam_dump b4_hook. B889's tunable vden wrote te2 cd54 = WRONG
 * table (fn149ce reads QUAD, not cd54) = hard freeze; removed. */
/* B883 — downscale-to-fit modifier for the x5-1x3 clone (B880/B881). Root cause of all Err70
 * (B865-881) confirmed from 5 sources: LV YUV write buffer = fixed 0x280000 (1.31M px); we always
 * set OUTPUT 1904×1274 (2.4M px) → overflow → EEKO YUV job abort-timeout = Err70. Fix: make the
 * scaler DOWNSCALE the output to fit. B883=1 shrinks the V output 1274→425 (V ratio 1/3, in SIZE
 * fn15178 + scaler te2 dbd4), so 1904×425 = 0x18B060 < 0x280000 fits. Decisive test of the cause;
 * V-only = vertically squished (aspect tuned after). Turn ON together with the x5-1x3 platform. */
volatile int b883_dsfit = 0;
/* B812 — OPTION 1: decimate-to-fit via the g_config SOURCE seed. Consumed by
 * cam_dump b4_hook (FUN_00510fb8 entry, r0 = source msg BEFORE the 0x1F0 memcpy):
 * +0x44/+0x114 hi16=2339 (window, under HeadTimer 2378) + +0x144/+0x164/+0x188
 * lo16=1080 (out AND compositor = OUTPUT, not window => kills the pink band).
 * EEKO recomputes the whole display chain from this seed coherently — unlike the
 * hivw engio raise, which B811 proved reverts (UP184=525). te2/H stay native. */
volatile int d2f_src = 0;
/* B814 — engio-hold counters for the develop CH0 window C0F38024 (see the
 * engio_write_hook block): seen = template-value commits sighted, subs = held. */
volatile uint32_t d2f_d38_seen = 0, d2f_d38_subs = 0;
/* B777 — set by the master-switch edge, consumed by the self-bounce in the
 * polling CBR (arming and its reconfigure are one operation, see there). */
static int fullset_bounce_pending = 0;
volatile int b904_bounce_req = 0;
volatile int b906_gate = 0;   /* B906: b881_state members as bits, read by cam_dump APPLIED line */   /* B904/905: bounce requests this x5 entry (cap 3), read by cam_dump BBOX */
/* B907 — te2 PRE-WRITE in X1 (counters read by cam_dump APPLIED line).
 * pw = clone passes done, pw_ok = (5,0) tail marker in place, pw_rest = restores on disarm. */
volatile int b907_pw = 0, b907_pw_ok = 0, b907_pw_rest = 0;
/* B910 — X1-1x3 native g_config capture (the geometry the camera really runs and that the
 * whole preview chain is coherent with). Captured in the X1 prep block, replayed as ONE set
 * by the seed in x5. Bilal rule: capture native, replay verbatim — never guess constants. */
static const uint32_t B910_OFS[10] = {0x040,0x044,0x114,0x144,0x150,0x15c,0x164,0x170,0x188,0x214};
static uint32_t b910_x1g[10] = {0};
volatile int b910_cap_ok = 0, b910_cap_15c = 0, b910_cap_164 = 0;
/* B914 — CHANGE-DRIVEN TRACE of the x5 entry. Every post-mortem dump so far has been taken with
 * lv=0, and the B913 run cannot be explained from it at all: armed, we wrote NOTHING before
 * phase 3 (`subs=0`, `te2clone=no`, buffer patch not applied) and the entry still ended with
 * `req=13/07` (transition never completes) and `ph=1` (engage therefore never ran), while the
 * unarmed baseline entered x5 cleanly (`req=07/07`). Something in the entry differs and no
 * single snapshot can show it - so record the sequence itself: one ring slot per CHANGE of
 * (ds, mi1, phase, REQ, APP, 6804), which is exactly the state machine we care about. */
#define B914_N 24
volatile uint32_t b914_w0[B914_N] = {0}, b914_w1[B914_N] = {0}, b914_w2[B914_N] = {0};
volatile int b914_n = 0;
/* B782 — how many convergence re-bounces the set needed (0 = first one landed). */
volatile int fullset_retries = 0;
/* BUILD 66 — LESRSZ V-ratio shrink (EEKO YUV resize = THE settable downscaler,
 * [[project_downscaler_FOUND_lesrsz_2026_06_09]]). Hook = builder FUN_0068b1f8 num/denom
 * substitute (cam_dump) -> 8-reg cluster + out-dims derived coherently. 0=off, 1=log-only
 * (PRE-ARMED default per [[feedback_always_prearm_and_warn]] — captures native ratios +
 * in-dims + call rate, patches NOTHING), 2=mild 0.9 HD (C0F11BCC), 3=mild 0.9 LV (C0F11ACC),
 * 4=mild both, 5=~2:1 both (261/513). Gated 1x3 X1. APPLY VIA ZOOM-BOUNCE X5->X1! */
volatile int lesrsz_arm = 1;
/* BUILD 77 (2026-07-02) — RSZ quad path activation. [[project_rsz_quad_path_reversed_2026_07_02]]
 * cam_dump b4 hook flips g_config payload word[1] 1->0 (enables the EEKO quad/scaler
 * path in 1x3 X1) + patches EEKO table 0x01E4C2BC V num/denom in the same reconfigure.
 * PRE-ARMED log-only per [[feedback_always_prearm_and_warn]]. */
volatile int rsz_arm = 1;
/* BUILD 80 (2026-07-03) — SSDEV record selector switch. [[project_rec4_capture_geom_photobuffer_2026_07_03]]
 * cam_dump sel_hook (FUN_00342df4 entry) substitutes the selector-struct field
 * param_2[1] (1->0) for the 1x3 develop-setup call -> Canon copies the WHOLE rec4
 * (scaler-enabled, w1=0) instead of rec1 (bypass) + sets margin idx 4 + allocates
 * the develop topology coherently. Tests whether the EARLY selector switch (vs the
 * late B78 payload flip) allocates the RSZ scaler buffers -> no freeze. Pure record
 * switch, NO manual dim edits yet (B81 adds read-win 2340 + out ~1170 if this holds).
 * 0 = OFF (passive recon, DEFAULT/safe), 1 = switch to rec4. [[feedback_always_prearm_and_warn]] */
volatile int sel_arm = 0;
/* BUILD 81 (2026-07-03) — rec4 read-window raise. [[project_b80_record_switch_verdict_2026_07_03]]
 * B80 proved rec4 (scaler) runs in 1x3 but crops (reads read-win 1280 of 2340 capture).
 * With rec4 ACTIVE (sel_arm=1), cam_dump b4 hook raises ONLY the read-window (+0x46 = V
 * read-height) on the rec4 payload -> develop reads MORE of the 2340 capture rows -> the
 * scaler downscales to rec4 out (~1080) -> FOV grows, crop shrinks, out stays <=1280
 * (scaler absorbs the raise = why raise+scaler works where raise on rec1-bypass froze).
 * MILD FIRST per user: 1=1600 (small), 2=1800, 3=2100, 4=2340 (full FOV). Gate rec4
 * payload (p[0]==4) + 1x3 X1. Needs sel_arm=1 first. [[feedback_always_prearm_and_warn]] */
volatile int rw_arm = 0;
/* BUILD 85 (2026-07-03) — DEBUG SUPERSTRUCTURE v1: SSLT live-probe. [[project_sslt_readextent_0x28_lever_2026_07_03]]
 * cam_dump sslt_hook (FUN_00344bd0 entry) patches the SSLT producer source struct
 * (r0=param_1 -> memcpy'd to 0x567c8) BEFORE it reaches the develop pipeline:
 *   +0x28 = READ-EXTENT (X1 native=0 = reads only top-window 1280 = CROP; X5=2436 full).
 *   +0x1c = V-OUT.  Setting +0x28=full + +0x1c=decimated -> SSLT reads full FOV + decimates.
 * Live probe = test the +0x28 uncrop lever + variants WITHOUT a build per hypothesis.
 * Reboot resets to 0 (menu non-persistent, user 2026-07-03). Gate 1x3 X1. */
volatile int sslt_re_arm  = 0;   /* 0=off, 1=2436, 2=2340, 3=2436(full sensor) — read-extent +0x28 */
volatile int sslt_out_v   = 0;   /* 0=native, else write +0x1c V-out (e.g. 1170) */
/* BUILD 86 (2026-07-03) — GENERIC PER-FRAME POKER (debug superstructure v2). B85 proved
 * source-patch of +0x1c holds but +0x28 is recomputed downstream. A per-frame direct poke
 * to the DEST struct beats the recompute -> lets us bisect ANY field live, no build per
 * hypothesis. base 0=SSLT 0x567c8, 1=g_config 0x01E81A80. off/val settable. Gate 1x3 X1.
 * Auto-revert on disarm (native captured on first poke). Reboot resets. */
/* BUILD 89 (2026-07-03) — 2:1 sensor bin proof. [[project_b86_88_develop_ruled_out_2026_07_03]]
 * Crop lokalizován: 1x3 C0F08030=3514 vs Hiv okno 1317. 2:1 bin C0F08030→1757 + flags → FOV
 * se vejde do okna = uncrop. ⚠️ RECORD-DESTRUCTIVE (raw taky binován) = PROOF only. Gate 1x3 X1. */
volatile int bin_arm   = 0;   /* 0=off, 1=2:1 sensor bin (record-destructive proof) */
/* B820 — complete sensor-bin decimate-to-fit set. Workflow wgnp88q7q: the C0F08 2:1 bin is
 * the ONLY decimator upstream of the Hiv crop; encoder Ghidra-proven, FOV-recovery needs-camera.
 * B89 froze because it set only the 3 producer regs and left the 5 consumers native. This arm
 * sets the WHOLE set: producer (bin) + all consumers to a common V_bin, Hiv UNCHANGED (no raise).
 * Levels pick V_bin: 1=1189 (active 2378/2), 2=1170 (decoder 2340/2), 3=1280 (max fit). The two
 * V_bin values bracket the decoder-halves-vs-active-halves unknown. cam_dump reads bin_set_v. */
volatile int bin_set_arm = 0;   /* 0=off, else = V_bin rows (all consumers + bin producer) */
/* B823 — experimental 1x3-in-X5. DIGIC5 crop presets (EOSM/Bilal) run in NATIVE x5 where the
 * scaler is active; our 1x3 has always been x1 (scaler bypass = why the squeeze never worked).
 * CENTER_Z proves x5-native + ADTG override works on 5D3. This forces 1x3 into native x5 and
 * lets the 1x3 cmos_hook (full-width) fire there, then we observe mi1/te2/lrat/geom in the dump
 * to see if the scaler activates. Minimal: X5 entry + full-width readout, NO squeeze tuning yet. */
volatile int x5_1x3_arm = 0;   /* 0=off, 1=force 1x3 into native X5 */
/* B843 — single combined menu switch; mirrored onto (x5_1x3_arm, x5_cmos_variant) in the
 * polling CBR so all existing edge blocks (engage bounce, sweep bounce, converge, keeper)
 * keep working unchanged. 0=OFF, 1=native-clean x5 (arm1/var0), 2=width 1904 (arm3/var9). */
volatile int x5_combo = 0;

/* B851 — scaler HOLD (EOSM Bilal mechanism port). Bilal keeps the LV scaler alive by
 * re-forcing C0F11ACC (YUV_LV_S_V) every idle frame via EngDrvOutLV, so EEKO/Canon can't
 * revert it. 5D3 native x5 = 0x0020002d (Vnum=32<<16|Vden=45, = lrat 45/32 magnify). Test
 * whether a per-tick reassert holds against the 5D3 EEKO clobber (@62-160Hz) that a one-shot
 * MMIO write lost to (deadlist B90). Values are 5D3-derived (NOT Bilal's 0x0105xxxx EOSM scale). */
volatile int      scaler_hold = 0;        /* 0=off 1=native(test) 2=V÷2 squeeze 3=V÷3 squeeze */
volatile uint32_t scaler_hold_cnt = 0;    /* how many times we reasserted (BBOX) */
volatile uint32_t scaler_hold_val = 0;    /* last value written (BBOX) */

/* B852 — te2 X5 entry V-squeeze at the SOURCE (0x01E4DBD4 +0x50/+0x54). B851 proved a direct
 * C0F11ACC force HOLDS vs EEKO (scnt=1284) but BREAKS topology (Canon sees te2 dbd4 45/32 vs
 * our ACC mismatch → flips to X1 bypass, lrat=1/1, scaler ignores value = "nothing changes").
 * Fix per spec §3: seed the SOURCE te2 V-ratio → EEKO programs a CONSISTENT C0F11ACC from it →
 * x5 topology (dbd4, mi=5) STAYS. Written in b4_hook before the 0x1F0 memcpy (B101 path proven
 * to reach EEKO). All prior seeds hit the X1 entry (0x01E4C2C4) = dead; this is the X5 entry,
 * the untested decisive lever. Handled in cam_dump b4_hook; this is just the menu var. */
volatile int te2x5_arm = 0;   /* 0=off 1=log 2=V 45/64 mild 3=V 45/96 strong */

/* B856 — Preview_H HOLD (Bilal's REAL desqueeze lever). Bilal crop_rec.c: desqueeze = Preview_H
 * = "how much width to PROCESS" (2868 >> display 1920), NOT scaler ratio. On 5D3 Preview_H lives
 * in C0F1A00C / C0F11394 / C0F11B9C (resize INPUT dims = (V<<16)|(H-1)). Native x5 = 0x02FF047F
 * (V=767, H=1151). Widen the H component → process more horizontal data → desqueeze. Held per-frame
 * (B851 proved a per-tick reassert beats the EEKO clobber). This is the main lever; te2 V→ACC
 * (B854) is a secondary one. Values are 5D3-native H (0x47f) scaled — derived, not Bilal's EOSM. */
volatile int      prevh_hold = 0;      /* 0=off 1=native(test) 2=H×1.5 3=H×2 4=H×3 */
volatile uint32_t prevh_cnt = 0, prevh_val = 0;

/* B857 — COMPLETE coherent preview/compositor SET (Bilal CheckPreviewRegsValuesAndForce port).
 * The whole day (B833-856) proved single levers all fail on 5D3 x5 (ACC no-effect, Preview_H
 * hangs, col-bin kills scaler, direct force flips topology). 5D3 needs the FULL set at once,
 * per-frame forced, exactly like Bilal. Formula table (5D3-verified, project_bilal_check_preview_formula):
 * 19 active regs derived from Preview_V (V) + Preview_H (H), H4=H/4. Held per-frame (B851 proved
 * the reassert beats EEKO). Preview_V = x5 native 767; Preview_H = native 1151 × desqueeze factor.
 * NOT Bilal's EOSM values — these are 5D3 native dims scaled by the formula. */
volatile int      fullpv_arm = 0;      /* 0=off 1=1.5x 2=2x 3=3x (Preview_H factor) */
volatile uint32_t fullpv_cnt = 0;

static void apply_full_preview_set(uint32_t V, uint32_t H)
{
    extern void EngDrvOutLV(uint32_t reg, uint32_t value);
    uint32_t H4 = H >> 2;
    /* main compositor 3B0xx */
    EngDrvOutLV(0xC0F3B054, ((V+0x6)<<16) + H + 0x07);
    EngDrvOutLV(0xC0F3B070, ((V+0x6)<<16) + H + 0x57);
    EngDrvOutLV(0xC0F3B074, ( V     <<16) + H + 0x57);
    EngDrvOutLV(0xC0F3B0DC, ( V     <<16) + H + 0x4f);
    /* mid compositor 3A0xx */
    EngDrvOutLV(0xC0F3A04C, ((V+0x6)<<16) + H4 + 0x05);
    EngDrvOutLV(0xC0F3A0A0, ((V+0xa)<<16) + H + 0x0b);
    EngDrvOutLV(0xC0F3A0B0, ((V+0xa)<<16) + H + 0x08);
    /* preview chain 38xxx */
    EngDrvOutLV(0xC0F38070, ((V+0x9)<<16) + H4 + 0x05);
    EngDrvOutLV(0xC0F38078, ((H4+0x6)<<16) + 0x01);
    EngDrvOutLV(0xC0F3807C, (H4+0x05)<<16);
    EngDrvOutLV(0xC0F38080, ((V+0x7)<<16) + 0x02);
    EngDrvOutLV(0xC0F38084, (H4+0x07)<<16);
    EngDrvOutLV(0xC0F38094, (V+0xa)<<16);
    EngDrvOutLV(0xC0F380A0, (H4+0x07)<<16);
    EngDrvOutLV(0xC0F380A4, (H4+0x07)<<16);
    /* YUV path 42xxx (42014 also overwritten by Canon per-frame — hold catches it) */
    EngDrvOutLV(0xC0F42014, ((V+0x9)<<16) + H4 + 0x05);
    EngDrvOutLV(0xC0F4204C, ((V+0x9)<<16) + H4 + 0x05);
    EngDrvOutLV(0xC0F42194, H4 + 0x05);
    /* resize finalize + preview Y/R */
    EngDrvOutLV(0xC0F1A00C, (V<<16) + H - 0x01);
    EngDrvOutLV(0xC0F383DC, ((V+0x1c)<<16) + H4 + 0x48);
}

/* B860 — capture Canon's OWN coherent x1-1x3 preview set and replay it in x5 (fullpv_arm==5).
 * B857/859 formula values (x5 V=767 base) were wrong for a 1x3 readout; Bilal's Preview values
 * are per-preset constants matched to his readout — ours = Canon's own x1-1x3 derivation,
 * coherent with the verbatim readout block by construction. */
static const uint32_t fullpv_regs[20] = {
    0xC0F3B054, 0xC0F3B070, 0xC0F3B074, 0xC0F3B0DC,
    0xC0F3A04C, 0xC0F3A0A0, 0xC0F3A0B0,
    0xC0F38070, 0xC0F38078, 0xC0F3807C, 0xC0F38080,
    0xC0F38084, 0xC0F38094, 0xC0F380A0, 0xC0F380A4,
    0xC0F42014, 0xC0F4204C, 0xC0F42194,
    0xC0F1A00C, 0xC0F383DC,
};
volatile uint32_t fullpv_nat[20] = {0};
volatile int fullpv_nat_ok = 0;   /* capture passes in x1-1x3 */

/* B862 — g_config SOURCE seed (the EEKO-half consumer fix). B861 taught: 42xxx/38xxx (ICU
 * side) hold our values, but 3B0xx/1A00C/11394 are re-derived by EEKO from g_config
 * @0x01E81A80 at 62-160Hz — racing them with EngDrvOut = oscillating geometry = hard freeze.
 * Per the measured X1↔X5 template (project_gconfig_x1_x5_resize_template): inH lives at
 * +0x40 hi16 / +0x150 / +0x15c / +0x170 (X1-1x3: 1904, x5: 1152), read-window V at +0x44
 * hi16 (1280/784); EEKO FUN_01e14acc derives 11394/1A00C from +0x15c/+0x164. Seed the H
 * family to 1904 in RAM (per-tick, cheap) → every EEKO recompute derives the whole
 * consumer half from OUR dims, coherently. g1 gate/idx/buffers stay x5 (resize ON). */
volatile int      gcfg_h_seed = 0;
volatile uint32_t gcfg_seed_cnt = 0;

/* B865 — SINGLE-ITEM sequential master (user ask 2026-08-18: one menu item). B864 taught:
 * the verbatim readout override and the g_config-seed bounce FIGHT when engaged together
 * (bounce ends in ds=10, EEKO reconfigure reads g_config before/without our seed → 11394
 * stays 1151 vs readout 1904 = freeze), while each half is individually proven (readout:
 * B860(b) holds + topology survives; seed: B863 EEKO derives SIZE from it via bounce).
 * So: PHASE them. A = settle clean x5, arm the seed (its edge fires the proven B863
 * bounce), VERIFY EEKO actually derived SIZE from it (shamem 11394 lo16 == seeded H-1);
 * only then B = arm the verbatim readout (its edge fires the proven engage bounce) — at
 * that point EEKO's own g_config copy already holds our dims, and the per-tick RAM seed
 * (relaxed to keep writing during phase>=B transitions — RAM, no MMIO race) narrows the
 * rebuild→memcpy window. Timeout = stay in A, never escalate on an unverified seed. */
/* B866 — order flipped vs B865 (test 2026-08-18): seed-first at 1904 over clean x5 stalled
 * the path exactly as the B856/B858 underrun class predicts (consumer asks 1904, sensor
 * delivers 1152; final BBOX lv=0 req=13/07, GSEED cnt=1, ph stuck 1, image = clean native
 * x5 in all 12 dumps). Evidence-backed order is READOUT FIRST: B860(b) proved the verbatim
 * 1904 readout engages and HOLDS with topology+scaler intact (consumer 1151 < data 1904 =
 * frozen preview but alive, no underrun), and B863 proved a later seed bounce from a
 * settled state is read by EEKO. B864's crash came from firing both edges in the same
 * tick (double bounce race) — phasing them apart is the whole point of this machine. */
volatile int anamorf_master = 0;   /* menu: 0=OFF 1=x5 cisty 2=readout 1904 3=FULL readout->seed 4=diag 576 */
/* B869 — user ask: individual ON/OFF menu items instead of one packed multi-value item
 * (scrolling a packed item lands on intermediate values). The four switches below are
 * mutually exclusive (turning one ON clears the others) and just drive anamorf_master;
 * the debounce + phase machine underneath stay unchanged. */
volatile int anamorf_sw_clean   = 0;
volatile int anamorf_sw_readout = 0;
volatile int anamorf_sw_full    = 0;
volatile int anamorf_sw_diag    = 0;
volatile int anamorf_active = -1;  /* B868 — value actually COMMITTED by the machine. ML menu applies
                                    * .priv on every left/right press, so scrolling 0->3 fires 1 and 2
                                    * too (B867 test: hist=1,1,2,9 + ds=10 hybrid = green, three
                                    * engages back-to-back). The machine only commits a value after
                                    * it rested unchanged ~1.5s — scroll-through values never engage. */
volatile int anamorf_phase  = 0;   /* BBOX ph: 0=idle 1=wait-x5(diag) 2=readout-settling 3=seed-armed 4=VERIFIED-OK 9=timeout */
volatile int anamorf_phmax  = 0;   /* highest phase reached since boot (survives master toggles) */
volatile uint32_t anamorf_hist = 0; /* last 8 phase transitions, nibble-packed (newest = low nibble) */

/* B838 — CMOS/ADTG bus visibility (green-flip forensics). The OK↔green state flip has ZERO
 * delta in every captured MMIO register (dumps 004/007/014_R identical) → the moving part
 * lives on the CMOS/ADTG serial bus, which no dump captured until now. cmos_hook/adtg_hook
 * see every Canon write there — record the NATIVE traffic (Canon's intent, pre-override)
 * for the color-relevant regs + our overrides, weak-read by cam_dump into BBOX. */
volatile uint32_t x5dbg_cmos_nat[10] = {0};   /* native CMOS reg values seen in ds=5 */
volatile uint32_t x5dbg_cmos_our[10] = {0};   /* our override per reg (0xFFFF = untouched) */
volatile int      x5dbg_cmos_cnt = 0;         /* cmos_hook passes in ds=5 */
volatile uint32_t x5dbg_adtg_800c = 0xDEAD;   /* vertical binning factor */
volatile uint32_t x5dbg_adtg_8882 = 0xDEAD, x5dbg_adtg_8884 = 0xDEAD;  /* per-channel gains */
volatile uint32_t x5dbg_adtg_8886 = 0xDEAD, x5dbg_adtg_8888 = 0xDEAD;
volatile uint32_t x5dbg_adtg_blkz = 0xDEAD, x5dbg_adtg_blknz = 0xDEAD; /* shutter blanking */
volatile uint32_t x5dbg_adtg_8183 = 0xDEAD, x5dbg_adtg_8184 = 0xDEAD;  /* B845 horizontal column-bin */
volatile int      x5dbg_hbin_ds = -1;   /* B846 — lv_dispsize when 8183/8184 last seen */
volatile int      x5dbg_adtg_cnt = 0;         /* adtg_hook passes in ds=5 */
/* B824 — sweepable x5 cmos readout variant for 1x3 (see cmos_hook CROP_PRESET_1x3). x1 values
 * garble in x5; 0=CENTER_Z clean baseline, 1-4 widen toward full-width tall anamorphic. */
volatile int x5_cmos_variant = 0;
/* BUILD 90 (2026-07-03) — EEKO LV-S vertical SQUEEZE via SOURCE table (not MMIO = no clobber).
 * [[project_coherent_set_spec_2026_07_03]] + [[project_eeko_c0f3a_c0f11acc_sources_2026_07_03]].
 * C0F11ACC (YUV_LV_S_V) is built by EEKO FUN_00017186 from the per-mode table 0x01E4C52C,
 * active entry in 1x3 X1 = idx1/sub4 @ 0x01E4CD54 (dump-verified, mi1=1 mi2=4). Native
 * te[0x50]/te[0x54] = 1/1 = bypass (ACC=0, live-verified). Vertical scale = te[0x50]/te[0x54]
 * (FUN_00005c90: out_V = in_V * te[0x50]/te[0x54]). Shrink when te[0x50]<te[0x54]. Derived
 * 2:1 target (fits full FOV ~2378 under YUV wall 1280, matches B62/B89 2:1) = te[0x50]=16,
 * te[0x54]=32 -> ACC=0x00100020, AC8=0(shrink). PREVIEW-ONLY (doesn't touch raw). Source-table
 * write = EEKO recompute READS our ratio (vs lesrsz_arm MMIO poke = EEKO clobber). B77 precedent:
 * ARM write to sibling tbl 0x01E4C284 reached EEKO. Gate 1x3 X1. Reboot resets. */
volatile int eeko_sq_arm = 0; /* 0=off/restore, 1=log-only, 2=2:1 shrink, 3=mild 1.5:1 */
volatile int poke_arm  = 0;   /* 0=off, 1=poke per-tick */
volatile int poke_base = 0;   /* 0=SSLT 0x567c8, 1=g_config 0x01E81A80 */
volatile int poke_off  = 0x28;/* byte offset into base */
volatile int poke_val  = 2436;/* value to write */
/* BUILD 69 — FULL-SET override engine (Bilal parametric method). The visible 1x3 crop = coherent
 * ~18-reg output-window set; single-reg pokes desync. Engine rides Canon engio (FUN_00290c80),
 * self-calibrates (no hardcode), mirror-guard, gate 1x3 X1. 0=off, 1=calibrate (capture natives +
 * derive master/offsets, write nothing — PRE-ARMED), 2=re-assert verbatim (proof: whole-set
 * interception holds), 3=re-assert parametric (proof: offset model reproduces natives). COHERENCE
 * PROOF = arm 2/3 keep preview NORMAL (no freeze/tear). Then B70 moves ov_target_v. [[project_bilal_parametric_method_2026_06_09]] */
volatile int ov_arm = 1;
volatile int ov_target_v = 0;   /* <=0 => parametric uses captured native master (no-op proof) */
volatile int ov_shift = 300;    /* BUILD 70 arm=4: develop source-window down-shift rows (band-select) */
/* BUILD 64 — TIER1 Priority A: shift develop SOURCE window down by N rows (C0F383D0/D4/DC).
 * Buffer-safe (no size change). 0=off (just logs native Y-start/end). >0 = shift visible band DOWN.
 * Reveals if full FOV is in develop + if C0F38 source window is the crop & holds vs EEKO. Gated 1x3 X1. */
volatile int win_yoff = 0;
volatile uint32_t v260_writes = 0;
volatile uint8_t  v260_installed = 0;
volatile uint32_t v260_install_calls = 0;
volatile uint32_t v260_orig_word = 0;
volatile uint32_t v260_orig_check = 0;   /* diag: what MEM read at install time */
volatile uint32_t v260_build_tag  = 0x26052828;  /* 2026-05-28 build #2 (post byte-order fix) */

/* forward decl: crop_preset is defined later in this file (line ~1406) */
enum crop_preset;
extern enum crop_preset crop_preset;

/* Hook template — assembled offline (see /tmp/v260_hook.S, 148 bytes).
 * Placeholders 0xABABCDEF (movw #0xCDEF / movt #0xABAB) runtime-patched. */
static const uint8_t v260_hook_template[148] = {
    0x1f,0xb5,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x13,0x68,
    0x01,0x2b,0x40,0xf0,0x38,0x80,0x4c,0xf6,0xef,0x52,0xca,0xf6,
    0xab,0x32,0x13,0x68,0x01,0x2b,0x40,0xf0,0x30,0x80,0x4c,0xf6,
    0xef,0x52,0xca,0xf6,0xab,0x32,0x13,0x68,0x01,0x2b,0x40,0xf0,
    0x28,0x80,0x4c,0xf6,0xef,0x52,0xca,0xf6,0xab,0x32,0x14,0x68,
    0x40,0xf2,0x00,0x42,0x94,0x42,0xc0,0xf0,0x1e,0x80,0x40,0xf6,
    0x60,0x12,0x94,0x42,0x00,0xf2,0x19,0x80,0x4c,0xf6,0x5c,0x52,
    0xc0,0xf2,0xe4,0x12,0x14,0x60,0x41,0xf6,0x94,0x42,0xc0,0xf2,
    0xe8,0x12,0x14,0x60,0x41,0xf6,0xa0,0x42,0xc0,0xf2,0xe8,0x12,
    0x14,0x60,0x00,0xbf,0x00,0xbf,0x4c,0xf6,0xef,0x52,0xca,0xf6,
    0xab,0x32,0x13,0x68,0x03,0xf1,0x01,0x03,0x13,0x60,0xbd,0xe8,
    0x1f,0x40,0xf0,0xb5,0x40,0xf2,0x90,0x35,0xc0,0xf2,0xe8,0x15,
    0xff,0xf8,0x00,0xf0,
};

void v260_install(void)
{
    if (v260_installed) return;
    v260_install_calls++;

    /* Sanity: fn_153e6 entry MUST match expected push+ldr signature.
     * push {r4,r5,r6,r7,lr} = 0xB5F0, ldr r5,[pc,#0x19c] T1: imm8=0x67 → 16-bit = 0x4D67.
     * MEM(0x01E153E6) little-endian = 0x4D67_B5F0. (Empirically confirmed via V_OV_V260
     * check field pt0001_*; previous 0x674DB5F0 expectation was byte-swap error.) */
    uint32_t expected_orig = 0x4D67B5F0;
    uint32_t current = MEM(V260_PATCH_TGT);
    v260_orig_check = current;  /* diag for V_OV_V260 */
    if (current != expected_orig) return;

    uint8_t *hook = (uint8_t *)V260_HOOK_ADDR;
    for (uint32_t i = 0; i < sizeof(v260_hook_template); i++)
        hook[i] = v260_hook_template[i];

    v228_patch_pair(hook, 0x02, /*r2*/ 2, (uint32_t)&v260_mode);
    v228_patch_pair(hook, 0x12, /*r2*/ 2, (uint32_t)&lv_dispsize);
    v228_patch_pair(hook, 0x22, /*r2*/ 2, (uint32_t)&crop_preset);
    v228_patch_pair(hook, 0x32, /*r2*/ 2, (uint32_t)&v260_v_target);
    v228_patch_pair(hook, 0x72, /*r2*/ 2, (uint32_t)&v260_writes);

    /* FIX 2026-06-01 (Phase 2 writes=0 root cause): the asm template bakes
     * `cmp r3,#1` for the crop_preset gate @ +0x2c, but CROP_PRESET_1x3 = 17
     * (enum), NOT 1 → gate never opened in 1x3 (crop_preset==17 at runtime,
     * confirmed: crop_preset=CROP_PRESET_MENU @3790, all other gates use the
     * symbol). NOTE literal 17 — enum body is defined later (@1384) so the
     * symbol CROP_PRESET_1x3 is not visible here; keep in sync if enum reorders. */
    hook[0x2c] = 17;  /* = CROP_PRESET_1x3 */

    /* Patch trailing B.W to continue at fn_153e6+4 (post-displaced push+ldr) */
    uint32_t back = v228_encode_b_w(V260_HOOK_ADDR + 0x90, V260_BACK_TARGET);
    *(volatile uint32_t *)(hook + 0x90) = back;

    /* Backup orig word, then patch entry B.W → hook */
    v260_orig_word = MEM(V260_PATCH_TGT);
    uint32_t branch = v228_encode_b_w(V260_PATCH_TGT, V260_HOOK_ADDR);
    MEM(V260_PATCH_TGT) = branch;

    sync_caches();
    v260_installed = 1;
}

/* v200/v201 — Preview_V/H stretch sliders (per-cent of Bilal native).
 * V native = 0x0309 (777). H native = 0x0488 (1160).
 * 100 = native (baseline). >100 = stretch. Recomputes V_eff/H_eff/H4
 * for all active Bilal groups in zoom5 polling. */
/* v232 (2026-05-11): bilal_h_stretch non-static — sharable with cam_dump
 * for synchronized Bilal ICU + EEKO RAM coherent override. */
CONFIG_INT("crop.bilal_h_stretch", bilal_h_stretch, 100);
static CONFIG_INT("crop.bilal_v_stretch", bilal_v_stretch, 100);
/* v201 — generic offset pad sliders for the +N constants in Bilal formula.
 * v_pad added to all (V+x) constants (+6, +9, +a, +7). h_pad added to all
 * H/H4 trailing constants (+57, +4f, +07, +05, +06). Default 0 = unchanged. */
static CONFIG_INT("crop.bilal_v_pad", bilal_v_pad, 0);
static CONFIG_INT("crop.bilal_h_pad", bilal_h_pad, 0);
volatile uint32_t v175_shadow_base   = 0x01700000;  /* known from v173/v174 */
volatile unsigned int v175_writes    = 0;  /* total ICU write count */
volatile unsigned int v175_skips     = 0;  /* gate-rejected attempts */
static CONFIG_INT("crop.shutter_range", shutter_range, 0);
static CONFIG_INT("crop.ratios", ratios, 1);
static CONFIG_INT("crop.x3crop", x3crop, 0);
static CONFIG_INT("crop.zoomaid", zoomaid, 0);
static CONFIG_INT("crop.set_25fps", set_25fps, 0);
static CONFIG_INT("crop.framestop", framestop, 0);
static CONFIG_INT("crop.frameburst", frameburst, 0);
static CONFIG_INT("crop.isoaverage", isoaverage, 0);
static CONFIG_INT("crop.isoclimb", isoclimb, 0);
static CONFIG_INT("crop.presets", presets, 0);

CONFIG_INT("crop.isoauto", isoauto, 0); /* to be read in mlv_lite.c */
CONFIG_INT("crop.bitdepth", bitdepth, 4); /* non static or it can´t be read in mlv_lite.c. See definitions bottom of raw.h */
#define OUTPUT_8BIT (bitdepth == 1)
#define OUTPUT_9BIT (bitdepth == 2)
#define OUTPUT_10BIT (bitdepth == 3)
#define OUTPUT_12BIT (bitdepth == 4)

enum crop_preset {
    CROP_PRESET_OFF = 0,
    CROP_PRESET_3X,
    CROP_PRESET_33K,
    CROP_PRESET_3X_TALL,
    CROP_PRESET_3K,
    CROP_PRESET_4K_HFPS,
    CROP_PRESET_UHD,
    CROP_PRESET_FULLRES_LV,
    CROP_PRESET_3x3_1X,
    CROP_PRESET_3x3_1X_45p,
    CROP_PRESET_3x3_1X_48p,
    CROP_PRESET_3x3_1X_50p,
    CROP_PRESET_3x3_1X_60p,
    CROP_PRESET_3x1,
    CROP_PRESET_40_FPS,
    CROP_PRESET_CENTER_Z,
    CROP_PRESET_mv1080_mv720p,
    CROP_PRESET_1x3,
    CROP_PRESET_anamorph_fullres,
    NUM_CROP_PRESETS
};

extern int is_more_hacks_selected();
extern int AeWbTask_Disabled();

/* presets are not enabled right away (we need to go to play mode and back)
 * so we keep two variables: what's selected in menu and what's actually used.
 * note: the menu choices are camera-dependent */
enum crop_preset crop_preset = 0;   /* non-static: v260 hook addr-takes for gate */

/* must be assigned in crop_rec_init */
static enum crop_preset * crop_presets = 0;

/* current menu selection (*/
#define CROP_PRESET_MENU crop_presets[crop_preset_index]

/* menu choices for 5D3 */
static enum crop_preset crop_presets_5d3[] = {
    CROP_PRESET_OFF,
    CROP_PRESET_1x3,
    CROP_PRESET_3K,
    CROP_PRESET_33K,
    CROP_PRESET_3X,
    CROP_PRESET_CENTER_Z,
    CROP_PRESET_3x3_1X_45p,
    CROP_PRESET_3x3_1X_48p,
    CROP_PRESET_3x3_1X_50p,
    CROP_PRESET_3x3_1X_60p,
    CROP_PRESET_UHD,
    CROP_PRESET_4K_HFPS,
    CROP_PRESET_FULLRES_LV,
    CROP_PRESET_anamorph_fullres,
    CROP_PRESET_mv1080_mv720p,
    //CROP_PRESET_3X_TALL,
    //CROP_PRESET_1x3,
    //CROP_PRESET_3x1,
    //CROP_PRESET_40_FPS,
};

static const char * crop_choices_5d3[] = {
    "OFF",
    "anamorphic",
    "3K 1:1",
    "3.3K 1:1 x5",
    "1920 1:1",
    "3.5K 1:1 centered x5",
    "1080p 45fps",
    "1050p 48fps",
    "1920 50fps",
    "1920 60fps",
    "UHD 1:1",
    "4K 1:1 half-fps",
    "Full-res LiveView",
    "anamorphic fullres",
    "mv1080p 40fps",
    //"1920 1:1 tall",
    //"1x3 binning",
    //"3x1 binning",      /* doesn't work well */
    //"40 fps",
};

static const char crop_choices_help_5d3[] =
"Change 1080p and 720p movie modes into crop modes (select one)";

static const char crop_choices_help2_5d3[] =
"\n"
"1x3 binning anamorphic\n"
"1:1 3K crop (3072x1920 @ 24p, square raw pixels, preview broken)\n"
"1:1 3.3K crop (3264x1836 @ 24p, x5 cropped realtime preview)\n"
"1:1 sensor readout (square raw pixels, 3x crop, good preview in 1080p)\n"
"1:1 readout in x5 zoom mode (centered raw, high res, cropped preview)\n"
"1920x1080 @ 45p, 3x3 binning (50/60 FPS in Canon menu)\n"
"1920x1050 @ 48p, 3x3 binning (50/60 FPS in Canon menu)\n"
"1920x960 @ 50p, 3x3 binning (50/60 FPS in Canon menu)\n"
"1920x804 @ 60p, 3x3 binning (50/60 FPS in Canon menu)\n"
"1:1 4K UHD crop (3840x1600 @ 24p, square raw pixels, preview broken)\n"
"1:1 4K crop (4096x3072 @ 12.5 fps, half frame rate, preview broken)\n"
"Full resolution LiveView (5796x3870 @ 7.4 fps, 5784x3864, preview broken)\n"
"anamorphic fullres 1920x3760 (extreme anamorphic)\n"
"mv1080 regular real time preview\n"
"1x3 binning: read all lines, bin every 3 columns (extreme anamorphic)\n"
"1:1 crop, higher vertical resolution (1920x1920 @ 24p, cropped preview)\n"
//"3x1 binning: bin every 3 lines, read all columns (extreme anamorphic)\n"
"FPS override test\n";

/* camera-specific parameters */
static uint32_t CMOS_WRITE      = 0;
static uint32_t MEM_CMOS_WRITE  = 0;
static uint32_t ADTG_WRITE      = 0;
static uint32_t MEM_ADTG_WRITE  = 0;
static uint32_t ENGIO_WRITE     = 0;
static uint32_t MEM_ENGIO_WRITE = 0;
/* v182: ENG_DRV_OUT (single-reg writes) hook — Bilal port for filtering Canon
 * main task's per-frame writes to mode-dep regs (e.g. C0F42014 chain).
 * 5D3 1.2.3 = 0xFF290C80 = AJ_EngDrvOut_1xVar_to_ShadowStruct. */
static uint32_t ENG_DRV_OUT     = 0;
volatile unsigned int v182_hits  = 0;  /* hook fire count */
volatile unsigned int v182_subst = 0;  /* writes substituted */

/* v191 — engio_write_hook batch substitution diagnostics.
 * Counts batches scanned, batches that contained any 3B054/070/074,
 * and individual register substitutions performed via the batch path.
 * Complements v182 (single _EngDrvOut path) — together they cover both
 * channels Canon uses to write 3B0xx. */
volatile unsigned int v191_batch_hits   = 0;  /* engio_write_hook fire count */
volatile unsigned int v191_batch_3b_seen = 0; /* batches containing 3B054/070/074 */
volatile unsigned int v191_batch_subst  = 0;  /* individual reg writes substituted */
volatile unsigned int v191_last_3b054   = 0;  /* last seen Canon value for 3B054 */
volatile unsigned int v191_last_3b070   = 0;
volatile unsigned int v191_last_3b074   = 0;

/* v170 zoom_lock — dual-strategy A+B passive diagnostic.
 *   A = EXIT hook on FUN_00180dec (PATH_SelectPathDriveMode classifier)
 *       @ 0xFF180EFC = ldmia sp!, {r4,r5,r6,pc}
 *       Modify regs[0] (return value = mode index 0..7).
 *   B = ENTRY hook on FUN_0033bbbc (GetPathDriveInfo lookup)
 *       @ 0xFF33BBBC = stmdb sp!, {r4-r6, lr}
 *       Modify regs[0] (input mode index) before lookup writes record ptr.
 *
 * zoom_lock menu choices:
 *   0 = OFF (no install)
 *   1 = diag (install A+B passive — counters only, no override)
 *   2 = A force x5  (force mode 0 -> 2)
 *   3 = A force x10 (force mode 0 -> 3)
 *   4 = B force x5  (force mode 0 -> 2 at lookup)
 *   5 = B force x10 (force mode 0 -> 3 at lookup)
 */
static uint32_t PATH_SELECT_RET     = 0;  /* FUN_00180dec EXIT addr */
static uint32_t MEM_PATH_SELECT_RET = 0;
static uint32_t GET_PATH_INFO       = 0;  /* FUN_0033bbbc ENTRY addr */
static uint32_t MEM_GET_PATH_INFO   = 0;
static int v170_A_patched = 0;
static int v170_B_patched = 0;
volatile unsigned int v170_A_hits        = 0;  /* A fires (pre-gate) */
volatile unsigned int v170_A_overrides   = 0;  /* A wrote regs[0] */
volatile unsigned int v170_A_last_canon  = 0;  /* most recent r0 from Canon */
volatile unsigned int v170_A_last_forced = 0;  /* most recent r0 we wrote */
volatile unsigned int v170_B_hits        = 0;  /* B fires (pre-gate) */
volatile unsigned int v170_B_overrides   = 0;  /* B wrote regs[0] */
volatile unsigned int v170_B_last_in     = 0;  /* most recent r0 from caller (mode) */
volatile unsigned int v170_B_last_outptr = 0;  /* most recent r1 (output param) */
volatile unsigned int v170_B_last_forced = 0;  /* most recent r0 we wrote */

/* from SENSOR_TIMING_TABLE (fps-engio.c) or FPS override submenu */
static int fps_main_clock = 0;
static int default_timerA[11]; /* 1080p  1080p  1080p   720p   720p   zoom   crop   crop   crop   crop   crop */
static int default_timerB[11]; /*   24p    25p    30p    50p    60p     x5    24p    25p    30p    50p    60p */
static int default_fps_1k[11] = { 23976, 25000, 29970, 50000, 59940, 29970, 23976, 25000, 29970, 50000, 59940 };

/* video modes */
/* note: zoom mode is identified by checking registers directly */

static int is_1080p()
{
    /* note: on 5D2 and 5D3 (maybe also 6D, not sure),
     * sensor configuration in photo mode is identical to 1080p.
     * other cameras may be different */
    return !is_movie_mode() || video_mode_resolution == 0;
}

static int is_720p()
{
    return is_movie_mode() && video_mode_resolution == 1;
}

extern volatile int x5_1x3_arm;
extern enum crop_preset crop_preset;
/* ===== B1037 — TYTEZ TRI HRADLA, JEDNA FUNKCE ====================================
 * B1036 zmenilo jen vnitrni switch v `reg_override_1x3()`, jenze x5 davka se k nemu
 * vubec nedostane: stoji pred ni JESTE DVE hradla, obe klicovana na `x5_1x3_arm`:
 *   · `is_supported_mode()` (ř. ~1972) — pro 1x3 vraci 1 jen kdyz `x5_1x3_arm`
 *   · `engio_vidmode_ok` (ř. ~4948) — x5 davku pro 1x3 pripousti jen kdyz `x5_1x3_arm >= 3`
 * (Komentar u B841 to rika doslova: „this gate was why nothing we returned from the x5
 *  branch could ever apply for the 1x3 preset".) Beh 21:32 to potvrdil: `ro566` u r5
 * zpravy a `ro=0/0` = override se ani nezavolal.
 * ⇒ Jedna funkce pro vsechna tri mista, at uz nemuze zustat jedno pozadu.
 * (Nesahame na `x5_1x3_arm` samotny — jeho zmena spousti vlastni bounce edge blok.) */
extern volatile int b1032_bnc;
extern volatile int b989_route;
static inline int b1037_x5ro(void)
{
    return (x5_1x3_arm >= 3) || (b1032_bnc && b989_route == 3);
}
static int is_supported_mode()
{
    if (!lv) return 0;
    
    /* no more crashes when selecing photo mode */
    if (!is_movie_mode() || CROP_PRESET_MENU == CROP_PRESET_OFF) return 0;

    /* B823 — 1x3-x5 experiment: when armed, treat 1x3 like CENTER_Z (x5-ready = return 1
     * unconditionally so the cmos_hook fires in the x5 zoom state, not only 1080p/720p). */
    if ((x5_1x3_arm || b1037_x5ro()) && crop_preset == CROP_PRESET_1x3) return 1;   /* B1037 */

    /* workaround getting below cams working with focus aid */
    static int last_hs_aid = 0;
    if (!get_halfshutter_pressed()) last_hs_aid = get_ms_clock();
    if (get_ms_clock() - last_hs_aid > 300 && get_halfshutter_pressed() && is_5D3 && !RECORDING && CROP_PRESET_MENU != CROP_PRESET_33K && (zoomaid == 0x1 || zoomaid == 0x2)) return 0;
    
    switch (crop_preset)
    {
            /* note: zoom check is also covered by check_cmos_vidmode */
            /* (we need to apply CMOS settings before PROP_LV_DISPSIZE fires) */
        case CROP_PRESET_CENTER_Z:
        case CROP_PRESET_33K:
            return 1;
            break;
            
        default:
            return is_1080p() || is_720p();
    }
}

static int32_t  target_yres = 0;
// static int32_t  delta_adtg0 = 0;
// static int32_t  delta_adtg1 = 0;
static int32_t  delta_head3 = 0;
static int32_t  delta_head4 = 0;
static int32_t  reg_713c = 0;
static int32_t  reg_7150 = 0;
static int32_t  reg_6014 = 0;
static int32_t  reg_6008 = 0;
static int32_t  reg_800c = 0;
static int32_t  reg_8000 = 0;
static int32_t  reg_8183 = 0;
static int32_t  reg_8184 = 0;
static int32_t  reg_timing1 = 0;
static int32_t  reg_timing2 = 0;
static int32_t  reg_timing3 = 0;
static int32_t  reg_timing4 = 0;
static int32_t  reg_timing5 = 0;
static int32_t  reg_timing6 = 0;
static int32_t  reg_6824 = 0;
static int32_t  reg_6800_height = 0;
static int32_t  reg_6800_width = 0;
static int32_t  reg_6804_height = 0;
static int32_t  reg_6804_width = 0;
static int32_t  reg_83d4 = 0;
static int32_t  reg_83dc = 0;
static int32_t  reg_8024 = 0;
static uint32_t cmos1_lo = 0, cmos1_hi = 0;
static uint32_t cmos0 = 0;
static uint32_t cmos1 = 0;
static uint32_t cmos2 = 0;
static uint32_t cmos3 = 0;
static uint32_t cmos4 = 0;
static uint32_t cmos5 = 0;
static uint32_t cmos6 = 0;
static uint32_t cmos7 = 0;
static uint32_t cmos8 = 0;
static uint32_t cmos9 = 0;
static int32_t  reg_skip_left = 0;
static int32_t  reg_skip_right = 0;
static int32_t  reg_skip_top = 0;
static int32_t  reg_skip_bottom = 0;
static int32_t  reg_bl = 0;
static int32_t  reg_gain = 0;
static int crop_patch = 0;
static int crop_patch2 = 0;
static int isopatch = 0;
static int isopatchoff = 1;
static int iso1 = 1;
static int row1 = 0;
static int row2 = 0;
static int row3 = 0;
static int row4 = 0;
static int row5 = 0;
static int row6 = 0;
static int isohigh = 0;
static int movcount = 0;
//static int preset1 = 1;
//static int preset2 = 1;
//static int preset3 = 1;

/* helper to allow indexing various properties of Canon's video modes */
static inline int get_video_mode_index()
{
    if (lv_dispsize > 1)
    {
        return 5;
    }
    
    if (!is_movie_mode())
    {
        /* FIXME: some cameras may use 50p or 60p */
        return 2;
    }
    
    if (video_mode_crop)
    {
        /* some cameras may have various crop modes, hopefully at most one per FPS */
        return
        (video_mode_fps == 24) ?  6 :
        (video_mode_fps == 25) ?  7 :
        (video_mode_fps == 30) ?  8 :
        (video_mode_fps == 50) ?  9 :
        /* (video_mode_fps == 60) */ 10 ;
    }
    
    /* regular video modes */
    return
    (video_mode_fps == 24) ?  0 :
    (video_mode_fps == 25) ?  1 :
    (video_mode_fps == 30) ?  2 :
    (video_mode_fps == 50) ?  3 :
    /* (video_mode_fps == 60) */ 4 ;
}

/* optical black area sizes */
/* not sure how to adjust them from registers, so... hardcode them here */
static inline void FAST calc_skip_offsets(int * p_skip_left, int * p_skip_right, int * p_skip_top, int * p_skip_bottom)
{
    /* start from LiveView values */
    int skip_left       = 146;
    int skip_right      = 2;
    int skip_top        = 28;
    int skip_bottom     = 0;
    
    switch (crop_preset)
    {
        case CROP_PRESET_FULLRES_LV:
            /* photo mode values */
            skip_left       = 138;
            skip_right      = 2;
            skip_top        = 60;   /* fixme: this is different, why? */
            break;
            
        case CROP_PRESET_3K:
        case CROP_PRESET_UHD:
        case CROP_PRESET_4K_HFPS:
            skip_right      = 0;    /* required for 3840 - tight fit */
            /* fall-through */
            
        case CROP_PRESET_3X_TALL:
            skip_top        = 30;
            break;
            
        case CROP_PRESET_1x3:
                skip_top        = 60;
            if (ratios == 0x1)
            {
                skip_left       = 206;
                skip_right      = 62;
                skip_top        = 60;
                skip_bottom     = 30;
            }
            if (ratios == 0x1 && set_25fps == 0x1)
            {
                skip_left       = 248;
                skip_right      = 110;
                skip_top        = 60;
                skip_bottom     = 42;
            }
            if (ratios == 0x2)
            {
                skip_left       = 206;
                skip_right      = 62;
                skip_top        = 60;
            }
            if (ratios == 0x2 && set_25fps == 0x1)
            {
                skip_left       = 248;
                skip_right      = 110;
                skip_top        = 60;
            }
            if (ratios == 0x3)
            {
                skip_left       = 426;
                skip_right      = 282;
                skip_top        = 60;
            }
            if (ratios == 0x3 && set_25fps == 0x1)
            {
                skip_left       = 512;
                skip_right      = 270;
                skip_top        = 60;
            }
            break;
            
        case CROP_PRESET_3X:
        case CROP_PRESET_anamorph_fullres:
            skip_top        = 60;
            break;
            
        case CROP_PRESET_3x3_1X:
        case CROP_PRESET_3x3_1X_50p:
        case CROP_PRESET_3x3_1X_60p:
        case CROP_PRESET_3x3_1X_48p:
        case CROP_PRESET_3x3_1X_45p:
            if (is_720p()) skip_top = 0;
            break;
    }
    
    if (p_skip_left)   *p_skip_left    = skip_left + reg_skip_left;
    if (p_skip_right)  *p_skip_right   = skip_right + reg_skip_right;
    if (p_skip_top)    *p_skip_top     = skip_top + reg_skip_top;
    if (p_skip_bottom) *p_skip_bottom  = skip_bottom + reg_skip_bottom;
}

/* to be in sync with 0xC0F06800 */
static int get_top_bar_adjustment()
{
    switch (crop_preset)
    {
        case CROP_PRESET_FULLRES_LV:
            return 0;                   /* 0x10018: photo mode value, unchanged */
        case CROP_PRESET_3x3_1X:
        case CROP_PRESET_3x3_1X_50p:
        case CROP_PRESET_3x3_1X_60p:
        case CROP_PRESET_3x3_1X_48p:
        case CROP_PRESET_3x3_1X_45p:
            if (is_720p()) return 28;   /* 0x1D0017 from 0x10017 */
            /* fall through */
        default:
            return 30;                  /* 0x1F0017 from 0x10017 */
    }
}

/* Vertical resolution from current unmodified video mode */
/* (active area only, as seen by mlv_lite) */
static inline int get_default_yres()
{
    return
    (video_mode_fps <= 30) ? 1290 : 672;
}

/* skip_top from unmodified video mode (raw.c, LiveView skip offsets) */
static inline int get_default_skip_top()
{
    return
    (video_mode_fps <= 30) ? 28 : 20;
}

/* max resolution for each video mode (trial and error) */
/* it's usually possible to push the numbers a few pixels further,
 * at the risk of corrupted frames */
static int max_resolutions[NUM_CROP_PRESETS][6] = {
    /*   24p   25p   30p   50p   60p   x5 */
    [CROP_PRESET_3X_TALL]       = { 1920, 1728, 1536,  960,  800, 1320 },
    [CROP_PRESET_3x3_1X]        = { 1290, 1290, 1290,  960,  800, 1320 },
    [CROP_PRESET_3x3_1X_50p]    = { 1290, 1290, 1290,  960,  960, 1320 },
    [CROP_PRESET_3x3_1X_60p]    = { 1290, 1290, 1290,  800,  800, 1320 },
    [CROP_PRESET_3x3_1X_48p]    = { 1290, 1290, 1290, 1040, 1040, 1320 },
    [CROP_PRESET_3x3_1X_45p]    = { 1290, 1290, 1290, 1080, 1080, 1320 },
    [CROP_PRESET_3K]            = { 1920, 1728, 1504,  760,  680, 1320 },
    [CROP_PRESET_UHD]           = { 1536, 1472, 1120,  640,  540, 1320 },
    [CROP_PRESET_4K_HFPS]       = { 3072, 3072, 2500, 1440, 1200, 1320 },
    [CROP_PRESET_FULLRES_LV]    = { 3870, 3870, 3870, 3870, 3870, 1320 },
};

/* 5D3 vertical resolution increments over default configuration */
/* note that first scanline may be moved down by 30 px (see reg_override_top_bar) */
static inline int FAST calc_yres_delta()
{
    int desired_yres = (target_yres) ? target_yres
    : max_resolutions[crop_preset][get_video_mode_index()];
    
    if (desired_yres)
    {
        /* user override */
        int skip_top;
        calc_skip_offsets(0, 0, &skip_top, 0);
        int default_yres = get_default_yres();
        int default_skip_top = get_default_skip_top();
        int top_adj = get_top_bar_adjustment();
        return desired_yres - default_yres + skip_top - default_skip_top + top_adj;
    }
    
    ASSERT(0);
    return 0;
}

#define YRES_DELTA calc_yres_delta()


static int cmos_vidmode_ok = 0;

/* return value:
 *  1: registers checked and appear OK (1080p/720p video mode)
 *  0: registers checked and they are not OK (other video mode)
 * -1: registers not checked
 */
static int FAST check_cmos_vidmode(uint16_t* data_buf)
{
    int ok = 1;
    int found = 1;
    while (*data_buf != 0xFFFF)
    {
        int reg = (*data_buf) >> 12;
        int value = (*data_buf) & 0xFFF;
        
        if (is_5D3)
        {
            if (reg == 1)
            {
                found = 1;
                
                switch (crop_preset)
                {
                    case CROP_PRESET_CENTER_Z:
                    case CROP_PRESET_33K:
                    {
                        /* detecting the zoom mode is tricky;
                         * let's just exclude 1080p and 720p for now ... */
                        if (value == 0x800 ||
                            value == 0xBC2)
                        {
                            ok = 0;
                        }
                        break;
                    }
                        
                    default:
                    {
                        if (x5_1x3_arm && crop_preset == CROP_PRESET_1x3)
                        {
                            /* B823 — fire in the ZOOM cmos state (like CENTER_Z), i.e. NOT
                             * 1080p/720p. This is what lets 1x3 apply in native x5. */
                            if (value == 0x800 || value == 0xBC2)
                            {
                                ok = 0;
                            }
                        }
                        else if (value != 0x800 &&   /* not 1080p? */
                                 value != 0xBC2)     /* not 720p? */
                        {
                            ok = 0;
                        }
                        break;
                    }
                }
            }
        }
        
        data_buf++;
    }
    
    if (found) return ok;
    
    return -1;
}

/* pack two 6-bit values into a 12-bit one */
#define PACK12(lo,hi) ((((lo) & 0x3F) | ((hi) << 6)) & 0xFFF)

/* pack two 16-bit values into a 32-bit one */
#define PACK32(lo,hi) (((uint32_t)(lo) & 0xFFFF) | ((uint32_t)(hi) << 16))

/* pack two 16-bit values into a 32-bit one */
#define PACK32(lo,hi) (((uint32_t)(lo) & 0xFFFF) | ((uint32_t)(hi) << 16))

static void FAST cmos_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    /* make sure we are in 1080p/720p mode */
    if (!is_supported_mode())
    {
        /* looks like checking properties works fine for detecting
         * changes in video mode, but not for detecting the zoom change */
        return;
    }
    
    /* also check CMOS registers; in zoom mode, we get different values
     * and this check is instant (no delays).
     *
     * on 5D3, the 640x480 acts like 1080p during standby,
     * so properties are our only option for that one.
     */
    
    uint16_t* data_buf = (uint16_t*) regs[0];
    int ret = check_cmos_vidmode(data_buf);
    
    if (ret >= 0)
    {
        cmos_vidmode_ok = ret;
    }
    
    if (ret != 1)
    {
        return;
    }
    
    int cmos_new[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    
    if (is_5D3)
    {
        switch (crop_preset)
        {
                /* 1:1 (3x) */
            case CROP_PRESET_3X:
                /* start/stop scanning line, very large increments */
                /* note: these are two values, 6 bit each, trial and error */
                cmos_new[1] = (is_720p())
                ? PACK12(13,10)     /* 720p,  almost centered */
                : PACK12(11,11);    /* 1080p, almost centered */
                
                cmos_new[2] = 0x10E;    /* read every column, centered crop */
                cmos_new[6] = 0x170;    /* pink highlights without this */
                break;
                
            case CROP_PRESET_3X_TALL:
                cmos_new[1] =           /* vertical centering (trial and error) */
                (video_mode_fps == 24) ? PACK12(8,13)  :
                (video_mode_fps == 25) ? PACK12(8,12)  :
                (video_mode_fps == 30) ? PACK12(9,11)  :
                (video_mode_fps == 50) ? PACK12(12,10) :
                (video_mode_fps == 60) ? PACK12(13,10) :
                (uint32_t) -1 ;
                cmos_new[2] = 0x10E;    /* horizontal centering (trial and error) */
                cmos_new[6] = 0x170;    /* pink highlights without this */
                break;
                
                /* 3x3 binning in 720p */
                /* 1080p it's already 3x3, don't change it */
            case CROP_PRESET_3x3_1X:
            case CROP_PRESET_3x3_1X_50p:
            case CROP_PRESET_3x3_1X_60p:
            case CROP_PRESET_3x3_1X_48p:
            case CROP_PRESET_3x3_1X_45p:
                if (is_720p())
                {
                    /* start/stop scanning line, very large increments */
                    cmos_new[1] =
                    ((crop_preset == CROP_PRESET_3x3_1X_48p || crop_preset == CROP_PRESET_3x3_1X_45p) && (x3crop == 0x0 && !crop_patch)) ? PACK12(3,15) :
                    ((x3crop == 0x1 || crop_patch) && crop_preset == CROP_PRESET_3x3_1X_50p)                  	 ? PACK12(14,11) :
                    ((x3crop == 0x1 || crop_patch) && crop_preset == CROP_PRESET_3x3_1X_60p)                  	 ? PACK12(15,11) :
                    ((x3crop == 0x1 || crop_patch) && (crop_preset == CROP_PRESET_3x3_1X_48p || crop_preset == CROP_PRESET_3x3_1X_45p)) ? PACK12(11,10) :
                    (video_mode_fps == 50 || crop_preset == CROP_PRESET_3x3_1X_50p)                  ? PACK12(4,14) :
                    (video_mode_fps == 60 || crop_preset == CROP_PRESET_3x3_1X_60p)                  ? PACK12(6,14) :
                    (uint32_t) -1 ;
                    
                    cmos_new[6] = 0x370;    /* pink highlights without this */
                    if (x3crop == 0x1 || crop_patch)
                    {
                        cmos_new[2] = 0x10E;    /* read every column, centered crop */
                        cmos_new[6] = 0x170;    /* pink highlights without this */
                    }
                    
                }
                break;
                
            case CROP_PRESET_3K:
                cmos_new[1] =           /* vertical centering (trial and error) */
                (video_mode_fps == 24) ? PACK12(8,12)  :
                (video_mode_fps == 25) ? PACK12(8,12)  :
                (video_mode_fps == 30) ? PACK12(9,11)  :
                (video_mode_fps == 50) ? PACK12(13,10) :
                (video_mode_fps == 60) ? PACK12(14,10) :    /* 13,10 has better centering, but overflows */
                (uint32_t) -1 ;
                cmos_new[2] = 0x0BE;    /* horizontal centering (trial and error) */
                cmos_new[6] = 0x170;    /* pink highlights without this */
                break;
                
            case CROP_PRESET_UHD:
                cmos_new[1] =
                (video_mode_fps == 24) ? PACK12(10,12)  :
                (video_mode_fps == 25) ? PACK12(10,12)  :
                (video_mode_fps == 30) ? PACK12(12,12)  :
                (video_mode_fps == 50) ? PACK12(14,10) :
                (video_mode_fps == 60) ? PACK12(13,9) : /* 60fps not vertically centered */
                (uint32_t) -1 ;
                cmos_new[2] = 0x08E;    /* horizontal centering (trial and error) */
                cmos_new[6] = 0x170;    /* pink highlights without this */
                break;
                
            case CROP_PRESET_4K_HFPS:
                cmos_new[1] =
                (video_mode_fps == 24) ? PACK12(4,15)  :
                (video_mode_fps == 25) ? PACK12(4,15)  :
                (video_mode_fps == 30) ? PACK12(6,14)  :
                (video_mode_fps == 50) ? PACK12(10,11) :
                (video_mode_fps == 60) ? PACK12(12,11) :
                (uint32_t) -1 ;
                cmos_new[2] = 0x07E;    /* horizontal centering (trial and error) */
                cmos_new[6] = 0x170;    /* pink highlights without this */
                break;
                
            case CROP_PRESET_FULLRES_LV:
                cmos_new[1] = 0x800;    /* from photo mode */
                cmos_new[2] = 0x00E;    /* 8 in photo mode; E enables shutter speed control from ADTG 805E */
                cmos_new[6] = 0x170;    /* pink highlights without this */
                break;
                
                /* 1x3 binning (read every line, bin every 3 columns) */
            case CROP_PRESET_1x3:
                if (x5_1x3_arm)
                {
                    /* B824 — x5-specific cmos readout for 1x3, SWEEPABLE via x5_cmos_variant.
                     * x1 values (PACK12(7,14)) garble in x5 (different sensor state, s030=1024
                     * vs x1 5911). CENTER_Z proves PACK12(9,12)+0x09E is clean in x5. Sweep from
                     * that toward full-width tall anamorphic (0x10E = read every column). */
                    switch (x5_cmos_variant)
                    {
                        /* B839 — XCM forensics (id=838): NATIVE x5 cmos[1]=0xa89, cmos[2]=0x00E.
                         * Old case 0 forced CENTER_Z's (9,12)/0x9E = a REPOSITIONED window without
                         * CENTER_Z's accompanying set → the light-level-dependent green (user
                         * aperture test: more light = green, less = clean). Case 0 is now a TRUE
                         * pass-through (no cmos override), the real clean baseline we never had.
                         * Note the pattern: x1-1x3 uses 0x10E = native 0x00E + bit 0x100 → 0x100
                         * looks like the full-width bit, low bits = window offset. Case 9 = native
                         * V window + full-width bit only = the native-anchored full-width cell. */
                        case 0: break;                                                 /* TRUE native pass-through */
                        case 1: cmos_new[1] = PACK12(9,12); cmos_new[2] = 0x10E; break; /* center vert + full width */
                        case 2: cmos_new[1] = PACK12(7,14); cmos_new[2] = 0x10E; break; /* x1-tall vert + full width */
                        case 3: cmos_new[1] = PACK12(8,13); cmos_new[2] = 0x10E; break;
                        case 4: cmos_new[1] = PACK12(6,15); cmos_new[2] = 0x10E; break; /* max tall + full width */
                        case 5: cmos_new[1] = PACK12(9,12); cmos_new[2] = 0x10C; break; /* full width, -2 parity */
                        case 6: cmos_new[1] = PACK12(9,12); cmos_new[2] = 0x110; break; /* full width, +2 parity */
                        case 7: cmos_new[1] = PACK12(8,12); cmos_new[2] = 0x10E; break; /* start-line parity flip */
                        case 8: cmos_new[1] = PACK12(10,12); cmos_new[2] = 0x10E; break; /* start-line +1 */
                        case 9: cmos_new[2] = 0x10E; break;                             /* B839: native V + FW bit */
                        case 10: cmos_new[1] = PACK12(9,12); cmos_new[2] = 0x09E; break; /* old case 0 (CtrZ vals) */
                        /* B847 — COLUMN-BIN via CMOS[2] bit 0x400 (5D3-measured, adtg.log 2026-08-16):
                         * native x1 1080p cmos[2]=0x40E (bit 0x400=column-bin ON, 5D3 does 3:1 col-bin
                         * for the 1904-wide 1080p), native x5 cmos[2]=0x00E (bit clear = read every
                         * column unbinned = 3744 = pixel bands). Every earlier variant (0x10E/0x00E)
                         * MISSED bit 0x400 → the sensor never binned. Case 11 sets bit 0x400 in x5 =
                         * the real producer knob. Native V window (no cmos[1]). Pairs with the 6804/
                         * develop 1904 framing (B841/842). NOT an EOSM value — it's 5D3's own 1080p
                         * column-bin bit read straight off the sensor. */
                        case 11:                                                        /* B848: column-bin ON, x5 only */
                            if (lv_dispsize == 5) cmos_new[2] = 0x40E;
                            break;
                        /* B860 — FULL x1-1x3 cmos VERBATIM in x5. B824's "x1 values garble in x5"
                         * was measured with the readout timing left x5-native = incomplete set.
                         * Now the whole proven x1-1x3 block goes together (this + the verbatim
                         * timing block in reg_override_1x3): window (7,14), column-bin 0x40E
                         * (x1 inherits it natively, x5 must force it), [6]=0x170 via the !=0 line. */
                        case 12:
                            if (lv_dispsize == 5) {
                                cmos_new[1] = PACK12(7,14);
                                cmos_new[2] = 0x40E;
                            }
                            break;
                        default: break;
                    }
                    if (x5_cmos_variant != 0) cmos_new[6] = 0x170;   /* case 0 = fully native */
                }
                else if (lv_dispsize == 1)
                {
                    /* start/stop scanning line, very large increments (x1 original) */
                    cmos_new[1] =
                    (set_25fps != 0x1) ? PACK12(7,14)  :
                    (set_25fps == 0x1) ? PACK12(8,14)  :
                    (uint32_t) -1 ;

                    cmos_new[6] = 0x170;    /* pink highlights without this */
                }
                /* B840 — unarmed + lv_dispsize!=1: apply NOTHING. The 2026-08-16 unarmed
                 * freezes: XCM caught o1=0x387 (=PACK12(7,14), the x1 value) applied while
                 * dispsize was 5 — this else-branch had no dispsize gate, so a manual zoom
                 * press (or a bounce pass) with the 1x3 preset active slammed x1 cmos into
                 * the x5 pipeline. x1 values are x1-scan-derived; in x5 leave native. */
                break;
                
                /* 1x3 binning (read every line, bin every 3 columns) */
            case CROP_PRESET_anamorph_fullres:
                /* start/stop scanning line, very large increments */
                cmos_new[1] = 0x800;
                cmos_new[6] = 0x170;    /* pink highlights without this */
                break;
                
                /* 3x1 binning (bin every 3 lines, read every column) */
            case CROP_PRESET_3x1:
                cmos_new[2] = 0x10E;    /* read every column, centered crop */
                break;
                
                /* raw buffer centered in zoom mode */
            case CROP_PRESET_CENTER_Z:
                if (x5_1x3_arm)
                {
                    /* B825 — user idea: run the anamorphic readout SWEEP inside CENTER_Z's
                     * PROVEN-CLEAN x5 pipeline (develop/reg_override/settling all x5-native),
                     * instead of dragging the broken x1-1x3 preset into x5. Variant 0 = CENTER_Z
                     * native (clean baseline); 1-4 widen the readout toward full-width. If widening
                     * stays clean -> pipeline handles it, problem was the 1x3 develop; if it breaks
                     * -> the readout width itself is the issue. Isolates readout vs develop. */
                    switch (x5_cmos_variant)
                    {
                        case 0: cmos_new[1] = PACK12(9,12); cmos_new[2] = 0x09E; break; /* CENTER_Z native */
                        case 1: cmos_new[1] = PACK12(9,12); cmos_new[2] = 0x10E; break; /* full width */
                        case 2: cmos_new[1] = PACK12(7,14); cmos_new[2] = 0x10E; break; /* taller + full width */
                        case 3: cmos_new[1] = PACK12(8,13); cmos_new[2] = 0x10E; break;
                        case 4: cmos_new[1] = PACK12(6,15); cmos_new[2] = 0x10E; break;
                        case 5: cmos_new[1] = PACK12(9,12); cmos_new[2] = 0x10C; break; /* B827 -2 parity */
                        case 6: cmos_new[1] = PACK12(9,12); cmos_new[2] = 0x110; break; /* +2 parity */
                        case 7: cmos_new[1] = PACK12(8,12); cmos_new[2] = 0x10E; break; /* start-line parity flip */
                        case 8: cmos_new[1] = PACK12(10,12); cmos_new[2] = 0x10E; break;
                        default: break;
                    }
                    cmos_new[6] = 0x170;
                }
                else
                {
                    cmos_new[1] = PACK12(9,12); /* vertical (first|last) */
                    cmos_new[2] = 0x09E;            /* horizontal offset (mask 0xFF0) */
                }
                break;
            
            case CROP_PRESET_33K:
                cmos_new[1] = PACK12(9,13); /* vertical (first|last) */
                cmos_new[2] = 0xb2;
                break;
                
        }
    }
    
    /* restrict max auto iso to 400/800/1600 instead of skyrocketing to 6400 */
    if ((isoauto == 0x1 || isoauto == 0x2 || isoauto == 0x3) && lens_info.raw_iso == 0x0)
    {
        /* dummy reg */
        if (isoauto == 0x1 && lens_info.raw_iso_auto > 0x54) EngDrvOutLV(0xC0F0b12c, 0x7);
        if (isoauto == 0x2 && lens_info.raw_iso_auto > 0x5c) EngDrvOutLV(0xC0F0b12c, 0x8);
        if (isoauto == 0x3 && lens_info.raw_iso_auto > 0x63) EngDrvOutLV(0xC0F0b12c, 0x9);
        
        if (is_5D3 && isoauto == 0x1 && lens_info.raw_iso_auto > 0x54) cmos_new[0] = 0x223; // stick to iso 400
        if (is_5D3 && isoauto == 0x2 && lens_info.raw_iso_auto > 0x5c) cmos_new[0] = 0x333; // stick to iso 800
        if (is_5D3 && isoauto == 0x3 && lens_info.raw_iso_auto > 0x63) cmos_new[0] = 0x443; // stick to iso 1600
    }
    
    if ((isoauto == 0x1 || isoauto == 0x2 || isoauto == 0x3) && lens_info.raw_iso == 0x0)
    {
        if (isoauto == 0x1 && lens_info.raw_iso_auto < 0x54) EngDrvOutLV(0xC0F0b12c, 0x0);
        if (isoauto == 0x2 && lens_info.raw_iso_auto < 0x5c) EngDrvOutLV(0xC0F0b12c, 0x0);
        if (isoauto == 0x3 && lens_info.raw_iso_auto < 0x63) EngDrvOutLV(0xC0F0b12c, 0x0);
    }
    
    
    /* fast access to iso with press down button */
    if (is_5D3 && isoclimb != 0x0 && lens_info.raw_iso != 0x0)
    {
        
        /* check if masc selected isoauto in canon menu ;) */
        if (lens_info.raw_iso == 0x0)
        {
            NotifyBox(3000, "Turn off autoiso if using iso climb");
        }
        
        isopatch = 1;
        if (isoclimb == 0x2)
        {
            EngDrvOutLV(0xC0F0b12c, 0x12);
            if (is_5D3) cmos_new[0] = 0x113;
        }
        else if (isoclimb == 0x3)
        {
            EngDrvOutLV(0xC0F0b12c, 0x13);
            if (is_5D3) cmos_new[0] = 0x223;
        }
        else if (isoclimb == 0x4)
        {
            EngDrvOutLV(0xC0F0b12c, 0x14);
            if (is_5D3) cmos_new[0] = 0x333;
        }
        else if (isoclimb == 0x5)
        {
            EngDrvOutLV(0xC0F0b12c, 0x15);
            if (is_5D3) cmos_new[0] = 0x443;
        }
        else if (isoclimb == 0x6)
        {
            EngDrvOutLV(0xC0F0b12c, 0x16);
            if (is_5D3) cmos_new[0] = 0x553;
        }
        else if (isoclimb == 0x7)
        {
            EngDrvOutLV(0xC0F0b12c, 0x17);
            if (is_5D3) cmos_new[0] = 0xdd3;
        }
        if (isoclimb == 0x1)
        {
            EngDrvOutLV(0xC0F0b12c, 0x11);
            if (is_5D3) cmos_new[0] = 0x3;
        }
    }
    
    
    /* menu overrides */
    if (cmos1_lo || cmos1_hi)
    {
        cmos_new[1] = PACK12(cmos1_lo,cmos1_hi);
    }
    
    if (cmos2)
    {
        cmos_new[2] = cmos2;
    }
    
    if (cmos3)
    {
        cmos_new[3] = cmos3;
    }
    
    if (cmos4)
    {
        cmos_new[4] = cmos4;
    }
    
    if (cmos5)
    {
        cmos_new[5] = cmos5;
    }
    
    if (cmos6)
    {
        cmos_new[6] = cmos6;
    }
    
    if (cmos7)
    {
        cmos_new[7] = cmos7;
    }
    
    if (cmos8)
    {
        cmos_new[8] = cmos8;
    }
    
    if (cmos9)
    {
        cmos_new[9] = cmos9;
    }
    
    /* framestop 2 frames */
    if(RECORDING && framestop == 1 && movcount++ >= 18)
    {
        module_send_keypress(MODULE_KEY_REC);
    }
    else
    {
        movcount++;
    }
    
    /* framestop 3 frames */
    if(RECORDING && framestop == 2 && movcount++ >= 28)
    {
        module_send_keypress(MODULE_KEY_REC);
    }
    else
    {
        movcount++;
    }
    
    /* iso averaging. Merge your mlv in Mlv App using the tmix filter */
    if ((isoaverage == 1 || isoaverage == 2) && lv_dispsize != 10 && !frameburst)
    {
        /* iso reg */
        if (RECORDING) cmos_new[0] = cmos0;
        if (iso1)
        {
            cmos0 = 0x3;
            if (isoaverage == 2) cmos0 = 0x113;
        }
        
        if (cmos0 == 0x223 || cmos0 == 0x333)
        {
            cmos0 = 0x3;
            if (isoaverage == 2) cmos0 = 0x113;
            iso1 = 1;
            row1 = 1;
            if (row6 && movcount++ >= 100)
            {
                module_send_keypress(MODULE_KEY_REC);
            }
            else
            {
                movcount++;
            }
            if (row1 && row2 && row3 && row4 && row5)
            {
                row6 = 1;
            }
            if (row1 && row2 && row3 && row4)
            {
                row5 = 1;
            }
            if (row1 && row2 && row3)
            {
                row4 = 1;
            }
            if (row1 && row2)
            {
                row3 = 1;
            }
            if (row1 && !row2)
            {
                row2 = 1;
            }
            
        }
        else if (cmos0 == 0x443 || cmos0 == 0x553)
        {
            cmos0 = 0x223;
            if (isoaverage == 2) cmos0 = 0x333;
        }
        else if ((cmos0 == 0x3 || cmos0 == 0x113) && !iso1)
        {
            cmos0 = 0x443;
            if (isoaverage == 2) cmos0 = 0x553;
        }
        
        iso1 = 0;
    }
    
    /* iso averaging. Merge your mlv in Mlv App using the tmix filter */
    if ((isoaverage == 3 || isoaverage == 4) && lv_dispsize != 10)
    {
        /* iso reg */
        if (RECORDING) cmos_new[0] = cmos0;
        if (iso1)
        {
            cmos0 = 0x3;
            if (isoaverage == 2) cmos0 = 0x113;
        }
        
        if ((cmos0 == 0x223 || cmos0 == 0x333) && !isohigh)
        {
            cmos0 = 0x3;
            if (isoaverage == 2) cmos0 = 0x113;
            iso1 = 1;
            row1 = 1;
            if (row6 && movcount++ >= 150)
            {
                module_send_keypress(MODULE_KEY_REC);
            }
            else
            {
                movcount++;
            }
            if (row1 && row2 && row3 && row4 && row5)
            {
                row6 = 1;
            }
            if (row1 && row2 && row3 && row4)
            {
                row5 = 1;
            }
            if (row1 && row2 && row3)
            {
                row4 = 1;
            }
            if (row1 && row2)
            {
                row3 = 1;
            }
            if (row1 && !row2)
            {
                row2 = 1;
            }
            
        }
        else if ((cmos0 == 0x223 || cmos0 == 0x333) && isohigh)
        {
            cmos0 = 0x223;
            if (isoaverage == 2) cmos0 = 0x333;
            isohigh = 0;
        }
        else if ((cmos0 == 0x443 || cmos0 == 0x553) && isohigh)
        {
            cmos0 = 0x223;
            if (isoaverage == 2) cmos0 = 0x333;
        }
        else if ((cmos0 == 0x443 || cmos0 == 0x553) && !isohigh)
        {
            cmos0 = 0x443;
            if (isoaverage == 2) cmos0 = 0x553;
            isohigh = 1;
        }
        else if ((cmos0 == 0x3 || cmos0 == 0x113) && !iso1)
        {
            cmos0 = 0x443;
            if (isoaverage == 2) cmos0 = 0x553;
        }
        
        iso1 = 0;
    }
    
    if (frameburst && lv_dispsize != 10 && RECORDING)
    {
        /* speicify amount of frames */
        if(movcount++ >= frameburst*8)
        {
            module_send_keypress(MODULE_KEY_REC);
        }
        else
        {
            movcount++;
        }
        
    }
    
    /* copy data into a buffer, to make the override temporary */
    /* that means: as soon as we stop executing the hooks, values are back to normal */
    static uint16_t copy[512];
    uint16_t* copy_end = &copy[COUNT(copy)];
    uint16_t* copy_ptr = copy;
    
    while (*data_buf != 0xFFFF)
    {
        *copy_ptr = *data_buf;

        int reg = (*data_buf) >> 12;
        if (lv_dispsize == 5 && reg < 10)   /* B838 forensics */
        {
            x5dbg_cmos_nat[reg] = (*data_buf) & 0xFFF;
            x5dbg_cmos_our[reg] = (cmos_new[reg] != -1) ? (uint32_t)cmos_new[reg] : 0xFFFF;
        }
        if (cmos_new[reg] != -1)
        {
            *copy_ptr = (reg << 12) | cmos_new[reg];
            dbg_printf("CMOS[%x] = %x\n", reg, cmos_new[reg]);
        }

        data_buf++;
        copy_ptr++;
        if (copy_ptr > copy_end) while(1);
    }
    *copy_ptr = 0xFFFF;
    if (lv_dispsize == 5) x5dbg_cmos_cnt++;   /* B838 */
    
    /* pass our modified register list to cmos_write */
    regs[0] = (uint32_t) copy;
}

static uint32_t nrzi_encode( uint32_t in_val )
{
    uint32_t out_val = 0;
    uint32_t old_bit = 0;
    for (int num = 0; num < 31; num++)
    {
        uint32_t bit = in_val & 1<<(30-num) ? 1 : 0;
        if (bit != old_bit)
            out_val |= (1 << (30-num));
        old_bit = bit;
    }
    return out_val;
}

static uint32_t nrzi_decode( uint32_t in_val )
{
    uint32_t val = 0;
    if (in_val & 0x8000)
        val |= 0x8000;
    for (int num = 0; num < 31; num++)
    {
        uint32_t old_bit = (val & 1<<(30-num+1)) >> 1;
        val |= old_bit ^ (in_val & 1<<(30-num));
    }
    return val;
}

static int FAST adtg_lookup(uint32_t* data_buf, int reg_needle)
{
    while(*data_buf != 0xFFFFFFFF)
    {
        int reg = (*data_buf) >> 16;
        if (reg == reg_needle)
        {
            return *(uint16_t*)data_buf;
        }
    }
    return -1;
}

/* adapted from fps_override_shutter_blanking in fps-engio.c */
static int adjust_shutter_blanking(int old)
{
    /* sensor duty cycle: range 0 ... timer B */
    int current_blanking = nrzi_decode(old);
    
    int video_mode = get_video_mode_index();
    
    /* what value Canon firmware assumes for timer B? */
    int fps_timer_b_orig = default_timerB[video_mode];
    
    int current_exposure = fps_timer_b_orig - current_blanking;
    
    /* wrong assumptions? */
    if (current_exposure < 0)
    {
        return old;
    }
    
    int default_fps = default_fps_1k[video_mode];
    int current_fps = fps_get_current_x1000();
    
    dbg_printf("FPS %d->%d\n", default_fps, current_fps);
    
    float frame_duration_orig = 1000.0 / default_fps;
    float frame_duration_current = 1000.0 / current_fps;
    
    float orig_shutter = frame_duration_orig * current_exposure / fps_timer_b_orig;
    
    float new_shutter =
    (shutter_range == 0) ?
    ({
        /* original shutter speed from the altered video mode */
        orig_shutter;
    }) :
    ({
        /* map the available range of 1/4000...1/30 (24-30p) or 1/4000...1/60 (50-60p)
         * from minimum allowed (1/15000 with full-res LV) to 1/fps */
        int max_fps_shutter = (video_mode_fps <= 30) ? 33333 : 64000;
        int default_fps_adj = 1e9 / (1e9 / max_fps_shutter - 250);
        (orig_shutter - 250e-6) * default_fps_adj / current_fps;
    });
    
    /* what value is actually used for timer B? (possibly after our overrides) */
    int fps_timer_b = (shamem_read(0xC0F06014) & 0xFFFF) + 1;
    
    dbg_printf("Timer B %d->%d\n", fps_timer_b_orig, fps_timer_b);
    
    int new_exposure = new_shutter * fps_timer_b / frame_duration_current;
    int new_blanking = COERCE(fps_timer_b - new_exposure, 10, fps_timer_b - 2);
    
    dbg_printf("Exposure %d->%d (timer B units)\n", current_exposure, new_exposure);
    
#ifdef CROP_DEBUG
    float chk_shutter = frame_duration_current * new_exposure / fps_timer_b;
    dbg_printf("Shutter %d->%d us\n", (int)(orig_shutter*1e6), (int)(chk_shutter*1e6));
#endif
    
    dbg_printf("Blanking %d->%d\n", current_blanking, new_blanking);
    
    return nrzi_encode(new_blanking);
}

extern void fps_override_shutter_blanking();
static int shutter_blanking_idle;

static void FAST adtg_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    if (!is_supported_mode() || !cmos_vidmode_ok)
    {
        /* don't patch other video modes */
        return;
    }
    
    if (!is_720p())
    {
        if (crop_preset == CROP_PRESET_3x3_1X ||
            crop_preset == CROP_PRESET_3x3_1X_50p ||
            crop_preset == CROP_PRESET_3x3_1X_60p ||
            crop_preset == CROP_PRESET_3x3_1X_45p ||
            crop_preset == CROP_PRESET_3x3_1X_48p)
        {
            /* these presets only have effect in 720p mode */
            return;
        }
    }
    
    /* This hook is called from the DebugMsg's in adtg_write,
     * so if we change the register list address, it won't be able to override them.
     * Workaround: let's call it here. */
    fps_override_shutter_blanking();
    
    uint32_t cs = regs[0];
    uint32_t *data_buf = (uint32_t *) regs[1];
    int dst = cs & 0xF;
    
    /* copy data into a buffer, to make the override temporary */
    /* that means: as soon as we stop executing the hooks, values are back to normal */
    static uint32_t copy[512];
    uint32_t* copy_end = &copy[COUNT(copy)];
    uint32_t* copy_ptr = copy;
    
    struct adtg_new
    {
        int dst;
        int reg;
        int val;
    };
    
    /* expand this as required */
    struct adtg_new adtg_new[30] = {{0}};
    
    const int blanking_reg_zoom   = (is_5D3) ? 0x805E : 0x805F;
    const int blanking_reg_nozoom = (is_5D3) ? 0x8060 : 0x8061;
    const int blanking_reg = (lv_dispsize == 1) ? blanking_reg_zoom : blanking_reg_nozoom;
    
    /* scan for shutter blanking and make both zoom and non-zoom value equal */
    /* (the values are different when using FPS override with ADTG shutter override) */
    /* (fixme: might be better to handle this in ML core?) */
    int shutter_blanking = 0;
    for (uint32_t * buf = data_buf; *buf != 0xFFFFFFFF; buf++)
    {
        int reg = (*buf) >> 16;
        if (reg == blanking_reg)
        {
            int val = (*buf) & 0xFFFF;
            shutter_blanking = val;
        }
    }
    
    /* some modes may need adjustments to maintain exposure */
    if (shutter_blanking)
    {
        if (is_5D3)
        {
            /* FIXME: remove this kind of hardcoded conditions */
            if (((crop_preset == CROP_PRESET_CENTER_Z || crop_preset == CROP_PRESET_33K) && lv_dispsize != 1) ||
                ((crop_preset != CROP_PRESET_CENTER_Z && crop_preset != CROP_PRESET_33K) && lv_dispsize == 1))
            {
                shutter_blanking = adjust_shutter_blanking(shutter_blanking);
            }
        }
    }

    /* a workaround to fix shutter fine-tuning when using more hacks (suspending AeWb task) in mlv_lite */
    /* we need to save last shutter_blanking value into a variable before suspending AeWb task */
    if (!AeWbTask_Disabled())
    {
        /* save shutter_blanking value when shutter_blanking value isn't 0 */
        if (shutter_blanking) shutter_blanking_idle = shutter_blanking;
    }

    /* always use our saved shutter blanking value when "More" hacks is selected (i.e when AeWb is suspended) */
    /* FIXME: exclude this method when shutter-fine isn't used */
    if (is_more_hacks_selected() && AeWbTask_Disabled())
    {
        /* change shutter_blanking value to our saved value when shutter_blanking value isn't 0 */
        if (shutter_blanking) shutter_blanking = shutter_blanking_idle;
    }
    
    /* should probably be made generic */
    if (is_5D3)
    {
        /* all modes may want to override shutter speed */
        /* ADTG[0x8060]: shutter blanking for 3x3 mode  */
        /* ADTG[0x805E]: shutter blanking for zoom mode  */
        adtg_new[0] = (struct adtg_new) {6, blanking_reg_zoom, shutter_blanking};
        adtg_new[1] = (struct adtg_new) {6, blanking_reg_nozoom, shutter_blanking};
        
        /* Correct analog gain pushed autoiso wise otherwise. Only 14bit while recording or below applies */
        if (isoauto != 0x0 && !bitdepth && !is_5D3)
        {
            
            //if (lens_info.raw_iso_auto > 0x54)
            //{
            ///* correct black level/tint when previewing */
            //EngDrvOutLV(0xc0f37aec, 0x73ca + reg_bl);
            //EngDrvOutLV(0xc0f37af8, 0x73ca + reg_bl);
            //EngDrvOutLV(0xc0f37b04, 0x73ca + reg_bl);
            //EngDrvOutLV(0xc0f37ae0, 0x73ca + reg_bl);
            //}
            
            /* true iso 400 */
            if (isoauto == 0x1 && lens_info.raw_iso_auto > 0x54)
            {
                adtg_new[13] = (struct adtg_new) {6, 0x8882, 0x438 + reg_gain};
                adtg_new[14] = (struct adtg_new) {6, 0x8884, 0x439 + reg_gain};
                adtg_new[15] = (struct adtg_new) {6, 0x8886, 0x439 + reg_gain};
                adtg_new[16] = (struct adtg_new) {6, 0x8888, 0x439 + reg_gain};
            }
            /* true iso 800 */
            if (isoauto == 0x2 && lens_info.raw_iso_auto > 0x5c)
            {
                adtg_new[13] = (struct adtg_new) {6, 0x8882, 0x421 + reg_gain};
                adtg_new[14] = (struct adtg_new) {6, 0x8884, 0x420 + reg_gain};
                adtg_new[15] = (struct adtg_new) {6, 0x8886, 0x421 + reg_gain};
                adtg_new[16] = (struct adtg_new) {6, 0x8888, 0x422 + reg_gain};
            }
            /* true iso 1600 */
            if (isoauto == 0x3 && lens_info.raw_iso_auto > 0x63)
            {
                adtg_new[13] = (struct adtg_new) {6, 0x8882, 0x457 + reg_gain};
                adtg_new[14] = (struct adtg_new) {6, 0x8884, 0x456 + reg_gain};
                adtg_new[15] = (struct adtg_new) {6, 0x8886, 0x457 + reg_gain};
                adtg_new[16] = (struct adtg_new) {6, 0x8888, 0x457 + reg_gain};
            }
            
        }
        
        /* only apply bit reducing while recording, not while idle */
        if (RECORDING && is_5D3)
        {
            if (OUTPUT_8BIT)
            {
                /* 8bit roundtrip only not applied here with following set ups */
                adtg_new[13] = (struct adtg_new) {6, 0x8882, 12 + reg_gain};
                adtg_new[14] = (struct adtg_new) {6, 0x8884, 12 + reg_gain};
                adtg_new[15] = (struct adtg_new) {6, 0x8886, 12 + reg_gain};
                adtg_new[16] = (struct adtg_new) {6, 0x8888, 12 + reg_gain};
            }
            
            if (OUTPUT_9BIT)
            {
                /* 9bit roundtrip only not applied here with following set ups */
                adtg_new[13] = (struct adtg_new) {6, 0x8882, 30 + reg_gain};
                adtg_new[14] = (struct adtg_new) {6, 0x8884, 30 + reg_gain};
                adtg_new[15] = (struct adtg_new) {6, 0x8886, 30 + reg_gain};
                adtg_new[16] = (struct adtg_new) {6, 0x8888, 30 + reg_gain};
            }
            
            if (OUTPUT_10BIT)
            {
                /* 10bit roundtrip only not applied here with following set ups */
                adtg_new[13] = (struct adtg_new) {6, 0x8882, 60 + reg_gain};
                adtg_new[14] = (struct adtg_new) {6, 0x8884, 60 + reg_gain};
                adtg_new[15] = (struct adtg_new) {6, 0x8886, 60 + reg_gain};
                adtg_new[16] = (struct adtg_new) {6, 0x8888, 60 + reg_gain};
            }
            
            if (OUTPUT_12BIT)
            {
                /* 12bit roundtrip only not applied here with following set ups */
                adtg_new[13] = (struct adtg_new) {6, 0x8882, 250 + reg_gain};
                adtg_new[14] = (struct adtg_new) {6, 0x8884, 250 + reg_gain};
                adtg_new[15] = (struct adtg_new) {6, 0x8886, 250 + reg_gain};
                adtg_new[16] = (struct adtg_new) {6, 0x8888, 250 + reg_gain};
            }
            
        }
        
    }
    
    /* hopefully generic; to be tested later */
    if (1)
    {
        switch (crop_preset)
        {
                /* all 1:1 modes (3x, 3K, 4K...) */
            case CROP_PRESET_3X:
            case CROP_PRESET_3X_TALL:
            case CROP_PRESET_3K:
            case CROP_PRESET_UHD:
            case CROP_PRESET_4K_HFPS:
            case CROP_PRESET_FULLRES_LV:
                /* ADTG2/4[0x8000] = 5 (set in one call) */
                /* ADTG2[0x8806] = 0x6088 on 5D3 (artifacts without it) */
                adtg_new[2] = (struct adtg_new) {6, 0x8000, 5};
                if (is_5D3) {
                    /* this register is model-specific */
                    adtg_new[3] = (struct adtg_new) {2, 0x8806, 0x6088};
                }
                break;
                
                /* 3x3 binning in 720p (in 1080p it's already 3x3) */
            case CROP_PRESET_3x3_1X:
            case CROP_PRESET_3x3_1X_50p:
            case CROP_PRESET_3x3_1X_60p:
            case CROP_PRESET_3x3_1X_48p:
            case CROP_PRESET_3x3_1X_45p:
                /* ADTG2/4[0x800C] = 2: vertical binning factor = 3 */
                adtg_new[2] = (struct adtg_new) {6, 0x800C, 2 + reg_800c};
                if ((x3crop == 0x1 || crop_patch) && is_5D3)
                {
                    adtg_new[3] = (struct adtg_new) {6, 0x8000, 5 + reg_8000};
                    adtg_new[17] = (struct adtg_new) {2, 0x8806, 0x6088};
                }
                break;
                
            case CROP_PRESET_1x3:
            case CROP_PRESET_anamorph_fullres:
                /* ADTG2/4[0x800C] = 0: read every line */
                adtg_new[2] = (struct adtg_new) {6, 0x800C, 0 + reg_800c};
                // adtg_new[3] = (struct adtg_new) {6, 0x8000, 6 + reg_8000};
                /* B847 — ADTG 0x8183/0x8184 force REMOVED: adtg.log (2026-08-16 x1) + adtg_fhd.log
                 * both prove 5D3 NEVER writes these registers (they are EOSM/700D/100D-only, Bilal's
                 * comment is per-model). Column bin on 5D3 lives in CMOS[2] instead — see cmos_hook
                 * B847 note: native x1 1080p cmos[2]=0x40E (bit 0x400 = column-bin ON), native x5
                 * cmos[2]=0x00E (bit clear = unbinned = the pixel-band wall). Handled there, not here. */
                break;
                
                /* 3x1 binning (bin every 3 lines, read every column) */
                /* doesn't work well, figure out why */
            case CROP_PRESET_3x1:
                /* ADTG2/4[0x800C] = 2: vertical binning factor = 3 */
                /* ADTG2[0x8806] = 0x6088 on 5D3 (artifacts worse without it) */
                adtg_new[2] = (struct adtg_new) {6, 0x800C, 2 + reg_800c};
                if (is_5D3) {
                    /* this register is model-specific */
                    adtg_new[3] = (struct adtg_new) {2, 0x8806, 0x6088};
                }
                break;
        }
    }
    
    /* these should work on all presets, on all DIGIC 5 models and also on recent DIGIC 4 */
    if (1)
    {
        /* assuming FPS timer B was overridden before this */
        int fps_timer_b = (shamem_read(0xC0F06014) & (0xFFFF + reg_timing5));
        int readout_end = shamem_read(is_digic4 ? 0xC0F06088 : 0xC0F06804) >> 16;
        
        /* PowerSaveTiming registers */
        /* after readout is finished, we can turn off the sensor until the next frame */
        /* we could also set these to 0; it will work, but the sensor will run a bit hotter */
        /* to be tested to find out exactly how much */
        adtg_new[4]  = (struct adtg_new) {6, 0x8172, nrzi_encode(readout_end + 1 + reg_timing1) }; /* PowerSaveTiming ON (6D/700D) */
        adtg_new[5]  = (struct adtg_new) {6, 0x8178, nrzi_encode(readout_end + 1 + reg_timing1) }; /* PowerSaveTiming ON (5D3/6D/700D) */
        adtg_new[6]  = (struct adtg_new) {6, 0x8196, nrzi_encode(readout_end + 1 + reg_timing1) }; /* PowerSaveTiming ON (5D3) */
        
        adtg_new[7]  = (struct adtg_new) {6, 0x8173, nrzi_encode(fps_timer_b - 5 + reg_timing3) }; /* PowerSaveTiming OFF (6D/700D) */
        adtg_new[8]  = (struct adtg_new) {6, 0x8179, nrzi_encode(fps_timer_b - 5 + reg_timing2) }; /* PowerSaveTiming OFF (5D3/6D/700D) */
        adtg_new[9]  = (struct adtg_new) {6, 0x8197, nrzi_encode(fps_timer_b - 5 + reg_timing2) }; /* PowerSaveTiming OFF (5D3) */
        
        adtg_new[10] = (struct adtg_new) {6, 0x82B6, nrzi_encode(readout_end - 1 + reg_timing6) }; /* PowerSaveTiming ON? (700D); 2 units below the "ON" timing from above */
        
        /* ReadOutTiming registers */
        /* these shouldn't be 0, as they affect the image */
        adtg_new[11] = (struct adtg_new) {6, 0x82F8, nrzi_encode(readout_end + 1 + reg_timing4) }; /* ReadOutTiming */
        adtg_new[12] = (struct adtg_new) {6, 0x82F9, nrzi_encode(fps_timer_b - 1 + reg_timing4) }; /* ReadOutTiming end? */
    }
    
    while(*data_buf != 0xFFFFFFFF)
    {
        *copy_ptr = *data_buf;
        int reg = (*data_buf) >> 16;
        if (lv_dispsize == 5)   /* B838 forensics — NATIVE value (Canon intent, pre-override) */
        {
            uint32_t nv = (*data_buf) & 0xFFFF;
            if      (reg == 0x800C)             x5dbg_adtg_800c = nv;
            else if (reg == 0x8882)             x5dbg_adtg_8882 = nv;
            else if (reg == 0x8884)             x5dbg_adtg_8884 = nv;
            else if (reg == 0x8886)             x5dbg_adtg_8886 = nv;
            else if (reg == 0x8888)             x5dbg_adtg_8888 = nv;
            else if (reg == blanking_reg_zoom)  x5dbg_adtg_blkz = nv;
            else if (reg == blanking_reg_nozoom) x5dbg_adtg_blknz = nv;
        }
        /* B846 — h-bin recon: capture 8183/8184 in ANY LV mode (x1 AND x5), NOT gated to x5,
         * so a plain RATE dump in 1080p vs in x5 tells us the 5D3 NATIVE values — the claim
         * "1080p=0x21/0x7B, x5=0/0" is Bilal's cross-model comment, UNVERIFIED on 5D3. Tag the
         * dispsize so the two dumps are distinguishable. */
        if (reg == 0x8183)      { x5dbg_adtg_8183 = (*data_buf) & 0xFFFF; x5dbg_hbin_ds = lv_dispsize; }
        else if (reg == 0x8184) { x5dbg_adtg_8184 = (*data_buf) & 0xFFFF; x5dbg_hbin_ds = lv_dispsize; }
        for (int i = 0; i < COUNT(adtg_new); i++)
        {
            if ((reg == adtg_new[i].reg) && (dst & adtg_new[i].dst))
            {
                int new_value = adtg_new[i].val;
                dbg_printf("ADTG%x[%x] = %x\n", dst, reg, new_value);
                *(uint16_t*)copy_ptr = new_value;
                
                if (reg == blanking_reg_zoom || reg == blanking_reg_nozoom)
                {
                    /* also override in original data structure */
                    /* to be picked up on the screen indicators */
                    *(uint16_t*)data_buf = new_value;
                }
            }
        }
        data_buf++;
        copy_ptr++;
        if (copy_ptr >= copy_end) while(1);
    }
    *copy_ptr = 0xFFFFFFFF;
    if (lv_dispsize == 5) x5dbg_adtg_cnt++;   /* B839 — B838 forgot the increment (BBOX a=0) */

    /* pass our modified register list to adtg_write */
    regs[1] = (uint32_t) copy;
}

/* changing bits */
static inline uint32_t reg_override_bits(uint32_t reg, uint32_t old_val)
{

    /* only apply bit reducing while recording, not while idle */
    if (RECORDING && is_5D3 && bitdepth)
    {
        /* compensates for black level issues with analog gain. Used for both 10 and 12 bit */
        if (CROP_PRESET_MENU != CROP_PRESET_CENTER_Z && CROP_PRESET_MENU != CROP_PRESET_33K) *(volatile uint32_t*)0xC0F08560 = 0x7f6;
        
        if (OUTPUT_8BIT)
        {
            switch (reg)
            {
                /* correct liveview brightness */
                case 0xC0F42744: return 0x6060606;
            }
        }
        
        if (OUTPUT_9BIT)
        {
            switch (reg)
            {
                /* correct liveview brightness */
                case 0xC0F42744: return 0x5050505;
            }
        }
        
        if (OUTPUT_10BIT)
        {
            switch (reg)
            {
                /* correct liveview brightness */
                case 0xC0F42744: return 0x4040404;
            }
        }
        
        if (OUTPUT_12BIT)
        {
            switch (reg)
            {
                /* correct liveview brightness */
                case 0xC0F42744: return 0x2020202;
            }
        }
    }
    
    
    /* used to check raw.c and lens.c displaying correct white level */
    if (!RECORDING && is_5D3)
    {
        if (!bitdepth)
        {
            EngDrvOutLV(0xc0f0815c, 0x2);
        }
        
        if (OUTPUT_8BIT)
        {
            EngDrvOutLV(0xc0f0815c, 0x3);
        }
        
        if (OUTPUT_9BIT)
        {
            EngDrvOutLV(0xc0f0815c, 0x4);
        }
        
        if (OUTPUT_10BIT)
        {
            EngDrvOutLV(0xc0f0815c, 0x5);
        }
        
        if (OUTPUT_12BIT)
        {
            EngDrvOutLV(0xc0f0815c, 0x6);
        }
    }
    
    if (is_5D3 && !RECORDING)
    {
        /* resets frameburst counter */
        movcount = 0;
        if (isoaverage)
        {
            row6 = 0;
            row5 = 0;
            row4 = 0;
            row3 = 0;
            row2 = 0;
            row1 = 0;
            iso1 = 1;
            isohigh = 0;
        }
    }
    
    return 0;
}

/* this is used to cover the black bar at the top of the image in 1:1 modes */
/* (used in most other presets) */
static inline uint32_t reg_override_top_bar(uint32_t reg, uint32_t old_val)
{
    switch (reg)
    {
            /* raw start line/column */
            /* move start line down by 30 pixels */
            /* not sure where this offset comes from */
        case 0xC0F06800:
            return 0x1F0017;
    }
    
    return 0;
}

/* these are required for increasing vertical resolution */
/* (used in most other presets) */
static inline uint32_t reg_override_HEAD34(uint32_t reg, uint32_t old_val)
{
    switch (reg)
    {
            /* HEAD3 timer */
        case 0xC0F0713C:
            return old_val + YRES_DELTA + delta_head3;
            
            /* HEAD4 timer */
        case 0xC0F07150:
            return old_val + YRES_DELTA + delta_head4;
    }
    
    return reg_override_bits(reg, old_val);
}

static inline uint32_t reg_override_common(uint32_t reg, uint32_t old_val)
{
    uint32_t a = reg_override_top_bar(reg, old_val);
    if (a) return a;
    
    uint32_t b = reg_override_HEAD34(reg, old_val);
    if (b) return b;
    
    return reg_override_bits(reg, old_val);
}

static inline uint32_t reg_override_fps(uint32_t reg, uint32_t timerA, uint32_t timerB, uint32_t old_val)
{
    /* hardware register requires timer-1 */
    timerA--;
    timerB--;
    
    /* only override FPS registers if the old value is what we expect
     * otherwise we may be in some different video mode for a short time
     * this race condition is enough to lock up LiveView in some cases
     * e.g. 5D3 3x3 50/60p when going from photo mode to video mode
     */
    
    switch (reg)
    {
        case 0xC0F06824:
        case 0xC0F06828:
        case 0xC0F0682C:
        case 0xC0F06830:
        case 0xC0F06010:
        {
            uint32_t expected = default_timerA[get_video_mode_index()] - 1;
            
            if (old_val == expected || old_val == expected + 1)
            {
                return timerA;
            }
            
            break;
        }
            
        case 0xC0F06008:
        case 0xC0F0600C:
        {
            uint32_t expected = default_timerA[get_video_mode_index()] - 1;
            expected |= (expected << 16);
            
            if (old_val == expected || old_val == expected + 0x00010001)
            {
                return timerA | (timerA << 16);
            }
            
            break;
        }
            
        case 0xC0F06014:
        {
            uint32_t expected = default_timerB[get_video_mode_index()] - 1;
            
            if (old_val == expected || old_val == expected + 1)
            {
                return timerB;
            }
            
            break;
        }
    }
    
    return 0;
}

static inline uint32_t reg_override_3X_tall(uint32_t reg, uint32_t old_val)
{
    /* change FPS timers to increase vertical resolution */
    if (video_mode_fps >= 50)
    {
        int timerA = 400;
        
        int timerB =
        (video_mode_fps == 50) ? 1200 :
        (video_mode_fps == 60) ? 1001 :
        -1 ;
        
        int a = reg_override_fps(reg, timerA, timerB, old_val);
        if (a) return a;
    }
    
    /* fine-tuning head timers appears to help
     * pushing the resolution a tiny bit further */
    int head_adj =
    (video_mode_fps == 50) ? -30 :
    (video_mode_fps == 60) ? -20 :
    0 ;
    
    switch (reg)
    {
            /* raw resolution (end line/column) */
        case 0xC0F06804:
            return old_val + (YRES_DELTA << 16);
            
            /* HEAD3 timer */
        case 0xC0F0713C:
            return old_val + YRES_DELTA + delta_head3 + head_adj;
            
            /* HEAD4 timer */
        case 0xC0F07150:
            return old_val + YRES_DELTA + delta_head4 + head_adj;
    }
    
    return reg_override_common(reg, old_val);
}

static inline uint32_t reg_override_3x3_50p(uint32_t reg, uint32_t old_val)
{
    if (!is_720p())
    {
        /* 1080p not patched in 3x3 */
        return 0;
    }
    
    int timerA = 400;
    int timerB = 1200;
    
    /*  reduce to 30fps temporary to be able to go back from x10 zoom without freezes */
    if (lv_dispsize != 1) *(volatile uint32_t*)0xC0F06014 = 0x613;
    
    int a = reg_override_fps(reg, timerA, timerB, old_val);
    if (a) return a;
    
    switch (reg)
    {
            /* for some reason, top bar disappears with the common overrides */
            /* very tight fit - every pixel counts here */
        case 0xC0F06800:
            return 0x1D0017;
            
            /* raw resolution (end line/column) */
        case 0xC0F06804:
            return 0x3de011b + reg_6804_width + (reg_6804_height << 16);
            
            /* HEAD3 timer */
        case 0xC0F0713C:
            return 0x3de + reg_713c;
            
            /* HEAD4 timer */
        case 0xC0F07150:
            return 0x3d2 + reg_7150;
    }
    
    return reg_override_common(reg, old_val);
}

static inline uint32_t reg_override_3x3_60p(uint32_t reg, uint32_t old_val)
{
    if (!is_720p())
    {
        /* 1080p not patched in 3x3 */
        return 0;
    }
    
    int timerA = 400;
    int timerB = 1001;
    
    /*  reduce to 30fps temporary to be able to go back from x10 zoom without freezes */
    if (lv_dispsize != 1) *(volatile uint32_t*)0xC0F06014 = 0x613;
    
    int a = reg_override_fps(reg, timerA, timerB, old_val);
    if (a) return a;
    
    switch (reg)
    {
            /* for some reason, top bar disappears with the common overrides */
            /* very tight fit - every pixel counts here */
        case 0xC0F06800:
            return 0x1D0017;
            
            /* raw resolution (end line/column) */
        case 0xC0F06804:
            return 0x343011b + reg_6804_width + (reg_6804_height << 16);
            
            /* HEAD3 timer */
        case 0xC0F0713C:
            return 0x32b + reg_713c;
            
            /* HEAD4 timer */
        case 0xC0F07150:
            return 0x2e5 + reg_7150;
    }
    
    return reg_override_common(reg, old_val);
}

static inline uint32_t reg_override_3x3_48p(uint32_t reg, uint32_t old_val)
{
    if (!is_720p())
    {
        /* 1080p not patched in 3x3 */
        return 0;
    }
    
    /* change FPS timers to increase vertical resolution */
    if (video_mode_fps >= 50)
    {
        int timerA = 400;
        int timerB = 1250;
        
        /*  reduce to 30fps temporary to be able to go back from x10 zoom without freezes */
        if (lv_dispsize != 1) *(volatile uint32_t*)0xC0F06014 = 0x613;
        
        int a = reg_override_fps(reg, timerA, timerB, old_val);
        if (a) return a;
    }
    
    switch (reg)
    {
            /* for some reason, top bar disappears with the common overrides */
            /* very tight fit - every pixel counts here */
        case 0xC0F06800:
            return 0x1D0017;
            
            /* raw resolution (end line/column) */
        case 0xC0F06804:
            return 0x438011b + reg_6804_width + (reg_6804_height << 16);
            
            /* HEAD3 timer */
            /* 2E6 in 50p, 2B4 in 60p */
        case 0xC0F0713C:
            return 0x2a9 + reg_713c + YRES_DELTA + delta_head3;
            
            /* HEAD4 timer */
            /* 2B4 in 50p, 26D in 60p */
        case 0xC0F07150:
            return 0x263 + reg_7150 + YRES_DELTA + delta_head4;
            
    }
    
    return reg_override_common(reg, old_val);
}

static inline uint32_t reg_override_3x3_45p(uint32_t reg, uint32_t old_val)
{
    if (!is_720p())
    {
        /* 1080p not patched in 3x3 */
        return 0;
    }
    
    /* change FPS timers to increase vertical resolution */
    if (video_mode_fps >= 50)
    {
        int timerA = 401;
        int timerB = 1330;
        
        /*  reduce to 30fps temporary to be able to go back from x10 zoom without freezes */
        if (lv_dispsize != 1) *(volatile uint32_t*)0xC0F06014 = 0x613;
        
        int a = reg_override_fps(reg, timerA, timerB, old_val);
        if (a) return a;
    }
    
    switch (reg)
    {
            /* for some reason, top bar disappears with the common overrides */
            /* very tight fit - every pixel counts here */
        case 0xC0F06800:
            return 0x1D0017;
            
            /* raw resolution (end line/column) */
        case 0xC0F06804:
            return old_val + (YRES_DELTA << 16);
            
            /* HEAD3 timer */
            /* 2E6 in 50p, 2B4 in 60p */
        case 0xC0F0713C:
            return 0x2A0 + YRES_DELTA + delta_head3;
            
            /* HEAD4 timer */
            /* 2B4 in 50p, 26D in 60p */
        case 0xC0F07150:
            return 0x22f + YRES_DELTA + delta_head4;
    }
    
    return reg_override_common(reg, old_val);
}

static inline uint32_t reg_override_3K(uint32_t reg, uint32_t old_val)
{
    /* FPS timer A, for increasing horizontal resolution */
    /* 25p uses 480 (OK), 24p uses 440 (too small); */
    /* only override in 24p, 30p and 60p modes */
    if (video_mode_fps != 25 && video_mode_fps !=  50)
    {
        int timerA = 455;
        int timerB =
        (video_mode_fps == 24) ? 2200 :
        (video_mode_fps == 30) ? 1760 :
        (video_mode_fps == 60) ?  880 :
        -1 ;
        
        int a = reg_override_fps(reg, timerA, timerB, old_val);
        if (a) return a;
    }
    
    switch (reg)
    {
            /* raw resolution (end line/column) */
            /* X: (3072+140)/8 + 0x17, adjusted for 3072 in raw_rec */
        //case 0xC0F06804:
          //  return (old_val & 0xFFFF0000) + 0x1AA + (YRES_DELTA << 16);

//changing 713c and 7150 for 24 fps mode. Rest stays the same. Couldn't get corruption.
        case 0xC0F06804:
            return (video_mode_fps == 24) ? 0x7be01aa: (old_val & 0xFFFF0000) + 0x1AA + (YRES_DELTA << 16);
        case 0xC0F0713c:
            return (video_mode_fps == 24) ? 0x7be: old_val + YRES_DELTA + delta_head3;
        case 0xC0F07150:
            return (video_mode_fps == 24) ? 0x7bb: old_val + YRES_DELTA + delta_head4;
            
    }
    
    return reg_override_common(reg, old_val);
}

static inline uint32_t reg_override_4K_hfps(uint32_t reg, uint32_t old_val)
{
    /* FPS timer A, for increasing horizontal resolution */
    /* trial and error to allow 4096; 572 is too low, 576 looks fine */
    /* pick some values with small roundoff error */
    int timerA =
    (video_mode_fps < 30)  ?  585 : /* for 23.976/2 and 25/2 fps */
    579 ; /* for all others */
    
    /* FPS timer B, tuned to get half of the frame rate from Canon menu */
    int timerB =
    (video_mode_fps == 24) ? 3422 :
    (video_mode_fps == 25) ? 3282 :
    (video_mode_fps == 30) ? 2766 :
    (video_mode_fps == 50) ? 1658 :
    (video_mode_fps == 60) ? 1383 :
    -1 ;
    
    int a = reg_override_fps(reg, timerA, timerB, old_val);
    if (a) return a;
    
    switch (reg)
    {
            /* raw resolution (end line/column) */
            /* X: (4096+140)/8 + 0x18, adjusted for 4096 in raw_rec */
        case 0xC0F06804:
            return (old_val & 0xFFFF0000) + 0x22A + (YRES_DELTA << 16);
    }
    
    return reg_override_common(reg, old_val);
}

static inline uint32_t reg_override_UHD(uint32_t reg, uint32_t old_val)
{
    /* FPS timer A, for increasing horizontal resolution */
    /* trial and error to allow 3840; 536 is too low */
    int timerA =
    (video_mode_fps == 25) ? 547 :
    (video_mode_fps == 50) ? 546 :
    550 ;
    int timerB =
    (video_mode_fps == 24) ? 1820 :
    (video_mode_fps == 25) ? 1755 :
    (video_mode_fps == 30) ? 1456 :
    (video_mode_fps == 50) ?  879 :
    (video_mode_fps == 60) ?  728 :
    -1 ;
    
    int a = reg_override_fps(reg, timerA, timerB, old_val);
    if (a) return a;
    
    switch (reg)
    {
            /* raw resolution (end line/column) */
            /* X: (3840+140)/8 + 0x18, adjusted for 3840 in raw_rec */
        case 0xC0F06804:
            return (old_val & 0xFFFF0000) + 0x20A + (YRES_DELTA << 16);
    }
    
    return reg_override_common(reg, old_val);
}

static inline uint32_t reg_override_fullres_lv(uint32_t reg, uint32_t old_val)
{
    switch (reg)
    {
        case 0xC0F06800:
            return 0x10018;         /* raw start line/column, from photo mode */
            
        case 0xC0F06804:            /* 1080p 0x528011B, photo 0xF6E02FE */
            return (old_val & 0xFFFF0000) + 0x2FE + (YRES_DELTA << 16);
            
        case 0xC0F06824:
        case 0xC0F06828:
        case 0xC0F0682C:
        case 0xC0F06830:
            return 0x312;           /* from photo mode */
            
        case 0xC0F06010:            /* FPS timer A, for increasing horizontal resolution */
            return 0x317;           /* from photo mode; lower values give black border on the right */
            
        case 0xC0F06008:
        case 0xC0F0600C:
            return 0x3170317;
            
        case 0xC0F06014:
            return (video_mode_fps > 30 ? 856 : 1482) + YRES_DELTA;   /* up to 7.4 fps */
    }
    /* no need to adjust the black bar */
    return reg_override_HEAD34(reg, old_val);
}

/* just for testing */
/* (might be useful for FPS override on e.g. 70D) */
static inline uint32_t reg_override_40_fps(uint32_t reg, uint32_t old_val)
{
    switch (reg)
    {
        case 0xC0F06824:
        case 0xC0F06828:
        case 0xC0F0682C:
        case 0xC0F06830:
        case 0xC0F06010:
            return 0x18F;
            
        case 0xC0F06008:
        case 0xC0F0600C:
            return 0x18F018F;
            
        case 0xC0F06014:
            return 0x5DB;
    }
    
    return reg_override_bits(reg, old_val);
}

/* ===== B1017 — IDENTITA PRO JEDNORÁZOVÉ COMMITY UVNITŘ REKONFIGURACE ==============
 * Změřeno na běhu 18:48: `c13 seen=2 subs=0`, `a00c s/s=0/0` — obojí propadlo TÝMŽ
 * hradlem `shamem_read(0xC0F06804) == 0x0962011B`. Ten registr se totiž commituje
 * UVNITŘ téže rekonfigurace, takže v okamžiku, kdy jde `C0F13068`, ještě nemusí být
 * nastavený. V běhu 17:56 to vyšlo (`subs=6`) jen náhodou: tam se na 1x3 přepínalo
 * ZA BĚHU LV, takže se počet přepisoval až při pozdější rekonfiguraci, kdy už readout
 * dávno žil. Tady byl 1x3 živý od startu LV (`B986chg` jediný flip @11082) ⇒ minulo se.
 * Je to táž past jako `lv_dispsize` (B816) — jen o patro vedle: **živá hodnota nesmí být
 * identitou pro zápis, který se stane dřív, než ta hodnota vznikne.**
 *
 * `b1017_ro_live` = „náš 1x3 readout už v tomhle sezení LV šel ven" — nastavuje se PŘÍMO
 * v `reg_override_1x3()` v okamžiku, kdy vracíme 1x3 hodnotu pro `C0F06804`, tedy uvnitř
 * té rekonfigurace. Mimo LV se maže, aby další sezení začalo čisté.
 * `b1017_ro_hits` = kolikrát (jen do BBOXu, ať je vidět, že se to vůbec děje).
 * Souvisí: [[project_fov_zisk_zmeren_2026_08_23]] · [[HANDOFF_B1014_KOHERENTNI_SADA]] §3 */
volatile int b1017_ro_live = 0;
volatile int b1017_ro_hits = 0;
/* B1026 — jednorázová žádost o Bilalův zoom-bounce po ustálení naší sady (viz blok v tasku) */
volatile int b1026_req = 0, b1026_done = 0;
/* ===== B1032 — „TOHLE JE NAS BOUNCE" ==============================================
 * Zmereno B1031 (beh 20:53), po dekodovani prekryvajicich se poli:
 *     t=2837  case-2 zprava (1152x768)  pri 6804 = 0x566  (x5)
 *     t=3130  nase case-3 zprava        pri 6804 = 0x528  (nativni 3x3)
 *     t=11280 case-2 zprava (1152x768)  pri 6804 = 0x566  (x5)   <- TA, co stavi SIZE
 *     t=11573 nase case-3 zprava        pri 6804 = 0x962  (nas readout)
 * ⇒ Obe case-2 zpravy chodi v **x5 fazi**, ne v nativni 3x3 — proto hradlo B1030
 * (`6804 == 0x0528011B`) nikdy nevystrelilo. A ta druha (11280) je v **x5 NOZE naseho
 * vlastniho zoom-bounce** v `crop_rec_polling_cbr` (1 -> 5 -> 1).
 * ⇒ Jedina identita, ktera ji spolehlive odlisi od startovni (2837), neni zadny registr,
 * ale **vedomi, ze bounce delame prave my**. Ten priznak crop_rec ma zadarmo. */
volatile int b1032_bnc = 0;
volatile int b1072_skipped = 0;   /* B1072 */
/* ===== B1080 — TATAZ konstanta jako v cam_dump ================================
 * B1079 (`id=1079`, TV=1274 = nativni vyska): `LVBUF: LIVE chg=87` + `bad=1`
 * ⇒ **cela koherentni sada pri NATIVNI vysce TECE**. Sada tedy displej nezabiji —
 * zabiji ho VYSKA: konzument 1169 radku nedostane, protoze je nikdo nevyrabi.
 * Zbyle `bad=1` (`38024h`) melo zdroj tady v crop_rec (natvrdo `1169u`).
 * Obe moduly ted jedou z jedne konstanty; mezi koly se meni JEN ona. */
/* B1087 (2026-08-25): 1169, aby POCET sedel na CH19 `yb`. Obe pole jsou „pocet-1"
 * (nativ: CH19 yb=0x923=2339 ⇒ 2340 radku; C0F13068 hi16=0x923 taktez). Pri 2:1
 * decimaci se prenese 2340/2 = 1170 radku ⇒ obe hodnoty = 1169.
 * B62: nebezpecny smer je `CH19 < pocet` — proto MUSI byt stejne. */
#define B1079_TV 1169
volatile int b1038_seen = 0, b1038_mask = 0;   /* B1038 — proc x5 davka neprosla */
volatile int b1039_any = 0;                    /* B1039 — kolikrat 6804 vubec */
volatile uint32_t b1039_vals[4] = {0,0,0,0};
volatile int b1032_cnt = 0;
static inline uint32_t reg_override_1x3(uint32_t reg, uint32_t old_val)
{
    /* B915 — VALUE-KEYED x5 batch catch. The B914 trace timed the entry and settled the last
     * unknown (times are ms from the trace start):
     *   1,1,p1,a3,07/07,962011b@22780   armed, still X1 - and X1 ALREADY runs the 1x3 readout
     *   1,1,p1,a3,07/07,56601eb@36250   <-- the x5 sensor batch goes out while ds STILL READS 1
     *   5,5,p2,a3,07/07,56601eb@36930   only now does lv_dispsize flip to 5 (engage fires)
     *   5,5,p2,a3,17/17,962011b@38124   our override finally lands - one whole reconfigure late
     *   ... 13/07, 17/17, 07/17, 07/07 ...
     *   5,5,p2,a3,17/07,962011b@42700   wedged: APP never gets bit 0x10 again
     *   5,5,p9,a3,17/07,962011b@58230   phase-2 verify timed out (it needs 20 CONSECUTIVE ticks
     *                                   with REQ==APP, and the semaphore never rests that long)
     * So the x5 reconfigure is built with the NATIVE readout, and our 1904 readout is forced on
     * top of it afterwards - 1904-wide data into a 1152-configured pipeline, which is why the
     * YUV stage (APP bit 0x10) can never complete. The mirror image of the B910/B913 trap:
     * geometry-before-readout stalls the entry, readout-before-geometry stalls the YUV stage.
     * Both halves have to flip in the SAME reconfigure, so the override must catch the batch by
     * its VALUE (the x5-native words) instead of waiting for lv_dispsize to say 5.
     * engio_vidmode_ok already admits this batch (B841), so only this gate was in the way. */
    /* ===== B1036 — VARIANTA A: NAS 1x3 READOUT I V x5 NOZE BOUNCE ==================
     * Zmereno B1035 (beh 21:17): hradlo uz trefuje spravnou case-2 zpravu (`adopt=1`,
     * `fe0` jen u te druhe), a PRESTO Err70 — protoze u OBOU case-2 zprav je `ro566`,
     * tedy **case-2 zprava se na 5D3 emituje vzdy, kdyz je senzor v x5**. Prepsat ji na
     * 1904x1169, kdyz senzor dodava x5, rozbije x5 nohu a bounce se nevrati.
     * Na X1 noze zadna case-2 zprava neprijde ⇒ `C0F11394` je v X1 nedosazitelny
     * (B1021: 166 zapisu bez ucinku). Cela X1 vetev pro SIZE je vycerpana.
     * ⇒ Jedina koherentni cesta: **srovnat SENZOR se zpravou**, ne naopak. Po dobu
     * naseho bounce (`b1032_bnc`) vracet nas 1x3 readout i do x5 davky — presne to, co
     * uz umi vetev `x5_1x3_arm >= 3` (B860(b)/B906: verbatim x1-1x3 readout v x5 DRZEL
     * a topologie se scalerem nespadla). Pak je zprava 1904x1169 koherentni s tim, co
     * senzor opravdu dava, v OBOU nohach.
     * user 2026-08-23: „prvne A". Souvisi: [[project_digic5_crop_is_x5_pipeline_2026_08_16]] */
    if (b1037_x5ro() && crop_preset == CROP_PRESET_1x3)
    {
        switch (reg)
        {
            case 0xC0F06804: if (old_val == 0x056601EB) {
                                 b1017_ro_live = 1; b1017_ro_hits++;   /* B1017 */
                                 return 0x0962011B;
                             } break;
            case 0xC0F0713C: if (old_val == 0x00000566) return 0x0000094A; break;
            case 0xC0F06014: if (old_val == 0x00000613) return 0x00000A27; break;
            case 0xC0F06008:
            case 0xC0F0600C: if (old_val == 0x02050205) return 0x01800180; break;
            case 0xC0F06010: if (old_val == 0x00000205) return 0x00000180; break;
        }
    }
    /* B829 — in native x5, DO NOT force the x1 sensor timing (RAW_V=2402). B828 test +
     * user insight: CENTER_Z holds mi1=5 (X5 develop entry, clean) but our 1x3-x5 falls to
     * mi1=1 (X1 entry -> split -> ghosting) because reg_override_1x3 forces x1 RAW_V so the
     * develop thinks it's x1. Skip the timing override in x5 -> native x5 timing stands ->
     * develop picks mi1=5 like CENTER_Z. cmos_hook still applies the 1x3 readout. */
    if (lv_dispsize != 1)
    {
        /* B840 — was `x5_1x3_arm && lv_dispsize == 5`: the x1 timing block below (RAW_V=2402
         * etc.) also fired UNARMED in x5/x10 (manual zoom with the 1x3 preset active) = the
         * same unarmed-freeze path as the cmos else-branch. x1 timing never belongs outside x1. */
        if (x5_1x3_arm >= 3 && lv_dispsize == 5)
        {
            /* B841 — WIDTH BLOCK step 1 (recon-first): full-width-binned DFE framing in x5.
             * C0F06804 = (RAW_V<<16)|RAW_H-code. Per-mode empirical lo table (XCM/X5FW proven):
             * x1 3x3 AND x1 1x3 both = 0x11B (full-width 3:1-binned 1904), x5 center = 0x1EB
             * (unbinned 3744). 0x11B is the PROVEN full-width-binned framing code; keep x5
             * native V (0x566=1382, no timing risk). Pair with cmos var 9 (0x10E = full-width
             * readout bit). Everything downstream is left native ON PURPOSE — this build
             * measures what follows the 6804 batch on its own (develop/g_config recompute)
             * before we patch the rest of the §1 set. */
            /* B849 — ROM-LAW-CORRECT binned block. ROM table 0xFFA24718 proved 6804-lo and
             * TimerA are BOUND: binned lo=0x11B ⇔ TimerA=0x1b7 (block 0, 1080p 24/30p); x5
             * lo=0x1EB ⇔ TimerA=0x205. B841/844 froze because they set binned lo=0x11B but left
             * TimerA at x5 0x205 / my guessed 0x180 — a mix of two blocks = a mode Canon doesn't
             * know = lockup (exactly Bilal's "this race condition locks up LiveView"). Now BOTH
             * halves are the binned pair: lo=0x11B WITH TimerA=0x1b7. RAW_V stays x5 (hi=0x566,
             * display expects that height) so TimerB (6014) stays native x5 too — RAW_V unchanged
             * → frame timing unchanged. This is x5-height with a coherent BINNED readout clock,
             * the closest single consistent mode to "1x3 over binned base displayed at x5".
             * Pairs with cmos var 11 (0x40E, column-bin bit 0x400). TimerA 0x1b7 = 5D3
             * default_timerA[0/2]=440-1 (24/30p), matches ROM block 0. */
            /* B860 — VERBATIM x1-1x3 readout block (Bilal-faithful). B849/B859 forced a chimera
             * (x5 hi 0x566 + binned lo 0x11B) = a mode that exists nowhere → Canon reclassified
             * (te2 df74, scaler OFF) or tore LV down (ds=10). Bilal's 1X3 presets are complete
             * per-model constant blocks with RAW_H small / RAW_V full-height (e.g. 0x19A x 0xA06)
             * — exactly the shape of OUR proven x1-1x3 block (records for months). So replay that
             * block verbatim: 2402 x 1904-binned + its own timers. Pairs with cmos variant 12. */
            switch (reg)
            {
                case 0xC0F06804: return 0x0962011B;   /* RAW_V=2402 full height, lo=0x11B binned 1904 */
                case 0xC0F0713C: return 0x94A;
                case 0xC0F06014: return 0xA27;        /* TimerB 2600 (x1-1x3 proven, TMG recon) */
                case 0xC0F06008:
                case 0xC0F0600C: return 0x1800180;    /* TimerA 0x180 (x1-1x3 proven pair to lo 0x11B) */
                case 0xC0F06010: return 0x180;
            }
        }
        return reg_override_bits(reg, old_val);
    }

    switch (reg)
    {
        case 0xC0F06804:
            /* B1017 — tady jde náš 1x3 readout ven (X1 větev). Označit rekonfiguraci
             * jako naši DŘÍV, než se hodnota vůbec commitne. */
            b1017_ro_live = 1; b1017_ro_hits++;
            return (set_25fps && ratios) ? 0x8d6011b + reg_6804_width + (reg_6804_height << 16):
        (set_25fps && !ratios) ? 0x8f8011b + reg_6804_width + (reg_6804_height << 16):
        (!set_25fps && !ratios) ? 0x962011b + reg_6804_width + (reg_6804_height << 16):
        0x93a011b + reg_6804_width + (reg_6804_height << 16);
        case 0xC0F0713c:
            return (set_25fps && ratios) ? 0x8d6 + reg_713c:
        (set_25fps && !ratios) ? 0x8f8 + reg_713c:
        (!set_25fps && !ratios) ? 0x94a + reg_713c:
        0x93a + reg_713c;
            
        case 0xC0F06014:
            return set_25fps ? 0x9bd + reg_6014: 0xa27 + reg_6014;
        case 0xC0F06008:
        case 0xC0F0600C:
            return 0x1800180 + reg_6008 + (reg_6008 << 16);
        case 0xC0F06010:
            return 0x180 + reg_6008;
    }
    
    return reg_override_bits(reg, old_val);
}

static inline uint32_t reg_override_anamorph_fullres(uint32_t reg, uint32_t old_val)
{
    switch (reg)
    {
        case 0xC0F06804:
            return 0xeee011b + reg_6804_width + (reg_6804_height << 16); /* 1920x3240(perfect 1920x1080) */
            
        case 0xC0F0713c:
            return 0xeee + reg_713c;
            
        case 0xC0F06014:
            return 0x103a + reg_6014;
        case 0xC0F06008:
        case 0xC0F0600C:
            return 0x1800180 + reg_6008 + (reg_6008 << 16);
        case 0xC0F06010:
            return 0x180 + reg_6008;
    }
    
    return reg_override_bits(reg, old_val);
}

static inline uint32_t reg_override_mv1080_mv720p(uint32_t reg, uint32_t old_val)
{
    
    switch (reg)
    {
        case 0xC0F06014: return 0x5e7 + reg_6014;
        case 0xC0F0600c: return 0x18c018c + reg_6008 + (reg_6008 << 16);
        case 0xC0F06008: return 0x18c018c + reg_6008 + (reg_6008 << 16);
        case 0xC0F06010: return 0x18c + reg_6008;
            
        case 0xC0F0713c: return 0x51d + reg_713c;
        case 0xC0F07150: return 0x4c3 + reg_7150;
    }
    return reg_override_bits(reg, old_val);
}

static inline uint32_t reg_override_x3(uint32_t reg, uint32_t old_val)
{
    return reg_override_bits(reg, old_val);
}

static inline uint32_t reg_override_fps_nocheck(uint32_t reg, uint32_t timerA, uint32_t timerB, uint32_t old_val)
{
    /* hardware register requires timer-1 */
    timerA--;
    timerB--;
    
    switch (reg)
    {
        case 0xC0F06824:
        case 0xC0F06828:
        case 0xC0F0682C:
        case 0xC0F06830:
        case 0xC0F06010:
        {
            return timerA;
        }
            
        case 0xC0F06008:
        case 0xC0F0600C:
        {
            return timerA | (timerA << 16);
        }
            
        case 0xC0F06014:
        {
            return timerB;
        }
    }
    
    return reg_override_bits(reg, old_val);
}

static inline uint32_t reg_override_zoom_fps(uint32_t reg, uint32_t old_val)
{
    /* attempt to reconfigure the x5 zoom at the FPS selected in Canon menu */
    int timerA =
    (video_mode_fps == 24) ? 512 :
    (video_mode_fps == 25) ? 512 :
    (video_mode_fps == 30) ? 520 :
    (video_mode_fps == 50) ? 512 :  /* cannot get 50, use 25 */
    (video_mode_fps == 60) ? 520 :  /* cannot get 60, use 30 */
    -1 ;
    int timerB =
    (video_mode_fps == 24) ? 1955 :
    (video_mode_fps == 25) ? 1875 :
    (video_mode_fps == 30) ? 1540 :
    (video_mode_fps == 50) ? 1875 :
    (video_mode_fps == 60) ? 1540 :
    -1 ;
    
    switch (reg)
    {
        case 0xC0F06804:
            return (video_mode_fps == 25) ?  0x6b001eb + reg_6804_width + (reg_6804_height << 16): 0x70001eb + reg_6804_width + (reg_6804_height << 16);
            
        case 0xC0F0713c:
            return (video_mode_fps == 25) ? 0x6b0 + reg_713c: 0x700 + reg_713c;
    }
     
    return reg_override_fps_nocheck(reg, timerA, timerB, old_val);
}


static inline uint32_t reg_override_zoom_fps_33k(uint32_t reg, uint32_t old_val)
{
    int timerA = 472 + reg_6008;
    int timerB = 2121 + reg_6014;
    
    // experimenting with expanding width and real time preview
            EngDrvOutLV(0xc0f383d4, 0x81448145 + reg_83d4);
            EngDrvOutLV(0xc0f383dc, 0x845c8270 + reg_83dc);
            EngDrvOutLV(0xC0F38024, 0x5630357 + reg_8024);
        
    switch (reg)
    {
        case 0xC0F06804:
            return 0x76a01c3 + reg_6804_width + (reg_6804_height << 16);

        case 0xC0F0713c:
            return 0x76a + reg_713c;
    }
    
    return reg_override_fps_nocheck(reg, timerA, timerB, old_val);
}

static int engio_vidmode_ok = 0;

static void * get_engio_reg_override_func()
{
    uint32_t (*reg_override_func)(uint32_t, uint32_t) =
    (crop_preset == CROP_PRESET_3X)         ? reg_override_x3     : /* fixme: corrupted image */
    (crop_preset == CROP_PRESET_3X_TALL)    ? reg_override_3X_tall    :
    (crop_preset == CROP_PRESET_3x3_1X_50p)     ? reg_override_3x3_50p   :
    (crop_preset == CROP_PRESET_3x3_1X_60p)     ? reg_override_3x3_60p   :
    (crop_preset == CROP_PRESET_3x3_1X_45p) ? reg_override_3x3_45p    :
    (crop_preset == CROP_PRESET_3x3_1X_48p) ? reg_override_3x3_48p    :
    (crop_preset == CROP_PRESET_3K)         ? reg_override_3K         :
    (crop_preset == CROP_PRESET_4K_HFPS)    ? reg_override_4K_hfps    :
    (crop_preset == CROP_PRESET_UHD)        ? reg_override_UHD        :
    (crop_preset == CROP_PRESET_40_FPS)     ? reg_override_40_fps     :
    (crop_preset == CROP_PRESET_FULLRES_LV) ? reg_override_fullres_lv :
    (crop_preset == CROP_PRESET_CENTER_Z)   ? reg_override_zoom_fps   :
    (crop_preset == CROP_PRESET_33K)        ? reg_override_zoom_fps_33k   :
    (crop_preset == CROP_PRESET_1x3)        ? reg_override_1x3 :
    (crop_preset == CROP_PRESET_anamorph_fullres)  ? reg_override_anamorph_fullres :
    (crop_preset == CROP_PRESET_mv1080_mv720p)    ? reg_override_mv1080_mv720p  :
    0                       ;
    return reg_override_func;
}

/* v182 EngDrvOut_hook — port from Bilal crop_rec.c:3569.
 * Hook fires BEFORE Canon's EngDrvOut function executes. We modify regs[1]
 * (the value being written) for our 28 mode-dep regs to force x5 values
 * even when Canon is in x1 mode. Fixes the "Canon writes 42014 per-frame
 * faster than our polling can override" problem from v181 log 008. */
static void FAST EngDrvOut_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    extern int eeko_override;
    v182_hits++;
    /* v189 mode 11 — substitute Canon's per-frame 3B0xx writes with stretched
     * values. Without this the polling-EngDrvOutLV approach loses race
     * (Canon writes 24Hz vs our poll 10Hz). Hook intercepts Canon's writes
     * at SOURCE → every Canon-emitted write carries our values. */
    if (eeko_override == 3
        && lv && !RECORDING
        && CROP_PRESET_MENU == CROP_PRESET_1x3
        && lv_dispsize == 1)
    {
        uint32_t reg = regs[0];
        uint32_t* val = &regs[1];
        /* v194 — 3B baseline + per-toggle extension.
         * 1.5× H stretch — Pv=0x04F9, Ph_s=0x0B28
         * 3B0xx always substituted; toggles via separate ON/OFF menu items. */
        switch (reg)
        {
            case 0xC0F3B054: *val = 0x04FF0B2F; v182_subst++; break;
            case 0xC0F3B070: *val = 0x04FF0B7F; v182_subst++; break;
            case 0xC0F3B074: *val = 0x04F90B7F; v182_subst++; break;
            case 0xC0F3B028:
                if (test_3B028) { *val = 0x00000020; v182_subst++; }
                break;
            case 0xC0F08578:
                if (test_08578) { *val = 0x00000000; v182_subst++; }
                break;
            case 0xC0F3B0DC:
                if (test_3B0DC) { *val = 0x030404D3; v182_subst++; }
                break;
        }
    }
    /* v202 — source-side substitution for 3B0xx. Polling lost race vs Canon
     * (24Hz Canon writes vs 10Hz polling). Hook fires INSIDE Canon's EngDrvOut
     * → guaranteed substitution at write moment. Activates with bilal_g3B
     * (matches polling activation condition). Uses live slider values. */
    else if (eeko_override == 1
             && bilal_g3B
             && lv && !RECORDING
             && CROP_PRESET_MENU == CROP_PRESET_1x3
             && lv_dispsize == 5)
    {
        uint32_t reg = regs[0];
        uint32_t* val = &regs[1];
        const uint32_t V_n = 0x0309;
        const uint32_t H_n = 0x0488;
        uint32_t V = (bilal_v_stretch >= 90 && bilal_v_stretch <= 130)
                     ? (V_n * bilal_v_stretch) / 100 : V_n;
        uint32_t H = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                     ? (H_n * bilal_h_stretch) / 100 : H_n;
        uint32_t VP = bilal_v_pad;
        uint32_t HP = bilal_h_pad;
        switch (reg)
        {
            case 0xC0F3B054:
                *val = ((V + 0x6 + VP) << 16) + H + 0x07 + HP;
                v182_subst++;
                break;
            case 0xC0F3B070:
                *val = ((V + 0x6 + VP) << 16) + H + 0x57 + HP;
                v182_subst++;
                break;
            case 0xC0F3B074:
                *val = ((V       + VP) << 16) + H + 0x57 + HP;
                v182_subst++;
                break;
            case 0xC0F3B0DC:
                *val = ((V       + VP) << 16) + H + 0x4F + HP;
                v182_subst++;
                break;
        }
    }
}

/* B97 fwd decls — definitions live in the B95 E24 block below */
extern volatile int e24_arm;
extern volatile uint32_t e24_lst_hits, e24_lst_subs;

/* BUILD 741 (2026-08-04) — HIV develop-ingest window raise (producer half of the
 * coherent uncrop set). Display-side letterbox is CLOSED (B736-740: any device out
 * != 480 stalls the TFT LV pacing, even Canon's own 404), so the desqueeze must be
 * born in CONTENT upstream, with every downstream count native:
 *   E24 redirect (B97, proven holds)      -> darkframe buffer with capacity (0x4188F800)
 *   C0F26810 size high16 1317 -> target   -> darkframe correction covers the raise
 *   C0F08184 0x525(1317) -> target        -> develop ingests more capture rows
 *   dev_dec_arm=3 (B61/B84, proven holds) -> CH19+C0F13068 2:1 => develop out 1169 rows
 *   B84 readwin match (+0x46=1169)        -> develop expects exactly what CH19 delivers
 * => full-FOV content 1169 rows inside the native 1274 emission = flow-law safe
 * (producer >= consumer at every link), record untouched (CH04 raw independent).
 * Both new substitutions are VALUE-MATCHED (only the native 1317 forms are replaced)
 * on the same engio list walker as B97 — static ROM tbl 0x0095c028 commits this way.
 * hivw_arm: 0=off, 1=log-only (count sightings), 2=1600, 3=2000, 4=2339 (full).
 * ORDER (Bilal): E24=1 FIRST, then hivw, then dev_dec=3. [[project_develop_ingest_gate_c0f08184_2026_07_03]] */
/* B744 addendum — B741 verdict: commit path = LIST ✓, but the raise never HELD:
 * subst fired once (lst184 6/1) and a later commit re-wrote native 0x525 — the
 * one-shot SetPreproPath commit races lv_dispsize during the zoom-bounce return
 * (B78 lesson), so the ds==1 gate misses the real commit. Also C0F26810 is NOT
 * engio at all (0 sightings both paths) => it is the EDMAC#24 (ch 0x18) size,
 * raised in cam_dump setedmac_hook instead. B744: (a) sighting ring logs the
 * gate context (ds/preset) of EVERY 0xC0F08184 commit -> derive the race
 * empirically; (b) arm=5 = value-match subst WITHOUT the ds gate (preset gate
 * kept; 0x525 only exists as the 1317 window value). */
volatile int hivw_arm = 0;
volatile uint32_t hivw_seen_184 = 0, hivw_subs_184 = 0;
/* B810 — Bilal FRONT-END coherent set (ported method, not values). Bilal's
 * reg_override keys the develop window + HeadTimers off RAW_V; on the 5D3 the
 * sensor already reads full (RAW_V=2402 = C0F06804 hi16 0x0962, measured 1x3 X1),
 * so we substitute the DOWNSTREAM group Bilal derives from it, COHERENTLY at the
 * engio commit (FUN_00290F98). The one coordination we never had: C0F0713C
 * (HeadTimer = freeze cap) raised WITH C0F08184 — raising the window alone froze
 * (B806-809); Bilal's comment: "image freeze above X because of HeadTimer".
 * 5D3 back-end (desqueeze) = EEKO, recomputed from g_config downstream — NOT set
 * here (that's the EOS-M C0F11Bxx scaler which does not exist on 5D3). This block
 * = the complete UPSTREAM half; EEKO derives the display. Gate 1x3 X1. */
volatile int      bilal_fov_arm  = 0;    /* 0=off 1=force full-FOV front-end */
volatile uint32_t bilal_fov_hits = 0, bilal_fov_subs = 0;
volatile uint32_t bilal_fov_last184 = 0, bilal_fov_last713 = 0;
/* B875 — EDMAC#9 vertical (Bilal height-recover "make-room" knob). Found 2026-08-18
 * ([[project_edmac9_found_5d3_2026_08_18]]): channel 9 SetEDmac, vertical line-count =
 * geom-struct +0x20 (live native ya=0x437=1079). Bilal raises EDMAC_9_Vertical +
 * C0F08184 ABOVE RAW_V to recover preview height when width is increased; without it
 * the raise corrupts RAW → rec4 reject (B807 wall, but that was WITHOUT EDMAC#9).
 * Consumed by cam_dump setedmac_hook chan==9 (edit gp+0x20 before the MMIO write =
 * proven doctrine, NOT direct MMIO which failed "DMA corrupt"). Default 0 = recon-only
 * (chsnap[9] already logs native ya per-mode). Raise is a MEMBER of the coherent
 * develop-ingest set (with e24 make-room + C0F08184 + C0F38024), never single-reg. */
volatile int      ved9_arm = 0;          /* 0=off/recon 1=raise ya */
volatile int      ved9_ya  = 1274;       /* target vertical line count (staged; native 1079) */
volatile uint32_t ved9_seen = 0, ved9_subs = 0, ved9_nat = 0;
#define BILAL_RAW_V 2402u                /* 5D3 native C0F06804 hi16 (0x0962) */
/* B920 — Bilalův height-recover, poprvé v x5. Z jeho kódu (magiclantern_bilal/crop_rec.c):
 *   case 0xC0F08184: return (RAW_V - 1) + Preview_V_Recover;  // "used to exceed vertical preview limit"
 *   MEM(EDMAC_9_Vertical_1/2) = (RAW_V - 1) + Preview_V_Recover;
 * a `EDMAC_24_Redirect` MUSÍ být dřív, jinak se raw poškodí. Celé je u něj gated
 * `PathDriveMode->zoom == 5`. Naše dosavadní infrastruktura byla naopak vázaná na X1
 * (e24 `lv_dispsize == 1`, hivw val-match `0x525` = X1 okno) — proto se Bilalův režim
 * u nás nikdy netestoval (a proto verdikt B807 „rec4 odmítá >1317" platí jen pro X1). */
CONFIG_INT("crop.b950rec", bilal_recover_cfg, 0);
volatile int bilal_recover = 0;   /* Bilalovo "Preview_V_Recover" (u něj 22/171/284/820) */
/* B924 — BISEKCE. ROM ukázal, že zápis SIZE (`FUN_01e0f8b2` v ocasu reconfigure) NENÍ ničím
 * podmíněný → když SIZE zůstává na X1 hodnotě, tělo reconfigure v armovaném x5 vůbec nedoběhne.
 * Nearmovaný x5 doběhne (SIZE = 1152×768). A B913 neaplikoval ŽÁDNÝ z našich 1904 nároků a
 * stejně skončil `req=13/07` → viník je nejspíš v samotném armu, ne v geometrii.
 * Proto kumulativní úrovně: hledá se PRVNÍ, po které přestane `req` dosedat. */
volatile int b924_level = 0;   /* APLIKOVANÁ úroveň — mění se JEN na commit (viz b925 níže) */
/* B925 — oprava ovládání testu (user 2026-08-20): „když projíždím menu, tak se ty položky rovnou
 * aplikují" a „když něco změním, musím do LV 1, vypnout položku, pak 2× menu pro LV reinit".
 * Obojí je vada návrhu, ne testu: sub-gaty četly úroveň ŽIVĚ, takže scrollování přes 5/6/7
 * stihlo zapsat te2 i payload, a nic to pak neuklidilo. Nově:
 *   `b925_level` = jen VÝBĚR (nedělá vůbec nic, dá se jím projíždět),
 *   `b925_apply` = OFF→ON zapíše výběr do `b924_level` a teprve tím se cokoli aplikuje;
 *                  ON→OFF všechno odzbrojí, VRÁTÍ te2 i buffer patch a samo vyžádá LV reinit.
 * Tím odpadá i ruční „2× menu": bounce si vyžádáme sami. */
volatile int b925_level = 0;   /* ponecháno kvůli weak-linku z cam_dump */
volatile int b925_apply = 0;
/* B927 — 7 SAMOSTATNÝCH POLOŽEK místo jednoho selektoru (user 2026-08-20).
 * Jedna položka = jedna úroveň, vzájemně exkluzivní (rostoucí hrana vypne ostatní), takže
 * projíždění menu nic neaplikuje a není co „commitovat". Mezi testy dělá user stejně studený
 * start, takže se neřeší rollback — jen se pozná, KTERÁ položka byla zapnutá.
 * Každý běh si kamera archivuje do vlastního `cam_logs/old-*`, takže 7 běhů = 7 čistých sad. */
volatile int b927_on[14] = {0};   /* index 1..13 */
/* B928 — po bisekci (2026-08-20): úrovně 1-4 jsou ZDRAVÉ (`11394 = 2ff047f` = tělo reconfigure
 * doběhlo, včetně plného verbatim readoutu `6008=1800180 6014=a27 713c=94a`), **první rozbití je
 * úroveň 5 = te2 klon** (`11394 = 4f9047f` = V z našeho deskriptoru, H nativních 1152, `1a00c`
 * nativní → nekoherence → fp-stall). Kumulativní design ale znamená, že 6 a 7 nesou te2 s sebou,
 * takže payload ani recover se nikdy netestovaly BEZ něj. Proto dvě nekumulativní varianty. */
volatile int b928_f_buffer = 0, b928_f_cmos = 0, b928_f_readout = 0;
volatile int b928_f_te2 = 0, b928_f_payload = 0, b928_f_recover = 0, b928_f_ratio = 0;
/* B930 — po výsledku 8 vs 9 (2026-08-20): payload cesta (8) = Err70, ale **poměr scaleru (9)
 * PŘEŽIL** a propsal se (`11acc=10003`). Osmička ale měnila naráz H i V payloadu a k tomu
 * V rodinu g_configu — jeden velký skok. Proto menší kroky: jen H, a pak H + poměr. */
volatile int b928_f_pay_h = 0;   /* payload: JEN inH (žádné V, žádné g_config zápisy) */
/* B931 — položka 10 dala POPRVÉ skutečný obraz v x5 s plnou šířkou (1A00C = 2ff076f = 1904×768,
 * nativní scaler, `ph=4`, žádný Err70). Zbývající artefakt = vodorovné trhání, a v dumpu je vidět
 * proč: `11394 = 4f9076f` (V=1274) vs `1a00c = 2ff076f` (V=768) → konzument čeká víc řádků, než
 * producent píše. Tahle varianta srovná obě V na 768. */
volatile int b928_f_pay_v768 = 0;
/* B935 — v běhu položky 12 je v dumpu `TE2SEL: sel=df74 mi=5/4 selOut=0/0`: selektor sedí na
 * DÍŘE (5,4), která je celá nulová (ROM fakt F3/F4 z 2026-08-19: majory 4/5/6 minor 4 = 232 nul,
 * a `mi=5/4` v x5 se objevuje přesně v každém mrtvém běhu). Když se te2 vůbec nedotýkáme
 * (položky 10-12), díra zůstane prázdná → neplatný deskriptor → job nemá podle čeho běžet.
 * Tohle je JEDINÝ te2 zápis, který má smysl: zaplnit díru KOPIÍ NATIVNÍ (5,0) — žádná cizí
 * geometrie, žádný klon z (1,4), jen aby slot nebyl prázdný. */
volatile int b928_f_holefill = 0;
/* B938 — ZDRŽET aplikaci 1x3 po startu LV (user 2026-08-20: „ještě chvíli před nastavením je tam
 * správný poměr, celý obraz… před aplikováním 1x3 přidej delay, během toho udělej dump, a pak
 * uvidíš, jak má obraz vypadat"). Držíme `crop_preset = 0` prvních N sekund LV, takže běží
 * nativní 3x3 1080p; cam_dump si v tom okně stihne referenční snímek 'B'. Po vypršení se preset
 * nasadí normálně. Referenci a 1x3 tak máme ze STEJNÉHO běhu i stativu. */
volatile int b938_delay_s = 0;   /* B940: per-LV delay VYPNUT (dělal kaleidoskop) */
/* B940 — GRACE PO STARTU ML (user 2026-08-20: „C je taky stretch, po přidání tvého delaye se
 * objevil kaleidoskop. Chtělo by to hned po nastartování ML, dát ten delay ještě před tím, než
 * se spustí konfigurace módu.").
 * Dva poznatky, které to mění:
 *  1. I `C`/`B` snímky s nativním `6804=0528011B` jsou podle uživatele **stretch** → registr sice
 *     hlásí nativní readout, ale crop_rec už má nainstalované CMOS/ADTG/engio hooky a konfiguraci
 *     stihne ovlivnit. Skutečně stock referenci dostaneme jen tak, že modul chvíli NEDĚLÁ NIC.
 *  2. Per-LV delay (B938/B939) přepínal preset ZA BĚHU LV → překryv dvou obrazů = „kaleidoskop".
 * Proto: po startu ML se N sekund vůbec neinstalují hooky ani nenastavuje preset, a nasazení se
 * pak provede až když LV NEBĚŽÍ (tj. projeví se při dalším vstupu do LV, ne uprostřed něj). */
volatile int b940_grace_s = 5;   /* B941: user chce 5 s */
/* B945 — Bilalova height-recover sada v X1. Měření 2026-08-20 ukázalo, že náhled nese 1274 z 2340
 * řádků (54,6 %) a chybí spodních 45 % — a že defekt je v X1, ne v x5, kde jsme celý den zkoušeli.
 * Bilalovo pořadí: EDMAC#24 redirect PRVNÍ (jinak raw corruption), pak C0F08184 a EDMAC#9
 * nad skutečné RAW_V. Tady jen v X1 a jen v 1x3 presetu. */
volatile int b945_on = 0;
/* B947 — DRUHÁ POLOVINA Bilalova páru: POMĚR ve scaleru.
 * Měření 2026-08-20 (běh 18:31, položka B945 ON, poprvé bez kontaminace):
 *   aplikováno   : DVLP 08184=961 (2401), ed9s=8/2 ya=2401, e24 redirect proběhl, fs=0
 *   pipeline žije: req=07/07, LVBUF LIVE, 23,3 fp/s, žádný Err70, žádný CRASH
 *   downstream   : 11394 = 1a00c = 4f9076f, g144/g164/g188/g214 = 4fa, EQUAD outV=1274,
 *                  TE2SEL sel=cd54 selOut=1904/1274, scaler 11acc=0 11ac8=80000000
 *   obraz        : _R dump má duchy v levé části + pruh smetí dole (minulý běh čistý)
 * => ingest teď sype ~2400 řádků do cesty, která je celá 1274 a svisle NEPŘEVZORKOVÁVÁ
 *    (memory: entry (1,4) = 0x01E4CD54 má ratio 1/1 = bypass). Přebytek se vysype vedle
 *    = „disko". FOV nenaroste, protože zobrazovací okno je pořád 1904×1274.
 * Chybí tedy poměr: ROM FUN_0068b1f8 → out = (te2+0x50) × in / (te2+0x54).
 * EEKO (B871 decompile) bere out_H z payload +0x15c, out_V z +0x164, SIZE = ratio × in.
 *   mode 1 = jen poměr 1274/2402   (payload beze změny → test, co si scaler vezme sám)
 *   mode 2 = poměr + payload inV = 2402 → SIZE = 1274/2402 × 2402 = 1274 = VŠE downstream
 *            zůstává beze změny a mění se JEN to, odkud těch 1274 řádků je → plné FOV
 *   mode 3 = poměr 800/2402 + payload inV = 2402 → out 800 = pravý desqueeze (5712:2402)
 *   mode 4 = poměr 1274/2402 BEZ Bilalova páru (kontrola: utáhne to scaler sám?)
 * Zápis te2 jde SYNCHRONNĚ v cam_dump b4_hooku (B904: z tiku = hard hang). */
volatile int b947_mode = 0;   /* 0=OFF, 1..4 = varianty výše (čte cam_dump přes WEAK_READ) */
volatile int b947_pair = 1;   /* interní: má se armovat Bilalův pár? (mode 4 = ne)        */
/* ===== B950 — Bilalova height-recover (FOV) sada, tentokrát v x5 =====================
 * ROZHODNUTÍ USERA 2026-08-21: priorita je dostat do náhledu SPODEK, ne desqueeze.
 * Shrink, který B102 rozjel v X1, sedí ZA 1274-řádkovým YUV bufferem → zmenšil by už
 * oříznutý obraz. Scaler, co umí zmenšit PŘED ním, je rec4 develop scaler = žije v x5
 * (B80). V X1 develop žádnou vlastní V-decimaci nemá (07-28, multi-source).
 *
 * PROČ TEĎ, KDYŽ B920 SELHAL: B920 nepadl na substituci — ta je hotová a správně
 * klíčovaná HODNOTOU (`hv_match = (hivw_arm==7) ? 0x563 : 0x525`, case 7 bez
 * `lv_dispsize` gate). Padl na ARMOVACÍM bloku, který byl podmíněný `lv_dispsize == 5`,
 * takže se sada nikdy nestihla armovat před prvním x5 reconfigure. B950 proto armuje
 * UŽ V X1 a přechod do x5 nechává na prověřené 3.3K/CENTER_Z cestě (předehřátí pod
 * `gui_uilock` + finální `set_lv_zoom(5)`, crop_rec.c ~8340) — user 2026-08-21: „v 3.3K
 * to switchne mód samo bez probliknutí". B834 converge (develop entry mi1=5) platí dál.
 * Žádná nová zoom logika = žádný nový churn.
 *
 * Bilalovo pořadí (jeho komentář: bez redirectu se poškodí RAW):
 *   1) EDMAC#24 redirect  → `e24_arm = 3` (nový level: X1 i x5, aby na `lv_dispsize`
 *      nezáleželo — to nás shodilo u B915/B916/B920)
 *   2) `C0F08184 = (RAW_V-1) + bilal_recover` → `hivw_arm = 7` (val-match 0x563 = x5 okno)
 *   3) EDMAC#9 vertical `ya` = totéž       → `ved9_arm = 1`
 *   4) verbatim 1x3 readout v x5           → `x5_1x3_arm = 3` + cmos var 12 (bisekce L4 = zdravé)
 * `bilal_recover` = jeho "Preview_V_Recover" (empirický: 22/171/284/820) = menu knob na sweep. */
/* B956 — payload dims v x5 na 1904x2402 (viz block comment v cam_dump.c u `b956_pay`).
 * Samostatná položka, protože B950 základ (readout+ingest) je PROKÁZANĚ v pořádku a tohle je
 * jediný přidaný lever — kdyby se to slilo do jedné položky, nešlo by rozlišit, co selhalo. */
/* ===== B957 — ZAPLNIT DÍRU (5,4) V LESRSZ TABULCE ===================================
 * Běh 2026-08-22 (B956) ukázal příčinu Err70 černé na bílém:
 *   HANG.LOG: `ds=5 mi=5/4 selOutV=0` · BBOX: `TE2SEL sel=df74 mi=5/4 selOut=0/0`
 *   CRASH00 : TakeSemaphore(hAbortSem) @ EekoSsrawToYuvLvPath.c:617 = YUV job nedoběhl
 * Selektor sáhl na entry (5,4) = 0x01E4DF74, a ta je **celá nulová**. Ověřeno přímo v ROM
 * (`eeko_main.bin`, entry = 0x01E4DBD4 + (mi1-5)*0x488 + mi2*0xE8): minor 4 je „1x3" minor
 * a je vyplněný JEN u majoru 1 (X1). Majory 4/5/6 ho mají prázdný, protože Canon 1x3 v x5
 * nikdy nespouští — a my ho tam ženeme. Prázdný deskriptor ⇒ EEKO nemá co naprogramovat ⇒
 * job nedoběhne ⇒ abort semafor vyprší ⇒ Err70. B901 tohle už jednou potvrdil z druhé strany:
 * díru zaplnit ⇒ Err70 pryč.
 *
 * Mapa polí (diff (1,0) vs (1,4) vs (5,0) z ROM, 2026-08-22):
 *   +00/+04 out_H / padded out_H     +08/+0c out_V / padded out_V
 *   +28/+2c IN dims                  +30/+34 flagy: 1 = BYPASS, 0 = aktivní resize
 *   +38..+44 tapy                    +48/+4c poměr H     +50/+54 poměr V
 *   +b0/+bc = out_H / out_V znovu    +d0 = 3 u „1x3" minoru
 * (1,4) = 1904x1274, flagy 1, in dims 0, poměr 1/1  → BYPASS = proto je náhled v X1 ořez.
 * (5,0) = 1152x768,  flagy 0, in dims 1152/768, poměr 45/32, tapy 5/8 → JEDINÁ aktivní
 *         resize šablona v tabulce, takže se z ní kopírují tapy a zbytek.
 *
 * mód 1 = díry ← minor-0 téhož majoru (přesně B901, nic víc: izoluje Err70)
 * mód 2 = (5,4) ← aktivní shrink 1904x2402 → 1904x800 (FOV + desqueeze naráz; 800 protože
 *         5712:2402 = 2,378 a 1904/2,378 = 800,7 → čtvercové pixely, a je to pod zdí 1280)
 * Zápis JEN v X1 a jen když selektor nesedí na majoru 5/6 (B907: tam (5,*) nikdo nečte).
 * Z tiku v x5 = hard hang (B903). Návrat = nuly (nativně jsou díry nulové), takže se nic
 * neukládá. */
/* B976 — PERZISTENCE. Tyhle položky nebyly v `MODULE_CONFIGS`, takže se při KAŽDÉM studeném
 * startu vracely na default. User přitom před každým testem studeně startuje ⇒ „B956 varianta 2"
 * se nikdy nemohla otestovat, i když si ji přepnul: log tři běhy po sobě hlásil `b956menu=1`.
 * Tři testy padly na tomhle, ne na geometrii. */
CONFIG_INT("crop.b957holes", b957_holes_cfg, 1);
volatile int b957_holes = 1;
volatile int b957_done  = 0;   /* jen pro BBOX: kolik entry se zaplnilo */
volatile int b957_skip  = 0;
#define B966_QUAD5 (0x01E4C284u + 5u * 0x38u)   /* te2 quad, x5 record (SIZE = quad x payload) */
volatile int b957_want  = 0;   /* B964: 1 = chceme shrink popis */
volatile int b957_ready = 0;   /* B964: 1 = (5,0) i (5,4) uz ten popis maji */   /* proč se to nespustilo (bitová maska, viz níž) */
/* ===== B983 — DVA DOPLŇKY, KTERÉ V SADĚ CHYBĚLY (2026-08-23) =========================
 * Zdroj: Bilalův EOSM `crop_rec.c` (preset Anam_Highest 1504x2538) + 5D3 ROM.
 *
 * (1) HD-V FIT STUPEŇ — `C0F11BC8` (směr) / `C0F11BCC` (poměr).
 *     Bilal má tenhle pár pod jmény `YUV_HD_S_V_E` / `YUV_HD_S_V` a nastavuje ho v KAŽDÉM
 *     presetu. Spočítáno z jeho hodnot (num je u něj vždy 0x105 = 261):
 *         Preview_V x 261 / den  =  691,5 (1x3 Highest) · 691,1 (Higher) · 691,7 (Medium)
 *     a EOSM `vram_hd` = 1056x704 (`src/vram.c:94`). Čili: tahle jednotka cpe LIBOVOLNĚ
 *     VYSOKÝ develop výstup do PEVNÉHO HD YUV bufferu. Bilal proto nikde nedecimuje
 *     v developu — nechává `Preview_V` na plné výšce (2538) a fit dělá tady.
 *     5D3 má tutéž periferii; ověřeno z ROM literálového poolu 0x68B860:
 *         { C0F11BC0, C0F11BC4, C0F110F4, C0F11BC8 }   <- HD-V
 *         { C0F11AC4, C0F110E4, C0F11AC8, ... }        <- LV-V (ta jede)
 *     a `FUN_0068B734` = `EngDrvOut(C0F110F4, r4)` + `EngDrvOuts(C0F11BC8, desc, 8)`
 *     (bajty ff68b73c..ff68b754 přečteny z ROM1.BIN).
 *     ⛔ A v NAŠICH logech je ta jednotka NULA — v X1 i v x5, nativně i s naší sadou:
 *         SCAL: 11acc=20002d 11ac8=1 | 11b8c=0 11bcc=0 11bc8=0
 *     Nikdy naprogramovaná = **tohle je to „nikdo nedecimuje 2402 na 800"**.
 *
 * (2) te2 SHRINK POPIS + quad 1/3 SOUČASNĚ — B965 a B966 jsou dvě půlky jedné sady,
 *     které se nikdy nepotkaly:
 *         B965: quad 1/1 + te2 shrink -> `11acc=0x00010003`, `11ac8=0` (scaler JEL),
 *               ale SIZE = 1904x2402 = 9,15 MB proti bufferu 4,85 MB -> Err70
 *         B966+: quad 1/3 (SIZE 3,05 MB ✓) + te2 bypass -> nic nedecimuje
 *     B966 vrátil popis na bypass s odůvodněním „zmenšení dělá quad" — jenže quad podle
 *     vlastního závěru z 08-22 mění jen DEKLAROVANOU velikost, ne tok pixelů.
 *     Klasický [[feedback_deadend_incomplete_set_lens]].
 *
 * ⚠️ 1 a 2 se NESČÍTAJÍ: (1) zmenšuje PŘED bufferem, (2) AŽ ZA ním (displejový stupeň).
 *    Volba 3 je proto čistě diagnostická — čeká se dvojí zmenšení (800/3 = 267).
 * Pole popisu (offsety ověřené z logovacího formátu v cam_dump.c):
 *    +0x00/+0x08 = out H/V · +0x28/+0x2c = in H/V · +0x30/+0x34 = flagy (0 = NENÍ bypass)
 *    +0x48/+0x4c = poměr H · +0x50/+0x54 = poměr V · +0xd0 = 3 */
CONFIG_INT("crop.b983dec", b983_dec_cfg, 0);
volatile int b983_dec = 0;   /* 0=OFF 1=HD-V fit 2=te2 shrink 3=oboje(diag) */
volatile int b983_hdv_hits = 0;
volatile int b984_req = 0;   /* kolikrát jsme si vyžádali re-bounce po substituci */
/* ===== B985 — JEDNA POLOŽKA, KTERÁ ŘÍDÍ VŠECHNO ====================================
 * User 2026-08-23: „co pokus na kartě, to jeden build, a vždy tam ať je přesně ta jedna
 * položka. Název stačí B9xx." Předtím měl na kartě pět položek z pěti buildů, dvě z nich
 * se skoro stejným textem — a test se kvůli tomu udělal špatně.
 * Viz [[feedback_menu_one_item_short_name]].
 * `B985` proto sama nastaví `b950_mode` (master), `b956_menu` (payload varianta 1),
 * `b957_holes` (díry+popis) i `b983_dec` (kdo decimuje). Všechny ostatní položky jsou
 * `.shidden` — zůstávají v kódu, ale z menu jsou pryč.
 * Záměrně SE NEUKLÁDÁ (jako `b950_mode`): sadu smí zapnout jen skutečná hrana OFF→N. */
/* b985_cfg zrušeno v B989 — nahrazeno třemi samostatnými položkami b989_N_cfg */
volatile int b985 = 0;
/* ===== B986 — X5 SE MUSÍ DRŽET, NE JEN PROBLIKNOUT ==================================
 * Potvrzeno v Bilalově ORIGINÁLU (`magiclantern_bilal/modules/crop_rec/crop_rec.c`,
 * ř. 5591 a 5611) — ne ve slim-gui buildu, ten je upravený ([[reference_bilal_tree_vs_slim_gui]]):
 *     // our presets works only in x5 mode
 *     if (lv_dispsize == 1) set_zoom(5);
 * pod `is_DIGIC_5 && lv && CROP_PRESET_MENU && !RECORDING && is_movie_mode()`.
 * Čili: x5 drží NEPŘETRŽITĚ a HOLÝM keeperem, bez ustálení a bez stropu zotavení.
 * Náš přechodový blok už předehřátí pod uilockem dělá; jen ho interlock blokoval při
 * NÁVRATU — to opravuje latch níž.
 * User 2026-08-23: „po startu jen problikne, že je v 5x, na vteřinku, a pak to zmizí;
 * v 3.3K je pak trvale v 5x — pak máme kompromitované testy."
 * Příčina je v interlocku u přechodu do x5: `b950_live && (!b957_want || b957_ready)`.
 * Ten je správný PŘED prvním vstupem (do x5 se nesmí, dokud popis nesedí — B964), ale
 * jakmile jsme v x5 jednou byli, `b957_ready` spadne na 0, protože zápis do tabulek smí
 * jen v X1 (`skip=38`) a už se neobnoví. Když pak Canon shodí zoom zpět na 1x, interlock
 * návrat ZABLOKUJE a zůstaneme v X1 se vším armovaným — přesně to „probliknutí".
 * Latch to řeší: po prvním úspěšném vstupu se interlock pro NÁVRAT přeskakuje.
 * `b986_ret` = kolikrát jsme museli x5 vracet (patří do BBOXu, ať je to vidět). */
volatile int b986_entered = 0;
volatile int b986_ret = 0;
/* ===== B988 — X1 CESTA (to, co Bilal na 5D3 opravdu dělá) ===========================
 * `is_supported_mode()` v jeho ORIGINÁLU: na 5D3 patchuje v X1 všechno kromě CENTER_Z,
 * v x5 jen CENTER_Z. Trvalý x5 keeper je uvnitř `if (is_DIGIC_5 && lv)` = 650D/700D/
 * EOSM/100D, ne 5D3. A `CROP_PRESET_1x3` má v 5D3 seznamu ZAKOMENTOVANÝ.
 * Naše data souhlasí: v X1 1x3 readout dosedá, jen ingest je 1317 a buffer 1274, kdežto
 * senzor dává 2339 ⇒ náhled nese horních 54,6 %. To je FIT problém, ne zoom problém.
 * B988 proto NEJDE do x5 vůbec: jen zvedne ingest (2339) a zapne HD-V fit 2339->1274. */
/* ===== B989 — TŘI SAMOSTATNÉ ON/OFF POLOŽKY, ne jedna vícehodnotová ================
 * User 2026-08-23 (a upozorňoval na to opakovaně): **při listování hodnotami se každá
 * po cestě APLIKUJE.** Než se dolistuje z OFF na 3, kamera projde stavem 1 i 2 — test
 * je rozbitý dřív, než začne, a v logu to vypadá, jako by se to přepnulo samo.
 * Proto: každá varianta = vlastní položka `B989-N`, prostý ON/OFF, a exkluzivitu
 * (zapnutí jedné vypne ostatní) řeší KÓD, ne uživatel.
 * Bylo to zavedené už u B869 (4 samostatné ON/OFF položky) a ztratilo se.
 * Viz [[feedback_menu_one_item_short_name]]. */
/* ⚠️ ZÁMĚRNĚ NEUKLÁDANÉ (user 2026-08-23: „po restartu se načte, co bylo naposledy
 * nastaveno, to dřív nedělalo"). Je to táž zásada jako u `b950_mode_cfg` (B978):
 * **sadu smí zapnout jen skutečná hrana OFF→ON od uživatele.** Kdyby se stav ukládal,
 * po studeném startu se rozjede sám, dřív než se user vůbec dostane do menu — a to je
 * přesně ta třída chyby, kvůli které se B977 rozjelo hned po načtení modulu (`ss=579`).
 * Proto obyčejné statiky bez `CONFIG_INT` → po startu vždy OFF. */
/* ===== AUTO-START TESTOVANÉ VARIANTY (user 2026-08-23) =============================
 * „Rovnou tu možnost toho buildu zapni, ať se načte a rovnou se to otestuje" — abych
 * nemusel čekat, než se prokliká menu, a testovací kolo bylo kratší.
 * `B989_AUTO` = varianta, která se má po načtení modulu zapnout sama (0 = žádná).
 * ⚠️ PŘI KAŽDÉM NOVÉM BUILDU TOHLE PŘENASTAVIT na variantu, která se právě testuje.
 * Bezpečné je to proto, že se armuje PŘI NAČTENÍ MODULU, tedy mimo běžící LV — což je
 * přesně okamžik, který B961/B975 chtěly („sada se smí zapnout jen mimo LV").
 * Položky v menu zůstávají, takže jde varianta kdykoli přepnout nebo vypnout. */
static int b989_1_cfg = (B989_AUTO == 1);
static int b989_2_cfg = (B989_AUTO == 2);
static int b989_3_cfg = (B989_AUTO == 3);
volatile int b988_x1 = 0;
/* ===== B989 volba 3 — CH19 line-skip, OŽIVENÁ STOPA =================================
 * `dev_dec_arm=3` = koherentní CH19 2:1 + `C0F13068` count 1169 (B61/B62/B84: drží,
 * record-safe, žádný pád). Verdikt „bez vizuální změny" ale padl TŘIKRÁT za jedné a
 * téže podmínky, kterou dnes poprvé nemáme:
 *     „The Hiv producer window (C0F08184 ~1317 lines) already selects the top ~1317
 *      lines… Develop windows top 1274 regardless of input."   (vlastní shrnutí B84)
 * Decimovala se tedy už oříznutá horní třetina — půlka horního výřezu je pořád horní
 * výřez. Dnes je `C0F08184 = 2339` a Preview_V = 2300 (změřeno na 38070/38080/38094).
 * Volba 3 = **B84 sada + dnešní Hiv raise**, tedy jediná kombinace, která nikdy neběžela.
 * Souvisí: [[feedback_deadend_incomplete_set_lens]] · [[project_QA_rozpory_2026_08_23]] Q25.
 * ⚠️ Protokol z B62: arm nastavit MIMO stabilní běh; reconfigure aplikuje count i CH19
 * atomicky. Naše armování je nad returnem, takže se stihne před rekonfigurací LV. */
volatile int b989_route = B989_AUTO;   /* B997: platí od načtení modulu */
volatile int b1011_ph = 0, b1011_stab = 0;   /* B1011: fáze armování */
/* ===== B1015 — VYPNOUT CANONŮV PŘEKRYV (černé pruhy), ML kreslení NECHAT ===========
 * User 2026-08-23: „mám teorii, že pod overlayem se skrývá kus" a upřesnění:
 * „overlay myšleno POUZE ty black bars, zbytek texty, popupy atd notifikace nechat."
 *
 * ZMĚŘENO (ne odhad), řádkové profily dumpů 720x480 UYVY:
 *   `pt323184022_001_B.yuv` i `…_004_R.yuv` mají obsah na řádcích **0..479**, tedy
 *   ŽÁDNÉ černé pruhy. ⇒ Pruhy nejsou v obrazové (YUV) vrstvě, kreslí je až vrstva BMP
 *   PŘES plnou výšku obrazu. **Pod pruhy tedy opravdu je obraz** — teorie sedí.
 * A dělá je CANON, ne my: ML `black_bars()` (src/cropmarks.c:462) se na 5D3 vůbec
 * nekompiluje — volá se jen `#if CONFIG_550D || 5D2 || 50D || 7D` (src/zebra.c:4188).
 *
 * ⛔ B1015a (první pokus) POUŽIL `bmp_off()` A TO BYLA CHYBA — běh 18:40 zamrzl hned
 * a nic se nearmovalo (`NAS1x3=0`, `dda=0`, `ph=0/0`, `a00c s/s=0/0`). Důvod je
 * v `src/bmp.c:1141`: `bmp_off()` → `palette_disable(1)` → **512x `EngDrvOut()`**.
 * `EngDrvOut` je PŘESNĚ ten engio commit chokepoint, na kterém stojí celý projekt
 * (`FUN_00290F98`) — při 10 Hz to je **5120 zápisů/s navíc** do právě toho místa,
 * kudy se commituje i rekonfigurace LV. K tomu je to hardwarový zápis palety displeje
 * za běhu LV = přesně třída „display-force", která je v deadlistu.
 *   ⇒ **Nikdy nesahat na nic, co uvnitř volá `EngDrvOut`, jen kvůli zobrazení.**
 *
 * SPRÁVNÝ MECHANISMUS = `canon_gui_disable_front_buffer()` (src/dialog_test.c:44):
 * je to **jediný zápis do příznaku** `WINSYS_BMP_DIRTY_BIT_NEG` (RAM), žádné MMIO.
 * Zakáže Canonu vykreslovat jeho GUI do BMP vrstvy — tedy i černé pruhy — a **ML si
 * kreslí dál** (texty, popupy, notifikace zůstávají). Je to týž mechanismus, kterým si
 * ML dělá „clean overlays" (src/zebra.c:3924, src/menu.c:5478).
 * `clrscr()` jednorázově při přepnutí smaže to, co tam Canon nakreslil předtím.
 * `idle_globaldraw_disable` se ZÁMĚRNĚ NEDOTÝKÁME — to by zabilo právě ML texty.
 *
 * `B1015_OVL_AUTO` = stav po načtení modulu; user: „rovnou tu položku zaplň, takže
 * vypni overlay" ⇒ **0 = Canonův překryv pryč**. Mimo LV se vždy vrací zpět, aby
 * nezůstalo mrtvé Canonovo GUI. Souvisí: [[reference_overlay_vs_yuv_layer_2026_08_23]] */
extern void canon_gui_disable_front_buffer();
extern void canon_gui_enable_front_buffer(int also_redraw);
extern void clrscr();
#define B1015_OVL_AUTO 0        /* 0 = Canonův překryv vypnutý (default), 1 = normální */
static int b1015_ovl_cfg = B1015_OVL_AUTO;   /* záměrně NEukládané (jako B989) */
/* ===== B1102 — koherentní DVOJICE: poměr + okno. OBĚ VYPNUTÉ, user si je zapne sám.
 * Proč dvojice: `id=1101` ukázal, že poměr sám nestačí — konzument čeká 1280 řádků,
 * a dostane-li 640, hladoví stejně, jako když dostane 1282. Výstup musí SEDĚT.
 * A = okno u ZDROJE (payload před 0x1F0 memcpy) = Bilalova cesta
 * B = okno přes MMIO `C0F3B054` = záloha, kdyby A neprošlo */
volatile int b1102_a_cfg = 0;   /* OFF */
volatile int b1102_b_cfg = 0;   /* OFF */
volatile int b1015_ovl     = B1015_OVL_AUTO; /* co vidí cam_dump */
volatile int b1015_ovl_app = -1;             /* co je právě aplikováno (-1 = zatím nic) */
volatile int b1015_ovl_wr  = 0;              /* kolikrát se stav přepnul */
CONFIG_INT("crop.b956menu", b956_menu_cfg, 2);
volatile int b956_menu = 2;   /* B976 — default = varianta 2 (inV 800 + quad 1/1):
                               * je vnitřně bezrozporná (okno == výstup) a NESAHÁ na quad,
                               * takže ani při nedokončené substituci nemůže vzniknout stav
                               * `quad 1/3 x nepatchnutý payload` = EEKO počítá 1152x256
                               * (přesně to spadlo v běhu B975). Varianta 1 je teď opt-in. */   /* co si přepne user   */
volatile int b956_pay  = 0;   /* co vidí cam_dump: menu AND B950 opravdu armovaná */
static int b950_mode_cfg = 0;   /* B978 — ZÁMĚRNĚ neukládané: po startu vždy OFF */
volatile int b950_mode  = 0;   /* 0=OFF, 1=sada ON (přechod do x5 jde 3.3K cestou, viz níž) */
volatile int b950_armed = 0;
volatile int b950_live  = 0;   /* B961: přání zamčené na startu LV (viz blok níž) */
volatile int b950_pend  = 0;
volatile int b950_ss    = 0;   /* B977: kolikrát se rozpoznalo nové LV sezení */   /* B961: menu != zamčený stav → čeká na další vstup do LV */   /* jen pro BBOX                                          */
/* ===== B952 — A/B test: je ten „záblesk se spodkem" náš vlastní reinit bounce? ========
 * Měření 2026-08-21 (B951 + video IMG_5522.MOV):
 *   · celá geometrie je přes rozjezd LV KONSTANTNÍ (22 vzorků: 11394=1a00c=4f9076f,
 *     g144/g15c/g164/g184/g188/g1b0, lvbuf=720x480, 3b054 — nic se nehne ani při
 *     přeskoku readoutu 3x3 -> 1x3),
 *   · dump 'T' vyšel IDENTICKÝ s 'B' (obraz i senzorové registry) = záblesk se do něj nechytil,
 *   · ve videu je epizoda bílého pruhu PRÁVĚ JEDNA: 10,6 -> 11,6 s = 1,0 s, těsně před
 *     přepnutím do 1x3. Kdyby ji dělal zápis dumpu, byly by tři (B, N, R).
 * 1,0 s přesně sedí na náš LV reinit bounce (msleep(500) + 2x wait_lv_frames(2) pod uilockem).
 * ON = přepnutí presetu uprostřed LV NECHAT, ale POTLAČIT jen bounce.
 *   záblesk zmizí  -> byl náš, stopa se zavírá
 *   záblesk zůstane -> je skutečný a postavíme na něj RAM-ring záchyt (snímky přes to okno,
 *                      zápis na kartu až potom, aby ho zápis sám nerozbil) */
volatile int b952_nobounce = 0;
volatile int b941_reinit_req = 0;  /* B941: žádost o LV reinit (čte task s lv_dirty) */
/* pozn.: `lv_dirty` je static uvnitř tasku, proto zvláštní příznak. */
static uint32_t b940_first_ms = 0;
static int      b940_applied  = 0;
static inline int b940_in_grace(void)
{
    if (b940_grace_s <= 0) return 0;
    if (!b940_first_ms) b940_first_ms = (uint32_t)get_ms_clock();
    return ((uint32_t)get_ms_clock() - b940_first_ms) < (uint32_t)(b940_grace_s * 1000);
}
volatile uint32_t hivw_seen_810 = 0, hivw_subs_810 = 0;
volatile uint32_t hivw_sight[4] = {0};   /* ring: (ds<<28)|(preset&0xF)<<24|(val&0xFFFFFF) */
volatile uint32_t hivw_sight_n  = 0;
/* B745 — dev_dec's C0F13068 (develop count) commits via the LIST path too (the
 * single-reg DEVCNT hook saw 0 of 2.1M writes => both B741-step3 and B744-step1
 * crashes were the B84 readwin patch firing with NO decimation partner: read-win
 * 1169 vs count 2339 => develop semaphore timeout, CRASH72). This patches the
 * count at its real commit point; cam_dump's B62 CH19 mirror + the (now guarded)
 * B84 readwin block key off hivw_c13_new => the whole chain is coherent again. */
volatile uint32_t hivw_c13_seen = 0, hivw_c13_subs = 0;
volatile uint32_t hivw_c13_new  = 0;     /* last patched C0F13068 value (0 = none) */
volatile uint32_t hivw_c13_last = 0;     /* B746: last SEEN value (always-on recon) */
static inline uint32_t hivw_target(void)
{
    switch (hivw_arm) { case 2: return 1600; case 3: return 2000; case 4: return 2339;
                        case 5: return 1600; case 6: return 2339;   /* 5/6 = anyDS */
                        case 7: return (BILAL_RAW_V - 1) + (uint32_t)bilal_recover;   /* B920 x5 */
                        case 8: return (BILAL_RAW_V - 1) + (uint32_t)bilal_recover; }  /* B945 X1 */
    return 0;
}

static void FAST engio_write_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    extern int eeko_override;
    v191_batch_hits++;

    /* B97 — E24 photo darkframe substitution in the engio LIST path (Bilal
     * EngDrvOuts pattern): the C0F26808 re-writer may commit via addr/val pair
     * lists (FUN_00290F98) instead of the single-reg 0xFF290C80 path (cam_dump
     * engio_hook covers that one). Gate first, walk only when armed. */
    if (e24_arm >= 1 && lv && crop_preset == CROP_PRESET_1x3 && lv_dispsize == 1)
    {
        for (uint32_t * b = (uint32_t *) regs[0]; *b != 0xFFFFFFFF; b += 2)
        {
            if (*b == 0xC0F26808) {
                e24_lst_hits++;
                if (b[1] == 0x01bd2c78u) { b[1] = 0x4188F800u; e24_lst_subs++; }
            }
        }
    }

    /* B741/B744 — HIV window raise on the list path (see block at hivw_arm decl).
     * B744: logging is UNGATED (any commit while armed is recorded with its ds and
     * preset context = race diagnosis); the substitution itself is value-matched and
     * gated: arm 2-4 = preset+ds (original), arm 5 = preset only (ds race bypass). */
    /* B754: `lv` gate REMOVED — the reverting native commits arrive during LV
     * re-init while lv is still 0 (B753 logs: window back to 0x525 with subs
     * blocked). The val-match IS the identity: 0x525=1317 exists only as the X1
     * window value (X5=0x563, X10 differs), so catching it anywhere is correct. */
    if (hivw_arm >= 1)
    {
        uint32_t tgt = hivw_target();
        int in13 = (crop_preset == CROP_PRESET_1x3);
        /* B920 — arm 6 = x5 varianta: v x5 nese C0F08184 nativně 0x563 (1379), ne X1 0x525
         * (1317), takže původní val-match v x5 NIKDY nechytil. Match i gate na x5. */
        /* B921 — ⚠️ POTŘETÍ TÁŽ CHYBA: gate na `lv_dispsize`. B920 dump: `184=1/0` = hook ten
         * commit VIDĚL (`UP184=563`, tedy i val-match by sedl), ale nesubstituoval, protože můj
         * gate chtěl `lv_dispsize == 5` — a B914 trace už dvakrát ukázal, že x5 konfigurační
         * batch odchází, když `lv_dispsize` ještě hlásí 1 (`…962011b@30700` v X1 → `5,5,…@31110`).
         * Stejně jako u readout override (B915) a payload hooku (B916): **klíčovat HODNOTOU**.
         * `0x563` je x5-only okno (X1 má `0x525`), takže samotná hodnota je dostatečná identita. */
        /* B945 — mód 8 = tentýž Bilalův recover, ale v **X1** (kde defekt reálně je):
         * val-match `0x525` = X1 okno, cíl `(RAW_V-1)+recover`. */
        uint32_t hv_match = (hivw_arm == 7) ? 0x563u : 0x525u;
        int sub_ok = tgt && in13 && ((hivw_arm == 7) ? 1
                                    : (hivw_arm == 8) ? (lv_dispsize == 1)
                                                      : (hivw_arm >= 5 || lv_dispsize == 1));
        for (uint32_t * b = (uint32_t *) regs[0]; *b != 0xFFFFFFFF; b += 2)
        {
            if (*b == 0xC0F08184) {
                hivw_seen_184++;
                hivw_sight[hivw_sight_n & 3] =
                    ((uint32_t)(lv_dispsize & 0xF) << 28) |
                    ((uint32_t)(crop_preset & 0xF) << 24) |
                    (b[1] & 0xFFFFFFu);
                hivw_sight_n++;
                if (sub_ok && b[1] == hv_match) { b[1] = tgt; hivw_subs_184++; }
            }
            else if (*b == 0xC0F26810) {
                hivw_seen_810++;
                if (sub_ok && (b[1] >> 16) == 0x525u) {
                    b[1] = (tgt << 16) | (b[1] & 0xFFFFu);
                    hivw_subs_810++;
                }
            }
        }
    }

    /* B814 — W-coherent producer HOLD for the develop CH0 window C0F38024.
     * B813 measured: the vsd builder subst fired (up8=2, p[8]->0x924) yet the
     * settled C0F38024 stayed 0x05250207 (1317) — the window is committed BOTH
     * by the SSLT builder AND by the static prepro lists (template dword
     * 0x05250207 @0x95bf9c/0x95c164), and a later native list commit reverts
     * the builder-side raise. Same race class as B753/4 on C0F08184, same fix:
     * value-match the template dword in EVERY batch, NO ds gate (the reverting
     * commits arrive during LV re-init while ds/lv lie). 0x05250207 is the X1
     * template identity (X5/X10 carry different windows) => transition-safe.
     * Rewrite hi16 1317->2339 (=W+37, matches vsd p[8]=0x924-1), lo 0x207 kept. */
    if (d2f_src >= 2 && crop_preset == CROP_PRESET_1x3)
    {
        for (uint32_t * b = (uint32_t *) regs[0]; *b != 0xFFFFFFFF; b += 2)
        {
            if (*b == 0xC0F38024) {
                d2f_d38_seen++;
                if (b[1] == 0x05250207u) { b[1] = 0x09230207u; d2f_d38_subs++; }
            }
        }
    }

    /* B810 — Bilal front-end coherent FOV set (see bilal_fov_arm decl). Substitute
     * the develop window + HeadTimer group as ONE coherent bundle keyed off RAW_V,
     * so C0F08184 can reach FULL (2401) without the HeadTimer freeze. Gated 1x3 X1;
     * lets EEKO recompute the display back-end downstream (5D3 method). */
    if (bilal_fov_arm >= 1 && crop_preset == CROP_PRESET_1x3 && lv_dispsize == 1)
    {
        /* B810b — COHERENT-BATCH gate. First test: blind subst rewrote C0F0713C
         * every frame (subs=1925, per-frame HeadTimer batches value 0x55e) => sensor
         * timing clobbered => zoom stuck / LV reinit needed. Bilal raises the HeadTimer
         * only WITH the develop window. So: substitute the group ONLY in the batch that
         * carries C0F08184 (= the develop reconfigure). Per-frame C0F0713C left alone.
         * bilal_fov_last713 records whether 0713C is co-committed in the 184 batch. */
        int has_184 = 0;
        for (uint32_t * b = (uint32_t *) regs[0]; *b != 0xFFFFFFFF; b += 2)
            if (*b == 0xC0F08184) { has_184 = 1; break; }
        if (has_184) {
            for (uint32_t * b = (uint32_t *) regs[0]; *b != 0xFFFFFFFF; b += 2) {
                switch (*b) {
                    case 0xC0F08184:  /* develop-in window V = RAW_V-1 (full sensor height) */
                        bilal_fov_hits++;  bilal_fov_last184 = b[1];
                        b[1] = BILAL_RAW_V - 1u;  bilal_fov_subs++;  break;
                    case 0xC0F0713C:  /* HeadTimer = RAW_V+1 (only in the 184 batch = coherent) */
                        bilal_fov_last713 = b[1];
                        b[1] = BILAL_RAW_V + 1u;  bilal_fov_subs++;  break;
                    case 0xC0F07150:  /* HeadTimer 2 = RAW_V-0x3A */
                        b[1] = BILAL_RAW_V - 0x3Au;  bilal_fov_subs++;  break;
                }
            }
        }
    }

    /* B745/B746 — C0F13068 develop-count decimation on the LIST path (see
     * hivw_c13_new decl). B746 changes after the immediate-Err70 on arming:
     *  - SEEN counting is ALWAYS ON (no arm) => baseline dumps measure how often
     *    13068 commits in STABLE LV (0 = only at reconfigure => ordering solvable;
     *    >0 = per-frame commits => mid-stable arming can never be safe).
     *  - the walk is BOUNDED (256 pairs) and also stops on a 0 address — my B745
     *    walk was the only NEW code running in that crash and it walked contexts
     *    the older (dispsize-gated) walkers never touched.
     *  - subst kept value-matched + gated dev_dec>=3 && preset && dispsize==1. */
    {
        int _n = 0;
        int _sub = (dev_dec_arm >= 3 && lv && crop_preset == CROP_PRESET_1x3
                    && lv_dispsize == 1);
        for (uint32_t * b = (uint32_t *) regs[0];
             *b != 0xFFFFFFFF && *b != 0 && _n < 256; b += 2, _n++)
        {
            if (*b == 0xC0F13068) {
                hivw_c13_seen++;
                hivw_c13_last = b[1];
                if (_sub && b[1] == 0x0923077fu) {
                    b[1] = ((uint32_t)B1079_TV << 16) | 0x077fu;
                    hivw_c13_new = b[1];
                    hivw_c13_subs++;
                }
                /* B766 — develop-count follow for the FULL armed set (consumer
                 * half of the alive/frozen delta; partner = cam_dump CH19 block).
                 * Alive morning state = 0x0437077f (1079 = rec4 out 1080-1),
                 * frozen = native 0x0923077f. Val-match IS the identity (X5 form
                 * is 0x0527077f => no ds/lv gate needed, B754 lesson: the native
                 * re-commits arrive during re-init while lv/ds race). */
                else if (hivw_arm >= 5 && sel_arm == 1 && rw_arm >= 1
                         && crop_preset == CROP_PRESET_1x3
                         && b[1] == 0x0923077fu) {
                    /* B768 — write DISABLED (would-fire count only): a lone count
                     * subst without the CH19 partner = producer/consumer mismatch
                     * (Err70 class). Re-enable with the verified atomic set. */
                    hivw_c13_subs++;
                }
            }
        }
    }

    /* v191 — mode 11 (3B0xx 1.5× H stretch) batch substitution.
     * Runs BEFORE the preset-specific reg_override_func path because it
     * targets a different write channel (engio batch) than the v182
     * EngDrvOut_hook (single-reg). Same gates as v182 mode 11 branch.
     * Walks the batch array: counts 3B0xx occurrences for diagnostics,
     * and overwrites the value slot with our stretched targets. */
    if (eeko_override == 3
        && lv && !RECORDING
        && CROP_PRESET_MENU == CROP_PRESET_1x3
        && lv_dispsize == 1)
    {
        int saw_3b = 0;
        for (uint32_t * b = (uint32_t *) regs[0]; *b != 0xFFFFFFFF; b += 2)
        {
            uint32_t r = *b;
            uint32_t * vp = b + 1;
            switch (r)
            {
                case 0xC0F3B054:
                    v191_last_3b054 = *vp;
                    *vp = 0x04FF0B2F;
                    v191_batch_subst++;
                    saw_3b = 1;
                    break;
                case 0xC0F3B070:
                    v191_last_3b070 = *vp;
                    *vp = 0x04FF0B7F;
                    v191_batch_subst++;
                    saw_3b = 1;
                    break;
                case 0xC0F3B074:
                    v191_last_3b074 = *vp;
                    *vp = 0x04F90B7F;
                    v191_batch_subst++;
                    saw_3b = 1;
                    break;
            }
        }
        if (saw_3b) v191_batch_3b_seen++;
    }

    uint32_t (*reg_override_func)(uint32_t, uint32_t) =
    get_engio_reg_override_func();

    if (!reg_override_func)
    {
        return;
    }
    
    /* cmos_vidmode_ok doesn't help;
     * we can identify the current video mode from 0xC0F06804 */
    for (uint32_t * buf = (uint32_t *) regs[0]; *buf != 0xFFFFFFFF; buf += 2)
    {
        uint32_t reg = *buf;
        uint32_t old = *(buf+1);
        if (reg == 0xC0F06804)
        {
            if (is_5D3)
            {
                engio_vidmode_ok = (crop_preset == CROP_PRESET_CENTER_Z || crop_preset == CROP_PRESET_33K)
                ? (old == 0x56601EB)                        /* x5 zoom */
                : (old == 0x528011B || old == 0x2B6011B);   /* 1080p or 720p */
                /* B841 — width block: 1x3-in-x5 (arm level 3) must ALSO accept the x5 batch,
                 * else reg_override_1x3 never sees it (this gate was why nothing we returned
                 * from the x5 branch could ever apply for the 1x3 preset). */
                if (crop_preset == CROP_PRESET_1x3 && b1037_x5ro() && old == 0x56601EB)   /* B1037 */
                {
                    engio_vidmode_ok = 1;
                }
            }
            
        }
    }
    
    /* ===== B1038 — NECHAT SI RICT, KTERE HRADLO BLOKUJE ===========================
     * Dva behy po sobe (`ro566`, `ro=0/0`) rikaji, ze se `reg_override_1x3()` na x5 davku
     * nezavola, ale ne PROC. Hradel je na te ceste pet a tipovat paty v rade uz nebudu.
     * Zaznamenat presne v okamziku, kdy jde x5 davka (`old == 0x056601EB`), stav vsech:
     *   bit0 supported  bit1 vidmode_ok  bit2 x5ro()  bit3 bnc  bit4 preset==1x3
     *   bit5 route==3   bit6 x5_1x3_arm>=3
     * `b1038_seen` = kolikrat x5 davka vubec presla timhle hookem. */
    /* B1039 — `x5seen=0` (běh 21:43) říká, že dávka s `old == 0x056601EB` tímhle hookem
     * VŮBEC NEJDE. Takže to není hradlo, ale cesta: buď se `C0F06804` na x5 zapisuje jinudy
     * (single-reg `EngDrvOut` @0xFF290C80 misto list walkeru @0xFF290F98), nebo hook jeste
     * neni nainstalovany. Merime tedy KAZDY vyskyt 6804 v tomhle hooku a jeho hodnoty. */
    if (b1039_any < 60) {
        for (uint32_t *b3 = (uint32_t *) regs[0]; *b3 != 0xFFFFFFFF; b3 += 2) {
            if (b3[0] == 0xC0F06804) {
                b1039_vals[b1039_any & 3] = b3[1];
                b1039_any++;
                break;
            }
        }
    }
    if (b1038_seen < 60) {
        for (uint32_t *b2 = (uint32_t *) regs[0]; *b2 != 0xFFFFFFFF; b2 += 2) {
            if (b2[0] == 0xC0F06804 && b2[1] == 0x056601EBu) {
                b1038_seen++;
                b1038_mask = (is_supported_mode() ? 1 : 0)
                           | (engio_vidmode_ok ? 2 : 0)
                           | (b1037_x5ro() ? 4 : 0)
                           | (b1032_bnc ? 8 : 0)
                           | ((crop_preset == CROP_PRESET_1x3) ? 16 : 0)
                           | ((b989_route == 3) ? 32 : 0)
                           | ((x5_1x3_arm >= 3) ? 64 : 0);
                break;
            }
        }
    }
    if (!is_supported_mode() || !engio_vidmode_ok)
    {
        /* don't patch other video modes */
        return;
    }
    
    for (uint32_t * buf = (uint32_t *) regs[0]; *buf != 0xFFFFFFFF; buf += 2)
    {
        uint32_t reg = *buf;
        uint32_t old = *(buf+1);
        
        int new = reg_override_func(reg, old);
        if (new)
        {
            dbg_printf("[%x] %x: %x -> %x\n", regs[0], reg, old, new);
            *(buf+1) = new;
        }
    }
}

static int patch_active = 0;

/* v170 zoom_lock A — EXIT hook on FUN_00180dec (PATH_SelectPathDriveMode).
 * Patch target: 0xFF180EFC = ldmia sp!, {r4,r5,r6,pc} (function return).
 * patch_hook_function fires the callback BEFORE the relocated orig instr;
 * ldmia restores r4/r5/r6 + pops pc and does NOT touch r0 — so our
 * regs[0] modification propagates to the caller as the function's return
 * (= mode index 0..7). */
static void FAST v170_A_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    v170_A_hits++;
    unsigned int canon_mode = regs[0];
    v170_A_last_canon = canon_mode;

    /* gate */
    if (zoom_lock < 2 || zoom_lock > 3) return;
    if (!is_5D3 || !lv || RECORDING) return;
    if (CROP_PRESET_MENU != CROP_PRESET_1x3) return;
    /* only override LV modes (0/2/3) — never touch photo / playback */
    if (canon_mode != 0 && canon_mode != 2 && canon_mode != 3) return;

    unsigned int forced = (zoom_lock == 2) ? 2 : 3;
    if (forced == canon_mode) return;
    regs[0] = forced;
    v170_A_last_forced = forced;
    v170_A_overrides++;
}

/* v170 zoom_lock B — ENTRY hook on FUN_0033bbbc (GetPathDriveInfo).
 * Body: *param_2 = 0xFF93F198 + mode * 0x98;
 * Hooking entry lets us rewrite r0 (mode) before the multiply. */
static void FAST v170_B_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    v170_B_hits++;
    unsigned int in_mode = regs[0];
    v170_B_last_in     = in_mode;
    v170_B_last_outptr = regs[1];

    if (zoom_lock < 4 || zoom_lock > 5) return;
    if (!is_5D3 || !lv || RECORDING) return;
    if (CROP_PRESET_MENU != CROP_PRESET_1x3) return;
    if (in_mode != 0 && in_mode != 2 && in_mode != 3) return;

    unsigned int forced = (zoom_lock == 4) ? 2 : 3;
    if (forced == in_mode) return;
    regs[0] = forced;
    v170_B_last_forced = forced;
    v170_B_overrides++;
}

/* === BUILD 95 (2026-07-30) — EDMAC#24 photo darkframe redirect =================
 * [[project_hivph_photo_darkframe_capture_2026_07_30]] Bilal's "enlarge" prereq:
 * point the Hiv V shading/darkframe EDMAC (ch 0x18 -> C0F26808, LV buffer
 * 0x01bd2c78 sized 1317 rows) at the PHOTO-mode darkframe buffer (full RAW_V
 * height). 5D3 photo address captured by cam_dump B94 HIVPH hook = 0x4188F800
 * (phys 0x0188F800). Method = Bilal-style synchronous inline substitution at the
 * SOURCE: hook LVx1_StartPreproPath (FUN_00491720 @0xFF491720) entry, patch
 * param_1[0xd] (Hiv V darkframe addr -> SetEDmac(0x18,..,0x40000000) -> C0F26808)
 * BEFORE Canon programs it. Upstream of everything incl. EEKO -> no clobber;
 * Canon's own path commits it (engio shadow coherent). Geometry untouched in B95:
 * Canon still reads 1317 rows, just from the photo buffer top = valid darkframe
 * data; the height raise comes later with the coherent set. Fires on LV path
 * (re)start -> apply via zoom-bounce X5->X1. Gate: e24_arm==1 && lv &&
 * crop_preset==CROP_PRESET_1x3 && lv_dispsize==1 && native!=0 (never flip the
 * [0xd]==0 Hiv-bypass branch to enabled). LOG-FIRST: default 0 = passive capture
 * of native param_1[0]/[0xc]/[0xd]. [[feedback_always_prearm_and_warn]] */
#define E24_PHOTO_DF_ADDR 0x4188F800  /* B94 captured; phys 0x0188F800 */
/* B95b: entry 0xFF491720 (index 0x720) = I-cache set COLLISION with vbuf_w hook
 * 0xFF165F24 (ir=16, pt0001_011_R) -> moved 9 instr in: 0xFF491744 `ldr r3,[r4,#0x3c]`
 * (index 0x740 free, reg-based = relocatable, param_1 already in r4 via
 * `mov r4,r0` @+8, and it is PAST the active-gate beq -> hits = real path starts). */
#define PPX1_HOOK_ADDR 0xFF491744     /* inside LVx1_StartPreproPath (also photo modes 5/7) */
#define PPX1_HOOK_ORIG 0xE594303C    /* ldr r3,[r4,#0x3c] — verified ROM 0x491744 */
/* B95d: LVx1 hook was live but hits=0 through real zoom-bounces (pt0001_013_P) —
 * movie 1x3 does NOT run body of LVx1_StartPreproPath. PathDrive tbl 0x93f198
 * +mode*0x98+0x18 mapping (ROM-verified): mode0/5/7=LVx1 0xFF491720,
 * mode1/6=LVx1_60fps 0xFF49A678, mode2=LVx5, mode3=LVx10, mode4=LVx1_Ta10
 * 0xFF492CF0. Movie 1x3 = mode 1/4/6 -> hook the byte-parallel siblings too
 * (same prologue, mov r4,r0 @+8, same [0xd] Hiv V pattern cmp r1/beq/ch 0x18
 * BL, verified @0x49337c/0x49ad08). Ta10 body-start 0xFF492D0C idx 0x500 free;
 * 60fps body-start 0x49a69c idx 0x680 COLLIDES with vssdev -> +8: 0xFF49A6A4
 * `str r3,[sp]` idx 0x6A0 free, reg-based, r4 still param_1. */
#define PPTA_HOOK_ADDR 0xFF492D0C     /* inside LVx1_Ta10_StartPreproPath (mode 4) */
#define PPTA_HOOK_ORIG 0xE594303C    /* ldr r3,[r4,#0x3c] — verified ROM 0x492d0c */
#define PP60_HOOK_ADDR 0xFF49A6A4     /* inside LVx1_60fps_StartPreproPath (modes 1/6) */
#define PP60_HOOK_ORIG 0xE58D3000    /* str r3,[sp] — verified ROM 0x49a6a4 */
volatile int e24_arm = 0;             /* menu: 0=passive log, 1=redirect */
volatile int      e24_install_ret = -1;   /* LVx1 hook  */
volatile int      e24_install2_ret = -1;  /* Ta10 hook  */
volatile int      e24_install3_ret = -1;  /* 60fps hook */
volatile uint32_t e24_hits    = 0;        /* LVx1 body entries  */
volatile uint32_t e24_hits_t  = 0;        /* Ta10 body entries  */
volatile uint32_t e24_hits_6  = 0;        /* 60fps body entries */
volatile uint32_t e24_applied = 0;
/* BUILD 98 — EEKO ratio desqueeze without the HW-RSZ enable. Patch site lives in
 * cam_dump b4_hook (g_config source, pre-memcpy) + EEKO RAM code/table writes:
 * NOP of `BL fn14bd6` @0x01E15368 (the B78 freeze site) + g_config[1]=0 + entry1
 * H ratio. outH = Hnum*1904/Hden; V untouched (V*3 would blow the ~1280 wall).
 * 2 = gate proof (ratios 1/1 -> geometry must NOT change; proves g1=0+NOP survives)
 * 3 = desqueeze H/3 (1904 -> 634). Unarmed = self-healing restore, table before
 * code (g1=1 with ratios != 1/1 = EEKO assert = brick). [[feedback_always_prearm_and_warn]] */
volatile int dsq_arm = 0;
/* BUILD 99 — desqueeze via the g_config formula INPUT (+0x15c = inH). In the native
 * X1 bypass EEKO forces the ratios to 1/1, so outH = inH: writing inH moves the
 * compositor/te2 output width with the resize branch still OFF. No g1 flip (B78), no
 * table write (assert/brick), no EEKO code patch (B98 I-cache dead end). Same field
 * also feeds FUN_01e14acc + the compositor => one source, coherent recompute.
 * 2 = H/2 (1904->952, mild proof), 3 = H/3 (1904->634, the 1x3 desqueeze ratio). */
volatile int inh_arm = 0;
/* BUILD 100 — display-stage (VRAM path) vertical resizer. This is the only out!=in
 * stage AFTER EEKO, so it cannot desync from the data stream the way B78/B98/B99 did.
 * cam_dump hooks EngDrvOuts (FUN_00290DA4) and rewrites the 8-dword descriptor that
 * FUN_0068B8A0 commits to 0xC0F11AC8 (its +0x04 = C0F11ACC = Bilal's YUV_LV_S_V).
 * Passive capture is always on (gives Canon's working X5 descriptor verbatim);
 * 2/3 arm a vertical shrink expressed as 32/(32*N) so the filter phase stays in the
 * same regime as Canon's own X5 config (32/45). 1x3 = 3 binned columns, so shrinking
 * V is the desqueeze. */
volatile int vrz_arm = 0;
/* BUILD 101 — LESRSZ display V-resize written as a COMPLETE source entry.
 * B100 proved neither ICU writer touches C0F11AC8/ACC (EngDrvOuts never sees the base,
 * icu_rsz n=0) => EEKO owns them, and its source is the table B90 already reached.
 * B90 only wrote one ratio pair (reversed) while the entry's out dims stayed 0 and the
 * bypass flags stayed 1, so the block never left 1:1. Here the whole entry is written
 * (out dims, second out pair, flags, taps, both den/num pairs), mirroring the structure
 * of Canon's own working X5 entry but with our numbers. 2 = V/2, 3 = V/3 (the 1x3
 * desqueeze: 3 binned columns => vertical shrink restores the aspect). */
volatile int sqf_arm = 0;
volatile uint32_t e24_lst_hits = 0;   /* B97: C0F26808 seen in engio pair lists   */
volatile uint32_t e24_lst_subs = 0;   /* B97: list values substituted             */
volatile uint32_t e24_nat_0   = 0xEE; /* native param_1[0]   (Mem1 addr)          */
volatile uint32_t e24_nat_c   = 0xEE; /* native param_1[0xc] (Hiv H darkframe)    */
volatile uint32_t e24_nat_d   = 0xEE; /* native param_1[0xd] (Hiv V darkframe)    */
static void e24_core(uint32_t p)
{
    if (!p || (p & 3)) return;
    volatile uint32_t* q = (volatile uint32_t*)p;
    e24_nat_0 = q[0];
    e24_nat_c = q[0xc];
    e24_nat_d = q[0xd];
    /* B920 — level 2 = tentýž redirect, ale v x5 (Bilalův režim; jeho podmínka je
     * "EDMAC_24_Redirect is required BEFORE increasing 0xC0F08184"). */
    /* B950 — level 3 = redirect BEZ ohledu na lv_dispsize. Gate na dispsize shodil
     * B915/B916/B920 (batch odchází, když ds hlásí ještě starou hodnotu) a 2026-08-21
     * přibyl důkaz z druhé strany (mi1 skočil na 5 při ds=1). Redirect samotný je
     * v X1 prověřený z B946 (e24=1), takže "obojí" nic nového neriskuje. */
    if (((e24_arm == 1 && lv_dispsize == 1) || (e24_arm == 2 && lv_dispsize == 5)
         || e24_arm == 3)
        && lv && crop_preset == CROP_PRESET_1x3
        && q[0xd] != 0 && q[0xd] != E24_PHOTO_DF_ADDR)
    {
        q[0xd] = E24_PHOTO_DF_ADDR;
        e24_applied++;
    }
}
static void FAST prepro_x1_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    e24_hits++;
    e24_core(regs[4]);   /* param_1 in r4 (mov r4,r0 @entry+8) */
}
static void FAST prepro_ta10_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    e24_hits_t++;
    e24_core(regs[4]);
}
static void FAST prepro_60_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    e24_hits_6++;
    e24_core(regs[4]);
}

static void update_patch()
{
    /* B940 — během grace okna se NIC neinstaluje ani nenastavuje: první LV po startu ML je
     * úplně stock a cam_dump si v něm vezme skutečnou referenci. */
    if (b940_in_grace()) { crop_preset = 0; return; }
    if (CROP_PRESET_MENU)
    {
        /* update preset */
        crop_preset = CROP_PRESET_MENU;
        
        /* install our hooks, if we haven't already do so */
        if (!patch_active)
        {
            patch_hook_function(CMOS_WRITE, MEM_CMOS_WRITE, &cmos_hook, "crop_rec: CMOS[1,2,6] parameters hook");
            patch_hook_function(ADTG_WRITE, MEM_ADTG_WRITE, &adtg_hook, "crop_rec: ADTG[8000,8806] parameters hook");
            if (ENGIO_WRITE)
            {
                patch_hook_function(ENGIO_WRITE, MEM_ENGIO_WRITE, engio_write_hook, "crop_rec: video timers hook");
            }
            /* v182 EngDrvOut install REMOVED (B95): 0xFF290C80 is already held by
             * cam_dump's BUILD 61 engio hook, so this install always failed with
             * already_patched + full-screen ML error console. EngDrvOut_hook stays
             * compiled for possible standalone (cam_dump-less) use. */
            (void)&EngDrvOut_hook;
            /* BUILD 95 — EDMAC#24 photo darkframe redirect @ LVx1_StartPreproPath.
             * B95c: idempotent — preset off->on used to re-install (ir=2
             * ALREADY_PATCHED masking the live hook, pt0001_013_P); install once,
             * unpatch symmetrically in the else branch below. */
            if (e24_install_ret != 0)
            {
                e24_install_ret = patch_hook_function(PPX1_HOOK_ADDR, PPX1_HOOK_ORIG,
                                                      prepro_x1_hook,
                                                      "crop_rec: B95 E24 photo darkframe redirect");
            }
            if (e24_install2_ret != 0)
            {
                e24_install2_ret = patch_hook_function(PPTA_HOOK_ADDR, PPTA_HOOK_ORIG,
                                                       prepro_ta10_hook,
                                                       "crop_rec: B95d E24 Ta10 sibling");
            }
            if (e24_install3_ret != 0)
            {
                e24_install3_ret = patch_hook_function(PP60_HOOK_ADDR, PP60_HOOK_ORIG,
                                                       prepro_60_hook,
                                                       "crop_rec: B95d E24 60fps sibling");
            }

            patch_active = 1;
        }
    }
    else
    {
        /* undo active patches, if any */
        if (patch_active)
        {
            unpatch_memory(CMOS_WRITE);
            unpatch_memory(ADTG_WRITE);
            if (ENGIO_WRITE)
            {
                unpatch_memory(ENGIO_WRITE);
            }
            if (ENG_DRV_OUT)
            {
                unpatch_memory(ENG_DRV_OUT);
            }
            /* B95c: unpatch the E24 prepro hooks symmetrically */
            if (e24_install_ret == 0)
            {
                unpatch_memory(PPX1_HOOK_ADDR);
                e24_install_ret = -1;
            }
            if (e24_install2_ret == 0)
            {
                unpatch_memory(PPTA_HOOK_ADDR);
                e24_install2_ret = -1;
            }
            if (e24_install3_ret == 0)
            {
                unpatch_memory(PP60_HOOK_ADDR);
                e24_install3_ret = -1;
            }
            patch_active = 0;
            crop_preset = 0;
        }
    }
}

/* enable patch when switching LiveView (not in the middle of LiveView) */
/* otherwise you will end up with a halfway configured video mode that looks weird */
PROP_HANDLER(PROP_LV_ACTION)
{
    update_patch();
}

/* also try when switching zoom modes */
PROP_HANDLER(PROP_LV_DISPSIZE)
{
    update_patch();
}

static MENU_UPDATE_FUNC(crop_update)
{
    if (CROP_PRESET_MENU && lv)
    {
        if (CROP_PRESET_MENU == CROP_PRESET_CENTER_Z || CROP_PRESET_MENU ==  CROP_PRESET_33K)
        {
            if (lv_dispsize == 1)
            {
                MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "To use this mode, exit ML menu & press the zoom button (set to x5/x10).");
            }
        }
        else /* non-zoom modes */
        {
            if (!is_supported_mode())
            {
                MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "This preset only works in 1080p and 720p video modes.");
            }
            else if (lv_dispsize != 1)
            {
                MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "To use this mode, exit ML menu and press the zoom button (set to x1).");
            }
            else if (!is_720p())
            {
                if (CROP_PRESET_MENU == CROP_PRESET_3x3_1X ||
                    CROP_PRESET_MENU == CROP_PRESET_3x3_1X_50p ||
                    CROP_PRESET_MENU == CROP_PRESET_3x3_1X_60p ||
                    CROP_PRESET_MENU == CROP_PRESET_3x3_1X_45p ||
                    CROP_PRESET_MENU == CROP_PRESET_3x3_1X_48p)
                {
                    /* these presets only have effect in 720p mode */
                    MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "This preset only works in the 720p 50/60 fps modes from Canon menu.");
                    return;
                }
            }
        }
    }
}

static MENU_UPDATE_FUNC(target_yres_update)
{
    MENU_SET_RINFO("from %d", max_resolutions[crop_preset][get_video_mode_index()]);
}

static struct menu_entry crop_rec_menu[] =
{
    {
        .name       = "Presets",
        .priv       = &crop_preset_index,
        .update     = crop_update,
        .depends_on = DEP_LIVEVIEW,
        .children =  (struct menu_entry[]) {
            {
                .name   = "B989-1",
                .priv   = (int*)&b989_1_cfg,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "X1: ingest 2339 + payload r1 inV 2300 + quad idx1 V 1/2 + okno 1150.",
                .help2  = "Zapnout, zavrit menu, do LV, ~20 s, ven. Zadne rucni zoomovani.",
            },
            {
                .name   = "B989-2",
                .priv   = (int*)&b989_2_cfg,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "x5 cesta: cela sada + HD-V + quad rezim +0x30/+0x34 = 3.",
                .help2  = "Zapnout, zavrit menu, do LV, ~20 s, ven. Zadne rucni zoomovani.",
            },
            {
                .name   = "B989-3",
                .priv   = (int*)&b989_3_cfg,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "X1: ingest 2339 + CH19 2:1 line-skip (dev_dec_arm=3, B84 sada).",
                .help2  = "Zapnout MIMO LV, pak do LV (B62: nikdy neprepinat za behu).",
            },
            {
                .name   = "B1102-A zdroj",
                .priv   = (int*)&b1102_a_cfg,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "Pomer 1/2 + okno u ZDROJE (payload pred 0x1F0 memcpy).",
                .help2  = "Zapnout MIMO LV, pak do LV, pak zoom x5 a zpet X1 (rekonfigurace).",
            },
            {
                .name   = "B1102-B mmio",
                .priv   = (int*)&b1102_b_cfg,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "Totez, ale okno pres MMIO C0F3B054. Zaloha, kdyz A neprojde.",
                .help2  = "Zapinat jen jednu z dvojice A/B naraz.",
            },
            {
                .name   = "B1015-OVL",
                .priv   = (int*)&b1015_ovl_cfg,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "Canonuv prekryv (cerne pruhy) v LV. Default OFF. ML texty zustavaji.",
                .help2  = "OFF = Canon nekresli do BMP vrstvy, takze pod pruhy uvidis obraz.",
            },
            {
                .name   = "B950-x5 Bilal FOV sada",
                .shidden = 1,   /* B985: jedna položka v menu */
                .priv   = (int*)&b950_mode_cfg,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "Cil = dostat do nahledu SPODEK. Zapnuti PREPNE kameru do x5 SAMO.",
                .help2  = "Bilalova height-recover sada v jeho poradi, armovana uz z 1x:\n"
                          "  1 EDMAC#24 redirect (make-room; bez nej se dle Bilala poskodi RAW)\n"
                          "  2 C0F08184 = (RAW_V-1) + recover  (val-match 0x563 = x5 okno)\n"
                          "  3 EDMAC#9 vertical ya = totez\n"
                          "  4 verbatim 1x3 readout v x5 (raw zustava 5.7K; bisekce L4 = zdrave)\n"
                          "PROC x5: shrink, ktery B102 rozjel v X1, sedi ZA 1274-radkovym YUV\n"
                          "bufferem - zmensil by uz oriznuty obraz. Scaler, co umi zmensit PRED\n"
                          "nim, je rec4 develop scaler a ten zije v x5 (B80). V X1 develop zadnou\n"
                          "vlastni V-decimaci nema (overeno 2026-07-28 z vice stran).\n"
                          "PROC TED, KDYZ B920 SELHAL: B920 nepadl na substituci (ta je hotova a\n"
                          "klicovana HODNOTOU), ale na armovacim bloku podminenem lv_dispsize==5.\n"
                          "B950 armuje uz v 1x; do x5 prejde toutez cestou jako 3.3K (predehrati pod\n"
                          "gui_uilock, pak set_lv_zoom) + B834 converge.\n"
                          "TEST: studeny start -> Crop mood 1x3 -> tuto polozku ON -> kamera si\n"
                          "      sama skoci do x5 -> nechat ~20 s -> ven z LV -> logy ->\n"
                          "      /ml_5d/analyze_run.sh\n"
                          "KLIC: DVLP 08184 = 961 (2401) pri ds=5 + ed9s subs>0 + army e24=3 hivw=7\n"
                          "      + req==app + LVBUF: LIVE, a v RUN_ANALYSIS.png musi PRIJET SPODEK.\n"
                          "Kdyz sada dosedne a obraz se nezmeni -> sweep polozky 'B950 recover'\n"
                          "(u Bilala taky empiricky: 22 / 171 / 284 / 820).\n",
            },
            {
                .name   = "B957 dira (5,4)  [default ON]",
                .shidden = 1,   /* B985: jedna položka v menu */
                .priv   = (int*)&b957_holes_cfg,
                .max    = 3,
                .choices = CHOICES("OFF", "AUTO dle B956", "jen kopie", "shrink 1904x800"),
                .help   = "Zaplni prazdne entry (4,4)(5,4)(6,4) v LESRSZ tabulce.",
                .help2  = "Prazdna (5,4) = prokazany zdroj Err70 v x5 (HANG: mi=5/4 selOutV=0).\n"
                          "1 = jen kopie minor-0 tehoz majoru (izoluje Err70, B901).\n"
                          "2 = navic (5,4) prestavena na aktivni shrink 1904x2402 -> 1904x800.\n"
                          "Zapisuje se jen v 1x, nezavisle na B950; navrat = vynulovat.\n"
                          "BBOX: B957 h= skip= done= (skip: 1=off 2=preset 4=!lv 8=ds 16=mi1 32=prepina 64=hotovo).",
            },
            {
                .name   = "B956 payload varianta",
                .shidden = 1,   /* B985: jedna položka v menu */
                .priv   = (int*)&b956_menu_cfg,
                .max    = 2,
                .choices = CHOICES("OFF", "1: inV 2402 + quad 1/3", "2: inV 800 + quad 1/1"),
                .help   = "POZOR: kdyz 'DECIMACE 2402->800' neni OFF, tahle polozka se IGNORUJE.",
                .help2  = "Rekne EEKO pravdu o vstupu: payload +0x15c=1904, +0x164=2402.\n"
                          "B950 sama dosedla (08184=2401, EDMAC#9), ale downstream zustal\n"
                          "na nativnich 1152x768 = rozstrihane pruhy. Poradi te2 se NEMENI\n"
                          "(quad idx=5 je 1/1), takze SIZE i 1A00C vyjdou 1904x2402 samy.\n"
                          "Klic v BBOX: 'B956 pay=1 subs>0 n164=962' + 11394/1a00c = 9610770.",
            },
            {
                .name   = "DECIMACE 2402->800  (B984)",
                .shidden = 1,   /* B985: jedna položka v menu */
                .priv   = (int*)&b983_dec_cfg,
                .max    = 3,
                .choices = CHOICES("OFF", "HD-V jednotka C0F11BCC", "te2 scaler + quad 1/3", "obe naraz - diag"),
                .help   = "KDO zmensi 2402 radku developu na 800. PREBIJI polozku B956 (drzi ji na 1).",
                .help2  = "1 = Bilaluv fit stupen C0F11BC8/BCC (u nej YUV_HD_S_V_E/YUV_HD_S_V).\n"
                          "    V nasich logech je NULA = nikdy naprogramovana -> to je ta chybejici\n"
                          "    decimace. Quad zustava 1/1. Klic: SCAL 11bc8=0 11bcc=1050... nenulove.\n"
                          "2 = B965 popis (flagy 0/0, pomer V 1/3) SPOLU s quad 1/3. B965 a B966\n"
                          "    mely kazdy jednu pulku; nikdy nebezely spolu. Klic: 11acc=10003 11ac8=0.\n"
                          "3 = obe naraz, jen diagnosticky - ceka se dvoji zmenseni (800/3=267).\n"
                          "Musi byt zapnuta SPOLU s 'B950-x5 Bilal FOV sada'.\n"
                          "BBOX: radek B983 (arm/hits/nat/wr) + SCAL 11bc8/11bcc/11bd8.",
            },
            {
                .name   = "B950 recover",
                .shidden = 1,   /* B985: jedna položka v menu */
                .priv   = (int*)&bilal_recover_cfg,
                .min    = 0,
                .max    = 900,
                .help   = "Bilaluv Preview_V_Recover: o kolik jit NAD skutecne RAW_V (2402).",
                .help2  = "Pricita se k C0F08184 i k EDMAC#9 ya (obe = (RAW_V-1) + recover).\n"
                          "U Bilala je to ciste empiricke - v jeho kodu ma presety 22, 171,\n"
                          "284 a 820. Sweepovat az KDYZ sada prokazatelne dosedla (DVLP/ed9s),\n"
                          "jinak se meri sum. Menit MIMO LV, pak do LV.\n",
            },
            {
                .name   = "B952 potlacit reinit bounce",
                .shidden = 1,   /* B985: jedna položka v menu */
                .priv   = (int*)&b952_nobounce,
                .max    = 1,
                .choices = CHOICES("OFF (normalni)", "ON (bez bounce)"),
                .help   = "A/B test: je ten zablesk se spodkem nas vlastni LV reinit bounce?",
                .help2  = "Merenim 2026-08-21 vyslo: geometrie se pres cely rozjezd LV NEMENI\n"
                          "(22 vzorku B951 = identicka cisla), dump 'T' vysel identicky s 'B',\n"
                          "a ve videu je epizoda bileho pruhu PRAVE JEDNA: 10,6-11,6 s = 1,0 s,\n"
                          "tesne pred prepnutim do 1x3. Kdyby ji delal zapis dumpu, byly by tri\n"
                          "(B, N, R). 1,0 s presne sedi na nas reinit bounce.\n"
                          "ON = prepnuti presetu uprostred LV NECHAT, ale potlacit jen bounce.\n"
                          "  zablesk ZMIZI   -> byl nas, stopa se zaviraa\n"
                          "  zablesk ZUSTANE -> je skutecny, postavim RAM-ring zachyt pres to okno\n"
                          "TEST: studeny start -> Crop mood 1x3 -> tuto polozku ON -> LV v 1x\n"
                          "      ~15 s -> ven z LV -> logy (+ rekni, jestli zablesk byl).\n",
            },
            {
                .name   = "B940 grace po startu ML",
                .shidden = 1,   /* B985: jedna položka v menu */
                .priv   = (int*)&b940_grace_s,
                .max    = 60,
                .unit   = UNIT_TIME,
                .help   = "Po startu ML N sekund NEDELAT NIC -> prvni LV je uplne stock.",
                .help2  = "User: C je taky stretch, a po per-LV delayi se objevil kaleidoskop.\n"
                          "Duvod obojiho: (1) i pri nativnim 6804=0528011B uz ma crop_rec\n"
                          "nainstalovane CMOS/ADTG/engio hooky, takze konfiguraci ovlivni -> stock\n"
                          "reference se ziska jen tak, ze modul chvili NEDELA NIC; (2) prepnuti\n"
                          "presetu ZA BEHU LV prekryje dva obrazy = kaleidoskop.\n"
                          "B940: prvnich N s po startu ML se neinstaluji hooky ani nenastavuje\n"
                          "preset; nasazeni se pak provede az kdyz LV NEBEZI, takze se projevi\n"
                          "pri dalsim vstupu do LV, ne uprostred nej.\n"
                          "POSTUP: zapnout kameru -> hned do LV -> nechat ~15 s (stock, tady vznikne\n"
                          "referencni snimek 'B') -> vystoupit z LV -> znovu do LV = uz s 1x3.\n"
                          "Default 20 s, OFF = puvodni chovani.\n"
            },
            {
                .name   = "set 25fps",
                .priv   = &set_25fps,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "OFF = default 24fps, ON = 25fps (anamorphic)",
                .help2  = "only anamorphic. Change to 25fps in canon menu for other presets\n"
            },
            {
                .name   = "focus aid",
                .priv   = &zoomaid,
                .max    = 1,
                .choices = CHOICES("OFF", "default mode"),
                .help   = "x10 zoom when pressing halfshutter(all presets, manual focus)",
            },
            {
                .name   = "x3crop",
                .priv   = &x3crop,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "Turns 45/48/50/60 fps into x3 crop modes)",
            },
            {
                .name   = "iso climb",
                .priv   = &isoclimb,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "Fast access to iso (NOT working with autoiso)",
                .help2  = "push up/down to climb between 100-3200 iso\n"
            },
            {
                .name   = "max iso",
                .priv   = &isoauto,
                .max    = 3,
                .choices = CHOICES("OFF", "400", "800", "1600"),
                .help   = "Restrict autoiso to max 400/800/1600",
                .help2  = "Select max iso. Turn on autoiso\n"
            },
            {
                .name   = "frame stop",
                .priv   = &framestop,
                .max    = 2,
                .choices = CHOICES("OFF", "2 frames", "3 frames"),
                .help   =  "cut recording after 2 or 3 frames",
            },
            {
                .name   = "frame burst",
                .priv   = &frameburst,
                .min    = 0,
                .max    = 10000,
                .unit   = UNIT_DEC,
                .help   =  "records specified amount of frames then stops",
            },
            {
                .name   = "iso average",
                .priv   = &isoaverage,
                .max    = 4,
                .choices = CHOICES("OFF", "iso100/400/1600", "iso200/800/3200", "+iso100/400/1600", "+iso200/800/3200"),
                .help   =  "(5D3 only)3 isos 100,400,1600 or iso 200,800,1600, 20 or 31(+) frames",
            },
            {
                .name   = "reg_713c",
                .priv   = &reg_713c,
                .min    = -2000,
                .max    = 2000,
                .unit   = UNIT_DEC,
                .help  = "Corruption? Combine with reg_7150",
                .advanced = 1,
            },
            {
                .name   = "reg_7150",
                .priv   = &reg_7150,
                .min    = -2000,
                .max    = 2000,
                .unit   = UNIT_DEC,
                .help  = "Corruption issues? Combine with reg_713c",
                .advanced = 1,
            },
            {
                .name   = "reg_6014",
                .priv   = &reg_6014,
                .min    = -100000,
                .max    = 100000,
                .unit   = UNIT_DEC,
                .help  = "Alter frame rate. Combine with reg_6008",
                .advanced = 1,
            },
            {
                .name   = "reg_6008",
                .priv   = &reg_6008,
                .min    = -10000,
                .max    = 10000,
                .unit   = UNIT_DEC,
                .help  = "Alter frame rate. Combine with reg_6014",
                .advanced = 1,
            },
            {
                .name   = "reg_800c",
                .priv   = &reg_800c,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "line skipping",
                .advanced = 1,
            },
            {
                .name   = "reg_8000",
                .priv   = &reg_8000,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "x3zoom",
                .advanced = 1,
            },
            {
                .name   = "reg_8183",
                .priv   = &reg_8183,
                .min    = -2000,
                .max    = 2000,
                .unit   = UNIT_DEC,
                .help  = "Aliasing, moiré mcm rewired mode",
                .advanced = 1,
            },
            {
                .name   = "reg_8184",
                .priv   = &reg_8184,
                .min    = -2000,
                .max    = 2000,
                .unit   = UNIT_DEC,
                .help  = "Aliasing, moiré mcm rewired mode",
                .advanced = 1,
            },
            {
                .name   = "reg_6800_height",
                .priv   = &reg_6800_height,
                .min    = -2000,
                .max    = 2000,
                .unit   = UNIT_DEC,
                .help  = "height offset",
                .advanced = 1,
            },
            {
                .name   = "reg_6800_width",
                .priv   = &reg_6800_width,
                .min    = -2000,
                .max    = 2000,
                .unit   = UNIT_DEC,
                .help  = "width offset",
                .advanced = 1,
            },
            {
                .name   = "reg_6804_height",
                .priv   = &reg_6804_height,
                .min    = -2000,
                .max    = 2000,
                .unit   = UNIT_DEC,
                .help  = "Alter height.",
                .advanced = 1,
            },
            {
                .name   = "reg_6804_width",
                .priv   = &reg_6804_width,
                .min    = -2000,
                .max    = 2000,
                .unit   = UNIT_DEC,
                .help  = "Alter width. Scrambles preview",
                .advanced = 1,
            },
            {
                .name   = "reg_83d4",
                .priv   = &reg_83d4,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "Preview engdrvout",
                .advanced = 1,
            },
            {
                .name   = "reg_83dc",
                .priv   = &reg_83dc,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "Preview engdrvout",
                .advanced = 1,
            },
            {
                .name   = "reg_8024",
                .priv   = &reg_8024,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "Preview engdrvout",
                .advanced = 1,
            },
            {
                .name   = "CMOS[1]",
                .priv   = &cmos1,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "Vertical offset",
                .advanced = 1,
            },
            {
                .name   = "CMOS[2]",
                .priv   = &cmos2,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "Horizontal offset",
                .advanced = 1,
            },
            {
                .name   = "CMOS[3]",
                .priv   = &cmos3,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "Analog iso on 6D",
                .advanced = 1,
            },
            {
                .name   = "CMOS[4]",
                .priv   = &cmos4,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "Hot/cold pixel",
                .advanced = 1,
            },
            {
                .name   = "CMOS[5]",
                .priv   = &cmos5,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "Fine vertical offset, black area maybe",
                .advanced = 1,
            },
            {
                .name   = "CMOS[6]",
                .priv   = &cmos6,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "Iso 50 or timing related",
                .advanced = 1,
            },
            {
                .name   = "CMOS[7]",
                .priv   = &cmos7,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "Image fading out; 6D, 700D: vertical offset",
                .advanced = 1,
            },
            {
                .name   = "CMOS[8]",
                .priv   = &cmos8,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "Unknown, used on 6D",
                .help2  = "Use for horizontal centering.",
                .advanced = 1,
            },
            {
                .name   = "CMOS[9]",
                .priv   = &cmos9,
                .max    = 0xFFF,
                .unit   = UNIT_HEX,
                .help   = "?",
                .advanced = 1,
            },
            {
                .name   = "reg_gain",
                .priv   = &reg_gain,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "Alter bit depth",
                .advanced = 1,
            },
            {
                .name   = "reg_timing1",
                .priv   = &reg_timing1,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "PowSaveTim reg 8172, 8178, 8196",
                .advanced = 1,
            },
            {
                .name   = "reg_timing2",
                .priv   = &reg_timing2,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "PowSaveTim reg 8179, 8197",
                .advanced = 1,
            },
            {
                .name   = "reg_timing3",
                .priv   = &reg_timing3,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "PowSaveTim reg 8173",
                .advanced = 1,
            },
            {
                .name   = "reg_timing4",
                .priv   = &reg_timing4,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "PowSaveTim reg 82f8, 82f9",
                .advanced = 1,
            },
            {
                .name   = "reg_timing5",
                .priv   = &reg_timing5,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "PowSaveTim reg 6014",
                .advanced = 1,
            },
            {
                .name   = "reg_timing6",
                .priv   = &reg_timing6,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "PowSaveTim reg 82b6",
                .advanced = 1,
            },
            {
                .name   = "reg_6824",
                .priv   = &reg_6824,
                .min    = -500,
                .max    = 500,
                .unit   = UNIT_DEC,
                .help  = "PowSaveTim reg 6824, 6828, 682c, 6830",
                .advanced = 1,
            },
            {
                .name   = "reg_skip_left",
                .priv   = &reg_skip_left,
                .min    = -1000,
                .max    = 1000,
                .unit   = UNIT_DEC,
                .help  = "skip left",
                .advanced = 1,
            },
            {
                .name   = "reg_skip_right",
                .priv   = &reg_skip_right,
                .min    = -1000,
                .max    = 1000,
                .unit   = UNIT_DEC,
                .help  = "skip right",
                .advanced = 1,
            },
            {
                .name   = "reg_skip_top",
                .priv   = &reg_skip_top,
                .min    = -1000,
                .max    = 1000,
                .unit   = UNIT_DEC,
                .help  = "skip top",
                .advanced = 1,
            },
            {
                .name   = "reg_skip_bottom",
                .priv   = &reg_skip_bottom,
                .min    = -1000,
                .max    = 1000,
                .unit   = UNIT_DEC,
                .help  = "skip bottom",
                .advanced = 1,
            },
            {
                .name   = "reg_bl",
                .priv   = &reg_bl,
                .min    = -1000,
                .max    = 1000,
                .unit   = UNIT_DEC,
                .help  = "black level for reduced bitdepths(not affecting recordings)",
                .advanced = 1,
            },
            {
             .name   = "CMOS[1] lo",
             .priv   = &cmos1_lo,
             .max    = 63,
             .unit   = UNIT_DEC,
             .help   = "Start scanline (very rough). Use for vertical positioning.",
             .advanced = 1,
             },
             {
             .name   = "CMOS[1] hi",
             .priv   = &cmos1_hi,
             .max    = 63,
             .unit   = UNIT_DEC,
             .help   = "End scanline (very rough). Increase if white bar at bottom.",
             .help2  = "Decrease if you get strange colors as you move the camera.",
             .advanced = 1,
             },
            /* not used atm
             {
             .name   = "Target YRES",
             .priv   = &target_yres,
             .update = target_yres_update,
             .max    = 3870,
             .unit   = UNIT_DEC,
             .help   = "Desired vertical resolution (only for presets with higher resolution).",
             .help2  = "Decrease if you get corrupted frames (dial the desired resolution here).",
             .advanced = 1,
             },
             {
             .name   = "Delta ADTG 0",
             .priv   = &delta_adtg0,
             .min    = -500,
             .max    = 500,
             .unit   = UNIT_DEC,
             .help   = "ADTG 0x8178, 0x8196, 0x82F8",
             .help2  = "May help pushing the resolution a little. Start with small increments.",
             .advanced = 1,
             },
             {
             .name   = "Delta ADTG 1",
             .priv   = &delta_adtg1,
             .min    = -500,
             .max    = 500,
             .unit   = UNIT_DEC,
             .help   = "ADTG 0x8179, 0x8197, 0x82F9",
             .help2  = "May help pushing the resolution a little. Start with small increments.",
             .advanced = 1,
             },
             {
             .name   = "Delta HEAD3",
             .priv   = &delta_head3,
             .min    = -500,
             .max    = 500,
             .unit   = UNIT_DEC,
             .help2  = "May help pushing the resolution a little. Start with small increments.",
             .advanced = 1,
             },
             {
             .name   = "Delta HEAD4",
             .priv   = &delta_head4,
             .min    = -500,
             .max    = 500,
             .unit   = UNIT_DEC,
             .help2  = "May help pushing the resolution a little. Start with small increments.",
             .advanced = 1,
             }, */
            MENU_ADVANCED_TOGGLE,
            MENU_EOL,
        },
    },
};


static struct menu_entry shutter_range_menu[] =
{
    {
                .name       = "Shutter range",
                .priv       = &shutter_range,
                .max        = 1,
                .choices    = CHOICES("Original", "Full range"),
                .help       = "Full range = from 1fps and faster ",
                .help2      = "Original: default range used by Canon in selected video mode.\n"
    },
};

static struct menu_entry bitdepth_menu[] =
{
    {
    .name   = "Bitdepth",
    .priv   = &bitdepth,
    .max    = 4,
    .choices = CHOICES("OFF", "8 bit", "9 bit", "10 bit", "12 bit"),
    .help   = "Alter bitdepth\n",
    .help2  = "Not active when crop rec set to OFF\n"
    },
};

    static struct menu_entry ratios_menu[] =
    {
        {
        .name   = "Ratio",
        .priv   = &ratios,
        .max    = 3,
        .choices = CHOICES("OFF", "2.39:1", "2.35:1", "16:9"),
        .help       = "Access three global ratios",
        .help2   = "only anamorphic preset\n"
        },
    };

static unsigned int crop_rec_keypress_cbr(unsigned int key)
{
    
    /* iso climbing feature */
    if (is_5D3 && isoclimb != 0x0 && isopatch && !gui_menu_shown() && is_movie_mode() && lens_info.raw_iso != 0x0 && (key == MODULE_KEY_PRESS_UP || key == MODULE_KEY_PRESS_DOWN))
    {
        isopatch = 0;
        isopatchoff = 0;
        if (shamem_read(0xC0F0b12c) == 0x11)
        {
            if (key == MODULE_KEY_PRESS_UP) isoclimb = 0x2;
            if (key == MODULE_KEY_PRESS_DOWN)
            {
                NotifyBox(1000, "iso 100 reached!");
                return 0;
            }
        }
        else if (shamem_read(0xC0F0b12c) == 0x12)
        {
            if (key == MODULE_KEY_PRESS_UP) isoclimb = 0x3;
            if (key == MODULE_KEY_PRESS_DOWN) isoclimb = 0x1;
        }
        else if (shamem_read(0xC0F0b12c) == 0x13)
        {
            if (key == MODULE_KEY_PRESS_UP) isoclimb = 0x4;
            if (key == MODULE_KEY_PRESS_DOWN) isoclimb = 0x2;
        }
        else if (shamem_read(0xC0F0b12c) == 0x14)
        {
            if (key == MODULE_KEY_PRESS_UP) isoclimb = 0x5;
            if (key == MODULE_KEY_PRESS_DOWN) isoclimb = 0x3;
        }
        else if (shamem_read(0xC0F0b12c) == 0x15)
        {
            if (key == MODULE_KEY_PRESS_UP) isoclimb = 0x6;
            if (key == MODULE_KEY_PRESS_DOWN) isoclimb = 0x4;
        }
        else if (shamem_read(0xC0F0b12c) == 0x16)
        {
            if (key == MODULE_KEY_PRESS_UP) isoclimb = 0x7;
            if (key == MODULE_KEY_PRESS_DOWN) isoclimb = 0x5;
        }
        else if (shamem_read(0xC0F0b12c) == 0x17)
        {
            if (key == MODULE_KEY_PRESS_UP)
            {
                NotifyBox(1000, "iso 6400 reached!");
                return 0;
            }
            if (key == MODULE_KEY_PRESS_DOWN) isoclimb = 0x6;
        }
        return 0;
    }
    
    return 1;
}


static int crop_rec_needs_lv_refresh()
{
    if (!lv)
    {
        return 0;
    }
    
    /* B833 — menu_set only on CHANGE, not on every predicate evaluation (this function is
     * polled; menu API calls per tick are a task-starve source — HANG.LOG SLOW(task-starve)
     * with armed=0). */
    static int ratios_prev = -1;
    if (ratios != ratios_prev)
    {
        ratios_prev = ratios;
        if (ratios == 1) menu_set_str_value_from_script("RAW video", "Aspect ratio", "2.39:1", 5);
        if (ratios == 2) menu_set_str_value_from_script("RAW video", "Aspect ratio", "2.35:1", 6);
        if (ratios == 3) menu_set_str_value_from_script("RAW video", "Aspect ratio", "16:9", 10);
    }

    /* We don´t want this when in photo mode I assume */
    if (!is_movie_mode()) return 0;

    /* B833 — x5 keeper MOVED OUT of this predicate into crop_rec_polling_cbr. B831 put
     * set_lv_zoom(5)+uilock here = side effect on EVERY evaluation, even with lv_dispsize
     * already 5 → PROP_LV_DISPSIZE churn → oscillation + task-starve. Bilal's keeper is
     * `if (lv_dispsize == 1) set_zoom(5);` in the polling CBR — self-limiting. */

    if (CROP_PRESET_MENU)
    {
        if (is_supported_mode())
        {
            /* B835 — the unconditional `|| is_5D3` made this return 1 on EVERY evaluation,
             * so every ML-menu close in LV fired the double set_zoom bounce. In the x1 world
             * that was survivable; parked in x5 each bounce is a freeze coin-flip (2026-08-16
             * unarmed boot: pt0002_004_R WT trace — src=S refresh bursts stop at +36.9s,
             * decoder heartbeat continues, BBOX req=07/app=17 = reconfigure never completed).
             * Keep the always-refresh only in x1 (asintes preset apply path). */
            if (!patch_active || CROP_PRESET_MENU != crop_preset || (is_5D3 && lv_dispsize == 1))
            {
                return 1;
            }
        }
    }
    else /* crop disabled */
    {
        if (patch_active)
        {
            return 1;
        }
    }
    
    return 0;
}

static void center_canon_preview()
{
    /* center the preview window on the raw buffer */
    /* overriding these registers once will do the trick...
     * ... until the focus box is moved by the user */
    int old = cli();
    
    uint32_t pos1 = shamem_read(0xc0f383d4);
    uint32_t pos2 = shamem_read(0xc0f383dc);
    
    if ((pos1 & 0x80008000) == 0x80008000 &&
        (pos2 & 0x80008000) == 0x80008000)
    {
        /* already centered */
        sei(old);
        return;
    }
    
    int x1 = pos1 & 0xFFFF;
    int x2 = pos2 & 0xFFFF;
    int y1 = pos1 >> 16;
    int y2 = pos2 >> 16;
    
    if (x2 - x1 != 299 && y2 - y1 != 792)
    {
        /* not x5/x10 (values hardcoded for 5D3) */
        sei(old);
        return;
    }
    
    int raw_xc = (146 + 3744) / 2 / 4;  /* hardcoded for 5D3 */
    int raw_yc = ( 60 + 1380) / 2;      /* values from old raw.c */
    
    if (1)
    {
        /* use the focus box position for moving the preview window around */
        /* don't do that while recording! */
        dbg_printf("[crop_rec] %d,%d ", raw_xc, raw_yc);
        raw_xc -= 146 / 2 / 4;  raw_yc -= 60 / 2;
        /* this won't change the position if the focus box is centered */
        get_afframe_pos(raw_xc * 2, raw_yc * 2, &raw_xc, &raw_yc);
        raw_xc += 146 / 2 / 4;  raw_yc += 60 / 2;
        raw_xc &= ~1;   /* just for consistency */
        raw_yc &= ~1;   /* this must be even, otherwise the image turns pink */
        raw_xc = COERCE(raw_xc, 176, 770);  /* trial and error; image pitch changes if we push to the right */
        raw_yc = COERCE(raw_yc, 444, 950);  /* trial and error; broken image at the edges, outside these limits */
        dbg_printf("-> %d,%d using focus box position\n", raw_xc, raw_yc);
    }
    int current_xc = (x1 + x2) / 2;
    int current_yc = (y1 + y2) / 2;
    int dx = raw_xc - current_xc;
    int dy = raw_yc - current_yc;
    
    if (dx || dy)
    {
        /* note: bits 0x80008000 appear to have no effect,
         * so we'll use them to flag the centered zoom mode,
         * e.g. for focus_box_get_raw_crop_offset */
        dbg_printf("[crop_rec] centering zoom preview: dx=%d, dy=%d\n", dx, dy);
        EngDrvOutLV(0xc0f383d4, PACK32(x1 + dx, y1 + dy) | 0x80008000);
        EngDrvOutLV(0xc0f383dc, PACK32(x2 + dx, y2 + dy) | 0x80008000);
    }
    
    sei(old);
}

/* faster version than the one from ML core */
static void set_zoom(int zoom)
{
    if (RECORDING) return;
    if (is_movie_mode() && video_mode_crop) return;
    zoom = COERCE(zoom, 1, 10);
    if (zoom > 1 && zoom < 10) zoom = 5;
    prop_request_change_wait(PROP_LV_DISPSIZE, &zoom, 4, 1000);
}

static void iso()
{
    if (RECORDING) return;
    
    if (isoclimb == 0x1 && lens_info.raw_iso != 0x48) menu_set_str_value_from_script("Expo", "ISO", "100", 1);
    if (isoclimb == 0x2 && lens_info.raw_iso != 0x50) menu_set_str_value_from_script("Expo", "ISO", "200", 1);
    if (isoclimb == 0x3 && lens_info.raw_iso != 0x58) menu_set_str_value_from_script("Expo", "ISO", "400", 1);
    if (isoclimb == 0x4 && lens_info.raw_iso != 0x60) menu_set_str_value_from_script("Expo", "ISO", "800", 1);
    if (isoclimb == 0x5 && lens_info.raw_iso != 0x68) menu_set_str_value_from_script("Expo", "ISO", "1600", 1);
    if (isoclimb == 0x6 && lens_info.raw_iso != 0x70) menu_set_str_value_from_script("Expo", "ISO", "3200", 1);
    if (isoclimb == 0x7 && lens_info.raw_iso != 0x78) menu_set_str_value_from_script("Expo", "ISO", "6400", 1);
    
    if (lens_info.raw_iso == 0x80)
    {
        menu_set_str_value_from_script("Expo", "ISO", "6400", 1);
        isoclimb = 0x7;
    }
}


/* B835 — path-transition semaphore (Bilal rule: gate on the LIVE state, never issue a
 * reconfigure while one is in flight). fn_188b8 state struct: +0x28 = REQ mask, +0x2c = APP
 * (completion) mask — the same pair cam_dump prints as req=XX/YY. The unarmed x5 freeze
 * (2026-08-16) died exactly in a req=07/app=17 mid-transition window. */
static int lv_path_transition_busy(void)
{
    return MEM(0x01E8053C + 0x28) != MEM(0x01E8053C + 0x2c);
}

/* B866 — phase bookkeeping: every transition also lands in a nibble history + a boot-wide
 * max, because BBOX.TXT only keeps the LAST 2s state and the per-dump logs carry no BBOX —
 * the whole B865 test day was undiagnosable from a single final snapshot. */
static void anamorf_set_phase(int p)
{
    anamorf_phase = p;
    anamorf_hist = (anamorf_hist << 4) | (p & 0xF);
    if (p > anamorf_phmax) anamorf_phmax = p;
}

/* when closing ML menu, check whether we need to refresh the LiveView */
/* ===== B985 — PŘÍPRAVA TABULEK JAKO SAMOSTATNÁ FUNKCE ==============================
 * Vytaženo z `crop_rec_polling_cbr` beze změny obsahu. Důvod: zápis do LESRSZ/quad
 * tabulek smí jen v X1 (`b957_skip` bit 8 = `ds != 1`), jenže testovací postup
 * „nejdřív ručně do x5, teprve pak zapnout sadu" znamená, že v okamžiku armování
 * jsme UŽ v x5 a okno je zavřené — běh 2026-08-23 10:43 skončil s
 * `B957 skip=38 rdy=0 (5,4)out=1152/768`, tedy popis se nikdy nezapsal.
 * Jako funkci ji teď jde zavolat i UVNITŘ re-bounce, přesně ve chvíli, kdy jsme
 * pod `gui_uilock` na X1 — a uživatel nemusí choreografovat vůbec nic. */
/* ===== B986 — ustálení před sáhnutím na zoom ========================================
 * ⚠️ ATRIBUCE (user mě opravil 2026-08-23): `eosm_lv_guard` se SETTLE/QUIET/STABLE je
 * v `Crop-mood-eosm-slim-gui` (163 výskytů), ale v Bilalově originálu
 * `magiclantern_bilal/modules/crop_rec/crop_rec.c` **0 výskytů** = NENÍ JEHO.
 * Bilalův keeper je HOLÝ: `if (lv_dispsize == 1) set_zoom(5);` v idle smyčce pod
 * `is_DIGIC_5 && lv && CROP_PRESET_MENU && !RECORDING && is_movie_mode()`, komentář
 * „our presets works only in x5 mode". Žádné ustálení, žádný strop zotavení.
 * Viz [[reference_bilal_tree_vs_slim_gui]].
 *
 * Čekání si tady přesto necháváme, ale z NAŠICH důkazů, ne z jeho kódu:
 *   B948 — změna geometrie za běhu LV = kaleidoskop/freeze
 *   B835 — nesahat doprostřed cizího přechodu (`lv_path_transition_busy`)
 *   B944 — nativní cesta je `prop_request_change_wait` + `wait_lv_frames`
 * Konstanty jsou převzaté ze slim buildu jako rozumný začátek, ne jako Bilalova hodnota.
 *
 * ⛔ STROP ZOTAVENÍ ZRUŠEN: Bilal x5 vrací POKAŽDÉ. Kdybychom po dvou pokusech přestali,
 * zůstaneme v X1 se vším armovaným = přesně ten kompromitovaný test, kvůli kterému tohle
 * celé vzniklo. `b986_ret` proto jen počítá, nic neblokuje. */
#define B986_SETTLE_MS   350
#define B986_QUIET_MS    120
#define B986_STABLE_N    3
static uint32_t b986_x1_ms = 0, b986_quiet_ms = 0;
static int      b986_stable = 0;

static int b986_calm_ok(void)
{
    uint32_t now = (uint32_t)get_ms_clock();
    if (lv_dispsize != 1) { b986_x1_ms = 0; b986_stable = 0; b986_quiet_ms = 0; return 1; }
    if (!b986_x1_ms) { b986_x1_ms = now; b986_stable = 0; b986_quiet_ms = 0; }
    if (lv_path_transition_busy()) { b986_stable = 0; b986_quiet_ms = 0; return 0; }
    if (now - b986_x1_ms < B986_SETTLE_MS) return 0;      /* SETTLE */
    if (++b986_stable < B986_STABLE_N)     return 0;      /* STABLE_FRAMES */
    if (!b986_quiet_ms) b986_quiet_ms = now;
    if (now - b986_quiet_ms < B986_QUIET_MS) return 0;    /* QUIET */
    return 1;                                            /* žádný strop — vracet vždy */
}

static void b957_prepare(void)
{
        static uint8_t  b963_sav[4][0xE8];
        static int      b963_saved = 0;
        static uint8_t  b966_qsav[0x38];
        static int      b966_qsaved = 0;
        const uint32_t DST[4] = { 0x01E4DAEC, 0x01E4DBD4, 0x01E4DF74, 0x01E4E3FC }; /* (4,4)(5,0)(5,4)(6,4) */
        const uint32_t SRC[4] = { 0x01E4D74C, 0x01E4DBD4, 0x01E4DBD4, 0x01E4E05C };
        uint32_t _mi1 = MEM(0x01E8053C + 0x10);
        int sk = 0;
        if (!b957_holes)                          sk |= 1;
        if (CROP_PRESET_MENU != CROP_PRESET_1x3)  sk |= 2;
        if (lv) {
            if (lv_dispsize != 1)                 sk |= 8;
            if (_mi1 == 5 || _mi1 == 6)           sk |= 16;
            if (lv_path_transition_busy())        sk |= 32;
        }
        /* B967 — CÍL A KONTROLA SE POČÍTAJÍ VŽDY, uvnitř okna zůstaly jen ZÁPISY.
         * Běh B966 spadl na tom, že `b957_want` i `b957_ready` seděly UVNITŘ `if (!sk)`.
         * Jakmile se okno zavřelo (jsme v x5), držely starou hodnotu `want=0` — a interlock
         * pak prošel podmínkou „nechceme to", i když jsme to chtěli. Interlock, který se ptá
         * na zastaralý cíl, není interlock.
         * Teď: cíl (`shrink`, `want_in`, `want_ov`) i kontrola (`b957_ready`) se počítají
         * každý tik z menu a z ŽIVÉHO obsahu tabulky. Dokud popis nesedí, `rdy=0` → do x5
         * se nejede → zůstáváme v X1 → okno pro zápis je otevřené → zapíše se → `rdy=1`.
         * Smyčka se tím uzavírá sama a nezáleží na tom, KDY si user položku přepne. */
        int shrink = (b957_holes == 3) || (b957_holes == 1 && b950_mode && b956_menu);
        uint32_t want_in = shrink ? 1904u : MEM(0x01E4DBD4 + 0x00);
        uint32_t want_ov = shrink ?  800u : MEM(0x01E4DBD4 + 0x08);
        b957_want = shrink;
        b957_ready = (MEM(0x01E4DBD4 + 0x00) == want_in && MEM(0x01E4DBD4 + 0x08) == want_ov
                   && MEM(0x01E4DF74 + 0x00) == want_in && MEM(0x01E4DF74 + 0x08) == want_ov
                   && (!shrink || b956_menu == 2 || (b983_dec & 1)
                       || (MEM(B966_QUAD5 + 0x08) == 1 && MEM(B966_QUAD5 + 0x0c) == 3
                           && MEM(B966_QUAD5 + 0x30) == 3))   /* B989: i režim stupně */
                   /* B983 — interlock musí vidět i shrink pole, jinak se do x5 jede
                    * s polovinou popisu (přesně to zabilo B947/B948). */
                   && (!shrink || !(b983_dec & 2)
                       || (MEM(0x01E4DBD4 + 0x34) == 0 && MEM(0x01E4DBD4 + 0x54) == 3
                        && MEM(0x01E4DF74 + 0x34) == 0 && MEM(0x01E4DF74 + 0x54) == 3)));
        if (!sk) {
            if (!b963_saved) {                       /* nativní podoba pro návrat */
                for (int e = 0; e < 4; e++)
                    for (int i = 0; i < 0xE8; i += 4)
                        *(uint32_t*)&b963_sav[e][i] = MEM(DST[e] + i);
                b963_saved = 1;
            }
            /* (4,4) a (6,4) = jen kopie vlastního minor-0 (pojistka proti driftu do x10) */
            for (int e = 0; e < 4; e += 3) {
                if (MEM(DST[e] + 0x00) == MEM(SRC[e] + 0x00)) continue;
                for (int i = 0; i < 0xE8; i += 4) MEM(DST[e] + i) = MEM(SRC[e] + i);
                MEM(DST[e] + 0xd0) = 3;
                b957_done++;
            }
            /* ===== B966 — ZMENŠENÍ PATŘÍ DO QUAD STUPNĚ, NE AŽ DO DISPLEJE ==============
             * Běh B965 byl první, kde sedělo úplně všechno: popis (5,4) = in 1904x2402 →
             * out 1904x800, selektor na něm (`sel=df74 selOut=1904/800`), a **scaler se
             * poprvé opravdu naprogramoval**: `11acc=0x00010003` (1/3), `11ac8=0` (DOWN).
             * Payload 1904x2402 dorazil (`M04 rec=5 -> 770/962`), ingest 2401 držel.
             * A přesto Err70 — `req/app = 13/07`, tedy požadavek visí a EEKO ho nedokončí,
             * `pcOUT` zůstalo na 1904x1274.
             * Důvod je aritmetický a dá se spočítat, ne hádat:
             *   fn15178: SIZE = quad_poměr x payload dims. Quad idx=5 je 1/1 (přečteno z
             *   `eeko_main.bin`), takže SIZE = 1904 x 2402 = **9 146 816 B**, kdežto HD buffer
             *   je 1904 x 1274 x 2 = **4 851 392 B** (přesně velikost dumpů `_hd.yuv`).
             *   Skoro dvojnásobek → job nemá kam zapsat → nikdy nedoběhne → abort semafor.
             * Zmenšit to až displejovým scalerem je pozdě: ten sedí AŽ ZA tímhle bufferem.
             * Proto se poměr přesune o stupeň výš — do quad tabulky:
             *   quad idx=5 V = 1/3  →  SIZE = 1904 x 800 = 3 046 400 B  (pohodlně se vejde)
             * a displejový popis se vrátí k prověřenému tvaru (1,4): bypass, jen s V=800.
             * ⚠️ fn15178 shodí ASSERT, když `payload[+0x04] != 0` a quad ≠ {1,1,1,1} (B77),
             * proto se v substituované zprávě `p[0x04]` nuluje. */
            /* B974 — quad se mění JEN u varianty 1 (inV=2402). U varianty 2 (inV=800) musí
             * zůstat 1/1, protože právě tehdy se výstup a kompozitorové okno rovnají. */
            /* B983 — quad se mění JEN tehdy, když zmenšuje displejový stupeň (dec=2).
             * Když fit dělá HD-V jednotka (dec=1/3), zůstává quad 1/1: SIZE má pak nést
             * ROZSAH ZPRACOVÁNÍ (2402), ne velikost bufferu — tak to má Bilal na EOSM,
             * kde `C0F11B9C`/`C0F1A00C` = Preview_V (2538) a do bufferu 1056x704 to
             * nacpe právě stretch jednotka. */
            /* B990 — `!(b983_dec & 1)` PRYČ. Volba 2 nastavuje `b983_dec = 1` (HD-V),
             * čímž si sama vypnula zápis quadu — běh 2026-08-23 15:38 to ukázal jako
             * `Q5=1/1 m=1/1`, tedy quad se vůbec nezměnil, i když to byl smysl volby 2.
             * Ta podmínka měla původně bránit dvojímu zmenšení kvůli HD-V jednotce —
             * jenže ta je na 5D3 MRTVÁ (0 volajících v ROM), takže nemá co zdvojovat. */
            int q_need = (shrink && b956_menu != 2);
            if (q_need) {
                if (MEM(B966_QUAD5 + 0x08) != 1 || MEM(B966_QUAD5 + 0x0c) != 3) {
                    if (!b966_qsaved) {
                        for (int i = 0; i < 0x38; i += 4)
                            *(uint32_t*)&b966_qsav[i] = MEM(B966_QUAD5 + i);
                        b966_qsaved = 1;
                    }
                    MEM(B966_QUAD5 + 0x00) = 1;  MEM(B966_QUAD5 + 0x04) = 1;   /* H 1/1 */
                    MEM(B966_QUAD5 + 0x08) = 1;  MEM(B966_QUAD5 + 0x0c) = 3;   /* V 1/3 */
                    /* ===== B989 — CHYBĚJÍCÍ POLE QUAD ENTRY (+0x30/+0x34) ==============
                     * EEKO `FUN_01e149ce` (dekompilován 2026-08-23) čte quad entry takhle:
                     *     quad = 0x01E4C284 + g_config[0]*0x38;         (oba ukazatele
                     *     _DAT_01e14c24 = 0x01E81A80 (g_config), _DAT_01e14c2c = 0x01E4C284
                     *     přečteny přímo z `eeko_main.bin`)
                     *     FUN_01e05894(.., param_1, quad + 0x20);
                     *     FUN_01e050d6(.., 5, *(quad + 0x30), ..);
                     *     FUN_01e05442(.., 5, *(quad + 0x34), ..);
                     * ⇒ `+0x30`/`+0x34` jsou REŽIMY těch dvou stupňů, a my jsme je nikdy
                     * nenastavili — psali jsme jen poměry `+0x00..+0x0c`.
                     * Obsah tabulky (čteno z blobu):
                     *     idx 1  1/1 1/1        +30=3 +34=3     <- X1 record
                     *     idx 2  119/80 107/120 +30=3 +34=1     <- OPRAVDU převzorkovává
                     *     idx 3  119/80 637/426 +30=3 +34=3     <- OPRAVDU převzorkovává
                     *     idx 4  478/405 637/540 +30=3 +34=3    <- OPRAVDU převzorkovává
                     *     idx 5  1/1 1/1        +30=1 +34=1     <- x5  (náš)
                     *     idx 6  1/1 1/1        +30=1 +34=1     <- x10
                     * VŠECHNY indexy s reálným poměrem mají `+0x30 = 3`; x5/x10 mají `1`.
                     * To vysvětluje závěr z 08-22 („quad mění jen deklarovanou velikost"):
                     * poměr jsme nastavili, ale stupeň zůstal v režimu 1 = nepřevzorkovává.
                     * Proto se teď píše i režim — jinak je poměr dekorace.
                     * 🟡 Odvozeno z tabulky + dekompilace, kamerou zatím NEPOTVRZENO;
                     *    nativní podoba se ukládá v `b966_qsav` (celých 0x38), takže návrat
                     *    je kompletní. Detail: [[project_QA_rozpory_2026_08_23]]. */
                    MEM(B966_QUAD5 + 0x30) = 3;  MEM(B966_QUAD5 + 0x34) = 3;
                    b957_done++;
                }
            } else if (b966_qsaved) {   /* varianta 2 nebo vypnuto → quad zpět na nativní */
                for (int i = 0; i < 0x38; i += 4) MEM(B966_QUAD5 + i) = *(uint32_t*)&b966_qsav[i];
                b966_qsaved = 0;
            }
            /* (5,0) i (5,4) = tentýž popis, ať selektor sáhne kamkoli */
            int already = 0;
            /* B979 — `(5,0)` je NATIVNÍ x5 entry, kterou kamera používá i bez nás. Přepisovat ji
             * „pro jistotu" znamená sahat na běžný provoz i při vypnuté sadě — a běhy B976/B978
             * skončily zmrzlým obrazem, i když nebylo nic armované. Proto se `(5,0)` přepíše jen
             * když je sada zapnutá; `(5,4)` (což je díra, kterou nikdo jiný nepoužívá) a ostatní
             * díry se připravují vždy. */
            for (int e = (b950_mode ? 1 : 2); e <= 2; e++) {
                if (MEM(DST[e] + 0x00) == want_in && MEM(DST[e] + 0x08) == want_ov
                    && (!shrink || !(b983_dec & 2)
                        || (MEM(DST[e] + 0x34) == 0 && MEM(DST[e] + 0x54) == 3))) { already++; continue; }
                if (shrink) {
                    /* B966 — šablonou je (1,4) = 0x01E4CD54, tedy PROVĚŘENÝ tvar, kterým jede
                     * fungující 1x3 náhled v X1: bypass (flagy 1/1, in dims 0, poměr 1/1),
                     * padded dims 0, `+0xd0=3`. Jediná změna je výška: 1274 → 800, protože
                     * tolik teď EEKO na svém výstupu vyrobí (quad 1/3 z 2402).
                     * Zmenšení se tím přesouvá PŘED buffer; displej už jen předává dál. */
                    for (int i = 0; i < 0xE8; i += 4) MEM(DST[e] + i) = MEM(0x01E4CD54 + i);
                    MEM(DST[e] + 0x00) = 1904;
                    MEM(DST[e] + 0x08) =  800;
                    /* B983 doplněk 2 — B965 forma popisu: jednotka NENÍ bypass a poměr je
                     * skutečný. B965 tímhle poprvé naprogramoval scaler (`11acc=0x00010003`,
                     * `11ac8=0`); B966 to zahodil zpět na bypass, protože předpokládal, že
                     * zmenšuje quad. Teď jde obojí naráz. */
                    if (b983_dec & 2) {
                        MEM(DST[e] + 0x28) = 1904;  MEM(DST[e] + 0x2c) = 2402;  /* in  H/V */
                        MEM(DST[e] + 0x30) = 0;     MEM(DST[e] + 0x34) = 0;     /* !bypass */
                        MEM(DST[e] + 0x48) = 1;     MEM(DST[e] + 0x4c) = 1;     /* H 1/1   */
                        MEM(DST[e] + 0x50) = 1;     MEM(DST[e] + 0x54) = 3;     /* V 1/3   */
                    }
                } else {
                    for (int i = 0; i < 0xE8; i += 4)
                        MEM(DST[e] + i) = *(uint32_t*)&b963_sav[1][i];   /* nativní (5,0) */
                }
                MEM(DST[e] + 0xd0) = 3;
                b957_done++;
            }
            if (already == 2) sk |= 64;
        }
        b957_skip = sk;
        if (!b957_holes && b963_saved
            && (!lv || (lv_dispsize == 1 && _mi1 != 5 && _mi1 != 6 && !lv_path_transition_busy()))) {
            for (int e = 0; e < 4; e++)
                for (int i = 0; i < 0xE8; i += 4)
                    MEM(DST[e] + i) = *(uint32_t*)&b963_sav[e][i];
            b963_saved = 0; b957_done = 0;
            if (b966_qsaved) {
                for (int i = 0; i < 0x38; i += 4) MEM(B966_QUAD5 + i) = *(uint32_t*)&b966_qsav[i];
                b966_qsaved = 0;
            }
        }
}

static unsigned int crop_rec_polling_cbr(unsigned int unused)
{
    /* B843 — single-switch mirror (runs FIRST so the arm/variant edge blocks below see the
     * mapped values in the same tick). Edge-only: user can still poke the internals via
     * config/scripts without the mirror fighting them. */
    {
        static int x5_combo_prev = -1;
        if (x5_combo != x5_combo_prev) {
            x5_combo_prev = x5_combo;
            switch (x5_combo) {
                case 0: x5_1x3_arm = 0; x5_cmos_variant = 0;  break;  /* OFF */
                case 1: x5_1x3_arm = 1; x5_cmos_variant = 0;  break;  /* čistý native x5 */
                /* B848 — level 2 ISOLATES the producer: cmos[2]=0x40E column-bin ONLY (arm=1 so the
                 * 6804/develop 1904-framing force stays OFF). Let Canon re-derive 6804/develop from
                 * the binned sensor itself, exactly as it does for x1. B847=full froze because the
                 * forced 1904 framing contradicted the binned column count. Measure first (BBOX
                 * X5R 6804 / s030 = what Canon derives), THEN build the matching framing at level 3. */
                case 2: x5_1x3_arm = 1; x5_cmos_variant = 11; break;  /* jen col-bin (izolace) */
                case 3: x5_1x3_arm = 3; x5_cmos_variant = 12; break;  /* B860: verbatim x1-1x3 blok (timing+cmos) */
            }
        }
    }

    /* B866 — single-item sequential state machine, READOUT-FIRST (see declaration comment).
     * Drives the existing proven edge blocks (engage bounce on x5_1x3_arm change, seed
     * bounce on gcfg_h_seed change) by toggling their variables — those blocks run LATER in
     * this same CBR pass, so a value set here is acted on in the same tick, with their own
     * live-state gates still in force. Each escalation is gated on a shamem READBACK of the
     * previous stage (never on time alone), and the base engage is deferred while a path
     * transition is in flight (B865 test: master toggles mid-transition wedged the path,
     * req=13/07 lv=0). OFF stays immediate = recovery lever. */
    /* B869 — map the four exclusive switches onto the master level (rising edge wins) */
    /* B926 — JEDEN BUILD = JEDNA ÚROVEŇ (user 2026-08-20).
     * Přepínání úrovní za běhu se ukázalo jako neměřitelné: po `APPLY OFF` zůstávaly zbytky
     * (ROM patch, RAM tabulky, stav LV path) a i samotné vypnutí skončilo Err70. Rollback v RAM
     * tohle spolehlivě neuklidí — jediný čistý reset je power-cycle. Proto je úroveň zadrátovaná
     * v buildu a jediné, co se přepíná, je ON/OFF; každý test = svůj build + svůj studený start. */
    {   /* B927 — exkluzivita + odvození úrovně */
        static int b927_prev[14] = {0};
        for (int k = 1; k <= 13; k++) {
            if (b927_on[k] && !b927_prev[k])
                for (int m = 1; m <= 13; m++) if (m != k) b927_on[m] = 0;
        }
        int lvl = 0;
        for (int k = 1; k <= 13; k++) if (b927_on[k]) { lvl = k; break; }
        b924_level = lvl;
        for (int k = 1; k <= 13; k++) b927_prev[k] = b927_on[k];
        /* 1..7 = kumulativně jako dosud; 8 = readout+payload BEZ te2; 9 = readout + te2 POUZE poměr */
        b928_f_buffer  = (lvl >= 2);
        b928_f_cmos    = (lvl >= 3);
        b928_f_readout = (lvl >= 4);
        b928_f_te2     = (lvl >= 5 && lvl <= 7);
        b928_f_payload = (lvl >= 6 && lvl <= 7) || (lvl == 8) || (lvl >= 10 && lvl <= 13);
        b928_f_pay_h   = (lvl >= 10 && lvl <= 13);                    /* jen H */
        b928_f_pay_v768 = (lvl == 12) || (lvl == 13);                 /* + srovnat SIZE V na 768 */
        b928_f_holefill = (lvl == 13);                                /* + zaplnit díru (5,4) */
        b928_f_recover = (lvl == 7);
        b928_f_ratio   = (lvl == 9) || (lvl == 11);
    }
    {   /* B938 — startup delay pro 1x3 */
        /* B939 — B938 delay nestačil: `_B` se pořád neudělal, protože Canon zapisuje readout
         * batch HNED při startu LV, ještě než tenhle tik stihne `crop_preset` vynulovat — hook
         * tak aplikuje 1x3 z hodnoty, která tam zůstala z minula. Řešení: držet `crop_preset = 0`
         * už KDYŽ LV NEBĚŽÍ, takže start LV zastihne preset vypnutý a batch projde nativní. */
        /* B940 — grace: nesahat na nic; po jejím vypršení nasadit AŽ když LV neběží, aby se
         * preset nikdy nepřepínal uprostřed živého LV (to dělalo „kaleidoskop"). */
        /* B941 — user: „stačí první 5 s delay, hned dump a po 5 s lvreinit" (musel to dělat
         * ručně 2× košem/menu). Takže po vypršení grace nasadíme preset a **sami** si vyžádáme
         * LV refresh — modul na to má prověřenou cestu: `lv_dirty` → zoom bounce pod uilockem
         * (crop_rec.c:8195, `set_zoom(1↔5)`), tedy žádné přepínání presetu uprostřed živého LV,
         * což byl zdroj „kaleidoskopu". */
        if (b940_in_grace()) {
            crop_preset = 0;
            b940_applied = 0;
        } else if (!b940_applied) {
            update_patch();                 /* nasadit preset */
            b940_applied = 1;
            b941_reinit_req = 1;            /* a hned si vyžádat LV reinit (zoom bounce) */
        }
    }
    {   /* B945 — X1 height-recover (Bilalův pár), zapíná/vypíná se s položkou */
        static int b945_prev = 0;
        int b945_ok = (b945_on && lv && is_movie_mode() && !RECORDING
                       && CROP_PRESET_MENU == CROP_PRESET_1x3 && lv_dispsize == 1);
        if (b945_ok) {
            /* B946 — ⚠️ B945 běh byl kontaminovaný CIZÍ položkou: v X1 vyšlo `DVLP 08184=640`
             * (=1600) místo našich 2401, a `184=5/1`. 1600 je hodnota `hivw_arm=5`, kterou
             * nastavuje starý master `fullset_arm` na své hraně. Takže se aplikovala stará
             * V2 sada, ne Bilalův recover — a to „šílené disko" bylo z ní.
             * Proto B945 nově VYPÍNÁ konkurenční mastery, jinak jejich hrana přebije naše
             * hodnoty a měříme něco jiného, než si myslíme. */
            fullset_arm = 0; b882_arm = 0;
            e24_arm  = 1;                                  /* make-room PRVNÍ (X1 varianta) */
            hivw_arm = 8;                                  /* C0F08184 = RAW_V-1 + recover  */
            ved9_ya  = (int)((BILAL_RAW_V - 1) + (uint32_t)bilal_recover);
            ved9_arm = 1;                                  /* EDMAC#9 ya = totéž            */
        } else if (b945_prev && !b945_on) {
            e24_arm = 0; hivw_arm = 0; ved9_arm = 0;
        }
        b945_prev = b945_on;
    }
    {   /* B948 — JEDINÁ testovací položka, SAMOSTATNÁ (user 2026-08-21: „947 musí být
         * samostatné, ať se dá testovat bez kompromitovaného běhu").
         *  (a) SAMOSTATNOST: každý tik nulujeme VŠECHNY konkurenční mastery, ne jen dva.
         *      Běh 2026-08-20 to potřeboval: `hivw=8` seděl v BBOXu i když master hlásil 0,
         *      takže se nedalo poznat, čí sada se měří. Menu je nově taky bez ostatních
         *      položek, tohle je pojistka pro případ, že by je nastavilo něco jiného.
         *  (b) VLASTNÍ PREREKVIZITY: módy 1-3 si samy armují Bilalův pár (e24 → C0F08184 →
         *      EDMAC#9, v tomhle pořadí); mód 4 = poměr bez páru (kontrola).
         *  (c) ŽÁDNÝ BOUNCE ZA BĚHU LV. B947 si při změně hodnoty vyžádal `b941_reinit_req`
         *      = zoom bounce; běh 2026-08-20 večer ukazuje, co to udělalo: `B914TR
         *      1,5,p0,a0,07/17,962011b@52384` = skok do ds=5 v 52. sekundě, req 07/07 → 07/17
         *      a `LVBUF: FROZEN` (user: „na chvíli bliklo 5x, obraz freeze"). Hodnota se proto
         *      nastavuje MIMO LV a projeví se při vstupu do LV — to je nativní reconfigure,
         *      žádné přepínání cesty uprostřed živého náhledu.
         *  Vlastní zápis te2/payloadu dělá cam_dump b4_hook synchronně (feedback_patch_write_window). */
        static int b947_prev = 0;
        int b947_ok = (b947_mode && lv && is_movie_mode() && !RECORDING
                       && CROP_PRESET_MENU == CROP_PRESET_1x3 && lv_dispsize == 1);
        b947_pair = (b947_mode != 4);
        if (b947_mode) {
            /* (a) — držet pole čisté bez ohledu na stav LV */
            fullset_arm = 0; b882_arm = 0; afull_arm = 0; b945_on = 0;
            for (int k = 1; k <= 13; k++) b927_on[k] = 0;
            anamorf_sw_clean = anamorf_sw_readout = anamorf_sw_diag = 0;
        }
        if (b947_ok) {
            if (b947_pair) {
                e24_arm  = 1;                              /* make-room PRVNÍ (X1)         */
                hivw_arm = 8;                              /* C0F08184 = RAW_V-1 + recover */
                ved9_ya  = (int)((BILAL_RAW_V - 1) + (uint32_t)bilal_recover);
                ved9_arm = 1;
            } else {
                e24_arm = 0; hivw_arm = 0; ved9_arm = 0;   /* mód 4 = poměr samotný        */
            }
        } else {
            /* B949 — ODZBROJIT VŽDY, KDYŽ GATE SPADNE (ne jen při mode=0). Do B948 zůstaly
             * `e24_arm/hivw_arm/ved9_arm` viset i po zoomu do x5 (BBOX: `hivw=8 e24=1` při
             * ds=5) → Bilalův pár běžel v režimu, pro který nebyl určen → Err70. */
            e24_arm = 0; hivw_arm = 0; ved9_arm = 0;
        }
        /* (c) — bounce JEN když LV neběží (tam je zadarmo); za běhu LV nikdy. */
        if (b947_mode != b947_prev && !lv) b941_reinit_req = 1;
        b947_prev = b947_mode;
    }
    anamorf_sw_full = (b924_level >= 1);
    {
        static int sw_p1 = 0, sw_p2 = 0, sw_p3 = 0, sw_p4 = 0;
        if (anamorf_sw_clean   && !sw_p1) { anamorf_sw_readout = anamorf_sw_full = anamorf_sw_diag = 0; anamorf_master = 1; }
        if (anamorf_sw_readout && !sw_p2) { anamorf_sw_clean = anamorf_sw_full = anamorf_sw_diag = 0;   anamorf_master = 2; }
        if (anamorf_sw_full    && !sw_p3) { anamorf_sw_clean = anamorf_sw_readout = anamorf_sw_diag = 0; anamorf_master = 3; }
        if (anamorf_sw_diag    && !sw_p4) { anamorf_sw_clean = anamorf_sw_readout = anamorf_sw_full = 0; anamorf_master = 4; }
        if (!anamorf_sw_clean && !anamorf_sw_readout && !anamorf_sw_full && !anamorf_sw_diag)
            anamorf_master = 0;
        sw_p1 = anamorf_sw_clean; sw_p2 = anamorf_sw_readout;
        sw_p3 = anamorf_sw_full;  sw_p4 = anamorf_sw_diag;
    }
    {
        static int stable_val = -1, stable_cnt = 0;
        static int pending_base = 0;
        static int ok_cnt = 0, wait_cnt = 0;
        /* B868 — debounce: commit only after the menu value rested ~1.5s (see anamorf_active) */
        if (anamorf_master != stable_val) { stable_val = anamorf_master; stable_cnt = 0; }
        else if (stable_cnt < 10000)      { stable_cnt++; }
        if (stable_val != anamorf_active && stable_cnt >= 15) {
            anamorf_active = stable_val;
            ok_cnt = wait_cnt = 0;
            if (anamorf_active == 0) {
                gcfg_h_seed = 0; x5_1x3_arm = 0; x5_cmos_variant = 0;
                e24_arm = 0; hivw_arm = 0; ved9_arm = 0;   /* B920 — odzbrojit celou sadu */
                pending_base = 0;
                anamorf_set_phase(0);
            } else {
                pending_base = 1;               /* engage only once the path is idle */
                anamorf_set_phase(1);
            }
        }
        /* B909 — ENGAGE ONLY IN x5. B907/B908 armed in X1 (so the te2 pre-write could run
         * there) and the readout hold came out half-applied or not at all: B908 x5 ended at
         * 6804=0x56601EB / TimerA=0x205 / 713c=0x566 = pure x5 native, B907 at a MIX
         * (TimerA=0x1b7 but 6804=0x528011B), whereas every run that armed while already in x5
         * (B860(b), B906) reached the full verbatim signature 6804=0x0962011B / 0x1b7 / 0x94a.
         * Reason: the x5 configuration batch is written while lv_dispsize has not become 5 yet,
         * and the substitution blocks (reg_override_1x3 @ `x5_1x3_arm >= 3 && lv_dispsize == 5`,
         * engio 6804 gate) are keyed on lv_dispsize -> the batch passes unpatched.
         * A 1/1 te2 descriptor over a native 1152x768 readout is exactly the underrun that
         * kills the YUV job (Err70). So: te2 pre-write stays in X1 (it is only safe there),
         * the readout engage goes back to x5. The buffer enlarge moved OUT of here into the
         * X1 block below, because B899 proved it must be live BEFORE the x5 transition. */
        /* B915 — engage back in X1. B909 moved this to ds==5 because arming in X1 left the
         * readout half-applied; the B914 trace shows why that was the wrong cure: the x5 batch
         * is written BEFORE lv_dispsize flips, so by the time an ds==5 engage runs, the
         * reconfigure is already built native. With the value-keyed catch above, x5_1x3_arm
         * must be live BEFORE the zoom - i.e. set here, in X1. */
        if (pending_base && anamorf_active >= 1 && lv && is_movie_mode() && !RECORDING
            && CROP_PRESET_MENU == CROP_PRESET_1x3 && !lv_path_transition_busy())
        {
            pending_base = 0;
            gcfg_h_seed = 0;
            switch (anamorf_active) {
                case 1:  x5_1x3_arm = 1; x5_cmos_variant = 0;
                         anamorf_set_phase(0); break;              /* clean x5, done */
                case 4:  x5_1x3_arm = 1; x5_cmos_variant = 0;
                         break;                                    /* diag: seed later, ph=1 */
                default: x5_1x3_arm    = b928_f_readout ? 3 : (b928_f_cmos ? 1 : 0);
                         x5_cmos_variant = b928_f_cmos ? 12 : 0;
                         /* B920 — Bilalův develop-ingest height-recover, koherentně a v pořadí,
                          * které si sám vynucuje: nejdřív make-room (EDMAC#24 redirect), pak
                          * C0F08184 a EDMAC#9 nad RAW_V. Zapíná se s armem, aby to bylo živé
                          * dřív, než přijde první x5 reconfigure. */
                         if (b928_f_recover) {
                             e24_arm  = 2;                   /* make-room, x5 */
                             hivw_arm = 7;                   /* C0F08184 = RAW_V-1 + recover */
                             ved9_ya  = (int)((BILAL_RAW_V - 1) + (uint32_t)bilal_recover);
                             ved9_arm = 1;                   /* EDMAC#9 ya = totéž */
                         }
                         /* 2/3: verbatim readout —
                         * single direct engage, exactly the proven B860(b) flow */
                         /* B915 — buffer enlarge back here, together with the readout arm:
                          * one action in X1, live before the x5 transition starts (B899). */
                         if (b928_f_buffer && !afull_patched) {
                             patch_instruction(0xFF166108, 0xE3A0070A, 0xE3A00714, "B899 case8 0x500000");
                             patch_instruction(0xFF166114, 0xE28C270A, 0xE28C2714, "B899 case9 +0x500000");
                             patch_instruction(0xFF166124, 0xE28C2832, 0xE28C285A, "B899 case10 +0x5a0000");
                             afull_patched = 1;
                         }
                         anamorf_set_phase(2); break;
            }
        }
        if (anamorf_active >= 2 && !pending_base && lv && is_movie_mode() && !RECORDING
            && CROP_PRESET_MENU == CROP_PRESET_1x3)
        {
            int applied_x5 = (lv_dispsize == 5 && !lv_path_transition_busy()
                              && MEM(0x01E8053C + 0x10) == 5);
            switch (anamorf_phase) {
                case 1:   /* diag 576 only: settle clean x5 ~4s, then arm the down-seed →
                           * its edge fires the proven B863 bounce */
                    if (applied_x5 && ++wait_cnt >= 20) {
                        wait_cnt = 0;
                        gcfg_h_seed = 2;
                        anamorf_set_phase(3);
                    }
                    break;
                case 2:   /* readout settling: verify the verbatim block actually HOLDS
                           * (B860(b) signature) for ~4s before touching anything else */
                    if (applied_x5 && shamem_read(0xC0F06804) == 0x0962011B) {
                        wait_cnt = 0;
                        if (++ok_cnt >= 20) {
                            ok_cnt = 0;
                            if (anamorf_active == 3 && b907_pw_ok && b910_cap_ok) {
                                /* B911 — ORDERING FIX. The B910 run showed the trap in writing
                                 * te2 before the first zoom: `HANG(fp-stall) ds=5 ... armed x5=0
                                 * 11394=4f9076f g15c=770 g164=4fa comp=4ff` = g_config and SIZE
                                 * were still the X1 1904x1274 block, the sensor was running x5
                                 * NATIVE (6804=0x56601EB, X5FW arm=0) and `GSEED ph=1` = the
                                 * engage never ran, because the x5 entry transition never
                                 * completed (req=13/07). The te2 descriptor promising 1904 at a
                                 * moment when the readout is still native makes the ENTRY itself
                                 * incoherent -> the transition stalls -> the engage that would fix
                                 * the readout is gated on that same transition = deadlock. B909
                                 * got through only by winning the race.
                                 * So te2 must become 1904 only AFTER the 1x3 readout is verified,
                                 * and it may only be written where it is not being read: in X1.
                                 * Both are satisfied by writing it in the X1 LEG OF THIS BOUNCE —
                                 * dispsize is 1, mi1 is 1/4, the pipeline is settled (two frames
                                 * waited), and the x5 leg right after re-reads it while the
                                 * verbatim readout is already engaged.
                                 * (B901 proved the write inside a reconfigure is safe; B903 proved
                                 * writing it in LIVE x5 hard-hangs; B907 proved the X1 write lands
                                 * and holds. This is those three facts combined.) */
                                anamorf_set_phase(3);
                                info_led_on();
                                gui_uilock(UILOCK_EVERYTHING);
                                int rb1 = 1;
                                prop_request_change_wait(PROP_LV_DISPSIZE, &rb1, 4, 1000);
                                extern int wait_lv_frames(int num_frames);
                                wait_lv_frames(2);
                                if (lv_dispsize == 1 && MEM(0x01E8053C + 0x10) != 5
                                    && MEM(0x01E4DBD4 + 0xd0) != 3)
                                {
                                    for (int _i = 0; _i < 0xE8; _i += 4) {
                                        uint32_t _v = MEM(0x01E4CD54 + _i);   /* (1,4) X1 1x3 */
                                        MEM(0x01E4DBD4 + _i) = _v;            /* (5,0)        */
                                        MEM(0x01E4DF74 + _i) = _v;            /* (5,4) hole   */
                                        MEM(0x01E4E3FC + _i) = MEM(0x01E4E05C + _i);  /* (6,4) */
                                    }
                                    b907_pw++;
                                }
                                int rb5 = 5;
                                prop_request_change_wait(PROP_LV_DISPSIZE, &rb5, 4, 1000);
                                gui_uilock(UILOCK_NONE);
                                info_led_off();
                            }
                            else { anamorf_set_phase(4); }         /* 2: readout OK, terminal */
                        }
                    } else {
                        ok_cnt = 0;
                        if (++wait_cnt >= 80) { wait_cnt = 0; anamorf_set_phase(9); }
                    }
                    break;
                case 3:   /* verify EEKO derived SIZE — 11394 lo16 = H-1 (1904→0x76F, 576→0x23F).
                           * ph3 = after plain re-bounce (or diag seed); ph5 = seed fallback. */
                case 5:
                {
                    uint32_t want = (anamorf_active == 4) ? 0x23F : 0x76F;
                    if (applied_x5 && (shamem_read(0xC0F11394) & 0xFFFF) == want) {
                        wait_cnt = 0;
                        if (++ok_cnt >= 10) { ok_cnt = 0; anamorf_set_phase(4); }
                    } else {
                        ok_cnt = 0;
                        if (++wait_cnt >= 80) {
                            wait_cnt = 0;
                            if (anamorf_active == 3 && anamorf_phase == 3) {
                                /* plain re-bounce didn't get EEKO there — fallback: seed
                                 * g_config 1904 ourselves (edge fires the seed bounce) */
                                gcfg_h_seed = 1;
                                anamorf_set_phase(5);
                            } else {
                                anamorf_set_phase(9);
                            }
                        }
                    }
                    break;
                }
                /* ph=4 = stage VERIFIED (terminal success for this master level);
                 * ph=9 = timeout, nothing escalated — outcome in BBOX GSEED/X5R */
            }
        }
    }

    /* B851 — scaler HOLD (Bilal CheckPreviewRegsValuesAndForce port). Re-force C0F11ACC every
     * tick in clean x5 (1x3 preset) so EEKO can't revert our scaler V-ratio. Gate on the LIVE
     * state (Bilal rule): in LV, movie, not recording, x5 display, 1x3 preset. */
    /* B881 — te2 dbd4 (x5 LESRSZ mi1=5 @0x01E4DBD4) mi1=1 clone BOUNDED BURST.
     * B880 (per-tick clone) PROVED propagation: 11ACC recomputed to 0x001B0020 (27/32) —
     * the whole coherent scaler config assembled in x5 for the first time (SIZE 1904×1274,
     * g7=0, 11ACC 27/32). BUT armed → Err70 = EekoSsrawToYuvLvPath.c:617 abort-semaphore
     * TIMEOUT (CRASH00): the EEKO SsrawToYuvLv job never completes a frame → reconfigure's
     * abort times out. TWO candidate causes: (A) per-tick 22-word NON-ATOMIC rewrite races
     * the EEKO table read every frame → torn dims → HW stall; (B) architectural — 1904×27/32
     * scaler output (~1606) vs x5-native downstream compositor (1152) mismatch.
     * B881 disambiguates: clone for the first BURST_N ticks after entering applied-x5 (covers
     * the automat re-bounce that programs 11ACC), then STOP — steady-state has NO torn writes.
     * If Err70 gone → (A), stable 1904 active scaler → then desqueeze ratio. If Err70 persists
     * → (B) architectural → pivot to idx=1 / compositor coherent set. Latch resets on state exit.
     * Restored by power-cycle. Gated applied x5 + 1x3. */
    /* B907 — te2 PRE-WRITE while still in X1. The B906 dump closed the trigger question:
     * GATE=bf, the ONE missing member is !lv_path_transition_busy() (req=17 vs app=07), and
     * APP bit 0x10 = EEKO stage +0x1c (YUV) completion ([[project_app_handshake_x10_drift_2026_08_15]]:
     * fn_188b8 zeroes APP on entry, stages set their bit on completion). So in the failure
     * state the transition semaphore NEVER clears -> the B905 bounce request, the automat's
     * applied_x5 (ph stuck at 9) and every other downstream step of ours are gated on exactly
     * the thing that is broken. More bounces are structurally impossible, not just unlucky.
     *
     * B904 left ONE link open: the descriptors landed inside the reconfigure but AFTER EEKO
     * had already read them (SCAL 11acc=20002d 11ac8=1 = pre-clone 45/32), so it was one pass
     * short. Writing them EARLIER is the only ordering that dominates, and X1 is where it is
     * safe to do so: the selector is entry = TBL + mi1*0x488 + mi2*0xE8 with mi1 = state[+0x10]
     * (F2), and in X1 mi1 is 1 or 4 -> the (5,*) and (6,4) entries we touch are NOT being read
     * by EEKO at all. That is the difference from B903 (same write, from the tick, but in x5
     * where mi1=5 IS live = torn read = hard hang). (4,4) is deliberately NOT written here:
     * mi1=4 (develop) is live in X1, so it stays in the b4_hook where the pipeline is down.
     *
     * Reversible: the native 0xE8 bytes are saved on first write and put back when the item is
     * disarmed in X1, so a test no longer needs a power-cycle to get the table back. */
    {
        static uint8_t  b907_sav[3][0xE8];
        static int      b907_saved = 0;
        static const uint32_t B907_DST[3] = { 0x01E4DBD4, 0x01E4DF74, 0x01E4E3FC };
        int b907_mi1 = MEM(0x01E8053C + 0x10);
        int b907_x1_safe = (lv && is_movie_mode() && !RECORDING && lv_dispsize == 1
                            && b907_mi1 != 5 && b907_mi1 != 6 && !lv_path_transition_busy());
    /* B914 — sampler (pure read, always on). */
    {
        static uint32_t prev0 = 0xFFFFFFFF, prev1 = 0xFFFFFFFF, t0 = 0;
        uint32_t req = MEM(0x01E8053C + 0x28), app = MEM(0x01E8053C + 0x2c);
        uint32_t mi1 = MEM(0x01E8053C + 0x10);
        uint32_t r6804 = shamem_read(0xC0F06804);
        uint32_t w0 = ((uint32_t)(lv_dispsize & 0xF) << 28) | ((mi1 & 0xF) << 24)
                    | ((uint32_t)(anamorf_phase & 0xF) << 20)
                    | ((uint32_t)((anamorf_active + 1) & 0xF) << 16)
                    | ((req & 0xFF) << 8) | (app & 0xFF);
        if (w0 != prev0 || r6804 != prev1) {
            if (!t0) t0 = (uint32_t)get_ms_clock();
            int i = b914_n % B914_N;
            b914_w0[i] = w0;
            b914_w1[i] = r6804;
            b914_w2[i] = (uint32_t)get_ms_clock() - t0;
            b914_n++;
            prev0 = w0; prev1 = r6804;
        }
    }

        /* B911 — this X1 block now only PREPARES (buffer + capture) and re-asserts the te2
         * clone once the bounce has already established it (phase >= 3). Writing te2 before the
         * first zoom is what deadlocked the x5 entry in B910 — see the ph2 block. */
        if (b907_x1_safe && anamorf_active >= 2 && CROP_PRESET_MENU == CROP_PRESET_1x3)
        {
            /* B913 — buffer enlarge moved OUT of here, to just before the bounce. User report
             * for B912: X1 was "cartoon and stretched but running" while `te2clone=no pw=0`
             * proved we wrote nothing else in X1 that run — so the LV YUV buffer patch is what
             * disturbs the live X1 preview. B899's rule ("must be live before the 1904 traffic")
             * is still honoured: nothing claims 1904 until phase 3 now, and the patch lands
             * right before that bounce. */
            /* B911 — save the native te2 bytes at ARM time, i.e. before any clone exists, so the
             * OFF restore works no matter which path wrote the descriptors. */
            if (!b907_saved && MEM(0x01E4DBD4 + 0xd0) != 3) {
                for (int _e = 0; _e < 3; _e++)
                    for (int _i = 0; _i < 0xE8; _i += 4)
                        *(uint32_t*)&b907_sav[_e][_i] = MEM(B907_DST[_e] + _i);
                b907_saved = 1;
            }
            /* B910 — capture the X1-1x3 native g_config geometry while we are standing in it. */
            for (int _k = 0; _k < 10; _k++) b910_x1g[_k] = MEM(0x01E81A80 + B910_OFS[_k]);
            b910_cap_ok  = 1;
            b910_cap_15c = b910_x1g[5] & 0xFFFF;
            b910_cap_164 = b910_x1g[6] & 0xFFFF;
            /* B915 — te2 back at arm time. It is only a trap while the x5 entry would meet it
             * with a NATIVE readout (B910); with the value-keyed catch the entry batch is 1904
             * from its first word, so descriptor and readout now agree from the start. */
            if (b928_f_holefill && MEM(0x01E4DF74 + 0x00) == 0) {
                /* B935 — díra (5,4) ← kopie NATIVNÍ (5,0). Bezpečné okno: jsme v X1, kde
                 * selektor bere mi1=1/4, takže (5,*) nikdo nečte (B907 dokázal). */
                for (int _i = 0; _i < 0xE8; _i += 4)
                    MEM(0x01E4DF74 + _i) = MEM(0x01E4DBD4 + _i);
                b907_pw++;
            }
            if ((b928_f_te2 || b928_f_ratio) && MEM(0x01E4DBD4 + 0xd0) != 3)  /* B928 */
            {
                if (!b907_saved) {
                    for (int _e = 0; _e < 3; _e++)
                        for (int _i = 0; _i < 0xE8; _i += 4)
                            *(uint32_t*)&b907_sav[_e][_i] = MEM(B907_DST[_e] + _i);
                    b907_saved = 1;
                }
                if (b928_f_te2) {
                    /* plný klon (5,0)/(5,4) z (1,4) + poměr + V dim — varianta, kterou bisekce
                     * označila za PRVNÍ rozbíjející (úroveň 5) */
                    for (int _i = 0; _i < 0xE8; _i += 4) {
                        uint32_t _v = MEM(0x01E4CD54 + _i);          /* (1,4) = X1 1x3 entry */
                        MEM(0x01E4DBD4 + _i) = _v;                   /* (5,0)                */
                        MEM(0x01E4DF74 + _i) = _v;                   /* (5,4) díra           */
                        MEM(0x01E4E3FC + _i) = MEM(0x01E4E05C + _i); /* (6,4) díra <- (6,0)  */
                    }
                    MEM(0x01E4DBD4 + 0x50) = 1u;  MEM(0x01E4DBD4 + 0x54) = 3u;
                    MEM(0x01E4DF74 + 0x50) = 1u;  MEM(0x01E4DF74 + 0x54) = 3u;
                    MEM(0x01E4DBD4 + 0x08) = 0x962u;  MEM(0x01E4DF74 + 0x08) = 0x962u;
                } else {
                    /* B928 úroveň 9 — MINIMÁLNÍ zásah: nechat NATIVNÍ x5 deskriptor a změnit
                     * jen V poměr (ROM `FUN_0068b1f8`: out = (+0x50) × in / (+0x54)).
                     * Nativně je 45/32 (enlarge); 1/3 z něj udělá shrink na třetinu. Žádný cizí
                     * deskriptor, žádné cizí dims — testuje se, jestli rozbíjí KLON, nebo už
                     * samotná změna poměru. */
                    MEM(0x01E4DBD4 + 0x50) = 1u;  MEM(0x01E4DBD4 + 0x54) = 3u;
                }
                b907_pw++;
            }
        }
        else if (b907_x1_safe && b907_saved && anamorf_active == 0)
        {
            for (int _e = 0; _e < 3; _e++)
                for (int _i = 0; _i < 0xE8; _i += 4)
                    MEM(B907_DST[_e] + _i) = *(uint32_t*)&b907_sav[_e][_i];
            b907_saved = 0;
            b907_pw_rest++;
        }
        b907_pw_ok = (MEM(0x01E4DBD4 + 0xd0) == 3);
    }

    {
        static uint32_t b881_burst = 0;
        /* B906 — GATE FORENSICS. B905 test: APPLIED said armed (aa=3 master=3) but bnc=0,
         * te2clone=no, b4x5=1/0 - nothing ran, nothing froze. GSEED sat at ph=1 (= committed,
         * waiting to engage), which means the automat's own pending_base condition never went
         * true either; that condition and b881_state below share four members. Rather than
         * guess which one, publish every member as a bit so one dump names it. Pure read. */
        b906_gate = (anamorf_active == 3      ? 0x01 : 0)
                  | (lv                       ? 0x02 : 0)
                  | (is_movie_mode()          ? 0x04 : 0)
                  | (!RECORDING               ? 0x08 : 0)
                  | (lv_dispsize == 5         ? 0x10 : 0)
                  | (CROP_PRESET_MENU == CROP_PRESET_1x3 ? 0x20 : 0)
                  | (!lv_path_transition_busy() ? 0x40 : 0)
                  | (MEM(0x01E8053C + 0x10) == 5 ? 0x80 : 0);
        int b881_state = (anamorf_active == 3 && lv && is_movie_mode() && !RECORDING
                          && lv_dispsize == 5 && CROP_PRESET_MENU == CROP_PRESET_1x3
                          && !lv_path_transition_busy() && MEM(0x01E8053C + 0x10) == 5);
        if (b881_state) {
            const uint32_t B881_BURST_N = 90;   /* ~1.5-3 s of ticks: spans the ph=3 re-bounce */
            {
                /* B904 — REQUEST a reconfigure, do NOT write the table from here.
                 * B903 wrote the descriptors straight from this tick and the camera hard-hung
                 * the moment the item was armed in x5 (no Err70, no CRASH log, battery pull).
                 * Cause: EEKO reads this table at 62-160 Hz, so writing 4 x 0xE8 = 928 bytes
                 * under a LIVE pipeline is a torn read. The +0xd0 marker only stopped the write
                 * from REPEATING - it never stopped the first one from landing mid-flight.
                 * This is the async-reassert failure mode CLAUDE.md already forbids; B901 was
                 * safe precisely because it wrote inside the IPC reconfigure, when the pipeline
                 * is being torn down and rebuilt anyway.
                 * So: when armed in x5 and the descriptors are not in place yet (tail marker
                 * (5,0)+0xd0 != 3), ask for the proven zoom bounce and let cam_dump's b4_hook
                 * do the write synchronously inside it. Capped at 3 requests per x5 entry so a
                 * write that never lands cannot turn into a bounce loop. */
                /* B905 — bounce until the SCALER follows, not just until the table is written.
                 * B904 test got the whole x5 chain coherent at 1904x1274 for the first time
                 * (11394/1a00c=4f9076f, comp=4ff, EQUAD outH/outV=1904/1274, TE2SEL selOut
                 * 1904/1274) but stalled anyway: SCAL 11acc=20002d 11ac8=1, 11ad8=437 = the
                 * resize block was still programmed 45/32 -> out 1080 from BEFORE the clone,
                 * while the descriptor now says 1/1. EEKO reads the descriptor when it
                 * (re)configures LESRSZ, and in that reconfigure our write landed after that
                 * read - so it needs ONE more pass. The old condition went false the moment
                 * the clone landed, so no further bounce was ever requested: one short.
                 * Bounce while EITHER half is behind. Target for a 1/1 descriptor is the
                 * builder's bypass word: C0F11AC8 == 0x80000000 (FUN_0068b1f8: num==den ->
                 * 0x80000000 bypass, num<den -> 0 shrink, num>den -> 1 enlarge). */
                int b905_te2_ok  = (MEM(0x01E4DBD4 + 0xd0) == 3);
                int b905_scal_ok = (shamem_read(0xC0F11AC8) == 0x80000000);
                if ((!b905_te2_ok || !b905_scal_ok) && b904_bounce_req < 3) {
                    b904_bounce_req++;
                    fullset_bounce_pending = 1;
                }
            }
            if (b881_burst < B881_BURST_N) {
                /* B901 — BURST CLONE DISABLED. Root cause of the B900 "clone did not
                 * propagate" verdict: THIS block (B886, clone idx2 0x01E4CE3C -> dbd4)
                 * was still live and overwrote cam_dump's b4_hook clone every tick.
                 * Proof in BBOX_ds5 id=900: dbd4 held 1280x720 / H 27/32 / V 19/30 =
                 * 0x01E4CE3C byte for byte (0x01E4C9B4 would give outH=1904), and
                 * 11acc=13001e = that entry's V ratio. So the earlier conclusion
                 * "the builder reads the mi1=2 slot" is FALSE - the builder read
                 * exactly what we wrote into dbd4; two modules were writing the same
                 * 0x58 bytes and the last writer won. From B901 the te2 table has a
                 * SINGLE owner: cam_dump's b4_hook (full 0xE8 clone + (5,4) hole fill).
                 * Kept as a counter so the burst state machine still reports. */
                /* B883 — downscale-to-fit override (mirror of cam_dump b4_hook block). The
                 * burst clone would otherwise re-write the 1904×1274 mi1=1 output each tick and
                 * undo the b4_hook's V-shrink → keep them consistent. out_V 1274→425 (V ratio 1/3)
                 * so 1904×425 fits the 0x280000 YUV buffer. See b4_hook B883 comment for the full
                 * derivation (fn15178 + FUN_01e04b94 proven; root cause 5-source confirmed). */
                /* B886 — no override; idx2 clone above is a consistent fitting shrink. */
                b881_burst++;
            }
        } else {
            b881_burst = 0;   /* left applied-x5 state → re-arm the burst for next entry */
            b904_bounce_req = 0;
        }
    }

    if (scaler_hold && lv && is_movie_mode() && !RECORDING && lv_dispsize == 5
        && CROP_PRESET_MENU == CROP_PRESET_1x3
        && !lv_path_transition_busy() && MEM(0x01E8053C + 0x10) == 5)
    {
        uint32_t v;
        switch (scaler_hold) {
            case 1:  v = 0x0020002d; break;   /* native (mechanism test, no visual change) */
            case 2:  v = 0x0020005a; break;   /* Vden ×2 = more V-shrink (desqueeze try) */
            case 3:  v = 0x00200087; break;   /* Vden ×3 */
            default: v = 0x0020002d; break;
        }
        extern void EngDrvOutLV(uint32_t reg, uint32_t value);
        EngDrvOutLV(0xC0F11ACC, v);
        scaler_hold_val = v;
        scaler_hold_cnt++;
    }

    /* B856 — Preview_H HOLD (Bilal's main desqueeze lever). Widen the H component of the resize
     * INPUT dims per-frame. Native x5 = 0x02FF047F (H=0x47f=1151). */
    if (prevh_hold && lv && is_movie_mode() && !RECORDING && lv_dispsize == 5
        && CROP_PRESET_MENU == CROP_PRESET_1x3
        && !lv_path_transition_busy() && MEM(0x01E8053C + 0x10) == 5)
    {
        uint32_t hcomp;
        switch (prevh_hold) {
            case 1:  hcomp = 0x47f; break;   /* native 1151 (test) */
            case 2:  hcomp = 0x6bf; break;   /* ×1.5 = 1727 */
            case 3:  hcomp = 0x8ff; break;   /* ×2   = 2303 */
            case 4:  hcomp = 0xd3f; break;   /* ×3   = 3391 (full 1x3) */
            default: hcomp = 0x47f; break;
        }
        uint32_t val = 0x02FF0000u | hcomp;   /* keep V=0x2ff, widen H */
        extern void EngDrvOutLV(uint32_t reg, uint32_t value);
        EngDrvOutLV(0xC0F1A00C, val);   /* resize input */
        EngDrvOutLV(0xC0F11394, val);   /* EEKO SIZE */
        EngDrvOutLV(0xC0F11B9C, val);   /* Bilal forces this too */
        prevh_val = val;
        prevh_cnt++;
    }

    /* B857 — COMPLETE coherent set hold. Fires the full 19-reg Bilal preview/compositor set
     * per-frame in x5 (1x3), coherent with a widened Preview_H. This is the "whole package at
     * once" the day's single-lever failures pointed to. Preview_V = x5 native 767; Preview_H =
     * native 1151 × factor. NOTE: this alone still processes only what the sensor delivers
     * (1151 in clean x5) — for real data you also need col-bin readout (x5_1x3_arm>=3), which
     * this build leaves to combo=3. This tests whether the FULL compositor set (vs B856's 3-reg
     * subset) survives without the 8s hang = whether coherence is what was missing. */
    /* B858: applied-state gate (Bilal rule) — B857 froze because this hold fired 376× DURING the
     * x1→x5 transition (BBOX req=07/17, mi=1, te2=cd54: reconfigure never completed, readout
     * still X1-1x3) and per-frame clobbered Canon's own reconfigure writes = display deadlock.
     * ds==5 is the REQUESTED state, set at transition start; hold must wait for APPLIED x5:
     * REQ==APP and mi1==5. */
    /* B862 — g_config H-family seed (see declaration comment). RAM writes, no MMIO race. */
    /* B865 — once the seed is VERIFIED (phase >= 3), keep seeding even mid-transition:
     * the Faze B readout bounce triggers an ICU g_config rebuild followed by the EEKO
     * memcpy, and B864 showed the rebuild clobbers our dims exactly in that window. These
     * are RAM writes (no MMIO race — the B857/B858 in-transition hazard was EngDrvOut),
     * so writing through the transition only narrows the rebuild→memcpy race. */
    if (gcfg_h_seed && lv && is_movie_mode() && !RECORDING
        && CROP_PRESET_MENU == CROP_PRESET_1x3
        && ((lv_dispsize == 5 && !lv_path_transition_busy()
             && MEM(0x01E8053C + 0x10) == 5)
            || anamorf_phase >= 3))
    {
        uint32_t gb = 0x01E81A80;
        /* B863 — level 2 = SAFE down-test: seed inH BELOW native x5 (1152→576). Processing
         * LESS than the sensor delivers can't underrun, so it isolates the question "does EEKO
         * re-derive SIZE from our g_config seed?" from the readout-underrun freeze. If the image
         * narrows/changes with a bounce → the seed path is live → then level 1 (1904) + combo=3.
         * Level 1 = full 1904 (needs combo=3 readout or it underruns). +0x44 V left native in
         * level 2 (don't perturb height for the pure-width probe). */
        /* B864 — level 1 = PURE H desqueeze: inH=1904 ONLY (no +0x44 V perturbation). B863
         * proved EEKO reads the seed (down-test 576 → visible zoom-in for ~1s). 576<display =
         * magnify; 1904>display = the scaler shrinks 1904→~1152 = HORIZONTAL DESQUEEZE (goal).
         * Needs combo=3 (1904-wide readout) so there's real data; V left fully native = isolate H. */
        /* B910 — SEED THE WHOLE COHERENT SET, not just H. The B909 stall snapshot named the
         * failure exactly: `HANG(fp-stall) ... 11394=2ff047f g15c=480 g164=4fa` = H native 1152
         * while V already carried our 1274, and after the H-only seed it became H=1904 with
         * +0x144/+0x214 still 768 = a g_config that is internally split. CLAUDE.md's own rule
         * for this lever is "RAISE ALL TOGETHER (partial = ratio assert / freeze)", and every
         * partial variant we have run since B870 has produced the same mixed signature.
         * Values are not guessed: they are the X1-1x3 native words captured in the X1 prep
         * block above — the geometry Canon itself runs coherently (1904x1274 preview).
         * The down-test (level 2, 576) stays H-only on purpose: it is a pure probe. */
        uint32_t inH = (gcfg_h_seed == 2) ? 576u : 1904u;
        if (gcfg_h_seed == 2 || !b910_cap_ok) {
            MEM(gb + 0x040) = (MEM(gb + 0x040) & 0xFFFFu) | (inH << 16);   /* in H (hi16) */
            MEM(gb + 0x150) = inH;
            MEM(gb + 0x15C) = inH;                                          /* EEKO 11394/1A00C src */
            MEM(gb + 0x170) = inH;
        } else {
            for (int _k = 0; _k < 10; _k++) MEM(gb + B910_OFS[_k]) = b910_x1g[_k];
        }
        gcfg_seed_cnt++;
    }

    /* B860 — native capture in x1-1x3 (passive, always-on): snapshot the whole 20-reg preview
     * set as Canon runs it with the 1x3 readout. Feeds the arm==5 replay + BBOX FULLCAP recon. */
    if (lv && lv_dispsize == 1 && is_movie_mode() && !RECORDING
        && CROP_PRESET_MENU == CROP_PRESET_1x3)
    {
        for (int i = 0; i < 20; i++) fullpv_nat[i] = shamem_read(fullpv_regs[i]);
        fullpv_nat_ok++;
    }

    if (fullpv_arm && lv && is_movie_mode() && !RECORDING && lv_dispsize == 5
        && CROP_PRESET_MENU == CROP_PRESET_1x3
        && !lv_path_transition_busy() && MEM(0x01E8053C + 0x10) == 5)
    {
        if (fullpv_arm >= 5) {
            /* replay Canon's captured x1-1x3 set verbatim (needs a prior x1 capture pass).
             * B861 level 6: + scaler-input pair 11394/11B9C = captured 1A00C dims. The x1
             * capture can't provide these (X1 bypass doesn't use them); in x5 they must
             * match the processed dims or LESRSZ keeps reading 1151-wide (B860(b): readout
             * 1904 held, topology held, but preview stayed 2ff047f = frozen image). B856
             * proved the pair takes a per-frame hold; then it starved — now data exist. */
            if (fullpv_nat_ok) {
                extern void EngDrvOutLV(uint32_t reg, uint32_t value);
                for (int i = 0; i < 20; i++) EngDrvOutLV(fullpv_regs[i], fullpv_nat[i]);
                if (fullpv_arm == 6) {
                    EngDrvOutLV(0xC0F11394, fullpv_nat[18]);   /* = captured 1A00C */
                    EngDrvOutLV(0xC0F11B9C, fullpv_nat[18]);
                }
                fullpv_cnt++;
            }
            goto fullpv_done;
        }
        uint32_t V = 0x2FF;                 /* x5 native Preview_V = 767 */
        uint32_t Hbase = 0x47F + 1;         /* x5 native Preview_H = 1152 */
        uint32_t H;
        switch (fullpv_arm) {
            case 1:  H = (Hbase * 3) / 2; break;   /* 1.5× = 1728 */
            case 2:  H = Hbase * 2;       break;   /* 2×   = 2304 */
            case 3:  H = Hbase * 3;       break;   /* 3×   = 3456 (full 1x3) */
            case 4:  H = 1904;            break;   /* B859: match binned readout width — Canon's
                                                    * own X1-1x3 Preview_H (1a00c=0x4F9076F → 1903+1)
                                                    * = the coherent pair for 6804 lo=0x11B. Use
                                                    * together with combo=3 (binned readout). */
            default: H = Hbase;           break;
        }
        apply_full_preview_set(V, H - 1);   /* formula uses H as the -1'd width */
        fullpv_cnt++;
        fullpv_done:;
    }

    /* B853 — te2 X5 seed TRIGGER. B852: the seed lands in te2 (X5R 54=40) and x5 topology holds
     * (mi5/lrat 45/32), but EEKO never re-derived C0F11ACC (SCAL stayed native, subs=1 = seed
     * written once at arm, no reconfigure after → EEKO read te2 before/without our value). Force
     * a reconfigure on te2x5_arm CHANGE so b4_hook re-seeds AND EEKO re-runs its builder in the
     * same reconfigure → reads our te2 → programs the new ACC. Zoom bounce under uilock (the
     * proven engage, not Pause/Resume), gated on the live x5+1x3 state. */
    {
        static int te2x5_prev = 0;
        if (te2x5_arm != te2x5_prev) {
            te2x5_prev = te2x5_arm;
            if (lv && is_movie_mode() && !RECORDING && lv_dispsize == 5
                && CROP_PRESET_MENU == CROP_PRESET_1x3 && !lv_path_transition_busy()) {
                info_led_on();
                gui_uilock(UILOCK_EVERYTHING);
                int bz1 = 1;
                prop_request_change_wait(PROP_LV_DISPSIZE, &bz1, 4, 1000);
                extern int wait_lv_frames(int num_frames);
                wait_lv_frames(2);
                int bz5 = 5;
                prop_request_change_wait(PROP_LV_DISPSIZE, &bz5, 4, 1000);
                gui_uilock(UILOCK_NONE);
                info_led_off();
            }
        }
    }
    /* B863 — g_config seed TRIGGER (ROM-derived, EEKO chain proven 2026-08-17). EEKO SIZE
     * builder FUN_01e15178 does: memcpy(payload, 0x1F0) into its own g_config copy, THEN
     * SIZE_H = ratio_h * g_config[0x57](=+0x15c inH) / ratio_den, SIZE_V = ratio_v *
     * g_config[0x59](=+0x164 inV). FUN_01e14acc reads +0x15c/+0x164 for 1A00C/11B9C. This
     * runs ONLY on an IPC reconfigure (dispatcher FUN_01e1b938 case 2/3). B862 seeded inH=1904
     * (GSEED g15c=0x770 held) but 11394 stayed 0x47f = NO reconfigure fired after the seed →
     * EEKO's copy still had 1152. Same lesson as B853 te2: seed alone is inert, force a
     * reconfigure so EEKO re-memcpy's our g_config → derives SIZE=1904 coherently (whole
     * consumer half at once). Bounce on gcfg_h_seed CHANGE, under uilock, live-state gated. */
    {
        static int gcfg_prev = 0;
        if (gcfg_h_seed != gcfg_prev) {
            gcfg_prev = gcfg_h_seed;
            if (lv && is_movie_mode() && !RECORDING && lv_dispsize == 5
                && CROP_PRESET_MENU == CROP_PRESET_1x3 && !lv_path_transition_busy()) {
                info_led_on();
                gui_uilock(UILOCK_EVERYTHING);
                int bz1 = 1;
                prop_request_change_wait(PROP_LV_DISPSIZE, &bz1, 4, 1000);
                extern int wait_lv_frames(int num_frames);
                wait_lv_frames(2);
                int bz5 = 5;
                prop_request_change_wait(PROP_LV_DISPSIZE, &bz5, 4, 1000);
                gui_uilock(UILOCK_NONE);
                info_led_off();
            }
        }
    }

    /* B774 — FULL SET master switch mirror (edge-triggered: fires only when the
     * master value CHANGES, so the individual items stay usable for diagnostics
     * afterwards). One toggle = the whole coherent V2 package at once (user ask
     * 2026-08-06 + pravidlo balíku: no partial-arm windows between menu clicks). */
    if (fullset_arm != fullset_prev)
    {
        if (fullset_arm >= 1)
        {
            sel_arm  = 1;   /* rec4 scaler */
            e24_arm  = 1;   /* EDMAC#24 photo-buffer redirect */
            hivw_arm = 5;   /* HIV window 1600 (list + reassert) */
            rw_arm   = 1;   /* readwin raise 1600 */
            c13_arm  = 1;   /* decoder V-count 1080 (B773) */
        }
        else
        {
            c13_arm  = 0;   /* reverse order on disarm */
            rw_arm   = 0;
            hivw_arm = 0;
            sel_arm  = 0;
            e24_arm  = 0;
        }
        fullset_prev = fullset_arm;
        /* B777 — the master switch now BOUNCES ITSELF. B776's whole failure was
         * a human protocol race: the user armed while already in LV, the set
         * needed a reconfigure it never got, and the substitutions fired onto
         * the untouched native pipeline. Bilal never leaves this to the user —
         * arming and the reconfigure that consumes it are one operation
         * (crop_rec_polling_cbr -> set_zoom(other) -> set_zoom(back), under
         * gui_uilock so no manual zoom can interleave). The flag is consumed
         * below, after the menu-closed / in-LV / not-recording guards. */
        fullset_bounce_pending = 1;
    }

    /* B810 — bilal_fov self-bounce: like fullset (B777), arming must trigger the
     * reconfigure that re-commits C0F08184/0713C through the engio_write_hook @290F98
     * — otherwise the substitution has no batch to modify and the state stays native
     * (B810 first test: last184/713=0 = never fired, image = asintes_orig). */
    {
        static int bilal_fov_prev = 0;
        if (bilal_fov_arm != bilal_fov_prev) {
            bilal_fov_prev = bilal_fov_arm;
            if (bilal_fov_arm >= 1) fullset_bounce_pending = 1;
        }
    }
    /* B820 — bin decimate set edge: bounce on any change so the reconfigure applies (or,
     * on disarm, re-derives native = B819 disarm-restore pattern). */
    {
        static int bin_set_prev = 0;
        if (bin_set_arm != bin_set_prev) {
            bin_set_prev = bin_set_arm;
            fullset_bounce_pending = 1;
        }
    }
    /* B823 — 1x3-x5 experiment: force NATIVE X5 on arm (the whole point — get 1x3 into x5
     * where the scaler is active, like EOSM/Bilal). Edge-only so prop_request_change_wait
     * blocks once per toggle, not every poll. Disarm -> back to X1. */
    {
        static int x5_1x3_prev = 0;
        if (x5_1x3_arm != x5_1x3_prev) {
            x5_1x3_prev = x5_1x3_arm;
            if (lv && is_movie_mode() && !RECORDING) {
                /* B833 — Bilal engage order (his non-EOSM2 path, crop_rec.c refresh): zoom
                 * BOUNCE under UILOCK_EVERYTHING, no PauseLiveView/ResumeLiveView (that pair is
                 * his EOSM2-only fallback; on 5D3 Resume came back in ds=1 → the very
                 * oscillation + mixed develop state (BBOX ds=5 mi=1/te2=cd54) it was meant to
                 * fix). Drop to a known x1, let Canon settle, then request x5 — Canon rebuilds
                 * develop+display coherently from zoom state (mi derives to 5 natively; NEVER
                 * force mi — B796/B823=2 = fp-stall). The x5 keeper below holds it afterwards. */
                info_led_on();
                gui_uilock(UILOCK_EVERYTHING);
                int z1 = 1;
                prop_request_change_wait(PROP_LV_DISPSIZE, &z1, 4, 1000);
                if (x5_1x3_arm) {
                    extern int wait_lv_frames(int num_frames);
                    wait_lv_frames(2);
                    int z5 = 5;
                    prop_request_change_wait(PROP_LV_DISPSIZE, &z5, 4, 1000);
                }
                gui_uilock(UILOCK_NONE);
                info_led_off();
            }
            /* no fullset_bounce_pending here — the bounce above IS the reconfigure */
        }
    }
    /* B824 — x5 cmos variant sweep: on change, re-apply the cmos readout (sensor reconfigures
     * on zoom change) so we can sweep values without re-flashing.
     * B837 — the last remaining PauseLiveView/ResumeLiveView replaced with the same safe zoom
     * bounce as the engage path. This block fires exactly on a B827 variant change, and the
     * 2026-08-16 evening incident (trash press → camera lands in PLAYBACK, no way back to LV;
     * BBOX: lv=0 with stale ds=5, sc=10s, req=07/17 mid-transition) happened right after a
     * variant change: Resume failing mid-transition leaves LV paused = the playback trap.
     * Same B833 lesson: Pause/Resume is Bilal's EOSM2-only fallback, on 5D3 it misbehaves. */
    {
        static int x5_cmos_prev = 0;
        if (x5_cmos_variant != x5_cmos_prev) {
            x5_cmos_prev = x5_cmos_variant;
            if (x5_1x3_arm && lv && is_movie_mode() && !RECORDING && lv_dispsize == 5
                && !lv_path_transition_busy()) {
                info_led_on();
                gui_uilock(UILOCK_EVERYTHING);
                int sz1 = 1;
                prop_request_change_wait(PROP_LV_DISPSIZE, &sz1, 4, 1000);
                extern int wait_lv_frames(int num_frames);
                wait_lv_frames(2);
                int sz5 = 5;
                prop_request_change_wait(PROP_LV_DISPSIZE, &sz5, 4, 1000);
                gui_uilock(UILOCK_NONE);
                info_led_off();
            }
        }
    }

    /* B812 — decimate-to-fit, two levels:
     * 1 = B811 reference (hivw=4 engio raise — proven fragile/reverting; kept for A/B).
     * 2 = OPTION 1: upstream base (sel rec4 + e24 make-room + c13 decimate) + g_config
     *     SOURCE seed via cam_dump b4_hook (d2f_src). hivw/rw OFF — the window raise
     *     comes from the source seed, no engio fight, no B755 readwin interlock needed
     *     (b4 patches window+out+comp in the SAME message => coherent by construction).
     * Self-bounces on arm so the reconfigure consuming the seed is one operation. */
    if (d2f_arm != d2f_prev) {
        d2f_prev = d2f_arm;
        if (d2f_arm == 1) {
            d2f_src = 0;
            sel_arm = 1; e24_arm = 1; hivw_arm = 4; rw_arm = 1; c13_arm = 1;
            fullset_bounce_pending = 1;
        } else if (d2f_arm == 2) {
            sel_arm = 1; e24_arm = 1; hivw_arm = 0; rw_arm = 0; c13_arm = 1;
            d2f_src = 1;
            fullset_bounce_pending = 1;
        } else if (d2f_arm >= 3) {
            /* B813 W-coherent: Hiv->2339=d38=capture rows (Canon relation Hiv==d38),
             * c13 OFF (B812 measured: count is EEKO-rebuilt from the window; the
             * c13 value-match can't see 2339-family values anyway), rw OFF (window
             * comes from the source seed).
             * B814: hivw 4 -> 6 (2339 WITHOUT the ds gate). B813 BBOX: 184=5/1,
             * UP184=525 = the raise reverted exactly as B744/753 documented — the
             * native re-commit lands during LV re-init when ds lies. arm=6 is the
             * documented fix (value-match 0x525 = X1-only identity, anyDS). */
            sel_arm = 1; e24_arm = 1; hivw_arm = 6; rw_arm = 0; c13_arm = 0;
            d2f_src = 2;
            fullset_bounce_pending = 1;
        } else {
            /* B819 — DISARM edge: restore native without a power-cycle. B818 test showed
             * "freeze even without armed" = stale W-state: after disarming, the live regs +
             * dest g_config kept the raised W-values (UP184=923, comp=8fd, g44=08fe) because
             * NO reconfigure re-derived them (the restore only happens via a builder/bounce
             * pass, which was never triggered on disarm). Fix: with all substitutions now off,
             * request a bounce -> Canon re-runs the reconfigure -> the hooks pass through and
             * native values are committed = clean state, no power-cycle. */
            d2f_src = 0;
            c13_arm = 0; rw_arm = 0; hivw_arm = 0; sel_arm = 0; e24_arm = 0;
            fullset_bounce_pending = 1;
        }
    }

    /* B882 — Bilal develop-ingest coherent set + EDMAC#9 (see b882_arm decl). Edge-triggered:
     * arms the exact B813/814 set (sel rec4 + e24 make-room + hivw 2339 + source seed) PLUS
     * ved9 (EDMAC#9 vertical raise) — the one untested Bilal piece — then self-bounces so the
     * reconfigure consuming the set is one clean operation. Disarm restores native via a bounce
     * (B819 lesson: stale raised W-state needs a builder pass to revert). Gated in the arms
     * themselves (e24/hivw/ved9 all gate 1x3 X1). */
    if (b882_arm != b882_prev) {
        b882_prev = b882_arm;
        if (b882_arm) {
            sel_arm = 1; e24_arm = 1; hivw_arm = 6; d2f_src = 2;
            ved9_arm = 1; ved9_ya = 1274;   /* EDMAC#9 vertical raise (staged; native 1079) */
            fullset_bounce_pending = 1;
        } else {
            sel_arm = 0; e24_arm = 0; hivw_arm = 0; d2f_src = 0;
            ved9_arm = 0; c13_arm = 0; rw_arm = 0;
            fullset_bounce_pending = 1;
        }
    }

    /* B887 — PATH A: buffer ENLARGE (3 verified patch_instruction) + B882 develop full-read.
     * See afull_arm decl. patch_instruction (code, I-cache) NE patch_memory (ROM data = toxic).
     * case8 0x280000→0x500000 (drží full 2402@1904) + relokovat case9/10 do mezery (no overlap).
     * Enlarge řeší buffer-edge (compositor 2301 co zabil B882). Unpatch na disarm = recoverable. */
    if (afull_arm != afull_prev) {
        afull_prev = afull_arm;
        if (afull_arm) {
            if (!afull_patched) {
                patch_instruction(0xFF166108, 0xE3A0070A, 0xE3A00714, "B887 case8 YUV buf 0x500000");   /* size 0x280000→0x500000 */
                patch_instruction(0xFF166114, 0xE28C270A, 0xE28C2714, "B887 case9 reloc +0x500000");     /* base ip+0x280000→+0x500000 */
                patch_instruction(0xFF166124, 0xE28C2832, 0xE28C285A, "B887 case10 reloc +0x5a0000");    /* base ip+0x320000→+0x5a0000 */
                /* B888 REVERTED — RSHD-V const 1318→2402 propagoval kompozitor na 2301 (dump: comp=8fd)
                 * → přetekl JEHO buffer (compositor C0F3B má vlastní buffer, NEzvětšený) → FREEZE.
                 * B887 (bez RSHD-V) = alive, kompozitor 1279 (fit), víc FOV, cartoon. RSHD-V byla chyba.
                 * Cartoon fix jinak (engage 11ACC decimate 2339→1279, ne raise compositor). */
                afull_patched = 1;
            }
            /* B882 develop full-read (Hiv 2339 + EDMAC#24 make-room + EDMAC#9) */
            sel_arm = 1; e24_arm = 1; hivw_arm = 6; d2f_src = 2;
            ved9_arm = 1; ved9_ya = 2339;   /* EDMAC#9 → full-ish (match Hiv 2339) */
            fullset_bounce_pending = 1;
        } else {
            if (afull_patched) {
                unpatch_memory(0xFF166108);
                unpatch_memory(0xFF166114);
                unpatch_memory(0xFF166124);
                afull_patched = 0;
            }
            sel_arm = 0; e24_arm = 0; hivw_arm = 0; d2f_src = 0;
            ved9_arm = 0; c13_arm = 0; rw_arm = 0;
            fullset_bounce_pending = 1;
        }
    }

    /* v224 — research snapshot. Runs FIRST, unconditional on toggle.
     * No gates beyond toggle + lv. Captures each zoom mode once when stable. */
    if (bilal_v224 && lv && !RECORDING)
    {
        if (lv_dispsize == v224_last_dispsize)
        {
            v224_stable_frames++;
        }
        else
        {
            v224_stable_frames = 0;
            v224_last_dispsize = lv_dispsize;
        }

        int slot = -1;
        uint8_t bit = 0;
        if      (lv_dispsize == 1)  { slot = 0; bit = 0x01; }
        else if (lv_dispsize == 5)  { slot = 1; bit = 0x02; }
        else if (lv_dispsize == 10) { slot = 2; bit = 0x04; }

        if (slot >= 0
            && v224_stable_frames >= V224_STABLE_REQ
            && !(v224_captured & bit))
        {
            volatile uint32_t *dst = (slot == 0) ? v224_snap_x1
                                  : (slot == 1) ? v224_snap_x5
                                                : v224_snap_x10;
            int idx = 0;
            for (int r = 0; v224_ranges[r].count; r++)
            {
                uint32_t base = v224_ranges[r].base;
                uint32_t cnt  = v224_ranges[r].count;
                for (uint32_t i = 0; i < cnt && idx < V224_TOTAL; i++)
                {
                    dst[idx++] = MEM(base + i * 4);
                }
            }
            v224_captured |= bit;
            v224_capture_evts++;
        }
        else if (slot < 0 || (v224_captured & bit))
        {
            v224_skips++;
        }
    }
    else if (!bilal_v224 && v224_captured != 0)
    {
        /* Toggle OFF: reset captured mask so next ON cycle starts fresh */
        v224_captured = 0;
        v224_stable_frames = 0;
        v224_last_dispsize = 0;
    }

    /* v225 (v226 v3) — always-on recording + per-mode cap reset.
     * On arm: populate last_seen, no events. While active: record diffs,
     * per-addr cap 4. On lv_dispsize change: reset addr_count[] so each
     * mode gets fresh 4-event budget per addr. wins counter tracks
     * detected transitions (sanity check). */
    /* arm_pending fires baseline UNCONDITIONALLY — no lv gate so user can
     * arm before entering LV without getting stuck. Event capture below
     * still requires lv. */
    if (v225_arm_pending)
    {
        /* Baseline: populate last_seen, NO events recorded. */
        int idx = 0;
        for (int r = 0; v225_ranges[r].count; r++)
        {
            uint32_t base = v225_ranges[r].base;
            uint32_t cnt  = v225_ranges[r].count;
            for (uint32_t i = 0; i < cnt && idx < V225_TOTAL; i++, idx++)
            {
                v225_last_seen[idx]  = MEM(base + i * 4);
                v225_addr_count[idx] = 0;
            }
        }
        v225_arm_pending      = 0;
        v225_active           = 1;
        v225_tick             = 0;
        v225_evt_count        = 0;
        v225_overflow         = 0;
        v225_window_opens     = 0;
        v225_addr_capped      = 0;
        v225_window_remaining = 0;
        v225_prev_disp        = (uint32_t)lv_dispsize;
        v225_arm_ms           = (uint32_t)get_ms_clock();

        /* v228 chokepoint hook — co-arm with v225 polling sweep.
         * Reset ring, install firmware patch, then enable logging. Install
         * order matters: patch placeholders must resolve to live globals
         * BEFORE the B.W goes live (handled inside v228_install). */
        if (v228_enable)
        {
            v228_evt_count = 0;
            v228_overflow  = 0;
            v228_install();
            v228_active    = 1;
            /* v255 — co-arm IPC cmd-dispatch logger (fn_1B938). Reset + active. */
            v255_evt_count = 0;
            v255_overflow  = 0;
            v255_install();
            v255_active    = 1;
        }
    }
    else if (v225_active && lv && !RECORDING)
    {
        {
            v225_tick++;

            /* Auto-stop after fixed real-time duration */
            uint32_t now_ms = (uint32_t)get_ms_clock();
            if ((now_ms - v225_arm_ms) >= V225_AUTO_STOP_MS)
            {
                v225_active = 0;
                v225_flush_request = 1;  /* cam_dump task will push 'X' */
                /* Co-stop v228 chokepoint capture */
                if (v228_installed)
                {
                    v228_active = 0;
                    v228_uninstall();
                    v228_flush_request = 1;
                }
                if (v255_installed)
                {
                    v255_active = 0;
                    v255_uninstall();
                }
            }

            /* Diagnostic: track lv_dispsize even if no transition detected */
            uint32_t cur_disp = (uint32_t)lv_dispsize;
            if (cur_disp > v225_max_disp_seen) v225_max_disp_seen = cur_disp;

            /* Mode change: reset per-addr cap so each mode gets fresh budget */
            if (cur_disp != v225_prev_disp)
            {
                v225_prev_disp = cur_disp;
                /* Record distinct dispsize sequence for diagnostic */
                if (v225_disp_seq_idx < 16)
                {
                    v225_disp_seq[v225_disp_seq_idx++] = cur_disp;
                }
                for (int i = 0; i < V225_TOTAL; i++)
                {
                    v225_addr_count[i] = 0;
                }
                v225_window_opens++;
            }

            int idx = 0;
            uint8_t mode = (uint8_t)lv_dispsize;
            for (int r = 0; v225_ranges[r].count; r++)
            {
                uint32_t base = v225_ranges[r].base;
                uint32_t cnt  = v225_ranges[r].count;
                for (uint32_t i = 0; i < cnt && idx < V225_TOTAL; i++, idx++)
                {
                    uint32_t v = MEM(base + i * 4);
                    if (v != v225_last_seen[idx])
                    {
                        if (v225_addr_count[idx] < V225_PER_ADDR_CAP)
                        {
                            if (v225_evt_count < V225_MAX_EVTS)
                            {
                                v225_evts[v225_evt_count].addr    = base + i * 4;
                                v225_evts[v225_evt_count].new_val = v;
                                v225_evts[v225_evt_count].old_val = v225_last_seen[idx];
                                v225_evts[v225_evt_count].tick    = (uint16_t)v225_tick;
                                v225_evts[v225_evt_count].mode    = mode;
                                v225_evt_count++;
                                v225_addr_count[idx]++;
                            }
                            else
                            {
                                v225_overflow++;
                            }
                        }
                        else
                        {
                            v225_addr_capped++;
                        }
                        v225_last_seen[idx] = v;
                    }
                }
            }
        }
    }

    /* v170 zoom_lock — install A and B hooks once on first non-zero zoom_lock.
     * Hooks are benign when their gate fails (passive count only). No polling
     * patch (Strategy C/v168/v169 was patch_memory toxic — DO NOT REPEAT). */
    if (is_5D3 && is_camera("5D3", "1.2.3"))
    {
        if (zoom_lock && PATH_SELECT_RET && !v170_A_patched)
        {
            patch_hook_function(PATH_SELECT_RET, MEM_PATH_SELECT_RET,
                                &v170_A_hook, "crop_rec: v170 A classifier");
            v170_A_patched = 1;
        }
        if (zoom_lock && GET_PATH_INFO && !v170_B_patched)
        {
            patch_hook_function(GET_PATH_INFO, MEM_GET_PATH_INFO,
                                &v170_B_hook, "crop_rec: v170 B lookup");
            v170_B_patched = 1;
        }

        /* v194 — PROP zoom edge trigger.
         * mode 1 = x5, mode 2 = x10. Calls set_lv_zoom() → Canon's PROP
         * handler runs full coordinated dispatch. Edge-triggered to avoid
         * PROP queue spam. */
        extern void set_lv_zoom(int zoom);
        static int prev_eeko_override = 0;
        if (eeko_override != prev_eeko_override && lv && !RECORDING
            && CROP_PRESET_MENU == CROP_PRESET_1x3)
        {
            int curr = eeko_override;
            int was_prop = (prev_eeko_override == 1 || prev_eeko_override == 2);
            int is_prop  = (curr == 1 || curr == 2);
            if (is_prop)
            {
                set_lv_zoom((curr == 2) ? 10 : 5);
            }
            else if (was_prop)
            {
                set_lv_zoom(1);
            }
            prev_eeko_override = curr;
        }

        /* v194 — mode 3 polling: 3B0xx 1.5× H stretch baseline + per-toggle ext.
         * 3B054/070/074 always written; 3B028 / 08578 added only when their
         * separate menu toggles are ON.
         * v193 finding: 3B028 toggle = Canon mode reclass + freeze.
         * v193 finding: 08578 toggle = safe (no freeze, no display change yet). */
        if (eeko_override == 3
            && lv && !RECORDING
            && CROP_PRESET_MENU == CROP_PRESET_1x3
            && v175_shadow_base != 0
            && lv_dispsize == 1)
        {
            int wrote = 0;
            const uint32_t Pv = 0x04F9;
            const uint32_t Ph_s = 0x0B28;
            const uint32_t t_054 = ((Pv + 0x06) << 16) | (Ph_s + 0x07);
            const uint32_t t_070 = ((Pv + 0x06) << 16) | (Ph_s + 0x57);
            const uint32_t t_074 = ( Pv          << 16) | (Ph_s + 0x57);
            const uint32_t t_028 = 0x00000020;
            const uint32_t t_578 = 0x00000000;
            const uint32_t t_0DC = 0x030404D3;  /* v195 — x5 native from v178 */

            int mismatch = (shamem_read(0xC0F3B054) != t_054 ||
                            shamem_read(0xC0F3B070) != t_070 ||
                            shamem_read(0xC0F3B074) != t_074 ||
                            (test_3B028 && shamem_read(0xC0F3B028) != t_028) ||
                            (test_08578 && shamem_read(0xC0F08578) != t_578) ||
                            (test_3B0DC && shamem_read(0xC0F3B0DC) != t_0DC));

            if (mismatch)
            {
                EngDrvOutLV(0xC0F3B054, t_054);
                EngDrvOutLV(0xC0F3B070, t_070);
                EngDrvOutLV(0xC0F3B074, t_074);
                MEM(v175_shadow_base + 0x3B054) = t_054;
                MEM(v175_shadow_base + 0x3B070) = t_070;
                MEM(v175_shadow_base + 0x3B074) = t_074;
                if (test_3B028)
                {
                    EngDrvOutLV(0xC0F3B028, t_028);
                    MEM(v175_shadow_base + 0x3B028) = t_028;
                }
                if (test_08578)
                {
                    EngDrvOutLV(0xC0F08578, t_578);
                    MEM(v175_shadow_base + 0x08578) = t_578;
                }
                if (test_3B0DC)
                {
                    EngDrvOutLV(0xC0F3B0DC, t_0DC);
                    MEM(v175_shadow_base + 0x3B0DC) = t_0DC;
                }
                wrote = 1;
            }
            if (wrote) v175_writes++;
            else       v175_skips++;
        }
        else if (eeko_override == 1
                 && (bilal_g3B || bilal_g3A || bilal_g38 || bilal_g42 || bilal_g1A || bilal_ipipe || bilal_preview_h || bilal_lv_dest || bilal_fb_8548 || bilal_lcd_b074 || bilal_d014 || bilal_dump || bilal_coherent_h || bilal_lock5 || bilal_uniform || bilal_pstate_src || bilal_lock_afframe || bilal_out_stretch || bilal_v217 || bilal_v218 || bilal_v219 || bilal_v222 || bilal_v223 || bilal_v233 || bilal_full_z5)
                 && lv && !RECORDING
                 && CROP_PRESET_MENU == CROP_PRESET_1x3
                 && v175_shadow_base != 0
                 && lv_dispsize == 5)
        {
            /* v199 — group bisect. v198 freeze with all 19 regs (NATIVE values).
             * Each group toggleable separately. bilal_full_z5 acts as master
             * (all groups). 38xxx group flagged dangerous (5D3-inert per memory).
             * NATIVE x5 values: V=0x0309, H=0x0488 (HW-derived, no stretch). */
            int wrote = 0;
            const uint32_t V_native = 0x0309;
            const uint32_t H_native = 0x0488;
            /* v200/v201 — V/H stretch sliders + offset pads. pct=100 = native. */
            uint32_t V = V_native;
            uint32_t H = H_native;
            if (bilal_v_stretch >= 90 && bilal_v_stretch <= 130)
                V = (V_native * bilal_v_stretch) / 100;
            if (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                H = (H_native * bilal_h_stretch) / 100;
            const uint32_t H4 = H >> 2;
            const uint32_t VP = bilal_v_pad;   /* additive pad for V+x constants */
            const uint32_t HP = bilal_h_pad;   /* additive pad for H/H4 trailing constants */

            #define WBOTH(R, V) do { \
                EngDrvOutLV((R), (V)); \
                MEM(v175_shadow_base + ((R) & 0x7FFFF)) = (V); \
            } while(0)

            if (bilal_g3B || bilal_full_z5)
            {
                WBOTH(0xC0F3B054, ((V + 0x6 + VP) << 16) + H + 0x07 + HP);
                WBOTH(0xC0F3B070, ((V + 0x6 + VP) << 16) + H + 0x57 + HP);
                WBOTH(0xC0F3B074, ((V       + VP) << 16) + H + 0x57 + HP);
                WBOTH(0xC0F3B0DC, ((V       + VP) << 16) + H + 0x4F + HP);
            }
            if (bilal_g3A || bilal_full_z5)
            {
                WBOTH(0xC0F3A04C, ((V + 0x6 + VP) << 16) + H4 + 0x05 + HP);
                WBOTH(0xC0F3A0A0, ((V + 0xa + VP) << 16) + H + 0x0B + HP);
                WBOTH(0xC0F3A0B0, ((V + 0xa + VP) << 16) + H + 0x08 + HP);
            }
            if (bilal_g38 || bilal_full_z5)
            {
                WBOTH(0xC0F38070, ((V + 0x9 + VP) << 16) + H4 + 0x05 + HP);
                WBOTH(0xC0F38078, ((H4 + 0x6 + HP) << 16) + 0x01);
                WBOTH(0xC0F3807C, (H4 + 0x05 + HP) << 16);
                WBOTH(0xC0F38080, ((V + 0x7 + VP) << 16) + 0x02);
                WBOTH(0xC0F38084, (H4 + 0x07 + HP) << 16);
                WBOTH(0xC0F38094, (V + 0xa + VP) << 16);
                WBOTH(0xC0F380A0, (H4 + 0x07 + HP) << 16);
                WBOTH(0xC0F380A4, (H4 + 0x07 + HP) << 16);
            }
            if (bilal_g42 || bilal_full_z5)
            {
                WBOTH(0xC0F42014, ((V + 0x9 + VP) << 16) + H4 + 0x05 + HP);
                WBOTH(0xC0F4204C, ((V + 0x9 + VP) << 16) + H4 + 0x05 + HP);
                WBOTH(0xC0F42194, H4 + 0x05 + HP);
            }
            if (bilal_g1A || bilal_full_z5)
            {
                WBOTH(0xC0F1A00C, (V << 16) + H - 0x01 + HP);
            }
            /* v203 — IPIPE2/IPIPE3 H stretch. V_high stays native (different
             * processed dims per stage, scaling them risks freeze). Apply
             * bilal_h_stretch only to low 16 bits (H source dim).
             * Native zoom5: 11354=0x023B0480, 11394=0x02FF047F, 11450=0x04370653. */
            if (bilal_ipipe)
            {
                const uint32_t H_11354_n = 0x0480;
                const uint32_t H_11394_n = 0x047F;
                const uint32_t H_11450_n = 0x0653;
                uint32_t H_11354 = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                                   ? (H_11354_n * bilal_h_stretch) / 100 : H_11354_n;
                uint32_t H_11394 = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                                   ? (H_11394_n * bilal_h_stretch) / 100 : H_11394_n;
                uint32_t H_11450 = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                                   ? (H_11450_n * bilal_h_stretch) / 100 : H_11450_n;
                WBOTH(0xC0F11354, (0x023B << 16) | (H_11354 + HP));
                WBOTH(0xC0F11394, (0x02FF << 16) | (H_11394 + HP));
                WBOTH(0xC0F11450, (0x0437 << 16) | (H_11450 + HP));
            }
            /* v204 — path B: modify Preview_Control[5][1] @ 0x01e81c88 in EEKO RAM.
             * 5D3 source value for FUN_008d3ed4's `param_5[1]` → 11354 low 16 bits.
             * RAM write only (NOT MMIO) → no race with EEKO/HW pipeline.
             * Either EEKO re-reads each frame (cascade auto) OR caches (need
             * re-trigger). Diagnostic counter tracks writes + read-back. */
            if (bilal_preview_h)
            {
                const uint32_t H_native = 0x0480;
                uint32_t H_target = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                                    ? (H_native * bilal_h_stretch) / 100 : H_native;
                /* Read current value */
                uint32_t curr = MEM(0x01E81C88);
                v204_pv_readback = curr;
                if (curr != H_target)
                {
                    MEM(0x01E81C88) = H_target;
                    v204_pv_last_w = H_target;
                    v204_pv_writes++;
                }
                else
                {
                    v204_pv_skips++;
                }
            }
            /* v205 — LV destination 04210/04214 override (zoom-invariant LCD dest).
             * Native: 04210=0x018A06F0 (V=394, H=1776), 04214=0x000006F0 (H=1776).
             * H stretch slider scales H. V stays native. */
            if (bilal_lv_dest)
            {
                const uint32_t V_4210_n = 0x018A;
                const uint32_t H_n      = 0x06F0;
                uint32_t H = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                             ? (H_n * bilal_h_stretch) / 100 : H_n;
                uint32_t v04210 = (V_4210_n << 16) | (H + HP);
                uint32_t v04214 = (H + HP);
                if (shamem_read(0xC0F04210) != v04210 || shamem_read(0xC0F04214) != v04214)
                {
                    EngDrvOutLV(0xC0F04210, v04210);
                    EngDrvOutLV(0xC0F04214, v04214);
                    MEM(v175_shadow_base + 0x04210) = v04210;
                    MEM(v175_shadow_base + 0x04214) = v04214;
                    v205_dest_last = v04210;
                    v205_dest_writes++;
                }
                else
                {
                    v205_dest_skips++;
                }
            }
            /* v206 — FB scaler 0xC0F08548 (0x0F6F1854 native).
             * Stretch low 16 bits (assumed H portion). */
            if (bilal_fb_8548)
            {
                const uint32_t V_n = 0x0F6F;
                const uint32_t H_n = 0x1854;
                uint32_t H = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                             ? (H_n * bilal_h_stretch) / 100 : H_n;
                uint32_t v8548 = (V_n << 16) | H;
                if (shamem_read(0xC0F08548) != v8548)
                {
                    EngDrvOutLV(0xC0F08548, v8548);
                    MEM(v175_shadow_base + 0x08548) = v8548;
                    v206_writes++;
                }
                else v206_skips++;
            }
            /* v206 — LCD compositor 0xC0F0B074 (0x0DAD0D91 native).
             * Stretch low 16 bits. */
            if (bilal_lcd_b074)
            {
                const uint32_t V_n = 0x0DAD;
                const uint32_t H_n = 0x0D91;
                uint32_t H = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                             ? (H_n * bilal_h_stretch) / 100 : H_n;
                uint32_t vB074 = (V_n << 16) | H;
                if (shamem_read(0xC0F0B074) != vB074)
                {
                    EngDrvOutLV(0xC0F0B074, vB074);
                    MEM(v175_shadow_base + 0x0B074) = vB074;
                    v206_writes++;
                }
                else v206_skips++;
            }
            /* v210 — coherent multi-source H stretch. Modify ALL 4 RAM source
             * locations atomically (within single polling tick). Avoids cascade
             * incoherence that caused v204 freeze. */
            if (bilal_coherent_h)
            {
                const uint32_t H_n = 0x0480;
                uint32_t H = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                             ? (H_n * bilal_h_stretch) / 100 : H_n;
                v210_h_target = H;
                /* Read all 4, only write if any differs (avoid race rewrites) */
                if (MEM(0x01E81C88) != H || MEM(0x01E81CA0) != H)
                {
                    /* Atomic-ish: 4 writes in tight sequence */
                    MEM(0x01E81C88) = H;       /* H primary → 11354/11394 low */
                    MEM(0x01E81CA0) = H;       /* H secondary → RSZ S1 H */
                    /* V left native (no V stretch in this toggle) */
                    v210_writes++;
                }
                else
                {
                    v210_skips++;
                }
            }
            /* v211 — Coherent H + force mode_idx lock to 5 (counter Canon's
             * safety classifier flip to 1). Per v210 freeze analysis:
             * Canon's classifier writes PSA80[0] = 1 when cascade detected.
             * If we force mode_idx back to 5 in polling, race may resolve
             * before downstream X1 init writes complete. */
            if (bilal_lock5)
            {
                const uint32_t H_n = 0x0480;
                uint32_t H = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                             ? (H_n * bilal_h_stretch) / 100 : H_n;
                /* Write all 4 H sources + force PSA80[0] = 5 atomically */
                MEM(0x01E81C88) = H;             /* H primary */
                MEM(0x01E81CA0) = H;             /* H secondary */
                MEM(0x01E81A80) = 5;             /* mode_idx lock (PSA80[0]) */
                v210_writes++;
            }
            /* v213 — Modify preview_state TRUE source values.
             * EEKO computes Preview_Control[+0x30/+0x38] from preview_state[+0x15C/+0x164].
             * Modifying preview_state directly is the BEDROCK source modification.
             * If EEKO recomputes Preview_Control on next mode change with our values,
             * full coherent cascade follows. */
            if (bilal_pstate_src)
            {
                const uint32_t H_n = 0x0480;
                uint32_t H = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                             ? (H_n * bilal_h_stretch) / 100 : H_n;
                v213_h_target = H;
                /* Modify TRUE source: preview_state +0x15C (H) and +0x164 (V left native) */
                MEM(0x01E81BDC) = H;        /* preview_state[+0x15C] H true source */
                /* ALSO modify Preview_Control directly for instant effect */
                MEM(0x01E81C88) = H;        /* H primary */
                MEM(0x01E81CA0) = H;        /* H secondary */
                /* Lock mode_idx to 5 (defensive) */
                MEM(0x01E81A80) = 5;
                v213_writes++;
            }
            /* v214 — Lock AF box centered. Bilal note: focus box pos changes
             * trigger Canon preview reconfig (compositor pos, IPIPE crop) which
             * can break our cascade and produce black/frozen preview.
             * Calling center_lv_afframe() once per polling tick (every 100ms)
             * counter-acts user accidental input or Canon auto-positioning.
             * Only effective in zoom modes where AF box concept exists. */
            if (bilal_lock_afframe && lv_dispsize >= 5)
            {
                center_lv_afframe();
                v214_afframe_centers++;
            }
            /* v215 — OUTPUT stretch (post-cascade scaler upscale).
             * Targets x5 (lv_dispsize == 5). Native:
             *   11450 = 0x04370653 (V=1079, H=1619)
             *   11588 = 0x02FF047F (V=767, H=1151)
             *   1A00C = 0x02FF047F
             * Slider 100=native; 150 = 1.5× desqueeze.
             * Write both shadow and MMIO (Bilal EngDrvOut pattern). */
            if (bilal_out_stretch && lv_dispsize == 5)
            {
                int pct = bilal_h_stretch;
                if (pct < 100 || pct > 200) pct = 100;
                /* H_native: 11450=0x0653 (1619), 11588/1A00C=0x047F (1151) */
                uint32_t h_11450 = (0x0653 * pct) / 100;
                uint32_t h_other = (0x047F * pct) / 100;
                /* Cap at native HD bounds (0x077F = 1919 max for 11450 H field) */
                if (h_11450 > 0x077F) h_11450 = 0x077F;
                if (h_other > 0x077F) h_other = 0x077F;
                uint32_t v_11450 = 0x0437;       /* keep V native */
                uint32_t v_other = 0x02FF;
                uint32_t target_11450 = (v_11450 << 16) | h_11450;
                uint32_t target_11588 = (v_other << 16) | h_other;
                uint32_t target_1A00C = (v_other << 16) | h_other;
                v215_h_target = h_11450;
                /* Read current and skip if already match (avoid race rewrites) */
                if (shamem_read(0xC0F11450) != target_11450 ||
                    shamem_read(0xC0F11588) != target_11588 ||
                    shamem_read(0xC0F1A00C) != target_1A00C)
                {
                    /* Bilal pattern: shadow_base + offset = ICU shadow,
                     * EngDrvOutLV = MMIO + EEKO sync */
                    EngDrvOutLV(0xC0F11450, target_11450);
                    EngDrvOutLV(0xC0F11588, target_11588);
                    EngDrvOutLV(0xC0F1A00C, target_1A00C);
                    /* Also poke shadow buffer so reads stay coherent */
                    MEM(v175_shadow_base + 0x11450) = target_11450;
                    MEM(v175_shadow_base + 0x11588) = target_11588;
                    MEM(v175_shadow_base + 0x1A00C) = target_1A00C;
                    v215_writes++;
                }
                else
                {
                    v215_skips++;
                }
            }
            /* v217 — Bilal port with 5D3 calibrated values + PDM stability gate.
             * Targets only x5 mode. Avoids IPIPE2/3 (HW DMA freeze path).
             * Modifies 16 downstream regs (38xxx CH0 + 3A0xx YUV + 3B0xx
             * compositor + 1A00C chroma) with empirically-measured native x5
             * values, scaling H field by slider %.
             *
             * Stability gate: lv_dispsize==5 AND PathDriveMode->zoom==5
             * (PDM @ 0x56424 >> 16 = u16 zoom field).
             * Skips all writes during transition window. */
            if (bilal_v217)
            {
                /* Stability gate */
                uint32_t pdm_zoom = (MEM(0x56424) >> 16) & 0xFFFF;
                if (lv_dispsize != 5 || pdm_zoom != 5)
                {
                    v217_gate_blocks++;
                }
                else
                {
                    int pct = bilal_h_stretch;
                    if (pct < 100 || pct > 200) pct = 100;

                    /* Native x5 H = 0x480 (1152). H_stretched = (0x480*pct)/100. */
                    uint32_t H = 0x480;
                    uint32_t Hs = (H * pct) / 100;
                    uint32_t H4 = H / 4;          /* used in 38078/7C/84/A0/A4 */
                    uint32_t H4s = Hs / 4;
                    v217_h_target = Hs;

                    /* Compute targets per Bilal-pattern with 5D3 native deltas.
                     * For each reg: take native VALUE, replace H component with
                     * stretched H. V keeps native (no V stretch in this toggle).
                     *
                     * Native x5 (all at H=0x480):
                     *   38070 = 0x0317 012A   →  V_part=0x317, H_part=0x12A=H/4+0xA
                     *   38078 = 0x012B 0001   →  H_part=0x12B=H/4+0xB
                     *   3807C = 0x012A 0000   →  H_part=0x12A=H/4+0xA
                     *   38080 = 0x0315 0002   →  V_part=0x315, no H
                     *   38084 = 0x012C 0000   →  H_part=0x12C=H/4+0xC
                     *   38094 = 0x0318 0000   →  V_part=0x318, no H
                     *   380A0 = 0x012C 0000   →  H_part=0x12C
                     *   380A4 = 0x012C 0000   →  H_part=0x12C
                     *   3A04C = 0x030F 04AB   →  V_part=0x30F, H_part=0x4AB
                     *   3A0A0 = 0x0313 0490   →  V_part=0x313, H_part=0x490=H+0x10
                     *   3A0B0 = 0x0313 0490   →  V_part=0x313, H_part=0x490
                     *   3B054 = 0x030F 048F   →  V_part=0x30F, H_part=0x48F=H+0xF
                     *   3B070 = 0x030F 04DF   →  V_part=0x30F, H_part=0x4DF=H+0x5F
                     *   3B074 = 0x0309 04DF   →  V_part=0x309, H_part=0x4DF
                     *   3B0DC = 0x0304 04D3   →  V_part=0x304, H_part=0x4D3=H+0x53
                     *   1A00C = 0x02FF 047F   →  V_part=0x2FF, H_part=0x47F=H-1
                     *
                     * H_part is computed from H (current Hs after stretch).
                     * V_part stays at native (we don't stretch V here). */

                    /* H_part computations (5D3 calibrated) */
                    uint32_t hp_38070 = H4s + 0xA;       /* H/4 + 0xA */
                    uint32_t hp_38078 = H4s + 0xB;
                    uint32_t hp_3807C = H4s + 0xA;
                    uint32_t hp_38084 = H4s + 0xC;
                    uint32_t hp_380A0 = H4s + 0xC;
                    uint32_t hp_3A04C = Hs * 0x4AB / H;  /* preserve scale ratio */
                    /* Actually 0x4AB doesn't fit clean H+const. Use proportional: */
                    if (hp_3A04C > 0x07FF) hp_3A04C = 0x07FF;
                    uint32_t hp_3A0A0 = Hs + 0x10;
                    uint32_t hp_3A0B0 = Hs + 0x10;
                    uint32_t hp_3B054 = Hs + 0xF;
                    uint32_t hp_3B070 = Hs + 0x5F;
                    uint32_t hp_3B074 = Hs + 0x5F;
                    uint32_t hp_3B0DC = Hs + 0x53;
                    uint32_t hp_1A00C = Hs - 1;

                    /* Targets: V_part native | H_part computed */
                    uint32_t t_38070 = (0x0317 << 16) | hp_38070;
                    uint32_t t_38078 = (hp_38078 << 16) | 1;
                    uint32_t t_3807C = (hp_3807C << 16);
                    uint32_t t_38080 = (0x0315 << 16) | 2;
                    uint32_t t_38084 = (hp_38084 << 16);
                    uint32_t t_38094 = (0x0318 << 16);
                    uint32_t t_380A0 = (hp_380A0 << 16);
                    uint32_t t_380A4 = (hp_380A0 << 16);
                    uint32_t t_3A04C = (0x030F << 16) | hp_3A04C;
                    uint32_t t_3A0A0 = (0x0313 << 16) | hp_3A0A0;
                    uint32_t t_3A0B0 = (0x0313 << 16) | hp_3A0B0;
                    uint32_t t_3B054 = (0x030F << 16) | hp_3B054;
                    uint32_t t_3B070 = (0x030F << 16) | hp_3B070;
                    uint32_t t_3B074 = (0x0309 << 16) | hp_3B074;
                    uint32_t t_3B0DC = (0x0304 << 16) | hp_3B0DC;
                    uint32_t t_1A00C = (0x02FF << 16) | hp_1A00C;

                    /* Skip if all match (no-op slider 100%) */
                    if (shamem_read(0xC0F38070) != t_38070 ||
                        shamem_read(0xC0F3B054) != t_3B054 ||
                        shamem_read(0xC0F1A00C) != t_1A00C)
                    {
                        EngDrvOutLV(0xC0F38070, t_38070);
                        EngDrvOutLV(0xC0F38078, t_38078);
                        EngDrvOutLV(0xC0F3807C, t_3807C);
                        EngDrvOutLV(0xC0F38080, t_38080);
                        EngDrvOutLV(0xC0F38084, t_38084);
                        EngDrvOutLV(0xC0F38094, t_38094);
                        EngDrvOutLV(0xC0F380A0, t_380A0);
                        EngDrvOutLV(0xC0F380A4, t_380A4);
                        EngDrvOutLV(0xC0F3A04C, t_3A04C);
                        EngDrvOutLV(0xC0F3A0A0, t_3A0A0);
                        EngDrvOutLV(0xC0F3A0B0, t_3A0B0);
                        EngDrvOutLV(0xC0F3B054, t_3B054);
                        EngDrvOutLV(0xC0F3B070, t_3B070);
                        EngDrvOutLV(0xC0F3B074, t_3B074);
                        EngDrvOutLV(0xC0F3B0DC, t_3B0DC);
                        EngDrvOutLV(0xC0F1A00C, t_1A00C);
                        v217_writes++;
                    }
                    else
                    {
                        v217_skips++;
                    }
                }
            }
            /* v218 — Safe subset of v217. Drops 3A0xx + 1A00C (per v199 bisect:
             * g3A and g1A = freeze triggers). Keeps only 38xxx (g38=SAFE per
             * v199 = pink lines but no freeze) + 3B0xx (g3B=OK no-change).
             * 13 regs total. Same PDM gate, same slider H stretch logic. */
            if (bilal_v218)
            {
                uint32_t pdm_zoom = (MEM(0x56424) >> 16) & 0xFFFF;
                if (lv_dispsize != 5 || pdm_zoom != 5)
                {
                    v218_gate_blocks++;
                }
                else
                {
                    int pct = bilal_h_stretch;
                    if (pct < 100 || pct > 200) pct = 100;

                    uint32_t H = 0x480;
                    uint32_t Hs = (H * pct) / 100;
                    uint32_t H4s = Hs / 4;
                    v218_h_target = Hs;

                    /* H_part computations (5D3 calibrated, 38xxx + 3B0xx only) */
                    uint32_t hp_38070 = H4s + 0xA;
                    uint32_t hp_38078 = H4s + 0xB;
                    uint32_t hp_3807C = H4s + 0xA;
                    uint32_t hp_38084 = H4s + 0xC;
                    uint32_t hp_380A0 = H4s + 0xC;
                    uint32_t hp_3B054 = Hs + 0xF;
                    uint32_t hp_3B070 = Hs + 0x5F;
                    uint32_t hp_3B074 = Hs + 0x5F;
                    uint32_t hp_3B0DC = Hs + 0x53;

                    uint32_t t_38070 = (0x0317 << 16) | hp_38070;
                    uint32_t t_38078 = (hp_38078 << 16) | 1;
                    uint32_t t_3807C = (hp_3807C << 16);
                    uint32_t t_38080 = (0x0315 << 16) | 2;
                    uint32_t t_38084 = (hp_38084 << 16);
                    uint32_t t_38094 = (0x0318 << 16);
                    uint32_t t_380A0 = (hp_380A0 << 16);
                    uint32_t t_380A4 = (hp_380A0 << 16);
                    uint32_t t_3B054 = (0x030F << 16) | hp_3B054;
                    uint32_t t_3B070 = (0x030F << 16) | hp_3B070;
                    uint32_t t_3B074 = (0x0309 << 16) | hp_3B074;
                    uint32_t t_3B0DC = (0x0304 << 16) | hp_3B0DC;

                    if (shamem_read(0xC0F38070) != t_38070 ||
                        shamem_read(0xC0F3B054) != t_3B054 ||
                        shamem_read(0xC0F3B070) != t_3B070)
                    {
                        EngDrvOutLV(0xC0F38070, t_38070);
                        EngDrvOutLV(0xC0F38078, t_38078);
                        EngDrvOutLV(0xC0F3807C, t_3807C);
                        EngDrvOutLV(0xC0F38080, t_38080);
                        EngDrvOutLV(0xC0F38084, t_38084);
                        EngDrvOutLV(0xC0F38094, t_38094);
                        EngDrvOutLV(0xC0F380A0, t_380A0);
                        EngDrvOutLV(0xC0F380A4, t_380A4);
                        EngDrvOutLV(0xC0F3B054, t_3B054);
                        EngDrvOutLV(0xC0F3B070, t_3B070);
                        EngDrvOutLV(0xC0F3B074, t_3B074);
                        EngDrvOutLV(0xC0F3B0DC, t_3B0DC);
                        v218_writes++;
                    }
                    else
                    {
                        v218_skips++;
                    }
                }
            }
            /* v219 — v218 + extended 38xxx + 42xxx (Bilal full input path).
             * Hypothesis: pink-on-left from v218 38xxx is because compositor
             * downstream (38934..389EC) and OUTPUT scaler (42xxx) still see
             * native H. Adding them coherent should eliminate offset.
             * Uses Preview_H/V read live (0x300/0x480 in x5).
             * Stretches H proportionally. V kept native. */
            if (bilal_v219)
            {
                uint32_t pdm_zoom = (MEM(0x56424) >> 16) & 0xFFFF;
                if (lv_dispsize != 5 || pdm_zoom != 5)
                {
                    v219_gate_blocks++;
                }
                else
                {
                    int pct = bilal_h_stretch;
                    if (pct < 100 || pct > 200) pct = 100;

                    /* Read live Preview_V/H from Preview_Control RAM */
                    uint32_t Preview_H = MEM(0x01E81C88);
                    uint32_t Preview_V = MEM(0x01E81C94);
                    if (Preview_H == 0 || Preview_V == 0)
                    {
                        v219_gate_blocks++;
                    }
                    else
                    {
                        uint32_t Hs = (Preview_H * pct) / 100;
                        uint32_t H4s = Hs / 4;
                        uint32_t V = Preview_V;  /* keep V native */
                        v219_h_target = Hs;

                        /* v218 base — 5D3 calibrated values for 38xxx + 3B0xx */
                        uint32_t t_38070 = (0x0317 << 16) | (H4s + 0xA);
                        uint32_t t_38078 = ((H4s + 0xB) << 16) | 1;
                        uint32_t t_3807C = ((H4s + 0xA) << 16);
                        uint32_t t_38080 = (0x0315 << 16) | 2;
                        uint32_t t_38084 = ((H4s + 0xC) << 16);
                        uint32_t t_38094 = (0x0318 << 16);
                        uint32_t t_380A0 = ((H4s + 0xC) << 16);
                        uint32_t t_380A4 = ((H4s + 0xC) << 16);
                        uint32_t t_3B054 = (0x030F << 16) | (Hs + 0xF);
                        uint32_t t_3B070 = (0x030F << 16) | (Hs + 0x5F);
                        uint32_t t_3B074 = (0x0309 << 16) | (Hs + 0x5F);
                        uint32_t t_3B0DC = (0x0304 << 16) | (Hs + 0x53);

                        /* NEW v219 — extended 38xxx (Bilal formulas, downstream of preview) */
                        uint32_t t_38934 = ((V + 0x6) << 16) + H4s + 5;
                        uint32_t t_38960 = (V + 0x6) << 16;
                        uint32_t t_389A4 = ((V + 0x6) << 16) + H4s + 5;
                        uint32_t t_389B4 = ((V + 0x7) << 16) + H4s + 6;
                        uint32_t t_389D4 = ((V + 0x6) << 16) + H4s + 5;
                        uint32_t t_389E4 = ((V + 0x7) << 16) + H4s + 7;
                        uint32_t t_389EC = ((H4s + 6) << 16) + 1;

                        /* NEW v219 — 42xxx group (g42 = SAFE+green per v199) */
                        uint32_t t_42014 = ((V + 0x9) << 16) + H4s + 5;
                        uint32_t t_4204C = ((V + 0x9) << 16) + H4s + 5;
                        uint32_t t_42194 = H4s + 5;

                        if (shamem_read(0xC0F38070) != t_38070 ||
                            shamem_read(0xC0F38934) != t_38934 ||
                            shamem_read(0xC0F42014) != t_42014)
                        {
                            EngDrvOutLV(0xC0F38070, t_38070);
                            EngDrvOutLV(0xC0F38078, t_38078);
                            EngDrvOutLV(0xC0F3807C, t_3807C);
                            EngDrvOutLV(0xC0F38080, t_38080);
                            EngDrvOutLV(0xC0F38084, t_38084);
                            EngDrvOutLV(0xC0F38094, t_38094);
                            EngDrvOutLV(0xC0F380A0, t_380A0);
                            EngDrvOutLV(0xC0F380A4, t_380A4);
                            EngDrvOutLV(0xC0F38934, t_38934);
                            EngDrvOutLV(0xC0F38960, t_38960);
                            EngDrvOutLV(0xC0F389A4, t_389A4);
                            EngDrvOutLV(0xC0F389B4, t_389B4);
                            EngDrvOutLV(0xC0F389D4, t_389D4);
                            EngDrvOutLV(0xC0F389E4, t_389E4);
                            EngDrvOutLV(0xC0F389EC, t_389EC);
                            EngDrvOutLV(0xC0F42014, t_42014);
                            EngDrvOutLV(0xC0F4204C, t_4204C);
                            EngDrvOutLV(0xC0F42194, t_42194);
                            EngDrvOutLV(0xC0F3B054, t_3B054);
                            EngDrvOutLV(0xC0F3B070, t_3B070);
                            EngDrvOutLV(0xC0F3B074, t_3B074);
                            EngDrvOutLV(0xC0F3B0DC, t_3B0DC);
                            v219_writes++;
                        }
                        else
                        {
                            v219_skips++;
                        }
                    }
                }
            }
            /* v233 — stripped path: v218 12-reg write driven by preview_h_x5
             * direct value (no % math). 38xxx + 3B0xx only; explicitly skips
             * 38934-389EC (Canon záměrně 0 v x5) and 42xxx (Canon píše
             * geometry-coherent; raw Bilal formula rozbije pipeline).
             *
             * Pair with v230 mode=ACTIVE (cam_dump.c) for IPIPE2/3 upstream
             * coherence — bilal_h_stretch slider already shared with v230.
             * v233 uses preview_h_x5 directly so menu can drive both with one
             * source of truth. */
            if (bilal_v233)
            {
                uint32_t pdm_zoom = (MEM(0x56424) >> 16) & 0xFFFF;
                if (lv_dispsize != 5 || pdm_zoom != 5)
                {
                    v233_gate_blocks++;
                }
                else
                {
                    uint32_t Hs = preview_h_x5;
                    if (Hs < 0x300 || Hs > 0x600) Hs = 0x480;   /* clamp safety */
                    uint32_t V  = preview_v_x5;
                    if (V  < 0x200 || V  > 0x400) V  = 0x300;
                    uint32_t H4s = Hs / 4;
                    v233_h_target = Hs;

                    /* 5D3-calibrated deltas from v216 empirical table:
                     *   38xxx V-part hardcoded (0x317/0x315/0x318 = Preview_V + 0x17)
                     *   3Bxxx V-part = V + 0xF (delta +9 over Bilal)
                     *   3Bxxx H-part = H + offset (constant per reg) */
                    uint32_t v_38_hi = V + 0x17;
                    uint32_t v_38_lo = V + 0x15;
                    uint32_t v_38_x  = V + 0x18;
                    uint32_t v_3B_hi = V + 0x0F;
                    uint32_t v_3B_lo = V + 0x09;
                    uint32_t v_3B0DC = V + 0x04;

                    uint32_t t_38070 = (v_38_hi << 16) | (H4s + 0xA);
                    uint32_t t_38078 = ((H4s + 0xB) << 16) | 1;
                    uint32_t t_3807C = ((H4s + 0xA) << 16);
                    uint32_t t_38080 = (v_38_lo << 16) | 2;
                    uint32_t t_38084 = ((H4s + 0xC) << 16);
                    uint32_t t_38094 = (v_38_x << 16);
                    uint32_t t_380A0 = ((H4s + 0xC) << 16);
                    uint32_t t_380A4 = ((H4s + 0xC) << 16);
                    uint32_t t_3B054 = (v_3B_hi << 16) | (Hs + 0x0F);
                    uint32_t t_3B070 = (v_3B_hi << 16) | (Hs + 0x5F);
                    uint32_t t_3B074 = (v_3B_lo << 16) | (Hs + 0x5F);
                    uint32_t t_3B0DC = (v_3B0DC << 16) | (Hs + 0x53);

                    /* 1A00C — chroma sample. 5D3 Pattern A delta: V-1 systematic.
                     * Must match 11394 H (= Hs-1) — EEKO doesn't auto-update this. */
                    uint32_t t_1A00C = ((V - 1) << 16) | (Hs - 1);

                    if (shamem_read(0xC0F38070) != t_38070 ||
                        shamem_read(0xC0F3B054) != t_3B054 ||
                        shamem_read(0xC0F3B070) != t_3B070 ||
                        shamem_read(0xC0F1A00C) != t_1A00C)
                    {
                        EngDrvOutLV(0xC0F38070, t_38070);
                        EngDrvOutLV(0xC0F38078, t_38078);
                        EngDrvOutLV(0xC0F3807C, t_3807C);
                        EngDrvOutLV(0xC0F38080, t_38080);
                        EngDrvOutLV(0xC0F38084, t_38084);
                        EngDrvOutLV(0xC0F38094, t_38094);
                        EngDrvOutLV(0xC0F380A0, t_380A0);
                        EngDrvOutLV(0xC0F380A4, t_380A4);
                        EngDrvOutLV(0xC0F3B054, t_3B054);
                        EngDrvOutLV(0xC0F3B070, t_3B070);
                        EngDrvOutLV(0xC0F3B074, t_3B074);
                        EngDrvOutLV(0xC0F3B0DC, t_3B0DC);
                        EngDrvOutLV(0xC0F1A00C, t_1A00C);
                        v233_writes++;
                    }
                    else
                    {
                        v233_skips++;
                    }
                }
            }
            /* v222 — Patch EEKO preview path table source constants.
             * 28 sites of 0x00000480 in 0x01E4DBD0..0x01E4E400 (confirmed v221).
             * Slider 100..104%: write Hs = 0x480 * pct/100 to all sites.
             * Slider 100% or toggle OFF: restore native 0x480.
             * EEKO recompute downstream coherently → IPIPE2/3 + 38xxx + 3B0xx
             * all see same source → no HW mismatch (within sensor 0x4AC ceiling).
             * NO MMIO writes here — pure RAM data patch (no ICache, no race). */
            int v222_should_active = bilal_v222 && lv_dispsize == 5
                                     && bilal_h_stretch >= 101 && bilal_h_stretch <= 104;
            if (v222_active_prev && !v222_should_active)
            {
                /* Transition active→inactive: restore native 0x480 */
                for (int i = 0; i < 28; i++)
                {
                    MEM(v222_h_sites[i]) = 0x00000480;
                }
                v222_restores++;
                v222_h_target = 0x480;
            }
            v222_active_prev = v222_should_active;

            if (v222_should_active)
            {
                int pct = bilal_h_stretch;
                uint32_t Hs = (0x00000480 * pct) / 100;
                v222_h_target = Hs;

                /* Check first site as proxy for state */
                if (MEM(v222_h_sites[0]) != Hs)
                {
                    for (int i = 0; i < 28; i++)
                    {
                        MEM(v222_h_sites[i]) = Hs;
                    }
                    v222_writes++;
                }
                else
                {
                    v222_skips++;
                }
            }
            /* v223 — Patch preview_state TRUE source (H @ 0x01E81BDC, V @ 0x01E81BE4).
             * Per memory: EEKO recomputes Preview_Control from these on mode change.
             * H slider 101..104% scales 0x480 native; V slider 101..104% scales 0x300 native.
             * Slider 100 + toggle ON = no-op. OFF = restore native and stop.
             * Pure RAM data patch (same primitive as v222 — confirmed safe). */
            int v223_h_active = bilal_v223 && lv_dispsize == 5
                                && bilal_h_stretch >= 101 && bilal_h_stretch <= 104;
            int v223_v_active = bilal_v223 && lv_dispsize == 5
                                && bilal_v_stretch >= 101 && bilal_v_stretch <= 104;
            int v223_should_active = v223_h_active || v223_v_active;

            if (v223_active_prev && !v223_should_active)
            {
                /* Transition active→inactive: restore native both axes */
                MEM(V223_H_SITE) = V223_H_NATIVE;
                MEM(V223_V_SITE) = V223_V_NATIVE;
                v223_restores++;
                v223_h_target = V223_H_NATIVE;
                v223_v_target = V223_V_NATIVE;
            }
            v223_active_prev = v223_should_active;

            if (v223_should_active)
            {
                if (v223_h_active)
                {
                    uint32_t Hs = (V223_H_NATIVE * bilal_h_stretch) / 100;
                    v223_h_target = Hs;
                    if (MEM(V223_H_SITE) != Hs)
                    {
                        MEM(V223_H_SITE) = Hs;
                        v223_h_writes++;
                    }
                    else
                    {
                        v223_skips++;
                    }
                }
                if (v223_v_active)
                {
                    uint32_t Vs = (V223_V_NATIVE * bilal_v_stretch) / 100;
                    v223_v_target = Vs;
                    if (MEM(V223_V_SITE) != Vs)
                    {
                        MEM(V223_V_SITE) = Vs;
                        v223_v_writes++;
                    }
                    else
                    {
                        v223_skips++;
                    }
                }
            }
            /* v220 — REMOVED 2026-05-10. Block disabled (always false).
             * Tried 11354/11394/11450 + EEKO shadow → freeze at slider 101%.
             * Repeated v203 pattern. HW wall on DMA SIZE registers per memory
             * SESSION_SAVE_2026_05_09_EEKO_COMPLETE.
             * Path forward = EEKO_EngDrvOut hook (1006 callers) NOT ICU side. */
            if (0)
            {
                uint32_t pdm_zoom = (MEM(0x56424) >> 16) & 0xFFFF;
                if (lv_dispsize != 5 || pdm_zoom != 5)
                {
                    v220_gate_blocks++;
                }
                else
                {
                    int pct = bilal_h_stretch;
                    if (pct < 100 || pct > 200) pct = 100;

                    uint32_t Preview_H = MEM(0x01E81C88);
                    uint32_t Preview_V = MEM(0x01E81C94);
                    if (Preview_H == 0 || Preview_V == 0)
                    {
                        v220_gate_blocks++;
                    }
                    else
                    {
                        uint32_t Hs   = (Preview_H * pct) / 100;
                        uint32_t H4s  = Hs / 4;
                        uint32_t V    = Preview_V;
                        v220_h_target = Hs;

                        /* v218 base — input + compositor (38xxx + 3B0xx) */
                        uint32_t t_38070 = (0x0317 << 16) | (H4s + 0xA);
                        uint32_t t_38078 = ((H4s + 0xB) << 16) | 1;
                        uint32_t t_3807C = ((H4s + 0xA) << 16);
                        uint32_t t_38080 = (0x0315 << 16) | 2;
                        uint32_t t_38084 = ((H4s + 0xC) << 16);
                        uint32_t t_38094 = (0x0318 << 16);
                        uint32_t t_380A0 = ((H4s + 0xC) << 16);
                        uint32_t t_380A4 = ((H4s + 0xC) << 16);
                        uint32_t t_3B054 = (0x030F << 16) | (Hs + 0xF);
                        uint32_t t_3B070 = (0x030F << 16) | (Hs + 0x5F);
                        uint32_t t_3B074 = (0x0309 << 16) | (Hs + 0x5F);
                        uint32_t t_3B0DC = (0x0304 << 16) | (Hs + 0x53);

                        /* v219 — extended 38xxx + 42xxx */
                        uint32_t t_38934 = ((V + 0x6) << 16) + H4s + 5;
                        uint32_t t_38960 = (V + 0x6) << 16;
                        uint32_t t_389A4 = ((V + 0x6) << 16) + H4s + 5;
                        uint32_t t_389B4 = ((V + 0x7) << 16) + H4s + 6;
                        uint32_t t_389D4 = ((V + 0x6) << 16) + H4s + 5;
                        uint32_t t_389E4 = ((V + 0x7) << 16) + H4s + 7;
                        uint32_t t_389EC = ((H4s + 6) << 16) + 1;
                        uint32_t t_42014 = ((V + 0x9) << 16) + H4s + 5;
                        uint32_t t_4204C = ((V + 0x9) << 16) + H4s + 5;
                        uint32_t t_42194 = H4s + 5;

                        /* NEW v220 — IPIPE2/IPIPE3 output (V high stays native) */
                        const uint32_t H_11354_n = 0x0480;
                        const uint32_t H_11394_n = 0x047F;
                        const uint32_t H_11450_n = 0x0653;
                        uint32_t H_11354 = (H_11354_n * pct) / 100;
                        uint32_t H_11394 = (H_11394_n * pct) / 100;
                        uint32_t H_11450 = (H_11450_n * pct) / 100;
                        uint32_t t_11354 = (0x023B << 16) | H_11354;
                        uint32_t t_11394 = (0x02FF << 16) | H_11394;
                        uint32_t t_11450 = (0x0437 << 16) | H_11450;

                        if (shamem_read(0xC0F38070) != t_38070 ||
                            shamem_read(0xC0F11450) != t_11450 ||
                            shamem_read(0xC0F11354) != t_11354)
                        {
                            EngDrvOutLV(0xC0F38070, t_38070);
                            EngDrvOutLV(0xC0F38078, t_38078);
                            EngDrvOutLV(0xC0F3807C, t_3807C);
                            EngDrvOutLV(0xC0F38080, t_38080);
                            EngDrvOutLV(0xC0F38084, t_38084);
                            EngDrvOutLV(0xC0F38094, t_38094);
                            EngDrvOutLV(0xC0F380A0, t_380A0);
                            EngDrvOutLV(0xC0F380A4, t_380A4);
                            EngDrvOutLV(0xC0F38934, t_38934);
                            EngDrvOutLV(0xC0F38960, t_38960);
                            EngDrvOutLV(0xC0F389A4, t_389A4);
                            EngDrvOutLV(0xC0F389B4, t_389B4);
                            EngDrvOutLV(0xC0F389D4, t_389D4);
                            EngDrvOutLV(0xC0F389E4, t_389E4);
                            EngDrvOutLV(0xC0F389EC, t_389EC);
                            EngDrvOutLV(0xC0F42014, t_42014);
                            EngDrvOutLV(0xC0F4204C, t_4204C);
                            EngDrvOutLV(0xC0F42194, t_42194);
                            EngDrvOutLV(0xC0F3B054, t_3B054);
                            EngDrvOutLV(0xC0F3B070, t_3B070);
                            EngDrvOutLV(0xC0F3B074, t_3B074);
                            EngDrvOutLV(0xC0F3B0DC, t_3B0DC);
                            /* IPIPE2/3 output — MMIO + EEKO shadow */
                            EngDrvOutLV(0xC0F11354, t_11354);
                            EngDrvOutLV(0xC0F11394, t_11394);
                            EngDrvOutLV(0xC0F11450, t_11450);
                            if (v175_shadow_base != 0)
                            {
                                MEM(v175_shadow_base + 0x11354) = t_11354;
                                MEM(v175_shadow_base + 0x11394) = t_11394;
                                MEM(v175_shadow_base + 0x11450) = t_11450;
                            }
                            v220_writes++;
                        }
                        else
                        {
                            v220_skips++;
                        }
                    }
                }
            }
            /* v212 — Uniform proportional H+V stretch test (preserves H/V ratio).
             * Native zoom5 H=0x0480, V=0x0300, ratio = 1.5.
             * Modify both H and V by same percentage = ratio stays 1.5.
             * If validator checks ratio → passes. If checks absolute values → fails. */
            if (bilal_uniform)
            {
                const uint32_t H_n = 0x0480;
                const uint32_t V_n = 0x0300;
                int pct = bilal_h_stretch;
                if (pct < 100 || pct > 200) pct = 100;
                uint32_t H = (H_n * pct) / 100;
                uint32_t V = (V_n * pct) / 100;
                /* All 4 source locations + mode_idx lock */
                MEM(0x01E81C88) = H;       /* H primary */
                MEM(0x01E81C94) = V;       /* V primary */
                MEM(0x01E81CA0) = H;       /* H secondary */
                MEM(0x01E81CA8) = V;       /* V secondary */
                MEM(0x01E81A80) = 5;       /* mode_idx lock */
                v210_writes++;
            }
            /* v208 — RAM dumper: Preview_Control + Preview state + mode-table[2]. */
            if (bilal_dump)
            {
                int i;
                /* Preview_Control 0x01E81C70..0x01E81CAC (16 words) */
                for (i = 0; i < 16; i++) v208_pc[i] = MEM(0x01E81C70 + i*4);
                /* Preview state samples - selected fields per FUN_008e3380/364a/34d2 reads */
                v208_ps[0] = MEM(0x01E81A98);   /* +0x18 */
                v208_ps[1] = MEM(0x01E81A9C);   /* +0x1C */
                v208_ps[2] = MEM(0x01E81AA4);   /* +0x24 */
                v208_ps[3] = MEM(0x01E81AC0);   /* +0x40 ushort field area */
                v208_ps[4] = MEM(0x01E81AC4);   /* +0x44 ushort field area */
                v208_ps[5] = MEM(0x01E81BD8);   /* +0x158 ushort */
                v208_ps[6] = MEM(0x01E81BF4);   /* +0x174 dim positions */
                v208_ps[7] = MEM(0x01E81BF8);   /* +0x178 */
                /* Mode-table[2] 0x01E4C2DC..0x01E4C314 (14 words = 0x38 bytes) */
                for (i = 0; i < 14; i++) v208_mt[i] = MEM(0x01E4C2DC + i*4);
                v208_dumps++;
            }
            /* v207 — 0xC0F0D014 + 0xC0F0D01C (LCD scanout? init 0x000D0270/0x000D0288).
             * Both V=0x000D=13, H=624/648. Close to LCD widths.
             * Stretch low 16 bits. */
            if (bilal_d014)
            {
                const uint32_t V_n = 0x000D;
                const uint32_t H_n_14 = 0x0270;  /* D014 native H */
                const uint32_t H_n_1C = 0x0288;  /* D01C native H */
                uint32_t H_14 = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                                ? (H_n_14 * bilal_h_stretch) / 100 : H_n_14;
                uint32_t H_1C = (bilal_h_stretch >= 100 && bilal_h_stretch <= 200)
                                ? (H_n_1C * bilal_h_stretch) / 100 : H_n_1C;
                uint32_t v_d014 = (V_n << 16) | H_14;
                uint32_t v_d01c = (V_n << 16) | H_1C;
                if (shamem_read(0xC0F0D014) != v_d014 || shamem_read(0xC0F0D01C) != v_d01c)
                {
                    EngDrvOutLV(0xC0F0D014, v_d014);
                    EngDrvOutLV(0xC0F0D01C, v_d01c);
                    MEM(v175_shadow_base + 0x0D014) = v_d014;
                    MEM(v175_shadow_base + 0x0D01C) = v_d01c;
                    v207_writes++;
                }
                else v207_skips++;
            }
            #undef WBOTH

            wrote = 1;
            if (wrote) v175_writes++;
            else       v175_skips++;
        }
        else if (eeko_override == 1
                 && stretch_zoom5
                 && !bilal_full_z5 && !bilal_g3B && !bilal_g3A
                 && !bilal_g38 && !bilal_g42 && !bilal_g1A
                 && !bilal_ipipe && !bilal_preview_h
                 && !bilal_lv_dest && !bilal_fb_8548 && !bilal_lcd_b074 && !bilal_d014
                 && !bilal_dump && !bilal_coherent_h && !bilal_lock5
                 && !bilal_uniform && !bilal_pstate_src  /* v213 mutex */
                 && lv && !RECORDING
                 && CROP_PRESET_MENU == CROP_PRESET_1x3
                 && v175_shadow_base != 0
                 && lv_dispsize == 5)
        {
            /* v196 — combo: PROP zoom5 (Canon-coordinated x5) + 3B0xx stretch.
             * In x5 mode Canon sets 3B028=0x20 (mode tag), so compositor
             * reads our stretched 3B054/070/074 (no need to touch 3B028).
             * Formula uses x5-base: Pv_5=0x0309, Ph_s_5=0x06F6 (1.5× x5 H). */
            int wrote = 0;
            const uint32_t Pv_5   = 0x0309;
            const uint32_t Ph_s_5 = 0x06F6;
            const uint32_t t_054 = ((Pv_5 + 0x06) << 16) | (Ph_s_5 + 0x07);
            const uint32_t t_070 = ((Pv_5 + 0x06) << 16) | (Ph_s_5 + 0x57);
            const uint32_t t_074 = ( Pv_5         << 16) | (Ph_s_5 + 0x57);

            if (shamem_read(0xC0F3B054) != t_054 ||
                shamem_read(0xC0F3B070) != t_070 ||
                shamem_read(0xC0F3B074) != t_074)
            {
                EngDrvOutLV(0xC0F3B054, t_054);
                EngDrvOutLV(0xC0F3B070, t_070);
                EngDrvOutLV(0xC0F3B074, t_074);
                MEM(v175_shadow_base + 0x3B054) = t_054;
                MEM(v175_shadow_base + 0x3B070) = t_070;
                MEM(v175_shadow_base + 0x3B074) = t_074;
                wrote = 1;
            }
            if (wrote) v175_writes++;
            else       v175_skips++;
        }
        else if (eeko_override)
        {
            /* PROP zoom modes (1/2) without stretch toggle — count skips */
            v175_skips++;
        }
    }

    if (CROP_PRESET_MENU == CROP_PRESET_OFF && bitdepth && !gui_menu_shown())
    {
        bitdepth = 0;
        NotifyBox(3000, "Movie tab bitdepth reset when crop rec OFF");
    }
    
    
    /* refresh canon menu iso while not recording. Caveat. Flicker but better than nothong */
    if (isoclimb && is_movie_mode())
    {
        iso();
    }
   
/* reset after coming from FPS override or serious hanging will occur */
if (CROP_PRESET_MENU == CROP_PRESET_1x3 || CROP_PRESET_MENU == CROP_PRESET_anamorph_fullres)
{
    int fpz = fps_get_current_x1000();
    
    if (fpz == 0x6b09 && CROP_PRESET_MENU == CROP_PRESET_1x3)
    {
        EngDrvOutLV(0xC0F06014, 0xa27);
    }
    
    if (fpz == 0x6b09 && CROP_PRESET_MENU == CROP_PRESET_anamorph_fullres)
    {
        EngDrvOutLV(0xC0F06014, 0x103a);
    }
}

    //NotifyBox(2000, "lens_info.raw_iso_auto 0x%x", lens_info.raw_iso_auto);
    
    /* For when in photo mode and enabled x10 zoom mode */
    if ((zoomaid && !is_movie_mode()) || (is_5D3 && !RECORDING && zoomaid))
    {
        static int last_hs_photo = 0;
        static int photo = 0;
        
        if (!get_halfshutter_pressed()) last_hs_photo = get_ms_clock();
        if (get_ms_clock() - last_hs_photo > 500 && get_halfshutter_pressed())
        {
            set_lv_zoom(10);
            photo = 1;
            while (get_halfshutter_pressed())
            {
                msleep(10);
            }
        }
        
        if (!get_halfshutter_pressed() && photo)
        {
            set_lv_zoom(1);
            photo = 0;
            return 0;
        }
        
    }
    
    static int once1 = 1;
    if (once1 && (zoomaid == 0x1 || zoomaid == 0x2) && !is_movie_mode())
    {
        once1 = 0;
        NotifyBox(4000, "Crop mode x10 halfshutter focus aid active");
    }
    /* reset this notification once back in movie mode */
    if (is_movie_mode())
    {
        once1 = 1;
    }
    
    /* We don´t want this when in photo mode I assume */
    if (!is_movie_mode() || CROP_PRESET_MENU == CROP_PRESET_OFF) return 0;

    /* ===== B969 — ŽIVÝ STAV SE MUSÍ POČÍTAT TAKY NAD `return`em =========================
     * B968 přesunul nad return přípravu tabulek a hned to zabralo: `Q5=1/3`, `rdy=1`, popis
     * `(5,4) out=1904/800 fl=1/1` — všechno sedělo už v prvním dumpu v X1.
     * Zůstala tam ale poslední půlka téhož problému: `b950_live` a `b956_pay` se počítaly POD
     * tím returnem. V běhu B968 proto vyšlo `B950 m=1 live=0` a `B956 pay=1 subs=0` —
     * **payload se ani jednou nesubstituoval** (`M02 in=480/300 rec=5 fl=c`), protože
     * v okamžiku té zprávy byl příznak zhaslý. Popis tedy sliboval 1904x800, ale EEKO nikdy
     * nedostal inV=2402.
     * Dělicí čára, které se od teď držím:
     *   NAD returnem = co se musí VĚDĚT (stav, cíle, příprava tabulek),
     *   POD returnem = co se smí DĚLAT s živým LV (armování, přechod do x5, bounce). */
    /* B976 — zrcadlení uložených hodnot do pracovních proměnných (menu píše do `*_cfg`) */
    b950_mode     = b950_mode_cfg;
    b956_menu     = b956_menu_cfg;
    b957_holes    = b957_holes_cfg;
    b983_dec      = b983_dec_cfg;
    /* B983 — oba doplňky pracují s PRAVDIVÝM vstupem 2402 řádků, takže si vynucují
     * payload variantu 1. Rozdíl mezi nimi je JEN v tom, KDO těch 2402 zmenší na 800:
     *   dec=1  HD-V jednotka (C0F11BC8) = PŘED bufferem  -> quad zůstává 1/1
     *          (1A00C/SIZE pak nese rozsah zpracování, přesně jako `C0F11B9C` u Bilala)
     *   dec=2  displejový scaler přes te2 popis          -> quad 1/3 (aby SIZE sedělo)
     *   dec=3  obojí = diagnostika (čeká se dvojí zmenšení) */
    if (b983_dec) b956_menu = 1;
    bilal_recover = bilal_recover_cfg;
    /* B985 — jedna položka přebíjí všechny ostatní (ty jsou z menu skryté) */
    /* B988 — položka řídí OBĚ cesty:
     *   1 = X1 (Bilalova 5D3 cesta): žádný x5, jen ingest 2339 + HD-V fit 2339->1274
     *   2 = x5 (dosavadní): celá sada + HD-V fit 2402->800 */
    /* B989 — exkluzivita: hrana OFF→ON u kterékoli položky vypne ostatní dvě.
     * Hlídá se hranou, ne stavem, aby uživatel nemusel nic vypínat ručně. */
    {
        /* předchozí stav se inicializuje SHODNĚ s auto-volbou, jinak by ji hranová
         * exkluzivita hned na prvním tiku vyhodnotila jako „právě zapnuto" a zhasla
         * by ostatní (což by sice nevadilo), ale hlavně by `ss`/hrany lhaly. */
        static int p1 = (B989_AUTO == 1), p2 = (B989_AUTO == 2), p3 = (B989_AUTO == 3);
        if (b989_1_cfg && !p1) { b989_2_cfg = 0; b989_3_cfg = 0; }
        if (b989_2_cfg && !p2) { b989_1_cfg = 0; b989_3_cfg = 0; }
        if (b989_3_cfg && !p3) { b989_1_cfg = 0; b989_2_cfg = 0; }
        p1 = b989_1_cfg; p2 = b989_2_cfg; p3 = b989_3_cfg;
    }
    b989_route = b989_1_cfg ? 1 : (b989_2_cfg ? 2 : (b989_3_cfg ? 3 : 0));
    b988_x1 = (b989_route == 1 || b989_route == 3);   /* obě X1 cesty chtějí Hiv raise */
    b985 = (b989_route == 2) ? 1 : 0;
    if (b985) { b950_mode = 1; b956_menu = 1; b957_holes = 1; b983_dec = b985; }
    if (b988_x1) {
        b950_mode = 0;                       /* do x5 se NEJDE */
        /* ===== B1009 — CELÁ SADA AŽ NA ŽIVÉM 1x3 READOUTU, NE JEN CH19 =============
         * B1008 jsem udělal jen na půl. Ring běhu 2026-08-23 17:31 (jen 3 vzorky, běh
         * spadl hned) to ukázal:
         *   R00 t=2445  6804=528011b (3x3)  184=525  req|app = 7000 7   ← zdravé
         *   R01 t=2648  6804=56601eb (x5)   184=525  req|app = 7000 7   ← zdravé
         *   R02 t=5599  6804=528011b (3x3)  184=525  req|app = 7001 7   ← ROZCHOD
         * Rozešlo se to při NATIVNÍM 3x3 readoutu a s `08184` na nativních 525 — tedy
         * ve chvíli, kdy náš 1x3 readout vůbec neexistoval.
         * Jenže `hivw_arm`, `d2f_src` a hlavně **`ved9_ya = 1168`** se armovaly už tehdy:
         * darkframe kanál EDMAC#9 dostal 1168 řádků, zatímco nativní 3x3 jich potřebuje
         * 1274/2339 → kanál se nedopočítá → handshake se rozejde. A jednou rozejitý
         * handshake už nic neopraví (to je poučení z B1008).
         * ⇒ Celá sada se armuje **až když je náš 1x3 readout prokazatelně živý**, ne jen
         *   CH19. Hodnotově (`C0F06804`), ne přes `lv_dispsize` — pravidlo z dneška. */
        /* ===== B1010 — ROZDĚLIT ARMOVÁNÍ PODLE TOHO, JAK PÁKA FUNGUJE ==============
         * B1009 zahradlovalo na živý readout CELOU sadu a tím rozbilo druhou půlku:
         * běh 17:35 měl sice `req|app = 70007` přes celý přechod (✅ handshake konečně
         * drží), ale `d38 seen=8 subs=0`, `38024 = 5250207` (nativních 1317) a `pcH=1152`.
         * Důvod je slepička-vejce: `C0F38024`/`C0F08184` se commitují BĚHEM přechodu,
         * tedy dřív, než je readout „živý" — takže hradlo na readout je nikdy nepustí.
         *
         * Rozdíl mezi pákami je v tom, jestli se umí identifikovat samy:
         *   `hivw_arm` a `d2f_src`  = HODNOTOVĚ MATCHOVANÉ substituce. Vystřelí jen když
         *       registr nese přesně tvar 1x3 fáze ⇒ jsou samoidentifikující a smí být
         *       armované předem. V nativním 3x3 se prostě netrefí a nic neudělají.
         *   `ved9_ya` a `dev_dec_arm` = PŘÍMÉ hodnoty bez value-matche. Ty v nativní fázi
         *       aktivně škodí (běh 17:31: darkframe dostal 1168 řádků při 3x3 → handshake
         *       se rozešel). ⇒ jen tyhle se hradlují na živý readout. */
        if (CROP_PRESET_MENU == CROP_PRESET_1x3 && is_movie_mode() && !RECORDING) {
            /* ===== B1011 — ARMOVÁNÍ JAKO STAVOVÝ AUTOMAT, NE PODMÍNKA NA TIK ========
             * Posledních pět kol jsem se přehazoval mezi dvěma chybami:
             *   · hradlo na živý readout ZAPNUTÉ  → `dda=0`, `184 subs=0`, `c13 subs=0`
             *     (běh 17:40) — půlka sady se nikdy nearmovala
             *   · hradlo VYPNUTÉ → páky jedou i v nativní fázi a rozbije se handshake
             *     (běh 17:31, `req|app` se rozešlo při 3x3)
             * Obojí je důsledek toho, že armování je PODMÍNKA VYHODNOCOVANÁ KAŽDÝ TIK.
             * Taková podmínka je vždycky buď o chvilku dřív, nebo o chvilku pozdě, protože
             * readout se přepíná uprostřed rekonfigurace.
             *
             * Armování musí být UDÁLOST, ne predikát: počkej, až je readout náš a chvíli
             * STABILNÍ, pak zapni přímé páky NARÁZ a nech je zapnuté (dokud readout nezmizí).
             * Hodnotově matchované substituce (`hivw_arm`, `d2f_src`) běží pořád — ty se
             * v nativní fázi netrefí (B1010).
             * `B1011 ph=` v BBOXu říká, ve které fázi jsme, ať se to nedá zase přehlédnout. */
            static int arm_ph = 0, arm_stab = 0;
            int rdy_now = (shamem_read(0xC0F06804) == 0x0962011Bu);
            if (!rdy_now) { arm_stab = 0; arm_ph = 0; }
            else if (arm_ph == 0) { if (++arm_stab >= 5) arm_ph = 1; }
            b1011_ph = arm_ph; b1011_stab = arm_stab;
            int rdy = arm_ph;                 /* přímé páky až ve fázi 1 */
            hivw_arm = 4;                    /* C0F08184 1317 -> 2339 (X1 větev) */
            d2f_src  = 2;                    /* C0F38024 hi16 1317 -> 2339           */
            /* ===== B1007 — EDMAC#9 TAKY MUSÍ ŘÍKAT 1169 =============================
             * Běh 2026-08-23 17:23 je první, kde je VŠECHNO koherentní na 1169:
             *   08184=491 · 38024=4910207 · Preview_V=1169 (38070/80/94) · g144=491
             *   g164=491 · pcV=1169 · te2v=1169 · CWIN V188=1169 · EQUAD outV=1169
             * a přesto freeze. Jediné číslo v celém logu, které zůstalo staré:
             *   `DVLP: … ed9s=4/4 arm=1 **ya=2338**`
             * EDMAC#9 je darkframe kanál pro LiveView (Bilal: „AFAIK EDMAC#9 is used for
             * darkframe subtraction for LiveView"). Čeká tedy 2339 řádků, kdežto develop
             * jich s decimujícím CH19 vyrobí 1169 → kanál se nikdy nedopočítá → job
             * nedoběhne → `TakeSemaphore(hAbortSem)` vyprší.
             * (Assert `ff5112a4` je jen epilog funkce, která job RUŠÍ a čeká na potvrzení,
             *  tedy následek. Skutečné hladovění je tady.)
             * Platí táž zásada jako na všechno ostatní dnes: **všechny stupně musí říkat
             * totéž číslo.** Pro trasu 3 je to 1169 ⇒ `ya = 1168`. */
            ved9_ya  = (b989_route == 3) ? 1168 : 2338;   /* EDMAC#9 ya = out_V - 1 */
            ved9_arm = rdy;                  /* B1010: přímá hodnota → až na živém readoutu */
            /* volba 3: navíc koherentní CH19 2:1 + C0F13068 count (B84 sada).
             * ⚠️ B62 protokol: „NEVER toggle mid-stable" — přepnutí za běhu LV znamená,
             * že se napatchuje jen CH19 a `C0F13068` zůstane starý → desync → Err70
             * (přesně tak spadl B59 i B61). Proto se hodnota LATCHUJE, dokud LV neběží,
             * a za běhu se s ní nehne; uplatní se až při dalším vstupu do LV, kdy
             * reconfigure aplikuje count i CH19 atomicky. */
            /* B992 — LATCH ZRUŠEN. Použil jsem `if (!lv)`, jenže **tahle CBR se volá jen
             * za běhu LV** (doloženo v B962: „větev `if (!lv)` nikdy nepřišla na řadu"),
             * takže se `dd_latched` nikdy neaktualizoval a `dev_dec_arm` zůstalo 0 —
             * běh 16:14 to ukázal jako `dda=0` v X1. Armoval jsem tedy něco, co nebylo
             * armované, a tři čtvrtiny toho běhu měřily nearmovaný stav.
             * Ochrana proti „toggle mid-stable" (B62) není potřeba tady: CH19 i počet
             * `C0F13068` jdou přes HODNOTOVĚ MATCHOVANÉ hooky, které stejně vystřelí až
             * při rekonfiguraci — stejně jako `hivw_arm` a `d2f_src` o dva řádky výš. */
            /* ===== B1008 — CH19 SE SMÍ ARMOVAT AŽ NA HOTOVÉM 1x3 READOUTU ==========
             * Černá skříňka běhu 2026-08-23 17:28 dala přesný okamžik rozchodu:
             *   R24 t=10251  6804=528011b (3x3)  08184=525  req|app = 70007   ← zdravé
             *   R25 t=11090  6804=962011b (náš)  08184=525  req|app = 7001**7** ← ROZCHOD
             *   R26 t=11286  6804=962011b       08184=491  …            70017
             * `req|app` se rozešlo přesně v tiku, kdy se přepnul READOUT — a to ještě
             * PŘED tím, než dosedlo cokoli z naší sady (`08184` je v R25 pořád 525,
             * `g164` pořád 4fa). Handshake se tedy rozbil UŽ PŘI PŘECHODU a žádná pozdější
             * koherence ho neopraví — proto bylo dneska všechno na 1169 a stejně freeze.
             * Příčina: auto-arm z načtení modulu nastavil `dev_dec_arm = 3` hned, takže
             * CH19 decimoval **už během 3x3 fáze a přes celý přechod**, kdy okno i počet
             * byly ještě nativní. Pipeline se rozešla dřív, než jsme začali skládat sadu.
             * ⇒ CH19 se armuje až tehdy, když je NÁŠ 1x3 readout prokazatelně živý.
             * (Hodnotově, ne přes `lv_dispsize` — dnešní pravidlo.) */
            dev_dec_arm = (b989_route == 3 && rdy) ? 3 : 0;   /* B1010 */
        }
    } else if (!b985) {
        if (hivw_arm == 4 && d2f_src == 2) {
            hivw_arm = 0; d2f_src = 0; ved9_arm = 0; dev_dec_arm = 0;
        }
    }

    /* B975 — SADA SE SMÍ ZAPNOUT JEN MIMO LV. User (2026-08-22): „hned po přepnutí položky
     * kaleidoskop a hned Err70, nešel jsem ani do LV". To je regrese po B970: armování je od
     * něj nad returnem, takže se rozjede i s otevřeným ML menu — a tehdy běží LV v X1, kdežto
     * readout/payload/te2 míří na x5. Nesourodý stav nad živým obrazem = kaleidoskop.
     * Přitom celé B970 bylo o tom, aby byla sada živá VČAS. Obojí jde splnit najednou:
     * armovat, dokud LV NEBĚŽÍ (tam se CBR díky přesunu nad return konečně dostane), a přepnutí
     * položky za běhu prostě nechat čekat na další vstup do LV.
     *   `b950_prearmed` = sada byla připravena mimo LV
     *   `b950_live`     = smíme jednat (jen s předem připravenou sadou)
     *   `b950_pend=1`   = user si to přepnul za běhu, čeká se na nový vstup do LV (v BBOXu) */
    static int b950_prearmed = 0;
    {
        /* B978 — DETEKCE SEZENÍ NAHRAZENA JEDNORÁZOVOU HRANOU. Běh B977: `ss=579` —
         * podmínka se spouštěla pořád dokola, takže se sada zapnula hned po načtení modulu,
         * dřív než se user vůbec dostal do menu. Obě dosavadní heuristiky (`!lv` i mezera mezi
         * tiky) se ukázaly jako nespolehlivé a nemá smysl zkoušet třetí — **spolehlivý signál
         * je jen skutečná akce uživatele.**
         * Proto: `b950_mode` se ZÁMĚRNĚ NEUKLÁDÁ (po startu je vždy OFF), takže jediné, co sadu
         * zapne, je hrana OFF→ON. A zapne se až v okamžiku, kdy je zavřené ML menu — tedy když
         * user skončil s nastavováním. Jeden test = jedno sepnutí, `ss` to spočítá (má být 1).
         * Podřízené volby (varianta, díry, recover) uložené ZŮSTÁVAJÍ. */
        /* B979 — hranu je potřeba ZAPAMATOVAT, ne ji rovnou zahodit. V B978 vyšlo `ss=0`:
         * user položku zapíná LOGICKY v otevřeném menu, jenže podmínka chtěla hranu A zavřené
         * menu SOUČASNĚ. Na tiku se zapnutím bylo menu ještě otevřené → nesplněno, a hned nato
         * `b950_mode_prev = 1` tu hranu spolklo. Podmínka tedy nemohla nastat nikdy.
         * Správně: hranu si schovat (`b950_edge`) a spotřebovat ji AŽ ve chvíli, kdy se menu
         * zavře. Uživatel tak dělá přesně to, co je přirozené — zapne, zavře menu, jde do LV. */
        static int b950_mode_prev = 0;
        static int b950_edge = 0;
        int want = (b950_mode && CROP_PRESET_MENU == CROP_PRESET_1x3 && is_movie_mode());
        if (!b950_mode) { b950_edge = 0; b950_prearmed = 0; }
        else if (!b950_mode_prev) b950_edge = 1;          /* zapnuto → čeká na zavření menu */
        if (b950_edge && !gui_menu_shown() && want) { b950_prearmed = 1; b950_edge = 0; b950_ss++; }
        if (!want) b950_prearmed = 0;
        b950_mode_prev = b950_mode;
        b950_live = (want && b950_prearmed);
        b950_pend = (want && !b950_prearmed);
    }
    b956_pay  = b950_live ? b956_menu : 0;
    if (!b950_live) { b986_entered = 0; b986_ret = 0; }
    else if (lv && lv_dispsize == 5) b986_entered = 1;

    /* ===== B984 — REKONFIGURACE AŽ PO NAŠÍ ZPRÁVĚ (gap C3 z REFERENCE_bilal_gap_stav) ===
     * Běh B983 to ukázal na milisekundy přesně:
     *     S01 t=116904   přepnutí cesty do x5   (EEKO se konfiguruje)
     *     M04 t=117505   naše substituovaná zpráva  <- o 600 ms POZDĚ
     * Následek je v blackboxu vidět jako tři různé geometrie naráz:
     *     g15c/g164 = 770/962 (1904x2402)   <- náš payload v g_config JE
     *     11394/1a00c = 4f9076f             <- SIZE
     *     pcOUT = 4800300 (1152x768)        <- PreviewCtrl, tedy NATIVNÍ x5
     * A `PreviewCtrl` (0x01E81C70 +0x30/+0x38) je přitom to, z čeho `fn15178` SIZE počítá
     * (viz blok B872 v cam_dump.c). Náš payload tedy dorazil, ale nikdo ho už nepřepočítal.
     * Testovací postup „nejdřív ručně do x5, teprve pak zapnout sadu" to bohužel
     * GARANTUJE: v okamžiku armování už x5 dávno běží.
     *
     * Řešení = jeden prověřený re-bounce. B863: „EEKO ČTE g_config seed přes bounce
     * reconfigure"; B867: plain re-bounce; vozidlo = `b941_reinit_req`, které jede pod
     * `gui_uilock` přes `prop_request_change_wait(PROP_LV_DISPSIZE)` (B944).
     *
     * KLÍČOVÁNO HODNOTOU, ne stavem (zákon ze `STAV_AKTUALNI`):
     *     „naše zpráva dosedla"  = g_config[+0x15c] == 1904
     *     „ale nepřepočítalo se" = PreviewCtrl[+0x30] != 1904
     * Jakmile přepočet proběhne, podmínka zhasne sama. Tvrdý strop 2 pokusy, protože
     * bounce za běhu LV je podle B948 nebezpečný a nesmí z toho vzniknout smyčka. */
    {
        /* ===== B993 — TÝŽ RE-BOUNCE I PRO TRASU 3 (běh 2026-08-23 16:19) ==============
         * Ten běh poprvé srovnal CELOU vstupní stranu:
         *     dda=3 · 08184=923 (2339) · c13s=16/5 · c13v=491077f (počet 1169)
         *     g44/g144/g164 = 0x491 (mirror z B747 se odemkl) · CWIN V188=1169
         * a přesto freeze + ~2 s růžovo-zelené horizontální blikání. Zbytek logu říká proč:
         *     pcV = 1274      (PreviewCtrl +0x38)
         *     11394/1a00c = 4f9076f  (1904x1274)
         * `fn15178` počítá `PreviewCtrl[0xe] = quad x g_config[+0x164]`, a quad je u trasy 3
         * nedotčený (1/1) ⇒ při `g164 = 1169` MÁ vyjít 1169. Vyšlo 1274, tedy **nikdo to
         * nepřepočítal** — přesně stav, na který je B984 re-bounce (B863: EEKO čte g_config
         * přes bounce reconfigure). Ten byl ale hradlovaný na `b950_live`, což trasa 3 nemá.
         * Růžovo-zelené vodorovné blikání je klasický důsledek: buffer se zapisuje po 1169
         * řádcích a čte po 1274, takže se fáze chrominance posouvá řádek po řádku.
         *
         * Klíčováno HODNOTOU z obou stran a bez jediné konstanty: u trasy 3 je quad 1/1,
         * takže `PreviewCtrl[+0x38]` se MUSÍ rovnat `g_config[+0x164]`. Když se nerovnají,
         * přepočet neproběhl. Strop 2 pokusy (B948: bounce za běhu = riziko). */
        static int b984_tries = 0;
        /* ⛔ B994 — RE-BOUNCE PRO TRASU 3 VYPNUT. Běh 16:23: `b984req=2` (sepnul dvakrát)
         * a `pcV` přesto zůstalo 1274 — navíc rekonfigurace vrátila `g144` z 0x491 zpět
         * na 0x4fa, tedy bounce náš per-job mirror SHODIL. Pro x5 trasu je bounce správně
         * (tam náš payload na té rekonfiguraci veze), pro trasu 3 ne. `PreviewCtrl` se
         * proto od B994 píše v témž per-job průchodu jako počet a CH19 (doktrína B747). */
        if (0 && b989_route == 3 && lv && lv_dispsize == 1 && b984_tries < 2
            && MEM(0x01E81A80 + 0x164) > 64 && MEM(0x01E81A80 + 0x164) < 2500
            && MEM(0x01E81C70 + 0x38) != MEM(0x01E81A80 + 0x164)
            && !lv_path_transition_busy() && !gui_menu_shown()) {
            b984_tries++; b984_req++; b941_reinit_req = 1;
        }
        if (!b950_live && b989_route != 3) { b984_tries = 0; b984_req = 0; }
        else if (!b950_live) { /* trasa 3 si počítadlo drží */ }
        else if (lv && lv_dispsize == 5 && b950_armed && b984_tries < 2
                 && MEM(0x01E81A80 + 0x15c) == 1904
                 /* B989 — OPRAVA: klíčovalo se na PreviewCtrl H (+0x30), jenže ta je 1904
                  * i ve stavu 1904x1274, takže interlock považoval přepočet za hotový a
                  * nikdy nesepnul (běh 2026-08-23 var. 2: `pcOUT=77004fa`, `req/app=13/07`,
                  * kaleidoskop, Err70). Rozhoduje V (+0x38): ta musí opustit 1274. */
                 && MEM(0x01E81C70 + 0x38) == 1274
                 && !lv_path_transition_busy()
                 && !gui_menu_shown()) {
            b984_tries++;
            b984_req++;
            b941_reinit_req = 1;
        }
    }


    /* ===== B968 — PŘÍPRAVA TABULEK MUSÍ BÝT NAD `return`em NÍŽ ==========================
     * KOŘENOVÁ PŘÍČINA celého dnešního kolotoče kolem „časování" (B958→B967). O pár řádků
     * níž je v téhle CBR:
     *     if (!lv || menu_shown || RECORDING_RAW) return CBR_RET_CONTINUE;
     * a blok pro zápis do EEKO tabulek seděl POD ním. Takže:
     *   - „bezpečné okno = LV neběží" bylo NEDOSAŽITELNÉ (CBR se dřív vrátila),
     *   - a když je otevřené ML menu (tedy přesně když si user položku přepíná), taky ne.
     * Zbývalo jediné okno: živé LV v X1 s zavřeným menu — a to B950 hned zavírá přechodem
     * do x5. Odtud všechny ty „want=0 / rdy=0 / done=3" v B958, B961..B967: nešlo o pořadí
     * ani o hradla, ale o to, že se ten kód ve správnou chvíli VŮBEC NEVOLAL.
     * Proto je příprava tabulek teď NAD tím returnem: běží i mimo LV a i s otevřeným menu,
     * tedy dávno předtím, než se cokoli rozjede. (Sám zápis je ošetřený vlastním oknem
     * uvnitř bloku — v x5 se do tabulky nesahá.)
     * Přechod do x5 zůstává POD returnem, takže se z menu nespustí. */
    /* ===== B963 — te2 popis MUSÍ SEDĚT NA TU ENTRY, KTEROU SELEKTOR OPRAVDU BERE =========
     * Běh B962 (2026-08-22) byl první, kde sada opravdu naskočila od startu LV:
     *   B950 live=1 armed=1 x5arm=3 | pay=1 subs=1
     *   M04 t=106669 in=480/300 rec=5 fl=1c -> 770/962   <-- konečně SPRÁVNÁ zpráva (rec=5)
     *   DVLP 08184=961 (2401)                            <-- Bilalovo zvednutí drží
     *   ustálený stav: 6804=962011b, g15c/g164=770/962, pcOUT=1904x2402  <-- celý upstream OK
     * Nesedí jen dvě věci — a obě jsou tahle tabulka:
     *   TE2SEL sel=dbd4 mi=5/0 selOut=1152/768   <-- selektor sedí na (5,0), NE na (5,4)
     *   11394/1a00c = 4f9076f (1904x1274)        <-- SIZE nedojela na 2402, job se zasekl
     *                                                (req|app 07 vs 17)
     * Dva závěry, oba čistě z dat:
     *  1) `mi2` se v x5 chová různě (v běhu B960 to bylo 5/4, tady 5/0), takže spoléhat na
     *     jednu entry je sázka. Popis se proto píše do OBOU — (5,0) i (5,4). Přesně tohle
     *     dělalo i B904 („(5,0) a (5,4) <- (1,4)").
     *  2) Obsah nemá viset na druhé položce v menu: když payload tvrdí 1904x2402, deskriptor
     *     to MUSÍ tvrdit taky. Proto se varianta odvozuje od `b956_menu`, ne z ruky.
     * Bezpečné okno: LV neběží (tabulku tehdy nikdo nečte) nebo jsme v X1 mimo majory 5/6.
     * `b957_skip`: 1=vypnuto 2=preset!=1x3 8=ds!=1 16=mi1 je 5/6 32=prepina se cesta 64=uz sedi
     */
    b957_prepare();   /* B985 — obsah viz funkce nad crop_rec_polling_cbr */

    /* also check at startup */
    static int lv_dirty = 1;
    
    
    int menu_shown = gui_menu_shown();
    if (lv && menu_shown)
    {
        lv_dirty = 1;
    }
    

    /* ===== B970 — ARMOVÁNÍ TAKY NAD `return` ===========================================
     * Běh B969 poprvé dotáhl celý výpočet: `M02 rec=5 -> 770/962`, `Q5=1/3`, a EEKO spočítal
     * **`EQUAD outH=1904 outV=800`** — přesně cílová geometrie. Přesto Err70, a kruh ukázal
     * proč:
     *   R00..R56 (t=59,9→72,8 s): `pay=1` (stav se počítá nad returnem, žije), ale
     *                             `x5arm=0 hivw=0 e24=0` — armování se ANI JEDNOU nespustilo
     *   R57      (t=73,0 s):      `6804=56601eb` = NATIVNÍ x5 readout, `mi=5/0`,
     *                             `pcOUT=1904x800`, `req/app=17/07` (zaseknuto)
     *   R58      (t=73,2 s):      teprve teď `x5arm=3 hivw=7 e24=3` — o tik pozdě
     * Těch 13 s s `pay=1` a `x5arm=0` znamená, že CBR celou tu dobu končila na tom returnu
     * (běželo LV s otevřeným ML menu). Jakmile se menu zavřelo, přechod do x5 proběhl dřív,
     * než se stihlo poprvé armovat → x5 naběhlo s NATIVNÍM readoutem místo našeho 1x3.
     * Armování je přitom jen nastavení proměnných pro engio hooky (ty běží z Canonovy cesty,
     * ne odsud), takže patří NAD return — ke stavu, ne k akcím. Přechod do x5 zůstává dole. */
    /* ===== B950 — armování Bilalovy FOV sady (viz block comment u b950_mode) ==========
     * Běží KAŽDÝ TIK a bez `lv_dispsize` podmínky: sada musí být živá dřív, než přijde
     * první x5 reconfigure (to byla chyba B920). Přechod do x5 obstará B833 keeper hned
     * pod tímhle blokem, protože reaguje na `x5_1x3_arm`. */
    {
        static int b950_prev = 0;
        /* ===== B961 — SADA SE ZAPÍNÁ JEN NA STARTU LV, nikdy za běhu =====================
         * Černá skříňka B960 ukázala třetí (a asi nejdůležitější) věc: prvních 66 s záznamu má
         * `b950_mode = 0` (army 0, `pay` 0, LV normálně běží v X1 s 1x3 readoutem), a teprve
         * pak naskočí všechno naráz — arm, `pay`, přechod do x5 — tedy **uprostřed živého LV**.
         * A hned nato je Err70. To sedí na dávno známou lekci B948: měnit tuhle geometrii za
         * běhu LV = kaleidoskop/freeze; Canon celou cestu commituje při STARTU LV.
         * Proto se přání z menu latchuje do `b950_live` jen tehdy, když LV neběží. Když si user
         * položku přepne za běhu, nestane se NIC až do dalšího vstupu do LV — a `b950_pend`
         * v BBOXu to řekne nahlas, místo aby se to tiše rozjelo v nejhorší možný okamžik. */
        {
            /* B962 — latch se v B961 NECHYTIL: `B950 m=1 live=0 pend=1` po celých 173 s.
             * Důvod je v tom, KDE ten kód sedí: `crop_rec_polling_cbr` se volá jen za běhu LV,
             * takže větev `if (!lv)` nikdy nepřišla na řadu a `lv_prev` bylo po úplně prvním
             * tiku už 1 — hrana vstupu do LV tedy taky nikdy nenastala. Sama proměnná `lv`
             * je uvnitř CBR k rozpoznání nového sezení k ničemu.
             * Spolehlivý signál je naopak MEZERA MEZI TIKY: když se CBR volá jen v LV, pak
             * pauza delší než ~1,5 s znamená, že LV mezitím neběželo = začíná nové sezení.
             * (A kdyby se CBR přece jen volal i mimo LV, druhá větev to podchytí.) */
            /* B965 — latch podle mezery mezi tiky ZRUŠEN. V běhu B964 se ukázalo, proč byl
             * špatně: tahle CBR se volá jen za běhu LV, takže pauza vznikne i tím, že se
             * otevře ML menu — a přesně tam si user položku přepíná. Latch se tedy „obnovil"
             * uprostřed sezení a choval se hůř než žádný. Heuristika na čas byla od začátku
             * náhradní řešení; skutečnou pojistkou je INTERLOCK níž (do x5 se nesmí, dokud
             * popis nesedí), takže tady stačí prostý stav z menu. */
            /* B969 — výpočet přesunut NAD return (viz blok tam). */

        }
        /* B958 — `b956_pay` se počítá TADY, mimo `b950_ok`. V B957 běhu vyšlo `B4RING` se
         * čtyřmi zásahy, ale substituce jen u posledního: `b950_ok` chce `lv`, a to během
         * přepínání cesty na chvíli spadne → příznak zhasl přesně v okamžiku, kdy EEKO dostával
         * první tři zprávy. Stačí ho vázat na režim a preset, ne na živé LV. */
        /* B969 — b956_pay se počítá NAD returnem. */
        /* B970 — `lv` z podmínky pryč: armování je jen NASTAVENÍ PROMĚNNÝCH, které konzumují
         * engio hooky (ty běží z Canonovy cesty, ne z téhle CBR). Když je hodnota živá dřív,
         * než LV vůbec začne, nemůže ji minout žádný batch. */
        /* B975 — a samotné armování jen mimo LV nebo už v x5; v živém X1 se nesahá na nic. */
        /* B977 — omezení „jen mimo LV / v x5" padá: `b950_live` už samo znamená „sada byla
         * potvrzena na začátku tohohle LV sezení", takže armovat v X1 na jeho startu je
         * v pořádku (to bylo od začátku smyslem B950). Uprostřed sezení se `live` nerozsvítí. */
        int b950_ok = (b950_live && !RECORDING
                       && CROP_PRESET_MENU == CROP_PRESET_1x3);
        if (b950_mode) {
            /* samostatnost — žádný starý master nesmí přebít naše hodnoty (B946 lekce:
             * cizí `hivw_arm=5` zapsal 1600 a měřili jsme něco jiného, než jsme mysleli) */
            fullset_arm = 0; b882_arm = 0; afull_arm = 0; b945_on = 0; b947_mode = 0;
            for (int k = 1; k <= 13; k++) b927_on[k] = 0;
            anamorf_sw_clean = anamorf_sw_readout = anamorf_sw_diag = 0;
        }
        if (b950_ok) {
            e24_arm    = 3;                                     /* 1) make-room PRVNÍ    */
            hivw_arm   = 7;                                     /* 2) C0F08184, x5 okno  */
            ved9_ya    = (int)((BILAL_RAW_V - 1) + (uint32_t)bilal_recover);
            ved9_arm   = 1;                                     /* 3) EDMAC#9 ya         */
            x5_1x3_arm = 3; x5_cmos_variant = 12;               /* 4) verbatim readout   */
            b950_armed = 1;
        } else if (b950_prev && !b950_mode) {
            e24_arm = 0; hivw_arm = 0; ved9_arm = 0;
            x5_1x3_arm = 0; x5_cmos_variant = 0;
            b950_armed = 0;
            /* B957 — návrat: díry jsou nativně nulové, takže restore = vynulovat.
             * Zase JEN v X1 (v x5 by to EEKO četlo pod rukama, B903). */
            if (b957_done && lv_dispsize == 1) {
                const uint32_t HOLE[3] = { 0x01E4DAEC, 0x01E4DF74, 0x01E4E3FC };
                for (int e = 0; e < 3; e++)
                    for (int i = 0; i < 0xE8; i += 4) MEM(HOLE[e] + i) = 0;
                b957_done = 0;
            }
        }
        b950_prev = b950_mode;
    }

    if (!lv || menu_shown || RECORDING_RAW)
    {
        /* outside LV: no need to do anything */
        /* don't change while browsing the menu, but shortly after closing it */
        /* don't change while recording raw, but after recording stops
         * (H.264 should tolerate this pretty well, except maybe 50D) */
        return CBR_RET_CONTINUE;
    }
    
    int bounced_here = 0;   /* B777: don't reconfigure twice in one tick */
    /* B942 — žádost o reinit se NESMÍ zahodit, když je zrovna transition busy: příznak se maže
     * až ve chvíli, kdy bounce opravdu proběhl (jinak by uživatel zase musel klikat ručně). */
    int b941_forced = b941_reinit_req;
    if (b952_nobounce) { b941_forced = 0; b941_reinit_req = 0; }   /* B952 — A/B test */
    if (lv_dirty || b941_forced)
    {
        /* do we need to refresh LiveView? */
        if ((crop_rec_needs_lv_refresh() || b941_forced) && !b952_nobounce)
        {
            /* let's check this once again, just in case */
            /* (possible race condition that would result in unnecessary refresh) */
            msleep(500);
            for (int _w = 0; _w < 40 && lv_path_transition_busy(); _w++) msleep(50);  /* B943 */
            if ((crop_rec_needs_lv_refresh() || b941_forced) && !lv_path_transition_busy())
            {
                info_led_on();
                gui_uilock(UILOCK_EVERYTHING);
                /* B944 — user: „proč nepoužiješ nativní funkci pro lv_reinit?" Odpověď má dvě
                 * části. `PauseLiveView()/ResumeLiveView()` je na 5D3 **doložená slepá ulička**
                 * (B837, 2026-08-16): Resume selhaný uprostřed přechodu nechá LV pozastavené a
                 * kamera skončí v přehrávání bez cesty zpět (`lv=0`, stale `ds=5`, `req=07/17`).
                 * ALE nativní cesta v tomhle souboru existuje a je prověřená (B860b/B906 engage):
                 * `prop_request_change_wait(PROP_LV_DISPSIZE, …, 1000)` + `wait_lv_frames(2)`,
                 * tedy property request, který si sám počká na potvrzení. Já se místo toho
                 * napojil na starší `set_zoom()` a dopsal si vlastní polling = horší verze
                 * něčeho, co už tu bylo. Nahrazeno prověřeným vzorem. */
                /* ===== B1072 — BOUNCE BEZ x5 (user 2026-08-24) ==========================
                 * ~25 kamerovych kol 2026-08-24: vnitrne se opravilo hodne (Err70 pryc,
                 * `bad=0`, kompozitorove okno `3b054=4960777`, CH19 decimace 14/14),
                 * ale VIDITELNE nic — a rozptyl mezi behy je obrovsky:
                 * `bad` = 0/1/3/5/9, CH19 `seen` = 0/2/7/14, dump jednou v X1 jednou v x5.
                 * ⇒ Nekonverguje to, protoze kazdy build se testuje proti JINEMU stavu.
                 * Zdroj rozptylu = **x5 noha tohoto bounce**. Po ni zustavaji x5 hodnoty
                 * v SIZE / work[6] / te2 dbd4 / g184 / 3b054 a cely den je dorovnavame.
                 * A klicove: **scaler, kvuli kteremu Bilal na DIGIC5 do x5 chodi, je u nas
                 * v bypassu i v nativnim FUNGUJICIM X1** (`NAT 11ac8=80000000 11acc=0`,
                 * zmereno B1061) ⇒ x5 nepotrebujeme k nicemu.
                 * Test: u trasy 3 bounce PRESKOCIT uplne. Kdyz se sada aplikuje i tak,
                 * odpada cela trida problemu (poradi, x5 zbytky, rozptyl). Kdyz ne,
                 * dozvime se, ze rekonfigurace je na bounce zavisla — taky odpoved. */
                int old_zoom = lv_dispsize;
                int _zb = (old_zoom == 1) ? 5 : 1;
                /* B1073 — bounce ZPET zapnuty: bez nej neprijde ANI JEDNA zprava
                 * (`B1027 n=0`) a nic se neaplikuje. Bounce je jedina cesta, jak nasi
                 * geometrii do EEKO dostat. Viz B1072 nize. */
                if (0 && b989_route == 3 && old_zoom == 1) {
                    b1072_skipped++;
                    gui_uilock(UILOCK_NONE);
                    info_led_off();
                    b941_reinit_req = 0;
                    goto b1072_no_bounce;
                }
                extern int wait_lv_frames(int num_frames);
                b1032_bnc = 1; b1032_cnt++;   /* B1032 — od teď jsou zprávy naše */
                prop_request_change_wait(PROP_LV_DISPSIZE, &_zb, 4, 1000);
                wait_lv_frames(2);
                /* ===== B985 — TABULKY SE ZAPÍŠOU PRÁVĚ TADY =============================
                 * Zápis do LESRSZ/quad smí jen v X1 (`b957_skip` bit 8 = `ds != 1`). Když
                 * user jde do x5 ručně a teprve pak sadu zapne, okno se nikdy neotevře —
                 * běh 2026-08-23 10:43 skončil s `B957 skip=38 rdy=0 (5,4)out=1152/768`.
                 * Uvnitř bounce jsme pod `gui_uilock` prokazatelně na X1 a cesta je
                 * ustálená (`wait_lv_frames(2)`), takže tohle je to spolehlivé okno.
                 * Uživatel tím pádem nemusí choreografovat vůbec nic. */
                if (_zb == 1) b957_prepare();
                prop_request_change_wait(PROP_LV_DISPSIZE, &old_zoom, 4, 1000);
                wait_lv_frames(2);
                b1032_bnc = 0;                /* B1032 — konec našeho okna */
                gui_uilock(UILOCK_NONE);
                info_led_off();
                bounced_here = 1;
                b941_reinit_req = 0;      /* B942: až teď je žádost splněná */
b1072_no_bounce: ;
            }
        }
        else b941_reinit_req = 0;         /* refresh nebyl potřeba */
        lv_dirty = 0;
    }



    /* B833 — Bilal-style x5 keeper (moved here from crop_rec_needs_lv_refresh(), where B831
     * re-issued the zoom prop on every predicate evaluation). Bilal DIGIC5 branch does exactly
     * `if (lv_dispsize == 1) set_zoom(5);` while idle in movie mode — fires ONLY when LV
     * dropped back to x1, so once we're in x5 it costs nothing. CBR already guaranteed:
     * in LV, menu closed, not recording raw. */
    /* B950 — user 2026-08-21: „v 3.3K to switchne mód samo bez probliknutí, u nás se na
     * vteřinku ukáže nastavení stylizace obrazu". Sedí to na kód: tenhle keeper volá
     * `set_lv_zoom(5)` rovnou, kdežto 3.3K/CENTER_Z blok níž nejdřív POD `gui_uilock`
     * předehřeje cestu (`set_zoom(5); set_zoom(1);`) a teprve pak pustí finální
     * `set_lv_zoom(5)`. Pod zámkem není z toho přepínání nic vidět. B950 proto tenhle
     * keeper NEPOUŽÍVÁ a jde toutéž cestou jako 3.3K (jeden prověřený kód, ne dvě verze). */
    if ((CROP_PRESET_MENU == CROP_PRESET_CENTER_Z || CROP_PRESET_MENU == CROP_PRESET_33K
         /* B972 — potlačení tohohle keeperu zpátky na `b950_mode` (stav z menu), ne na
          * odvozené `b950_live`. Tenhle blok volá `set_lv_zoom(5)` NAHOLO, tedy bez předehřátí
          * pod `gui_uilock`, a proto při něm problikne Canonovo nastavení stylu obrazu — user to
          * hlásil už u B833 a chtěl to řešit jako 3.3K. V B962 jsem tu podmínku přepsal na
          * `b950_live`, jenže to je odvozený příznak, který může být na pár tiků 0 i když je
          * položka zapnutá (počítá se jinde, závisí na `is_movie_mode()`), a v takovém tiku
          * keeper vystřelí. `b950_mode` je hodnota z menu — stabilní, nemůže zablikat.
          * Přechod do x5 tak zůstává výhradně na 3.3K cestě (předehřátí pod uilockem) níž. */
         || (x5_1x3_arm && CROP_PRESET_MENU == CROP_PRESET_1x3 && !b950_mode))
        && is_movie_mode() && !RECORDING && lv_dispsize == 1 && !bounced_here
        && !lv_path_transition_busy())
    {
        set_lv_zoom(5);
    }

    /* B834 — x5 develop CONVERGE (B782 pattern ported to the x5 arm). B833 test: after the
     * engage bounce Canon lands in the rec5 HYBRID again (BBOX: rec=5, g164=0x300, mi=1/4,
     * te2=cd54) — display is x5 but develop still runs the X1 entry, so the x5 display
     * composites a buffer develop never fills = the persistent GREEN frame. Unarmed native x5
     * derives mi=5 fine (HANG.LOG ds=5 mi=5), so the state is reachable — one bounce is a coin
     * flip, so re-check and re-bounce until develop lands on the X5 entry: bad state must
     * persist ~1 s (10 ticks), max 3 retries per arm. mi1 = MEM(0x01E8053C+0x10) (fn_188b8
     * state struct, same read cam_dump prints as mi=). Retries are counted in
     * fullset_retries so they show up in BBOX as rtry= (fullset is idle in the x5 strategy). */
    {
        static int x5c_retry = 0, x5c_bad_ticks = 0;
        if (!x5_1x3_arm || !lv || CROP_PRESET_MENU != CROP_PRESET_1x3) {
            x5c_retry = 0; x5c_bad_ticks = 0;
        } else if (lv_dispsize == 5 && MEM(0x01E8053C + 0x10) == 5) {
            x5c_bad_ticks = 0;                       /* develop on the X5 entry — landed */
        } else if (!RECORDING && !bounced_here && is_movie_mode()
                   && lv_dispsize == 5 && MEM(0x01E8053C + 0x10) != 5) {
            /* mid-transition ticks don't count as bad state and never bounce (B835) */
            if (lv_path_transition_busy()) { /* wait it out */ }
            else if (++x5c_bad_ticks >= 10 && x5c_retry < 3) {
                x5c_bad_ticks = 0; x5c_retry++; fullset_retries++;
                info_led_on();
                gui_uilock(UILOCK_EVERYTHING);
                int cz1 = 1;
                prop_request_change_wait(PROP_LV_DISPSIZE, &cz1, 4, 1000);
                extern int wait_lv_frames(int num_frames);
                wait_lv_frames(2);
                int cz5 = 5;
                prop_request_change_wait(PROP_LV_DISPSIZE, &cz5, 4, 1000);
                gui_uilock(UILOCK_NONE);
                info_led_off();
            }
        } else {
            x5c_bad_ticks = 0;
        }
    }

    /* B777 — consume the master-switch bounce (see the arm mirror at the top of
     * this CBR). Everything above already guarantees: in LV, ML menu closed, not
     * recording raw. We are in shoot_task, so prop_request_change_wait may block
     * here (it must NEVER be called from a prop handler — that deadlocks). After
     * this returns, the coherent set has had its reconfigure and the applied-state
     * gates in cam_dump open by themselves. */
    if (fullset_bounce_pending && bounced_here)
    {
        /* the lv_dirty path above already reconfigured this tick — that bounce
         * serves the set just as well, so consume the request without a second one. */
        fullset_bounce_pending = 0;
    }
    else if (fullset_bounce_pending && !RECORDING && !lv_path_transition_busy())
    {
        fullset_bounce_pending = 0;
        info_led_on();
        gui_uilock(UILOCK_EVERYTHING);
        int fs_old_zoom = lv_dispsize;
        set_zoom(lv_dispsize == 1 ? 5 : 1);
        set_zoom(fs_old_zoom);
        gui_uilock(UILOCK_NONE);
        info_led_off();
    }

    /* B782 — CONVERGE on the applied record, don't just hope one bounce lands it.
     * The B781 run armed fine (BBOX fs=5 sel=1 rw=1) but the reconfigure came back
     * as the rec5 HYBRID: rec=5, g164=0x300, mi=(1,4) — the B764 class where Canon's
     * LV re-init delivers an X5-flavoured payload while lv_dispsize still reads 1.
     * With rec != 4 the applied gate stayed shut, so nothing fired (gx5=0, saw1=0,
     * c13 0 subs, m578 0 writes) — the gates did exactly their job and there was no
     * chimera, but the set simply never got applied and the run taught us nothing.
     * One bounce is a coin flip; Bilal's answer to the same problem is to re-check
     * and refresh again until the state is right (crop_rec_needs_lv_refresh is
     * re-evaluated after wait_lv_frames(2), and the refresh repeats while it says
     * so). Same here, with two guards: the wrong state must persist ~1 s (so a
     * mid-transition sample never triggers a retry) and at most 3 retries per arm,
     * so a genuinely unreachable state cannot turn into a bounce loop. */
    {
        static int fs_retry = 0, fs_bad_ticks = 0;
        if (fullset_arm < 1 || !lv) {
            fs_retry = 0; fs_bad_ticks = 0;
        } else if (MEM(0x01E81A80) == 4) {
            fs_retry = 0; fs_bad_ticks = 0;          /* record landed — nothing to do */
        } else if (!RECORDING && !bounced_here && !fullset_bounce_pending
                   && lv_dispsize == 1 && ((MEM(0x56424) >> 16) & 0xFFFF) == 1) {
            if (++fs_bad_ticks >= 10 && fs_retry < 3) {
                fs_bad_ticks = 0; fs_retry++; fullset_retries++;
                info_led_on();
                gui_uilock(UILOCK_EVERYTHING);
                int rz = lv_dispsize;
                set_zoom(lv_dispsize == 1 ? 5 : 1);
                set_zoom(rz);
                gui_uilock(UILOCK_NONE);
                info_led_off();
            }
        } else {
            fs_bad_ticks = 0;
        }
    }

    if ((crop_preset == CROP_PRESET_CENTER_Z || crop_preset ==  CROP_PRESET_33K) &&
        (lv_dispsize == 5 || lv_dispsize == 10))
    {
        center_canon_preview();
    }
    
    /* mv720p modes 5D3. Needs refreshing if iterating through x5,x10 mode */
    
    static int patch = 0;
    
    if (((crop_preset == CROP_PRESET_3x3_1X || crop_preset == CROP_PRESET_3x3_1X_50p ||
          crop_preset == CROP_PRESET_3x3_1X_60p || crop_preset == CROP_PRESET_3x3_1X_48p ||
          crop_preset == CROP_PRESET_3x3_1X_45p)) && lv_dispsize == 5)
    {
        /* workaround for x5,x10 back to mv1080p mode without freezing */
        patch = 1;
    }
    
    if (((crop_preset == CROP_PRESET_3x3_1X || crop_preset == CROP_PRESET_3x3_1X_50p ||
          crop_preset == CROP_PRESET_3x3_1X_60p || crop_preset == CROP_PRESET_3x3_1X_48p ||
          crop_preset == CROP_PRESET_3x3_1X_45p) && patch) && lv_dispsize == 1)
    {
        patch = 0;
        patch_active = 0;
        
        info_led_on();
        gui_uilock(UILOCK_EVERYTHING);
        int old_zoom = lv_dispsize;
        set_zoom(lv_dispsize == 1 ? 5 : 1);
        set_zoom(old_zoom);
        gui_uilock(UILOCK_NONE);
        info_led_off();
    }
    
    
    if (!crop_patch2 && get_halfshutter_pressed() && (zoomaid == 0x1 || zoomaid == 0x2) && !is_5D3)
    {
        /* zoomaid */
        if (get_halfshutter_pressed() && (zoomaid == 0x1 || zoomaid == 0x2))
        {
                        
            crop_patch2 = 1;
            if ((zoomaid == 0x1 || zoomaid == 0x2)) set_lv_zoom(10);
            while (get_halfshutter_pressed())
            {
                msleep(10);
            }
        }
        
        if (!get_halfshutter_pressed() && crop_patch2)
        {
            crop_patch2 = 0;
                    info_led_on();
                    gui_uilock(UILOCK_EVERYTHING);
                    int old_zoom = lv_dispsize;
                    set_zoom(lv_dispsize == 1 ? 5 : 1);
                    set_zoom(old_zoom);
                    gui_uilock(UILOCK_NONE);
                    info_led_off();
                    set_lv_zoom(1);
        }
    }
    
    
    if (zoomaid) crop_patch = 0; //disable patch while off
    
    /* B950 — 1x3 se sadou jede TOUTÉŽ cestou jako 3.3K/CENTER_Z (viz pozn. u B833 keeperu):
     * předehřátí pod uilockem + finální set_lv_zoom(5) = přechod bez probliknutí.
     * `!lv_path_transition_busy()` navíc, ať nešaháme doprostřed cizího přechodu (B835). */
    if ((CROP_PRESET_MENU == CROP_PRESET_CENTER_Z || CROP_PRESET_MENU ==  CROP_PRESET_33K
         /* B962 — přechod do x5 jede z `b950_live`, ne z `b950_mode`. V B961 se stalo přesně
          * tohle: latch nebyl (live=0, nic armováno), ale tenhle blok četl `b950_mode` → kamera
          * do x5 přešla, a tam běžel 1x3 preset nad NATIVNÍM x5 readoutem = freeze a bílé pruhy.
          * Buď jedeme do x5 s celou sadou, nebo tam nemáme co dělat. */
         /* B964 — INTERLOCK: do x5 se nesmí, dokud te2 popis nesedí na to, co bude tvrdit
          * payload. Běh B963 na tom padl: `B957 h=1 done=3 (5,4)=1152/768` — popis se stihl
          * zapsat v tiku, kdy `b950_live` bylo ještě 0 (tedy jako pouhá kopie), a než AUTO
          * spočítalo shrink, byli jsme v x5, kde je bezpečné okno pro zápis do EEKO tabulky
          * zavřené (`skip=38`) a už se to nikdy nepřepsalo. Výsledek: payload 1904x2402 proti
          * popisu 1152x768 = kaleidoskop a freeze.
          * Místo dalšího ladění časování se to obrátí: **nikam se nejede, dokud není hotovo.**
          * Zápis do EEKO tabulky se smí dít jen v X1 / mimo LV, takže tím, že v X1 počkáme,
          * si to okno sami držíme otevřené, dokud se popis nezapíše. */
         /* B986 — `|| b986_entered`: interlock hlídá jen PRVNÍ vstup do x5. Návrat po
          * shozeném zoomu blokovat nesmí, jinak zůstaneme v X1 se vším armovaným.
          * `b986_calm_ok()` = ustálení (SETTLE/STABLE/QUIET) — NE Bilalovo, to je slim-gui
          * přídavek; u nás stojí na B948/B835/B944. Bilal sám vrací x5 holým
          * `if (lv_dispsize == 1) set_zoom(5);` bez čekání. Detail v komentáři u funkce. */
         || (b950_live && (!b957_want || b957_ready || b986_entered)
             && CROP_PRESET_MENU == CROP_PRESET_1x3 && is_movie_mode()
             && !RECORDING && !lv_path_transition_busy()
             && b986_calm_ok()))
        && lv_dispsize == 1)
    {
        if (b986_entered) b986_ret++;         /* B986 — tohle je NÁVRAT, ne první vstup */
        info_led_on();
        gui_uilock(UILOCK_EVERYTHING);
        int old_zoom = lv_dispsize;
        set_zoom(lv_dispsize == 1 ? 5 : 1);
        set_zoom(old_zoom);
        gui_uilock(UILOCK_NONE);
        info_led_off();
        set_lv_zoom(5);
    }
    return CBR_RET_CONTINUE;
}

/* Display recording status in top info bar */
static LVINFO_UPDATE_FUNC(crop_info)
{
    LVINFO_BUFFER(16);
    
    if (patch_active)
    {
        if (lv_dispsize > 1)
        {
            switch (crop_preset)
            {
                case CROP_PRESET_CENTER_Z:
                    snprintf(buffer, sizeof(buffer), "3.5K");
                    break;
                    
                    case CROP_PRESET_33K:
                        snprintf(buffer, sizeof(buffer), "3.3K");
                        break;
            }
        }
    }
    
    /* 5D3 */
    if (CROP_PRESET_MENU == CROP_PRESET_3x3_1X || CROP_PRESET_MENU == CROP_PRESET_3x3_1X_50p || CROP_PRESET_MENU == CROP_PRESET_3x3_1X_60p)
    {
        snprintf(buffer, sizeof(buffer), "3x3 mv1080p");
    }
    if (CROP_PRESET_MENU == CROP_PRESET_3X)
    {
        snprintf(buffer, sizeof(buffer), "1x1 mv1080p");
    }
    if (CROP_PRESET_MENU == CROP_PRESET_3X_TALL)
    {
        snprintf(buffer, sizeof(buffer), "3x_Tall");
    }
    if (CROP_PRESET_MENU == CROP_PRESET_3x3_1X_48p)
    {
        snprintf(buffer, sizeof(buffer), "mv1050p 48fps");
    }
    if (CROP_PRESET_MENU == CROP_PRESET_3x3_1X_45p)
    {
        snprintf(buffer, sizeof(buffer), "mv1080p 45fps");
    }
    if (CROP_PRESET_MENU == CROP_PRESET_3K)
    {
        snprintf(buffer, sizeof(buffer), "3K");
    }
    
    if (CROP_PRESET_MENU ==CROP_PRESET_UHD)
    {
        snprintf(buffer, sizeof(buffer), "UHD");
    }
    
    if (CROP_PRESET_MENU == CROP_PRESET_mv1080_mv720p)
    {
        snprintf(buffer, sizeof(buffer), "passthrough");
    }
    
    if (CROP_PRESET_MENU == CROP_PRESET_1x3)
    {
        if (ratios == 0x1)
        {
            snprintf(buffer, sizeof(buffer), "anamorph 2.39:1");
        }
        if (ratios == 0x2)
        {
            snprintf(buffer, sizeof(buffer), "anamorph 2.35:1");
        }
        if (ratios == 0x3)
        {
            snprintf(buffer, sizeof(buffer), "anamorph 16:9");
        }
        if (ratios == 0x0)
        {
            snprintf(buffer, sizeof(buffer), "anamorphic");
        }
    }
    
    if (CROP_PRESET_MENU == CROP_PRESET_anamorph_fullres)
    {
        snprintf(buffer, sizeof(buffer), "anamorphic fullres");
    }
    
    if (CROP_PRESET_MENU == CROP_PRESET_FULLRES_LV)
    {
        snprintf(buffer, sizeof(buffer), "fullres");
    }
    
}

static struct lvinfo_item info_items[] = {
    {
        .name = "Crop info",
        .which_bar = LV_BOTTOM_BAR_ONLY,
        .update = crop_info,
        .preferred_position = -50,  /* near the focal length display */
        .priority = 1,
    }
};

static unsigned int raw_info_update_cbr(unsigned int unused)
{
    if (patch_active)
    {
        /* not implemented yet */
        raw_capture_info.offset_x = raw_capture_info.offset_y   = SHRT_MIN;
        
        if (lv_dispsize > 1)
        {
            /* raw backend gets it right */
            return 0;
        }
        
        /* update horizontal pixel binning parameters */
        switch (crop_preset)
        {
            case CROP_PRESET_3X:
            case CROP_PRESET_3X_TALL:
            case CROP_PRESET_3K:
            case CROP_PRESET_4K_HFPS:
            case CROP_PRESET_UHD:
            case CROP_PRESET_FULLRES_LV:
            case CROP_PRESET_3x1:
                raw_capture_info.binning_x    = raw_capture_info.binning_y  = 1;
                raw_capture_info.skipping_x   = raw_capture_info.skipping_y = 0;
                break;
                
            case CROP_PRESET_3x3_1X:
            case CROP_PRESET_3x3_1X_50p:
            case CROP_PRESET_3x3_1X_60p:
            case CROP_PRESET_3x3_1X_48p:
            case CROP_PRESET_3x3_1X_45p:
            case CROP_PRESET_1x3:
            case CROP_PRESET_anamorph_fullres:
                raw_capture_info.binning_x = 3; raw_capture_info.skipping_x = 0;
                break;
        }
        
        /* update vertical pixel binning / line skipping parameters */
        switch (crop_preset)
        {
            case CROP_PRESET_3X:
            case CROP_PRESET_3X_TALL:
            case CROP_PRESET_3K:
            case CROP_PRESET_4K_HFPS:
            case CROP_PRESET_UHD:
            case CROP_PRESET_FULLRES_LV:
            case CROP_PRESET_1x3:
            case CROP_PRESET_anamorph_fullres:
                raw_capture_info.binning_y = 1; raw_capture_info.skipping_y = 0;
                break;
                
            case CROP_PRESET_3x3_1X:
            case CROP_PRESET_3x3_1X_50p:
            case CROP_PRESET_3x3_1X_60p:
            case CROP_PRESET_3x3_1X_48p:
            case CROP_PRESET_3x3_1X_45p:
            case CROP_PRESET_3x1:
            {
                int b = (is_5D3) ? 3 : 1;
                int s = (is_5D3) ? 0 : 2;
                raw_capture_info.binning_y = b; raw_capture_info.skipping_y = s;
                break;
            }
                break;
        }
        
        if (is_5D3)
        {
            /* update skip offsets */
            int skip_left, skip_right, skip_top, skip_bottom;
            calc_skip_offsets(&skip_left, &skip_right, &skip_top, &skip_bottom);
            raw_set_geometry(raw_info.width, raw_info.height, skip_left, skip_right, skip_top, skip_bottom);
        }
    }
    
    return 0;
}

/* === v241 — Bilal CheckPreviewRegsValuesAndForce port pro 5D3 1x3 X1 ===
 *
 * Per [[project-1x3-visible-diagnosis-2026-05-17]]: native Canon ICU drží
 * Preview_V=1278 v 1x3 mode, ale true 1x3 capture V=2340 → LCD compositor
 * cropne dolní ~35% framu. Override 11 active regs s Preview_V=2340 +
 * Preview_H=1924 → compositor pak scaluje celý frame na LCD.
 *
 * 22-reg active set per [[project-bilal-35reg-5d3-survey-2026-05-12]]:
 *   - 38xxx (8): 38070,78,7C,80,84,94,A0,A4 — píšeme
 *   - 42xxx (3): 42014,4204C,42194 — píšeme
 *   - 38024/383D4/383DC = per-mode const, NEPISAT
 *   - 38934-389EC = DEAD na 5D3, NEPISAT
 *   - 3A04C/A0/B0, 3B054/070/074/0DC = HW derived, NEPISAT
 *   - 11ACC = per-mode const, NEPISAT
 *   - 1A00C = EEKO-written, separate path (v230)
 *
 * Bilal formula: (V+offset)<<16 | (H/4 + offset). */
static void CheckPreviewRegsValuesAndForce_5D3(void)
{
    int H = V241_PREVIEW_H;
    int V = V241_PREVIEW_V;
    int H4 = H / 4;

    EngDrvOutLV(0xC0F38070, ((V + 0x9) << 16) | (H4 + 5));
    EngDrvOutLV(0xC0F38078, ((H4 + 6) << 16) | 1);
    EngDrvOutLV(0xC0F3807C, (H4 + 5) << 16);
    EngDrvOutLV(0xC0F38080, ((V + 0x7) << 16) | 2);
    EngDrvOutLV(0xC0F38084, (H4 + 7) << 16);
    EngDrvOutLV(0xC0F38094, (V + 0xa) << 16);
    EngDrvOutLV(0xC0F380A0, (H4 + 7) << 16);
    EngDrvOutLV(0xC0F380A4, (H4 + 7) << 16);
    EngDrvOutLV(0xC0F42014, ((V + 0x9) << 16) | (H4 + 5));
    EngDrvOutLV(0xC0F4204C, ((V + 0x8) << 16) | (H4 + 5));
    EngDrvOutLV(0xC0F42194, H4 + 5);
    /* PM8b 2026-05-17: COHERENT YUV LV scaler enable for 1x3 X1 desqueeze.
     * Per [[project-yuv-lv-scaler-reversed-2026-05-17]] ROM-verified formula
     * (FUN_0068B1F8 @ 0xFF68B1F8):
     *   AC8 = direction flag (0x80000000 = bypass when p5==p6, 0x1 when p5<p6)
     *   ACC = (p5<p6) ? p6|p5<<16 : (...)
     *
     * Empirical natives (sweep 1x3 mode):
     *   X1:  AC8=0x80000000, ACC=0           (bypass, no scaling)
     *   X5:  AC8=0x00000001, ACC=0x0020002d  (p5=0x20=32, p6=0x2D=45, ratio 32/45)
     *   X10: AC8=0x00000001, ACC=0x0010002d  (p5=0x10=16, p6=0x2D=45)
     *
     * For 1x3 anamorphic 3:1 vertical sensor binning → need display V stretch 3×
     * to desqueeze. p5=0x0F (15), p6=0x2D (45 = native denom) → ratio 15/45 = 1/3.
     * Packed: 0x2D | (0x0F<<16) = 0x000F002D.
     *
     * Previous tests (v241 0x01050244, v246A+ 0x00C00280) wrote ONLY ACC and left
     * AC8 at X1-native 0x80000000 (bypass) → pipeline ignored ACC. = no visual.
     * This is the FIRST coherent (AC8+ACC) test. */
    EngDrvOutLV(0xC0F11AC8, 0x00000001);
    EngDrvOutLV(0xC0F11ACC, 0x000F002D);

    /* v242 2026-05-17 — REVERTED. MARV override C0F08030=V=2340 EMPIRICKY DRŽEL JEN BLBĚ:
     * pt0002_005 log: mode=2 writes=69 ALE live 08030=00001239 (= Canon native).
     * Canon přepisuje C0F08030 mezi naším write a sample read = race condition.
     * Symptomatika: black blink 30-60% náhodně = buffer underrun při našem rare-win
     * (stride 2340 čte z bufferu alokovaného pro 1239 → black bands).
     * MARV writer family (16 fns identifikováno) má více writerů než FUN_00491720.
     * Per [[project-marv-writers-2026-05-17]]: real frontier = ROM shift table
     * (Bilal Shift_x5_LCD analog na 5D3) nebo LVx1_STATE populator hunt. */
#if 0
    EngDrvOutLV(0xC0F08024, 0x00001008);
    EngDrvOutLV(0xC0F08030, (uint32_t)V);
    EngDrvOutLV(0xC0F08038, 0x00000801);
    EngDrvOutLV(0xC0F0814C, 0x00000005);
#endif

    v241_last_h = H;
    v241_last_v = V;
    v241_writes++;
}

static void v241_idle_task(void *unused)
{
    extern int lv;
    extern int lv_dispsize;

    while (1) {
        msleep(100);  /* 10 Hz */

        /* ===== B1015 — Canonův překryv (viz blok u B1015_OVL_AUTO) =================
         * Jen příznak v RAM + jednorázový clrscr. ŽÁDNÝ EngDrvOut (to zabilo B1015a).
         * Mimo LV vždy zpátky zapnout, ať nezůstane mrtvé Canonovo GUI. */
        {
            b1015_ovl = b1015_ovl_cfg;
            if (!lv) b1017_ro_live = 0;   /* B1017: nové sezení LV začíná čisté */
            /* ===== B1026 — DRUHÁ PŮLKA BILALOVY METODY: NATIVE ZOOM-BOUNCE =========
             * Změřeno (běhy 19:54–20:05): zdrojový patch payloadu funguje — `g_config`,
             * `PreviewCtrl` i `EQUAD outV` poprvé drží 1169. Jenže EEKO si SIZE postaví
             * z rec5 zprávy (1152x768), která přijde **při startu LV, dřív než vůbec
             * existuje náš readout**, a **další zpráva už nepřijde** (`B4X5 fires=2`,
             * `adopt=0` i s latchem). Chytit ji dřív nejde — v tu chvíli běží nativní 3x3
             * a přepis ho rozbije (změřeno B1020).
             * ⇒ Nezbývá než **vyrobit novou zprávu**: po ustálení readoutu si vyžádat
             * rekonfiguraci, aby payload šel ven znovu — a ten už projde naším patchem.
             *
             * PŘESNĚ PODLE BILALA (`magiclantern_bilal/.../crop_rec.c:5501-5536`):
             *   · žádost jde z pollingu, NIKDY z prop handleru (`prop_request_change_wait`
             *     z PropMgr = deadlock, src/property.c:361)
             *   · bounce = `set_zoom(jiný)` → `set_zoom(původní)` pod `gui_uilock(EVERYTHING)`
             *   · přes `prop_request_change_wait(PROP_LV_DISPSIZE, …, 1000)` = blokuje na ACK,
             *     žádné vlastní msleep uvnitř
             *   · dvojitá kontrola s `wait_lv_frames(2)` proti race
             *   · nikdy při RECORDING ani s otevřeným ML menu
             * To všechno už `b941_reinit_req` na tomhle místě dělá (B944) — chyběl jen ten,
             * kdo si o bounce řekne. Hradlo je Bilalovo: **živý stav, ne arm flag.**
             *
             * ⚠️ Deadlist měl „re-bounce pro tuhle trasu = MRTVÝ" (B993/B994: bounce shodil
             * per-job mirror, `g144` 0x491→0x4fa). Ta podmínka padla: tehdy se mirror psal na
             * DEST `g_config` PO memcpy, takže ho rekonfigurace přeodvodila. Teď se píše
             * ZDROJ PŘED memcpy, takže bounce mirror neshodí — vyrobí mu novou zprávu. */
            if (!lv) { b1026_done = 0; }
            /* B1027 — bounce pro tenhle diagnosticky beh VYPNUT. Beh 20:27 se pri nem
             * zasekl v x5 chimere: `B914TR … 962011b@10014` (nas readout zil 2,2 s) a pak
             * `56601eb@13902` = x5 senzorova davka, ktera uz se nevratila (`ds=1 pdm=5`,
             * `NAS1x3=2230`, `ph=0/0`). Nez postavim opravu, chci videt PORADI zprav (B1027);
             * jinak bych zase hadal. Zapnuti = odstranit `0 &&`. */
            else if (0 && !b1026_done && b989_route == 3 && crop_preset == CROP_PRESET_1x3
                     && lv_dispsize == 1 && !RECORDING && !gui_menu_shown()
                     && b1017_ro_live && b1011_ph >= 1) {
                b1026_done = 1;          /* jednou za sezení LV, jako Bilalův `lv_dirty` */
                b1026_req++;
                b941_reinit_req = 1;
            }
            int ovl_want = (b1015_ovl_cfg || !lv) ? 1 : 0;
            if (ovl_want) {
                if (b1015_ovl_app != 1) {
                    canon_gui_enable_front_buffer(1);
                    b1015_ovl_app = 1;
                    b1015_ovl_wr++;
                }
            } else {
                if (b1015_ovl_app != 0) {
                    clrscr();               /* smazat, co tam Canon nakreslil předtím */
                    b1015_ovl_app = 0;
                    b1015_ovl_wr++;
                }
                /* re-assert: Canon si příznak sám shazuje při přepnutí režimu.
                 * Funkce si uvnitř sama hlídá, že píše jen když je příznak 0. */
                canon_gui_disable_front_buffer();
            }
        }

        int in_1x3_x1 = (lv && crop_preset == CROP_PRESET_1x3 && lv_dispsize == 1);

        /* v252 piggybacked here (independent mode gate) to avoid task-table
         * exhaustion (3rd task_create v crop_rec → mlv_lite raw_rec_init
         * compress_task assert). EEKO stage 4 (X5/X10 bit 4 init) primitive
         * replikovaný v X1 1x3 LV — Ghidra-verified FUN_008d47be writes
         * 0xC0F11920=1 + 0xC0F11924=0. Per
         * [[project-eeko-stage-scheduler-2026-05-22]]. */
        if (v252_mode != 0 && in_1x3_x1) {
            if (v252_mode >= 2) {
                EngDrvOutLV(0xC0F11920, 1);
                EngDrvOutLV(0xC0F11924, 0);
                v252_writes++;
            } else {
                v252_skips++;
            }
        }

        /* vTE2T — te2 entry change-tracker. Gated to 1x3 (any dispsize) to catch
         * zoom-toggle reconfigure transitions. Passive read; mode 2 = test-patch. */
        if (vte2t_mode && lv && crop_preset == CROP_PRESET_1x3) {
            uint32_t ms = MEM(0xC0242014);          /* 20-bit us timer (like v228) */
            /* --- X1 entry snapshot (0x01E4CD54) --- */
            uint32_t v = MEM(VTE2T_BASE + 0x08);
            vte2t_h  = MEM(VTE2T_BASE + 0x00);
            vte2t_v_cur = v;
            vte2t_30 = MEM(VTE2T_BASE + 0x30);
            vte2t_40 = MEM(VTE2T_BASE + 0x40);
            vte2t_44 = MEM(VTE2T_BASE + 0x44);
            vte2t_50 = MEM(VTE2T_BASE + 0x50);
            vte2t_54 = MEM(VTE2T_BASE + 0x54);
            vte2t_d0 = MEM(VTE2T_BASE + 0xd0);
            if (v && v < 0x4000) {
                if (!vte2t_v_first) vte2t_v_first = v;
                if (v < vte2t_v_min) vte2t_v_min = v;
                if (v > vte2t_v_max) vte2t_v_max = v;
            }
            if (v != vte2t_last_v) {
                int i = vte2t_ring_idx % VTE2T_RING;
                vte2t_ring_ms[i]  = ms;
                vte2t_ring_v[i]   = v;
                vte2t_ring_src[i] = 0;
                vte2t_ring_idx++;
                vte2t_changes++;
                vte2t_last_v = v;
            }
            /* --- active (per-dispsize) entry: base + mi1*0x488 + mi2*0xe8 --- */
            uint32_t mi1 = MEM(VTE2T_STATE + 0x10);
            uint32_t mi2 = MEM(VTE2T_STATE + 0x14);
            vte2t_mi1 = mi1; vte2t_mi2 = mi2;
            vte2t_req = MEM(VTE2T_STATE + 0x28);
            vte2t_app = MEM(VTE2T_STATE + 0x2c);
            if (mi1 < 16 && mi2 < 16) {
                uint32_t ae = VTE2T_TBLBASE + mi1 * 0x488u + mi2 * 0xe8u;
                vte2t_active = ae;
                uint32_t av = MEM(ae + 0x08);
                vte2t_active_v = av;
                if (av != vte2t_last_active_v) {
                    int i = vte2t_ring_idx % VTE2T_RING;
                    vte2t_ring_ms[i]  = ms;
                    vte2t_ring_v[i]   = av;
                    vte2t_ring_src[i] = 1;
                    vte2t_ring_idx++;
                    vte2t_changes++;
                    vte2t_last_active_v = av;
                }
            }
            /* mode 2 — coherent producer-side patch (2026-05-28).
             * EMPIRICAL: te2+0x08 alone propagates to V=1950 without freeze, but bottom
             * rows render as B&W noise — producer fills only ~1274 (native+slack 16).
             * Hranice noise = 1290 (tested by user). To reach desqueeze, raise PRODUCER:
             *   - EEKO SIZE @0x01E81C94 = producer V (native 1274)
             *   - Mem1 EDMAC_INFO @0x00032618 = line count of buffer write
             * KEEP +0x50/+0x54 untouched (=1/1 bypass) — avoids FUN_008e57c6 PATH A/B
             * switch (= v249 freeze). Idle reassert @10Hz survives any single-frame
             * Canon clobber (proven by vte2t_writes counter @ V=1950 hold).
             * Mem1 EDMAC sanity-gate: write only if currently looks like a row count. */
            /* DIFF TEST 2026-05-28: drop EEKO SIZE write — empirically froze (wr=175
             * before freeze + size=1290 in last snapshot). Keep te2+0x08 + EDMAC only
             * to test if EDMAC alone is async-safe (vs full-triple freeze). */
            if (vte2t_mode >= 2 && lv_dispsize == 1 && v >= 512 && v <= 2400) {
                MEM(VTE2T_BASE + 0x08) = (uint32_t)vte2t_v;
                uint32_t edmac_live = MEM(VTE2T_MEM1_EDMAC);
                if (edmac_live >= 480 && edmac_live <= 2400)
                    MEM(VTE2T_MEM1_EDMAC) = (uint32_t)vte2t_v;
                vte2t_writes++;
            }
        }

        /* v253 — EEKO scaler-enable swap pair + preview SIZE coherent override.
         *
         * Round 1 (4 regs only) PROVED swap pair flip propagates (X1: 118D0/D4
         * forced 1/0, 1A000/A004 forced 1/0 — v228 chokepoint confirms last
         * value matches X5-pattern) BUT image froze v X1. Hypothesis: scaler
         * "enabled" bez coherent SIZE → pipeline desync.
         *
         * Round 2 (this build) extends to 8 regs — add preview SIZE block z X5
         * (per pt0002_011_X empirical):
         *   C0F11394: X1=0x04f9076f → force X5 0x02ff047f (V=767, H=1151)
         *   C0F1D04C: X1=0x04f9076f → 0x02ff047f (mirror of 11394)
         *   C0F1D050: X1=0x04fa0791 → 0x030004a1
         *   C0F1D064: X1=0x04fb0790 → 0x030104a0
         *
         * Pokud round 2 = OK desqueeze: enable + dims = sufficient coherent set.
         * Pokud freeze: další mode-dep regs need (C0F11008, 118D0..D4 broader,
         * C0F2C004, C0F2E100, C0F111C4/C8, C0F11388, C0F1D040, ~50 more). */
        if (v253_mode != 0 && in_1x3_x1) {
            if (v253_mode == 3) {
                /* FULL 63-reg Bilal-style coherent override */
                for (unsigned i = 0; i < V253_FULL_COUNT; i++) {
                    EngDrvOutLV(v253_full_table[i].reg, v253_full_table[i].x5_val);
                }
                v253_live_118d0 = shamem_read(0xC0F118D0);
                v253_live_118d4 = shamem_read(0xC0F118D4);
                v253_live_1a000 = shamem_read(0xC0F1A000);
                v253_live_1a004 = shamem_read(0xC0F1A004);
                v253_writes++;
            } else if (v253_mode == 2) {
                /* round 2 — 8 regs (legacy, freezes) */
                EngDrvOutLV(0xC0F118D0, 1);
                EngDrvOutLV(0xC0F118D4, 0);
                EngDrvOutLV(0xC0F1A000, 1);
                EngDrvOutLV(0xC0F1A004, 0);
                EngDrvOutLV(0xC0F11394, 0x02ff047f);
                EngDrvOutLV(0xC0F1D04C, 0x02ff047f);
                EngDrvOutLV(0xC0F1D050, 0x030004a1);
                EngDrvOutLV(0xC0F1D064, 0x030104a0);
                v253_live_118d0 = shamem_read(0xC0F118D0);
                v253_live_118d4 = shamem_read(0xC0F118D4);
                v253_live_1a000 = shamem_read(0xC0F1A000);
                v253_live_1a004 = shamem_read(0xC0F1A004);
                v253_writes++;
            } else {
                v253_skips++;
            }
        }

        /* vBILAL — Bilal preview-height recover (C0F08184 + C0F04910). */
        if (vbilal_mode && in_1x3_x1) {
            uint32_t v8184 = shamem_read(0xC0F08184);
            uint32_t v4910 = shamem_read(0xC0F04910);
            vbilal_live_4910 = v4910;   /* diag only — address-like on 5D3, NOT written */
            /* base-track C0F08184: read-back compounds (runaway -> freeze in first
             * test). Re-capture native only when Canon refreshed (read != our write). */
            if (v8184 != vbilal_wrote_8184) vbilal_base_8184 = v8184;
            vbilal_live_8184 = vbilal_base_8184;   /* report true native, not runaway */
            if (vbilal_mode >= 2) {
                uint32_t n8184 = vbilal_base_8184 + (uint32_t)vbilal_recover;
                /* C0F08184 = GHIDRA-VERIFIED real 5D3 MARV reg (engio table native 0x525).
                 * Bilal: increase beyond RAW_V to recover preview height. */
                EngDrvOutLV(0xC0F08184, n8184);
                vbilal_wrote_8184 = n8184;
                /* C0F04910 NOT written: reads address-like 0x009fxxxx on 5D3 (buffer
                 * pointer, NOT EDMAC#9 size) -> writing corrupts DMA. EOSM-only reg. */
                vbilal_writes++;
            }
        }

        /* vEEKO_SRC — patch EEKO payload SOURCE g_config+0x44 (V dimension).
         * Source-patch -> EEKO recomputes C0F11394 SIZE+timing coherently. */
        if (veeko_mode && in_1x3_x1) {
            uint32_t cur = MEM(VEEKO_GCFG_V);
            if (cur != veeko_wrote_v) veeko_base_v = cur;   /* Canon refreshed payload */
            if (veeko_mode >= 1) {
                uint32_t vhi = (veeko_base_v >> 16) & 0xFFFF;
                uint32_t nvhi = (vhi * (uint32_t)veeko_vpct) / 100;
                if (nvhi > 0xFFFF) nvhi = 0xFFFF;
                uint32_t nv = (nvhi << 16) | (veeko_base_v & 0xFFFF);
                MEM(VEEKO_GCFG_V) = nv;
                veeko_wrote_v = nv;
                veeko_writes++;
            }
        }

        /* vPVCTL — patch real Preview_Control V source (0x01E81C88/C94) that
         * fn_05894 reads -> C0F11394. Reads both for V/H identification. */
        if (vpvctl_mode && in_1x3_x1) {
            vpvctl_live_c88 = MEM(VPVCTL_C88);
            vpvctl_live_c94 = MEM(VPVCTL_C94);
            if (vpvctl_mode >= 2) {
                uint32_t addr = vpvctl_addr_sel ? VPVCTL_C94 : VPVCTL_C88;
                uint32_t cur  = MEM(addr);
                if (cur != vpvctl_wrote) vpvctl_base = cur;   /* re-capture native */
                uint32_t nv = (vpvctl_base * (uint32_t)vpvctl_vpct) / 100;
                MEM(addr) = nv;
                vpvctl_wrote = nv;
                vpvctl_writes++;
            }
        }

        /* vAT — RAM areaTable redirect (buffer enlarge step 1): redirect ent[1]
         * (dedicated 0xd-bufB slot) to Ext1. Both getters read this RAM entry. */
        if (vat_mode && in_1x3_x1) {
            uint32_t iv4 = MEM(0x00025E50);
            vat_iv4 = iv4;
            if (iv4 >= 0x1000 && iv4 < 0xC0000000 && (iv4 & 3) == 0) {
                vat_ent0_live = MEM(iv4 + 0x0c);
                vat_ent1_live = MEM(iv4 + 0x10);
                if (vat_mode >= 1) {
                    MEM(iv4 + 0x10) = vat_ent1;   /* ent[1] -> Ext1 (0xd-bufB base 0x4A000000) */
                    if (vat_mode >= 2)
                        MEM(iv4 + 0x0c) = vat_ent0; /* ent[0] -> Ext2 (0xd-bufA+0xe relocated) */
                    vat_writes++;
                }
            }
        }

        /* vFINAL — coherent ingest-raise. LOG: capture full te2[X1] (get native V_in).
         * PATCH: raise V_in (+0x00/+0x08) + set V downscale ratio (+0x50/+0x54). C0F08030
         * (ingest row count) is raised separately by the FUN_00491720 hook in cam_dump. */
        if (vfinal_mode && in_1x3_x1) {
            for (int i = 0; i < VFINAL_TE2_DW; i++)
                vfinal_te2[i] = MEM(VFINAL_TE2_X1 + i * 4);
            /* idx_byte dedication check: intermediate buffer = SsDevelop type-0xd
             * (0x4EE00000, holds ~1274 rows). Dump areaTable indirection to see if
             * type 0xd has a DEDICATED slot -> RAM-patch entry = redirect both
             * read(FUN_00166080)+write(FUN_00165E30) getters w/o cache collision.
             * iVar4 = MEM(DAT_00165ddc=0x00025E50); idx(t)=s8(iVar4+t*2+0x48);
             * entry(t)=MEM(iVar4+idx*4+0xc); base(0xd)=entry+0x4000000=0x4EE00000. */
            {
                uint32_t iv4 = MEM(0x00025E50);
                vfinal_iv4 = iv4;
                if (iv4 >= 0x1000 && iv4 < 0xC0000000 && (iv4 & 3) == 0) {
                    for (int t = 0; t < 12; t++) {  /* types 0xc..0x17 idx bytes + entries */
                        int ty = 0xc + t;
                        int8_t ix = (int8_t)(MEM(iv4 + ty * 2 + 0x48) & 0xff);
                        vfinal_idx[t] = (uint32_t)(uint8_t)ix;
                        vfinal_ent[t] = MEM(iv4 + ((int)ix) * 4 + 0xc);
                    }
                }
            }
            if (vfinal_mode >= 2) {
                /* LOG confirmed: +0x00=H(1904), +0x08=V_in(1274). Raise ONLY V_in. */
                MEM(VFINAL_TE2_X1 + 0x08) = (uint32_t)vfinal_vin;   /* V_in 1274 -> 2340 */
                MEM(VFINAL_TE2_X1 + 0x50) = (uint32_t)vfinal_denom; /* V DENOM = LCD V_out (1274) */
                MEM(VFINAL_TE2_X1 + 0x54) = (uint32_t)vfinal_numer; /* V NUMER = V_in (2340) -> downscale */
                vfinal_writes++;
            }
        }

        /* vFB — FINAL coherent atomic ingest-raise. See header @ VFB_TE2_X1. */
        if (vfb_mode && in_1x3_x1) {
            int V = vfb_v;
            if (V < 768)  V = 768;
            if (V > 1664) V = 1664;       /* hard ceiling: stay in native buffer (no over-read) */
            vfb_te2_vin_live = MEM(VFB_TE2_X1 + 0x08);
            vfb_size_live    = MEM(VFB_EEKO_SIZE);
            vfb_edmac_live   = MEM(VFB_MEM1_EDMAC);
            if (vfb_mode < 3) vfb_trig_done = 0;   /* re-arm trigger when not in atomic mode */
            if (vfb_mode >= 2) {
                /* 1. te2 producer: raise V_in + set V downscale ratio (NUMER>DENOM) */
                MEM(VFB_TE2_X1 + 0x08) = (uint32_t)V;
                MEM(VFB_TE2_X1 + 0x50) = (uint32_t)vfb_denom;  /* DENOM = LCD V_out (1274) */
                MEM(VFB_TE2_X1 + 0x54) = (uint32_t)V;          /* NUMER = V_in -> downscale to 1274 */
                /* 2. EEKO SIZE source (plain V; fn_05894 recomputes C0F11394) */
                MEM(VFB_EEKO_SIZE) = (uint32_t)V;
                /* 3. Mem1 EDMAC line count (sanity-gated to avoid corrupting wrong cell) */
                if (vfb_edmac_en && vfb_edmac_live >= 480 && vfb_edmac_live <= 2400)
                    MEM(VFB_MEM1_EDMAC) = (uint32_t)V;
                vfb_writes++;
                /* 4. ATOMIC apply (mode 3 only): one-shot, re-armed on menu toggle.
                 * Clears APPLIED + re-runs all stage inits coherently -> bypasses
                 * the async path-switch freeze. RAM patched ABOVE, then trigger. */
                if (vfb_mode >= 3 && !vfb_trig_done) {
                    void (*reconfigure)(void) = (void (*)(void))(VFB_RECONFIG | 1);
                    reconfigure();
                    vfb_trig_done = 1;
                    vfb_applied++;
                }
            }
        }

        /* vSRC — per-mode geometry record V substitute (THE coherent source).
         * recon ALWAYS runs in 1x3 X1 (auto, read-only); PATCH if RAM + sane. */
        if (in_1x3_x1) {
            /* 0x00032570 is the LVx1_STATE struct BASE (constant), not a pointer holder.
             * state[0]=MEM(0x32570) = transient sub-buffer ptr (0 at idle = freed) — diag only.
             * state[0x10]=MEM(0x32580) = the per-mode RECORD pointer (read directly, base const). */
            vsrc_state = MEM(VSRC_STATE);                 /* state[0], diag (0 at idle = state freed) */
            uint32_t rec = MEM(VSRC_STATE + 0x10);        /* state[0x10] = record ptr */
            vsrc_rec = rec;
            int rec_ok  = (rec >= 0x1000 && rec < 0xFFFFFFF0 && (rec & 3) == 0);
            vsrc_is_ram = (rec >= 0x1000 && rec < 0xE0000000 && (rec & 3) == 0) ? 1 : 0;
            if (rec_ok) {
                uint32_t cur_v = MEM(rec + 0x10);
                if (cur_v != (uint32_t)vsrc_v) vsrc_native_v = cur_v;  /* true native */
                vsrc_native_h = MEM(rec + 0x08);
                /* PATCH only if rec is WRITABLE RAM (not ROM 0xFF../MMIO 0xC0F..) and the
                 * native V is sane. Re-assert; effect shows on next reconfigure (zoom toggle). */
                if (vsrc_mode >= 2 && vsrc_is_ram &&
                    vsrc_native_v >= 512 && vsrc_native_v <= 2400) {
                    MEM(rec + 0x10) = (uint32_t)vsrc_v;
                    vsrc_writes++;
                }
            }
        }

        if (vcrop_mode && in_1x3_x1) {
            uint32_t vin = MEM(VFINAL_TE2_X1 + 0x08);     /* current V_in (1274) */
            vcrop_native_5c = MEM(VFINAL_TE2_X1 + 0x5c);
            vcrop_native_64 = MEM(VFINAL_TE2_X1 + 0x64);
            if (vin >= 0x200 && vin <= 0x960) {            /* sanity 512..2400 */
                MEM(VFINAL_TE2_X1 + 0x5c) = 0;             /* Y-start 100 -> 0 (show top rows) */
                MEM(VFINAL_TE2_X1 + 0x64) = vin;           /* height 1080 -> full V_in (bounded, no over-read) */
                vcrop_writes++;
            }
        }

        int mode = v241_mode;
        if (mode == 0) continue;
        if (!in_1x3_x1) continue;
        if (mode < 2) { v241_skips++; continue; }   /* LOG mode = no write */
        CheckPreviewRegsValuesAndForce_5D3();
    }
}

/* v249 — EEKO te2 table DATA patch.
 *   mode=2 PATCH_RATIO : write 4 dwords (A88_D/N, AC8_D/N) — narrow ratio override
 *   mode=3 PATCH_COPY_X5 : block-copy entire X5 te2 entry (0xE8 bytes) to X1 slot —
 *     proof-of-coverage: if X1 then behaves like X5 mode, we know te2 entry holds
 *     ALL relevant scaler state.
 * te2 entry length = 0xE8 bytes (stride from multi-region table layout). */
#define V249_TE2_X1   0x01E4CD54  /* mi1=1 mi2=4 (1x3 X1 LV) */
#define V249_TE2_X5   0x01E4DBD4  /* mi1=5 mi2=0 (5× zoom)   */
#define V249_TE2_LEN  0xE8        /* one te2 entry, 58 dwords */

static void v249_idle_task(void *unused)
{
    extern int lv;
    extern int lv_dispsize;

    while (1) {
        msleep(100);  /* 10 Hz */
        int mode = v249_mode;
        if (mode == 0) continue;
        if (!lv) continue;
        if (crop_preset != CROP_PRESET_1x3) continue;
        if (lv_dispsize != 1) continue;
        if (mode < 2) { v249_skips++; continue; }

        uint32_t base  = v249_te2_base;
        uint32_t numer = v249_numer;
        uint32_t denom = v249_denom;

        /* sample pre-write values (first run only — cheap diagnostic) */
        if (v249_writes == 0) {
            v249_te2_pre_numer = MEM(base + 0x54);
            v249_te2_pre_denom = MEM(base + 0x50);
        }

        if (mode == 2) {
            /* PATCH_RATIO: 4-dword narrow override */
            MEM(base + 0x48) = denom;  /* DENOM_A88 */
            MEM(base + 0x4C) = numer;  /* NUMER_A88 */
            MEM(base + 0x50) = denom;  /* DENOM_AC8 */
            MEM(base + 0x54) = numer;  /* NUMER_AC8 */
        } else if (mode == 3) {
            /* PATCH_COPY_X5: block-copy entire X5 te2 entry into X1 slot.
             * 58 dwords. If freeze disappears and X1 looks like X5, we proved
             * te2 entry contains ALL relevant scaler state for the mode. */
            volatile uint32_t *src = (volatile uint32_t *)V249_TE2_X5;
            volatile uint32_t *dst = (volatile uint32_t *)V249_TE2_X1;
            for (int i = 0; i < V249_TE2_LEN / 4; i++) {
                dst[i] = src[i];
            }
        }
        v249_writes++;
    }
}

static unsigned int crop_rec_init()
{
    is_digic4 = is_camera("DIGIC", "4");
    is_digic5 = is_camera("DIGIC", "5");

    if (is_camera("5D3",  "1.1.3") || is_camera("5D3", "1.2.3"))
    {
        /* same addresses on both 1.1.3 and 1.2.3 */
        CMOS_WRITE = 0x119CC;
        MEM_CMOS_WRITE = 0xE92D47F0;
        
        ADTG_WRITE = 0x11640;
        MEM_ADTG_WRITE = 0xE92D47F0;
        
        ENGIO_WRITE = is_camera("5D3", "1.2.3") ? 0xFF290F98 : 0xFF28CC3C;
        MEM_ENGIO_WRITE = 0xE51FC15C;

        /* v182: ENG_DRV_OUT hook for filtering Canon main task's single-reg writes.
         * 5D3 1.2.3 _EngDrvOut = 0xFF290C80 (AJ_EngDrvOut_1xVar_to_ShadowStruct). */
        if (is_camera("5D3", "1.2.3"))
        {
            ENG_DRV_OUT = 0xFF290C80;
        }

        /* v170 zoom_lock — only 5D3 1.2.3 verified */
        if (is_camera("5D3", "1.2.3"))
        {
            PATH_SELECT_RET     = 0xFF180EFC;   /* ldmia sp!, {r4,r5,r6,pc} */
            MEM_PATH_SELECT_RET = 0xE8BD8070;
            GET_PATH_INFO       = 0xFF33BBBC;   /* stmdb sp!, {r4-r6, lr}   */
            MEM_GET_PATH_INFO   = 0xE92D4070;
        }

        is_5D3 = 1;
        crop_presets                = crop_presets_5d3;
        crop_rec_menu[0].choices    = crop_choices_5d3;
        crop_rec_menu[0].max        = COUNT(crop_choices_5d3) - 1;
        crop_rec_menu[0].help       = crop_choices_help_5d3;
        crop_rec_menu[0].help2      = crop_choices_help2_5d3;
        
        fps_main_clock = 24000000;
        /* 24p,  25p,  30p,  50p,  60p,   x5 */
        memcpy(default_timerA, (int[]) {  440,  480,  440,  480,  440,  518 }, 24);
        memcpy(default_timerB, (int[]) { 2275, 2000, 1820, 1000,  910, 1556 }, 24);
    }
    
    /* FPS in x5 zoom may be model-dependent; assume exact */
    default_fps_1k[5] = (uint64_t) fps_main_clock * 1000ULL / default_timerA[5] / default_timerB[5];
    
    printf("[crop_rec] checking FPS timer values...\n");
    for (int i = 0; i < COUNT(default_fps_1k); i++)
    {
        if (default_timerA[i])
        {
            int fps_i = (uint64_t) fps_main_clock * 1000ULL / default_timerA[i] / default_timerB[i];
            if (fps_i == default_fps_1k[i])
            {
                printf("%d) %s%d.%03d: A=%d B=%d (exact)\n", i, FMT_FIXEDPOINT3(default_fps_1k[i]), default_timerA[i], default_timerB[i]);
                
                if (i == 5 && default_fps_1k[i] != 29970)
                {
                    printf("-> unusual FPS in x5 zoom\n", i);
                }
            }
            else
            {
                int fps_p = (uint64_t) fps_main_clock * 1000ULL / default_timerA[i] / (default_timerB[i] + 1);
                if (fps_i > default_fps_1k[i] && fps_p < default_fps_1k[i])
                {
                    printf("%d) %s%d.%03d: A=%d B=%d/%d (averaged)\n", i, FMT_FIXEDPOINT3(default_fps_1k[i]), default_timerA[i], default_timerB[i], default_timerB[i] + 1);
                }
                else
                {
                    printf("%d) %s%d.%03d: A=%d B=%d (%s%d.%03d ?!?)\n", i, FMT_FIXEDPOINT3(default_fps_1k[i]), default_timerA[i], default_timerB[i], FMT_FIXEDPOINT3(fps_i));
                    return CBR_RET_ERROR;
                }
                
                /* assume 25p is exact on all models */
                if (i == 1)
                {
                    printf("-> 25p check error\n");
                    return CBR_RET_ERROR;
                }
            }
        }
    }
    
    menu_add("Movie", crop_rec_menu, COUNT(crop_rec_menu));
    menu_add("Movie", shutter_range_menu, COUNT(shutter_range_menu));
    menu_add("Movie", bitdepth_menu, COUNT(bitdepth_menu));
    menu_add("Movie", ratios_menu, COUNT(ratios_menu));
    lvinfo_add_items (info_items, COUNT(info_items));

    /* v241 — idle reassert task pro 1x3 preview V fix.
     * Bilal commit 6cdc6c419: "always check preview regs while idle". */
    task_create("preview_assert_5d3", 0x1A, 0x800, v241_idle_task, 0);

    /* v249 — EEKO te2 table data-patch idle task (1x3 X1 desqueeze, Tier 1).
     * Note: v252 logika piggybacked v v241_idle_task (NE nová task — 5D3 task
     * table limit / mlv_lite raw_rec_init compress_task assert). */
    task_create("v249_te2_assert", 0x1A, 0x800, v249_idle_task, 0);

    return 0;
}

static unsigned int crop_rec_deinit()
{
    /* B1015: nikdy nenechat kameru s vypnutým Canonovým GUI po odpojení modulu. */
    canon_gui_enable_front_buffer(1);
    return 0;
}

MODULE_INFO_START()
MODULE_INIT(crop_rec_init)
MODULE_DEINIT(crop_rec_deinit)
MODULE_INFO_END()

MODULE_CONFIGS_START()
MODULE_CONFIG(crop_preset_index)
MODULE_CONFIG(shutter_range)
MODULE_CONFIG(bitdepth)
MODULE_CONFIG(ratios)
MODULE_CONFIG(x3crop)
MODULE_CONFIG(set_25fps)
MODULE_CONFIG(framestop)
MODULE_CONFIG(frameburst)
MODULE_CONFIG(isoaverage)
MODULE_CONFIG(isoauto)
MODULE_CONFIG(isoclimb)
MODULE_CONFIG(zoomaid)
MODULE_CONFIG(b956_menu_cfg)
MODULE_CONFIG(b957_holes_cfg)
MODULE_CONFIG(b983_dec_cfg)

MODULE_CONFIG(bilal_recover_cfg)
MODULE_CONFIGS_END()

MODULE_CBRS_START()
MODULE_CBR(CBR_SHOOT_TASK, crop_rec_polling_cbr, 0)
MODULE_CBR(CBR_RAW_INFO_UPDATE, raw_info_update_cbr, 0)
MODULE_CBR(CBR_KEYPRESS, crop_rec_keypress_cbr, 0)
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()
MODULE_PROPHANDLER(PROP_LV_ACTION)
MODULE_PROPHANDLER(PROP_LV_DISPSIZE)
MODULE_PROPHANDLERS_END()
