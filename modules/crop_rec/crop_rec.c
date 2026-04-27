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
#include <zebra.h>
#include <imgconv.h>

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

/* v41: cross-module flag — when set, mlv_lite should NOT run its CBR_DISPLAY_FILTER
 * so our crop_rec YUV V-stretch handler can win. Referenced via weak extern in mlv_lite. */
int crop_rec_1x3_preview_takeover = 0;

/* v42: weak-callable function — always-fresh takeover check (no polling_cbr sync lag).
 * mlv_lite/mlv_rec call this directly on every raw_rec_should_preview() invocation. */
int crop_rec_1x3_active(void);
int crop_rec_1x3_active(void)
{
    return (crop_preset == CROP_PRESET_1x3 && lv) ? 1 : 0;
}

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
static uint32_t DISPLAY_WINDOW_FUNC     = 0;  /* CH0: LCD display-window writer (ROM1-confirmed) */
static uint32_t MEM_DISPLAY_WINDOW_FUNC = 0;
static uint32_t ENG_DRV_OUT             = 0;  /* EngDrvOut — single-register writer (Bilal-style hook) */
/* Bilal-style HIV Vertical buffer ptr load inside LVx5_StartPreproPath (FUN_00494248).
 * v22 pivot: target moved from LVx1_Ta10 (0xFF493378) to LVx5 (0xFF494888) because
 * dump 014 showed Canon only reinit pipeline in LVx5 mode (d=5), not LVx1 1x3 switch.
 * At 0xFF494888: ldr r1, [r4, #0x34] = load param_1[0xd] (HIV vertical buffer). Canon
 * then UNCONDITIONALLY calls func_0x010125f8(0x18, r1, cfg, 0x40000000) = EDMAC#24 setup.
 * Bilal EOSM analog: 0xFF500D04 (Change_HIV_V_Address hook).
 * v22 DIAGNOSTIC: capture r1 + r4 (param_1 struct ptr) + hit count, no modification. */
static uint32_t HIV_V_ADDR_HOOK         = 0;
static uint32_t MEM_HIV_V_ADDR_HOOK     = 0;
/* v127 (2026-04-27): display compositor cfg writer FUN_008d75a8 @ 0xFF8D75A8.
 * Píše C0F3B054/070/074/0DC + 16 sourozenců přes FUN_008d1040 (NE EngDrvOut),
 * proto naše engio/EngDrvOut hooky je nezachytí. Hook strategie: deep-copy
 * cfg_struct → ML buffer, mutate pole, R1 → buffer (původní struct nedotčen). */
static uint32_t COMPOSITOR_CFG_FUNC     = 0;
static uint32_t MEM_COMPOSITOR_CFG_FUNC = 0;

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
/* v110 (2026-04-25): diagnostika — zaznamená poslední cmos_new[1] hodnotu aplikovanou
 * v cmos_hook. Pomůže rozlišit zda 1x3 baseline (PACK12(7,14)=0x387) je aktivní. */
static volatile uint32_t cmos1_last_applied = 0;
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
    /* v110 (2026-04-25): user request — pro 1x3 NIKDY nepřepsat menu cmos1
     * (memory cmos_hi_yoffset: PACK12(7,14)=0x387 baseline = raw_ah 2340).
     * Menu cmos1_lo/hi override zachován jen pro non-1x3 preset experimenty. */
    if ((cmos1_lo || cmos1_hi) && crop_preset != CROP_PRESET_1x3)
    {
        cmos_new[1] = PACK12(cmos1_lo,cmos1_hi);
    }
    /* v110: zaznamenat poslední cmos[1] hodnotu pro diagnostiku */
    cmos1_last_applied = cmos_new[1];
    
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

extern volatile int v95_hits_11450;
extern volatile int v95_hits_11394;
extern volatile int v95_hits_06804;
extern volatile int v97_hits_08184;
extern volatile int v98_hits_0818c;
extern volatile int v101_hits_b0dc;
extern volatile int v101_hits_04908;
extern volatile int v101_hits_04910;
extern volatile int v104_hits_b070;
/* v112 (2026-04-26) passive scan kandidátů "missing piece" pro desqueeze trio.
 * Žádný override — jen counters + stream. Cíl: zjistit které z 5 kandidátů
 * fakticky procházejí engio batch dispatch v 1x3 LV preset.
 *   08038 = HIV H1st input height (Ghidra-doc'ed, NEjvyšší priorita)
 *   08578 = display crop/scale (orientation reg, untested batch status)
 *   3B028 = display crop/scale (3Bxxx range = úplně neznámý batch status)
 *   1114C = IPIPE display scale (11xxx range = pravděpodobně Thumb-only)
 *   08188 = HIV stride / H_SIZE (companion register k 08184) */
extern volatile int v112_hits_08038;
extern volatile int v112_hits_08578;
extern volatile int v112_hits_3B028;
extern volatile int v112_hits_1114C;
extern volatile int v112_hits_08188;
/* Bilal-Basic core trio + Preview Window — z deep-read Bilal crop_rec.c.
 * 38024 = Basic core scaler V (single-write hook, žádný big-batch konflikt)
 * 38070 = Preview Window (POZOR: nepsát direct MMIO bez ROM timing guidance)
 * 383D4 / 383DC = scaler regs companion */
extern volatile int v112_hits_38024;
extern volatile int v112_hits_38070;
extern volatile int v112_hits_383D4;
extern volatile int v112_hits_383DC;

static inline uint32_t reg_override_1x3(uint32_t reg, uint32_t old_val)
{
    /* v95/v97/v98/v101: count fired hits per reg — diagnostika dispatch flow */
    if (reg == 0xC0F11450) v95_hits_11450++;
    else if (reg == 0xC0F11394) v95_hits_11394++;
    else if (reg == 0xC0F06804) v95_hits_06804++;
    else if (reg == 0xC0F08184) v97_hits_08184++;
    else if (reg == 0xC0F0818C) v98_hits_0818c++;
    else if (reg == 0xC0F0B0DC) v101_hits_b0dc++;
    else if (reg == 0xC0F04908) v101_hits_04908++;
    else if (reg == 0xC0F04910) v101_hits_04910++;
    else if (reg == 0xC0F0B070) v104_hits_b070++;
    /* v112 passive counters — žádný case override v switch dole */
    else if (reg == 0xC0F08038) v112_hits_08038++;
    else if (reg == 0xC0F08578) v112_hits_08578++;
    else if (reg == 0xC0F3B028) v112_hits_3B028++;
    else if (reg == 0xC0F1114C) v112_hits_1114C++;
    else if (reg == 0xC0F08188) v112_hits_08188++;
    else if (reg == 0xC0F38024) v112_hits_38024++;
    else if (reg == 0xC0F38070) v112_hits_38070++;
    else if (reg == 0xC0F383D4) v112_hits_383D4++;
    else if (reg == 0xC0F383DC) v112_hits_383DC++;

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

        /* v61 (2026-04-22): IPIPE2 output height override.
         *
         * Diagnostic finding from cam_dump logs (FHD vs 1x3):
         *   FHD:  11394 = 0x04f9076f  (height 1273, width 1903)
         *   1x3:  11394 = 0x04f9076f  (UNCHANGED — this is the bug)
         *   RSZ_S1b/S2b upper halves in 1x3 already show 0x0922 = 2338
         *
         * Canon updates CMOS (06804 → 0x0962011B) and RSZ scalers (0x0922 input)
         * for portrait mode but leaves IPIPE output height at FHD 1273. Pipeline
         * mismatch: IPIPE downsamples tall CMOS to 1273 rows; RSZ tries to map
         * short IPIPE output across 2338-row scaler → narrow content strip on LV.
         *
         * Fix attempt: Rewrite 11394 to 0x0922076f (height 2338) so IPIPE passes
         * full-height image through. If hook fires during Canon re-init batches,
         * pipeline becomes consistent end-to-end at 2338 rows.
         *
         * Safe vs v59 spam: this goes through Canon's engio_write batch path, not
         * direct MMIO spam, so timing respects Canon's own pipeline state transitions. */
        case 0xC0F11394:
            return 0x0922076f;

        /* v113 (2026-04-26): HIV H1st input HEIGHT override.
         *
         * v112 passive scan evidence (B:/ML/LOGS/v112scan.log):
         *   hits_08038 = 3 (z 64 samplů) → reg JE v engio batch dispatch path
         *   shamem 64/64 stable: 08038 = 0x00000800 (height bits = 0!)
         *
         * Per crop_rec.c řádek 2333 Ghidra dokumentace:
         *   FUN_00290c80(reg_0xC0F08038, iVar5 + param_1[9] & 0x7fff);
         *   kde iVar5=0x800 a param_1[9]=raw readout height (mask 15-bit)
         * Canon FHD: 0x800 | 1317 = 0xD25
         * Canon portrait: 0x800 | 1274 = 0xCFA
         * Náš stav 1x3+LV: 0x800 | 0 = 0x800 → height NEzapsaná → HIV H1st thinks input=0
         *
         * Hypotéza ("missing piece"): když H1st vidí input height=0, IPIPE downsamples
         * pipeline default na FHD 1317 → V_SIZE 0x525 (squeezed). Override na full
         * frame height 0x922 (2338) by měl pipeline dimensions sjednotit a pustit
         * desqueeze.
         *
         * Risk mitigation: !RECORDING guard. Trio v94-v106 ukázal že override v 1x3
         * může způsobit Canon safety fallback na 1080p sensor mode (raw_ah 2340 → 1258).
         * Override jen mimo recording → raw rec dál na 2340. Test postup:
         *   1. LV preview 1x3 — visual check zda desqueeze
         *   2. Pokud ano, zkusit krátký rec → ověřit raw 2340 stable (override muted)
         *   3. Pokud raw stable → odstranit guard a otestovat override i během rec */
        case 0xC0F08038:
            return RECORDING ? old_val : 0x00000922;

        /* v122 (2026-04-26): Bilal koherentní CH0 H1st group (engio leg).
         * BACKED OUT 04210, 04214 single-reg. Záměrně PONECHÁNO 38024=0x09220207
         * (proven stable v117-v121; low half 0x207=HIV_H stable napříč FHD i 1x3
         * → 5D3 38024 low není raw width, je HIV-related; Bilal 650D formula
         * (RAW_H-0x11) by HIV_H rozbila). 383D4 neoverridujem — pro 5D3 chybí
         * Bilal entry a Ghidra ROM scan neposkytl 5D3-specific formuli.
         *
         * Bilal formula (z magiclantern_bilal/.../crop_rec.c:3836-3846)
         * applied to 9 well-defined H1st regs:
         *   38070 = ((Preview_V + 0x9)  << 16) | (Preview_H/4 + 5)
         *   38078 = ((Preview_H/4 + 6)  << 16) | 1
         *   3807C =  (Preview_H/4 + 5)  << 16
         *   38080 = ((Preview_V + 0x7)  << 16) | 2
         *   38084 =  (Preview_H/4 + 7)  << 16
         *   38094 =  (Preview_V + 0xa)  << 16
         *   380A0 =  (Preview_H/4 + 7)  << 16
         *   380A4 =  (Preview_H/4 + 7)  << 16
         *   383DC = ((Preview_V + 0x1c) << 16) | (Preview_H/4 + 0x48)
         *
         * 5D3+1x3 hodnoty: Preview_H=1928 (raw_aw 1932 - 4), Preview_V=2338 (=0x922
         * match s 38024 stable high; v122 použil 0x924/2340 → mismatch 2 řádky
         * mezi 38024 a ostatními regs → mixer image. v123 sjednocuje grupu).
         *
         * Dual-path: protože 38070 byl Thumb-only (v119), všechny H1st regs
         * paralelně overridujeme i v EngDrvOut_hook. !RECORDING guard ponechán. */
        case 0xC0F38024: return RECORDING ? old_val : 0x09220207;
        case 0xC0F38070: return RECORDING ? old_val : 0x092B01E7;
        case 0xC0F38078: return RECORDING ? old_val : 0x01E80001;
        case 0xC0F3807C: return RECORDING ? old_val : 0x01E70000;
        case 0xC0F38080: return RECORDING ? old_val : 0x09290002;
        case 0xC0F38084: return RECORDING ? old_val : 0x01E90000;
        case 0xC0F38094: return RECORDING ? old_val : 0x092C0000;
        case 0xC0F380A0: return RECORDING ? old_val : 0x01E90000;
        case 0xC0F380A4: return RECORDING ? old_val : 0x01E90000;
        case 0xC0F383DC: return RECORDING ? old_val : 0x093E022A;

        /* v126 (2026-04-27): C0F3B bank přidána. v125 log důkaz:
         *   DISP_W: 0B070=092807df 0B074=092207df 0B0DC=092207d7  ← naše override v C0F0B
         *   ALE        3B070=04ff07c7  3B054=04ff0777            ← Canon stock v C0F3B
         * → C0F3B je SEPARATE bank (ne mirror), display ji používá. Override musí být
         *   na C0F3B; C0F0B zachováno (harmless pokud reg neexistuje).
         * Bilal formula (Preview_V=0x922, Preview_H=0x788):
         *   B054/B05C = ((Preview_V+6)<<16) | (Preview_H+7)    = 0x0928078F
         *   B070      = ((Preview_V+6)<<16) | (Preview_H+0x57) = 0x092807DF
         *   B074      =  (Preview_V<<16)    | (Preview_H+0x57) = 0x092207DF
         *   B0DC      =  (Preview_V<<16)    | (Preview_H+0x4f) = 0x092207D7
         */
        case 0xC0F0B05C: return RECORDING ? old_val : 0x0928078F;
        case 0xC0F0B070: return RECORDING ? old_val : 0x092807DF;
        case 0xC0F0B074: return RECORDING ? old_val : 0x092207DF;
        case 0xC0F0B0DC: return RECORDING ? old_val : 0x092207D7;
        case 0xC0F3B054: return RECORDING ? old_val : 0x0928078F;
        case 0xC0F3B070: return RECORDING ? old_val : 0x092807DF;
        case 0xC0F3B074: return RECORDING ? old_val : 0x092207DF;
        case 0xC0F3B0DC: return RECORDING ? old_val : 0x092207D7;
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

/* Portrait vertical size for 5D3 1x3 mode.
 * GD=ON:  sensor in portrait timing (06804 high = 0x0962 = 2402) → pv = 2402-25 = 0x0949
 * GD=OFF: Canon switches sensor to FHD (06804 high = 0x0528); portrait data lives in
 *         HD buffer (1274 lines). Use 1A00C high word + 1 to get hd_h = 0x04fa = 1274.
 *
 * NOTE: 06804 can show 0x0962 even when GD=OFF (Canon may switch sensor timing mid-frame
 * after our geometry hooks fire). Use get_global_draw() as primary branch, not 06804. */

/* Returns 1 when Canon has portrait sensor timing active (06804 high word = 0x0962).
 * Used as a gate for 04908 redirect: portrait data is only valid in HD buffer when
 * the sensor is actually running portrait timing. During LV reinit or GD toggle,
 * 06804 may temporarily show 0x0528 (landscape) — skip redirect in that window. */
static inline int portrait_sensor_active(void)
{
    return (shamem_read(0xC0F06804) >> 16) == 0x0962;
}

static inline uint32_t portrait_lv_v(void)
{
    if (!get_global_draw()) {
        /* GD=OFF: portrait data lives in HD buffer regardless of 06804 value */
        uint32_t hd_v = (shamem_read(0xC0F1A00C) >> 16) + 1;
        if (hd_v > 100 && hd_v < 0x0800)
            return hd_v;                            /* = hd_h = 0x04fa = 1274 */
        return 0;
    }
    /* GD=ON: use native portrait sensor timing from 06804 */
    uint32_t raw_v = shamem_read(0xC0F06804) >> 16;
    if (raw_v >= 0x0800 && raw_v <= 0x1400)
        return raw_v - 25;                          /* = 0x0949 = 2377 */
    return 0;
}

/* EngDrvOut hook.
 *
 * v16x (2026-04-15): intercept H1st scaler INPUT stage. Ghidra decompile of
 * LVx1_StartPreproPath (FUN_00491720 @ 0xFF491720) confirms Canon writes:
 *
 *   FUN_00290c80(uRam00491be8, iVar5 + param_1[9] & 0x7fff);   // 0xC0F08038
 *
 * where iVar5 = 0x800 and param_1[9] = raw readout height. This is the single
 * EngDrvOut writer (FUN_00290C80 = 0xFF290C80), so patch_hook_function on
 * ENG_DRV_OUT catches it here.
 *
 * Canon reuses FHD table 0x95c000 for portrait, so param_1[9] = 1317 even in
 * portrait mode whose actual raw readout is 1274 lines. Override:
 *   FHD:      0xC0F08038 = 0x800 | 1317 = 0xD25
 *   portrait: 0xC0F08038 = 0x800 | 1274 = 0xCFA
 *
 * This is the *input* stage — before downsample. Prior v12/v13 HIV[0x184]
 * attempts targeted post-downsample output and had no effect.
 *
 * Old v10/v11/v12 38070 (CH0 V_output) substitution: removed — CH0 scaler
 * mismatch with HIV caused Canon LV re-init → EDMAC chain halt + pink ghost. */
/* Forward decls for v63 interceptor (defined below). */
extern volatile uint32_t crop_ovr_writes;
extern volatile uint32_t crop_ovr_pre;
extern volatile uint32_t crop_ovr_post;
/* v116: forward decls pro EngDrvOut path counters */
extern volatile int v116_edo_26810;
extern volatile int v116_edo_38024;
extern volatile int v116_edo_38070;
extern volatile int v116_edo_383D4;
extern volatile int v116_edo_383DC;

static void FAST EngDrvOut_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    /* v68 (2026-04-22): hook ponechán pro případné 11394 via EngDrvOut (v66 writes=0 —
     * Canon using FUN_008d1040 Thumb writer místo toho). Pokud Canon někdy přepne,
     * zachytíme to. Diagnostic countery přesunuty do polling_cbr. */
    if (crop_preset != CROP_PRESET_1x3) return;

    uint32_t reg = regs[0];
    if (reg == 0xC0F11394)
    {
        regs[1] = 0x0922076f;
    }
    else if (reg == 0xC0F1124C)
    {
        regs[1] = 0x0922077f;
    }
    /* v114 (2026-04-26): HIV H1st input height — second writer path.
     *
     * v113 evidence (B:/ML/LOGS/v112scan.log run #2):
     *   reg_override_1x3 hits_08038=3 (engio batch override fired and returned 0x922)
     *   shamem 64/64 stable: 08038 = 0x00000800 (zero-height STILL)
     *
     * Diagnosis: Canon's EngDrvOut writer path (FUN_00290C80 = 0xFF290C80) is the
     * DOMINANT writer of 08038 in 1x3 preset. Per Ghidra LVx1_StartPreproPath:
     *   FUN_00290c80(0xC0F08038, 0x800 + (param_1[9] & 0x7fff))
     * In 1x3 preset Canon's portrait param_1[9] = 0 (table reuse bug or different
     * field mapping) → writes 0x800. Override v engio batche je přepsán touto
     * single-reg cestou ihned po batchi.
     *
     * Fix: druhý override v EngDrvOut_hook → catch FUN_00290C80(0xC0F08038, *).
     * Společně s engio batch override (case v reg_override_1x3) zajistí, že
     * obě writer cesty zapisují 0x922 → shamem stable, MMIO konzistentní.
     *
     * !RECORDING guard zachován (jako v reg_override_1x3) pro raw 2340 safety. */
    else if (reg == 0xC0F08038)
    {
        if (!RECORDING) regs[1] = 0x00000922;
    }
    /* v122 (2026-04-26): Bilal koherentní CH0 H1st group (EngDrvOut leg).
     * Pár k engio leg v reg_override_1x3. 38024 ponechán na 0x09220207
     * (proven stable, low half = HIV_H 0x207). 383D4 neoverridujem (Ghidra
     * scan: 5D3 nemá Bilal entry; Canon FHD default 0x001D0020 jeví se OK).
     *
     * !RECORDING guard pro raw 2340 safety. */
    else if (reg == 0xC0F38024) { if (!RECORDING) regs[1] = 0x09220207; v116_edo_38024++; }
    else if (reg == 0xC0F38070) { if (!RECORDING) regs[1] = 0x092B01E7; v116_edo_38070++; }
    else if (reg == 0xC0F38078) { if (!RECORDING) regs[1] = 0x01E80001; }
    else if (reg == 0xC0F3807C) { if (!RECORDING) regs[1] = 0x01E70000; }
    else if (reg == 0xC0F38080) { if (!RECORDING) regs[1] = 0x09290002; }
    else if (reg == 0xC0F38084) { if (!RECORDING) regs[1] = 0x01E90000; }
    else if (reg == 0xC0F38094) { if (!RECORDING) regs[1] = 0x092C0000; }
    else if (reg == 0xC0F380A0) { if (!RECORDING) regs[1] = 0x01E90000; }
    else if (reg == 0xC0F380A4) { if (!RECORDING) regs[1] = 0x01E90000; }
    else if (reg == 0xC0F383DC) { if (!RECORDING) regs[1] = 0x093E022A; v116_edo_383DC++; }
    /* v126 display compositor — pár k engio leg, BOTH banks (C0F0B + C0F3B) */
    else if (reg == 0xC0F0B05C) { if (!RECORDING) regs[1] = 0x0928078F; }
    else if (reg == 0xC0F0B070) { if (!RECORDING) regs[1] = 0x092807DF; }
    else if (reg == 0xC0F0B074) { if (!RECORDING) regs[1] = 0x092207DF; }
    else if (reg == 0xC0F0B0DC) { if (!RECORDING) regs[1] = 0x092207D7; }
    else if (reg == 0xC0F3B054) { if (!RECORDING) regs[1] = 0x0928078F; }
    else if (reg == 0xC0F3B070) { if (!RECORDING) regs[1] = 0x092807DF; }
    else if (reg == 0xC0F3B074) { if (!RECORDING) regs[1] = 0x092207DF; }
    else if (reg == 0xC0F3B0DC) { if (!RECORDING) regs[1] = 0x092207D7; }
    else if (reg == 0xC0F383D4) v116_edo_383D4++;
    else if (reg == 0xC0F26810) v116_edo_26810++;
    /* v90 (2026-04-24): LV destination size override — test display-path letterbox.
     * v91 (2026-04-25) DISABLED: Hook fired (logy 002-011: 04214=0x06f0 vs
     * baseline 0x12c=300), value 0x06f0=1776 byla 4× větší než LCD render
     * height → top stretch, bottom freeze (overrun přes LCD framebuffer).
     * Mechanismus funguje, ale samotná hodnota destination height není
     * správná páka pro desqueeze. Návrat na clean baseline pro nový plán. */
    /* else if (reg == 0xC0F04214) { regs[1] = 0x012006f0; } */
}

static void FAST engio_write_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    /* v68: engio_write_hook pre-pass disabled. */

    /* v92/v93 (2026-04-25): READ-ONLY engio batch capture s filtrem.
     * v92 capturoval prvních 12 batches → 272 entries, ale 06804 (mode trigger)
     * a c0f04xxx (LV dest) se v nich neobjevily — engio_vidmode_ok nikdy
     * nesepne, override neactivuje. v93: filter na display/HIV/IPIPE banky
     * + extend cap na 40 batches (zachytí celou init sekvenci). */
    extern volatile int      v92_phase;
    extern volatile int      v92_batches;
    extern volatile int      v92_entries;
    extern uint32_t          v92_buf_r[];
    extern uint32_t          v92_buf_v[];
    if (v92_phase < 2 && crop_preset == CROP_PRESET_1x3 && lv)
    {
        if (v92_phase == 0) v92_phase = 1;
        v92_batches++;

        uint32_t *p = (uint32_t *) regs[0];
        int batch_n = 0;
        while (*p != 0xFFFFFFFF && batch_n < 200 && v92_entries < 800)
        {
            uint32_t r = *p;
            /* Filter: sensor/timer (06xxx), HIV (08xxx), display (0Bxxx),
             * IPIPE (11xxx), LV/EDMAC (04xxx), EDMAC24 (26xxx), CH0 (38xxx) */
            int keep = 0;
            uint32_t bank = r & 0xFFFFFF00;
            if ((r & 0xFFFFF000) == 0xC0F11000) keep = 1;          /* IPIPE all */
            else if ((r & 0xFFFFF000) == 0xC0F08000) keep = 1;     /* HIV all */
            else if ((r & 0xFFFFF000) == 0xC0F04000) keep = 1;     /* LV/EDMAC */
            else if ((r & 0xFFFFFF00) == 0xC0F0B000 ||
                     (r & 0xFFFFFF00) == 0xC0F0B100) keep = 1;     /* display */
            else if (r == 0xC0F06804 || r == 0xC0F0713C ||
                     r == 0xC0F06014 || r == 0xC0F06010 ||
                     r == 0xC0F06008 || r == 0xC0F0600C) keep = 1; /* mode triggers */
            else if ((r & 0xFFFFF000) == 0xC0F26000) keep = 1;     /* EDMAC24 */
            else if ((r & 0xFFFFF000) == 0xC0F38000) keep = 1;     /* CH0 */
            (void)bank;

            if (keep)
            {
                v92_buf_r[v92_entries] = r;
                v92_buf_v[v92_entries] = *(p + 1);
                v92_entries++;
            }
            batch_n++;
            p += 2;
        }

        if (v92_batches >= 40 || v92_entries >= 800)
        {
            v92_phase = 3;  /* phase 3 = ready-to-dump (polling_cbr writes file) */
        }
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
                : (old == 0x528011B || old == 0x2B6011B     /* 1080p or 720p */
                   || (crop_preset == CROP_PRESET_1x3 && old == 0x0962011B)); /* portrait anamorphic */
            }

        }
    }

    /* v96 (2026-04-25): vidmode_ok early gate fix.
     *
     * v95 evidence: hits_11450=0 hits_06804=4. reg_override_1x3 dispatch fired
     * pouze pro batch obsahující 06804, ale 11450 přichází v PŘEDCHOZÍM batchi
     * (v92batch.log: 11450 na ř.18, 06804 na ř.32+38). engio_vidmode_ok=0
     * v té chvíli → bail PŘED Smyčkou 2 → 11450 dispatch nikdy nefired.
     *
     * Fix: v 1x3 + LV je preset switch explicit user akce — vidmode je
     * portrait anamorphic. Gate přes 06804 detekci je redundant. Force ON. */
    if (crop_preset == CROP_PRESET_1x3 && lv)
    {
        engio_vidmode_ok = 1;
    }

    /* v9: no portrait display hacks. Canon handles 1x3 display natively.
     * Desqueeze done via 38070 in polling_cbr. */

    if (!is_supported_mode() || !engio_vidmode_ok)
    {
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

        /* v16: YUV stretch (11B8C/BCC) tested — registers accept writes but have
         * NO visual effect on 5D3 DIGIC5+. Confirmed in both portrait and landscape
         * dumps. These registers are likely unused on 5D3 display pipeline. */
    }
}

/* CH0 LCD display-window hook: intercepts Canon's CH0 init function (0xFF68DF68).
 * Active only in 1x3 portrait, GD=OFF.
 *
 * v15 (2026-04-12) — Ghidra-confirmed struct→register mapping. Override CH0
 * scaler input dimensions from FHD (1317×519) to portrait (1904×1274).
 *
 * Struct field → hardware register mapping (confirmed via Ghidra decompilation
 * of FUN_0068df68 / FUN_0068deb0 in 5D3.123 ROM1.BIN):
 *   s[0x28] | (s[0x2C]<<16) → C0F383D4 (scaler window start: H_start | V_start)
 *   s[0x38] | (s[0x3C]<<16) → C0F383DC (scaler window end:   H_end   | V_end)
 *   s[0x94] | (s[0x98]<<16) → C0F38070 (CH0 H-V dimensions)
 *   s[0xA4] | (s[0xA8]<<16) → C0F38078
 *   s[0xAC] | (s[0xB0]<<16) → C0F3807C
 *   s[0xB4] | (s[0xB8]<<16) → C0F38080
 *   s[0xE4] | (s[0xE8]<<16) → C0F38094
 *   s[0xEC] | (s[0xF0]<<16) → C0F380A0
 *
 * Canon sets 383DC=0x05250207 (FHD 1317×519) even in portrait mode.
 * Portrait HD buffer is 1904×1274. Override to fix display aspect ratio.
 *
 * v15c: 383DC V_end desqueeze with corrected ratio.
 *
 * Lessons learned:
 *   v15:  383DC H=1904 → pink noise (HIV_H=519 mismatch)
 *   v15a: 383DC V=439 (3×) → correct proportions but 70% freeze (too aggressive)
 *   v15b: 38024 V=439 → pink stripe, no aspect effect (wrong register)
 *
 * Correct desqueeze ratio from raw sensor data:
 *   FHD raw_ah=1290, Portrait raw_ah=2340, both → same 1274-line HD buffer
 *   Squish = 2340/1290 = 1.814×  (NOT 3×)
 *   V_end = 1317 / 1.814 = 726 (0x02D6)
 *
 * With V_end=726: active display ≈ 57%, freeze ≈ 43% bottom.
 * Frozen area shows stale frame data — acceptable for preview. */
/* v20-B ROLLED BACK 2026-04-19 07:10:
 * Hook na 0xFF57D698 (str r2, [r0, #0x184]) NEFIRED — Canon nevolá
 * FUN_0xFF57D620 během ML 1x3 force-override. WTRACE v test dump 009
 * ukázal POUZE 4908/4a08 writes, nic HIV. Hook byl installed but
 * Canon path execution never reaches the instruction. Next: option 3
 * (direct atomic EngDrvOuts batch write on 0x525→portrait). */

static void FAST display_window_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    /* v17a (2026-04-16): portrait LCD desqueeze via CH0 V_end crop.
     *
     * Canon's display_window function (FUN_0068df68) reads struct:
     *   s[0x38] | (s[0x3C]<<16) → C0F383DC (scaler window end: H_end | V_end)
     *
     * Canon sets V_end = 0x0525 (1317, FHD) for portrait too. The portrait
     * squeeze ratio is 2340/1290 = 1.814× (raw_ah portrait / raw_ah FHD).
     * Correct V_end = 1317 / 1.814 = 726 (0x02D6).
     *
     * This crops the scaler input to use fewer vertical lines → correct
     * aspect ratio on LCD. Bottom ~43% of LCD will show stale frame data
     * (not blanked by hardware). Acceptable for preview.
     *
     * History:
     *   v15a: V_end=439 (3× ratio, wrong) → correct proportions, 70% freeze
     *   v15c: V_end=726 (1.814×, correct) → 57% active, 43% stale bottom
     *   v16z: V_end=0x4FA (match HIV) → no visual effect (wrong approach)
     *
     * DON'T touch s[0x38] (H_end = 0x207) — width mismatch causes pink. */
    /* v17c RESULT: 38070.V=709 confirmed in log, but NO aspect change + pink line
     * at line 709 (mismatch with 38080.V=1285, 38094.V=1288).
     * 38070 is NOT part of the scaler ratio formula. */
}

static int patch_active    = 0;
static int ch0_hook_active = 0;

/* v127 compositor cfg hook state — non-static = exported pro cam_dump diag */
static int compositor_hook_active = 0;
volatile uint32_t compositor_module_sig = 0xC127BEEF;  /* v127c: deploy verifier */
volatile int      compositor_hook_hits     = 0;
volatile uint32_t compositor_hook_param1   = 0;
volatile uint32_t compositor_hook_p4_orig  = 0;
volatile uint32_t compositor_hook_p6_orig  = 0;
volatile uint32_t compositor_hook_p1e_orig = 0;
volatile uint32_t compositor_hook_p1f_orig = 0;
static uint32_t compositor_cfg_override[64];

static void FAST compositor_cfg_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    /* v127: hook FUN_008d75a8 @ 0xFF8D75A8 (display compositor configurator).
     * Píše C0F3B054/070/074/0DC + 16 sourozenců přes FUN_008d1040 (mimo
     * engio_write/EngDrvOut → naše dosavadní hooky to neviděly).
     *
     * cfg_struct → Bxxx mapping (z decompile FUN_008d75a8):
     *   p[4]    = source pro B054/B070/B074 low (stock 0x0778)
     *   p[6]    = source pro B054/B070/B074 high (stock 0x0500)
     *   p[1]    = určuje iVar7 (1→6, 0→8, jinak→4) pro B074 high diff
     *   p[1e]   = source pro B0DC low (stock 0x0778)
     *   p[1f]   = source pro B0DC high (stock 0x04FA)
     *   B054 = (p[4]-1) | (p[6]-1)<<16
     *   B070 = (p[4]+0x50-1) | (p[6]-1)<<16
     *   B074 = (p[4]+0x50-1) | (p[6]-iVar7-1)<<16
     *   B0DC = (p[1e]+0x47) | (p[1f]-1)<<16
     *
     * Bilal targets (Preview_H=0x788, Preview_V=0x922):
     *   p[4]=0x790, p[6]=0x929 → B054=0928078F, B070=092807DF, B074=092207DF (s p[1]=1)
     *   p[1e]=0x790, p[1f]=0x923 → B0DC=092207D7
     *
     * Strategy: deep-copy cfg → static ML buffer, mutate pole, regs[1]→buffer.
     * Subcalls FUN_008d77a0/7720/747c v původní funkci sdílí p2 → consistent override.
     * param_1 (regs[0]): 0=primary bank (override), 0x220=mirror bank (skip). */
    compositor_hook_hits++;
    compositor_hook_param1 = regs[0];

    if (regs[0] != 0) return;
    if (!crop_rec_1x3_active) return;
    if (RECORDING) return;

    uint32_t *src = (uint32_t*)regs[1];
    if (!src) return;

    /* snapshot diagnostic */
    compositor_hook_p4_orig  = src[4];
    compositor_hook_p6_orig  = src[6];
    compositor_hook_p1e_orig = src[0x1e];
    compositor_hook_p1f_orig = src[0x1f];

    for (int i = 0; i < 64; i++) compositor_cfg_override[i] = src[i];

    compositor_cfg_override[4]    = 0x0790;
    compositor_cfg_override[6]    = 0x0929;
    compositor_cfg_override[0x1e] = 0x0790;
    compositor_cfg_override[0x1f] = 0x0923;

    regs[1] = (uint32_t)compositor_cfg_override;
}

/* v22 (2026-04-19): HIV V-addr diagnostic hook state — pivot to LVx5_StartPreproPath.
 * v21 hook on LVx1_Ta10 (0xFF493378) deployed but dump 014 revealed Canon only reinit
 * pipeline in LVx5 zoom mode (d=5 → 08184/04910/26810 all changed). In LVx1 1x3 preset
 * Canon leaves pipeline frozen FHD. Bilal's EOSM trick works same way — only in
 * PathDriveMode->zoom==5. Pivot: 0xFF494888 inside FUN_00494248 (LVx5_StartPreproPath).
 * Test: enter LV → 1x3 preset → press ZOOM (half-shutter + magnify or Q menu) to LVx5
 * → hook fires → NotifyBox reports r1 (HIV V buffer addr), r4 (param_1 struct ptr). */
static int hiv_v_hook_active = 0;
static volatile int       hiv_v_hook_hits = 0;
static volatile uint32_t  hiv_v_hook_r1   = 0;
static volatile uint32_t  hiv_v_hook_r4   = 0;
static volatile uint32_t  hiv_v_hook_pc   = 0;
/* v25: dump all hook state to log file (no more NotifyBox transcription errors).
 * Atomic first-hit snapshot + min/max + ring buffer of first 32 hits. */
static volatile uint32_t  hiv_v_hook_struct[16] = {0};
static volatile int       hiv_v_hook_struct_captured = 0;
static volatile uint32_t  hiv_v_hook_first_r1  = 0;
static volatile uint32_t  hiv_v_hook_first_r4  = 0;
static volatile uint32_t  hiv_v_hook_r4_min    = 0xFFFFFFFF;
static volatile uint32_t  hiv_v_hook_r4_max    = 0;
static volatile uint32_t  hiv_v_hook_r1_min    = 0xFFFFFFFF;
static volatile uint32_t  hiv_v_hook_r1_max    = 0;
#define HIV_RING_N 32
static volatile uint32_t  hiv_v_hook_ring_r1[HIV_RING_N] = {0};
static volatile uint32_t  hiv_v_hook_ring_r4[HIV_RING_N] = {0};
static volatile int       hiv_v_hook_ring_idx = 0;

/* v27: override mechanism — replace regs[1] with our own allocated buffer.
 * Goal: verify Canon HIV hardware honors the redirected DMA dest address.
 * Readback: after override fires, check if buffer contains non-zero data (= HIV wrote).
 * Gate: HIV_OVERRIDE_ENABLE compile-time. Keep OFF unless testing.
 * v28 (2026-04-20): override DISABLED — v27b proved regs[1] override doesn't reach
 * HW (override_count=36 but readback all 0). Switch to diagnostic: dump Canon's
 * original buffer (first_r1=0x41C07930) and cfg_ptr target (*0x494960) to find
 * where HIV really reads buffer addr from. */
#define HIV_OVERRIDE_ENABLE   0
#define HIV_OVERRIDE_SIZE     (16 * 1024 * 1024)
#define HIV_CFG_PTR_SRC       0x494960    /* ROM literal loaded to r2 at 0x494884 */

/* v33: HIV V_SIZE active override via EngDrvOutLV from hook callback.
 * Canon writes HIV[0x184]=0x563 every LVx5 frame. Our post-hook write @25 Hz
 * wins the race (last write before bl 0x010125f8 EDMAC trigger).
 * Baseline 0x563=1379 rows; SMALL test: +80 rows → 0x5B3. Larger steps later. */
/* v36: DISABLED override. v22-v35 empirically confirmed LVx5 hook path is dead end:
 *  - Mechanism works (v33/v34/v35 polling + cam_dump confirm overrides dominate)
 *  - HIV[184] + EDMAC#24[26810] successfully set to target → pipeline transfers +N rows
 *  - BUT display path (CH0 scaler 38070, preview area 383DC, IPIPE 11450) is INDEPENDENT
 *  - 0x7E0 (+637 rows) → ZERO visual change on LCD → display scaler fixed-FHD
 *  - User confirmed 2026-04-20: LVx5 recording produces 3584×1320 (different sensor mode
 *    from LVx1 1x3 which is 1920×2234) → LVx5 path cannot help LVx1 portrait squeeze.
 * Override disabled, diagnostic hook retained for future reference. */
/* v107 → v109 (2026-04-25): DISABLED — empirické testy v108 prokázaly:
 *   - hiv_v_hook_hits=5, hiv_vsize_override_count=5 → hook fires OK v 1x3 LV preview
 *   - shamem(0xC0F26810) = 0x05250010 (Canon default) i po našem EngDrvOutLV(0x09220008)
 *   - EDMAC#24 ch 0x18 26810 je Canon Thumb-enforced (jako 11450/11394) → engio path no-op
 *   - Navíc RAW recording přepíše VŠECHNY naše override (06804/08184/B0DC) na Canon defaults
 *     (raw mode má samostatný sensor config; pipeline reset při rec start)
 * Zachováno disabled aby neaktivoval overhead per-frame EngDrvOutLV calls. */
#define HIV_VSIZE_OVERRIDE_ENABLE  0
#define HIV_VSIZE_OVERRIDE_VAL     0x922   /* documented value (no-op when ENABLE=0) */
/* modules use __mem_malloc (wrapped by fio_malloc/tmp_malloc macros). mlv_lite uses same symbol. */
extern void* __mem_malloc(size_t size, unsigned int flags, const char* file, unsigned int line);
extern void  __mem_free(void* buf);
/* v32: shadow memory read — DIGIC 5+ MMIO 0xC0FxxXXX is write-only or protected
 * readback. ML's ENGIO layer tracks all EngDrvOut writes and shamem_read returns
 * the last-written value. Direct MEM() returns 0x02000200 garbage. Cam_dump
 * proves shamem_read works correctly (pt0001_003_R.log HIV184=0x563). */
extern uint32_t shamem_read(uint32_t addr);

/* v58 diagnostic: override trace for scaler S2b input-height register.
 * FHD/1x3 pipeline regs were identical → squeeze not in mode flags.
 * But scaler input height = 1279 (FHD) in 1x3 too — sensor outputs 2234 rows,
 * scaler processes only top 1279. Override to 2338 → full content into LV. */
volatile uint32_t crop_ovr_pre = 0;
volatile uint32_t crop_ovr_post = 0;
volatile uint32_t crop_ovr_writes = 0;

/* v92 batch capture buffer. Engio_write_hook fills, polling_cbr dumps.
 * 800 × 8 B = 6.4 KB BSS — pod limitem (v75 přetekl na 675 KB). */
volatile int      v92_phase   = 0;   /* 0=idle, 1=capturing, 2=dumped, 3=ready-to-dump */
volatile int      v92_batches = 0;
volatile int      v92_entries = 0;
uint32_t          v92_buf_r[800];
uint32_t          v92_buf_v[800];

/* v94: streaming tracker pro 0xC0F11450 (IPIPE3 source).
 * Sampling 1×poll v 1x3+LV; po 64 samples polling_cbr dumpne timeline.
 * v103 (2026-04-25): rozšířeno na 4 regy per sample (08184/0818C/B070/B0DC) —
 * ground truth shamem chování pro HIV banku vs display Bxxx range. */
#define V94_N 64
volatile int      v94_phase   = 0;   /* 0=idle, 1=sampling, 2=dumped */
volatile int      v94_idx     = 0;
uint32_t          v94_t_ms[V94_N];
uint32_t          v94_val[V94_N];     /* legacy; v103 zachováno pro 08184 */
uint32_t          v94_val2[V94_N];    /* v103: 0818C */
uint32_t          v94_val3[V94_N];    /* v103: B070 */
uint32_t          v94_val4[V94_N];    /* v103: B0DC */
uint32_t          v94_val5[V94_N];    /* v108: 0xC0F26810 EDMAC#24 ch 0x18 Size B */
/* v112: 9 missing-piece kandidátů — shamem ground truth každý sample */
uint32_t          v112_val_08038[V94_N];
uint32_t          v112_val_08578[V94_N];
uint32_t          v112_val_3B028[V94_N];
uint32_t          v112_val_1114C[V94_N];
uint32_t          v112_val_08188[V94_N];
uint32_t          v112_val_38024[V94_N];
uint32_t          v112_val_38070[V94_N];
uint32_t          v112_val_383D4[V94_N];
uint32_t          v112_val_383DC[V94_N];

/* v95/v97/v98: counters per-reg pro reg_override_1x3 dispatch.
 * v96: hits_11450=1, stream 64/64 = 0x077f → fired ale Canon Thumb wins.
 * v97: hits_08184=3, stream 64/64 = 0x922 → PROPAGUJE (HIV banka má override autoritu),
 *      ale způsobil tearing (V_SIZE bez V_OFFSET → display overrun).
 * v98: backout 08184 override; diagnostika 0818C (V_OFFSET) propagation. */
volatile int      v95_hits_11450 = 0;
volatile int      v95_hits_11394 = 0;
volatile int      v95_hits_06804 = 0;
volatile int      v97_hits_08184 = 0;
volatile int      v98_hits_0818c = 0;
/* v101 (2026-04-25): passive counters pro display compositor + EDMAC kandidáty.
 * Cíl: zjistit zda B0DC (display HIV)/04908/04910 (EDMAC9 ctl) vůbec projdou
 * engio batch dispatch. Pokud ano → kandidáti pro trio override (V_SIZE+V_OFFSET+sync).
 * Pokud ne (jako 11394) → musí přes Thumb hook = neúčinné. */
volatile int      v101_hits_b0dc = 0;
volatile int      v101_hits_04908 = 0;
volatile int      v101_hits_04910 = 0;
/* v104 (2026-04-25): hit counter pro B070 sentinel override (0x0237002a → 0x0237002b). */
volatile int      v104_hits_b070 = 0;
/* v112 (2026-04-26): passive scan counters pro "missing piece" kandidáty.
 * Žádný override → bezpečné při raw recording. Pokud counter > 0 → reg prochází
 * engio batch dispatch a je kandidát na informed override v v113. */
volatile int      v112_hits_08038 = 0;
volatile int      v112_hits_08578 = 0;
volatile int      v112_hits_3B028 = 0;
volatile int      v112_hits_1114C = 0;
volatile int      v112_hits_08188 = 0;
/* Bilal-Basic core trio + Preview Window */
volatile int      v112_hits_38024 = 0;
volatile int      v112_hits_38070 = 0;
volatile int      v112_hits_383D4 = 0;
volatile int      v112_hits_383DC = 0;
/* v116 (2026-04-26): EngDrvOut path counters — discriminator EngDrvOut vs Thumb
 * pro registry co engio batch nezachytil (hits=0 v reg_override_1x3 dispatch).
 * Pokud EngDrvOut hits>0 → můžeme přidat override v EngDrvOut_hook (jako 08038).
 * Pokud =0 → reg jde Thumb path (FUN_008d1040), vyžaduje Thumb hook. */
volatile int      v116_edo_26810 = 0;
volatile int      v116_edo_38024 = 0;
volatile int      v116_edo_38070 = 0;
volatile int      v116_edo_383D4 = 0;
volatile int      v116_edo_383DC = 0;

/* v129 (2026-04-27): Cesta C — polling-based C0F3B compositor override.
 * Canon's compositor writer FUN_008d1040 (Thumb-2) bypasses both engio batch
 * (reg_override_1x3) and ENG_DRV_OUT writer (EngDrvOut_hook). patch_hook_function
 * ARM-only (viz feedback_patch_hook_arm_only) → Thumb hook nelze.
 * Strategie: re-write přes EngDrvOutLV každý polling tick (~20-50 Hz) →
 * outpace Canon's writer → display compositor source = our 1x3 values.
 * EngDrvOutLV NE direct MEM (viz feedback_pink_freeze).
 * Counter sleduje kolikrát jsme zapsali. */
volatile int      v129_c0f3b_writes = 0;

#ifndef MEM_DMA
#define MEM_DMA        1
#define MEM_TEMPORARY  2
#define MEM_SRM        4
#endif
/* 16 MB is under the 20 MB threshold where fio_malloc switches to SRM, but HIV DMA
 * benefits from uncacheable SRM-like memory. Use SRM | DMA explicitly (same as srm_malloc). */
#define hiv_alloc(len) __mem_malloc((len), MEM_SRM | MEM_DMA, __FILE__, __LINE__)
#define hiv_free(p)    __mem_free(p)
static void*              hiv_override_buf      = NULL;
static volatile int       hiv_override_count    = 0;
static volatile int       hiv_alloc_tried       = 0;
static volatile uint32_t  hiv_alloc_addr        = 0;
static volatile uint32_t  hiv_readback[8]       = {0};
/* v28: diagnostic dumps — Canon's original HIV V buffer + cfg_ptr target.
 * v28 result: *(0x494960) = 0x00120026 (CONSTANT bits, not pointer) → cfg_ptr is dead path.
 * v28 result: *(first_r1=0x41C07930) ALL ZERO → r1 is NOT HIV pixel destination.
 * v29: peek all 4 buffer-like addresses in struct@r4 ([c] horizontal, [d] vertical/r1,
 * [e] unknown, [f] EDMAC channel B). Find which one contains live pixel data.
 * v29 result: struct[c] HAS pixel data (~0x1FE-0x201 10-bit gray), struct[d] ZERO,
 *   struct[e] = 0x28F constants (metadata), struct[f] = EDMAC descriptor words.
 * v30: read HIV MMIO regs directly from callback to see live config at hit time.
 *   Cam_dump confirms LVx5+1x3: HIV[0x184]=0x563 (V_SIZE), HIV[0x188]=0x3A7 (H_SIZE). */
static volatile uint32_t  hiv_buf_c_peek[16] = {0};  /* struct[c]=0x41b67398 (horizontal) */
static volatile uint32_t  hiv_buf_d_peek[16] = {0};  /* struct[d]=0x41c07930 (r1/vertical) */
static volatile uint32_t  hiv_buf_e_peek[16] = {0};  /* struct[e]=0x41b31a30 (unknown) */
static volatile uint32_t  hiv_buf_f_peek[16] = {0};  /* struct[f]=0x41df8288 (EDMAC ch B) */
/* v30: HIV MMIO reg snapshots at first hit and latest hit. Read is side-effect-safe
 * from hook context (sync with ROM flow, not async polling). */
static volatile uint32_t  hiv_reg_180_first = 0;   /* HIV_ENB */
static volatile uint32_t  hiv_reg_184_first = 0;   /* HIV V_SIZE */
static volatile uint32_t  hiv_reg_188_first = 0;   /* HIV H_SIZE */
static volatile uint32_t  hiv_reg_194_first = 0;
static volatile uint32_t  hiv_reg_198_first = 0;
static volatile uint32_t  hiv_reg_1A0_first = 0;
static volatile uint32_t  hiv_reg_240_first = 0;   /* HIV commit */
static volatile uint32_t  hiv_reg_180_last = 0;
static volatile uint32_t  hiv_reg_184_last = 0;
static volatile uint32_t  hiv_reg_188_last = 0;
static volatile uint32_t  hiv_reg_194_last = 0;
static volatile uint32_t  hiv_reg_198_last = 0;
static volatile uint32_t  hiv_reg_1A0_last = 0;
static volatile uint32_t  hiv_reg_240_last = 0;
/* v31: HIV MMIO read from polling_cbr context (not hook callback). If hook returns
 * 0x02000200 but polling returns 0x563, hook context can't read MMIO (sync barrier
 * or prefetch issue). Also read extra addresses (08000, 0818C, 08194) for validation. */
static volatile uint32_t  hiv_reg_180_poll = 0;
static volatile uint32_t  hiv_reg_184_poll = 0;
static volatile uint32_t  hiv_reg_188_poll = 0;
static volatile uint32_t  hiv_reg_18C_poll = 0;
static volatile uint32_t  hiv_reg_194_poll = 0;
static volatile uint32_t  hiv_reg_198_poll = 0;
static volatile uint32_t  hiv_reg_1A0_poll = 0;
static volatile uint32_t  hiv_reg_240_poll = 0;
/* EDMAC MMIO 0xC0F04900 (ch 9 area) — cam_dump showed 04910=0x00be0200 in LVx5+1x3 */
static volatile uint32_t  edmac_4910_poll = 0;
static volatile uint32_t  edmac_4908_poll = 0;
/* v34: EDMAC#24 (ch 0x18) Size B — cam_dump v33 showed 26810=0x05630008 despite HIV[184]=0x5B3 */
static volatile uint32_t  edmac_26810_poll = 0;
static volatile uint32_t  edmac_26808_poll = 0;
/* v33: count of HIV V_SIZE override writes from hook callback */
static volatile int       hiv_vsize_override_count = 0;
/* strided peek of struct[c] to confirm geometry (LVx5 claims 3584×1320 per mlv_lite).
 * If buffer is 3584 cols × 2 bytes/col = 7168 B/row = word offset 0x700, peek at
 * offsets 0x000, 0x700, 0x1C00 (row 4), 0xE000 (row 32), 0x38700 (row 128). */
static volatile uint32_t  hiv_c_stride[5] = {0};

/* v82 (2026-04-23): READ-ONLY diagnostic — verify Thumb-engio shadow infrastructure.
 * ROM walk found FUN_008d1040 (Thumb engio writer) uses shadow at:
 *   shadow_addr = (mmio_addr & 0x7FFFF) + *(uint32_t*)0x01e80140
 * IF shadow exists & matches MMIO state → safe to override IPIPE regs (v83+).
 * IF shadow read crashes / gives garbage → need different strategy.
 * v82 NEPÍŠE NIC — jen čte a loguje. */
static volatile uint32_t  v82_thumb_shadow_base_ptr = 0;  /* raw value at 0x01e80140 */
static volatile uint32_t  v82_thumb_shadow_11394   = 0;  /* shadow read of IPIPE2 V-crop */
static volatile uint32_t  v82_thumb_shadow_113BC   = 0;  /* shadow read of IPIPE2 reg neighbor */
static volatile uint32_t  v82_thumb_shadow_11388   = 0;  /* shadow read of IPIPE2 reg neighbor */
static volatile uint32_t  v82_mmio_11394           = 0;  /* MMIO read of same — match check */
static volatile uint32_t  v82_mmio_113BC           = 0;
static volatile uint32_t  v82_mmio_11388           = 0;

static void FAST hiv_v_diag_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    /* DIAGNOSTIC ONLY: capture r1 (param_1[0xd] = HIV vertical buffer ptr),
     * r4 (param_1 struct pointer), pc. No register modification.
     * r4 lets us explore the PathDriveMode-like struct fields offline via memory dump. */
    hiv_v_hook_r1 = regs[1];
    hiv_v_hook_r4 = regs[4];
    hiv_v_hook_pc = pc;
    hiv_v_hook_hits++;

    /* track min/max across hits to see if Canon cycles buffers/structs */
    if (regs[1] < hiv_v_hook_r1_min) hiv_v_hook_r1_min = regs[1];
    if (regs[1] > hiv_v_hook_r1_max) hiv_v_hook_r1_max = regs[1];
    if (regs[4] < hiv_v_hook_r4_min) hiv_v_hook_r4_min = regs[4];
    if (regs[4] > hiv_v_hook_r4_max) hiv_v_hook_r4_max = regs[4];

    /* v25: ring buffer of first 32 hits to expose buffer-cycle pattern */
    if (hiv_v_hook_ring_idx < HIV_RING_N)
    {
        hiv_v_hook_ring_r1[hiv_v_hook_ring_idx] = regs[1];
        hiv_v_hook_ring_r4[hiv_v_hook_ring_idx] = regs[4];
        hiv_v_hook_ring_idx++;
    }

    /* atomic first-hit snapshot (r1/r4/struct captured together for consistency) */
    if (!hiv_v_hook_struct_captured && regs[4])
    {
        volatile uint32_t* p = (volatile uint32_t*)regs[4];
        int i;
        hiv_v_hook_first_r1 = regs[1];
        hiv_v_hook_first_r4 = regs[4];
        for (i = 0; i < 16; i++) hiv_v_hook_struct[i] = p[i];
        /* v32: use shamem_read for ENGIO MMIO (MEM direct returns 0x02000200 garbage) */
        hiv_reg_180_first = shamem_read(0xC0F08180);
        hiv_reg_184_first = shamem_read(0xC0F08184);
        hiv_reg_188_first = shamem_read(0xC0F08188);
        hiv_reg_194_first = shamem_read(0xC0F08194);
        hiv_reg_198_first = shamem_read(0xC0F08198);
        hiv_reg_1A0_first = shamem_read(0xC0F081A0);
        hiv_reg_240_first = shamem_read(0xC0F08240);
        hiv_v_hook_struct_captured = 1;
    }
    /* v32: also capture latest HIV MMIO values (every hit) to catch Canon rewrites */
    hiv_reg_180_last = shamem_read(0xC0F08180);
    hiv_reg_184_last = shamem_read(0xC0F08184);
    hiv_reg_188_last = shamem_read(0xC0F08188);
    hiv_reg_194_last = shamem_read(0xC0F08194);
    hiv_reg_198_last = shamem_read(0xC0F08198);
    hiv_reg_1A0_last = shamem_read(0xC0F081A0);
    hiv_reg_240_last = shamem_read(0xC0F08240);

#if HIV_OVERRIDE_ENABLE
    /* v27: override regs[1] with our buffer so Canon DMAs HIV output there */
    if (hiv_override_buf)
    {
        regs[1] = (uint32_t)hiv_override_buf;
        hiv_override_count++;
    }
#endif

#if HIV_VSIZE_OVERRIDE_ENABLE
    /* v34: hook now fires AFTER `bl 0x010125f8` (EDMAC#24 setup). Canon just wrote
     * 0xC0F26810 = 0x05630008 (EDMAC ch 0x18 Size B, V=0x563 pull from config struct).
     * We overwrite to (VAL<<16)|0x0008 so EDMAC transfers VAL rows, matching HIV[184].
     * Also refresh HIV[184] for consistency (idempotent vs reg_override_1x3 case).
     *
     * v107 (2026-04-25): Re-enabled pro 1x3 mode. Runtime guard zabraňuje aplikaci
     * v FHD/LVx5/jiných módech (LVx5 dead end memory v36). */
    if (crop_preset == CROP_PRESET_1x3 && lv)
    {
        EngDrvOutLV(0xC0F08184, HIV_VSIZE_OVERRIDE_VAL);
        EngDrvOutLV(0xC0F26810, (HIV_VSIZE_OVERRIDE_VAL << 16) | 0x0008);
        hiv_vsize_override_count++;
    }
#endif
}

static void update_patch()
{
    if (CROP_PRESET_MENU)
    {
        /* update preset */
        crop_preset = CROP_PRESET_MENU;

        /* install CMOS/ADTG/ENGIO hooks once */
        if (!patch_active)
        {
            patch_hook_function(CMOS_WRITE, MEM_CMOS_WRITE, &cmos_hook, "crop_rec: CMOS[1,2,6] parameters hook");
            patch_hook_function(ADTG_WRITE, MEM_ADTG_WRITE, &adtg_hook, "crop_rec: ADTG[8000,8806] parameters hook");
            if (ENGIO_WRITE)
            {
                patch_hook_function(ENGIO_WRITE, MEM_ENGIO_WRITE, engio_write_hook, "crop_rec: video timers hook");
            }
            if (is_5D3 && ENG_DRV_OUT)
            {
                patch_hook_function(ENG_DRV_OUT, MEM(ENG_DRV_OUT), EngDrvOut_hook, "crop_rec: portrait CH0 geometry");
            }
            patch_active = 1;
        }

        /* CH0 hook: install/uninstall independently based on current preset.
         * Checked every update_patch() call so preset switches mid-LV work correctly. */
        if (is_5D3 && DISPLAY_WINDOW_FUNC)
        {
            if (crop_preset == CROP_PRESET_1x3 && !ch0_hook_active &&
                MEM(DISPLAY_WINDOW_FUNC) == MEM_DISPLAY_WINDOW_FUNC)
            {
                patch_hook_function(DISPLAY_WINDOW_FUNC, MEM_DISPLAY_WINDOW_FUNC,
                    display_window_hook, "crop_rec: CH0 display ch0");
                ch0_hook_active = 1;
            }
            else if (crop_preset != CROP_PRESET_1x3 && ch0_hook_active)
            {
                unpatch_memory(DISPLAY_WINDOW_FUNC);
                ch0_hook_active = 0;
            }
        }

        /* v128 (2026-04-27): COMPOSITOR HOOK DISABLED — silent landmine.
         * patch_hook_function (src/patch.c:927) is ARM-only — reloc_instr uses
         * ARM-only LOAD_MASK=0x0C000000, REG_PC=15, generates ARM B_INSTR.
         * FUN_008d75a8 first instr is Thumb-2 wide (PUSH bytes 2D E9 F3 4F).
         * Install in v127c returned success but if Canon ever called the function,
         * the patched ARM B-branch would execute as garbage Thumb → crash.
         * v127c hits=0 (Canon doesn't call in 1x3) saved the camera by accident.
         * Removed install to eliminate the landmine. compositor_cfg_hook function
         * body kept as documentation of the cfg→Bxxx formulas. */
        (void)compositor_cfg_hook;  /* unused */
        (void)compositor_hook_active;
        (void)compositor_module_sig;

        /* v22 HIV V-addr diagnostic: install hook whenever ML preset active.
         * Hook fires when Canon calls FUN_00494248 (LVx5_StartPreproPath) —
         * i.e., when user zooms to LVx5 (confirmed via dump 014 pipeline reinit). */
        if (is_5D3 && HIV_V_ADDR_HOOK && !hiv_v_hook_active &&
            MEM(HIV_V_ADDR_HOOK) == MEM_HIV_V_ADDR_HOOK)
        {
            patch_hook_function(HIV_V_ADDR_HOOK, MEM_HIV_V_ADDR_HOOK,
                hiv_v_diag_hook, "crop_rec: HIV V+EDMAC24 override (0xFF494898 post-EDMAC LVx5)");
            hiv_v_hook_active = 1;
        }

#if HIV_OVERRIDE_ENABLE
        /* v27: allocate override buffer once when 1x3 preset becomes active.
         * Must be allocated BEFORE user zooms into LVx5 (hook can then use it). */
        if (is_5D3 && crop_preset == CROP_PRESET_1x3 && !hiv_alloc_tried)
        {
            hiv_override_buf = hiv_alloc(HIV_OVERRIDE_SIZE);
            if (hiv_override_buf)
            {
                /* zero buffer so we can detect Canon HIV DMA writes later */
                memset(hiv_override_buf, 0, HIV_OVERRIDE_SIZE);
                hiv_alloc_addr = (uint32_t)hiv_override_buf;
            }
            hiv_alloc_tried = 1;
        }
#endif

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
            if (is_5D3 && ENG_DRV_OUT)
            {
                unpatch_memory(ENG_DRV_OUT);
            }
            patch_active = 0;
            crop_preset = 0;
        }
        if (is_5D3 && DISPLAY_WINDOW_FUNC && ch0_hook_active)
        {
            unpatch_memory(DISPLAY_WINDOW_FUNC);
            ch0_hook_active = 0;
        }
        if (is_5D3 && HIV_V_ADDR_HOOK && hiv_v_hook_active)
        {
            unpatch_memory(HIV_V_ADDR_HOOK);
            hiv_v_hook_active = 0;
        }
        /* v128: compositor cfg hook never installed (ARM-only patch infra). */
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
    /* v42: keep variable in sync (bez !RECORDING_RAW — recording není teď priorita,
     * viz project_priority_desqueeze_first.md). Hlavní check dělá crop_rec_1x3_active(). */
    crop_rec_1x3_preview_takeover = (crop_preset == CROP_PRESET_1x3 && lv) ? 1 : 0;

    /* v68 (2026-04-22): isolated diagnostic counters for one-shot logic.
     *
     * v67 shown writes=0 → hook counter conflict OR condition never passed 100.
     * v68 reclaims crop_ovr_* for polling-only semantics:
     *   crop_ovr_pre    = polling_cbr total call count (sanity: CBR running?)
     *   crop_ovr_post   = current ipipe_poll_cnt snapshot (did gate reset?)
     *   crop_ovr_writes = one-shot fires (0 or 1 per 1x3 session)
     *
     * Expected post=0, pre>0 → crop_preset/lv condition never true
     * Expected post<100, pre>>post → condition passing only intermittently
     * Expected post>=100, writes=0 → impossible (logic bug)
     * Expected post>=100, writes=1 → fired, check IPIPE2 in dump */
    /* v69: one-shot direct MMIO REMOVED — způsobil freeze v pipeline kvůli
     * nekonzistenci (11394=2338 ale RSZ/HIV=FHD). Pipeline-level override
     * fundamentálně nejde bez Thumb hooku na FUN_008d1040. Pivot na LV postprocess. */
    crop_ovr_pre++;
    if (crop_preset == CROP_PRESET_1x3 && lv) crop_ovr_post++;

    /* v129 (2026-04-27): Cesta C polling C0F3B override DISABLED v v130.
     * Test (logy 002-010): override technicky drží (3B054=0928078f stable,
     * c0f3b_w=1130), ALE pink mixer trvá. Důvod: Bilal formula = 5D2 (LV buf
     * 2338×1928); 5D3 má LV buf 888×394 (portrait letterbox v landscape LCD,
     * 04210=018a06f0). Compositor source spec mismatch s aktuálním buffer →
     * čte garbage = pink mixer. Bilal hodnoty NELZE 1:1 přenést na 5D3 — jiný
     * model, jiné rozlišení. Backout pro clean baseline. */
    /*
    if (crop_preset == CROP_PRESET_1x3 && lv && !RECORDING)
    {
        EngDrvOutLV(0xC0F3B054, 0x0928078F);
        EngDrvOutLV(0xC0F3B070, 0x092807DF);
        EngDrvOutLV(0xC0F3B074, 0x092207DF);
        EngDrvOutLV(0xC0F3B0DC, 0x092207D7);
        v129_c0f3b_writes++;
    }
    */

    /* v103 (2026-04-25): multi-reg shamem ground-truth tracker.
     * v102 evidence: shamem_read(B0DC) 64/64 = 0x00000000 stable. Three options:
     *   (a) engio batch posledni writer → runtime opravdu 0 (display path nepouzit?)
     *   (b) Canon Thumb pise B0DC mimo shamem mirror → engio override no-op
     *   (c) shamem selektivne nemirroruje Bxxx
     * v103 ground truth: stream 4 regy soucasne (08184 control, 0818C control,
     * B070 jako referenci pro Bxxx mirror, B0DC). Pokud B070 vraci 0x04ff07c7
     * (memory hand-off hodnota) → shamem mirror funguje pro Bxxx → B0DC opravdu 0.
     * Pokud B070=0 taky → shamem selektivni; potreba direct MMIO read. */
    if (v94_phase < 2 && crop_preset == CROP_PRESET_1x3 && lv)
    {
        if (v94_phase == 0) v94_phase = 1;
        if (v94_idx < V94_N)
        {
            v94_t_ms[v94_idx] = get_ms_clock();
            v94_val[v94_idx]  = shamem_read(0xC0F08184);
            v94_val2[v94_idx] = shamem_read(0xC0F0818C);
            v94_val3[v94_idx] = shamem_read(0xC0F0B070);
            v94_val4[v94_idx] = shamem_read(0xC0F0B0DC);
            v94_val5[v94_idx] = shamem_read(0xC0F26810);
            /* v112 missing-piece kandidáti — HIV/IPIPE/display banks */
            v112_val_08038[v94_idx] = shamem_read(0xC0F08038);
            v112_val_08578[v94_idx] = shamem_read(0xC0F08578);
            v112_val_3B028[v94_idx] = shamem_read(0xC0F3B028);
            v112_val_1114C[v94_idx] = shamem_read(0xC0F1114C);
            v112_val_08188[v94_idx] = shamem_read(0xC0F08188);
            /* v112 Bilal-Basic core trio + Preview Window */
            v112_val_38024[v94_idx] = shamem_read(0xC0F38024);
            v112_val_38070[v94_idx] = shamem_read(0xC0F38070);
            v112_val_383D4[v94_idx] = shamem_read(0xC0F383D4);
            v112_val_383DC[v94_idx] = shamem_read(0xC0F383DC);
            v94_idx++;
        }
        else
        {
            FILE *vf = FIO_CreateFile("B:/ML/LOGS/v112scan.log");
            if (!vf) vf = FIO_CreateFile("A:/ML/LOGS/v112scan.log");
            if (vf)
            {
                char ln[224];
                int n;
                n = snprintf(ln, sizeof(ln),
                             "=== v112 passive scan: missing-piece kandidáti pro desqueeze ===\n");
                FIO_WriteFile(vf, ln, n);
                n = snprintf(ln, sizeof(ln),
                             "samples=%d hits_06804=%d hits_11394=%d hits_11450=%d hits_08184=%d\n",
                             V94_N, v95_hits_06804, v95_hits_11394, v95_hits_11450,
                             v97_hits_08184);
                FIO_WriteFile(vf, ln, n);
                n = snprintf(ln, sizeof(ln),
                             "hits_0818c=%d hits_b0dc=%d hits_b070=%d hits_04908=%d hits_04910=%d\n",
                             v98_hits_0818c, v101_hits_b0dc, v104_hits_b070,
                             v101_hits_04908, v101_hits_04910);
                FIO_WriteFile(vf, ln, n);
                n = snprintf(ln, sizeof(ln),
                             "v112 passive: hits_08038=%d hits_08578=%d hits_3B028=%d hits_1114C=%d hits_08188=%d\n",
                             v112_hits_08038, v112_hits_08578, v112_hits_3B028,
                             v112_hits_1114C, v112_hits_08188);
                FIO_WriteFile(vf, ln, n);
                n = snprintf(ln, sizeof(ln),
                             "v112 Bilal: hits_38024=%d hits_38070=%d hits_383D4=%d hits_383DC=%d\n",
                             v112_hits_38024, v112_hits_38070, v112_hits_383D4, v112_hits_383DC);
                FIO_WriteFile(vf, ln, n);
                n = snprintf(ln, sizeof(ln),
                             "v116 EngDrvOut: edo_26810=%d edo_38024=%d edo_38070=%d edo_383D4=%d edo_383DC=%d\n",
                             v116_edo_26810, v116_edo_38024, v116_edo_38070, v116_edo_383D4, v116_edo_383DC);
                FIO_WriteFile(vf, ln, n);
                n = snprintf(ln, sizeof(ln),
                             "hiv_v_hook_hits=%d  hiv_vsize_override_count=%d (HIV_VSIZE_OVERRIDE_VAL=0x%x)\n",
                             hiv_v_hook_hits, hiv_vsize_override_count,
                             HIV_VSIZE_OVERRIDE_VAL);
                FIO_WriteFile(vf, ln, n);
                n = snprintf(ln, sizeof(ln),
                             "cmos1_lo=%d cmos1_hi=%d cmos1_last_applied=0x%x (1x3 baseline = PACK12(7,14)=0x387)\n\n",
                             (int)cmos1_lo, (int)cmos1_hi, (unsigned)cmos1_last_applied);
                FIO_WriteFile(vf, ln, n);
                for (int i = 0; i < V94_N; i++)
                {
                    n = snprintf(ln, sizeof(ln),
                                 "t=%d ms  08184=%08x 0818c=%08x b070=%08x b0dc=%08x 26810=%08x\n",
                                 (int)v94_t_ms[i], (unsigned)v94_val[i],
                                 (unsigned)v94_val2[i], (unsigned)v94_val3[i],
                                 (unsigned)v94_val4[i], (unsigned)v94_val5[i]);
                    FIO_WriteFile(vf, ln, n);
                    n = snprintf(ln, sizeof(ln),
                                 "         08038=%08x 08578=%08x 3B028=%08x 1114C=%08x 08188=%08x\n",
                                 (unsigned)v112_val_08038[i], (unsigned)v112_val_08578[i],
                                 (unsigned)v112_val_3B028[i], (unsigned)v112_val_1114C[i],
                                 (unsigned)v112_val_08188[i]);
                    FIO_WriteFile(vf, ln, n);
                    n = snprintf(ln, sizeof(ln),
                                 "         38024=%08x 38070=%08x 383D4=%08x 383DC=%08x\n",
                                 (unsigned)v112_val_38024[i], (unsigned)v112_val_38070[i],
                                 (unsigned)v112_val_383D4[i], (unsigned)v112_val_383DC[i]);
                    FIO_WriteFile(vf, ln, n);
                }
                FIO_CloseFile(vf);
                NotifyBox(2000, "v112 scan OK");
            }
            v94_phase = 2;
        }
    }

    /* v92 (2026-04-25): dump engio batch capture když engio_write_hook nasignalizoval
     * (phase 3). File I/O zde safe — polling_cbr je pomalá, mimo Canon resource locks. */
    if (v92_phase == 3)
    {
        FILE *vf = FIO_CreateFile("B:/ML/LOGS/v92batch.log");
        if (!vf) vf = FIO_CreateFile("A:/ML/LOGS/v92batch.log");
        if (vf)
        {
            char ln[96];
            int n;
            n = snprintf(ln, sizeof(ln),
                         "=== v92 engio batch capture (preset=1x3, LV) ===\n");
            FIO_WriteFile(vf, ln, n);
            n = snprintf(ln, sizeof(ln),
                         "batches=%d entries=%d\n\n",
                         v92_batches, v92_entries);
            FIO_WriteFile(vf, ln, n);
            for (int i = 0; i < v92_entries; i++)
            {
                n = snprintf(ln, sizeof(ln), "%08x %08x\n",
                             v92_buf_r[i], v92_buf_v[i]);
                FIO_WriteFile(vf, ln, n);
            }
            FIO_CloseFile(vf);
            NotifyBox(2000, "v92 batch log: %d ent", v92_entries);
        }
        v92_phase = 2;  /* done */
    }

    /* v85 (2026-04-23): LV PIPELINE SWITCH TIMELINE CAPTURE.
     * User insight: po boot se na 2s ukáže FHD (normal), pak přepnutí do 1x3 → stretch.
     * IPIPE override (v82-v84) přepisuje JEDEN registr, ale Canon během switch mění
     * více registrů najednou. Potřebujeme zmapovat CELÝ set pro Bilal-style multi-override.
     *
     * Workflow (read-only, žádné writy):
     *   1) Pre-phase: crop_preset != 1x3 && lv → sample všech regs → keep latest snapshot
     *   2) Detect přechod !1x3 → 1x3 → freeze pre_snap, start transient log
     *   3) Next 30 polls: log každý změněný registr (delta vs previous poll)
     *   4) Post: snapshot final state, dump vše do v85switch.log
     *
     * User instrukce:
     *   Boot → LV bez presetu (FHD) → 2s → Q → preset=1x3 → 3s → NotifyBox s log path. */
    {
        #define V85_REG_N 30
        static const uint32_t v85_regs[V85_REG_N] = {
            0xC0F11344, 0xC0F11348, 0xC0F1134C, 0xC0F11350, 0xC0F11354,
            0xC0F11388, 0xC0F11394, 0xC0F113BC, 0xC0F11450, 0xC0F11454,
            0xC0F1154C,
            0xC0F08180, 0xC0F08184, 0xC0F08188, 0xC0F0818C, 0xC0F08194,
            0xC0F08198, 0xC0F081A0, 0xC0F08240,
            0xC0F04908, 0xC0F04910, 0xC0F26808, 0xC0F26810,
            0xC0F38070, 0xC0F38080, 0xC0F383DC, 0xC0F38434,
            0xC0F0B05C, 0xC0F0B070, 0xC0F0B074
        };
        static int      v85_state         = 0;  /* 0=pre-sampling, 1=post-transient, 2=done */
        static uint32_t v85_pre[V85_REG_N];
        static uint32_t v85_last[V85_REG_N];
        static uint32_t v85_post[V85_REG_N];
        static int      v85_pre_captured  = 0;
        static int      v85_trans_poll    = 0;
        static struct { unsigned short poll; unsigned short ridx; uint32_t oldv; uint32_t newv; } v85_ev[100];
        static int      v85_ev_n          = 0;

        if (v85_state < 2 && lv) {
            uint32_t snap[V85_REG_N];
            int i;
            for (i = 0; i < V85_REG_N; i++) {
                snap[i] = shamem_read(v85_regs[i]);
            }

            if (v85_state == 0) {
                if (crop_preset != CROP_PRESET_1x3) {
                    /* rolling baseline capture */
                    for (i = 0; i < V85_REG_N; i++) v85_pre[i] = snap[i];
                    v85_pre_captured = 1;
                } else if (v85_pre_captured) {
                    /* transition caught */
                    for (i = 0; i < V85_REG_N; i++) v85_last[i] = snap[i];
                    v85_state       = 1;
                    v85_trans_poll  = 1;
                    NotifyBox(1500, "v85 switch caught");
                } else {
                    /* booted directly in 1x3 — no baseline available */
                    v85_state = 2;
                    NotifyBox(3000, "v85 ABORT: preset=1x3 at entry, no baseline");
                }
            } else if (v85_state == 1) {
                for (i = 0; i < V85_REG_N; i++) {
                    if (snap[i] != v85_last[i]) {
                        if (v85_ev_n < 100) {
                            v85_ev[v85_ev_n].poll = v85_trans_poll;
                            v85_ev[v85_ev_n].ridx = i;
                            v85_ev[v85_ev_n].oldv = v85_last[i];
                            v85_ev[v85_ev_n].newv = snap[i];
                            v85_ev_n++;
                        }
                        v85_last[i] = snap[i];
                    }
                }
                v85_trans_poll++;
                if (v85_trans_poll >= 30) {
                    for (i = 0; i < V85_REG_N; i++) v85_post[i] = snap[i];

                    char path[64];
                    snprintf(path, sizeof(path), "B:/ML/LOGS/v85switch.log");
                    FILE *vf = FIO_CreateFile(path);
                    if (!vf) {
                        snprintf(path, sizeof(path), "A:/ML/LOGS/v85switch.log");
                        vf = FIO_CreateFile(path);
                    }
                    if (vf) {
                        char ln[160];
                        #define VL(fmt, ...) do { \
                            snprintf(ln, sizeof(ln), fmt "\n", ##__VA_ARGS__); \
                            FIO_WriteFile(vf, ln, strlen(ln)); \
                        } while(0)
                        VL("=== v85 LV pipeline switch timeline ===");
                        VL("transient polls=%d  events=%d  reg_count=%d",
                           v85_trans_poll, v85_ev_n, V85_REG_N);
                        VL("");
                        VL("=== pre-switch snapshot (preset != 1x3, LV) ===");
                        for (i = 0; i < V85_REG_N; i++) {
                            VL("  %08x = %08x", v85_regs[i], v85_pre[i]);
                        }
                        VL("");
                        VL("=== transient events (poll# since switch, reg, old -> new) ===");
                        for (i = 0; i < v85_ev_n; i++) {
                            VL("  poll+%u  %08x : %08x -> %08x",
                               v85_ev[i].poll, v85_regs[v85_ev[i].ridx],
                               v85_ev[i].oldv, v85_ev[i].newv);
                        }
                        VL("");
                        VL("=== post-switch stable (1x3 after %d polls) ===", v85_trans_poll);
                        for (i = 0; i < V85_REG_N; i++) {
                            VL("  %08x = %08x", v85_regs[i], v85_post[i]);
                        }
                        VL("");
                        VL("=== delta pre -> post (changed regs) ===");
                        int changed = 0;
                        for (i = 0; i < V85_REG_N; i++) {
                            if (v85_post[i] != v85_pre[i]) {
                                VL("  %08x : %08x -> %08x",
                                   v85_regs[i], v85_pre[i], v85_post[i]);
                                changed++;
                            }
                        }
                        VL("");
                        VL("changed_regs=%d of %d", changed, V85_REG_N);
                        VL("=== END v85 ===");
                        #undef VL
                        FIO_CloseFile(vf);
                        NotifyBox(3000, "v85 log: %s ev=%d", path, v85_ev_n);
                    } else {
                        NotifyBox(3000, "v85 log: FIO_CreateFile FAIL");
                    }
                    v85_state = 2;
                }
            }
        }
        #undef V85_REG_N
    }

    /* v82b (2026-04-23): Standalone Thumb-shadow probe — fires v LV1+1x3 (NEvyžaduje LVx5).
     * Po 50 polls v 1x3+lv state: read shadow + MMIO, dump do v82shadow.log, NotifyBox.
     * READ-ONLY, žádné writy. Logged jednou per session. */
    {
        static int v82_log_written = 0;
        static int v82_poll_cnt    = 0;
        if (!v82_log_written && crop_preset == CROP_PRESET_1x3 && lv) {
            v82_poll_cnt++;
            if (v82_poll_cnt >= 50) {
                v82_thumb_shadow_base_ptr = MEM(0x01E80140);
                if (v82_thumb_shadow_base_ptr) {
                    uint32_t sb = v82_thumb_shadow_base_ptr;
                    v82_thumb_shadow_11394 = MEM((0xC0F11394 & 0x7FFFF) + sb);
                    v82_thumb_shadow_113BC = MEM((0xC0F113BC & 0x7FFFF) + sb);
                    v82_thumb_shadow_11388 = MEM((0xC0F11388 & 0x7FFFF) + sb);
                }
                v82_mmio_11394 = shamem_read(0xC0F11394);
                v82_mmio_113BC = shamem_read(0xC0F113BC);
                v82_mmio_11388 = shamem_read(0xC0F11388);

                char path[64];
                snprintf(path, sizeof(path), "B:/ML/LOGS/v82shadow.log");
                FILE *vf = FIO_CreateFile(path);
                if (!vf) {
                    snprintf(path, sizeof(path), "A:/ML/LOGS/v82shadow.log");
                    vf = FIO_CreateFile(path);
                }
                if (vf) {
                    char ln[160];
                    #define VL(fmt, ...) do { \
                        snprintf(ln, sizeof(ln), fmt "\n", ##__VA_ARGS__); \
                        FIO_WriteFile(vf, ln, strlen(ln)); \
                    } while(0)
                    VL("=== v82 Thumb-engio shadow probe (LV1+1x3, READ-ONLY) ===");
                    VL("polls=%d  pre=%d  post=%d", v82_poll_cnt, crop_ovr_pre, crop_ovr_post);
                    VL("shadow_base_ptr @ 0x01E80140 = %08x", v82_thumb_shadow_base_ptr);
                    VL("");
                    VL("reg=0xC0F11394  MMIO=%08x  shadow=%08x  match=%d  shadow_addr=%08x",
                       v82_mmio_11394, v82_thumb_shadow_11394,
                       (v82_mmio_11394 == v82_thumb_shadow_11394),
                       (0xC0F11394 & 0x7FFFF) + v82_thumb_shadow_base_ptr);
                    VL("reg=0xC0F113BC  MMIO=%08x  shadow=%08x  match=%d  shadow_addr=%08x",
                       v82_mmio_113BC, v82_thumb_shadow_113BC,
                       (v82_mmio_113BC == v82_thumb_shadow_113BC),
                       (0xC0F113BC & 0x7FFFF) + v82_thumb_shadow_base_ptr);
                    VL("reg=0xC0F11388  MMIO=%08x  shadow=%08x  match=%d  shadow_addr=%08x",
                       v82_mmio_11388, v82_thumb_shadow_11388,
                       (v82_mmio_11388 == v82_thumb_shadow_11388),
                       (0xC0F11388 & 0x7FFFF) + v82_thumb_shadow_base_ptr);
                    VL("");
                    VL("ROM ref: FUN_008d1040 (Thumb engio writer):");
                    VL("  *((reg & 0x7FFFF) + *0x01E80140) = val");
                    VL("  *reg = val");
                    VL("Pokud match=1 pro vsechny: v83 muze override BOTH MMIO + shadow safely.");
                    VL("=== END v82 ===");
                    #undef VL
                    FIO_CloseFile(vf);
                    NotifyBox(3000, "v82 shadow log: %s", path);
                } else {
                    NotifyBox(3000, "v82 log: FIO_CreateFile FAIL");
                }
                v82_log_written = 1;
            }
        }
    }

    /* v83 (2026-04-23): DISABLED — one-shot write v polling_cbr. Log: hold=0 pro oba, Canon
     * přepisuje každý frame. Náhrada = v84 v vsync_cbr (continuous). Ponecháno v historii. */
    #if 0
    {
        static int      v83_phase      = 0;  /* 0=arming, 1=written waiting, 2=done */
        static int      v83_arm_cnt    = 0;
        static int      v83_post_cnt   = 0;
        static uint32_t v83_target     = ((uint32_t)0x05F9 << 16) | 0x076F;
        static uint32_t v83_pre_mmio   = 0;
        static uint32_t v83_pre_shadow = 0;
        static uint32_t v83_post_mmio_v   = 0;
        static uint32_t v83_post_shadow_v = 0;
        static uint32_t v83_used_sb    = 0;
        static int      v83_aborted    = 0;

        if (v83_phase < 2 && crop_preset == CROP_PRESET_1x3 && lv) {
            if (v83_phase == 0) {
                v83_arm_cnt++;
                if (v83_arm_cnt >= 50) {
                    uint32_t sb = MEM(0x01E80140);
                    if (sb) {
                        v83_used_sb    = sb;
                        v83_pre_mmio   = shamem_read(0xC0F11394);
                        v83_pre_shadow = MEM((0xC0F11394 & 0x7FFFF) + sb);
                        if (v83_pre_mmio == v83_pre_shadow) {
                            /* safe to override — write both sides atomically-ish */
                            MEM(0xC0F11394) = v83_target;
                            MEM((0xC0F11394 & 0x7FFFF) + sb) = v83_target;
                            v83_phase = 1;
                            NotifyBox(2000, "v83 override written");
                        } else {
                            v83_aborted = 1;
                            v83_phase   = 2;
                            NotifyBox(3000, "v83 ABORT: pre-shadow divergence");
                        }
                    }
                    /* pokud sb==0, retry příští poll (nezvýšit phase) */
                }
            } else if (v83_phase == 1) {
                v83_post_cnt++;
                if (v83_post_cnt >= 30) {
                    uint32_t sb = v83_used_sb;
                    v83_post_mmio_v   = shamem_read(0xC0F11394);
                    v83_post_shadow_v = sb ? MEM((0xC0F11394 & 0x7FFFF) + sb) : 0;

                    char path[64];
                    snprintf(path, sizeof(path), "B:/ML/LOGS/v83override.log");
                    FILE *vf = FIO_CreateFile(path);
                    if (!vf) {
                        snprintf(path, sizeof(path), "A:/ML/LOGS/v83override.log");
                        vf = FIO_CreateFile(path);
                    }
                    if (vf) {
                        char ln[160];
                        #define VL(fmt, ...) do { \
                            snprintf(ln, sizeof(ln), fmt "\n", ##__VA_ARGS__); \
                            FIO_WriteFile(vf, ln, strlen(ln)); \
                        } while(0)
                        VL("=== v83 IPIPE 11394 active override (LV1+1x3) ===");
                        VL("shadow_base=%08x", sb);
                        VL("pre_mmio=%08x  pre_shadow=%08x  match=%d",
                           v83_pre_mmio, v83_pre_shadow,
                           (v83_pre_mmio == v83_pre_shadow));
                        VL("target=%08x  V=0x%04x  H=0x%04x",
                           v83_target, v83_target >> 16, v83_target & 0xFFFF);
                        VL("post_mmio=%08x  post_shadow=%08x  shadow_addr=%08x",
                           v83_post_mmio_v, v83_post_shadow_v,
                           (0xC0F11394 & 0x7FFFF) + sb);
                        VL("hold_mmio=%d  hold_shadow=%d",
                           (v83_post_mmio_v   == v83_target),
                           (v83_post_shadow_v == v83_target));
                        VL("");
                        VL("Interpretace:");
                        VL("  hold_mmio=1 & hold_shadow=1 → override DRŽÍ, v84 = trvalý loop");
                        VL("  hold_mmio=0 & hold_shadow=0 → Canon přepsal (needed continuous)");
                        VL("  hold_mmio=1 & hold_shadow=0 → Thumb engio reloaded z elsewhere");
                        VL("=== END v83 ===");
                        #undef VL
                        FIO_CloseFile(vf);
                        NotifyBox(3000, "v83 log: %s", path);
                    } else {
                        NotifyBox(3000, "v83 log: FIO_CreateFile FAIL");
                    }
                    v83_phase = 2;
                }
            }
        }
        (void)v83_aborted;
    }
    #endif

    /* v81 (2026-04-22): V_offset REVERTED — user PNG analysis showed scaler DUPLICATES
     * middle section (not reveals bottom). IPIPE cropuje sensor 2402→1279 rows PŘED HD
     * bufferem, takže V_offset jen shifts window v top 53% obsahu (vidět ale duplikuje).
     * Bottom 45% scény není v HD buffer vůbec — je v LVSRC (0x04208=15617800, raw path). */

/* v25 HIV V-hook: dump all captured state to log file after ~2 s of hits.
     * One-shot write to ML/LOGS/hivhook.log, then short NotifyBox confirms save.
     * Avoids NotifyBox transcription errors. */
    {
        static int hiv_log_written = 0;
        static int hiv_wait_ticks = 0;

        if (!hiv_log_written && hiv_v_hook_ring_idx >= HIV_RING_N)
        {
            /* ring buffer full (collected 32 hits) — safe to dump */
            hiv_wait_ticks++;
            if (hiv_wait_ticks >= 2)  /* let latest regs[1]/regs[4] settle */
            {
                /* v27: sample override buffer at scattered offsets to check if
                 * Canon HIV HW wrote to it (non-zero data = success). */
                if (hiv_override_buf && hiv_override_count > 0)
                {
                    volatile uint32_t* b = (volatile uint32_t*)hiv_override_buf;
                    hiv_readback[0] = b[0];
                    hiv_readback[1] = b[0x400];
                    hiv_readback[2] = b[0x1000];
                    hiv_readback[3] = b[0x4000];
                    hiv_readback[4] = b[0x10000];
                    hiv_readback[5] = b[0x40000];
                    hiv_readback[6] = b[0x100000];
                    hiv_readback[7] = b[0x3FFFFE];
                }

                /* v29: peek all 4 buffer-like addresses in struct@r4 (via uncacheable
                 * alias). Ghidra labels: [c]=horizontal, [d]=vertical (hook target,
                 * zero in v28), [e]=unknown, [f]=EDMAC ch B. Non-zero = live data. */
                if (hiv_v_hook_struct_captured)
                {
                    int k;
                    #define PEEK_BUF(idx, dst) do { \
                        uint32_t a = hiv_v_hook_struct[idx]; \
                        if (a) { \
                            volatile uint32_t* p = (volatile uint32_t*)((a & ~0x40000000) | 0x40000000); \
                            for (k = 0; k < 16; k++) dst[k] = p[k]; \
                        } \
                    } while(0)
                    PEEK_BUF(0xc, hiv_buf_c_peek);
                    PEEK_BUF(0xd, hiv_buf_d_peek);
                    PEEK_BUF(0xe, hiv_buf_e_peek);
                    PEEK_BUF(0xf, hiv_buf_f_peek);
                    #undef PEEK_BUF

                    /* v30: strided peek of struct[c] to verify 3584-wide buffer layout.
                     * Offsets in 32-bit words: 0, 0x700 (row1@3584×2B), 0x1C00, 0xE000, 0x38700. */
                    uint32_t a = hiv_v_hook_struct[0xc];
                    if (a)
                    {
                        volatile uint32_t* p = (volatile uint32_t*)((a & ~0x40000000) | 0x40000000);
                        hiv_c_stride[0] = p[0];
                        hiv_c_stride[1] = p[0x700];
                        hiv_c_stride[2] = p[0x1C00];
                        hiv_c_stride[3] = p[0xE000];
                        hiv_c_stride[4] = p[0x38700];
                    }
                }

                /* v32: use shamem_read (cam_dump proved this works for HIV regs).
                 * Direct MEM() on 0xC0F08XXX returns 0x02000200 on DIGIC 5+. */
                hiv_reg_180_poll = shamem_read(0xC0F08180);
                hiv_reg_184_poll = shamem_read(0xC0F08184);
                hiv_reg_188_poll = shamem_read(0xC0F08188);
                hiv_reg_18C_poll = shamem_read(0xC0F0818C);
                hiv_reg_194_poll = shamem_read(0xC0F08194);
                hiv_reg_198_poll = shamem_read(0xC0F08198);
                hiv_reg_1A0_poll = shamem_read(0xC0F081A0);
                hiv_reg_240_poll = shamem_read(0xC0F08240);
                edmac_4910_poll = shamem_read(0xC0F04910);
                edmac_4908_poll = shamem_read(0xC0F04908);
                /* v34: EDMAC#24 (ch 0x18) — ground truth pro V geometry po naší override */
                edmac_26810_poll = shamem_read(0xC0F26810);
                edmac_26808_poll = shamem_read(0xC0F26808);

                /* v82: READ-ONLY Thumb-shadow probe.
                 * 1) Read pointer-to-pointer at 0x01e80140 → shadow base ptr.
                 * 2) For each IPIPE register set by FUN_008d5aae, compute shadow
                 *    addr = (reg & 0x7FFFF) + shadow_base, then dereference.
                 * 3) Compare with shamem_read of same MMIO. If shadow == MMIO at
                 *    each tick, infrastructure is healthy → v83 can write both.
                 * SAFETY: if shadow base is bogus, dereference may DataAbort.
                 * Wrap reads in MEM() (uncacheable) and check non-null first. */
                v82_thumb_shadow_base_ptr = MEM(0x01E80140);
                if (v82_thumb_shadow_base_ptr) {
                    uint32_t sb = v82_thumb_shadow_base_ptr;
                    v82_thumb_shadow_11394 = MEM((0xC0F11394 & 0x7FFFF) + sb);
                    v82_thumb_shadow_113BC = MEM((0xC0F113BC & 0x7FFFF) + sb);
                    v82_thumb_shadow_11388 = MEM((0xC0F11388 & 0x7FFFF) + sb);
                }
                v82_mmio_11394 = shamem_read(0xC0F11394);
                v82_mmio_113BC = shamem_read(0xC0F113BC);
                v82_mmio_11388 = shamem_read(0xC0F11388);

                char path[64];
                snprintf(path, sizeof(path), "B:/ML/LOGS/hivhook.log");
                FILE *f = FIO_CreateFile(path);
                if (!f) {
                    snprintf(path, sizeof(path), "A:/ML/LOGS/hivhook.log");
                    f = FIO_CreateFile(path);
                }
                if (f)
                {
                    char ln[160];
                    #define HL(fmt, ...) do { \
                        snprintf(ln, sizeof(ln), fmt "\n", ##__VA_ARGS__); \
                        FIO_WriteFile(f, ln, strlen(ln)); \
                    } while(0)

                    HL("=== HIV V-hook dump (crop_rec v60 — spam reverted, ghidra hunt pending) ===");
                    HL("hits=%d  hook_pc=%08x", hiv_v_hook_hits, hiv_v_hook_pc);
                    HL("first_r1=%08x  first_r4=%08x",
                       hiv_v_hook_first_r1, hiv_v_hook_first_r4);
                    HL("latest_r1=%08x  latest_r4=%08x",
                       hiv_v_hook_r1, hiv_v_hook_r4);
                    HL("r1_min=%08x  r1_max=%08x",
                       hiv_v_hook_r1_min, hiv_v_hook_r1_max);
                    HL("r4_min=%08x  r4_max=%08x",
                       hiv_v_hook_r4_min, hiv_v_hook_r4_max);
                    HL("-- v27 override state --");
                    HL("override_enable=%d  alloc_tried=%d  alloc_addr=%08x  size=%08x",
                       HIV_OVERRIDE_ENABLE, hiv_alloc_tried,
                       hiv_alloc_addr, HIV_OVERRIDE_SIZE);
                    HL("override_count=%d", hiv_override_count);
                    HL("-- readback @ override buffer (zero = HIV didn't write; nonzero = success) --");
                    HL("  [off     0]=%08x  [off   400]=%08x", hiv_readback[0], hiv_readback[1]);
                    HL("  [off  1000]=%08x  [off  4000]=%08x", hiv_readback[2], hiv_readback[3]);
                    HL("  [off 10000]=%08x  [off 40000]=%08x", hiv_readback[4], hiv_readback[5]);
                    HL("  [off100000]=%08x  [off 3FFFFE]=%08x", hiv_readback[6], hiv_readback[7]);
                    HL("-- struct @ first_r4 (param_1[0..15]) --");
                    int i;
                    for (i = 0; i < 16; i += 4) {
                        HL("  [%x]=%08x [%x]=%08x [%x]=%08x [%x]=%08x",
                           i,   hiv_v_hook_struct[i],
                           i+1, hiv_v_hook_struct[i+1],
                           i+2, hiv_v_hook_struct[i+2],
                           i+3, hiv_v_hook_struct[i+3]);
                    }
                    HL("-- v29: peek 4 struct buffers (non-zero = live HIV pixel data) --");
                    #define DUMP_BUF(label, idx, arr) do { \
                        HL("  [%s] struct[%x]=%08x", label, idx, hiv_v_hook_struct[idx]); \
                        for (i = 0; i < 16; i += 4) { \
                            HL("    [%x]=%08x [%x]=%08x [%x]=%08x [%x]=%08x", \
                               i,   arr[i],   i+1, arr[i+1], \
                               i+2, arr[i+2], i+3, arr[i+3]); \
                        } \
                    } while(0)
                    DUMP_BUF("c-horizontal", 0xc, hiv_buf_c_peek);
                    DUMP_BUF("d-vertical",   0xd, hiv_buf_d_peek);
                    DUMP_BUF("e-unknown",    0xe, hiv_buf_e_peek);
                    DUMP_BUF("f-EDMAC_chB",  0xf, hiv_buf_f_peek);
                    #undef DUMP_BUF
                    HL("-- v30: HIV MMIO @ hook time (FIRST hit) --");
                    HL("  [180 ENB]=%08x [184 V_SIZE]=%08x [188 H_SIZE]=%08x",
                       hiv_reg_180_first, hiv_reg_184_first, hiv_reg_188_first);
                    HL("  [194]    =%08x [198]       =%08x [1A0]      =%08x [240 CMT]=%08x",
                       hiv_reg_194_first, hiv_reg_198_first, hiv_reg_1A0_first, hiv_reg_240_first);
                    HL("-- v30: HIV MMIO @ LAST hit (hit %d) --", hiv_v_hook_hits);
                    HL("  [180 ENB]=%08x [184 V_SIZE]=%08x [188 H_SIZE]=%08x",
                       hiv_reg_180_last, hiv_reg_184_last, hiv_reg_188_last);
                    HL("  [194]    =%08x [198]       =%08x [1A0]      =%08x [240 CMT]=%08x",
                       hiv_reg_194_last, hiv_reg_198_last, hiv_reg_1A0_last, hiv_reg_240_last);
                    HL("-- v30: strided peek struct[c] (confirms 3584×2B row stride) --");
                    HL("  [row0  w0]=%08x  [row1  w0]=%08x  [row4  w0]=%08x",
                       hiv_c_stride[0], hiv_c_stride[1], hiv_c_stride[2]);
                    HL("  [row32 w0]=%08x  [row128 w0]=%08x",
                       hiv_c_stride[3], hiv_c_stride[4]);
                    HL("-- v34: HIV V_SIZE + EDMAC#24 Size override state --");
                    HL("  vsize_override_enable=%d  target=0x%04x  fired=%d",
                       HIV_VSIZE_OVERRIDE_ENABLE, HIV_VSIZE_OVERRIDE_VAL, hiv_vsize_override_count);
                    HL("  hook moved 0xFF49488C -> 0xFF494898 (POST-EDMAC setup call)");
                    HL("  callback writes BOTH: HIV[184]=0x%04x AND EDMAC#24[26810]=0x%04x0008",
                       HIV_VSIZE_OVERRIDE_VAL, HIV_VSIZE_OVERRIDE_VAL);
                    HL("  (if polling shows both = target, override dominated Canon writes)");
                    HL("-- v31: HIV MMIO from POLLING context (stable LVx5 state) --");
                    HL("  [180 ENB]=%08x [184 V_SIZE]=%08x [188 H_SIZE]=%08x [18C]=%08x",
                       hiv_reg_180_poll, hiv_reg_184_poll, hiv_reg_188_poll, hiv_reg_18C_poll);
                    HL("  [194]    =%08x [198]       =%08x [1A0]      =%08x [240 CMT]=%08x",
                       hiv_reg_194_poll, hiv_reg_198_poll, hiv_reg_1A0_poll, hiv_reg_240_poll);
                    HL("  EDMAC9 [04910]=%08x  [04908]=%08x", edmac_4910_poll, edmac_4908_poll);
                    HL("  EDMAC24[26810]=%08x  [26808]=%08x  <- v34 ground truth", edmac_26810_poll, edmac_26808_poll);
                    HL("  (cam_dump v33 LVx5+1x3: 26810=0x05630008 for V=0x563;  target 0x%04x0008)", HIV_VSIZE_OVERRIDE_VAL);
                    HL("-- v82: Thumb-engio shadow probe (READ-ONLY, no writes) --");
                    HL("  shadow_base_ptr @ 0x01E80140 = %08x", v82_thumb_shadow_base_ptr);
                    HL("  IPIPE2 reg=0xC0F11394  MMIO=%08x  shadow=%08x  match=%d",
                       v82_mmio_11394, v82_thumb_shadow_11394,
                       (v82_mmio_11394 == v82_thumb_shadow_11394));
                    HL("  IPIPE2 reg=0xC0F113BC  MMIO=%08x  shadow=%08x  match=%d",
                       v82_mmio_113BC, v82_thumb_shadow_113BC,
                       (v82_mmio_113BC == v82_thumb_shadow_113BC));
                    HL("  IPIPE2 reg=0xC0F11388  MMIO=%08x  shadow=%08x  match=%d",
                       v82_mmio_11388, v82_thumb_shadow_11388,
                       (v82_mmio_11388 == v82_thumb_shadow_11388));
                    HL("  (if all match=1: v83 lze override BOTH MMIO + (reg&0x7FFFF)+shadow_base)");
                    HL("-- ring buffer (first %d hits, r1/r4 per frame) --", HIV_RING_N);
                    for (i = 0; i < HIV_RING_N; i++) {
                        HL("  hit[%02d]: r1=%08x  r4=%08x",
                           i, hiv_v_hook_ring_r1[i], hiv_v_hook_ring_r4[i]);
                    }
                    HL("=== END ===");
                    FIO_CloseFile(f);
                    NotifyBox(4000, "HIV log: %s", path);
                } else {
                    NotifyBox(4000, "HIV log: FIO_CreateFile FAIL");
                }
                hiv_log_written = 1;
            }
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

    /* v19-exp2 ROLLED BACK 2026-04-19 06:55:
     * force-call LVx1_SetPreproPath @0xFF491470 → BLACKOUT CRASH na entry
     * do 1x3 (confirmed 2× by user). ResLock konflikt — Canon už drží
     * Prepro/Ltkids resources během LV, naše call = NG path → unlock
     * aktivního streamu → kompletní stream break → reset bateriou.
     * Next: option B (Bilal patch_hook_function on HIV_Vertical_Address). */

    /* v16p: 383DC scaler + HIV H1st INPUT V register (0xC0F08038).
     *
     * v16k–o ABANDONED. HIV[0x184]/0x188 and CH0_CFG 38024 all reach
     * shadow but have zero effect on DMA sizing. Root cause finally found
     * via Ghidra decompile of LVx1_StartPreproPath (FUN_00491720 @ 0x491720):
     *
     *   FUN_00290c80(uRam00491be8, iVar5 + param_1[9] & 0x7fff);
     *
     * Literal pool @ 0x491be8 = 0xC0F08038 (the REAL H1st V input register).
     * Literal pool @ 0x491bec = 0xC0F08030 (H1st H input register).
     * iVar5 = 0x800 (normal) or 0x400 (when H > 0x1fff).
     *
     * So Canon writes 0xC0F08038 = 0x800 | V_count (raw, no value-1 encoding).
     * In FHD: 0x800 | 1317 = 0xD25. In portrait: we want 0x800 | 1274 = 0xCFA.
     * This is the H1st scaler *input* stage — before our old HIV[0x184]
     * (which was the *output* stage) — which is why all prior writes were
     * ineffective. We were tweaking post-downsample dims, not pre.
     *
     * H register (0xC0F08030) value is raw 1904 = 0x770, same in both modes,
     * so no override needed there.
     * Flags (0xC0F08024) = 0x1008, same in both modes. Skip. */
    /* v16w RESULT: 0xC0F04210=0x015006f0 override holds, Canon even
     * recomputed 04218 pitch and 0421C addr offset — but NO visual
     * effect on LCD. That shadow register is not on the LCD display
     * path. Dead end. Need to hook HIV pipeline directly (LVx1_StartPreproPath).
     *
     * v16x (2026-04-15): HIV pipeline hook implemented in EngDrvOut_hook.
     * See that function for 0xC0F08038 = 0xD25→0xCFA override. polling_cbr
     * stays clean — the substitution happens at write-time via the ML hook,
     * not post-write polling.
     *
     * v17b RESULT: H_end crop (383DC H=419, centered) → pink noise top, freeze bottom.
     * Confirms: ANY H change in 383DC causes HIV_H mismatch → pink. Same as v15/v16c.
     * H_end < HIV_H still breaks because the scaler line size must match HIV output width.
     *
     * Summary of ALL display-path approaches tried and failed:
     *   v12/v13: HIV width (0x188) → EDMAC pitch break → freeze+pink
     *   v15:     383DC H=1904 → read past HIV_H → pink noise
     *   v15a:    383DC V_end=439 → same aspect, just cropped + stale bottom
     *   v16c:    struct H_end=194 → 38024 corruption → pink+freeze
     *   v16y:    HIV[0x184]=0x4FA → no visual effect, FPS drop
     *   v16z:    HIV+383DC+38024 height sync → no visual effect
     *   v17a:    383DC V_end=726 → same aspect, just cropped + stale bottom
     *   v17b:    383DC H_end=419 centered → pink noise + freeze
     *
     * Conclusion: individual register overrides cannot fix aspect because Canon's
     * display scaler uses FIXED ratio (set at LV init from 38070). V_end crop
     * reduces input but output proportionally smaller. H changes break HIV/EDMAC.
     *
     * Next approach: EDMAC line-skip or software buffer manipulation.
     *
     * v17d RESULT: DISP B054/B070 writes don't stick (Canon rewrites every frame).
     *
     * v18a (2026-04-16): Ghidra found PREPRO resize pipeline:
     *   FUN_0057f448 → EngDrvOuts to 0xC0F11508..0xC0F11524 (stage 1, 8 regs)
     *   FUN_0057f650 → EngDrvOuts to 0xC0F11548..0xC0F11564 (stage 2, 8 regs)
     *   0xC0F1150C = stage 1 ratio (input | output<<16 for downscale)
     *   0xC0F1154C = stage 2 ratio
     *   Called from RSZ_RequestResizeYuv (FUN_003c1608) at LV init.
     *   HD buffer dims set by FUN_0057ae64 → reg 0xC0F1A00C.
     * Diagnostic reads moved to cam_dump module (r[121..138]). */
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

    /* v38: skutečný V-stretch přesunut do dedikovaného tasku yuv_stretch_task()
     * pro 100 Hz tick (polling_cbr běží jen ~20-50 Hz → způsobovalo flicker
     * při 30 Hz Canon display refresh). */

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

    /* v60: Scaler spam REVERTED — v59 proved spam win race after ~120 polls BUT Canon FW
     * triggers full-pipeline reprogramming ~2s later, writing FHD dims back. That moment
     * pipeline is mid-flow with 2338-row config → inconsistent state → freeze.
     * Correct path: Ghidra stub hunt — find Canon routine that programs 0xC0F1155C,
     * identify RAM state struct field that sources the dim value, patch source.
     * Then FW itself writes our value each frame → consistent state, no spam needed. */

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

/* v40: YUV V-stretch via ML display_filter framework (zero flicker).
 *
 * v37-v39 pokusy s přímým zápisem do YUV LV bufferu způsobovaly flicker, protože
 * Canon quad-bufferuje a bez sync s vsync Canon přepíše naše data. Řešení:
 * ML má `display_filter` framework (tweaks.c:3153+) navržený přesně pro tohle:
 *   1. Canon alokuje náš vlastní dst_buf (720*480*2 B)
 *   2. Framework voláním display_filter_lv_vsync (state-object.c) ATOMICKY swap-ne
 *      V43_DISP_ADDR_PTR = dst_buf v přesný moment mezi frames
 *   3. Náš CBR dostane (src_buf=poslední hotový Canon frame, dst_buf=náš alloc buffer)
 *   4. Čteme src, aplikujeme transform, zapíšeme do dst → Canon to zobrazí bez flickeru
 *
 * Vzor: `anamorphic_squeeze()` (tweaks.c:2893) — stejná geometrická operace, jen
 * s konfigurovatelným num/den poměrem. Pro 1x3 portrait: num=4, den=7 → 1.75x stretch. */

#include <vram.h>

#define YUV_STRETCH_NUM  1
#define YUV_STRETCH_DEN  3

/* v43: module scope doesn't see platform consts — inline 5D3.123 LV buffer addrs.
 * Match /ml_5d/magiclantern_asintes/platform/5D3.123/consts.h:41-45. */
#define V43_YUV_LV_B1 0x4715E000u
#define V43_YUV_LV_B2 0x470AF000u
#define V43_YUV_LV_B3 0x47000000u
#define V43_YUV_LV_B4 0x4B546800u
#define V43_REG_EDMAC_WRITE_LV_ADDR 0xc0f04508u
/* V43_DISP_ADDR_PTR on 5D3: pointer chain at 0x24758 (+4 for HDMI) → +4 */
extern int hdmi_code;
#define V43_DISP_ADDR_PTR (*(uint32_t*)(*(uint32_t*)(0x24758 + (hdmi_code >= 5 ? 4 : 0)) + 4))

/* v44: restored framework CBR_DISPLAY_FILTER path (v42 approach).
 * v43 trace prokázal: CBR_VSYNC fires v nesprávný state transition (POSLE Canon
 * DISPLAY_ADDR write) → naše swap přežije jen 4-5 framů. Framework's vsync hook
 * visí na DISPLAY_STATE+INPUT_ENABLE_IMAGE_PHYSICAL_SCREEN_PARAMETER (PŘED Canon
 * vykoná state transition) → override-ne Canon atomicky. */
static unsigned int crop_rec_display_filter_cbr(unsigned int ctx)
{
    if (ctx == 0) {
        int active = (crop_preset == CROP_PRESET_1x3 && lv);
        return active ? 1 : 0;
    }
    struct display_filter_buffers * buffers = (struct display_filter_buffers *) ctx;
    uint32_t * dst = CACHEABLE(buffers->dst_buf);
    uint32_t * src = CACHEABLE(buffers->src_buf);
    if (!dst || !src) return 0;

    /* v78 (2026-04-22): RESTORED v49 LV-src compress desqueeze.
     * 480 src rows → center band 160 dst rows (3:1 vertical compression), letterbox
     * top/bottom. Proporce scény správně bounded do aspect-matching středového pásu.
     * Fires jen s GD=ON (framework gate). */
    int h = 480, pitch_b = 1440, ym = h / 2;
    int band = h / 3, y0 = ym - band/2, y1 = ym + band/2;
    for (int y = 0; y < h; y++) {
        if (y < y0 || y >= y1) {
            memset((uint8_t*)dst + y * pitch_b, 0, pitch_b);
        } else {
            int ya = (y - y0) * h / band;
            if (ya >= h) ya = h - 1;
            memcpy((uint8_t*)dst + y * pitch_b, (uint8_t*)src + ya * pitch_b, pitch_b);
        }
    }
    return 0;
}

/* CBR_VSYNC monitoring-only (no swap). Framework's display_filter_lv_vsync
 * drží DISPLAY_ADDR swap; tento CBR je no-op, drží jen aby modul inzeroval VSYNC cbr. */
static unsigned int crop_rec_vsync_cbr(unsigned int ctx)
{
    int active = (crop_preset == CROP_PRESET_1x3 && lv);
    if (!active) return 0;

    /* v84 (2026-04-23): DISABLED — continuous vsync override dosáhl hold_ratio 66%,
     * final_mmio=final_shadow=target, ale vizuálně ŽÁDNÁ ZMĚNA. Prokázalo že IPIPE
     * override funguje technicky ale nemění display — bottom 45% scény není v IPIPE
     * input vůbec (viz v81 komment). IPIPE path = CLOSED. Pivot na BMP stretch overlay. */
    #if 0
    {
        static int      v84_phase       = 0;   /* 0=arming, 1=active-logging, 2=active-post-log */
        static int      v84_arm_cnt     = 0;
        static int      v84_tick        = 0;
        static int      v84_writes      = 0;
        static int      v84_holds       = 0;
        static int      v84_overwrites  = 0;
        static uint32_t v84_target      = ((uint32_t)0x05F9 << 16) | 0x076F;
        static uint32_t v84_sb          = 0;

        if (v84_phase == 0) {
            v84_arm_cnt++;
            if (v84_arm_cnt >= 50) {
                uint32_t sb = MEM(0x01E80140);
                if (sb) {
                    uint32_t m = shamem_read(0xC0F11394);
                    uint32_t s = MEM((0xC0F11394 & 0x7FFFF) + sb);
                    if (m == s) {
                        v84_sb    = sb;
                        v84_phase = 1;
                        NotifyBox(2000, "v84 vsync override ON");
                    } else {
                        v84_phase = 2;
                        NotifyBox(3000, "v84 ABORT: shadow divergence");
                    }
                }
            }
        } else if (v84_phase == 1 || v84_phase == 2) {
            uint32_t sb = v84_sb;
            if (sb && v84_writes < 10000) {
                uint32_t cur = shamem_read(0xC0F11394);
                if (cur == v84_target) {
                    v84_holds++;
                } else {
                    /* race Canon: write both MMIO and Thumb shadow */
                    MEM(0xC0F11394) = v84_target;
                    MEM((0xC0F11394 & 0x7FFFF) + sb) = v84_target;
                    v84_writes++;
                    v84_overwrites++;
                }
            }
            v84_tick++;
            if (v84_phase == 1 && v84_tick >= 500) {
                /* one-shot log dump */
                uint32_t final_mmio   = shamem_read(0xC0F11394);
                uint32_t final_shadow = sb ? MEM((0xC0F11394 & 0x7FFFF) + sb) : 0;

                char path[64];
                snprintf(path, sizeof(path), "B:/ML/LOGS/v84cont.log");
                FILE *vf = FIO_CreateFile(path);
                if (!vf) {
                    snprintf(path, sizeof(path), "A:/ML/LOGS/v84cont.log");
                    vf = FIO_CreateFile(path);
                }
                if (vf) {
                    char ln[160];
                    #define VL(fmt, ...) do { \
                        snprintf(ln, sizeof(ln), fmt "\n", ##__VA_ARGS__); \
                        FIO_WriteFile(vf, ln, strlen(ln)); \
                    } while(0)
                    VL("=== v84 CONTINUOUS vsync override (LV1+1x3) ===");
                    VL("ticks=%d  writes=%d  holds=%d  overwrites=%d",
                       v84_tick, v84_writes, v84_holds, v84_overwrites);
                    VL("shadow_base=%08x  target=%08x  V=0x%04x H=0x%04x",
                       sb, v84_target, v84_target >> 16, v84_target & 0xFFFF);
                    VL("final_mmio=%08x  final_shadow=%08x",
                       final_mmio, final_shadow);
                    VL("hold_ratio=%d%%",
                       v84_tick ? (v84_holds * 100 / v84_tick) : 0);
                    VL("");
                    VL("Interpretace:");
                    VL("  holds > overwrites → naše write vyhrává race, override drží");
                    VL("  holds < overwrites → Canon stále wins, i vsync_cbr je moc pozdě");
                    VL("  final_mmio=target → aktuální frame má override aplikovaný");
                    VL("=== END v84 ===");
                    #undef VL
                    FIO_CloseFile(vf);
                    NotifyBox(3000, "v84 log: writes=%d holds=%d", v84_writes, v84_holds);
                } else {
                    NotifyBox(3000, "v84 log: FIO_CreateFile FAIL");
                }
                v84_phase = 2;  /* continue overriding, log dumped */
            }
        }
    }
    #endif

    /* v88 (2026-04-24): HIV V_OFFSET=0x214 + DIAGNOSTIC CONTEXT READ.
     * v87 result: růžová zmizela (Bayer OK), ale stále spodní freeze + GAP mezi
     * live-top a freeze-bottom. Gap = HIV output končí v row N = current V_SIZE.
     * v88 = read HIV V_SIZE, H_SIZE, H_OFFSET, reg180, reg240, EDMAC#24 Size B
     * v arming phase (před override) + dump do logu. Target zůstává 0x214 pro
     * visual continuity. Po v88 log → v89 cíleně override V_SIZE.
     *
     * v91 (2026-04-25): DISABLED — tento blok byl zdroj "spodní freeze"
     * regrese. HIV V_OFFSET=0x214 přesune HIV read window 532 rows dolů,
     * output přejede LCD buffer → spodní část display zamrzlá. User explicitně
     * žádal návrat na pre-regression baseline před dalším desqueeze pokusem. */
    #if 0
    {
        static int      v86_phase      = 0;   /* 0=arming, 1=active-logging, 2=done */
        static int      v86_arm_cnt    = 0;
        static int      v86_tick       = 0;
        static int      v86_writes     = 0;
        static int      v86_holds      = 0;
        static int      v86_overwrites = 0;
        static uint32_t v86_target     = 0x00000214;  /* v87 EVEN offset (532 rows) */
        static uint32_t v86_sb         = 0;
        static uint32_t v86_pre_mmio   = 0;
        static uint32_t v86_pre_shadow = 0;
        /* v88 HIV/EDMAC context snapshot (pre-override) */
        static uint32_t v88_hiv_180    = 0;
        static uint32_t v88_hiv_184    = 0;  /* V_SIZE */
        static uint32_t v88_hiv_188    = 0;  /* H_SIZE */
        static uint32_t v88_hiv_190    = 0;  /* H_OFFSET */
        static uint32_t v88_hiv_240    = 0;
        static uint32_t v88_edmac_26810 = 0; /* EDMAC#24 Size B */

        if (v86_phase == 0) {
            v86_arm_cnt++;
            if (v86_arm_cnt >= 50) {
                uint32_t sb = MEM(0x01E80140);
                if (sb) {
                    uint32_t m = shamem_read(0xC0F0818C);
                    uint32_t s = MEM((0xC0F0818C & 0x7FFFF) + sb);
                    v86_pre_mmio   = m;
                    v86_pre_shadow = s;
                    /* v88: grab HIV + EDMAC context BEFORE override starts */
                    v88_hiv_180     = shamem_read(0xC0F08180);
                    v88_hiv_184     = shamem_read(0xC0F08184);
                    v88_hiv_188     = shamem_read(0xC0F08188);
                    v88_hiv_190     = shamem_read(0xC0F08190);
                    v88_hiv_240     = shamem_read(0xC0F08240);
                    v88_edmac_26810 = shamem_read(0xC0F26810);
                    if (m == s) {
                        v86_sb    = sb;
                        v86_phase = 1;
                        NotifyBox(2000, "v88 HIV ctx probe ON");
                    } else {
                        v86_phase = 2;
                        NotifyBox(3000, "v88 ABORT: shadow divergence");
                    }
                }
            }
        } else if (v86_phase == 1) {
            uint32_t sb = v86_sb;
            if (sb && v86_writes < 10000) {
                uint32_t cur = shamem_read(0xC0F0818C);
                if (cur == v86_target) {
                    v86_holds++;
                } else {
                    MEM(0xC0F0818C) = v86_target;
                    MEM((0xC0F0818C & 0x7FFFF) + sb) = v86_target;
                    v86_writes++;
                    v86_overwrites++;
                }
            }
            v86_tick++;
            if (v86_tick >= 500) {
                uint32_t final_mmio   = shamem_read(0xC0F0818C);
                uint32_t final_shadow = sb ? MEM((0xC0F0818C & 0x7FFFF) + sb) : 0;

                char path[64];
                snprintf(path, sizeof(path), "B:/ML/LOGS/v88ctx.log");
                FILE *vf = FIO_CreateFile(path);
                if (!vf) {
                    snprintf(path, sizeof(path), "A:/ML/LOGS/v88ctx.log");
                    vf = FIO_CreateFile(path);
                }
                if (vf) {
                    char ln[160];
                    #define VL(fmt, ...) do { \
                        snprintf(ln, sizeof(ln), fmt "\n", ##__VA_ARGS__); \
                        FIO_WriteFile(vf, ln, strlen(ln)); \
                    } while(0)
                    VL("=== v88 HIV V_OFFSET=0x214 + CONTEXT PROBE (LV+1x3) ===");
                    VL("target=0x%08x  (V_offset = %d rows)", v86_target, v86_target);
                    VL("ticks=%d writes=%d holds=%d overwrites=%d",
                       v86_tick, v86_writes, v86_holds, v86_overwrites);
                    VL("shadow_base=%08x", sb);
                    VL("pre_mmio=%08x pre_shadow=%08x match=%d",
                       v86_pre_mmio, v86_pre_shadow,
                       (v86_pre_mmio == v86_pre_shadow));
                    VL("final_mmio=%08x final_shadow=%08x",
                       final_mmio, final_shadow);
                    VL("hold_ratio=%d%%",
                       v86_tick ? (v86_holds * 100 / v86_tick) : 0);
                    VL("");
                    VL("HIV/EDMAC context (pre-override, preset=1x3, LV):");
                    VL("  reg180        = %08x", v88_hiv_180);
                    VL("  V_SIZE (184)  = %08x  (lo=%d hi=%d)",
                       v88_hiv_184, v88_hiv_184 & 0xFFFF, v88_hiv_184 >> 16);
                    VL("  H_SIZE (188)  = %08x  (lo=%d hi=%d)",
                       v88_hiv_188, v88_hiv_188 & 0xFFFF, v88_hiv_188 >> 16);
                    VL("  H_OFFSET(190) = %08x", v88_hiv_190);
                    VL("  reg240        = %08x", v88_hiv_240);
                    VL("  EDMAC24(26810)= %08x", v88_edmac_26810);
                    VL("");
                    VL("Interpretace GAP artefaktu:");
                    VL("  N = HIV output end row = V_SIZE.lo ?");
                    VL("  gap begin ~ V_SIZE.lo → display_height");
                    VL("  freeze = stale VRAM content z pre-1x3 FHD framu");
                    VL("=== END v88 ===");
                    #undef VL
                    FIO_CloseFile(vf);
                    NotifyBox(3000, "v88 log: V=%08x H=%08x",
                              v88_hiv_184, v88_hiv_188);
                } else {
                    NotifyBox(3000, "v88 log: FIO_CreateFile FAIL");
                }
                v86_phase = 2;
            }
        }
    }
    #endif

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
        /* CH0 LCD display-window writer (ROM1-confirmed, same on 1.1.3 and 1.2.3) */
        DISPLAY_WINDOW_FUNC     = 0xFF68DF68;
        MEM_DISPLAY_WINDOW_FUNC = 0xE92D4010;  /* PUSH {R4,LR} */
        /* EngDrvOut: single-register writer, STR r1,[r0] */
        ENG_DRV_OUT = 0xFF290C80;
        /* HIV V-addr diagnostic hook: ldr r1, [r4, #0x34] in FUN_00494248 (LVx5_StartPreproPath).
         * r1 = param_1[0xd] = HIV vertical DMA buffer ptr; Canon UNCONDITIONALLY calls
         * func_0x010125f8(0x18, r1, cfg, 0x40000000) at 0xFF494894 (EDMAC#24 setup).
         * v22 pivot: LVx5 hook (0xFF494888) instead of LVx1_Ta10 (0xFF493378). Bilal EOSM
         * analog = 0xFF500D04 (Change_HIV_V_Address). Same instruction pattern, same bytes. */
        /* v34: hook moved to AFTER `bl 0x010125f8` (EDMAC#24 setup) returns.
         * v33 cam_dump showed 26810=0x05630008 (EDMAC#24 Size B) despite HIV[184]=0x5B3.
         * Canon setup fn reads size from config struct, not HIV MMIO → EDMAC is set to
         * 0x563 always. v34 post-hook overwrites EDMAC#24 Size AFTER setup fn returns.
         * Hook addr: 0xFF494898 (after bl return). Orig instr: mov r1, #0x2 (arg setup
         * for next call at 0xFF4948A0). LE bytes: 02 10 a0 e3 → u32 0xE3A01002. */
        HIV_V_ADDR_HOOK     = 0xFF494898;
        MEM_HIV_V_ADDR_HOOK = 0xE3A01002;  /* mov r1, #0x2 (LE bytes: 02 10 A0 E3) */
        /* v128: COMPOSITOR_CFG_FUNC zeroed out — install path now dead.
         * patch_hook_function is ARM-only, FUN_008d75a8 is Thumb-2.
         * v127c install was silent landmine (success returned, would crash if
         * Canon ever called the patched function). Hits=0 saved camera. */
        COMPOSITOR_CFG_FUNC     = 0;
        MEM_COMPOSITOR_CFG_FUNC = 0;
        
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

    /* v127c: version stamp file na SD — disambiguace deploy/never-deployed.
     * Soubor přepisuje sám sebe každý boot s aktuální build verzí. */
    {
        FILE *vf = FIO_CreateFile("B:/ML/LOGS/CROP_VER.txt");
        if (!vf) vf = FIO_CreateFile("A:/ML/LOGS/CROP_VER.txt");
        if (vf)
        {
            const char *ver = "crop_rec v130 (2026-04-27)\n"
                              "build: v129 polling C0F3B BACKOUT. Bilal formula = 5D2-only,\n"
                              "       5D3 LV buf 888x394 (portrait letterbox v landscape LCD)\n"
                              "       NE 2338x1928 → mismatch = pink mixer.\n"
                              "diag: c0f3b_w should stay at 0 (polling DISABLED).\n";
            FIO_WriteFile(vf, ver, strlen(ver));
            FIO_CloseFile(vf);
        }
    }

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
MODULE_CBR(CBR_DISPLAY_FILTER, crop_rec_display_filter_cbr, 0)
MODULE_CBR(CBR_VSYNC, crop_rec_vsync_cbr, 0)
MODULE_CBRS_END()

MODULE_PROPHANDLERS_START()
MODULE_PROPHANDLER(PROP_LV_ACTION)
MODULE_PROPHANDLER(PROP_LV_DISPSIZE)
MODULE_PROPHANDLERS_END()
