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
#include "crop_rec_tapi.h"
#define CROP_DIAG_IMPL
#include "crop_diag.h"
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
CONFIG_INT("crop.preset", crop_preset_cfg, 1);   /* saved choice of the old Presets menu */
int crop_preset_index = 1;                        /* EFFECTIVE preset (read by crop_rec and mlv_lite), set by cm_sync() */
static CONFIG_INT("crop.shutter_range", shutter_range, 0);
static CONFIG_INT("crop.ratios", ratios_cfg, 1);
static int ratios = 1;                            /* effective value */
static CONFIG_INT("crop.x3crop", x3crop, 0);
static CONFIG_INT("crop.zoomaid", zoomaid, 0);
static CONFIG_INT("crop.set_25fps", set_25fps_cfg, 0);
static int set_25fps = 0;                         /* effective value */
int crop_rec_ratio(void);   /* 1x3 geometry key; defined at cm_geo (Crop mood) */
/* 25p: Crop mood 1x1 frame rate 25 inside Canon 1080p 23.976 (own sensor timers; the Canon 25p menu is not used).
 * Description and selection at cm_25p_ok (Crop mood section). crop_p25 = APPLIED at the last LV start / zoom
 * (update_patch, like crop_preset): 0 = 23.976 (unchanged), 3 = 1x1 33K A 480 / B 2000 + readout 1712 rows;
 * crop_p25_req = requested value (cm_sync).
 * 1x3 25p was removed (stripes and ERR70); the 25x tables (cm_57w25 / cm_57h25 / cm_p13_25) remain only to name old clips
 * (crop_mood_13_name). Notes on that mode: exact 25.000 fps (MLV 25000/1000) needs A*B = 960 000 at 24 MHz. The 24p geometry
 * (0x962) cannot reach exactly 25 (A <= 367 or window < 3.98 ms) => like the old crop_rec "set 25fps": readout 6804 0x08F8
 * (2296 rows), Canon HEAD3 0x8F8, CMOS[1] start 8; timers A 384 (24p 385, -1 tick) / B 2500 => RAW end -> VD 204 rows x 16 us
 * = 3.264 ms (24p 3.176 measured); lvfix has its own set for 0x08F8011B (descriptor lm_1x3_25: DEV 2138 / SSLT 2144 /
 * 08184 2181 / HEAD3 0x8C6 = RAW - 50 as in 24p). Recording (mlv_lite from raw_info): 2.46 => 1832 x 2234 (5496 x 2234),
 * 16:9 => 1320 x 2228 (3960 x 2228, centered as in 24p). */
int crop_p25 = 0, crop_p25_req = 0;
#define P25_33K_A   480                       /* 1x1 33K: 480 x 2000 = 960 000 => exactly 25.000 fps (A >= A_min 472) */
#define P25_33K_B   2000
/* 1x1 33K: 6804 hi = HEAD3 (24p 0x76A = 1898 => 186 rows cut at the bottom, recording kept in place via crop_rec_ycut) */
#define P25_33K_HI  1712
static CONFIG_INT("crop.framestop", framestop, 0);
static CONFIG_INT("crop.frameburst", frameburst, 0);
/* Dual ISO in all modes. dual_iso.mo (stock core module) patches the iso1 field (bits 4..7) of the CMOS[0] word in the RAM
 * table 0x40452C72 (9 ISOs x 30 B); Canon reads the SAME entry in 1080p (CMOS[1] 0x800), 720p (0xBC2) and x5 (0xA89; Canon
 * overwrites only [1]/[2]/[6]) (measured with adtg: pc ff4f7284 addr 0x40452CEA) => dual ISO reaches the sensor in every LV mode.
 * crop_diso_lv 0 (default) = preview with ONE ISO (iso1 = iso2 = Canon ISO) outside recording, dual from mlv_lite PREPARING
 * until STOPPED (black level in PREPARING and all recorded frames are dual as with stock); 1 = always dual (stock).
 * crop_diso_tb 1 = Timer B = 3 mod 4 (frame rows = TimerB+1 divisible by 4 => the 2+2 line pattern does not shift between
 * frames; Bilal 116abc38c, a1ex: 5D3 25p OK), only for presets that write Timer B themselves, not in Crop mood 1x1 (REC blocked).
 * Line fix is always on (the "Stock" choice was removed; stock behaviour in 3x3 = Expo > Dual ISO > 3x3 modes OFF). */
static CONFIG_INT("crop.diso_lv", crop_diso_lv, 0);   /* read by the debug kit via crop_get_diag */
static const int crop_diso_tb = 1;   /* constant (the old config key crop.diso_tb is ignored) */
/* seen = the last CMOS[0] has iso1 != iso2 and flag 3 (dual_iso active) */
static volatile int crop_diso_seen = 0, crop_diso_c0 = -1, crop_diso_prep = 0, crop_diso_prep_t = 0;
/* counters: lists with a single ISO (preview), dual (REC), recovery ISO restored after isoauto/isoclimb; Timer B adjusted + last value */
static volatile int crop_diso_n1 = 0, crop_diso_nd = 0, crop_diso_nk = 0, crop_diso_tbn = 0, crop_diso_tbv = 0;
extern volatile int crop_cm_norec;   /* defined at cm_sync */
/* Crop mood 3x3 / OFF (crop_rec without a preset => no hooks): with Dual ISO enabled only the CMOS hook (CMOS[0] single ISO
 * outside recording) and the ENGIO hook (native Timer B = 3 mod 4) are installed, not ADTG. crop_diso_3x3 (Expo > Dual ISO > 3x3 modes):
 * 1 = yes (default), 0 = stock behaviour (stock dual ISO, striped preview, native Timer B). patch_active 2 = only these 2 hooks;
 * switching it in LV is picked up by the polling (update_patch, like Dual ISO on/off). */
static CONFIG_INT("crop.diso_3x3", crop_diso_3x3, 1);   /* reported to the kit log via crop_get_diag */
extern WEAK_FUNC(ret_0) int dual_iso_is_enabled();
/* hkerr = hook install error */
/* counters: 3x3 dual ISO hook installs, native Timer B adjusted */
static volatile int crop_diso_hkn = 0, crop_diso_tbnat = 0, crop_diso_hkerr = 0;
static CONFIG_INT("crop.isoaverage", isoaverage, 0);
static CONFIG_INT("crop.isoclimb", isoclimb, 0);
static CONFIG_INT("crop.presets", presets, 0);

CONFIG_INT("crop.isoauto", isoauto, 0); /* to be read in mlv_lite.c */
CONFIG_INT("crop.bitdepth", bitdepth_cfg, 0);   /* default 14 bit; the old default 4 = 12 bit analog silently gave 12 bit after a lost config */
int bitdepth = 0; /* effective value (cm_sync). non static or it can't be read in mlv_lite.c. See definitions bottom of raw.h */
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
    "mv1080p 39fps",   /* formerly 40 fps: timer B 1512 -> 1551 (38.977 fps) removed the HEAD errors (late START) */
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

static int is_supported_mode_calc(void)
{
    if (!lv) return 0;
    
    /* no more crashes when selecing photo mode */
    if (!is_movie_mode() || CROP_PRESET_MENU == CROP_PRESET_OFF) return 0;
    
    /* workaround getting below cams working with focus aid */
    static int last_hs_aid = 0;
    if (!get_halfshutter_pressed()) last_hs_aid = get_ms_clock();
    if (get_ms_clock() - last_hs_aid > 300 && get_halfshutter_pressed() && is_5D3 && !RECORDING && CROP_PRESET_MENU != CROP_PRESET_33K &&
        (zoomaid == 0x1 || zoomaid == 0x2))
        return 0;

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
/* 1x3 5.7K compression errors = late START relative to VD. In the STOP->START window the SIO hooks run (adtg 107-111 +
 * cmos 43-47 us/frame, measured) and the engio hook; each calls is_supported_mode (2x get_ms_clock with 64-bit division,
 * half-shutter, is_movie_mode ...) and the time measurement (2x get_us_clock). During REC the mode does not change and the
 * half-shutter branch applies only outside REC => the result is computed once per REC (hook outputs bit-identical).
 * Measured A/B (8 clips 5.7K 14 bit, 1614 frames): ADTG hook 51-55 vs 115-123 us/frame, Canon window 2116-2123 vs
 * 2390-2473 us, phase p99 2325-2359 vs 2627-2796 (limit 2700-2800), windows >= 2900 us 0 vs 40, compression errors in
 * 0/4 vs 1/4 clips; 4.1K 0/0 => always on. */
static int sup_rec = -1, sup_was_rec = 0;
static int is_supported_mode()
{
    if (!RECORDING) { sup_was_rec = 0; sup_rec = -1; return is_supported_mode_calc(); }
    if (!sup_was_rec) { sup_was_rec = 1; sup_rec = -1; }
    if (sup_rec < 0) sup_rec = is_supported_mode_calc();
    return sup_rec;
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
/* x1 modes only, whatever lv_dispsize says */
static inline int get_x1_mode_index()
{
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

static inline int get_video_mode_index()
{
    return (lv_dispsize > 1) ? 5 : get_x1_mode_index();
}

/* Mode index of the engio list being patched. The x1 presets are applied only to a 1080p / 720p list (engio_vidmode_ok), but
 * lv_dispsize may still say x5 when Canon sends it (LiveView restarted while magnified): the x5 column then gave 5.8K the
 * height of the x5 mode (1320 instead of 3870 rows) and LiveView stayed in that mixed mode [measured]. */
static int __attribute__((noinline)) get_list_mode_index()
{
    return (crop_preset == CROP_PRESET_CENTER_Z || crop_preset == CROP_PRESET_33K) ? get_video_mode_index() : get_x1_mode_index();
}
volatile uint32_t crop_lz_n = 0;   /* x1 mode lists patched while lv_dispsize still said x5 / x10 (read by lvtest) */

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
    : max_resolutions[crop_preset][get_list_mode_index()];
    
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

/* dual ISO "dual now" = option Always dual, recording (RECORDING) or mlv_lite PREPARING (10 s timeout in case STOPPED never comes) */
static inline int crop_diso_dual_now(void)
{
    if (crop_diso_lv || RECORDING) return 1;
    return crop_diso_prep && (uint32_t)(get_ms_clock() - crop_diso_prep_t) < 10000u;
}
static inline int crop_diso_scan(uint16_t *b)   /* CMOS[0] of Canon's original list (with the dual_iso patch), -1 = list without reg 0 (state unchanged) */
{
    for (int n = 0; n < 64 && *b != 0xFFFF; b++, n++)
        if ((*b >> 12) == 0)
        {
            int c0 = *b & 0xFFF;
            crop_diso_c0 = c0;
            crop_diso_seen = ((c0 & 0xF) == 3 && ((c0 >> 4) & 0xF) != ((c0 >> 8) & 0xF)) ? 1 : 0;
            return c0;
        }
    return -1;
}
static inline int crop_diso_single(int v) { return (v & 0xF0F) | ((v >> 4) & 0x0F0); }   /* iso1 = iso2 (Canon ISO) */
/* outside the normal hook path (x5/x10 zoom from 1x3, focus aid, other mode): only CMOS[0] single ISO in our own copy of the list; never in photo mode */
static void FAST crop_diso_only(uint32_t *regs, int c0)
{
    if (c0 < 0 || !crop_diso_seen || !is_5D3 || !lv || !is_movie_mode() || crop_diso_dual_now()) return;
    static uint16_t dcp[64];
    uint16_t *b = (uint16_t *)regs[0]; int n = 0;
    for (; n < 63 && b[n] != 0xFFFF; n++) dcp[n] = ((b[n] >> 12) == 0) ? (uint16_t)crop_diso_single(b[n]) : b[n];
    if (b[n] != 0xFFFF) return;   /* longer list => leave it to Canon */
    dcp[n] = 0xFFFF;
    regs[0] = (uint32_t)dcp; crop_diso_n1++;
}

/* CENTER_Z variants with a wider / taller readout (UHD / 4K / 3K); description at reg_override_zoom_fps */
typedef struct { uint16_t lo, a, b, hi, cm1, cm2, ina, wx1, wy1; } czw_t;   /* wx1/wy1 = x5 window (4 px / RAW rows): recording center - (299 / 792) / 2 */
static const czw_t czw_tab[4] = {
    { 0 },                                                                      /* 0 = 3.5K CENTER_Z (unchanged) */
    /* cm1 0x309 -> 0x2C9 (see below the table) */
    /* 1 UHD: W 4000, 23.976 fps; recording columns 152..3991 (center 2072) x rows 60..1595 (center 828) */
    { 0x20B, 547, 1830, 0x63E, PACK12(9, 11), 0x08E, 0x3E7, 368, 432 },
    /* UHD 2.39 (hi 0x683, 1604 rows) gave corrupted frames (error -3 in 16/416 frames at 14 bit, 100/819 at 12 bit): after HEAD3
     * only 163 rows (3.72 ms) => the stream of the next frame starts 2.8-3.1 ms after STOP, slurp ch4 needs 2.0-3.75 ms => ch4
     * loses its start. Readout shortened at the bottom: 6804 hi + HEAD3 0x683 -> 0x63E together (like k5_cut, measured)
     * => gap 5.29 ms, recording 3840x1536 (2.50:1 = upstream UHD 1:1); A, B, CMOS, IN-A, HEAD4 unchanged; x5 window
     * wy1 466 -> 432 on the recording center. */
    /* cm1 0x309 -> 0x2C9 */
    /* 2 4K:  W 4256, 23.974 fps; recording columns 152..4247 (center 2200) x rows 60..1569 (center 815) */
    { 0x22B, 577, 1735, 0x624, PACK12(9, 11), 0x07E, 0x427, 400, 418 },
    /* 3 3K 1.60: W 3232, 23.980 fps; recording center row 1020 > prepro limit => window y 544..1336 (HEAD4) */
    { 0x1AB, 448, 2234, 0x7BE, PACK12(8, 13), 0x0BE, 0x327, 272, 544 },
};
int crop_czw = 0, crop_czw_req = 0;   /* applied / requested CENTER_Z variant (read by lvfix and its config log line) */
/* The whole image turned green when light fell just below the image: the CMOS[1] window of 4K / UHD (PACK12(9,12) = 0x309)
 * ended later than the readout => light on the unread rows shifts the RAW black level. Measured (A/B, lamp below the image)
 * 0x309: black 4K 1633-1635, UHD 1596/1611, LCD U/V -59/-29; 0x2C9 (B one step shorter = window ends at the readout):
 * 2047 in 5/5, LCD neutral. This changes a sensor input only; readout / timers unchanged.
 * 3K 1.60 (0x348) and 3.5K (0x309, not tested with light) are unchanged. */
/* 3.5K 2.20: a 3.5K recording taller than C35_HCEN does not fit CENTERED into the Centre area (rows 60..1729) and at the
 * same time into the end of the 1803 readout (row 1659) => the whole 3.5K family (Centre / Full)
 * reads as 1803 (c35_cut) => mlv_lite max 1600 rows, recording always rows 60..1659 regardless of Preview.
 * No new readout set: 6804 0x067E01EB + HEAD3 0x67E = readout 1803 (measured). Applied before the LV restart (like crop_czw). */
#define C35_HCEN 1530   /* = 2 * (1659 - 894.5) + 1: center of the Centre area 60..1729, end of the 1803 readout at row 1659 */
static int crop_c35t = 0, crop_c35t_req = 0;   /* applied / requested (1 = 3.5K taller than C35_HCEN) */
extern int crop_x5_w, crop_x5_w_req, crop_x5_rec, crop_x5_rec_req;   /* defined at reg_override_zoom_fps_33k */
/* readout set / crop / variant waits for the LV restart; also the 3.5K 2.20 readout */
static inline int cm_x5_pend(void)
{
    return crop_x5_w != crop_x5_w_req || crop_x5_rec != crop_x5_rec_req || crop_czw != crop_czw_req || crop_c35t != crop_c35t_req;
}
static inline int cz_x0set(int w) { return w == 1905 || w == 1545 || w == 2031; }   /* lvfix CENTER_Z sets UHD / 3K / 4K Full (applied crop_x5_w) */
static inline const czw_t *czw_cur(void) { return (crop_czw >= 1 && crop_czw <= 3 && video_mode_fps == 24) ? &czw_tab[crop_czw] : 0; }
/* AD0: width of the Canon x5 black / gain block 37AB8 = readout width (IN-A) in the 1x1 modes whose readout != 3744.
 * [measured]: the native x5 init list sets C0F37AD0 = 0x056303A7 (W 3744) in ALL
 * modes, but 33K reads 3424 and UHD 4000 (IN-A 38024 above = readout) => that block adds horizontal rows + a pedestal; RAW (tap 0x10) clean;
 * visible in the Centre preview during REC at low bit depth (push x128). 37AD0 = IN-A (as natively: x1 0x05250207 = IN-A, 3.5K 3744 = IN-A)
 * => LCD rows 117 / 104 -> 6 / 7, RAW unchanged (0 incomplete frames, black 2047) [measured: 2.8K 2.39 + UHD 2.50]. The other width
 * registers (HIV 08188..08434, 081DC, Hivshd H table width, statistics 37A70/37B8C) had no effect [measured] => not written.
 * Only native Centre (crop_x5_w 0), x5, 33K and the CENTER_Z read-out variants UHD / 4K (W 4256) / 3K 1.60 (W 3232) [measured: 4K rows V 264 -> 8,
 * 3K 1.60 263 -> 8, RAW OK]; 3.5K (variant 0, W 3744) keeps the native value.
 * Written synchronously in engio_write_hook: substitution in Canon's list (native value only) + direct lazy write (Canon does not rewrite
 * 37AD0 at every restart); leaving these modes in x5 writes the native value back once. crop_ad0_n: [0] lists with 37AD0 [1] substituted [2] direct. */
volatile uint32_t crop_ad0_n[3];
static int ad0_dirty = 0;
static inline uint32_t ad0_tgt(void)   /* 37AD0 target, 0 = native */
{
    if (!is_5D3 || lv_dispsize != 5 || crop_x5_w) return 0;
    if (crop_preset == CROP_PRESET_33K) return 0x05630357u;
    /* czw_cur: variants 1-3 only (3.5K = 0) */
    if (crop_preset == CROP_PRESET_CENTER_Z) { const czw_t *c = czw_cur(); if (c) return (0x563u << 16) | c->ina; }
    return 0;
}
extern int kib_notice(const char *txt) __attribute__((weak));   /* lvplay: product notice (yellow, centred, 3 s in live LV); 0 = not shown now */
/* user-facing message; developer messages stay NotifyBox */
static void prod_note(int ms, const char *txt) { if (!kib_notice || !kib_notice(txt)) NotifyBox(ms, "%s", txt); }
static void ad0_apply(uint32_t *buf)   /* engio_write_hook, once per Canon list */
{
    const uint32_t t = ad0_tgt();
    if (!t) {
        if (ad0_dirty && lv_dispsize == 5 && (uint32_t)shamem_read(0xC0F37AD0u) != 0x056303A7u) { EngDrvOutLV(0xC0F37AD0u, 0x056303A7u); crop_ad0_n[2]++; }
        ad0_dirty = 0; return;   /* outside x5 Canon's mode init writes its own value */
    }
    for (uint32_t *b = buf; *b != 0xFFFFFFFFu; b += 2)
        if (b[0] == 0xC0F37AD0u) {
            crop_ad0_n[0]++;
            if (b[1] == 0x056303A7u) {
                b[1] = t;
                crop_ad0_n[1]++;
            }
            break;
        }
    if ((uint32_t)shamem_read(0xC0F37AD0u) != t) { EngDrvOutLV(0xC0F37AD0u, t); crop_ad0_n[2]++; }
    ad0_dirty = 1;
}
static void FAST cmos_hook_body(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    int diso_c0 = crop_diso_scan((uint16_t *) regs[0]);   /* dual ISO */
    /* make sure we are in 1080p/720p mode */
    if (!is_supported_mode())
    {
        /* looks like checking properties works fine for detecting
         * changes in video mode, but not for detecting the zoom change */
        crop_diso_only(regs, diso_c0);   /* dual ISO */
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
        crop_diso_only(regs, diso_c0);   /* dual ISO: x5/x10 zoom from 1x3 etc. => single-ISO preview */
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
                (set_25fps == 0x1) ? PACK12(8,14) :
                PACK12(7,14);
                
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
                {   const czw_t *c = czw_cur(); if (c) { cmos_new[1] = c->cm1; cmos_new[2] = c->cm2; } }   /* UHD / 4K / 3K 1.60 */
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
            prod_note(3000, "Turn off autoiso if using iso climb");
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
    /* meaningless with dual ISO (overwrites the whole CMOS[0]) */
    if ((isoaverage == 1 || isoaverage == 2) && lv_dispsize != 10 && !frameburst && !crop_diso_seen)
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
    if ((isoaverage == 3 || isoaverage == 4) && lv_dispsize != 10 && !crop_diso_seen)   /* not with dual ISO */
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

    /* dual ISO: single ISO outside recording (preview), dual during recording; isoauto/isoclimb must not overwrite the recovery ISO (iso1 field from the
     * dual_iso table) */
    if (diso_c0 >= 0 && crop_diso_seen && is_movie_mode())
    {
        if (crop_diso_dual_now())
        {
            if (cmos_new[0] != -1) { cmos_new[0] = (cmos_new[0] & 0xF0F) | (diso_c0 & 0x0F0); crop_diso_nk++; }
            crop_diso_nd++;
        }
        else
        {
            cmos_new[0] = crop_diso_single(cmos_new[0] != -1 ? cmos_new[0] : diso_c0);
            crop_diso_n1++;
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

volatile int crop_ps_off = -1;   /* PSFIX: PowerSave OFF line of the last mode list (read-only for logs) */
static void FAST adtg_hook_body(uint32_t* regs, uint32_t* stack, uint32_t pc)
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
        /* PSFIX: PowerSave OFF = wake-up of the sensor's analog chain. In the 1x3 family by Canon's NATIVE rule (ROM FF4F7C18): Frame - (360000 / timer A) / 10
         * - 1 = 36000 TG clocks (~1.5 ms) before the frame. Upstream fps_timer_b - 5 (~80 us in 1x3) left the black unsettled at the top of the frame: 10.5 s
         * after every LV start with a cold sensor the RAW black of the top rows (left OB too) jumped by +150 DN, with Dual ISO a magenta preview [measured:
         * Canon rule 3/3 clean (OB -5..-9 DN, 30 s), fps_timer_b - 5 2/2 jump +143 / +161 DN]. Only the repaired mode (1x3 / anamorphic); other presets keep
         * fps_timer_b - 5; if the power-save window would be shorter than 8 lines (readout too close to the frame), fps_timer_b - 5 stays. The lists go out
         * only at LV start (Canon cmd 4). */
        int ps_off = fps_timer_b - 5;
        if (crop_preset == CROP_PRESET_1x3 || crop_preset == CROP_PRESET_anamorph_fullres) {
            const int ta = (int)(shamem_read(0xC0F06008) & 0xFFFF) + 1;   /* timer A (385 in 5.7K 1x3) */
            const int c = fps_timer_b - (360000 / (ta > 0 ? ta : 1)) / 10 - 1;
            if (c > readout_end + 1 + reg_timing1 + 8) ps_off = c;
        }
        crop_ps_off = ps_off + reg_timing2;
        adtg_new[8]  = (struct adtg_new) {6, 0x8179, nrzi_encode(ps_off + reg_timing2) }; /* PowerSaveTiming OFF (5D3/6D/700D) */
        adtg_new[9]  = (struct adtg_new) {6, 0x8197, nrzi_encode(ps_off + reg_timing2) }; /* PowerSaveTiming OFF (5D3) */
        
        /* PowerSaveTiming ON? (700D); 2 units below the "ON" timing from above */
        adtg_new[10] = (struct adtg_new) {6, 0x82B6, nrzi_encode(readout_end - 1 + reg_timing6) };
        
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

/* Measurement for lvfix: cost of the ADTG/CMOS hooks in the STOP->START window and whether the serial lists change during REC.
 * st[]: 0 adtg calls, 1 adtg words, 2 adtg list same as the last one (key = orig. pointer + cs), 3 changed, 4 adtg us,
 *       5 cmos calls, 6 cmos words, 7 cmos same, 8 cmos changed, 9 cmos us, 10 first changed key (ptr), 11 version. Only during RECORDING.
 * The time (get_us_clock), the CMOS list hash and even the counters st[0..3] run only with the debug kit; without it st[]
 * stays still (only the kit log reads it). */
extern volatile int __attribute__((weak)) lvfix_dbgkit;
#define CR_DBGKIT (&lvfix_dbgkit && lvfix_dbgkit)
static uint32_t sio_st[12] = { [11] = 8 };   /* [2] = cache hit, [3] = miss (ADTG) */
static uint32_t sio_key[32], sio_sum[32];
uint32_t * crop_rec_sio_stats(void) { return sio_st; }
/* Cache of the adtg_hook output. Measured: the hook costs ~446 us per frame DIRECTLY in the STOP->START window (9 calls)
 * and its output lists do NOT change during REC (0 changes out of 3258) => for an identical input (key = Canon pointer + cs,
 * FNV hash of the words) return the stored output and only repeat the side effect (rewrite of the blanking registers in the
 * original list, needed by the indicators). Otherwise a full computation.
 * During RECORDING always (outside REC see crop_aclive below); the cache is cleared at every REC start. */
#define AC_N 32   /* capacity 32 outside REC (measured), 16 during REC */
#define AC_W 96
static uint32_t ac_key[AC_N], ac_in[AC_N], ac_len[AC_N], ac_out[AC_N][AC_W], ac_used = 0, ac_rec = 0;
/* The cache outside REC is controlled by lvfix via crop_aclive (no menu, no CONFIG): 1 in 1x3 outside REC, otherwise 0;
 * the phase after 20 s only for the lvfix log. Reason (measured): the window outside REC is 2.7-3.3 ms, the lag (pyramid
 * 3-9/s) appears when the max per second is ~100 us higher; this hook costs ~340-446 us outside REC directly in the window.
 * Default 0 = original behaviour (cache only during REC). */
volatile int crop_aclive = 0;
/* outside REC: hits / full computations / check mismatches (exported for the lvfix log) */
volatile uint32_t crop_ac_lhit = 0, crop_ac_lmiss = 0, crop_ac_mism = 0;
/* reasons of full computations outside REC (new key / full cache / changed content / long list) + flushes (crop_ac_fl) for the lvfix log.
 * Measured A/B of the capacity: 16 slots => "full" 237 / 1483 / 431 in some phases, 32 => 0 in 6/7 phases => capacity 32 outside REC.
 * (The repeated pyramid after the menu is not caused by a full cache: expensive phases occur with 32 slots and without full
 * computations; the pyramid in those phases comes from player sessions.) */
volatile uint32_t crop_ac_mnew = 0, crop_ac_mfull = 0, crop_ac_mchg = 0, crop_ac_mlong = 0, crop_ac_fl = 0;
/* LRU (constant): the cache never evicted - after a flush (LV restart,
 * preset switch: gap > 300 ms) the LV start-up lists (35-57 new keys) filled all 32 slots and the steady lists (~12 keys) then missed for good:
 * [measured: 720p HFR] windows with 15-34 % full computations had 91-97 % of them "full cache" and 0 flushes => START +100..+250 us, PL1 690-900.
 * CONSTANT: outside REC a miss with a full cache replaces the least recently used slot (stamp per hit / store); crop_ac_evict counts the
 * replacements. [measured: 59.94 + 48]: steady full computations 22-28 % -> 0 %, STOP->START -130..-175 us, 48 PL1 838-867 -> 987-995, only 5-7 evictions
 * per LV restart, 0 mismatches. During REC nothing changes (cap 16, cleared at every REC start). */
volatile uint32_t crop_ac_evict = 0;
static uint32_t ac_use[AC_N], ac_tick = 0;   /* LRU stamps (outside REC) */
#define ac_live crop_aclive
#define ac_lhit crop_ac_lhit
#define ac_mism crop_ac_mism
/* The menu item "ADTG cache outside REC" was removed; the outside-REC cache logic always runs, gated by crop_aclive (set by lvfix). */
/* Cache also OUTSIDE REC (originally an A/B switch "ADTG cache outside REC", crop.aclive, default OFF = original behaviour).
 * STOP->START window outside REC: the 1x3 preview needs ~2.65 ms against a threshold of ~2.7 ms; this hook takes ~446 us in
 * it vs ~107 us with the cache => during REC there is margin, outside REC there is not => after REC a little extra load
 * (SD, AE/WB after the mlv_lite unhack) is enough and every 2nd frame drops (lag until the next REC).
 * The output also depends on state OUTSIDE the input list (preset, zoom, auto ISO, and the readout end C0F06804 + timers A / B, from which
 * the power-save and readout timing are computed: they settle a moment after a mode change) => a change = empty cache; ML menu open
 * = always a full computation; gap > 300 ms between calls (LV restart, Canon menu, zoom) = empty cache; transition
 * REC <-> outside REC = empty cache.
 * Check: every 128th hit outside REC does a full computation and compares it with the stored output (ac_mism = mismatches
 * => lvfix log); only with the debug kit (mism was always 0 in measurements; without the check fewer full computations in the window). */
static uint32_t ac_sig = 0, ac_last_ms = 0, ac_vchk = 0;
static uint32_t ac_tsig = 0, ac_tms = 0;   /* readout end and timers, read once per frame */
volatile uint32_t crop_ac_mmv[2] = { 0 };   /* last check mismatch (kit only): stored / recomputed ADTG word */
static void FAST adtg_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    if (!RECORDING && !ac_live) { ac_rec = 0; adtg_hook_body(regs, stack, pc); return; }
    int vk = -1;
    const uint32_t cap = RECORDING ? 16u : AC_N;   /* capacity: 16 during REC, AC_N outside REC */
    if (!RECORDING) {
        uint32_t now_ms = get_ms_clock(), gap = now_ms - ac_last_ms; ac_last_ms = now_ms;
        uint32_t sig = (uint32_t)crop_preset ^ ((uint32_t)lv_dispsize << 8) ^ ((uint32_t)isoauto << 12) ^ ((uint32_t)lens_info.raw_iso_auto << 16) ^
                       ((uint32_t)lens_info.raw_iso << 24);
        if (now_ms - ac_tms >= 8u) {   /* about 12 calls per frame inside the STOP->START window: only the first one reads the registers */
            ac_tms = now_ms;
            ac_tsig = (shamem_read(0xC0F06804) >> 16) * 2654435761u ^ (shamem_read(0xC0F06014) & 0xFFFFu) * 40503u ^
                      (shamem_read(0xC0F06008) & 0xFFFFu) * 2246822519u;
        }
        sig ^= ac_tsig;
        if (ac_rec != 2 || gap > 300u || sig != ac_sig || gui_menu_shown()) {
            ac_rec = 2;
            ac_sig = sig;
            ac_used = 0;
            crop_ac_fl++;
            adtg_hook_body(regs, stack, pc);
            return;
        }
    }
    else if (ac_rec != 1) { ac_rec = 1; ac_used = 0; }               /* new REC => empty cache */
    const int dk = CR_DBGKIT;   /* measurement and check only with the kit */
    const int tm = dk && (!RECORDING || (sio_st[0] & 15u) == 0u);   /* time measurement during REC only every 16th call */
    const uint32_t t = tm ? get_us_clock() : 0u;
    uint32_t key = regs[1] ^ (regs[0] << 28);
    uint32_t *in = (uint32_t *)regs[1], n = 0, h = 2166136261u;
    for (uint32_t *b = in; b && *b != 0xFFFFFFFF && n < AC_W; b++, n++) h = (h ^ *b) * 16777619u;
    int k = -1;
    for (uint32_t i = 0; i < ac_used; i++) if (ac_key[i] == key) { k = (int)i; break; }
    int hit = (k >= 0 && ac_in[k] == h && ac_len[k] == n && n < AC_W && is_supported_mode() && cmos_vidmode_ok);
    if (hit && !RECORDING && dk && ((++ac_vchk & 127u) == 0u)) { hit = 0; vk = k; }   /* cache check (kit only) */
    if (hit) {
        fps_override_shutter_blanking();                            /* as in the hook body (cheap when FPS override is off) */
        const int bz = (is_5D3) ? 0x805E : 0x805F, bn = (is_5D3) ? 0x8060 : 0x8061;
        for (uint32_t i = 0; i < n; i++) { int reg = in[i] >> 16; if (reg == bz || reg == bn) *(uint16_t *)&in[i] = (uint16_t)ac_out[k][i]; }
        regs[1] = (uint32_t)ac_out[k];
        if (dk) sio_st[2]++;
        if (!RECORDING) { ac_lhit++; ac_use[k] = ++ac_tick; }   /* LRU stamp */
    } else {
        if (!RECORDING) { crop_ac_lmiss++;   /* outside-REC statistics */
            /* reason of the full computation */
            if (vk < 0) {
                if (n >= AC_W) crop_ac_mlong++;
                else if (k < 0) {
                    if (ac_used >= cap) crop_ac_mfull++;
                    else crop_ac_mnew++;
                } else if (ac_in[k] != h || ac_len[k] != n) crop_ac_mchg++;
            }
        }
        adtg_hook_body(regs, stack, pc);
        uint32_t *out = (uint32_t *)regs[1], m = 0;
        if (out != in && n < AC_W) {
            while (m < AC_W - 1 && out[m] != 0xFFFFFFFF) m++;
            if (vk >= 0) {
                int d = (m != ac_len[vk]);
                for (uint32_t i = 0; !d && i <= m; i++)
                    if (ac_out[vk][i] != out[i]) {
                        d = 1;
                        crop_ac_mmv[0] = ac_out[vk][i];
                        crop_ac_mmv[1] = out[i];
                    }
                if (d) ac_mism++;
            }
            if (m == n) {
                if (k < 0 && ac_used < cap) k = (int)ac_used++;
                else if (k < 0 && !RECORDING && ac_used) {   /* LRU: replace the least recently used slot */
                    uint32_t bi = 0; for (uint32_t i = 1; i < ac_used; i++) if (ac_tick - ac_use[i] > ac_tick - ac_use[bi]) bi = i;
                    k = (int)bi; crop_ac_evict++; }
                if (k >= 0) {
                    ac_key[k] = key;
                    ac_in[k] = h;
                    ac_len[k] = n;
                    for (uint32_t i = 0; i <= m; i++) ac_out[k][i] = out[i];
                    if (!RECORDING) ac_use[k] = ++ac_tick;
                }
            }
        }
        if (dk) sio_st[3]++;
    }
    if (dk) { sio_st[1] += n; if (tm) sio_st[4] += (get_us_clock() - t) * (RECORDING ? 16u : 1u); sio_st[0]++; }
}
static void FAST cmos_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    if (!RECORDING || !CR_DBGKIT) { cmos_hook_body(regs, stack, pc); return; }   /* measurement only with the debug kit */
    const uint32_t mul = 16u;   /* time + diagnostic hash only every 16th call during REC (counters x16) */
    if (sio_st[5]++ & 15u) { cmos_hook_body(regs, stack, pc); return; }
    uint32_t key = regs[0] ^ 0x80000000u, t = get_us_clock();
    cmos_hook_body(regs, stack, pc);
    sio_st[9] += (get_us_clock() - t) * mul;
    { uint32_t n = 0, h = 2166136261u; uint16_t *b = (uint16_t *)regs[0];
      for (; b && *b != 0xFFFF && n < 256; b++, n++) h = (h ^ *b) * 16777619u;
      sio_st[6] += n * mul;
      for (int k = 0; k < 32; k++) {
          if (sio_key[k] == key) {
              if (sio_sum[k] == h) sio_st[7] += mul;
              else sio_st[8] += mul;
              sio_sum[k] = h;
              break;
          }
          if (!sio_key[k]) {
              sio_key[k] = key;
              sio_sum[k] = h;
              break;
          }
      }
    }
}

/* changing bits */
/* C0F0815C (white level for raw.c / lens.c outside REC) used to be written in reg_override_bits for EVERY pair of the engio
 * list (~76x per frame, all presets), which cost +150-230 us per frame (measured, 1x3 preview lag); the value does not depend
 * on the pair => written once per engio_write hook call (before the list; Canon writes the list after the hook => the final
 * register state is the same, measured). */
/* Write only when the shadow (shamem_read, RAM) differs from the target: every EngDrvOutLV = MMIO read C0400008 + write +
 * lvfix hook (~4.7 us). crop_0815c (outside REC, at EVERY engio list, all presets); crop_pblk (during REC, 1x3 low bit depths). */
/* Measured A/B (1x3): STOP->START window 2814 us (115 s) lazy vs 3027 us (173 s) always = -213 us, errors 0 vs 1 (-3 x2 at 12 bit),
 * 98 % of the writes skipped => always lazy. */
static inline void lz_out(uint32_t reg, uint32_t val)
{
    if (shamem_read(reg) == val) return;
    EngDrvOutLV(reg, val);
}
static inline void crop_0815c(void)   /* once per hook call (engio_write_hook), write only when the shadow differs */
{
    if (!bitdepth) lz_out(0xc0f0815c, 0x2);
    if (OUTPUT_8BIT) lz_out(0xc0f0815c, 0x3);
    if (OUTPUT_9BIT) lz_out(0xc0f0815c, 0x4);
    if (OUTPUT_10BIT) lz_out(0xc0f0815c, 0x5);
    if (OUTPUT_12BIT) lz_out(0xc0f0815c, 0x6);
}
/* A lower push C0F42744 during REC in 10/12 bit ("Preview boost") was removed: the 10/12 bit preview stripes were fixed at
 * their cause (Hivshd H Flat + black level lift); a lower push only darkened the preview (measured). Push = full. */
/* Crop mood -> HDMI preview: 0 Native (native Canon preview on HDMI, lvfix passive), 1 Same as LCD (1x3 desqueezed also on
 * HDMI, lvfix prepares the te2 HDMI lines; 1x1 stays Centre). lvfix takes the choice over only when nothing is prepared
 * (after power on / Crop mood change outside 1x3): the HDMI lines are created only together with the 1x3 preview preparation.
 * 2 Fill width = like Same as LCD, but the 1x3 crops (16:9, 2.39/2.35, 2.20, 2:1, UHD, 25p) across the full HDMI width 1920
 * (inst1 shrinks V and enlarges H, window 1920); Native <-> 1/2 only without preparation (restart), 1 <-> 2 at run time
 * (lvfix ctl_apply rewrites row (1,0) in a safe order, EEKO takes it at the bounce after closing the menu). */
static CONFIG_INT("crop.hdmi2", cm_hdmi2, 2);   /* default Fill width (with 0 Native a clean install showed 1x3 on HDMI without desqueeze) */
int crop_mood_hdmi2(void) { return cm_hdmi2; }   /* export (weak) for lvfix */
static inline uint32_t push_dec(int base) { return 0x01010101u * (uint32_t)base; }   /* full push per channel */
/* Preview brightness with analog bit depths = push C0F42744 (+6/+5/+4/+2 EV). Canon's AeWb writes the register every frame
 * and we used to only OVERRIDE that write; More hacks 2 disconnects AeWb before RECORDING => no write during REC => the
 * 1x1/1x3 preview at 8-10 bit was black (measured). Pushing already before RECORDING (via the mlv_lite arm) gave ERR70
 * hJpegMemSuite at the 1st REC in 10 bit (measured 2/2) => push ONLY during RECORDING, but by a direct write in this hook
 * (synchronous, like C0F08560 above); end of REC => once Canon's native value (the last write seen outside REC). */
static volatile uint32_t crop_push_n = 0;   /* number of RECs with the push (RAM counter; lvtest logs it) */
/* 8 bit push 6 -> 7 (register max 0..7, src/lv-img-engio.c ISO_PUSH_REGISTER_D5). Measured (1x3, LCD Y during REC / before
 * REC): 14 bit 1.0; 12 bit 0.91; 10 bit 0.80; 9 bit 0.86; 8 bit 0.69 (0.60-0.75) => with push 6, 8 bit in a darker scene
 * fell below the black threshold. Other bit depths unchanged. */
/* push in EV (0 = no analog bit depth) */
static int crop_push_bits(void) { return !is_5D3 ? 0 : OUTPUT_8BIT ? 7 : OUTPUT_9BIT ? 5 : OUTPUT_10BIT ? 4 : OUTPUT_12BIT ? 2 : 0; }
/* Preview brightness during REC = the four channel gains of the preview path, C0F4273C / C0F42740 (10 fractional bits, white balance).
 * The same Canon list subtracts the black level per channel right before them (C0F42734 / 38 = 0x800) => scaling them keeps the blacks, and
 * the recorded raw is taken before this block. Two parts, multiplied:
 *   pv_tap - 1x1 Full: outside REC the preview reads raw behind Canon's digital gain, during REC in front of it (the same raw goes
 *            to the file); lvfix reports the missing gain for every frame (crop_pv_set, synchronously in its engio / STOP hooks),
 *   pv_bit - analog bit depths: remainder of the whole-stop push above (measured), only during RECORDING like the push.
 * The block takes the registers over when it starts (a value written between its start and the next STOP has no effect, measured), so lvfix
 * sets the gain at the STOP before the frame. A channel field has 11 bits (above 0x7FF it wraps: blue, natively ~0x7A4, almost disappeared,
 * measured) => what does not fit goes into whole stops of the push C0F42744 (pv_ex) and the gains are halved for each of them. Measured 1x1 at
 * 14 bit, Y during REC / before REC: 0.71 without, 1.00 with it, highlights neutral. pv_ex is needed as soon as the tap changes, i.e. already
 * before RECORDING (otherwise the preview dips for ~0.5 s): +1 EV with halved gains = the level of the live path (measured without ERR70, unlike
 * the +4 EV at full gain above).
 * Canon (AeWb) writes both every frame until it is suspended => the values in its lists are replaced too. The native values are always kept
 * aside, so nothing multiplies twice even if Canon reuses a list. */
volatile uint32_t crop_pv_n[4] = { 0 };      /* telemetry: [0] last gain Q10 [1] its extra push (EV) [2] writes [3] limited (no push left) */
/* pv_ex: extra push (register format); pv_pw: our push in a Canon list */
static uint32_t pv_nat[2] = { 0 }, pv_sc[2] = { 0 }, pv_tap = 0, pv_bit = 0, pv_cur = 0, pv_ex = 0, pv_pw = 0;
static uint32_t psh_nat = 0; static int psh_on = 0;   /* last C0F42744 value from Canon outside REC; push currently active */
static uint32_t pv_push(void) { return (psh_on ? push_dec(crop_push_bits()) : psh_nat) + pv_ex; }
static uint32_t pv_mul(uint32_t v, uint32_t g) { return ((((v >> 16) * g) >> 10) << 16) | (((v & 0xFFFFu) * g) >> 10); }
static void pv_write(void)   /* called from tasks and from the STOP interrupt => both registers in one piece */
{
    if (!pv_nat[0] || !pv_nat[1]) return;    /* Canon's list not seen yet */
    const int irq = cli(); const uint32_t was = pv_cur | pv_ex, b = psh_on ? (uint32_t)crop_push_bits() : psh_nat & 7u;
    uint32_t g = (pv_tap ? pv_tap : 1024u) * (pv_bit ? pv_bit : 1024u) / 1024u, m = 1u, e = 0u; const uint32_t g0 = g;
    for (int k = 0; k < 2; k++) { if ((pv_nat[k] & 0xFFFFu) > m) m = pv_nat[k] & 0xFFFFu; if ((pv_nat[k] >> 16) > m) m = pv_nat[k] >> 16; }
    if (g > 1024u)
    {
        const uint32_t lim = 0x7FFu * 1024u / m;   /* one limit for all channels => the white balance stays */
        while (g > lim && b + e < 7u) { g >>= 1; e++; }
        if (g > lim) { g = lim; crop_pv_n[3]++; }
    }
    pv_cur = (g == 1024u) ? 0u : g; pv_ex = push_dec((int)e);
    if (!(pv_cur | pv_ex) && !was) { sei(irq); return; }
    if ((pv_cur | pv_ex) && RECORDING) { crop_pv_n[0] = g0; crop_pv_n[1] = e; crop_pv_n[2]++; }
    for (int k = 0; k < 2; k++) *(volatile uint32_t*)(0xC0F4273Cu + 4u * k) = pv_cur ? pv_mul(pv_nat[k], pv_cur) : pv_nat[k];
    *(volatile uint32_t*)0xC0F42744 = pv_push();
    sei(irq);
}
void crop_pv_set(uint32_t g) { if (g || pv_tap) { pv_tap = g; pv_write(); } }   /* lvfix: gain of the frame about to be developed, Q10; 0 = native */
/* Q10 factor per push (12 / 10 / 9 / 8 bit) from the measured Y against 14 bit; the loss grows in dark scenes => middle of the range. 8 bit has no push left */
static void pv_bits(int push)
{
    static const uint16_t k[8] = { 0, 0, 1208, 0, 1300, 1393, 0, 0 };
    pv_bit = k[push & 7];
    pv_write();   /* also without pv_bit: the extra push depends on the push */
}
static void pv_list(uint32_t *b)   /* b = the 4273C pair of a Canon list, the next pair is 42740 */
{
    const uint32_t g = pv_cur;   /* one value for both registers (the STOP interrupt may change it meanwhile) */
    for (int k = 0; k < 2; k++, b += 2) {
        if (*b != 0xC0F4273Cu + 4u * k) return;
        const int ours = pv_sc[k] && b[1] == pv_sc[k];
        if (!ours) pv_nat[k] = b[1];
        if ((uint32_t)b >= 0x80000000u) continue;   /* list in ROM */
        if (g) b[1] = pv_sc[k] = pv_mul(pv_nat[k], g);
        else { if (ours) b[1] = pv_nat[k]; pv_sc[k] = 0; }
    }
}
static void pv_plist(uint32_t *b)   /* b = C0F42744 in a Canon list */
{
    const int ours = pv_pw && b[1] == pv_pw;
    if (!ours && !RECORDING) psh_nat = b[1];   /* Canon's native value (taken from the list, no MMIO read) */
    if ((uint32_t)b >= 0x80000000u) return;    /* list in ROM */
    if (pv_ex) b[1] = pv_pw = pv_push(); else if (ours) b[1] = psh_nat; else pv_pw = 0;
}
static inline uint32_t reg_override_bits(uint32_t reg, uint32_t old_val)
{

    /* only apply bit reducing while recording, not while idle */
    const int rec = RECORDING;
    if (rec && is_5D3 && bitdepth)
    {
        /* Upstream wrote 0x7F6 here ("black level issues with analog gain") => red veil in the 1x3 preview during REC (black
         * offset x push C0F42744); the native 0x800 (ROM engio tables FF963454/FF963EDC/FF9657EC) = no veil (measured).
         * 1x1 presets (33K/CENTER_Z) never write the register. Read nothing in this hook (runs for every register, ~12 000x/s during REC). */
        if (CROP_PRESET_MENU != CROP_PRESET_CENTER_Z && CROP_PRESET_MENU != CROP_PRESET_33K) *(volatile uint32_t*)0xC0F08560 = 0x800;

        /* correct liveview brightness: 8 b +7 EV, 9 b +5, 10 b +4, 12 b +2 */
        const int b = crop_push_bits();
        if (b)
        {
            if (!psh_on) { psh_on = 1; crop_push_n++; pv_bits(b); }
            *(volatile uint32_t*)0xC0F42744 = pv_push();   /* AeWb is disconnected during REC (More hacks 2) => write it ourselves, synchronously */
            if (reg == 0xC0F42744) return pv_pw = pv_push();
        }
    }
    else if (psh_on) { psh_on = 0; pv_bits(0); *(volatile uint32_t*)0xC0F42744 = pv_push(); }   /* end of REC => Canon's native value */
    
    
    /* white level C0F0815C for raw.c / lens.c: written once per engio_write_hook call (crop_0815c), not per pair */
    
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
            uint32_t expected = default_timerA[get_list_mode_index()] - 1;
            
            if (old_val == expected || old_val == expected + 1)
            {
                return timerA;
            }
            
            break;
        }
            
        case 0xC0F06008:
        case 0xC0F0600C:
        {
            uint32_t expected = default_timerA[get_list_mode_index()] - 1;
            expected |= (expected << 16);
            
            if (old_val == expected || old_val == expected + 0x00010001)
            {
                return timerA | (timerA << 16);
            }
            
            break;
        }
            
        case 0xC0F06014:
        {
            uint32_t expected = default_timerB[get_list_mode_index()] - 1;
            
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

/* 3x3 50 fps (Canon 720p): HEAD3 (= ReadOutDone -> STOP list) 8 rows earlier than in the original preset (8 x 16.67 = 133 us), as h3_ram13 in 1x3.
 * Canon's START list must follow the STOP within ~2.5 ms, otherwise the preview of the next frame is not developed; an LCD VD interrupt in that
 * window (59.94 Hz, drifts against 48 / 50 fps) makes it ~190 us longer. 45 and 59.94 fps lose 0-5 previews of 1000 and stay original.
 * Limit kept: HEAD3 at least 43 rows behind 08184 (0x3A3): 50 fps 0x3D6 (8 rows left, do not go lower).
 * NOT at 48 fps: there the STOP then comes before the end of the 1050 rows is in memory and a frame of the recording is lost (Compression error -3:
 * 7 of 13 clips with 0x419, none of 41 with the original 0x421). The preview at 48 fps drops ~2 % of the frames while recording; the clip is complete. */
#define HFR50_H3_EARLIER 8
/* 50 fps: HEAD4 (= SetParam) runs in the same Evf task as the STOP and keeps it busy for 405 us (max 593, measured). The original preset has it only
 * 12 rows (200 us) before HEAD3, so the STOP waited for SetParam and an earlier HEAD3 alone changed nothing. Native 720p has 71 rows, 48 and
 * 59.94 fps 70; 66 rows earlier = 0x390 = 70 rows before HEAD3. Measured while recording, ABAB: 4-7 lost previews of 1000 with the original HEAD4,
 * none of 1847 with this one. HEAD4 must always stay before HEAD3. */
#define HFR50_H4_EARLIER 66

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
            return 0x3de - HFR50_H3_EARLIER + reg_713c;
            
            /* HEAD4 timer */
        case 0xC0F07150:
            return 0x3d2 - HFR50_H4_EARLIER + reg_7150;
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

/* Timer B register (6014 = rows - 1) of Crop mood 5.8K, CAPTURED when the preset is applied (update_patch_body = LV start /
 * zoom; the engio hook reads RAM only), 0 = original preset formula (old Presets / 7.4 unchanged). */
static volatile int crop_og_b6014 = 0;
static int cm_og_brun(void);   /* Crop mood section: register B targeted by Crop mood 5.8K (0 = none) */
/* HEAD3 offset of 5.8K, CAPTURED when the preset is applied (7.4 fps: -53 rows; 0 = original preset); the hook reads RAM only */
static volatile int crop_og_h3d = 0;
static int cm_og_h3d(void);   /* Crop mood section */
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
            
        case 0xC0F0713C:            /* 5.8K 7.4 fps HEAD3 = 6804 hi + 1 (0xF5D); otherwise unchanged reg_override_HEAD34 (old + YRES_DELTA = 0xF92) */
            if (crop_og_h3d) return old_val + YRES_DELTA + delta_head3 + crop_og_h3d;
            break;
            
        case 0xC0F06014:
            if (crop_og_b6014) return (uint32_t)crop_og_b6014;   /* Crop mood 5.8K Frame rate 7.4 / 6 / 5 (RAM only) */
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

/* 1x3 Preview Full runs from RAM (same condition as RAM13 in lvfix). It needs the 2.46 read-out (6804 0x0962011B), so 2.39 / 2.35 / 16:9
 * use that one while it runs and their own read-out (0x093A011B, CM13_DROWS rows shorter at the bottom) with Full LL, on HDMI and in the
 * player. First row and columns are the same in both => the recording is the same crop of the sensor. */
extern volatile int crop_ram13_lv;
extern volatile uint32_t __attribute__((weak)) lvfix_ext;
#define CM13_DROWS (0x962 - 0x93A)
static inline int cm_ram13_run(void) { return crop_ram13_lv && !(&lvfix_ext && lvfix_ext); }

/* 1x3 2.46 at 23.976 with the preview from RAM: HEAD3 (= ReadOutDone -> STOP list) 8 rows earlier (0x94A -> 0x942, 8 x 16.04 = 128 us).
 * ch4 for the next frame must run before the sensor stream starts, ~2.95 ms after the STOP; Canon's START list came up to ~50-100 us too
 * late whenever the LCD VD interrupt (its phase to the sensor is random per LV start) and the 10 ms tick fell into that window => the frame
 * lost its first rows (10 rows = jump, odd = pink). Measured reserve at the other end: the capture completes >= 194 us before the
 * next STOP in LV (2138 frames) and >= 111 us during REC, where the STOP hook waits for the last rows (c4_stop_abort).
 * Not for the live 1x3 preview (HEAD3 comes from lvfix, keyed by 0x94A). 0 = original. */
static volatile int __attribute__((used, section(".data"))) crop_h3_ram13 = -8;
static inline int h3_ram13(void) { return cm_ram13_run() ? crop_h3_ram13 : 0; }

static inline uint32_t reg_override_1x3(uint32_t reg, uint32_t old_val)
{
    const int ro = cm_ram13_run() ? 0 : ratios;   /* read-out: 0 = 2.46 */
    switch (reg)
    {
        case 0xC0F06804:
            return (set_25fps && ro) ? 0x8d6011b + reg_6804_width + (reg_6804_height << 16):
        (set_25fps && !ro) ? 0x8f8011b + reg_6804_width + (reg_6804_height << 16):
        (!set_25fps && !ro) ? 0x962011b + reg_6804_width + (reg_6804_height << 16):
        0x93a011b + reg_6804_width + (reg_6804_height << 16);
        case 0xC0F0713c:
            return (set_25fps && ro) ? 0x8d6 + reg_713c:
        (set_25fps && !ro) ? 0x8f8 + reg_713c:
        (!set_25fps && !ro) ? 0x94a + h3_ram13() + reg_713c:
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

/* 3x3 Frame rate table, two families (Crop mood modes): "3x3" = rows 23.976 / 25 / 39 inside Canon 1080p 23.976 and
 * "3x3 HFR" = rows 45 / 48 / 50 / 59.94 = the original 720p presets (Canon Movie rec. size 1280x720 50/60; the Canon menu is never
 * switched by the module). This table is the ONLY source of 3x3 Frame rate: menu, preset timers, recording height,
 * export crop_mood_hfr, lvfix log.
 * id = stored value of crop.cm_hfr (0 and 1 keep their old meaning => old configs stay valid, no migration; an old config with
 * id 3..6 opens as "3x3 HFR"); row order = menu order (fps ascending; HFR rows = recording height descending).
 * Non-native row (a != 0) = crop_presets_5d3[14] (CROP_PRESET_mv1080_mv720p) with the timers of the row CAPTURED when the
 * preset is applied (cm_fr_run, update_patch_body = LV start / zoom) => the engio hook reads RAM only (never read MMIO in
 * the engio hook). Geometry (6804, CMOS, ADTG) native 1080p => Canon preview unchanged.
 * a/b = timers as default_timerA/B (register + 1); h3/h4 = register value HEAD3 713C / HEAD4 7150.
 * 25: timers of the NATIVE Canon 1080p 25p - ROM timing table 0xFFEB5B26 (7 modes x rows: 0 = B, 3 = HEAD4, 6 = HEAD3):
 *     25p B 2000 / HEAD4 0x527 / HEAD3 0x559; reading of the table verified on 24p: B 2275 / 0x527 / 0x55E (measured).
 *     A 480 = 24e6 / (25 x 2000) (= crop_rec default_timerA[1], ML FPS override path).
 * 39 (formerly 40): A 397 / B 1551 = 38.977 fps (HEAD3 0x51D / HEAD4 0x4C3 unchanged). The original preset "mv1080p 40fps"
 *     (B 1512) had SMO FIFO HeadErrors in 3x3 LV (late START, 258 HE/min) => measured with B 1551: HE 0, skipped frames
 *     5.5 -> 0 %, pyramid 0.60 -> 0, preview 16/16 clean, REC 80/80 clean. A shorter line (A < 397) does not help. */
typedef struct {
    int id, fps1k;
    const char *lbl;
    int a, b, h3, h4, h, cp7;
    const char *hn;
} cm_fr_t; /* h = recording height (1920 x h; 3x3 16:9 crops 1280 to 1080);
            * cp7 = original preset in Canon 720p (crop_presets_5d3[cp7]); hn = HFR preset name "<Resolution> <Aspect ratio>" */
/* 45 / 48 / 50 / 59.94 = original presets 3x3_1X_45p..60p in Canon 720p 50/60 (cp7). Recording = the FULL readout like the original ML
 * (mlv_lite Aspect 1:2 = max height): RAW height = 6804 hi - 6800 hi (0x1D) - 1, skip_top 0 in 720p (calc_skip_offsets), even
 * (mlv_lite max_res_y & ~1): 45 0x456 => 1080, 48 0x438 => 1050, 50 0x3DE => 960, 59.94 0x343 => 805 => 804 [K; 45 / 50 measured
 * 1920x1080 / 1920x960]. Earlier versions forced the aspect 1.85 / 2.50 => 48 / 59.94 recorded 1038 / 768 (and the menu said
 * 1040 / 800). Aspect ratio in hn = 1920 / h rounded (16:9, 1.83, 2:1, 2.39; decimal ratios without ":1" like the 1x1 / 1x3 names) - shown only. */
static const cm_fr_t cm_frt[] = {
    { 0, 23976, "23.976",   0,    0,     0,     0, 1280, 0, 0 },   /* native Canon 1080p 23.976 (crop_rec OFF) */
    { 2, 25000, "25",     480, 2000, 0x559, 0x527, 1280, 0, 0 },   /* timers of the native Canon 25p */
    { 1, 38977, "39",     397, 1551, 0x51D, 0x4C3, 1280, 0, 0 },   /* B 1512 -> 1551 = START margin +0.63 ms => no HeadErrors (measured) */
    { 3, 45000, "45",     401, 1330, 0x467, 0x427, 1080, 6, "1080p 16:9" },
    { 4, 48000, "48",     400, 1250, 0x417, 0x3E7, 1050, 7, "1050p 1.83" },
    { 5, 50000, "50",     400, 1200, 0x3E5, 0x3A7,  960, 8, "960p 2:1" },
    { 6, 59940, "59.94",  400, 1001, 0x31E, 0x2E7,  804, 9, "804p 2.39" },
};
#define CM_FR_N  ((int)(sizeof(cm_frt) / sizeof(cm_frt[0])))
#define CM_FR_H0 3   /* first row of the family "3x3 HFR" (rows CM_FR_H0 .. CM_FR_N - 1 have cp7; rows before it are "3x3") */
#define CM_FR_40 2   /* row 3x3 39 fps (formerly 40p = old Presets preset "mv1080p 40fps", cm_mode 0) and fallback (never a row with a = 0 into the hook) */
/* Rows 45 / 48 / 50 / 59.94 from the config = the ORIGINAL presets 3x3_1X_45p..60p (crop_presets_5d3[cp7], Canon 1280x720
 * 50/60, recording 1920 x h = full readout): Crop mood carries over everything from the old Presets menu.
 * 39 = formerly 40 (original "mv1080p 40fps"). */
static const cm_fr_t * volatile cm_fr_run = &cm_frt[CM_FR_40];   /* row running in preset 14, captured by update_patch_body when the preset is applied */
static volatile int cm_fr_latch_n = 0;                           /* number of captures (log) */

static inline uint32_t reg_override_mv1080_mv720p(uint32_t reg, uint32_t old_val)
{
    const cm_fr_t * r = cm_fr_run;   /* timers of the Frame rate row (40p = former constants 0x5E7 / 0x18C018C / 0x18C / 0x51D / 0x4C3) */
    switch (reg)
    {
        case 0xC0F06014: return (uint32_t)(r->b - 1) + reg_6014;
        case 0xC0F0600c: return (uint32_t)(r->a - 1) * 0x10001u + reg_6008 + (reg_6008 << 16);
        case 0xC0F06008: return (uint32_t)(r->a - 1) * 0x10001u + reg_6008 + (reg_6008 << 16);
        case 0xC0F06010: return (uint32_t)(r->a - 1) + reg_6008;

        case 0xC0F0713c: return (uint32_t)r->h3 + reg_713c;
        case 0xC0F07150: return (uint32_t)r->h4 + reg_7150;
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

/* In the 3.5K preview the ML slurp (rearm of ch4) comes 3.0-3.9 ms after STOP, while the stream of the next frame starts
 * already ~3.0-3.4 ms after it (after HEAD3 0x700 only 163 rows until the frame end; 3.3K 223 rows) => frame without its
 * start = noise / flicker (measured). So CENTER_Z reads crop_cz_cut rows less (6804 hi + HEAD3 713C 0x700 -> 0x6C4 =>
 * RAW 1790 -> 1730 rows, max recording 1670 rows) => 223 rows after HEAD3 as in 3.3K.
 * Applies to the whole CENTER_Z (also Preview Centre) => the 3.5K recording does not depend on the Preview choice. */
const int crop_cz_cut = 60;   /* constant */
/* called only by reg_override_zoom_fps (= CENTER_Z) */
static inline int cz_cut(void) { return crop_cz_cut > 0 && crop_cz_cut <= 120 ? (crop_cz_cut & ~1) : 0; }
/* During REC with preview the ML slurp comes 2.6-3.9 ms after STOP, 3.3K needed a blanking of 6.8 ms (measured): 3.5K Full REC
 * (set 1803) reads crop_35k_cut rows less ON TOP of crop_cz_cut (HEAD3 0x6C4 -> 0x674 => RAW 1650 rows, blanking 223 + 80 =
 * 303 rows x 21.33 us = 6.5 ms, stream ~6.0-6.4 ms after STOP). The 2.35 recording (rows 146..1643) stays in place: cut <= 86,
 * mlv_lite adds cut/2 (crop_rec_ycut). 0 = read all rows. */
extern int crop_x5_w;   /* defined below (Crop mood set) */
/* 80 -> 70: with 80 the 2.35 recording had a red stripe at the bottom (DEV 318-319 = RAW 1650..1659 beyond the end of the 1650-row readout); 70 => RAW 1660,
 * DEV 319 valid, blanking 293 rows = 6.25 ms */
static const int crop_35k_cut = 70;
/* also the whole 3.5K family for 3.5K 2.20 */
static inline int c35_cut(void) { return (crop_35k_cut > 0 && crop_35k_cut <= 86 && (crop_x5_w == 1803 || crop_c35t)) ? (crop_35k_cut & ~1) : 0; }
/* Wider / taller CENTER_Z in x5. Coherent set of readout INPUTS: width 6804 lo, height 6804 hi = HEAD3, timer A (line)
 * >= W/8 + 44 (as in 33K / CENTER_Z), B for 23.976, CMOS[1] vertical window, CMOS[2] horizontal start (~112 px/step; x1 1:1
 * presets UHD 0x08E / 4K 0x07E / 3K 0x0BE), IN-A 38024 = stream line length (W/4 - 1, as 33K 0x357, measured) + x5 preview
 * window centered on the recording.
 * Overhead B - hi = 163 rows (CENTER_Z 24p, measured); 3K tall 252 rows. Variant = crop_czw (0 = 3.5K unchanged; applied
 * before the LV restart like crop_x5_w).
 * Recording (mlv_lite: max_res_x = floor8(W - 2) - 152, max_res_y = hi - 62): UHD 3840x1536, 4K 4096x1510, 3K 3072x1920.
 * Preview Centre only (native x5 center 1:1). */
/* only from engio_write_hook (synchronous with the mode list; live HW inputs are written only there); reads nothing from HW */
static void czw_win_write(void)
{
    const czw_t *c = czw_cur();
    if (!c || (crop_x5_w && lv_dispsize != 10)) return;   /* with the Full set (x5) IN-A (lean) + window are written by x5_win_write */
    EngDrvOutLV(0xC0F38024, (0x563u << 16) | c->ina);   /* IN-A = W x 1380 (prepro height native 08184 0x563) */
    if (lv_dispsize == 5) {   /* x5 only; in x10 (magnifier) Canon's window stays (our window in x10 = pink image) */
        EngDrvOutLV(0xc0f383d4, ((0x8000u + c->wy1) << 16) | (0x8000u + c->wx1));
        EngDrvOutLV(0xc0f383dc, ((0x8000u + c->wy1 + 792u) << 16) | (0x8000u + c->wx1 + 299u));
    }
}
static uint32_t x0_top_6800(uint32_t old_val);   /* OB shift of the Full set for the CENTER_Z variants (defined at crop_33k_top) */
static inline uint32_t reg_override_zoom_fps(uint32_t reg, uint32_t old_val)
{
    {   const czw_t *c = czw_cur();   /* CENTER_Z variants (UHD / 4K / 3K) */
        if (c) {
            if (reg == 0xC0F06800) return x0_top_6800(old_val);   /* capture start N rows of the top OB lower (Full set only) */
            if (reg == 0xC0F06804) return ((uint32_t)c->hi << 16) | c->lo;
            if (reg == 0xC0F0713c) return c->hi;   /* HEAD3 = readout height */
            return reg_override_fps_nocheck(reg, c->a, c->b, old_val);
        } }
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
            /* minus cz_cut / c35_cut (shorter readout, see above) */
            return ((video_mode_fps == 25) ? 0x6b001eb + reg_6804_width + (reg_6804_height << 16) : 0x70001eb + reg_6804_width + (reg_6804_height << 16)) -
                   ((uint32_t)(cz_cut() + c35_cut()) << 16);

        case 0xC0F0713c:
            /* HEAD3 = readout height (as 6804), minus the cuts */
            return ((video_mode_fps == 25) ? 0x6b0 + reg_713c: 0x700 + reg_713c) - (uint32_t)(cz_cut() + c35_cut());
    }
     
    return reg_override_fps_nocheck(reg, timerA, timerB, old_val);
}


int crop_x5_w = 0, crop_x5_w_req = 0;
/* exact previews: w<<16 | h of the recording of 1x1 presets (lvfix crops the LCD te2 to the recording), 0 = unchanged; _req = requested, without _req = applied
 * before the LV restart */
/* applied / requested 3.3K develop width (0 = native), read by lvfix - see Crop mood */
int crop_x5_rec = 0, crop_x5_rec_req = 0;
/* The window writes 383D4/383DC/38024 do not depend on the pair, but ran FOR EVERY PAIR of every list (3 x EngDrvOutLV,
 * each also through the lvfix trampoline) => ~228 calls in the STOP->START window; measured +1.3 us each (code layout)
 * => window +450 us, native RAW shift, a1 DeadLine.
 * Written once per engio_write hook call (before the list; Canon starts nothing between pairs => same final register state).
 * Counter: crop_edo_n1 (writes per hook). */
volatile int crop_edo_n1 = 0;
/* IN-A 38024 switch (0 = native 0x05630357 + reg_8024), set ONLY by the lvfix tester in step a1 (after the 1st a1 frame,
 * zero before Pause/Resume) => IN-A input only y2 + 3 rows (V624 0x02980357, V608 0x02880357). Always 0 outside the tester step. */
volatile int crop_x5_8024 = 0;
/* a1 window at the top (y1 30), set ONLY by lvfix (STOP list hook x5 / tester); 0 = live window of the set
 * (default; y1 30 gave live SMO FIFO errors, y1 554 none, measured). During REC always live (safety in x5_win_write).
 * crop_a1_hold / crop_a1_live = interface for the lvfix state machine: crop_a1_hold 1 = do not start / stop a1 (from opening
 * the ML menu until the end of the zoom bounce after closing it (polling lv_dirty) and before every crop_rec LV restart /
 * zoom); crop_a1_live 1 = lvfix is currently routing the a1 HW path. Hold defaults to 1: after start a zoom bounce lv_dirty comes. */
volatile int crop_x5_a1win = 0, crop_a1_hold = 1, crop_a1_live = 0;
volatile int crop_x5_a1rec = 0;   /* lvfix: a1 runs also during REC => a1 window (y 30) also during REC */
/* crop_zm = zoom mode from the full frame (native Canon 5x / 10x, set 0, zoom indicator visible): from the magnifier in the
 * full frame (lvfix crop_zm_req) until the return via x1. a1 runs also under
 * the ML menu (no hold when opening) and closing the menu in 1x1 without a change does no zoom bounce (as in 1x3). */
/* crop_zm_xreq = magnifier in 10x (lvfix) => directly 10x -> 5x; 2 = from native 5x (half-shutter 5x released) */
volatile int crop_zm = 0, crop_zm_req = 0, crop_zm_done = 0, crop_zm_xreq = 0;
/* 720p presets (3x3_1X 45p..60p, mv720p): closing the ML menu without a change does no bounce. */
extern volatile int kib_menu_hdmi_fit;   /* ML core (menu.c), 5D3_123.sym */
static int cm_is_720p(int p)
{
    return p == CROP_PRESET_3x3_1X || p == CROP_PRESET_3x3_1X_45p || p == CROP_PRESET_3x3_1X_48p || p == CROP_PRESET_3x3_1X_50p || p == CROP_PRESET_3x3_1X_60p;
}
/* zi may patch also in x10 (just before 10x -> 5x), until x5 is seen / 1.5 s */
/* crop_zm_done = ms when the request handling ended */
static int zi_go = 0, zi_go_t = 0;
extern volatile uint32_t __attribute__((weak)) lvfix_te2rec;   /* lvfix: recording geometry the te2 lines are made for */
extern volatile uint32_t __attribute__((weak)) lvfix_te2w;   /* lvfix: width the current x5 te2 lines are made for (0 = native) */
extern volatile uint32_t __attribute__((weak)) lvfix_te2m;   /* lvfix: 1x3 mode the LCD te2 lines are made for (0 = 24p, 1 = 25x readout 2296 rows) */
int crop_mood_hfr(int cfg);
extern volatile uint32_t __attribute__((weak)) lvfix_c169;      /* lvfix: te2 + patch + window for 3x3 16:9 prepared (0 = native) */
extern volatile uint32_t __attribute__((weak)) lvfix_c169_ok;   /* lvfix supports it (LV fix ON, EEKO patch, no HDMI / AV / fallback active) */
int crop_mood_c169(void);
static int cm_ncrop_kind(void);   /* lvfix native LCD crop set the next LV init needs (defined with the 1x3 Preview) */
/* te2 + patch of the set before the re-init (like 25x) */
static int cm_c169_wait(void) { return &lvfix_c169 && &lvfix_c169_ok && lvfix_c169 != (uint32_t)(lvfix_c169_ok ? cm_ncrop_kind() : 0); }
/* lvfix HP1 (3x3 50 fps preview in Canon 720p): canvas rows wanted / te2 (2,4) prepared */
extern volatile uint32_t __attribute__((weak)) lvfix_hp1_want, lvfix_hp1_te2;
/* te2 (2,4) + histogram window before the re-init (like C169) */
static int cm_hp1_wait(void) { return &lvfix_hp1_want && &lvfix_hp1_te2 && lvfix_hp1_want != lvfix_hp1_te2; }
extern volatile uint32_t __attribute__((weak)) lvfix_hd7_want, lvfix_hd7_te2;   /* lvfix HD7 (HDMI 1080 in Canon 720p 3x3 HFR): te2 (2,0) wanted / prepared */
/* te2 (2,0) + canvas histogram window before the re-init */
static int cm_hd7_wait(void) { return &lvfix_hd7_want && &lvfix_hd7_te2 && lvfix_hd7_want != lvfix_hd7_te2; }
/* 1x3 te2 prepared for a 1x3 mode OTHER than 24p (0 = lm_1x3_24; 1x3 25p no longer exists); not prepared (0xFF, coming from 3x3) is handled as before */
static int p25_te2_wait(void) { return &lvfix_te2m && crop_preset_index == 1 && lvfix_te2m != 0xFFu && lvfix_te2m != 0u; }
extern volatile uint32_t __attribute__((weak)) lvfix_ext;    /* lvfix: != 0 => external output (HDMI / AV); lvfix passive, native preview */
/* HDOG (lvfix lever lvfix_hdog_on): 1 = preview from RAM (5.8K / 5.7K 1.53) allowed on a verified HDMI 1080 output */
extern int __attribute__((weak)) lvfix_hdog_ok(void);
static int cm_og_ext_ok(void) { return &lvfix_hdog_ok && lvfix_hdog_ok(); }   /* HDOG: external output keeps the RAM preview */
extern volatile uint32_t __attribute__((weak)) lvfix_h2;     /* lvfix: 1 = the 1x3 preview runs on HDMI (Crop mood -> HDMI preview: Same as LCD) */
/* The camera froze with HDMI when starting in 1x1 => the x5 set (develop width / readout sets + SSLT window x5_win_write)
 * only on a VERIFIED LCD: lvfix_out_lcd() = the te2 row Canon currently uses (1 LCD, 0 external, -1 not verified: after
 * power on before the 1st x1 read, after an output event).
 * Otherwise Centre (native x5), the same coherent set as the crop_zm magnifier. Without lvfix (weak symbol) as before.
 * The choice (_req) stays; cm_sync recomputes it. */
extern int __attribute__((weak)) lvfix_out_lcd(void);
/* lvfix (Debug -> 1x1 Full on HDMI): the set may run on a verified HDMI 1080 output */
extern int __attribute__((weak)) lvfix_x5h_ok(uint32_t set, uint32_t rec);
extern int __attribute__((weak)) lvfix_t4_ok(uint32_t set, uint32_t rec);   /* lvfix: the set runs on HDMI from the LCD branch, without the zoom copy */
static int cm_x5h(void) { return &lvfix_x5h_ok && crop_x5_w_req && lvfix_x5h_ok((uint32_t)crop_x5_w_req, (uint32_t)crop_x5_rec_req); }
static int cm_x5_rej = 0;   /* 1 = the requested 1x1 set was rejected by the output check (cm_sync), 0 = none / user selection */
volatile int crop_hp_defer = 0, crop_hp_centre = 0;   /* counters (lvfix log): x5 entry deferred / set -> Centre */
static int cm_x5_commit(void)
{
    const int o = &lvfix_out_lcd ? lvfix_out_lcd() : 1;
    const int ok = (o > 0 && !(&lvfix_ext && lvfix_ext)) || cm_x5h();   /* or a verified HDMI 1080 output with an HDMI-capable set */
    {   static int ref = 0; const int r = !ok && crop_x5_w_req; if (r && !ref) crop_hp_centre++; ref = r; }   /* rejection episodes (not every poll) */
    /* readout also in Centre / on HDMI (recording framing) */
    crop_x5_w = ok ? crop_x5_w_req : 0; crop_x5_rec = ok ? crop_x5_rec_req : 0; crop_p25 = crop_p25_req; crop_czw = crop_czw_req; crop_c35t = crop_c35t_req;
    return o;
}
static int cm_lvd_menu = 0;   /* lv_dirty was set by the open ML menu (not by an LV start) */
/* stop a1 (lvfix) before an LV restart / zoom: hold 1 (lvfix STOP within ~100 ms + the frame finishes), wait <= 400 ms for crop_a1_live 0 */
static void cm_a1_off(void)
{
    crop_a1_hold = 1;
    for (int i = 0; i < 40 && crop_a1_live; i++) msleep(10);
}
/* In x10 the whole path is Canon's native x10 (DSET 38070 0x0317012a, mcfg 1196x792, SSLT 1168x784, develop 1152x768,
 * measured = native x10), but x5_win_write used to write the set's window
 * => pink noise.
 * At lv_dispsize 10 the native window (x 297..596, y 554..1346 = native "3.3K 16:9", matches the x10
 * DSET); everything else (x5, transition ds 1 -> 5 at init) unchanged (gate "== 10", not "!= 5": the x5 init must not get the
 * native window if prop lv_dispsize arrives only after the 1st list).
 * Counter: crop_x5_wn10 = hooks in x10 with the set suppressed (expected: all 33K hooks in x10, i.e. delta wn10 == delta crop_edo_n1 > 0). */
volatile int crop_x5_wn10 = 0;
/* The window writes in the hook cost window time: x5_win_write runs at EVERY engio list (~400 per frame) and does
 * 3x EngDrvOutLV = MMIO read C0400008 + write + the lvfix _EngDrvOut hook trampoline. ISO 2000 adds ~42 lists per frame
 * (measured). During REC write only when the shadow (shamem_read = RAM, FF290D1C) != target. Outside REC unchanged. */
/* Measured A/B: lazy H 3.84 ms / 0 incomplete frames (6 clips), eager 4.16 ms / 28 (5 clips), 100 % skipped (Canon does not
 * rewrite the window during REC) => always lazy during REC. */
static inline void x5w_out(uint32_t reg, uint32_t val)
{
    if (RECORDING && shamem_read(reg) == val) return;
    EngDrvOutLV(reg, val);
}
static void x5_win_write(void)
{
    const int c8024 = crop_x5_8024;   /* IN-A W and window x from one read (lvfix changes crop_x5_8024 in STOP) */
    int ws = crop_x5_w;   /* set width for the window (0 = native window) */
    if (ws && lv_dispsize == 10) { ws = 0; crop_x5_wn10++; }
    {   /* window: x = x1 .. x1 + (wd + 44) / 4 (Canon x5: 1152 + 44 = 1196 = 299*4), y = y1 .. y1 + h + 8 (wd, h of the set in lvfix x5wt).
         * Already at init; live preview = y1 of the table (below the SMO FIFO zone, end <= HEAD4 1336), a1 (RAW from RAM) = y1 30. */
        static const struct { short set, x1, wd, h, y1; } wt[] = {
            { 1643,  14, 1632,  800, 520 },   /* 3.3K family */
            { 1649,  14, 1632,  480, 520 },   /* 3.3K 16:9 RD step 9 */
            { 1641, 186, 2032, 1184, 144 },   /* 2K 1:1 */
            { 1803,  13, 1792,  704, 554 },   /* 3.5K */
            { 1905,  13, 1952,  704, 554 },   /* UHD */
            { 1545,  13, 1568,  832, 488 },   /* 3K 1.60 */
            { 2031,  32, 1984,  512, 554 },   /* 4K: DEV <-> RAW 214..4181 (recording center -2 px) */
        };
        int x1 = 297, x2 = 596, yh1 = 0x822A, yh2 = 0x8542;   /* native x 297..596, y 554..1346 */
        for (int k = 0; ws && k < COUNT(wt); k++) if (wt[k].set == ws) {
            x1 = wt[k].x1; x2 = x1 + (wt[k].wd + 44) / 4;
            yh1 = 0x8000 + ((crop_x5_a1win && (!RECORDING || crop_x5_a1rec)) ? 30 : wt[k].y1); yh2 = yh1 + wt[k].h + 8;
        }
            x5w_out(0xc0f383d4, ((uint32_t)yh1 << 16) + 0x8000 + x1 + reg_83d4);   /* y1 554, x1 297 (native 3.3K 16:9 window) */
            x5w_out(0xc0f383dc, ((uint32_t)yh2 << 16) + 0x8000 + x2 + reg_83dc);   /* y2 1346, x2 596 */
    }
    /* X0 with a Full set: IN-A = read-out width (as in czw_win_write) */
    /* CENTER_Z = native IN-A 3744 x 1380 (measured; input = RAW pitch 6552 B); set 1803 uses W 1920 (lvfix) */
    if (crop_preset == CROP_PRESET_CENTER_Z) {
        const czw_t *c = czw_cur();
        x5w_out(0xC0F38024, c8024 ? (uint32_t)c8024 : c ? ((0x563u << 16) | c->ina) : 0x056303A7);
    } else x5w_out(0xC0F38024, c8024 ? (uint32_t)c8024 : (uint32_t)(0x5630357 + reg_8024)); /* c8024 = tester override (a1 step only) */
}
/* 3.3K: the blanking after HEAD3 is only 223 rows (4.39 ms => the next frame's data stream starts ~3.9 ms after STOP). During REC
 * with the Full preview the ML slurp arrives 2.6-5.4 ms late => ch4 starts in the middle of the stream => shifted RAW (mosaic),
 * ch4 short at STOP. As in 3.5K: in set 1643 (Full REC) with a recording <= 1400 rows (2.39 / 2.35) read crop_33k_cut rows less
 * (6804 hi + HEAD3) => blanking 223 + cut rows (120 => 6.8 ms). mlv_lite centres the recording on the shorter active area
 * (cut/2 rows higher). 0 = unchanged. */
static const int crop_33k_cut = 120;
/* 3.3K 16:9 Full reads all 1896 rows (recording 60..1895) => the data gap between frames is only 223 rows = 4.42 ms
 * (with the preview during REC ~1 ms is missing, measured). Drop N rows of the top OB band (x5: skip_top 60, raw.c:839) by moving
 * the START of capture C0F06800 hi16 by N (precedent: a1ex reg_override_top_bar 0x1F0017 + skip_top 30 in the 1:1 presets)
 * => recording 3264x1836 on the same sensor rows, RAW 1896 - N rows, data gap +N * 19.67 us (N 50 => 5.37 ms, measured with
 * 3K 16:9 cut 50); end of read-out (6804 / HEAD3 / HEAD4) unchanged. The mlv_lite black level comes from the left OB (raw.c:1733).
 * Coherent set: raw_info skip_top 60 - N (raw_info_update_cbr in x5), mlv_lite skip_y by itself (top_margin), lvfix a1 r0 -N
 * (crop_33k_top_ap), lvplay places the clip by its own skip_top (RAWI active_area.y1).
 * Only for 33K + set 1643 + recording 3264x1836 and native 6800 0x00010017. crop_33k_top = N (even, <= 58; 0 = off).
 * crop_33k_top_ap = value applied at the last LV init. */
const int crop_33k_top = 50;   /* exported for the lvfix / debug kit log */
/* 3.3K 16:9 Preview Full = set 1649 (RD step 9, block 208 rows, SSLT h 480) instead of set 1643 => preview RD ~37 % shorter
 * => the compression (T_c ~34.5 ms) finishes before the next STOP => a1 during REC on almost every frame. The preview is softer
 * vertically (204 DEV rows instead of 366), also outside REC (the set is chosen only at LV init). The clip player keeps set 1643. */
volatile int crop_33k_top_ap = 0;
/* HEAD1 = VD (interrupt 0x6A, ISR FF4FA08C, VD CBR FF33F818). Canon sets it only in SDRV_StartupDevice
 * (FF340020 -> RegisterHead1InterruptHandler FF4FA0B4, only caller FF340060, row 0; list 0x33BB8 via engio_write);
 * it is not in the x5 mode lists. The top-OB shift moves the read-out start (6800 hi) by N rows while VD stays at row 0
 * => VD (~ ISR ch4 + 4.27 ms) falls into the START -> preview RD window: RD normally starts 4.8-5.2 ms after VD, an RD start
 * exactly at VD stalls for up to ~16 ms => the next frame arrives rows late = pink frames in the recording (measured, 440 samples).
 * Coherent with 6800: HEAD1 = N (VD again ~1 row before the data, as native). Written synchronously in the engio hook together
 * with the x5 mode list where N is applied; other mode / x1 / preset OFF => back to 0 (= Canon). Nothing after the power switch
 * event (lvfix_pwr_ev). */
volatile int crop_h1_cur = 0, crop_h1_set = 0, crop_h1_back = 0, crop_h1_skip = 0;
/* 1x3: AABB frame pattern = 2-cycle DeadLine: VD CBR FF16AB00 sets ctx+0x3C when evfReadOutDone is still running => the next
 * frame skips the allocation of the pyramid set => shorter => the next one allocates again (~0.25-0.3 ms longer) => ...
 * (~12 repeats/s). A slow session (window +0.15-0.35 ms in all modes, measured; 3x3 1.88-1.93 vs 1.68-1.75 ms) moves the end
 * of the handler into the VD band. HEAD1 N rows later = margin, as in x5 (HEAD1 is only an interrupt timer, it does not gate
 * data; the preview takes data from row ~29). 1x3: ~16.04 us/row => 24 rows ~ +0.385 ms. crop_13_h1 = N (0 = unchanged).
 * Do not alternate by engio list parity: every event (LV start, menu, player) sends 2 lists with 6804. */
/* Measured over 23 test runs: in mixed sessions heavy windows (pyr >= 8) occurred with HEAD1 0 in 21/38 cases and with
 * HEAD1 24 in 0/27 (Fisher p ~5e-7) => HEAD1 = 24 rows at every LV start in 1x3. In an extreme session (overlap ~0.9 ms)
 * 24 rows are not enough. */
/* Result: HEAD1 +24 rows at every 1x3 LV start (test suite: 1x3 windows with HEAD1 24, pyr <= 0.6, no repeated LV frames). */
static const int crop_13_h1 = 24;
static volatile int crop_13_h1n = 0;   /* number of 1x3 mode lists since power-on (info) */
static int h1_want = -1;   /* this engio list: -1 = no 6800 write, otherwise the target HEAD1 row */
/* X0 Full (sets 1905 UHD / 1545 3K) during REC with preview, same scheme as 3.3K 16:9 Full (top-OB shift + HEAD1, measured):
 * data gap after HEAD3 is UHD 232 rows x 22.8 us = 5.29 ms, 3K 252 x 18.7 = 4.70 ms, both < 5.37 ms (ML slurp during REC)
 * => move the capture start (6800 hi) N rows of the top OB lower (native X0 0x00010017, measured), HEAD1 = N,
 * raw_info skip_top 60 - N (raw_info_update_cbr), lvfix a1 r0 -N (crop_x0_top_ap); the recording stays on the same sensor rows.
 * N 50 => UHD 6.43 ms, 3K 5.64 ms. Only X0 sets (cz_x0set: Full), Centre = native. Own variables
 * (crop_33k_top_ap is read by the 3.3K player). N = CROP_X0_TOP (even, <= 58 = 60 OB - 2).
 * lvfix / lvdbg only log it; the same macro exists in lvfix.c, keep both values equal. */
#define CROP_X0_TOP 50
/* 4K 2.71 (czw 2): after HEAD3 0x624 only 163 rows x 24.04 us = 3.92 ms remain; with N 50 5.12 ms < 5.37 ms (measured)
 * => N 58 (maximum = 60 OB - 2) => 221 rows = 5.31 ms; raw_info 4256 x 1512, skip_top 2 (recording rows 2..1511 of the buffer),
 * lvfix a1 r0 -58. N = CROP_X0_TOP4K (even, <= 58). The same macro exists in lvfix.c (log only), keep both values equal. */
#define CROP_X0_TOP4K 58
volatile int crop_x0_top_ap = 0;
static uint32_t x0_top_6800(uint32_t old_val)   /* called from reg_override_zoom_fps (engio hook, synchronously with the mode list) */
{
    const int t = (crop_czw == 2) ? CROP_X0_TOP4K : CROP_X0_TOP;   /* 4K (czw 2) has its own shift */
    /* the constants are even 1..58 => no range check needed */
    const int n = (cz_x0set(crop_x5_w) && (old_val >> 16) == 1u && (old_val & 0xFFFFu) == 0x17u) ? t : 0;
    crop_x0_top_ap = n;
    h1_want = n;   /* HEAD1: VD ~1 row before the data, as native */
    return n ? old_val + ((uint32_t)n << 16) : 0u;
}
/* Top-OB shift N of the LIVE set, used by lvplay to place a clip into the running set. X0 uses crop_x0_top_ap, 3.3K uses
 * crop_33k_top_ap; reading only the 3.3K value put X0 clips at row 60 instead of 2 / 10 (4K clips did not play).
 * Same condition as raw_set_geometry (skip_top 60 - N) => the RAWI y1 of the recording and this value stay coherent. */
int crop_rec_top_n(void)
{
    if (crop_preset == CROP_PRESET_33K) return crop_33k_top_ap;
    if (crop_preset == CROP_PRESET_CENTER_Z && crop_czw) return crop_x0_top_ap;
    return 0;
}
/* lvfix: the LV transition cover takes the screen over from "Applying" while the image of the new mode is not composed */
extern int __attribute__((weak)) overlay_take(void);
#include "../lvfix/pwr_ev.h"
extern volatile int __attribute__((weak)) lvfix_ph_hold;   /* lvfix: return from photo mode, cover not up yet => cm_sync keeps 1x1 native */
/* export (lvfix weak): 1 = Crop mood is held native for photo mode (cm_ph_nat), 0 = the choice is effective again (written after cm_sync) */
volatile int crop_ph_nat = 0;
/* Hypothesis (not verified): the vertical stripes at 10/12 bit appear only in the live preview and stay when dimming (additive
 * error before the push). Black subtraction per colour C0F37AE0/AEC/AF8/B04 = 0x7800 in all 5 LV mode lists (ROM); the mode lists
 * do not pass through the hook during REC => direct EngDrvOutLV write (as crop_0815c), only during REC with analog bit depth
 * < 14 bit: 0x7800 + delta (register units unknown: 1/16 or 1/512 LSB), back to 0x7800 after REC; written at the 1st hook call
 * and then every 8th, nothing is read; nothing after the power switch. The RAW recording is unchanged (the tap C0F37014 = 0x10
 * is before this stage). */
/* Preview at 10/12 bit during REC closest to the 14-bit reference (measured): Hivshd H tables Flat (lvfix via
 * crop_mood_hflat 2; the x5 tables Flat too, decided in lvfix) + uniform black lift +8 in all channels. Fixed constants (no menu, no config). */
#define PBLK_G 8   /* black lift above 0x7800 (register units) */
int crop_mood_hflat(void) { return 2; }   /* exported (weak) for lvfix: 2 = Flat */
static volatile int crop_pblk_n = 0, crop_pblk_rst = 0;   /* writes during REC / restores of 0x7800 (debug kit log) */
static volatile int pblk_on = 0;
/* Centre preview of a 1x1 x5 preset at 8 bit during REC: one more lift step. Measured with the Flat x5 table (ISO 8000, 2 rounds each),
 * colour shift dU by lift 0 / +1 / +2: colour picture 3.3K -15 / -4.5 / +11.5, 3.5K -17.5 / -3.5 / +11.5; grey gradient 3.3K -2 / +2 / +4,
 * 3.5K -1 / +4 / +6 => +1 keeps |dU| <= 5 on both (2 more pictures: +1 gave -6..+1); the brightness returns to the level before REC.
 * Set by cm_sync (33K Preview Centre, CENTER_Z Preview Centre: 3.5K and X0 = 4K 2.71 / UHD 2.50 / 3K 1.60 -- UHD 2.50 Centre 8 bit
 * without the step was green during REC in 3 gates, dU -22 / -49 / -37 [measured]; X0 on the grey gradient
 * [measured: 2 rounds each, same in all 3 presets]: lift 0 / +1 / +2 / +3 = dU -8 / 0 / +4 / +7, dV -2 / +1 / +2 / +3 => +1).
 * 9 / 10 bit [measured: still grey picture, 3.3K, U / V against LV before REC, dark / middle / bright third]: without the step 10 bit -3/-2 -3/-2 -2/-1,
 * 9 bit -6/-5 -5/-5 -4/-1; with it (G, B +1, R unchanged) 10 bit -1/0 -1/0 -1/0, 9 bit 0/-1 0/-1 -1/+1. UHD and 3.5K Centre had the same shift.
 * 8 bit [measured: same picture, 3.3K / UHD / 3.5K]: 7AEC and 7B04 one more step => dark third dU +3 / +3 / +4, dV +1 / -1 / +2 (before +5 / -9), brightness 99
 * % (before 86 %). */
#define PBLK_X5C 1
static volatile int crop_pblk_x5c = 0;
volatile uint32_t crop_pblk_bk[2] = { 0 };   /* last C0F42734 / 38 written during REC (lvtest readback) */
volatile uint32_t crop_pblk_gv = 0, crop_pblk_rv = 0;   /* last G / R black value written during REC (lvtest readback) */
/* 8 bit preview during REC: black level C0F42734 (blue << 16 | red) / 38 (green << 16 | green) subtracted right before the channel gains, Canon 0x800 each;
 * it acts in every preview path (the lift registers above only in 1x1 Centre), one unit = Y +1..+9, U / V 1..12 in the preview; the recorded raw is not
 * touched. [measured: still grey picture, U / V against LV before REC, largest shift of the three brightness thirds, before -> after]: 1x1 Full (3.3K, UHD, 4K,
 * 2K)  -4.0 -> 3.6 (green gone), brightness of the middle third 83..86 % -> 95..96 % from RAM: 5.8K, 1x3 Full (2.46, 2.20)            -7.0 -> 2.0 1x3 live
 * (Full LL, 2.39 / 2.35 / 16:9, HDMI)       8.8 -> 4.5 measured directly on LCD and HDMI [measured], middle third 98 % (LCD) / 91 % (HDMI) instead of 85 % 1x1
 * Centre (on top of the lift)                   4.0 -> 3.6 3x3 has no analog reduction, its digital one is corrected in mlv_lite (dg_black). How to compute a
 * new preview: tools/grey_cal_fit.py. */
static const uint32_t pblk8[5][2] = {
    { 0x08000800, 0x08000800 },   /* Canon: no Crop mood, Canon preview of 5.8K on HDMI */
    { 0x07FF07FF, 0x07FF07FE },   /* 1x1 Full */
    { 0x08000800, 0x07FF0800 },   /* 1x1 Centre */
    { 0x08000800, 0x08010800 },   /* from RAM: 5.8K, 5.7K 1.53, 1x3 Full */
    { 0x080007FF, 0x07FF07FF } }; /* 1x3 live: Full LL, 2.39 / 2.35 / 16:9, HDMI */
/* The two live paths at 8 bit also depend on the analog ISO (the paths developed from the RAW and 3x3 do not) [measured: still grey gradient, the same shift in
 * repeated runs]: without this Centre was red and +70 Y at ISO 400, +30 Y at 1600 / 3200, almost black at 12800; 1x3 live +75..110 Y at 100-400, red at
 * 3200-8000, black at 12800. Now [measured: UHD / 3.3K / 3.5K Centre the same]: Centre middle and bright thirds |dY| <= 15, |dU| <= 5, |dV| <= 10, dark third
 * |dY| <= 23; 1x3 live bright areas |dY| <= 19 (12800: -32), areas close to black stay up to 44 Y brighter and reddish. Added to the values above; the recorded
 * raw is not touched. Rows = ISO 100, 200 ... 12800. */
static const signed char pblk_c[8][4] = { /* 1x1 Centre: lifts 7AE0, 7AEC, 7AF8, 7B04 */
    { -9, -9, -10, -9 }, { -9, -10, -9, -10 }, { -11, -12, -11, -11 }, { -1, 0, 0, 0 }, { -8, -6, -4, -5 }, { -8, -7, -6, -6 }, { -1, -3, 0, -2 },
    { 19, 20, 15, 15 }
};
static const signed char pblk_l[8][3] = {   /* 1x3 live: black blue, red, green */
    { 8, 8, 8 }, { 8, 8, 8 }, { 8, 8, 8 }, { -3, -1, -1 }, { -1, 2, 1 }, { 3, 7, 5 }, { -3, 3, 0 }, { -11, -11, -12 } };
static int pblk_iso(void)   /* row by the analog ISO: Canon makes the steps between by digital gain (2500 -> 3200, 8000 -> 6400) */
{
    const int i = lens_info.raw_iso ? (int)lens_info.raw_iso : (int)lens_info.raw_iso_auto;   /* 0 = Auto ISO */
    const int k = (i + 3) / 8 - 9;
    return k < 0 ? 0 : k > 7 ? 7 : k;
}
static int pblk8_path(void);   /* the running preview path = row of pblk8 (needs the Crop mood state below) */
static void FAST crop_pblk(void)
{
    if (power_off_started()) return;   /* nothing after the power switch */
    const int act = is_5D3 && RECORDING && bitdepth;
    if (!act && !pblk_on) return;
    /* write at once, then every 8th call (LV reinit in REC restores 0x7800); compute after this return: the hook runs ~12000x/s, a division before it tore
     * 11-27 frames */
    if (act && pblk_on && (crop_pblk_n++ & 7)) return;
    const int s = act ? PBLK_G + (crop_pblk_x5c && bitdepth <= 3 ? PBLK_X5C : 0) : 0;   /* bitdepth 1 / 2 / 3 = 8 / 9 / 10 bit */
    const uint32_t v = (uint32_t)(0x7800 + s);
    /* Measured vs the 14-bit reference: green cast in dark areas at 8/9 bit => red lift 75 % (8 bit) and 88 % (9 bit) of the G step;
     * 10/12 bit 100 %. Shadow brightness is not fixed by this (quantization). */
    const int rsc = bitdepth == 1 ? 75 : bitdepth == 2 ? 88 : 100;
    const uint32_t vr = (uint32_t)(0x7800 + (act ? PBLK_G * rsc / 100 : 0));   /* red never gets the Centre step (8 bit: 6 with and without it) */
    const uint32_t v2 = v + (act && crop_pblk_x5c && bitdepth == 1 ? 1u : 0u);   /* Centre at 8 bit: 7AEC and 7B04 one more step */
    const int path = act && bitdepth == 1 ? pblk8_path() : 0; static const signed char z[4] = { 0 };
    const signed char *c = path == 2 ? pblk_c[pblk_iso()] : z, *l = path == 4 ? pblk_l[pblk_iso()] : z;
    const uint32_t g = v + c[2];
    /* lazy writes: only when the shadow value differs */
    lz_out(0xC0F37AE0, vr + c[0]); lz_out(0xC0F37AEC, v2 + c[1]); lz_out(0xC0F37AF8, g); lz_out(0xC0F37B04, v2 + c[3]);
    const uint32_t bk[2] = { pblk8[path][0] + (uint32_t)(l[0] * 65536 + l[1]), pblk8[path][1] + (uint32_t)(l[2] * 65537) };
    lz_out(0xC0F42734, bk[0]); lz_out(0xC0F42738, bk[1]); if (act) { crop_pblk_bk[0] = bk[0]; crop_pblk_bk[1] = bk[1]; }
    if (act) { if (!pblk_on) crop_pblk_n++; pblk_on = 1; crop_pblk_gv = g; crop_pblk_rv = vr + c[0]; } else { pblk_on = 0; crop_pblk_rst++; }
}
static void h1_put(int v)   /* only from engio_write_hook */
{
    /* compare the shadow too: after the player Canon had overwritten it (cur 24 / shadow 0), so the value was not written again */
    if (v == crop_h1_cur && (int)shamem_read(0xC0F07050) == v) return;
    if (&lvfix_pwr_ev && lvfix_pwr_ev) { crop_h1_skip++; return; }
    EngDrvOut(0xC0F07050, (uint32_t)v);
    if (v) crop_h1_set++; else crop_h1_back++;
    crop_h1_cur = v;
}
/* 3K / 2.8K 16:9 Full REC with the full 1896-row read-out: ES does not arm (ch4 still running at STOP 27/226 times), the late
 * ML slurp (4.4-4.6 ms) exceeds the blanking (4.39 ms) => c4 1861-1865 => shifted RAW => cascade of Compression errors (measured).
 * So 16:9 sizes smaller than 3.3K also read N rows less at the BOTTOM (as 2.39 / 2.35); the recording stays in place
 * (crop_rec_ycut). Limit = last RAW row read by the preview of set 1643: 3K 1840 => cut <= 54, 2.8K 1795 => <= 100,
 * 2.5K 1705 => <= 190 (+ 4 rows margin). 0 = full read-out (16:9 without REC with preview).
 * 2K 16:9 Preview 1:1 (set 1641) reads the same read-out as 2K Full (set 1643, cut 120): with the full 1896 rows (blanking 4.39 ms)
 * ch4 was sometimes armed after the next stream had started, also outside REC => shifted RAW = magenta part + black OB band in
 * the preview (measured in 1/3 of the LV windows). Its preview reads RAW rows up to ~1570 < 1776; the recording (rows 438..1517)
 * stays in place (crop_rec_ycut). */
static const int crop_169_cut3k = 50, crop_169_cut28 = 96, crop_169_cut25 = 120;
static inline int k5_cut(void)
{
    if (crop_p25 == 3) return 0x76A - P25_33K_HI;   /* 1x1 25p reads 1712 rows in every set (Centre too): blanking (2000 - 1712) x 20 us = 5.76 ms */
    if ((crop_x5_w != 1643 && crop_x5_w != 1641) || !crop_x5_rec) return 0;   /* + 2K 1:1 (1641) */
    const int h = crop_x5_rec & 0xFFFF;
    /* 3.3K 16:9 (1836): no cut */
    const int c = (h <= 1400)   ? crop_33k_cut
                  : (h == 1728) ? MIN(crop_169_cut3k, 50)
                  : (h == 1620) ? MIN(crop_169_cut28, 96)
                  : (h == 1440) ? MIN(crop_169_cut25, 186)
                                : 0;
    return (c > 0 && c <= 400) ? (c & ~1) : 0;
}
/* mlv_lite: the read-out is shorter only at the BOTTOM => keep the recording in place (= preview frame of set 1643 / 3.5K Full REC) */
int crop_rec_ycut(void) { return k5_cut() + c35_cut(); }
static inline uint32_t reg_override_zoom_fps_33k(uint32_t reg, uint32_t old_val)
{
    int timerA = (crop_p25 == 3 ? P25_33K_A : 472) + reg_6008;    /* 1x1 25p */
    int timerB = (crop_p25 == 3 ? P25_33K_B : 2121) + reg_6014;
    
    // experimenting with expanding width and real time preview
    /* Preview window CENTRED on the 3264x1836 recording. The original 0x81448145 / 0x845c8270 = centre of native x5
     * (center_canon_preview: raw_yc = (60+1380)/2 = 720, x 325..624*4) => the preview was ~258 rows above and ~114 px right of the
     * recording centre (rows 60..1895, columns 152..3415 => centre 978 / 1784 = 446*4). Format = center_canon_preview: lo16 x
     * (4 px units), hi16 y, 0x8000 = "centred" flag. Size unchanged (dx 299, dy 792 = Canon window (W+28)x(H+8), W 1168, H 784).
     * y: prepro delivers only rows 0..1379 (08184 = 0x563) => centre max 950 (crop_rec COERCE 444..950, Canon y0 <= 588)
     * => y 554..1346 (28 rows above the recording centre); x: 297..596 (centre 446.5*4 = 1786). y1 must be even (else pink). */
        
    switch (reg)
    {
        case 0xC0F06800: {   /* capture start N rows of the top OB lower (3.3K 16:9 Full only) */
            const int n = (crop_33k_top > 0 && crop_33k_top <= 58 && ((crop_x5_w == 1643 || crop_x5_w == 1649) && crop_x5_rec == ((3264 << 16) | 1836)) &&
                              (old_val >> 16) == 1u && (old_val & 0xFFFFu) == 0x17u)
                              ? (crop_33k_top & ~1)
                              : 0;
            crop_33k_top_ap = n;
            h1_want = n;   /* HEAD1 follows the OB shift */
            if (n) return old_val + ((uint32_t)n << 16);
            break;
        }
        case 0xC0F06804:
            return 0x76a01c3 + reg_6804_width + (reg_6804_height << 16) - ((uint32_t)k5_cut() << 16);   /* shorter read-out (k5_cut) */

        case 0xC0F0713c:
            return 0x76a + reg_713c - (uint32_t)k5_cut();   /* HEAD3 = read-out height */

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

/* Dual ISO: Canon's native Timer B (1080p/720p, x1) forced to 3 mod 4, only when the old value equals the expected native one
 * (default_timerB - 1), as reg_override_fps does. */
static void FAST crop_diso_tb_native(uint32_t *regs)
{
    if (!crop_diso_3x3 || !crop_diso_tb || !crop_diso_seen || !is_5D3 || !lv || !is_movie_mode() || lv_dispsize != 1) return;
    int idx = get_video_mode_index();
    if (idx < 0 || idx > 4) return;
    uint32_t exp = (uint32_t)default_timerB[idx] - 1u;
    if ((exp & 3u) == 3u) return;   /* 25p 1999, 30p 1819, 50p 999 are already 3 mod 4 */
    for (uint32_t *b = (uint32_t *)regs[0]; *b != 0xFFFFFFFF; b += 2)
        if (*b == 0xC0F06014 && b[1] == exp) { b[1] = exp | 3u; crop_diso_tbnat++; crop_diso_tbv = (int)b[1]; }
}
extern int __attribute__((weak)) lvplay_iso_push(void);   /* lvplay: ISO push for 12/10/9/8-bit clips during playback (0 = none) */
volatile int crop_push_seen = 0, crop_push_sub = 0;   /* C0F42744 seen in the engio list during playback / replaced (read by lvplay for its log) */
static void FAST engio_write_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t (*reg_override_func)(uint32_t, uint32_t) =
    get_engio_reg_override_func();
    int has6804 = 0;   /* set when this is a mode list (contains 6804) */
    h1_want = -1;
    if (*(uint32_t *) regs[0] != 0xFFFFFFFF) crop_pblk();   /* once per hook call */
    if (pv_tap && !crop_x5_a1rec && !(&lvfix_pwr_ev && lvfix_pwr_ev)) crop_pv_set(0);   /* the clip ended without another lvfix frame => native gains */
    {   const int pw = &lvplay_iso_push ? lvplay_iso_push() : 0;   /* synchronously in the hook: Canon rewrites C0F42744 every frame */
        if (pw)
            for (uint32_t *buf = (uint32_t *)regs[0]; *buf != 0xFFFFFFFF; buf += 2)
                if (*buf == 0xC0F42744u) {
                    crop_push_seen++;
                    if (buf[1] != (uint32_t)pw) {
                        buf[1] = (uint32_t)pw;
                        crop_push_sub++;
                    }
                }
    }
    ad0_apply((uint32_t *) regs[0]);   /* AD0: 37AB8 block width = IN-A in the 33K / CENTER_Z native Centre */
    
    if (!reg_override_func)
    {
        /* preset OFF => restore HEAD1 */
        if (crop_h1_cur) for (uint32_t * buf = (uint32_t *) regs[0]; *buf != 0xFFFFFFFF; buf += 2) if (*buf == 0xC0F06804) { h1_put(0); break; }
        crop_diso_tb_native(regs);   /* dual ISO: native Timer B */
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
            has6804 = 1;
            if (is_5D3)
            {
                engio_vidmode_ok = (crop_preset == CROP_PRESET_CENTER_Z || crop_preset == CROP_PRESET_33K)
                ? (old == 0x56601EB)                        /* x5 zoom */
                : (old == 0x528011B || old == 0x2B6011B);   /* 1080p or 720p */
                if (engio_vidmode_ok && old != 0x56601EB && lv_dispsize > 1) crop_lz_n++;
            }
            
        }
    }
    
    if (!is_supported_mode() || !engio_vidmode_ok)
    {
        if (has6804) h1_put(0);   /* other mode (x1 ...) => HEAD1 back to 0 */
        /* don't patch other video modes */
        return;
    }
    
    /* window once per engio list; 3.5K and X0 sets as 33K; x10 keeps center_canon_preview */
    if ((reg_override_func == reg_override_zoom_fps_33k ||
            (reg_override_func == reg_override_zoom_fps && (crop_x5_w == 1803 || cz_x0set(crop_x5_w)) && lv_dispsize != 10)) &&
        *(uint32_t *)regs[0] != 0xFFFFFFFF) {
        x5_win_write();
        crop_edo_n1++;
    }
    /* X0: IN-A + window for UHD / 4K / 3K height (like x5_win_write for 33K) */
    if (reg_override_func == reg_override_zoom_fps && crop_czw && *(uint32_t *) regs[0] != 0xFFFFFFFF) czw_win_write();
    if (!RECORDING && is_5D3 && *(uint32_t *) regs[0] != 0xFFFFFFFF) crop_0815c();   /* C0F0815C once per hook call (all presets) */
    for (uint32_t * buf = (uint32_t *) regs[0]; *buf != 0xFFFFFFFF; buf += 2)
    {
        uint32_t reg = *buf;
        uint32_t old = *(buf+1);
        
        if (reg == 0xC0F4273C) pv_list(buf);   /* preview gains */
        if (reg == 0xC0F42744) pv_plist(buf);   /* preview push */
        int new = reg_override_func(reg, old);
        /* dual ISO: Timer B 3 mod 4 (only where the preset writes it itself) */
        if (new && reg == 0xC0F06014 && crop_diso_tb && crop_diso_seen && !crop_cm_norec && is_5D3)
        {
            int a = (new & ~3) | 3;
            if (a != new) { new = a; crop_diso_tbn++; }
            crop_diso_tbv = new;
        }
        if (new)
        {
            dbg_printf("[%x] %x: %x -> %x\n", regs[0], reg, old, new);
            *(buf+1) = new;
        }
    }
    if (has6804 && h1_want < 0 && crop_preset == CROP_PRESET_1x3 && crop_13_h1 > 0) {   /* 1x3 mode list (LV start) */
        crop_13_h1n++; h1_want = crop_13_h1; }
    if (h1_want >= 0) h1_put(h1_want);   /* list with 6800 (x5): HEAD1 = OB shift (or 0) */
    else if (has6804) h1_put(0);
}

static int patch_active = 0;   /* 0 no hook, 1 preset, 2 dual ISO only, 3 engio only until HEAD1 is back at 0 */

static int crop_diso_hk(void)   /* hooks only for dual ISO (preset OFF = Crop mood 3x3 / OFF) */
{
    /* Expo > Dual ISO > 3x3 modes = Standard => stock (no hook) */
    return is_5D3 && crop_diso_3x3 && !CROP_PRESET_MENU && is_movie_mode() && dual_iso_is_enabled();
}
static volatile int up_busy = 0, up_t = 0;   /* update_patch is running (PropMgr / polling) + time of its last run */
static void update_patch_body(void);
static const cm_fr_t * cm_fr_req(void);   /* Frame rate row targeted by crop_rec (Crop mood section) */
static void update_patch()
{
    up_busy = 1; update_patch_body();
    up_t = get_ms_clock(); up_busy = 0;
}
static void update_patch_body(void)
{
    /* HEAD1 restored (or new preset / dual ISO) => remove the temporary engio hook */
    if (patch_active == 3 && (CROP_PRESET_MENU || !crop_h1_cur || crop_diso_hk()))
    {
        if (ENGIO_WRITE) unpatch_memory(ENGIO_WRITE);
        patch_active = 0;
    }
    if (patch_active == 2 && (CROP_PRESET_MENU || !crop_diso_hk()))   /* leave the "dual ISO only" state (preset selected or dual ISO disabled) */
    {
        unpatch_memory(CMOS_WRITE);
        if (ENGIO_WRITE) unpatch_memory(ENGIO_WRITE);
        patch_active = 0;
    }
    if (!CROP_PRESET_MENU && crop_diso_hk())   /* dual ISO only */
    {
        if (patch_active == 1)   /* coming from a preset (only from PROP_LV_ACTION / DISPSIZE): first remove all preset hooks, as the original OFF branch */
        {
            unpatch_memory(CMOS_WRITE);
            unpatch_memory(ADTG_WRITE);
            if (ENGIO_WRITE) unpatch_memory(ENGIO_WRITE);
            patch_active = 0;
            crop_preset = 0;
        }
        if (!patch_active)
        {
            int e1 = patch_hook_function(CMOS_WRITE, MEM_CMOS_WRITE, &cmos_hook, "crop_rec: dual ISO CMOS[0] (3x3)");
            if (e1) { crop_diso_hkerr = e1; return; }   /* patch slots full => no hook (stock dual ISO) */
            int e2 = ENGIO_WRITE ? patch_hook_function(ENGIO_WRITE, MEM_ENGIO_WRITE, engio_write_hook, "crop_rec: dual ISO Timer B (3x3)") : 0;
            if (e2) { unpatch_memory(CMOS_WRITE); crop_diso_hkerr = e2; return; }
            patch_active = 2; crop_diso_hkn++;
        }
        return;
    }
    
    if (CROP_PRESET_MENU)
    {
        /* latch the Frame rate row for the engio hook BEFORE switching the preset (only when applying = LV start / zoom) */
        if (CROP_PRESET_MENU == CROP_PRESET_mv1080_mv720p)
        {
            const cm_fr_t * r = cm_fr_req();
            cm_fr_run = r->a ? r : &cm_frt[CM_FR_40];   /* the native row (a 0) never reaches preset 14 (cm_3x3_idx); fallback = row CM_FR_40 (39 fps) */
            cm_fr_latch_n++;
        }
        /* latch the 5.8K Frame rate when applying (as the Frame rate row above) */
        crop_og_b6014 = (CROP_PRESET_MENU == CROP_PRESET_FULLRES_LV) ? cm_og_brun() : 0;
        crop_og_h3d = (CROP_PRESET_MENU == CROP_PRESET_FULLRES_LV) ? cm_og_h3d() : 0;   /* latch HEAD3 for 5.8K 7.4 when applying (as Timer B) */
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
            
            patch_active = 1;
        }
    }
    else
    {
        /* undo active patches, if any */
        if (patch_active == 1)
        {
            unpatch_memory(CMOS_WRITE);
            unpatch_memory(ADTG_WRITE);
            crop_preset = 0;
            /* HEAD1 (x5 / 1x3) is not 0 yet and Canon does not rewrite it in native modes (measured: 3x3 shadow 24 after 1x3)
             * => keep the engio hook (without a preset only the h1_put(0) branch in the 1st list with 6804 + dual ISO);
             * polling / the next update_patch removes it. */
            if (ENGIO_WRITE && crop_h1_cur) patch_active = 3;
            else
            {
                if (ENGIO_WRITE) unpatch_memory(ENGIO_WRITE);
                patch_active = 0;
            }
        }
    }
}

/* enable patch when switching LiveView (not in the middle of LiveView) */
/* otherwise you will end up with a halfway configured video mode that looks weird */
PROP_HANDLER(PROP_LV_ACTION)
{
    crop_p25 = crop_p25_req;   /* Frame rate 25 is applied only with an LV start / zoom (like a preset), never in the middle of LV */
    update_patch();
}

/* also try when switching zoom modes */
PROP_HANDLER(PROP_LV_DISPSIZE)
{
    crop_p25 = crop_p25_req;   /* Frame rate 25: applied with LV start / zoom */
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

static MENU_UPDATE_FUNC(cm_old_update);
static MENU_UPDATE_FUNC(cm_old_presets_update);
static MENU_UPDATE_FUNC(target_yres_update)
{
    MENU_SET_RINFO("from %d", max_resolutions[crop_preset][get_video_mode_index()]);
}

static struct menu_entry crop_rec_menu[] =   /* legacy Movie -> Presets (Original): always registered, visibility via cm_menu_vis */
{
    {
        .name       = "Presets",
        .priv       = &crop_preset_cfg,
        .update     = cm_old_presets_update,
        .depends_on = DEP_LIVEVIEW,
        .children =  (struct menu_entry[]) {
            {
                .name   = "set 25fps",
                .priv   = &set_25fps_cfg,
                .update = cm_old_update,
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

static struct menu_entry bitdepth_menu[] =   /* legacy Movie -> Bitdepth (Original) */
{
    {
    .name   = "Bitdepth",
    .priv   = &bitdepth_cfg,
    .update = cm_old_update,
    .max    = 4,
    .choices = CHOICES("OFF", "8 bit", "9 bit", "10 bit", "12 bit"),
    .help   = "Alter bitdepth\n",
    .help2  = "Not active when crop rec set to OFF\n"
    },
};

    static struct menu_entry ratios_menu[] =   /* legacy Movie -> Ratio (Original) */
    {
        {
        .name   = "Ratio",
        .priv   = &ratios_cfg,
        .update = cm_old_update,
        .max    = 3,
        .choices = CHOICES("OFF", "2.39:1", "2.35:1", "16:9"),
        .help       = "Access three global ratios",
        .help2   = "only anamorphic preset\n"
        },
    };

/* === Crop mood: own settings with PRIORITY over the legacy menu ==========================================
 * The name is Danne's pun on a1ex's "Crop mode recording". Only finished, tested settings are listed.
 * Crop mood has its own keys crop.cm_* and does NOT refer to the legacy menu: when cm_mode != 0, cm_sync() sets the effective
 * crop_preset_index / ratios / set_25fps / bitdepth from Crop mood; otherwise they come from the legacy *_cfg
 * (Presets / Ratio / Bitdepth behave unchanged). Position: 1st item of Movie (cm_move_to_top), order of the rest unchanged. */
static CONFIG_INT("crop.cm_mode",   cm_mode,   0);   /* 0 OFF, 1 1x3, 2 3x3, 3 1x1 */
static CONFIG_INT("crop.cm_preset", cm_preset, 0);   /* 1x3: 0 = 5.7K */
static CONFIG_INT("crop.cm_ar",     cm_ar,     0);   /* 0 2.46, 1 2.39, 2 2.35, 3 16:9; 4 2.20, 5 2:1, 6 UHD 16:9 (cm_ari) */
static CONFIG_INT("crop.cm_fps",    cm_fps,    0);   /* 0 = 23.976 (the only verified one) */
static CONFIG_INT("crop.cm_hfr",    cm_hfr,    0);   /* 3x3 Frame rate = row id in cm_frt: 0 = 23.976 native, 1 = 39 fps (timers A 397 / B 1551), 2 = 25p;
                                                      * 3..6 = 45 / 48 / 50 / 59.94 = mode "3x3 HFR" (same cm_mode 2, the family follows the row) */
static CONFIG_INT("crop.cm_hfr_x",  cm_hfr_x,  3);
/* Prefs > Movie menu "Crop presets": 0 = Crop mood (mode / Resolution / Aspect ratio / Frame rate), 1 = Crop presets
 * (category / Preset); both over the same keys. Original = crop.legacy (unchanged). */
static CONFIG_INT("crop.cm_ui",     cm_ui,     0);
/* Crop presets: last preset of each category (cm_ps_id; 0 = none => the category's first preset): 1 Anamorphic, 2 16:9, 3 3:2, 4 HFR */
static CONFIG_INT("crop.cm_lp1",    cm_lp1,    0);
static CONFIG_INT("crop.cm_lp2",    cm_lp2,    0);
static CONFIG_INT("crop.cm_lp3",    cm_lp3,    0);
static CONFIG_INT("crop.cm_lp4",    cm_lp4,    0);
#define CM_CAT_N 5   /* OFF, Anamorphic, 16:9, 3:2, HFR */
/* Frame rate id of the OTHER 3x3 family (3x3 <-> 3x3 HFR keeps each family's last choice, cm_33fam) */
static int * const cm_lpv[CM_CAT_N] = { 0, &cm_lp1, &cm_lp2, &cm_lp3, &cm_lp4 };
static CONFIG_INT("crop.cm_bits",   cm_bits,   0);   /* 0 = 14 bit (the only verified one) */
static CONFIG_INT("crop.cm_p11",    cm_p11,    0);   /* 1x1 preset (index into cm_p11t) */
static CONFIG_INT("crop.cm_p33", cm_p33,
    0); /* 3x3 preset 0 = 1080p 3:2 (1920x1280), 1 = 1080p 16:9 (1920x1080)
         * - same native Canon 1080p read-out (crop_rec OFF / Frame rate row), only the mlv_lite aspect ratio 16:9 (centred vertical crop) */
static CONFIG_INT("crop.cm_fr",     cm_fr,     3);   /* default Full */   /* 1x1 Preview: 3 Full, 4 Centre; anything else -> 3 (cm_norm) */
/* Preview of the CENTER_Z family (3.5K, X0): 3 Full, 0 Centre (native x5 centre); anything else -> 3 (cm_norm). */
static CONFIG_INT("crop.cm_35p",    cm_35p,    3);   /* default Full */
/* Preview 2K: 0 Full = set 1643 with 2K framing (x5rc in lvfix, preview also DURING REC),
 * 1 = 1:1 = set 1641 (every row, sharper; preview also during REC, as 3.3K 16:9 Full). The player always plays 2K clips via set 1643. */
static CONFIG_INT("crop.cm_2kp",    cm_2kp,    0);
/* Legacy menu Movie -> Presets / Ratio / Bitdepth (key crop.legacy).
 * 0 = hidden (default): Crop mood OFF = native Canon and the hidden submenu switches of Presets are forced to 0
 * (zoomaid: a half-press > 300 ms disables crop = breaks the 1x3 preview; isoauto overwrites ISO in the metadata;
 * x3crop / iso* / frame*); 1 = legacy menu. */
static CONFIG_INT("crop.legacy",    cm_legacy, 0);
/* Prefs -> Movie menu selects either Crop mood or the legacy menu, never both.
 * 0 = Crop mood (default): legacy Movie -> Presets / Bitdepth / Ratio completely hidden (shidden also in the core placeholder
 *     slots of src/movie_menu_raw_only.c; without registration dead items stayed there that could not be opened);
 *     Crop mood OFF = native Canon, hidden Presets switches = 0.
 * 1 = Original: legacy menu as in upstream, Crop mood hidden and cm_mode 0 => the sensor is set by the legacy Presets;
 *     switching back to Crop mood restores the mode from crop.legacy_ret. Key crop.legacy: 1 = legacy menu. */
static int crop_mood_legacy(void) { return cm_legacy; }   /* debug kit config readout via crop_get_diag */
static CONFIG_INT("crop.legacy_ret", cm_legacy_ret, 0);   /* Crop mood mode before switching to Original */
static void cm_menu_vis(void);   /* defined after cm_menu */
/* Full-resolution LiveView (e.g. full quality timelapse) + anamorphic full-res: Crop mood choices on top of EXISTING sets of the
 * legacy presets - 1x1 "5.8K 3:2" = crop_presets_5d3[12] (CROP_PRESET_FULLRES_LV, reg_override_fullres_lv), 1x3 "5.7K 1.53" = [13]
 * (CROP_PRESET_anamorph_fullres). Virtual LAST item of the preset list of the mode (tables cm_p11t / cm_p13 and their saved
 * indices unchanged). RAW buffer in SRM = mlv_lite, preview from RAM = lvfix.
 * crop.cm_og = bits: 1 = 5.8K selected in 1x1 (valid only with cm_mode 3), 2 = 5.7K 1.53 selected in 1x3 (only with cm_mode 1);
 * other modes ignore it (old config = unchanged).
 * 5.8K Frame rate = timer B only (6014; A 792, geometry, HEAD3/4 unchanged): 7.4 (B 4095 = original preset) / 6 (5050) / 5 (6060)
 * - MLV fps x1000 = 30303030 / B (fps_get_current_x1000) = 7400 / 6000 / 5000 (fps-engio.c); 5.7K 1.53 only 15 (B 4155 of the
 * original preset => 15003). All of this only in Canon 1080p 23.976. */
static CONFIG_INT("crop.cm_og",    cm_og,    0);
/* 5.8K Frame rate: 0 = 7.4, 1 = 6, 2 = 5 (default 5: 6 fps at 14 bit needs ~132-137 MB/s, beyond the ~121 MB/s of CF+SD, measured) */
static CONFIG_INT("crop.cm_ogfps", cm_ogfps, 2);
static CONFIG_INT("crop.cm_ogp",   cm_ogp,   0);   /* 5.8K Preview: 0 Full (whole frame, 1/3), 1 Centre (centre 1:1 = focus check) */
/* 1x3 Preview: 0 Full (from RAM where cm_ram13_why() allows it, else Full LL runs), 1 Full LL (live develop) */
static CONFIG_INT("crop.cm_prv13", cm_prv13, 0);
/* sw = width on the sensor (1x3 after desqueeze); pv = preview named in the help only when the RAM preview is off (HDMI: Canon preview, cm_og_help) */
typedef struct { const char * name; int mode, cp, w, h, sw; const char * res; const char * pv; } cm_og_t;
static const cm_og_t cm_ogt[3] = {
    { "-", 0, 0, 0, 0, 1, "-", "-" },
    /* longer labels push the Resolution help text over 100 B (truncated) */
    /* mlv_lite 5796 => max_res_x 5784, 3:2 => 3857 => even 3856 (RAW 5936x3930, active 138..5934 x 60..3930) */
    { "5.8K 3:2",  3, 12, 5784, 3856, 5784, "5.8K", "Canon" },
    { "5.7K 1.53", 1, 13, 1920, 3760, 5760, "5.7K", "Canon" },   /* 3:2 with 1x3 (squeeze 1/3) => 3841 => max_res_y 3760 (RAW 2080x3820) => 5760x3760 */
};
typedef struct { const char * lbl; int b; } cm_ogf_t;
static const cm_ogf_t cm_ogft[3] = { { "7.4", 4095 }, { "6", 5050 }, { "5", 6060 } };   /* frame rows (register 6014 = b - 1) */
#define CM_OGF_N 3
#define CM_OG_AF_B 4155   /* 5.7K 1.53: reg_override_anamorph_fullres 0x103A + 1 (the only choice) */
/* choice from the config (also while the player overrides it, for the return) */
static int cm_ogc(void) { return (cm_mode == 3 && (cm_og & 1)) ? 1 : (cm_mode == 1 && (cm_og & 2)) ? 2 : 0; }
/* 5.8K Frame rate 7.4 / 6 / 5. 7.4 (B 4095) uses HEAD3 = 6804 hi + 1 (0xF5D) instead of the original hi + 54 (0xF92):
 * window HEAD3 -> next stream 109 -> 162 rows (3.6 -> 5.35 ms). Cause of the 7.4 mosaic (measured): the ML slurp (vsync only after
 * ReadOutDone = HEAD3) with the RAM preview hooks comes 3.1-3.7 ms after STOP, while the next frame's stream already starts after
 * 3.0-3.4 ms => ch4 misses the frame start / stalls. With 0xF5D (measured): stream start 4.46-4.83 ms after STOP, slurp margin
 * at least +1.24 ms, ch4 completed 256/256 frames with the RAM Full preview and 45/45 during REC (ISR 0.63-0.98 ms before STOP
 * = frame end not cut). fps, read-out, rows and HEAD4 (0xF5B < HEAD3) unchanged. */
#define CM_OG_H3D74 (-53)   /* rows: HEAD3 0xF92 -> 0xF5D, only for 5.8K 7.4 */
static int cm_ogfi(void) { return (unsigned)cm_ogfps < (unsigned)CM_OGF_N ? cm_ogfps : 2; }   /* invalid value => 5 fps */
static int cm_og_b(int k) { return k == 1 ? cm_ogft[cm_ogfi()].b : k == 2 ? CM_OG_AF_B : 0; }   /* timer B (rows) of choice k */
/* = fps_get_current_x1000 (TG 24 MHz / A 792 or 385) */
static int cm_og_fps1k(int k) { const int b = cm_og_b(k); return b ? (int)((k == 1 ? 30303030u : 62337662u) / (uint32_t)b) : 0; }
static int cm_dummy = 0;
static void cm_mlv_set(void);
static volatile int cm_ov_draw_on = 0;             /* overlay watcher is running */
/* An apply (SET) happened during this opening of the menu. On leaving to LV, Canon's dialog flashes for a few ms
 * (close_canon_menu switches the GUI mode back). Do not blank the display at the key press: the ML menu is closed by toggling
 * gui_sem (menu_task: the next give = open); the MENU key gives the semaphore, and a blanked display / changed Canon dialog
 * triggers a second gui_stop_menu from menu_redraw_task while the menu still "is visible" => close + immediately reopen.
 * The watcher blanks the display only when the menu closes (single give); then a full LV restart follows. */
static volatile int cm_menu_applied = 0, cm_exit_ov = 0;   /* cm_exit_ov: time of the exit key press */
/* On exit only switch the display off/on (no black overlay). Watcher without drawing: the display blanks once as soon as the
 * ML menu closes (menu_close clears menu_shown right at its start), i.e. only after the SINGLE close by the key (blanking at the
 * key press => second gui_stop_menu => back in the menu). Ends by itself (blanked or after 1 s). */
static void cm_exit_watch(void * unused)
{
    for (int t = 0; t < 1000 && cm_exit_ov; t += 5)
    {
        if (!gui_menu_shown()) { display_off(); return; }
        msleep(5);
    }
}
static void cm_ov_start(int draw_now);
static struct menu_entry cm_menu[];
/* 5.7K 1x3 24p - mlv_lite recording (verified 1920x2340 and 1360x2296; 2.39 / 2.35 computed via skip_*).
 * Additional crops INSIDE the 5.7K read-out with a REAL crop of the preview (lvfix te2): index = cm_ar. 4 2.20 / 5 2:1 / 6 UHD
 * = read-out of 2.46 (0x0962011B, ratios 0 => REC window and 1x3 set as 5.7K 2.46) + narrower active RAW area (cm_13sk,
 * raw_info_update_cbr), mlv_lite 5796 + Aspect (cm_mlv_set). Heights = mlv_lite calc_res_y (res_x * den / num integer,
 * / squeeze 1/3, +1, even; lossless): 1712*10/22 = 778 => 2334, 1552/2 = 776 => 2328, 1280*9/16 = 720 => 2160.
 * Widths are multiples of 8 (raw_pixblock), RAW centre x 1112 as 2.46 / 16:9. */
#define CM_AR_N 7
static const int    cm_57w[CM_AR_N] = { 1920, 1808, 1808, 1360, 1712, 1552, 1280 };
static const int    cm_57h[CM_AR_N] = { 2340, 2268, 2300, 2296, 2334, 2328, 2160 };
static const int cm_57w25[4] = { 1832, 1720, 1720,
    1320 }; /* 1x3 25p is no longer recorded; the 25p tables stay ONLY for crop_mood_13_name (the lvplay gallery names old clips on the card);
             * 25p: recording at 1x3 25.000 (read-out 2296 rows; mlv_lite calc_res_y from calc_skip_offsets); 2.46 crop 1832 (1920 = 2.58:1) */
static const int    cm_57h25[4] = { 2234, 2160, 2196, 2228 };   /* crops 4..6 have no 25p (1x3 25p disabled by p25_cap; lvfix te2 only for DEV 2266) */
static int cm_ari(void) { return (unsigned)cm_ar < (unsigned)CM_AR_N ? (int)cm_ar : 0; }   /* valid 1x3 ratio index (old configs 0..3 unchanged) */
static int cm_13w(int r) { const int a = (unsigned)r < (unsigned)CM_AR_N ? r : 0; return cm_57w[a]; }   /* 1x3 recording width (23.976 only) */
static int cm_13h(int r) { const int a = (unsigned)r < (unsigned)CM_AR_N ? r : 0; return cm_57h[a]; }
/* estimated 14-bit lossless data rate MB/s = px x 23.976 x 0.95 B/px (5.7K measured 4.1-4.4 MB/frame; scaled by px) */
static int cm_13mbs(int r) { return cm_13w(r) * cm_13h(r) / 1000 * 2277 / 100000; }
static const char * cm_arn[CM_AR_N] = { "2.46", "2.39", "2.35", "16:9", "2.20", "2:1", "16:9" };   /* decimal ratios without ":1" */
/* ratios (read-out 6804 / HEAD3 / calc_skip_offsets in the hooks) for the 1x3 ratio; 4..6 = read-out of 2.46, 1..3 too while Full runs from RAM (cm_ram13_run)
 */
static const unsigned char cm_rt13[CM_AR_N] = { 0, 1, 2, 3, 0, 0, 0 };
static const short cm_13sk[CM_AR_N][3] = { { 0 }, { 0 }, { 0 }, { 0 }, { 256, 112, 0 }, { 336, 192, 0 },
    { 472, 328, 60 } }; /* skip_left/right/bottom (RAW width 2080):
                         * 2.20 RAW x 256..1968, 2:1 336..1888, UHD 472..1752 and rows 60..2281 (mlv_lite sy 120 => recording RAW 120..2279 inside the develop
                         * even with +-17 rows of model error) */
/* Preset = a CONCRETE resolution + ONE ratio (not Danne's Highest/Higher x Aspect). The table is the single source; the menu only
 * reads it. Name = width x 3 in K + ratio. Only presets with a tested preview.
 * Order by width (= Resolution list and RATE menu); the saved key is cm_ar (cm_preset is only stored) => reordering does not
 * change old configs. */
typedef struct { const char * name; int ar; const char * res; } cm_p13_t;   /* res = recording width x3 in K (as Danne) for the main row */
static const cm_p13_t cm_p13[] = { { "5.7K 2.46", 0, "5.7K" }, { "5.4K 2.39", 1, "5.4K" }, { "5.4K 2.35", 2, "5.4K" }, { "5.1K 2.20", 4, "5.1K" },
                                   { "4.7K 2:1", 5, "4.7K" }, { "4.1K 16:9", 3, "4.1K" }, { "UHD 16:9", 6, "UHD" } };
static const cm_p13_t cm_p13_25[] = { { "5.5K 2.46", 0, "5.5K" }, { "5.4K 2.39", 1, "5.4K" }, { "5.4K 2.35", 2, "5.4K" }, { "5.1K 2.20", 4, "5.1K" },
    /* 1x3 25p = narrower recording (1832 / 1320 x 3 = 5496 / 3960); order and .ar as cm_p13; used only by crop_mood_13_name (old clips) */
    { "4.7K 2:1", 5, "4.7K" }, { "4.0K 16:9", 3, "4.0K" }, { "UHD 16:9", 6, "UHD" } };
#define CM_P13_N ((int)(sizeof(cm_p13) / sizeof(cm_p13[0])))
static int cm_p13_idx(void) { for (int i = 0; i < CM_P13_N; i++) if (cm_p13[i].ar == cm_ari()) return i; return -1; }
static int cm_p13_of(int ar) { for (int i = 0; i < CM_P13_N; i++) if (cm_p13[i].ar == ar) return i; return 0; }   /* table row for a ratio (player override) */
/* 1x1 = crop_rec CROP_PRESET_33K (crop_presets_5d3[3]; native Canon x5, crop_rec switches to zoom x5 by itself - polling
 * "CENTER_Z/33K && lv_dispsize == 1"), native preview with Global Draw OFF; live LV = the centred 1:1 window of the recording.
 * Ratio = only the mlv_lite aspect ratio (sensor read-out 3424x1896 unchanged; mlv_lite centres the crop vertically
 * => the preview centre is valid for all ratios). Height = mlv_lite calc_res_y (res_x*den/num + 1, even): 1836 / 1366 / 1388. */
/* czw = CENTER_Z read-out variant (czw_tab; 0 = unchanged, rows without the field) */
/* x5w = lvfix preview set (0 = native x5 centre) */
/* w = recording width, ri/rs = mlv_lite Resolution (index/text), cp = crop_presets_5d3 index, pv = preview description */
typedef struct { const char * name; int ai; const char * as; int h; int x5w; int w; int ri; const char * rs; int cp; const char * pv; int czw; } cm_p11_t;
/* 3.3K and 3K = read-out of 3.3K x5 (crop_rec 33K), recording = centred mlv_lite crop (width + ratio);
 * 2K = same read-out + set 1641 (full 1:1 preview, every row); 3.5K = CENTER_Z x5. Height = mlv_lite calc_res_y (width*den/num + 1, even). */
static const cm_p11_t cm_p11t[] = {   /* order = CHOICES of the 1x1 Preset item (index = saved cm_p11; 0 = 3.3K 16:9 unchanged) */
    { "3.3K 16:9", 10, "16:9", 1836, 1643, 3264, 11, "5796", 3, "Full / Centre" },   /* pv = Preview choices only; the help text must fit 700 px */
    { "3.3K 2.39", 5, "2.39:1", 1366, 1643, 3264, 11, "5796", 3, "Full / Centre" },
    { "3.3K 2.35", 6, "2.35:1", 1388, 1643, 3264, 11, "5796", 3, "Full / Centre" },
    { "3.5K 2.39", 5, "2.39:1", 1472, 1803, 3520, 9, "3520", 5, "Full / Centre" },
    { "3.5K 2.35", 6, "2.35:1", 1498, 1803, 3520, 9, "3520", 5, "Full / Centre" },
    { "3K 16:9", 10, "16:9", 1728, 1643, 3072, 8, "3072", 3, "Full / Centre" },
    { "3K 2.39", 5, "2.39:1", 1286, 1643, 3072, 8, "3072", 3, "Full / Centre" },
    { "3K 2.35", 6, "2.35:1", 1308, 1643, 3072, 8, "3072", 3, "Full / Centre" },
    { "2.8K 16:9", 10, "16:9", 1620, 1643, 2880, 7, "2880", 3, "Full / Centre" },
    { "2.8K 2.39", 5, "2.39:1", 1206, 1643, 2880, 7, "2880", 3, "Full / Centre" },
    { "2.8K 2.35", 6, "2.35:1", 1226, 1643, 2880, 7, "2880", 3, "Full / Centre" },
    { "2.5K 16:9", 10, "16:9", 1440, 1643, 2560, 6, "2560", 3, "Full / Centre" },
    { "2.5K 2.39", 5, "2.39:1", 1072, 1643, 2560, 6, "2560", 3, "Full / Centre" },
    { "2.5K 2.35", 6, "2.35:1", 1090, 1643, 2560, 6, "2560", 3, "Full / Centre" },
    { "2K 16:9", 10, "16:9", 1080, 1641, 1920, 4, "1920", 3, "Full / 1:1" },   /* Full = set 1643, 1:1 = set 1641 (cm_2kp) */
    /* X0: wider / taller CENTER_Z (czw_tab); preview Full / Centre (x5w = Full set);
     * the player uses the X0 Full set of the clip's preset (cm_p5x0_ok: only when the output accepts the set: LCD, and HDMI 1080
     * = X0 rows in lvfix x5h_tab). Appended at the end of the table (saved cm_p11 indices unchanged; the Resolution list is sorted
     * by width in cm_lists). Height = calc_res_y clipped to max_res_y (hi - 62). */
    { "4K 2.71", 3, "2.67:1", 1510, 2031, 4096, 10, "4096", 5, "Full / Centre", 2 },   /* 4096x1510 (2.67 => 1537 > max 1510) */
    /* Full = set 1905 (lvfix), Centre = native x5 centre */
    /* replaces UHD 2.39 3840x1604 (data gap only 3.72 ms) at the same index => read-out 0x63E; saved configs now show UHD 2.50 */
    { "UHD 2.50", 4, "2.50:1", 1536, 1905, 3840, 10, "4096", 5, "Full / Centre", 1 },
    { "3K 1.60", 12, "3:2", 1920, 1545, 3072, 8, "3072", 5, "Full / Centre", 3 },   /* Full = set 1545 */     /* 3072x1920 (3:2 => 2049 > max 1920) */
    /* 2K 3:2 (1920x1280 open gate in 1:1): read-out of 3.3K x5 (33K) as 2K 16:9, recording 1920x1280 (3:2 => 1281 => 1280)
     * @ RAW 824..2743 x 338..1617; preview only Full = set 1643 (set 1641 covers 1184 rows < 1280) with x5rc framing => LCD 720x480
     * (emulated). Appended at the end of the table (saved cm_p11 indices and lvtest T2 indices unchanged). */
    { "2K 3:2", 12, "3:2", 1280, 1643, 1920, 4, "1920", 3, "Full" },
    /* 3.5K 2.20 instead of the impossible 3.5K 16:9 (the sensor cannot read 3520x1980 at 24p): 3520x1600 = maximum recording of
     * the 3.5K Full REC read-out (set 1803, hi 0x67E; measured: 3584x1600, 18 clips, 0 errors); rows 60..1659 in all Previews
     * (C35_HCEN => crop_c35t); LCD framing x5rc (emulated). Appended at the end of the table (saved cm_p11 indices and lvtest T2
     * indices unchanged; Aspect ratio 3.5K = 2.39 / 2.35 / 2.20 in table order). */
    { "3.5K 2.20", 7, "2.20:1", 1600, 1803, 3520, 9, "3520", 5, "Full / Centre" },
};
#define CM_P11_N ((int)(sizeof(cm_p11t) / sizeof(cm_p11t[0])))
static int cm_p11e(void);   /* effective 1x1 preset (the player override cm_play_p11 takes precedence over the config cm_p11) */
#define CM_P11 (cm_p11t[cm_p11e()])
/* CENTER_Z with Preview Full / Centre choice (cm_35p): 3.5K, UHD 2.50, 3K 1.60, 4K 2.71 */
static inline int cm_czf(int x5w) { return x5w == 1803 || cz_x0set(x5w); }
/* 3.3K read-out with Preview Full / Centre choice (cm_fr); 2K 3:2 = the same set, Full only */
static inline int cm_33f(const cm_p11_t *p) { return p->x5w == 1643 && p->w > 1920; }
#define CM_33K_IDX 3   /* crop_presets_5d3[3] = CROP_PRESET_33K */
/* 3.3K: wider preview develop (step toward the whole frame). RAM only (always native after power-on).
 * crop_x5_w_req = menu choice (lvfix immediately rewrites its te2 x5 rows from it; effective only at init); crop_x5_w = APPLIED
 * width, set right before the LV restart (cm_lv_apply / cm_lv_apply_menu) => the window 383D4/DC here and the lvfix set
 * (SSLT/SSDEV) switch at the same init. */

/* Temporary mode for the player (crop_mood_play): RAM only, the config crop.cm_mode is not changed
 * (power-off during playback => original mode after start). 0 = none, 1 = 1x3 5.7K 2.46, 2 = 3x3 1080p 3:2, 3 = 1x3 16:9, 4 = 1x1 preset,
 * 5 = 3x3 HFR row cm_play_h7 in Canon 720p (PS7: the 59.94 player session runs in 50p - in 59.94 LV Canon's tasks take 89-97 % CPU
 * and the decoder starves [measured]). */
static volatile int cm_play_ovr = 0;
static volatile int cm_play_h7 = CM_FR_H0 + 2;   /* cm_frt row of override 5 (CM_FR_H0 + pi; default 50p) */
/* crop_mood_play | 0x1000 = override like a MENU CHOICE (Preview, sets 1649 / 2K / 3.5K, magnifier, 3x3 bit depth from the config),
 * only for the lvtest T2 test (recording 3.3K 16:9 via the plain player override used set 1643 instead of 1649 => RD 11.5 ms,
 * compression 1 s, ASSERT). The player itself (without the bit) is unchanged. */
static volatile int cm_play_cfg = 0;
static volatile int cm_play_fr = -1;   /* lvtest A_FR: Frame rate row 23.976 / 25 / 39 for the 3x3 override with 0x1000 (id in cm_frt; -1 = 23.976); RAM only */
/* cm_play_ovr 4 = 1x1 preset of the clip (cm_play_p11) with Preview Full, so the player handles clips of all modes (RAM only;
 * the config cm_mode/cm_p11/cm_fr/cm_35p and the mlv_lite Resolution stay unchanged => power-off during playback = original mode
 * after start). CM_11 = effectively Crop mood 1x1. */
static volatile int cm_play_p11 = -1;
/* Geometry of the 1x3 player override = crop_mood_play(1 | g << 16) = the live LV of that preset: g 1 (2.39) / 2 (2.35) => ratios
 * cm_rt13[g] = g => read-out 0x093A011B, key cm_geo() = g; g 4 (2.20) / 5 (2:1) / 6 (UHD) => ratios 0 (read-out of 2.46) and key
 * cm_geo = g. lvfix te2 c13x_t[g] crops the LCD to the clip columns; without it the clips did not reach the sides in the
 * player. 0 = 2.46 (4.1K = mode 3, gallery). RAM only; returning with crop_mood_play(0) => 0. */
static volatile int cm_play_g13 = 0;
/* When the player selects a 1x1 target (prep) in x1, polling would enter x5 by itself (end of crop_rec_polling_cbr:
 * 33K/CENTER_Z && x1) BEFORE the cm_lv_apply_menu restart switches crop_lv_target (lvfix) => hold until the restart ends
 * (max 10 s). The menu avoids this because polling under the menu ends earlier. */
static volatile int cm_p5_hold = 0, cm_p5_hold_t = 0;
/* exported (weak, lvfix X5HZ): 4 = 1x1 player override; set by cm_sync BEFORE the LV restart, lvfix selects te2 by it */
int crop_mood_play_now(void) { return cm_play_ovr; }
#define CM_11 (cm_play_ovr == 4 || (!cm_play_ovr && cm_mode == 3 && !(cm_og & 1)))   /* 1x1 5.8K is not an x5 mode (no a1 / 1643 set, magnifier, REC block) */
#define CM_OG (cm_play_ovr ? 0 : cm_ogc())   /* effectively targeted 5.8K (1) / 5.7K 1.53 (2) */
static int cm_p11e(void)
{
    return (cm_play_ovr == 4 && (unsigned)cm_play_p11 < (unsigned)CM_P11_N) ? cm_play_p11 : ((unsigned)cm_p11 < (unsigned)CM_P11_N ? cm_p11 : 0);
}
/* 1x3 GEOMETRY key (lvfix te2, lvplay class, cm_lv_ratios) = ratios (0..3); for crops inside the 2.46 read-out the ratio index
 * 4..6. Computed from variables that cm_sync sets with a single write each (ratios, crop_preset_index, cm_mode, cm_play_ovr, cm_ar)
 * => no transient value for the lvfix ctl_task (20x/s). Player (cm_play_ovr) / 25p => ratios (override 1 | g << 16
 * => ratios = cm_rt13[g] = g => cm_geo returns g 1 / 2 without its own branch). */
/* player override of a crop inside the 2.46 read-out (cm_play_g13 written before cm_play_ovr) */
static int cm_geo(void) {
    return (cm_play_ovr == 1 && cm_play_g13 >= 4)                                                                      ? cm_play_g13
           : (ratios == 0 && crop_preset_index == 1 && cm_mode == 1 && !cm_play_ovr && !crop_p25_req && cm_ari() >= 4) ? cm_ari()
                                                                                                                       : ratios;
}
int crop_rec_ratio(void) { return set_25fps ? -1 : cm_geo(); }   /* 0 2.46, 1 2.39, 2 2.35, 3 16:9, 4 2.20, 5 2:1, 6 UHD; 25p = -1 (different geometry) */
/* active RAW area of crops inside the 2.46 read-out (raw_info_update_cbr, not a hook; RAM only, no HW read) */
static void cm_13cut(int * l, int * r, int * b)
{
    const int g = cm_geo();
    if (g >= 4 && g < CM_AR_N && !crop_p25) { *l = cm_13sk[g][0]; *r = cm_13sk[g][1]; *b = cm_13sk[g][2]; }
    if (ratios && cm_ram13_run()) *b += CM13_DROWS;   /* 2.39 / 2.35 / 16:9 in the 2.46 read-out: the same rows as in their own */
}
/* register 6014 for update_patch_body (player / legacy Presets => 0 = preset formula) */
static int cm_og_brun(void) { return CM_OG == 1 ? cm_og_b(1) - 1 : 0; }
static int cm_og_h3d(void) { return (CM_OG == 1 && cm_ogfi() == 0) ? CM_OG_H3D74 : 0; }   /* requested HEAD3 shift (5.8K 7.4) */
/* Export (weak) for lvfix (open-gate RAM preview, config line, LVR) and lvplay: cfg 0 = effective choice (1 5.8K, 2 5.7K 1.53,
 * 0 otherwise), 1 = open-gate preview request (1 Full, 2 Centre; 0 = Crop mood does not want it), 2 = fps x1000 of the choice,
 * 3 = B lines of the choice, 4 = B register applied in the hook (0 = preset formula), 5 = choice from config (cm_ogc) */
/* 5.8K: preview Full / Centre developed from RAM by lvfix (during REC at 5 / 6 fps; at 7.4 fps lvfix forces Centre during REC).
 * The pink tint of that preview was a Bayer phase error and the short 5.8K recordings were caused by buffer slots, not by the
 * preview. On HDMI the Canon preview is kept (the RAM preview is an LCD-only path). The lvdbg switch
 * "Open gate preview (test)" (Full / Centre) stays for development. */
int crop_mood_og(int cfg)
{
    const int k = CM_OG;
    switch (cfg)
    {
        case 0: return k;
        case 1:
            return (&lvfix_ext && lvfix_ext && !cm_og_ext_ok()) ? 0
                   : k == 1                                     ? (cm_ogp ? 2 : 1)
                   : k == 2                                     ? 1
                            : 0; /* HDMI => Canon preview (the RAM preview is LCD only). 5.7K 1.53 from RAM, Full only (Canon showed only the cropped top part;
                                  * measured RD 10.0-13.8 ms, RAW 100 % live). 7.4 fps: Full / Centre by choice outside REC (HEAD3 hi + 1);
                                  * during REC at 7.4 fps lvfix forces Centre */
        case 2: return cm_og_fps1k(k);
        case 3: return cm_og_b(k);
        case 4: return crop_og_b6014;
        case 5: return cm_ogc();
    }
    return 0;
}
/* Hide the Canon zoom indicator ("x5" + position frames) in Crop mood 1x1: UpdateLvAvailableAreaIndicator 0xFF637B38 draws it
 * only at zoom 5/10 ([r5,#0x50]); patching one instruction ldr r0,[r5,#0x50] -> mov r0,#0 always takes the hide branch
 * (cache index 0x560 is free). No hook, no task; takes effect at Canon's next decision (LV start / zoom change).
 * crop_zi_ret: 0 active, -99 inactive, otherwise patch error (4 = no free slots). */
#define ZI_ADDR 0xFF637D74u
#define ZI_ORIG 0xE5950050u   /* ldr r0,[r5,#0x50] */
#define ZI_NEW  0xE3A00000u   /* mov r0,#0 */
static int crop_zi_ret = -99;
static void zi_apply(void)
{
    /* also the 1x1 player override */
    /* zi_go = transition 10x -> 5x */
    /* in zoom mode (5x/10x) the Canon indicator stays visible */
    const int want = is_5D3 && CM_11 && !crop_zm && (lv_dispsize != 10 || zi_go);
    if (want && crop_zi_ret != 0) crop_zi_ret = patch_instruction(ZI_ADDR, ZI_ORIG, ZI_NEW, "crop_rec: hide Canon zoom indicator in 1x1");
    else if (!want && crop_zi_ret == 0) { unpatch_memory(ZI_ADDR); crop_zi_ret = -99; }
}
volatile int crop_cm_norec = 0;   /* 1x1 Crop mood => lvfix blocks REC */
/* Crop mood 3x3 = crop_rec without a preset => the analog reduction (ADTG 888x during REC) is not applied; Bit depth is met here
 * with mlv_lite digital gain (branch 0x12 + SHAD 08030, like ML "12-bit lossless"; measured white level 5586). Value = target bits (0 = 14). */
volatile int crop_cm_ldbits = 0;
/* Preview choices: Full / Centre. Full = the RD set that also runs during REC (K5 1643, 3.5K 1803). A stored value of a removed
 * choice (older configs) becomes Full (cm_norm). */
static void cm_norm(void) { if (cm_fr != 4) cm_fr = 3; if (cm_35p != 0) cm_35p = 3; }
/* 3.3K 16:9 Full = the sharp K5 1643 set. On HDMI K5 with the zoom copy gives Compression error -2/-3 during REC (measured) => when
 * lvfix has to use that copy, Full falls back to K9 1649 (softer, cm_x5set). */
static int cm_fs_preset(void) { return CM_P11.x5w == 1643 && CM_P11.w == 3264 && CM_P11.h == 1836; }
/* 2K 16:9: 1 = Full (K5 1643), 0 = 1:1 (1641). On HDMI always 1:1 (canvas 1920x1080 without scaling and without the zoom copy), K5 only when lvfix refuses that
 * canvas. */
static int cm_2k_k5(void) { return (&lvfix_ext && lvfix_ext) ? !(&lvfix_t4_ok && lvfix_t4_ok(1641, (1920u << 16) | 1080u)) : !cm_2kp; }
/* 3 = Full = sharp K5. On HDMI K5 only without the zoom copy (T4: RD as short as on the LCD), otherwise K9. */
static int cm_fs_sharp(int fr) { return fr == 3 && (!(&lvfix_ext && lvfix_ext) || (&lvfix_t4_ok && lvfix_t4_ok(1643, (3264u << 16) | 1836u))); }
static int cm_step(int v, int delta, const int *seq, int n)
{
    int i = 0;
    while (i < n && seq[i] != v) i++;
    if (i >= n) i = 0;
    return seq[(i + (delta < 0 ? n - 1 : 1)) % n];
}
/* Crop mood 1x3 and 1x1 force sensor timers for 23.976 (1x3 A 385 / B 2600, 1x1 A 472 / B 2121) and the whole FIRE timing
 * (blanking, HP timers) is measured only in Canon 1080p 23.976; Canon 25/30p (PAL/NTSC default) and 720p 50/60 were never tested
 * => outside that mode nothing is applied: Crop mood 1x3/1x1 = Canon native (like 3x3) + a warning in the menu. cm_sync runs on
 * every polling tick, so a change in the Canon menu (LV stopped) takes effect before LV starts again. 3x3 uses the Canon fps. */
static int cm_fps_off(void) { return is_movie_mode() && video_mode_fps != 24; }
/* Frame rate 25 in Crop mood 1x3 / 1x1 with Canon 1080p 23.976. The FIRE timing is measured only at 23.976 => 25p keeps all
 * windows in ms as in 24p (frame 40.0 instead of 41.7 ms):
 *  1x3: geometry and FIRE unchanged (6804 0x0962011B / 0x093A011B, HEAD3 0x930) => only a shorter line: A 367 / B 2616 = 24.998 fps
 *       (MLV 24998/1000, -0.0075 %) => H3->VD 264 lines x 15.29 us = 4.04 ms (24p 3.98 measured), SSLT margin 2272 -> VD 5.26 ms.
 *       Exactly 25.000 would need A 375 / B 2560 (H3->VD 3.25 ms => STOP->START window below the 2.73 ms threshold) or A 320 (-17 %).
 *       A below 385 in 1x3 was never measured (a1ex 3x3 1080p min 398, x5 510 "black bar on the right" in fps-engio.c;
 *       1:1 model W/8 + 44 = 304). The 1x3 25p mode is disabled (see p25_cap).
 *  1x1 (33K x5): A 472 is at the sensor limit (3424/8 + 44, measured) => fewer lines: A 480 / B 2000 = exactly 25.000, readout
 *       6804 hi / HEAD3 1712 (cut 186 at the bottom, recording in place - crop_rec_ycut / mlv_lite) => blanking 288 lines x 20 us
 *       = 5.76 ms >= 5.37 ms (measured minimum) also in the Centre / 2K 1:1 sets.
 *       Only recordings <= P25_11_HMAX (last recorded line 59 + (1836 + h)/2 + RD K5 8 + RAW V hi-3 <= 1712): 3.3K/3K/2.8K 2.39
 *       and 2.35, all 2.5K, 2K. 3.3K/3K/2.8K 16:9 (need 1899/1845/1799 lines => blanking 2.0-4.0 ms) and 3.5K (A 512 = limit,
 *       5.06/4.84 ms) are not supported => 23.976 only.
 * Player / T2 (cm_play_ovr) always 23.976. Default cm_25p 0 = unchanged. */
static CONFIG_INT("crop.cm_25p", cm_25p, 0);   /* Frame rate 1x3 / 1x1: 0 = 23.976, 1 = 25 */
#define P25_11_HMAX (2 * (P25_33K_HI - 71) - 1836)   /* = 1446: (1836 + h)/2 + 59 + 12 <= P25_33K_HI */
/* 1x1 25p is disabled in v1.0 (not in the menu): in 25p the RAW black level just below the image (end of readout 1712) is
 * shifted down by ~1000 DN, differently per channel and depending on the scene (measured; never in 24p); the cause is
 * presumably the sensor/AFE, not DIGIC. 1 => Frame rate 25 in 1x1 back (menu, RATE, crop_p25 = 3). 3x3 25 fps (cm_frt) is not affected. */
#define P25_11_ON 0
static int p25_cap(int mode, int p11)   /* can the mode run 25p? (only 1x1 33K readout with a recording <= P25_11_HMAX lines) */
{
    /* 1x3 25p disabled: the bands in the preview grew and REC ended with Err70 */
    return P25_11_ON && mode == 3 && (unsigned)p11 < (unsigned)CM_P11_N && cm_p11t[p11].cp == CM_33K_IDX && cm_p11t[p11].h <= P25_11_HMAX;
}
static int cm_25p_ok(int mode) { return p25_cap(mode, cm_p11e()); }   /* for the Frame rate menu (3x3 integration: line "25" only when 1) */
/* crop_p25 code for the choice (only 1x1 = 3); 5.8K / 5.7K 1.53 never 25p */
static int p25_code(int mode, int p11) { return (cm_25p && !cm_fps_off() && !cm_ogc() && p25_cap(mode, p11)) ? 3 : 0; }
/* Crop mood 3x3 -> Frame rate "39" = the old preset "mv1080p 40fps" with B 1551 (crop_presets_5d3[14], reg_override_mv1080_mv720p).
 * Frame rate = table cm_frt (next to reg_override_mv1080_mv720p): every row with a != 0 = preset 14 with the row's timers, geometry
 * 6804 native 0x0528011B => Canon 3:2 preview unchanged, lvfix FIRE does not start (crop_preset_index != 1), recording 1920 x h lines.
 * Bit depth as in 3x3, digitally (bitdepth 0, crop_cm_ldbits). Only Canon 1080p 23.976 (timing measured only there; the Canon menu
 * is not switched), otherwise Canon native + warning. Player / T2 override (cm_play_ovr 2) = 3x3 24p unchanged. */
#define CM_HFR_IDX   14      /* crop_presets_5d3[14] = CROP_PRESET_mv1080_mv720p (table order must not change - lvfix/lvplay read indexes 1/3/5) */
static int cm_hfr_off(void) { return is_movie_mode() && (video_mode_fps != 24 || video_mode_resolution != 0); }
/* unknown id (config from a newer build) => 23.976 */
static int cm_fr_row(int id) { for (int i = 0; i < CM_FR_N; i++) if (cm_frt[i].id == id) return i; return 0; }
static int cm_fr_hfr(int id) { return cm_frt[cm_fr_row(id)].cp7 != 0; }   /* the row belongs to the family "3x3 HFR" (45 / 48 / 50 / 59.94) */
/* 3x3 with a 45-59.94 row (Canon 720p presets): Crop mood 1080p 16:9 45 / 1050p / 960p / 804p, Crop presets category HFR */
static int cm_hfrm(void) { return cm_mode == 2 && cm_fr_hfr(cm_hfr); }
/* Switch the 3x3 family (0 = "3x3" 23.976 / 25 / 39, 1 = "3x3 HFR" 45 / 48 / 50 / 59.94): each family keeps its last Frame rate
 * (crop.cm_hfr = active family, crop.cm_hfr_x = the other one); an id of the wrong family (first switch) => first row of the family. */
static void cm_33fam(int f)
{
    f = f ? 1 : 0;
    if (cm_fr_hfr(cm_hfr) == f) return;
    const int o = cm_hfr; cm_hfr = cm_hfr_x; cm_hfr_x = o;
    if (cm_fr_hfr(cm_hfr) != f) cm_hfr = cm_frt[f ? CM_FR_H0 : 0].id;
}
/* Crop mood 3x3 = the choice; old Presets (index 14) = 40p */
static const cm_fr_t * cm_fr_cfg(void) { return &cm_frt[cm_mode == 2 ? cm_fr_row(cm_hfr) : CM_FR_40]; }
/* v1.0: the original 720p preset row runs */
static int cm_fr_720(const cm_fr_t * r) { return r->cp7 && is_720p() && (video_mode_fps == 50 || video_mode_fps == 60); }
#define CM_T2FR (cm_play_ovr == 2 && cm_play_cfg && cm_play_fr >= 0)   /* T2 override 3x3 with a Frame rate row */
static const cm_fr_t * cm_fr_req(void) { return CM_T2FR ? &cm_frt[cm_fr_row(cm_play_fr)] : cm_fr_cfg(); }   /* target (T2 override; without it = cm_fr_cfg) */
/* 3x3 recording height (HFR: full readout) */
static int cm_33h(void) { const cm_fr_t * r = cm_fr_req(); return (cm_p33 == 1 && !r->cp7 && r->h > 1080) ? 1080 : r->h; }
static const char * cm_33ar(void) { return cm_p33 == 1 ? "16:9" : "3:2"; }
static int cm_33w169(void) { return cm_p33 == 1 || cm_fr_row(cm_hfr) == CM_FR_H0; }   /* 3x3 1080p 16:9 (45 fps is 1080p 16:9 whatever p33 says) */
/* aspect ratio of an HFR row (2nd word of hn) */
static const char * cm_hfr_ar(const cm_fr_t * r) { const char * a = r->hn ? r->hn : "- -"; while (*a && *a != ' ') a++; return *a ? a + 1 : a; }
/* Export (weak) for lvfix - Crop mood 3x3 16:9 with a row without dev (23.976 / 25 / 40) => lvfix crops the preview to the
 * recorded lines; without lvfix (LV fix OFF, HDMI / AV) the Canon bars depend only on ui.cbars. Not for the player (cm_play_ovr).
 * By design the crop is real; keeping the Canon bars would only simulate it. */
static volatile int cm_play_169 = 0;   /* player override 3x3 WITH 16:9 crop (crop_mood_play 2 | 0x2000: 3x3 16:9 clip from 1x3 / 3x3 3:2) */
static int cm_c169_row(const cm_fr_t * r) { return r->fps1k <= 25000; }   /* 40p with the crop => ch5 stalls after REC (2x LAD, measured) => only 23.976 / 25 */
/* player always 24p */
int crop_mood_c169(void) { return cm_play_ovr ? (cm_play_ovr == 2 && cm_play_169) : (cm_mode == 2 && cm_p33 == 1 && cm_c169_row(cm_fr_req())); }
/* 16:9 crop from the configuration (without the player override) - queried on return */
static int cm_c169_cfg(void) { return cm_mode == 2 && cm_p33 == 1 && cm_c169_row(cm_fr_cfg()); }
/* v1.0: 45-59.94 = original 720p preset */
static int cm_3x3_idx(void) { const cm_fr_t * r = cm_fr_cfg(); if (cm_mode != 2) return 0; if (r->cp7) return cm_fr_720(r) ? r->cp7 : 0;
    return (r->a && !cm_hfr_off()) ? CM_HFR_IDX : 0; }   /* 3x3 preset from the config (without the player override) */
/* preset for the T2 3x3 override with a row (23.976 / 25 / 39) */
static int cm_3x3_t2idx(void) { const cm_fr_t * r = cm_fr_req(); return (r->a && !r->cp7 && !cm_hfr_off()) ? CM_HFR_IDX : 0; }
/* Export (weak) for lvfix (SK_MODE, config line, LVR) and lvplay (lv_mode_of). cfg 0 = fps x1000 of the row crop_rec targets
 * (preset 14 selected; 0 = native / Canon fps); 1 = menu choice id (crop.cm_hfr); 2 = A << 16 | B and 3 = HEAD3 << 16 | HEAD4 of the
 * row RUNNING in preset 14 (0 = preset 14 inactive); 4 = number of row captures. */
int crop_mood_hfr(int cfg)
{
    const int run = patch_active == 1 && crop_preset == CROP_PRESET_mv1080_mv720p;
    const cm_fr_t * r = cm_fr_run;
    switch (cfg)
    {
        case 0: return (is_5D3 && crop_presets && CROP_PRESET_MENU == CROP_PRESET_mv1080_mv720p) ? cm_fr_req()->fps1k : 0;
        case 1: return (int)cm_hfr;
        case 2: return run ? (r->a << 16) | r->b : 0;
        case 3: return run ? (r->h3 << 16) | r->h4 : 0;
        case 4: return cm_fr_latch_n;
        case 10: return run ? r->id : -1;   /* id of the RUNNING row (1 = 3x3 39 fps) - lvfix/lvdbg detect 3x3 39 fps by this, not by B */
    }
    return 0;
}
/* visibility of the old menu + reset of its hidden switches (before the cm_sync branches - Crop mood may set a switch after it) */
static void cm_legacy_sync(void)
{
    cm_menu_vis();   /* visibility of old menu / Crop mood (core placeholder slots) */
    if (cm_legacy) return;
    zoomaid = 0; x3crop = 0; isoclimb = 0; isoauto = 0; isoaverage = 0; framestop = 0; frameburst = 0;
}
/* photo mode, + 1x1 right after the return until the lvfix cover is up */
static int cm_ph_nat(void) { return !is_movie_mode() || (cm_mode == 3 && &lvfix_ph_hold && lvfix_ph_hold); }
/* lvfix preview set (0 = Centre = native x5) of a 1x1 preset for the Preview choices fr (3.3K family: 3 Full, 4 Centre) and
 * p35 (CENTER_Z family: 3 Full, 0 Centre); pov = player / lvtest override. */
static int cm_x5set(const cm_p11_t *p, int fr, int p35, int pov)
{
    int s = p->x5w;
    if ((cm_33f(p) && fr == 4) || (cm_czf(s) && !p35)) return 0;
    if (s == 1641 && (pov || cm_2k_k5())) s = 1643;   /* player always K5 */
    /* RD step 9 = fallback for Full on HDMI when lvfix has to use the zoom copy */
    if (s == 1643 && !pov && !cm_fs_sharp(fr) && p->w == 3264 && p->h == 1836) s = 1649;
    return s;
}
static int cm_cs_nat = 0;   /* crop_canon_size: LV starts native first */
static void cm_nat(void)   /* the choice runs as native Canon video */
{
    crop_preset_index = 0; ratios = 0; set_25fps = 0; bitdepth = 0;
    crop_x5_w_req = 0; crop_x5_rec_req = 0; crop_cm_norec = 0; crop_czw_req = 0; crop_c35t_req = 0;
}
static void cm_sync(void)
{
    cm_norm();
    cm_legacy_sync();
    zi_apply();
    crop_p25_req = cm_play_ovr ? 0 : p25_code(cm_mode, cm_p11e());   /* applied only with LV start / zoom (crop_p25); player / T2 always 23.976 */
    crop_cm_norec = CM_11 ? 1 : 0;   /* also the 1x1 override */
    /* PBLK_X5C: Centre previews of the x5 presets (cm_33f: 2K has its own Preview cm_2kp; CENTER_Z cm_czf: 3.5K + X0); CM_11 includes the 1x1 override (lvtest
     * / player: no REC there) */
    crop_pblk_x5c = (CM_11 && ((CM_P11.cp == 3 && cm_33f(&CM_P11) && cm_fr == 4) || (CM_P11.cp == 5 && cm_czf(CM_P11.x5w) && cm_35p == 0))) ? 1 : 0;
    {   static const int ldb[5] = { 0, 8, 9, 10, 12 };   /* bitdepth_cfg 0 14 bit, 1 8, 2 9, 3 10, 4 12 */
        /* also the 3x3 override as config */
        crop_cm_ldbits = ((cm_play_ovr ? cm_play_ovr == 2 && cm_play_cfg : cm_mode == 2) && (unsigned)bitdepth_cfg < 5u) ? ldb[bitdepth_cfg] : 0; }
    /* override = Full, no magnifier */
    {   const int pov = cm_play_ovr == 4 && !cm_play_cfg, fr = pov ? 3 : cm_fr, p35 = pov ? 3 : cm_35p, zm = crop_zm && !pov;
        crop_x5_w_req = (CM_11 && !zm) ? cm_x5set(&CM_P11, fr, p35, pov) : 0;   /* also the 1x1 override */
        crop_x5_rec_req = crop_x5_w_req ? ((CM_P11.w << 16) | CM_P11.h) : 0; }   /* preview crop = recording */
    crop_czw_req = CM_11 ? CM_P11.czw : 0;   /* X0: CENTER_Z readout variant (UHD / 4K / 3K tall) - also with HDMI (readout and REC unchanged) */
    /* 3.5K 2.20 (1600 lines) => readout 1803 in the whole 3.5K family; 2.39 / 2.35 (<= 1530) unchanged */
    crop_c35t_req = (CM_11 && CM_P11.x5w == 1803 && CM_P11.h > C35_HCEN) ? 1 : 0;
    /* K9 1649 on HDMI only with the HDMI zoom set; without it NO fallback to K5 (zoom OFF => K5 => Compression error -2/-3 =>
     * data corruption, measured) => the set is not allowed on HDMI => cm_x5_commit Centre (REC works, native x5 preview). */
    cm_x5_rej = (&lvfix_ext && lvfix_ext && crop_x5_w_req && !cm_x5h()) ? 1 : 0;   /* the set was REJECTED by the output (not the user's Centre choice) */
    if (&lvfix_ext && lvfix_ext && !cm_x5h()) {
        crop_x5_w_req = 0;
        crop_x5_rec_req = 0;
    } /* external output without an HDMI x5 set (cm_x5h) => 1x1 preview Centre = native x5;
       * the X5T1/a1/O4 sets are LCD only; mode, sensor readout and REC unchanged */
    if (cm_cs_nat) { cm_nat(); return; }
    if (cm_play_ovr == 4) {   /* player of a 1x1 clip = its preset (33K / CENTER_Z), Preview Full */
        crop_preset_index = CM_P11.cp; ratios = 0; set_25fps = 0; bitdepth = bitdepth_cfg; return;
    }
    if (cm_play_ovr == 1 || cm_play_ovr == 3) {   /* player of a 1x3 clip = 5.7K 2.46 (6804 0x0962011B, the only FIRE player mode);
                                                 * 3 = 1x3 16:9 (4.1K clip) => ratios 3 => lvfix LCD geometry (720x399) as in the LV preview */
        /* 1 | g => readout 2.39 / 2.35 (cm_geo = ratios = g) */
        crop_preset_index = 1; ratios = cm_play_ovr == 3 ? 3 : cm_rt13[cm_play_g13]; set_25fps = 0; bitdepth = bitdepth_cfg; return;
    }
    /* PS7: player session in another 3x3 HFR row (original 720p preset cp7; the same RS7 path as a menu choice; lvfix HP1 takes the set by crop_preset_index)
     */
    if (cm_play_ovr == 5) {
        const cm_fr_t * r = &cm_frt[(unsigned)cm_play_h7 < (unsigned)CM_FR_N ? cm_play_h7 : CM_FR_H0 + 2];
        crop_preset_index = cm_fr_720(r) ? r->cp7 : 0; ratios = 0; set_25fps = 0; bitdepth = 0; return;
    }
    if (cm_ph_nat()) {   /* Crop mood = native (like upstream crop_rec "not in photo mode"). Without it the 1x1 preset and x5 set
                               * stayed effective => lvfix x5_act() and the engio hooks kept substituting x5 values into the PHOTO LV (noise,
                               * flicker [measured]); an earlier x5 entry even put the photo LV into x5 => Err 70 [measured].
                               * Back in movie mode cm_sync restores the choice (the return from photo does a full LV re-init in lvfix). */
        cm_nat();
        return;
    }
    if ((cm_mode == 1 || cm_mode == 3) && cm_fps_off()) { cm_nat(); return; }   /* Canon fps != 23.976 => native (crop_rec OFF, lvfix does not start) */
    if (CM_OG) {   /* 5.8K = crop_presets_5d3[12] (FULLRES_LV), 5.7K 1.53 = [13] (anamorph_fullres); CM_11 0 => no x5 set / REC block / magnifier (above) */
        crop_preset_index = cm_ogt[CM_OG].cp;
        ratios            = 0;                 /* the old presets do not read ratios (6804 fixed) */
        set_25fps         = 0;
        bitdepth          = bitdepth_cfg;      /* analog during REC (reg_override_bits) like the old preset */
        return;
    }
    if (cm_mode == 2 || cm_play_ovr == 2) {                        /* 3x3 1080p 3:2 = crop_rec OFF (native 1080p) + mlv_lite 1920 x 3:2 */
        /* Frame rate 40 => 40p preset (native geometry); player / T2 always 24p; T2 Frame rate row (A_FR) = preset 14 with the row */
        crop_preset_index = CM_T2FR ? cm_3x3_t2idx() : cm_play_ovr ? 0 : cm_3x3_idx();
        ratios            = 0;
        set_25fps         = 0;
        bitdepth          = 0;
    } else if (cm_mode == 1) {
        crop_preset_index = 1;                 /* crop_presets_5d3[1] = CROP_PRESET_1x3 (5.7K) */
        ratios            = cm_rt13[cm_ari()];   /* 2.20 / 2:1 / UHD = readout 2.46 (crop only the active RAW area + lvfix te2) */
        set_25fps         = 0;                 /* cm_fps 0 = 23.976 */
        bitdepth          = bitdepth_cfg;      /* same Bitdepth as the old menu (forcing 14 bit triggered ASSERT in mlv_lite during REC) */
    } else if (cm_mode == 3) {                 /* 1x1 3.3K (x5) */
        crop_preset_index = CM_P11.cp;   /* 33K or CENTER_Z per preset */
        ratios            = 0;                 /* ratios is only for 1x3 (6804 height); 33K does not read it */
        set_25fps         = 0;
        bitdepth          = bitdepth_cfg;
    } else if (!cm_legacy) {                   /* old menu hidden => Crop mood OFF = Canon native (previously saved Preset, default anamorphic) */
        crop_preset_index = 0;
        ratios            = 0;
        set_25fps         = 0;
        bitdepth          = 0;
    } else {
        crop_preset_index = crop_preset_cfg;
        ratios            = ratios_cfg;
        set_25fps         = set_25fps_cfg;
        bitdepth          = bitdepth_cfg;
    }
}
static const char * p25_fpstxt(int c) { return c == 3 ? "25.000" : "23.976"; }   /* fps by the crop_p25 code (MLV fps x1000) */
#define cm_help(info)                                                                                                                                 \
    MENU_SET_HELP("%dx%d, %s, %s fps, desqueeze %dx%d, 14b ~%d MB/s", cm_13w(cm_ari()), cm_13h(cm_ari()), cm_arn[cm_ari()], p25_fpstxt(crop_p25_req), \
        cm_13w(cm_ari()) * 3, cm_13h(cm_ari()),                                                                                                       \
        cm_13mbs(cm_ari())) /* fps of the choice; recording of the choice; estimated data rate (CF 77-104 MB/s, measured) */
/* Help line for 1x1: summary of the chosen configuration - RECORDING aspect ratio (from the preset name; .as is the mlv_lite choice,
 * for 4K 2.71 "2.67:1" and 3K 1.60 "3:2" before the height crop) and the CHOSEN preview. */
static const char * cm_pv11(void);
static const char * cm_ar11(void)   /* "4K 2.71" => "2.71" (no ":1") */
{
    const char * sp = CM_P11.name; while (*sp && *sp != ' ') sp++;
    return *sp ? sp + 1 : CM_P11.as;
}
/* from the table; fps of the choice */
#define cm_help11(info) MENU_SET_HELP("%dx%d, %s, %s fps. Preview: %s", CM_P11.w, CM_P11.h, cm_ar11(), p25_fpstxt(crop_p25_req), cm_pv11())

/* Crop mood line (Crop mood style): OFF / 1x1 / 1x3 / 3x3 - no own "HFR" mode; 45-59.94 fps
 * are 3x3 Resolution / Frame rate choices (1050p / 960p / 804p, 45 under 1080p 16:9). The stored crop.cm_mode keeps its values (0 OFF, 1 1x3,
 * 2 3x3, 3 1x1). Index 4 (3x3 + an HFR row) exists only for the Crop presets style (category HFR, cm_ps) and lvtest (crop_mood_t2set 4). */
#define CM_UI_N 5
#define CM_MODE_N 4   /* rows of the Crop mood line */
static const int cm_ui2m[CM_UI_N] = { 0, 3, 1, 2, 2 };
static int cm_m2ui(int m) { return m == 3 ? 1 : m == 1 ? 2 : m == 2 ? 3 : 0; }
/* Choice vs Canon movie mode: 45-59.94 fps (3x3 HFR rows) run only in Canon 1280x720 50/60, everything else only in Canon
 * 1920x1080, OFF always. Everything stays in the lists. A choice made in the ML menu or in the RATE quick menu that needs the other size
 * sets Canon Movie rec. size by itself: with SET, or when the menu closes (cm_cs_*, crop_canon_size). A size the user sets in the Canon menu later is
 * respected: the stored choice then runs native (cm_sync: cm_fps_off / cm_hfr_off / cm_fr_720) until it is confirmed again. */
/* the stored choice does not fit the Canon movie mode */
static int cm_ui_bad(void) { return cm_mode && (cm_hfrm() ? !(is_720p() && (video_mode_fps == 50 || video_mode_fps == 60)) : !is_1080p()); }
static CONFIG_INT("crop.cm_cs_our", cm_cs_our, 0);   /* Canon size set last by a Crop mood choice: kind | cm_cs_vm() << 8, 0 = none */
static CONFIG_INT("crop.cm_cs_org", cm_cs_org, 0);   /* the user's size before it, comes back with Crop mood OFF */
static int cm_cs_vm(void) { return video_mode_resolution * 1000 + video_mode_fps; }
static int cm_cs_need(void)   /* crop_canon_size() code the choice needs, -1 = it runs in the current Canon size */
{
    if (!is_5D3 || !is_movie_mode() || cm_play_ovr) return -1;
    /* only if nobody changed the size since */
    if (!cm_mode) return cm_cs_org && (cm_cs_our >> 8) == cm_cs_vm() && (cm_cs_org >> 8) != cm_cs_vm() ? cm_cs_org & 0xFF : -1;
    if (cm_hfrm()) return cm_fr_720(cm_fr_cfg()) ? -1 : 1;
    /* the 3x3 row without own timers runs at every Canon 1080p rate */
    return is_1080p() && (video_mode_fps == 24 || (cm_mode == 2 && !cm_fr_cfg()->a)) ? -1 : 0;
}
static int cm_cs_req(void);   /* = cm_cs_need for a choice made or confirmed in the open menu (needs the stored keys, below) */
static void cm_cs_hint(struct menu_entry * entry, struct menu_display_info * info)
{
    const int k = cm_cs_need();
    if (k < 0 || !cm_mode) return;
    if (cm_cs_req() >= 0) MENU_SET_WARNING(MENU_WARN_ADVICE, "SET or closing the menu sets Canon to %s.", k ? "1280x720" : "1920x1080 23.976");
    else MENU_SET_WARNING(MENU_WARN_ADVICE, "Native video now. SET switches Canon to %s.", k ? "1280x720" : "1920x1080 23.976");
}
static int cm_nextx(int x, int d, int n) { return (x + (d < 0 ? n - 1 : 1)) % n; }   /* next entry in menu order (wraps); all modes / categories */
static int cm_mode_ui = 0;   /* Crop mood line (Crop mood style): index in menu order (RAM only) = the pick box row */
static MENU_SELECT_FUNC(cm_mode_select)
{
    const int p = cm_nextx(cm_m2ui(cm_mode), delta, CM_MODE_N);   /* scrolls in menu order; 3x3 keeps its Resolution / Frame rate (incl. 1050p / 960p / 804p) */
    cm_mode = cm_ui2m[p]; cm_mode_ui = p;
    cm_sync();
    cm_mlv_set();
}
/* Write the mlv_lite choices (Resolution / Aspect ratio) IMMEDIATELY on selection, directly into priv (= the "easy path" of
 * menu_set_str_value_from_script). Setting them later from polling via the hard path does not work for "5796" (last choice,
 * outside the loop i < max): it cycles resolution_change_fine_value, which clamps the width to max_res_x of the RUNNING
 * mode => in 3x3 5796 would never be set. Writing priv has no such limit. mlv_lite shows the real resolution only after
 * the LV restart (SET in the menu or closing the menu). mlv_lite itself is not modified.
 * The "RAW video" / "Resolution" lines are not overwritten with predictions (no fake values in the menu). */
static struct menu_entry * cm_raw_res = 0, * cm_raw_ar = 0;
static struct menu_entry * cm_child(struct menu_entry * e, const char * name)
{
    for (struct menu_entry * c = e ? e->children : 0; c; c = c->next)
        if (c->name && streq(c->name, name)) return c;
    return 0;
}
/* choice by text (check that the index really is that value - another mlv_lite version => write nothing) */
static void cm_pick(struct menu_entry * e, int idx, const char * val)
{
    if (e && IS_ML_PTR(e->priv) && e->choices && idx >= e->min && idx <= e->max && streq(e->choices[idx], val))
        *(int*)e->priv = idx;
}
/* Export (mlv_lite weak, RAW video menu): RECORDING resolution of the chosen mode while live LV does not show it yet;
 * 0 = mlv_lite shows its own (raw_info). 1x1 (33K / CENTER_Z) gives the recording RAW only in x5 - polling enters x5 only
 * OUTSIDE the menu (return on menu_shown), and SET in the menu (cm_lv_apply_menu) ends the zoom bounce in x1 => under the menu
 * raw_info = x1 readout (~1920 width) and mlv_lite would show that. Dimensions = preset table (CM_P11 w x h = mlv_lite recording,
 * measured 4096x1510 / 3520x1472 / 3264x1836). DISPLAY only; mlv_lite still computes recording and buffers from raw_info
 * (REC only outside the menu, after x5). 5.8K / 5.7K 1.53: the RAW buffer appears only later => table only without a RAW buffer
 * (raw_ok 0). 1x3 / 3x3 / 3x3 HFR: live raw_info once applied; while the choice still waits (cm_change_pending: browsing, SET not yet
 * done) the table of the chosen mode (crop_mood_rec_dims; 0 = native / OFF => live). A choice on its way to the other Canon size
 * (cm_cs_req): the live LV belongs to the old size and says nothing about it => always the table. */
static int cm_change_pending(void);
static int crop_mood_rec_dims(int *w, int *h);
static void cm_sel_dims(int *w, int *h);
int crop_mood_rec_res(int *w, int *h, int raw_ok)
{
    if (cm_mode && cm_cs_req() >= 0) { cm_sel_dims(w, h); return 1; }
    if (cm_mode && cm_cs_need() >= 0) return 0;   /* the choice does not run in the current Canon size = native video => live */
    const int k = cm_ogc();
    if (k) { if (raw_ok) return 0; *w = cm_ogt[k].w; *h = cm_ogt[k].h; return 1; }
    if (!is_5D3 || cm_play_ovr) return 0;
    /* not fitting the Canon mode = native => live */
    if (cm_mode != 3) return (cm_mode == 1 || cm_mode == 2) && !cm_ui_bad() && cm_change_pending() && crop_mood_rec_dims(w, h);
    const int active = patch_active ? crop_preset : CROP_PRESET_OFF;
    if (lv && lv_dispsize == 5 && active == CROP_PRESET_MENU && !cm_x5_pend()) return 0;   /* x5 with the chosen set / crop => live raw_info = recording */
    *w = CM_P11.w; *h = CM_P11.h;
    return 1;
}
/* mlv_lite Aspect ratio index cm_mlv_set writes for the current choice (-1 = none): often not the real ratio but the setting
 * that gives the maximum height (1:2 for 45-59.94, 16:9 for 1x3 5.7K 2.46, 2.67:1 for 4K 2.71, 3:2 for 3K 1.60 / 5.7K 1.53). */
static const int    cm_13ai[CM_AR_N] = { 10, 5, 6, 10, 7, 8, 10 };   /* + 2.20:1 (7), 2:1 (8), UHD 16:9 (10; max_res_x 1280 from cm_13sk) */
static const char * cm_13as[CM_AR_N] = { "16:9", "2.39:1", "2.35:1", "16:9", "2.20:1", "2:1", "16:9" };
static int cm_mlv_ai(void)
{
    if (cm_ogc()) return 12;
    if (cm_mode == 1) return cm_13ai[cm_ari()];
    if (cm_mode == 2) return cm_fr_cfg()->cp7 ? 17 : cm_p33 == 1 ? 10 : 12;
    if (cm_mode == 3) return CM_P11.ai;
    return -1;
}
/* Export (mlv_lite weak, RAW video > Aspect ratio): the REAL ratio of the Crop mood recording (= Crop mood > Aspect ratio, e.g. "1.83", "2.46")
 * while mlv_lite has the index Crop mood wrote (ai); 0 = Crop mood not active / native / the user changed the RAW video ratio => mlv_lite text.
 * Display only ("why not really 1.83?"). */
static void cm_split(const char * n, char * r, char * a);
static const char * cm_pn(int i);
static int cm_pcur(void);
const char * crop_mood_ar(int ai)
{
    static char a[8];
    char r[8];
    if (!is_5D3 || !cm_mode || cm_play_ovr || ai != cm_mlv_ai()) return 0;
    /* native, unless the choice sets the Canon size itself */
    if (cm_cs_req() < 0 && (cm_ui_bad() || ((cm_mode == 1 || cm_mode == 3) && cm_fps_off()))) return 0;
    cm_split(cm_pn(cm_pcur()), r, a);   /* "1050p 1.83" => "1.83", "5.7K 2.46" => "2.46" (no ":1") */
    return a[0] ? a : 0;
}
static void cm_mlv_set(void)
{
    if (cm_ogc()) {   /* 5796 => mlv_lite clamps to max_res_x (5784 / 1920); 3:2 => 5784x3856, in 1x3 (squeeze 1/3) 3841 => full height 3760 */
        cm_pick(cm_raw_res, 11, "5796");
        cm_pick(cm_raw_ar, 12, "3:2");
        return;
    }
    if (cm_mode == 1) {   /* 5.7K: full width; aspect ratio like custom mode 5.7K2.46 / crop_rec_needs_lv_refresh */
        cm_pick(cm_raw_res, 11, "5796");
        cm_pick(cm_raw_ar, cm_13ai[cm_ari()], cm_13as[cm_ari()]);
    }
    if (cm_mode == 2) {   /* 3x3 1080p 3:2 = custom mode FHD3.2; 16:9 = 1920x1080 */
        cm_pick(cm_raw_res, 4, "1920");
        /* 3x3 HFR: 1:2 = max height = the full readout of the preset (as the original ML: 1080 / 1050 / 960 / 804) */
        if (cm_fr_cfg()->cp7) cm_pick(cm_raw_ar, 17, "1:2");
        else if (cm_p33 == 1) cm_pick(cm_raw_ar, 10, "16:9"); else cm_pick(cm_raw_ar, 12, "3:2");
    }
    if (cm_mode == 3) {   /* 3.3K = full width (5796 => mlv_lite clamps to max 3264), aspect ratio from the preset */
        cm_pick(cm_raw_res, CM_P11.ri, CM_P11.rs);   /* recording width from the preset */
        cm_pick(cm_raw_ar, CM_P11.ai, CM_P11.as);
    }
}
/* Override | 0x1000 (cm_play_cfg, lvtest T2 only) = like a menu selection also for RECORDING => mlv_lite Resolution / Aspect ratio
 * of the effective mode (like cm_mlv_set); without it T2 recorded e.g. 3.3K 2.39 as 3264x1716 (the user's 16:9 cropped to RAW)
 * instead of 3264x1366. The user's choices are saved at the first override and restored when cm_play_cfg ends (T2 return,
 * player without 0x1000, crop_t2_restore from lvtest on abort). Player and menu unchanged (cm_play_cfg 0). RAM only (priv),
 * no extra LV restart - mlv_lite takes the resolution at the override LV restart / REC start. */
static int cm_t2_res = -1, cm_t2_ar = -1;
/* lvtest set the Crop mood choices like the menu (crop_mood_t2set / t2opt) - return to Crop mood = TESTED mode, crop_t2_restore restores the user's choices */
static int cm_t2s_on = 0;
static void cm_t2_mlv(int on)
{
    if (!cm_raw_res || !cm_raw_ar || !IS_ML_PTR(cm_raw_res->priv) || !IS_ML_PTR(cm_raw_ar->priv)) return;
    /* the user's saved mlv_lite choices remain (crop_t2_restore restores them), recording = chosen test mode as in the menu */
    if (!on && cm_t2s_on) { cm_mlv_set(); return; }
    if (!on) { if (cm_t2_res >= 0) { *(int*)cm_raw_res->priv = cm_t2_res; *(int*)cm_raw_ar->priv = cm_t2_ar; cm_t2_res = cm_t2_ar = -1; } return; }
    if (cm_t2_res < 0) { cm_t2_res = *(int*)cm_raw_res->priv; cm_t2_ar = *(int*)cm_raw_ar->priv; }
    if (cm_play_ovr == 4) { cm_pick(cm_raw_res, CM_P11.ri, CM_P11.rs); cm_pick(cm_raw_ar, CM_P11.ai, CM_P11.as); }   /* CM_P11 = override (cm_p11e) */
    else if (cm_play_ovr == 2) { cm_pick(cm_raw_res, 4, "1920"); cm_pick(cm_raw_ar, 12, "3:2");
    } else if (cm_play_ovr == 1 && (cm_play_g13 == 1 || cm_play_g13 == 2)) {
        cm_pick(cm_raw_res, 11, "5796");
        cm_pick(cm_raw_ar, cm_play_g13 == 1 ? 5 : 6, cm_play_g13 == 1 ? "2.39:1" : "2.35:1");
    } /* = cm_mlv_set cm_ar 1 / 2 (T2 0x1000 only; the player never records) */
    else {
        cm_pick(cm_raw_res, 11, "5796");
        cm_pick(cm_raw_ar, 10, "16:9");
    } /* 1x3 2.46 / 16:9 = cm_mlv_set cm_ar 0 / 3 */
}
static int cm_t2_fr0 = -1;   /* the user's Preview (cm_fr) before the first lvtest A_PREV; restored by crop_t2_restore */
static int cm_t2_35p0 = -1;   /* the user's Preview of the CENTER_Z family (cm_35p) before the first A_PREV 0x100/0x103 */
static void cm_t2s_restore(void);   /* defined below, after cm_pset */
static void cm_ui_vis(void);       /* Crop mood / Crop presets style (after cm_menu) */
/* lvtest on test abort (weak); also the T2 row and Preview */
static void crop_t2_restore(void)
{
    cm_play_fr = -1;
    cm_t2s_restore();
    cm_t2_mlv(0);
    if (cm_t2_fr0 >= 0) {
        cm_fr = cm_t2_fr0;
        cm_t2_fr0 = -1;
        cm_sync();
    }
    if (cm_t2_35p0 >= 0) {
        cm_35p = cm_t2_35p0;
        cm_t2_35p0 = -1;
        cm_sync();
    }
}
/* weak, lvtest A_FR: Frame rate row (23.976 / 25 / 39) for the next T2 3x3 override (unknown / 720p row => -1) */
static void crop_mood_t2fr(int id) { cm_play_fr = (id < 0 || (cm_fr_row(id) == 0 && id != 0) || cm_frt[cm_fr_row(id)].cp7) ? -1 : id; }
/* once after mlv_lite is loaded: find its entries in Movie (same list as Crop mood) */
volatile uint32_t __attribute__((used)) crop_raw_late = 0;   /* RF1: polls that met the RAW video submenu before it was complete; read by lvtest */
static void cm_raw_find(void)
{
    if (cm_raw_res) return;
    struct menu * m = cm_menu[0].parent_menu;
    for (struct menu_entry * e = m ? m->children : 0; e; e = e->next)
    {
        if (!e->name || !streq(e->name, "RAW video")) continue;
        /* RF1: this runs in shoot_task while the modules are still being loaded. menu_add publishes "RAW video" before it links the submenu, and until
         * then only its first item (Resolution) is reachable => take both or try again on the next poll. Taking Resolution alone left Aspect ratio
         * unknown until power-off and Crop mood never wrote it ([measured] 3.3K 16:9 recorded as 3264x1306, the 2.50 from the menu). */
        struct menu_entry * ar = cm_child(e, "Aspect ratio"), * res = cm_child(e, "Resolution");
        if (!ar || !res) { crop_raw_late++; return; }
        cm_raw_ar = ar; cm_raw_res = res;
        if (cm_hfrm()) cm_mlv_set();   /* 3x3 HFR from the config: full readout (older configs kept Aspect 1.85 / 2.50 in mlv_lite) */
        return;
    }
}
/* Every mode has "Resolution" and "Aspect ratio" as separate items, with the exact "Recorded" size below: two lists over ONE
 * preset table of the mode (1x1 cm_p11t, 1x3 cm_p13, 3x3 only "1080p 3:2"). Preset name = "<resolution> <ratio>" => the lists are
 * built from it (resolutions in table order, only the ratios that exist for that resolution). Stored keys unchanged:
 * crop.cm_p11 (index into cm_p11t), crop.cm_ar + cm_preset (1x3). K = recording width (2.8K 2.39 = 2880x1206 is still 2.8K);
 * in 1x3 the sensor gives the height => a narrower ratio = smaller K (4.1K 16:9). Item names in Crop mood must be unique
 * (check_duplicate_entries). */
#define CM_RMAX 10   /* X0: + 4K, UHD (8 was exactly full) */
static int cm_ui_res = 0, cm_ui_ar = 0, cm_nres = 1, cm_nar = 1;
static char cm_rbuf[CM_RMAX][8], cm_abuf[4][8];
static const char * cm_rch[CM_RMAX] = { "-" }, * cm_ach[4] = { "-" };
static int cm_amap[4];
/* last chosen ratio (RAM) - passing through a resolution without it (2K: 16:9 / 3:2) does not lose it while scrolling resolutions */
static char cm_want[8] = "";
#define CM_33_N (2 + CM_FR_N - CM_FR_H0 - 1)   /* 3x3 rows: 1080p 3:2, 1080p 16:9, then the cm_frt rows after 45 (1050p / 960p / 804p) */
/* otherwise the presets of the mode table (without the virtual item) */
static int cm_np0(void) { return cm_mode == 3 ? CM_P11_N : cm_mode == 2 ? CM_33_N : CM_P13_N; }
/* open-gate choice of the mode after the end of the table (index cm_np0()); 0 = the mode has none (OFF, 3x3) */
static int cm_ogi(void) { return cm_mode == 3 ? 1 : cm_mode == 1 ? 2 : 0; }
/* OFF = 1x3 list */
static const char *cm_pn(int i)
{
    if (i >= cm_np0()) return cm_ogt[cm_ogi()].name;
    return cm_mode == 3 ? cm_p11t[i].name : cm_mode == 2 ? (i > 1 ? cm_frt[CM_FR_H0 - 1 + i].hn : i ? "1080p 16:9" : "1080p 3:2") : cm_p13[i].name;
}
static int cm_np(void) { return cm_np0() + (cm_ogi() ? 1 : 0); }   /* + 5.8K (1x1) / 5.7K 1.53 (1x3) */
static int cm_pcur(void)
{
    if (cm_ogc()) return cm_np0();
    const int fr = cm_fr_row(cm_hfr);
    int i = cm_mode == 3   ? ((unsigned)cm_p11 < (unsigned)CM_P11_N ? cm_p11 : 0)
            : cm_mode == 2 ? (fr > CM_FR_H0 ? fr - CM_FR_H0 + 1 : cm_33w169())
                           : cm_p13_idx();
    return i < 0 ? 0 : i;
}
static void cm_split(const char * n, char * r, char * a)   /* "2.8K 2.39" => "2.8K" + "2.39" (8 B buffers) */
{
    int k = 0, j = 0;
    while (n[k] && n[k] != ' ' && k < 7) { r[k] = n[k]; k++; }
    r[k] = 0;
    while (n[k] && n[k] != ' ') k++;
    while (n[k] == ' ') k++;
    while (n[k] && j < 7) a[j++] = n[k++];
    a[j] = 0;
}
static struct menu_entry * cm_ent(const char * name)   /* by name (names in Crop mood are unique; priv changes for 2-choice items, see cm_pick2) */
{
    for (int i = 0; i < 32 && cm_menu[0].children[i].name; i++) if (!strcmp(cm_menu[0].children[i].name, name)) return &cm_menu[0].children[i];
    return 0;
}
/* recording width of the preset (1x3 after desqueeze) */
static int cm_pw(int i) { if (i >= cm_np0()) return cm_ogt[cm_ogi()].sw; return cm_mode == 3 ? cm_p11t[i].w : cm_mode == 2 ? 1920 : cm_13w(cm_p13[i].ar) * 3; }
static void cm_lists(void)   /* Resolution / Aspect ratio lists for the current mode and preset (+ max items for the pick box) */
{
    char r[8], a[8], rc[8], ac[8];
    int rw[CM_RMAX];
    const int n = cm_np(), cur = cm_pcur();
    cm_split(cm_pn(cur), rc, ac);
    cm_nres = 0; cm_nar = 0; cm_ui_res = 0; cm_ui_ar = 0;
    for (int i = 0; i < n; i++) {
        cm_split(cm_pn(i), r, a);
        int k = 0; while (k < cm_nres && strcmp(cm_rbuf[k], r)) k++;
        if (k == cm_nres && cm_nres < CM_RMAX) { strcpy(cm_rbuf[k], r); rw[k] = cm_pw(i); cm_nres++; }
        if (!strcmp(r, rc) && cm_nar < 4) {
            strcpy(cm_abuf[cm_nar], a);
            cm_ach[cm_nar] = cm_abuf[cm_nar];
            cm_amap[cm_nar] = i;
            if (i == cur) cm_ui_ar = cm_nar;
            cm_nar++;
        }
    }
    for (int k = 1; k < cm_nres; k++)   /* resolutions always from the largest (width); the preset table (= stored indexes) unchanged */
        for (int m = k; m > 0 && rw[m] > rw[m - 1]; m--) {
            char t[8]; strcpy(t, cm_rbuf[m]); strcpy(cm_rbuf[m], cm_rbuf[m - 1]); strcpy(cm_rbuf[m - 1], t);
            int x = rw[m]; rw[m] = rw[m - 1]; rw[m - 1] = x;
        }
    for (int k = 0; k < cm_nres; k++) { cm_rch[k] = cm_rbuf[k]; if (!strcmp(cm_rbuf[k], rc)) cm_ui_res = k; }
    struct menu_entry * er = cm_ent("Resolution"), * ea = cm_ent("Aspect ratio");
    if (er) er->max = (cm_mode && cm_nres > 1) ? cm_nres - 1 : 0;   /* one choice or greyed out (OFF) => max 0 => the list does not open */
    if (ea) ea->max = (cm_mode && cm_nar > 1) ? cm_nar - 1 : 0;
}
/* A pick list also for items with 2 choices: ML treats a 2-choice item as a toggle (IS_BOOL = max - min == 1 && IS_ML_PTR(priv))
 * => SET only toggles. Outside selection priv = 0 => not IS_BOOL => SET starts selection (edit_mode); there update returns the real
 * priv => CAN_HAVE_PICKBOX => list. The dice icon (otherwise from MENU_INT = 0) is set by update. Call from the update function
 * only AFTER max is set (cm_lists). Menu only. */
static void cm_pick2(struct menu_entry * e, struct menu_display_info * info, int * var)
{
    const int two = (e->max - e->min == 1);
    e->priv = (!two || (get_menu_edit_mode() && e->selected)) ? (void *)var : 0;
    if (!e->priv) MENU_SET_ICON(MNI_DICE, (*var - e->min) | ((e->max - e->min + 1) << 16));
}
static int cm_prv_none(void)   /* Preview has nothing to choose: OFF, 3x3, 5.7K 1.53, 1x1 2K 3:2. The item stays VISIBLE (greyed) in every mode:
                                * hiding it changed the submenu height and the list jumped while browsing presets (Crop presets 3:2, items 4 and 6) */
{
    if (cm_ogc()) return cm_ogc() != 1;
    if (cm_mode == 1) return 0;   /* 1x3: Full / Full LL */
    return cm_mode != 3 || !(cm_33f(&CM_P11) || cm_czf(CM_P11.x5w) || CM_P11.x5w == 1641);
}
/* Crop mood menu texts for 5.8K / 5.7K 1.53 (shared main line, Resolution, Aspect ratio) */
/* 5.8K and 5.7K 1.53 preview from RAM (LCD; HDMI 1080 with HDOG) */
static int cm_og_ram(void) { return cm_ogc() && (!(&lvfix_ext && lvfix_ext) || cm_og_ext_ok()); }
/* 1x3 Preview "Full" = preview from RAM (lvfix og2 mode 3: the RAW frame captured to RAM and developed whole, one frame later) instead of
 * "Full LL" = the live develop (lvfix FIRE: lower latency, ~97 % of the frame height in 2.46). Full is the default; where it cannot run,
 * Full LL runs and the Preview item says why. The choice is applied by an LV restart (cm_change_pending: cm_ram13() != crop_ram13_lv). */
extern int __attribute__((weak)) mlvl_bpp(void);   /* mlv_lite: container bits of the next REC */
extern int __attribute__((weak)) lvplay_raw_hold(void);   /* lvplay: RAW video is off only for playback (switched on again after the return) */
static struct config_var * cm_rawv_cv = 0;
static int cm_rawv(void)   /* Movie > RAW video ON (mlv_lite persistent setting, as lvfix h3_raw); the player's temporary OFF counts as ON
                            * (otherwise the return from the player would land in Full LL: RAW comes back only after the mode) */
{
    if (&lvplay_raw_hold && lvplay_raw_hold()) return 1;
    if (!cm_rawv_cv) cm_rawv_cv = module_get_config_var("raw.video.enabled");
    return cm_rawv_cv && cm_rawv_cv->value && *cm_rawv_cv->value;
}
static int cm_ram13_why(void)   /* 0 = Full from RAM can run (all aspect ratios); 1 HDMI (LCD only), 2 RAW video OFF, 3 uncompressed 12 / 10 bit
                                 * (REC changes the RAW pitch => decided before REC), 4 25p */
{
    if (&lvfix_ext && lvfix_ext) return 1;
    if (!cm_rawv()) return 2;
    if (!&mlvl_bpp || mlvl_bpp() != 14) return 3;
    return crop_p25_req ? 4 : 0;
}
static int cm_ram13_cfg(void) { return cm_mode == 1 && !cm_ogc() && !cm_prv13 && !cm_ram13_why(); }   /* by the user's choices (without the player override) */
static int cm_ram13(void) { return cm_ram13_cfg() && !cm_play_ovr; }
int crop_mood_ram13(void) { return cm_ram13(); }   /* export (lvplay weak): the selected 1x3 preview is Full from RAM (the target of the next LV restart) */
/* 1 = the te2 wait right before the LV re-init of a mode change (lvfix keeps the LCD crop of 1x3 Full from RAM until now) */
volatile int crop_reinit_now = 0;
/* applied cm_ram13 (set together with crop_lv_target at the LV restart); lvfix: lvfix_tgt13 0 = live preview off, og2_req = Full from RAM */
volatile int crop_ram13_lv = 0;
volatile uint32_t crop_ram13_sw[2] = { 0 };   /* switches applied at an LV restart: [0] to Full from RAM, [1] to Full LL (lvtest) */
static int cm_ncrop_kind(void)   /* as lvfix c169_kind: 7 = 3x3 16:9, 1..6 = ratio of the applied 1x3 Full from RAM (LCD crop of the recording), 0 = none */
{
    return crop_mood_c169() ? 7 : crop_ram13_lv ? cm_geo() : 0;
}
/* Applies the 1x3 Preview at an LV restart (only there, or with LV off: a live switch changed the lvfix set without the re-init).
 * Returns the wait before the re-init in ms: Full (RAM) -> Full LL = the live develop prepares in live native LV like entering 1x3 from
 * another mode (1300 ms, as crop_x5_cm / crop_qm_set); 0 = the caller's wait (Full LL -> RAM: the live develop switches off like
 * leaving 1x3 = lvfix handshake). */
static int cm_ram13_apply(void)
{
    const int was = crop_ram13_lv;
    crop_ram13_lv = cm_ram13();
    if (was != crop_ram13_lv) crop_ram13_sw[crop_ram13_lv ? 0 : 1]++;
    return (was && !crop_ram13_lv && crop_preset_index == 1) ? 1300 : 0;
}
static const char * cm_prv13ch[2] = { "Full", "Full LL" };
static void cm_og_help(struct menu_entry * entry, struct menu_display_info * info)
{
    const int k = cm_ogc(), f = cm_og_fps1k(k);
    if (k == 2)
        MENU_SET_HELP(
            "%dx%d, 1.53:1, %d.%03d fps, 5760x3760 desqueezed, %s preview", cm_ogt[k].w, cm_ogt[k].h, f / 1000, f % 1000, cm_og_ram() ? "RAM" : cm_ogt[k].pv);
    else
        MENU_SET_HELP("%dx%d, 3:2, %d.%03d fps, full sensor 1:1, %s preview", cm_ogt[k].w, cm_ogt[k].h, f / 1000, f % 1000, cm_og_ram() ? "RAM" : cm_ogt[k].pv);
}
static void cm_og_main(struct menu_entry * entry, struct menu_display_info * info)
{
    const int k = cm_ogc();
    MENU_SET_VALUE("%s %s", cm_ogt[k].name, k == 1 ? "1x1" : "1x3");
    MENU_SET_ENABLED(1);
    cm_og_help(entry, info);
    if (!cm_fps_off())
        MENU_SET_WARNING(
            MENU_WARN_ADVICE, cm_og_ram() ? "RAM preview, also in REC. REC needs a CF card." : "Canon preview (may look broken). REC needs a CF card.");
}
static MENU_UPDATE_FUNC(cm_main_update)
{
    cm_mode_ui = cm_m2ui(cm_mode);
    cm_sync();
    if (!cm_mode) {
        MENU_SET_VALUE("OFF");
        MENU_SET_ENABLED(0);
        MENU_SET_HELP("%s", cm_legacy ? "OFF = sensor set by the old Presets menu." : "OFF = native Canon video.");
        return;
    }
    cm_cs_hint(entry, info);
    if (cm_mode == 1 && &lvfix_h2 && lvfix_h2) MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: same as LCD, recording OK.");
    else if (cm_mode == 3 && &lvfix_ext && lvfix_ext && cm_x5h())
        MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: 1x1 Full preview."); /* also the X0 sets (X0 rows in x5h_tab) */
    else if ((cm_mode == 1 || cm_mode == 3) && &lvfix_ext && lvfix_ext)
        MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: native preview, REC OK. Full preview on the camera LCD.");
    if (cm_ogc()) { cm_og_main(entry, info); return; }
    /* submenu only for the mode (like EOSM); visibility of Preset = cm_ui_vis */
    if (cm_mode == 3) {
        MENU_SET_VALUE("%s 1x1", CM_P11.name);
        MENU_SET_ENABLED(1);
        cm_help11(info);
        /* by the effective set (3.5K Centre = centre) */
        if (crop_x5_w_req) { MENU_SET_WARNING(MENU_WARN_ADVICE, "1x1: preview loads 1-3 s after LiveView start. REC needs a CF card."); }
        else { MENU_SET_WARNING(MENU_WARN_ADVICE, "Live view shows the centre of the frame 1:1. REC needs a CF card."); }
        return;
    }
    if (cm_mode == 2) {
        int f = fps_get_current_x1000();
        MENU_SET_ENABLED(1);
        const cm_fr_t * r = cm_fr_req();
        if (r->cp7 && !CM_T2FR) {   /* 45-59.94: original 720p preset, recording = full readout */
            /* like the other modes ("5.7K 2.46 1x3"): size ratio binning, fps in Q; Canon 720p is only the mode (help) */
            MENU_SET_VALUE("%dp %s 3x3", r->h, cm_hfr_ar(r));
            MENU_SET_HELP("1920x%d (%s), %d.%03d fps, full sensor readout.", r->h, cm_hfr_ar(r), r->fps1k / 1000, r->fps1k % 1000);
            return;
        }
        if (r->a) {   /* row with its own timers */
            MENU_SET_VALUE("1080p %s 3x3", cm_33ar());   /* like the other modes: no fps on the line; the ratio also for 3:2 */
            MENU_SET_HELP("1920x%d, %s, %d.%03d fps: Canon 1080p 23.976 + own timers", cm_33h(), cm_33ar(), r->fps1k / 1000, r->fps1k % 1000);
            return;
        }
        MENU_SET_VALUE("1080p %s 3x3", cm_33ar());   /* also shows the ratio for 16:9 (not always "1080p 3:2") */
        MENU_SET_HELP("1920x%d, %s, %d.%03d fps (Canon menu)", cm_33h(), cm_33ar(), f / 1000, f % 1000);
        return;
    }
    int pi = cm_p13_idx();
    /* + ratio ("5.7K 2.46 1x3", like 1x1 / 5.7K 1.53) */
    if (pi >= 0) MENU_SET_VALUE("%s 1x3", cm_p13[pi].name); else MENU_SET_VALUE("%s %s 1x3", cm_p13[0].res, cm_arn[cm_ari()]);
    MENU_SET_ENABLED(1);
    cm_help(info);
    crop_update(entry, info);   /* zoom x1 / 1080p warnings like Presets */
}
static void cm_pset(int i)   /* preset i of the mode => stored keys + crop_rec/mlv_lite (like the former Preset) */
{
    /* 5.8K / 5.7K 1.53 (the stored preset of the mode stays for the return) */
    if (cm_ogi() && i >= cm_np0()) { cm_og |= cm_ogi(); cm_sync(); cm_mlv_set(); return; }
    if (cm_ogi()) cm_og &= ~cm_ogi();   /* table preset => the open-gate choice of this mode is cleared */
    if (cm_mode == 3) cm_p11 = i;
    else if (cm_mode == 1) { cm_preset = i; cm_ar = cm_p13[i].ar;
    } else if (cm_mode == 2 && i > 1) {
        if (!cm_fr_hfr(cm_hfr)) cm_hfr_x = cm_hfr;
        cm_hfr = cm_frt[CM_FR_H0 - 1 + i].id;
    } /* 1050p / 960p / 804p = its frame rate row; the 1080p rate is kept in cm_hfr_x */
    else if (cm_mode == 2) {
        const int fr = cm_fr_row(cm_hfr);
        if (fr > CM_FR_H0 || (fr == CM_FR_H0 && !i)) cm_33fam(0);
        cm_p33 = (i == 1);
    } /* back to 1080p (45 only with 16:9): the last 23.976 / 25 / 39 */
    else
        return; /* OFF: nothing */
    cm_sync();
    cm_mlv_set();
}
static MENU_SELECT_FUNC(cm_resl_select)   /* next resolution; ratio = last chosen (cm_want) when it exists for the new resolution, otherwise the first */
{
    (void)priv;
    cm_lists();
    if (cm_nres < 2) return;
    int k = cm_ui_res + (delta < 0 ? -1 : 1);
    while (k < 0) k += cm_nres;
    while (k >= cm_nres) k -= cm_nres;
    char r[8], a[8], rc[8], ac[8];
    cm_split(cm_pn(cm_pcur()), rc, ac);
    if (!cm_want[0]) strcpy(cm_want, ac);
    int best = -1;
    for (int i = 0; i < cm_np(); i++) {
        cm_split(cm_pn(i), r, a);
        if (strcmp(r, cm_rch[k])) continue;
        if (best < 0) best = i;
        if (!strcmp(a, cm_want)) { best = i; break; }
    }
    if (best >= 0) cm_pset(best);
    cm_lists();
}
static MENU_SELECT_FUNC(cm_ar_select)   /* next ratio within the resolution */
{
    (void)priv;
    cm_lists();
    if (cm_nar < 2) return;
    int k = cm_ui_ar + (delta < 0 ? -1 : 1);
    while (k < 0) k += cm_nar;
    while (k >= cm_nar) k -= cm_nar;
    strcpy(cm_want, cm_ach[k]);
    cm_pset(cm_amap[k]);
    cm_lists();
}
/* Help of Resolution / Aspect ratio in the modes other than 1x3; 1 = done */
static int cm_help_mode(struct menu_entry * entry, struct menu_display_info * info)
{
    if (cm_ogc()) { cm_og_help(entry, info); return 1; }
    if (cm_mode == 3) { cm_help11(info); return 1; }
    /* 45-59.94: 1050p / 960p / 804p (own frame rate) or 1080p 16:9 45 */
    if (cm_hfrm()) { const cm_fr_t * r = cm_fr_cfg(); MENU_SET_HELP("1920x%d (%s), full sensor readout at %s fps.", r->h, cm_hfr_ar(r), r->lbl); return 1; }
    if (cm_mode == 2) {
        const cm_fr_t *r = cm_fr_req();
        if (r->a) MENU_SET_HELP("1920x%d, %s, native 1080p readout, %s fps, custom timing", cm_33h(), cm_33ar(), r->lbl);
        else MENU_SET_HELP("1920x%d, %s, native 1080p readout (Canon timing)", cm_33h(), cm_33ar());
        return 1;
    }
    return 0;
}
static MENU_UPDATE_FUNC(cm_resl_update)
{
    cm_lists();
    cm_pick2(entry, info, &cm_ui_res);
    MENU_SET_VALUE("%s", cm_rch[cm_ui_res]);
    if (cm_help_mode(entry, info)) return;
    if (cm_p13_idx() < 0) { MENU_SET_VALUE("%s", cm_p13[0].res); MENU_SET_WARNING(MENU_WARN_ADVICE, "Not in the preset list - choose a resolution."); }
    cm_help(info);
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
static MENU_UPDATE_FUNC(cm_ar_update)
{
    cm_lists();
    cm_pick2(entry, info, &cm_ui_ar);
    MENU_SET_VALUE("%s", cm_ach[cm_ui_ar]);
    if (cm_help_mode(entry, info)) return;
    if (cm_p13_idx() < 0) MENU_SET_VALUE("%s", cm_arn[cm_ari()]);
    cm_help(info);
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
/* Preview (Full / Centre, 2K Full / 1:1); a set change => LV restart after the menu closes (crop_x5_w != crop_x5_w_req, like a preset) */
static MENU_SELECT_FUNC(cm_fr_select)
{
    (void)priv; (void)delta;
    cm_norm();
    if (cm_ogc() == 1) { cm_ogp = !cm_ogp; return; }   /* 5.8K Full / Centre (lvfix takes the choice at the next preview start - after the menu closes) */
    if (cm_prv_none()) return;   /* nothing to choose (3x3, OFF, 5.7K 1.53, 2K 3:2): a key press must not silently change the 1x1 choice */
    if (cm_mode == 1) { cm_prv13 = !cm_prv13; return; }   /* 1x3 Full <-> Full LL: the LV restart at menu close applies it (cm_change_pending) */
    if (cm_mode == 3 && CM_P11.x5w == 1641) { cm_2kp = !cm_2kp; cm_sync(); return; }   /* 2K Full / 1:1 */
    if (cm_mode == 3 && cm_czf(CM_P11.x5w)) cm_35p = cm_35p ? 0 : 3;   /* CENTER_Z family */
    else cm_fr = cm_fr == 4 ? 3 : 4;   /* 3.3K / 3K / 2.8K / 2.5K */
    cm_sync();
}
static const char * cm_2kch[2] = { "Full", "1:1" };
static const char * cm_prv1[2] = { "Full", "Centre" };
static int cm_ui_prv = 0;   /* index into cm_prv1, display only (changed by cm_fr_select) */
static const char * cm_pv11(void)   /* chosen 1x1 preview = value of the Preview item (same logic as cm_fr_update, read only) */
{
    if (!CM_P11.x5w || cm_x5_rej) return "Centre";   /* Centre only; or the output (HDMI) rejected the set */
    if (CM_P11.x5w == 1641) return cm_2kch[cm_2kp ? 1 : 0];
    return cm_prv1[cm_czf(CM_P11.x5w) ? cm_35p == 0 : cm_fr == 4];
}
static MENU_UPDATE_FUNC(cm_fr_update)
{
    if (cm_prv_none()) {   /* nothing to choose: greyed, says what the preview is (5.7K: "Full") */
        entry->max = 0; entry->choices = 0;
        MENU_SET_ENABLED(0);
        MENU_SET_VALUE("%s", !cm_mode ? "-" : "Full");   /* value = preview quality; 45-59.94: the help says top ~80-89 % of the frame */
        MENU_SET_HELP("%s", !cm_mode    ? "Crop mood is OFF."
                            : cm_hfrm() ? "Top ~80-89 % of the frame shown, REC full height."
                                        : "Whole frame, nothing to choose.");
        return;
    }
    if (cm_mode == 1 && !cm_ogc()) {   /* 1x3 - Full (from RAM) / Full LL (list via cm_pick2) */
        cm_ui_prv = cm_prv13 ? 1 : 0;
        entry->max = 1; entry->choices = cm_prv13ch; cm_pick2(entry, info, &cm_ui_prv);
        MENU_SET_VALUE("%s", cm_prv13ch[cm_ui_prv]);
        MENU_SET_ENABLED(1);
        /* Full LL = live develop DEV 2266 rows (lvfix lm_1x3_24, timing limit of the 1x3 window) vs the recorded height;
         * 2.39 2266 / 2268 and UHD (te2 crop = recording) = whole frame. */
        const int h = cm_13h(cm_ari()), pm = h > 0 ? (2266 * 1000 + h / 2) / h : 1000;   /* permille of the recorded height */
        if (!cm_ui_prv) MENU_SET_HELP("Full: whole frame from RAM (one frame later), also while recording.");
        else if (pm >= 995 || cm_ari() == 6) MENU_SET_HELP("Full LL: live preview, lowest latency, whole frame.");
        else
            MENU_SET_HELP("Full LL: live preview, lowest latency, ~%d.%d%s", pm / 10, pm % 10,
                " % of the frame height."); /* 3 conversions = 3 arguments; no %% (ML snprintf) */
        const int why = cm_ui_prv ? 0 : cm_ram13_why();
        if (why) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "%s", why == 1 ? "HDMI: Full LL runs (Full from RAM is LCD only)."
                                                          : why == 2 ? "Needs RAW video ON. Full LL runs."
                                                          : why == 3 ? "Uncompressed 12/10 bit: Full LL runs. Lossless keeps Full."
                                                                     : "25p: Full LL runs.");
        return;
    }
    if (cm_ogc() == 1) {   /* 5.8K - 2 choices (list via cm_pick2) */
        cm_ui_prv = cm_ogp ? 1 : 0;
        entry->max = 1; entry->choices = cm_prv1; cm_pick2(entry, info, &cm_ui_prv);
        MENU_SET_VALUE("%s", cm_prv1[cm_ui_prv]);
        MENU_SET_ENABLED(1);
        /* no "TEST" in UI texts */
        MENU_SET_HELP("%s", cm_ui_prv ? "Centre: sensor centre 1:1 (focus check), from RAM." : "Full: whole frame at 1/3 resolution, from RAM.");
        /* HDOG: with the lever the RAM preview runs on HDMI too */
        if (&lvfix_ext && lvfix_ext && !cm_og_ext_ok()) MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: Canon preview (RAM preview is LCD only).");
        else
            MENU_SET_WARNING(MENU_WARN_ADVICE,
                "Also while recording (7.4 fps: Centre only)."); /* lvfix og2_rec_prep: Full RD does not fit the 7.4 fps REC deadline => Centre during REC */
        return;
    }
    if (cm_mode == 3 && CM_P11.x5w == 1641) {   /* 2K - 2 choices (list via cm_pick2) */
        entry->max = 1; entry->choices = cm_2kch; cm_pick2(entry, info, &cm_2kp);
        MENU_SET_VALUE("%s", cm_2kch[cm_2kp ? 1 : 0]);
        MENU_SET_ENABLED(1);
        if (!cm_2kp && !cm_2k_k5()) MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: always the 1:1 preview.");
        MENU_SET_HELP("%s", cm_2kp ? "1:1: full frame, every row (sharper) - preview stays on while recording."
                                   : "Full: whole frame, every 5th row - preview stays on while recording.");
        return;
    }
    cm_ui_prv = cm_czf(CM_P11.x5w) ? cm_35p == 0 : cm_fr == 4;   /* Full / Centre (2 choices, list via cm_pick2) */
    entry->max = 1; entry->choices = cm_prv1; cm_pick2(entry, info, &cm_ui_prv);
    MENU_SET_VALUE("%s", cm_prv1[cm_ui_prv]);
    MENU_SET_HELP("%s", cm_ui_prv ? "Centre: centre 1:1 (focus check), live while recording." : "Full: whole frame - preview stays on while recording.");
    /* K9 fallback (cm_fs_sharp) */
    if (cm_mode == 3 && !cm_ui_prv && cm_fs_preset() && !cm_fs_sharp(3)) MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: Full with fewer rows (softer).");
    if (cm_mode != 3) { MENU_SET_ENABLED(0); MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Only for Crop mood 1x1."); return; }
    /* 4K / UHD / 3K 1.60 (x5w 0, X0) */
    if (!CM_P11.x5w) {
        MENU_SET_VALUE("Centre");
        MENU_SET_HELP("Centre: centre 1:1 (focus check).");
        MENU_SET_ENABLED(0);
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "This resolution has the Centre preview only.");
        return;
    }
    MENU_SET_ENABLED(1);
    if (cm_x5_rej) {   /* the output rejected the set (HDMI without a verified HDMI x5 set) => the monitor preview really is Centre (cm_x5_commit);
                        * the user's choice still applies on the LCD; showing Centre avoids a misleading value */
        char ch[24]; snprintf(ch, sizeof(ch), "%s", info->value);
        MENU_SET_VALUE("Centre");
        MENU_SET_RINFO("LCD: %s", ch);
        MENU_SET_HELP("Centre: centre 1:1 (focus check). No %s on HDMI here yet.", ch);
        MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: Centre preview on the monitor (%s on the camera LCD).", ch);
        return;
    }
}
/* 3x3 Frame rate = list of cm_frt rows (order = table, fps ascending); the other modes have the single choice 23.976
 * (priv &cm_fps, max 0). Everything runs in Canon 1080p 23.976 => labels fixed from the table, another Canon mode = warning. */
static int cm_ui_fps = 0;
static const char * cm_fpsch[CM_FR_N];   /* filled by cm_fps_update from cm_frt[].lbl */
/* Frame rate in 1x3 / 1x1 = list 23.976 / 25 (2 choices => cm_pick2); a preset without 25p = single choice 23.976.
 * Kept separate from the 3x3 table (a row "25" with cm_25p_ok(cm_mode) would also work) so the branches do not overlap. */
static int cm_ui_25 = 0;
static const char * cm_25ch[2] = { "23.976", "25" };
static void p25_select(void) { cm_25p = !cm_25p; cm_ui_25 = cm_25p; cm_sync(); }
static void p25_update(struct menu_entry * entry, struct menu_display_info * info)
{
    if (!cm_25p_ok(cm_mode)) {
        entry->max = 0; entry->choices = 0; entry->priv = &cm_fps;
        MENU_SET_VALUE("23.976");   /* no "tested" label (test state belongs in notes, not in the UI) */
        /* v1.0: 1x1 25p hidden (P25_11_ON 0); with P25_11_ON 1 only 2.39 / 2.35, 2.5K, 2K (16:9 and 3.5K need the full 23.976 frame time) */
        MENU_SET_HELP("23.976 fps.");
        return;
    }
    cm_ui_25 = cm_25p ? 1 : 0;
    entry->max = 1; entry->choices = cm_25ch; cm_pick2(entry, info, &cm_ui_25);
    MENU_SET_VALUE("%s", cm_25ch[cm_ui_25]);
    if (cm_ui_25) MENU_SET_RINFO("%s", p25_fpstxt(crop_p25_req));   /* no "tested" / "on LV restart" label */
    MENU_SET_HELP("%s", !cm_ui_25 ? "23.976 fps."
                      : "25.000 fps: same frame, shorter sensor readout (1712 lines).");   /* 1x1 only (1x3 returns above: p25_cap) */
}
static int cm_ui_ogf = 0;
static const char * cm_ogfch[CM_OGF_N] = { "7.4", "6", "5" };   /* = cm_ogft[].lbl */
static void cm_og_fps_update(struct menu_entry * entry, struct menu_display_info * info)   /* 5.8K 7.4 / 6 / 5, 5.7K 1.53 only 15 */
{
    const int k = cm_ogc(), f = cm_og_fps1k(k);
    if (k == 2) {
        entry->max = 0; entry->choices = 0; entry->priv = &cm_fps;
        MENU_SET_VALUE("15");
        MENU_SET_RINFO("%d.%03d", f / 1000, f % 1000);
        MENU_SET_HELP("15 fps: full sensor height in 1x3 (readout limit ~15.6 fps).");   /* verified on the camera: LV, REC 8-14 bit and playback (T2 All) */
        return;
    }
    const int fi = cm_ogfi();
    cm_ui_ogf = fi;   /* do not change entry->min, the other modes share the item */
    entry->max = CM_OGF_N - 1; entry->choices = cm_ogfch; cm_pick2(entry, info, &cm_ui_ogf);
    MENU_SET_VALUE("%s", cm_ogfch[fi]);
    MENU_SET_RINFO("%d.%03d", f / 1000, f % 1000);
    /* measured at 7.4 fps 14 bit: frame ~21.5 MB, CF+SD wrote ~146 MB/s */
    MENU_SET_HELP("%s", fi == 0   ? "7.4 fps: 14-bit ~155 MB/s > card write (~145): REC may stop."
                        : fi == 1 ? "6 fps: card write limit (~135 MB/s), may stop in detailed scenes."
                                  : "5 fps: lowest data rate (~115 MB/s 14-bit) - longest clips."); /* 7.4 / 6 / 5 fps verified on the camera: Full + Centre,
                                                                                                       REC 8-14 bit, playback (T2 All) */
}
static MENU_SELECT_FUNC(cm_fps_select)
{
    (void)priv;
    if (cm_ogc()) {
        if (cm_ogc() != 1) return;
        int k = cm_ogfi() + (delta < 0 ? -1 : 1);
        if (k < 0) k = CM_OGF_N - 1;
        if (k >= CM_OGF_N) k = 0;
        cm_ogfps = k; cm_ui_ogf = k;
        cm_sync();
        return;
    }
    if (cm_mode == 1 || cm_mode == 3) { if (cm_25p_ok(cm_mode)) p25_select(); return; }
    if (cm_mode != 2) return;
    const int k0 = cm_fr_row(cm_hfr);
    if (k0 > CM_FR_H0) return;   /* 1050p / 960p / 804p: one frame rate (chosen by Resolution) */
    const int n = cm_33w169() ? CM_FR_H0 + 1 : CM_FR_H0;   /* 1080p: 23.976 / 25 / 39, + 45 with 16:9 */
    int k = k0 + (delta < 0 ? -1 : 1);
    while (k < 0) k += n;
    while (k >= n) k -= n;
    if (cm_fr_hfr(cm_frt[k].id) != cm_fr_hfr(cm_hfr)) cm_hfr_x = cm_hfr;   /* 39 <-> 45: the 1080p rate stays in cm_hfr_x (RATE, back from 1050p ...) */
    cm_hfr = cm_frt[k].id; cm_ui_fps = k;
    if (k == CM_FR_H0) cm_p33 = 1;   /* 45 = 16:9 */
    cm_sync();
    cm_mlv_set();   /* like Resolution (45: the Frame rate row is the preset) */
}
static MENU_UPDATE_FUNC(cm_fps_update)
{
    if (cm_ogc()) { cm_og_fps_update(entry, info); return; }
    if (cm_mode == 1 || cm_mode == 3) { p25_update(entry, info); return; }
    if (cm_mode == 2) {   /* 1080p: 23.976 / 25 / 39 (+ 45 with 16:9); 1050p / 960p / 804p: their own rate only */
        const int k0 = cm_fr_row(cm_hfr), lo = k0 > CM_FR_H0 ? k0 : 0, n = k0 > CM_FR_H0 ? 1 : cm_33w169() ? CM_FR_H0 + 1 : CM_FR_H0;
        for (int i = 0; i < n; i++) cm_fpsch[i] = cm_frt[lo + i].lbl;
        const int k = cm_fr_row(cm_hfr); const cm_fr_t * r = &cm_frt[k];
        cm_ui_fps = k - lo;
        entry->max = n - 1; entry->choices = cm_fpsch; cm_pick2(entry, info, &cm_ui_fps);
        MENU_SET_VALUE("%s", r->lbl);
        MENU_SET_RINFO("%d.%03d", r->fps1k / 1000, r->fps1k % 1000);   /* no "on LV restart" label */
        if (r->cp7) {   /* 45-59.94: original 720p preset */
            MENU_SET_HELP("%s fps (%d.%03d): 1920x%d, full sensor readout.", r->lbl, r->fps1k / 1000, r->fps1k % 1000, r->h);
            return;
        }
        if (r->a) MENU_SET_HELP("%s fps (%d.%03d): same 1920x%d frame, own sensor timers.", r->lbl, r->fps1k / 1000, r->fps1k % 1000, r->h);
        else MENU_SET_HELP("23.976 fps: native Canon 1080p.");
        return;
    }
    entry->max = 0; entry->choices = 0; entry->priv = &cm_fps;   /* back to the single choice as before 3x3 */
    MENU_SET_VALUE("23.976");   /* no "tested" label */
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
static int cm_ui_bits = 0;
/* lvtest Preview sweep - reference 14-bit clip between variants (like the Bit depth menu, applies from the next REC) */
void crop_mood_bitset(int cfg) { if ((unsigned)cfg < 5u) { bitdepth_cfg = cfg; cm_sync(); } }
int crop_mood_bitget(void) { return bitdepth_cfg; }
/* lvtest sets the Crop mood choices EXACTLY like the menu - mode (cm_mode as in cm_mode_select) + an item of the mode table or
 * 5.8K / 5.7K 1.53 (cm_pset = Resolution selection), Frame rate 3x3 / 5.8K, Preview 5.8K, 2K Full / 1:1 - and applies them by
 * returning to Crop mood (lvplay lv_goto(0) => crop_mood_play(0) => cm_lv_apply_menu = SET in the menu). This runs the
 * production path (the player override cm_play_ovr bypasses it). The user's choices are saved at the first change and restored
 * by crop_t2_restore (end / abort of the test, lvtest return step); the user's mlv_lite Resolution / Aspect are held in slot
 * cm_t2_res (cm_t2_mlv). Config variables only in RAM (saved only at power off - the test always restores them). */
static struct { int on, mode, preset, ar, p11, p33, og, hfr, hfrx, ogfps, ogp, kp2, prv13, ui, lp[CM_CAT_N]; } cm_t2s_u = { 0 };
static void cm_t2s_save(void)
{
    if (cm_t2s_u.on) return;
    cm_t2s_u.mode = cm_mode; cm_t2s_u.preset = cm_preset; cm_t2s_u.ar = cm_ar; cm_t2s_u.p11 = cm_p11; cm_t2s_u.p33 = cm_p33; cm_t2s_u.og = cm_og;
    cm_t2s_u.hfr = cm_hfr;
    cm_t2s_u.hfrx = cm_hfr_x;
    cm_t2s_u.ogfps = cm_ogfps;
    cm_t2s_u.ogp = cm_ogp;
    cm_t2s_u.kp2 = cm_2kp;
    cm_t2s_u.prv13 = cm_prv13;
    cm_t2s_u.on = 1;
    cm_t2s_u.ui = cm_ui; cm_ui = 0; cm_ui_vis();   /* tests run in the Crop mood style (Crop presets: lvtest t2style) */
    for (int c = 1; c < CM_CAT_N; c++) { cm_t2s_u.lp[c] = *cm_lpv[c]; *cm_lpv[c] = 0; }   /* no remembered presets (first of each category) */
    if (cm_t2_res < 0 && cm_raw_res && cm_raw_ar && IS_ML_PTR(cm_raw_res->priv) && IS_ML_PTR(cm_raw_ar->priv)) {
        cm_t2_res = *(int *)cm_raw_res->priv;
        cm_t2_ar = *(int *)cm_raw_ar->priv;
    }
    cm_t2s_on = 1;
}
static void cm_t2s_restore(void)
{
    if (!cm_t2s_u.on) return;
    cm_mode = cm_t2s_u.mode; cm_preset = cm_t2s_u.preset; cm_ar = cm_t2s_u.ar; cm_p11 = cm_t2s_u.p11; cm_p33 = cm_t2s_u.p33; cm_og = cm_t2s_u.og;
    cm_hfr = cm_t2s_u.hfr; cm_hfr_x = cm_t2s_u.hfrx; cm_ogfps = cm_t2s_u.ogfps; cm_ogp = cm_t2s_u.ogp; cm_2kp = cm_t2s_u.kp2; cm_prv13 = cm_t2s_u.prv13;
    cm_ui = cm_t2s_u.ui; cm_ui_vis();
    for (int c = 1; c < CM_CAT_N; c++) *cm_lpv[c] = cm_t2s_u.lp[c];
    cm_t2s_u.on = 0; cm_t2s_on = 0;
    cm_sync();   /* the caller restores the user's mlv_lite choices (crop_t2_restore => cm_t2_mlv(0)) */
}
/* mode 0 OFF / 1 1x3 / 2 3x3 / 3 1x1 (stored cm_mode value) / 4 3x3 with a 45-59.94 row (cm_mode 2; pi 0 = 1080p 16:9 45),
 * pi = row of the mode table (1x3 cm_p13, 3x3 0 = 3:2 / 1 = 16:9, 3x3 HFR 0 1080p 45 / 1 1050p 48 / 2 960p 50 / 3 804p 59.94,
 * 1x1 cm_p11t), pi = cm_np0() = 5.7K 1.53 (1x3) / 5.8K (1x1); mode -1 = restore the user's choices.
 * Returns 0 = set (applies on return to Crop mood), -1 = invalid / not possible now (REC). */
static int crop_mood_t2set(int mode, int pi)
{
    if (mode < 0) { cm_t2s_restore(); return 0; }
    /* the T2 override (cm_play_ovr) may be running - it ends only with the return to Crop mood (crop_mood_play(0)), which applies the choices */
    if (mode > 4 || RECORDING) return -1;
    cm_t2s_save();
    cm_mode = mode == 4 ? 2 : mode; if (cm_mode == 2) cm_33fam(mode == 4); cm_sync(); cm_mlv_set();   /* like cm_mode_select; 4 = 3x3 with a 45-59.94 row */
    if (!mode) return 0;
    /* = Resolution 1080p 16:9 Frame rate 45 / 1050p / 960p / 804p */
    if (mode == 4) {
        if ((unsigned)pi >= (unsigned)(CM_FR_N - CM_FR_H0)) return -1;
        cm_hfr = cm_frt[CM_FR_H0 + pi].id;
        if (!pi) cm_p33 = 1;
        cm_sync();
        cm_mlv_set();
        return 0;
    }
    if (pi < 0 || pi > cm_np0() || (pi == cm_np0() && !cm_ogi()) || (mode == 2 && pi > 1)) return -1;   /* 3x3: 0 = 3:2, 1 = 16:9 */
    cm_pset(pi);   /* like a Resolution selection in the menu (open-gate bit / table + cm_sync + cm_mlv_set) */
    return 0;
}
/* choice like the menu: 1 = 3x3 Frame rate (cm_frt row id), 2 = 5.8K Frame rate (0 7.4, 1 6, 2 5), 3 = 5.8K Preview (0 Full,
 * 1 Centre), 4 = 2K Preview (0 Full, 1 1:1), 5 = 1x3 Preview (1 Full = from RAM, 0 Full LL). Returns the readback, -1 = invalid.
 * Applies on return to Crop mood (cm_change_pending => LV restart). */
static int crop_mood_t2opt(int key, int val)
{
    if (RECORDING) return -1;
    if (key == 1 && (val < 0 || cm_frt[cm_fr_row(val)].id != val)) return -1;
    if ((key == 2 && (unsigned)val >= (unsigned)CM_OGF_N) || ((key == 3 || key == 4 || key == 5) && (unsigned)val > 1u) || key < 1 || key > 5) return -1;
    cm_t2s_save();
    if (key == 1) cm_hfr = val; else if (key == 2) cm_ogfps = val; else if (key == 3) cm_ogp = val; else if (key == 4) cm_2kp = val; else cm_prv13 = !val;
    cm_sync(); cm_mlv_set();
    return key == 1 ? (int)cm_hfr : key == 2 ? (int)cm_ogfps : key == 3 ? (int)cm_ogp : key == 4 ? (int)cm_2kp : !cm_prv13;
}
static void cm_sel_dims(int *w, int *h)   /* recording size of the stored choice (cm_mode 1..3), whatever the Canon movie mode is */
{
    const int k = cm_ogc();
    if (k) { *w = cm_ogt[k].w; *h = cm_ogt[k].h; }
    else if (cm_mode == 3) { *w = CM_P11.w; *h = CM_P11.h; }
    else if (cm_mode == 1) { *w = cm_13w(cm_ari()); *h = cm_13h(cm_ari()); }
    else { *w = 1920; *h = cm_33h(); }
}
/* RECORDING dimensions of the effective mode from the tables (= mlv_lite after cm_mlv_set / cm_t2_mlv; measured 1x3 1920x2340 /
 * 1360x2296, 3x3 1920x1280, 1x1 per table, X0 / 3.5K); lvtest compares them with the clip's RAWI. 0 = unknown (OFF = the user's
 * mlv_lite choices; 3x3 HFR rows only with Canon 720p = full readout 1080 / 1050 / 960 / 804). */
static int crop_mood_rec_dims(int *w, int *h)
{
    int rw = 0, rh = 0;
    if (cm_play_ovr == 4) { rw = CM_P11.w; rh = CM_P11.h;
    } else if (cm_play_ovr == 1 || cm_play_ovr == 3) {
        const int a = cm_play_ovr == 3 ? 3 : cm_play_g13;
        rw = cm_57w[a];
        rh = cm_57h[a];
    } /* + 2.39 / 2.35 */ /* cm_t2_mlv: 5796 + 16:9 => 2.46 / 16:9 full height */
    else if (cm_play_ovr == 2) {
        rw = 1920;
        rh = 1280;
    } /* cm_t2_mlv: 3:2 (T2 rows 23.976 / 25 / 39 = h 1280) */
    else if (cm_play_ovr)
        rw = 0;
    else if ((cm_mode == 1 || cm_mode == 3) && cm_fps_off()) rw = 0;   /* Canon fps != 23.976 => native (cm_sync) */
    else if (cm_mode == 2 && cm_fr_cfg()->cp7 && !cm_fr_720(cm_fr_cfg())) rw = 0;   /* 3x3 HFR (45-59.94) only with Canon 720p (otherwise native) */
    else if (cm_mode) cm_sel_dims(&rw, &rh);
    if (!rw || !rh) return 0;
    if (w) *w = rw;
    if (h) *h = rh;
    return 1;
}
/* lvtest ST_MODE: the chosen mode is not applied yet (running LV differs from the choices) */
static int crop_mood_pending(void) { return cm_change_pending(); }
/* Seamless ML menu close (lvfix MC1): closing the menu now re-inits LV - a choice still waiting or applied in the open menu (cm_lv_apply
 * restarts LV behind the blanked display) or 1x3 (zoom bounce after the menu, crop_rec_needs_lv_refresh) => lvfix blacks the screen
 * BEFORE the menu closes; otherwise the image showed for 40-380 ms between the menu and the black of the re-init. */
/* 1x3 Full from RAM on the LCD, unchanged after closing the ML menu => no zoom bounce: the RAM preview is back after ~1.0 s instead of
 * 1.7-3.1 s, clean (measured 4/4). Not Full LL: closing the menu itself upsets the live preview for ~1 s even without the bounce
 * (it showed for 0.3-0.7 s and then went black) - there the bounce stays, under the menu cover. HDMI keeps the bounce (not measured). */
static int pblk8_path(void)
{
    if (CM_11) return crop_x5_w ? 1 : 2;   /* applied set; 0 = Centre, also when the output does not accept the set */
    if (cm_ogc() && !cm_play_ovr) return crop_mood_og(1) ? 3 : 0;
    return crop_preset_index == 1 ? (crop_ram13_lv && !(&lvfix_ext && lvfix_ext) ? 3 : 4) : 0;   /* 1x3; same condition as RAM13 in lvfix */
}
static int cm_nb13(void) { return cm_mode == 1 && crop_ram13_lv && hdmi_code < 5; }
int crop_menu_close_relv(void);   /* (after lv_dirty) */
/* weak, lvtest A_PREV: Preview 3.3K/3K/2.8K/2.5K like the menu Full / Centre (cm_fr 3 / 4); the set applies from the next LV restart (cm_x5_pend) */
static void crop_mood_prevset(int fr)
{
    /* Preview CENTER_Z (3.5K / UHD / 4K / 3K 1.60) Centre / Full like the menu (cm_35p) */
    if (fr == 0x100 || fr == 0x103) { if (cm_t2_35p0 < 0) cm_t2_35p0 = cm_35p; cm_35p = fr & 0xFF; cm_sync(); return; }
    if (fr != 3 && fr != 4) return;
    if (cm_t2_fr0 < 0) cm_t2_fr0 = cm_fr;
    cm_fr = fr; cm_sync();
}
static const int cm_b_ui2cfg[5] = { 0, 4, 3, 2, 1 };   /* menu 14/12/10/9/8 bit <-> bitdepth_cfg 0 14, 1 8, 2 9, 3 10, 4 12 (the mapping is its own inverse) */
static MENU_SELECT_FUNC(cm_bits_select)   /* ML used to change bitdepth_cfg directly (pick box with numbers 0..4) */
{
    (void)priv;
    int k = cm_b_ui2cfg[(unsigned)bitdepth_cfg < 5u ? bitdepth_cfg : 0] + (delta < 0 ? -1 : 1);
    while (k < 0) k += 5;
    while (k > 4) k -= 5;
    bitdepth_cfg = cm_b_ui2cfg[k]; cm_ui_bits = k;
    cm_sync();
}
static MENU_UPDATE_FUNC(cm_bits_update)
{
    static const char *bn[5] = { "14 bit", "8 bit", "9 bit", "10 bit", "12 bit" };
    cm_ui_bits = cm_b_ui2cfg[(unsigned)bitdepth_cfg < 5u ? bitdepth_cfg : 0];
    if (cm_hfrm()) {   /* 45-59.94: the digital gain works only on every other frame above 728 rows => mlv_lite records 14 bit; the choice stays for 3x3 */
        MENU_SET_VALUE("14 bit");
        MENU_SET_HELP("45-59.94 fps (Canon 720p presets) always record 14 bit.");
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "HFR records 14 bit.");
        return;
    }
    MENU_SET_VALUE("%s", bn[(unsigned)bitdepth_cfg < 5u ? bitdepth_cfg : 0]);
    /* no "shared" label (bitdepth_cfg is shared with crop_rec / mlv_lite - a note, not UI) */
    MENU_SET_HELP(cm_mode == 2 ? "3x3: digital gain before lossless compression (Data format lossless)."
                               : "Applied while recording (sensor readout bit depth).");   /* the old Movie > Bitdepth item is removed */
    if (bitdepth_cfg == 1) MENU_SET_HELP("Smallest files, lowest quality: banding and colour steps in shadows.");
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
/* dual_iso_is_enabled (dual_iso.mo, Expo > Dual ISO; 0 without the module) - declared at the top.
 * One Crop mood item "Dual ISO" (3 choices, "Stock" removed; stock 3x3 = Expo > Dual ISO > 3x3 modes OFF):
 *   OFF            Expo > Dual ISO off (dual_iso_set_enabled 0)
 *   Clean preview  dual ISO only during REC (from PREPARING), single ISO in the preview (crop_diso_lv 0) - recommended
 *   Always dual    dual also in the preview (stripes) (crop_diso_lv 1)
 * Line fix = Timer B chosen so that the frame line count is a multiple of 4 => the ISO A/B line pairs fall on the same lines in
 * every frame (3x3 1080p24 23.976 -> 23.965 fps; 1x3 5.7K 24p already complies; 1x1 unchanged) - hypothesis from Bilal/a1ex,
 * not verified on the camera. Keys crop.diso_lv / isoless.hdr unchanged (the debug kit logs them). Recovery ISO stays in
 * Expo > Dual ISO. */
extern WEAK_FUNC(ret_0) int dual_iso_set_enabled(bool enabled);
static int cm_ui_diso = 0;
static int cm_diso_mod(void) { return dual_iso_set_enabled(dual_iso_is_enabled() ? 1 : 0); }   /* state unchanged; 1 = module loaded (ret_0 = 0) */
static int cm_diso_cur(void) { return !dual_iso_is_enabled() ? 0 : !crop_diso_lv ? 1 : 2; }
static void cm_diso_set(int k) { if (!k) dual_iso_set_enabled(0); else { crop_diso_lv = (k == 2) ? 1 : 0; dual_iso_set_enabled(1); } }   /* k 0..2 */
static MENU_SELECT_FUNC(cm_diso_select)
{
    (void)priv;
    if (!cm_diso_mod()) return;
    int k = cm_diso_cur() + (delta < 0 ? -1 : 1);
    while (k < 0) k += 3;
    while (k > 2) k -= 3;
    cm_diso_set(k);
    cm_ui_diso = k;
}
static MENU_UPDATE_FUNC(cm_diso_update)   /* one item for dual ISO + line fix */
{
    static const char * dh[3] = { "Dual ISO off (Expo > Dual ISO). Dual ISO = alternate ISO every 2 rows, more DR in post.",
                                  "Clean preview: one ISO in LiveView, dual ISO only while recording. Line fix on.",
                                  "Always dual: dual ISO also in LiveView (striped preview). Line fix on." };
    if (!cm_diso_mod()) {
        MENU_SET_VALUE("OFF");
        MENU_SET_RINFO("no module");
        MENU_SET_ENABLED(0);
        entry->max = 0;
        MENU_SET_HELP("dual_iso.mo is not loaded.");
        return;
    }
    entry->max = 2;
    cm_ui_diso = cm_diso_cur();
    MENU_SET_HELP("%s", dh[cm_ui_diso]);
    if (!cm_ui_diso) { MENU_SET_ICON(MNI_OFF, 0); return; }
    /* no RINFO (no "active, 14-bit best" next to the value) */
    if (isoaverage) MENU_SET_WARNING(MENU_WARN_ADVICE, "ISO averaging is disabled while Dual ISO is active.");
    else if (!crop_diso_3x3 && cm_mode == 2) MENU_SET_WARNING(MENU_WARN_ADVICE, "3x3: standard Dual ISO (Expo > Dual ISO > 3x3 modes).");
}
static MENU_UPDATE_FUNC(cm_rec_update)   /* exact recording size + MP (shown instead of Summary) */
{
    if (cm_ogc()) {
        const cm_og_t * o = &cm_ogt[cm_ogc()]; const int mp10 = (o->w * o->h + 50000) / 100000;
        MENU_SET_VALUE("%dx%d", o->w, o->h);
        MENU_SET_RINFO("%d.%d MP", mp10 / 10, mp10 % 10);
        if (cm_ogc() == 2) MENU_SET_HELP("Recorded RAW size; 1x3 desqueeze to 5760x3760.");
        else MENU_SET_HELP("Recorded RAW size (full sensor 1:1).");
        return;
    }
    /* height from cm_frt */
    {   const int w = cm_mode == 3 ? CM_P11.w : cm_mode == 2 ? 1920 : cm_13w(cm_ar), h = cm_mode == 3 ? CM_P11.h : cm_mode == 2 ? cm_33h() : cm_13h(cm_ar);
        const int mp10 = (w * h + 50000) / 100000;
        MENU_SET_RINFO("%d.%d MP", mp10 / 10, mp10 % 10); }
    if (cm_mode == 2) { const cm_fr_t * r = cm_fr_req(); MENU_SET_VALUE("1920x%d", cm_33h());
        if (r->cp7) MENU_SET_HELP("RAW size at %s fps (%d.%03d): full sensor readout.", r->lbl, r->fps1k / 1000, r->fps1k % 1000);
        else if (r->a) MENU_SET_HELP("RAW size at %s fps (%d.%03d) - same frame as 3x3 1080p.", r->lbl, r->fps1k / 1000, r->fps1k % 1000);
        return; }
    if (cm_mode == 3) {
        MENU_SET_VALUE("%dx%d", CM_P11.w, CM_P11.h);
        int w = raw_info.active_area.x2 - raw_info.active_area.x1, h = raw_info.active_area.y2 - raw_info.active_area.y1;
        if (lv && w > 0 && h > 0 && w < 8000 && h < 8000) MENU_SET_HELP("Recorded size. Live sensor area now: %dx%d.", w, h);
        return;
    }
    int r = cm_ari();
    MENU_SET_VALUE("%dx%d", cm_13w(r), cm_13h(r));   /* recording by Frame rate */
    int w = raw_info.active_area.x2 - raw_info.active_area.x1, h = raw_info.active_area.y2 - raw_info.active_area.y1;
    MENU_SET_HELP("Recorded RAW size; 1x3 desqueeze to %dx%d.", cm_13w(r) * 3, cm_13h(r));
    if (cm_mode && lv && w > 0 && h > 0 && w < 8000 && h < 8000)
        MENU_SET_HELP("RAW size (desqueeze %dx%d). Sensor area now: %dx%d.", cm_13w(r) * 3, cm_13h(r), w, h);
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
/* old menu: while Crop mood runs, only inform (the value is saved but not applied) */
static MENU_UPDATE_FUNC(cm_crop_update)   /* recording crop relative to full frame - width on the sensor / 5760 px (36 mm) */
{
    /* recording width of the preset */
    /* 1x1 3264 px 1:1; 3x3 and 1x3 = recording width x 3 */
    const int sw = cm_ogc() ? cm_ogt[cm_ogc()].sw : (cm_mode == 3) ? CM_P11.w : (cm_mode == 2) ? 1920 * 3 : cm_13w(cm_ar) * 3;
    const int x100 = 576000 / sw, mm10 = 360 * sw / 5760;
    MENU_SET_VALUE("%d.%02dx", x100 / 100, x100 % 100);
    MENU_SET_HELP("Crop: %d of 5760 px sensor width = %d.%d mm of 36 mm full frame.", sw, mm10 / 10, mm10 % 10);
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
static MENU_UPDATE_FUNC(cm_old_update)
{
    cm_sync();
    if (entry->priv == &bitdepth_cfg) return;   /* bit depth is shared with Crop mood */
    if (cm_mode) MENU_SET_WARNING(MENU_WARN_ADVICE, "Overridden by Crop mood (set Crop mood OFF to use this).");
}
static MENU_UPDATE_FUNC(cm_old_presets_update)
{
    cm_sync();
    if (cm_mode) { MENU_SET_WARNING(MENU_WARN_ADVICE, "Overridden by Crop mood (set Crop mood OFF to use this)."); return; }
    crop_update(entry, info);
}

/* Hacks submenu: mirrors of other modules' menu items via menu_get/set_value_from_script; the value lives in their config
 * (one source of truth: RAW video / Sound recording show the same value). Small hacks / More hacks = mlv_lite (RAW video),
 * Sound = mlv_snd (Sound recording -> Enable sound). Defaults unchanged (small 1, more 1, sound 1); sound stays available
 * in HFR. One more hack (CartridgeCancel) is not mirrored: it is disabled for the 5D3 in mlv_lite. */
static int cm_hk_small = 1, cm_hk_more = 1, cm_hk_snd = 1;
static const char *cm_hk_ch_small[3] = { "OFF", "AF off", "AF on" };   /* .choices of the mirrored items as well (otherwise the pickbox shows 0 / 1 / 2) */
static const char *cm_hk_ch_more[3]  = { "OFF", "lvface", "lvface + aewb" };
static const char *cm_hk_ch_snd[2]   = { "OFF", "ON" };
static int cm_hk_of(void *priv, const char **mn, const char **en, const char ***ch)   /* returns the max value */
{
    if (priv == &cm_hk_snd) { *mn = "Sound recording"; *en = "Enable sound"; *ch = cm_hk_ch_snd; return 1; }
    const int s = priv == &cm_hk_small; *mn = "RAW video"; *en = s ? "Small hacks" : "More hacks"; *ch = s ? cm_hk_ch_small : cm_hk_ch_more; return 2;
}
static MENU_UPDATE_FUNC(cm_hk_update)
{
    const char *mn, *en; const char **ch; const int mx = cm_hk_of(entry->priv, &mn, &en, &ch);
    const int v = menu_get_value_from_script(mn, en);
    if (v < 0 || v > mx) {
        MENU_SET_VALUE("N/A");
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "%s module is not loaded.", entry->priv == &cm_hk_snd ? "mlv_snd" : "mlv_lite");
        return;
    }
    *(int *)entry->priv = v; MENU_SET_VALUE("%s", ch[v]);
}
static MENU_SELECT_FUNC(cm_hk_select)
{
    const char *mn, *en; const char **ch; const int mx = cm_hk_of(priv, &mn, &en, &ch); (void)ch;
    int v = menu_get_value_from_script(mn, en);
    if (v < 0 || v > mx) return;
    v = (v + (delta < 0 ? mx : 1)) % (mx + 1);
    if (menu_set_value_from_script(mn, en, v) == 1) *(int *)priv = v;
}
static MENU_UPDATE_FUNC(cm_resl_upd) { cm_cs_hint(entry, info); cm_resl_update(entry, info); }
static MENU_UPDATE_FUNC(cm_ar_upd)   { cm_cs_hint(entry, info); cm_ar_update(entry, info); }
static MENU_UPDATE_FUNC(cm_fps_upd)  { cm_cs_hint(entry, info); cm_fps_update(entry, info); }
/* === Prefs > Movie menu "Crop presets": the Crop mood line SET = category OFF / Anamorphic / 16:9 / 3:2 / HFR, the line shows
 * category + preset; Q > Preset = the complete presets of the category "<binning> <size> <ratio> <fps>" (24 = 23.976 as in the Canon movie
 * menu). Same stored keys as Crop mood (cm_st_t) => switching the style changes only the display, never the active preset; the category
 * follows from the preset. Categories by aspect ratio, every preset in exactly one: Anamorphic = wider than 16:9 (2:1 .. 2.71:1), 16:9,
 * 3:2 = 1.50 .. 1.60:1 incl. open gate 5.8K / 5.7K 1.53, HFR = 3x3 HFR only (Canon 720p). Order = widest first, fps ascending.
 * 1x3 / 1x1 25p are not offered (p25_cap: off). Each category remembers its last preset (crop.cm_lp1..4).
 * The classic Crop mood functions stay as they were (cm_pset / cm_33fam / cm_m2ui ...); the pure twins below work on a copy of the keys
 * (lvtest maps all presets without writing a key: with LV running, polling would switch lvfix to a half-set state) - equality with the
 * classic functions is checked on the host (builds TMP_cmstyle_1/patch/host). */
typedef struct { int mode, preset, ar, p11, p33, og, hfr, hfrx, ogfps; } cm_st_t;   /* the stored keys */
static void cm_st_get(cm_st_t *s)
{
    s->mode = cm_mode;
    s->preset = cm_preset;
    s->ar = cm_ar;
    s->p11 = cm_p11;
    s->p33 = cm_p33;
    s->og = cm_og;
    s->hfr = cm_hfr;
    s->hfrx = cm_hfr_x;
    s->ogfps = cm_ogfps;
}
static cm_st_t cm_cs_key;                          /* the choice when the ML menu opened */
static volatile int cm_cs_conf = 0;                /* confirmed with SET without a change (e.g. the size was changed in the Canon menu) */
static int cm_cs_pend = 0, cm_cs_pvm = 0;          /* the menu closed with such a choice: attempts left; Canon size at that moment */
static int cm_cs_chg(void) { cm_st_t s; cm_st_get(&s); return memcmp(&s, &cm_cs_key, sizeof(s)) != 0; }
static int cm_cs_req(void) { return cm_cs_pend || cm_cs_conf || cm_cs_chg() ? cm_cs_need() : -1; }
static void cm_cs_arm(void) { cm_cs_pend = 3; cm_cs_pvm = cm_cs_vm(); }
static void cm_st_put(const cm_st_t *s)
{
    cm_mode = s->mode;
    cm_preset = s->preset;
    cm_ar = s->ar;
    cm_p11 = s->p11;
    cm_p33 = s->p33;
    cm_og = s->og;
    cm_hfr = s->hfr;
    cm_hfr_x = s->hfrx;
    cm_ogfps = s->ogfps;
}
static void cm_33fam_st(cm_st_t * s, int f)   /* = cm_33fam on a copy */
{
    f = f ? 1 : 0;
    if (cm_fr_hfr(s->hfr) == f) return;
    const int o = s->hfr; s->hfr = s->hfrx; s->hfrx = o;
    if (cm_fr_hfr(s->hfr) != f) s->hfr = cm_frt[f ? CM_FR_H0 : 0].id;
}
/* = cm_m2ui for given keys: 0 OFF, 1 1x1, 2 1x3, 3 3x3, 4 3x3 HFR */
static int cm_m2u(int m, int hfr) { return m == 3 ? 1 : m == 1 ? 2 : m == 2 ? (cm_fr_hfr(hfr) ? 4 : 3) : 0; }
static int cm_np0u(int u) { return u == 1 ? CM_P11_N : u == 4 ? CM_FR_N - CM_FR_H0 : u == 3 ? 2 : CM_P13_N; }   /* = cm_np0 of mode u */
static int cm_ogiu(int u) { return u == 1 ? 1 : u == 2 ? 2 : 0; }   /* = cm_ogi of mode u */
static void cm_pset_st(cm_st_t * s, int u, int i)   /* = cm_pset (keys only) for row i of mode u */
{
    const int g = cm_ogiu(u);
    if (g && i >= cm_np0u(u)) { s->og |= g; return; }
    if (g) s->og &= ~g;
    if (u == 1) s->p11 = i;
    else if (u == 2) { s->preset = i; s->ar = cm_p13[i].ar; }
    else if (u == 4) s->hfr = cm_frt[CM_FR_H0 + i].id;
    else if (u == 3) s->p33 = (i == 1);
}
typedef struct { uint8_t cat, u, i, f; } cm_ps_t;   /* u = mode, i = row of the mode (cm_pset_st), f = fps: 3x3 cm_frt id, 5.8K cm_ogft index */
static const cm_ps_t cm_ps[] = {
    { 1, 2, 0, 0 }, { 1, 2, 1, 0 }, { 1, 2, 2, 0 }, { 1, 2, 3, 0 }, { 1, 2, 4, 0 },        /* 1x3 5.7K 2.46, 5.4K 2.39 / 2.35, 5.1K 2.20, 4.7K 2:1 */
    { 1, 1, 15, 0 }, { 1, 1, 16, 0 }, { 1, 1, 3, 0 }, { 1, 1, 4, 0 }, { 1, 1, 19, 0 },   /* 1x1 4K 2.71, UHD 2.50, 3.5K 2.39 / 2.35 / 2.20 */
    { 1, 1, 1, 0 }, { 1, 1, 2, 0 }, { 1, 1, 6, 0 }, { 1, 1, 7, 0 },                     /* 1x1 3.3K / 3K 2.39 / 2.35 */
    { 1, 1, 9, 0 }, { 1, 1, 10, 0 }, { 1, 1, 12, 0 }, { 1, 1, 13, 0 },                   /* 1x1 2.8K / 2.5K 2.39 / 2.35 */
    { 2, 2, 5, 0 }, { 2, 2, 6, 0 },                                                     /* 1x3 4.1K, UHD 16:9 */
    { 2, 1, 0, 0 }, { 2, 1, 5, 0 }, { 2, 1, 8, 0 }, { 2, 1, 11, 0 }, { 2, 1, 14, 0 },    /* 1x1 3.3K, 3K, 2.8K, 2.5K, 2K 16:9 */
    { 2, 3, 1, 0 }, { 2, 3, 1, 2 }, { 2, 3, 1, 1 },                                     /* 3x3 1080p 16:9 24 / 25 / 39 */
    { 3, 1, 20, 2 }, { 3, 1, 20, 1 }, { 3, 1, 20, 0 }, { 3, 2, 7, 0 },                   /* 1x1 5.8K 3:2 5 / 6 / 7.4 (5 = default), 1x3 5.7K 1.53 15 */
    { 3, 1, 17, 0 }, { 3, 1, 18, 0 },                                                   /* 1x1 3K 1.60, 2K 3:2 */
    { 3, 3, 0, 0 }, { 3, 3, 0, 2 }, { 3, 3, 0, 1 },                                     /* 3x3 1080p 3:2 24 / 25 / 39 */
    { 4, 4, 0, 0 }, { 4, 4, 1, 0 }, { 4, 4, 2, 0 }, { 4, 4, 3, 0 },                     /* 3x3 HFR 1080p 45, 1050p 48, 960p 50, 804p 59.94 */
};
#define CM_PS_N ((int)(sizeof(cm_ps) / sizeof(cm_ps[0])))
static const char * cm_catn[CM_CAT_N] = { "OFF", "Anamorphic", "16:9", "3:2", "HFR" };
static int cm_ps_id(int k) { return cm_ps[k].u << 12 | cm_ps[k].i << 4 | cm_ps[k].f; }   /* stable id for the config (not the table index) */
static int cm_ps_of(const cm_st_t * s)   /* preset of the keys (-1 = OFF); every key combination maps to a preset */
{
    const int u = cm_m2u(s->mode, s->hfr);
    if (!u) return -1;
    const int i = u == 1 ? ((s->og & 1) ? CM_P11_N : (unsigned)s->p11 < (unsigned)CM_P11_N ? s->p11 : 0)
                : u == 2 ? ((s->og & 2) ? CM_P13_N : cm_p13_of(s->ar))
                : u == 4 ? cm_fr_row(s->hfr) - CM_FR_H0 : s->p33 == 1;
    const int f = (u == 1 && i == CM_P11_N) ? ((unsigned)s->ogfps < (unsigned)CM_OGF_N ? s->ogfps : 2) : u == 3 ? cm_frt[cm_fr_row(s->hfr)].id : 0;
    for (int k = 0; k < CM_PS_N; k++) if (cm_ps[k].u == u && cm_ps[k].i == i && cm_ps[k].f == f) return k;
    return -1;
}
static void cm_ps_keys(int k, cm_st_t * s)   /* preset k => keys, as Crop mood mode + Resolution + Frame rate would set them */
{
    const cm_ps_t * p = &cm_ps[k];
    s->mode = cm_ui2m[p->u];
    if (p->u >= 3) cm_33fam_st(s, p->u == 4);
    if (p->u == 3) s->hfr = p->f;
    if (p->u == 1 && p->i == CM_P11_N) s->ogfps = p->f;
    cm_pset_st(s, p->u, p->i);
}
static int cm_ps_cur(void) { cm_st_t s; cm_st_get(&s); return cm_ps_of(&s); }
static int cm_ps_cat(void) { const int k = cm_ps_cur(); return k < 0 ? 0 : cm_ps[k].cat; }
static void cm_lp_note(void) { const int k = cm_ps_cur(); if (k >= 0) *cm_lpv[cm_ps[k].cat] = cm_ps_id(k); }   /* the category remembers the current preset */
static int cm_lp_k(int c)   /* remembered preset of category c (none / unknown id => the first preset of the category) */
{
    int first = -1;
    for (int k = 0; k < CM_PS_N; k++) if (cm_ps[k].cat == c) { if (first < 0) first = k; if (cm_ps_id(k) == *cm_lpv[c]) return k; }
    return first;
}
static void cm_ps_name(int k, char * b, int n)   /* "<binning> <size> <ratio> <fps>" */
{
    const cm_ps_t * p = &cm_ps[k];
    if (p->u == 1 && p->i == CM_P11_N) snprintf(b, n, "1x1 %s %s", cm_ogt[1].name, cm_ogft[p->f].lbl);
    else if (p->u == 1) snprintf(b, n, "1x1 %s 24", cm_p11t[p->i].name);
    else if (p->u == 2 && p->i == CM_P13_N) snprintf(b, n, "1x3 %s 15", cm_ogt[2].name);
    else if (p->u == 2) snprintf(b, n, "1x3 %s 24", cm_p13[p->i].name);
    else if (p->u == 3) snprintf(b, n, "3x3 1080p %s %s", p->i ? "16:9" : "3:2", p->f ? cm_frt[cm_fr_row(p->f)].lbl : "24");
    else { const cm_fr_t * r = &cm_frt[CM_FR_H0 + p->i]; snprintf(b, n, "3x3 %s %s", r->hn, r->lbl); }   /* "3x3 1050p 1.83 48" */
}
static int cm_cat_ui = 0;   /* Crop presets: Crop mood line = category of the current preset */
/* Crop mood line in Crop presets: help and warnings of the Crop mood line (cm_main_update), value = category, right = preset */
static MENU_UPDATE_FUNC(cm_ps_main_update)
{
    cm_main_update(entry, info);
    const int k = cm_ps_cur();
    cm_cat_ui = k < 0 ? 0 : cm_ps[k].cat;
    cm_lp_note();
    if (k < 0) { MENU_SET_HELP("OFF = native Canon video. SET: choose a category."); return; }
    char b[20]; cm_ps_name(k, b, sizeof(b));
    MENU_SET_VALUE("%s", cm_catn[cm_cat_ui]);
    MENU_SET_RINFO("%s", b);
}
static void cm_ps_set(int k)   /* preset k => keys + crop_rec / mlv_lite; applied on SET / menu close like Crop mood (cm_lv_apply, RS7 in 720p) */
{
    cm_st_t s; cm_st_get(&s); cm_ps_keys(k, &s); cm_st_put(&s);
    cm_sync();
    cm_mlv_set();
    cm_lp_note();
}
static void cm_cat_go(int c)   /* category c like SET on the Crop mood line: its remembered preset; OFF keeps the keys (return to the same preset) */
{
    cm_lp_note();   /* the category being left keeps its current preset */
    cm_cat_ui = c;
    if (!c) { cm_mode = 0; cm_sync(); cm_mlv_set(); return; }
    cm_ps_set(cm_lp_k(c));
}
static MENU_SELECT_FUNC(cm_cat_select)   /* each step applies the category's remembered preset => browsing does not change other categories */
{
    (void)priv;
    cm_cat_go(cm_nextx(cm_ps_cat(), delta, CM_CAT_N));   /* all categories */
}
#define CM_PS_CMAX 20   /* presets of the largest category (Anamorphic 18) */
static int cm_ui_ps = 0, cm_nps = 0, cm_pmap[CM_PS_CMAX];
static char cm_pnb[CM_PS_CMAX][20];
static const char * cm_pch[CM_PS_CMAX] = { "-" };   /* Preset choices = the presets of the category (cm_ps_list) */
static void cm_ps_list(void)
{
    const int k = cm_ps_cur(), c = k < 0 ? 0 : cm_ps[k].cat;
    cm_nps = 0; cm_ui_ps = 0;
    if (c) for (int j = 0; j < CM_PS_N && cm_nps < CM_PS_CMAX; j++) if (cm_ps[j].cat == c) {
        if (j == k) cm_ui_ps = cm_nps;
        cm_pmap[cm_nps] = j; cm_ps_name(j, cm_pnb[cm_nps], sizeof(cm_pnb[0])); cm_pch[cm_nps] = cm_pnb[cm_nps]; cm_nps++;
    }
}
static MENU_SELECT_FUNC(cm_ps_select)
{
    (void)priv;
    cm_ps_list();
    if (cm_nps < 2) return;   /* OFF: nothing to choose */
    int p = cm_ui_ps + (delta < 0 ? -1 : 1);
    if (p < 0) p = cm_nps - 1;
    if (p >= cm_nps) p = 0;
    cm_ps_set(cm_pmap[p]);
}
static MENU_UPDATE_FUNC(cm_ps_update)   /* help and warnings = the Crop mood line (cm_main_update) */
{
    cm_ps_list();
    entry->max = cm_nps > 1 ? cm_nps - 1 : 0;
    cm_pick2(entry, info, &cm_ui_ps);
    cm_main_update(entry, info);
    if (!cm_nps) {
        MENU_SET_VALUE("-");
        MENU_SET_ENABLED(0);
        MENU_SET_HELP("Choose a category on the Crop mood line (SET).");
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
        return;
    }
    MENU_SET_VALUE("%s", cm_pch[cm_ui_ps]);
}
/* REC performance test in 5.7K 1x3 (temporary: removed, or made a constant, once decided). Runtime levers, default OFF, never saved:
 * crop_rt_prio = compress_task at the original ML priority while recording (lvfix_ttl_prio / lvfix_ttl_keep),
 * crop_rt_ppr  = develop job without the Postpro reference while recording (lvfix rt_ppr_job).
 * Both act only in the 1x3 preview during REC. "Last REC" shows clip statistics mlv_lite keeps anyway (RAM reads only, no card writes). */
#include "../mlv_lite/mlvl_diag.h"
volatile int crop_rt_prio = 0, crop_rt_ppr = 0;
extern volatile uint32_t __attribute__((weak)) mlvl_tc[16];      /* mlv_lite: [4] frames [5] sum us [7] max us [8] frames over 41.7 ms (per clip) */
extern volatile uint32_t __attribute__((weak)) lvfix_rtc[8];     /* lvfix: [0] PPR jobs seen [1] native 0 [2] set to 0 [3] readback bad [4] prio [5] keep */
static MENU_UPDATE_FUNC(cm_rt_prio_update)
{
    if (&lvfix_rtc[0]) MENU_SET_RINFO("%d", (int)lvfix_rtc[4]);
}
static MENU_UPDATE_FUNC(cm_rt_ppr_update)
{
    if (&lvfix_rtc[0]) MENU_SET_RINFO("%d/%d", (int)lvfix_rtc[2], (int)lvfix_rtc[0]);
}
/* The test items of Hacks (Test prio, Test PPR, Last REC) only with the debug kit (lvdbg loaded): the release build shows
 * the two hacks only. Set when the Hacks row is drawn, i.e. before its submenu opens; the kit does not change while browsing. */
static MENU_UPDATE_FUNC(cm_hacks_update)
{
    static const char * const tn[3] = { "Test prio", "Test PPR", "Last REC" };
    for (int i = 0; entry->children && i < 16 && entry->children[i].name; i++)
        for (int k = 0; k < 3; k++) if (!strcmp(entry->children[i].name, tn[k])) entry->children[i].shidden = CR_DBGKIT ? 0 : 1;
}
static MENU_UPDATE_FUNC(cm_rt_last_update)
{
    const uint32_t n = &mlvl_tc[0] ? mlvl_tc[4] : 0u;
    if (!n) { MENU_SET_VALUE("no clip"); return; }
    const uint32_t avg = mlvl_tc[5] / n;
    MENU_SET_VALUE("Tc %d.%d / %d ms", (int)(avg / 1000u), (int)(avg % 1000u / 100u), (int)(mlvl_tc[7] / 1000u));
    MENU_SET_RINFO("%d slow", (int)mlvl_tc[8]);
    const volatile uint32_t *b = mlvl_bst;
    if (b) MENU_SET_HELP("End: %d frames, %d of %d MB queued, min free slots %d.", (int)b[16], (int)(b[17] >> 10), (int)(b[4] >> 10),
                         b[18] == 0xFFFFFFFFu ? -1 : (int)b[18]);
}

static struct menu_entry cm_menu[] = {
    {
        .name = "Crop mood",
        .priv = &cm_mode_ui, /* index in menu order; cm_mode_select maps it to the saved cm_mode */
        .max = CM_MODE_N - 1,
        /* 1x1 = 3.3K; 3x3 45-59.94 fps = Resolution 1050p / 960p / 804p and 1080p 16:9 45 (Canon 1280x720) */
        .choices = CHOICES("OFF", "1x1", "1x3", "3x3"),
        .select = cm_mode_select,
        .update = cm_main_update,
        .depends_on = DEP_LIVEVIEW | DEP_MOVIE_MODE,
        .help2 = "1x1 = 1:1 readout (no binning). Q: settings.", /* upstream name "1:1" for 1x1 */
        .submenu_width = 710,
        .children =
            (struct menu_entry[]){
                { .name = "Resolution",
                    .priv = &cm_ui_res,
                    .max = 0,
                    .select = cm_resl_select,
                    .update = cm_resl_upd,
                    .icon_type = IT_DICE,
                    .choices = cm_rch,
                    .help = "Recorded size (2.8K = 2880 px wide, 3x3: height, e.g. 1050p).",
                    .help2 = "1x1: 3.3K readout + crops; 3.5K/4K/UHD/3K 1.60 own. 1x3: 5.7K, 4.1K." }, /* includes the X0 readouts */
                { .name = "Aspect ratio",
                    .priv = &cm_ui_ar,
                    .max = 0,
                    .select = cm_ar_select,
                    .update = cm_ar_upd,
                    .icon_type = IT_DICE,
                    .choices = cm_ach,
                    .help = "Aspect ratios available for this resolution.",
                    .help2 = "1x1: height is cropped (2.8K 2.39 = 2880x1206). 1x3: fixed height." },
                /* e.g. 3x3: Canon rates or the high frame rate */
                { .name = "Frame rate",
                    .priv = &cm_fps,
                    .max = 0,
                    .select = cm_fps_select,
                    .update = cm_fps_upd,
                    .icon_type = IT_DICE,
                    .help = "Frame rates available for this mode." },
                /* Crop presets only (cm_ui_vis) */
                { .name = "Preset",
                    .priv = &cm_ui_ps,
                    .max = 0,
                    .select = cm_ps_select,
                    .update = cm_ps_update,
                    .icon_type = IT_DICE,
                    .choices = cm_pch,
                    .shidden = 1,
                    .help = "Presets of the category: binning, size, ratio, fps (24 = 23.976).",
                    .help2 = "1x3 records anamorphic (desqueeze 3x). HFR sets Canon 1280x720." },
                /* index 0..4 = 14/12/10/9/8 bit */
                { .name = "Bit depth",
                    .priv = &cm_ui_bits,
                    .max = 4,
                    .select = cm_bits_select,
                    .update = cm_bits_update,
                    .icon_type = IT_DICE,
                    .choices = CHOICES("14 bit", "12 bit", "10 bit", "9 bit", "8 bit"),
                    .help = "Applied while recording." }, /* replaces the separate Bitdepth menu */
                /* one item for all Dual ISO modes */
                { .name = "Dual ISO",
                    .priv = &cm_ui_diso,
                    .max = 2,
                    .select = cm_diso_select,
                    .update = cm_diso_update,
                    .icon_type = IT_DICE,
                    .choices = CHOICES("OFF", "Clean preview", "Always dual"),
                    .help = "Dual ISO in alternating row pairs. Clean preview: dual only in REC.",
                    .help2 = "Recovery ISO and 3x3 options: Expo > Dual ISO." },
                { .name = "Preview",
                    .priv = &cm_ui_prv,
                    .max = 1,
                    .select = cm_fr_select,
                    .update = cm_fr_update,
                    .icon_type = IT_DICE,
                    .choices = cm_prv1, /* the update function sets the choices per preset (cm_2kch for 2K, cm_prv1 otherwise) */
                    .help = "Full: whole frame, preview stays on while recording.",
                    .help2 = "Centre: centre 1:1 (focus check) in REC - longest 3.3K 16:9 clips." },
                { .name = "Sound",
                    .priv = &cm_hk_snd,
                    .max = 1,
                    .select = cm_hk_select,
                    .update = cm_hk_update,
                    .icon_type = IT_BOOL,
                    .help = "Record sound into the clip (48 kHz). Keep ON for music videos and sync.", /* OFF does not beep: Sync beep defaults to 0 */
                    .help2 = "Same setting as RAW video > Sound recording > Enable sound." },
                {
                    .name = "Hacks",
                    .select = menu_open_submenu,
                    .update = cm_hacks_update,
                    .icon_type = IT_ACTION,
                    .help = "Recording hacks: free CPU during REC (same as RAW video).",
                    .children =
                        (struct menu_entry[]){
                            { .name = "Small hacks",
                                .priv = &cm_hk_small,
                                .max = 2,
                                .select = cm_hk_select,
                                .update = cm_hk_update,
                                .icon_type = IT_DICE,
                                .choices = cm_hk_ch_small,
                                .help = "During REC: slower Canon GUI, no auto exposure, AF and WB tasks.",
                                .help2 = "AF on: keeps AF, saves less CPU. Same as RAW video > Small hacks." },
                            { .name = "More hacks",
                                .priv = &cm_hk_more,
                                .max = 2,
                                .select = cm_hk_select,
                                .update = cm_hk_update,
                                .icon_type = IT_DICE,
                                .choices = cm_hk_ch_more,
                                .help = "During REC: no face detection (lvface); aewb locks WB and shutter.",
                                .help2 = "lvface + aewb: no shutter fine-tuning. As RAW video > More hacks." },
                            { .name = "Test prio",
                                .priv = (int *)&crop_rt_prio,
                                .max = 1,
                                .update = cm_rt_prio_update,
                                .icon_type = IT_BOOL,
                                .help = "TEST 1x3: compression at the original ML priority during REC.",
                                .help2 = "Default OFF, not saved (OFF after power on)." },
                            { .name = "Test PPR",
                                .priv = (int *)&crop_rt_ppr,
                                .max = 1,
                                .update = cm_rt_ppr_update,
                                .icon_type = IT_BOOL,
                                .help = "TEST 1x3: preview without temporal noise reference during REC.",
                                .help2 = "Less memory traffic. Default OFF, not saved (OFF after power on)." },
                            { .name = "Last REC",
                                .update = cm_rt_last_update,
                                .icon_type = IT_ALWAYS_ON,
                                .help = "Compression time of the last clip: average / max, slow = over 41.7 ms.",
                                .help2 = "Read only." },
                            MENU_EOL,
                        },
                },
                /* read-only info items at the end of the submenu */
                { .name = "Recorded", .priv = &cm_dummy, .update = cm_rec_update, .icon_type = IT_ALWAYS_ON, .help = "Recorded RAW size (read only)." },
                { .name = "Crop factor",
                    .priv = &cm_dummy,
                    .update = cm_crop_update,
                    .icon_type = IT_ALWAYS_ON,
                    .help = "Recorded sensor area vs full frame (read only)." },
                MENU_EOL,
            },
    },
};
/* move the item to the TOP of the Movie menu (menu_add appends at the end; core unchanged) */
static void cm_move_to_top(void)
{
    struct menu_entry * e = &cm_menu[0];
    struct menu * m = e->parent_menu;
    if (!m || m->children == e || !e->prev) return;
    e->prev->next = e->next;
    if (e->next) e->next->prev = e->prev;
    e->prev = 0;
    e->next = m->children;
    m->children->prev = e;
    m->children = e;
}
/* menu_add copies the entry into the core placeholder of the same name (menu.c placeholder_copy: the slot becomes the copy,
 * our entry becomes the placeholder + shidden) => hide the SLOT, not our array (shidden on our array has no effect).
 * Without a placeholder our entry itself is shown. */
static struct menu_entry * cm_slot_of(struct menu_entry * e)
{
    if (!e->placeholder) return e;
    for (struct menu_entry * q = e->prev; q; q = q->prev) if (!q->placeholder && q->name && e->name && streq(q->name, e->name)) return q;
    return 0;
}
static void cm_menu_vis(void)
{
    if (!is_5D3) return;
    struct menu_entry * o[3] = { &crop_rec_menu[0], &bitdepth_menu[0], &ratios_menu[0] };
    for (int i = 0; i < 3; i++) { struct menu_entry * q = cm_slot_of(o[i]); if (q) q->shidden = cm_legacy ? 0 : 1; }
    cm_menu[0].shidden = cm_legacy ? 1 : 0;
}
static MENU_SELECT_FUNC(cm_style_select)   /* Crop mood <-> Original (coherently via cm_mode, like a selection in Crop mood) */
{
    (void)priv; (void)delta;
    if (!cm_legacy) { cm_legacy_ret = cm_mode; cm_legacy = 1; cm_mode = 0; }
    else { cm_legacy = 0; cm_mode = (unsigned)cm_legacy_ret <= 3u ? cm_legacy_ret : 0; }
    cm_mode_ui = cm_m2ui(cm_mode);
    cm_sync();   /* -> cm_legacy_sync -> cm_menu_vis + reset of the hidden switches */
    cm_mlv_set();
}
/* Style of the Crop mood line and its submenu (both over the same keys => switching never changes the active preset). The classic fields
 * of the Crop mood line are taken from cm_menu at the first call and given back in the Crop mood style. */
static struct { void * priv; int max; const char ** ch; menu_select_func sel; menu_update_func upd; } cm_cl = { 0 };
static void cm_ui_vis(void)
{
    if (!is_5D3) return;
    struct menu_entry * e = &cm_menu[0];
    if (!cm_cl.sel) { cm_cl.priv = e->priv; cm_cl.max = e->max; cm_cl.ch = e->choices; cm_cl.sel = e->select; cm_cl.upd = e->update; }
    const int p = cm_ui == 1;
    e->priv = p ? (void *)&cm_cat_ui : cm_cl.priv; e->max = p ? CM_CAT_N - 1 : cm_cl.max; e->choices = p ? cm_catn : cm_cl.ch;
    e->select = p ? cm_cat_select : cm_cl.sel; e->update = p ? cm_ps_main_update : cm_cl.upd;
    static const char * const cl[3] = { "Resolution", "Aspect ratio", "Frame rate" };
    for (int i = 0; i < 3; i++) { struct menu_entry * c = cm_ent(cl[i]); if (c) c->shidden = p; }
    struct menu_entry * q = cm_ent("Preset"); if (q) q->shidden = !p;
}
static int cm_style_ui = 0;   /* Prefs > Movie menu: 0 Crop mood, 1 Crop presets, 2 Original (crop.legacy / crop.cm_ui) */
static MENU_SELECT_FUNC(cm_style3_select)
{
    int t = (cm_legacy ? 2 : cm_ui == 1 ? 1 : 0) + (delta < 0 ? -1 : 1);
    if (t < 0) t = 2;
    if (t > 2) t = 0;
    if ((t == 2) != (cm_legacy != 0)) cm_style_select(priv, delta);   /* to / from Original exactly as before (cm_mode <-> crop.legacy_ret) */
    if (t < 2) cm_ui = t;   /* Crop mood <-> Crop presets: display only, the keys (= active preset) stay */
    cm_style_ui = t;
    cm_ui_vis();
}
static MENU_UPDATE_FUNC(cm_style3_update) { cm_style_ui = cm_legacy ? 2 : cm_ui == 1 ? 1 : 0; }
static MENU_UPDATE_FUNC(cm_d3x3_update)   /* Expo > Dual ISO > 3x3 modes (crop_diso_3x3); added only with dual_iso.mo loaded */
{
    if (crop_diso_hkerr) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Not available (no free patch slot) - Standard is used.");
}
static struct menu_entry cm_prefs_menu[] = /* Prefs: Movie menu style (Crop mood / Original) */
    {
        { .name = "Movie menu",
            .priv = &cm_style_ui,
            .max = 2,
            .choices = CHOICES("Crop mood", "Crop presets", "Original"),
            .select = cm_style3_select,
            .update = cm_style3_update,
            .icon_type = IT_DICE,
            .help = "Crop mood: mode + resolution. Crop presets: category + preset.", /* both = the same settings, only shown differently */
            .help2 = "Original: the old Presets menu (Crop mood OFF, back restores it)." },
    };
static struct menu_entry cm_d3x3_menu[] =   /* Expo > Dual ISO > 3x3 modes (next to Recovery ISO; formerly an item in Prefs) */
{
    /* 0 / 1 = former OFF / ON; green = Enhanced */
    { .name = "3x3 modes", .priv = &crop_diso_3x3, .max = 1, .choices = CHOICES("Standard", "Enhanced"), .update = cm_d3x3_update, .icon_type = IT_BOOL,
      .help = "Enhanced: clean preview and aligned ISO rows in 3x3 modes.",
      .help2 = "Standard: original Dual ISO in 3x3 (striped preview, native timing)." },
};
static void cm_d3x3_menu_add(void)   /* dual_iso.mo initialises after crop_rec (modules init alphabetically) => add once its "Dual ISO" submenu exists */
{
    static int done = 0;
    if (done || !is_5D3 || !cm_diso_mod() || menu_get_value_from_script("Expo", "Dual ISO") < 0) return;   /* < 0 = not registered yet (INT_MIN) */
    menu_add("Dual ISO", cm_d3x3_menu, COUNT(cm_d3x3_menu));
    done = 1;
}
static struct menu_entry cm_disp_menu[] =   /* External monitor lives in the Display menu (next to ML "Force HDMI-VGA"); applies in Crop mood and Original */
{
    /* same width as Crop mood (the default 600 is narrower) */
    { .name = "External monitor", .select = menu_open_submenu, .help = "HDMI monitor settings.", .submenu_width = 710,
      .children = (struct menu_entry[]) {
            /* grey = Native (Canon), green = ours */
            { .name = "HDMI preview", .priv = &cm_hdmi2, .max = 2, .choices = CHOICES("Native", "Same as LCD", "Fill width"), .icon_type = IT_DICE_OFF,
              .help = "HDMI monitor. Native: Canon preview (1x3 squeezed), REC OK.",
              .help2 = "Same as LCD: 1x3 1:1. Fill width: edge to edge. Native: restart." },
            MENU_EOL,
      } },
};

/* LEAVING THE MENU with a change (not applied yet, or applied with SET in the menu): modules get the key BEFORE the ML menu
 * (gui-common.c: handle_module_keys runs before handle_ml_menu_erase/keys). Blanking the display only after the menu closed
 * left a few ms of live LV in an intermediate state. Blanking already on the key press sometimes brought the menu BACK:
 * the ML menu is closed by toggling gui_sem (each give = close/open); the key gives once and the blanked display / changed
 * Canon dialog triggers a second gui_stop_menu (menu_task / menu_redraw_task only check "still visible") => close + reopen.
 * Therefore the key passes to the ML menu = the ONLY close; a watcher (cm_exit_watch) blanks the display as soon as the menu
 * closes, then (polling) a full LV restart (Pause/Resume) and the display is turned back on. By design no overlay here,
 * the display is only switched off and on. Closing keys: half-shutter, trash, MENU outside submenu/edit/LV preview. */
extern int is_submenu_or_edit_mode_active();
extern int menu_active_but_hidden();
/* geometry key (cm_geo) the live LV runs with; a ratio change in 1x3 also restarts LV, so mlv_lite shows the right
 * resolution and EEKO takes over the te2 crop at init */
static int cm_lv_ratios = -1;
static int cm_p33_lv = -1;   /* 3x3 ratio (cm_p33) the live LV runs with */
/* crop_mood_c169() the live LV runs with; a player override (3x3 16:9 <-> native 3:2) restarts LV so EEKO takes / drops the crop */
static int cm_c169_lv = -1;
static int cm_change_pending(void)
{
    if (!is_5D3 || !lv || RECORDING || !is_movie_mode()) return 0;
    int active = patch_active ? crop_preset : CROP_PRESET_OFF;
    /* geometry key: the 2.20 / 2:1 / UHD crops have ratios 0 like 2.46 */
    return CROP_PRESET_MENU != active || (active == CROP_PRESET_1x3 && cm_lv_ratios >= 0 && cm_geo() != cm_lv_ratios) || (active && crop_p25 != crop_p25_req) ||
           ((active == CROP_PRESET_33K || active == CROP_PRESET_CENTER_Z) && cm_x5_pend()) /* + readout variant CENTER_Z */
           || (active == CROP_PRESET_mv1080_mv720p && CROP_PRESET_MENU == active && cm_fr_run != cm_fr_req()) ||
           (active == CROP_PRESET_FULLRES_LV && CROP_PRESET_MENU == active &&
               (crop_og_b6014 != cm_og_brun() || crop_og_h3d != cm_og_h3d())) /* 5.8K Frame rate 7.4 / 6 / 5 = timer B (+ HEAD3 at 7.4) => restart */
           ||
           (active == CROP_PRESET_1x3 &&
               cm_ram13() !=
                   (crop_ram13_lv &&
                       !(&lvfix_ext && lvfix_ext))) /* 1x3 Preview Full (from RAM) <-> Full LL; compared with
                                                     * what lvfix runs (RAM13 = crop_ram13_lv && !lvfix_ext): HDMI is detected ~2.4 s after boot, after the init
                                                     * applied Full from RAM => the first menu use on HDMI restarted LV ("Applying") without any change */
           ||
           (cm_c169_lv >= 0 &&
               crop_mood_c169() != cm_c169_lv) /* player gallery / 3:2 clip (cm_play_ovr) and back; crop_rec state only, not lvfix success (no restart loop) */
           || (cm_mode == 2 && !cm_hfrm() && !cm_play_ovr && cm_p33_lv >= 0 && cm_p33 != cm_p33_lv);
        /* 3x3 HFR has no 3:2 / 16:9 (height and ratio = row, cm_33h / cm_c169_row) => p33 left from 3x3 is no change */ /* 3:2 <-> 16:9 => zoom bounce => EEKO
                                                                                                                            takes over the lvfix preview crop
                                                                                                                            (cmd2 at init) */
        /* 25 <-> 40 fps: same preset, other timers => restart */ /* + 3.5K Centre <-> Fast */ /* + recording crop (3K -> 2.5K = same register set) */
}
/* the ML menu cursor is on Crop mood (or in its submenu) in the Movie tab */
static int cm_on_cursor(void)
{
    struct menu * m = cm_menu[0].parent_menu;
    return m && m->selected && cm_menu[0].selected;
}
static volatile int cm_confirm = 0;
static volatile int cm_ov_on = 0;                  /* "Applying..." overlay active (key lock) */
static unsigned int crop_rec_keypress_cbr(unsigned int key)
{
    if (cm_ov_on && key >= MODULE_KEY_PRESS_HALFSHUTTER && key <= MODULE_KEY_UNPRESS_DP) return 0;   /* key lock */
    int cm_close_key = gui_menu_shown() &&
        (key == MODULE_KEY_PRESS_HALFSHUTTER || key == MODULE_KEY_TRASH ||
         (key == MODULE_KEY_MENU && !is_submenu_or_edit_mode_active() && !menu_active_but_hidden()));
    if (cm_close_key && (cm_change_pending() || cm_menu_applied || (lv && cm_cs_req() >= 0)) && !cm_exit_ov)
    {
        cm_exit_ov = get_ms_clock();
        task_create("cm_exit_watch", 0x1a, 0x400, cm_exit_watch, 0);   /* GUI task: must not wait */
        return 1;                                  /* leave the key to the ML menu (the only close) */
    }
    /* CONFIRM in the menu = SET (ML translates a short joystick press to SET, menu.c joystick_longpress).
     * Browsing values (arrows / wheel / pickbox) applies nothing; only SET on Crop mood with a choice other than the running
     * one => LV restart right away (in polling, the GUI task is not blocked). In a pickbox SET passes (it closes the pickbox),
     * otherwise we swallow it so the pickbox does not open after confirming. The same for a choice that needs the other Canon size
     * and for Canon 720p HFR (cm_lv_apply_reopen). */
    if (gui_menu_shown() && key == MODULE_KEY_PRESS_SET && cm_on_cursor())
    {
        const int ed = get_menu_edit_mode();
        if (ed) cm_cs_conf = 1;                    /* confirmed, also without a change (native because of a size set in the Canon menu) */
        if (cm_change_pending() || (lv && !LV_PAUSED && !RECORDING && cm_cs_req() >= 0))
        {
            cm_confirm = 1;
            if (!ed) return 0;
        }
    }
    
    /* iso climbing feature */
    if (is_5D3 && isoclimb != 0x0 && isopatch && !gui_menu_shown() && is_movie_mode() && lens_info.raw_iso != 0x0 &&
        (key == MODULE_KEY_PRESS_UP || key == MODULE_KEY_PRESS_DOWN)) {
        isopatch = 0;
        isopatchoff = 0;
        if (shamem_read(0xC0F0b12c) == 0x11)
        {
            if (key == MODULE_KEY_PRESS_UP) isoclimb = 0x2;
            if (key == MODULE_KEY_PRESS_DOWN)
            {
                prod_note(1000, "iso 100 reached!");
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
                prod_note(1000, "iso 6400 reached!");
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
        if (patch_active && patch_active != 3)   /* state 3 (only the HEAD1 restore) needs no LV refresh */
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
/* SENSOR MODE CHANGES ARE APPLIED RIGHT AFTER THE MENU CLOSES.
 * Without this, a Crop mood / Presets change (e.g. OFF -> 1x3) needed Canon MENU twice, otherwise a broken state (kaleidoscope):
 *  - polling ends with `CROP_PRESET_MENU == OFF => return` BEFORE the refresh => 1x3 -> OFF/3x3 restores nothing, hooks stay;
 *  - OFF -> 1x3 only did a zoom bounce x1-x5-x1 in the middle of LV ("halfway configured video mode", see PROP_LV_ACTION below).
 * Now: on the edge of closing the ML menu, when the requested preset != active (patch_active/crop_preset), do a REAL LV
 * restart (PauseLiveView/ResumeLiveView = PROP_LV_ACTION 1/0, as mlv_rec) = exactly what pressing MENU twice does.
 * update_patch() then runs from PROP_LV_ACTION outside live LV. No bounce after this restart (the manual path has none either).
 * Boot unchanged: triggered only on the menu close edge. mlv_lite options are written already on selection. */
static int lv_dirty = 1;
/* lvfix MC2: 1 = closing the ML menu re-inits LV, or that re-init is still on its way after the close (the zoom bounce comes ~0.5 s
 * after it; lv_dirty is cleared only after the bounce) => the menu cover holds until then. In the menu lv_dirty is 1. */
int crop_menu_close_relv(void)
{
    if (!is_5D3 || !lv || RECORDING || !is_movie_mode()) return 0;
    return cm_change_pending() || cm_menu_applied || cm_cs_req() >= 0 || (lv_dirty && cm_mode == 1 && CROP_PRESET_MENU && !cm_play_ovr && !cm_nb13());
}
static int cm_menu_was_shown = 0;
/* Mode the LV actually runs / is being applied (index like crop_preset_index). lvfix reads this instead of
 * crop_preset_index: while the menu is open, LV keeps the old mode and lvfix with it (switching lvfix already on the menu
 * selection showed a broken image for a few ms after the menu closed, before blanking). Switched in cm_lv_apply behind the
 * blanked display; outside LV and outside the menu = crop_preset_index (LV start uses the new mode). */
int crop_lv_target = 1;
/* BLACK "Applying..." OVERLAY OVER THE OPEN MENU while a SET-confirmed change is being applied.
 * Same method as the lvfix boot screen: a watcher every 25 ms (BMP on? check points black? otherwise redraw into the
 * hidden buffer); ML clrscr / Canon fb enable / NotifyBox = bx lr (addresses from symbols).
 * The ML menu is not redrawn during the overlay (menu_redraw_blocked, menu.c menu_redraw_task) and keys are swallowed
 * (keypress cbr); MLEV_* events such as display_on are handled before the modules (gui-common.c). */
void bmp_draw_to_idle(int); void bmp_idle_copy(int, int); int bmp_is_on(void); uint8_t bmp_getpixel(int x, int y);
void canon_gui_disable_front_buffer(int); void canon_gui_enable_front_buffer(int);
extern int menu_redraw_blocked;
static volatile int cm_ov_run = 0;
static const char * cm_ov_title = "Crop mood";   /* the player sets "MLV player" */
/* On HDMI 1080 the BMP is 960x540 x2 => a 720x480 black overlay covered only HDMI 240..1680 x 60..1020 and the image
 * flickered around it => on HDMI fill the whole BMP (texts are centred: x 360, y 240 = BMP centre). LCD unchanged. */
#include "../lvfix/ld_spin.h"   /* shared loading icon (lvfix, lvplay) */
static int cm_ov_hdmi(void) { return hdmi_code >= 5; }
static uint32_t cm_ov_addr[4]; static int cm_ov_ret[4] = { -1, -1, -1, -1 };
static void cm_ov_draw(int full)
{
    /* Generic text by design (no mode details): player "Loading clip", Crop mood menu "Applying settings". */
    const char *t = cm_ov_title[0] == 'M' ? "Loading clip" : "Applying settings";
    int f2 = FONT(FONT_MED, COLOR_GRAY(60), COLOR_BLACK); const uint32_t now = get_ms_clock();   /* animated dots (shared ld_text) */
    const int fit = cm_ov_hdmi() && kib_menu_hdmi_fit;   /* HDMI 1080 with menu fit => overlay scaled x9/8 like the ML menu */
    if (full || fit)   /* with menu fit the ML menu scales the idle buffer x9/8; copying the overlay 1:1 and drawing the dots directly gave
                        * two text sizes => on HDMI always the whole overlay via bmp_zoom_hdmi_fit (one size, as the ML menu) */
    {
        BMP_LOCK(bmp_draw_to_idle(1); if (cm_ov_hdmi()) bmp_fill(COLOR_BLACK, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT);
                 else bmp_fill(COLOR_BLACK, 0, 0, 720, 480); ld_text(f2, 360, LD_TXT_Y, t, now, 1); /* text with animated dots */
                 ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now); if (fit) {
                     bmp_zoom_hdmi_fit(bmp_vram_real(), bmp_vram_idle(), COLOR_BLACK);
                     bmp_idle_copy(0, 1);
                 } /* x9/8 = HDMI 150..1770 x 0..1080, black sides.
                    * Inside bmp_draw_to_idle(1) bmp_vram() is the IDLE buffer => zooming idle into itself
                    * corrupted it (rows below ~y 240 read already overwritten rows: the text vanished and
                    * smeared into diagonal lines) and the displayed buffer got nothing.
                    * Hence idle -> real, then real -> idle: both buffers hold the same zoomed overlay
                    * (HDMI sometimes shows the idle buffer). */
                 else bmp_idle_copy(1, cm_ov_hdmi()); /* on HDMI the whole 960x540 BMP (a 720x480 window leaves the image visible around the overlay) */
                 bmp_draw_to_idle(0);)
    }
    else if (ld_text(f2, 360, LD_TXT_Y, t, now, 0)) cm_ov_draw(1);   /* text damaged => everything again */
    else { ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now); }   /* loading icon + animated dots */
}
/* A Canon dialog sometimes flashed under the menu (the zoom redraws it). Denser watcher: 24 points (6x4 grid outside
 * the text) every 10 ms instead of 8 points / 25 ms (measured: no flash after this change). */
static void cm_ov_task(void * unused)
{
    int drawn = 0;
    while (cm_ov_draw_on)
    {
        if (!bmp_is_on()) bmp_on();
        ld_hold_keep();
        int bad = 0;
        for (int y = 30; y < 480 && !bad; y += 140)          /* 30, 170, 310, 450 */
            for (int x = 30; x < 720 && !bad; x += 132)      /* 30 .. 690 */
                if (!(y == 170 || y == 310) || x < 200 || x > 520)   /* centre = text */
                    if (bmp_getpixel(x, y) != COLOR_BLACK) bad = 1;
        if (!bad && cm_ov_hdmi()) {   /* HDMI: the bands outside the 720x480 window too (the fill covers the whole 960x540 BMP) */
            static const short bp[8][2] = { { BMP_W_MINUS + 4, BMP_H_MINUS + 4 }, { 360, BMP_H_MINUS + 4 }, { BMP_W_PLUS - 5, BMP_H_MINUS + 4 },
                                            { BMP_W_MINUS + 4, BMP_H_PLUS - 5 }, { 360, BMP_H_PLUS - 5 }, { BMP_W_PLUS - 5, BMP_H_PLUS - 5 },
                                            { BMP_W_MINUS + 4, 240 }, { BMP_W_PLUS - 5, 240 } };
            for (int k = 0; k < 8 && !bad; k++) if (bmp_getpixel(bp[k][0], bp[k][1]) != COLOR_BLACK) bad = 1;
        }
        if (bad || !drawn) cm_ov_draw(1);
        else if (((get_ms_clock() / 50) & 1) == 0) cm_ov_draw(0);   /* loading icon animation (125 ms step) */
        drawn = 1;
        msleep(10);
    }
    cm_ov_run = 0;
}
static void cm_ov_start(int draw_now)   /* draw_now = 0 from the GUI task (key press): the watcher draws */
{
    menu_redraw_blocked = 1;
    cm_ov_addr[0] = (uint32_t)&clrscr;
    cm_ov_addr[1] = (uint32_t)&canon_gui_enable_front_buffer;
    cm_ov_addr[2] = (uint32_t)&NotifyBox;
    cm_ov_addr[3] = (uint32_t)&bmp_off;            /* menu_close (close_canon_menu) turns the BMP off => whatever is below would be visible */
    for (int i = 0; i < 4; i++)
        cm_ov_ret[i] = patch_instruction(cm_ov_addr[i], *(uint32_t *)cm_ov_addr[i], 0xE12FFF1E, "crop_rec: Applying overlay");
    canon_gui_disable_front_buffer(0);             /* Canon must not draw (the menu already disabled it; to be sure) */
    ld_hold(CANON_GUI_HOLD_APPLY, 2);
    cm_ov_on = cm_ov_run = cm_ov_draw_on = 1;
    if (draw_now) cm_ov_draw(1);                   /* right away, so not a single intermediate frame is visible */
    /* task not created => cm_ov_stop must not wait 200 ms (stop resets the state) */
    if ((uint32_t)task_create("cm_overlay", 0x1a, 0x1000, cm_ov_task, 0) < 0x10000u) cm_ov_run = 0;
}
static volatile int cm_idle_dirty = 0;   /* idle BMP after an overlay in the open menu waits for cleanup (menu close) */
static void cm_idle_clear(void)
{
    BMP_LOCK(bmp_draw_to_idle(1); bmp_fill(COLOR_EMPTY, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT); bmp_draw_to_idle(0);)
}
static void cm_ov_stop(void)
{
    if (!cm_ov_on) return;
    if (cm_ov_hdmi() && cm_ov_draw_on) msleep(2500);   /* on HDMI every LV restart is an output event => the monitor resyncs and the overlay would presumably
                                                        * vanish before it can be seen; the watcher keeps drawing */
    if (power_off_started()) { cm_ov_draw_on = 0; return; }  /* power switch: nothing more, the overlay only stops drawing */
    /* Hand-over without a gap: 1) stop the watcher (it would overwrite the menu), 2) let the menu draw OVER the black,
     * 3) only then restore clrscr / Canon fb enable / NotifyBox (until then nobody clears the black and Canon does not draw) */
    cm_ov_draw_on = 0;
    for (int i = 0; i < 20 && cm_ov_run; i++) msleep(10);
    /* Outside the ML menu (quick menu): first the lvfix cover over our black, then our cleanup => no raw LV between them. Taken => it removes the black,
     * opens the Canon gate and redraws by itself once the image is composed. HDMI: as before (its cover is drawn, not a palette). */
    const int taken = !gui_menu_shown() && !cm_ov_hdmi() && &overlay_take && overlay_take();
    canon_gui_disable_front_buffer(0);
    menu_redraw_blocked = 0;
    if (gui_menu_shown()) { menu_redraw(); msleep(120); }
    for (int i = 0; i < 4; i++) if (cm_ov_ret[i] == 0) { unpatch_memory(cm_ov_addr[i]); cm_ov_ret[i] = -1; }
    ld_hold(CANON_GUI_HOLD_APPLY, 0);              /* the gate stays closed: disabled above, by the menu or by the lvfix overlay */
    /* clear the idle buffer (black from the overlay) only when the menu closes: the open menu uses idle */
    if (gui_menu_shown() && cm_ov_hdmi()) cm_idle_dirty = 1;
    if (!gui_menu_shown() && !taken) {
        if (cm_ov_hdmi()) {   /* on HDMI the idle buffer too (cm_ov_draw drew black + bmp_zoom_hdmi_fit into it): otherwise idle stayed black 21-83 s
                               * after start (measured), the HDMI image appeared only after the ML menu closed (the menu
                               * cleans idle) and the displayed buffer was transparent */
            bmp_fill(COLOR_EMPTY, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT);
            cm_idle_clear(); cm_idle_dirty = 0;
        } else bmp_fill(COLOR_EMPTY, 0, 0, 720, 480);
        canon_gui_enable_front_buffer(0); redraw(); }
    cm_ov_on = 0;                                  /* key lock released at the very end */
}

/* APPLYING IN THE MENU (SET): ZOOM BOUNCE x1 -> x5 -> x1 under the open menu, behind the overlay.
 * Why not Pause/Resume: Canon turns the display OFF when LV pauses => menu_task closes the ML menu (!DISPLAY_IS_ON) =>
 * the Canon GUI mode changes (86 <-> 0) during / right after the restart => 3x3 half-configured. A zoom bounce reprograms
 * the sensor (crop_rec update_patch on PROP_LV_DISPSIZE; lvfix lv_bounce = verified reinit), the display stays on,
 * the GUI mode does not change, the menu stays => mlv_lite shows the REAL new resolution (verified on camera).
 * A zoom bounce with lvfix still active during the restart broke the image => gated by crop_lv_target. */
static int cm_quiet = 0;                           /* the player draws its own "Loading" => no overlay and no wait for mlv_lite */
/* Before the restart, instead of a fixed 300 ms, wait until the lvfix ctl_task has processed the new crop_lv_target
 * (lvfix_ctl_n +2 = one full lvfix_off_tick/native_tick/ctl_apply loop after the write; a 1x3 -> 3x3 restart with lvfix
 * still active froze the display), min 40 / max 300 ms.
 * Only for a target without the live develop (leaving 1x3, 1x1 <-> 3x3, 1x3 Full from RAM); entering the live develop keeps 300 ms
 * (preparation / arming of the register set), 1300 ms from 1x3 Full from RAM (cm_ram13_apply). Without lvfix (weak) always 300 ms. */
extern volatile uint32_t __attribute__((weak)) lvfix_ctl_n;
/* (lvplay, weak): number of completed x5 entries in polling (after set_lv_zoom 5) and the time of the last one
 * => lvplay detects a 1x1 target without reading 6804 three times at 100 ms */
volatile uint32_t crop_x5e_n = 0;
/* crop_e1[0] = number of completed Crop mood zoom bounce applications (cm_lv_apply_menu); read by lvfix (after a mode
 * change its watcher re-learns). [1..31] are unused (0); the array stays 32 words because lvfix reads it as crop_e1[32]. */
volatile uint32_t crop_e1[32] = { 0 };   /* initialized: no COMMON symbol */
/* Passive record of the last zoom bounce: result of both PROP_LV_DISPSIZE requests (prop_request_change_wait returns
 * 1 = ack, 0 = timeout 1000 ms) and their duration in ms. Observed failure: after a zoom bounce 3x3 40p -> 1x3 Canon stayed
 * in an "x5 hybrid" (ds 1, 6804 0x56601EB) and the 1x3 register set was not applied.
 * [0] bounce count, [1] ack x5, [2] ms x5, [3] ack x1, [4] ms x1, [5] total timeouts. Read by lvtest, changes nothing. */
volatile uint32_t crop_zb[6] = { 0 };
/* lvfix (weak): bounce phases for the debug kit probe (nothing without the kit) and the x1 gate: the x1 request only after
 * Canon finished x5 (predicate from ROM, min 100 / cap 1000 ms); -1 = gate not used (switch 0, addresses, no LV)
 * => cm_wait(100). */
extern void __attribute__((weak)) lvfix_zb_ph(int src, int ph);
extern int __attribute__((weak)) lvfix_zb_wait_x1(int min_ms, int max_ms);
#define CM_ZB_SRC 7   /* phase source = lvfix_api.h ZB_SRC_CR */
/* RS7 (constant): a preset change
 * inside Canon 720p HFR (45 / 48 / 50 / 59.94) applied by the zoom bounce 1 -> 5 -> 1 froze once in ~30 [measured: ZB1 "zoom 1 -> 5 crop_preset 8",
 * the return 5 -> 1 never came], and the bounce does not reload the EEKO te2 cache in 720p ([from ROM, emulated and measured]: VIN 720 => HP1 LCD hang; the
 * test and PL720 restart with Pause/Resume for that reason). In Canon 720p HFR (source or target preset): outside the ML menu (player / test / quick list) the
 * re-init is PauseLiveView + ResumeLiveView under the same uilock in ONE call (as closing the menu, cm_lv_apply(0)) after the same waits (lvfix handshake, te2,
 * 25p, C169, HP1, HD7) and cm_x5_commit; SET in the open ML menu closes the menu for it and opens it again (cm_lv_apply_reopen). Nothing after the power
 * switch. Measured (lever crop_rs720 1): 16 preset changes, Pause -> LV 833-1563 ms, LV not back 0, Resume retried 0 => the lever became this constant (the
 * zoom bounce stays only outside Canon 720p HFR). crop_rs7[8] (lvtest): [0] restarts [1] SET in the open menu (cm_lv_apply_reopen) [2] ms Pause -> LV running
 * (last) [3] max [4] LV not back within 3 s [5] Resume retried [6] refused (power switch)
 * [7] ms the menu opened again waited for the display (cm_display_wait) */
volatile uint32_t crop_rs7[8] = { 0 };
static int cm_rs720(void)   /* Canon 720p HFR on either side of the change */
{
    return video_mode_resolution == 1 && ((crop_preset_index >= 6 && crop_preset_index <= 9) || (crop_lv_target >= 6 && crop_lv_target <= 9));
}
static void cm_wait(uint32_t ms)   /* same loop as the former e1_wait (steps of ~5 ms until ms elapsed), without samples => same wait length */
{
    const uint32_t tw = (uint32_t)get_ms_clock();
    do msleep(5); while ((uint32_t)get_ms_clock() - tw < ms);
}
static int cm_prep_wait(int ms)   /* wait for the lvfix preparation in steps of 50 ms; -1 = power switch (the caller does nothing more) */
{
    for (int t = 0; t < ms; t += 50) {
        if (power_off_started()) return -1;
        msleep(50);
    }
    return 0;
}
/* Applying a mode: full LV restart (Canon 720p HFR, menu closed); zt = start, passive timing */
static void cm_apply_restart(uint32_t zt)
{
    PauseLiveView();
    ResumeLiveView();
    int i = 0; for (; i < 30 && (!lv || LV_PAUSED); i++) msleep(100);
    /* safeguard: one more Resume */
    if (i == 30 && LV_PAUSED && !power_off_started()) { crop_rs7[5]++; ResumeLiveView(); for (i = 0; i < 20 && (!lv || LV_PAUSED); i++) msleep(100); }
    const uint32_t d = (uint32_t)get_ms_clock() - zt;
    crop_rs7[0]++; crop_rs7[2] = d; if (d > crop_rs7[3]) crop_rs7[3] = d; if (!lv || LV_PAUSED) crop_rs7[4]++;
}
/* Applying a mode: zoom bounce x1 -> x5 -> x1 (the display stays on) */
static void cm_apply_bounce(uint32_t zt)
{
    if (&lvfix_zb_ph) lvfix_zb_ph(CM_ZB_SRC, 0);   /* before x5 */
    int z = 5; crop_zb[1] = (uint32_t)prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
    crop_zb[2] = (uint32_t)get_ms_clock() - zt;
    if (&lvfix_zb_ph) lvfix_zb_ph(CM_ZB_SRC, 1);   /* after the x5 wait */
    canon_gui_disable_front_buffer(0);         /* the zoom may re-enable Canon drawing (lvfix lv_bounce, zoom icon) */
    /* x1 only after Canon finished x5 (shoot_task / lvplay task); fallback cm_wait(100) */
    if (!&lvfix_zb_wait_x1 || lvfix_zb_wait_x1(100, 1000) < 0) cm_wait(100);
    if (&lvfix_zb_ph) lvfix_zb_ph(CM_ZB_SRC, 2);   /* before x1 */
    zt = (uint32_t)get_ms_clock();
    z = 1;     crop_zb[3] = (uint32_t)prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
    crop_zb[4] = (uint32_t)get_ms_clock() - zt; crop_zb[5] += (crop_zb[1] ? 0u : 1u) + (crop_zb[3] ? 0u : 1u); crop_zb[0]++;   /* passive record */
    if (&lvfix_zb_ph) lvfix_zb_ph(CM_ZB_SRC, 3);   /* after the x1 wait */
}
static void cm_lv_apply_menu(void)
{
    if (!lv || RECORDING) return;
    cm_a1_off();   /* a1 off before the zoom bounce */
    if (!cm_quiet) cm_ov_start(1);                 /* + key lock (cm_ov_on) */
    else canon_gui_disable_front_buffer(0);
    crop_lv_target = crop_preset_index;            /* lvfix switches now (50 ms tick), under the overlay */
    const int prep = cm_ram13_apply();
    /* handshake with the lvfix ctl_task instead of 300 ms (target without the live develop: non-1x3 or 1x3 Full from RAM) */
    if (&lvfix_ctl_n && (crop_preset_index != 1 || crop_ram13_lv)) {
        const uint32_t n0 = lvfix_ctl_n, th = (uint32_t)get_ms_clock();
        msleep(40);
        while (lvfix_ctl_n - n0 < 2u && (uint32_t)get_ms_clock() - th < 300u) msleep(10);
    } else if (cm_prep_wait(prep ? prep : 300) < 0) { cm_ov_draw_on = 0; return; }   /* power switch: nothing more, only stop drawing (as crop_qm_set) */
    if (lv && !RECORDING)
    {
        crop_reinit_now = 1;   /* lvfix: release the LCD crop of 1x3 Full from RAM now (the re-init follows) */
        /* te2 rows ready before the re-init; also 1x3 24p <-> 25p */
        for (int i = 0; i < 40 && ((&lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req))) ||
                                      p25_te2_wait() || cm_c169_wait() || cm_hp1_wait() || cm_hd7_wait());
             i++)
            msleep(10);
        crop_reinit_now = 0;
        cm_x5_commit();                 /* apply right before the re-init (lvfix already has te2 prepared from the menu selection) */
        info_led_on();
        gui_uilock(UILOCK_EVERYTHING);
        uint32_t zt = (uint32_t)get_ms_clock();   /* passive timing */
        const int full = cm_rs720() && !gui_menu_shown();   /* RS7: Resume + unlock in this same call; callers here run with the menu closed */
        if (full && power_off_started()) { crop_rs7[6]++; gui_uilock(UILOCK_NONE); info_led_off(); if (!cm_quiet) cm_ov_stop(); return; }
        if (full) cm_apply_restart(zt); else cm_apply_bounce(zt);
        canon_gui_disable_front_buffer(0);
        gui_uilock(UILOCK_NONE);
        info_led_off();
        lv_dirty = 0;                              /* no further zoom bounce after the menu closes */
        cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169();
        if (!cm_quiet) cm_wait(300);               /* mlv_lite: raw_info of the new mode (refreshed every 250 ms) */
        crop_e1[0]++;                              /* application done => the lvfix watcher re-learns */
    }
    if (!cm_quiet) cm_ov_stop();
    cm_menu_applied = 1;
}

/* PLAYBACK FROM ANYWHERE: the player (own task, outside the menu) requests the mode matching the clip.
 * Same verified path as SET in the menu ("Applying" overlay + zoom bounce, display stays on, GUI mode unchanged);
 * mode 0 = restore the original (Crop mood / old Presets from config). Returns 1 = LV switched, 0 = not needed, -1 = impossible. */
static void cm_lv_apply(int in_menu);
/* The same for preset pi and the given Preview choices (no width and magnification check);
 * answers "would restoring change the running LV?" (= return to the original mode, not the player => pov 0) */
static void cm_x5req(int pi, int fr, int p35, int *w, int *rec)
{
    const cm_p11_t *p = &cm_p11t[(unsigned)pi < (unsigned)CM_P11_N ? pi : 0];
    *w = cm_x5set(p, fr, p35, 0);
    *rec = *w ? ((p->w << 16) | p->h) : 0;
}
/* The player may switch an X0 preset (czw) only to the X0 Full set (cm_sync pov: UHD 1905, 3K 1545, 4K Full 3/4 2031)
 * that the output accepts; same condition as cm_sync (LCD; an external output only with a set in lvfix x5h_tab, which
 * contains the X0 sets => HDMI 1080 too). By design playback from any 4K set switches to Full, as for the other presets.
 * Verified on the LCD in 2031 / 1545; 1905 and HDMI not verified yet. */
static int cm_p5x0_ok(int pi)
{
    int w, rec; cm_x5req(pi, 3, 3, &w, &rec);   /* Preview Full = player override (cm_sync pov: fr 3, p35 3) */
    return w && (!(&lvfix_ext && lvfix_ext) || (&lvfix_x5h_ok && lvfix_x5h_ok((uint32_t)w, (uint32_t)rec)));
}
/* Exports for lvplay (weak): preset by recorded size (+ RAW family: 3.5K CENTER_Z = RAW 3744, other 33K = 3424), the
 * running 1x1 mode with Full preview (2K 1641) as preset index, effective 1x1, preset name. */
/* X0 (czw): 4096x1510 / 3840x1536 / 3072x1920 are unique in the table; x0 1 = gallery (always), 0 = player (X0 only if cm_p5x0_ok) */
static int cm_p11_find(int w, int h, int rw, int x0)
{
    for (int i = 0; i < CM_P11_N; i++) {
        const cm_p11_t *p = &cm_p11t[i];
        if (p->w != w || p->h != h || !p->x5w) continue;
        /* gallery always; player only when the output accepts the X0 Full set (LCD, HDMI 1080) */
        if (p->czw) { if (x0 || cm_p5x0_ok(i)) return i; continue; }
        if (rw > 0 && ((p->cp == 5) != (rw >= 3600))) continue;
        return i;
    }
    return -1;
}
int crop_mood_p11_find(int w, int h, int rw) { return cm_p11_find(w, h, rw, 0); }   /* player (+ X0 on LCD and HDMI 1080) */
int crop_mood_p11_gal(int w, int h, int rw) { return cm_p11_find(w, h, rw, 1); }   /* lvplay gallery: preset name for X0 clips too */
int crop_mood_p11_now(void)
{
    if (!is_5D3 || !CM_11 || !lv || RECORDING || gui_menu_shown() || cm_change_pending()) return -1;
    const int w = crop_x5_w;
    return (w == 1643 || w == 1641 || cm_czf(w)) ? cm_p11e() : -1;   /* Full / 2K: player path a1 */
}
int crop_mood_is11(void) { return CM_11 ? 1 : 0; }
/* the user's Preview choice (3 = Full) for lvtest T2: 3.3K/3K/2.8K/2.5K (cm_fr) and 3.5K (cm_35p) */
static int crop_mood_prev(void) { return (cm_fr & 0xFF) | ((cm_35p & 0xFF) << 8); }
const char * crop_mood_p11_name(int i) { return (unsigned)i < (unsigned)CM_P11_N ? cm_p11t[i].name : "1x1"; }
const char * crop_mood_13_name(int w, int h)   /* (lvplay gallery, weak): name of the 1x3 preset by recorded size (23.976 and 25p), 0 = not in the table */
{
    for (int i = 0; i < CM_P13_N; i++) {
        const int a = (unsigned)cm_p13[i].ar < (unsigned)CM_AR_N ? cm_p13[i].ar : 0;   /* + crops 4..6 (24p only) */
        if (cm_57w[a] == w && cm_57h[a] == h) return cm_p13[i].name;
        if (a < 4 && cm_57w25[a] == w && cm_57h25[a] == h) return cm_p13_25[i].name;
    }
    return 0;
}
/* (lvplay, weak): geometry key of a 1x3 clip for the player override: 5.4K 2.39 (1) / 2.35 (2), 5.1K 2.20 (4), 4.7K 2:1 (5), UHD (6) 23.976, else -1 */
int crop_mood_13_geo(int w, int h)
{
    for (int g = 1; g < CM_AR_N; g++) if (g != 3 && cm_57w[g] == w && cm_57h[g] == h) return g;   /* 3 = 16:9 (4.1K) = mode 3 */
    return -1;
}
/* (lvplay gallery, weak): name of the OG choice by recorded size (5784x3856 "5.8K 3:2", 1920x3760 "5.7K 1.53"), 0 = other */
const char * crop_mood_og_name(int w, int h)
{
    for (int k = 1; k < 3; k++) if (cm_ogt[k].w == w && cm_ogt[k].h == h) return cm_ogt[k].name;
    return 0;
}
/* effective 1x1 preset (config / override) regardless of the preview set; p11_now returns player sets only (not 1649, Fast, Centre) */
static int crop_mood_p11_eff(void) { return (is_5D3 && CM_11) ? cm_p11e() : -1; }
/* lvtest T2 interface (crop_rec_tapi.h) instead of loose weak exports; RAM only, never called without lvtest. */
/* lvtest, style Crop presets (user's choices saved first): t2style(s) = style 0 Crop mood / 1 Crop presets (readback);
 * t2ps(k) = Preset k like the menu => preset read back from the keys (-1 = count, -2 = read back only); t2cat(c) = category c like SET on the
 * Crop mood line => preset applied (-1 = OFF). Applied on return to Crop mood (cm_change_pending => LV restart). */
static int crop_mood_t2style(int st) { if (RECORDING || st < 0 || st > 1) return -1; cm_t2s_save(); cm_ui = st; cm_ui_vis(); return cm_ui; }
static int crop_mood_t2ps(int k)
{
    if (k == -1) return CM_PS_N;
    if (k == -2) return cm_ps_cur();
    if (RECORDING || k < 0 || k >= CM_PS_N) return -1;
    cm_t2s_save();
    cm_ps_set(k);
    return cm_ps_cur();
}
static int crop_mood_t2cat(int c) { if (RECORDING || c < 0 || c >= CM_CAT_N) return -2; cm_t2s_save(); cm_cat_go(c); return cm_ps_cur(); }
/* Mapping only, no key is written: start state z = 0 the current keys, 1 all keys 0, 2 + j = keys 0 after preset j; apply preset k;
 * returns the preset read back | category of k << 8 (-1 = invalid). */
static int crop_mood_t2psmap(int k, int z)
{
    if (k < 0 || k >= CM_PS_N || z < 0 || z >= CM_PS_N + 2) return -1;
    cm_st_t s; memset(&s, 0, sizeof(s));
    if (!z) cm_st_get(&s); else if (z >= 2) cm_ps_keys(z - 2, &s);
    cm_ps_keys(k, &s);
    return (cm_ps_of(&s) & 0xFF) | cm_ps[k].cat << 8;
}
/* 2 buffers: two names valid at once */
static const char *crop_mood_t2psname(int k)
{
    static char b[2][20];
    static int t = 0;
    if (k < 0 || k >= CM_PS_N) return 0;
    t ^= 1;
    cm_ps_name(k, b[t], sizeof(b[t]));
    return b[t];
}
static const struct crop_tapi crop_tapi_v1 = {
    .ver = CROP_TAPI_VER, .t2set = crop_mood_t2set, .t2opt = crop_mood_t2opt, .t2fr = crop_mood_t2fr, .prevset = crop_mood_prevset,
    .restore = crop_t2_restore, .pending = crop_mood_pending, .rec_dims = crop_mood_rec_dims, .p11_eff = crop_mood_p11_eff,
    .push_bits = crop_push_bits, .push_n = &crop_push_n, .h1n = &crop_13_h1n,
    .style = crop_mood_t2style, .ps = crop_mood_t2ps, .cat = crop_mood_t2cat, .psmap = crop_mood_t2psmap, .psname = crop_mood_t2psname,
};
/* an older version = the same structure (appended only) */
const struct crop_tapi *crop_get_tapi(int ver) { return (ver >= 1 && ver <= CROP_TAPI_VER) ? &crop_tapi_v1 : 0; }
/* read-only state for the debug kit / lvtest (crop_diag.h) instead of loose weak exports. */
static const struct crop_diag crop_diag_v1 = {
    .ver = CROP_DIAG_VER,
    .size = sizeof(struct crop_diag),
    .diso_lv = &crop_diso_lv,
    .diso_tb = &crop_diso_tb,
    .diso_3x3 = &crop_diso_3x3,
    .diso_seen = &crop_diso_seen,
    .diso_c0 = &crop_diso_c0,
    .diso_prep = &crop_diso_prep,
    .diso_n1 = &crop_diso_n1,
    .diso_nd = &crop_diso_nd,
    .diso_nk = &crop_diso_nk,
    .diso_tbn = &crop_diso_tbn,
    .diso_tbv = &crop_diso_tbv,
    .diso_hkn = &crop_diso_hkn,
    .diso_tbnat = &crop_diso_tbnat,
    .cut_35k = &crop_35k_cut,
    .cut_33k = &crop_33k_cut,
    .h1_13 = &crop_13_h1,
    .cut3k_169 = &crop_169_cut3k,
    .cut28_169 = &crop_169_cut28,
    .cut25_169 = &crop_169_cut25,
    .pblk_n = &crop_pblk_n,
    .pblk_rst = &crop_pblk_rst,
    .zi_ret = &crop_zi_ret,
    .mood_prev = crop_mood_prev,
    .mood_legacy = crop_mood_legacy,
};
const struct crop_diag *crop_get_diag(int ver) { return ver == CROP_DIAG_VER ? &crop_diag_v1 : 0; }
/* Export (weak) for lvplay PS7: cp7 preset index of the 3x3 HFR row CM_FR_H0 + pi (0..3 = 45 / 48 / 50 / 59.94) when crop_mood_play(5 | pi << 16)
 * can switch to it now (Crop mood 3x3 HFR configured, Canon 720p 50/60 movie mode, not recording), else 0. Pure check - called from the GUI hook. */
int crop_mood_h7(int pi)
{
    if (!is_5D3 || (unsigned)pi >= (unsigned)(CM_FR_N - CM_FR_H0) || !is_movie_mode() || RECORDING || !cm_hfrm()) return 0;
    const cm_fr_t * r = &cm_frt[CM_FR_H0 + pi];
    return cm_fr_720(r) ? r->cp7 : 0;
}
int crop_mood_play(int mode)   /* | 0x100 = no overlay (the caller draws) */
{
    /* 0x2000 = 3x3 with 16:9 crop */
    /* 0x1000 = as a menu selection */
    int quiet = (mode & 0x100) != 0, prep = (mode & 0x200) != 0, query = (mode & 0x800) != 0, cfg = (mode & 0x1000) != 0, p169 = (mode & 0x2000) != 0,
        p11 = (mode >> 16) & 0xFF;
    mode &= 0xFF;
    if (!is_5D3 || mode < 0 || mode > 5) return -1;   /* 3 = 1x3 16:9; 4 = 1x1 preset p11 (bits 16..23); 5 = 3x3 HFR row CM_FR_H0 + p11 (PS7) */
    if (mode == 5 && !crop_mood_h7(p11)) return -1;   /* only from Crop mood 3x3 HFR in Canon 720p 50/60 (RS7 restart path, never a zoom bounce) */
    /* T2 (0x1000) as a menu selection; the player with X0 only for the X0 Full set the output accepts */
    if (mode == 4 && ((unsigned)p11 >= (unsigned)CM_P11_N || (!cfg && (!cm_p11t[p11].x5w || (cm_p11t[p11].czw && !cm_p5x0_ok(p11)))))) return -1;
    /* 1 | g << 16 for g 0 (2.46) / 1 (2.39) / 2 (2.35) / 4 (2.20) / 5 (2:1) / 6 (UHD); 16:9 = mode 3 */
    if (mode == 1 && (p11 >= CM_AR_N || p11 == 3)) return -1;
    const int g13 = mode == 1 ? p11 : 0;   /* every other override and the restore (0) => 2.46 */
    if (query) {   /* would restoring the original mode change the running LV? (no writes to globals: lvfix reads them 20x/s) */
        if (!cm_play_ovr || !lv || RECORDING || !is_movie_mode()) return 0;
        const int op = (unsigned)cm_p11 < (unsigned)CM_P11_N ? cm_p11 : 0;   /* ORIGINAL preset (CM_P11 = override) */
        /* Crop mood OFF = native (as cm_sync), not the old crop.preset; geometry key (cm_geo of the config) */
        int idx = cm_ogc()       ? cm_ogt[cm_ogc()].cp
                  : cm_mode == 3 ? cm_p11t[op].cp
                  : cm_mode == 2 ? cm_3x3_idx()
                  : cm_mode == 1 ? 1
                  : cm_legacy    ? crop_preset_cfg
                                 : 0,
            rt = cm_mode == 1                                   ? cm_ari()
                 : (cm_mode == 2 || cm_mode == 3 || !cm_legacy) ? 0
                                                                : ratios_cfg;
        int active = patch_active ? crop_preset : CROP_PRESET_OFF, tgt = crop_presets[idx];
        int r = tgt != active || (active == CROP_PRESET_1x3 && cm_lv_ratios >= 0 && rt != cm_lv_ratios);
        /* 1x1 -> 1x1 (another register set / recording crop = restart); 5.8K has no x5 set */
        if (!r && cm_mode == 3 && !cm_ogc()) { int w, rec; cm_x5req(op, cm_fr, cm_35p, &w, &rec); r = (w != crop_x5_w || rec != crop_x5_rec); }
        if (!r) r = p25_code(cm_mode, op) != crop_p25;   /* back to 25p (the player runs 23.976) = restart */
        if (!r) r = cm_c169_lv >= 0 && cm_c169_cfg() != cm_c169_lv;   /* back from native 3:2 (gallery / 3:2 clip) to the 3x3 16:9 crop = restart */
        if (!r) r = cm_ram13_cfg() != crop_ram13_lv;   /* back from the live develop of the player to 1x3 Full from RAM (or the other way) = restart */
        return r;
    }
    /* bit 0x400 (restore via Pause/Resume) is gone: the restore uses a zoom bounce */
    if (prep) {   /* only select the mode (lvfix prepares in live LV as on a menu selection), restart with the next call */
        if (!lv || RECORDING || gui_menu_shown()) return -1;
        lv_dirty = 0;                              /* no own refresh from polling meanwhile */
        if (mode == 4) { cm_play_p11 = p11; }
        if (mode == 5) cm_play_h7 = CM_FR_H0 + p11;
        cm_play_g13 = g13;   /* before cm_sync (ratios) */
        cm_play_ovr = mode;
        cm_play_169 = mode == 2 && p169;
        cm_play_cfg = mode && cfg;
        if (mode != 2 || !cfg) cm_play_fr = -1; /* T2 row only with the 3x3 override 0x1000 */
        cm_sync();
        cm_t2_mlv(cm_play_cfg);
        cm_p5_hold = CM_11 ? 1 : 0; cm_p5_hold_t = get_ms_clock();   /* 1x1 target => enter x5 only after the restart */
        return 0;
    }
    if (mode && (!lv || RECORDING || gui_menu_shown() || !is_movie_mode())) return -1;
    if (mode == 4) cm_play_p11 = p11;
    if (mode == 5) cm_play_h7 = CM_FR_H0 + p11;
    cm_play_g13 = g13;   /* before cm_sync (ratios) */
    /* T2 row only with the 3x3 override 0x1000 */
    cm_play_ovr = mode; cm_play_169 = mode == 2 && p169; cm_play_cfg = mode && cfg; if (mode != 2 || !cfg) cm_play_fr = -1;
    cm_sync(); cm_t2_mlv(cm_play_cfg);
    /* 1x3 Preview only with an LV restart */
    if (!lv || RECORDING || gui_menu_shown() || !cm_change_pending()) {
        crop_lv_target = crop_preset_index;
        if (!lv) cm_ram13_apply();
        cm_p5_hold = 0;
        return 0;
    }
    cm_ov_title = "MLV player"; cm_quiet = quiet;
    cm_lv_apply_menu();
    cm_p5_hold = 0;   /* restart done (crop_lv_target switched) => polling may enter x5 */
    cm_ov_title = "Crop mood"; cm_quiet = 0;
    cm_menu_applied = 0;                           /* outside the menu: no menu exit to handle */
    return 1;
}

int crop_canon_size(int k);
extern void __attribute__((weak)) ui_cfg_save_req(void);   /* ui: save the config 1.5 s from now (not in REC / menu, not after the power switch) */
/* Exports (lvplay weak): the player remembers the choice when it changes the Canon size; before it sets the user's size (kind) back later than
 * usual, it asks: 0 = keep the current size, because a choice made meanwhile runs in it and would not run in that one. An unchanged choice, or
 * nothing remembered (start after a power-off during playback) => back. Kinds 11.. = 720p. */
static cm_st_t cm_cs_pl; static int cm_cs_plv = 0;
void crop_canon_size_mark(void) { cm_st_get(&cm_cs_pl); cm_cs_plv = 1; }
int crop_canon_size_back(int kind)
{
    cm_st_t s; cm_st_get(&s);
    if (!cm_cs_plv || !memcmp(&s, &cm_cs_pl, sizeof(s))) return 1;
    return !cm_mode || cm_cs_need() >= 0 || (kind >= 11) == (cm_hfrm() ? 1 : 0);
}
/* Canon Movie rec. size for the choice (cs = cm_cs_need). 1 = LV restarted, 0 = not now (stays armed), 2 = this ROM cannot do it, -1 = power switch */
static int cm_cs_run(int cs)
{
    const int k0 = crop_canon_size(-1), v0 = cm_cs_vm(), r = crop_canon_size(cs);
    if (r == -3 || power_off_started()) return -1;
    if (r == -2) { cm_cs_pend--; return 0; }
    cm_cs_pend = 0;
    if (&ui_cfg_save_req) ui_cfg_save_req();       /* the values below belong to the choice, but menu_task saved the config right after the menu closed */
    if (r < 0) { cm_cs_our = cm_cs_org = 0; return r == -1 ? 2 : 1; }   /* refused: the choice runs native and the menu line says so */
    if (!cm_mode) { cm_cs_our = cm_cs_org = 0; return 1; }
    if (!cm_cs_org || (cm_cs_our >> 8) != v0) cm_cs_org = k0 | v0 << 8;   /* first switch, or the user set the size meanwhile */
    cm_cs_our = r | cm_cs_vm() << 8;
    return 1;
}
static int cm_hb_nd = 0;   /* HB1 restart under the intro screen: the display stays on (the intro covers LV, bs_task redraws it) */
static int cm_menu_wait(int shown)   /* until the ML menu is open (1) / closed (0), at most 1.5 s; 0 = it did not happen, -1 = power switch */
{
    for (int t = 0; t < 1500; t += 10) {
        if (power_off_started()) return -1;
        if (!gui_menu_shown() == !shown) return 1;
        msleep(10);
    }
    return 0;
}
/* After an LV start Canon turns the display on with the first displayed frame; until then the core leaves it to Canon (canon_turn_on_display).
 * The ML menu must not open before that: menu_task closes it when the display is off. At most 3 s. -1 = power switch */
static int cm_display_wait(void)
{
    int t = 0;
    for (; t < 3000 && !display_is_on(); t += 10) {
        if (power_off_started()) return -1;
        if (t % 500 == 0) display_on();            /* in case Canon does not */
        msleep(10);
    }
    crop_rs7[7] = t;
    return 0;
}
/* SET IN THE OPEN MENU FOR A CHANGE THAT NEEDS A FULL LV RESTART (cs >= 0: the other Canon size; cs < 0: Canon 720p HFR). The ML menu does
 * not survive an LV stop (Canon turns the display off => menu_task closes it) and its change of the Canon GUI mode must not fall into the
 * restart => the menu is closed first, LV restarts and the menu opens again at the same place, all under "Applying" (key lock, no menu
 * drawing). So the menu shows the applied mode right after SET, like after a zoom bounce. Any step that does not happen leaves the choice
 * waiting for the menu close (cm_cs_pend / cm_change_pending). Polling only (blocks ~3 s); after the power switch nothing more, the
 * overlay only stops drawing. */
static void cm_lv_apply_reopen(int cs)
{
    const int sub = is_submenu_or_edit_mode_active();
    int r = 1;
    crop_rs7[1]++;
    cm_ov_start(1);
    gui_stop_menu();
    const int closed = cm_menu_wait(0);
    if (closed < 0) goto power;
    if (!closed) { cm_ov_stop(); return; }
    if (cm_prep_wait(200) < 0) goto power;         /* Canon GUI mode settled before LV stops */
    cm_quiet = 1;                                  /* the overlay runs until the menu is back */
    if (cs >= 0) { cm_cs_arm(); r = cm_cs_run(cs); if (r < 0) goto power; }
    if (r && cm_change_pending()) {                /* HFR -> HFR, or 1x3 with the live develop: LV runs native after the size change */
        if (crop_preset_index == 1) {              /* lvfix prepares it only now, in the running LV */
            crop_lv_target = crop_preset_index;
            cm_ram13_apply();
            if (cm_prep_wait(1300) < 0) goto power;
        }
        cm_lv_apply_menu();
    }
    cm_quiet = 0;
    if (cm_prep_wait(700) < 0) goto power;         /* first frames after the re-init, mlv_lite raw_info of the new mode */
    if (cm_display_wait() < 0) goto power;
    gui_open_menu();
    const int open = cm_menu_wait(1);
    if (open < 0) goto power;
    if (open && sub) menu_open_submenu(0);
    if (cm_prep_wait(300) < 0) goto power;         /* Canon GUI mode of the menu settled (menu_open, first redraws) */
    cm_ov_stop();
    cm_st_get(&cm_cs_key); cm_cs_conf = 0;         /* this choice is done (applied or refused by Canon) */
    cm_menu_applied = 1;                           /* the menu close restarts LV as after every SET */
    return;
power:
    cm_quiet = 0; cm_ov_draw_on = 0;
}
static void cm_lv_apply(int in_menu)   /* in_menu = confirmed with SET in the open menu */
{
    if (in_menu) {
        const int cs = cm_cs_req();
        if (cs >= 0 || (cm_change_pending() && cm_rs720())) cm_lv_apply_reopen(cs);
        else if (cm_change_pending()) cm_lv_apply_menu();
        return;
    }
    int cs = cm_cs_pend ? cm_cs_need() : -1;
    if (cs < 0) { if (is_movie_mode() && !cm_play_ovr) cm_cs_pend = 0; }   /* photo mode / player: not decided yet (cm_cs_tick) */
    else if (!lv || LV_PAUSED || RECORDING || gui_menu_shown()) cs = -1;   /* later (cm_cs_tick) */
    /* leaving the menu: restart even after an in-menu application (zoom bounce); a full restart guarantees a clean LV */
    int force = cm_menu_applied;
    cm_menu_applied = 0;
    if (cs < 0 && !cm_change_pending() && !(force && lv && !RECORDING && is_movie_mode())) { cm_exit_ov = 0; if (!display_is_on()) display_on(); return; }
    /* TRANSITION BEHIND A BLANKED DISPLAY: after the menu closed, the image was broken for ~1 s (intermediate state: live 1x3
     * already without lvfix, then the Canon re-init). Pressing MENU twice by hand hides that state behind the Canon menu;
     * here the display is turned off right on the menu close edge and back on only after the new mode settled. A black BMP
     * is not enough: clrscr in PauseLiveView and ML redraws erase it; a display that is off has nothing to redraw. */
    cm_a1_off();                                   /* a1 off before Pause/Resume */
    if (!cm_hb_nd) display_off();
    if (cs >= 0) {
        info_led_on();
        const int r = cm_cs_run(cs);
        if (r < 0) return;                         /* power switch: nothing more */
        if (r == 1 && !cm_change_pending()) goto shown;
        info_led_off();
        if (!r) { cm_exit_ov = 0; if (!cm_hb_nd) display_on(); if (gui_menu_shown()) cm_menu_was_shown = 1; return; }
    }
    crop_lv_target = crop_preset_index;            /* lvfix switches only NOW, behind the blanked display */
    const int prep = cm_ram13_apply();
    /* 1300 = 1x3 with the live develop is prepared only now; the menu may have reopened right away; lvfix (50 ms tick) turns off/on in live LV; power switch =>
     * nothing more */
    if (cm_prep_wait(prep || cs >= 0 ? 1300 : 300) < 0) return;
    if (gui_menu_shown() || !lv || RECORDING) { cm_exit_ov = 0; if (!cm_hb_nd) display_on(); if (gui_menu_shown()) cm_menu_was_shown = 1; return; }
    info_led_on();
    crop_reinit_now = 1;   /* lvfix: release the LCD crop of 1x3 Full from RAM now (the re-init follows) */
    /* te2 rows ready before the re-init; also 1x3 24p <-> 25p */
    for (int i = 0; i < 40 && ((&lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req))) ||
                                  p25_te2_wait() || cm_c169_wait() || cm_hp1_wait() || cm_hd7_wait());
         i++)
        msleep(10);
    crop_reinit_now = 0;
    cm_x5_commit();
    if (power_off_started()) return;                         /* power switch: nothing more */
    gui_uilock(UILOCK_EVERYTHING);
    PauseLiveView();
    ResumeLiveView();
    gui_uilock(UILOCK_NONE);
    for (int i = 0; i < 30 && (!lv || LV_PAUSED); i++) msleep(100);
shown:
    msleep(700);                                   /* first frames after the re-init */
    if (power_off_started()) return;
    cm_exit_ov = 0;
    if (!cm_hb_nd) display_on();                   /* after uilock NONE (fake button) */
    info_led_off();
    lv_dirty = 0;                                  /* no zoom bounce after the restart */
    cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169();
    msleep(500);                                   /* so that raw_info / mlv_lite see the new mode */
}

/* CANON MOVIE REC. SIZE FROM THE MODULE (1920x1080 <-> 1280x720). Both Canon ways - the menu (0xFF606B68) and the LV quick menu
 * (0xFF627D38) - only read the current setting and end in the same ROM function 0xFF4AE4A8(kind, video system): it refuses an unsupported
 * kind, builds the complete 24-byte block {mode, size, fps, GOP, f4, compression} from the ROM tables and requests PROP_VIDEO_MODE. Calling
 * it keeps the block coherent (the core still blocks prop_request_change of this property: "corrupted video headers"). Order as with the
 * Canon menu: LV stopped -> size -> the property is back -> our choice prepared for the new size -> LV start = a single restart.
 * k: -1 = only return the current kind, 0 = 1080p 23.976, 1 = 720p 50 / 60 (by the video system), >= 2 = exactly this kind (restore);
 * the compression (ALL-I / IPB) stays. Returns the kind in effect; -1 = other ROM / unknown setting, -2 = not now (no LV, REC, menu, photo),
 * -3 = power switch (nothing more was done), -4 = Canon refused the kind or the property did not come back (LV restarted unchanged).
 * LV is started by the property alone, not by ResumeLiveView: that one also restores the zoom from before the pause, and coming from 1x1
 * (which runs in x5) it would put Canon 720p into x5 - a zoom change in 720p HFR froze the camera [measured]. Canon starts LV in x1 and
 * a 1x1 choice enters x5 from the polling as after any other LV start.
 * 1x3 with the live develop (Full LL, HDMI, the player) is prepared by lvfix only in a running 1080p LV => LV starts native and the choice
 * stays pending (cm_change_pending); the caller applies it like any other change from 3x3.
 * Canon stores the setting => the caller restores it. Blocks ~2 s: never call it from a GUI / property hook.
 * crop_cvm (lvtest log): [0] switches [1] kind before [2] kind wanted [3] ms until LV stopped [4] ms until the property was back
 * [5] ms until the choice was prepared [6] ms until LV ran again [7] LV started only by the 2nd request or not at all
 * [8] ms until the preset hooks were switched (update_patch in our PROP_LV_ACTION handler, another task) [9] not within 500 ms (total) */
#define CVM_SET  ((int  (*)(int, int))0xFF4AE4A8)                                /* (kind, system) => 1 = requested */
#define CVM_KIND ((int  (*)(int, int, int, int, int, int, int *))0xFF4AE068)     /* (size, fps, mode, f4, compression, system, &kind) => 1 = found */
#define CVM_GET  ((void (*)(uint32_t *))0xFF1985D0)                              /* current block, 6 words */
#define CVM_SYS  ((int  (*)(int))0xFF194020)                                     /* (7) => video system 0 NTSC / 1 PAL */
volatile uint32_t crop_cvm[10] = { 0 };
static int cvm_kind(uint32_t * b, int sys) { int k = -1; CVM_GET(b); return CVM_KIND(b[1], b[2], b[0], b[4], b[5], sys, &k) == 1 ? k : -1; }
static int cvm_lv_start(void)   /* 1 = LV runs */
{
    int x = 0;
    if (power_off_started()) return 0;
    prop_request_change_wait(PROP_LV_ACTION, &x, 4, 1000);
    for (int i = 0; i < 30 && (!lv || LV_PAUSED); i++) { if (power_off_started()) return 0; msleep(100); }
    return lv && !LV_PAUSED;
}
int crop_canon_size(int k)
{
    uint32_t b[6];
    if (!is_5D3 || *(uint32_t *)0xFF4AE4A8 != 0xE92D4030 || *(uint32_t *)0xFF4AE068 != 0xE92D5FFC || *(uint32_t *)0xFF1985D0 != 0xE3500000) return -1;
    const int sys = CVM_SYS(7), cur = cvm_kind(b, sys);
    if (k < 0 || cur < 0) return cur;
    const int ipb = b[5] == 3 ? 1 : 0, t = k == 0 ? 6 + ipb : k == 1 ? 11 + (sys ? 1 : 0) + 2 * ipb : k;
    if (t == cur) return cur;
    if (!is_movie_mode() || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || power_off_started()) return -2;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    int r = -4, i;
    crop_cvm[0]++; crop_cvm[1] = cur; crop_cvm[2] = t; crop_cvm[4] = crop_cvm[5] = 0;
    cm_a1_off();                                   /* as before every Pause / Resume */
    if (power_off_started()) return -3;
    gui_uilock(UILOCK_EVERYTHING);
    PauseLiveView();
    crop_cvm[3] = (uint32_t)get_ms_clock() - t0;
    if (power_off_started()) return -3;
    if (LV_PAUSED && CVM_SET(t, sys) == 1)
        for (i = 0; i < 100 && r != t; i++) {      /* Canon and our own copy both have the new size */
            msleep(20);
            if (power_off_started()) return -3;
            if (cvm_kind(b, sys) == t && video_mode_resolution == (int)b[1] && video_mode_fps == (int)b[2]) r = t;
        }
    crop_cvm[4] = (uint32_t)get_ms_clock() - t0;
    if (r == t) {                                  /* the choice for the new size, as in cm_lv_apply, with LV stopped */
        cm_sync();
        if (crop_preset_index == 1 && !(cm_ram13() && !(&lvfix_ext && lvfix_ext))) { cm_cs_nat = 1; cm_sync(); }
        crop_lv_target = crop_preset_index;
        cm_ram13_apply();
        if (cm_prep_wait(300) < 0) return -3;
        for (i = 0; i < 40 && ((&lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req))) ||
                                  p25_te2_wait() || cm_c169_wait() || cm_hp1_wait() || cm_hd7_wait());
             i++)
            msleep(10);
        cm_x5_commit();
    }
    crop_cvm[5] = (uint32_t)get_ms_clock() - t0;
    if (!cvm_lv_start()) { crop_cvm[7]++; cvm_lv_start(); }
    crop_cvm[6] = (uint32_t)get_ms_clock() - t0;
    if (power_off_started()) return -3;
    gui_uilock(UILOCK_NONE);
    lv_dirty = 0;                                  /* no zoom bounce after the restart */
    cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169();
    crop_e1[0]++;                                  /* application done => the lvfix watcher re-learns */
    /* otherwise the caller sees a pending change and restarts LV once more */
    for (i = 0; i < 50 && cm_change_pending(); i++) { if (power_off_started()) return -3; msleep(10); }
    crop_cvm[8] = i * 10; if (i == 50) crop_cvm[9]++;
    if (cm_cs_nat) { cm_cs_nat = 0; cm_sync(); }   /* now selected, not applied */
    return r;
}

/* Crop mood mode WITHOUT the menu (m < 0 is also used by lvfix_native_preview). m < 0 = query only; otherwise switch
 * (same path as closing the menu with a change). Returns the previous cm_mode, -1 = impossible.
 * A 1x3 target => lvfix prepares 1.3 s before the restart. */
int crop_x5_cm(int m)
{
    if (m < 0) return (int)cm_mode;
    if (!is_5D3 || m > 3 || cm_play_ovr || !lv || RECORDING || gui_menu_shown() || !is_movie_mode()) return -1;
    int prev = (int)cm_mode;
    cm_mode = m; cm_sync();
    msleep(m == 1 ? 1300 : 400);
    if (cm_change_pending()) { cm_menu_applied = 0; cm_lv_apply(0); }
    return prev;
}


/* === API for the RATE quick menu (module ui, qmenu.c) ===
 * Exports (ui links them weak). Called ONLY from CBR_SHOOT_TASK (ui rb_tick) = the same task as crop_rec_polling_cbr
 * => polling does not run between the selection and the restart (crop_lv_target is not switched in live LV, no
 * cm_p5_hold needed). Mode = list row over the EXISTING preset tables (cm_p13 / cm_p11t / 3x3 cm_p33 / OG), order 1x3,
 * 1x1, 3x3; saved keys unchanged. TEST rows (1x1 without a preview set = "Centre only - TEST", Full-res 5.8K / 5.7K 1.53)
 * only with CM_QM_TEST 1 (release: 0 = verified rows only).
 * HFR > 25p is not a preset (Frame rate 3x3 = crop.cm_hfr stays from the menu). Applying = the player/T2 path (1x3
 * preparation >= 1.2 s + zoom bounce) under the "Applying" overlay (cm_ov_start: key lock incl. REC already during the
 * preparation) => cm_lv_apply_menu (cm_quiet: the caller holds the overlay) incl. waiting for te2 / 16:9 crop. */
#define CM_QM_TEST 0   /* TEST rows of the list: a constant, like P25_11_ON */
static volatile uint32_t cm_qm_n = 0, cm_qm_ms = 0;   /* number of applications with LV restart / duration of the last one (ms, incl. preparation); ui log */
/* row i => mode (1 1x3, 2 3x3, 3 1x1) + preset of the mode (-1 = the OG choice of the mode); 0 = not in the list */
static int cm_qm_at(int i, int *m, int *p)
{
    if (i < 0) return 0;
    if (i < CM_P13_N) { *m = 1; *p = i; return 1; }
    i -= CM_P13_N;
    for (int k = 0; k < CM_P11_N; k++)
        if (cm_p11t[k].x5w || CM_QM_TEST) { if (!i--) { *m = 3; *p = k; return 1; } }   /* x5w 0 = Centre-only preview, no player (TEST) */
    if (i < 2) { *m = 2; *p = i; return 1; }
    i -= 2;
    if (CM_QM_TEST && i < 2) { *m = i ? 1 : 3; *p = -1; return 1; }   /* 5.8K 3:2 (1x1), 5.7K 1.53 (1x3) */
    return 0;
}
int crop_qm_count(void) { int n = 0, m, p; while (cm_qm_at(n, &m, &p)) n++; return n; }
const char * crop_qm_name(int i)   /* preset name of the row (without mode), 0 = not in the list */
{
    int m, p;
    if (!cm_qm_at(i, &m, &p)) return 0;
    if (p < 0) return cm_ogt[m == 3 ? 1 : 2].name;
    return m == 1 ? cm_p13[p].name : m == 3 ? cm_p11t[p].name : p ? "1080p 16:9" : "1080p 3:2";
}
int crop_qm_mode(int i)   /* mode of the row 1 / 2 / 3, | 0x100 = TEST row; 0 = not in the list */
{
    int m, p;
    if (!cm_qm_at(i, &m, &p)) return 0;
    return m | ((p < 0 || (m == 3 && !cm_p11t[p].x5w)) ? 0x100 : 0);
}
int crop_qm_get(void)   /* row of the Crop mood config; -1 = OFF / not in the list (TEST without CM_QM_TEST, old 1x3 2.39/2.35) / player override */
{
    if (!is_5D3 || cm_play_ovr || !cm_mode || cm_hfrm()) return -1;   /* 3x3 HFR (Canon 720p) is not in the list */
    const int og = cm_ogc();
    const int p = og ? -1 : cm_mode == 3 ? ((unsigned)cm_p11 < (unsigned)CM_P11_N ? (int)cm_p11 : 0) : cm_mode == 2 ? (cm_p33 == 1) : cm_p13_idx();
    if (p < 0 && !og) return -1;
    int m, q;
    for (int i = 0; cm_qm_at(i, &m, &q); i++) if (m == (int)cm_mode && q == p) return i;
    return -1;
}
int crop_qm_info(int cfg) { return cfg == 0 ? (int)cm_qm_n : cfg == 1 ? (int)cm_qm_ms : cfg == 2 ? CM_QM_TEST : 0; }   /* ui log */
/* Resolution and aspect ratio are separate in the quick menu: row of the SAVED preset of mode m (Crop mood keeps it while
 * another mode is active: cm_p11 / cm_preset+cm_ar / cm_p33 / cm_og), i.e. where the Crop mood menu jumps on a mode change;
 * a preset not in the list (TEST without CM_QM_TEST, old 1x3 2.39/2.35) => 1st row of the mode; -1 = mode without rows. */
int crop_qm_modrow(int m)
{
    int mm, q, first = -1;
    const int og = (m == 3 && (cm_og & 1)) || (m == 1 && (cm_og & 2));
    const int p = og ? -1 : m == 3 ? ((unsigned)cm_p11 < (unsigned)CM_P11_N ? (int)cm_p11 : 0) : m == 2 ? (cm_p33 == 1) : cm_p13_idx();
    for (int i = 0; cm_qm_at(i, &mm, &q); i++)
        if (mm == m) { if (first < 0) first = i; if (q == p && (p >= 0 || og)) return i; }
    return first;
}
/* Apply row i: config (as Crop mood > Resolution / Aspect ratio = cm_pset, mlv_lite options) + LV restart.
 * Blocks (<= ~3 s), task context only. Returns 1 = LV restarted, 0 = no change / no restart,
 * -1 = impossible (outside LV / movie, ML menu, REC, player, overlay, shutdown). */
int crop_qm_set(int i)
{
    int m, p;
    if (!is_5D3 || !cm_qm_at(i, &m, &p)) return -1;
    if (power_off_started()) return -1;   /* nothing after a power switch event */
    if (!lv || RECORDING || gui_menu_shown() || !is_movie_mode() || cm_play_ovr || cm_ov_on) return -1;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    cm_mode = m;
    if (m == 2) cm_33fam(0);                       /* RATE 3x3 rows = family "3x3" (the HFR choice stays in crop.cm_hfr_x) */
    cm_pset(p < 0 ? cm_np0() : p);                 /* cm_sync + cm_mlv_set; crop_preset_index = target => lvfix prepares 1x3 in live LV */
    if (cm_cs_need() >= 0) {                       /* the row needs the other Canon size: like closing the ML menu with it */
        cm_cs_arm(); cm_lv_apply(0);
        cm_qm_n++; cm_qm_ms = (uint32_t)get_ms_clock() - t0;
        return 1; }
    /* only mlv_lite options (no readout / register set change), like closing the menu without a restart */
    if (!cm_change_pending()) { crop_lv_target = crop_preset_index; return 0; }
    cm_ov_start(1);                                /* "Applying" + key lock (REC, half-shutter ...) from now on */
    /* 1x3 target from another mode => prepare the 1x3 fix in live native LV (player 1200 ms, crop_x5_cm 1300 ms) */
    if (crop_preset_index == 1 && crop_lv_target != 1)
        for (int t = 0; t < 1300; t += 50) {
            if (power_off_started()) { cm_ov_draw_on = 0; return -1; }   /* power switch: nothing more (not even overlay / patch cleanup), only stop drawing */
            msleep(50);
        }
    cm_quiet = 1;                                  /* the overlay already runs (cm_ov_start above) => cm_lv_apply_menu without its own start/stop */
    cm_lv_apply_menu();                            /* crop_lv_target, lvfix handshake / 300 ms, wait for te2 + 25p + HFR + 16:9 crop, zoom bounce */
    cm_quiet = 0;
    msleep(300);                                   /* as cm_wait(300) without cm_quiet in cm_lv_apply_menu: mlv_lite raw_info of the new mode */
    cm_ov_stop();                                  /* outside the menu: BMP transparent, Canon fb, redraw */
    cm_menu_applied = 0;                           /* outside the menu: no menu exit to handle (as crop_mood_play) */
    cm_qm_n++; cm_qm_ms = (uint32_t)get_ms_clock() - t0;
    return 1;
}
/* Dual ISO as Crop mood > Dual ISO (cm_diso_select): k < 0 = read only (0 OFF, 1 Clean preview, 2 Always dual;
 * -1 = dual_iso.mo not loaded), otherwise set. */
int crop_qm_diso(int k)
{
    if (!cm_diso_mod()) return -1;
    if (k < 0 || k > 2) return cm_diso_cur();
    cm_diso_set(k);
    cm_ui_diso = k;
    return cm_diso_cur();
}
/* Frame rate of row i as in Crop mood > Frame rate (the quick menu shows the crop bottom centre while browsing):
 * 1x1 / 1x3: 23.976 + 25 only when p25_cap (1x3 currently off in p25_cap: bars + Err70 => the quick menu offers the same
 * as the menu); 3x3: cm_frt rows id 0 (23.976), 2 (25) and 1 (39 = 38.977 fps; REC verified clean => RATE offers the
 * same as the menu), no HFR 45-59.94 (Canon 720p); OG (TEST) only its own fps.
 * crop_qm_fps: k < 0 => number of choices, otherwise fps x 1000 of choice k (3x3: 0 / 1 / 2 = id 0 / 2 / 1). */
static int cm_qm_3x3_id(int k) { return k == 1 ? 2 : k == 2 ? 1 : 0; }   /* RATE 3x3 choice => cm_frt row id (23.976 / 25 / 39) */
int crop_qm_fps(int i, int k)
{
    int m, p;
    if (!cm_qm_at(i, &m, &p)) return 0;
    const int n = p < 0 ? 1 : m == 2 ? 3 : 1 + p25_cap(m, p);   /* 3x3 23.976 / 25 / 39 */
    if (k < 0) return n;
    if (p < 0) return cm_og_fps1k(m == 3 ? 1 : 2);
    if (m == 2) return cm_frt[cm_fr_row(cm_qm_3x3_id(k < n ? k : 0))].fps1k;
    return (k == 1 && n > 1) ? 25000 : 23976;
}
int crop_qm_fpscur(int i)   /* choice the config gives for row i (0 / 1, 3x3 also 2); -1 = other (3x3 45-59.94 from the menu) */
{
    int m, p;
    if (!cm_qm_at(i, &m, &p)) return -1;
    if (p < 0) return 0;
    if (m == 2) return cm_hfr == 0 ? 0 : cm_hfr == 2 ? 1 : cm_hfr == 1 ? 2 : -1;   /* 39 = choice 2 */
    return (cm_25p && p25_cap(m, p)) ? 1 : 0;
}
/* row i + Frame rate choice k (-1 = config unchanged) with one LV restart; config as in the menu (cm_25p / cm_hfr), returns as crop_qm_set */
int crop_qm_set2(int i, int k)
{
    int m, p;
    if (!is_5D3 || !cm_qm_at(i, &m, &p)) return -1;
    if (power_off_started()) return -1;   /* nothing after a power switch event */
    if (!lv || RECORDING || gui_menu_shown() || !is_movie_mode() || cm_play_ovr || cm_ov_on) return -1;
    if (k >= 0 && k < crop_qm_fps(i, -1) && p >= 0) {
        /* cm_hfr id: 0 = 23.976 native, 2 = 25, 1 = 39 (family "3x3" first => the HFR choice is kept) */
        if (m == 2) { cm_33fam(0); cm_hfr = cm_qm_3x3_id(k); }
        else cm_25p = crop_qm_fps(i, k) == 25000;                  /* p25_code => crop_p25_req in cm_sync (cm_pset in crop_qm_set) */
    }
    return crop_qm_set(i);
}
/* Recording of row i with Frame rate choice k (-1 = 0): RAW width x height, sq = 3 (1x3 desqueeze) / 1; returns fps x 1000.
 * Sizes from the preset tables (cm_13w / cm_p11t / cm_frt / cm_ogt). */
int crop_qm_dims(int i, int k, int *w, int *h, int *sq)
{
    int m, p;
    if (!cm_qm_at(i, &m, &p) || !w || !h || !sq) return 0;
    const int f = crop_qm_fps(i, k < 0 ? 0 : k);
    *sq = m == 1 ? 3 : 1;
    if (p < 0) { const cm_og_t * o = &cm_ogt[m == 3 ? 1 : 2]; *w = o->w; *h = o->h; return f; }
    if (m == 3) { *w = cm_p11t[p].w; *h = cm_p11t[p].h; return f; }
    if (m == 2) { const int hr = cm_frt[cm_fr_row(cm_qm_3x3_id(k < 0 ? 0 : k))].h; *w = 1920; *h = (p == 1 && hr > 1080) ? 1080 : hr; return f; }
    const int r = cm_p13[p].ar;
    *w = cm_13w(r); *h = cm_13h(r);   /* 1x3 only 23.976 (p25_cap) => cm_p13 / cm_57w */
    return f;
}

/* Re-arm of the 1x1 register set after an output event. The HDMI guard in polling switches 1x1 to Centre (crop_x5_w 0) when,
 * after an event, the HDMI output is not verified yet (guard for the Canon reinit); after verification nobody restored the set
 * (x5 entry in polling only from x1) until a restart on menu close, so the user had to apply again after returning from PLAY.
 * Measured: player return 3x3 -> 1x1 2.39 => 5 HDMI events within ~10 s, set 1643 -> 0, output verified again ~10 s later,
 * Centre stayed for 35 s until a manual apply. A return 1x1 -> 1x1 (zoom bounce only) has no events => no problem.
 * Now: Centre only because of the guard (choice = set, applied 0) + verified HDMI with the set (cm_x5h) for 2 s in a row +
 * nothing else running (menu, REC, overlay, player incl. return, zoom 10x) => the same restart as closing the menu
 * (cm_lv_apply 0, commit already with the verified output). Max 3x per 60 s (against a loop). Counter crop_hp_rearm. */
volatile int crop_hp_rearm = 0;   /* export (lvfix weak): number of set re-arms done */
extern int __attribute__((weak)) lvplay_busy(void);   /* lvplay: session / Loading / switch / player return */
/* HB1: after power-on in Canon 720p HFR the LV starts before lvfix => Canon's preview of the HFR readout (stretched x1.67, LCD rect
 * 0x0 [measured]) until two LV inits (twice). lvfix_hp1_need says an init is needed (1 keys not seen, 2 set prepared).
 * Restart = the menu-close path cm_lv_apply(0) (Pause/Resume in Canon 720p HFR with the waits incl. cm_hp1_wait; never the zoom bounce there -
 * it froze). UNDER the intro screen (lvfix holds the intro while
 * the need lasts, bs_hp1hold) after 300 ms of need and without blanking the display (cm_hb_nd: the intro covers LV, bs_task redraws it - the
 * intro's own UNHEALTHY reinit works the same way); after the intro (e.g. intro OFF) after 1.5 s with the display blanked as at a menu close. Only outside menu
 * / REC / player / overlay, 1.5 s after the last one; at most 2 per preset (no loop). Always on (measured); counters crop_hb (lvdbg KRYT2 line). */
extern volatile uint32_t __attribute__((weak)) lvfix_hp1_need;
extern WEAK_FUNC(ret_0) int lvfix_bs_over(void);   /* lvfix: the intro screen is over */
extern WEAK_FUNC(ret_0) int lvfix_bs_hb_ready(void);   /* HB2 (lvfix): the intro would end now except for the HP1 hold */
extern volatile int __attribute__((weak)) lvfix_bs_end_req;   /* HB2 (lvfix): end the intro now (handled in lvfix rl_task) */
extern volatile int __attribute__((weak)) lvfix_hb2_quiet;   /* HB2Q (lvfix): no "Loading live view" cover for this boot restart only */
/* [0] restarts [1] ticks with need 1 [2] ticks with need 2 [3] refused (2 per preset) [4] ms of the last restart [5] of them under the intro */
volatile uint32_t crop_hb[6] = { 0 };
static void cm_hb_tick(void)
{
    static uint32_t ts = 0, tl = 0, n = 0; static int pi = -1;
    if (crop_preset_index != pi) { pi = crop_preset_index; n = 0; }   /* budget per preset */
    const uint32_t need = &lvfix_hp1_need ? lvfix_hp1_need : 0u, now = (uint32_t)get_ms_clock() | 1u;
    if (!need || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || !is_movie_mode() || !cm_rs720() || cm_ov_on || cm_play_ovr || cm_exit_ov) {
        ts = 0;
        return;
    }
    const int intro = !lvfix_bs_over();   /* lvfix holds the intro while the need lasts (bs_hp1hold) */
    crop_hb[need == 1u ? 1 : 2]++;
    if (!ts) ts = now;
    if (now - ts < (intro ? 300u : 1500u) || (tl && now - tl < 1500u)) return;
    if (intro && &lvfix_bs_end_req && !lvfix_bs_hb_ready()) return;   /* HB2: under the intro wait until only the HP1 hold keeps it (no restart mid-intro) */
    ts = 0;
    if (n >= 2u) { crop_hb[3]++; return; }
    n++; crop_hb[0]++; tl = now; crop_hb[4] = now;
    if (intro) crop_hb[5]++;
    const int hb2 = intro && &lvfix_bs_end_req;
    if (hb2) {   /* HB2: blank the display, let lvfix end the intro, then restart behind the blanked display - Canon turns
                  * the display off at the LV stop anyway, so this makes it one black transition intro -> HFR preview (was a blink mid-intro) */
        if (&lvfix_hb2_quiet) lvfix_hb2_quiet = 1;   /* HB2Q: no "Loading live view" cover for this boot restart (other LV entries keep it) */
        display_off(); lvfix_bs_end_req = 1;
        for (int i = 0; i < 20 && !lvfix_bs_over(); i++) msleep(50);
        cm_hb_nd = 0; }
    else cm_hb_nd = intro;   /* lvfix without HB2: under the intro without our display_off */
    cm_menu_applied = 1; cm_lv_apply(0); cm_hb_nd = 0;   /* = closing the ML menu by hand ("2x trash") */
    if (hb2 && &lvfix_hb2_quiet) lvfix_hb2_quiet = 0;   /* HB2Q: after display_on + settle (cm_lv_apply) the cover service is normal again */
}
extern int __attribute__((weak)) overlay_bl2(void);   /* lvfix: bit 1 = its overlay is up */
static void cm_cs_tick(void)   /* a choice for the other Canon size made with LV off (ML menu over PLAY, photo mode): once movie LV has run for 1.5 s */
{
    static uint32_t t = 0; const uint32_t now = (uint32_t)get_ms_clock() | 1u;
    /* the user set the size himself / the choice runs */
    if (cm_cs_pend && !cm_play_ovr && (cm_cs_pvm != cm_cs_vm() || (is_movie_mode() && cm_cs_need() < 0))) cm_cs_pend = 0;
    /* "Loading live view" is up: LV not composed yet, after photo mode also a full re-init to come */
    if (&overlay_bl2 && (overlay_bl2() & 2)) { t = 0; return; }
    if (!cm_cs_pend || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || !is_movie_mode() || cm_ov_on || cm_play_ovr || cm_exit_ov ||
        (&lvplay_busy && lvplay_busy())) {
        t = 0;
        return;
    }
    if (!t) t = now;
    if (now - t < 1500u) return;
    t = 0; cm_menu_applied = 0; cm_lv_apply(0);
}
static void cm_hp_rearm_tick(void)
{
    static int ok_t = 0, win_t = 0, win_n = 0;
    const int t = get_ms_clock();
    const int want = lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && is_movie_mode() && !cm_ov_on && !cm_play_ovr && !cm_p5_hold && !crop_zm
        && (CROP_PRESET_MENU == CROP_PRESET_CENTER_Z || CROP_PRESET_MENU == CROP_PRESET_33K) && lv_dispsize == 5
        && crop_x5_w_req && !crop_x5_w && &lvfix_ext && (lvfix_ext & 7u) && cm_x5h() && !(&lvplay_busy && lvplay_busy());
    if (!want) { ok_t = 0; return; }
    if (!ok_t) { ok_t = t ? t : 1; return; }
    if (t - ok_t < 2000) return;
    ok_t = 0;
    if (t - win_t > 60000) { win_t = t; win_n = 0; }
    if (win_n >= 3) return;
    win_n++; crop_hp_rearm++;
    cm_menu_applied = 0;
    cm_lv_apply(0);   /* cm_change_pending: cm_x5_pend (set != applied) => restart behind the blanked display + cm_x5_commit */
}

static unsigned int crop_rec_polling_cbr(unsigned int unused)
{
    /* Nothing during shutdown: no cm_sync / set_zoom / cm_lv_apply (a shutdown hang with Canon Auto power off in 3.5K was
     * observed); prop_request_change is forbidden during shutdown. lvfix_pwr_ev = power switch / card door / Auto power off
     * (lvfix), ml_shutdown_requested = SHUT_REQ. */
    if (power_off_started()) return CBR_RET_CONTINUE;
    cm_d3x3_menu_add();   /* once, RAM only */
    /* effective values (Crop mood takes precedence); nat read before, written after => 0 only once the choice is applied */
    {   const int nat = cm_ph_nat(); cm_sync(); crop_ph_nat = nat; }
    if (&lvfix_ph_hold && !is_movie_mode())
        lv_dirty =
            0; /* PH4: the power-on refresh (lv_dirty 1) is for an LV that starts in movie mode. After power-on in PHOTO mode it
                * stayed pending and ran at the 1st movie LV: 1x1 went to x5 by set_lv_zoom(5) without cm_x5_commit (read-out native, te2 of the set
                * => noise until the next LV restart [measured: crop_x5_w 0, te2 1643]); the other modes got a zoom bounce on top of the lvfix
                * re-init. The return from photo mode applies the choice itself: 1x1 by the x5 entry below (commit + te2 wait), the rest by the lvfix re-init */
    if (!dual_iso_is_enabled()) crop_diso_seen = 0;   /* after dual ISO is off: no Timer B adjustment / isoaverage block / "active" */
    if (patch_active == 3 && !crop_h1_cur && !up_busy) update_patch();   /* HEAD1 restored => temporary engio hook off */
    /* Dual ISO switched on/off in 3x3 / OFF (preset hooks never from polling) */
    if (!CROP_PRESET_MENU && patch_active != 1 && !up_busy && !crop_diso_hkerr && (int)get_ms_clock() - up_t > 1000 &&
        (crop_diso_hk() ? 1 : 0) != (patch_active == 2 ? 1 : 0))
        update_patch();
    if (lv && gui_menu_shown() && crop_zm) { crop_zm = 0; cm_sync(); }   /* ML menu opened from 5x/10x => after closing cm_lv_apply (set back) => full frame */
    if (gui_menu_shown()) cm_menu_was_shown = 1;
    else if (cm_menu_was_shown) {
        cm_menu_was_shown = 0;
        if (cm_idle_dirty && cm_ov_hdmi() && !cm_ov_on) {
            cm_idle_clear();
            cm_idle_dirty = 0;
        }
        if (cm_cs_req() >= 0 || (!is_movie_mode() && cm_cs_chg())) cm_cs_arm();
        cm_lv_apply(0);
    } /* clean the idle buffer after an in-menu overlay */
    else
        cm_cs_tick();
    if (!gui_menu_shown()) { cm_cs_conf = 0; cm_st_get(&cm_cs_key); }   /* the choice before the next menu */
    if (cm_confirm) { cm_confirm = 0; if (gui_menu_shown()) cm_lv_apply(1); }
    if (!lv) { cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169(); }   /* LV start uses the current ratio */
    if (!lv && crop_zm) { crop_zm = 0; cm_sync(); }   /* Canon MENU / PLAY => end of the zoom mode */
    if (!lv) cm_x5_commit();
    /* Full -> Centre in the menu on HDMI: committing Centre immediately in the open menu left cm_change_pending 0 at close
     * => NO LV restart => EEKO ran 28 s with the old canvas (gate 02E60A00) at x 150 (stuck preview top left, a second
     * one behind it) until a zoom re-initialized it (measured).
     * Commit immediately only a REJECTION by the output outside the menu (hot-plug: Canon OUTPUT_CHANGE reinits LV itself);
     * a user choice (Centre = request 0) and anything in the menu waits for the restart at menu close / quick menu
     * (cm_x5_pend => cm_lv_apply) as on the LCD. */
    if (lv && !RECORDING && !gui_menu_shown() && cm_x5_rej && crop_x5_w && &lvfix_ext && (lvfix_ext & 7u) && !cm_x5h())
        cm_x5_commit(); /* HDMI / AV connected while running in 1x1 (property / core event) => Centre right away
                         * (the Canon OUTPUT_CHANGE reinit is then coherent: lvfix te2 native, x5_act 0); bit 3 alone (te2 row)
                         * only at the next natural reinit. Only a REJECTION (the set is not allowed on this output => Centre):
                         * 2K Full -> 3.3K 16:9 on HDMI without an LV restart ran EEKO 70 s with the old canvas (gate 02640870,
                         * measured). Verified HDMI with an X5H set (cm_x5h) => the change waits for the restart at menu close
                         * (cm_x5_pend => cm_lv_apply) as on the LCD. */
    cm_hp_rearm_tick();   /* Centre only because of an unverified output => restore the set after verification */
    cm_hb_tick();         /* HB1: Canon 720p HFR after power-on => LV restart until the HP1 preview runs */
    if (cm_exit_ov && gui_menu_shown() && (int)get_ms_clock() - cm_exit_ov > 1000) cm_exit_ov = 0;   /* the menu did not close */
    if (!gui_menu_shown() && !cm_exit_ov) cm_menu_applied = 0;   /* menu closed (and the exit handled) */
    if (!lv || (!gui_menu_shown() && !RECORDING)) crop_lv_target = crop_preset_index;   /* after cm_lv_apply; do not switch lvfix during REC */
    if (!lv) cm_ram13_apply();   /* 1x3 Preview: with LV off only (in LV only an LV restart applies it - cm_change_pending) */
    cm_raw_find();    /* mlv_lite options are written on selection */
    /* belongs to the old Bitdepth menu (Crop mood OFF = native, bit depth 0 without resetting the user's choice) */
    if (cm_legacy && !cm_mode && crop_presets[crop_preset_cfg] == CROP_PRESET_OFF && bitdepth_cfg && !gui_menu_shown())
    {
        bitdepth_cfg = 0; cm_sync();
        prod_note(3000, "Movie tab bitdepth reset when crop rec OFF");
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
            cm_a1_off();   /* zoom x10 (zoomaid) => a1 off */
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
        prod_note(4000, "Crop mode x10 halfshutter focus aid active");
    }
    /* reset this notification once back in movie mode */
    if (is_movie_mode())
    {
        once1 = 1;
    }
    
    /* We don´t want this when in photo mode I assume */
    if (!is_movie_mode() || CROP_PRESET_MENU == CROP_PRESET_OFF) return 0;
    
    /* also check at startup (lv_dirty is file scope) */
    
    
    int menu_shown = gui_menu_shown();
    if (lv && menu_shown)
    {
        lv_dirty = 1;
        cm_lvd_menu = 1;
    }
    
    if (!lv || menu_shown || RECORDING_RAW)
    {
        /* outside LV: no need to do anything */
        /* don't change while browsing the menu, but shortly after closing it */
        /* don't change while recording raw, but after recording stops
         * (H.264 should tolerate this pretty well, except maybe 50D) */
        return CBR_RET_CONTINUE;
    }
    
    if (lv_dirty && cm_lvd_menu && cm_mode == 3 && !cm_play_ovr && !crop_zm && lv_dispsize == 5 && !cm_change_pending())
    {   /* after closing the ML menu in 1x1 without a change => no zoom bounce (a1 keeps running, instant return like 1x3); a change => cm_lv_apply (above) */
        lv_dirty = 0;
    }
    if (lv_dirty && cm_lvd_menu && cm_is_720p(crop_preset) && patch_active == 1 && lv_dispsize == 1 && !cm_change_pending())
    {   /* 720p preset unchanged after closing the ML menu => no zoom bounce: a bounce x1 -> x5 -> x1 in 3x3 50 raised the rate
         * 49.7 -> 57.5 fps (native 720p60 timers + preset 6804) => freeze (measured) */
        lv_dirty = 0;
    }
    if (lv_dirty && cm_lvd_menu && cm_nb13() && !cm_play_ovr && lv_dispsize == 1 && !cm_change_pending())
    {   /* 1x3 Full from RAM unchanged after closing the ML menu => no zoom bounce (as 1x1: the preview runs on) */
        lv_dirty = 0;
    }
    cm_lvd_menu = 0;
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
                cm_a1_off();   /* hold is already 1 since the menu; safety */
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
    if (crop_zm_req)
    {   /* magnifier in the full frame (lvfix blocked the key) => native Canon 5x (set 0): a1 stop, show the indicator, te2 native, bounce */
        const int to10 = (crop_zm_req == 2);   /* HZ1: half-shutter zoom (lvfix) => straight to native 10x */
        crop_zm_req = 0;
        if (lv && lv_dispsize == 5 && cm_mode == 3 && !cm_play_ovr && CM_P11.x5w && !RECORDING && !crop_zm)
        {
            cm_a1_off();
            crop_zm = 1; cm_sync();   /* req 0 + zi_apply (unpatch => "x5" visible) */
            /* the lvfix te2 tick (10x/s) rewrites the rows to native */
            for (int i = 0; i < 40 && &lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req));
                 i++)
                msleep(10);
            cm_x5_commit();
            info_led_on();
            gui_uilock(UILOCK_EVERYTHING);
            set_zoom(1);
            set_zoom(to10 ? 10 : 5);
            gui_uilock(UILOCK_NONE);
            info_led_off();
        }
        crop_zm_done = get_ms_clock();   /* lvfix ends the black 200 ms after completion (even when the request was refused) */
    }
    if (zi_go && (lv_dispsize != 10 || get_ms_clock() - zi_go_t > 1500)) zi_go = 0;   /* x5 reached (or timeout) => zi follows the zoom again */
    if (crop_zm_xreq)
    {   /* magnifier in 10x (key blocked by lvfix) => 10x -> 5x directly with the target set; an x1 phase shows a white stripe */
        const int from5 = (crop_zm_xreq == 2);   /* HZ5: half-shutter 5x released in native 5x => first native 10x, as the magnifier key there */
        crop_zm_xreq = 0;
        if (from5 && lv && crop_zm && lv_dispsize == 5 && cm_mode == 3 && !cm_play_ovr && !RECORDING)
        {
            info_led_on();
            gui_uilock(UILOCK_EVERYTHING);
            set_zoom(10);
            gui_uilock(UILOCK_NONE);
            info_led_off();
        }
        if (lv && crop_zm && lv_dispsize == 10 && cm_mode == 3 && !cm_play_ovr && !RECORDING)
        {
            int t0 = get_ms_clock();
            crop_zm = 0; zi_go = 1; zi_go_t = t0; cm_sync();   /* req = target set, zi patch => "x5" hidden already on entering x5 */
            cm_x5_commit();
            /* te2 rows of the target set before the x5 init */
            for (int i = 0; i < 40 && &lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req));
                 i++)
                msleep(10);
            info_led_on();
            gui_uilock(UILOCK_EVERYTHING);
            set_zoom(5);
            gui_uilock(UILOCK_NONE);
            info_led_off();
        }
        crop_zm_done = get_ms_clock();
    }
    crop_a1_hold = 0;   /* LV runs, menu closed, the post-menu zoom bounce (lv_dirty) done => lvfix may use a1 (after settling) */
    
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
          /* zoom toggle only in movie LV (photo LV: nothing, see the x5 entry below) */
          crop_preset == CROP_PRESET_3x3_1X_45p) && patch) && lv_dispsize == 1 && is_movie_mode())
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
    
    if (cm_p5_hold && (int)get_ms_clock() - cm_p5_hold_t > 10000) cm_p5_hold = 0;   /* safety timeout */
    /* is_movie_mode(): in photo mode cm_sync keeps the 1x1 preset (cm_fps_off is movie only) and the photo LV runs at x1 => without
     * this the block put the PHOTO LV into x5 with our set (cm_x5_commit, set_zoom, set_lv_zoom 5) => Err 70 right after switching to
     * photo mode from 1x1 3.3K [measured, battery pull]; upstream guards its LV-start x5 the same way ("not in photo mode"). */
    /* not between the selection and the player restart; only in running LV (after LV ends, e.g. Auto power off, no set_zoom) */
    if (lv && is_movie_mode() && (CROP_PRESET_MENU == CROP_PRESET_CENTER_Z || CROP_PRESET_MENU ==  CROP_PRESET_33K) && lv_dispsize == 1 && !cm_p5_hold)
    {
        /* output not verified yet (after power-on, before the 1st te2 row read in x1) => postpone the x5 entry with the set, max 3 s, then Centre */
        static int hp_t0 = 0;
        if (crop_x5_w_req && &lvfix_out_lcd && lvfix_out_lcd() < 0) {
            const int t = get_ms_clock();
            if (!hp_t0) hp_t0 = t ? t : 1;
            if (t - hp_t0 < 3000) { crop_hp_defer++; return CBR_RET_CONTINUE; }
        }
        hp_t0 = 0;
        if (crop_zm) { crop_zm = 0; cm_sync(); }   /* 10x -> x1 => end of the zoom mode (set back, indicator hidden) before returning to x5 */
        zi_apply(); cm_x5_commit();
        /* te2 rows of the target set before the x5 init */
        for (int i = 0; i < 40 && &lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req)); i++)
            msleep(10);
        info_led_on();
        gui_uilock(UILOCK_EVERYTHING);
        int old_zoom = lv_dispsize;
        set_zoom(lv_dispsize == 1 ? 5 : 1);
        set_zoom(old_zoom);
        gui_uilock(UILOCK_NONE);
        info_led_off();
        set_lv_zoom(5);
        crop_x5e_n++;   /* x5 entry completed (lvplay 1x1 target) */
    }
    return CBR_RET_CONTINUE;
}

/* With Crop mood the ML info bar shows the MODE name as in the menu (<= 15 chars, English), not the old preset names */
static void cm_info_name(char * b, int n)
{
    const int k = cm_ogc();
    if (k) { snprintf(b, n, "%s", cm_ogt[k].name); return; }   /* 5.8K 3:2 / 5.7K 1.53 */
    if (cm_mode == 3) { snprintf(b, n, "%s", CM_P11.name); return; }   /* 1x1: 3.3K 16:9 ... UHD 2.50 */
    if (cm_mode == 2) {   /* 3x3: like the main menu row, without "3x3" */
        const cm_fr_t * r = cm_fr_req();
        if (r->cp7 && !CM_T2FR) snprintf(b, n, "%dp %sfps", r->h, r->lbl);
        else if (r->a) snprintf(b, n, "1080p %sfps", r->lbl);
        else snprintf(b, n, "1080p %s", cm_33ar());
        return;
    }
    {   const int pi = cm_p13_idx();   /* 1x3: 5.7K 2.46 ... UHD 16:9 */
        if (pi >= 0) snprintf(b, n, "%s", cm_p13[pi].name); else snprintf(b, n, "%s %s", cm_p13[0].res, cm_arn[cm_ari()]); }
}
/* Display recording status in top info bar */
static LVINFO_UPDATE_FUNC(crop_info)
{
    LVINFO_BUFFER(16);
    
    if (cm_mode) { cm_info_name(buffer, sizeof(buffer)); return; }   /* Crop mood => mode name; OFF / old Presets => the original texts below */
    
    if (patch_active == 1)   /* state 2 = dual ISO hooks only (preset OFF) */
    {
        if (lv_dispsize > 1)
        {
            switch (crop_preset)
            {
                case CROP_PRESET_CENTER_Z:
                    snprintf(buffer, sizeof(buffer), "%s", crop_czw == 1 ? "UHD" : crop_czw == 2 ? "4K" : crop_czw == 3 ? "3K" : "3.5K");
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
        snprintf(buffer, sizeof(buffer), "3x3 %sfps", cm_fr_req()->lbl);   /* fps of the cm_frt row */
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
        {   const int g = cm_geo();   /* crops inside the 2.46 readout */
            if (g >= 4) snprintf(buffer, sizeof(buffer), "anamorph %s", g == 6 ? "UHD" : cm_arn[g]); }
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
    if (patch_active == 1)   /* state 2 (dual ISO only, preset OFF) must not change the RAW geometry (720p skip_top 20 => 28) */
    {
        /* not implemented yet */
        raw_capture_info.offset_x = raw_capture_info.offset_y   = SHRT_MIN;
        
        if (lv_dispsize > 1)
        {
            /* raw backend gets it right */
            /* top OB band x5 (60) reduced by the capture start offset; left/right as raw.c zoom */
            if (is_5D3 && crop_preset == CROP_PRESET_33K && crop_33k_top_ap > 0)
                raw_set_geometry(raw_info.width, raw_info.height, 146, 2, 60 - crop_33k_top_ap, 0);
            if (is_5D3 && crop_preset == CROP_PRESET_CENTER_Z && crop_czw && crop_x0_top_ap > 0)   /* same in X0 Full (X0 actual 146,60..W-2, measured) */
                raw_set_geometry(raw_info.width, raw_info.height, 146, 2, 60 - crop_x0_top_ap, 0);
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
            /* crop inside the 2.46 readout (calc_skip_offsets is inline in the hooks too => unchanged) */
            if (crop_preset == CROP_PRESET_1x3) cm_13cut(&skip_left, &skip_right, &skip_bottom);
            raw_set_geometry(raw_info.width, raw_info.height, skip_left, skip_right, skip_top, skip_bottom);
        }
    }
    
    return 0;
}

/* mlv_lite recording state through its CBR interface (mlv_rec_interface.h; the registration array is in the mlv_lite .bss
 * => the module init order does not matter) */
extern WEAK_FUNC(ret_0) uint32_t mlv_rec_register_cbr(uint32_t event, void (*cbr)(uint32_t, void *, void *), void *ctx);
#define DIS_EV_STOPPED   (1U << 3)   /* MLV_REC_EVENT_STOPPED */
#define DIS_EV_PREPARING (1U << 7)   /* MLV_REC_EVENT_PREPARING (before raw_update_params / black and before the 1st frame) */
static void crop_diso_rec_cbr(uint32_t event, void *ctx, void *hdr)
{
    if (event & DIS_EV_PREPARING) { crop_diso_prep_t = get_ms_clock(); crop_diso_prep = 1; }
    if (event & DIS_EV_STOPPED) crop_diso_prep = 0;
}
static unsigned int crop_rec_init()
{
    cm_sync();   /* effective values from the config BEFORE the hooks */
    /* output unverified at init => 0 (x5 set applied by polling once verified); a boot into 3.3K Full still gets the set at the 1st x5 init (lvfix te2 tick
     * prepares x5t_w from the request) */
    cm_x5_commit();
    crop_lv_target = crop_preset_index; crop_ram13_lv = cm_ram13();   /* LV target mode for lvfix (init: the LV start applies it) */
    cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169();   /* geometry the LV was started with (restart detection) */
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
        
        is_5D3 = 1;
        zi_apply();   /* the 1st cm_sync in init runs before is_5D3 is set => apply here so the zoom indicator is hidden right from a start in 1x1 */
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
                    printf("%d) %s%d.%03d: A=%d B=%d/%d (averaged)\n", i, FMT_FIXEDPOINT3(default_fps_1k[i]), default_timerA[i], default_timerB[i],
                        default_timerB[i] + 1);
                }
                else
                {
                    printf("%d) %s%d.%03d: A=%d B=%d (%s%d.%03d ?!?)\n", i, FMT_FIXEDPOINT3(default_fps_1k[i]), default_timerA[i], default_timerB[i],
                        FMT_FIXEDPOINT3(fps_i));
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
    
    menu_add("Movie", crop_rec_menu, COUNT(crop_rec_menu));   /* always registered (fills the core placeholders); visibility via cm_menu_vis */
    menu_add("Movie", shutter_range_menu, COUNT(shutter_range_menu));
    menu_add("Movie", bitdepth_menu, COUNT(bitdepth_menu));
    menu_add("Movie", ratios_menu, COUNT(ratios_menu));
    if (is_5D3) {
        cm_lists();
        menu_add("Movie", cm_menu, COUNT(cm_menu));
        cm_move_to_top();
        menu_add("Prefs", cm_prefs_menu, COUNT(cm_prefs_menu));
        menu_add("Display", cm_disp_menu, COUNT(cm_disp_menu));
    }
    cm_menu_vis();   /* visibility and the Resolution / Aspect ratio lists ready before the 1st draw */
    if (is_5D3) cm_ui_vis();   /* Crop presets style from the config */
    lvinfo_add_items (info_items, COUNT(info_items));
    /* dual ISO line fix: recording from PREPARING (without mlv_lite a ret_0 stub) */
    mlv_rec_register_cbr(DIS_EV_PREPARING | DIS_EV_STOPPED, crop_diso_rec_cbr, 0);
    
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
MODULE_CONFIG(crop_preset_cfg)
MODULE_CONFIG(shutter_range)
MODULE_CONFIG(bitdepth_cfg)
MODULE_CONFIG(ratios_cfg)
MODULE_CONFIG(cm_mode)
MODULE_CONFIG(cm_preset)
MODULE_CONFIG(cm_ar)
MODULE_CONFIG(cm_fps)
MODULE_CONFIG(cm_25p)   /* Frame rate 1x3 / 1x1: 0 = 23.976, 1 = 25 */
MODULE_CONFIG(cm_hfr)   /* 3x3 Frame rate */
MODULE_CONFIG(cm_hfr_x)   /* Frame rate of the other 3x3 family (3x3 / 3x3 HFR) */
MODULE_CONFIG(cm_ui)      /* Prefs > Movie menu: Crop mood / Crop presets */
MODULE_CONFIG(cm_lp1)     /* Crop presets: last preset of Anamorphic / 16:9 / 3:2 / HFR */
MODULE_CONFIG(cm_lp2)
MODULE_CONFIG(cm_lp3)
MODULE_CONFIG(cm_lp4)
MODULE_CONFIG(cm_legacy)   /* legacy menu Presets / Ratio / Bitdepth */
MODULE_CONFIG(cm_hdmi2)   /* HDMI preview */
MODULE_CONFIG(cm_bits)
MODULE_CONFIG(cm_p11)
MODULE_CONFIG(cm_p33)   /* 3x3 preset: 1080p 3:2 / 16:9 */
MODULE_CONFIG(cm_fr)   /* must be registered, otherwise Preview is not saved to the config */
MODULE_CONFIG(cm_35p)   /* 3.5K Preview */
MODULE_CONFIG(cm_2kp)   /* 2K Preview */
MODULE_CONFIG(cm_og)   /* 5.8K / 5.7K 1.53 selection bits */
MODULE_CONFIG(cm_ogfps)
MODULE_CONFIG(cm_ogp)
MODULE_CONFIG(cm_cs_our)   /* Canon size set by a Crop mood choice / the user's size before it */
MODULE_CONFIG(cm_cs_org)
MODULE_CONFIG(cm_prv13)   /* 1x3 Preview Full / Full LL */
MODULE_CONFIG(x3crop)
MODULE_CONFIG(set_25fps_cfg)
MODULE_CONFIG(framestop)
MODULE_CONFIG(frameburst)
MODULE_CONFIG(isoaverage)
MODULE_CONFIG(isoauto)
MODULE_CONFIG(isoclimb)
MODULE_CONFIG(zoomaid)
MODULE_CONFIG(crop_diso_lv)   /* Dual ISO: Clean preview 0 / Always dual 1 */
MODULE_CONFIG(crop_diso_3x3)   /* Expo > Dual ISO > 3x3 modes */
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
