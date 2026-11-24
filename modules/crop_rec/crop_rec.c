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
CONFIG_INT("crop.preset", crop_preset_cfg, 1);   /* CM4: ulozena volba STAREHO menu Presets */
int crop_preset_index = 1;                        /* CM4: EFEKTIVNI (cte crop_rec i mlv_lite) — nastavuje cm_sync() */
static CONFIG_INT("crop.shutter_range", shutter_range, 0);
static CONFIG_INT("crop.ratios", ratios_cfg, 1);
static int ratios = 1;                            /* CM4: efektivni */
static CONFIG_INT("crop.x3crop", x3crop, 0);
static CONFIG_INT("crop.zoomaid", zoomaid, 0);
static CONFIG_INT("crop.set_25fps", set_25fps_cfg, 0);
static int set_25fps = 0;                         /* CM4: efektivni */
int crop_rec_ratio(void);   /* FX7 (lvfix #16) / 13X: klic geometrie 1x3 — definice u cm_geo (Crop mood) */
/* P25 (29.10.2026, user „25p pridej taky do frameratu, pripadne vyzkousime“; memory research_2026_10_29_25p/IMPLEMENTACE.md): Crop mood 1x3 / 1x1 Frame rate 25
 * v Canon 1080p 23.976 (vlastni casovace senzoru; Canon 25p menu NE). Popis a volba u cm_25p_ok (sekce Crop mood). crop_p25 = APLIKOVANO pri poslednim startu LV /
 * zoomu (update_patch, jako crop_preset): 0 = 23.976 (beze zmeny), 3 = 1x1 33K A 480 / B 2000 + cteni 1712 r.; crop_p25_req = volba (cm_sync);
 * crop_p25_sub = zapisy casovace B 25p v engio haku (citac pro lvfix KONFIG / LVR). Engio hak jen cte RAM a pise.
 * RC13c (uklid 03.11.): 1x3 25p (kod 1 = 25x, kod 2 = TEST A 367) user 29.10. vypnul (FX400 pruhy + Err70) ⇒ kod 1x3 25p odstranen z menu, cm_sync i haku;
 * popis nize jen jako historie (kod: tag v1zzzzx). Tabulky 25x (cm_57w25 / cm_57h25 / cm_p13_25) zustavaji jen pro jmena starych klipu (crop_mood_13_name).
 * 25x (29.10.2026 odpoledne; user k FX393: „chci at to dela to stejne jako pri 25 fps moznosti v menu“ ⇒ presnych 25,000, MLV 25000/1000; memory research_2026_10_29_25x/
 * IMPLEMENTACE.md, /ml_5d/analysis_25x/p25x_okna.py): A·B = 960 000 pri 24 MHz. Geometrie 24p (0x962) s presnymi 25 nejde (A ≤ 367 nebo okno < 3,98 ms) ⇒ jako stary
 * crop_rec „set 25fps“: cteni 6804 0x08F8 (2296 r.), Canon HEAD3 0x8F8, CMOS[1] start 8; casovace A 384 (24p 385, −1 tik) / B 2500 ⇒ RAW konec → VD 204 r. × 16 us = 3,264 ms
 * (24p 3,176 [M]); lvfix ma pro 0x08F8011B vlastni sadu FIRE (deskriptor lm_1x3_25: DEV 2138 / SSLT 2144 / 08184 2181 / HEAD3 0x8C6 = RAW − 50 jako 24p).
 * Zaznam (mlv_lite z raw_info): 2.46 ⇒ 1832 × 2234 (5496 × 2234 = 2,46:1; 25c — driv 1920 = 2,58:1 jako stary set_25fps), 16:9 ⇒ 1320 × 2228 (3960 × 2228, vystredeno jako 24p). */
int crop_p25 = 0, crop_p25_req = 0;
volatile int crop_p25_sub = 0;
#define P25_33K_A   480                       /* 1x1 33K: 480 × 2000 = 960 000 ⇒ presne 25,000 (A ≥ A_min 472) */
#define P25_33K_B   2000
#define P25_33K_HI  1712                      /* 1x1 33K: 6804 hi = HEAD3 (24p 0x76A = 1898 ⇒ cut 186 dole, zaznam na miste pres crop_rec_ycut) */
static CONFIG_INT("crop.framestop", framestop, 0);
static CONFIG_INT("crop.frameburst", frameburst, 0);
/* DIS1 (16.10., memory research_2026_10_16_dualiso_kompat/SYNTEZA.md): DUAL ISO VE VSECH REZIMECH. dual_iso.mo (stock, core modul) patchuje pole iso1
 * (bity 4..7) slova CMOS[0] v RAM tabulce 0x40452C72 (9 ISO × 30 B); TUTEZ polozku cte Canon v 1080p (CMOS[1] 0x800), 720p (0xBC2) i x5 (0xA89, Canon
 * prepisuje jen [1]/[2]/[6]) [M adtg 16.08./18.08.: pc ff4f7284 addr 0x40452CEA] ⇒ dual ISO dojde do senzoru v kazdem LV rezimu.
 * crop_diso_lv 0 (vychozi) = nahled JEDNO ISO (iso1 = iso2 = Canon ISO) mimo zaznam, dual od PREPARING mlv_lite do STOPPED (cerna v PREPARING
 * i vsechny zaznamenane snimky dual jako stock); 1 = dual vzdy (stock). crop_diso_tb 1 = Timer B ≡ 3 mod 4 (radku snimku = TimerB+1 delitelne 4 ⇒ vzor
 * 2+2 se mezi snimky neposouva — Bilal 116abc38c, a1ex: 5D3 25p OK) jen u presetu, ktere Timer B samy pisou, a ne v Crop mood 1x1 (REC blokovany). */
CONFIG_INT("crop.diso_lv", crop_diso_lv, 0);   /* ne static: cte lvfix (log efektivni konfigurace) */
CONFIG_INT("crop.diso_tb", crop_diso_tb, 1);
volatile int crop_diso_seen = 0, crop_diso_c0 = -1, crop_diso_prep = 0, crop_diso_prep_t = 0;   /* seen = posledni CMOS[0] ma iso1 != iso2 a flag 3 (dual_iso aktivni) */
volatile int crop_diso_n1 = 0, crop_diso_nd = 0, crop_diso_nk = 0, crop_diso_tbn = 0, crop_diso_tbv = 0;   /* citace: listy s jednim ISO (nahled), dual (REC), recovery vraceno po isoauto/isoclimb; Timer B upraven + posledni hodnota */
extern volatile int crop_cm_norec;   /* FX191 (definice u cm_sync) */
/* DIS2: Crop mood 3x3 / OFF (crop_rec bez presetu ⇒ bez haku) — pri zapnutem Dual ISO jen hak CMOS (CMOS[0] jedno ISO mimo zaznam) a ENGIO (nativni Timer B
 * ≡ 3 mod 4), ADTG ne. Paka crop_diso_3x3 (RAM): 1 = ano (vychozi), 0 = jako drive (stock dual ISO, pruhovany nahled, Timer B nativ). patch_active 2 = jen tyto 2 haky. */
const int crop_diso_3x3 = 1;   /* UK24: konstanta (export pro log kitu) */
extern WEAK_FUNC(ret_0) int dual_iso_is_enabled();
volatile int crop_diso_hkn = 0, crop_diso_tbnat = 0, crop_diso_hkerr = 0;   /* FX197: + chyba instalace haku DIS2 */   /* citace: instalace haku DIS2, nativni Timer B upraven */
static CONFIG_INT("crop.isoaverage", isoaverage, 0);
static CONFIG_INT("crop.isoclimb", isoclimb, 0);
static CONFIG_INT("crop.presets", presets, 0);

CONFIG_INT("crop.isoauto", isoauto, 0); /* to be read in mlv_lite.c */
CONFIG_INT("crop.bitdepth", bitdepth_cfg, 0);   /* FX348 (user 26.10. „nejdriv vse vyladit na 14 bit“): vychozi 14 b; driv 4 = 12 b analog ⇒ po ztrate cfg (FX345) tise 12 b */
int bitdepth = 0; /* CM4: efektivni (cm_sync). non static or it can´t be read in mlv_lite.c. See definitions bottom of raw.h */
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
    "mv1080p 39fps",   /* K2a (FX721): driv 40fps, B 1512 → 1551 */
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
/* K2 (07.11.2026, memory research_2026_11_07_1x3_komprese/R2 §3 K2): 1x3 5.7K chyba komprese = pozdni START vuci VD; v okne STOP→START bezi SIO haky
 * (adtg 107–111 + cmos 43–47 us/sn [M]) a engio hak, kazdy vola is_supported_mode (2× get_ms_clock s 64b delenim, pulka spouste, is_movie_mode …)
 * a mereni casu (2× get_us_clock). Za REC se rezim nemeni a vetev pulky spouste plati jen mimo REC ⇒ vysledek za REC staci spocitat 1× (vystupy haku
 * bitove stejne).
 * RC13: ROZHODNUTO [M FX549 A/B ABAB 08.11., 8 klipu 5.7K 14 b / 1614 snimku]: ADTG hak 51–55 vs 115–123 us/sn, canon v okne 2116–2123 vs 2390–2473 us,
 * faze p99 2325–2359 vs 2627–2796 (mez 2700–2800), okna >= 2900 us 0 vs 40, chyby komprese 0/4 vs 1/4 klipu; 4.1K 0/0 ⇒ paka odstranena, vzdy zap. */
volatile uint32_t crop_sio_nrec = 0;   /* K2: pocet REC (vstupu) od zapnuti — log */
static int sup_rec = -1, sup_was_rec = 0;
static int is_supported_mode()
{
    if (!RECORDING) { sup_was_rec = 0; sup_rec = -1; return is_supported_mode_calc(); }
    if (!sup_was_rec) { sup_was_rec = 1; sup_rec = -1; crop_sio_nrec++; }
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

/* DIS1: dual ISO — „ted dual“ = volba Always dual, zaznam (RECORDING) nebo PREPARING mlv_lite (pojistka 10 s, kdyby STOPPED neprisel) */
static inline int crop_diso_dual_now(void)
{
    if (crop_diso_lv || RECORDING) return 1;
    return crop_diso_prep && (uint32_t)(get_ms_clock() - crop_diso_prep_t) < 10000u;
}
static inline int crop_diso_scan(uint16_t *b)   /* CMOS[0] puvodniho listu Canonu (s patchem dual_iso), -1 = list bez reg 0 (stav beze zmeny) */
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
/* mimo normalni cestu haku (zoom x5/x10 z 1x3, focus aid, jiny rezim): jen CMOS[0] jedno ISO ve vlastni kopii listu; foto rezim nikdy */
static void FAST crop_diso_only(uint32_t *regs, int c0)
{
    if (c0 < 0 || !crop_diso_seen || !is_5D3 || !lv || !is_movie_mode() || crop_diso_dual_now()) return;
    static uint16_t dcp[64];
    uint16_t *b = (uint16_t *)regs[0]; int n = 0;
    for (; n < 63 && b[n] != 0xFFFF; n++) dcp[n] = ((b[n] >> 12) == 0) ? (uint16_t)crop_diso_single(b[n]) : b[n];
    if (b[n] != 0xFFFF) return;   /* delsi list ⇒ nechat Canonu */
    dcp[n] = 0xFFFF;
    regs[0] = (uint32_t)dcp; crop_diso_n1++;
}

/* X0 varianty sirsiho / vyssiho CENTER_Z — popis u reg_override_zoom_fps */
typedef struct { uint16_t lo, a, b, hi, cm1, cm2, ina, wx1, wy1; } czw_t;   /* wx1/wy1 = okno x5 (4 px / radky RAW): stred zaznamu − (299 / 792) / 2 */
static const czw_t czw_tab[4] = {
    { 0 },                                                                      /* 0 = 3.5K CENTER_Z (beze zmeny) */
    { 0x20B, 547, 1830, 0x63E, PACK12(9, 11), 0x08E, 0x3E7, 368, 432 },        /* OKN2: cm1 0x309 → 0x2C9 (viz pod tabulkou) */ /* 1 UHD: W 4000, fps 23,976; zaznam sl. 152..3991 (stred 2072) × r. 60..1595 (stred 828) */
    /* U1 (12.11., memory research_2026_11_12_4k_uhd_3k/SYNTEZA.md §7.1): UHD 2.39 (hi 0x683, 1604 r.) [M 04.11.] −3 16×/416 sn. 14 b, 100×/819 12 b — po HEAD3 jen 163 r.
     * (3,72 ms) ⇒ proud dalsiho snimku 2,8–3,1 ms po STOP, slurp ch4 2,0–3,75 ms ⇒ ch4 prijde o zacatek. Cteni kratsi dole: 6804 hi + HEAD3 0x683 → 0x63E spolu (jako CZ12 /
     * FX244 / k5_cut [M]) ⇒ mezera 5,29 ms, zaznam 3840×1536 (2.50:1 = upstream UHD 1:1); A, B, CMOS, IN-A, HEAD4 beze zmeny; okno x5 wy1 466 → 432 na stred zaznamu. */
    { 0x22B, 577, 1735, 0x624, PACK12(9, 11), 0x07E, 0x427, 400, 418 },        /* OKN2: cm1 0x309 → 0x2C9 */ /* 2 4K:  W 4256, fps 23,974; zaznam sl. 152..4247 (stred 2200) × r. 60..1569 (stred 815) */
    { 0x1AB, 448, 2234, 0x7BE, PACK12(8, 13), 0x0BE, 0x327, 272, 544 },        /* 3 3K 1.60: W 3232, fps 23,980; stred zaznamu r. 1020 > mez prepro ⇒ okno y 544..1336 (HEAD4) */
};
int crop_czw = 0, crop_czw_req = 0;   /* X0: aplikovana / pozadovana varianta (cte lvfix X0 sonda a KONFIG) */
/* OKN2 (14.11., memory HLAVNI_POZNATEK_zelena_okno_CMOS_X0_2026_11_14): cely obraz zezelenal, kdyz svetlo dopadlo tesne pod obraz — okno CMOS[1] X0 4K / UHD
 * (PACK12(9,12) = 0x309) koncilo dal nez cteni ⇒ svetlo na necteny radky posune cernou RAW. [M FX625 ABAB, lampa pod obrazem] 0x309: cerna 4K 1633–1635,
 * UHD 1596/1611, LCD U/V −59/−29; 0x2C9 (B o 1 krok kratsi = konec okna u cteni): 2047 ve 5/5, LCD neutralni. Vstup senzoru (pravidlo 8); cteni / casovace beze zmeny.
 * 3K 1.60 (0x348) a 3.5K (0x309, bez testu se svetlem) zatim beze zmeny. */
/* C220 (12.11., user „3.5K 2.20“; memory research_2026_11_12_35k_169/IMPL_220.md): 3.5K zaznam vyssi nez C35_HCEN se nevejde VYSTREDENY do oblasti Centre (r. 60..1729)
 * a zaroven do konce cteni Full REC 1803 (r. 1659) ⇒ cela 3.5K rodina (Centre / Fast / Full / Full REC) cte jako 1803 (c35_cut) ⇒ mlv_lite max 1600 r., zaznam vzdy
 * r. 60..1659 nezavisle na Preview. Zadna nova sada cteni: 6804 0x067E01EB + HEAD3 0x67E = cteni 1803 [M FX244–FX594]. Aplikace pred restartem LV (jako crop_czw). */
#define C35_HCEN 1530   /* = 2 · (1659 − 894,5) + 1: stred oblasti Centre 60..1729 [K CZ12], konec cteni 1803 r. 1659 [K FX245] */
static int crop_c35t = 0, crop_c35t_req = 0;   /* C220: aplikovano / pozadovano (1 = 3.5K vyssi nez C35_HCEN) */
const int crop_czw_ina = 1;   /* X0: 1 = IN-A + okno koherentne se sirkou cteni; 0 = nativni IN-A 3744 (smyk nahledu, jen srovnani) */
volatile int crop_czw_n = 0;   /* X0: zapisu IN-A/okna v engio haku (citac) */
extern int crop_x5_w, crop_x5_w_req, crop_x5_rec, crop_x5_rec_req;   /* definice u reg_override_zoom_fps_33k */
static inline int cm_x5_pend(void) { return crop_x5_w != crop_x5_w_req || crop_x5_rec != crop_x5_rec_req || crop_czw != crop_czw_req || crop_c35t != crop_c35t_req; }   /* X0: sada / orez / varianta cteni ceka na restart LV; C220: + cteni 3.5K 2.20 */
static inline int cz_x0set(int w) { return w == 1905 || w == 1909 || w == 1907 || w == 1545 || w == 1549 || w == 1547 || w == 2025 || w == 2029 || w == 2027 || w == 2031; }   /* X0F3: sady lvfix X0 Full / Full half (aplikovane crop_x5_w); X0F4: + Half; X0F5: + 4K; FX633: + 4K Full ¾ */
static inline const czw_t *czw_cur(void) { return (crop_czw >= 1 && crop_czw <= 3 && video_mode_fps == 24) ? &czw_tab[crop_czw] : 0; }
static void FAST cmos_hook_body(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    int diso_c0 = crop_diso_scan((uint16_t *) regs[0]);   /* DIS1 */
    /* make sure we are in 1080p/720p mode */
    if (!is_supported_mode())
    {
        /* looks like checking properties works fine for detecting
         * changes in video mode, but not for detecting the zoom change */
        crop_diso_only(regs, diso_c0);   /* DIS1 */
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
        crop_diso_only(regs, diso_c0);   /* DIS1: x5/x10 zoom z 1x3 apod. — nahled jedno ISO */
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
                {   const czw_t *c = czw_cur(); if (c) { cmos_new[1] = c->cm1; cmos_new[2] = c->cm2; } }   /* X0: UHD / 4K / 3K vys. */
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
    if ((isoaverage == 1 || isoaverage == 2) && lv_dispsize != 10 && !frameburst && !crop_diso_seen)   /* DIS1: s dual ISO nesmysl (prepisuje cele CMOS[0]) */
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
    if ((isoaverage == 3 || isoaverage == 4) && lv_dispsize != 10 && !crop_diso_seen)   /* DIS1 */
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
    
    /* DIS1: dual ISO — mimo zaznam jedno ISO (nahled), za zaznamu dual; isoauto/isoclimb nesmi prepsat recovery ISO (pole iso1 z tabulky dual_iso) */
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

/* CM7 (04.10.2026) MERENI pro lvfix: cena hooku ADTG/CMOS v okne STOP→START a zda se seriove seznamy za REC meni.
 * st[]: 0 adtg volani, 1 adtg slov, 2 adtg seznam shodny s minulym (klic orig. ukazatel+cs), 3 zmeneny, 4 adtg us,
 *       5 cmos volani, 6 cmos slov, 7 cmos shodny, 8 cmos zmeneny, 9 cmos us, 10 prvni zmeneny klic (ptr), 11 verze. Jen za RECORDING.
 * UK6 (11.11.): cas (get_us_clock) a hash CMOS seznamu jen s debug kitem — bez nej st[4..9] stoji (vypisuje je jen log lvfix kitu). */
extern volatile int __attribute__((weak)) lvfix_dbgkit;
#define CR_DBGKIT (&lvfix_dbgkit && lvfix_dbgkit)
static uint32_t sio_st[12] = { [11] = 8 };   /* CM8: [2]=cache hit, [3]=miss (ADTG) */
static uint32_t sio_key[32], sio_sum[32];
uint32_t * crop_rec_sio_stats(void) { return sio_st; }
/* CM8 (04.10.2026): CACHE vystupu adtg_hook za REC. CM7 namerilo: hook stoji ~446 us/snimek PRIMO v okne STOP→START (9 volani)
 * a vystupni seznamy se za REC NEMENI (0 zmen z 3258) ⇒ pri shodnem vstupu (klic Canon ukazatel+cs, FNV hash slov) vratit ulozeny
 * vystup a jen zopakovat vedlejsi ucinek (prepis blanking registru v puvodnim seznamu kvuli indikatorum). Jinak plny vypocet.
 * Jen za RECORDING; cache se maze pri kazdem startu REC. */
#define AC_N 32   /* CC1: kapacita mimo REC 32 (FX337 [M]), za REC 16 jako drive */
#define AC_W 96
static uint32_t ac_key[AC_N], ac_in[AC_N], ac_len[AC_N], ac_out[AC_N][AC_W], ac_used = 0, ac_rec = 0;
/* FX252 (18.10.): CM53 cache mimo REC ridi lvfix pres crop_aclive (bez menu, bez CONFIG): 1 v 1x3 mimo REC (FX272 rozhodnuto ON), jinak 0; faze po 20 s
 * jen pro log lvfix. Argument: FX250/FX251 [M] okno mimo REC 2,7–3,3 ms, lag (pyramida 3–9/s) pri max/s o ~100 us vys; tenhle hook mimo REC ~340–446 us
 * primo v okne [M CM7]. Vychozi 0 = puvodni chovani (cache jen za REC). */
volatile int crop_aclive = 0;
volatile uint32_t crop_ac_lhit = 0, crop_ac_lmiss = 0, crop_ac_mism = 0;   /* FX252: mimo REC zasahy / plne vypocty / neshody kontroly (export pro log lvfix) */
/* CC1 (24.10.): duvody plnych vypoctu mimo REC (novy klic / plna cache / zmeneny obsah / dlouhy seznam) + vyprazdneni (crop_ac_fl) pro log lvfix.
 * FX337 [M] ABAB kapacity: 16 mist ⇒ „plna“ 237 / 1483 / 431 v nekterych fazich, 32 ⇒ 0 v 6/7 fazich ⇒ mimo REC kapacita 32 natrvalo.
 * (Hypoteza „opakovani pyramidy po menu = plna cache“ ❌: drahe faze s 32 i bez plnych vypoctu; pyramidu v fazich delaji sezeni prehravace.) */
volatile uint32_t crop_ac_mnew = 0, crop_ac_mfull = 0, crop_ac_mchg = 0, crop_ac_mlong = 0, crop_ac_fl = 0;
#define ac_live crop_aclive
#define ac_lhit crop_ac_lhit
#define ac_mism crop_ac_mism
/* CL1 (11.10.): CM53 menu odlozeno, u13c (07.11.) polozka „ADTG cache outside REC“ smazana; FX252: logika cache mimo REC bezi vzdy (paka crop_aclive ridi lvfix). */
/* CM53 (11.10.2026, lag po REC): cache i MIMO REC jako A/B prepinac „ADTG cache outside REC“ (crop.aclive, vychozi VYP = puvodni chovani).
 * Okno STOP→START mimo REC: FIRE ~2,65 ms proti prahu ~2,7 ms (HLAVNI_POZNATEK 28.09.), tenhle hook v nem ~446 us vs ~107 us s cache ⇒ za REC
 * je rezerva, mimo REC ne ⇒ po REC staci malo navic (SD, AE/WB po unhack mlv_lite) a kazdy 2. snimek vypadne (lag az do dalsiho REC).
 * Vystup zavisi i na stavu MIMO vstupni seznam (predvolba, zoom, auto ISO) ⇒ zmena = prazdna cache; ML menu otevrene = vzdy plny vypocet;
 * mezera > 300 ms mezi volanimi (restart LV, Canon menu, zoom) = prazdna cache; prechod REC <-> mimo REC = prazdna cache.
 * Kontrola: kazdy 128. zasah mimo REC plny vypocet + porovnani s ulozenym (ac_mism = neshody ⇒ log lvfix); UK6: jen s debug kitem
 * (FX252–FX337 [M] mism vzdy 0 — v prod bez kontroly mene plnych vypoctu v okne). */
static uint32_t ac_sig = 0, ac_last_ms = 0, ac_vchk = 0;
static void FAST adtg_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    if (!RECORDING && !ac_live) { ac_rec = 0; adtg_hook_body(regs, stack, pc); return; }
    int vk = -1;
    const uint32_t cap = RECORDING ? 16u : AC_N;   /* CC1 */
    if (!RECORDING) {
        uint32_t now_ms = get_ms_clock(), gap = now_ms - ac_last_ms; ac_last_ms = now_ms;
        uint32_t sig = (uint32_t)crop_preset ^ ((uint32_t)lv_dispsize << 8) ^ ((uint32_t)isoauto << 12) ^ ((uint32_t)lens_info.raw_iso_auto << 16) ^ ((uint32_t)lens_info.raw_iso << 24);
        if (ac_rec != 2 || gap > 300u || sig != ac_sig || gui_menu_shown()) { ac_rec = 2; ac_sig = sig; ac_used = 0; crop_ac_fl++; adtg_hook_body(regs, stack, pc); return; }
    }
    else if (ac_rec != 1) { ac_rec = 1; ac_used = 0; }               /* novy REC ⇒ prazdna cache */
    const int dk = CR_DBGKIT;   /* UK6: mereni a kontrola jen s kitem */
    const int tm = dk && (!RECORDING || (sio_st[0] & 15u) == 0u);   /* K2: mereni casu za REC jen kazde 16. volani */
    const uint32_t t = tm ? get_us_clock() : 0u;
    uint32_t key = regs[1] ^ (regs[0] << 28);
    uint32_t *in = (uint32_t *)regs[1], n = 0, h = 2166136261u;
    for (uint32_t *b = in; b && *b != 0xFFFFFFFF && n < AC_W; b++, n++) h = (h ^ *b) * 16777619u;
    int k = -1;
    for (uint32_t i = 0; i < ac_used; i++) if (ac_key[i] == key) { k = (int)i; break; }
    int hit = (k >= 0 && ac_in[k] == h && ac_len[k] == n && n < AC_W && is_supported_mode() && cmos_vidmode_ok);
    if (hit && !RECORDING && dk && ((++ac_vchk & 127u) == 0u)) { hit = 0; vk = k; }   /* CM53 kontrola (jen kit) */
    if (hit) {
        fps_override_shutter_blanking();                            /* jako telo hooku (levne, kdyz FPS override vyp.) */
        const int bz = (is_5D3) ? 0x805E : 0x805F, bn = (is_5D3) ? 0x8060 : 0x8061;
        for (uint32_t i = 0; i < n; i++) { int reg = in[i] >> 16; if (reg == bz || reg == bn) *(uint16_t *)&in[i] = (uint16_t)ac_out[k][i]; }
        regs[1] = (uint32_t)ac_out[k];
        sio_st[2]++; if (!RECORDING) ac_lhit++;
    } else {
        if (!RECORDING) { crop_ac_lmiss++;   /* FX252 */
            if (vk < 0) { if (n >= AC_W) crop_ac_mlong++; else if (k < 0) { if (ac_used >= cap) crop_ac_mfull++; else crop_ac_mnew++; } else if (ac_in[k] != h || ac_len[k] != n) crop_ac_mchg++; } }   /* CC1 */
        adtg_hook_body(regs, stack, pc);
        uint32_t *out = (uint32_t *)regs[1], m = 0;
        if (out != in && n < AC_W) {
            while (m < AC_W - 1 && out[m] != 0xFFFFFFFF) m++;
            if (vk >= 0) { int d = (m != ac_len[vk]); for (uint32_t i = 0; !d && i <= m; i++) if (ac_out[vk][i] != out[i]) d = 1; if (d) ac_mism++; }
            if (m == n) {
                if (k < 0 && ac_used < cap) k = (int)ac_used++;
                if (k >= 0) { ac_key[k] = key; ac_in[k] = h; ac_len[k] = n; for (uint32_t i = 0; i <= m; i++) ac_out[k][i] = out[i]; }
            }
        }
        sio_st[3]++;
    }
    sio_st[1] += n; if (tm) sio_st[4] += (get_us_clock() - t) * (RECORDING ? 16u : 1u); sio_st[0]++;
}
static void FAST cmos_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    if (!RECORDING || !CR_DBGKIT) { cmos_hook_body(regs, stack, pc); return; }   /* UK6: mereni jen s debug kitem */
    const uint32_t mul = 16u;   /* K2: cas + diagnosticky hash jen kazde 16. volani za REC (citace ×16) */
    if (sio_st[5]++ & 15u) { cmos_hook_body(regs, stack, pc); return; }
    uint32_t key = regs[0] ^ 0x80000000u, t = get_us_clock();
    cmos_hook_body(regs, stack, pc);
    sio_st[9] += (get_us_clock() - t) * mul;
    { uint32_t n = 0, h = 2166136261u; uint16_t *b = (uint16_t *)regs[0];
      for (; b && *b != 0xFFFF && n < 256; b++, n++) h = (h ^ *b) * 16777619u;
      sio_st[6] += n * mul;
      for (int k = 0; k < 32; k++) { if (sio_key[k] == key) { if (sio_sum[k] == h) sio_st[7] += mul; else sio_st[8] += mul; sio_sum[k] = h; break; } if (!sio_key[k]) { sio_key[k] = key; sio_sum[k] = h; break; } } }
}

/* changing bits */
/* FX169 L2 (HLAVNI_POZNATEK_okno_STOP_START_crop_rec_per_par „kandidat L2“; FX168 [M] cely beh +150–230 us po prekladu crop_rec, user: 1x3 laggy):
 * C0F0815C (white level pro raw.c / lens.c mimo REC) se psal v reg_override_bits za KAZDY par engio listu (~76×/snimek, vsechny presety) — hodnota na paru nezavisi
 * ⇒ zapis jednou za hak engio_write (pred listem; Canon zapisy listu az po haku ⇒ konecny stav registru stejny, vzor L1 [M FX157 ABA]).
 * CZ1 (16.11.): jedine chovani (paka crop_l2 a zalozni per-par vetev testeru ABA pryc — archiv diag-archiv-2026-11-16). */
/* FX469 L4/L5 (01.11., vzor L3 [M FX467: H −0,32 ms]): zapis jen kdyz se stin (shamem_read, RAM) lisi od cile — kazdy EngDrvOutLV = MMIO cteni C0400008 + zapis + lvfix hak (~4,7 us).
 * L4 = crop_0815c (mimo REC, u KAZDEHO engio seznamu, vsechny presety); L5 = crop_pblk (za REC 1x3 nizke bity). [RC5: prepinac crop_lazy2 odstranen, vzdy lazy] */
/* RC5: rozhodnuto [M FX469 A/B 01.11. „1x3 tune“: paka 1 okno STOP→START 1x3 2814 us (115 s) vs 0 3027 us (173 s) = −213 us, CHYBA 0 vs 1 (-3 ×2 12 b), skip 98 %] ⇒ vzdy lazy. */
volatile int crop_lz_skip = 0, crop_lz_wr = 0;
static inline void lz_out(uint32_t reg, uint32_t val)
{
    if (shamem_read(reg) == val) { crop_lz_skip++; return; }
    crop_lz_wr++; EngDrvOutLV(reg, val);
}
static inline void crop_0815c(void)   /* FX469 L4: jednou za hak (engio_write_hook), zapis jen pri zmene stinu */
{
    if (!bitdepth) lz_out(0xc0f0815c, 0x2);
    if (OUTPUT_8BIT) lz_out(0xc0f0815c, 0x3);
    if (OUTPUT_9BIT) lz_out(0xc0f0815c, 0x4);
    if (OUTPUT_10BIT) lz_out(0xc0f0815c, 0x5);
    if (OUTPUT_12BIT) lz_out(0xc0f0815c, 0x6);
}
/* PUSH1 (29.10.) „Preview boost“ (snížení pushe C0F42744 za REC v 10/12 b) ODSTRANĚN 07.11. (FX534, user „potřebujeme ještě?“): pruhy 10/12 b opraveny
 * příčinou — Hivshd H Flat + zdvih černé (HLAVNI_POZNATEK_pruhy_nahled_10_12b_Flat 30.10.); nižší push je jen ztmavoval [M FX403]. Push = plný (dřív Auto). */
int crop_mood_pushdec(void) { return 0; }   /* export (weak) pro KONFIG lvfix (PUSH1 vždy 0) */
/* H2 (02.11.2026, memory research_2026_11_02_hdmi2): Crop mood → HDMI preview — 0 Native (= H1: na HDMI nativni Canon nahled, lvfix pasivni),
 * 1 Same as LCD (TEST: 1x3 FIRE i na HDMI, radky te2 HDMI pripravi lvfix; 1x1 dal Centre). lvfix volbu prevezme, az neni nic pripraveno
 * (po zapnuti fotaku / zmene Crop mood mimo 1x3) — HDMI radky vznikaji jen spolu s pripravou FIRE.
 * HV4 (05.11.2026, memory research_2026_11_05_hdmi_fit/R7_HDMI_PLNA_SIRKA.md): 2 Fill width = jako Same as LCD, ale orezy 1x3 (16:9, 2.39/2.35, 2.20, 2:1, UHD,
 * 25p) pres celou sirku HDMI 1920 (inst1 zmensi V a zvetsi H, okno 1920); Native ↔ 1/2 jen bez pripravy (restart), 1 ↔ 2 za behu (HV5: lvfix ctl_apply
 * prepise radek (1,0) v bezpecnem poradi, EEKO ho vezme pri bounce po zavreni menu). */
static CONFIG_INT("crop.hdmi2", cm_hdmi2, 2);   /* FX524: vychozi Fill width (dosud 0 Native ⇒ na ciste instalaci 1x3 na HDMI nedesqueezovane; research_2026_11_07_hdmi_rest K1) */
int crop_mood_hdmi2(void) { return cm_hdmi2; }   /* export (weak) pro lvfix */
static inline uint32_t push_dec(int base) { return 0x01010101u * (uint32_t)base; }   /* plný push po kanálech (PUSH1 Auto) */
/* PSH4 (19.11.2026, memory project_cerny_nahled_za_REC_nizke_bity_2026_11_19): jas nahledu pri analogovych bitech = push C0F42744 (+6/+5/+4/+2 EV).
 * Dosud jen PREPISEM zapisu Canonu (AeWb kazdy snimek); More hacks 2 (FX642, 16.11.) odpoji AeWb pred RECORDING ⇒ za REC zadny zapis ⇒ nahled 1x1/1x3
 * 8–10 b cerny [M fx636 6/0 svetlych, fx684–fx695 0/212]. PSH2/PSH3 (push uz pred RECORDING pres mlv_lite arm) = ERR70 hJpegMemSuite u 1. REC 10 b
 * [M FX696 + FX697 2/2, kontrola FX695 bez pushe 0/1] ⇒ ZPET: push JEN za RECORDING (jako do 16.11.), ale primym zapisem v tomto haku (synchronne,
 * pravidlo 7; vzor C0F08560 vyse), konec REC ⇒ jednou nativni hodnota Canonu (posledni zapis mimo REC). mlv_lite/ui beze zmeny (= FX694). */
volatile uint32_t crop_push_n = 0;   /* PSH4: REC s pushem (RAM citac; lvtest do logu „nahrad“) */
/* PSH6 (19.11.): 8 b push 6 ⇒ 7 (max registru 0..7, src/lv-img-engio.c ISO_PUSH_REGISTER_D5). [M FX699 1x3, Y LCD za REC / pred REC]: 14 b 1,0;
 * 12 b 0,91; 10 b 0,80; 9 b 0,86; 8 b 0,69 (0,60–0,75) ⇒ 8 b ve tmavsi scene pod prahem tmy (FX698 Y pred 12/16/27 ⇒ cerno). Ostatni hloubky beze zmeny. */
int crop_push_bits(void) { return !is_5D3 ? 0 : OUTPUT_8BIT ? 7 : OUTPUT_9BIT ? 5 : OUTPUT_10BIT ? 4 : OUTPUT_12BIT ? 2 : 0; }   /* push v EV (0 = bez analog. bitu) */
static uint32_t psh_nat = 0; static int psh_on = 0;   /* PSH4: posledni hodnota C0F42744 od Canonu mimo REC; push prave aktivni */
static inline uint32_t reg_override_bits(uint32_t reg, uint32_t old_val)
{

    /* only apply bit reducing while recording, not while idle */
    const int rec = RECORDING;
    if (reg == 0xC0F42744 && !rec) psh_nat = old_val;   /* PSH4: nativ Canonu (hodnota v seznamu, zadne cteni MMIO) */
    if (rec && is_5D3 && bitdepth)
    {
        /* BLK12 (28.10., HLAVNI_POZNATEK_cerveny_zavoj_12b_C0F08560): upstream zde psal 0x7F6 („black level issues with analog gain“) ⇒ v nahledu
         * za REC 1x3 cerveny zavoj (posun cerne × push C0F42744); nativni 0x800 [K ROM engio tabulky FF963454/FF963EDC/FF9657EC] = bez zavoje
         * [M FX373]. 1x1 presety (33K/CENTER_Z) registr nepisou nikdy. V tomto haku nic necist (bezi pro kazdy registr, ~12 000×/s za REC). */
        if (CROP_PRESET_MENU != CROP_PRESET_CENTER_Z && CROP_PRESET_MENU != CROP_PRESET_33K) *(volatile uint32_t*)0xC0F08560 = 0x800;

        /* correct liveview brightness: 8 b +7 EV (PSH6), 9 b +5, 10 b +4, 12 b +2 */
        const int b = crop_push_bits();
        if (b)
        {
            if (!psh_on) { psh_on = 1; crop_push_n++; }
            *(volatile uint32_t*)0xC0F42744 = push_dec(b);   /* PSH4: AeWb za REC odpojen (More hacks 2) ⇒ zapis sami, synchronne */
            if (reg == 0xC0F42744) return push_dec(b);
        }
    }
    else if (psh_on) { psh_on = 0; *(volatile uint32_t*)0xC0F42744 = psh_nat; }   /* PSH4: konec REC ⇒ nativ Canonu (jako prvni zapis AeWb do 16.11.) */
    
    
    /* white level C0F0815C pro raw.c / lens.c: FX169 L2 — jednou za hak v engio_write_hook (crop_0815c), ne za par */
    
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

/* OG3: registr casovace B (6014 = radku − 1) Crop mood 5.8K ZACHYCENY pri aplikaci presetu (update_patch_body = start LV / zoom; engio hak cte jen RAM),
 * 0 = puvodni vzorec presetu (stare Presets / 7.4 beze zmeny). */
static volatile int crop_og_b6014 = 0;
static int cm_og_brun(void);   /* OG3 (sekce Crop mood): registr B, na ktery cili Crop mood 5.8K (0 = jinak) */
static volatile int crop_og_h3d = 0;   /* FX679: posun HEAD3 5.8K ZACHYCENY pri aplikaci presetu (7.4 fps: −53 r.; 0 = puvodni preset) — hak cte jen RAM */
static int cm_og_h3d(void);   /* FX679 (sekce Crop mood) */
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
            
        case 0xC0F0713C:            /* FX679: 5.8K 7.4 fps HEAD3 = 6804 hi + 1 (0xF5D); jinak beze zmeny reg_override_HEAD34 (old + YRES_DELTA = 0xF92) */
            if (crop_og_h3d) return old_val + YRES_DELTA + delta_head3 + crop_og_h3d;
            break;
            
        case 0xC0F06014:
            if (crop_og_b6014) return (uint32_t)crop_og_b6014;   /* OG3: Crop mood 5.8K Frame rate 7.4 / 6 / 5 (jen RAM) */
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

/* FPS1 (29.10.2026, user: „3x3 Frame rate = seznam 23.976 / 25 / 40 / 45 / 48 / 50 / 59.94, vse v Canon 1080p 23.976; Canon menu na 720p ani 25/30p neprepinat“;
 * memory research_2026_10_29_hfrb/IMPLEMENTACE.md): tabulka = JEDINY zdroj 3x3 Frame rate — menu, casovace presetu, vyska zaznamu, export crop_mood_hfr, log lvfix.
 * id = ulozena hodnota crop.cm_hfr (0 a 1 = vyznam HFR1 ⇒ stary config plati beze zmeny, migrace netreba); poradi radku = poradi v menu (fps vzestupne).
 * Ne-nativni radek (a != 0) = crop_presets_5d3[14] (CROP_PRESET_mv1080_mv720p) s casovaci radku ZACHYCENEHO pri aplikaci presetu (cm_fr_run, update_patch_body
 * = start LV / zoom) ⇒ engio hak cte jen RAM (feedback engio hak: nic necist z MMIO). Geometrie (6804, CMOS, ADTG) nativni 1080p ⇒ nahled Canonu beze zmeny.
 * a/b = casovace jako default_timerA/B (registr + 1); h3/h4 = hodnota registru HEAD3 713C / HEAD4 7150.
 * 25: casovace NATIVNIHO Canon 1080p 25p — ROM tabulka casovani 0xFFEB5B26 (7 rezimu × radky: 0 = B, 3 = HEAD4, 6 = HEAD3) [K]: 25p B 2000 / HEAD4 0x527 / HEAD3 0x559;
 *     cteni tabulky overeno 24p: B 2275 / 0x527 / 0x55E = M0_0528011B 06.10. [M]. A 480 = 24e6 / (25 × 2000) (= crop_rec default_timerA[1], ML FPS override cesta).
 * 39 (driv 40): K2a FX721 — A 397 / B 1551 = 38,977 fps (HEAD3 0x51D / HEAD4 0x4C3 beze zmeny). Puvodni preset „mv1080p 40fps“ (B 1512) mel ve 3x3 LV HeadError
 * SMO FIFO (pozdni START, 258 HE/min) ⇒ FX720 ABAB [M]: B 1551 HE 0, preskoky 5,5 → 0 %, pyramida 0,60 → 0, nahled 16/16 cisty, REC 80/80 cisty, m +627 us.
 * Kratsi radek (K-D) mrtvy (DEAD END #56). Memory: project_40p_FX720_K2a_vysledek_2026_11_23. Zapisy bit po bitu jako FX387. */
typedef struct { int id, fps1k; const char * lbl; int a, b, h3, h4, h, r, dev, cp7, h7; } cm_fr_t;   /* cp7/h7: puvodni preset v Canon 720p (crop_presets_5d3[cp7], zaznam 1920 x h7) */
/* HFR60 (02.11.2026, memory research_2026_11_02_hfr60/SYNTEZA.md, /ml_5d/analysis_hfr60): 45 / 48 / 50 / 59.94 v Canon 1080p = KRATSI CTENI (r = 6804 hi)
 * + koherentni ZMENSENA sada developu (dev = vyska developu) — r 0 / dev 0 = nativni geometrie (radky 23.976 / 25 / 40 beze zmeny).
 * Vztahy (vse mereno na nativu / FIRE, zadny tip): SSLT = dev + 6 (32 × k, B1510), 08184 = SSLT + 37 (FX50), HEAD4 = 08184 + 2 (B1502),
 * HEAD3 = B − 203 (okno H3→VD jako 40p) >= 08184 + 43 (FIRE h3_off), r = HEAD3 + 11 (40p) nebo presne zaznam + 29 (48p).
 * Per-snimkove klice (pair listy) pise tento hak (crop_hfr_key), init cast (SSLT stin, slot SSDEV, te2 LCD, okno histogramu, EngDrvOut/EDO) lvfix
 * (hfr_* v lvfix.c). Cteni senzoru nahore (CMOS[1] nativ) ⇒ obraz = hornich r radku 3x3 pole (centrovani = dalsi krok s merenim). */
static const cm_fr_t cm_frt[] = {
    { 0, 23976, "23.976",   0,    0,     0,     0, 1280,     0,    0 },   /* nativ Canon 1080p 23.976 (crop_rec OFF) */
    { 2, 25000, "25",     480, 2000, 0x559, 0x527, 1280,     0,    0 },   /* FPS1: casovace nativniho Canon 25p */
    { 1, 38977, "39",     397, 1551, 0x51D, 0x4C3, 1280,     0,    0 },   /* K2a (FX721; user 23.11.: v1.0 „39 fps“): B 1512 → 1551 = rezerva STARTu +0,63 ms ⇒ HeadError 0 [M FX720] */
    { 3, 45000, "45",     401, 1330, 0x467, 0x427, 1080, 0x472, 1018, 6, 1080 },   /* HFR60: 08184 0x425, SSLT 1024, LCD 720×381 [E], mlv_lite 16:9 */
    { 4, 48000, "48",     400, 1250, 0x417, 0x3E7, 1024, 0x41D,  954, 7, 1040 },   /* HFR60: 08184 0x3E5, SSLT  960, LCD 720×357 [E], 1.85:1 ⇒ clamp 1024 */
    { 5, 50000, "50",     400, 1200, 0x3E5, 0x3A7,  960, 0x3F0,  890, 8,  960 },   /* HFR60: 08184 0x3A5, SSLT  896, LCD 720×333 [E], 2:1 */
    { 6, 59940, "59.94",  400, 1001, 0x31E, 0x2E7,  768, 0x329,  698, 9,  800 },   /* HFR60: 08184 0x2E5, SSLT  704, LCD 720×261 [E], 2.50:1 */
};
#define CM_FR_P84(r) ((uint32_t)(r)->dev + 6u + 37u)   /* 08184 radku HFR60 (SSLT + 37) */
#define CM_FR_N  ((int)(sizeof(cm_frt) / sizeof(cm_frt[0])))
#define CM_FR_40 2   /* radek 3x3 39 fps (K2a; driv 40p = stary preset Presets „mv1080p 40fps“, cm_mode 0) a pojistka (nikdy radek s a = 0 do haku) */
/* v1.0 (user 04.11.2026: „schovat jen nove polozky, v Crop mood portnout vse ze stareho menu“): radky 45 / 48 / 50 / 59.94 z configu = PUVODNI presety
 * 3x3_1X_45p..60p (crop_presets_5d3[cp7], Canon 1280x720 50/60, zaznam 1920 x h7 = max_resolutions 50/60p); nova cesta HFR60 v Canon 1080p (dev) jen pro
 * lvtest T2 „3x3 HFR“ (cm_play_fr) — TEST_V10 B [M]: 40p 88× Compression error -3 (ch4 nedobehl 167/419 sn.), 45+ brana nespustila (memory
 * project_test_TEST_V10_cast_B_2026_11_04). 39 = K2a (FX721; driv 40 = puvodni „mv1080p 40fps“). */
static const cm_fr_t * volatile cm_fr_run = &cm_frt[CM_FR_40];   /* radek bezici v presetu 14 — zachyti update_patch_body pri aplikaci */
static volatile int cm_fr_latch_n = 0;                           /* FPS1: pocet zachyceni (log) */
/* HFR60: export (weak) pro lvfix — bezici radek se zmensenou sadou (dev << 16 | r6804hi), 0 = zadny. Nastavuje update_patch() spolu s presetem
 * (= start LV / zoom), ⇒ init hooky lvfix (SSLT stin, slot SSDEV, EngDrvOut/EDO) a tento hak se nerozejdou. */
volatile uint32_t crop_hfr_run = 0;
static volatile uint32_t cm_hk_sub = 0, cm_hk_x4 = 0, cm_fr_fb = 0;   /* HFR60: substituci klicu v pair listech / vynucenych zapisu 4 registru / pojistka (radek dev zachycen bez te2 ⇒ radek CM_FR_40 = 39 fps K2a) — log lvfix */
extern volatile uint32_t __attribute__((weak)) lvfix_te2h;   /* HFR60: lvfix — dev, pro ktery jsou te2 LCD + okno histogramu pripraveny (0 = nativ) */
/* HFR60: HODNOTOVE KLICE (jako lvfix FIRE: nativni hodnota 1080p ⇒ hodnota radku; nase hodnoty klic nesplni ⇒ zadna smycka).
 * hi16 PSET 0x524..0x961 (nativ 0x525 i zbytek 1x3 v teze relaci), x4 08B6C 0x51E / 2E03C 0x51D, DSET pasmo 0x500..0x510 (Preview_V + 7..10).
 * one = 1: navic casovace a HEAD3/HEAD4 z NATIVNICH hodnot 24p [M M0 0528011B: 6008 0x01B701B7, 6014 0x8E2, 713C 0x55E, 7150 0x527] —
 * jen pro jednotlive zapisy EngDrvOut/EDO pri initu (lvfix); v pair listech je pise reg_override_mv1080_mv720p bez podminky (jako 40p). */
static uint32_t cm_hfr_key(const cm_fr_t * r, uint32_t reg, uint32_t v, int one)
{
    const uint32_t hi = v >> 16, lo = v & 0xFFFFu, p84 = CM_FR_P84(r);
    switch (reg)
    {
        case 0xC0F06804: return v == 0x0528011Bu ? (((uint32_t)r->r << 16) | 0x11Bu) : v;
        case 0xC0F08184: return (v >= 0x524u && v <= 0x961u) ? p84 : v;
        case 0xC0F37A70: case 0xC0F37B8C: case 0xC0F37AD0: case 0xC0F2E02C: case 0xC0F08548:
        case 0xC0F08B64: case 0xC0F080B0: case 0xC0F38024: case 0xC0F383DC:
            return (hi >= 0x524u && hi <= 0x961u) ? ((p84 << 16) | lo) : v;
        case 0xC0F08B6C: return hi == 0x51Eu ? (((p84 - 7u) << 16) | lo) : v;
        case 0xC0F2E03C: return hi == 0x51Du ? (((p84 - 8u) << 16) | lo) : v;
        case 0xC0F38070: case 0xC0F38080: case 0xC0F38094: case 0xC0F42014: case 0xC0F4204C:
            return (hi >= 0x500u && hi <= 0x510u) ? (((hi + (uint32_t)r->dev + 4u - 1278u) << 16) | lo) : v;
        case 0xC0F06014: return (one && v == 0x8E2u) ? (uint32_t)(r->b - 1) : v;
        case 0xC0F06008: case 0xC0F0600C: return (one && v == 0x01B701B7u) ? (uint32_t)(r->a - 1) * 0x10001u : v;
        case 0xC0F06010: return (one && v == 0x1B7u) ? (uint32_t)(r->a - 1) : v;
        case 0xC0F0713C: return (one && v == 0x55Eu) ? (uint32_t)r->h3 : v;
        case 0xC0F07150: return (one && v == 0x527u) ? (uint32_t)r->h4 : v;
    }
    return v;
}
/* HFR60: export (weak) pro lvfix — jednotlive zapisy EngDrvOut / bloky EDO pri initu (mimo REC); radek = bezici (cm_fr_run), bez nej nic */
uint32_t crop_hfr_key(uint32_t reg, uint32_t v)
{
    const cm_fr_t * r = cm_fr_run;
    return (crop_hfr_run && r->dev) ? cm_hfr_key(r, reg, v, 1) : v;
}
/* HFR60 (B1507/B1508 FIRE [M]): 08B64 / 37AD0 / 08B6C / 2E03C Canon zapise jen pri 1. startu LV, pri re-initu zoomem uz ne ⇒ zapsat je sami PRESNE
 * pri pruchodu seznamu rezimu (synchronne s initem Canonu, pravidlo 7) — MMIO + Canonuv stin ((reg & 0x3FFFF) | MEM(0x29B7C + 8)) jako EngDrvOut.
 * Bez cteni HW (feedback engio hak): lo16 = nativni [M M0 0528011B: 08B64/37AD0 0x0207, 08B6C 0x0024, 2E03C 0x0204]. */
static void cm_hfr_x4(const cm_fr_t * r)
{
    const uint32_t sb = MEM(0x00029B7Cu + 8u), p84 = CM_FR_P84(r);
    if (!sb) return;
    static const uint32_t rr[4] = { 0xC0F08B64u, 0xC0F37AD0u, 0xC0F08B6Cu, 0xC0F2E03Cu }, off[4] = { 0u, 0u, 7u, 8u }, lo[4] = { 0x0207u, 0x0207u, 0x0024u, 0x0204u };
    for (int k = 0; k < 4; k++) {
        const uint32_t nv = ((p84 - off[k]) << 16) | lo[k];
        *(volatile uint32_t *)rr[k] = nv;
        *(volatile uint32_t *)((rr[k] & 0x3FFFFu) | sb) = nv;
    }
    cm_hk_x4++;
}

static inline uint32_t reg_override_mv1080_mv720p(uint32_t reg, uint32_t old_val)
{
    const cm_fr_t * r = cm_fr_run;   /* FPS1: casovace radku Frame rate (40p = drivejsi konstanty 0x5E7 / 0x18C018C / 0x18C / 0x51D / 0x4C3) */
    if (r->dev) { const uint32_t n = cm_hfr_key(r, reg, old_val, 0); if (n != old_val) { cm_hk_sub++; return n; } }   /* HFR60: zmensena sada (jen radky 45–59.94) */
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

/* CZ11 (17.10., user „zkus C“; lvfix FX209/210 [M]: v nahledu 3.5K prijde ML slurp (prezbrojeni ch4) 3,0–3,9 ms po STOP, proud dalsiho snimku startuje uz ~3,0–3,4 ms
 * (po HEAD3 0x700 jen 163 r. do konce snimku; 3.3K 223 r.) ⇒ snimek bez zacatku = sum/blikani): v 3.5K Fast/Full (sady 1795/1799) cist o crop_cz_cut radku mene
 * (6804 hi + HEAD3 713C 0x700 → 0x6C4 ⇒ RAW 1790 → 1730 r., max zaznam 1670 r.) ⇒ 223 r. po HEAD3 jako 3.3K. Paka RAM, 0 = FX211.
 * CZ12 (17.10., user „sjednotit“): plati pro cely CENTER_Z (i Preview Centre) ⇒ zaznam 3.5K nezavisi na volbe Preview (Centre drive 1790 r., zaznam o 30 r. niz). */
const int crop_cz_cut = 60;   /* UK24: konstanta */
static inline int cz_cut(void) { return crop_cz_cut > 0 && crop_cz_cut <= 120 ? (crop_cz_cut & ~1) : 0; }   /* vola jen reg_override_zoom_fps (= CENTER_Z) */
/* FX244 (lvfix FX241/242 [M]: za REC s nahledem slurp ML 2,6–3,9 ms, 3.3K potrebovala blanking 6,8 ms): 3.5K Full REC (sada 1803) cte o crop_35k_cut r. mene NAVIC ke CZ12
 * (HEAD3 0x6C4 → 0x674 ⇒ RAW 1650 r., blanking 223 + 80 = 303 r. × 21,33 us = 6,5 ms, proud ~6,0–6,4 ms po STOP). Zaznam 2.35 (r. 146..1643) zustava na miste: cut <= 86,
 * mlv_lite pricte cut/2 (crop_rec_ycut). Paka RAM, 0 = jako 1799. */
extern int crop_x5_w;   /* definice nize (sada Crop mood) */
const int crop_35k_cut = 70;   /* FX245: 80 → 70 — FX244 [M] 2.35 cerveny proužek dole (DEV 318–319 = RAW 1650..1659 za koncem cteni 1650 r.); 70 ⇒ RAW 1660, DEV 319 platny, blanking 293 r. = 6,25 ms */
static inline int c35_cut(void) { return (crop_35k_cut > 0 && crop_35k_cut <= 86 && (crop_x5_w == 1803 || crop_c35t)) ? (crop_35k_cut & ~1) : 0; }   /* C220: + cela 3.5K rodina u 3.5K 2.20 */
/* X0 (29.10., user „UHD bychom jeste mohli ve v1“; memory research_2026_10_17_4k §1/§4 X0, research_2026_10_29_uhd/IMPLEMENTACE.md): sirsi / vyssi CENTER_Z v x5 = RECON.
 * Koherentni sada VSTUPU cteni (pravidlo 8): sirka 6804 lo, vyska 6804 hi = HEAD3, casovac A (radek) ≥ W/8 + 44 [K/M 33K/CZ], B pro 23,976, CMOS[1] svisle okno, CMOS[2] vodorovny zacatek
 * (~112 px/krok, x1 1:1 presety UHD 0x08E / 4K 0x07E / 3K 0x0BE [K]), IN-A 38024 = delka radku proudu (W/4 − 1, jako 33K 0x357 [M]) + okno nahledu x5 vystredene na zaznam.
 * Overhead B − hi = 163 r. (CENTER_Z 24p [M M0 06.10.]); 3K vys. 252 r. Varianta = crop_czw (0 = 3.5K beze zmeny; aplikovano pred restartem LV jako crop_x5_w).
 * Zaznam (mlv_lite: max_res_x = floor8(W − 2) − 152, max_res_y = hi − 62): UHD 3840×1536 (U1), 4K 4096×1510, 3K 3072×1920. Nahled jen Centre (nativni x5 stred 1:1). */
static void czw_win_write(void)   /* jen z engio_write_hook (synchronne se seznamem rezimu, pravidlo 7); nic necte z HW */
{
    const czw_t *c = czw_cur();
    if (!c || !crop_czw_ina || (crop_x5_w && lv_dispsize != 10)) return;   /* X0F1: se sadou Full (x5) pise IN-A (lean) + okno sady x5_win_write */
    EngDrvOutLV(0xC0F38024, (0x563u << 16) | c->ina);   /* IN-A = W × 1380 (vyska prepro nativni 08184 0x563) */
    if (lv_dispsize == 5) {   /* x10 (lupa): okno Canonu (F10 lekce: sada okna v x10 = pink) */
        EngDrvOutLV(0xc0f383d4, ((0x8000u + c->wy1) << 16) | (0x8000u + c->wx1));
        EngDrvOutLV(0xc0f383dc, ((0x8000u + c->wy1 + 792u) << 16) | (0x8000u + c->wx1 + 299u));
    }
    crop_czw_n++;
}
static uint32_t x0_top_6800(uint32_t old_val);   /* X0F2: OB posun X0 Full (definice u crop_33k_top) */
static inline uint32_t reg_override_zoom_fps(uint32_t reg, uint32_t old_val)
{
    {   const czw_t *c = czw_cur();   /* X0 */
        if (c) {
            if (reg == 0xC0F06800) return x0_top_6800(old_val);   /* X0F2: zacatek zachytavani o N r. horniho OB niz (jen sada Full) */
            if (reg == 0xC0F06804) return ((uint32_t)c->hi << 16) | c->lo;
            if (reg == 0xC0F0713c) return c->hi;   /* HEAD3 = vyska cteni */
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
            return ((video_mode_fps == 25) ?  0x6b001eb + reg_6804_width + (reg_6804_height << 16): 0x70001eb + reg_6804_width + (reg_6804_height << 16)) - ((uint32_t)(cz_cut() + c35_cut()) << 16);   /* CZ11; FX244 */
            
        case 0xC0F0713c:
            return ((video_mode_fps == 25) ? 0x6b0 + reg_713c: 0x700 + reg_713c) - (uint32_t)(cz_cut() + c35_cut());   /* CZ11: HEAD3 = vyska cteni (jako 6804); FX244 */
    }
     
    return reg_override_fps_nocheck(reg, timerA, timerB, old_val);
}


int crop_x5_w = 0, crop_x5_w_req = 0;
volatile int crop_x5_h169 = 0, crop_x5_h169_req = 0;   /* HALF2b: Half 1637 ve 3.3K 16:9 (HALF5: crop_x5_rec_req = 3264x1836 jen pro ramovani x5rc; k5_cut 0) ⇒ OB50 (i mimo REC: bez nej mozaika [M FX537 V1 cely 1/263 vs FX535 s OB50 cisto]) + lvfix REC bez nahledu; _req = volba, bez _req = aplikovano */
int crop_x5_rec = 0, crop_x5_rec_req = 0;   /* FX193 PRESNE NAHLEDY: w<<16 | h zaznamu 1x1 presetu (lvfix orez LCD te2 na zaznam), 0 = beze zmeny (3.3K 16:9 Fast 1635 / Full O4 1639); _req = volba, bez _req = aplikovano pred restartem LV */   /* X5T1: aplikovana / pozadovana sirka developu 3.3K (0 = nativ), cte lvfix — viz Crop mood */
int crop_x5_phase = 0;   /* X5T8b: faze strídani dlazdic 0..3 (zive, RAM); menu smazano u13c 07.11., cte lvfix (weak) */
/* ═══ FX157 (x5t50, 14.10.2026) L1 — memory research_2026_10_14_okno_zpomaleni/SYNTEZA.md ═══
 * [K] zapisy okna 383D4/383DC/38024 nezavisi na paru, ale bezely PRO KAZDY PAR kazdeho listu (3 × EngDrvOutLV, kazde i pres trampolinu lvfix)
 * ⇒ ~228 volani v okne STOP→START; [M fit 17 useku r 0,99] FX156: +1,3 us na kazde (rozlozeni kodu) ⇒ okno +450 us, nativ RAW posun, a1 DeadLine.
 * Zapis jednou za volani haku engio_write (pred listem, Canon mezi pary nic nespousti ⇒ stejny konecny stav registru) — natrvalo od FX168.
 * Citace: crop_edo_n1 (zapis za hak), crop_edo_skip (vynechane zapisy za par). */
volatile int crop_edo_n1 = 0, crop_edo_skip = 0;
/* FX161 (memory research_2026_10_14_vyska_a1/SYNTEZA.md §2 B): paka IN-A 38024 (0 = nativ 0x05630357 + reg_8024) — nastavuje JEN tester lvfix v kroku a1
 * (po 1. snimku a1, nula pred Pause/Resume) ⇒ vstup IN-A jen y2 + 3 radku (V624 0x02980357, V608 0x02880357). Mimo krok testeru vzdy 0. */
volatile int crop_x5_8024 = 0;
/* FX162 (FX161_VYSLEDEK H_TAIL vs H_EARLY): TEST y1 okna sady vysky 1634/1635 (0 = 30; jen sude, okno cele do 1346 jako 1632) — nastavuje JEN tester lvfix pred restartem LV. */
volatile int crop_x5_hy1 = 0;
/* FX168 I1 (memory research_2026_10_15_integrace_a1 R2 §7, FX166 [M] P1S): okno a1 nahore (y1 30) — nastavuje JEN lvfix (hak STOP listu x5 / tester); 0 = zive okno sady 1634/1635
 * y1 554 (vychozi; drive 0 = y1 30 ⇒ SMO FIFO zive [M FX161–163]; y1 554 SMO FIFO 0 [M FX164B–FX167 Z2/Z8]). Za REC vzdy zive (pojistka v x5_win_write).
 * crop_a1_hold / crop_a1_live = rozhrani pro automat lvfix (FX170 I2): crop_a1_hold 1 = a1 nespoustet / zastavit (od otevreni ML menu do konce zoom bounce po jeho zavreni
 * (polling lv_dirty) a pred kazdym restartem LV / zoomem crop_rec); crop_a1_live 1 = lvfix prave smeruje HW cestu a1. Hold vychozi 1: po startu prijde zoom bounce lv_dirty (CM9). */
volatile int crop_x5_a1win = 0, crop_a1_hold = 1, crop_a1_live = 0;
volatile int crop_x5_a1rec = 0;   /* FX232 R5 (lvfix): a1 bezi i za REC ⇒ okno a1 (y 30) i za REC */
/* FX178 (user 16.10.): crop_zm = rezim zoomu z celeho zaberu (nativni Canon 5× / 10×, sada 0, indikator zoomu videt) — od lupy v celem zaberu (lvfix crop_zm_req) do navratu
 * pres x1; crop_menu_run 1 = a1 bezi i pod ML menu (zadny hold pri otevreni) a po zavreni menu v 1x1 bez zmeny zadny zoom bounce (jako 1x3 FIRE). Citace crop_zm_n/t, crop_nb_n. */
volatile int crop_zm = 0, crop_zm_req = 0, crop_zm_n = 0, crop_zm_t = 0, crop_menu_run = 1, crop_nb_n = 0, crop_zm_done = 0, crop_zm_xreq = 0, crop_zm_xn = 0, crop_zm_xt = 0;   /* FX180: crop_zm_xreq = lupa v 10× (lvfix) ⇒ rovnou 10× → 5× */
/* FX508: 720p presety (3x3_1X 45p..60p, mv720p) — po zavreni ML menu bez zmeny zadny bounce (cm_720_nb = runtime paka, vychozi 1);
 * citace pro log R10 v lvfix: crop_nb7_n = bounce vynechan, crop_b7_n = bounce proveden */
extern volatile int kib_menu_hdmi_fit;   /* jadro KIB MF1 (menu.c), 5D3_123.sym */
volatile int __attribute__((used, section(".data"))) cm_720_nb = 1;
volatile int crop_nb7_n = 0, crop_b7_n = 0;
static int cm_is_720p(int p)
{
    return p == CROP_PRESET_3x3_1X || p == CROP_PRESET_3x3_1X_45p || p == CROP_PRESET_3x3_1X_48p || p == CROP_PRESET_3x3_1X_50p || p == CROP_PRESET_3x3_1X_60p;
}
static int zi_go = 0, zi_go_t = 0;   /* FX180: zi smi patchovat i v x10 (tesne pred 10× → 5×), do videneho x5 / 1,5 s */   /* FX179: crop_zm_done = ms konce obsluhy zadosti */
extern volatile uint32_t __attribute__((weak)) lvfix_te2rec;   /* FX193: lvfix — geometrie zaznamu, pro kterou jsou te2 radky */
extern volatile uint32_t __attribute__((weak)) lvfix_te2w;   /* lvfix: sirka, pro kterou jsou prave te2 radky x5 (0 = nativ) */
extern volatile uint32_t __attribute__((weak)) lvfix_te2m;   /* 25x: lvfix — rezim 1x3, pro ktery jsou te2 radky LCD (0 = 24p, 1 = 25x cteni 2296 r.) */
int crop_mood_hfr(int cfg);
static int cm_hfr_te2_wait(void) { return &lvfix_te2h && lvfix_te2h != (uint32_t)crop_mood_hfr(5); }   /* HFR60: te2 pred re-initem (jako 25x / X5T1) */
extern volatile uint32_t __attribute__((weak)) lvfix_c169;      /* C169: lvfix — te2 + patch + okno pro 3x3 16:9 pripravene (0 = nativ) */
extern volatile uint32_t __attribute__((weak)) lvfix_c169_ok;   /* C169: lvfix ho umi (LV fix ON, EEKO patch, bez HDMI / AV / pojistky) */
int crop_mood_c169(void);
static int cm_c169_wait(void) { return &lvfix_c169 && &lvfix_c169_ok && lvfix_c169 != (uint32_t)(crop_mood_c169() && lvfix_c169_ok); }   /* C169: te2 + patch pred re-initem (jako HFR60) */
static int p25_te2_wait(void) { return &lvfix_te2m && crop_preset_index == 1 && lvfix_te2m != 0xFFu && lvfix_te2m != 0u; }   /* 25x: te2 1x3 pripravene pro JINY rezim 1x3 nez 24p (0 = lm_1x3_24; RC13c: 1x3 25p uz neni); nepripravene (0xFF, z 3x3) resi PL82 jako dosud */
extern volatile uint32_t __attribute__((weak)) lvfix_ext;    /* HDMI H1 (lvfix): != 0 ⇒ externi vystup (HDMI / AV) — lvfix pasivni, nahled nativni */
extern volatile uint32_t __attribute__((weak)) lvfix_h2;     /* HDMI H2 (lvfix): 1 = na HDMI bezi FIRE 1x3 (Crop mood → HDMI preview: Same as LCD) */
/* HP1 (04.11.2026, TEST_V10 D zamrz s HDMI pri startu v 1x1; memory research_2026_11_04_hdmi_ochrana): sada x5 (X5T1/O4/K5/K9 + okno SSLT x5_win_write) jen na
 * OVERENEM LCD — lvfix_out_lcd() = radek te2, ktery Canon prave pouziva (1 LCD, 0 externi, -1 neovereno: po zapnuti pred 1. ctenim x1, po udalosti vystupu).
 * Jinak Centre (nativni x5) — tataz koherentni sada jako lupa crop_zm. Bez lvfix (slaby symbol) jako driv. Volba (_req) zustava, prepocita ji cm_sync. */
extern int __attribute__((weak)) lvfix_out_lcd(void);
extern int __attribute__((weak)) lvfix_x5h_ok(uint32_t set, uint32_t rec);   /* X5H (lvfix, Debug → 1x1 Full on HDMI): sada smi na overenem HDMI 1080 (platno X5H-A) */
static int cm_x5h(void) { return &lvfix_x5h_ok && crop_x5_w_req && lvfix_x5h_ok((uint32_t)crop_x5_w_req, (uint32_t)crop_x5_rec_req); }
static int cm_x5_rej = 0;   /* HP2: 1 = pozadovanou sadu 1x1 odmitl vystup (cm_sync), 0 = zadna / volba usera */
volatile int crop_hp_defer = 0, crop_hp_centre = 0;   /* HP1: citace (lvfix radek HP1) — vstup do x5 odlozen / sada → Centre */
static int cm_x5_commit(void)
{
    const int o = &lvfix_out_lcd ? lvfix_out_lcd() : 1;
    const int ok = (o > 0 && !(&lvfix_ext && lvfix_ext)) || cm_x5h();   /* X5H: + overene HDMI 1080 se sadou X5H */
    {   static int ref = 0; const int r = !ok && crop_x5_w_req; if (r && !ref) crop_hp_centre++; ref = r; }   /* epizody odmitnuti (ne kazdy polling) */
    crop_x5_w = ok ? crop_x5_w_req : 0; crop_x5_rec = ok ? crop_x5_rec_req : 0; crop_p25 = crop_p25_req; crop_czw = crop_czw_req; crop_c35t = crop_c35t_req;   /* C220: cteni i v Centre / na HDMI (ramovani zaznamu) */
    crop_x5_h169 = (ok && crop_x5_w == 1637) ? crop_x5_h169_req : 0;   /* HALF1 */
    return o;
}
static int cm_lvd_menu = 0;   /* FX178: lv_dirty nastavil otevreny ML menu (ne start LV) */
static void cm_a1_off(void)   /* FX170: a1 (lvfix) zastavit pred restartem LV / zoomem — hold 1 (lvfix STOP do ~100 ms + dobehnuti snimku), cekat <= 400 ms na crop_a1_live 0 */
{
    crop_a1_hold = 1;
    for (int i = 0; i < 40 && crop_a1_live; i++) msleep(10);
}
/* FX171 F10 (memory research_2026_10_15_x10_pink/SYNTEZA.md H_WIN): v x10 je cela cesta Canon nativni x10 (DSET 38070 0x0317012a, mcfg 1196×792, SSLT 1168×784,
 * develop 1152×768 [M M0 x10 FX170 = nativ x10 FX21]), ale x5_win_write psala okno sady (1635: x 14..433 = 1676 px, y 554..1186 = 632 r.) ⇒ pink noise [M user FX170].
 * crop_f10 1 (vychozi) = pri lv_dispsize 10 okno X5C1 (x 297..596, y 554..1346 = nativni „3.3K 16:9“, sedi na x10 DSET); vse ostatni (x5, prechod ds 1 → 5 pri initu)
 * beze zmeny = sada jako FX170 (hradlo „== 10“, ne „!= 5“: init x5 nesmi dostat X5C1, kdyby prop lv_dispsize prisel az po 1. listu). 0 = puvodni chovani.
 * Citac: crop_x5_wn10 = haky v x10 s potlacenou sadou (lvfix BOOTFIX „FX171 F10 x10“: predikce = vsechny haky 33K v x10, tj. Δwn10 == Δcrop_edo_n1 > 0). */
const int crop_f10 = 1;   /* UK24: konstanta */
volatile int crop_x5_wn10 = 0;
/* FX467 X5W1 (01.11., HLAVNI_POZNATEK_okno_STOP_START_crop_rec_per_par: zapisy okna v haku stoji cas okna; L1 −340 us, L2 −148 us): x5_win_write bezi u KAZDEHO engio seznamu
 * (~400/snimek) a dela 3× EngDrvOutLV = MMIO cteni C0400008 + zapis + trampolina lvfix _EngDrvOut haku. ISO 2000 pridava ~42 seznamu/snimek [M agent x5pink]. Paka L3: za REC zapsat
 * jen kdyz stin (shamem_read = RAM, FF290D1C [R agent]) != cil. [RC4: ABA odstraneno, lazy vzdy] Test ABA FX467: crop_x5w_ab 1 ⇒ liche klipy lazy, sude eager; citace do lvfix R0 radku. Mimo REC beze zmeny. */
/* RC4: rozhodnuto [M FX467 ABA 01.11.: lazy H 3,84 ms / 0 neuplnych (6 klipu), eager 4,16 ms / 28 (5), skip 100 % — Canon okno za REC neprepisuje] ⇒ za REC vzdy lazy. */
volatile int crop_x5w_skip = 0, crop_x5w_wr = 0, crop_x5w_recn = 0;
static inline void x5w_out(uint32_t reg, uint32_t val)
{
    if (RECORDING) { if (shamem_read(reg) == val) { crop_x5w_skip++; return; } crop_x5w_wr++; }
    EngDrvOutLV(reg, val);
}
static void x5_win_write(void)
{
    const int c8024 = crop_x5_8024;   /* HL1: IN-A W a okno x z jednoho cteni (lvfix meni crop_x5_8024 ve STOP) */
    int ws = crop_x5_w;   /* FX171 F10: sirka sady pro okno (0 = X5C1) */
    if (ws && crop_f10 && lv_dispsize == 10) { ws = 0; crop_x5_wn10++; }
    {   /* X5T1: okno = P10 = W_dev + 44 sirokeho (Canon x5: 1152 + 44 = 1196 = 299·4), stred sloupec 1784 (W_SET §2) */
        int x1 = 297, x2 = 596;
        int xw = (ws >= 3274 && ws <= 3288) ? 3264 : ws;   /* X5T14 V0a: plna pyramida (cte celych 3264) */   /* X5T13 T-A: cte celych 3264 (develop zmensi az za jadrem) ⇒ okno jako „3264“ (29..856) */
        if (xw >= 1904) { x1 = (1784 - (xw + 44) / 2) / 4; x2 = x1 + (xw + 44) / 4; }   /* 1904: 202..689 */
        if (x2 > 856) { x1 -= x2 - 856; x2 = 856; }   /* X5T2: konec cteni 3424 px (38024 lo 0x357) ⇒ 3264: 29..856, stred 14 px vlevo (W_SET) */
        if (ws == 3269) { x2 = 856; x1 = 856 - (1984 + 44) / 4; }   /* X5T8: prava dlazdice oknem (349..856 ·4 px = sloupce 1396..3424) */
        if (ws >= 3270 && ws <= 3273) { x1 = 29; x2 = 29 + (1984 + 44) / 4; }     /* X5T8b: leva dlazdice (lvfix engio hak strida s pravou) */
        if (ws == 1632) { x1 = 14; x2 = 14 + (1632 + 44) / 4; }   /* FX160 (zuzeni_sirky §4): sada 1632 — okno x 56..1732 IN-A px (s G8 = RAW 160..3415, bez G8 = RAW 80..1711) */
        if (ws == 1637 || ws == 1641) { x1 = 186; x2 = 705; }
        if (ws == 1907) { x1 = 258; x2 = 777; }   /* X0F4 UHD Half: IN-A W 4000 ⇒ RAW 1032..3107, vystup DEV 1054..3085 = stred zaznamu 152..3991 (−2 px; lvfix half/HALF.md) */
        if (ws == 1547) { x1 = 162; x2 = 681; }   /* X0F4 3K 1.60 Half: RAW 648..2723, DEV 670..2701 (zaznam 152..3223) */
        if (ws == 2027) { x1 = 290; x2 = 809; }   /* X0F5 4K Half bez lean (pojistka hl_off): IN-A W 4256 ⇒ DEV 1182..3213, vyrez cx 24 = RAW 1206..3189 (zaznam 152..4247, −2 px) */
        if ((ws == 1637 || ws == 1907 || ws == 1547 || ws == 2027) && (uint32_t)c8024 == 0x0563021Fu) { x1 = 18; x2 = 537; }   /* X0F4: + X0 Half (lvfix hl_c: start RD +960 / +576 px ⇒ tytez RAW sl.); X0F5: + 4K Half (+1088 px) */   /* HL1 (lvfix HL_W): vstup IN-A od RAW sl. 672 ⇒ okno o 672 px vlevo = tytez RAW sl. 744..2819 */   /* FX191: 2K (1641) = sirka Half */   /* FX181 Half: stred zaznamu (vystup = okno + 22 px ⇒ sl. 766..2797, 2032 + 44) */
        if (ws == 1634 || ws == 1635 || ws == 1636 || ws == 1639 || ws == 1643 || ws == 1649) { x1 = 14; x2 = 14 + (1632 + 44) / 4; }   /* FX237: + K5 1643; FX311: + K9 1649 */
        if (ws == 1905 || ws == 1909) { x1 = 13; x2 = 13 + (1952 + 44) / 4; }   /* X0F1: UHD Full — IN-A 52..2048 (/ml_5d/analysis_x0_full/ROWS.md §2.6) */
        if (ws == 1545 || ws == 1549) { x1 = 13; x2 = 13 + (1568 + 44) / 4; }   /* X0F1: 3K 1.60 Full — IN-A 52..1664 */
        if (ws == 2025 || ws == 2029 || ws == 2031) { x1 = 32; x2 = 32 + (1984 + 44) / 4; }   /* FX633: + 2031 (vodorovne = 2025) */   /* X0F5 4K Full / Full half — IN-A 128..2156, DEV <-> RAW 214..4181 (stred zaznamu −2 px; lvfix k4/ROWS_4K.md §1.1) */
        if (ws == 1795 || ws == 1799 || ws == 1803) { x1 = 13; x2 = 13 + (1792 + 44) / 4; }   /* FX244: + 1803 */   /* CZ3: 1799 (O4) = okno 1795 jako 1639 = 1635 */   /* CZ1 3.5K (CENTER_Z): IN-A 52..1888 = G8 cast 1872 px + 16 ≤ pad 22 (pravidlo 1635: 1732 vs 1712) [research_2026_10_16_35k_nahled §4] */   /* FX185: 1639 (O4) = okno 1636 */   /* FX172: 1636 (a1T) = okno 1635 */   /* FX161: sady vysky = sirka 1632 (okno x jako FX160) */
        int yh1 = 0x822A, yh2 = 0x8542;   /* CZ1: TEST posun X5L1t (crop_x5_dy) pryc */
        /* FX161 (vyska_a1 §1/§2): okno y 30..30+h+8 (V608 30..646 = 0x801E/0x8286, V624 30..662 = 0x801E/0x8296) — uz pri initu; zivy nahled = horni pas 1:1,
         * a1 (RD krok 3 z RAM, r0 −49 / −69) = okno r. 0 ↔ RAW 50 / 30 ⇒ cely zaznam. Senzor 1:1 v prepro 0..1379 ⇒ okno uvnitr; 38024 beze zmeny (paka B vyse). */
        if (ws == 1634 || ws == 1635 || ws == 1636 || ws == 1637 || ws == 1639 || ws == 1641 || ws == 1643 || ws == 1649 || ws == 1795 || ws == 1799 || ws == 1803 || cz_x0set(ws)) {   /* X0F1: + X0 Full (ROWS.md); X0F3: + Full half; X0F4: + Half (h 400 / 448); X0F5: + 4K (h 672 / 416 / 400) */   /* FX311: + K9 1649 (h 480, zive y1 520) */   /* FX244: + 3.5K Full REC h 704 (zive y1 554 ⇒ konec 1266) */   /* FX237: + K5 1643 (h 800, zive y1 520 mimo SMO FIFO) */   /* CZ3: + 3.5K Full h 1216 (zive y1 44 jako 1639 ⇒ konec 1268 < HEAD4 1336) */   /* CZ1: + 3.5K h 592 (zive y1 554 ⇒ konec 1154 < HEAD4 1336) */   /* FX191: + 2K h 1184 */   /* FX172: 1636 = vyska 1635 (V624); FX181: 1637 h 400; FX185: 1639 h 1280 */
            /* FX185 O4 (PLAN §1/§7): hh 1288 ⇒ a1 y 30..1318 (< HEAD4 1336), zive y1 44 (554 + 1288 > IN-A 1380; konec 1332 < HEAD4) — zive faze v zone SMO FIFO (FX163: y1 60/120 ⇒ ~24/s, LV zije) */
            int hh = (ws == 1634 ? 608 : ws == 1637 ? 400 : ws == 1639 ? 1280 : ws == 1641 ? 1184 : ws == 1643 ? 800 : ws == 1649 ? 480 : ws == 1795 ? 592 : ws == 1799 ? 1216 : ws == 1803 ? 704 : ws == 1905 ? 704 : ws == 1545 ? 832 : ws == 1909 ? 416 : ws == 1549 ? 512 : ws == 1907 ? 400 : ws == 1547 ? 448 : ws == 2025 ? 672 : ws == 2031 ? 512 : ws == 2029 ? 416 : ws == 2027 ? 400 : 624) + 8, y1 = (crop_x5_a1win && (!RECORDING || crop_x5_a1rec)) ? 30 : (crop_x5_hy1 > 30 && crop_x5_hy1 + hh <= 1346) ? (crop_x5_hy1 & ~1) : ((ws == 1639 || ws == 1799) ? 44 : (ws == 1643 || ws == 1649) ? 520 : ws == 1641 ? 144 : ws == 1545 ? 488 : 554);   /* FX191: 2K zive y1 144 (konec 1336 = HEAD4) */   /* FX168: a1 y1 30 (lvfix) / TEST y1 / zive 554 (drive 0 = 30) */
            yh1 = 0x8000 + y1; yh2 = yh1 + hh;
        }
            x5w_out(0xc0f383d4, ((uint32_t)yh1 << 16) + 0x8000 + x1 + reg_83d4);   /* y1 554, x1 297 (X5C1) */
            x5w_out(0xc0f383dc, ((uint32_t)yh2 << 16) + 0x8000 + x2 + reg_83dc);   /* y2 1346, x2 596 */
    }
    if (crop_preset == CROP_PRESET_CENTER_Z) { const czw_t *c = czw_cur(); x5w_out(0xC0F38024, c8024 ? (uint32_t)c8024 : c ? ((0x563u << 16) | c->ina) : 0x056303A7); }   /* X0F1: X0 se sadou Full = IN-A sirky cteni (jako czw_win_write) */   /* CZ1: CENTER_Z = nativni IN-A 3744 × 1380 [M M0 06.10.] (vstup = rozteč RAW 6552 B); FX244: O4-lean 1803 W 1920 (lvfix) */
    else
            x5w_out(0xC0F38024, c8024 ? (uint32_t)c8024 : (uint32_t)(0x5630357 + reg_8024));   /* FX161: paka B (jen krok a1 testeru) */
}
/* FX242 (lvfix FX241 [M] + HLAVNI_POZNATEK_35k_blikani_slurp_blanking): 3.3K blanking po HEAD3 jen 223 r. (4,39 ms ⇒ proud dalsiho snimku ~3,9 ms po STOP); za REC s nahledem
 * Full REC prijde slurp ML 2,6–5,4 ms ⇒ ch4 zacne uprostred proudu ⇒ posunuty RAW (mozaika), ch4 pri STOP kratky. Jako CZ11 ve 3.5K: v sade 1643 (Full REC) a zaznamu
 * <= 1400 r. (2.39/2.35) cist o crop_33k_cut radku mene (6804 hi + HEAD3) ⇒ blanking 223 + cut r. (120 ⇒ 6,8 ms). mlv_lite centruje zaznam na kratsi aktivni oblast
 * (o cut/2 r. vys). Paka RAM, 0 = beze zmeny. */
const int crop_33k_cut = 120;   /* UK24: konstanta */
/* FX302 R4 (memory research_2026_10_22_169_full_rec/R4_BLANKING.md): 3.3K 16:9 Full cte vsech 1896 r. (zaznam 60..1895) ⇒ mezera DAT mezi snimky jen 223 r. = 4,42 ms
 * (s nahledem za REC chybi ~1 ms, FX246/FX260 [M]). Ubrat NAHORE N radku horniho OB pruhu (x5: skip_top 60, raw.c:839) posunem ZACATKU zachytavani C0F06800 hi16 o N
 * (precedens a1ex reg_override_top_bar 0x1F0017 + skip_top 30 v 1:1 presetech) ⇒ zaznam 3264×1836 na tychz radcich senzoru, RAW 1896 − N r., mezera dat +N·19,67 us
 * (N 50 ⇒ 5,37 ms = overeny 3K 16:9 cut 50, FX267 [M]); konec cteni (6804/HEAD3/HEAD4) beze zmeny. Cerna mlv_lite = levy OB (raw.c:1733). Koherentne: raw_info skip_top 60 − N
 * (raw_info_update_cbr v x5), mlv_lite skip_y sam (top_margin), lvfix a1 r0 −N (crop_33k_top_ap), lvplay klade klip podle jeho skip_top (RAWI active_area.y1).
 * Jen 33K + sada 1643 + zaznam 3264×1836 a nativni 6800 0x00010017. Paka crop_33k_top (.data, N sude ≤ 58; 0 = FX301). crop_33k_top_ap = aplikovano pri poslednim initu LV. */
const int crop_33k_top = 50;   /* UK24: konstanta (export pro log lvfix/kitu) */
/* FX311 K9 (memory research_2026_10_22_lehci_full_rec/K9_FX311.md, R3_LEHCI_RD.md): 3.3K 16:9 Preview Full = sada 1649 (RD krok 9, blok 208 r., SSLT h 480) misto K5 1643
 * ⇒ RD nahledu ~37 % kratsi ⇒ komprese (T_c ~34,5 ms) dobehne pred dalsim STOP ⇒ a1 za REC skoro kazdy snimek. Nahled svisle mekci (204 DEV r. misto 366) i mimo REC
 * (sada jen pri initu LV). Prehravac klipu dal K5. Paka crop_k9 (.data, 0 = FX310 K5). */
const int crop_k9 = 1;   /* UK24: konstanta */
volatile int crop_33k_top_ap = 0;
/* FX319 H1 (memory research_2026_10_22_lehci_full_rec/FX317_VYSLEDEK.md; G3_CANON_CAS.md §3B) [R ROM 23.10.]: HEAD1 = VD (preruseni 0x6A, ISR FF4FA08C, VD CBR FF33F818).
 * Canon ho nastavi jen v SDRV_StartupDevice (FF340020 → RegisterHead1InterruptHandler FF4FA0B4, jediny volajici FF340060, radek 0; seznam 0x33BB8 pres engio_write)
 * — v seznamech rezimu x5 neni. OB50 posunul zacatek cteni (6800 hi) o N r., VD zustal na r. 0 ⇒ VD ≈ ISR ch4 + 4,27 ms padne do okna START → RD nahledu:
 * RD start po VD 4,8–5,2 ms, RD start presne na VD visi do ~16 ms ⇒ dalsi snimek prijde o radky = ruzovy v zaznamu [M FX315–FX317, 440 vzorku R5T].
 * Koherentne s 6800: HEAD1 = N (VD opet ~1 r. pred daty jako v nativu). Zapis synchronne v haku engio (pravidlo 7) se seznamem rezimu x5, kde se N aplikuje;
 * jiny rezim / x1 / preset OFF ⇒ zpet 0 (= Canon). Po vypinaci nic (lvfix_pwr_ev). Paka crop_33k_h1 (.data, 0 = FX317). */
const int crop_33k_h1 = 1;   /* UK24: konstanta */
volatile int crop_h1_cur = 0, crop_h1_set = 0, crop_h1_back = 0, crop_h1_skip = 0;
/* F1 (24.10., memory research_2026_10_24_aabb/ZPRAVA.md §1, §4): AABB v 1x3 FIRE = 2-cyklus DeadLine [R]: VD CBR FF16AB00 nastavi ctx+0x3C, kdyz evfReadOutDone
 * jeste bezi ⇒ dalsi snimek bez alokace sady pyramidy ⇒ kratsi ⇒ dalsi zase s alokaci (o ~0,25–0,3 ms delsi) ⇒ … (~12 opak./s). Pomale sezeni (typ B: okno +0,15–0,35 ms
 * ve vsech rezimech [M FX335/FX338/kontrola FX337; 3x3 1,88–1,93 vs 1,68–1,75 ms]) posune konec obsluhy do pasma VD. HEAD1 o N r. pozdeji = rezerva jako FX319 v x5
 * (HEAD1 je jen casovac preruseni, data nehradluje; nahled bere data od r. ~29). 1x3: ~16,04 us/r. ⇒ 24 r. ≈ +0,385 ms. Paka crop_13_h1 (N, 0 = beze zmeny)
 * + [RC3: ODSTRANENO] crop_13_h1ab (1 = ABAB po minutach od zapnuti: licha minuta N, suda 0 — srovnani ramen v jednom sezeni; T2 loguje HEAD1 readback u kazdeho okna).
 * FX340: FX339 [M] parita seznamu nefungovala — kazda udalost (start LV, menu, prehravac) posle 2 seznamy s 6804 (citac jen sude #8…#32) ⇒ vzdy 0. */
/* STABLE_9 (24.10.): crop_13_h1 = 0 — F1 neovereny (FX339–FX342 jen sezeni typu A), v STABLE vypnuto.
 * FX380 (28.10., research_2026_10_28_vecer R6: zaskuby 5.7K = opakovani sady AABB/DeadLine, GD ON i OFF stejne): F1 test 24 r., ABAB podle minuty startu LV. */
/* FX464 (01.11., [M] 23 behu T2 od 28.10.: ve smisenych sezenich tezka okna (pyr >= 8) HEAD1 0: 21/38, HEAD1 24: 0/27, Fisher p ~5e-7; ABAB po minutach
 * tak sam vyrabel „prelosovani pri udalosti“) ⇒ ABAB VYPNUTO, HEAD1 = 24 r. pri kazdem startu LV v 1x3. Extremni sezeni (31.10. 11:35, prekryv ~0,9 ms) 24 r. nestaci. */
/* RC3 (01.11.): rozhodnuto — HEAD1 +24 r. pri kazdem startu LV v 1x3 (FX464 T2 All: 1x3 okna HEAD1 24, pyr <= 0,6, „LV opakuje snimky“ 0×); ABAB vetev odstranena. */
const int crop_13_h1 = 24;   /* UK24: konstanta */
volatile int crop_13_h1n = 0;   /* seznamu rezimu 1x3 od zapnuti (info) */
static int h1_want = -1;   /* tento seznam engio: -1 = bez 6800, jinak cilovy radek HEAD1 */
/* X0F2 (14.11., /ml_5d/builds/FX630_X0F2/README.txt): X0 Full (sady 1905 UHD / 1545 3K) za REC s nahledem jako 3.3K 16:9 Full (FX302 R4 + FX319 H1 [M FX303/FX601]):
 * mezera dat po HEAD3 UHD 232 r. × 22,8 us = 5,29 ms, 3K 252 × 18,7 = 4,70 < 5,37 ms (slurp ML za REC) ⇒ zacatek zachytavani 6800 hi o N r. horniho OB niz
 * (nativ X0 0x00010017 [M X0 sonda]), HEAD1 = N, raw_info skip_top 60 − N (raw_info_update_cbr), lvfix a1 r0 −N (crop_x0_top_ap); zaznam na tychz radcich senzoru.
 * N 50 ⇒ UHD 6,43 ms, 3K 5,64 ms. Jen sady X0 (cz_x0set: Full / Full half / Half), Centre = nativ. Vlastni promenne (crop_33k_top_ap cte prehravac 3.3K). N = CROP_X0_TOP (sude ≤ 58 = 60 OB − 2).
 * UK17: konstanta (driv paka crop_x0_top .data, nikdo ji nemenil); lvfix / lvdbg ji jen loguji — tamtez makro v lvfix.c, hodnotu drzet shodnou. */
#define CROP_X0_TOP 50
/* X0F5 (14.11., /ml_5d/analysis_x0_full/k4/ROWS_4K.md §2): 4K 2.71 (czw 2) — po HEAD3 0x624 jen 163 r. × 24,04 us = 3,92 ms, s N 50 5,12 ms < 5,37 [M] ⇒ N 58 (nejvic = 60 OB − 2)
 * ⇒ 221 r. = 5,31 ms; raw_info 4256 × 1512, skip_top 2 (zaznam r. 2..1511 bufferu), lvfix a1 r0 −58. N = CROP_X0_TOP4K (sude ≤ 58).
 * UK17: konstanta (driv paka crop_x0_top4k .data); makro i v lvfix.c (jen log), hodnotu drzet shodnou. */
#define CROP_X0_TOP4K 58
volatile int crop_x0_top_ap = 0;
static uint32_t x0_top_6800(uint32_t old_val)   /* z reg_override_zoom_fps (engio hak, synchronne se seznamem rezimu — pravidlo 7) */
{
    const int t = (crop_czw == 2) ? CROP_X0_TOP4K : CROP_X0_TOP;   /* X0F5: 4K (czw 2) vlastni posun */
    const int n = (cz_x0set(crop_x5_w) && (old_val >> 16) == 1u && (old_val & 0xFFFFu) == 0x17u) ? t : 0;   /* UK17: konstanty sude 1..58 ⇒ kontrola rozsahu paky pryc */
    crop_x0_top_ap = n;
    h1_want = crop_33k_h1 ? n : 0;   /* FX319 H1: VD ~1 r. pred daty jako v nativu */
    return n ? old_val + ((uint32_t)n << 16) : 0u;
}
/* PX0 (FX647, user 16.11. „PLAY ve 4K nejde“ [M FX646 P00SUM: klip 4096x1510 @152,2 = ramecek rezimu 4096x1510 @152,2, presto duvod 3]): lvplay klade klip
 * do bezici sady podle N horniho OB posunu ZIVE sady; X0 ma vlastni crop_x0_top_ap (X0F2), prehravac cetl jen crop_33k_top_ap ⇒ v X0 r. 60 misto 2 / 10.
 * Tataz podminka jako raw_set_geometry (skip_top 60 − N) ⇒ RAWI y1 zaznamu a tato hodnota jsou koherentni. */
int crop_rec_top_n(void)
{
    if (crop_preset == CROP_PRESET_33K) return crop_33k_top_ap;
    if (crop_preset == CROP_PRESET_CENTER_Z && crop_czw) return crop_x0_top_ap;
    return 0;
}
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;   /* lvfix: 1. udalost vypinace */
/* PBLK1 (29.10.2026, memory research_2026_10_29_noc/D_odecet_cerne_nahled.md, HYPOTEZA H2 — <3 nohy): svisle pruhy 10/12 b jsou jen v zivem nahledu a zustavaji pri dimovani (aditivni chyba pred pushem).
 * Odecet cerne po barvach C0F37AE0/AEC/AF8/B04 = 0x7800 ve vsech 5 modovych listech LV [K ROM], modove listy za REC hakem neprochazeji ⇒ primy zapis EngDrvOutLV (vzor BLK12, crop_0815c)
 * jen za REC pri analog bit depth < 14 b; nad 0x7800 + Delta (jednotky registru neznamy: 1/16 nebo 1/512 LSB, rozhodne mereni), navrat na 0x7800 po REC; zapis 1. hak + kazdy 8., nic se necte;
 * po vypinaci nic (pravidlo 1). Zaznam RAW beze zmeny (odbocka C0F37014 = 0x10 je pred timto stupnem). Vychozi Off. */
/* PVS8 (30.10.2026, memory project_PVS8_reference_14bit): nahled 10/12 b za REC = nejblize 14 b referenci [M FX418]: Hivshd H tabulky Flat + rovnomerny zdvih cerne +8 (index 8)
 * ve vsech kanalech (R, B 100 %). Rozhodnuto ⇒ konstanty (ne menu, ne config); promenne zustavaji jen pro lvtest Preview sweep (crop_mood_pvset). */
static volatile int cm_pblk = 8;
static const int16_t pblk_tab[13] = { 0, -8, -16, -24, -32, -48, -64, 4, 8, 16, 24, 32, 48 };   /* PVM1: + 24 / 32 / 48 (8/9 b: zdvih podle bitove hloubky) */   /* PBLK4 (agent F, PVSUM): zaporny krok = zelena ⇒ pridany male kladne 4 / 8 / 16 */   /* PBLK2: FX404 [M user] +96 ruzova, +288/+864 skoro bila, -96 zeleny saturovany ⇒ neutralni bod mezi 0 a -96 (WB po orezu cerne zesiluje R,B vic nez G) */
static volatile int cm_hflat = 2;   /* HFLAT1 (2 = Flat): Hivshd H tabulky plochou (lvfix hflat_sed); jen volba, vlastni zasah je v lvfix */
int crop_mood_hflat(void) { return cm_hflat; }
static volatile int cm_pblr = 0;   /* PBLK3: sila kroku v kanalu R (ch0 = C0F37AE0) v % kroku G: index do pblk_pct */
static volatile int cm_pblb = 0;   /* PBLK3: totez pro B (ch3 = C0F37B04) */
static const int16_t pblk_pct[6] = { 100, 66, 33, 0, 150, 200 };   /* PVM2: + 150 / 200 % (R, B nad G: zelena v tmavych mistech 8/9 b) */
void crop_mood_pvset(int hf, int pk, int pr, int pb) { cm_hflat = hf; cm_pblk = pk; cm_pblr = pr; cm_pblb = pb; }   /* PVS1: lvtest Preview sweep — nastaveni promennych bez menu */
void crop_mood_pvget(int *o) { o[0] = cm_hflat; o[1] = cm_pblk; o[2] = cm_pblr; o[3] = cm_pblb; }
int crop_mood_pblrb(void) { return (pblk_pct[cm_pblr >= 0 && cm_pblr < 6 ? cm_pblr : 0] << 8) | pblk_pct[cm_pblb >= 0 && cm_pblb < 6 ? cm_pblb : 0]; }   /* export (weak) pro lvfix */
int crop_mood_pblk(void) { return pblk_tab[cm_pblk >= 0 && cm_pblk < 13 ? cm_pblk : 0]; }   /* export (weak) pro KONFIG lvfix */
static volatile int cm_praw = 0, cm_prr = 8, cm_prg = 8, cm_prg2 = 8, cm_prb = 8;   /* PVC1: primy zdvih cerne po kanalech v jednotkach registru (kalibrace lvtest), prednost pred pblk/pct */
void crop_mood_pvraw(int en, int r, int g, int g2, int b) { cm_prr = r; cm_prg = g; cm_prg2 = g2; cm_prb = b; cm_praw = en; }   /* PVC2: G1 (AEC) a G2 (AF8) zvlast = pul jednotky zeleneho zdvihu */
volatile int crop_pblk_n = 0, crop_pblk_rst = 0;   /* zapisu za REC / navratu 0x7800 (lvfix BIT1) */
static volatile int pblk_on = 0;
static void FAST crop_pblk(void)
{
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return;   /* po vypinaci nic */
    const int act = is_5D3 && RECORDING && bitdepth && (cm_praw || (cm_pblk > 0 && cm_pblk < 13));
    if (!act && !pblk_on) return;
    if (act && pblk_on && (crop_pblk_n++ & 7)) return;   /* 1. zapis hned, pak kazdy 8. hak (reinit LV za REC vrati 0x7800); PROD2b: vypocet az po omezeni — hak bezi ~12 000×/s, delení pred navratem stala 11–27 roztrzenych snimku (FX424 PVMTX) */
    const int s = act ? pblk_tab[cm_pblk] : 0;   /* PBLK3 [M FX405 user]: rovnomerny posun vsech kanalu = zeleno-zluty tint sceny (orez nizkeho signalu R,B) ⇒ R/B zvlast v % kroku G (poradi AE0,AEC,AF8,B04 = R,G1,G2,B [O]) */
    const int pr = act && cm_praw;   /* PVC1 */
    const uint32_t v = (uint32_t)(0x7800 + (pr ? cm_prg : s));
    /* PROD2 [M FX421-423, 14 b ref]: zelen v tmavych mistech 8/9 b ⇒ cerveny zdvih 75 % (8 b = R6) a 88 % (9 b = R7) kroku G; 10/12 b 100 %. Jas stinu to neresi (kvantizace). */
    const int rsc = bitdepth == 1 ? 75 : bitdepth == 2 ? 88 : 100;
    const uint32_t vr = (uint32_t)(0x7800 + (pr ? cm_prr : s * pblk_pct[cm_pblr >= 0 && cm_pblr < 6 ? cm_pblr : 0] / 100 * rsc / 100));
    const uint32_t vb = (uint32_t)(0x7800 + (pr ? cm_prb : s * pblk_pct[cm_pblb >= 0 && cm_pblb < 6 ? cm_pblb : 0] / 100));
    lz_out(0xC0F37AE0, vr); lz_out(0xC0F37AEC, v); lz_out(0xC0F37AF8, pr ? (uint32_t)(0x7800 + cm_prg2) : v); lz_out(0xC0F37B04, vb);   /* FX469 L5 */
    if (act) { if (!pblk_on) crop_pblk_n++; pblk_on = 1; } else { pblk_on = 0; crop_pblk_rst++; }
}
static void h1_put(int v)   /* jen z engio_write_hook */
{
    if (v == crop_h1_cur && (int)shamem_read(0xC0F07050) == v) return;   /* FX342: i shadow — FX341 [M] po prehravaci cur 24 / shadow 0 (Canon prepsal) ⇒ rameno 24 se nezapsalo */
    if (&lvfix_pwr_ev && lvfix_pwr_ev) { crop_h1_skip++; return; }
    EngDrvOut(0xC0F07050, (uint32_t)v);
    if (v) crop_h1_set++; else crop_h1_back++;
    crop_h1_cur = v;
}
/* FX265 (lvfix FX260 [M]: 3K/2.8K 16:9 Full REC s plnym ctenim 1896 r. — ES nezbroji (ch4 pri STOP jeste bezi 27/226×), pozdni slurp ML 4,4–4,6 ms > blanking 4,39 ms
 * ⇒ c4 1861–1865 ⇒ posunuty RAW ⇒ Compression error kaskada): i 16:9 mensi nez 3.3K cist o N r. mene DOLE (jako 2.39/2.35), zaznam na miste (crop_rec_ycut, FX243).
 * Mez = posledni radek RAW, ktery cte nahled K5 (x5rc 1643): 3K 1840 ⇒ cut ≤ 54, 2.8K 1795 ⇒ ≤ 100, 2.5K 1705 ⇒ ≤ 190 (+ 4 r. rezerva). 0 = plne cteni (16:9 bez REC s nahledem). */
const int crop_169_cut3k = 50, crop_169_cut28 = 96, crop_169_cut25 = 120;   /* UK24: konstanty */
static inline int k5_cut(void)
{
    if (crop_p25 == 3) return 0x76A - P25_33K_HI;   /* P25: 1x1 25p cte 1712 r. v kazde sade (i Centre) — blanking (2000 − 1712) × 20 us = 5,76 ms */
    if ((crop_x5_w != 1643 && crop_x5_w != 1637) || !crop_x5_rec) return 0;   /* HALF1: + Half (stejny zaznam ⇒ stejna mez cteni; Half cte RAW jen do ~r. 1420) */
    const int h = crop_x5_rec & 0xFFFF;
    const int c = (h <= 1400) ? crop_33k_cut : (h == 1728) ? MIN(crop_169_cut3k, 50) : (h == 1620) ? MIN(crop_169_cut28, 96) : (h == 1440) ? MIN(crop_169_cut25, 186) : 0;   /* FX265: 3.3K 16:9 (1836) bez zkraceni */
    return (c > 0 && c <= 400) ? (c & ~1) : 0;
}
int crop_rec_ycut(void) { return k5_cut() + c35_cut(); }   /* FX243/FX244: mlv_lite — cteni je kratsi jen DOLE ⇒ zaznam drzet na puvodnim miste (= ramecek nahledu K5 / 3.5K Full REC) */
static inline uint32_t reg_override_zoom_fps_33k(uint32_t reg, uint32_t old_val)
{
    int timerA = (crop_p25 == 3 ? P25_33K_A : 472) + reg_6008;    /* P25: 1x1 25p (UK6: testovaci pridavky X5L1q pryc) */
    int timerB = (crop_p25 == 3 ? P25_33K_B : 2121) + reg_6014;
    
    // experimenting with expanding width and real time preview
    /* X5C1 (11.10.2026): okno nahledu VYCENTROVANE na zaznam 3264x1836. Puvodni 0x81448145/0x845c8270 = stred nativniho x5
     * (center_canon_preview: raw_yc = (60+1380)/2 = 720, x 325..624·4) ⇒ nahled byl ~258 r. nahore a ~114 px vpravo od stredu
     * zaznamu (radky 60..1895, sloupce 152..3415 ⇒ stred 978 / 1784 = 446·4). Format = center_canon_preview: lo16 x (4 px), hi16 y,
     * 0x8000 = priznak „vycentrovano“. Velikost beze zmeny (Δx 299, Δy 792 = Canon okno (W+28)×(H+8), W 1168, H 784).
     * y: prepro dava jen radky 0..1379 (08184 = 0x563) ⇒ stred max 950 (crop_rec COERCE 444..950, Canon y0 ≤ 588) ⇒ y 554..1346
     * (o 28 r. nad stredem zaznamu); x: 297..596 (stred 446,5·4 = 1786). y1 sude (ruzova). */
    crop_edo_skip++;   /* FX157 L1: zapisy okna jednou za hak (engio_write_hook), ne za par; FX168: natrvalo [M FX157 ABA, FX158–167 vsechny kroky s L1] */
        
    switch (reg)
    {
        case 0xC0F06800: {   /* FX302 R4: zacatek zachytavani o N r. horniho OB niz (jen 3.3K 16:9 Full) */
            const int n = (crop_33k_top > 0 && crop_33k_top <= 58 && (((crop_x5_w == 1643 || crop_x5_w == 1649) && crop_x5_rec == ((3264 << 16) | 1836)) || (crop_x5_w == 1637 && crop_x5_h169)) && (old_val >> 16) == 1u && (old_val & 0xFFFFu) == 0x17u) ? (crop_33k_top & ~1) : 0;
            crop_33k_top_ap = n;
            h1_want = crop_33k_h1 ? n : 0;   /* FX319 H1 */
            if (n) return old_val + ((uint32_t)n << 16);
            break;
        }
        case 0xC0F06804:
            return 0x76a01c3 + reg_6804_width + (reg_6804_height << 16) - ((uint32_t)k5_cut() << 16);   /* FX242 */

        case 0xC0F0713c:
            return 0x76a + reg_713c - (uint32_t)k5_cut();   /* FX242: HEAD3 = vyska cteni */

        case 0xC0F06014:   /* P25: jen citac (hodnotu pise reg_override_fps_nocheck nize) */
            if (crop_p25 == 3) crop_p25_sub++;
            break;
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

/* DIS2: nativni Timer B Canonu (1080p/720p, x1) ≡ 3 mod 4 — jen kdyz stara hodnota = ocekavana nativni (default_timerB − 1), jako reg_override_fps */
static void FAST crop_diso_tb_native(uint32_t *regs)
{
    if (!crop_diso_3x3 || !crop_diso_tb || !crop_diso_seen || !is_5D3 || !lv || !is_movie_mode() || lv_dispsize != 1) return;
    int idx = get_video_mode_index();
    if (idx < 0 || idx > 4) return;
    uint32_t exp = (uint32_t)default_timerB[idx] - 1u;
    if ((exp & 3u) == 3u) return;   /* 25p 1999, 30p 1819, 50p 999 uz ≡ 3 */
    for (uint32_t *b = (uint32_t *)regs[0]; *b != 0xFFFFFFFF; b += 2)
        if (*b == 0xC0F06014 && b[1] == exp) { b[1] = exp | 3u; crop_diso_tbnat++; crop_diso_tbv = (int)b[1]; }
}
extern int __attribute__((weak)) lvplay_iso_push(void);   /* FX354: lvplay — ISO push 12/10/9/8b klipu pri prehravani (0 = nic) */
volatile int crop_push_seen = 0, crop_push_sub = 0;   /* FX354: C0F42744 v engio seznamu za prehravani / nahrazeno (cte lvplay do P0x) */
static void FAST engio_write_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t (*reg_override_func)(uint32_t, uint32_t) =
    get_engio_reg_override_func();
    int has6804 = 0;   /* FX319 H1: seznam rezimu */
    uint32_t h6804 = 0;   /* HFR60: nativni 6804 seznamu rezimu (x4 jen v 1080p x1) */
    h1_want = -1;
    {   static int x5w_wasrec = 0; const int r = RECORDING ? 1 : 0;   /* X5W1: hrana startu REC ⇒ nulovani citacu klipu (lvfix R0) */
        if (r && !x5w_wasrec) { crop_x5w_recn++; crop_x5w_skip = 0; crop_x5w_wr = 0; }
        x5w_wasrec = r; }
    if (*(uint32_t *) regs[0] != 0xFFFFFFFF) crop_pblk();   /* PBLK1: jednou za hak */
    {   const int pw = &lvplay_iso_push ? lvplay_iso_push() : 0;   /* FX354: synchronne (pravidlo 7) — Canon C0F42744 prepisuje kazdy snimek */
        if (pw) for (uint32_t * buf = (uint32_t *) regs[0]; *buf != 0xFFFFFFFF; buf += 2) if (*buf == 0xC0F42744u) { crop_push_seen++; if (buf[1] != (uint32_t)pw) { buf[1] = (uint32_t)pw; crop_push_sub++; } } }
    
    if (!reg_override_func)
    {
        if (crop_h1_cur) for (uint32_t * buf = (uint32_t *) regs[0]; *buf != 0xFFFFFFFF; buf += 2) if (*buf == 0xC0F06804) { h1_put(0); break; }   /* FX319 H1: preset OFF ⇒ HEAD1 zpet */
        crop_diso_tb_native(regs);   /* DIS2 */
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
            has6804 = 1; h6804 = old;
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
        if (has6804) h1_put(0);   /* FX319 H1: jiny rezim (x1 …) ⇒ HEAD1 zpet na 0 */
        /* don't patch other video modes */
        return;
    }
    
    if ((reg_override_func == reg_override_zoom_fps_33k || (reg_override_func == reg_override_zoom_fps && (crop_x5_w == 1795 || crop_x5_w == 1799 || crop_x5_w == 1803 || cz_x0set(crop_x5_w)) && lv_dispsize != 10)) && *(uint32_t *) regs[0] != 0xFFFFFFFF) { x5_win_write(); crop_edo_n1++; }   /* FX157 L1; FX168: natrvalo; CZ1: 3.5K Fast (sada 1795) jako 33K, v x10 center_canon_preview jako dnes */
    if (reg_override_func == reg_override_zoom_fps && crop_czw && *(uint32_t *) regs[0] != 0xFFFFFFFF) czw_win_write();   /* X0: IN-A + okno UHD / 4K / 3K vys. (jako 33K x5_win_write) */
    if (!RECORDING && is_5D3 && *(uint32_t *) regs[0] != 0xFFFFFFFF) crop_0815c();   /* FX169 L2: 0815C jednou za hak (vsechny presety) */
    for (uint32_t * buf = (uint32_t *) regs[0]; *buf != 0xFFFFFFFF; buf += 2)
    {
        uint32_t reg = *buf;
        uint32_t old = *(buf+1);
        
        int new = reg_override_func(reg, old);
        if (new && reg == 0xC0F06014 && crop_diso_tb && crop_diso_seen && !crop_cm_norec && is_5D3)   /* DIS1: Timer B ≡ 3 mod 4 (jen kde ho preset sam pise) */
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
    if (h6804 == 0x528011Bu && reg_override_func == reg_override_mv1080_mv720p && cm_fr_run->dev) cm_hfr_x4(cm_fr_run);   /* HFR60: seznam rezimu = init (B1508) */
    if (has6804 && h1_want < 0 && crop_preset == CROP_PRESET_1x3 && crop_13_h1 > 0) {   /* F1: seznam rezimu 1x3 (start LV) */
        crop_13_h1n++; h1_want = crop_13_h1; }
    if (h1_want >= 0) h1_put(h1_want);   /* FX319 H1: seznam s 6800 (x5) — HEAD1 = posun OB (nebo 0) */
    else if (has6804) h1_put(0);
}

static int patch_active = 0;   /* 0 bez haku, 1 preset, 2 jen dual ISO (DIS2), 3 jen engio do navratu HEAD1 na 0 (F1b) */

static int crop_diso_hk(void)   /* DIS2: haky jen pro dual ISO (preset OFF = Crop mood 3x3 / OFF) */
{
    return is_5D3 && crop_diso_3x3 && !CROP_PRESET_MENU && is_movie_mode() && dual_iso_is_enabled() && (!crop_diso_lv || crop_diso_tb);   /* FX195: Always dual + line fix OFF = stock (bez haku) — vypinac z menu */
}
static volatile int up_busy = 0, up_t = 0;   /* FX197 R4: update_patch bezi (PropMgr / polling) + cas posledniho behu */
static void update_patch_body(void);
static const cm_fr_t * cm_fr_req(void);   /* FPS1: radek Frame rate, na ktery crop_rec cili (sekce Crop mood) */
static void update_patch()
{
    up_busy = 1; update_patch_body();
    {   const cm_fr_t * r = cm_fr_run;   /* HFR60: bezici radek se zmensenou sadou — v tentyz okamzik jako preset (lvfix init hooky) */
        crop_hfr_run = (patch_active == 1 && crop_preset == CROP_PRESET_mv1080_mv720p && r->dev) ? (((uint32_t)r->dev << 16) | (uint32_t)r->r) : 0u; }
    up_t = get_ms_clock(); up_busy = 0;
}
static void update_patch_body(void)
{
    if (patch_active == 3 && (CROP_PRESET_MENU || !crop_h1_cur || crop_diso_hk()))   /* F1b: HEAD1 vracen (nebo novy preset / dual ISO) ⇒ docasny engio hak pryc */
    {
        if (ENGIO_WRITE) unpatch_memory(ENGIO_WRITE);
        patch_active = 0;
    }
    if (patch_active == 2 && (CROP_PRESET_MENU || !crop_diso_hk()))   /* DIS2: z „jen dual ISO“ pryc (preset nebo dual ISO vypnut) */
    {
        unpatch_memory(CMOS_WRITE);
        if (ENGIO_WRITE) unpatch_memory(ENGIO_WRITE);
        patch_active = 0;
    }
    if (!CROP_PRESET_MENU && crop_diso_hk())   /* DIS2 */
    {
        if (patch_active == 1)   /* z presetu (jen z PROP_LV_ACTION / DISPSIZE): nejdriv vsechny haky presetu pryc jako puvodni vetev OFF */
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
            if (e1) { crop_diso_hkerr = e1; return; }   /* FX197 R4: sloty plne ⇒ bez haku (stock dual ISO) */
            int e2 = ENGIO_WRITE ? patch_hook_function(ENGIO_WRITE, MEM_ENGIO_WRITE, engio_write_hook, "crop_rec: dual ISO Timer B (3x3)") : 0;
            if (e2) { unpatch_memory(CMOS_WRITE); crop_diso_hkerr = e2; return; }
            patch_active = 2; crop_diso_hkn++;
        }
        return;
    }
    
    if (CROP_PRESET_MENU)
    {
        if (CROP_PRESET_MENU == CROP_PRESET_mv1080_mv720p)   /* FPS1: radek Frame rate pro engio hak zachytit PRED prepnutim presetu (jen pri aplikaci = start LV / zoom) */
        {
            const cm_fr_t * r = cm_fr_req();
            /* HFR60 POJISTKA: zmensena sada jen kdyz lvfix potvrdil te2 LCD + okno histogramu PRAVE pro tento dev (jinak develop 1274 vs LCD = cerny displej B1434,
             * nebo sada bez te2 = stall) ⇒ jinak radek CM_FR_40 (39 fps K2a, nativni geometrie, bezpecne) a citac; cm_change_pending pak hlasi „on LV restart“. */
            if (r->dev && !(&lvfix_te2h && lvfix_te2h == (uint32_t)r->dev)) { r = &cm_frt[CM_FR_40]; cm_fr_fb++; }
            cm_fr_run = r->a ? r : &cm_frt[CM_FR_40];   /* nativni radek (a 0) se do presetu 14 nedostane (cm_3x3_idx); pojistka = radek CM_FR_40 (39 fps K2a) */
            cm_fr_latch_n++;
        }
        crop_og_b6014 = (CROP_PRESET_MENU == CROP_PRESET_FULLRES_LV) ? cm_og_brun() : 0;   /* OG3: Frame rate 5.8K zachytit pri aplikaci (jako FPS1) */
        crop_og_h3d = (CROP_PRESET_MENU == CROP_PRESET_FULLRES_LV) ? cm_og_h3d() : 0;   /* FX679: HEAD3 5.8K 7.4 zachytit pri aplikaci (jako B) */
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
            /* F1b (FX342): HEAD1 (FX319 x5 / F1 1x3) jeste neni 0 a Canon ho v nativu neprepise [M FX341 krok 2: 3x3 shadow 24 po 1x3]
             * ⇒ engio hak nechat (bez presetu jen vetev h1_put(0) v 1. seznamu s 6804 + DIS2), odpoji ho polling / dalsi update_patch. */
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
    crop_p25 = crop_p25_req;   /* P25: Frame rate 25 se aplikuje jen se startem LV / zoomem (jako preset), nikdy uprostred LV */
    update_patch();
}

/* also try when switching zoom modes */
PROP_HANDLER(PROP_LV_DISPSIZE)
{
    crop_p25 = crop_p25_req;   /* P25 */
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

static struct menu_entry crop_rec_menu[] =   /* MENU1: staré Movie → Presets (Original), registrované vždy, viditelnost cm_menu_vis */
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

static struct menu_entry bitdepth_menu[] =   /* MENU1: staré Movie → Bitdepth (Original) */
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

    static struct menu_entry ratios_menu[] =   /* MENU1: staré Movie → Ratio (Original) */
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

/* ═══ CM4 (03.10.) — „Crop mood“: VLASTNI nastaveni s PREDNOSTI pred starym menu ═══════════════════════════════
 * Nazev = Danneho hricka na a1ex „Crop mode recording“, ne technika. Seznam HOTOVYCH nastaveni (pridavat jen odladene):
 * ted OFF / 1x3 (Preset 5.7K) · Aspect 2.46/2.39/2.35/16:9 · 23.976 · 14 bit.
 * Crop mood ma vlastni klice crop.cm_* a NEodkazuje na stare menu: kdyz cm_mode != 0, cm_sync() nastavi efektivni
 * crop_preset_index/ratios/set_25fps/bitdepth z Crop mood; jinak ze starych *_cfg (Presets/Ratio/Bitdepth beze zmeny
 * chovani). Stare menu pak pujde smazat. Pozice: 1. polozka Movie (cm_move_to_top), poradi zbytku beze zmeny. */
static CONFIG_INT("crop.cm_mode",   cm_mode,   0);   /* 0 OFF, 1 1x3, 2 3x3, 3 1x1 (CM54) */
static CONFIG_INT("crop.cm_preset", cm_preset, 0);   /* 1x3: 0 = 5.7K */
static CONFIG_INT("crop.cm_ar",     cm_ar,     0);   /* 0 2.46, 1 2.39, 2 2.35, 3 16:9; 13X: 4 2.20, 5 2:1, 6 UHD 16:9 (cm_ari) */
static CONFIG_INT("crop.cm_fps",    cm_fps,    0);   /* 0 = 23.976 (jedina overena) */
static CONFIG_INT("crop.cm_hfr",    cm_hfr,    0);   /* 3x3 Frame rate = id radku cm_frt (FPS1): 0 = 23.976 nativ, 1 = 39 fps (HFR1 40p, od FX721 K2a A 397 / B 1551), 2 = 25p */
static CONFIG_INT("crop.cm_bits",   cm_bits,   0);   /* 0 = 14 bit (jedina overena) */
static CONFIG_INT("crop.cm_p11",    cm_p11,    0);   /* CM54: 1x1 preset (index cm_p11t) */
static CONFIG_INT("crop.cm_p33",    cm_p33,    0);   /* P33 (user 01.11.: „urcite jeste musime pridat 3x3 1080p 16:9“): 3x3 preset 0 = 1080p 3:2 (1920x1280), 1 = 1080p 16:9 (1920x1080)
                                                      * — stejne nativni cteni Canon 1080p (crop_rec OFF / Frame rate radek), jen mlv_lite Aspect ratio 16:9 (vystred. svisly vyrez) */
static CONFIG_INT("crop.cm_fr",     cm_fr,     3);   /* FX348: vychozi Full */   /* FX174: nahled „3.3K full 16:9“: 0 Fast (sada 1635, G8, 24 obnov/s), 1 Full res (sada 1636 a1T, pulky L/R 1:1); FX181 2 Half (1637); FX185 3 Full24 test (1639 O4) */
/* CZ1/CZ3 (17.10., memory research_2026_10_16_35k_nahled §4/§7): nahled 3.5K (CENTER_Z) — 0 Centre (nativni stred x5, vychozi = beze zmeny), 1 Fast (sada 1795 G8 + a1, P+H jako 3.3K Fast),
 * 2 Full (sada 1799 = O4 2 × 1792 jako 3.3K Full 1639). FX203 test „Fast no H“ (drive 2) splnen [M: H 1789 konec V 161/167] ⇒ pryc. */
static CONFIG_INT("crop.cm_35p",    cm_35p,    3);   /* FX348: vychozi Full */
/* FX299 (user 22.10. „vsechny mody nahled i s REC“; memory research_2026_10_22_release/R5_2K.md): Preview 2K — 0 Full = sada K5 1643 s ramovanim 2K (x5rc lvfix, nahled i ZA REC),
 * 1 = 1:1 = sada 1641 (kazdy radek, ostrejsi; za REC bez nahledu = cerno). Prehravac hraje 2K klip vzdy pres K5 (overena cesta). crop_cm_2kp_v = zrcadlo pro log lvfix. */
static CONFIG_INT("crop.cm_2kp",    cm_2kp,    0);
volatile int crop_cm_2kp_v = 0;
/* LEG1 (user 29.10.: „ve v1 menu jen schovat, s moznosti zapnout zpet v menu; do budoucna zbavit a vycistit“): stare menu Movie → Presets / Ratio / Bitdepth.
 * 0 = schovane (vychozi): Crop mood OFF = nativ Canonu a skryte paky podmenu Presets = 0 (zoomaid: pulstisk > 300 ms vypne crop = shodi FIRE;
 * isoauto prepisuje ISO v metadatech; x3crop / iso* / frame*); 1 = jako drive. Prepinac Crop mood → Legacy presets. Kod stareho menu jen do uklidu (R9 §4). */
static CONFIG_INT("crop.legacy",    cm_legacy, 0);
/* MENU1 (07.11.2026, user: „položka na hide … presets, bitdepth a ratio musí schovat kompletně; když je někdo bude chtít zpět, jedním přepínačem je povolí
 * a zároveň odebere naše Crop mood menu. Naše default“; nahrazuje LEG2 = staré menu neregistrované): Prefs → Movie menu.
 * 0 = Crop mood (výchozí): staré Movie → Presets / Bitdepth / Ratio úplně skryté (shidden i ve slotech placeholderů jádra src/movie_menu_raw_only.c —
 *     bez registrace tam zůstávaly mrtvé položky „na pozici, nejdou otevřít“ [M user 07.11.]); Crop mood OFF = nativ Canonu, skryté páky Presets = 0.
 * 1 = Original: staré menu jako v asintes_orig (kód LEG1 vrácen revertem 18513ee2), Crop mood skryté a cm_mode 0 ⇒ senzor nastavuje staré Presets;
 *     návrat na Crop mood obnoví režim z crop.legacy_ret. Klíč crop.legacy = význam LEG1 (1 = staré menu). */
int crop_mood_legacy(void) { return cm_legacy; }   /* export (weak) pro KONFIG lvfix */
static CONFIG_INT("crop.legacy_ret", cm_legacy_ret, 0);   /* MENU1: režim Crop mood před přepnutím na Original */
static void cm_menu_vis(void);   /* MENU1 (definice za cm_menu) */
/* OG3 (02.11.2026, user: „Full-res LiveView urcite implementuj, jak to pujde — timelapse v plne kvalite“ + anamorphic fullres; memory research_2026_11_02_og3/SYNTEZA.md,
 * research_2026_10_29_open_gate/SYNTEZA.md + OG2_PLAN_NAHLED_ZA_REC.md): Crop mood volby nad EXISTUJICIMI sadami starych presetu — 1x1 „5.8K 3:2“ = crop_presets_5d3[12]
 * (CROP_PRESET_FULLRES_LV, reg_override_fullres_lv), 1x3 „5.7K 1.53“ = [13] (CROP_PRESET_anamorph_fullres). Virtualni POSLEDNI polozka seznamu presetu rezimu
 * (tabulky cm_p11t / cm_p13 a jejich ulozene indexy beze zmeny). RAW buffer do SRM = mlv_lite OG1, nahled z RAM = lvfix OG2 (jen mimo REC; za REC nahled Canonu + hlaska).
 * crop.cm_og = bity: 1 = 5.8K vybrana v 1x1 (plati jen s cm_mode 3), 2 = 5.7K 1.53 vybrana v 1x3 (jen s cm_mode 1); jiny rezim volbu ignoruje (stary config = beze zmeny).
 * Frame rate 5.8K = jen casovac B (6014; A 792, geometrie, HEAD3/4 beze zmeny): 7.4 (B 4095 = puvodni preset) / 6 (5050) / 5 (6060) — MLV fps×1000 = 30303030 / B
 * (fps_get_current_x1000) = 7400 / 6000 / 5000 [K fps-engio.c + O og2_model.py]; 5.7K 1.53 jen 15 (B 4155 puvodni preset ⇒ 15003). Vse jen v Canon 1080p 23.976 (REL1 B14). */
static CONFIG_INT("crop.cm_og",    cm_og,    0);
static CONFIG_INT("crop.cm_ogfps", cm_ogfps, 2);   /* 5.8K Frame rate: 0 = 7.4, 1 = 6, 2 = 5 (vychozi od OG58 17.11.: 6 fps 14 b potrebuje ~132–137 MB/s = hrana CF+SD ~121 [M FX646 43 sn. / 7,2 s, fx646 16.11. 155 sn. pri 22,0 MB/sn.]) */
static CONFIG_INT("crop.cm_ogp",   cm_ogp,   0);   /* 5.8K Preview: 0 Full (cely zaber ⅓), 1 Centre (stred 1:1 = kontrola ostreni) */
typedef struct { const char * name; int mode, cp, w, h, sw; const char * res; const char * pv; } cm_og_t;   /* sw = sirka na senzoru (1x3 po desqueeze) */
static const cm_og_t cm_ogt[3] = {
    { "-", 0, 0, 0, 0, 1, "-", "-" },
    { "5.8K 3:2",  3, 12, 5784, 3856, 5784, "5.8K", "Canon" },   /* FX648: napoveda Resolution s timto > 100 B ⇒ uriznuta [M user] */   /* mlv_lite 5796 ⇒ max_res_x 5784, 3:2 ⇒ 3857 ⇒ suda 3856 (RAW 5936x3930, aktivni 138..5934 × 60..3930) */
    { "5.7K 1.53", 1, 13, 1920, 3760, 5760, "5.7K", "Canon" },   /* 3:2 s 1x3 (squeeze 1/3) ⇒ 3841 ⇒ max_res_y 3760 (RAW 2080x3820) ⇒ 5760x3760 */
};
typedef struct { const char * lbl; int b; } cm_ogf_t;
static const cm_ogf_t cm_ogft[3] = { { "7.4", 4095 }, { "6", 5050 }, { "5", 6060 } };   /* radku snimku (registr 6014 = b − 1) */
#define CM_OGF_N 3
#define CM_OG_AF_B 4155   /* 5.7K 1.53: reg_override_anamorph_fullres 0x103A + 1 (jedina volba) */
static int cm_ogc(void) { return (cm_mode == 3 && (cm_og & 1)) ? 1 : (cm_mode == 1 && (cm_og & 2)) ? 2 : 0; }   /* volba z configu (i pod prepisem prehravace — navrat) */
/* FX679 (17.11.2026, memory research_2026_11_17_74fps/SYNTEZA.md): 5.8K Frame rate 7.4 / 6 / 5. 7.4 (B 4095) s HEAD3 = 6804 hi + 1 (0xF5D) misto puvodniho
 * hi + 54 (0xF92): okno HEAD3 → dalsi proud 109 → 162 r. (3,6 → 5,35 ms). Pricina mozaiky 7.4 [M FX668/FX676 OGT1]: slurp ML (vsync az po ReadOutDone = HEAD3)
 * s haky nahledu z RAM 3,1–3,7 ms po STOP, proud dalsiho snimku uz 3,0–3,4 ms ⇒ ch4 bez zacatku snimku / zaseknuty. S 0xF5D [M FX676 user + OGT1]: start proudu
 * 4,46–4,83 ms po STOP, rezerva slurpu min +1,24 ms, ch4 dopsal 256/256 snimku OG2 Full a 45/45 za REC (ISR 0,63–0,98 ms pred STOP = konec snimku neuriznut).
 * fps, cteni, radky, HEAD4 (0xF5B < HEAD3) beze zmeny. Testovaci paka FX672 (7.4 / 7.4 HEAD3 / 7.2) pryc (pravidlo 11). */
#define CM_OG_H3D74 (-53)   /* radku: HEAD3 0xF92 → 0xF5D jen pro 5.8K 7.4 */
static int cm_ogfi(void) { return (unsigned)cm_ogfps < (unsigned)CM_OGF_N ? cm_ogfps : 2; }   /* OG58: neplatna hodnota ⇒ 5 fps */
static int cm_og_b(int k) { return k == 1 ? cm_ogft[cm_ogfi()].b : k == 2 ? CM_OG_AF_B : 0; }   /* casovac B (radku) volby k */
static int cm_og_fps1k(int k) { const int b = cm_og_b(k); return b ? (int)((k == 1 ? 30303030u : 62337662u) / (uint32_t)b) : 0; }   /* = fps_get_current_x1000 (TG 24 MHz / A 792 resp. 385) */
static int cm_dummy = 0;
static void cm_mlv_set(void);                       /* CM22 */
static volatile int cm_ov_draw_on = 0;             /* CM35: hlidac prekryvu bezi */
/* CM36/CM37: v tomto otevreni menu probehla aplikace (SET). Pri odchodu do LV na ms probleskne Canon dialog
 * (close_canon_menu prepina GUI rezim zpet). CM36 zhasinal displej jako CM21 ⇒ OBCAS ZPET V MENU: ML menu se zavira
 * prepinacem gui_sem (menu_task: dalsi give = otevrit); klavesa MENU dava give a zhasnuty displej / zmeneny Canon dialog
 * vyvola druhy gui_stop_menu z menu_redraw_task, kdyz menu jeste „je videt“ ⇒ zavrit + hned znovu otevrit.
 * CM40: displej pri klavese NEZHASINAT; zhasne hlidac az pri zavreni menu (jedine give); pak plny restart LV. */
static volatile int cm_menu_applied = 0, cm_exit_ov = 0;   /* cm_exit_ov: cas klavesy odchodu (CM40) */
/* CM40: user — pri odchodu JEN vypnout/zapnout displej (zadna cerna). Hlidac bez kresleni: displej zhasne 1x, jakmile ML
 * menu zavira (menu_close nuluje menu_shown hned na zacatku), tedy az po JEDINEM zavreni klavesou (CM36: zhasnuti uz pri
 * klavese ⇒ druhy gui_stop_menu ⇒ zpet v menu). Konci sam (zhasnuto nebo 1 s). */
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
/* 5.7K 1x3 24p — zaznam mlv_lite (overeno 1920x2340 a 1360x2296; 2.39/2.35 vypocet skip_*)
 * 13X (03.11.2026, user „jo to bych pridal“ — memory project_1x3_rozliseni_eosm_vs_5d3_2026_11_03, research_2026_11_03_13x/13X_IMPLEMENTACE.md): dalsi orezy
 * UVNITR cteni 5.7K se SKUTECNYM orezem nahledu (lvfix te2 13X): index = cm_ar. 4 2.20 / 5 2:1 / 6 UHD = cteni 2.46 (0x0962011B, ratios 0 ⇒ REC okno a FIRE sada
 * jako 5.7K 2.46) + uzsi aktivni oblast RAW (cm_13sk, raw_info_update_cbr), mlv_lite 5796 + Aspect (cm_mlv_set). Vysky = mlv_lite calc_res_y (res_x·den/num celociselne,
 * /squeeze 1/3, +1, sude; lossless): 1712·10/22 = 778 ⇒ 2334, 1552/2 = 776 ⇒ 2328, 1280·9/16 = 720 ⇒ 2160. Sirky nasobek 8 (raw_pixblock), stred RAW x 1112 jako 2.46 / 16:9. */
#define CM_AR_N 7
static const int    cm_57w[CM_AR_N] = { 1920, 1808, 1808, 1360, 1712, 1552, 1280 };
static const int    cm_57h[CM_AR_N] = { 2340, 2268, 2300, 2296, 2334, 2328, 2160 };
static const int    cm_57w25[4] = { 1832, 1720, 1720, 1320 };   /* RC13c: 1x3 25p se uz nezaznamenava — tabulky 25x zustavaji JEN pro crop_mood_13_name (galerie lvplay pojmenuje stare klipy na karte);
                                                                 * 25x: zaznam pri 1x3 25,000 (cteni 2296 r.; mlv_lite calc_res_y z calc_skip_offsets, /ml_5d/analysis_25x/p25x_okna.py); 25c: 2.46 orez 1832 (driv 1920 = 2,58:1) */
static const int    cm_57h25[4] = { 2234, 2160, 2196, 2228 };   /* 13X: orezy 4..6 25p nemaji (1x3 25p vypnuto p25_cap; lvfix te2 13X jen pro DEV 2266) */
static int cm_ari(void) { return (unsigned)cm_ar < (unsigned)CM_AR_N ? (int)cm_ar : 0; }   /* 13X: platny index pomeru 1x3 (drive cm_ar & 3; stary config 0..3 beze zmeny) */
static int cm_13w(int r) { const int a = (unsigned)r < (unsigned)CM_AR_N ? r : 0; return cm_57w[a]; }   /* sirka zaznamu 1x3 (jen 23.976) */
static int cm_13h(int r) { const int a = (unsigned)r < (unsigned)CM_AR_N ? r : 0; return cm_57h[a]; }
static int cm_13mbs(int r) { return cm_13w(r) * cm_13h(r) / 1000 * 2277 / 100000; }   /* 13X: odhad toku 14 b lossless MB/s = px × 23,976 × 0,95 B/px ([M FX347] 5.7K 4,1–4,4 MB/snimek; [O] meritko podle px) */
static const char * cm_arn[CM_AR_N] = { "2.46:1", "2.39:1", "2.35:1", "16:9", "2.20:1", "2:1", "16:9" };
static const unsigned char cm_rt13[CM_AR_N] = { 0, 1, 2, 3, 0, 0, 0 };   /* 13X: ratios (cteni 6804 / HEAD3 / calc_skip_offsets v hacich) pro pomer 1x3; 4..6 = cteni 2.46 */
static const short cm_13sk[CM_AR_N][3] = { { 0 }, { 0 }, { 0 }, { 0 }, { 256, 112, 0 }, { 336, 192, 0 }, { 472, 328, 60 } };   /* 13X: skip_left/right/bottom (RAW sirka 2080):
                     * 2.20 RAW x 256..1968, 2:1 336..1888, UHD 472..1752 a radky 60..2281 (mlv_lite sy 120 ⇒ zaznam RAW 120..2279 uvnitr developu i pri ±17 r. modelu) */
/* CM50 (07.10., user): Preset = KONKRETNI rozliseni + JEDEN pomer (ne Danneho Highest/Higher × Aspect). Tabulka = jediny zdroj;
 * menu z ni jen cte (pozdeji pujde i pohled „napred pomer“). Jmeno = sirka × 3 v K + pomer. Jen presety s odladenym nahledem.
 * 13X: poradi podle sirky (= seznam Resolution i RATE menu); ulozeny klic je cm_ar (cm_preset se jen uklada) ⇒ preusporadani stary config nemeni. */
typedef struct { const char * name; int ar; const char * res; } cm_p13_t;   /* CM52 (#19): res = sirka zaznamu ×3 v K (jako Danne) pro hlavni radek */
static const cm_p13_t cm_p13[] = { { "5.7K 2.46", 0, "5.7K" }, { "5.4K 2.39", 1, "5.4K" }, { "5.4K 2.35", 2, "5.4K" }, { "5.1K 2.20", 4, "5.1K" },
                                   { "4.7K 2:1", 5, "4.7K" }, { "4.1K 16:9", 3, "4.1K" }, { "UHD 16:9", 6, "UHD" } };
static const cm_p13_t cm_p13_25[] = { { "5.5K 2.46", 0, "5.5K" }, { "5.4K 2.39", 1, "5.4K" }, { "5.4K 2.35", 2, "5.4K" }, { "5.1K 2.20", 4, "5.1K" },
                                      { "4.7K 2:1", 5, "4.7K" }, { "4.0K 16:9", 3, "4.0K" }, { "UHD 16:9", 6, "UHD" } };   /* 25c: 1x3 25p = uzsi zaznam (1832 / 1320 × 3 = 5496 / 3960); poradi a .ar = cm_p13; RC13c: jen crop_mood_13_name (stare klipy) */
#define CM_P13_N ((int)(sizeof(cm_p13) / sizeof(cm_p13[0])))
static int cm_p13_idx(void) { for (int i = 0; i < CM_P13_N; i++) if (cm_p13[i].ar == cm_ari()) return i; return -1; }
static int cm_p13_of(int ar) { for (int i = 0; i < CM_P13_N; i++) if (cm_p13[i].ar == ar) return i; return 0; }   /* 13X: radek tabulky pro pomer (prekryv prehravace) */
/* CM54 (11.10., user: „pridej do Crop mood 1x1 a tam 3.3K a ratio, s Global Draw OFF nativne“): 1x1 = crop_rec CROP_PRESET_33K
 * (crop_presets_5d3[3]; nativni Canon x5, crop_rec sam prepne zoom x5 — polling „CENTER_Z/33K && lv_dispsize == 1“), zive LV = okno
 * X5C1 (vycentrovany 1:1 vyrez zaznamu). Pomer = jen mlv_lite Aspect ratio (snimac 3424x1896 beze zmeny; mlv_lite rez vycentruje svisle
 * ⇒ stred nahledu plati pro vsechny pomery). Vyska = calc_res_y mlv_lite (res_x*den/num + 1, sude): 1836 / 1366 / 1388. */
typedef struct { const char * name; int ai; const char * as; int h; int x5w; int w; int ri; const char * rs; int cp; const char * pv; int czw; } cm_p11_t;   /* X0: czw = varianta cteni CENTER_Z (czw_tab; 0 = beze zmeny — radky bez polozky) */   /* FX168: x5w = sada nahledu lvfix (0 = nativni x5 stred) */   /* FX191: w = sirka zaznamu, ri/rs = mlv_lite Resolution (index/text), cp = crop_presets_5d3 index, pv = popis nahledu */
/* FX175 (user 16.10.): 1x1 jen jedna moznost — 3.3K 16:9 s nahledem celeho zaberu (Preview Fast = sada 1635 / Full = 1636); nativni zoomovany 3.3K 16:9 (x5w 0)
 * a orezy 2.39 / 2.35 zatim pryc (vratit = radky { "3.3K 16:9", 10, "16:9", 1836, 0 }, { "3.3K 2.39", 5, "2.39:1", 1366, 0 }, { "3.3K 2.35", 6, "2.35:1", 1388, 0 }). */
/* FX191 (user 16.10.: „ostatni mody do Crop mood, rovnou rozliseni, cropy“): 3.3K a 3K = cteni 3.3K x5 (crop_rec 33K), zaznam = vycentrovany orez mlv_lite (sirka + pomer);
 * 2K = totez cteni + sada 1641 (plny nahled 1:1, kazdy radek); 3.5K = CENTER_Z x5 (nahled zatim nativni stred). Vyska = calc_res_y mlv_lite (sirka·den/num + 1, suda). */
static const cm_p11_t cm_p11t[] = {   /* FX192: poradi = CHOICES polozky Preset 1x1 (index = ulozeny cm_p11; 0 = 3.3K 16:9 beze zmeny) */
    { "3.3K 16:9", 10, "16:9", 1836, 1635, 3264, 11, "5796", 3, "Full / Full half / Half / Centre" },   /* UI1 (UK14): + Full half (FS4); UI2 (FX650): pv = jen volby Preview, napoveda <= 700 px (tools/menu_help_width.py) */
    { "3.3K 2.39", 5, "2.39:1", 1366, 1635, 3264, 11, "5796", 3, "Full / Half / Centre" },
    { "3.3K 2.35", 6, "2.35:1", 1388, 1635, 3264, 11, "5796", 3, "Full / Half / Centre" },
    { "3.5K 2.39", 5, "2.39:1", 1472, 1795, 3520, 9, "3520", 5, "Full / Centre" },   /* CZ1/CZ3: sada 1795 / 1799 podle Preview (cm_35p) */
    { "3.5K 2.35", 6, "2.35:1", 1498, 1795, 3520, 9, "3520", 5, "Full / Centre" },
    { "3K 16:9", 10, "16:9", 1728, 1635, 3072, 8, "3072", 3, "Full / Half / Centre" },
    { "3K 2.39", 5, "2.39:1", 1286, 1635, 3072, 8, "3072", 3, "Full / Half / Centre" },
    { "3K 2.35", 6, "2.35:1", 1308, 1635, 3072, 8, "3072", 3, "Full / Half / Centre" },
    { "2.8K 16:9", 10, "16:9", 1620, 1635, 2880, 7, "2880", 3, "Full / Half / Centre" },
    { "2.8K 2.39", 5, "2.39:1", 1206, 1635, 2880, 7, "2880", 3, "Full / Half / Centre" },
    { "2.8K 2.35", 6, "2.35:1", 1226, 1635, 2880, 7, "2880", 3, "Full / Half / Centre" },
    { "2.5K 16:9", 10, "16:9", 1440, 1635, 2560, 6, "2560", 3, "Full / Half / Centre" },
    { "2.5K 2.39", 5, "2.39:1", 1072, 1635, 2560, 6, "2560", 3, "Full / Half / Centre" },
    { "2.5K 2.35", 6, "2.35:1", 1090, 1635, 2560, 6, "2560", 3, "Full / Half / Centre" },
    { "2K 16:9", 10, "16:9", 1080, 1641, 1920, 4, "1920", 3, "Full / 1:1" },   /* FX299: Full = K5 1643, 1:1 = 1641 (cm_2kp) */
    /* X0 (29.10., recon — research_2026_10_29_uhd): sirsi / vyssi CENTER_Z (czw_tab); nahled Full / Full half / Half / Centre (X0F1–X0F5, x5w = sada Full);
     * prehravac P5 = X0 Full presetu klipu (FX649 P5X0: cm_p5x0_ok — jen kdyz sadu prijme vystup: LCD, od K-H1x 24.11. i HDMI 1080 = radky X0 v lvfix x5h_tab).
     * Na konec tabulky (ulozene indexy cm_p11 beze zmeny; seznam Resolution radi cm_lists podle sirky). Vyska = calc_res_y oriznuta na max_res_y (hi − 62). */
    { "4K 2.71", 3, "2.67:1", 1510, 2025, 4096, 10, "4096", 5, "Full / Full half / Half / Centre", 2 },   /* X0F5: Full = sada 2025, Full half 2029, Half 2027 (lvfix, k4/ROWS_4K.md) */   /* stav: na kamere neovereno (drive „- TEST“ v UI; user 07.11. stav testu jen v komentari) */   /* 4096×1510 (2.67 ⇒ 1537 > max 1510) */
    { "UHD 2.50", 4, "2.50:1", 1536, 1905, 3840, 10, "4096", 5, "Full / Full half / Half / Centre", 1 },   /* X0F1: Full = sada 1905 (lvfix), Centre = nativni x5 stred */   /* U1 (12.11.): driv UHD 2.39 3840×1604 (−3, mezera 3,72 ms) ⇒ cteni 0x63E; index radku beze zmeny ⇒ ulozeny config ukaze UHD 2.50 */  /* stav: na kamere neovereno */  /* 3840×1604 (4096 ⇒ max_res_x 3840; 2.39 ⇒ 1606 > max 1604) */
    { "3K 1.60", 12, "3:2", 1920, 1545, 3072, 8, "3072", 5, "Full / Full half / Half / Centre", 3 },   /* X0F1: Full = sada 1545 */     /* stav: na kamere neovereno */     /* 3072×1920 (3:2 ⇒ 2049 > max 1920) */
    /* 2K32 (29.10., user „opengate 1920x1280 v 1:1“ = O4; memory research_2026_10_29_2k32): cteni 3.3K x5 (33K) jako 2K 16:9, zaznam 1920×1280 (3:2 ⇒ 1281 ⇒ 1280)
     * @ RAW 824..2743 × 338..1617; nahled jen Full = K5 1643 (sada 1641 kryje 1184 r. < 1280) s ramovanim x5rc ⇒ LCD 720×480 [E /ml_5d/analysis_2k32/emu_lcd_2k32.py].
     * Na konec tabulky (ulozene indexy cm_p11 a T2 lvtest beze zmeny). */
    { "2K 3:2", 12, "3:2", 1280, 1643, 1920, 4, "1920", 3, "Full" },
    /* C220 (12.11., user „3.5K 2.20“ misto nemozne 3.5K 16:9 — senzor ve 24p necte 3520×1980, memory research_2026_11_12_35k_169/SYNTEZA.md): 3520×1600 = max zaznam
     * cteni 3.5K Full REC (1803, hi 0x67E) [M T2 3584×1600 sada 1803 18 klipu 0 chyb]; r. 60..1659 ve vsech Preview (C35_HCEN ⇒ crop_c35t); LCD x5rc [E emu_lcd_35k_220].
     * Na konec tabulky (ulozene indexy cm_p11 a T2 lvtest W11(0..18) beze zmeny; Aspect ratio 3.5K = 2.39 / 2.35 / 2.20 v poradi tabulky). */
    { "3.5K 2.20", 7, "2.20:1", 1600, 1795, 3520, 9, "3520", 5, "Full / Centre" },
};   /* FX174: nahled Fast (1635) / Full res (1636 a1T) volbou „Preview“ (cm_fr) */   /* FX168 I1: sada V624 (1632×608, a1 = cely zaber od I2) */
#define CM_P11_N ((int)(sizeof(cm_p11t) / sizeof(cm_p11t[0])))
static int cm_p11e(void);   /* P5: efektivni 1x1 preset (prepis prehravace cm_play_p11 ma prednost pred configem cm_p11) */
#define CM_P11 (cm_p11t[cm_p11e()])
static inline int cm_czf(int x5w) { return x5w == 1795 || x5w == 1905 || x5w == 1545 || x5w == 2025; }   /* X0F1: CENTER_Z s volbou Preview Full / Centre (cm_35p): 3.5K, UHD 2.50, 3K 1.60; X0F5: + 4K 2.71 */
#define CM_33K_IDX 3   /* crop_presets_5d3[3] = CROP_PRESET_33K */
/* X5T1 (11.10.2026) — 3.3K: sirsi develop nahledu (krok k celemu zaberu, memory research_2026_10_11_x5_sirka/W_SET.md). Jen RAM (po zapnuti
 * vzdy nativ). crop_x5_w_req = volba v menu (lvfix podle ni hned prepise te2 radky x5 — plati az pri initu); crop_x5_w = APLIKOVANA sirka,
 * nastavi se tesne pred restartem LV (cm_lv_apply / cm_lv_apply_menu) ⇒ okno 383D4/DC tady i sada lvfix (SSLT/SSDEV) se prepnou pri tomtez initu. */

/* PX1 (04.10.): docasny rezim pro prehravac lvfix (crop_mood_play) — jen RAM, config crop.cm_mode se nemeni
 * (vypnuti foťaku behem prehravani ⇒ po startu puvodni rezim). 0 = zadny, 1 = 1x3 5.7K 2.46, 2 = 3x3 1080p 3:2. */
static volatile int cm_play_ovr = 0;
/* T2v9 (FX330 [M]: T2 nahral 3.3K 16:9 pres prepis prehravace ⇒ sada K5 1643 misto K9 1649 ⇒ RD 11,5 ms, komprese 1 s, ASSERT 4225): crop_mood_play | 0x1000
 * = prepis jako VYBER V MENU (Preview, sady K9/2K/3.5K, lupa, bitova hloubka 3x3 podle configu) — jen STABLE test (lvtest), prehravac bez bitu beze zmeny. */
static volatile int cm_play_cfg = 0;
static volatile int cm_play_fr = -1;   /* HFR60: lvtest T2 cast „3x3 HFR“ — radek Frame rate pro prepis 3x3 s 0x1000 (id cm_frt; -1 = 23.976 jako driv); jen RAM */
#define CM_EFF (cm_play_ovr ? cm_play_ovr : (int)cm_mode)
/* P5 (20.10., user „implementace pro vsechny momentalni mody do prehravace“): cm_play_ovr 4 = 1x1 preset klipu cm_play_p11 s Preview Full (jen RAM, config
 * cm_mode/cm_p11/cm_fr/cm_35p ani mlv_lite Resolution se nemeni ⇒ vypnuti fotaku behem prehravani = po startu puvodni rezim). CM_11 = efektivne Crop mood 1x1. */
static volatile int cm_play_p11 = -1;
/* PLAY54 (19.11., user: klip 5.4K 2.39 / 2.35 v prehravaci neni az ke stranam, zive LV ano): geometrie prepisu prehravace 1x3 = crop_mood_play(1 | g << 16),
 * jen g 1 (2.39) / 2 (2.35) ⇒ ratios cm_rt13[g] = g ⇒ cteni 0x093A011B a klic cm_geo() = g (lvfix te2 13X c13x_t[g], LCD 720×300) jako zive LV toho presetu.
 * 0 = 2.46 jako driv (ostatni orezy 13X, 4.1K = mode 3, galerie). Jen RAM; navrat crop_mood_play(0) ⇒ 0. */
static volatile int cm_play_g13 = 0;
/* P5: vyber 1x1 cile prehravacem (prep) v x1 ⇒ polling by hned sam vstoupil do x5 (konec crop_rec_polling_cbr: 33K/CENTER_Z && x1) DRIV, nez restart
 * cm_lv_apply_menu prepne crop_lv_target (lvfix) ⇒ do konce restartu drzet (max 10 s). Menu tohle resi tim, ze polling pod menu konci drive. */
static volatile int cm_p5_hold = 0, cm_p5_hold_t = 0;
int crop_mood_play_now(void) { return cm_play_ovr; }   /* PH5 export (weak, lvfix X5HZ): 4 = prepis prehravace 1x1 (P5) — nastavi cm_sync PRED restartem LV, lvfix podle nej vybere te2 */
#define CM_11 (cm_play_ovr == 4 || (!cm_play_ovr && cm_mode == 3 && !(cm_og & 1)))   /* OG3: 1x1 5.8K neni x5 rezim (zadna sada a1/K5, lupa, REC blok) */
#define CM_OG (cm_play_ovr ? 0 : cm_ogc())   /* OG3: efektivne cileny 5.8K (1) / 5.7K 1.53 (2) */
static int cm_p11e(void) { return (cm_play_ovr == 4 && (unsigned)cm_play_p11 < (unsigned)CM_P11_N) ? cm_play_p11 : ((unsigned)cm_p11 < (unsigned)CM_P11_N ? cm_p11 : 0); }
/* 13X: klic GEOMETRIE 1x3 (lvfix te2, lvplay trida, cm_lv_ratios) = ratios (0..3), u orezu uvnitr cteni 2.46 index pomeru 4..6. Pocita se z promennych, ktere cm_sync
 * nastavuje po 1 zapisu (ratios, crop_preset_index, cm_mode, cm_play_ovr, cm_ar) ⇒ zadna prechodna hodnota pro ctl_task lvfix (20×/s). Prehravac (cm_play_ovr) / 25p ⇒ ratios
 * (PLAY54: prepis 1 | g << 16 ⇒ ratios = cm_rt13[g] = g ⇒ cm_geo vrati g 1 / 2 bez vlastni vetve). */
static int cm_geo(void) { return (ratios == 0 && crop_preset_index == 1 && cm_mode == 1 && !cm_play_ovr && !crop_p25_req && cm_ari() >= 4) ? cm_ari() : ratios; }
int crop_rec_ratio(void) { return set_25fps ? -1 : cm_geo(); }   /* FX7 (lvfix #16): 0 2.46, 1 2.39, 2 2.35, 3 16:9; 13X: 4 2.20, 5 2:1, 6 UHD; 25p = -1 (jina geometrie) */
static void cm_13cut(int * l, int * r, int * b)   /* 13X: aktivni oblast RAW orezu uvnitr cteni 2.46 (raw_info_update_cbr — ne hak; jen RAM, zadne cteni HW) */
{
    const int g = cm_geo();
    if (g >= 4 && g < CM_AR_N && !crop_p25) { *l = cm_13sk[g][0]; *r = cm_13sk[g][1]; *b = cm_13sk[g][2]; }
}
static int cm_og_brun(void) { return CM_OG == 1 ? cm_og_b(1) - 1 : 0; }   /* OG3: registr 6014 pro update_patch_body (prehravac / stare Presets ⇒ 0 = vzorec presetu) */
static int cm_og_h3d(void) { return (CM_OG == 1 && cm_ogfi() == 0) ? CM_OG_H3D74 : 0; }   /* FX679: posun HEAD3 pozadovany (5.8K 7.4) */
/* OG3 export (weak) pro lvfix (OG2 nahled, KONFIG, LVR) a lvplay: cfg 0 = efektivni volba (1 5.8K, 2 5.7K 1.53, 0 jinak), 1 = pozadavek nahledu OG2
 * (1 Full, 2 Centre; 0 = Crop mood ho nechce), 2 = fps×1000 volby, 3 = radku B volby, 4 = registr B aplikovany v haku (0 = vzorec presetu), 5 = volba z configu (cm_ogc) */
/* v1.0 (TEST_V10 C 04.11.2026 [M]): nahled OG2 z RAM (nova polozka) neprosel — ruzovy nadech, 7.4 mozaika (ch4 pri RD 43/68), v 5.8K po nem stoji SD cast
 * spanningu (REC sam stop 5/5) ⇒ 5.8K / 5.7K 1.53 s nahledem Canonu jako puvodni presety (memory project_test_TEST_V10_cast_C_2026_11_04). Paka lvdbg
 * „Open gate preview (test)“ Full / Centre zustava pro vyvoj (v1.1: 1).
 * OG5 (17.11.2026): pricinne opraveno — ruzova = faze Bayer (FX654, HLAVNI_POZNATEK_OG2_ruzova_faze_Bayer), kratky REC 5.8K = sloty (SRM2 FX656, SLOT2 FX663),
 * ne nahled ⇒ 5.8K Preview Full / Centre z RAM jako produkt (lvfix OG2; za REC lvfix OG5 pri 5 / 6 fps). 5.7K 1.53 dal nahled Canonu (bez mereni v novem stavu);
 * HDMI dal nahled Canonu (OG2 jen LCD cesta). FX679: 7.4 fps zpet (HEAD3 hi + 1), za REC 7.4 nahled Centre (lvfix OG5).
 * UK40: pak CM_OG_RAMPRV (1 od OG5) pryc, vetev „5.8K nahled Canonu“ odstranena. */
int crop_mood_og(int cfg)
{
    const int k = CM_OG;
    switch (cfg)
    {
        case 0: return k;
        case 1: return (&lvfix_ext && lvfix_ext) ? 0 : k == 1 ? (cm_ogp ? 2 : 1) : k == 2 ? 1 : 0;   /* HDMI (lvfix H1) ⇒ nahled Canonu (OG2 jen LCD cesta); FX677: 5.7K 1.53 z RAM (Full = jedina volba;
                                     * Canon ukazoval jen orizlou horni cast [M user FX676]; OG2 ANAM [M 02.11./04.11.]: RD 10,0–13,8 ms, ch4 pri RD 0, zivost RAW 100 %);
                                     * FX679: 7.4 fps mimo REC Full / Centre podle volby (HEAD3 hi + 1 [M FX676]); za REC 7.4 vynuti Centre lvfix (OG5) */
        case 2: return cm_og_fps1k(k);
        case 3: return cm_og_b(k);
        case 4: return crop_og_b6014;
        case 5: return cm_ogc();
    }
    return 0;
}
/* FX177 (memory research_2026_10_16_zoom_ux/PLAN.md §1–2): Canon indikator zoomu („x5“ + ramecky polohy) v Crop mood 1x1 skryt — UpdateLvAvailableAreaIndicator
 * 0xFF637B38 kresli jen pri zoomu 5/10 ([r5,#0x50]); patch 1 instrukce ldr r0,[r5,#0x50] → mov r0,#0 ⇒ vzdy vetev skryti (cache index 0x560 volny [K]).
 * Bez haku a bez ulohy; ucinek od dalsiho rozhodnuti Canonu (start LV / zmena zoomu). crop_zi_ret: 0 aktivni, −99 neaktivni, jinak chyba patch (4 = sloty). */
#define ZI_ADDR 0xFF637D74u
#define ZI_ORIG 0xE5950050u   /* ldr r0,[r5,#0x50] */
#define ZI_NEW  0xE3A00000u   /* mov r0,#0 */
int crop_zi_ret = -99;
static void zi_apply(void)
{
    const int want = is_5D3 && CM_11 && !crop_zm && (lv_dispsize != 10 || zi_go);   /* P5: + prepis 1x1 prehravace */   /* FX180: zi_go = prechod 10× → 5× */   /* FX178: v rezimu zoomu (5×/10×) indikator Canonu videt */
    if (want && crop_zi_ret != 0) crop_zi_ret = patch_instruction(ZI_ADDR, ZI_ORIG, ZI_NEW, "crop_rec: hide Canon zoom indicator in 1x1");
    else if (!want && crop_zi_ret == 0) { unpatch_memory(ZI_ADDR); crop_zi_ret = -99; }
}
volatile int crop_cm_norec = 0;   /* FX191: 1x1 Crop mood ⇒ lvfix blokuje REC (ochrana ch4 v x5 zatim neni) */
/* BPP1 (16.10.2026): Crop mood 3x3 = crop_rec bez presetu ⇒ analogove snizeni (ADTG 888x za REC) se neaplikuje; Bit depth se tu splni
 * digitalnim ziskem mlv_lite (odbocka 0x12 + SHAD 08030, jako ML „12-bit lossless“ [M klipy M10 white 5586]). Hodnota = cilove bity (0 = 14). */
volatile int crop_cm_ldbits = 0;
/* FX275 (user 20.10. „Full stranou, nahradit aktualnim Full REC, 3 hodnoty; casem jen Full“): Preview = Fast / Half / Full, kde Full = drivejsi Full REC (K5 1643, 3.5K 1803).
 * Stara Full (O4 1639 / 3.5K 1799, nahled bez REC) zustava v kodu, jen mimo cyklus menu; ulozena hodnota se premapuje na Full.
 * FX348 (user 26.10.: Fast / Half nechat jen, kdyby za REC sly bez cerna a se stejnou delkou jako Centre) — nejdou: nas nahled za REC = develop RAW z RAM
 * (Full K9 zapis CF+SD 120–123 MiB/s [M FX347] vs bez nahledu Fast 126–127 [M FX346] / Centre 128 [M FX305]); RD Fast 23–31 ms se do okna ~8,9 ms vedle komprese
 * nevejde, Half (RD 5–7 ms) ukazuje stred 1:1, ktery Centre (nativni nahled Canonu) da bez zateze ⇒ v1 Preview = Full / Centre (i 3.5K).
 * Fast / Half / 3.5K Fast zustavaji v kodu mimo cyklus menu, ulozena hodnota se premapuje na Full. HALF1 (07.11.): Half (2) zpet v menu.
 * u13c (07.11., user „Fast nevracet“): vyvojova paka cm_oldfull (vsech 5 / 4 voleb vcetne Fast a Full (old)) smazana — menu = Full / Half / Centre, 3.5K Full / Centre. */
static void cm_norm(void) { if (cm_fr != 4 && cm_fr != 2 && cm_fr != 5) cm_fr = 3; if (cm_35p != 0 && cm_35p != 5 && cm_35p != 2) cm_35p = 3; }   /* X0F4: 2 = Half (X0; 3.5K ho bere jako Full) */   /* X0F3: 5 = Full half (X0) */   /* FX348: ulozena hodnota mimo menu (stary config 0 Fast / 1 Full (old), 3.5K 1 Fast / 2 Full (old)) ⇒ Full; HALF1: + Half (2) */
/* FS1 (11.11., user: „vratit ostrou variantu Full, za REC to dnes jede dele“): ostra sada K5 1643 i v 3.3K 16:9 (od FS4 = volba „Full“, hodnota 3)
 * (Full = K9 1649 od FX311, mekci). Jen LCD: na HDMI K5 za REC = Compression error -2/-3 [M FX521/FX522] ⇒ tam jako Full (K9).
 * Za REC bez HW brany komprese (lvfix FS3): FX596 [M] s branou ASSERT, FX597 [M] bez ni 566 sn. cisto; nahled za REC ~30 % snimku vynecha (FX241). */
static int cm_fs_preset(void) { return CM_P11.x5w == 1635 && CM_P11.w == 3264 && CM_P11.h == 1836; }
/* FS4 (11.11., user: „přejmenuj Full na Full half a Full sharp dej jako Full“): 3 = Full = ostrá K5 (LCD), 5 = Full half = K9 1649; na HDMI vždy K9. */
static int cm_fs_lcd(int fr) { return fr == 3 && !(&lvfix_ext && lvfix_ext); }
static int cm_step(int v, int delta, const int *seq, int n) { int i = 0; while (i < n && seq[i] != v) i++; if (i >= n) i = 0; return seq[(i + (delta < 0 ? n - 1 : 1)) % n]; }
/* REL1 B14 (R4 28.10.): 1x3 a 1x1 vnucuji casovace senzoru 23,976 (1x3 A 385 / B 2600, 1x1 A 472 / B 2121) a cele casovani FIRE
 * (blanking, HP casovace R5/1x1) je zmerene jen v Canon 1080p 23.976; Canon 25/30p (PAL/NTSC vychozi) a 720p 50/60 nikdy netestovane
 * ⇒ mimo opraveny rezim nic: Crop mood 1x3/1x1 = nativ Canonu (jako 3x3) + varovani v menu. cm_sync bezi v kazdem ticku pollingu ⇒
 * zmena v Canon menu (LV stoji) se projevi driv, nez LV znovu nabehne. 3x3 bere fps Canonu (beze zmeny). */
static int cm_fps_off(void) { return is_movie_mode() && video_mode_fps != 24; }
/* P25 (29.10.2026; memory research_2026_10_29_25p/IMPLEMENTACE.md, /ml_5d/analysis_25p/p25_okna.py): Frame rate 25 v Crop mood 1x3 / 1x1 pri Canon 1080p 23.976.
 * Casovani FIRE / a1 je zmerene jen pri 23,976 ⇒ 25p drzi VSECHNA okna v ms jako 24p (snimek 40,0 misto 41,7 ms):
 *  1x3: geometrie i FIRE beze zmeny (6804 0x0962011B / 0x093A011B, HEAD3 0x930) ⇒ jen kratsi radek: A 367 / B 2616 = 24,998 sn/s (MLV 24998/1000, −0,0075 %)
 *       ⇒ H3→VD 264 r. × 15,29 us = 4,04 ms (24p 3,98 [M]), rezerva SSLT 2272 → VD 5,26 ms (24p 5,26). Presne 25,000 by chtelo A 375 / B 2560 (H3→VD 3,25 ms
 *       ⇒ okno STOP→START pod prahem 2,73 ms [M FX251]) nebo A 320 (−17 %). A pod 385 v 1x3 nikdy nemereno (a1ex 3x3 1080p min 398, x5 510 „cerny pruh vpravo“
 *       [K fps-engio.c]; model 1:1 W/8 + 44 = 304) ⇒ TEST: pravy okraj RAW (lvfix P25); paka crop_p25a (A 367 / A 362) odstranena (RC13c).
 *  1x1 (33K x5): A 472 je na mezi senzoru (3424/8 + 44 [M]) ⇒ mene radku: A 480 / B 2000 = presne 25,000, cteni 6804 hi / HEAD3 1712 (cut 186 dole, zaznam na
 *       miste — crop_rec_ycut / mlv_lite) ⇒ blanking 288 r. × 20 us = 5,76 ms ≥ 5,37 [M FX267 3K 16:9, FX303 3.3K OB50] i v sadach Centre / 2K 1:1.
 *       Jen zaznam ≤ P25_11_HMAX (posledni radek zaznamu 59 + (1836 + h)/2 + RD K5 8 + RAW V hi−3 ≤ 1712): 3.3K/3K/2.8K 2.39 a 2.35, 2.5K vse, 2K.
 *       3.3K/3K/2.8K 16:9 (potreba 1899/1845/1799 r. ⇒ blanking 2,0–4,0 ms) a 3.5K (A 512 = mez, 5,06/4,84 ms) NE ⇒ jen 23.976.
 * Prehravac / T2 (cm_play_ovr) vzdy 23.976. Vychozi cm_25p 0 = beze zmeny (FX387). */
static CONFIG_INT("crop.cm_25p", cm_25p, 0);   /* P25: Frame rate 1x3 / 1x1 — 0 = 23.976, 1 = 25 */
#define P25_11_HMAX (2 * (P25_33K_HI - 71) - 1836)   /* = 1446: (1836 + h)/2 + 59 + 12 ≤ P25_33K_HI */
/* 1x1 25p ve v1.0 VYP (user 07.11.: „nechat na 1.1, zatím z menu pryč“): RAW černá ve 25p posunutá o ~1000 DN dolů, po kanálech jinak, podle scény
 * těsně pod obrazem (konec čtení 1712) [M M07-1304.M00, BLK1 1023; 24p nikdy]; příčina senzor/AFE, ne DIGIC [K research_2026_11_07_25p_zelena/ROM_OB.md].
 * 1 ⇒ volba Frame rate 25 v 1x1 zpět (menu, RATE, crop_p25 = 3). 3x3 25 fps (cm_frt) tím netknuto. */
#define P25_11_ON 0
static int p25_cap(int mode, int p11)   /* umi preset rezimu 25p? (jen 1x1 cteni 33K se zaznamem ≤ P25_11_HMAX r.) */
{
    /* 1x3 25p VYP (user 29.10., test FX400: pruhy v nahledu rostou + Err70); kod 1x3 25p (25x / A367) odstranen pri uklidu RC13c — historie tag v1zzzzx / dev/25p */
    return P25_11_ON && mode == 3 && (unsigned)p11 < (unsigned)CM_P11_N && cm_p11t[p11].cp == CM_33K_IDX && cm_p11t[p11].h <= P25_11_HMAX;
}
static int cm_25p_ok(int mode) { return p25_cap(mode, cm_p11e()); }   /* P25: pro menu Frame rate (integrace FPS1 3x3: radek „25“ jen kdyz 1) */
static int p25_code(int mode, int p11) { return (cm_25p && !cm_fps_off() && !cm_ogc() && p25_cap(mode, p11)) ? 3 : 0; }   /* kod crop_p25 pro volbu (jen 1x1 = 3); OG3: 5.8K / 5.7K 1.53 nikdy 25p */
/* HFR1 (28.10., user „HFR rezimy do Crop mood s cistym nahledem a prehravanim v nasem prehravaci, stare Presets postupne pryc“;
 * memory research_2026_10_28_vecer/R9 K1): Crop mood 3x3 → Frame rate „39“ (driv „40“) = stary preset „mv1080p 40fps“ s B 1551 (K2a) (crop_presets_5d3[14], reg_override_mv1080_mv720p).
 * FPS1 (29.10.): Frame rate = tabulka cm_frt (u reg_override_mv1080_mv720p): kazdy radek s a != 0 = preset 14 s casovaci radku, geometrie 6804 nativni 0x0528011B
 * ⇒ nahled Canonu 3:2 beze zmeny, lvfix FIRE se nezapne (crop_preset_index != 1), zaznam 1920 x h radku. Bit depth jako 3x3 digitalne (bitdepth 0, crop_cm_ldbits).
 * Jen Canon 1080p 23.976 (user 29.10.: Canon menu neprepinat; casovani merene jen tam, jako REL1 B14), jinak nativ Canonu + varovani.
 * Prepis prehravace / T2 (cm_play_ovr 2) = 3x3 24p beze zmeny. */
#define CM_HFR_IDX   14      /* crop_presets_5d3[14] = CROP_PRESET_mv1080_mv720p (poradi tabulky se nemeni — indexy 1/3/5 cte lvfix/lvplay) */
static int cm_hfr_off(void) { return is_movie_mode() && (video_mode_fps != 24 || video_mode_resolution != 0); }
static int cm_fr_row(int id) { for (int i = 0; i < CM_FR_N; i++) if (cm_frt[i].id == id) return i; return 0; }   /* neznamy id (cfg z novejsiho buildu) ⇒ 23.976 */
static const cm_fr_t * cm_fr_cfg(void) { return &cm_frt[cm_mode == 2 ? cm_fr_row(cm_hfr) : CM_FR_40]; }   /* volba: Crop mood 3x3 = volba; stare Presets (index 14) = 40p */
static int cm_fr_720(const cm_fr_t * r) { return r->cp7 && is_720p() && (video_mode_fps == 50 || video_mode_fps == 60); }   /* v1.0: puvodni 720p preset radku pobezi */
#define CM_T2FR (cm_play_ovr == 2 && cm_play_cfg && cm_play_fr >= 0)   /* HFR60: T2 prepis 3x3 s radkem Frame rate */
static const cm_fr_t * cm_fr_req(void) { return CM_T2FR ? &cm_frt[cm_fr_row(cm_play_fr)] : cm_fr_cfg(); }   /* cil (HFR60: + T2 prepis; bez nej = cm_fr_cfg jako driv) */
/* HFR60: radek se zmensenou sadou (dev) jen kdyz ji lvfix umi pripravit (LV fix ON, bez HDMI — te2 jen pro LCD) a bez Dual ISO (Timer B ≡ 3 mod 4 by posunul
 * okno, dual ISO v HFR vyrazeno); jinak nativ 23.976 + varovani v menu. Radky bez dev beze zmeny. */
extern volatile uint32_t __attribute__((weak)) lvfix_hfr_ok;
static int cm_fr_ok(const cm_fr_t * r) { return !r->dev || (&lvfix_hfr_ok && lvfix_hfr_ok && !dual_iso_is_enabled()); }
static int cm_33h(void) { const cm_fr_t * r = cm_fr_req(); const int h = (r->cp7 && !CM_T2FR) ? r->h7 : r->h; return (cm_p33 == 1 && h > 1080) ? 1080 : h; }   /* P33: vyska zaznamu 3x3 */
static const char * cm_33ar(void) { return cm_p33 == 1 ? "16:9" : "3:2"; }
/* C169 (02.11., user test FX473: „orez spravny, ne simulovany“): export (weak) pro lvfix — Crop mood 3x3 16:9 s radkem bez dev (23.976 / 25 / 40) ⇒ lvfix
 * orizne nahled na radky zaznamu (memory research_2026_11_02_3x3crop/R1_SYNTEZA.md); bez lvfix (LV fix OFF, HDMI / AV) Canon pruhy jen podle ui.cbars.
 * Prehravac (cm_play_ovr) ne. Nahrazuje UI2 crop_mood_canon169 (Canon pruhy ponechane = „simulovany“ orez, user odmitl). */
static volatile int cm_play_169 = 0;   /* C169: prepis prehravace 3x3 S orezem 16:9 (crop_mood_play 2 | 0x2000: klip 3x3 16:9 z 1x3 / 3x3 3:2) */
static int cm_c169_row(const cm_fr_t * r) { return !r->dev && r->fps1k <= 25000; }   /* FX474 [M]: 40p s orezem ⇒ zasek ch5 po REC (2× LAD) ⇒ jen 23.976 / 25 */
int crop_mood_c169(void) { return cm_play_ovr ? (cm_play_ovr == 2 && cm_play_169) : (cm_mode == 2 && cm_p33 == 1 && cm_c169_row(cm_fr_req())); }   /* prehravac vzdy 24p */
static int cm_c169_cfg(void) { return cm_mode == 2 && cm_p33 == 1 && cm_c169_row(cm_fr_cfg()); }   /* C169 podle konfigurace (bez prepisu prehravace) — dotaz PX5 na navrat */
static int cm_3x3_idx(void) { const cm_fr_t * r = cm_fr_cfg(); if (cm_mode != 2) return 0; if (r->cp7) return cm_fr_720(r) ? r->cp7 : 0;   /* v1.0: 45–59.94 = puvodni 720p preset, HFR60 z configu ne */
    return (r->a && !cm_hfr_off()) ? CM_HFR_IDX : 0; }   /* preset 3x3 z configu (bez prepisu prehravace) */
static int cm_3x3_t2idx(void) { const cm_fr_t * r = cm_fr_req(); return (r->a && !cm_hfr_off() && cm_fr_ok(r)) ? CM_HFR_IDX : 0; }   /* HFR60: preset T2 prepisu 3x3 s radkem */
/* export (weak) pro lvfix (SK_MODE, KONFIG, LVR) a lvplay (lv_mode_of). cfg 0 = fps×1000 radku, na ktery crop_rec cili (preset 14 vybran; 0 = nativ / fps Canonu);
 * 1 = id volby v menu (crop.cm_hfr); 2 = A << 16 | B a 3 = HEAD3 << 16 | HEAD4 radku, ktery v presetu 14 BEZI (0 = preset 14 neaktivni); 4 = pocet zachyceni radku. */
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
        case 5: { const cm_fr_t * t = cm_fr_req();   /* HFR60: dev CILE (pro te2 LCD + okno histogramu v lvfix pred re-initem), 0 = nativni geometrie */
                  return (is_5D3 && crop_presets && CROP_PRESET_MENU == CROP_PRESET_mv1080_mv720p && t->dev && is_movie_mode() && !cm_hfr_off()) ? t->dev : 0; }
        case 6: return (int)crop_hfr_run;   /* HFR60: bezici dev << 16 | r6804hi */
        case 7: return (int)cm_hk_sub;      /* HFR60: substituci klicu v pair listech */
        case 8: return (int)cm_hk_x4;       /* HFR60: vynucenych zapisu 08B64/37AD0/08B6C/2E03C */
        case 9: return (int)cm_fr_fb;       /* HFR60: pojistka (radek dev zachycen bez te2 ⇒ radek 39 fps) */
        case 10: return run ? r->id : -1;   /* FX719: id BEZICIHO radku (1 = 3x3 39 fps) — lvfix/lvdbg poznavaji 3x3 39 fps podle nej, ne podle B */
    }
    return 0;
}
static void cm_legacy_sync(void)   /* LEG1: viditelnost stareho menu + nulovani jeho skrytych pak (pred vetvemi cm_sync — Crop mood smi paku nastavit po nem) */
{
    cm_menu_vis();   /* MENU1: viditelnost staré / Crop mood (sloty placeholderů jádra) */
    if (cm_legacy) return;
    zoomaid = 0; x3crop = 0; isoclimb = 0; isoauto = 0; isoaverage = 0; framestop = 0; frameburst = 0;
}
static void cm_sync(void)
{
    cm_norm();   /* FX275 */
    cm_legacy_sync();   /* LEG1 */
    zi_apply();   /* FX177 */
    crop_p25_req = cm_play_ovr ? 0 : p25_code(cm_mode, cm_p11e());   /* P25: aplikace az se startem LV / zoomem (crop_p25); prehravac / T2 vzdy 23.976 */
    crop_cm_norec = CM_11 ? 1 : 0;   /* FX191; P5: + prepis 1x1 */
    {   static const int ldb[5] = { 0, 8, 9, 10, 12 };   /* BPP1: bitdepth_cfg 0 14 b, 1 8, 2 9, 3 10, 4 12 */
        crop_cm_ldbits = ((cm_play_ovr ? cm_play_ovr == 2 && cm_play_cfg : cm_mode == 2) && (unsigned)bitdepth_cfg < 5u) ? ldb[bitdepth_cfg] : 0; }   /* T2v9: + prepis 3x3 jako config */
    {   int pw = CM_P11.x5w;   /* FX168: sada nahledu presetu (CM_P11.x5w); UK6: testovaci prepsani sirky (X5AT) pryc */
        const int pov = cm_play_ovr == 4 && !cm_play_cfg, fr = pov ? 3 : cm_fr, p35 = pov ? 3 : cm_35p, zm = crop_zm && !pov;   /* P5: prepis = Full, bez lupy */
        if (pw == 1635 && fr) pw = (fr == 4) ? 0 : (fr == 2) ? 1637 : (fr == 3 || fr == 5) ? 1643 : 1639;   /* FX237: 3 = Full REC (K5 1643); FS4: 5 = Full half (⇒ K9 nize) */   /* FX300: 4 = Centre = nativni x5 stred (jako 3.5K Centre) */
        if (pw == 1795) pw = (p35 == 3 || p35 == 5 || p35 == 2) ? 1803 : p35 ? 1795 : 0; if (pw == 1905 || pw == 1545 || pw == 2025) pw = !p35 ? 0 : (p35 == 5) ? pw + 4 : (p35 == 2) ? pw + 2 : pw; if (pw == 2025) pw = 2031;   /* FX633: 4K Preview Full = sada „Full ¾“ 2031 (K-C; 2025 za REC nad rozpoctem [M FX632], k uklidu po potvrzeni FX633) */   /* X0F5: 4K 2025 / 2029 / 2027 */   /* X0F4: 2 = Half (X0 1907 / 1547); 3.5K Half nema ⇒ Full 1803 (2 = Full (old) 1799 uz jen ze stareho configu, cm_norm ji dosud prevadel na 3) */   /* CZ1/CZ3: 3.5K Centre = nativni stred (jako FX191), Fast 1795, Full 1799; FX244: Full REC 1803 */
        if (pw == 1641 && (pov || !cm_2kp || (&lvfix_ext && lvfix_ext))) pw = 1643;   /* FX299: 2K Full = K5 (nahled za REC); prehravac vzdy K5; FX524: na HDMI vzdy K5 (1641 = V 27/32 na radcich 1620
                       * ⇒ zaluzie od sl. 1280 jako FX518 [M]; 2K Full se zoomem X5HZ 1620×918) — bypass 1920×1080 = research_2026_11_07_hdmi_rest K2 (neovereno) */
        if (pw == 1643 && crop_k9 && !pov && !cm_fs_lcd(fr) && CM_P11.w == 3264 && CM_P11.h == 1836) pw = 1649;   /* FX311 K9 (RD krok 9, plynulejsi nahled za REC) = od FS4 „Full half“ (5) a Full na HDMI; Full na LCD = K5; prehravac (pov) K5 */
        crop_cm_2kp_v = cm_2kp;
        crop_x5_w_req = CM_11 ? (zm ? 0 : pw) : 0;   /* P5: + prepis 1x1 */
        crop_x5_rec_req = (crop_x5_w_req && CM_P11.x5w && !(CM_P11.w == 3264 && CM_P11.h == 1836 && crop_x5_w_req != 1643 && crop_x5_w_req != 1649 && crop_x5_w_req != 1637)) ? ((CM_P11.w << 16) | CM_P11.h) : 0; }   /* HALF5: + Half (vychozi radek 1637 neni tvar 16:9 ⇒ i 16:9 pres x5rc) */   /* FX311: + K9 */   /* FX237: K5 i 16:9 pres x5rc (LCD 31/56 ⇒ 405) */   /* FX193: orez nahledu = zaznam (3.3K 16:9 beze zmeny) */   /* FX161: + 1634/1635 (index 30/31, tester) */   /* FX160: + 1632 (index 29, tester) */   /* X5T1/X5T7/X5T8 */
    crop_czw_req = CM_11 ? CM_P11.czw : 0;   /* X0: varianta cteni CENTER_Z (UHD / 4K / 3K vys.) — i s HDMI (cteni a REC beze zmeny) */
    crop_c35t_req = (CM_11 && CM_P11.x5w == 1795 && CM_P11.h > C35_HCEN) ? 1 : 0;   /* C220: 3.5K 2.20 (1600 r.) ⇒ cteni 1803 v cele 3.5K rodine; 2.39 / 2.35 (<= 1530) beze zmeny */
    /* X5H: K9 1649 na HDMI jen se zoomem X5HZ (FX522 tabulka); bez nej ZADNE prehozeni na K5 (FX522 [M] klip 3: zoom OFF ⇒ K5 ⇒ Compression error -2/-3 ⇒ data corruption,
     * jako FX330/FX521) ⇒ sada na HDMI nesmi ⇒ cm_x5_commit Centre (REC funguje, nahled nativni x5). */
    cm_x5_rej = (&lvfix_ext && lvfix_ext && crop_x5_w_req && !cm_x5h()) ? 1 : 0;   /* HP2: sadu ODMITL vystup (ne volba usera Centre) */
    if (&lvfix_ext && lvfix_ext && !cm_x5h()) { crop_x5_w_req = 0; crop_x5_rec_req = 0; }
    crop_x5_h169_req = (crop_x5_w_req == 1637 && CM_11 && CM_P11.w == 3264 && CM_P11.h == 1836) ? 1 : 0;   /* HALF2: 3.3K 16:9 Half ⇒ lvfix OB50 / Half-lean (HXH1: i na HDMI 1080 — Half X5HC; Centre jen na neoverenem vystupu ⇒ 0) */   /* HDMI H1 (R10 A4): externi vystup ⇒ 1x1 nahled Centre = nativni x5 (jako Preview Centre / lupa crop_zm); X5H: s pakou a sadou X5H Full;
                                                                             * sady X5T1/a1/O4 jsou jen pro LCD; rezim, cteni senzoru i REC beze zmeny */
    if (cm_play_ovr == 4) {   /* P5: prehravac 1x1 klipu = jeho preset (33K / CENTER_Z), Preview Full */
        crop_preset_index = CM_P11.cp; ratios = 0; set_25fps = 0; bitdepth = bitdepth_cfg; return;
    }
    if (cm_play_ovr == 1 || cm_play_ovr == 3) {   /* PX1: prehravac 1x3 klipu = 5.7K 2.46 (6804 0x0962011B, jen tam FIRE prehravac);
                                                 * CM53 (08.10.): 3 = 1x3 16:9 (4.1K klip) ⇒ ratios 3 ⇒ lvfix LCD geometrie FX62 (720×399) jako LV nahled */
        crop_preset_index = 1; ratios = cm_play_ovr == 3 ? 3 : cm_rt13[cm_play_g13]; set_25fps = 0; bitdepth = bitdepth_cfg; return;   /* PLAY54: 1 | g ⇒ cteni 2.39 / 2.35 (cm_geo = ratios = g) */
    }
    if ((cm_mode == 1 || cm_mode == 3) && cm_fps_off()) {   /* REL1 B14: Canon fps != 23.976 ⇒ nativ (crop_rec OFF, lvfix se nezapne) */
        crop_preset_index = 0; ratios = 0; set_25fps = 0; bitdepth = 0;
        crop_x5_w_req = 0; crop_x5_rec_req = 0; crop_cm_norec = 0; crop_czw_req = 0; crop_c35t_req = 0;   /* X0; C220 */
        return;
    }
    if (CM_OG) {   /* OG3: 5.8K = crop_presets_5d3[12] (FULLRES_LV), 5.7K 1.53 = [13] (anamorph_fullres); CM_11 0 ⇒ zadna sada x5 / REC blok / lupa (vyse) */
        crop_preset_index = cm_ogt[CM_OG].cp;
        ratios            = 0;                 /* stare presety pomer nectou (6804 pevne) */
        set_25fps         = 0;
        bitdepth          = bitdepth_cfg;      /* analog za REC (reg_override_bits) jako stary preset */
        return;
    }
    if (cm_mode == 2 || cm_play_ovr == 2) {                        /* CM5: 3x3 1080p 3:2 = crop_rec OFF (nativni 1080p) + mlv_lite 1920 x 3:2 */
        crop_preset_index = CM_T2FR ? cm_3x3_t2idx() : cm_play_ovr ? 0 : cm_3x3_idx();   /* HFR1: Frame rate 40 ⇒ preset 40p (geometrie nativni); prehravac / T2 vzdy 24p; HFR60: T2 cast „3x3 HFR“ = radek */
        ratios            = 0;
        set_25fps         = 0;
        bitdepth          = 0;
    } else if (cm_mode == 1) {
        crop_preset_index = 1;                 /* crop_presets_5d3[1] = CROP_PRESET_1x3 (5.7K) */
        ratios            = cm_rt13[cm_ari()];   /* 13X: 2.20 / 2:1 / UHD = cteni 2.46 (orez jen aktivni oblast RAW + te2 lvfix) */
        set_25fps         = 0;                 /* cm_fps 0 = 23.976 */
        bitdepth          = bitdepth_cfg;      /* CM6: stejny Bitdepth jako stare menu (CM5 vnucoval 14 bit ⇒ ASSERT mlv_lite.c:2828 pri REC, stare menu OK) */
    } else if (cm_mode == 3) {                 /* CM54: 1x1 3.3K (x5) */
        crop_preset_index = CM_P11.cp;   /* FX191: 33K nebo CENTER_Z dle presetu */
        ratios            = 0;                 /* ratios je jen pro 1x3 (vyska 6804); 33K ho necte */
        set_25fps         = 0;
        bitdepth          = bitdepth_cfg;
    } else if (!cm_legacy) {                   /* LEG1: stare menu schovane ⇒ Crop mood OFF = nativ Canonu (drive ulozeny Preset, vychozi anamorphic) */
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
static const char * p25_fpstxt(int c) { return c == 3 ? "25.000" : "23.976"; }   /* P25: fps podle kodu crop_p25 (MLV fps x1000) */
#define cm_help(info) MENU_SET_HELP("%dx%d, %s, %s fps, desqueeze %dx%d, 14b ~%d MB/s", \
    cm_13w(cm_ari()), cm_13h(cm_ari()), cm_arn[cm_ari()], p25_fpstxt(crop_p25_req), cm_13w(cm_ari()) * 3, cm_13h(cm_ari()), cm_13mbs(cm_ari()))   /* P25: fps volby; 25x: zaznam volby; 13X: odhad toku (CF 77–104 MB/s [M]) */
/* FX682 (user FX681: „u vsech polozek Crop mood souhrn zvolene konfigurace — vse vcetne ratio“): napoveda 1x1 = pomer ZAZNAMU (z nazvu presetu; .as je volba mlv_lite,
 * u 4K 2.71 „2.67:1“ a 3K 1.60 „3:2“ pred orezem vysky) a ZVOLENY nahled (driv seznam voleb). */
static const char * cm_pv11(void);
static const char * cm_ar11(void)
{
    static char b[12]; const char * n = CM_P11.name, * sp = n; while (*sp && *sp != ' ') sp++;
    if (!*sp) return CM_P11.as;
    sp++; int c = 0; for (const char * q = sp; *q; q++) if (*q == ':') c = 1;
    snprintf(b, sizeof(b), c ? "%s" : "%s:1", sp);
    return b;
}
#define cm_help11(info) MENU_SET_HELP("%dx%d, %s, %s fps. Preview: %s", CM_P11.w, CM_P11.h, cm_ar11(), p25_fpstxt(crop_p25_req), cm_pv11())   /* CM54; FX191: z tabulky; P25: fps volby; FX682 */

/* CM55 (user 11.10.): poradi v menu OFF / 1x1 / 1x3 / 3x3. Ulozena hodnota crop.cm_mode beze zmeny (0 OFF, 1 1x3, 2 3x3, 3 1x1);
 * menu ukazuje cm_mode_ui (jen RAM) ⇒ seznam (pickbox) i listovani maji stejne poradi. */
static int cm_mode_ui = 0;
static const int cm_ui2m[4] = { 0, 3, 1, 2 };
static int cm_m2ui(int m) { return m == 3 ? 1 : m == 1 ? 2 : m == 2 ? 3 : 0; }
static MENU_SELECT_FUNC(cm_mode_select)
{
    int p = cm_m2ui(cm_mode) + delta;   /* CM55: listuje se v poradi menu */
    while (p < 0) p += 4;
    while (p > 3) p -= 4;
    cm_mode = cm_ui2m[p]; cm_mode_ui = p;
    cm_sync();
    cm_mlv_set();
}
/* CM22/CM23 (04.10.) — volby mlv_lite (Resolution / Aspect ratio) zapsat HNED pri vyberu, primo do priv (= „easy path“
 * menu_set_str_value_from_script). CM5 je nastavoval az po zavreni menu z pollingu, protoze hard path pro „5796“
 * (posledni volba, mimo smycku i < max) cykli resolution_change_fine_value, ktera sirku orizne na max_res_x BEZICIHO
 * rezimu ⇒ ve 3x3 by 5796 nikdy nenastavila. Zapis priv zadny takovy strop nema. Skutecne rozliseni ukaze mlv_lite
 * sam az po restartu LV (potvrzeni SET v menu = CM23, nebo zavreni menu = CM9). mlv_lite se nemeni.
 * (CM22 navic prepisoval radky „RAW video“/„Resolution“ predpovedi z tabulky — user: nic falesneho ⇒ CM23 odstraneno.) */
static struct menu_entry * cm_raw_res = 0, * cm_raw_ar = 0;
static struct menu_entry * cm_child(struct menu_entry * e, const char * name)
{
    for (struct menu_entry * c = e ? e->children : 0; c; c = c->next)
        if (c->name && streq(c->name, name)) return c;
    return 0;
}
/* volba podle textu (overit, ze index je opravdu ta hodnota — jina verze mlv_lite ⇒ nic nezapsat) */
static void cm_pick(struct menu_entry * e, int idx, const char * val)
{
    if (e && IS_ML_PTR(e->priv) && e->choices && idx >= e->min && idx <= e->max && streq(e->choices[idx], val))
        *(int*)e->priv = idx;
}
/* HFR60: pomer zaznamu radku s kratsim ctenim — mlv_lite vyska = 1920 / pomer, oriznuta na aktivni radky ctení (6804 hi − 1 − 28, raw.c):
 * 45 16:9 = 1080 (aktivnich 1108), 48 1.85:1 = 1037 ⇒ clamp 1024 (aktivnich presne 1024), 50 2:1 = 960 (978), 59.94 2.50:1 = 768 (780). */
static void cm_33_ar(const cm_fr_t * r)
{
    if (r->h == 1080) cm_pick(cm_raw_ar, 10, "16:9");
    else if (r->h == 1024) cm_pick(cm_raw_ar, 9, "1.85:1");
    else if (r->h == 960) cm_pick(cm_raw_ar, 8, "2:1");
    else cm_pick(cm_raw_ar, 4, "2.50:1");
}
/* FX684 export (mlv_lite weak, RAW video menu): rozliseni ZAZNAMU zvoleneho rezimu, dokud ho zive LV jeste neukazuje; 0 = mlv_lite ukaze sve (raw_info).
 * User FX683 („zmena 3.3K → 3K a RAW je Full HD, az po vstupu do LV a zpet je OK; at se meni pokazde, co uzivatel potvrdi“): 1x1 (33K / CENTER_Z) dava RAW
 * zaznamu jen v x5 — vstup do x5 dela polling az MIMO menu (return pri menu_shown), potvrzeni SET v menu (CM23 → cm_lv_apply_menu) konci zoom bounce
 * v x1 (CM33) ⇒ pod menu raw_info = cteni x1 (~1920 sirka) a mlv_lite ukazuje to. Rozmery = tabulka presetu (CM_P11 w × h = zaznam mlv_lite
 * [M FX683 FX193 „mlv_lite 4096x1510 / 3520x1472 / 3264x1836“ = zaznam sady]). Jen ZOBRAZENI; zaznam a buffery pocita mlv_lite dal z raw_info (REC jen mimo menu, po x5).
 * OG (5.8K / 5.7K 1.53, FX683): RAW buffer vznika az OG1 ⇒ tabulka jen bez RAW bufferu (raw_ok 0). 1x3 / 3x3 se aplikuji v menu v x1 ⇒ zive raw_info plati. */
int crop_mood_rec_res(int *w, int *h, int raw_ok)
{
    const int k = cm_ogc();
    if (k) { if (raw_ok) return 0; *w = cm_ogt[k].w; *h = cm_ogt[k].h; return 1; }
    if (!is_5D3 || cm_mode != 3 || cm_play_ovr) return 0;
    const int active = patch_active ? crop_preset : CROP_PRESET_OFF;
    if (lv && lv_dispsize == 5 && active == CROP_PRESET_MENU && !cm_x5_pend()) return 0;   /* x5 se zvolenou sadou / orezem ⇒ zive raw_info = zaznam */
    *w = CM_P11.w; *h = CM_P11.h;
    return 1;
}
static void cm_mlv_set(void)
{
    if (cm_ogc()) {   /* OG3: 5796 ⇒ mlv_lite orizne na max_res_x (5784 / 1920); 3:2 ⇒ 5784x3856, v 1x3 (squeeze 1/3) 3841 ⇒ cela vyska 3760 */
        cm_pick(cm_raw_res, 11, "5796");
        cm_pick(cm_raw_ar, 12, "3:2");
        return;
    }
    if (cm_mode == 1) {   /* 5.7K: plna sirka; pomer jako custom mode 5.7K2.46 / crop_rec_needs_lv_refresh */
        static const int    ai[CM_AR_N] = { 10, 5, 6, 10, 7, 8, 10 };   /* 13X: + 2.20:1 (7), 2:1 (8), UHD 16:9 (10; max_res_x 1280 z cm_13sk) */
        static const char * as[CM_AR_N] = { "16:9", "2.39:1", "2.35:1", "16:9", "2.20:1", "2:1", "16:9" };
        cm_pick(cm_raw_res, 11, "5796");
        cm_pick(cm_raw_ar, ai[cm_ari()], as[cm_ari()]);
    }
    if (cm_mode == 2) {   /* 3x3 1080p 3:2 = custom mode FHD3.2; P33: 16:9 = 1920x1080 */
        cm_pick(cm_raw_res, 4, "1920");
        if (cm_fr_cfg()->dev) cm_33_ar(cm_fr_cfg());   /* HFR60: pomer podle vysky kratsiho cteni */
        else if (cm_p33 == 1) cm_pick(cm_raw_ar, 10, "16:9"); else cm_pick(cm_raw_ar, 12, "3:2");
    }
    if (cm_mode == 3) {   /* CM54: 3.3K = plna sirka (5796 ⇒ mlv_lite orizne na max 3264), pomer z presetu */
        cm_pick(cm_raw_res, CM_P11.ri, CM_P11.rs);   /* FX191: sirka zaznamu z presetu */
        cm_pick(cm_raw_ar, CM_P11.ai, CM_P11.as);
    }
}
/* T2v16 (25.10., FX343 [M]: T2 nahral 3.3K 2.39 jako 3264×1716 = 16:9 usera orezany na RAW, ne 3264×1366 jako vyber v menu — FX242 [M]):
 * prepis | 0x1000 (cm_play_cfg, jen lvtest T2) = jako vyber v menu i pro ZAZNAM ⇒ mlv_lite Resolution / Aspect ratio efektivniho rezimu (jako cm_mlv_set);
 * volby usera se ulozi pri 1. prepisu a vrati, jakmile cm_play_cfg skonci (navrat T2, prehravac bez 0x1000, crop_t2_restore z lvtest pri preruseni).
 * Prehravac a menu beze zmeny (cm_play_cfg 0). Jen RAM (priv), zadny restart LV navic — rozliseni vezme mlv_lite pri restartu LV prepisu / startu REC. */
static int cm_t2_res = -1, cm_t2_ar = -1;
static int cm_t2s_on = 0;   /* MX2: lvtest nastavil volby Crop mood jako menu (crop_mood_t2set / t2opt) — navrat do Crop mood = TESTOVANY rezim, volby usera vrati crop_t2_restore */
static void cm_t2_mlv(int on)
{
    if (!cm_raw_res || !cm_raw_ar || !IS_ML_PTR(cm_raw_res->priv) || !IS_ML_PTR(cm_raw_ar->priv)) return;
    if (!on && cm_t2s_on) { cm_mlv_set(); return; }   /* MX2: ulozene volby mlv_lite usera zustavaji (vrati crop_t2_restore), zaznam = zvoleny rezim testu jako menu */
    if (!on) { if (cm_t2_res >= 0) { *(int*)cm_raw_res->priv = cm_t2_res; *(int*)cm_raw_ar->priv = cm_t2_ar; cm_t2_res = cm_t2_ar = -1; } return; }
    if (cm_t2_res < 0) { cm_t2_res = *(int*)cm_raw_res->priv; cm_t2_ar = *(int*)cm_raw_ar->priv; }
    if (cm_play_ovr == 4) { cm_pick(cm_raw_res, CM_P11.ri, CM_P11.rs); cm_pick(cm_raw_ar, CM_P11.ai, CM_P11.as); }   /* CM_P11 = prepis (cm_p11e) */
    else if (cm_play_ovr == 2) { cm_pick(cm_raw_res, 4, "1920"); if (CM_T2FR && cm_fr_req()->dev) cm_33_ar(cm_fr_req()); else cm_pick(cm_raw_ar, 12, "3:2"); }   /* HFR60: T2 radek s kratsim ctenim */
    else if (cm_play_ovr == 1 && cm_play_g13) { cm_pick(cm_raw_res, 11, "5796"); cm_pick(cm_raw_ar, cm_play_g13 == 1 ? 5 : 6, cm_play_g13 == 1 ? "2.39:1" : "2.35:1"); }   /* PLAY54: = cm_mlv_set cm_ar 1 / 2 */
    else { cm_pick(cm_raw_res, 11, "5796"); cm_pick(cm_raw_ar, 10, "16:9"); }   /* 1x3 2.46 / 16:9 = cm_mlv_set cm_ar 0 / 3 */
}
static int cm_t2_fr0 = -1;   /* T2v19: Preview usera (cm_fr) pred 1. A_PREV lvtest; vraci crop_t2_restore */
static int cm_t2_35p0 = -1;   /* X0F1: Preview usera rodiny CENTER_Z (cm_35p) pred 1. A_PREV 0x100/0x103 */
static void cm_t2s_restore(void);   /* MX2 (nize, za cm_pset) */
void crop_t2_restore(void) { cm_play_fr = -1; cm_t2s_restore(); cm_t2_mlv(0); if (cm_t2_fr0 >= 0) { cm_fr = cm_t2_fr0; cm_t2_fr0 = -1; cm_sync(); } if (cm_t2_35p0 >= 0) { cm_35p = cm_t2_35p0; cm_t2_35p0 = -1; cm_sync(); } }   /* T2v16: lvtest pri preruseni testu (weak); HFR60: + radek T2; T2v19: + Preview */
void crop_mood_t2fr(int id) { cm_play_fr = (id >= 0 && cm_fr_row(id) == 0 && id != 0) ? -1 : id; }   /* HFR60 (weak, lvtest A_FR): radek Frame rate pro dalsi prepis 3x3 T2 (id cm_frt; neznamy ⇒ -1) */
/* 1x po nacteni mlv_lite: najit jeho polozky v Movie (stejny seznam jako Crop mood) */
static void cm_raw_find(void)
{
    if (cm_raw_res) return;
    struct menu * m = cm_menu[0].parent_menu;
    for (struct menu_entry * e = m ? m->children : 0; e; e = e->next)
    {
        if (!e->name || !streq(e->name, "RAW video")) continue;
        cm_raw_ar  = cm_child(e, "Aspect ratio");
        cm_raw_res = cm_child(e, "Resolution");
        return;
    }
}
/* FX200 (user 17.10.: v kazdem rezimu „Resolution“ + „Aspect ratio“ zvlast, pod tim presny rozmer „Recorded“): dva seznamy nad JEDINOU tabulkou
 * presetu rezimu (1x1 cm_p11t, 1x3 cm_p13, 3x3 jediny „1080p 3:2“). Jmeno presetu = „<rozliseni> <pomer>“ ⇒ seznamy se skladaji z nej (rozliseni
 * v poradi tabulky, pomery jen ty, ktere pro dane rozliseni existuji). Ulozene klice beze zmeny: crop.cm_p11 (index cm_p11t), crop.cm_ar + cm_preset (1x3).
 * K = sirka zaznamu (2.8K 2.39 = 2880x1206 je porad 2.8K); v 1x3 vysku dava senzor ⇒ uzsi pomer = mensi K (4.1K 16:9).
 * Nahrazuje FX192 dve polozky „Preset“ (FX198/199 duplicita jmen v check_duplicate_entries) — jmena polozek Crop mood jsou ted unikatni. */
#define CM_RMAX 10   /* X0: + 4K, UHD (8 bylo presne plne) */
static int cm_ui_res = 0, cm_ui_ar = 0, cm_nres = 1, cm_nar = 1;
static char cm_rbuf[CM_RMAX][8], cm_abuf[4][8];
static const char * cm_rch[CM_RMAX] = { "-" }, * cm_ach[4] = { "-" };
static int cm_amap[4];
static char cm_want[8] = "";   /* naposledy zvoleny pomer (RAM) — pruchod pres rozliseni bez nej (2K: 16:9 / 3:2) ho pri listovani rozlisenim neztrati */
static int cm_np0(void) { return cm_mode == 3 ? CM_P11_N : cm_mode == 2 ? 2 : CM_P13_N; }   /* P33: 3x3 3:2 + 16:9; OG3: presetu tabulky rezimu (bez virtualni polozky) */
static int cm_ogi(void) { return cm_mode == 3 ? 1 : cm_mode == 1 ? 2 : 0; }   /* OG3: volba rezimu za koncem tabulky (index cm_np0()); 0 = rezim ji nema (OFF, 3x3) */
static const char * cm_pn(int i) { if (i >= cm_np0()) return cm_ogt[cm_ogi()].name; return cm_mode == 3 ? cm_p11t[i].name : cm_mode == 2 ? (i ? "1080p 16:9" : "1080p 3:2") : cm_p13[i].name; }   /* OFF = seznam 1x3; P33; OG3 */
static int cm_np(void) { return cm_np0() + (cm_ogi() ? 1 : 0); }   /* OG3: + 5.8K (1x1) / 5.7K 1.53 (1x3) */
static int cm_pcur(void) { if (cm_ogc()) return cm_np0(); int i = cm_mode == 3 ? ((unsigned)cm_p11 < (unsigned)CM_P11_N ? cm_p11 : 0) : cm_mode == 2 ? (cm_p33 == 1) : cm_p13_idx(); return i < 0 ? 0 : i; }   /* OG3 */
static void cm_split(const char * n, char * r, char * a)   /* „2.8K 2.39“ ⇒ „2.8K“ + „2.39“ (buffery 8 B) */
{
    int k = 0, j = 0;
    while (n[k] && n[k] != ' ' && k < 7) { r[k] = n[k]; k++; }
    r[k] = 0;
    while (n[k] && n[k] != ' ') k++;
    while (n[k] == ' ') k++;
    while (n[k] && j < 7) a[j++] = n[k++];
    a[j] = 0;
}
static struct menu_entry * cm_ent(const char * name)   /* FX201: podle jmena (jmena v Crop mood jsou unikatni; priv se u 2 voleb meni, viz cm_pick2) */
{
    for (int i = 0; i < 32 && cm_menu[0].children[i].name; i++) if (!strcmp(cm_menu[0].children[i].name, name)) return &cm_menu[0].children[i];
    return 0;
}
static int cm_pw(int i) { if (i >= cm_np0()) return cm_ogt[cm_ogi()].sw; return cm_mode == 3 ? cm_p11t[i].w : cm_mode == 2 ? 1920 : cm_13w(cm_p13[i].ar) * 3; }   /* sirka zaznamu presetu (1x3 po desqueeze); OG3 */
static void cm_lists(void)   /* seznamy Resolution / Aspect ratio pro aktualni rezim a preset (+ max polozek pro pickbox) */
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
        if (!strcmp(r, rc) && cm_nar < 4) { strcpy(cm_abuf[cm_nar], a); cm_ach[cm_nar] = cm_abuf[cm_nar]; cm_amap[cm_nar] = i; if (i == cur) cm_ui_ar = cm_nar; cm_nar++; }
    }
    for (int k = 1; k < cm_nres; k++)   /* FX201 (user 17.10.): rozliseni vzdy od nejvetsiho (sirka), tabulka presetu (= ulozene indexy) beze zmeny */
        for (int m = k; m > 0 && rw[m] > rw[m - 1]; m--) {
            char t[8]; strcpy(t, cm_rbuf[m]); strcpy(cm_rbuf[m], cm_rbuf[m - 1]); strcpy(cm_rbuf[m - 1], t);
            int x = rw[m]; rw[m] = rw[m - 1]; rw[m - 1] = x;
        }
    for (int k = 0; k < cm_nres; k++) { cm_rch[k] = cm_rbuf[k]; if (!strcmp(cm_rbuf[k], rc)) cm_ui_res = k; }
    struct menu_entry * er = cm_ent("Resolution"), * ea = cm_ent("Aspect ratio");
    if (er) er->max = (cm_mode && cm_nres > 1) ? cm_nres - 1 : 0;   /* jedna volba nebo zasedle (OFF) ⇒ max 0 ⇒ seznam se neotevre */
    if (ea) ea->max = (cm_mode && cm_nar > 1) ? cm_nar - 1 : 0;
}
/* FX201 (user 17.10.: „chci si vybrat“ i u 2 voleb): ML bere polozku se 2 volbami jako prepinac (IS_BOOL = max − min == 1 && IS_ML_PTR(priv))
 * ⇒ SET jen prepne. Mimo vyber priv = 0 ⇒ IS_BOOL ne ⇒ SET zapne vyber (edit_mode); v nem update vrati skutecny priv ⇒ CAN_HAVE_PICKBOX ⇒ seznam.
 * Ikonu kostky (jinak z MENU_INT = 0) nastavi update. Volat z update funkce AZ po nastaveni max (cm_lists). Jen menu. */
static void cm_pick2(struct menu_entry * e, struct menu_display_info * info, int * var)
{
    const int two = (e->max - e->min == 1);
    e->priv = (!two || (get_menu_edit_mode() && e->selected)) ? (void *)var : 0;
    if (!e->priv) MENU_SET_ICON(MNI_DICE, (*var - e->min) | ((e->max - e->min + 1) << 16));
}
static void cm_vis_sync(void)   /* FX201: Preview jen tam, kde ma vic moznosti (1x1 3.3K / 3K / 2.8K / 2.5K = sada 1635); 3.5K, 2K, 1x3, 3x3 ne */
{
    struct menu_entry * p = cm_ent("Preview");
    if (p) p->shidden = cm_ogc() ? cm_ogc() != 1 : !(cm_mode == 1 || cm_mode == 2 || (cm_mode == 3 && (CM_P11.x5w == 1635 || cm_czf(CM_P11.x5w) || CM_P11.x5w == 1641)));   /* UK16: + 1x3 / 3x3 (sedy „Full“ z PRV2 FX628 byl skryty — user 14.11. „at je videt preview Full“) */   /* CZ1: + 3.5K (Centre / Fast / Fast no H) */   /* FX299: + 2K (Full / 1:1) */   /* OG3: 5.8K Full / Centre, 5.7K 1.53 jedina moznost */
}
/* OG3: texty menu Crop mood pro 5.8K / 5.7K 1.53 (spolecne hlavni radek, Resolution, Aspect ratio) */
static int cm_change_pending(void);
static int cm_og_ram(void) { return cm_ogc() && !(&lvfix_ext && lvfix_ext); }   /* OG5: 5.8K nahled z RAM (LCD); FX677: i 5.7K 1.53 */
static void cm_og_help(struct menu_entry * entry, struct menu_display_info * info)
{
    const int k = cm_ogc(), f = cm_og_fps1k(k);
    if (k == 2) MENU_SET_HELP("%dx%d, 1.53:1, %d.%03d fps, 5760x3760 desqueezed, %s preview", cm_ogt[k].w, cm_ogt[k].h, f / 1000, f % 1000, cm_og_ram() ? "RAM" : cm_ogt[k].pv);   /* FX677 */
    else MENU_SET_HELP("%dx%d, 3:2, %d.%03d fps, full sensor 1:1, %s preview", cm_ogt[k].w, cm_ogt[k].h, f / 1000, f % 1000, cm_og_ram() ? "RAM" : cm_ogt[k].pv);   /* OG5 */
}
static void cm_og_main(struct menu_entry * entry, struct menu_display_info * info)
{
    const int k = cm_ogc();
    MENU_SET_VALUE("%s %s", cm_ogt[k].name, k == 1 ? "1x1" : "1x3");
    MENU_SET_ENABLED(1);
    cm_og_help(entry, info);
    if (!cm_fps_off()) MENU_SET_WARNING(MENU_WARN_ADVICE, cm_og_ram() ? "RAM preview, also in REC. REC needs a CF card." : "Canon preview (may look broken). REC needs a CF card.");   /* OG5 */
}
static MENU_UPDATE_FUNC(cm_main_update)
{
    cm_mode_ui = cm_m2ui(cm_mode);   /* CM55 */
    cm_vis_sync();   /* FX198: i v OFF (drive return pred skrytim ⇒ obe „Preset“ videt) */
    cm_sync();
    if (!cm_mode) { MENU_SET_VALUE("OFF"); MENU_SET_ENABLED(0); MENU_SET_HELP("%s", cm_legacy ? "OFF = sensor set by the old Presets menu." : "OFF = native Canon video."); return; }   /* LEG1 */
    if ((cm_mode == 1 || cm_mode == 3) && cm_fps_off()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs Canon movie mode 1080p 23.976 - now native video.");   /* REL1 B14 */
    if (cm_mode == 1 && &lvfix_h2 && lvfix_h2) MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: same as LCD, recording OK.");   /* HDMI H2 (HV2: FX489 zivy [M]) */
    else if (cm_mode == 3 && &lvfix_ext && lvfix_ext && cm_x5h()) MENU_SET_WARNING(MENU_WARN_ADVICE, crop_x5_w_req == 1637 ? "HDMI: 1x1 Half preview." : "HDMI: 1x1 Full preview.");   /* X5H; HXH1: Half = X5HC 1280 (lvfix x5h_tab); K-H1x (24.11.): + sady X0 (radky X0 v x5h_tab) */
    else if ((cm_mode == 1 || cm_mode == 3) && &lvfix_ext && lvfix_ext) MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: native preview, REC OK. Full preview on the camera LCD.");   /* HDMI H1 */
    if (cm_ogc()) { cm_og_main(entry, info); return; }   /* OG3 */
    /* podmenu jen pro rezim (jako EOSM); viditelnost Preset/Preview = cm_vis_sync (FX198) */
    if (cm_mode == 3) {   /* CM54 */
        MENU_SET_VALUE("%s 1x1", CM_P11.name);   /* FX191 */
        MENU_SET_ENABLED(1);
        cm_help11(info);
        if (crop_x5_w_req) { MENU_SET_WARNING(MENU_WARN_ADVICE, "1x1: preview loads 1-3 s after LiveView start. REC needs a CF card."); }   /* FX168; FX191; CZ1: podle efektivni sady (3.5K Centre = stred) */
        else { MENU_SET_WARNING(MENU_WARN_ADVICE, "Live view shows the centre of the frame 1:1. REC needs a CF card."); }
        return;
    }
    if (cm_mode == 2) {
        int f = fps_get_current_x1000();
        MENU_SET_ENABLED(1);
        const cm_fr_t * r = cm_fr_req();   /* FPS1 */
        if (r->cp7 && !CM_T2FR) {   /* v1.0: puvodni 720p preset */
            MENU_SET_VALUE("%dp %sfps 3x3", r->h7, r->lbl);   /* FX509/FX510 (user 06.11.: „spise 960p“) — zaznam 1920 x h7; Canon 720p je jen rezim (help) */
            MENU_SET_HELP("1920x%d (%s), %d.%03d fps, original crop_rec preset (Canon 720p).", r->h7, r->h7 == 1080 ? "16:9" : r->h7 == 960 ? "2:1" : r->h7 == 800 ? "2.40:1" : "1.85:1", r->fps1k / 1000, r->fps1k % 1000);
            if (!cm_fr_720(r)) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "%s fps needs Canon 720p 50/60 - now native video.", r->lbl);
            return;
        }
        if (r->a) {   /* HFR1 / FPS1: radek s vlastnimi casovaci */
            MENU_SET_VALUE("1080p %s %sfps 3x3", cm_33ar(), r->lbl);   /* UI2 (user 01.11.: v Crop mood stale 3:2); FX682: pomer i u 3:2, 3x3 i u 16:9 (jako ostatni rezimy) */
            MENU_SET_HELP("1920x%d, %s, %d.%03d fps: Canon 1080p 23.976 + own timers", cm_33h(), cm_33ar(), r->fps1k / 1000, r->fps1k % 1000);
            if (cm_hfr_off()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "%s fps needs Canon 1080p 23.976 - now native video.", r->lbl);
            return;
        }
        MENU_SET_VALUE("1080p %s 3x3", cm_33ar());   /* UI2 (user 01.11.: v Crop mood stale „1080p 3:2“ i pri 16:9) */
        MENU_SET_HELP("1920x%d, %s, %d.%03d fps (Canon menu)", cm_33h(), cm_33ar(), f / 1000, f % 1000);
        if (lv && !is_1080p()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Set Canon movie mode to 1080p.");
        else if (cm_hfr_off()) MENU_SET_WARNING(MENU_WARN_ADVICE, "More frame rates need Canon 1080p 23.976 - now native video.");   /* FPS1 */
        return;
    }
    int pi = cm_p13_idx();
    if (pi >= 0) MENU_SET_VALUE("%s 1x3", cm_p13[pi].name); else MENU_SET_VALUE("%s %s 1x3", cm_p13[0].res, cm_arn[cm_ari()]);   /* CM50; CM52 #19; FX682: + pomer („5.7K 2.46 1x3“, jako 1x1 / 5.7K 1.53) */
    MENU_SET_ENABLED(1);
    cm_help(info);
    crop_update(entry, info);   /* varovani zoom x1 / 1080p jako Presets */
}
static void cm_pset(int i)   /* FX200: preset i rezimu ⇒ ulozene klice + crop_rec/mlv_lite (jako drive Preset) */
{
    if (cm_ogi() && i >= cm_np0()) { cm_og |= cm_ogi(); cm_sync(); cm_mlv_set(); return; }   /* OG3: 5.8K / 5.7K 1.53 (ulozeny preset rezimu zustava pro navrat) */
    if (cm_ogi()) cm_og &= ~cm_ogi();   /* OG3: preset tabulky ⇒ volba OG3 tohoto rezimu pryc */
    if (cm_mode == 3) cm_p11 = i;
    else if (cm_mode == 1) { cm_preset = i; cm_ar = cm_p13[i].ar; }
    else if (cm_mode == 2) cm_p33 = (i == 1);   /* P33 */
    else return;   /* OFF nic */
    cm_sync();
    cm_mlv_set();
}
static MENU_SELECT_FUNC(cm_resl_select)   /* FX200: dalsi rozliseni; pomer = naposledy zvoleny (cm_want), kdyz pro nove rozliseni existuje, jinak prvni */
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
    cm_lists(); cm_vis_sync();
}
static MENU_SELECT_FUNC(cm_ar_select)   /* FX200: dalsi pomer v ramci rozliseni */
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
static MENU_UPDATE_FUNC(cm_resl_update)   /* FX200 */
{
    cm_lists(); cm_vis_sync();
    cm_pick2(entry, info, &cm_ui_res);   /* FX201 */
    MENU_SET_VALUE("%s", cm_rch[cm_ui_res]);
    if (cm_nres < 2) MENU_SET_RINFO("only option");
    if (cm_ogc()) { cm_og_help(entry, info); if (cm_change_pending()) MENU_SET_RINFO("on LV restart"); return; }   /* OG3 */
    if (cm_mode == 3) { cm_help11(info); if (cm_x5_pend() || crop_p25 != crop_p25_req) MENU_SET_RINFO("on LV restart"); return; }
    if (cm_mode == 2) { const cm_fr_t * r = cm_fr_req(); if (r->a) MENU_SET_HELP("1920x%d, %s, native 1080p readout at %s fps (own timers)", cm_33h(), cm_33ar(), r->lbl); else MENU_SET_HELP("1920x%d, %s, native 1080p readout (no crop_rec)", cm_33h(), cm_33ar()); return; }   /* HFR1; FPS1; P33 */
    if (cm_p13_idx() < 0) { MENU_SET_VALUE("%s", cm_p13[0].res); MENU_SET_WARNING(MENU_WARN_ADVICE, "Not in the preset list - choose a resolution."); }
    cm_help(info);
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
static MENU_UPDATE_FUNC(cm_ar_update)   /* FX200 */
{
    cm_lists();
    cm_pick2(entry, info, &cm_ui_ar);   /* FX201 */
    MENU_SET_VALUE("%s", cm_ach[cm_ui_ar]);
    if (cm_nar < 2) MENU_SET_RINFO("only option");
    if (cm_ogc()) { cm_og_help(entry, info); if (cm_change_pending()) MENU_SET_RINFO("on LV restart"); return; }   /* OG3 */
    if (cm_mode == 3) { cm_help11(info); if (cm_x5_pend() || crop_p25 != crop_p25_req) MENU_SET_RINFO("on LV restart"); return; }
    if (cm_mode == 2) { const cm_fr_t * r = cm_fr_req(); if (r->a) MENU_SET_HELP("1920x%d, %s, native 1080p readout at %s fps (own timers)", cm_33h(), cm_33ar(), r->lbl); else MENU_SET_HELP("1920x%d, %s, native 1080p readout (no crop_rec)", cm_33h(), cm_33ar()); return; }   /* HFR1; FPS1; P33 */
    if (cm_p13_idx() < 0) MENU_SET_VALUE("%s", cm_arn[cm_ari()]);
    cm_help(info);
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
static MENU_SELECT_FUNC(cm_fr_select)   /* FX174: Preview (v1.0 Full / Half / Centre, 3.5K Full / Centre, 2K Full / 1:1) — zmena sady ⇒ restart LV po zavreni menu (crop_x5_w != crop_x5_w_req, jako preset) */
{
    (void)priv; (void)delta;
    cm_norm();
    if (cm_ogc() == 1) { cm_ogp = !cm_ogp; return; }   /* OG3: 5.8K Full / Centre (lvfix OG2 si volbu vezme pri dalsim startu nahledu — po zavreni menu) */   /* OG3: 5.8K Full / Centre (lvfix OG2 si volbu vezme pri dalsim startu nahledu — po zavreni menu) */
    if (cm_mode == 1 || cm_mode == 2) return;   /* PRV2: 1x3 / 3x3 jen „Full“ (driv stisk tise menil volbu 1x1) */
    if (cm_mode == 3 && CM_P11.x5w == 1641) { cm_2kp = !cm_2kp; cm_sync(); return; }   /* FX299: 2K Full / 1:1 */
    if (cm_mode == 3 && cm_czf(CM_P11.x5w)) { static const int s35x0[4] = { 3, 5, 2, 0 }; cm_35p = CM_P11.czw ? cm_step(cm_35p, delta, s35x0, 4) : cm_35p ? 0 : 3; cm_sync(); return; }   /* X0F4: X0 Full / Full half / Half / Centre */   /* X0F3 */   /* CZ1/CZ3; FX348: Full ↔ Centre */
    static const int sfr1[3] = { 3, 2, 4 };   /* HALF1 (user 07.11.): v1.0 Full / Half / Centre */
    static const int sfr4[4] = { 3, 5, 2, 4 };   /* FS4: 3.3K 16:9 Full (K5) / Full half (K9) / Half / Centre */
    if (cm_fs_preset()) cm_fr = cm_step(cm_fr, delta, sfr4, 4);
    else cm_fr = cm_step(cm_fr == 5 ? 3 : cm_fr, delta, sfr1, 3);   /* FX181 … FX300; FX348: Full ↔ Centre; HALF1: + Half */
    cm_sync();
}
static const char * cm_2kch[2] = { "Full", "1:1" };   /* FX299 */
static const char * cm_prv1[2] = { "Full", "Centre" };   /* FX348: v1 (3.5K, 5.8K) */
static const char * cm_prv3[3] = { "Full", "Half", "Centre" };
static const char * cm_prv4[4] = { "Full", "Full half", "Half", "Centre" };   /* FS4: 3.3K 16:9; X0F4: + UHD 2.50 / 3K 1.60 (cm_35p) */   /* HALF1 (user 07.11.: „přidat Half a vyřešit na něm REC“): 3.3K / 3K / 2.8K / 2.5K */
static int cm_ui_prv = 0;   /* FX348: index v cm_prv1 jen pro zobrazeni (meni cm_fr_select) */
static const char * cm_pv11(void)   /* FX682: zvoleny nahled 1x1 = hodnota polozky Preview (stejna logika jako cm_fr_update, jen cteni) */
{
    if (!CM_P11.x5w || cm_x5_rej) return "Centre";   /* UI1: jen Centre; PRV1: sadu odmitl vystup (HDMI) */
    if (CM_P11.x5w == 1641) return cm_2kch[cm_2kp ? 1 : 0];
    if (cm_czf(CM_P11.x5w)) return CM_P11.czw ? cm_prv4[cm_35p == 5 ? 1 : cm_35p == 2 ? 2 : cm_35p == 0 ? 3 : 0] : cm_prv1[cm_35p == 0];
    const int fs = cm_fs_preset(), i = cm_fr == 4 ? (fs ? 3 : 2) : cm_fr == 2 ? (fs ? 2 : 1) : (cm_fr == 5 && fs) ? 1 : 0;
    return fs ? cm_prv4[i] : cm_prv3[i];
}
static MENU_UPDATE_FUNC(cm_fr_update)
{
    if (cm_ogc() == 1) {   /* OG3: 5.8K — 2 volby (seznam pres cm_pick2) */
        cm_ui_prv = cm_ogp ? 1 : 0;
        entry->max = 1; entry->choices = cm_prv1; cm_pick2(entry, info, &cm_ui_prv);
        MENU_SET_VALUE("%s", cm_prv1[cm_ui_prv]);
        MENU_SET_ENABLED(1);
        MENU_SET_HELP("%s", cm_ui_prv ? "Centre: sensor centre 1:1 (focus check), from RAM." : "Full: whole frame at 1/3 resolution, from RAM.");   /* UK16: bez „TEST“ v UI (feedback_stav_testu_ne_v_ui_popiscich) */
        if (&lvfix_ext && lvfix_ext) MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: Canon preview (RAM preview is LCD only).");   /* OG5 */
        else MENU_SET_WARNING(MENU_WARN_ADVICE, "Also while recording.");   /* OG5 (od FX668 vzdy) */
        return;
    }
    if (cm_mode == 3 && CM_P11.x5w == 1641) {   /* FX299: 2K — 2 volby (seznam pres cm_pick2) */
        entry->max = 1; entry->choices = cm_2kch; cm_pick2(entry, info, &cm_2kp);
        MENU_SET_VALUE("%s", cm_2kch[cm_2kp ? 1 : 0]);
        MENU_SET_ENABLED(1);
        MENU_SET_HELP("%s", cm_2kp ? "1:1: full frame, every row (sharper). While recording: no preview (black)." : "Full: whole frame, every 5th row - preview stays on while recording.");
        if (cm_x5_pend()) MENU_SET_RINFO("on LV restart");
        return;
    }
    if (cm_mode == 3 && cm_czf(CM_P11.x5w)) {   /* X0F1: + UHD / 3K 1.60 */   /* FX348: 3.5K = Full / Centre (2 volby ⇒ prepinac pres cm_pick2, cm_35p) */
        if (CM_P11.czw) {   /* X0F3: Full / Full half / Centre; X0F4: + Half (cm_35p 2) */
            cm_ui_prv = cm_35p == 5 ? 1 : cm_35p == 2 ? 2 : cm_35p == 0 ? 3 : 0;
            entry->max = 3; entry->choices = cm_prv4; cm_pick2(entry, info, &cm_ui_prv);
            MENU_SET_VALUE("%s", cm_prv4[cm_ui_prv]);
            MENU_SET_HELP("%s", cm_ui_prv == 3 ? "Centre: centre 1:1 (focus check), live in REC - longest clips."
                              : cm_ui_prv == 2 ? "Half: frame centre, full detail (sharp focus) - live in REC."
                              : cm_ui_prv == 1 ? "Full half: whole frame, half vertical detail (softer) - longer clips."
                                               : "Full: whole frame with full detail - preview stays on while recording.");
        } else {
        cm_ui_prv = cm_35p == 0;
        entry->max = 1; entry->choices = cm_prv1; cm_pick2(entry, info, &cm_ui_prv);
        MENU_SET_VALUE("%s", cm_prv1[cm_ui_prv]);
        MENU_SET_HELP("%s", cm_ui_prv ? "Centre: centre 1:1 (focus check), live while recording."
                                      : "Full: whole frame - preview stays on while recording.");
        }
    }
    else {   /* HALF1: 3.3K / 3K / 2.8K / 2.5K (cm_fr) = Full / Half / Centre (seznam pres cm_pick2) */
        const int fs = cm_fs_preset();   /* FS4: 3.3K 16:9 = Full (K5) / Full half (K9) / Half / Centre */
        cm_ui_prv = cm_fr == 4 ? (fs ? 3 : 2) : cm_fr == 2 ? (fs ? 2 : 1) : (cm_fr == 5 && fs) ? 1 : 0;
        entry->max = fs ? 3 : 2; entry->choices = fs ? cm_prv4 : cm_prv3; cm_pick2(entry, info, &cm_ui_prv);
        MENU_SET_VALUE("%s", fs ? cm_prv4[cm_ui_prv] : cm_prv3[cm_ui_prv]);
        const int hi = !fs ? cm_ui_prv : cm_ui_prv == 0 ? 3 : cm_ui_prv == 1 ? 0 : cm_ui_prv - 1;   /* 0 Full (K9 / jiny preset), 1 Half, 2 Centre, 3 Full ostry 3.3K 16:9 */
        MENU_SET_HELP("%s", hi == 3 ? "Full: whole frame with full detail (sharp) - smooth while recording."   /* UI1 (UK14): od FS6/FS7 bez vynechanych snimku [M FX601] */
                          : (fs && hi == 0) ? "Full half: whole frame, half vertical detail (softer) - smooth in REC."
                          : hi == 2 ? "Centre: centre 1:1 (focus check) in REC - longest 3.3K 16:9 clips."
                          : hi == 1 ? "Half: frame centre, full detail (sharp focus) - live in REC."   /* HL1: i 3.3K 16:9 */
                                    : "Full: whole frame - preview stays on while recording.");
        if (hi == 3 && &lvfix_ext && lvfix_ext) MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: Full records with the Full half preview.");   /* FS4: na HDMI K9 (cm_fs_lcd) */
    }
    if (cm_mode == 1 || cm_mode == 2) {   /* PRV2 (user 14.11.: „u 1x3 to nepotrebujeme, ale at je videt preview Full, at je to uzivateli jasne“): 1x3 / 3x3 = vzdy cely obraz */
        entry->max = 0; entry->choices = 0;
        MENU_SET_VALUE("Full");
        MENU_SET_HELP("%s", cm_mode == 1 ? "1x3: the whole frame is always shown (Full)." : "3x3: the whole frame is always shown (Full).");
        MENU_SET_ENABLED(0);
        return;
    }
    if (cm_mode != 3) { MENU_SET_ENABLED(0); MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Only for Crop mood 1x1."); return; }
    if (!CM_P11.x5w) { MENU_SET_VALUE("Centre"); MENU_SET_HELP("Centre: centre 1:1 (focus check)."); MENU_SET_ENABLED(0); MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "This resolution has the Centre preview only."); return; }   /* UI1 (UK14): 4K / UHD / 3K 1.60 (x5w 0, X0) — driv „3.3K / 3K presets“ a hodnota Full */
    MENU_SET_ENABLED(1);
    if (cm_x5_rej) {   /* PRV1 (user 14.11.: „kde pouzivame Centre, at je videt Centre v Preview, jinak zavadejici“): sadu odmitl vystup (HDMI bez overene sady X5H)
                        * ⇒ nahled na monitoru je ve skutecnosti Centre (cm_x5_commit); volba usera plati dal na LCD */
        char ch[24]; snprintf(ch, sizeof(ch), "%s", info->value);
        MENU_SET_VALUE("Centre");
        MENU_SET_RINFO("LCD: %s", ch);
        MENU_SET_HELP("Centre: centre 1:1 (focus check). No %s on HDMI here yet.", ch);
        MENU_SET_WARNING(MENU_WARN_ADVICE, "HDMI: Centre preview on the monitor (%s on the camera LCD).", ch);
        if (cm_x5_pend()) MENU_SET_RINFO("on LV restart");
        return;
    }
    if (cm_x5_pend()) MENU_SET_RINFO("on LV restart");
}
/* FPS1 (29.10.): 3x3 Frame rate = seznam radku cm_frt (pravidla UI 2 a 6; poradi = tabulka, fps vzestupne); ostatni rezimy jedina volba 23.976 jako driv (priv &cm_fps, max 0).
 * HFR1 mel 2 volby a „23.976“ = fps Canon menu; user 29.10.: vse v Canon 1080p 23.976 ⇒ popisky pevne z tabulky, jiny Canon rezim = varovani. */
static int cm_ui_fps = 0;
static const char * cm_fpsch[CM_FR_N];   /* plni cm_fps_update z cm_frt[].lbl */
static int cm_change_pending(void);
/* P25: Frame rate v 1x3 / 1x1 = seznam 23.976 / 25 (2 volby ⇒ cm_pick2, pravidla UI 2 a 6); preset bez 25p = jedina volba 23.976 (jako driv).
 * Integrace s FPS1 (3x3 tabulka): stacil by radek „25“ s podminkou cm_25p_ok(cm_mode) — tady samostatne, aby se vetve neprekryvaly. */
static int cm_ui_25 = 0;
static const char * cm_25ch[2] = { "23.976", "25" };
static void p25_select(void) { cm_25p = !cm_25p; cm_ui_25 = cm_25p; cm_sync(); }
static void p25_update(struct menu_entry * entry, struct menu_display_info * info)
{
    if (!cm_25p_ok(cm_mode)) {
        entry->max = 0; entry->choices = 0; entry->priv = &cm_fps;
        MENU_SET_VALUE("23.976");   /* FX532: bez popisku „tested“ (user 07.11.: stav testu jen v komentarich / poznamkach, ne v UI) */
        MENU_SET_HELP("23.976 fps.");   /* v1.0: 1x1 25p skryto (P25_11_ON 0); s P25_11_ON 1 jen 2.39 / 2.35, 2.5K, 2K (16:9 a 3.5K potrebuji plny cas snimku 23.976) */
        return;
    }
    cm_ui_25 = cm_25p ? 1 : 0;
    entry->max = 1; entry->choices = cm_25ch; cm_pick2(entry, info, &cm_ui_25);
    MENU_SET_VALUE("%s", cm_25ch[cm_ui_25]);
    if (cm_change_pending()) MENU_SET_RINFO("on LV restart"); else if (cm_ui_25) MENU_SET_RINFO("%s", p25_fpstxt(crop_p25_req));   /* FX532: bez „tested“ */
    MENU_SET_HELP("%s", !cm_ui_25 ? "23.976 fps."
                      : "25.000 fps: same frame, shorter sensor readout (1712 lines).");   /* jen 1x1 (1x3 se vrati vyse: p25_cap) */
    if (cm_ui_25 && cm_fps_off()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "25 fps needs Canon 1080p 23.976 - now native video.");
}
static int cm_ui_ogf = 0;
static const char * cm_ogfch[CM_OGF_N] = { "7.4", "6", "5" };   /* = cm_ogft[].lbl */
static void cm_og_fps_update(struct menu_entry * entry, struct menu_display_info * info)   /* OG3: 5.8K 7.4 / 6 / 5, 5.7K 1.53 jen 15 */
{
    const int k = cm_ogc(), f = cm_og_fps1k(k);
    if (k == 2) {
        entry->max = 0; entry->choices = 0; entry->priv = &cm_fps;
        MENU_SET_VALUE("15");
        MENU_SET_RINFO("%d.%03d", f / 1000, f % 1000);
        MENU_SET_HELP("15 fps: full sensor height in 1x3 (readout limit ~15.6 fps).");   /* stav: na kamere neovereno (TEST) — jen komentar */
        return;
    }
    const int fi = cm_ogfi();
    cm_ui_ogf = fi;   /* entry->min nemenit, polozku sdili ostatni rezimy */
    entry->max = CM_OGF_N - 1; entry->choices = cm_ogfch; cm_pick2(entry, info, &cm_ui_ogf);
    MENU_SET_VALUE("%s", cm_ogfch[fi]);
    if (cm_change_pending()) MENU_SET_RINFO("on LV restart"); else MENU_SET_RINFO("%d.%03d", f / 1000, f % 1000);
    MENU_SET_HELP("%s", fi == 0 ? "7.4 fps: 14-bit ~155 MB/s > card write (~145): REC may stop."   /* FX679 [M FX666 7.4 14 b: snimek ~21,5 MB, CF+SD zapsaly ~146 MB/s] */
                      : fi == 1 ? "6 fps: card write limit (~135 MB/s), may stop in detailed scenes."
                                       : "5 fps: lowest data rate (~115 MB/s 14-bit) - longest clips.");   /* stav 6 / 5 fps: na kamere neovereno (TEST) — jen komentar */
}
static MENU_SELECT_FUNC(cm_fps_select)
{
    (void)priv;
    if (cm_ogc()) {   /* OG3 */
        if (cm_ogc() != 1) return;
        int k = cm_ogfi() + (delta < 0 ? -1 : 1);
        if (k < 0) k = CM_OGF_N - 1;
        if (k >= CM_OGF_N) k = 0;
        cm_ogfps = k; cm_ui_ogf = k;
        cm_sync();
        return;
    }
    if (cm_mode == 1 || cm_mode == 3) { if (cm_25p_ok(cm_mode)) p25_select(); return; }   /* P25 */
    if (cm_mode != 2) return;
    int k = cm_fr_row(cm_hfr) + (delta < 0 ? -1 : 1);
    while (k < 0) k += CM_FR_N;
    while (k >= CM_FR_N) k -= CM_FR_N;
    cm_hfr = cm_frt[k].id; cm_ui_fps = k;
    cm_sync();
}
static MENU_UPDATE_FUNC(cm_fps_update)
{
    if (cm_ogc()) { cm_og_fps_update(entry, info); return; }   /* OG3 */
    if (cm_mode == 1 || cm_mode == 3) { p25_update(entry, info); return; }   /* P25 */
    if (cm_mode == 2) {
        for (int i = 0; i < CM_FR_N; i++) cm_fpsch[i] = cm_frt[i].lbl;
        const int k = cm_fr_row(cm_hfr); const cm_fr_t * r = &cm_frt[k];
        cm_ui_fps = k;
        entry->max = CM_FR_N - 1; entry->choices = cm_fpsch; cm_pick2(entry, info, &cm_ui_fps);
        MENU_SET_VALUE("%s", r->lbl);
        if (cm_change_pending()) MENU_SET_RINFO("on LV restart"); else MENU_SET_RINFO("%d.%03d", r->fps1k / 1000, r->fps1k % 1000);
        if (r->cp7) {   /* v1.0: puvodni 720p preset */
            MENU_SET_HELP("%s fps (%d.%03d): original crop_rec preset, 1920x%d, Canon 720p.", r->lbl, r->fps1k / 1000, r->fps1k % 1000, r->h7);
            if (!cm_fr_720(r)) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "%s fps needs Canon 720p 50/60 - now native video.", r->lbl);
            return;
        }
        if (r->a) MENU_SET_HELP("%s fps (%d.%03d): same 1920x%d frame, own sensor timers.", r->lbl, r->fps1k / 1000, r->fps1k % 1000, r->h);
        else MENU_SET_HELP("23.976 fps: native Canon 1080p (no crop_rec).");
        if (cm_hfr_off()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Frame rates need Canon 1080p 23.976 - now native video.");
        return;
    }
    entry->max = 0; entry->choices = 0; entry->priv = &cm_fps;   /* HFR1: zpet jako pred 3x3 (jedina volba) */
    MENU_SET_VALUE("23.976");   /* FX532: bez popisku „tested“ */
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
static int cm_ui_bits = 0;
void crop_mood_bitset(int cfg) { if ((unsigned)cfg < 5u) { bitdepth_cfg = cfg; cm_sync(); } }   /* PVS8: lvtest Preview sweep — referencni 14 b klip mezi variantami (jako menu Bit depth, plati od dalsiho REC) */
int crop_mood_bitget(void) { return bitdepth_cfg; }
/* MX2 (17.11.2026, user „all stable, ktery bude testovat vsechny varianty, co ted umime — rozliseni i bitove hloubky“): lvtest nastavi volby Crop mood
 * PRESNE jako menu — rezim (cm_mode jako cm_mode_select) + polozka tabulky rezimu nebo 5.8K / 5.7K 1.53 (cm_pset = vyber Resolution), Frame rate 3x3 / 5.8K,
 * Preview 5.8K, 2K Full / 1:1 — a aplikuje je navratem do Crop mood (lvplay lv_goto(0) ⇒ crop_mood_play(0) ⇒ cm_lv_apply_menu = SET v menu). Tim jede
 * produkcni cesta (prepis prehravace cm_play_ovr ji obchazi). Volby usera se ulozi pri 1. zasahu a vrati crop_t2_restore (konec / preruseni testu,
 * krok navratu lvtest); mlv_lite Resolution / Aspect usera drzi slot cm_t2_res (cm_t2_mlv). Config promenne jen v RAM (ulozi se az pri vypnuti — test je vzdy vrati). */
static struct { int on, mode, preset, ar, p11, p33, og, hfr, ogfps, ogp, kp2; } cm_t2s_u = { 0 };
static void cm_t2s_save(void)
{
    if (cm_t2s_u.on) return;
    cm_t2s_u.mode = cm_mode; cm_t2s_u.preset = cm_preset; cm_t2s_u.ar = cm_ar; cm_t2s_u.p11 = cm_p11; cm_t2s_u.p33 = cm_p33; cm_t2s_u.og = cm_og;
    cm_t2s_u.hfr = cm_hfr; cm_t2s_u.ogfps = cm_ogfps; cm_t2s_u.ogp = cm_ogp; cm_t2s_u.kp2 = cm_2kp; cm_t2s_u.on = 1;
    if (cm_t2_res < 0 && cm_raw_res && cm_raw_ar && IS_ML_PTR(cm_raw_res->priv) && IS_ML_PTR(cm_raw_ar->priv)) { cm_t2_res = *(int*)cm_raw_res->priv; cm_t2_ar = *(int*)cm_raw_ar->priv; }
    cm_t2s_on = 1;
}
static void cm_t2s_restore(void)
{
    if (!cm_t2s_u.on) return;
    cm_mode = cm_t2s_u.mode; cm_preset = cm_t2s_u.preset; cm_ar = cm_t2s_u.ar; cm_p11 = cm_t2s_u.p11; cm_p33 = cm_t2s_u.p33; cm_og = cm_t2s_u.og;
    cm_hfr = cm_t2s_u.hfr; cm_ogfps = cm_t2s_u.ogfps; cm_ogp = cm_t2s_u.ogp; cm_2kp = cm_t2s_u.kp2;
    cm_t2s_u.on = 0; cm_t2s_on = 0;
    cm_sync();   /* mlv_lite usera vrati volajici (crop_t2_restore ⇒ cm_t2_mlv(0)) */
}
/* mode 0 OFF / 1 1x3 / 2 3x3 / 3 1x1 (ulozena hodnota cm_mode), pi = radek tabulky rezimu (1x3 cm_p13, 3x3 0 = 3:2 / 1 = 16:9, 1x1 cm_p11t), pi = cm_np0() = 5.7K 1.53 (1x3) /
 * 5.8K (1x1); mode −1 = vratit volby usera. Navrat 0 = nastaveno (plati od navratu do Crop mood), −1 = neplatne / ted nelze (REC). */
int crop_mood_t2set(int mode, int pi)
{
    if (mode < 0) { cm_t2s_restore(); return 0; }
    if (mode > 3 || RECORDING) return -1;   /* prepis T2 (cm_play_ovr) smi bezet — zrusi ho az navrat do Crop mood (crop_mood_play(0)), ktery volby aplikuje */
    cm_t2s_save();
    cm_mode = mode; cm_sync(); cm_mlv_set();   /* jako cm_mode_select */
    if (!mode) return 0;
    if (pi < 0 || pi > cm_np0() || (pi == cm_np0() && !cm_ogi())) return -1;
    cm_pset(pi);   /* jako vyber Resolution v menu (OG3 bit / tabulka + cm_sync + cm_mlv_set) */
    return 0;
}
/* volba jako menu: 1 = 3x3 Frame rate (id radku cm_frt), 2 = 5.8K Frame rate (0 7.4, 1 6, 2 5), 3 = 5.8K Preview (0 Full, 1 Centre), 4 = 2K Preview (0 Full, 1 1:1).
 * Navrat = readback, −1 = neplatne. Plati od navratu do Crop mood (cm_change_pending ⇒ restart LV). */
int crop_mood_t2opt(int key, int val)
{
    if (RECORDING) return -1;
    if (key == 1 && (val < 0 || cm_frt[cm_fr_row(val)].id != val)) return -1;
    if ((key == 2 && (unsigned)val >= (unsigned)CM_OGF_N) || ((key == 3 || key == 4) && (unsigned)val > 1u) || key < 1 || key > 4) return -1;
    cm_t2s_save();
    if (key == 1) cm_hfr = val; else if (key == 2) cm_ogfps = val; else if (key == 3) cm_ogp = val; else cm_2kp = val;
    cm_sync(); cm_mlv_set();
    return key == 1 ? (int)cm_hfr : key == 2 ? (int)cm_ogfps : key == 3 ? (int)cm_ogp : (int)cm_2kp;
}
/* MX2: rozmery ZAZNAMU efektivniho rezimu z tabulek (= mlv_lite po cm_mlv_set / cm_t2_mlv [M T2 KONTROLA 1x3 1920x2340 / 1360x2296, 3x3 1920x1280, 1x1 tabulka,
 * FX683 FX193 X0 / 3.5K]); lvtest porovna s RAWI klipu. 0 = neznamy (OFF = volby mlv_lite usera, 3x3 720p radky jen s Canon 720p). */
int crop_mood_rec_dims(int *w, int *h)
{
    int rw = 0, rh = 0;
    const int k = cm_play_ovr ? 0 : cm_ogc();
    if (cm_play_ovr == 4) { rw = CM_P11.w; rh = CM_P11.h; }
    else if (cm_play_ovr == 1 || cm_play_ovr == 3) { const int a = cm_play_ovr == 3 ? 3 : cm_play_g13; rw = cm_57w[a]; rh = cm_57h[a]; }   /* PLAY54: + 2.39 / 2.35 */   /* cm_t2_mlv: 5796 + 16:9 ⇒ 2.46 / 16:9 cela vyska */
    else if (cm_play_ovr == 2) { rw = 1920; rh = CM_T2FR ? cm_fr_req()->h : 1280; }   /* cm_t2_mlv: 3:2, HFR60 radek dev = pomer podle vysky */
    else if (cm_play_ovr) rw = 0;
    else if ((cm_mode == 1 || cm_mode == 3) && cm_fps_off()) rw = 0;   /* REL1 B14: Canon fps != 23.976 ⇒ nativ (cm_sync) */
    else if (k) { rw = cm_ogt[k].w; rh = cm_ogt[k].h; }
    else if (cm_mode == 3) { rw = CM_P11.w; rh = CM_P11.h; }
    else if (cm_mode == 1) { rw = cm_13w(cm_ari()); rh = cm_13h(cm_ari()); }
    else if (cm_mode == 2 && !cm_fr_cfg()->cp7) { rw = 1920; rh = cm_33h(); }   /* 45–59.94 = puvodni 720p presety (jen Canon 720p) ⇒ bez kontroly */
    if (!rw || !rh) return 0;
    if (w) *w = rw;
    if (h) *h = rh;
    return 1;
}
int crop_mood_pending(void) { return cm_change_pending(); }   /* MX2 (lvtest ST_MODE): zvoleny rezim jeste neaplikovan (bezici LV jine nez volby) */
void crop_mood_prevset(int fr)   /* T2v19 (weak, lvtest A_PREV): Preview 3.3K/3K/2.8K/2.5K jako menu Full / Half / Centre (cm_fr 3 / 2 / 4); sada od dalsiho restartu LV (cm_x5_pend) */
{
    if (fr == 0x100 || fr == 0x102 || fr == 0x103 || fr == 0x105) { if (cm_t2_35p0 < 0) cm_t2_35p0 = cm_35p; cm_35p = fr & 0xFF; cm_sync(); return; }   /* X0F1: Preview CENTER_Z (3.5K / UHD / 3K 1.60) Centre / Full jako menu (cm_35p); X0F3 + 0x105 Full half; X0F4 + 0x102 Half */
    if (fr != 2 && fr != 3 && fr != 4 && fr != 5) return;   /* XT2: + 5 = Full half (FS4, jako menu) */
    if (cm_t2_fr0 < 0) cm_t2_fr0 = cm_fr;
    cm_fr = fr; cm_sync();
}
static const int cm_b_ui2cfg[5] = { 0, 4, 3, 2, 1 };   /* FX200: menu 14/12/10/9/8 bit ↔ bitdepth_cfg 0 14, 1 8, 2 9, 3 10, 4 12 (mapovani je samo sobe inverzni) */
static MENU_SELECT_FUNC(cm_bits_select)   /* FX200: drive ML menil bitdepth_cfg primo (pickbox 0..4 cisly) */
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
    MENU_SET_VALUE("%s", bn[(unsigned)bitdepth_cfg < 5u ? bitdepth_cfg : 0]);
    /* FX532: bez popisku „shared“ (bitdepth_cfg je spolecny s crop_rec / mlv_lite — jen poznamka, ne UI) */
    MENU_SET_HELP(cm_mode == 2 ? "3x3: digital gain before lossless compression (Data format lossless)."   /* BPP1 */
                               : "Applied while recording (sensor readout bit depth).");   /* LEG2: stare Movie > Bitdepth odstraneno */
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
/* DIS1: dual_iso_is_enabled (dual_iso.mo, Expo > Dual ISO; bez modulu 0) — deklarace nahore (DIS2)
 * FX201 (user 17.10.: „dual iso a line fix — co to dela? idealne pod jednu polozku“): jedna polozka Crop mood „Dual ISO“ =
 *   OFF            Expo > Dual ISO vypnuto (dual_iso_set_enabled 0)
 *   Clean preview  dual ISO jen za REC (od PREPARING), nahled jedno ISO; line fix ON (crop_diso_lv 0, crop_diso_tb 1) — doporuceno
 *   Always dual    dual i v nahledu (pruhy); line fix ON (lv 1, tb 1)
 *   Stock          puvodni modul bez nasich uprav: dual vzdy, bez line fixu, 3x3 bez haku DIS2 (lv 1, tb 0)
 * Line fix = Timer B tak, aby pocet radku snimku byl nasobek 4 ⇒ dvojice radku ISO A/B na stejnych radcich v kazdem snimku
 * (3x3 1080p24 23.976 → 23.965 fps; 1x3 5.7K 24p uz splnuje; v 1x1 se nemeni) — hypoteza Bilal/a1ex, kamerou neovereno.
 * Klice crop.diso_lv / crop.diso_tb / isoless.hdr beze zmeny (lvfix je loguje). Recovery ISO zustava v Expo > Dual ISO. */
extern WEAK_FUNC(ret_0) int dual_iso_set_enabled(bool enabled);
static int cm_ui_diso = 0;
static int cm_diso_mod(void) { return dual_iso_set_enabled(dual_iso_is_enabled() ? 1 : 0); }   /* stav se nemeni; 1 = modul nacten (ret_0 = 0) */
static int cm_diso_cur(void) { return !dual_iso_is_enabled() ? 0 : !crop_diso_lv ? 1 : crop_diso_tb ? 2 : 3; }
static MENU_SELECT_FUNC(cm_diso_select)
{
    (void)priv;
    if (!cm_diso_mod()) return;
    int k = cm_diso_cur() + (delta < 0 ? -1 : 1);
    while (k < 0) k += 4;
    while (k > 3) k -= 4;
    if (!k) dual_iso_set_enabled(0);
    else { crop_diso_lv = (k >= 2) ? 1 : 0; crop_diso_tb = (k == 3) ? 0 : 1; dual_iso_set_enabled(1); }
    cm_ui_diso = k;
}
static MENU_UPDATE_FUNC(cm_diso_update)   /* DIS1; FX201 jedna polozka */
{
    static const char * dh[4] = { "Dual ISO off (Expo > Dual ISO). Dual ISO = alternate ISO every 2 rows, more DR in post.",
                                  "Clean preview: one ISO in LiveView, dual ISO only while recording. Line fix on.",
                                  "Always dual: dual ISO also in LiveView (striped preview). Line fix on.",
                                  "Stock: original Dual ISO module, no Crop mood fixes (striped preview, no line fix)." };
    if (!cm_diso_mod()) { MENU_SET_VALUE("OFF"); MENU_SET_RINFO("no module"); MENU_SET_ENABLED(0); entry->max = 0; MENU_SET_HELP("dual_iso.mo is not loaded."); return; }
    entry->max = 3;
    cm_ui_diso = cm_diso_cur();
    MENU_SET_HELP("%s", dh[cm_ui_diso]);
    if (!cm_ui_diso) { MENU_SET_ICON(MNI_OFF, 0); return; }
    if (!crop_diso_lv && !crop_diso_tb) MENU_SET_RINFO("no line fix");   /* jen ze stare polozky „Dual ISO line fix“ (FX195–FX200) */
    else MENU_SET_RINFO("%s%s", crop_diso_seen ? "active" : "waiting", bitdepth ? ", 14-bit best" : "");
    if (isoaverage) MENU_SET_WARNING(MENU_WARN_ADVICE, "ISO averaging is disabled while Dual ISO is active.");
}
static MENU_UPDATE_FUNC(cm_rec_update)   /* FX200: drive „Resolution“ (jen cteni) — presny rozmer zaznamu + MP; FX202 (user 17.10.): zpet misto Summary */
{
    if (cm_ogc()) {   /* OG3 */
        const cm_og_t * o = &cm_ogt[cm_ogc()]; const int mp10 = (o->w * o->h + 50000) / 100000;
        MENU_SET_VALUE("%dx%d", o->w, o->h);
        MENU_SET_RINFO("%d.%d MP", mp10 / 10, mp10 % 10);
        if (cm_ogc() == 2) MENU_SET_HELP("Recorded RAW size; 1x3 desqueeze to 5760x3760.");
        else MENU_SET_HELP("Recorded RAW size (full sensor 1:1).");
        return;
    }
    {   const int w = cm_mode == 3 ? CM_P11.w : cm_mode == 2 ? 1920 : cm_13w(cm_ar), h = cm_mode == 3 ? CM_P11.h : cm_mode == 2 ? cm_33h() : cm_13h(cm_ar);   /* FPS1: vyska z cm_frt; 25x; P33 */
        const int mp10 = (w * h + 50000) / 100000;
        MENU_SET_RINFO("%d.%d MP", mp10 / 10, mp10 % 10); }
    if (cm_mode == 2) { const cm_fr_t * r = cm_fr_req(); MENU_SET_VALUE("1920x%d", cm_33h()); if (r->a) MENU_SET_HELP("RAW size at %s fps (%d.%03d) - same frame as 3x3 1080p.", r->lbl, r->fps1k / 1000, r->fps1k % 1000); return; }   /* HFR1; FPS1 */
    if (cm_mode == 3) {   /* CM54 */
        MENU_SET_VALUE("%dx%d", CM_P11.w, CM_P11.h);   /* FX191 */
        int w = raw_info.active_area.x2 - raw_info.active_area.x1, h = raw_info.active_area.y2 - raw_info.active_area.y1;
        if (lv && w > 0 && h > 0 && w < 8000 && h < 8000) MENU_SET_HELP("Recorded size. Live sensor area now: %dx%d.", w, h);
        return;
    }
    int r = cm_ari();
    MENU_SET_VALUE("%dx%d", cm_13w(r), cm_13h(r));   /* 25x: zaznam podle Frame rate */
    int w = raw_info.active_area.x2 - raw_info.active_area.x1, h = raw_info.active_area.y2 - raw_info.active_area.y1;
    MENU_SET_HELP("Recorded RAW size; 1x3 desqueeze to %dx%d.", cm_13w(r) * 3, cm_13h(r));
    if (cm_mode && lv && w > 0 && h > 0 && w < 8000 && h < 8000) MENU_SET_HELP("RAW size (desqueeze %dx%d). Sensor area now: %dx%d.", cm_13w(r) * 3, cm_13h(r), w, h);
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
/* stare menu: kdyz Crop mood bezi, jen informovat (hodnota se ulozi, ale neuplatni) */
static MENU_UPDATE_FUNC(cm_crop_update)   /* FX181 (user 16.10.): crop zaznamu vuci full frame — sirka na senzoru / 5760 px (36 mm) */
{
    const int sw = cm_ogc() ? cm_ogt[cm_ogc()].sw : (cm_mode == 3) ? CM_P11.w : (cm_mode == 2) ? 1920 * 3 : cm_13w(cm_ar) * 3;   /* FX191: sirka zaznamu presetu; 25x; OG3 */   /* 1x1 3264 px 1:1; 3x3 a 1x3 = sirka zaznamu × 3 */
    const int x100 = 576000 / sw, mm10 = 360 * sw / 5760;
    MENU_SET_VALUE("%d.%02dx", x100 / 100, x100 % 100);
    MENU_SET_HELP("Crop: %d of 5760 px sensor width = %d.%d mm of 36 mm full frame.", sw, mm10 / 10, mm10 % 10);
    if (!cm_mode) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Crop mood is OFF.");
}
static MENU_UPDATE_FUNC(cm_old_update)
{
    cm_sync();
    if (entry->priv == &bitdepth_cfg) return;   /* CM6: Bitdepth sdileny s Crop mood */
    if (cm_mode) MENU_SET_WARNING(MENU_WARN_ADVICE, "Overridden by Crop mood (set Crop mood OFF to use this).");
}
static MENU_UPDATE_FUNC(cm_old_presets_update)
{
    cm_sync();
    if (cm_mode) { MENU_SET_WARNING(MENU_WARN_ADVICE, "Overridden by Crop mood (set Crop mood OFF to use this)."); return; }
    crop_update(entry, info);
}

/* HK1 (10.11.2026, user: „do Crop mood More hacks, idealne i audio“ ⇒ podmenu „Hacks“ s jednotlivymi prepinaci + „Sound“ zvlast; zvuk v HFR nevypinat):
 * zrcadla polozek jinych modulu pres menu_get/set_value_from_script — hodnota zije dal v jejich configu (jeden zdroj pravdy; RAW video / Sound recording
 * ukazuji totez). Small hacks / More hacks = mlv_lite (RAW video), Sound = mlv_snd (Sound recording → Enable sound). Vychozi hodnoty se nemeni
 * (small 1, more 1, sound 1 = jak bezelo ve vsech testech). One more hack (CartridgeCancel) ne — na 5D3 vypnut v mlv_lite (HK1). */
static int cm_hk_small = 1, cm_hk_more = 1, cm_hk_snd = 1;
static const char *cm_hk_ch_small[3] = { "OFF", "AF off", "AF on" };   /* HK2: i .choices polozek (pickbox ukazoval 0 / 1 / 2) */
static const char *cm_hk_ch_more[3]  = { "OFF", "lvface", "lvface + aewb" };
static const char *cm_hk_ch_snd[2]   = { "OFF", "ON" };
static int cm_hk_of(void *priv, const char **mn, const char **en, const char ***ch)   /* navrat: max hodnota */
{
    if (priv == &cm_hk_snd) { *mn = "Sound recording"; *en = "Enable sound"; *ch = cm_hk_ch_snd; return 1; }
    const int s = priv == &cm_hk_small; *mn = "RAW video"; *en = s ? "Small hacks" : "More hacks"; *ch = s ? cm_hk_ch_small : cm_hk_ch_more; return 2;
}
static MENU_UPDATE_FUNC(cm_hk_update)
{
    const char *mn, *en; const char **ch; const int mx = cm_hk_of(entry->priv, &mn, &en, &ch);
    const int v = menu_get_value_from_script(mn, en);
    if (v < 0 || v > mx) { MENU_SET_VALUE("N/A"); MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "%s module is not loaded.", entry->priv == &cm_hk_snd ? "mlv_snd" : "mlv_lite"); return; }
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
static struct menu_entry cm_menu[] =
{
    {
        .name       = "Crop mood",
        .priv       = &cm_mode_ui,   /* CM55: poradi menu; ulozeny cm_mode meni cm_mode_select */
        .max        = 3,
        .choices    = CHOICES("OFF", "1x1", "1x3", "3x3"),   /* CM54/CM55: 1x1 = 3.3K */
        .select     = cm_mode_select,
        .update     = cm_main_update,
        .depends_on = DEP_LIVEVIEW | DEP_MOVIE_MODE,
        .help2      = "Q: settings.",   /* FX532: drive „Only finished, tested settings.“ — stav testu jen v poznamkach */
        .submenu_width = 710,
        .children =  (struct menu_entry[]) {
            { .name = "Resolution",   .priv = &cm_ui_res, .max = 0, .select = cm_resl_select, .update = cm_resl_update, .icon_type = IT_DICE, .choices = cm_rch,   /* FX200 */
              .help = "Recorded width (2.8K = 2880 px). Aspect ratio crops the height.",
              .help2 = "1x1: 3.3K readout + crops; 3.5K/4K/UHD/3K 1.60 own. 1x3: 5.7K, 4.1K." },   /* UI1 (UK14): + X0 cteni */
            { .name = "Aspect ratio", .priv = &cm_ui_ar,  .max = 0, .select = cm_ar_select, .update = cm_ar_update, .icon_type = IT_DICE, .choices = cm_ach,   /* FX200 */
              .help = "Aspect ratios available for this resolution.",
              .help2 = "1x1: height is cropped (2.8K 2.39 = 2880x1206). 1x3: fixed height." },
            { .name = "Frame rate",   .priv = &cm_fps,    .max = 0, .select = cm_fps_select, .update = cm_fps_update,  .icon_type = IT_DICE,   /* HFR1: 3x3 Canon / 40 */
              .help = "Frame rates available for this mode." },   /* FX532: drive „Only tested frame rates…“ */
            { .name = "Bit depth",    .priv = &cm_ui_bits, .max = 4, .select = cm_bits_select, .update = cm_bits_update, .icon_type = IT_DICE,   /* FX200: seznam 14/12/10/9/8 */
              .choices = CHOICES("14 bit", "12 bit", "10 bit", "9 bit", "8 bit"),
              .help = "Applied while recording." },   /* CM6; LEG1; LEG2: stare menu Bitdepth odstraneno */
            { .name = "Dual ISO",     .priv = &cm_ui_diso, .max = 3, .select = cm_diso_select, .update = cm_diso_update, .icon_type = IT_DICE,   /* FX201: jedna polozka */
              .choices = CHOICES("OFF", "Clean preview", "Always dual", "Stock"),
              .help = "Dual ISO in alternating row pairs. Clean preview: dual only in REC.",
              .help2 = "Line fix: ISO rows keep their lines. Recovery ISO: Expo > Dual ISO." },   /* DIS1 */
            { .name = "Preview",      .priv = &cm_ui_prv, .max = 1, .select = cm_fr_select, .update = cm_fr_update, .icon_type = IT_DICE,   /* FX237: + Full REC; FX348: v1 Full / Centre */
              .choices = cm_prv1,   /* FX348: update nastavi volby podle presetu (2K cm_2kch, 3.5K / 5.8K cm_prv1, HALF1 cm_prv3) */
              .help = "Full: whole frame, preview stays on while recording.",
              .help2 = "Centre: centre 1:1 (focus check) in REC - longest 3.3K 16:9 clips." },   /* FX185; FX189: Full = O4 */   /* FX174; FX175 Full res → Full */   /* FX275: Full = drivejsi Full REC */
            { .name = "Sound",        .priv = &cm_hk_snd, .max = 1, .select = cm_hk_select, .update = cm_hk_update, .icon_type = IT_BOOL,   /* HK1 */
              .help = "Record sound into the clip (48 kHz). Keep ON for music videos and sync.",   /* SB1: OFF uz nepipa (Sync beep vychozi 0) */
              .help2 = "Same setting as RAW video > Sound recording > Enable sound." },
            { .name = "Hacks",        .select = menu_open_submenu, .icon_type = IT_ACTION,   /* HK1 */
              .help = "Recording hacks: free CPU during REC (same as RAW video).",
              .children = (struct menu_entry[]) {
                  { .name = "Small hacks", .priv = &cm_hk_small, .max = 2, .select = cm_hk_select, .update = cm_hk_update, .icon_type = IT_DICE, .choices = cm_hk_ch_small,
                    .help = "During REC: slower Canon GUI, no auto exposure, AF and WB tasks.",
                    .help2 = "AF on: keeps AF, saves less CPU. Same as RAW video > Small hacks." },
                  { .name = "More hacks",  .priv = &cm_hk_more, .max = 2, .select = cm_hk_select, .update = cm_hk_update, .icon_type = IT_DICE, .choices = cm_hk_ch_more,
                    .help = "During REC: no face detection (lvface); aewb locks WB and shutter.",
                    .help2 = "lvface + aewb: no shutter fine-tuning. As RAW video > More hacks." },
                  MENU_EOL,
              },
            },
            { .name = "Recorded",     .priv = &cm_dummy,  .update = cm_rec_update, .icon_type = IT_ALWAYS_ON,   /* FX202 (user 17.10.): Recorded + Crop factor na konci misto Summary */
              .help = "Recorded RAW size (read only)." },
            { .name = "Crop factor",  .priv = &cm_dummy,  .update = cm_crop_update, .icon_type = IT_ALWAYS_ON,
              .help = "Recorded sensor area vs full frame (read only)." },   /* FX181 */
            MENU_EOL,
        },
    },
};
/* polozku presunout na ZACATEK menu Movie (menu_add pridava na konec; jadro beze zmeny) */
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
/* MENU1: menu_add zkopíruje položku do placeholderu jádra se stejným jménem (menu.c placeholder_copy: slot = kopie, naše položka placeholder + shidden)
 * ⇒ schovávat se musí SLOT, ne naše pole (LEG1 nastavoval shidden na našem poli = bez účinku). Bez placeholderu se zobrazuje naše položka sama. */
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
static MENU_SELECT_FUNC(cm_style_select)   /* MENU1: Crop mood ⇄ Original (koherentně přes cm_mode jako výběr v Crop mood) */
{
    (void)priv; (void)delta;
    if (!cm_legacy) { cm_legacy_ret = cm_mode; cm_legacy = 1; cm_mode = 0; }
    else { cm_legacy = 0; cm_mode = (unsigned)cm_legacy_ret <= 3u ? cm_legacy_ret : 0; }
    cm_mode_ui = cm_m2ui(cm_mode);
    cm_sync();   /* ⇒ cm_legacy_sync ⇒ cm_menu_vis + nulování skrytých pák */
    cm_mlv_set();
}
static struct menu_entry cm_prefs_menu[] =   /* MENU1: přepínač menu Movie (Crop mood / Original) */
{
    { .name = "Movie menu", .priv = &cm_legacy, .max = 1, .choices = CHOICES("Crop mood", "Original"), .select = cm_style_select, .icon_type = IT_DICE,
      .help = "Crop mood: this build's REC menu. Original: crop_rec Presets etc.",
      .help2 = "One at a time. Original = Crop mood OFF; back restores its mode." },
};
static struct menu_entry cm_disp_menu[] =   /* user 07.11.: External monitor do Display (vedle ML „Force HDMI-VGA“), platí v Crop mood i Original */
{
    { .name = "External monitor", .select = menu_open_submenu, .help = "HDMI monitor settings.", .submenu_width = 710,   /* šířka jako Crop mood (výchozí 600 = užší) */
      .children = (struct menu_entry[]) {
            { .name = "HDMI preview", .priv = &cm_hdmi2, .max = 2, .choices = CHOICES("Native", "Same as LCD", "Fill width"), .icon_type = IT_DICE,   /* H2; HV2 05.11.: TEST pryc (FX489 zivy 2.46 i 16:9, REC [M]); HV4: Fill width */
              .help = "HDMI monitor. Native: Canon preview (1x3 squeezed), REC OK.",
              .help2 = "Same as LCD: 1x3 1:1. Fill width: edge to edge. Native: restart." },
            MENU_EOL,
      } },
};

/* CM21/CM38 (04.10.): ODCHOD Z MENU se zmenou (neaplikovanou NEBO aplikovanou v menu SET) — moduly dostanou klavesu DRIV
 * nez ML menu (gui-common.c: handle_module_keys pred handle_ml_menu_erase/keys). CM18/19 zhasinaly az po zavreni menu
 * ⇒ na ms zive LV v mezistavu. CM21/CM36 zhasinaly displej UZ PRI KLAVESE ⇒ obcas ZPET V MENU: ML menu se zavira
 * prepinacem gui_sem (kazdy give = zavrit/otevrit); klavesa dava give a zhasnuty displej / zmeneny Canon dialog vyvola
 * druhy gui_stop_menu (menu_task / menu_redraw_task kontroluji jen „jeste videt“) ⇒ zavrit + znovu otevrit.
 * CM40: klavesa projde ML menu = JEDINE zavreni; hlidac (cm_exit_watch) zhasne displej hned, jak menu zavira; pak
 * (polling) plny restart LV (Pause/Resume, CM9) ⇒ rozsvitit. Zadny prekryv (user: jen vypnout/zapnout displej).
 * Zavira: spoust napul, kos, MENU mimo podmenu/editaci/LV nahled. */
extern int is_submenu_or_edit_mode_active();
extern int menu_active_but_hidden();
/* CM23: pomer, se kterym bezi zive LV (zmena pomeru v 1x3 = taky restart, at mlv_lite ukaze spravne rozliseni); 13X: klic geometrie cm_geo (te2 orezu prevezme EEKO pri initu) */
static int cm_lv_ratios = -1;
static int cm_p33_lv = -1;   /* UI2: pomer 3x3 (cm_p33), se kterym bezi zive LV */
static int cm_c169_lv = -1;  /* C169: crop_mood_c169(), se kterym bezi zive LV — prepis prehravace (3x3 16:9 ⇄ nativ 3:2) = restart, at EEKO prevezme / pusti orez */
static int cm_change_pending(void)
{
    if (!is_5D3 || !lv || RECORDING || !is_movie_mode()) return 0;
    int active = patch_active ? crop_preset : CROP_PRESET_OFF;
    return CROP_PRESET_MENU != active || (active == CROP_PRESET_1x3 && cm_lv_ratios >= 0 && cm_geo() != cm_lv_ratios) || (active && crop_p25 != crop_p25_req)   /* P25; 13X: klic geometrie (orezy 2.20 / 2:1 / UHD maji ratios 0 jako 2.46) */
        || ((active == CROP_PRESET_33K || active == CROP_PRESET_CENTER_Z) && cm_x5_pend())   /* X0: + varianta cteni CENTER_Z */
        || (active == CROP_PRESET_mv1080_mv720p && CROP_PRESET_MENU == active && cm_fr_run != cm_fr_req())
        || (active == CROP_PRESET_FULLRES_LV && CROP_PRESET_MENU == active && (crop_og_b6014 != cm_og_brun() || crop_og_h3d != cm_og_h3d()))   /* OG3: 5.8K Frame rate 7.4 / 6 / 5 = casovac B (+ HEAD3 u 7.4) ⇒ restart */
        || (cm_c169_lv >= 0 && crop_mood_c169() != cm_c169_lv)   /* C169: prehravac galerie / klip 3:2 (cm_play_ovr) a navrat; jen stav crop_rec, ne uspech lvfix (bez smycky restartu) */
        || (cm_mode == 2 && !cm_play_ovr && cm_p33_lv >= 0 && cm_p33 != cm_p33_lv);   /* UI2 / C169: 3:2 ↔ 16:9 ⇒ zoom bounce ⇒ EEKO prevezme orez nahledu lvfix C169 (cmd2 pri initu) */   /* FPS1: 25 ↔ 40 = stejny preset, jine casovace ⇒ restart */   /* CZ1: + 3.5K Centre ↔ Fast */   /* X5T1; FX193: + orez zaznamu (3K → 2.5K = stejna sada) */
}
/* CM23: kurzor ML menu stoji na Crop mood (nebo v jeho podmenu) v zalozce Movie */
static int cm_on_cursor(void)
{
    struct menu * m = cm_menu[0].parent_menu;
    return m && m->selected && cm_menu[0].selected;
}
static volatile int cm_confirm = 0;
static volatile int cm_ov_on = 0;                  /* CM31/CM34: prekryv „Applying…“ aktivni (zamek klaves) */
static unsigned int crop_rec_keypress_cbr(unsigned int key)
{
    if (cm_ov_on && key >= MODULE_KEY_PRESS_HALFSHUTTER && key <= MODULE_KEY_UNPRESS_DP) return 0;   /* CM31: zamek */
    int cm_close_key = gui_menu_shown() &&
        (key == MODULE_KEY_PRESS_HALFSHUTTER || key == MODULE_KEY_TRASH ||
         (key == MODULE_KEY_MENU && !is_submenu_or_edit_mode_active() && !menu_active_but_hidden()));
    if (cm_close_key && (cm_change_pending() || cm_menu_applied) && !cm_exit_ov)   /* CM38/CM40 */
    {
        cm_exit_ov = get_ms_clock();
        task_create("cm_exit_watch", 0x1a, 0x400, cm_exit_watch, 0);   /* GUI uloha: nic necekat */
        return 1;                                  /* klavesu nechat ML menu (jedine zavreni) */
    }
    /* CM23 (04.10.): POTVRZENI v menu = SET (kratky stisk joysticku ML preklada na SET, menu.c joystick_longpress).
     * Prochazeni hodnot (sipky / kolecko / pickbox) nic neaplikuje; az SET na Crop mood s jinou volbou nez bezi ⇒
     * restart LV hned (v polling, GUI uloha se neblokuje). V pickboxu SET projde (zavre ho), jinak ho spolkneme,
     * at se po potvrzeni neotevre pickbox. */
    if (gui_menu_shown() && key == MODULE_KEY_PRESS_SET && cm_on_cursor() && cm_change_pending())
    {
        cm_confirm = 1;
        if (!get_menu_edit_mode()) return 0;
    }
    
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
        if (patch_active && patch_active != 3)   /* F1b: stav 3 (jen navrat HEAD1) refresh LV nepotrebuje */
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
/* CM9 (04.10.) — ZMENA REZIMU SENZORU SE APLIKUJE HNED PO ZAVRENI MENU.
 * Driv: zmena Crop mood / Presets (napr. OFF -> 1x3) chtela 2x Canon MENU, jinak „divny stav“ (kaleidoskop):
 *  - polling konci `CROP_PRESET_MENU == OFF ⇒ return` PRED refreshem ⇒ 1x3 -> OFF/3x3 nic neobnovi, hooky zustanou;
 *  - OFF -> 1x3 jen zoom bounce x1-x5-x1 uprostred LV („halfway configured video mode“, viz PROP_LV_ACTION nize).
 * Ted: na hrane zavreni ML menu, kdyz pozadovany preset != aktivni (patch_active/crop_preset), udelat SKUTECNY
 * restart LV (PauseLiveView/ResumeLiveView = PROP_LV_ACTION 1/0, jako mlv_rec) = presne to, co dela user 2x MENU.
 * update_patch() pak bezi z PROP_LV_ACTION mimo zive LV. Bounce po tomhle restartu se nedela (rucni cesta ho taky nema).
 * Boot beze zmeny: spousti se jen na hrane zavreni menu. Volby mlv_lite se zapisuji uz pri vyberu (CM22). */
static int lv_dirty = 1;   /* CM9: driv static uvnitr polling cbr */
static int cm_menu_was_shown = 0;
/* CM19 — rezim, ktery LV skutecne bezi / prave se aplikuje (index jako crop_preset_index). Cte lvfix (PL81) misto
 * crop_preset_index: dokud je menu otevrene, LV jede postaru a lvfix s nim (driv se lvfix vypnul uz pri vyberu v menu
 * ⇒ po zavreni menu na ms rozpadly obraz pred zhasnutim). Prepina se v cm_lv_apply za zhasnutym displejem; mimo LV
 * a mimo menu = crop_preset_index (start LV pouzije novy rezim). */
int crop_lv_target = 1;
/* CM31/CM34 (04.10.) — CERNY PREKRYV „Applying…“ PRES OTEVRENE MENU po dobu aplikace potvrzene SET (navrh usera).
 * Postup prevzat z boot screen lvfix (PL39–PL49, overeno): hlidac a 25 ms (BMP zapnuta? kontrolni body cerne? jinak
 * prekreslit do skryteho bufferu), ML clrscr / canon fb enable / NotifyBox = bx lr (adresy podle symbolu).
 * ML menu se po dobu prekryvu neprekresluje (menu_redraw_blocked, menu.c menu_redraw_task) a klavesy jsou spolknute
 * (keypress cbr); MLEV_* jako display_on jdou drive nez moduly (gui-common.c). */
void bmp_draw_to_idle(int); void bmp_idle_copy(int, int); int bmp_is_on(void); uint8_t bmp_getpixel(int x, int y);
void canon_gui_disable_front_buffer(int); void canon_gui_enable_front_buffer(int);
extern int menu_redraw_blocked;
static volatile int cm_ov_run = 0;
static const char * cm_ov_title = "Crop mood";   /* PX1: prehravac ⇒ „MLV player“ */
/* KIB HF2 (user 05.11. FX491: „overlaye nase urcite, napr. kdyz to vypisuje Applying“): na HDMI 1080 je BMP 960x540 ×2 ⇒ cerna plocha prekryvu
 * jen 720x480 = HDMI 240..1680 × 60..1020 a kolem probleskoval obraz ⇒ na HDMI cela BMP (texty uz vystredene: x 360, y 240 = stred BMP). LCD beze zmeny. */
#include "../lvfix/ld_spin.h"   /* LD2: spolecna ikona nacitani (lvfix, lvplay) */
static int cm_ov_hdmi(void) { return hdmi_code >= 5; }
static uint32_t cm_ov_addr[4]; static int cm_ov_ret[4] = { -1, -1, -1, -1 };
static void cm_ov_draw(int full)
{
    /* LD3 (user 10.11.: „uzivatel nepotrebuje vedet, co a jak se meni“): obecny text — prehravac „Loading“, menu Crop mood „Applying settings“
     * (driv „Switching to / Applying <rezim>“, FX276 nazev rezimu). */
    const char *t = cm_ov_title[0] == 'M' ? "Loading clip" : "Applying settings";
    int f2 = FONT(FONT_MED, COLOR_GRAY(60), COLOR_BLACK); const uint32_t now = get_ms_clock();   /* LD4: tecky (sdileny ld_text) */
    const int fit = cm_ov_hdmi() && kib_menu_hdmi_fit;   /* FX511: HDMI 1080 s MF1 ⇒ prekryv stejne jako ML menu x9/8 */
    if (full || fit)   /* FX511 (user 06.11. FX510: „text Applying 2x, jednou mensi a jednou vetsi“): na HDMI MF1 menu zvetsuje idle buffer x9/8, prekryv kopiroval 1:1
                        * a tecky psal primo ⇒ dve velikosti; ted na HDMI vzdy cele pres bmp_zoom_hdmi_fit (jedna velikost = jako ML menu) */
    {
        BMP_LOCK(
            bmp_draw_to_idle(1);
            if (cm_ov_hdmi()) bmp_fill(COLOR_BLACK, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT); else bmp_fill(COLOR_BLACK, 0, 0, 720, 480);   /* HF2 */
            ld_text(f2, 360, LD_TXT_Y, t, now, 1);   /* LD2: driv titul + rezim velke; LD4: + animovane tecky */
            ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now);
            if (fit) { bmp_zoom_hdmi_fit(bmp_vram_real(), bmp_vram_idle(), COLOR_BLACK); bmp_idle_copy(0, 1); }   /* FX511: x9/8 = HDMI 150..1770 x 0..1080, boky cerne.
                                       * FX525 (user FX524: „Applying jen u 3x3, bez textu Applying, sikma cara zleva“): uvnitr bmp_draw_to_idle(1) je bmp_vram() = IDLE
                                       * ⇒ FX511–524 zvetsoval idle sam do sebe (radky pod ~y 240 ctou uz prepsane radky: radek Applying zmizel, rezim rozmazany do sikmych
                                       * car [E research_2026_11_07_fx524/sim_ov_inplace.py]) a zobrazeny buffer nedostal nic (videt jen kdyz HDMI ukazalo idle).
                                       * Ted idle → real, pak real → idle: v obou bufferech tentyz zvetseny prekryv (HDMI obcas ukazuje idle — FX520/521 [M]). */
            else bmp_idle_copy(1, cm_ov_hdmi());   /* HF2: na HDMI cela BMP 960x540 (jinak okno 720x480 ⇒ obraz kolem prekryvu) */
            bmp_draw_to_idle(0);
        )
    }
    else { ld_text(f2, 360, LD_TXT_Y, t, now, 0); ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now); }   /* LD2: ikona; LD4: + tecky */
}
/* CM35: user — obcas probleskne Canon dialog pod menu (zoom ho prekresli). Hlidac hustsi: 24 bodu (mrizka 6x4 mimo text)
 * a 10 ms misto 8 bodu / 25 ms (mereno: 0 prekresleni po teto uprave). */
static void cm_ov_task(void * unused)
{
    int drawn = 0;
    while (cm_ov_draw_on)
    {
        if (!bmp_is_on()) bmp_on();
        int bad = 0;
        for (int y = 30; y < 480 && !bad; y += 140)          /* 30, 170, 310, 450 */
            for (int x = 30; x < 720 && !bad; x += 132)      /* 30 .. 690 */
                if (!(y == 170 || y == 310) || x < 200 || x > 520)   /* stred = text */
                    if (bmp_getpixel(x, y) != COLOR_BLACK) bad = 1;
        if (bad || !drawn) cm_ov_draw(1);
        else if (((get_ms_clock() / 50) & 1) == 0) cm_ov_draw(0);   /* LD2: ikona nacitani (krok 125 ms) */
        drawn = 1;
        msleep(10);
    }
    cm_ov_run = 0;
}
static void cm_ov_start(int draw_now)   /* draw_now = 0 z GUI ulohy (klavesa): kresli az hlidac */
{
    menu_redraw_blocked = 1;
    cm_ov_addr[0] = (uint32_t)&clrscr;
    cm_ov_addr[1] = (uint32_t)&canon_gui_enable_front_buffer;
    cm_ov_addr[2] = (uint32_t)&NotifyBox;
    cm_ov_addr[3] = (uint32_t)&bmp_off;            /* CM37: menu_close (close_canon_menu) vypina BMP ⇒ bylo by videt, co je pod */
    for (int i = 0; i < 4; i++)
        cm_ov_ret[i] = patch_instruction(cm_ov_addr[i], *(uint32_t *)cm_ov_addr[i], 0xE12FFF1E, "crop_rec: Applying overlay");
    canon_gui_disable_front_buffer(0);             /* CM35: Canon nekresli (menu ho uz vypnulo; jistota) */
    cm_ov_on = cm_ov_run = cm_ov_draw_on = 1;
    if (draw_now) cm_ov_draw(1);                   /* hned, at neni videt ani jeden snimek mezistavu */
    if ((uint32_t)task_create("cm_overlay", 0x1a, 0x1000, cm_ov_task, 0) < 0x10000u) cm_ov_run = 0;   /* RV1: uloha nevznikla ⇒ cm_ov_stop necekat 200 ms (stav vraci stop) */
}
static volatile int cm_idle_dirty = 0;   /* FX522: idle BMP po prekryvu v otevrenem menu ceka na uklid (zavreni menu) */
static void cm_idle_clear(void) { BMP_LOCK( bmp_draw_to_idle(1); bmp_fill(COLOR_EMPTY, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT); bmp_draw_to_idle(0); ) }
static void cm_ov_stop(void)
{
    if (!cm_ov_on) return;
    if (cm_ov_hdmi() && cm_ov_draw_on) msleep(2500);   /* FX523: na HDMI kazdy restart LV = udalost vystupu (FX522 [M] #11/#14/#17…) ⇒ monitor se znovu synchronizuje a
                                                        * prekryv by zmizel driv, nez ho user uvidi („Applying se neukazuje“) — hypoteza; hlidac dal kresli */
    /* CM35: predani bez mezery — 1) zastavit hlidac (jinak by prepsal menu), 2) menu nechat vykreslit PRES cernou,
     * 3) teprve pak vratit clrscr / canon fb enable / NotifyBox (do te doby nikdo cernou nesmaze ani Canon nekresli) */
    cm_ov_draw_on = 0;
    for (int i = 0; i < 20 && cm_ov_run; i++) msleep(10);
    canon_gui_disable_front_buffer(0);
    menu_redraw_blocked = 0;
    if (gui_menu_shown()) { menu_redraw(); msleep(120); }
    for (int i = 0; i < 4; i++) if (cm_ov_ret[i] == 0) { unpatch_memory(cm_ov_addr[i]); cm_ov_ret[i] = -1; }
    if (gui_menu_shown() && cm_ov_hdmi()) cm_idle_dirty = 1;   /* FX522: idle (cerny z prekryvu) uklidit az pri zavreni menu (menu idle pouziva) — FX521 [M] idle cerny 50–81 s */
    if (!gui_menu_shown()) {
        if (cm_ov_hdmi()) {   /* HF2 + FX521: na HDMI i idle buffer (cm_ov_draw do nej kreslil cernou + bmp_zoom_hdmi_fit) — FX520 [M UI.TXT]: idle cerny 21–83 s po startu,
                               * obraz HDMI videt az po zavreni ML menu (menu idle uklidi) ⇒ „2x kos“; zobrazeny buffer byl pruhledny */
            bmp_fill(COLOR_EMPTY, BMP_W_MINUS, BMP_H_MINUS, BMP_TOTAL_WIDTH, BMP_TOTAL_HEIGHT);
            cm_idle_clear(); cm_idle_dirty = 0;
        } else bmp_fill(COLOR_EMPTY, 0, 0, 720, 480);
        canon_gui_enable_front_buffer(0); redraw(); }
    cm_ov_on = 0;                                  /* zamek klaves az uplne na konci */
}

/* CM33/CM34 (04.10.) — APLIKACE V MENU (SET): ZOOM BOUNCE x1 -> x5 -> x1 pod otevrenym menu, za prekryvem.
 * Proc ne Pause/Resume: Canon pri pauze LV VYPNE displej (PL48, CM32) ⇒ menu_task zavre ML menu (!DISPLAY_IS_ON) ⇒
 * zmena Canon GUI rezimu (86 <-> 0) behem / tesne po restartu ⇒ 3x3 v polostavu (CM23–CM31). Zoom bounce znovu
 * naprogramuje senzor (crop_rec update_patch na PROP_LV_DISPSIZE; lvfix lv_bounce = overeny reinit FIRE), displej
 * sviti, GUI rezim se nemeni, menu zustava ⇒ mlv_lite ukaze SKUTECNE nove rozliseni (user test CM33: funguje).
 * CM11 (zoom bounce ⇒ rozpad) bezel pred PL79 (lvfix aktivni behem restartu); ted hradlo crop_lv_target. */
static int cm_quiet = 0;                           /* PX2: prehravac kresli vlastni „Loading“ ⇒ bez prekryvu a bez cekani pro mlv_lite */
/* FX298 C1 (memory research_2026_10_21_fx298/NAVRH.md §C): pred restartem misto pevnych 300 ms pockat, az ctl_task lvfix zpracuje novy crop_lv_target
 * (lvfix_ctl_n +2 = cela smycka lvfix_off_tick/native_tick/ctl_apply po zapisu; PL79: restart 1x3 → 3x3 s aktivnim lvfix ⇒ stojici displej), min 40 / max 300 ms.
 * Jen cil NE-1x3 (odchod z 1x3, 1x1 ↔ 3x3); vstup do 1x3 dal 300 ms (priprava PL82 / zbrojeni sady). 0 = vzdy 300. */
extern volatile uint32_t __attribute__((weak)) lvfix_ctl_n;
static volatile int __attribute__((used, section(".data"))) cm_hs = 1;
/* FX298 A (lvplay weak): pocet dokoncenych vstupu do x5 v pollingu (za set_lv_zoom 5) a cas posledniho ⇒ lvplay pozna cil 1x1 bez 3× 6804 po 100 ms */
volatile uint32_t crop_x5e_n = 0;
/* crop_e1[0] = pocet dokoncenych aplikaci Crop mood zoom bounce (cm_lv_apply_menu) — cte lvfix (LVG1: po zmene rezimu naucit hlidac znovu).
 * FX297 E1 casova osa zoom bounce ([1..31], research_2026_10_20_sensor_switch R2 E1) odstranena UK6 11.11. (body FX297/FX298 rozhodnuty kamerou);
 * pole zustava 32 slov (lvfix ho cte jako crop_e1[32], [1..31] = 0). */
volatile uint32_t crop_e1[32] = { 0 };   /* inicializovane: bez COMMON symbolu */
/* ZB1 (FX708, 20.11.2026, memory project_40p_FX707_K1_ABAB_vysledek — krok 168: po zoom bounce 3x3 40p → 1x3 zustal Canon v „x5 hybridu“ (ds 1, 6804 0x56601EB),
 * 1x3 sada se neaplikovala): PASIVNE vysledek obou pozadavku PROP_LV_DISPSIZE posledniho zoom bounce (navrat prop_request_change_wait 1 = ack, 0 = timeout 1000 ms)
 * a doba v ms. [0] pocet bounce, [1] ack x5, [2] ms x5, [3] ack x1, [4] ms x1, [5] pocet timeoutu celkem. Cte lvtest (REZIM), nic nemeni. */
volatile uint32_t crop_zb[6] = { 0 };
/* ZB2 / ZB3 (24.11.2026, memory research_2026_11_24_x5_hybrid/NAVRH_SONDA_OPRAVA.md): lvfix (weak) — faze bounce pro sondu v debug kitu (bez kitu nic)
 * a brana x1: x1 pozadavek az po dokonceni x5 v Canonu (predikat z ROM, min 100 / strop 1000 ms); −1 = brana se nepouzije (paka 0, adresy, bez LV) ⇒ cm_wait(100) jako drive. */
extern void __attribute__((weak)) lvfix_zb_ph(int src, int ph);
extern int __attribute__((weak)) lvfix_zb_wait_x1(int min_ms, int max_ms);
#define CM_ZB_SRC 7   /* zdroj fazi = lvfix_api.h ZB_SRC_CR */
static void cm_wait(uint32_t ms)   /* tataz smycka jako drive e1_wait (po ~5 ms do uplynuti ms), jen bez vzorku ⇒ stejna delka cekani */
{
    const uint32_t tw = (uint32_t)get_ms_clock();
    do msleep(5); while ((uint32_t)get_ms_clock() - tw < ms);
}
static void cm_lv_apply_menu(void)
{
    if (!lv || RECORDING) return;
    cm_a1_off();   /* FX170: a1 pryc pred zoom bounce */
    if (!cm_quiet) cm_ov_start(1);                 /* + zamek klaves (cm_ov_on) */
    else canon_gui_disable_front_buffer(0);
    crop_lv_target = crop_preset_index;            /* CM19: lvfix se prepne ted (50 ms tick), pod prekryvem */
    if (cm_hs && &lvfix_ctl_n && crop_preset_index != 1) {   /* FX298 C1: handshake s ctl_task lvfix misto 300 ms (jen cil NE-1x3) */
        const uint32_t n0 = lvfix_ctl_n, th = (uint32_t)get_ms_clock();
        msleep(40);
        while (lvfix_ctl_n - n0 < 2u && (uint32_t)get_ms_clock() - th < 300u) msleep(10);
    } else msleep(300);
    if (lv && !RECORDING)
    {
        for (int i = 0; i < 40 && ((&lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req))) || p25_te2_wait() || cm_hfr_te2_wait() || cm_c169_wait()); i++) msleep(10);   /* FX197 R5: te2 radky pred re-initem; 25x: i 1x3 24p ⇄ 25p */
        cm_x5_commit();                 /* X5T1; HP1: aplikovat tesne pred re-initem (lvfix uz ma te2 pripravene z volby v menu) */
        info_led_on();
        gui_uilock(UILOCK_EVERYTHING);
        uint32_t zt = (uint32_t)get_ms_clock();   /* ZB1 (pasivne) */
        if (&lvfix_zb_ph) lvfix_zb_ph(CM_ZB_SRC, 0);   /* ZB2: pred x5 */
        int z = 5; crop_zb[1] = (uint32_t)prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
        crop_zb[2] = (uint32_t)get_ms_clock() - zt;
        if (&lvfix_zb_ph) lvfix_zb_ph(CM_ZB_SRC, 1);   /* ZB2: po waitu x5 */
        canon_gui_disable_front_buffer(0);         /* CM35: zoom muze Canon kresleni obnovit (lvfix lv_bounce, ikona zoomu) */
        if (!&lvfix_zb_wait_x1 || lvfix_zb_wait_x1(100, 1000) < 0) cm_wait(100);   /* ZB3: x1 az po dokonceni x5 v Canonu (shoot_task / uloha lvplay — dnes tu bezi cm_wait) */
        if (&lvfix_zb_ph) lvfix_zb_ph(CM_ZB_SRC, 2);   /* ZB2: pred x1 */
        zt = (uint32_t)get_ms_clock();
        z = 1;     crop_zb[3] = (uint32_t)prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
        crop_zb[4] = (uint32_t)get_ms_clock() - zt; crop_zb[5] += (crop_zb[1] ? 0u : 1u) + (crop_zb[3] ? 0u : 1u); crop_zb[0]++;   /* ZB1 */
        if (&lvfix_zb_ph) lvfix_zb_ph(CM_ZB_SRC, 3);   /* ZB2: po waitu x1 */
        canon_gui_disable_front_buffer(0);
        gui_uilock(UILOCK_NONE);
        info_led_off();
        lv_dirty = 0;                              /* zadny dalsi zoom bounce po zavreni menu */
        cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169();   /* UI2 */
        if (!cm_quiet) cm_wait(300);               /* mlv_lite: raw_info noveho rezimu (obnova a 250 ms) */
        crop_e1[0]++;                              /* aplikace hotova ⇒ lvfix LVG1 preuci hlidac */
    }
    if (!cm_quiet) cm_ov_stop();
    cm_menu_applied = 1;                           /* CM36 */
}

/* PX1 (04.10.) — PREHRAVANI ODKUDKOLI: prehravac lvfix (vlastni uloha, mimo menu) pozada o rezim podle klipu.
 * Tataz overena cesta jako SET v menu (CM33–CM35: prekryv „Applying“ + zoom bounce, displej sviti, GUI rezim beze zmeny);
 * mode 0 = vratit puvodni (Crop mood / stare Presets ze configu). Navrat: 1 = LV prepnuto, 0 = nebylo treba, -1 = nelze. */
static void cm_lv_apply(int in_menu);
/* P5: sada / orez zaznamu 1x1 pro preset pi a volby Preview (bez testu sirky a lupy) — pro dotaz „zmeni navrat bezici LV?“ */
static void cm_x5req(int pi, int fr, int p35, int *w, int *rec)
{
    const cm_p11_t *p = &cm_p11t[(unsigned)pi < (unsigned)CM_P11_N ? pi : 0];
    int pw = p->x5w;
    if (pw == 1635 && fr) pw = (fr == 4) ? 0 : (fr == 2) ? 1637 : (fr == 3 || fr == 5) ? 1643 : 1639;   /* FX300: + Centre; FS4: 5 = Full half */
    if (pw == 1795) pw = (p35 == 3 || p35 == 5 || p35 == 2) ? 1803 : p35 ? 1795 : 0; if (pw == 1905 || pw == 1545 || pw == 2025) pw = !p35 ? 0 : (p35 == 5) ? pw + 4 : (p35 == 2) ? pw + 2 : pw; if (pw == 2025) pw = 2031;   /* FX633: 4K Preview Full = sada „Full ¾“ 2031 (K-C; 2025 za REC nad rozpoctem [M FX632], k uklidu po potvrzeni FX633) */
    if (pw == 1641 && !cm_2kp) pw = 1643;   /* FX299: jako cm_sync (dotaz = navrat k puvodnimu rezimu, ne prehravac) */
    if (pw == 1643 && crop_k9 && !cm_fs_lcd(fr) && p->w == 3264 && p->h == 1836) pw = 1649;   /* FX311: jako cm_sync; FS1 */
    *w = pw;
    *rec = (pw && p->x5w && !(p->w == 3264 && p->h == 1836 && pw != 1643 && pw != 1649 && pw != 1637)) ? ((p->w << 16) | p->h) : 0;   /* HALF5: shodne s cm_sync (jinak po prehravaci zbytecny restart) */
}
/* P5X0 (FX649, user 16.11. „prehravani ze vsech 4K sad, pri pusteni prepnout na Full, to mame u vsech ostatnich“): prehravac smi X0 preset (czw) prepnout jen
 * do sady X0 Full (cm_sync pov: UHD 1905, 3K 1545, 4K Full ¾ 2031), kterou prijme vystup — tataz podminka jako cm_sync (LCD; externi vystup jen sada v lvfix x5h_tab:
 * K-H1x 24.11. tam X0 sady jsou ⇒ i HDMI 1080, drive Centre + hlaska „no 1x1 playback yet“). PLAY X0 v 2031 / 1545 na LCD [M FX647 PLWAIT START 1x1 (a1)], v 1905 a na HDMI neovereno. */
static int cm_p5x0_ok(int pi)
{
    int w, rec; cm_x5req(pi, 3, 3, &w, &rec);   /* Preview Full = prepis prehravace (cm_sync pov: fr 3, p35 3) */
    return w && (!(&lvfix_ext && lvfix_ext) || (&lvfix_x5h_ok && lvfix_x5h_ok((uint32_t)w, (uint32_t)rec)));
}
/* P5 exporty (lvplay, weak): preset podle rozmeru zaznamu (+ rodina RAW: 3.5K CENTER_Z = RAW 3744, ostatni 33K = 3424), bezici 1x1 rezim s nahledem
 * Full (O4/K5 sada, 2K 1641) jako index presetu, efektivni 1x1, jmeno presetu. */
static int cm_p11_find(int w, int h, int rw, int x0)   /* X0 (czw): rozmery 4096x1510 / 3840x1536 / 3072x1920 jsou v tabulce jedinecne; x0 1 = galerie (jmeno vzdy), 0 = prehravac P5 (X0 jen cm_p5x0_ok) */
{
    for (int i = 0; i < CM_P11_N; i++) {
        const cm_p11_t *p = &cm_p11t[i];
        if (p->w != w || p->h != h || !p->x5w) continue;
        if (p->czw) { if (x0 || cm_p5x0_ok(i)) return i; continue; }   /* FX648: galerie vzdy; P5X0 (FX649): prehravac jen kdyz vystup prijme sadu X0 Full (LCD; K-H1x: i HDMI 1080) */
        if (rw > 0 && ((p->cp == 5) != (rw >= 3600))) continue;
        return i;
    }
    return -1;
}
int crop_mood_p11_find(int w, int h, int rw) { return cm_p11_find(w, h, rw, 0); }   /* prehravac P5 (P5X0: + X0 na LCD; K-H1x: i na HDMI 1080) */
int crop_mood_p11_gal(int w, int h, int rw) { return cm_p11_find(w, h, rw, 1); }   /* FX648: galerie lvplay — jmeno presetu i u X0 klipu (driv „3x3“) */
int crop_mood_p11_now(void)
{
    if (!is_5D3 || !CM_11 || !lv || RECORDING || gui_menu_shown() || cm_change_pending()) return -1;
    const int w = crop_x5_w;
    return (w == 1643 || w == 1803 || w == 1641 || w == 1639 || w == 1799 || w == 1905 || w == 1545 || w == 2031) ? cm_p11e() : -1;   /* Full / Full (old) / 2K = PLAY1 v a1; P5X0: + X0 Full (cm_x5req fr 3 / p35 3) */
}
int crop_mood_is11(void) { return CM_11 ? 1 : 0; }
int crop_mood_prev(void) { return (cm_fr & 0xFF) | ((cm_35p & 0xFF) << 8); }   /* APO1: Preview usera (3 = Full) pro lvtest T2 — 3.3K/3K/2.8K/2.5K (cm_fr) a 3.5K (cm_35p) */
const char * crop_mood_p11_name(int i) { return (unsigned)i < (unsigned)CM_P11_N ? cm_p11t[i].name : "1x1"; }
const char * crop_mood_13_name(int w, int h)   /* 25c (lvplay galerie, weak): jmeno 1x3 presetu podle rozmeru zaznamu (23.976 i 25p), 0 = mimo tabulku */
{
    for (int i = 0; i < CM_P13_N; i++) {
        const int a = (unsigned)cm_p13[i].ar < (unsigned)CM_AR_N ? cm_p13[i].ar : 0;   /* 13X: + orezy 4..6 (jen 24p) */
        if (cm_57w[a] == w && cm_57h[a] == h) return cm_p13[i].name;
        if (a < 4 && cm_57w25[a] == w && cm_57h25[a] == h) return cm_p13_25[i].name;
    }
    return 0;
}
int crop_mood_13_geo(int w, int h)   /* PLAY54 (lvplay, weak): klic geometrie 1x3 klipu pro prepis prehravace — jen 5.4K 2.39 (1) / 2.35 (2) 23.976, jinak -1 */
{
    for (int g = 1; g <= 2; g++) if (cm_57w[g] == w && cm_57h[g] == h) return g;
    return -1;
}
const char * crop_mood_og_name(int w, int h)   /* GA1 (lvplay galerie, weak; memory research_2026_11_17_galerie): jmeno OG volby podle rozmeru zaznamu (5784x3856 „5.8K 3:2“, 1920x3760 „5.7K 1.53“), 0 = jina */
{
    for (int k = 1; k < 3; k++) if (cm_ogt[k].w == w && cm_ogt[k].h == h) return cm_ogt[k].name;
    return 0;
}
int crop_mood_p11_eff(void) { return (is_5D3 && CM_11) ? cm_p11e() : -1; }   /* T2v10: efektivni preset 1x1 (config / prepis) bez ohledu na sadu nahledu — p11_now vraci jen sady prehravace (ne K9 1649, Fast, Centre) */
int crop_mood_play(int mode)   /* PX2: | 0x100 = bez prekryvu (kresli volajici) */
{
    int quiet = (mode & 0x100) != 0, prep = (mode & 0x200) != 0, query = (mode & 0x800) != 0, cfg = (mode & 0x1000) != 0, p169 = (mode & 0x2000) != 0, p11 = (mode >> 16) & 0xFF; mode &= 0xFF;   /* C169: 0x2000 = 3x3 s orezem 16:9 */   /* T2v9: 0x1000 = jako vyber v menu */
    if (!is_5D3 || mode < 0 || mode > 4) return -1;   /* CM53: 3 = 1x3 16:9; P5: 4 = 1x1 preset p11 (bity 16..23) */
    if (mode == 4 && ((unsigned)p11 >= (unsigned)CM_P11_N || (!cfg && (!cm_p11t[p11].x5w || (cm_p11t[p11].czw && !cm_p5x0_ok(p11)))))) return -1;   /* XT2: T2 (0x1000) jako vyber v menu; P5X0 (FX649): prehravac i X0 — jen sada X0 Full, kterou prijme vystup */
    if (mode == 1 && p11 > 2) return -1;   /* PLAY54: 1 | g << 16 jen g 0 (2.46) / 1 (2.39) / 2 (2.35) */
    const int g13 = mode == 1 ? p11 : 0;   /* PLAY54: kazdy jiny prepis i navrat (0) ⇒ 2.46 */
    if (query) {   /* PX5: zmeni navrat k puvodnimu rezimu bezici LV? (bez zasahu do globalu — lvfix je cte 20×/s) */
        if (!cm_play_ovr || !lv || RECORDING || !is_movie_mode()) return 0;
        const int op = (unsigned)cm_p11 < (unsigned)CM_P11_N ? cm_p11 : 0;   /* P5: PUVODNI preset (CM_P11 = prepis) */
        int idx = cm_ogc() ? cm_ogt[cm_ogc()].cp : cm_mode == 3 ? cm_p11t[op].cp : cm_mode == 2 ? cm_3x3_idx() : cm_mode == 1 ? 1 : cm_legacy ? crop_preset_cfg : 0, rt = cm_mode == 1 ? cm_ari() : (cm_mode == 2 || cm_mode == 3 || !cm_legacy) ? 0 : ratios_cfg;   /* CM54; OG3; LEG2: Crop mood OFF = nativ (jako cm_sync), ne stary crop.preset; 13X: klic geometrie (cm_geo configu) */
        int active = patch_active ? crop_preset : CROP_PRESET_OFF, tgt = crop_presets[idx];
        int r = tgt != active || (active == CROP_PRESET_1x3 && cm_lv_ratios >= 0 && rt != cm_lv_ratios);
        if (!r && cm_mode == 3 && !cm_ogc()) { int w, rec; cm_x5req(op, cm_fr, cm_35p, &w, &rec); r = (w != crop_x5_w || rec != crop_x5_rec); }   /* P5: 1x1 → 1x1 (jina sada / orez zaznamu = restart); OG3: 5.8K bez sady x5 */
        if (!r) r = p25_code(cm_mode, op) != crop_p25;   /* P25: navrat do 25p (prehravac bezi 23.976) = restart */
        if (!r) r = cm_c169_lv >= 0 && cm_c169_cfg() != cm_c169_lv;   /* C169: navrat z nativu 3:2 (galerie / klip 3:2) do orezu 3x3 16:9 = restart */
        return r;
    }
    /* 0x400 (PX5 navrat pres Pause/Resume, cm_lv_apply) pryc ve FX580 — nikdo nevolal (navrat = PX6 zoom bounce, konec sezeni bez P/R) */
    if (prep) {   /* PX3: jen vybrat rezim (lvfix se pripravi v zivem LV jako pri vyberu v menu, PL82), restart az dalsim volanim */
        if (!lv || RECORDING || gui_menu_shown()) return -1;
        lv_dirty = 0;                              /* zadny vlastni refresh z pollingu mezitim */
        if (mode == 4) { cm_play_p11 = p11; }   /* P5 */
        cm_play_g13 = g13;   /* PLAY54: pred cm_sync (ratios) */
        cm_play_ovr = mode; cm_play_169 = mode == 2 && p169; cm_play_cfg = mode && cfg; if (mode != 2 || !cfg) cm_play_fr = -1;   /* HFR60: radek T2 jen s prepisem 3x3 0x1000 */ cm_sync(); cm_t2_mlv(cm_play_cfg);   /* T2v16 */
        cm_p5_hold = CM_11 ? 1 : 0; cm_p5_hold_t = get_ms_clock();   /* P5: cil 1x1 ⇒ vstup do x5 az po restartu */
        return 0;
    }
    if (mode && (!lv || RECORDING || gui_menu_shown() || !is_movie_mode())) return -1;
    if (mode == 4) cm_play_p11 = p11;   /* P5 */
    cm_play_g13 = g13;   /* PLAY54: pred cm_sync (ratios) */
    cm_play_ovr = mode; cm_play_169 = mode == 2 && p169; cm_play_cfg = mode && cfg; if (mode != 2 || !cfg) cm_play_fr = -1;   /* HFR60: radek T2 jen s prepisem 3x3 0x1000 */
    cm_sync(); cm_t2_mlv(cm_play_cfg);   /* T2v16 */
    if (!lv || RECORDING || gui_menu_shown() || !cm_change_pending()) { crop_lv_target = crop_preset_index; cm_p5_hold = 0; return 0; }
    cm_ov_title = "MLV player"; cm_quiet = quiet;
    cm_lv_apply_menu();
    cm_p5_hold = 0;   /* P5: restart hotov (crop_lv_target prepnut) ⇒ polling smi do x5 */
    cm_ov_title = "Crop mood"; cm_quiet = 0;
    cm_menu_applied = 0;                           /* mimo menu: zadny odchod z menu k vyrizeni */
    return 1;
}

static void cm_lv_apply(int in_menu)   /* CM23: in_menu = potvrzeno SET v otevrenem menu */
{
    if (in_menu) { if (cm_change_pending()) cm_lv_apply_menu(); return; }   /* CM34 */
    /* CM38: odchod z menu — restart i po aplikaci v menu (zoom bounce), user: plny restart = jistota cisteho LV */
    int force = cm_menu_applied;
    cm_menu_applied = 0;
    if (!cm_change_pending() && !(force && lv && !RECORDING && is_movie_mode())) { cm_exit_ov = 0; if (!display_is_on()) display_on(); return; }
    /* CM18: prechod ZA ZHASNUTYM DISPLEJEM — user: po zavreni menu „rozpadnuty“ obraz (mezistav: zive 1x3 uz bez lvfix,
     * pak re-init Canonu), blikne ~1 s. Ruční 2x MENU ten mezistav schova za Canon menu; tady displej vypnout hned na
     * hrane zavreni menu a zapnout az po ustaleni noveho rezimu. Cerna BMP (CM12) nestaci — clrscr v PauseLiveView a
     * prekreslovani ML ji maze; vypnuty displej se nema cim prekreslit. */
    cm_a1_off();                                   /* FX170: a1 pryc pred Pause/Resume */
    display_off();
    crop_lv_target = crop_preset_index;            /* CM19: lvfix se prepne az TED, za zhasnutym displejem */
    msleep(300);                                   /* menu se mohlo hned znovu otevrit; lvfix (50 ms tick) se vypne/zapne v zivem LV */
    if (gui_menu_shown() || !lv || RECORDING) { cm_exit_ov = 0; display_on(); if (gui_menu_shown()) cm_menu_was_shown = 1; return; }
    info_led_on();
    for (int i = 0; i < 40 && ((&lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req))) || p25_te2_wait() || cm_hfr_te2_wait() || cm_c169_wait()); i++) msleep(10);   /* FX197 R5: te2 radky pred re-initem; 25x: i 1x3 24p ⇄ 25p */
    cm_x5_commit();                     /* X5T1; HP1 */
    gui_uilock(UILOCK_EVERYTHING);
    PauseLiveView();
    ResumeLiveView();
    gui_uilock(UILOCK_NONE);
    for (int i = 0; i < 30 && (!lv || LV_PAUSED); i++) msleep(100);
    msleep(700);                                   /* prvni snimky po re-initu */
    cm_exit_ov = 0;
    display_on();                                  /* po uilock NONE (fake tlacitko) */
    info_led_off();
    lv_dirty = 0;                                  /* zadny zoom bounce po restartu */
    cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169();     /* CM23; UI2 */
    msleep(500);                                   /* at raw_info / mlv_lite vidi novy rezim */
}

/* Crop mood rezim BEZ menu (X5AT 12.10.; m < 0 cte i lvfix_native_preview — produkt). m < 0 = jen zjistit; jinak prepnout (tataz cesta jako
 * zavreni menu se zmenou). Navrat: puvodni cm_mode, -1 = nelze. Cil 1x3 ⇒ lvfix (FIRE) pripravit 1,3 s pred restartem (PL82). */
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


/* ═══ QM1 (02.11.2026, user: „Crop mood preset bych nechal do menu RATE … modu, WB, cas, ISO, dual ISO“) — API pro rychle menu RATE (modul ui, qmenu.c) ═══
 * Memory project_RATE_menu_QM1_plan_2026_11_01 + research_2026_11_02_qm1/QM1_IMPLEMENTACE.md. Exporty (ui je ma weak). Vola se JEN z CBR_SHOOT_TASK (ui rb_tick) =
 * tataz uloha jako crop_rec_polling_cbr ⇒ polling mezi vyberem a restartem nebezi (crop_lv_target se neprepne v zivem LV, P5 hold netreba).
 * Mode = radek seznamu nad EXISTUJICIMI tabulkami presetu (cm_p13 / cm_p11t / 3x3 cm_p33 / OG3), poradi 1x3, 1x1, 3x3; ulozene klice beze zmeny.
 * TEST radky (1x1 bez sady nahledu = „Centre only - TEST“, Full-res 5.8K / 5.7K 1.53) jen s CM_QM_TEST 1 (v1.0: 0 = jen overene; UK9: driv runtime .data cm_qm_test, nikdo ji nepsal).
 * HFR > 25p neni preset (Frame rate 3x3 = crop.cm_hfr zustava z menu). Aplikace = cesta prehravace/T2 (PX6: priprava 1x3 ≥ 1,2 s PL82 + zoom bounce) pod
 * prekryvem „Applying“ (cm_ov_start: zamek klaves vc. REC uz behem pripravy) ⇒ cm_lv_apply_menu (cm_quiet: prekryv drzi volajici) vc. cekani te2 / C169. */
#define CM_QM_TEST 0   /* UK9 (11.11.): prepinac TEST radku seznamu = konstanta jako P25_11_ON (static .data nikdo nezapisoval ⇒ vzdy 0) */
static volatile uint32_t cm_qm_n = 0, cm_qm_ms = 0;   /* QM1: aplikaci s restartem LV / doba posledni (ms, vc. pripravy) — log ui */
static int cm_qm_at(int i, int *m, int *p)   /* radek i ⇒ rezim (1 1x3, 2 3x3, 3 1x1) + preset rezimu (-1 = volba OG3 rezimu); 0 = mimo seznam */
{
    if (i < 0) return 0;
    if (i < CM_P13_N) { *m = 1; *p = i; return 1; }
    i -= CM_P13_N;
    for (int k = 0; k < CM_P11_N; k++)
        if (cm_p11t[k].x5w || CM_QM_TEST) { if (!i--) { *m = 3; *p = k; return 1; } }   /* x5w 0 = nahled jen Centre, prehravac ne (X0 TEST) */
    if (i < 2) { *m = 2; *p = i; return 1; }
    i -= 2;
    if (CM_QM_TEST && i < 2) { *m = i ? 1 : 3; *p = -1; return 1; }   /* OG3: 5.8K 3:2 (1x1), 5.7K 1.53 (1x3) */
    return 0;
}
int crop_qm_count(void) { int n = 0, m, p; while (cm_qm_at(n, &m, &p)) n++; return n; }
const char * crop_qm_name(int i)   /* jmeno presetu radku (bez rezimu), 0 = mimo seznam */
{
    int m, p;
    if (!cm_qm_at(i, &m, &p)) return 0;
    if (p < 0) return cm_ogt[m == 3 ? 1 : 2].name;
    return m == 1 ? cm_p13[p].name : m == 3 ? cm_p11t[p].name : p ? "1080p 16:9" : "1080p 3:2";
}
int crop_qm_mode(int i)   /* rezim radku 1 / 2 / 3, | 0x100 = TEST radek; 0 = mimo seznam */
{
    int m, p;
    if (!cm_qm_at(i, &m, &p)) return 0;
    return m | ((p < 0 || (m == 3 && !cm_p11t[p].x5w)) ? 0x100 : 0);
}
int crop_qm_get(void)   /* radek konfigurace Crop mood; -1 = OFF / mimo seznam (TEST bez CM_QM_TEST, stary 1x3 2.39/2.35) / prepis prehravace */
{
    if (!is_5D3 || cm_play_ovr || !cm_mode) return -1;
    const int og = cm_ogc();
    const int p = og ? -1 : cm_mode == 3 ? ((unsigned)cm_p11 < (unsigned)CM_P11_N ? (int)cm_p11 : 0) : cm_mode == 2 ? (cm_p33 == 1) : cm_p13_idx();
    if (p < 0 && !og) return -1;
    int m, q;
    for (int i = 0; cm_qm_at(i, &m, &q); i++) if (m == (int)cm_mode && q == p) return i;
    return -1;
}
int crop_qm_info(int cfg) { return cfg == 0 ? (int)cm_qm_n : cfg == 1 ? (int)cm_qm_ms : cfg == 2 ? CM_QM_TEST : 0; }   /* log ui */
/* QM2 (user 02.11. FX478: „resolution a pak aspect ratio zvlast“): radek ULOZENEHO presetu rezimu m (Crop mood si ho drzi i pri jinem rezimu — cm_p11 / cm_preset+cm_ar /
 * cm_p33 / cm_og), tj. kam skoci menu Crop mood pri zmene rezimu; preset mimo seznam (TEST bez CM_QM_TEST, stary 1x3 2.39/2.35) ⇒ 1. radek rezimu; -1 = rezim bez radku. */
int crop_qm_modrow(int m)
{
    int mm, q, first = -1;
    const int og = (m == 3 && (cm_og & 1)) || (m == 1 && (cm_og & 2));
    const int p = og ? -1 : m == 3 ? ((unsigned)cm_p11 < (unsigned)CM_P11_N ? (int)cm_p11 : 0) : m == 2 ? (cm_p33 == 1) : cm_p13_idx();
    for (int i = 0; cm_qm_at(i, &mm, &q); i++)
        if (mm == m) { if (first < 0) first = i; if (q == p && (p >= 0 || og)) return i; }
    return first;
}
/* Aplikace radku i: config (jako Crop mood > Resolution / Aspect ratio = cm_pset, mlv_lite volby) + restart LV. Blokuje (≤ ~3 s), jen z ulohy.
 * Navrat 1 = LV restartovano, 0 = beze zmeny / bez restartu, -1 = nelze (mimo LV / movie, ML menu, REC, prehravac, prekryv, vypinani). */
int crop_qm_set(int i)
{
    int m, p;
    if (!is_5D3 || !cm_qm_at(i, &m, &p)) return -1;
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return -1;   /* pravidlo 1 */
    if (!lv || RECORDING || gui_menu_shown() || !is_movie_mode() || cm_play_ovr || cm_ov_on) return -1;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    cm_mode = m;
    cm_pset(p < 0 ? cm_np0() : p);                 /* cm_sync + cm_mlv_set; crop_preset_index = cil ⇒ lvfix PL82 pripravuje 1x3 v zivem LV */
    if (!cm_change_pending()) { crop_lv_target = crop_preset_index; return 0; }   /* jen volby mlv_lite (bez zmeny cteni / sady) — jako zavreni menu bez restartu */
    cm_ov_start(1);                                /* „Applying“ + zamek klaves (REC, pulka …) od teto chvile */
    if (crop_preset_index == 1 && crop_lv_target != 1)   /* PL82 / PX6: cil 1x3 z jineho rezimu ⇒ FIRE pripravit v zivem nativu (prehravac 1200 ms, crop_x5_cm 1300 ms) */
        for (int t = 0; t < 1300; t += 50) {
            if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) { cm_ov_draw_on = 0; return -1; }   /* pravidlo 1: nic dal (ani uklid prekryvu / patch) — jen zastavit kresleni */
            msleep(50);
        }
    cm_quiet = 1;                                  /* prekryv uz bezi (cm_ov_start vyse) ⇒ cm_lv_apply_menu bez vlastniho start/stop */
    cm_lv_apply_menu();                            /* crop_lv_target, handshake lvfix / 300 ms, te2 + P25 + HFR + C169 cekani, zoom bounce */
    cm_quiet = 0;
    msleep(300);                                   /* jako cm_wait(300) bez cm_quiet v cm_lv_apply_menu: mlv_lite raw_info noveho rezimu */
    cm_ov_stop();                                  /* mimo menu: BMP pruhledne, Canon fb, redraw */
    cm_menu_applied = 0;                           /* mimo menu: zadny odchod z menu k vyrizeni (jako crop_mood_play) */
    cm_qm_n++; cm_qm_ms = (uint32_t)get_ms_clock() - t0;
    return 1;
}
/* Dual ISO jako Crop mood > Dual ISO (cm_diso_select): k < 0 = jen cist (0 OFF, 1 Clean preview, 2 Always dual, 3 Stock; -1 = dual_iso.mo nenacten), jinak nastavit. */
int crop_qm_diso(int k)
{
    if (!cm_diso_mod()) return -1;
    if (k < 0 || k > 3) return cm_diso_cur();
    if (!k) dual_iso_set_enabled(0);
    else { crop_diso_lv = (k >= 2) ? 1 : 0; crop_diso_tb = (k == 3) ? 0 : 1; dual_iso_set_enabled(1); }
    cm_ui_diso = k;
    return cm_diso_cur();
}
/* QM6 (user 02.11. FX482: „do RATE menu fps pridat … pri listovani crop moodu dole uprostred, jaky je crop“): Frame rate radku i jako menu Crop mood > Frame rate —
 * 1x1 / 1x3: 23.976 + 25 jen kdyz p25_cap (1x3 dnes VYP: p25_cap, user 29.10. FX400 pruhy + Err70 ⇒ QM nabidne totez co menu); 3x3: radky cm_frt id 0 (23.976),
 * 2 (25) a 1 (39 = K2a 38,977; RQ39 24.11.: od FX721 REC cisty [M FX720/FX721] ⇒ RATE nabizi totez co menu) — bez HFR 45–59.94 (Canon 720p, cast T2 24);
 * OG3 (TEST) jen sva fps. crop_qm_fps: k < 0 ⇒ pocet voleb, jinak fps×1000 volby k (3x3: 0 / 1 / 2 = id 0 / 2 / 1). */
static int cm_qm_3x3_id(int k) { return k == 1 ? 2 : k == 2 ? 1 : 0; }   /* RQ39: volba RATE 3x3 ⇒ id radku cm_frt (23.976 / 25 / 39) */
int crop_qm_fps(int i, int k)
{
    int m, p;
    if (!cm_qm_at(i, &m, &p)) return 0;
    const int n = p < 0 ? 1 : m == 2 ? 3 : 1 + p25_cap(m, p);   /* RQ39: 3x3 23.976 / 25 / 39 */
    if (k < 0) return n;
    if (p < 0) return cm_og_fps1k(m == 3 ? 1 : 2);
    if (m == 2) return cm_frt[cm_fr_row(cm_qm_3x3_id(k < n ? k : 0))].fps1k;
    return (k == 1 && n > 1) ? 25000 : 23976;
}
int crop_qm_fpscur(int i)   /* volba, kterou da config pro radek i (0 / 1); -1 = jina (3x3 39 / 45–59.94 z menu) */
{
    int m, p;
    if (!cm_qm_at(i, &m, &p)) return -1;
    if (p < 0) return 0;
    if (m == 2) return cm_hfr == 0 ? 0 : cm_hfr == 2 ? 1 : cm_hfr == 1 ? 2 : -1;   /* RQ39: 39 = volba 2 */
    return (cm_25p && p25_cap(m, p)) ? 1 : 0;
}
int crop_qm_set2(int i, int k)   /* radek i + Frame rate volba k (-1 = config beze zmeny) jednim restartem LV; config jako menu (cm_25p / cm_hfr), navrat jako crop_qm_set */
{
    int m, p;
    if (!is_5D3 || !cm_qm_at(i, &m, &p)) return -1;
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return -1;   /* pravidlo 1 */
    if (!lv || RECORDING || gui_menu_shown() || !is_movie_mode() || cm_play_ovr || cm_ov_on) return -1;
    if (k >= 0 && k < crop_qm_fps(i, -1) && p >= 0) {
        if (m == 2) cm_hfr = cm_qm_3x3_id(k);   /* FPS1 id: 0 = 23.976 nativ, 2 = 25, 1 = 39 (RQ39) */
        else cm_25p = crop_qm_fps(i, k) == 25000;                  /* P25: p25_code ⇒ crop_p25_req pri cm_sync (cm_pset v crop_qm_set) */
    }
    return crop_qm_set(i);
}
/* zaznam radku i pri volbe Frame rate k (-1 = 0): sirka × vyska RAW, sq = 3 (1x3 desqueeze) / 1; navrat fps×1000. Rozmery z tabulek presetu (cm_13w / cm_p11t / cm_frt / cm_ogt). */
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
    *w = cm_13w(r); *h = cm_13h(r);   /* 1x3 jen 23.976 (p25_cap) ⇒ cm_p13 / cm_57w */
    return f;
}

/* FX526 (user FX525: „kdyz jsem se vratil z play, musim znovu 2x kos pro aplikovani“): HP1 v pollingu prepne 1x1 na Centre (crop_x5_w 0), kdyz po udalosti
 * HDMI vystup jeste neni overeny (pojistka pro reinit Canonu, FX518) — po overeni ale sadu nikdo nevrati (vstup do x5 v pollingu jen z x1), az restart
 * pri zavreni menu. [M FX525 BOOTFIX]: navrat prehravace 3x3 → 1x1 2.39 (t 279,5 s) ⇒ 5 udalosti HDMI 281–291 s, x5_act 1643 (282 s) → 0 (288 s),
 * vystup znovu overeny 289,7 s, Centre 35 s do „2x kos“ (323 s ⇒ x5 1643). Navrat 1x1 → 1x1 (179 s, jen zoom bounce) bez udalosti ⇒ bez zavady.
 * Ted: Centre jen kvuli HP1 (volba = sada, aplikovano 0) + overene HDMI se sadou (cm_x5h) 2 s v kuse + nic jineho nebezi (menu, REC, prekryv, prehravac
 * vc. navratu, zoom 10×) ⇒ tentyz restart jako zavreni menu (cm_lv_apply 0, commit uz s overenym vystupem). Max 3× za 60 s (proti smycce).
 * Citac crop_hp_rearm (lvfix HP1 / GD1). u13c (07.11.): runtime paka cm_hp_rearm (.data 1; 0 bylo = jako FX525) rozhodnuta ⇒ navrat sady vzdy (konstanta). */
volatile int crop_hp_rearm = 0;   /* export (lvfix weak): provedenych navratu sady */
int crop_hp_rearm_on(void) { return 1; }   /* export (lvfix weak, KONFIG „paka“): navrat sady natrvalo zapnut (drive cm_hp_rearm = 1) */
extern int __attribute__((weak)) lvplay_busy(void);   /* lvplay: sezeni / Loading / prepnuti / navrat prehravace */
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
    cm_lv_apply(0);   /* cm_change_pending: cm_x5_pend (sada ≠ aplikovano) ⇒ restart za zhasnutym displejem + cm_x5_commit */
}

static unsigned int crop_rec_polling_cbr(unsigned int unused)
{
    /* APO1 (25.10., FX346 [M] zasek vypinani pri Canon Auto power off ve 3.5K): pri vypinani NIC (pravidlo 1) — zadne cm_sync / set_zoom / cm_lv_apply;
     * prop_request_change pri vypinani zakazany (reference_5D3_vypnuti_sekvence). lvfix_pwr_ev = vypinac / dvirka / Auto power off (lvfix), ml_shutdown_requested = SHUT_REQ. */
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) return CBR_RET_CONTINUE;
    cm_sync();   /* CM4: efektivni hodnoty (Crop mood ma prednost) */
    {   static int og_rec = 0; const int r = RECORDING ? 1 : 0;   /* OG3: nahled z RAM jen mimo REC ⇒ pri startu REC jasna hlaska (nikdy cerno: dal nahled Canonu) */
        /* OG3 hlaska „Canon preview while recording“ pri startu REC v 5.8K / 5.7K 1.53 odstranena (user 17.11.: „idealne ji dej pryc“) — stav v napovede Crop mood */   /* stav OG3: TEST (jen komentar) */
        og_rec = r; }
    if (!dual_iso_is_enabled()) crop_diso_seen = 0;   /* FX197 R3: po vypnuti dual ISO zadna Timer B uprava / isoaverage blok / „active“ */
    if (patch_active == 3 && !crop_h1_cur && !up_busy) update_patch();   /* F1b: HEAD1 vracen ⇒ docasny engio hak pryc */
    if (!CROP_PRESET_MENU && patch_active != 1 && !up_busy && !crop_diso_hkerr && (int)get_ms_clock() - up_t > 1000 && (crop_diso_hk() ? 1 : 0) != (patch_active == 2 ? 1 : 0)) update_patch();   /* FX197 R4 */   /* DIS2: Dual ISO zapnut/vypnut v 3x3 / OFF (haky presetu nikdy z pollingu) */
    if (lv && gui_menu_shown() && crop_zm) { crop_zm = 0; cm_sync(); }   /* FX178: ML menu z 5×/10× ⇒ po zavreni cm_lv_apply (sada zpet) ⇒ cely zaber */
    if (lv && gui_menu_shown() && !crop_menu_run) crop_a1_hold = 1;   /* FX170: menu ⇒ po zavreni cm_lv_apply / zoom bounce (lv_dirty) — a1 do te doby nespoustet (lvfix ho pod menu zastavi) */
    if (gui_menu_shown()) cm_menu_was_shown = 1;
    else if (cm_menu_was_shown) { cm_menu_was_shown = 0; if (cm_idle_dirty && cm_ov_hdmi() && !cm_ov_on) { cm_idle_clear(); cm_idle_dirty = 0; } cm_lv_apply(0); }   /* CM9; FX522: idle po in-menu prekryvu */
    if (cm_confirm) { cm_confirm = 0; if (gui_menu_shown()) cm_lv_apply(1); }   /* CM23 */
    if (!lv) { cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169(); }   /* CM23: start LV pouzije aktualni pomer; UI2 */
    if (!lv && crop_zm) { crop_zm = 0; cm_sync(); }   /* FX178: Canon MENU / PLAY ⇒ konec rezimu zoomu */
    if (!lv) cm_x5_commit();   /* X5T1; FX193; HP1 */
    /* HP2 (FX555 [M]: Half → Centre v menu na HDMI ⇒ HP1 commitlo Centre hned v otevrenem menu, pri zavreni pak cm_change_pending 0 ⇒ BEZ restartu LV ⇒
     * EEKO jelo 28 s se starym platnem Half (brana 02E60A00) na x 150 = „nahled vlevo nahore zaseknuty, za nim jeste jeden“, az zoom ho re-initnul).
     * Hned jen ODMITNUTI vystupem mimo menu (hot-plug: Canon OUTPUT_CHANGE reinit LV sam); volba usera (Centre = pozadavek 0) a cokoli v menu
     * ceka na restart pri zavreni menu / QM1 (cm_x5_pend ⇒ cm_lv_apply) jako na LCD. */
    if (lv && !RECORDING && !gui_menu_shown() && cm_x5_rej && crop_x5_w && &lvfix_ext && (lvfix_ext & 7u) && !cm_x5h()) cm_x5_commit();   /* HP1: HDMI / AV pripojene za behu v 1x1 (udalost property / jadro) ⇒ Centre hned
                       * (Canon OUTPUT_CHANGE reinit pak koherentne: lvfix te2 nativ, x5_act 0); samotny bit 3 (radek te2) az pri dalsim prirozenem reinitu.
                       * FX518 (FX517 [M]: 2K Full → 3.3K 16:9 na HDMI bez restartu LV ⇒ EEKO 70 s se starym platnem, brana 02640870): jen ODMITNUTI (sada na tomto
                       * vystupu nesmi ⇒ Centre). Overene HDMI se sadou X5H (cm_x5h) ⇒ zmena ceka na restart pri zavreni menu (cm_x5_pend ⇒ cm_lv_apply) jako na LCD. */
    cm_hp_rearm_tick();   /* FX526: Centre jen kvuli neoverenemu vystupu ⇒ po overeni sadu zpet */
    if (cm_exit_ov && gui_menu_shown() && (int)get_ms_clock() - cm_exit_ov > 1000) cm_exit_ov = 0;   /* CM40: menu nezavrel */
    if (!gui_menu_shown() && !cm_exit_ov) cm_menu_applied = 0;   /* menu zavrene (a odchod vyrizen) */
    if (!lv || (!gui_menu_shown() && !RECORDING)) crop_lv_target = crop_preset_index;   /* CM19 (po cm_lv_apply; za REC lvfix nemenit) */
    cm_raw_find();    /* CM22 (CM5 cm_mlv_apply nahrazeno zapisem pri vyberu) */
    if (cm_legacy && !cm_mode && crop_presets[crop_preset_cfg] == CROP_PRESET_OFF && bitdepth_cfg && !gui_menu_shown())   /* LEG2: patri ke staremu menu Bitdepth (Crop mood OFF = nativ, bitdepth 0 i bez nulovani volby usera) */
    {
        bitdepth_cfg = 0; cm_sync();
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
            cm_a1_off();   /* FX170: zoom x10 (zoomaid) ⇒ a1 pryc */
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
    
    /* also check at startup (CM9: lv_dirty je ted file-scope) */
    
    
    int menu_shown = gui_menu_shown();
    if (lv && menu_shown)
    {
        lv_dirty = 1;
        cm_lvd_menu = 1;   /* FX178 */
    }
    
    if (!lv || menu_shown || RECORDING_RAW)
    {
        /* outside LV: no need to do anything */
        /* don't change while browsing the menu, but shortly after closing it */
        /* don't change while recording raw, but after recording stops
         * (H.264 should tolerate this pretty well, except maybe 50D) */
        return CBR_RET_CONTINUE;
    }
    
    if (lv_dirty && cm_lvd_menu && crop_menu_run && cm_mode == 3 && !cm_play_ovr && !crop_zm && lv_dispsize == 5 && !cm_change_pending())
    {   /* FX178: po zavreni ML menu v 1x1 bez zmeny ⇒ zadny zoom bounce (a1 bezi dal, okamzity navrat jako 1x3 FIRE); zmena ⇒ cm_lv_apply (vyse) */
        lv_dirty = 0; crop_nb_n++;
    }
    if (lv_dirty && cm_lvd_menu && cm_720_nb && cm_is_720p(crop_preset) && patch_active == 1 && lv_dispsize == 1 && !cm_change_pending())
    {   /* FX508 (FX507 [M]: kos/kos v 3x3 50 ⇒ bounce x1→x5→x1 ⇒ HV8 49,7 → 57,5 sn/s = casovace nativ 720p60 + 6804 presetu ⇒ zamrz;
         * memory research_2026_11_06_fx507/ZAMRZ_720P_HDMI_MENU.md): 720p preset bez zmeny po zavreni ML menu ⇒ zadny zoom bounce (vzor FX178) */
        lv_dirty = 0; crop_nb7_n++;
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
                cm_a1_off();   /* FX170: hold uz 1 od menu; pojistka */
                if (cm_is_720p(crop_preset)) crop_b7_n++;   /* FX508: bounce v 720p presetu (log R10 v lvfix) */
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
    {   /* FX178: lupa v celem zaberu (lvfix zablokoval klavesu) ⇒ nativni Canon 5× (sada 0): a1 stop, indikator zobrazit, te2 nativ, bounce */
        crop_zm_req = 0;
        if (lv && lv_dispsize == 5 && cm_mode == 3 && !cm_play_ovr && CM_P11.x5w && !RECORDING && !crop_zm)
        {
            int t0 = get_ms_clock();
            cm_a1_off();
            crop_zm = 1; cm_sync();   /* req 0 + zi_apply (unpatch ⇒ „x5“ videt) */
            for (int i = 0; i < 40 && &lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req)); i++) msleep(10);   /* lvfix te2 tick (10×/s) prepise radky na nativ */
            cm_x5_commit();   /* HP1 */
            info_led_on();
            gui_uilock(UILOCK_EVERYTHING);
            set_zoom(1);
            set_zoom(5);
            gui_uilock(UILOCK_NONE);
            info_led_off();
            crop_zm_n++; crop_zm_t = get_ms_clock() - t0;
        }
        crop_zm_done = get_ms_clock();   /* FX179: lvfix ukonci cerno 200 ms po dokonceni (i kdyz zadost odmitnuta) */
    }
    if (zi_go && (lv_dispsize != 10 || get_ms_clock() - zi_go_t > 1500)) zi_go = 0;   /* FX180: x5 dosazeno (nebo pojistka) ⇒ zi zase podle zoomu */
    if (crop_zm_xreq)
    {   /* FX180: lupa v 10× (rezim zoomu; lvfix zablokoval klavesu) ⇒ ROVNOU 10× → 5× s cilovou sadou — bez x1 faze (snimky x1 4,85 MB pres cerny snimek = bily prouzek) */
        crop_zm_xreq = 0;
        if (lv && crop_zm && lv_dispsize == 10 && cm_mode == 3 && !cm_play_ovr && !RECORDING)
        {
            int t0 = get_ms_clock();
            crop_zm = 0; zi_go = 1; zi_go_t = t0; cm_sync();   /* req = cilova sada (Fast/Full), zi patch ⇒ „x5“ skryty uz pri vstupu do x5 */
            cm_x5_commit();   /* HP1 */
            for (int i = 0; i < 40 && &lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req)); i++) msleep(10);   /* te2 radky cilove sady pred initem x5 */
            info_led_on();
            gui_uilock(UILOCK_EVERYTHING);
            set_zoom(5);
            gui_uilock(UILOCK_NONE);
            info_led_off();
            crop_zm_xn++; crop_zm_xt = get_ms_clock() - t0;
        }
        crop_zm_done = get_ms_clock();
    }
    crop_a1_hold = 0;   /* FX170: LV bezi, menu zavrene, zoom bounce po menu (lv_dirty) hotovy ⇒ lvfix smi a1 (po svem ustaleni) */
    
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
    
    if (cm_p5_hold && (int)get_ms_clock() - cm_p5_hold_t > 10000) cm_p5_hold = 0;   /* P5: pojistka */
    if (lv && (CROP_PRESET_MENU == CROP_PRESET_CENTER_Z || CROP_PRESET_MENU ==  CROP_PRESET_33K) && lv_dispsize == 1 && !cm_p5_hold)   /* P5: ne mezi vyberem a restartem prehravace; APO1: jen v bezicim LV (po konci LV — Auto power off — zadny set_zoom) */
    {
        static int hp_t0 = 0;   /* HP1: vystup jeste neovereny (po zapnuti pred 1. ctenim radku te2 v x1) ⇒ vstup do x5 se sadou odlozit, max 3 s, pak Centre */
        if (crop_x5_w_req && &lvfix_out_lcd && lvfix_out_lcd() < 0) {
            const int t = get_ms_clock();
            if (!hp_t0) hp_t0 = t ? t : 1;
            if (t - hp_t0 < 3000) { crop_hp_defer++; return CBR_RET_CONTINUE; }
        }
        hp_t0 = 0;
        if (crop_zm) { crop_zm = 0; cm_sync(); }   /* FX178: 10× → x1 ⇒ konec rezimu zoomu (sada zpet, indikator skryt) pred navratem do x5 */
        zi_apply(); cm_x5_commit();   /* HP1 */
        for (int i = 0; i < 40 && &lvfix_te2w && (lvfix_te2w != (uint32_t)crop_x5_w_req || (&lvfix_te2rec && lvfix_te2rec != (uint32_t)crop_x5_rec_req)); i++) msleep(10);   /* FX178: te2 radky cilove sady pred initem x5 */
        info_led_on();
        gui_uilock(UILOCK_EVERYTHING);
        int old_zoom = lv_dispsize;
        set_zoom(lv_dispsize == 1 ? 5 : 1);
        set_zoom(old_zoom);
        gui_uilock(UILOCK_NONE);
        info_led_off();
        set_lv_zoom(5);
        crop_x5e_n++;   /* FX298 A: vstup do x5 dokoncen (lvplay cil 1x1) */
    }
    return CBR_RET_CONTINUE;
}

/* FX677 (user FX676: v info liste ML stary nazev presetu „anamorphic fullres“ apod.): s Crop mood nazev REZIMU jako v menu (≤ 15 znaku, anglicky) */
static void cm_info_name(char * b, int n)
{
    const int k = cm_ogc();
    if (k) { snprintf(b, n, "%s", cm_ogt[k].name); return; }   /* 5.8K 3:2 / 5.7K 1.53 */
    if (cm_mode == 3) { snprintf(b, n, "%s", CM_P11.name); return; }   /* 1x1: 3.3K 16:9 … UHD 2.50 */
    if (cm_mode == 2) {   /* 3x3: jako hlavni radek menu bez „3x3“ */
        const cm_fr_t * r = cm_fr_req();
        if (r->cp7 && !CM_T2FR) snprintf(b, n, "%dp %sfps", r->h7, r->lbl);
        else if (r->a) snprintf(b, n, "1080p %sfps", r->lbl);
        else snprintf(b, n, "1080p %s", cm_33ar());
        return;
    }
    {   const int pi = cm_p13_idx();   /* 1x3: 5.7K 2.46 … UHD 16:9 */
        if (pi >= 0) snprintf(b, n, "%s", cm_p13[pi].name); else snprintf(b, n, "%s %s", cm_p13[0].res, cm_arn[cm_ari()]); }
}
/* Display recording status in top info bar */
static LVINFO_UPDATE_FUNC(crop_info)
{
    LVINFO_BUFFER(16);
    
    if (cm_mode) { cm_info_name(buffer, sizeof(buffer)); return; }   /* FX677: Crop mood ⇒ nazev rezimu; OFF / stare Presets ⇒ puvodni texty nize */
    
    if (patch_active == 1)   /* FX197 R1: stav 2 = jen dual ISO haky (preset OFF) */
    {
        if (lv_dispsize > 1)
        {
            switch (crop_preset)
            {
                case CROP_PRESET_CENTER_Z:
                    snprintf(buffer, sizeof(buffer), "%s", crop_czw == 1 ? "UHD" : crop_czw == 2 ? "4K" : crop_czw == 3 ? "3K" : "3.5K");   /* X0 */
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
        snprintf(buffer, sizeof(buffer), "3x3 %sfps", cm_fr_req()->lbl);   /* HFR1: drive „passthrough“; FPS1: fps radku cm_frt */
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
        {   const int g = cm_geo();   /* 13X: orezy uvnitr cteni 2.46 */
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
    if (patch_active == 1)   /* FX197 R1: stav 2 (DIS2, preset OFF) nesmi menit geometrii RAW (720p skip_top 20 ⇒ 28) */
    {
        /* not implemented yet */
        raw_capture_info.offset_x = raw_capture_info.offset_y   = SHRT_MIN;
        
        if (lv_dispsize > 1)
        {
            /* raw backend gets it right */
            if (is_5D3 && crop_preset == CROP_PRESET_33K && crop_33k_top_ap > 0)   /* FX302 R4: horni OB pruh x5 (60) mensi o posun zacatku zachytavani; left/right jako raw.c zoom */
                raw_set_geometry(raw_info.width, raw_info.height, 146, 2, 60 - crop_33k_top_ap, 0);
            if (is_5D3 && crop_preset == CROP_PRESET_CENTER_Z && crop_czw && crop_x0_top_ap > 0)   /* X0F2: totez v X0 Full (X0 akt. 146,60..W−2 [M sonda]) */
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
            if (crop_preset == CROP_PRESET_1x3) cm_13cut(&skip_left, &skip_right, &skip_bottom);   /* 13X: orez uvnitr cteni 2.46 (calc_skip_offsets je inline i v hacich ⇒ beze zmeny) */
            raw_set_geometry(raw_info.width, raw_info.height, skip_left, skip_right, skip_top, skip_bottom);
        }
    }
    
    return 0;
}

/* DIS1: stav zaznamu mlv_lite pres jeho rozhrani CBR (mlv_rec_interface.h; pole registrace je .bss mlv_lite ⇒ poradi initu modulu nevadi) */
extern WEAK_FUNC(ret_0) uint32_t mlv_rec_register_cbr(uint32_t event, void (*cbr)(uint32_t, void *, void *), void *ctx);
#define DIS_EV_STOPPED   (1U << 3)   /* MLV_REC_EVENT_STOPPED */
#define DIS_EV_PREPARING (1U << 7)   /* MLV_REC_EVENT_PREPARING (pred raw_update_params/cernou a pred 1. snimkem) */
static void crop_diso_rec_cbr(uint32_t event, void *ctx, void *hdr)
{
    if (event & DIS_EV_PREPARING) { crop_diso_prep_t = get_ms_clock(); crop_diso_prep = 1; }
    if (event & DIS_EV_STOPPED) crop_diso_prep = 0;
}
static unsigned int crop_rec_init()
{
    cm_sync();   /* CM4: efektivni hodnoty z configu PRED hooky */
    cm_x5_commit();   /* HP1: pri initu vystup neovereny ⇒ 0 (sadu da vstup do x5 v pollingu po overeni); FX168 I1: boot do „3.3K full“ — sada uz pri 1. initu x5 (lvfix te2 tick si x5t_w pripravi z req; LV jeste nebezi) */
    crop_lv_target = crop_preset_index;   /* CM19 */
    cm_lv_ratios = cm_geo(); cm_p33_lv = cm_p33; cm_c169_lv = crop_mood_c169();   /* CM23; UI2 */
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
        zi_apply();   /* FX177: 1. cm_sync v initu bezel pred is_5D3 ⇒ indikator skryt hned pri startu do 1x1 */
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
    
    menu_add("Movie", crop_rec_menu, COUNT(crop_rec_menu));   /* MENU1: vždy registrované (vyplní placeholdery jádra), viditelnost cm_menu_vis */
    menu_add("Movie", shutter_range_menu, COUNT(shutter_range_menu));
    menu_add("Movie", bitdepth_menu, COUNT(bitdepth_menu));
    menu_add("Movie", ratios_menu, COUNT(ratios_menu));
    if (is_5D3) { cm_vis_sync(); cm_lists(); menu_add("Movie", cm_menu, COUNT(cm_menu)); cm_move_to_top(); menu_add("Prefs", cm_prefs_menu, COUNT(cm_prefs_menu)); menu_add("Display", cm_disp_menu, COUNT(cm_disp_menu)); }
    cm_menu_vis();   /* MENU1 */   /* CM4; FX200: seznamy Resolution / Aspect ratio pred 1. vykreslenim */
    lvinfo_add_items (info_items, COUNT(info_items));
    mlv_rec_register_cbr(DIS_EV_PREPARING | DIS_EV_STOPPED, crop_diso_rec_cbr, 0);   /* DIS1: zaznam od PREPARING (bez mlv_lite = ret_0) */
    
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
MODULE_CONFIG(cm_25p)   /* P25 */
MODULE_CONFIG(cm_hfr)   /* HFR1 */
MODULE_CONFIG(cm_legacy)   /* LEG1 */
MODULE_CONFIG(cm_hdmi2)   /* H2 */
MODULE_CONFIG(cm_bits)
MODULE_CONFIG(cm_p11)
MODULE_CONFIG(cm_p33)   /* P33 */
MODULE_CONFIG(cm_fr)   /* FX175: oprava FX174 — bez registrace se Preview neukladalo do configu */
MODULE_CONFIG(cm_35p)   /* CZ1 */
MODULE_CONFIG(cm_2kp)   /* FX299 */
MODULE_CONFIG(cm_og)   /* OG3 */
MODULE_CONFIG(cm_ogfps)
MODULE_CONFIG(cm_ogp)
MODULE_CONFIG(x3crop)
MODULE_CONFIG(set_25fps_cfg)
MODULE_CONFIG(framestop)
MODULE_CONFIG(frameburst)
MODULE_CONFIG(isoaverage)
MODULE_CONFIG(isoauto)
MODULE_CONFIG(isoclimb)
MODULE_CONFIG(zoomaid)
MODULE_CONFIG(crop_diso_lv)   /* DIS1 */
MODULE_CONFIG(crop_diso_tb)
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
