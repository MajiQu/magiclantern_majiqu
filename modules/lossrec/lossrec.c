/* lossrec - loss recorder (recon): capture losses of the 1x3 Full preview from RAM (5.7K 2.46 reading) during a long LiveView.
 *
 * Report 21.12.2026 (release FX1112_REL, 5.7K): after a longer time in LV without REC, one pink "mosaic" frame now and then.
 * Known residue [M FX983]: the ch4 capture of a frame is still running at the next x1 STOP (first rows lost, odd = Bayer phase =>
 * pink frame); in the archived rings every lost frame had our START hook (C0F42000=1) 300..700 us late. This module runs in the
 * release set (no debug kit = the timing users see) and only reads:
 *   - the lvfix A3 ring (64 frames: ch4 rows at the x1 STOP, START hook / RD / ML slurp / completion times) every 480 ms, so every
 *     frame of the preview from RAM outside REC is judged: lost = ch4 still running at the next STOP with fewer than height - 32
 *     rows (the same rule as lvfix a3_c[2]),
 *   - every 40 ms the exposure of the LV frame (5D3 1.2.3: MEM(0x25F00) +0 shutter timer, +0xC ISO, +0xD aperture), the sensor
 *     temperature (efic_temp) and the magenta points of the displayed LCD buffer (the 12 x 16 grid of bootrec / the debug kit),
 *   - the cumulative lvfix counters (A3, OG14 PACK32, OG12 START list histograms, D2) once per block.
 * LR5 (21.12.2026, TSW): a chained DryOS dispatcher hook records every task switch (20-bit us timer, task id, ch4 address C0F04408)
 * into a 4096-entry ring; at the first TAIL / lost frame outside the start (and once 2 min after the start, baseline) the ring is frozen
 * and its last 250 ms go into the next block (LR4: the frame before a TAIL has a late ML slurp = CPU / bus contention; who runs?).
 * The hook only reads (timer, current_task, one EDMAC register) and passes through after the first power-switch event (it unhooks itself).
 * LR6 (21.12.2026, TSW + ISR): LR5 measured that in every TAIL frame (4/4) the Evf task (HEAD3 -> evfReadOutDone -> STOP list) got the
 * CPU 213-241 us later than in all 401 normal frames (G - 3483 +- 10 us, G = sensor stream start on the frame grid), so Canon's START
 * came late and the first 11-17 rows of the next frame were lost (k = lateness / 16.04 us +- 1 row in 4/4). Before Evf another task ran
 * (GuiMainTask, audio_common_task, tweak_task) although Evf (0x0F) has the top priority => an interrupt or a section with IRQs off held
 * it. LR6 also records every interrupt (DryOS pre_isr_hook / post_isr_hook, MEM 0x23D08 / 0x23D0C as lvfix A3I FX978: interrupt id,
 * entry and exit) into the same ring, ring 8192 entries, last 140 ms dumped. Both hooks pass through and unhook themselves at the first
 * power-switch event. Also logged per block: mlv_lite QREC1 (REC key blocked outside plain LV) and QLV1 (START/STOP passed to Canon
 * with its LiveView off, FX1112 + LR6).
 * LR7 (21.12.2026, KEYS): with LR6 START/STOP still did not resume LiveView after Canon ended it (30 min). A raw key hook (this module
 * loads before lvfix / lvplay / mlv_lite, so it sees every button event that reaches the modules) and a 40 ms state sample record into a
 * 64-entry ring: button code, ML fake press (core Force LiveView), lv / LV paused / ML menu / display / REC / movie, gui_state, Canon GUI
 * mode (MEM 0x26574), lvfix key lock, mlv_lite QREC / QLV counters. The hook only stores (no wait, no FIO) and passes every key. A KEYS
 * block is appended 3 s after the last entry (at most 10 per power-on), also with LiveView off.
 * LR8 (21.12.2026): core SSC1 (tskmon stack scan max 128 words per dispatch); TSW baseline dumps also every 5 min without an event,
 * so the IRQ-off gaps before livev_loprio_task / livev_hiprio_task can be counted without TAIL.
 * LR10 (29.12.2026, AUTO): once per power-on the module runs its own test, 20 s after the 1x3 preview from RAM is up and steady: 15 min
 * of LiveView at rest, 120 ISO changes (PROP_ISO, +-1 EV and larger, ~2 s apart, none within 3 s after a card write of this module),
 * one 10 s REC, the user's ISO back, a summary block. Leaving plain LV (menu, zoom, REC) restarts the running phase.
 * LR11 (30.12.2026): LR10 passed at rest (21 576 frames, 0 lost, 0 TAIL), but the 1st of 120 ISO changes lost one frame (START 13.9 ms late, 676 rows
 * missing; the same signature as on 28.12.) and the TSW ring was then held by a baseline dump. AUTO now starts with the ISO phase (400 changes, since RC5O 120, more
 * 800 -> 3200 steps) and the baseline dumps are off, so the task / interrupt ring is always recording when a frame is lost.
 * No other hook, no patch, no write to HW. Blocks are appended to ML/LOGS/LOSSREC.TXT through the lvfix card-write gate (not
 * during REC, nothing after a power-switch event): a summary 2 min after the start and then every 5 min (short green note for 5 s),
 * and a loss block 2 s after a detected loss (at most one per 20 s, no note), so the camera can be switched off at any time and
 * the data up to the last loss are on the card. 60 blocks at most. A power-switch event stops everything at once.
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
#include <raw.h>
#include <lens.h>
#include <shoot.h>
#include "../lvfix/lvfix_api.h"

extern void lvfix_a3_stat(uint32_t *o) __attribute__((weak));       /* lvfix: A3 counters, 20 words, cumulative since power-on */
extern uint32_t lvfix_a3_ring(uint16_t *o) __attribute__((weak));   /* lvfix: A3 ring 64 x 8 u16; returns the number of x1 STOPs written */
extern void lvfix_og14_stat(uint32_t *o) __attribute__((weak));     /* lvfix: PACK32 in our START hook, 10 words */
extern void lvfix_og12_stat(uint32_t *o) __attribute__((weak));     /* lvfix: START list times x loss, 78 words */
extern volatile uint32_t lvfix_bl1[10] __attribute__((weak));       /* lvfix: raw LV on screen without a cover ([0] ticks [1] episodes [2] longest [3] cause [4] causes) */
extern volatile uint32_t lvfix_mc1[4] __attribute__((weak));        /* lvfix: menu closed under the cover */
extern volatile uint32_t lvfix_hfb[4] __attribute__((weak));   /* flat H tables: requests, builds in ctl_task, longest build us, refused during REC */
extern volatile uint32_t lvfix_zr2[4] __attribute__((weak));        /* lvfix: zoom return under the cover */
extern volatile uint32_t lvfix_og2dbc[12] __attribute__((weak));    /* lvfix: D2 double buffer counters */
extern volatile uint32_t mlvl_qrec[3] __attribute__((weak));        /* mlv_lite QREC1: REC blocked outside plain LV ([0] count [1] state [2] ms) */
extern volatile uint32_t mlvl_qlv[3] __attribute__((weak));         /* mlv_lite QLV1: START/STOP passed with Canon's LV off ([0] count [1] state [2] ms) */
extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));
extern volatile uint32_t __attribute__((weak)) lvfix_pwr_ev;        /* lvfix: first power-switch event seen */
extern volatile int __attribute__((weak)) crop_ram13_lv;            /* crop_rec: applied 1x3 Full from RAM */
extern int __attribute__((weak)) crop_preset_index;                 /* crop_rec: effective preset */
extern int display_is_on();
extern int overlay_keylock(void) __attribute__((weak));                /* lvfix: 0 = keys free, 1-3 = a cover / the intro screen / a1c swallows them */
extern void (*task_dispatch_hook)();

#define LR_LOG    "ML/LOGS/LOSSREC.TXT"
#define LR_TICK   40u         /* ms: LCD + exposure sample */
#define LR_RING   1u          /* ticks: ring read every 40 ms (LR3: event time to +-40 ms for the pairing with the LCD magenta) */
#define LR_FIRST  120000u     /* ms: 1st summary block after the start */
#define LR_PERIOD 300000u     /* ms: summary block period */
#define LR_LDELAY 2000u       /* ms: loss block this long after the last detected loss (magenta context in it) */
#define LR_LGAP   20000u      /* ms: at most one loss block per this time */
#define LR_NB     60          /* blocks */
#define LR_NL     64          /* loss events kept per block */
#define LR_NM     160         /* magenta episodes kept per block */
#define LR_NX     160         /* exposure changes kept per block */
#define LR_NMIN   12          /* minute records per block (10 + slack for a postponed write) */
#define LR_HB     24          /* START hook histogram: 50 us bins from 2000 us (0 = < 2050, 23 = >= 3150) */
#define LR_MU     20
#define LR_MV     30
#define LR_MG     8u          /* magenta sample: >= 8 of 192 points */
#define LR_FR_US  41708u      /* frame period 23.976 */
#define TSW_N     8192u       /* task switch + interrupt ring (power of 2), 64 kB */
#define TSW_WIN   140000u     /* us dumped back from the freeze (LR5: the TAIL frame's HEAD3 ~100 ms before the freeze) */
#define TSW_DMAX  4400u       /* entries dumped at most (lr_write buffer) */
#define ISR_PRE   (*(volatile uint32_t *)0x00023D08u)   /* DryOS pre_isr_hook (r0 = interrupt id), 5D3 1.2.3 (lvfix A3I FX978) */
#define ISR_POST  (*(volatile uint32_t *)0x00023D0Cu)   /* DryOS post_isr_hook */
#define TSW_ND    5           /* dumps per power-on (1 baseline + 4 events) */
#define TSW_TMR   (*(volatile uint32_t *)0xC0242014u)   /* DIGIC 20-bit us timer (the tskmon / TK2 source) */
/* A3 ring flags (lvfix.c a3e_t) */
#define LK_N      64u         /* LR7 key + GUI state ring (power of 2) */
#define LK_DMAX   10          /* KEYS blocks per power-on */
#define LK_QUIET  3000u       /* ms after the last entry before a KEYS block */
#define LK_GM     (*(volatile uint32_t *)0x00026574u)   /* Canon CURRENT_GUI_MODE (5D3 1.2.3 consts.h; 0x25 = movie "press START/STOP to resume LV") */
#define A3F_RUN0  1u          /* ch4 running at the STOP */
#define A3F_ABST  64u         /* lvfix aborted the running capture and armed the next one */
#define A3F_OG2   8u          /* preview from RAM running */
#define A3F_ARM   32u         /* ch4 armed by lvfix at this STOP */
#define A3F_REC   128u        /* x1 STOP during REC */

struct lr_loss { uint32_t t, j; uint16_t e[5][8]; uint16_t sht; uint8_t iso, ap; int32_t dx; int32_t temp; uint32_t fl; };   /* t = estimated frame time (ms from init), e = ring entries j-2 .. j+2 (frame j: rows at the STOP of j+1 = e[3][0]), dx = ms from the last exposure change to the frame (-1 = none), fl: [0] menu [1] display off [2] TAIL (ch4 running at the STOP with >= h - 32 rows; lost = fewer) */
struct lr_mg { uint32_t t, a, bm[6]; uint8_t mg, y, n, pad; };   /* magenta episode (consecutive samples >= LR_MG): start time, displayed buffer, grid bitmask (12 rows x 16, at the max), max points, luma at the max, samples */
struct lr_ex { uint32_t t; uint16_t sht; uint8_t iso, ap; };   /* exposure change */
struct lr_min { uint32_t t, fr, lost, tail, mx, n25, n27, noin, noarm, ex, mgs, men, doff, rec, ovr; int32_t temp; };

static uint16_t lr_rg[64 * 8];
static uint32_t lr_ri = 0, lr_rset = 0, lr_rinit = 0;
static struct lr_loss lr_l[LR_NL];
static struct lr_mg lr_m[LR_NM];
static struct lr_ex lr_x[LR_NX];
static struct lr_min lr_mn[LR_NMIN], lr_cur;
static int lr_nl = 0, lr_nm = 0, lr_nx = 0, lr_nmn = 0, lr_nl_drop = 0, lr_nm_all = 0, lr_nx_all = 0;
static uint32_t lr_hin[LR_HB], lr_hinl[LR_HB];
static uint32_t lr_t0 = 0, lr_tb0 = 0, lr_tm0 = 0, lr_tram1 = 0, lr_tex = 0, lr_pa = 0, lr_tnote = 0, lr_mep = 0;   /* lr_mep: 1 + index of the open magenta episode (0 = none) */
static uint32_t lr_btail = 0, lr_tot_tail = 0, lr_bfr = 0, lr_blost = 0, lr_tot_fr = 0, lr_tot_lost = 0, lr_tloss = 0, lr_twr = 0, lr_tsum = 0;   /* last loss detected / last block written / last summary block (abs ms) */
static uint16_t lr_psht = 0; static uint8_t lr_piso = 0, lr_pap = 0; static int lr_pv = 0;
static int lr_blk = 0, lr_hello = 0, lr_nsum = 0;
static volatile int lr_stop = 0;
static const struct lvfix_api *lr_lf = 0;
static uint32_t lr_a3[20], lr_q14[10], lr_q12[78];
/* TSW: entry = t (20-bit us) | (task id & 0x7F, as lvdbg TK2) << 20 ; ch4 address
 * ISR:  entry = t | (interrupt id & 0x1FF) << 20 | 0x80000000 (entry) or 0xC0000000 (exit) ; ch4 address */
static uint32_t *tsw = 0;
static void (*tsw_prev)() = 0;
static volatile uint32_t tsw_i = 0, tsw_on = 0, tsw_inst = 0;
static uint32_t tsw_nd = 0, tsw_fz = 0, tsw_fi = 0, tsw_fj = 0, tsw_fk = 0, tsw_base = 0, tsw_tfz = 0;   /* dumps done; frozen (1 = dump pending); ring index / a3 index / kind (0 baseline 1 tail 2 lost) at the freeze; baseline done; abs ms of the freeze */
static void isr_unhook(void);   /* LR6 interrupt hooks (below) */
static void tsw_disp(void *a, void *b, void *c)   /* DryOS dispatcher (IRQ off): timer + current_task + 1 EDMAC register read, nothing else */
{
    if (tsw_prev) ((void (*)(void *, void *, void *))tsw_prev)(a, b, c);   /* core hook (tskmon) first */
    if (!tsw_on) return;
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) {   /* power switch: unhook at once (rule 1), pass through until then */
        tsw_on = 0; if (task_dispatch_hook == (void (*)())tsw_disp) { task_dispatch_hook = tsw_prev; tsw_inst = 0; } isr_unhook(); return; }
    const struct task *n = current_task;   /* 5D3 old DryOS: next task = current_task (boot-hack.c, FX643) */
    uint32_t *e = &tsw[2u * (tsw_i & (TSW_N - 1u))];
    e[0] = (TSW_TMR & 0xFFFFFu) | ((n ? (n->taskId & 0x7Fu) : 0x7Fu) << 20); e[1] = MEM(0xC0F04408u);
    tsw_i++;
}
static uint32_t isr_pre_o = 0, isr_post_o = 0;
static volatile uint32_t isr_inst = 0;
static void isr_pre(uint32_t id);
static void isr_post(uint32_t id);
static void isr_unhook(void)   /* IRQ off (from the hooks or under cli) */
{
    if (isr_inst && ISR_PRE == (uint32_t)&isr_pre) { ISR_PRE = isr_pre_o; ISR_POST = isr_post_o; }
    isr_inst = 0;
}
static void isr_rec(uint32_t id, uint32_t f)   /* IRQ mode (IRQ off, like the dispatcher): timer + 1 EDMAC register read */
{
    if (!tsw_on) return;
    uint32_t *e = &tsw[2u * (tsw_i & (TSW_N - 1u))];
    e[0] = (TSW_TMR & 0xFFFFFu) | ((id & 0x1FFu) << 20) | f; e[1] = MEM(0xC0F04408u);
    tsw_i++;
}
static void isr_pre(uint32_t id)
{
    const uint32_t o = isr_pre_o;
    if (ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev)) { tsw_on = 0; isr_unhook(); }   /* power switch: unhook at once (rule 1) */
    else isr_rec(id, 0x80000000u);
    if (o) ((void (*)(uint32_t))o)(id);
}
static void isr_post(uint32_t id)
{
    const uint32_t o = isr_post_o;
    isr_rec(id, 0xC0000000u);
    if (o) ((void (*)(uint32_t))o)(id);
}
static void tsw_hook(int on)   /* install / remove under cli (lr_task only): dispatcher + interrupt hooks together */
{
    const int o = cli();
    if (on && !tsw_inst && tsw) {
        tsw_prev = task_dispatch_hook; if (tsw_prev != (void (*)())tsw_disp) { task_dispatch_hook = (void (*)())tsw_disp; tsw_inst = 1; }
        if (!isr_inst && ISR_PRE != (uint32_t)&isr_pre) { isr_pre_o = ISR_PRE; isr_post_o = ISR_POST; ISR_POST = (uint32_t)&isr_post; ISR_PRE = (uint32_t)&isr_pre; isr_inst = 1; }
    }
    else if (!on && (tsw_inst || isr_inst)) { tsw_on = 0; if (task_dispatch_hook == (void (*)())tsw_disp) task_dispatch_hook = tsw_prev; tsw_inst = 0; isr_unhook(); }
    sei(o);
}
static void tsw_freeze(uint32_t now, uint32_t j, uint32_t kind)   /* stop recording; the next block dumps the last TSW_WIN us */
{
    if (!tsw_on || tsw_fz || tsw_nd >= TSW_ND) return;
    tsw_on = 0; tsw_fz = 1; tsw_fi = tsw_i; tsw_fj = j; tsw_fk = kind; tsw_tfz = now;
}

static int lr_pwr(void) { return ml_shutdown_requested || (&lvfix_pwr_ev && lvfix_pwr_ev); }
static uint32_t lr_disp(void) { const uint32_t p = MEM(0x24758u + (hdmi_code >= 5 ? 4u : 0u)); return p ? MEM(p + 4u) : 0u; }   /* displayed buffer (5D3 1.2.3) */

static int lr_exp(uint16_t *sht, uint8_t *iso, uint8_t *ap)   /* Canon LV frame parameters (5D3 1.2.3 VIDEO_PARAMETERS_SRC_3) */
{
    const uint32_t p = MEM(0x25F00u);
    if (!lv || p < 0x1000u || (p & ~0x40000000u) >= 0x20000000u) return 0;
    *sht = *(volatile uint16_t *)p; *iso = *(volatile uint8_t *)(p + 0xCu); *ap = *(volatile uint8_t *)(p + 0xDu);
    return 1;
}

static void lr_tick(uint32_t now)   /* every 40 ms: exposure, LCD magenta, screen state */
{
    uint16_t sht; uint8_t iso, ap;
    if (lr_exp(&sht, &iso, &ap)) {
        if (lr_pv && (sht != lr_psht || iso != lr_piso || ap != lr_pap)) {
            lr_tex = now; lr_cur.ex++; lr_nx_all++;
            if (lr_nx < LR_NX) { struct lr_ex *x = &lr_x[lr_nx++]; x->t = now - lr_t0; x->sht = sht; x->iso = iso; x->ap = ap; }
        }
        lr_psht = sht; lr_piso = iso; lr_pap = ap; lr_pv = 1;
    }
    const int menu = gui_menu_shown(), don = display_is_on();
    if (menu) lr_cur.men++;
    if (!don) lr_cur.doff++;
    if (RECORDING) lr_cur.rec++;
    const uint32_t a = lr_disp();
    if (!lv || !a || !don || menu || hdmi_code >= 5) { lr_pa = a; lr_mep = 0; return; }   /* grid is for the 720 px LCD buffer */
    const volatile uint32_t *p = (const volatile uint32_t *)(a | 0x40000000u);
    uint32_t mg = 0, ys = 0, bm[6] = { 0 };
    for (uint32_t y = 0; y < 12u; y++)
        for (uint32_t x = 0; x < 16u; x++) {
            const uint32_t w = p[(20u + 40u * y) * 360u + 11u + 22u * x];   /* UYVY word: U | Y0 << 8 | V << 16 | Y1 << 24 */
            ys += ((w >> 8) & 0xFFu) + (w >> 24);
            if ((int8_t)(w & 0xFFu) >= LR_MU && (int8_t)((w >> 16) & 0xFFu) >= LR_MV) { const uint32_t b = y * 16u + x; bm[b >> 5] |= 1u << (b & 31u); mg++; }
        }
    if (mg >= LR_MG) {
        lr_cur.mgs++;
        if (!lr_mep) { lr_nm_all++; if (lr_nm < LR_NM) { struct lr_mg *m = &lr_m[lr_nm++]; m->t = now - lr_t0; m->a = a; m->mg = 0; m->n = 0; lr_mep = (uint32_t)lr_nm; } else lr_mep = 0xFFFFu; }
        if (lr_mep && lr_mep <= (uint32_t)LR_NM) { struct lr_mg *m = &lr_m[lr_mep - 1u]; if (mg > m->mg) { m->mg = (uint8_t)mg; m->y = (uint8_t)(ys / 384u); memcpy(m->bm, bm, sizeof(bm)); } if (m->n < 255u) m->n++; }
    } else lr_mep = 0;
    lr_pa = a;
}

static void lr_ring(uint32_t now)   /* every 480 ms: judge the frames of the A3 ring written since the last read */
{
    if (!&lvfix_a3_ring) return;
    const uint32_t n = lvfix_a3_ring(lr_rg);
    if (!lr_rinit) { lr_rinit = 1; lr_ri = n ? n - 1u : 0u; return; }   /* 1st read: from the running frame on (frames before the module are not judged) */
    if (n < lr_ri) { lr_ri = n ? n - 1u : 0u; lr_rset++; return; }   /* ring reset (not expected without the debug kit) */
    uint32_t from = lr_ri;
    if (n > from + 60u) { lr_cur.ovr += n - from - 60u; from = n - 60u; }   /* context j - 2 .. j + 2 must still be in the 64-entry ring */
    const uint32_t h0 = (uint32_t)raw_info.height, h = (h0 >= 1000u && h0 < 4000u) ? h0 : 2400u;
    uint32_t j = from;
    for (; j + 2u < n; j++) {   /* frame j is judged at the STOP of frame j + 1 (rows of ch4 there); kept with j + 2 (capture armed after it) */
        const uint16_t *e = &lr_rg[(j % 64u) * 8u], *x = &lr_rg[((j + 1u) % 64u) * 8u];
        const uint32_t fl = e[7] & 0xFFu, fx = x[7] & 0xFFu, tin = e[2];
        if (!(fl & A3F_OG2) || (fl & A3F_REC) || (fx & A3F_REC)) continue;   /* preview from RAM outside REC only */
        if (!lr_tram1) lr_tram1 = now - lr_t0;
        const int run = (fx & A3F_RUN0) && x[0] != 0xFFFFu && (uint32_t)x[0] < h, lost = run && (uint32_t)x[0] + 32u < h, tail = run && !lost;   /* tail: counted as aligned by lvfix (A3_TAIL) */
        lr_cur.fr++; lr_bfr++; lr_tot_fr++;
        if (!(fl & A3F_ARM)) lr_cur.noarm++;
        if (tin == 0xFFFFu) lr_cur.noin++;
        else {
            const uint32_t b = tin < 2050u ? 0u : tin >= 3150u ? LR_HB - 1u : (tin - 2000u) / 50u;
            lr_hin[b]++; if (lost) lr_hinl[b]++;
            if (tin > lr_cur.mx) lr_cur.mx = tin;
            if (tin >= 2500u) lr_cur.n25++;
            if (tin >= 2700u) lr_cur.n27++;
        }
        if (!run) continue;
        if (lost) { lr_cur.lost++; lr_blost++; lr_tot_lost++; } else { lr_cur.tail++; lr_btail++; lr_tot_tail++; }
        lr_tloss = now;
        if (lr_nl >= LR_NL) { lr_nl_drop++; continue; }
        struct lr_loss *l = &lr_l[lr_nl++];
        const uint32_t age = n - 1u - j, tf = now - lr_t0, ag = (age * LR_FR_US) / 1000u;   /* frame n - 1 is the running one */
        l->t = tf > ag ? tf - ag : 0u; l->j = j;
        for (uint32_t k = 0; k < 5u; k++) {
            if (j + k < 2u) { for (int q = 0; q < 8; q++) l->e[k][q] = 0xFFFFu; continue; }
            memcpy(l->e[k], &lr_rg[((j + k - 2u) % 64u) * 8u], 16);
        }
        uint16_t sht = 0; uint8_t iso = 0, ap = 0; lr_exp(&sht, &iso, &ap);
        l->sht = sht; l->iso = iso; l->ap = ap;
        l->dx = lr_tex ? (int32_t)(l->t + lr_t0) - (int32_t)lr_tex : -1;
        l->temp = efic_temp; l->fl = (gui_menu_shown() ? 1u : 0u) | (display_is_on() ? 0u : 2u) | (tail ? 4u : 0u);
        if (lr_tram1 && l->t > lr_tram1 + 500u) tsw_freeze(now, j, tail ? 1u : 2u);   /* TSW: outside the start only */
    }
    lr_ri = j;
}

static void lr_minute(uint32_t now)   /* close the running minute record */
{
    lr_cur.t = now - lr_t0; lr_cur.temp = efic_temp;
    if (lr_nmn < LR_NMIN) lr_mn[lr_nmn++] = lr_cur;
    else {   /* slack exhausted (write postponed): merge into the last record */
        struct lr_min *m = &lr_mn[LR_NMIN - 1];
        m->t = lr_cur.t; m->fr += lr_cur.fr; m->lost += lr_cur.lost; m->tail += lr_cur.tail; if (lr_cur.mx > m->mx) m->mx = lr_cur.mx; m->n25 += lr_cur.n25; m->n27 += lr_cur.n27;
        m->noin += lr_cur.noin; m->noarm += lr_cur.noarm; m->ex += lr_cur.ex; m->mgs += lr_cur.mgs; m->men += lr_cur.men; m->doff += lr_cur.doff;
        m->rec += lr_cur.rec; m->ovr += lr_cur.ovr; m->temp = lr_cur.temp;
    }
    memset(&lr_cur, 0, sizeof(lr_cur));
    lr_tm0 = now;
}

/* The whole block is composed in memory first, then written with one open / write / close (a power-switch event is checked right before
 * the open; the write itself takes tens of ms). */
static char *lr_out = 0; static int lr_ol = 0, lr_ocap = 0;
static void lr_line(const char *l) { const int n = strlen(l); if (lr_out && lr_ol + n <= lr_ocap) { memcpy(lr_out + lr_ol, l, n); lr_ol += n; } }
static void lr_words(const char *name, const uint32_t *v, int n)   /* one line: name and n numbers */
{
    char l[520]; int k = snprintf(l, sizeof(l), "%s", name);
    for (int i = 0; i < n && k < (int)sizeof(l) - 16; i++) {   /* >= 2^31 as hex: DryOS %d of a negative value broke the line (og14 21.12.) */
        const int r = v[i] < 0x80000000u ? snprintf(l + k, sizeof(l) - k, " %d", (int)v[i]) : snprintf(l + k, sizeof(l) - k, " x%x", (unsigned)v[i]);
        if (r <= 0 || r >= (int)sizeof(l) - k) break;
        k += r; }
    if (k < (int)sizeof(l) - 2) { l[k++] = '\n'; l[k] = 0; }
    lr_line(l);
}

/* LR10 AUTO: phases and results */
enum { AU_WAIT, AU_REST, AU_ISO, AU_RSTART, AU_REC, AU_AFTER, AU_DONE };
#define LR_BASEDUMP 0          /* 1 = TSW baseline dumps (2 min after the start, then every 5 min) */
#define AU_STEADY 20000u      /* ms of plain LV with the preview from RAM before a phase starts */
#define AU_TREST  900000u     /* ms at rest */
#define AU_NISO   120         /* ISO changes */
#define AU_TISO   2000u       /* ms between ISO changes */
#define AU_TREC   10000u      /* ms of REC */
static int au_ph = AU_WAIT, au_next = AU_ISO, au_iso0 = -1, au_want = -1, au_n = 0, au_ok = 0, au_brk = 0;
static uint32_t au_t = 0, au_ts = 0, au_s[3], au_r[2][3];   /* phase start, last ISO change; frames / lost / tail at the phase start; results of rest and ISO */
static char au_msg[64];
static int au_col = COLOR_YELLOW;   /* color of the status text */

static int lr_write(uint32_t now, int sum)   /* sum: summary block (else loss block); 1 = block written */
{
    if (lr_pwr() || !lr_lf || !lr_lf->fio_ok()) return 0;
    lr_ocap = 6144 + lr_nmn * 160 + lr_nl * 420 + lr_nm * 48 + lr_nx * 40 + (tsw_fz ? 72000 : 0) + 600; lr_ol = 0;
    lr_out = fio_malloc(lr_ocap);
    if (!lr_out) return 0;
    char l[420];
    static const char *const q[][2] = { { "Movie", "Crop mood" }, { "Crop mood", "Resolution" }, { "Crop mood", "Aspect ratio" }, { "Crop mood", "Frame rate" }, { "Crop mood", "Preview" } };
    char mode[200]; int mk = 0; mode[0] = 0;
    for (int i = 0; i < (int)COUNT(q) && mk < (int)sizeof(mode) - 1; i++) {
        struct menu_display_info info; memset(&info, 0, sizeof(info));
        const char *v = menu_get_str_value_from_script(q[i][0], q[i][1], &info);
        mk += snprintf(mode + mk, sizeof(mode) - mk, "%s%s", i ? " | " : "", v ? v : "-");
    }
    for (char *c = mode; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    struct tm tm; LoadCalendarFromRTC(&tm);
    snprintf(l, sizeof(l), "=== LOSSREC v9 | block %d of %d %s | RTC %02d.%02d. %02d:%02d:%02d | %s %s | t %d..%d ms, 1st RAM frame %d ms | lvfix %d crop_rec %d ===\n",
             lr_blk + 1, LR_NB, sum ? "summary" : "loss", tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min, tm.tm_sec, build_version, build_id,
             (int)(lr_tb0 - lr_t0), (int)(now - lr_t0), (int)lr_tram1, &lvfix_a3_ring ? 1 : 0, &crop_preset_index ? 1 : 0);   /* 15 conversions = 15 arguments */
    lr_line(l);
    snprintf(l, sizeof(l), "MODE %s\n", mode);   /* Crop mood | Resolution | Aspect ratio | Frame rate | Preview */
    lr_line(l);
    uint16_t sht = 0; uint8_t iso = 0, ap = 0; lr_exp(&sht, &iso, &ap);
    snprintf(l, sizeof(l), "SETTINGS qlv %d preset %d ram13 %d | props iso %d shutter %d aperture %d (iso 0 = Auto) | frame shutter timer %d iso %d aperture %d | efic %d | hdmi %d fps %d h %d\n",
             &mlvl_qlv[0] ? (int)mlvl_qlv[0] : -1, &crop_preset_index ? crop_preset_index : -1, &crop_ram13_lv ? crop_ram13_lv : -1, (int)lens_info.raw_iso, (int)lens_info.raw_shutter, (int)lens_info.raw_aperture,
             (int)sht, (int)iso, (int)ap, efic_temp, hdmi_code, video_mode_fps, (int)raw_info.height);   /* 13 conversions = 13 arguments */
    lr_line(l);
    snprintf(l, sizeof(l), "SUMMARY block frames %d lost %d tail %d | all blocks frames %d lost %d tail %d | loss events kept %d dropped %d | magenta episodes %d kept %d | exposure changes %d kept %d | ring resets %d\n",
             (int)lr_bfr, (int)lr_blost, (int)lr_btail, (int)lr_tot_fr, (int)lr_tot_lost, (int)lr_tot_tail, lr_nl, lr_nl_drop, lr_nm_all, lr_nm, lr_nx_all, lr_nx, (int)lr_rset);   /* 13 conversions = 13 arguments */
    lr_line(l);
    snprintf(l, sizeof(l), "AUTO phase %d next %d breaks %d | rest frames %d lost %d tail %d | iso changes %d accepted %d frames %d lost %d tail %d | user iso %d\n",
             au_ph, au_next, au_brk, (int)au_r[0][0], (int)au_r[0][1], (int)au_r[0][2], au_n, au_ok, (int)au_r[1][0], (int)au_r[1][1], (int)au_r[1][2], au_iso0);   /* 12 conversions = 12 arguments */
    lr_line(l);
    lr_line("MIN t_ms frames lost tin_max n_ge2500 n_ge2700 no_in no_arm exp_changes magenta_samples menu_ticks display_off_ticks rec_ticks ring_overrun efic tail\n");
    for (int i = 0; i < lr_nmn; i++) {
        const struct lr_min *m = &lr_mn[i];
        snprintf(l, sizeof(l), "MIN %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", (int)m->t, (int)m->fr, (int)m->lost, (int)m->mx, (int)m->n25, (int)m->n27,
                 (int)m->noin, (int)m->noarm, (int)m->ex, (int)m->mgs, (int)m->men, (int)m->doff, (int)m->rec, (int)m->ovr, (int)m->temp, (int)m->tail);   /* 16 = 16 */
        lr_line(l);
    }
    lr_line("HIN = our START hook (C0F42000=1) us after the x1 STOP, 50 us bins from 2000 (0 = < 2050, 23 = >= 3150), block\n");
    lr_words("HIN all", lr_hin, LR_HB);
    lr_words("HIN lost", lr_hinl, LR_HB);
    lr_line("LOSS t_ms j iso sht ap dx_ms efic fl (4 = tail) | 5 ring entries j-2 j-1 j j+1 j+2: r0 rsl tin trd trde tsl tc fl|nc<<8 (us after the x1 STOP, 65535 = none; rows of frame j = r0 of j+1)\n");
    for (int i = 0; i < lr_nl; i++) {
        const struct lr_loss *s = &lr_l[i];
        int k = snprintf(l, sizeof(l), "LOSS %d %d %d %d %d %d %d %d", (int)s->t, (int)s->j, (int)s->iso, (int)s->sht, (int)s->ap, (int)s->dx, (int)s->temp, (int)s->fl);   /* 8 = 8 */
        for (int e = 0; e < 5 && k < (int)sizeof(l) - 64; e++)
            k += snprintf(l + k, sizeof(l) - k, " | %d %d %d %d %d %d %d %d", (int)s->e[e][0], (int)s->e[e][1], (int)s->e[e][2], (int)s->e[e][3],
                          (int)s->e[e][4], (int)s->e[e][5], (int)s->e[e][6], (int)s->e[e][7]);   /* 8 = 8 */
        if (k < (int)sizeof(l) - 2) { l[k++] = '\n'; l[k] = 0; }
        lr_line(l);
    }
    lr_line("MG t_ms disp_addr max_points luma samples | grid bitmask 6 x 32 bit (bit = row * 16 + column, 12 x 16 points) (episode of consecutive 40 ms samples with >= 8 magenta points)\n");
    for (int i = 0; i < lr_nm; i++) {
        const struct lr_mg *m = &lr_m[i];
        snprintf(l, sizeof(l), "MG %d %x %d %d %d | %x %x %x %x %x %x\n", (int)m->t, (unsigned)m->a, (int)m->mg, (int)m->y, (int)m->n,
                 (unsigned)m->bm[0], (unsigned)m->bm[1], (unsigned)m->bm[2], (unsigned)m->bm[3], (unsigned)m->bm[4], (unsigned)m->bm[5]);   /* 11 = 11 */
        lr_line(l); }
    lr_line("EX t_ms shutter_timer iso aperture\n");
    for (int i = 0; i < lr_nx; i++) { snprintf(l, sizeof(l), "EX %d %d %d %d\n", (int)lr_x[i].t, (int)lr_x[i].sht, (int)lr_x[i].iso, (int)lr_x[i].ap); lr_line(l); }   /* 4 = 4 */
    if (&lvfix_a3_stat) { lvfix_a3_stat(lr_a3); lr_words("LVFIX a3_c", lr_a3, 20); }
    if (&lvfix_og14_stat) { lvfix_og14_stat(lr_q14); lr_words("LVFIX og14", lr_q14, 10); }
    if (&lvfix_og12_stat) { lvfix_og12_stat(lr_q12); lr_words("LVFIX og12_l", lr_q12 + 8, 4); lr_words("LVFIX og12_hs", lr_q12 + 45, 16); lr_words("LVFIX og12_hsl", lr_q12 + 61, 16); }
    if (&lvfix_og2dbc[0]) { uint32_t d[12]; for (int i = 0; i < 12; i++) d[i] = lvfix_og2dbc[i]; lr_words("LVFIX og2dbc", d, 12); }
    if (&lvfix_bl1[0]) { uint32_t d[10]; for (int i = 0; i < 10; i++) d[i] = lvfix_bl1[i]; lr_words("LVFIX bl1", d, 10); }
    if (&lvfix_mc1[0]) { uint32_t d[4]; for (int i = 0; i < 4; i++) d[i] = lvfix_mc1[i]; lr_words("LVFIX mc1", d, 4); }
    if (&lvfix_hfb[0]) { uint32_t d[4]; for (int i = 0; i < 4; i++) d[i] = lvfix_hfb[i]; lr_words("LVFIX hfb", d, 4); }
    if (&lvfix_zr2[0]) { uint32_t d[4]; for (int i = 0; i < 4; i++) d[i] = lvfix_zr2[i]; lr_words("LVFIX zr2", d, 4); }
    { uint32_t d[4]; d[0] = (uint32_t)shamem_read(0xC0F06804u); d[1] = (uint32_t)shamem_read(0xC0F0713Cu); d[2] = (uint32_t)shamem_read(0xC0F07150u); d[3] = (uint32_t)shamem_read(0xC0F06014u); lr_words("REG 6804 713C 7150 6014", d, 4); }
    if (tsw_fz) {   /* TSW dump: entries of the last TSW_WIN us before the freeze, oldest first; tokens dt.id.row (row = (ch4 address & 0x0FFFFFFF) / 3640) */
        const uint32_t ni = tsw_fi < TSW_N ? tsw_fi : TSW_N, t1 = tsw[2u * ((tsw_fi - 1u) & (TSW_N - 1u))] & 0xFFFFFu;
        uint32_t k0 = tsw_fi - ni;
        while (k0 < tsw_fi && ((t1 - (tsw[2u * (k0 & (TSW_N - 1u))] & 0xFFFFFu)) & 0xFFFFFu) > TSW_WIN) k0++;
        if (tsw_fi - k0 > TSW_DMAX) k0 = tsw_fi - TSW_DMAX;   /* buffer: the newest TSW_DMAX entries */
        const uint32_t m = tsw_fi - k0, tfz = (uint32_t)get_ms_clock();
        snprintf(l, sizeof(l), "TSW kind %d (0 baseline 1 tail 2 lost) | a3 j %d | entries recorded %d, dumped %d | t0 %d (20-bit us) | span %d us | dump %d ms after the freeze | id: task < 128, 512 + irq entry, 1024 + irq exit\n",
                 (int)tsw_fk, (int)tsw_fj, (int)tsw_fi, (int)m, m ? (int)(tsw[2u * (k0 & (TSW_N - 1u))] & 0xFFFFFu) : 0, m ? (int)((t1 - (tsw[2u * (k0 & (TSW_N - 1u))] & 0xFFFFFu)) & 0xFFFFFu) : 0, (int)(tfz - tsw_tfz));   /* 7 = 7 */
        lr_line(l);
        uint32_t seen[4] = { 0 }; int k = 0; uint32_t tp = m ? (tsw[2u * (k0 & (TSW_N - 1u))] & 0xFFFFFu) : 0;
        for (uint32_t i = k0; i < tsw_fi; i++) {
            const uint32_t *e = &tsw[2u * (i & (TSW_N - 1u))], t = e[0] & 0xFFFFFu;
            const uint32_t id = (e[0] & 0x80000000u) ? ((e[0] & 0x40000000u) ? 1024u : 512u) + ((e[0] >> 20) & 0x1FFu) : (e[0] >> 20) & 0x7Fu;
            if (id < 128u) seen[id >> 5] |= 1u << (id & 31u);
            if (!k) k = snprintf(l, sizeof(l), "TS");
            const int r = snprintf(l + k, sizeof(l) - k, " %d.%d.%d", (int)((t - tp) & 0xFFFFFu), (int)id, (int)((e[1] & 0x0FFFFFFFu) / 3640u));   /* 3 = 3 */
            if (r > 0 && r < (int)sizeof(l) - k) k += r;
            tp = t;
            if (k > 330) { l[k++] = '\n'; l[k] = 0; lr_line(l); k = 0; }
        }
        if (k) { l[k++] = '\n'; l[k] = 0; lr_line(l); }
        k = snprintf(l, sizeof(l), "TSN");
        for (uint32_t id = 0; id < 128u; id++) {
            if (!(seen[id >> 5] & (1u << (id & 31u)))) continue;
            const char *nm = get_task_name_from_id((int)id);
            const int r = snprintf(l + k, sizeof(l) - k, " %d=%s", (int)id, (nm && nm[0]) ? nm : "?");   /* 2 = 2 */
            if (r > 0 && r < (int)sizeof(l) - k) k += r;
            if (k > 330) { l[k++] = '\n'; l[k] = 0; lr_line(l); k = snprintf(l, sizeof(l), "TSN"); }
        }
        if (k > 3) { l[k++] = '\n'; l[k] = 0; lr_line(l); }
    }
    if (&mlvl_qrec[0]) { uint32_t d[3]; for (int i = 0; i < 3; i++) d[i] = mlvl_qrec[i]; lr_words("MLVL qrec", d, 3); }   /* REC blocked: count, state (bits 0-3 gui_state 4 display 5 LV paused 6 ML menu 7 memory 8 10x 9 LV off), ms */
    if (&mlvl_qlv[0]) { uint32_t d[3]; for (int i = 0; i < 3; i++) d[i] = mlvl_qlv[i]; lr_words("MLVL qlv", d, 3); }   /* START/STOP passed with Canon's LV off: count, state (bits 0-3 gui_state 4 display), ms */
    { uint32_t d[3] = { isr_inst, isr_pre_o, isr_post_o }; lr_words("ISR hook", d, 3); }   /* installed now, original pre / post hooks (chained) */
    int ok = 0;
    if (!lr_pwr() && lr_lf->fio_ok()) {
        FILE *f = FIO_CreateFileOrAppend(LR_LOG);
        if (f) { ok = FIO_WriteFile(f, lr_out, lr_ol) == lr_ol; FIO_CloseFile(f); }
    }
    fio_free(lr_out); lr_out = 0;
    if (ok && tsw_fz) { tsw_fz = 0; tsw_nd++; if (tsw_nd < TSW_ND && !lr_pwr()) { tsw_i = 0; tsw_on = 1; } }   /* resume recording (fresh ring) */
    return ok;
}

/* LR7 KEYS: entry = ms, a (button code | 0x10000 ML fake press | 0x20000 state sample), state (see lk_state), w3 (mlv_lite QREC count
 * bits 0-9 | QLV count 10-19 | lvfix key lock 20-23 | repeats of the same entry within 2 s 24-31). */
static uint32_t lk_r[LK_N][4];
static volatile uint32_t lk_i = 0, lk_tl = 0;   /* entries written; ms of the last entry */
static uint32_t lk_d = 0, lk_nd = 0;            /* entries already dumped; KEYS blocks written */
static uint32_t lk_state(void)   /* bit 0 lv 1 LV paused 2 ML menu 3 display 4 REC 5 movie mode, 8-15 gui_state, 16-23 Canon GUI mode */
{
    return (lv ? 1u : 0u) | (LV_PAUSED ? 2u : 0u) | (gui_menu_shown() ? 4u : 0u) | (display_is_on() ? 8u : 0u) | (RECORDING ? 16u : 0u)
         | (is_movie_mode() ? 32u : 0u) | (((uint32_t)gui_state & 0xFFu) << 8) | ((LK_GM & 0xFFu) << 16);
}
static uint32_t lk_cnt(void)
{
    const uint32_t qr = &mlvl_qrec[0] ? mlvl_qrec[0] : 0u, ql = &mlvl_qlv[0] ? mlvl_qlv[0] : 0u, kl = &overlay_keylock ? (uint32_t)overlay_keylock() : 0u;
    return (qr & 0x3FFu) | ((ql & 0x3FFu) << 10) | ((kl & 0xFu) << 20);
}
static void lk_put(uint32_t a, uint32_t st, uint32_t c)   /* GUI task (key hook) and lr_task: a few stores under cli, nothing else */
{
    const uint32_t now = (uint32_t)get_ms_clock();
    const int o = cli();
    const uint32_t *p = lk_i ? lk_r[(lk_i - 1u) & (LK_N - 1u)] : 0;
    if (p && p[1] == a && p[2] == st && (p[3] & 0xFFFFFFu) == c && now - p[0] < 2000u && lk_i != lk_d) {
        uint32_t *q = lk_r[(lk_i - 1u) & (LK_N - 1u)]; if ((q[3] >> 24) < 255u) q[3] += 1u << 24;   /* same entry again (wheel / auto repeat) */
    } else {
        uint32_t *q = lk_r[lk_i & (LK_N - 1u)]; q[0] = now; q[1] = a; q[2] = st; q[3] = c; lk_i++;
    }
    lk_tl = now | 1u;
    sei(o);
}
static unsigned int lr_keyraw(unsigned int raw)   /* CBR_KEYPRESS_RAW: record and pass (never swallows) */
{
    const struct event *e = (const struct event *)raw;
    if (!e || lr_pwr() || e->type != 0 || e->param < 0 || e->param == 0x67) return 1;   /* buttons only (0x67 = OLC, internal; < 0 = ML events) */
    const uint32_t fk = (e->arg == FAKE_BTN || (int)e->obj == FAKE_BTN) ? 0x10000u : 0u;   /* fake_simple_button: GUI_Control(code, 0, FAKE_BTN, 0) */
    lk_put(((uint32_t)e->param & 0xFFFFu) | fk, lk_state(), lk_cnt());
    return 1;
}
static void lk_tick(void)   /* lr_task, 40 ms: a state entry when the state or a key counter changed */
{
    static uint32_t ps = 0xFFFFFFFFu, pc = 0xFFFFFFFFu;
    const uint32_t st = lk_state(), c = lk_cnt();
    if (st != ps || c != pc) { ps = st; pc = c; lk_put(0x20000u, st, c); }
}
static int lk_write(uint32_t now)   /* KEYS block: the entries since the last one (at most the ring), through the lvfix card-write gate */
{
    if (lr_pwr() || !lr_lf || !lr_lf->fio_ok()) return 0;
    lr_ocap = 1400 + (int)LK_N * 64; lr_ol = 0;
    lr_out = fio_malloc(lr_ocap);
    if (!lr_out) return 0;
    char l[200];
    const uint32_t n = lk_i, d = n - lk_d > LK_N ? n - LK_N : lk_d;
    struct tm tm; LoadCalendarFromRTC(&tm);
    snprintf(l, sizeof(l), "=== LOSSREC v9 KEYS | block %d of %d | RTC %02d.%02d. %02d:%02d:%02d | %s %s | t %d ms | entries %d..%d, lost %d ===\n",
             (int)lk_nd + 1, LK_DMAX, tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min, tm.tm_sec, build_version, build_id,
             (int)(now - lr_t0), (int)d, (int)n, (int)(d - lk_d));   /* 12 conversions = 12 arguments */
    lr_line(l);
    lr_line("KEY t_ms a state w3 | a: code | 0x10000 ML fake | 0x20000 state sample; state: 1 lv 2 LVpaused 4 MLmenu 8 display 16 REC 32 movie, gui_state << 8, Canon GUI mode << 16; w3: qrec 0-9 qlv 10-19 keylock 20-23 repeats 24-31\n");
    for (uint32_t i = d; i != n; i++) {
        const uint32_t *q = lk_r[i & (LK_N - 1u)];
        snprintf(l, sizeof(l), "KEY %d 0x%x 0x%x 0x%x\n", (int)(q[0] - lr_t0), (unsigned)q[1], (unsigned)q[2], (unsigned)q[3]);   /* 4 = 4 */
        lr_line(l);
    }
    snprintf(l, sizeof(l), "KEYS now state 0x%x w3 0x%x\n", (unsigned)lk_state(), (unsigned)lk_cnt());   /* 2 = 2 */
    lr_line(l);
    if (&mlvl_qrec[0]) { uint32_t v[3]; for (int i = 0; i < 3; i++) v[i] = mlvl_qrec[i]; lr_words("MLVL qrec", v, 3); }   /* state bits 16-23 = Canon GUI mode (QLV2) */
    if (&mlvl_qlv[0]) { uint32_t v[3]; for (int i = 0; i < 3; i++) v[i] = mlvl_qlv[i]; lr_words("MLVL qlv", v, 3); }      /* state bits 8-15 = Canon GUI mode (QLV2) */
    int ok = 0;
    if (!lr_pwr() && lr_lf->fio_ok()) {
        FILE *f = FIO_CreateFileOrAppend(LR_LOG);
        if (f) { ok = FIO_WriteFile(f, lr_out, lr_ol) == lr_ol; FIO_CloseFile(f); }
    }
    fio_free(lr_out); lr_out = 0;
    if (ok) { lk_d = n; lk_nd++; }
    return ok;
}

static void lr_note(const char *s)   /* green note top left for 5 s (only in LV outside the menu) */
{
    if (lr_pwr() || !lv || gui_menu_shown()) return;
    bmp_printf(FONT(FONT_MED, COLOR_GREEN1, COLOR_BLACK), 10, 60, "%s", s);
    lr_tnote = (uint32_t)get_ms_clock() | 1u;
}

static void au_draw(int color)   /* the test status, 2nd text line of LV */
{
    au_col = color;
    if (lr_pwr() || !lv || gui_menu_shown() || RECORDING || !au_msg[0]) return;
    bmp_printf(FONT(FONT_MED, color, COLOR_BLACK), 10, 95, "%s", au_msg);
}
static void au_iso(int iso) { const uint32_t v = (uint32_t)iso; prop_request_change(PROP_ISO, &v, 4); }
static void au_snap(void) { au_s[0] = lr_tot_fr; au_s[1] = lr_tot_lost; au_s[2] = lr_tot_tail; }
static void au_res(int i) { au_r[i][0] = lr_tot_fr - au_s[0]; au_r[i][1] = lr_tot_lost - au_s[1]; au_r[i][2] = lr_tot_tail - au_s[2]; }
static void au_tick(uint32_t now)   /* LR10 AUTO: lr_task, every 40 ms; never waits */
{
    static const uint8_t isos[] = { 112, 120, 96, 112, 104, 120, 112, 96 };   /* 3200 6400 800 3200 1600 6400 3200 800 */
    static uint32_t steady = 0;
    if (au_ph == AU_DONE || lr_pwr()) return;
    const int plain = lv && !LV_PAUSED && is_movie_mode() && !gui_menu_shown() && !RECORDING && lv_dispsize == 1 && lr_tram1 && &crop_ram13_lv && crop_ram13_lv;
    if (au_ph == AU_WAIT) {
        if (!plain) { steady = 0; return; }
        if (!steady) { steady = now | 1u; snprintf(au_msg, sizeof(au_msg), "AUTO TEST starts in 20 s, hands off  "); au_draw(COLOR_YELLOW); }
        if (now - steady < AU_STEADY) return;
        steady = 0; au_t = now; au_ts = now; au_ph = au_next; au_snap();
        if (au_ph == AU_REST) snprintf(au_msg, sizeof(au_msg), "AUTO 1/3: at rest, 15 min, hands off ");
        else if (au_ph == AU_ISO) { au_iso0 = (int)lens_info.raw_iso; au_n = au_ok = 0; au_want = -1; snprintf(au_msg, sizeof(au_msg), "AUTO 2/3: ISO changes 0/%d           ", AU_NISO); }
        au_draw(COLOR_YELLOW);
        return;
    }
    if (au_ph == AU_REST || au_ph == AU_ISO) {
        if (!plain) { au_brk++; if (au_ph == AU_ISO) au_iso(au_iso0); au_ph = AU_WAIT; return; }   /* the user left plain LV: the phase starts again */
        if (au_ph == AU_REST) {
            au_res(0);
            if (now - au_t >= AU_TREST) { au_next = AU_ISO; au_ph = AU_WAIT; }
            return;
        }
        au_res(1);
        if (now - au_ts < AU_TISO || (lr_twr && now - lr_twr < 3000u)) return;
        if (lr_nl > 0 && (!lr_twr || now - lr_twr >= LR_LGAP)) return;   /* a loss block is about to be written */
        if (au_want >= 0 && (int)lens_info.raw_iso == au_want) au_ok++;
        au_ts = now;
        if (au_n < AU_NISO) {
            au_want = isos[au_n % (int)COUNT(isos)]; au_iso(au_want); au_n++;
            if (au_n % 20 == 0) { snprintf(au_msg, sizeof(au_msg), "AUTO 2/3: ISO changes %d/%d           ", au_n, AU_NISO); au_draw(COLOR_YELLOW); }
            return;
        }
        au_iso(au_iso0);
        au_ph = AU_RSTART; au_t = now; snprintf(au_msg, sizeof(au_msg), "AUTO 3/3: REC 10 s                   "); au_draw(COLOR_YELLOW);
        return;
    }
    if (au_ph == AU_RSTART) {
        static int req = 0;
        if (RECORDING) { au_ph = AU_REC; au_t = now; return; }
        if (!req && now - au_t >= 3000u) { req = 1; au_t = now; schedule_movie_start(); }
        else if (req && now - au_t >= 10000u) { au_ph = AU_DONE; lr_tsum = now - LR_PERIOD; snprintf(au_msg, sizeof(au_msg), "AUTO STOP: REC did not start         "); au_draw(COLOR_RED); }
        return;
    }
    if (au_ph == AU_REC) {
        static int req = 0;
        if (!RECORDING) { au_ph = AU_AFTER; au_t = now; }
        else if (!req && now - au_t >= AU_TREC) { req = 1; schedule_movie_end(); }
        return;
    }
    if (now - au_t < 6000u) return;   /* AU_AFTER: the buffer is flushed */
    au_ph = AU_DONE; lr_tsum = now - LR_PERIOD;   /* summary block now */
    const int bad = au_r[0][1] + au_r[0][2] > 1u || au_r[1][1] + au_r[1][2] > 0u;
    snprintf(au_msg, sizeof(au_msg), "AUTO DONE: rest %d, ISO %d lost frames ", (int)(au_r[0][1] + au_r[0][2]), (int)(au_r[1][1] + au_r[1][2]));   /* 2 = 2 */
    au_draw(bad ? COLOR_RED : COLOR_GREEN1);
}

static void lr_task(void *unused)
{
    lr_t0 = lr_tb0 = lr_tm0 = lr_tsum = (uint32_t)get_ms_clock();
    lr_lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    uint32_t tk = 0;
    while (!lr_stop) {
        if (lr_pwr()) { tsw_hook(0); return; }   /* nothing after the power switch (the hook unhooks itself already) */
        const uint32_t now = (uint32_t)get_ms_clock();
        if (tsw && lv && lr_tram1 && tsw_nd < TSW_ND && !tsw_inst) { tsw_i = 0; tsw_hook(1); if (tsw_inst && !tsw_fz) tsw_on = 1; }   /* TSW: preview from RAM running */
        else if (tsw_inst && (!lv || tsw_nd >= TSW_ND)) tsw_hook(0);
        if (LR_BASEDUMP && tsw_on && lr_tram1 && tsw_i >= TSW_N && (!tsw_base ? now - lr_t0 >= lr_tram1 + 100000u : now - tsw_tfz >= 300000u)) { tsw_base++; tsw_freeze(now, lr_ri, 0u); }   /* LR8: then every 5 min after the last dump (SSC1 check needs scans outside TAIL) */   /* TSW baseline ~100 s after the 1st RAM frame (in the next block) */
        lr_tick(now);
        lk_tick();
        au_tick(now);
        if (lk_i != lk_d && lk_nd < (uint32_t)LK_DMAX && lk_tl && now - lk_tl >= LK_QUIET && !RECORDING && au_ph != AU_RSTART && au_ph != AU_REC) { if (!lk_write(now)) lk_tl = now | 1u; }   /* LR7: refused => again in 3 s */
        {   static uint32_t qlv_seen = 0; const uint32_t q = &mlvl_qlv[0] ? mlvl_qlv[0] : 0u;
            if (q != qlv_seen) { qlv_seen = q; if (lr_nsum) lr_tsum = now - LR_PERIOD + 30000u; } }   /* QLV1: summary ~30 s after START/STOP restarted LV */
        if (++tk % LR_RING == 0u) lr_ring(now);
        if (now - lr_tm0 >= 60000u) lr_minute(now);
        if (!lr_hello && lr_tram1 && now - lr_t0 >= lr_tram1 + 3000u) { lr_hello = 1; lr_note("LOSSREC on - leave LiveView running"); }
        if (lr_tnote && now - lr_tnote >= 5000u) { lr_tnote = 0; if (!lr_pwr() && lv && !gui_menu_shown()) { bmp_fill(COLOR_EMPTY, 10, 60, 700, 32); au_draw(au_col); } }
        const int sum = now - lr_tsum >= (lr_nsum ? LR_PERIOD : LR_FIRST) && (lr_bfr || !lr_nsum);   /* no empty summaries once LV stopped (Canon ends LV after 30 min idle) */
        const int los = lr_nl > 0 && lr_tloss && now - lr_tloss >= LR_LDELAY && (!lr_twr || now - lr_twr >= LR_LGAP);
        if ((sum || los) && !RECORDING && au_ph != AU_RSTART && au_ph != AU_REC && now - lr_twr >= 1000u) {
            lr_minute(now);
            if (lr_write(now, sum)) {
                char s[120];
                lr_blk++; lr_twr = now;
                lr_nl = lr_nm = lr_nx = lr_nmn = lr_nl_drop = lr_nm_all = lr_nx_all = 0; lr_bfr = lr_blost = lr_btail = 0; lr_mep = 0;
                memset(lr_hin, 0, sizeof(lr_hin)); memset(lr_hinl, 0, sizeof(lr_hinl));
                lr_tb0 = now;
                if (sum) {
                    lr_tsum = now; lr_nsum++;
                    if (lr_blk >= LR_NB) snprintf(s, sizeof(s), "LOSSREC done (%d blocks) - switch off", lr_blk);   /* 1 = 1 */
                    else snprintf(s, sizeof(s), "LOSSREC saved, %d min", (int)((now - lr_t0) / 60000u));   /* 1 = 1 */
                    lr_note(s);
                }
                if (lr_blk >= LR_NB) break;
            } else lr_twr = now;   /* refused (fio_ok / REC): retry in 1 s, loss blocks only after LR_LGAP */
        }
        msleep(LR_TICK);
    }
    tsw_hook(0);
    /* the last note stays until the camera redraws */
}

static unsigned int lr_init(void)
{
    if (!is_camera("5D3", "1.2.3")) return 0;   /* display struct and LV parameter addresses are for 5D3 1.2.3 */
    tsw = malloc(TSW_N * 8u);   /* TSW ring 64 kB at load (not in the hook) */
    task_create("lossrec", 0x1e, 0x1000, lr_task, 0);
    return 0;
}
static unsigned int lr_deinit(void) { lr_stop = 1; tsw_hook(0); return 0; }

MODULE_INFO_START()
    MODULE_INIT(lr_init)
    MODULE_DEINIT(lr_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW, lr_keyraw, 0)   /* LR7: records, always passes */
MODULE_CBRS_END()
