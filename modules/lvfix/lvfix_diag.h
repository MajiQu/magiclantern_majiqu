/* lvfix_diag.h - diagnostic API of lvfix for the debug kit (lvdbg = slot 0, lvtest = slot 1).
 *
 * By design test and diagnostics live in separate modules, not in the product code: lvfix (the product) measures only what it
 * needs itself and exposes to the kit a narrow VERSIONED window: state reads + event subscription from existing hooks.
 * The diag module installs nothing into HW or ROM (no new patch slot, no new task). Without the kit all pointers are 0
 * and lvfix does nothing extra (in the hooks 1 load + a branch only when a tap is attached).
 *
 * Dependency direction: kit -> lvfix (weak lvfix_get_diag), never the other way. Add only at the END of the structures (size/ver).
 *
 * Rules for the callbacks (called from lvfix context):
 *   tick   - rl_task ~10x/s, also without LV and outside 1x3; NEVER after a power switch event (from fx_pwr_ev on rl_task only
 *            sleeps). May draw/log like lvfix does (card writes only through d->fio_ok()), must not block long
 *            (msleep at most a few 10 ms).
 *   engio  - engio hook (ARM write of HW registers) OUTSIDE REC; regs[0] = register, regs[1] = value. ~thousands of calls/s:
 *            only writes to client RAM, no MMIO, no waiting.
 *   edo    - EngDrvOuts OUTSIDE REC: regs[0] = first register, regs[1] = pointer to the values (RAM), regs[2] = count.
 *   rov    - register pair list OUTSIDE REC: regs[0] = pointer to pairs {reg, val}, terminated by reg = 0xFFFFFFFF.
 *   After the power switch the hooks return right at the start (fx_pwr_ev) => taps are not called after the power switch.
 *   init   - (v2) from the lvfix init (cam_dump_init, before the hooks are installed), slot 0 only (lvdbg, attach in lvdbg_init -
 *            modules are initialised alphabetically): the kit allocates the diag pool (n = d->mem(0, 0); p = malloc(n);
 *            d->mem(p, n) == 0 => accepted). Without the kit lvfix has no pool.
 *   ev     - (v2) log events from rl_task / a1 (LVFIX_EV_*; low byte = kind, LVFIX_EV_F_REC = REC running, for O4EV bits 16+ = index).
 *            rl_task context (like the log writes in lvfix): may write through d->fio_ok (lvfix macros), not called after the power switch.
 *   stop   - (v2) STOP list (sw_stop_wait, HOT path of the STOP->START window): fl/r/w as in the per-frame LVR lines; RAM only, no waiting.
 *   win    - (v2) opening of the STOP->START window; start - (v2) START list, t_us = get_us_clock.
 *   The ev/stop/win/start taps may have only one slot (lvdbg).
 *   ev2    - (v3) event with an argument (the client puts code << 16; HZ1 codes HZE_* in lvfix_api.h) from the hooks and from lvfix
 *            tasks: only writes to client RAM (short cli/sei), no waiting, no MMIO; the client takes the time. Called only with
 *            the debug kit.
 *   log    - (v3) log line from a product function: kind + 3 arguments, the client formats the text (lvfix formats nothing).
 *            Caller context.
 *   The ev2/log taps may have only one slot.
 * lv_sec   - T2 (STABLE test, lvtest): per-second LV record from the ht ring (hm_lv_step in ctl_task 1x/s, 30 s back, always
 *            running - also outside 1x3). Returns the number of records since power-on (ht_n); for k + 1 < ht_n and
 *            ht_n - k <= 30 fills o[]: [0] t ms, [1] sw (sensor STOPs/s), [2] full (whole FIRE frames/s; 0 in native),
 *            [3] lcd (always 0), [4] pyramid 0x13 repeated/s (lag), [5]/[6] 0 (reserved), [7] fz (1 frozen, 2 half; FIRE only),
 *            [8] lv | paused<<1 | REC<<2 (bit 3 always 0), [9] C0F06804, [10] 0 (reserved), [11] 0x14 stalled/s. n <= 12.
 *            The last record (ht_n - 1) is being filled => read only older ones.
 * tel      - (v3) lvfix counters for the kit only (lvdbg reads them through dst): read only.
 * inject   - (v3) test intervention, only from hooks.tick (rl_task): LVFIX_INJ_D1 = the preview watchdog sees
 *            "develop < 1/2 of whole frames" for ms (max 10 s); 0 = done, -1 = refused (unknown kind, watchdog not trained yet,
 *            lvfix inactive, after the power switch). Never called without the kit.
 * Each tap (engio/edo/rov) may have only ONE slot attached (attach returns -2).
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LVFIX_DIAG_H
#define LVFIX_DIAG_H

#define LVFIX_DIAG_VER 4   /* v4 (26.11. DSW4): tel.hfs (Hivshd H table watch); */   /* v2: hooks.init/ev/stop/win/start, mem (diag pool only with the kit), dst (state table for the moved diagnostics); v3: hooks.ev2/log, inject */

enum { LVFIX_DIAG_SLOT_DBG = 0, LVFIX_DIAG_SLOT_TEST = 1, LVFIX_DIAG_NSLOT = 2 };

struct lvfix_diag_hooks {
    void (*tick)(uint32_t now);
    void (*engio)(const uint32_t *regs);
    void (*edo)(const uint32_t *regs);
    void (*rov)(const uint32_t *regs);
    void (*init)(void);                     /* v2 */
    void (*ev)(int ev, uint32_t now);       /* v2 */
    void (*stop)(uint32_t fl, uint32_t r, uint32_t w);   /* v2 */
    void (*win)(void);                      /* v2 */
    void (*start)(uint32_t t_us);           /* v2 */
    void (*ev2)(uint32_t code, uint32_t arg);                          /* v3 */
    void (*log)(int kind, uint32_t a0, uint32_t a1, uint32_t a2);      /* v3: tap with arguments from product functions (LVFIX_LOG_*); caller context, RAM / fio_ok only */
};
enum {   /* hooks.log kinds (v3) */
    LVFIX_LOG_TTLM = 1,   /* a0 0 = before compression (compress_task), 1 = after it (a1 = TTL end us, a2 = compression result) */
    LVFIX_LOG_CZ8,        /* CZ8/CZ9: x5 STOP list (sw_stop_wait, hot path) - the kit reads ch4 at STOP and the STOP time (RAM / EDMAC ch4 MMIO only) */
    LVFIX_LOG_SSD,        /* ssd_hook (LV init): a0 = hook regs - the kit only reads the SSDEV descriptor (HFRR) */
    LVFIX_LOG_OG2,        /* OG2 lines (bits 8..15: 0 STOP a1 = kill, 1 NELZE a1 cpi a2 raw, 2 START NELZE a1 k a2 code, 3 ON) */
    LVFIX_LOG_KRYT,       /* cover lines (bits 8..15: 0 episode line a0 = reason, a1 = time - also from the lvplay task on retreat, 1 tick write, 2 config KR1) */
    LVFIX_LOG_MISC,       /* single lines (bits 8..15: 0 R1 te2 copy, 1 LCK1, 2 FX8 EEKO crop, 3 CM53, 4 A1 START NELZE a1 r a2 H); a0 = time */
    LVFIX_LOG_LVG, LVFIX_LOG_C169, LVFIX_LOG_C169H, LVFIX_LOG_LADOFF, LVFIX_LOG_FX8LAD, LVFIX_LOG_O4L, LVFIX_LOG_A1ALON, LVFIX_LOG_BSREGS, LVFIX_LOG_BSREF,
                          /* lines from product functions (LVG, C169, C169-H, LAD-OFF, FX8 LAD, O4L, a1 ON, BOOTFIX BE): a0..a2 = arguments of the
                           * original function, text (const char *) = string in lvfix .rodata (valid while lvfix is loaded);
                           * for LVG bits 8..15 of the kind = source LVG_* */
    LVFIX_LOG_SP,         /* player session summary (SP lines to cl->log): bits 8..15 = place in lvfix (0 NEPROVEDENO a0 = variant, 1 CRC when arming,
                           * 2 NATIV did not start, 3 end time, 4 verdict frame, 5 verdict lines, 6 after reinit a0 nb a1 b1,
                           * 7 2nd reinit a0 b2 a1 h, 8 result a0 h, 9 DC2 a0 step a1 row0, 10/11 NATIV input, 12 NATIV journal,
                           * 13 DC2 session, 14 a1 stopped a0 t, 15 detached, 16 reservation, 17 attached a0 g) */
};
enum {   /* hooks.ev events (v2) */
    LVFIX_EV_LVR_START = 1, LVFIX_EV_LVR_RUN, LVFIX_EV_LVR_RECEND, LVFIX_EV_LVR_END, LVFIX_EV_LVR_WRITE,   /* REC log LVR (rl_task, state machine rl_state in lvfix) */
    LVFIX_EV_R0LOG, LVFIX_EV_R0MENU, LVFIX_EV_A1STOP, LVFIX_EV_O4LOG, LVFIX_EV_O4EV,                    /* R0 1x1 clip summary, R0A, FX170, FX188, FX190 */
    LVFIX_EV_BOOTEND = 0x20,   /* end of the intro - BOOTFIX CL6 / KIB / KONFIG / BE (bs_end) */
    LVFIX_EV_OSD, LVFIX_EV_CON, LVFIX_EV_PLY, LVFIX_EV_E2DUMP, LVFIX_EV_E7V, LVFIX_EV_E2W, LVFIX_EV_DG1,   /* On-screen stats, CON1, PLAY1, E2 dumps, DG1 */
    LVFIX_EV_HDLOG, LVFIX_EV_P25, LVFIX_EV_C13X, LVFIX_EV_TSR, LVFIX_EV_GD1, LVFIX_EV_KIBOV,             /* CL3/FX40, P25, 13X, TS1, GD1, KIB HG1/KEY1 */
    LVFIX_EV_M0,                                                                                       /* M0 mode recorder (m0_tick) */
    LVFIX_EV_DGSNAP,                                                                                   /* RC70: ch6/develop snapshot in dg_hook (RscMgr task - the kit only reads) */
    LVFIX_EV_ZB,                                                                                       /* ZB2: zoom bounce phase (bits 16-19 phase 0-3, 20-23 source LVG_* / ZB_SRC_CR); caller task (rl_task / lvplay / shoot_task); kit reads RAM only */
    LVFIX_EV_X5SESS, LVFIX_EV_F10, LVFIX_EV_APO, LVFIX_EV_HEAPW, LVFIX_EV_HM, LVFIX_EV_LVG2,               /* FX168, FX171, APO2, PL37 heaps, CL2 HANG/HM2, LVG2 (ctl_task) */
    LVFIX_EV_X5D, LVFIX_EV_X5R, LVFIX_EV_CZ0, LVFIX_EV_OG0, LVFIX_EV_CZ5,                                 /* m0_tick recon X5T16 axis, X5T2b, CZ0, OG0, CZ5 */
    LVFIX_EV_RLS,                                                                                      /* end of every rl_task tick (F_REC = REC running) - state machine rl_state of the LVR REC log in the kit */
    LVFIX_EV_X0, LVFIX_EV_OB, LVFIX_EV_FX297, LVFIX_EV_ZB1,                                            /* recon X0 (UHD/4K/3K), FX302 R4 OB, FX297 E2, ZB1 (m0_tick / a1_ticks) */
    LVFIX_EV_HP1, LVFIX_EV_HD1,                                                                        /* ho1_tick - HP1 line, recon HDMI1/HDMI2 */
    LVFIX_EV_X5H, LVFIX_EV_X5HZ,                                                                       /* X5H / X5HZ lines + X5HC dump (x5h_tick), Z-test result (x5z_ztest) */
    LVFIX_EV_AB1,                                                                                      /* AB1 recon of a slow session (rl_task, after lvg_tick) */
    LVFIX_EV_HF2,                                                                                      /* HF2 ring of cropmarks rectangles (ho1_tick, after the cropmarks are hidden) */
    LVFIX_EV_F_REC = 0x100,
};
enum { LVFIX_INJ_D1 = 1 };   /* inject kinds (v3) */
struct lvfix_tel {                          /* v3: lvfix counters for lvtest (dimensions: lvfix_api.h / comments at the definitions in lvfix.c) */
    const volatile uint32_t *rrs;           /* RRS_N: lock episode after REC */
    const volatile uint32_t *hz;            /* HZ_N: HZ1 probe */
    const volatile uint32_t *k4, *k4h;      /* 12, 4: ch4 guard (K4) */
    const volatile uint32_t *k4r;           /* 16: K4R */
    const volatile uint32_t *e40;           /* 20: E40 clip counters */
    const volatile uint32_t *hs_blk;        /* 1: half-shutter swallowed in the overlay (RC5) */
    int  (*hflat_sub)(void);                /* number of H table substitutions (Flat) */
    const volatile uint32_t *hfs;           /* v4 (26.11. DSW4): Hivshd H table watch, 10 words: seen, new contents (slots), new contents without a slot,
                                             * slots, last built table median even / odd, min, max, ms of the last new content, substitutions (lvfix.c hflat_sed) */
};
/* SEDW (26.11., recon): content watch of every buffer / table passed to SetEDmac (lvfix sed_hook), filled only while lvtest arms it (lvfix_sedw, default 0).
 * Key = channel + descriptor + flags; signature of the first 32 words of the source; up to 4 recent signatures (A/B buffers alternating = no change). */
#define LVFIX_SEDW_N 32
struct lvfix_sedw { uint32_t ch, desc, flags, adr, ncall, nnew, tnew, sig[4], nsig, head[4]; };
struct lvfix_dst;   /* lvfix_dst.h (generated) */

struct lvfix_cfg_item {             /* lvfix option / switch for KONFIG and the kit menu (read only) */
    const char *key;                /* short name (= text in KONFIG) */
    const volatile int *v;
    uint8_t persist;                /* 1 = CONFIG (ML/SETTINGS/LVFIX.CFG, the user may have it set differently), 0 = runtime switch */
};

struct lvfix_diag {
    int ver, size;                                                    /* size = sizeof(struct lvfix_diag) lvfix */
    int  (*attach)(int slot, const struct lvfix_diag_hooks *h);       /* 0 OK; -1 bad slot / lvfix inactive; -2 tap taken; h = 0 detach */
    int  (*fio_ok)(void);                                             /* the only gate for card writes */
    const char *build_id;                                             /* LVFIX_BUILD (git describe) */
    const volatile uint32_t *tev; int tev_n;                          /* event counters LT_* (lvfix_api.h) */
    const volatile uint32_t *hk; int hk_n;                            /* hook call counts */
    uint32_t (*lv_sec)(uint32_t k, uint32_t *o, int n);               /* per-second LV record for T2 (described above; only here, not in lvfix_api) */
    const struct lvfix_cfg_item *cfg; int cfg_n;                      /* options and switches (KONFIG generated from the table) */
    uint32_t (*mem)(void *p, uint32_t n);                             /* v2: diag pool - p = 0 => required size; otherwise 0 = accepted (the kit does not free the memory) */
    const struct lvfix_dst *dst; uint32_t dst_hash; int dst_n;        /* v2: state table (read only) for the diagnostics moved to the kit; hash = same source */
    int  (*inject)(int kind, uint32_t ms);                            /* v3: test intervention (LVFIX_INJ_*), only from hooks.tick */
    const struct lvfix_tel *tel;                                      /* v3: counters for the kit only */
};

const struct lvfix_diag *lvfix_get_diag(int ver);

#endif
