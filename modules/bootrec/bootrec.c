/* bootrec - boot recorder (recon): what the LCD shows during the first seconds after power-on.
 *
 * Runs in the release set (no debug kit), so the start keeps the timing users see. From module init until 8 s after the intro screen
 * ends (cap 30 s) a low-priority task samples every 40 ms, read only (RAM, no hook, no MMIO, no patch):
 *   - the displayed LCD buffer (Canon display struct, 5D3 1.2.3): address (a new buffer = a new frame), mean luma and the number of
 *     magenta points out of the same 12 x 16 grid the debug kit uses (U >= 20 and V >= 30, int8 chroma; >= 8 points = magenta sample),
 *   - lvfix: screen owner / composed bits (overlay_bl2), preview from RAM state (overlay_og), intro over (lvfix_bs_over), external output,
 *   - crop_rec: effective preset and the applied 1x3 Full from RAM flag, LiveView / pause / menu / display state.
 * Nothing is drawn or written while sampling. Afterwards one block is appended to ML/LOGS/BOOTREC.TXT through the lvfix card-write gate
 * (no write during REC, nothing after a power-switch event) and a short "saved" note is drawn. A power-switch event stops everything at once.
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include <module.h>
#include <dryos.h>
#include <bmp.h>
#include <property.h>
#include <propvalues.h>
#include <fio-ml.h>
#include <menu.h>
#include <mem.h>
#include <tasks.h>
#include <version.h>
#include <string.h>
#include "../lvfix/lvfix_api.h"

extern int overlay_bl2(void) __attribute__((weak));        /* lvfix: [0] composed [1] transition cover [2] other cover (intro, Applying, player) [3] black a1c / r0 [4] normal zoom [8..11] target */
extern int overlay_og(void) __attribute__((weak));         /* lvfix: 0 no preview from RAM, 1 will come (1st frame not done), 2 first frame done / FAULT */
extern int lvfix_bs_over(void) __attribute__((weak));   /* lvfix: the intro screen is over */
extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;   /* lvfix: first power-switch event seen */
extern volatile uint32_t __attribute__((weak)) lvfix_ext;      /* lvfix: external output bits */
extern volatile int __attribute__((weak)) crop_ram13_lv;       /* crop_rec: applied 1x3 Full from RAM */
extern int __attribute__((weak)) crop_preset_index;            /* crop_rec: effective preset */
extern int display_is_on();

#define BR_LOG     "ML/LOGS/BOOTREC.TXT"
#define BR_PERIOD  40u
#define BR_N       760                /* 30 s / 40 ms + margin */
#define BR_AFTER   8000u              /* keep sampling this long after the intro ends */
#define BR_CAP     30000u             /* from module init */
#define BR_MU      20
#define BR_MV      30
#define BR_MG      8u                 /* magenta sample: >= 8 of 192 points */

struct br_s { uint32_t t, a; uint16_t bl2; uint8_t mg, y, fl, ext, cpi, r13; };   /* fl: [0] intro over [1..2] overlay_og [3] lv [4] paused [5] display on [6] menu */
static struct br_s br_s[BR_N];
static int br_n = 0;
static uint32_t br_t0 = 0, br_tover = 0, br_tend = 0;
static volatile int br_stop = 0;
static const struct lvfix_api *br_lf = 0;

static int br_pwr(void) { return ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev); }
static uint32_t br_disp(void) { const uint32_t p = MEM(0x24758u + (hdmi_code >= 5 ? 4u : 0u)); return p ? MEM(p + 4u) : 0u; }   /* displayed buffer (5D3 1.2.3) */

static void br_sample(uint32_t now)
{
    struct br_s *s = &br_s[br_n];
    memset(s, 0, sizeof(*s));
    s->t = now;
    const int over = &lvfix_bs_over ? lvfix_bs_over() : 1, og = &overlay_og ? overlay_og() : 0, don = display_is_on() ? 1 : 0;
    s->bl2 = &overlay_bl2 ? (uint16_t)overlay_bl2() : 0xFFFFu;
    s->fl = (uint8_t)((over ? 1 : 0) | ((og & 3) << 1) | (lv ? 8 : 0) | (LV_PAUSED ? 16 : 0) | (don << 5) | (gui_menu_shown() ? 64 : 0));
    s->ext = &lvfix_ext ? (uint8_t)lvfix_ext : 0xFFu;
    s->cpi = &crop_preset_index ? (uint8_t)crop_preset_index : 0xFFu;
    s->r13 = &crop_ram13_lv ? (uint8_t)crop_ram13_lv : 0xFFu;
    const uint32_t a = br_disp();
    s->a = a;
    if (!a || !don || hdmi_code >= 5) { s->mg = 0xFFu; return; }   /* grid is for the 720 px LCD buffer */
    const volatile uint32_t *p = (const volatile uint32_t *)(a | 0x40000000u);
    uint32_t mg = 0, ys = 0;
    for (uint32_t y = 0; y < 12u; y++)
        for (uint32_t x = 0; x < 16u; x++) {
            const uint32_t w = p[(20u + 40u * y) * 360u + 11u + 22u * x];   /* UYVY word: U | Y0 << 8 | V << 16 | Y1 << 24 */
            ys += ((w >> 8) & 0xFFu) + (w >> 24);
            if ((int8_t)(w & 0xFFu) >= BR_MU && (int8_t)((w >> 16) & 0xFFu) >= BR_MV) mg++;
        }
    s->mg = (uint8_t)mg; s->y = (uint8_t)(ys / 384u);
}

/* The whole block is composed in memory first, then written with one open / write / close (a power-switch event is checked right before
 * the open; the write itself takes tens of ms). */
static char *br_out = 0; static int br_ol = 0, br_ocap = 0;
static void br_line(const char *l) { const int n = strlen(l); if (br_out && br_ol + n <= br_ocap) { memcpy(br_out + br_ol, l, n); br_ol += n; } }

static void br_write(void)
{
    if (br_pwr() || !br_lf || !br_lf->fio_ok()) return;
    br_ocap = 2048 + br_n * 48; br_ol = 0;
    br_out = fio_malloc(br_ocap);
    if (!br_out) return;
    char l[420];
    /* summary from the samples; covered = any cover bit of overlay_bl2 (without lvfix: the intro is not over) */
    int i_lv = -1, i_og1 = -1, i_og2 = -1, i_over = -1, i_ky = -1, umg = 0, umg_og2 = 0, umg_og01 = 0, cmg = 0, ky_eps = 0, frames_u = 0, unc = 0;
    uint32_t umg_t0 = 0, umg_t1 = 0, pa = 0; int pky = 0;
    for (int i = 0; i < br_n; i++) {
        const struct br_s *s = &br_s[i];
        const int og = (s->fl >> 1) & 3, ky = (s->bl2 != 0xFFFFu) && (s->bl2 & 2), cov = (s->bl2 == 0xFFFFu) ? !(s->fl & 1) : (s->bl2 & 0xE) != 0;
        if (i_lv < 0 && (s->fl & 8)) i_lv = i;
        if (i_og1 < 0 && og == 1) i_og1 = i;
        if (i_og2 < 0 && og == 2) i_og2 = i;
        if (i_over < 0 && (s->fl & 1)) i_over = i;
        if (ky && !pky) { ky_eps++; if (i_ky < 0 && i_over >= 0) i_ky = i; }
        pky = ky;
        const int m = s->mg != 0xFFu && s->mg >= BR_MG;
        if (m && cov) cmg++;
        if (!cov && i_over >= 0 && i >= i_over) {
            if (s->a != pa) frames_u++;
            if (s->bl2 != 0xFFFFu && !(s->bl2 & 1)) unc++;
            if (m) { umg++; if (!umg_t0) umg_t0 = s->t; umg_t1 = s->t; if (og == 2) umg_og2++; else umg_og01++; }
        }
        pa = s->a;
    }
    /* mode from the Crop mood menu (read once, after sampling) */
    static const char *const q[][2] = { { "Movie", "Crop mood" }, { "Crop mood", "Resolution" }, { "Crop mood", "Aspect ratio" }, { "Crop mood", "Frame rate" }, { "Crop mood", "Preview" } };
    char mode[200]; int mk = 0; mode[0] = 0;
    for (int i = 0; i < (int)COUNT(q) && mk < (int)sizeof(mode) - 1; i++) {
        struct menu_display_info info; memset(&info, 0, sizeof(info));
        const char *v = menu_get_str_value_from_script(q[i][0], q[i][1], &info);
        mk += snprintf(mode + mk, sizeof(mode) - mk, "%s%s", i ? " | " : "", v ? v : "-");
    }
    for (char *c = mode; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
#define T(i) ((i) >= 0 ? (int)br_s[i].t : -1)
    struct tm tm; LoadCalendarFromRTC(&tm);
    snprintf(l, sizeof(l), "=== BOOTREC v2 | RTC %02d.%02d. %02d:%02d:%02d | %s %s | lvfix %d crop_rec %d | init %d ms, samples %d (%d ms), end %d ms ===\n",
             tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min, tm.tm_sec, build_version, build_id, &lvfix_bs_over ? 1 : 0, &crop_preset_index ? 1 : 0,
             (int)br_t0, br_n, (int)BR_PERIOD, (int)br_tend);   /* 13 conversions = 13 arguments */
    br_line(l);
    snprintf(l, sizeof(l), "SUMMARY lv %d | og 1 at %d, og 2 at %d | intro over %d | 1st cover after intro %d, cover episodes %d | after intro uncovered: new buffers %d, magenta samples %d (og2 %d, og0/1 %d) %d..%d ms, not composed %d | magenta under a cover %d\n",
             T(i_lv), T(i_og1), T(i_og2), T(i_over), T(i_ky), ky_eps, frames_u, umg, umg_og2, umg_og01, (int)umg_t0, (int)umg_t1, unc, cmg);   /* 14 conversions = 14 arguments */
    br_line(l);
    snprintf(l, sizeof(l), "MODE %s\n", mode);   /* Crop mood | Resolution | Aspect ratio | Frame rate | Preview */
    br_line(l);
    if (br_n) {
        const struct br_s *s = &br_s[br_n - 1];
        snprintf(l, sizeof(l), "CONFIG at end: preset %d ram13 %d ext %x hdmi_code %d fps %d bl2 %x\n", (int)s->cpi, (int)s->r13, (unsigned)s->ext, hdmi_code, video_mode_fps, (unsigned)s->bl2);   /* 6 = 6 */
        br_line(l);
    }
    br_line("t_ms disp_addr bl2 fl mg y ext cpi r13\n");
    for (int i = 0; i < br_n; i++) {
        const struct br_s *s = &br_s[i];
        snprintf(l, sizeof(l), "%d %x %x %x %d %d %x %d %d\n", (int)s->t, (unsigned)s->a, (unsigned)s->bl2, (unsigned)s->fl, (int)s->mg, (int)s->y, (unsigned)s->ext, (int)s->cpi, (int)s->r13);   /* 9 = 9 */
        br_line(l);
    }
#undef T
    int ok = 0;
    if (!br_pwr() && br_lf->fio_ok()) {
        FILE *f = FIO_CreateFileOrAppend(BR_LOG);
        if (f) { ok = FIO_WriteFile(f, br_out, br_ol) == br_ol; FIO_CloseFile(f); }
    }
    fio_free(br_out); br_out = 0;
    if (ok && !br_pwr() && lv && !gui_menu_shown()) {
        snprintf(l, sizeof(l), "BOOTREC saved (%d samples) - you can switch off ", br_n);
        bmp_printf(FONT(FONT_MED, COLOR_GREEN1, COLOR_BLACK), 10, 60, "%s", l);
    }
}

static void br_task(void *unused)
{
    br_t0 = (uint32_t)get_ms_clock();
    br_lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    while (!br_stop) {
        if (br_pwr()) return;   /* nothing after the power switch */
        const uint32_t now = (uint32_t)get_ms_clock();
        if (br_n < BR_N) { br_sample(now); br_n++; }
        if (!br_tover && br_n && (br_s[br_n - 1].fl & 1)) br_tover = now;
        if ((br_tover && now - br_tover >= BR_AFTER) || now - br_t0 >= BR_CAP || br_n >= BR_N) { br_tend = now; break; }
        msleep(BR_PERIOD);
    }
    if (!br_stop && !br_pwr()) br_write();
}

static unsigned int br_init(void)
{
    if (!is_camera("5D3", "1.2.3")) return 0;   /* display struct address is for 5D3 1.2.3 */
    task_create("bootrec", 0x1e, 0x1000, br_task, 0);
    return 0;
}
static unsigned int br_deinit(void) { br_stop = 1; return 0; }

MODULE_INFO_START()
    MODULE_INIT(br_init)
    MODULE_DEINIT(br_deinit)
MODULE_INFO_END()
