/* lvfix_api.h - interface of lvfix (1x3 FIRE LV pipeline + HW playback path) for the lvplay module (MLV player).
 *
 * Dependency direction: lvplay -> lvfix, never the other way. lvfix exports a SINGLE symbol, lvfix_get_api(); lvplay declares it
 * weak (without lvfix it is 0 => the player does not start and nothing in ML breaks). Callbacks (tick from rl_task, GUI release,
 * session log) are registered by lvplay through set_client(). All ML modules are linked into one TCC state (src/module.c), so no
 * global symbol other than lvfix_get_api may exist in both modules.
 *
 * What lives where:
 *   lvfix  - HW path (source from memory => Shrek IN-A => SSLT => develop => LCD; hooks on engio, the STOP list and develop
 *            messages), HW path geometry per mode (IN-A pad, RD rows, learning the pyramid sets in native), LJ92 HW decoder,
 *            emergency cleanup, FIRE state.
 *   lvplay - MLV files (list, index, reading CF/SD), decode scheduling, gallery, OSD, keys, menu, mode switching.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LVFIX_API_H
#define LVFIX_API_H

#define LVFIX_API_VER 10   /* version of struct lvfix_api; lvfix_get_api() returns 0 when lvplay asks for a different one */

/* Event counters for lvtest: global array lvfix_tev[LT_N] (like mlvl_tc in mlv_lite; lvtest reads it through a weak symbol),
 * cumulative since power-on. lvfix only increments them where the event is already written to BOOTFIX (passive, behaviour
 * unchanged); lvtest takes the difference per step / clip. */
enum { LT_LAD = 0,   /* LAD: ch5 stalls for 2 s in 1x3 (after the patch is re-applied) => lv_bounce with the patch */
       LT_LAD_OK,    /* ... resolved (FX8_OK2_MS after the bounce without a new stall) */
       LT_LAD_POJ,   /* ... old fallback (patch removed => "mixer") */
       LT_OFF,       /* LAD-OFF: ch5 stalls in native after the patch is turned off => lv_bounce_x(1) */
       LT_OFF_OK,    /* ... ch5 runs after the bounce */
       LT_OFF_BAD,   /* ... still stalled / no result / bounce not done */
       LT_CLIP11,    /* 1x1 clips (R0) finished */
       LT_PART,      /* incomplete frames in a 1x1 recording (= pink): ES2 abort of ch4 at STOP (16:9 Full) / otherwise rows at STOP < height - 2 */
       LT_PSKIP,     /* preview during REC skipped a frame (R5: without a1, RD skipped by TTL / buffer) - informational */
       LT_NOPRV,     /* 1x1 clips without preview during REC (black BMP / 2K 1:1) */
       LT_LVG,       /* LVG1: LV reinit done by the lvg_bounce arbiter (all sources: intro screen, after REC / LV start, LAD, LAD-OFF, watchdog, player, tests) */
       LT_LVG_OK,    /* ... check 3 s after the reinit: FIRE healthy (fire_healthy) */
       LT_LVG_DENY,  /* ... reinit postponed / refused by the LVG budget (other source < 5 s ago, per-minute cap) - once per source episode */
       LT_LVG_DET,   /* ... watchdog (wd_step) detected a fault of the settled 1x3 (incident; also in Log-only) */
       LT_LVG_GIVEUP,/* ... watchdog: reinit cap per LV session reached => nothing more */
       LT_OFF_ON,    /* LAD-OFF: the wait for the bounce result ended because the patch is ON again (neither solved nor stalled) */
       LT_N };       /* new entries only BEFORE LT_N (lvtest reads the prefix) */
/* HZ1: LOG-ONLY probe for a frozen LCD after switching Half -> Half.
 * lvfix only increments lvfix_hz[HZ_N] (cumulative since power-on, only with the debug kit); lvtest reads it through a weak symbol
 * and logs the differences per LV window. lvfix sends the HZE_* events through the diag API v3 tap hooks.ev2 (code, arg); the event
 * ring buffer (time + code) lives in lvtest. No MMIO, no waiting; the hooks only increment / write to RAM. */
enum { HZ_AW = 0,        /* [0..16]  MEMNAVI AllocateWrite per sel 0..0x10 (sel > 0x10 => 0x10) */
       HZ_GR = 17,       /* [17..33] MEMNAVI GetRead per sel 0..0x10 (sel 0xD = vrmProcessJob, LCD) */
       HZ_BLK5 = 34,     /* black start: GetRead sel 0xD redirected while the EEKO LCD row is (5,0) */
       HZ_BLK1,          /* ... at another EEKO row (LCD not yet x5) */
       HZ_FILL_US,       /* duration of the last A1T_BLK fill (us) - end of the lvfix part (lvfix_hz[HZ_NL], counters in the hooks) */
       /* from HZ_K1F on: probe fields sampled by lvtest (hooks.tick from rl_task, only with the debug kit) in its own array; indices kept for the log format */
       /* EVF1: does evfReadOutDone FF16C240 skip the allocation of sets 7..0xB, 0xF, 0x10? rl_task samples 10x/s, RAM ctx reads only: */
       HZ_K1F,           /* ... samples with popcount(ctx+0x2C) >= 28 (skip in almost every one of 32 frames) */
       HZ_K1P,           /* ... samples with popcount 2..27 (partial) */
       HZ_K1N,           /* ... valid samples (ctx found, exactly 1 registration of VD CBR FF16AB00) */
       HZ_K1C,           /* ... samples with ctx+0x3C != 0 (HeadError/DeadLine flag not yet evaluated; 0 on a full skip => branch r7&1) */
       HZ_K1X,           /* ... samples without ctx (0 or more registrations) */
       HZ_K1L,           /* last sample (not a difference): popcount | +3C << 8 | +38 << 9 | min(+0x30, 15) << 12 */
       /* EVF2: freeze = Evf start stuck in "3rd Frame" (ctx+0x30 == 2, measured 3/3, vs 4 in 197/197 good runs) - evfVdInterrupt
        * FF16BE38 waits for r8 = LvGraphicController (GC = MEM(0x263A4)) +0x28 | +0x38; +0x38 is set by DisplayForPanel/LineCompleteCBR
        * (FF17F488 / F4E0) only when +0x34 == 3 and only with +0x2C == 0; the Evf restart (FF17FDA4) clears +0x34/+0x38/+0x60/+0x64/+0x24
        * and sets +0x2C = 1 (from ROM). RAM reads only, rl_task sample 10x/s: */
       HZ_K2S = 44,      /* [44..48] samples with ctx+0x30 state = 0, 1, 2, 3, >= 4 */
       HZ_K2G = 49,      /* [49..72] last sample (not a difference): GC pointer (0 = invalid signature), GC+0x24,28,2C,30,34,38,3C,40,44,48,4C,50,54,5C,60,64,
                          * MEM(0x25F20),24,28,2C (LastRamClear addr 1/2, HDMI, +0x10), ctx+0x34,+0x48,+0x4C */
       /* AEWB1: freeze signature = BadFrame branch FF16C25C in evfReadOutDone (ExactData+8 != 0 => no AllocateWrite of sets 7..0xB,
        * 0xF, 0x10, history +0x2C unchanged) and EvfSetJobParam without a display request; the flag is written by AeWbController.
        * RAM reads only, 10x/s. A = MEM(0x24354) AEWB object, D = MEM(A+0x14) DSTOCK, C = MEM(A+0x10) AeWbController,
        * CC = MEM(A+0x24) ColorController: */
       HZ_K3 = 73,       /* [73..100] last sample: 0 validity (bit 0 A, 1 D magic, 2 C magic, 3 CC magic), 1 ExactData+8 (BadFrame), 2 Evf state machine, 3 ctx+0x40,
                          * 4 AEWB state machine, 5 D+0x80 (BadFrameStatus bits), 6 D+0x84, 7 A+0x50, 8 CC+0x10, 9 CC+0x14, 10 CC+0x28, 11 CC+0x78:7A, 12 CC+0xA4:A6,
                          * 13 D+0xB4:B6, 14 C+0xA4, 15 C+0xA0, 16 C+0x70, 17 C+0x80, 18 MEM(0x292CC), 19 MEM(0x2D2E0), 20 MEM(0x318FC) | 31900 << 8 | 2934C << 16,
                          * 21 MEM(0x25EF4) VD counter; cumulative: 22 samples with BadFrame, 23 valid samples, 24 samples with AEWB state != 4, 25 samples with D+0x80 != 0,
                          * 26 changes of C+0x70, 27 longest run of consecutive samples with BadFrame */
       /* CCQ1b: why ColorController gets no answer - ColorCalc state, pending request, lvface (FaceYuv). RAM reads only, 10x/s.
        * CC = MEM(A+0x24), PS = MEM(C+0x10) PsCalc, CCALC = MEM(0x29350) ColorCalc state object, FS = 0x25F94 (MEM(FS) lvface state object,
        * +0xC flag of lvfaceImageCompleteCBR, +0x18 lvfaceCompleteFace counter since lvface start), LVF = MEM(0x240F4) lvface object
        * (+0x2C FaceYuv buffer, +0x10 W / H table, +0x5AC VD of the last request), RD = MEM(0x25EC0+0x10) (FF169F60). The 0x0BADFACE markers
        * at buf[0] and buf + W*H*3/2 - 4 are written by lvfaceRequestImage FF16E444, and FF16F37C requires BOTH to be overwritten (own disasm);
        * the CC / PS / CCALC fields are less certain (not disassembled here) - valid only with the magic bit: */
       HZ_K4 = 101,      /* [101..148] last sample: 0 validity (1 CC magic, 2 PS magic, 4 LVF magic, 8 CCALC magic, 0x10 lvface object magic, 0x20 FACE MMIO read, 0x40 markers
                          * evaluated), 1 ColorCalc state, 2 CC+0x1C, 3 CC+0xBC0, 4 CC+0xBC4, 5 CC+0xB74, 6 CC+0x18, 7 CC+0x20, 8 CC+0x24, 9 PS+0x25C, 10 PS+0x260,
                          * 11 lvface state, 12 FS+0xC, 13 FS+0x18, 14 LVF+0x56C, 15 LVF+0x5AC, 16 FaceYuv buffer, 17 W << 16 | H for the markers, 18 markers (bit 0 start
                          * not overwritten, bit 1 end not overwritten), 19 MEM(0x263DC+0x24), 20 MEM(0x26408+0x24), 21 C0F11410 (FACE output), 22 C0F04610 (FACE channel),
                          * 23 LVF+0x570 (FaceNum), 24 x5 samples with FACE = native 428x286 (cumulative), 25 x5 samples with FACE read (cumulative); cumulative: 26 edges CC+0x14 0->1, 27 time of last (ms),
                          * 28 edges 1->0, 29 time of last, 30..36 samples with lvface state 0..6+, 37 lvface state changes, 38 increments of FS+0x18 (finished detections),
                          * 39 samples with the start marker, 40 with the end marker, 41 samples with evaluated markers; snapshot at the lv_dispsize -> 5 edge: 42 ColorCalc state,
                          * 43 CC+0x14 | CC+0x1C << 8 | lvface state << 16, 44 field 38, 45 time (ms); at the -> 1 edge: 46 field 38, 47 ColorCalc state | CC+0x14 << 8 | CC+0x1C << 16 */
       HZ_N = 149 };     /* the HZ_EV event ring buffer (2 x 64 words) lives in lvtest */
#define HZ_NL HZ_K1F     /* length of lvfix_hz in lvfix (hook counters AW/GR/BLK/FILL) */
enum { HZE_DS = 1,       /* event codes for hooks.ev2 (HZ1): lv_dispsize edge (arg = new value; rl_task sample 10x/s) */
       HZE_LV,           /* "LV running" edge = lv && !LV_PAUSED (arg 0/1; rl_task sample) */
       HZE_KILL,         /* a1 ended by KILL (arg = a1a_why) */
       HZE_FILL0,        /* start of the A1T_BLK fill (arg = lv_dispsize) */
       HZE_FILL1,        /* end of the fill (arg = duration ms) */
       HZE_SSLT,         /* x5_sslt: x5 S descriptor (arg = x5_act() != 0) */
       HZE_SSD,          /* x5_ssd_hook (arg = crop_preset_index) */
       HZE_BLK1,         /* 1st black redirect at an EEKO row != (5,0) since the last (5,0) (arg = r0 << 8 | r1) */
       HZE_BZ5,          /* 9..13 reserved (former crop_rec bounce codes, removed - event codes kept unchanged for the log parsers) */
       HZE_BZ5D,         /* ... x5 init done (SSLT x5 + SSD) + 2 VD (arg = waited ms, | 0x8000 = cap) */
       HZE_BZ1,          /* ... set_zoom(1) returned (arg = ACK) */
       HZE_BZ1D,         /* ... EEKO LCD row x1 + 2 VD (arg = ms, | 0x8000 = cap) */
       HZE_BZL,          /* ... set_lv_zoom(5) returned (arg = lv_dispsize) */
       HZE_K1,           /* EVF1: full-skip edge (popcount >= 28 started / ended; arg = as HZ_K1L) */
       HZE_S30,          /* EVF2: edge of the Evf start state ctx+0x30 (arg = old << 4 | new; sampled 10x/s - short states are not seen) */
       HZE_AST,          /* AEWB1: edge of the AEWB state machine (arg = old << 4 | new) */
       HZE_BF,           /* AEWB1: BadFrame edge ExactData+8 (arg = new << 8 | D+0x80 & 0xFF) */
       HZE_C14 };        /* CCQ1b: edge of CC+0x14 (ColorCalc request pending; arg = new << 8 | (CC+0x1C != 0) << 4 | ColorCalc state) */

enum { LVM_NONE = 0, LVM_13 = 1, LVM_NAT = 2, LVM_X5 = 3 };   /* LV mode = clip type; LVM_X5 = 1x1 in x5 (a1/O4 preview Full) */
#define LVFIX_R6804_13  0x0962011Bu                /* 1x3 5.7K 2.46 (crop_rec); FIRE modes in general = api fire_mode() */
#define LVFIX_R6804_NAT 0x0528011Bu                /* native 1080p (crop OFF) */

/* HW path source slot: RAW 14 bit, pitch D_PITCH, D_ROWS + 64 rows; 1x3 image from row 61, x pr_xoff */
#define D_PITCH 3640u
#define D_ROWS  2342u

/* Player session state - owned by lvfix (read in its hooks and rl_task), written mainly by lvplay. */
struct lvfix_play_state {
    volatile int on;          /* session running (from start of the player task to its end) */
    volatile int quit;        /* end the session */
    volatile int shut;        /* camera shutting down during playback => no LV/FIO/GUI cleanup */
    volatile int gui_grab;    /* the player holds GUI mode 86 (wheels as keys, Canon fb off) */
    volatile int ui_lock;     /* player "Loading" screen => keys belong to the player */
    volatile uint32_t show;       /* display source = last finished decode (uncached slot address); 0 = nothing */
    volatile uint32_t show_last;  /* last used source (e2_hook) */
    volatile uint32_t show_new;   /* number of source changes (= new frames on the display) */
    volatile uint32_t shown_n;    /* number of HW path frames with a source */
    volatile uint32_t photo;      /* ms | 1: the lever went to photo mode during this session (LV-end hook / client.photo) => end without LV / HW cleanup; 0 = no */
};

/* Callbacks from lvfix into the player (registered by lvplay at init). */
struct lvfix_client {
    void (*tick)(uint32_t now);        /* lvfix rl_task, 10x/s */
    void (*release)(void);             /* end of stream, before the LV reinit: restore the GUI mode */
    char *log; int log_cap; int *log_len;   /* session summary: HW path logs (SP in lvfix) go here while a session runs */
    void (*log_flush)(void);           /* write the summary to the card */
    void (*shutdown)(void);            /* end the player on power-off - called from the lvfix deinit */
    void (*power)(int ev);             /* GUI power switch event (95/91/89) during live LV - the hook is owned by lvfix, the player only stops the stream */
    void (*photo)(void);               /* lvfix rl_task in photo mode, 10x/s instead of tick */
};

struct lvfix_api {
    int ver;
    struct lvfix_play_state *ps;
    void (*set_client)(const struct lvfix_client *c);

    /* FIRE / LV state */
    int  (*fire_on)(void);             /* lvfix active (1x3 target, switch ON, after the delay) */
    int  (*fire_cfg)(void);            /* menu switch "1x3 LV fix" */
    int  (*tgt13)(void);               /* crop_rec targets 1x3 (running or selected) */
    int  (*armed)(void);               /* FIRE set armed */
    int  (*healthy)(void);             /* FIRE healthy (recovery criterion after REC / LV start) */
    int  (*hivt_ready)(void);
    void (*fire_stats)(uint32_t *full, uint32_t *rows, uint32_t *armed);
    int  (*fb_bounce)(void);           /* Canon fb temporarily off because of the LV reinit */
    int  (*lv_bounce)(void);           /* LV reinit (zoom in and back) */
    void (*bars_burst)(uint32_t now);  /* clear the 16:9 bars now */
    int  (*fio_ok)(void);              /* card write guard: may we write to the card now (not during REC / 6 s after the record key) */

    /* HW playback path */
    void (*hw_mode)(int kind);         /* LVM_13 / LVM_NAT: HW path geometry of the session (outside a session LVM_13) */
    int  (*nat_enter)(char *msg, int n);   /* native: IN-A shadow + learning the pyramid sets; 0 = not possible (reason in msg) */
    uint32_t (*nat_H)(void);           /* native: IN-A height (after nat_enter) */
    void (*nat_report)(void);          /* native: pyramid set journal into the session log */
    void (*session)(int on);           /* session start / end (log routing, HW path state) */
    int  (*stream_begin)(const char *name, uint32_t frames);   /* arm the HW path with source ps->show; 0 = LV not ready */
    int  (*stream_poll)(uint32_t now); /* call every ~20 ms; 1 = stream ended (quit / power-off / timeout) */
    void (*stream_end)(void);          /* verdict to the log, client release, LV reinit */
    void (*hw_status)(uint32_t *arm, uint32_t *state, uint32_t *left, uint32_t *bounce_req);
    void (*hw_finish_soon)(void);      /* run only the last frame to the end (routing goes back to Canon) */
    void (*hw_emergency)(void);        /* emergency cleanup from a task */
    void (*hw_fast_stop)(void);        /* return the routing immediately (GUI power switch event, no waiting/FIO) */
    int  (*lv_check)(void);            /* LV healthy (develop fps, image running) */
    int  (*lv_reinit)(void);           /* LV reinit once LV is ready */

    /* LJ92 HW decoder (Canon lossless) */
    int  (*dec_live)(uint8_t *src_unc, uint32_t sz, uint8_t *dst_unc, uint32_t W, uint32_t H, uint32_t pitch, uint32_t *tus);   /* in live LV, 1 = OK */
    int  (*dec_paused)(uint8_t *src_unc, uint32_t sz, uint8_t *dst_unc, uint32_t W, uint32_t H, uint32_t *tus, uint32_t *mask);  /* while LV is paused (calibration), 0 = OK */

    /* DC2: vertical decimation of the RD 0x2A read (native geometry only): every step-th row, start = ps->show + row0 rows (row0 may be < 0);
     * step 1 = off. Use: 1x3 clip (2340 rows) in native 1080p => step 3 = 780 rows of square px. A read outside RAM => frame without decimation. */
    void (*hw_rd)(uint32_t step, int32_t row0);

    /* the live C0F06804 belongs to a mode with the FIRE preview fix (row of the lvfix_mode.h table) - instead of a hard-coded comparison */
    int  (*fire_mode)(uint32_t r6804);

    /* diagnostics of the last decode (dec_live / dec_paused): o[0] target (dst_unc), [1] WR channel, [2] WR pointer before START,
     * [3] WR pointer after completion, [4] WR state after, [5] RD pointer after, [6] RD state after, [7] error mask, [8] TryLock attempts, [9] TryLock time us. n <= 10. */
    void (*dec_diag)(uint32_t *o, int n);


    /* PLAY1: player of 1x1 clips in the RUNNING 1x1 preview Full (lvfix a1 state machine, set O4/K5/2K). RD source of a1 = ps->show instead of live RAW;
     * slot = replica of the RAW buffer (pitch o[0], clip image at cropPos), ps->show = address of "row 0" of RAW (RD also reads o[3] rows above it).
     * x5_geo: a1 set (1643, 1639, 1803 ...), 0 = a1 not running / switch off; o[0] pitch B, [1] RAW height, [2] RAW width px, [3] rows above row 0, [4] rows from row 0 down. n <= 5.
     * x5_attach(2): reservation at session start (a1 does not stop because of ps->on), 1: a1 source = ps->show (only while a1 runs), 0 = back to live RAW + end of reservation, -1 = detach + stop a1 and wait (before Pause/Resume LV; from a task).
     * x5_poll: 1 = end (quit / power-off / a1 not running for 4 s). */
    uint32_t (*x5_geo)(uint32_t *o, int n);
    int  (*x5_attach)(int on);
    int  (*x5_poll)(uint32_t now);
};

/* REC lock after a clip = predicate REC_READY (lvfix rr_why / rr_busy). State of the last episode (end of clip -> release), READ ONLY:
 * global array lvfix_rrs[RRS_N] (same pattern as lvfix_tev; lvtest reads it through a weak symbol). Times = get_ms_clock() | 1
 * (0 = not yet). Members are recorded only after the clip is STOPPED (for a non-RAW clip immediately); outside 1x3 FIRE done = STOPPED.
 * New entries only BEFORE RRS_N. */
enum { RRS_EP = 0,   /* episode number (end of REC) since power-on */
       RRS_T0,       /* end of REC (RECORDING 1 -> 0 = rr_recend) */
       RRS_RAW,      /* the clip was RAW (mlv_lite PREPARING since the previous end of REC) */
       RRS_STOP,     /* mlv_lite cbr STOPPED (flush, SD writer, free_buffers, bits, Resume LV, RAW_IDLE) */
       RRS_MEM,      /* mlv_lite memory back after REC (ShootTask reallocation finished) */
       RRS_LV,       /* LV running, not paused, not lv_bounce */
       RRS_FFAST,    /* FIRE proven healthy by the frames of the epoch (12 full in a row, >= 20 fps) */
       RRS_PR0,      /* FIRE recovery finished (pr_state 0) */
       RRS_REL,      /* lock released */
       RRS_WHY,      /* last non-zero RRW_* mask before the release */
       RRS_END,      /* 1 REC_READY, 2 released without REC_READY (cap), 3 new REC before the release (Movie Restart) */
       RRS_MST,      /* mlvl_rec_state() at the release (0xFFFFFFFF = mlv_lite without the export) */
       RRS_KT0,      /* overlay REC episode (Saving clip): start */
       RRS_KMS,      /* ... cover duration ms (0 = cover did not run / still running) */
       RRS_KZIV,     /* ... LV_SLOZENO (live) ms from the cover start, 0 = not reached */
       RRS_KTOK,     /* ... owner done (= lock released) ms from the cover start */
       RRS_KEND,     /* ... end of cover: char 'L' LV_SLOZENO, 'C' cap, 'R' REC, 'M' menu, 'U' usurped (handover), 'V' video out (HDMI change) */
       RRS_KKEYS,    /* ... keys swallowed under the cover (KL1) */
       RRS_NCAP,     /* cumulative since power-on: releases by the cap */
       RRS_NEAT,     /* cumulative: REC / LV keys swallowed by the lock OUTSIDE the cover (lvfix_keypress) */
       RRS_N };
enum { RRW_MLV = 2, RRW_MEM = 4, RRW_LV = 8, RRW_FIRE = 16 };   /* reasons why REC_READY does not hold (RRS_WHY); bit 1 = former floor, unused */

/* ZB2 / ZB3: zoom bounce x1 -> x5 -> x1. Global array lvfix_zb[ZB_N] (same pattern as lvfix_rrs; the lvdbg probe ZB2 and
 * lvtest ZBS read it through a weak symbol), cumulative since power-on, RAM only. New entries only BEFORE ZB_N. */
enum { ZB_N0 = 0,    /* lvg_bounce completed (count) */
       ZB_A5,        /* last lvg_bounce: x5 ack (1 = ack, 0 = timeout 1000 ms) */
       ZB_M5,        /* ... x5 wait time (ms) */
       ZB_A1,        /* ... x1 ack */
       ZB_M1,        /* ... x1 wait time (ms) */
       ZB_TO,        /* lvg_bounce: wait timeouts in total */
       ZB_SRC,       /* last lvg_bounce: source (LVG_* of lvfix; ZB_SRC_CR = crop_rec only in the probe phases) */
       ZB_WHY,       /* ... reason (argument of lvg_bounce; ZBS: 0x5A0000 | block << 8 | i) */
       ZB_GSEEN,     /* gate ZB3 (lvfix_zb_wait_x1): calls (lvfix and crop_rec) */
       ZB_GSUB,      /* ... used (switch 1, addresses match, LV, not PropMgr / GuiMainTask) */
       ZB_GOK,       /* ... predicate P_x1 met */
       ZB_GTO,       /* ... cap reached (x1 anyway = behaviour without the gate) */
       ZB_GAB,       /* ... aborted / not used (power switch, SHUT_REQ, end of LV, REC, task) */
       ZB_GADR,      /* ... address self-check failed => fixed 100 ms */
       ZB_GW,        /* last gate call: waited ms (0 = not used) */
       ZB_GR,        /* ... result ZBG_* */
       ZB_GMAX,      /* ... longest wait ms */
       ZB_ADR,       /* last self-check (lvfix_zb.h zb_adr): mask of mismatching entries, 0 = OK */
       ZB_SSEEN,     /* switch lvg_stress: bounce TEST evaluated with the switch on */
       ZB_SSUB,      /* ... cap LVG_MAX_MIN / 60 s lifted (the bounce would otherwise be postponed) */
       ZB_N };
enum { ZBG_NONE = 0, ZBG_OK, ZBG_TO, ZBG_AB, ZBG_ADR, ZBG_OFF, ZBG_TASK };   /* ZB_GR: 1 predicate, 2 cap, 3 aborted, 4 addresses, 5 switch 0, 6 task PropMgr / GuiMainTask */
#define ZB_SRC_CR 7   /* source of the probe phases: crop_rec cm_lv_apply_menu (LVG_* of lvfix 0..6) */

const struct lvfix_api *lvfix_get_api(int ver);

/* -- shared helpers (both modules) -- */

/* number of DryOS tasks (the task table is full from boot: 101/104) - read only, struct = task_attr_str (src/tasks.h) */
extern unsigned int task_max;
extern int is_taskid_valid(int unk, int task_id, void *task_attr);
typedef struct { unsigned int entry, args, stack, size, used; char *name; unsigned int off_18, flags; unsigned char wait_id, pri, state, fpu; unsigned int id; } tattr_t;
static inline int task_is_ml(const char *nm) { return nm[0] >= 'a' && nm[0] <= 'z' && strcmp(nm, "idle") && strcmp(nm, "systemtask"); }
static inline void tasks_count(int *all, int *ml)
{
    tattr_t a; *all = 0; *ml = 0;
    for (int id = 1; id <= (int)task_max; id++) {
        if (is_taskid_valid(1, id, &a) != 0) continue;
        (*all)++; if (task_is_ml(a.name ? a.name : "?")) (*ml)++;
    }
}

#include "ld_spin.h"   /* loading icon (shared with crop_rec) */

/* Histogram window hook of the native 3x3 LCD sets - export lvfix_hfrw[HFRW_N] (lvfix.c hfr_hb_job, lvtest line HW1). Cumulative counters unless noted. */
enum { HFRW_JOBS,    /* develop jobs seen with the window held */
       HFRW_FIX,     /* Canon's window corrected */
       HFRW_PRE,     /* Canon's window before the last correction (y0 << 16 | h) */
       HFRW_LAST,    /* develop jobs between the last correction and the control loop */
       HFRW_MAX,     /* longest of them */
       HFRW_OVER,    /* more than 4 of them = the display would have stopped without the hook */
       HFRW_N };
/* HD7: HDMI 1080 in Canon 720p 3x3 HFR - export lvfix_hd7[HD7_N] (lvfix.c block HD7, lvtest part 24 on HDMI). Cumulative counters unless noted. */
enum { HD7_SEEN = 0, HD7_ON, HD7_KEYMISS, HD7_OFF, HD7_GEO, HD7_XW, HD7_YW, HD7_GODD, HD7_HW, HD7_RB,   /* 0..9: ticks with a target, taken, row (2,0) not native at take,
                                                                                                   * restored, geometry writes, x / y writes, odd gate while live, window writes, read-back bad */
       HD7_BN, HD7_BVER, HD7_BFILL, HD7_BDIRTY, HD7_BCLEAN, HD7_EDCH, HD7_TK, HD7_LGATE, HD7_MI, HD7_P5,   /* 10..19: bases learned (now), verified (now), band fills, fills with image in the
                                                                                                   * band before / black, EDMAC0 end changes / rl ticks while (2,0) is live, last gate, mi1 << 16 | mi2, p5 (last) */
       HD7_BASE0, HD7_DISP, HD7_HREST, HD7_TOK,   /* 20..23: first verified base, last displayed buffer, LCD window restore skipped on HDMI (hp1_off), last token prepared */
       HD7_HBJ, HD7_HBF, HD7_HBP,   /* 24..26: develop jobs seen by the histogram window hook with row (2,0) armed, windows corrected there, Canon's window before (w << 16 | h) */
       HD7_N };

/* FACE3: export lvfix_face3[FACE3_N] (lvfix_m0.inc face3_tick, lvtest). Cumulative unless noted. */
enum { FACE3_OUT = 0,   /* now: C0F11410, FaceYuv size (h-1 << 16 | w-1), right = 0x011D01AB */
       FACE3_SHORT,     /* ctl_task ticks with a short image */
       FACE3_REL,       /* end markers cleared (lvface released) */
       FACE3_N };

/* 1x1 canvas on HDMI: export lvfix_x5cv_n[X5F_N] (lvtest, kit). Cumulative unless noted. */
enum { X5F_ZN = 0,    /* zoom copies (frames) */
       X5F_ZUS,       /* sum of the zoom copy times [us] (wraps) */
       X5F_ZMX,       /* longest zoom copy [us] since the last geometry takeover */
       X5F_ACT,       /* now: te2 canvas of the active write 0 = no zoom (X5HC / none), 1 = X5HZ, 8 = T4 */
       X5F_GATE,      /* now: gate C0F04010 of the active zoom canvas ((H-1) << 16 | 2W), 0 = no zoom */
       X5F_TAKE,      /* copy geometry takeovers at the restart boundary (x5z_tick) */
       X5F_DL,        /* DeadLine frames during REC with preview (as kc_c[0]) */
       X5F_T4A,       /* T4: canvases set up at LV init (t4_ssd) */
       X5F_T4F,       /* T4: frames started with a T4 canvas */
       X5F_T4D,       /* T4: start selector switched 4 -> 3 (once per LV init) */
       X5F_T4R,       /* T4: last refusal at LV init: 0 none, 1 no hook, 2 fallback tripped, 3 no x5 canvas on HDMI, 4 zoom copy active, 5 no row */
       X5F_N };

#endif
