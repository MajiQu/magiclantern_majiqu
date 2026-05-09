/*
 * cam_dump — standalone register + YUV buffer dumper for 5D3 portrait/1x3 debugging.
 *
 * Ported from magiclantern_asintes_old/modules/mlv_lite/mlv_lite.c
 * Original: portrait_display_task, raw_rec_polling_cbr dump section, RATE key handler.
 *
 * Pipeline:
 *   cam_dump_task  →  pt_tq (trigger queue)  →  VSYNC captures  →  pt_dq (dump queue)
 *   →  polling_cbr writes files to B:/ML/LOGS/ (or A:/ML/LOGS/)
 *
 * Dump reasons (single char in filename and header):
 *   R = RATE button (manual)
 *   T = preset transition (0↔1)
 *   G = GD ON→OFF
 *   g = GD OFF→ON
 *   S = 08184 sweep step (sweep_val = value written)
 *   P = periodic (every 60s while in 1x3)
 *   C = Canon buffer change (GD=OFF buffer switch detected)
 *
 * Register layout (118 entries, r[]):
 *   [0-1]   lv_dispsize, video_mode_fps
 *   [2-11]  sensor/timing: 06800 06804 06808 0680C 1A00C 04210 04214 06014 0713C 04000
 *   [12-17] ch0 config:    38000 38004 38008 3800C 38024 38064
 *   [18-23] ch0 H/V:       38070 38078 3807C 38080 38094 380A0
 *   [24-27] ch0 scaler:    383D4 383DC 383E0 383E4
 *   [28-31] ch0 extended:  38934 38960 389A4 389B4
 *   [32-37] display comp:  B000 B004 B054 B058 B064 B070
 *   [38-43] ch1 config:    38800 38804 38808 3880C 38824 38864
 *   [44-49] ch1 H/V:       38870 38878 3887C 38880 38894 388A0
 *   [50-53] ch1 scaler:    388D4 388DC 38BD4 38BDC
 *   [54-57] ch1 extended:  39134 39160 391A4 391B4
 *   [58-59] code:          EngDrvOut_instr engio_write_instr
 *   [60-63] buffers/rb:    BufBase PortBuf 38064_rb 38864_rb
 *   [64-71] soft vars:     res_x res_y max_x max_y skip_x skip_y raw_aw raw_ah
 *   [72-77] YUV/scaler:    11BCC 11B8C 11BC8 B074 B0DC 11B9C
 *   [78-87] EDMAC:         08184 08000 04908 B074_rb 04910 04900 08188 0818C 08190 08180
 *   [88-94] EDMAC24/bufs:  26808 26810 04208 04A08 04210 3B038 3B088
 *   [95-102] EDMAC10/21/28 state/addr/size
 *   [103-106] Canon display struct P+0 P+8 P+12 P+16
 *   [107]   11ACC (YUV_LV_S_V)
 *   [108-111] EDMAC size_b: 04914 04A14 26514 26C14
 *   [112-115] HIV extended: 08194 08198 0819C 081A0
 *   [116-117] YUV_LV ext:   04218 0421C
 *   [118-120] H1st input:  08024 08030 08038
 *   [121-128] RSZ stage1:  11508 1150C(ratio) 11510 11514 11518 1151C 11520 11524
 *   [129-136] RSZ stage2:  11548 1154C(ratio) 11550 11554 11558 1155C 11560 11564
 *   [137-138] RSZ mode:    11110 11114
 *   [139-156] IPIPE keys:  1124C 11254 11310 11314 11348 11354 11394 11448
 *                           11450(INPUT!) 11594 118B0 118D4 118D8 1192C
 *                           11A88 11A9C 11AC8 11ADC (W3 single + resize banks)
 */

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <bmp.h>
#include <propvalues.h>
#include <vram.h>
#include <raw.h>
#include <zebra.h>
#include <patch.h>

/* ---- External symbols resolved at runtime ---- */

/* crop_rec exports this; 0 = FHD, 1 = 1x3 portrait.
 * Declared weak so cam_dump loads even without crop_rec. */
extern int __attribute__((weak)) crop_preset_index;

/* v58 diagnostic: crop_rec override trace (currently scaler S2b = 0xC0F1155C).
 * pre/post/writes exposed by crop_rec via volatile globals. */
extern volatile uint32_t __attribute__((weak)) crop_ovr_pre;
extern volatile uint32_t __attribute__((weak)) crop_ovr_post;
extern volatile uint32_t __attribute__((weak)) crop_ovr_writes;
extern volatile int      __attribute__((weak)) v129_c0f3b_writes;
/* v148 engio batch list audit (defined in crop_rec.c) */
extern volatile uint32_t __attribute__((weak)) engio_audit_total;
extern volatile uint32_t __attribute__((weak)) engio_audit_3b_count;
extern volatile uint32_t __attribute__((weak)) engio_audit_3b_last_buf;
extern volatile uint32_t __attribute__((weak)) engio_audit_3b_last_reg;
extern volatile uint32_t __attribute__((weak)) engio_audit_3b_last_val;
extern volatile uint32_t __attribute__((weak)) engio_audit_b070_count;
extern volatile uint32_t __attribute__((weak)) engio_audit_b070_last_buf;

/* v150/v151 LVx1_StartPreproPath passive hook (FUN_00491720) — captures
 * path_param[0,8,10,14,16] + dereferences pp[14] (bulk-copy to FIFO 0xC0F08204)
 * and pp[16] (8 dwords to regs 0xC0F08D70..0xC0F08D8C). */
extern volatile uint32_t __attribute__((weak)) lvx1_hits;
extern volatile uint32_t __attribute__((weak)) lvx1_last_param0;
extern volatile uint32_t __attribute__((weak)) lvx1_last_param8;
extern volatile uint32_t __attribute__((weak)) lvx1_last_param10;
extern volatile uint32_t __attribute__((weak)) lvx1_last_param14;
extern volatile uint32_t __attribute__((weak)) lvx1_last_param16;
extern volatile uint32_t __attribute__((weak)) lvx1_p16_d0; extern volatile uint32_t __attribute__((weak)) lvx1_p16_d1;
extern volatile uint32_t __attribute__((weak)) lvx1_p16_d2; extern volatile uint32_t __attribute__((weak)) lvx1_p16_d3;
extern volatile uint32_t __attribute__((weak)) lvx1_p16_d4; extern volatile uint32_t __attribute__((weak)) lvx1_p16_d5;
extern volatile uint32_t __attribute__((weak)) lvx1_p16_d6; extern volatile uint32_t __attribute__((weak)) lvx1_p16_d7;
extern volatile uint32_t __attribute__((weak)) lvx1_p14_d0; extern volatile uint32_t __attribute__((weak)) lvx1_p14_d1;
extern volatile uint32_t __attribute__((weak)) lvx1_p14_d2; extern volatile uint32_t __attribute__((weak)) lvx1_p14_d3;
extern volatile uint32_t __attribute__((weak)) lvx1_p14_d4; extern volatile uint32_t __attribute__((weak)) lvx1_p14_d5;
extern volatile uint32_t __attribute__((weak)) lvx1_p14_d6; extern volatile uint32_t __attribute__((weak)) lvx1_p14_d7;
/* v152 α: Bilal-style preview override counters */
extern volatile uint32_t __attribute__((weak)) v152_check_calls;
extern volatile uint32_t __attribute__((weak)) v152_writes;
extern volatile uint32_t __attribute__((weak)) v152_last_3b074_pre;
extern volatile uint32_t __attribute__((weak)) v152_last_3b074_target;
extern volatile uint32_t __attribute__((weak)) v152_last_383d4_pre;
/* v163: passive ping-pong recon counters */
extern volatile uint32_t __attribute__((weak)) v163_04908_changes;
extern volatile uint32_t __attribute__((weak)) v163_04A08_changes;
extern volatile uint32_t __attribute__((weak)) v163_04A10_changes;
extern volatile uint32_t __attribute__((weak)) v163_04908_last;
extern volatile uint32_t __attribute__((weak)) v163_04A08_last;
extern volatile uint32_t __attribute__((weak)) v163_04A10_last;
/* v170 zoom_lock dual A+B PathDrive hijack — passive diagnostic */
extern volatile unsigned int __attribute__((weak)) v170_A_hits;
extern volatile unsigned int __attribute__((weak)) v170_A_overrides;
extern volatile unsigned int __attribute__((weak)) v170_A_last_canon;
extern volatile unsigned int __attribute__((weak)) v170_A_last_forced;
extern volatile unsigned int __attribute__((weak)) v170_B_hits;
extern volatile unsigned int __attribute__((weak)) v170_B_overrides;
extern volatile unsigned int __attribute__((weak)) v170_B_last_in;
extern volatile unsigned int __attribute__((weak)) v170_B_last_outptr;
extern volatile unsigned int __attribute__((weak)) v170_B_last_forced;
extern volatile unsigned int __attribute__((weak)) v175_writes;
extern volatile unsigned int __attribute__((weak)) v175_skips;
extern volatile unsigned int __attribute__((weak)) v182_hits;
extern volatile unsigned int __attribute__((weak)) v182_subst;
extern volatile unsigned int __attribute__((weak)) v191_batch_hits;
extern volatile unsigned int __attribute__((weak)) v191_batch_3b_seen;
extern volatile unsigned int __attribute__((weak)) v191_batch_subst;
extern volatile unsigned int __attribute__((weak)) v191_last_3b054;
extern volatile unsigned int __attribute__((weak)) v191_last_3b070;
extern volatile unsigned int __attribute__((weak)) v191_last_3b074;
extern volatile uint32_t __attribute__((weak)) v163_04908_first;
extern volatile uint32_t __attribute__((weak)) v163_04A08_first;
extern volatile uint32_t __attribute__((weak)) v163_04A10_first;
extern volatile uint32_t __attribute__((weak)) v163_polls;
/* v164: per-stage write counters */
extern volatile uint32_t __attribute__((weak)) v164_writes_A;
extern volatile uint32_t __attribute__((weak)) v164_writes_B;
extern volatile uint32_t __attribute__((weak)) v164_writes_C;
extern volatile uint32_t __attribute__((weak)) v164_writes_D;
extern volatile uint32_t __attribute__((weak)) v164_writes_E;
extern volatile uint32_t __attribute__((weak)) v164_writes_F;
extern volatile uint32_t __attribute__((weak)) v164_writes_G;
extern volatile uint32_t __attribute__((weak)) v164_stage_seen;

/* v127: compositor cfg hook diagnostic */
extern volatile uint32_t __attribute__((weak)) compositor_module_sig;
extern volatile int      __attribute__((weak)) compositor_hook_hits;
extern volatile uint32_t __attribute__((weak)) compositor_hook_param1;
extern volatile uint32_t __attribute__((weak)) compositor_hook_p4_orig;
extern volatile uint32_t __attribute__((weak)) compositor_hook_p6_orig;
extern volatile uint32_t __attribute__((weak)) compositor_hook_p1e_orig;
extern volatile uint32_t __attribute__((weak)) compositor_hook_p1f_orig;

/* mlv_lite internal vars — weak, address is 0 if mlv_lite not loaded */
extern int __attribute__((weak)) res_x;
extern int __attribute__((weak)) res_y;
extern int __attribute__((weak)) max_res_x;
extern int __attribute__((weak)) max_res_y;
extern int __attribute__((weak)) skip_x;
extern int __attribute__((weak)) skip_y;
/* Read weak var safely: if symbol unresolved its address is 0 → return 0 */
#define WEAK_READ(v) (&(v) ? (v) : 0)

/* 5D3.123: Canon displayed YUV422 buffer pointer (platform/5D3.123/consts.h).
 * Double-pointer, simplified for non-HDMI (hdmi_code < 5). */
#define PORTRAIT_DISP_BUF_ADDR (*(uint32_t*)(*(uint32_t*)(0x24758) + 4))

/* ---- Write trace (wtrace) ------------------------------------------------
 *
 * Detects and logs HW register changes each VSYNC.
 * Method: compare actual MMIO value (direct read) with last-known value.
 *
 * Classification:
 *   'E' = both HW and shamem changed   → written via EngDrvOut or engio_write
 *   'D' = HW changed but shamem did NOT → Canon direct MMIO write (bypasses hooks)
 *   'S' = shamem changed but HW did NOT → shadow-only update (shouldn't happen normally)
 *
 * No modifications to crop_rec needed — standalone detection via MMIO polling.
 * -------------------------------------------------------------------------*/

static const uint32_t wtrace_regs[] = {
    /* v62 note: 0xC0F04908 / 0xC0F04A08 dočasně removed — per-VSYNC writes
     * zaplnily WTRACE_N=512 ring a přepsaly všechny 1394/124C/151C/155C entries.
     * Přidat zpět až po vyřešení IPIPE overwrite zdroje. */
    0xC0F04900,  /* EDMAC#9  ctrl — channel enable/mode              */
    0xC0F04208,  /* EDMAC#24 src  — LVSRC address                   */
    0xC0F06804,  /* sensor timing — portrait vs landscape indicator  */
    0xC0F38064,  /* CH0 enable                                       */
    0xC0F383DC,  /* CH0 scaler end                                   */
    0xC0F0818C,  /* HIV_H — horizontal scaler width                  */
    0xC0F04910,  /* EDMAC#9 size — lines×bytes_per_line              */
    0xC0F38434,  /* layer 3 packed write (FUN_0xFF690080 always)     */
    0xC0F38444,  /* layer 3 packed write (FUN_0xFF690080 always)     */
    0xC0F08184,  /* HIV_V_SIZE — Bilal warning reg                   */
    0xC0F08188,  /* HIV aux config                                   */
    0xC0F08190,  /* HIV aux config                                   */
    0xC0F0814C,  /* HIV mode/control                                 */
    0xC0F37AE4,  /* StartPreproPath 37A (Codex)                      */
    0xC0F37B08,  /* StartPreproPath 37B (Codex)                      */
    0xC0F38070,  /* CH0 H/V timing (pipeline geometry)               */
    0xC0F38078,  /* CH0 H/V timing                                   */
    0xC0F11394,  /* IPIPE2 output dim  FHD=04f9076f, 1x3-target=0922076f */
    0xC0F1124C,  /* IPIPE1 input dim   FHD=04ff077f (1279×1919)       */
    0xC0F1151C,  /* RSZ_S1b input dim  FHD=04ff076f, portrait=0922076f */
    0xC0F1155C,  /* RSZ_S2b input dim  FHD=04f9076f, portrait=0922076f */
};
#define WTRACE_NREGS (sizeof(wtrace_regs) / sizeof(wtrace_regs[0]))

#define WTRACE_N 512
struct wtrace_entry {
    int32_t  ms_rel;  /* ms since wtrace_init(), negative = before init */
    uint16_t reg;     /* low 16 bits of 0xC0Fxxxx register address     */
    char     src;     /* 'E' / 'D' / 'S' — see above                   */
    char     pad;
    uint32_t val;     /* new value observed in HW                       */
};

static struct wtrace_entry wtrace_buf[WTRACE_N];
static volatile int        wtrace_w       = 0;   /* monotonic write counter */

/* v168 ring buffer — captures every vt_ptr / dispsize change at VSYNC rate (~30Hz).
 * 32-entry circular buffer dumped on each cam_dump frame. */
#define V168_RING_SIZE 32
static volatile uint32_t v168_frame_ctr = 0;
static volatile uint32_t v168_ring_seq[V168_RING_SIZE];      /* frame ordinal */
static volatile uint32_t v168_ring_vtptr[V168_RING_SIZE];
static volatile uint32_t v168_ring_vtslot[V168_RING_SIZE];   /* vtable[+0x14] = current HW configurator */
static volatile int      v168_ring_disp[V168_RING_SIZE];
static volatile int      v168_ring_idx = 0;
static volatile uint32_t v168_last_vtptr = 0xDEADBEEF;
static volatile int      v168_last_disp  = -1;

/* v174 per-VSYNC shadow change counters + last-seen values.
 * Tracks how aggressively EEKO re-emits values to known mode-dependent
 * preview registers. High change rate = EEKO writes per frame; low = on
 * mode transitions only. Helps decide hooking timing strategy. */
static volatile uint32_t v174_vsync_count   = 0;
static volatile uint32_t v174_shadow_base   = 0;
static volatile uint32_t v174_last_11354    = 0xFFFFFFFF;
static volatile uint32_t v174_last_11394    = 0xFFFFFFFF;
static volatile uint32_t v174_last_11450    = 0xFFFFFFFF;
static volatile uint32_t v174_last_04210    = 0xFFFFFFFF;
static volatile uint32_t v174_chg_11354     = 0;
static volatile uint32_t v174_chg_11394     = 0;
static volatile uint32_t v174_chg_11450     = 0;
static volatile uint32_t v174_chg_04210     = 0;
static uint32_t            wtrace_hw [WTRACE_NREGS];
static uint32_t            wtrace_sha[WTRACE_NREGS];
static int32_t             wtrace_t0  = 0;        /* ms timestamp at init    */

/* (Re-)initialise: snapshot current HW and shadow values, reset timer.
 * Call on LV enter / preset transition. */
static void wtrace_init(void)
{
    wtrace_t0 = (int32_t)get_ms_clock();
    wtrace_w  = 0;
    for (int i = 0; i < (int)WTRACE_NREGS; i++) {
        wtrace_hw [i] = *(volatile uint32_t*)wtrace_regs[i];
        wtrace_sha[i] = shamem_read(wtrace_regs[i]);
    }
}

/* Poll for changes — called each VSYNC (cam_dump_vsync_cbr). */
static void wtrace_poll(void)
{
    int32_t now = (int32_t)get_ms_clock();
    for (int i = 0; i < (int)WTRACE_NREGS; i++) {
        uint32_t hw  = *(volatile uint32_t*)wtrace_regs[i];
        uint32_t sha = shamem_read(wtrace_regs[i]);

        if (hw == wtrace_hw[i] && sha == wtrace_sha[i])
            continue;

        int idx = wtrace_w % WTRACE_N;
        wtrace_buf[idx].ms_rel = now - wtrace_t0;
        wtrace_buf[idx].reg    = (uint16_t)(wtrace_regs[i] & 0xFFFF);
        wtrace_buf[idx].val    = hw;

        if (hw != wtrace_hw[i] && sha != wtrace_sha[i])
            wtrace_buf[idx].src = 'E';   /* both changed  → EngDrvOut/engio */
        else if (hw != wtrace_hw[i])
            wtrace_buf[idx].src = 'D';   /* HW only       → direct MMIO write */
        else
            wtrace_buf[idx].src = 'S';   /* shadow only   → unexpected         */

        wtrace_w++;
        wtrace_hw [i] = hw;
        wtrace_sha[i] = sha;
    }
}

/* ---- Sensor block descriptors (read-only scan) ---- */

static const struct { uint32_t base; int count; } sen_blocks[] = {
    {0xC0F04000, 128},  /* EDMAC / sensor input: 04000..041FC */
    {0xC0F04200,  64},  /* readout setup: 04200..042FC */
    {0xC0F06000,  64},  /* CMOS config: 06000..060FC (0x06014) */
    {0xC0F06800,  64},  /* sensor mode: 06800..068FC (0x06800-0x0680C) */
    {0xC0F07100,  64},  /* pixel clock / timing: 07100..071FC (0x0713C) */
    {0xC0F38000, 256},  /* CH0 pipeline full sweep: 38000..383FC */
    {0xC0F38400,  80},  /* CH0 layer 3 follow-up: 38400..3853C (Codex: 0xFF690080) */
    {0xC0F37AE0,  16},  /* StartPreproPath 37A/B: 37AE4, 37AF0, 37AFC, 37B08 (Codex) */
    {0xC0F08D70,   8},  /* StartPreproPath 08Dxx: 08D70..08D8C (Codex) */
    {0xC0F3B000, 128},  /* Display composite full: 3B000..3B1FC */
    {0xC0F26800,  32},  /* EDMAC channel #24 (HIV input): 26800..2687C (v20 2026-04-19) */
    /* 2026-04-24: post-HIV gap coverage — fill 0xC0F08400..0xC0F0FFFC hole.
     * Untouched until now; may contain YUV formatter source-rect regs relevant
     * to crop_lo 0 vs 14 schody diff. */
    {0xC0F08400, 512},  /* post-HIV area: 08400..09BFC (candidate: YUV fmt crop) */
    {0xC0F0F000, 256},  /* sensor/YUV scaler: 0F000..0F3FC */
    /* 2026-04-22: full C0F1 sweep — find 1x3 signature registers (EEKO range).
     * FPS timers (C0F06000-06024) excluded, already covered by C0F06000 block. */
    {0xC0F10000, 1024}, /* C0F1 sweep 0: low range 10000..10FFC (EEKO candidates) */
    {0xC0F11000, 1024}, /* C0F1 sweep 1: PREPRO/IPIPE full 11000..11FFC */
    {0xC0F12000, 1024}, /* C0F1 sweep 2: inter-stage 12000..12FFC */
    {0xC0F13000, 1024}, /* C0F1 sweep 3: display feeds 13000..13FFC */
};
#define SEN_BLOCKS_N  (sizeof(sen_blocks)/sizeof(sen_blocks[0]))

/* ---- Dump queue definitions ---- */

#define PT_NREGS   162
#define PT_HIV_N   256   /* 256 slots × 4 bytes = 0xC0F08000..0xC0F083FC (HIV H1st+H2nd) */
#define PT_SEN_N   5768  /* 5000 + 512 (08400) + 256 (0F000) = 5768 (2026-04-24 post-HIV gap) */
#define PT_DQSIZE    8
#define PT_TQSIZE    8

struct pt_dump_entry {
    uint32_t r[PT_NREGS];
    uint32_t hiv[PT_HIV_N];
    uint32_t sen[PT_SEN_N];
    /* Option C1a: LVx5/LVx1 PreproPath state struct snapshots (256 B each).
     * DAT_00494074 @ 0xFF494074 -> 0x00032958 (LVx5 path state)
     * DAT_00491544 @ 0xFF491544 -> 0x00032570 (LVx1 path state) */
    uint32_t lvx5_state[64];
    uint32_t lvx1_state[64];
    /* v20 2026-04-19: EDMAC#24 (HIV input DMA) config struct area.
     * Covers LVx1_Ta10_StartPreproPath RAM configs:
     *   0x000327B4 (DAT_0049308c), 0x000327E0 (DAT_0049347c cfg),
     *   0x0003280C (DAT_00493474), 0x00032838 (DAT_00493088), 0x00032880,
     *   0x000328B8. Plus tail for 60fps variant at 0x00032F30+. */
    uint32_t edmac24_cfg[128];   /* 512 B: 0x000327B0..0x000329AC */
    uint32_t sweep_val;
    int      wtrace_snap;  /* wtrace_w at time of capture → print last N entries */
    char     reason;
    uint8_t  gd;
    uint8_t  preset;
    uint8_t  pad;
};

struct pt_trig_entry {
    char     reason;
    uint32_t sweep_val;
};

static struct pt_dump_entry  pt_dq[PT_DQSIZE];
static volatile int          pt_dq_w       = 0;
static volatile int          pt_dq_r       = 0;
static volatile int          pt_dump_seq   = 0;
static uint32_t              pt_session_id = 0;
static volatile int          pt_write_allowed = 0;
static volatile int          pt_running       = 0;
static uint32_t              pt_p4_prev       = 0;
static int                   pt_p4_dumps      = 0;

static struct pt_trig_entry  pt_tq[PT_TQSIZE];
static volatile int          pt_tq_w   = 0;
static volatile int          pt_tq_r   = 0;

static volatile int          pt_sweep_req  = 0;
static volatile int          pt_rate_time  = 0;

/* ---- v132 (2026-04-27): Bilal H1st group HW override ---------------------
 *
 * Visual test ported from crop_rec v122 (kde produkoval "raw 2340 stable +
 * image mixer"). crop_rec je nyní clean asintes_orig (žádný override) —
 * experiment přesunut sem aby šlo zapnout/vypnout disablem cam_dump modulu
 * bez dotyku raw recording cesty.
 *
 * Cíl: zachytit YUV "mixer" obrazu pro vizuální analýzu. Dle obsahu pak
 * rozhodnout zda HW-only Bilal-style cesta má smysl pokračovat.
 *
 * Mechanism: EngDrvOutLV (Canon ENGIO command queue) — bezpečnější než
 * direct MMIO writy v VSYNC/polling (memory: pink top+bottom freeze v88).
 * Volá se z cam_dump_task každých ~100ms (10 iterací 10ms loopu).
 *
 * Guards: lv && is_movie_mode() && crop_preset_index==1 && !RECORDING.
 * Recording start → stop pushing (Canon vrátí natural FHD-style hodnoty,
 * raw zůstává stable).
 *
 * Bilal H1st group (10 regs, hodnoty z crop_rec v122 snapshotu) +
 * RSZ V step pair. v134: VŠECHNY páry high/low byte-swapped (test
 * hypotézy stride mismatch / orientation flip).
 * --------------------------------------------------------------------------*/

/* v138: kompletní IPIPE V-dim coverage v 0x11xxx bank. v137 dokázalo:
 * 11394+1151C+1155C propagují v shamem ale display = baseline → pipeline
 * read source jinde. Doplňuji 11254 (IPIPE1) + 11354 (IPIPE2.a) =
 * end-to-end V dim 2338 napříč celým IPIPE/RSZ řetězcem. Pokud i tohle
 * = baseline, definitivně potvrzeno: 0x11xxx je shamem-mirror display-inert,
 * další pivot na HIV bank (08xxx) nebo EDMAC infra. */
static const uint32_t h1st_override_regs[][2] = {
    { 0xC0F11254, 0x0922077F },  /* IPIPE1 V dim 2338 (FHD: 0x049B077F) NEW */
    { 0xC0F11354, 0x0922076F },  /* IPIPE2.a V dim 2338 (FHD: 0x04770770) NEW */
    { 0xC0F11394, 0x0922076F },  /* IPIPE2.b V dim 2338 (FHD: 0x04F9076F) */
    { 0xC0F11450, 0x0922077F },  /* IPIPE3 input height 2338 (FHD: 0x0437077F) */
    { 0xC0F1151C, 0x0922076F },  /* RSZ_S1b V dim 2338 (FHD: 0x04FF076F) */
    { 0xC0F1155C, 0x0922076F },  /* RSZ_S2b V dim 2338 (FHD: 0x04F9076F) */
    { 0xC0F11510, 0x000603C9 },  /* RSZ_S1 V step 5.94× (FHD: 0x00060222) */
    { 0xC0F11550, 0x000905AE },  /* RSZ_S2 V step 5.94× (FHD: 0x00090333) */
};
#define H1ST_NREGS (sizeof(h1st_override_regs)/sizeof(h1st_override_regs[0]))

static volatile int h1st_override_active  = 0;  /* 1 = pushing each ~100ms     */
static volatile int h1st_override_pushes  = 0;  /* total push iterations       */
static volatile int h1st_pending_dump     = 0;  /* >0 = countdown to auto-dump */

/* ---- WBITG hook (FUN_00499870) ---------------------------------------------
 *
 * 2026-05-03 STEP 1: zachytit fire-rate master B0xx writer během 1x3 LV.
 * Per project_b0xx_writer_fun499870.md: ARM funkce @ 0xFF499870, sig
 *   `void FUN_00499870(ushort *p1)` — bere ptr na 16-bit struct, packuje
 *   pole (low | hi<<16) s mask 0xfff0fff a volá EngDrvOut.
 *
 * Mapping struct→reg z decompile:
 *   0xC0F0B070 = (p1[0x1d] | p1[0x1e]<<16) & 0xfff0fff
 *
 * Hook = passive: jen čte regs[0] = R0 = ptr; loguje hits + struct fields.
 * STEP 2 (jiný build) = modifikovat *(ushort*)(regs[0]+0x3a) PŘED call.
 * --------------------------------------------------------------------------*/

static volatile int      wbitg_hook_hits  = 0;
static volatile uint32_t wbitg_struct_p1  = 0;
static volatile uint32_t wbitg_b070_lo    = 0;  /* struct[0x1d] @ off 0x3a */
static volatile uint32_t wbitg_b070_hi    = 0;  /* struct[0x1e] @ off 0x3c */
static volatile uint32_t wbitg_caller_pc  = 0;  /* PATCH_HOOK_CALLER() snap  */
static volatile int      wbitg_install_ret = -1; /* patch_hook_function rc   */
static volatile int32_t  wbitg_last_ms    = 0;  /* time of last hit (ms_rel) */

/* Alternate writer FUN_00499E14: (short *p1, int p2, uint p3). Per memory
 * project_b0xx_writer_fun499870 — stejné B0xx range, jiný struct path.
 *
 * 2026-05-03 v144 decompile mapping (DAT pool 0x499af0..0x499b38):
 *   B070 = (p1[2]  | p1[3]<<16)  & 0xfff0fff   ← p1[2]=src_lo, p1[3]=src_hi
 *   B074 = (p1[4]  | p1[5]<<16)  & 0xfff0fff
 *   B078 = (p1[6]  | p1[7]<<16)  & 0xfff0fff
 *   B07C = (p1[8]  | p1[9]<<16)  & 0xfff0fff
 *   B080 = (p1[10] | p1[11]<<16) & 0xfff0fff
 *   B06C = (p1[0]  | p1[1]<<16)  & 0xfff0fff   ← driven from struct head
 *   ... (B020..B068 v jiných polích, ne LV display dim)
 *
 * Hook reads p1[2]/[3] (B070 src), p1[4]/[5] (B074 src) → potvrzení mappingu.
 */
static volatile int      wbitg2_hook_hits  = 0;
static volatile uint32_t wbitg2_r0         = 0;
static volatile uint32_t wbitg2_r1         = 0;
static volatile uint32_t wbitg2_r2         = 0;
static volatile uint32_t wbitg2_caller_pc  = 0;
static volatile int      wbitg2_install_ret = -1;
static volatile int32_t  wbitg2_last_ms    = 0;
static volatile uint32_t wbitg2_b070_src   = 0;  /* (p1[3]<<16)|p1[2] before mask */
static volatile uint32_t wbitg2_b074_src   = 0;

/* STEP 2 (2026-05-03 v145): aktivní override struct[2]/[3] PŘED FUN_00499E14
 * call. Pokud lo|hi != 0 → hook píše hodnoty do struct → funkce pak EngDrvOut
 * upraveným B070 = (lo | hi<<16) & 0xfff0fff. Default OFF (= passive observe).
 *
 * Toggle: 3× RATE press <600ms apart v 1x3 LV → ON/OFF flip.
 * Default test value: 0x0922 / 0x077F (desqueeze target V=2338, H=1919).
 *
 * Per memory project_display_chain_invariant: engio batch path se ukázal
 * INVARIANT pro display dim. FUN_00499E14 je nezávislá per-frame EngDrvOut
 * cesta — nemusí být pod stejným ban. Pokud display změní = breakthrough.
 * Pokud změna jen WB metering (špatná exp) = WBITG je opravdu jen WB.
 */
static volatile int      wbitg2_override_active = 0;
static volatile uint16_t wbitg2_override_lo  = 0x077F;  /* B070 H end target */
static volatile uint16_t wbitg2_override_hi  = 0x0922;  /* B070 V end target */
static volatile int      wbitg2_override_writes = 0;

static void wbitg_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t p = regs[0];           /* R0 = ushort *p1 (struct ptr)    */
    wbitg_struct_p1 = p;
    if (p) {
        /* struct fields are 16-bit; 0x1d index → byte offset 0x3a, 0x1e → 0x3c */
        wbitg_b070_lo = *(volatile uint16_t*)(p + 0x3a);
        wbitg_b070_hi = *(volatile uint16_t*)(p + 0x3c);
    }
    wbitg_caller_pc = (uint32_t)PATCH_HOOK_CALLER();
    wbitg_last_ms   = (int32_t)get_ms_clock() - wtrace_t0;
    wbitg_hook_hits++;
}

static void wbitg2_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t p = regs[0];
    wbitg2_r0 = p;
    wbitg2_r1 = regs[1];
    wbitg2_r2 = regs[2];
    if (p) {
        /* Read fields BEFORE override (so log shows what struct held). */
        uint16_t lo70 = *(volatile uint16_t*)(p + 4);
        uint16_t hi70 = *(volatile uint16_t*)(p + 6);
        uint16_t lo74 = *(volatile uint16_t*)(p + 8);
        uint16_t hi74 = *(volatile uint16_t*)(p + 10);
        wbitg2_b070_src = ((uint32_t)hi70 << 16) | lo70;
        wbitg2_b074_src = ((uint32_t)hi74 << 16) | lo74;

        /* STEP 2 override: pokud aktivní, přepíše struct[2]/[3] před call.
         * Funkce pak provede EngDrvOut(B070, (new_lo | new_hi<<16) & 0xfff0fff).
         * NE-přepisuju p1[4]/[5] (B074) — kdybych zlomil V scaling, fast backout. */
        if (wbitg2_override_active) {
            *(volatile uint16_t*)(p + 4) = wbitg2_override_lo;
            *(volatile uint16_t*)(p + 6) = wbitg2_override_hi;
            wbitg2_override_writes++;
        }
    }
    wbitg2_caller_pc = (uint32_t)PATCH_HOOK_CALLER();
    wbitg2_last_ms   = (int32_t)get_ms_clock() - wtrace_t0;
    wbitg2_hook_hits++;
}

/* === v183 SetEDmac chokepoint logger (Strategy A — DMA writer recon) ===
 *
 * Hook 0xFFA02DB8 = SetEDmac dispatcher (publicly stubbed in 5D3.123).
 * Entry: e92d40fe (STMFD SP!,{R1-R7,LR}). ARM mode.
 * Args (per project_setedmac_chokepoint): R0=chan, R1=addr, R2=geom*, R3=flags.
 * Geom layout: geom[0]=H, geom[12]=step, geom[24]=yn (yn/yb counters).
 *
 * Goal: see whether Canon reconfigures DMA channels on zoom transitions
 * (x1↔x5↔x10) and whether our 28-reg force makes Canon STILL issue x5
 * SetEDmac calls. If native x5 differs from forced-x5 → invisible state
 * found. Passive only — record + count, no modification.
 */

extern int lv_dispsize;

#define V183_RING 32  /* power-of-2 for & mask wrap */
#define V183_HIST 32  /* channels 0..31 cover named EDMAC slots */

typedef struct {
    int32_t  ms;
    uint8_t  chan;
    uint8_t  dispsize;
    uint16_t pad;
    uint32_t addr;
    uint32_t geom_ptr;
    uint32_t flags;
    uint32_t geom_h;
    uint32_t geom_step;
    uint32_t geom_yn;
    uint32_t caller_pc;
} v183_entry_t;

static volatile v183_entry_t v183_ring[V183_RING];
static volatile uint32_t     v183_ring_w     = 0;
static volatile uint32_t     v183_total      = 0;
static volatile uint32_t     v183_hist[V183_HIST];
static volatile int          v183_install_ret = -1;

static void setedmac_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t chan = regs[0];
    if (chan < V183_HIST) v183_hist[chan]++;
    v183_total++;

    uint32_t idx = v183_ring_w & (V183_RING - 1);
    v183_ring_w = (v183_ring_w + 1) & (V183_RING - 1);

    v183_ring[idx].ms        = (int32_t)get_ms_clock() - wtrace_t0;
    v183_ring[idx].chan      = (uint8_t)(chan & 0xff);
    v183_ring[idx].dispsize  = (uint8_t)lv_dispsize;
    v183_ring[idx].addr      = regs[1];
    v183_ring[idx].geom_ptr  = regs[2];
    v183_ring[idx].flags     = regs[3];
    v183_ring[idx].caller_pc = (uint32_t)PATCH_HOOK_CALLER();

    uint32_t gp = regs[2];
    /* Defensive: skip null/garbage/MMIO-ish addrs. RAM is typically
     * 0x00000000..0x80000000 on 5D3 but we exclude very low (<0x1000)
     * and ban 0xC0xxxxxx MMIO. Aligned 4. */
    if (gp >= 0x1000 && gp < 0xC0000000 && (gp & 3) == 0) {
        v183_ring[idx].geom_h    = MEM(gp + 0);
        v183_ring[idx].geom_step = MEM(gp + 12);
        v183_ring[idx].geom_yn   = MEM(gp + 24);
    } else {
        v183_ring[idx].geom_h    = 0;
        v183_ring[idx].geom_step = 0;
        v183_ring[idx].geom_yn   = 0;
    }
}

/* === v185 EngDrvOuts batch hook (Bilal 3rd tier — found on 5D3 2026-05-09) ===
 *
 * Hook 0xFF290F28 = EngDrvOuts. ROM-resident (below RAM_OFFSET).
 * Entry: e92d407c (STMFD SP!,{R2-R6,LR}). ARM mode.
 * Signature: EngDrvOuts(base_reg, val_array, num)
 *   R0 = base register addr (e.g. 0xC0F3A048)
 *   R1 = uint32_t* val array
 *   R2 = number of sequential registers from base
 *
 * Found via ROM string scan for "EngDrvOuts\0\0\0" preceding code @ 0xFF290F1B.
 * Bilal's repo doesn't have 5D3 ENG_DRV_OUTS — first time anyone has this.
 *
 * Why this matters: Canon writes 3A0xx mid-compositor regs through batch
 * (NOT single-reg engio), explaining why our v178/179 compositor overrides
 * were unstable. With this hook we can substitute val_array[i] BEFORE
 * function executes — exactly Bilal's preview lock approach.
 *
 * Passive logger first: identify which base addresses Canon uses during
 * x1↔x5↔x10 transitions (which 3A0xx and other ranges).
 */

#define V185_RING 32  /* power of 2 */
typedef struct {
    int32_t  ms;
    uint32_t base;
    uint32_t num;
    uint8_t  dispsize;
    uint8_t  pad[3];
    uint32_t v0, v1, v2, v3;  /* first 4 dwords of val_array */
    uint32_t caller_pc;
} v185_entry_t;

static volatile v185_entry_t v185_ring[V185_RING];
static volatile uint32_t     v185_ring_w     = 0;
static volatile uint32_t     v185_total      = 0;
static volatile uint32_t     v185_3axxx_count = 0;  /* hits where base in 0xC0F3A0xx */
static volatile uint32_t     v185_38xxx_count = 0;  /* hits where base in 0xC0F38xxx */
static volatile uint32_t     v185_11xxx_count = 0;  /* hits where base in 0xC0F11xxx */
static volatile int          v185_install_ret = -1;

static void engdrvouts_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t base = regs[0];
    uint32_t* vals = (uint32_t*)regs[1];
    uint32_t num   = regs[2];

    v185_total++;
    /* Range buckets — 0xC0F3Axxx mid-compositor (Bilal lever),
     * 0xC0F38xxx preview chain (5D3), 0xC0F11xxx IPIPE input */
    uint32_t hi = base & 0xFFFFF000;
    if (hi == 0xC0F3A000) v185_3axxx_count++;
    else if (hi == 0xC0F38000) v185_38xxx_count++;
    else if (hi == 0xC0F11000) v185_11xxx_count++;

    uint32_t idx = v185_ring_w & (V185_RING - 1);
    v185_ring_w = (v185_ring_w + 1) & (V185_RING - 1);

    v185_ring[idx].ms        = (int32_t)get_ms_clock() - wtrace_t0;
    v185_ring[idx].base      = base;
    v185_ring[idx].num       = num;
    v185_ring[idx].dispsize  = (uint8_t)lv_dispsize;
    v185_ring[idx].caller_pc = (uint32_t)PATCH_HOOK_CALLER();

    /* Defensive: read val_array[0..3] only if pointer looks sane */
    uint32_t va = (uint32_t)vals;
    if (va >= 0x1000 && va < 0xC0000000 && (va & 3) == 0) {
        v185_ring[idx].v0 = vals[0];
        v185_ring[idx].v1 = (num > 1) ? vals[1] : 0;
        v185_ring[idx].v2 = (num > 2) ? vals[2] : 0;
        v185_ring[idx].v3 = (num > 3) ? vals[3] : 0;
    } else {
        v185_ring[idx].v0 = 0;
        v185_ring[idx].v1 = 0;
        v185_ring[idx].v2 = 0;
        v185_ring[idx].v3 = 0;
    }
}

static inline void pt_tq_push(char reason, uint32_t sweep_val)
{
    int next = (pt_tq_w + 1) % PT_TQSIZE;
    if (next == pt_tq_r) return;  /* queue full, drop */
    pt_tq[pt_tq_w].reason    = reason;
    pt_tq[pt_tq_w].sweep_val = sweep_val;
    pt_tq_w = next;
}

/* ---- Dump task ---- */

static void cam_dump_task(void* unused)
{
    pt_session_id = (uint32_t)(get_seconds_clock() & 0xFFFF);
    static int prev_gd     = -1;
    static int prev_preset = -1;
    static int periodic_ctr = 0;

    /* 08184 sweep: binary-search HIV_V_SIZE to find correct portrait vertical scaling */
    static int sweep_step = -1;
    static int sweep_wait = 0;
    static const uint32_t sweep_vals[] = {
        0x000003B7, 0x00000437, 0x000004A5, 0x000004FA,  /* 0x04FA = portrait_lv_v() GD=OFF */
        0x00000525, 0x000005A0, 0x00000640, 0x00000700, 0x00000949
    };
    #define N_SWEEP_VALS 9

    while (pt_running)
    {
        int cur_preset = crop_preset_index;
        int cur_gd     = get_global_draw();

        /* Auto-trigger: preset transition */
        if (lv && prev_preset != -1 && prev_preset != cur_preset) {
            pt_tq_push('T', (uint32_t)cur_preset);
            wtrace_init();  /* reset trace on preset change */
        }

        /* Auto-trigger: GD transition */
        if (lv && prev_gd != -1 && cur_gd != prev_gd) {
            pt_tq_push(cur_gd ? 'g' : 'G', 0);
            wtrace_init();  /* reset trace on GD change */
        }

        prev_preset = cur_preset;
        prev_gd     = cur_gd;

        if (is_movie_mode() && lv && cur_preset == 1)
        {
            pt_write_allowed = 1;

            /* v147 BACKOUT auto-enable. Empirický důkaz z v146:
             * MMIO C0F0B070 = naše override 0x0922077F propaguje, ALE
             * shamem C0F3B070 = 0x04ff07c7 (display chain mirror) NEZMĚNĚNO.
             * 0xC0F3B0xx není psáno žádnou ROM instrukcí (0 literal hits) →
             * read-only HW status reflecting display chain compute, nelze
             * ovlivnit cestou FUN_00499E14. Zachován jen manual triple-RATE
             * toggle pro debugging; default OFF. */

            /* v139 PASSIVE MODE: aktivní EngDrvOutLV push DISABLED.
             * v138 push 8 IPIPE regs každých 100ms způsobil display freeze
             * (testováno 28.4 18:35-18:36, log pt0001_007_H 42 push iterací =
             * raw stable ALE LV freeze). Cam_dump teď JEN passive observer:
             * zaznamená shamem/MMIO state, ale neinjectuje žádné registers.
             * Pokud freeze zmizí → viník byl push mechanism. */
            static int h1st_push_ctr = 0;
            if (!RECORDING) {
                if (++h1st_push_ctr >= 10) {
                    h1st_push_ctr = 0;
                    /* DISABLED: for (int i = 0; i < (int)H1ST_NREGS; i++)
                     *               EngDrvOutLV(h1st_override_regs[i][0],
                     *                           h1st_override_regs[i][1]); */
                    h1st_override_pushes++;
                    if (!h1st_override_active) {
                        h1st_override_active = 1;
                        h1st_pending_dump    = 80;  /* ~800ms → auto YUV dump */
                    }
                }
                if (h1st_pending_dump > 0 && --h1st_pending_dump == 0) {
                    pt_tq_push('H', (uint32_t)h1st_override_pushes);
                }
            } else if (h1st_override_active) {
                h1st_override_active = 0;
                h1st_push_ctr        = 0;
            }

            /* Periodic dump every 60s while in 1x3 mode */
            if (++periodic_ctr >= 6000) {
                periodic_ctr = 0;
                pt_tq_push('P', 0);
            }

            /* 08184 sweep state machine
             * Entry: pt_sweep_req=1 (set by double RATE press in key handler)
             * Each step: wait 500ms → dump → advance */
            if (pt_sweep_req && sweep_step < 0) {
                pt_sweep_req = 0;
                sweep_step   = 0;
                sweep_wait   = 50;
                pt_tq_push('S', sweep_vals[0]);
            }
            if (sweep_step >= 0 && sweep_step < N_SWEEP_VALS) {
                if (sweep_wait > 0) {
                    sweep_wait--;
                } else {
                    pt_tq_push('S', sweep_vals[sweep_step]);
                    sweep_step++;
                    if (sweep_step < N_SWEEP_VALS) {
                        sweep_wait = 50;
                    } else {
                        sweep_step = -1;
                    }
                }
            }

            /* GD=OFF: detect Canon buffer change */
            if (!cur_gd) {
                static int p4_cooldown = 0;
                uint32_t actual_p4 = PORTRAIT_DISP_BUF_ADDR;
                if (pt_p4_prev && actual_p4 != pt_p4_prev && p4_cooldown == 0 && pt_p4_dumps < 2) {
                    pt_tq_push('C', actual_p4);
                    p4_cooldown = 100;
                    pt_p4_dumps++;
                }
                pt_p4_prev = actual_p4;
                if (p4_cooldown > 0) p4_cooldown--;
            }
        }
        else
        {
            pt_write_allowed = 0;
            pt_p4_prev   = 0;
            pt_p4_dumps  = 0;
            periodic_ctr = 0;
            /* v132: opustili jsme 1x3+LV → zastavit override, Canon vrátí natural */
            h1st_override_active = 0;
            h1st_pending_dump    = 0;
            /* v146: leave 1x3+LV → disable WBITG override, Canon resume native */
            wbitg2_override_active = 0;
        }
        msleep(10);
    }
    #undef N_SWEEP_VALS
}

/* ---- VSYNC capture — runs in LiveViewTask context via CBR_VSYNC ---- */

static unsigned int cam_dump_vsync_cbr(unsigned int unused)
{
    wtrace_poll();  /* sample HW registers for write detection */

    /* v174 per-VSYNC shadow timing.
     * Sample EEKO shadow values for mode-dependent preview registers.
     * Counts change events to quantify EEKO write rate. */
    {
        v174_vsync_count++;
        uint32_t base_ptr = MEM(0x01E02AD0);
        if (base_ptr >= 0x01000000 && base_ptr < 0xC0000000)
        {
            uint32_t base = MEM(base_ptr);
            if (base >= 0x01000000 && base < 0xC0000000)
            {
                v174_shadow_base = base;
                uint32_t v;
                v = MEM(base + 0x11354); if (v != v174_last_11354) { v174_last_11354 = v; v174_chg_11354++; }
                v = MEM(base + 0x11394); if (v != v174_last_11394) { v174_last_11394 = v; v174_chg_11394++; }
                v = MEM(base + 0x11450); if (v != v174_last_11450) { v174_last_11450 = v; v174_chg_11450++; }
                v = MEM(base + 0x04210); if (v != v174_last_04210) { v174_last_04210 = v; v174_chg_04210++; }
            }
        }
    }

    /* v168 ring — track vt_ptr / dispsize transitions every vsync */
    {
        v168_frame_ctr++;
        uint32_t cur_vtptr = MEM(0x000263CC);  /* PathDrive obj+0x18 = vtable_ptr */
        int cur_disp = lv_dispsize;
        if (cur_vtptr != v168_last_vtptr || cur_disp != v168_last_disp)
        {
            int idx = v168_ring_idx;
            v168_ring_seq[idx]    = v168_frame_ctr;
            v168_ring_vtptr[idx]  = cur_vtptr;
            v168_ring_vtslot[idx] = (cur_vtptr >= 0xFF000000 && cur_vtptr < 0xFFFFFF00)
                                    ? MEM(cur_vtptr + 0x14) : 0;
            v168_ring_disp[idx]   = cur_disp;
            v168_ring_idx = (idx + 1) % V168_RING_SIZE;
            v168_last_vtptr = cur_vtptr;
            v168_last_disp  = cur_disp;
        }
    }

    while (pt_tq_r != pt_tq_w)
    {
        int next_dq = (pt_dq_w + 1) % PT_DQSIZE;
        if (next_dq == pt_dq_r) break;  /* output queue full — try next VSYNC */

        struct pt_trig_entry *trig = &pt_tq[pt_tq_r];
        pt_tq_r = (pt_tq_r + 1) % PT_TQSIZE;

        struct pt_dump_entry *d = &pt_dq[pt_dq_w];
        uint32_t *r = d->r;
        d->reason      = trig->reason;
        d->sweep_val   = trig->sweep_val;
        d->wtrace_snap = wtrace_w;
        d->gd          = get_global_draw();
        d->preset      = crop_preset_index;

        /* Sensor / timing */
        r[0]  = lv_dispsize;
        r[1]  = video_mode_fps;
        r[2]  = shamem_read(0xC0F06800);
        r[3]  = shamem_read(0xC0F06804);
        r[4]  = shamem_read(0xC0F06808);
        r[5]  = shamem_read(0xC0F0680C);
        r[6]  = shamem_read(0xC0F1A00C);
        r[7]  = shamem_read(0xC0F04210);
        r[8]  = shamem_read(0xC0F04214);
        r[9]  = shamem_read(0xC0F06014);
        r[10] = shamem_read(0xC0F0713C);
        r[11] = shamem_read(0xC0F04000);

        /* ch0 pipeline config */
        r[12] = shamem_read(0xC0F38000);
        r[13] = shamem_read(0xC0F38004);
        r[14] = shamem_read(0xC0F38008);
        r[15] = shamem_read(0xC0F3800C);
        r[16] = shamem_read(0xC0F38024);
        r[17] = shamem_read(0xC0F38064);   /* ch0 pipeline enable */

        /* ch0 H/V timing */
        r[18] = shamem_read(0xC0F38070);
        r[19] = shamem_read(0xC0F38078);
        r[20] = shamem_read(0xC0F3807C);
        r[21] = shamem_read(0xC0F38080);
        r[22] = shamem_read(0xC0F38094);
        r[23] = shamem_read(0xC0F380A0);

        /* ch0 scaler / crop */
        r[24] = shamem_read(0xC0F383D4);
        r[25] = shamem_read(0xC0F383DC);
        r[26] = shamem_read(0xC0F383E0);
        r[27] = shamem_read(0xC0F383E4);

        /* ch0 extended */
        r[28] = shamem_read(0xC0F38934);
        r[29] = shamem_read(0xC0F38960);
        r[30] = shamem_read(0xC0F389A4);
        r[31] = shamem_read(0xC0F389B4);

        /* Display composite */
        r[32] = shamem_read(0xC0F3B000);
        r[33] = shamem_read(0xC0F3B004);
        r[34] = shamem_read(0xC0F3B054);
        r[35] = shamem_read(0xC0F3B058);
        r[36] = shamem_read(0xC0F3B064);
        r[37] = shamem_read(0xC0F3B070);

        /* ch1 pipeline config */
        r[38] = shamem_read(0xC0F38800);
        r[39] = shamem_read(0xC0F38804);
        r[40] = shamem_read(0xC0F38808);
        r[41] = shamem_read(0xC0F3880C);
        r[42] = shamem_read(0xC0F38824);
        r[43] = shamem_read(0xC0F38864);   /* ch1 pipeline enable */

        /* ch1 H/V timing */
        r[44] = shamem_read(0xC0F38870);
        r[45] = shamem_read(0xC0F38878);
        r[46] = shamem_read(0xC0F3887C);
        r[47] = shamem_read(0xC0F38880);
        r[48] = shamem_read(0xC0F38894);
        r[49] = shamem_read(0xC0F388A0);

        /* ch1 scaler / crop */
        r[50] = shamem_read(0xC0F388D4);
        r[51] = shamem_read(0xC0F388DC);
        r[52] = shamem_read(0xC0F38BD4);
        r[53] = shamem_read(0xC0F38BDC);

        /* ch1 extended */
        r[54] = shamem_read(0xC0F39134);
        r[55] = shamem_read(0xC0F39160);
        r[56] = shamem_read(0xC0F391A4);
        r[57] = shamem_read(0xC0F391B4);

        /* Code analysis: first instructions of EngDrvOut / engio_write */
        r[58] = *(volatile uint32_t*)0xFF290C80;
        r[59] = *(volatile uint32_t*)0xFF290F98;

        /* Canon display struct: *(0x24758) = P_LCD base, *(base+4) = display buffer */
        {
            uint32_t base = *(volatile uint32_t*)0x24758;
            r[60] = base;
            r[61] = base ? *(volatile uint32_t*)(base + 4)  : 0;
            r[103] = base ? *(volatile uint32_t*)(base + 0)  : 0;
            r[104] = base ? *(volatile uint32_t*)(base + 8)  : 0;
            r[105] = base ? *(volatile uint32_t*)(base + 12) : 0;
            r[106] = base ? *(volatile uint32_t*)(base + 16) : 0;
        }

        /* Readbacks */
        r[62] = shamem_read(0xC0F38064);
        r[63] = shamem_read(0xC0F38864);

        /* Software variables from mlv_lite (0 if mlv_lite not loaded) */
        r[64] = (uint32_t)WEAK_READ(res_x);
        r[65] = (uint32_t)WEAK_READ(res_y);
        r[66] = (uint32_t)WEAK_READ(max_res_x);
        r[67] = (uint32_t)WEAK_READ(max_res_y);
        r[68] = (uint32_t)WEAK_READ(skip_x);
        r[69] = (uint32_t)WEAK_READ(skip_y);
        r[70] = (uint32_t)(raw_info.active_area.x2 - raw_info.active_area.x1);
        r[71] = (uint32_t)(raw_info.active_area.y2 - raw_info.active_area.y1);

        /* YUV scaler registers */
        r[72] = shamem_read(0xC0F11BCC);
        r[73] = shamem_read(0xC0F11B8C);
        r[74] = shamem_read(0xC0F11BC8);
        r[107] = shamem_read(0xC0F11ACC);

        /* Composite display extra */
        r[75] = shamem_read(0xC0F3B074);
        r[76] = shamem_read(0xC0F3B0DC);
        r[77] = shamem_read(0xC0F11B9C);

        /* EDMAC registers */
        r[78] = shamem_read(0xC0F08184);
        r[79] = shamem_read(0xC0F08000);
        r[80] = shamem_read(0xC0F04908);
        r[81] = shamem_read(0xC0F3B074);
        r[82] = shamem_read(0xC0F04910);
        r[83] = shamem_read(0xC0F04900);
        r[84] = shamem_read(0xC0F08188);
        r[85] = shamem_read(0xC0F0818C);
        r[86] = shamem_read(0xC0F08190);
        r[87] = shamem_read(0xC0F08180);

        /* EDMAC#24 / buffer addresses */
        r[88] = shamem_read(0xC0F26808);
        r[89] = shamem_read(0xC0F26810);
        r[90] = shamem_read(0xC0F04208);
        r[91] = shamem_read(0xC0F04A08);
        r[92] = shamem_read(0xC0F04210);
        r[93] = shamem_read(0xC0F3B038);
        r[94] = shamem_read(0xC0F3B088);

        /* EDMAC#10 */
        r[95] = shamem_read(0xC0F04A00);
        r[96] = shamem_read(0xC0F04A10);

        /* EDMAC#21 */
        r[97]  = shamem_read(0xC0F26500);
        r[98]  = shamem_read(0xC0F26508);
        r[99]  = shamem_read(0xC0F26510);

        /* EDMAC#28 */
        r[100] = shamem_read(0xC0F26C00);
        r[101] = shamem_read(0xC0F26C08);
        r[102] = shamem_read(0xC0F26C10);

        /* EDMAC size_b (stride/skip bytes) */
        r[108] = shamem_read(0xC0F04914);
        r[109] = shamem_read(0xC0F04A14);
        r[110] = shamem_read(0xC0F26514);
        r[111] = shamem_read(0xC0F26C14);

        /* HIV extended */
        r[112] = shamem_read(0xC0F08194);
        r[113] = shamem_read(0xC0F08198);
        r[114] = shamem_read(0xC0F0819C);
        r[115] = shamem_read(0xC0F081A0);

        /* YUV_LV extended */
        r[116] = shamem_read(0xC0F04218);
        r[117] = shamem_read(0xC0F0421C);

        /* H1st scaler INPUT stage (found via LVx1_StartPreproPath decompile):
         *   0xC0F08024 = flags (0x1008/0x1108)
         *   0xC0F08030 = H input (raw sensor width)
         *   0xC0F08038 = V input (0x800|V_count raw) */
        r[118] = shamem_read(0xC0F08024);
        r[119] = shamem_read(0xC0F08030);
        r[120] = shamem_read(0xC0F08038);

        /* PREPRO resize stage 1: 0xC0F11508..0xC0F11524 */
        r[121] = shamem_read(0xC0F11508);
        r[122] = shamem_read(0xC0F1150C);  /* ratio: input|output<<16 */
        r[123] = shamem_read(0xC0F11510);
        r[124] = shamem_read(0xC0F11514);
        r[125] = shamem_read(0xC0F11518);
        r[126] = shamem_read(0xC0F1151C);
        r[127] = shamem_read(0xC0F11520);
        r[128] = shamem_read(0xC0F11524);

        /* PREPRO resize stage 2: 0xC0F11548..0xC0F11564 */
        r[129] = shamem_read(0xC0F11548);
        r[130] = shamem_read(0xC0F1154C);  /* ratio: input|output<<16 */
        r[131] = shamem_read(0xC0F11550);
        r[132] = shamem_read(0xC0F11554);
        r[133] = shamem_read(0xC0F11558);
        r[134] = shamem_read(0xC0F1155C);
        r[135] = shamem_read(0xC0F11560);
        r[136] = shamem_read(0xC0F11564);

        /* PREPRO mode + input path */
        r[137] = shamem_read(0xC0F11110);
        r[138] = shamem_read(0xC0F11114);

        /* Image pipeline key registers (from FHD scan analysis) */
        r[139] = shamem_read(0xC0F1124C);  /* output dims? FHD=04ff077f (1280x1920) */
        r[140] = shamem_read(0xC0F11254);  /* input dims? FHD=049b077f */
        r[141] = shamem_read(0xC0F11310);  /* LCD V out: FHD=01df0000 (480) */
        r[142] = shamem_read(0xC0F11314);  /* LCD dims: FHD=027f02cf (640x720) */
        r[143] = shamem_read(0xC0F11348);  /* scale coeff? FHD=00026b77 */
        r[144] = shamem_read(0xC0F11354);  /* dims? FHD=04770770 (1144x1904) */
        r[145] = shamem_read(0xC0F11394);  /* HD buffer: FHD=04f9076f (1274x1904) */
        r[146] = shamem_read(0xC0F11448);  /* input flags: FHD=00001000 */
        r[147] = shamem_read(0xC0F11450);  /* INPUT DIMS: FHD=0437077f (1080x1920) */
        r[148] = shamem_read(0xC0F11594);  /* stage3? FHD=027f03bf (640x960) */
        r[149] = shamem_read(0xC0F118B0);  /* LCD repeat: FHD=01df02cf (480x720) */
        r[150] = shamem_read(0xC0F118D4);  /* HD buf copy1 */
        r[151] = shamem_read(0xC0F118D8);  /* HD buf copy2 */
        r[152] = shamem_read(0xC0F1192C);  /* preview dims: FHD=02ff047f (768x1152) */
        r[153] = shamem_read(0xC0F11A88);  /* resize ctrl: FHD=80000000 (1:1) */
        r[154] = shamem_read(0xC0F11A9C);  /* resize in: FHD=0437077f (1080x1920) */
        r[155] = shamem_read(0xC0F11AC8);  /* resize ctrl2: FHD=80000000 (1:1) */
        r[156] = shamem_read(0xC0F11ADC);  /* resize in2: FHD=0437077f (1080x1920) */

        /* StartPreproPath HIV direct writes (Codex 2026-04-16): singletons
         * that nejsou v 0xC0F08000..83FC HIV sweep. */
        r[157] = shamem_read(0xC0F0814C);  /* HIV control/mode */
        r[158] = shamem_read(0xC0F081E4);  /* HIV fallback write */
        r[159] = shamem_read(0xC0F081E8);  /* HIV fallback write */
        r[160] = shamem_read(0xC0F081F0);  /* HIV fallback write */
        r[161] = shamem_read(0xC0F081F4);  /* HIV fallback write */

        /* Full HIV block sweep 0xC0F08000..0xC0F083FC (256 regs × 4 bytes).
         * Covers HIV H1st + H2nd. FHD↔portrait diff analysis. */
        for (int i = 0; i < PT_HIV_N; i++) {
            d->hiv[i] = shamem_read(0xC0F08000 + i * 4);
        }

        /* Sensor / EDMAC input-side sweep (read-only, no MMIO writes).
         * 5 discrete blocks. Used for FHD↔portrait diff to find which
         * sensor register is actually responsible for readout mode. */
        {
            int idx = 0;
            for (unsigned b = 0; b < SEN_BLOCKS_N; b++) {
                for (int i = 0; i < sen_blocks[b].count; i++) {
                    d->sen[idx++] = shamem_read(sen_blocks[b].base + i * 4);
                }
            }
        }

        /* Option C1a: LVx5/LVx1 PreproPath state struct (256 B each).
         * Direct RAM reads — no MMIO side-effects. */
        for (int i = 0; i < 64; i++) {
            d->lvx5_state[i] = *(volatile uint32_t *)(0x00032958 + i * 4);
            d->lvx1_state[i] = *(volatile uint32_t *)(0x00032570 + i * 4);
        }

        /* v20 2026-04-19: EDMAC#24 HIV-input DMA config area (512 B RAM dump).
         * Direct memory read (no shamem) — these are DMA descriptor structs
         * pointed to by DAT_0049308c..0049309c in LVx1_Ta10_StartPreproPath.
         * FHD↔portrait diff reveals whether Canon reconfigures input transfer dims. */
        for (int i = 0; i < 128; i++) {
            d->edmac24_cfg[i] = *(volatile uint32_t *)(0x000327B0 + i * 4);
        }

        pt_dq_w = next_dq;
    }

    return 0;
}

/* ---- File writer — runs in ShootTask context via CBR_SHOOT_TASK ---- */

static unsigned int cam_dump_polling_cbr(unsigned int unused)
{
    while (pt_dq_r != pt_dq_w)
    {
        pt_dump_seq++;
        struct pt_dump_entry *d = &pt_dq[pt_dq_r];

        if (!pt_write_allowed && !(lv && d->reason == 'R')) {
            pt_dq_r = (pt_dq_r + 1) % PT_DQSIZE;
            continue;
        }

        uint32_t *r = d->r;
        char path[64];
        char _rsc[2] = {d->reason, '\0'};

        snprintf(path, sizeof(path), "B:/ML/LOGS/pt%04X_%03d_%s.log",
                 pt_session_id, pt_dump_seq, _rsc);
        FILE *f = FIO_CreateFile(path);
        if (!f) {
            snprintf(path, sizeof(path), "A:/ML/LOGS/pt%04X_%03d_%s.log",
                     pt_session_id, pt_dump_seq, _rsc);
            f = FIO_CreateFile(path);
        }

        if (f)
        {
            char ln[192];
            #define WL(fmt, ...) do { \
                snprintf(ln, sizeof(ln), fmt "\n", ##__VA_ARGS__); \
                FIO_WriteFile(f, ln, strlen(ln)); \
            } while(0)

            char _rs[2] = {d->reason, '\0'};
            WL("=== DUMP %03d R=%s GD=%d PRESET=%d SWEEP=%08x ===",
               pt_dump_seq, _rs, (int)d->gd, (int)d->preset, d->sweep_val);
            WL("SENSOR:  d=%d f=%d 06800=%08x 06804=%08x 06808=%08x 0680C=%08x",
               (int)r[0], (int)r[1], r[2], r[3], r[4], r[5]);
            WL("SENSOR2: 1A00C=%08x 04210=%08x 04214=%08x 06014=%08x 0713C=%08x 04000=%08x",
               r[6], r[7], r[8], r[9], r[10], r[11]);
            WL("CH0_CFG: 38000=%08x 38004=%08x 38008=%08x 3800C=%08x 38024=%08x 38064=%08x",
               r[12], r[13], r[14], r[15], r[16], r[17]);
            WL("CH0_HV:  38070=%08x 38078=%08x 3807C=%08x 38080=%08x 38094=%08x 380A0=%08x",
               r[18], r[19], r[20], r[21], r[22], r[23]);
            WL("CH0_SC:  383D4=%08x 383DC=%08x 383E0=%08x 383E4=%08x",
               r[24], r[25], r[26], r[27]);
            WL("CH0_EX:  38934=%08x 38960=%08x 389A4=%08x 389B4=%08x",
               r[28], r[29], r[30], r[31]);
            WL("DISP:    B000=%08x B004=%08x B054=%08x B058=%08x B064=%08x B070=%08x",
               r[32], r[33], r[34], r[35], r[36], r[37]);
            /* v125: dual-read C0F0B write port (vedle C0F3B mirror banky) — verifikuje
             * ML override propagaci po Ghidra finding že B054 v ROM neexistuje (B05C správný). */
            WL("DISP_W:  0B05C=%08x 0B070=%08x 0B074=%08x 0B0DC=%08x (3B054=%08x 3B070=%08x)",
               shamem_read(0xC0F0B05C), shamem_read(0xC0F0B070),
               shamem_read(0xC0F0B074), shamem_read(0xC0F0B0DC),
               r[34], r[37]);
            /* v127c: compositor cfg hook diagnostic — sig=C127BEEF znamená v127 modul
             * loaded; sig=0 znamená cam_dump weak symbol unresolved (ne v127). */
            WL("HOOK_C:  sig=%08x hits=%d p1=%08x p4=%08x p6=%08x p1e=%08x p1f=%08x",
               compositor_module_sig, compositor_hook_hits, compositor_hook_param1,
               compositor_hook_p4_orig, compositor_hook_p6_orig,
               compositor_hook_p1e_orig, compositor_hook_p1f_orig);
            /* WBITG hooks (B0xx writers):
             * primary  = FUN_00499870 (sig: ushort *p1)         → struct[0x1d]/[0x1e] = B070
             * alternate= FUN_00499E14 (sig: short *p1, int, uint) → odlišný struct
             * install_ret == 0 → hook ok; ostatní = patch.h chyba.
             * hits=0 v obou → funkce dead-code/unreachable v 1x3 LV → pivot.
             * pack = (hi<<16|lo)&0xfff0fff (mask z FUN_00499870 decompile). */
            WL("HOOK_W:  ir=%d hits=%d last=%+dms p1=%08x 1d=%04x 1e=%04x pack=%08x caller=%08x",
               wbitg_install_ret, wbitg_hook_hits, (int)wbitg_last_ms,
               wbitg_struct_p1, wbitg_b070_lo, wbitg_b070_hi,
               ((wbitg_b070_hi << 16) | wbitg_b070_lo) & 0x0fff0fff,
               wbitg_caller_pc);
            WL("HOOK_W2: ir=%d hits=%d last=%+dms r0=%08x r1=%08x r2=%08x caller=%08x",
               wbitg2_install_ret, wbitg2_hook_hits, (int)wbitg2_last_ms,
               wbitg2_r0, wbitg2_r1, wbitg2_r2, wbitg2_caller_pc);
            /* B070/B074 src ze struct (před & 0xfff0fff). Pokud match shamem
             * po masku → mapping confirmed → STEP 2 modifikuje p1[2]/[3] resp.
             * p1[4]/[5] PŘED FUN_00499E14 call. */
            WL("HOOK_W2S: b070_src=%08x (& fff0fff = %08x) b074_src=%08x (& = %08x)",
               wbitg2_b070_src, wbitg2_b070_src & 0x0fff0fff,
               wbitg2_b074_src, wbitg2_b074_src & 0x0fff0fff);
            WL("HOOK_W2OV: act=%d writes=%d target=%04x%04x (lo=%04x hi=%04x)",
               wbitg2_override_active, wbitg2_override_writes,
               wbitg2_override_hi, wbitg2_override_lo,
               wbitg2_override_lo, wbitg2_override_hi);
            /* v148 engio audit: KDO píše 0xC0F3Bxxx přes engio_write batch.
             * Pokud cnt>0 → tabulka existuje v RAM, lze ji najít přes last_buf
             * a patchnout. Pokud cnt=0 napříč LV start+běh → 0xC0F3Bxxx jen
             * HW alias (auto-computed), final dead-end pro register-level path. */
            WL("ENGIO_AUDIT: total=%u 3b_cnt=%u 3b_buf=%08x 3b_reg=%08x 3b_val=%08x",
               (&engio_audit_total ? engio_audit_total : 0),
               (&engio_audit_3b_count ? engio_audit_3b_count : 0),
               (&engio_audit_3b_last_buf ? engio_audit_3b_last_buf : 0),
               (&engio_audit_3b_last_reg ? engio_audit_3b_last_reg : 0),
               (&engio_audit_3b_last_val ? engio_audit_3b_last_val : 0));
            WL("ENGIO_B070: cnt=%u buf=%08x",
               (&engio_audit_b070_count ? engio_audit_b070_count : 0),
               (&engio_audit_b070_last_buf ? engio_audit_b070_last_buf : 0));
            /* v150/v151 LVx1 passive hook — hits>0 = hook fires;
             * P16D0..7 = 8 dwords destined for 0xC0F08D70..8C (UNEXPLORED bank).
             * P14D0..7 = first 8 of 136 dwords streamed to 0xC0F08204 FIFO.
             * Diff napříč PRESET=0/1 = display path lever. Bit-identical = invariant. */
            WL("LVX1:    hits=%d p0=%08x p8=%08x p10=%08x p14=%08x p16=%08x",
               (&lvx1_hits ? lvx1_hits : 0),
               (&lvx1_last_param0 ? lvx1_last_param0 : 0),
               (&lvx1_last_param8 ? lvx1_last_param8 : 0),
               (&lvx1_last_param10 ? lvx1_last_param10 : 0),
               (&lvx1_last_param14 ? lvx1_last_param14 : 0),
               (&lvx1_last_param16 ? lvx1_last_param16 : 0));
            WL("LVX1_P16: %08x %08x %08x %08x %08x %08x %08x %08x",
               (&lvx1_p16_d0 ? lvx1_p16_d0 : 0), (&lvx1_p16_d1 ? lvx1_p16_d1 : 0),
               (&lvx1_p16_d2 ? lvx1_p16_d2 : 0), (&lvx1_p16_d3 ? lvx1_p16_d3 : 0),
               (&lvx1_p16_d4 ? lvx1_p16_d4 : 0), (&lvx1_p16_d5 ? lvx1_p16_d5 : 0),
               (&lvx1_p16_d6 ? lvx1_p16_d6 : 0), (&lvx1_p16_d7 ? lvx1_p16_d7 : 0));
            WL("LVX1_P14: %08x %08x %08x %08x %08x %08x %08x %08x",
               (&lvx1_p14_d0 ? lvx1_p14_d0 : 0), (&lvx1_p14_d1 ? lvx1_p14_d1 : 0),
               (&lvx1_p14_d2 ? lvx1_p14_d2 : 0), (&lvx1_p14_d3 ? lvx1_p14_d3 : 0),
               (&lvx1_p14_d4 ? lvx1_p14_d4 : 0), (&lvx1_p14_d5 ? lvx1_p14_d5 : 0),
               (&lvx1_p14_d6 ? lvx1_p14_d6 : 0), (&lvx1_p14_d7 ? lvx1_p14_d7 : 0));
            /* v152 α: Bilal preview override diag — calls=count of polling check,
             * writes=count of EngDrvOutLV bursts (= calls when shamem diverged),
             * 3b074_pre = shamem před zápisem (Canon hodnota v x5 default),
             * 3b074_target = computed (V<<16)+H+0x57. Když writes>0 + log B074
             * mění se z pre → target → mechanism living. */
            WL("V152: calls=%d writes=%d 383d4_pre=%08x 3b074_pre=%08x 3b074_tgt=%08x",
               (int)WEAK_READ(v152_check_calls), (int)WEAK_READ(v152_writes),
               WEAK_READ(v152_last_383d4_pre),
               WEAK_READ(v152_last_3b074_pre),
               WEAK_READ(v152_last_3b074_target));
            /* v163: ping-pong recon — když polls>0 a *_changes==0 → vsync STUCK
             * (frame freeze cause). Když changes vysoké → ping-pong alive,
             * freeze je elsewhere. first/last odhalí kolem jakých hodnot oscilují. */
            WL("V163_PP: polls=%d 04908_chg=%d 04A08_chg=%d 04A10_chg=%d",
               (int)WEAK_READ(v163_polls),
               (int)WEAK_READ(v163_04908_changes),
               (int)WEAK_READ(v163_04A08_changes),
               (int)WEAK_READ(v163_04A10_changes));
            WL("V163_F:  04908_first=%08x 04A08_first=%08x 04A10_first=%08x",
               WEAK_READ(v163_04908_first),
               WEAK_READ(v163_04A08_first),
               WEAK_READ(v163_04A10_first));
            WL("V163_L:  04908_last=%08x 04A08_last=%08x 04A10_last=%08x",
               WEAK_READ(v163_04908_last),
               WEAK_READ(v163_04A08_last),
               WEAK_READ(v163_04A10_last));
            /* v164: per-stage write counters — A=PreviewR, B=CH0_HV, C=CH0_EX,
             * D=Buffer, E=Bank3A, F=Compositor, G=IPIPE. stage = aktuální menu. */
            WL("V164_ST: stage=%d A=%d B=%d C=%d D=%d E=%d F=%d G=%d",
               (int)WEAK_READ(v164_stage_seen),
               (int)WEAK_READ(v164_writes_A),
               (int)WEAK_READ(v164_writes_B),
               (int)WEAK_READ(v164_writes_C),
               (int)WEAK_READ(v164_writes_D),
               (int)WEAK_READ(v164_writes_E),
               (int)WEAK_READ(v164_writes_F),
               (int)WEAK_READ(v164_writes_G));
            /* v183 SetEDmac dispatcher logger (Strategy A — DMA writer recon).
             * ir = patch_hook_function rc (0=ok). total = call count.
             * HIST 0..1f = per-channel call count (chan 0x12 = HD path EDMAC10).
             * R0..R7 = last 8 ring entries newest first (chan, dispsize, geom).
             * Trigger zoom transitions x1↔x5↔x10, then RATE key snapshot. */
            WL("V183_DMA: ir=%d total=%d w=%d",
               v183_install_ret, (int)v183_total, (int)v183_ring_w);
            WL("V183_H00: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d",
               (int)v183_hist[0],  (int)v183_hist[1],  (int)v183_hist[2],  (int)v183_hist[3],
               (int)v183_hist[4],  (int)v183_hist[5],  (int)v183_hist[6],  (int)v183_hist[7],
               (int)v183_hist[8],  (int)v183_hist[9],  (int)v183_hist[10], (int)v183_hist[11],
               (int)v183_hist[12], (int)v183_hist[13], (int)v183_hist[14], (int)v183_hist[15]);
            WL("V183_H10: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d",
               (int)v183_hist[16], (int)v183_hist[17], (int)v183_hist[18], (int)v183_hist[19],
               (int)v183_hist[20], (int)v183_hist[21], (int)v183_hist[22], (int)v183_hist[23],
               (int)v183_hist[24], (int)v183_hist[25], (int)v183_hist[26], (int)v183_hist[27],
               (int)v183_hist[28], (int)v183_hist[29], (int)v183_hist[30], (int)v183_hist[31]);
            for (int _v183i = 0; _v183i < 8; _v183i++) {
                int _ridx = ((int)v183_ring_w - 1 - _v183i + V183_RING) & (V183_RING - 1);
                volatile v183_entry_t* _e = &v183_ring[_ridx];
                WL("V183_R%d: ms=%+d ch=%02x ds=%d ad=%08x gp=%08x fl=%08x H=%08x st=%08x yn=%08x ca=%08x",
                   _v183i, (int)_e->ms, _e->chan, _e->dispsize,
                   _e->addr, _e->geom_ptr, _e->flags,
                   _e->geom_h, _e->geom_step, _e->geom_yn, _e->caller_pc);
            }
            /* v185 EngDrvOuts batch hook (Bilal 3rd tier — found 2026-05-09).
             * ir = patch rc (0=ok). total = call count.
             * Range bucket counts: 3A = mid-compositor (Bilal preview lever),
             * 38 = preview chain 5D3, 11 = IPIPE input.
             * R0..R7 = last 8 calls newest first (base, num, val[0..3]).
             * If 3A hits>0 during natural zoom transition → confirms Bilal
             * preview lock applies on 5D3 same way as DIGIC 5 cams. */
            WL("V185_DRV: ir=%d total=%d 3A=%d 38=%d 11=%d",
               v185_install_ret, (int)v185_total,
               (int)v185_3axxx_count, (int)v185_38xxx_count, (int)v185_11xxx_count);
            for (int _v185i = 0; _v185i < 8; _v185i++) {
                int _ridx = ((int)v185_ring_w - 1 - _v185i + V185_RING) & (V185_RING - 1);
                volatile v185_entry_t* _e = &v185_ring[_ridx];
                WL("V185_R%d: ms=%+d ds=%d base=%08x num=%d v=[%08x %08x %08x %08x] ca=%08x",
                   _v185i, (int)_e->ms, _e->dispsize,
                   _e->base, (int)_e->num,
                   _e->v0, _e->v1, _e->v2, _e->v3,
                   _e->caller_pc);
            }
            /* v170 zoom_lock telemetry — dual A+B PathDrive hijack.
             *   A_hits = classifier (FUN_00180dec EXIT) fires (= mode lookups via dispatcher)
             *   B_hits = lookup    (FUN_0033bbbc ENTRY) fires (= mode -> record translations)
             * If A_hits stays flat across REW press but B_hits jumps -> REW bypasses
             * classifier; B is the right hijack point. If both jump -> A or B works.
             * If neither jumps -> REW writes vt_ptr directly (need new recon). */
            WL("V170_A:  hits=%d ovr=%d last_canon=%d last_forced=%d",
               (int)WEAK_READ(v170_A_hits),
               (int)WEAK_READ(v170_A_overrides),
               (int)WEAK_READ(v170_A_last_canon),
               (int)WEAK_READ(v170_A_last_forced));
            WL("V170_B:  hits=%d ovr=%d last_in=%d last_outptr=%08x last_forced=%d",
               (int)WEAK_READ(v170_B_hits),
               (int)WEAK_READ(v170_B_overrides),
               (int)WEAK_READ(v170_B_last_in),
               (unsigned int)WEAK_READ(v170_B_last_outptr),
               (int)WEAK_READ(v170_B_last_forced));
            /* v171 EEKO shared-RAM probe.
             * Hypothesis (per Bilal qemu 5D3eeko model): 0x01E00000 is shared
             * between ICU and EEKO. EekoBltDmac copies ROM 0xFF8CE640..+0x4F684
             * into 0x01E00000 at boot. If ICU can read 0x01E00000, we should see
             * the same first 16 bytes as the ROM source.
             * ROM bytes @ 0xFF8CE640 are KNOWN: 38 B5 16 A0 20 F0 F8 F8 05 1E 4F F0 FF 34 21 DB
             * As 32-bit LE: A016B538 F8F8F020 F04F1E05 DB2134FF
             * If RAM read matches → shared RAM confirmed → EEKO patchable from ICU.
             * If RAM read differs → EEKO has self-modified, OR RAM isn't shared. */
            {
                uint32_t eeko_w0 = MEM(0x01E00000);
                uint32_t eeko_w1 = MEM(0x01E00004);
                uint32_t eeko_w2 = MEM(0x01E00008);
                uint32_t eeko_w3 = MEM(0x01E0000C);
                uint32_t rom_w0  = MEM(0xFF8CE640);
                uint32_t rom_w1  = MEM(0xFF8CE644);
                uint32_t rom_w2  = MEM(0xFF8CE648);
                uint32_t rom_w3  = MEM(0xFF8CE64C);
                int match = (eeko_w0 == rom_w0) && (eeko_w1 == rom_w1)
                         && (eeko_w2 == rom_w2) && (eeko_w3 == rom_w3);
                WL("V171_EEKO_RAM: eeko[0..f]=%08x %08x %08x %08x  match_rom=%d",
                   eeko_w0, eeko_w1, eeko_w2, eeko_w3, match);
                WL("V171_EEKO_ROM: rom [0..f]=%08x %08x %08x %08x",
                   rom_w0, rom_w1, rom_w2, rom_w3);
                /* Probe also the data region (per Bilal qemu also shared) */
                WL("V171_EEKO_DATA: 0x01e80000=%08x 0x01e80004=%08x",
                   MEM(0x01E80000), MEM(0x01E80004));
                /* NOTE: 0xD028xxxx skipped — EEKO-side MMIO, may trap on ICU. */

                /* v172 EEKO RAM write probe (CONFIRMED: wr_ok=1 rs_ok=1).
                 * One-shot test at 0x01E50000 (safe gap region).
                 * v172 result: ICU CAN write to EEKO shared RAM, restore works. */
                {
                    static int v172_probed = 0;
                    static uint32_t v172_orig = 0;
                    static uint32_t v172_after_write = 0;
                    static uint32_t v172_after_restore = 0;
                    if (!v172_probed)
                    {
                        v172_probed = 1;
                        v172_orig          = MEM(0x01E50000);
                        MEM(0x01E50000)    = 0xDEADBE17;
                        v172_after_write   = MEM(0x01E50000);
                        MEM(0x01E50000)    = v172_orig;
                        v172_after_restore = MEM(0x01E50000);
                    }
                    int wr_ok  = (v172_after_write   == 0xDEADBE17);
                    int rs_ok  = (v172_after_restore == v172_orig);
                    WL("V172_WR: orig=%08x after_w=%08x after_r=%08x  wr_ok=%d rs_ok=%d",
                       v172_orig, v172_after_write, v172_after_restore, wr_ok, rs_ok);
                }

                /* v173 EEKO shadow buffer reader.
                 * EEKO_EngDrvOut @ 0x01E02A00 disasm shows it writes EVERY MMIO
                 * register write to a shadow buffer (state cache). Reading the
                 * shadow buffer tells us EXACTLY what EEKO believes each register
                 * should be set to — even when MMIO read shows different value.
                 *
                 * Chain:
                 *   0x01E02AD0 contains a pointer (= base_ptr_addr)
                 *   *(base_ptr_addr) = shadow_base
                 *   shadow_base + (reg_addr & 0x7FFFF) = shadow location for register
                 *
                 * Read shadow for known preview registers, log per dump.
                 * User cycles x1/x5/x10 + RATE — diff between modes = EEKO's
                 * mode-specific values we need to override.
                 *
                 * Defensive: only deref if pointers look sane. */
                {
                    uint32_t base_ptr_addr = MEM(0x01E02AD0);  /* literal in EEKO_EngDrvOut */
                    WL("V173_SBP:  base_ptr_addr=%08x  (raw value at 0x01E02AD0)", base_ptr_addr);
                    /* Sanity: any RAM address < 0xC0000000, excluding MMIO 0xC0xxxxxx */
                    if (base_ptr_addr >= 0x01000000 && base_ptr_addr < 0xC0000000)
                    {
                        uint32_t shadow_base = MEM(base_ptr_addr);
                        WL("V173_SHB:  shadow_base=%08x  (deref of base_ptr_addr)", shadow_base);
                        /* v173.1: relaxed range — observed shadow_base=0x01700000 (in main DRAM
                         * but outside EEKO range). Accept any RAM addr < 0xC0000000. */
                        if (shadow_base >= 0x01000000 && shadow_base < 0xC0000000)
                        {
                            /* For each preview reg, compute shadow address:
                             * shadow_base + (reg & 0x7FFFF) per ubfx instruction */
                            uint32_t target_regs[] = {
                                /* v173 IPIPE original 8 */
                                0xC0F11104, 0xC0F1110C, 0xC0F11354, 0xC0F11394,
                                0xC0F11450, 0xC0F11580, 0xC0F08038, 0xC0F04210,
                                /* v177 compositor + display side */
                                0xC0F0B13C, 0xC0F0B040, 0xC0F0B0DC, 0xC0F08548,
                                0xC0F08578, 0xC0F3B028, 0xC0F3B070, 0xC0F11254,
                                /* v180 BILAL CheckPreviewRegsValuesAndForce reg set
                                 * (35 regs from 700D port — find 5D3 equivalents) */
                                0xC0F38024, 0xC0F38070, 0xC0F38078, 0xC0F3807C,
                                0xC0F38080, 0xC0F38084, 0xC0F38094, 0xC0F380A0,
                                0xC0F380A4, 0xC0F383D4, 0xC0F383DC, 0xC0F38934,
                                0xC0F38960, 0xC0F389A4, 0xC0F389B4, 0xC0F389D4,
                                0xC0F389E4, 0xC0F389EC, 0xC0F42014, 0xC0F4204C,
                                0xC0F42194, 0xC0F3A04C, 0xC0F3A0A0, 0xC0F3A0B0,
                                0xC0F3B054, 0xC0F3B074, 0xC0F3B0DC, 0xC0F1A00C,
                                0xC0F11B9C, 0xC0F11B8C, 0xC0F11BCC, 0xC0F11BC8,
                                0xC0F11ACC,
                            };
                            int n_regs = sizeof(target_regs)/sizeof(target_regs[0]);
                            for (int i = 0; i < n_regs; i++)
                            {
                                uint32_t reg     = target_regs[i];
                                uint32_t offset  = reg & 0x7FFFF;
                                uint32_t shadow_addr = shadow_base + offset;
                                uint32_t shadow_val  = MEM(shadow_addr);
                                uint32_t mmio_val    = shamem_read(reg);
                                WL("V173_R%d: reg=%08x sh_val=%08x mmio=%08x",
                                   i, reg, shadow_val, mmio_val);
                            }

                            /* v174 — per-VSYNC change counters (EEKO write rate).
                             * vsync_count grows ~30/sec. chg_XXX increments only
                             * when shadow value changes between consecutive vsyncs.
                             * Low ratio = EEKO writes rarely (mode transitions);
                             * high ratio = EEKO writes per frame. */
                            WL("V174_TM:  vsync=%d chg_11354=%d chg_11394=%d chg_11450=%d chg_04210=%d",
                               (int)v174_vsync_count,
                               (int)v174_chg_11354, (int)v174_chg_11394,
                               (int)v174_chg_11450, (int)v174_chg_04210);

                            /* v175 active override — counts ICU writes to EEKO shadow+MMIO.
                             * If v175_writes is rising and shadow R2/R3/R4 (V_SIZE etc)
                             * shows our override value (0x023B0480) → persistence works.
                             * If shadow value reverts despite our writes → EEKO/Canon
                             * overwrites at higher rate than we expected. */
                            WL("V175_OV:  writes=%d skips=%d  (target shadow R2 expect 023B0480 if active)",
                               (int)WEAK_READ(v175_writes),
                               (int)WEAK_READ(v175_skips));
                            WL("V182_DRV: hits=%d subst=%d  (Canon EngDrvOut intercepts when mode 6)",
                               (int)WEAK_READ(v182_hits),
                               (int)WEAK_READ(v182_subst));
                            WL("V191_BAT: hits=%d 3b_seen=%d subst=%d  (engio batch path, mode 11)",
                               (int)WEAK_READ(v191_batch_hits),
                               (int)WEAK_READ(v191_batch_3b_seen),
                               (int)WEAK_READ(v191_batch_subst));
                            WL("V191_LST: 3B054=%08x 3B070=%08x 3B074=%08x  (last Canon batch values)",
                               (unsigned)WEAK_READ(v191_last_3b054),
                               (unsigned)WEAK_READ(v191_last_3b070),
                               (unsigned)WEAK_READ(v191_last_3b074));

                            /* v174 — EEKO data block hex dump.
                             * base_ptr_addr was 0x01E80140 (pointer to shadow_base).
                             * Surrounding area likely holds related state pointers
                             * and EEKO mode/state structures. Dump 8 lines × 16 B
                             * from 0x01E80100 to look for patterns. */
                            for (uint32_t a = 0x01E80100; a < 0x01E80180; a += 16)
                            {
                                WL("V174_D%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            /* v208 — Bilal-style coherent cascade source struct dumps:
                             *   Preview_Control @ 0x01E81C70 (16 words / 64 B)
                             *     [5][1] @ +0x18 (0x01E81C88) = H source for 11354
                             *   Preview state @ 0x01E81A80 (sample first 64 B)
                             *   Mode-table[2] @ 0x01E4C2DC (14 words / 56 B)
                             *     +0x00 = RSZ scale numerator
                             *     +0x04 = RSZ scale denominator
                             *     +0x10..0x18 = position offsets */
                            WL("V208_PC: dumping Preview_Control 0x01E81C70..0x01E81CAC");
                            for (uint32_t a = 0x01E81C70; a < 0x01E81CB0; a += 16)
                            {
                                WL("V208_PC%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            WL("V208_PS: dumping Preview state 0x01E81A80..0x01E81AC0");
                            for (uint32_t a = 0x01E81A80; a < 0x01E81AC0; a += 16)
                            {
                                WL("V208_PS%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            /* v209 — correct mode-table indexing.
                             * mode_index = *DAT_008e3264 = MEM(0x01E81A80) = PSA80[0]
                             *  zoom1 → 1, zoom5 → 5, zoom10 → 6
                             * entry addr = 0x01E4C284 + mode_index * 0x38 */
                            uint32_t mode_idx = MEM(0x01E81A80);
                            uint32_t mt_base = 0x01E4C284 + mode_idx * 0x38;
                            WL("V209_MTI: mode_idx=%d mt_base=0x%08x", (int)mode_idx, (unsigned)mt_base);
                            for (uint32_t a = mt_base; a < mt_base + 0x40; a += 16)
                            {
                                WL("V209_MT%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            /* Also dump entries 1, 2, 5, 6 fixed - to compare across modes */
                            for (uint32_t mi = 1; mi <= 6; mi++)
                            {
                                if (mi == 4) continue;
                                uint32_t base = 0x01E4C284 + mi * 0x38;
                                WL("V209_E%d_%03X: %08x %08x %08x %08x  (entry %d)",
                                   mi, base & 0xFFF,
                                   MEM(base + 0), MEM(base + 4),
                                   MEM(base + 8), MEM(base + 12), mi);
                                WL("V209_E%d_%03X: %08x %08x %08x %08x",
                                   mi, (base + 16) & 0xFFF,
                                   MEM(base + 16), MEM(base + 20),
                                   MEM(base + 24), MEM(base + 28));
                                WL("V209_E%d_%03X: %08x %08x %08x %08x",
                                   mi, (base + 32) & 0xFFF,
                                   MEM(base + 32), MEM(base + 36),
                                   MEM(base + 40), MEM(base + 44));
                            }
                        }
                        else
                        {
                            WL("V173_SHB:  shadow_base out of range, skipping reads");
                        }
                    }
                    else
                    {
                        WL("V173_SBP:  base_ptr_addr out of range, skipping deref");
                    }
                }
            }
            /* v168 PathDrive dumper — global PathDrive obj lives AT RAM 0x000263B4
             * (ROM literal at FF180B44 holds 0x000263B4 = obj_addr, not obj_ptr).
             * obj+0x18 (= 0x000263CC) holds active vtable_ptr = 0xFF93F198 + mode * 0x98.
             * vtable+0x14 = current HW configurator (LVx{1,5,10}_SetPreproPath).
             * Defensive: only deref vt_ptr if it's a sane ROM pointer (>= 0xFF000000). */
            {
                uint32_t vt_ptr  = MEM(0x000263CC);   /* = obj+0x18 */
                uint32_t vt_slot = 0;
                if (vt_ptr >= 0xFF000000 && vt_ptr < 0xFFFFFF00)
                {
                    vt_slot = MEM(vt_ptr + 0x14);
                }
                uint32_t mode2_slot = MEM(0xFF93F2DC); /* LVx5 slot — FF4954D0 if patched */
                uint32_t mode3_slot = MEM(0xFF93F374); /* LVx10 slot — control */
                int dispsize = lv_dispsize;
                /* mode index from vt_ptr: (vt_ptr - 0xFF93F198) / 0x98 */
                int mode_idx = -1;
                if (vt_ptr >= 0xFF93F198 && vt_ptr <= 0xFF93F600)
                {
                    mode_idx = ((int)vt_ptr - (int)0xFF93F198) / 0x98;
                }
                WL("V168_PD: vt_ptr=%08x mode=%d vt+14=%08x dispsize=%d",
                   vt_ptr, mode_idx, vt_slot, dispsize);
                WL("V168_VT: mode2[+14]=%08x mode3[+14]=%08x  (patch ok if mode2==FF4954D0)",
                   mode2_slot, mode3_slot);
                /* v168 ring dump — last 32 vtable transitions in chronological order. */
                WL("V168_RING: frame_ctr=%d ring_idx=%d (oldest -> newest)",
                   (int)v168_frame_ctr, v168_ring_idx);
                for (int i = 0; i < V168_RING_SIZE; i++)
                {
                    int idx = (v168_ring_idx + i) % V168_RING_SIZE;
                    if (v168_ring_seq[idx] == 0) continue;
                    int m = -1;
                    if (v168_ring_vtptr[idx] >= 0xFF93F198 && v168_ring_vtptr[idx] <= 0xFF93F600)
                        m = ((int)v168_ring_vtptr[idx] - (int)0xFF93F198) / 0x98;
                    WL("  R[%02d] f=%d vt=%08x mode=%d slot+14=%08x ds=%d",
                       idx, (int)v168_ring_seq[idx], v168_ring_vtptr[idx], m,
                       v168_ring_vtslot[idx], v168_ring_disp[idx]);
                }
            }
            WL("CH1_CFG: 38800=%08x 38804=%08x 38808=%08x 3880C=%08x 38824=%08x 38864=%08x",
               r[38], r[39], r[40], r[41], r[42], r[43]);
            WL("CH1_HV:  38870=%08x 38878=%08x 3887C=%08x 38880=%08x 38894=%08x 388A0=%08x",
               r[44], r[45], r[46], r[47], r[48], r[49]);
            WL("CH1_SC:  388D4=%08x 388DC=%08x 38BD4=%08x 38BDC=%08x",
               r[50], r[51], r[52], r[53]);
            WL("CH1_EX:  39134=%08x 39160=%08x 391A4=%08x 391B4=%08x",
               r[54], r[55], r[56], r[57]);
            WL("META:    EngOut=%08x EngWr=%08x BufBase=%08x PortBuf=%08x 64_rb=%08x 864_rb=%08x",
               r[58], r[59], r[60], r[61], r[62], r[63]);
            WL("VRAM:    w=%d h=%d pitch=%d (ffmpeg: -f rawvideo -pix_fmt uyvy422 -s %dx%d)",
               vram_lv.width, vram_lv.height, vram_lv.pitch,
               vram_lv.pitch / 2, vram_lv.height);
            WL("PBUF:    P+0=%08x P+4=%08x P+8=%08x P+12=%08x P+16=%08x",
               r[103], r[61], r[104], r[105], r[106]);
            WL("SOFT:    res_x=%d res_y=%d max_x=%d max_y=%d skip_x=%d skip_y=%d raw_aw=%d raw_ah=%d",
               (int)r[64], (int)r[65], (int)r[66], (int)r[67],
               (int)r[68], (int)r[69], (int)r[70], (int)r[71]);
            WL("YUV_S:   11BCC=%08x 11B8C=%08x 11BC8=%08x 11ACC=%08x",
               r[72], r[73], r[74], r[107]);
            WL("DISP_EX: B074=%08x B0DC=%08x 11B9C=%08x",
               r[75], r[76], r[77]);
            WL("EDMAC:   08184=%08x 08000=%08x 04908=%08x B074_rb=%08x",
               r[78], r[79], r[80], r[81]);
            WL("EDMAC9+: 04910=%08x 04900=%08x HIVenb=%08x HIV_H=%08x",
               r[82], r[83], r[87], r[84]);
            WL("HIV_POS: V_ofst=%08x H_ofst=%08x",
               r[85], r[86]);
            WL("EDMAC24: 26808=%08x 26810=%08x 04208=%08x 04A08=%08x YUV_LV=%08x",
               r[88], r[89], r[90], r[91], r[92]);
            WL("BARS:    3B038=%08x 3B088=%08x",
               r[93], r[94]);
            WL("EDMAC10: st=%08x sz=%08x addr=%08x",
               r[95], r[96], r[91]);
            WL("EDMAC21: st=%08x addr=%08x sz=%08x",
               r[97], r[98], r[99]);
            WL("EDMAC28: st=%08x addr=%08x sz=%08x",
               r[100], r[101], r[102]);
            WL("EDMAC_B: e9=%08x e10=%08x e21=%08x e28=%08x",
               r[108], r[109], r[110], r[111]);
            WL("HIV_EXT: 194=%08x 198=%08x 19C=%08x 1A0=%08x",
               r[112], r[113], r[114], r[115]);
            /* v89: expose HIV enable/mode regs already read but not emitted */
            WL("HIV_CTL: 08180=%08x 0814C=%08x 081E4=%08x 081E8=%08x",
               r[87], r[157], r[158], r[159]);
            /* v59: scaler chain spam visibility — 3 regs overridden every poll.
             * pre/post track 0xC0F1155C (S2b, main indicator). Also show S1b + S2 current. */
            WL("OVR_TRACE: pre=%08x post=%08x writes=%08x c0f3b_w=%08x",
               (&crop_ovr_pre    ? crop_ovr_pre    : 0),
               (&crop_ovr_post   ? crop_ovr_post   : 0),
               (&crop_ovr_writes ? crop_ovr_writes : 0),
               (&v129_c0f3b_writes ? (uint32_t)v129_c0f3b_writes : 0));
            WL("OVR_CURR: S1b(1151C)=%08x S2(11558)=%08x S2b(1155C)=%08x",
               shamem_read(0xC0F1151C),
               shamem_read(0xC0F11558),
               shamem_read(0xC0F1155C));
            WL("YUV_EXT: 04218=%08x 0421C=%08x",
               r[116], r[117]);
            WL("H1ST_IN: 08024=%08x 08030=%08x 08038=%08x",
               r[118], r[119], r[120]);
            WL("RSZ_S1:  11508=%08x 1150C=%08x 11510=%08x 11514=%08x",
               r[121], r[122], r[123], r[124]);
            WL("RSZ_S1b: 11518=%08x 1151C=%08x 11520=%08x 11524=%08x",
               r[125], r[126], r[127], r[128]);
            WL("RSZ_S2:  11548=%08x 1154C=%08x 11550=%08x 11554=%08x",
               r[129], r[130], r[131], r[132]);
            WL("RSZ_S2b: 11558=%08x 1155C=%08x 11560=%08x 11564=%08x",
               r[133], r[134], r[135], r[136]);
            WL("RSZ_MD:  11110=%08x 11114=%08x",
               r[137], r[138]);
            WL("IPIPE1:  1124C=%08x 11254=%08x 11310=%08x 11314=%08x",
               r[139], r[140], r[141], r[142]);
            WL("IPIPE2:  11348=%08x 11354=%08x 11394=%08x 11448=%08x",
               r[143], r[144], r[145], r[146]);
            WL("IPIPE3:  11450=%08x 11594=%08x 118B0=%08x 118D4=%08x",
               r[147], r[148], r[149], r[150]);
            WL("IPIPE4:  118D8=%08x 1192C=%08x 1A088=%08x 1A098=%08x",
               r[151], r[152], r[153], r[154]);
            WL("IPIPE5:  1AC8=%08x 1AD8=%08x",
               r[155], r[156]);
            WL("HIV_SGL: 0814C=%08x 081E4=%08x 081E8=%08x 081F0=%08x 081F4=%08x",
               r[157], r[158], r[159], r[160], r[161]);

            /* Full HIV block 0xC0F08000..0xC0F081FC, 4 regs per line.
             * For FHD↔portrait diff analysis. Nonzero filter. */
            for (int i = 0; i < PT_HIV_N; i += 4) {
                if (d->hiv[i] | d->hiv[i+1] | d->hiv[i+2] | d->hiv[i+3]) {
                    WL("HIV%03x: %08x %08x %08x %08x",
                       i*4, d->hiv[i], d->hiv[i+1], d->hiv[i+2], d->hiv[i+3]);
                }
            }

            /* Option C1a: LVx5/LVx1 PreproPath state structs — nonzero-filtered. */
            WL("LVx5_STATE @0x32958 (DAT_00494074):");
            for (int i = 0; i < 64; i += 4) {
                if (d->lvx5_state[i] | d->lvx5_state[i+1] |
                    d->lvx5_state[i+2] | d->lvx5_state[i+3]) {
                    WL("  L5+%02x: %08x %08x %08x %08x",
                       i*4, d->lvx5_state[i],   d->lvx5_state[i+1],
                            d->lvx5_state[i+2], d->lvx5_state[i+3]);
                }
            }
            WL("LVx1_STATE @0x32570 (DAT_00491544):");
            for (int i = 0; i < 64; i += 4) {
                if (d->lvx1_state[i] | d->lvx1_state[i+1] |
                    d->lvx1_state[i+2] | d->lvx1_state[i+3]) {
                    WL("  L1+%02x: %08x %08x %08x %08x",
                       i*4, d->lvx1_state[i],   d->lvx1_state[i+1],
                            d->lvx1_state[i+2], d->lvx1_state[i+3]);
                }
            }
            WL("EDMAC24_CFG @0x327B0 (512 B — LVx1_Ta10 HIV-input DMA structs):");
            for (int i = 0; i < 128; i += 4) {
                if (d->edmac24_cfg[i] | d->edmac24_cfg[i+1] |
                    d->edmac24_cfg[i+2] | d->edmac24_cfg[i+3]) {
                    WL("  E24+%03x: %08x %08x %08x %08x",
                       i*4, d->edmac24_cfg[i],   d->edmac24_cfg[i+1],
                            d->edmac24_cfg[i+2], d->edmac24_cfg[i+3]);
                }
            }

            /* Sensor block sweep. Tag = low 16 bits of register address. */
            {
                int idx = 0;
                for (unsigned b = 0; b < SEN_BLOCKS_N; b++) {
                    uint32_t base_tag = sen_blocks[b].base & 0xFFFF;
                    for (int i = 0; i < sen_blocks[b].count; i += 4) {
                        uint32_t *p = &d->sen[idx + i];
                        if (p[0] | p[1] | p[2] | p[3]) {
                            WL("SEN%04x: %08x %08x %08x %08x",
                               base_tag + i*4, p[0], p[1], p[2], p[3]);
                        }
                    }
                    idx += sen_blocks[b].count;
                }
            }
            WL("LVSRC:   addr=%08x w_bytes=%04x h=%04x (ffmpeg: -pix_fmt uyvy422 -s %dx%d)",
               r[90], r[92] & 0xFFFF, r[92] >> 16,
               (r[92] & 0xFFFF) / 2, r[92] >> 16);
            WL("HD:      addr=%08x w=%d h=%d pitch=%d",
               r[91], (int)vram_hd.width, (int)vram_hd.height, (int)vram_hd.pitch);

            /* Write trace: last up to WTRACE_N entries before this dump */
            {
                int snap = d->wtrace_snap;
                int total = snap;  /* monotonic counter = total ever written */
                int start = (total > WTRACE_N) ? (total - WTRACE_N) : 0;
                WL("WTRACE:  %d entries (showing %d..%d)", total, start, total - 1);
                for (int wi = start; wi < total; wi++) {
                    struct wtrace_entry *e = &wtrace_buf[wi % WTRACE_N];
                    char _s[2] = {e->src, '\0'};  /* %c broken in camera snprintf — use %s */
                    WL("  WT %+6dms  %04x=%08x  src=%s",
                       (int)e->ms_rel, (unsigned)e->reg, e->val, _s);
                }
            }

            WL("=== END %03d ===", pt_dump_seq);

            #undef WL
            FIO_CloseFile(f);

            /* Save raw YUV display buffer */
            uint32_t disp_addr = r[61];
            uint32_t yuv_size  = (uint32_t)vram_lv.height * (uint32_t)vram_lv.pitch;
            if (disp_addr && yuv_size) {
                char yuv_path[64];
                snprintf(yuv_path, sizeof(yuv_path), "B:/ML/LOGS/pt%04X_%03d_%s.yuv",
                         pt_session_id, pt_dump_seq, _rsc);
                FILE *fy = FIO_CreateFile(yuv_path);
                if (fy) {
                    FIO_WriteFile(fy, (void*)disp_addr, yuv_size);
                    FIO_CloseFile(fy);
                }
            }

            /* Dump LV YUV source buffer (EDMAC#9 source / 04208) */
            {
                uint32_t lv_src_addr    = r[90];
                uint32_t lv_yuv_w_bytes = r[92] & 0xFFFF;
                uint32_t lv_yuv_h       = r[92] >> 16;
                uint32_t lv_src_size    = lv_yuv_h * lv_yuv_w_bytes;
                if (lv_src_addr && lv_src_size && lv_src_size < 4*1024*1024) {
                    char lv_path[64];
                    snprintf(lv_path, sizeof(lv_path), "B:/ML/LOGS/pt%04X_%03d_%s_lvsrc.yuv",
                             pt_session_id, pt_dump_seq, _rsc);
                    FILE *fl = FIO_CreateFile(lv_path);
                    if (fl) {
                        FIO_WriteFile(fl, (void*)lv_src_addr, lv_src_size);
                        FIO_CloseFile(fl);
                    }
                }
            }

            /* Dump HD YUV buffer — use actual HW address (not shamem which may be stale).
             * In portrait mode Canon cycles 04A08 between triple-buffer slots.
             * shamem(04A08) returns the initial LV-start value, not the current live slot.
             * We dump BOTH slots (wtrace_hw values) to capture actual portrait content. */
            {
                /* Primary: current HW value of 04A08 (slot being written to right now) */
                uint32_t hd_addr = *(volatile uint32_t*)0xC0F04A08;
                uint32_t hd_size = (uint32_t)vram_hd.height * (uint32_t)vram_hd.pitch;
                /* Fallback size if vram_hd not updated for portrait: assume 1904x1274 uyvy */
                if (hd_size < 1024*1024) hd_size = 1904 * 1274 * 2;
                if (hd_addr && hd_size < 8*1024*1024) {
                    char hd_path[64];
                    snprintf(hd_path, sizeof(hd_path), "B:/ML/LOGS/pt%04X_%03d_%s_hd.yuv",
                             pt_session_id, pt_dump_seq, _rsc);
                    FILE *fh = FIO_CreateFile(hd_path);
                    if (fh) {
                        FIO_WriteFile(fh, (void*)hd_addr, hd_size);
                        FIO_CloseFile(fh);
                    }
                }
                /* Secondary: previous HW slot — the completed portrait frame EDMAC#9 reads from */
                uint32_t hd_addr2 = *(volatile uint32_t*)0xC0F04908;
                if (hd_addr2 && hd_addr2 != hd_addr && hd_size < 8*1024*1024) {
                    char hd2_path[64];
                    snprintf(hd2_path, sizeof(hd2_path), "B:/ML/LOGS/pt%04X_%03d_%s_hd2.yuv",
                             pt_session_id, pt_dump_seq, _rsc);
                    FILE *fh2 = FIO_CreateFile(hd2_path);
                    if (fh2) {
                        FIO_WriteFile(fh2, (void*)hd_addr2, hd_size);
                        FIO_CloseFile(fh2);
                    }
                }
            }

            NotifyBox(2000, "Dump #%d(%s)\n38064=%08x 38864=%08x\n06804=%08x",
                pt_dump_seq, _rs, r[17], r[43], r[3]);
        }
        else
        {
            NotifyBox(3000, "Dump #%d FAIL!\n%s", pt_dump_seq, path);
        }

        pt_dq_r = (pt_dq_r + 1) % PT_DQSIZE;
    }

    return 0;
}

/* ---- Key handler — CBR_KEYPRESS_RAW + CBR_KEYPRESS ---- */
/* CBR_KEYPRESS_RAW handles physical button presses.
 * CBR_KEYPRESS handles Lua-simulated presses (key.press() in scripts).
 * Guard: ignore if triggered within 50ms of previous call (prevent double-fire). */

static unsigned int cam_dump_keypress_cbr(unsigned int key)
{
    if (key == MODULE_KEY_RATE)
    {
        int now = (int)get_ms_clock();
        static int prev_rate_time = 0;  /* for triple-press detection */
        if ((now - pt_rate_time) < 50) return 1; /* debounce: same press via both CBRs */
        if (crop_preset_index == 1 && (now - pt_rate_time) < 400 &&
            (now - prev_rate_time) < 800) {
            /* Triple RATE (<400ms + prev <800ms) v 1x3 → toggle WBITG override */
            wbitg2_override_active = !wbitg2_override_active;
            NotifyBox(2000, "WBITG override: %s\nB070=%04x%04x",
                      wbitg2_override_active ? "ON" : "OFF",
                      wbitg2_override_hi, wbitg2_override_lo);
            pt_tq_push('W', wbitg2_override_active);
        } else if (crop_preset_index == 1 && (now - pt_rate_time) < 600) {
            pt_sweep_req = 1;   /* double RATE (<600ms) in 1x3 → start sweep */
        } else {
            pt_tq_push('R', 0); /* single RATE → manual dump */
        }
        prev_rate_time = pt_rate_time;
        pt_rate_time = now;
        return 0;
    }
    return 1;
}

/* ---- Module init / deinit ---- */

static unsigned int cam_dump_init(void)
{
    pt_session_id = (uint32_t)(get_seconds_clock() & 0xFFFF);
    pt_running = 1;
    /* STEP 1 hook: passive observer master B0xx writer. ARM mode verified
     * (e92d4070 STMDB at 0xFF499870). Per feedback_patch_hook_arm_only.
     * Both 0x499870 (primary) and 0x499E14 (alternate, different struct sig)
     * captured — pokud caller chain dead-end (vtable) jen jeden firne. */
    wbitg_install_ret  = patch_hook_function(0xFF499870, 0xe92d4070, &wbitg_hook,
                                             "cam_dump: WBITG primary B0xx writer");
    wbitg2_install_ret = patch_hook_function(0xFF499E14, 0xe92d4070, &wbitg2_hook,
                                             "cam_dump: WBITG alternate B0xx writer");
    /* v183 SetEDmac dispatcher hook (Strategy A — DMA writer recon).
     * 5D3 1.2.3 ROM addr 0xFFA02DB8 is RAM-relocated (above RAM_OFFSET
     * 0xFF9F07C0). Real callable addr = 0xFFA02DB8 - 0xFF9F07C0 = 0x125F8.
     * Per stubs.S comment: "copied to RAM... have to be called from RAM".
     * Entry e92d40fe (STMFD SP!,{R1-R7,LR}) preserved in RAM copy.
     * Args: R0=chan, R1=addr, R2=geom*, R3=flags. Passive only. */
    v183_install_ret   = patch_hook_function(0x000125F8, 0xe92d40fe, &setedmac_hook,
                                             "cam_dump v183: SetEDmac dispatcher");
    /* v185 EngDrvOuts batch hook (Bilal 3rd tier — 5D3 first time found).
     * 0xFF290F28 < RAM_OFFSET (0xFF9F07C0) → ROM-resident, hook directly.
     * Entry e92d407c (STMFD SP!,{R2-R6,LR}). ARM mode.
     * Args: R0=base reg, R1=val_array*, R2=num. Passive logger first. */
    v185_install_ret   = patch_hook_function(0xFF290F28, 0xe92d407c, &engdrvouts_hook,
                                             "cam_dump v185: EngDrvOuts batch logger");
    task_create("cam_dump", 0x1e, 0x800, cam_dump_task, (void*)0);
    return 0;
}

static unsigned int cam_dump_deinit(void)
{
    pt_running = 0;
    msleep(30);
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(cam_dump_init)
    MODULE_DEINIT(cam_dump_deinit)
MODULE_INFO_END()

MODULE_CBRS_START()
    MODULE_CBR(CBR_VSYNC,        cam_dump_vsync_cbr,    0)
    MODULE_CBR(CBR_KEYPRESS_RAW, cam_dump_keypress_cbr, 0)
    MODULE_CBR(CBR_KEYPRESS,     cam_dump_keypress_cbr, 0)
    MODULE_CBR(CBR_SHOOT_TASK,   cam_dump_polling_cbr,  0)
MODULE_CBRS_END()
