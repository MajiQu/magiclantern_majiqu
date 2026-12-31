/*
 * lvplay - in-camera MLV player for the 5D Mark III 1.2.3.
 *
 * Plays 1x3 anamorphic clips (e.g. 1920x2340) and native 1080p LJ92 clips from CF (+ .M00 spanning files on SD)
 * through the lvfix hardware path: Canon's HW decoder decodes a frame into a RAW slot and lvfix feeds that slot to the
 * LV pipeline (Shrek -> SSLT -> develop -> LCD), so Canon's develop and the desqueeze come for free.
 * Without lvfix loaded (lvfix_get_api == 0) the player does not start.
 *
 * This file: MLV files (clip list, .IDX frame index, CF/SD reads with retry), decode scheduling, gallery (.THM/.TH3
 * thumbnails), OSD, keys, menu, switching the LV mode for a clip of another type (crop_rec crop_mood_play) and the
 * "Loading" screen. The HW path, IN-A geometry, HW decoder and emergency cleanup live in lvfix (../lvfix/lvfix_api.h).
 *
 * Session logs (ML/LOGS/PnnSUM.TXT, PLWAIT.TXT) are written only when the debug kit (lvdbg) is loaded.
 * Note: ML snprintf supports only %d %x %08x %s - no %u and no field widths such as %-8d (see pl_pad).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <mem.h>
#include <menu.h>
#include <config.h>
#include <vram.h>
#include <raw.h>
#include <patch.h>
#include <notify_box.h>
#include <beep.h>
#include <lens.h>
#include <edmac.h>
#include <powersave.h>
#include "../lvfix/lvfix_api.h"
#include "lvplay_tapi.h"

#ifndef LVPLAY_BUILD
#define LVPLAY_BUILD "dev"
#endif

/* -- lvfix: API (weak symbol, 0 without lvfix) and shared session state -- */
extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
extern volatile int __attribute__((weak)) lvfix_a1cover;   /* lvfix covers the live 1x1 phase until the a1 start => do not clear the BMP to transparent */
#define A1COVER() (&lvfix_a1cover && lvfix_a1cover)
static const struct lvfix_api *lf = 0;           /* 0 = lvfix missing / other API version => player inactive */
static struct lvfix_play_state pl_ps_dummy;      /* used until attached to lvfix (state read by menu / keys) */
static struct lvfix_play_state *ps = &pl_ps_dummy;
#define pl_on        (ps->on)
#define pl_quit      (ps->quit)
#define pl_shut      (ps->shut)
#define pl_gui_grab  (ps->gui_grab)
#define xs_on        (ps->ui_lock)
#define ser_show     (ps->show)
#define ser_show_last (ps->show_last)
#define ser_show_new (ps->show_new)
#define ser_shown_n  (ps->shown_n)
/* session: the lever went to photo mode => only memory / keys / GUI are returned, LV and RAW after the return to movie */
#define PL_FOTO()    (ps->photo || !is_movie_mode())
static int fire_on(void)    { return lf && lf->fire_on(); }    /* lvfix active (1x3 FIRE path) */
static int fire_cfg(void)   { return lf && lf->fire_cfg(); }   /* "1x3 LV fix" switch */
static int fire_tgt13(void) { return lf && lf->tgt13(); }
/* crop_rec: the running 1x3 preview is Full from RAM (lvfix FIRE off => lv_mode_of LVM_NONE => the clip switches) */
extern volatile int __attribute__((weak)) crop_ram13_lv;
extern int __attribute__((weak)) crop_mood_ram13(void);   /* crop_rec: the selected 1x3 preview is Full from RAM (target of the next restart) */
static int fire_armed(void) { return lf && lf->armed(); }
static void hw_st(uint32_t *arm, uint32_t *st, uint32_t *left, uint32_t *bounce_req)   /* HW path state (diagnostics, waiting) */
{
    if (lf) lf->hw_status(arm, st, left, bounce_req); else *arm = *st = *left = *bounce_req = 0;
}
static int hw_idle(void) { uint32_t a, st, left, br; hw_st(&a, &st, &left, &br); return !br && !st; }   /* HW path idle, no LV reinit queued */

/* Card-write gate shared with lvfix: nothing is written during REC and for 6 s after the record key */
static FILE *pl_fcreate(const char *p) { return (!lf || lf->fio_ok()) ? FIO_CreateFile(p) : 0; }
/* logs are written by the debug kit (lvdbg); the product does not append, the gate stays */
static FILE *pl_fappend(const char *p) { return (!lf || lf->fio_ok()) ? FIO_CreateFileOrAppend(p) : 0; }
/* All lvplay file writes (incl. PLSHUT/PLWAIT/PLREST/THM/IDX) go through these macros and the lvfix fio_ok() gate,
 * which also returns 0 once the power switch was operated. */
#define FIO_CreateFile(p)         pl_fcreate(p)
#define FIO_CreateFileOrAppend(p) pl_fappend(p)
/* Image / decode / GUI probes exist only with the debug kit. The image watchdog lives in lvtest (lvtest_ext.c);
 * lvplay only reports frames to an attached sampler (tapi v7 set_probe). */
static const struct lvplay_tprobe *pl_tprobe = 0;   /* 0 = nothing is measured (release) */
static int pl_tp(int ev, const struct lvplay_tframe *f) { return pl_tprobe ? pl_tprobe->ev(ev, f) : 0; }
/* Deletes (gallery clips, PLREST, thumbnails, indexes) and mkdir ML/DATA go through the same gate */
static int pl_fremove(const char *p) { return (!lf || lf->fio_ok()) ? FIO_RemoveFile(p) : -1; }
static int pl_fmkdir(const char *p)  { return (!lf || lf->fio_ok()) ? FIO_CreateDirectory(p) : -1; }
#define FIO_RemoveFile(p)         pl_fremove(p)
#define FIO_CreateDirectory(p)    pl_fmkdir(p)

/* -- session summary in RAM (PnnSUM; the whole file is rewritten, so it survives a freeze) --
 * lvfix writes its HW path logs here (client.log), lvtest the sampler lines.
 * The debug kit (lvdbg, lvplay_dlog.h) owns the line formats, the buffer (allocated at the first playback, pl_mem_once) and
 * the PnnSUM / PLWAIT files. Without the kit lvplay_dl == 0 => SP / PW do nothing (arguments are not evaluated).
 * SP(id, ...) = line #id of the kit table with these values. */
#include "lvplay_dlog.h"
const struct lvplay_dlog *lvplay_dl = 0;   /* set by lvdbg */
#define PL_LOG_SZ 49152
static char *pl_log = 0; static int ser_sn = 0;
#define SP(id, ...) do { if (pl_log && ser_sn < PL_LOG_SZ - 2) lvplay_dl->log(id, ##__VA_ARGS__); } while (0)
static int ser_idx = 0;
static void ser_flush(void)
{
    if (pl_log) lvplay_dl->flush(ser_idx);
}

/* -- LV mode of the session: UI part of the descriptor (HW part = lf->hw_mode) --
 * Everything in which a player / gallery session depends on the running LV mode is in ONE place. The UI (gallery, labels, OSD)
 * works in LCD/BMP coordinates and touches the slot only through lg->..., so a new mode = a new descriptor, not new branches in
 * the UI. The mode changes only when a clip of another type is played (pl_kind_of => mode switch).
 * lg_13 = 1x3 FIRE, lg_nat = native 1080p. Outside a session lg_13. */
struct ser_mlv_s;
struct lv_geo {
    int kind; const char *name;
    uint32_t r6804;                                    /* C0F06804 (readout size) of the running LV in this mode */
    int (*fits)(struct ser_mlv_s *m);                  /* clip can play in this mode (after pl_head) */
    uint32_t (*doff)(void);                            /* decode target offset within the slot (bytes) */
    void (*cell)(int c, uint32_t *xa, int *ra, uint32_t *h);   /* gallery tile => slot: x px (multiple of 8), row, height */
    void (*clear)(uint8_t *slot);                      /* gallery: whole visible slot to black */
    void (*wipe)(uint8_t *slot);                       /* before playback: clear what the clip does not cover */
    int (*enter)(void);                                /* session start: load geometry (1 OK, 0 = message already set) */
    int border;                                        /* selection frame thickness (slot rows) */
    int resample;                                      /* 1 = resample the thumbnail vertically to the cell height */
    int fire_pools;                                    /* 1 = FIRE uses pools A/B without allocation => overlap check */
    int calib;                                         /* 1 = decoder calibration allowed (LV pause + compare) */
    int thm_on_play;                                   /* 1 = write .THM from the first frame during playback */
    int gal_any;                                       /* 1 = gallery cold start with any clip (gal_fit) */
};
static const struct lv_geo lg_13, lg_nat, lg_x5, lg_720;   /* lg_x5 = 1x1 playback (a1 path); lg_720 = Canon 720p (PL720) */
static const struct lv_geo * volatile lg = &lg_13;
#define pl_nat (lg->kind == LVM_NAT)
static void pl_set_lg(const struct lv_geo *g) { lg = g; if (lf) lf->hw_mode(g->kind); }

/* -- clip list on CF (dynamic, capacity doubles, 96 B per clip) --
 * CLM1: the entry carried 260 B of fields nothing used (first-frame offsets / sizes, frame count, video class), 352 B per
 * clip, and every doubling left the old block allocated. With 571 clips that held 698 kB of AllocateMemory (5 blocks, measured),
 * and crossing 512 clips during recording took another 360 kB at once; together with the frame index this starved the player
 * ("not enough memory"). Now 96 B per clip, and a replaced block is freed at the next rescan outside a session (the GUI task may
 * still be reading the block that was current a moment ago, never one replaced a whole rescan earlier). */
/* inf_sp 1 = the SD part is known: inf_nfx = its frames, inf_mb = MB of both files (gal_parts) */
/* DI1: inf_diso 0 = unknown, 1 = one ISO, 2 = Dual ISO (gallery tile "DI") */
/* inf_rw = RAW buffer width of the recording (RAWI; 0 = unknown): tells 1x1 from 3x3 with the same dimensions */
/* inf_* = header info (1 loaded, 2 unreadable) for the gallery bottom bar */
/* mk = gallery mark (moves with the list when sorting) */
/* inf_sy = vertical sampling of the readout from RAWC (binning_y + skipping_y: 3 = 3x3, 5 = Canon 720p 3x5, 1 = 1x1 / 1x3; 0 = unknown) */
typedef struct ser_mlv_s {
    char path[48];
    uint32_t size, ts, span;
    uint16_t xr, yr;
    uint8_t mk, inf_ok, inf_bpp, inf_d, inf_mo, inf_h, inf_mi, inf_diso;
    uint16_t inf_y, inf_rw;
    uint32_t inf_nfr, inf_fps1k, inf_nfx, inf_mb;
    uint8_t inf_sy, inf_sp;
} ser_mlv_t;
#define SER_MLV_N 4096   /* safety limit only */
static ser_mlv_t *ser_mlv = 0; static int ser_nmlv = 0, ser_mlv_cap = 0, ser_mlv_total = 0;   /* total = all .MLV files on the card */
static void *ser_mlv_old[8]; static int ser_mlv_nold = 0;   /* blocks replaced by ser_mlv_grow, freed by ser_mlv_free_old (64 .. 4096 = at most 6) */
static int ser_mlv_grow(void)   /* capacity x2 (from 64); out of memory => 0 and the list keeps the newest clips */
{
    if (ser_mlv_cap >= SER_MLV_N) return 0;
    int nc = ser_mlv_cap ? ser_mlv_cap * 2 : 64; ser_mlv_t *n = malloc((size_t)nc * sizeof(ser_mlv_t));
    if (!n) return 0;
    if (ser_mlv) memcpy(n, ser_mlv, (size_t)ser_nmlv * sizeof(ser_mlv_t));
    if (ser_mlv && ser_mlv_nold < (int)COUNT(ser_mlv_old)) ser_mlv_old[ser_mlv_nold++] = ser_mlv;   /* not freed now: the menu (GUI task) may be reading it */
    ser_mlv = n; ser_mlv_cap = nc; return 1;
}
static void ser_mlv_free_old(void)   /* rl_task, before a rescan outside a session: the blocks were replaced at least one rescan ago */
{
    while (ser_mlv_nold > 0) { ser_mlv_nold--; free(ser_mlv_old[ser_mlv_nold]); ser_mlv_old[ser_mlv_nold] = 0; }
}
static void ser_mlv_scan(void)
{
    static struct fio_file fd, ff; char dir[32];
    struct fio_dirent *d = FIO_FindFirstEx("A:/DCIM/", &fd);
    ser_mlv_total = 0;
    if (IS_ERROR(d)) { SP(0); return; }
    int nd = 0;
    do {
        if (!(fd.mode & 0x10) || fd.name[0] == '.' || nd >= 4) continue;
        nd++; snprintf(dir, sizeof(dir), "A:/DCIM/%s/", fd.name);
        struct fio_dirent *e = FIO_FindFirstEx(dir, &ff);
        if (IS_ERROR(e)) continue;
        do {
            int l = strlen(ff.name);
            if (l < 5 || strcmp(ff.name + l - 4, ".MLV")) continue;
            int slot = -1; ser_mlv_total++;
            if (ser_nmlv < ser_mlv_cap || ser_mlv_grow()) slot = ser_nmlv++;
            else { for (int i = 0; i < ser_nmlv; i++) if (ser_mlv[i].ts < ff.timestamp && (slot < 0 || ser_mlv[i].ts < ser_mlv[slot].ts)) slot = i; }
            if (slot < 0) continue;
            snprintf(ser_mlv[slot].path, sizeof(ser_mlv[slot].path), "%s%s", dir, ff.name);
            ser_mlv[slot].size = ff.size;
            ser_mlv[slot].ts = ff.timestamp;
            ser_mlv[slot].span = 0;
            ser_mlv[slot].mk = 0;
            ser_mlv[slot].xr = ser_mlv[slot].yr = 0;
            ser_mlv[slot].inf_ok = 0;
            ser_mlv[slot].inf_rw = 0;
            ser_mlv[slot].inf_diso = 0;
            ser_mlv[slot].inf_sy = 0;
            ser_mlv[slot].inf_sp = 0;
            ser_mlv[slot].inf_nfx = ser_mlv[slot].inf_mb = 0;
        } while (FIO_FindNextEx(e, &ff) == 0);
        FIO_FindClose(e);
    } while (FIO_FindNextEx(d, &fd) == 0);
    FIO_FindClose(d);
}

/* -- clip frame index (VIDF in .MLV on A: and .M00 on B:, sorted by frame number) -- */
#define PV_N 16384   /* ~11 min at 24 fps */
/* PV_N x 13 B, allocated at the first playback as 4 separate blocks */
static uint32_t *pv_off = 0, *pv_sz = 0, *pv_fr = 0, pv_n = 0; static uint8_t *pv_fi = 0;
/* Audio: AUDF index (mlv_snd: block = 1/5 s, 48 kHz 16-bit stereo = 38 400 B of data after the 0x100 header,
 * audio frame numbers from 0). au_off[k] = data offset of audio frame k in file au_fi[k] (0 = A .MLV, 1 = B .M00); AU_NONE = missing => silence. Stored by
 * frame number (A and B overlap when spanning) => no sorting. Allocated together with pv (pl_mem_once), kept until power off. */
#define AU_N 4096   /* ~13.6 min at 5 blocks/s (PV_N ~11 min) */
#define AU_NONE 0xFFFFFFFFu
static uint32_t *au_off = 0, au_n = 0, au_bsz = 0; static uint8_t *au_fi = 0;
static uint32_t au_fmt = 0, au_ch = 0, au_rate = 0, au_bits = 0;   /* WAVI */
static uint32_t au_sc_fnmin = 0xFFFFFFFFu, au_sc_frmin = 0xFFFFFFFFu;   /* scan: lowest AUDF and lowest VIDF frame number */
static uint32_t au_sc_tsa[2], au_sc_tsv[2];   /* scan: timestamp (us, lo/hi) of the AUDF and of the VIDF with the lowest frame number */
static int32_t au_t0_us = 0;   /* audio track start (AUDF 0) minus the first video frame, us (from the MLV timestamps) */
static void au_idx_reset(void)
{
    if (au_off)
        for (uint32_t i = 0; i < AU_N; i++) au_off[i] = AU_NONE;
    au_n = 0;
    au_bsz = 0;
    au_sc_fnmin = au_sc_frmin = 0xFFFFFFFFu;
    au_t0_us = 0;
}
#define AU_BMAX 65536u   /* max. data of one AUDF (one DAC buffer) */
static int au_clip_ok(void)
{
    return au_n && au_bsz && au_bsz <= AU_BMAX && au_fmt == 1u && au_bits == 16u && (au_ch == 1u || au_ch == 2u) && au_rate == 48000u &&
           !(au_bsz % (au_ch * 2u));
}
static void au_wavi(const uint8_t *h)
{
    au_fmt = *(uint16_t *)(h + 16);
    au_ch = *(uint16_t *)(h + 18);
    au_rate = *(uint32_t *)(h + 20);
    au_bits = *(uint16_t *)(h + 30);
}
static void pv_sort(void)   /* by frame number (insertion sort; pl_merge calls it only for unsorted parts) */
{
    for (uint32_t i = 1; i < pv_n; i++) {
        uint32_t o = pv_off[i], z = pv_sz[i], fr = pv_fr[i]; uint8_t fi = pv_fi[i]; int j = (int)i - 1;
        while (j >= 0 && pv_fr[j] > fr) { pv_off[j + 1] = pv_off[j]; pv_sz[j + 1] = pv_sz[j]; pv_fr[j + 1] = pv_fr[j]; pv_fi[j + 1] = pv_fi[j]; j--; }
        pv_off[j + 1] = o; pv_sz[j + 1] = z; pv_fr[j + 1] = fr; pv_fi[j + 1] = fi;
    }
}

/* -- stream: ring of RAW slots (decode target = HW path source), resources, statistics -- */
#define PR_NB 3
static uint8_t *pr_ring[PR_NB]; static ser_mlv_t *pr_m; static uint32_t pr_xoff = 266u;
static volatile int pr_stop = 0, pr_run = 0;
/* VS1: decodes by frame size (above / up to 7.25 MB) and error code - do large frames decode? (3 x 11 MB sources in Nov.: errors at once, cause unknown) */
#define VS_X5 (7424u * 1024u)   /* = PL_SBSZ_X5 (defined further below) */
static uint32_t vs_okb, vs_okmax, vs_badb, vs_bads, vs_lsz, vs_c[4];
static void vs_note(int r, uint32_t sz)
{
    if (r == 1) { vs_okb += sz > VS_X5; if (sz > vs_okmax) vs_okmax = sz; return; }
    if (sz > VS_X5) vs_badb++; else vs_bads++;
    vs_lsz = sz; vs_c[r == -100 ? 0 : r == -11 ? 1 : r == -13 ? 2 : 3]++;
}
static volatile uint32_t pr_ok = 0, pr_bad = 0, pr_dsum = 0, pr_dmax = 0, pr_tsum = 0, pr_tmax = 0, pr_last_err = 0, pr_loops = 0;
static char pr_path[2][64]; static uint8_t *pr_sb[1];
static volatile uint32_t rd_n[2], rd_ms_sum[2], rd_ms_max[2], rd_bad[2], rd_wait = 0, dc_wait = 0;

void PauseLiveView(void); int ResumeLiveView(void);
static void ser_wb_restore(uint32_t om, uint32_t ok)   /* restore WB and verify it (a plain restore to AWB did not always stick) */
{
    for (int t = 0; t < 3; t++) {
        if (om == 9u) lens_set_kelvin((int)ok);
        else { lens_set_kelvin_value_only((int)ok); int x = (int)om; prop_request_change_wait(PROP_WB_MODE_LV, &x, 4, 1000); }
        msleep(500);
        if (lens_info.wb_mode == om && (om != 9u || lens_info.kelvin == ok)) break;
    }
    SP(1, (int)lens_info.wb_mode, (int)lens_info.kelvin, (int)om, (int)ok);
}

static void pl_tasks_dump(void);   /* defined near the key handlers */
static int pl_lv_reveal(void);     /* defined near pl_fire_wait */
static void pl_stall_check(uint32_t now);   /* defined near the key handlers */
/* === MLV player ====================================================================================================
 * Core: decode in live LV (the decoder writes directly at x 266 / y 61 / pitch 3640; the lvfix LV hook takes ser_show =
 * the last finished frame). Controls like on newer cameras (pause, frame step, +-5 s, next / previous clip, real time /
 * all frames, loop), OSD in the black letterbox bars, info from the MLV blocks, WB from the clip (Kelvin), reads with retry
 * and shrinking chunks (SD .M00), VIDF scan in 512 B steps.
 * Controls: SET pause/play, joystick left/right / rear wheel = frame, top wheel = +-5 s, joystick up/down = clip,
 *           INFO = OSD, Q = speed, RATE = loop, MENU / PLAY / trash = exit (back to LV). Wheels (M mode only): top = clip,
 *           rear = +-5 s.
 * Log (debug kit): ML/LOGS/PnnSUM.TXT, one file per session, written at the end. */
static uint32_t pl_tq0 = 0; static volatile uint32_t pl_kl_n = 0;   /* keys swallowed under the cover during the session */
static volatile uint32_t pl_nkeys = 0;
static volatile int pl_keys_free = 0;
static volatile uint32_t pl_nrawk = 0;   /* raw BGMT events (watchdog) */
static volatile int pl_switching = 0;
static volatile int pl_clk_wait = 0, pl_revealed = 1;   /* the real-time clock starts only when the first frame is shown */
/* PX59 (priority of the 59.94 player session above Canon's LV tasks) was tried and removed [measured]: v1 (session task created at 0x12)
 * = ERR80 during the ring memset, v2 (only the playback loop at 0x12 via DryOS ChangeTaskPriority RAM 0x23F8) froze the camera right after the
 * stream start (battery pulled). Code: in the archive of this fork. 59.94 now plays in 50p (PS7, below).
 * The reveal stays factored in pl_reveal_now (atomic guard). */
static volatile uint32_t pl_rv_guard = 0;
static int pl_reveal_now(void);   /* defined at pl_draw */
static volatile int pl_del_dlg = 0, pl_del_yes = 0, pl_del_req = -1;   /* trash = delete clip (No/Yes), trash twice = exit */
static volatile int pl_gal_selm = 0, pl_del_cnt = 0, pl_del_all = 0; static volatile uint32_t pl_gal_mver = 0;
/* While deleting (pl_del_n > 0, k-th of n) the gallery shows "Deleting k/n" with animated dots the whole time instead of
 * SELECT / a message (a 4 s pl_msg let SELECT flash between clips). */
static volatile int pl_del_k = 0, pl_del_n = 0;
/* Deleting runs under the xs cover (black + text + dots, keys locked). The only exception is MENU = finish the clip being
 * deleted and stop ("Press [MENU] to stop deleting", like fatal_set_line). Power switch: leave the loop (no card access after it). */
static volatile int pl_del_stop = 0, pl_del_cov = 0;
static void pl_del_text(char *b, int sz, uint32_t now, int dots)
{
    static const char *const d[4] = { "   ", ".  ", ".. ", "..." };
    const char *t = dots ? d[(now / 350u) & 3u] : "";
    if (pl_del_n > 1) snprintf(b, sz, "Deleting %d/%d%s", pl_del_k, pl_del_n, t); else snprintf(b, sz, "Deleting%s", t);
}   /* gallery selection mode: RATE enters it, SET marks a clip, Q marks all */
/* the mark is ser_mlv[i].mk (a bit mask would limit it to 32 clips) */
static void pl_mk_clear(void) { for (int i = 0; i < ser_nmlv; i++) ser_mlv[i].mk = 0; pl_gal_mver++; }
static int pl_mk_count(void) { int k = 0; for (int i = 0; i < ser_nmlv; i++) k += ser_mlv[i].mk != 0; return k; }
static volatile int pl_mode = 0, pl_gal_start = 0, pl_gal_sel = 0, pl_gal_dirty = 0, pl_gal_old = -1, pl_gal_busy = 0;   /* 0 player, 1 gallery */
/* decimated playback in native (lvfix RD reads every 3rd slot row; 5.7K 1.53 clips): clip, top, first row, set, shown y range */
static volatile int pl_dec_clip = 0, pl_dec_top = 0, pl_dec_row0 = 0, pl_dec_set = 0, pl_dec_y0 = 0, pl_dec_y1 = 480;
/* PLAY in 1x3 LV => player gallery (config) */
/* clip switch until the first frame is shown => OSD "Loading" */
static CONFIG_INT("lvplay.playbtn", pl_playbtn, 1); static volatile int pl_req_key = 0;
static volatile int pl_ap_moved = 0; static volatile uint8_t pl_ap_orig = 0;   /* original aperture (restored at the end) */
/* holding the joystick => accelerated scrolling; wheels via exposure */
/* keys are free right after the stream ends (trash / menu used to be blocked for ~4 s) */
static volatile int pl_hold_dir = 0; static volatile uint32_t pl_hold_t0 = 0;
#define PL_T(tag) SP(2, tag, (int)((uint32_t)get_ms_clock() - pl_tq0))   /* get_ms_clock: exported by the ML core (src/tasks.c) */
#define PL_TA(tag) SP(3, tag, (int)((uint32_t)get_ms_clock() - pl_tq0), (int)get_ms_clock())   /* + absolute time (common time axis with PLWAIT) */
/* phases also go to PLWAIT at once: P*SUM is written only at the end, a hang would leave nothing; not during clip reads */
#define PL_TW(tag) do { PL_TA(tag); pl_wlog("TIME " tag); } while (0)
/* Faster mode switching: each item shortens another part of the session timeline (all measured on the camera, always on):
 *   - SD reads at 96 MHz by itself (sd_uhs hook in sdReadBlk before every chunk) => no forced SD reconfiguration
 *   - RAW video already OFF (carried over from the previous session, menu 0, ch4 idle) => no pl_raw(0) >= 350 ms, 100 ms probe only
 *   - clip WB == camera WB => no setting (+300 ms); the restore (>= 500 ms) only when the WB really differs
 *   - after a successful pl_lv_goto (healthy FIRE / C0F06804 3x the same) start at once, not after 250 ms
 *   - ML/DATA cleanup only once after boot (deleting in the player removes .IDX/.THM/.TH3 itself; saves 360-440 ms per session)
 *   - stream_end without lv_bounce when a restart into a non-1x3 mode follows right away (the session end does the bounce)
 *   - return: pl_xmode 50 ms after the request (the hw_idle check stays)
 *   - target 3x3 = C0F06804 equals native (lg_nat) twice 20 ms apart; the original criterion stays as fallback
 *   - target 1x1 = crop_rec finished entering x5 (crop_x5e_n) twice 20 ms apart; RAW ON before the logs
 *   - waiting for FIRE = 12 full frames in a row + at least 300 ms (first full frame after ~125 ms, healthy after 1096-1723 ms) */
extern volatile int __attribute__((weak)) lvfix_nobnc;            /* lvfix: stream_end without bounce (cleared by lvfix) */
extern int __attribute__((weak)) lvfix_og_run(int stop);          /* lvfix: 1 = preview from RAM runs; stop 1 = end it (after our cover is up) */
extern volatile uint32_t __attribute__((weak)) crop_x5e_n;        /* crop_rec: number of completed entries into x5 (polled, after set_lv_zoom 5) */
extern int __attribute__((weak)) lvfix_fire_run_ok(int n);        /* lvfix: FIRE armed + the last n develop frames full in a row */
/* lvfix: != 0 => external output; bit 0 HDMI, 1 AV, 2 ML ext_monitor_hdmi, 3 EEKO path, 4 HDMI HPD, 5 AV HPD */
extern volatile uint32_t __attribute__((weak)) lvfix_ext;
extern volatile uint32_t __attribute__((weak)) lvfix_h2;          /* lvfix: 1 = FIRE 1x3 runs on HDMI (Crop mood -> HDMI preview: Same as LCD / Fill width) */
extern volatile uint32_t __attribute__((weak)) lvfix_x5h;         /* lvfix: 1x1 Full (a1) allowed on HDMI 1080 (Debug -> 1x1 Full on HDMI) */
/* lvfix: RAW was turned off by the player (holding REC/LV) => an HDMI set with topology 3 may stay */
extern volatile uint32_t __attribute__((weak)) lvfix_raw_hold;
#define PH_HOLD (&lvfix_raw_hold && lvfix_raw_hold)
static void ph_hold(int on) { if (&lvfix_raw_hold) lvfix_raw_hold = on ? 1u : 0u; }
/* mlv_lite: [10] = memory held (1 shoot | 2 SRM); the session waits for 0 before it allocates */
extern volatile uint32_t __attribute__((weak)) mlvl_mem[11];

/* === Player on HDMI 1080 ===
 * Why the image works by itself: HW path = source from memory => Shrek => SSLT => develop; EEKO computes and starts both the LCD
 * and the HDMI branch every frame (cmd2 always TFT=1 and HDMI=1, ROM FF343F98) => the HDMI canvas shows the same as the LCD,
 * whether the source is the sensor or a slot. HW path health is measured in develop (fingerprint of the develop buffer), not on
 * the LCD; the CPU writes LCD buffers only in lvfix bars_clear, which is idle on an external output.
 * => 1x3: canvas H2 (Same as LCD / Fill width, lvfix_h2 1 = FIRE runs on HDMI too); 3x3: Canon's native canvas 1620x1080 @150,0.
 * OSD: lvplay draws in LCD coordinates 0..720 x 0..480. On HDMI 1080 the BMP is 960x540 (x -120..839, y -30..509, x2 on HDMI)
 * and the native 3x3 image = BMP -45..765 x -30..510 = LCD x9/8 (same scale as the ML menu, bmp_zoom_hdmi_fit) => all lvplay
 * drawing goes through ph_*. Two anchors: to the SCREEN (default: bars, texts at the edges, timeline, help, dialogs, Loading)
 * = LCD x * 4/3 over the whole BMP -120..840 (HDMI 0..1920), y * 9/8; to the IMAGE of native 3x3 (ph_img 1: gallery tile labels,
 * decimation bars) = x9/8 over -45..765. Text width in LCD coordinates = x3/4 resp. x8/9 (centering / right alignment work);
 * a rectangle from x <= 0 / to x + w >= 720 reaches the BMP edge.
 * 1x1 (a1) runs on HDMI only with 1x1 Full (lvfix_x5h); otherwise crop_rec 1x1 => Centre and pl_p5_ok 0.
 * AV / HDMI 480p / mirroring (hdmi_code < 5) => LCD only.
 * Switch pl_hdmi (config lvplay.hdmi, menu "HDMI output"): 0 = the player is LCD only. LCD (hdmi_code < 5): ph_* = identity. */
static CONFIG_INT("lvplay.hdmi", pl_hdmi, 1);   /* default ON: 1x3, 3x3 and the gallery play on HDMI (verified) */
#define PH_HD() (hdmi_code >= 5)                                    /* BMP of HDMI 1080 (960x540): decides the coordinates, independent of the switch */
static int pl_ext(void) { return &lvfix_ext && lvfix_ext; }        /* external output (lvfix) */
/* 1x3 Full from RAM runs (LCD only: lvfix RAM13 - external output => live develop) */
static int pl_ram13(void) { return &crop_ram13_lv && crop_ram13_lv && !pl_ext(); }
/* player allowed on the external output: HDMI 1080 only, not AV */
static int pl_hd_ok(void) { return pl_hdmi && PH_HD() && !(pl_ext() && (lvfix_ext & 0x22u)); }
static int pl7_bit(uint32_t r);   /* below (PL720 enable mask) */
/* lvfix HD7 (always on) keeps HDMI 1080 in 720p HFR in the right aspect */
static int pl7_hdmi(void) { return pl_ext() && pl_hd_ok() && (pl7_bit((uint32_t)shamem_read(0xC0F06804u)) & ~LVPLAY_PL7_NAT) != 0; }
/* PL720 on HDMI 1080 only with the HD7 geometry (te2 (2,0)), i.e. in a running 3x3 HFR LV mode (6804, like pl7_on); native 720p on HDMI never played =>
 * Canon viewer. (crop_mood_hfr(0) is 0 there: an earlier check refused every 720p session on HDMI [measured].) */
static int ph_img = 0;   /* 1 = drawing anchored to the native 3x3 image (only inside pl_gal_badges / pl_dec_bars) */
/* On HDMI 1080 in native 3x3 16:9 (crop_mood_c169: Crop mood 3x3 16:9 / player override 2 | 0x2000) lvfix rewrites set (1,0)
 * => the 1920x1080 canvas = the recorded RAW band 133..1212 over the WHOLE screen (variant T3: rows 136.5..1211).
 * Image = screen => anchoring to the image = anchoring to the screen (x4/3); gallery 4x3 / Q 5x4 inside the band, slot row from
 * the band (gn_row). Captured at session start. */
extern volatile uint32_t __attribute__((weak)) lvfix_c169h;   /* lvfix: 1 (T0) / 2 (T3) = set (1,0) written and owned, 0 = native 3:2 */
static int pl_w169s = 0;   /* 16:9 HDMI session (1 / 2), captured in pl_step at session start */
static int pl_w169(void) { return PH_HD() && pl_w169s; }
static int ph_full(void) { return pl_w169() || (PH_HD() && lg == &lg_720); }   /* the picture is as wide as the HDMI screen: 3x3 16:9, Canon 720p (lvfix HD7) */
static int ph_x(int x) { return PH_HD() ? ((ph_img && !ph_full()) ? -45 + x * 9 / 8 : -120 + x * 4 / 3) : x; }
static int ph_y(int y) { return PH_HD() ? -30 + y * 9 / 8 : y; }
static void ph_rect(int *x, int *y, int *w, int *h, int edge)     /* LCD rectangle => BMP; edge: from x <= 0 / to x + w >= 720 reaches the BMP edge */
{
    if (!PH_HD()) return;
    const int x0 = (edge && *x <= 0) ? BMP_W_MINUS : ph_x(*x), x1 = (edge && *x + *w >= 720) ? BMP_W_PLUS : ph_x(*x + *w);
    const int y0 = ph_y(*y), y1 = ph_y(*y + *h);
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}
static void ph_fill(uint8_t c, int x, int y, int w, int h) { ph_rect(&x, &y, &w, &h, 1); bmp_fill(c, x, y, w, h); }
static void ph_draw_rect(int c, int x, int y, int w, int h) { ph_rect(&x, &y, &w, &h, 0); bmp_draw_rect(c, x, y, w, h); }
/* frame of a button (del_menu_line) */
static void ph_draw_rect_chamfer(int c, int x, int y, int w, int h, int a, int t) { ph_rect(&x, &y, &w, &h, 0); bmp_draw_rect_chamfer(c, x, y, w, h, a, t); }
/* width in LCD coordinates */
static int ph_sw(int f, const char *s) { const int w = bmp_string_width(f, s); return PH_HD() ? ((ph_img && !ph_full()) ? w * 8 / 9 : w * 3 / 4) : w; }
#define bmp_fill(c, x, y, w, h)       ph_fill((c), (x), (y), (w), (h))
#define bmp_draw_rect(c, x, y, w, h)  ph_draw_rect((c), (x), (y), (w), (h))
/* without it the MENU frame stayed in LCD coordinates on HDMI (user) */
#define bmp_draw_rect_chamfer(c, x, y, w, h, a, t)  ph_draw_rect_chamfer((c), (x), (y), (w), (h), (a), (t))
#define bmp_string_width(f, s)        ph_sw((f), (s))
#define bmp_printf(f, x, y, ...)      (bmp_printf)((f), ph_x(x), ph_y(y), __VA_ARGS__)
#define bmp_getpixel(x, y)            (bmp_getpixel)(ph_x(x), ph_y(y))
/* ld_spin (lvfix_api.h) is inline BEFORE the ph_* macros, so it must get its coordinates through ph_x / ph_y like all other drawing;
 * otherwise "Loading" and the texts below it shift against each other on HDMI. LCD: ph_* = identity. */
static void ph_ld_spin(int cx, int cy, int c1, int c2, uint32_t now) { ld_spin(ph_x(cx), ph_y(cy), c1, c2, now); }   /* loading icon (HDMI coordinates) */
#define ld_spin(cx, cy, c1, c2, now)  ph_ld_spin((cx), (cy), (c1), (c2), (now))
static int pl_hd_ses = -1;   /* HDMI state at session start (-1 = outside a session); output change during a session => exit */
/* Outside playback lvplay only runs: pl_tick from the lvfix rl_task 10x/s (sd_watchdog = write to the SD driver when locked;
 * pl_step = state machine + pl_rescan of CF when the menu opens; pl_draw), the key CBRs, and pl_power at the power switch
 * (variables only). */
static CONFIG_INT("lvplay.mute", pl_mute, 0);   /* muted by the button above RATE (Creative photo), stays until unmuted (also across power off) */
static int pl_snd = 5;   /* sound 0 = OFF, 1..5 volume (5 = Canon's level for WAV playback, FF139138) */
static int pl_menu_sel = 0, pl_rt = 1, pl_loop = 0, pl_osd = 0;   /* default OSD = auto hide */
/* HFR clip (> 30.5 fps): 0 = real time with sound (default at every player start), 1 = slow motion 23.976 fps without sound.
 * For HFR clips the sound button (Creative photo) toggles this instead of mute; only with Speed = real time (all frames plays at
 * the decoder pace). */
static int pl_slow = 0;
/* SLOW2: the slow motion toggle went through pl_seek => flush of every read buffer + re-read of
 * the current frame = 290-480 ms without a new frame on every toggle [measured: decode timeline 45 / 48 / 50p; otherwise max 110-184 ms]. The control loop now
 * rebases the clock in place (same task as every other rebase); the buffers read ahead stay. 1 = slow motion, 2 = real time, 0 = nothing pending. */
static volatile int pl_slow_req = 0;
/* SLOW3: real time reads up to ~250 ms of clip ahead of the clock (readers: lead rd_avg + 70 ms, cap 250 ms) and skips frames; slow motion
 * restarted the clock at the SHOWN frame => the nearest buffered frame was 6-15 frames ahead = 0.26-0.62 s without a new frame at 24 fps [measured:
 * 259 / 317 / 622 ms; 622 = 15 frames = the 250 ms cap at 59.94]. Slow motion now continues from the NEWEST frame already read ahead (a forward jump of
 * <= 0.25 s of clip at the toggle; real time skips ~6 frames per shown frame anyway) and releases the older buffers for the readers.
 * SLOW4: with NO ready frame ahead the clock still restarted at the shown frame, while a reader was already fetching a frame
 * rd_avg + 70 ms ahead of the real-time clock (~10 frames) => 0.4-0.46 s without a new frame [measured: every toggle above 250 ms had "from a buffered frame
 * 0": 260 to 460 ms; with a buffered frame max 220 ms in ~27 toggles]. The reader now publishes the frame it fetches (pl_bk / pl_bg when it claims the buffer,
 * state 1); without a ready frame ahead slow motion continues from the oldest frame being read. lvplay_slow3[4]: [0] toggles to slow motion [1] of them
 * continued from a buffered frame [2] frames skipped at the last one [3] from a frame being read. */
volatile uint32_t lvplay_slow3[4];
static volatile int pl_req = 0, pl_pause = 0, pl_clip_req = -1, pl_cur_clip = -1, pl_loading = 0, pl_streaming = 0, pl_need1 = 0;
static volatile int32_t pl_seek_k = -1;
static volatile uint32_t pl_gen = 1, pl_t_base = 0, pl_fr_base = 0, pl_cur_k = 0, pl_cur_fr = 0, pl_eof = 0, pl_skip = 0, pl_t_start = 0, pl_key_t = 0,
                         pl_clear = 0;
static volatile uint32_t pl_W = 0, pl_H = 0;
static int pl_warm = 0;
static char pl_stat[48] = "SET = play";
static char pl_ph[48] = "";
static char pl_msg[64] = ""; static volatile uint32_t pl_msg_t = 0;
static int pl_msg_mute = 0;   /* 1 = messages only to the log (the player itself looks for a playable clip) */
#define PL_MSG(...) do { snprintf(pl_msg, sizeof(pl_msg), __VA_ARGS__); pl_msg_t = pl_msg_mute ? 0u : (uint32_t)get_ms_clock() | 1u; SP(4, pl_msg); } while (0)
#define PE1_TEXT "No clips on the card"   /* empty card (see pl_step) */
#define PL_FAIL_TEXT "playback failed - try again"   /* internal failure of the start (decoder, placement, RAW video off) - no technical text for the user
                                                      * (feedback); the reason is in the log (SP 76 / 78 / 79 / 106). A new PLAY usually works [measured]. */
typedef struct {
    uint32_t v0off, v0sz, fpsn, fpsd, nfr, iso, shut_us, focal, apert, wbmode, kelvin, bpp, black, white, vcls, diso, rh, rw, rp, ay1;
    int32_t disov;
    uint16_t y, mo, d, h, mi, cx, cy;
    char lens[33];
} pl_info_t;
static pl_info_t pl_inf;
static uint32_t pl_x5g[5];   /* x5_geo at the start of a 1x1 session: pitch, RAW height, RAW width, rows above row 0, rows from row 0 (functions near lg_x5) */
static uint32_t pl_x5_doff(void); static uint32_t pl_x5_show(void);
extern volatile int __attribute__((weak)) mlvl_rx, mlvl_ry, mlvl_sx, mlvl_sy;   /* mlv_lite: framing of the recording in the running mode (res, cropPos) */
static int pl_x5_why = 0;   /* why a 1x1 clip does not fit: 1 = 1x3, 2 = other RAW width / format, 3 = larger than the mode frame, 4 = outside the slot */
static uint8_t *pl_hbuf = 0;   /* uncached, 8 kB: headers + scan */
/* -- reads with diagnostics: 4 modes (whole / 1 MB / 256 kB / 64 kB chunks), reopen after an error -- */
static FILE *pl_f[2];
static const uint32_t pl_chunk[4] = { 0u, 1u << 20, 256u << 10, 64u << 10 };
static volatile uint32_t rd_mode[2], rd_okm[2][4], rd_badm[2][4], rd_dead[2], rd_reopen[2]; static volatile int rd_lastr[2][4];
static uint32_t pl_scan_err[2];
/* SD (B:) sticky error flag: sdReadBlk 0xFF6BC848 - drv = 0x39960 (ROM literal 0x6BC360), dev = MEM(drv+4);
 * after one transfer error (160 MHz overclock) dev+0x50 = 1 and dev+0x4C = 1 => every further read returns 0 blocks until restart.
 * Fix: 0x50 = 0, 0x4C = 1 => on the next read Canon runs SD_ReConfiguration (FUN_006bb368) itself under its mutex
 * (like sd_uhs sd_reset). */
static volatile uint32_t sd_clr = 0, sd_f38 = 0, sd_f4c = 0, sd_f50 = 0;
static uint32_t sd_dev(void) { uint32_t d = MEM(0x39960u + 4u); return (d >= 0x1000u && d < 0x40000000u && !(d & 3u)) ? d : 0; }
static void sd_regs_sp(const char *tag)
{
    SP(5, tag, (unsigned)sd_dev(), sd_dev() ? (unsigned)MEM(sd_dev() + 0x38u) : 0, sd_dev() ? (unsigned)MEM(sd_dev() + 0x4Cu) : 0,
        sd_dev() ? (unsigned)MEM(sd_dev() + 0x50u) : 0);
    for (uint32_t a = 0xC0400600u; a <= 0xC0400628u; a += 4u) SP(6, (unsigned)MEM(a)); SP(7);
}
static void pl_sd_fix(void)
{
    uint32_t d = sd_dev(); if (!d) return;
    sd_f38 = MEM(d + 0x38u); sd_f4c = MEM(d + 0x4Cu); sd_f50 = MEM(d + 0x50u);
    if (sd_f50) { MEM(d + 0x50u) = 0; MEM(d + 0x4Cu) = 1; sd_clr++; }
}
static int pl_open(int fi)
{
    if (pl_f[fi]) { FIO_CloseFile(pl_f[fi]); pl_f[fi] = 0; }
    if (pr_path[fi][0]) pl_f[fi] = FIO_OpenFile(pr_path[fi], O_RDONLY | O_SYNC);
    return pl_f[fi] != 0;
}
static int pl_rd1(int fi, uint32_t off, uint8_t *dst, uint32_t sz)   /* 1 = OK, otherwise the FIO result (<= 0 or short read) */
{
    FILE *f = pl_f[fi]; if (!f) return -1000;
    if (FIO_SeekSkipFile(f, (int64_t)off, SEEK_SET) != (int64_t)off) return -1001;
    uint32_t c = pl_chunk[rd_mode[fi]];
    if (!c) { int r = FIO_ReadFile(f, dst, sz); return r == (int)sz ? 1 : (r > 0 ? -2000 - (r >> 10) : r); }
    for (uint32_t o = 0; o < sz; o += c) {
        uint32_t n = sz - o < c ? sz - o : c; int r = FIO_ReadFile(f, dst + o, n);
        if (r != (int)n) return r > 0 ? -3000 - (int)(o >> 16) : r;
    }
    return 1;
}
static int pl_read(int fi, uint32_t off, uint8_t *dst, uint32_t sz)
{
    if (rd_dead[fi]) return 0;
    for (int t = 0; t < 4 && !pr_stop; t++) {
        uint32_t m = rd_mode[fi]; int r = pl_rd1(fi, off, dst, sz);
        if (r == 1) { rd_okm[fi][m]++; return 1; }
        rd_badm[fi][m]++; rd_lastr[fi][m] = r;
        if (fi == 1) {   /* SD: unlock the sticky error flag */
            pl_sd_fix();
            /* No automatic SD clock reduction here: it would slow SD recording until restart; read errors recover (43/43 in a test) */
        }
        msleep(20); pl_open(fi); rd_reopen[fi]++;
        if (m < 3u && rd_badm[fi][m] >= 2u && !rd_okm[fi][m]) rd_mode[fi] = m + 1u;   /* mode never succeeded => smaller chunks */
        else if (m == 3u && rd_badm[fi][3] >= 6u && !rd_okm[fi][3] && fi == 0) { rd_dead[fi] = 1; return 0; }
    }
    return 0;
}
/* -- VIDF scan in 512 B steps, reopen on error -- */
static int pl_scan_f(const char *path, uint32_t fsize, int fid)
{
    uint32_t n0 = pv_n, fo = 0; int retry = 0; uint8_t *buf = pl_hbuf;
    pl_scan_err[fid] = 0;
    FILE *f = FIO_OpenFile(path, O_RDONLY | O_SYNC); if (!f) { pl_scan_err[fid] = 1; return -1; }
    while (fo + 32u <= fsize && pv_n < PV_N) {
        int got = (FIO_SeekSkipFile(f, (int64_t)fo, SEEK_SET) == (int64_t)fo) ? FIO_ReadFile(f, buf, 512) : -1000;
        if (got < 32) {
            if (fid == 1) pl_sd_fix();
            if (retry++ < 3) { FIO_CloseFile(f); msleep(20); f = FIO_OpenFile(path, O_RDONLY | O_SYNC); if (!f) { pl_scan_err[fid] = 2; break; } continue; }
            pl_scan_err[fid] = 3; break;
        }
        retry = 0;
        uint32_t bs = *(uint32_t *)(buf + 4);
        if (bs < 16u || bs > 0x4000000u) { pl_scan_err[fid] = 4; break; }
        if (!memcmp(buf, "VIDF", 4)) {
            uint32_t fs = *(uint32_t *)(buf + 28);
            pv_off[pv_n] = fo + 32u + fs;
            pv_sz[pv_n] = bs - 32u - fs;
            pv_fr[pv_n] = *(uint32_t *)(buf + 16);
            pv_fi[pv_n] = (uint8_t)fid;
            /* audio sync: VIDF with the lowest frame number */
            if (pv_fr[pv_n] < au_sc_frmin) { au_sc_frmin = pv_fr[pv_n]; au_sc_tsv[0] = *(uint32_t *)(buf + 8); au_sc_tsv[1] = *(uint32_t *)(buf + 12); }
            pv_n++;
        } else if (!memcmp(buf, "AUDF", 4) && au_off) { /* audio frame: data after frameSpace (mlv_snd: 0x100 from the block start) */
            uint32_t fs = *(uint32_t *)(buf + 20), fn = *(uint32_t *)(buf + 16), dsz = bs - 24u - fs;
            if (!au_bsz) au_bsz = dsz;
            if (fn < au_sc_fnmin) { au_sc_fnmin = fn; au_sc_tsa[0] = *(uint32_t *)(buf + 8); au_sc_tsa[1] = *(uint32_t *)(buf + 12); }
            if (fn < AU_N) { au_off[fn] = fo + 24u + fs; au_fi[fn] = (uint8_t)fid; if (fn + 1u > au_n) au_n = fn + 1u; }
        } else if (!memcmp(buf, "WAVI", 4) && !au_rate) au_wavi(buf);
        fo += bs;
    }
    if (f) FIO_CloseFile(f);
    return (int)(pv_n - n0);
}
/* -- MLV headers: MLVI RAWI EXPO LENS RTCI WBAL (up to the first VIDF) -- */
static uint32_t pl_push_of(uint32_t black, uint32_t white);   /* defined below */
/* First frame block => its offset and size (thumbnail without a scan) and cropPosX/Y (mlv_lite: data starts at (cx/8*14 B, row cy) of the RAW
 * buffer); h = block header at file offset fo, bs = block size; 0 = another block */
static int pl_vidf0(const uint8_t *h, uint32_t bs, uint32_t fo)
{
    if (bs < 64u || bs > 0x4000000u || memcmp(h, "VIDF", 4)) return 0;
    const uint32_t fs = *(const uint32_t *)(h + 28);
    pl_inf.v0off = fo + 32u + fs;
    pl_inf.v0sz = bs - 32u - fs;
    pl_inf.cx = *(const uint16_t *)(h + 20);
    pl_inf.cy = *(const uint16_t *)(h + 22);
    return 1;
}
static int pl_head(ser_mlv_t *m)
{
    memset(&pl_inf, 0, sizeof(pl_inf)); pl_inf.fpsn = 24000; pl_inf.fpsd = 1001; au_fmt = au_ch = au_rate = au_bits = 0;
    FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) return 0;
    int got = FIO_ReadFile(f, pl_hbuf, 8192); FIO_CloseFile(f);
    if (got < 64 || memcmp(pl_hbuf, "MLVI", 4)) return 0;
    uint32_t fo = 0;
    while (fo + 32u <= (uint32_t)got) {
        uint8_t *h = pl_hbuf + fo; uint32_t bs = *(uint32_t *)(h + 4);
        if (pl_vidf0(h, bs, fo)) break;
        if (bs < 16u || bs > 0x4000000u) break;
        int whole = fo + bs <= (uint32_t)got;
        if (!memcmp(h, "MLVI", 4) && whole) { pl_inf.vcls = *(uint16_t *)(h + 32); pl_inf.nfr = *(uint32_t *)(h + 36);
            if (*(uint32_t *)(h + 44) && *(uint32_t *)(h + 48)) { pl_inf.fpsn = *(uint32_t *)(h + 44); pl_inf.fpsd = *(uint32_t *)(h + 48); } }
        /* RAWI raw_info.active_area.y1 (top OB band of the recording) */
        if (!memcmp(h, "RAWI", 4) && whole) {
            m->xr = *(uint16_t *)(h + 16);
            m->yr = *(uint16_t *)(h + 18);
            pl_inf.bpp = *(uint32_t *)(h + 44);
            pl_inf.rh = *(uint32_t *)(h + 28);
            pl_inf.rw = *(uint32_t *)(h + 32);
            m->inf_rw = (uint16_t)pl_inf.rw;
            pl_inf.rp = *(uint32_t *)(h + 36); /* RAW buffer of the recording; also stored in the list (gallery, .THM) */
            pl_inf.black = *(uint32_t *)(h + 48);
            pl_inf.white = *(uint32_t *)(h + 52);
            pl_inf.ay1 = *(uint32_t *)(h + 72);
        }
        /* RAWC binning_y + skipping_y (mlv_lite copies raw_capture_info: crop_rec 3x3 / 1x3, raw.c Canon 720p 5) */
        if (!memcmp(h, "RAWC", 4) && whole) m->inf_sy = (uint8_t)(h[26] + h[27]);
        if (!memcmp(h, "EXPO", 4) && whole) { pl_inf.iso = *(uint32_t *)(h + 20); pl_inf.shut_us = *(uint32_t *)(h + 32); }
        if (!memcmp(h, "LENS", 4) && whole) {
            pl_inf.focal = *(uint16_t *)(h + 16);
            pl_inf.apert = *(uint16_t *)(h + 20);
            memcpy(pl_inf.lens, h + 32, 32);
            pl_inf.lens[32] = 0;
        }
        if (!memcmp(h, "RTCI", 4) && whole) {
            pl_inf.mi = *(uint16_t *)(h + 18);
            pl_inf.h = *(uint16_t *)(h + 20);
            pl_inf.d = *(uint16_t *)(h + 22);
            pl_inf.mo = *(uint16_t *)(h + 24) + 1u;
            pl_inf.y = *(uint16_t *)(h + 26) + 1900u;
        }
        if (!memcmp(h, "WBAL", 4) && whole) { pl_inf.wbmode = *(uint32_t *)(h + 16); pl_inf.kelvin = *(uint32_t *)(h + 20); }
        if (!memcmp(h, "WAVI", 4) && whole) au_wavi(h);   /* audio format (WAVI) */
        /* dual ISO clip (dual_iso in PREPARING) */
        if (!memcmp(h, "DISO", 4) && whole) { pl_inf.diso = *(uint32_t *)(h + 16); pl_inf.disov = *(int32_t *)(h + 20); }
        fo += bs;
    }
    if (!pl_inf.v0sz) {   /* first VIDF beyond the first 8 kB (e.g. crop "@0,0" => does not fit) => walk the block chain in the file */
        FILE *f2 = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); int n = 0;
        for (; f2 && n < 512; n++) {
            if (FIO_SeekSkipFile(f2, (int64_t)fo, SEEK_SET) != (int64_t)fo || FIO_ReadFile(f2, pl_hbuf, 32) != 32) break;
            uint8_t *h = pl_hbuf; uint32_t bs = *(uint32_t *)(h + 4);
            if (pl_vidf0(h, bs, fo)) break;
            if (bs < 16u || bs > 0x4000000u) break;
            fo += bs;
        }
        if (f2) FIO_CloseFile(f2);
        SP(8, m->path, pl_inf.v0sz ? "found" : "NOT FOUND", n, (unsigned)fo, pl_inf.cx, pl_inf.cy);
    }
    /* gallery info; real bit depth (crop_rec Bit depth / lossless 12-8 bit = RAWI 14 + lower white: 8 bit 2250 => 14 - 6) */
    m->inf_nfr = pl_inf.nfr;
    m->inf_fps1k = pl_inf.fpsd ? (uint32_t)((uint64_t)pl_inf.fpsn * 1000u / pl_inf.fpsd) : 0u;
    m->inf_bpp = (uint8_t)(pl_inf.bpp == 14u ? 14u - pl_push_of(pl_inf.black, pl_inf.white) : pl_inf.bpp);
    m->inf_y = pl_inf.y;
    m->inf_mo = (uint8_t)pl_inf.mo;
    m->inf_d = (uint8_t)pl_inf.d;
    m->inf_h = (uint8_t)pl_inf.h;
    m->inf_mi = (uint8_t)pl_inf.mi;
    m->inf_ok = 1;
    /* DI1: Dual ISO = DISO block with dualMode != 0 (dual_iso.mo queues it in PREPARING, mlv_lite writes it with the header blocks [measured: "DISO 1 6"]),
     * EXCEPT an absolute Recovery ISO equal to the Canon ISO (index 0..6 = ISO 100..6400; old clips: no effect, e.g. "DISO 1 4" @ ISO 1600) */
    m->inf_diso = !pl_inf.diso ? 1u : (pl_inf.disov >= 0 && pl_inf.disov <= 6 && pl_inf.iso == (100u << pl_inf.disov)) ? 1u : 2u;
    return 1;
}
/* Every file of a clip counts only its own frames (mlv_lite finish_chunk), so a clip recorded to CF + SD showed the length and MB of the
 * CF file alone. Called once per selected clip from the gallery loop: inside the session, like the .M00 access of pl_load. The CF size
 * comes from the open file, the 32-bit size of the directory entry wraps above 4 GiB. */
static void gal_parts(ser_mlv_t *m)
{
    char p[64]; uint32_t sz = 0, nx = 0; int64_t tot = 0;
    FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC);
    if (f) { tot = FIO_SeekSkipFile(f, 0, SEEK_END); FIO_CloseFile(f); }
    if (tot < (int64_t)m->size) tot = m->size;
    snprintf(p, sizeof(p), "%s", m->path); { const int l = strlen(p); p[0] = 'B'; p[l - 3] = 'M'; p[l - 2] = '0'; p[l - 1] = '0'; }
    m->span = (FIO_GetFileSize(p, &sz) == 0) ? sz : 0;
    if (m->span >= 64u && (f = FIO_OpenFile(p, O_RDONLY | O_SYNC))) {
        if (FIO_ReadFile(f, pl_hbuf, 64) == 64 && !memcmp(pl_hbuf, "MLVI", 4)) nx = *(uint32_t *)(pl_hbuf + 36);   /* videoFrameCount */
        FIO_CloseFile(f);
    }
    m->inf_nfx = nx; m->inf_mb = (uint32_t)((tot + m->span) >> 20); m->inf_sp = 1;
}
/* ML printf has no %-Ns / %-Nd alignment (prints "-14s" literally) => pad with spaces here */
static const char *pl_pad(const char *src, int w)
{
    static char rb[6][72];
    static int ri = 0;
    char *o = rb[ri++ % 6];
    int n = 0;
    while (src[n] && n < 70) {
        o[n] = src[n];
        n++;
    }
    while (n < w && n < 70) o[n++] = ' ';
    o[n] = 0;
    return o;
}
static const char *pl_base(const char *p) { const char *b = p; for (const char *q = p; *q; q++) if (*q == '/') b = q + 1; return b; }
/* 1x3 clip = taller than wide (1x3 2.46 1920x2340, 16:9 1360x2296; 3x3 1920x1080/1280). Checking only for 1920x2340 sent
 * 16:9 clips to native 3x3 with stretched edge columns. */
static int pl_tall(ser_mlv_t *m) { return m->yr > m->xr; }
/* Clips larger than any slot mode (wider than 4096 or taller than 2400): 5.7K 1.53 plays via pl_af and 5.8K via pl_og (below);
 * any other such clip cannot be played. */
static int pl_fullres(ser_mlv_t *m) { return m->xr > 4096u || m->yr > 2400u; }
static int32_t pl_13base = 0;   /* (cy+1)*D_PITCH + cx/8*14 - 266 (offset against the calibrated pr_xoff of a 1920 @152,60 clip) */
static uint32_t pl_dec_n = 780u;   /* rows of a 1x3 clip after 3:1 decimation (height / 3) */
static int pl_nat_fit(ser_mlv_t *m)   /* clip fits the native LV path (rows 0..H-1 of the IN-A input, 2080 px) */
{
    uint32_t H = lf->nat_H() ? lf->nat_H() : 1290u;
    /* the part below H is cut by IN-A, like in the live preview (1x3 too: 2280 of 2400) */
    return pl_inf.v0sz && m->xr >= 640u && !(m->xr & 7u) && !(pl_inf.cx & 7u) && pl_inf.cx + m->xr <= 2080u && pl_inf.cy + 1u + 64u < H &&
           pl_inf.cy + 1u + m->yr <= D_ROWS + 64u && !pl_tall(m);
}
static int pl_13_fit(ser_mlv_t *m)   /* any 1x3 crop (2.46, 16:9, 2.39 ...) that fits the 1x3 slot */
{
    return pl_tall(m) && pl_inf.v0sz && m->xr >= 640u && !(m->xr & 7u) && !(pl_inf.cx & 7u) && pl_inf.cx + m->xr <= 2080u &&
           pl_inf.cy + 1u + m->yr <= D_ROWS + 64u;
}
/* A Crop mood "5.7K 1.53" clip (1x3 anamorphic full-res 1920x3760, RAW 2080x3820 pitch 3640) is taller than the 1x3 slot
 * (D_ROWS + 64 rows) => it plays in NATIVE 1080p 3x3 decimated: lvfix RD reads every 3rd slot row (api hw_rd 3, row0)
 * => 1920 x 1253 square pixels, develop/Shrek at native 2080 px (lvfix unchanged). A frame is 6.59-6.62 MB > PL_SBSZ_13
 * => an AF session uses PL_SBSZ_X5 resources and a slot sized for the clip (pl_session), 2 slots. Gallery: AF clips stay a
 * grey tile (gal_fit). */
#define PL_AF_HMAX 3840u   /* clip height: the image (yr/3) must fit the IN-A rows of native (H ~1288) and the decoder WR yb = H - 1 <= 4095 (ROM) */
/* after pl_head(m) */
static int pl_af(ser_mlv_t *m)
{
    return pl_tall(m) && !pl_13_fit(m) && pl_inf.v0sz && m->xr >= 640u && !(m->xr & 7u) && !(pl_inf.cx & 7u) && pl_inf.cx + m->xr <= 2080u &&
           m->yr <= PL_AF_HMAX;
}
static uint32_t pl_rb_rows = 0;   /* slot rows of the ring allocated in this session (pitch D_PITCH; 1x1 x5 = 0) */
/* session has AF slots (2 slots, PL_SBSZ_X5 resources); clip that already caused a session restart (guard against a loop) */
static int pl_af_ses = 0, pl_af_rlc = -1;
static uint32_t pl_sbsz, pl_pitch, pl_nring, pl_ring_sz;   /* forward declaration; defined with values near PL_SBSZ (below) */
static int gn_row(int by);   /* defined near the gallery: BMP row => IN-A / slot row in native */
/* Placement of an AF clip in native. The image (yr/3 rows) is centred on the IN-A rows visible on the LCD (gn_row 0..480,
 * measured 37..1310; the image is not cropped); top is ODD (Bayer phase as in decimated playback: Shrek row k carries the phase
 * of raw row k-1). The clip starts at slot row R0 = cy + 1 (as native), shifted by an even number of rows when the reader would
 * start before the slot (R0 - 3*top < 0; the content of read row R0 - 3*top + 3k = clip row 3(k - top) does not depend on R0).
 * Returns the slot rows needed (decoder write R0 + yr, RD read from R0 - 3*top: (H + 62) rows step 3; lvfix RD hook:
 * hi = s2 + (yb*3 + 1)*xb, yb = H + 61). */
static int pl_af_geo(ser_mlv_t *m, uint32_t H, int *top, int *r0)
{
    const int n = (int)(m->yr / 3u), v0 = gn_row(0), v1 = gn_row(480);
    int t = (v1 - v0 >= n) ? v0 + (v1 - v0 - n) / 2 : ((int)H - n) / 2;
    if (t + n > (int)H + 61) t = (int)H + 61 - n;
    if (t < 1) t = 1;
    t |= 1;
    int R = (int)pl_inf.cy + 1; while (R < 3 * t) R += 2;
    *top = t; *r0 = R;
    const int wr = R + (int)m->yr, rd = R - 3 * t + 3 * ((int)H + 61) + 1;
    return wr > rd ? wr : rd;
}
/* A Crop mood "5.8K 3:2" clip (1x1 open gate 5784x3856 @144,66, LJ92 14 bit) plays in NATIVE 1080p 3x3 via a COMPACT copy.
 * The HW decoder handles 5.8K (decode ~224 ms with LV paused, ~231 ms in live LV, WR exact). A torn frame must never be shown.
 *  - the decoder writes into 1 large slot (clip at its position in a "virtual RAW" with the clip pitch xb = 10 122 B, 1 SRM block,
 *    srm_malloc FIRST); this slot is NEVER displayed;
 *  - after the decode the CPU picks exactly what the live 5.8K Full preview would read (IN-A row j = RAW PL_OG_R0 + 3j, a 14 B tile
 *    (8 px) every 42 B (24 px) from PL_OG_C0, 260 tiles = 3640 B) into a compact buffer 3640 B x (H + 62) rows = an ordinary
 *    native slot (lvfix RD unchanged, no pattern in lvfix);
 *  - 2 compact buffers: the copy goes to the one RD is NOT reading; the RD source (ser_show) switches only after the whole copy
 *    + D-cache clean => no tearing, no half frames.
 *  The next copy into the previously shown buffer starts only after the next decode (>= 224 ms), long after RD (1 VD) finished it.
 *  Decode and copy run one after the other (the decoder never overwrites the slot being copied). Resources 2 x PL_SBSZ_OG from
 *  shoot memory (tmp_malloc). Never shoot_malloc_suite, nothing outside the allocation.
 *  Not 2 large slots (RD pattern over the slot): a second SRM block in native during playback is unmeasured, and tearing was seen
 *  when only 1 slot was obtained. */
static int pl_og_ses = 0;   /* session has the 5.8K slot / resources / pitch and the compact buffers */
/* VS2: largest VIDF payload mlv_lite writes for the clip (mlv_lite max_frame_size: uncompressed 14-bit frame, 85 % above 10 MiB);
 * 5.8K at ISO 25600 = 30.6 MB, the fixed 23 MiB refused the first frame [measured]. 5.8K sources = that size, 23 to 31 MiB:
 * the core reports a constant 31.5 MiB of free shoot memory, so tmp_malloc never even tries a request above 32 766 975 B
 * (31.5 MiB - 256 kB - 1 kB); the full 33.2 MB were refused in 60 of 61 sessions and every clip with a frame over 23 MiB
 * did not start [measured]. If the sources and compact buffers have no room, the session falls back to 23 MiB. */
#define PL_SBSZ_OGMAX (31u * 1024u * 1024u)
static uint32_t pl_og_sbsz(const ser_mlv_t *m)
{
    uint32_t p = (64u + (uint32_t)m->xr * m->yr / 8u * 14u + 4u + 511u) & ~511u;
    p = (p > 10u * 1024u * 1024u ? p / 100u * 85u : p) & ~4095u;
    return p < (23552u * 1024u) ? (23552u * 1024u) : p > PL_SBSZ_OGMAX ? PL_SBSZ_OGMAX : p;
}
/* after pl_head(m) */
static int pl_og(ser_mlv_t *m)
{
    return lf && !pl_tall(m) && pl_inf.v0sz && pl_inf.bpp == 14u && m->xr > 4096u && m->xr <= 6144u && !(m->xr & 7u) && !(pl_inf.cx & 7u) && m->yr >= 1000u &&
           m->yr <= 4096u;
}
#define PL_OG_R0 (-23)    /* = lvfix og2_r0 (measured Bayer phase): RAW row for IN-A row 0 - change only together with lvfix */
#define PL_OG_C0 (-518)   /* = lvfix og2_c0: byte offset of the row start (-296 px) - change only together with lvfix */
#define PL_OG_RDL (259u * 42u + 14u)   /* 10 892 B: read span of one pattern row (260 tiles of 14 B with a 42 B step) */
/* 5.8K slot geometry. The clip starts at slot row h0 (the smallest such that the pattern does not start before the slot);
 * s0 = offset of IN-A row 0 / tile 0 within the slot. Returns slot bytes (pattern read (H + 62) rows step 3
 * + decoder write h0 + yr rows). */
static uint32_t pl_og_geo(ser_mlv_t *m, uint32_t H, uint32_t *P, uint32_t *h0, uint32_t *s0)
{
    const int32_t p = (int32_t)(m->xr / 8u * 14u), cxb = (int32_t)(pl_inf.cx / 8u * 14u), cy = (int32_t)pl_inf.cy;
    int32_t k = 0; while ((k - cy + PL_OG_R0) * p + PL_OG_C0 - cxb < 0) k++;
    *s0 = (uint32_t)((k - cy + PL_OG_R0) * p + PL_OG_C0 - cxb);
    const uint32_t rd = *s0 + 3u * (H + 61u) * (uint32_t)p + PL_OG_RDL, wr = ((uint32_t)k + m->yr) * (uint32_t)p;
    *P = (uint32_t)p; *h0 = (uint32_t)k;
    return rd > wr ? rd : wr;
}
static uint8_t *pl_ogc[2]; static uint32_t pl_ogc_i = 0, pl_ogc_rows = 0, pl_ogc_show = 0, pl_og_s0 = 0;   /* 5.8K compact buffers */
#define OG_W(x) (*(const volatile uint32_t *)(x))
#define OG_H(x) ((uint32_t)*(const volatile uint16_t *)(x))
/* 14 B (8 px) from the uncached slot: 4 reads and 4 writes (words where aligned; both addresses even) */
static inline void pl_og_tile(uint8_t *d, const uint8_t *q)
{
    uint32_t h0, h1, h2, h3, h4, h5, h6;
    if (!((uint32_t)q & 2u)) {
        const uint32_t a = OG_W(q), b = OG_W(q + 4), c = OG_W(q + 8);
        h0 = a & 0xFFFFu;
        h1 = a >> 16;
        h2 = b & 0xFFFFu;
        h3 = b >> 16;
        h4 = c & 0xFFFFu;
        h5 = c >> 16;
        h6 = OG_H(q + 12);
    } else {
        const uint32_t b = OG_W(q + 2), c = OG_W(q + 6), e = OG_W(q + 10);
        h0 = OG_H(q);
        h1 = b & 0xFFFFu;
        h2 = b >> 16;
        h3 = c & 0xFFFFu;
        h4 = c >> 16;
        h5 = e & 0xFFFFu;
        h6 = e >> 16;
    }
    if (!((uint32_t)d & 2u)) {
        *(uint32_t *)d = h0 | h1 << 16;
        *(uint32_t *)(d + 4) = h2 | h3 << 16;
        *(uint32_t *)(d + 8) = h4 | h5 << 16;
        *(uint16_t *)(d + 12) = (uint16_t)h6;
    } else {
        *(uint16_t *)d = (uint16_t)h0;
        *(uint32_t *)(d + 2) = h1 | h2 << 16;
        *(uint32_t *)(d + 6) = h3 | h4 << 16;
        *(uint32_t *)(d + 10) = h5 | h6 << 16;
    }
}
static volatile uint32_t pl_pwr_ev;   /* (defined below, near the power switch hook) */
/* decoded slot => the compact buffer RD is not reading; returns its address for ser_show (only after the whole copy) */
static uint32_t pl_og_pack(const uint8_t *slot)
{
    if (pl_pwr_ev) return pl_ogc_show;   /* after the power switch nothing (not even sync_caches) - the shown frame stays */
    const uint32_t P = pl_pitch, Hn = lf->nat_H() ? lf->nat_H() : 1288u, rows = Hn + 62u < pl_ogc_rows ? Hn + 62u : pl_ogc_rows;
    uint8_t *d0 = (uint8_t *)((uint32_t)pl_ogc[pl_ogc_i] & ~0x40000000u);   /* write through the cached alias (fast), then clean the D-cache */
    const uint8_t *s0 = (const uint8_t *)(((uint32_t)slot | 0x40000000u) + pl_og_s0);   /* uncached read (data written by the decoder DMA) */
    for (uint32_t j = 0; j < rows; j++) {
        const uint8_t *q = s0 + j * 3u * P; uint8_t *d = d0 + j * D_PITCH;
        for (uint32_t k = 0; k < 260u; k++, q += 42, d += 14) pl_og_tile(d, q);
    }
    sync_caches();   /* clean D-cache => the whole compact frame is in RAM BEFORE RD switches */
    pl_ogc_show = (uint32_t)pl_ogc[pl_ogc_i] & ~0x40000000u; pl_ogc_i ^= 1u;
    return pl_ogc_show;
}
/* LJ92 + fits the running LV (lg descriptor); 1x3 1920x2340; in native: 1080p (3x3) clips */
static int pl_fmt_ok(ser_mlv_t *m) { return (pl_inf.vcls & 0x20u) && lg->fits(m); }
/* Play from anywhere: clip type from the header (1 = 1x3 1920x2340, 2 = native 1080p, 0 = not playable); if it differs from the
 * running LV, crop_rec crop_mood_play() switches the mode (cover "Applying" + zoom bounce) and the original mode is restored after
 * playback. Without crop_rec (weak symbol) there is no mode switch. */
extern int __attribute__((weak)) crop_mood_play(int mode); int display_is_on(void);
extern int __attribute__((weak)) crop_preset_index;   /* crop_rec: effective preset, 1 = 1x3 */
static void pl_wlog(const char *t);
/* PLWAIT line #id of the kit */
#define PW(id, ...)                                                                           \
    do {                                                                                      \
        const struct lvplay_dlog *d_ = lvplay_dl;                                             \
        if (d_ && lf && !pl_shut && !pl_pwr_ev && d_->wready()) d_->wlogf(id, ##__VA_ARGS__); \
    } while (0)
static volatile int pl_xm_state = 0, pl_xm_want = 0, pl_xm_active = 0, pl_xm_checked = 0, pl_relaunch = -1, pl_raw_carry = 0, pl_xm_restore = 0;
static volatile int pl_raw_after = 0;   /* turn RAW video on only after the mode returned */
static volatile int pl_xm_r = -99;   /* result of the last pl_lv_goto (start at once only after success) */
/* timeline marks: restart, waiting for the target, first hivt_ready during preparation, first healthy FIRE */
static volatile uint32_t pl_lg_trs = 0, pl_lg_tcil = 0, pl_lg_hivt = 0, pl_fw_h1 = 0;
static volatile int pl_lg_fast = 0;   /* how the mode-switch target was decided: 1 = x5 entry (crop_rec), 2 = C0F06804 equals native, 0 = original criterion */
static volatile uint32_t pl_xr_ms = 0;   /* timeline mark: return - from the request (pl_xm_restore) to the start of the pl_xmode task */
static volatile uint32_t pl_xm_t = 0; static volatile int pl_xm_dark = 0;   /* display turned off because of the return */
/* after pl_head(m); = lg->kind of the mode the clip plays in; 5.7K 1.53 and 5.8K play in native */
static int pl_kind_of(ser_mlv_t *m)
{
    return !(pl_inf.vcls & 0x20u) ? LVM_NONE : pl_13_fit(m) ? LVM_13 : (pl_nat_fit(m) || pl_af(m) || pl_og(m)) ? LVM_NAT : LVM_NONE;
}
/* 3x3 40p (crop_rec timers only, native C0F06804) is NOT a player LV: the native path (RD H + 62 rows, pyramid sets) was measured
 * only at 24p (the H3 -> VD window at 40p is 3.3 ms) => 1080p clips (also 40p) and the gallery play in 3x3 24p via the mode switch
 * (crop_mood_play 2) and the mode returns afterwards. */
extern int __attribute__((weak)) crop_mood_hfr(int cfg);
extern int __attribute__((weak)) crop_mood_og(int cfg);   /* crop_rec: 1 / 2 = LV runs in Crop mood 5.8K / 5.7K 1.53 (the player does not play in it) */
static volatile uint32_t pl_og_take = 0;   /* how many times PLAY was taken in LV 5.8K / 5.7K 1.53 (Crop mood OG), see pl_ready */
/* PL720: player in Canon 720p (Movie rec. size 1280x720 50/60). The session plays INSIDE the
 * running 720p LV (native 720p or a 3x3 HFR preset 45 / 48 / 50 / 59.94 with the HP1 preview) through the native HW path (kind LVM_NAT, lvfix hg_nat:
 * IN-A = shadow + 3 rows, RD H + 62 rows; lvfix PL720 adds the 720p STOP / START lists and Pause/Resume instead of the zoom bounce). No LV mode switch
 * in 720p (crop_mood_play would land in native 720p, the player waited 12 s and cancelled). lvplay_pl7[]: [0] 720p sessions [1] 720p geometry
 * entered (lvfix nat_enter) [2] clips refused in 720p (need 1080p) [3] gallery opened in 720p (first page drawn).
 * Enable mask lvplay_pl720 (.data): one bit per Canon 720p LV mode (pl7_bit, LVPLAY_PL7_*). A mode without its bit keeps
 * the old behaviour (the player does not start in it, PLAY opens the Canon viewer). Default = the modes whose 720p sessions were measured OK
 * (3x3 45 1/1, 50 4/4 [measured]); 48 and 59.94 never played in a healthy LV (refused by an lvfix gate, since removed;
 * the only 59.94 session hung inside an HP1 B stall) and native 720p never played => they follow once lvtest part 24 plays them
 * (the test arms LVPLAY_PL7_ALL and restores the value). */
/* + native 720p (measured: clean 2/2); + 48p (measured: plays 5/5, decode 9.6-10.7/s) */
volatile int __attribute__((used, section(".data"))) lvplay_pl720 = LVPLAY_PL7_NAT | LVPLAY_PL7_45 | LVPLAY_PL7_48 | LVPLAY_PL7_50;
volatile uint32_t lvplay_pl7[4];
/* PH1 (always on): in a 720p player session (lg_720, incl. PS7 and HDMI) stop Canon's AEWB + lvface the Canon way
 * (mlv_lite mlvl_lv_quiet = the More hacks post of REC). Why: the hitches of 720p HFR playback are bursts of 100 % CPU of Canon's LV tasks,
 * AeWb ~29 % of them [measured]; the LV restart at the end of the session restores both (pl7_restart 125/125).
 * [measured: part 24, 9 + 9 sessions]: decode max >= 50 ms PH1 0/9 vs 9/9, decode max 27-36 vs 55-79 ms, slow motion switch freeze
 * <= 99 vs 103-341 ms, slow motion shows every frame (46-53 vs 24-30 frames in 2 s), AEWB back after every session.
 * A stopped AEWB does not recompute the WB => a clip with another Kelvin ends the session and starts it again (pl_load, loop guard pl_kv_rlc).
 * Counters: [0] seen (PL720 stream), [1] AEWB posted, [2] LVFACE posted, [3] guard, [4] post error, [5] AEWB before (last),
 * [6] AEWB after (last, 9 expected), [7] AEWB after the session (last, != 9 expected), [8] stuck (9 after the session),
 * [9] session restarted for a clip with another Kelvin. */
volatile uint32_t lvplay_ph1[10];
static int ph1_act = 0, pl_kv_rlc = -1; static uint32_t ph1_k = 0;
extern int mlvl_lv_quiet(uint32_t *st) __attribute__((weak));
extern int mlvl_aewb_state(void) __attribute__((weak));
/* 6804 of native 720p, 3x3 45 / 48 / 50 / 59.94 [measured] */
static int pl7_bit(uint32_t r)
{
    return r == 0x02B6011Bu   ? LVPLAY_PL7_NAT
           : r == 0x0456011Bu ? LVPLAY_PL7_45
           : r == 0x0438011Bu ? LVPLAY_PL7_48
           : r == 0x03DE011Bu ? LVPLAY_PL7_50
           : r == 0x0343011Bu ? LVPLAY_PL7_5994
                              : 0;
}
static int pl7_720(void) { return video_mode_resolution == 1 && is_movie_mode(); }   /* Canon 720p movie mode (any LV state) */
/* the player plays inside this 720p LV mode */
static int pl7_on(void) { return pl7_720() && (lvplay_pl720 & pl7_bit((uint32_t)shamem_read(0xC0F06804u))) != 0; }
/* PS7: in LV 3x3 59.94 Canon's LV tasks take
 * 89-97 % CPU and the decoder starves (0-1 frames, [measured]); in 50p 300 ms/s stay free and sessions play 5-13 frames/s [measured].
 * PLAY in LV 59.94 (LCD) => crop_rec override 5 | PS7_PI << 16 (RAM only, power-off => 59.94 again) switches LV to 50p by the RS7 Pause/Resume
 * path (never a zoom bounce), the session plays there (804-row clip fits whole: HP1 50p DEV 856), the existing return (pl_xm_restore ->
 * crop_mood_play(0)) switches back; a session never starts in LV 59.94 itself. Constant [measured: 2/2: 8.5 / 9.7 decodes/s, switch
 * 1.67 s, return 1.4 s, HP1 59.94 init and REC after the return OK]. HDMI: not used (the 720p player on HDMI needs lvfix HD7) => Canon viewer.
 * lvplay_ps7[10]: [0] switch requests [1] switch OK (6804 = 50p) [2] switch failed [3] return OK (6804 = 59.94) [4] return to another mode
 * [5] 6804 at the session entry [6] ms of the switch [7] ms of the return [8] session start blocked in 59.94 [9] last crop_mood_play result. */
extern int __attribute__((weak)) crop_mood_h7(int pi);
volatile uint32_t lvplay_ps7[10];
#define PS7_PI 2                 /* cm_frt row CM_FR_H0 + 2 = 3x3 50p (crop_presets_5d3[8]) */
#define PS7_R50 0x03DE011Bu      /* C0F06804 of 3x3 50p */
#define PS7_R59 0x0343011Bu      /* C0F06804 of 3x3 59.94 */
static volatile int pl_ps7_ses = 0;   /* the active mode switch is a PS7 one (the return is counted) */
/* non-blocking (GUI hook) */
static int pl7_sw(void) { return &crop_mood_h7 && pl7_720() && !pl_ext() && (uint32_t)shamem_read(0xC0F06804u) == PS7_R59 && crop_mood_h7(PS7_PI) > 0; }
static int pl7_ok(void) { return pl7_on() || pl7_sw(); }   /* PLAY is taken in this 720p LV (in place or via PS7) */
/* What the display shows of a slot in a 720p session. The develop step takes DEV of the H input rows (lvfix nat_H), centred, and shows them in the right
 * aspect ratio in a band across the whole width; the slot row = display row x DEV / band height. C = crop rows of the mode (720 / 960 / 1080), DEV = C * 107 /
 * 120. LCD band = DEV * 480 / 1273 rows (native 720p is read 3x5 => x 5/3), HDMI 1080 = the canvas 1280 x C * 9/20 of 540 (lvfix HD7), both centred. [measured,
 * LCD snapshots of playback against the clip rows] H 663 / 903 / 999: first row 43 / 54 / 50, band 38..442 / 78..402 / 58..422; columns as in 1080p. */
#define P7_E 512u   /* rows of a slot above the display window while a clip plays: a clip taller than the window (up to 1733 rows) starts above it; 4n */
static int p7_v0 = 0, p7_dev = 0, p7_y0 = 0, p7_yh = 1;   /* first slot row shown, rows shown; first display row of the band, its height (LCD coordinates) */
static void p7_geo(void)   /* session start, after lvfix nat_enter */
{
    const int H = (int)lf->nat_H(), C = H >= 950 ? 1080 : H >= 800 ? 960 : 720, x35 = pl7_bit((uint32_t)shamem_read(0xC0F06804u)) == LVPLAY_PL7_NAT;
    p7_dev = C * 107 / 120; if (p7_dev > H) p7_dev = H;
    p7_v0 = 31 + (H - p7_dev) / 2;
    p7_yh = PH_HD() ? C * 2 / 5 : (x35 ? p7_dev * 5 / 3 : p7_dev) * 480 / 1273;
    p7_y0 = 240 - p7_yh / 2;
}
/* first row of a clip centred in the window v0 + dev (above v0 = the clip is taller): 4n + 1 as in every other mode = Bayer phase and the measured alignment of
 * the decoder output */
static int ctr_row(int v0, int dev, int h) { return ((v0 + (dev - h) / 2 + 1) & ~3) + 1; }
static int p7_row(int h) { return ctr_row(p7_v0, p7_dev, h); }   /* 720p session */
/* running (target) LV mode; PL720: Canon 720p = native path in the running LV */
static int lv_mode_of(uint32_t r6804)
{
    return fire_tgt13() ? LVM_13 : (r6804 == lg_nat.r6804 && !(&crop_mood_hfr && crop_mood_hfr(0))) ? LVM_NAT : pl7_on() ? LVM_NAT : LVM_NONE;
}
/* In native 3x3 16:9 lvfix crops the LCD to RAW rows 133..1212 (= the recording, crop y 132). A 16:9 clip in that band plays
 * cropped (nothing outside the band is visible); the gallery and 3:2 clips would be cut => switch to native 3:2 (crop_mood_play 2:
 * the override turns the 16:9 crop off, crop_rec restarts) and return afterwards (crop_rec query crop_mood_c169). */
extern int __attribute__((weak)) crop_mood_c169(void);
#define C169_CY 132u     /* crop y of a 3x3 16:9 recording (clip row 0 = RAW 133) */
#define C169_RH 1080u    /* rows of the band */
extern volatile uint32_t __attribute__((weak)) lvfix_c169_ok;   /* lvfix: 3x3 16:9 crop allowed (gate, LV fix ON, no HDMI, no fallback active) */
static volatile int pl_xm_169 = 0;   /* switch target = 3x3 WITH the 16:9 crop (crop_mood_play 2 | 0x2000) */
static int pl_c169(void) { return &crop_mood_c169 && crop_mood_c169(); }
static int pl_c169_can(void) { return &crop_mood_c169 && &lvfix_c169_ok && lvfix_c169_ok; }
/* on HDMI 1080 lvfix shows 3x3 16:9 over the whole screen (lvfix_c169_ok on HDMI) */
static int pl_hd169(void) { return pl_ext() && pl_hd_ok() && &lvfix_c169h && pl_c169_can(); }
/* after pl_head(m) */
static int pl_raw720(void);
static int pl_c169_fit(const ser_mlv_t *m)
{
    if (!m->yr || m->yr > C169_RH) return 0;
    /* a clip recorded in Canon 720p is centred by pl_nat_row, in the same rows as in 3:2; on HDMI the band is 1920 px wide, 3:2 only 1620 px */
    if (pl_raw720()) return pl_hd169();
    return pl_inf.cy >= C169_CY && pl_inf.cy + m->yr <= C169_CY + C169_RH;
}
static int pl_p5_ok(void);   /* 1x1 targets allowed (defined below) */
/* 1x3 crop clips play in an LV with the clip geometry (crop_mood_play 1 | g << 16 => lvfix te2 c13x_t[g], LCD like the live LV)
 * instead of the 2.46 frame (black sides), so they reach the screen edges: 5.4K 2.39 / 2.35 (g 1 / 2, readout 0x093A011B, 720x300)
 * and 5.1K 2.20 / 4.7K 2:1 / UHD (g 4 / 5 / 6, readout of 2.46 0x0962011B => slot placement unchanged, te2 crops the clip
 * columns: 720x317 / 720x350 / 720x405; before: 90 / 81 / 92 % of the LCD width). HDMI 1080
 * with the 1x3 preview (lvfix_h2): lvfix has a canvas set for every key, chosen by the same te2 crop as in the live LV. Only with a crop_rec that knows the key
 * (weak crop_mood_13_geo). 2.46 / 4.1K unchanged. Restart loop guard: crop_rec does not confirm the key after the switch (pl_geo_now() != g) => pl_g13_bad++;
 * after PL_G13_MAX the old behaviour (2.46 frame) until power off + log. */
extern int __attribute__((weak)) crop_mood_13_geo(int w, int h);
#define PL_G13_MAX 2
/* key not confirmed; key of the last switch into 1x3 (-1 = none); clip of the last session restart with a crop key */
static int pl_g13_bad = 0, pl_g13_req = -1, pl_g13_rlc = -1;
static int pl_g13_key(int g) { return g == 1 || g == 2 || (g >= 4 && g <= 6); }   /* crop keys the player override takes (crop_mood_play 1 | g << 16) */
static int pl_g13_ok(void) { return &crop_mood_13_geo && (!pl_ext() || (pl_hd_ok() && &lvfix_h2 && lvfix_h2)) && pl_g13_bad < PL_G13_MAX; }
static void pl_g13_miss(const char *kde, int g, int lv)
{
    pl_g13_bad++;
    SP(9, kde, lv, g, pl_g13_bad, PL_G13_MAX, pl_g13_bad >= PL_G13_MAX ? " => 1x3 crops stay in 2.46 until off" : "");
}
/* CS1: the player sets Canon Movie rec. size by itself (crop_rec crop_canon_size, one LV restart). Everything plays in Canon 1920x1080 23.976;
 * 1280x720 stays only for an HFR clip started from the running 3x3 HFR live view (PL720 / PS7, no switch needed). pl_cs_prev = the user's size,
 * set back together with the mode after playback. It is also kept in PLREST.TXT, so a power-off during playback, a switch to photo mode or an
 * open ML menu only postpone the return (pl_cs_late). */
extern int __attribute__((weak)) crop_canon_size(int k);
extern void __attribute__((weak)) crop_canon_size_mark(void);        /* remember the choice before the player changes the size */
extern int __attribute__((weak)) crop_canon_size_back(int kind);   /* 0 = keep the current size: a choice made meanwhile runs in it and not in that one */
extern int __attribute__((weak)) lvfix_bs_over(void);   /* lvfix: the intro screen is over */
static int pl_cs_on = 0;                  /* this ROM can do it (set by pl_step, read in the key hook) */
static volatile int pl_cs_prev = 0;       /* kind to set back, 0 = the size is the user's */
/* crop_mood_play code: 3x3 runs at every Canon 1080p rate, 1x3 / 1x1 at 23.976 */
static int pl_cs_need(int w)
{
    w &= 0xFFFF;
    return pl_cs_on && w && (w & 0xFF) != 5 && ((w & 0xFF) == 2 ? video_mode_resolution != 0 : video_mode_resolution != 0 || video_mode_fps != 24);
}
static int pl_ret_need(void) { return pl_cs_prev || crop_mood_play(0x800) > 0; }   /* the return after playback changes the running LV */
static int pl_xm_can(int k)
{
    return (!pl7_720() || pl_cs_on) && &crop_mood_play != 0 &&
           (k == 2 || ((k == 1 || k == 3) && fire_cfg()) || ((k & 0xFF) == 4 && pl_p5_ok()) ||
               ((k & 0xFFFF) == 1 && pl_g13_key(k >> 16) && fire_cfg() && pl_g13_ok()));
} /* 3 = 1x3 16:9; 4 | preset << 16 = 1x1; 1 | g << 16 = 1x3 with the clip geometry */
/* lvfix draws the LCD by the crop_rec ratio (crop_rec_ratio): 16:9 = crop 278/1360 + H 9/17, V 3/17 => 720x399; others
 * (2.46/2.39/2.35) = whole input => 714x283. EEKO takes te2 only at the LCD path init => a clip of another class = session restart
 * with a switch (crop_mood_play 3 = 1x3 16:9, 1 = 1x3 2.46), the same path as 1x3 <-> 3x3 ("Loading").
 * The gallery assumes 2.46 => switch from 16:9 too. Clip class: 1x3 ratio width*3/height (4.1K 1360x2296 => 1.78). */
extern int __attribute__((weak)) crop_rec_ratio(void);
/* first the crop_rec key by dimensions (2.39 / 2.35 / 2.20 / 2:1 / UHD), otherwise the class by ratio (3 = 16:9, 0 = 2.46 frame) */
static int pl_geo_of(ser_mlv_t *m)
{
    const int g = pl_g13_ok() ? crop_mood_13_geo((int)m->xr, (int)m->yr) : -1;
    if (pl_g13_key(g)) return g;
    uint32_t a = m->yr ? m->xr * 300u / m->yr : 0; return (a >= 170u && a <= 185u) ? 3 : 0;
}
/* crop_mood_play 1x3 code from the geometry key; 0x23 = 1x3 crop without player override (the target of no clip) */
static int pl_tgt13(int g) { return g == 3 ? 3 : (pl_g13_key(g) && pl_g13_ok()) ? (1 | (g << 16)) : g ? 0x23 : 1; }
/* crop_rec geometry key (3 = 16:9; 1/2/4/5/6 = te2 crop 2.39/2.35/2.20/2:1/UHD, the LCD shows only the band) */
static int pl_geo_now(void) { const int g = &crop_rec_ratio ? crop_rec_ratio() : 0; return g > 0 ? g : 0; }
/* Crop mood 1x3 Frame rate 25 = readout of 2296 rows and the FIRE set lm_1x3_25 (lvfix). The player HW path (IN-A pad, RD 2342 rows,
 * 38870, gallery) is calibrated only for 1x3 24p => from 25p LV always switch (crop_mood_play: cm_play_ovr => crop_p25_req 0 =>
 * restart into 24p; the return restores 25p via the crop_rec P25 query). 25p clips (1832x2234 @ 192, 1320x2228) fit the 1x3 24p
 * slot (pl_13_fit) and play there like other 1x3 clips (2.46 class; a narrower clip = narrow black border like 2.39). */
extern int __attribute__((weak)) crop_p25;
static int pl_p25x(void) { return &crop_p25 && crop_p25 == 1; }
/* Target = crop_mood_play code of the mode the clip plays in: 1 = 1x3 2.46, 3 = 1x3 16:9, 2 = 3x3, 4 | preset << 16 = Crop mood
 * 1x1 preset of the clip with Preview Full (crop_rec override in RAM only). A clip with another target than the running mode =>
 * switch like other mode switches (selection + crop_rec zoom bounce; for a 1x1 target then polling crop_rec x1 -> x5 and the a1
 * state machine), back after playback. 1x1 clip = LJ92, not taller than wide, RAW >= 3000 px (RAWI; 3.3K x5 3424 / 3.5K 3744) and
 * recording size = preset (cm_p11t w x h). */
extern int __attribute__((weak)) crop_mood_p11_find(int w, int h, int rw);
extern int __attribute__((weak)) crop_mood_p11_now(void);
extern int __attribute__((weak)) crop_mood_is11(void);
extern const char * __attribute__((weak)) crop_mood_p11_name(int i);
static volatile uint32_t pl_p5_sw = 0, pl_p5_rel = 0, pl_p5_ret = 0, pl_p5_skip3 = 0, pl_p5_loop = 0;
/* A session restart carries RAW OFF over (pl_raw_carry, for 1x3 <-> 3x3), but the a1 state machine does not start without live RAW
 * => for a 1x1 target RAW goes back ON before the switch. */
static volatile int pl_rl_tgt = 0; static volatile uint32_t pl_p5_rawfix = 0;
/* The switch into 1x1 ALWAYS happens with RAW OFF: the RAW buffer 0x4D31A000..0x4DD795A0 overlaps the ExMem1 U1 heap head 0x4D600000,
 * and with RAW ON the switch ended in ERR70 (RscMgr Memory.c:568, corrupted heap header). With RAW OFF the ch4 slurp does not run
 * while the FIRE LV is torn down or x5 is entered; RAW ON only in the target 1x1 (a1 needs live RAW). */
static volatile uint32_t pl_p5_roff = 0, pl_p5_ron = 0;
/* last target switched into (guard: an unconfirmed target is not retried in a loop, 20 s) */
static volatile int pl_p5_lt = 0; static volatile uint32_t pl_p5_lt_t = 0;
/* switch into 1x1 / session restart for a target / return from the 1x1 override / clip played without the mlv_lite frame */
static int pl_p5_again(int t) { if (t && t == pl_p5_lt && (uint32_t)get_ms_clock() - pl_p5_lt_t < 20000u) { pl_p5_loop++; return 1; } return 0; }
/* not on an external output (crop_rec 1x1 => Centre, a1 does not run), except HDMI 1080 with 1x1 Full (lvfix_x5h) */
static int pl_p5_ok(void)
{
    return (!pl_ext() || (pl_hd_ok() && &lvfix_x5h && lvfix_x5h)) && &crop_mood_play && &crop_mood_p11_find && &crop_mood_p11_now && &crop_mood_is11 &&
           &crop_mood_p11_name && lf && lf->ver >= 8;
}
/* after pl_head(m) */
static int pl_p11_of(ser_mlv_t *m)
{
    return (pl_p5_ok() && (pl_inf.vcls & 0x20u) && !pl_tall(m) && pl_inf.rw >= 3000u) ? crop_mood_p11_find((int)m->xr, (int)m->yr, (int)pl_inf.rw) : -1;
}
static int pl_tgt_of(ser_mlv_t *m)
{
    const int k = pl_kind_of(m);
    if (k == LVM_13) return pl_tgt13(pl_geo_of(m));
    if (k == LVM_NAT) return 2; /* 1 | g << 16 for the 1x3 crop keys */
    const int i = pl_p11_of(m);
    return i >= 0 ? (4 | (i << 16)) : 0;
}
/* 25p: 0x13 = 1x3 25p matches no target => switch; 0x23 = 1x3 crop => switch; 1x3 crop LV on LCD = 1 | g << 16 */
static int pl_tgt_now(uint32_t r6)
{
    const int i = pl_p5_ok() ? crop_mood_p11_now() : -1;
    if (i >= 0) return 4 | (i << 16);
    const int c = lv_mode_of(r6);
    return c == LVM_13 ? (pl_p25x() ? 0x13 : pl_tgt13(pl_geo_now())) : c == LVM_NAT ? 2 : 0;
}
static volatile int pl_relaunch_gal = 0, pl_gal_relaunch_req = 0;
/* One continuous "Loading" screen: after entering the player no further loading / LV / Applying screen is visible:
 * black + loading icon + a generic grey text ("Opening player" / "Loading" / "Loading live view"). It runs from the decision to
 * switch (start / clip of another type / exit with return) through the LV restart and the session preparation until the first
 * frame (pl_revealed) or until the return is complete. Same technique as the boot screen / crop_rec cover: a 10 ms watchdog (BMP
 * on, check points black, otherwise redraw into the hidden buffer), clrscr / Canon fb enable / NotifyBox / bmp_off = bx lr
 * (addresses from symbols). */
static volatile int pl_xs_style = 0;   /* screen handed over to the player (drawn by pl_draw, no extra task) */
static volatile uint32_t xs_tfail = 0;   /* the Loading screen task could not be created */
/* 64: Waiting subtitle = reason + "PLAY = cancel" */
static volatile int xs_run = 0; /* xs_on = ps->ui_lock (lvfix then leaves the keys to the player) */
static volatile uint32_t xs_t0 = 0;
static char xs_sub[64] = "";
static volatile int pw_cov;   /* the cover holds while waiting for readiness (defined near the empty-card message) */
static void cov_keep(void); static int cov_fg(void); static int cov_fg2(void); static void img_tick(uint32_t now); static int img_ready(void);
static uint32_t img_n = 0, img_ok_t = 0;   /* changes of the shown buffer since the mode became ready, time of readiness (defined near cov_tick) */
static uint32_t xs_addr[4]; static int xs_ret[4] = { -1, -1, -1, -1 };
static volatile uint32_t ov1_n = 0;   /* sessions without a mode switch started under the protected Loading screen (since boot) */
static volatile uint32_t xs_rd_n = 0, xs_bmpoff_n = 0;   /* per Loading episode: redraws after damaged check points, BMP turned off (PLWAIT log at xs_stop) */
/* HDMI band probe (diagnostics: only with the debug kit, RAM reads): on HDMI the BMP is 960x540 (x -120..839, y -30..509), xs_bad checks
 * only points mapped from the LCD window. Seen on the camera: during Loading the image stayed visible in the top and bottom bands. Each
 * pass of xs_task on HDMI samples 4 band points and 1 window point in the REAL and IDLE buffer (same points as the lvfix cover probe):
 * [0] samples, [1] passes with a band point not black in real, [2] in idle, [3] window point not black in real, [4] in idle. */
static volatile uint32_t xs_pb[5];
static void xs_probe(void) { ld_probe(xs_pb); }
static volatile uint32_t pl_pwr_ev;   /* (defined below, near the power switch hook) */
static volatile uint32_t pl_tfail = 0;   /* task_create failed (task table full), since boot */
extern volatile uint32_t __attribute__((weak)) lvfix_x5cp_tfail;   /* lvfix: the x5 copy task could not be created */
/* Transition cover: palette isolation, the same technique as the core boot screen (src/boot_screen.c bs_palette).
 * While the cover is up, EVERY palette index except our text colours (including 0 = transparent) is opaque black,
 * so nothing drawn into the BMP layer by ML (overlays, bars, frames), Canon or anyone else is visible and live view
 * does not show through. The cover text has its own indexes CV_W / CV_G (0x1C / 0x1D, unused by Canon), otherwise
 * white ML texts would stay visible. Without isolation (HDMI: the palette covers only the LCD; Canon palette table
 * still empty; ML menu shown) the text is drawn with COLOR_WHITE / GRAY(60).
 * Canon rewrites the palette on a GUI change / LV restart, so cov_keep (shadow of index 0) isolates again.
 * End: first clear the BMP (our text), then restore the Canon palette from its copy LCD_Palette[3c+2]
 * (as boot_screen_end). Nothing after the power switch. */
#define CV_W 0x1C
#define CV_G 0x1D
static volatile int cov_want = 0, cov_iso = 0, cov_rdw = 0;
static volatile uint32_t cov_w = 0, cov_k = 0, cov_n = 0, cov_re = 0, cov_ho_t = 0, cov_ho_n = 0, cov_ho_lv = 0, cov_ho_fb = 0, cov_orph = 0;
static int cov_fg(void) { return cov_iso ? CV_W : COLOR_WHITE; }
static int cov_fg2(void) { return cov_iso ? CV_G : COLOR_GRAY(60); }
/* Pause/Resume LV switches the display off and on, and on power-up Canon reloads the palette FROM ITS OWN TABLE
 * LCD_Palette[3c+2] (the core bmp_on / palette_disable(0) read it too), bypassing the shadow register we watch,
 * which undid the isolation (measured). Therefore, while the cover is up, the isolated values are written into this
 * table too (like pu_hb_pal for PU_HB): every reload brings back black + our text. Canon originals are kept in
 * cov_orig (if Canon changes its table under the cover, cov_keep takes the new value as the original); at the end
 * of the cover both the table and the registers are restored. Fixed colours 0xAAYYUUVV (the GUI 86 palette has no
 * white at index 1). */
static uint32_t cov_orig[256];   /* Canon values before isolation (1 kB .bss) */
static volatile uint32_t cov_tab = 0, cov_dsp = 0;   /* counters: Canon changed its table under the cover, display / LV pause transitions under the cover */
/* white Y 235, gray Y 147, opaque black (as the lvfix intro) */
static uint32_t cov_val(int c) { return c == CV_W ? 0x03EB0000u : c == CV_G ? 0x03930000u : 0x03000000u; }
static void cov_pal(int iso)
{
    if (((uint32_t)LCD_Palette[0] & 0xF0000000u) != 0xC0000000u) return;   /* Canon palette table (register, -, value) not set up yet (as core bs_palette) */
    for (int c = 0; c < 0x100; c++) {
        if (iso && !cov_iso) cov_orig[c] = (uint32_t)LCD_Palette[3 * c + 2];   /* first isolation: save the Canon originals */
        const uint32_t v = iso ? cov_val(c) : cov_orig[c];
        LCD_Palette[3 * c + 2] = (int)v;   /* Canon table too (a reload after display on / bmp_on loads the same values) */
        EngDrvOut(LCD_Palette[3 * c], v); EngDrvOut(LCD_Palette[3 * c + 0x300], v);
    }
    cov_k = cov_val(0); cov_w = cov_val(CV_W);
}
static int cov_can(void) { return !PH_HD() && !gui_menu_shown() && ((uint32_t)LCD_Palette[0] & 0xF0000000u) == 0xC0000000u; }
/* text colours changed => full redraw */
static void cov_set(int iso) { if (iso == cov_iso) return; cov_pal(iso); cov_iso = iso; cov_rdw = 1; if (iso) cov_n++; }
extern void overlay_yield(void) __attribute__((weak));   /* lvfix cover service: restores the Canon palette and steps aside */
extern int overlay_keylock(void) __attribute__((weak));   /* lvfix cover is active and swallows keys (cover / boot screen / a1c) */
extern int overlay_a1_tgt(void) __attribute__((weak));   /* lvfix cover: target is 1x1 with a1 (not Centre) */
extern int overlay_hold(void) __attribute__((weak));   /* lvfix: 1 = the first frames of the preview (from RAM / 1x1) are not done => keep the cover */
/* lvfix: 5.8K / 5.7K 1.53 with preview from RAM - 1 = pending (first frame not yet), 0 = none, 2 = done / FAULT */
extern int overlay_og(void) __attribute__((weak));
/* let the lvfix cover step aside BEFORE saving the originals (otherwise black "originals") */
static void cov_begin(void)
{
    if (pl_shut || pl_pwr_ev) return;
    ld_hold(CANON_GUI_HOLD_PLAYER, 2);
    if (&overlay_yield) overlay_yield();
    cov_want = 1;
    if (cov_can()) cov_set(1);
}
/* called from the Loading watcher (10 ms), pl_gui(1) and pl_tick (10x/s); only reads the register shadow and re-isolates if needed */
static void cov_keep(void)
{
    if (!cov_want || pl_shut || pl_pwr_ev) return;
    if (!cov_can()) { cov_set(0); return; }   /* ML menu / HDMI: Canon palette back (the menu must be visible) */
    if (!cov_iso) { cov_set(1); return; }
    {   int chg = 0;   /* Canon wrote a new palette into its table (GUI change) => take it as the original, isolate again */
        for (int c = 0; c < 0x100; c++) { const uint32_t t = (uint32_t)LCD_Palette[3 * c + 2]; if (t != cov_val(c)) { cov_orig[c] = t; chg = 1; } }
        if (chg) { cov_pal(1); cov_tab++; return; } }
    /* display on / end of LV pause => isolate again right away (Canon reloads the palette) */
    {   static int ld = -1, lp = -1; const int d = display_is_on() ? 1 : 0, pz = LV_PAUSED ? 1 : 0;
        if ((ld >= 0 && d != ld) || (lp >= 0 && pz != lp)) { cov_pal(1); cov_dsp++; }
        ld = d; lp = pz; }
    const uint32_t v = (uint32_t)shamem_read(LCD_Palette[0]), vw = (uint32_t)shamem_read(LCD_Palette[3 * CV_W]);
    /* overwritten (Canon / core bmp_on => palette_disable(0)); Canon may leave index 0 at 0, so our CV_W is checked too */
    if ((v && v != cov_k) || (vw && vw != cov_w)) { cov_pal(1); cov_re++; }
}
/* core bmp_on() restores the WHOLE Canon palette (palette_disable(0)) => re-isolate at once under the cover */
static void cov_bmp_on(void) { bmp_on(); if (cov_iso) cov_pal(1); }
/* The second Canon BMP buffer is not cleared: measured, none of our text remains there when the cover ends. */
/* the caller has already erased our text (BMP EMPTY / black) */
static void cov_stop(void) { cov_want = 0; if (!pl_shut && !pl_pwr_ev) { cov_set(0); ld_hold(CANON_GUI_HOLD_PLAYER, 0); } }
/* Loading draws directly into the displayed BMP (real). Drawing into idle (= Canon offscreen) and copying idle -> real
 * without the WinSys lock let whatever Canon composed into the offscreen between our fill and the copy (dialog 86,
 * transparent LV windows) reach the display. Full black only on the first draw and when damage is detected
 * (check points), the subtitle only within its own band, the dots as before => no black-over-black flicker and
 * the Canon offscreen is not used.
 * full: 0 = dots, 1 = whole screen (+ subtitle), 2 = subtitle band only. On HDMI ph_fill (x <= 0 / >= 720) covers
 * the full canvas width. */
/* buffer displayed at the last full draw: Canon flips display <-> offscreen on an LV restart (measured: 1 flip per session with a mode switch) */
static uint32_t xs_real = 0;
static int xs_bad(void)
{
    if ((uint32_t)bmp_vram_real() != xs_real) return 1;   /* after a flip the other buffer, without our text, is shown => redraw everything */
    static const short px[8][2] = { { 4, 4 }, { 715, 4 }, { 4, 475 }, { 715, 475 }, { 360, 40 }, { 360, 440 }, { 100, 240 }, { 620, 240 } };
    for (int k = 0; k < 8; k++) if (bmp_getpixel(px[k][0], px[k][1]) != COLOR_BLACK) return 1;
    if (PH_HD()) {   /* HDMI: the band CENTRES too, in BMP coordinates (no ph_*), as lvfix bs_band_bad / crop_rec cm_ov_task. The mapped points above reach
                      * only the band corners; a clear of the image area (x -45..765) left the top / bottom band centre transparent for the whole cover
                      * (Opening player / Loading live view in 1080p: 254 / 265 and 309 / 356 samples, damage 0 [measured: band probe]) */
        static const short bp[8][2] = { { BMP_W_MINUS + 4, BMP_H_MINUS + 4 }, { 360, BMP_H_MINUS + 4 }, { BMP_W_PLUS - 5, BMP_H_MINUS + 4 },
                                        { BMP_W_MINUS + 4, BMP_H_PLUS - 5 }, { 360, BMP_H_PLUS - 5 }, { BMP_W_PLUS - 5, BMP_H_PLUS - 5 },
                                        { BMP_W_MINUS + 4, 240 }, { BMP_W_PLUS - 5, 240 } };
        for (int k = 0; k < 8; k++) if ((bmp_getpixel)(bp[k][0], bp[k][1]) != COLOR_BLACK) return 1;
    }
    return 0;
}
/* "Press [MENU] to stop deleting" - the button is drawn like SET in the fatal error message (debug.c fatal_set_line) */
static void del_menu_line(int fnt, int y)
{
    /* Under the cover every index except CV_W / CV_G is opaque black => the frame must use a cover colour.
     * Frame + MENU use the text colour (cov_fg2, gray cover) like the Fatal error message (the whole line in one
     * colour); margin next to MENU 5 px (MENU is 18 px wider than SET); inner gap 4 px above / below the text. */
    const int wc = cov_fg2(), fk = FONT(FONT_MED, wc, COLOR_BLACK);
    const char *a = "Press ", *k = "MENU", *b = " to stop deleting";
    const int wa = bmp_string_width(fnt, a), wk = bmp_string_width(fnt, k) + 10, wb = bmp_string_width(fnt, b), h = fontspec_height(fnt) + 8;
    const int x = 360 - (wa + wk + wb) / 2;
    bmp_printf(fnt, x, y, "%s", a);
    bmp_draw_rect_chamfer(wc, x + wa - 1, y - 5, wk + 2, h + 2, 2, 0);
    bmp_draw_rect_chamfer(wc, x + wa, y - 4, wk, h, 1, 0);
    bmp_printf(fk, x + wa + 5, y, "%s", k);
    bmp_printf(fnt, x + wa + wk, y, "%s", b);
}
static void xs_draw(int full, uint32_t now)
{
    int f2 = FONT(FONT_MED, cov_fg2(), COLOR_BLACK);   /* cover colours */
    if (full == 1) { BMP_LOCK( bmp_fill(COLOR_BLACK, 0, 0, 720, 480); ) xs_real = (uint32_t)bmp_vram_real(); }
    {   char sb[64]; snprintf(sb, sizeof(sb), "%s", xs_sub); const int err = pl_msg_t && !strcmp(sb, pl_msg);   /* error message: no dots */
        if (full == 2) BMP_LOCK( bmp_fill(COLOR_BLACK, 0, LD_TXT_Y, 720, fontspec_height(f2)); )
        if (sb[0] && err) { if (full) BMP_LOCK( bmp_printf(f2, 360 - bmp_string_width(f2, sb) / 2, LD_TXT_Y, "%s", sb); )
        } else if (sb[0]) {
            int bad = 0;
            BMP_LOCK(bad = ld_text(f2, 360, LD_TXT_Y, sb, now, full != 0);) if (bad)
            {
                xs_draw(1, now);
                return;
            }
        }
    } /* gray text centred, with animated dots; damaged => everything again */
    ld_spin(LD_SPIN_X, LD_SPIN_Y, cov_fg2(), cov_iso ? CV_G : COLOR_GRAY(40), now);   /* loading icon at the bottom centre (gray) */
    if (full && pl_del_cov && !pl_del_stop && pl_del_n > 1) BMP_LOCK( del_menu_line(f2, LD_TXT_Y + 70); )   /* MENU hint while deleting several clips */
}
static void xs_task(void *unused)
{
    char last[64] = "\x01"; uint32_t ls = 0;
    while (xs_on && !pl_shut && !pl_pwr_ev) {   /* nothing after the power switch: no drawing and no bmp_on (EngDrvOut) */
        uint32_t now = (uint32_t)get_ms_clock();
        cov_keep(); ld_hold_keep(); img_tick(now);
        if (!gui_menu_shown()) {
            if (!bmp_is_on()) { cov_bmp_on(); xs_bmpoff_n++; }
            const int chg = strcmp(last, xs_sub) != 0, rdw = cov_rdw, bad = xs_bad() || rdw; cov_rdw = 0;   /* redraw only on real damage */
            if (bad || chg) { snprintf(last, sizeof(last), "%s", xs_sub); xs_draw(bad ? 1 : 2, now); ls = now; if (bad) xs_rd_n++; }
            else if (now - ls >= 175u) { xs_draw(0, now); ls = now; }   /* dots only */
            if (lvplay_dl && hdmi_code >= 5) xs_probe();   /* diagnostics only (kit) */
        }
        msleep(10);
    }
    xs_run = 0;
}
static void gl86e_stub(int also_redraw); static void gl86e_arm(void);   /* forward declarations, see the enable stub below */
static void xs_start(const char *sub)
{
    snprintf(xs_sub, sizeof(xs_sub), "%s", sub);
    xs_t0 = (uint32_t)get_ms_clock() | 1u;
    if (xs_on) return;
    xs_addr[0] = (uint32_t)&clrscr; xs_addr[1] = (uint32_t)&canon_gui_enable_front_buffer; xs_addr[2] = (uint32_t)&NotifyBox; xs_addr[3] = (uint32_t)&bmp_off;
    for (int i = 0; i < 4; i++) if (i != 1) xs_ret[i] = patch_instruction(xs_addr[i], MEM(xs_addr[i]), 0xE12FFF1Eu, "lvplay: Loading screen");
    gl86e_arm();   /* enable = stub (held until GUI 86 ends; already held when switching clips) */
    canon_gui_disable_front_buffer(0);
    xs_on = xs_run = 1;
    cov_begin(); cov_rdw = 0;   /* palette isolation BEFORE the first draw (the whole screen is opaque black at once) */
    if (!gui_menu_shown()) xs_draw(1, (uint32_t)get_ms_clock());   /* right away, so that not a single intermediate frame is visible */
    void *t = task_create("pl_loading", 0x1a, 0x1000, xs_task, 0);
    /* task not created (task table full, seen with 101/104 entries) => xs_stop would wait 300 ms for nothing */
    if ((uint32_t)t < 0x10000u) { xs_run = 0; xs_tfail++; }
}
/* Counters of the places where lvplay re-opens the Canon compositor gate while GUI 86 is up outside the menu (the
 * "Creative picture" dialog may then reach the BMP). Place: 0 xs_stop, 1 pl_gui(0), 2 pl_xm_task return,
 * 3 quiet restart. Counter + time only (RAM), no change in behaviour. */
void canon_gui_enable_front_buffer(int);
static volatile uint32_t pl_fbo86[4] = { 0 }, pl_fbo86_t[4] = { 0 };
static void pl_fb_enable(int s)
{
    /* CURRENT_GUI_MODE (= PL_GUIMODE) */
    if (*(volatile int *)0x26574 == 86 && !gui_menu_shown()) { pl_fbo86[s]++; pl_fbo86_t[s] = (uint32_t)get_ms_clock(); }
    canon_gui_enable_front_buffer(0);
}
extern volatile uint32_t lvfix_cr86[] __attribute__((weak));   /* lvfix_cr86: lvfix counters of GUI 86 redraws (L1/L0/P/M/N, FBW) */
extern volatile uint32_t lvfix_rl_ph[] __attribute__((weak));   /* lvfix rl_task: [0] phase, [1] ms of the last loop pass (PL9) */
extern volatile uint32_t lvfix_pz7[] __attribute__((weak));    /* lvfix_pz7: lvfix fingerprint of the HDMI zoom copy source */
/* The fingerprint of the decoded frame content ("image frozen" check) is computed by the lvtest sampler from the FRAME event (tapi v11). */
/* While handing over from Loading to the session, the Loading patches (enable / clrscr / NotifyBox / bmp_off = bx lr)
 * are HELD: MLEV_REDRAW during GUI 86 outside the menu with an unpatched canon_gui_enable_front_buffer makes
 * _redraw_do open the gate temporarily and Canon draws dialog 86 ("Creative picture") into the BMP - measured
 * about 200 ms after the hand-over when entering a 3x3 session. Releasing the patches in xs_stop(0) before
 * pl_gui(1) let that redraw through. The Loading task itself ends (task table limit); the patches are released when
 * the image is revealed (first frames / gallery / pause / 3 s), at pl_gui(0) or at the end of the session.
 * Nothing after the power switch (the patches stay, as when powering off during Loading). */
static volatile int xs_keep = 0, xs_hold = 0;
/* GUI 86 enable stub. Measured: when the image was revealed, releasing the canon_gui_enable_front_buffer patch let
 * the core _redraw_do (zebra.c: temporary enable + dialog_redraw + idle_kill_flicker) draw the still-open Canon
 * dialog GUI 86 (= "Creative picture") through the compositor for a few ms. The compositor gate
 * (WINSYS_BMP_DIRTY_BIT_NEG) is cleared by canon_gui_enable_front_buffer; the ROM clears it only in "refresh whole"
 * (lvfix rw_hook; measured 0 times with GUI 86 up) => one choke point for all callers.
 * So enable = stub (B into lvplay: only a counter + caller LR and return; it is also called from the GUI task,
 * which must not block) for the WHOLE time the player holds GUI 86 (from Loading through the reveal up to
 * pl_gui(0)); it is released only after the Canon dialog 86 has really ended (GUI mode != 86 and another dialog
 * handler, 1 s cap). Nothing after the power switch (the patch stays; Canon draws with the gate closed while
 * powering off, as during sensor cleaning). Note: lvfix_cr86 "P" detects only bx lr, so a redraw while the stub is
 * held counts as L1 (= a blocked attempt, not a leak). */
/* n: 0 Loading / xs hold, 1 GUI 86 after the reveal (where the flash used to happen), 2 elsewhere */
static volatile uint32_t gl86e_n[3] = { 0 }, gl86e_lr[4] = { 0 }, gl86e_li = 0, gl86e_t = 0;
static volatile int gl86e_pret = -99; static volatile uint32_t gl86e_ins = 0, gl86e_rb = 0, gl86e_try = 0;
static volatile uint32_t gl86e_wait = 0, gl86e_waitmax = 0, gl86e_cap = 0, gl86e_rel = 0, gl86e_h = 0;
static void __attribute__((noinline)) gl86e_stub(int also_redraw)
{
    const uint32_t lr = (uint32_t)__builtin_return_address(0);
    const int k = (xs_on || xs_hold) ? 0 : pl_gui_grab ? 1 : 2;
    (void)also_redraw;
    gl86e_n[k]++;
    if (k) { gl86e_lr[gl86e_li++ & 3u] = lr; gl86e_t = (uint32_t)get_ms_clock(); }
}
static void gl86e_arm(void)   /* patch enable => B gl86e_stub (ARM, +-32 MB; otherwise bx lr); already held => nothing; never after the power switch */
{
    xs_addr[1] = (uint32_t)&canon_gui_enable_front_buffer;
    if (xs_ret[1] == 0 || pl_shut) return;
    const uint32_t at = xs_addr[1], to = (uint32_t)&gl86e_stub;
    const int32_t off = ((int32_t)to - (int32_t)(at + 8u)) >> 2;
    gl86e_ins = (!(to & 3u) && off >= -0x800000 && off < 0x800000) ? (0xEA000000u | ((uint32_t)off & 0x00FFFFFFu)) : 0xE12FFF1Eu;
    gl86e_try++;
    xs_ret[1] = gl86e_pret = patch_instruction(at, MEM(at), gl86e_ins, "lvplay: enable in GUI mode 86");
    gl86e_rb = MEM(at);   /* readback */
}
/* enable back: only outside Loading, after GUI 86 has really ended (pl_gui(0)) or by the final fallback; never after the power switch */
static void gl86e_release(void)
{
    if (xs_ret[1] != 0 || xs_on || pl_shut) return;
    unpatch_memory(xs_addr[1]); xs_ret[1] = -1; gl86e_rel++;
}
static void xs_unpatch(void)   /* release the held Loading patches (do not open the gate - during GUI 86 pl_gui holds it) */
{
    if (!xs_hold) return;
    /* the enable patch stays held */
    for (int i = 0; i < 4; i++) if (xs_ret[i] == 0 && !(i == 1 && pl_gui_grab)) { unpatch_memory(xs_addr[i]); xs_ret[i] = -1; if (i == 1) gl86e_rel++; }
    xs_hold = 0;
}
static void xs_stop(int reveal_lv)   /* reveal_lv = 1: back to live LV (end); 0 = hand-over to the player (it keeps drawing) */
{
    if (!xs_on) return;
    xs_on = 0; pw_cov = 0;
    {
        PW(0, xs_sub, (int)((uint32_t)get_ms_clock() - xs_t0), (int)xs_rd_n, (int)xs_bmpoff_n, hdmi_code, !reveal_lv, (int)cov_iso, (int)cov_re, (int)cov_tab,
            (int)cov_dsp);
        xs_rd_n = xs_bmpoff_n = 0;
        if (xs_pb[0]) PW(12, (int)xs_pb[0], (int)xs_pb[1], (int)xs_pb[2], (int)xs_pb[3], (int)xs_pb[4]);   /* HDMI band probe */
        for (int k = 0; k < 5; k++) xs_pb[k] = 0; }
    for (int i = 0; i < 30 && xs_run; i++) msleep(5);
    if (xs_keep && !reveal_lv) { xs_hold = 1;
    } /* hold the patches until the image is revealed */
    else
        for (int i = 0; i < 4; i++)
            if (xs_ret[i] == 0 && !(i == 1 && pl_gui_grab)) {
                unpatch_memory(xs_addr[i]);
                xs_ret[i] = -1;
                if (i == 1) gl86e_rel++;
            } /* the enable patch stays held while GUI 86 is grabbed */
    xs_keep = 0;
    if (!xs_hold) pl_fb_enable(0);   /* with held patches enable would be bx lr; pl_gui(1) closes the gate */
    if (reveal_lv) {   /* end of the cover: first the BMP (our text gone), then the Canon palette */
        /* 1x1: the black is handed over to the lvfix a1c cover (covers until live a1 frames; not under ui_lock) - fallback in cov_tick */
        if (cov_iso && lv && lv_dispsize == 5 && is_movie_mode() && !gui_menu_shown() && &overlay_hold &&
            overlay_hold()) { /* Centre: a1c would not take over the black (+800 ms) */
            bmp_fill(COLOR_BLACK, 0, 0, 720, 480);
            cov_stop(); /* only while a1 is not running yet (fallback) */
            cov_ho_t = (uint32_t)get_ms_clock() | 1u;
            cov_ho_n++;
        } else {
            if (cov_iso) bmp_fill(COLOR_EMPTY, 0, 0, 720, 480);
            cov_stop();
            pl_lv_reveal();
        }
    }
}
static uint32_t pl_noff = 0;   /* decode target in native mode = (cy + 1) rows + cx px (1x3: cy 60 => row 61, cx 152 => 266 B - same relation); pl_nat_row */
/* The clip was recorded in Canon 720p (3x3 45 - 59.94, native 3x5): its RAW has at most 1111 rows (C0F06804 of 45p), a 1080p one at least 1212 (cropPosY +
 * height of every 1080p clip in the player logs). Its cropPosY (0-20 [measured]) belongs to the 720p readout and put the picture at the top of the 1080p frame
 * => centred in the rows the display shows. */
static int pl_raw720(void) { return pl_inf.rw == 2080u && pl_inf.rh && pl_inf.rh < 1200u; }   /* after pl_head */
static int pl_nat_row(ser_mlv_t *m)   /* first slot row of a clip played 1:1 (session geometry known: p7_geo / gal_nat_map) */
{
    if (lg == &lg_720) return (int)P7_E + p7_row(m->yr);
    /* rows 37..1310, 16:9 on HDMI 133..1213; the clip is always lower */
    if (lg == &lg_nat && pl_raw720()) return ctr_row(gn_row(0), gn_row(480) - gn_row(0), m->yr);
    return (int)pl_inf.cy + 1;
}
#define PL_DOFF() (lg->doff())
static uint32_t pl_13_doff(void) { return (uint32_t)(pl_13base + (int32_t)pr_xoff); }   /* clip 1920 @152,60 => 61 * D_PITCH + pr_xoff */
static uint32_t pl_nat_doff(void) { return pl_noff; }
static uint32_t pl_kelvin(void) { return (pl_inf.wbmode == 9u && pl_inf.kelvin >= 2500u && pl_inf.kelvin <= 10000u) ? pl_inf.kelvin : 5500u; }
/* load clip c: headers, scan A (+ B .M00), sort, open the files. Called by the reader (or by the session before the tasks start). */
/* FRAME INDEX CACHE (ML/DATA/<clip>.IDX): the A+B scan takes 1-2 s (B on the 96 MHz SD bus 1.0-1.3 s), a cached load ~10 ms.
 * Key = .MLV size + .M00 size + file time. */
#define PLI_MAGIC 0x32494C50u   /* "PLI2": index with AUDF audio blocks; a file with another magic is rescanned once */
static void pl_idx_name(char *o, int n, const char *path)
{
    const char *b = pl_base(path);
    int l = 0;
    char nm[16];
    while (b[l] && b[l] != '.' && l < 8) {
        nm[l] = b[l];
        l++;
    }
    nm[l] = 0;
    snprintf(o, n, "ML/DATA/%s.IDX", nm);
}
/* ML FIO_ReadFile into CACHED memory handles at most 8 kB (otherwise ASSERT count <= 8192) => read in chunks */
static int pl_fread(FILE *f, void *dst, uint32_t n)
{
    if ((uint32_t)dst & 0x40000000u) return FIO_ReadFile(f, dst, n);
    uint8_t *d = (uint8_t *)dst; uint32_t got = 0;
    while (got < n) {
        uint32_t c = n - got > 8192u ? 8192u : n - got;
        int r = FIO_ReadFile(f, d + got, c);
        if (r <= 0) break;
        got += (uint32_t)r;
        if ((uint32_t)r < c) break;
    }
    return (int)got;
}
static int pl_idx_load(ser_mlv_t *m)
{
    char fn[40]; pl_idx_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    uint32_t h[6];
    int ok = FIO_ReadFile(f, h, sizeof(h)) == (int)sizeof(h) && h[0] == PLI_MAGIC && h[1] == m->size && h[2] == m->span && h[3] == m->ts && h[4] > 0u &&
             h[4] <= PV_N;
    if (ok) { uint32_t n = h[4];
        ok = pl_fread(f, pv_off, n * 4u) == (int)(n * 4u) && pl_fread(f, pv_sz, n * 4u) == (int)(n * 4u) && pl_fread(f, pv_fr, n * 4u) == (int)(n * 4u) &&
             pl_fread(f, pv_fi, n) == (int)n;
        if (ok) pv_n = n;
        if (ok && h[5] && au_off) {   /* audio index: [au_n, au_bsz, au_t0_us, 0] + au_off[au_n] + au_fi[au_n] */
            uint32_t a[4];
            ok = h[5] <= AU_N && pl_fread(f, a, 16) == 16 && a[0] == h[5] && pl_fread(f, au_off, a[0] * 4u) == (int)(a[0] * 4u) &&
                 pl_fread(f, au_fi, a[0]) == (int)a[0];
            if (ok) { au_n = a[0]; au_bsz = a[1]; au_t0_us = (int32_t)a[2]; } else { au_idx_reset(); pv_n = 0; } } }
    FIO_CloseFile(f);
    if (!ok) pv_n = 0;
    return ok;
}
static void pl_idx_save(ser_mlv_t *m)
{
    char fn[40]; pl_idx_name(fn, sizeof(fn), m->path);
    FIO_CreateDirectory("ML/DATA");
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t h[6] = { PLI_MAGIC, m->size, m->span, m->ts, pv_n, au_n };
    FIO_WriteFile(f, h, sizeof(h));
    FIO_WriteFile(f, pv_off, pv_n * 4u);
    FIO_WriteFile(f, pv_sz, pv_n * 4u);
    FIO_WriteFile(f, pv_fr, pv_n * 4u);
    FIO_WriteFile(f, pv_fi, pv_n);
    /* audio index */
    if (au_n) {
        uint32_t a[4] = { au_n, au_bsz, (uint32_t)au_t0_us, 0 };
        FIO_WriteFile(f, a, 16);
        FIO_WriteFile(f, au_off, au_n * 4u);
        FIO_WriteFile(f, au_fi, au_n);
    }
    FIO_CloseFile(f);
}
static void pl_merge(uint32_t na);
/* Clips with reduced signal (crop_rec Bit depth 12/10/9/8 = white 6000/2840/2550/2250, ML lossless 12...8 bit =
 * white 5586...2269) are decoded by the HW as 14 bit => preview 2-6 EV too dark. ISO push C0F42744 (ML lv-img-engio
 * ISO_PUSH_REGISTER_D5: whole EV per channel, after the RAW tap - the same register compensates crop_rec during REC
 * 0x02/04/05/06) = round(log2((16200 - black) / (white - black))). 14-bit clip => 0 => no write. */
static volatile uint32_t pl_push = 0, pl_push_w = 0, pl_push_n = 0, pl_push_re = 0, pl_push_pre = 0;
/* ISO push writes in CBR_VSYNC_SETPARAM / of those, register found changed (Canon overwrote it) */
static volatile uint32_t pl_push_spn = 0, pl_push_spfix = 0;
/* ISO push is always applied (no switch). */
static volatile uint32_t pl_push_stop = 0;   /* 1 = the session is ending (before stream_end / LV restart) => no more writes from the tick */
static uint32_t pl_push_of(uint32_t black, uint32_t white)
{
    if (white <= black + 16u || white >= 15000u || black >= 4096u) return 0;
    uint32_t r16 = (16200u - black) * 16u / (white - black), n = 0;   /* 16 x ratio */
    while (n < 7u && r16 >= (23u << n)) n++;   /* 23/16 ~ sqrt(2) => rounding of log2 */
    return n;
}
static void pl_push_tick(void)   /* from pl_tick (lvfix rl_task 10x/s, not from a GUI hook) */
{
    if (pl_push_stop) return;   /* restored synchronously in pl_push_end; the LV restart brings back the Canon register value */
    /* never in the gallery (measured: gallery +6 EV after an 8-bit clip) */
    uint32_t want = (pl_streaming && pl_mode == 0 && lv && !RECORDING) ? pl_push : 0u;
    want = want | (want << 8) | (want << 16) | (want << 24);
    if (want == pl_push_w) { if (want && (uint32_t)shamem_read(0xC0F42744u) != want) { EngDrvOutLV(0xC0F42744u, want); pl_push_re++; } return; }
    if (!pl_push_w) pl_push_pre = (uint32_t)shamem_read(0xC0F42744u);
    EngDrvOutLV(0xC0F42744u, want ? want : pl_push_pre); pl_push_w = want; pl_push_n++;
}
static void pl_push_end(void)   /* before stream_end: original value (once), then nothing (Canon sets its own value on the LV restart) */
{
    pl_push_stop = 1;
    if (PL_FOTO()) pl_push_w = 0;   /* LV has ended, no register writes in photo mode */
    if (pl_push_w && !pl_pwr_ev) { EngDrvOutLV(0xC0F42744u, pl_push_pre); pl_push_w = 0; pl_push_n++; }   /* nothing after the power switch */
}
static volatile int32_t pl_last_nb = -5;   /* VIDF frames in the .M00 of the last session */
static volatile uint32_t sd_wd_n = 0;   /* SD controller lock watchdog (sd_watchdog in pl_tick) */
static void pl_fmt_msg(ser_mlv_t *m)   /* why the clip (after pl_head) cannot play in this session */
{
    if (!pl_inf.v0sz) PL_MSG("%s: empty clip", pl_base(m->path));   /* header without a frame (recording stopped while it was starting) */
    else if (!(pl_inf.vcls & 0x20u)) PL_MSG("%s: uncompressed clip - player needs lossless", pl_base(m->path));   /* Data format 14-bit (no LJ92) */
    else if (lg->kind != LVM_X5 && !pl_tall(m) && pl_inf.rw >= 3000u && pl_ext() && !pl_p5_ok())
        PL_MSG("%s: 1x1 clip - HDMI 1x1 off, use LCD", pl_base(m->path)); /* lvfix_x5h 0 (switch / fallback / INFO line) */
    else {
        if (lg == &lg_720) lvplay_pl7[2]++;
        PL_MSG("%s: cannot be played", pl_base(m->path));
    } /* the player switches the mode by itself, so there is nothing the user could set; the reason is only in the log (pl_load) */
}
static int pl_7_of(ser_mlv_t *m);
static int pl_load(int c)
{
    pl_loading = 1; snprintf(pl_ph, sizeof(pl_ph), "reading clip...");
    for (int q = 0; q < 2; q++) { if (pl_f[q]) { FIO_CloseFile(pl_f[q]); pl_f[q] = 0; } rd_mode[q] = 0; rd_dead[q] = 0; }
    pv_n = 0;
    if (c < 0 || c >= ser_nmlv) { pl_loading = 0; return 0; }
    ser_mlv_t *m = &ser_mlv[c]; pr_m = m; pl_cur_clip = c; pl_menu_sel = c;
    uint32_t t0 = (uint32_t)get_ms_clock();
    if (!pl_head(m)) { PL_MSG("%s: cannot read header", pl_base(m->path)); pl_loading = 0; return 0; }
    if (pl_streaming && lg == &lg_720) {   /* CS1 */
        const int t = pl_7_of(m);
        if (t && pl_xm_can(t & ~0x2000)) { pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1; SP(11, m->path, pl_kind_of(m)); pl_loading = 0; return 0; } }
    /* 1x1 clip of another preset / 1x1 clip in 1x3 / 3x3 / 1x3 or 3x3 clip in a 1x1 session => end the session, switch, start again */
    if (pl_streaming && pl_p5_ok()) {
        const int t = pl_tgt_of(m), nt = pl_tgt_now((uint32_t)shamem_read(0xC0F06804u));
        if (t && t != nt && ((t & 0xFF) == 4 || lg->kind == LVM_X5) && pl_xm_can(t) && !pl_p5_again(t)) {
            pl_relaunch = c; pl_rl_tgt = t; pl_p5_rel++; xs_start("Loading clip"); pl_quit = 1;   /* generic text */   /* restart target */
            SP(10, m->path, m->xr, m->yr, (int)pl_inf.rw, (unsigned)t, (unsigned)nt); pl_loading = 0; return 0; } }
    /* other mode => end the session, switch LV, start again; not from 1x1 */
    if (lg->kind != LVM_X5 && !pl_fmt_ok(m) && pl_streaming && pl_kind_of(m) && pl_kind_of(m) != lg->kind && pl_xm_can(pl_kind_of(m))) {
        pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1; SP(11, m->path, pl_kind_of(m)); pl_loading = 0; return 0; }
    /* loop guard: a second geometry restart for the same 1x3 crop clip means the geometry key was not confirmed */
    if (pl_fmt_ok(m) && pl_streaming && pl_kind_of(m) == LVM_13 && lg->kind == LVM_13) {
        const int g = pl_geo_of(m), gn = pl_geo_now();
        if (pl_g13_key(g) && g != gn && pl_g13_rlc == c) pl_g13_miss("PX8 clip again", g, gn);
        if (pl_geo_of(m) == pl_geo_now()) pl_g13_rlc = -1; }
    /* 1x3 geometry restart (lg 1x3 only, 1x1 path untouched); target with the 1x3 crop key */
    if (pl_fmt_ok(m) && pl_streaming && pl_kind_of(m) == LVM_13 && lg->kind == LVM_13 && pl_geo_of(m) != pl_geo_now() && pl_xm_can(pl_tgt13(pl_geo_of(m)))) {
        pl_g13_rlc = pl_g13_key(pl_geo_of(m)) ? c : -1;
        pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1;
        SP(12, m->path, m->xr, m->yr, pl_geo_of(m), pl_geo_now()); pl_loading = 0; return 0; }
    /* 16:9 crop: clip outside the crop band */
    if (pl_fmt_ok(m) && pl_streaming && lg == &lg_nat && pl_kind_of(m) == LVM_NAT && pl_c169() && !pl_c169_fit(m) && pl_xm_can(2)) {
        pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1;
        SP(13, m->path, m->xr, m->yr, (int)pl_inf.cy); pl_loading = 0; return 0; }
    /* 16:9 crop: 16:9 clip without crop */
    if (pl_fmt_ok(m) && pl_streaming && lg == &lg_nat && pl_kind_of(m) == LVM_NAT && !pl_c169() && pl_c169_can() && pl_c169_fit(m) && pl_xm_can(2)) {
        pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1;
        SP(14, m->path, m->xr, m->yr, (int)pl_inf.cy); pl_loading = 0; return 0; }
    if (!pl_fmt_ok(m)) { pl_fmt_msg(m);
        if (lg->kind == LVM_X5)
            SP(15, pl_x5_why, m->path, m->xr, m->yr, pl_inf.cx, pl_inf.cy, (int)pl_inf.bpp, (int)pl_inf.rw, (int)pl_inf.rh, (int)pl_inf.rp, (int)pl_x5g[2],
                (int)pl_x5g[1], (int)pl_x5g[0], (int)pl_x5g[4], &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1,
                &mlvl_sy ? mlvl_sy : -1);
        SP(16, pl_base(m->path), (int)m->xr, (int)m->yr, (int)pl_inf.cx, (int)pl_inf.cy,
           (int)pl_inf.bpp, pl_kind_of(m), pl_geo_of(m), pl_tall(m), pl_fullres(m), (int)lg->kind, (int)pl_nat, (int)hdmi_code);
        pl_loading = 0; return 0; }
    if (ph1_act && pl_streaming &&
        pl_kelvin() != ph1_k) { /* PH1: AEWB stopped => another Kelvin would keep the WB of the 1st clip => end the session, start it again
                                 * with this clip (LV restart = AEWB back, start = WB of the clip + PH1); generic text. Only for a clip this
                                 * session plays (after the mode relaunches and the refusals: earlier it restarted for a refused 1x3 clip) */
        SP(131, (int)pl_kelvin(), (int)ph1_k, pl_kv_rlc != c ? "RESTART session" : "IDLE (loop guard)");
        if (pl_kv_rlc != c) { pl_kv_rlc = c; lvplay_ph1[9]++; pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1; pl_loading = 0; return 0; }
    }
    const int og = pl_nat && pl_og(m); uint32_t og_h0 = 0, og_s0 = 0;   /* 5.8K in native mode */
    /* a 5.8K session has slot pitch 10 122 B, 2 sources of 23 MiB and a compact buffer; another clip in it (or 5.8K in another session) => restart the session
     */
    if (pl_nat && og != pl_og_ses) {
        SP(17, pl_base(m->path), m->xr, m->yr, og, pl_og_ses, pl_streaming && pl_af_rlc != c ? "RESTART session" : "IDLE");
        /* generic text */
        if (pl_streaming && pl_af_rlc != c) { pl_af_rlc = c; pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1; pl_loading = 0; return 0; }
        PL_MSG("%s: not enough player memory", pl_base(m->path)); pl_loading = 0; return 0; }
    if (og) {
        uint32_t P = 0; const uint32_t Hn = lf->nat_H() ? lf->nat_H() : 1288u, need = pl_og_geo(m, Hn, &P, &og_h0, &og_s0);
        /* never decode / copy outside the slot or the compact buffer (write outside the allocation); pl_og_ses provides the 5.8K buffers */
        if (need > pl_ring_sz || P != pl_pitch || Hn + 62u > pl_ogc_rows || !pl_ogc[0] || !pl_ogc[1]) {
            SP(18, pl_base(m->path), (int)need, (int)P, (int)(Hn + 62u),
               (int)pl_ring_sz, (int)pl_pitch, (int)pl_ogc_rows);
            PL_MSG("%s: not enough player memory", pl_base(m->path)); pl_loading = 0; return 0; }
        pl_af_rlc = -1; pl_og_s0 = og_s0;
    }
    const int af = pl_nat && pl_af(m); int af_top = 0, af_r0 = 0;   /* 5.7K 1.53 in native mode */
    if (af) {
        const uint32_t Hn = lf->nat_H() ? lf->nat_H() : 1288u, need = (uint32_t)pl_af_geo(m, Hn, &af_top, &af_r0);
        /* an AF frame never goes into a smaller slot / source buffer (AF session = PL_SBSZ_X5 source; a write outside the allocation corrupts memory) */
        if (need > pl_rb_rows || !pl_af_ses) {
            SP(19, pl_base(m->path), m->xr, m->yr, (int)pl_inf.cx, (int)pl_inf.cy,
               (int)need, (int)pl_rb_rows, pl_af_ses, (int)pl_sbsz, pl_streaming && pl_af_rlc != c ? "RESTART session, AF slot" : "IDLE");
            /* generic text */
            if (pl_streaming && pl_af_rlc != c) { pl_af_rlc = c; pl_relaunch = c; xs_start("Loading clip"); pl_quit = 1; pl_loading = 0; return 0; }
            PL_MSG("%s: not enough player memory", pl_base(m->path)); pl_loading = 0; return 0; }
        pl_af_rlc = -1;
    }
    pl_W = m->xr; pl_H = m->yr;
    /* clip row R0 (pl_af_geo); 5.8K: clip from row h0, column 0 */
    pl_noff = og ? og_h0 * pl_pitch : (uint32_t)(af ? af_r0 : pl_nat_row(m)) * D_PITCH + pl_inf.cx / 8u * 14u;
    /* 7 conversions = 7 arguments */
    if (lg == &lg_720) {
        char t[96];
        snprintf(t, sizeof(t), "PL720 clip %dx%d: row %d, window %d + %d, LCD %d + %d", m->xr, m->yr, p7_row(m->yr), p7_v0, p7_dev, p7_y0, p7_yh);
        pl_wlog(t);
    }
    if (og) SP(20, pl_base(m->path), m->xr, m->yr,
               (int)pl_inf.cx, (int)pl_inf.cy, (int)pl_pitch, (int)og_h0, (int)og_s0, (int)pl_ring_sz, (int)pl_ogc_rows, (int)lf->nat_H());
    pl_13base = (int32_t)pl_noff - 266; pl_dec_n = m->yr / 3u;
    if (!pl_nat) SP(21, pl_base(m->path), m->xr, m->yr, pl_inf.cx, pl_inf.cy, (int)(pl_13base + (int32_t)pr_xoff), (int)pr_xoff);
    if (pl_nat) SP(22, pl_base(m->path), pl_inf.cx, pl_inf.cy, (int)(pl_noff / pl_pitch), pl_inf.cx / 8 * 14, (int)pl_noff);
    if (lg->kind == LVM_X5)
        SP(23, pl_base(m->path), m->xr, m->yr, pl_inf.cx, pl_inf.cy, (int)pl_inf.rw, (int)pl_inf.rh, pl_inf.cy, (int)(pl_inf.cy + pl_x5g[3]),
            pl_inf.cx / 8 * 14, (int)pl_x5_doff(), (int)pl_x5_show(), (int)pl_x5g[0]);
    pl_dec_clip = af;   /* decode-clip mode (every 3rd row in native mode) only for 5.7K 1.53 clips; 1x3 clips that fit play in 1x3 (lg_nat_fits) */
    if (pl_dec_clip) {
        pl_dec_top = af_top;   /* odd: Shrek row k carries the Bayer phase of raw row k-1 (pl_af_geo) */
        pl_dec_row0 = af_r0 - 3 * af_top;
        pl_dec_y0 = -1;   /* BMP bars are computed by pl_dec_tick (gallery mapping) */
        SP(24, (int)lf->nat_H(), gn_row(0), gn_row(480), pl_dec_top, pl_dec_top + (int)pl_dec_n - 1, af_r0, (int)pl_inf.cy + 1, pl_dec_row0, (int)pl_rb_rows,
            (int)pl_sbsz, (int)pl_nring);
    }
    snprintf(pr_path[0], sizeof(pr_path[0]), "%s", m->path);
    snprintf(pr_path[1], sizeof(pr_path[1]), "%s", m->path);
    pr_path[1][0] = 'B';
    {
        int l = strlen(pr_path[1]);
        pr_path[1][l - 3] = 'M';
        pr_path[1][l - 2] = '0';
        pr_path[1][l - 1] = '0';
    }
    { uint32_t sz; m->span = (FIO_GetFileSize(pr_path[1], &sz) == 0) ? sz : 0; }
    au_idx_reset();   /* audio index */
    int na = 0, nb = -5, cached = pl_idx_load(m);
    if (cached) { for (uint32_t i = 0; i < pv_n; i++) { if (pv_fi[i]) nb = nb < 0 ? 1 : nb + 1; else na++; } if (!m->span) nb = -5; }
    else na = pl_scan_f(m->path, m->size, 0);
    uint32_t t1 = (uint32_t)get_ms_clock();
    if (!cached && m->span) {
        sd_regs_sp("before scan B");
        nb = pl_scan_f(pr_path[1], m->span, 1);
        sd_regs_sp("scanned B");
        SP(25, (int)sd_clr, (unsigned)sd_f38, (unsigned)sd_f4c, (unsigned)sd_f50);
    }
    if (nb <= 0) pr_path[1][0] = 0;
    pl_last_nb = nb;   /* for tapi (SD part of the clip) */
    /* audio offset from the MLV timestamps (us from the start of recording) */
    if (!cached && au_n && au_sc_fnmin != 0xFFFFFFFFu && au_sc_frmin != 0xFFFFFFFFu && au_rate) {
        uint64_t ta = ((uint64_t)au_sc_tsa[1] << 32) | au_sc_tsa[0], tv = ((uint64_t)au_sc_tsv[1] << 32) | au_sc_tsv[0];
        int64_t d = (int64_t)ta - (int64_t)tv -
                    (int64_t)au_sc_fnmin * 1000000 * (int64_t)au_bsz / ((int64_t)au_rate * (au_ch ? au_ch : 1u) * (au_bits ? au_bits / 8u : 2u));
        au_t0_us = (d > 2000000 || d < -2000000) ? 0 : (int32_t)d;
        SP(26, (int)au_sc_fnmin, (int)ta, (int)au_sc_frmin, (int)tv, (int)d, au_t0_us != (int32_t)d ? " (OUT ±2 s ⇒ 0)" : "");
    }
    if (!cached) {
        pl_merge((uint32_t)(na > 0 ? na : 0));
        if (pv_n && (!m->span || !pl_scan_err[1] || pl_scan_err[1] == 4u) && (!pl_scan_err[0] || pl_scan_err[0] == 4u)) pl_idx_save(m);
    }
    SP(27, cached ? "cache ML/DATA" : "scan + saved", (int)((uint32_t)get_ms_clock() - t0));
    uint32_t gaps = 0; for (uint32_t i = 1; i < pv_n; i++) if (pv_fr[i] != pv_fr[i - 1] + 1u) gaps++;
    SP(28, m->path, m->xr, m->yr, (unsigned)pl_inf.vcls, (int)pl_inf.bpp, (int)pl_inf.black, (int)pl_inf.white, (int)pl_inf.fpsn, (int)pl_inf.fpsd,
        (int)pl_inf.iso, (int)pl_inf.shut_us, (int)pl_inf.diso, (int)pl_inf.disov, (int)pl_inf.focal, (int)(pl_inf.apert / 100u),
        (int)((pl_inf.apert / 10u) % 10u), pl_inf.lens, (int)pl_inf.wbmode, (int)pl_inf.kelvin, pl_inf.y, pl_inf.mo, pl_inf.d, pl_inf.h, pl_inf.mi);
    pl_push = pl_push_of(pl_inf.black, pl_inf.white);   /* ISO push for reduced bit depth */
    SP(29, (int)pl_inf.white, (int)pl_inf.black, (int)pl_push,
       (unsigned)shamem_read(0xC0F42744u), (int)pl_push_n, (int)pl_push_re);
    SP(30,
       na, (int)(t1 - t0), (int)pl_scan_err[0], 0, 0u, m->span ? "M00" : "-", nb, (int)((uint32_t)get_ms_clock() - t1), (int)pl_scan_err[1], 0,
       0u, (unsigned)m->span, (int)pv_n, (int)(pv_n ? pv_fr[0] : 0), (int)(pv_n ? pv_fr[pv_n - 1] : 0), (int)gaps);
    {   uint32_t miss = 0; for (uint32_t i = 0; i < au_n; i++) if (au_off[i] == AU_NONE) miss++;   /* audio */
        SP(31, (int)au_fmt, (int)au_ch, (int)au_rate, (int)au_bits,
           (int)au_n, 0, (int)au_bsz, 0, 0, (int)miss, (int)au_t0_us, au_clip_ok() ? "PLAYS" : "no sound"); }
    /* .M00 without frames (header only, e.g. 512 B) is not an error */
    if (m->span && nb <= 0 && m->span >= (1u << 20)) PL_MSG("SD (.M00) unreadable - CF frames only");
    else if (m->span && pl_scan_err[1] && pl_scan_err[1] != 4u) PL_MSG("SD (.M00) read interrupted - frames missing");
    pl_open(0); if (pr_path[1][0]) pl_open(1);
    pl_fr_base = pv_n ? pv_fr[0] : 0; pl_t_base = (uint32_t)get_ms_clock(); pl_eof = 0; pl_cur_k = 0; pl_cur_fr = pl_fr_base;
    pl_loading = 0; pl_ph[0] = 0;
    return pv_n > 0;
}
static void pl_merge(uint32_t na)   /* A [0,na) and B [na,n) are each sorted => O(n) merge (insertion sort took up to ~1 s for 16k frames) */
{
    int sorted = 1; for (uint32_t i = 1; i < pv_n; i++) if (i != na && pv_fr[i] < pv_fr[i - 1]) { sorted = 0; break; }
    if (!sorted || na >= pv_n) { pv_sort(); return; }
    uint32_t n = pv_n; uint8_t *t = malloc(n * 13u + 16u); if (!t) { pv_sort(); return; }
    uint32_t *to = (uint32_t *)t, *tz = to + n, *tf = tz + n; uint8_t *ti = (uint8_t *)(tf + n);
    uint32_t i = 0, j = na, k = 0;
    while (i < na || j < n) {
        uint32_t q = (j >= n || (i < na && pv_fr[i] <= pv_fr[j])) ? i++ : j++;
        to[k] = pv_off[q]; tz[k] = pv_sz[q]; tf[k] = pv_fr[q]; ti[k] = pv_fi[q]; k++;
    }
    memcpy(pv_off, to, n * 4u); memcpy(pv_sz, tz, n * 4u); memcpy(pv_fr, tf, n * 4u); memcpy(pv_fi, ti, n);
    free(t);
}
static uint32_t pl_find_fr(uint32_t fr)   /* first index with pv_fr >= fr (pv sorted) */
{
    uint32_t lo = 0, hi = pv_n; while (lo < hi) { uint32_t mid = (lo + hi) / 2u; if (pv_fr[mid] < fr) lo = mid + 1u; else hi = mid; }
    return lo < pv_n ? lo : (pv_n ? pv_n - 1u : 0);
}
static uint32_t pl_fps100(void) { return pl_inf.fpsd ? pl_inf.fpsn * 100u / pl_inf.fpsd : 2400u; }
static int pl_hfr(void) { return pl_inf.fpsd && (uint64_t)pl_inf.fpsn * 1000u > 30500ull * pl_inf.fpsd; }   /* clip > 30.5 fps */
static int pl_slow_on(void) { return pl_slow && pl_rt && pl_hfr(); }   /* player clock 24000/1001 instead of the clip fps */
static uint32_t pl_fr_ms(uint32_t dfr) { return (uint32_t)((uint64_t)dfr * 1000u * pl_inf.fpsd / (pl_inf.fpsn ? pl_inf.fpsn : 24000u)); }
static void pl_seek(int32_t k, int pause)
{
    if (!pv_n) return;
    if (k < 0) k = 0;
    if (k >= (int32_t)pv_n) k = (int32_t)pv_n - 1;
    pl_pause = pause;
    pl_gen++;
    pl_seek_k = k;
}
/* SHARED POOL OF 3 SOURCE BUFFERS for both readers (max 2 per card) + the decoder = control task.
 * With 1 buffer per card the CF reader read the next frame only after the previous one was decoded (44 + 50 ms)
 * => ~10 fps from CF, 8.3 fps on screen. Now the decoder holds 1 buffer while decoding and the readers fill the
 * other 2 => the decoder (50 ms) never waits. Memory +4.25 MB (3 x 4.75 MB instead of 2 x 5 MB). */
#define PL_NSB 3
#define PL_SBSZ_13 (4864u * 1024u)
/* 23 MiB - a 5.8K frame is 20.6-22.9 MB (measured, first VIDF 21 376 960 B); larger = "too big" (skipped); fallback size, see pl_og_sbsz */
#define PL_SBSZ_OG (23552u * 1024u)
/* VS1: sources of every non-5.8K session try 11 MiB first: mlv_lite writes a compressed frame up to its uncompressed size (85 % above
 * 10 MiB), e.g. 3.3K 16:9 14-bit up to 8.9 MB and 1x3 5.7K 2.46 14-bit up to 7.9 MB; a bright detailed scene at ISO 12800 gave 3.3K frames
 * of 7.8-7.9 MB, which the 7.25 MB sources refused ("cannot read first frame"). 3 x 11 MiB sources + 2 RAW slots were measured to fit.
 * When they do not fit, the session falls back to the previous sizes (7.25 MB, in 1x3 / native then 4.75 MB). */
#define PL_SBSZ_BIG (11264u * 1024u)
#define PL_SBSZ_X5 (7424u * 1024u)   /* 3.3K 16:9 VIDF ~5.9 MB (0.98 B/px measured on 5.7K), noisy scenes up to ~7 MB.
 * Measured with 3 x 11 MB: the larger frames were read (0 "too big"), but the HW decoder reports an error on them
 * (dec_mask != 0 => -100; 42 errors in one clip, smoothness 11.6 -> 9.1 fps) => 7.25 MB (skipping is cheaper than
 * a failed decode). The exact decoder input limit is not known yet. */
/* pl_nsb = source buffers usable by the readers (5.8K: 2) */
/* 1x3 / native: 4.75 MB, pitch 3640, 3 slots; 1x1 x5: 7.25 MB, RAW pitch, 2 slots */
static uint32_t pl_sbsz = PL_SBSZ_13, pl_pitch = D_PITCH, pl_nring = 3u, pl_nsb = PL_NSB;
#define PL_SBSZ pl_sbsz
static uint8_t *pl_sb[PL_NSB]; static volatile uint32_t pl_bst[PL_NSB], pl_bk[PL_NSB], pl_bg[PL_NSB]; static volatile int pl_bfi[PL_NSB];
/* The decoder / reader timeline is collected by the lvtest sampler from the DECODED / READ events (tapi v11); lvplay measures nothing. */
static volatile int32_t pl_want_k = 0, rd_pos[2] = { -1, -1 };
static volatile uint32_t rd_pgen[2];   /* generation that rd_pos belongs to */
static volatile int pl_hold = 0, rd_idle[2] = { 1, 1 }, rd_live[2] = { 0, 0 };
#define rd_runn (rd_live[0] | rd_live[1])
static volatile uint32_t rd_avg[2] = { 50u, 100u }, pl_late = 0, pl_toobig = 0, pl_early = 0, pl_ahead[2];
static volatile uint32_t pl_play_ms = 0, pl_play_shown = 0, pl_play_gap = 0;
static uint32_t pl_clock_k(uint32_t lead)   /* frame index by the clock (real time), pv_n = past the end */
{
    uint32_t now = (uint32_t)get_ms_clock();
    int32_t el = (int32_t)(now - pl_t_base) + (int32_t)lead; if (el < 0) el = 0;   /* never negative */
    const int sl = pl_slow_on();   /* HFR slow-motion clock */
    const uint32_t cn = sl ? 24000u : pl_inf.fpsn, cd = sl ? 1001u : pl_inf.fpsd;
    uint32_t tf = pl_fr_base + (uint32_t)((uint64_t)(uint32_t)el * cn / ((uint64_t)cd * 1000u));
    if (!pv_n || tf > pv_fr[pv_n - 1]) return pv_n;
    return pl_find_fr(tf);
}
static int pl_card_cnt(int fi) { int n = 0; for (int b = 0; b < PL_NSB; b++) if (pl_bfi[b] == fi && (pl_bst[b] == 1u || pl_bst[b] == 2u)) n++; return n; }
static void pl_flush_stale(uint32_t g) { for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && pl_bg[b] != g) pl_bst[b] = 0; }
/* The card belongs to everybody: the two readers (0x1e) loading ~24 MB frames kept every task of lower priority away from the card
 * driver (rl_task waited > 6 s for one log write, twice in a 46 s session). Before each frame both readers let a waiting rl_task or
 * GUI task finish; at most PL_GAP_MAX ms per frame, so that a stuck task cannot stop the playback. */
#define PL_GAP_RL 400u    /* rl_task has not finished a pass for this long (ms) */
#define PL_GAP_GUI 150u   /* the GUI task has waited for one lock this long (ms) */
#define PL_GAP_MAX 1000u
void * volatile lvplay_gui_tsk = 0;   /* Canon GUI task (set in the key handler); also read by lvdbg */
/* GUI task: current / longest wait for one lock, sessions ended by it; reader pauses */
static volatile uint32_t pl_gui_ms = 0, pl_gui_max = 0, pl_gui_n = 0, pl_gap_n = 0, pl_gap_ms = 0;
static int pl_card_wanted(uint32_t now)
{
    if (pl_gui_ms >= PL_GAP_GUI) return 1;
    return &lvfix_rl_ph[0] && lvfix_rl_ph[0] && (int32_t)(now - lvfix_rl_ph[1]) > (int32_t)PL_GAP_RL;
}
static void pl_card_gap(void)
{
    const uint32_t t0 = (uint32_t)get_ms_clock(); uint32_t t = t0;
    while (!pr_stop && !pl_quit && !pl_shut && t - t0 < PL_GAP_MAX && pl_card_wanted(t)) { msleep(10); t = (uint32_t)get_ms_clock(); }
    if (t != t0) { pl_gap_n++; pl_gap_ms += t - t0; }
}
static void pl_reader_task(void *arg)
{
    int fi = (int)arg; uint32_t lg = 0;
    rd_live[fi] = 1;
    while (!pr_stop) {
        if (pl_hold || pl_loading || !pv_n || !pr_path[fi][0] || rd_dead[fi]) { rd_idle[fi] = 1; msleep(10); continue; }
        uint32_t g = pl_gen;
        if (g != lg) { lg = g; rd_pos[fi] = -1; }
        int32_t base = pl_want_k;
        if (pl_pause || pl_need1) {   /* pause / seek: only the requested frame, if it is on this card */
            if (pl_pause && !pl_need1) { rd_idle[fi] = 1; msleep(10); continue; }
            if (base < 0 || base >= (int32_t)pv_n || pv_fi[base] != fi || (rd_pgen[fi] == g && rd_pos[fi] >= base)) { rd_idle[fi] = 1; msleep(5); continue; }
        } else {
            if (pl_rt) { int32_t c = (int32_t)pl_clock_k(rd_avg[fi] + 70u); if (c > base) base = c; }
            if (base <= rd_pos[fi]) base = rd_pos[fi] + 1;
            while (base < (int32_t)pv_n && pv_fi[base] != fi) base++;
            if (base >= (int32_t)pv_n) { rd_idle[fi] = 1; msleep(10); continue; }
            /* do not read too far ahead */
            if (pl_rt && (uint32_t)base > pl_clock_k(rd_avg[fi] + 250u)) { rd_idle[fi] = 1; pl_ahead[fi]++; msleep(3); continue; }
        }
        /* free buffer (max 2 per card) */
        int b = -1;
        /* SLOW4: frame being read */
        if (pl_card_cnt(fi) < 2) {
            uint32_t st = cli();
            for (int q = 0; q < (int)pl_nsb; q++)
                if (pl_bst[q] == 0u) {
                    b = q;
                    pl_bk[q] = (uint32_t)base;
                    pl_bg[q] = g;
                    pl_bst[q] = 1u;
                    pl_bfi[q] = fi;
                    break;
                }
            sei(st);
        }
        if (b < 0) { rd_idle[fi] = 1; rd_wait++; msleep(3); continue; }
        rd_idle[fi] = 0;
        if (pv_sz[base] > PL_SBSZ) { pl_toobig++; pl_bst[b] = 0; rd_pos[fi] = base; rd_pgen[fi] = g; continue; }
        pl_card_gap();
        uint32_t t0 = (uint32_t)get_ms_clock();
        int ok = pl_read(fi, pv_off[base], pl_sb[b], pv_sz[base]);
        uint32_t dt = (uint32_t)get_ms_clock() - t0;
        if (!ok) { rd_bad[fi]++; pl_bst[b] = 0; rd_pos[fi] = base; rd_pgen[fi] = g; continue; }
        rd_n[fi]++; rd_ms_sum[fi] += dt; if (dt > rd_ms_max[fi]) rd_ms_max[fi] = dt;
        rd_avg[fi] = (rd_avg[fi] * 7u + (dt > 1000u ? 1000u : dt)) / 8u;
        if (g != pl_gen) { pl_bst[b] = 0; rd_pos[fi] = base; rd_pgen[fi] = g; continue; }   /* pause / seek / clip changed meanwhile => drop */
        if (pl_tprobe) {
            struct lvplay_tframe f = { .k = (uint32_t)base,
                .slot = (uint32_t)b,
                .fi = (uint32_t)fi,
                .t0 = t0,
                .dt = dt,
                .ck = pl_clock_k(0),
                /* lvtest sampler */
                .fl = (uint32_t)pl_rt | (uint32_t)pl_pause << 1,
                .ok = pr_ok,
                .t_start = pl_t_start };
            pl_tp(LVPLAY_TP_READ, &f);
        }
        pl_bk[b] = (uint32_t)base; pl_bg[b] = g; pl_bst[b] = 2u; rd_pos[fi] = base; rd_pgen[fi] = g;
    }
    if (pl_f[fi]) { FIO_CloseFile(pl_f[fi]); pl_f[fi] = 0; }   /* close the file at the end of playback */
    rd_idle[fi] = 1; rd_live[fi] = 0;
}
/* THUMBNAIL GALLERY: thumbnails are composed into a RAW canvas (1920x2340, 14 bit) in one ring slot and go through
 * the same HW path as video => colour, desqueeze, the selection frame always matches. Grid 3x2, cell 640x1170 px,
 * thumbnail 600x1100 (stored 300x550 px = 150x275 Bayer quads, x2 nearest neighbour). Cache ML/DATA/<clip>.THM
 * (uint16, ~330 kB, key size + time). */
/* Layout in 1x3: big grid 3x2 (thumbnail 608x1100 canvas px), small grid 4x3 (464x720), centre crop of the clip.
 * The EDMAC copy needs w * h % 16 == 0 (holds for both sizes, see GT_BPR / GT3_BPR). */
/* GALLERY ALWAYS IN 3x3 (native 1080p): the image covers the whole LCD 720x480 (mapping measured at 60 points:
 * x 0->160, 720->2063, row 0->37, 480->1310); in 1x3 only the 2.46 band (BMP 96..384) would be used.
 * Grid 3x3 / Q 4x4 (in 1x3: 3x2 / 4x3), tiles 228x126 (1.63 thumbnail cropped vertically to the centre) / 174x91,
 * bottom bar with info on the selected clip. */
static int gal_fh(void) { return lg->kind == LVM_NAT; }
#define GAL_FH_Y0 42
static uint32_t pu_hb_get(void);   /* forward declaration for the summary (pu_hb_val is defined later, at the OSD) */
#define GT_QW 150u
#define GT_QH 275u
#define GAL_BLACK 2047u
#define GAL_SEL 16000u
static uint16_t *gt_buf = 0; static void *gt_raw = 0;   /* GT_QW*GT_QH*4, always through the uncached alias */
static inline void raw_unpack8(const uint16_t *q, uint32_t *v)
{
    v[0] = q[0] >> 2; v[1] = (q[0] & 3u) << 12 | q[1] >> 4; v[2] = (q[1] & 0xFu) << 10 | q[2] >> 6; v[3] = (q[2] & 0x3Fu) << 8 | q[3] >> 8;
    v[4] = (q[3] & 0xFFu) << 6 | q[4] >> 10; v[5] = (q[4] & 0x3FFu) << 4 | q[5] >> 12; v[6] = (q[5] & 0xFFFu) << 2 | q[6] >> 14; v[7] = q[6] & 0x3FFFu;
}
static inline void raw_pack8(uint16_t *q, const uint32_t *v)
{
    q[0] = (uint16_t)(v[0] << 2 | v[1] >> 12); q[1] = (uint16_t)((v[1] & 0xFFFu) << 4 | v[2] >> 10); q[2] = (uint16_t)((v[2] & 0x3FFu) << 6 | v[3] >> 8);
    q[3] = (uint16_t)((v[3] & 0xFFu) << 8 | v[4] >> 6); q[4] = (uint16_t)((v[4] & 0x3Fu) << 10 | v[5] >> 4); q[5] = (uint16_t)((v[5] & 0xFu) << 12 | v[6] >> 2);
    q[6] = (uint16_t)((v[6] & 3u) << 14 | v[7]);
}
static void gal_fill_blocks(uint8_t *slot, int row, uint32_t b0, uint32_t nb, uint32_t val)   /* absolute slot row, b0 = 8 px block from the row start */
{
    uint32_t v[8]; uint16_t blk[7]; for (int k = 0; k < 8; k++) v[k] = val; raw_pack8(blk, v);
    uint16_t *r = (uint16_t *)(((uint32_t)slot & ~0x40000000u) + (uint32_t)row * D_PITCH) + b0 * 7u;
    for (uint32_t b = 0; b < nb; b++) memcpy(r + b * 7u, blk, 14);
}
/* CPU writes into image memory reach only ~10 MB/s (clear 809 ms, blit 1105 ms for 6 thumbnails) => EDMAC copy
 * (ML edmac_copy_rectangle_adv, channels 0x19/0x11; RAW video is off during playback). The thumbnail is stored
 * already PACKED at canvas resolution (608x1100 px = 1064 B x 1100 rows, .THM ~1.17 MB) => read from the card
 * directly into the uncached buffer + 1 DMA. */
#define GT_W 608u
#define GT_H 1100u
#define GT_BPR (GT_W / 8u * 14u)   /* 1064 B per row; x 1100 % 16 == 0 (EDMAC requirement) */
#define GT_SZ (GT_BPR * GT_H)
void *edmac_copy_rectangle_adv(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h);
static uint8_t *gal_stg = 0, *gal_blk = 0;   /* uncached: thumbnail staging (pl_sb[1]) and black tile (pl_sb[2]) */
static int gal_blk_ok = 0;
static volatile uint32_t gal_dma_n = 0;
static void gal_dma_abs(uint8_t *slot, uint32_t xb, int row, uint8_t *src, uint32_t w, uint32_t h)   /* xb bytes from the slot row start, absolute row */
{
    edmac_copy_rectangle_adv(
        (void *)((uint32_t)slot | 0x40000000u), (void *)((uint32_t)src | 0x40000000u), (int)w, 0, 0, (int)D_PITCH, (int)xb, row, (int)w, (int)h);
    gal_dma_n++;
}
/* xb = bytes from the image start, y image row (may be < 0) */
static void gal_dma(uint8_t *slot, uint32_t xb, int y, uint8_t *src, uint32_t w, uint32_t h) { gal_dma_abs(slot, pr_xoff + xb, 61 + y, src, w, h); }
static void gal_blk_make(void)   /* black tile 1064 B x 1100 rows (once per session, CPU through the cached alias) */
{
    if (gal_blk_ok || !gal_blk) return;
    uint16_t *c = (uint16_t *)((uint32_t)gal_blk & ~0x40000000u); uint32_t v[8]; for (int q = 0; q < 8; q++) v[q] = GAL_BLACK;
    raw_pack8(c, v); for (uint32_t b = 1; b < GT_BPR / 14u; b++) memcpy(c + b * 7u, c, 14);
    for (uint32_t r = 1; r < GT_H; r++) memcpy((uint8_t *)c + r * GT_BPR, c, GT_BPR);
    sync_caches(); gal_blk_ok = 1;
}
/* The ring is ZERO from allocation and RAW 0 lies far below black (2047), so the develop step does not show it as
 * black (measured: the edge pixel looks stretched sideways, on HDMI and in native mode); the gallery clears with
 * the black level GAL_BLACK 2047 and is black (measured) => everything outside the clip rectangle (rows above /
 * below, sides) is filled with packed 2047. The decoder writes only the rectangle (EDMAC xb = W*14/8, skip to the
 * pitch) => once per session is enough. CPU through the uncached alias. */
static const uint8_t *pl_blk_row(void)   /* 1 slot row = 260 x 14 B of packed black 2047 */
{
    static uint8_t blk[D_PITCH]; static int ok = 0;
    if (!ok) {
        uint32_t v[8];
        for (int q = 0; q < 8; q++) v[q] = GAL_BLACK;
        raw_pack8((uint16_t *)blk, v);
        for (uint32_t b = 1; b < D_PITCH / 14u; b++) memcpy(blk + b * 14u, blk, 14);
        ok = 1;
    }
    return blk;
}
static void pl_fill_black(uint8_t *p, uint32_t n)   /* n bytes from a slot row start (n % 14 == 0) => packed black 2047 */
{
    const uint8_t *blk = pl_blk_row();
    for (uint32_t o = 0; o < n; o += D_PITCH) memcpy(p + o, blk, n - o < D_PITCH ? n - o : D_PITCH);
}
static void pl_slot_black(uint8_t *slot, uint32_t doff, uint32_t W, uint32_t H, uint32_t ya, uint32_t yb)   /* slot rows ya..yb-1 outside the clip rectangle */
{
    if (!slot || pl_pitch != D_PITCH) return;
    const uint8_t *blk = pl_blk_row();
    const uint32_t r0 = doff / D_PITCH, c0 = doff % D_PITCH, cw = W * 14u / 8u, c1 = c0 + cw;
    for (uint32_t y = ya; y < yb; y++) {
        uint8_t *row = slot + y * D_PITCH;
        if (y < r0 || y >= r0 + H || c1 > D_PITCH) memcpy(row, blk, D_PITCH);
        else { memcpy(row, blk, c0); memcpy(row + c1, blk + c1, D_PITCH - c1); }
    }
}
/* Black fill on EVERY change of the 1x3 clip rectangle (session start and clip switch without a restart -
 * 2.39 / 2.20 / 5.7K share the 2.46 frame), not only at start for sizes != 1920x2340 (measured: otherwise the
 * stretched edge pixel appears next to the clip). Called by the decision loop (readers stopped, decode runs in
 * the same task). */
static uint32_t pl_ring_sz = 0, pl_blk_doff = 0xFFFFFFFFu, pl_blk_wh = 0, pl_blk_n = 0;
static void pl_ring_black(void)
{
    if (!pl_ring_sz || (lg->kind != LVM_13 && !pl_nat))
        return; /* also native mode (D_PITCH slots; pl_slot_black skips other pitches): the LCD shows slot rows
                 * outside the clip (3x3 16:9 clip in native 3:2: rows below it) - the zeroed ring (0 < black) showed pink
                 * there; AF sessions: the reader also reads rows above / below the clip.
                 * Canon 720p: only the rows the RD reads (H + 62 from P7_E) - the whole slots took 560-895 ms there [measured];
                 * without it a lower clip after a taller one showed blinking strips of the old one (user) */
    const uint32_t ya = lg == &lg_720 ? P7_E : 0u, yb = lg == &lg_720 ? P7_E + lf->nat_H() + 62u : pl_ring_sz / D_PITCH;
    const uint32_t d = PL_DOFF(), wh = (pl_W << 16) | pl_H;
    if (d == pl_blk_doff && wh == pl_blk_wh) return;
    const uint32_t tb = (uint32_t)get_ms_clock();
    for (int i = 0; i < PR_NB; i++) pl_slot_black(pr_ring[i], d, pl_W, pl_H, ya, yb);   /* pl_slot_black skips the unallocated 3rd slot (pr_ring 0) */
    pl_blk_doff = d; pl_blk_wh = wh; pl_blk_n++;
    SP(32, (int)pl_W, (int)pl_H, (int)d, (int)pl_nring, (int)((uint32_t)get_ms_clock() - tb), (int)pl_blk_n);
}
static int gal_xtiles(uint32_t width, uint32_t *xs)   /* tile x positions (GT_BPR) across the width, the last one aligned to the end */
{
    const uint32_t w = GT_BPR; int n = 0; uint32_t x = 0;
    while (n < 7) { if (x + w >= width) { xs[n++] = width - w; break; } xs[n++] = x; x += w; }
    return n;
}
static void gal_nat_clear(uint8_t *slot)   /* native mode: the whole slot (incl. the left margin and the rows above the image, visible on the LCD) */
{
    static const int ny[3] = { 0, 1100, (int)(D_ROWS + 64u) - 1100 }; uint32_t nx[8]; const int nn = gal_xtiles(D_PITCH, nx);
    for (int a = 0; a < 3; a++) for (int b = 0; b < nn; b++) gal_dma_abs(slot, nx[b], ny[a], gal_blk, GT_BPR, GT_H);
}
#define P7_GROWS GT_H   /* 720p gallery: slot rows of the canvas (the RD reads H + 62 <= 1061 from the slot start) */
/* Canon 720p: one row of black tiles covers the whole canvas (a third of gal_nat_clear in the mode with the least free time) */
static void gal_720_clear(uint8_t *slot)
{
    uint32_t nx[8]; const int nn = gal_xtiles(D_PITCH, nx);
    for (int b = 0; b < nn; b++) gal_dma_abs(slot, nx[b], 0, gal_blk, GT_BPR, P7_GROWS);
}
static void gal_13_clear(uint8_t *slot)   /* DMA tiles over the image (width 3360 B, 2340 rows) */
{
    /* also the rows above the image; columns by GT_BPR */
    static const int ys[3] = { -61, 1039, 2340 - 1100 }; uint32_t xs[8]; const int nn = gal_xtiles(3360u, xs);
    for (int a = 0; a < 3; a++) for (int b = 0; b < nn; b++) gal_dma(slot, xs[b], ys[a], gal_blk, GT_BPR, GT_H);
}
#define gal_clear(slot) (lg->clear(slot))
/* 2 grids with the same area: G0 3x2 (608x1100), G1 4x3 (464x720, .TH3 derived from the big one). The 1x3 preview shows ~2272 rows. */
static volatile int pl_gal_grid = 0;
#define GT3_W 464u   /* 464: the gap is just the frame; aspect +17 % */
#define GT3_H 720u
#define GT3_BPR (GT3_W / 8u * 14u)   /* 812 B; x height % 16 == 0 */
#define GT3_SZ (GT3_BPR * GT3_H)
/* 16:9 gallery on HDMI (band 1904 x 1080 rows across the whole HDMI screen): 4x3 (thumbnail 608 -> 448 centre,
 * spacing 472) / Q 5x4 (464 -> 352, spacing 368); rows as in 3x3 on the LCD (126 / 91 LCD = 284 / 204 slot rows).
 * Gap >= 16 px (the 8 px frames do not overlap), outer frames within the visible columns 8..1895. */
static int gal_w169(void) { return gal_fh() && ph_full(); }   /* also Canon 720p on HDMI (picture over the whole width) */
static int gal_cols(void) { return gal_w169() ? (pl_gal_grid ? 5 : 4) : (pl_gal_grid ? 4 : 3); }
static int gal_lay(int *y0, int *ch)   /* tile rows; full-height layout (gal_fh): first display row and tile height */
{
    int n = (gal_fh() ? 3 : 2) + (pl_gal_grid ? 1 : 0);   /* in 3x3 one row more */
    *y0 = GAL_FH_Y0; *ch = pl_gal_grid ? 91 : 126;   /* rows over the whole height (3x126 / 4x91 + gaps of 8 => up to 436 / 430; bottom bar 448..480) */
    if (lg == &lg_720) {   /* Canon 720p: the band of the picture (p7_geo) between the bars; as many rows as fit, tiles up to the full thumbnail height */
        const int a = (p7_y0 > 32 ? p7_y0 : 32) + 4, b = (p7_y0 + p7_yh < 448 ? p7_y0 + p7_yh : 448) - 4, h = b - a, full = pl_gal_grid ? 91 : 139;
        n = (h + (pl_gal_grid ? 14 : 26)) / (*ch + 8); if (n < 1) n = 1;
        *ch = (h - (n - 1) * 8) / n; if (*ch > full) *ch = full;
        *y0 = a + (h - n * *ch - (n - 1) * 8) / 2;
    }
    return n;
}
static int gal_per(void) { int y0, ch; return gal_cols() * gal_lay(&y0, &ch); }
static uint32_t gal_tw(void) { return pl_gal_grid ? GT3_W : GT_W; }
/* 4x4 in 3x3: 4 x (464 + 2x8) = 1920 > 1903 visible px => crop 464 -> 432 (centre) */
static uint32_t gal_cwp(void) { return gal_w169() ? (pl_gal_grid ? 352u : 448u) : gal_fh() && pl_gal_grid ? 432u : gal_tw(); }
static uint32_t gal_th(void) { return pl_gal_grid ? GT3_H : GT_H; }
static void gal_cell(int c, uint32_t *x0, int *y0)   /* cell origin in image coordinates; y0 must be EVEN (Bayer phase, otherwise purple) */
{
    /* visible ~buffer rows 21..2290 => start at -20 (buffer row 41), frame 12 rows */
    if (pl_gal_grid) { *x0 = (uint32_t)(c % 4) * 480u + 8u; *y0 = -20 + (c / 4) * 744;
    } else {
        *x0 = (uint32_t)(c % 3) * 632u + 24u;
        *y0 = -20 + (c / 3) * 1124;
    } /* +8 inwards: a left frame at RAW 160..167 sat on the LCD edge (develop starts at RAW ~154); the right frame ends at 1903 */
}
static uint8_t *gal_cur = 0;   /* staging with the thumbnail for the current grid */
/* GALLERY IN NATIVE 3x3 TOO (the gallery is global, no needless sensor mode switching). The layout is defined in
 * LCD/BMP coordinates (the same rectangles as in 1x3: gal_cell => x*720/1920, 96 + (61 + y0 - 21)*288/2270 -
 * labels unchanged). In native mode the rectangle is converted back to the slot (square pixels, ~2.6 rows/px
 * instead of 7.9) and the 1x3-shaped thumbnail is resampled vertically.
 * BMP => slot conversion = ML mapping (bm2lv, lv2raw - as for zebras), slot row = raw y + 1 (decode at cy + 1);
 * if the range does not fit (e.g. values from 1x3), the last valid one is kept, otherwise the assumption is used:
 * clip 1920x1280 @152,32 = whole LCD. */
static struct trans2d gn_b2l, gn_l2r; static int gn_src = 0;   /* 0 assumption, 1 ML mapping */
static int gn_px_m(const struct trans2d *b, const struct trans2d *a, int bx) { int lx = ((bx * b->sx) >> 10) + b->tx; return ((lx * a->sx) >> 10) + a->tx; }
static int gn_row_m(const struct trans2d *b, const struct trans2d *a, int by)
{
    int ly = ((by * b->sy) >> 10) + b->ty;
    return ((ly * a->sy) >> 10) + a->ty + 1;
}
/* assumption = measured mapping (60 points) */
static int gn_px(int bx) { return gn_src && lg != &lg_720 ? gn_px_m(&gn_b2l, &gn_l2r, bx) : 160 + bx * 1903 / 720; }
static int gn_row(int by)   /* measured: row 0->37, 480->1310; 16:9 HDMI: LCD y x9/4 = HDMI row = develop row of the band (develop = slot - 37) */
{
    if (lg == &lg_720) return p7_v0 + (by - p7_y0) * p7_dev / p7_yh;
    /* pl_w169s 2: output inst1 at 100 + Y (x637/640); otherwise develop at 96 + Y */
    if (pl_w169()) return pl_w169s == 2 ? 37 + (100 * 637 + by * 9 * 637 / 4) / 640 : 133 + by * 9 / 4;
    return gn_src ? gn_row_m(&gn_b2l, &gn_l2r, by) : 37 + by * 1273 / 480;
}
static void gal_nat_map(void)   /* at the start of a native session */
{
    struct trans2d b = bm2lv, a = lv2raw;
    int ok = b.sx > 0 && b.sy > 0 && a.sx > 0 && a.sy > 0;
    int p0 = ok ? gn_px_m(&b, &a, 0) : 0, p1 = ok ? gn_px_m(&b, &a, 720) : 0, r0 = ok ? gn_row_m(&b, &a, 0) : 0, r1 = ok ? gn_row_m(&b, &a, 480) : 0;
    ok = ok && p0 >= 0 && p0 <= 300 && p1 >= 1800 && p1 <= 2200 && r0 >= -60 && r0 <= 150 && r1 >= 1150 && r1 <= 1450;
    /* on HDMI the ML bm2lv maps LCD 0..720 to HDMI 240..1680, but the labels (ph_img) go to image 150..1770 / the whole screen => use the formula */
    if (PH_HD()) { ok = 0; gn_src = 0; }
    if (ok) { gn_b2l = b; gn_l2r = a; gn_src = 1; }
    SP(33, ok ? "VALID" : "invalid",
       p0, p1, r0, r1, gn_src ? "ML" : "assumed", gn_px(0), gn_px(720), gn_row(0), gn_row(480));
}
static void gal_cell_bm(int c, int *bx, int *by, int *cw, int *ch)   /* tile rectangle on the LCD (shared by 1x3 and native mode) */
{
    uint32_t x0; int y0; gal_cell(c, &x0, &y0);
    *bx = (int)(x0 * 720u / 1920u); *by = 96 + (61 + y0 - 21) * 288 / 2270; *cw = (int)(gal_tw() * 720u / 1920u); *ch = (int)(gal_th() * 288u / 2270u);
    if (gal_fh()) { int y0; gal_lay(&y0, ch); *by = y0 + c / gal_cols() * (*ch + 8);
        /* 16:9 HDMI: develop columns => slot 192/560/928/1296/1664, 176/648/1120/1592 */
        if (gal_w169()) { const int xd = pl_gal_grid ? 39 + (c % 5) * 368 : 20 + (c % 4) * 472; *bx = xd * 720 / 1903; *cw = (int)(gal_cwp() * 720u / 1903u);
        } else if (pl_gal_grid) {
            *bx = 10 + (c % 4) * 357 / 2;
            *cw = (int)(gal_cwp() * 720u / 1903u);
        }
    } /* bx 10 / 188 / 367 / 545 => slot 184 / 656 / 1128 / 1600 */
}
/* in 3x3 the whole area between the bars */
static void gal_badge_clr(void) { if (gal_fh()) bmp_fill(COLOR_EMPTY, 0, 32, 720, 448 - 32); else bmp_fill(COLOR_EMPTY, 0, 96, 720, 288); }
/* absolute tile position in the slot: x px (multiple of 8), row (odd phase = as the image), height - via lg->cell */
static void gal_13_cell(int c, uint32_t *xa, int *ra, uint32_t *h)   /* 1x3: the gal_cell layout IS in slot coordinates */
{
    uint32_t x0; int y0; gal_cell(c, &x0, &y0);
    *xa = pr_xoff / 14u * 8u + x0; *ra = 61 + y0; *h = gal_th();
}
static void gal_nat_cell(int c, uint32_t *xa, int *ra, uint32_t *h)   /* native mode: LCD rectangle => slot (gn_px/gn_row) */
{
    int bx, by, cw, ch; gal_cell_bm(c, &bx, &by, &cw, &ch);
    int x = gn_px(bx); if (x < 8) x = 8;
    int r = gn_row(by) | 1; if (r < 5) r = 5;
    int hh = (gn_row(by + ch) - r) & ~3; if (hh < 32) hh = 32; if (hh > (int)gal_th()) hh = (int)gal_th();
    *xa = (uint32_t)x & ~7u; *ra = r; *h = (uint32_t)hh;
}
#define gal_geo(c, xa, ra, h) (lg->cell((c), (xa), (ra), (h)))
static void gal_border(uint8_t *slot, int c, uint32_t val)   /* CPU (little data); always sync_caches after DMA before calling */
{
    uint32_t xa, th; int ra; gal_geo(c, &xa, &ra, &th);
    /* frame thickness per mode: native 4 rows (~1.5 px on the LCD, like 12 rows in 1x3) */
    uint32_t b0 = xa / 8u - 1u, nbk = gal_cwp() / 8u + 2u; int bt = lg->border;
    for (int y = ra - bt; y < ra; y++) gal_fill_blocks(slot, y, b0, nbk, val);
    for (int y = ra + (int)th; y < ra + (int)th + bt; y++) gal_fill_blocks(slot, y, b0, nbk, val);
    for (int y = ra; y < ra + (int)th; y++) { gal_fill_blocks(slot, y, b0, 1, val); gal_fill_blocks(slot, y, b0 + nbk - 1u, 1, val); }
}
/* vertical resampling of the packed thumbnail (row pairs = Bayer phase) */
static uint8_t *gal_vres(uint8_t *src, uint32_t bpr, uint32_t sh, uint32_t dh, uint32_t r0, uint32_t cx, uint32_t obpr)
{
    uint8_t *dst = (((uint32_t)src & ~0x40000000u) == ((uint32_t)pl_sb[0] & ~0x40000000u)) ? gal_stg : pl_sb[0];
    sync_caches();
    const uint8_t *sc = (const uint8_t *)(((uint32_t)src & ~0x40000000u) + r0 * bpr); uint8_t *dc = (uint8_t *)((uint32_t)dst & ~0x40000000u);
    /* + horizontal crop */
    for (uint32_t r = 0; r < dh; r++) {
        uint32_t sp = (r / 2u) * (sh / 2u) / (dh / 2u), sr = 2u * sp + (r & 1u);
        memcpy(dc + r * obpr, sc + sr * bpr + cx, obpr);
    }
    sync_caches(); return dst;
}
static void gal_blit(uint8_t *slot, int c)   /* staging => cell */
{
    uint32_t xa, h; int ra; gal_geo(c, &xa, &ra, &h);
    uint8_t *src = gal_cur ? gal_cur : gal_stg; uint32_t bpr = gal_tw() / 8u * 14u, obpr = gal_cwp() / 8u * 14u;
    if (lg->resample) { uint32_t sh = gal_th(), r0 = 0;
        /* cell lower than the thumbnail => crop to the centre (even = Bayer phase), no distortion */
        if (gal_fh()) {
            int bx, by, cw, ch;
            gal_cell_bm(c, &bx, &by, &cw, &ch);
            const uint32_t sp = ((uint32_t)ch * 2270u * (gal_w169() ? 27u : 32u) / (288u * 32u)) & ~1u;
            if (sp < sh) {
                r0 = ((sh - sp) / 2u) & ~1u;
                sh = sp;
            }
        }
        src = gal_vres(src, bpr, sh, h, r0, (bpr - obpr) / 28u * 14u, obpr); }   /* crop the width to the centre (whole 8 px blocks) */
    else obpr = bpr;
    gal_dma_abs(slot, xa / 8u * 14u, ra, src, obpr, h);
}
static void gal_placeholder(uint32_t val)   /* gray field into the staging buffer (size by grid) */
{
    uint32_t bpr = gal_tw() / 8u * 14u, th = gal_th();
    uint16_t *c = (uint16_t *)((uint32_t)gal_stg & ~0x40000000u); uint32_t v[8]; for (int q = 0; q < 8; q++) v[q] = val;
    raw_pack8(c, v); for (uint32_t b = 1; b < bpr / 14u; b++) memcpy(c + b * 7u, c, 14);
    for (uint32_t r = 1; r < th; r++) memcpy((uint8_t *)c + r * bpr, c, bpr);
    sync_caches(); gal_cur = gal_stg;
}
static void gal_pack_stg(uint8_t *stg)   /* gt_buf (150x275 quads) => packed thumbnail 608x1100 in stg (cached write + sync) */
{
    uint16_t *c = (uint16_t *)((uint32_t)stg & ~0x40000000u); uint32_t v[8];
    for (uint32_t r = 0; r < GT_H; r++) {
        uint32_t qy = r / 4u; if (qy >= GT_QH) qy = GT_QH - 1u;
        const uint16_t *tq = gt_buf + qy * GT_QW * 4u + (r & 1u) * 2u; uint16_t *row = (uint16_t *)((uint8_t *)c + r * GT_BPR);
        for (uint32_t b = 0; b < GT_W / 8u; b++) {
            uint32_t qa = b * 2u, qb = qa + 1u; if (qa >= GT_QW) qa = GT_QW - 1u; if (qb >= GT_QW) qb = GT_QW - 1u;
            const uint16_t *a = tq + qa * 4u, *bq = tq + qb * 4u;
            v[0] = a[0]; v[1] = a[1]; v[2] = a[0]; v[3] = a[1]; v[4] = bq[0]; v[5] = bq[1]; v[6] = bq[0]; v[7] = bq[1];
            raw_pack8(row + b * 7u, v);
        }
    }
    sync_caches();
}
/* Sampling with the CORRECT aspect ratio, for any clip (3x3 too).
 * Cell 600x1100 canvas = 225 x 139.6 px on the LCD (mapping x*720/1920, y*288/2270) => ratio GAL_CASP/1000.
 * Source: WxH, sx = 3 for 1x3 (anamorphic, 3x desqueeze), 1 for 3x3 => centre crop (fill the cell), even
 * coordinates only (Bayer phase). */
#define GAL_CASP 1612u
static int gal_sx(uint32_t W, uint32_t H) { return W * 5u < H * 6u ? 3 : 1; }   /* 1x3 = taller than wide (1920x2340); 3x3 1920x1080/1280 */
static uint32_t gal_s_min, gal_s_max, gal_s_avg, gal_s_sat;   /* statistics of the last sampling (diagnostics + validity) */
/* black / overexposed / flat => invalid (gray field) */
static int gal_valid(void) { return gal_s_avg >= GAL_BLACK - 300u && gal_s_avg <= 15000u && gal_s_max - gal_s_min >= 64u && gal_s_sat < GT_QW * GT_QH * 2u; }
/* Clips with reduced signal (crop_rec Bit depth / ML lossless 12...8 bit: header bpp 14, white 6000...2250).
 * Thumbnail = RAW into the slot, developed without push => almost black and flat (measured: white 2250 => min 2047
 * max 2063, invalid). Samples above black are shifted by as many EV as in playback (pl_push_of) => thumbnail as
 * bright as playback; 14-bit clip => 0 EV => unchanged. */
static uint32_t gal_nb = 0, gal_nsh = 0;
/* Pivot of the shift = the black level subtracted by the HW develop: 2048 = native C0F08560 0x800 (ROM engio
 * tables; a black offset multiplied by the push gives a colour cast after WB), not 2047 from the header:
 * (2048 - 2047) x 2^N = +63 DN at 8 bit lifted the shadows and after WB (gain R, B > G) gave a purple cast.
 * Playback (HW push after the black subtraction) = (v - 2048) x 2^N => thumbnail = playback. */
#define GAL_BLACK_HW 2048u
/* pl_inf = clip of the thumbnail (pl_head / pl_load) */
static void gal_nset(void) { gal_nb = GAL_BLACK_HW; gal_nsh = pl_push_of(pl_inf.black, pl_inf.white); }
static inline uint16_t gal_nv(uint32_t q)
{
    if (!gal_nsh || q <= gal_nb) return (uint16_t)q;
    q = gal_nb + ((q - gal_nb) << gal_nsh);
    return (uint16_t)(q > 16383u ? 16383u : q);
}
static void gal_thumb_from_p(
    const uint8_t *img, uint32_t W, uint32_t H, int sx, uint32_t ys, uint32_t pitch) /* + pitch (1x1 decode with the natural pitch W*14/8); ys = rows sampled ys
                                                                                      * : 3 against the columns (5 = Canon 720p 3x5, as in gal_ratio) */
{
    uint32_t v[8], x0 = 0, y0 = 0, ws = W, hs = H, sasp = W * (uint32_t)sx * 3000u / (H * ys);
    gal_nset();   /* shift for reduced bit depth */
    if (sasp > GAL_CASP) { ws = H * GAL_CASP * ys / (3000u * (uint32_t)sx); x0 = ((W - ws) / 2u) & ~1u; }
    else { hs = W * (uint32_t)sx * 3000u / (GAL_CASP * ys); y0 = ((H - hs) / 2u) & ~1u; }
    sync_caches();   /* the slot was written by HW (DMA) => discard possibly stale cache lines */
    for (uint32_t qy = 0; qy < GT_QH; qy++) {
        uint32_t y = y0 + 2u * (qy * (hs / 2u) / GT_QH);
        const uint16_t *r0 = (const uint16_t *)(img + y * pitch), *r1 = (const uint16_t *)(img + (y + 1u) * pitch);
        for (uint32_t qx = 0; qx < GT_QW; qx++) {
            uint32_t x = x0 + 2u * (qx * (ws / 2u) / GT_QW), b = x / 8u, i = x & 7u; uint16_t *o = gt_buf + (qy * GT_QW + qx) * 4u;
            raw_unpack8(r0 + b * 7u, v); o[0] = gal_nv(v[i]); o[1] = gal_nv(v[i + 1u]);   /* shift for reduced bit depth */
            raw_unpack8(r1 + b * 7u, v); o[2] = gal_nv(v[i]); o[3] = gal_nv(v[i + 1u]);
        }
    }
    uint32_t mn = 0xFFFFu, mx = 0, sat = 0; uint64_t sum = 0, N = GT_QW * GT_QH * 4u;
    for (uint32_t k = 0; k < N; k++) { uint32_t q = gt_buf[k]; sum += q; if (q < mn) mn = q; if (q > mx) mx = q; if (q >= 16000u) sat++; }
    gal_s_min = mn; gal_s_max = mx; gal_s_avg = (uint32_t)(sum / N); gal_s_sat = sat;
}
static const uint8_t *gal_img(uint8_t *slot) { return (const uint8_t *)(((uint32_t)slot & ~0x40000000u) + 61u * D_PITCH + pr_xoff); }
#define GAL_MAG_BIG   0x48544C50u   /* "PLTH": change the magic whenever the thumbnail content changes, so old .THM files are regenerated once */
#define GAL_MAG_SMALL 0x4A544C50u   /* "PLTJ" (small grid .TH3), changed together with GAL_MAG_BIG */
/* header word h[5]: bit 0 invalid preview, bits 8-12 bit depth, 16-31 RAW width; DI1: bit 14 = Dual ISO info present, bit 13 = Dual ISO clip.
 * Old caches have both 0 => unknown => the gallery reads the clip header once (like the bit depth); the magic stays (no regeneration of all previews). */
#define GAL_DI_DUAL  0x2000u
#define GAL_DI_KNOWN 0x4000u
static uint32_t gal_dbits(const ser_mlv_t *m) { return m->inf_diso ? GAL_DI_KNOWN | (m->inf_diso == 2u ? GAL_DI_DUAL : 0u) : 0u; }
#define GAL_A35 0x80u   /* h[5] bit 7: thumbnail of a 3x5 clip sampled in its real aspect ratio */
/* h[5] bits 4-6 = RAWC vertical sampling (0 = unknown; old caches => unknown => label 3x3 as before) */
#define GAL_SY(m) ((uint32_t)((m)->inf_sy & 7u) << 4 | ((m)->inf_sy == 5u ? GAL_A35 : 0u))
/* thumbnail of a 3x5 clip from an older version (squashed) => make it again */
static int gal_old35(uint32_t h5) { return (h5 >> 4 & 7u) == 5u && !(h5 & GAL_A35); }
static void gal_thm_name(char *o, int n, const char *path)
{
    pl_idx_name(o, n, path);
    int l = strlen(o);
    if (l > 3) {
        o[l - 3] = 'T';
        o[l - 2] = 'H';
        o[l - 1] = 'M';
    }
}
static uint32_t gal_l_flag, gal_l_st, gal_l_st2;   /* header of the last loaded .THM (cursor diagnostics) */
/* Header of a valid cached thumbnail (.THM / .TH3) => clip info still unknown */
static void gal_hdr_use(ser_mlv_t *m, const uint32_t h[8])
{
    if (!m->xr) { m->xr = (uint16_t)h[4]; m->yr = (uint16_t)(h[4] >> 16); }
    if (!m->inf_rw) m->inf_rw = (uint16_t)(h[5] >> 16);   /* RAW width */
    if (!m->inf_bpp) m->inf_bpp = (uint8_t)(h[5] >> 8 & 0x1Fu);   /* bit depth (0 = old cache without it => the clip header is read in the gallery) */
    /* old cache without the bits => the clip header is read in the gallery */
    if (!m->inf_diso && (h[5] & GAL_DI_KNOWN)) m->inf_diso = (h[5] & GAL_DI_DUAL) ? 2u : 1u;
    if (!m->inf_sy) m->inf_sy = (uint8_t)(h[5] >> 4 & 7u);   /* RAWC vertical sampling */
    gal_l_flag = h[5]; gal_l_st = h[6]; gal_l_st2 = h[7];
}
static int gal_thm_load(ser_mlv_t *m, uint8_t *stg)   /* .THM => stg (uncached, straight from the card); 1 OK, 2 invalid, 0 none */
{
    char fn[40]; gal_thm_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    uint32_t h[8];
    int ok = pl_fread(f, h, sizeof(h)) == (int)sizeof(h) && h[0] == GAL_MAG_BIG && h[1] == m->size && h[2] == m->ts && h[3] == GT_SZ && !gal_old35(h[5]);
    if (ok) ok = FIO_ReadFile(f, (void *)((uint32_t)stg | 0x40000000u), GT_SZ) == (int)GT_SZ;
    if (ok) gal_hdr_use(m, h);
    FIO_CloseFile(f); return ok ? (h[5] & 1u ? 2 : 1) : 0;   /* 2 = cached, but invalid */
}
static void gal_thm_save(ser_mlv_t *m, uint8_t *stg)
{
    char fn[40]; gal_thm_name(fn, sizeof(fn), m->path); FIO_CreateDirectory("ML/DATA");
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t h[8] = { GAL_MAG_BIG, m->size, m->ts, GT_SZ, (uint32_t)m->xr | (uint32_t)m->yr << 16,
        (gal_valid() ? 0u : 1u) | gal_dbits(m) | GAL_SY(m) | (uint32_t)(m->inf_bpp & 0x1Fu) << 8 | (uint32_t)m->inf_rw << 16, gal_s_avg | gal_s_max << 16,
        gal_s_min | (gal_s_sat > 0xFFFFu ? 0xFFFFu : gal_s_sat) << 16 };
    FIO_WriteFile(f, h, sizeof(h)); FIO_WriteFile(f, (void *)((uint32_t)stg | 0x40000000u), GT_SZ); FIO_CloseFile(f);
}
static volatile uint32_t gal_ok_t = 0;   /* first gallery page drawn (time) => the cover may be revealed */
static volatile uint32_t gal_gen_n = 0, gal_cache_n = 0, gal_ms = 0, gal_play_n = 0, gal_t_clear = 0, gal_t_load = 0, gal_t_blit = 0, gal_t_gen = 0;
static int gal_thm_exists(ser_mlv_t *m)   /* magic too (an old shifted thumbnail => playback overwrites it with a correct one) */
{
    char fn[40]; uint32_t sz, h = 0; gal_thm_name(fn, sizeof(fn), m->path);
    if (FIO_GetFileSize(fn, &sz) != 0 || sz != 32u + GT_SZ) return 0;
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    int ok = pl_fread(f, &h, 4) == 4 && h == GAL_MAG_BIG; FIO_CloseFile(f); return ok;
}
/* During playback the thumbnail was taken from gal_img (row 61 + pr_xoff = position of 5.7K @152,60), but the
 * frame lies at PL_DOFF (e.g. 4.1K @432,62 => 280 px to the right, 2 rows lower) => img = the real frame start. */
static void gal_thumb_save_img(const uint8_t *img, uint8_t *stg, ser_mlv_t *m, int wipe)
{
    gal_thumb_from_p(img, m->xr, m->yr, gal_sx(m->xr, m->yr), m->inf_sy == 5u ? 5u : 3u, D_PITCH); gal_pack_stg(stg); gal_thm_save(m, stg);
    if (wipe) {
        pl_fill_black((uint8_t *)((uint32_t)stg & ~0x40000000u), GT_SZ);
        sync_caches();
    } /* staging in the ring (1x3, slot row start) => packed black 2047 like pl_ring_black;
       * 0 left the sides of a narrower clip grey in the top 321 slot rows of 1 of 3 slots (blinking) */
}
/* gallery: decode at pr_xoff, row 61 */
static void gal_thumb_save_from(uint8_t *slot, uint8_t *stg, ser_mlv_t *m, int wipe) { gal_thumb_save_img(gal_img(slot), stg, m, wipe); }
static void gal_th3_name(char *o, int n, const char *path) { gal_thm_name(o, n, path); int l = strlen(o); if (l > 1) o[l - 1] = '3'; }
static int gal_th3_load(ser_mlv_t *m, uint8_t *stg)
{
    char fn[40]; gal_th3_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return 0;
    uint32_t h[8];
    int ok = pl_fread(f, h, sizeof(h)) == (int)sizeof(h) && h[0] == GAL_MAG_SMALL && h[1] == m->size && h[2] == m->ts && h[3] == GT3_SZ && !gal_old35(h[5]);
    if (ok) ok = FIO_ReadFile(f, (void *)((uint32_t)stg | 0x40000000u), GT3_SZ) == (int)GT3_SZ;
    if (ok) gal_hdr_use(m, h);
    FIO_CloseFile(f); return ok ? (h[5] & 1u ? 2 : 1) : 0;
}
static void gal_th3_from_big(uint8_t *big, uint8_t *small, ser_mlv_t *m)   /* packed 608x1100 => 464x720 (quads, nearest neighbour), save .TH3 */
{
    sync_caches();
    const uint8_t *bc = (const uint8_t *)((uint32_t)big & ~0x40000000u); uint16_t *sc = (uint16_t *)((uint32_t)small & ~0x40000000u); uint32_t v[8], u[8];
    for (uint32_t r = 0; r < GT3_H; r++) {
        uint32_t qy = 19u + (r / 2u) * 236u / 360u, br = qy * 4u + (r & 1u);   /* big 1.61 => small 1.905 = centre 236 of 275 quads (no stretching) */
        const uint16_t *brow = (const uint16_t *)(bc + br * GT_BPR); uint16_t *srow = (uint16_t *)((uint8_t *)sc + r * GT3_BPR);
        for (uint32_t b = 0; b < GT3_W / 8u; b++) {
            for (uint32_t k = 0; k < 4u; k++) {
                uint32_t qx = (b * 4u + k) * 150u / (GT3_W / 2u), x = qx * 4u;
                raw_unpack8(brow + (x / 8u) * 7u, u);
                v[2u * k] = u[x & 7u]; v[2u * k + 1u] = u[(x & 7u) + 1u];
            }
            raw_pack8(srow + b * 7u, v);
        }
    }
    sync_caches();
    char fn[40]; gal_th3_name(fn, sizeof(fn), m->path);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t h[8] = { GAL_MAG_SMALL, m->size, m->ts, GT3_SZ, (uint32_t)m->xr | (uint32_t)m->yr << 16,
        (gal_l_flag & 0x80FFu) | gal_dbits(m) | GAL_SY(m) | (uint32_t)(m->inf_bpp & 0x1Fu) << 8 | (uint32_t)m->inf_rw << 16, gal_l_st, gal_l_st2 };
    FIO_WriteFile(f, h, sizeof(h)); FIO_WriteFile(f, (void *)((uint32_t)small | 0x40000000u), GT3_SZ); FIO_CloseFile(f);
}
static int gal_make_big(ser_mlv_t *m, uint8_t *tmp);
static int gal_fit(ser_mlv_t *m)   /* decodable into the slot at the player position (x pr_xoff, row 61) */
{
    /* slot = D_PITCH x (D_ROWS + 64), 1x3: 61 + 2340 = 2401 */
    return (pl_inf.vcls & 0x20u) && m->xr >= 64u && m->yr >= 64u && !(m->xr & 7u) && pr_xoff + m->xr / 8u * 14u <= D_PITCH && 61u + m->yr <= D_ROWS + 64u;
}
/* 1x1 clips: gal_fit (1x3 slot: pr_xoff 266 + xr*14/8 <= D_PITCH 3640) never passes for a 1x1 clip (3264 px =
 * 5712 B) => gray field. 1x1 = LJ92, wider than 2080 px, not taller than wide, 14 bit: decode with the natural
 * pitch xb = W*14/8 (off1b 0, writes exactly xb*H B) into a free ring slot when xb*H <= slot
 * (D_PITCH*(D_ROWS+64) = 8 757 840 B; 3.3K/3K 2.39/2.35, 2.8K, 2.5K), otherwise into a temporary allocation
 * (3.3K 16:9, 3K 16:9, 3.5K; freed at once); first frame > PL_SBSZ => temporary source buffer. After the decode
 * the slot is filled black (gal_nat_clear, DMA) => no leftovers at the 1x3 edges. Thumbnail = centre crop with
 * the correct aspect (sx 1, no desqueeze) as for 3x3. */
static volatile uint32_t gal11_n = 0, gal11_slot = 0, gal11_tmp = 0, gal11_nomem = 0, gal11_fail = 0;
/* gallery start in native mode without a warm-up frame (no clip into the 1x3 slot: width <= 1928 px / first frame <= PL_SBSZ) */
static volatile uint32_t gg1_n = 0;
/* + 5.7K 1.53 (pl_af: height 3760 > 1x3 slot => gal_fit 0; thumbnail with desqueeze sx 3) and 5.8K (pl_og: target
 * 39 MB = 1 SRM block like the 5.8K playback slot; measured HW decode 226-228 ms, 0 errors). */
static int gal_is11(ser_mlv_t *m) { return lg->kind != LVM_X5 && (pl_inf.vcls & 0x20u) && pl_inf.bpp == 14u && !(m->xr & 7u) && m->yr >= 64u && pl_inf.v0sz
                                           && ((m->xr > 2080u && !pl_tall(m) && !pl_fullres(m)) || pl_af(m) || pl_og(m)); }
static int gal_make11(ser_mlv_t *m, uint8_t *tmp)   /* thumbnail of a 1x1 / 5.7K 1.53 / 5.8K clip into gal_stg (after pl_head(m)); 1 OK, 0 gray */
{
    const uint32_t xb = m->xr / 8u * 14u, need = xb * m->yr, rb = D_PITCH * (D_ROWS + 64u), sz = pl_inf.v0sz;
    const int sx = gal_sx(m->xr, m->yr), og = pl_og(m);   /* 5.7K 1.53 = 1x3 (sx 3); 5.8K = target from SRM */
    uint8_t *sraw = 0, *draw = 0, *src = pl_sb[0], *dst = tmp; int ok = 0, inslot = 0; uint32_t tus = 0;
    if (pl_shut || pl_pwr_ev) goto out;   /* after the power switch not even card reads */
    /* ~39 MB = 1 SRM block, allocated FIRST (as for 5.8K playback) */
    if (og) {
        draw = srm_malloc(need + 0x1000u);
        if (!draw) {
            gal11_nomem++;
            goto out;
        }
        dst = (uint8_t *)((((uint32_t)draw + 0xFFFu) & ~0xFFFu) | 0x40000000u);
        gal11_tmp++;
    }
    /* +0x2000: alignment + CreateMemorySuite rounds to 4 kB; 5.8K source 21-23 MB from shoot memory (malloc >= 20 MB would take SRM) */
    if (sz > PL_SBSZ) {
        sraw = og ? tmp_malloc(sz + 0x2000u) : malloc(sz + 0x2000u);
        if (!sraw) {
            gal11_nomem++;
            goto out;
        }
        src = (uint8_t *)((((uint32_t)sraw + 0xFFFu) & ~0xFFFu) | 0x40000000u);
    }
    if (!og) {
        if (need <= rb) { inslot = 1; gal11_slot++;
        } else {
            draw = malloc(need + 0x1000u);
            if (!draw) {
                gal11_nomem++;
                goto out;
            }
            dst = (uint8_t *)((((uint32_t)draw + 0xFFFu) & ~0xFFFu) | 0x40000000u);
            gal11_tmp++;
        }
    }
    sync_caches();
    {   FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) goto out;
        ok = FIO_SeekSkipFile(f, (int64_t)pl_inf.v0off, SEEK_SET) == (int64_t)pl_inf.v0off && FIO_ReadFile(f, src, sz) == (int)sz;
        FIO_CloseFile(f); }
    if (pl_shut || pl_pwr_ev) ok = 0;   /* 5.8K = ~0.25 s read + 0.23 s decode => do not start the decode after the power switch */
    if (ok) ok = lf->dec_live(src, sz, dst, m->xr, m->yr, xb, &tus) == 1;   /* pitch = xb (off1b 0) => writes exactly need B from dst */
    if (ok) {
        gal_thumb_from_p((const uint8_t *)((uint32_t)dst & ~0x40000000u), m->xr, m->yr, sx, 3u, xb);
        gal_pack_stg(gal_stg);
        gal_thm_save(m, gal_stg);
        gal11_n++;
        gal_gen_n++;
    } else gal11_fail++;
    if (inslot) gal_nat_clear(tmp);   /* the slot may later be the canvas / 1x3 video target => fill it all black (DMA, as in native mode) */
    if (ok) { gal_l_flag = gal_valid() ? 0u : 1u; gal_l_st = gal_s_avg | gal_s_max << 16; gal_l_st2 = gal_s_min; }
    SP(34, sx == 3 ? "1x3" : "1x1", pl_base(m->path), m->xr, m->yr, (int)sz, sraw ? " temp" : "",
        inslot ? "slot"
        : og   ? "SRM"
               : "alloc",
        (int)need,
        !ok           ? "ERROR"
        : gal_valid() ? "OK"
                      : "INVALID",
        (int)gal_nsh, (int)gal_s_min, (int)gal_s_avg, (int)gal_s_max, (int)gal_s_sat, (int)tus, (int)gal11_n, (int)gal11_slot, (int)gal11_tmp, (int)gal11_nomem,
        (int)gal11_fail);
    /* flush the summary at once (the gallery is often left by powering off - then only the header was written) */
    if (!pl_shut && lf && lf->fio_ok()) ser_flush();
out:
    if (draw) free(draw);
    if (sraw) free(sraw);
    if (!ok || !gal_valid()) { gal_placeholder(GAL_BLACK); return 0; }
    return 1;
}
static int gal_make(ser_mlv_t *m, uint8_t *tmp)   /* by grid; result in gal_cur */
{
    if (!pl_gal_grid) { gal_cur = gal_stg; return gal_make_big(m, tmp); }
    int c3 = gal_th3_load(m, pl_sb[0]); if (c3 == 2) { gal_placeholder(GAL_BLACK); return 0; } if (c3) { gal_cur = pl_sb[0]; gal_cache_n++; return 1; }
    int cb = gal_thm_load(m, gal_stg);
    if (cb == 2) {
        gal_placeholder(GAL_BLACK);
        return 0;
    }
    if (cb) {
        gal_th3_from_big(gal_stg, pl_sb[0], m);
        gal_cur = pl_sb[0];
        gal_cache_n++;
        return 1;
    }
    if (!tmp) { gal_placeholder(GAL_BLACK); return -1; }
    int r = gal_make_big(m, tmp);
    if (r == 1) { gal_th3_from_big(gal_stg, pl_sb[0], m); gal_cur = pl_sb[0]; } else gal_placeholder(GAL_BLACK);
    return r;
}
static int gal_make_big(ser_mlv_t *m, uint8_t *tmp)   /* thumbnail into gal_stg: cache (.THM), otherwise first frame => decode into tmp => sample => save */
{
    { int cb = gal_thm_load(m, gal_stg); if (cb == 2) { gal_placeholder(GAL_BLACK); return 0; } if (cb) { gal_cache_n++; return 1; } }
    if (!tmp) { gal_placeholder(GAL_BLACK); return -1; }   /* first pass: cache only */
    {   const int hd = pl_head(m);
        if (hd && !gal_fit(m) && gal_is11(m)) return gal_make11(m, tmp);   /* 1x1 clip */
        if (!hd || !gal_fit(m) || !pl_inf.v0sz || pl_inf.v0sz > PL_SBSZ) { gal_placeholder(GAL_BLACK); return 0; } }   /* 3x3 clips too */
    FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); if (!f) { gal_placeholder(GAL_BLACK); return 0; }
    int ok = FIO_SeekSkipFile(f, (int64_t)pl_inf.v0off, SEEK_SET) == (int64_t)pl_inf.v0off && FIO_ReadFile(f, pl_sb[0], pl_inf.v0sz) == (int)pl_inf.v0sz;
    FIO_CloseFile(f);
    uint32_t tus = 0;
    if (ok) ok = lf->dec_live(pl_sb[0], pl_inf.v0sz, tmp + 61u * D_PITCH + pr_xoff, m->xr, m->yr, D_PITCH, &tus) == 1;
    if (!ok) { gal_placeholder(GAL_BLACK); return 0; }
    gal_thumb_save_from(tmp, gal_stg, m, 0); gal_gen_n++;
    gal_l_flag = gal_valid() ? 0u : 1u; gal_l_st = gal_s_avg | gal_s_max << 16; gal_l_st2 = gal_s_min;
    SP(35, pl_base(m->path), m->xr, m->yr, (int)pl_inf.black, (int)pl_inf.white, (int)gal_nsh, (int)gal_s_min, (int)gal_s_avg, (int)gal_s_max, (int)gal_s_sat,
        gal_valid() ? "OK" : "INVALID", (int)tus);
    if (!gal_valid()) { gal_placeholder(GAL_BLACK); return 0; }   /* saved with the invalid flag => gray next time straight away */
    return 1;
}
static int pl_delete_clip(ser_mlv_t *m)   /* .MLV + .M00..M09 on A: and B: + ML/DATA .IDX/.THM/.TH3 */
{
    char p[64]; uint32_t sz; int n = 0, l;
    for (int card = 0; card < 2; card++) for (int e = -1; e < 10; e++) {
        snprintf(p, sizeof(p), "%s", m->path); p[0] = card ? 'B' : 'A'; l = strlen(p);
        if (e >= 0) { p[l - 3] = 'M'; p[l - 2] = '0'; p[l - 1] = (char)('0' + e); } else if (card) continue;
        if (FIO_GetFileSize(p, &sz) == 0 && FIO_RemoveFile(p) == 0) n++;
    }
    pl_idx_name(p, sizeof(p), m->path); FIO_RemoveFile(p);
    gal_thm_name(p, sizeof(p), m->path); FIO_RemoveFile(p);
    gal_th3_name(p, sizeof(p), m->path); FIO_RemoveFile(p);
    return n;
}
static void pl_rescan(void);
/* SCROLL WHEELS: in LV Canon sends the wheels as key events only in GUI mode 86 (= ML menu in LV,
 * consts.h GUIMODE_ML_MENU); otherwise it applies them directly to shutter / aperture (reading them back through
 * the exposure does not work with manual lenses / at the end of the range and drifted).
 * Same as the ML menu: Canon drawing into the front BMP off, mode 86, at the end mode 0 + drawing on. */
void SetGUIRequestMode(int mode); void redraw(void); void bmp_on(void); void bmp_off(void);
/* pl_gui_grab = ps->gui_grab (lvfix reads it too) */
/* Disabling Canon drawing is a synchronous flag (WINSYS_BMP_DIRTY_BIT_NEG), but Canon sometimes restores it by
 * itself after a zoom / LV restart (crop_rec sets it again after a bounce for this reason), presumably only after
 * our SetGUIRequestMode(86); the "Creative picture" dialog (GUI 86) then flashes when entering with a mode switch.
 * For the first 2 s after the grab the watcher in the decoder disables it again and counts it. */
int canon_gui_front_buffer_disabled(void);
static uint32_t pl_fbg_t0 = 0, pl_fbg_n = 0;
static void fbg_tick(void)   /* from the session decoder; nothing after the power switch */
{
    if (!pl_fbg_t0 || !pl_gui_grab || pl_shut) return;   /* pl_shut = power switch during playback (set at once) */
    const uint32_t el = (uint32_t)get_ms_clock() - pl_fbg_t0;
    if (el > 2000u) { pl_fbg_t0 = 0; return; }
    if (!canon_gui_front_buffer_disabled()) { canon_gui_disable_front_buffer(0); pl_fbg_n++; }
}
static void pl_gui(int on)
{
    if (on && !pl_gui_grab && lv && !RECORDING && !pl_shut && !PL_FOTO()) {
        const uint32_t h0 = (uint32_t)get_current_dialog_handler();   /* dialog handler before 86 (LV) */
        canon_gui_disable_front_buffer(0); SetGUIRequestMode(86);
        /* creating GUI 86 may load the Canon palette => isolate again at once */
        /* 200 ms in 10 ms steps, watching the flip / gate while dialog 86 is created */
        for (int i = 0; i < 20; i++) { msleep(10); cov_keep(); }
        pl_gui_grab = 1;
        {   const uint32_t h = (uint32_t)get_current_dialog_handler(); gl86e_h = (*(volatile int *)0x26574 == 86 && h != h0) ? h : 0u; }
        gl86e_arm();   /* if a foreign patch (crop_rec cm_ov) held enable during Loading => take it over now */
        /* start the fbg_tick watcher */
        /* no bmp_off/on (a hidden layer for 0.2 s let live LV flash through); Canon drawing is off */
        pl_fbg_t0 = (uint32_t)get_ms_clock() | 1u; pl_fbg_n = 0;
    } else if (!on && pl_gui_grab && !pl_pwr_ev) {   /* nothing after the power switch: do not restore GUI / BMP / patches */
        xs_unpatch();   /* held Loading patches (clrscr / NotifyBox / bmp_off); enable stays held until GUI 86 ends */
        if (!cov_want) bmp_off();   /* not under the cover (bmp_off = whole palette transparent => live LV) */
        SetGUIRequestMode(0); msleep(100);
        {   /* gate only after dialog 86 has REALLY ended (GUI mode != 86 and another handler), 1 s cap */
            const uint32_t t0 = (uint32_t)get_ms_clock() - 100u; int w = 0;
            while (w < 90 && !pl_shut && (*(volatile int *)0x26574 == 86 || (gl86e_h && (uint32_t)get_current_dialog_handler() == gl86e_h))) {
                msleep(10);
                w++;
            }
            gl86e_wait = (uint32_t)get_ms_clock() - t0;
            if (gl86e_wait > gl86e_waitmax) gl86e_waitmax = gl86e_wait;
            if (w >= 90) gl86e_cap++;
        }
        gl86e_release();   /* during Loading (clip switch) it stays held - xs_stop releases it after the session ends */
        if (!lf->fb_bounce() || PL_FOTO()) pl_fb_enable(1);
        /* bmp_on restores the Canon palette => under the cover only when the BMP is really off, and isolate at once */
        if (!cov_want) bmp_on(); else if (!bmp_is_on()) cov_bmp_on();
        pl_gui_grab = 0;
    }
}
static void pl_gui_release(void) { pl_gui(0); }
/* slot an address lies in (720p shows a clip from row P7_E) */
static int pl_slot_of(uint32_t a)
{
    for (int k = 0; k < PR_NB; k++)
        if (pr_ring[k] && (a & ~0x40000000u) - ((uint32_t)pr_ring[k] & ~0x40000000u) < pl_ring_sz) return k;
    return -1;
}
/* tile states for the BMP labels (pl_gal_badges): 0 thumbnail, 1 waiting to be generated, 2 no thumbnail (gray field in the BMP) */
#define GAL_NC 20   /* max tiles per page: 16:9 HDMI Q 5x4 */
static volatile uint8_t gal_cst[GAL_NC]; static volatile uint32_t gal_cver = 0, gal_ckey[GAL_NC];
static void gal_set_st(int c, int r, ser_mlv_t *m)   /* redraw even when only the resolution is learned (from .THM) */
{
    /* clip index hashed into the key (a plain index << 30 kept only 2 bits => clips 4 apart had the same key) */
    uint8_t st = r == 1 ? 0 : r < 0 ? 1 : 2; uint32_t k = (st | (uint32_t)m->xr << 2 | (uint32_t)m->yr << 18) ^ (uint32_t)(m - ser_mlv + 1) * 2654435761u;
    gal_cst[c] = st;
    if (gal_ckey[c] != k) { gal_ckey[c] = k; gal_cver++; }
}   /* bump always: the .THM resolution is known only after loading; same state would skip the redraw (labels only on the first row) */
static void pl_gal_tick(uint32_t *slotp)   /* from the decoder: draw / update the gallery (DMA) */
{
    static int canvas = -1, page_drawn = -1;
    int n = ser_nmlv; if (n < 1) { msleep(20); return; }
    if (pl_gal_sel >= n) pl_gal_sel = n - 1;
    if (pl_gal_sel < 0) pl_gal_sel = 0;
    int per = gal_per();
    int page = pl_gal_sel / per;
    static int grid_drawn = -1; if (grid_drawn != pl_gal_grid) { pl_gal_dirty = 1; grid_drawn = pl_gal_grid; }
    if (canvas < 0 || ser_show != (((uint32_t)pr_ring[canvas]) & ~0x40000000u)) pl_gal_dirty = 1;
    if (page != page_drawn) pl_gal_dirty = 1;
    if (pl_gal_dirty) {
        pl_gal_dirty = 0; pl_gal_busy = 1; uint32_t t0 = (uint32_t)get_ms_clock();
        int shown = pl_slot_of(ser_show), fresh = (canvas < 0 || ser_show != (((uint32_t)pr_ring[canvas]) & ~0x40000000u));
        if (fresh) { canvas = (int)*slotp; if (canvas == shown) canvas = (canvas + 1) % PR_NB; }
        int tmp = 0; while (tmp == canvas || tmp == shown) tmp++;
        gal_blk_make();
        gal_clear(pr_ring[canvas]);
        gal_t_clear = (uint32_t)get_ms_clock() - t0; gal_t_load = gal_t_blit = gal_t_gen = 0;
        ser_show = (uint32_t)pr_ring[canvas] & ~0x40000000u;
        int miss[GAL_NC] = { 0 }; gal_cver++;
        for (int c = 0; c < per && !pl_quit && pl_mode == 1; c++) {   /* 1st pass: cache (fast), missing = gray field */
            int i = page * per + c; if (i >= n) break;
            uint32_t ta = (uint32_t)get_ms_clock();
            int r = gal_make(&ser_mlv[i], 0); miss[c] = r < 0; gal_set_st(c, r, &ser_mlv[i]);
            uint32_t tb = (uint32_t)get_ms_clock();
            gal_blit(pr_ring[canvas], c);
            gal_t_load += tb - ta; gal_t_blit += (uint32_t)get_ms_clock() - tb;
        }
        gal_cver++;   /* labels (another task) may have drawn before the resolution was loaded from .THM => always redraw after the 1st pass */
        sync_caches();
        for (int c = 0; c < per; c++) { int i = page * per + c; if (i >= n) break; gal_border(pr_ring[canvas], c, i == pl_gal_sel ? GAL_SEL : GAL_BLACK); }
        sync_caches(); pl_gal_old = pl_gal_sel;
        for (int c = 0; c < per && !pl_quit && pl_mode == 1; c++) {   /* 2nd pass: generate the missing ones (react to selection changes in between) */
            if (!miss[c]) continue;
            if (page != pl_gal_sel / per || grid_drawn != pl_gal_grid) break;
            if (pl_gal_old != pl_gal_sel) {
                if (pl_gal_old >= 0 && pl_gal_old / per == page) gal_border(pr_ring[canvas], pl_gal_old % per, GAL_BLACK);
                gal_border(pr_ring[canvas], pl_gal_sel % per, GAL_SEL);
                sync_caches();
                pl_gal_old = pl_gal_sel;
            }
            int i = page * per + c; if (i >= n) break;
            uint32_t tg = (uint32_t)get_ms_clock();
            int r = gal_make(&ser_mlv[i], pr_ring[tmp]);
            gal_blit(pr_ring[canvas], c); gal_set_st(c, r, &ser_mlv[i]);
            sync_caches(); gal_border(pr_ring[canvas], c, i == pl_gal_sel ? GAL_SEL : GAL_BLACK); sync_caches();
            gal_t_gen += (uint32_t)get_ms_clock() - tg;
        }
        gal_cver++;   /* the same after the 2nd pass */
        /* first page drawn => the cover may be revealed */
        page_drawn = page; pl_gal_busy = 0; if (!gal_ok_t) { gal_ok_t = (uint32_t)get_ms_clock() | 1u; if (lg == &lg_720) lvplay_pl7[3]++; }
        gal_ms = (uint32_t)get_ms_clock() - t0;
        *slotp = (uint32_t)tmp;   /* the player then decodes outside the canvas */
        return;
    }
    if (pl_gal_old != pl_gal_sel) {   /* double buffer: copy the canvas (DMA) into the second slot, draw the frame there, then switch (no tearing) */
        int oth = 0; while (oth == canvas) oth++;
        edmac_copy_rectangle_adv((void *)((uint32_t)pr_ring[oth] | 0x40000000u), (void *)((uint32_t)pr_ring[canvas] | 0x40000000u), (int)D_PITCH, 0, 0,
            (int)D_PITCH, 0, 0, (int)D_PITCH, lg == &lg_720 ? (int)P7_GROWS : 2400);
        gal_dma_n++;
        sync_caches();
        if (pl_gal_old >= 0 && pl_gal_old / per == page) gal_border(pr_ring[oth], pl_gal_old % per, GAL_BLACK);
        gal_border(pr_ring[oth], pl_gal_sel % per, GAL_SEL); sync_caches();
        ser_show = (uint32_t)pr_ring[oth] & ~0x40000000u; canvas = oth;
        { int t = 0; while (t == canvas) t++; *slotp = (uint32_t)t; }
        pl_gal_old = pl_gal_sel;
        {   int c = pl_gal_sel % per, i = pl_gal_sel; if (i < n) SP(36, pl_base(ser_mlv[i].path), c, gal_cst[c], ser_mlv[i].xr, ser_mlv[i].yr, 0, 0); }
        return;
    }
    /* bit depth => labels again; info on the selected clip (8 kB header; not in the .THM cache) */
    if (gal_fh() && !pl_shut && !pl_quit && pl_gal_sel < n && !ser_mlv[pl_gal_sel].inf_ok) {
        ser_mlv_t *m = &ser_mlv[pl_gal_sel];
        const uint8_t b0 = m->inf_bpp;
        if (!pl_head(m)) m->inf_ok = 2;
        if (m->inf_bpp != b0) gal_cver++;
        return;
    }
    /* length and MB with the SD part */
    if (!pl_shut && !pl_quit && pl_mode == 1 && pl_gal_sel < n && !ser_mlv[pl_gal_sel].inf_sp) { gal_parts(&ser_mlv[pl_gal_sel]); return; }
    if (!pl_shut && !pl_quit && pl_mode == 1) {   /* bit depth for the top label: page cells without it (old .THM cache) => 1 header per pass */
        const int bp = gal_per(), b0 = pl_gal_sel / bp * bp;
        for (int i = b0; i < b0 + bp && i < n; i++) { ser_mlv_t *mb = &ser_mlv[i];
            if ((mb->inf_bpp && mb->inf_diso) || mb->inf_ok) continue;   /* DI1: also without the Dual ISO bits (old cache) */
            if (!pl_head(mb)) { mb->inf_ok = 2; } if (mb->inf_bpp) gal_cver++; return; }   /* gal_cver => labels again */
    }
    msleep(10);
}
static void pl_gal_enter(int sel)
{
    gal_blk_ok = 0;
    gal_ok_t = 0;
    pl_push = 0; /* push of the previous clip is no longer valid (the next clip sets it in pl_load) */ /* the reader was filling pl_sb[2] meanwhile => "black"
                                                                                                          tile = video data (noise behind the thumbnails) */
    pl_gal_sel = sel;
    pl_hold = 1;
    pl_pause = 1;
    pl_gen++;
    pl_gal_old = -1;
    pl_gal_dirty = 1;
    pl_mode = 1;
}
static volatile int pl_gal_wipe = 0;
static void pl_gal_wipe_now(void)   /* rows above the image (-61..0) in all slots to black - otherwise gallery leftovers above the video (coloured band ~2 %) */
{
    if (!gal_blk || !gal_blk_ok) return;
    for (int k = 0; k < PR_NB; k++) if (pr_ring[k]) lg->wipe(pr_ring[k]);   /* lg->wipe per mode; an AF session has only 2 slots (pr_ring NULL) */
}
/* columns by GT_BPR (1568 x 62 % 16 = 0) */
static void gal_13_wipe(uint8_t *slot)
{
    uint32_t xs[8];
    const int nn = gal_xtiles(3360u, xs);
    for (int b = 0; b < nn; b++) gal_dma(slot, xs[b], -61, gal_blk, GT_BPR, 62);
}
/* native: the clip does not cover the rows above it nor the left margin => clear the whole slot (gal_nat_clear) */
static int lg_nat_enter(void)   /* native geometry (IN-A shadow + pyramid register sets = lf->nat_enter) + gallery mapping */
{
    char msg[64]; msg[0] = 0;
    if (!lf->nat_enter(msg, sizeof(msg))) { PL_MSG("%s", msg); return 0; }
    gal_nat_map();
    return 1;
}
/* + 5.8K */
/* 1x3 clips are never played in 1080p (no reduced quality in the player); native hosts 5.7K 1.53 (does not fit 1x3) */
static int lg_nat_fits(struct ser_mlv_s *m) { return pl_nat_fit(m) || pl_af(m) || pl_og(m); }
static int lg_13_fits(struct ser_mlv_s *m) { return pl_13_fit(m); }
static const struct lv_geo lg_13 = {
    .kind = LVM_13, .name = "1x3", .r6804 = LVFIX_R6804_13, .fits = lg_13_fits, .doff = pl_13_doff,
    .cell = gal_13_cell, .clear = gal_13_clear, .wipe = gal_13_wipe, .enter = 0,
    .border = 12, .resample = 0, .fire_pools = 1, .calib = 1, .thm_on_play = 1, .gal_any = 0 };
static const struct lv_geo lg_nat = {
    .kind = LVM_NAT, .name = "1080p", .r6804 = LVFIX_R6804_NAT, .fits = lg_nat_fits, .doff = pl_nat_doff,
    .cell = gal_nat_cell, .clear = gal_nat_clear, .wipe = gal_nat_clear, .enter = lg_nat_enter,
    .border = 4, .resample = 1, .fire_pools = 0, .calib = 0, .thm_on_play = 0, .gal_any = 1 };
/* PL720: Canon 720p session (see pl7_on). The LCD shows what the live preview shows of that RAW
 * (HP1: top 80-89 % of an HFR recording in square pixels), a clip centred in that window (p7_row). Only clips with the x1 RAW width (2080, not tall) fit; the
 * gallery shows all clips in the band of the picture (gal_lay). */
static int lg_720_enter(void)
{
    char msg[64]; msg[0] = 0;
    if (!lf->nat_enter(msg, sizeof(msg))) { PL_MSG("%s", msg); return 0; }   /* lvfix: IN-A shadow (720p H range) + pyramid sets */
    p7_geo();
    lvplay_pl7[1]++; lvplay_ps7[5] = (uint32_t)shamem_read(0xC0F06804u);   /* PS7: mode the session really plays in */
    {
        char t[80];
        snprintf(t, sizeof(t), "PL720 720p session: IN-A H %d, 6804 %x, PS7 switches %d", (int)lf->nat_H(), (unsigned)lvplay_ps7[5], (int)lvplay_ps7[1]);
        pl_wlog(t);
    }
    return 1;
}
static int lg_720_fits(struct ser_mlv_s *m) { return pl_nat_fit(m) && (!pl_inf.rw || pl_inf.rw == 2080u); }   /* x1 RAW (1x1 clips have RAW >= 3000 px) */
static const struct lv_geo lg_720 = {
    .kind = LVM_NAT, .name = "720p", .r6804 = 0, .fits = lg_720_fits, .doff = pl_nat_doff,
    .cell = gal_nat_cell, .clear = gal_720_clear, .wipe = gal_nat_clear, .enter = lg_720_enter,
    .border = 4, .resample = 1, .fire_pools = 0, .calib = 0, .thm_on_play = 0, .gal_any = 1 };
/* after pl_head, in Canon 720p: 0 = the clip plays in the running LV (HFR), else its crop_mood_play code in Canon 1080p (| 0x2000 = 3x3 with the 16:9 crop) */
static int pl_7_of(ser_mlv_t *m)
{
    if (!pl_cs_on || (m->inf_fps1k >= 44000u && (pl_inf.vcls & 0x20u) && lg_720_fits(m) && pl7_ok() && (!pl_ext() || pl7_hdmi()))) return 0;
    const int t = pl_p5_ok() ? pl_tgt_of(m) : pl_kind_of(m) == LVM_13 ? pl_tgt13(pl_geo_of(m)) : 0;
    /* a clip nothing can show: 3x3 and the message there */
    return !t || t == 2 || !pl_xm_can(t) ? 2 | (pl_kind_of(m) == LVM_NAT && pl_c169_can() && pl_c169_fit(m) ? 0x2000 : 0) : t;
}
/* 1x1 playback: a 1x1 clip plays inside the RUNNING 1x1 Full preview (lvfix a1 path, the 1x1 Full presets such as 2K / 3.5K).
 * The slot is a replica of the live RAW buffer: RAW pitch (x5_geo o[0]); RAW row 0 = ps.show = slot + o[3] rows (RD a1 also
 * reads above it, r0 < 0); the clip image sits at cropPos (cx/8*14 B, cy rows) = exactly where mlv_lite compressed it
 * (lossless_compress_raw_rectangle(raw, width, cx, cy)) => a1 shows the clip the way the preview showed the recording
 * (aspect, framing, Bayer phase). The clip must come from the SAME mode (RAW width x height from RAWI = live RAW),
 * otherwise it is rejected with a reason (pl_x5_why). */
/* clip row in the RUNNING RAW = cropPosY + (top OB now - top OB at recording time). For 3.3K 16:9 Full crop_rec starts the
 * capture N rows of top OB lower (x5 skip_top 60 - N) => clips recorded with y1 60 / cy 60 and with y1 10 / cy 10 lie on the
 * same sensor rows; moving the bottom cut does not change y1. RAWI without y1 / not x5 => cy. */
extern int __attribute__((weak)) crop_rec_top_n(void);   /* top OB shift N of the LIVE register set (3.3K crop_33k_top_ap / X0 crop_x0_top_ap) */
static int pl_x5_cy(void)
{
    /* covers X0 too (crop_33k_top_ap alone put X0 clips "outside the frame", reason 3) */
    const int ap = &crop_rec_top_n ? crop_rec_top_n() : 0, y1 = (int)pl_inf.ay1;
    if (y1 < 2 || y1 > 200) return (int)pl_inf.cy;
    const int c = (int)pl_inf.cy + (60 - ap) - y1;
    return c >= 0 ? c : (int)pl_inf.cy;
}
static int pl_x5_fit(struct ser_mlv_s *m)
{
    const uint32_t hmax = pl_x5g[4] > pl_x5g[1] ? pl_x5g[4] : pl_x5g[1];   /* the slot has max(RAW height, RD reach) rows from row 0 */
    pl_x5_why = 0;
    if (!pl_x5g[0] || !pl_inf.v0sz || !(pl_inf.vcls & 0x20u)) { pl_x5_why = 2; return 0; }
    if (pl_tall(m)) { pl_x5_why = 1; return 0; }
    /* RAW width = mode (slot pitch); height only by reach (the readout is shortened at the bottom, measured) */
    if (pl_inf.rw != pl_x5g[2] || pl_x5g[0] != pl_x5g[2] * 14u / 8u || m->xr < 64u || m->yr < 16u || (m->xr & 7u) || (pl_inf.cx & 7u)) {
        pl_x5_why = 2;
        return 0;
    }
    if (pl_inf.cx + m->xr > pl_x5g[2] || (uint32_t)pl_x5_cy() + m->yr > hmax) { pl_x5_why = 4; return 0; }   /* row in the running RAW */
    /* the clip's own preset is running (its preview frame = its recording area) */
    {   const int i = pl_p11_of(m); if (i >= 0 && i == crop_mood_p11_now()) { pl_p5_skip3++; return 1; } }
    /* preview frame = recording area of the mode: the clip must lie inside, otherwise the preview would cut it */
    if (&mlvl_rx && &mlvl_ry && &mlvl_sx && &mlvl_sy && mlvl_rx >= 64 && mlvl_ry >= 16 &&
        ((int)pl_inf.cx < mlvl_sx || pl_x5_cy() < mlvl_sy || (int)(pl_inf.cx + m->xr) > mlvl_sx + mlvl_rx || pl_x5_cy() + (int)m->yr > mlvl_sy + mlvl_ry)) {
        pl_x5_why = 3;
        return 0;
    }
    return 1;
}
static uint32_t pl_x5_show(void) { return pl_x5g[3] * pl_x5g[0]; }   /* ps.show - slot start */
static uint32_t pl_x5_doff(void) { return (pl_x5g[3] + (uint32_t)pl_x5_cy()) * pl_x5g[0] + pl_inf.cx / 8u * 14u; }   /* + top OB normalization */
static uint32_t pl_show_off(void) { return lg->kind == LVM_X5 ? pl_x5_show() : lg == &lg_720 ? P7_E * D_PITCH : 0u; }
static void lg_x5_wipe(uint8_t *slot) { (void)slot; }   /* no gallery in 1x1 */
static const struct lv_geo lg_x5 = {
    .kind = LVM_X5, .name = "1x1", .r6804 = 0, .fits = pl_x5_fit, .doff = pl_x5_doff,
    .cell = 0, .clear = 0, .wipe = lg_x5_wipe, .enter = 0,
    .border = 4, .resample = 0, .fire_pools = 1, .calib = 0, .thm_on_play = 0, .gal_any = 0 };
/* 1x1 Full preview running (a1 ON) */
static int pl_x5_live(void) { return lf && lv && !LV_PAUSED && !RECORDING && lv_dispsize == 5 && lf->x5_geo(0, 0) != 0; }

static void pl_gal_play(void) { pl_gal_wipe = 1; pl_pause = 0; pl_switching = 1; pl_clip_req = pl_gal_sel; pl_gen++; pl_mode = 0; }
static void pl_end_or_loop(void)
{
    if (pl_loop) { pl_want_k = 0; pl_fr_base = pv_fr[0]; pl_t_base = (uint32_t)get_ms_clock(); pl_gen++; pl_need1 = 1; pr_loops++; }
    else { pl_eof = 1; pl_pause = 1; pl_gen++; }
}
/* -- Audio in the player: ASIF DAC driven like Canon's WAV playback (Ghidra FF139138):
 *   SetSamplingRate(rate, 1) -> FF10E968 SetASIFDACModeInterleaveINT16 (C0920210 = 6 + ASIF ctx+0x28 = 1) -> PowerAudioOutput
 *   (speaker / headphones per AudioIC) -> SetAudioVolumeOut -> StartASIFDMADAC(b0, n0, b1, n1, cbr, 0); end: StopASIFDMADAC
 *   + FF13758C (Unpower - called by Canon SoundDevStopOut FF111698 / SoundDevStandbyOut).
 * The callback runs in the Canon "ASIF" task (FF10E1F8; the interrupt only wakes a semaphore) => FIO is allowed (as in ML
 * wav_play). Code 2 = the DAC finished a buffer and the next one is free (Canon StartOutCBR FF111314 and the WAV cbr FF1376D4
 * queue the next one on 2), code 1 = DMA ran out without a next buffer, 3 = stop.
 * ASIF has a SINGLE callback slot for ADC and DAC (ctx 0x24404 +8) => if Canon audio input (ADC) still runs, its events come
 * to us => filter by the state at ctx+0xC (0x24410): DAC = 0x10x, ADC = 0x00x. Canon input loses its callback (same as
 * mlv_snd during REC).
 * Sync: audio starts from the video clock position (pl_t_base / pl_fr_base) + the offset from the MLV timestamps; every
 * seek / pause / clip change = stop and a new start. Real time only (pl_rt). Watch: Canon state before/after, callback codes,
 * drift (played vs clock), underruns. */
extern void StartASIFDMADAC(void *buf1, int n1, void *buf2, int n2, void (*cbr)(void *, int, int), void *arg);
extern void StopASIFDMADAC(void (*cbr)(void *, int, int), void *arg);
extern void SetNextASIFDACBuffer(void *buf, int n);
extern void SetSamplingRate(int rate, int unk);
extern void PowerAudioOutput(void);
extern void SetAudioVolumeOut(int vol);
#define AU_ASIF_CTX 0x24404u      /* ASIF.c ctx (iRamff10e3f8): +4 initialized, +8 callback, +0xC event state */
#define AU_AIC_CTX  0x24988u      /* AudioIC.c ctx (iRamff137114): +0xC initialized */
#define AU_SDEV_CTX 0x24460u      /* SoundDevice ctx (iRamff11123c): +0xC m_fStarted */
static void (*const au_dac_st16)(void) = (void (*)(void))0xFF10E968;   /* SetASIFDACModeInterleaveINT16 */
static void (*const au_dac_mo16)(void) = (void (*)(void))0xFF10E98C;   /* SetASIFDACModeSingleINT16 */
static void (*const au_unpower)(void) = (void (*)(void))0xFF13758C;    /* output Unpower (pair of PowerAudioOutput) */
/* 4 buffers in a ring (with 2, an SD clip underran: a read took up to 211 ms > 0.2 s of buffer): i plays in the DAC,
 * i+1 waits, i+2 and i+3 are ready. The callback (i finished) queues i+2 FIRST and only then reads the next block into i
 * => a read may take ~0.4 s instead of 0.2 s. */
#define AU_NB 4
static uint8_t *au_raw = 0, *au_buf[AU_NB]; static FILE *au_f[2];
static volatile int au_run = 0, au_busy = 0, au_stall = 0, au_end = 0, au_fin = 0, au_ok[AU_NB];
static volatile uint32_t au_nb = 0, au_len[AU_NB];
static uint32_t au_key_t = 0, au_key_fr = 0, au_t_stop = 0, au_starts = 0, au_pow = 0, au_vol = 0, au_bps = 0;
static int au_dma = 0, au_logged = 0, au_dis = 0;   /* au_dis: no audio in this session (memory / ASIF) */
static void au_state_sp(const char *tag)   /* watch: Canon audio state (before start / after end) */
{
    SP(37, tag, (int)MEM(AU_ASIF_CTX + 4u), (unsigned)MEM(AU_ASIF_CTX + 8u), (unsigned)MEM(AU_ASIF_CTX + 0xCu), (int)MEM(AU_SDEV_CTX + 0xCu),
        (int)MEM(AU_SDEV_CTX + 0x10u), (int)MEM(AU_SDEV_CTX + 0x14u), (int)MEM(AU_SDEV_CTX + 0x18u), (int)MEM(AU_AIC_CTX + 0xCu), (int)MEM(AU_AIC_CTX + 0x10u),
        (int)MEM(AU_AIC_CTX + 0x14u), (int)MEM(AU_AIC_CTX + 0x18u), (int)MEM(AU_AIC_CTX + 0x24u), (int)*(uint8_t *)(AU_AIC_CTX + 8u),
        (unsigned)MEM(0xC0920118u), (unsigned)MEM(0xC0920120u), (unsigned)MEM(0xC092020Cu), (unsigned)MEM(0xC0920210u), (unsigned)MEM(0xC0920220u));
}
/* audio data of block blk from byte off into dst (blk outside the track / missing => silence); used by start and callback */
static uint32_t au_fill(uint8_t *dst, int32_t blk, uint32_t off)
{
    uint32_t len = au_bsz - off;
    FILE *f = (blk >= 0 && (uint32_t)blk < au_n && au_off[blk] != AU_NONE) ? au_f[au_fi[blk]] : 0;
    if (!f) { memset(dst, 0, len); return len; }
    uint32_t pos = au_off[blk] + off;
    int r = (FIO_SeekSkipFile(f, (int64_t)pos, SEEK_SET) == (int64_t)pos) ? FIO_ReadFile(f, dst, len) : -1;
    if (r != (int)len) { if (r < 0) r = 0; memset(dst + r, 0, len - (uint32_t)r); }
    return len;
}
static void au_cbr(void *arg, int code, int n)
{
    uint32_t st = MEM(AU_ASIF_CTX + 0xCu);   /* event the ASIF task is calling for (not cleared before the call) */
    if (!(st & 0x100u)) return;   /* ADC (Canon input) - not ours */
    if (!au_run) return;
    if (code == 1) { au_stall = 1; return; }       /* DAC ran out without a next buffer: underrun or end of track */
    if (code != 2) return;
    au_busy = 1;
    int i = au_fin, j = (i + 2) % AU_NB;   /* i finished, i+1 plays, j = next ready buffer */
    if (au_ok[j]) { if (au_run) SetNextASIFDACBuffer(au_buf[j], (int)au_len[j]); }
    else au_end = 1;   /* end of track: queue nothing => it plays out, then code 1 */
    if (au_run && au_nb < au_n) { au_len[i] = au_fill(au_buf[i], (int32_t)au_nb, 0); au_ok[i] = 1; au_nb++; } else au_ok[i] = 0;
    au_fin = (i + 1) % AU_NB;
    au_busy = 0;
}
static void au_stop_cbr(void *arg, int code, int n) { }
static void au_close(void) { for (int q = 0; q < 2; q++) if (au_f[q]) { FIO_CloseFile(au_f[q]); au_f[q] = 0; } }
static void au_stop(void)
{
    if (!au_dma) return;
    au_run = 0;
    { uint32_t t = (uint32_t)get_ms_clock(); while (au_busy && (uint32_t)get_ms_clock() - t < 500u) msleep(5); }
    if (!au_stall) StopASIFDMADAC(au_stop_cbr, 0);   /* like Canon SoundDevStopOut: only while still running (not after code 1) */
    au_dma = 0; au_t_stop = (uint32_t)get_ms_clock();
}
static void au_start(void)
{
    if (!au_raw) { au_raw = malloc(AU_NB * AU_BMAX + 64u); sync_caches(); if (!au_raw) { SP(38); au_dis = 1; return; }
        /* uncached alias: FIO and DAC access it directly */
        au_buf[0] = (uint8_t *)((((uint32_t)au_raw + 31u) & ~31u) | 0x40000000u); for (int q = 1; q < AU_NB; q++) au_buf[q] = au_buf[q - 1] + AU_BMAX; }
    if (!MEM(AU_ASIF_CTX + 4u) || !MEM(AU_AIC_CTX + 0xCu)) { SP(39, (int)MEM(AU_ASIF_CTX + 4u), (int)MEM(AU_AIC_CTX + 0xCu)); au_dis = 1; return; }
    for (int q = 0; q < 2; q++) if (!au_f[q] && pr_path[q][0]) au_f[q] = FIO_OpenFile(pr_path[q], O_RDONLY | O_SYNC);
    if (!au_logged) { au_logged = 1; au_state_sp("before start"); }
    au_bps = au_rate * au_ch * 2u;
    SetSamplingRate((int)au_rate, 1);
    if (au_ch == 2u) au_dac_st16(); else au_dac_mo16();
    if (!au_pow) { PowerAudioOutput(); au_pow = 1; }   /* headphones: Canon waits ~200 ms (DelayHeadPhoneOut) => only once per session */
    SetAudioVolumeOut(pl_snd); au_vol = (uint32_t)pl_snd;
    /* position: video time (from the 1st frame) - audio offset */
    uint32_t tc = (uint32_t)get_ms_clock(), kt = pl_t_base, kf = pl_fr_base;
    int64_t tv_us = (int64_t)(kf - pv_fr[0]) * pl_inf.fpsd * 1000000 / (pl_inf.fpsn ? pl_inf.fpsn : 24000u) + (int64_t)(int32_t)(tc - kt) * 1000;
    int64_t pos = (tv_us - au_t0_us) * (int64_t)au_bps / 1000000; pos -= pos % (int64_t)(au_ch * 2u);
    int64_t blk = pos >= 0 ? pos / au_bsz : -((-pos + au_bsz - 1) / au_bsz);
    uint32_t off = (uint32_t)(pos - blk * (int64_t)au_bsz);
    if (blk >= (int64_t)au_n) { au_end = 1; au_key_t = kt; au_key_fr = kf; return; }   /* past the end of the track => nothing until the next seek */
    au_len[0] = au_fill(au_buf[0], (int32_t)blk, off); au_ok[0] = 1;
    for (int q = 1; q < AU_NB; q++) { int64_t b = blk + q; au_ok[q] = b < (int64_t)au_n; au_len[q] = au_ok[q] ? au_fill(au_buf[q], (int32_t)b, 0) : 0; }
    /* the reads took time => skip that much data in the 1st buffer (otherwise audio would lag by the read time) */
    uint32_t sk = ((uint32_t)get_ms_clock() - tc) * au_bps / 1000u; sk -= sk % (au_ch * 2u); if (sk + 4096u > au_len[0]) sk = 0;
    au_nb = (uint32_t)(blk + AU_NB); au_fin = 0; au_stall = 0; au_end = 0; au_busy = 0;
    au_len[0] -= sk;
    au_key_t = kt; au_key_fr = kf; au_run = 1; au_dma = 1; au_starts++;
    StartASIFDMADAC(au_buf[0] + sk, (int)au_len[0], au_ok[1] ? au_buf[1] : 0, au_ok[1] ? (int)au_len[1] : 0, au_cbr, 0);
}
/* driven from the player task (pl_dec_loop, every round): audio plays <=> real time, playing, nothing changing */
static void au_tick(void)
{
    int want = pl_snd && !pl_mute && au_clip_ok() && pl_rt && !pl_slow_on() && pl_streaming && !pr_stop && !pl_quit && pl_mode == 0 && !pl_pause && !pl_eof &&
               !pl_loading && !pl_switching && !pl_need1 && !pl_clk_wait && pl_clip_req < 0 && pl_seek_k < 0 && pl_del_req == -1 && !pl_del_dlg && pv_n;
    if (au_dma && (!want || au_key_t != pl_t_base || au_key_fr != pl_fr_base || au_stall)) {
        au_stop();
    }
    if (!want || au_dis) { au_end = 0; return; }
    if (au_end && au_key_t == pl_t_base && au_key_fr == pl_fr_base) return;   /* track finished => silence until the next seek */
    if (!au_dma && (uint32_t)get_ms_clock() - au_t_stop >= 150u) au_start();
    if (au_dma && au_vol != (uint32_t)pl_snd) { SetAudioVolumeOut(pl_snd); au_vol = (uint32_t)pl_snd; }
}
static void au_session_end(void)   /* player task, after the stream ended */
{
    if (pl_shut) { au_run = 0; return; }   /* power-off: no cleanup (powering off during playback froze the camera) */
    au_stop(); au_close(); au_dis = 0;
    if (au_pow) { au_unpower(); au_pow = 0; }
    if (au_starts || au_logged) {
        SP(40,
           (int)au_starts, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
           0, 0, 0);
        au_state_sp("ended");
    }
    au_starts = 0; au_logged = 0;
    if (au_raw) { free(au_raw); au_raw = 0; }
}
/* The band outside a 3x3 16:9 clip showed stale VRAM (measured) => handled by the "to169" crop (black band).
 * The fbg_tick watch stays as a functional safety net. */
static void pb2_dump(const char *tag)   /* on clip change and at session end */
{
    {
        struct lvplay_tframe f = { .W = pl_W,
            .H = pl_H,
            .pitch = D_PITCH,
            .log = pl_log,
            .log_n = &ser_sn,
            .log_sz = PL_LOG_SZ,
            .ok = pr_ok,
            .tag = tag,
            .clip = pr_m ? pl_base(pr_m->path) : "-" };
        pl_tp(LVPLAY_TP_CLIP_END, &f);
    } /* lvtest sampler: log lines PB1 / FXC3 / PB2 / PB7 + per-clip reset */
    SP(41, (int)pl_fbg_n, 0, pl_xm_active);
    if (&lvfix_pz7) SP(43,
                       (int)lvfix_pz7[0], (int)lvfix_pz7[1], (int)lvfix_pz7[2], lvfix_pz7[3] ? (int)(lvfix_pz7[3] - pl_t_start) : -1, (int)lvfix_pz7[4]);
    if (&lvfix_cr86)
        SP(44, (int)get_ms_clock(), (int)lvfix_cr86[0], (int)lvfix_cr86[1], (int)lvfix_cr86[2], (int)lvfix_cr86[3], (int)lvfix_cr86[4], (int)lvfix_cr86[5],
            (int)lvfix_cr86[6], (int)lvfix_cr86[7], (int)lvfix_cr86[8], (int)lvfix_cr86[9], (int)lvfix_cr86[10], (int)lvfix_cr86[11], (int)lvfix_cr86[12],
            (int)lvfix_cr86[13], (int)lvfix_cr86[14]);
    SP(46, (int)gl86e_n[0], (int)gl86e_n[1], (int)gl86e_n[2], (unsigned)gl86e_lr[0], (unsigned)gl86e_lr[1], (unsigned)gl86e_lr[2], (unsigned)gl86e_lr[3],
        (int)gl86e_t, gl86e_pret, (int)gl86e_try, (unsigned)gl86e_ins, (unsigned)gl86e_rb, (unsigned)MEM((uint32_t)&canon_gui_enable_front_buffer),
        (int)gl86e_wait, (int)gl86e_waitmax, (int)gl86e_cap, (int)gl86e_rel, (unsigned)gl86e_h);
    SP(47,
       (int)cov_n, (int)cov_re, (int)cov_tab, (int)cov_dsp, (int)cov_iso, (int)cov_ho_n, (int)cov_ho_lv, (int)cov_ho_fb, (int)cov_orph);
    SP(48, 0, 0, 0, 0,
       (int)pl_fbo86[0], (int)pl_fbo86[1], (int)pl_fbo86[2], (int)pl_fbo86[3], (int)pl_fbo86_t[0], (int)pl_fbo86_t[1], (int)pl_fbo86_t[2], (int)pl_fbo86_t[3]);
}
/* Reveal watchdog (session task): the reveal, its 3 s fallback and the test quit run in lvfix rl_task (prio 0x1f, lowest of ours) - in FX838
 * 59.94 none of them ran, the session stayed under Loading with sound. Not revealed 8 s after the stream start (gallery 11 s) => quit
 * (the stream then ends; lvfix progress watchdog <= 2 s) + PL9 line with the rl_task phase / age and the player tick phase. */
static volatile uint32_t pl_tick_ph = 0;   /* phase of pl_tick (rl_task): 1 guard / cover / SD / step, 2 draw / push, 3 test tick, 0 done */
/* RLY1 (EXPERIMENT): during a stream lvfix rl_task (0x1F, runs pl_tick) gets no CPU for 0.75-4.5 s
 * [measured: indirect: lvtest tick late, reveal 0.8-1.4 s, 59.94 6.6 s] - the session tasks (0x1E, decoder always behind the clock) eat what Canon leaves (TK2
 * 47-51 ms/s free after REC). Card safety does not depend on it (sd_watchdog is off in a session on purpose, the reader unlocks the SD itself; power switch /
 * APO synchronous), but the reveal, OSD, the SHUT_REQ fallback and the lvtest tick do. The yield lever lvplay_rly_on (decode loop msleep(10) when pl_tick has
 * not run for 200 ms) was SET ASIDE ([measured: 50p ABAB]: decodes -40 %, max gap still 540 / 699 ms with the cap hit, patch
 * archiv_kodu/2026_12_03_fx874/odlozeno). Passive export always (diagnostics of the starvation, read by lvtest): lvplay_rly[7]: [0] pl_tick runs during the
 * stream [1] stream ms [2] max gap ms [3] phase rl << 4 | pl at the max [4] [5] 0 (were yields / cap hits) [6] reveal ms after stream on. */
volatile uint32_t lvplay_rly[7];
static volatile uint32_t pl_tick_t = 0;   /* end of the last pl_tick (ms | 1), written by rl_task */
static void __attribute__((noinline)) rly_tick(uint32_t tn)   /* session task, next to pl9_tick: passive gap of pl_tick during the stream */
{
    if (!pl_streaming || pl_pwr_ev) return;
    const uint32_t b = (int32_t)(pl_tick_t - pl_t_start) > 0 ? pl_tick_t : pl_t_start, g = tn - b;
    lvplay_rly[1] = tn - pl_t_start;
    if (g > lvplay_rly[2]) { lvplay_rly[2] = g; lvplay_rly[3] = ((&lvfix_rl_ph[0] ? lvfix_rl_ph[0] : 9u) << 4) | pl_tick_ph; }
}
volatile uint32_t lvplay_pl9;   /* export (lvtest): sessions ended by the reveal watchdog */
static void __attribute__((noinline)) pl9_tick(uint32_t tn)
{
    const uint32_t d = tn - pl_t_start;
    if (pl_revealed || !pl_streaming || pl_quit || pl_shut || pl_pwr_ev || (int32_t)d < (pl_mode == 1 ? 11000 : 8000)) return;
    pl_quit = 1; lvplay_pl9++;
    const int age = &lvfix_rl_ph[0] && lvfix_rl_ph[1] ? (int)(tn - lvfix_rl_ph[1]) : -1, ph = &lvfix_rl_ph[0] ? (int)lvfix_rl_ph[0] : -1;
    PW(9, (int)d, age, ph, (int)pl_tick_ph, lv, (int)ser_shown_n, (int)pr_ok);   /* 7 conversions = 7 arguments */
}
/* The keys AND the power switch are both handled by Canon's GUI task. When it stands on a semaphore / mutex, nothing can be pressed and
 * the camera cannot be switched off, while the video keeps playing. So the session ends by itself after PL_GUI_STUCK ms: the readers
 * stop, the card and the memory are free again. Idle, the GUI task waits for a message (sleepReason 4), not for a lock (1 / 5). RAM reads only. */
#define PL_GUI_STUCK 1500u
static void __attribute__((noinline)) pl_gui_tick(uint32_t tn)
{
    static uint32_t obj = 0, t0 = 0;
    const struct task *g = (const struct task *)lvplay_gui_tsk;
    const uint32_t why = g ? g->sleepReason : 0u, o = g ? g->waitObjId : 0u;
    if (!pl_streaming || pl_quit || pl_shut || pl_pwr_ev || (why != 1u && why != 5u)) { t0 = 0; pl_gui_ms = 0; return; }
    if (!t0 || o != obj) { obj = o; t0 = tn | 1u; }
    const uint32_t d = (int32_t)(tn - t0) > 0 ? tn - t0 : 0u;
    pl_gui_ms = d; if (d > pl_gui_max) pl_gui_max = d;
    if (d < PL_GUI_STUCK) return;
    pl_gui_n++; pl_quit = 1; pl_gui_ms = 0; t0 = 0;
}
/* The decoder runs in the session task (no task of its own): the DryOS task table is full from boot (101/104), so the
 * player uses 3 tasks (lvplay + 2 readers). The HW path stream (lvfix stream_poll) is polled here at the start of every
 * round (every >= 20 ms, immediately on pr_stop) - end of stream = end of the loop. The stall watch runs from rl_task
 * (pl_step). */
static volatile uint32_t pr_dh[4];   /* DEK1: decode times of the session < 30 / 30-50 / 50-80 / >= 80 ms (instead of the removed DS1 / DS4 probes) */
static void ph1_start(void)   /* PH1: after a successful stream_begin of a PL720 session (the error paths before it need no restore) */
{
    ph1_act = 0;
    if (lg != &lg_720 || pl_shut || pl_pwr_ev || !mlvl_lv_quiet) return;
    lvplay_ph1[0]++;
    uint32_t st[4]; const int r = mlvl_lv_quiet(st);
    if (r == -1) lvplay_ph1[3]++; else if (r < 0) lvplay_ph1[4]++;
    else { lvplay_ph1[1]++; if (r & 2) lvplay_ph1[2]++; ph1_act = 1; ph1_k = pl_kelvin(); pl_kv_rlc = -1; }   /* session runs with the WB of this clip */
    lvplay_ph1[5] = st[1]; lvplay_ph1[6] = st[2];
    SP(129, r, (int)st[0], (int)st[1], (int)st[2], (int)st[3]);
}
static void ph1_end(void)   /* PH1: after the session (stream_end = LV restart => Canon restarts AEWB + lvface); 9 = still suspended */
{
    if (!ph1_act) return;
    ph1_act = 0;
    const int s = mlvl_aewb_state ? mlvl_aewb_state() : -2;
    lvplay_ph1[7] = (uint32_t)s; if (s == 9) lvplay_ph1[8]++;
    SP(130, s, s == 9 ? "STUCK (AEWB suspended until the next LV restart)" : "back");
}
static void pl_dec_loop(void)
{
    pr_run = 1;
    /* 5.8K: 1 slot (the compact buffer is displayed, not the slot) */
    uint32_t slot = pl_nring > 1u ? 1u : 0u, tlast = (uint32_t)get_ms_clock(), tpoll = tlast, tq = 0;
    for (;;) {
        {   uint32_t tn = (uint32_t)get_ms_clock();
            /* end: keep the last frame until pl_draw has the cover up (<= 1 tick), then stop the stream */
            if (pl_quit && !xs_on && pl_relaunch < 0 && !pl_shut && !pl_pwr_ev && !PL_FOTO() && lv && !gui_menu_shown()) {
                if (!tq) tq = tn | 1u;
                if ((int32_t)(tn - tq) < 250) { msleep(10); continue; } }
            /* pr_stop only with quit/shut => poll ends soon; x5: end of a1 / quit */
            if (pr_stop || tn - tpoll >= 20u) {
                tpoll = tn;
                if (lg->kind == LVM_X5 ? lf->x5_poll(tn) : lf->stream_poll(tn)) break;
                if (pr_stop) {
                    msleep(20);
                    continue;
                }
            }
            if (!pl_pause && !pl_loading && pv_n && pl_clip_req < 0) pl_play_ms += tn - tlast;
            pl9_tick(tn); rly_tick(tn); pl_gui_tick(tn);
            tlast = tn; }
        au_tick();
        if (pl_gal_relaunch_req) {
            pl_gal_relaunch_req = 0;
            pl_relaunch = pl_cur_clip;
            pl_relaunch_gal = 1;
            xs_start("Loading gallery");
            pl_quit = 1; /* the cover only says "Loading gallery" */
            SP(54, "FX288 do 3x3");
        }
        if (pl_del_req >= 0 || pl_del_req == -2) {   /* delete clip(s): stop the readers, close files, delete, rescan; -2 = all marked */
            int c = pl_del_req; pl_del_req = -1;
            /* cover right away (keys are locked under it) */
            pl_del_stop = 0; pl_del_cov = 1; if (!xs_on) { xs_start(c == -2 ? "Deleting clips" : "Deleting clip"); xs_keep = 1; }
            pl_hold = 1; pl_gen++;
            { uint32_t tw = (uint32_t)get_ms_clock(); while ((!rd_idle[0] || !rd_idle[1]) && (uint32_t)get_ms_clock() - tw < 8000u) msleep(10); }
            for (int b = 0; b < PL_NSB; b++) pl_bst[b] = 0;
            for (int q = 0; q < 2; q++) if (pl_f[q]) { FIO_CloseFile(pl_f[q]); pl_f[q] = 0; }
            au_stop(); au_close();
            if (c == -2) {
                uint32_t t0 = (uint32_t)get_ms_clock(); int tot = pl_del_all ? ser_mlv_total : pl_mk_count(), k = 0, ok = 0, nf = 0, first = -1, pass = 0;
                pl_del_k = 0; pl_del_n = tot > 0 ? tot : 1;
                for (;;) {   /* "all on card": after each batch rescan and delete the next batch until the card is empty */
                    int dn = 0;
                    /* MENU / power switch = stop after this clip */
                    for (int i = 0; i < ser_nmlv && !pl_del_stop && !pl_shut && !pl_pwr_ev; i++) if (pl_del_all || ser_mlv[i].mk) {
                        k++; if (k > pl_del_n) pl_del_n = k; pl_del_k = k; SP(55, k, pl_del_n);   /* progress state for the gallery */
                        /* progress on the cover (ld_text draws the dots) */
                        if (pl_del_n > 1) snprintf(xs_sub, sizeof(xs_sub), "Deleting %d/%d", k, pl_del_n);
                        int nd = pl_delete_clip(&ser_mlv[i]); nf += nd; if (nd > 0) { ok++; dn++; }
                        if (pl_del_all) SP(56, pl_base(ser_mlv[i].path)); else SP(57, ser_mlv[i].path, nd);
                        if (first < 0) first = i;   /* the cursor then goes to the first deleted position */
                    }
                    if (!pl_del_all || !dn || ++pass >= 64 || pl_del_stop || pl_shut || pl_pwr_ev) break;
                    pl_rescan(); if (ser_nmlv < 1) break;
                }
                SP(58, pl_del_all ? " (ALL ON CARD)" : "", ok, tot, nf, pass + 1, (int)((uint32_t)get_ms_clock() - t0),
                   (int)pl_del_cov, (int)pl_del_stop, (int)(pl_shut || pl_pwr_ev));
                pl_mk_clear(); pl_gal_selm = 0; pl_del_all = 0;   /* close the selection BEFORE leaving the delete state => SELECT does not flash */
                if (ok >= tot) PL_MSG("Deleted %d clip%s", ok, ok == 1 ? "" : "s");
                else if (pl_del_stop) PL_MSG("Stopped: deleted %d of %d clips", ok, tot);
                else PL_MSG("Deleted %d of %d clips", ok, tot);
                pl_del_n = 0;
                c = first < 0 ? 0 : first;
            } else if (c < ser_nmlv) {
                char nm[20]; snprintf(nm, sizeof(nm), "%s", pl_base(ser_mlv[c].path));
                pl_del_k = 1; pl_del_n = 1;
                int nd = pl_delete_clip(&ser_mlv[c]);
                SP(59, ser_mlv[c].path, nd);
                if (nd > 0) PL_MSG("Deleted %s", nm); else PL_MSG("Delete failed");
                pl_del_n = 0;
            }
            /* uncover like at session end; nothing after the power switch */
            if (pl_del_cov) {
                pl_del_cov = 0;
                if (xs_on && !pl_shut && !pl_pwr_ev) {
                    xs_stop(0);
                    xs_unpatch();
                    bmp_fill(COLOR_EMPTY, 0, 0, 720, 480);
                    cov_stop();
                }
            }
            pl_rescan();
            if (ser_nmlv < 1) { pl_quit = 1; continue; }
            if (c >= ser_nmlv) c = ser_nmlv - 1;
            if (pl_mode == 1) { pl_gal_sel = c; pl_gal_dirty = 1; pl_gal_old = -1; }
            else { pl_pause = 1; pl_switching = 1; pl_clip_req = c; }
            continue;
        }
        if (pl_mode == 1) { if (!pl_hold) pl_hold = 1; for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u) pl_bst[b] = 0;
            if (!rd_idle[0] || !rd_idle[1]) { msleep(5); continue; }
            pl_gal_tick(&slot); continue; }   /* gallery */
        if (pl_clip_req >= 0) {   /* other clip: stop the readers, load, restart */
            pl_hold = 1; pl_gen++; au_stop(); au_close();
            if (pl_tp(LVPLAY_TP_CLIP_N, 0)) pb2_dump("clip switch");   /* the lvtest sampler has data of the clip (PB1 / PB2) */
            uint32_t tw = (uint32_t)get_ms_clock();
            while ((!rd_idle[0] || !rd_idle[1]) && (uint32_t)get_ms_clock() - tw < 8000u) msleep(10);
            for (int b = 0; b < PL_NSB; b++) pl_bst[b] = 0;
            int c = pl_clip_req; pl_clip_req = -1; pl_switching = 1;
            SP(60, pl_cur_clip, c, (int)get_ms_clock(), (int)pr_ok, rd_idle[0], rd_idle[1], (int)((uint32_t)get_ms_clock() - tw));
            /* Canon 720p has no mode switch: a clip it cannot play => message, the gallery stays as it is */
            if (pl_gal_wipe && lg == &lg_720 && c < ser_nmlv) {
                ser_mlv_t *m = &ser_mlv[c]; const int hd = pl_head(m);
                if (!hd || !pl_fmt_ok(m)) {
                    if (hd) pl_fmt_msg(m); else PL_MSG("%s: cannot read header", pl_base(m->path));
                    pl_gal_wipe = 0; pl_switching = 0; pl_pause = 1; pl_mode = 1; continue; } }
            if (pl_gal_wipe) { pl_gal_wipe = 0; pl_gal_wipe_now(); }
            if (pl_load(c)) { pl_ring_black();   /* new clip rectangle (2.39 / 2.20 / 5.7K in the 2.46 frame, without restart) */
                              uint32_t kk = pl_kelvin(); if ((uint32_t)lens_info.kelvin != kk || lens_info.wb_mode != 9) lens_set_kelvin((int)kk); }
            /* pause is kept (paused => show the 1st frame of the new clip and stop), otherwise keep playing */
            pl_want_k = 0; pl_cur_k = 0; pl_eof = 0; pl_need1 = 1; pl_gen++; pl_hold = 0;
            continue;
        }
        if (pl_hold_dir && pl_streaming && !pl_quit) {   /* holding Left/Right: repeat after 0.25 s, next step only after the previous one is shown */
            uint32_t tn = (uint32_t)get_ms_clock(), h = tn - pl_hold_t0;
            static uint32_t lr = 0;
            if (h > 250u && tn - lr >= 40u && !pl_need1 && pl_seek_k < 0) {
                /* while held, step by 4 right away (step 1 = short press), then 8 / 24 / 48 */
                int32_t st = h < 1000u ? 4 : h < 2000u ? 8 : h < 3000u ? 24 : 48;
                lr = tn; pl_eof = 0; pl_key_t = tn; pl_seek((int32_t)pl_cur_k + pl_hold_dir * st, 1);
            }
        }
        if (pl_slow_req) { const int on = pl_slow_req == 1; pl_slow_req = 0;   /* SLOW2: rebase the clock from the shown frame, no seek */
            if (!pl_slow != !on) { pl_slow = on; pl_fr_base = pl_cur_fr; pl_t_base = (uint32_t)get_ms_clock();
                if (on) {   /* SLOW3: continue from the newest frame read ahead, older ready buffers back to the readers (same task as the decoder) */
                    int nb = -1; const uint32_t g = pl_gen; lvplay_slow3[0]++;
                    for (int b = 0; b < PL_NSB; b++)
                        if (pl_bst[b] == 2u && pl_bg[b] == g && pl_bk[b] > pl_cur_k && pl_bk[b] < pv_n && (nb < 0 || pl_bk[b] > pl_bk[nb])) nb = b;
                    if (nb >= 0) { const uint32_t kb = pl_bk[nb]; pl_fr_base = pv_fr[kb]; lvplay_slow3[1]++; lvplay_slow3[2] = kb - pl_cur_k;
                        for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && pl_bk[b] < kb) pl_bst[b] = 0; }
                    else {   /* SLOW4: no ready frame ahead => the oldest frame being read (shown as soon as its read ends) */
                        for (int b = 0; b < PL_NSB; b++)
                            if (pl_bst[b] == 1u && pl_bg[b] == g && pl_bk[b] > pl_cur_k && pl_bk[b] < pv_n && (nb < 0 || pl_bk[b] < pl_bk[nb])) nb = b;
                        if (nb >= 0) { const uint32_t kb = pl_bk[nb]; pl_fr_base = pv_fr[kb]; lvplay_slow3[3]++; lvplay_slow3[2] = kb - pl_cur_k; } } } } }
        if (pl_seek_k >= 0) {
            pl_want_k = pl_seek_k;
            pl_seek_k = -1;
            pl_fr_base = pv_fr[pl_want_k];
            pl_t_base = (uint32_t)get_ms_clock();
            pl_eof = 0;
            pl_need1 = 1;
            pl_gen++;
        }
        if (!pv_n || pl_loading) { msleep(20); continue; }
        if (pl_clk_wait) {   /* start: wait until the LV path shows the 1st frame, then run the clock from it (otherwise a ~0.5 s jump) */
            if (!ser_shown_n) { msleep(3); continue; }
            pl_fr_base = pv_fr[pl_cur_k]; pl_t_base = (uint32_t)get_ms_clock(); pl_clk_wait = 0;
        }
        uint32_t g = pl_gen;
        pl_flush_stale(g);
        fbg_tick();
        if (pl_pause && !pl_need1) { dc_wait++; msleep(10); continue; }
        int pick = -1;
        if (pl_need1 || !pl_rt) {   /* exactly pl_want_k (seek, step, all frames) */
            if (!pl_need1) { int32_t w = (int32_t)pl_cur_k + 1; if (w >= (int32_t)pv_n) { pl_end_or_loop(); continue; } pl_want_k = w; }
            int32_t w = pl_want_k; int wf = pv_fi[w];
            for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && (int32_t)pl_bk[b] == w) pick = b;
            if (pick < 0 && (rd_dead[wf] || !pr_path[wf][0] || (rd_pgen[wf] == g && rd_pos[wf] >= w))) {
                pl_cur_k = (uint32_t)w;
                pl_need1 = 0;
                pl_skip++;
                continue;
            }
            if (pick < 0) for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && (int32_t)pl_bk[b] < w) pl_bst[b] = 0;   /* older than wanted => release */
        } else {   /* real time: the nearest one newer than the displayed frame */
            uint32_t ck = pl_clock_k(0);
            if (ck >= pv_n) { pl_end_or_loop(); continue; }
            pl_want_k = (int32_t)ck;
            for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && pl_bk[b] <= pl_cur_k) { pl_bst[b] = 0; pl_late++; }
            for (int b = 0; b < PL_NSB; b++) if (pl_bst[b] == 2u && (pick < 0 || pl_bk[b] < pl_bk[pick])) pick = b;
            /* not yet due => wait (otherwise it runs ahead of the SD frames => late) */
            if (pick >= 0 && pl_bk[pick] > pl_clock_k(55u) && pl_bk[pick] > pl_cur_k + 1u) { pl_early++; msleep(2); continue; }
            if (pick >= 0 && pl_bk[pick] + 3u < ck) {   /* far behind and a newer one exists => take that */
                int nb = -1;
                for (int b = 0; b < PL_NSB; b++)
                    if (b != pick && pl_bst[b] == 2u && pl_bk[b] > pl_bk[pick] && (nb < 0 || pl_bk[b] < pl_bk[nb])) nb = b;
                if (nb >= 0) { pl_bst[pick] = 0; pl_late++; pick = nb; }
            }
        }
        if (pick < 0) { dc_wait++; msleep(2); continue; }
        pl_bst[pick] = 3u;
        uint32_t k = pl_bk[pick], t0 = (uint32_t)get_ms_clock(), tus = 0;
        /* PB1 (sampler): state before decode */
        uint32_t tck = 0, tfl = 0, tok = 0;
        if (pl_tprobe) {
            tck = pl_clock_k(0);
            tfl = (uint32_t)pl_rt | (uint32_t)pl_pause << 1 | (uint32_t)pl_need1 << 2;
            tok = pr_ok;
        }
        int r = lf->dec_live(pl_sb[pick], pv_sz[k], pr_ring[slot] + PL_DOFF(), pl_W, pl_H, pl_pitch, &tus);   /* slot pitch */
        vs_note(r, pv_sz[k]);
        if (pl_tprobe) {
            struct lvplay_tframe f = { .src = pl_sb[pick],
                .src_sz = pv_sz[k],
                .k = k,
                .slot = (uint32_t)pick,
                .t0 = t0,
                .hw_us = tus,
                .ck = tck,
                .fl = tfl,
                .ok = tok,
                /* PB4 + PB1 (sampler): the decoder still holds the source */
                .late = pl_late,
                .early = pl_early,
                .dcw = dc_wait,
                .t_start = pl_t_start };
            pl_tp(LVPLAY_TP_DECODED, &f);
        }
        pl_bst[pick] = 0;
        uint32_t tt = (uint32_t)get_ms_clock() - t0;
        if (r == 1 && pl_bg[pick] == g) {
            /* staging = a free ring slot */
            if (k == 0 && lg->thm_on_play && pr_m && gt_buf && !gal_thm_exists(pr_m)) {
                int sh = pl_slot_of(ser_show), st = 0;
                while (st == (int)slot || st == sh) st++;
                gal_thumb_save_img((const uint8_t *)(((uint32_t)pr_ring[slot] & ~0x40000000u) + PL_DOFF()), pr_ring[st], pr_m, 1); gal_play_n++;
            }
            /* 1x1: RAW row 0; 5.8K: the compact buffer only after the full copy */
            ser_show = pl_og_ses ? pl_og_pack(pr_ring[slot]) : ((uint32_t)pr_ring[slot] & ~0x40000000u) + pl_show_off();
            if (pl_tprobe) {
                struct lvplay_tframe f = {
                    .img = (const uint8_t *)((((uint32_t)pr_ring[slot] & 0x1FFFFFFFu) | 0x40000000u) + PL_DOFF()), .k = k, .t_start = pl_t_start
                };
                pl_tp(LVPLAY_TP_FRAME, &f);
            } /* PB7 (sampler): uncached pixel (0,0), also in 1x1 */
            if (pl_tprobe && lg->kind != LVM_X5) {
                struct lvplay_tframe f = { .img = pr_ring[slot] + PL_DOFF(),
                    .k = k,
                    .slot = slot,
                    .W = pl_W,
                    .H = pl_H,
                    .pitch = pl_pitch,
                    .t_start = pl_t_start,
                    .nkeys = pl_nkeys,
                    .show = (const uint8_t *)(ser_show | 0x40000000u),
                    .show_rows = lg == &lg_720 ? lf->nat_H() + 62u : 0u };
                pl_tprobe->ev(LVPLAY_TP_SHOWN, &f);
            } /* PB2 (sampler; pitch D_PITCH) */
            if (!pl_pause && pl_rt && k > pl_cur_k) { pl_play_shown++; pl_play_gap += k - pl_cur_k - 1u; }
            /* no +42 offset (a negative difference => immediate "end of clip") */
            /* clock from the displayed frame (seek / clip / loop) */
            if (pl_need1 && pl_rt && !pl_pause) { pl_fr_base = pv_fr[k]; pl_t_base = (uint32_t)get_ms_clock(); }
            pl_cur_k = k; pl_cur_fr = pv_fr[k]; pr_ok++; slot = (slot + 1u) % pl_nring; pl_need1 = 0; pl_switching = 0;   /* 1x1 = 2 slots */
        }
        else if (r != 1) { pr_bad++; pr_last_err = (uint32_t)r; msleep(20); if (pl_need1) { pl_cur_k = k; pl_need1 = 0; } }
        pr_dsum += tus;
        if (tus > pr_dmax) pr_dmax = tus;
        pr_dh[tus < 30000u ? 0 : tus < 50000u ? 1 : tus < 80000u ? 2 : 3]++;
        pr_tsum += tt;
        if (tt > pr_tmax) pr_tmax = tt;
    }
    pr_run = 0;
}
/* -- session: memory, 1st clip, (once per boot) reference decode in paused LV + placement check, stream, cleanup -- */
/* The session ends WITHOUT Pause/Resume LV: the empty 1st REC after the player was caused by the C0F085B0 crop restored
 * by lvfix after decode, not by the LV state (measured), so no Pause/Resume is needed (it also blanked the LCD).
 * 1x3 / native: stream_end with bounce; 1x1: a1 keeps running. */
static volatile uint32_t pl_end_n = 0;
/* a mode switch to a different non-1x3 mode follows right after the stream (pl_step) => skip the bounce; relaunch into 1x3 needs it */
static int pl_nobnc_ok(void)
{
    if (pl_shut || RECORDING || !lv) return 0;   /* after the power switch (pl_pwr_ev, declared below) no bounce either: nothing may run after power-off */
    if (pl_relaunch < 0 || pl_relaunch >= ser_nmlv) return 0;   /* end of session => bounce in stream_end (no Pause/Resume) */
    int t;   /* target class: 1 = 1x3, 2 = 3x3, 4 = 1x1 */
    if (pl_relaunch_gal) t = 2;
    else if (pl_rl_tgt) t = (pl_rl_tgt & 0xFF) == 4 ? 4 : (pl_rl_tgt & 0xFF) == 2 ? 2 : 1;
    else t = pl_kind_of(&ser_mlv[pl_relaunch]) == LVM_13 ? 1 : 2;
    const int cur = lg->kind == LVM_13 ? 1 : lg->kind == LVM_X5 ? 4 : 2;
    return t != 1 && t != cur;   /* a different non-1x3 mode => the mode switch restarts LV anyway */
}
static void pl_session(void)
{
    static uint8_t *raw_bufs[PR_NB]; uint32_t nb = 0, RB = D_PITCH * (D_ROWS + 64u), NBW = PR_NB;
    const int x5 = lg->kind == LVM_X5;
    pl_sbsz = PL_SBSZ_13; pl_pitch = D_PITCH; pl_nring = PR_NB;
    if (x5) {   /* 1x1: slot = RAW replica (RAW pitch x (rows above row 0 + max(RAW height, RD reach))), 2 slots, sources 7.25 MB */
        uint32_t g[5] = { 0 }; if (!lf->x5_geo(g, 5)) { PL_MSG("1x1 preview not running - wait for the picture"); return; }
        for (int q = 0; q < 5; q++) pl_x5g[q] = g[q];
        pl_pitch = g[0]; RB = g[0] * (g[3] + (g[4] > g[1] ? g[4] : g[1]) + 2u); NBW = 2u; pl_nring = 2u; pl_sbsz = PL_SBSZ_X5;
        SP(61, (int)g[0], (int)g[2], (int)g[1], (int)g[3], (int)g[4], (int)RB, (int)NBW, (int)pl_sbsz, PL_NSB);
    }
    for (int k = 0; k < PR_NB; k++) pr_ring[k] = 0;   /* no stale pointers (1x1 has only 2 slots) */
    pl_af_ses = 0; pl_og_ses = 0; pl_rb_rows = 0; pl_nsb = PL_NSB;
    /* 5.7K 1.53 / 5.8K: the clip the session starts with sizes the slot BEFORE allocation */
    if (!x5 && !pl_gal_start && pl_nat && lg != &lg_720 && pl_menu_sel >= 0 && pl_menu_sel < ser_nmlv) {
        uint8_t *hb = malloc(8192u + 64u);
        if (hb) {
            sync_caches(); uint8_t *ob = pl_hbuf; pl_hbuf = (uint8_t *)((((uint32_t)hb + 63u) & ~63u) | 0x40000000u);   /* same as in pl_step */
            ser_mlv_t *m = &ser_mlv[pl_menu_sel];
            if (pl_head(m) && (pl_inf.vcls & 0x20u)) {
                /* 5.8K: slot = upper bound of pl_og_geo for H <= Hb (1 SRM block, decoder only), compact 2 x 3640 x (Hb + 62), sources 2 x PL_SBSZ_OG; pl_load
                 * checks exactly */
                if (pl_og(m)) {
                    const uint32_t Hb = lf->nat_H() > 1290u ? lf->nat_H() : 1290u; uint32_t P = 0, h0 = 0, s0 = 0;
                    RB = pl_og_geo(m, Hb, &P, &h0, &s0);
                    NBW = 1u;
                    pl_nring = 1u;
                    pl_sbsz = pl_og_sbsz(m);
                    pl_nsb = 2u;
                    pl_pitch = P;
                    pl_og_ses = 1;
                    pl_ogc_rows = Hb + 62u;
                    SP(62, pl_base(m->path), m->xr, m->yr, (int)pl_inf.cx, (int)pl_inf.cy, (int)pl_inf.v0sz, (int)(pl_ogc_rows * D_PITCH), (int)RB, (int)P,
                        (int)h0, (int)s0, (int)pl_sbsz, (int)pl_nsb, (int)lf->nat_H());
                } else if (pl_af(m)) { /* slot = upper bound of pl_af_geo for H <= Hb: cy + 1 + 3*(Hb + 62) + 70 (pl_load checks exactly and restarts once if
                                          needed) */
                    const uint32_t Hb = lf->nat_H() > 1290u ? lf->nat_H() : 1290u, rows = pl_inf.cy + 3u * Hb + 257u;
                    RB = D_PITCH * rows; NBW = 2u; pl_nring = 2u; pl_sbsz = PL_SBSZ_X5; pl_af_ses = 1;
                    SP(63, pl_base(m->path), m->xr, m->yr, (int)pl_inf.cx, (int)pl_inf.cy,
                       (int)pl_inf.v0sz, (int)rows, (int)RB, (int)NBW, (int)pl_sbsz, PL_NSB, (int)lf->nat_H());
                }
            }
            pl_hbuf = ob; free(hb);
        }
    }
    uint8_t *hraw = 0, *csrc_raw = 0, *csrc_raw2 = 0;
    uint32_t om = lens_info.wb_mode, ok = lens_info.kelvin, wb_set = 0, wb_late = 0;
    pr_stop = 0;   /* pr_stop stays 1 after a session => pl_read would read nothing and the next start would end at once */
    snprintf(pl_ph, sizeof(pl_ph), "memory...");
    static uint8_t *sbraw[PL_NSB];
    /* RAW video off => mlv_lite returns its memory from ShootTask, sometimes only after ch4 is already idle. An allocation before that finds nothing
     * ("not enough memory" on a healthy camera, measured) => wait for it; not held = no delay, the limit = the old behaviour. */
    if (&mlvl_mem[0] && mlvl_mem[10]) {
        const uint32_t tm = (uint32_t)get_ms_clock();
        while (mlvl_mem[10] && (uint32_t)get_ms_clock() - tm < 3000u && !pl_quit && !pl_shut && !pl_pwr_ev && !PL_FOTO()) msleep(20);
        char t[56]; snprintf(t, sizeof(t), "MW1 mlv_lite memory: waited %d ms, held %d", (int)((uint32_t)get_ms_clock() - tm), (int)mlvl_mem[10]); pl_wlog(t);
    }
    const int mlh = &mlvl_mem[0] ? (int)mlvl_mem[10] : -1;   /* memory mlv_lite still holds (log) */
    const int og = pl_og_ses; const uint32_t ral = og ? 0x3Fu : 0xFFFu;   /* 5.8K slot = a whole SRM block (41 058 304 B) => 64 B alignment instead of 4 kB */
    static uint8_t *ogc_raw[2]; ogc_raw[0] = ogc_raw[1] = 0; pl_ogc[0] = pl_ogc[1] = 0; pl_ogc_i = 0; pl_ogc_show = 0;   /* 5.8K compact buffers */
    /* 1x3 / native session: sources of 7.25 MB first (as the 1x1 sessions) - a 14-bit 5.7K 2.46 frame of a detailed scene is 5.2-5.3 MB [measured: part 36:
     * "first frame does not fit (max 4 980 736)" => gallery]; when they do not fit (memory, FIRE pools) everything is freed once and allocated again with 4.75
     * MB (the size used before). The PAMET line shows the size in use. */
    int sb_big = og ? 0 : (x5 || pl_af_ses) ? 1 : 2;   /* VS1: fallback steps left (11 MiB -> 7.25 MB [-> 4.75 MB in 1x3 / native]) */
    if (sb_big) pl_sbsz = PL_SBSZ_BIG;
mem_again:
    /* the big slot from SRM FIRST (the decoder can write to SRM, measured), then the sources from shoot */
    if (og) { uint8_t *p = srm_malloc(RB + ral + 1u); if (p) raw_bufs[nb++] = p; }
    hraw = malloc(8192u + 64u);
    if (!og) for (int b = 0; b < PL_NSB; b++) sbraw[b] = b >= (int)pl_nsb ? 0 : malloc(PL_SBSZ + 0x1000u);
    else
        for (;;) { /* VS2: sources first (the largest blocks), then the compact buffers (RD displays them); all or nothing, then once more with 23 MiB (larger
                      frames are skipped) */
            for (int b = 0; b < PL_NSB; b++) sbraw[b] = b >= (int)pl_nsb ? 0 : tmp_malloc(PL_SBSZ + 0x1000u);
            for (int c = 0; c < 2; c++) ogc_raw[c] = malloc(pl_ogc_rows * D_PITCH + 64u);
            if ((sbraw[0] && sbraw[1] && ogc_raw[0] && ogc_raw[1]) || pl_sbsz <= PL_SBSZ_OG) break;
            for (int b = 0; b < PL_NSB; b++)
                if (sbraw[b]) {
                    free(sbraw[b]);
                    sbraw[b] = 0;
                }
            for (int c = 0; c < 2; c++)
                if (ogc_raw[c]) {
                    free(ogc_raw[c]);
                    ogc_raw[c] = 0;
                }
            pl_sbsz = PL_SBSZ_OG;
        }
    /* uncached alias => direct reads from the card */
    gt_raw = malloc(GT_QW * GT_QH * 8u + 64u); sync_caches(); gt_buf = gt_raw ? (uint16_t *)((((uint32_t)gt_raw + 31u) & ~31u) | 0x40000000u) : 0;
    csrc_raw = sbraw[0]; csrc_raw2 = sbraw[1];
    if (og) for (int c = 0; c < 2; c++) { if (ogc_raw[c]) pl_ogc[c] = (uint8_t *)((((uint32_t)ogc_raw[c] + 63u) & ~63u) | 0x40000000u); }
    else while (nb < NBW) { uint8_t *p = malloc(RB + 0x1000u); if (!p) break; raw_bufs[nb++] = p; }
    SP(64, (unsigned)hraw, (unsigned)sbraw[0], (unsigned)sbraw[1], (unsigned)sbraw[2], (int)PL_SBSZ, (int)nb, (int)RB,
       (int)((pl_nsb * (PL_SBSZ + 0x1000u) + nb * (RB + ral + 1u)) >> 10));
    SP(65, nb > 0 ? (unsigned)raw_bufs[0] : 0, nb > 1 ? (unsigned)raw_bufs[1] : 0, nb > 2 ? (unsigned)raw_bufs[2] : 0);
    SP(66, mlh,
       pv_off ? "OK" : "NONE", gt_buf ? "OK" : "NONE");
    /* check overlap with memory FIRE uses without allocation (pools A/B 0x0B600000..0x0CE00000, 0x10700000..0x11F00000); native has no FIRE */
    if (lg->fire_pools) {
        int bad = 0;
        for (uint32_t k = 0; k < PL_NSB + nb; k++) {   /* allocated ones only (raw_bufs is static) */
            uint32_t a0 = ((uint32_t)(k < PL_NSB ? (void *)sbraw[k] : (void *)raw_bufs[k - PL_NSB])) & ~0x40000000u,
                     sz = k < PL_NSB ? PL_SBSZ + 0x1000u : RB + 0x1000u;
            if (!a0) continue;
            if ((a0 < 0x0CE00000u && a0 + sz > 0x0B600000u) || (a0 < 0x11F00000u && a0 + sz > 0x10700000u)) { bad++; SP(67, (int)k, (unsigned)a0); }
        }
        if (bad && sb_big) goto mem_small;
        if (bad) { PL_MSG("Memory conflict - playback cancelled"); goto out; }
    }
    if (!hraw || !sbraw[0] || !sbraw[1] || (pl_nsb > 2u && !sbraw[2]) || nb < NBW || (og && (!pl_ogc[0] || !pl_ogc[1])) || !gt_buf || !pv_off) {
        if (sb_big) goto mem_small;
        PL_MSG("Not enough memory - restart camera"); goto out; }
    if (0) {
mem_small:   /* the sources did not fit: free everything of this attempt (never og) and allocate again one size smaller (VS1) */
        for (uint32_t k = 0; k < nb; k++) { free(raw_bufs[k]); raw_bufs[k] = 0; }
        nb = 0;
        for (int b = 0; b < PL_NSB; b++) if (sbraw[b]) { free(sbraw[b]); sbraw[b] = 0; }
        if (hraw) { free(hraw); hraw = 0; }
        if (gt_raw) { free(gt_raw); gt_raw = 0; } gt_buf = 0;
        pl_sbsz = pl_sbsz == PL_SBSZ_BIG ? PL_SBSZ_X5 : PL_SBSZ_13; sb_big--;
        goto mem_again;
    }
    PL_TW("mem");   /* timing mark (summary and PLWAIT log) */
    if (PL_FOTO()) goto out;
    sync_caches();
    pl_hbuf = (uint8_t *)((((uint32_t)hraw + 63u) & ~63u) | 0x40000000u);
    /* 5.8K session: only 2 sources (readers use < pl_nsb) */
    for (int b = 0; b < PL_NSB; b++) { pl_sb[b] = sbraw[b] ? (uint8_t *)((((uint32_t)sbraw[b] + 0xFFFu) & ~0xFFFu) | 0x40000000u) : 0; pl_bst[b] = 0; }
    pr_sb[0] = pl_sb[0]; gal_stg = pl_sb[1]; gal_blk = pl_sb[2]; gal_blk_ok = 0;   /* in the gallery the readers stand still => sources 1/2 are free */
    for (uint32_t k = 0; k < nb; k++) { pr_ring[k] = (uint8_t *)((((uint32_t)raw_bufs[k] + ral) & ~ral) | 0x40000000u); memset(pr_ring[k], 0, RB); }
    pl_ring_sz = RB; pl_blk_doff = 0xFFFFFFFFu; pl_blk_wh = 0; pl_blk_n = 0;   /* the ring is new (zeroed) => rectangle not blackened yet */
    pl_rb_rows = (x5 || og) ? 0u : RB / D_PITCH;   /* checked in pl_load (a 5.7K 1.53 clip never into a smaller slot); 5.8K checks pl_ring_sz */
    if (og)
        SP(68, (unsigned)raw_bufs[0], (int)RB, (unsigned)ogc_raw[0], (unsigned)ogc_raw[1], (int)(pl_ogc_rows * D_PITCH), (unsigned)sbraw[0], (unsigned)sbraw[1],
            (int)PL_SBSZ, (int)((RB + 64u + 2u * (pl_ogc_rows * D_PITCH + 64u) + 2u * (PL_SBSZ + 0x1000u)) >> 10));
    for (int q = 0; q < 2; q++) {
        rd_n[q] = rd_ms_sum[q] = rd_ms_max[q] = rd_bad[q] = rd_reopen[q] = 0;
        for (int m = 0; m < 4; m++) {
            rd_okm[q][m] = rd_badm[q][m] = 0;
            rd_lastr[q][m] = 0;
        }
    }
    PL_TA("memset");   /* timing mark */
    SP(69, lg->name, lg->border, lg->resample, lg->fire_pools, lg->calib, lg->thm_on_play, lg->gal_any, (unsigned)lg->r6804);
    if (lg->enter && !lg->enter()) goto out;   /* mode geometry (native: IN-A shadow + mapping + pyramid register sets) */
    PL_TA("mode");   /* timing mark */
    uint32_t fsz0 = 0; int pl_badclip = -1, nowarm = 0;
    if (x5 && pl_gal_start) { pl_gal_start = 0; SP(70); }
    if (!pl_gal_start) {
        const int c0 = pl_menu_sel;
        /* the selected one fails => first playable one in this mode; only the reason of the selected clip is shown, not of those skipped on the way */
        if (!pl_load(c0)) {
            char why[64]; const uint32_t wt = pl_msg_t; memcpy(why, pl_msg, sizeof(why));
            pl_msg_mute = 1; int c = -1; for (int i = 0; i < ser_nmlv && c < 0; i++) if (i != c0 && pl_load(i)) c = i;
            pl_msg_mute = 0; memcpy(pl_msg, why, sizeof(why)); if (wt) pl_msg_t = (uint32_t)get_ms_clock() | 1u;
            if (c < 0) { if (!wt) PL_MSG("%s", ser_nmlv ? "No playable clip" : PE1_TEXT); goto out; }
        }
        snprintf(pl_ph, sizeof(pl_ph), "first frame...");
        int big = pv_sz[0] > PL_SBSZ, rr = big ? 0 : pl_read(pv_fi[0], pv_off[0], pr_sb[0], pv_sz[0]);
        /* 1x1 and 5.8K: no gallery (a 5.8K session has 2 sources and 1 slot: the gallery black tile pl_sb[2] and slots 1/2 are 0 => it wrote to address 0,
         * ERR80 [measured]) */
        if ((big || rr != 1) && (x5 || pl_og_ses)) {
            SP(71, pr_m ? pr_m->path : "-", (int)pv_sz[0], (int)PL_SBSZ, rr);
            PL_MSG("Cannot read first frame");
            goto out;
        }
        if (big || rr != 1) {   /* broken clip => open the gallery (cursor on it, can be deleted) instead of quitting the player */
            pl_badclip = pl_cur_clip;
            SP(72, pr_m ? pr_m->path : "-", (int)pv_sz[0], (int)PL_SBSZ, rr);
            pl_menu_sel = pl_cur_clip; pl_gal_start = 1;
        } else fsz0 = pv_sz[0];
    }
    if (pl_gal_start) {   /* start into the gallery: no scan, only the 1st frame of the first playable clip (cold decode); unreadable => next */
        int c = -1, nh = 0, lh = -1;   /* readable headers, last readable one */
        for (int i = 0; i < ser_nmlv && c < 0; i++) {
            ser_mlv_t *m = &ser_mlv[i];
            if (i == pl_badclip || !pl_head(m)) continue;
            nh++; lh = i;
            if (!(lg->gal_any ? gal_fit(m) : pl_fmt_ok(m)) || !pl_inf.v0sz || pl_inf.v0sz > PL_SBSZ) continue;   /* native: any clip (only a decoder warm-up) */
            FILE *f = FIO_OpenFile(m->path, O_RDONLY | O_SYNC); int ok = 0;
            if (f) {
                ok =
                    FIO_SeekSkipFile(f, (int64_t)pl_inf.v0off, SEEK_SET) == (int64_t)pl_inf.v0off && FIO_ReadFile(f, pr_sb[0], pl_inf.v0sz) == (int)pl_inf.v0sz;
                FIO_CloseFile(f);
            }
            if (ok) c = i; else SP(73, m->path);
        }
        /* 1x3 (warm-up = pr_xoff calibration) and no readable header: unchanged behaviour */
        if (c < 0 && (lg->calib || !nh)) { PL_MSG("%s", ser_nmlv ? "No clip with readable first frame" : PE1_TEXT); goto out; }
        if (c < 0) {   /* no warm-up clip (e.g. a single 1x1 3.3K clip; gal_fit only accepts widths <= 1928 px): in native (calib 0) the 1st frame
                        * is only a decoder test and the first gallery draw overwrites it with the canvas in slot 1; 1x1 thumbnails
                        * are made by gal_make11 itself => start without warm-up. */
            const int s1 = (pl_menu_sel >= 0 && pl_menu_sel < ser_nmlv) ? pl_menu_sel : 0;
            pr_m = &ser_mlv[s1]; pl_W = pr_m->xr; pl_H = pr_m->yr; pv_n = 0; nowarm = 1; gg1_n++;
            /* neutral values; pl_load sets them before a clip is decoded */
            pl_noff = 61u * D_PITCH + pr_xoff; pl_13base = (int32_t)(61u * D_PITCH); pl_dec_n = 780u;
            SP(74,
               ser_nmlv, nh, (int)PL_SBSZ, pl_base(ser_mlv[lh].path), (int)ser_mlv[lh].xr, (int)ser_mlv[lh].yr, (int)pl_inf.v0sz, (int)gg1_n);
        } else {
            ser_mlv_t *m = &ser_mlv[c]; pr_m = m; pl_W = m->xr; pl_H = m->yr; pv_n = 0;
            pl_noff = pl_nat_fit(m) ? (pl_inf.cy + 1u) * D_PITCH + pl_inf.cx / 8u * 14u : 61u * D_PITCH + pr_xoff;   /* pl_load is not called in the gallery */
            pl_13base = (int32_t)((pl_inf.cy + 1u) * D_PITCH + pl_inf.cx / 8u * 14u) - 266; pl_dec_n = m->yr / 3u;
            fsz0 = pl_inf.v0sz;
            SP(75, ser_nmlv, m->path, (int)fsz0);
        }
    }
    PL_TW("clip loaded");
    if (PL_FOTO()) goto out;
    /* sides outside a smaller clip are black, not old frames; black = 2047, not 0 (with 0 the develop stretches the edge pixel); every rectangle
     * (pl_ring_black) */
    if (!x5) pl_ring_black();
    uint32_t W = pl_W, H = pl_H, tus;
    if (!pl_warm && !nowarm) {   /* first try live decode directly (the 7.7 s calibration only if live decode fails); no warm-up => no decode */
        int r0 = lf->dec_live(pr_sb[0], fsz0, pr_ring[0] + PL_DOFF(), W, H, pl_pitch, &tus);   /* slot pitch */
        SP(76, r0, (int)tus, r0 == 1 ? "no calib" : "CALIBRATE");
        if (r0 == 1) pl_warm = 1;
        else if (!lg->calib) { PL_MSG(PL_FAIL_TEXT); goto out; }   /* calibration (paused LV + 1x3 placement) only in 1x3 */
    }
    if (!pl_warm && !nowarm) {   /* reference decode in paused LV (pitch 3360) + check of the direct write at the position */
        snprintf(pl_ph, sizeof(pl_ph), "decoder calibration...");
        PauseLiveView(); msleep(500);
        uint32_t mask = 0;
        int dr0 = lf->dec_paused(pr_sb[0], fsz0, pr_ring[2], W, H, &tus, &mask);
        ResumeLiveView();
        { uint32_t t = (uint32_t)get_ms_clock(); while ((!lv || LV_PAUSED) && (uint32_t)get_ms_clock() - t < 8000u) msleep(100); }
        msleep(1500);
        {
            int b = lf->lv_reinit(), h = lf->lv_check();
            (void)b;
            if (!h) {
                lf->lv_reinit();
                if (!lf->lv_check()) {
                    PL_MSG("LiveView did not recover");
                    goto out;
                }
            }
        }
        SP(77, dr0, (unsigned)mask);
        const uint32_t cxb = pl_inf.cx / 8u * 14u, prow = W / 8u * 14u, r0w = pl_inf.cy + 1u;   /* clip dimensions (not a fixed 1920x2340) */
        const uint32_t xo[2] = { cxb, cxb + 14u }; int placed = -1;
        for (int q = 0; q < 2 && placed < 0; q++) {
            uint8_t *rb = pr_ring[q]; memset(rb, 0, RB);
            int r = lf->dec_live(pr_sb[0], fsz0, rb + r0w * D_PITCH + xo[q], W, H, D_PITCH, &tus);
            uint32_t bad = 0;
            for (uint32_t row = 0; row < H; row++) {
                volatile uint32_t *a32 = (volatile uint32_t *)(pr_ring[2] + row * prow); volatile uint8_t *pb = rb + (r0w + row) * D_PITCH + xo[q];
                for (uint32_t kk = 0; kk < prow / 4u; kk += 7u) {
                    uint32_t w = a32[kk];
                    uint8_t *wb = (uint8_t *)&w;
                    if (pb[4 * kk] != wb[0] || pb[4 * kk + 1] != wb[1] || pb[4 * kk + 2] != wb[2] || pb[4 * kk + 3] != wb[3]) {
                        bad++;
                        break;
                    }
                }
            }
            SP(78, (int)xo[q], r, (int)tus, (int)bad, (int)H);
            if (r == 1 && bad == 0u) placed = q;
        }
        if (placed < 0) { PL_MSG(PL_FAIL_TEXT); goto out; }
        pr_xoff = xo[placed] - cxb + 266u; pl_warm = 1;   /* pr_xoff relative to the clip @152 */
        if (placed != 0) { memset(pr_ring[0], 0, RB); lf->dec_live(pr_sb[0], fsz0, pr_ring[0] + PL_DOFF(), W, H, D_PITCH, &tus); }
        memset(pr_ring[2], 0, RB);
        /* the calibration zeroed the slots after the session's black fill (0 < black = grey / pink outside the clip) */
        pl_blk_doff = 0xFFFFFFFFu; pl_ring_black();
    } else if (!nowarm) {
        int r = lf->dec_live(pr_sb[0], fsz0, pr_ring[0] + PL_DOFF(), W, H, pl_pitch, &tus);
        SP(79, r, (int)tus);
        if (r != 1) { PL_MSG(PL_FAIL_TEXT); goto out; }
    }
    if (!pl_gal_start && lg->thm_on_play && pr_m && gt_buf && !gal_thm_exists(pr_m)) { gal_thumb_save_from(pr_ring[0], pr_ring[2], pr_m, 1); gal_play_n++; }
    {   uint32_t kk = pl_kelvin(); const int same = (uint32_t)lens_info.wb_mode == 9u && (uint32_t)lens_info.kelvin == kk;
        if (!same) { lens_set_kelvin((int)kk); wb_set = 1; } else wb_set = 2;   /* 2 = WB checked, unchanged */
        SP(80, (int)pl_inf.wbmode, (int)pl_inf.kelvin, same ? "already set (FX291: no change, no 300 ms)" : "set", (int)kk, (int)om, (int)ok);
        if (!same) msleep(300); }
    /* summary up to here (readers not running yet) - a hang later in the session still leaves P*SUM */
    PL_TW("pre-stream"); if (!pl_shut && lf && lf->fio_ok()) ser_flush();
    /* stream */
    pr_stop = 0; pr_ok = pr_bad = pr_dsum = pr_dmax = pr_tsum = pr_tmax = pr_last_err = pr_loops = 0; for (int k = 0; k < 4; k++) pr_dh[k] = 0;
    vs_okb = vs_okmax = vs_badb = vs_bads = vs_lsz = 0; for (int q = 0; q < 4; q++) vs_c[q] = 0;
    pl_tp(LVPLAY_TP_SESS, 0);   /* lvtest sampler: session start (PB1 / PB2 / PB7) */
    rd_wait = dc_wait = 0; pl_skip = 0; pl_gen++; pl_play_ms = pl_play_shown = pl_play_gap = 0;
    if (pl_og_ses) pl_og_pack(pr_ring[0]);   /* 5.8K: 1st frame (decoded above) => compact buffer; RD never reads the decoder slot */
    ser_show = pl_og_ses ? pl_ogc_show : ((uint32_t)pr_ring[0] & ~0x40000000u) + pl_show_off(); ser_show_last = 0; ser_show_new = 0; ser_shown_n = 0;
    pl_cur_k = 0;
    pl_cur_fr = pv_fr[0];
    pl_pause = 0;
    pl_need1 = 0;
    pl_want_k = 0;
    pl_late = 0;
    pl_hold = 0;
    rd_pos[0] = rd_pos[1] = -1;
    rd_avg[0] = 50u;
    rd_avg[1] = 100u;
    pl_toobig = 0;
    pl_early = 0;
    pl_ahead[0] = pl_ahead[1] = 0;
    for (int b = 0; b < PL_NSB; b++) pl_bst[b] = 0;
    pl_fr_base = pv_fr[0]; pl_t_base = (uint32_t)get_ms_clock();
    pl_mode = 0; if (pl_gal_start) pl_gal_enter(pl_menu_sel);
    /* message only once in the gallery (it would expire during start) */
    if (pl_badclip >= 0 && pl_badclip < ser_nmlv) PL_MSG("%s: cannot read first frame", pl_base(ser_mlv[pl_badclip].path));
    pl_clk_wait = 1;
    {
        /* keep the patches until uncovered */
        /* the pl_loading task held a task slot (task_create failed => frozen 1st frame, dead gallery) => hand the screen to pl_draw and end that task BEFORE
         * the player tasks are created */
        if (xs_on) { pl_xs_style = 1; xs_keep = 1; xs_stop(0); }
        PL_TA("xs stop");   /* timing mark: "before stream" -> "stream start" took 310-390 ms in some sessions (measured) */
        SP(81, 0, 0, 0, (int)xs_tfail, (int)ov1_n);
        if (pl_log) { int a, m; tasks_count(&a, &m); SP(82, a, (int)task_max, m, (int)pl_tfail, &lvfix_x5cp_tfail ? (int)lvfix_x5cp_tfail : -1); }
        void *ta = task_create("pl_rdA", 0x1e, 0x2000, pl_reader_task, (void *)0);
        void *tb = task_create("pl_rdB", 0x1e, 0x2000, pl_reader_task, (void *)1);
        SP(83, (unsigned)ta, (unsigned)tb, (int)xs_run);
        const int rd_ok = (uint32_t)ta >= 0x10000u && (uint32_t)tb >= 0x10000u;
        /* rather quit than show a frozen picture */
        if (!rd_ok) { pl_tasks_dump(); PL_MSG("Cannot start player tasks (%x) - restart camera", (unsigned)((uint32_t)ta < 0x10000u ? ta : tb)); pl_quit = 1; }
        for (int k = 0; k < 7; k++) lvplay_rly[k] = 0;   /* RLY1: per stream */
        pl_ph[0] = 0;
        PL_T("stream on");
        if (&lvfix_pz7 && pl_log)
            for (int i = 0; i < 8; i++) lvfix_pz7[i] = 0; /* PB7/PZ7 counters per session */
        pl_gui(1);
        pl_revealed = 0;
        pl_push_stop = 0;
        pl_streaming = 1; /* black overlay until the stream runs */
        pl_t_start = (uint32_t)get_ms_clock();
        pl_key_t = pl_t_start;
        /* without the readers no stream (nothing to show); HW path with source ser_show; the decoder fills the ring; 1x1 = attach to the running a1 */
        if (rd_ok && !PL_FOTO() && (x5 ? lf->x5_attach(1) : lf->stream_begin("PLAYER", 200000u))) {
            ph1_start();
            pl_dec_loop();
            PL_TW("stream done");   /* timing mark (summary and PLWAIT log) */
            if (pl_pwr_ev) return;   /* power switch during playback => NO cleanup: pl_fast_stop already turned off the HW routing; stream_end
                                      * (ser_var_end: bounce up to 20 x 250 ms + polling), pl_gui(0), EngDrvOutLV, x5_attach would run after power-off */
            au_session_end();   /* before stream_end (LV restart) */
            pl_push_end();
            /* no LV restart; GUI first => START/STOP works in photo mode at once */
            if (PL_FOTO()) { if (x5) lf->x5_attach(0); else lf->stream_end(); pl_gui_release();
            } else if (x5) {
                lf->x5_attach(0);
                msleep(100);
                pl_gui_release();
            } /* 100 ms: RD of the last frame from the slot completes before free */ /* a1 source back to the live RAW (no LV reinit); GUI as in cl->release */
            else {
                if (&lvfix_nobnc && pl_nobnc_ok()) lvfix_nobnc = 1;
                lf->stream_end();
            }
            PL_TA("stream_end");   /* timing mark */
        } else { if (x5 && rd_ok && !PL_FOTO()) PL_MSG("1x1 preview stopped - try again"); au_session_end(); pl_push_end(); }
        uint32_t dt = (uint32_t)get_ms_clock() - pl_t_start; if (!dt) dt = 1;
        pl_streaming = 0; pl_keys_free = 1;
        pr_stop = 1; { uint32_t t = (uint32_t)get_ms_clock(); while ((pr_run || rd_runn) && (uint32_t)get_ms_clock() - t < 3000u) msleep(20); }
        PL_TA("tasks idle");   /* timing mark */
        uint32_t n = pr_ok + pr_bad; if (!n) n = 1;
        SP(84, (int)(dt / 1000u), (int)pr_ok, (int)(pr_ok * 1000u / dt), (int)((pr_ok * 10000u / dt) % 10u), (int)pr_bad, (int)pr_last_err, (int)(pr_dsum / n),
            (int)pr_dmax, (int)pl_skip, (int)pl_late, (int)pr_loops, (int)ser_shown_n, (int)ser_show_new);
        SP(85, (int)(pr_tsum / n), (int)pr_tmax, (int)(pr_dsum / n / 1000u), (int)pl_sbsz, (int)vs_okb, (int)vs_okmax, (int)vs_badb, (int)vs_bads,
           (int)vs_c[0], (int)vs_c[1], (int)vs_c[2], (int)vs_c[3], (int)vs_lsz);
        SP(132, (int)pr_dh[0], (int)pr_dh[1], (int)pr_dh[2], (int)pr_dh[3], (int)pr_dmax, ph1_act);
        pb2_dump("session end");
        for (int q = 0; q < 2; q++) {
            SP(87, q ? "B (SD .M00)" : "A (CF)", (int)rd_n[q], (int)rd_bad[q], rd_n[q] ? (int)(rd_ms_sum[q] / rd_n[q]) : 0, (int)rd_ms_max[q], (int)rd_mode[q],
                rd_dead[q] ? " DEAD" : "", (int)rd_reopen[q], (int)rd_okm[q][0], (int)rd_okm[q][1], (int)rd_okm[q][2], (int)rd_okm[q][3], (int)rd_badm[q][0],
                (int)rd_badm[q][1], (int)rd_badm[q][2], (int)rd_badm[q][3], rd_lastr[q][0], rd_lastr[q][1], rd_lastr[q][2], rd_lastr[q][3]);
        }
        {   extern volatile int __attribute__((weak)) crop_push_seen, crop_push_sub;   /* crop_rec engio C0F42744 counters */
            if (pl_push)
                SP(88, (int)pl_push, (int)pl_push_n, (int)pl_push_re, &crop_push_seen ? crop_push_seen : -1, &crop_push_sub ? crop_push_sub : -1,
                    (int)pl_push_spn, (int)pl_push_spfix, (unsigned)shamem_read(0xC0F42744u));
        }
        {   uint32_t pm = pl_play_ms ? pl_play_ms : 1u, f100 = pl_fps100();
            SP(89, (int)pm, (int)pl_play_shown, (int)(pl_play_shown * 1000u / pm), (int)((pl_play_shown * 10000u / pm) % 10u), (int)(f100 / 100u),
                (int)(f100 % 100u), (int)((uint64_t)pl_play_shown * 10000000u / ((uint64_t)pm * (f100 ? f100 : 1u))), (int)pl_play_gap, (int)pl_toobig,
                (int)pl_early, (int)pl_ahead[0], (int)pl_ahead[1]);
 }
 SP(91, (int)gal_gen_n, (int)gal_play_n, (int)gal_cache_n, (int)gal_ms, (int)gal_t_clear, (int)gal_t_load, (int)gal_t_blit, (int)gal_t_gen, (int)gal_dma_n,
     (int)gal11_n, (int)gal11_slot, (int)gal11_tmp, (int)gal11_nomem, (int)gal11_fail, 1, 0, 3, 2, 4, 3, (int)GT_W, (int)GT_H, (int)GT3_W, (int)GT3_H, 0, 0, 0);
 SP(92, (int)gg1_n);
 SP(93, 1, pl_nat ? "nat 3x3" : "1x3 / 1x1", gal_cols(), gal_per() / gal_cols(), (int)pl_gal_grid, 0, (int)gal_cwp(), gn_src ? "ML" : "meas. GL4",
     (unsigned)pu_hb_get());
 SP(94, 0, pl_gui_grab ? "yes" : "no", 0, 0);
 SP(95);
 SP(97, (int)pl_nkeys, (int)pl_kl_n);
 SP(133, lvplay_gui_tsk ? 1 : 0, (int)pl_gui_max, (int)pl_gui_n, (int)pl_gap_n, (int)pl_gap_ms);
 SP(98);
 SP(100, (int)pl_nrawk, 0, pl_mute);
 sd_regs_sp("end");
 SP(101, (int)sd_clr);
 if (pl_nat) lf->nat_report(); /* register set log (STOP = c13 => Shrek set; DEV = develop L0 message => which set, substitution) */
 if (!pl_shut) ser_flush(); /* right away; not during power-off */
 PL_TA("flush"); /* timing mark */
 SP(102, (int)rd_wait, (int)dc_wait, rd_wait > dc_wait ? "DEC" : "READ", (pr_run || rd_runn) ? "NO" : "yes");
    }
    ph1_end();
    ser_show = 0;
out:
    if (pl_shut) { pl_streaming = 0; return; }
    PL_TA("sd back");   /* timing mark */
    /* restore only on a real difference (also after a clip change in the session) */
    {   const int diff = (uint32_t)lens_info.wb_mode != om || (uint32_t)lens_info.kelvin != ok;
        /* photo mode: memory first (up to 1.5 s), a picture may be taken right away */
        if (wb_set && diff) { if (PL_FOTO()) wb_late = 1; else ser_wb_restore(om, ok); }
        else if (wb_set) { SP(103, (int)om, (int)ok); } }
    PL_TA("wb back");   /* timing mark */
    pl_streaming = 0;
    if (!pr_run && !rd_runn) {
        for (uint32_t k = 0; k < nb; k++) free(raw_bufs[k]);
        for (int c = 0; c < 2; c++) { if (ogc_raw[c]) free(ogc_raw[c]); ogc_raw[c] = 0; pl_ogc[c] = 0; }
        for (int b = 0; b < PL_NSB; b++) if (sbraw[b]) { free(sbraw[b]); sbraw[b] = 0; }
        if (hraw) free(hraw); (void)csrc_raw; (void)csrc_raw2;
        if (gt_raw) { free(gt_raw); gt_raw = 0; } gt_buf = 0;
        pl_hbuf = 0;
    } else SP(104);
    if (wb_late) ser_wb_restore(om, ok);
}
/* Powering the camera off during playback froze it (battery pull needed). On PROP_TERMINATE_SHUT_REQ ML saves the config
 * (with RAW video already OFF) and calls module deinit => drop the HW routing here at once (ser_emergency) and skip the rest
 * of the cleanup (no LV reinit, FIO, GUI). RAW video / WB are restored from ML/DATA/PLREST.TXT at the next start. */
static volatile uint32_t pl_pwr_ev = 0, pl_pwr_t = 0;
/* Playing a 12-bit clip flickered irregularly (RAW constant, LCD luma alternating 6 <-> 21-23): Canon rewrites C0F42744 every
 * frame in the engio list and pl_push_tick (rl_task, 10x/s) only catches up => alternation. A register the HW reads live must
 * be written synchronously in the engio hook => crop_rec engio_write_hook replaces the value in the list with this one
 * (0 = none). The tick stays only for the first write / fallback (counter pl_push_re shows whether Canon still writes it
 * outside the list). */
static int pl_push_want(void)
{
    const uint32_t w = (pl_streaming && pl_mode == 0 && lv && !RECORDING && !pl_push_stop && !pl_pwr_ev) ? pl_push : 0u; /* 0 after the power switch */
    return (int)(w | (w << 8) | (w << 16) | (w << 24));
}
int lvplay_iso_push(void) { return pl_push_want(); }   /* read by crop_rec engio_write_hook */
/* In 3x3 playback the flicker remained: the crop_rec engio hook is not installed there (no preset), C0F42744 was seen 0 times
 * in 3x3 and the tick restored it 81 times (measured). So write it in CBR_VSYNC_SETPARAM = evfSetParamInterrupt (5D3
 * CONFIG_EVF_STATE_SYNC, hdr_step) - the same synchronous point where ML itself sets digital ISO (digic_iso_step,
 * lv-img-engio.c). Only EngDrvOutLV, nothing else (interrupt context). */
static unsigned int pl_push_setparam(unsigned int ctx)
{
    (void)ctx;
    const uint32_t w = (uint32_t)pl_push_want();
    if (w) { if ((uint32_t)shamem_read(0xC0F42744u) != w) pl_push_spfix++; EngDrvOutLV(0xC0F42744u, w); pl_push_spn++; }
    return 0;
}
/* Power switch: Canon stops LV (lv=0 at 25988 ms) BEFORE ML calls module deinit (at 26103 ms, already with sensor cleaning)
 * => deinit is too late, LV would stop with our routing active and the cleaning cycle loops. The power switch reaches ML as
 * GUI event 95/91/89 (START_AS_CHECK, OPEN_SLOT_COVER, LOCK_OFF), which ML does not pass to modules (powersave branch)
 * => hook ML handle_common_events_startup (0x861D0, 5D3_123.sym; called first for EVERY event) => finish the frame and give
 * the routing back to Canon while LV still runs. */
/* The hook lives in lvfix (fx_pwr_hook) - ML allows only one hook per address; lvplay gets the event through client.power. */
static void pl_fast_stop(void)   /* turn off ALL our redirections IMMEDIATELY (no waiting, no EDMAC abort, no FIO).
                                  * Only finishing the frame (e3_left=1) left the engio substitution + 200 us HP timer (AbortEDmac ch4) running
                                  * while Canon stopped LV => camera "off" but hung (could not be turned on again without a battery pull). */
{
    pl_shut = 1; pl_quit = 1; pr_stop = 1;
    au_run = 0;   /* the callback queues nothing more => the DAC runs out by itself (<= 0.4 s), no waiting */
    lf->hw_fast_stop();   /* HW routing + HP timers + e2_finish (lvfix), no waiting / FIO */
}
static void pl_power(int p)   /* the power-switch hook is owned by lvfix (fx_pwr_hook), which calls this */
{
    pl_pwr_ev = (uint32_t)p; pl_pwr_t = (uint32_t)get_ms_clock();
    /* Do NOT touch the SD driver after the power switch: calling pl_sd_fix() here (dev+0x50=0, 0x4C=1 = Canon must
     * RECONFIGURE the SD) hit exactly the moment Canon starts closing the cards. */
    if (pl_on && !pl_shut) pl_fast_stop();
}
static void pl_shutdown_now(void)   /* not a hard stop in mid-frame (ser_emergency alone still froze), but end at a frame boundary as normal */
{
    if (pl_pwr_t && pl_shut) return;   /* already stopped by the power switch => no waiting, no ser_emergency */
    pl_shut = 1;
    if (!pl_on) return;
    /* like ML: do NOT change the GUI mode during sensor cleaning (ML close_canon_menu: if (sensor_cleaning) return); otherwise set 0 */
    if (pl_gui_grab) { if (!sensor_cleaning) { SetGUIRequestMode(0); canon_gui_enable_front_buffer(0); } pl_gui_grab = 0; }
    pl_quit = 1; pr_stop = 1;
    if (!pl_streaming) return;
    lf->hw_finish_soon();   /* last frame => e2_finish gives the routing back to Canon */
    uint32_t t = (uint32_t)get_ms_clock(), arm, st, left, br;
    for (;;) { hw_st(&arm, &st, &left, &br); if (!(left || arm) || (uint32_t)get_ms_clock() - t >= 300u) break; msleep(5); }
    if (left || arm) lf->hw_emergency();
}
static int pl_rs[3] = { 0, -1, 0 };   /* RAW video, WB mode, Kelvin written last */
static int pl_rest_pend = 0;           /* PLREST.TXT not written (1) / not deleted (2): the card gate was closed (6 s after the record key) => pl_rest_retry */
static void pl_rest_write(int was_raw, int om, int ok)
{
    pl_rs[0] = was_raw; pl_rs[1] = om; pl_rs[2] = ok;
    pl_rest_pend = lf && !lf->fio_ok() ? 1 : 0;
    if (pl_rest_pend) return;
    FIO_CreateDirectory("ML/DATA"); FILE *f = FIO_CreateFile("ML/DATA/PLREST.TXT"); if (!f) return;
    char b[48]; int n = snprintf(b, sizeof(b), "%d %d %d %d\n", was_raw, om, ok, pl_cs_prev); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void pl_rest_del(void)   /* RAW video / WB are back; the Canon size may still wait for its return */
{
    if (pl_cs_prev) { pl_rest_write(0, -1, 0); return; }
    pl_rest_pend = lf && !lf->fio_ok() ? 2 : 0;
    if (!pl_rest_pend) FIO_RemoveFile("ML/DATA/PLREST.TXT");
}
static void pl_rest_retry(void)   /* rl_task: as soon as the card gate opens (never after the power switch: fio_ok) */
{
    if (!pl_rest_pend || !lf || !lf->fio_ok()) return;
    if (pl_rest_pend == 1) pl_rest_write(pl_rs[0], pl_rs[1], pl_rs[2]); else pl_rest_del();
}
static void pl_rest_boot(void)   /* rl_task: once after start in LV - restore RAW video / WB / Canon size after a power-off during playback */
{
    static int done = 0; if (done || !lv || gui_menu_shown() || pl_on) return;
    done = 1;
    uint32_t sz; if (FIO_GetFileSize("ML/DATA/PLREST.TXT", &sz) != 0) return;
    char b[48]; memset(b, 0, sizeof(b)); read_file("ML/DATA/PLREST.TXT", b, sizeof(b) - 1);
    int v[4] = { 0, -1, 0, 0 }; const char *p = b;
    for (int i = 0; i < 4 && *p; i++) { v[i] = atoi(p); while (*p && *p != ' ') p++; while (*p == ' ') p++; }
    if (v[3] > 1 && v[3] < 32) pl_cs_prev = v[3];
    pl_rest_del();
    if (v[0]) menu_set_value_from_script("Movie", "RAW video", 1);
    if (v[1] >= 0 && v[2] > 0 && ((uint32_t)v[1] != lens_info.wb_mode || (v[1] == 9 && (uint32_t)v[2] != lens_info.kelvin)))
        ser_wb_restore((uint32_t)v[1], (uint32_t)v[2]);
}
/* rl_task: the Canon size was not set back with the mode => once movie LV has run for 2 s, the normal return under its cover */
static void pl_cs_late(uint32_t now)
{
    static uint32_t t = 0;
    if (!pl_cs_prev || pl_on || pl_req || pl_xm_active || pl_xm_restore || pl_xm_state || xs_on || !lv || LV_PAUSED || RECORDING || gui_menu_shown() ||
        !is_movie_mode() || (&lvfix_bs_over && !lvfix_bs_over())) {
        t = 0;
        return;
    }
    if (!t) t = now | 1u;
    if ((int32_t)(now - t) < 2000) return;
    t = 0;
    /* the user has set another size or a choice for this one meanwhile */
    if (video_mode_resolution != 0 || video_mode_fps != 24 || (&crop_canon_size_back && !crop_canon_size_back(pl_cs_prev))) {
        pl_cs_prev = 0;
        pl_rest_del();
        return;
    }
    pl_wlog("CS1 late return of the Canon size"); xs_start("Loading live view"); pl_xm_dark = 1; pl_xm_active = 1;
}
static int pl_raw_ok = 1;
static uint32_t ph_rec_eat = 0;   /* REC/LV keys swallowed during the RAW exception */
static volatile int pl_raw_off = 0;   /* RAW video switched off by pl_raw(0), until pl_raw(1) */
/* lvfix K4P: K4 sequence on a stuck ch4 (2 stopped, 3 still running, 4 2 s limit, 0 not allowed, 1 idle) */
extern int lvfix_k4_player(void) __attribute__((weak));
extern int lvfix_rh_hold(int on) __attribute__((weak));   /* lvfix RH: no new ch4 arming before RAW off, wait until ch4 is idle */
static void pl_raw(int on)   /* switch RAW video: off => wait only until ch4 stops (not a fixed 4 s + 1 s); on => no waiting */
{
    /* RH: ms until ch4 idle under the hold (-1 lever 0 / not idle within 200 ms, -2 no lvfix); ch4 running at the moment of RAW off (1 = the stuck-ch4
     * precondition) */
    int rh = -2, c4 = -1;
    /* pl_raw_off first: the poll must not drop the hold while RAW is still on. BEFORE switching off: lvfix keeps the HDMI set with topology 3 (pl_keypress
     * holds REC/LV) */
    if (!on) { pl_raw_off = 1; ph_hold(1);
               if (lvfix_rh_hold) rh = lvfix_rh_hold(1);
               c4 = (int)(MEM(0xC0F04400u) & 1u); }
    else if (lvfix_rh_hold) lvfix_rh_hold(0);   /* before RAW on: ML slurps again */
    int r = menu_set_value_from_script("Movie", "RAW video", on);
    if (on) pl_raw_off = 0;
    if (on) { ph_hold(0); SP(105, r, (int)ph_rec_eat); return; }
    uint32_t t = (uint32_t)get_ms_clock(), quiet = 0, p0 = 0, still = 0;
    int k4n = 0, k4r = -1;
    msleep(200);
    /* K4P: with RAW off nobody re-arms ch4 and a healthy transfer ends within one frame => ch4 running 30 samples (>= 300 ms) with the
     * same pointer = stuck (measured: 2 x 4 s RUNNING, 0 B) => lvfix stops it with the K4 sequence (max 2 x per call) instead of failing the session */
    while ((uint32_t)get_ms_clock() - t < 4000u && quiet < 15u && is_movie_mode()) {
        if (MEM(0xC0F04400u) & 1u) {
            const uint32_t p = MEM(0xC0F04408u);
            quiet = 0; still = p == p0 ? still + 1u : 0u; p0 = p;
            if (still >= 30u && k4n < 2 && lvfix_k4_player && is_movie_mode()) { k4n++; k4r = lvfix_k4_player(); still = 0; }
        } else { quiet++; still = 0; }
        msleep(10);
    }
    SP(106, r, quiet >= 15u ? "idle" : "RUNNING", (int)((uint32_t)get_ms_clock() - t), k4n, k4r, rh, c4);
    pl_raw_ok = quiet >= 15u;
}
/* export (crop_rec weak): RAW video is OFF only for playback and comes back after the return (session / mode return / carry to the next
 * session); crop_rec counts it as ON (1x3 Full from RAM needs RAW video, the return restores the mode BEFORE RAW). Outside a session 0:
 * a RAW video left OFF then counts as OFF (crop_rec => Full LL, a live preview instead of Canon's). */
int lvplay_raw_hold(void) { return pl_raw_off && (pl_on || pl_xm_active || pl_xm_state || pl_raw_after || pl_raw_carry); }
/* clean ML/DATA: .IDX/.THM of clips no longer on the CF card (deleted) */
static int pl_cleanup_data(void)
{
    static char dirs[8][16]; int nd = 0, rm = 0;
    {   static struct fio_file fd; struct fio_dirent *d = FIO_FindFirstEx("A:/DCIM/", &fd);
        if (IS_ERROR(d)) return -1;
        do { if ((fd.mode & 0x10) && fd.name[0] != '.' && nd < 8) snprintf(dirs[nd++], sizeof(dirs[0]), "%s", fd.name); } while (FIO_FindNextEx(d, &fd) == 0);
        FIO_FindClose(d); }
    static char del[64][16]; int ndel = 0;
    {   static struct fio_file ff; struct fio_dirent *e = FIO_FindFirstEx("ML/DATA/", &ff);
        if (IS_ERROR(e)) return 0;
        do {
            int l = strlen(ff.name);
            if (l < 5 || (strcmp(ff.name + l - 4, ".IDX") && strcmp(ff.name + l - 4, ".THM") && strcmp(ff.name + l - 4, ".TH3"))) continue;
            char nm[16]; int k = 0; while (k < l - 4 && k < 12) { nm[k] = ff.name[k]; k++; } nm[k] = 0;
            int found = 0;
            for (int i = 0; i < nd && !found; i++) {
                char p[48];
                uint32_t sz;
                snprintf(p, sizeof(p), "A:/DCIM/%s/%s.MLV", dirs[i], nm);
                found = FIO_GetFileSize(p, &sz) == 0;
            }
            if (!found && ndel < 64) snprintf(del[ndel++], sizeof(del[0]), "%s", ff.name);
        } while (FIO_FindNextEx(e, &ff) == 0);
        FIO_FindClose(e); }
    for (int i = 0; i < ndel; i++) { char p[40]; snprintf(p, sizeof(p), "ML/DATA/%s", del[i]); if (FIO_RemoveFile(p) == 0) rm++; }
    return rm;
}
/* Frame index (PV_N x 13 B = 208 kB) and session summary (48 kB) are allocated 5 s after the first LiveView (PVA2, pl_mem_early),
 * not in .bss from camera start (only ~212 kB are free at boot), and then kept until power-off (rl_task reads them too - freeing would race).
 * PVA2: before, the first playback allocated them. After an hour of recording without playback the free AllocateMemory
 * was 715 kB; ML keeps 512 kB of it for Canon, so the 208 kB index no longer fitted and every session ended with "not enough memory"
 * until restart (measured 7/7 sessions). pl_task still calls pl_mem_once, so a failed early attempt is retried at the first playback.
 * The index = 4 separate blocks (3 x 64 kB + 16 kB) instead of one 208 kB block: pl_mem_once runs at the start of pl_task
 * still with RAW ON (mlv_lite holds shoot + SRM) => AllocateMemory only; in ~11 % of boots its largest block after module
 * load is 334 128 B and after further allocations < 208 kB (measured) => every session failed with "not enough memory"
 * until restart. Invariant: pv_off != 0 <=> all 4 valid (a partial success is freed and retried at the next playback). */
static struct lvfix_client pl_client;
static int pl_mem_once(void)
{
    if (!pv_off) {
        uint32_t *o = malloc(PV_N * 4u), *z = malloc(PV_N * 4u), *f = malloc(PV_N * 4u); uint8_t *i = malloc(PV_N);
        if (o && z && f && i) { pv_sz = z; pv_fr = f; pv_fi = i; pv_off = o; }
        else { if (o) free(o); if (z) free(z); if (f) free(f); if (i) free(i); }
    }
    /* audio index: 20 kB */
    if (!au_off) { uint8_t *b = malloc(AU_N * 5u); if (b) { au_off = (uint32_t *)b; au_fi = (uint8_t *)(au_off + AU_N); au_idx_reset(); } }
    /* summary only with the debug kit (the kit allocates it); without it SP (and lvfix SP via client.log) does nothing */
    if (!pl_log && lvplay_dl) { pl_log = lvplay_dl->alloc(PL_LOG_SZ, &ser_sn); pl_client.log = pl_log; }
    return pv_off != 0;
}
/* PVA2 state for the test log: [0] 0 not yet, 1 index allocated early, 2 early attempt failed (retried at the first playback),
 * [1] ms of the attempt, [2] free AllocateMemory before, [3] after. */
volatile uint32_t lvplay_pva2[4];
static void pl_mem_early(uint32_t now)   /* rl_task (pl_step), never during a session: pl_on is set before pl_task is created */
{
    static uint32_t t0 = 0;
    if (lvplay_pva2[0] || pl_on || pl_req || !lv || RECORDING) return;
    if (!t0) { t0 = now | 1u; return; }
    if (now - t0 < 5000u) return;   /* LiveView settled after start */
    lvplay_pva2[1] = now; lvplay_pva2[2] = (uint32_t)GetFreeMemForAllocateMemory();
    const int ok = pl_mem_once();
    lvplay_pva2[3] = (uint32_t)GetFreeMemForAllocateMemory(); lvplay_pva2[0] = ok ? 1u : 2u;
}
static void pl_task(void *unused)
{
    pl_mem_once();
    pl_tq0 = (uint32_t)get_ms_clock();
    pl_kl_n = 0;
    pl_nkeys = 0;
    pl_gui_ms = pl_gui_max = pl_gap_n = pl_gap_ms = 0;
    pl_nrawk = 0;
    pl_keys_free = 0;
    gal_gen_n = gal_cache_n = gal_play_n = 0;
    /* per session (otherwise the previous session's times would be reported) */
    gal_ms = gal_t_clear = gal_t_load = gal_t_blit = gal_t_gen = 0; gal_dma_n = 0;
    ser_sn = 0;
    if (lvplay_dl) ser_idx = lvplay_dl->next_idx();   /* PnnSUM summary number only for the kit log */
    lf->session(1); pl_msg[0] = 0; pl_msg_t = 0;   /* lvfix: HW path for the session, HW path logs go into this summary */
    SP(107, LVPLAY_BUILD, lf->ver, ser_idx, pl_menu_sel + 1, ser_nmlv, pl_menu_sel < ser_nmlv ? ser_mlv[pl_menu_sel].path : "-",
        lg->kind == LVM_X5 ? "1x1 a1 (PLAY1)"
        : pl_nat           ? "NAT 1080p (PL87)"
                           : "1x3 FIRE",
        pl_slow_on() ? "slow motion 23,976 (HFR2)"
        : pl_rt      ? "real time"
                     : "all frames",
        menu_get_value_from_script("Movie", "SD Overclock") ? "96" : "Canon", pl_loop, pl_osd, pl_warm, (int)fire_on(), PV_N, PR_NB, (int)pr_xoff, 1, 0,
        menu_get_value_from_script("Movie", "SD Overclock"), pl_hdmi, hdmi_code, (unsigned)(pl_ext() ? lvfix_ext : 0u), (int)(&lvfix_h2 ? lvfix_h2 : 0u),
        (int)(&lvfix_x5h ? lvfix_x5h : 0u), pl_p5_ok(), pl_hd_ses, (int)PH_HOLD, pl_w169s, &lvfix_c169h ? (int)lvfix_c169h : -1, pl_hd169(), gal_cols(),
        gal_per() / gal_cols(), (int)pl_end_n);
    SP(108);
    ser_flush();
    const int r_carry = pl_raw_carry, r_menu = menu_get_value_from_script("Movie", "RAW video");
    const int r_off = r_carry && r_menu == 0, r_ns = r_off ? 10 : 20;   /* RAW already OFF (carried over from the previous session) => shorter probe */
    uint32_t c4 = 0; for (int k = 0; k < r_ns; k++) { if (MEM(0xC0F04400u) & 1u) c4++; msleep(10); }
    int was_raw = c4 > 0 || pl_raw_carry; pl_raw_carry = 0;   /* RAW was switched off by the previous session (restart in another mode) */
    const int r_skip = r_off && !c4;   /* menu 0 and ch4 idle => pl_raw(0) would only wait >= 350 ms */
    SP(109, r_carry, r_menu, (int)c4, r_ns, r_skip ? "already OFF, pl_raw(0) skip" : was_raw ? "disable" : "not on");
    if (lg->kind == LVM_X5) SP(110, (int)c4, r_ns);
    SP(111, lg->kind == LVM_X5 ? "1x1 (a1)" : pl_nat ? "nat 1080p" : "1x3", pl_xm_active ? " (SWITCHED by player, back after end)" : "", pl_menu_sel,
       pl_geo_now(), pl_g13_req);   /* crop_rec key of the running LV and key of the last switch (-1 = no switch) */
    if (pl_g13_key(pl_g13_req) && pl_geo_now() != pl_g13_req) pl_g13_miss("sess start", pl_g13_req, pl_geo_now());   /* crop_rec key did not confirm */
    pl_g13_req = -1;
    if (pl_p5_ok()) {
        const int i = crop_mood_p11_now();
        SP(112, i, i >= 0 ? crop_mood_p11_name(i) : "-", (int)pl_p5_sw, (int)pl_p5_rel, (int)pl_p5_ret, (int)pl_p5_skip3, (int)pl_p5_loop, 1, 0,
            (int)pl_p5_rawfix, (int)pl_p5_roff, (int)pl_p5_ron, 1);
    }
    SP(113, (int)pl_og_take, &crop_mood_og ? crop_mood_og(0) : -1);
    pl_rest_write(was_raw, (int)lens_info.wb_mode, (int)lens_info.kelvin);   /* restore data in case of a power-off during playback */
    if (was_raw && !r_skip) { snprintf(pl_ph, sizeof(pl_ph), "RAW video off..."); pl_raw(0); } else if (r_skip) pl_raw_ok = 1; PL_TW("raw off");
    if (was_raw && !pl_raw_ok && !PL_FOTO()) { pl_raw(0); }   /* 2nd attempt */
    if (was_raw && !pl_raw_ok && !PL_FOTO()) PL_MSG(PL_FAIL_TEXT);
    else if (!pl_quit && !PL_FOTO()) pl_session();
    if (pl_shut) { pl_on = 0; pl_set_lg(&lg_13); return; }   /* power-off: nothing more (no FIO / GUI / prop) */
    pl_gui(0);   /* safety net */
    if (pl_ap_moved) { msleep(200); lens_set_rawaperture(pl_ap_orig); SP(114, (int)pl_ap_orig); pl_ap_moved = 0; }
    int relaunch = pl_relaunch; pl_relaunch = -1; const int foto = PL_FOTO(); if (foto) relaunch = -1;
    /* next session follows right away => keep RAW off; also for a 1x1 target (RAW ON before the switch failed - RAW only in the target mode) */
    if (relaunch >= 0 && relaunch < ser_nmlv) { pl_raw_carry = was_raw; if (was_raw && (pl_rl_tgt & 0xFF) == 4) SP(115, (unsigned)pl_rl_tgt); }
    else { relaunch = -1;
        pl_end_n++; SP(116, (int)pl_end_n, lg->kind == LVM_X5 ? "1x1 a1 runs on" : "stream_end s bounce");
        PL_TA("end");   /* timing mark */
        /* power switch at session end => NOTHING (no RAW ON, no FIO_RemoveFile cleanup, no PLREST) */
        if (pl_shut || pl_pwr_ev) { pl_on = 0; pl_set_lg(&lg_13); return; }
        /* RAW only after the mode is back / the return from photo mode (pl_step) */
        if (was_raw && (foto || (pl_xm_active && !pl_shut && pl_ret_need()))) pl_raw_after = 1;
        else if (was_raw) { snprintf(pl_ph, sizeof(pl_ph), "RAW video on..."); pl_raw(1); } }
    pl_rl_tgt = 0;
    if (pl_shut || pl_pwr_ev) { pl_on = 0; pl_set_lg(&lg_13); return; }   /* after the power switch: no cleanup / FIO */
    {   static int cl_done = 0;   /* once after boot (clips deleted outside the player); deleting in the player cleans up itself (pl_delete_clip) */
        if (!cl_done && !foto) { int rm = pl_cleanup_data(); cl_done = 1; SP(117, rm); }
        else SP(118); }
    PL_TA("clean");   /* timing mark */
    SP(119, (int)get_ms_clock()); ser_flush();
    if (relaunch < 0 && !pl_raw_after) pl_rest_del();   /* normal end => nothing to restore; on a restart the file stays valid */
    pl_mode = 0; pl_gal_start = 0;
    snprintf(pl_stat, sizeof(pl_stat), "P%02d: %d frames, %d errors", ser_idx, (int)pr_ok, (int)pr_bad);
    lf->session(0); pl_ph[0] = 0;
    pl_xs_style = 0;
    /* original mode = the running one (3x3 => 3x3) => nothing; the cover is removed by the xs_stop(1) safety net */
    if (relaunch < 0 && pl_xm_active && !pl_shut && !pl_ret_need()) { crop_mood_play(0); pl_xm_active = 0; pl_xm_dark = 0;
    } else if (relaunch < 0 && pl_xm_active && !pl_shut && !pl_xm_dark) {
        xs_start("Loading live view");
        pl_xm_dark = 1;
    } /* return under the cover (not a blanked display) */
    if (relaunch >= 0) { pl_menu_sel = relaunch; pl_gal_start = pl_relaunch_gal; pl_req_key = 0; pl_xm_checked = 0; pl_req = 1; }   /* also into the gallery */
    pl_relaunch_gal = 0;   /* pl_step switches the mode and starts (pl_req BEFORE pl_on = 0 => no return in between) */
    if (lg->kind == LVM_X5) lf->x5_attach(0);   /* end of the a1 reservation (also after a failed start) */
    xs_unpatch();   /* safety net (pl_gui(1) did not take the GUI) - not reached after the power switch (returned above) */
    if (!pl_gui_grab) gl86e_release();   /* safety net */
    pl_on = 0; pl_set_lg(&lg_13); pl_quit = 0; pl_clear = 1; pl_keys_free = 0; pl_hd_ses = -1;
    lf->bars_burst((uint32_t)get_ms_clock());   /* after the player clear the bars right away */
}
/* ONE universal transition for all mode changes by the player (entry, clip of another type, RETURN):
 *   1) select the target (crop_mood_play | 0x200: cm_sync only, no restart) - target 1x3 => lvfix prepares >= 1.2 s
 *   2) restart LV = zoom bounce without the crop_rec overlay (crop_mood_play | 0x100)
 *   3) wait for the target: 1x3 => healthy FIRE (boot screen criterion, otherwise 1x lv_bounce), other => 6804 stable
 *   4) only then RAW video (on return) and uncover (Loading on entry / blanked display on exit).
 * Returning via Pause/Resume + RAW enabled BEFORE the restart broke 3x3, while the same 1x3 => 3x3 change by zoom bounce
 * at session restart (RAW off) was clean in the same run => the return now takes exactly that path.
 * A new mode = only a line in pl_kind_of (clip type) and crop_mood_play (cm_sync); the transition does not change. */
static int pl_fw_nw = 0;   /* 0 = old criterion, 1 = new criterion met, 2 = new not met (healthy decided) */
static int pl_fire_wait(void)   /* step 3: healthy FIRE after LV restart; 1 = healthy, 2 = healthy after bounce, 0 = unhealthy */
{
    int bounced = 0, tried = 0; uint32_t tb = (uint32_t)get_ms_clock();
    pl_fw_h1 = 0; pl_fw_nw = 0;   /* timing mark: 1st healthy (how much of the 1200 ms minimum is extra) */
    /* always the new criterion (12 full frames in a row decided 4/4 in an ABAB test, "healthy" 0); 0 only without lvfix_fire_run_ok */
    const int nw = &lvfix_fire_run_ok != 0;
    for (;;) {
        if (pl_shut || pl_pwr_ev || !is_movie_mode()) return 0;   /* after the power switch / in photo mode NOTHING (no lv_bounce) */
        uint32_t el = (uint32_t)get_ms_clock() - tb;
        int healthy = fire_on() && lf->healthy();
        if (healthy && !pl_fw_h1) pl_fw_h1 = el | 1u;
        if (nw && el >= 300u && fire_on() && lvfix_fire_run_ok(12)) { pl_fw_nw = 1; return 1 + bounced; }   /* 12 full frames in a row */
        if (el >= 1200u && healthy) { pl_fw_nw = nw ? 2 : 0; return 1 + bounced; }   /* dv_s_* 1x/s => at least 1 full second after the restart */
        if (el >= 3500u) {
            if (tried) return 0;
            tried = 1;
            if (lf->lv_bounce()) bounced = 1;
            tb = (uint32_t)get_ms_clock();
            continue;
        } /* one attempt: a refused bounce
           * (menu, budget, no HW path) used to loop here forever => the return never restored RAW video (gallery -> LV, Full LL / HDMI) */
        msleep(100);
    }
}
/* After returning from the player in 3x3 16:9 the Canon bar vanished and an offset transparent bar remained (the trash
 * button brought it back): return to live LV = clear the player BMP and request a full redraw - redraw() sends MLEV_REDRAW
 * => _redraw_do in the GUI task (Canon LV dialog incl. the 16:9 bar + crop_set_dirty => ML cropmarks and lvinfo), the same
 * as closing the ML menu. Common for all exits: xs_stop (end of loading), mode return, session end and the T2 test path.
 * Called only from lvplay tasks / rl_task, never blocks; nothing after the power switch, not with the menu open (the menu
 * redraws itself). Returns 1 = redraw requested. */
static int pl_lv_reveal(void)
{
    if (pl_shut || pl_pwr_ev || gui_menu_shown()) return 0;
    bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); redraw();
    return 1;
}
static int pl_lv_goto(int w, uint32_t *tprep, int *health)   /* w: 1 = 1x3, 2 = 3x3, 0 = original; returns crop_mood_play (-2 = 1x3 unhealthy) */
{
    uint32_t tp = (uint32_t)get_ms_clock(); int hz = -1, r;
    int to13 = 0;
    const int f169 = w & 0x2000; w &= ~0x2000;   /* 3x3 with 16:9 crop - crop_rec cm_play_169 */
    /* 1) select; 1x3 Full from RAM = no FIRE (6804 stable, then the RAM frame) */
    if (crop_mood_play(w | 0x200 | f169) == 0) to13 = &crop_preset_index && crop_preset_index == 1 && !(&crop_mood_ram13 && crop_mood_ram13());
    pl_lg_hivt = 0;   /* timing mark: 1st hivt_ready during preparation (input for a readiness gate) */
    const int cs = w ? (pl_cs_need(w) ? 0 : -1) : pl_cs_prev ? pl_cs_prev : -1;
    if (cs >= 0) {   /* CS1: other Canon size: LV stops, the size changes, LV starts in the selected mode (nothing is prepared in the old LV) */
        const int k0 = crop_canon_size(-1), first = w && !pl_cs_prev, v0 = video_mode_resolution * 1000 + video_mode_fps; char t[96];
        if (first && &crop_canon_size_mark) crop_canon_size_mark();
        /* before the switch: a power-off must not leave the size changed */
        if (first) { pl_cs_prev = k0; pl_rest_write(pl_raw_carry ? pl_rs[0] : 0, pl_raw_carry ? pl_rs[1] : -1, pl_raw_carry ? pl_rs[2] : 0); }
        const int k = crop_canon_size(cs);
        if (pl_shut || pl_pwr_ev || k == -3) { *health = -1; return -3; }
        /* 1 %s + 5 %d = 6 arguments */
        snprintf(t, sizeof(t), "CS1 %s: Canon %d -> %d, kind %d -> %d, %d ms", w ? "player" : "return", v0, video_mode_resolution * 1000 + video_mode_fps, k0,
            k, (int)((uint32_t)get_ms_clock() - tp));
        pl_wlog(t);
        if (k < 0 && w) {
            if (first) {
                pl_cs_prev = 0;
                pl_rest_write(pl_raw_carry ? pl_rs[0] : 0, pl_raw_carry ? pl_rs[1] : -1, pl_raw_carry ? pl_rs[2] : 0);
            }
            crop_mood_play(0);
            *tprep = 0;
            *health = -1;
            return -1;
        }
        if (!w && k != -2) pl_cs_prev = 0;   /* back, or Canon refuses it for good; -2 = not now => pl_cs_late */
        /* 1x3: LV runs native now, prepared and applied below as from 3x3 */
        to13 = &crop_preset_index && crop_preset_index == 1 && !(&crop_mood_ram13 && crop_mood_ram13());
        tp = (uint32_t)get_ms_clock();
    }
    if (to13)
        while (((uint32_t)get_ms_clock() - tp < 1200u || (!lf->hivt_ready() && (uint32_t)get_ms_clock() - tp < 3000u)) && !pl_shut && !pl_pwr_ev &&
               is_movie_mode()) {
            if (!pl_lg_hivt && lf->hivt_ready()) pl_lg_hivt = ((uint32_t)get_ms_clock() - tp) | 1u;
            msleep(50);
        }
    *tprep = (uint32_t)get_ms_clock() - tp;
    if (pl_shut || pl_pwr_ev || !is_movie_mode()) { *health = -1; return -3; }   /* after the power switch / in photo mode: no LV restart */
    const uint32_t trs = (uint32_t)get_ms_clock(), x5n0 = &crop_x5e_n ? crop_x5e_n : 0u;   /* x5 entries BEFORE the restart */
    r = crop_mood_play(w | 0x100 | f169);                                                            /* 2) restart */
    pl_lg_trs = (uint32_t)get_ms_clock() - trs; const uint32_t tcil = (uint32_t)get_ms_clock();   /* timing mark */
    if (r >= 0 && to13) {                                                                            /* 3) target */
        hz = pl_fire_wait();
        if (!hz) r = -2;
    } else if (r >= 0) {
        /* 1x1 => after the bounce poll crop_rec x1 -> x5 (like LV start in 1x1) */
        const int x5 = (w & 0xFF) == 4 || (!w && &crop_mood_is11 && crop_mood_is11());
        uint32_t tb = (uint32_t)get_ms_clock(), last = 0, tl = 0; int same = 0, ok2 = 0;
        const int f3 = !x5 && (w & 0xFF) == 2, f1 = x5 && &crop_x5e_n;   /* fast criteria: target 3x3 / target 1x1 */
        pl_lg_fast = 0;
        /* 6804 stable, LV running, x1 (1x1 target: x5); power switch => end */
        while ((uint32_t)get_ms_clock() - tb < (x5 ? 6000u : 2000u) && !pl_shut && !pl_pwr_ev && is_movie_mode()) {
            const uint32_t tn = (uint32_t)get_ms_clock(), v = (uint32_t)shamem_read(0xC0F06804u);
            /* known target (native 6804 / completed crop_rec entry into x5) 2x at 20 ms; the original criterion still runs every 100 ms as a fallback */
            if (f3 || f1) {
                const int c = f3 ? (v == lg_nat.r6804 && lv && !LV_PAUSED && lv_dispsize == 1) : (crop_x5e_n != x5n0 && lv && !LV_PAUSED && lv_dispsize == 5);
                ok2 = c ? ok2 + 1 : 0;
                if (ok2 >= 2 && tn - tb >= 40u) { pl_lg_fast = f3 ? 2 : 1; break; }
            }
            if (!(f3 || f1) || tn - tl >= 100u) { tl = tn;
                same = (v == last && lv && !LV_PAUSED && lv_dispsize == (x5 ? 5 : 1)) ? same + 1 : 0; last = v;
                if (same >= 3 && tn - tb >= 300u) break; }
            msleep((f3 || f1) ? 20 : 100);
        }
    }
    pl_lg_tcil = (uint32_t)get_ms_clock() - tcil;   /* timing mark */
    *health = hz;
    return r;
}
static void pl_xm_task(void *unused)   /* mode switch (blocks ~1-4 s) outside rl_task */
{
    int w = pl_xm_want, hz; uint32_t tp;
    if (pl_shut || pl_pwr_ev) { pl_xm_state = 0; return; }   /* after the power switch NOTHING */
    for (int i = 0; i < 20 && &lvfix_og_run && lvfix_og_run(0); i++) msleep(10);   /* the preview from RAM finishes its frame before the switch */
    /* return under the cover (not a blanked display); if the cover already runs (session end), only the subtitle */
    if (!w) { xs_start("Loading live view"); pl_xm_dark = 1; }
    const int to11 = (w & 0xFF) == 4; int roff = 0;
    if (to11 && !pl_raw_carry) { uint32_t c = 0; for (int k = 0; k < 10; k++) { if (MEM(0xC0F04400u) & 1u) c++; msleep(10); }
        if (c) { pl_raw(0); roff = 1; pl_p5_roff++; pl_wlog("P5 RAW OFF before switch to 1x1"); } }
    const uint32_t tps7 = (uint32_t)get_ms_clock();
    int r = pl_lv_goto(w | ((w == 2 && pl_xm_169) ? 0x2000 : 0), &tp, &hz);
    if (pl_shut || pl_pwr_ev) { pl_xm_state = 0; return; }   /* power switch during the switch => no RAW ON, display_on, FIO */
    if (!is_movie_mode()) {   /* lever to photo mode during the switch: pl_photo drops the request and the mode, RAW comes back after the return to movie */
        if (roff || pl_raw_carry) { pl_raw_carry = 0; pl_raw_after = 1; }
        pl_xm_active = 1; pl_xm_state = 0; return; }
    if (r == -3) { pl_xm_state = 0; return; }   /* power switch seen first by crop_rec */
    if ((w & 0xFF) == 5 || (!w && pl_ps7_ses)) {   /* PS7: result of the switch 59.94 -> 50p / of the return */
        const uint32_t v = (uint32_t)shamem_read(0xC0F06804u), ms = (uint32_t)get_ms_clock() - tps7; char t[80];
        lvplay_ps7[9] = (uint32_t)r;
        if (w) { const int ok = r >= 0 && v == PS7_R50; lvplay_ps7[ok ? 1 : 2]++; lvplay_ps7[6] = ms; pl_ps7_ses = ok;
                 if (!ok) { r = -1; crop_mood_play(0); }   /* override back (no session in a half-switched mode; the start check refuses 59.94) */
                 snprintf(t, sizeof(t), "PS7 59.94 -> 50p: r %d, 6804 %x, %d ms => %s", (int)r, (unsigned)v, (int)ms, ok ? "OK" : "FAILED"); }
        else { const int ok = v == PS7_R59; lvplay_ps7[ok ? 3 : 4]++; lvplay_ps7[7] = ms; pl_ps7_ses = 0;
               snprintf(t, sizeof(t), "PS7 return 50p -> 59.94: r %d, 6804 %x, %d ms => %s", (int)r, (unsigned)v, (int)ms, ok ? "OK" : "OTHER MODE"); }
        pl_wlog(t); }
    if (!w && pl_lg_fast == 1 && pl_raw_after) { pl_raw_after = 0; pl_raw(1); pl_rest_del(); }   /* RAW right away in the target x5, not after the logs */
    /* a1 needs live RAW */
    if (to11 && (roff || pl_raw_carry)) { pl_raw(1); pl_raw_carry = 0; pl_p5_ron++; pl_wlog(r >= 0 ? "P5 RAW ON in target 1x1" : "P5 RAW ON (switch failed)"); }
    uint32_t full, rows, armed; lf->fire_stats(&full, &rows, &armed);
    if ((w & 0xFF) == 4 && r >= 0) pl_p5_sw++; else if (!w && r > 0 && &crop_mood_is11 && crop_mood_is11()) pl_p5_ret++;
    if (w && r >= 0) { pl_p5_lt = w; pl_p5_lt_t = (uint32_t)get_ms_clock(); } else if (!w) pl_p5_lt = 0;   /* loop guard */
    { PW(1, (unsigned)w, (int)tp, r, hz < 0 ? "-" : hz == 1 ? "healthy" : hz == 2 ? "healthy+bounce" : "UNHEALTHY",
                           (int)full, (int)rows, (int)armed, (unsigned)shamem_read(0xC0F06804u)); }
    {
        PW(2, (int)pl_lg_trs, (int)pl_lg_tcil,
            hz < 0          ? (pl_lg_fast == 1      ? "FX298 A x5"
                                  : pl_lg_fast == 2 ? "FX298 C2 6804"
                                                    : "original")
            : pl_fw_nw == 1 ? "FX298 B 12 in row"
            : pl_fw_nw == 2 ? "B: decided healthy"
                            : "healthy (B even)",
            hz < 0 ? 0 : (int)pl_fw_h1, (int)pl_lg_hivt);
    }
    pl_xm_r = r;
    if (!w) { PW(3, (int)pl_xr_ms); }
    if (!w) {
        pl_xm_active = 0;
        if (!pl_raw_after) pl_rest_del();
        if (pl_raw_after) { pl_raw_after = 0; pl_raw(1); pl_rest_del(); }   /* 4) RAW only in the target mode */
        pl_xm_dark = 0; if (!lf->fb_bounce()) pl_fb_enable(2);   /* the crop_rec quiet restart turned Canon drawing off */
        if (!display_is_on()) display_on();   /* safety net: Canon turned the display off itself */
        if (!xs_on && !A1COVER()) pl_lv_reveal();   /* return to 1x1 => lvfix black cover until live a1 frames; with a cover xs_stop(1) uncovers (safety net) */
        pl_xm_t = (uint32_t)get_ms_clock() | 1u; pl_xm_state = 0; return;
    }
    if (r == -2) {
        pl_req = 0;
        pl_xm_active = 1;
        snprintf(pl_stat, sizeof(pl_stat), "cancelled: 1x3 preview not ready");
        pl_xm_restore = (uint32_t)get_ms_clock() | 1u;
        pl_xm_state = 0;
        return;
    }
    if (r >= 0) pl_xm_active = 1; else xs_stop(1);
    pl_xm_t = (uint32_t)get_ms_clock() | 1u; pl_xm_state = 2;
}
static int pl_xm_start(void) { return (uint32_t)task_create("pl_xmode", 0x1a, 0x1000, pl_xm_task, 0) >= 0x10000u; }   /* 0 = the task table is full */
/* -- rl_task: clip list when the menu opens + launcher -- */
static void pl_rescan(void)
{
    if (!pl_on && ser_mlv_nold) {   /* CLM1: blocks replaced by an earlier rescan; pr_m (last session's clip) must not point into them */
        const uintptr_t a = (uintptr_t)pr_m, b = (uintptr_t)ser_mlv;
        if (pr_m && (a < b || a >= b + (uintptr_t)ser_mlv_cap * sizeof(ser_mlv_t))) pr_m = 0;
        ser_mlv_free_old(); }
    ser_nmlv = 0; ser_mlv_scan(); pl_mk_clear();   /* indices get reordered => marks are no longer valid */
    /* newest first; at most n swaps (hundreds of clips) */
    for (int i = 0; i < ser_nmlv; i++) {
        int b = i;
        for (int j = i + 1; j < ser_nmlv; j++)
            if (ser_mlv[j].ts > ser_mlv[b].ts) b = j;
        if (b != i) {
            ser_mlv_t t = ser_mlv[i];
            ser_mlv[i] = ser_mlv[b];
            ser_mlv[b] = t;
        }
    }
    /* NO access to the SD card (B:) outside a session: a stat of .M00 here ran at the 160 MHz overclock and after 1 transfer
     * error locked the SD driver (dev+0x50 => "File create error" of spanning at the next REC, hung writer, card LED on).
     * span is determined only in the session (pl_load) after switching to 96 MHz; until then 0 = unknown (menu without "+SD"). */
    for (int i = 0; i < ser_nmlv; i++) ser_mlv[i].span = 0;
    if (pl_menu_sel >= ser_nmlv) pl_menu_sel = 0;
}
static char pl_why[64] = "";
static volatile uint32_t pl_c2_take = 0;   /* read by the kit via tapi .c2_take: how many times PLAY was taken in 1x1 without our preview running (Centre) */
static int pl_ready(void)   /* like ser_ok_lv + pset_armed + init_gate, but with a REASON (pl_why) */
{
    /* HDMI: PLAY in LV => Canon playback; HDMI 1080 allowed with the pl_hdmi switch */
    if (pl_ext() && !pl_hd_ok()) {
        snprintf(pl_why, sizeof(pl_why), "%s", !pl_hdmi ? "HDMI: player is LCD only" : "AV / HDMI 480p: player is LCD only");
        return 0;
    }
    uint32_t r6804 = (uint32_t)shamem_read(0xC0F06804u);
    if (pl_x5_live() && !gui_menu_shown()) { pl_why[0] = 0; return 1; }   /* 1x1 Full preview running */
    /* By design PLAY behaves the same everywhere: after recording in Centre, PLAY switches to Full and plays.
     * In 1x1 with the Centre preview our develop does not run (x5_geo 0) => pl_ready returned 0 ("1x1: waiting for preview
     * (Full)") and the PLAY key fell through to Canon => the Canon viewer opened. The switch is already available: the
     * session sets the clip's mode itself (cm_play_ovr 4: 1x1 preset of the clip with Preview Full, RAM only => a power-off
     * during playback restores the original mode) and the pl_p5_ok() branch in pl_xm decides "target != running" also from
     * 1x1. So it is enough to take the key. Only for Preview Centre (cm_fr 4 / 0) - "waiting for Full" during preview
     * start-up behaves as before. */
    /* The ACTUAL state decides, not the setting: on HDMI a Full setting may still run as Centre
     * (output not verified yet, HDMI connected while running in 1x1). Condition: we are in 1x1 (ds 5),
     * our develop does not run (pl_x5_live above did not match) and nothing prevents it => take the key; the session sets
     * Full itself. */
    /* The take-over also applied AFTER our own switch to Full (pl_xm_state 2, pl_xm_active) before a1 came up => pl_x5_live 0
     * => descriptor lg_nat in x5 => "START native 1080p" => RAW could not be switched off (ch4 kept running) => "cannot stop
     * RAW video". The working flow waits here with "1x1: waiting for preview (Full)" ~1 s until "START 1x1 (a1)". So the
     * take-over is limited to the idle state (no request, no switch in progress). */
    /* PL720: x5 zoom in Canon 720p is not a 1x1 mode */
    if (!pl7_720() && !pl_req && pl_xm_state == 0 && !pl_xm_active && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 5) {
        pl_why[0] = 0;
        pl_c2_take++;
        return 1;
    }
    /* By design PLAY opens our player in all modes, also in Crop mood 5.8K / 5.7K 1.53 LV (crop_mood_og(0) != 0), where
     * neither FIRE nor our develop runs => below it would say "needs 1x3 or 1080p LiveView" and the key fell through to Canon.
     * Switching away from OG is already available: the session (rl_task, pl_xm) takes the clip's target (1x3 / 3x3 / 1x1
     * preset; a 5.8K / 5.7K 1.53 clip => 3x3 + message) and at the end the crop_mood_play query returns cm_ogc (back to
     * 5.8K). So, as above, only take the key - no request or switch here (GUI hook, must not block). */
    /* + 1x3 Full from RAM (no FIRE either; the clip's target is a switch) */
    if (!pl7_720() && !pl_req && pl_xm_state == 0 && !pl_xm_active && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 1 &&
        ((&crop_mood_og && crop_mood_og(0)) || pl_ram13()) && is_movie_mode()) {
        pl_why[0] = 0;
        pl_og_take++;
        return 1;
    }
    /* CS1: any Canon 720p LV, the session decides (pl_7_tgt) */
    if (pl_cs_on && pl7_720() && !pl_req && pl_xm_state == 0 && !pl_xm_active && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 1) {
        pl_why[0] = 0;
        return 1;
    }
    /* PL720: play inside the running 720p LV (PS7: after the switch 59.94 -> 50p); HDMI 1080 only with lvfix HD7 (the decoded frame takes the LV path develop
     * -> canvas -> te2 (2,0)) */
    if (pl7_ok()) {
        const char *w7 = (pl_ext() && !pl7_hdmi()) ? "HDMI: 720p player is LCD only"
                         : !lv                     ? "no LiveView"
                         : LV_PAUSED               ? "LiveView paused"
                         : RECORDING               ? "recording"
                         : lv_dispsize != 1        ? "zoom x5/x10 - back to x1"
                         : gui_menu_shown()        ? "menu open"
                                                   : 0; /* pl7_on() = a known 720p mode with its bit */
        if (w7) snprintf(pl_why, sizeof(pl_why), "%s [720p 6804 %x d%d]", w7, (unsigned)r6804, (int)lv_dispsize); else pl_why[0] = 0;
        return w7 == 0;
    }
    const char *w =
        !lv                                       ? "no LiveView"
        : LV_PAUSED                               ? "LiveView paused"
        : RECORDING                               ? "recording"
        : (lv_dispsize == 5 && !gui_menu_shown()) ? "1x1: waiting for preview (Full)"
        : lv_dispsize != 1                        ? "zoom x5/x10 - back to x1"
        : gui_menu_shown()                        ? "menu open"
                                                  :
                           /* native 1080p; 1x3 on HDMI only with the H2 canvas */
            !fire_on()
            ? (r6804 == lg_nat.r6804     ? 0
                  : lf->fire_mode(r6804) ? (pl_ext() && !(&lvfix_h2 && lvfix_h2) ? "HDMI preview Native: use Same as LCD / Fill width" : "1x3 LV fix is OFF")
                                         : "needs 1x3 or 1080p LiveView (crop OFF)")
        : !lf->fire_mode(r6804) ? "1x3 preset not active"
        : !fire_armed()         ? "LV fix not ready - toggle LiveView"
                                : 0;
    if (w) snprintf(pl_why, sizeof(pl_why), "%s [6804 %x a%d f%d d%d]", w, (unsigned)r6804, (int)fire_armed(), (int)fire_on(), (int)lv_dispsize);
    else pl_why[0] = 0;
    return w == 0;
}
static void pl_wlog(const char *t)   /* short wait log (ML/LOGS/PLWAIT.TXT, append - written by the kit) */
{
    const struct lvplay_dlog *d = lvplay_dl;
    if (!d || !lf || pl_shut || pl_pwr_ev || !d->wready()) return;   /* card writes only through fio_ok, nothing after the power switch */
    d->wlog(t);
}
static void pl_ctl_tick(uint32_t now)   /* from rl_task (10x/s) during the stream */
{
    static uint32_t last_rep = 0, cool = 0; static int dial_init = 0; static uint8_t s0 = 0, a0 = 0;
    if (!pl_streaming || pl_quit) { dial_init = 0; pl_hold_dir = 0; return; }
    (void)last_rep;   /* holding Left/Right is handled in the decoder loop (rl_task only ticks every 100 ms) */
    /* dials: in LV Canon sends them directly as a shutter (top) / aperture (rear) change, not as a key => catch the change and restore the original */
    /* with the GUI grabbed the dials arrive as keys (GUI 86); exposure is only a fallback; Av/Tv/P => nothing */
    if (pl_gui_grab || shooting_mode != SHOOTMODE_M) { dial_init = 0; return; }
    if (!dial_init) {
        s0 = lens_info.raw_shutter; a0 = lens_info.raw_aperture; dial_init = 1;
        /* aperture at the end of its range (e.g. f/1.7 wide open) => the rear dial does nothing in one direction */
        /* do not move the aperture to the middle for playback: with a lens adapter the setting did not hold and the loop kept drifting */
        return;
    }
    if (now - cool < 350u) return;
    uint8_t s = lens_info.raw_shutter, a = lens_info.raw_aperture;
    if (pl_del_dlg && ((s && s0 && s != s0) || (a && a0 && a != a0))) {   /* dials in the delete dialog = No/Yes */
        cool = now; if (s != s0) lens_set_rawshutter(s0); if (a != a0) lens_set_rawaperture(a0); pl_del_yes = !pl_del_yes; return;
    }
    if (s && s0 && s != s0) {   /* top dial => next / previous clip */
        int dir = s > s0 ? 1 : -1; cool = now; pl_key_t = now;
        lens_set_rawshutter(s0);
        if (pl_mode == 1) { int c = pl_gal_sel + dir * 6; if (c < 0) c = 0; if (c >= ser_nmlv) c = ser_nmlv - 1; pl_gal_sel = c;
        } /* gallery: one page */
        else if (ser_nmlv > 1) {
            int c = pl_cur_clip + dir;
            if (c < 0) c = ser_nmlv - 1;
            if (c >= ser_nmlv) c = 0;
            pl_clip_req = c;
            pl_switching = 1;
            pl_gen++;
        }
    } else if (a && a0 && a != a0) {   /* rear dial => +-5 s */
        int dir = a > a0 ? 1 : -1; cool = now; pl_key_t = now;
        lens_set_rawaperture(a0);
        if (pl_mode == 1) { int c = pl_gal_sel + dir; if (c < 0) c = 0; if (c >= ser_nmlv) c = ser_nmlv - 1; pl_gal_sel = c; return; }
        uint32_t d = pl_inf.fpsd ? 5u * pl_inf.fpsn / pl_inf.fpsd : 120u, f = pl_cur_fr;
        f = dir > 0 ? f + d : (f > d ? f - d : 0);
        pl_eof = 0; pl_seek((int32_t)pl_find_fr(f), pl_pause);
    }
}
/* A start from the ML menu (request without a key and without a mode switch) waits a fixed 1500 ms in pl_step (LV reinit
 * after the menu closes with a change); the longer 1597-1669 ms waits seen in PLWAIT were the a1 restart after the PLAY key
 * (measured). */

/* PLAY with no clips => a clear message. An empty card used to start the session anyway (RAW OFF, 53 MB, memset, LV reset
 * ~3.4 s) and end with a message. Now PLAY without clips => the session does not start at all,
 * a 3 s message in LV (bmp_printf 10x/s - NotifyBox is not visible in 1x1 Full LV). */
static volatile uint32_t pe1_t = 0, pe1_n = 0;
/* Waiting for readiness happens under the Loading cover (no yellow "Waiting (60 s)" text over live LV): subtitle = reason
 * + "PLAY = cancel"; PLAY cancels; after 12 s cancel and show the reason in live LV after uncovering (like pe1_cancel).
 * Uncovering = xs_stop safety net (picture predicate / 4 s). */
static volatile int pw_cov = 0, pw_msg = 0; static volatile uint32_t pw_n = 0; static char pw_txt[64] = "";
static const char * volatile pe1_txt = PE1_TEXT;
static void pe1_cancel(uint32_t now)   /* cancel the request (nothing started yet) + message in LV */
{
    pl_req = 0; pl_req_key = 0; pl_xm_checked = 0; pl_gal_start = 0; pe1_t = now | 1u; pe1_n++; pe1_txt = PE1_TEXT;
    PW(4, (int)pe1_n);
}
/* Product notice for the other modules (weak symbol kib_notice): the same yellow centred line as "No clips on the card", 3 s in live LV.
 * 0 = cannot be shown now (player, cover, ML menu, no LV) - the caller falls back to NotifyBox. Flags only, so it can be called from key hooks. */
int kib_notice(const char *txt)
{
    if (!txt || pl_on || xs_on || gui_menu_shown() || !lv) return 0;
    pe1_txt = txt; pe1_t = (uint32_t)get_ms_clock() | 1u;
    return 1;
}
/* PLAY key = the newest clip the player can show. It is chosen from the headers BEFORE the mode decision: an empty newest clip (recording
 * stopped while it was starting) has no target mode, so the session opened in 1x3 and looked for any 1x3 clip, past newer playable 1x1 clips.
 * Nothing within PL_NEW_MAX headers => the newest clip (the session says why). */
#define PL_NEW_MAX 64
static int pl_newest(void)
{
    uint8_t *raw = malloc(8192u + 64u); if (!raw) return 0;
    sync_caches(); uint8_t *ob = pl_hbuf; pl_hbuf = (uint8_t *)((((uint32_t)raw + 63u) & ~63u) | 0x40000000u);
    const int now_t = pl_tgt_now((uint32_t)shamem_read(0xC0F06804u)); int c = 0;
    for (int i = 0; i < ser_nmlv && i < PL_NEW_MAX; i++) {
        ser_mlv_t *m = &ser_mlv[i]; if (!pl_head(m) || !pl_inf.v0sz || !(pl_inf.vcls & 0x20u)) continue;
        const int t = pl_tgt_of(m);
        /* Canon 720p without crop_canon_size: the clip must fit it */
        if (pl7_720() && !pl_cs_on ? lg_720.fits(m) : t && (t == now_t || pl_xm_can(t))) { c = i; break; }
    }
    pl_hbuf = ob; free(raw);
    return c;
}
static int pl_7_tgt(void)   /* PLAY / gallery / next session in Canon 720p: pl_7_of of the selected clip, gallery = 3x3 */
{
    if (pl_gal_start || pl_menu_sel >= ser_nmlv) return 2 | (pl_hd169() ? 0x2000 : 0);
    uint8_t *raw = malloc(8192u + 64u); if (!raw) return 2;
    sync_caches(); uint8_t *ob = pl_hbuf; pl_hbuf = (uint8_t *)((((uint32_t)raw + 63u) & ~63u) | 0x40000000u);
    const int t = pl_head(&ser_mlv[pl_menu_sel]) ? pl_7_of(&ser_mlv[pl_menu_sel]) : 2;
    pl_hbuf = ob; free(raw);
    return t;
}
static void pl_step(uint32_t now)
{
    if (!pl_cs_on && &crop_canon_size) pl_cs_on = crop_canon_size(-1) > 0;
    pl_rest_boot();
    pl_rest_retry();
    pl_cs_late(now);
    pl_mem_early(now);
    /* GUI mode only logged (address "not sure") */
    /* safety net: do NOT change the GUI any more, only end playback */
    if (pl_on && !pl_shut && (sensor_cleaning || ml_shutdown_requested)) {
        pl_gui_grab = 0; pl_shutdown_now(); }
    pl_ctl_tick(now);
    if (pl_on) pl_stall_check(now);   /* stall watch - from rl_task, independent of the decoder */
    static int menu_was = 0; static uint32_t ok_since = 0, req_t = 0;
    int ms = gui_menu_shown();
    if (ms && !menu_was && !pl_on) pl_rescan();
    menu_was = ms;
    /* end / cancel => restore the mode (no screen, like leaving the menu) */
    if (!pl_on && !pl_req && pl_xm_active && !pl_xm_restore && pl_xm_state != 1) pl_xm_restore = now | 1u;
    if (!pl_on && !pl_req && pl_xm_restore && pl_xm_state != 1) {   /* return to the original mode after playback */
        /* the cover is removed by the xs_stop safety net */
        if (!lv || RECORDING) { pl_xm_restore = 0; pl_xm_want = 0; pl_xm_169 = 0; crop_mood_play(0); pl_xm_active = 0; pl_xm_dark = 0;
                                if (pl_raw_after) { pl_raw_after = 0; pl_raw(1); pl_rest_del(); }
        } /* outside LV: setting only (LV start applies it) */
        else if (!gui_menu_shown() && !LV_PAUSED && (lv_dispsize == 1 ? hw_idle() : (pl_p5_ok() && lv_dispsize == 5)) && (int32_t)(now - pl_xm_restore) > 50) {
            /* 50 ms after the request */ /* also from 1x1 (a1 stops crop_rec cm_a1_off); signed comparison */
            pl_xr_ms = now - pl_xm_restore;   /* timing mark: return request -> task start */
            pl_xm_restore = 0; pl_xm_want = 0; pl_xm_169 = 0; pl_xm_state = 1;
            if (!pl_xm_start()) { pl_xm_state = 0; pl_xm_restore = (now + 1000u) | 1u; pl_tfail++; }
        } /* retry the return in ~1 s */
    }
    if (pl_xm_state == 2 && !pl_req) pl_xm_state = 0;
    /* back from photo mode (pl_photo) */
    if (pl_raw_after && !pl_on && !pl_req && !pl_xm_active && !pl_xm_restore && !pl_xm_state) { pl_raw_after = 0; pl_raw(1); pl_rest_del(); }
    if (pl_xm_dark && pl_xm_restore &&
        (int32_t)(now - (uint32_t)pl_xm_restore) > 6000) { /* signed: restore = now|1 can be now+1 => unsigned now - restore = 0xFFFFFFFF => the safety net
                                                              fired in the 1st tick (measured) => display + RAW ON before the return */
        pl_xm_dark = 0;
        if (xs_on) xs_stop(1);
        pl_wlog("PX5 no return in 6 s ⇒ cover off");
        if (pl_raw_after) { pl_raw_after = 0; pl_raw(1); }
    } /* safety net: never leave the display dark */
    /* safety net = uncovering after the return */
    {   static uint32_t idle_t = 0; const int idle = xs_on && !pl_on && !pl_req && !pl_xm_active && !pl_xm_restore && pl_xm_state == 0;
        if (!idle) idle_t = 0; else if (!idle_t) idle_t = now | 1u;
        /* 3x3 at least 300 ms under the cover (otherwise a white bar flashes at the bottom) */
        const uint32_t settle = (lv && lv_dispsize == 1 && !fire_on()) ? 300u : 0u;
        const int ready = idle && (int32_t)(now - idle_t) >= (int32_t)settle && img_ready() && !(&overlay_hold && overlay_hold()),
                  cap = idle && (int32_t)(now - idle_t) > (lv_dispsize == 5 ? 3500
                                                              : (&overlay_og && overlay_og())
                                                                  ? 9000
                                                                  : 4000); /* picture ready / 4 s safety net
                                                                            * (1x1 3.5 s: a1 comes up 1.65-2.68 s after the end of the return, measured; without
                                                                            * Preview Full a1 does not start => black lvfix a1c / 800 ms) */
        if (xs_on && !pl_on && (ready || cap || (int32_t)(now - xs_t0) > 20000)) {
            PW(5,
                                  ready ? "image ready" : cap ? "FALLBACK (4 s, OG 9 s)" : "fallback 20 s", idle_t ? (int)(now - idle_t) : -1,
                                  /* + RAM preview state */
                                  (img_ok_t && idle_t) ? (int)(img_ok_t - idle_t) : -1, (int)img_n, (int)lv_dispsize, &overlay_og ? overlay_og() : -1);
            idle_t = 0; xs_stop(1); } }   /* safety nets; signed comparison (xs_start from another task) */
    if (pl_ext() && !pl_hd_ok()) {   /* external output: do not start, end a running session; HDMI 1080 allowed with the pl_hdmi switch */
        if (pl_on && !pl_quit) pl_quit = 1;
        if (pl_req && !pl_on) { pl_req = 0; snprintf(pl_stat, sizeof(pl_stat), "cancelled: HDMI (player is LCD only)"); }
    }
    /* OSD coordinates and the canvas belong to the output */
    if (pl_on && pl_hd_ses >= 0 && pl_hd_ses != (pl_ext() ? 1 : 0) && !pl_quit) {
        pl_quit = 1;
        SP(120, pl_hd_ses, pl_ext() ? 1 : 0, (unsigned)(pl_ext() ? lvfix_ext : 0u), hdmi_code);
    }
    /* the RAW exception must never persist (REC/LV would stay blocked): RAW ON again => clear now; player idle 3 s => clear */
    {   static uint32_t idle_n = 0;
        if (PH_HOLD) {
            const int idle = !pl_on && !xs_on && !pl_req && !pl_xm_active && !pl_xm_restore && pl_xm_state == 0 && !pl_raw_after && !pl_raw_carry;
            /* RAW still on with pl_raw_off set = pl_raw(0) has raised the hold and waits for ch4 before switching RAW off. Dropping the hold here
             * left the HDMI crop set without the exception => lvfix switched the 1x3 preview off and playback never started */
            if (!pl_raw_off && menu_get_value_from_script("Movie", "RAW video") > 0) { ph_hold(0); idle_n = 0; }
            else if (idle && ++idle_n >= 30u) { ph_hold(0); idle_n = 0; pl_wlog("PH3 RAW exception dropped (idle 3 s)"); }
            else if (!idle) idle_n = 0;
        } else idle_n = 0; }
    if (!pl_req || pl_on) { ok_since = 0; req_t = 0; if (!pl_req) { pl_req_key = 0; pl_xm_checked = 0; } return; }
    if (pl_xm_state == 1) { ok_since = 0; return; }   /* mode switch in progress (crop_rec overlay) */
    /* + from 1x1 */
    if (!pl_xm_checked && pl_xm_state == 0 && &crop_mood_play && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() &&
        (lv_dispsize == 1 || (pl_p5_ok() && lv_dispsize == 5)) && is_movie_mode()) {
        pl_xm_checked = 1;   /* type of the selected clip (gallery = 1x3) vs the running mode */
        pl_g13_req = -1;     /* key check at session start only after a switch from THIS decision */
        if (pl_req_key || !ser_nmlv) { pl_rescan(); if (pl_req_key) pl_menu_sel = pl_newest(); }
        /* before the mode switch (no mode switch for an empty card, also for the gallery from the menu) */
        if (!ser_nmlv && !pl_xm_active) { ok_since = 0; pe1_cancel(now); return; }
        /* cover first, then stop the preview from RAM (otherwise the squeezed Canon image showed for up to 100 ms); empty card (above) = the preview runs on */
        if (&lvfix_og_run && lvfix_og_run(0)) {
            if (!xs_on) { xs_start("Opening player"); pw_cov = 1; }
            lvfix_og_run(1); }
        const int t7 = pl7_720() && pl_cs_on ? pl_7_tgt() : 0;   /* CS1: gallery and everything but an HFR clip => Canon 1080p */
        if (!t7 && pl7_sw()) {   /* PS7: LV 59.94 => an HFR clip plays in 50p */
            pl_xm_169 = 0; pw_cov = 0;
            { char s[24]; snprintf(s, sizeof(s), "%s", xs_on && xs_sub[0] ? xs_sub : "Opening player"); xs_start(s); }
            pl_req_key = 0; pl_g13_req = -1;
            pl_xm_want = 5 | (PS7_PI << 16); pl_xm_state = 1; ok_since = 0; lvplay_ps7[0]++;
            pl_wlog("PS7 59.94 -> 50p: switch request");
            if (!pl_xm_start()) {
                pl_xm_state = 0; pl_req = 0; pl_tfail++; xs_stop(1); PL_MSG("Cannot start player tasks - restart camera"); }
            return; }
        int want = 0, wgeo = 0, wt = 0, c169x = 0,
            to169 = 0; /* wt = target (crop_mood_play code); c169x = from the crop to native 3:2 (gallery / 3:2 clip),
                        * to169 = 3x3 16:9 clip => 3x3 with crop (band outside the clip black, not stale VRAM - measured) */
        uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u);
        if (pl_gal_start) { const int g169 = pl_hd169();   /* on HDMI the gallery in a 16:9 band across the whole screen */
            c169x = lv_mode_of(r6) == LVM_NAT && pl_c169() && !g169; to169 = g169 && !(lv_mode_of(r6) == LVM_NAT && pl_c169());
            /* gallery always in 3x3 (full LCD height) */
            want = (lv_mode_of(r6) == LVM_NAT && !c169x && !to169) ? LVM_NONE : LVM_NAT; wt = want == LVM_NAT ? 2 : 0;
        } else if (pl_gal_start) {
            int cur = lv_mode_of(r6);
            c169x = cur == LVM_NAT && pl_c169();
            want = c169x ? LVM_NAT : (cur == LVM_13 && (pl_geo_now() != 0 || pl_p25x())) ? LVM_13 : cur ? LVM_NONE : LVM_13;
            wt = want == LVM_13 ? 1 : want == LVM_NAT ? 2 : 0;
        } /* from 1x3 25p => 1x3 24p */ /* gallery in the running mode (1x3 / 3x3), otherwise 1x3; from 1x3 16:9 => 1x3 2.46; from 1x1 => 1x3 */
        else if (pl_menu_sel < ser_nmlv) {
            uint8_t *raw = malloc(8192u + 64u);
            if (raw) { sync_caches(); uint8_t *ob = pl_hbuf; pl_hbuf = (uint8_t *)((((uint32_t)raw + 63u) & ~63u) | 0x40000000u);
                if (pl_head(&ser_mlv[pl_menu_sel])) {
                    want = pl_kind_of(&ser_mlv[pl_menu_sel]);
                    if (want == LVM_13) wgeo = pl_geo_of(&ser_mlv[pl_menu_sel]);
                    wt = pl_p5_ok() ? pl_tgt_of(&ser_mlv[pl_menu_sel]) : 0;
                    c169x = want == LVM_NAT && lv_mode_of(r6) == LVM_NAT && pl_c169() && !pl_c169_fit(&ser_mlv[pl_menu_sel]);
                    /* a 720p clip in the running 720p LV plays in place (another target there = t7) */
                    to169 = want == LVM_NAT && !pl_c169() && pl_c169_can() && pl_c169_fit(&ser_mlv[pl_menu_sel]) && !(pl_raw720() && pl7_720());
                }
                /* clip the player cannot show (5.8K / 5.7K 1.53) from 5.8K / 5.7K LV => 3x3 (proven switch path) and a message at the clip, not a 60 s
                 * "Waiting" */
                if (want == LVM_NONE && !wt && &crop_mood_og && crop_mood_og(0) && lv_mode_of(r6) == LVM_NONE) {
                    want = LVM_NAT;
                    if (pl_p5_ok()) wt = 2;
                }
                       pl_hbuf = ob; free(raw); }
        }
        if (want == LVM_NONE && !wt && pl_ram13() && lv_mode_of(r6) == LVM_NONE) {
            want = LVM_13;
            wgeo = pl_geo_now();
            if (pl_p5_ok()) wt = pl_tgt13(wgeo);
        } /* wt set = a 1x1 clip: it has
           * no LV mode of its own here but a Crop mood 1x1 target, which must stay (1x3 would refuse the clip). 1x3 Full from RAM
           * (FIRE off): a clip without its own target (uncompressed, unreadable header, no clip) => live 1x3 in the same geometry,
           * the proven path of a 2.46 clip; the player opens and shows the reason. Before: no switch => waiting for FIRE, which does
           * not run from RAM => 12 s "Please wait" and back to LV with "1x3 LV fix is OFF". */
        /* also the geometry class; from 1x3 25p always */
        int need = want != LVM_NONE && (lv_mode_of(r6) != want || (want == LVM_13 && (pl_geo_now() != wgeo || pl_p25x())));
        /* crop_mood_play: 1 1x3 2.46, 3 1x3 16:9, 2 3x3; 1 | g << 16 = 1x3 crop (2.39 / 2.35 / 2.20 / 2:1 / UHD) */
        int wm = want == LVM_13 ? pl_tgt13(wgeo) : want;
        /* target vs running mode (also 1x1 preset / from 1x1) */
        if (pl_p5_ok()) { const int nt = pl_tgt_now(r6); need = wt && wt != nt && !pl_p5_again(wt); wm = wt;
            PW(6, pl_menu_sel, (unsigned)wt, (unsigned)nt, (int)lv_dispsize, need && pl_xm_can(wm) ? "SWITCH" : "no"); }
        if (t7) { need = 1; wm = t7 & ~0x2000; c169x = 0; to169 = t7 & 0x2000 ? 1 : 0;
        } else if (c169x || to169) {
            need = 1;
            wm = 2;
        } /* gallery / 3:2 clip from the 16:9 crop -> native 3:2; 16:9 clip from uncropped LV -> 3x3 with the 16:9 crop (2 | 0x2000) */
        { PW(7, pl_menu_sel, want, wgeo, pl_geo_now(), (unsigned)r6, fire_tgt13(), c169x, to169, need && pl_xm_can(wm) ? "SWITCH" : "no"); }
        if (need && pl_xm_can(wm)) {
            pl_xm_169 = to169; pw_cov = 0;   /* the mode switch has its own Loading cover and 12 s timeout (PLAY does not cancel it) */
            /* generic cover text: "Opening player" on entry; a session restart keeps its "Loading" text */
            { char s[24]; snprintf(s, sizeof(s), "%s", xs_on && xs_sub[0] ? xs_sub : "Opening player"); xs_start(s); }
            pl_req_key = 0;   /* the selection is already in pl_menu_sel; after the switch wait 1.5 s for LV to settle */
            pl_xm_want = wm; pl_xm_state = 1; ok_since = 0;
            /* key that crop_rec must report after the switch (checked at session start) */
            pl_g13_req = (wm & 0xFFFF) == 1 ? (wm >> 16) & 0xFF : (wm & 0xFFFF) == 3 ? 3 : -1;
            if (!pl_xm_start()) {   /* task not created (task table full) -> do not stay under "Opening player" */
                pl_xm_state = 0; pl_req = 0; pl_tfail++; xs_stop(1); PL_MSG("Cannot start player tasks - restart camera"); }
            return; }
    }
    /* not now + 1: then now - req_t = -1 (unsigned) and the 60 s timeout would cancel at once */
    if (!req_t) { req_t = now ? now : 1u; pl_wlog("PLAY request"); }
    {
        static char lastw[64] = "";
        if (!pl_ready() && !gui_menu_shown() && strcmp(lastw, pl_why)) {
            snprintf(lastw, sizeof(lastw), "%s", pl_why);
            pl_wlog(pl_why);
        }
    }
    /* signed compare: pl_xm_task writes pl_xm_t after this tick took "now" (unsigned, it cancelled after 46 ms) */
    if (pl_xm_state == 2 && (int32_t)(now - pl_xm_t) > 12000 && !pl_ready()) {
        pl_req = 0;
        pl_xm_state = 0;
        snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why);
        pl_wlog("PX1 not ready 12 s post-switch ⇒ CANCELLED");
        if (pl_raw_carry) { pl_raw_carry = 0; pl_p5_rawfix++; if (pl_xm_active) pl_raw_after = 1; else pl_raw(1); }   /* never leave RAW video OFF */
        if (pl_xm_active) pl_xm_restore = now | 1u; else xs_stop(1); return;
    }
    if (now - req_t > 60000u) {
        pl_req = 0;
        if (pl_xm_active) pl_xm_restore = now | 1u;
        snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why);
        pl_wlog("CANCEL 60 s");
        return;
    }
    if (!pl_ready()) { ok_since = 0; if (!gui_menu_shown()) snprintf(pl_stat, sizeof(pl_stat), "waiting: %s", pl_why);
        if (lv && !gui_menu_shown() && (!xs_on || pw_cov)) {   /* wait under the cover (the mode-switch Loading cover is left as is - it has its own 12 s) */
            /* without the debug part " [6804 ...]" */
            char w[40]; int k = 0; while (pl_why[k] && k < 38 && !(pl_why[k] == ' ' && pl_why[k + 1] == '[')) { w[k] = pl_why[k]; k++; } w[k] = 0;
            /* the reason w goes only to the log; the cover shows animated dots (PLAY still cancels) */
            char sub[64]; snprintf(sub, sizeof(sub), "Please wait");
            if (!xs_on) { xs_start(sub); pw_cov = 1; pw_n++; { PW(8, (int)pw_n, w); } }
            else if (strcmp(xs_sub, sub)) snprintf(xs_sub, sizeof(xs_sub), "%s", sub);
            if ((int32_t)(now - req_t) > 12000) {
                pl_req = 0;
                snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why);
                snprintf(pw_txt, sizeof(pw_txt), "%s", w);
                if (pw_txt[0] >= 'a' && pw_txt[0] <= 'z') pw_txt[0] -= 32;
                pw_msg = 1;
                pl_wlog("OVERLAY P3 Waiting 12 s ⇒ CANCEL (reason in LV on reveal)");
            }
        }
        return; }
    if (pw_cov) { pw_cov = 0; xs_sub[0] = 0; }   /* ready under the cover -> the session continues under the same Loading cover, without the reason text */
    /* the mode switch already verified the target (healthy FIRE / C0F06804 stable 3x) -> skip the 250 ms settle */
    const int go = pl_xm_state == 2 && pl_xm_r >= 0;
    if (!ok_since) { ok_since = now | 1u; if (!go) return; }
    /* after our own switch (synchronous zoom bounce) there is nothing to settle */
    /* from the PLAY button (no menu) LV is not re-initialised -> short wait */
    /* 1.5 s after the menu: with 300 ms the session started in the middle of the LV re-init after closing the menu (C0F06804 briefly not 1x3 for ~0.6-1.7 s) ->
     * RAW could not be turned off, decoder timeout */
    if (!go && now - ok_since < ((pl_req_key || pl_xm_state == 2) ? 250u : 1500u)) return;
    if (!ser_nmlv) pl_rescan();   /* nothing has started yet (RAW still on, memory and mode unchanged) */
    /* empty card -> do not start the session (if the player already switched the mode, take the normal path and show the message in the session) */
    if (!ser_nmlv && !pl_xm_active) {
        ok_since = 0; pe1_cancel(now); return;   /* fallback when the mode-switch block above did not run (other LV state) */
    }
    /* PS7 invariant: no session in LV 59.94 on the LCD (switch failed / refused) */
    if (pl7_720() && !pl_ext() && (uint32_t)shamem_read(0xC0F06804u) == PS7_R59) {
        pl_req = 0; pl_xm_state = 0; ok_since = 0; lvplay_ps7[8]++; pl_wlog("PS7 session start in 59.94 refused");
        if (pl_xm_active) pl_xm_restore = now | 1u; else xs_stop(1);
        PL_MSG("59.94: cannot switch to 50p for playback"); return; }
    int pl_req_key_was = pl_req_key;   /* the clip is already in pl_menu_sel (key handler, pl_newest) */
    pl_gal_selm = 0; pl_del_all = 0; pl_mk_clear();
    {   const int x5 = pl_x5_live();   /* 1x1 Full preview -> lg_x5; reserve a1 BEFORE pl_on (otherwise ps.on stops it, reason 32) */
        if (x5 && !lf->x5_attach(2)) { ok_since = 0; return; }   /* a1 not running right now -> next tick */
        /* session mode descriptor: 1x1 (a1), 1x3 FIRE or native (the gallery works in native too) */
        pl_set_lg(x5 ? &lg_x5 : fire_on() ? &lg_13 : pl7_on() ? &lg_720 : &lg_nat); if (lg == &lg_720) lvplay_pl7[0]++; }
    pl_xm_state = 0; pl_req = 0; pl_req_key = 0; pl_quit = 0; pl_slow = 0; pl_slow_req = 0;
    pl_hd_ses = pl_ext() ? 1 : 0;   /* session output: external (HDMI) or LCD */
    pl_w169s = (PH_HD() && lg == &lg_nat && &lvfix_c169h) ? (int)lvfix_c169h : 0;   /* 16:9 gallery / OSD layout for the whole session */
    if (!xs_on && !pl_xs_style) {
        xs_start("Opening player");
        ov1_n++;
    } /* a session started straight from LV (no mode switch) also runs under the protected Loading cover, like after a switch
       * (clrscr / NotifyBox / bmp_off / enable patches, watchdog, hand-over before the stream, held until the reveal). A plain
       * bmp_fill every 500 ms without the patches let live LV show through under the text while RAW was off / in GUI mode 86. */
    ps->photo = 0;
    pl_on = 1;
    pl_wlog(lg->kind == LVM_X5 ? "START 1x1 (a1)"
            : lg == &lg_720    ? "START 720p (PL720)"
            : pl_nat           ? "START nat 1080p"
            : pl_gal_start     ? "START gallery"
                               : "START");
    if (!ser_nmlv || pl_gal_start || pl_req_key_was) pl_rescan();
    if ((uint32_t)task_create("lvplay", 0x1e, 0x4000, pl_task, 0) < 0x10000u) {   /* decoder priority: the session task also runs the decode loop */
        /* task table full -> the session did not start; restore the state like a cancel before start (as above: pl_xm_restore / xs_stop) */
        pl_on = 0; pl_tfail++;
        if (lg->kind == LVM_X5) lf->x5_attach(0);   /* release the a1 reservation (x5_attach(2) above) */
        if (pl_xm_active) pl_xm_restore = now | 1u; else xs_stop(1);
        PL_MSG("Cannot start player tasks - restart camera");
    }
}
/* -- OSD in the black bars (LCD image ~ rows 98..381) -- */
static void pl_tc(char *o, int n, uint32_t ms) { uint32_t s = ms / 1000u; snprintf(o, n, "%02d:%02d", (int)(s / 60u), (int)(s % 60u)); }
/* OSD: transparent bars over the image. Top left clip info, top right clip n/N. Bottom: time | state icon | length, timeline.
 * INFO toggles the help block (centre, with developer data); otherwise the OSD shows after a key press / in pause and then hides. */
static void pl_dec_bars_img(void);
static void pl_dec_bars(void) { ph_img = 1; pl_dec_bars_img(); ph_img = 0; }   /* bars around the image -> anchored to the image */
static void pl_dec_bars_img(void)   /* outside the image the display reads memory around the frame -> black BMP bars (playback only, not the gallery) */
{
    if (pl_dec_set <= 1 || pl_mode != 0 || pl_dec_y0 < 0) return;
    if (pl_dec_y0 > 0) bmp_fill(COLOR_BLACK, 0, 0, 720, pl_dec_y0);
    if (pl_dec_y1 < 480) bmp_fill(COLOR_BLACK, 0, pl_dec_y1, 720, 480 - pl_dec_y1);
}
static void pl_bars_clear(void)
{
    int a = (pl_dec_y0 > 96) ? pl_dec_y0 : 96, b = (pl_dec_y0 >= 0 && pl_dec_y1 < 384) ? pl_dec_y1 : 384;   /* include the decimation bars, if any */
    bmp_fill(COLOR_EMPTY, 0, 0, 720, a); bmp_fill(COLOR_EMPTY, 0, b, 720, 480 - b);
    pl_dec_bars();
}
/* Selection marks drawn in BMP (palette colour -> independent of the canvas Bayer phase). Canvas -> BMP mapping: width 1920 -> 720,
 * visible buffer rows ~21..2290 -> BMP 96..384 (1x3 2.46 image between the bars). Cell: gal_cell (y0 = image, buffer = 61 + y0). */
static uint32_t pl_badge_key = 0xFFFFFFFFu; static int pl_badge_on = 0;
/* aspect ratio of the image after desqueeze (width * sx / height), shown at the top of the tile */
static void gal_ratio(char *o, int n, ser_mlv_t *m, int sx)
{
    const uint32_t ys = (sx == 1 && m->inf_sy == 5u) ? 5u : 3u;   /* Canon 720p 3x5: rows sampled 5 : 3 against the columns */
    /* round, do not truncate: 3264/1366 = 2.3895 would show as 2.38 */
    uint32_t a = m->yr ? (m->xr * (uint32_t)sx * 300u + m->yr * ys / 2u) / (m->yr * ys) : 0;
    if (a >= 175u && a <= 180u) snprintf(o, n, "16:9");
    else if (a >= 148u && a <= 152u) snprintf(o, n, "3:2");
    else if (a >= 132u && a <= 134u) snprintf(o, n, "4:3");
    else if (a >= 199u && a <= 201u) snprintf(o, n, "2:1");   /* as the Crop mood name "960p 2:1" (was "2.00") */
    else snprintf(o, n, "%d.%02d", (int)(a / 100u), (int)(a % 100u));
}
/* Gallery label in front of the ratio: 1x1 = Crop mood preset name ("3.3K 2.39", "2.8K 16:9", "2K 16:9"),
 * 1x3 = Crop mood preset name by size (crop_mood_13_name; truncating 4.1K 16:9 gave "4.0K"), otherwise the desqueezed
 * width in K with one decimal (truncated), 3x3 1920 = "1080p". */
extern const char * __attribute__((weak)) crop_mood_13_name(int w, int h);
extern const char * __attribute__((weak)) crop_mood_og_name(int w, int h);   /* crop_rec cm_ogt (5.8K 3:2 / 5.7K 1.53) */
/* 1x1 preset of a clip for the gallery. 1x1 2K 3:2 and 3x3 "1080p 3:2" are both 1920x1280 -> the RAW width decides
 * (RAWI block: 1x1 x5 >= 3000, 3x3 2080); unknown width (old .THM) and 1920x1280 -> 3x3 (the older, common case).
 * Playback (pl_p11_of) always takes the RAW width from the clip header. */
extern int __attribute__((weak)) crop_mood_p11_gal(int w, int h, int rw);   /* like p11_find plus the X0 presets (4K / UHD / 3K Full) - gallery name only */
static int gal_p11(ser_mlv_t *m)
{
    if (!pl_p5_ok()) return -1;
    if (m->inf_rw ? m->inf_rw < 3000u : (m->xr == 1920u && m->yr == 1280u)) return -1;
    /* without it X0 clips were labelled "3x3" */
    return &crop_mood_p11_gal ? crop_mood_p11_gal((int)m->xr, (int)m->yr, (int)m->inf_rw) : crop_mood_p11_find((int)m->xr, (int)m->yr, (int)m->inf_rw);
}   /* crop_mood_13_name: 1x3 preset name from crop_rec (5.7K / 4.1K, 25p 5.5K / 4.0K) */
/* Binning shown for a clip (gallery tile centre, player info bar): 1x3 = taller than wide, 1x1 = Crop mood 1x1 preset size or wider than 4096 (5.8K),
 * 3x5 = Canon 720p native readout (RAWC vertical sampling 5), otherwise 3x3 (incl. the 3x3 HFR presets 45-59.94). */
static const char *pl_bin(ser_mlv_t *m, int sx) { return sx == 3 ? "1x3" : (gal_p11(m) >= 0 || m->xr > 4096u) ? "1x1" : m->inf_sy == 5u ? "3x5" : "3x3"; }
static void pl_info_bar(char *o, int n)   /* player info bar (top left) of the clip playing now: resolution, binning, fps, exposure, date */
{
    const uint32_t f100 = pl_fps100();
    snprintf(o, n, "%dx%d %s %d.%02dp ISO%d%s 1/%d f%d.%d %dK %02d.%02d %02d:%02d", (int)pl_W, (int)pl_H, pr_m ? pl_bin(pr_m, gal_sx(pr_m->xr, pr_m->yr)) : "-",
        (int)(f100 / 100u), (int)(f100 % 100u), (int)pl_inf.iso, pl_inf.diso ? " DUAL" : "",
        /* + binning */
        pl_inf.shut_us ? (int)(1000000u / pl_inf.shut_us) : 0, (int)(pl_inf.apert / 100u), (int)((pl_inf.apert / 10u) % 10u), (int)pl_kelvin(), pl_inf.d,
        pl_inf.mo, pl_inf.h, pl_inf.mi);
}
static void gal_klabel(char *o, int n, ser_mlv_t *m, int sx)
{
    char ar[12]; gal_ratio(ar, sizeof(ar), m, sx);
    const int i11 = sx == 1 ? gal_p11(m) : -1;
    const char *n13 = (sx == 3 && &crop_mood_13_name) ? crop_mood_13_name((int)m->xr, (int)m->yr) : 0;
    const char *nog = &crop_mood_og_name ? crop_mood_og_name((int)m->xr, (int)m->yr) : 0;   /* 5.8K: the width fallback would truncate 5784 to "5.7K" */
    const uint32_t w = m->xr * (uint32_t)sx;
    if (nog) snprintf(o, n, "%s", nog);
    else if (i11 >= 0) snprintf(o, n, "%s", crop_mood_p11_name(i11));
    else if (n13) snprintf(o, n, "%s", n13);
    else if (sx == 1 && w == 1920u)
        snprintf(o, n, "%dp %s",
            m->inf_sy == 5u                     ? 720
            : (m->yr == 1080u || m->yr > 1200u) ? 1080
                                                : (int)m->yr,
            ar); /* 3x3 1920 x 1080 / 1280 = "1080p 16:9 / 3:2"; other heights = their
                  * own name like Crop mood (HFR "1050p 1.83", "960p 2:1", "804p 2.39" showed as "1080p"); Canon 720p 3x5 = "720p" */
    else snprintf(o, n, "%d.%dK %s", (int)(w / 1000u), (int)(w / 100u % 10u), ar);
    /* bit depth after the ratio */
    if (m->inf_bpp >= 8u && m->inf_bpp <= 16u) { const int l = strlen(o); if (l < n - 5) snprintf(o + l, n - l, " %db", (int)m->inf_bpp); }
}
static void pl_gal_badges_img(void);
static void pl_gal_badges(void) { ph_img = 1; pl_gal_badges_img(); ph_img = 0; }   /* labels lie on the tiles (native 3x3 image) -> anchored to the image */
static void pl_gal_badges_img(void)   /* tile labels (mode in the centre, resolution at the bottom), grey field without preview, selection marks */
{
    int n = ser_nmlv, per = gal_per(), page = n ? pl_gal_sel / per : 0;
    if (pl_del_dlg) { pl_badge_key = 0xFFFFFFFFu; return; }   /* the dialog covers the centre; redraw after it closes */
    uint32_t key =
        pl_gal_mver * 2654435761u ^ (uint32_t)page << 1 ^ (uint32_t)pl_gal_grid << 9 ^ (uint32_t)pl_gal_selm << 10 ^ (uint32_t)n << 11 ^ gal_cver * 40503u;
    if (key == pl_badge_key) return;
    pl_badge_key = key;
    if (pl_badge_on) { gal_badge_clr(); pl_badge_on = 0; }
    int cw, ch;
    for (int c = 0; c < per; c++) {
        int i = page * per + c; if (i >= n) break;
        int bx, by, cw_, ch_; gal_cell_bm(c, &bx, &by, &cw_, &ch_); cw = cw_; ch = ch_;   /* cell height from the layout */
        ser_mlv_t *m = &ser_mlv[i]; int st = gal_cst[c];
        if (st == 2) bmp_fill(COLOR_GRAY(35), bx, by, cw, ch);   /* invalid preview -> grey (the raw field would look pink after WB) */
        if (m->xr && m->yr) {
            int sx = gal_sx(m->xr, m->yr); char md[8], rs[24];
            snprintf(md, sizeof(md), "%s", pl_bin(m, sx));   /* 1x1 clip: Crop mood preset size, or wider than 4096 (5.8K); 3x5 Canon 720p */
            /* DI1: Dual ISO next to the resolution (bottom has room in every grid) */
            snprintf(rs, sizeof(rs), "%dx%d%s", (int)m->xr * sx, (int)m->yr, m->inf_diso == 2u ? " DI" : "");
            int fm = pl_gal_grid ? FONT_MED : FONT_LARGE;
            int tw = bmp_string_width(FONT(fm, COLOR_WHITE, COLOR_BLACK), md), th = fontspec_height(fm);
            bmp_printf(SHADOW_FONT(FONT(fm, COLOR_WHITE, COLOR_BLACK)), bx + (cw - tw) / 2, by + (ch - th) / 2, "%s", md);
            {   char ar[28]; gal_klabel(ar, sizeof(ar), m, sx);   /* preset / ratio label at the TOP edge (mirrors the resolution at the bottom), same font */
                int aw = bmp_string_width(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK), ar);
                bmp_printf(SHADOW_FONT(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK)), bx + (cw - aw) / 2, by + (pl_gal_grid ? 3 : 6), "%s", ar); }
            {   int rw = bmp_string_width(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK), rs);   /* also in the 4x3 grid */
                bmp_printf(SHADOW_FONT(FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK)), bx + (cw - rw) / 2,
                    by + ch - fontspec_height(FONT_SMALL) - (pl_gal_grid ? 3 : 6), "%s", rs);
            }
        } else if (st == 2) {
            const char *t = "No preview"; int tw = bmp_string_width(FONT(FONT_SMALL, COLOR_WHITE, COLOR_GRAY(35)), t);
            bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(80), COLOR_GRAY(35)), bx + (cw - tw) / 2, by + (ch - fontspec_height(FONT_SMALL)) / 2, "%s", t);
        }
        if (pl_gal_selm) {
            int mk = m->mk;
            if (pl_gal_grid) {   /* 4x3 grid (3 rows): smaller 18x18 box, check mark 2 px thick */
                int qx = bx + 5, qy = by + 4;
                bmp_fill(mk ? COLOR_YELLOW : COLOR_BLACK, qx, qy, 18, 18);   /* marked = yellow box with a black check mark */
                bmp_draw_rect(COLOR_WHITE, qx, qy, 18, 18); bmp_draw_rect(COLOR_WHITE, qx + 1, qy + 1, 16, 16);
                if (mk) { for (int k = 0; k < 4; k++) bmp_fill(COLOR_BLACK, qx + 4 + k, qy + 9 + k, 2, 2);
                          for (int k = 0; k < 8; k++) bmp_fill(COLOR_BLACK, qx + 7 + k, qy + 12 - k, 2, 2); }
            } else {
                int qx = bx + 8, qy = by + 6;
                bmp_fill(mk ? COLOR_YELLOW : COLOR_BLACK, qx, qy, 26, 26);
                bmp_draw_rect(COLOR_WHITE, qx, qy, 26, 26); bmp_draw_rect(COLOR_WHITE, qx + 1, qy + 1, 24, 24);
                if (mk) {   /* check mark: short arm (6,13)->(10,17), long arm (10,17)->(19,8), 3 px thick */
                    for (int k = 0; k <= 4; k++) bmp_fill(COLOR_BLACK, qx + 6 + k, qy + 12 + k, 3, 3);
                    for (int k = 0; k <= 9; k++) bmp_fill(COLOR_BLACK, qx + 10 + k, qy + 16 - k, 3, 3);
                }
            }
        }
    }
    pl_badge_on = 1;
}
static void pl_dec_tick(void)   /* row decimation only while playing a 1x3 clip in native LV (gallery = full canvas) */
{
    if (!pl_on) { pl_dec_set = 0; return; }
    int want = (pl_dec_clip && pl_nat && pl_mode == 0 && pl_streaming) ? 3 : 1;
    if (want == pl_dec_set) return;
    if (want > 1 && pl_dec_y0 < 0) {   /* BMP rows that show the image: gn_row(y) = input row (IN-A) */
        int y0 = -1, y1 = 480;
        for (int y = 0; y < 480; y++) { int r = gn_row(y); if (r >= pl_dec_top && r < pl_dec_top + (int)pl_dec_n) { if (y0 < 0) y0 = y; y1 = y + 1; } }
        pl_dec_y0 = y0 < 0 ? 0 : y0; pl_dec_y1 = y1;
        SP(121, pl_dec_y0, pl_dec_y1, (int)gn_src);
    }
    lf->hw_rd((uint32_t)want, want > 1 ? pl_dec_row0 : 0); pl_dec_set = want;
    if (want > 1 && pl_revealed) pl_dec_bars();
}
/* Player bars are transparent over the image, 32 px at the top / 48 px at the bottom; background COLOR_TRANSPARENT_BLACK
 * (palette 0x00000000), chosen by comparing opacities. */
#define PU_TOP_H 32   /* top bar */
#define PU_BOT_H 48   /* bottom bar */
#define TB COLOR_TRANSPARENT_BLACK   /* background of the player bars and texts */
/* help block in the centre of the screen (OSD "+ help"), same transparent background */
#define PU_HLP_X 144
#define PU_HLP_W 432
#define PU_HLP_Y 130
#define PU_HLP_H 220
static int pu_help_on = 0, pu_gal_bars = 0;   /* gallery bars drawn */
static int pu_hlp_h = PU_HLP_H;   /* block height = content: player 220 (11 rows + developer data), gallery 16 * rows + 20 */
static int pl_gal_help = 0;   /* gallery controls legend (INFO) */
/* Something erases the bar area after it is drawn (only the text background stays), so every 200 ms fill ONLY the empty
 * pixels (COLOR_EMPTY) with TB - texts are not redrawn -> no flicker. Also used for the help block. */
static void pu_fill_holes(int x0, int y0, int w, int h)
{
    uint8_t *bv = bmp_vram(); if (!bv) return;
    ph_rect(&x0, &y0, &w, &h, 1);   /* LCD coordinates -> BMP (identity on the LCD) */
    for (int y = y0; y < y0 + h; y++) { uint8_t *r = bv + y * BMPPITCH; for (int x = x0; x < x0 + w; x++) if (r[x] == COLOR_EMPTY) r[x] = TB; }
}
/* Gallery: top bar with the clip info / name, below it (up to PU_GTOP_H) the SELECT row; the controls are in the INFO legend
 * (key white, action dimmed, drawn arrows), like the player help. */
#define PU_GTOP_H 48
static char gal_bk2[128];   /* key of the gallery bottom bar (gallery in 3x3) */
static void gal_fps_str(char *o, int n, uint32_t f)   /* clip fps: 25 / 23.98 (2 decimals when enough) / 39.982 */
{
    if (f % 1000u == 0) snprintf(o, n, "%d fps", (int)(f / 1000u));
    else if (f % 10u == 0) snprintf(o, n, "%d.%02d fps", (int)(f / 1000u), (int)(f % 1000u / 10u));
    else snprintf(o, n, "%d.%03d fps", (int)(f / 1000u), (int)(f % 1000u));
}
static void gal_info_text(char *o, int n, const ser_mlv_t *m)   /* one line: date and time, length, fps, bit depth */
{
    o[0] = 0; if (!m || m->inf_ok != 1) return;
    char p[4][24]; int np = 0;
    if (m->inf_y >= 2000u) snprintf(p[np++], 24, "%d.%d.%d  %02d:%02d", (int)m->inf_d, (int)m->inf_mo, (int)m->inf_y, (int)m->inf_h, (int)m->inf_mi);
    if (m->inf_sp && m->inf_nfr && m->inf_fps1k) {
        const uint32_t sec = (uint32_t)((uint64_t)(m->inf_nfr + m->inf_nfx) * 1000u / m->inf_fps1k);
        snprintf(p[np++], 24, "%d:%02d", (int)(sec / 60u), (int)(sec % 60u));
    }
    if (m->inf_fps1k) gal_fps_str(p[np++], 24, m->inf_fps1k);
    if (m->inf_bpp) snprintf(p[np++], 24, "%d-bit", (int)m->inf_bpp);
    for (int i = 0; i < np; i++) { const int k = strlen(o); if (k >= n - 1) break; snprintf(o + k, n - k, "%s%s", i ? "     " : "", p[i]); }
}
/* Background of the help / legend block = own palette index 27 (27-37 are free) with higher opacity than the bars
 * (bars 0x00000000; 0x03000000 = solid black), so the text is easier to read. The palette entry is set when the block
 * is drawn and once per second (Canon may overwrite it). pu_hb_val 0 would look like the bars. */
#define PU_HB 27
static const uint32_t pu_hb_val = 0x01000000u;   /* one step above the bars; 0x02000000 was too opaque */
static uint32_t pu_hb_get(void) { return pu_hb_val; }
static void pu_hb_pal(void)
{
    const int i = PU_HB;
    const uint32_t v = pu_hb_val;
    LCD_Palette[i * 3 + 2] = v;
    EngDrvOut(LCD_Palette[i * 3], v);
    EngDrvOut(LCD_Palette[i * 3 + 0x300], v);
}
static void pu_fill_holes_c(int x0, int y0, int w, int h, int col)
{
    uint8_t *bv = bmp_vram(); if (!bv) return;
    ph_rect(&x0, &y0, &w, &h, 1);   /* LCD coordinates -> BMP */
    for (int y = y0; y < y0 + h; y++) { uint8_t *r = bv + y * BMPPITCH; for (int x = x0; x < x0 + w; x++) if (r[x] == COLOR_EMPTY) r[x] = (uint8_t)col; }
}
static void pu_help_hide(void) { if (pu_help_on) { pu_help_on = 0; bmp_fill(COLOR_EMPTY, PU_HLP_X, PU_HLP_Y, PU_HLP_W, pu_hlp_h); } }
/* State icon, 12 px high (= FONT_SMALL), 10 px wide, centred at cx.
 * k: 1 play (triangle), 2 pause (2 bars), 3 stop (square, end of clip), 4 muted, 5 sound, 6/7 loop on/off, 0 none.
 * Draws only the icon pixels (no erase) -> no flicker. */
/* Filled arrow triangles for the help (instead of < > ^ v): d 0 left, 1 right (5x9), 2 up, 3 down (9x5);
 * x,y = top left corner of the 12 px text row. */
static void pu_arrow(int d, int x, int y, int col)
{
    if (d < 2) for (int r = 0; r < 9; r++) { int m = r < 5 ? r : 8 - r; bmp_fill(col, d ? x : x + 4 - m, y + 1 + r, m + 1, 1); }
    else for (int r = 0; r < 5; r++) { int m = d == 2 ? r : 4 - r; bmp_fill(col, x + 4 - m, y + 3 + r, 2 * m + 1, 1); }
}
static void pu_icon(int k, int cx, int y, int col)
{
    int x = cx - 5;
    /* play: 8x10, vertically centred */
    if (k == 1) for (int r = 0; r < 10; r++) { int m = r < 5 ? r : 9 - r; bmp_fill(col, cx - 4, y + 1 + r, ((m + 1) * 8 + 2) / 5, 1); }
    else if (k == 2) { bmp_fill(col, x, y, 4, 12); bmp_fill(col, x + 6, y, 4, 12); }
    else if (k == 3) bmp_fill(col, x, y + 1, 10, 10);
    else if (k == 4) {   /* muted: speaker + cross, 13x10 */
        bmp_fill(col, x, y + 4, 3, 4); bmp_fill(col, x + 3, y + 3, 1, 6); bmp_fill(col, x + 4, y + 2, 1, 8); bmp_fill(col, x + 5, y + 1, 1, 10);
        for (int i = 0; i < 5; i++) { bmp_fill(col, x + 8 + i, y + 3 + i, 1, 1); bmp_fill(col, x + 12 - i, y + 3 + i, 1, 1); } }
    else if (k == 6 || k == 7) {   /* loop 11x11: top arm with a filled arrow to the right, bottom arm to the left; 7 = crossed out (loop OFF) */
        bmp_fill(col, x + 1, y + 2, 7, 1); bmp_fill(col, x + 1, y + 2, 1, 5);      /* top arm + left side */
        bmp_fill(col, x + 7, y, 1, 5); bmp_fill(col, x + 8, y + 1, 1, 3); bmp_fill(col, x + 9, y + 2, 1, 1);      /* right arrow head */
        bmp_fill(col, x + 4, y + 8, 7, 1); bmp_fill(col, x + 10, y + 4, 1, 5);     /* bottom arm + right side */
        bmp_fill(col, x + 4, y + 6, 1, 5); bmp_fill(col, x + 3, y + 7, 1, 3); bmp_fill(col, x + 2, y + 8, 1, 1);  /* left arrow head */
        if (k == 7) for (int i = 0; i < 11; i++) bmp_fill(col, x + i, y + 10 - i, 1, 1); }      /* cross-out line */
    else if (k == 5) {   /* sound on: speaker body + 2 waves, 12x10 */
        bmp_fill(col, x, y + 4, 3, 4); bmp_fill(col, x + 3, y + 3, 1, 6); bmp_fill(col, x + 4, y + 2, 1, 8); bmp_fill(col, x + 5, y + 1, 1, 10);
        bmp_fill(col, x + 7, y + 3, 1, 1); bmp_fill(col, x + 8, y + 4, 1, 4); bmp_fill(col, x + 7, y + 8, 1, 1);
        bmp_fill(col, x + 9, y + 1, 1, 1);
        bmp_fill(col, x + 10, y + 2, 1, 1);
        bmp_fill(col, x + 11, y + 3, 1, 6);
        bmp_fill(col, x + 10, y + 9, 1, 1);
        bmp_fill(col, x + 9, y + 10, 1, 1);
    }
}
static int pl_reveal_now(void)   /* lift the "Opening player" cover once (rl_task pl_draw; atomic guard); 1 = revealed now */
{
    const uint32_t st = cli(); const int go = !pl_revealed && !pl_rv_guard; if (go) pl_rv_guard = 1; sei(st);
    if (!go) return 0;
    xs_stop(0); xs_unpatch(); pl_xs_style = 0; bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); cov_stop();   /* only after the text is erased */
    /* redraw the gallery labels (the reveal erased BMP) */
    pu_help_on = 0; pl_revealed = 1; if (pl_streaming) lvplay_rly[6] = (uint32_t)get_ms_clock() - pl_t_start; pl_dec_bars(); if (pl_mode == 1) gal_cver++;
    pl_rv_guard = 0; return 1;
}
static void pl_draw(uint32_t now)
{
    pl_dec_tick();
    /* clear the screen once (e.g. after a cancelled request) */
    if (pl_clear) {
        pl_clear = 0;
        if (!gui_menu_shown() && !xs_on) {
            bmp_fill(A1COVER() ? COLOR_BLACK : COLOR_EMPTY, 0, 0, 720, 480);
            pu_help_on = 0;
        }
        return;
    }
    /* show the reason of a cancelled wait only in live LV */
    if (pw_msg && !xs_on && !pl_on && lv && !gui_menu_shown()) { pw_msg = 0; pe1_t = now | 1u; pe1_txt = pw_txt; }
    if (pe1_t) {   /* message (empty card / cancel reason) in live LV for 3 s, then clear the area */
        const int busy = pl_on || xs_on || gui_menu_shown() || !lv;
        /* over a Canon dialog (Q menu) let Canon redraw it */
        if (busy || (int32_t)(now - pe1_t) > 3000) {
            if (!busy) {
                if (gui_state != GUISTATE_IDLE) redraw();
                else bmp_fill(A1COVER() ? COLOR_BLACK : COLOR_EMPTY, 0, 36, 720, 44);
            }
            pe1_t = 0;
        } else {
            const int f = FONT(FONT_LARGE, COLOR_YELLOW, COLOR_BLACK);
            bmp_printf(f, 360 - bmp_string_width(f, pe1_txt) / 2, 40, "%s", pe1_txt);
            return;
        }
    }
    if (!pl_on || gui_menu_shown() || !lv) return;
    {   static int qc = 0; if (pl_quit) { if (!qc) { qc = 1;
                if (!xs_on && pl_relaunch < 0) {
                    xs_start("Loading live view");
                    if (pl_xm_active && pl_ret_need()) pl_xm_dark = 1;
                } /* every exit goes under the cover at once - otherwise the LV restart of a mode change and the 1x1 start-up
                   * were visible; the cover watchdog reveals once nothing runs */
                else if (!xs_on)
                    bmp_fill(COLOR_EMPTY, 0, 0, 720, 480);
                pu_help_on = 0; } return; } qc = 0; }
    static uint32_t tl = 0; if (now - tl < 100u) return; tl = now;
    const int FG = COLOR_WHITE, BG = COLOR_BLACK, DIM = COLOR_GRAY(70);
    if (pl_streaming && !pl_revealed) {   /* reveal once the image runs (2 new frames), or the gallery is drawn / pause / timeout */
        if ((pl_mode == 1 ? (gal_ok_t && now - gal_ok_t >= 60u) : (ser_show_new >= 2u || pl_pause)) ||
            now - pl_t_start >
                (pl_mode == 1 ? 6000u : 3000u)) { /* gallery only when fully drawn
                                                   * (+ 60 ms = the display already shows the canvas), fallback 6 s; revealing at entry flashed live LV */
            /* hand-over done; decimation bars; phase to the log */
            if (pl_reveal_now()) pl_wlog(pl_mode == 1 ? "SHOWN gallery" : ser_show_new >= 2u ? "SHOWN image" : "SHOWN pause / 3 s");
        }
    }
    if (!pl_streaming || !pl_revealed) {   /* preparing: black background (no LV flashing) + loading text */
        /* session after a mode switch -> keep the same "Loading" screen (after the hand-over, drawn from rl_task without a task) */
        if (xs_on || pl_xs_style) {
            /* phases (memory..., first frame..., RAW video...) only to the log; the cover shows a generic text, errors yes */
            const char *sb = pl_msg_t ? pl_msg : "";
            if (sb[0] && strcmp(xs_sub, sb)) snprintf(xs_sub, sizeof(xs_sub), "%s", sb);
            /* full black fill only when damaged (not blindly every 500 ms) */
            if (!xs_on) { static char ls[40] = ""; const int chg = strcmp(ls, xs_sub) != 0, rdw = cov_rdw, bad = xs_bad() || rdw; cov_rdw = 0;
                          if (chg) { snprintf(ls, sizeof(ls), "%s", xs_sub); }
                          xs_draw(bad ? 1 : chg ? 2 : 0, now); }
            return;
        }
        /* without a mode switch: the original look */
        static uint32_t bf = 0; const int rf = now - bf > 500u; if (rf) { bf = now; bmp_fill(BG, 0, 0, 720, 480); }
        ld_spin(LD_SPIN_X, LD_SPIN_Y, COLOR_GRAY(60), COLOR_GRAY(40), now);   /* loading spinner at the bottom centre (grey) */
        if (ld_text(FONT(FONT_MED, DIM, BG), 360, LD_TXT_Y, "Opening player", now, rf)) bf = 0;   /* generic text (phases only to the log), animated dots */
        if (pl_msg_t) bmp_printf(FONT(FONT_MED, COLOR_YELLOW, BG), 20, 420, "%s", pl_pad(pl_msg, 44));
        return;
    }
    if (pl_del_cov) return;   /* while deleting only the cover is drawn (pl_loading) - bars / gallery after the reveal */
    {   /* Delete dialog: one transparent panel, centred title + subtitle, buttons No / Yes (selected one filled: No white,
         * Yes red; the other only outlined). Full redraw on open / selection change, otherwise every 300 ms fill the
         * background holes and redraw the texts (no erase -> no flicker). */
        enum { DX = 180, DY = 168, DW = 360, DH = 136, BW = 104, BH = 30, BY = DY + 88, BX0 = 360 - 12 - BW, BX1 = 360 + 12 };
        static int was = 0, ly = -1; static uint32_t lr = 0;
        if (pl_del_dlg) {   /* background like the INFO block (PU_HB, pu_hb_val) */
            int full = !was || ly != pl_del_yes;
            if (full || now - lr >= 300u) {
                lr = now;
                /* the help block would cover the panel */
                if (!was) { pu_help_hide(); pu_hb_pal(); bmp_fill(PU_HB, DX, DY, DW, DH); } else { pu_hb_pal(); pu_fill_holes_c(DX, DY, DW, DH, PU_HB); }
                was = 1;
                int n = ser_nmlv, c = pl_mode == 1 ? pl_gal_sel : pl_cur_clip; char t1[48], t2[48];
                if (pl_del_cnt > 0) {
                    snprintf(t1, sizeof(t1), pl_del_cnt >= n ? "Delete ALL %d clips?" : "Delete %d clip%s?", pl_del_cnt, pl_del_cnt == 1 ? "" : "s");
                    snprintf(t2, sizeof(t2), "%s", pl_del_all ? "Whole card, CF + SD" : "Marked clips, CF + SD");
                } else {
                    snprintf(t1, sizeof(t1), "Delete clip?");
                    snprintf(t2, sizeof(t2), "%s", c >= 0 && c < n ? pl_base(ser_mlv[c].path) : "-");
                }
                bmp_printf(FONT(FONT_MED, FG, PU_HB), 360 - bmp_string_width(FONT(FONT_MED, FG, PU_HB), t1) / 2, DY + 18, "%s", t1);
                bmp_printf(FONT(FONT_SMALL, DIM, PU_HB), 360 - bmp_string_width(FONT(FONT_SMALL, DIM, PU_HB), t2) / 2, DY + 54, "%s", t2);
                if (full) { ly = pl_del_yes; bmp_fill(PU_HB, BX0 - 2, BY - 2, BW + 4, BH + 4); bmp_fill(PU_HB, BX1 - 2, BY - 2, BW + 4, BH + 4); }
                for (int k = 0; k < 2; k++) {
                    int x = k ? BX1 : BX0, sel = k == pl_del_yes, bg = sel ? (k ? COLOR_RED : COLOR_WHITE) : PU_HB,
                        fg = sel ? (k ? COLOR_WHITE : COLOR_BLACK) : COLOR_GRAY(70);
                    const char *bt = k ? "Yes" : "No";
                    if (sel) bmp_fill(bg, x, BY, BW, BH); else { bmp_draw_rect(COLOR_GRAY(50), x, BY, BW - 1, BH - 1); }
                    bmp_printf(FONT(FONT_MED, fg, bg), x + (BW - bmp_string_width(FONT(FONT_MED, fg, bg), bt)) / 2, BY + (BH - fontspec_height(FONT_MED)) / 2,
                        "%s", bt);
                }
            }
        } else if (was) { was = 0; ly = -1; bmp_fill(COLOR_EMPTY, DX, DY, DW, DH); }
    }
    /* + selection marks */
    {
        static int lm = -1;
        if (lm != pl_mode) {
            pu_help_hide();
            pu_gal_bars = 0;
            pl_bars_clear();
            if (lm == 1 && pl_badge_on) {
                gal_badge_clr();
                pl_badge_on = 0;
            }
            pl_badge_key = 0xFFFFFFFFu;
            lm = pl_mode;
        }
    }
    if (pl_mode == 1) {   /* gallery: transparent bars like the player - top left info of the selected clip
                           * (desqueezed resolution, ratio, MB, +SD), top right name + n/N. Texts are redrawn without erasing
                           * (clearing the bars every second flickered); the bar is filled only on entry + hole filling. */
        static uint32_t lt = 0, lh = 0; static char lk[200]; static int lselm = -1;
        /* top bar one row, nothing at the bottom (gallery in 3x3: bottom info bar, see gal_fh) */
        if (!pu_gal_bars) {
            pu_gal_bars = 1;
            bmp_fill(TB, 0, 0, 720, PU_TOP_H);
            bmp_fill(COLOR_EMPTY, 0, PU_TOP_H, 720, PU_GTOP_H - PU_TOP_H);
            bmp_fill(COLOR_EMPTY, 0, 480 - PU_BOT_H, 720, PU_BOT_H);
            lk[0] = 0;
            lselm = -1;
            gal_bk2[0] = 0;
        }
        if (now - lh >= 200u) {
            lh = now;
            pu_fill_holes(0, 0, 720, PU_TOP_H);
            if (gal_fh()) pu_fill_holes(0, 480 - PU_TOP_H, 720, PU_TOP_H);
            if (pu_help_on) {
                pu_hb_pal();
                pu_fill_holes_c(PU_HLP_X, PU_HLP_Y, PU_HLP_W, pu_hlp_h, PU_HB);
            }
        }
        int n = ser_nmlv, sel = pl_gal_sel < n ? pl_gal_sel : 0; char ib[64], nb[48], k[200];
        if (n) { ser_mlv_t *m = &ser_mlv[sel]; int sx = gal_sx(m->xr, m->yr); char ar[28]; gal_klabel(ar, sizeof(ar), m, sx);   /* preset / K label */
            /* only once both files are known */
            char mb[24]; mb[0] = 0; if (m->inf_sp) snprintf(mb, sizeof(mb), "%d MB%s", (int)m->inf_mb, m->span ? " +SD" : "");
            if (m->xr && m->yr) snprintf(ib, sizeof(ib), "%dx%d  %s  %s", (int)m->xr * sx, (int)m->yr, ar, mb);
            else snprintf(ib, sizeof(ib), "%s", mb); }
        else snprintf(ib, sizeof(ib), "No clips");
        /* "+" = the card has more clips than the list */
        snprintf(nb, sizeof(nb), "%s %d/%d%s", n ? pl_base(ser_mlv[sel].path) : "-", n ? sel + 1 : 0, n, ser_mlv_total > n ? "+" : "");
        snprintf(k, sizeof(k), "%s|%s|%d", ib, nb, pl_gal_selm);
        int chg = strcmp(k, lk) != 0;
        if (chg || now - lt > 1000u) { lt = now;
            if (chg) { snprintf(lk, sizeof(lk), "%s", k); bmp_fill(TB, 0, 8, 720, 16); }
            bmp_printf(FONT(FONT_SMALL, DIM, TB), 16, 10, "%s", ib);
            bmp_printf(FONT(FONT_SMALL, FG, TB), 704 - bmp_string_width(FONT(FONT_SMALL, FG, TB), nb), 10, "%s", nb);
            if (!gal_fh() && lselm != pl_gal_selm) { lselm = pl_gal_selm; bmp_fill(pl_gal_selm ? TB : COLOR_EMPTY, 0, 36, 720, 28); }
            if (pl_gal_selm && !gal_fh() && !pl_del_n) {   /* in 3x3 it is in the bottom bar; while deleting the row shows "Deleting" */
                int nm = pl_mk_count();
                if (nm >= n && ser_mlv_total > n) bmp_printf(FONT(FONT_MED, COLOR_RED, TB), 16, 38, "SELECT  ALL %d clips on card", ser_mlv_total);
                else bmp_printf(FONT(FONT_MED, nm ? COLOR_RED : COLOR_YELLOW, TB), 16, 38, "SELECT  %d/%d marked   ", nm, n);
            }
        }
        {   static int ldn = 0, lsm = 0;   /* large previews: "Deleting k/n" with dots on the SELECT row (y 38) for the whole deletion */
            if (pl_del_n && !gal_fh()) { static uint32_t ldt = 0; if (!ldn) { lsm = pl_gal_selm; bmp_fill(TB, 0, 36, 720, 28); }
                if (now - ldt >= 100u) {
                    ldt = now;
                    char bd[48];
                    pl_del_text(bd, sizeof(bd), now, 1);
                    bmp_printf(FONT(FONT_MED, COLOR_YELLOW, TB), 16, 38, "%s", pl_pad(bd, 28));
                }
            } else if (ldn && !gal_fh()) {
                if (!pl_gal_selm) bmp_fill(COLOR_EMPTY, 0, 36, 720, 28);
                lselm = lsm;
                lk[0] = 0;
                lt = 0;
            } /* done: clear the row / show SELECT again */
            ldn = pl_del_n; }
        {   const uint32_t bk = pl_badge_key; pl_gal_badges();   /* tile labels redrawn -> draw the legend on top again */
            static int hsel = -1;
            if (pl_gal_help && !pl_del_dlg) {   /* INFO only shows / hides the legend, like in playback; Q switches the preview size */
                static const char * const hk[11] = { "SET", "", "", "Top dial", "Rear dial", "Q", "RATE", "Trash", "Zoom", "INFO", "MENU, PLAY" };
                static const char *const ha[11] = { "Play clip", "Previous / next clip", "Row up / down", "Page", "Previous / next clip",
                    "Small / large previews", "Select clips", "Delete clip", "Play clip", "Legend on / off", "Exit" };
                static const char * const sk[6] = { "SET", "Q", "Trash", "RATE", "Zoom", "INFO" };
                static const char * const sa[6] = { "Mark / unmark", "All / none", "Delete marked", "Done (end select)", "Play clip", "Legend on / off" };
                static uint32_t lht = 0;
                const int x0 = PU_HLP_X + 16, xa = x0 + 15 * 8, y0 = PU_HLP_Y + 12, full = !pu_help_on || hsel != pl_gal_selm || bk != pl_badge_key;
                /* 12 px above the first and below the last row (FONT_SMALL 12 px, step 16) - 196 / 116 px instead of 220 */
                const int nr = pl_gal_selm ? 6 : 11, hh = 16 * nr + 20;
                /* smaller block (SELECT) -> erase the rest, redraw the tile labels below it */
                if (full) {
                    if (pu_help_on && pu_hlp_h > hh) {
                        bmp_fill(COLOR_EMPTY, PU_HLP_X, PU_HLP_Y + hh, PU_HLP_W, pu_hlp_h - hh);
                        pl_badge_key = 0xFFFFFFFFu;
                    }
                    /* more opaque background */
                    pu_help_on = 1; hsel = pl_gal_selm; pu_hlp_h = hh; pu_hb_pal(); bmp_fill(PU_HB, PU_HLP_X, PU_HLP_Y, PU_HLP_W, hh);
                }
                if (full || now - lht >= 1000u) { lht = now;   /* static text: on change / once per second */
                    for (int r = 0; r < nr; r++) {
                        bmp_printf(FONT(FONT_SMALL, FG, PU_HB), x0, y0 + r * 16, "%s", pl_gal_selm ? sk[r] : hk[r]);
                        bmp_printf(FONT(FONT_SMALL, DIM, PU_HB), xa, y0 + r * 16, "%s", pl_pad(pl_gal_selm ? sa[r] : ha[r], 32));
                    }
                    /* left / right, up / down arrows */
                    if (!pl_gal_selm) {
                        pu_arrow(0, x0, y0 + 16, FG);
                        pu_arrow(1, x0 + 10, y0 + 16, FG);
                        pu_arrow(2, x0, y0 + 32, FG);
                        pu_arrow(3, x0 + 12, y0 + 32, FG);
                    }
                }
            } else if (pu_help_on) { pu_help_hide(); hsel = -1; pl_badge_key = 0xFFFFFFFFu; }   /* hide -> redraw the tile labels below the block */
        }
        if (gal_fh()) {   /* bottom bar (one row): selected clip info / SELECT / message; preview generation on the right */
            static uint32_t bt2 = 0; char bt[96]; int bc = DIM;
            /* for the whole deletion (key without the dots -> the bar is not erased) */
            if (pl_del_n) { pl_del_text(bt, sizeof(bt), now, 0); bc = COLOR_YELLOW; }
            else if (pl_msg_t && now - pl_msg_t < 4000u) { snprintf(bt, sizeof(bt), "%s", pl_msg); bc = COLOR_YELLOW; }
            else if (pl_gal_selm) { const int nm = pl_mk_count(); bc = COLOR_YELLOW; (void)nm;   /* select mode in yellow */
                if (nm >= n && ser_mlv_total > n) snprintf(bt, sizeof(bt), "SELECT  ALL %d clips on card", ser_mlv_total);
                else snprintf(bt, sizeof(bt), "SELECT  %d/%d marked", nm, n);
            } else gal_info_text(bt, sizeof(bt), n ? &ser_mlv[sel] : 0);
            char k2[128]; snprintf(k2, sizeof(k2), "%s|%d|%d", bt, bc, (int)pl_gal_busy);
            const int ch2 = strcmp(k2, gal_bk2) != 0;
            if (ch2 || now - bt2 > (pl_del_n ? 100u : 1000u)) { bt2 = now;
                if (ch2) { snprintf(gal_bk2, sizeof(gal_bk2), "%s", k2); bmp_fill(TB, 0, 480 - PU_TOP_H, 720, PU_TOP_H); }
                if (pl_del_n) pl_del_text(bt, sizeof(bt), now, 1);   /* dots (fixed width of 3 characters -> no bar erase) */
                bmp_printf(FONT(FONT_SMALL, bc, TB), 16, 480 - PU_TOP_H + 10, "%s", bt);
                if (pl_gal_busy) {
                    const char *g = "Generating previews...";
                    bmp_printf(FONT(FONT_SMALL, COLOR_YELLOW, TB), 704 - bmp_string_width(FONT(FONT_SMALL, COLOR_YELLOW, TB), g), 480 - PU_TOP_H + 10, "%s", g);
                }
            }
            return; }
        {   static int lb = -1; if (pl_gal_busy) bmp_printf(FONT(FONT_SMALL, COLOR_YELLOW, TB), 20, 414, "Generating previews...");
            else if (lb) bmp_fill(COLOR_EMPTY, 20, 410, 300, 22);
            lb = pl_gal_busy; }
        if (pl_msg_t && now - pl_msg_t < 4000u) bmp_printf(FONT(FONT_MED, COLOR_YELLOW, TB), 20, 392, "%s", pl_pad(pl_msg, 44));
        return;
    }
    static int last_vis = -1;
    /* auto OSD: full for 2.5 s after a key press, then dimmed (idle), gone after 4 s */
    int vis = pl_osd ? pl_osd : ((pl_pause || now - pl_key_t < 4000u || pl_switching || (pl_msg_t && now - pl_msg_t < 3000u)) ? 1 : 0);
    /* Video over the full height, bars transparent over the image: top 0..31, bottom 432..479, COLOR_TRANSPARENT_BLACK;
     * the text has the same background -> no darker box around the letters.
     * Outside the bars only temporary messages / help (also TB). */
    if (vis != last_vis) {
        if (vis != 2) pu_help_hide();
        pl_bars_clear();
        last_vis = vis;
        if (vis) {
            bmp_fill(TB, 0, 0, 720, PU_TOP_H);
            bmp_fill(TB, 0, 480 - PU_BOT_H, 720, PU_BOT_H);
        }
    }
    if (!vis) return;
    {   static uint32_t lh = 0; if (now - lh >= 200u) { lh = now;   /* fill the bar holes (see pu_fill_holes) */
            pu_fill_holes(0, 0, 720, PU_TOP_H); pu_fill_holes(0, 480 - PU_BOT_H, 720, PU_BOT_H);
            if (pu_help_on) { pu_hb_pal(); pu_fill_holes_c(PU_HLP_X, PU_HLP_Y, PU_HLP_W, pu_hlp_h, PU_HB); } } }
    /* top - one row: clip info on the left, name + position on the right, both small font; dimmed colours while playing */
    int playing = !pl_pause && !pl_switching && !pl_loading;
    int idle = playing && now - pl_key_t > 2500u;   /* after a while without keys even dimmer */
    /* dimmed colours while playing */
    int fg = idle ? COLOR_GRAY(18) : playing ? COLOR_GRAY(40) : FG, dim = idle ? COLOR_GRAY(10) : playing ? COLOR_GRAY(28) : DIM;
    {   int ld = pl_switching || pl_loading; static char ib[80], nb[48], lk[132];
        if (ld) snprintf(ib, sizeof(ib), "Loading...");
        else pl_info_bar(ib, sizeof(ib));
        snprintf(nb, sizeof(nb), "%s %d/%d", pr_m ? pl_base(pr_m->path) : "-", pl_cur_clip + 1, ser_nmlv);
        /* text changed -> erase the row */
        {   char k[132]; snprintf(k, sizeof(k), "%s|%s", ib, nb); if (strcmp(lk, k)) { snprintf(lk, sizeof(lk), "%s", k); bmp_fill(TB, 0, 8, 720, 16); } }
        bmp_printf(FONT(FONT_SMALL, ld ? COLOR_YELLOW : dim, TB), 16, 10, "%s", ib);
        bmp_printf(FONT(FONT_SMALL, fg, TB), 704 - bmp_string_width(FONT(FONT_SMALL, fg, TB), nb), 10, "%s", nb);
    }
    if (vis == 2 && !pl_del_dlg) {   /* help (controls + current speed / loop) and developer data in one transparent block in the centre */
        static const char *const hk[11] = { "SET", "", "    Top dial", "Rear dial", /* arrows are drawn (pu_arrow) */ "Q", "RATE", "Creative photo", "INFO",
            "Zoom", "Trash", "MENU, PLAY" };
        static const char *const ha[11] = { "Pause / play", "Frame (hold = fast)", "Previous / next clip", "-5 s / +5 s", 0, 0, 0,
            "OSD: basic, + help, auto hide", "Gallery", "Delete clip", "Exit" };
        const int x0 = PU_HLP_X + 16, xa = x0 + 15 * 8, y0 = PU_HLP_Y + 12;
        /* + high frame rate clip state */
        static int lkey = -1; static uint32_t lt = 0; int key = pl_rt | (pl_loop << 1) | (pl_mute << 2) | (pl_slow << 3) | (pl_hfr() << 4), full = 0;
        /* more opaque background */
        if (!pu_help_on) { pu_help_on = 1; pu_hlp_h = PU_HLP_H; pu_hb_pal(); bmp_fill(PU_HB, PU_HLP_X, PU_HLP_Y, PU_HLP_W, PU_HLP_H); full = 1; }
        if (full || key != lkey || now - lt >= 1000u) {   /* static text: only on change / once per second (in case something erased it) */
            lkey = key; lt = now;
            for (int i = 0; i < 11; i++) {
                const char *t = ha[i]                 ? ha[i]
                                : i == 4              ? (pl_slow_on() ? "Speed: slow motion"
                                                            : pl_rt   ? "Speed: real time"
                                                                      : "Speed: all frames")
                                : i == 5              ? (pl_loop ? "Loop: ON" : "Loop: OFF")
                                : (pl_rt && pl_hfr()) ? (pl_slow ? "Slow motion: ON" : "Slow motion: OFF")
                                                      : (pl_mute ? "Sound: OFF" : "Sound: ON"); /* high frame rate clip: slow motion row instead of sound */
                bmp_printf(FONT(FONT_SMALL, FG, PU_HB), x0, y0 + i * 16, "%s", hk[i]);
                bmp_printf(FONT(FONT_SMALL, DIM, PU_HB), xa, y0 + i * 16, "%s", pl_pad(t, 32));
            }
            pu_arrow(0, x0, y0 + 16, FG); pu_arrow(1, x0 + 10, y0 + 16, FG);           /* left / right */
            pu_arrow(2, x0, y0 + 32, FG); pu_arrow(3, x0 + 12, y0 + 32, FG);           /* up / down + "top dial" */
        }
        uint32_t el = now - pl_t_start; if (!el) el = 1; char db[72];
        snprintf(db, sizeof(db), "frame %d (%d/%d)  decode %d.%d fps  SD %s",
                 (int)pl_cur_fr, (int)pl_cur_k + 1, (int)pv_n, (int)(pr_ok * 1000u / el), (int)((pr_ok * 10000u / el) % 10u),
                 !pr_path[1][0] ? "-" : rd_dead[1] ? "ERROR" : rd_okm[1][0] + rd_okm[1][1] + rd_okm[1][2] + rd_okm[1][3] ? "OK" : "?");
        bmp_printf(FONT(FONT_SMALL, COLOR_GRAY(50), PU_HB), x0, y0 + 11 * 16 + 8, "%s", pl_pad(db, 50));
    }
    /* bottom: message, time, state icon, timeline */
    if (pl_msg_t && now - pl_msg_t < 4000u) bmp_printf(FONT(FONT_MED, COLOR_YELLOW, TB), 20, 392, "%s", pl_pad(pl_msg, 44));
    else bmp_fill(COLOR_EMPTY, 0, 388, 720, 480 - PU_BOT_H - 388);   /* nothing outside the bar */
    char a[16], b[16];
    uint32_t fr0 = pv_n ? pv_fr[0] : 0, frl = pv_n ? pv_fr[pv_n - 1] : 0;
    /* end of clip = timeline and time at the end (real-time playback may have skipped the last frames) */
    uint32_t tot = frl - fr0 + 1u, cur = pl_switching ? 0u : pl_eof ? tot - 1u : pl_cur_fr >= fr0 ? pl_cur_fr - fr0 : 0u;
    if (pl_switching) { snprintf(a, sizeof(a), "--:--"); snprintf(b, sizeof(b), "--:--"); }
    else { pl_tc(a, sizeof(a), pl_fr_ms(cur)); pl_tc(b, sizeof(b), pl_fr_ms(tot)); }
    {   char t[40]; snprintf(t, sizeof(t), "%s / %s", a, b);   /* "current / total"; time in the centre, play icon left, speaker right */
        static int lw = -1; int w = bmp_string_width(FONT(FONT_SMALL, fg, TB), t);
        if (w != lw) { lw = w; bmp_fill(TB, 200, 440, 320, 14); }   /* different width (hour+) -> erase leftovers */
        bmp_printf(FONT(FONT_SMALL, fg, TB), 360 - w / 2, 442, "%s", t); }
    {   int ik = (pl_switching || pl_loading) ? 0 : pl_eof ? 3 : pl_pause ? 2 : 1; static int lik = -1;   /* state icon */
        if (ik != lik) { lik = ik; bmp_fill(TB, 17, 440, 16, 16); }   /* left, aligned with the start of the timeline (x 20) */
        pu_icon(ik, 25, 442, pl_pause && !pl_eof ? COLOR_YELLOW : fg);
        /* slow motion = no sound */
        /* speaker on the right: 5 sound on, 4 muted, 0 clip without sound */
        static int lsp = -1; int sp = !au_clip_ok() ? 0 : (pl_mute || !pl_snd || pl_slow_on()) ? 4 : 5;
        if (sp != lsp) { lsp = sp; bmp_fill(TB, 684, 440, 20, 16); }
        if (sp) pu_icon(sp, 692, 442, fg);
        static int llp = -1; int lp = pl_loop ? 6 : 7;   /* loop icon before the speaker, crossed out = loop OFF (RATE) */
        if (lp != llp) { llp = lp; bmp_fill(TB, 662, 440, 20, 16); }
        pu_icon(lp, 670, 442, fg); }
    {   const int x0 = 20, w = 680, y = 466;
        int p = tot > 1u ? (int)((uint64_t)cur * (uint32_t)w / (tot - 1u)) : 0; if (p > w) p = w;
        static int lp = -1;
        if (lp >= 0 && lp != p) bmp_fill(TB, x0 + lp - 2 < x0 ? x0 : x0 + lp - 2, y - 4, 5, 14);
        lp = p;
        bmp_fill(COLOR_GRAY(30), x0, y, w, 6);
        if (p > 0) bmp_fill(fg, x0, y, p, 6);
        bmp_fill(pl_pause ? COLOR_YELLOW : fg, x0 + p - 2 < x0 ? x0 : x0 + p - 2, y - 4, 5, 14);
    }
}
/* task_create returned 5 = no free task slot (seen after several recordings). Dump who holds the slots:
 * ML tasks (lower-case names) - id, priority, state (0 ready 1 wait 2 susp),
 * wait_id (0 sleep 1 sem 2 flag 3 sendmq 4 recvmq 5 mutex). */
static void pl_tasks_dump(void)   /* Canon tasks too (names only); tattr_t / task_is_ml come from lvfix */
{
    tattr_t a; int nall = 0, nml = 0;
    SP(122, (int)task_max);
    for (int id = 1; id <= (int)task_max; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        nall++;
        const char *nm = a.name ? a.name : "?";
        if (!task_is_ml(nm)) continue;
        nml++; SP(123, nm, a.pri, a.state, a.wait_id);
    }
    SP(124);
    for (int id = 1; id <= (int)task_max; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        const char *nm = a.name ? a.name : "?";
        if (!task_is_ml(nm)) SP(125, nm);
    }
    SP(126, nall, nml);
}
/* Player stall watchdog. Called from pl_step (lvfix rl_task, 100 ms), independent of the decoder (the decoder runs in the
 * session task loop). While playing (not paused / loading / end of clip) with no new decoded frame for 3 s -> log the
 * state once per episode to the summary (RAM), so a hang that ends with a power-off still leaves a record. */
static void pl_stall_check(uint32_t now)
{
    static uint32_t last_ok = 0, t_ok = 0, logged = 0;
    if (!pl_streaming || pl_pause || pl_loading || !pv_n || pl_quit || pl_eof || pl_mode == 1) { t_ok = now; last_ok = pr_ok; logged = 0; return; }
    if (pr_ok != last_ok || !t_ok) { last_ok = pr_ok; t_ok = now ? now : 1u; logged = 0; return; }   /* the first call (t_ok 0) would report a false stall */
    if (logged || now - t_ok < 3000u) return;
    logged = 1;
    SP(127, (int)(now - t_ok), (int)now, (int)pr_ok, pl_cur_clip, (int)pl_cur_k, (int)pv_n, (int)pl_want_k, pl_need1, pl_hold, (int)pl_gen, pl_switching,
        (int)pl_clk_wait, (int)ser_shown_n, (int)pl_rt, rd_idle[0], rd_idle[1], (int)rd_dead[0], (int)rd_dead[1], (int)rd_pos[0], (int)rd_pos[1],
        (int)rd_pgen[0], (int)rd_pgen[1], (int)rd_mode[0], (int)rd_mode[1], pr_path[1][0] ? "yes" : "no", (int)pl_bst[0], (int)pl_bst[1], (int)pl_bst[2],
        (int)pl_bk[0], (int)pl_bk[1], (int)pl_bk[2], (int)pl_bg[0], (int)pl_bg[1], (int)pl_bg[2], 0, (int)pr_run, (int)rd_runn);
}
/* -- keys -- */
/* Creative photo button. Ghidra gui_massive_event_loop FF1A7BBC - BGMT code -> GUI event: 0x12 -> 0x10000012
 * = IDLEHandler PRESS_MAGNIFY_BUTTON (= ML BGMT_PRESS_ZOOM_IN), 0x23 -> 0x10000018 = PRESS_PICTURE_EDIT (Creative photo,
 * above RATE); ML 5D3 gui.h has BGMT_PICSTYLE 0x13 (-> 0x10000013, nothing in IDLE) -> the module never got the button
 * (translated to 0, swallowed by pl_keypress). So use the raw event (no ML core change): param 0x23 = mute. */
#define PL_BGMT_CREATIVE 0x23
/* high frame rate clip: real time with sound <-> slow motion 23.976 fps without sound (SLOW2: request; the control loop rebases the clock, no seek) */
static void pl_slow_set(int on)
{
    pl_slow_req = on ? 1 : 2; pl_key_t = (uint32_t)get_ms_clock();   /* SLOW2: applied by the control loop within one decode */
    PL_MSG("%s", on ? "Slow motion 23.976 fps (no sound)" : "Real time");
}
static unsigned int pl_keypress_raw(unsigned int raw)
{
    struct event *e = (struct event *)raw;
    lvplay_gui_tsk = current_task;
    if (!lf || !pl_on || !e || (pl_keys_free && pl_on)) return 1;
    if (e->type == 0) pl_nrawk++;
    /* SLOW2: 2 presses within one decode */
    /* high frame rate clip: real time / slow motion */
    if (e->type == 0 && e->param == PL_BGMT_CREATIVE && pl_streaming && pl_rt && pl_hfr()) {
        pl_slow_set(!(pl_slow_req ? pl_slow_req == 1 : pl_slow));
        return 0;
    }
    if (e->type == 0 && e->param == PL_BGMT_CREATIVE && pl_streaming) {   /* mute on / off, stays until unmuted */
        pl_mute = !pl_mute; pl_key_t = (uint32_t)get_ms_clock();
        PL_MSG("Sound: %s", pl_mute ? "OFF" : !pl_snd ? "OFF in menu" : !au_clip_ok() ? "ON (clip has no sound)" : "ON"); return 0; }
    return 1;
}
/* Exported (weak in lvfix): pl_keypress SWALLOWS the PLAY key outside a session (under Loading, cancelling a wait, starting
 * the player) -> Canon LV does not end -> lvfix (its CBR may run first) must not stop a1; the 1x1 player attaches to the
 * running a1 (x5_attach 2). Same conditions as below, read only (pl_ready in 1x1 = x5_geo). */
int lvplay_takes_play(void)
{
    if (!lf || pl_on) return 0;
    if (xs_on) return 1;
    if (gui_menu_shown()) return 0;
    return pl_req || (pl_playbtn && pl_ready());
}
/* Exported (weak in crop_rec, cm_hp_rearm_tick): the player holds LV - session, request, Loading, mode switch / session
 * restart, mode return, display dark during the return. */
int lvplay_busy(void) { return pl_on || pl_req || xs_on || pl_xm_active || pl_xm_restore || pl_xm_want || pl_relaunch >= 0 || pl_relaunch_gal || pl_xm_dark; }
/* Key lock: inside a session swallow keys under Loading (xs_on: clip / gallery of another mode, return to LV) and during
 * preparation ("Opening player" until the stream runs; otherwise MENU / PLAY / trash ended the session mid-preparation).
 * Fallback: preparation > 10 s since session start -> exit works again (stuck clip). Key releases still pass (pl_hold_dir).
 * Outside a session the Loading / wait covers already lock the keys. */
static int pl_unpress(unsigned int k)
{
    return k == MODULE_KEY_UNPRESS_HALFSHUTTER || k == MODULE_KEY_UNPRESS_FULLSHUTTER || k == MODULE_KEY_UNPRESS_SET || k == MODULE_KEY_UNPRESS_UDLR
        || k == MODULE_KEY_UNPRESS_FLASH_MOVIE || k == MODULE_KEY_UNPRESS_DP;
}
static unsigned int pl_keypress(unsigned int key)
{
    if (!lf || !is_movie_mode()) return 1;   /* nothing without lvfix; in photo mode the keys are Canon's (START/STOP starts LV) */
    /* RAW was turned off by the player -> Canon H.264 REC must not start (NV12 window) */
    if (PH_HOLD && (key == MODULE_KEY_REC || key == MODULE_KEY_LV)) { ph_rec_eat++; return 0; }
    if (pl_keys_free && pl_on) return 1;   /* only until the session ends (if it stayed 1, the next PLAY would go to Canon / mlv_play) */
    if (pl_on && key) pl_nkeys++;   /* keys in the session (the count is also read by the lvtest sampler) */
    if (!pl_on && xs_on && key) {   /* mode switch under "Loading" */
        /* PLAY = cancel the wait (the cover watchdog reveals) */
        if (pw_cov && pl_req && key == MODULE_KEY_PLAY) { pl_req = 0; snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why[0] ? pl_why : "-"); }
        return 0; }
    if (!pl_on) {
        if (pl_req && !gui_menu_shown() && key == MODULE_KEY_PLAY) {
            pl_req = 0;
            pl_clear = 1;
            snprintf(pl_stat, sizeof(pl_stat), "cancelled: %s", pl_why[0] ? pl_why : "-");
            return 0;
        }
        /* PLAY in a ready LV -> player with the newest clip (gallery = zoom key); elsewhere Canon */
        if (!pl_req && pl_playbtn && key == MODULE_KEY_PLAY && pl_ready()) { pl_gal_start = 0; pl_menu_sel = 0; pl_req_key = 1; pl_req = 1; return 0; }
        return 1; }   /* MENU does not cancel (opening the menu is used to check the state) */
    uint32_t now = (uint32_t)get_ms_clock();
    /* MENU = stop deleting (the row with the button disappears on redraw) */
    if (pl_del_cov && key == MODULE_KEY_MENU) { if (!pl_del_stop) { pl_del_stop = 1; cov_rdw = 1; } return 0; }
    if (key && !pl_unpress(key) && (xs_on || (!pl_streaming && (int32_t)(now - pl_tq0) < 10000))) { pl_kl_n++; return 0; }   /* key lock, see pl_unpress */
    if (pl_del_dlg) {   /* delete dialog */
        switch (key) {
            case MODULE_KEY_TRASH: pl_del_dlg = 0; pl_quit = 1; return 0;   /* trash twice = exit */
            case MODULE_KEY_MENU: case MODULE_KEY_PLAY: pl_del_dlg = 0; pl_quit = 1; return 0;
            case MODULE_KEY_PRESS_LEFT:
            case MODULE_KEY_PRESS_RIGHT:
            case MODULE_KEY_WHEEL_UP:
            case MODULE_KEY_WHEEL_DOWN:
            case MODULE_KEY_WHEEL_LEFT:
            case MODULE_KEY_WHEEL_RIGHT: pl_del_yes = !pl_del_yes; return 0;
            case MODULE_KEY_PRESS_SET: case MODULE_KEY_JOY_CENTER:
                if (pl_del_yes) pl_del_req = pl_del_cnt > 0 ? -2 : pl_mode == 1 ? pl_gal_sel : pl_cur_clip;   /* -2 = marked clips */
                pl_del_dlg = 0; return 0;
            case MODULE_KEY_INFO: case MODULE_KEY_Q: pl_del_dlg = 0; return 0;   /* cancel */
        }
        return 0;
    }
    switch (key) {
        case MODULE_KEY_MENU: case MODULE_KEY_PLAY:
            pl_quit = 1; return 0;
        case MODULE_KEY_TRASH:   /* trash = delete dialog (during preparation = exit) */
            if (!pl_streaming || pl_switching || pl_loading) { pl_quit = 1; return 0; }
            if (pl_mode == 0 && !pl_pause) { pl_pause = 1; pl_gen++; }
            pl_del_cnt = pl_mode == 1 && pl_gal_selm ? pl_mk_count() : 0;   /* marked -> bulk delete, otherwise the selected clip */
            /* all marked and the card has more clips than the list -> delete all clips on the card */
            pl_del_all = pl_del_cnt > 0 && pl_del_cnt >= ser_nmlv && ser_mlv_total > ser_nmlv;
            if (pl_del_all) pl_del_cnt = ser_mlv_total;
            pl_del_yes = 0; pl_del_dlg = 1; pl_key_t = now; return 0;
        case 0: case MODULE_KEY_UNPRESS_SET: case MODULE_KEY_UNPRESS_UDLR:
            pl_hold_dir = 0; return 0;
    }
    if (!pl_streaming) return 0;   /* preparing: ignore other keys */
    pl_key_t = now;
    if (pl_mode == 1) {   /* gallery */
        int n = ser_nmlv, c = pl_gal_sel;
        switch (key) {
            case MODULE_KEY_PRESS_LEFT: case MODULE_KEY_WHEEL_UP: c--; break;   /* rear dial +-1 */
            case MODULE_KEY_PRESS_RIGHT: case MODULE_KEY_WHEEL_DOWN: c++; break;
            case MODULE_KEY_PRESS_UP: c -= gal_cols(); break;
            case MODULE_KEY_PRESS_DOWN: c += gal_cols(); break;
            case MODULE_KEY_WHEEL_LEFT: c -= gal_per(); break;   /* top dial = page */
            case MODULE_KEY_WHEEL_RIGHT: c += gal_per(); break;
            case MODULE_KEY_INFO: pl_gal_help = !pl_gal_help; return 0;   /* INFO = legend on / off (grid size only with Q) */
            case MODULE_KEY_RATE: pl_gal_selm = !pl_gal_selm; pl_mk_clear(); SP(128, pl_gal_selm ? "ON" : "OFF"); return 0;   /* select mode */
            case MODULE_KEY_Q:
                /* all <-> none (other pages too) */
                if (pl_gal_selm && n > 0) { int all = pl_mk_count() >= n; for (int i = 0; i < n; i++) ser_mlv[i].mk = !all; pl_gal_mver++; }
                else if (!pl_gal_selm) { pl_gal_grid = !pl_gal_grid; pl_gal_old = -1; }   /* Q: small <-> large previews */
                return 0;
            case MODULE_KEY_PRESS_SET: case MODULE_KEY_JOY_CENTER:
                if (pl_gal_selm) { if (c >= 0 && c < n) { ser_mlv[c].mk = !ser_mlv[c].mk; pl_gal_mver++; } return 0; }   /* mark / unmark */
                pl_gal_play(); return 0;
            case MODULE_KEY_PRESS_ZOOMIN: pl_gal_play(); return 0;
            default: return 0;
        }
        if (c < 0) c = 0;
        if (c >= n) c = n - 1;
        pl_gal_sel = c; return 0;
    }
    if (key == MODULE_KEY_PRESS_ZOOMIN) {
        if (lg == &lg_720 && pl_cs_on) { pl_gal_relaunch_req = 1; return 0; }   /* CS1: gallery in Canon 1080p */
        /* gallery in 3x3 -> restart the session */
        if (lg->kind != LVM_NAT && (lg->kind != LVM_X5 || pl_p5_ok()) && pl_xm_can(2)) { pl_gal_relaunch_req = 1; return 0; }
        /* 1x1 session: gallery -> 1x3 */
        if (lg->kind == LVM_X5) { if (pl_p5_ok() && pl_xm_can(1)) { pl_gal_relaunch_req = 1; return 0; } PL_MSG("Gallery: 1x3 / 1080p only"); return 0; }
        /* gallery only in 2.46 (also from the cropped 1x3 modes) */
        if (lg->kind == LVM_13 && pl_geo_now() != 0 && pl_xm_can(1)) { pl_gal_relaunch_req = 1; return 0; }
        /* gallery in native 3:2 (cut off in the 16:9 crop); on HDMI the gallery fits in the band */
        if (lg->kind == LVM_NAT && pl_c169() && !pl_hd169() && pl_xm_can(2)) { pl_gal_relaunch_req = 1; return 0; }
        /* AF / 5.8K sessions use 1-2 slots of another pitch; the gallery needs 3 slots of D_PITCH -> restart the session into the gallery */
        if (lg->kind == LVM_NAT && (pl_af_ses || pl_og_ses)) { pl_gal_relaunch_req = 1; return 0; }
        pl_gal_enter(pl_cur_clip); return 0; }   /* gallery also in native */   /* zoom key -> gallery */
    switch (key) {
        case MODULE_KEY_PRESS_SET: case MODULE_KEY_JOY_CENTER:
            if (pl_eof) { pl_seek(0, 0); }
            else if (pl_pause) { pl_seek((int32_t)pl_cur_k + 1, 0); }
            else { pl_pause = 1; pl_gen++; }
            return 0;
        case MODULE_KEY_PRESS_RIGHT:
            pl_eof = 0; pl_seek((int32_t)pl_cur_k + 1, 1); pl_hold_dir = 1; pl_hold_t0 = now; return 0;
        case MODULE_KEY_PRESS_LEFT:
            pl_eof = 0; pl_seek((int32_t)pl_cur_k - 1, 1); pl_hold_dir = -1; pl_hold_t0 = now; return 0;
        case MODULE_KEY_WHEEL_DOWN: case MODULE_KEY_WHEEL_UP: {   /* rear dial = -5 s / +5 s (GUI mode 86 -> it arrives as a key) */
            uint32_t d = pl_inf.fpsd ? 5u * pl_inf.fpsn / pl_inf.fpsd : 120u, f = pl_cur_fr;
            f = key == MODULE_KEY_WHEEL_DOWN ? f + d : (f > d ? f - d : 0);
            pl_eof = 0; pl_seek((int32_t)pl_find_fr(f), pl_pause); return 0; }
        case MODULE_KEY_PRESS_UP: case MODULE_KEY_PRESS_DOWN: case MODULE_KEY_WHEEL_LEFT: case MODULE_KEY_WHEEL_RIGHT: {   /* up / down and top dial = clip */
            if (ser_nmlv < 2) { PL_MSG("Only one clip"); return 0; }
            int c = pl_cur_clip + ((key == MODULE_KEY_PRESS_DOWN || key == MODULE_KEY_WHEEL_RIGHT) ? 1 : -1);
            if (c < 0) c = ser_nmlv - 1;
            if (c >= ser_nmlv) c = 0;
            pl_clip_req = c; pl_switching = 1; pl_gen++; return 0; }
        case MODULE_KEY_INFO: {   /* INFO = help on / off, back to the previous OSD mode */
            static int prev = 0; if (pl_osd == 2) pl_osd = prev; else { prev = pl_osd; pl_osd = 2; } return 0; }
        case MODULE_KEY_Q:
            pl_rt = !pl_rt; pl_seek((int32_t)pl_cur_k, pl_pause); PL_MSG("Speed: %s", pl_rt ? "real time" : "all frames (slow)"); return 0;
        case MODULE_KEY_RATE:
            pl_loop = !pl_loop; PL_MSG("Loop: %s", pl_loop ? "ON" : "OFF"); return 0;
    }
    return 0;   /* in GUI mode 86 pass nothing to Canon */
}
/* -- developer menu of the player: items and texts live in the debug kit (lvdbg, tapi .menu); the release has no menu.
 * The user plays with the PLAY button and opens the gallery with zoom.
 * The variables (and CONFIG lvplay.playbtn / hdmi / mute) stay here. -- */
static int tmenu_avail(void)   /* 0 = can play, 1 = lvfix missing, 2 = not 1x3 / 1080p LV */
{
    if (!lf) return 1;
    return (!fire_on() && !pl_xm_can(2) && (uint32_t)shamem_read(0xC0F06804u) != lg_nat.r6804) ? 2 : 0;
}
static const char *tmenu_state(void) { return pl_on ? "running" : pl_req ? "starting..." : pl_stat; }
static int tmenu_clip(const char **name, int *mb, int *span)   /* 1 = clip selected, 0 = no MLV on CF, -1 = index outside the list */
{
    if (pl_menu_sel >= ser_nmlv) return ser_nmlv ? -1 : 0;
    ser_mlv_t *m = &ser_mlv[pl_menu_sel];
    *name = pl_base(m->path); *mb = (int)(m->size >> 20); *span = m->span ? 1 : 0;
    return 1;
}
static void tmenu_clip_sel(int delta)
{
    if (!ser_nmlv) return;
    pl_menu_sel += delta; if (pl_menu_sel < 0) pl_menu_sel = ser_nmlv - 1; if (pl_menu_sel >= ser_nmlv) pl_menu_sel = 0;
}
static void tmenu_gallery(void)
{
    if (pl_on || !lf) return;
    /* otherwise the session switches to 1x3 */
    if (!fire_on() && !pl7_ok() && (uint32_t)shamem_read(0xC0F06804u) != lg_nat.r6804 && !pl_xm_can(2)) {
        snprintf(pl_stat, sizeof(pl_stat), "gallery: 1x3 or 1080p LiveView");
        return;
    }
    pl_gal_start = 1; pl_req = 1; snprintf(pl_stat, sizeof(pl_stat), "starting...");
    gui_stop_menu();
}
static void tmenu_play(void)
{
    if (pl_on) { pl_quit = 1; return; }
    if (!lf) return;
    /* + PL720 / PS7 */
    if (!fire_on() && !pl7_ok() && !pl_xm_can(2) && (uint32_t)shamem_read(0xC0F06804u) != lg_nat.r6804) {
        snprintf(pl_stat, sizeof(pl_stat), "needs 1x3 or 1080p LiveView");
        return;
    }
    pl_gal_start = 0; pl_req = 1; snprintf(pl_stat, sizeof(pl_stat), "starting...");
    gui_stop_menu();
}
static const struct lvplay_tmenu pl_tmenu = {
    .playbtn = &pl_playbtn, .hdmi = &pl_hdmi, .rt = &pl_rt, .mute = &pl_mute, .snd = &pl_snd, .loop = &pl_loop, .osd = &pl_osd,
    .avail = tmenu_avail, .state = tmenu_state, .clip = tmenu_clip, .clip_sel = tmenu_clip_sel, .play = tmenu_play, .gallery = tmenu_gallery,
};

/* -- test interface for the lvtest module (lvplay_tapi.h): actions like the user's menu / keys, state read only -- */
static void (*pl_ttick)(uint32_t now) = 0;   /* != 0 = lvtest attached */
static void tapi_set_tick(void (*t)(uint32_t now)) { pl_ttick = t; }
static int tapi_clips(void) { if (lf && !pl_on && !pl_req) pl_rescan(); return ser_nmlv; }
static int tapi_clip(int i, struct lvplay_tclip *c)   /* header read like the mode check in pl_step (temporary buffer, outside a session only) */
{
    memset(c, 0, sizeof(*c));
    if (!lf || pl_on || pl_req || i < 0 || i >= ser_nmlv) return 0;
    ser_mlv_t *m = &ser_mlv[i]; int ok = 0;
    uint8_t *raw = malloc(8192u + 64u); if (!raw) return 0;
    sync_caches(); uint8_t *ob = pl_hbuf; pl_hbuf = (uint8_t *)((((uint32_t)raw + 63u) & ~63u) | 0x40000000u);
    if (pl_head(m)) { ok = 1; c->black = pl_inf.black;
        c->kind = !(pl_inf.vcls & 0x20u) ? TK_NONE
                  : pl_tall(m)           ? (pl_13_fit(m) ? (pl_geo_of(m) == 3 ? TK_41 : TK_57) : TK_NONE)
                  : pl_nat_fit(m)        ? TK_NAT
                                         : TK_NONE;
    }
    pl_hbuf = ob; free(raw);
    snprintf(c->name, sizeof(c->name), "%s", pl_base(m->path));
    snprintf(c->path, sizeof(c->path), "%s", m->path);
    c->W = m->xr;
    c->H = m->yr;
    c->span = m->span;
    return ok;
}
static int tapi_play(int i)   /* = play from the menu with the given clip */
{
    if (!lf || pl_on || pl_req || i < 0 || i >= ser_nmlv) { snprintf(pl_why, sizeof(pl_why), "test: busy or bad clip %d/%d", i, ser_nmlv); return 0; }
    /* + PL720 / PS7 */
    if (!fire_on() && !pl7_ok() && !pl_xm_can(2) && (uint32_t)shamem_read(0xC0F06804u) != lg_nat.r6804) {
        snprintf(pl_why, sizeof(pl_why), "needs 1x3 or 1080p LiveView");
        return 0;
    }
    pl_menu_sel = i; pl_gal_start = 0; pl_req_key = 0; pl_req = 1; snprintf(pl_stat, sizeof(pl_stat), "starting (test)...");
    return 1;
}
static void tapi_goto_clip(int i)   /* = up / down / top dial */
{
    if (!pl_on || !pl_streaming || pl_mode != 0 || i < 0 || i >= ser_nmlv) return;
    pl_key_t = (uint32_t)get_ms_clock(); pl_clip_req = i; pl_switching = 1; pl_gen++;
}
/* = MENU / PLAY */
static void tapi_quit(void) { if (pl_on) pl_quit = 1; else if (pl_req) { pl_req = 0; snprintf(pl_stat, sizeof(pl_stat), "cancelled (test)"); } }
static void tapi_stat(struct lvplay_tstat *s)
{
    memset(s, 0, sizeof(*s));   /* pb2_* / wr_* / pb4_* come only from the probe (lvtest sampler) */
    s->on = pl_on; s->req = pl_req; s->streaming = pl_streaming; s->switching = pl_switching;
    s->idle =
        lf && !pl_on && !pl_req && pl_xm_state == 0 && !pl_xm_restore && !pl_xm_active && !xs_on && pl_relaunch < 0 && pl_ready() &&
        !(&overlay_keylock &&
            overlay_keylock()); /* under an lvfix cover keys are swallowed (a test REC key would become a false BGMT_LV) -> the test waits for the reveal */
    s->cur_clip = pl_cur_clip; s->pfile = ser_idx; s->dec_ok = pr_ok; s->dec_bad = pr_bad;
    if (pl_tprobe) pl_tprobe->stat(s);   /* probe fields (lvtest) */
    /* SD device lock flags (+0x50 / +0x4C) */
    s->b_frames = pl_last_nb; { uint32_t d = sd_dev(); s->sd_f50 = d ? MEM(d + 0x50u) : 0xFFFFFFFFu; s->sd_f4c = d ? MEM(d + 0x4Cu) : 0xFFFFFFFFu; }
    s->sd_unlocks = sd_wd_n;   /* SD lock watchdog count */
    s->cur_fr = pl_cur_fr; s->slow = pl_slow_on(); s->rt = pl_rt;   /* v12 */
    snprintf(s->why, sizeof(s->why), "%s", pl_on || !pl_why[0] ? pl_stat : pl_why);
}
static int tapi_find(const char *name) { for (int i = 0; i < ser_nmlv; i++) if (!strcmp(pl_base(ser_mlv[i].path), name)) return i; return -1; }
/* LV mode switch outside a session for tests - same path as the player (pl_lv_goto), temporary task like pl_xm_task */
static volatile int tx_busy = 0, tx_ret = -99, tx_hz = -1, tx_w = 0; static volatile uint32_t tx_ms = 0;
static void tapi_xm_task(void *unused)
{
    uint32_t tp, t0 = (uint32_t)get_ms_clock(); int hz;
    int r = pl_lv_goto(tx_w, &tp, &hz);
    if (!lf->fb_bounce()) pl_fb_enable(3);   /* the quiet restart of crop_rec turned Canon drawing off (as in pl_xm_task) */
    if (!display_is_on()) display_on();
    pl_lv_reveal();
    { PW(10, tx_w, (int)tp, r, hz < 0 ? "-" : hz == 1 ? "healthy" : hz == 2 ? "healthy+bounce" : "UNHEALTHY", (unsigned)shamem_read(0xC0F06804u)); }
    tx_ret = r; tx_hz = hz; tx_ms = (uint32_t)get_ms_clock() - t0; tx_busy = 0;
}
static int tapi_lv_goto(int w)
{
    if (!lf || pl_on || pl_req || tx_busy || pl_xm_state || pl_xm_active || RECORDING || !lv || gui_menu_shown()) return 0;
    if (w && !pl_xm_can(w & ~0x1000)) return 0;   /* 0x1000 = crop_rec override like a menu selection (passed through pl_lv_goto to crop_mood_play) */
    tx_w = w; tx_busy = 1; tx_ret = -99; tx_hz = -1; tx_ms = 0;
    if ((uint32_t)task_create("pl_xmode", 0x1a, 0x1000, tapi_xm_task, 0) < 0x10000u) { tx_busy = 0; pl_tfail++; return 0; }   /* task table full */
    return 1;
}
static void tapi_lv_goto_stat(int *busy, int *ret, int *health, uint32_t *ms) { *busy = tx_busy; *ret = tx_ret; *health = tx_hz; *ms = tx_ms; }
static void tapi_sd_fix(void) { if (!pl_on) pl_sd_fix(); }   /* outside a session only; in a session the SD reader (B) does it itself */
static void tapi_set_probe(const struct lvplay_tprobe *p) { pl_tprobe = p; }
static int tapi_clip_text(int i, char *o, int n)   /* v12: the texts the user sees (gallery tile / bottom bar of clip i, or the player info bar), read only */
{
    if (!o || n < 8) return 0;
    if (i < 0) { if (!pl_on || !pl_streaming || pl_mode != 0 || pl_switching) return 0; pl_info_bar(o, n); return 1; }
    if (i >= ser_nmlv) return 0;
    ser_mlv_t *m = &ser_mlv[i]; if (m->inf_ok != 1 || !m->xr || !m->yr) return 0;
    const int sx = gal_sx(m->xr, m->yr); char lb[28], in[96]; gal_klabel(lb, sizeof(lb), m, sx); gal_info_text(in, sizeof(in), m);
    snprintf(o, n, "%s|%s|%dx%d|%s", pl_bin(m, sx), lb, (int)m->xr * sx, (int)m->yr, in);
    return 1;
}
/* v12: = Creative photo key */
static int tapi_slow(int on) { if (!pl_on || !pl_streaming || pl_mode != 0 || !pl_rt || !pl_hfr()) return -1; pl_slow_set(on); return on ? 1 : 0; }
static int tapi_gal(int op, int arg, struct lvplay_tgal *g)   /* v13: the gallery like the user's keys (op) + its state */
{
    const int run = pl_on && pl_streaming && !pl_quit && !pl_del_dlg;
    int ok = 1;
    if (op == LVPLAY_TG_OPEN) { ok = run && pl_mode == 0 && !pl_switching && !pl_loading; if (ok) (void)pl_keypress(MODULE_KEY_PRESS_ZOOMIN); }
    else if (op != LVPLAY_TG_STAT) {
        ok = run && pl_mode == 1 && arg >= 0 && (op != LVPLAY_TG_SEL || arg < ser_nmlv);
        if (ok && op == LVPLAY_TG_SEL) pl_gal_sel = arg;
        else if (ok && op == LVPLAY_TG_GRID) (void)pl_keypress(MODULE_KEY_Q);
        else if (ok && op == LVPLAY_TG_PLAY) (void)pl_keypress(MODULE_KEY_PRESS_SET);
    }
    if (g) {
        memset(g, 0, sizeof(*g));
        g->mode = run ? pl_mode : -1;
        g->ready = gal_ok_t != 0;
        g->busy = pl_gal_busy || pl_gal_dirty;
        g->sel = pl_gal_sel;
        g->per = gal_per();
        g->cols = gal_cols();
        g->grid = pl_gal_grid;
        g->ms = gal_ms; g->gen = gal_gen_n + gal11_n; g->nofit = -1;
        const int p0 = pl_gal_sel / g->per * g->per;
        for (int c = 0; c < g->per && p0 + c < ser_nmlv; c++) {
            ser_mlv_t *m = &ser_mlv[p0 + c];
            g->n++;
            if (gal_cst[c]) g->gray++;
            if (g->nofit < 0 && m->xr && pl_tall(m)) g->nofit = p0 + c;
        }
        gal_cell_bm(0, &g->x0, &g->y0, &g->w, &g->h); { int x, w, h; gal_cell_bm(g->per - 1, &x, &g->y1, &w, &h); g->y1 += h; }
        g->win_y = lg == &lg_720 ? p7_y0 : 0; g->win_h = lg == &lg_720 ? p7_yh : 480;
        snprintf(g->msg, sizeof(g->msg), "%s", pl_msg_t && (uint32_t)get_ms_clock() - pl_msg_t < 4000u ? pl_msg : "");
    }
    return ok;
}
static const struct lvplay_tapi lvplay_tapi_v1 = {
    .ver = LVPLAY_TAPI_VER,
    .set_tick = tapi_set_tick,
    .clips = tapi_clips,
    .clip = tapi_clip,
    .play = tapi_play,
    .goto_clip = tapi_goto_clip,
    .quit = tapi_quit,
    .stat = tapi_stat,
    .find = tapi_find,
    .lv_goto = tapi_lv_goto,
    .lv_goto_stat = tapi_lv_goto_stat,
    .sd_fix = tapi_sd_fix,
    .set_probe = tapi_set_probe,
    .menu = &pl_tmenu,
    .c2_take = &pl_c2_take,
    .clip_text = tapi_clip_text,
    .slow = tapi_slow,
    .gal = tapi_gal,
};
/* module init order is not defined -> no condition on lf here (the actions check lf) */
const struct lvplay_tapi *lvplay_get_tapi(int ver) { return ver == LVPLAY_TAPI_VER ? &lvplay_tapi_v1 : 0; }

/* -- module: attach to lvfix, menu, keys -- */
/* SD lock watchdog: with sd_uhs at 160 MHz dev+0x50 = 1 was seen 33 s after boot -> SD reads return zeros, spanning gives
 * "File create error", logs are zeros, power-off does not finish (card LED stays on); without overclock / without the module
 * everything is clean. Outside a session and outside REC unlock it (0x50 = 0, 0x4C = 1 -> Canon runs SD_ReConfiguration
 * under its mutex on the next access; the player does the same when reading SD). Count in tapi sd_unlocks + log. */
static void sd_watchdog(uint32_t now)
{
    /* never after the power switch (Canon may set 0x50 itself while closing the card; our 0x4C = 1 would reconfigure mid shutdown) */
    if (pl_on || RECORDING || pl_pwr_ev) return;
    uint32_t d = sd_dev(); if (!d || MEM(d + 0x50u) != 1u) return;
    pl_sd_fix(); sd_wd_n++;
    if (sd_wd_n <= 20u) { PW(11, (int)sd_wd_n, (int)now); }
}
/* With Global Draw ON the ML loop draws overlays (cropmarks, histogram, false colour...) even while LV switches to the
 * clip's mode and back -> they flashed. So keep overlays OFF for the whole player activity with the core counter
 * idle_globaldraw_dis/en (get_global_draw honours it, as mlv_lite does during REC); release 1.5 s after the end
 * (LV settled). Variable only. */
extern void idle_globaldraw_dis(void);
extern void idle_globaldraw_en(void);
static void pl_gd_guard(uint32_t now)
{
    static int dis = 0; static uint32_t idle_t = 0;
    if (pl_req || pl_on || pl_xm_state || pl_xm_active || pl_xm_restore) { idle_t = 0; if (!dis) { idle_globaldraw_dis(); dis = 1; } return; }
    if (!dis) return;
    if (!idle_t) { idle_t = now | 1u; return; }
    if ((int32_t)(now - idle_t) >= 1500) { idle_globaldraw_en(); dis = 0; idle_t = 0; }
}
/* Reveal the RETURN only when (a) the mode is ready - 1x3: FIRE healthy (lf->healthy), 1x1: a1 live (lf->x5_geo != 0 = a1 ON
 * and >= 2 frames), otherwise (3x3 / native): LV runs - and (b) the DISPLAYED buffer is live: >= 3 changes of its fingerprint
 * (64 uncached samples like the lvfix live check, address from 0x24758 / 0x2475C) since (a) holds. Otherwise the image showed
 * ~1 s after Loading disappeared. Fallback 4 s after the return completes. Read only; sampled by the Loading watchdog (10 ms)
 * and pl_tick (10x/s). */
static uint32_t img_la = 0, img_lh = 0;
static uint32_t img_disp(void)
{
    const uint32_t p = MEM(0x24758u + (pl_ext() ? 4u : 0u));
    return (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) ? MEM(p + 4u) : 0u;
}
static int img_mode_ok(void)
{
    if (!lf || !lv || LV_PAUSED || !display_is_on() || gui_menu_shown()) return 0;
    if (lv_dispsize == 1 && &overlay_og && overlay_og())
        return overlay_og() == 2; /* preview from RAM (5.8K / 5.7K 1.53 / 1x3 Full): its first frame; before the FIRE
                                   * check (1x3 Full from RAM has the 1x3 readout without FIRE) */
    if (lf->fire_mode((uint32_t)shamem_read(0xC0F06804u))) return lf->healthy();   /* 1x3 FIRE */
    /* 1x1 (a1); Centre (a1 not targeted) -> LV running is enough (otherwise only the 3.5 s fallback revealed) */
    if (lv_dispsize == 5) return (&overlay_a1_tgt && !overlay_a1_tgt()) ? 1 : lf->x5_geo(0, 0) != 0;
    return 1;   /* (5.8K: the first frame from RAM above - revealing earlier showed pink noise for ~3.5 s, measured) */
}
static void img_tick(uint32_t now)
{
    if (pl_shut || pl_pwr_ev || !xs_on || pl_on) { img_n = 0; img_ok_t = 0; return; }
    if (!img_mode_ok()) { img_n = 0; img_ok_t = 0; img_la = 0; return; }
    if (!img_ok_t) img_ok_t = now | 1u;
    const uint32_t a = img_disp(); if (!a) return;
    const volatile uint32_t *q = (const volatile uint32_t *)((a & 0x1FFFFFFFu) | 0x40000000u);
    uint32_t h = 2166136261u; for (uint32_t i = 0; i < 64u; i++) h = (h ^ q[i * 977u]) * 16777619u;
    if (img_la && (a != img_la || h != img_lh) && img_n < 1000u) img_n++;
    img_la = a; img_lh = h;
}
static int img_ready(void) { return img_n >= 3u; }
/* from rl_task (10x/s): keep the palette isolation; 1x1 hand-over to lvfix with a fallback; never leave a cover without an owner */
static void cov_tick(uint32_t now)
{
    if (pl_shut || pl_pwr_ev) return;
    cov_keep(); img_tick(now);   /* live image check */
    if (cov_ho_t) {   /* lvfix took over the black cover (a1 not live yet) -> its job; otherwise reveal ourselves after 800 ms */
        if (A1COVER()) { cov_ho_t = 0; cov_ho_lv++; }
        else if ((int32_t)(now - cov_ho_t) > 800) { cov_ho_t = 0; cov_ho_fb++; pl_lv_reveal(); }
    }
    /* e.g. the session ended before the reveal */
    if (cov_want && !xs_on && !pl_xs_style && !pl_on && !pl_req && !pl_xm_active && !pl_xm_restore && pl_xm_state == 0) {
        bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); cov_stop(); pl_lv_reveal(); cov_orph++; pl_wlog("PC1 cover without owner ⇒ shown");
    }
}
/* Canon Auto power off must not end a gallery / player session (measured: camera turned off while deleting many clips, 1 min setting).
 * Canon counts the requests (ROM FF208BC4: PROHIBIT count++, PERMIT count--) => exactly one of each, decided here from the session state,
 * incl. mode switches before / after playback. With Auto power off disabled nothing is requested (Canon's 30 min LV end stays as it is).
 * The power switch is not affected; after it pl_tick does not run. */
static int pl_apo_held = 0;
static void pl_apo_tick(void)
{
    const int ses = pl_on || pl_req || pl_xm_active || pl_xm_restore || pl_xm_state;
    if (ses && !pl_apo_held && auto_power_off_time) { powersave_prohibit(); pl_apo_held = 1; pl_wlog("APO zakaz (prehravac)"); }
    else if (!ses && pl_apo_held) { powersave_permit(); pl_apo_held = 0; pl_wlog("APO povoleno"); }
}
/* Lever moved to photo with the gallery / player open or opening: pl_tick does not run there, so everything the player holds is returned here
 * (lvfix rl_task, 10x/s). RAM / GUI only, no LV or HW step: the HW path is stopped by the lvfix LV-end hook, the session task frees the memory
 * and the GUI by itself (PL_FOTO), RAW video comes back in pl_step after the return to movie. The Auto power off request must be returned too,
 * otherwise the camera would never turn itself off in photo mode; back in movie mode pl_apo_tick decides again. */
static void pl_photo(void)
{
    if (pl_pwr_ev || pl_shut) return;
    if (pl_apo_held) { powersave_permit(); pl_apo_held = 0; }
    if (pl_on) { if (!ps->photo) ps->photo = (uint32_t)get_ms_clock() | 1u; pl_quit = 1; pl_del_stop = 1; return; }
    if (pl_xm_state == 1) return;   /* the mode switch task ends by itself */
    pl_req = 0; pl_req_key = 0; pl_xm_state = 0; pl_xm_restore = 0; pl_xm_want = 0; pl_xm_169 = 0; pl_xm_dark = 0;
    if (pl_xm_active) { crop_mood_play(0); pl_xm_active = 0; }   /* setting only (crop_rec changes nothing in photo mode) */
    if (pl_raw_carry) { pl_raw_carry = 0; pl_raw_after = 1; }
    if (PH_HOLD) ph_hold(0);
    if (xs_on) { xs_stop(1); pl_clear = 0; }
    else if (cov_want || pl_clear) { pl_clear = 0; bmp_fill(COLOR_EMPTY, 0, 0, 720, 480); cov_stop(); pl_lv_reveal(); }
}
static void pl_tick(uint32_t now) { if (pl_pwr_ev) return; pl_tick_ph = 1; pl_apo_tick(); pl_gd_guard(now); cov_tick(now); sd_watchdog(now); pl_step(now);
                                    /* nothing after the power switch (not even drawing) */
                                    /* called from lvfix rl_task (10x/s); lvtest: test tick */
                                    pl_tick_ph = 2;
                                    pl_draw(now);
                                    pl_push_tick();
                                    pl_tick_ph = 3;
                                    if (pl_ttick) pl_ttick(now);
                                    pl_tick_ph = 0;
                                    pl_tick_t = (uint32_t)get_ms_clock() | 1u;
                                    if (pl_streaming) lvplay_rly[0]++;
}
static struct lvfix_client pl_client = {   /* .log is set later in pl_mem_once */
    .tick = pl_tick, .release = pl_gui_release, .shutdown = pl_shutdown_now, .power = pl_power, .photo = pl_photo,
    .log_cap = PL_LOG_SZ, .log_len = &ser_sn, .log_flush = ser_flush,
};
static unsigned int lvplay_init(void)
{
    if (!is_camera("5D3", "1.2.3")) { printf("lvplay: only for 5D3 1.2.3 => disabled\n"); return 1; }   /* decoder / LV modes are for 5D3 1.2.3 only */
    lf =&lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    if (lf) { ps = lf->ps; lf->set_client(&pl_client); }
    else printf("lvplay: lvfix missing (or other API version) => player inactive\n");
    return 0;
}

MODULE_CONFIGS_START()
    MODULE_CONFIG(pl_playbtn)   /* PLAY button starts the player */
    MODULE_CONFIG(pl_hdmi)      /* HDMI output of the player */
    MODULE_CONFIG(pl_mute)      /* mute */
MODULE_CONFIGS_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_VSYNC_SETPARAM, pl_push_setparam, 0)   /* ISO push for 12-bit clips, synchronous (evfSetParamInterrupt) */
    MODULE_CBR(CBR_KEYPRESS_RAW, pl_keypress_raw, 0)   /* BEFORE CBR_KEYPRESS (that one swallows untranslated codes as 0) */
    MODULE_CBR(CBR_KEYPRESS, pl_keypress, 0)
MODULE_CBRS_END()

MODULE_INFO_START()
    MODULE_INIT(lvplay_init)
    /* no own deinit - lvfix calls the shutdown (cl->shutdown) */
MODULE_INFO_END()
