/**
 * RAW recording. Similar to lv_rec, with some different internals:
 * 
 * - buffering strategy:
 *      - group the frames in contiguous chunks, up to 32MB, to maximize writing speed
 *        (speed profile depends on buffer size: http://www.magiclantern.fm/forum/index.php?topic=5471 )
 *      - always write if there's something to write, even if that means using a small buffer
 *        (this minimizes idle time for the writing task, keeps memory free in the startup phase,
 *        and has no impact on the sustained write speeds
 *      - always choose the largest unused chunk => this maximizes the sustained writing speed 
 *        (small chunks will only be used in extreme situations, to squeeze the last few frames)
 *      - use any memory chunks that can contain at least one video frame
 *        (they will only be used when recording is about to stop, so no negative impact in sustained write speed)
 * 
 * - edmac_copy_rectangle: we can crop the image and trim the black borders!
 * - edmac operation done outside the LV task (in background, synchronized)
 * - on buffer overflow, it stops or skips frames (user-selected)
 * - using generic raw routines, no hardcoded stuff (should be easier to port)
 * - only for RAW in a single file (do one thing and do it well)
 * - goal #1: 1920x1080 on 1000x cards (achieved and exceeded, reports say 1920x1280 continuous!)
 * - goal #2: maximize number of frames for any given resolution + buffer + card speed configuration
 *   (see buffering strategy; I believe it's close to optimal, though I have no idea how to write a mathematical proof for it)
 */

/*
 * Copyright (C) 2013 Magic Lantern Team
 * 
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#define __MLV_LITE_C__

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <bmp.h>
#include <menu.h>
#include <config.h>
#include <math.h>
#include <cropmarks.h>
#include <screenshot.h>
#include "../lv_rec/lv_rec.h"
#include "edmac.h"
#include "edmac-memcpy.h"
#include "../file_man/file_man.h"
#include "patch.h"
#include "lvinfo.h"
#include "beep.h"
#include "raw.h"
#include "zebra.h"
#include "lens.h"
#include "focus.h"
#include "fps.h"
#include "../mlv_rec/mlv.h"
#include "../mlv_rec/mlv_rec_interface.h"
#include "../trace/trace.h"
#include "powersave.h"
#include "shoot.h"
#include "fileprefix.h"
#include "timer.h"
#include "ml-cbr.h"
#include "../silent/lossless.h"
#include "lj92_huff.h"      /* Smaller files: Huffman table of the lossless encoder per clip */
#include "ml-cbr.h"
#include "mlv_lite.h"
#define MLVL_DIAG_IMPL
#include "mlvl_diag.h"

THREAD_ROLE(RawRecTask);            /* our raw recording task */
THREAD_ROLE(ShootTask);             /* polling CBR */

static GUARDED_BY(GuiMainTask) int show_graph = 0;
static GUARDED_BY(GuiMainTask) int show_edmac = 0;

/* from mlv_play module */
extern WEAK_FUNC(ret_0) void mlv_play_file(char *filename);

/* camera-specific tricks */
static int cam_eos_m = 0;
static int cam_5d2 = 0;
static int cam_50d = 0;
static int cam_500d = 0;
static int cam_550d = 0;
static int cam_6d = 0;
static int cam_600d = 0;
static int cam_650d = 0;
static int cam_7d = 0;
static int cam_700d = 0;
static int cam_60d = 0;
static int cam_70d = 0;
static int cam_100d = 0;
static int cam_1100d = 0;

static int cam_5d3 = 0;
static int cam_5d3_113 = 0;
static int cam_5d3_123 = 0;

static int cam_dualcard = 0; /* For cameras with spanning capability */
/**
 * resolution (in pixels) should be multiple of 16 horizontally (see http://www.magiclantern.fm/forum/index.php?topic=5839.0)
 * furthermore, resolution (in bytes) should be multiple of 8 in order to use the fastest EDMAC flags ( http://magiclantern.wikia.com/wiki/Register_Map#EDMAC ),
 * which copy 16 bytes at a time, but only check for overflows every 8 bytes (can be verified experimentally)
 * => if my math is not broken, this traslates to resolution being multiple of 32 pixels horizontally
 * use roughly 10% increments
 **/

static const int resolution_presets_x[] = {   640,  960,  1280,  1600,  1920,  2240,  2560,  2880,  3072,  3520,  4096,  5796 };
#define  RESOLUTION_CHOICES_X       CHOICES("640","960","1280","1600","1920","2240","2560","2880","3072","3520","4096","5796")

static const int aspect_ratio_presets_num[]      = {    5,    4,    3,       8,      25,     239,     235,      22,    2,     185,     16,    5,    3,    4,     12,     1175,    1,    1 };
static const int aspect_ratio_presets_den[]      = {    1,    1,    1,       3,      10,     100,     100,      10,    1,     100,      9,    3,    2,    3,     10,     1000,    1,    2 };
static const char * aspect_ratio_choices[] =       {"5:1","4:1","3:1","2.67:1","2.50:1","2.39:1","2.35:1","2.20:1","2:1","1.85:1", "16:9","5:3","3:2","4:3","1.2:1","1.175:1","1:1","1:2"};

static int should_restart_recording = 0;

/* config variables */

//dummy enabler
static int bits = 0; /* coming from crop_rec.c */
extern int WEAK_FUNC(bits) bitdepth;
#define OUTPUT_8BIT (bitdepth == 1)
#define OUTPUT_9BIT (bitdepth == 2)
#define OUTPUT_10BIT (bitdepth == 3)
#define OUTPUT_12BIT (bitdepth == 4)

//dummy enabler. Will disable whitelevel routines from crop rec if set to OFF
static int crop_presets = 0; /* coming from crop_rec.c */
extern int WEAK_FUNC(crop_presets) crop_preset_index;

static int isoau = 0; /* coming from crop_rec.c */
extern int WEAK_FUNC(isoau) isoauto;

/* lvfix reports the full prepro set for the full-scene 1x3 mode (area 37A70/37B8C/37AD0 + Hiv 08184 = full RAW height)
 * => the 0x12 tap (digital gain) carries the whole frame even above the 2080-row heuristic (same mechanism measured in x5) */
static int ldok0 = 0;
extern int WEAK_FUNC(ldok0) lvfix_ld_ok;
/* debug kit (lvdbg) hook: raw detection needed retries or failed (ok, attempts, start ms); 0 = nothing (release) */
void (*mlvl_rawdet_hook)(int ok, int tries, int t0_ms) = 0;
/* 1x1 Crop mood (crop_rec) => fullsize_buffers[0] always sized for 14 bit - lvfix slurps RAW into it outside REC in 14 bit even with the 12/10-bit format */
static int cmnr0 = 0;
extern int WEAK_FUNC(cmnr0) crop_cm_norec;
/* Crop mood 3x3 "Bit depth" (crop_rec without a preset => no analog reduction) = digital gain to this depth (8/9/10/12, 0 = unchanged) */
static int cmld0 = 0;
extern int WEAK_FUNC(cmld0) crop_cm_ldbits;

CONFIG_INT("raw.video.enabled", raw_video_enabled, 1);
static CONFIG_INT("raw.killgd", kill_gd, 0);

/* Card spanning */
static CONFIG_INT("raw.card_spanning", card_spanning, 0);
/* Require SD card: with card spanning the SD writer thread creates its chunk (.M00 + header) before recording starts and
 * thread 0 waits for it (max 2 s). Without this a recording could occasionally start on CF only. SD not ready => REC does
 * not start (nothing is written to either card) + message. */
static CONFIG_INT("raw.sd_require", sd_require, 0);
static volatile int sd_go = 0;      /* thread 0 has written the headers => the SD thread may create its chunk (1), cancelled (-1) */
static volatile int sd_ready = 0;   /* SD thread: 0 waiting, 1 chunk + header OK, -1 failed / writer not created */
int sd_require_cfg(void) { return sd_require; }   /* effective setting, for the lvfix log */
#define MAX_WRITER_THREADS 2

/* Preferred card */
static CONFIG_INT("raw.pref_card", pref_card, 0);

static CONFIG_INT("raw.res_x", resolution_index_x, 11);
static CONFIG_INT("raw.res_x_fine", res_x_fine, 0);
static CONFIG_INT("raw.aspect.ratio", aspect_ratio_index, 17);

static CONFIG_INT("raw.write.speed", measured_write_speed, 0);
static int measured_write_speed_thread[MAX_WRITER_THREADS] = {0};
static int measured_compression_ratio = 0;

static CONFIG_INT("raw.pre-record", pre_record, 0);
static int pre_record_triggered = 0;    /* becomes 1 once you press REC twice */
static int pre_record_num_frames = 0;   /* how many frames we should pre-record */
static int pre_record_first_frame = 0;  /* first frame index from pre-recording buffer */

static CONFIG_INT("raw.rec-trigger", rec_trigger, 0);
#define REC_TRIGGER_HALFSHUTTER_START_STOP 1
#define REC_TRIGGER_HALFSHUTTER_HOLD 2
#define REC_TRIGGER_HALFSHUTTER_PRE_ONLY 3

static CONFIG_INT("raw.dolly", dolly_mode, 0);
#define FRAMING_CENTER (dolly_mode == 0)
#define FRAMING_PANNING (dolly_mode == 1)
static CONFIG_INT("raw.movie_restart", movie_restart, 0);
static CONFIG_INT("raw.CropRecPreview", prevmode, 1);

/* 0 = the upstream Preview / Crop rec preview / Framed preview / Playback items of the RAW video menu are hidden: in all our
 * modes the preview comes from lvfix and the Framing/Frozen paths of raw_rec_should_preview are never used (measured).
 * 1 = as upstream. The code stays in the build; config values are not changed. */
#define MLVL_OLD_PREVIEW_MENU 0
static CONFIG_INT("raw.preview", preview_mode, 2);
#define PREVIEW_AUTO   (preview_mode == 0)
#define PREVIEW_CANON  (preview_mode == 1)
#define PREVIEW_ML     (preview_mode == 2)
#define PREVIEW_HACKED (preview_mode == 3)

static CONFIG_INT("raw.framed-preview-engine", framed_preview_engine, FRAMED_PREVIEW_PARAM__ENGINE__LEGACY);
static CONFIG_INT("raw.framed-preview-idle-style", framed_preview_idle_style, FRAMED_PREVIEW_PARAM__STYLE__COLORED);
static CONFIG_INT("raw.framed-preview-idle-resolution", framed_preview_idle_resolution, FRAMED_PREVIEW_PARAM__RESOLUTION_HALF);
static CONFIG_INT("raw.framed-preview-recording-style", framed_preview_recording_style, FRAMED_PREVIEW_PARAM__STYLE__GRAYSCALED);
static CONFIG_INT("raw.framed-preview-recording-resolution", framed_preview_recording_resolution, FRAMED_PREVIEW_PARAM__RESOLUTION_QUARTER);
static CONFIG_INT("raw.framed-preview-timing", framed_preview_timing, FRAMED_PREVIEW_PARAM__TIMING__LEGACY);
static CONFIG_INT("raw.framed-preview-statistics", framed_preview_statistics, FRAMED_PREVIEW_PARAM__STATISTICS_OFF);

static CONFIG_INT("raw.warm.up", warm_up, 0);
static CONFIG_INT("raw.use.srm.memory", use_srm_memory, 1);
static CONFIG_INT("raw.small.hacks", small_hacks, 1);
static CONFIG_INT("raw.more.hacks", more_hacks, 2);   /* More hacks on by default: lvface + aewb off during REC = +11..+14 MiB/s write speed (measured); a value saved in the config wins */
static CONFIG_INT("raw.one.more.hack", one_more_hack, 0);

static CONFIG_INT("raw.h264.proxy", h264_proxy_menu, 0);
static CONFIG_INT("raw.sync_beep", sync_beep, 0);   /* default 0: with sound OFF (Crop mood Sound) it beeped at every REC start
                                                        * (is_safe_to_beep allows a beep without audio); sync with external audio = RAW video > Sync beep */

static CONFIG_INT("raw.output_format", output_format, 3);
#define OUTPUT_14BIT_NATIVE 0
#define OUTPUT_12BIT_UNCOMPRESSED 1
#define OUTPUT_10BIT_UNCOMPRESSED 2
#define OUTPUT_14BIT_LOSSLESS 3
#define OUTPUT_12BIT_LOSSLESS 4
#define OUTPUT_AUTO_BIT_LOSSLESS 5
#define OUTPUT_11BIT_LOSSLESS 6      /* fixed 11/10/9/8-bit lossless (6..9) = signal / 8 / 16 / 32 / 64 */
#define OUTPUT_FORMAT_MAX 9
#define OUTPUT_COMPRESSION (output_format>2)

/* container BPP (variable for uncompressed, always 14 for lossless JPEG) */
static const int bpp_container[] = { 14, 12, 10, 14, 14, 14, 14, 14, 14, 14 };   /* + 8-bit lossless (index 9) */

/* "fake" lower bit depths using digital gain (for lossless JPEG) */
//static const int bpp_digi_gain[] = { 14, 14, 14, 14, 12, 11, 10,  9,  8 };

#define BPP     bpp_container[output_format]
#define BPP_D   (raw_digital_gain_ok() ? bpp_digital_gain() : 14)

static int bpp_digital_gain()
{
    if (crop_cm_ldbits >= 8 && crop_cm_ldbits <= 12 && output_format >= OUTPUT_14BIT_LOSSLESS)
    {
        /* Crop mood 3x3 Bit depth takes precedence over 14-bit lossless / auto */
        return crop_cm_ldbits;
    }

    if (output_format >= OUTPUT_11BIT_LOSSLESS && output_format <= OUTPUT_FORMAT_MAX)
    {
        /* fixed depth 11/10/9/8 bit */
        return 11 - (output_format - OUTPUT_11BIT_LOSSLESS);
    }

    if (output_format <= OUTPUT_14BIT_LOSSLESS)
    {
        return 14;
    }

    if (output_format == OUTPUT_12BIT_LOSSLESS)
    {
        return 12;
    }

    /* auto, depending on ISO */
    /* 5D3 noise levels (raw_diag, dark frame, 1/50, ISO 100-25600, ~50C):
     * octave code to get recommendations (copy/paste):
     * see https://theory.uchicago.edu/~ejm/pix/20d/tests/noise/noise-p3.html (third figure)
           isos   = [100 200 400 800 1600 3200 6400 12800 25600];
           noises = [6.7 6.9 7.1 7.8  9.0 11.7 16.8  33.6  66.7];   % 3x3 (1080p; 720p is very close)
           noisez = [6.1 6.4 7.1 8.6 11.8 18.4 31.4  62.5 123.5];   % 1:1 (5x zoom, crop modes)
           divide = [1 4 8 16 32 64];
           for i = 1:6,
               fullhd = [log2(2**14/divide(i)), isos(noises/divide(i) < 2.5 & noises/divide(i) > 0.49 )]
               crop11 = [log2(2**14/divide(i)), isos(noisez/divide(i) < 2.5 & noisez/divide(i) > 0.49 )]
           end
     */

    int sampling_x   = raw_capture_info.binning_x + raw_capture_info.skipping_x;
    int sampling_y   = raw_capture_info.binning_y + raw_capture_info.skipping_y;
    int is_crop = (sampling_x == 1 && sampling_y == 1);

    if (lens_info.raw_iso == 0)
    {
        /* no auto ISO, please */
        return 11;
    }

    if (lens_info.iso_analog_raw <= (is_crop ? ISO_400 : ISO_800))
    {
        return 11;
    }

    if (lens_info.iso_analog_raw <= (is_crop ? ISO_1600 : ISO_3200))
    {
        return 10;
    }

    if (lens_info.iso_analog_raw <= (is_crop ? ISO_3200 : ISO_6400))
    {
        return 9;
    }

    return 8;
}

static int raw_digital_gain_ok()
{
    if (crop_preset_index == 12 || crop_preset_index == 13)
    {
        /* 5.8K 3:2 / 5.7K 1.53 (open gate / anamorphic full-res, 3930 / 3820 RAW rows): the 0x12 tap does not carry the whole frame
         * (same limit as the "increased resolution" heuristic below), ch4 is still running at the preview RD => stuck noisy preview
         * [M FX905 / FX906 06.12.: ch4 at RD 69/75, 90/135, 152/157 only in sessions entered with 12-bit gain active, 0 in 7 without].
         * Decided by the preset (set by Crop mood already in the menu), because raw_info lags the mode switch by seconds. */
        return 0;
    }

    if (bitdepth && crop_preset_index && output_format > OUTPUT_14BIT_LOSSLESS)
    {
        /* crop_rec Bit depth (analog reduction during REC) + digital gain = reduced twice, white level would not match => analog only */
        return 0;
    }

    if (video_mode_resolution == 1 && (output_format > OUTPUT_14BIT_LOSSLESS || bpp_digital_gain() != 14))
    {
        /* Canon 720p HFR: the digital gain uses the DEFCORRE tap
         * (raw type 0x12), which carries a whole frame only when the prepro area covers the slurp (raw.c: 8..12-bit lossless "will only
         * work every other frame"). Canon 720p prepro covers 692 lines, the 3x3 720p HFR presets read 835-1110 => every other frame was
         * compressed from a stale lower part (Compression error -3). Slurp height as raw_lv_get_resolution on the 5D3 (last - first - 1)
         * > 728 => no digital gain (14-bit). Also covers Crop mood 3x3 Bit depth (14-bit lossless output + gain) [M FX798 ABAB A 5/20, B 0/20]. */
        const int h = (int)(shamem_read(0xC0F06804) >> 16) - (int)(shamem_read(0xC0F06800) >> 16) - 1;
        if (h > 728) return 0;
    }

    if (output_format > OUTPUT_14BIT_LOSSLESS && lvfix_ld_ok && lv_dispsize == 1)
    {
        /* full-scene 1x3: prepro area and Hiv cover the full RAW height (lvfix preset) => the 0x12 tap carries the whole frame */
        return 1;
    }

    if (output_format > OUTPUT_14BIT_LOSSLESS)
    {
        /* fixme: not working in modes with higher resolution */
        /* the numbers here are an upper bound that should cover all models */
        /* our hi-res crop_rec modes will go higher than these limits, so this heuristic should be OK */
        int default_width  = (lv_dispsize > 1) ? 3744 : 2080;
        int default_height = (lv_dispsize > 1) ? 1380 : video_mode_fps <= 30 ? 2080 : 728;

        if (raw_info.width > default_width || raw_info.height > default_height)
        {
            return 0;
        }
    }

    /* no known contraindications */
    /* note: temporary overrides such as half-shutter
     * are handled in setup_bit_depth_digital_gain */
    return 1;
}

extern WEAK_FUNC(ret_0) int dual_iso_get_recovery_iso(void);   /* dual_iso: recovery ISO (raw) while active, else 0 */
extern int hdr_video_enabled(void);   /* core: HDR video alternates two ISOs */

/* K163: the slot needs the 15 % margin only when a frame can compress ABOVE its RAW size: real 14-bit data (no digital
 * gain BPP_D, no crop_rec analog bit reduction - the test of raw_digital_gain_ok above) AND a high ISO.
 * [M] max frame / RAW 14 b: ISO 100 0.51, 1600 0.62, 3200 0.62, 6400 0.84, 8000 > 1 (bright scene, FX1106), 12800 0.999 + 3 x -3.
 * T5 flat-noise model x 1.10 scene detail: ISO 3200 0.94, 4000 0.97, 5000 0.99, 6400 1.02 => margin above ISO 3200;
 * Auto ISO (raw 0) can rise during REC, Dual ISO records its recovery ISO, HDR video alternates two ISOs => margin.
 * The idle poll (250 ms) keeps the layout for the current ISO; REC start fixes it for the clip (slot size is constant during REC). */
static int slot_margin14(void)
{
    if (BPP_D != 14 || (bitdepth && crop_preset_index)) return 0;
    if (lens_info.raw_iso == 0 || hdr_video_enabled()) return 1;
    return MAX((int)lens_info.raw_iso, dual_iso_get_recovery_iso()) > ISO_3200;
}

/* Recording Status Indicator Options */
#define INDICATOR_OFF        0
#define INDICATOR_IN_LVINFO  1
#define INDICATOR_ON_SCREEN  2
#define INDICATOR_RAW_BUFFER 3

/* auto-choose the indicator style based on global draw settings */
/* GD off: only "on screen" works, obviously */
/* GD on: place it on the info bars to be minimally invasive */
#define indicator_display (show_graph ? INDICATOR_RAW_BUFFER : get_global_draw() ? INDICATOR_IN_LVINFO : INDICATOR_ON_SCREEN)

/* state variables */
static struct semaphore * settings_sem = 0;

/* fixme: resolution parameters are updated from multiple tasks */
/* (though they do not run all at the same time) */
static GUARDED_BY(settings_sem) int res_x = 0;
static GUARDED_BY(settings_sem) int res_y = 0;
static GUARDED_BY(settings_sem) int max_res_x = 0;
static GUARDED_BY(settings_sem) int max_res_y = 0;
static GUARDED_BY(settings_sem) float squeeze_factor = 0;
static GUARDED_BY(settings_sem) int max_frame_size = 0;
static GUARDED_BY(settings_sem) int max_frame_size_base = 0;   /* K163: slot without the real 14-bit margin - Smaller files thresholds (mlvl_huf[6]) stay as calibrated */
static GUARDED_BY(settings_sem) int frame_size_uncompressed = 0;
static GUARDED_BY(settings_sem) int configured_max_frame_size = 0;
static GUARDED_BY(settings_sem) int configured_fullres_buf_size = 0;
static GUARDED_BY(settings_sem) int configured_pre_recording_settings = 0;

static GUARDED_BY(LiveViewTask) int skip_x = 0;
static GUARDED_BY(LiveViewTask) int skip_y = 0;
static GUARDED_BY(LiveViewTask) int frame_offset_x = 0;
static GUARDED_BY(LiveViewTask) int frame_offset_y = 0;
static GUARDED_BY(GuiMainTask)  int frame_offset_delta_x = 0;
static GUARDED_BY(GuiMainTask)  int frame_offset_delta_y = 0;

#define RAW_IDLE      0
#define RAW_PREPARING 1
#define RAW_RECORDING 2
#define RAW_FINISHING 3
#define RAW_PRE_RECORDING 4

static volatile int raw_recording_state = RAW_IDLE;
static volatile uint32_t rec_start_t = 0;   /* time of a REC start (ms | 1) until it records or ends, 0 = none; see mlvl_rec_state bit 0x80 */

/* 5D3 fix: card spanning end of recording. The SD writer (thread 1) used to run the
 * main thread's finishing code too: when it finished AFTER thread 0 had already cleaned up, it
 * locked the UI again (gui_uilock EVERYTHING, never released) and left the state in RAW_FINISHING
 * forever => "Busy", REC cannot be stopped/started, camera cannot be turned off; a late INT_MIN to the
 * compression task also raced measure_compression_ratio (ASSERT RAW_IS_IDLE, shoot_task stuck).
 * Now only thread 0 owns the state/UI lock, and it waits for the SD writer before freeing buffers. */
static volatile int sd_writer_busy = 0;
/* SD thread write error (card full / write failed): dropping the WHOLE queue and ending thread 1 is not enough, because
 * only thread 0 sets RAW_FINISHING => REC went on on CF only with a 10-26 frame gap and the slots stayed FULL.
 * So thread 1 keeps the queue, sets a flag and exits quietly; thread 0 ends the clip (message + beep as upstream) and writes the rest of the queue to CF. */
static volatile int sd_writer_failed = 0;

#define RAW_IS_IDLE      (raw_recording_state == RAW_IDLE)
#define RAW_IS_PREPARING (raw_recording_state == RAW_PREPARING)
#define RAW_IS_RECORDING (raw_recording_state == RAW_RECORDING || \
                          raw_recording_state == RAW_PRE_RECORDING)
#define RAW_IS_FINISHING (raw_recording_state == RAW_FINISHING)

#define VIDF_HDR_SIZE 64

/* one video frame */
struct frame_slot
{
    void* ptr;          /* image data */
    int size;           /* total size, including overheads (VIDF, padding);
                           max_frame_size for uncompressed data, lower for compressed */
    int payload_size;   /* size effectively used by image data */
    int frame_number;   /* from 0 to n */
    void* group_end;    /* end of the contiguous memory shared by this slot and its neighbours (same value = same group) */
    uint8_t is_meta;    /* when used by some other module and does not contain VIDF, disables consistency checks used for video frame slots */
    enum {
        SLOT_FREE,          /* available for image capture */
        SLOT_RESERVED,      /* it may become available when resizing the previous slots */
        SLOT_CAPTURING,     /* in progress */
        SLOT_LOCKED,        /* locked by some other module */
        SLOT_FULL,          /* contains fully captured image data */
        SLOT_WRITING        /* it's being saved to card */
    } __attribute__((packed)) status;   /* own byte: written from other tasks than is_meta */
};

static GUARDED_BY(settings_sem) struct memSuite * shoot_mem_suite = 0;  /* memory suite for our buffers */
static GUARDED_BY(settings_sem) struct memSuite * srm_mem_suite = 0;

static GUARDED_BY(settings_sem) void * fullsize_buffers[2];         /* original image, before cropping, double-buffered */
/* Passive export of fullsize_buffers[0] (idle outside REC) for lvfix: in the 3.3K mode lvfix alternates the RAW slurp target outside REC;
 * mlv_lite behaviour unchanged. fs0 = 0 when it does not exist or equals raw_info.buffer (single buffering); gen++ on every change. */
volatile uint32_t mlvl_fs0 = 0, mlvl_fs0_sz = 0, mlvl_fs0_gen = 0;
volatile int mlvl_rx = 0, mlvl_ry = 0, mlvl_sx = 0, mlvl_sy = 0;   /* passive export of the recording framing (res_x/res_y, crop (skip_x + 7) & ~7 / skip_y & ~1) - lets lvfix log whether the preview matches exactly */
/* lvfix telemetry (REC 1x1, passive): T_c = lossless compression time per frame [us] + size; [0..3] menu (ratio measurement in standby) n/last/min/max,
 * [4..9] clip n/sum/min/max/over 41.7 ms/sum kB, [10] menu measurement skipped (lvfix a1 preview running = RD on read conn 1, same resource as TTL), [11] frames in clip,
 * [12] buffer_full at the end, [13] last size B, [14] compression errors during REC. Reset in PREPARING (except menu). */
volatile uint32_t mlvl_tc[16] = { 0 };
static volatile int cerr_stop = 0;   /* REC stopped after 3 compression errors in a row (message at the stop) */
/* lvfix telemetry (without memory a REC gets no slots = empty clip + mlv_snd "fatal: no buffers"): [0] realloc_buffers, [1] of which out of memory,
 * [2] state bits (prev ^ cur) of the last realloc caused by a state change, [3] release after REC, [4] release when RAW is off, [5] idle restore without memory,
 * [6] REC without buffers => realloc at start, [7] REC refused (still no memory), [8]/[9] shoot/SRM MB at the last REC start, [10] memory held now (1 shoot | 2 SRM - read by lvplay when it allocates). Cumulative since power-on. */
volatile uint32_t mlvl_mem[11] = { 0 };
/* Err 70 (5D3 1.2.3): the reserve for Canon's LV JPEG suite (mlvl_rsv) and the test lever mlvl_idle_nohold were removed: Err 70 came with the
 * reserve as well, and its cause is REC reaching Canon outside plain LiveView (see raw_rec_keypress_cbr; restore: git show fx1053:modules/mlv_lite/mlv_lite.c). */
/* ── ERR80 (02.12.2026): photo -> movie changes Canon's shooting type while mlv_lite takes all
 * shoot + SRM memory (realloc_buffers). The test lever mlvl_e80_gate (H1 hold the realloc until Canon settles, H2 free without UILOCK; default 0) was
 * archived on 05.12.2026 (Err80 is solved by the photo-mode fix, lvfix FX898; restore: git show archiv-pred-uklid-fx904:modules/mlv_lite/mlv_lite.c).
 * Passive times (read by lvfix for the return from photo mode and by the lvdbg kit, line PV1): [0]/[1] start/end of realloc_buffers, [2]/[3] start/end of
 * free_buffers, [4] reallocs from the poll, [5] delay of the last one since the request (ms), [6] icu_uilock before the lock, [9] t of the movie LV edge
 * (0 = not running), [10] t of the last shooting_type change, [11] frees from the poll (RAW inactive), [12] icu_uilock before it, [16] shoot MB /
 * [17] SRM blocks after the last realloc_buffers; [7], [8], [13], [14], [15] belonged to the lever (stay 0). Times = ms | 1. */
volatile uint32_t mlvl_e80[18] = { 0 };
/* REC key blocked outside plain LiveView or in 10x (raw_rec_keypress_cbr): [0] count, [1] state of the last one (bits 0-3 gui_state, 4 display on,
 * 5 LV paused, 6 ML menu, 7 mlv_lite holds memory, 8 10x in a mode with its own RAW buffer, 9 LiveView off), [2] its time (ms | 1). Read by lvfix / lvtest / lvdbg / lossrec. */
volatile uint32_t mlvl_qrec[3] = { 0 };
/* QLV1: START/STOP passed to Canon while its LiveView is off (Canon ends LV after 30 min without operation, START/STOP starts it again):
 * [0] count, [1] state (bits 0-3 gui_state, 4 display on), [2] time (ms | 1). Read by lossrec. */
volatile uint32_t mlvl_qlv[3] = { 0 };
static volatile uint32_t qlv_off = 0;   /* ms | 1 since Canon's LiveView is off (poll), 0 = LV on */
extern int kib_notice(const char *txt) __attribute__((weak));   /* lvplay: product notice (yellow, centred, 3 s in live LV); 0 = not shown now */
static void prod_note(int ms, const char *txt) { if (!kib_notice || !kib_notice(txt)) NotifyBox(ms, "%s", txt); }   /* user-facing message; developer messages stay NotifyBox */
static volatile uint32_t e80_lvt = 0, e80_stt = 0;   /* t of the movie LV edge / last shooting type change (poll, passive) */
/* Passive recon of SRM blocks: 5.8K REC is long only with 78 MB of SRM
 * (2 blocks => 5th slot), otherwise 39 MB; after og1_tick ("SRM 3 -> 2") a block can get lost between reallocs. Ring of 6 events x 6 words: [0] count,
 * then { t ms | reason << 28 (1 allocation, 2 og1_tick, 3 REC start, 4 before release), number of SRM suite blocks, address of block 1 and 2, raw_info.buffer, fullsize_buffers[0] }.
 * RAM only, no HW reads, printed by lvdbg (debug kit). mlv_lite behaviour unchanged. */
static volatile uint32_t mlvl_srm[1 + 6 * 6] = { 0 };
static void srm1_rec(uint32_t why)
{
    uint32_t n = 0, a0 = 0, a1 = 0;
    if (srm_mem_suite) { struct memChunk * c = GetFirstChunkFromSuite(srm_mem_suite);
        while (c && n < 16u) { const uint32_t a = (uint32_t)GetMemoryAddressOfMemoryChunk(c); if (n == 0) a0 = a; else if (n == 1) a1 = a; n++; c = GetNextMemoryChunk(srm_mem_suite, c); } }
    const uint32_t o = 1u + (mlvl_srm[0] % 6u) * 6u;
    mlvl_srm[o] = ((uint32_t)get_ms_clock() & 0x0FFFFFFFu) | (why << 28); mlvl_srm[o + 1] = n; mlvl_srm[o + 2] = a0; mlvl_srm[o + 3] = a1;
    mlvl_srm[o + 4] = (uint32_t)raw_info.buffer; mlvl_srm[o + 5] = (uint32_t)fullsize_buffers[0];
    mlvl_srm[0]++;
}
/* State for the lvfix REC lock after a clip (REC_READY), READ ONLY - mlv_lite behaviour unchanged.
 * Bits: 0-2 raw_recording_state (0 IDLE, 1 PREPARING, 2 RECORDING, 3 FINISHING, 4 PRE_RECORDING), 8 SD writer (spanning) running (after the 30 s end-of-clip timeout
 * also after STOPPED), 16 Movie Restart pending, 32 memory realloc pending (polling in ShootTask - REC earlier = realloc at start + 2nd realloc in PREPARING), 64 memory held (shoot | SRM),
 * 0x80 REC key accepted, the recording task has not reached RECORDING yet (at most 5 s: a task that was never created must not hold it). */
static volatile int mlvl_rlc = 0;   /* copy of `realloc` from raw_rec_polling_cbr (export only) */
/* REC key accepted, but raw_rec_task is not in RAW_PREPARING yet: it waits for settings_sem, which the 4x/s standby refresh can hold while
 * LiveView restarts. raw_recording_state still says IDLE then (it must: the refresh relies on it), so the keys have to check this too. */
static int rec_pending(void)
{
    const uint32_t t = rec_start_t;
    return t && (int32_t)((uint32_t)get_ms_clock() - t) < 5000;   /* signed: t = ms | 1 may be 1 ms ahead */
}
/* [0] ms from the REC key to RAW_PREPARING (last start), [1] max, [2] REC presses / [3] zoom presses dropped in that gap,
 * [4] reallocs put off until the end of a REC start (read by lvtest) */
volatile uint32_t mlvl_rsg[5] = { 0 };
/* The ML menu stays closed from the REC key press until the clip is closed (core, handle_ml_menu_erase). */
extern int (*menu_open_locked)(void) __attribute__((weak));
static int rec_busy(void) { return !RAW_IS_IDLE || rec_pending(); }
int mlvl_rec_state(void)
{
    return (raw_recording_state & 7) | (sd_writer_busy ? 8 : 0) | (should_restart_recording ? 16 : 0) | (mlvl_rlc ? 32 : 0) | ((shoot_mem_suite || srm_mem_suite) ? 64 : 0)
         | (rec_pending() ? 0x80 : 0);
}
/* og1_tick (RAW buffer for modes larger than the default buffer): [0] attempts, [1] of which RAW buffer obtained,
 * [2] raw_info.buffer after the attempt, [3] RAW request B (w*h*14/8 from shadow 6800/6804), [4] mlv_lite SRM buffers before, [5] after, [6] ms of the last attempt (cumulative since power-on) */
volatile uint32_t mlvl_og1[7] = { 0 };
/* The core (src/exmem.c srm_alloc_internal) takes all SRM blocks from Canon and FREES the 1st one; it reuses it (use-after-free)
 * ONLY when the whole shoot memory is allocated at that moment (shoot_full_suite), otherwise it drops it. In 5.8K / 5.7K 1.53 the RAW buffer (raw.c fio_malloc = 1 SRM block)
 * allocates SRM by itself - at LV start or after mlv_lite released its memory after REC (nobody holds shoot) => 2 blocks remain: RAW 1 + mlv_lite 1 => 4 slots => 5.8K REC 10-13 frames
 * (measured). When mlv_lite allocates SRM while holding the whole shoot memory (og1_tick 3 -> 2), mlv_lite gets 2 => 5 slots => 153 / 154 frames (measured).
 * Fix: same procedure as og1_tick (free mlv_lite SRM, RAW release + request, SRM again) also when the RAW buffer ALREADY exists, but mlv_lite holds < 2 blocks and holds the whole shoot
 * memory; once per mlv_lite allocation (mlvl_mem[0]), at most 8 per power-on. [0] attempts, [1] mlv_lite SRM blocks after the last one. */
static volatile uint32_t mlvl_og1b[2] = { 0 };
/* 5.8K short clips: compression is healthy (115 ms, never stuck), but after ~3 frames vsync finds no free slot => buffer_full (measured).
 * Passive slot snapshot (RAM reads only, in vsync) - mlvl_sl[0] at the 1st frame of the clip (before slot selection), mlvl_sl[1] at the 1st slot selection failure.
 * slot word = state (4 b: 0 FREE 1 RESERVED 2 CAPTURING 3 LOCKED 4 FULL 5 WRITING 6 META) | size in 64 KiB << 4 (12 b) | (ptr >> 16) << 16; 0xFFFFFFFF = no slot.
 * [16] total_slot_count, [17] valid_slot_count, [18] capture_slot. mlvl_vs: [0] vsync during REC, [1] frames sent to compression, [2] buffer_full returns,
 * [3] invalid settings (FINISHING), [4] no slot, [5] frame_count at the 1st failure (0..5 per clip); [6] slot 0 returned after the menu measurement (since power-on). */
#define SL1_N 16
static volatile uint32_t mlvl_sl[2][SL1_N + 3] = { { 0 } };
static volatile uint32_t mlvl_vs[8] = { 0 };   /* [7] 5.8K clips without sound (since power-on) */
static volatile uint32_t mlvl_fb1x = 0;   /* free_buffers with a RAW buffer other than fullsize_buffers[1] (used to ASSERT) - lvdbg line SRM1 */
/* Smaller files (menu RAW video): Huffman table of the lossless encoder (huf_rec_start / huf_rec_adapt, lj92_huff.h). Default ON
 * (camera FX900-FX902 [M]: 0 compression errors in 87 clips, never larger than Canon's table in mode 2, in-camera player decodes it). */
extern int mlvl_huff __attribute__((section(".data")));
CONFIG_INT("raw.smaller_files", mlvl_huff, 1);
/* telemetry for the kit (mlvl_diag huf), per clip unless noted: [0] REC starts with the option ON (since power-on), [1] table used
 * at the start (0 Canon's, 2 fixed for the bit depth), [2] why Canon's table stayed at the start (bits: 1 RAM copy != ROM table, 4 not a
 * lossless format, 64 bad table shape, 128 read-back after the write failed, 256 not 5D3 1.2.3, 512 no fixed table for the bit depth,
 * 1024 14 bit), [3] path << 8 | bit depth (path 0 = 14 bit, 1 analog crop_rec, 2 digital gain), [6] slot bits per pixel x100,
 * [8] time at REC start (us), [9] frames compressed, [10] their size (KiB), [11] largest frame (B), [12] end of clip: 1 Canon's table
 * restored + read back, 2 read-back differs, 3 not restored (power switch), [13] checksum of our table, [14] table mode of the clip
 * (always 2 = table following the recorded frames; log field). [9..11] are filled with the option OFF too. [7], [15], [16] and reasons 2 / 8 / 16 / 32 / 2048
 * belonged to the archived LiveView statistics and ISO limit (archiv-pred-uklid-fx902).
 * [6] = slot (max_frame_size) in bit/px x100 for every clip with the option ON.
 * Table following the recorded frames (huf_rec_adapt): [4] / [5] = estimate of the table in use from the last recorded frames
 * (per mille of Canon's / bit/px x100; 0 before the first decision), [17] decisions, [18] table switches, [19] emergency switches to
 * Canon's table (a recorded frame above 70 % of the slot), [20] largest time of one frame's share (us), [21] kinds used (bit 1 << kind),
 * [22] samples of the last decision, [23] table in RAM at the end (kind), [24] the estimate of the fixed table at the last decision
 * (per mille of Canon's; 0 = no fixed table), [25] the estimate of the fitted table at the last decision (per mille of Canon's). */
static volatile uint32_t mlvl_huf[26] = { 0 };
/* Smaller files: the clip starts with the fixed table of the bit depth (8-12 bit; 14 bit with Canon's) and then the table follows the RECORDED
 * frames (huf_rec_adapt in compress_task: first decision right after the first frame, then every 16 frames the best of Canon's / fixed / fitted
 * table) [M FX902-FX904: never larger than Canon's; vs fixed tables 0-19 % smaller, vs Crop Mor3's 0-26 %]. The test lever mlvl_huf_mode
 * (1 fixed only, 3 Crop Mor3 tables) was archived (restore: git show archiv-pred-uklid-fx904:modules/mlv_lite/mlv_lite.c). */
/* clip black level at 14 bit - [0] measured by raw.c at REC start, [1] written to RAWI, [2] replaced by the fixed value (cumulative since power-on) */
static volatile uint32_t mlvl_blk[3] = { 0 };
/* effective bit depth of the clip, for the log; at REC start [0] container BPP, [1] effective BPP_D (digital gain),
 * [2] analog crop_rec bitdepth (0 = 14 b, 1..4 = 8/9/10/12 b), [3] white written to RAWI (in BPP), [4] output_format */
volatile uint32_t mlvl_bits[5] = { 0 };
/* RD2 (FX817): result of the raw detection at every REC start, read-only state for the test kit (lvtest: a REC that failed on raw detect
 * created no file => no card protection) - [0] REC starts (written last), [1] ok, [2] tries, [3] ms. The per-reason core failure copy
 * (kib_rdh / kib_rdf, bpp, black, 6804) answered FX817-FX825 and was removed 02.12. (tag fx840); reasons stay in the kit (mlvl_rawdet_hook). */
volatile uint32_t mlvl_rd2[4] = { 0 };
#define BLACK14_5D3 2047   /* = raw.c BLACK_LEVEL (EVF_STATE: 60D and newer have a fixed black level) */
static void mlvl_tc_note(uint32_t us, int sz)
{
    if (RAW_IS_IDLE) { mlvl_tc[0]++; mlvl_tc[1] = us; if (!mlvl_tc[2] || us < mlvl_tc[2]) mlvl_tc[2] = us; if (us > mlvl_tc[3]) mlvl_tc[3] = us; mlvl_tc[13] = sz > 0 ? (uint32_t)sz : 0; return; }
    if (sz < 0) mlvl_tc[14]++;
    mlvl_tc[4]++; mlvl_tc[5] += us; if (!mlvl_tc[6] || us < mlvl_tc[6]) mlvl_tc[6] = us; if (us > mlvl_tc[7]) mlvl_tc[7] = us; if (us > 41708u) mlvl_tc[8]++;
    if (sz > 0) { mlvl_tc[9] += (uint32_t)sz >> 10; mlvl_tc[13] = (uint32_t)sz; }
}
/* lvfix: does REC 1x1 write to CF (alone, or CF+SD spanning), NOT to SD only? (logic of get_cf_dcim_dir; variables only, no FIO - called from a key handler) */
int mlvl_rec_cf(void) { return cam_dualcard && !h264_proxy_menu && (card_spanning || pref_card != 2); }
/* crop_rec: container bit depth the next REC requests from the LV RAW stream (14 = the LV pitch stays; 12 / 10 = uncompressed, the pitch
 * changes at REC start). Decides the 1x3 preview from RAM before REC (variables only). */
int mlvl_bpp(void) { return BPP; }
extern WEAK_FUNC(ret_0) int crop_rec_ycut(void);   /* crop_rec: extra readout rows removed at the BOTTOM (3.3K / 3.5K Full REC), 0 = unchanged */
extern WEAK_FUNC(ret_0) int lvfix_a1_active(void);   /* lvfix: the a1 preview is running (RD from RAM on read conn 1) */
extern WEAK_FUNC(ret_0) int lvfix_raw_partial(void);   /* lvfix: RAW buffer incomplete outside REC (full-scene 1x3) => black level autodetection from it is invalid */
/* Global Draw ON = our lvfix HW preview + ML overlays. lvfix_native_preview != 0 => no Framing
 * (CPU preview = lag), overlays off during REC (only with GD in menu), no Frozen LV; lvfix_gd_rect = recording rectangle on the LCD for ML cropmarks. Without lvfix (WEAK) = original behaviour. */
extern WEAK_FUNC(ret_0) int lvfix_native_preview(void);
extern WEAK_FUNC(ret_0) int lvfix_gd_rect(int *x, int *y, int *w, int *h);
extern WEAK_FUNC(ret_0) void kib_crop_rect_is_image(int on);   /* core: the rectangle is our preview => cropmarks draw nothing outside it */
extern WEAK_FUNC(ret_0) uint32_t lvfix_og_rdspan(void);   /* lvfix: length of the RD ANAM read from the start of the RAW buffer (setup_buffers: zeroed reserve after the frame) */
extern WEAK_FUNC(ret_0) int crop_mood_rec_res(int *w, int *h, int raw_ok);   /* crop_rec: recording resolution of the selected Crop mood, until the live LV shows it */
/* The live raw_info under the menu does not reflect the recording mode yet - 5.8K / 5.7K 1.53 has no RAW buffer (it is created only by og1_tick,
 * ~1-2.5 s, measured), 1x1 after confirming in the menu in x1 (x5 only after the menu is closed) => the RAW video resolution would update late.
 * So the menu shows the RECORDING resolution of the selected mode from crop_rec. DISPLAY only; settings, buffers and recording still use raw_info. 1 = taken from crop_rec. */
static int menu_res(int *w, int *h) { *w = res_x; *h = res_y; return crop_mood_rec_res(w, h, raw_info.buffer ? 1 : 0); }
extern WEAK_FUNC(ret_0) const char * crop_mood_ar(int ai);   /* crop_rec: real ratio of the Crop mood recording while it drives this index (display only) */
extern int get_global_draw_setting(void);
static volatile uint32_t mlvl_gd[6] = { 0 };   /* for the lvfix log: [0] should_preview queries, [1] returned 0 by the gate, [2] Framing drawn, [3] cropmarks from lvfix, [4] GD killed during REC, [5] Frozen LV skipped */
static const int gd1_kill = 1;   /* overlays off during REC (0 = overlays stay during REC, kill_gd only from the menu) */
extern WEAK_FUNC(ret_0) int lvfix_ttlm_pre(void);   /* lvfix: TTL vs STOP timing measurement (variable reads only, task context) */
extern WEAK_FUNC(ret_0) void lvfix_ttlm_post(uint32_t t_end, int sz);
extern WEAK_FUNC(ret_0) int lvfix_ttl_keep(void);   /* lvfix: REC clip with preview (lvfix policy) => do not restore the priority after TTL_Start */
extern WEAK_FUNC(ret_0) int lvfix_ttl_prio(void);   /* lvfix: compress_task priority from waiting for RD until TTL_Start (0 = unchanged) */
extern WEAK_FUNC(ret_0) int lvfix_ttl_wait(uint32_t ms);   /* lvfix: RD x TTL handshake on read conn 1 */
static volatile uint32_t mlvl_a38[16] = { 0 };
static volatile uint32_t mlvl_wg[2 * 16] = { 0 };   /* lvfix telemetry (Full writes ~6 MB at a time, Centre ~12 MB): per thread [0..3] writes with 1/2/3/4+ frames, [4..7] kB, [8..11] ms in FIO,
                                               * [12] group ended: frame not ready, [13] non-contiguous, [14] end of queue, [15] cut short before overflow (frame_limit) */
static volatile uint32_t mlvl_sdw[7] = { 0 };   /* lvfix telemetry (a clip went to CF only, SD without .M00): since power-on [0] REC starts with spanning, [1] SD writer not created (task_create),
                                         * [2] task_create code of the last failure, [3] SD file not created (File create error), [4] SD header not written, [5] REC stopped by Require SD card, [6] SD write failed during REC - RAM only */
volatile uint32_t mlvl_wbusy[2] = { 0 };   /* write_frames running now (0 = CF, 1 = SD with spanning) - read by the lvfix STOP hook */
static volatile uint32_t mlvl_wr[2 * 4] = { 0 };   /* lvfix telemetry (buffer_full 3.3K 16:9 Full vs Centre): writes per thread (0 = CF, 1 = SD with spanning) - [4t] kB, [4t+1] ms in FIO_WriteFile, [4t+2] ms outside writes, [4t+3] writes */
/* BUF1: slot layout for COMPRESSED output. REC length = C / deficit,
 * C = what fits in the buffer (measured 3.3K 16:9: 119-141 MiB = ~26 frames of 280 MB): the chunk tail (< max_frame_size) stayed unused and the group was split at 32 MiB by a 64 B gap.
 * BUF1: group = whole chunk (the writer enforces the per-write limit 0xFFFE*512 B) + the tail goes into the 1st reserved slot of the group, further reserved ones after it with zero
 * size (= the invariant free_slot already creates) => shrink_slot appends the tail, and the tail + compression savings form another free slot.
 * BUF1 always with OUTPUT_COMPRESSION (without compression the original ML layout). */
/* BUF1 passive stats (RAM only): [0] BUF1 in the layout of the last build, [1] 1 | small_hacks << 8 | more_hacks << 16 (readback at init and build),
 * [2] clips (PREPARING) since power-on, [3] free slots at build, [4] KiB in free slots, [5] used tails KiB, [6] unused tails KiB (incl. chunks < slot),
 * [7] chunks, [8..15] chunk sizes KiB (2 per word: lo even, hi odd; first 16), [16] frames queued at REC end, [17] KiB in buffer at REC end
 * (slots CAPTURING/FULL/WRITING), [18] min. free slots per clip (0xFFFFFFFF = not measured), [19]/[20] max. duration of one write CF / SD ms,
 * [21] max. compressed frame B, [22] writes > 0xFFFE*512 B (must be 0), [23] groups ended by the 0xFFFE*512 B limit, [24] max_frame_size B. [16..23] reset in PREPARING. */
static volatile uint32_t mlvl_bst[25] = { 0 };
/* SL1 (LR14, read-only telemetry for lvtest): [0] slot-only rebuilds after a slot size change (full-size buffer kept), [1] full rebuilds after
 * a slot size change (the full rebuild picks another full-size buffer), [2] max_frame_size of the current layout B,
 * [3] last slot_margin14 decision (0 / 1) | raw ISO << 8. Reset only at power-on. */
volatile uint32_t __attribute__((used)) mlvl_slr[4] = { 0 };
/* CW1 (end of REC waits for the compression, cw_wait), since power-on, read by lvtest: [0] clips that had a frame in compression, [1] longest wait ms,
 * [2] waits that hit the limit, [3] unfinished frames dropped from the write queue, [4] frames still in compression when the buffers were freed (must be 0). */
volatile uint32_t __attribute__((used)) mlvl_cw[5] = { 0 };
/* lvface is stopped at REC start (More hacks >= 1, 5D3 1.2.3)
 * the Canon way (COM_ACT 0xC into the LVFACE queue) - read-only counters for lvdbg: [0] post OK, [1] post error (queue full => lvface keeps running during REC
 * natively, as with More hacks 0), [2] no valid LVFACE object (nothing called). Reset only at power-on. */
static volatile uint32_t mlvl_lvf[3] = { 0 };
/* Suspend AEWB at REC start (More hacks 2, 5D3 1.2.3) the Canon way, as the AEWB member cb FF0FFBF0 does:
 * TryPostEvent 0x17D54(MEM(A+4), A, 14, 0, 0xC), A = MEM(0x24354) => aewbLvComAct 0xC (WriteMovieGeroData
 * = array in RAM, ResetFaceAEL = AEL flags) -> IN 5 -> aewbSuspend with the right ctx -> st9 (ROM FF240B94); order of Canon's multicast (AEWB member 3 BEFORE LVFACE member 4).
 * Replaces the upstream direct aewbSuspend FF23FF10 with ctx MEM(0x25F94) = the lvface object ("Invalid Handle"; only unregistering the AEWB tick takes effect; state "ctx" 2/10 would write 0
 * to lvface +0x28 and keep the tick). Measured A/B over 24 + 24 REC: st9 24/24 right after the post and during REC, CPU unchanged (353 vs 352 per mille), AeWb restored after REC in both
 * (~88 ms/s), analog bit-depth push (8 b, 7 EV) 12/12. Only with Gmt st6 and AEWB st4/5, otherwise and on post error the upstream direct aewbSuspend (counter). Undone by the LV restart after REC.
 * Read-only: [0] post OK, [1] post error => direct, [2] guard (Gmt != st6 / AEWB not in st4/5 / object) => direct, [3] AEWB state before (last REC),
 * [4] AEWB state right after the post (last), [5] st9 after the post (cumulative), [6] Gmt state before (last). Reset only at power-on. */
static volatile uint32_t mlvl_aws_c[7] = { 0 };
#define BUF1_WMAX (0xFFFE * 512)   /* CFDMA: max. FFFF sectors at once (originally the group split in add_mem_suite) */
static int buf1_act = 0;           /* layout of the slots being built now (add_mem_suite) */
static int configured_buf1 = -1;   /* layout of the current slots (output change with / without compression at the same sizes => rebuild the slots) */
static void buf1_cfg(void) { mlvl_bst[1] = 1u | ((uint32_t)(small_hacks & 0xFF) << 8) | ((uint32_t)(more_hacks & 0xFF) << 16); }
volatile uint32_t mlvl_ttl[4] = { 0 };   /* lvfix: [0] TTL (lossless) running now, [1] start us, [2] end us, [3] count - lvfix does not attach RD to read conn 1 while TTL runs */   /* lvfix: 1st VIDF frameNumber mismatch (ASSERT 3803) - [0] count, [1..15] slot/ptr/size/status/fn/hdr fn/hdr bs/frame_count/ms/neighbours/fs */
static GUARDED_BY(LiveViewTask) int fullsize_buffer_pos = 0;        /* which of the full size buffers (double buffering) is currently in use */

/* Semaphore for protecting frame slots and the queue, for card spanning where
 * two threads will be accessing this stuff */
static struct semaphore * queue_sem = 0;

static volatile                 struct frame_slot slots[1023];      /* frame slots */
static GUARDED_BY(settings_sem) int total_slot_count = 0;           /* how many frame slots we have (including the reserved ones) */
static GUARDED_BY(settings_sem) int valid_slot_count = 0;           /* total minus reserved */
static GUARDED_BY(LiveViewTask) int capture_slot = -1;              /* in what slot are we capturing now (index) */
static volatile                 int force_new_buffer = 0;           /* if some other task decides it's better to search for a new buffer */


static GUARDED_BY(LiveViewTask) int writing_queue[COUNT(slots)+1];  /* queue of completed frames (slot indices) waiting to be saved */
static GUARDED_BY(LiveViewTask) int writing_queue_tail = 0;         /* place captured frames here */
static GUARDED_BY(RawRecTask)   int writing_queue_head = 0;         /* extract frames to be written from here */

static GUARDED_BY(LiveViewTask) int frame_count = 0;                /* how many frames we have processed */
static GUARDED_BY(LiveViewTask) int skipped_frames = 0;             /* how many frames we had to drop (only done during pre-recording) */
static GUARDED_BY(RawRecTask)   int chunk_frame_count[MAX_WRITER_THREADS] = {0};          /* how many frames in the current file chunk */
static volatile                 int buffer_full = 0;                /* true when the memory becomes full */
       GUARDED_BY(RawRecTask)   char * raw_movie_filename;          /* file name for current (or last) movie */
static GUARDED_BY(RawRecTask)   char chunk_filename[MAX_WRITER_THREADS][MAX_PATH];          /* file name for current movie chunk */
static GUARDED_BY(RawRecTask)   int64_t written_total[MAX_WRITER_THREADS] = {0};          /* how many bytes we have written in this movie */
static GUARDED_BY(RawRecTask)   int64_t written_chunk[MAX_WRITER_THREADS] = {0};          /* same for current chunk */
static GUARDED_BY(RawRecTask)   int writing_time[MAX_WRITER_THREADS] = {0};               /* time spent by raw_video_rec_task in FIO_WriteFile calls */
static GUARDED_BY(RawRecTask)   int idle_time[MAX_WRITER_THREADS] = {0};                  /* time spent by raw_video_rec_task doing something else */
static volatile                 uint32_t edmac_active = 0;
static volatile                 uint32_t skip_frames = 0;

/* for compress_task */
static struct msg_queue * compress_mq = 0;

static GUARDED_BY(RawRecTask)   mlv_file_hdr_t file_hdr[MAX_WRITER_THREADS];
static GUARDED_BY(RawRecTask)   mlv_rawi_hdr_t rawi_hdr;
static GUARDED_BY(RawRecTask)   mlv_rawc_hdr_t rawc_hdr;
static GUARDED_BY(RawRecTask)   mlv_idnt_hdr_t idnt_hdr;
static GUARDED_BY(RawRecTask)   mlv_expo_hdr_t expo_hdr;
static GUARDED_BY(RawRecTask)   mlv_lens_hdr_t lens_hdr;
static GUARDED_BY(RawRecTask)   mlv_rtci_hdr_t rtci_hdr;
static GUARDED_BY(RawRecTask)   mlv_wbal_hdr_t wbal_hdr;
static GUARDED_BY(LiveViewTask) mlv_vidf_hdr_t vidf_hdr;
static GUARDED_BY(RawRecTask)   uint64_t mlv_start_timestamp = 0;
       GUARDED_BY(RawRecTask)   uint32_t raw_rec_trace_ctx = TRACE_ERROR;

static int raw_rec_should_preview(void);

/* old mlv_rec interface stuff here */
struct msg_queue *mlv_block_queue = NULL;
/* registry of all other modules CBRs */
static cbr_entry_t registered_cbrs[32];


/* allow modules to set how many frames should be skipped */
void mlv_rec_skip_frames(uint32_t count)
{
    skip_frames = count;
}

/* register a callback function that is called when one of the events specified happens.
   event can be a OR'ed list of the events specified in mlv_rec_interface.h
 */
uint32_t mlv_rec_register_cbr(uint32_t event, event_cbr_t cbr, void *ctx)
{
    if(RAW_IS_RECORDING)
    {
        return 0;
    }
    
    uint32_t ret = 0;
    uint32_t old_int = cli();
    for(int pos = 0; pos < COUNT(registered_cbrs); pos++)
    {
        if(registered_cbrs[pos].cbr == NULL)
        {
            registered_cbrs[pos].event = event;
            registered_cbrs[pos].cbr = cbr;
            registered_cbrs[pos].ctx = ctx;
            ret = 1;
            break;
        }
    }
    sei(old_int);
    
    return ret;
}

/* unregister the specified CBR from all registered events */
uint32_t mlv_rec_unregister_cbr(event_cbr_t cbr)
{
    if(RAW_IS_RECORDING)
    {
        return 0;
    }
    
    uint32_t ret = 0;
    uint32_t old_int = cli();
    for(int pos = 0; (registered_cbrs[pos].cbr != NULL) && (pos < COUNT(registered_cbrs)); pos++)
    {
        /* is this the callback routine to be unregistered? */
        if(registered_cbrs[pos].cbr == cbr)
        {
            /* if so, just shift all entries below one entry up. this keeps a void-less list with all CBRs to improve performance */
            int32_t remaining = COUNT(registered_cbrs) - pos - 1;
            
            registered_cbrs[pos].cbr = NULL;
            
            if(remaining > 0)
            {
                memcpy(&registered_cbrs[pos], &registered_cbrs[pos + 1], remaining * sizeof(cbr_entry_t));
                registered_cbrs[COUNT(registered_cbrs)-1].ctx = NULL;
                ret = 1;
                break;
            }
        }
    }
    sei(old_int);
    
    return ret;
}

/* call registered callbacks for the events specified */
static void mlv_rec_call_cbr(uint32_t event, mlv_hdr_t *hdr)
{
    for(int pos = 0; (registered_cbrs[pos].cbr != NULL) && (pos < COUNT(registered_cbrs)); pos++)
    {
        /* there is still a possible race condition - if a module unregisters it's CBR during this function being called.
           while this is unlikely to ever happen (all current modules register their CBRs upon init and not within a CBR,
           this is still something that should be hardened. locks might be a bit too expensive.
           copying every entry to stack also a bit costly, but will cause other side effects.
        */
        if(registered_cbrs[pos].event & event)
        {
            registered_cbrs[pos].cbr(event, registered_cbrs[pos].ctx, hdr);
        }
    }
}

/* helper to write a MLV block into a FILE* and return if successful */
static int32_t mlv_write_hdr(FILE* f, mlv_hdr_t *hdr)
{
    mlv_rec_call_cbr(MLV_REC_EVENT_BLOCK, hdr);

    uint32_t written = FIO_WriteFile(f, hdr, hdr->blockSize);

    return written == hdr->blockSize;
}

/* return details about allocated slot */
void mlv_rec_get_slot_info(int32_t slot, uint32_t *size, void **address)
{
    if(slot < 0 || slot >= total_slot_count)
    {
        *address = NULL;
        *size = 0;
        return;
    }
    
    *address = slots[slot].ptr;
    *size = slots[slot].size;
}

/* this can be called from anywhere to get a free memory slot. must be submitted using mlv_rec_release_slot() */
int32_t mlv_rec_get_free_slot()
{
    int32_t ret = -1;

    for (int i = 0; (i < total_slot_count) && (ret == -1); i++)
    {
        uint32_t old_int = cli();
        if (slots[i].status == SLOT_FREE)
        {
            slots[i].status = SLOT_LOCKED;
            ret = i;
        }
        sei(old_int);
    }

    return ret;
}

/* mark a previously with mlv_rec_get_free_slot() allocated slot for being reused or written into the file */
void mlv_rec_release_slot(int32_t slot, uint32_t write)
{
    if(slot < 0 || slot >= total_slot_count)
    {
        return;
    }

    if(write)
    {
        uint32_t old_int = cli();
        slots[slot].status = SLOT_FULL;
        slots[slot].is_meta = 1;
        writing_queue[writing_queue_tail] = slot;
        INC_MOD(writing_queue_tail, COUNT(writing_queue));
        sei(old_int);
    }
    else
    {
        slots[slot].status = SLOT_FREE;
    }
}

/* set the timestamp relative to recording start */
void mlv_rec_set_rel_timestamp(mlv_hdr_t *hdr, uint64_t timestamp)
{
    hdr->timestamp = timestamp - mlv_start_timestamp;
}

/* queuing of blocks from other modules */
uint32_t mlv_rec_queue_block(mlv_hdr_t *hdr)
{
    mlv_set_timestamp(hdr, mlv_start_timestamp);
    msg_queue_post(mlv_block_queue, (uint32_t) hdr);
    
    return 1;
}

static inline int pre_recording_buffer_full()
{
    /* fixme: not very accurate with variable frame sizes */
    return 
        raw_recording_state == RAW_PRE_RECORDING &&
        frame_count - pre_record_first_frame >= pre_record_num_frames;
}

static inline int pre_recorded_frames()
{
    return (raw_recording_state == RAW_PRE_RECORDING)
        ? frame_count - pre_record_first_frame
        : 0;
}

static void refresh_cropmarks()
{
    {   int x, y, w, h;   /* our preview => recording rectangle from lvfix (mirror 0x80 => zebras/peaking/FC only inside the image; nothing outside it, the black is inside the image); with GD OFF ML draws nothing */
        if (lvfix_gd_rect(&x, &y, &w, &h)) { mlvl_gd[3]++; kib_crop_rect_is_image(1); set_movie_cropmarks(x, y, w, h); return; } }
    kib_crop_rect_is_image(0);   /* RAW geometry / reset => outside the rectangle per Outside frame (Black / Clear); unknown => nothing */
    if (lv_dispsize > 1 || raw_rec_should_preview() || !raw_video_enabled)
    {
        reset_movie_cropmarks();
    }
    else
    {
        int x = RAW2BM_X(skip_x);
        int y = RAW2BM_Y(skip_y);
        int w = RAW2BM_DX(res_x);
        int h = RAW2BM_DY(res_y);
        set_movie_cropmarks(x, y, w, h);
    }
}

static int calc_res_y(int res_x, int max_res_y, int num, int den, float squeeze)
{
    int res_y;
    
    if (squeeze != 1.0f)
    {
        /* image should be enlarged vertically in post by a factor equal to "squeeze" */
        res_y = (int)(roundf(res_x * den / num / squeeze) + 1);
    }
    else
    {
        /* assume square pixels */
        res_y = (res_x * den / num + 1);
    }
    
    res_y = MIN(res_y, max_res_y);

    if (OUTPUT_COMPRESSION)
    {
        /* no W*H alignment restrictions in this case */
        /* just make sure res_y is even */
        return res_y & ~1;
    }

    /* res_x * res_y must be modulo 16 bytes */
    switch (MOD(res_x * BPP / 8, 8))
    {
        case 0:     /* res_x is modulo 8 bytes, so res_y must be even */
            return res_y & ~1;

        case 4:     /* res_x is modulo 4 bytes, so res_y must be modulo 4 as well */
            return res_y & ~3;
        
        case 2:
        case 6:     /* res_x is modulo 2 bytes, so res_y must be modulo 8 */
            return res_y & ~7;

        default:    /* should be unreachable */
            return res_y & ~15;
    }
}

/* fixme: called from many tasks */
static REQUIRES(LiveViewTask)
void update_cropping_offsets()
{
    /* fixme: left_margin duplicate */
    int left_margin = (raw_info.active_area.x1 + 7) & ~7;
    int top_margin  = (raw_info.active_area.y1 + 1) & ~1;

    int sx = left_margin + (max_res_x - res_x) / 2;
    int sy = top_margin  + (max_res_y - res_y) / 2;
    { const int yc = crop_rec_ycut(); if (yc > 0) sy = COERCE(sy + yc / 2, top_margin, raw_info.active_area.y2 - res_y); }   /* keep the crop centred on the rows actually read: without it sy (234) was measured cut/2 above the preview frame (x5rc 2.39 294, 2.35 284) */

    if (FRAMING_PANNING)
    {
        sx += frame_offset_x;
        sy += frame_offset_y;
    }
    else if (FRAMING_CENTER && lv_dispsize > 1)
    {
        /* try to center the recording window on the YUV frame */
        int delta_x, delta_y;
        int ok = focus_box_get_raw_crop_offset(&delta_x, &delta_y);
        if (ok)
        {
            sx = COERCE(sx - delta_x, raw_info.active_area.x1, raw_info.active_area.x2 - res_x);
            sy = COERCE(sy - delta_y, raw_info.active_area.y1, raw_info.active_area.y2 - res_y);
        }
    }

    skip_x = sx;
    skip_y = sy;
    mlvl_rx = res_x; mlvl_ry = res_y; mlvl_sx = (skip_x + 7) & ~7; mlvl_sy = skip_y & ~1;   /* passive export for lvfix (mv640crop below is not used on 5D3 1x1) */
    
    refresh_cropmarks();
    
    /* mv640crop needs this to center the recorded image */
    if (is_movie_mode() && video_mode_resolution == 2 && video_mode_crop)
    {
        skip_x = skip_x + 51;
        skip_y = skip_y - 6;
    }
}

static REQUIRES(settings_sem)
void update_resolution_params()
{
    /* max res X */
    /* make sure we don't get dead pixels from rounding */
    int left_margin  = (raw_info.active_area.x1 + 7) & ~7;   /* ceil rounding to multiple of 8 pixels */
    int right_margin = (raw_info.active_area.x2 + 0) & ~7;   /* floor rounding */
    int max = (right_margin - left_margin);
    
    /* max image width is modulo 2 bytes and 8 pixels */
    /* (EDMAC requires W x H to be modulo 16 bytes) */
    /* (processing tools require W modulo 8 pixels for struct raw_pixblock) */
    
    max_res_x = max;
    
    /* max res Y */
    max_res_y = raw_info.jpeg.height & ~1;

    /* squeeze factor */
    int sampling_x   = raw_capture_info.binning_x + raw_capture_info.skipping_x;
    int sampling_y   = raw_capture_info.binning_y + raw_capture_info.skipping_y;

    squeeze_factor = sampling_y * 1.0 / sampling_x;

    /* res X */
    res_x = MIN(resolution_presets_x[resolution_index_x] + res_x_fine, max_res_x);

    /* res Y */
    int num = aspect_ratio_presets_num[aspect_ratio_index];
    int den = aspect_ratio_presets_den[aspect_ratio_index];
    res_y = calc_res_y(res_x, max_res_y, num, den, squeeze_factor);

    if (!OUTPUT_COMPRESSION)
    {
        /* check EDMAC restrictions (W * H multiple of 16 bytes) */
        ASSERT((res_x * BPP / 8 * res_y) % 16 == 0);
    }

    /* frame size */
    /* should be multiple of 512, so there's no write speed penalty (see http://chdk.setepontos.com/index.php?topic=9970 ; confirmed by benchmarks) */
    /* let's try 64 for EDMAC alignment */
    /* 64 at the front for the VIDF header */
    /* 4 bytes after for checking EDMAC operation */
    int frame_size_padded = (VIDF_HDR_SIZE + (res_x * res_y * BPP/8) + 4 + 511) & ~511;
    
    /* frame size without padding */
    /* must be multiple of 4 */
    frame_size_uncompressed = res_x * res_y * BPP/8;
    ASSERT(frame_size_uncompressed % 4 == 0);
    
    max_frame_size = frame_size_padded;
    max_frame_size_base = max_frame_size;

    if (OUTPUT_COMPRESSION)
    {
        /* max frame size for the lossless routine also has unusual alignment requirements */
/* is this working with reduced gain presets in crop_rec.c for 100d and eosm? Let´s try it out */
        /* 5D3: 85 % only above 16 MiB (5.8K). 3.3K 16:9 14-bit (10.5 MB) compresses over 85 % at ISO 12800: every frame
         * overflowed its slot (error -3) and the clip held only empty frames [M FX1042] -- up to 16 MiB the slot is the full size. */
        if ((max_frame_size > (cam_5d3_123 ? 16 : 10)*1024*1024) || (cam_eos_m || cam_100d))
        {
            /* at very high resolutions, restricting compressed frame size to 85%
             * (relative to uncompressed size) will help allocating more buffers */
            max_frame_size = (max_frame_size / 100 * 85) & ~4095;
            max_frame_size_base = max_frame_size;
        }
        else
        {
            max_frame_size &= ~4095;
            max_frame_size_base = max_frame_size;

            /* K163 (19.12.2026): real 14-bit data compresses ABOVE its uncompressed size in bright noisy areas. Canon's LJ92
             * table (T5) codes a pixel whose difference is 512..1023 in 15 bits and 1024..2047 in 19 bits, so at ISO 8000-12800
             * a bright frame goes over 14 bit/px: [M] FX1054 3.3K 16:9 ISO 12800 max 0.999 x RAW + 3 x error -3,
             * FX1106 2.8K 2.35 Centre ISO 8000 3 x error -3 => REC stopped ("Frames too large"). Lower bit depths keep the
             * 14-bit container slot (>= 14/12 of their data), so only real 14-bit gets a 15 % margin (T5 model of flat noise:
             * <= 1.10 x RAW up to ISO 25600 near white, + ~5 % scene detail). Slots shrink to the compressed size (shrink_slot)
             * and BUF1 reuses chunk tails, so the margin costs only the memory chunks smaller than the new slot
             * (7.16 MiB chunks: RAW 6.2-6.9 MiB modes keep ~194 instead of ~215 MiB of buffer; 20 % would also hit 1552x2328 / 2560x1440).
             * The margin is applied only where a frame can outgrow RAW (slot_margin14: ISO > 3200 / Auto / Dual ISO / HDR video):
             * REC performance at low ISO stays as before K163 (user 22.12.). */
            const int m14 = cam_5d3_123 && slot_margin14();
            mlvl_slr[3] = (uint32_t)m14 | ((uint32_t)lens_info.raw_iso << 8);   /* SL1 telemetry */
            if (m14)
            {
                max_frame_size = MIN((max_frame_size / 100 * 115 + 4095) & ~4095, 16*1024*1024);
                if (max_frame_size < max_frame_size_base) max_frame_size = max_frame_size_base;
            }
        }
    }

    update_cropping_offsets();
}

static char* guess_aspect_ratio(int res_x, int res_y)
{
    static char msg[20];
    int best_num = 0;
    int best_den = 0;
    float ratio = (float)res_x / res_y;
    float minerr = 100;
    /* common ratios that are expressed as integer numbers, e.g. 3:2, 16:9, but not 2.35:1 */
    static int common_ratios_x[] = {1, 2, 3, 4, 5, 3, 4, 16, 5, 5};
    static int common_ratios_y[] = {1, 1, 1, 1, 1, 2, 3, 9,  4, 3};
    for (int i = 0; i < COUNT(common_ratios_x); i++)
    {
        int num = common_ratios_x[i];
        int den = common_ratios_y[i];
        float err = ABS((float)num / den - ratio);
        if (err < minerr)
        {
            minerr = err;
            best_num = num;
            best_den = den;
        }
    }
    
    if (minerr < 0.05)
    {
        int h = calc_res_y(res_x, max_res_y, best_num, best_den, squeeze_factor);
        /* if the difference is 1 pixel, consider it exact */
        char* qualifier = ABS(h - res_y) > 1 ? "almost " : "";
        snprintf(msg, sizeof(msg), "%s%d:%d", qualifier, best_num, best_den);
    }
    else if (ratio > 1)
    {
        int r = (int)roundf(ratio * 100);
        /* is it 2.35:1 or 2.353:1? */
        int h = calc_res_y(res_x, max_res_y, r, 100, squeeze_factor);
        char* qualifier = ABS(h - res_y) > 1 ? "almost " : "";
        if (r%100) snprintf(msg, sizeof(msg), "%s%d.%02d:1", qualifier, r/100, r%100);
    }
    else
    {
        int r = (int)roundf((1/ratio) * 100);
        int h = calc_res_y(res_x, max_res_y, 100, r, squeeze_factor);
        char* qualifier = ABS(h - res_y) > 1 ? "almost " : "";
        if (r%100) snprintf(msg, sizeof(msg), "%s1:%d.%02d", qualifier, r/100, r%100);
    }
    return msg;
}

static int count_free_slots()
{
    int free_slots = 0;
    for (int i = 0; i < total_slot_count; i++)
        if (slots[i].status == SLOT_FREE)
            free_slots++;
    return free_slots;
}

static int get_estimated_compression_ratio()
{
    if (OUTPUT_COMPRESSION == 0)
    {
        /* no compression (100%) */
        return 100;
    }

    if (measured_compression_ratio)
    {
        /* we have a measurement from a recent frame */
        return measured_compression_ratio;
    }

    /* reasonable defaults */
    switch (output_format)
    {
        case OUTPUT_14BIT_LOSSLESS:
            return 60;
        case OUTPUT_12BIT_LOSSLESS:
            return 52;
        /* estimate (ratios to 14-bit lossless 0.74 / 0.66 / 0.59 / 0.53, measured) */
        case OUTPUT_11BIT_LOSSLESS:
            return 44;
        case OUTPUT_11BIT_LOSSLESS + 1:
            return 40;
        case OUTPUT_11BIT_LOSSLESS + 2:
            return 35;
        case OUTPUT_11BIT_LOSSLESS + 3:
            return 32;
        default:
            /* handle possible overflows from old config */
            output_format = OUTPUT_AUTO_BIT_LOSSLESS;
            return 50;
    }
    
    /* should be unreachable */
    ASSERT(0);
    return 0;
}

static int predict_frames(int write_speed, int available_slots)
{
    int fps = fps_get_current_x1000();
    int avg_frame_size = (OUTPUT_COMPRESSION)
         ? frame_size_uncompressed / 100 * get_estimated_compression_ratio()
         : max_frame_size;
    int capture_speed = avg_frame_size / 1000 * fps;
    int buffer_fill_speed = capture_speed - write_speed;

    if (buffer_fill_speed <= 0)
        return INT_MAX;
    
    float buffer_fill_time = available_slots * avg_frame_size / (float) buffer_fill_speed;
    int frames = buffer_fill_time * fps / 1000;
    return frames;
}

/* how many frames can we record with current settings, without dropping? */
static char* guess_how_many_frames()
{
    if (!measured_write_speed) return "";

    /* assume some variation around the measured value */
    int write_speed    = measured_write_speed * 1024 / 100 * 1024;
    int write_speed_lo = measured_write_speed * 1024 / 100 * 1024 / 100 * 95;
    int write_speed_hi = measured_write_speed * 1024 / 100 * 1024 / 100 * 105;

    int f_lo = predict_frames(write_speed_lo / 100 * 97, valid_slot_count);
    int f_hi = predict_frames(write_speed_hi / 100 * 97, valid_slot_count);
    
    static char msg[50];
    if (f_lo < 5000)
    {
        f_hi = MIN(f_hi, 10000);
        write_speed = (write_speed * 10 + 512 * 1024) / (1024 * 1024);
        if (f_lo != f_hi)
            snprintf(msg, sizeof(msg), "Expect %d-%d frames at %d.%dMB/s.", f_lo, f_hi, write_speed / 10, write_speed % 10);
        else
            snprintf(msg, sizeof(msg), "Expect around %d frames at %d.%dMB/s.", f_lo, write_speed / 10, write_speed % 10);
    }
    else
    {
        snprintf(msg, sizeof(msg), "Continuous recording OK.");
    }
    
    return msg;
}

static MENU_UPDATE_FUNC(write_speed_update)
{
    int fps = fps_get_current_x1000();
    int speed = (res_x * res_y * BPP/8 / 1024) * fps / 1024
        * get_estimated_compression_ratio() / 100 / 10;
    int ok = speed < measured_write_speed;
    speed /= 10;

    if (max_frame_size % 512)
    {
        MENU_SET_WARNING(MENU_WARN_ADVICE, "Frame size not multiple of 512 bytes!");
    }
    else
    {
        char compress[8];
        snprintf(compress, sizeof(compress),
            OUTPUT_COMPRESSION ? " (%d%%)" : "",
            get_estimated_compression_ratio(), 0
        );
        MENU_SET_WARNING(ok ? MENU_WARN_INFO : MENU_WARN_ADVICE, 
            "%d.%d MB/s, %dx%s, %d.%03dp%s. %s",
            speed/10, speed%10,
            valid_slot_count, format_memory_size(max_frame_size),
            fps/1000, fps%1000,
            compress, guess_how_many_frames()
        );
    }
}

extern void EngDrvOutLV(uint32_t reg, uint32_t val);
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;   /* lvfix: 1st power switch event (no allocation after the power switch) */
/* Crop mood 3x3 below 12 bit: the digital gain runs all the time (also outside REC) and Canon multiplies the coarse values back => the black level error turns
 * the shadows of the preview green (Y 30..60 U / V: 14 bit -8 / 6, 9 bit -11 / 3, 8 bit -14 / 1). Correction = black level of the greens C0F42738 (Canon
 * 0x08000800), picked from 11 rows measured per bit depth [M RC2Y]: shift 4.7 -> 1.8 (8 bit), 2.0 -> 1.2 (9 bit), 0.9 -> 0.4 (10 bit). The recording does
 * not change. Outside REC Canon rewrites C0F42734..44 (black, gains, push) in every frame, a single write is lost [M RC2Z] => once per frame in
 * evfSetParamInterrupt (CBR_VSYNC_SETPARAM), the place where ML writes the push C0F42744 (digic_iso_step) for the same gain. */
static volatile int dg_bpp = 14;   /* bit depth of the digital gain requested now */
static void FAST dg_black(void)
{
    const int bpp_d = dg_bpp;
    static const uint32_t gr[3] = { 0x08010801, 0x08010800, 0x08010800 };   /* 8 / 9 / 10 bit */
    static int on = 0;
    const int act = crop_cm_ldbits && bpp_d >= 8 && bpp_d <= 10;
    if ((!act && !on) || (&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested) return;   /* nothing after the power switch */
    const uint32_t v = act ? gr[bpp_d - 8] : 0x08000800;
    if ((uint32_t)shamem_read(0xC0F42738) != v) EngDrvOutLV(0xC0F42738, v);
    on = act;
}

/* for lossless compression: on recording start/stop, in standby
 * we configure this in standby to estimate compression ratio
 * when BPP_D is 14, it will restore default settings */
static REQUIRES(settings_sem)
void setup_bit_depth_digital_gain(int force_off)
{
    static int prev_bpp_d = 0;
    int bpp_d = BPP_D;

    if (RAW_IS_IDLE && (lv_dispsize == 10 || get_halfshutter_pressed()))
    {
        /* undo bit depth setup while focusing */
        bpp_d = 14;
    }

    if (force_off)
    {
        bpp_d = 14;
    }

    if (bpp_d != prev_bpp_d)
    {
        int div = 1 << (14 - bpp_d);
        raw_lv_request_digital_gain(bpp_d == 14 ? 0 : 4096 / div);
        dg_bpp = bpp_d;
        wait_lv_frames(2);
        prev_bpp_d = bpp_d;
    }
}

/* called when starting to record */
static REQUIRES(settings_sem)
void setup_bit_depth()
{
    raw_lv_request_bpp(BPP);
    setup_bit_depth_digital_gain(0);
}

/* called when recording ends, or when raw video is turned off */
static REQUIRES(settings_sem)
void restore_bit_depth()
{
    raw_lv_request_bpp(14);
    setup_bit_depth_digital_gain(1);
}

static void measure_compression_ratio()
{
    ASSERT(RAW_IS_IDLE);

    /* compress the current frame to estimate the ratio */
    /* assume we have at least one valid slot */
    /* note: we have the shooting memory pre-allocated while idle */
    if (valid_slot_count == 0)
    {
        /* no valid buffers yet? */
    return; 
    }
    
    ASSERT(slots[0].ptr);
    ASSERT(fullsize_buffers[0]);

    /* lvfix: the a1 preview (1x1) reads RAW from RAM via read conn 1 = the same resource as the lossless TTL => do not compress at the same time */
    if (lvfix_a1_active()) { mlvl_tc[10]++; return; }

    slots[0].status = SLOT_CAPTURING;

    msg_queue_post(compress_mq, INT_MAX);
    msg_queue_post(compress_mq, 1 << 16);
    msg_queue_post(compress_mq, INT_MIN);

    /* compression ratio will be updated in compress_task */
    while (slots[0].status == SLOT_CAPTURING)
    {
        msleep(10);
    }

    /* compress_task also marks the test frame SLOT_FULL and upstream never returns it.
     * A REC start without rebuilding the slots (setup_buffers returns 2 = configuration still valid) then has slot 0 permanently FULL - it is not
     * in the write queue, nobody frees it, and it blocks merging of neighbours => in 5.8K buffer_full after ~3 frames (measured: clip after the
     * menu measurement 3 frames, without the measurement 4/4 long). Outside REC the slot does not shrink (shrink_slot only during REC)
     * => size = max_frame_size, restoring the status is enough. */
    if (slots[0].status == SLOT_FULL) { slots[0].status = SLOT_FREE; mlvl_vs[6]++; }

    /* fixme: may not succeed from the first try (allow some retries) */
    //ASSERT(measured_compression_ratio);
}


static int setup_buffers();

static EXCLUDES(settings_sem)
void refresh_raw_settings(int force)
{

    /* if (!lv) return; */
    
    if (!RAW_IS_IDLE) return; 

    take_semaphore(settings_sem, 0);

    /* if we got the semaphore before raw_rec_task started, all fine */
    /* if we got it afterwards, RAW_IS_IDLE is no longer true => stop */
    /* raw_rec_task is unable to change the state while we have the semaphore */

    if (!RAW_IS_IDLE) goto end;

    /* autodetect the resolution (update 4 times per second) */
    static int aux = INT_MIN;
    static int aux2 = INT_MIN;
    if (force || should_run_polling_action(250, &aux))
    {
        if (raw_update_params())
        {
            update_resolution_params();
            setup_buffers();
            setup_bit_depth_digital_gain(0);

            /* update compression ratio once every 2 seconds - only while the ML menu is shown (where the ratio is displayed).
             * 5D3 1x3: in LiveView this test frame (shoot_task ~2 ms + compress_task prio 0x0F ~1.7 ms)
             * delayed Canon's Evf end-of-frame (STOP) by ~1 ms every 2 s => pyramid ch 0x13/0x14 cut short => preview hang. */
            if (OUTPUT_COMPRESSION && compress_mq && gui_menu_shown() && should_run_polling_action(2000, &aux2))
            {
        measure_compression_ratio(); 
            }
        }
    }

end:
    give_semaphore(settings_sem);
}

static int calc_crop_factor()
{
    int sensor_res_x = raw_capture_info.sensor_res_x;
    int camera_crop  = raw_capture_info.sensor_crop;
    int sampling_x   = raw_capture_info.binning_x + raw_capture_info.skipping_x;

    if (res_x == 0) return 0;
    return camera_crop * (sensor_res_x / sampling_x) / res_x;
}

static MENU_UPDATE_FUNC(raw_main_update)
{
    // reset_movie_cropmarks if raw_rec is disabled
    refresh_cropmarks();
    
    if (!raw_video_enabled) return;
    
    refresh_raw_settings(0);

    if (!RAW_IS_IDLE)
    {
        MENU_SET_VALUE(RAW_IS_RECORDING ? "Recording..." : RAW_IS_PREPARING ? "Starting..." : RAW_IS_FINISHING ? "Stopping..." : "err");
        MENU_SET_ICON(MNI_RECORD, 0);
    }
    else
    {
        int vw, vh; const int cm = menu_res(&vw, &vh);   /* recording size of the selected Crop mood */
        MENU_SET_VALUE("ON, %dx%d", vw, vh);
        int crop_factor = cm ? 0 : calc_crop_factor();   /* the live readout would give the factor of a different mode */
/* exclude eosm. Too many inconsistencies due to crop_rec preset */
        if (crop_factor && !cam_eos_m) MENU_SET_RINFO("%s%d.%02dx", FMT_FIXEDPOINT2( crop_factor ));
    }

    write_speed_update(entry, info);
}

static MENU_UPDATE_FUNC(aspect_ratio_update_info)
{
    if (squeeze_factor == 1.0f)
    {
        char* ratio = guess_aspect_ratio(res_x, res_y);
        MENU_SET_HELP("%dx%d (%s).", res_x, res_y, ratio);

        if (!streq(ratio, info->value))
        {
            /* aspect ratio different from requested value? */
            MENU_SET_RINFO("%s", ratio);
        }
    }
    else
    {
        int num = aspect_ratio_presets_num[aspect_ratio_index];
        int den = aspect_ratio_presets_den[aspect_ratio_index];
        int sq100 = (int)roundf(squeeze_factor*100);
        int res_y_corrected = calc_res_y(res_x, max_res_y*squeeze_factor, num, den, 1.0f);
        MENU_SET_HELP("%dx%d. Stretch by %s%d.%02dx to get %dx%d (%s) in post.", res_x, res_y, FMT_FIXEDPOINT2(sq100), res_x, res_y_corrected, aspect_ratio_choices[aspect_ratio_index]);
    }
}

static MENU_UPDATE_FUNC(resolution_update)
{
    if (!raw_video_enabled || !lv)
    {
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Enable RAW video first.");
        MENU_SET_VALUE("N/A");
        return;
    }
    
    refresh_raw_settings(1);

    int vw, vh; const int cm = menu_res(&vw, &vh);   /* recording size of the selected Crop mood */
    MENU_SET_VALUE("%dx%d", vw, vh);
    if (cm) { MENU_SET_HELP("%dx%d, recording size of the selected Crop mood.", vw, vh); write_speed_update(entry, info); return; }   /* max_res_x / ratio from the live readout = a different mode */
    int crop_factor = calc_crop_factor();
/* exclude eosm. Too many inconsistencies due to crop_rec preset */
    if (crop_factor && !cam_eos_m) MENU_SET_RINFO("%s%d.%02dx", FMT_FIXEDPOINT2( crop_factor ));

    int selected_x = resolution_presets_x[resolution_index_x] + res_x_fine;

    if (selected_x > max_res_x)
    {
        MENU_SET_HELP("%d is not possible in current video mode (max %d).", selected_x, max_res_x);
    }
    else
    {
        aspect_ratio_update_info(entry, info);
    }

    write_speed_update(entry, info);
    
    if (!get_menu_edit_mode())
    {
        int len = strlen(info->help);
        if (len < 20)
        {
            snprintf(info->help + len, MENU_MAX_HELP_LEN - len,
                " Fine-tune with LEFT/RIGHT or top scrollwheel."
            );
        }
    }
}

static MENU_SELECT_FUNC(resolution_change_fine_value)
{
    if (!raw_video_enabled || !lv)
    {
        return;
    }
    
    if (get_menu_edit_mode()) {
        /* pickbox: select a preset */
        resolution_index_x = COERCE(resolution_index_x + delta, 0, COUNT(resolution_presets_x) - 1);
        res_x_fine = 0;
        return;
    }
    
    /* fine-tune resolution in small increments */
    int cur_res = ((resolution_presets_x[resolution_index_x] + res_x_fine) + 15) & ~15;
    cur_res = COERCE(cur_res + delta * 16, resolution_presets_x[0], max_res_x); 

    /* select the closest preset */
    int max_delta = INT_MAX;
    for (int i = 0; i < COUNT(resolution_presets_x); i++)
    {
        int preset_res = resolution_presets_x[i];
        int delta = MAX(cur_res * 1024 / preset_res, preset_res * 1024 / cur_res);
        if (delta < max_delta)
        {
            resolution_index_x = i;
            max_delta = delta;
        }
    }
    res_x_fine = cur_res - resolution_presets_x[resolution_index_x];
}

static MENU_UPDATE_FUNC(aspect_ratio_update)
{
    if (!raw_video_enabled || !lv)
    {
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Enable RAW video first.");
        MENU_SET_VALUE("N/A");
        return;
    }
    
    refresh_raw_settings(0);

    {   int vw, vh; const int cm = menu_res(&vw, &vh); const char * a = crop_mood_ar(aspect_ratio_index);   /* Crop mood writes e.g. 1:2 = max height => show the real ratio */
        if (cm || a) { if (a) MENU_SET_VALUE("%s", a); MENU_SET_HELP("%dx%d, recording size of the selected Crop mood.", vw, vh); write_speed_update(entry, info); return; } }   /* no "Could not get" from the live readout of a different mode */
    int num = aspect_ratio_presets_num[aspect_ratio_index];
    int den = aspect_ratio_presets_den[aspect_ratio_index];
    int selected_y = calc_res_y(res_x, max_res_y, num, den, squeeze_factor);

    if (selected_y > max_res_y + 2)
    {
        char* ratio = guess_aspect_ratio(res_x, res_y * squeeze_factor);
        MENU_SET_VALUE(ratio);
        MENU_SET_HELP("Could not get %s. Max vertical resolution: %d.", aspect_ratio_choices[aspect_ratio_index], res_y);
    }
    else
    {
        aspect_ratio_update_info(entry, info);
    }
    write_speed_update(entry, info);
}

static MENU_UPDATE_FUNC(output_format_update)
{
    refresh_raw_settings(0);

    switch (output_format)
    {
        case OUTPUT_14BIT_NATIVE:
            break;
        case OUTPUT_12BIT_UNCOMPRESSED:
            MENU_SET_RINFO("85%%");
            break;
        case OUTPUT_10BIT_UNCOMPRESSED:
            MENU_SET_RINFO("70%%");
            break;
        default:
            MENU_SET_RINFO("~%d%%", get_estimated_compression_ratio());
            break;
    }

    if (output_format > OUTPUT_14BIT_LOSSLESS || (output_format == OUTPUT_14BIT_LOSSLESS && BPP_D != 14))   /* + Crop mood 3x3 Bit depth */
    {
        MENU_SET_VALUE("%d-bit lossless", BPP_D);

        if (!raw_digital_gain_ok())
        {
            if (bitdepth && crop_preset_index)
                MENU_SET_WARNING(MENU_WARN_INFO, "Crop mood Bit depth (analog, %s) is used instead - 14-bit container.", OUTPUT_8BIT ? "8-bit" : OUTPUT_9BIT ? "9-bit" : OUTPUT_10BIT ? "10-bit" : "12-bit");
            else if (video_mode_resolution == 1)   /* Canon 720p HFR presets: no digital gain above 728 rows (see raw_digital_gain_ok) */
                MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "45-59.94 fps (Canon 720p presets) record 14-bit lossless.");
            else
                MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Lossless 8...12-bit not working in video modes with increased resolution.");
        }
    }
}

static int pre_record_calc_max_frames(int slot_count)
{
    /* reserve at least 10 frames for buffering 
     * but no more than half of available RAM */
    int max_frames = MAX(slot_count / 2, slot_count - 10);

    /* if resolution is very high, reserve more, to avoid running out of steam */
    /* heuristic: reserve enough to get 500 frames with 90% of the measured write speed */
    /* but not more than half of available memory */
    int assumed_write_speed = measured_write_speed  * 1024 / 100 * 1024 * 9 / 10;
    while (max_frames > slot_count / 2 &&
        predict_frames(assumed_write_speed, slot_count - max_frames) < 500)
    {
        max_frames--;
    }

    /* if we only have to save the pre-recorded frames,
     * we can simply use the entire buffer for pre-recording
     * (one frame is required for capturing)
     */
    if (rec_trigger == REC_TRIGGER_HALFSHUTTER_PRE_ONLY)
    {
        max_frames = slot_count - 1;
    }

    ASSERT(max_frames > 0);
    return max_frames;
}

static int pre_record_calc_num_frames(int slot_count, int max_frames)
{
    int requested_seconds = pre_record;
    int requested_frames = (requested_seconds * fps_get_current_x1000() + 500) / 1000;
    return COERCE(requested_frames, 1, max_frames);
}

static MENU_UPDATE_FUNC(pre_recording_update)
{
    MENU_SET_VALUE(
        pre_record ? "%d second%s" : "OFF",
        pre_record, pre_record == 1 ? "" : "s"
    );

    if (rec_trigger == REC_TRIGGER_HALFSHUTTER_PRE_ONLY && !pre_record)
    {
        MENU_SET_VALUE("1 frame");
        MENU_SET_ENABLED(1);
        MENU_SET_WARNING(MENU_WARN_INFO, "Half-shutter trigger uses pre-recording internally.");
    }

    int slot_count = valid_slot_count;
    if (slot_count)
    {
        int max_frames = pre_record_calc_max_frames(slot_count);
        int pre_frames = pre_record_calc_num_frames(slot_count, max_frames);
        if (pre_frames == max_frames)
        {
            int fps = fps_get_current_x1000();
            int total_sec = (slot_count * 1000 * 10 + fps/2) / fps;
            int pre_sec   = (pre_frames * 1000 * 10 + fps/2) / fps;
            MENU_SET_RINFO("max %d.%d", pre_sec/10, pre_sec%10);
            MENU_SET_WARNING(
                MENU_WARN_INFO,
                "Using %d.%ds (%d frames) out of %d.%ds (%d frames) for pre-recording.",
                pre_sec/10, pre_sec%10, pre_frames,
                total_sec/10, total_sec%10, slot_count
            );
        }
    }
}

static MENU_UPDATE_FUNC(framed_preview_engine_update)
{
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__ENGINE, framed_preview_engine);
}

static MENU_UPDATE_FUNC(framed_preview_idle_style_update)
{
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__IDLE_STYLE, framed_preview_idle_style);
}

static MENU_UPDATE_FUNC(framed_preview_idle_resolution_update)
{
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__IDLE_RESOLUTION, framed_preview_idle_resolution);
}

static MENU_UPDATE_FUNC(framed_preview_recording_style_update)
{
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__RECORDING_STYLE, framed_preview_recording_style);
}

static MENU_UPDATE_FUNC(framed_preview_recording_resolution_update)
{
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__RECORDING_RESOLUTION, framed_preview_recording_resolution);
}

static MENU_UPDATE_FUNC(framed_preview_timing_update)
{
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__TIMING, framed_preview_timing);
}

static MENU_UPDATE_FUNC(framed_preview_statistics_update)
{
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__STATISTICS, framed_preview_statistics);
}

static MENU_UPDATE_FUNC(h264_proxy_update)
{
    if (h264_proxy_menu)
    {
        if (lv_dispsize == 5)
        {
            MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Not compatible with x5 zoom.");
        }

        /* fixme: duplicate code */
        int default_width  = 2080;
        int default_height = video_mode_fps <= 30 ? 2080 : 692;

        if (raw_info.width > default_width)
        {
            MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Not working in video modes with broken preview.");
        }

        if (raw_info.height > default_height)
        {
            MENU_SET_WARNING(MENU_WARN_ADVICE, "Framing in H.264 is not accurate in modes with higher vertical resolution.");
        }

        if (get_shooting_card()->drive_letter[0] == 'A')
        {
            MENU_SET_WARNING(MENU_WARN_ADVICE, "For best performance, record H.264 on SD. RAW is always saved on CF.");
        }
    }
}

static inline int use_h264_proxy()
{
    if (!h264_proxy_menu)
    {
        return 0;
    }

    if (lv_dispsize == 5)
    {
        return 0;
    }

    int default_width  = 2080;
    if (raw_info.width > default_width)
    {
        return 0;
    }

    /* no known contraindications */
    return 1;
}

static void * alloc_fullsize_buffer(struct memSuite * mem_suite, int fullres_buf_size)
{
    void * best_buffer = 0;
    int min_wasted_space = INT_MAX;

    if(mem_suite)
    {
        /* use all chunks larger than max_frame_size for recording */
        struct memChunk * chunk = GetFirstChunkFromSuite(mem_suite);
        while(chunk)
        {
            int size = GetSizeOfMemoryChunk(chunk);
            intptr_t ptr = (intptr_t) GetMemoryAddressOfMemoryChunk(chunk);

            /* pick the buffer with the least amount of wasted space */
            if (size >= fullres_buf_size)
            {
                int wasted = (size - fullres_buf_size - 64) % max_frame_size;
                if (wasted < min_wasted_space)
                {
                    /* found a better one */ 
                    best_buffer = (void *) ptr;
                    min_wasted_space = wasted;
                }
            }

            /* next chunk */
            chunk = GetNextMemoryChunk(mem_suite, chunk);
        }
    }

    if (best_buffer)
    {
        printf("Using double-buffering (frame size %s", format_memory_size(max_frame_size));
        printf(", wasted %s).\n", format_memory_size(min_wasted_space));
    }

    return best_buffer;
}

static REQUIRES(settings_sem)
void set_group_end(int first, void * end)
{
    for (int i = first; i < total_slot_count; i++) slots[i].group_end = end;
}

static REQUIRES(settings_sem)
void add_reserved_slots(void * ptr, int n)
{
    /* each group has some additional (empty) slots,
     * to be used when frames are compressed
     * (we don't know the compressed size in advance,
     * so we'll resize them on the fly) */
    for (int i = 0; i < n && total_slot_count < COUNT(slots); i++)
    {
        slots[total_slot_count].ptr = ptr;
        slots[total_slot_count].size = 0;
        slots[total_slot_count].status = SLOT_RESERVED;
        total_slot_count++;
    }
}

static REQUIRES(settings_sem)
int add_mem_suite(struct memSuite * mem_suite, int chunk_index, int max_frame_size, int fullres_buf_size)
{
    if(mem_suite)
    {
        /* use all chunks larger than max_frame_size for recording */
        struct memChunk * chunk = GetFirstChunkFromSuite(mem_suite);
        while(chunk)
        {
            int size = GetSizeOfMemoryChunk(chunk);
            intptr_t ptr = (intptr_t) GetMemoryAddressOfMemoryChunk(chunk);
            {   const uint32_t k = mlvl_bst[7]++;   /* BUF1 passive: chunk size KiB (first 16, 2 per word) */
                if (k < 16u) mlvl_bst[8 + k / 2u] |= ((uint32_t)(size >> 10) & 0xFFFFu) << (16u * (k & 1u)); }

            /* already used for a full-size buffer? */
            if ((void*)ptr == fullsize_buffers[0])
            {
                ptr += fullres_buf_size;
                size -= fullres_buf_size;
                printf("%x: %s after full-res buffer.\n", ptr, format_memory_size(size));
            }

            /* align pointer at 64 bytes */
            intptr_t ptr_raw = ptr;
            ptr   = (ptr + 63) & ~63;
            size -= (ptr - ptr_raw);

            /* fit as many frames as we can */
            int group_size = 0;
            int group_first = total_slot_count;
            while (size >= max_frame_size && total_slot_count < COUNT(slots))
            {
                slots[total_slot_count].ptr = (void*) ptr;
                slots[total_slot_count].status = SLOT_FREE;
                        slots[total_slot_count].size = max_frame_size;

                /* fixme: duplicate code (shrink_slot, frame_size_uncompressed etc) */
                slots[total_slot_count].payload_size = 
                    (OUTPUT_COMPRESSION) ? max_frame_size - VIDF_HDR_SIZE - 4
                                         : frame_size_uncompressed ;
                int checked_size = (slots[total_slot_count].payload_size + VIDF_HDR_SIZE + 4 + 511) & ~511;
                ASSERT(checked_size == slots[total_slot_count].size);

                ptr += max_frame_size;
                size -= max_frame_size;
                group_size += max_frame_size;
                total_slot_count++;
                valid_slot_count++;
                //printf("slot #%d: %x\n", total_slot_count, ptr);

                /* split the group at 32M-512K */
                /* (after this number, write speed decreases) */
                /* (CFDMA can write up to FFFF sectors at once) */
                /* (FFFE just in case) */
                if (!buf1_act && group_size + max_frame_size > BUF1_WMAX)   /* BUF1: group = whole chunk, the writer enforces the write limit */
                {
                    /* insert a small gap to split the group here */
                    add_reserved_slots((void*)ptr, group_size / max_frame_size);
                    set_group_end(group_first, (void*)ptr);
                    group_first = total_slot_count;
                    ptr += 64;
                    size -= 64;
                    group_size = 0;
                }
            }

            /* BUF1: chunk tail (< slot, rounded to 512 B) = 1st reserved slot of the group, further reserved ones with zero size after it
             * (ptr + size chain as after free_slot) => shrink_slot appends it to the compression savings; +1 reserved for an extra frame */
            const int tail = (buf1_act && group_size > 0 && size > 0 && size < max_frame_size) ? (size & ~511) : 0;
            const int r0 = total_slot_count;
            add_reserved_slots((void*)ptr, group_size / max_frame_size + (tail ? 1 : 0));
            if (tail && r0 < total_slot_count)
            {
                slots[r0].size = tail;
                for (int k = r0 + 1; k < total_slot_count; k++) slots[k].ptr = (void*)(ptr + tail);
            }
            set_group_end(group_first, (void*)(ptr + tail));
            mlvl_bst[5] += (uint32_t)tail >> 10;
            if (size > tail) mlvl_bst[6] += (uint32_t)(size - tail) >> 10;   /* unused: tail without BUF1, chunk smaller than a slot */

            /* next chunk */
            chunk = GetNextMemoryChunk(mem_suite, chunk);
        }
    }
    
    return chunk_index;
}

/* slots from both suites (originally part of setup_buffers); BUF1: layout per `want` + passive build statistics. 1 = at least 2 slots. */
static REQUIRES(settings_sem)
int setup_slots(int fullres_buf_size, int want)
{
    total_slot_count = 0;
    valid_slot_count = 0;
    buf1_act = want;
    for (int k = 3; k < 16; k++) mlvl_bst[k] = 0;
    buf1_cfg(); mlvl_bst[0] = (uint32_t)want; mlvl_bst[24] = (uint32_t)max_frame_size;

    int chunk_index = 0;
    chunk_index = add_mem_suite(shoot_mem_suite, chunk_index, max_frame_size, fullres_buf_size);
    printf("%d slots from shoot_malloc.\n", valid_slot_count);
    chunk_index = add_mem_suite(srm_mem_suite, chunk_index, max_frame_size, fullres_buf_size);

    if (0)
    {
        /* keeping SRM allocated will block the half-shutter
         * and may show BUSY on the screen. */
        /* assuming no other task will allocate during recording,
         * this intentional use-after-free should be fine */
        srm_free_suite(srm_mem_suite);
        srm_mem_suite = 0;
    }

    printf("Allocated %d slots%s.\n", valid_slot_count, want ? " (BUF1)" : "");
    mlvl_bst[3] = (uint32_t)valid_slot_count;
    for (int i = 0; i < total_slot_count; i++) if (slots[i].status == SLOT_FREE) mlvl_bst[4] += (uint32_t)slots[i].size >> 10;

    /* we need at least 2 slots */
    if (valid_slot_count < 2)
    {
        return 0;
    }

    /* note: rec_trigger is implemented via pre_recording
     * even if pre_record is turned off, we still reuse its state machine
     * for the rec_trigger feature - with an empty pre-recording buffer
     */
    if (pre_record || rec_trigger)
    {
        /* how much should we pre-record? */
        int max_frames = pre_record_calc_max_frames(valid_slot_count);
        pre_record_num_frames = pre_record_calc_num_frames(valid_slot_count, max_frames);
        printf("Pre-rec: %d frames (max %d)\n", pre_record_num_frames, max_frames);
    }
    return 1;
}

static REQUIRES(settings_sem)
void free_buffers()
{
    mlvl_e80[2] = (uint32_t)get_ms_clock() | 1u;   /* ERR80: cas (pasivne) */
    /* invalidate current buffers */
    configured_max_frame_size = 0;
    configured_fullres_buf_size = 0;
    configured_pre_recording_settings = 0;
    total_slot_count = 0;
    valid_slot_count = 0;

    /* this buffer is allocated from one of the suites -> nothing to do */
    fullsize_buffers[0] = 0;
    mlvl_fs0 = 0; mlvl_fs0_sz = 0; mlvl_fs0_gen++;   /* export for lvfix */

    /* fullsize_buffers[1] = Canon's RAW buffer
     * (mlv_lite neither owns nor frees it); raw.c may reallocate it on a mode change / in og1_tick BEFORE we get here => a mismatch is
     * harmless => counter only (an ASSERT here, on switching 5.8K -> 5.7K after REC, was followed by a card LED hang at power-off). */
    if (fullsize_buffers[1] && raw_info.buffer && fullsize_buffers[1] != UNCACHEABLE(raw_info.buffer)) mlvl_fb1x++;
    fullsize_buffers[1] = 0;

    if (shoot_mem_suite)
    {
        shoot_free_suite(shoot_mem_suite);
        shoot_mem_suite = 0;
    }
    if (srm_mem_suite)
    {
        srm1_rec(4);
        srm_free_suite(srm_mem_suite);
        srm_mem_suite = 0;
    }
    mlvl_mem[10] = 0;
    mlvl_e80[3] = (uint32_t)get_ms_clock() | 1u;
}

static REQUIRES(settings_sem)
void realloc_buffers()
{
    /* reallocate all memory from Canon */
    mlvl_e80[0] = (uint32_t)get_ms_clock() | 1u;   /* ERR80: cas (pasivne) */
    info_led_on();
    free_buffers();

    /* allocate the entire memory, but only use large chunks */
    /* yes, this may be a bit wasteful, but at least it works */
    /* note: full memory allocation is very slow (1-2 seconds) */
    shoot_mem_suite = shoot_malloc_suite(0);
    srm_mem_suite = use_srm_memory ? srm_malloc_suite(0) : 0;
    info_led_off();
    mlvl_mem[0]++; if (!shoot_mem_suite && !srm_mem_suite) mlvl_mem[1]++; mlvl_mem[10] = (shoot_mem_suite ? 1u : 0u) | (srm_mem_suite ? 2u : 0u);
    srm1_rec(1);
    mlvl_e80[16] = shoot_mem_suite ? (uint32_t)shoot_mem_suite->size >> 20 : 0; mlvl_e80[17] = srm_mem_suite ? (uint32_t)srm_mem_suite->num_chunks : 0;
    mlvl_e80[1] = (uint32_t)get_ms_clock() | 1u;

    printf("Shoot memory: %s\n", shoot_mem_suite ? format_memory_size(shoot_mem_suite->size) : "N/A");
    printf("SRM memory: %s\n", srm_mem_suite ? format_memory_size(srm_mem_suite->size) : "N/A");
}

/* lvfix RD ANAM (5.7K 1.53 preview from RAM) reads RAW rows past the frame end (lvfix_og_rdspan) => the reserve after the frame must be
 * packed 14-bit black 2047 (8 px = 14 B), not 0: 0 is below black and the develop drew the bottom LCD rows pink / grey during REC. */
static void og_tail_black(uint8_t *p, int n)   /* p = RAW row start (pitch % 14 == 0) */
{
    static const uint8_t pat[14] = { 0xFC, 0x1F, 0xF1, 0x7F, 0xC7, 0xFF, 0x1F, 0xFF, 0x7F, 0xFC, 0xFF, 0xF1, 0xFF, 0xC7 };
    static uint8_t blk[1400]; static int ok = 0;
    if (!ok) { for (int o = 0; o < (int)sizeof(blk); o += 14) memcpy(blk + o, pat, 14); ok = 1; }
    for (int o = 0; o < n; o += (int)sizeof(blk)) memcpy(p + o, blk, n - o < (int)sizeof(blk) ? n - o : (int)sizeof(blk));
}

/* internal memory management - allocate frame slots and fullsize raw buffers
 * from memory suites already allocated from Canon with realloc_buffers
 * this routine is fast and will get called every time we refresh the raw parameters */
static REQUIRES(settings_sem)
int setup_buffers()
{
    /* allocate memory for double buffering */
    /* (we need a single large contiguous chunk) */

    /* the EDMAC on old models might copy a little more,
     * depending on how the EDMAC size was interpreted back then
     * todo: double-check (for now, allocate a bit more, just in case)
     */
    /* 1x1 Crop mood: always 14 bit - lvfix slurps RAW into fullsize_buffers[0] outside REC (PACK32 14 b); with 12/10 b it would be shorter
     * (3424 x 1898 x 12/8 = 9 748 128 < 11 372 816) => lvfix would disable that slurp => the 3.3K preview tear comes back. During REC only a part is used (pitch x height). */
    int fullres_buf_size = raw_info.width * (raw_info.height + 2) * (crop_cm_norec ? 14 : BPP)/8;
    /* lvfix 5.7K 1.53 preview from RAM during REC: RD reads up to lvfix_og_rdspan() B from the start of the RAW buffer (past the end of the frame) => fullres buffer that much longer,
     * reserve after the frame zeroed (below) - otherwise RD reads the start of the slot lying after the buffer (white noise at the bottom, every other frame, measured). 0 = unchanged. */
    const int og_span = (int)lvfix_og_rdspan();
    if (og_span > fullres_buf_size) fullres_buf_size = (og_span + 63) & ~63;

    int pre_recording_settings = pre_record | (rec_trigger << 8);
    const int want = OUTPUT_COMPRESSION ? 1 : 0;   /* BUF1 only with compressed output */

    /* SL1 (LR14): only the slot size changed (the 14-bit margin follows ISO, slot_margin14). If the full rebuild below would pick the same
     * full-size buffer (alloc_fullsize_buffer only chooses a chunk, it allocates nothing), rebuild the slots only, as BUF1 does: the same
     * layout, but the full-size buffer, its export to lvfix (mlvl_fs0_gen: 2.46 double buffer D2, RAW2) and its black tail stay untouched. */
    if (configured_max_frame_size && configured_max_frame_size != max_frame_size &&
        configured_fullres_buf_size == fullres_buf_size && configured_pre_recording_settings == pre_recording_settings &&
        fullsize_buffers[0] && fullsize_buffers[0] != fullsize_buffers[1])
    {
        void * nb = alloc_fullsize_buffer(shoot_mem_suite, fullres_buf_size);
        if (!nb) nb = alloc_fullsize_buffer(srm_mem_suite, fullres_buf_size);
        if (nb == fullsize_buffers[0])
        {
            if (!setup_slots(fullres_buf_size, want))
            {
                configured_max_frame_size = 0;   /* the next call rebuilds everything */
                return 0;
            }
            mlvl_slr[0]++; mlvl_slr[2] = (uint32_t)max_frame_size;
            configured_buf1 = want;
            configured_max_frame_size = max_frame_size;
            return 1;
        }
        mlvl_slr[1]++;   /* another full-size buffer would fit better => full rebuild (as on a mode change) */
    }

    if (configured_max_frame_size == max_frame_size &&
        configured_fullres_buf_size == fullres_buf_size &&
        configured_pre_recording_settings == pre_recording_settings)
    {
        /* current configuration still valid, nothing to do */
        if (configured_buf1 == want) return 2;

        /* BUF1: only the slot layout differs (output with / without compression) => fullres buffers unchanged, slots rebuilt (only when idle / PREPARING, nobody uses the slots) */
        if (!setup_slots(fullres_buf_size, want))
        {
            configured_max_frame_size = 0;   /* the next call rebuilds everything */
            return 0;
        }
        configured_buf1 = want;
        return 1;
    }

    if (!shoot_mem_suite && !srm_mem_suite)
    {
        printf("No memory suites.\n");
        return 0;
    }

    printf("Setting up buffers (frame size %s, ", format_memory_size(max_frame_size));
    printf("fullres size %s)\n", format_memory_size(fullres_buf_size));

    /* discard old full-size buffers */
    fullsize_buffers[0] = fullsize_buffers[1] = 0;
    mlvl_fs0 = 0; mlvl_fs0_sz = 0; mlvl_fs0_gen++;   /* export for lvfix */

    if (fullres_buf_size > 20 * 1024 * 1024 - 1024 && !OUTPUT_COMPRESSION)
    {
        /* large buffers? assume single-buffering is safe for uncompressed output */
        printf("Using single buffering (check with Show EDMAC).\n");
        fullsize_buffers[0] = UNCACHEABLE(raw_info.buffer);
    }

    /* allocate a full-size buffer, if we haven't one already */
    if (!fullsize_buffers[0])
    {
        printf("Trying double buffering (shoot, full size %s)...\n", format_memory_size(fullres_buf_size));
        fullsize_buffers[0] = alloc_fullsize_buffer(shoot_mem_suite, fullres_buf_size);
    }
    if (!fullsize_buffers[0])
    {
        printf("Trying double buffering (SRM)...\n");
        fullsize_buffers[0] = alloc_fullsize_buffer(srm_mem_suite, fullres_buf_size);
    }
    if (!fullsize_buffers[0])
    {
        /* still unsuccessful? */
        printf("Falling back to single buffering (check with Show EDMAC).\n");
        fullsize_buffers[0] = UNCACHEABLE(raw_info.buffer);
    }

    /* reuse Canon's buffer */
    fullsize_buffers[1] = UNCACHEABLE(raw_info.buffer);

    /* anything wrong? */
    if(fullsize_buffers[0] == 0 || fullsize_buffers[1] == 0)
    {
        /* buffers will be freed by caller in the cleanup section */
        printf("Could not allocate full-size buffers.\n");
        return 0;
    }
    if (fullsize_buffers[0] != fullsize_buffers[1]) { mlvl_fs0 = (uint32_t)fullsize_buffers[0]; mlvl_fs0_sz = (uint32_t)fullres_buf_size; mlvl_fs0_gen++; }   /* export for lvfix: only a real 2nd buffer */
    {   const int fs_raw = raw_info.height * raw_info.pitch;   /* the slurp writes only the frame (pitch x height); fill the reserve after it once (nobody writes there) */
        if (og_span > fs_raw && fullres_buf_size > fs_raw && fullsize_buffers[0] != fullsize_buffers[1])
        {
            og_tail_black(UNCACHEABLE((uint8_t *)fullsize_buffers[0] + fs_raw), fullres_buf_size - fs_raw);
            printf("%x: OG tail %s black.\n", (uint32_t)fullsize_buffers[0] + fs_raw, format_memory_size(fullres_buf_size - fs_raw));
        } }

    /* allocate frame slots from the two memory suites */
    if (!setup_slots(fullres_buf_size, want))   /* BUF1: original code moved to setup_slots (order unchanged) */
    {
        return 0;
    }

    configured_buf1 = want;
    configured_max_frame_size = max_frame_size; mlvl_slr[2] = (uint32_t)max_frame_size;   /* SL1 telemetry */
    configured_fullres_buf_size = fullres_buf_size;
    configured_pre_recording_settings = pre_recording_settings;
    return 1;
}

#define BUFFER_DISPLAY_X 30
#define BUFFER_DISPLAY_Y 50

static void show_buffer_status()
{
    if (!liveview_display_idle()) return;
    
    if (show_graph == 1)
    {
        int y = BUFFER_DISPLAY_Y + 50;
        uint32_t chunk_start = (uint32_t) slots[0].ptr;

        for (int i = 0; i < total_slot_count; i++)
        {
            if (i > 0 && slots[i].ptr != slots[i-1].ptr + slots[i-1].size)
            {
                /* new chunk */
                chunk_start = (uint32_t) slots[i].ptr;
                y += 10;
                if (y > 400) return;
            }

            int color = slots[i].status == SLOT_FREE      ? COLOR_GRAY(10) :
                        slots[i].is_meta                  ? COLOR_BLUE :
                        slots[i].status == SLOT_WRITING   ? COLOR_GREEN1 :
                        slots[i].status == SLOT_FULL      ? COLOR_LIGHT_BLUE :
                        slots[i].status == SLOT_RESERVED  ? COLOR_GRAY(50) :
                        slots[i].status == SLOT_LOCKED    ? COLOR_YELLOW :
                                                            COLOR_RED ;

            uint32_t x1 = (uint32_t) slots[i].ptr - chunk_start;
            uint32_t x2 = x1 + slots[i].size;
            x1 = 650 * (x1/1024) / (32*1024) + BUFFER_DISPLAY_X;
            x2 = 650 * (x2/1024) / (32*1024) + BUFFER_DISPLAY_X;
            x1 = COERCE(x1, 0, 720);
            x2 = COERCE(x2, 0, 720);

            for (uint32_t x = x1; x < x2; x++)
            {
                draw_line(x, y, x, y+7, color);
            }
            draw_line(x1, y, x1, y+7, COLOR_BLACK);
            draw_line(x2, y, x2, y+7, COLOR_BLACK);
        }
    }
    else
    {
        int free = count_free_slots();
        int x = frame_count % 720;
        int ymin = 120;
        int ymax = 400;
        int y = ymin + free * (ymax - ymin) / valid_slot_count;
        fill_circle(x, y, 3, COLOR_BLACK);
        static int prev_x = 0;
        static int prev_y = 0;
        if (prev_x && prev_y && prev_x < x)
        {
            draw_line(prev_x, prev_y, x, y, COLOR_BLACK);
        }
        prev_x = x;
        prev_y = y;
        bmp_draw_rect(COLOR_BLACK, 0, ymin, 720, ymax-ymin);

        /* absolute estimation of number of frames, with current write speed */
        int xp = predict_frames(
            measured_write_speed * 1024 / 100 * 1024,
            valid_slot_count
        ) % 720;
        draw_line(xp, ymax, xp, ymin, COLOR_RED);

        /* relative estimation, from now on*/
        int xr = predict_frames(
            measured_write_speed * 1024 / 100 * 1024,
            free
        ) % 720;

        draw_line(x, y, x+xr, ymin, COLOR_YELLOW);
    }
}

static REQUIRES(LiveViewTask)
void panning_update()
{
    if (!FRAMING_PANNING) return;

    int sx = raw_info.active_area.x1 + (max_res_x - res_x) / 2;
    int sy = raw_info.active_area.y1 + (max_res_y - res_y) / 2;

    frame_offset_x = COERCE(
        frame_offset_x + frame_offset_delta_x, 
        raw_info.active_area.x1 - sx,
        raw_info.active_area.x1 + max_res_x - res_x - sx
    );
    
    frame_offset_y = COERCE(
        frame_offset_y + frame_offset_delta_y, 
        raw_info.active_area.y1 - sy,
        raw_info.active_area.y1 + max_res_y - res_y - sy
    );

    update_cropping_offsets();
}

static REQUIRES(ShootTask) EXCLUDES(settings_sem)
void raw_video_enable()
{
    take_semaphore(settings_sem, 0);

    /* toggle the lv_save_raw flag from raw.c */
    raw_lv_request();
    
    msleep(50);

    give_semaphore(settings_sem);
}

static REQUIRES(ShootTask) EXCLUDES(settings_sem)
void raw_video_disable()
{
    take_semaphore(settings_sem, 0);
    restore_bit_depth();
    raw_lv_release();
    give_semaphore(settings_sem);
}

static REQUIRES(ShootTask)
void raw_lv_request_update()
{
    static int raw_lv_requested = 0;

    if (raw_video_enabled && lv && is_movie_mode())
    {
        if (!raw_lv_requested)
        {
            raw_video_enable();
            raw_lv_requested = 1;
        }
    }
    else if (RAW_IS_IDLE)
    {
        if (raw_lv_requested)
        {
            raw_video_disable();
            raw_lv_requested = 0;
        }
    }
}

/* returns color */
static int update_status(char * buffer, int buffer_size)
{
    /* Calculate the stats */
    int fps = fps_get_current_x1000();  /* FPS x1000 */
    int p = pre_recorded_frames();      /* pre-recorded frames */
    int r = (frame_count - 1 - p);      /* recorded frames */
    int t = (r * 1000) / fps;           /* recorded time - truncated */

    /* estimate how many number of frames we can record from now on */
    int predicted_frames_left = predict_frames(
        measured_write_speed * 1024 / 105 * 1024,
        count_free_slots()
    );

    /* estimate time left */
    int time_left = predicted_frames_left * 1000 / fps;

    /* string length */
    int len = 0;

    if (!buffer_full) 
    {
        /* time display while recording */
        len = snprintf(buffer, buffer_size, "%02d:%02d", t/60, t%60);

        /* special display for pre-recording */
        if (raw_recording_state == RAW_PRE_RECORDING)
        {
            /* display as recorded + pre-recorded (optionally with frames) */
            /* sequence at 7.4 fps: 0.0, 0.1 ... 0.7, 1.0, 1.1 ... 1.6, 2.0, 2.1 ... 2.7, 3.0 ... */
            /* (full seconds considered at 0, 8, 15, 23, 30, 37, 45, 52, 60, 67, 74...) */
            int P = (p * 1000) / fps;
            int R = (r * 1000) / fps;
            int rm = R / 60;
            int rs = R % 60;
            int rf = r - ((rs + rm * 60) * fps + 999) / 1000;
            int ps = P % 60;
            int pf = p - (ps * fps + 999) / 1000;

            /* show decimals? */
            /* recorded time: only for very short times (otherwise it's visual clutter) */
            /* pre-recorded: only when buffer is limited by available memory */
            int rd = rf && R < 5;
            int pd = pf && pre_recording_buffer_full();

            /* build the string */
            len = 0;
            if (1)  len += snprintf(buffer + len, buffer_size - len, "%02d:%02d", rm, rs);
            if (rd) len += snprintf(buffer + len, buffer_size - len, ".%df", rf);
            if (1)  len += snprintf(buffer + len, buffer_size - len, " + %02d", ps);
            if (pd) len += snprintf(buffer + len, buffer_size - len, ".%df", pf);

            /* display in blue */
            return COLOR_BLUE;
        }
        else if (predicted_frames_left > 10000)
        {
            /* assume continuous recording */
            return COLOR_GREEN1;
        }
        else if (RAW_IS_RECORDING)
        {
            if (time_left < 100)
            {
                len += snprintf(buffer + len, buffer_size - len, " ~ %02d", time_left);
            }

            /* warning - recording not continuous */
            return (time_left < 10) ? COLOR_DARK_RED : COLOR_ORANGE;
        }
        else
        {
            /* preparing, finishing */
            return COLOR_YELLOW;
        }
    } 
    else 
    {
        /* recording stopped - show number of frames */ 
        len = snprintf(buffer, buffer_size, "%d frames", frame_count - 1);
        return COLOR_DARK_RED;
    }
}

/* Display recording status in top info bar */
static LVINFO_UPDATE_FUNC(recording_status)
{
    static int aux = 0;
    static int prev_color = 0;
    if (!should_run_polling_action(800, &aux))
    {
        /* don't update much more often than 1 second */
        item->color_bg = prev_color;
        return;
    }

    LVINFO_BUFFER(24);

    if ((indicator_display != INDICATOR_IN_LVINFO) || RAW_IS_IDLE) return;
    if (!measured_write_speed) return;

    prev_color = item->color_bg = update_status(buffer, sizeof(buffer));
}

/* Display the 'Recording...' icon and status */
static REQUIRES(ShootTask)
void show_recording_status()
{
    static int auxrec = INT_MIN;
    int redraw_interval = (show_graph == 2) ? 50 : 1000;
    if (!should_run_polling_action(redraw_interval, &auxrec))
    {
        /* don't update very often */
        return;
    }

    /* update average write speed */
    int speed[MAX_WRITER_THREADS] = {0};
    int idle_percent[MAX_WRITER_THREADS] = {0};
    int num_threads = (card_spanning) ? MAX_WRITER_THREADS : 1;

    if (RAW_IS_RECORDING && !buffer_full)
    {
        measured_write_speed = 0;
        for (int thread = 0; thread < num_threads; ++thread)
        {
            if (writing_time[thread])
            { /* TODO: include SD speed */
                speed[thread] += written_total[thread] * 100 / 1024 / writing_time[thread]; // KiB and msec -> MiB/s x100
                idle_percent[thread] = idle_time[thread] * 100 / (writing_time[thread] + idle_time[thread]);
                measured_write_speed_thread[thread] = speed[thread];
                measured_write_speed += measured_write_speed_thread[thread];
                speed[thread] /= 10;
            }
        }
    }

    /* Determine if we should redraw */
    if (!RAW_IS_IDLE && liveview_display_idle())
    {
        switch (indicator_display)
        {
            case INDICATOR_IN_LVINFO:
                /* If displaying in the info bar, force a refresh */
                lens_display_set_dirty();
                break;

            case INDICATOR_RAW_BUFFER:
                show_buffer_status();
                /* fall-through */
                break;

            case INDICATOR_ON_SCREEN:
            {
                /* Position the Recording Icon */
                int rl_x = 500;
                int rl_y = 40;
                int rl_icon_width=0;

                /* Use the same status as the LVInfo indicator */
                char status[16];
                int rl_color = update_status(status, sizeof(status));
                int len = strlen(status);
                snprintf(status + len, sizeof(status) - len, "               ");

                /* a dot in the state colour instead of the camera icon (less obtrusive in the image); text and MB/s unchanged */
                fill_circle(rl_x + 7, rl_y + 5 + font_med.height / 2, 6, rl_color);
                rl_icon_width = 14;

                /* Display the Status */
                bmp_printf(
                    FONT(FONT_MED, COLOR_WHITE, COLOR_BG_DARK),
                    rl_x+rl_icon_width+5, rl_y+5,
                    status
                );

                /* Additional info over the LVInfo indicator */
                /* (recording speed etc), write a separate line for each card */
                for (int thread = 0; thread < num_threads; ++thread)
                {
                    if (writing_time[thread])
                    {
                        char msg[64];
                        snprintf(msg, sizeof(msg), "%d.%01dMB/s", speed[thread]/10, speed[thread]%10);
                        if (idle_time[thread])
                        {
                            if (idle_percent[thread]) { STR_APPEND(msg, ", %d%% idle", idle_percent[thread]); }
                            else { STR_APPEND(msg,", %dms idle", idle_time[thread]); }
                        }
                        bmp_printf (FONT(FONT_SMALL, COLOR_WHITE, COLOR_BG_DARK), rl_x+rl_icon_width+5, rl_y+5+font_med.height+font_small.height*thread, "%s  ", msg);
                    }
                }
            }
        }
    }
}

/* og1_tick: RAW LV buffer for open gate / anamorphic full-res.
 * (raw.c:686-740, exmem.c _srm_malloc) RAW request w*h*14/8 > default buffer 13 524 992 B (raw.c:110: 0x4E000000 - 0x4D31A000; open gate 40.8 MB, anam. full-res
 * 13.9 MB) => raw.c fio_malloc(0x2727000) = one whole SRM buffer. When mlv_lite holds SRM (srm_malloc_suite(0) = all free ones, "Use SRM memory" ON, allocated at LV start
 * in another mode and then the preset switched), fio_malloc returns 0, raw_lv_buffer_size is set anyway => raw.c never retries (raw.c:723) => RAW null, no slurp.
 * Fix in the module (core unchanged): when idle (RAW idle, GUI idle or ML menu, LV x1 not paused, state stable for 1 s) with RAW null + request > default + SRM held:
 * 1) free ONLY the mlv_lite SRM suite (shoot stays; invalidate slots and fullres buffer - setup_buffers rebuilds them), 2) RAW request release -> request
 * (counter 1 -> 0 => raw_lv_disable zeroes the size; 0 -> 1 => raw_lv_enable allocates SRM; mlv_lite always holds a request while RAW video runs => the pair is balanced),
 * 3) SRM suite again (the rest). Max 3 attempts per entry into such a mode; never runs outside modes with RAW > default (condition = exactly the allocation condition in raw.c). */
static uint32_t og1_need(void)   /* RAW request in B (0 = fits the default buffer) - same formula as raw_lv_get_resolution (columns x 8) */
{
    const uint32_t tl = shamem_read(0xC0F06800), br = shamem_read(0xC0F06804);
    const uint32_t w = (((br & 0xFFFF) > (tl & 0xFFFF)) ? ((br & 0xFFFF) - (tl & 0xFFFF)) : 0) * 8, h = ((br >> 16) > (tl >> 16)) ? (br >> 16) - (tl >> 16) : 0;
    const uint32_t need = w * h / 8 * 14;
    return (w <= 8000 && h <= 4000 && need > 13524992) ? need : 0;
}
static REQUIRES(ShootTask) EXCLUDES(settings_sem)
void og1_tick(void)   /* from raw_rec_polling_cbr (ShootTask) after realloc, only with RAW video active */
{
    if ((&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested) return;   /* nothing after the power switch */
    static uint32_t t0 = 0, key = 0;
    const uint32_t now = get_ms_clock(), need = og1_need();
    const int base = need && lv && !LV_PAUSED && lv_dispsize == 1 && RAW_IS_IDLE && srm_mem_suite, menu = gui_menu_shown() ? 1 : 0;
    const int idle = base && gui_state == GUISTATE_IDLE && !menu;   /* case (b) only outside the menu */
    /* Without a RAW buffer raw_update_params fails => RAW video
     * keeps res_x / res_y of the previous mode until og1_tick allocates the buffer; waiting for the menu to close added ~5 s. So case (a) also runs in the open ML menu
     * (idle as in the core gui-common.c: menu || GUISTATE_IDLE; running in ShootTask excludes a race with the crop_rec apply). Limit 3 attempts per ENTRY into the mode
     * (a per-power-on limit left RAW null for good on the next entry). */
    const int idle_a = base && (gui_state == GUISTATE_IDLE || menu);
    static uint32_t need_prev = 0, tries = 0;
    if (need && !need_prev) tries = 0;
    need_prev = need;
    static uint32_t og1b_gen = 0xFFFFFFFFu;   /* mlv_lite allocation (mlvl_mem[0]) for which case (b) already ran */
    const int a = idle_a && !raw_info.buffer && tries < 3;   /* (a) RAW buffer missing (mlv_lite holds the SRM) */
    const int b = !a && idle && raw_info.buffer && shoot_mem_suite && srm_mem_suite->num_chunks < 2 && og1b_gen != mlvl_mem[0] && mlvl_og1b[0] < 8u;   /* (b) mlv_lite holds < 2 SRM blocks, see mlvl_og1b */
    const int ok = a || b;
    if (!ok) { t0 = 0; return; }
    const uint32_t k = shamem_read(0xC0F06804);
    if (!t0 || k != key) { t0 = now | 1; key = k; return; }
    if ((int32_t)(now - t0) < (menu ? 400 : 1000)) return;   /* state stable for 1 s (signed timestamps); 400 ms in the menu (LV already restarted after SET, crop_rec runs in ShootTask) */
    t0 = 0;
    if (b) { og1b_gen = mlvl_mem[0]; mlvl_og1b[0]++; }   /* (b) does not use up the 3 attempts of (a) */
    else { mlvl_og1[0]++; tries++; }   /* mlvl_og1[0] = attempts since power-on (log), tries = per entry into the mode (limit) */
    mlvl_og1[3] = need; mlvl_og1[6] = now;
    mlvl_og1[4] = srm_mem_suite ? (uint32_t)srm_mem_suite->num_chunks : 0;
    gui_uilock(UILOCK_EVERYTHING);
    take_semaphore(settings_sem, 0);
    configured_max_frame_size = 0; configured_fullres_buf_size = 0; configured_pre_recording_settings = 0;   /* setup_buffers rebuilds the slots */
    total_slot_count = 0; valid_slot_count = 0;
    fullsize_buffers[0] = 0; fullsize_buffers[1] = 0; mlvl_fs0 = 0; mlvl_fs0_sz = 0; mlvl_fs0_gen++;
    srm_free_suite(srm_mem_suite); srm_mem_suite = 0;
    /* raw_lv_disable has ASSERT(!lv_raw_gain): with 12 / 10 / 8-bit lossless the standby digital gain is set (refresh_raw_settings), so turn it
     * off first, as raw_video_disable does via restore_bit_depth (FX905 06.12.: ASSERT00 "!lv_raw_gain" raw.c:2795, 12 bit + 5.8K open gate);
     * the next standby refresh (250 ms) sets it again because prev_bpp_d is 14 now. */
    setup_bit_depth_digital_gain(1);
    raw_lv_release();   /* 1 -> 0: raw_lv_disable => raw_lv_free_buffer (size 0) */
    raw_lv_request();   /* 0 -> 1: raw_lv_enable => raw_lv_realloc_buffer => fio_malloc = free SRM buffer */
    srm_mem_suite = use_srm_memory ? srm_malloc_suite(0) : 0;
    mlvl_og1[5] = srm_mem_suite ? (uint32_t)srm_mem_suite->num_chunks : 0;
    srm1_rec(2);
    if (b) mlvl_og1b[1] = mlvl_og1[5];
    mlvl_mem[10] = (shoot_mem_suite ? 1u : 0u) | (srm_mem_suite ? 2u : 0u);
    give_semaphore(settings_sem);
    gui_uilock(UILOCK_NONE);
    mlvl_og1[2] = (uint32_t)raw_info.buffer;
    if (raw_info.buffer) mlvl_og1[1]++;
    printf("OG1: RAW %d B > default, SRM %d -> %d, raw buf %x, menu %d\n", (int)need, (int)mlvl_og1[4], (int)mlvl_og1[5], (int)mlvl_og1[2], menu);
}

static REQUIRES(ShootTask) EXCLUDES(settings_sem)
unsigned int raw_rec_polling_cbr(unsigned int unused)
{
    if (!compress_mq) return 0;

    {   const uint32_t now = (uint32_t)get_ms_clock(); if (lv) qlv_off = 0; else if (!qlv_off) qlv_off = now | 1u; }   /* QLV1: LiveView off since */

    /* After a zoom / mode change the core drew Dim cropmarks with the OLD rectangle for ~0.4-0.5 s until the resolution was recomputed:
     * when idle, recompute the recording rectangle (refresh_cropmarks: lvfix rectangle / RAW geometry) at least every 50 ms; the core (cropmark_step)
     * redraws a change within 100 ms. Unchanged during REC. */
    {   static uint32_t cm_t = 0; const uint32_t now = (uint32_t)get_ms_clock();
        if (RAW_IS_IDLE && lv && (now - cm_t) >= 50u) { cm_t = now; refresh_cropmarks(); } }

    raw_lv_request_update();

    /* auto-disable raw video in photo mode or outside LiveView */
    int raw_video_active = raw_video_enabled && lv && is_movie_mode();

    /* ERR80: movie LV edge and last shooting type change (passive, kit) */
    const uint32_t e80_now = (uint32_t)get_ms_clock();
    {   static int e80_st = -1;
        if (lv && is_movie_mode() && !LV_PAUSED) { if (!e80_lvt) e80_lvt = e80_now | 1u; } else e80_lvt = 0;
        if (shooting_type != e80_st) { e80_st = shooting_type; e80_stt = e80_now | 1u; }
        mlvl_e80[9] = e80_lvt; mlvl_e80[10] = e80_stt; }

    /* when Canon state changes, their memory layout may change too
     * reallocate the memory when this happens */
    static int prev_state = -1;
    static int realloc = 0;
    int current_state =
        (raw_video_active   ? 1 : 0) |      /* force realloc when re-enabling */
        (RECORDING_H264     ? 2 : 0) ;      /* this one can be tricky */
      //(lv_dispsize == 1   ? 4 : 0) ;      /* needed? */

    /* changing video mode or picture quality
     * may also require reallocation
     * squeeze everything here (a bit hackish) */
    current_state ^= (pic_quality << 4);
    current_state ^= (video_mode_resolution << 8);
    current_state ^= (video_mode_fps << 16);
    current_state ^= (video_mode_crop << 24);

    /* After leaving a mode with RAW > default (5.8K / 5.7K 1.53) the core returns the big RAW buffer to SRM
     * (raw.c "back to default"), but the mlv_lite suite stays as it was in that mode (e.g. 1x3 2.46 after 5.7K 1.53 only 39 MB SRM => buffer full after 24 s;
     * after a clean start 117 MB SRM => 60 s without overflow, measured). Leaving (stable for 1 s) = state change => realloc as on a Canon mode change.
     * Entering the mode is unchanged (handled by og1_tick). Bit 3 in mlvl_mem[2] (state bits of the last realloc). */
    {
        static int og_st = 0, og_left = 0; static uint32_t og_t = 0;
        const int n = og1_need() ? 1 : 0;
        if (n == og_st) og_t = 0;
        else if (!og_t) og_t = (uint32_t)get_ms_clock() | 1;
        else if ((int32_t)((uint32_t)get_ms_clock() - og_t) >= 1000) { if (og_st && !n) og_left ^= 1; og_st = n; og_t = 0; }
        current_state ^= (og_left << 3);
    }

    if (current_state != prev_state)
    {
        realloc = 1;
        mlvl_mem[2] = (uint32_t)(current_state ^ prev_state);
    }
    prev_state = current_state;

    /* caveat: we may get out of LiveView before recording fully stops
     * don't free the resources if the raw video task is still active */
    if (!raw_video_active && RAW_IS_IDLE)
    {
        /* raw video turned off? free any resources we might have got */
        if (shoot_mem_suite || srm_mem_suite)
        {
            mlvl_e80[11]++; mlvl_e80[12] = (uint32_t)icu_uilock;
            gui_uilock(UILOCK_EVERYTHING);
            take_semaphore(settings_sem, 0);
            free_buffers();
            mlvl_mem[4]++;
            give_semaphore(settings_sem);
            gui_uilock(UILOCK_NONE);
        }
        return 0;
    }

    /* RAW video active and idle, but without memory (released after REC) and no state change triggers a realloc
     * (seen after a test series: REC and an immediate mode switch gave "No memory suites" repeatedly) => realloc after 2 s;
     * if even that gives no memory, retry only at REC start (raw_video_rec_task), so the UI is not locked every 2 s */
    static uint32_t nomem_t = 0;
    static int heal_fail = 0;
    if (shoot_mem_suite || srm_mem_suite || realloc || !RAW_IS_IDLE) nomem_t = 0;
    else if (!nomem_t) nomem_t = (uint32_t)get_ms_clock() | 1;
    else if (!heal_fail && (int32_t)((uint32_t)get_ms_clock() - nomem_t) > 2000 && gui_state == GUISTATE_IDLE) { realloc = 2; nomem_t = 0; mlvl_mem[5]++; }

    /* ERR80 (passive): delay of the realloc since the request */
    static uint32_t e80_pend = 0;
    if (!realloc) e80_pend = 0; else if (!e80_pend) e80_pend = e80_now | 1u;

    /* Not during a REC start (RAW_PREPARING is only for the H.264 proxy, which waits for new buffers there): the start has already set up
     * its slots, and the realloc took them away => a clip with 0 frames (REC within ~1 s after zooming in 5.8K, 6 of 6 [measured]).
     * The request stays pending until the clip ends; a start without memory allocates it itself. */
    static int put_off = 0;
    const int starting = (rec_pending() || RAW_IS_PREPARING) && !use_h264_proxy();
    if (!realloc || !starting) put_off = 0; else if (!put_off) { put_off = 1; mlvl_rsg[4]++; }

    /* reallocate buffers if needed (only if not recording) */
    if (realloc && !starting && (RAW_IS_IDLE || RAW_IS_PREPARING) && gui_state == GUISTATE_IDLE)
    {
        mlvl_e80[4]++; mlvl_e80[5] = (int32_t)(e80_now - e80_pend) > 0 ? e80_now - e80_pend : 0u; mlvl_e80[6] = (uint32_t)icu_uilock;
        gui_uilock(UILOCK_EVERYTHING);
        take_semaphore(settings_sem, 0);
        if (RAW_IS_IDLE || use_h264_proxy())   /* a REC start may have got the semaphore first */
        {
            realloc_buffers();
            if (shoot_mem_suite || srm_mem_suite) heal_fail = 0; else if (realloc == 2) heal_fail = 1;
            realloc = 0;
        }
        give_semaphore(settings_sem);
        gui_uilock(UILOCK_NONE);
    }

    mlvl_rlc = realloc;   /* realloc pending (export for mlvl_rec_state) */
    if (raw_video_active && RAW_IS_IDLE && !LV_PAUSED && (crop_preset_index == 12 || crop_preset_index == 13)
        && !((&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested))   /* RAW requested (gain needs lv_raw_enabled); nothing after the power switch */
    {
        /* Crop mood selected 5.8K 3:2 / 5.7K 1.53 (crop_preset_index changes already in the menu, before the LV restart): drop the
         * standby digital gain NOW, still in the old mode - refresh_raw_settings runs only outside the menu and only after raw_update_params
         * succeeds, which in these modes takes seconds (see raw_digital_gain_ok). No-op when the gain is already off (prev_bpp_d 14). */
        take_semaphore(settings_sem, 0);
        setup_bit_depth_digital_gain(0);
        give_semaphore(settings_sem);
    }
    og1_tick();   /* RAW LV buffer for open gate / anam. full-res (SRM) - only with RAW null in a mode requesting more than the default */

    /* update settings when changing video modes (outside menu) */
    if (RAW_IS_IDLE && !gui_menu_shown())
    {
        refresh_raw_settings(0);
    }
    
    /* update status messages */
    show_recording_status();

    return 0;
}

static void unhack_liveview_vsync(int unused);
static REQUIRES(LiveViewTask)
void FAST hack_liveview_vsync()
{

/* Finding regs
if (get_halfshutter_pressed())
{ 
         NotifyBox(5000, "shamem_read(0xc0f383d4) 0x%x", shamem_read(0xc0f383d4));
 }
else
{
    NotifyBox(5000, "shamem_read(0xc0f383dc) 0x%x", shamem_read(0xc0f383dc));
}
*/
        
    if (RAW_IS_RECORDING && PREVIEW_HACKED && frame_count == 0 && lvfix_native_preview()) mlvl_gd[5]++;   /* Frozen LV would silence the LV/HD EDMAC = our LCD image */
    if (RAW_IS_RECORDING && PREVIEW_HACKED && frame_count == 0 && !lvfix_native_preview())
    {
        for (int channel = 0; channel < 32; channel++)
        {
            /* silence out the EDMACs used for HD and LV buffers */
            int pitch = edmac_get_length(channel) & 0xFFFF;
            if (pitch == vram_lv.pitch || pitch == vram_hd.pitch)
            {
                uint32_t reg = edmac_get_base(channel);
                //printf("Hack %d %x %dx%d\n", channel, reg, shamem_read(reg + 0x10) & 0xFFFF, shamem_read(reg + 0x10) >> 16);
                *(volatile uint32_t *)(reg + 0x10) = shamem_read(reg + 0x10) & 0xFFFF;
            }
        }
    }
    /* note: we are pausing and resuming LiveView at the end anyway
     * so undoing this hack is no longer needed */
}

static MENU_UPDATE_FUNC(one_more_hack_update)   /* not available on 5D3 (see hack_liveview_more) */
{
    if (!cam_5d3) return;
    one_more_hack = 0; MENU_SET_VALUE("OFF");
    MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Not available on 5D3 (conflicts with the Crop mood preview).");
}
int is_more_hacks_selected()
{
    return more_hacks == 0 ? 0 : 1;
}

static int WillSuspendAeWbTask = 0; // flag tells that we are going to suspend AeWb task

int AeWbTask_Disabled()
{
    return WillSuspendAeWbTask;
}

/* Overlays in our preview are OFF from RAW_PREPARING on (false color during REC start caused a recording error; FC must be off during REC
 * so recording works) - previously only in hack_liveview after buffer allocation and raw detect => FC/histogram drew during the whole preparation
 * (BMP_LOCK 8-25 ms in task 0x18 above the lvfix tasks).
 * Same idle_globaldraw counter and same condition as hack_liveview; balanced also on an error before hack_liveview (cleanup). */
static int gd_early = 0;
static int gd1_kill_now(void) { return kill_gd || (gd1_kill && get_global_draw_setting() && lvfix_native_preview()); }

static REQUIRES(RawRecTask)
void hack_liveview(int unhack)
{
    static int kgd = 0;   /* the decision at REC start also applies to unhack (idle_globaldraw dis/en is a counter => balanced) */
    if (!unhack) { kgd = gd_early || gd1_kill_now(); if (kgd && !kill_gd) mlvl_gd[4]++; }   /* overlays during REC in our preview only after the measurement (cf. ASSERT 2828) */
    if (kgd)
    {
        if (!unhack)
        {
            if (!gd_early) { idle_globaldraw_dis(); clrscr(); }   /* otherwise already done from PREPARING */
        }
        else
        {
            idle_globaldraw_en();
        }
    }
    if (unhack) gd_early = 0;
    if (small_hacks)
    {
        /* disable canon graphics (gains a little speed) */
        static int canon_gui_was_enabled;
        if (!unhack)
        {
            canon_gui_was_enabled = !canon_gui_front_buffer_disabled();
            canon_gui_disable_front_buffer();
        }
        else if (canon_gui_was_enabled)
        {
            canon_gui_enable_front_buffer(0);
            canon_gui_was_enabled = 0;
        }

        /* disable auto exposure and auto white balance */
    if (((cam_eos_m || cam_100d) && small_hacks == 0x1) || (!cam_eos_m && !cam_100d))
    {
        call("aewb_enableaewb", unhack ? 1 : 0);  /* for new cameras */
        call("lv_ae",           unhack ? 1 : 0);  /* for old cameras */
        call("lv_wb",           unhack ? 1 : 0);
    }
        
        /* change dialog refresh timer from 50ms to 8192ms */
        uint32_t dialog_refresh_timer_addr = /* in StartDialogRefreshTimer */
            cam_50d ? 0xffa84e00 :
            cam_5d2 ? 0xffaac640 :
            cam_5d3_113 ? 0xff4acda4 :
            cam_5d3_123 ? 0xFF4B7648 :
            cam_550d ? 0xFF2FE5E4 :
            cam_600d ? 0xFF37AA18 :
            cam_650d ? 0xFF527E38 :
            cam_6d   ? 0xFF52C684 :
            cam_eos_m ? 0xFF539C1C :
            cam_700d ? 0xFF52BB60 :
            cam_7d  ? 0xFF345788 :
            cam_60d ? 0xff36fa3c :
            cam_70d ? 0xFF558FF0 :
            cam_100d ? 0xFF542580 :
            cam_500d ? 0xFF2ABEF8 :
            cam_1100d ? 0xFF373384 :
            /* ... */
            0;
        uint32_t dialog_refresh_timer_orig_instr = 0xe3a00032; /* mov r0, #50 */
        uint32_t dialog_refresh_timer_new_instr  = 0xe3a00a02; /* change to mov r0, #8192 */

        if (dialog_refresh_timer_addr)
        {
            if (!unhack) /* hack */
            {
                int err = patch_instruction(
                    dialog_refresh_timer_addr, dialog_refresh_timer_orig_instr, dialog_refresh_timer_new_instr, 
                    "raw_rec: slow down Canon dialog refresh timer"
                );
                
                if (err)
                {
                    NotifyBox(1000, "Hack error at %x:\nexpected %x, got %x", dialog_refresh_timer_addr, dialog_refresh_timer_orig_instr, *(volatile uint32_t*)dialog_refresh_timer_addr);
                    beep_custom(1000, 2000, 1);
                }
            }
            else /* unhack */
            {
                unpatch_memory(dialog_refresh_timer_addr);
            }
        }
    }
}

/* Stop lvface at REC start the way Canon's LVFACE member cb FF0DD4C0 does at every LV stop (ROM): TryPostEvent 0x17D54(MEM(B+4), B, 14, 0, 0xC),
 * B = MEM(0x240F4), only without its assert on a full queue => LVFACE task: LvComAct 0xC -> IN 2 -> the state machine itself picks lvfaceEnd (st2/3/4/6) / lvfaceStopEnd (st5:
 * DetectFace_StopInDRAM = Fencing_DisablePath + Fencing_Stop) -> st1; at the LV stop after REC st1 + IN 2 = lvfaceEmergencyEnd (harmless).
 * Replaces the direct lvfaceEnd FF16E318 from raw_rec_task (upstream): that does NOT stop the LVFACE state machine (st2-5 108/108) and releases the locks while the Fencing pass
 * on ch6 keeps running (6/108); the Canon path: st1 108/108, pass in flight after the call 0/108 (measured). Returns ctx for aewbSuspend = MEM(0x25F94) like the former
 * return value of the direct lvfaceEnd (AEWB unchanged, aewb 4 216/216 measured). */
static uint32_t lvface_end_canon(void)
{
    const uint32_t b = MEM(0x240F4u);
    const uint32_t so = (b >= 0x1000u && b < 0x20000000u && !(b & 3u)) ? MEM(b + 0xCu) : 0u;   /* state machine object (class MEM(0x22F08)) */
    if (so >= 0x1000u && so < 0x20000000u && !(so & 3u) && MEM(so) == MEM(0x22F08u) && MEM(b + 4u) != 0u)
    {
        int (*TryPostEvent)(uint32_t, uint32_t, int, int, int) = (void *)0x17D54;
        if (TryPostEvent(MEM(b + 4u), b, 14, 0, 0xC) & 1) mlvl_lvf[1]++; else mlvl_lvf[0]++;
    }
    else mlvl_lvf[2]++;
    return MEM(0x25F94u);
}

static int sm_state(uint32_t x)   /* state of Canon's state machine of object X (as lvdbg tk2_sost(x, 1)): so = MEM(X+0xC) of class MEM(0x22F08), state so+0x1C; -1 invalid */
{
    if (x < 0x1000u || x >= 0x20000000u || (x & 3u)) return -1;
    const uint32_t so = MEM(x + 0xCu);
    if (so < 0x1000u || so >= 0x20000000u || (so & 3u) || MEM(so) != MEM(0x22F08u)) return -1;
    return (int)MEM(so + 0x1Cu);
}
static int aewb_suspend_canon(void)   /* 1 = AEWB suspended the Canon way, 0 = the caller uses the upstream direct aewbSuspend (guard / post error) */
{
    const uint32_t a = MEM(0x24354u);
    const int sg = sm_state(MEM(0x26280u)), sa = sm_state(a);
    mlvl_aws_c[3] = (uint32_t)sa; mlvl_aws_c[6] = (uint32_t)sg;
    if (sg != 6 || (sa != 4 && sa != 5) || MEM(a + 4u) == 0u) { mlvl_aws_c[2]++; return 0; }
    int (*TryPostEvent)(uint32_t, uint32_t, int, int, int) = (void *)0x17D54;   /* as the AEWB member cb FF0FFBF0, only without its assert */
    if (TryPostEvent(MEM(a + 4u), a, 14, 0, 0xC) & 1) { mlvl_aws_c[1]++; return 0; }
    mlvl_aws_c[0]++;
    const int s2 = sm_state(a); mlvl_aws_c[4] = (uint32_t)s2; if (s2 == 9) mlvl_aws_c[5]++;   /* AeWb task (0x13) is above raw_rec_task (0x19) => usually processed immediately */
    return 1;
}
/* PH1 (FX1104, lvplay 720p HFR player session): stop AEWB and lvface the Canon way exactly as More hacks does at REC start (COM_ACT 0xC,
 * Canon's multicast order AEWB -> LVFACE), but without the REC counters and without the upstream direct aewbSuspend fallback (wrong ctx).
 * Why: the hitches of the 720p HFR player are bursts of 100 % CPU of Canon's LV tasks, AeWb ~29 % of them [M FX1102 DS3].
 * Restore = the LV restart at the end of the session (Canon calls aewbInit / aewbStart* + lvfaceStart at LV start), as after REC.
 * st: [0] Gmt state, [1] AEWB before, [2] AEWB after (9 = suspended), [3] LVFACE after (1 = stopped). Return: bit0 AEWB posted, bit1 LVFACE
 * posted; -1 guard (Gmt != st6 / AEWB not in st4/5 / object) = nothing done, -2 AEWB post error (queue full) = nothing done. */
int mlvl_lv_quiet(uint32_t *st)
{
    int (*TryPostEvent)(uint32_t, uint32_t, int, int, int) = (void *)0x17D54;   /* as the AEWB / LVFACE member cbs, only without their assert */
    const uint32_t a = MEM(0x24354u), b = MEM(0x240F4u);
    const int sg = sm_state(MEM(0x26280u)), sa = sm_state(a);
    st[0] = (uint32_t)sg; st[1] = (uint32_t)sa; st[2] = 0xFFFFFFFFu; st[3] = 0xFFFFFFFFu;
    if (sg != 6 || (sa != 4 && sa != 5) || MEM(a + 4u) == 0u) return -1;
    if (TryPostEvent(MEM(a + 4u), a, 14, 0, 0xC) & 1) return -2;
    int r = 1;
    st[2] = (uint32_t)sm_state(a);   /* AeWb task (0x13) is above the lvplay task (0x1e) => processed right after the post */
    if (sm_state(b) >= 0 && MEM(b + 4u) != 0u && !(TryPostEvent(MEM(b + 4u), b, 14, 0, 0xC) & 1)) r |= 2;   /* same object check as lvface_end_canon */
    st[3] = (uint32_t)sm_state(b);
    return r;
}
int mlvl_aewb_state(void) { return sm_state(MEM(0x24354u)); }   /* PH1 readback after the session (9 = still suspended), -1 invalid object */

static REQUIRES(LiveViewTask) FAST
void hack_liveview_more()
{
    if (more_hacks && shamem_read(0xc0f383d4) != 0x4f0010) /* excludes mcm mode on eosm */
    {
        void (*aewbSuspend)(uint32_t) =   /* FF23FF10 reads only param_1 (ctx; 0 = assert) */
        cam_eos_m ? 0xff2606f4 :
        cam_5d3_113 ? 0xff23bc60 :
        cam_5d3_123 ? 0xff23ff10 :
        0;

        uint32_t (*lvfaceEnd)() =   /* returns MEM(0x25F94) (5D3 1.2.3 FF16E318); not called on 5D3 1.2.3 (see lvface_end_canon) */
        cam_eos_m ? 0xff177ff8 :
        cam_5d3_113 ? 0xff16d77c :
        cam_5d3_123 ? 0xff16e318 :
        0;

        /* ROM 5D3 1.2.3 (aewbSuspend unchanged vs upstream; lvface on 5D3 1.2.3: see lvface_end_canon): both functions are Canon handlers called without arguments.
         * lvfaceEnd (r2 random -> FF17B4F0(4, r2)) returns MEM(0x25F94) = the lvface state object; aewbSuspend gets it as ctx (correct would be
         * MEM(0x24354), ctx+0xC = AEWB state machine) => AF_CTRL_Stop / AEWB_CTRL_Suspend reject it with "Invalid Handle" and the effective part is most likely only
         * UnregisterVDInterruptCBR of AEWB (global handle MEM(0x292CC)) => the AE/WB tick is gone, the AEWB state machine stays in st4; Small hacks (aewb_enableaewb 0)
         * only LOCKS AE/WB, the AeWb computation keeps running; Canon's suspend = COM_ACT 0xC (TryPostEvent 0x17D54(MEM(A+4), A, 14, 0, 0xC), A = MEM(0x24354)).
         * Restore: Pause/ResumeLiveView at the end of every REC = LV restart, at LV start Canon itself calls aewbInit/aewbStart* + lvfaceStart. */
        WillSuspendAeWbTask = 1; // we are going to suspend AeWb task (check code around shutter_blanking_idle in crop_rec.c)
        msleep(20);

        const int aws = (cam_5d3_123 && more_hacks == 2) ? aewb_suspend_canon() : 0;   /* AEWB the Canon way BEFORE lvface (Canon's order) */
        const uint32_t ctx = cam_5d3_123 ? lvface_end_canon() : lvfaceEnd();   /* 5D3 1.2.3 the Canon way, others as upstream */

        if (more_hacks == 2 && !aws)
        {
            aewbSuspend(ctx);   /* other cameras / guard / post error: as upstream (ctx = lvface object, see mlvl_aws_c) */
        }
    }
    
// Causes freeze on eosm
    /* disabled on 5D3 - CartridgeCancel cancels Canon's LV processing under the Crop mood preview (lvfix) and RAW from PACK32; never tested */
    if (one_more_hack && !cam_5d3)
    {
        void (*CartridgeCancel)() =
        cam_eos_m ? 0xffa7e7d8 :
        cam_5d3_113 ? 0xff17fd68 :
        cam_5d3_123 ? 0xff181340 :
        0;
        CartridgeCancel();
        msleep(40);
    }
}

int choose_next_capture_slot()
{
    /* keep on rolling? */
    /* O(1) */
    if (
        capture_slot >= 0 && 
        capture_slot + 1 < total_slot_count && 
        slots[capture_slot + 1].ptr == slots[capture_slot].ptr + slots[capture_slot].size && 
        slots[capture_slot + 1].status == SLOT_FREE &&
        !force_new_buffer
       )
        return capture_slot + 1;

    /* choose a new buffer? */
    /* choose the largest contiguous free section */
    /* O(n), n = total_slot_count */
    int len = 0;
    void* prev_ptr = PTR_INVALID;
    int prev_size = 0;
    int best_len = 0;
    int best_index = -1;
    for (int i = 0; i < total_slot_count; i++)
    {
        if (slots[i].status == SLOT_FREE)
        {
            if (slots[i].ptr == prev_ptr + prev_size)
            {
                len++;
                prev_ptr = slots[i].ptr;
                prev_size = slots[i].size;
                if (len > best_len)
                {
                    best_len = len;
                    best_index = i - len + 1;
                }
            }
            else
            {
                len = 1;
                prev_ptr = slots[i].ptr;
                prev_size = slots[i].size;
                if (len > best_len)
                {
                    best_len = len;
                    best_index = i;
                }
            }
        }
        else
        {
            len = 0;
            prev_ptr = PTR_INVALID;
        }
    }

    /* fixme: */
    /* avoid 32MB writes, they are slower (they require two DMA calls) */
    /* go back a few K and the speed is restored */
    //~ best_len = MIN(best_len, (32*1024*1024 - 8192) / max_frame_size);
    
    force_new_buffer = 0;

    return best_index;
}

/* 3.3K 16:9 Full with preview: compression of frame k waits for the preview RD (lvfix_ttl_wait) and ends only AFTER vsync k+1, which has already
 * taken slot k+1 (SLOT_CAPTURING) => shrink_slot(k) does not move the rest => ~3 MB hole between frames => write groups end as "non-contiguous" (CF 38/41, SD 27/30),
 * writes go 1 frame at a time (CF 1 frame 66 MiB/s vs Centre 4+ frames 80) and the buffer fragments (RESERVED); measured. The CAPTURING slot has not been
 * compressed yet (single compression task, queue order) and holds only the VIDF header (vsync) + 2 frame_add_checks guards => it can be moved: move the header,
 * set the guards again. mlvl_linkcap (0 = original ML behaviour). */
static const int mlvl_linkcap = 1;   /* constant (the kit reads it via mlvl_get_diag) */
/* In steady REC the preview RD starts ~0.8 ms later (3.3 vs 2.5 ms
 * after STOP, measured) - Evf (START list) is delayed; compress_task had the same priority 0x0F as Evf and DryOS does not time-slice => compression one step lower (0x10), Evf preempts it.
 * mlvl_cprio (applies at module load; 0x0F = original ML). */
static const int mlvl_cprio = 0x10;   /* constant (the kit reads it via mlvl_get_diag) */
/* Measured: TTL starts 1.0-1.1 ms after the end of RD (min 0.4) => in 3.3K 16:9 Full
 * the compression ends > ~40.75 ms after STOP in 8/8 events, in 0/116 others => next frame without preview. Cause: compress_task (0x10) waits for Evf (0x0F) after the give at the end of RD.
 * Only when lvfix returns a priority (lvfix_ttl_prio): from waiting for RD until TTL_Start compress_task runs above Evf, right after TTL_Start (lossless_started_hook) back
 * to mlvl_cprio - finishing the compression (TTL_Stop/Finish) stays below Evf, the ISR->START window is unchanged. DryOS ChangeTaskPriority(id, prio) = kernel in RAM 0x8D5C
 * (ROM 0xFF9F951C; callers with the string "ChangeTaskPriority failed" 0xFF2BF5D8, 0xFF2C6074 via wrapper 0x17F54; 0 ok, 3 bad priority, 7 bad id);
 * a 2-instruction signature is checked before the 1st call. No other id than the own task can be hit: the kernel compares the whole taskId, otherwise returns 7. */
#define CTP_ADDR 0x8D5Cu
static volatile uint32_t mlvl_cpb[6] = { 0 };   /* lvfix telemetry: [0] raises, [1] restores, [2] errors (signature/kernel), [3] last return code, [4] run_prio before / [5] after the raise (last) */
static int cprio_up = 0;   /* compress_task is running with the priority from lvfix now (until TTL_Start) */
static int cprio_ctp(int prio)
{
    static int ok = -1;
    if (ok < 0) ok = (is_camera("5D3", "1.2.3") && MEM(CTP_ADDR) == 0xE2002001u && MEM(CTP_ADDR + 4u) == 0xE2422001u) ? 1 : 0;
    if (!ok) { mlvl_cpb[2]++; return -1; }
    const int r = ((int (*)(int, int))CTP_ADDR)((int)(current_task->taskId << 1), prio);   /* id = taskId*2: the kernel (id >> 1) looks up the task and checks [task+0x40] == taskId (0xDCBC) */
    mlvl_cpb[3] = (uint32_t)r; if (r) mlvl_cpb[2]++;
    return r;
}
static void cprio_restore(void)   /* lossless_started_hook: right after TTL_Start; also in compress_task as a fallback after the compression */
{
    if (!cprio_up) return;
    cprio_up = 0;
    if (!cprio_ctp(mlvl_cprio)) mlvl_cpb[1]++;
}
/* In a REC clip with preview (lvfix_ttl_keep, all 1x1 modes) the hook does NOT restore the priority after TTL_Start - the compression tail
 * (TTL_Stop/Finish) runs above Evf and ends before the next STOP; the fallback after the compression restores it. The earlier warning "do not raise the finishing
 * of the compression" (risk: RD after ISR >= 5.1 ms = lost rows) was derived, not measured; measured RD after ISR max 4.22 of 4.8 ms, watched by lvfix,
 * incomplete > 0 => revert. mlvl_cpk: [0] hook without restore, [1] after compression run_prio = raised (readback), [2] compressions with keep,
 * [3..6] end SW - HW (mlvl_ttl[2] - lossless_cbr_t) for all compressions during REC: n, sum us, max us, > 1 ms. */
volatile uint32_t mlvl_cpk[7] = { 0 };
static uint32_t cprio_val = 0;
static void cprio_started(void)   /* lossless_started_hook: right after TTL_Start */
{
    if (cprio_up && lvfix_ttl_keep()) { mlvl_cpk[0]++; return; }   /* compression tail above Evf */
    cprio_restore();
}
/* Compression split in a REC clip with preview (only while lvfix raised our priority = 1x1 with preview). Measured in 4K 2.71 on HDMI with both cards
 * writing: every skipped preview frame had the encoder finished before STOP, only our release of the engine resources (~0.4 ms) was not.
 * bit 0: lock the engine resources while the preview still reads the frame (lvfix_ttl_wait calls mlvl_prelock at the start of its read), so only the
 *        encoder configuration is left after the read; done at the normal priority, Evf goes first;
 * bit 1: the compression counts as finished (mlvl_ttl, priority) when the encoder is stopped; the resources are released after that, below Evf.
 * mlvl_splt: [0] locks ahead, [1] sum us, [2] max us, [3] refused, [4] late releases, [5] sum us, [6] max us, [7] end of the encoder stop (us). */
volatile int __attribute__((used, section(".data"))) mlvl_split = 3;   /* lever: 3 = product, 0 = as before (lvtest arm A), not saved */
volatile uint32_t mlvl_splt[8] = { 0 };
void mlvl_prelock(void)   /* lvfix_ttl_wait, compress_task context; lossless_compress_raw_rectangle always follows */
{
    const int up = cprio_up;
    if (up) cprio_ctp(mlvl_cprio);
    const uint32_t t0 = (uint32_t)get_us_clock();
    const int r = lossless_prelock();
    const uint32_t d = (uint32_t)get_us_clock() - t0;
    if (up) cprio_ctp((int)cprio_val);
    if (r) { mlvl_splt[3]++; return; }
    mlvl_splt[0]++; mlvl_splt[1] += d; if (d > mlvl_splt[2]) mlvl_splt[2] = d;
}
/* First lost frame of the clip (compression error), with the input and the encoder state right after it, for the test kit (lvtest):
 * [0] errors in the clip, [1] frame, [2] error, [3] encoder time (us, 0 = no completion), [4] whole compression (us), [5] bytes written by the output channel,
 * [6] bytes read by the input channel, [7] first word of the output, [8] C0F375B4, [9] C0F13068, [10] free slots,
 * [11] input before the compression (cerr_pre; -1 = not measured),
 * [12..23] input: mean difference of same-colour neighbours in 12 rows from top to bottom (garbage stands out: ~5000, a good frame ~20),
 * [24..35] the same of the next good frame, [36] 1 = [24..35] valid,
 * [37] input buffer, [38] output buffer, [39] index of the input buffer, [40] first bad row (of the sensor buffer, step 8), [41] bytes FF in 64 KiB from there,
 * [42] / [43] of them followed by 00 (= lossless stream) in plain / 16-bit swapped order, [44..75] 128 bytes from the first bad row,
 * [76] EDMAC channels with an address in the input buffer, [77..94] the first 6: channel, start, pointer, [95] frames of the clip with a bad input (cerr_pre). Runs only after an error, a few ms.
 * Measured (4K 2.71 on HDMI, 1 of ~20000 frames): the input is random data from about a third of the frame down. */
volatile uint32_t mlvl_cerr[96] = { 0 };
extern uint32_t edmac_read_chan, edmac_write_chan;   /* edmac-memcpy.c = the channels of the encoder */
static uint32_t cerr_row(void *b, int y)
{
    uint32_t sum = 0;
    for (int i = 0; i < 24; i++)
    {
        const int x = skip_x + 64 + (res_x - 128) / 24 * i;
        sum += (uint32_t)ABS(raw_get_pixel_ex(b, x, y) - raw_get_pixel_ex(b, x + 2, y));
    }
    return sum / 24;
}
static void cerr_rows(volatile uint32_t *d, void *b)
{
    for (int k = 0; k < 12; k++) d[k] = cerr_row(b, skip_y + 8 + (res_y - 16) * k / 11);
}
static uint32_t cerr_in = 0;
static void cerr_pre(void *in)   /* only with mlvl_split bit 3 (test): is the input good when the compression starts? 2 rows, ~50 us */
{
    void *const b = UNCACHEABLE(in);
    const uint32_t p = cerr_row(b, skip_y + res_y * 6 / 10), q = cerr_row(b, skip_y + res_y - 10);
    cerr_in = MAX(p, q);
    if (cerr_in > 1000) mlvl_cerr[95]++;
}
static void cerr_note(int err, uint32_t tc0, void *in, void *out, int idx)
{
    volatile uint32_t *const c = mlvl_cerr;
    void *const b = UNCACHEABLE(in);
    if (err > 0) { if (c[0] && !c[36]) { cerr_rows(c + 24, b); c[36] = 1; } return; }
    if (c[0]++) return;
    c[1] = (uint32_t)(frame_count - 1); c[2] = (uint32_t)err; c[3] = (int32_t)(lossless_cbr_t - tc0) > 0 ? lossless_cbr_t - tc0 : 0; c[4] = mlvl_ttl[2] - tc0;
    const uint32_t lo = (uint32_t)in & 0x1FFFFFFF, hi = lo + (uint32_t)(raw_info.pitch * raw_info.height);
    uint32_t n = 0;
    for (uint32_t ch = 0; ch < 48; ch++)
    {
        const uint32_t a = edmac_get_address(ch), p = edmac_get_pointer(ch);
        if (((a & 0x1FFFFFFF) < lo || (a & 0x1FFFFFFF) >= hi) && ((p & 0x1FFFFFFF) < lo || (p & 0x1FFFFFFF) >= hi)) continue;
        if (n < 6) { c[77 + 3 * n] = ch; c[78 + 3 * n] = a; c[79 + 3 * n] = p; }
        n++;
    }
    c[76] = n;
    c[5] = (edmac_get_pointer(edmac_write_chan) & 0x1FFFFFFF) - ((uint32_t)out & 0x1FFFFFFF);
    c[6] = edmac_get_pointer(edmac_read_chan) - edmac_get_address(edmac_read_chan);
    c[7] = MEM(UNCACHEABLE(out)); c[8] = shamem_read(0xC0F375B4); c[9] = shamem_read(0xC0F13068);
    n = 0; for (int i = 0; i < total_slot_count; i++) n += slots[i].status == SLOT_FREE; c[10] = n;
    c[11] = (mlvl_split & 8) ? cerr_in : 0xFFFFFFFF;
    c[37] = (uint32_t)in; c[38] = (uint32_t)out; c[39] = (uint32_t)idx;
    cerr_rows(c + 12, b);
    int y = skip_y; while (y < skip_y + res_y - 32 && cerr_row(b, y) < 1000) y += 8;
    c[40] = (uint32_t)y;
    const uint32_t *const w = (const uint32_t *)((uint8_t *)b + y * raw_info.pitch);
    for (int i = 0; i < 32; i++) c[44 + i] = w[i];
    uint32_t p1 = 0, p2 = 0, ff = 0, f1 = 0, f2 = 0;
    for (int i = 0; i < 16384 && y < skip_y + res_y - 32; i++)
        for (int k = 0; k < 4; k++)
        {
            const uint32_t v1 = (w[i] >> (8 * k)) & 0xFF, v2 = (w[i] >> (8 * (k ^ 1))) & 0xFF;
            ff += v1 == 0xFF; f1 += p1 == 0xFF && !v1; f2 += p2 == 0xFF && !v2;
            p1 = v1; p2 = v2;
        }
    c[41] = ff; c[42] = f1; c[43] = f2;
}
static int ttl_split = 0;   /* this compression ran with the raised priority (also when lvfix_ttl_keep gave the priority back right after TTL_Start) */
static void ttl_sw_end(uint32_t t)   /* software end of a compression: read connection 1 is free for the preview again, our priority goes back */
{
    mlvl_ttl[2] = t; mlvl_ttl[3]++; mlvl_ttl[0] = 0;
    if (cprio_up && lvfix_ttl_keep()) { mlvl_cpk[2]++; if ((uint32_t)current_task->run_prio == cprio_val) mlvl_cpk[1]++; }   /* readback of the priority kept for the compression tail */
    cprio_restore();   /* also the fallback after an error before TTL_Start */
}
static void ttl_stopped(void)   /* lossless_stopped_hook */
{
    if (!(mlvl_split & 2) || !ttl_split || !mlvl_ttl[0]) return;
    mlvl_splt[7] = (uint32_t)get_us_clock();
    ttl_sw_end(mlvl_splt[7]);
}
static volatile uint32_t mlvl_linkcap_n = 0;
/* Telemetry for the development kit: a single exported function instead of loose globals (fields described in mlvl_diag.h). */
typedef char mlvl_sl_w_chk[(SL1_N + 3 == MLVL_DIAG_SL_W) ? 1 : -1];
static const struct mlvl_diag mlvl_diag_tab = {
    .ver = MLVL_DIAG_VER, .size = sizeof(struct mlvl_diag),
    .srm = mlvl_srm, .og1b = mlvl_og1b, .sl = mlvl_sl, .vs = mlvl_vs, .fb1x = &mlvl_fb1x, .blk = mlvl_blk, .gd = mlvl_gd, .a38 = mlvl_a38,
    .wg = mlvl_wg, .sdw = mlvl_sdw, .wr = mlvl_wr, .bst = mlvl_bst, .lvf = mlvl_lvf, .aws_c = mlvl_aws_c, .linkcap_n = &mlvl_linkcap_n, .linkcap = &mlvl_linkcap,
    .cpb = mlvl_cpb, .cprio = &mlvl_cprio, .huf = mlvl_huf,
};
const struct mlvl_diag *mlvl_get_diag(int ver) { return (ver >= 1 && ver <= MLVL_DIAG_VER) ? &mlvl_diag_tab : 0; }
static void frame_add_checks(int slot_index);

static NO_THREAD_SAFETY_ANALYSIS    /* fixme */
void shrink_slot(int slot_index, int new_frame_size)
{
    uint32_t old_int = cli();

    int i = slot_index;

    /* round to 512 multiples for file write speed - see frame_size_padded */
    int new_size = (VIDF_HDR_SIZE + new_frame_size + 4 + 511) & ~511;
    int old_size = slots[i].size;
    int dif_size = old_size - new_size;
    ASSERT(dif_size >= 0);

    //printf("Shrink slot %d from %d to %d.\n", i, old_size, new_size);
    
    if (dif_size ==  0)
    {
        /* nothing to do */
        sei(old_int);
        return;
    }

    slots[i].size = new_size;
    slots[i].payload_size = new_frame_size;
    ((mlv_vidf_hdr_t*)slots[i].ptr)->blockSize
        = slots[i].size;

    const int cap =   /* the next slot was already taken by vsync but not compressed yet */
        mlvl_linkcap && (i+1 < total_slot_count) && slots[i+1].status == SLOT_CAPTURING && slots[i+1].size == max_frame_size;

    int linked =
        (i+1 < total_slot_count) &&
        (slots[i+1].status == SLOT_FREE || slots[i+1].status == SLOT_RESERVED || cap) &&
        (slots[i+1].ptr == slots[i].ptr + old_size);

    if (linked)
    {
        if (cap)   /* the VIDF header (64 B, written in vsync) moves with the pointer; the target lies lower => ascending copy */
        {
            volatile uint32_t * src = (volatile uint32_t *) slots[i+1].ptr;
            volatile uint32_t * dst = (volatile uint32_t *) (slots[i+1].ptr - dif_size);
            for (int k = 0; k < VIDF_HDR_SIZE / 4; k++) dst[k] = src[k];
            mlvl_linkcap_n++;
        }

        /* adjust the next slot from the same chunk (increase its size) */
        slots[i+1].ptr  -= dif_size;
        slots[i+1].size += dif_size;
        
        /* if it's big enough, mark it as available */
        if (slots[i+1].size >= max_frame_size)
        {
            if (slots[i+1].status == SLOT_RESERVED)
            {
                //printf("Slot %d becomes available (%d >= %d).\n", i, slots[i+1].size, max_frame_size);
                slots[i+1].status = SLOT_FREE;
                valid_slot_count++;
            }
            else
            {
                /* existing free slots will get shifted, without changing their size */
                ASSERT(slots[i+1].size - dif_size == max_frame_size);
                ASSERT(slots[i+1].status == SLOT_FREE || (cap && slots[i+1].status == SLOT_CAPTURING));   /* cap: the next slot may still be CAPTURING */
            }
            shrink_slot(i+1, max_frame_size - VIDF_HDR_SIZE - 4);
            ASSERT(slots[i+1].size == max_frame_size);
        }
        if (cap) frame_add_checks(i+1);   /* guards at the new place only after the size is adjusted (the old ones lie in the data of the next slot) */
    }

    sei(old_int);
}

static NO_THREAD_SAFETY_ANALYSIS    /* fixme */
void free_slot(int slot_index)
{
    /* this is called from both vsync and raw_rec_task */
    uint32_t old_int = cli();

    int i = slot_index;

    slots[i].status = SLOT_RESERVED;
    valid_slot_count--;

    if (slots[i].size == max_frame_size)
    {
        slots[i].status = SLOT_FREE;
        valid_slot_count++;
        sei(old_int);
        return;
    }

    ASSERT(slots[i].size < max_frame_size);

    /* re-allocate all reserved slots from this chunk to full frames */
    /* the remaining reserved slots will be moved at the end */

    /* find first slot from this chunk */
    while ((i-1 >= 0) &&
           (slots[i-1].status == SLOT_FREE || slots[i-1].status == SLOT_RESERVED) &&
           (slots[i].group_end == slots[i-1].group_end))
    {
        i--;
    }
    int start = i;

    /* find last slot from this chunk */
    i = slot_index;
    while ((i+1 < total_slot_count) &&
           (slots[i+1].status == SLOT_FREE || slots[i+1].status == SLOT_RESERVED) &&
           (slots[i+1].group_end == slots[i].group_end))
    {
        i++;
    }
    int end = i;

    //printf("Reallocating slots %d...%d.\n", start, end);
    /* Take everything between the neighbours in use, not only the sum of the slot sizes: a frame that shrinks when the next slot is in use
     * or does not exist (last slot of the group) leaves a hole after it. Without this the hole was lost for the rest of the clip; with small
     * frames (8 bit) the memory ran out and REC stopped although the cards were idle. */
    void * start_ptr = (start > 0 && slots[start-1].group_end == slots[start].group_end) ? slots[start-1].ptr + slots[start-1].size : slots[start].ptr;
    void * end_ptr = (end + 1 < total_slot_count && slots[end+1].group_end == slots[end].group_end) ? slots[end+1].ptr : slots[end].group_end;
    void * ptr = start_ptr;
    for (i = start; i <= end; i++)
    {
        slots[i].ptr = ptr;
        
        if (slots[i].status == SLOT_FREE)
        {
            valid_slot_count--;
        }

        if (ptr + max_frame_size <= end_ptr)
        {
            slots[i].status = SLOT_FREE;
            slots[i].size = max_frame_size;
            valid_slot_count++;
        }
        else
        {
            /* first reserved slot will have non-zero size */
            /* all others 0 */
            slots[i].status = SLOT_RESERVED;
            slots[i].size = end_ptr - ptr;
            ASSERT(slots[i].size < max_frame_size);
        }
        ptr += slots[i].size;
    }

    sei(old_int);
}

static REQUIRES(LiveViewTask)
void FAST pre_record_discard_frame()
{
    /* discard old frames */
    /* also adjust frame_count so all frames start from 1,
     * just like the rest of the code assumes */

    for (int i = 0; i < total_slot_count; i++)
    {
        /* at the moment of this call, there should be no slots in progress */
        ASSERT(slots[i].status != SLOT_CAPTURING);

        /* first frame is "pre_record_first_frame" */
        if (slots[i].status == SLOT_FULL)
        {
            if (slots[i].frame_number == pre_record_first_frame)
            {
                free_slot(i);
                frame_count--;
            }
            else if (slots[i].frame_number > pre_record_first_frame)
            {
                slots[i].frame_number--;
                ((mlv_vidf_hdr_t*)slots[i].ptr)->frameNumber
                    = slots[i].frame_number - 1;
            }
        }
    }
}

static REQUIRES(LiveViewTask)
void FAST pre_record_queue_frames()
{
    /* queue all captured frames for writing */
    /* (they are numbered from 1 to frame_count-1; frame 0 is skipped) */
    /* they are not ordered, which complicates things a bit */
    printf("Pre-rec: queueing frames %d to %d.\n", pre_record_first_frame, frame_count-1);

    int i = 0;
    for (int current_frame = pre_record_first_frame; current_frame < frame_count; current_frame++)
    {
        /* consecutive frames tend to be grouped, 
         * so this loop will not run every time */
        while (slots[i].status != SLOT_FULL || slots[i].frame_number != current_frame)
        {
            INC_MOD(i, total_slot_count);
        }
        
        writing_queue[writing_queue_tail] = i;
        INC_MOD(writing_queue_tail, COUNT(writing_queue));
        INC_MOD(i, total_slot_count);
    }
}

static REQUIRES(LiveViewTask)
void pre_record_discard_frame_if_no_free_slots()
{
    for (int i = 0; i < total_slot_count; i++)
    {
        if (slots[i].status == SLOT_FREE)
        {
            return;
        }
    }

    pre_record_discard_frame();
}

static REQUIRES(LiveViewTask)
void FAST pre_record_vsync_step()
{
    if (raw_recording_state == RAW_RECORDING)
    {
        if (!pre_record_triggered)
        {
            /* return to pre-recording state */
            pre_record_first_frame = frame_count;
            raw_recording_state = RAW_PRE_RECORDING;
            printf("Pre-rec: back to pre-recording (frame %d).\n", pre_record_first_frame);
            /* fall through the next block */
        }
    }

    if (raw_recording_state == RAW_PRE_RECORDING)
    {
        ASSERT(pre_record_num_frames);

        if (!pre_record_first_frame)
        {
            /* start pre-recording (first attempt) */
            pre_record_first_frame = frame_count;
            printf("Pre-rec: starting from frame %d.\n", pre_record_first_frame);
        }

        if (pre_record_triggered)
        {
            /* make sure we have a free slot, no matter what */
            pre_record_discard_frame_if_no_free_slots();

            pre_record_queue_frames();
    
            if (rec_trigger != REC_TRIGGER_HALFSHUTTER_PRE_ONLY)
            {
                /* done, from now on we can just record normally */
                raw_recording_state = RAW_RECORDING;
            }
            else
            {
                /* do not resume recording; just start a new pre-recording "session" */
                /* trick to allow reusing all frames for pre-recording */
                pre_record_triggered = 0;
                pre_record_first_frame = frame_count;
            }
        }
        else if (pre_recording_buffer_full())
        {
            pre_record_discard_frame();
        }
    }
}

#define FRAME_SENTINEL 0xA5A5A5A5 /* for double-checking EDMAC operations */

static REQUIRES(LiveViewTask)
void frame_add_checks(int slot_index)
{
    ASSERT(slots[slot_index].ptr);
    void* ptr = slots[slot_index].ptr + VIDF_HDR_SIZE;
    uint32_t edmac_size = (slots[slot_index].payload_size + 3) & ~3;
    uint32_t* frame_end = ptr + edmac_size - 4;
    uint32_t* after_frame = ptr + edmac_size;
    uint32_t* last_valid = slots[slot_index].ptr + slots[slot_index].size - 4;
    ASSERT(after_frame <= last_valid);
    *(volatile uint32_t*) frame_end = FRAME_SENTINEL; /* this will be overwritten by EDMAC */
    *(volatile uint32_t*) after_frame = FRAME_SENTINEL; /* this shalt not be overwritten */
}

static void frame_fake_edmac_check(int slot_index)
{
    ASSERT(slots[slot_index].ptr);
    void* ptr = slots[slot_index].ptr + VIDF_HDR_SIZE;
    uint32_t edmac_size = (slots[slot_index].payload_size + 3) & ~3;
    uint32_t* after_frame = ptr + edmac_size;
    *(volatile uint32_t*) after_frame = FRAME_SENTINEL;
}

static REQUIRES(RawRecTask)
int frame_check_saved(int slot_index)
{
    ASSERT(slots[slot_index].ptr);
    void* ptr = slots[slot_index].ptr + VIDF_HDR_SIZE;
    uint32_t edmac_size = (slots[slot_index].payload_size + 3) & ~3;
    uint32_t* frame_end = ptr + edmac_size - 4;
    uint32_t* after_frame = ptr + edmac_size;
    if (*(volatile uint32_t*) after_frame != FRAME_SENTINEL)
    {
        /* EDMAC overflow */
        return -1;
    }
    
    if (*(volatile uint32_t*) frame_end == FRAME_SENTINEL)
    {
        /* frame not yet complete */
        return 0;
    }
    
    /* looks alright */
    return 1;
}

/* log EDMAC state every X microseconds */
static const int LOG_INTERVAL = 500;

static uint32_t edmac_start_clock = 0;

/* from edmac-memcpy.c */
extern uint32_t edmac_read_chan;
extern uint32_t raw_write_chan;

static uint32_t edmac_read_base;
static uint32_t edmac_wraw_base;
static uint32_t edmac_frame_duration;

static volatile uint32_t edmac_spy_active = 0;

static void FAST edmac_spy_poll(int last_expiry, void* unused)
{
    if (!edmac_spy_active)
    {
        /* finished */
        return;
    }

    /* schedule next call */
    SetHPTimerNextTick(last_expiry, LOG_INTERVAL, edmac_spy_poll, edmac_spy_poll, 0);

    /* this routine requires LCLK enabled */
    if (!(MEM(0xC0400008) & 0x2))
    {
        return;
    }

    /* both pointers are operating on raw buffer */
    /* make sure read is always in advance of write */
    uint32_t rd = MEM(edmac_read_base + 8);
    uint32_t wr = MEM(edmac_wraw_base + 8);

    /* only check when the channels are operating on raw buffer */
    uint32_t buf = (uint32_t) CACHEABLE(raw_info.buffer);
    uint32_t end = (uint32_t) CACHEABLE(raw_info.buffer) + raw_info.frame_size;
    if (rd < buf || rd > end) return;
    if (wr < buf || wr > end) return;

    /* plot the read and write pointers */
    uint32_t clock = GET_DIGIC_TIMER();
    uint32_t r_active = MEM(edmac_read_base);
    uint32_t w_active = MEM(edmac_wraw_base);
    int x  = 50 + (clock - edmac_start_clock) * 512 / edmac_frame_duration;
    if (x < 0 || x > 700) return;
    int yr = 360 - ((rd - buf) / 128) * 200 / (raw_info.frame_size / 128);
    int yw = 360 - ((wr - buf) / 128) * 200 / (raw_info.frame_size / 128);
    bmp_putpixel(x, yr, r_active ? COLOR_GREEN1 : COLOR_GRAY(50));
    bmp_putpixel(x, yw, w_active ? COLOR_RED : COLOR_BLACK);
}

static void edmac_start_spy()
{
    /* double-check whether we can use single-buffering */
    /* read from raw buffer is done on edmac_read_chan (edmac-memcpy) or 8 (5D3 lossless) */
    /* write to raw buffer is always done on raw_write_chan (EDMAC_RAW_SLURP) */
    edmac_read_base = edmac_get_base(OUTPUT_COMPRESSION ? 8 : edmac_read_chan);
    edmac_wraw_base = edmac_get_base(raw_write_chan);
    edmac_frame_duration = 1e9 / fps_get_current_x1000();
    if (show_edmac && !edmac_spy_active && !RAW_IS_IDLE)
    {
        edmac_spy_active = 1;
        SetHPTimerAfterNow(LOG_INTERVAL, edmac_spy_poll, edmac_spy_poll, 0);
    }
}

static void edmac_stop_spy()
{
    edmac_spy_active = 0;
}


static void edmac_cbr_r(void *ctx)
{
}

static void edmac_cbr_w(void *ctx)
{
    edmac_active = 0;
    edmac_copy_rectangle_adv_cleanup();
}

/* === Smaller files: Huffman table of the lossless encoder (lj92_huff.h) ===
 * At REC start (PREPARING, before the first frame) a clip gets the fixed table of its bit depth (8-12 bit, analog crop_rec or digital
 * gain path); 14 bit starts with Canon's table. Then the table follows the recorded frames (huf_rec_adapt / huf_decide in
 * compress_task). The table is written into Canon's RAM copy of ParameterTable 0x00030005 (2 x 48 B), which the encoder setup loads for
 * every frame and the encoder writes into every frame header (files stay self-describing; MLV App / mlv_dump decode every frame with its
 * own table, unit test huf_unit.py). Written only when the RAM copy equals Canon's ROM table, read back; Canon's
 * table is restored at the end of every clip (not after the power switch - nothing after it, and RAM is lost at power-off). 5D3 1.2.3 only.
 * (A table fitted to the LiveView frame before REC was archived: LiveView before REC is 14-bit - crop_rec lowers the bit depth only during
 * REC - so those tables were larger than Canon's [M FX899]; restore: git show archiv-pred-uklid-fx902:modules/mlv_lite/mlv_lite.c) */
#define HUF_RAM 0x00058558u   /* RAM copy of ParameterTable 0x00030005 (Table0, Table1 at +0x30) */
#define HUF_ROM 0xFFEA9BECu   /* Canon's table in ROM (2 x 48 B, CRC32 0x42E55C04) */
static int huf_active = 0;    /* our table is in RAM for the running clip */
/* the table follows the recorded frames (huf_rec_adapt, compress_task only; huf_ad and the RAM table change together under cli) */
#define HUF_AD_ROWS 2         /* rows sampled per recorded frame: 8 segments of 64 px each (~1000 residuals, ~0.6 ms uncached) */
#define HUF_AD_FIRST 2        /* H2F: the first decision uses 16 rows of each of the first 2 recorded frames and comes after the next one (see huf_rec_adapt) */
#define HUF_AD_N    16        /* recorded frames per decision (32 rows spread over the frame, ~16 000 residuals; 0.67 s at 24 fps) */
static volatile int huf_ad = 0;          /* adaptation armed for the running clip */
static uint8_t huf_Lc[LJH_NSYM];         /* code lengths of Canon's table (ROM) */
static uint8_t huf_Lcur[LJH_NSYM];       /* code lengths of the table in RAM */
static int huf_kind = 0;                 /* table in RAM: 0 Canon's, 1 fitted, 2 fixed */
static const ljh_table_t *huf_fx = 0;    /* fixed table of the clip's bit depth (8-12 bit) or 0 */
static uint32_t huf_ah[16], huf_afr = 0, huf_arow = 0;   /* histogram collected over the recorded frames, frames, next row */

/* bit depth reduction of the clip: digital gain (mlv_lite) or analog (crop_rec Bit depth with a Crop mood preset) */
static void huf_path(int *path, int *depth)
{
    static const uint8_t analog[5] = { 14, 8, 9, 10, 12 };   /* crop_rec bitdepth 0..4 */
    if (BPP_D < 14) { *path = LJH_PATH_LD; *depth = BPP_D; return; }
    if (crop_preset_index && bitdepth >= 1 && bitdepth <= 4) { *path = LJH_PATH_LA; *depth = analog[bitdepth]; return; }
    *path = 0; *depth = 14;
}

/* REC start (thread 0, PREPARING, settings_sem held, buffers set up): the start table of the clip */
static void huf_rec_start(void)
{
    huf_active = 0;
    huf_ad = 0;
    for (int k = 1; k < (int)COUNT(mlvl_huf); k++) mlvl_huf[k] = 0;
    if (!mlvl_huff) return;
    mlvl_huf[0]++;
    const uint32_t t0 = (uint32_t)get_us_clock();
    uint8_t *ram = (uint8_t *)HUF_RAM;
    const uint8_t *rom = (const uint8_t *)HUF_ROM;
    static uint8_t img[48];
    uint8_t Lc[LJH_NSYM];
    uint32_t why = 0;
    int path = 0, depth = 14;
    huf_path(&path, &depth);
    mlvl_huf[3] = (uint32_t)(path << 8 | depth);
    mlvl_huf[14] = 2u;   /* table following the recorded frames (the former mode 2; log field kept) */
    if (!cam_5d3_123) why |= 256;
    if (output_format < OUTPUT_14BIT_LOSSLESS) why |= 4;
    if (!why && memcmp(ram, rom, 96)) why |= 1;
    if (!why && ljh_lengths_of(rom, rom + 16, Lc)) why |= 64;
    if (mlvl_rx > 0 && mlvl_ry > 0) mlvl_huf[6] = (uint32_t)((uint64_t)max_frame_size_base * 800u / ((uint64_t)mlvl_rx * (uint64_t)mlvl_ry));   /* slot without the K163 margin in bit/px x100 (log; table thresholds below) */
    if (why) { mlvl_huf[2] = why; mlvl_huf[8] = (uint32_t)get_us_clock() - t0; return; }

    const ljh_table_t *best = (path && depth >= 8 && depth <= 12) ? ljh_fixed_for(path, depth) : 0;
    const int kind = best ? 2 : 0;
    if (!path) why |= 1024;   /* 14 bit: starts with Canon's table (a fixed 14-bit table is not better) */
    else if (!best) why |= 512;
    if (best && !ljh_shape_ok(best)) why |= 64;
    if (!why && best)
    {
        memset(img, 0, sizeof(img));
        memcpy(img, best->bits, 16);
        memcpy(img + 16, best->vals, LJH_NSYM);
        memcpy(ram, img, 48);
        memcpy(ram + 48, img, 48);
        sync_caches();
        if (memcmp(ram, img, 48) || memcmp(ram + 48, img, 48))
        {
            memcpy(ram, rom, 96); sync_caches();
            why |= 128;
        }
        else
        {
            uint32_t sum = 0;
            for (int i = 0; i < 31; i++) sum = sum * 31u + img[i];
            mlvl_huf[13] = sum;
            mlvl_huf[1] = (uint32_t)kind;
            huf_active = 1;
        }
    }
    if (!(why & (64u | 128u)))   /* from now on compress_task lets the table follow the recorded frames */
    {
        memcpy(huf_Lc, Lc, LJH_NSYM);
        if (huf_active && best) ljh_lengths_of(best->bits, best->vals, huf_Lcur);
        else memcpy(huf_Lcur, Lc, LJH_NSYM);
        huf_kind = huf_active ? kind : 0;
        huf_fx = (path && depth >= 8 && depth <= 12) ? ljh_fixed_for(path, depth) : 0;
        memset(huf_ah, 0, sizeof(huf_ah)); huf_afr = 0; huf_arow = 0;
        mlvl_huf[21] = 1u << huf_kind; mlvl_huf[23] = (uint32_t)huf_kind;
        huf_ad = 1;
    }
    mlvl_huf[2] = why;
    mlvl_huf[8] = (uint32_t)get_us_clock() - t0;
}

/* compress_task between two frames: put a table into Canon's RAM copy (t = 0: Canon's table); 1 = written and read back */
static int huf_put(const ljh_table_t *t)
{
    static uint8_t img[96];
    uint8_t *ram = (uint8_t *)HUF_RAM;
    const uint8_t *rom = (const uint8_t *)HUF_ROM;
    if (t) { memset(img, 0, sizeof(img)); memcpy(img, t->bits, 16); memcpy(img + 16, t->vals, LJH_NSYM); memcpy(img + 48, img, 48); }
    else memcpy(img, rom, 96);
    int o = cli();
    const int armed = huf_ad;   /* huf_rec_end clears it under cli before it restores Canon's table => no write after the end of the clip */
    if (armed) { memcpy(ram, img, 96); huf_active = 1; }
    sei(o);
    if (!armed) return 0;
    sync_caches();
    if (!memcmp(ram, img, 96))
    {
        uint32_t sum = 0;
        for (int i = 0; i < 31; i++) sum = sum * 31u + img[i];
        mlvl_huf[13] = sum;
        return 1;
    }
    o = cli(); huf_ad = 0; memcpy(ram, rom, 96); sei(o);   /* read-back differs: Canon's table, no more changes in this clip */
    sync_caches();
    mlvl_huf[2] |= 128u;
    return 0;
}

/* residuals of 8 segments of 64 px of one row of a recorded frame (predictor 1 = the sample two to the left; 2 samples per segment skipped) */
static void huf_row_hist(const uint8_t *row, int x0, int W, uint32_t *h)
{
    const int nb = W / 8;
    if (nb < 8) return;
    for (int j = 0; j < 8; j++)
    {
        int b0 = (2 * j + 1) * nb / 16 - 4;
        if (b0 < 0) b0 = 0;
        if (b0 > nb - 8) b0 = nb - 8;
        const struct raw_pixblock *b = (const struct raw_pixblock *)row + x0 / 8 + b0;
        int p1 = -1, p2 = -1;
        for (int bx = 0; bx < 8; bx++, b++)
        {
            const int v[8] = { b->a, b->b_lo | (b->b_hi << 12), b->c_lo | (b->c_hi << 10), b->d_lo | (b->d_hi << 8),
                               b->e_lo | (b->e_hi << 6), b->f_lo | (b->f_hi << 4), b->g_lo | (b->g_hi << 2), b->h };
            for (int i = 0; i < 8; i++)
            {
                if (p2 >= 0) h[ljh_ssss(v[i] - p2)]++;
                p2 = p1; p1 = v[i];
            }
        }
    }
}

/* every HUF_AD_N recorded frames (and after frame HUF_AD_FIRST + 1): the best of Canon's / fixed / fitted table for the histogram of these frames.
 * The fitted table is built from 8 parts of the histogram + 1 part of the same residuals one category wider (twice the noise), so a
 * noisier or more detailed scene until the next decision costs less (offline krok6: <= 1 % of the gain). It is used only when it is
 * >= 1 % smaller than both Canon's and the fixed table; a switch needs >= 2 % against the table in use (or the table in use larger
 * than Canon's); a table other than Canon's must keep the estimate <= 70 % and the wider histogram <= 80 % of the slot. */
static void huf_decide(void)
{
    static uint32_t hb[16], hs[16];
    static ljh_table_t fit;
    static uint8_t Lb[LJH_NSYM], Lf[LJH_NSYM];
    uint32_t n = 0;
    for (int s = 0; s < LJH_NSYM; s++) n += huf_ah[s];
    mlvl_huf[17]++; mlvl_huf[22] = n;
    if (n < 4000) { memset(huf_ah, 0, sizeof(huf_ah)); return; }
    for (int s = 0; s < LJH_NSYM; s++) hs[s] = s ? huf_ah[s - 1] : 0;
    hs[LJH_NSYM - 1] += huf_ah[LJH_NSYM - 1];
    for (int s = 0; s < 16; s++) hb[s] = s < LJH_NSYM ? 8u * huf_ah[s] + hs[s] : 0;
    ljh_lengths(hb, Lb);
    ljh_table_from_lengths(Lb, &fit);
    const int fit_ok = ljh_shape_ok(&fit) && !ljh_lengths_of(fit.bits, fit.vals, Lb);
    const uint64_t c5 = ljh_cost(huf_ah, huf_Lc);
    uint64_t cc = ljh_cost(huf_ah, huf_Lcur);
    const uint64_t cfx = (huf_fx && !ljh_lengths_of(huf_fx->bits, huf_fx->vals, Lf)) ? ljh_cost(huf_ah, Lf) : 0;
    const uint64_t cfit = fit_ok ? ljh_cost(huf_ah, Lb) : 0;
    int kind = 0;
    uint64_t cn = c5;
    const uint8_t *Ln = huf_Lc;
    const ljh_table_t *tn = 0;
    if (cfx && cfx < cn) { kind = 2; cn = cfx; Ln = Lf; tn = huf_fx; }
    if (cfit && cfit * 100u < cn * 99u) { kind = 1; cn = cfit; Ln = Lb; tn = &fit; }
    mlvl_huf[24] = cfx && c5 ? (uint32_t)(cfx * 1000u / c5) : 0;
    mlvl_huf[25] = cfit && c5 ? (uint32_t)(cfit * 1000u / c5) : 0;
    const uint32_t slot100 = mlvl_huf[6];
    if (kind && slot100 && ((uint32_t)(cn * 100u / n) * 10u > slot100 * 7u || (uint32_t)(ljh_cost(hs, Ln) * 100u / n) * 10u > slot100 * 8u))
    {
        kind = 0; cn = c5; Ln = huf_Lc; tn = 0;
    }
    if (memcmp(Ln, huf_Lcur, LJH_NSYM) && (cn * 100u <= cc * 98u || cc > c5) && huf_put(tn))
    {
        huf_kind = kind;
        memcpy(huf_Lcur, Ln, LJH_NSYM);
        cc = cn;
        mlvl_huf[18]++;
        mlvl_huf[21] |= 1u << kind;
    }
    mlvl_huf[4] = c5 ? (uint32_t)(cc * 1000u / c5) : 0;
    mlvl_huf[5] = (uint32_t)(cc * 100u / n);
    mlvl_huf[23] = (uint32_t)huf_kind;
    memset(huf_ah, 0, sizeof(huf_ah));
}

/* compress_task after every recorded frame (priority already back to normal): 2 rows of the frame just compressed into the
 * histogram, a decision every HUF_AD_N frames. The first HUF_AD_FIRST frames of the clip give 32 rows together and the first decision
 * comes after the next frame, so the clip leaves the start table after 3 frames instead of 16 (FX903 [M]: the clip average = 16 frames of the start table
 * + the rest of the chosen one, e.g. 8 bit (16 x 574 + 189 x 432) / 205 = 443 vs 441 measured, ISO 6400 1010 vs 1010 - larger than Canon's
 * only because of the start). A recorded frame above 70 % of the slot with our table => Canon's table from the next
 * frame and no more changes in this clip. The frames carry their table in the header, so a change between two frames is valid.
 * H2F: this work must end before the next STOP; what is left waits behind Evf and delays the next compression. All 32 rows of the 1st frame
 * + the decision took 10.6-10.9 ms, the next compression started 7.8-8.3 ms after the STOP and ended just at the following one: 4K 2.71
 * Preview Full lost one preview frame at the REC start [M RC1, 2 x RC2L]. 16 rows alone fit, a decision with 2 rows fits, 16 rows + the
 * decision do not (start 8.0 ms) [M RC2M] => rows and the first decision never in the same frame. */
static void huf_rec_adapt(const void *buf, int size)
{
    if (!huf_ad) return;
    if ((&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested) { huf_ad = 0; return; }   /* nothing after the power switch */
    const uint32_t t0 = (uint32_t)get_us_clock();
    if (huf_kind && size > 0 && (uint64_t)size * 10u > (uint64_t)max_frame_size_base * 7u)   /* K163: base slot (the 14-bit margin does not move the threshold) */
    {
        if (huf_put(0)) { huf_kind = 0; memcpy(huf_Lcur, huf_Lc, LJH_NSYM); mlvl_huf[23] = 0; }
        mlvl_huf[19]++;
        huf_ad = 0;
        return;
    }
    const int x0 = mlvl_sx, y0 = mlvl_sy, W = mlvl_rx, H = mlvl_ry;
    if (!buf || W < 64 || H < 64 || raw_info.pitch <= 0 || x0 < 0 || y0 < 0 || x0 + W > raw_info.width || y0 + H > raw_info.height) return;
    const uint8_t *b = (const uint8_t *)UNCACHEABLE(buf);
    const int rows = huf_afr < HUF_AD_FIRST ? HUF_AD_N * HUF_AD_ROWS / HUF_AD_FIRST : huf_afr == HUF_AD_FIRST ? 0 : HUF_AD_ROWS;
    for (int r = 0; r < rows; r++)
    {
        const uint32_t k = huf_arow++;
        huf_row_hist(b + (uint32_t)(y0 + (2 * (int)(k & 31u) + 1) * H / 64) * (uint32_t)raw_info.pitch, x0, W, huf_ah);
    }
    huf_afr++;
    if (huf_afr == HUF_AD_FIRST + 1 || huf_afr % HUF_AD_N == 0) huf_decide();
    const uint32_t dt = (uint32_t)get_us_clock() - t0;
    if (dt > mlvl_huf[20]) mlvl_huf[20] = dt;
}

/* end of a clip (thread 0, cleanup): Canon's table back */
static void huf_rec_end(void)
{
    { int o = cli(); huf_ad = 0; sei(o); }   /* compress_task writes no table after this */
    if (!huf_active) return;
    huf_active = 0;
    if ((&lvfix_pwr_ev && lvfix_pwr_ev) || ml_shutdown_requested) { mlvl_huf[12] = 3; return; }   /* nothing after the power switch */
    uint8_t *ram = (uint8_t *)HUF_RAM;
    const uint8_t *rom = (const uint8_t *)HUF_ROM;
    memcpy(ram, rom, 96);
    sync_caches();
    mlvl_huf[12] = memcmp(ram, rom, 96) ? 2u : 1u;
}

static MENU_UPDATE_FUNC(huf_menu_update)
{
    if (!cam_5d3_123) { MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Not available on this camera."); return; }
    if (output_format < OUTPUT_14BIT_LOSSLESS) { MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Only with a lossless Data format."); return; }
    if (mlvl_huff && (mlvl_huf[1] || mlvl_huf[18]) && mlvl_huf[4] && mlvl_huf[4] < 1000)
        MENU_SET_WARNING(MENU_WARN_INFO, "Last clip: frames about %d percent smaller.", (int)(1000 - mlvl_huf[4] + 5) / 10);
}

static void compress_task()
{
    ASSERT(compress_mq == 0);
    compress_mq = msg_queue_create("compress_mq", 10);
    ASSERT(compress_mq);

    /* fixme: setting size 0x41a100, 0x41a200 or nearby value results in lockup, why?! */
    /* fixme: will overflow if the input data is not a valid image */

    /* run forever */
    while (1)
    {
        uint32_t msg;
        msg_queue_receive(compress_mq, (struct event**)&msg, 0);

        if (msg == (uint32_t) INT_MAX)
        {
            /* start recording */
            for (int k = 0; k < 4; k++) mlvl_cpb[k] = 0;   /* compress_task priority counters: per clip */
            for (int k = 0; k < 7; k++) mlvl_splt[k] = 0;
            for (int k = 0; k < 96; k++) mlvl_cerr[k] = 0;

            if (OUTPUT_COMPRESSION == 0)
            {
                /* get exclusive access to our edmac channels */
                edmac_memcpy_res_lock();
                printf("EDMAC copy resources locked.\n");
            }

            edmac_start_spy();

            continue;
        }

        if (msg == (uint32_t) INT_MIN)
        {
            /* stop_recording */

            if (OUTPUT_COMPRESSION == 0)
            {
                /* exclusive edmac access no longer needed */
                edmac_memcpy_res_unlock();
                printf("EDMAC copy resources unlocked.\n");
            }

            edmac_stop_spy();

            continue;
        }

        int slot_index = msg & 0xFFFF;
        int fullsize_index = msg >> 16;

        /* we must receive a slot marked as "capturing in progress" */
        ASSERT(slots[slot_index].status == SLOT_CAPTURING);
        ASSERT(slots[slot_index].ptr);

        void* out_ptr = slots[slot_index].ptr + VIDF_HDR_SIZE;
        void* fullSizeBuffer = fullsize_buffers[fullsize_index];

        edmac_start_clock = GET_DIGIC_TIMER();

        if (OUTPUT_COMPRESSION)
        {
            /* PackMem appears to require stricter memory alignment */
            ASSERT(((uint32_t)out_ptr & 0x3F) == 0);
            ASSERT((max_frame_size & 0xFFF) == 0);
            struct memSuite * outSuite = CreateMemorySuite(out_ptr, max_frame_size, 0);
            ASSERT(outSuite);

            ttl_split = 0;
            if (!RAW_IS_IDLE) {
                const int bp = lvfix_ttl_prio();   /* compress_task above Evf only until TTL_Start */
                if (bp) { mlvl_cpb[4] = current_task->run_prio; if (!cprio_ctp(bp)) { cprio_up = 1; ttl_split = 1; mlvl_cpb[0]++; mlvl_cpb[5] = current_task->run_prio; cprio_val = (uint32_t)current_task->run_prio; } }
                lvfix_ttl_wait(8);   /* during REC wait for the preview RD pass, deadline 8 ms -- recording has priority */
                lvfix_ttlm_pre();   /* lvfix: TTL vs STOP timing measurement */
            }
            if ((mlvl_split & 8) && !RAW_IS_IDLE) cerr_pre(fullSizeBuffer);
            uint32_t tc0 = (uint32_t)get_us_clock();   /* T_c start */
            { int o = cli(); mlvl_ttl[0] = 1; mlvl_ttl[1] = tc0; sei(o); }   /* from now on read connection 1 belongs to TTL (the lvfix RD does not attach) */
            int compressed_size = lossless_compress_raw_rectangle(
                outSuite, fullSizeBuffer,
                raw_info.width, (skip_x + 7) & ~7, skip_y & ~1,
                res_x, res_y
            );
            if (mlvl_ttl[0]) ttl_sw_end((uint32_t)get_us_clock());
            else { const uint32_t d = (uint32_t)get_us_clock() - mlvl_splt[7]; mlvl_splt[4]++; mlvl_splt[5] += d; if (d > mlvl_splt[6]) mlvl_splt[6] = d; }   /* ended in ttl_stopped */
            if (!RAW_IS_IDLE && lossless_cbr_t && (int32_t)(lossless_cbr_t - tc0) > 0 && (int32_t)(mlvl_ttl[2] - lossless_cbr_t) >= 0) { const uint32_t d = mlvl_ttl[2] - lossless_cbr_t; mlvl_cpk[3]++; mlvl_cpk[4] += d; if (d > mlvl_cpk[5]) mlvl_cpk[5] = d; if (d > 1000u) mlvl_cpk[6]++; }   /* compression end: software return minus hardware completion (lossless_cbr_t) */
            mlvl_tc_note(mlvl_ttl[2] - tc0, compressed_size);   /* T_c up to the end of compression, taken before cprio_restore: restoring the priority lets Evf run and the measurement would include it (36.2 vs 33.3 ms measured) */
            if (!RAW_IS_IDLE && compressed_size > 0 && (uint32_t)compressed_size > mlvl_bst[21]) mlvl_bst[21] = (uint32_t)compressed_size;   /* buffer telemetry: largest frame of the clip */
            if (!RAW_IS_IDLE && compressed_size > 0)   /* Smaller files telemetry (also with the option OFF = comparison) */
            {
                mlvl_huf[9]++; mlvl_huf[10] += (uint32_t)compressed_size >> 10;
                if ((uint32_t)compressed_size > mlvl_huf[11]) mlvl_huf[11] = (uint32_t)compressed_size;
                huf_rec_adapt(fullSizeBuffer, compressed_size);   /* Smaller files: the table follows the recorded frames */
            }
            lvfix_ttlm_post(mlvl_ttl[2], compressed_size);   /* lvfix: TTL vs STOP timing measurement */

            if (!RAW_IS_IDLE && (compressed_size < 0 || mlvl_cerr[0])) cerr_note(compressed_size, tc0, fullSizeBuffer, out_ptr, fullsize_index);

            /* only report compression errors while recording
             * some of them appear during video mode switches
             * unlikely to cause actual trouble - silence them for now */
            if (compressed_size < 0 && !RAW_IS_IDLE)
            {
                /* lvfix: recoverable -- the frame shrinks to an empty header (shrink_slot below), REC goes on; counted in mlvl_tc[14].
                 * ASSERT(0) here would write ASSERTnn.LOG to the card during REC (FIO from the debug task) and show the console. */
                printf("Compression error %d at frame %d\n", compressed_size, frame_count-1);
                /* the frame is lost (empty header in the file); 3 in a row = frames do not fit the slot (-3: output overflow)
                 * => stop REC with a message instead of recording a clip of empty frames. mlvl_tc[15] = errors in a row. */
                if (++mlvl_tc[15] >= 3 && !buffer_full) { cerr_stop = 1; buffer_full = 1; }
            }
            else if (compressed_size > 0) mlvl_tc[15] = 0;

            DeleteMemorySuite(outSuite);

            if (1)
            {
                /* K163: a real 14-bit frame larger than uncompressed is valid (bright noise, Canon table T5) and its slot has the margin
                 * for it - the former check "compressed >= uncompressed => corrupted frame, ASSERT" is gone; the slot limit stays. */
                if (compressed_size > max_frame_size - VIDF_HDR_SIZE - 4)
                {
                    printf("Compressed size too high - too much detail or noise?\n");
                    printf("Consider using uncompressed 10/12-bit.");
                    buffer_full = 1;
                    ASSERT(0);
                }

                /* resize frame slots on the fly, to compressed size */
                if (!RAW_IS_IDLE)
                {
                    shrink_slot(slot_index, MIN(compressed_size, max_frame_size - VIDF_HDR_SIZE - 4));
                    /* a lost frame (error < 0) becomes a NULL block: readers skip it (a gap in frame numbers = a skipped frame),
                     * instead of a VIDF whose 448 B hold a cut LJ92 stream (FX1054: the player could not read the clip) */
                    if (compressed_size < 0) mlv_set_type((mlv_hdr_t*)slots[slot_index].ptr, "NULL");
                }
                
                /* our old EDMAC check assumes frame sizes known in advance - not the case here */
                frame_fake_edmac_check(slot_index);
            }

            if (compressed_size > 0)
            {
                measured_compression_ratio = (compressed_size/128) * 100 / (frame_size_uncompressed/128);
            }
        }
        else
        {
            edmac_active = 1;
            edmac_copy_rectangle_cbr_start(
                (void*)out_ptr, fullSizeBuffer,
                raw_info.pitch,
                (skip_x+7)/8*BPP, skip_y/2*2,
                res_x*BPP/8, 0, 0, res_x*BPP/8, res_y,
                &edmac_cbr_r, &edmac_cbr_w, NULL
            );
        }
        
        /* mark it as completed */
        slots[slot_index].status = SLOT_FULL;
    }
}

static FAST void sl1_snap(int k)   /* slot snapshot at vsync, RAM reads only */
{
    volatile uint32_t *s = mlvl_sl[k];
    for (int i = 0; i < SL1_N; i++)
        s[i] = (i < total_slot_count) ? (((uint32_t)slots[i].status & 0xFu) | ((((uint32_t)slots[i].size >> 16) & 0xFFFu) << 4) | (((uint32_t)slots[i].ptr >> 16) << 16)) : 0xFFFFFFFFu;
    s[SL1_N] = (uint32_t)total_slot_count; s[SL1_N + 1] = (uint32_t)valid_slot_count; s[SL1_N + 2] = (uint32_t)capture_slot;
}

static REQUIRES(LiveViewTask) FAST
void process_frame(int next_fullsize_buffer_pos)
{
    /* skip the first frame(s) */
    if (frame_count <= 0)
    {
        frame_count++;
        return;
    }

    /* some modules may do some specific stuff right when we started recording */
    if (frame_count == 1)
    {
        mlv_rec_call_cbr(MLV_REC_EVENT_STARTED, NULL);
    }

    /* other modules can ask for some frames to skip, e.g. for syncing audio */
    if (skip_frames > 0)
    {
        skip_frames--;
        return;
    }
    
    if (edmac_active)
    {
        /* EDMAC too slow */
        prod_note(2000, "EDMAC timeout.");
        buffer_full = 1;
        return;
    }
    
    pre_record_vsync_step();
    
    /* where to save the next frame? */
    if (!mlvl_vs[1] && !mlvl_vs[4]) sl1_snap(0);   /* slot layout before the first frame of the clip */
    capture_slot = choose_next_capture_slot(capture_slot);

    if (capture_slot < 0 && raw_recording_state == RAW_PRE_RECORDING)
    {
        /* pre-recording? we can just discard frames as needed */
        do
        {
            pre_record_discard_frame();
            capture_slot = choose_next_capture_slot();
            skipped_frames++;
        }
        while (capture_slot < 0);
        bmp_printf(FONT_MED, 50, 50, "Skipped %d frames", skipped_frames);
    }

    if (capture_slot >= 0)
    {
        /* okay */
        slots[capture_slot].frame_number = frame_count;
        slots[capture_slot].status = SLOT_CAPTURING;
        frame_add_checks(capture_slot);

        if (raw_recording_state == RAW_PRE_RECORDING)
        {
            /* pre-recording before trigger? don't queue frames for writing */
            /* (do nothing here) */
        }
        else
        {
            /* send it for saving, even if it isn't done yet */
            /* (the recording thread will wait until it's done) */
            writing_queue[writing_queue_tail] = capture_slot;
            INC_MOD(writing_queue_tail, COUNT(writing_queue));
        }
    }
    else
    {
        /* card too slow */
        if (!mlvl_vs[4]++) { mlvl_vs[5] = (uint32_t)frame_count; sl1_snap(1); }   /* slot telemetry */
        buffer_full = 1;
        return;
    }

    /* set VIDF metadata for this frame */
    vidf_hdr.frameNumber = slots[capture_slot].frame_number - 1;
    mlv_set_timestamp((mlv_hdr_t*)&vidf_hdr, mlv_start_timestamp);
    vidf_hdr.cropPosX = (skip_x + 7) & ~7;
    vidf_hdr.cropPosY = skip_y & ~1;
    vidf_hdr.panPosX = skip_x;
    vidf_hdr.panPosY = skip_y;
    *(mlv_vidf_hdr_t*)(slots[capture_slot].ptr) = vidf_hdr;

    //~ printf("saving frame %d: slot %d ptr %x\n", frame_count, capture_slot, ptr);

    /* copy current frame to our buffer and crop it to its final size */
    /* for some reason, compression cannot be started from vsync */
    /* let's delegate it to another task */
    ASSERT(compress_mq);
    msg_queue_post(compress_mq, capture_slot | (next_fullsize_buffer_pos << 16));
    mlvl_vs[1]++;   /* slot telemetry */

    /* advance to next frame */
    frame_count++;

    return;
}

static REQUIRES(LiveViewTask)
unsigned int FAST raw_rec_vsync_cbr(unsigned int unused)
{
    if (!raw_video_enabled) return 0;
    if (!compress_mq) return 0;
    if (!is_movie_mode()) return 0;

    hack_liveview_vsync();
 
    /* panning window is updated when recording, but also when not recording */
    panning_update();

    if (!RAW_IS_RECORDING) return 0;
    mlvl_vs[0]++;   /* slot telemetry */
    if (!raw_lv_settings_still_valid()) { mlvl_vs[3]++; raw_recording_state = RAW_FINISHING; return 0; }
    if (buffer_full) { mlvl_vs[2]++; return 0; }
    
    /* double-buffering */
    raw_lv_redirect_edmac(fullsize_buffers[fullsize_buffer_pos % 2]);

    /* advance to next buffer for the upcoming capture */
    int next_fullsize_buffer_pos = (fullsize_buffer_pos + 1) % 2;

    process_frame(next_fullsize_buffer_pos);

    fullsize_buffer_pos = next_fullsize_buffer_pos;

    return 0;
}

uint32_t mlvl_next_raw(void)   /* lvfix: target of the next slurp during REC (= redirect in raw_rec_vsync_cbr), 0 = ML slurps elsewhere */
{
    if (!raw_video_enabled || !compress_mq || !RAW_IS_RECORDING || buffer_full) return 0;
    return (uint32_t)CACHEABLE(fullsize_buffers[fullsize_buffer_pos % 2]);
}

static REQUIRES(LiveViewTask)
unsigned int FAST raw_rec_vsync_setparam_cbr(unsigned int unused)
{
    dg_black();
    if (use_h264_proxy() && (RAW_IS_PREPARING || RAW_IS_FINISHING))
    {
        /* blacken the H.264 frames that won't end up in the RAW clip */
        /* H.264 might contain a few more frames; important? */
        /* note: the new setting applies to next LiveView frame
         * so the first RAW frame would also end up black;
         * to skip it, we initialize frame_count with -1 */
        set_frame_shutter_timer(0);
        return CBR_RET_STOP;
    }

    return CBR_RET_CONTINUE;
}

static const char* get_cf_dcim_dir()
{
    static char dcim_dir[FIO_MAX_PATH_LENGTH];
    struct card_info * card = get_shooting_card();
    if ((is_dir("A:/") && !pref_card) || card_spanning || h264_proxy_menu) card = get_card(CARD_A);
    if (is_dir("A:/") && !card_spanning && !h264_proxy_menu && (pref_card == 1) && cam_dualcard) card = get_card(CARD_A);
    if (is_dir("B:/") && !card_spanning && !h264_proxy_menu && (pref_card == 2) && cam_dualcard) card = get_card(CARD_B);
    snprintf(dcim_dir, sizeof(dcim_dir), "%s:/DCIM/%03d%s", card->drive_letter, card->folder_number, get_dcim_dir_suffix());
    return dcim_dir;
}


/* Clip names: [0] clips named with two letters (the minute names of the hour were used up), [1] REC refused (no free name),
 * [2] names tried for the last clip, [3] letter name of the last clip (AA = 1, 0 = minute name). Read by lvtest. */
volatile uint32_t mlvl_fn[4] = { 0 };

/* Upstream tried the minute names tm_min..99 of the hour and, with all of them taken, returned the last one tried: an existing
 * clip, overwritten without a warning (more than 100 - tm_min clips in one hour). The minute names are unchanged; after them
 * come two letters (M15-19AA .. M15-19ZZ, 676 more per hour, sorted after the digits). An existing clip is never returned:
 * with no free name the result is 0 and REC is refused. */
static char* get_next_raw_movie_file_name()
{
    static char filename[100];
    static int az_key = -1, az_next = 0;   /* day * 100 + hour whose minute names were used up; next letter name to try */
    char fn[100];

    struct tm now;
    LoadCalendarFromRTC(&now);

    const int proxy = use_h264_proxy();
    const int nnum = proxy ? 100 : 100 - COERCE(now.tm_min, 0, 99);
    const int key = now.tm_mday * 100 + now.tm_hour;
    const int az0 = (key == az_key) ? az_next : 0;
    const int ntot = proxy ? nnum : nnum + 26 * 26;
    for (int number = 0; number < ntot; number++)
    {
        int az = -1;
        if (proxy)
        {
            /**
             * Try to match Canon movie file names
             * Use the file number from the H.264 card; increment if there are duplicates
             */
            snprintf(fn, sizeof(fn), "%s/%s%04d.MLV", get_cf_dcim_dir(), get_file_prefix(), MOD(get_shooting_card()->file_number + number, 10000));
        }
        else if (number < nnum)
        {
            /**
             * Get unique file names from the current date/time
             * last field gets incremented if there's another video with the same name
             */
            snprintf(fn, sizeof(fn), "%s/M%02d-%02d%02d.MLV", get_cf_dcim_dir(), now.tm_mday, now.tm_hour, now.tm_min + number);
        }
        else
        {
            az = (az0 + number - nnum) % (26 * 26);
            const char ab[3] = { (char)('A' + az / 26), (char)('A' + az % 26), 0 };
            snprintf(fn, sizeof(fn), "%s/M%02d-%02d%s.MLV", get_cf_dcim_dir(), now.tm_mday, now.tm_hour, ab);
        }

        /* already existing file? (an empty one is reused) */
        uint32_t size;
        if (FIO_GetFileSize(fn, &size) != 0 || size == 0)
        {
            mlvl_fn[2] = (uint32_t)number + 1u;
            mlvl_fn[3] = az >= 0 ? (uint32_t)az + 1u : 0u;
            if (az >= 0) { mlvl_fn[0]++; az_key = key; az_next = az + 1; }
            snprintf(filename, sizeof(filename), "%s", fn);
            return filename;
        }
    }

    mlvl_fn[1]++; mlvl_fn[2] = (uint32_t)ntot;
    return 0;
}

/* Returns output to filename_out, which should have length MAX_PATH */
static void get_next_chunk_file_name(char* base_name, int chunk, char * filename_out, int thread)
{
    /* change file extension, according to chunk number: RAW, R00, R01 and so on */
    snprintf(filename_out, MAX_PATH, "%s", base_name);
    int len = strlen(filename_out);
    snprintf(filename_out + len - 2, 3, "%02d", chunk-1);

    /* Set drive letters for card spanning */
    if (card_spanning)
    {
        switch (thread)
        {
            case 0:
                filename_out[0] = 'A';
                break;
            case 1:
                filename_out[0] = 'B';
                break;
        }
    }
}

/* this tells the audio backend that we are going to record sound */
static ml_cbr_action h264_proxy_snd_rec_cbr (const char *event, void *data)
{
    uint32_t *status = (uint32_t*)data;
    
    if (use_h264_proxy() && sound_recording_enabled_canon())
    {
        *status = 1;
        return ML_CBR_STOP;
    }
    
    return ML_CBR_CONTINUE;
}

/* clip GUID: low word from mlv_generate_guid, high word = check word of the low word (xorshift32) */
static uint64_t mlvl_file_guid(void)
{
    uint32_t lo = (uint32_t) mlv_generate_guid();
    uint32_t s = lo ^ 0x26092026;
    for (int i = 0; i < 4; i++)
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
    }
    return ((uint64_t) s << 32) | lo;
}

static REQUIRES(RawRecTask)
void init_mlv_chunk_headers(struct raw_info * raw_info)
{
    mlv_start_timestamp = mlv_set_timestamp(NULL, 0);

    uint64_t file_guid = mlvl_file_guid();

    for (int thread = 0; thread < MAX_WRITER_THREADS; ++thread)
    {
        memset(&file_hdr[thread], 0, sizeof(mlv_file_hdr_t));
        mlv_init_fileheader(&file_hdr[thread]);
        file_hdr[thread].fileGuid = file_guid;
        file_hdr[thread].fileNum = 0;
        file_hdr[thread].fileCount = 0; //autodetect
        file_hdr[thread].fileFlags = 4;
        file_hdr[thread].videoClass = MLV_VIDEO_CLASS_RAW |
            (OUTPUT_COMPRESSION ? MLV_VIDEO_CLASS_FLAG_LJ92 : 0);
        file_hdr[thread].audioClass = 0;
        file_hdr[thread].videoFrameCount = 0; //autodetect
        file_hdr[thread].audioFrameCount = 0;
        file_hdr[thread].sourceFpsNom = fps_get_current_x1000();
        file_hdr[thread].sourceFpsDenom = 1000;
    }
    memset(&rawi_hdr, 0, sizeof(mlv_rawi_hdr_t));
    mlv_set_type((mlv_hdr_t *)&rawi_hdr, "RAWI");
    mlv_set_timestamp((mlv_hdr_t *)&rawi_hdr, mlv_start_timestamp);
    rawi_hdr.blockSize = sizeof(mlv_rawi_hdr_t);
    rawi_hdr.xRes = res_x;
    rawi_hdr.yRes = res_y;
    rawi_hdr.raw_info = *raw_info;

    memset(&rawc_hdr, 0, sizeof(mlv_rawc_hdr_t));
    mlv_set_type((mlv_hdr_t *)&rawc_hdr, "RAWC");
    mlv_set_timestamp((mlv_hdr_t *)&rawc_hdr, mlv_start_timestamp);
    rawc_hdr.blockSize = sizeof(mlv_rawc_hdr_t);

    /* copy all fields from raw_capture_info */
    rawc_hdr.sensor_res_x = raw_capture_info.sensor_res_x;
    rawc_hdr.sensor_res_y = raw_capture_info.sensor_res_y;
    rawc_hdr.sensor_crop  = raw_capture_info.sensor_crop;
    rawc_hdr.reserved     = raw_capture_info.reserved;
    rawc_hdr.binning_x    = raw_capture_info.binning_x;
    rawc_hdr.skipping_x   = raw_capture_info.skipping_x;
    rawc_hdr.binning_y    = raw_capture_info.binning_y;
    rawc_hdr.skipping_y   = raw_capture_info.skipping_y;
    rawc_hdr.offset_x     = raw_capture_info.offset_x;
    rawc_hdr.offset_y     = raw_capture_info.offset_y;

    /* overwrite bpp relevant information */
    rawi_hdr.raw_info.bits_per_pixel = BPP;
    rawi_hdr.raw_info.pitch = rawi_hdr.raw_info.width * BPP / 8;

    /* scale black and white levels, minimizing the roundoff error */
    int black14 = rawi_hdr.raw_info.black_level;
    int white14 = rawi_hdr.raw_info.white_level;

    /* lvfix: the 1x3 preview outside REC does not wait for the RAW readout to finish => the buffer is shifted by the rest of
     * the previous frame => raw.c at REC start (still NOT_RECORDING) measures the black level from shifted data (2157..8108
     * instead of 2047, measured in 9/18 1x3 clips; all other modes 2047) => use the fixed 5D3 black level = raw.c BLACK_LEVEL
     * (the upstream build measures it and rounds to that value). The measured value is kept for the lvfix log. */
    mlvl_blk[0] = (uint32_t)black14;
    if ((cam_5d3_113 || cam_5d3_123) && lvfix_raw_partial()) { black14 = BLACK14_5D3; mlvl_blk[2]++; }
    mlvl_blk[1] = (uint32_t)black14;

    /* White level of the analog bit depth reduction (crop_rec Bit depth) is in 14-bit units => set it BEFORE rescaling to BPP
     * (setting it after the rescale gave uncompressed 12/10-bit clips white 16200/6000 in 12/10-bit data); with digital gain
     * (BPP_D < 14) the white level from raw.c (get_default_white_level) applies => do not overwrite it. */
    if ((cam_5d3_113 || cam_5d3_123) && crop_preset_index && BPP_D == 14)
    {
        if (OUTPUT_8BIT) white14 = 2250;
        else if (OUTPUT_9BIT) white14 = 2550;
        else if (OUTPUT_10BIT) white14 = (lens_info.raw_iso == ISO_100) ? 2840 : 2890;
        else if (OUTPUT_12BIT) white14 = 6000;
        else if (!bitdepth) white14 = 16200;
    }

    int bpp_scaling = (1 << (14 - BPP));
    rawi_hdr.raw_info.black_level = (black14 + bpp_scaling/2) / bpp_scaling;
    rawi_hdr.raw_info.white_level = (white14 + bpp_scaling/2) / bpp_scaling;
    mlvl_bits[0] = BPP; mlvl_bits[1] = BPP_D; mlvl_bits[2] = (uint32_t)bitdepth;   /* bit depth telemetry */
    mlvl_bits[3] = rawi_hdr.raw_info.white_level; mlvl_bits[4] = output_format;

/* round trip analog gain bits reduction. Only EOSM for now. Setting registry flag. Hopefully not affection output. Connected with raw_lv_settings_still_valid() in raw.c */
if (cam_5d3_113 || cam_5d3_123)
{
    /* the white level of the analog bit depth reduction is set above, before the BPP rescale */

/* Set corrected iso when selected max iso preset in crop_rec.c */
    if (lens_info.raw_iso == 0x0) 
    {
    if (isoauto == 0x1) lens_info.iso = 400;
    if (isoauto == 0x2) lens_info.iso = 800;
    if (isoauto == 0x3) lens_info.iso = 1600;
    }
}
    mlv_fill_idnt(&idnt_hdr, mlv_start_timestamp);
    mlv_fill_expo(&expo_hdr, mlv_start_timestamp);
    mlv_fill_lens(&lens_hdr, mlv_start_timestamp);
    mlv_fill_rtci(&rtci_hdr, mlv_start_timestamp);
    mlv_fill_wbal(&wbal_hdr, mlv_start_timestamp);

    /* init MLV header for each frame (VIDF) */
    memset(&vidf_hdr, 0, sizeof(mlv_vidf_hdr_t));
    mlv_set_type((mlv_hdr_t*)&vidf_hdr, "VIDF");
    vidf_hdr.blockSize  = max_frame_size;
    vidf_hdr.frameSpace = VIDF_HDR_SIZE - sizeof(mlv_vidf_hdr_t);
}

static REQUIRES(RawRecTask)
int write_mlv_chunk_headers(FILE* f, int chunk, int thread)
{
    /* looks a bit cleaner not to have several return points */
    int fail = 0;
    
    /* all chunks contain the MLVI header */
    fail |= !mlv_write_hdr(f, (mlv_hdr_t *)&file_hdr[thread]);
    
    /* only the first chunk contains this information if nothing changes */
    if(chunk == 0)
    {
        fail |= !mlv_write_hdr(f, (mlv_hdr_t *)&rawi_hdr);
        fail |= !mlv_write_hdr(f, (mlv_hdr_t *)&rawc_hdr);
        fail |= !mlv_write_hdr(f, (mlv_hdr_t *)&idnt_hdr);
        fail |= !mlv_write_hdr(f, (mlv_hdr_t *)&expo_hdr);
        fail |= !mlv_write_hdr(f, (mlv_hdr_t *)&lens_hdr);
        fail |= !mlv_write_hdr(f, (mlv_hdr_t *)&rtci_hdr);
        fail |= !mlv_write_hdr(f, (mlv_hdr_t *)&wbal_hdr);
        fail |= mlv_write_vers_blocks(f, mlv_start_timestamp);
    }
    
    /* write all queued blocks, if any */
    uint32_t msg_count = 0;
    msg_queue_count(mlv_block_queue, &msg_count);
    
    for(uint32_t msg = 0; msg < msg_count; msg++)
    {
        mlv_hdr_t *block = NULL;

        /* there is a block in the queue, try to get that block */
        if(!msg_queue_receive(mlv_block_queue, &block, 0))
        {
            fail |= !mlv_write_hdr(f, block);
            free(block);
        }
    }
    
    /* any of the above writes failed, exit */
    if(fail)
    {
        return 0;
    }
    
    int hdr_size = FIO_SeekSkipFile(f, 0, SEEK_CUR);
    
    /* insert a null block so the header size is multiple of 512 bytes */
    mlv_hdr_t nul_hdr;
    mlv_set_type(&nul_hdr, "NULL");
    int padded_size = (hdr_size + sizeof(nul_hdr) + 511) & ~511;
    nul_hdr.blockSize = padded_size - hdr_size;
    if (FIO_WriteFile(f, &nul_hdr, nul_hdr.blockSize) != (int)nul_hdr.blockSize) return 0;
    
    return padded_size;
}

static GUARDED_BY(RawRecTask) int file_size_limit = 0;         /* have we run into the 4GB limit? */
static GUARDED_BY(RawRecTask) int mlv_chunk = 0;               /* MLV chunk index from header */

/* update the frame count and close the chunk */
static REQUIRES(RawRecTask)
void finish_chunk(FILE* f, int thread)
{
    file_hdr[thread].videoFrameCount = chunk_frame_count[thread];
    
    /* call the CBRs which may update fields */
    mlv_rec_call_cbr(MLV_REC_EVENT_BLOCK, (mlv_hdr_t *)&file_hdr[thread]);
    
    FIO_SeekSkipFile(f, 0, SEEK_SET);
    FIO_WriteFile(f, &file_hdr[thread], file_hdr[thread].blockSize);
    FIO_CloseFile(f);
    chunk_frame_count[thread] = 0;
}

/* This saves a group of frames, also taking care of file splitting if required.
   Parameter num_frames is meant for counting the VIDF blocks for updating MLVI header.
 */
static REQUIRES(RawRecTask)
int write_frames(FILE** pf, void* ptr, int group_size, int num_frames, int thread)
{
    FILE* f = *pf;
    
    /* if we know there's a 4GB file size limit and we're about to exceed it, go ahead and make a new chunk */
    if (file_size_limit && written_chunk[thread] + group_size > 0xFFFFFFFF)
    {
        finish_chunk(f, thread);
        get_next_chunk_file_name(raw_movie_filename, ++mlv_chunk, chunk_filename[thread], thread);
        printf("About to reach 4GB limit.\n");
        printf("Creating new chunk: %s\n", chunk_filename[thread]);
        FILE* g = FIO_CreateFile(chunk_filename[thread]);
        if (!g) return 0;
        
        file_hdr[thread].fileNum = mlv_chunk;
        written_chunk[thread] = write_mlv_chunk_headers(g, mlv_chunk, thread);
        written_total[thread] += written_chunk[thread];
        
        if (written_chunk[thread])
        {
            printf("Success!\n");
            *pf = f = g;
        }
        else
        {
            printf("New chunk didn't work. Card full?\n");
            FIO_CloseFile(g);
            FIO_RemoveFile(chunk_filename[thread]);
            mlv_chunk--;
            return 0;
        }
    }
    
    int r = FIO_WriteFile(f, ptr, group_size);

    if (r != group_size) /* 4GB limit or card full? */
    {
        printf("Write error.\n");
        
        /* failed, but not at 4GB limit, card must be full */
        if (written_chunk[thread] + group_size < 0xFFFFFFFF)
        {
            printf("Failed before 4GB limit. Card full?\n");
            /* don't try and write the remaining frames, the card is full */
            if (thread == 0)   /* the SD thread (1) does not drop its queue -- thread 0 writes it to CF at the end of the clip */
            {
                if (card_spanning) take_semaphore(queue_sem, 0);
                writing_queue_head = writing_queue_tail;
                if (card_spanning) give_semaphore(queue_sem);
            }
            return 0;
        }
        
        file_size_limit = 1;
        
        /* 5D2 does not write anything if the call failed, but 5D3 writes exactly 4294967295 */
        /* We need to write a null block to cover to the end of the file if anything was written */
        /* otherwise the file could end in the middle of a block */
        int64_t pos = FIO_SeekSkipFile(f, 0, SEEK_CUR);
        if (pos > written_chunk[thread] + 1)
        {
            printf("Covering incomplete block.\n");
            FIO_SeekSkipFile(f, written_chunk[thread], SEEK_SET);
            mlv_hdr_t nul_hdr;
            mlv_set_type(&nul_hdr, "NULL");
            nul_hdr.blockSize = MAX(sizeof(nul_hdr), pos - written_chunk[thread]);
            FIO_WriteFile(f, &nul_hdr, sizeof(nul_hdr));
        }
        
        finish_chunk(f, thread);
        /* try to create a new chunk */
        get_next_chunk_file_name(raw_movie_filename, ++mlv_chunk, chunk_filename[thread], thread);
        printf("Creating new chunk: %s\n", chunk_filename[thread]);
        FILE* g = FIO_CreateFile(chunk_filename[thread]);
        if (!g) return 0;
        
        file_hdr[thread].fileNum = mlv_chunk;
        written_chunk[thread] = write_mlv_chunk_headers(g, mlv_chunk, thread);
        written_total[thread] += written_chunk[thread];
        
        int r2 = written_chunk[thread] ? FIO_WriteFile(g, ptr, group_size) : 0;
        if (r2 == group_size) /* new chunk worked, continue with it */
        {
            printf("Success!\n");
            *pf = f = g;
            written_total[thread] += group_size;
            written_chunk[thread] += group_size;
            chunk_frame_count[thread] += num_frames;
        }
        else /* new chunk didn't work, card full */
        {
            printf("New chunk didn't work. Card full?\n");
            FIO_CloseFile(g);
            FIO_RemoveFile(chunk_filename[thread]);
            mlv_chunk--;
            return 0;
        }
    }
    else
    {
        /* all fine */
        written_total[thread] += group_size;
        written_chunk[thread] += group_size;
        chunk_frame_count[thread] += num_frames;
    }
    
    return 1;
}

extern thunk ErrCardForLVApp_handler;

/* CW1: frames handed to compress_task and not finished yet (raw_rec_task, vsync no longer adds any) */
static NO_THREAD_SAFETY_ANALYSIS
int cw_busy(void)
{
    int n = 0;
    for (int i = 0; i < total_slot_count; i++)
        if (slots[i].status == SLOT_CAPTURING && !slots[i].is_meta) n++;
    return n;
}

/* CW1 (22.12.2026): wait_lv_frames returns at once when LiveView is already off (PLAY / MENU pressed during REC), so the end of REC
 * could reach free_buffers while the encoder was still writing into a slot ([M] RC1 Stress keys: ASSERT size < max_frame_size with lv 0).
 * One frame takes < 50 ms (5.8K ~115 ms), a stuck one ends by the 1 s timeout in lossless.c; at most a few frames are queued. */
#define CW_MAX_MS 2500
static void cw_wait(void)
{
    if (!OUTPUT_COMPRESSION || !cw_busy()) return;
    const uint32_t t0 = (uint32_t)get_ms_clock();
    uint32_t d = 0;
    mlvl_cw[0]++;
    while (cw_busy() && (d = (uint32_t)get_ms_clock() - t0) < CW_MAX_MS) msleep(10);
    if (d > mlvl_cw[1]) mlvl_cw[1] = d;
    const int left = cw_busy();
    if (left) mlvl_cw[2]++;
    printf("CW1: compression at the end of REC, waited %d ms, unfinished %d, lv %d\n", (int)d, left, lv ? 1 : 0);
}

/* note: called from raw_video_rec_task */
/* vsync does not run at this time, so we can take its role momentarily */
static REQUIRES(LiveViewTask)
void init_vsync_vars()
{
    frame_count = use_h264_proxy() ? -1 : 0;    /* see setparam_cbr */
    capture_slot = -1;
    fullsize_buffer_pos = 0;
    edmac_active = 0;
    skipped_frames = 0;
}

static REQUIRES(RawRecTask) EXCLUDES(settings_sem)
void raw_video_rec_task(uint32_t thread)
{
    //~ console_show();
    /* locals */
    FILE* f = 0;
    int last_block_size = 0; /* for detecting early stops */
    int liveview_hacked = 0;
    int last_write_timestamp = 0;    /* last FIO_WriteFile call */        
    int last_processed_frame = 0;
    static int fps;

    written_total[thread] = 0; /* in bytes */
    writing_time[thread] = 0;
    idle_time[thread] = 0;
    for (int k = 0; k < 4; k++) mlvl_wr[4 * thread + k] = 0;   /* per-thread write telemetry: per clip */
    for (int k = 0; k < 16; k++) mlvl_wg[16 * thread + k] = 0;   /* write-group telemetry: per clip */
    if (!thread) mlvl_linkcap_n = 0;   /* moved CAPTURING slots: per clip */
    measured_write_speed_thread[thread] = 0;

    if (thread == 0)
    {
        /* We are main thread, so set things up... */

        /* make sure preview or raw updates are not running */
        /* (they won't start in RAW_PREPARING, but we might catch them running) */
        take_semaphore(settings_sem, 0);
        raw_recording_state = RAW_PREPARING;
        give_semaphore(settings_sem);
        if (rec_start_t) { const int32_t g = (int32_t)((uint32_t)get_ms_clock() - rec_start_t); mlvl_rsg[0] = g > 0 ? g : 0; mlvl_rsg[1] = MAX(mlvl_rsg[1], mlvl_rsg[0]); }

        for (int q = 4; q < 16; q++) if (q != 10) mlvl_tc[q] = 0;
        cerr_stop = 0;   /* lvfix: per-clip compression statistics */
        for (int q = 0; q < 6; q++) mlvl_vs[q] = 0;   /* slot telemetry: per clip */
        for (int q = 0; q < SL1_N + 3; q++) mlvl_sl[0][q] = mlvl_sl[1][q] = 0;
        mlvl_bst[2]++;   /* buffer telemetry (passive): clips since power-on */
        for (int q = 16; q < 24; q++) mlvl_bst[q] = 0;
        mlvl_bst[18] = 0xFFFFFFFFu;
        for (int q = 0; q < 16; q++) mlvl_a38[q] = 0;   /* first VIDF frameNumber mismatch: per clip */
        mlv_rec_call_cbr(MLV_REC_EVENT_PREPARING, NULL);
        if (gd1_kill_now()) { idle_globaldraw_dis(); clrscr(); gd_early = 1; }   /* overlays OFF from PREPARING */

        /* globals - updated by vsync hook */
        NO_THREAD_SAFETY_CALL(init_vsync_vars)();

        /* globals - updated by RawRecTask or shared */
        for (int t = 0; t < MAX_WRITER_THREADS; ++t) {
            chunk_frame_count[t] = 0;
        }
        mlv_chunk = 0;
        buffer_full = 0;

        /* not in 5.8K 3:2 / 5.7K 1.53: their RAW buffer cannot be allocated during a start (see raw_rec_keypress_cbr) */
        if (lv_dispsize == 10 && crop_preset_index != 12 && crop_preset_index != 13)
        {
            /* assume x10 is for focusing */
            /* todo: detect x5 preset in crop_rec? */
            set_lv_zoom(1);
        }

        /* note: rec_trigger is implemented via pre_recording */
        pre_record_triggered = !pre_record && !rec_trigger;
        pre_record_first_frame = 0;

        if (use_h264_proxy())
        {
            /* Canon's memory layout WILL change - free our buffers now */
            free_buffers();

            /* start H.264 recording */
            printf("Starting H.264...\n");
            ASSERT(!RECORDING_H264);
            movie_start();

            /* wait until our buffers are reallocated */
            while (shoot_mem_suite == 0 && srm_mem_suite == 0)
            {
                msleep(100);
            }
        }

        /* disable Canon's powersaving (30 min in LiveView) */
        powersave_prohibit();

        /* wait for two frames to be sure everything is refreshed */
        wait_lv_frames(2);
        
        /* detect raw parameters (geometry, black level etc) */
        /* 5D3: raw_update_params fails while the LiveView raw geometry is still changing ("Raw detect error" right after
         * switching to 1x3 5.7K: Crop mood restarts LV; the core retries only 3 frames) => keep retrying up to 2 s,
         * and report every attempt that was not first-time OK to the debug kit (it logs why it failed). */
        raw_set_dirty();
        int rd_ok = raw_update_params(), rd_n = 1;
        int rd_t0 = get_ms_clock();
        while (!rd_ok && lv && get_ms_clock() - rd_t0 < 2000)
        {
            msleep(100);
            raw_set_dirty();
            rd_ok = raw_update_params();
            rd_n++;
        }
        mlvl_rd2[1] = rd_ok; mlvl_rd2[2] = rd_n; mlvl_rd2[3] = get_ms_clock() - rd_t0;
        mlvl_rd2[0]++;   /* last: the kit reads [0] as "this start is complete" */
        if ((!rd_ok || rd_n > 1) && mlvl_rawdet_hook)
        {
            mlvl_rawdet_hook(rd_ok, rd_n, rd_t0);
        }
        if (!rd_ok)
        {
            prod_note(5000, "Raw detect error");
            goto cleanup;
        }

        take_semaphore(settings_sem, 0);
        update_resolution_params();
        int buf_ok = setup_buffers();
        if (!buf_ok)
        {
            /* lvfix: without memory / slots (e.g. after a mode switch right after REC) REC would run without buffers = empty clip => reallocate here */
            mlvl_mem[6]++;
            realloc_buffers();
            buf_ok = setup_buffers();
        }
        mlvl_mem[8] = shoot_mem_suite ? (uint32_t)shoot_mem_suite->size >> 20 : 0; mlvl_mem[9] = srm_mem_suite ? (uint32_t)srm_mem_suite->size >> 20 : 0;
        srm1_rec(3);   /* SRM block telemetry */
        setup_bit_depth();
        if (buf_ok) huf_rec_start();   /* Smaller files: Huffman table for this clip (before the first frame) */
        give_semaphore(settings_sem);
        if (!buf_ok)
        {
            mlvl_mem[7]++;
            prod_note(5000, "Not enough memory for recording");
            goto cleanup;
        }

        /* create output file */
        {
            char * name = get_next_raw_movie_file_name();
            if (!name)   /* never overwrite an existing clip; raw_movie_filename keeps the previous clip */
            {
                prod_note(5000, "No free clip name in this hour");
                goto cleanup;
            }
            raw_movie_filename = name;
        }
        strcpy(chunk_filename[thread], raw_movie_filename);
        f = FIO_CreateFile(raw_movie_filename);
        if (!f)
        {
            prod_note(5000, "File create error");
            goto cleanup;
        }

        /* Need to start the recording of audio before the init of the mlv chunk */
        /* 5.8K (crop_presets 12, open gate) records without sound, for stability: only mlv_snd listens to STARTING
         * (dual_iso/crop_rec/lvfix use PREPARING/STOPPED); without it mlv_snd stays IDLE => it does not lock 2 whole video
         * slots (5.8K: 2 x 32 MB out of 5, measured) and does not start ASIF or skip_frames. In the upstream build REC in this
         * Full-res LV mode stops right away. */
        if (crop_preset_index == 12) mlvl_vs[7]++;
        else mlv_rec_call_cbr(MLV_REC_EVENT_STARTING, NULL);

        init_mlv_chunk_headers(&raw_info);
        written_total[thread] = written_chunk[thread] = write_mlv_chunk_headers(f, mlv_chunk, thread);
        if (!written_chunk[thread])
        {
            prod_note(5000, "Card Full");
            goto cleanup;
        }

        if (card_spanning && sd_require)   /* the SD thread creates its chunk only after init_mlv_chunk_headers (the .M00 headers come from them) */
        {
            sd_go = 1;
            const int tw = get_ms_clock();
            while (sd_ready == 0 && get_ms_clock() - tw < 2000) msleep(10);
            if (sd_ready != 1)
            {
                sd_go = -1;
                mlvl_sdw[5]++;
                printf("SD card not ready (%d) - REC stopped\n", sd_ready);
                written_total[thread] = 0;   /* cleanup deletes this (headers only) clip on CF -- like "Card Full" */
                /* One centered message in 2 lines, width from bmp_string_width: NotifyBox is not visible in 1x1 modes and a long
                 * bmp_printf from x=30 did not fit into 720 px. */
                {   const char *l1 = "SD card not ready - REC stopped", *l2 = "Press REC again";
                    int w1 = bmp_string_width(FONT_MED, l1), w2 = bmp_string_width(FONT_MED, l2);
                    int x1 = (720 - w1) / 2, x2 = (720 - w2) / 2;
                    if (x1 < 0) x1 = 0; if (x2 < 0) x2 = 0;
                    bmp_printf(FONT_MED, x1, 110, "%s", l1);
                    bmp_printf(FONT_MED, x2, 110 + (int)fontspec_height(FONT_MED) + 4, "%s", l2); }
                beep_times(2);
                msleep(2000);
                goto cleanup;
            }
        }
        
        hack_liveview(0);
        liveview_hacked = 1;
        hack_liveview_more();

        /* try a sync beep (not very precise, but better than nothing) */
        if(sync_beep)
        {
            beep();
        }

        /* signal start of recording to the compression task */
        msg_queue_post(compress_mq, INT_MAX);
        
        /* fake recording status, to integrate with other ml stuff (e.g. hdr video */
        set_recording_custom(CUSTOM_RECORDING_RAW);
        
        fps = fps_get_current_x1000();

        /* this will enable the vsync CBR and the other task(s) */
        raw_recording_state = pre_record ? RAW_PRE_RECORDING : RAW_RECORDING;
        rec_start_t = 0;
    }
    else if (thread == 1)
    {
        /* In this case we are the SD card thread, so wait for the main one to prepare everything */
        const int req = sd_require;   /* the option as it was at REC start applies */
        while (raw_recording_state == RAW_PREPARING && !(req && sd_go))
        {
            msleep(10);
        }

        /* 5D3 fix: the main thread failed while preparing (e.g. "Raw detect error" when REC is pressed
         * again right after a clip) => no recording; do not build a chunk name from an empty base name
         * (get_next_chunk_file_name writes before the buffer when len = 0) */
        if (req ? sd_go != 1 : !RAW_IS_RECORDING) { sd_ready = -1; goto cleanup; }

        get_next_chunk_file_name(raw_movie_filename, ++mlv_chunk, chunk_filename[thread], thread);

        f = FIO_CreateFile(chunk_filename[thread]);
        if (!f)
        {
            mlvl_sdw[3]++;   /* lvfix: SD writer telemetry */
            sd_ready = -1;
            printf("SD chunk create error: %s\n", chunk_filename[thread]);
            if (!req) prod_note(5000, "File create error");
            goto cleanup;
        }

        written_total[thread] = written_chunk[thread] = write_mlv_chunk_headers(f, mlv_chunk, thread);
        if (!written_chunk[thread])   /* header not written => no SD part (otherwise the thread would write frames into a .M00 without header); cleanup deletes the file */
        {
            mlvl_sdw[4]++;
            sd_ready = -1;
            printf("SD chunk header error: %s\n", chunk_filename[thread]);
            goto cleanup;
        }
        if (req)
        {
            sd_ready = 1;
            while (raw_recording_state == RAW_PREPARING) msleep(10);
            if (!RAW_IS_RECORDING) { written_total[thread] = 0; goto cleanup; }   /* thread 0 did not start => delete the empty chunk */
        }
    }
    
    /* main recording loop */
    while (RAW_IS_RECORDING && lv)
    {
        if (buffer_full)
        {
            goto abort_and_check_early_stop;
        }

        if (thread == 0 && sd_writer_failed)   /* SD thread failed => thread 0 ends the clip (only it owns the recording state) */
        {
            goto abort;
        }
        
        if (use_h264_proxy())
        {
            if (get_shooting_card()->drive_letter[0] == raw_movie_filename[0])
            {
                /* both H.264 and RAW on the same card? */
                /* throttle the raw recording task to make sure H.264 is not starving */
                /* fixme: this is open loop */
                msleep(20);
            }

            /* fixme: not very portable */
            if (get_current_dialog_handler() == &ErrCardForLVApp_handler)
            {
                /* emergency stop - free all resources ASAP to prevent crash */
                /* the video will be incomplete */
                prod_note(5000, "Emergency Stop");
                raw_recording_state = RAW_FINISHING;
                wait_lv_frames(2);
                if (card_spanning) take_semaphore(queue_sem, 0);
                writing_queue_head = writing_queue_tail;
                if (card_spanning) give_semaphore(queue_sem);
                break;
            }
        }

        /* Take semaphore for working with writing_queue_head */
        if (card_spanning) take_semaphore(queue_sem, 0);

        int w_tail = writing_queue_tail; /* this one can be modified outside the loop, so grab it here, just in case */
        int w_head = writing_queue_head; /* this one is modified only here, but use it just for the shorter name */

        /* writing queue empty? nothing to do */ 
        if (w_head == w_tail)
        {
            if (card_spanning) give_semaphore(queue_sem);
            msleep(10);
            continue;
        }

        int first_slot = writing_queue[w_head];

        /* check whether the first frame was filled by EDMAC (it may be sent in advance) */
        /* we need at least one valid frame */
        
        if (slots[first_slot].status != SLOT_FULL)
        {
            if (card_spanning) give_semaphore(queue_sem);
            msleep(20);
            continue;
        }

        /* group items from the queue in a contiguous block - as many as we can */
        int last_grouped = w_head;
        
        int group_size = 0;
        int meta_slots = 0;
        int gwhy = 14;   /* lvfix: reason the write group ended (index into mlvl_wg) */
        for (int i = w_head; i != w_tail; INC_MOD(i, COUNT(writing_queue)))
        {
            int slot_index = writing_queue[i];

            if (slots[slot_index].status != SLOT_FULL)
            {
                /* frame not yet ready - stop here */
                ASSERT(i != w_head);
                gwhy = 12;
                break;
            }

            /* consistency checks for VIDF slots */
            if (!slots[slot_index].is_meta)
            {
                ASSERT(((mlv_vidf_hdr_t*)slots[slot_index].ptr)->blockSize == (uint32_t) slots[slot_index].size);
                {   mlv_vidf_hdr_t *vh = (mlv_vidf_hdr_t*)slots[slot_index].ptr;   /* lvfix: record the first mismatch BEFORE the ASSERT (passive) */
                    if (vh->frameNumber != (uint32_t) slots[slot_index].frame_number - 1 && !mlvl_a38[0]++) {
                        const int pi = slot_index > 0 ? slot_index - 1 : slot_index, ni = slot_index + 1 < total_slot_count ? slot_index + 1 : slot_index;
                        mlvl_a38[1] = (uint32_t)slot_index; mlvl_a38[2] = (uint32_t)slots[slot_index].ptr; mlvl_a38[3] = (uint32_t)slots[slot_index].size; mlvl_a38[4] = (uint32_t)slots[slot_index].status;
                        mlvl_a38[5] = (uint32_t)slots[slot_index].frame_number; mlvl_a38[6] = vh->frameNumber; mlvl_a38[7] = vh->blockSize; mlvl_a38[8] = (uint32_t)frame_count; mlvl_a38[9] = (uint32_t)get_ms_clock();
                        mlvl_a38[10] = (uint32_t)slots[pi].ptr; mlvl_a38[11] = (uint32_t)slots[pi].frame_number; mlvl_a38[12] = (uint32_t)slots[ni].ptr; mlvl_a38[13] = (uint32_t)slots[ni].frame_number;
                        mlvl_a38[14] = (uint32_t)fullsize_buffers[0]; mlvl_a38[15] = (uint32_t)fullsize_buffers[1];
                    }
                }
                ASSERT(((mlv_vidf_hdr_t*)slots[slot_index].ptr)->frameNumber == (uint32_t) slots[slot_index].frame_number - 1);
                
                if (OUTPUT_COMPRESSION)
                {
                    ASSERT(slots[slot_index].size < max_frame_size);
                }
            }
            else
            {
                /* count the number of slots being non-VIDF */
                meta_slots++;
            }

            /* TBH, I don't care if these are part of the same group or not,
             * as long as pointers are ordered correctly */
            if (slots[slot_index].ptr == slots[first_slot].ptr + group_size && group_size + slots[slot_index].size <= BUF1_WMAX)
                last_grouped = i;
            else
            {
                if (slots[slot_index].ptr == slots[first_slot].ptr + group_size) mlvl_bst[23]++;   /* buffer telemetry: contiguous, but at the single-write limit */
                gwhy = 13;
                break;
            }
            
            group_size += slots[slot_index].size;
        }

        /* grouped frames from w_head to last_grouped (including both ends) */
        int num_frames = MOD(last_grouped - w_head + 1, COUNT(writing_queue));

        int free_slots = count_free_slots();
        if ((uint32_t)free_slots < mlvl_bst[18]) mlvl_bst[18] = (uint32_t)free_slots;   /* buffer telemetry (passive): min. free slots per clip */

        /* if we are about to overflow, save a smaller number of frames, so they can be freed quicker */
        if (measured_write_speed_thread[thread])
        {
            /* measured_write_speed unit: 0.01 MB/s */
            /* FPS unit: 0.001 Hz */
            /* overflow time unit: 0.1 seconds */
            int overflow_time = free_slots * 1000 * 10 / fps;
            /* better underestimate write speed a little */
            int avg_frame_size = group_size / num_frames;
            int frame_limit = overflow_time * 1024 / 10 * (measured_write_speed_thread[thread] * 85 / 1000) * 1024 / avg_frame_size / 10;
            if (frame_limit >= 0 && frame_limit < num_frames)
            {
                //printf("will overflow in %d.%d seconds; writing %d/%d frames\n", overflow_time/10, overflow_time%10, frame_limit, num_frames);
                num_frames = MAX(1, frame_limit);
                mlvl_wg[16 * thread + 15]++;   /* lvfix: write-group telemetry */
            }
        }
        mlvl_wg[16 * thread + gwhy]++;   /* lvfix: write-group telemetry */
        
        int after_last_grouped = MOD(w_head + num_frames, COUNT(writing_queue));

        /* remove these frames from the queue */
        writing_queue_head = after_last_grouped;

        /* We are done with writing_queue_head */
        if (card_spanning) give_semaphore(queue_sem);

        /* write queue empty? better search for a new larger buffer */
        if (after_last_grouped == writing_queue_tail)
        {
            force_new_buffer = 1;
        }

        void* ptr = slots[first_slot].ptr;

        /* mark these frames as "writing" */
        /* also recompute group_size, as the group might be smaller than initially selected */
        group_size = 0;

        for (int i = w_head; i != after_last_grouped; INC_MOD(i, COUNT(writing_queue)))
        {
            int slot_index = writing_queue[i];

            if (OUTPUT_COMPRESSION && !slots[slot_index].is_meta)
            {
                ASSERT(slots[slot_index].size < max_frame_size);
            }

            if (slots[slot_index].status != SLOT_FULL)
            {
                // sei(old_int);
                bmp_printf(FONT_LARGE, 30, 70, "Slot check error");
                beep();
                // old_int = cli();
            }

            slots[slot_index].status = SLOT_WRITING;
            group_size += slots[slot_index].size;
        }

        int t0 = get_ms_clock();
        if (!last_write_timestamp) last_write_timestamp = t0;
        idle_time[thread] += t0 - last_write_timestamp;
        if (group_size > BUF1_WMAX) mlvl_bst[22]++;   /* buffer check: write above the CFDMA limit (must stay 0) */

        /* save a group of frames and measure execution time */
        if (thread < 2) mlvl_wbusy[thread] = 1u;   /* write_frames running (read by the lvfix STOP hook) */
        const int wok = write_frames(&f, ptr, group_size, num_frames - meta_slots, thread);
        if (thread < 2) mlvl_wbusy[thread] = 0u;   /* write_frames done */
        if (!wok)
        {
            goto abort;
        }
        
        last_write_timestamp = get_ms_clock();
        writing_time[thread] += last_write_timestamp - t0;
        if (thread < 2 && (uint32_t)(last_write_timestamp - t0) > mlvl_bst[19 + thread]) mlvl_bst[19 + thread] = (uint32_t)(last_write_timestamp - t0);   /* buffer telemetry (passive): max. CF / SD write ms */
        mlvl_wr[4 * thread] = (uint32_t)(written_total[thread] >> 10); mlvl_wr[4 * thread + 1] = (uint32_t)writing_time[thread]; mlvl_wr[4 * thread + 2] = (uint32_t)idle_time[thread]; mlvl_wr[4 * thread + 3]++;   /* lvfix: per-thread write telemetry */
        {   const int nv = num_frames - meta_slots, b = nv <= 1 ? 0 : nv >= 4 ? 3 : nv - 1;   /* lvfix: write speed by write size */
            mlvl_wg[16 * thread + b]++; mlvl_wg[16 * thread + 4 + b] += (uint32_t)group_size >> 10; mlvl_wg[16 * thread + 8 + b] += (uint32_t)(last_write_timestamp - t0); }

        /* for detecting early stops */
        last_block_size = MOD(after_last_grouped - w_head, COUNT(writing_queue));

        /* mark these frames as "free" so they can be reused */
        for (int i = w_head; i != after_last_grouped; INC_MOD(i, COUNT(writing_queue)))
        {
            if (i == writing_queue_tail)
            {
                bmp_printf( FONT_MED, 30, 110, 
                    "Queue overflow"
                );
                beep();
            }
            
            int slot_index = writing_queue[i];

            if (!slots[slot_index].is_meta)
            {
                if (frame_check_saved(slot_index) != 1)
                {
                    bmp_printf( FONT_MED, 30, 110, 
                        "Data corruption at slot %d, frame %d ", slot_index, slots[slot_index].frame_number
                    );
                    beep();
                }
                
                if (slots[slot_index].frame_number != last_processed_frame + 1)
                {
                /* 1x3 binning eosm activates this too often. Let´s erase it for now */
                 /*   bmp_printf( FONT_MED, 30, 110, 
                        "Frame order error: slot %d, frame %d, expected %d ", slot_index, slots[slot_index].frame_number, last_processed_frame + 1
                    );
                    beep(); */
                }
                last_processed_frame++;
            }
            else
            {
                slots[slot_index].is_meta = 0;
            }

            free_slot(slot_index);
        }

        /* error handling */
        if (0)
        {
abort:
            last_block_size = 0; /* ignore early stop check */
            if (thread == 1) { sd_writer_failed = 1; mlvl_sdw[6]++; break; }   /* SD thread only sets a flag; message, beep and restart come from thread 0 */

abort_and_check_early_stop:

            /* No early PauseLiveView here (upstream "faster writing" / 100D). Pausing during RECORDING cut off frame reading after
             * buffer_full (one incomplete frame + one skipped preview frame in 18/18 measured buffer_full clips; it does not reach
             * the MLV) and the LCD froze for 0.6-0.8 s. LV is paused by the common path below only after NOT_RECORDING -- same as a stop by key. */
            if (last_block_size > 3)
            {
                bmp_printf( FONT_MED, 30, 90,
                           "Early stop (%d). Should have recorded a few more frames.", last_block_size
                           );
                beep_times(last_block_size);
                if(movie_restart){
                    should_restart_recording = 1;
                }
            }
            else
            {
                bmp_printf( FONT_MED, 30, 90,
                           "Movie recording stopped automagically         "
                           );
                /* this is error beep, not audio sync beep */
                beep_times(2);
                if (cerr_stop) bmp_printf(FONT_MED, 30, 90, "Frames too large: lower Bit depth or ISO  ");
                if(movie_restart){
                    should_restart_recording = 1;
                }
            }
            break;
        }
    }

    if (thread == 0)    /* only the main thread owns the recording state and the UI lock */
    {
        /* make sure the user doesn't rush to turn off the camera or something */
        gui_uilock(UILOCK_EVERYTHING);

        {   /* buffer telemetry (passive): buffer state at the end of REC (before the queue is flushed) = state at buffer_full; RAM reads only */
            uint32_t kb = 0;
            for (int i = 0; i < total_slot_count; i++)
                if (slots[i].status == SLOT_CAPTURING || slots[i].status == SLOT_FULL || slots[i].status == SLOT_WRITING) kb += (uint32_t)slots[i].size >> 10;
            mlvl_bst[16] = (uint32_t)MOD(writing_queue_tail - writing_queue_head, COUNT(writing_queue)); mlvl_bst[17] = kb;
        }

        /* done, this will stop the vsync CBR and the copying task */
        raw_recording_state = RAW_FINISHING;
        mlv_rec_call_cbr(MLV_REC_EVENT_STOPPING, NULL);
    }

    /* wait until the other tasks calm down */
    wait_lv_frames(2);

    if (thread == 0)
    {
        /* signal end of recording to the compression task */
        msg_queue_post(compress_mq, INT_MIN);
        cw_wait();   /* before LiveView is paused and the queue flushed */

        set_recording_custom(CUSTOM_RECORDING_NOT_RECORDING);
    }

    if (!RECORDING_H264 && thread == 0)
    {
        /* faster writing speed that way */
/* seems to help 100D from going black screen */
        PauseLiveView();
    if (cam_100d) ResumeLiveView();

        /* PauseLiveView breaks UI locks - why? */
        gui_uilock(UILOCK_EVERYTHING);
    }
    
    /* write all queued blocks, if any */
    uint32_t msg_count = 0;
    if (!(thread == 1 && sd_writer_failed)) msg_queue_count(mlv_block_queue, &msg_count);   /* after an SD error thread 0 writes the blocks */
    
    for(uint32_t msg = 0; msg < msg_count; msg++)
    {
        mlv_hdr_t *block = NULL;

        /* there is a block in the queue, try to get that block */
        if(!msg_queue_receive(mlv_block_queue, &block, 0))
        {
            /* when this block will get written, call the CBR */
            mlv_rec_call_cbr(MLV_REC_EVENT_BLOCK, block);
            
            /* use the write func to write the block */
            write_frames(&f, block, block->blockSize, 0, thread);
            
            /* free the block */
            free(block);
        }
    }

    if (thread == 0)
    {
        /* write remaining frames */
        /* H.264: we will be recording black frames during this time,
        * so there shouldn't be any starving issues - at least in theory */
        for (; writing_queue_head != writing_queue_tail; INC_MOD(writing_queue_head, COUNT(writing_queue)))
        {
            bmp_printf( FONT_MED, 30, 110, 
                "Flushing buffers... %d frames left  ", MOD(writing_queue_tail - writing_queue_head, COUNT(writing_queue))
            );

            int slot_index = writing_queue[writing_queue_head];

            /* CW1: still in compression after cw_wait (stuck encoder) => not written and the slot not freed, compress_task owns it */
            if (OUTPUT_COMPRESSION && !slots[slot_index].is_meta && slots[slot_index].status == SLOT_CAPTURING)
            {
                mlvl_cw[3]++;
                last_processed_frame++;
                continue;
            }

            if (slots[slot_index].status != SLOT_FULL)
            {
                bmp_printf( FONT_MED, 30, 110, 
                    "Slot %d: frame %d not saved ", slot_index, slots[slot_index].frame_number
                );
                beep();
            }

            /* video frame consistency checks only for VIDF */
            if(!slots[slot_index].is_meta)
            {
                if (frame_check_saved(slot_index) != 1)
                {
                    bmp_printf( FONT_MED, 30, 110, 
                        "Data corruption at slot %d, frame %d ", slot_index, slots[slot_index].frame_number
                    );
                    beep();
                }

                if (slots[slot_index].frame_number != last_processed_frame + 1 && !card_spanning) /* Why does the order matter!?? */
                {
                    bmp_printf( FONT_MED, 30, 110, 
                        "Frame order error: slot %d, frame %d, expected %d ", slot_index, slots[slot_index].frame_number, last_processed_frame + 1
                    );
                    beep();
                }
                last_processed_frame++;
                
                /* if it's a VIDF, then it should be smaller than the max frame size when compression is enabled */
                if (OUTPUT_COMPRESSION)
                {
                    ASSERT(slots[slot_index].size < max_frame_size);
                }
            }
            
            slots[slot_index].status = SLOT_WRITING;
            
            if (indicator_display == INDICATOR_RAW_BUFFER) show_buffer_status();
            if (!write_frames(&f, slots[slot_index].ptr, slots[slot_index].size, slots[slot_index].is_meta ? 0 : 1, thread))
            {
                prod_note(5000, (thread == 0) ? "Card Full" : "SD Card Full");
                beep();
                break;
            }
            free_slot(slot_index);
        }
    }

    if (!written_total[thread] || !f)
    {
        bmp_printf( FONT_MED, 30, 110, 
            "Nothing saved, card full maybe."
        );
        beep_times(3);
        msleep(2000);
    }

cleanup:
    if (f) finish_chunk(f, thread);
    if (thread == 1)
    {
        /* SD writer: remove only its own empty chunk created in this run (not the main clip), then let thread 0 go on */
        if (f && !written_total[thread]) FIO_RemoveFile(chunk_filename[thread]);
        sd_writer_busy = 0;
        return;
    }
    if (f && !written_total[thread])   /* 5D3 fix: only a file created in this run - on "Raw detect error" */
    {                                   /* raw_movie_filename still holds the PREVIOUS clip */
        FIO_RemoveFile(raw_movie_filename);
        raw_movie_filename[0] = 0;
    }

    if (sd_writer_busy && !RAW_IS_PREPARING)   /* PREPARING = we failed before the SD writer started writing */
    {
        /* do not free the buffers while the SD writer may still be writing from them */
        bmp_printf(FONT_MED, 30, 110, "Finishing SD card...                ");
        for (int i = 0; i < 3000 && sd_writer_busy; i++) msleep(10);   /* max 30 s */
    }

    if (thread == 0) /* Only do this part of cleanup on main thread */
    {
        if (OUTPUT_COMPRESSION) mlvl_cw[4] += (uint32_t)cw_busy();
        take_semaphore(settings_sem, 0);
        free_buffers();
        mlvl_mem[3]++;   /* lvfix: memory telemetry */
        huf_rec_end();   /* Smaller files: Canon's table back */
        restore_bit_depth();
        give_semaphore(settings_sem);

        /* everything saved, we can unlock the buttons */
        gui_uilock(UILOCK_NONE);

        if (liveview_hacked)
        {
            hack_liveview(1);
            if (WillSuspendAeWbTask) WillSuspendAeWbTask = 0;
        }
        else if (gd_early) { idle_globaldraw_en(); gd_early = 0; }   /* error before hack_liveview (Raw detect / memory / file) */
        
        /* re-enable powersaving  */
        powersave_permit();

        if (use_h264_proxy() && RECORDING_H264 &&
            get_current_dialog_handler() != &ErrCardForLVApp_handler)
        {
            /* stop H.264 recording */
            printf("Stopping H.264...\n");
            movie_end();
            while (RECORDING_H264) msleep(100);
            printf("H.264 stopped.\n");
        }

        ResumeLiveView();
        redraw();
        raw_recording_state = RAW_IDLE;
        rec_start_t = 0;
        
        if(should_restart_recording){
            printf("Restart raw recording...\n");
            should_restart_recording = 0;
            raw_start_stop();
        }
        
        mlvl_tc[11] = (uint32_t)frame_count; mlvl_tc[12] = (uint32_t)buffer_full;   /* lvfix: per-clip statistics */
        mlv_rec_call_cbr(MLV_REC_EVENT_STOPPED, NULL);
    }
}

static REQUIRES(GuiMainTask)
void raw_start_stop()
{
    if (!RAW_IS_IDLE)
    {
        printf("Stopping raw recording...\n");
        raw_recording_state = RAW_FINISHING;
        beep();
    }
    else
    {
        printf("Starting raw recording...\n");
        sd_go = 0; sd_ready = 0; sd_writer_failed = 0;   /* reset the SD writer state */   /* before thread 0 is created (it waits on sd_ready) */
        rec_start_t = (uint32_t)get_ms_clock() | 1u;   /* from the key press, not from the first run of the task */
        /* raw_rec_task will change state to RAW_PREPARING */
        gui_stop_menu();
        task_create("raw_rec_task", 0x19, 0x1000, raw_video_rec_task, (void*)0);

        /* Create second thread for SD card with a bit less priority */
        if (card_spanning)
        {
            /* 5D3: the DryOS task table is nearly full (~101/104 at boot); if the SD writer cannot be
             * created, thread 0 records everything to CF - do not let it wait for a writer that never ran */
            sd_writer_busy = 1; mlvl_sdw[0]++;   /* lvfix: SD writer telemetry */
            void *t1 = task_create("raw_rec_task", 0x1a, 0x1000, raw_video_rec_task, (void*)1);
            if ((uint32_t)t1 < 0x10000u)
            {
                sd_writer_busy = 0;
                sd_ready = -1;   /* thread 0 (Require SD card) does not start REC */
                mlvl_sdw[1]++; mlvl_sdw[2] = (uint32_t)t1;   /* lvfix: SD writer telemetry */
                printf("SD writer not started (%x)\n", (unsigned)t1);
                if (!sd_require) NotifyBox(3000, "SD writer not started (%x) - CF only", (unsigned)t1);
            }
        }
    }
}

static MENU_UPDATE_FUNC(sd_require_update)   /* Require SD card */
{
    if (!card_spanning) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Only with Card Spanning ON.");
}

static MENU_SELECT_FUNC(raw_playback_start)
{
    if (RAW_IS_IDLE)
    {
        if (!raw_movie_filename[0])
        {
            bmp_printf(FONT_MED, 20, 50, "Please record a movie first.");
            return;
        }
        mlv_play_file(raw_movie_filename);
    }
}

static MENU_UPDATE_FUNC(raw_playback_update)
{
    if ((thunk)mlv_play_file == (thunk)ret_0)
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "You need to load the mlv_play module.");
    
    if (raw_movie_filename[0])
        MENU_SET_VALUE(raw_movie_filename + 17);
    else
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Record a video clip first.");
}

static struct menu_entry raw_video_menu[] =
    {
        {
            .name = "RAW video",
            .priv = &raw_video_enabled,
            .max = 1,
            .update = raw_main_update,
            .submenu_width = 710,
            .depends_on = DEP_LIVEVIEW | DEP_MOVIE_MODE,
            .help = "Record RAW video (MLV format).",
            .help2 = "Press LiveView to start recording.",
            .children = (struct menu_entry[]){
                {
                    .name = "Resolution",
                    .priv = &resolution_index_x,
                    .max = COUNT(resolution_presets_x) - 1,
                    .select = resolution_change_fine_value,
                    .update = resolution_update,
                    .choices = RESOLUTION_CHOICES_X,
                },
                {
                    .name = "Aspect ratio",
                    .priv = &aspect_ratio_index,
                    .max = COUNT(aspect_ratio_presets_num) - 1,
                    .update = aspect_ratio_update,
                    .choices = aspect_ratio_choices,
                },
                {.name = "Data format",
                 .priv = &output_format,
                 .max = OUTPUT_FORMAT_MAX,   /* + fixed 11/10/9/8-bit lossless */
                 .update = output_format_update,
                 .choices = CHOICES(
                     "14-bit",
                     "12-bit",
                     "10-bit",
                     "14-bit lossless",
                     "12-bit lossless",
                     "11...8-bit lossless",
                     "11-bit lossless",
                     "10-bit lossless",
                     "9-bit lossless",
                     "8-bit lossless", ),
                 .help = "Choose the output format (bit depth, compression) for the raw stream:",
                 .help2 = "14-bit: native uncompressed format used in Canon firmware.\n"
                          "12-bit: uncompressed, 2 LSB trimmed (nearly lossless on current sensor).\n"
                          "10-bit: uncompressed, 4 LSB trimmed (small loss of detail in shadows).\n"
                          "14-bit compressed with Canon's Lossless JPEG. Recommended ISO < 100.\n"
                          "Signal divided by 4 before compression. Recommended ISO 100-1600.\n"
                          "Signal divided by 8/16/32/64 before compression, depending on ISO.\n"
                          "Signal divided by 8 before compression (11-bit), fixed.\n"
                          "Signal divided by 16 before compression (10-bit), fixed.\n"
                          "Signal divided by 32 before compression (9-bit), fixed.\n"
                          "8-bit: smallest files, lowest quality, banding in shadows.\n"},
                {
                    .name = "Smaller files",
                    .priv = &mlvl_huff,
                    .max = 1,
                    .update = huf_menu_update,
                    .help = "Lossless: same pixels, smaller files (8-14 bit).",
                    .help2 = "The compression table is fitted to each clip when recording starts.",
                },
#if MLVL_OLD_PREVIEW_MENU   /* original ML rendered preview (replaced by our hardware preview) -- hidden in the menu, code and values unchanged */
                {
                    .name = "Preview",
                    .priv = &preview_mode,
                    .max = 3,
                    .choices = CHOICES("Auto", "Real-time", "Framing", "Frozen LV"),
                    .help = "Raw video preview (long half-shutter press to override):",
                    .help2 = "Auto: ML chooses what's best for each video mode\n"
                             "Plain old LiveView (color and real-time). Framing is not always correct.\n"
                             "Slow (not real-time) and low-resolution, but has correct framing.\n"
                             "Freeze LiveView for more speed; uses 'Framing' preview if Global Draw ON.\n",
                    .depends_on = DEP_GLOBAL_DRAW,
                },
                {
                    .name = "Crop rec preview",
                    .priv = &prevmode,
                    .max = 1,
                    .choices = CHOICES("OFF", "auto mode"),
                    .help = "Auto mode OFF\n"
                            "Autoselects preview modes,framing GRAY_ULTRA_FAST.\n",
                },
                {
                    .name = "Framed preview",
                    .select = menu_open_submenu,
                    .icon_type = IT_ACTION,
                    .help = "Configure framed preview.",
                    .children = (struct menu_entry[]){
                        {.name = "Engine",
                         .priv = &framed_preview_engine,
                         .max = 1,
                         .update = framed_preview_engine_update,
                         .choices = CHOICES("legacy", "ultrafast"),
                         .help = "Use legacy or ultrafast (cached) framed preview."},
                        {
                            .name = "Comportment",
                            .select = menu_open_submenu,
                            .icon_type = IT_ACTION,
                            .help = "Setup ultrafast preview comportment.",
                            .children = (struct menu_entry[]){
                                {
                                    .name = "Idle",
                                    .select = menu_open_submenu,
                                    .icon_type = IT_ACTION,
                                    .help = "Setup idle preview comportment.",
                                    .children = (struct menu_entry[]){
                                        {.name = "Style",
                                         .priv = &framed_preview_idle_style,
                                         .max = 1,
                                         .update = framed_preview_idle_style_update,
                                         .choices = CHOICES("colored", "grayscaled"),
                                         .help = "Setup idle preview coloring style."},
                                        {.name = "Resolution",
                                         .priv = &framed_preview_idle_resolution,
                                         .max = 1,
                                         .update = framed_preview_idle_resolution_update,
                                         .choices = CHOICES("half", "quarter"),
                                         .help = "Setup idle horizontal resolution."},
                                        MENU_EOL},
                                },
                                {
                                    .name = "Recording",
                                    .select = menu_open_submenu,
                                    .icon_type = IT_ACTION,
                                    .help = "Setup recording preview comportment.",
                                    .children = (struct menu_entry[]){{.name = "Style", .priv = &framed_preview_recording_style, .max = 1, .update = framed_preview_recording_style_update, .choices = CHOICES("colored", "grayscaled"), .help = "Setup recording preview coloring style."}, {.name = "Resolution", .priv = &framed_preview_recording_resolution, .max = 1, .update = framed_preview_recording_resolution_update, .choices = CHOICES("half", "quarter"), .help = "Setup recording horizontal resolution."}, MENU_EOL},
                                },
                                MENU_EOL},
                        },
                        {.name = "Timing", .priv = &framed_preview_timing, .max = 2, .update = framed_preview_timing_update, .choices = CHOICES("legacy", "tempered", "agressive"), .help = "Choose display timing configuration."},
                        {.name = "Statistics", .priv = &framed_preview_statistics, .max = 1, .update = framed_preview_statistics_update, .choices = CHOICES("OFF", "ON"), .help = "Dump preview statistics in the console."},
                        MENU_EOL},
                },
#endif
                {
                    .name = "Card Spanning",
                    .priv = &card_spanning,
                    .max = 1,
                    .help = "Span video file over cards to use SD+CF write speed.",
                    .help2 = "May increase performance.",
                },
                {
                    .name = "Require SD card",
                    .priv = &sd_require,
                    .max = 1,
                    .update = sd_require_update,
                    .help = "Card spanning: REC starts only when the SD card is ready too.",
                    .help2 = "Otherwise REC does not start (message + beep): press REC again.",
                },
                {
                    .name = "Preferred card",
                    .priv = &pref_card,
                    .max = 2,
                    .choices = CHOICES("OFF", "CF", "SD"),
                    .help = "Select CF or SD card to record onto. Not working with Card spanning ON.",
                    .help2 = "Overrides the Pref Card settings menu.",
                },
                {
                    .name = "Kill global draw",
                    .priv = &kill_gd,
                    .max = 1,
                    .choices = CHOICES("OFF", "ON"),
                    .help = "Disable global draw while recording.",
                    .help2 = "May help with performance. Some previews depend on GD.",
                },
                {
                    .name = "Pre-record",
                    .priv = &pre_record,
                    .max = 10,
                    .update = pre_recording_update,
                    .help = "Pre-records a few seconds of video into memory, discarding old frames.",
                    .help2 = "Press REC twice: 1 - to start pre-recording, 2 - for normal recording.",
                },
                {
                    .name = "Rec trigger",
                    .priv = &rec_trigger,
                    .max = 3,
                    .choices = CHOICES("OFF", "Half-shutter: start/pause", "Half-shutter: hold", "Half-shutter: pre only"),
                    .help = "Use external trigger to start/pause recording within a video clip.",
                    .help2 = "Disabled (press REC as usual).\n"
                             "Press half-shutter to start/pause recording within the current clip.\n"
                             "Press and hold the shutter halfway to record (e.g. for short events).\n"
                             "Half-shutter to save only the pre-recorded frames (at least 1 frame).\n",
                },
                {
                    .name = "Movie Restart",
                    .priv = &movie_restart,
                    .max = 1,
                    .help = "Auto-restart movie recording, if it happens to stop.",
                    .depends_on = DEP_MOVIE_MODE,
                },
                {
                    .name = "Digital dolly",
                    .priv = &dolly_mode,
                    .max = 1,
                    .help = "Smooth panning of the recording window (software dolly).",
                    .help2 = "Use arrow keys (joystick) to move the window.",
                    .advanced = 1,
                },
                {
                    .name = "H.264 proxy",
                    .priv = &h264_proxy_menu,
                    .max = 1,
                    .update = h264_proxy_update,
                    .help = "Record a H.264 video at the same time.",
                    .help2 = "For best performance, record H.264 on SD and RAW on CF.",
                    .advanced = 1,
                },
                {
                    .name = "Card warm-up",
                    .priv = &warm_up,
                    .max = 7,
                    .choices = CHOICES("OFF", "16 MB", "32 MB", "64 MB", "128 MB", "256 MB", "512 MB", "1 GB"),
                    .help = "Write a large file on the card at camera startup.",
                    .help2 = "Some cards seem to get a bit faster after this.",
                    .advanced = 1,
                },
                {
                    .name = "Use SRM memory",
                    .priv = &use_srm_memory,
                    .max = 1,
                    .help = "Allocate memory from SRM job buffers (normally used for still capture).",
                    .help2 = "Side effect: will show BUSY on the screen and might affect other functions.",
                    .advanced = 1,
                },
                {
                    .name = "Small hacks",
                    .priv = &small_hacks,
                    .max = 2,
                    .choices = CHOICES("OFF", "af off", "af on"),
                    .help = "Slow down Canon GUI, disable auto exposure and af, white balance...",
                    .help2 = "Set af on to enable auto focus but loose som overhead.",
                    .advanced = 1,
                },
                {
                    .name = "More hacks",
                    .priv = &more_hacks,
                    .choices = CHOICES("OFF", "lvface", "lvface + aewb"),
                    .max = 2,
                    .help = "Disable lvface and aewb.",
                    .help2 = "aewb: locks wb and shutter! Disables shutter fine-tuning!",
                    .advanced = 1,
                },
                {
                    .name = "One more hack",
                    .priv = &one_more_hack,
                    .choices = CHOICES("OFF", "ON"),
                    .max = 1,
                    .update = one_more_hack_update,   /* not available on 5D3 */
                    .help = "CartridgeCancel.",
                    .advanced = 1,
                },
                {
                    .name = "Show graph",
                    .priv = &show_graph,
                    .choices = CHOICES("OFF", "Buffers", "Buffer usage"),
                    .max = 2,
                    .help = "Displays a graph of the current buffer usage and expected frames.",
                    .advanced = 1,
                },
                {
                    .name = "Sync beep",
                    .priv = &sync_beep,
                    .max = 1,
                    .help = "Beeps on recording start for better sync.",
                    .advanced = 1,
                },
                {
                    .name = "Show EDMAC",
                    .priv = &show_edmac,
                    .max = 1,
                    .help = "Plots the EDMAC read/write pointers within the source raw buffer.",
                    .help2 = "If green (RD) is always above red (WR), it's safe to use single-buffering.",
                    .advanced = 1,
                },
#if MLVL_OLD_PREVIEW_MENU   /* Playback = original mlv_play player (replaced by lvplay; mlv_play is no longer a core module) */
                {
                    .name = "Playback",
                    .select = raw_playback_start,
                    .update = raw_playback_update,
                    .icon_type = IT_ACTION,
                    .help = "Play back the last raw video clip.",
                },
#endif
                MENU_ADVANCED_TOGGLE,
                MENU_EOL,
            },
        }};

static REQUIRES(GuiMainTask)
unsigned int raw_rec_keypress_cbr(unsigned int key)
{
    if (!raw_video_enabled)
        return 1;

    if (!is_movie_mode())
        return 1;

    /* keys are only hooked in LiveView */
    if (!liveview_display_idle() && !RECORDING_RAW)
    {
        /* ... but REC must not reach Canon outside plain LiveView (Q menu, other dialog, display off): Canon would start H.264,
         * whose 50 MB stream buffer (MovieRecorder MRRSC_Startup -> SRM, 12 MB blocks, 5 s timeout each) cannot be allocated
         * while mlv_lite holds the memory => ASSERT RscMgr.c:904 in MovieRecorder => ERR70. Block the key (H.264 already
         * running or H.264 proxy: unchanged). */
        if ((key == MODULE_KEY_LV || key == MODULE_KEY_REC) && !RECORDING_H264 && !use_h264_proxy())
        {
            /* QLV1: Canon's LiveView off for >= 2 s with no dialog (Canon ends LV after 30 min without operation) => START/STOP only starts
             * LiveView again, Canon has no H.264 without it => pass it. Blocked here since FX1052, LiveView could not be resumed (user 21.12.).
             * QLV2 (LR6: still not resumed): also Canon's GUI mode 0x25 "press START/STOP to resume LV" (consts.h GUIMODE_MOVIE_PRESS_LV_TO_RESUME,
             * Canon's prompt after its 30 min LV end; LR10: only the user presses it, not the core) whatever gui_state is; Canon MENU / PLAY / Q stay blocked.
             * QLV3 (LR7 [M]: LV off -> mode 0x25 with gui_state 2; the 1st Force LiveView press came 1.35 s after LV off and was blocked by the
             * 2 s wait = one "Close the menu" flash, the 2nd passed and LV came back 4.4 s after it ended): mode 0x25 needs no wait. */
            const uint32_t qo = qlv_off, qn = (uint32_t)get_ms_clock(), gm = MEM(0x26574u);   /* CURRENT_GUI_MODE (5D3 1.2.3 consts.h; lvfix CR86_GM) */
            if (!lv && !LV_PAUSED && !gui_menu_shown() && (gm == 0x25u || (gui_state == GUISTATE_IDLE && qo && qn - qo >= 2000u)))
            {
                mlvl_qlv[0]++; mlvl_qlv[1] = ((uint32_t)gui_state & 0xFu) | (display_is_on() ? 0x10u : 0u) | ((gm & 0xFFu) << 8); mlvl_qlv[2] = qn | 1u;
                return 1;
            }
            mlvl_qrec[0]++;
            mlvl_qrec[1] = ((uint32_t)gui_state & 0xFu) | (display_is_on() ? 0x10u : 0u) | (LV_PAUSED ? 0x20u : 0u)
                         | (gui_menu_shown() ? 0x40u : 0u) | ((shoot_mem_suite || srm_mem_suite) ? 0x80u : 0u) | (lv ? 0u : 0x200u)
                         | ((MEM(0x26574u) & 0xFFu) << 16);   /* QLV2: Canon GUI mode at the block */
            mlvl_qrec[2] = (uint32_t)get_ms_clock() | 1u;
            prod_note(2000, "Close the menu to record RAW");
            return 0;
        }
        return 1;
    }

    /* if you somehow managed to start recording H.264, let it stop */
    if (RECORDING_H264 && !use_h264_proxy())
        return 1;
    
    /* block the zoom key while recording */
    const int pending = RAW_IS_IDLE && rec_pending();   /* a start that has not reached RAW_PREPARING yet */
    if ((!RAW_IS_IDLE || pending) && key == MODULE_KEY_PRESS_ZOOMIN)
    {
        if (pending) mlvl_rsg[3]++;
        return 0;
    }

    /* start/stop recording with the LiveView key */
    int rec_key_pressed = (key == MODULE_KEY_LV || key == MODULE_KEY_REC);
    
    /* ... or SET on 5D2/50D */
    if (cam_50d || cam_5d2) rec_key_pressed = (key == MODULE_KEY_PRESS_SET);
    
    /* REC again while the previous press is still pending: it must not create a second set of recording tasks */
    if (rec_key_pressed && pending)
    {
        mlvl_rsg[2]++;
        return 0;
    }

    /* 5.8K 3:2 / 5.7K 1.53 in 10x: a start cannot leave the zoom as in the other modes, because the RAW buffer these modes need at 1x is
     * allocated only by og1_tick while RAW is idle (it ended with "Raw detect error", released the memory and the preview came back
     * only after ~9 s [measured]). Same rule as in the 3.3K zoom view: leave the zoom first. */
    if (rec_key_pressed && RAW_IS_IDLE && lv_dispsize == 10 && (crop_preset_index == 12 || crop_preset_index == 13))
    {
        mlvl_qrec[0]++;
        mlvl_qrec[1] = 0x110u | ((uint32_t)gui_state & 0xFu) | ((shoot_mem_suite || srm_mem_suite) ? 0x80u : 0u);
        mlvl_qrec[2] = (uint32_t)get_ms_clock() | 1u;
        prod_note(2000, "Exit the zoom to record");
        return 0;
    }

    if (rec_key_pressed)
    {
        printf("REC key pressed.\n");

        if (!compress_mq)
        {
            /* not initialized; block the event */
            return 0;
        }

        switch(raw_recording_state)
        {
            case RAW_IDLE:
            case RAW_RECORDING:
                raw_start_stop();
                break;
            
            case RAW_PRE_RECORDING:
            {
                if (rec_trigger) {
                    /* use the external trigger for pre-recording */
                    raw_start_stop();
                } else {
                    /* use REC key to trigger pre-recording */
                    pre_record_triggered = 1;
                }
                break;
            }
        }
        return 0;
    }

    /* half-shutter trigger keys */
    if (RAW_IS_RECORDING)
    {
        if (key == MODULE_KEY_PRESS_HALFSHUTTER)
        {
            switch (rec_trigger)
            {
                case REC_TRIGGER_HALFSHUTTER_START_STOP:
                {
                    pre_record_triggered = !pre_record_triggered;
                    break;
                }

                case REC_TRIGGER_HALFSHUTTER_HOLD:
                case REC_TRIGGER_HALFSHUTTER_PRE_ONLY:
                {
                    pre_record_triggered = 1;
                    break;
                }
            }
        }
        
        if (key == MODULE_KEY_UNPRESS_HALFSHUTTER)
        {
            switch (rec_trigger)
            {
                case REC_TRIGGER_HALFSHUTTER_HOLD:
                    pre_record_triggered = 0;
                    break;
            }
        }
    }
    
    /* panning (with arrow keys) */
    if (FRAMING_PANNING)
    {
        switch (key)
        {
            case MODULE_KEY_PRESS_LEFT:
                frame_offset_delta_x -= 8;
                return 0;
            case MODULE_KEY_PRESS_RIGHT:
                frame_offset_delta_x += 8;
                return 0;
            case MODULE_KEY_PRESS_UP:
                frame_offset_delta_y -= 2;
                return 0;
            case MODULE_KEY_PRESS_DOWN:
                frame_offset_delta_y += 2;
                return 0;
            case MODULE_KEY_PRESS_DOWN_LEFT:
                frame_offset_delta_y += 2;
                frame_offset_delta_x -= 8;
                return 0;
            case MODULE_KEY_PRESS_DOWN_RIGHT:
                frame_offset_delta_y += 2;
                frame_offset_delta_x += 8;
                return 0;
            case MODULE_KEY_PRESS_UP_LEFT:
                frame_offset_delta_y -= 2;
                frame_offset_delta_x -= 8;
                return 0;
            case MODULE_KEY_PRESS_UP_RIGHT:
                frame_offset_delta_y -= 2;
                frame_offset_delta_x += 8;
                return 0;
            case MODULE_KEY_JOY_CENTER:
                /* first click stop the motion, second click center the window */
                if (frame_offset_delta_x || frame_offset_delta_y)
                {
                    frame_offset_delta_y = 0;
                    frame_offset_delta_x = 0;
                }
                else
                {
                    frame_offset_y = 0;
                    frame_offset_x = 0;
                }
        }
    }
    
    return 1;
}

static REQUIRES(GuiMainTask)
unsigned int raw_rec_keypress_cbr_raw(unsigned int raw_event)
{    
    struct event * event = (struct event *) raw_event;

    if (use_h264_proxy())
    {
        if (RAW_IS_PREPARING || RAW_IS_FINISHING)
        {
            /* some of these events are for starting/stopping H.264 */
            /* fixme: which ones exactly? */
            printf("Pass event %d %s\n", event->param, IS_FAKE(event) ? "(fake)" : "");
            return 1;
        }
    }

    int key = module_translate_key(event->param, MODULE_KEY_PORTABLE);
    return raw_rec_keypress_cbr(key);
}

static int preview_dirty = 0;

static int raw_rec_should_preview(void)
{

    if (!raw_video_enabled) return 0;
    if (!is_movie_mode()) return 0;

    /* keep x10 mode unaltered, for focusing */
    if (lv_dispsize == 10) return 0;

    /* framing is incorrect in modes with high resolutions
     * (e.g. x5 zoom, crop_rec) */
    int raw_active_width = raw_info.active_area.x2 - raw_info.active_area.x1;
    int raw_active_height = raw_info.active_area.y2 - raw_info.active_area.y1;
    int framing_incorrect =
        raw_active_width > 2000 ||
        raw_active_height > (video_mode_fps <= 30 ? 1300 : 720);

    /* some modes have Canon preview totally broken */
    int preview_broken = (lv_dispsize == 1 && raw_active_width > 2000);
    
    /* automate framing or realtime preview while selecting a new preset */
    if (prevmode)
    {
        if ((raw_active_height > 1300 || raw_active_width > 2000) && RAW_IS_IDLE) preview_mode = 2;
        if (raw_active_height < 1300 && raw_active_width < 2000 && RAW_IS_IDLE) preview_mode = 1;
    }
    mlvl_gd[0]++;
    if (lvfix_native_preview()) { mlvl_gd[1]++; return 0; }   /* our hardware preview = native display even with GD ON (Framing on the CPU = lag); behind the automatic path => config preview_mode unchanged */

    int prefer_framing_preview = 
        (res_x < max_res_x * 80/100) ? 1 :  /* prefer correct framing instead of large black bars */
        (res_x*9 < res_y*16)         ? 1 :  /* tall aspect ratio -> prevent image hiding under info bars*/
        (framing_incorrect)          ? 1 :  /* use correct framing in modes where Canon preview is incorrect */
                                       0 ;  /* otherwise, use plain LiveView */

    /* only override on long half-shutter press, when not autofocusing */
    /* todo: move these in core, with a proper API */
    static int long_halfshutter_press = 0;
    static int last_hs_unpress = 0;
    static int autofocusing = 0;

/* fix for stuck realtime preview when wanting framing 
    raw_set_preview_rect(skip_x, skip_y, res_x, res_y, 1);
    raw_force_aspect_ratio(0, 0); */

     if (!get_halfshutter_pressed() || rec_trigger == 3)
     {
        autofocusing = 0;
        long_halfshutter_press = 0;
        last_hs_unpress = get_ms_clock();

     }
     else
     {
        if (lv_focus_status == 3)
        {
            autofocusing = 1;
        }
        if (get_ms_clock() - last_hs_unpress > 300)
        {
             long_halfshutter_press = 1;
/* when using x10toggle mode in crop_rec.c will disable framing preview temporarily*/
            if (shamem_read(0xc0f11a88) == 0x1) long_halfshutter_press = 0;
        }
     }

    if (autofocusing)
    {
        /* disable our preview during autofocus */
        return 0;
    }

    if (PREVIEW_AUTO)
    {
        /* half-shutter overrides default choice */
        if (preview_broken) return 1;
        return prefer_framing_preview ^ long_halfshutter_press;
    }
    else if (PREVIEW_CANON)
    {
        return long_halfshutter_press;
    }
    else if (PREVIEW_ML && !get_halfshutter_pressed())
    {
        return !long_halfshutter_press;
    }
    else if (PREVIEW_HACKED)
    {
        if (preview_broken) return 1;
        return (RAW_IS_RECORDING || prefer_framing_preview)
            ^ long_halfshutter_press;
    }
    
    return 0;
}

static REQUIRES(LiveVHiPrioTask) EXCLUDES(settings_sem)
unsigned int raw_rec_update_preview(unsigned int ctx)
{
    if (!compress_mq) return 0;

    /* just say whether we can preview or not */
    if (ctx == 0)
    {
        int enabled = raw_rec_should_preview();
        if (!enabled && preview_dirty)
        {
            /* cleanup the mess, if any */
            raw_set_dirty();
            preview_dirty = 0;
        }
        return enabled;
    }
    mlvl_gd[2]++;   /* Framing actually draws (stays 0 while our preview gate is active) */

    /* only consider speed when the recorder is actually busy */
    int queued_frames = MOD(writing_queue_tail - writing_queue_head, COUNT(writing_queue));
    int need_for_speed = (RAW_IS_RECORDING) && (
        (PREVIEW_HACKED && queued_frames > valid_slot_count / 8) ||
        (queued_frames > valid_slot_count / 4)
    );

    struct display_filter_buffers * buffers = (struct display_filter_buffers *) ctx;

    /* fixme: any call to raw_update_params() from another task
     * will reset the preview window (possibly during our preview)
     * resulting in some sort of flicker.
     * We'll take care of our own updates with settings_sem.
     * Raw overlays (histogram etc) seem to be well-behaved. */

    take_semaphore(settings_sem, 0);
    raw_set_preview_rect(skip_x, skip_y, res_x, res_y, 1);
    raw_force_aspect_ratio(0, 0);  

    /* when recording, preview both full-size buffers,
     * to make sure it's not recording every other frame */
    static int fi = 0; fi = !fi;

    // legacy engine:
    if (get_framed_preview_param(FRAMED_PREVIEW_PARAM__ENGINE) == FRAMED_PREVIEW_PARAM__ENGINE__LEGACY)
    {
        raw_preview_fast_ex2(
            RAW_IS_RECORDING ? fullsize_buffers[fi] : (void *)-1,
            PREVIEW_HACKED && RAW_IS_RECORDING ? (void *)-1 : buffers->dst_buf,
            -1,
            -1,
            need_for_speed ? RAW_PREVIEW_GRAY_ULTRA_FAST :
                           /*(shamem_read(0xC0F06804) == 0x93a011b || shamem_read(0xC0F06804) == 0x8d6011b || shamem_read(0xC0F06804) == 0x962011b || shamem_read(0xC0F06804) == 0x8f8011b) && */
                (RAW_IS_RECORDING && prevmode) ? RAW_PREVIEW_GRAY_ULTRA_FAST
                                               : /* 1x3 binning mode test */
                RAW_PREVIEW_COLOR_HALFRES,
            raw_recording_state == RAW_RECORDING);
    }
    // ultrafast engine:
    else
    {
        raw_preview_fast_ex2(
            RAW_IS_RECORDING ? fullsize_buffers[fi] : (void *)-1,
            PREVIEW_HACKED && RAW_IS_RECORDING ? (void *)-1 : buffers->dst_buf,
            -1,
            -1,
            RAW_PREVIEW_ADAPTIVE,
            raw_recording_state == RAW_RECORDING);
    }
    give_semaphore(settings_sem);

    // legacy timing method:
    const int framed_preview_timing = get_framed_preview_param(FRAMED_PREVIEW_PARAM__TIMING);
    if (framed_preview_timing == FRAMED_PREVIEW_PARAM__TIMING__LEGACY)
    {
        // be gentle with the CPU, save it for recording (especially if the buffer is almost full):
        msleep(need_for_speed ? ((queued_frames > valid_slot_count / 2) ? 416 : 200) : 20);
    }
    // new timing method (tempered or agressive):
    else
    {
        // when there's too much queued frame, we need to slow down to avoid record stopping
        // note: no need to sleep for nothing when not recording at all (allow realtime preview)
        if (need_for_speed)
        {
            const bool agressive = framed_preview_timing == FRAMED_PREVIEW_PARAM__TIMING__AGRESSIVE;
            msleep(queued_frames > (valid_slot_count >> 1) ? (agressive ? 200 : 416) : (agressive ? 100 : 200));
        }
    }

    preview_dirty = 1;
    return 1;
}

static struct lvinfo_item info_items[] = {
    /* Top bar */
    {
        .name = "Rec. Status",
        .which_bar = LV_TOP_BAR_ONLY,
        .update = recording_status,
        .preferred_position = 50,
        .priority = 10,
    }
};

static unsigned int raw_rec_init()
{
    buf1_cfg();   /* buffer config: hacks into the KONFIG line (lvdbg) */
    if (&menu_open_locked) menu_open_locked = rec_busy;
    cam_eos_m = is_camera("EOSM", "2.0.2");
    cam_5d2   = is_camera("5D2",  "2.1.2");
    cam_50d   = is_camera("50D",  "1.0.9");
    cam_550d  = is_camera("550D", "1.0.9");
    cam_6d    = is_camera("6D",   "1.1.6");
    cam_600d  = is_camera("600D", "1.0.2");
    cam_650d  = is_camera("650D", "1.0.4");
    cam_7d    = is_camera("7D",   "2.0.3");
    cam_700d  = is_camera("700D", "1.1.5");
    cam_60d   = is_camera("60D",  "1.1.1");
    cam_70d   = is_camera("70D",  "1.1.2");
    cam_100d  = is_camera("100D", "1.0.1");
    cam_500d  = is_camera("500D", "1.1.1");
    cam_1100d = is_camera("1100D", "1.0.5");

    cam_5d3_113 = is_camera("5D3",  "1.1.3");
    cam_5d3_123 = is_camera("5D3",  "1.2.3");
    cam_5d3 = (cam_5d3_113 || cam_5d3_123);

    if (is_dir("A:/") && is_dir("B:/") && cam_5d3) cam_dualcard = cam_5d3; /* Add any new models later */
    
    if (cam_5d2 || cam_50d)
    {
       raw_video_menu[0].help = "Record RAW video. Press SET to start.";
    }

    /* Hide card spanning on models other than 5D3 */
    for (struct menu_entry * e = raw_video_menu[0].children; !MENU_IS_EOL(e); e++)
    {
        if (!cam_dualcard && streq(e->name, "Card Spanning") )
        {
            e->shidden = 1;
            card_spanning = 0; /* Just to make sure */
        }

        if (!cam_dualcard && streq(e->name, "Require SD card") ) e->shidden = 1;   /* Require SD card */

        if (!cam_dualcard && streq(e->name, "Preferred card") )
        {
            e->shidden = 1;
            pref_card = 0; /* Just to make sure */
        }

//no sense to show this menu if no cf card included
        if (is_dir("B:/") && !is_dir("A:/") && streq(e->name, "H.264 proxy") )
        {
            e->shidden = 1;
            h264_proxy_menu = 0; /* Just to make sure */
        }            
    }

    menu_add("Movie", raw_video_menu, COUNT(raw_video_menu));

    /* hack: force proper alignment in menu */
    raw_video_menu->children->parent_menu->split_pos = 15;

    lvinfo_add_items (info_items, COUNT(info_items));

    /* some cards may like this */
    if (warm_up)
    {
        NotifyBox(100000, "Card warming up...");
        char warmup_filename[100];
        snprintf(warmup_filename, sizeof(warmup_filename), "%s/warmup.raw", get_dcim_dir());
        FILE* f = FIO_CreateFile(warmup_filename);
        if (f)
        {
            FIO_WriteFile(f, (void*)0x40000000, 8*1024*1024 * (1 << warm_up));
            FIO_CloseFile(f);
            FIO_RemoveFile(warmup_filename);
        }
        NotifyBoxHide();
    }
    
    /* allocate queue that other modules will fill with blocks to write to the current file */
    mlv_block_queue = (struct msg_queue *) msg_queue_create("mlv_block_queue", 100);

    lossless_init();

    settings_sem = create_named_semaphore(0, 1);
    if (cam_dualcard) queue_sem = create_named_semaphore("queue_sem", 1);

    lossless_stopped_hook = ttl_stopped;
    lossless_started_hook = cprio_started;   /* lvfix: compress_task priority restore after TTL_Start */
    ASSERT(((uint32_t)task_create("compress_task", mlvl_cprio, 0x1000, compress_task, (void *)0) & 1) == 0);   /* lvfix: compress_task priority mlvl_cprio (one below Evf) */

    // reinject previously saved preview default values:
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__ENGINE, framed_preview_engine);
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__IDLE_STYLE, framed_preview_idle_style);
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__IDLE_RESOLUTION, framed_preview_idle_resolution);
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__RECORDING_STYLE, framed_preview_recording_style);
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__RECORDING_RESOLUTION, framed_preview_recording_resolution);
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__TIMING, framed_preview_timing);
    set_framed_preview_param(FRAMED_PREVIEW_PARAM__STATISTICS, framed_preview_statistics);

    return 0;
}

static unsigned int raw_rec_deinit()
{
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(raw_rec_init)
    MODULE_DEINIT(raw_rec_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_VSYNC, raw_rec_vsync_cbr, 0)
    MODULE_CBR(CBR_VSYNC_SETPARAM, raw_rec_vsync_setparam_cbr, 0)
    MODULE_CBR(CBR_KEYPRESS_RAW, raw_rec_keypress_cbr_raw, 0)
    MODULE_CBR(CBR_SHOOT_TASK, raw_rec_polling_cbr, 0)
    MODULE_CBR(CBR_DISPLAY_FILTER, raw_rec_update_preview, 0)
    MODULE_NAMED_CBR("snd_rec_enabled", h264_proxy_snd_rec_cbr)
MODULE_CBRS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(kill_gd)
    MODULE_CONFIG(card_spanning)
    MODULE_CONFIG(sd_require)
    MODULE_CONFIG(pref_card)
    MODULE_CONFIG(raw_video_enabled)
    MODULE_CONFIG(resolution_index_x)
    MODULE_CONFIG(res_x_fine)    
    MODULE_CONFIG(aspect_ratio_index)
    MODULE_CONFIG(measured_write_speed)
    MODULE_CONFIG(pre_record)
    MODULE_CONFIG(rec_trigger)
    MODULE_CONFIG(dolly_mode)
    MODULE_CONFIG(movie_restart)
    MODULE_CONFIG(preview_mode)
    MODULE_CONFIG(prevmode)
    MODULE_CONFIG(framed_preview_engine)
    MODULE_CONFIG(framed_preview_idle_style)
    MODULE_CONFIG(framed_preview_idle_resolution)
    MODULE_CONFIG(framed_preview_recording_style)
    MODULE_CONFIG(framed_preview_recording_resolution)
    MODULE_CONFIG(framed_preview_timing)
    MODULE_CONFIG(framed_preview_statistics)
    MODULE_CONFIG(use_srm_memory)
    MODULE_CONFIG(small_hacks)
    MODULE_CONFIG(more_hacks)
    MODULE_CONFIG(one_more_hack)
    MODULE_CONFIG(warm_up)
    MODULE_CONFIG(sync_beep)
    MODULE_CONFIG(output_format)
    MODULE_CONFIG(h264_proxy_menu)
MODULE_CONFIGS_END()
