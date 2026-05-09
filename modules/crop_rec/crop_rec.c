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
/* v200/v201 — Preview_V/H stretch sliders (per-cent of Bilal native).
 * V native = 0x0309 (777). H native = 0x0488 (1160).
 * 100 = native (baseline). >100 = stretch. Recomputes V_eff/H_eff/H4
 * for all active Bilal groups in zoom5 polling. */
static CONFIG_INT("crop.bilal_h_stretch", bilal_h_stretch, 100);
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
static enum crop_preset crop_preset = 0;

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

static int is_supported_mode()
{
    if (!lv) return 0;
    
    /* no more crashes when selecing photo mode */
    if (!is_movie_mode() || CROP_PRESET_MENU == CROP_PRESET_OFF) return 0;
    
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
                        if (value != 0x800 &&   /* not 1080p? */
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
                /* start/stop scanning line, very large increments */
                cmos_new[1] =
                (set_25fps != 0x1) ? PACK12(7,14)  :
                (set_25fps == 0x1) ? PACK12(8,14)  :
                (uint32_t) -1 ;
                
                cmos_new[6] = 0x170;    /* pink highlights without this */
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
                cmos_new[1] = PACK12(9,12); /* vertical (first|last) */
                cmos_new[2] = 0x09E;            /* horizontal offset (mask 0xFF0) */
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

static inline uint32_t reg_override_1x3(uint32_t reg, uint32_t old_val)
{
    
    switch (reg)
    {
        case 0xC0F06804:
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

static void FAST engio_write_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    extern int eeko_override;
    v191_batch_hits++;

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

static void update_patch()
{
    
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
            /* v182: install ENG_DRV_OUT hook for per-frame reg filtering */
            if (ENG_DRV_OUT)
            {
                patch_hook_function(ENG_DRV_OUT, MEM(ENG_DRV_OUT), EngDrvOut_hook, "crop_rec: v182 EngDrvOut filter");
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
                .name   = "Zoom lock",
                .priv   = &zoom_lock,
                .max    = 5,
                .choices = CHOICES("OFF", "diag", "A x5", "A x10", "B x5", "B x10"),
                .help   = "v170 PathDrive A=classifier(180dec) B=lookup(33bbbc)",
                .help2  = "diag = passive both, count hits per REW press.\n"
                          "Use diag first, then activate A or B based on logs.\n",
            },
            {
                .name   = "EEKO override",
                .priv   = &eeko_override,
                .max    = 2,
                .choices = CHOICES("OFF", "PROP zoom5", "PROP zoom10"),
                .help   = "Canon-coordinated zoom transition (real x5/x10 sensor mode).",
                .help2  = "Use with Bilal groups + V/H sliders for desqueeze in zoom5.\n",
            },
            {
                .name   = "  +Bilal g3B (4)",
                .priv   = &bilal_g3B,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v199 — main compositor 3B054/070/074/0DC NATIVE x5",
                .help2  = "Should be safe (v195 3B0DC alone OK, 3B baseline OK).\n",
            },
            {
                .name   = "  +Bilal g3A (3)",
                .priv   = &bilal_g3A,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v199 — mid compositor 3A04C/0A0/0B0",
                .help2  = "Risk: mode 10 (3A0xx 1.5x) freezed in 1x3 mode.\n"
                          "But here NATIVE x5 in already-x5 mode — should be no-op.\n",
            },
            {
                .name   = "  +Bilal g38 (8)",
                .priv   = &bilal_g38,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v199 — preview chain 38070-380A4 — DANGEROUS",
                .help2  = "Per memory: 38xxx is 5D3-INERT (writes propagate but ignored).\n"
                          "Most likely freeze culprit in v198. Test last.\n",
            },
            {
                .name   = "  +Bilal g42 (3)",
                .priv   = &bilal_g42,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v199 — YUV path 42014/4204C/42194",
                .help2  = "Memory v181: Canon overrides 42014 per-frame.\n"
                          "Polling vs Canon race likely.\n",
            },
            {
                .name   = "  +Bilal g1A (1)",
                .priv   = &bilal_g1A,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v199 — YUV resize finalize 1A00C single",
                .help2  = "Smallest group. Safe to test.\n",
            },
            {
                .name   = "  +Bilal IPIPE (3)",
                .priv   = &bilal_ipipe,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v203 — IPIPE 11354/11394/11450 polling H stretch",
                .help2  = "v203 RESULT: freeze at h_stretch=101+. ICU writes do\n"
                          "not propagate to consumer cascade. Use bilal_preview_h\n"
                          "(path B) instead for cascade-coherent stretch.\n",
            },
            {
                .name   = "  +Preview_H RAM (B)",
                .priv   = &bilal_preview_h,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v204 — modify Preview_Control[5][1] @ 0x01E81C88 in RAM",
                .help2  = "v204 RESULT: cascade WORKS but freeze at 101+ (HW safety).\n"
                          "Same threshold as path A. Use bilal_lv_dest instead.\n",
            },
            {
                .name   = "  +LV dest 4210 (v205)",
                .priv   = &bilal_lv_dest,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v205 — LV destination buffer 04210/04214 H stretch",
                .help2  = "v205 RESULT: writes propagate (no freeze) ALE jen YUV.\n"
                          "Tedy chroma-only path, ne display master.\n",
            },
            {
                .name   = "  +FB 8548 (v206)",
                .priv   = &bilal_fb_8548,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v206 — 0xC0F08548 FB scaler H stretch",
                .help2  = "Native runtime 0x0F6F1854. Untested candidate.\n"
                          "ROM table @ 0xEB5D60. Possibly LCD framebuffer config.\n",
            },
            {
                .name   = "  +LCD B074 (v206)",
                .priv   = &bilal_lcd_b074,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v206 — 0xC0F0B074 LCD compositor H stretch",
                .help2  = "v206 RESULT: writes lost race vs Canon 42Hz WBITG.\n"
                          "B074 = WBITG WB integer, ne display master.\n",
            },
            {
                .name   = "  +D014 LCD (v207)",
                .priv   = &bilal_d014,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v207 — 0xC0F0D014/D01C LCD scanout candidates",
                .help2  = "Init values D014=0x000D0270 H=624 + D01C=0x000D0288 H=648.\n"
                          "Untried 0xC0F0Dxxx range, possibly LCD scanout master.\n",
            },
            {
                .name   = "  +RAM Dump (v208)",
                .priv   = &bilal_dump,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v208 — Dump Preview_Control + Preview state + mode-table[2]",
                .help2  = "Reads 0x01E81C70/A80, 0x01E4C2DC into v208_pc/ps/mt arrays.\n"
                          "No MMIO write. cam_dump must add readers for these vars.\n",
            },
            {
                .name   = "  +Coherent H (v210)",
                .priv   = &bilal_coherent_h,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v210 — Coherent H stretch (FROZEN @ h=110)",
                .help2  = "Cascade WORKS (11354/94 stretched) but Canon flipl\n"
                          "PSA80[0] z 5 na 1 = mode_idx safety classifier fired.\n"
                          "Use v211 lock5 instead.\n",
            },
            {
                .name   = "  +Coherent+Lock5 (v211)",
                .priv   = &bilal_lock5,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v211 — Coherent H + force PSA80[0]=5 (RESULT: 1 frame YUV → freeze)",
                .help2  = "Race partial win (1 frame visible) but classifier still triggered.\n"
                          "Try v212 uniform zoom (preserves H/V ratio).\n",
            },
            {
                .name   = "  +Uniform Zoom (v212)",
                .priv   = &bilal_uniform,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v212 — Proportional H+V stretch (ratio FALSIFIED)",
                .help2  = "Even uniform 1.5 ratio FREEZES. Safety NOT ratio-based.\n"
                          "Try v213 preview_state TRUE source modification.\n",
            },
            {
                .name   = "  +Pstate Src (v213)",
                .priv   = &bilal_pstate_src,
                .max    = 1,
                .choices = CHOICES("OFF", "ON"),
                .help   = "v213 — Modify preview_state[+0x15C] = TRUE H source",
                .help2  = "EEKO computes Preview_Control[+0x30] = piVar1[0x57] = "
                          "preview_state[+0x15C] @ 0x01E81BDC.\n"
                          "Modify deepest source. + Preview_Control + mode_idx lock.\n",
            },
            {
                .name   = "  Bilal H stretch %",
                .priv   = &bilal_h_stretch,
                .min    = 100,
                .max    = 200,
                .unit   = UNIT_DEC,
                .help   = "Preview_H stretch (100=native 0x0488, 150=1.5x desqueeze)",
                .help2  = "Recomputes H_eff for ALL active Bilal groups in zoom5.\n"
                          "For visible stretch, enable g3B + g38 + g42 (all three).\n",
            },
            {
                .name   = "  Bilal V stretch %",
                .priv   = &bilal_v_stretch,
                .min    = 90,
                .max    = 130,
                .unit   = UNIT_DEC,
                .help   = "Preview_V stretch (100=native 0x0309). Tune bottom alignment.",
                .help2  = "Bottom pink lemy at 100% suggest V slightly less than HW expects.\n"
                          "Try 102-105 to fill bottom strip.\n",
            },
            {
                .name   = "  Bilal V pad",
                .priv   = &bilal_v_pad,
                .min    = -16,
                .max    = 32,
                .unit   = UNIT_DEC,
                .help   = "Additive pad for all (V+x) constants in Bilal formula.",
                .help2  = "Adjusts +6/+9/+a/+7 offsets uniformly. 0 = native Bilal.\n",
            },
            {
                .name   = "  Bilal H pad",
                .priv   = &bilal_h_pad,
                .min    = -64,
                .max    = 128,
                .unit   = UNIT_DEC,
                .help   = "Additive pad for all H/H4 trailing constants.",
                .help2  = "Adjusts +57/+4f/+07/+05/+06 offsets uniformly. 0 = native.\n",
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
    
    if (ratios == 1) menu_set_str_value_from_script("RAW video", "Aspect ratio", "2.39:1", 5);
    if (ratios == 2) menu_set_str_value_from_script("RAW video", "Aspect ratio", "2.35:1", 6);
    if (ratios == 3) menu_set_str_value_from_script("RAW video", "Aspect ratio", "16:9", 10);
    
    /* We don´t want this when in photo mode I assume */
    if (!is_movie_mode()) return 0;
    
    /* let´s automate liveview start off setting */
    if (CROP_PRESET_MENU == CROP_PRESET_CENTER_Z || CROP_PRESET_MENU ==  CROP_PRESET_33K)
    {
        info_led_on();
        gui_uilock(UILOCK_EVERYTHING);
        set_lv_zoom(5);
        gui_uilock(UILOCK_NONE);
        info_led_off();
    }
    
    if (CROP_PRESET_MENU)
    {
        if (is_supported_mode())
        {
            if (!patch_active || CROP_PRESET_MENU != crop_preset || is_5D3)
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


/* when closing ML menu, check whether we need to refresh the LiveView */
static unsigned int crop_rec_polling_cbr(unsigned int unused)
{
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
                 && (bilal_g3B || bilal_g3A || bilal_g38 || bilal_g42 || bilal_g1A || bilal_ipipe || bilal_preview_h || bilal_lv_dest || bilal_fb_8548 || bilal_lcd_b074 || bilal_d014 || bilal_dump || bilal_coherent_h || bilal_lock5 || bilal_uniform || bilal_pstate_src || bilal_full_z5)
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
    
    /* also check at startup */
    static int lv_dirty = 1;
    
    
    int menu_shown = gui_menu_shown();
    if (lv && menu_shown)
    {
        lv_dirty = 1;
    }
    
    if (!lv || menu_shown || RECORDING_RAW)
    {
        /* outside LV: no need to do anything */
        /* don't change while browsing the menu, but shortly after closing it */
        /* don't change while recording raw, but after recording stops
         * (H.264 should tolerate this pretty well, except maybe 50D) */
        return CBR_RET_CONTINUE;
    }
    
    if (lv_dirty)
    {
        /* do we need to refresh LiveView? */
        if (crop_rec_needs_lv_refresh())
        {
            /* let's check this once again, just in case */
            /* (possible race condition that would result in unnecessary refresh) */
            msleep(500);
            if (crop_rec_needs_lv_refresh())
            {
                info_led_on();
                gui_uilock(UILOCK_EVERYTHING);
                int old_zoom = lv_dispsize;
                set_zoom(lv_dispsize == 1 ? 5 : 1);
                set_zoom(old_zoom);
                gui_uilock(UILOCK_NONE);
                info_led_off();
            }
        }
        lv_dirty = 0;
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
    
    if ((CROP_PRESET_MENU == CROP_PRESET_CENTER_Z || CROP_PRESET_MENU ==  CROP_PRESET_33K) && lv_dispsize == 1)
    {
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
    
    return 0;
}

static unsigned int crop_rec_deinit()
{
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
