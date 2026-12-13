/* rbench - REC benchmark for A/B comparisons between 5D3 builds.
 *
 * Records N clips in the CURRENT mode (set by the user in the menu), each until mlv_lite stops by itself
 * (buffer full) or until a time cap, and measures per clip: frames, length, frame size, the write rate,
 * the RAW buffer size (mlv_lite slots) and the time mlv_lite needs to flush the buffer after the stop.
 *
 * Portable on purpose: it uses only the core API and the mlv_rec callback interface (STARTING / STARTED /
 * STOPPING / STOPPED, mlv_rec_get_slot_info), which mlv_lite provides in every build with module API 7.0,
 * so the same binary runs on other builds of the same camera (no dependency on our other modules).
 *
 * Nothing is drawn or written while recording (no load on the recording path): during REC the task only
 * reads RECORDING every 50 ms. Frames and sizes come from the clip on the CF card (block headers only,
 * after the recording finished); the SD part of a spanned clip is never read - its share is estimated from
 * the frame numbers missing on CF. Results: ML/LOGS/RBENCH.CSV (one line per clip) + ML/LOGS/RBENCH.TXT.
 * No config file (settings are not saved), nothing after a power-switch event.
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <bmp.h>
#include <property.h>
#include <propvalues.h>
#include <fio-ml.h>
#include <shoot.h>
#include <battery.h>
#include <timer.h>
#include <version.h>
#include <string.h>
#include <raw.h>
#include "../mlv_rec/mlv.h"
#include "../mlv_rec/mlv_rec_interface.h"

extern void __attribute__((weak)) mlv_rec_get_slot_info(int32_t slot, uint32_t *size, void **address);   /* mlv_lite */
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;   /* present in builds that track the power switch themselves */

#define RB_LOG_CSV "ML/LOGS/RBENCH.CSV"
#define RB_LOG_TXT "ML/LOGS/RBENCH.TXT"

static int rb_clips = 2;                 /* clips per run */
static int rb_cap_i = 1;                 /* time cap index */
static int rb_pause_i = 1;               /* pause between clips index */
static int rb_settle_i = 1;              /* LV settle before a clip index */
static const int rb_cap_s[] = { 30, 60, 90, 120, 180 };
static const int rb_pause_s[] = { 5, 10, 20, 30 };
static const int rb_settle_s[] = { 3, 5, 10 };

static volatile int rb_run = 0, rb_abort = 0, rb_series = 0;
static char rb_msg[96] = "idle";
static char rb_last[96] = "-";

/* mlv_rec events (called from mlv_lite tasks: only timestamps + slot count) */
static volatile uint32_t rb_t_sting = 0, rb_t_sted = 0, rb_t_sping = 0, rb_t_sped = 0;
static volatile uint32_t rb_nslots = 0, rb_slotsz = 0, rb_bufkb = 0;
static void rb_count_slots(void)
{
    if (!&mlv_rec_get_slot_info) return;
    uint32_t n = 0, sz0 = 0, kb = 0;
    for (int i = 0; i < 1023; i++) {
        uint32_t s = 0; void *a = 0;
        mlv_rec_get_slot_info(i, &s, &a);
        if (!s || !a) break;
        n++; kb += s >> 10; if (!sz0) sz0 = s;
    }
    if (n >= rb_nslots) { rb_nslots = n; rb_slotsz = sz0; rb_bufkb = kb; }
}
static void rb_cbr(uint32_t event, void *ctx, mlv_hdr_t *hdr)
{
    const uint32_t t = (uint32_t)get_ms_clock() | 1u;
    if (event & MLV_REC_EVENT_STARTING) { rb_t_sting = t; rb_count_slots(); }
    if (event & MLV_REC_EVENT_STARTED)  { rb_t_sted = t; rb_count_slots(); }
    if (event & MLV_REC_EVENT_STOPPING) rb_t_sping = t;
    if (event & MLV_REC_EVENT_STOPPED)  rb_t_sped = t;
}

static int rb_io_ok(void) { return !ml_shutdown_requested && !(&lvfix_pwr_ev && lvfix_pwr_ev); }

/* ---- clip on CF: newest .MLV in A:/DCIM/<dir>/ ---- */
static char rb_dir[32], rb_base[16];
static uint32_t rb_newest(char *dir_out, char *name_out, uint32_t *ts_out)   /* returns the timestamp of the newest .MLV (0 = none) */
{
    static struct fio_file fd, ff;
    uint32_t best = 0; dir_out[0] = 0; name_out[0] = 0;
    struct fio_dirent *d = FIO_FindFirstEx("A:/DCIM/", &fd);
    if (IS_ERROR(d)) return 0;
    do {
        if (!(fd.mode & 0x10) || fd.name[0] == '.') continue;
        char dir[32]; snprintf(dir, sizeof(dir), "A:/DCIM/%s/", fd.name);
        struct fio_dirent *e = FIO_FindFirstEx(dir, &ff);
        if (IS_ERROR(e)) continue;
        do {
            const int l = strlen(ff.name);
            if (l < 5 || l > 12 || strcmp(ff.name + l - 4, ".MLV")) continue;
            if (ff.timestamp > best || (ff.timestamp == best && strcmp(ff.name, name_out) > 0)) {
                best = ff.timestamp; snprintf(dir_out, 32, "%s", dir); snprintf(name_out, 16, "%s", ff.name);
            }
        } while (FIO_FindNextEx(e, &ff) == 0);
        FIO_FindClose(e);
    } while (FIO_FindNextEx(d, &fd) == 0);
    FIO_FindClose(d);
    if (ts_out) *ts_out = best;
    return best;
}

struct rb_parse {
    uint32_t files, blocks, vidf, audf, err, fnmin, fnmax, smin, smax, xres, yres, bpp, fpsx1000, vclass;
    uint64_t cfbytes, vpay, vblk, ts0, ts1;
};
static void rb_parse_file(const char *path, struct rb_parse *p)
{
    static uint8_t h[64] __attribute__((aligned(64)));
    uint32_t fsz = 0;
    if (FIO_GetFileSize(path, &fsz) || !fsz) { p->err |= 1; return; }
    FILE *f = FIO_OpenFile(path, O_RDONLY | O_SYNC);
    if (!f) { p->err |= 1; return; }
    p->files++; p->cfbytes += fsz;
    uint64_t off = 0;
    while (off + 16u <= fsz && p->blocks < 60000u) {
        if (FIO_SeekSkipFile(f, (int64_t)off, SEEK_SET) != (int64_t)off || FIO_ReadFile(f, h, 32) != 32) { p->err |= 2; break; }
        const uint32_t bs = *(uint32_t *)(h + 4);
        if (bs < 16u || (off + bs > fsz && memcmp(h, "NULL", 4))) { p->err |= 4; break; }   /* truncated / broken chain */
        p->blocks++;
        if (!memcmp(h, "VIDF", 4) && bs >= 32u) {
            const mlv_vidf_hdr_t *v = (const mlv_vidf_hdr_t *)h;
            const uint32_t pay = bs >= 32u + v->frameSpace ? bs - 32u - v->frameSpace : 0u;
            if (!p->vidf || v->frameNumber < p->fnmin) p->fnmin = v->frameNumber;
            if (!p->vidf || v->frameNumber > p->fnmax) p->fnmax = v->frameNumber;
            if (!p->vidf || pay < p->smin) p->smin = pay;
            if (pay > p->smax) p->smax = pay;
            if (!p->vidf || v->timestamp < p->ts0) p->ts0 = v->timestamp;
            if (v->timestamp > p->ts1) p->ts1 = v->timestamp;
            p->vidf++; p->vpay += pay; p->vblk += bs;
        }
        else if (!memcmp(h, "AUDF", 4)) p->audf++;
        else if ((!memcmp(h, "MLVI", 4) || !memcmp(h, "RAWI", 4)) && bs >= 52u) {
            if (FIO_SeekSkipFile(f, (int64_t)off, SEEK_SET) == (int64_t)off && FIO_ReadFile(f, h, 64) == 64) {
                if (h[0] == 'M') {
                    const mlv_file_hdr_t *m = (const mlv_file_hdr_t *)h;
                    if (m->sourceFpsDenom) p->fpsx1000 = (uint32_t)((uint64_t)m->sourceFpsNom * 1000u / m->sourceFpsDenom);
                    p->vclass = m->videoClass;
                } else {
                    p->xres = *(uint16_t *)(h + 16); p->yres = *(uint16_t *)(h + 18); p->bpp = *(uint32_t *)(h + 44);   /* RAWI: xRes, yRes, raw_info.bits_per_pixel */
                }
            }
        }
        off += bs;
    }
    FIO_CloseFile(f);
}
static void rb_parse_clip(struct rb_parse *p)   /* all CF chunks of the clip: <base>.MLV + <base>.Mnn on A: */
{
    static struct fio_file ff;
    memset(p, 0, sizeof(*p));
    char path[64];
    snprintf(path, sizeof(path), "%s%s", rb_dir, rb_base);
    rb_parse_file(path, p);
    const int bl = strlen(rb_base) - 4;   /* base without ".MLV" */
    if (bl <= 0) return;
    struct fio_dirent *e = FIO_FindFirstEx(rb_dir, &ff);
    if (IS_ERROR(e)) return;
    do {
        const int l = strlen(ff.name);
        if (l != bl + 4 || strncmp(ff.name, rb_base, bl) || ff.name[bl] != '.' || ff.name[bl + 1] != 'M' || ff.name[bl + 2] < '0' || ff.name[bl + 2] > '9') continue;
        snprintf(path, sizeof(path), "%s%s", rb_dir, ff.name);
        rb_parse_file(path, p);
    } while (FIO_FindNextEx(e, &ff) == 0);
    FIO_FindClose(e);
}

/* ---- mode description from the menus of either build (empty when the entry does not exist) ---- */
static void rb_menu_str(const char *menu, const char *entry, char *out, int n)
{
    struct menu_display_info info;
    memset(&info, 0, sizeof(info));
    out[0] = 0;
    char *s = menu_get_str_value_from_script(menu, entry, &info);
    if (s) snprintf(out, n, "%s", s);
    for (char *c = out; *c; c++) if (*c == ';' || *c == '\n' || *c == '\r') *c = ' ';   /* CSV separator */
}
static char rb_mode[320];
static void rb_mode_read(void)
{
    static const char *const q[][2] = {
        { "Movie", "Crop mood" }, { "Crop mood", "Resolution" }, { "Crop mood", "Aspect ratio" }, { "Crop mood", "Bit depth" }, { "Crop mood", "Preview" },
        { "Movie", "Presets" }, { "Movie", "Ratio" }, { "Movie", "Bitdepth" },
        { "Movie", "RAW video" }, { "RAW video", "Resolution" }, { "RAW video", "Aspect ratio" }, { "RAW video", "Data format" },
        { "RAW video", "Smaller files" }, { "RAW video", "Preview" }, { "RAW video", "Card Spanning" }, { "Overlay", "Global Draw" },
    };
    int k = 0; rb_mode[0] = 0;
    for (int i = 0; i < (int)COUNT(q); i++) {
        char v[40]; rb_menu_str(q[i][0], q[i][1], v, sizeof(v));
        k += snprintf(rb_mode + k, sizeof(rb_mode) - k, "%s;", v);
        if (k >= (int)sizeof(rb_mode) - 1) break;
    }
}

/* ---- output ---- */
static void rb_append(const char *file, const char *line)
{
    if (!rb_io_ok()) return;
    FILE *f = FIO_CreateFileOrAppend(file);
    if (!f) return;
    FIO_WriteFile(f, (void *)line, strlen(line));
    FIO_CloseFile(f);
}
static void rb_csv_header(void)
{
    uint32_t sz = 0;
    if (!FIO_GetFileSize(RB_LOG_CSV, &sz) && sz) return;
    rb_append(RB_LOG_CSV, "series;clip;build_version;build_id;ours;clip_name;stop;cap_s;rec_wall_ms;dur_ms;frames;frames_cf;cf_files;"
                          "xres;yres;bpp;fps_x1000;vclass;frame_avg_B;frame_min_B;frame_max_B;cf_kB;total_kB_est;"
                          "write_window_ms;write_MBs_x10;need_MBs_x10;cf_MBs_x10;flush_ms;slots;slot_B;buffer_kB;buffer_frames;"
                          "audf;parse_err;battery;temp;"
                          "cm;cm_res;cm_ar;cm_bits;cm_prev;presets;ratio;bitdepth;raw;raw_res;raw_ar;data_format;smaller;raw_prev;spanning;gd;\n");
}

static void rb_draw(const char *s, int color)
{
    if (!rb_io_ok() || RECORDING || gui_menu_shown() || !lv) return;
    bmp_printf(FONT(FONT_MED, color, COLOR_BLACK), 10, 60, "RBENCH %s", s);
}
static void rb_status(int color, const char *s) { snprintf(rb_msg, sizeof(rb_msg), "%s", s); rb_draw(rb_msg, color); }

static int rb_wait(uint32_t ms)   /* 0 = abort / power switch */
{
    for (uint32_t t = 0; t < ms; t += 50) { if (rb_abort || !rb_io_ok()) return 0; msleep(50); }
    return 1;
}
static int rb_lv_ready(void) { return lv && !LV_PAUSED && is_movie_mode() && !gui_menu_shown() && !RECORDING; }

/* one clip; 0 = stop the series */
static int rb_clip(int clip)
{
    char s[96];
    /* LV calm, menu closed */
    for (int t = 0; !rb_lv_ready(); t += 100) {
        if (rb_abort || !rb_io_ok() || t > 120000) return 0;
        msleep(100);
    }
    for (int left = rb_settle_s[rb_settle_i]; left > 0; left--) {
        snprintf(s, sizeof(s), "clip %d/%d: settle %d s   ", clip, rb_clips, left); rb_status(COLOR_YELLOW, s);
        if (!rb_wait(1000)) return 0;
        if (!rb_lv_ready()) left = rb_settle_s[rb_settle_i] + 1;   /* restart the settle time */
    }
    rb_mode_read();
    char d0[32], n0[16]; uint32_t ts0 = 0; rb_newest(d0, n0, &ts0);
    const int bat = GetBatteryLevel(), temp = efic_temp;
    rb_t_sting = rb_t_sted = rb_t_sping = rb_t_sped = 0; rb_nslots = rb_slotsz = rb_bufkb = 0;
    snprintf(s, sizeof(s), "clip %d/%d: REC (no drawing until it stops)   ", clip, rb_clips); rb_status(COLOR_YELLOW, s);
    msleep(300);

    schedule_movie_start();
    for (int t = 0; t < 10000 && !RECORDING; t += 50) { if (!rb_io_ok()) return 0; msleep(50); }
    if (!RECORDING) { rb_status(COLOR_RED, "REC did not start (RAW video ON? card?) - STOP   "); return 0; }
    const uint32_t t_on = (uint32_t)get_ms_clock();
    const uint32_t cap = (uint32_t)rb_cap_s[rb_cap_i] * 1000u;
    uint32_t t_req = 0;   /* our stop request (cap / abort) */
    /* RECORDING drops right after mlv_lite's STOPPING (before the buffer is flushed); no REC key after STOPPING
     * (a REC key while mlv_lite is finishing could reach Canon = H.264) */
    while (RECORDING) {
        if (!rb_io_ok()) return 0;   /* power switch: nothing more */
        const uint32_t now = (uint32_t)get_ms_clock();
        if (!t_req && !rb_t_sping && (rb_abort || now - t_on >= cap)) { t_req = now | 1u; schedule_movie_end(); }
        if (t_req && now - t_req > 15000u) break;
        msleep(50);
    }
    const uint32_t t_off = (uint32_t)get_ms_clock();
    const char *stop = !rb_t_sping ? "NOEV" : (!t_req || (int32_t)(t_req - rb_t_sping) > 0) ? "SELF" : rb_abort ? "ABORT" : "CAP";
    for (int t = 0; t < 120000 && !rb_t_sped; t += 100) { if (!rb_io_ok()) return 0; msleep(100); }   /* flush of the buffer */
    if (!rb_wait(1500)) return 0;

    snprintf(s, sizeof(s), "clip %d/%d: reading the clip (CF headers)   ", clip, rb_clips); rb_status(COLOR_YELLOW, s);
    uint32_t ts1 = 0; rb_newest(rb_dir, rb_base, &ts1);
    static struct rb_parse p;
    const int fresh = rb_base[0] && (ts1 != ts0 || strcmp(rb_base, n0));
    if (fresh) rb_parse_clip(&p); else memset(&p, 0, sizeof(p));

    /* derived values (integers; x10 = one decimal) */
    const uint32_t frames = p.vidf ? p.fnmax + 1u : 0u;
    const uint32_t favg = p.vidf ? (uint32_t)(p.vpay / p.vidf) : 0u, fblk = p.vidf ? (uint32_t)(p.vblk / p.vidf) : 0u;
    const uint32_t dur = p.vidf > 1u ? (uint32_t)((p.ts1 - p.ts0) / 1000u) + (p.fpsx1000 ? 1000000u / p.fpsx1000 : 0u) : 0u;
    const uint64_t tot = p.cfbytes + (uint64_t)(frames > p.vidf ? frames - p.vidf : 0u) * fblk;
    const uint32_t win = (rb_t_sped && rb_t_sted && rb_t_sped > rb_t_sted) ? rb_t_sped - rb_t_sted : 0u;
    const uint32_t wr = win ? (uint32_t)(tot * 10u * 1000u / win / 1048576u) : 0u;
    const uint32_t cfr = win ? (uint32_t)(p.cfbytes * 10u * 1000u / win / 1048576u) : 0u;
    const uint32_t need = (uint32_t)((uint64_t)fblk * p.fpsx1000 * 10u / 1000u / 1048576u);
    const uint32_t flush = (rb_t_sped && rb_t_sping && rb_t_sped > rb_t_sping) ? rb_t_sped - rb_t_sping : 0u;
    const uint32_t bfr = fblk ? (uint32_t)((uint64_t)rb_bufkb * 1024u / fblk) : 0u;
    const int ours = &lvfix_pwr_ev ? 1 : 0;

    static char line[900];
    char bv[24], bi[24]; snprintf(bv, sizeof(bv), "%s", build_version); snprintf(bi, sizeof(bi), "%s", build_id);
    for (char *c = bi; *c; c++) if (*c == ';' || *c == '\n') *c = ' ';
    snprintf(line, sizeof(line), "%d;%d;%s;%s;%d;%s;%s;%d;%d;%d;%d;%d;%d;"
                                 "%d;%d;%d;%d;%d;%d;%d;%d;%d;%d;"
                                 "%d;%d;%d;%d;%d;%d;%d;%d;%d;"
                                 "%d;%d;%d;%d;%s\n",
             rb_series, clip, bv, bi, ours, fresh ? rb_base : "-", stop, rb_cap_s[rb_cap_i], (int)(t_off - t_on), (int)dur, (int)frames, (int)p.vidf, (int)p.files,
             (int)p.xres, (int)p.yres, (int)p.bpp, (int)p.fpsx1000, (int)p.vclass, (int)favg, (int)p.smin, (int)p.smax, (int)(p.cfbytes >> 10), (int)(tot >> 10),
             (int)win, (int)wr, (int)need, (int)cfr, (int)flush, (int)rb_nslots, (int)rb_slotsz, (int)rb_bufkb, (int)bfr, (int)p.audf,
             (int)p.err, bat, temp, rb_mode);   /* 37 conversions = 37 arguments; cf_bytes / total in kB */
    rb_append(RB_LOG_CSV, line);
    snprintf(rb_last, sizeof(rb_last), "%s %d.%d s %d fr %s, write %d.%d MB/s", stop, (int)(dur / 1000u), (int)(dur % 1000u / 100u), (int)frames,
             fresh ? rb_base : "no clip", (int)(wr / 10u), (int)(wr % 10u));
    snprintf(line, sizeof(line), "series %d clip %d/%d | %s | %dx%d %d b %d.%03d fps | frame %d B (%d..%d) | buffer %d slots %d kB = %d frames | flush %d ms | need %d.%d MB/s CF %d.%d | %s\n",
             rb_series, clip, rb_clips, rb_last, (int)p.xres, (int)p.yres, (int)p.bpp, (int)(p.fpsx1000 / 1000u), (int)(p.fpsx1000 % 1000u),
             (int)favg, (int)p.smin, (int)p.smax, (int)rb_nslots, (int)rb_bufkb, (int)bfr, (int)flush, (int)(need / 10u), (int)(need % 10u), (int)(cfr / 10u), (int)(cfr % 10u), rb_mode);
    rb_append(RB_LOG_TXT, line);
    snprintf(s, sizeof(s), "clip %d/%d: %s   ", clip, rb_clips, rb_last); rb_status(COLOR_GREEN1, s);
    return 1;
}

static void rb_task(void *unused)
{
    rb_series++;
    rb_csv_header();
    if (rb_io_ok()) {
        char l[200];
        snprintf(l, sizeof(l), "=== RBENCH v1 series %d | %s %s | clips %d, cap %d s, pause %d s, settle %d s ===\n",
                 rb_series, build_version, build_id, rb_clips, rb_cap_s[rb_cap_i], rb_pause_s[rb_pause_i], rb_settle_s[rb_settle_i]);
        rb_append(RB_LOG_TXT, l);
    }
    mlv_rec_register_cbr(MLV_REC_EVENT_STARTING | MLV_REC_EVENT_STARTED | MLV_REC_EVENT_STOPPING | MLV_REC_EVENT_STOPPED, rb_cbr, NULL);
    int ok = 1;
    for (int c = 1; c <= rb_clips && ok; c++) {
        ok = rb_clip(c);
        if (ok && c < rb_clips) {
            char s[64];
            for (int left = rb_pause_s[rb_pause_i]; left > 0 && ok; left--) {
                snprintf(s, sizeof(s), "pause %d s before clip %d   ", left, c + 1); rb_status(COLOR_YELLOW, s);
                ok = rb_wait(1000);
            }
        }
    }
    mlv_rec_unregister_cbr(rb_cbr);
    if (rb_io_ok()) {
        if (ok) rb_status(COLOR_GREEN1, "DONE - next mode, then Run again   ");
        else if (rb_abort) rb_status(COLOR_RED, "aborted   ");
    }
    rb_abort = 0; rb_run = 0;
}

static MENU_SELECT_FUNC(rb_run_select)
{
    if (rb_run) { rb_abort = 1; return; }
    if (RECORDING || !lv) return;
    rb_run = 1; rb_abort = 0;
    snprintf(rb_msg, sizeof(rb_msg), "close the menu to start");
    task_create("rbench_task", 0x1e, 0x1000, rb_task, 0);
}
static MENU_UPDATE_FUNC(rb_run_update)
{
    MENU_SET_VALUE(rb_run ? "running (SET = abort)" : "");
    MENU_SET_RINFO("%s", rb_msg);
    if (!lv) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Start LiveView in movie mode with RAW video ON.");
}
static MENU_UPDATE_FUNC(rb_last_update) { MENU_SET_VALUE("%s", rb_last); }

static struct menu_entry rb_menu[] = {
    {
        .name = "REC bench",
        .select = menu_open_submenu,
        .help = "Records clips in the current mode until the buffer is full (or a cap)",
        .help2 = "and logs frames, length and write rate to ML/LOGS/RBENCH.CSV.",
        .children = (struct menu_entry[]) {
            { .name = "Run", .select = rb_run_select, .update = rb_run_update, .icon_type = IT_ACTION,
              .help = "Start, then close the menu. Do not touch the camera until DONE.", .help2 = "SET again while running = abort after the current clip." },
            { .name = "Clips", .priv = &rb_clips, .min = 1, .max = 9, .help = "Clips per run (same mode)." },
            { .name = "Max length", .priv = &rb_cap_i, .max = 4, .choices = CHOICES("30 s", "60 s", "90 s", "120 s", "180 s"),
              .help = "A clip that does not stop by itself is stopped after this time." },
            { .name = "Pause", .priv = &rb_pause_i, .max = 3, .choices = CHOICES("5 s", "10 s", "20 s", "30 s"), .help = "Pause between clips." },
            { .name = "Settle", .priv = &rb_settle_i, .max = 2, .choices = CHOICES("3 s", "5 s", "10 s"), .help = "Calm LiveView before each clip." },
            { .name = "Last clip", .update = rb_last_update, .icon_type = IT_ALWAYS_ON, .help = "Result of the last clip (details in RBENCH.TXT)." },
            MENU_EOL,
        },
    },
};

static unsigned int rb_init(void) { menu_add("Debug", rb_menu, COUNT(rb_menu)); return 0; }
static unsigned int rb_deinit(void) { return 0; }

MODULE_INFO_START()
    MODULE_INIT(rb_init)
    MODULE_DEINIT(rb_deinit)
MODULE_INFO_END()
