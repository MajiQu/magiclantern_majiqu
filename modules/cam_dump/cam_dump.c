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
extern volatile unsigned int __attribute__((weak)) v210_writes;
extern volatile unsigned int __attribute__((weak)) v210_skips;
extern volatile unsigned int __attribute__((weak)) v213_writes;
extern volatile uint32_t __attribute__((weak)) v213_h_target;
extern volatile unsigned int __attribute__((weak)) v214_afframe_centers;
extern volatile unsigned int __attribute__((weak)) v215_writes;
extern volatile unsigned int __attribute__((weak)) v215_skips;
extern volatile uint32_t __attribute__((weak)) v215_h_target;
extern volatile unsigned int __attribute__((weak)) v217_writes;
extern volatile unsigned int __attribute__((weak)) v217_skips;
extern volatile unsigned int __attribute__((weak)) v217_gate_blocks;
extern volatile uint32_t __attribute__((weak)) v217_h_target;
extern volatile unsigned int __attribute__((weak)) v218_writes;
extern volatile unsigned int __attribute__((weak)) v218_skips;
extern volatile unsigned int __attribute__((weak)) v218_gate_blocks;
extern volatile uint32_t __attribute__((weak)) v218_h_target;
extern volatile unsigned int __attribute__((weak)) v219_writes;
extern volatile unsigned int __attribute__((weak)) v219_skips;
extern volatile unsigned int __attribute__((weak)) v219_gate_blocks;
extern volatile uint32_t __attribute__((weak)) v219_h_target;
extern volatile unsigned int __attribute__((weak)) v220_writes;
extern volatile unsigned int __attribute__((weak)) v220_skips;
extern volatile unsigned int __attribute__((weak)) v220_gate_blocks;
extern volatile uint32_t __attribute__((weak)) v220_h_target;
extern volatile unsigned int __attribute__((weak)) v233_writes;
extern volatile unsigned int __attribute__((weak)) v233_skips;
extern volatile unsigned int __attribute__((weak)) v233_gate_blocks;
extern volatile uint32_t __attribute__((weak)) v233_h_target;
extern volatile unsigned int __attribute__((weak)) v222_writes;
extern volatile unsigned int __attribute__((weak)) v222_skips;
extern volatile unsigned int __attribute__((weak)) v222_restores;
extern volatile uint32_t __attribute__((weak)) v222_h_target;
extern volatile unsigned int __attribute__((weak)) v223_h_writes;
extern volatile unsigned int __attribute__((weak)) v223_v_writes;
extern volatile unsigned int __attribute__((weak)) v223_skips;
extern volatile unsigned int __attribute__((weak)) v223_restores;
extern volatile uint32_t __attribute__((weak)) v223_h_target;
extern volatile uint32_t __attribute__((weak)) v223_v_target;
/* v224 — research snapshot */
typedef struct { uint32_t base; uint32_t count; const char *tag; } v224_range_t;
extern const v224_range_t __attribute__((weak)) v224_ranges[];
extern volatile uint32_t __attribute__((weak)) v224_snap_x1[];
extern volatile uint32_t __attribute__((weak)) v224_snap_x5[];
extern volatile uint32_t __attribute__((weak)) v224_snap_x10[];
extern volatile uint8_t  __attribute__((weak)) v224_captured;
extern volatile unsigned int __attribute__((weak)) v224_capture_evts;
extern volatile unsigned int __attribute__((weak)) v224_skips;
extern volatile uint32_t __attribute__((weak)) v224_last_dispsize;
extern volatile unsigned int __attribute__((weak)) v224_stable_frames;
extern volatile unsigned int __attribute__((weak)) v224_total_dwords;
/* v225 (v226) — wide windowed RATE-trace */
extern volatile uint8_t __attribute__((weak)) v225_active;
extern volatile uint8_t __attribute__((weak)) v225_arm_pending;
extern volatile uint32_t __attribute__((weak)) v225_tick;
extern volatile uint32_t __attribute__((weak)) v225_evt_count;
extern volatile uint32_t __attribute__((weak)) v225_overflow;
extern volatile uint32_t __attribute__((weak)) v225_window_remaining;
extern volatile uint32_t __attribute__((weak)) v225_window_opens;
extern volatile uint32_t __attribute__((weak)) v225_addr_capped;
extern volatile uint8_t  __attribute__((weak)) v225_flush_request;
extern volatile uint32_t __attribute__((weak)) v225_max_disp_seen;
extern volatile uint32_t __attribute__((weak)) v225_disp_seq[];
extern volatile uint32_t __attribute__((weak)) v225_disp_seq_idx;
typedef struct {
    uint32_t addr;
    uint32_t new_val;
    uint32_t old_val;
    uint16_t tick;
    uint8_t  mode;
    uint8_t  reserved;
} v225_evt_t;
extern volatile v225_evt_t __attribute__((weak)) v225_evts[];
/* v228 — EEKO chokepoint hook (firmware patch). 65536-slot ring co-armed
 * with v225 by double-RATE. Event = (addr, val, caller_pc, mode, ts).
 * ts = 20-bit us timer (0xC0242014) — MUST match crop_rec.c v228_evt_t. */
typedef struct {
    uint32_t addr;
    uint32_t val;
    uint32_t caller;
    uint32_t mode;
    uint32_t ts;          /* GET_DIGIC_TIMER() 20-bit us, wraps ~1.05s */
} v228_evt_t;
extern volatile uint8_t  __attribute__((weak)) v228_active;
extern volatile uint8_t  __attribute__((weak)) v228_installed;
extern volatile uint8_t  __attribute__((weak)) v228_flush_request;
extern volatile uint32_t __attribute__((weak)) v228_evt_count;
extern volatile uint32_t __attribute__((weak)) v228_overflow;
extern volatile uint32_t __attribute__((weak)) v228_install_calls;
extern volatile uint32_t __attribute__((weak)) v228_uninstall_calls;
extern volatile uint32_t __attribute__((weak)) v228_orig_word;
extern volatile v228_evt_t __attribute__((weak)) v228_evts[];
/* v228 install fn — exposed non-static z crop_rec.c. Weak guard chrání
 * load-order race (cam_dump_init může běžet PŘED crop_rec module load).
 * Per [[project-v250-empirical-3way-2026-05-21]] root cause fix. */
extern void __attribute__((weak)) v228_install(void);

/* v257 substitution diagnostic (2026-05-24) — hook increments v257_subst_count
 * on each v257_table match; v257_mode = OFF/20reg-noSIZE/FULL24. Lets a test log
 * report whether substitution fired + which mode (was previously logging-invisible,
 * since the chokepoint logs the NATIVE value before substitution). */
extern volatile uint32_t __attribute__((weak)) v257_subst_count;
extern volatile int      __attribute__((weak)) v257_mode;

/* v258 EDMAC line-count stretch (anti-tearing). Control vars live in crop_rec;
 * substitution applied inside setedmac_hook (which is the v183 hook on
 * SetEDmac 0xFFA02DB8). Counter local to cam_dump. */
extern volatile int __attribute__((weak)) v258_mode;
extern volatile int __attribute__((weak)) v258_chan;
extern volatile int __attribute__((weak)) v258_yfactor;
extern volatile int __attribute__((weak)) ch19_skip;  /* BUILD 55 — CH19(0x19) off1b 2:1 row-skip (decisive: does CH19 feed preview?) */
/* BUILD 58 — CH19 develop READ decimation, staged armed micro-test (record-safe confirmed wf_f4bed673).
 * ch19_arm: 0=off, 1=passthrough(intercept+native writeback), 2=mild(yb-=ch19_yb_sub), 3=full 2:1(off1b+yb). */
extern volatile int __attribute__((weak)) ch19_arm;
extern volatile int __attribute__((weak)) ch19_yb_sub;
/* BUILD 61 — COHERENT develop decimate: C0F13068 (count, engio hook) + CH19 yb (setedmac) together. */
extern volatile int __attribute__((weak)) dev_dec_arm;
extern volatile int __attribute__((weak)) dev_dec_sub;
/* B773 — decoder V-count 1080 substitution arm (own flag, NOT dev_dec_arm=4:
 * value 4 would trip four legacy >=2/>=3 branches — CH19 2:1 decimation,
 * B82 output-window half, crop_rec list-path subst). */
extern volatile int __attribute__((weak)) c13_arm;
/* BUILD 64 — TIER1 Priority A: develop source-window Y-shift (C0F383D0/D4/DC). win_yoff = rows to shift DOWN. */
extern volatile int __attribute__((weak)) win_yoff;
/* vBILAL preview-height recover (C0F08184 + C0F04910) diag. */
extern volatile int      __attribute__((weak)) vbilal_mode;
extern volatile int      __attribute__((weak)) vbilal_recover;
extern volatile uint32_t __attribute__((weak)) vbilal_live_8184;
extern volatile uint32_t __attribute__((weak)) vbilal_live_4910;
extern volatile int      __attribute__((weak)) vbilal_writes;
/* vPVCTL Preview_Control V source (0x01E81C88/C94 — real fn_05894 input) diag. */
extern volatile int      __attribute__((weak)) vpvctl_mode;
extern volatile int      __attribute__((weak)) vpvctl_addr_sel;
extern volatile int      __attribute__((weak)) vpvctl_vpct;
extern volatile uint32_t __attribute__((weak)) vpvctl_live_c88;
extern volatile uint32_t __attribute__((weak)) vpvctl_live_c94;
extern volatile uint32_t __attribute__((weak)) vpvctl_base;
extern volatile uint32_t __attribute__((weak)) vpvctl_wrote;
extern volatile int      __attribute__((weak)) vpvctl_writes;
/* vEEKO_SRC g_config+0x44 V-dimension source patch diag. */
extern volatile int      __attribute__((weak)) veeko_mode;
extern volatile int      __attribute__((weak)) veeko_vpct;
extern volatile uint32_t __attribute__((weak)) veeko_base_v;
extern volatile uint32_t __attribute__((weak)) veeko_wrote_v;
extern volatile int      __attribute__((weak)) veeko_writes;
static volatile uint32_t v258_subst_count = 0;
static volatile uint32_t v258_last_ya = 0, v258_last_yb = 0;  /* diag: base (pre-mult) */
/* base-tracking to defeat in-place struct reuse runaway: store Canon's original
 * ya/yb per channel + what we last wrote; only re-capture base when the incoming
 * value differs from our last write (= Canon refreshed it). */
static volatile uint32_t v258_base_ya[32], v258_base_yb[32];   /* [V183_HIST] */
static volatile uint32_t v258_wrote_ya[32], v258_wrote_yb[32];
/* BUILD 55 — CH19 off1b 2:1 row-skip experiment counters */
static volatile uint32_t ch19_seen = 0, ch19_applied = 0;
static volatile uint32_t ch19_base_yb = 0, ch19_new_off1b = 0, ch19_new_yb = 0;
/* B747 — atomic readwin: g_config dest +0x44 hi16 patched in the same CH19 pass */
static volatile uint32_t dd_g44_applied = 0, dd_g44_restores = 0, dd_g44_live = 0;
/* B749 — the REST of the coherent g_config V-set (ŘÍDÍCÍ SMĚR fields): B748 proved
 * the input trio (count+CH19+readwin=1169) holds coherently, yet develop stalled
 * after ~7 jobs and LIVE164 stayed 0x4fa => develop OUT/compositor counts still
 * promised 1274 rows while only 1169 exist => flow-law starvation one link down
 * (CRASH00 semaphore again). Patch +0x114 hi16 and +0x144/+0x164/+0x188 low16
 * to the same decimated count, value-matched on the X1 natives (0x0500 / 0x04FA). */
static volatile uint32_t dd_gset_applied = 0, dd_gset_restores = 0;
static volatile uint32_t dd_g164_live = 0, dd_g114_live = 0;
/* B751 — V2 rec4 set: atomic DEST half of the read-win raise (payload half = B81
 * rw block). Early weak decls (the full ones live further down, C allows both). */
extern volatile int __attribute__((weak)) sel_arm;
extern volatile int __attribute__((weak)) rw_arm;
static volatile uint32_t rw_dest_applied = 0, rw_dest_restores = 0, rw_dest_live = 0;
/* B756 — payload ordering ring (see rw payload block) */
static volatile uint32_t rwring[8] = {0};
static volatile uint32_t rwring_n  = 0;
static volatile uint32_t rw_out_fixes = 0;   /* B757: stale-768 out field fixes */
/* BUILD 58/59 — staged armed micro-test diagnostics */
static volatile uint32_t ch19_gate_ok = 0;     /* passed Canon-develop scope gate (src 0d3 + full-FOV) */
static volatile uint32_t ch19_caller_pc = 0;   /* SetEDmac caller of LAST gated CH19 */
static volatile uint32_t ch19_src = 0;         /* src addr of LAST gated CH19 */
static volatile uint32_t ch19_base_off1b = 0;  /* native off1b of LAST gated CH19 */
/* BUILD 59 — capture the MAX-yb gated CH19 = the develop CH19 (yb~2339), with its true src/caller,
 * so we see WHY the scope gate failed (BUILD58 caller>=0xFF000000 gate was wrong = blocked everything). */
static volatile uint32_t ch19_max_yb  = 0;
static volatile uint32_t ch19_max_src = 0;
static volatile uint32_t ch19_max_cpc = 0;
static volatile uint32_t ch19_c13seen = 0;   /* BUILD62 — C0F13068 patched-val the CH19 mirror used */
/* BUILD 61 — engio hook (FUN_00290c80) C0F13068 develop-count diagnostics + patch */
#define ENGIO_HOOK_ADDR 0xFF290C80
#define ENGIO_HOOK_ORIG 0xE5801000   /* str r1,[r0,#0x0] (FUN_00290c80 first insn) */
static volatile int      engio_install_ret = -1;
static volatile uint32_t engio_total   = 0;   /* total engio writes seen (hot-path rate) */
static volatile uint32_t c13068_seen   = 0;   /* C0F13068 writes (gated 1x3 X1) */
static volatile uint32_t c13068_last   = 0;   /* last incoming val */
static volatile uint32_t c13068_new    = 0;   /* last patched val */
static volatile uint32_t c13068_patched= 0;   /* patches applied */
static volatile uint32_t c13068_maxhi  = 0;   /* max high16 seen (=the count, ~2339) */
/* === B769 — EngDrvBits/EngDrvOuts PASSIVE forensics hooks ===
 * B768 WT proof: 13068+26910+26918 shadow-commit as an ATOMIC TRIO at LV-init
 * (+3771ms) and bounce (+47525ms) via a path that is NEITHER FUN_00290C80
 * (single, hooked) nor FUN_00290F98 (list, hooked). ROM boundary scan of the
 * engio module: the only other shadow-maintaining writers are
 *   EngDrvBits FUN_00290D38 (masked single write, prologue e92d40f8)
 *   EngDrvOuts FUN_00290DA4 (block write start+data[]+count, prologue e92d47fc)
 * Hook BOTH log-only (zero writes — B767 Err70 lesson): per-target hit count,
 * committed value, block start/count, caller LR => next armed dump identifies
 * the writer + its call site for the atomic fix. Cache sets 0x29/0x2D free
 * (active: 0x0B/0x39/0x14/0x3D/0x3A/0x00/0x24/0x0F/0x1A). */
#define ENGB_HOOK_ADDR 0xFF290D38
#define ENGB_HOOK_ORIG 0xE92D40F8
#define ENGO_HOOK_ADDR 0xFF290DA4
#define ENGO_HOOK_ORIG 0xE92D47FC
static volatile int      engb_install_ret = -1, engo_install_ret = -1;
static volatile uint32_t engb_total = 0, engo_total_calls = 0;
static const uint32_t engf_targets[3] = { 0xC0F13068, 0xC0F26910, 0xC0F26918 };
static volatile uint32_t eb_hits[3] = {0}, eb_mask[3] = {0}, eb_val[3] = {0}, eb_lr[3] = {0};
static volatile uint32_t eo_hits[3] = {0}, eo_val[3]  = {0}, eo_start[3] = {0},
                         eo_cnt[3]  = {0}, eo_lr[3]  = {0};
/* === B771 — THE missing commit chokepoint: FUN_004FA9E8 (Ghidra-verified) ===
 * Decompile proof: standalone pair-list walker `while(addr!=0xFFFFFFFF){ *addr=val;
 * *shadow=val; }` reading INLINE pairs from RAM global 0x004FB37C — writes HW+shadow
 * itself, never passes FUN_00290F98/C80/D38/DA4 => invisible to every prior hook.
 * This is the CLAUDE.md "commit FUN_004fa9e8" chokepoint. B770 elimination: 13068
 * goes through NO other engio path (Bits 0/561, Outs 0/20684, single 0/2.1M hist,
 * F98-walk sees only other values) => it commits HERE. Substitution = synchronous
 * inline val-match on the RAM list BEFORE the loop runs (Bilal method proper) =>
 * HW+shadow get the substituted value atomically, no async races (B767 Err70 class
 * eliminated). Window 184 subst added too — this is the path its native 0x525
 * recommits used to sneak through (the "loterie"). Cache set 0x0F freed by
 * NOT installing the LESRSZ hook (movie-LV dead since B67: hits=0). */
#define ELST_HOOK_ADDR 0xFF4FA9E8
#define ELST_HOOK_ORIG 0xE92D4010
#define ELST_LIST_ADDR 0x004FB37C
static volatile int      elst_install_ret = -1;
static volatile uint32_t elst_calls = 0, elst_pairs_max = 0;
static volatile uint32_t elst_seen13 = 0, elst_sub13 = 0;
static volatile uint32_t elst_seen184 = 0, elst_sub184 = 0;
/* BUILD 64 — develop source-window Y-shift diagnostics (C0F383D0/D4/DC) */
static volatile uint32_t win_seen    = 0;
static volatile uint32_t win_applied = 0;
static volatile uint32_t win_d0n = 0xffff, win_d4n = 0xffff, win_dcn = 0xffff;  /* native hi16 (Y-start/start/end) */

/* BUILD 66 — LESRSZ V-ratio BUILDER hook (FUN_0068b1f8 @0xFF68B1F8) = THE settable downscaler.
 * [[project_downscaler_FOUND_lesrsz_2026_06_09]] + [[project_yuv_lv_scaler_reversed_2026_05_17]]:
 * builder computes the 8-reg resize cluster (dir@+0, ratio@+4 -> EngDrvOuts block) AND the
 * downstream out-dims (param_2[3]/[4] -> next-stage configs) from param_5=denom (stack[0]),
 * param_6=num (stack[1]), param_7=in-dims ptr (stack[2]).  output = input*num/denom;
 * num<denom -> dir=0 SHRINK, ratio=denom|num<<16; num==denom -> dir=0x80000000 BYPASS
 * (= the 1x3 X1 bug: V never resampled -> top-window crop). Substituting num/denom HERE
 * makes the builder derive MMIO cluster + out-dims COHERENTLY (BUILD62 lesson: all counters
 * must agree; single-reg C0F11ACC pokes failed in May exactly because AC8 stayed bypass).
 * 4 caller units (PATCH_HOOK_CALLER=call-site): 0xFF68B734=HD-V (C0F11BC8 cluster, primary
 * visible path), 0xFF68B8D0=LV-V (C0F11AC8), 0xFF68B7B0=U2 (C0F11B48), 0xFF68B94C=U3
 * (C0F11548). Patch HD/LV only, log all. Empirical May: X1 bypass, X5 enlarge 45/32,
 * X10 45/16 -> hook also answers U1 (in-dims p7) + U2 (call rate) from the handoff.
 * Cache set 0x0F (0xB1F8>>5 & 0x3F) = FREE vs 7 active ROM hooks (0x0B/0x39/0x14/0x3D/
 * 0x3A/0x00/0x24). Apply via reconfigure (zoom-bounce X5->X1), never live-toggle in X1. */
#define LESRSZ_HOOK_ADDR 0xFF68B1F8
#define LESRSZ_HOOK_ORIG 0xE92D47F0   /* stmdb sp!,{r4-r10,lr} (Ghidra memory-read confirmed) */
extern volatile int __attribute__((weak)) lesrsz_arm;  /* crop_rec menu: 0=off 1=log 2=mildHD 3=mildLV 4=mild both 5=2:1 both */
static volatile int      lesrsz_install_ret = -1;
static volatile uint32_t lesrsz_hits = 0;
static volatile uint32_t lesz_cnt[5] = {0};            /* calls per unit (4=unknown caller) */
static volatile uint32_t lesz_den[5] = {0};            /* last native param_5 (denom) per unit */
static volatile uint32_t lesz_num[5] = {0};            /* last native param_6 (num) per unit */
static volatile uint8_t  lesz_ds[5]  = {0};            /* lv_dispsize at last call per unit */
static volatile uint32_t lesz_cpc_other = 0;           /* caller of last unit-4 call */
static volatile uint32_t lesz_in[2][6] = {{0}};        /* param_7[0..5] in-dims, HD/LV (U1 answer) */
static volatile uint32_t lesz_patched = 0;
static volatile uint32_t lesz_nden = 0, lesz_nnum = 0; /* last substituted denom/num */
/* BUILD 67 — RCA BUILD66: builder hook hits=0 -> ICU configurator family does NOT run in movie
 * LV (B5 precedent "our mode = FUN_00512c14"); the LV resize cluster is EEKO-programmed: AC0/AC4
 * per-frame kicks (v250E pc=01e06d21/01e179cb, c1=3462), AC8(dir)/ACC(ratio) STATIC after init
 * (no per-frame writer seen) -> a one-shot ICU write may HOLD (C0F13068 class). Native 1x3 X1:
 * AC8=0x80000000 BYPASS (bug confirmed live), input C0F1A00C=1904x1274 (develop OUT, not full FOV
 * -> U1: clamped upstream; this poke = squeeze PROBE, uncrop needs input fix too).
 * DIRECT POKE (vsync cbr, one-shot per arm change, gated 1x3 X1): AC8=0(SHRINK)+ACC=ratio+AD0=step
 * together (May lesson: v241/v246 ACC-only failed because AC8 stayed bypass). EngDrvOut = Canon
 * single-write (MMIO+shadow). Restore on arm 0/5. Per-vsync clobber detect on AC8 (measures U2:
 * does EEKO rewrite, when?). NO auto-reassert (async reassert vs EEKO = proven deadlock class). */
static volatile int      lesz_pk_arm_applied = 1;  /* last arm value acted on (1=log default) */
static volatile uint32_t lesz_pk_saved = 0;
static volatile uint32_t lesz_pk_nat_ac8 = 0, lesz_pk_nat_acc = 0, lesz_pk_nat_ad0 = 0;
static volatile uint32_t lesz_pk_applied = 0, lesz_pk_restored = 0;
static volatile uint32_t lesz_pk_wrote_acc = 0, lesz_pk_wrote_ad0 = 0;
static volatile uint32_t lesz_pk_clob = 0;         /* vsyncs where AC8 != our 0 while engaged */
static volatile uint32_t lesz_pk_clob_val = 0, lesz_pk_clob_acc = 0;
/* BUILD 68 — id=67 RCA: (a) MMIO C0F11xxx reads from vsync CBR return 0 (V173 dump-task reads OK)
 * -> natives + clobber detect now read EEKO SHADOW (base from 0x01E02AD0 deref, +reg&0x3ffff,
 * v174-proven readable from CBR). (b) freeze X10->X1 = apply #2 fired on FIRST vsync of X1 entry
 * (user toggled arm through menu) = mid-reconfigure write -> X1 path init consumed shrink without
 * coherent downstream -> hang. FIX: settle guard, apply only after LESZ_SETTLE consecutive stable
 * X1 vsyncs. (c) X5 native AC8=1/ACC=0x0020002D(45/32)/AD0=0x000502d8 - step matches builder formula
 * exactly ((0x2800<<5)/45+5)/10=728 => EEKO mirrors builder; cluster REWRITTEN at every mode entry;
 * unit ACTIVE in X5; X1 stable poke = no effect (latch at path init only); consumption at X1 init
 * proven by the freeze. (d) V_OV_LESRSZ2 line was truncated -> split. */
#define LESZ_SETTLE 60
static volatile uint32_t lesz_pk_x1streak = 0;
/* BUILD 67 — engio_hook counter: does ICU single-write path (FUN_00290c80) EVER write the
 * dir/ratio regs (mode init)? Note: includes our own EngDrvOut pokes (lesz_pk_applied*3). */
static volatile uint32_t icu_rsz_seen = 0;
static volatile uint32_t icu_rsz_last_reg = 0, icu_rsz_last_val = 0;

/* === BUILD 69 — FULL-SET OVERRIDE ENGINE (Bilal parametric method, [[project_bilal_parametric_method_2026_06_09]]).
 * The visible 1x3 crop is a COHERENT ~18-reg output-window set (scaler C0F1D + develop C0F38/C0F383Dx +
 * compositor C0F3A/3B), all ~1274 X1 ([[project_output_window_regset_2026_06_09]] BUILD63 scan). Single-reg
 * pokes desync (the rest of the set stays native) -> freeze/no-visual = the whole 720-build failure mode.
 * Bilal writes the WHOLE set as f(2 masters Preview_V/H)+fixed offsets, atomically by RIDING Canon's engio
 * (substitute each reg's value AS Canon writes it during reconfigure -> inherits Canon's order+atomicity),
 * + mirror-guard. We ride the SAME engio chokepoint FUN_00290c80 (where C0F13068 already held, BUILD62).
 * SELF-CALIBRATING (no hardcoded values per CLAUDE.md rule 4): arm=1 captures each reg's native as Canon
 * writes it + derives master_V from anchor C0F38070 (hi16-9, Bilal formula) -> offset[i]=nat_hi[i]-master_V.
 * arm=2 re-asserts VERBATIM (write captured native back = proves whole-set interception+atomicity holds).
 * arm=3 re-asserts PARAMETRIC (hi=target_V+offset[i]; target_V defaults to master_V_native => reproduces
 * natives => proves the offset model is correct). COHERENCE PROOF = arm 2/3 keep preview NORMAL, no freeze/
 * tear across reconfigure. Only THEN (B70) move ov_target_v. Mirror-guard: substitute only AFTER first
 * capture (ov_seen) — first write per reg passes through. Band-gate (hi16 in V-band) auto-filters mode +
 * constants. Gate 1x3 X1. */
#define OV_N 18
static const uint32_t ov_set[OV_N] = {
    0xC0F1D050, 0xC0F1D064,                                  /* scaler */
    0xC0F38070, 0xC0F38080, 0xC0F38094, 0xC0F38134, 0xC0F38144, 0xC0F3844C, /* develop window */
    0xC0F383D0, 0xC0F383D4, 0xC0F383DC,                      /* develop SOURCE window (BUILD64 = live visible) */
    0xC0F3A04C, 0xC0F3A0A0, 0xC0F3A0B0,                      /* compositor */
    0xC0F3B054, 0xC0F3B070, 0xC0F3B074, 0xC0F3B0DC,          /* compositor out */
};
#define OV_ANCHOR 0xC0F38070   /* Preview_V = anchor hi16 - 9 (Bilal C0F38070 formula) */
#define OV_ANCHOR_OFF 9
extern volatile int __attribute__((weak)) ov_arm;       /* crop_rec menu: 0=off 1=calib 2=verb 3=param 4=shift */
extern volatile int __attribute__((weak)) ov_target_v;  /* B70 master V; <=0 => use captured native master */
extern volatile int __attribute__((weak)) ov_shift;     /* B70 arm=4 develop source-window down-shift rows */
static volatile uint32_t ov_nat[OV_N]  = {0};           /* captured native full word */
static volatile uint16_t ov_nat_hi[OV_N]= {0};
static volatile uint8_t  ov_seen[OV_N] = {0};
static volatile uint32_t ov_master_v   = 0;             /* derived native Preview_V (anchor) */
static volatile uint32_t ov_seen_cnt   = 0;             /* distinct regs captured */
static volatile uint32_t ov_appl_cnt   = 0;             /* substitutions applied */
static volatile uint32_t ov_last_arm   = 0;
static volatile uint32_t ov_freeze_guard = 0;           /* writes skipped (band/seen guard) */

static inline int ov_idx(uint32_t reg)
{
    for (int i = 0; i < OV_N; i++) if (ov_set[i] == reg) return i;
    return -1;
}

/* v255 — EEKO IPC cmd-dispatch logger (fn_1B938 hook). Event = (cmd,param,mode,ts).
 * MUST match crop_rec.c v255_evt_t. Captures which IPC cmd code each dispsize
 * sends → empirical X1-vs-X5 differentiator per [[project-eeko-ipc-dispatcher-chain-2026-05-23]]. */
typedef struct {
    uint32_t cmd;
    uint32_t param;
    uint32_t mode;
    uint32_t ts;
} v255_evt_t;
extern volatile uint8_t  __attribute__((weak)) v255_active;
extern volatile uint8_t  __attribute__((weak)) v255_installed;
extern volatile uint32_t __attribute__((weak)) v255_evt_count;
extern volatile uint32_t __attribute__((weak)) v255_overflow;
extern volatile uint32_t __attribute__((weak)) v255_install_calls;
extern volatile uint32_t __attribute__((weak)) v255_orig_word;
extern volatile v255_evt_t __attribute__((weak)) v255_evts[];
extern void __attribute__((weak)) v255_install(void);

/* v256 — fn_12d2c YUV-coef override (desqueeze attempt). Passive until
 * v256_mode menu set. Boot-install hook (B.W passthrough when OFF). */
extern volatile uint8_t  __attribute__((weak)) v256_installed;
extern volatile uint32_t __attribute__((weak)) v256_orig_word;
extern void __attribute__((weak)) v256_install(void);

/* v260 — fn_153e6 entry hook (sync-coherent V raise architecture, 2026-05-28). */
extern volatile int      __attribute__((weak)) v260_mode;
extern volatile int      __attribute__((weak)) v260_v_target;
extern volatile uint32_t __attribute__((weak)) v260_writes;
extern volatile uint8_t  __attribute__((weak)) v260_installed;
extern volatile uint32_t __attribute__((weak)) v260_install_calls;
extern volatile uint32_t __attribute__((weak)) v260_orig_word;
extern volatile uint32_t __attribute__((weak)) v260_orig_check;
extern volatile uint32_t __attribute__((weak)) v260_build_tag;
extern void __attribute__((weak)) v260_install(void);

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

/* B812 — forward decls (BBOX at ~1520 reads them; definitions live at the b4
 * block ~4420 where the rest of the b4 state is). Tentative statics = legal C. */
extern volatile int __attribute__((weak)) d2f_src;
extern volatile int __attribute__((weak)) x5_1x3_arm;   /* B830 — force mi5 in native x5 (level 2) */
extern volatile int __attribute__((weak)) x5_cmos_variant;   /* B836 — B827 sweep value, recorded in BBOX */
/* B838 — CMOS/ADTG bus forensics from crop_rec (green-flip: MMIO deltas = 0, bus is the suspect) */
extern volatile uint32_t __attribute__((weak)) x5dbg_cmos_nat[10];
extern volatile uint32_t __attribute__((weak)) x5dbg_cmos_our[10];
extern volatile int      __attribute__((weak)) x5dbg_cmos_cnt;
extern volatile uint32_t __attribute__((weak)) x5dbg_adtg_800c, x5dbg_adtg_8882, x5dbg_adtg_8884;
extern volatile uint32_t __attribute__((weak)) x5dbg_adtg_8886, x5dbg_adtg_8888;
extern volatile uint32_t __attribute__((weak)) x5dbg_adtg_blkz, x5dbg_adtg_blknz;
extern volatile uint32_t __attribute__((weak)) x5dbg_adtg_8183, x5dbg_adtg_8184;
extern volatile int      __attribute__((weak)) x5dbg_hbin_ds;
extern volatile int      __attribute__((weak)) scaler_hold;          /* B851 scaler hold */
extern volatile uint32_t __attribute__((weak)) scaler_hold_cnt, scaler_hold_val;
extern volatile int      __attribute__((weak)) te2x5_arm;            /* B852 te2 X5 source seed */
extern volatile int      __attribute__((weak)) b883_dsfit;           /* B883 downscale-to-fit test */
extern volatile int      __attribute__((weak)) afull_arm;            /* B887/B890 X1 full-FOV coherent set */
static volatile uint32_t afull_x1_fires = 0, afull_x1_subs = 0, afull_g0 = 99;
static volatile uint32_t te2x5_subs = 0, te2x5_v50 = 0, te2x5_v54 = 0;
extern volatile int      __attribute__((weak)) prevh_hold;          /* B856 Preview_H hold */
extern volatile uint32_t __attribute__((weak)) prevh_cnt, prevh_val;
extern volatile int      __attribute__((weak)) fullpv_arm;          /* B857 full preview set */
extern volatile uint32_t __attribute__((weak)) fullpv_cnt;
extern volatile uint32_t __attribute__((weak)) fullpv_nat[20];      /* B860 x1-1x3 native capture */
extern volatile int      __attribute__((weak)) fullpv_nat_ok;
extern volatile int      __attribute__((weak)) gcfg_h_seed;         /* B862 g_config source seed */
extern volatile uint32_t __attribute__((weak)) gcfg_seed_cnt;
extern volatile int      __attribute__((weak)) anamorf_master;      /* B865 single-item master */
extern volatile int      __attribute__((weak)) anamorf_phase;       /* B865 sequencer phase */
extern volatile int      __attribute__((weak)) anamorf_active;      /* B868 debounce-committed level */
extern volatile int      __attribute__((weak)) b904_bounce_req;     /* B904/905 bounce requests */
extern volatile int      __attribute__((weak)) b906_gate;           /* B906 gate member bits */
/* B875 — EDMAC#9 vertical raise (Bilal height-recover make-room, see crop_rec decl) */
extern volatile int      __attribute__((weak)) ved9_arm;
extern volatile int      __attribute__((weak)) ved9_ya;
extern volatile uint32_t __attribute__((weak)) ved9_seen;
extern volatile uint32_t __attribute__((weak)) ved9_subs;
extern volatile uint32_t __attribute__((weak)) ved9_nat;
/* B870 — synchronous EEKO inH substitution counters (b4_hook x5 block; see block comment there) */
static volatile uint32_t b4x5_fires  = 0;   /* b4 hook passes seen in ds==5 (proves path runs) */
static volatile uint32_t b4x5_n15c   = 0;   /* native x5 payload +0x15c (inH) */
static volatile uint32_t b4x5_n164   = 0;   /* native x5 payload +0x164 (out V) */
static volatile uint32_t b4x5_n40    = 0;   /* native x5 payload +0x40 */
static volatile uint32_t b4x5_n144   = 0;   /* native x5 payload +0x144 */
static volatile uint32_t b4x5_subs   = 0;   /* inH substitutions applied */
static volatile uint32_t b4x5_latch  = 0;   /* B902 armed-latch (see b4_hook x5 block) */
static volatile uint32_t b4x5_n10   = 0;   /* B908: native payload +0x10 = g_config+0x1c source */
/* B932 — liveness LV bufferu (viz watchdog blok) */
static volatile uint32_t lvchk_prev = 0, lvchk_changes = 0, lvchk_last_ms = 0;
/* B907 — per-fire forensics for the x5 b4 passes. B906 had fires=2 subs=1 with the LAST
 * fire's payload native (n15c=480 n164=300) while g_config ended H=1904 / V=768 = the one
 * incoherence the YUV stage dies on. Counters alone cannot say WHICH fire skipped or WHY,
 * so record every pass: incoming dims + each gate member + whether it substituted. */
static volatile uint32_t b4r_15c[4] = {0}, b4r_164[4] = {0}, b4r_g[4] = {0}, b4r_p0[4] = {0};
static volatile uint32_t b4r_n = 0;
extern volatile int __attribute__((weak)) b907_pw;      /* te2 pre-write passes (X1) */
extern volatile int __attribute__((weak)) b907_pw_ok;   /* (5,0) tail marker in place */
extern volatile int __attribute__((weak)) b907_pw_rest; /* restores on disarm */
extern volatile int __attribute__((weak)) b910_cap_ok;   /* X1-1x3 g_config capture taken */
extern volatile int __attribute__((weak)) b910_cap_15c;  /* captured inH  (expect 0x770) */
extern volatile int __attribute__((weak)) b910_cap_164;  /* captured inV  (expect 0x4fa) */
extern volatile int __attribute__((weak)) b924_level;   /* B924 bisect level (0..7) */
extern volatile int __attribute__((weak)) b925_level;   /* B925 výběr (bez efektu) */
extern volatile int __attribute__((weak)) b925_apply;   /* B925 commit */
extern volatile int __attribute__((weak)) b928_f_te2;      /* B928 flag: te2 klon */
extern volatile int __attribute__((weak)) b928_f_payload;  /* B928 flag: payload+g_config */
extern volatile int __attribute__((weak)) b928_f_ratio;    /* B928 flag: jen V poměr */
extern volatile int __attribute__((weak)) b928_f_pay_h;    /* B930 flag: payload jen H */
extern volatile int __attribute__((weak)) b947_mode;       /* B947: 0=off,1..4 varianty poměru */
extern volatile int __attribute__((weak)) b950_mode;       /* B950: Bilalova FOV sada v x5   */
extern volatile int __attribute__((weak)) b950_armed;
extern volatile int __attribute__((weak)) b952_nobounce;   /* B952 A/B: bounce potlačen */
/* ===== B951 — ZÁCHYT PŘECHODU NA 1x3 (user 2026-08-21) ==============================
 * User: „při startu po změně na 1x3 se na vteřinku ukáže roztažený obraz, ale přesně ten
 * SPODEK, který nám chybí, pod ním už je bílo."  To je stav, kdy náhled spodní část
 * PRÁVĚ UKAZUJE — nejcennější vodítko, co máme, a dosud nám celé utíkalo: dump 'N' čeká
 * 1000 ms po přepnutí, takže záblesk byl vždycky dávno pryč.
 * Kandidát na vysvětlení z paměti: `g_config +0x1b0` = svislá pozice okna kompozitoru
 * (band-select Y-offset, zreverzováno z FUN_008e34d2) — proto se vzorkuje spolu s okny
 * +0x184/+0x188 a celou geometrickou rodinou.
 * Čistě pasivní: samá čtení + jeden lehký dump 'T'. Bez armu, vždy zapnuto. */
#define B951_GCFG   0x01E81A80u
#define B951_N      40
static volatile uint32_t b951_ms[B951_N];
static volatile uint32_t b951_w[B951_N][18];
static volatile int      b951_n = 0;
static volatile int      b951_tdone = 0;
static volatile uint32_t b951_bms   = 0;   /* ms, kdy se zařadil dump 'B'      */
/* ===== B953 — CHYTIT TEN ZÁBLESK I OBRAZEM ==========================================
 * B951/B952 běh 2026-08-21 ho konečně změřil (vzorek t=9010 ms, přesně když `6804`
 * přeskočí na 1x3): celý řetězec na ~400 ms spadne na MENŠÍ geometrii —
 *   11394 = 1a00c = 2ff047f (1152x768)   místo 4f9076f (1904x1274)
 *   g184 = 1b0, g188 = 47a               místo 1de / 4fa
 *   3b054 = 30f048f (783x1167)           místo 4ff0777 (1279x1911)
 * a `bnc = 0`, takže to NENÍ náš bounce (B952 ho potlačil) — dělá to Canon sám.
 * Zdroj přitom dodává plný snímek, takže se do menšího okna vejde víc scény =
 * userův „spodek" + nedopsané bílo pod ním. To je downscale-to-fit, který honíme.
 *
 * Dump na kartu ten stav NECHYTÍ: zápis 0,7 MB pipeline pozdrží (v řadě je 3s díra)
 * a než se zapíše, je po něm — přesně proto vyšel dump 'T' identický s 'B'.
 * Proto: při DETEKCI stavu zkopírovat zmenšenou luma (360x240, každý 2. px/řádek)
 * do statické RAM (86 kB) a na kartu ji vysypat AŽ POTOM, mimo ten okamžik. */
/* ===== B955 — FILM PŘECHODU, ne jeden snímek ========================================
 * Běh 2026-08-22 dal PROKAZATELNÝ nález: přechodový snímek NENÍ napůl nedopsaný obraz,
 * ale CELÝ obsah SVISLE ZMENŠENÝ do 65 % výšky LCD. Změřeno korelací proti nativnímu
 * 3x3 dumpu `B`: nejlepší shoda vychází, když se aktivní část roztáhne zpět na PLNÝCH
 * 480 řádků (r=0,632), zatímco hypotéza „nedopsaná horní část" (314 řádků) dává výrazně
 * míň (r=0,474). Takže Canon v tom okamžiku sám dělá downscale-to-fit.
 * Co zůstalo nerozhodnuté: ze KTERÉHO readoutu ten snímek je. Jeden záchyt to rozhodnout
 * nemůže — mezi registry a snímkem je zpoždění (playbook Fáze 5, kontrola 3), a `B953`
 * navíc trefil až tik ZA tím zajímavým (podmínka chtěla `6804=0x0962`, kdežto řádek s
 * zapřaženým scalerem `11ac8=1 11acc=20002d idx=5 g1=0` má ještě `6804=0x0566`).
 * Proto se místo jednoho snímku bere FILM: 10 náhledů po ~55 ms = ~550 ms, každý se
 * svými registry. Rozliší se tím, který snímek vznikl pod kterou geometrií. */
#define B953_W 180
#define B953_H 120
#define B955_N 10
static uint8_t  b953_buf[B955_N][B953_W * B953_H];
static volatile uint32_t b955_r[B955_N][10];
static volatile int      b955_n = 0;
static volatile int      b953_have = 0;   /* 0=nic, 1=v RAM, 2=zapsáno */
static volatile uint32_t b953_ms = 0, b953_11394 = 0, b953_g184 = 0, b953_g188 = 0, b953_3b054 = 0;
/* B954 — POSLEDNÍ snímek přechodu, ne první. Playbook Fáze 5, kontrola 3 („registr != snímek"):
 * mezi přepnutím registrů a prvním snímkem, který v tom stavu vznikne, je zpoždění, takže
 * `vram_lv` v PRVNÍM tiku, kdy podmínka platí, ještě nese snímek Z PŘEDCHOZÍ geometrie —
 * přesně ta chyba, kvůli které jsem 08-20 vyložil zmrzlý X1 snímek jako průlom. Přechod trvá
 * ~400 ms (změřeno B952), takže se do něj vejde ~10 snímků: kopírujeme při KAŽDÉM tiku, co
 * podmínka platí, a na kartu jde ten poslední = zaručeně vzniklý pod přechodovou geometrií. */
static volatile uint32_t b953_first_ms = 0;
static volatile int      b953_cnt = 0;
static volatile uint32_t b953_11ac8 = 0, b953_11acc = 0, b953_11ad8 = 0, b953_1a00c = 0;
/* B956 — payload dims v x5 na PRAVDU readoutu (1904x2402). Vlastní příznak, ne recyklace
 * `b928_f_*`: ty se každý tik přepočítávají z `b924_level` a při vypnutých položkách B927 by
 * je to vynulovalo. Proč zrovna tenhle jediný přidaný lever a proč na tomhle základu:
 *  - B950 v x5 DOSEDLA celá Bilalova trojice (e24 redirect + `08184=2401` + EDMAC#9),
 *    bez Err70, 22,6 fp/s — develop tedy 2402 řádků reálně přijímá.
 *  - Downstream o tom ale neví: `11394`/`1a00c` zůstaly na nativních 1152x768 → obraz
 *    „rozstříhané pruhy" = konzument čte úzké okno z širokého bufferu (špatný stride).
 *  - EEKO bere obě osy VÝHRADNĚ z payloadu (`+0x15c` inH, `+0x164` inV; decompile
 *    FUN_01e15178/FUN_01e14acc), a te2 quad idx=5 má poměr 1/1 (přečteno z eeko_main.bin
 *    2026-08-22) → SIZE = přesně to, co mu do payloadu napíšeme.
 *  - B929 dokázal, že payload cesta BEZ klonu te2 je v x5 zdravá (1904x1274, ph=4, žádný
 *    Err70). B918 „load wall" byl klon te2, ne velikost.
 * Takže: jeden lever, prokázaný mechanismus, na základu, který drží. Desqueeze (poměr) až
 * potom — nejdřív FOV, jak si user určil. */
extern volatile int __attribute__((weak)) b956_pay;
extern volatile int __attribute__((weak)) b957_done;
extern volatile int __attribute__((weak)) b957_holes;
extern volatile int __attribute__((weak)) b957_skip;
extern volatile int __attribute__((weak)) b950_live;
extern volatile int __attribute__((weak)) b950_pend;
extern volatile int __attribute__((weak)) b950_ss;
extern volatile int __attribute__((weak)) b957_want;
extern volatile int __attribute__((weak)) b957_ready;
extern volatile int __attribute__((weak)) b983_dec;
extern volatile int __attribute__((weak)) b984_req;
extern volatile int __attribute__((weak)) b986_entered;
extern volatile int __attribute__((weak)) b986_ret;
/* ===== B988 — HD-V FIT V X1 (Bilalova 5D3 cesta) ====================================
 * Zjištění z Bilalova ORIGINÁLU (`is_supported_mode()`, `magiclantern_bilal` ř. 383+):
 *     if (PathDriveMode->zoom == 1) { if (is_650D||is_700D||is_EOSM||is_100D) return 0;
 *                                     if (is_5D3||is_70D) if (preset==CENTER_Z) return 0; }
 *     if (PathDriveMode->zoom == 5) { if (is_5D3) if (preset != CENTER_Z) return 0; }
 * ⇒ na 5D3 patchuje v **X1 všechno kromě CENTER_Z**, a v x5 **jen CENTER_Z**.
 *   Trvalý keeper `if (lv_dispsize == 1) set_zoom(5);` sedí uvnitř `if (is_DIGIC_5 && lv)`
 *   s komentářem „all of our presets work in x5 mode **because of preview**" — tedy
 *   650D/700D/EOSM/100D, NE 5D3. Na 5D3 x5 nevynucuje vůbec.
 *
 * A naše vlastní data to potvrzují: v X1 nám 1x3 readout normálně dosedá
 * (`B914TR 1,1,...,962011b`) a v BBOXu ds=1 vidíme
 *     08184=525 (1317) · pcOUT=1904x1274 · CWIN V188=1274 · 11bcc=0 11bc8=0 (oba resamplery OFF)
 * zatímco senzor dává 2339 řádků ⇒ náhled nese jen horních ~1274 z 2340 = přesně ten
 * změřený defekt (54,6 %, [[project_1x3_preview_geometry_math_2026_08_20]]).
 * **To není zoom problém, to je FIT problém** — a fit dělá právě HD-V jednotka.
 *
 * Čísla pro X1 (num = 261, Bilalova konvence): 2339 -> 1274, den = 261*2339/1274 = 479
 *     11bcc = 261<<16 | 479 = 0x010501DF     11bd0 = 0x0005007E (krok 126)
 *     11bd8 = 1273 = 0x4F9                   11bdc = (1904-1) | ((2339-1)<<16) = 0x0922076F
 *     11bc8 = 0 (DOWN, až nakonec)
 * Záměrně 2339, ne 2401: 2339 je hodnota, kterou už X1 větev `hivw_arm=4` a `C0F38024`
 * value-matchují (nativní 0x525 -> 0x923). Držet se prověřených hodnot. */
extern volatile int __attribute__((weak)) b988_x1;
static volatile uint32_t b988_hits = 0, b988_wrote = 0;
/* ===== B983 — HD-V FIT JEDNOTKA (C0F11BC8 blok) =====================================
 * Co to je (Bilal, EOSM `crop_rec.c`): `YUV_HD_S_V_E` = C0F11BC8 (směr) a `YUV_HD_S_V` =
 * C0F11BCC (poměr). Nastavuje je v KAŽDÉM presetu a dělá jimi jedinou věc — nacpe libovolně
 * vysoký develop výstup do PEVNÉHO HD YUV bufferu (na EOSM 1056x704, `src/vram.c:94`).
 * Kontrola napříč jeho presety (num má vždycky 0x105 = 261):
 *     1x3 Highest 2538 x 261/958 = 691,5 · Higher 2322 x 261/877 = 691,1
 *     1x3 Medium  2160 x 261/815 = 691,7 · 2.5K   1080 x 261/405 = 696
 * → vždy ~691 řádků = aktivní výška toho bufferu. PROTO Bilal nikde nedecimuje v developu
 *   a nechává `Preview_V` na plné výšce.
 *
 * 5D3 má tutéž periferii — ověřeno z ROM1.BIN, literálový pool 0x68B860:
 *     { C0F11BC0, C0F11BC4, C0F110F4, C0F11BC8 }   <- HD-V  (base+4 = BCC = poměr)
 *     { C0F11AC4, C0F110E4, C0F11AC8, ... }        <- LV-V  (ta v x5 jede)
 * a commit `FUN_0068B734` (bajty ff68b734..ff68b754 z ROM):
 *     bl FUN_0068b1f8 · ldr r0,=C0F110F4 · mov r1,r4 · bl EngDrvOut
 *                     · ldr r0,=C0F11BC8 · mov r2,#8 · add r1,sp,#0xc · bl EngDrvOuts
 * Builder `FUN_0068B1F8` (dekompilován) dává:
 *     num < den -> desc[0] = 0 (DOWN), desc[1] = den | num<<16
 *     desc[2] = (((0x2800 << p3) / num + 5) / 10) & 0x3ff | p3<<16      <- krok
 *     desc[4] = out - 1
 * Sémantika ověřena i ŽIVĚ na sousední LV-V jednotce v x5:
 *     11acc = 0x0020002d -> UP 45/32, 11ad0 = 0x000502d8 -> p3=5, krok 0x2D8 = 728
 *     kontrola vzorce: ((0x2800<<5)/45 + 5)/10 = 728 ✓
 *     11ad8 = 0x437 = 1079 = out-1  ->  768 x 45/32 = 1080 ✓
 *
 * ⛔ A v NAŠICH dumpech je HD-V jednotka NULA — v X1 i v x5, nativně i s naší sadou:
 *     SCAL: 11acc=20002d 11ac8=1 | 11b8c=0 11bcc=0 11bc8=0
 * Nikdy naprogramovaná. To je přesně to „nikdo nedecimuje 2402 na 800".
 *
 * Naše čísla: 2402 -> 800, num = 261 (Bilalova konvence, drží krok v 10 bitech),
 *     den = 261 * 2402 / 800 = 783,9  ->  den = 783   (261*2402/783 = 800,7 -> 800)
 *     poměr = 783 | 261<<16 = 0x0105030F        krok = ((0x2800<<5)/261 + 5)/10 = 126
 *     11bd8 = 799
 * (num=1/den=3 by NEŠLO: krok by vyšel 32768 a do 10bitového pole se nevejde — proto má
 *  Bilal to 261 všude.)
 *
 * KDE se to píše: synchronně v `b4_hooku`, hned po substituci payloadu pro `rec=5` — tedy
 * na tomtéž chokepointu jako všechno ostatní. Z tiku NE (B903: te2 z tiku = hard hang).
 * Pořadí zápisů = Canonovo: enable, poměr, krok, out-1, a SMĚR AŽ NAKONEC (B67 lekce:
 * v241/v246 selhaly proto, že poměr seděl, ale směr zůstal bypass). */
#define B983_HDV_DIR   0xC0F11BC8u
#define B983_HDV_RAT   0xC0F11BCCu
#define B983_HDV_STEP  0xC0F11BD0u
#define B983_HDV_OUT   0xC0F11BD8u
/* ===== B984 — POSLEDNÍ CHYBĚJÍCÍ SLOVO BLOKU: C0F11BDC (`desc[5]`) ===================
 * Běh B983 var. 1 ukázal, že zápis DRŽÍ (`11bcc=105030f`, natives byly nuly, nikdo
 * nepřepsal) — ale obraz zamrzl. Ze stejného dumpu jsem přečetl ŽIVÝ blok sousední
 * LV-V jednotky, kterou programuje Canon sám:
 *     11ac8=80000000 11acc=0 11ad0=0 11ad4=0 11ad8=00000437 11adc=0437077f 11ae0=0 11ae4=0
 * ⇒ Canon sám nechává `AD4`, `AE0`, `AE4` NA NULE (moje obava o „4 chybějící slova" byla
 *   z větší části lichá). Nenulové je jediné: `ADC` = `desc[5]`.
 * Builder: `desc[5] = (param_7[1]-1) | (uRam0248b810 + param_7[4]*0x10000)`
 * a `uRam0248b810` je PŘEČTENO Z ROM (`ROM1.BIN @ 0x68B810`) = **0xFFFF0000**, tedy −0x10000.
 * ⇒ `desc[5] = (in_H − 1) | ((in_V − 1) << 16)`
 * Kontrola na živém vzorku: (1920−1) | ((1080−1)<<16) = 0x0437077F ✓ přesně sedí.
 * Naše čísla: (1904−1) | ((2402−1)<<16) = **0x0961076F**
 *   — a to 2401 je tatáž hodnota, co píšeme do `C0F08184` (Bilalovo `RAW_V − 1`).
 *
 * BONUS z téhož literálového poolu (0x68B7DC..0x68B87C) = KOMPLETNÍ mapa jednotek
 * LESRSZ na 5D3, čtveřice `{regA, regB, enable, blok}` (poměr = blok+4):
 *     C0F11B80 C0F11B84 C0F110F0 **C0F11B88**  -> ratio C0F11B8C = Bilalův YUV_HD_S_H
 *     C0F11B00 C0F11B04 C0F110E8 **C0F11B08**
 *     C0F11A80 C0F11A84 C0F110E0 **C0F11A88**
 *     C0F11500 C0F11504 C0F11110 **C0F11508**
 *     C0F11BC0 C0F11BC4 C0F110F4 **C0F11BC8**  -> ratio C0F11BCC = Bilalův YUV_HD_S_V
 *     C0F11B40 C0F11B44 C0F110EC **C0F11B48**
 *     C0F11AC4 C0F110E4 **C0F11AC8**           -> ratio C0F11ACC = Bilalův YUV_LV_S_V
 * Všechny TŘI Bilalovy registry padnou přesně na `blok+4`. Nezávislé potvrzení modelu. */
#define B983_HDV_D5    0xC0F11BDCu
#define B983_HDV_EN    0xC0F110F4u
#define B983_LVV_EN    0xC0F110E4u
static volatile uint32_t b983_hits = 0, b983_wrote = 0;
static volatile uint32_t b983_nat_dir = 0xFFFFFFFF, b983_nat_rat = 0xFFFFFFFF;
static volatile uint32_t b983_nat_step = 0xFFFFFFFF, b983_nat_out = 0xFFFFFFFF;
static volatile uint32_t b983_nat_en = 0xFFFFFFFF, b983_en_used = 0;
static volatile uint32_t b983_nat_d5 = 0xFFFFFFFF, b983_w_d5 = 0;
static volatile uint32_t b983_w_rat = 0, b983_w_step = 0, b983_w_out = 0;
static volatile uint32_t b984_lvv[8] = {0};   /* živá šablona sousední LV-V jednotky */
/* recon: kdyby Canon tu jednotku někdy sám naprogramoval, chceme ŽIVOU šablonu celého
 * 8-slovného bloku (fotomód, přehrávání, x10 - kdekoliv), ne jen našich pět polí. */
static volatile uint32_t b983_seen = 0;
static volatile uint32_t b983_tmpl[8] = {0};
extern volatile int __attribute__((weak)) b956_menu;
extern volatile int __attribute__((weak)) bilal_recover;   /* Preview_V_Recover (sweep knob) */
extern volatile int __attribute__((weak)) e24_arm;
/* B947 — poměr ve scaleru na ŽIVÉM X1 entry (1,4) = 0x01E4CD54 (memory: PROVEN X1 1x3,
 * 1904×1274, ratio 1/1 = bypass → proto je náhled horní výřez, ne decimace).
 * Zápis MUSÍ být synchronní (B903: te2 z tiku = hard hang) → sedí tady v b4_hooku,
 * který v X1 prokazatelně běží (V_OV_B4_0: ds=1 H15c=0x770 164=0x4fa, hits=8/běh). */
#define B947_TE2_X1   0x01E4CD54u
#define B947_IN_V     0x962u        /* 2402 = RAW_V (6804 hi16, změřeno)                */
static volatile uint32_t b947_fires = 0;   /* X1 preview zprávy viděné (klíč 15c=0x770) */
static volatile uint32_t b947_subs  = 0;   /* zápisů poměru                              */
static volatile uint32_t b947_pay   = 0;   /* zápisů payload inV                         */
static volatile uint32_t b947_rest  = 0;   /* obnovení nativních hodnot                  */
static volatile uint32_t b947_n50   = 0xEE, b947_n54 = 0xEE;  /* nativní poměr entry     */
static volatile int      b947_saved = 0;
extern volatile int __attribute__((weak)) b928_f_pay_v768; /* B931 flag: srovnat SIZE V na 768 */
/* B914 — x5-entry trace ring (crop_rec sampler; change-driven). */
extern volatile uint32_t __attribute__((weak)) b914_w0[24];
extern volatile uint32_t __attribute__((weak)) b914_w1[24];
extern volatile uint32_t __attribute__((weak)) b914_w2[24];
extern volatile int      __attribute__((weak)) b914_n;
extern volatile int      __attribute__((weak)) anamorf_phmax;       /* B866 max phase since boot */
extern volatile uint32_t __attribute__((weak)) anamorf_hist;        /* B866 phase history nibbles */
extern volatile int      __attribute__((weak)) x5dbg_adtg_cnt;
static volatile uint32_t d2f_hits, d2f_writes, d2f_restores;
/* B814 — crop_rec engio-hold counters for C0F38024 (weak, BBOX display only) */
extern volatile uint32_t __attribute__((weak)) d2f_d38_seen;
extern volatile uint32_t __attribute__((weak)) d2f_d38_subs;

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
    /* B768 — develop-count/CH19 write-path forensics: 13068's X1 value
     * (0x0923077f) reaches MMIO via a path NEITHER hooked walker sees
     * (list walk: 12 seen/0 match; single-reg: 0 of 2.1M historically;
     * after a B767 EngDrvOut rewrite it came BACK 3x from an unknown
     * writer). WT src classification (E/D/S) + timestamps vs teardown
     * bursts = writer identity, empirically. All three are commit-once
     * class => no ring-flood risk (v62 lesson). */
    0xC0F13068,  /* develop count — alive 0x0437077f vs native 0x0923077f */
    0xC0F26910,  /* CH19 size — alive 0x04370d20 vs native 0x09230d20    */
    0xC0F26918,  /* CH19 off1b — alive 0xc78 vs native 0x118             */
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

/* B758 — clean-boot reconfigure-loop counters (passive, derived from the
 * pt0002_010_R empirical signature: teardown burst = 08184<-0x02000200,
 * sensor restart-loop = 06804 toggling). Counted in wtrace_poll (VSYNC),
 * reported via the (now always-on) BBOX line => answers whether the LV
 * reconfigure loop runs on a CLEAN boot with nothing armed. */
static volatile uint32_t bb_teardown_ct   = 0;   /* 08184 = 0x02000200 events */
static volatile int32_t  bb_teardown_last = 0;   /* ms_rel of last teardown   */
static volatile uint32_t bb_6804_ct       = 0;   /* 06804 change events       */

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
/* BUILD 57 (2026-06-09) — DEVELOP EDMAC clobber detector. CH18 (Hiv ingest) +
 * CH19 (develop READ from capture, record-safe) size+off1b live in EEKO shadow at
 * base+0x26810/0x26910 (size: yb<<16|xb) and +0x2681c/0x2691c (off1b/stride).
 * Per-vsync change-count answers THE wall question: does EEKO rewrite the develop
 * EDMAC every frame (chg ~= vsync => clobber => CH18/CH19 yb lever DEAD) or only on
 * mode-switch (chg ~0 => HELD => record-safe EDMAC decimation lever LIVES, BUILD55
 * crash was init-desync only). PASSIVE — read-only shadow sample. [[project_record_safe_develop_downscale_2026_06_09]] */
static volatile uint32_t v174_last_ch18sz   = 0xFFFFFFFF;
static volatile uint32_t v174_last_ch19sz   = 0xFFFFFFFF;
static volatile uint32_t v174_last_ch18o1b  = 0xFFFFFFFF;
static volatile uint32_t v174_last_ch19o1b  = 0xFFFFFFFF;
static volatile uint32_t v174_chg_ch18sz    = 0;
static volatile uint32_t v174_chg_ch19sz    = 0;
static volatile uint32_t v174_chg_ch18o1b   = 0;
static volatile uint32_t v174_chg_ch19o1b   = 0;
static volatile uint32_t v174_val_ch18sz    = 0;  /* last-seen held value (for print) */
static volatile uint32_t v174_val_ch19sz    = 0;
static volatile uint32_t v174_val_ch18o1b   = 0;
static volatile uint32_t v174_val_ch19o1b   = 0;

/* v229 (2026-05-11) — passive RAM watcher for C0F11394 SIZE source.
 *
 * Per project_eeko_size_source_verified_2026_05_11: disasm chain
 * fn_15178/fn_153E6 → fn_149CE → fn_05894 confirms C0F11394 SIZE write reads
 * MEM(r5 + 0x4) - 1 where r5 = literal 0x01E81C84 = 0x01E81C70 + 0x14.
 * Therefore MEM(0x01E81C88) holds the packed (V<<16)|H source, written ONCE
 * per mode change by an upstream EEKO function we haven't yet identified.
 *
 * Trace pt0002_006_X.log derived prediction:
 *   m=1: MEM(0x01E81C88) = 0x04F90770 (C0F11394 = 0x04F9076F)
 *   m=5: MEM(0x01E81C88) = 0x02FF0480 (C0F11394 = 0x02FF047F)
 *
 * This watcher samples per-vsync, captures changes into a 32-entry ring with
 * { frame_ctr, lv_dispsize, value }. Purpose:
 *  (1) confirm runtime value matches disasm prediction,
 *  (2) measure transition timing on mode change (single-shot? burst?),
 *  (3) detect any concealed re-writer (chg > N_modes_visited).
 * NO writes. Zero risk. Foundation for v230 active override.
 */
#define V229_RING_SIZE 32
static volatile uint32_t v229_last_val      = 0xFFFFFFFF;
static volatile uint32_t v229_sample_count  = 0;       /* total vsync samples */
static volatile uint32_t v229_chg_count     = 0;       /* total value changes */
static volatile uint32_t v229_ring_seq  [V229_RING_SIZE];  /* frame_ctr */
static volatile uint32_t v229_ring_mode [V229_RING_SIZE];  /* lv_dispsize */
static volatile uint32_t v229_ring_val  [V229_RING_SIZE];  /* MEM(0x01E81C88) */
static volatile uint32_t v229_ring_idx      = 0;
static volatile uint32_t v229_ring_wrap     = 0;       /* 1 = ring wrapped */

/* v230 (2026-05-11) — V source (0x01E81C94) sampler + write probe + override.
 *
 * v229 probe confirmed MEM(0x01E81C88) = H_raw (low 16). Disasm of fn_05894
 * 0x05A48..0x05A52 reveals V_raw is composed from MEM(r5+0x10) = MEM(0x01E81C94).
 * Therefore C0F11394 SIZE write = ((V-1)<<16) | (H-1), both from RAM struct.
 *
 * Three layers, each menu-gated:
 *  (1) V sampler — always-on, mirror of v229 H sampler (passive).
 *  (2) Write probe (v230_mode = 1) — single-shot write-and-restore of
 *      MEM(0x01E81C88), records pre/post values + interrupt trap flag.
 *      Verifies ICU writability of EEKO RAM area at this address.
 *  (3) Active override (v230_mode = 2) — polling-mode H stretch. Every
 *      cam_dump_task iteration (~10 ms in 1x3+LV), writes target H to
 *      MEM(0x01E81C88). Target = native_H_raw * v230_h_pct / 100. V stays.
 *
 * Gate: lv && is_movie_mode() && crop_preset_index == 1 (only 1x3 LV).
 * v230_h_pct slider: 100..200 (% of native H). Default 100 = no-op even
 * when override active = safe to toggle and confirm before stretching. */
extern volatile int      __attribute__((weak)) v230_mode;        /* 0=off,1=probe,2=override */
extern volatile int      __attribute__((weak)) v230_h_pct;       /* 100..200 */
extern volatile int      __attribute__((weak)) preview_h_x5;     /* direct Hs target (1152=native) */
extern volatile int      __attribute__((weak)) preview_v_x5;     /* direct V target (768=native, info-only) */
/* v232 — share Bilal's stretch slider with v230 EEKO RAM patch for
 * coherent Bilal ICU + EEKO override. If non-zero (and != 100), v230 uses
 * THIS pct instead of v230_h_pct → single slider drives ALL 13 ICU regs
 * (v218 EngDrvOutLV) AND 11394 EEKO RAM source (v230). */
extern volatile int      __attribute__((weak)) bilal_h_stretch;  /* 50..200 */

static volatile uint32_t v230_v_last_val    = 0xFFFFFFFF;
static volatile uint32_t v230_v_chg_count   = 0;
static volatile uint32_t v230_v_ring_seq  [V229_RING_SIZE];
static volatile uint32_t v230_v_ring_mode [V229_RING_SIZE];
static volatile uint32_t v230_v_ring_val  [V229_RING_SIZE];
static volatile uint32_t v230_v_ring_idx    = 0;
static volatile uint32_t v230_v_ring_wrap   = 0;

/* Probe state */
static volatile uint32_t v230_probe_runs     = 0;     /* completed probe cycles */
static volatile uint32_t v230_probe_pre_val  = 0;     /* MEM(0x01E81C88) before write */
static volatile uint32_t v230_probe_post_val = 0;     /* MEM(0x01E81C88) immediately after restore */
static volatile uint32_t v230_probe_post_us  = 0;     /* re-read after ~few hundred us */

/* Override state */
static volatile uint32_t v230_ov_writes      = 0;     /* total writes performed */
static volatile uint32_t v230_ov_h_native    = 0;     /* native H captured on first poll per mode */
static volatile uint32_t v230_ov_h_target    = 0;     /* last H value we wrote */
static volatile uint32_t v230_ov_last_seen   = 0;     /* last MEM(0x01E81C88) read after our write */
static volatile uint32_t v230_ov_drift       = 0;     /* count of mismatches between our write and readback */
static volatile uint32_t v230_ov_mode_seen   = 0;     /* lv_dispsize at last override write */

/* v231 (2026-05-11) — full struct snapshot to find non-dimension fields.
 *
 * Per architectural wall test: C0F11394 H/V SIZE has freeze in BOTH directions.
 * Struct @ 0x01E81C84 has more fields than just +0x4 (H) and +0x10 (V) —
 * helper fn_04B94 reads +0x0, +0x8, +0x14 too. Some of those may be scaler
 * ratios that DON'T trigger DMA mismatch when changed.
 *
 * This dumper snapshots 16 words (64 B) of struct on EVERY field change.
 * Ring of 16 snapshots. From data, derive which fields are H/V dims (mode-
 * tracking obvious values) vs which are ratios (constants or different
 * scaling pattern). */
#define V231_NWORDS    16
#define V231_RING_SIZE 16
static volatile uint32_t v231_last_snap[V231_NWORDS];
static volatile uint32_t v231_chg_count  = 0;
static volatile uint32_t v231_ring_seq  [V231_RING_SIZE];
static volatile uint32_t v231_ring_mode [V231_RING_SIZE];
static volatile uint32_t v231_ring_snap [V231_RING_SIZE][V231_NWORDS];
static volatile uint32_t v231_ring_idx   = 0;
static volatile uint32_t v231_ring_wrap  = 0;

/* v234 (2026-05-12) — c0f1a00c source patcher.
 *
 * Per project_eeko_1a00c_source_verified_2026_05_12: disasm of EEKO
 * lr=0x01E1535B (writer of c0f1a00c, fn_0F8B2) shows formula
 *   c0f1a00c = ((V-1) << 16) | (H-1)
 * with H,V sourced from r8=0x01E81A80 struct:
 *   H = MEM(0x01E81BDC)
 *   V = MEM(0x01E81BE4)
 * (For mode 5 the ROM-table scaling entries are all 1 → unscaled.)
 * Branch condition: MEM(0x01E81A84). Non-zero = path-2 (always r4=r5=r6=r7=1
 * hardcoded). Zero = path-1 (uses mode-table entries — also all 1 for m=5).
 *
 * Layers (mirror v230 design):
 *  (1) Passive samplers — always-on; capture changes of all four RAM
 *      addresses (0x01E81BDC, 0x01E81BE4, 0x01E81A80, 0x01E81A84) per vsync.
 *  (2) Active patch (v234_mode = 1) — when v230 override is active AND a
 *      coherent m=5 state is detected (lv_dispsize==5 && cur_h_lo==0x480
 *      && cur_v_lo==0x300), write target H to MEM(0x01E81BDC) so the
 *      1A00C writer chain produces the same stretched geometry. V stays
 *      unchanged (the H slider does not change vertical).
 *
 * Goal: eliminate the 11394↔1A00C divergence that caused v232/v233 freezes. */
extern volatile int      __attribute__((weak)) v234_mode;          /* 0=passive, 1=RAM patch, 2=RAM+MMIO */
static volatile uint32_t v234_h_last_val   = 0xFFFFFFFF;   /* MEM(0x01E81BDC) */
static volatile uint32_t v234_v_last_val   = 0xFFFFFFFF;   /* MEM(0x01E81BE4) */
static volatile uint32_t v234_a80_last_val = 0xFFFFFFFF;   /* MEM(0x01E81A80) */
static volatile uint32_t v234_a84_last_val = 0xFFFFFFFF;   /* MEM(0x01E81A84) */
static volatile uint32_t v234_h_chg_count   = 0;
static volatile uint32_t v234_v_chg_count   = 0;
static volatile uint32_t v234_a80_chg_count = 0;
static volatile uint32_t v234_a84_chg_count = 0;
/* per-mode last-seen snapshots for cross-check */
static volatile uint32_t v234_m1_h  = 0, v234_m1_v  = 0;
static volatile uint32_t v234_m5_h  = 0, v234_m5_v  = 0;
static volatile uint32_t v234_m10_h = 0, v234_m10_v = 0;
/* patch counters */
static volatile uint32_t v234_writes        = 0;
static volatile uint32_t v234_h_native      = 0;   /* MEM(0x01E81BDC) just before patch */
static volatile uint32_t v234_h_target      = 0;   /* value we wrote */
static volatile uint32_t v234_h_last_seen   = 0;   /* readback */
static volatile uint32_t v234_drift         = 0;
/* v234 mode=2 direct MMIO write counters */
static volatile uint32_t v234_mmio_writes   = 0;   /* total direct c0f1a00c writes */
static volatile uint32_t v234_mmio_native   = 0;   /* c0f1a00c before write */
static volatile uint32_t v234_mmio_target   = 0;   /* value composed and written */
static volatile uint32_t v234_mmio_last     = 0;   /* readback */
static volatile uint32_t v234_mmio_drift    = 0;

/* === v251 (2026-05-22) — EEKO g_config @ 0x01E81A80 passive sampler.
 *
 * Per [[project-eeko-yuv-pipeline-writers-2026-05-21]] (capstone disasm):
 *   g_config @ 0x01E81A80 = EEKO geometry config block. fn_153e6 (called via
 *   fn_1a6ea→fn_1b938→{15178|153E6} chain) fills it from caller-struct, then
 *   fn_12d2c iterates count channels writing C0F39/3A pipeline regs via
 *   reg_lut indexed thunk (fn_1153c).
 *
 * Block layout (reversed):
 *   +0x28           count    (loop bound for fn_12d2c iterations)
 *   +0x38 + i*0x34  group A value (channel i)  → C0F3ABD8/F10/ACA8/E40/EA8...
 *   +0x3c + i*0x34  group B value (channel i)  → C0F3AC0C/F44/ACDC/E74/EDC...
 *   +0x15C          C0F1A00C H source           (v234 already patches)
 *   +0x208          C0F11394 SIZE source        (v230 already patches)
 *
 * v251 Fáze A goal: capture per-dispsize native (X1/X5/X10) of count +
 * group A/B per channel → derive empirical override for v251 PATCH (next
 * build). Same idea jako v230 probe before override.
 *
 * Read-only. Passive. Auto-armed. Gates: lv && crop_preset_index == 1 (1x3). */
#define V251_GCFG_BASE     0x01E81A80
#define V251_GCFG_COUNT    0x28
#define V251_GCFG_GA_OFS   0x38
#define V251_GCFG_GB_OFS   0x3C
#define V251_GCFG_STRIDE   0x34
#define V251_MAX_CH        12        /* safety clamp on count read from RAM */
#define V251_NUM_SLOTS     3         /* slot 0=X1, 1=X5, 2=X10 */

/* v251 build 5 (2026-05-22) — extension: EEKO state struct dumps.
 * Per [[project-eeko-swap-pair-full-chain-2026-05-22]]:
 *   fn_188b8 swap orchestrator literal r4 = MEM(0x01e18a6c) = 0x01E8053C
 *   = SAME jako v249 multi-region state2.
 * Dyn skip gate @ +0x90, mi1 @ +0x10, mi2 @ +0x14.
 * Also dump v249 g_state2 @ 0x01E80390 (per session save 2026-05-21).
 * Goal: resolve kontradikce (build 3 swap pair sample X1=0/1 vs cbnz-skip-logic). */
#define V251_STATE_BASE    0x01E8053C    /* fn_188b8 state struct */
#define V251_STATE2_BASE   0x01E80390    /* v249 g_state (alt) */
#define V251_STATE_DWORDS  0x28          /* 0..+0xA0 inclusive = 41 dwords; round to 40 */

static volatile uint32_t v251_seen[V251_NUM_SLOTS];     /* nonzero = captured */
static volatile uint32_t v251_count[V251_NUM_SLOTS];    /* clamped count per slot */
static volatile uint32_t v251_groupA[V251_NUM_SLOTS][V251_MAX_CH];
static volatile uint32_t v251_groupB[V251_NUM_SLOTS][V251_MAX_CH];
static volatile uint32_t v251_state[V251_NUM_SLOTS][V251_STATE_DWORDS];   /* full dump 0x01E8053C+0..+0xA0 */
static volatile uint32_t v251_state2[V251_NUM_SLOTS][V251_STATE_DWORDS];  /* full dump 0x01E80390+0..+0xA0 */
/* 2026-05-24: FULL g_config header [0x00..0x68] per dispsize. Per
 * [[project-eeko-full-chain-payload-2026-05-24]]: fn_153e6 copies IPC payload
 * msg+0x00..+0x68 here; X1<->X5 differentiator lives in this header (v251 only
 * sampled +0x38 group A/B = X1==X5). Diff of this = the desqueeze payload. */
#define V251_GCFG_HDR_DW   124   /* 0x1F0/4 = FULL descriptor (2026-06-01: was 26=0x68). EEKO COMPUTES every
                                  * stage V from this one descriptor; need +0x15c(dw0x57) scaler-V src,
                                  * +0x1bc/+0x1c0(dw0x6f/0x70) SIZE-V src, +0x40/+0x44 H/V, +0x174 margin.
                                  * Per project_eeko_stage_v_dataflow_2026_06_01. */
static volatile uint32_t v251_gcfg_full[V251_NUM_SLOTS][V251_GCFG_HDR_DW];
/* 2026-06-01: Preview_Control @0x01E81C70 = EEKO COMPUTED OUTPUTS (per-stage V/H) +
 * static ratio table @0x01E4C284 (per-mode scaler ratios). With full g_config this maps
 * the input->output V flow in ONE camera cycle (confirms single-seed + native value). */
#define V251_PCTRL_BASE    0x01E81C70
#define V251_PCTRL_DW      16        /* +0x00..+0x40: SIZE-V@+0x24, scaler-V@+0x30, H@+0x18/+0x38 */
#define V251_RATIO_BASE    0x01E4C284
#define V251_RATIO_DW      20        /* first dwords of ~4 records (stride 0x38; n0/n4 ratio @+0x00/+0x04) */
static volatile uint32_t v251_pctrl[V251_NUM_SLOTS][V251_PCTRL_DW];
static volatile uint32_t v251_ratio[V251_NUM_SLOTS][V251_RATIO_DW];
static volatile uint32_t v251_count_raw_last = 0;       /* last raw MEM read (pre-clamp) */
static volatile uint32_t v251_ticks      = 0;           /* idle task iterations */
static volatile uint32_t v251_captures   = 0;           /* total snapshots taken */
static volatile int      v251_last_ds    = -1;          /* last dispsize sampled */

/* BUILD 86 — GENERIC PER-FRAME POKER (debug superstructure v2). Poke base+off=val
 * every idle tick when armed (beats downstream recompute that killed B85's +0x28
 * source-patch). Auto-revert: capture native on first poke, restore on disarm. */
extern volatile int __attribute__((weak)) poke_arm;
extern volatile int __attribute__((weak)) poke_base;
extern volatile int __attribute__((weak)) poke_off;
extern volatile int __attribute__((weak)) poke_val;
/* BUILD 96 — E24 direct-write status (see block in v251_idle_task) */
extern volatile int __attribute__((weak)) e24_arm;   /* crop_rec menu (redeclared below) */
/* B758 — crop_rec-side E24 list-path counters (own gate in crop_rec, no weak-read
 * of the ARM value involved) => independent proof whether E24 actually ran. */
extern volatile uint32_t __attribute__((weak)) e24_lst_hits, e24_lst_subs;
/* BUILD 97 — E24 substitution at the single-reg engio chokepoint (engio_hook) */
static volatile uint32_t e24_eng_hits = 0;   /* C0F26808 writes seen at 0xFF290C80 */
static volatile uint32_t e24_eng_subs = 0;   /* values substituted -> 0x4188F800 */
/* BUILD 741 — HIV window raise, single-reg path counters (list-path twins live in crop_rec) */
extern volatile int __attribute__((weak)) hivw_arm;   /* 0=off 1=log 2=1600 3=2000 4=2339 */
extern volatile uint32_t __attribute__((weak)) hivw_seen_184, hivw_subs_184;
extern volatile int      __attribute__((weak)) bilal_fov_arm;   /* B810 */
extern volatile uint32_t __attribute__((weak)) bilal_fov_hits, bilal_fov_subs;
extern volatile uint32_t __attribute__((weak)) bilal_fov_last184, bilal_fov_last713;
extern volatile uint32_t __attribute__((weak)) hivw_seen_810, hivw_subs_810;
static volatile uint32_t hivw_e_seen184 = 0, hivw_e_subs184 = 0;
static volatile uint32_t hivw_e_seen810 = 0, hivw_e_subs810 = 0;
/* B815 — C0F38024 (develop CH0 read-window V) hold at the REAL commit path.
 * Ghidra 2026-08-16: FUN_0068deb0 (38xxx post-hook writer) commits C0F38024
 * with a straight EngDrvOut -> FUN_00290c80 (single-reg path THIS hook sits on),
 * value = builderOutput[0x10] | builderOutput[0x14]<<16 (native 0x05250207,
 * hi16=0x525=1317). It is NOT in any FUN_00290F98 batch list — B814's crop_rec
 * list-hold saw d38s=0/0 exactly because of this. seen/subs/last are the
 * single-path twins of crop_rec d2f_d38_seen/subs. */
static volatile uint32_t d38_e_seen = 0, d38_e_subs = 0, d38_e_last = 0;
/* B744 — EDMAC#24 (ch 0x18) size raise via setedmac_hook */
extern volatile uint32_t __attribute__((weak)) hivw_sight[4];
extern volatile uint32_t __attribute__((weak)) hivw_sight_n;
static volatile uint32_t hivw_ed_seen = 0, hivw_ed_subs = 0, hivw_ed_nat_yb = 0;
/* B745 — C0F13068 patched on the LIST path in crop_rec; this is the mirror source
 * for the B62 CH19 guard and the (now guarded) B84 readwin block. */
extern volatile uint32_t __attribute__((weak)) hivw_c13_seen, hivw_c13_subs, hivw_c13_new;
extern volatile uint32_t __attribute__((weak)) hivw_c13_last;
static volatile uint32_t e24_dw_writes  = 0;
static volatile uint32_t e24_dw_reverts = 0;
/* B762 — HIV window 5 Hz reassert (see block after BBOX) */
static volatile uint32_t w184_rewrites  = 0;
/* B765 — MARV 08578 display-mode substitution (see engio_hook block) */
static volatile uint32_t m578_seen = 0, m578_subs = 0;
/* B774/B775 — m578 re-enable at master level 2 (see engio_hook block) */
static volatile uint32_t m578_writes = 0;
/* B776 — te2 REQ force (master level 3, see 5Hz block) */
static volatile uint32_t req_writes = 0, req_last = 0, app_last = 0;
/* B777 — te2 mode-index direct force (master level 4 fallback) */
static volatile uint32_t mi_writes = 0;
/* B777b — did our (4,0) write actually STICK? If EEKO re-derives the mode index
 * every frame this reverts and the whole mi lever is the wrong axis; if it holds
 * and the display still stalls, the te2 entry itself is the next question. That
 * distinction is the entire point of the level-4 test, so count it explicitly. */
static volatile uint32_t mi_reverts = 0;
/* B777d — mi1 drift forensics: nibble ring of the values we found it at, plus any
 * value outside the known {1,4,5,6} enumeration. */
static volatile uint32_t mi_hist = 0, mi_hist_last = 0xFFFFFFFF, mi_unknown = 0;
/* B778 — X5 display geometry writes into g_config (master level 5) */
/* B779 — how often mi1 was found back at the X1 value 1 (the harmful one), and how
 * many holds the high-rate setedmac path had to do vs the 5 Hz tick. */
static volatile uint32_t mi_saw1 = 0, mi_hook_writes = 0;
/* === B794 (2026-08-15) — DYNAMIC TRANSITION WATCH (user „červ" nápad) ==========
 * Statický ROM x-ref na state fieldy vrací [] — adresují se přes base registr, tak
 * je Ghidra nevidí (= proč jsme mi1/APP/+0x90 writery nikdy nenašli staticky). Řešení:
 * dynamický watch v nejrychlejším hooku (engio ~800k/dump). Zaznamenej KAŽDOU změnu
 * sledovaných state slov + fázový kontext (rec4_live/pdm_zoom/ds) → empirická sekvence
 * přechodů = kdy se mi1 stane 6 (X10) a kdy APP uvázne na 0x07, ve které fázi.
 * Úroveň A (tady): vidí KDY + na CO + v jaké fázi (ne PC writera = to je Úroveň B
 * s CP15 watchpointem, později). ctx = rec4live<<0 | pdmzoom<<4 | (ds&0xf)<<8. */
/* B809 — N6-A ordered path/order tracer. Single global ring across ALL watched
 * targets (one wt_idx) => the interleaved ORDER of state changes is preserved =
 * the tool for the alive-vs-held path/order gap (registers match, order differs,
 * [[project_strategyA_upstream_verify_2026_08_15]]). Deepened 24->64 to hold a full
 * reconfigure sequence; +5 geometry targets (Hiv/develop-win/te2-entry/te2-V/g164)
 * so we see WHEN each settles relative to mi1/APP flips. */
#define WT_N 64
#define WT_NTAG 13   /* 0mi1 1mi2 2APP 3REQ 4dyn90 5zcw98 6zcw9c 7pend 8Hiv 9d38 10te2ent 11te2V 12g164 */
static volatile uint32_t wt_tag[WT_N];   /* which target changed */
static volatile uint32_t wt_val[WT_N];    /* new value */
static volatile uint32_t wt_ctx[WT_N];    /* phase context */
static volatile uint32_t wt_ms[WT_N];     /* ms clock */
static volatile uint32_t wt_idx = 0, wt_cnt = 0;
static volatile uint32_t wt_last[WT_NTAG] = {
    0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,
    0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF};
static inline void wt_check(uint32_t tag, uint32_t cur)
{
    if (cur == wt_last[tag]) return;
    wt_last[tag] = cur;
    if (wt_cnt == 0 && wt_idx == 0) { /* first-ever seeds silently to avoid a full ring of inits */ }
    uint32_t i = wt_idx & (WT_N - 1);
    wt_tag[i] = tag; wt_val[i] = cur;
    wt_ctx[i] = (uint32_t)((MEM(0x01E81A80) == 4 ? 1u : 0u)
              | (((MEM(0x56424) >> 16) & 0xF) << 4)
              | (((uint32_t)lv_dispsize & 0xF) << 8));
    wt_ms[i] = (uint32_t)get_ms_clock();
    wt_idx++; wt_cnt++;
}
/* B784 — defined further down (dump trigger queue); used by the applied-state
 * auto-dump in the 5 Hz block above it. */
static inline void pt_tq_push(char reason, uint32_t sweep_val);

/* Active te2 entry, derived exactly like EEKO does (dump-verified 2026-08-07:
 * mi(1,4) -> 0x01E4CD54 v=0x4fa=1274 frozen, mi(4,0) -> 0x01E4D74C v=0x438=1080
 * alive). Entry +0x08 = V. Reported so we can see whether flipping the index
 * really moved the geometry the display stage reads. */
#define V777_TE2_TBL  0x01E4C52Cu
static inline uint32_t v777_te2_entry(void)
{
    return V777_TE2_TBL + MEM(0x01E8053C + 0x10) * 0x488u
                        + MEM(0x01E8053C + 0x14) * 0xE8u;
}
extern volatile int __attribute__((weak)) fullset_arm;
extern volatile int __attribute__((weak)) fullset_retries;   /* B782 convergence re-bounces */
/* B792 — SSLT input-struct substitution counters (hook je až níže, BBOX je tady nahoře) */
static volatile uint32_t vsd_sub_cnt   = 0;  /* substitutions performed */
static volatile uint32_t vsd_sub_lastc = 0;  /* orig p[0xc] seen by last subst (0x508=X1 came in, 0x318=already ours/X5) */
/* B807 — upstream PATH-1 develop-window raise: p[8]-1 = C0F38024 hi16 (develop CH0
 * window V). Native X1 = 0x526 (1318 -> window 1317); raise to 0x641 (-> 1600) so the
 * develop-IN window TRACKS the Hiv raise (C0F08184=1600). Fires at upstream levels
 * (fullset 1..5), NOT the level-6 X5-alive branch. Derived: builder FUN_0050a688
 * param_2[5]=p[8]-1, committer packs into C0F38024 hi16 (native 0x525 = 1318-1 ✓). */
static volatile uint32_t vsd_up_cnt    = 0;  /* B807 upstream p[8] raises performed */
static volatile uint32_t vsd_up_lastp8 = 0;  /* native p[8] seen by last upstream raise */
/* B817 — RSHD ratio recon counters (hook fn rshd_hook je až níže; BBOX je nahoře).
 * Deklarace nahoře, aby je BBOX (~ř.1555) viděl před definicí hooku (~ř.3714). */
static volatile int      rshd_install_ret = -1;  /* -1 = sampler mode (no ROM hook, see engio_hook) */
static volatile uint32_t rshd_hits = 0;      /* sample count (liveness) */
static volatile uint32_t rshd_p2[3] = {0};   /* V rows = (C0F08548>>16)+1 per X1/X5/X10 */
static volatile uint32_t rshd_p4[3] = {0};   /* RAM 0x2D354[+8] = full ratio (int.frac) */
static volatile uint32_t rshd_ram[3] = {0};  /* RAM 0x2D354[+4] = fractional DDA step */
/* B820 — complete sensor-bin decimate set (see crop_rec bin_set_arm decl). Producer (C0F08
 * bin) + all consumers shrunk to V_bin, Hiv unchanged. Level -> V_bin: 1=1189,2=1170,3=1280. */
extern volatile int __attribute__((weak)) bin_set_arm;
static volatile uint32_t bset_prod = 0;   /* producer regs written (08030/024/038) */
static volatile uint32_t bset_cons = 0;   /* consumer regs shrunk (13068/38024/38070/42014) */
static volatile uint32_t bset_ed   = 0;   /* EDMAC#24 (26810) shrunk in setedmac */
static inline uint32_t bin_set_v(void)
{
    switch (WEAK_READ(bin_set_arm)) { case 1: return 1189; case 2: return 1170; case 3: return 1280; }
    return 0;
}
/* B801 — frame-trigger hook countery (fp_hook je až níže, BBOX je nahoře) */
static volatile int      fp_install_ret = -1;
static volatile uint32_t fp_hits    = 0;
static volatile uint32_t fp_last_ms = 0;
static volatile uint32_t fp_p3_or   = 0;   /* OR všech param_3 (job bity) */
static volatile uint32_t fp_prev_ms = 0;
static volatile uint32_t fp_max_gap = 0;   /* max mezera mezi voláními (ms) = stall detekce */
/* B803 — completion cb hook (FUN_005112b8): proč LVDV task čeká? Completion doběhne?
 * param_2 (r1) = error code (completion cb: if param_2!=0 → error path). Když completion
 * counter STOJÍ (nevolá se) = stage se zasekne PŘED completion → task čeká věčně. */
static volatile int      cp_install_ret = -1;
static volatile uint32_t cp_hits    = 0;
static volatile uint32_t cp_last_ms = 0;
static volatile uint32_t cp_p2_last = 0;   /* poslední param_2 (error code) */
static volatile uint32_t cp_p2_err  = 0;   /* kolikrát param_2 != 0 (completion s chybou) */
/* B804 — snapshot fp_hits při zapnutí force (level>=8). fparm = fp_hits - fp_at_arm =
 * kolik develop framů proběhlo OD armování force. Velké = force NEZABÍJÍ trigger (freeze
 * nativní/hlubší); 0/malé = trigger umřel při force (náš zásah). */
static volatile uint32_t fp_at_arm = 0;
/* B766 — CH19 consumer-half follow (see setedmac block) */
static volatile uint32_t c19f_subs = 0;
/* B767 — 13068 develop-count reassert */
static volatile uint32_t c13_rewrites = 0;

/* ============================================================================
 * === B777 — APPLIED-STATE GATING (the B776 lesson, formalised) ==============
 * ============================================================================
 * B776 failed for one reason: c13 / m578 / CH18-retarget were gated on ARM
 * FLAGS (fullset_arm, c13_arm, hivw_arm...). The user armed inside LV, the
 * bounce never landed the set (BBOX: rec=1 g164=0x4fa = native rec1 pipeline),
 * yet every substitution fired anyway => a CHIMERA (native develop out 1274 +
 * decoder told to expect 1080 + MARV in X5 display mode) => freeze.
 *
 * Bilal's crop_rec never has this failure mode, and the reason is structural,
 * not incidental — he gates on LIVE PIPELINE STATE in four independent ways:
 *   (1) `crop_preset` (applied) is a SEPARATE variable from `CROP_PRESET_MENU`
 *       (armed); it is assigned only together with install_patches(), and every
 *       hook reads the applied one. An arm flag alone never releases a write.
 *   (2) `PathDriveMode` (RAM struct, the live argument of Canon's
 *       PATH_SelectPathDriveMode) is read instead of PROP_LV_DISPSIZE, because
 *       the property fires AFTER the mode switch completes — during a
 *       transition the property still reports the old mode.
 *   (3) a PHASE SEMAPHORE before the delicate write: he only programs the
 *       EDMAC#24 buffer size once `shamem_read(0xC0F35084) == 0xA1F` proves
 *       the channel finished its earlier setup ("the channel does other things
 *       before setting the final buffer size which we want to change").
 *   (4) read-verify before write (34 regs compared, all 34 rewritten only if
 *       any differs) — never a partial repair.
 *
 * Ported here as two tiers, because our set members commit at different times:
 *
 *   TIER A  v777_rec4_live()   — the phase semaphore. MEM(0x01E81A80) is the
 *       LIVE g_config record index, written by the record selector at the START
 *       of a reconfigure, before the develop/decoder/EDMAC geometry builders
 *       run. So it is available to substitutions that MUST land inside the
 *       reconfigure (decoder count, EDMAC channel geometry) while still being a
 *       real applied-state read, not an arm flag. Against the B776 evidence it
 *       is decisive: rec was 1, so every chimera write would have been blocked.
 *
 *   TIER B  v777_set_applied() — the settled detector, for the asynchronous
 *       5 Hz correctives and for per-frame writers that can afford to wait:
 *       rec4 live AND develop out V == 1080 AND the HIV window really carries
 *       our 1600. Plus v777_pdm_x1(): lv_dispsize and PathDriveMode->zoom must
 *       AGREE on X1 (they diverge exactly during a transition — Bilal's (2)).
 *       This is also the principled replacement for the B774 "grace counter"
 *       hack on m578: the MARV init window is never touched because the set is
 *       provably not applied yet at that point (B767 Err70 root cause).
 * [[feedback_deadend_incomplete_set_lens]] */
#define V777_GCFG        0x01E81A80u
#define V777_PDM_ZOOM    0x00056424u   /* PathDriveMode +0x10: hi16 = zoom (1/5/10) */
#define V777_WIN_TGT     0x0640u       /* 1600 = fullset HIV window / readwin target */
static inline int v777_rec4_live(void)
{
    return MEM(V777_GCFG) == 4;
}
/* Live zoom, straight out of PathDriveMode. This is the one Bilal reads instead of
 * PROP_LV_DISPSIZE ("properties are fired AFTER the new video mode is fully up and
 * running"), so it is already 5 while the property still says 1 — exactly what a
 * transition-time gate needs. */
static inline int v777_pdm_zoom(void)
{
    return (int)((MEM(V777_PDM_ZOOM) >> 16) & 0xFFFF);
}
static inline int v777_pdm_x1(void)
{
    return lv_dispsize == 1 && v777_pdm_zoom() == 1;
}
/* B777e — TIER A, corrected. rec4-live alone leaked during the X1->X5 switch: the
 * record index still read 4 for part of that reconfigure, so the decoder count got
 * substituted to the 1080 form while the pipeline was already heading into X5/rec5
 * (crash 2026-08-07: c13s=30/23 with blk13=0, shamem 13068 = 0437077f in ds=5,
 * rec=5, g164=0x300 -> ASSERT fInitialize==TRUE, PostPostman.c:243 = the Err70).
 * Adding the live zoom closes it without re-introducing the lv_dispsize lag that
 * made the B766 "commit comes before arming" illusion. */
static inline int v777_tier_a(void)
{
    return MEM(V777_GCFG) == 4 && v777_pdm_zoom() == 1;
}
/* === B780 — X5 display geometry as an ASSERTED TARGET, not a val-match ========
 * B779's dump got closer than anything before: the LESRSZ/VRAM path finally sits
 * on the alive entry (V739_SQF base=01e4dbd4, V739_ENT in=1152/768 out=1152/768
 * taps=5,8,5,8 den/num=45/32,45/32 — identical to the 08-05 alive dump), te2 is
 * mi(4,0)/v=1080, and the whole producer half matches. Two fields still differ:
 *      +0x144   ours 0x0438 (1080)   alive 0x0300 (768)
 *      +0x188   ours 0x04fa (1274)   alive 0x047a (1146)
 * +0x188 is the compositor output window, still carrying the X1 native 1274 while
 * every other stage is in X5 form — the exact flow-law shape that stalls the
 * develop->YUV stage. (Its semantics were flagged as "derive first, do not guess"
 * back in B103 precisely because 0x47a != out_V 768; we are not guessing now, we
 * have the measured alive value and the matching +0x184=0x01b0 partner.)
 *
 * Method change: B778 val-matched each field on the ONE source form we had seen
 * (0x04fa -> 0x300). g144 has since shown up as 0x0438 too, so the val-match
 * silently stopped firing — the third new form in three runs. These are geometry
 * words with a single correct value while the set is applied and no unknown
 * payload to preserve, so we assert the target whenever it differs (same argument
 * that made the mi1 hold correct). Val-match stays the rule for fields where an
 * unseen form could carry meaning; it is the wrong tool for a fixed target. */
static const struct { uint16_t off; uint32_t val; uint8_t hi16; } v780_gset[] = {
    { 0x40,  0x0480, 1 },   /* H 1152 */
    { 0x114, 0x0031, 1 },
    { 0x144, 0x0300, 0 },   /* V 768 */
    { 0x15c, 0x0480, 0 },   /* H 1152 */
    { 0x184, 0x01b0, 0 },   /* compositor window, alive pair with +0x188 */
    { 0x188, 0x047a, 0 },   /* 1146 — was still X1 native 1274 = the last stall */
    /* B785 — EEKO preview SIZE V. Found by the first diff ever taken against a
     * genuinely APPLIED frozen state (B784 auto-dump): two independent probes,
     * V_OV_VFB `size` and V_OV_230_A `v_last`, both read 0x01E81C94 and both show
     * alive 0x0300 (768) vs frozen 0x04fa (1274) — the same X5-vs-X1 V split we
     * have been closing everywhere else, in a field we had never written.
     * 0x01E81C94 - 0x01E81A80 = 0x214, so it is simply one more g_config display
     * field of exactly this family and belongs in this table rather than in its own
     * lever. It is the SOURCE dword (fn_05894 recomputes C0F11394 from it), not the
     * MMIO output — the writable B101 class, not the dead output-forcing class.
     * NOTE: the existing vfb_mode>=2 machinery also writes this address, but as part
     * of a bundle aimed at raising V_in to 1600 (te2 +0x08/+0x50/+0x54 + Mem1 EDMAC);
     * we want the opposite value and none of the bundle, so it stays at vfb_mode=1. */
    { 0x214, 0x0300, 0 },   /* EEKO preview SIZE V = 768 */
    /* B787 — VRAM-path context width. The B786 run closed the LESRSZ half: with the
     * mi hold on the engio path, V739_SQF finally sits on 01e4dbd4 and V739_ENT reads
     * in=1152/768 taps=5,8,5,8 den/num=45/32,45/32 — identical to alive. What stayed
     * behind is V739_VP00[1]: 0x780 (1920) where alive has 0x654 (1620), i.e. the
     * VRAM-path context is still describing an X1-wide canvas while every stage
     * feeding it is now 1152 wide. The struct lives at 0x01E81FA4 (= _DAT_01e17960,
     * the global the EEKO master dereferences), and 0x01E81FA4 + 4 - 0x01E81A80 =
     * 0x528, so once again it is the same g_config display family, not a new lever. */
    { 0x528, 0x0654, 0 },   /* VRAM-path context width 1620 */
};
static volatile uint32_t gx5_writes = 0;
static inline void v780_assert_disp_geom(void)
{
    for (unsigned i = 0; i < sizeof(v780_gset)/sizeof(v780_gset[0]); i++) {
        uint32_t cur = MEM(V777_GCFG + v780_gset[i].off);
        if (v780_gset[i].hi16) {
            if ((cur >> 16) != v780_gset[i].val) {
                MEM(V777_GCFG + v780_gset[i].off) =
                    (v780_gset[i].val << 16) | (cur & 0xFFFFu);
                gx5_writes++;
            }
        } else if ((cur & 0xFFFFu) != v780_gset[i].val) {
            MEM(V777_GCFG + v780_gset[i].off) =
                (cur & 0xFFFF0000u) | v780_gset[i].val;
            gx5_writes++;
        }
    }
}
/* === B797 (2026-08-15) — compositor pole na ALIVE (master level 9) =============
 * Offline diff náš B796 (obraz jen dole, šum nahoře, freeze) vs alive 08-05
 * (celý frame, živý 200s), V_OV_COMP/COMPW:
 *   +0x1c0 (g1c0): my 0x01  vs alive 0x13 (19)   <- největší diff, comp layer/segment
 *   +0x1c4 (g1c4): my 0x01  vs alive 0x33 (51)
 *   +0x194 (g194): my 0xef  vs alive 0xd8 (216)  <- comp window V
 *   +0x19c (g19c): my 0xa0  vs alive 0xbf (191)
 * Pole nikdy nezapisovaná; alive je měl přesně takto. Bilal třída (kopíruj
 * alive-měřenou hodnotu na source pole, ne tip). Gated level>=9 (level 8 zachován
 * pro návrat), applied X1, assert. Hypotéza: řídí V-rozsah compositoru (proč kreslí
 * jen dolní část) a/nebo per-frame opakování (freeze). */
static const struct { uint16_t off; uint32_t val; } v797_comp[] = {
    { 0x1c0, 0x13 }, { 0x1c4, 0x33 }, { 0x194, 0xd8 }, { 0x19c, 0xbf },
};
static volatile uint32_t v797_writes = 0;
static inline void v797_comp_assert(void)
{
    for (unsigned i = 0; i < sizeof(v797_comp)/sizeof(v797_comp[0]); i++) {
        uint32_t cur = MEM(V777_GCFG + v797_comp[i].off);
        if ((cur & 0xFFFFu) != v797_comp[i].val) {
            MEM(V777_GCFG + v797_comp[i].off) =
                (cur & 0xFFFF0000u) | v797_comp[i].val;
            v797_writes++;
        }
    }
}
/* === B798 (2026-08-15) — FREEZE recon: pending stage-job maska ================
 * FUN_00184068 spustí develop+completion JEN když piVar1[4]==0 (pending maska všech
 * stage-jobů). Freeze = maska nikdy 0 (YUV stage nevyčistí bit, APP=07). Čteme masku
 * za běhu → nenulový bit = zaseklá stage. Deref runtime ptr (robustní přes literál). */
/* B799 FIX: ROM literál runtime = Ghidra addr + 0xFF000000 (5D3 konvence). Byl bug
 * 0x00183b44 → garbage. Správně 0xFF183b44 (drží ptr na RAM context 0x00026408). */
static inline uint32_t v798_pend_ctx(void)  { return MEM(0xFF183b44); }
static inline uint32_t v798_pend_mask(void)
{
    uint32_t c = v798_pend_ctx();
    if (c < 0x1000u || c >= 0x20000000u) return 0xEEEEEEEEu;
    return MEM(c + 0x10);
}
static inline uint32_t v798_yuv_status(void)
{
    uint32_t c = MEM(0xFF5111a8);
    if (c < 0x1000u || c >= 0x20000000u) return 0xEEEEEEEEu;
    return MEM(c + 0x1c);
}
static inline int v777_set_applied(void)
{
    return v777_rec4_live()
        && (MEM(V777_GCFG + 0x164) & 0xFFFFu) == 0x0438u      /* develop out V = 1080 */
        && shamem_read(0xC0F08184) == (uint32_t)V777_WIN_TGT; /* window really raised */
}
static volatile uint32_t v777_blocked = 0;   /* substitutions refused by the gate */
/* Split out, because this one carries a real ORDERING RISK: if the decoder
 * geometry commits BEFORE the record selector publishes rec4 into g_config, the
 * TIER A gate would block it every time and the set could never complete. That
 * would be indistinguishable from "the writer disappeared" unless counted apart:
 * c13s=N/0 together with a large blk13 says exactly "gate too early at this
 * site", and the bounded corrective below is the escape hatch for that case. */
static volatile uint32_t v777_blk_c13 = 0;
static volatile uint32_t v777_c13_fix = 0;   /* bounded post-applied corrective */
/* B777 — in-camera ALIVE-REF diff + freeze detector (user request). */
static volatile uint32_t v777_frz = 0;       /* display-stall detections */
static volatile uint32_t v777_disp_pulse = 0;/* C0F3B014 writes = frames reaching the LCD */
static volatile uint32_t v777_delta_at_frz = 0;
static volatile uint32_t e24_dw_last    = 0;
static volatile uint32_t poke_native   = 0;   /* value at base+off before we poked */
static volatile uint32_t poke_saved     = 0;  /* 1 = native captured */
static volatile uint32_t poke_addr_last = 0;  /* base+off resolved */
static volatile uint32_t poke_live      = 0;  /* live read-back after poke */
static volatile uint32_t poke_count     = 0;  /* pokes done */

/* BUILD 78 — RSZP settled X1 snapshot (filled by v251_idle_task below, printed
 * as V_OV_RSZP; see the BUILD 77/78 RSZ block near the b4 hook for context). */
static volatile uint32_t rszp_seen   = 0;   /* settled X1 snapshots captured */
static volatile uint32_t rszp[8]     = {0}; /* g0,g1,wkE,wk9,11394,1A00C,en,cf */
static volatile uint32_t rszp_streak = 0;   /* consecutive 5Hz ticks in X1 */


/* ===== B960 — ČERNÁ SKŘÍŇKA (user 2026-08-22: „zaměř se na logování při crashnutí") =====
 * Čím dosud trpěly všechny dumpy: viděli jsme jen NÁSLEDEK. `BBOX` se píše v okamžiku dumpu,
 * tedy až po kolapsu; `HANG.LOG` je jeden řádek; `B4RING` má 4 sloty bez časů; historie
 * selektoru te2 nebyla vůbec. Přitom porucha, kterou honíme, NENÍ náhlý pád — je to STALL:
 * `TakeSemaphore(hAbortSem)` vyprší po 1000 ms, takže zajímavý je stav 1-2 s PŘED assertem.
 * Proto: nepřetržitý kruhový záznam + tři věci, které chyběly.
 *
 * 1) `bb_ring` — 64 vzorků celé geometrie, pořád dokola, dokud běží LV. Zamrzne v okamžiku
 *    assertu, takže v něm zůstane rozjezd poruchy, ne úklid po ní.
 * 2) Hook na DryOS assert (`DRYOS_ASSERT_HANDLER = 0x23DF4`) — zřetězený na ten, co tam má
 *    ML. V handleru se NIC nezapisuje na kartu (systém umírá): jen se zmrazí kruh, zkopíruje
 *    text assertu a vezme se poslední vzorek. Na kartu to vysype naše taska potom.
 * 3) `b4_ring` na 16 slotů S ČASY a s tím, co jsme do zprávy opravdu zapsali (dosud šlo jen
 *    poznat, ŽE se substituovalo, ne na co), a historie selektoru te2 (mi1/mi2 → entry →
 *    out dims) při každé změně.
 * Vysype se do `ML/LOGS/BLACKBOX.TXT` při assertu, při stallu i při každém dumpu. */
#define BB_N     64
#define BB_W     18
static volatile uint32_t bb_ring[BB_N][BB_W];
static volatile int      bb_head = 0, bb_count = 0, bb_frozen = 0;
static volatile int      bb_pending = 0, bb_hit = 0;
static char              bb_msg[128] = "", bb_file[96] = "";
static volatile int      bb_line = 0;
static int (*bb_old_assert)(char*,char*,int,int) = 0;

#define BB4_N 16
static volatile uint32_t bb4[BB4_N][6];   /* ms, in15c, in164, rec, flags, out15c|out164 */
static volatile int      bb4_head = 0, bb4_count = 0;

#define BBS_N 16
static volatile uint32_t bbs[BBS_N][5];   /* ms, mi1, mi2, entry, outH<<16|outV */
static volatile int      bbs_head = 0, bbs_count = 0;

/* B973 — KTERÉ POLE PAYLOADU KRMÍ KOMPOZITOROVÉ OKNO `g_config +0x188`?
 * Z běhů 08-22: `g184/188 = 0x1de/0x962` přesně kopíruje `g164` (payload inV), zatímco výstup
 * po quad zmenšení je 800. Okno se tedy veze na VSTUPNÍ výšku — a to je přesně ten „chybějící
 * partner", který pojmenovalo už B102. Než začnu cokoli přepisovat, chci VĚDĚT, odkud se to
 * plní: proto se v jedné zprávě jednorázově vyhledají VŠECHNY offsety, jejichž low16 nese
 * nativní inV. Pak se porovná s tím, co g_config ukáže, a píše se do zdroje, ne naslepo.
 * Čistě čtení, žádná změna chování. */
#define BBV_N 10
static volatile uint32_t bbv_off[BBV_N];
static volatile uint32_t bbv_val[BBV_N];
static volatile int      bbv_n = 0, bbv_done = 0;
static volatile uint32_t bbv_inv = 0;
/* B981 — KOREKČNÍ ZÁPIS KOMPOZITOROVÉHO OKNA `g_config +0x188`.
 * Recon B980 rozhodl: `CWIN fH=1 fV=1` ⇒ kompozitor `+0x184/+0x188` OPRAVDU čte (druhá větev,
 * počítaná z `+0x1bc..+0x1d0`, je mrtvá). `+0x188` přitom drží VÝŠKU ZDROJE (v x5 = 2402,
 * v X1 = 1274), zatímco EEKO vyrábí 800 ⇒ per-line nesoulad = to, co zbývá.
 * Zapisovatele toho pole se v EEKO blobu najít nepodařilo (jediný `STR` s offsetem 0x188 má
 * jinou bázi), takže místo hledání zdroje zkusíme totéž, co zabralo u `C0F08184`: pomalý
 * korekční přepis s přesnou hodnotovou shodou. `wr` počítá zápisy, `rv` kolikrát se to vrátilo:
 *   `wr` malé a `rv=0`  → drží, jsme doma
 *   `wr` roste stále    → EEKO/ICU to přepisuje zpět (pak hledat zdroj dál, ale budeme to VĚDĚT)
 * Píše se jen se ŽIVOU sadou v x5 a jen když tam stojí přesně 2402. */
static volatile uint32_t g188_wr = 0, g188_rv = 0;

/* ===== B986 — DRŽÍ SE X5 VŮBEC? MĚŘENO Z HARDWARU ===================================
 * User 2026-08-23: „po startu jen problikne, že je v 5x, na vteřinku, a pak to zmizí;
 * v 3.3K je pak trvale v 5x. Máme pak kompromitované testy." A měl pravdu — nikde jsme
 * to neměřili, `lv_dispsize` v BBOXu je jen stav v okamžiku dumpu, ne historie.
 * `B914TR` sice hrany zaznamenává, ale je to hustý řetězec, který se dá přehlédnout.
 *
 * Tohle proto měří DVĚ věci a obě z HARDWARU, ne z `lv_dispsize` (ten prokazatelně
 * driftuje — [[feedback_never_invent_user_actions]], B948 „samovolný drift mi1 při ds=1"):
 *   `C0F06804` = readout, jednoznačně rozliší  528011b = X1 3x3 · 56601eb = nativní x5
 *                                              962011b = NÁŠ 1x3
 *   `lv_dispsize` se loguje vedle jen pro srovnání (když se rozejdou, je to samo o sobě nález).
 * Výstup je jeden řádek s verdiktem: kolik ms jsme kde strávili, kolik bylo překlopení
 * a hlavně `held=` = NEJDELŠÍ souvislý úsek v našem 1x3 readoutu. Když je `held` malé
 * a `flips` velké, je test kompromitovaný a nemá smysl vykládat nic dalšího. */
static volatile uint32_t z_last = 0xFFFFFFFF, z_last_ms = 0;
static volatile uint32_t z_ms_x1 = 0, z_ms_x5n = 0, z_ms_1x3 = 0, z_ms_oth = 0;
static volatile uint32_t z_flips = 0, z_run = 0, z_run_max = 0;
static volatile uint32_t z_chg[10][3];      /* ms, 6804, ds<<8|pdm */
static volatile uint32_t z_n = 0;

/* B987 — TŘETÍ zdroj pravdy o zoomu: `PathDriveMode->zoom` (`v777_pdm_zoom()`).
 * Je to BILALOVO a je to pro 5D3 (`magiclantern_bilal` ř. 6120:
 * `PathDriveMode = 0x56414` pro 5D3 1.2.3), s jeho vlastním odůvodněním:
 *   „properties are fired AFTER the new video mode is fully up and running; to apply our
 *    presets we need to know the video mode DURING the switch — we'll peek into the
 *    PathDriveMode structure for that"
 *   „This sequence cannot be identified just by looking at C0F06804; some ADTG registers
 *    that we need to override are configured before that."
 * ⇒ `lv_dispsize` je OPOŽDĚNÝ ukazatel, `C0F06804` taky (mění se až se cesta přestaví),
 *    kdežto `pdm` je PŘEDSTIHOVÝ. Když se rozejdou, je to samo o sobě nález. */
static void z_sample(uint32_t r6804, int ds, int pdm)
{
    uint32_t now = (uint32_t)get_ms_clock();
    if (z_last == 0xFFFFFFFF) { z_last = r6804; z_last_ms = now; z_run = 0; }
    uint32_t dt = (now >= z_last_ms) ? (now - z_last_ms) : 0;
    if (dt > 2000) dt = 0;                  /* mezera = LV neběželo, nezapočítávat */
    if      (z_last == 0x0528011bu) z_ms_x1  += dt;
    else if (z_last == 0x056601ebu) z_ms_x5n += dt;
    else if (z_last == 0x0962011bu) z_ms_1x3 += dt;
    else                            z_ms_oth += dt;
    if (z_last == 0x0962011bu) { z_run += dt; if (z_run > z_run_max) z_run_max = z_run; }
    else z_run = 0;
    if (r6804 != z_last) {
        z_flips++;
        uint32_t k = z_n % 10;
        z_chg[k][0] = now; z_chg[k][1] = r6804;
        z_chg[k][2] = ((uint32_t)ds << 8) | ((uint32_t)pdm & 0xFF);
        z_n++;
    }
    z_last = r6804; z_last_ms = now;
}

static void bb_snap(void)
{
    if (bb_frozen) return;
    int i = bb_head;
    bb_ring[i][0]  = (uint32_t)get_ms_clock();
    bb_ring[i][1]  = shamem_read(0xC0F06804);
    z_sample(bb_ring[i][1], lv_dispsize, v777_pdm_zoom());   /* B986/B987 */
    bb_ring[i][2]  = shamem_read(0xC0F08184);
    bb_ring[i][3]  = shamem_read(0xC0F11394);
    bb_ring[i][4]  = shamem_read(0xC0F1A00C);
    bb_ring[i][5]  = shamem_read(0xC0F11AC8);
    bb_ring[i][6]  = shamem_read(0xC0F11ACC);
    bb_ring[i][7]  = shamem_read(0xC0F3B054);
    bb_ring[i][8]  = MEM(B951_GCFG + 0x15c);
    bb_ring[i][9]  = MEM(B951_GCFG + 0x164);
    bb_ring[i][10] = (MEM(B951_GCFG + 0x184) << 16) | (MEM(B951_GCFG + 0x188) & 0xFFFF);
    bb_ring[i][11] = ((MEM(0x01E81C70 + 0x30) & 0xFFFF) << 16) | (MEM(0x01E81C70 + 0x38) & 0xFFFF);
    bb_ring[i][12] = (MEM(B951_GCFG + 0x00) << 16) | ((MEM(B951_GCFG + 0x04) & 0xFF) << 8)
                   | (MEM(B951_GCFG + 0x1c) & 0xFF);                       /* idx | g1 | g7 */
    bb_ring[i][13] = (MEM(0x01E8053C + 0x10) << 16) | (MEM(0x01E8053C + 0x14) & 0xFFFF); /* mi1|mi2 */
    bb_ring[i][14] = (MEM(0x01E8053C + 0x28) << 16) | (MEM(0x01E8053C + 0x2c) & 0xFFFF); /* req|app */
    bb_ring[i][15] = ((uint32_t)(lv_dispsize & 0xFF) << 24)
                   | ((uint32_t)(WEAK_READ(x5_1x3_arm) & 0xF) << 20)
                   | ((uint32_t)(WEAK_READ(hivw_arm)   & 0xF) << 16)
                   | ((uint32_t)(WEAK_READ(e24_arm)    & 0xF) << 12)
                   | ((uint32_t)(WEAK_READ(b956_pay)   & 0xF) <<  8)
                   | ((uint32_t)(WEAK_READ(b957_done)  & 0xF) <<  4)
                   |  (uint32_t)(lv ? 1 : 0);
    bb_ring[i][16] = shamem_read(0xC0F11AD8);
    bb_ring[i][17] = ((uint32_t)vram_lv.width << 16) | ((uint32_t)vram_lv.height & 0xFFFF);
    bb_head = (i + 1) % BB_N;
    if (bb_count < BB_N) bb_count++;
}

static int bb_assert_handler(char* msg, char* file, int line, int arg4)
{
    if (!bb_hit) {
        bb_hit = 1;
        bb_snap();                 /* poslední vzorek JEŠTĚ před zmrazením */
        bb_frozen = 1;
        int k;
        for (k = 0; k < (int)sizeof(bb_msg)  - 1 && msg  && msg[k];  k++) bb_msg[k]  = msg[k];
        bb_msg[k] = 0;
        for (k = 0; k < (int)sizeof(bb_file) - 1 && file && file[k]; k++) bb_file[k] = file[k];
        bb_file[k] = 0;
        bb_line = line;
        bb_pending = 1;
    }
    return bb_old_assert ? bb_old_assert(msg, file, line, arg4) : 0;
}

static void bb_write(const char* why)
{
    static char ln[300];
    FILE* f = FIO_CreateFile("ML/LOGS/BLACKBOX.TXT");
    if (!f) return;
    int n = snprintf(ln, sizeof(ln), "BLACKBOX (%s) | assert: %s @ %s:%d\n",
                     why, bb_msg[0] ? bb_msg : "-", bb_file[0] ? bb_file : "-", (int)bb_line);
    FIO_WriteFile(f, ln, n);
    n = snprintf(ln, sizeof(ln),
        "sloupce: t 6804 08184 11394 1a00c 11ac8 11acc 3b054 g15c g164 g184188 pcOUT idx|g1|g7 mi1|mi2 req|app ds/army 11ad8 lvbuf\n");
    FIO_WriteFile(f, ln, n);
    int start = (bb_head - bb_count + BB_N) % BB_N;
    for (int k = 0; k < bb_count; k++) {
        int i = (start + k) % BB_N;
        n = snprintf(ln, sizeof(ln),
            "R%02d t=%d %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x\n", k,
            (int)bb_ring[i][0],  (unsigned)bb_ring[i][1],  (unsigned)bb_ring[i][2],
            (unsigned)bb_ring[i][3],  (unsigned)bb_ring[i][4],  (unsigned)bb_ring[i][5],
            (unsigned)bb_ring[i][6],  (unsigned)bb_ring[i][7],  (unsigned)bb_ring[i][8],
            (unsigned)bb_ring[i][9],  (unsigned)bb_ring[i][10], (unsigned)bb_ring[i][11],
            (unsigned)bb_ring[i][12], (unsigned)bb_ring[i][13], (unsigned)bb_ring[i][14],
            (unsigned)bb_ring[i][15], (unsigned)bb_ring[i][16], (unsigned)bb_ring[i][17]);
        FIO_WriteFile(f, ln, n);
    }
    n = snprintf(ln, sizeof(ln), "--- zpravy do EEKO (b4_hook): t in15c/in164 rec flagy -> zapsano\n");
    FIO_WriteFile(f, ln, n);
    int s4 = (bb4_head - bb4_count + BB4_N) % BB4_N;
    for (int k = 0; k < bb4_count; k++) {
        int i = (s4 + k) % BB4_N;
        n = snprintf(ln, sizeof(ln), "M%02d t=%d in=%x/%x rec=%d fl=%x -> %x/%x\n", k,
            (int)bb4[i][0], (unsigned)bb4[i][1], (unsigned)bb4[i][2], (int)bb4[i][3],
            (unsigned)bb4[i][4], (unsigned)(bb4[i][5] >> 16), (unsigned)(bb4[i][5] & 0xFFFF));
        FIO_WriteFile(f, ln, n);
    }
    n = snprintf(ln, sizeof(ln), "--- B973: pole payloadu nesouci inV=%x (kdo krmi g_config +0x188?)\n",
                 (unsigned)bbv_inv);
    FIO_WriteFile(f, ln, n);
    for (int k = 0; k < bbv_n; k++) {
        n = snprintf(ln, sizeof(ln), "V%02d +0x%03x = %x\n", k,
                     (unsigned)bbv_off[k], (unsigned)bbv_val[k]);
        FIO_WriteFile(f, ln, n);
    }
    n = snprintf(ln, sizeof(ln), "--- zmeny selektoru te2: t mi1/mi2 entry out\n");
    FIO_WriteFile(f, ln, n);
    int ss = (bbs_head - bbs_count + BBS_N) % BBS_N;
    for (int k = 0; k < bbs_count; k++) {
        int i = (ss + k) % BBS_N;
        n = snprintf(ln, sizeof(ln), "S%02d t=%d mi=%d/%d entry=%x out=%d/%d\n", k,
            (int)bbs[i][0], (int)bbs[i][1], (int)bbs[i][2], (unsigned)bbs[i][3],
            (int)(bbs[i][4] >> 16), (int)(bbs[i][4] & 0xFFFF));
        FIO_WriteFile(f, ln, n);
    }
    FIO_CloseFile(f);
}

static void v251_idle_task(void *unused)
{
    extern int lv;

    while (1) {
        msleep(200);  /* 5 Hz — passive, no need for 10Hz */
        v251_ticks++;
        /* === B832 — GLOBAL HANG/SLOWDOWN WATCHDOG (user request) ===================
         * Detects (a) frame-trigger FREEZE (fp_hits stalled >3s while lv) and (b) this
         * task STARVING (loop period >> 200ms = something hogging CPU = the progressive
         * "starts stuttering" slowdown), and reports WHICH feature is armed (the culprit)
         * via NotifyBox popup + ML/LOGS/HANG.LOG. Rate-limited to 1 report / 5s. */
        {
            /* B932 — REFERENČNÍ SNÍMEK V ZÁKLADNÍM 3x3 (user 2026-08-20: „ideálně kdyby šlo
             * předtím, než se nastaví anamorphic, tak jede LV/senzor v základním 3x3 módu — tím
             * by sis udělal obrázek, jak to vypadá bez rozházení a bez armu").
             * Okno existuje: po startu LV běží pár sekund nativní 1080p readout (`6804=0528011B`),
             * teprve pak preset přepne na `0962011B`. Jeden dump 'B' za LV session. */
            {
                /* B933 — ⚠️ oprava B932: dump 'B' se pouštěl HNED, jak LV nahodilo nativní
                 * readout, tedy uprostřed inicializace LV — a zápis několika MB v tu chvíli
                 * zmrazil LiveView ještě před armem (user 2026-08-20). Teď se čeká, až LV
                 * chvíli poběží A buffer prokáže živost; nativní okno trvá ~4 s
                 * (trace: `528011b@0` … `962011b@4104`), takže ~2,5 s se do něj vejde. */
                static int base_done = 0;
                static uint32_t lv_since = 0;
                if (!lv) { base_done = 0; lv_since = 0; }
                else if (!lv_since) lv_since = (uint32_t)get_ms_clock();
                /* B935 — podmínka na `6804 == 0x0528011B` byla moc úzká: v běhu s položkou 12
                 * se dump 'B' vůbec neudělal (v logu jen ruční `_R`). Nativní okno je krátké a
                 * navíc se preset může přepnout dřív. Stačí: LV chvíli běží, buffer se hýbe,
                 * nic není armované. Který readout to byl, je stejně v hlavičce dumpu (`06804=`). */
                /* B936 — dvoustupňová spoušť. B935 sice dump 'B' konečně udělal, ale až po
                 * přepnutí na 1x3 (`06804=0962011b` v hlavičce), takže to NENÍ ten základní 3x3
                 * snímek, o který user žádal. Dump je teď lehký (~0,7 MB, jen preview buffer),
                 * takže se do krátkého nativního okna vejde:
                 *   1) přednostně hned, jak LV chvíli běží a readout je JEŠTĚ nativní 0x0528011B,
                 *   2) když se to nestihne, po 1,5 s vezmi cokoli (mód je stejně v hlavičce).
                 * (User: „když ho udělám ručně, tak se z probliknutí před rekonfigurací na 1x3
                 *  stane delší zobrazení" — tzn. dump ten stav sám podrží, takže stačí trefit se
                 *  do něj dřív.) */
                /* B937 — DVĚ reference v X1, ať je co s čím srovnávat (user 2026-08-20:
                 * „tenhle obrázek je 1x3 a chybí spodek, takže nefunguje — pojďme tohle vyřešit,
                 * ať máš s čím zrovnávat"). Skutečný defekt je tedy v X1: 1x3 náhled **ořezává
                 * spodek** (RAW_V 2402 vs ~1274 řádků, které preview unese ≈ horních 53 %).
                 *   'B' = nativní 3x3 1080p (`6804 = 0x0528011B`) — jak to má vypadat
                 *   'N' = 1x3 v X1 (`6804 = 0x0962011B`), ale až ~1 s PO přepnutí, aby v bufferu
                 *         opravdu ležel snímek z 1x3, ne poslední 3x3 (to byla moje chyba dnes)
                 * Oba jsou lehké (jen preview buffer) a jen jednou za LV session. */
                static int base1x3_done = 0;
                static uint32_t sw1x3_since = 0;
                uint32_t _lvms  = lv_since ? ((uint32_t)get_ms_clock() - lv_since) : 0;
                uint32_t _r6804 = shamem_read(0xC0F06804);
                if (!lv) { base1x3_done = 0; sw1x3_since = 0; }
                if (lv && _r6804 == 0x0962011Bu && !sw1x3_since)
                    sw1x3_since = (uint32_t)get_ms_clock();
                if (!base_done && lv && lv_since && lv_dispsize == 1
                    && lvchk_changes > 3 && WEAK_READ(anamorf_active) <= 0
                    && _lvms > 600 && _r6804 == 0x0528011Bu) {
                    base_done = 1;
                    pt_tq_push('B', 0);          /* B = nativní 3x3 1080p */
                }
                if (!base1x3_done && lv && lv_dispsize == 1 && sw1x3_since
                    && ((uint32_t)get_ms_clock() - sw1x3_since) > 1000
                    && lvchk_changes > 3 && WEAK_READ(anamorf_active) <= 0
                    && _r6804 == 0x0962011Bu) {
                    base1x3_done = 1;
                    pt_tq_push('N', 0);          /* N = 1x3 v X1, s odstupem od přepnutí */
                }
                /* B951 — ⚠️ OPRAVA po analýze videa (IMG_5522.MOV, 2026-08-21): záblesk NENÍ
                 * po přepnutí na 1x3. Na videu je vidět, že přijde UŽ VE 3x3, přesně když se
                 * bere dump 'B' — overlay v tom snímku hlásí `Dump #1(B)` a `06804=0528011b`:
                 *   t=10,40 s plný obraz 3x3, bez pruhu
                 *   t=10,70 s bílý pruh dole, obraz zkrácený   ← tady to je
                 *   t=11,00 s drží
                 *   t=11,60 s pruh pryč · t=12,60 s roztažený 1x3
                 * Původní spoušť (`sw1x3_since`, tj. `6804 == 0x0962011B`) by ten okamžik
                 * MINULA. Vzorkuje se proto celý rozjezd LV: od `lv_since`, ~každých 150 ms,
                 * a dump 'T' se bere krátce PO dumpu 'B' (tam ten stav na videu je). */
                if (lv_since) {
                    uint32_t _el = (uint32_t)get_ms_clock() - lv_since;
                    static uint32_t last_s = 0;
                    if (_el < 20000 && b951_n < B951_N
                        && (!last_s || ((uint32_t)get_ms_clock() - last_s) >= 100)) {
                        last_s = (uint32_t)get_ms_clock();
                        int k = b951_n++;
                        b951_ms[k]   = _el;
                        b951_w[k][0] = shamem_read(0xC0F06804);
                        b951_w[k][1] = shamem_read(0xC0F08184);
                        b951_w[k][2] = shamem_read(0xC0F11394);
                        b951_w[k][3] = shamem_read(0xC0F1A00C);
                        b951_w[k][4] = MEM(B951_GCFG + 0x144);
                        b951_w[k][5] = MEM(B951_GCFG + 0x15c);
                        b951_w[k][6] = MEM(B951_GCFG + 0x164);
                        b951_w[k][7] = MEM(B951_GCFG + 0x184);
                        b951_w[k][8] = MEM(B951_GCFG + 0x188);
                        b951_w[k][9] = MEM(B951_GCFG + 0x1b0);
                        /* B951b — user 2026-08-21: „je ten obraz v poměru jako nativní 3x3,
                         * nebo už v roztaženém 1x3?" Z fotky LCD to nerozhodnu (tři metriky
                         * skončily nerozhodně). Rozhodne to geometrie displejového obdélníku:
                         * [10] = rozměry LV bufferu (šířka<<16|výška), [11] = okno kompozitoru
                         * C0F3B054. Když se v tom okamžiku liší od ustáleného stavu, byla to
                         * změna geometrie; když ne, je to hladovění producenta. */
                        b951_w[k][10] = ((uint32_t)vram_lv.width << 16) | ((uint32_t)vram_lv.height & 0xFFFF);
                        b951_w[k][11] = shamem_read(0xC0F3B054);
                        /* B954 — DISPLAY-SCALER half of the same instant. The B952 series only
                         * carried the geometry (SIZE/1A00C/windows); what it could not answer is
                         * whether the small-window moment has the LESRSZ scaler ENGAGED (i.e. the
                         * shrink really runs, C0F11AC8 = 0/1 with a real ratio in C0F11ACC) or is
                         * just a smaller crop with the scaler in bypass (0x80000000).
                         * That distinction IS the question: an engaged shrink over a full-height
                         * source = the downscale-to-fit we want to hold; bypass = the window moved
                         * and the FOV stone closes. Semantics proven in
                         * [[project_display_v_resizer_two_producers_2026_08_21]]: AC8 0=DOWN 1=UP
                         * 0x80000000=1:1, ACC = min<<16|max, AD8 = out_V-1. */
                        b951_w[k][12] = shamem_read(0xC0F11AC8);
                        b951_w[k][13] = shamem_read(0xC0F11ACC);
                        b951_w[k][14] = shamem_read(0xC0F11AD8);
                        /* PreviewCtrl out dims (fn15178 writes [0xc]/[0xe] = +0x30/+0x38) */
                        b951_w[k][15] = ((MEM(0x01E81C70 + 0x30) & 0xFFFF) << 16)
                                      |  (MEM(0x01E81C70 + 0x38) & 0xFFFF);
                        b951_w[k][16] = MEM(B951_GCFG + 0x00);   /* record idx (te2 quad select) */
                        b951_w[k][17] = ((MEM(B951_GCFG + 0x04) & 0xFFFF) << 16)
                                      |  (MEM(B951_GCFG + 0x1c) & 0xFFFF);   /* g1 | g7 */
                    }
                    /* dump 'T' ~400 ms po dumpu 'B' = přesně ten stav z videa (bílý pruh
                     * dole, pořád 3x3). `base_done` se nastaví v tiku, kdy se 'B' zařadí. */
                    if (!b951_tdone && lv && base_done && b951_bms
                        && ((uint32_t)get_ms_clock() - b951_bms) > 400) {
                        b951_tdone = 1;
                        pt_tq_push('T', 0);
                    }
                    if (base_done && !b951_bms) b951_bms = (uint32_t)get_ms_clock();
                    /* B953 — detekce přechodového stavu podle HODNOTY (ne podle času):
                     * 1x3 readout UŽ jede, ale SIZE ještě drží menší geometrii. */
                    /* B955 — spoušť filmu. Z řady 2026-08-22: přechod začíná tím, že se
                     * `6804` přehodí na x5 okno (`0x056601EB`, t=8485) NEBO se `11394` hne
                     * z ustálené 1x3 hodnoty (t=8687); vlastní přeskok na 1x3 readout přijde
                     * až o dva tiky později (t=8890). `_lvms > 3000` odfiltruje totéž `0x0566`
                     * na samém startu LV (t=207). Film pak jede sám, mimo tikovou kadenci —
                     * ta je ~200 ms a do 400ms okna by se vešly sotva dva snímky.
                     * Běží v `v251_idle_task` (vlastní taska, prio 0x1e), takže `msleep` tu
                     * nikoho neblokuje; na kartu se nic nezapisuje (observer effect, B951). */
                    if (b953_have < 2 && lv && _lvms > 3000
                        && (shamem_read(0xC0F06804) == 0x056601EBu
                            || shamem_read(0xC0F11394) != 0x04f9076fu)) {
                        b953_have = 2;                    /* jednou za LV session */
                        b953_first_ms = _el;
                        for (int f = 0; f < B955_N; f++) {
                            uint32_t src = (uint32_t)vram_lv.vram;
                            b955_r[f][0] = (uint32_t)get_ms_clock();
                            b955_r[f][1] = shamem_read(0xC0F06804);
                            b955_r[f][2] = shamem_read(0xC0F11394);
                            b955_r[f][3] = shamem_read(0xC0F1A00C);
                            b955_r[f][4] = shamem_read(0xC0F11AC8);
                            b955_r[f][5] = shamem_read(0xC0F11ACC);
                            b955_r[f][6] = shamem_read(0xC0F3B054);
                            b955_r[f][7] = (MEM(B951_GCFG + 0x184) << 16) | (MEM(B951_GCFG + 0x188) & 0xFFFF);
                            b955_r[f][8] = MEM(B951_GCFG + 0x00);
                            b955_r[f][9] = (MEM(B951_GCFG + 0x15c) << 16) | (MEM(B951_GCFG + 0x164) & 0xFFFF);
                            if (src) {
                                /* 720x480 UYVY -> 180x120 luma (každý 4. pixel, luma na +1) */
                                for (int y = 0; y < B953_H; y++) {
                                    uint32_t row = src + (uint32_t)(y * 4) * 720u * 2u;
                                    for (int x = 0; x < B953_W; x++)
                                        b953_buf[f][y * B953_W + x] =
                                            *(volatile uint8_t*)(row + (uint32_t)(x * 4) * 2u + 1u);
                                }
                            }
                            b955_n = f + 1;
                            msleep(55);
                        }
                        b953_cnt   = B955_N;
                        b953_ms    = (uint32_t)get_ms_clock();
                        b953_11394 = b955_r[B955_N-1][2];
                        b953_1a00c = b955_r[B955_N-1][3];
                        b953_11ac8 = b955_r[B955_N-1][4];
                        b953_11acc = b955_r[B955_N-1][5];
                        b953_3b054 = b955_r[B955_N-1][6];
                        b953_have  = 1;                   /* 1 = je co zapsat */
                    }
                }
                /* B960 — nepřetržitý záznam + historie selektoru te2 (viz block comment
                 * u `bb_ring`). Běží pořád, co je LV, a zamrzne až assertem. */
                if (lv) {
                    bb_snap();
                    uint32_t _e = v777_te2_entry();
                    uint32_t _o = ((MEM(_e + 0x00) & 0xFFFF) << 16) | (MEM(_e + 0x08) & 0xFFFF);
                    int _p = (bbs_head - 1 + BBS_N) % BBS_N;
                    if (!bbs_count || bbs[_p][3] != _e || bbs[_p][4] != _o) {
                        int j = bbs_head;
                        bbs[j][0] = (uint32_t)get_ms_clock();
                        bbs[j][1] = MEM(0x01E8053C + 0x10);
                        bbs[j][2] = MEM(0x01E8053C + 0x14);
                        bbs[j][3] = _e;
                        bbs[j][4] = _o;
                        bbs_head = (j + 1) % BBS_N;
                        if (bbs_count < BBS_N) bbs_count++;
                    }
                }
                /* vysypat: hned po assertu, a taky když LV spadne se zapnutou sadou —
                 * abychom měli rozjezd i v případě, kdy assert nepřijde a jen to zamrzne */
                if (bb_pending == 1) { bb_write("assert"); bb_pending = 2; }
                else if (!lv && bb_count && (bb_pending == 0 || bb_pending == 4)
                         && WEAK_READ(b950_mode)) {
                    bb_write("lv-down"); bb_pending = 3;
                }
                else if (lv && bb_pending == 3) bb_pending = 0;   /* nové LV = nový záznam */
                if (!lv) { b951_n = 0; b951_tdone = 0; b951_bms = 0;
                           /* B954 — nový běh LV = nový záchyt (jinak by druhý pokus v téže
                            * session tiše přeskočil, protože b953_have zůstalo na 2). */
                           b953_have = 0; b953_cnt = 0; b955_n = 0; }
            }
            /* B932 — LIVENESS LV BUFFERU. Dnes jsem vyložil ZMRZLÝ X1 snímek jako průlom; buffer
             * sám o sobě nic neříká, dokud se nemění. Levný kontrolní součet (256 vzorků po 1 kB)
             * každý průchod; do BBOX jde počet změn + stáří poslední změny. */
            {
                uint32_t a = (uint32_t)vram_lv.vram;
                if (a) {
                    uint32_t sum = 0;
                    for (int i = 0; i < 256; i++) sum = (sum << 1) ^ MEM(a + (uint32_t)i * 1024u);
                    if (sum != lvchk_prev) {
                        lvchk_prev = sum;
                        lvchk_changes++;
                        lvchk_last_ms = (uint32_t)get_ms_clock();
                    }
                }
            }
            static uint32_t wd_last_fp = 0, wd_last_fp_ms = 0, wd_last_iter_ms = 0, wd_last_rep_ms = 0;
            static int wd_frz_rep = 0;
            uint32_t wnow = (uint32_t)get_ms_clock();
            uint32_t iter_gap = wd_last_iter_ms ? (wnow - wd_last_iter_ms) : 0;
            wd_last_iter_ms = wnow;
            if (fp_hits != wd_last_fp) { wd_last_fp = fp_hits; wd_last_fp_ms = wnow; wd_frz_rep = 0; }
            int frozen = (lv && wd_last_fp_ms && (wnow - wd_last_fp_ms) > 3000);
            int slow   = (iter_gap > 900);
            if (((frozen && !wd_frz_rep) || slow) && (wnow - wd_last_rep_ms) > 5000) {
                wd_last_rep_ms = wnow;
                if (frozen) wd_frz_rep = 1;
                static char wmsg[256];
                int wl = snprintf(wmsg, sizeof(wmsg),
                    /* B901 — mi2 + selected-entry outV in HANG.LOG: mi2=4 in x5 selects
                     * the all-zero hole (5,4)=0x01E4DF74 (selOutV=0). That state appears in
                     * every failed x5 build (849/870/874/877/880/898/900) and in no operable
                     * one - so the hang line must say which entry was live when it died. */
                    "%s ds=%d mi=%d/%d selOutV=%d | armed x5=%d d2f=%d hiv=%d bin=%d e24=%d sel=%d rw=%d c13=%d fov=%d fs=%d gap=%dms"
                    " | b4x5=%d/%d aa=%d afp=%d 11acc=%x comp=%x 11394=%x g15c=%x g164=%x"
                    /* B912 — the in-flight discriminators. The B911 ds5 BBOX is a POST-MORTEM
                     * (lv=0): its X5R/X5FW show the 1080p state Canon fell back to, not what ran.
                     * HANG.LOG is the only live record, so it must carry what decides the run:
                     * 6804 (is the verbatim readout actually live?), the machine phase, the
                     * transition semaphore, and whether te2 is ours. */
                    " | 6804=%x ph=%d req=%02x/%02x te2=%s pw=%d",
                    frozen ? "HANG(fp-stall)" : "SLOW(task-starve)",
                    (int)lv_dispsize, (int)MEM(0x01E8053C + 0x10),
                    (int)MEM(0x01E8053C + 0x14), (int)MEM(v777_te2_entry() + 0x08),
                    (int)WEAK_READ(x5_1x3_arm), (int)WEAK_READ(d2f_src), (int)WEAK_READ(hivw_arm),
                    (int)WEAK_READ(bin_set_arm), (int)WEAK_READ(e24_arm), (int)WEAK_READ(sel_arm),
                    (int)WEAK_READ(rw_arm), (int)WEAK_READ(c13_arm), (int)WEAK_READ(bilal_fov_arm),
                    (int)WEAK_READ(fullset_arm), (int)iter_gap,
                    (int)b4x5_fires, (int)b4x5_subs,
                    (int)WEAK_READ(anamorf_active), (int)WEAK_READ(afull_arm),
                    (unsigned)shamem_read(0xC0F11ACC),
                    (unsigned)(shamem_read(0xC0F3B054) >> 16),
                    (unsigned)shamem_read(0xC0F11394),
                    (unsigned)MEM(0x01E81A80 + 0x15c),
                    (unsigned)MEM(0x01E81A80 + 0x164),
                    (unsigned)shamem_read(0xC0F06804),
                    (int)WEAK_READ(anamorf_phase), (unsigned)MEM(0x01E8053C + 0x28),
                    (unsigned)MEM(0x01E8053C + 0x2c),
                    (MEM(0x01E4DBD4 + 0xd0) == 3) ? "ours" : "nat",
                    (int)WEAK_READ(b907_pw));
                NotifyBox(4000, "%s", wmsg);
                /* B960 — stall je pro nás stejně cenný okamžik jako assert (porucha, kterou
                 * honíme, JE stall: TakeSemaphore vyprší po 1000 ms). Vysypat černou skříňku
                 * hned tady = máme rozjezd i v běhu, kde assert vůbec nepřijde. Kruh se
                 * NEZMRAZÍ, aby další stall zapsal aktuálnější stav; mrazí jen assert. */
                if (bb_count && bb_pending != 1) { bb_write("stall"); bb_pending = 4; }
                FILE* hf = FIO_CreateFileOrAppend("ML/LOGS/HANG.LOG");
                if (hf) { FIO_WriteFile(hf, wmsg, wl); FIO_WriteFile(hf, "\n", 1); FIO_CloseFile(hf); }
            }
        }
        /* BUILD 86 — generic per-frame poker (runs before the sampling gates). */
        {
            int parm = WEAK_READ(poke_arm);
            uint32_t base = (WEAK_READ(poke_base) == 1) ? 0x01E81A80u : 0x000567c8u;
            uint32_t off  = (uint32_t)WEAK_READ(poke_off) & 0x1FF;
            uint32_t addr = base + off;
            poke_addr_last = addr;
            if (parm == 1 && lv && WEAK_READ(crop_preset_index) == 1 && lv_dispsize == 1) {
                if (!poke_saved) { poke_native = MEM(addr); poke_saved = 1; }
                MEM(addr) = (uint32_t)WEAK_READ(poke_val);
                poke_live = MEM(addr);
                poke_count++;
            } else if (poke_saved) {           /* disarm -> restore native once */
                MEM(addr) = poke_native;
                poke_live = MEM(addr);
                poke_saved = 0;
            }
        }
        /* B747/B748 — readwin dest restore on disarm. B748 FIX: the B747 range check
         * [0x200,0x900) also matched NATIVE values (X1 1280=0x500, X5 heights) => in
         * X5 with dda<2 this force-fed X1's 0x0500 into the X5 g_config at 5 Hz =
         * immediate X5 freeze + dead zoom. Restore now matches EXACTLY the one value
         * the CH19 pass writes (0x491=1169) and only in the 1x3 preset. */
        if (WEAK_READ(dev_dec_arm) < 2 && WEAK_READ(crop_preset_index) == 1) {
            uint32_t g44r = MEM(0x01E81A80 + 0x44);
            if ((g44r >> 16) == 0x0491u) {
                MEM(0x01E81A80 + 0x44) = (0x0500u << 16) | (g44r & 0xFFFFu);
                dd_g44_restores++;
            }
            /* B749 — restore the rest of the V-set (exact-match our 0x0491 only) */
            uint32_t gr;
            gr = MEM(0x01E81A80 + 0x114);
            if ((gr >> 16) == 0x0491u) {
                MEM(0x01E81A80 + 0x114) = (0x0500u << 16) | (gr & 0xFFFFu);
                dd_gset_restores++;
            }
            gr = MEM(0x01E81A80 + 0x144);
            if ((gr & 0xFFFFu) == 0x0491u) {
                MEM(0x01E81A80 + 0x144) = (gr & 0xFFFF0000u) | 0x04FAu;
                dd_gset_restores++;
            }
            gr = MEM(0x01E81A80 + 0x164);
            if ((gr & 0xFFFFu) == 0x0491u) {
                MEM(0x01E81A80 + 0x164) = (gr & 0xFFFF0000u) | 0x04FAu;
                dd_gset_restores++;
            }
            gr = MEM(0x01E81A80 + 0x188);
            if ((gr & 0xFFFFu) == 0x0491u) {
                MEM(0x01E81A80 + 0x188) = (gr & 0xFFFF0000u) | 0x04FAu;
                dd_gset_restores++;
            }
        }
        /* === B751 — V2 rec4 set: DEST read-win raise (5 Hz) ===
         * Why this is flow-coherent BY DIRECTION (unlike every dev-dec attempt):
         * capture natively emits 2339 rows (CH19 yb), develop just reads MORE of
         * them, and the rec4 SCALER absorbs the raise into its native out (B80:
         * real V-scale 1274->1080 ran alive) => no count changes downstream.
         * Prereqs handled elsewhere: correction stream must cover the raise =>
         * E24=1 (photo darkframe) + hivw (C0F08184/26810 -> same target).
         * B81's payload-only raise was "ignored" — B748 proved the dest half is
         * what EEKO recompute actually reads (g44 dest held and acted). Gates:
         * rec4 MUST be active (sel_arm=1; raise on rec1 bypass = B78 overflow).
         * Value-matched both ways (native 0x0500 <-> our exact targets). */
        {
            int rwa2 = WEAK_READ(rw_arm);
            uint32_t rwt = 0;
            if      (rwa2 == 1) rwt = 1600;
            else if (rwa2 == 2) rwt = 1800;
            else if (rwa2 == 3) rwt = 2100;
            else if (rwa2 == 4) rwt = 2339;
            if (WEAK_READ(crop_preset_index) == 1) {
                uint32_t g44v = MEM(0x01E81A80 + 0x44);
                uint32_t g44h = g44v >> 16;
                /* MEM(0x01E81A80+0x00) == 4 = the LIVE g_config really carries the
                 * rec4 record (sel_arm armed is not enough — the switch lands only
                 * at the next reconfigure; raising read-win on the rec1 BYPASS
                 * would be the B78 overflow). */
                /* B754 — COHERENCE INTERLOCK: apply the read-win raise ONLY when the
                 * HIV window register already holds the SAME target (the window is
                 * the piece that keeps reverting via gate races; readwin > window
                 * = the mismatch class behind the X1 freezes). Pairing enforced in
                 * code, not by menu discipline. */
                /* B764 — STABILITY GATE: B763 test froze on plain menu->LV return
                 * with ZERO zoom action: Canon's LV re-init runs multiple passes
                 * and one of them delivers a rec5/X5-flavored payload while
                 * lv_dispsize stays 1 the whole time (BBOX ds=1, p0=5, window
                 * 0x563, HD 1152x768) => the interlock went green on a TRANSIENT
                 * mid-init pass, raised g44, and the very next pass was rec5 =>
                 * readwin 1600 > window 1379 = starve. ds is NOT a usable
                 * discriminator for this hybrid. Fix: the green condition must
                 * hold for 3 consecutive 5 Hz ticks (~600 ms) before the raise
                 * is written — mid-init transients never survive that long
                 * (morning B758 run: stable state held 200+ s). */
                static int rw_stab = 0;
                if (rwt && lv && lv_dispsize == 1 && WEAK_READ(sel_arm) == 1
                    && MEM(0x01E81A80) == 4
                    && shamem_read(0xC0F08184) == rwt) {
                    if (rw_stab < 3) rw_stab++;
                    /* B756: also accept 0x310 (784 = X5/rec5 readwin) — in X1 with the
                     * rec4 record loaded it can only be a STALE leftover of the bounce
                     * memcpy (B755 proof: g_config[0]=4 with +0x44=784 = hybrid); with
                     * the window interlock already satisfied, replacing it is the fix. */
                    if (rw_stab >= 3 && (g44h == 0x0500u || g44h == 0x0310u)) {
                        MEM(0x01E81A80 + 0x44) = (rwt << 16) | (g44v & 0xFFFFu);
                        rw_dest_applied++;
                    }
                    /* B757 — SAME hybrid class on the OUT field: B756 ring proved the
                     * final memcpy is rec4/X1 with our readwin, yet LIVE164 stayed
                     * 0x300 (768 = X5 out) => post-bounce g_config is a PATCHWORK and
                     * every stale X5 field is a freeze candidate. rec4/X1 out is 0x438
                     * (1080, dump-proven); 0x300 here is provably stale => replace.
                     * B749 proved a +0x164 dest write HOLDS in X1 (EEKO recompute is
                     * identity at ratio 1/1). Exact val-match both sides. */
                    /* B783 — ASSERT the target instead of val-matching 0x0300. The
                     * B782 run finally landed the record (rec=4, rtry=0, readwin 1600,
                     * mi held at (4,0), te2=d74c/0438) and then died on THIS line:
                     * g164 came up as 0x04fa (1274 = the X1 native out), not the 0x0300
                     * X5-stale form this val-match was written for, so the fix never
                     * fired (BBOX of=0). And because v777_set_applied() requires
                     * g164==0x438, the whole applied gate stayed shut behind it —
                     * gx5=0, m578 writes=0, the display geometry never got asserted.
                     * One unmatched source form cascaded into the entire set not
                     * applying. Exactly the failure mode B780 fixed for the display
                     * fields; this one was left behind on the old val-match.
                     * Same reasoning as there: while rec4 is live, 0x438 is the only
                     * correct out-V and the low16 carries no other payload, so assert
                     * it. (The gate above is already TIER-A-equivalent: rec4 live +
                     * window applied + 3 stable ticks, so this cannot fire on a
                     * foreign pipeline — and it must NOT be gated on set_applied,
                     * which is precisely the flag it unblocks.) */
                    if (rw_stab >= 3) {
                        uint32_t g164v = MEM(0x01E81A80 + 0x164);
                        if ((g164v & 0xFFFFu) != 0x0438u) {
                            MEM(0x01E81A80 + 0x164) = (g164v & 0xFFFF0000u) | 0x0438u;
                            rw_out_fixes++;
                        }
                    }
                } else if (rwa2 == 0 &&    /* B753: restore ONLY on explicit disarm —
                    * B752 restored on ANY transient gate miss (menu open flips lv/ds)
                    * => readwin flapped 1600<->1280 at 5 Hz => develop got inconsistent
                    * geometry => the LV-exit freeze. B102 lesson, third offence. */
                    (g44h == 1600u || g44h == 1800u || g44h == 2100u || g44h == 2339u)) {
                    rw_stab = 0;
                    MEM(0x01E81A80 + 0x44) = (0x0500u << 16) | (g44v & 0xFFFFu);
                    rw_dest_restores++;
                } else if (rwt && g44h == rwt
                           && shamem_read(0xC0F08184) != rwt) {
                    /* B763/B764 — INCOHERENCE restore. Twice-proven freeze shape:
                     * our raised readwin survives a memcpy that delivers a record
                     * whose window is NOT our target (B762: rec5 after a real
                     * bounce; B763: rec5 during a plain menu->LV re-init with
                     * ds==1 throughout) => readwin(1600) > window(1379) = develop
                     * starve, zoom dead. ds/lv gates cannot see this hybrid — the
                     * MISMATCH ITSELF is the only reliable discriminator:
                     * g44 == our target while the live window register differs =>
                     * put readwin back to the native of whatever record is loaded
                     * (rec4=0x0500, rec5/rec6=0x0310, dump-proven). No B752 flap:
                     * this branch and the apply branch are mutually exclusive on
                     * the window value, and re-apply needs 3 stable ticks. */
                    uint32_t rrec = MEM(0x01E81A80);
                    uint32_t rnat = (rrec == 4) ? 0x0500u
                                  : (rrec == 5 || rrec == 6) ? 0x0310u : 0;
                    rw_stab = 0;
                    if (rnat) {
                        MEM(0x01E81A80 + 0x44) = (rnat << 16) | (g44v & 0xFFFFu);
                        rw_dest_restores++;
                    }
                } else {
                    rw_stab = 0;   /* any other non-green state resets stability */
                }
                rw_dest_live = MEM(0x01E81A80 + 0x44);
            }
        }
        /* === B746 — BLACK BOX ===
         * Every crash so far wiped the evidence: the power-cycle resets every
         * counter, so the post-crash dumps only ever show arm=0. Overwrite a tiny
         * status file on the card every 2 s — after a crash the last pre-crash
         * state survives on disk (ML/LOGS/BBOX.TXT gets pulled by the user's log
         * script).
         * B758: the armed-only gate is REMOVED — user reports stutter on a CLEAN
         * boot (nothing armed => B746 BBOX never wrote => zero data). Always-on
         * BBOX + the wtrace loop-signature counters (td/s68, see wtrace_poll)
         * answer whether the LV reconfigure loop runs unarmed. Also: e24 is now
         * reported from THREE independent sources (weak e24_arm + weak
         * e24_lst_hits/subs from crop_rec + local e24_dw_writes) because B757
         * BBOX showed e24=0 while the user DID arm it =>
         * [[feedback_module_symbol_collision_gotcha]] suspect on the weak read. */
        {
            static int bbox_div = 0;
            if (++bbox_div >= 10) {
                bbox_div = 0;
                int bb_dda = WEAK_READ(dev_dec_arm), bb_ha = WEAK_READ(hivw_arm);
                int bb_ea = WEAK_READ(e24_arm);
                {
                    /* B777e — STATIC, not on the stack. Growing this from 320 to
                     * 512 for the DELTA line (plus dl[24]) pushed this task to
                     * "stack warning: free 248 used 1800" on the camera. Only the
                     * v251 idle task ever runs this block, so file scope is safe
                     * and costs the stack nothing. */
                    static char bb[3072];   /* B862: +GSEED (2048 uz tesne); B777: + DELTA line; B806: + UP live group; B812: + d2f; B817: + rshd;
                                             * B838: + XCM line — 1024 was ALREADY truncating (BBOX.TXT hit 1023 B,
                                             * X5FW line lost its tail). Static, costs no stack. */
                    /* B903 — APPLIED VERDICT, first line of every dump. The B902 run was
                     * lost to ambiguity: the menu switch is a plain volatile int (crop_rec.c
                     * anamorf_sw_full), NOT a CONFIG_INT, so it starts OFF after every module
                     * load - the test ran with nothing armed and the "no freeze, no Err70,
                     * image unchanged" reading was just the baseline. anamorf_active == -1 is
                     * the never-committed sentinel; 0 means committed OFF. Say it in words at
                     * the top so no dump can be misread as a result again. */
                    int n = 0;
                    {
                        int _aa = WEAK_READ(anamorf_active);
                        int _te2_cloned = (MEM(0x01E4DBD4 + 0xd0) == 3);   /* (1,4) tail marker */
                        int _hole_filled = (MEM(0x01E4DF74 + 0x00) != 0);
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "APPLIED: %s (aa=%d master=%d) | te2clone=%s holefill=%s b4x5=%d/%d"
                            " | 11ac8=%x bnc=%d pw=%d/%d/%d lvl=%d(sel%d/ap%d)%s\n"
                            "GATE: %02x = aa3:%d lv:%d movie:%d !rec:%d ds5:%d 1x3:%d !trans:%d mi5:%d (all 8 needed = ff)\n",
                            (_aa < 0) ? "NO - menu item never switched ON (sentinel -1)"
                                      : (_aa == 0) ? "NO - menu item is OFF"
                                                   : "YES - armed",
                            _aa, (int)WEAK_READ(anamorf_master),
                            _te2_cloned ? "yes" : "no", _hole_filled ? "yes" : "no",
                            (int)b4x5_fires, (int)b4x5_subs,
                            (unsigned)shamem_read(0xC0F11AC8), (int)WEAK_READ(b904_bounce_req),
                            (int)WEAK_READ(b907_pw), (int)WEAK_READ(b907_pw_ok),
                            (int)WEAK_READ(b907_pw_rest), (int)WEAK_READ(b924_level),
                            (int)WEAK_READ(b925_level), (int)WEAK_READ(b925_apply),
                            /* B912 — te2 is plain RAM: a clone from an EARLIER run survives an
                             * LV cycle and a module reload, and then the next test starts with
                             * 1904 descriptors already in place = a different experiment than
                             * the one being run. Only a power-cycle (or our OFF restore) clears
                             * it. Say so on the first line instead of letting a dump be misread. */
                            (_te2_cloned && WEAK_READ(b907_pw) == 0)
                                ? " !! LEFTOVER te2 from earlier run - POWER CYCLE before testing" : "",
                            (unsigned)WEAK_READ(b906_gate),
                            !!(WEAK_READ(b906_gate) & 0x01), !!(WEAK_READ(b906_gate) & 0x02),
                            !!(WEAK_READ(b906_gate) & 0x04), !!(WEAK_READ(b906_gate) & 0x08),
                            !!(WEAK_READ(b906_gate) & 0x10), !!(WEAK_READ(b906_gate) & 0x20),
                            !!(WEAK_READ(b906_gate) & 0x40), !!(WEAK_READ(b906_gate) & 0x80));
                    }
                    {   /* B932 — živost bufferu: bez ní se nesmí obraz z dumpu vykládat */
                        uint32_t _age = (uint32_t)get_ms_clock() - lvchk_last_ms;
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "LVBUF: %s chg=%d age=%dms\n",
                            (lvchk_changes && _age < 1000) ? "LIVE" : "FROZEN",
                            (int)lvchk_changes, (int)_age);
                    }
                    /* ===== B986 — VERDIKT O ZOOMU, hned vedle LVBUF ======================
                     * `held` = nejdelší SOUVISLÝ úsek v našem 1x3 readoutu (0x0962011b).
                     * Když je `held` krátké nebo `flips` velké, byl test kompromitovaný
                     * a nemá smysl vykládat geometrii — číst tohle PŘED vším ostatním. */
                    {
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "B986Z: held=%dms flips=%d | ms x1=%d x5nat=%d NAS1x3=%d jine=%d"
                            " | now 6804=%x ds=%d pdm=%d | ent=%d ret=%d\n",
                            (int)z_run_max, (int)z_flips,
                            (int)z_ms_x1, (int)z_ms_x5n, (int)z_ms_1x3, (int)z_ms_oth,
                            (unsigned)shamem_read(0xC0F06804), (int)lv_dispsize,
                            v777_pdm_zoom(),
                            (int)WEAK_READ(b986_entered), (int)WEAK_READ(b986_ret));
                        n += snprintf(bb + n, sizeof(bb) - n, "B986chg:");
                        int _c = (z_n < 10) ? (int)z_n : 10;
                        int _s = (z_n < 10) ? 0 : (int)(z_n % 10);
                        for (int q = 0; q < _c; q++) {
                            int k = (_s + q) % 10;
                            n += snprintf(bb + n, sizeof(bb) - n, " %x/ds%d/pdm%d@%d",
                                (unsigned)z_chg[k][1], (int)(z_chg[k][2] >> 8),
                                (int)(z_chg[k][2] & 0xFF), (int)z_chg[k][0]);
                        }
                        n += snprintf(bb + n, sizeof(bb) - n, "\n");
                    }
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "id=988 up=%d lv=%d ds=%d | td=%d tdl=%d s68=%d | "
                        "fs=%d dda=%d c13a=%d hivw=%d e24=%d/%d/%d/%d sel=%d rw=%d | "
                        "rec=%d g44=%08x g164=%08x rwd=%d/%d of=%d | "
                        "ed18=%d/%d 184=%d/%d re=%d m578=%d/%d/%d c19=%d c13re=%d c13s=%d/%d "
                        "req=%02x/%02x/%d mi=%d/%d/%d/%d te2=%04x/%04x h=%08x u=%d c13l=%08x sds=%d/%03x "
                        "zcw90=%x lrat=%d/%d cmp=%d pend=%x@%x yst=%x fp=%d/%dms/p%x/ir%d/sc%dms cp=%d/%d/%x/ir%d fparm=%d "
                        "| UP184=%x s030=%d c13v=%x d38=%08x up8=%d/%x "
                        "| bilal=%d/%d/%d 184=%x 713=%x l184=%x l713=%x "
                        "| comp=%x/%x d38h=%x d2f=%d/%d/%d/%d g188=%x d38s=%d/%d d38e=%d/%d/%x "
                        "| rshd=%d ir%d 1:%x/%x/%x 5:%x/%x 10:%x/%x "
                        "| bset=%d/%d/%d vb=%d 30=%x 13=%x 38=%x 42=%x 70=%x 268=%x\n",
                        (int)(get_ms_clock() / 1000), lv, (int)lv_dispsize,
                        (int)bb_teardown_ct, (int)(bb_teardown_last / 1000),
                        (int)bb_6804_ct,
                        (int)WEAK_READ(fullset_arm), bb_dda, (int)WEAK_READ(c13_arm), bb_ha,
                        bb_ea, (int)WEAK_READ(e24_lst_hits),
                        (int)WEAK_READ(e24_lst_subs), (int)e24_dw_writes,
                        (int)WEAK_READ(sel_arm), (int)WEAK_READ(rw_arm),
                        (int)MEM(0x01E81A80), (unsigned)MEM(0x01E81A80 + 0x44),
                        (unsigned)MEM(0x01E81A80 + 0x164),
                        (int)rw_dest_applied, (int)rw_dest_restores, (int)rw_out_fixes,
                        (int)hivw_ed_seen, (int)hivw_ed_subs,
                        (int)WEAK_READ(hivw_seen_184), (int)WEAK_READ(hivw_subs_184),
                        (int)w184_rewrites, (int)m578_seen, (int)m578_subs, (int)m578_writes,
                        (int)c19f_subs, (int)c13_rewrites,
                        (int)c13068_seen, (int)c13068_patched,
                        (unsigned)MEM(0x01E8053C + 0x28), (unsigned)MEM(0x01E8053C + 0x2c),
                        (int)req_writes,
                        (int)MEM(0x01E8053C + 0x10), (int)MEM(0x01E8053C + 0x14),
                        (int)mi_writes, (int)mi_reverts,
                        (unsigned)(v777_te2_entry() & 0xFFFFu),
                        (unsigned)(MEM(v777_te2_entry() + 0x08) & 0xFFFFu),
                        (unsigned)mi_hist, (int)mi_unknown,
                        (unsigned)c13068_last,
                        (int)vsd_sub_cnt, (unsigned)(vsd_sub_lastc & 0xFFFu),
                        (unsigned)MEM(0x01E8053C + 0x90),
                        (int)MEM((V777_TE2_TBL + MEM(0x01E8053C + 0x10) * 0x488u
                                  + MEM(0x01E8053C + 0x14) * 0xE8u) + 0x48),
                        (int)MEM((V777_TE2_TBL + MEM(0x01E8053C + 0x10) * 0x488u
                                  + MEM(0x01E8053C + 0x14) * 0xE8u) + 0x4c),
                        (int)v797_writes,
                        (unsigned)v798_pend_mask(), (unsigned)v798_pend_ctx(),
                        (unsigned)v798_yuv_status(),
                        (int)fp_hits, (int)fp_max_gap, (unsigned)fp_p3_or, (int)fp_install_ret,
                        (int)(fp_last_ms ? ((uint32_t)get_ms_clock() - fp_last_ms) : -1),
                        (int)cp_hits, (int)cp_p2_err, (unsigned)cp_p2_last, (int)cp_install_ret,
                        (int)(fp_at_arm ? (int)(fp_hits - fp_at_arm) : -1),
                        /* B806 strategy-A: live engio-shadow readback of the three
                         * upstream develop-IN levers — answers "did the set HOLD?"
                         * in one dump. UP184 raised=0x640(1600) / reverted=0x525(1317);
                         * s030 sensor-read V (3514 full FOV); c13v develop count. */
                        (unsigned)shamem_read(0xC0F08184),
                        (int)shamem_read(0xC0F08030),
                        (unsigned)shamem_read(0xC0F13068),
                        /* B807: develop CH0 window live (hi16 must track 1600=0x640
                         * when the upstream p[8] raise holds) + raise counter. */
                        (unsigned)shamem_read(0xC0F38024),
                        (int)vsd_up_cnt, (unsigned)vsd_up_lastp8,
                        /* B810 Bilal front-end: arm/hits/subs + live C0F08184 &
                         * HeadTimer C0F0713C (want 2401/2403), + last native seen.
                         * ORDER: must follow d38/up8 to match the format string. */
                        (int)WEAK_READ(bilal_fov_arm), (int)WEAK_READ(bilal_fov_hits),
                        (int)WEAK_READ(bilal_fov_subs),
                        (unsigned)shamem_read(0xC0F08184), (unsigned)shamem_read(0xC0F0713C),
                        (unsigned)WEAK_READ(bilal_fov_last184), (unsigned)WEAK_READ(bilal_fov_last713),
                        /* B811 decimate-to-fit: compositor V (C0F3B054/070) live vs
                         * develop-out (g164). If comp follows the raised window (~2339)
                         * while out=1080 => mismatch => pink. Want comp≈out. */
                        (unsigned)(shamem_read(0xC0F3B054) >> 16),
                        (unsigned)(shamem_read(0xC0F3B070) >> 16),
                        (unsigned)(shamem_read(0xC0F38024) >> 16),
                        /* B812 OPTION 1: arm/hits/writes/restores + compositor field
                         * at the g_config DEST (+0x188 lo16) — did the source seed
                         * survive the memcpy (want 0x438=1080, not window 0x923)? */
                        (int)WEAK_READ(d2f_src), (int)d2f_hits,
                        (int)d2f_writes, (int)d2f_restores,
                        (unsigned)(MEM(0x01E81A80 + 0x188) & 0xFFFF),
                        /* B814: C0F38024 engio-hold (crop_rec) — subs>0 = the
                         * static-list revert is being caught and rewritten. */
                        (int)WEAK_READ(d2f_d38_seen), (int)WEAK_READ(d2f_d38_subs),
                        /* B815: C0F38024 hold on the REAL single-reg path (290C80).
                         * d38e seen>0 = the write crosses THIS hook (Ghidra-proven);
                         * subs>0 = hi16 1317->2339 applied; last = real committed form. */
                        (int)d38_e_seen, (int)d38_e_subs, (unsigned)d38_e_last,
                        /* B817: RSHD ratio recon — native param_2(V)/param_4(ratio) per
                         * X1/X5/X10 + RAM 0x2D354 full ratio. Reveals the 2:1 encoding and
                         * whether a Hiv raise (B816 armed) changes V rows delivered. */
                        (int)rshd_hits, (int)rshd_install_ret,
                        (unsigned)rshd_p2[0], (unsigned)rshd_p4[0], (unsigned)rshd_ram[0],
                        (unsigned)rshd_p2[1], (unsigned)rshd_p4[1],
                        (unsigned)rshd_p2[2], (unsigned)rshd_p4[2],
                        /* B820 bin decimate set: prod/cons/ed subs + V_bin + live committed
                         * consumer values (want all hi16 near V_bin-1/V_bin, 30=binned read). */
                        (int)bset_prod, (int)bset_cons, (int)bset_ed, (int)bin_set_v(),
                        (unsigned)shamem_read(0xC0F08030), (unsigned)(shamem_read(0xC0F13068) >> 16),
                        (unsigned)(shamem_read(0xC0F38024) >> 16), (unsigned)(shamem_read(0xC0F42014) >> 16),
                        (unsigned)(shamem_read(0xC0F38070) >> 16), (unsigned)(shamem_read(0xC0F26810) >> 16));
                    /* === B777 — in-camera ALIVE-REF diff (user request) =======
                     * The offline tools/diff_dumps.py run that cracked the state
                     * matrix needed two dumps, a card swap and a laptop. These 15
                     * discriminators ARE that diff, evaluated live: every value is
                     * one member of the dump-proven alive recipe (2026-08-06).
                     * One char per member: '.' = matches alive, letter = differs.
                     * Reading the letters tells us instantly WHICH half is missing
                     * instead of inferring it from a freeze. Order = pipeline order
                     * (develop half first, display half after the '|'). */
                    uint32_t sb = 0;
                    {   /* MMIO shadow base (same deref chain as v174) */
                        uint32_t bp = MEM(0x01E02AD0);
                        if (bp >= 0x01000000 && bp < 0xC0000000) {
                            uint32_t b2 = MEM(bp);
                            if (b2 >= 0x01000000 && b2 < 0xC0000000) sb = b2;
                        }
                    }
                    static char dl[24];   /* 15 checks + '|' separator + NUL (B777e: off-stack) */
                    uint32_t dmask = 0;
                    int di = 0;
                    #define V777_CHK(ch, cond) do { \
                        if (cond) { dl[di] = '.'; } \
                        else { dl[di] = (ch); dmask |= (1u << di); } di++; } while (0)
                    V777_CHK('R', MEM(V777_GCFG) == 4);                            /* rec4 record live */
                    V777_CHK('W', shamem_read(0xC0F08184) == V777_WIN_TGT);        /* HIV window 1600 */
                    V777_CHK('r', (MEM(V777_GCFG + 0x44) >> 16) == V777_WIN_TGT);  /* readwin 1600 */
                    V777_CHK('O', (MEM(V777_GCFG + 0x164) & 0xFFFF) == 0x0438);    /* develop out 1080 */
                    V777_CHK('E', shamem_read(0xC0F26808) == 0x4188F800u);         /* E24 photo buffer */
                    V777_CHK('8', sb && (MEM(sb + 0x26810) >> 16) == 0x0923);      /* CH18 yb 2339 */
                    V777_CHK('C', shamem_read(0xC0F13068) == 0x0437077fu);         /* decoder count 1080 */
                    V777_CHK('9', sb && (MEM(sb + 0x26910) >> 16) == 0x0437);      /* CH19 size 1079 */
                    /* B785 — slot repurposed. It used to check CH19 off1b via the
                     * shadow at sb+0x2691c while we write gp+0x04, so it never agreed
                     * and reported a permanent false mismatch for five runs. Replaced
                     * by the field the applied-state diff actually turned up. */
                    V777_CHK('S', (MEM(V777_GCFG + 0x214) & 0xFFFF) == 0x0300);    /* EEKO SIZE V 768 */
                    dl[di++] = '|';
                    V777_CHK('M', shamem_read(0xC0F08578) == 0);                   /* MARV X5 display */
                    V777_CHK('1', MEM(0x01E8053C + 0x10) == 4);                    /* te2 mi1 */
                    V777_CHK('2', MEM(0x01E8053C + 0x14) == 0);                    /* te2 mi2 */
                    /* B777b — this slot used to check REQ==0x17. The 2026-08-07 dump
                     * showed REQ/APP are 0x17 in every mode including the frozen one,
                     * so that test discriminated nothing. Replaced by the flow-law
                     * question that actually decides the stall: does the te2 entry the
                     * display stage reads carry 1080, matching what develop emits? */
                    V777_CHK('V', (MEM(v777_te2_entry() + 0x08) & 0xFFFF) == 0x0438); /* te2 active V */
                    V777_CHK('A', MEM(0x01E8053C + 0x2c) == 0x17);                 /* te2 APP */
                    V777_CHK('G', (MEM(V777_GCFG + 0x114) >> 16) == 0x31);         /* g114 hi */
                    #undef V777_CHK
                    dl[di] = 0;
                    /* === B777 — freeze detector ===============================
                     * v777_disp_pulse counts C0F3B014 compositor writes = frames
                     * actually reaching the LCD (B777b: m578_seen was the first
                     * attempt and never fired, because that writer keeps ticking
                     * while the display stalls). Develop can keep running
                     * (ed18/CH0b grow) while the display
                     * half stalls — that is exactly the failure we keep hitting,
                     * and the counter distinguishes them. Two quiet BBOX ticks
                     * (~4 s) in armed LV = stall; latch the DELTA at that moment
                     * so the post-crash card read shows the state that froze, not
                     * the state after the power-cycle. */
                    {
                        static uint32_t disp_prev = 0;
                        static int quiet = 0;
                        /* B777c — `disp` came back 0 for a whole armed run: C0F3B014
                         * is written by EEKO to itself (V_OV_254 lr=01e08c13), so it
                         * never crosses the ICU EngDrvOut hook this counter sits on.
                         * A counter that is always 0 makes "quiet" always true, which
                         * is how frz=1 appeared on a run whose state we had already
                         * read off DELTA. Require the pulse to have proven itself at
                         * least once, so a dead signal reports nothing instead of
                         * reporting a freeze. Left in place because a non-zero value
                         * would mean we finally have an ICU-visible display pulse. */
                        if (lv && v777_disp_pulse && WEAK_READ(fullset_arm) >= 1) {
                            if (v777_disp_pulse == disp_prev) {
                                if (++quiet == 2) {
                                    v777_frz++;
                                    v777_delta_at_frz = dmask;
                                }
                            } else { quiet = 0; }
                        } else { quiet = 0; }
                        disp_prev = v777_disp_pulse;
                    }
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "DELTA:%s m=%04x app=%d pdm=%d blk=%d/%d c13fix=%d disp=%d frz=%d/%04x "
                        "gx5=%d g40=%04x g114=%04x g144=%04x g15c=%04x saw1=%d mih=%d g184=%04x g188=%04x g214=%04x g528=%04x rtry=%d\n",
                        dl, (unsigned)dmask, v777_set_applied(), v777_pdm_x1(),
                        (int)v777_blocked, (int)v777_blk_c13, (int)v777_c13_fix,
                        (int)v777_disp_pulse,
                        (int)v777_frz, (unsigned)v777_delta_at_frz,
                        (int)gx5_writes,
                        (unsigned)(MEM(V777_GCFG + 0x40) >> 16),
                        (unsigned)(MEM(V777_GCFG + 0x114) >> 16),
                        (unsigned)(MEM(V777_GCFG + 0x144) & 0xFFFFu),
                        (unsigned)(MEM(V777_GCFG + 0x15c) & 0xFFFFu),
                        (int)mi_saw1, (int)mi_hook_writes,
                        (unsigned)(MEM(V777_GCFG + 0x184) & 0xFFFFu),
                        (unsigned)(MEM(V777_GCFG + 0x188) & 0xFFFFu),
                        (unsigned)(MEM(V777_GCFG + 0x214) & 0xFFFFu),
                        (unsigned)(MEM(V777_GCFG + 0x528) & 0xFFFFu),
                        (int)WEAK_READ(fullset_retries));
                    /* B826 — x5 anamorph RECON (workflow wd7ey10nk): the parametric inputs the
                     * coherent x5 set hangs on. Read-only, separate snprintf (low peak stack).
                     * 6804=RAW_V<<16|RAW_H (=R_V/R_H), 11394=EEKO SIZE, 1a00c=resize input,
                     * cH/cV=g_config SIZE source words (+0x208/+0x214), te2dbd4 48/4c/50/54 =
                     * X5 entry H-num/H-den/V-num/V-den (the squeeze seed target). */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "X5R: 6804=%x 11394=%x 1a00c=%x cH=%x cV=%x | te2dbd4 48=%x 4c=%x 50=%x 54=%x\n",
                        (unsigned)shamem_read(0xC0F06804),
                        (unsigned)shamem_read(0xC0F11394),
                        (unsigned)shamem_read(0xC0F1A00C),
                        (unsigned)MEM(V777_GCFG + 0x208),
                        (unsigned)MEM(V777_GCFG + 0x214),
                        (unsigned)MEM(0x01E4DBD4 + 0x48),
                        (unsigned)MEM(0x01E4DBD4 + 0x4c),
                        (unsigned)MEM(0x01E4DBD4 + 0x50),
                        (unsigned)MEM(0x01E4DBD4 + 0x54));
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "TE2X5: arm=%d subs=%d 50=%x 54=%x\n",
                        (int)WEAK_READ(te2x5_arm), (int)te2x5_subs,
                        (unsigned)te2x5_v50, (unsigned)te2x5_v54);
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "PREVH: hold=%d cnt=%d val=%x | 1a00c=%x 11394=%x 11b9c=%x\n",
                        (int)WEAK_READ(prevh_hold), (int)WEAK_READ(prevh_cnt),
                        (unsigned)WEAK_READ(prevh_val),
                        (unsigned)shamem_read(0xC0F1A00C),
                        (unsigned)shamem_read(0xC0F11394),
                        (unsigned)shamem_read(0xC0F11B9C));
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "FULLPV: arm=%d cnt=%d | 3b054=%x 3b070=%x 38070=%x 42014=%x 1a00c=%x\n",
                        (int)WEAK_READ(fullpv_arm), (int)WEAK_READ(fullpv_cnt),
                        (unsigned)shamem_read(0xC0F3B054),
                        (unsigned)shamem_read(0xC0F3B070),
                        (unsigned)shamem_read(0xC0F38070),
                        (unsigned)shamem_read(0xC0F42014),
                        (unsigned)shamem_read(0xC0F1A00C));
                    /* B860 — FULLCAP: Canon's own x1-1x3 20-reg preview set, captured passively
                     * by crop_rec in x1 (fullpv_nat). Order = fullpv_regs[] in crop_rec.c:
                     * 3B054/070/074/0DC 3A04C/0A0/0B0 38070/78/7C/80/84/94/A0/A4 42014/4204C/42194 1A00C/383DC */
                    if (&fullpv_nat_ok) {
                        n += snprintf(bb + n, sizeof(bb) - n, "FULLCAP: ok=%d |", (int)WEAK_READ(fullpv_nat_ok));
                        for (int fi = 0; fi < 20; fi++)
                            n += snprintf(bb + n, sizeof(bb) - n, " %x", (unsigned)fullpv_nat[fi]);
                        n += snprintf(bb + n, sizeof(bb) - n, "\n");
                    }
                    /* B862 — g_config source seed status + live H-family readback (RAM, no shamem) */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "GSEED: arm=%d cnt=%d mst=%d act=%d ph=%d phx=%d hist=%x | g40=%x g44=%x g150=%x g15c=%x g170=%x\n",
                        (int)WEAK_READ(gcfg_h_seed), (int)WEAK_READ(gcfg_seed_cnt),
                        (int)WEAK_READ(anamorf_master), (int)WEAK_READ(anamorf_active),
                        (int)WEAK_READ(anamorf_phase),
                        (int)WEAK_READ(anamorf_phmax), (unsigned)WEAK_READ(anamorf_hist),
                        (unsigned)MEM(0x01E81A80 + 0x040), (unsigned)MEM(0x01E81A80 + 0x044),
                        (unsigned)MEM(0x01E81A80 + 0x150), (unsigned)MEM(0x01E81A80 + 0x15C),
                        (unsigned)MEM(0x01E81A80 + 0x170));
                    /* B870 — synchronous EEKO-msg (FUN_00510fb8) x5 payload recon + inH subst */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "B4X5: fires=%d subs=%d | n15c=%x n164=%x n40=%x n144=%x n10=%x\n",
                        (int)b4x5_fires, (int)b4x5_subs,
                        (unsigned)b4x5_n15c, (unsigned)b4x5_n164,
                        (unsigned)b4x5_n40,  (unsigned)b4x5_n144, (unsigned)b4x5_n10);
                    /* B908 — the FUN_01e153e6 refine header: g_config +0x0c..+0x24, i.e. the
                     * seven words it takes from payload +0x00..+0x18. +0x1c (=payload +0x10)
                     * is the LESRSZ stage gate (0 = FUN_01e149ce runs = C0F11ACC programmed),
                     * +0x0c/+0x18/+0x24 gate the three sibling stages in the same function. */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "GREF: 0c=%x 10=%x 14=%x 18=%x 1c=%x 20=%x 24=%x | 11acc=%x"
                        " | X1CAP ok=%d 15c=%x 164=%x\n",
                        (unsigned)MEM(0x01E81A80 + 0x0c), (unsigned)MEM(0x01E81A80 + 0x10),
                        (unsigned)MEM(0x01E81A80 + 0x14), (unsigned)MEM(0x01E81A80 + 0x18),
                        (unsigned)MEM(0x01E81A80 + 0x1c), (unsigned)MEM(0x01E81A80 + 0x20),
                        (unsigned)MEM(0x01E81A80 + 0x24), (unsigned)shamem_read(0xC0F11ACC),
                        (int)WEAK_READ(b910_cap_ok), (unsigned)WEAK_READ(b910_cap_15c),
                        (unsigned)WEAK_READ(b910_cap_164));
                    /* B907 — per-fire ring (last 4 x5 passes, oldest first).
                     * g bits: 1=aa>=2 2=latch 4=cpi1 8=valguard 10=SUBSTITUTED 20=ph>=3 (B913). */
                    /* B914 — the x5-entry sequence: ds/mi1/ph/aa REQ/APP 6804 @ms.
                     * Oldest first, only the last B914_N changes are kept. */
                    if (&b914_n) {
                        int _tot = b914_n, _cnt = _tot < 24 ? _tot : 24;
                        int _st  = _tot < 24 ? 0 : (_tot % 24);
                        n += snprintf(bb + n, sizeof(bb) - n, "B914TR n=%d |", _tot);
                        for (int _k = 0; _k < _cnt && n < (int)sizeof(bb) - 96; _k++) {
                            uint32_t w0 = b914_w0[(_st + _k) % 24];
                            n += snprintf(bb + n, sizeof(bb) - n, " %d,%d,p%d,a%d,%02x/%02x,%x@%d",
                                (int)(w0 >> 28), (int)((w0 >> 24) & 0xF), (int)((w0 >> 20) & 0xF),
                                (int)((w0 >> 16) & 0xF) - 1, (unsigned)((w0 >> 8) & 0xFF),
                                (unsigned)(w0 & 0xFF), (unsigned)b914_w1[(_st + _k) % 24],
                                (int)b914_w2[(_st + _k) % 24]);
                        }
                        n += snprintf(bb + n, sizeof(bb) - n, "\n");
                    }
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "B4RING: n=%d | %x:%04x/%04x/r%d %x:%04x/%04x/r%d %x:%04x/%04x/r%d %x:%04x/%04x/r%d\n",
                        (int)b4r_n,
                        (unsigned)b4r_g[0], (unsigned)b4r_15c[0], (unsigned)b4r_164[0], (int)b4r_p0[0],
                        (unsigned)b4r_g[1], (unsigned)b4r_15c[1], (unsigned)b4r_164[1], (int)b4r_p0[1],
                        (unsigned)b4r_g[2], (unsigned)b4r_15c[2], (unsigned)b4r_164[2], (int)b4r_p0[2],
                        (unsigned)b4r_g[3], (unsigned)b4r_15c[3], (unsigned)b4r_164[3], (int)b4r_p0[3]);
                    /* B872 — EEKO geometry closure recon (2026-08-18, decompile-derived).
                     * fn15178: out_H=PreviewCtrl[0xc], out_V=PreviewCtrl[0xe] (PreviewCtrl@
                     * 0x01E81C70), ratio from te2 quad table 0x01E4C284 + g_config[0]*0x38.
                     * fn0f8b2: 1A00C=(out_V<<16)|(out_H-1). This line closes the loop: does
                     * the STEADY B871 state have 11394==1A00C geometry, or is out_V (Preview
                     * Ctrl[0xe]) still x5-native? idx = g_config[0] (which te2 entry). */
                    {
                        uint32_t gcfg = 0x01E81A80, pc = 0x01E81C70, tq = 0x01E4C284;
                        uint32_t idx = MEM(gcfg + 0);
                        uint32_t te = tq + (idx & 0xF) * 0x38;
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "EQUAD: idx=%x g1=%x g7=%x | outH=%d outV=%d | rH=%d/%d rV=%d/%d\n",
                            (unsigned)idx, (unsigned)MEM(gcfg + 0x04), (unsigned)MEM(gcfg + 0x1c),
                            (int)MEM(pc + 0x30), (int)MEM(pc + 0x38),
                            (int)MEM(te + 0), (int)MEM(te + 4), (int)MEM(te + 8), (int)MEM(te + 0xc));
                        /* B873 — Err70 assert recon: fn15178 bricks (func_0x01e002d0 code 0xf5)
                         * when g_config[0x168] (piVar1[0x5a]) != 0 OR g_config[0x16c] != 0.
                         * These sit right next to +0x164 (inV) that we patch. + g_config[0]/[7]
                         * again as full words to see if readout sets the 11ACC-stage gate g7. */
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "EQ2: g168=%x g16c=%x | g0=%x g1c=%x g154=%x g158=%x\n",
                            (unsigned)MEM(gcfg + 0x168), (unsigned)MEM(gcfg + 0x16c),
                            (unsigned)MEM(gcfg + 0x00), (unsigned)MEM(gcfg + 0x1c),
                            (unsigned)MEM(gcfg + 0x154), (unsigned)MEM(gcfg + 0x158));
                    }
                    /* B875 — develop-ingest baseline (Bilal height-recover set). All the
                     * knobs in one view: Hiv (C0F08184) + window group, develop CH0 width
                     * (C0F38024), EDMAC#9 native ya + raise counters, EDMAC#24 (ch0x18)
                     * size from chsnap. = base to derive the coherent raise targets. */
                    {
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "DVLP: 08184=%x 08188=%x 38024=%x | ed9nat=%d ed9s=%d/%d arm=%d ya=%d\n",
                            (unsigned)shamem_read(0xC0F08184), (unsigned)shamem_read(0xC0F08188),
                            (unsigned)shamem_read(0xC0F38024),
                            (int)WEAK_READ(ved9_nat), (int)WEAK_READ(ved9_seen), (int)WEAK_READ(ved9_subs),
                            (int)WEAK_READ(ved9_arm), (int)WEAK_READ(ved9_ya));
                    }
                    /* ===== B980 — KOMPOZITOR MÁ PŘEPÍNAČ, KTERÝ JSME NEZNALI ==============
                     * Disasm kompozitoru (EEKO 0x01E14EBE-0x01E14EFE, tj. čtenáři `+0x184/+0x188`
                     * nalezení skenem celého blobu) ukazuje tohle:
                     *   r0 = [g_config + 0x1b4];
                     *   if (r0 == 0) { H  z  [+0x1bc] * [+0x1c0] , [+0x1c4] }
                     *   else         { H  =  [+0x184] }
                     *   r0 = [g_config + 0x1b8];
                     *   if (r0 == 0) { V  z  [+0x1cc] , [+0x1d0] }
                     *   else         { V  =  [+0x188] }
                     * Tedy: **`+0x184/+0x188` se použijí JEN když jsou příznaky `+0x1b4/+0x1b8`
                     * nenulové.** Když jsou nulové, okno se počítá z úplně jiné pětice polí.
                     * Celý dnešní závěr „okno drží 2402" stojí na čtení `+0x188` — ale jestli je
                     * `+0x1b8 == 0`, kompozitor to pole vůbec nečte a my jsme celou dobu sledovali
                     * mrtvý údaj. Než postavím jakýkoli patch, chci vědět, která větev žije.
                     * Čistě čtení. */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "CWIN: fH=%x fV=%x wr=%d rv=%d | H184=%d Hbc=%d Hc0=%d Hc4=%d | V188=%d Vcc=%d Vd0=%d | b0=%x\n",
                        (unsigned)MEM(0x01E81A80 + 0x1b4), (unsigned)MEM(0x01E81A80 + 0x1b8),
                        (int)g188_wr, (int)g188_rv,
                        (int)MEM(0x01E81A80 + 0x184), (int)MEM(0x01E81A80 + 0x1bc),
                        (int)MEM(0x01E81A80 + 0x1c0), (int)MEM(0x01E81A80 + 0x1c4),
                        (int)MEM(0x01E81A80 + 0x188), (int)MEM(0x01E81A80 + 0x1cc),
                        (int)MEM(0x01E81A80 + 0x1d0), (unsigned)MEM(0x01E81A80 + 0x1b0));
                    /* B950 — jeden řádek, ze kterého se pozná, jestli Bilalova FOV sada
                     * dosedla: mód, armovaný stav, recover, a živý stav cesty (ds/mi1).
                     * mi1 = MEM(0x01E8053C+0x10) — tentýž ukazatel, co používá B834 converge;
                     * `ds` je tu schválně JEN pro čtení, nic se na něj negatuje (B915/B920). */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "B950: m=%d live=%d pend=%d ss=%d armed=%d rec=%d | e24=%d hivw=%d ved9=%d x5arm=%d | ds=%d mi1=%d"
                        " | B956 pay=%d subs=%d n164=%x"
                        " | Q5=%d/%d | B957 h=%d want=%d rdy=%d skip=%x done=%d (5,4)out=%d/%d in=%d/%d fl=%d/%d rV=%d/%d | b956menu=%d\n",
                        (int)WEAK_READ(b950_mode), (int)WEAK_READ(b950_live),
                        (int)WEAK_READ(b950_pend), (int)WEAK_READ(b950_ss),
                        (int)WEAK_READ(b950_armed),
                        (int)WEAK_READ(bilal_recover),
                        (int)WEAK_READ(e24_arm), (int)WEAK_READ(hivw_arm),
                        (int)WEAK_READ(ved9_arm), (int)WEAK_READ(x5_1x3_arm),
                        (int)lv_dispsize, (int)MEM(0x01E8053C + 0x10),
                        (int)WEAK_READ(b956_pay), (int)b4x5_subs, (unsigned)(b4r_164[(b4r_n?b4r_n-1:0)&3]),
                        (int)MEM(0x01E4C284 + 5*0x38 + 0x08), (int)MEM(0x01E4C284 + 5*0x38 + 0x0c),
                        (int)WEAK_READ(b957_holes), (int)WEAK_READ(b957_want),
                        (int)WEAK_READ(b957_ready), (unsigned)WEAK_READ(b957_skip),
                        (int)WEAK_READ(b957_done),
                        (int)MEM(0x01E4DF74 + 0x00), (int)MEM(0x01E4DF74 + 0x08),
                        (int)MEM(0x01E4DF74 + 0x28), (int)MEM(0x01E4DF74 + 0x2c),
                        (int)MEM(0x01E4DF74 + 0x30), (int)MEM(0x01E4DF74 + 0x34),
                        (int)MEM(0x01E4DF74 + 0x50), (int)MEM(0x01E4DF74 + 0x54),
                        (int)WEAK_READ(b956_menu));
                    /* B947 — druhá polovina páru: poměr ve scaleru na X1 entry (1,4). */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "B948: m=%d fires=%d subs=%d pay=%d rest=%d | nat=%d/%d cur=%d/%d "
                        "| 11acc=%x 11ac8=%x sel=%04x selOut=%d/%d\n",
                        (int)WEAK_READ(b947_mode), (int)b947_fires, (int)b947_subs,
                        (int)b947_pay, (int)b947_rest,
                        (int)b947_n50, (int)b947_n54,
                        (int)MEM(B947_TE2_X1 + 0x50), (int)MEM(B947_TE2_X1 + 0x54),
                        (unsigned)shamem_read(0xC0F11ACC), (unsigned)shamem_read(0xC0F11AC8),
                        (unsigned)(v777_te2_entry() & 0xFFFF),
                        (int)MEM(v777_te2_entry() + 0x00), (int)MEM(v777_te2_entry() + 0x08));
                    /* B850 — SCALER RECON (EOSM mechanism port): the YUV stretch registers Bilal
                     * forces per-frame to hold desqueeze (CheckPreviewRegsValuesAndForce). Dump
                     * the 5D3 NATIVE values in clean x5 = base for the desqueeze ratio + to know
                     * what EEKO programs from te2. ACC=YUV_LV_S_V (scaler V), B8C/BCC/BC8=HD H/V/en. */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "SCAL: 11acc=%x 11ac8=%x 11b8c=%x 11bcc=%x 11bc8=%x 11b9c=%x | hold=%d scnt=%d sval=%x | ag0=%d af=%d/%d\n",
                        (unsigned)shamem_read(0xC0F11ACC),
                        (unsigned)shamem_read(0xC0F11AC8),
                        (unsigned)shamem_read(0xC0F11B8C),
                        (unsigned)shamem_read(0xC0F11BCC),
                        (unsigned)shamem_read(0xC0F11BC8),
                        (unsigned)shamem_read(0xC0F11B9C),
                        (int)WEAK_READ(scaler_hold),
                        (int)WEAK_READ(scaler_hold_cnt),
                        (unsigned)WEAK_READ(scaler_hold_val),
                        (int)afull_g0, (int)afull_x1_fires, (int)afull_x1_subs);
                    /* ===== B983 — celý HD-V blok + recon šablona ==========================
                     * `arm` = co je v menu, `hits` = kolikrát b4_hook prošel s dec&1,
                     * `wr` = kolikrát se opravdu zapsalo, `nat` = co tam bylo PŘED námi
                     * (očekáváme samé nuly = jednotka nikdy neprogramovaná), `en` = hodnota
                     * převzatá z živé LV-V jednotky (C0F110E4).
                     * `blk` = živý blok C0F11BC8..BE4 — když se poměr uchytí a Canon/EEKO
                     * ho nepřepíše, je tohle důkaz, že páka drží. */
                    {
                        uint32_t blk[8];
                        for (int i = 0; i < 8; i++) blk[i] = shamem_read(0xC0F11BC8 + 4*i);
                        /* recon: první NENULOVÝ blok si schovej jako šablonu (kdyby ho
                         * Canon sám kdekoli naprogramoval - fotomód, přehrávání, x10) */
                        if (!b983_seen && (blk[0] || blk[1])) {
                            for (int i = 0; i < 8; i++) b983_tmpl[i] = blk[i];
                            b983_seen = 1;
                        }
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "B983: arm=%d x1=%d/%d hits=%d wr=%d en=%x | nat dir=%x rat=%x step=%x out=%x d5=%x en=%x"
                            " | wr rat=%x step=%x out=%x d5=%x | 110f4=%x 110e4=%x\n",
                            (int)WEAK_READ(b983_dec), (int)b988_hits, (int)b988_wrote,
                            (int)b983_hits, (int)b983_wrote,
                            (unsigned)b983_en_used,
                            (unsigned)b983_nat_dir, (unsigned)b983_nat_rat,
                            (unsigned)b983_nat_step, (unsigned)b983_nat_out,
                            (unsigned)b983_nat_d5, (unsigned)b983_nat_en,
                            (unsigned)b983_w_rat, (unsigned)b983_w_step, (unsigned)b983_w_out,
                            (unsigned)b983_w_d5,
                            (unsigned)shamem_read(0xC0F110F4), (unsigned)shamem_read(0xC0F110E4));
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "B983blk: %x %x %x %x %x %x %x %x | seen=%d tmpl1=%x\n",
                            (unsigned)blk[0], (unsigned)blk[1], (unsigned)blk[2], (unsigned)blk[3],
                            (unsigned)blk[4], (unsigned)blk[5], (unsigned)blk[6], (unsigned)blk[7],
                            (int)b983_seen, (unsigned)b983_tmpl[1]);
                        /* B984 — ŽIVÁ ŠABLONA: celý blok sousední LV-V jednotky, kterou
                         * programuje Canon sám. Z něj se v B983 vyčetlo, že jediné plněné
                         * slovo je `desc[5]` (`ADC`) a že platí (in_H-1)|((in_V-1)<<16).
                         * Držet ho v každém dumpu = už nikdy nedopočítávat pole naslepo. */
                        for (int i = 0; i < 8; i++) b984_lvv[i] = shamem_read(0xC0F11AC8 + 4*i);
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "B984lvv: %x %x %x %x %x %x %x %x\n",
                            (unsigned)b984_lvv[0], (unsigned)b984_lvv[1], (unsigned)b984_lvv[2],
                            (unsigned)b984_lvv[3], (unsigned)b984_lvv[4], (unsigned)b984_lvv[5],
                            (unsigned)b984_lvv[6], (unsigned)b984_lvv[7]);
                        /* B984 — a rovnou i to, na čem celý běh B983 ztroskotal: PreviewCtrl
                         * (0x01E81C70 +0x30/+0x38) = OUT dims, ze kterých fn15178 počítá SIZE.
                         * Když tu sedí 1152/768, je jedno, co je v g_config — nikdo to
                         * nepřepočítal. `req` na bounce je vidět jako `b984req`. */
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "B984pc: pcH=%d pcV=%d | g15c=%x g164=%x | b984req=%d\n",
                            (int)MEM(0x01E81C70 + 0x30), (int)MEM(0x01E81C70 + 0x38),
                            (unsigned)MEM(0x01E81A80 + 0x15c), (unsigned)MEM(0x01E81A80 + 0x164),
                            (int)WEAK_READ(b984_req));
                    }
                    /* B855 — WHY ACC has no visual effect: dump the scaler OUTPUT dims (AD8/AD0)
                     * + the HD-H scaler (B8C already shown) + te2 H-block. If AD8 (out_V-1) does
                     * NOT change with ACC ratio → compositor holds output fixed → need out+window
                     * follow. If lrat (te2 H +0x48/4c) is the real display axis → desqueeze is H. */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "SC2: 11ad8=%x 11ad0=%x 11ac0=%x 1a00c=%x | te2H 48=%x 4c=%x te2V 50=%x 54=%x\n",
                        (unsigned)shamem_read(0xC0F11AD8),
                        (unsigned)shamem_read(0xC0F11AD0),
                        (unsigned)shamem_read(0xC0F11AC0),
                        (unsigned)shamem_read(0xC0F1A00C),
                        (unsigned)MEM(0x01E4DBD4 + 0x48),
                        (unsigned)MEM(0x01E4DBD4 + 0x4c),
                        (unsigned)MEM(0x01E4DBD4 + 0x50),
                        (unsigned)MEM(0x01E4DBD4 + 0x54));
                    /* B877 — te2 dbd4 (x5 LESRSZ) DIMS live (our 1904 patch or native 1152) */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "TE2D: outH=%d outV=%d inH=%d inV=%d (nat 1152/768, tgt 1904/1274)\n",
                        (int)MEM(0x01E4DBD4 + 0x00), (int)MEM(0x01E4DBD4 + 0x08),
                        (int)MEM(0x01E4DBD4 + 0x28), (int)MEM(0x01E4DBD4 + 0x2c));
                    /* B901 — the three things the B901 test must answer, in one line:
                     *  SEL   = which (mi1,mi2) entry EEKO is actually reading, and its
                     *          out dims. Hole (5,4)=0x01E4DF74 reads 0/0 when unfilled.
                     *  TAIL  = did the FULL 0xE8 copy land? +0xb0 stride (960 = the (1,4)
                     *          template, 1152 = untouched x5 native) and +0xd0 (3 = the
                     *          minor-4 bypass marker carried over, 0 = only head copied).
                     *  HOLE  = (5,4) out dims after the fill (1904/1274 = filled). */
                    {
                        uint32_t _sel = v777_te2_entry();
                        n += snprintf(bb + n, sizeof(bb) - n,
                            "TE2SEL: sel=%04x mi=%d/%d selOut=%d/%d | dbd4 b0=%d d0=%d e4=%d "
                            "| df74 out=%d/%d b0=%d d0=%d\n",
                            (unsigned)(_sel & 0xFFFF),
                            (int)MEM(0x01E8053C + 0x10), (int)MEM(0x01E8053C + 0x14),
                            (int)MEM(_sel + 0x00), (int)MEM(_sel + 0x08),
                            (int)MEM(0x01E4DBD4 + 0xb0), (int)MEM(0x01E4DBD4 + 0xd0),
                            (int)MEM(0x01E4DBD4 + 0xe4),
                            (int)MEM(0x01E4DF74 + 0x00), (int)MEM(0x01E4DF74 + 0x08),
                            (int)MEM(0x01E4DF74 + 0xb0), (int)MEM(0x01E4DF74 + 0xd0));
                    }
                    /* B836 — x5 full-width RECON: 2026-08-16 blind spot fixes.
                     * (a) armed B823 level + B827 cmos variant recorded IN the dump (today's
                     *     sweep produced 30 dumps with no record of which variant was active);
                     * (b) sensor H-chain family C0F06008/0C/10 + 07150 (never captured before —
                     *     needed to derive the full-width C0F06804-lo/TimerA framing instead of
                     *     guessing 0x11b semantics from the x1 presets). Read-only. */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "X5FW: arm=%d var=%d 6008=%x 600c=%x 6010=%x 7150=%x 6800=%x 6014=%x 713c=%x\n",
                        (int)WEAK_READ(x5_1x3_arm),
                        (int)WEAK_READ(x5_cmos_variant),
                        (unsigned)shamem_read(0xC0F06008),
                        (unsigned)shamem_read(0xC0F0600C),
                        (unsigned)shamem_read(0xC0F06010),
                        (unsigned)shamem_read(0xC0F07150),
                        (unsigned)shamem_read(0xC0F06800),
                        (unsigned)shamem_read(0xC0F06014),
                        (unsigned)shamem_read(0xC0F0713C));
                    /* B838 — CMOS/ADTG bus traffic (native Canon intent + our cmos override).
                     * The OK↔green flip has zero MMIO delta → diff THESE two lines between an
                     * OK-state RATE dump and a green-state RATE dump. */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "XCM: c=%d n0=%x n1=%x n2=%x n5=%x n6=%x o1=%x o2=%x | a=%d 800c=%x "
                        "g=%x/%x/%x/%x blk=%x/%x\n",
                        (int)WEAK_READ(x5dbg_cmos_cnt),
                        (unsigned)(x5dbg_cmos_nat ? x5dbg_cmos_nat[0] : 0),
                        (unsigned)(x5dbg_cmos_nat ? x5dbg_cmos_nat[1] : 0),
                        (unsigned)(x5dbg_cmos_nat ? x5dbg_cmos_nat[2] : 0),
                        (unsigned)(x5dbg_cmos_nat ? x5dbg_cmos_nat[5] : 0),
                        (unsigned)(x5dbg_cmos_nat ? x5dbg_cmos_nat[6] : 0),
                        (unsigned)(x5dbg_cmos_our ? x5dbg_cmos_our[1] : 0),
                        (unsigned)(x5dbg_cmos_our ? x5dbg_cmos_our[2] : 0),
                        (int)WEAK_READ(x5dbg_adtg_cnt),
                        (unsigned)WEAK_READ(x5dbg_adtg_800c),
                        (unsigned)WEAK_READ(x5dbg_adtg_8882),
                        (unsigned)WEAK_READ(x5dbg_adtg_8884),
                        (unsigned)WEAK_READ(x5dbg_adtg_8886),
                        (unsigned)WEAK_READ(x5dbg_adtg_8888),
                        (unsigned)WEAK_READ(x5dbg_adtg_blkz),
                        (unsigned)WEAK_READ(x5dbg_adtg_blknz));
                    /* B845 — horizontal column-bin knob (8183/8184): native x5 = 0/0 (unbinned),
                     * we force 0x21/0x7B (1080p binned). This is the producer that was missing. */
                    n += snprintf(bb + n, sizeof(bb) - n,
                        "HBIN: 8183=%x 8184=%x @ds=%d (recon: OFF v x1 1080p vs =1 v x5 = 5D3 native)\n",
                        (unsigned)WEAK_READ(x5dbg_adtg_8183),
                        (unsigned)WEAK_READ(x5dbg_adtg_8184),
                        (int)WEAK_READ(x5dbg_hbin_ds));
                    FILE *bf = FIO_CreateFile("ML/LOGS/BBOX.TXT");
                    if (bf) { FIO_WriteFile(bf, bb, n); FIO_CloseFile(bf); }
                    /* B876 — per-dispsize archive so X1 and x5 dumps don't overwrite each
                     * other in BBOX.TXT (lost the X1 idx baseline this way 2026-08-18).
                     * BBOX_ds1.TXT = X1, BBOX_ds5.TXT = x5, BBOX_ds10.TXT = x10. */
                    {
                        char afn[40];
                        snprintf(afn, sizeof(afn), "ML/LOGS/BBOX_ds%d.TXT", (int)lv_dispsize);
                        FILE *af = FIO_CreateFile(afn);
                        if (af) { FIO_WriteFile(af, bb, n); FIO_CloseFile(af); }
                    }
                    /* B951 — časová řada rozjezdu LV do VLASTNÍHO souboru: `bb[3072]` je už
                     * skoro plný (BBOX.TXT ~2,9 kB), takže 40 řádků by se jen zahodilo. */
                    if (b951_n > 0) {
                        static char b9[10240];
                        int m = 0;
                        m += snprintf(b9 + m, sizeof(b9) - m,
                            "B951 casova rada rozjezdu LV (t = ms od startu LV) | B952 nobounce=%d\n",
                            (int)WEAK_READ(b952_nobounce));
                        for (int _k = 0; _k < b951_n && m < (int)sizeof(b9) - 150; _k++) {
                            m += snprintf(b9 + m, sizeof(b9) - m,
                                "B951_%02d: t=%d 6804=%x 184=%x 11394=%x 1a00c=%x | g144=%x g15c=%x g164=%x g184=%x g188=%x g1b0=%x | lvbuf=%x 3b054=%x"
                                " | 11ac8=%x 11acc=%x 11ad8=%x pc=%x idx=%x g1g7=%x\n",
                                _k, (int)b951_ms[_k],
                                (unsigned)b951_w[_k][0], (unsigned)b951_w[_k][1], (unsigned)b951_w[_k][2],
                                (unsigned)b951_w[_k][3], (unsigned)b951_w[_k][4], (unsigned)b951_w[_k][5],
                                (unsigned)b951_w[_k][6], (unsigned)b951_w[_k][7], (unsigned)b951_w[_k][8],
                                (unsigned)b951_w[_k][9],
                                (unsigned)b951_w[_k][10], (unsigned)b951_w[_k][11],
                                (unsigned)b951_w[_k][12], (unsigned)b951_w[_k][13],
                                (unsigned)b951_w[_k][14], (unsigned)b951_w[_k][15],
                                (unsigned)b951_w[_k][16], (unsigned)b951_w[_k][17]);
                        }
                        FILE *b9f = FIO_CreateFile("ML/LOGS/B951.TXT");
                        if (b9f) { FIO_WriteFile(b9f, b9, m); FIO_CloseFile(b9f); }
                    }
                    /* B953 — snímek přechodového stavu z RAM na kartu, teprve teď. */
                    if (b953_have == 1) {
                        FILE *tf = FIO_CreateFile("ML/LOGS/TRANS.gray");
                        if (tf) { FIO_WriteFile(tf, b953_buf, sizeof(b953_buf)); FIO_CloseFile(tf); }
                        {   /* B955 — registry ke KAŽDÉMU políčku filmu */
                            static char fl[1200];
                            int fn = snprintf(fl, sizeof(fl),
                                "B955 film prechodu: %d policek %dx%d luma pod sebou (strip %dx%d)\n",
                                (int)b955_n, B953_W, B953_H, B953_W, B953_H * B955_N);
                            for (int f = 0; f < b955_n && fn < (int)sizeof(fl) - 110; f++)
                                fn += snprintf(fl + fn, sizeof(fl) - fn,
                                    "F%02d t=%d 6804=%x 11394=%x 1a00c=%x 11ac8=%x 11acc=%x 3b054=%x g184188=%x idx=%x g15c164=%x\n",
                                    f, (int)b955_r[f][0], (unsigned)b955_r[f][1], (unsigned)b955_r[f][2],
                                    (unsigned)b955_r[f][3], (unsigned)b955_r[f][4], (unsigned)b955_r[f][5],
                                    (unsigned)b955_r[f][6], (unsigned)b955_r[f][7], (unsigned)b955_r[f][8],
                                    (unsigned)b955_r[f][9]);
                            FILE *ff = FIO_CreateFile("ML/LOGS/FILM.TXT");
                            if (ff) { FIO_WriteFile(ff, fl, fn); FIO_CloseFile(ff); }
                        }
                        static char tl[240];
                        int tn = snprintf(tl, sizeof(tl),
                            "B953: t=%d (1.=%d, n=%d) 11394=%x 1a00c=%x g184=%x g188=%x 3b054=%x"
                            " | 11ac8=%x 11acc=%x 11ad8=%x | %dx%d luma, UYVY 2:1\n",
                            (int)b953_ms, (int)b953_first_ms, (int)b953_cnt,
                            (unsigned)b953_11394, (unsigned)b953_1a00c, (unsigned)b953_g184,
                            (unsigned)b953_g188, (unsigned)b953_3b054,
                            (unsigned)b953_11ac8, (unsigned)b953_11acc, (unsigned)b953_11ad8,
                            B953_W, B953_H);
                        FILE *tm = FIO_CreateFile("ML/LOGS/TRANS.TXT");
                        if (tm) { FIO_WriteFile(tm, tl, tn); FIO_CloseFile(tm); }
                        b953_have = 2;
                    }
                }
            }
        }
        /* === B762 — HIV window deterministic hold (5 Hz corrective reassert) ===
         * Evening 2026-08-05: the list-path substitution (hivw arm=5) wins or
         * loses PER BOUNCE — the losing roll leaves native 0x525 in the window
         * (both R dumps ended 08184=0x525, so the rw interlock never opened),
         * while the morning run held 0x640 for 200+ s. C0F08184 is commit-once
         * per reconfigure (NOT the per-frame EEKO recompute dead class -> a slow
         * corrective rewrite CONVERGES instead of fighting). Same pattern as the
         * B96 E24 direct write below: EngDrvOut = Canon's own single-reg engio
         * path (shadow stays coherent), exact val-match 0x525 -> target, rewrite
         * only when reverted (counter = live revert detector). */
        {
            /* B971 — TÁŽ NÁPRAVA, ALE PRO x5. Běh B970: `hivw_arm=7` bylo armované a přesto
             * `08184 = 0x563` (nativní x5 okno) místo 961 (2401). Primární substituce je
             * value-match na engio batchi — když ten batch odejde dřív, než se stihne armovat
             * (a přesně to se při vstupu do x5 děje), je zapsaná hodnota nativní a nikdo ji
             * pak neopraví: korekční přepis B762 je totiž hradlovaný na `lv_dispsize == 1`,
             * takže v x5 nikdy neběží.
             * `C0F08184` je commit-once na rekonfiguraci (ne per-frame EEKO recompute), takže
             * pomalý korekční přepis KONVERGUJE, nepere se — přesně jak to dělá B762 v X1.
             * Píše se Canonovou vlastní single-reg engio cestou (EngDrvOut), aby zůstal
             * koherentní shadow, a jen když je tam přesně nativní x5 hodnota. */
            /* B981 — korekce kompozitorového okna (viz block comment u `g188_wr`) */
            if (WEAK_READ(b956_pay) && lv && lv_dispsize == 5
                && WEAK_READ(crop_preset_index) == 1
                && MEM(0x01E81A80 + 0x1b8) != 0) {
                /* B982 — shoda na 2402 byla moc úzká: běh B981 skončil s `V188=1146`, `H184=432`
                 * (a `wr=0`, tedy korekce nevystřelila). Okno se totiž mění podle stavu cesty —
                 * viděli jsme 478/1274, 478/2402 i 432/1146. Řídit se konkrétní hodnotou proto
                 * nejde; řídit se musí CÍLEM.
                 * Jednotky: `+0x184` vychází na H/4 (X1: 478 ≈ 1904/4), `+0x188` je V v řádcích
                 * (X1: 1274 = přesně výška náhledu). Pro náš výstup 1904x800 tedy 476 / 800.
                 * Strop 300 zápisů: kdyby to někdo držel zpátky, ať se z toho nestane nekonečná
                 * přetahovaná — `wr` u stropu je sama o sobě odpověď. */
                if (MEM(0x01E81A80 + 0x188) != 800 && g188_wr < 300) {
                    MEM(0x01E81A80 + 0x184) = 476;
                    MEM(0x01E81A80 + 0x188) = 800;
                    g188_wr++;
                    if (g188_wr > 2) g188_rv++;      /* > 2 = někdo to vrací zpět */
                }
            }
            int ha_x5 = WEAK_READ(hivw_arm);
            if (ha_x5 == 7 && lv && lv_dispsize == 5
                && WEAK_READ(crop_preset_index) == 1
                && shamem_read(0xC0F08184) == 0x563u) {
                EngDrvOut(0xC0F08184, (uint32_t)((2402 - 1) + WEAK_READ(bilal_recover)));
                w184_rewrites++;
            }
            int ha2 = WEAK_READ(hivw_arm);
            if (ha2 >= 5 && lv && lv_dispsize == 1
                && WEAK_READ(crop_preset_index) == 1) {
                uint32_t wtgt = (ha2 == 6) ? 2339 : 1600;
                if (shamem_read(0xC0F08184) == 0x525u) {
                    EngDrvOut(0xC0F08184, wtgt);
                    w184_rewrites++;
                }
                /* B768 — B767's 13068 EngDrvOut reassert REMOVED (write disabled).
                 * It fired 3x and got over-written back 3x by an UNKNOWN writer
                 * (neither hooked list walker nor the single-reg path carries the
                 * 0x0923077f commit) and the session ended in Err70 — an async
                 * count rewrite mid-stream races a writer we have not identified.
                 * 13068/26910/26918 are now in wtrace_regs => next armed session
                 * classifies the writer (src E/D/S + timing) BEFORE any new lever.
                 * Counter kept: counts ticks where the native form is present. */
                if (WEAK_READ(sel_arm) == 1 && WEAK_READ(rw_arm) >= 1
                    && shamem_read(0xC0F13068) == 0x0923077fu) {
                    c13_rewrites++;
                    /* B777 — BOUNDED corrective, re-enabling what B767 got wrong.
                     * B767's version was a free-running 5 Hz forcer with no applied
                     * gate: it fought an unknown writer on a pipeline that was not
                     * even in our configuration, and ended in Err70. Three limits
                     * make this one a different animal:
                     *   - it only runs once the whole set is provably applied
                     *     (v777_set_applied + PathDriveMode agreement), so the
                     *     "wrong pipeline" precondition of B767 cannot hold;
                     *   - ONE write per applied epoch (latch cleared when the set
                     *     goes away), so it can never enter a fight with a writer;
                     *   - it is a repair path, not the mechanism — the inline
                     *     chokepoint substitution stays primary.
                     * Purpose: if the TIER A gate turns out to be too early for the
                     * decoder commit, the set still completes in THIS test instead
                     * of costing another card swap to find out. */
                    static int c13_epoch_done = 0;
                    if (v777_set_applied() && v777_pdm_x1()) {
                        if (!c13_epoch_done) {
                            EngDrvOut(0xC0F13068, 0x0437077fu);
                            c13_epoch_done = 1;
                            v777_c13_fix++;
                        }
                    } else {
                        c13_epoch_done = 0;
                    }
                }
            }
        }
        /* === B776 — te2 display-mode REQUEST force (master level 3) ===
         * Full alive-vs-frozen diff (2026-08-06, tools/diff_dumps.py): with the
         * whole develop trio alive-form (13068/CH19/08578 all held) the remaining
         * delta is the X5-DISPLAY CLUSTER: EEKO state 0x01E8053C REQ@+0x28/APP@+0x2c
         * = 0x17 alive vs 0x07 frozen (bit 0x10), mi1/mi2 = (4,0) alive vs (1,4)
         * frozen -> te2 active entry 0x01E4D74C v=1080 vs 0x01E4CD54 v=1274.
         * Flow law: alive display reads 1080 == develop out 1080; frozen reads
         * 1274 > 1080 = stall. The morning-alive state was a TRANSITION RACE
         * artifact (sight ring has a ds=10 commit; today's X10 arc completed
         * cleanly to true X1 = not reproducible by zooming). Deterministic path:
         * write the REQUEST word and let EEKO derive the whole mode itself
         * (input-forcing, NOT output-forcing; MEM writes into this EEKO RAM
         * region are the proven B101 source-table class). Exact val-match 0x07,
         * corrective 5 Hz, gated on the full applied set. */
        /* B777 — gate unified with every other substitution (v777_set_applied +
         * PathDriveMode agreement) and a level-4 fallback added: if EEKO does not
         * follow the REQUEST word, drive the mode-index pair directly.
         * Level 3 = REQ only  -> tests whether REQ is an INPUT (EEKO derives the
         *   whole X5-display topology itself = Bilal's input-forcing class) or
         *   merely an OUTPUT mirror of EEKO's internal state.
         * Level 4 = REQ + mi1/mi2 -> only meaningful if 3 shows APP stuck at 0x07.
         *   mi1@+0x10 / mi2@+0x14 select the te2 entry (TBLBASE 0x01E4C52C +
         *   mi1*0x488 + mi2*0xe8); alive = (4,0) -> 0x01E4D74C v=1080, frozen =
         *   (1,4) -> 0x01E4CD54 v=1274. Flow law: 1080 == develop out = no stall.
         *   Data write into EEKO RAM = the proven B101 source-table class, NOT a
         *   code patch and NOT an output-forcing MMIO write. */
        {
            int fsl = WEAK_READ(fullset_arm);
            if (fsl >= 3 && lv && WEAK_READ(crop_preset_index) == 1
                && v777_set_applied() && v777_pdm_x1()) {
                req_last = MEM(0x01E8053C + 0x28);
                app_last = MEM(0x01E8053C + 0x2c);
                /* B786 — assert, don't val-match. Third time today the same trap:
                 * this waited for exactly 0x07, the B785 run came up with REQ=0x13
                 * (a third form, after 0x07 and 0x17) and the force never fired
                 * (req writes=0) while alive sits at 0x17. Same argument as g164 and
                 * the display geometry: under the applied gate 0x17 is the only value
                 * we ever want here and the word carries no other payload. */
                if (req_last != 0x17u) {
                    MEM(0x01E8053C + 0x28) = 0x17u;
                    req_writes++;
                }
                /* B777b — 2026-08-07 dump falsified the REQ hypothesis: REQ and APP
                 * both already read 0x17 in live X1 (and in X5/X10 too), while
                 * mi1/mi2 stayed (1,4) => 0x17 is the NORMAL value, not the alive
                 * marker, and the B775 diff attributed the display half to the
                 * wrong field. The real remaining stall is pure flow law:
                 * te2 active entry v = 1274 while develop now emits 1080. So the
                 * mode-index flip below is the actual lever, not a fallback. */
                /* B777c — the level-4 force NEVER RAN in the 2026-08-07 test
                 * (mi=5/0/0/0, writes=0): it val-matched mi1==1, but by the time the
                 * applied gate opened the pair already read (5,0). And that is itself
                 * the finding — m578=0 (83 writes) MOVED the index off the native
                 * (1,4) on its own, so the display half does follow the MARV display
                 * mode. It just overshot: (5,0) = entry 0x01E4DBD4 v=768 = full X5
                 * geometry, while develop emits 1080. Alive is (4,0) = 0x01E4D74C
                 * v=1080 = the hybrid in between. So mi1 has three known forms —
                 * 1 native X1, 5 full X5, 4 alive — and the force must accept both
                 * source forms while staying an exact match (B747 rule: never a
                 * range, only values we can name). */
                /* B777d — the 2026-08-07 level-4 run REACHED THE FULL ALIVE STATE:
                 * dump pt0001_004_R has mi=(4,0), active entry 0x01E4D74C v=1080,
                 * readwin 1600, window 1600, CH18 2339, E24, decoder 0x0437077f,
                 * CH19 0x0437 — every member of the recipe at once, and its preview
                 * buffer holds a clean, correctly scaled image. The very next dump
                 * (005) shows the state collapsed: mi1=6 -> entry 0x01E4E05C v=768,
                 * readwin back to 784, decoder back to native, and a blurred, noisy
                 * frame. So the recipe is right and the problem is that it does not
                 * HOLD: mi1 wanders 1 -> 5 -> 4 -> 6 and the {1,5} val-match could
                 * not catch the 6. mi1 is a small enumerated mode selector (1 X1,
                 * 4 alive, 5 X5, 6 seen as the third table entry in B103) and 4 is
                 * the only value we ever want while the set is applied, so holding
                 * it against ANY other value is not the "match a range" mistake of
                 * B747 — there is no unknown payload in this field to clobber. The
                 * known forms are still counted separately from surprises, so a new
                 * value shows up in the log instead of hiding behind the hold. */
                /* mi hold moved out of this block in B779 — see below. */
            } else if (fsl >= 3 && lv) {
                v777_blocked++;
            }
        }
        /* === B779 — mi hold on the LIGHT gate (the flap that kept losing it) =====
         * The B778 run matched the alive reference on every discriminator we track
         * (DELTA `........o|......`, g40/g114/g144/g15c all at the alive values,
         * mi=4/0/2/0, te2=d74c/0438) and was still frozen. The dump says why: inside
         * ONE dump pass, V_OV_TE2T_ACT reports mi=(4,0) while V739_SQF — which reads
         * the SAME word 0x01E8053C+0x10 — computes its base from (1,4). The index is
         * FLAPPING, and the two consumers sample it in different phases.
         * The morning ALIVE dump flaps too, but between 4 and 5 (te2 -> 0x01E4D74C
         * v=1080, LESRSZ -> 0x01E4DBD4 = the X5 entry, in 1152/768, ratios 45/32).
         * Both of those are X5-family. Ours flaps between 4 and 1, and 1 is the
         * X1 native entry (1904/1274, 1:1 bypass) — whichever consumer samples that
         * one configures itself for a geometry nothing else is producing.
         * => the goal was never "hold 4", it is "never let 1 stand". Our hold could
         * not do that because it sat behind the full applied gate, which is shut for
         * most of every second (blk counts thousands). Moved here, onto TIER A
         * (rec4 live + live PathDriveMode zoom), so it runs in the same windows the
         * decoder/CH18/CH19 substitutions already run in safely. mi is a data word
         * in EEKO RAM (B101 class), and 4 is a value the alive state itself used. */
        {
            if (WEAK_READ(fullset_arm) >= 4 && lv && WEAK_READ(crop_preset_index) == 1
                && v777_tier_a()) {
                uint32_t m1 = MEM(0x01E8053C + 0x10);
                uint32_t m2 = MEM(0x01E8053C + 0x14);
                /* B796 — 3-cestná mi hold logika:
                 * level >=8 = FORCE mi1=5 (X5 display entry (5,0)=45/32=alive geom;
                 *   develop drží nezávisle přes SSLT subst level 6). Test duality:
                 *   B795 test ukázal, že X5-nativ (5,0) je přesný cíl a v X1 armovaném
                 *   nám mi1 uvázne na 4 → LESRSZ (4,0) bypass. Force 5 = přímý test.
                 * level 7 = relax (nech 5 být, jinak →4). level <7 = přísný !=4→4. */
                int m_lvl = WEAK_READ(fullset_arm);
                uint32_t m_tgt = (m_lvl >= 8) ? 5u : 4u;
                int m_bad = (m_lvl >= 8) ? (m1 != 5u)
                          : (m_lvl >= 7) ? (m1 != 4u && m1 != 5u)
                          : (m1 != 4u);
                if (m_bad) {
                    if (m1 == 1u) mi_saw1++;
                    else if (m1 != 5u && m1 != 6u) mi_unknown = m1;
                    MEM(0x01E8053C + 0x10) = m_tgt;
                    mi_writes++;
                    if (mi_writes > 1) mi_reverts++;   /* had to re-assert = it drifted */
                }
                if (m2 != 0u) { MEM(0x01E8053C + 0x14) = 0u; mi_writes++; }
                if (m1 != mi_hist_last) {              /* drift pattern, readable off the card */
                    mi_hist = (mi_hist << 4) | (m1 & 0xF);
                    mi_hist_last = m1;
                }
            }
        }
        /* === B778 — X5 DISPLAY GEOMETRY in g_config (master level 5) ============
         * Full offline diff of the 2026-08-05 morning ALIVE dump
         * (old-20260805-085531/pt0001_011_R) against today's fully-held FROZEN state
         * (pt0002_006_R) — the first diff run with every previously known
         * discriminator already matching. On te2/mi/decoder/CH18/CH19/E24/window/
         * readwin/out the two states are IDENTICAL. What still differs is the
         * display-side geometry inside g_config itself:
         *      field    ALIVE            FROZEN
         *      +0x40    hi16 0x0480=1152 hi16 0x0770=1904   H
         *      +0x114   hi16 0x0031      hi16 0x0050        (H/V derived)
         *      +0x144        0x0300=768       0x04fa=1274   V
         *      +0x15c        0x0480=1152      0x0770=1904   H
         *      +0x44    0x0640=1600      0x0640  (same)     readwin  <- ours, keep
         *      +0x164   0x0438=1080      0x0438  (same)     out V    <- ours, keep
         * Corroborated all over the same dump: LESRSZ entry ran in=1152/768 with
         * ratios 45/32 off base 0x01E4DBD4 (the X5 source entry) instead of our
         * 1904/1274 1:1 bypass, and the VP struct carried 1620 instead of 1920.
         * => the morning state was never "X1 with a raised develop". It was the
         * X5 DISPLAY TOPOLOGY being fed by our raised X1 develop, which is also why
         * m578=0 (the X5 MARV display mode) was a required member all along. Holding
         * te2 mi=(4,0) alone cannot work: mi only selects the te2 entry, while the
         * geometry EEKO hands the display stage comes from these g_config fields.
         * Direction is flow-safe: we LOWER the consumer demand (V 1274 -> 768), the
         * opposite of the gcfg164 raise that hit the YUV wall with Err70. Same
         * mechanism as the readwin/out dest writes that are holding right now
         * (B748/B749/B751-754), exact val-match, applied-gated, 5 Hz corrective. */
        {
            int fsl5 = WEAK_READ(fullset_arm);
            if (fsl5 >= 5 && lv && WEAK_READ(crop_preset_index) == 1
                && v777_set_applied() && v777_pdm_x1()) {
                v780_assert_disp_geom();
                if (fsl5 >= 9) v797_comp_assert();   /* B797 compositor pole na alive */
            }
        }
        /* === B784 — AUTO-DUMP the applied state ================================
         * Four runs in a row now, the BBOX has shown the set fully applied while
         * every .log on the card came from the UNARMED phase (V750_GS g164=0x4fa,
         * V_OV_SEL_S arm=0): the manual dump trigger always lands before arming,
         * so we have the 16 discriminators from BBOX but never the ~1200 V-lines a
         * diff needs. That is why the last three "what else differs?" questions
         * could not be answered — not because the data is hidden, but because the
         * snapshot is taken at the wrong moment.
         * The diff-against-alive method has cracked this twice (X5 display topology,
         * then the g_config geometry), so getting one dump from inside the applied
         * state is worth more than another lever. Fire it ourselves, 3 s after the
         * state stabilises, once per applied epoch. Reason 'R' deliberately: the
         * writer only bypasses pt_write_allowed for lv && 'R', and we are in LV. */
        {
            static int app_ticks = 0, app_dumped = 0;
            if (WEAK_READ(fullset_arm) >= 1 && lv
                && v777_set_applied() && v777_pdm_x1()) {
                if (app_ticks < 1000) app_ticks++;
                if (app_ticks >= 15 && !app_dumped) {   /* ~3 s at 5 Hz */
                    app_dumped = 1;
                    pt_tq_push('A', 0);   /* B795: 'A' = AUTO-dump (odliš od ručního 'R'; user request) */
                }
            } else {
                app_ticks = 0;
                app_dumped = 0;                          /* re-arm for the next epoch */
            }
            /* B804 — snapshot fp_hits při přechodu na force (level>=8) */
            static int fp_fs_prev = 0;
            int fp_fsl = WEAK_READ(fullset_arm);
            if (fp_fsl >= 8 && fp_fs_prev < 8) fp_at_arm = fp_hits;
            fp_fs_prev = fp_fsl;
            /* === B805 (2026-08-15, user nápad) — STALL-TRIGGERED AUTO-DUMP ========
             * Modul sám zachytí okamžik smrti frame triggeru: armed + běžel (fparm>20)
             * + fp_hits se nezvýšil ~2s (10 ticků @5Hz) → trigger právě umřel → auto
             * dump 'A' PŘESNĚ ve freeze okamžiku. User jen armuje + čeká, dump se pořídí
             * sám. Rychlejší+spolehlivější testy (žádné ruční odpočítávání). */
            static uint32_t fp_prev_idle = 0;
            static int fp_still = 0, stall_dumped = 0;
            if (fp_fsl >= 8 && lv && fp_at_arm && (fp_hits - fp_at_arm) > 20u) {
                if (fp_hits == fp_prev_idle) {
                    if (fp_still < 1000) fp_still++;
                } else { fp_still = 0; stall_dumped = 0; }
                if (fp_still >= 10 && !stall_dumped) {   /* ~2s bez nového develop framu = trigger mrtvý */
                    stall_dumped = 1;
                    pt_tq_push('A', 0);                  /* dump v okamžiku trigger death */
                }
            } else {
                fp_still = 0; stall_dumped = 0;
            }
            fp_prev_idle = fp_hits;
        }
        /* BUILD 96 — E24 direct write (crop_rec menu arm=2). C0F26808 is programmed
         * ONCE at LV init (constant across every dump; no per-frame recompute writer
         * -> not the EEKO output-forcing dead class) and the StartPreproPath siblings
         * never re-run on zoom-bounce/menu-reinit in movie (B95d hits=0/0/0). So
         * substitute directly via Canon EngDrvOut (0xFF290C80) = same engio path,
         * shadow stays coherent. Rewrite only if reverted (revert counter = live
         * clobber detector); restore LV native 0x01bd2c78 once on disarm. */
        {
            if (WEAK_READ(e24_arm) == 2 && lv && WEAK_READ(crop_preset_index) == 1
                && lv_dispsize == 1) {
                uint32_t cur = shamem_read(0xC0F26808);
                e24_dw_last = cur;
                if (cur != 0x4188F800u) {
                    if (e24_dw_writes) e24_dw_reverts++;
                    EngDrvOut(0xC0F26808, 0x4188F800u);
                    e24_dw_writes++;
                }
            } else if (e24_dw_writes) {        /* disarm -> restore LV native once */
                EngDrvOut(0xC0F26808, 0x01bd2c78u);
                e24_dw_last = shamem_read(0xC0F26808);
                e24_dw_writes = 0;
            }
        }
        if (!lv) continue;
        if (WEAK_READ(crop_preset_index) != 1) continue;

        int ds = lv_dispsize;
        int slot;
        if      (ds == 1)  slot = 0;
        else if (ds == 5)  slot = 1;
        else if (ds == 10) slot = 2;
        else continue;

        v251_last_ds = ds;

        /* (1) g_config @ 0x01E81A80 — fn_12d2c batch writer source */
        uint32_t cnt_raw = MEM(V251_GCFG_BASE + V251_GCFG_COUNT);
        v251_count_raw_last = cnt_raw;
        uint32_t cnt = cnt_raw;
        if (cnt > V251_MAX_CH) cnt = V251_MAX_CH;  /* clamp untrusted RAM */

        for (uint32_t i = 0; i < cnt; i++) {
            v251_groupA[slot][i] = MEM(V251_GCFG_BASE + V251_GCFG_GA_OFS + i * V251_GCFG_STRIDE);
            v251_groupB[slot][i] = MEM(V251_GCFG_BASE + V251_GCFG_GB_OFS + i * V251_GCFG_STRIDE);
        }
        v251_count[slot] = cnt;

        /* (1b) FULL g_config descriptor [0x00..0x1F0] — the IPC payload the EEKO computes all stages from */
        for (uint32_t i = 0; i < V251_GCFG_HDR_DW; i++)
            v251_gcfg_full[slot][i] = MEM(V251_GCFG_BASE + i * 4);

        /* (1c) Preview_Control computed OUTPUTS + ratio table (2026-06-01 input->output V map) */
        for (uint32_t i = 0; i < V251_PCTRL_DW; i++)
            v251_pctrl[slot][i] = MEM(V251_PCTRL_BASE + i * 4);
        for (uint32_t i = 0; i < V251_RATIO_DW; i++)
            v251_ratio[slot][i] = MEM(V251_RATIO_BASE + i * 4);

        /* (2) state struct @ 0x01E8053C — fn_188b8 swap orchestrator state.
         *     Per v249 baseline: mi1@+0x10, mi2@+0x14, dyn@+0x90.
         *     Build 3 swap pair X1=0/1 vs X5/X10=1/0 needs cross-check vs dyn. */
        for (uint32_t i = 0; i < V251_STATE_DWORDS; i++) {
            v251_state[slot][i]  = MEM(V251_STATE_BASE  + i * 4);
            v251_state2[slot][i] = MEM(V251_STATE2_BASE + i * 4);
        }

        v251_seen[slot]  = 1;
        v251_captures++;

        /* BUILD 78 — RSZP settled X1 snapshot: after the camera SITS in X1 for
         * >= 10 ticks (~2 s, past any bounce transient), capture the settled
         * pipeline state once per X1 visit. Overwrites each visit -> the dump
         * shows the LAST settled X1 state even if dumped later from X5/X10. */
        if (ds == 1) {
            rszp_streak++;
            if (rszp_streak == 10) {
                rszp[0] = MEM(0x01E81A80);         /* g_config[0] mode idx */
                rszp[1] = MEM(0x01E81A84);         /* g_config[1] quad gate */
                rszp[2] = MEM(0x01E81CA8);         /* work[0xe] scaledV */
                rszp[3] = MEM(0x01E81C94);         /* work[9] croppedV */
                uint32_t bp = MEM(0x01E02AD0);
                if (bp >= 0x01000000 && bp < 0xC0000000) {
                    uint32_t b = MEM(bp);
                    if (b >= 0x01000000 && b < 0xC0000000) {
                        rszp[4] = MEM(b + 0x11394);
                        rszp[5] = MEM(b + 0x1A00C);
                        rszp[6] = MEM(b + 0x11114);
                        rszp[7] = MEM(b + 0x11548);
                    }
                }
                rszp_seen++;
            }
        } else {
            rszp_streak = 0;
        }
    }
}

/* === v235 (2026-05-12) — Multi-mode LV geometry + MMIO sampler (PASSIVE).
 * Captures per-LV-mode (x1, x5, x10) snapshots of:
 *   - 23-word geometry @ MEM(0x00056910) (= uRam00344e08 dest, FUN_00508dfc input)
 *   - 8-word secondary head @ MEM(0x000567C8) (= iRam00344da4 dest)
 *   - 12× C0F42xxx MMIO (FUN_00508dfc output set)
 *   - 16× C0F38xxx MMIO (FUN_0068df68 output set)
 * Reference: project_42xxx_lv_path_caller_chain_2026_05_12,
 *            project_38xxx_lv_field_mapping_2026_05_12.
 * Gate on v235_enable (CONFIG_INT, default 0). When 0, sampler is no-op and
 * emit lines show empty/zero. When 1, captures on first observation of each
 * mode, refreshes on mode change. No writes. */
extern volatile int __attribute__((weak)) v235_enable;
#define V235_NUM_MODES 3
#define V235_GEO_W     23
#define V235_SEC_W     8
#define V235_42_N      39    /* expanded 2026-05-14 — 4 ICU writers full coverage */
#define V235_38_N      24    /* 16 known + 8 untraced (Phase 4a ext 2026-05-16) */
#define V235_EEKO_N    3     /* EEKO preview pipeline regs */
static volatile uint32_t v235_seen[V235_NUM_MODES];
static volatile uint32_t v235_geo[V235_NUM_MODES][V235_GEO_W];
static volatile uint32_t v235_sec[V235_NUM_MODES][V235_SEC_W];
static volatile uint32_t v235_42 [V235_NUM_MODES][V235_42_N];
static volatile uint32_t v235_38 [V235_NUM_MODES][V235_38_N];
static volatile uint32_t v235_eeko[V235_NUM_MODES][V235_EEKO_N];
static volatile int      v235_ts_ms[V235_NUM_MODES];    /* ms since arm at capture */
static volatile int      v235_last_mode = -1;

/* === BILAL-TIMING RECON (2026-06-02) — scan-period / V-blank / V_total ========
 * Bilal-EOSM workflow (wvesvdr9j) result: his ENGIO_WRITE hook (= 5D3 FUN_00290F98
 * @0xFF290F98, byte-identical) forces TimerA/TimerB scan-timing AND scaler in ONE
 * batch; the project only ever ported his SCALER half (v218/241/256/257), NEVER the
 * TIMING half (= the "full package" gap the user flagged). EEKO recomputes preview
 * GEOMETRY from g_config but does NOT re-derive sensor scan-PERIOD → this family is
 * upstream-of-EEKO + the documented tear-wall root (extra desqueezed lines need
 * V-period to scan out). Registers verbatim from Bilal crop_rec.c reg_override_fps
 * (L1439-1494, TimerA/TimerB) + reg_override_HEAD34 (L1410-1426, HEAD3/4 YRES).
 * shamem_read = engio shadow = last value FUN_00290F98 batch wrote. PURE RECON. */
static const uint32_t tmg_addrs[] = {
    0xC0F06008, 0xC0F0600C, 0xC0F06010,   /* TimerA packed/line scan-period */
    0xC0F06014,                            /* TimerB — vertical/frame period (V_total key) */
    0xC0F06824, 0xC0F06828, 0xC0F0682C, 0xC0F06830,  /* TimerA cluster */
    0xC0F06804,                            /* RAW geometry (RAW_V<<16)|RAW_H */
    0xC0F0713C, 0xC0F07150,                /* HEAD3/4 (RAW vertical resolution, YRES) */
};
#define TMG_N (sizeof(tmg_addrs)/sizeof(tmg_addrs[0]))
static volatile uint32_t v_tmg[3][TMG_N] = {{0}};
static volatile uint32_t v_tmg_seen[3]   = {0,0,0};

/* YTV state sampler (BUILD 12) — EekoYuvToVram state @*(0xFF693948) is ZEROED between
 * conversions; sample every vsync + keep last NON-ZERO = the completion target/count
 * during an active conversion. tgt54=rows EEKO waits for, cnt74=segment count. */
static volatile uint32_t ytv_tgt54 = 0, ytv_cnt74 = 0, ytv_accum = 0, ytv_tbl = 0, ytv_ed48 = 0;
static volatile uint32_t ytv_seen = 0, ytv_last_ptr = 0;
static volatile uint8_t  v235_armed     = 0;       /* 0=idle, 1=arming window active */
static volatile int      v235_arm_t0    = 0;       /* arm start in ms */
#define V235_ARM_MS 15000                          /* 15s capture window */
/* v235_42_addrs — full 39-reg coverage of ICU 42xxx writers in LV pipeline:
 *   FUN_00508dfc (12, hooked by v236): 42010, 14, 18, 40, 44, 48, 4C, 50, 60, 64, 194, 198
 *   FUN_00507c24 (7):                  42070, F0, 124, 204, 240, 260, 2A0
 *   FUN_00509088 (10):                 42108, 114, 128, 12C, 144, 148, 14C, 150, 158, 164
 *   FUN_005089cc (10):                 42020, 24, 28, 2C, 30, 34, 730, 734, 738, 73C
 * Per [[project-42xxx-full-writers-map-2026-05-14]]. Sorted ascending. */
static const uint32_t v235_42_addrs[V235_42_N] = {
    0xC0F42010, 0xC0F42014, 0xC0F42018, 0xC0F42020,
    0xC0F42024, 0xC0F42028, 0xC0F4202C, 0xC0F42030,
    0xC0F42034, 0xC0F42040, 0xC0F42044, 0xC0F42048,
    0xC0F4204C, 0xC0F42050, 0xC0F42060, 0xC0F42064,
    0xC0F42070, 0xC0F420F0, 0xC0F42108, 0xC0F42114,
    0xC0F42124, 0xC0F42128, 0xC0F4212C, 0xC0F42144,
    0xC0F42148, 0xC0F4214C, 0xC0F42150, 0xC0F42158,
    0xC0F42164, 0xC0F42194, 0xC0F42198, 0xC0F42204,
    0xC0F42240, 0xC0F42260, 0xC0F422A0, 0xC0F42730,
    0xC0F42734, 0xC0F42738, 0xC0F4273C,
};
static const uint32_t v235_38_addrs[V235_38_N] = {
    0xC0F38064, 0xC0F38068, 0xC0F3806C, 0xC0F38070,
    0xC0F38074, 0xC0F38078, 0xC0F3807C, 0xC0F38080,
    0xC0F38084, 0xC0F38088, 0xC0F3808C, 0xC0F38090,
    0xC0F38094, 0xC0F380A0, 0xC0F380A4, 0xC0F38864,
    /* Phase 4a ext 2026-05-16 — FUN_0068deb0 post-hook + FUN_0068df68 packed flags */
    0xC0F38020, 0xC0F38024, 0xC0F38028, 0xC0F3802C,
    0xC0F383D0, 0xC0F383D4, 0xC0F383D8, 0xC0F383DC,
};
/* EEKO preview pipeline regs — non-ICU writer path (writes via EEKO core).
 * shamem_read reflects last seen value since shadow shared across cores. */
static const uint32_t v235_eeko_addrs[V235_EEKO_N] = {
    0xC0F11354, 0xC0F11394, 0xC0F1A00C,
};

/* === v236 (2026-05-12) — FUN_00508dfc input hook (42xxx geometry override).
 *
 * patch_hook_function na 0xFF508DFC entry. Když Canon volá FUN_00508dfc se
 * staged geometry pointer (uRam00344e08 = 0x00056910), náš hook modifikuje
 * ptr[8] (padded_H) a ptr[15] (padded_H repeat). Canon pak píše 12× C0F42xxx
 * koherentně s naším padded_H_stretched.
 *
 * Modes:
 *   0 = OFF — hook fires but does nothing
 *   1 = LOG — hook reads ptr[8], logs, no write
 *   2 = PATCH — hook writes stretched padded_H, no V change
 *
 * Stretch factor: bilal_h_stretch slider (sdílený s v230 / v218 / v219).
 * 100 = no-op even when mode=2. 130 = +30% desqueeze H. 150 = 1.5× anam.
 *
 * Pre-flight method check: project_42xxx_lv_path_caller_chain_2026_05_12,
 * project_42xxx_writer_full_2026_05_12. */
extern volatile int __attribute__((weak)) v236_mode;
static volatile int      v236_hook_hits     = 0;
static volatile int      v236_install_ret   = -1;
static volatile uint32_t v236_last_ptr      = 0;
static volatile uint32_t v236_last_caller   = 0;
static volatile int      v236_patches       = 0;   /* mode=2 write count */
static volatile int      v236_skips_pct100  = 0;   /* mode=2 but bilal=100 → no-op */
/* Per-LV-mode storage (0=x1, 1=x5, 2=x10) — avoid race condition kde
 * dump emise zachytí jen LAST mode entered. Each slot = native + target. */
static volatile uint32_t v236_native_8[3];         /* native padded_H per slot */
static volatile uint32_t v236_native_9[3];         /* native padded_V per slot */
static volatile uint32_t v236_target_8[3];         /* target padded_H (mode=2 only) */
static volatile uint32_t v236_hits_slot[3];        /* per-slot hit count */

/* === v237 (2026-05-12) — FUN_0068df68 input hook (38xxx geometry override).
 *
 * Hook 0xFF68DF68 entry. R0 = auStack_100 (63-word stack buffer built by
 * FUN_0050a688). Modify H-related slots → all 16 C0F38xxx writes use
 * stretched H coherently. Fires BEFORE v236 (FUN_0068df68 called před
 * FUN_00508dfc v FUN_00344BD0). Stretches by bilal_h_stretch slider — same
 * source jako v236, so 38xxx + 42xxx end up coherent.
 *
 * H-slot list from [[project-38xxx-lv-field-mapping-2026-05-12]]:
 * {0x25, 0x2A, 0x2B, 0x2C, 0x2F, 0x30, 0x3B, 0x3C, 0x3D, 0x3E}.
 *
 * native_H_pad read from MEM(0x00056910)[8] (42xxx buffer, freshly memcpy'd
 * by FUN_00344BD0 just before FUN_0068df68 fires; untouched by FUN_00508dfc
 * yet, so it's the native value for current mode).
 *
 * Modes: 0=OFF, 1=LOG only, 2=PATCH (apply delta to H slots). */
extern volatile int __attribute__((weak)) v237_mode;
static volatile int      v237_hook_hits     = 0;
static volatile int      v237_install_ret   = -1;
static volatile uint32_t v237_last_ptr      = 0;
static volatile uint32_t v237_last_caller   = 0;
static volatile int      v237_patches       = 0;
static volatile int      v237_skips         = 0;
static volatile int      v237_pdm_skips     = 0;    /* PATCH suppressed by PDM zoom!=5 */
static volatile uint32_t v237_native_H[3];          /* native padded_H per slot */
static volatile uint32_t v237_target_H[3];          /* target padded_H */
static volatile uint32_t v237_hits_slot[3];
static volatile int      v237_fields_patched[3];   /* count of slots actually changed */
static const int v237_h_slots[] = {
    0x25, 0x2A, 0x2B, 0x2C, 0x2F, 0x30, 0x3B, 0x3C, 0x3D, 0x3E
};
#define V237_H_SLOTS_N (sizeof(v237_h_slots) / sizeof(v237_h_slots[0]))

/* === v238 (2026-05-14) — Bilal-style EARLY hook FUN_00344BD0 entry.
 *
 * Substituuje regs[2] (= R2 = param_3 = geometry source ptr) PŘED memcpy do
 * uRam00344e08. Canon's body pak memcpys z NAŠÍ stretched geometry → všechny
 * downstream functions (incl. case buffer alloc) vidí stretched padded_H →
 * coherent override bez DMA overrun.
 *
 * Bilal equivalent na EOSM = Shift_x5_LCD ROM patch (timing před buffer alloc).
 * Na 5D3 ekvivalent = RAM substitute hook (ROM neumíme přepsat).
 *
 * Scope: pouze X5 mode (DAT_0049453c = ROM 0xFF960060). X1 RAM-resolved
 * (iRam00491a2c) — defer next iteration.
 *
 * Modes:
 *   0 = OFF — hook fires but passthrough
 *   1 = LOG — hook reads regs[2], logs match/no-match
 *   2 = PATCH — substitute regs[2] = v238_x5_geom RAM struct
 *
 * Stretch source: bilal_h_stretch slider (sdílený s v236/v237/v230). */
#define V238_LVX5_GEOM_ROM 0xFF960060u  /* DAT_0049453c value = LVx5 ROM static */
#define V238_GEOM_WORDS    23           /* 0x5C bytes / 4 = 23 uint32 */
extern volatile int __attribute__((weak)) v238_mode;
static volatile int      v238_hook_hits     = 0;
static volatile int      v238_install_ret   = -1;
static volatile uint32_t v238_last_r2       = 0;
static volatile int      v238_subst_count   = 0;
static volatile int      v238_passthru_count = 0;
static volatile int      v238_last_pct      = 0;
static volatile uint32_t v238_target_H      = 0;
static volatile uint32_t v238_x5_geom[V238_GEOM_WORDS] __attribute__((aligned(4)));
static volatile int      v238_geom_inited   = 0;

/* === BUILD 51 (2026-06-09) — PASSIVE SSLT READ-geometry recon @ FUN_00344BD0 ==
 * RECON-1 follow-up [[project_recon1_sslt_lever_synthesis_2026_06_09]]: develop/SSLT
 * runs ~1:1 on a ~1318 top-window (SSDEV 1318/1288, te2 1:1) so the 0x41 develop
 * intermediate is PRE-CROPPED; full FOV (2339/2399) lives only in the capture EDMAC
 * (CH04/CH19). DECISIVE missing datum = the SSLT geometry SOURCE that FUN_00344BD0
 * processes: does it configure a FULL-FOV read (>=2339, downscalable 2:1) or already-
 * cropped (~1318)? FUN_00344bd0(r0=master cfg, r2=geom src). v238 hook re-purposed
 * PASSIVE: dump r0/r2 + their descriptor words per dispsize. PURE READ, no MMIO write
 * => cannot freeze; worst case install ret!=0 (no data, no crash). Decode from camera
 * data: any word ~0x923/0x94a/0x95f (2339/2378/2399) in the source desc => SSLT reads
 * full FOV => fix at SSLT (downscale). All <=0x526 (1318) => crop is upstream of SSLT. */
#define V238_RD_W2  23   /* r2 geom-source words (= V238_GEOM_WORDS, 0x5c) */
#define V238_RD_W0  32   /* r0 master-cfg words (0x11c/4=71; first 32 cover geom) */
static volatile uint32_t v238_rd_r0[3]             = {0,0,0};
static volatile uint32_t v238_rd_r2[3]             = {0,0,0};
static volatile uint32_t v238_rd_d2[3][V238_RD_W2] = {{0}};
static volatile uint32_t v238_rd_d0[3][V238_RD_W0] = {{0}};
static volatile uint8_t  v238_rd_ds[3]             = {0,0,0};
static volatile uint32_t v238_rd_hits             = 0;
static int b3_slot_for(int ds);  /* fwd decl — definition in the B3 block below */

/* === v239 (2026-05-16) — Bilal-style SOURCE hook FUN_0050a688 entry.
 *
 * Modifies auStack_240 (= param_1, 160 B, 40 words) BEFORE FUN_0050a688 reads
 * H fields. Stretches param_1[9], [10], [0x13] proportionally. Downstream:
 *
 *  - param_1[9]/[10] → auStack_100 slots [0x25,0x2A,0x2B,0x2C,0x3D,0x3E]
 *                      = C0F38070,38078,3807C,380A4 — luma H stride
 *  - param_1[0x13]   → auStack_100 slots [0xA] (=C0F383D4 low)
 *                      + [0xE] together with [10] (=C0F383DC low)
 *                      = chroma plane stride (Ghidra: param_2[0x13] =
 *                        param_1[10] + DAT_0050add4[mode*4+0x84/4] in
 *                        FUN_0050aafc → encodes UV stride raw).
 *
 * Per [[project-fun-0068df68-full-writer-set-2026-05-16]] Stage 5G empirical:
 * C0F383D4/383DC stale post-v237+v238 → green stripes. v239 patches source
 * so ALL H slots vč. chroma jsou coherent (replaces v237 patches).
 *
 * PDM zoom == 5 gate (Bilal Shift_x5 equivalent timing).
 *
 * Hook 0xFF50A688 entry, prologue 0xe92d4ff8 (STMFD SP!,{R3-R11,LR}, ARM). */
extern volatile int __attribute__((weak)) v239_mode;
/* v240 — consolidated Bilal-style hybrid (2026-05-17). Master flag driving
 * BOTH v239 source-stretch (FUN_0050a688) AND v237 force-zero of slots
 * [0x3B][0x3C] @ FUN_0068df68 (Stage 6B noise source). Single user toggle. */
extern volatile int __attribute__((weak)) v240_mode;
extern volatile int __attribute__((weak)) v241_mode;
extern volatile int __attribute__((weak)) v241_writes;
extern volatile int __attribute__((weak)) v241_skips;
extern volatile int __attribute__((weak)) v241_last_h;
extern volatile int __attribute__((weak)) v241_last_v;
static volatile int      v240_v237_zeroes   = 0;  /* count of force-zero patches via v237 path */
static volatile int      v240_v239_stretch  = 0;  /* count of source-stretch patches via v239 path */
static volatile int      v240_pdm_skips     = 0;
static volatile uint32_t v240_last_3b_native = 0;
static volatile uint32_t v240_last_3c_native = 0;
static volatile uint32_t v240_last_0e_pre   = 0;  /* p[0xE] post-FUN_0050a688, pre-restore */
static volatile uint32_t v240_last_0f_pre   = 0;
static volatile int      v240_chroma_restores = 0;
/* X5 native chroma stride values for C0F383DC = p[0xE] | p[0xF]<<16.
 * Source: project_fun_0068df68_full_writer_set_2026_05_16 + SESSION_SAVE_2026_05_16
 * empirical Stage 5F native baseline table (X5 native = 0x0520 038C, X10 identical). */
#define V240_X5_NATIVE_0E  0x038Cu
#define V240_X5_NATIVE_0F  0x0520u
static volatile int      v239_hook_hits     = 0;
static volatile int      v239_install_ret   = -1;
static volatile uint32_t v239_last_p1       = 0;
static volatile uint32_t v239_last_caller   = 0;
static volatile int      v239_patches       = 0;
static volatile int      v239_skips         = 0;
static volatile int      v239_pdm_skips     = 0;
static volatile uint32_t v239_native[2][3];   /* [slot 0=X1, 1=X5][9,10,0x13] */
static volatile uint32_t v239_target[2][3];
static volatile uint32_t v239_hits_slot[2];

/* === v243 (2026-05-17) — LVGMT VRAM path sampler (PASSIVE, always-on). ===
 *
 * Hook FUN_0016F844 = gmtUpdateAvailableArea @ 0xFF16F844 (ARM).
 * Prologue e92d4010 (STMFD SP!,{R4,LR}).
 *
 * Per [[project-lvgmt-vrampath-2026-05-17]] this fn submits LV_VRAMPATH_PARAM_T
 * (0x7C bytes @ param_1+0x61C) to downstream VRAM compositor. KEY field =
 * VisibleParam 6×u32 @ +0x64c controlling LCD visible area dimensions.
 *
 * Captures per-LV-mode slot (lv_dispsize): X1=0, X5=1, X10=2. Overwritten
 * every call — last value per mode shown in dump output.
 *
 * NO CONFIG gate — always captures when hook installed. Per user "kazde
 * uprdnuti" (see every event). Hits counter tracks total fires regardless. */
#define V243_NUM_SLOTS  3
static volatile int      v243_install_ret = -1;
static volatile int      v243_hook_hits   = 0;
static volatile uint32_t v243_last_p1     = 0;
static volatile uint32_t v243_last_caller = 0;
static volatile int      v243_last_slot   = -1;
static volatile uint32_t v243_seen   [V243_NUM_SLOTS];
static volatile uint32_t v243_state  [V243_NUM_SLOTS];          /* +0x4fc state machine */
static volatile uint32_t v243_flags  [V243_NUM_SLOTS][4];       /* +0x110, +0xad4, +0xb84, +0xe0 */
static volatile uint32_t v243_avail  [V243_NUM_SLOTS][6];       /* +0x634..+0x648 AvailableParam */
static volatile uint32_t v243_visible[V243_NUM_SLOTS][6];       /* +0x64c..+0x660 VisibleParam ★ */
static volatile uint32_t v243_outfl  [V243_NUM_SLOTS][3];       /* +0x66c, +0x670, +0x674 */
static volatile uint32_t v243_caller [V243_NUM_SLOTS];
static volatile int32_t  v243_ts_ms  [V243_NUM_SLOTS];
/* Path B extension (2026-05-17): full 0x7C packet @ +0x61c (31 u32) + live
 * ICU snap per call. Goal: locate hidden source-V awareness field
 * (1278 native vs 2340 1x3 stretched) for primary scaling lever. */
#define V243_PACKET_W  31    /* 0x7C / 4 = 31 u32 covering +0x61c..+0x697 */
static volatile uint32_t v243_packet [V243_NUM_SLOTS][V243_PACKET_W];
static volatile uint32_t v243_icu_38070[V243_NUM_SLOTS];        /* live C0F38070 at hook */
static volatile uint32_t v243_icu_42014[V243_NUM_SLOTS];        /* live C0F42014 */
static volatile uint32_t v243_marv_30 [V243_NUM_SLOTS];          /* live C0F08030 */

/* === v244 (2026-05-17 PM7) — LVGMT active override extension of v243 hook.
 *
 * Re-uses v243 install on FUN_0016F844 entry (single hook fn, no double-patch).
 * After passive sample, modifies param_1+0x628 (P0[3] CROP_H) and
 * param_1+0x630 (P0[5] TARGET_H) BEFORE Canon submits LV_VRAMPATH_PARAM_T
 * via thunk_FUN_001237cc.
 *
 * P0[3]/P0[5] are at +0x628/+0x630 which is OUTSIDE the func_0x0101c364
 * copy ranges (+0x634/+0x64c get overwritten by local→struct copies, but
 * +0x628/+0x630 are not touched). Override at entry → propagates to submit.
 *
 * Empirical native P0 (pt0002_007_R 2026-05-17 14:09, 1x3 binning ON):
 *   X1: P0[3]=1536 CROP_H, P0[5]=768 TARGET_H (ratio 2:1)
 *   X5: P0[3]=1728, P0[5]=384
 *   X10: P0[3]=1536, P0[5]=768
 *
 * Mismatch: ICU real V=791 (3× binning) vs P0[3]=1536 = 2× overrun.
 *
 * Modes:
 *   0 = OFF (passive sampler only)
 *   1 = LOG (count would-fire, no write)
 *   2 = PATCH_A (match real ICU: P0[3]=791, P0[5]=263, ratio 3:1 = anamorphic)
 *   3 = PATCH_B (anamorphic full: P0[3]=2340, P0[5]=780, ratio 3:1)
 *
 * Gate: crop_preset_index == 1 (1x3) && lv_dispsize == 1 (X1 only).
 *
 * Per [[pipeline-master-5d3]] + [[project-lvgmt-vrampath-2026-05-17]].
 * Risk: invalid P0 may cause downstream freeze. v246 PATCH=0x4FE (MARV)
 * is independent and should remain active. */
extern volatile int __attribute__((weak)) v244_mode;
static volatile int      v244_patches  = 0;
static volatile int      v244_skips    = 0;
static volatile uint32_t v244_p3_native = 0;   /* last seen native P0[3] */
static volatile uint32_t v244_p5_native = 0;   /* last seen native P0[5] */
static volatile uint32_t v244_p3_written= 0;   /* last value we wrote */
static volatile uint32_t v244_p5_written= 0;

/* === v246: LVx1_StartPreproPath V-size override hook ===
 *
 * Hook ROM 0xFF491988 = CMP r5, #0x4000 inside FUN_00491720 V-clamp block.
 * Original instruction word: 0xE3550901.
 *
 * By this PC, r5 is already loaded (LDR r5, [r4, #0x20] at 0xFF491980 →
 * r5 = param_1[8] = V size). We override regs[5] before relocated CMP fires,
 * so V-clamp logic + downstream MMIO writes process our value.
 *
 * Effect: C0F08030 (MARV V SIZE MMIO @ end of V-clamp block, EngDrvOut call
 * at 0xFF4919C4) receives our substituted V → pipeline reads sensor-actual
 * row count → bottom-garbage eliminated.
 *
 * Gate: crop_preset_index == 1 (1x3) && lv_dispsize == 1 (X1 zoom).
 * Modes: 0=OFF, 1=LOG (sample only), 2=PATCH (override).
 * Target V (PATCH mode): 0x924 = 2340 (sensor 1x3 binned output rows).
 *
 * See [[project-lvx1-hiv-hook-target-2026-05-17]] for full ROM analysis. */
extern volatile int __attribute__((weak)) v246_mode;
static volatile int      v246_install_ret = -1;
static volatile int      v246_hook_hits   = 0;
static volatile int      v246_writes      = 0;
static volatile int      v246_skips       = 0;
static volatile uint32_t v246_native_v    = 0;
static volatile uint32_t v246_mmio_pre    = 0;   /* C0F08030 at hook entry */
static volatile uint32_t v246_last_caller = 0;

/* === v247 (2026-05-17) — MARV write tracer (Phase 3 frequency+order). ===
 *
 * Hook _EngDrvOut entry @ 0xFF290C80 — Canon single-reg writer chokepoint.
 * Sig: void _EngDrvOut(uint32_t reg, uint32_t val); r0=reg, r1=val.
 * Ghidra ROM disasm: first instr is `str r1, [r0, #0]` (shadow write),
 * word = 0xe5801000. Function inlined (no STMDB prologue) — patch the
 * single instr (same approach as v246 mid-body CMP hook).
 *
 * Filter at hook entry:
 *   - MARV range C0F08000..C0F08FFF  (display compositor, our target)
 *   - EEKO 0xC0F11394 (preview SIZE)
 *   - EEKO 0xC0F1A00C (preview chroma)
 * Records (ms, reg, val, caller LR, dispsize) into 64-entry ring.
 *
 * Goal: empirically map per-frame retrigger sequence on C0F08030 in 1x3 X1
 * mode. v246 PATCH writes 0x924 (proven to propagate in pt0001_008_C);
 * subsequent frames see C0F08030=0x11d2/0x11e0/0x1239 — find WHO and WHEN.
 *
 * Catches our own v241/v246/v218 writes too (different caller LR), so trace
 * shows full picture: our writes interleaved with Canon's.
 *
 * Passive — zero functional change. Per [[project-marv-writers-2026-05-17]]
 * + [[bilal-playbook-5d3]] Layer 9. */
#define V247_RING 256  /* general MARV+EEKO ring (~0.4s at typical write rate) */

typedef struct {
    int32_t  ms;            /* ms since wtrace_t0 */
    uint8_t  reg_idx;       /* 0..4 named, 0xff = MARV other */
    uint8_t  dispsize;
    uint16_t flags;
    uint32_t reg;           /* full MMIO addr (helps for unnamed) */
    uint32_t val;
    uint32_t caller_pc;
} v247_entry_t;

static volatile v247_entry_t v247_ring[V247_RING];
static volatile uint32_t v247_ring_w     = 0;
static volatile uint32_t v247_total      = 0;     /* all filtered hits */
static volatile uint32_t v247_marv_count = 0;     /* all MARV writes */
static volatile uint32_t v247_per_reg[5];          /* named regs counter */
static volatile uint32_t v247_skipped_self = 0;    /* dropped self-flood */
static volatile int      v247_install_ret = -1;

/* Named regs we surface in summary (other MARV writes still ring-logged). */
static const uint32_t v247_named_regs[5] = {
    0xC0F08030,  /* MARV V SIZE  — main target  */
    0xC0F08024,  /* MARV mode flag             */
    0xC0F08038,  /* MARV H offset              */
    0xC0F11394,  /* EEKO preview SIZE          */
    0xC0F1A00C,  /* EEKO preview chroma        */
};

/* Per-reg dedicated rings for the load-bearing MARV trio (V/mode/H offset).
 * Empirical (pt0001 dumps 2026-05-17): all 3 incremented in lock-step → always
 * written together by same writer. Dedicated rings ensure last writes are
 * visible regardless of main-ring overflow from other MARV regs.
 * Ring depth = ~10s of history at 24Hz frame rate. */
#define V247_M30_RING 256 /* C0F08030 (V SIZE) — most critical, ~10s @ 24Hz */
#define V247_M24_RING 128 /* C0F08024 (mode)  ~5s */
#define V247_M38_RING 128 /* C0F08038 (H ofs) ~5s */
typedef struct {
    int32_t  ms;
    uint8_t  dispsize;
    uint8_t  preset;
    uint16_t pad;
    uint32_t val;
    uint32_t caller_pc;
} v247_pr_entry_t;
static volatile v247_pr_entry_t v247_m30[V247_M30_RING];
static volatile v247_pr_entry_t v247_m24[V247_M24_RING];
static volatile v247_pr_entry_t v247_m38[V247_M38_RING];
static volatile uint32_t v247_m30_w = 0;
static volatile uint32_t v247_m24_w = 0;
static volatile uint32_t v247_m38_w = 0;

/* === v250 (2026-05-21) — Full-chokepoint snapshot mapper. ============== */
/* User idea: don't filter — capture EVERY MMIO write that passes both
 * chokepoints (ICU _EngDrvOut + EEKO_EngDrvOut), dedupe into per-reg
 * snapshot with last-value-per-dispsize. Goal: emit a 3-way diff
 * X1/X5/X10 in single log so we can identify the COMPLETE mode-dependent
 * reg set. Bilal's 22-reg list was derived this way on EOSM; we've never
 * done it on 5D3 independently. Phase 3 inventory-completeness check.
 *
 * Architecture:
 *   - ICU map: fed continuously by v247_hook (chokepoint=0xFF290C80)
 *   - EEKO map: built at dump-time by aggregating v228_evts[] (firmware
 *     patch chokepoint=0x01E02A00 emits to ring; we drain into snapshot)
 *
 * Map: open-addressed hashtable, linear probe N=16. Slot = (reg, val per
 * dispsize, count per dispsize, seen-bitmask, first_pc). Empty slot iff
 * reg==0 (no real MMIO reg is at 0x00000000). 1024 slots × 36 B = 36 KB
 * each = 72 KB total BSS.
 *
 * IRQ safety: hook fires in IRQ. Probe-and-claim races on slot insert are
 * idempotent for the SAME reg (same address → same slot → same data
 * regardless of which IRQ writes first). flags is a per-byte field; each
 * dispsize writes a different bit-byte (cnt fields likewise). Worst race:
 * cnt under-count by 1, val_xN sees last writer. Acceptable for snapshot.
 *
 * Output: V_OV_250I_HDR / V_OV_250I rows / V_OV_250I_END (ICU side),
 *         V_OV_250E_HDR / V_OV_250E rows / V_OV_250E_END (EEKO side).
 * Workflow: power-cycle, 1x3 X1 + idle + 2× RATE, zoom X5 + idle + 2× RATE,
 * zoom X10 + idle + 2× RATE. Map accumulates → final dump has full 3-way.
 *
 * Per [[bilal-playbook-5d3]] Phase 1 inventory + Phase 2 mode-delta. */
#define V250_MAP_SIZE   1024     /* slots per chokepoint, must be power of 2 */
#define V250_PROBE_MAX  16
#define V250_DS_X1      0x01
#define V250_DS_X5      0x02
#define V250_DS_X10     0x04
#define V250_DS_OTHER   0x08

typedef struct {
    uint32_t reg;          /* 0 = empty slot                 */
    uint32_t val_x1;
    uint32_t val_x5;
    uint32_t val_x10;
    uint32_t first_pc;     /* caller PC of first write       */
    uint32_t cnt_x1;
    uint32_t cnt_x5;
    uint32_t cnt_x10;
    uint8_t  flags;        /* bit0..3 dispsize-seen bitmask  */
    uint8_t  pad[3];
} v250_slot_t;

static volatile v250_slot_t v250_icu_map[V250_MAP_SIZE];
static volatile v250_slot_t v250_eeko_map[V250_MAP_SIZE];
static volatile uint32_t v250_icu_unique  = 0;
static volatile uint32_t v250_eeko_unique = 0;
static volatile uint32_t v250_icu_drops   = 0;   /* probe-exhaust */
static volatile uint32_t v250_eeko_drops  = 0;
static volatile uint32_t v250_icu_total   = 0;
static volatile uint32_t v250_eeko_total  = 0;

static inline uint32_t v250_hash(uint32_t reg) {
    uint32_t x = reg >> 2;       /* MMIO regs are 4-aligned */
    x ^= x >> 10;
    x ^= x >> 5;
    return x & (V250_MAP_SIZE - 1);
}

static void v250_record(volatile v250_slot_t* map,
                        volatile uint32_t* unique_ctr,
                        volatile uint32_t* drops_ctr,
                        volatile uint32_t* total_ctr,
                        uint32_t reg, uint32_t val, uint32_t pc, int ds)
{
    if (reg == 0) return;        /* collides with empty marker */
    (*total_ctr)++;

    uint32_t h = v250_hash(reg);
    for (int probe = 0; probe < V250_PROBE_MAX; probe++) {
        uint32_t idx = (h + probe) & (V250_MAP_SIZE - 1);
        volatile v250_slot_t* slot = &map[idx];
        uint32_t cur_reg = slot->reg;

        if (cur_reg == reg) {
            /* found, fall through to update */
        } else if (cur_reg == 0) {
            /* claim (race: 2 IRQs may both claim same reg → idempotent) */
            slot->reg = reg;
            slot->first_pc = pc;
            (*unique_ctr)++;
        } else {
            continue;            /* probe next */
        }

        if (ds == 1) {
            slot->val_x1 = val;
            slot->cnt_x1++;
            slot->flags = (uint8_t)(slot->flags | V250_DS_X1);
        } else if (ds == 5) {
            slot->val_x5 = val;
            slot->cnt_x5++;
            slot->flags = (uint8_t)(slot->flags | V250_DS_X5);
        } else if (ds == 10) {
            slot->val_x10 = val;
            slot->cnt_x10++;
            slot->flags = (uint8_t)(slot->flags | V250_DS_X10);
        } else {
            slot->flags = (uint8_t)(slot->flags | V250_DS_OTHER);
        }
        return;
    }
    (*drops_ctr)++;
}

static void v250_record_icu(uint32_t reg, uint32_t val, uint32_t pc, int ds) {
    v250_record(v250_icu_map, &v250_icu_unique, &v250_icu_drops,
                &v250_icu_total, reg, val, pc, ds);
}

static void v250_record_eeko(uint32_t reg, uint32_t val, uint32_t pc, int ds) {
    v250_record(v250_eeko_map, &v250_eeko_unique, &v250_eeko_drops,
                &v250_eeko_total, reg, val, pc, ds);
}

/* Re-compute v238_x5_geom from ROM source + current slider. Called from hook
 * (lazy init / re-init on slider change). */
static void v238_recompute_geom(int pct)
{
    /* Snapshot ROM → RAM, modify [8] and [15] = padded_H */
    for (int i = 0; i < V238_GEOM_WORDS; i++) {
        v238_x5_geom[i] = MEM(V238_LVX5_GEOM_ROM + i * 4);
    }
    uint32_t native_H = v238_x5_geom[8];   /* should be 0x4AC for X5 native */
    uint32_t new_H = (native_H * (uint32_t)pct) / 100u;
    if (new_H < 0x100 || new_H > 0x1000) {
        /* Out-of-range guard — keep native */
        return;
    }
    v238_x5_geom[8]  = new_H;       /* padded_H */
    v238_x5_geom[15] = new_H;       /* padded_H repeat */
    v238_target_H    = new_H;
    v238_last_pct    = pct;
    v238_geom_inited = 1;
}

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

        /* B758 — loop-signature counters (see decl at wtrace_buf) */
        {
            uint16_t rlo = (uint16_t)(wtrace_regs[i] & 0xFFFF);
            if (rlo == 0x8184 && hw == 0x02000200u) {
                bb_teardown_ct++;
                bb_teardown_last = now - wtrace_t0;
            } else if (rlo == 0x6804) {
                bb_6804_ct++;
            }
        }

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
    /* 2026-05-17 PM8b: passive shadow snapshot of FUN_0057897C output range.
     * WBITG bank (likely WB-only per 2026-05-03 v143-v147 dead-end), but full
     * 47-reg mapping is now reversed (per [[project-fun-0057897c-full-mmio-map-2026-05-17]])
     * → captured to derive mode-delta across X1/X5/X10 + preset cycle.
     * Covers C0F0B000..C0F0B1FC (128 regs) — includes all 47 fields plus
     * adjacent slots in case more writers exist. */
    {0xC0F0B000, 128},  /* WBITG / FUN_0057897C output range */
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
#define PT_SEN_N   5896  /* 5768 + 128 (C0F0B000 WBITG block, 2026-05-17 PM8b) */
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
    /* v249 — EEKO YuvToVramPathForMulExp mode-table snapshot (2026-05-18).
     * Per [[project-eeko-yuvtovram-mulexp-full-reverse-2026-05-18]]:
     *   - mode_idx       @ RAM 0x01E80600
     *   - mode_table     @ RAM 0x01E4E694, stride 0x8C, current entry at idx*0x8C
     *   - scaler_table   @ RAM 0x01E4A6E4 (16 entries × 0xC = 192 B EDMAC registry)
     * Sampled passively per dump → X1/X5/X10 baseline + AC8 scaler NUMER/DENOM. */
    uint32_t v249_mode_idx;
    uint32_t v249_table[35];        /* 35 dwords = 0x8C bytes = one mode-table entry */
    uint32_t v249_scaler_tbl[48];   /* 16 EDMAC channel entries × 3 dwords */
    /* Secondary state struct + multi-region table (FUN_008e5a8c/57c6 path).
     * X5/X10 zoom scaler uses this path, not FUN_008e73e2. */
    uint32_t v249_state2_hdr[16];   /* 0x40 B from 0x01E8053C: idx1@+0x10, idx2@+0x14, dyn@+0x90 incomplete */
    uint32_t v249_state2_mid[16];   /* 0x40 B from 0x01E8057C: covers dyn_offset @ +0x90 */
    uint32_t v249_mr_idx1;          /* MEM(0x01E8053C + 0x10) */
    uint32_t v249_mr_idx2;          /* MEM(0x01E8053C + 0x14) */
    uint32_t v249_mr_dyn;           /* MEM(0x01E8053C + 0x90) */
    uint32_t v249_te2[64];          /* table entry head @ DAT_008e5b80 + idx1*0x488 + idx2*0xE8 */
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

/* v236 hook — FUN_00508dfc entry (0xFF508DFC). param_1 (R0) = staged
 * 23-word geometry buffer. We modify ptr[8] = padded_H and ptr[15] = repeat
 * BEFORE Canon's writer reads them. Mode 1 = log only, Mode 2 = patch.
 *
 * Stretch source = bilal_h_stretch slider. native[8]=0x4AC v x5, 0x79C v x1.
 * Pre-flight per [[project-42xxx-lv-path-caller-chain-2026-05-12]]. */
static void v236_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t p = regs[0];
    v236_hook_hits++;
    v236_last_caller = (uint32_t)PATCH_HOOK_CALLER();
    v236_last_ptr = p;
    if (!p) return;
    int mode = WEAK_READ(v236_mode);
    if (mode == 0) return;
    volatile uint32_t* buf = (volatile uint32_t*)p;
    uint32_t native_8 = buf[8];
    uint32_t native_9 = buf[9];
    /* Slot inference from value (avoids lv_dispsize race at mode transition).
     * 0x79C = X1 padded_H, 0x4AC = X5/X10 padded_H. */
    int slot = -1;
    if (native_8 == 0x79C) slot = 0;          /* X1 */
    else if (native_8 == 0x4AC) slot = 1;     /* X5 (or X10 — share buffer) */
    if (slot >= 0) {
        v236_native_8[slot] = native_8;
        v236_native_9[slot] = native_9;
        v236_hits_slot[slot]++;
    }
    if (mode < 2) return;       /* log only */
    int pct = WEAK_READ(bilal_h_stretch);
    if (pct < 50 || pct > 250) { v236_skips_pct100++; return; }
    if (pct == 100) { v236_skips_pct100++; return; }   /* no-op */
    uint32_t new_8 = (native_8 * (uint32_t)pct) / 100u;
    if (new_8 < 0x100 || new_8 > 0x1000) { v236_skips_pct100++; return; }
    buf[8]  = new_8;
    buf[15] = new_8;
    if (slot >= 0) v236_target_8[slot] = new_8;
    v236_patches++;
}

/* v237 hook — FUN_0068df68 entry (0xFF68DF68). Modify H slots v auStack_100
 * (63-word stack buffer). Adds delta = (new_quarter - native_quarter) to
 * each H slot in v237_h_slots[]. Native H read z MEM(0x00056910)[8]. */
static void v237_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t p = regs[0];
    v237_hook_hits++;
    v237_last_caller = (uint32_t)PATCH_HOOK_CALLER();
    v237_last_ptr = p;
    if (!p) return;
    /* v240 consolidated path: when v240_mode == PATCH, override v237's legacy
     * delta loop with force-zero of slots [0x3B][0x3C] only.
     * Per [[session-save-2026-05-16-v239-source-hook]] Stage 6B: stretched
     * p[10] (v239 source patch) activates auStack_100[0x3C] via Ghidra-derived
     * formula func_0101c798((iVar1+1)*14, table[mode]) — native X5 result=0,
     * stretched X5 result=0x149 → C0F380A0 = 0x01490000 = NOISE.
     * Zeroing both slots restores native X5 downstream state. PDM gate. */
    int v240m = WEAK_READ(v240_mode);
    if (v240m == 2) {
        uint16_t pdm_zoom = (uint16_t)((MEM(0x56424) >> 16) & 0xFFFF);
        if (pdm_zoom != 5) { v240_pdm_skips++; return; }
        int pct = WEAK_READ(bilal_h_stretch);
        if (pct < 50 || pct > 800 || pct == 100) return;  /* no-op @ 100%; slider max 800 */
        volatile uint32_t* buf = (volatile uint32_t*)p;
        /* Capture pre-restore values (post-FUN_0050a688 population) */
        v240_last_3b_native = buf[0x3B];
        v240_last_3c_native = buf[0x3C];
        v240_last_0e_pre    = buf[0x0E];
        v240_last_0f_pre    = buf[0x0F];
        /* Force-zero downstream 60fps luma slots (kill C0F380A0 noise) */
        buf[0x3B] = 0;
        buf[0x3C] = 0;
        /* Restore native X5 chroma stride C0F383DC = p[0xE] | p[0xF]<<16.
         * Stretched p[10] propagated to p[0xE] = (p[0x13]+p[10])>>2 via
         * FUN_0050a688 → C0F383DC drift = chroma plane stride mismatch.
         * Restoring native breaks coherence with stretched preview H BUT
         * eliminates noise. Trade-off documented in v240 session save. */
        buf[0x0E] = V240_X5_NATIVE_0E;
        buf[0x0F] = V240_X5_NATIVE_0F;
        v240_v237_zeroes++;
        v240_chroma_restores++;
        return;
    }
    int mode = WEAK_READ(v237_mode);
    if (mode == 0) return;
    /* Read native padded_H from 42xxx staging buffer — should be untouched
     * at this point (FUN_00508dfc has not run yet for this mode change). */
    uint32_t native_H = MEM(0x00056910 + 8 * 4);
    int slot = -1;
    if (native_H == 0x79C) slot = 0;
    else if (native_H == 0x4AC) slot = 1;
    if (slot >= 0) {
        v237_native_H[slot] = native_H;
        v237_hits_slot[slot]++;
    }
    if (mode < 2) return;       /* log only */
    /* PDM zoom gate — only PATCH in X5 zoom (Bilal Shift_x5 equivalent).
     * X1/X10 left native; X5/X10 share native_H=0x4AC so value-slot inference
     * alone can't distinguish — PDM->zoom field @ +0x12 is post-transition
     * stable per [[project-pathdrivemode-stability-gate]]. */
    uint16_t pdm_zoom = (uint16_t)((MEM(0x56424) >> 16) & 0xFFFF);
    if (pdm_zoom != 5) { v237_pdm_skips++; return; }
    int pct = WEAK_READ(bilal_h_stretch);
    if (pct < 50 || pct > 250 || pct == 100) { v237_skips++; return; }
    uint32_t new_H = (native_H * (uint32_t)pct) / 100u;
    if (new_H < 0x100 || new_H > 0x1000) { v237_skips++; return; }
    int delta = (int)(new_H / 4) - (int)(native_H / 4);
    volatile uint32_t* buf = (volatile uint32_t*)p;
    int patched_cnt = 0;
    for (unsigned int j = 0; j < V237_H_SLOTS_N; j++) {
        int idx = v237_h_slots[j];
        uint32_t v = buf[idx];
        if (v == 0) continue;       /* slot inactive in this mode */
        int nv = (int)v + delta;
        if (nv <= 0 || nv > 0xFFFF) continue;
        buf[idx] = (uint32_t)nv;
        patched_cnt++;
    }
    if (slot >= 0) {
        v237_target_H[slot] = new_H;
        v237_fields_patched[slot] = patched_cnt;
    }
    v237_patches++;
}

/* v238 hook — FUN_00344BD0 entry (0xFF344BD0). Substitute R2 (= param_3 =
 * geometry source ptr) when caller passes LVx5 ROM static. Per Bilal-style
 * EARLY-hook timing — patches BEFORE buffer alloc/setup. */
static void v238_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    v238_hook_hits++;
    uint32_t r2 = regs[2];
    v238_last_r2 = r2;
    /* BUILD 51 — PASSIVE SSLT read-geometry capture (always-on, pure read, gateless). */
    {
        uint32_t r0 = regs[0];
        int slot = b3_slot_for(lv_dispsize);
        v238_rd_ds[slot] = (uint8_t)lv_dispsize;
        v238_rd_r0[slot] = r0;
        v238_rd_r2[slot] = r2;
        v238_rd_hits++;
        if (r2 >= 0x1000 && r2 < 0xC0000000 && (r2 & 3) == 0)
            for (int _i = 0; _i < V238_RD_W2; _i++) v238_rd_d2[slot][_i] = MEM(r2 + _i * 4);
        if (r0 >= 0x1000 && r0 < 0xC0000000 && (r0 & 3) == 0)
            for (int _i = 0; _i < V238_RD_W0; _i++) v238_rd_d0[slot][_i] = MEM(r0 + _i * 4);
    }
    int mode = WEAK_READ(v238_mode);
    if (mode == 0) return;
    /* Match X5 source only — DAT_0049453c value = 0xFF960060 ROM static */
    if (r2 != V238_LVX5_GEOM_ROM) {
        v238_passthru_count++;
        return;
    }
    if (mode < 2) {
        /* LOG mode — count matches, no substitute */
        v238_subst_count++;        /* reuse counter as "would-substitute" count */
        return;
    }
    /* PATCH mode — recompute geom from current slider, swap R2 */
    int pct = WEAK_READ(bilal_h_stretch);
    if (pct < 50 || pct > 250) return;
    if (pct == 100) {
        /* no-op — passthrough native */
        v238_passthru_count++;
        return;
    }
    if (!v238_geom_inited || pct != v238_last_pct) {
        v238_recompute_geom(pct);
    }
    if (v238_geom_inited) {
        regs[2] = (uint32_t)&v238_x5_geom[0];
        v238_subst_count++;
    }
}

/* v239 hook — FUN_0050a688 entry (0xFF50A688). param_1 (R0) = auStack_240
 * (160 B = 40 words). Modify p[9], p[10], p[0x13] BEFORE FUN_0050a688 reads.
 * Downstream coherent stretch ALL H slots in auStack_100 (vč. chroma 0xA/0xE).
 *
 * X1 slot: p[10] == 0x79C. X5 slot: p[10] == 0x4AC.
 * PDM zoom == 5 gate = X5 only (Bilal Shift_x5 equivalent). */
static void v239_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t p1 = regs[0];
    v239_hook_hits++;
    v239_last_caller = (uint32_t)PATCH_HOOK_CALLER();
    v239_last_p1 = p1;
    if (!p1) return;
    /* v240 consolidated path: v240_mode==PATCH overrides standalone v239_mode.
     * Same source-stretch logic; user flips one toggle instead of two. */
    int mode = WEAK_READ(v239_mode);
    int v240m = WEAK_READ(v240_mode);
    int v240_active = (v240m == 2);
    if (v240_active) mode = 2;
    if (mode == 0) return;
    volatile uint32_t* p = (volatile uint32_t*)p1;
    uint32_t native_10 = p[10];
    int slot = -1;
    if (native_10 == 0x79C) slot = 0;          /* X1 */
    else if (native_10 == 0x4AC) slot = 1;     /* X5/X10 share */
    if (slot >= 0) {
        v239_native[slot][0] = p[9];
        v239_native[slot][1] = p[10];
        v239_native[slot][2] = p[0x13];
        v239_hits_slot[slot]++;
    }
    if (mode < 2) return;       /* log only */
    uint16_t pdm_zoom = (uint16_t)((MEM(0x56424) >> 16) & 0xFFFF);
    if (pdm_zoom != 5) { v239_pdm_skips++; return; }
    int pct = WEAK_READ(bilal_h_stretch);
    if (pct < 50 || pct > 800 || pct == 100) { v239_skips++; return; }
    uint32_t new_9  = (p[9]  * (uint32_t)pct) / 100u;
    uint32_t new_10 = (p[10] * (uint32_t)pct) / 100u;
    /* p[0x13] = preview_H + per-mode_table_offset (FUN_0050aafc:
     * param_2[0x13] = param_1[10] + DAT_0050add4[base+0x84]).
     * Empirical X1 [0x13]=0x80 vs X5 [0x13]=0x984 = INVERSE to preview H.
     * Likely crop/center offset, NOT chroma stride. Additive shift only
     * (downstream p[0xe] = ([0x13]+[10])>>2 picks up [10] delta automatically). */
    uint32_t new_13 = p[0x13];   /* leave native */
    /* Guard: sanity range on the preview H field */
    if (new_10 < 0x100 || new_10 > 0x2600) { v239_skips++; return; }  /* 800% × 0x4AC = 0x2560 < 0x2600 */
    p[9]    = new_9;
    p[10]   = new_10;
    /* p[0x13] left native intentionally */
    if (slot >= 0) {
        v239_target[slot][0] = new_9;
        v239_target[slot][1] = new_10;
        v239_target[slot][2] = new_13;
    }
    v239_patches++;
    if (v240_active) v240_v239_stretch++;
}

/* v243 hook — FUN_0016F844 gmtUpdateAvailableArea entry (0xFF16F844).
 * R0 = VRAM state struct ptr. Read at known offsets, store per LV-mode slot.
 * NO override — pure passive sampler for empirical baseline.
 * Per [[project-lvgmt-vrampath-2026-05-17]]. */
static void v243_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t p = regs[0];
    v243_hook_hits++;
    v243_last_caller = (uint32_t)PATCH_HOOK_CALLER();
    v243_last_p1 = p;
    if (!p) return;
    int slot;
    switch (lv_dispsize) {
        case  1: slot = 0; break;
        case  5: slot = 1; break;
        case 10: slot = 2; break;
        default: return;
    }
    volatile uint8_t* base = (volatile uint8_t*)p;
    v243_seen[slot]++;
    v243_state[slot]    = *(volatile uint32_t*)(base + 0x4fc);
    v243_flags[slot][0] = *(volatile uint32_t*)(base + 0x110);
    v243_flags[slot][1] = *(volatile uint32_t*)(base + 0xad4);
    v243_flags[slot][2] = *(volatile uint32_t*)(base + 0xb84);
    v243_flags[slot][3] = *(volatile uint32_t*)(base + 0xe0);
    for (int i = 0; i < 6; i++) {
        v243_avail  [slot][i] = *(volatile uint32_t*)(base + 0x634 + i*4);
        v243_visible[slot][i] = *(volatile uint32_t*)(base + 0x64c + i*4);
    }
    v243_outfl[slot][0] = *(volatile uint32_t*)(base + 0x66c);
    v243_outfl[slot][1] = *(volatile uint32_t*)(base + 0x670);
    v243_outfl[slot][2] = *(volatile uint32_t*)(base + 0x674);
    v243_caller[slot] = (uint32_t)PATCH_HOOK_CALLER();
    v243_ts_ms[slot]  = (int32_t)get_ms_clock();
    /* Path B: full 124B packet @ +0x61c (31 u32) + live ICU/MARV snap */
    for (int i = 0; i < V243_PACKET_W; i++) {
        v243_packet[slot][i] = *(volatile uint32_t*)(base + 0x61c + i*4);
    }
    v243_icu_38070[slot] = shamem_read(0xC0F38070);
    v243_icu_42014[slot] = shamem_read(0xC0F42014);
    v243_marv_30  [slot] = shamem_read(0xC0F08030);
    v243_last_slot = slot;

    /* v244 ACTIVE override extension. Reads v244_mode (extern weak). */
    int v244 = WEAK_READ(v244_mode);
    if (v244 == 0) return;                                  /* OFF */
    if (WEAK_READ(crop_preset_index) != 1) { v244_skips++; return; }
    if (lv_dispsize != 1)                  { v244_skips++; return; }
    /* Capture native (pre-override) values */
    v244_p3_native = *(volatile uint32_t*)(base + 0x628);
    v244_p5_native = *(volatile uint32_t*)(base + 0x630);
    if (v244 == 1) return;                                  /* LOG */
    uint32_t new_p3, new_p5;
    if (v244 == 2) {           /* PATCH_A: match real ICU, ratio 3:1 */
        new_p3 = 791; new_p5 = 263;
    } else /* v244 == 3 */ {   /* PATCH_B: anamorphic full, ratio 3:1 */
        new_p3 = 2340; new_p5 = 780;
    }
    *(volatile uint32_t*)(base + 0x628) = new_p3;
    *(volatile uint32_t*)(base + 0x630) = new_p5;
    v244_p3_written = new_p3;
    v244_p5_written = new_p5;
    v244_patches++;
}

/* v246 hook — LVx1_StartPreproPath V-clamp CMP (0xFF491988).
 * PM5-V3: reverted to CMP-hook (entry hook had install conflict with v150/v151).
 * Empirically proven (pt0001_008_C shows MMIO 08030=0x924): patch_hook_function
 * regs[5] override DOES propagate. Canon's frame-rate retrigger overwrites
 * back to native, so visible LCD change requires idle reassert (NEXT SESSION).
 *
 * Hook fires right after LDR r5, [r4, #0x20] = param_1[8] V size load.
 * Override regs[5] → relocated CMP runs with our value → V-clamp passes
 * through (2340 < 0x2000 = no halve) → C0F08030 EngDrvOut writes 2340. */
static void v246_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    v246_hook_hits++;
    v246_native_v = regs[5];
    v246_mmio_pre = shamem_read(0xC0F08030);   /* diagnostic — MMIO at hook fire */
    v246_last_caller = (uint32_t)PATCH_HOOK_CALLER();
    int mode = WEAK_READ(v246_mode);
    if (mode == 0) return;       /* OFF */
    if (WEAK_READ(crop_preset_index) != 1 || lv_dispsize != 1) {
        v246_skips++;
        return;
    }
    if (mode < 2) return;        /* LOG */
    /* PATCH: substitute V = ICU virtual height. Strategy A (2026-05-17 PM6).
     * Empirical (pt0002_016_X): ICU 38070=050701e6 → V=1278 (FHD virtual).
     * Match MARV to ICU output = no garbage, FHD-virtual quality preview. */
    regs[5] = 0x4FE;   /* 1278 = ICU virtual V (matches 38070 high half) */
    v246_writes++;

    /* Strategy A+ desqueeze test: force C0F11ACC YUV_LV_S_V aspect-on-screen.
     * Native 1x3 X1 = 0 (no scale). EOSM X5 native = 0x0020002D (Bilal).
     * Try 0x00C00280 = anamorphic 1:2 vertical scale ratio. Fires every
     * v246 hit = 24Hz, matches Bilal CheckPreviewRegsValuesAndForce cadence
     * but inside V-clamp block (no separate idle task needed). */
    EngDrvOut(0xC0F11ACC, 0x00C00280);
}

/* vSSDEV hook — ATOMIC EEKO payload V substitute @ 0xFF3432F8.
 * SSDEV_StartSsDevelopPath stores V (param_2[6], V<<16) to stack struct buffer+0x44
 * here; struct is then memcpy'd+sent atomically. Override r0 BEFORE the relocated
 * `str r0,[sp,#0x50]` -> EEKO receives consistent payload (no async race / safe-mode).
 * NO clamp -> propagates to C0F11394. V>1280 overruns OUT1 YUV buffer -> safe-mode (ramp). */
extern volatile int __attribute__((weak)) vssdev_mode;
extern volatile int __attribute__((weak)) vssdev_vpct;
/* BUILD 13 — vssdev coordinates with B4 (declared later); forward externs here */
extern volatile int __attribute__((weak)) b4_arm;
extern volatile int __attribute__((weak)) b4_target;
extern volatile int __attribute__((weak)) b4_disp;   /* BUILD 18: raise LIVE g_config display window */
extern int          __attribute__((weak)) crop_preset;
static volatile int      vssdev_install_ret = -1;
static volatile int      vssdev_hits        = 0;
static volatile uint32_t vssdev_native_v    = 0;   /* r0 = STRUCT PTR (NOT V<<16 — corrected 2026-05-24) */
static volatile uint32_t vssdev_wrote_v     = 0;
static volatile uint32_t vssdev_disp_wrote  = 0;   /* BUILD 18: LIVE g_config display lo16 written */
static volatile uint32_t vsync_disp_holds   = 0;   /* BUILD 19: per-VSYNC display-hold re-asserts */
static volatile uint32_t vssdev_preread_c   = 0;   /* B47: p[0xc] at hook entry AFTER first armed write — native(0x508)=clobbered/fresh-each-frame, t+14=held */
static volatile uint32_t vssdev_postwrite_c = 0;   /* B47: p[0xc] re-read immediately AFTER our write (=t+14 if store landed) */
/* Struct dump: r0 -> param block. H slots [9][10][0x13] (v239-proven), V slots
 * [7][8][0xb][0xc][0x14] (convergence memory). Capture to find which holds V (~1274/1287). */
static volatile uint32_t vssdev_slot[8]     = {0}; /* [0]=p[7] [1]=p[8] [2]=p[0xb] [3]=p[0xc] [4]=p[0x14] [5]=p[9] [6]=p[10] [7]=p[0x13] */
/* === B791 (2026-08-14) — FULL input-struct capture per display mode =========
 * KOREKCE: vssdev_hook sedí na FUN_0050a688 ENTRY (SSLT field builder), NE na
 * 0xFF3432F8 (ten byl 2026-05-24 vypnut). Ghidra decomp 2026-08-14: builder
 * čte p[0]..p[0x14] (21 dw; p[0]=mode-idx tbl, p[1]=fmt-idx, p[3]=parity,
 * p[5]/p[6]=H dims (×4), p[7]/p[8]=V dims, p[9..0xc]=window H/V,
 * p[0x11]/p[0x12]=region-split flagy, p[0x13]/p[0x14]=offsety) a derivuje
 * z nich VŠECH ~0x34 output polí → substituce VSTUPŮ zde = Canon si zbytek
 * doderivuje koherentně sám (Bilal logika, upstream chokepoint).
 * B791 = pasivní capture 27 dw (0x6c, rezerva nad 0x54) per mode:
 * X1 ring ×4 (historie přes arm/bounce, slotseq = pořadí), X5/X10 = poslední
 * nativní koherentní reference (alive běžel X5 display topologii). */
#define VSD_NW 27
static volatile uint32_t vsd_x1_ring[4][VSD_NW];
static volatile uint32_t vsd_x1_slotseq[4] = {0};  /* 1-based capture # v slotu; 0 = prázdný */
static volatile uint32_t vsd_x1_seq  = 0;
static volatile uint32_t vsd_x5[VSD_NW];
static volatile uint32_t vsd_x5_cnt  = 0;
static volatile uint32_t vsd_x10[VSD_NW];
static volatile uint32_t vsd_x10_cnt = 0;
static void vssdev_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    vssdev_hits++;
    uint32_t p1 = regs[0];
    vssdev_native_v = p1;               /* r0 = struct ptr */
    int mode = WEAK_READ(vssdev_mode);
    (void)mode;
    if (!p1 || (p1 & 3)) return;
    volatile uint32_t* p = (volatile uint32_t*)p1;
    /* B791: full 27-dw input-struct capture per display mode — PASIVNÍ, bez
     * preset gate (X5/X10 nativní referenci potřebujeme i mimo 1x3). */
    {
        int ds = lv_dispsize;
        volatile uint32_t* dst = 0;
        if (ds == 1) {
            uint32_t si = vsd_x1_seq & 3;
            dst = vsd_x1_ring[si];
            vsd_x1_slotseq[si] = ++vsd_x1_seq;
        } else if (ds == 5)  { dst = vsd_x5;  vsd_x5_cnt++;  }
        else if (ds == 10)   { dst = vsd_x10; vsd_x10_cnt++; }
        if (dst) for (int i = 0; i < VSD_NW; i++) dst[i] = p[i];
    }
    if (WEAK_READ(crop_preset_index) != 1 || lv_dispsize != 1) return;
    /* LOG always-on: native develop crop V slots (p[0xc]=active~1288, p[8]=window~1318) */
    vssdev_slot[0] = p[7];   vssdev_slot[1] = p[8];   vssdev_slot[2] = p[0xb];
    vssdev_slot[3] = p[0xc]; vssdev_slot[4] = p[0x14];
    vssdev_slot[5] = p[9];   vssdev_slot[6] = p[10];  vssdev_slot[7] = p[0x13];
    /* === B807 — UPSTREAM develop-window raise (fullset levels 1..5) ============
     * Strategy-A result (B806 dump 004_A): the Hiv raise C0F08184=1600 HELD and
     * propagated to the compositor (C0F3B054=1599) with NO display-force (mi=4/0),
     * but the develop CH0 window C0F38024 stayed native 1317 -> partial-fill (pink
     * rows) + develop-queue stall -> freeze. C0F38024 hi16 is DERIVED here as
     * p[8]-1 (builder FUN_0050a688 param_2[5]; native 0x526->1317=0x525 confirmed).
     * Raise p[8] to 0x641 so the develop-IN window tracks the Hiv 1600. The OUT
     * stays decimated to 1080 via c13 (13068=0x0437077f) => IN 1600 / OUT 1080, YUV
     * wall (~1280 on OUT) untouched. Coherent-set completion, sync via the builder
     * (Canon derives the ~0x34 downstream fields). Gated upstream levels only, so
     * the level-6 X5-alive branch below is unaffected. */
    /* B808 — p[8] WRITE REVERTED. B807 test (004_A): raising C0F38024=1600 via p[8]
     * made it WORSE — rec4 (FHD scaler, downscales develop 1317->1080) REJECTED the
     * 1600 input window => rec4 didn't hold => display fell to X1 native (mi=1/4,
     * te2=cd54, V=1274) => NO image ("asintes_orig") + hard freeze. Region A is off
     * (p[7]=0) so the window IS just p[8], and rec4 REQUIRES it native (1317).
     * => develop window is NOT the freeze lever; the B806 partial-image freeze is
     * DOWNSTREAM (compositor 1599 vs decimated develop-out 1080). Keep only the
     * passive log (up8 = native p[8] sightings) for the record; write nothing. */
    if (WEAK_READ(fullset_arm) >= 1 && WEAK_READ(fullset_arm) <= 5
        && v777_pdm_zoom() == 1) {
        vsd_up_lastp8 = p[8];
        vsd_up_cnt++;             /* log-only sighting; NO write (B807 regression) */
    }
    /* === B813 — PRODUCER half of the W-coherent set (d2f_src==2) ==============
     * B812 measured: the g_config window seed rebuilds the whole CONSUMER chain
     * (compositor=W-1, decoder count=W+1) but producers stayed native (Hiv 1317,
     * C0F38024 1317) -> display waited for 2338 rows develop never wrote -> trigger
     * died. Complete the set on Canon's own native deltas (BUILD13 law, confirmed
     * in this file: p[0xc]=W+8, p[8]=W+38, d38=p[8]-1=W+37, Hiv==d38):
     *   master W=2302 -> p[8]=2340(0x924), p[0xc]=2310(0x906), d38=Hiv=2339 =
     *   EXACTLY the capture/darkframe rows (B751: 2340 would starve Hiv by 1 row)
     *   = exactly hivw_arm=4. The b4 hook seeds g_config window hi16=W=2302 in the
     *   same reconfigure; consumers re-derive off it (B812-proven). B807's p[8]
     *   raise failed WITHOUT the window seed (display side never told); this is
     *   the first build where both halves move keyed off one master.
     * Content gate: X1-native form only (p[8]==0x526 && p[0xc]==0x508) per B78 —
     * transition payloads carry X5/X10 forms and must pass untouched. */
    if (WEAK_READ(d2f_src) >= 2 && v777_pdm_zoom() == 1) {
        vsd_up_lastp8 = p[8];
        if (p[8] == 0x526 && p[0xc] == 0x508) {
            p[8]   = 0x924;      /* W+38 = 2340 -> C0F38024 hi = 2339 */
            p[0xc] = 0x906;      /* W+8  = 2310 (keep Canon's native delta) */
            vsd_up_cnt++;        /* reused as B813 producer-write counter */
        }
    }
    /* === B792 — koherentní substituce SSLT INPUT structu (fullset level 6) ====
     * B791 measured (pt0001_005_P/010_R, 2026-08-15): X1-native vs X5-native
     * input struct differ in exactly 7 dims:
     *   p[4] 2->0, p[6] 0x820->0xEA0, p[8] 0x526->0x564, p[0xa] 0x79C->0x4AC,
     *   p[0xc] 0x508->0x318, p[0xe] 0x780->0x490, p[0x10] 0x500->0x310;
     * p[0..3] shodné, zbytek nuly. X5-native forma == alive develop payload
     * (08-07: [8]=1380 [c]=792 [10]=1196). Substituce VSTUPŮ zde nechá
     * FUN_0050a688 doderivovat všech ~0x34 výstupů koherentně (Bilal chokepoint)
     * místo honění výstupů. p[0x13]/p[0x14] (per-region offsety) zůstávají
     * nativní: X5 je střídá per call (0x5DC/0x12C vs 0x25C/0x150) = derivované
     * upstream per region; fixní replay by byl tip. Kdyby subst držel a freeze
     * trval, jsou to další měřené kandidáty.
     * Gate: level 6 + živý PathDriveMode zoom==1 (B777e) nad preset/X1 gatem
     * výše. Záměrně NE v777_set_applied() — builder běží UVNITŘ reconfigure,
     * dřív než se rec4/g164 usadí; applied gate by přeskočil právě to volání,
     * o které jde. B791 ring (seq5/6 = X5 forma v X1) ukazuje, že bounce sem
     * X5 vstupy tranzientně posílá sám — děláme z tranzientu steady state. */
    if (WEAK_READ(fullset_arm) >= 6 && v777_pdm_zoom() == 1) {
        vsd_sub_lastc = p[0xc];
        p[4]    = 0;
        p[6]    = 0x0EA0;   /* H dim x4 (X5 forma) */
        p[8]    = 0x0564;   /* develop window V 1380 */
        p[0xa]  = 0x04AC;   /* window H 1196 */
        p[0xc]  = 0x0318;   /* window V 792 */
        p[0xe]  = 0x0490;   /* H 1168 */
        p[0x10] = 0x0310;   /* V 784 */
        vsd_sub_cnt++;
        return;             /* old b4_arm producer patch below writes p[8]/p[0xc] too — must not fight */
    }
    /* PRODUCER PATCH (BUILD 13) — coordinated with B4 g_config V (b4_arm): raise the
     * develop CROP V so EEKO has enough SSRAW input rows. EEKO scaler is downscale-only;
     * if develop delivers 1274 while g_config preview asks 1450 -> EEKO can't upscale
     * -> YuvToVram never completes -> crash. Native p[0xc]=1288=preview1280+8, p[8]=1318=+38
     * (keep deltas). = the missing PRODUCER (zeď #4), coordinated with vBUF(buffer)+B4(preview). */
    if (WEAK_READ(b4_arm) == 1 && WEAK_READ(crop_preset_index) == 1 /* B46: was crop_preset==17 — enum .bss@0x4 collides w/ index .data@0x4 in .sym => cam_dump weak-reads wrong value (b4w=0). index is reliably exported (CONFIG_INT). [[project_coherent_state_verified_2026_06_05]] */ && lv_dispsize == 1) {
        int t = WEAK_READ(b4_target);
        uint32_t v_c = p[0xc];
        /* B47 persistence probe: entry-read of p[0xc] AFTER we've armed at least once.
         * Native 0x508 here = descriptor reset between frames (fresh re-init OR clobber);
         * our t+14 value here = our write held across the frame. */
        if (vssdev_wrote_v) vssdev_preread_c = v_c;
        if (t >= 1280 && t <= 1664 && v_c >= 0x200 && v_c <= 0x800) {
            /* B47 MARGIN FIX: native deltas are p[0xc]=V-out+14, p[8]=V-out+44 (1288/1318
             * @V-out 1274), NOT preview+8. Prior build wrote t+8/t+38 -> producer↔read-window
             * margin shrank from native 8 to 2 -> converter under-runs last rows -> assert
             * 0x474 / cancel timeout = freeze. Restore native deltas. [[project_coherent_state_verified_2026_06_05]] */
            p[0xc] = (uint32_t)(t + 14);  /* develop active V = V-out + native +14 */
            p[8]   = (uint32_t)(t + 44);  /* develop window V = V-out + native +44 */
            vssdev_postwrite_c = p[0xc];  /* re-read: confirms store landed = t+14 */
            vssdev_wrote_v = (uint32_t)(t + 14);
            /* BUILD 18 — LIVE g_config DISPLAY window raise (gated b4_disp). FUN_008e37b8
             * (@0xFF8E37B8) reads LIVE g_config @0x01E81A80 each frame: +0x164 = V scaler-
             * multiplicand (X1 1:1 -> display V = this), +0x188 = compositor V (gated +0x1b8).
             * Patch the LIVE copy here (synchronous, coordinated with the producer), NOT
             * FUN_00510fb8 (==0 setup branch — that write CRASHED in BUILD 14). Producer
             * already raised to t+8 so display window <= produced rows = no over-read. */
            if (WEAK_READ(b4_disp) == 1) {
                uint32_t lo = (uint32_t)t & 0xFFFF;
                MEM(0x01E81BE4) = (MEM(0x01E81BE4) & 0xFFFF0000) | lo;  /* g_config +0x164 */
                MEM(0x01E81C08) = (MEM(0x01E81C08) & 0xFFFF0000) | lo;  /* g_config +0x188 */
                vssdev_disp_wrote = lo;
            }
        }
    }
}

/* === BUILD 79 (2026-07-03) — SSDEV selector recon hook @ FUN_00342df4 =========
 * [[project_rom_template_family_2026_07_03]]: SSDEV_SetSsDevelopPathParam picks
 * WHICH 0x1F0 ROM template record (base 0xFF93F8B0, stride 0x1F0, idx=word[0]) to
 * memcpy into the develop handle, from selector-struct fields param_2[1..5], and
 * coherently sets margin idx (handle[0x83]), class (handle[0x84]), aux ptr
 * (handle[0x7e]). 1x3 X1 -> record 1 (bypass, w1=1); FHD -> record 4 (quad, w1=0,
 * develop 1280->1080 native downscale). GOAL of this passive dump: read the live
 * selector struct per mode (1x3 X1 vs normal 1080p LV with preset OFF) -> learn
 * exactly which param_2 field(s) differ = the Bilal-style lever to switch records.
 * r0 = handle (param_1), r1 = selector struct (param_2). PASSIVE — read only. */
#define SEL_HOOK_ADDR  0xFF342DF4
#define SEL_HOOK_ORIG  0xE92D4FF8   /* stmdb sp!,{r3,r4,r5,r6,r7,r8,r9,r10,r11,lr} */
extern volatile int __attribute__((weak)) sel_arm;   /* crop_rec menu: 0=passive, 1=switch rec4 */
static volatile int      sel_install_ret = -1;
static volatile uint32_t sel_hits        = 0;
static volatile uint32_t sel_applied     = 0;   /* BUILD 80: rec1->rec4 switches done */
static volatile uint32_t sel_last_p1_pre = 0xEE;/* p2[1] seen before switch on the gated call */
/* per-record-of-interest capture: keyed by observed record index (word[0] of
 * the picked record), not by dispsize — a mode may not be X1/X5/X10. We keep the
 * last few DISTINCT selector structs seen. */
#define SEL_NSLOT 6
static volatile uint32_t sel_seen[SEL_NSLOT]  = {0};      /* nonzero = filled */
static volatile uint32_t sel_ds[SEL_NSLOT]    = {0};      /* lv_dispsize at capture */
static volatile uint32_t sel_p2[SEL_NSLOT][12] = {{0}};   /* selector struct [0..0xb] */
static volatile uint32_t sel_handle[SEL_NSLOT] = {0};     /* param_1 handle ptr (for settled read) */
static void sel_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    sel_hits++;
    uint32_t h  = regs[0];   /* param_1 = develop handle */
    uint32_t s  = regs[1];   /* param_2 = selector struct */
    if (!s || (s & 3)) return;
    volatile uint32_t* p2 = (volatile uint32_t*)s;
    /* selector decision fields: p2[3]=primary, p2[1],p2[4],p2[2],p2[5]. Key = a
     * signature of the decision inputs so distinct modes land in distinct slots. */
    uint32_t sig = (p2[3] & 0xF) | ((p2[1] & 0xF) << 4) | ((p2[4] & 0xF) << 8)
                 | ((p2[2] & 0xF) << 12) | ((p2[5] & 0xFF) << 16);
    int slot = (int)(sig % SEL_NSLOT);
    /* linear probe to reduce collisions between the few live signatures */
    for (int k = 0; k < SEL_NSLOT; k++) {
        int j = (slot + k) % SEL_NSLOT;
        if (!sel_seen[j] || (sel_p2[j][3] == p2[3] && sel_p2[j][1] == p2[1]
                             && sel_p2[j][4] == p2[4] && sel_p2[j][5] == p2[5])) {
            slot = j; break;
        }
    }
    sel_ds[slot]     = (uint32_t)lv_dispsize;
    sel_handle[slot] = h;
    for (int i = 0; i < 12; i++) sel_p2[slot][i] = p2[i];
    sel_seen[slot]   = 1;
    /* BUILD 80 — RECORD SWITCH rec1->rec4. Gate = the 1x3 LV develop-setup call ONLY
     * (p2[3]==0 && p2[1]==1 && p2[5]==0x10000 = SEL2 signature) + 1x3 X1 + armed.
     * Setting p2[1]=0 makes FUN_00342df4 take LAB_00342e88 -> memcpy base+0x7c0 (rec4,
     * scaler w1=0) + margin idx 4 + class -> Canon builds the whole scaler topology.
     * EARLY (at setup, pre buffer-alloc) unlike the DEAD late B78 payload flip. */
    /* B752 — lv_dispsize gate REMOVED: the X1 develop-setup call arrives with
     * transitional ds (=10 in the B751 logs) during zoom-bounce, so the ds gate
     * randomly missed it and Canon fell back to rec1 (rec=1, LIVE164=0x4fa).
     * The content signature below is the call's real identity (p2[5]=0x10000 =
     * X1 zoom ratio) and is unique to this call — B105/B78 lesson applied. */
    if (WEAK_READ(sel_arm) == 1 && WEAK_READ(crop_preset_index) == 1
        && p2[3] == 0 && p2[1] == 1 && p2[5] == 0x10000) {
        sel_last_p1_pre = p2[1];
        p2[1] = 0;                 /* 1x3 develop -> rec4 (scaler) */
        sel_applied++;
    }
}

/* === BUILD 94 (2026-07-30) — photo darkframe (Hiv V) buffer capture ============
 * [[project_bilal_photo_buffer_redirect_2026_07_29]] Bilal redirects C0F26808 /
 * C0F04908 to HIV_Vertical_Photo_Address (photo-mode darkframe, full RAW_V height)
 * captured from the photo StartPreproPath. 5D3 equivalent (Ghidra 2026-07-30):
 * FUN_003a98bc @0xFF3A98BC (CaptureImagePath.c, HivshdVReadEDmac* strings) does
 * SetEDmac(0x18, *(param_1+0x3c), geom@0x2EBB8, 0x40000000) during STILL capture.
 * ch 0x18 = the Hiv shading EDMAC whose addr reg is C0F26808 (LV modes program it
 * from LVxN_StartPreproPath param_1[0xd] = 0x01bd2c78, sized C0F26810=0x0525xxxx
 * = 1317 rows = the redirect target). *(param_1+0x3c) = 5D3 photo darkframe V
 * buffer = Bilal's 0x1595b00 equivalent. PASSIVE hook — fires on still capture:
 * user takes 1 photo, then dumps. Also snapshots geom@0x2EBB8 (photo Hiv V
 * geometry -> darkframe height) at hook time. */
/* BUILD 95: E24 redirect counters live in crop_rec (prepro_x1_hook) — weak-read. */
extern volatile int      __attribute__((weak)) e24_arm;
extern volatile int      __attribute__((weak)) e24_install_ret;
extern volatile int      __attribute__((weak)) e24_install2_ret;
extern volatile int      __attribute__((weak)) e24_install3_ret;
extern volatile uint32_t __attribute__((weak)) e24_hits_t;
extern volatile uint32_t __attribute__((weak)) e24_hits_6;
extern volatile uint32_t __attribute__((weak)) e24_lst_hits;
extern volatile uint32_t __attribute__((weak)) e24_lst_subs;
extern volatile uint32_t __attribute__((weak)) e24_hits;
extern volatile uint32_t __attribute__((weak)) e24_applied;
extern volatile uint32_t __attribute__((weak)) e24_nat_0;
extern volatile uint32_t __attribute__((weak)) e24_nat_c;
extern volatile uint32_t __attribute__((weak)) e24_nat_d;
#define HIVPH_HOOK_ADDR 0xFF3A98BC
#define HIVPH_HOOK_ORIG 0xE92D4010   /* stmdb sp!,{r4,lr} */
static volatile int      hivph_install_ret = -1;
static volatile uint32_t hivph_hits       = 0;
static volatile uint32_t hivph_p1         = 0;
static volatile uint32_t hivph_addr       = 0;  /* *(param_1+0x3c) = photo darkframe V buf */
static volatile uint32_t hivph_addr_first = 0;
static volatile uint32_t hivph_geom[6]    = {0}; /* geom@0x2EBB8 snapshot at capture */
static void hivph_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    hivph_hits++;
    uint32_t p1 = regs[0];
    if (!p1 || (p1 & 3)) return;
    hivph_p1 = p1;
    uint32_t a = *(volatile uint32_t*)(p1 + 0x3c);
    hivph_addr = a;
    if (!hivph_addr_first && a) hivph_addr_first = a;
    volatile uint32_t* g = (volatile uint32_t*)0x0002EBB8;
    for (int i = 0; i < 6; i++) hivph_geom[i] = g[i];
}

/* === BUILD 85 (2026-07-03) — DEBUG SUPERSTRUCTURE v1: SSLT live-probe ==========
 * [[project_sslt_readextent_0x28_lever_2026_07_03]] SSLT dispatcher FUN_00344bd0
 * memcpy's r0(param_1, 0x11c) -> 0x000567c8 (SSLT geom). Hooking entry + patching
 * r0[+0x28] (READ-EXTENT: X1 native 0 = top-crop 1280; X5 = 2436 full) and r0[+0x1c]
 * (V-OUT) tests the SSLT-decimation uncrop lever LIVE, no build per hypothesis.
 * Source patch = producer stage, UPSTREAM of EEKO -> holds (unlike EEKO-recomputed
 * +0x164). Committed by FUN_00490f98 sync already in the caller FUN_00491470. */
#define SSLT_HOOK_ADDR 0xFF344BD0
#define SSLT_HOOK_ORIG 0xE92D5FFF   /* stmdb sp!,{r0-r12,lr} */
extern volatile int __attribute__((weak)) sslt_re_arm;   /* crop_rec: 0/1=2436/2=2340/3=full */
extern volatile int __attribute__((weak)) sslt_out_v;    /* crop_rec: 0=native, else +0x1c V-out */
static volatile int      sslt_install_ret = -1;
static volatile uint32_t sslt_hits    = 0;
static volatile uint32_t sslt_applied = 0;
static volatile uint32_t sslt_nat_re  = 0;   /* native +0x28 read-extent seen */
static volatile uint32_t sslt_nat_out = 0;   /* native +0x1c V-out seen */
static volatile uint32_t sslt_wr_re   = 0;   /* value written to +0x28 */
static volatile uint32_t sslt_wr_out  = 0;   /* value written to +0x1c */
static void sslt_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    sslt_hits++;
    uint32_t s = regs[0];                     /* param_1 = SSLT source struct */
    if (!s || (s & 3)) return;
    volatile uint32_t* p = (volatile uint32_t*)s;
    sslt_nat_re  = p[0x28/4];
    sslt_nat_out = p[0x1c/4];
    if (WEAK_READ(crop_preset_index) != 1 || lv_dispsize != 1) return;
    int rea = WEAK_READ(sslt_re_arm);
    int outv = WEAK_READ(sslt_out_v);
    if (rea >= 1) {
        uint32_t re = (rea == 2) ? 2340u : 2436u;   /* 1/3=2436 full, 2=2340 */
        p[0x28/4] = re;
        sslt_wr_re = re;
    }
    if (outv > 0) {
        p[0x1c/4] = (uint32_t)outv;
        sslt_wr_out = (uint32_t)outv;
    }
    if (rea >= 1 || outv > 0) sslt_applied++;
}

/* === BUILD 3 (2026-06-02) — develop MAIN-V recon hook @ 0x00183FE0 ============
 * ssdevProcessJob FUN_00183F58 fills OUT struct @0x46690 from the dequeued job:
 *   0x183FD8 ldr r1,[r0,#0x44]   (r0 = job ptr; r1 = MAIN develop V = job+0x44)
 *   0x183FE0 str r1,[r4,#0x04]   (r4 = OUT base 0x46690; OUT+0x04 = V)  <- HOOK
 *   0x183FE4 ldr r1,[r0,#0x48]   (next field)  word@FE0 = 0xE5841004
 * Ghidra-confirmed (rom5d3ff): OUT+0x04 = param_2[1] of the SOLE marshaller
 * caller FUN_0034310C; marshaller reads it into BOTH payload V slots (P+0x24
 * base, P+0x28 base+ROM-delta) -> g_config per-record region V family
 * (gc+0x144/+0x164/+0x188; EEKO scaler multiplicand gc+0x164). So OUT+0x04 is
 * the single UPSTREAM funnel for the develop/region 1274-V family. Different
 * from vssdev (@0xFF3432F8 patches the per-region WINDOW V p[0xc]/p[8]); this
 * is the MAIN V one stage upstream.
 *
 * LOG-FIRST per 3-lens adversarial verdict (wf wzjdm3f7r): develop-V alone
 * leaves the compositor 1280-family (gc+0x44/+0x46) + EEKO ratio table native
 * -> predicted desync freeze. So BUILD 3 = recon ONLY (pure reads, zero side
 * effect, auto-on per feedback_auto_arm_default). Captures native main-V + job
 * geometry (job+0x40/44/48/4c/50) + OUT base + crop_preset(enum)/index per
 * dispsize X1/X5/X10. PATCH path present but NOT menu-reachable (build3_arm
 * default 0, no menu entry) -> cannot raise V until a g_config dump diff proves
 * the V families track. PATCH gate = crop_preset==17 (runtime) && X1, clamp
 * <=1664 (verdict: <1950 empirical-clean). ========================== */
/* FIX 2026-06-02 (pt0001 ir=8 = E_PATCH_OLD_VALUE_MISMATCH): FUN_00183F58 is
 * ROM-RESIDENT (Ghidra low addr 0x00183F58 → runtime ROM = +0xFF000000 =
 * 0xFF183F58, < RAM_OFFSET 0xFF9F07C0). Patch the ROM addr like the other
 * develop hooks (v246 0xFF491988, vSRC 0xFF492390, vssdev 0xFF3432F8), NOT the
 * Ghidra low addr. First build used 0x00183FE0 → mismatch → install failed. */
#define B3_HOOK_ADDR  0xFF183FE0   /* = Ghidra 0x00183FE0 + 0xFF000000 (ROM-resident) */
#define B3_HOOK_ORIG  0xE5841004   /* str r1,[r4,#0x04] (Ghidra+memory-read confirmed) */
#define B3_VMAX       1664         /* hard clamp ceiling */

extern int __attribute__((weak)) crop_preset;   /* crop_rec enum, =17 for CROP_PRESET_1x3 */

volatile int      build3_arm     = 0;   /* 0 = recon-only (NO patch). 2 = PATCH (not menu-exposed in B3). */
volatile int      build3_target  = 0;   /* PATCH target V; only raises if >native and <=B3_VMAX */
static volatile int      build3_install_ret = -1;
static volatile uint32_t build3_hits       = 0;
static volatile uint32_t build3_writes     = 0;
static volatile uint32_t build3_last_caller = 0;
static volatile uint32_t build3_out_base   = 0;   /* regs[4]; expect 0x46690 */
/* per-dispsize last-value capture (X1=0, X5=1, X10/other=2) */
static volatile uint32_t b3_seen[3]    = {0,0,0}; /* native main V (=job+0x44) */
static volatile uint8_t  b3_ds[3]      = {0,0,0};
static volatile uint8_t  b3_cp[3]      = {0,0,0}; /* crop_preset enum (expect 17 in 1x3) */
static volatile uint8_t  b3_cpi[3]     = {0,0,0}; /* crop_preset_index */
static volatile uint32_t b3_geom[3][6] = {{0}};   /* job+0x40,+0x44(V),+0x48,+0x4c,+0x50(H), OUTbase */

static int b3_slot_for(int ds)
{
    if (ds <= 1) return 0;             /* X1 */
    if (ds >= 2 && ds <= 4) return 1;  /* X5 region */
    return 2;                          /* X10 / other */
}

static void build3_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    build3_hits++;
    uint32_t job = regs[0];            /* job descriptor ptr (local_14) */
    uint32_t v   = regs[1];            /* MAIN V about to store to OUT+0x04 */
    build3_out_base    = regs[4];
    build3_last_caller = (uint32_t)PATCH_HOOK_CALLER();
    int ds   = lv_dispsize;
    int slot = b3_slot_for(ds);
    /* --- recon (pure reads) — always on, zero camera side-effect --- */
    b3_seen[slot] = v;
    b3_ds[slot]   = (uint8_t)ds;
    b3_cp[slot]   = (uint8_t)WEAK_READ(crop_preset);
    b3_cpi[slot]  = (uint8_t)WEAK_READ(crop_preset_index);
    if (job && !(job & 3)) {
        volatile uint32_t* j = (volatile uint32_t*)job;
        b3_geom[slot][0] = j[0x40/4];
        b3_geom[slot][1] = j[0x44/4];   /* = v */
        b3_geom[slot][2] = j[0x48/4];
        b3_geom[slot][3] = j[0x4c/4];
        b3_geom[slot][4] = j[0x50/4];   /* H */
    }
    b3_geom[slot][5] = regs[4];         /* OUT base */
    /* --- PATCH (NOT menu-reachable in BUILD 3; build3_arm stays 0) --- */
    if (WEAK_READ(build3_arm) == 2 &&
        WEAK_READ(crop_preset_index) == 1 /* B46: was crop_preset==17 — enum .bss@0x4 collides w/ index .data@0x4 in .sym => cam_dump weak-reads wrong value (b4w=0). index is reliably exported (CONFIG_INT). [[project_coherent_state_verified_2026_06_05]] */ && ds == 1) {
        int t = WEAK_READ(build3_target);
        if (t > (int)v && t <= B3_VMAX) {   /* RAISE only, clamp ceiling */
            regs[1] = (uint32_t)t;
            build3_writes++;
        }
    }
}

/* === BUILD 3c (2026-06-02) — marshaller GEOMETRY recon @0xFF34310C ===========
 * B3 (ssdevProcessJob OUT+0x04) was empirically BUFFER POINTERS (0x4xxxxxxx),
 * NOT V. The GEOMETRY is filled into the SAME OUT struct (0x46690) by a DIFFERENT
 * fn — ssdevProcessPath FUN_00184068 — at OUT+0x40/+0x44/+0x48 from a MODE-INDEXED
 * table (modebase + 0x28a0/0x28a4/0x28a8, modebase=FUN_0016a09c(job+0x14)) + the
 * window sub-struct at OUT+0x4c (&local_30 via FUN_003426f4). Then it calls the
 * marshaller FUN_0034310C(param_1, param_2=0x46690). Hook the marshaller ENTRY
 * (ROM 0xFF34310C = Ghidra 0x0034310C +0xFF000000; prologue stmdb {r4,r5,r6,lr}
 * = 0xE92D4070; vssdev hooks the same fn at +0x1EC) where param_2 geometry is
 * fully populated, and DUMP OUT+0x40..0x6c + the window sub-struct WIDE per
 * dispsize; scan for V=1274(0x4fa)/1280(0x500), H=1904(0x770). PURE RECON. */
#define B3M_HOOK_ADDR 0xFF34310C
#define B3M_HOOK_ORIG 0xE92D4070   /* stmdb sp!,{r4,r5,r6,lr} (memory-read confirmed) */
static volatile int      b3m_install_ret = -1;
/* === B801 (2026-08-15) — FRAME TRIGGER hook: ssdevProcessPath FUN_00184068 =====
 * Freeze diagnóza (B800): pending maska konstantní 0 → develop path se nespouští
 * per-frame. Statická Ghidra x-ref na 184068 = [] (volán nepřímo). Dynamický hook =
 * spolehlivě změří, JESTLI a JAK ČASTO se ssdevProcessPath volá v applied stavu.
 * ARM prologue 0xE92D4070. r0=param_1, r1=param_2, r2=param_3 (job bit → pending maska).
 * Lehký (per-frame hot): jen counter + p3 OR + poslední ms + rate okno.
 * (Countery deklarované nahoře u fullset extern — BBOX je čte dřív v souboru.) */
static void fp_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    (void)stack; (void)pc;
    fp_hits++;
    fp_p3_or |= regs[2];
    uint32_t now = (uint32_t)get_ms_clock();
    if (fp_prev_ms) { uint32_t g = now - fp_prev_ms; if (g > fp_max_gap && g < 100000) fp_max_gap = g; }
    fp_prev_ms = now;
    fp_last_ms = now;
}
static void cp_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    (void)stack; (void)pc;
    cp_hits++;
    cp_p2_last = regs[1];             /* param_2 = error code */
    if (regs[1] != 0) cp_p2_err++;
    cp_last_ms = (uint32_t)get_ms_clock();
}
/* === B817 (2026-08-16) — RSHD ratio PASSIVE recon (FUN_00345680 @0xFF345680) ==========
 * Workflow wqaz0z594 PROVED (2x high Ghidra + adversarial): the SSLT scaler ch13/14 (C0F38)
 * is CROP-ONLY vertically -> decimate-to-fit is NOT viable there (refuted our old premise).
 * The real vertical ratio is FUN_00345680's param_4, stored to RAM @0x0002D354 (never MMIO,
 * so invisible to all four engio hooks -> that is why B814-816 raising the read window alone
 * only cropped/starved). Decomp: C0F08548=(p1-p3)|(p2-1)<<16 (p1=0x820,p3=4,p2=V);
 * RAM[0x2D354+4]=p4&ffff0000|p3*(p4&ffff) (fractional DDA step); RAM[+8]=p4 (full ratio).
 * This passive hook captures the NATIVE ratio+V per X1/X5/X10 -> reveals the 2:1 encoding and,
 * with B816 armed (Hiv=2339 held), whether the raise changes p2 (V rows delivered into RSHD).
 * Zero-risk: read-only, no substitution. [[project_sslt_cropOnly_rshd_ratio_2026_08_16]] */
static volatile uint32_t b3m_hits  = 0;
static volatile uint32_t b3m_p2    = 0;            /* param_2 base (expect 00046690) */
static volatile uint32_t b3m_out[3][12] = {{0}};   /* OUT+0x40..0x6c per dispsize */
static volatile uint32_t b3m_win[3][8]  = {{0}};   /* *(OUT+0x4c) window sub-struct +0x00..0x1c */
static volatile uint8_t  b3m_ds[3]   = {0,0,0};
static volatile uint32_t b3m_p183[3] = {0,0,0};    /* param_1[0x83] mode idx */
static volatile uint32_t b3m_p185[3] = {0,0,0};    /* param_1[0x85] stage (0=init,1=run) */
/* OMNIBUS-B disambiguation: dump OUT+0x00..0x1c (incl OUT+0x04) at marshaller entry
 * per dispsize, + a DEDICATED capture of the [0x85]==0 INIT/reconfigure call (where
 * geometry handle[0x1d]=param_2[1] is set). Resolves "OUT+0x04 = buffer vs V". */
static volatile uint32_t b3m_lo[3][8]   = {{0}};   /* OUT+0x00..0x1c per dispsize */
static volatile uint8_t  b3m_init_seen  = 0;
static volatile uint8_t  b3m_init_ds    = 0;
static volatile uint32_t b3m_init_lo[8] = {0};     /* OUT+0x00..0x1c on the [0x85]==0 init call */
/* BUILD 30 (2026-06-03) — does the LIVE conversion handle (param_1 of FUN_0034310c,
 * the 1303-hit branch) hold the per-mode preview V (1280@X1/784@X5)? Resolver claimed
 * handle+0x6c/+0x70 carry the conversion V (= G2 gap, never captured: B3M reads only
 * param_2=OUT). Empirically OUT+0x40/+0x44=0 + OUT+0x04=buffer-ptr → V is NOT in OUT.
 * So scan param_1[0..0x218] for any word whose lo16 or hi16 in [780,1290] (covers
 * 784/1146/1152/1274/1280/1287/1288), record off+val per dispsize + explicit slots. */
static volatile uint16_t b3m_p1off[3][12] = {{0}};
static volatile uint32_t b3m_p1val[3][12] = {{0}};
static volatile uint8_t  b3m_p1n[3]       = {0,0,0};
static volatile uint32_t b3m_p1v[3][4]    = {{0}}; /* explicit +0x6c,+0x70,+0x15c,+0x164 */

static void b3m_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    b3m_hits++;
    uint32_t p1 = regs[0];
    uint32_t p2 = regs[1];            /* = 0x46690 OUT struct */
    b3m_p2 = p2;
    int ds = lv_dispsize;
    int slot = b3_slot_for(ds);
    b3m_ds[slot] = (uint8_t)ds;
    if (p2 && !(p2 & 3)) {
        volatile uint32_t* o = (volatile uint32_t*)p2;
        for (int i = 0; i < 8; i++)  b3m_lo[slot][i]  = o[i];            /* OUT+0x00..0x1c */
        for (int i = 0; i < 12; i++) b3m_out[slot][i] = o[(0x40/4) + i]; /* OUT+0x40..0x6c */
        uint32_t win = o[0x4c/4];     /* window sub-struct ptr (param_2[0x13]) */
        if (win && !(win & 3)) {
            volatile uint32_t* w = (volatile uint32_t*)win;
            for (int i = 0; i < 8; i++) b3m_win[slot][i] = w[i];
        }
    }
    if (p1 && !(p1 & 3)) {
        volatile uint32_t* pp = (volatile uint32_t*)p1;
        b3m_p183[slot] = pp[0x83];
        b3m_p185[slot] = pp[0x85];
        /* BUILD 30 — explicit resolver-claimed conversion-V slots + full V-field scan */
        b3m_p1v[slot][0] = pp[0x6c/4];
        b3m_p1v[slot][1] = pp[0x70/4];
        b3m_p1v[slot][2] = pp[0x15c/4];
        b3m_p1v[slot][3] = pp[0x164/4];
        {
            int n = 0;
            for (int off = 0; off < 0x218 && n < 12; off += 4) {
                uint32_t v = pp[off >> 2];
                uint32_t lo = v & 0xFFFF, hi = (v >> 16) & 0xFFFF;
                if ((lo >= 780 && lo <= 1290) || (hi >= 780 && hi <= 1290)) {
                    b3m_p1off[slot][n] = (uint16_t)off;
                    b3m_p1val[slot][n] = v;
                    n++;
                }
            }
            b3m_p1n[slot] = (uint8_t)n;
        }
        /* dedicated INIT-call capture ([0x85]==0 = full path setup = reconfigure) */
        if (pp[0x85] == 0) {
            b3m_init_seen = 1;
            b3m_init_ds   = (uint8_t)ds;
            if (p2 && !(p2 & 3)) {
                volatile uint32_t* o = (volatile uint32_t*)p2;
                for (int i = 0; i < 8; i++) b3m_init_lo[i] = o[i];
            }
        }
    }
}

/* === BUILD 34 (2026-06-03) — producer ARM sync hook @0xFF693DF4 (FUN_00693DF4) ==
 * Passive recon: passive reads (V_OV_EYTV/CTRL) saw the producer obj 0x389f4 + target
 * counter ZEROED (transient — only live mid-conversion). This hook fires AT the arm
 * point, so obj holds the populated Σ-size (obj+0x6c=deliverable), seg count (+0x74),
 * delivered (+0x7c), mode (+0x10), and the target ptr (+0x54 → deref = rows EEKO waits).
 * Plus incoming arg regs (r0..r3) for the seg-table/target-ptr. Per dispsize. Gives the
 * real per-mode suite/target NUMBERS for the master-switch. Entry = stmdb {r0-r11,lr}. */
#define B5_HOOK_ADDR 0xFF693DF4
#define B5_HOOK_ORIG 0xE92D4FFF
static volatile int      b5_install_ret = -1;
static volatile uint32_t b5_hits = 0;
static volatile uint32_t b5_obj[3][6]  = {{0}}; /* 6c sum,74 segN,7c deliv,10 mode,*54 tgt,48 edm */
static volatile uint32_t b5_args[3][4] = {{0}}; /* r0..r3 = param_1..4 at entry */
static volatile uint8_t  b5_ds[3] = {0,0,0};
/* BUILD 37 — develop-PLANE enlarge patch state (gated by b4_arm MASTER switch).
 * class8 size 0x280000(1280r)->0x300000(1536r) + class9/10 offsets relocated lockstep.
 * = BUFFER half of the coherent set (V>1280 needs taller plane else err70). */
static volatile int plane_patch_ret = -2;   /* -2=not-attempted; else (r1)|(r2<<8)|(r3<<16) */
static volatile int plane_patched   = 0;

static void b5_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    b5_hits++;
    int slot = b3_slot_for(lv_dispsize);
    b5_ds[slot]     = (uint8_t)lv_dispsize;
    b5_args[slot][0] = regs[0];  b5_args[slot][1] = regs[1];
    b5_args[slot][2] = regs[2];  b5_args[slot][3] = regs[3];
    uint32_t obj = *(volatile uint32_t*)0xFF693948;
    if (obj >= 0x1000 && !(obj & 3)) {
        volatile uint32_t* o = (volatile uint32_t*)obj;
        b5_obj[slot][0] = o[0x6c/4];
        b5_obj[slot][1] = o[0x74/4];
        b5_obj[slot][2] = o[0x7c/4];
        b5_obj[slot][3] = o[0x10/4];
        uint32_t t54 = o[0x54/4];
        b5_obj[slot][4] = (t54 >= 0x1000 && !(t54 & 3)) ? *(volatile uint32_t*)t54 : t54;
        b5_obj[slot][5] = o[0x48/4];
    }
}

/* === BUILD 38 (2026-06-03) — PRODUCER read-height hook @0xFF491720 (LVx1_StartPreproPath) ==
 * ROOT CAUSE (abort trace FUN_00511248): the conversion HANGS waiting for rows the
 * producer never delivers = DELIVERY-TIMEOUT, not overrun. We raised the CONSUMER
 * (g_config content-V via b4) but the PRODUCER read-height stayed native 1274. This
 * is the missing coherent half: param_1[8] (=*(param_1+0x20)) = develop ingest read V
 * → C0F08030 via FUN_00290c80 (binning select >0x1fff). Recon: log native per ds.
 * PATCH (gated b4_arm + 1x3 X1): raise param_1[8] to b4_target so delivered==expected.
 * Couples with the b4 consumer raise on the SAME reconfigure (engio FUN_00290f98). */
/* BUILD 40 — hook relocated 0xFF491720→0xFF491744 to dodge cache-set collision:
 * entry 0xFF491720 = set 0x39 = COLLIDES with vbuf_w 0xFF165F24 (also set 0x39,
 * index=(addr&0x7E0)>>5). 0xFF491744 = set 0x3A = FREE. There r4=param_1 (after
 * cpy r4,r0 @0xFF491728), and it's before the param_1[8]→C0F08030 read @~491bec. */
#define B6_HOOK_ADDR 0xFF491744
#define B6_HOOK_ORIG 0xE594303C   /* ldr r3,[r4,#0x3c]  (bytes 3c3094e5) */
static volatile int      b6_install_ret = -1;
static volatile uint32_t b6_hits        = 0;
static volatile uint32_t b6_native[3]   = {0,0,0};  /* native param_1[8] read-height */
static volatile uint32_t b6_set[3]      = {0,0,0};  /* value we wrote */
/* BUILD 56 — develop-IN param_1 descriptor fields: [8]height,[9]off,[0xc]0x41buf, [0x13..0x1c]SSLT geom (10), [0xa7..0xaa] VRAM_ClearVramPath guards */
static volatile uint32_t b6_fld[3][17]  = {{0}};
static volatile uint8_t  b6_ds[3]       = {0,0,0};

static void b6_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    b6_hits++;
    uint32_t p1 = regs[4];          /* param_1 (in r4 after cpy r4,r0 @0xFF491728) */
    if (!p1 || (p1 & 3)) return;
    int slot = b3_slot_for(lv_dispsize);
    b6_ds[slot] = (uint8_t)lv_dispsize;
    volatile uint32_t* pp = (volatile uint32_t*)p1;
    uint32_t nativev = pp[8];                 /* param_1[8] = read-height V */
    b6_native[slot] = nativev;
    /* BUILD 56 — passive dump of the develop-IN param_1 descriptor field set (the coherent lever +
     * the VRAM_ClearVramPath guard fields BUILD55 tripped). Pure read. */
    {
        static const uint8_t fo[17] = {8,9,0xc, 0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c, 0xa7,0xa8,0xa9,0xaa};
        for (int _i = 0; _i < 17; _i++) b6_fld[slot][_i] = pp[fo[_i]];
    }
    if (WEAK_READ(b4_arm) == 1 && WEAK_READ(crop_preset_index) == 1 /* B46: was crop_preset==17 — enum .bss@0x4 collides w/ index .data@0x4 in .sym => cam_dump weak-reads wrong value (b4w=0). index is reliably exported (CONFIG_INT). [[project_coherent_state_verified_2026_06_05]] */ && lv_dispsize == 1) {
        int t = WEAK_READ(b4_target);
        if (t > (int)nativev && t <= 1536) {
            pp[8] = (uint32_t)t;
            b6_set[slot] = (uint32_t)t;
        }
    }
}

/* === BUILD 61 — engio write hook (FUN_00290c80 @0xFF290C80) = the engio chokepoint (Bilal method).
 * FUN_00290c80(r0=reg, r1=val) first insn = str r1,[r0]. Hook entry, EARLY-RETURN unless reg==0xC0F13068
 * (= develop EXPECTED-COUNT register; high16 = per-mode height 2339 X1/1079 X10, the value BUILD59 missed).
 * dev_dec_arm: 1=log-only (rate/clobber + val), 2=mild (high16 -= dev_dec_sub), 3=full (high16 >> 1 ~1170).
 * Gated 1x3 X1 + high16 in count band [0x900,0x960] (only patch the count write, not other C0F13068 writes).
 * Modifies regs[1] (arg substitution — precedent: v238/vbuf hooks). CH19 setedmac hook does the matching
 * EDMAC decimation under the SAME dev_dec_arm => coherent. [[project_record_safe_develop_downscale_2026_06_09]] */
/* BUILD 89 (2026-07-03) — 2:1 SENSOR BIN proof. [[project_b86_88_develop_ruled_out_2026_07_03]]
 * V_CASCADE lokalizoval crop: 1x3 C0F08030 sensor read=3514, Hiv window=1317 → čte 3514, okno
 * bere top 1317 = crop. 2:1 bin (C0F08030 3514→1757 + C0F08024|=0x100 + C0F08038=0x400) → full
 * active ~2378→1189 < 1317 → full FOV se vejde do okna = uncrop. Ride Canon engio (coherent).
 * ⚠️ RECORD-DESTRUCTIVE proof (C0F08030 shared s raw); finál = preview-only tap. Gate 1x3 X1. */
extern volatile int __attribute__((weak)) bin_arm;
static volatile uint32_t bin_hits30 = 0, bin_hits24 = 0, bin_hits38 = 0;  /* engio wrote each reg? */
static volatile uint32_t bin_nat30 = 0, bin_new30 = 0;                     /* native/patched C0F08030 */
static volatile uint32_t bin_applied = 0;

/* === BUILD 90 — EEKO LV-S vertical SQUEEZE via SOURCE table (0x01E4C52C), not MMIO ==========
 * C0F11ACC (YUV_LV_S_V) is built by EEKO FUN_00017186 from per-mode table 0x01E4C52C, indexed
 * by state 0x01E8053C: base = 0x01E4C52C + [0x10]*0x488 + [0x14]*0xE8. Dump-verified active in
 * 1x3 X1 = idx1/sub4 @ 0x01E4CD54 (mi1=1 mi2=4, stable 3 dumps). Vertical scale (FUN_00005c90):
 * out_V = in_V * te[0x50]/te[0x54]; shrink when te[0x50] < te[0x54]; AC8=0(shrink),
 * ACC = te[0x54] | te[0x50]<<16. Native 1/1 = bypass (ACC=0, live-verified). Derived 2:1 target
 * te[0x50]=16 te[0x54]=32 -> ACC=0x00100020 (fits full FOV ~2378 under YUV wall 1280; matches
 * B62/B89 2:1). Leave te[0x48]/[0x4c]=1/1 (horizontal bypass). SOURCE-table patch (EEKO recompute
 * READS it) vs lesrsz_arm MMIO poke (EEKO clobber). Write in b4_hook (per reconfigure, B77 pattern:
 * ARM write to sibling 0x01E4C284 reached EEKO). PREVIEW-ONLY (raw untouched). Gate 1x3 X1. */
/* === BUILD 100 (2026-07-30) — DISPLAY-STAGE resizer (VRAM path), the out!=in stage
 * that lives AFTER EEKO. [[project_display_stage_vram_resizer_2026_07_30]]
 * Chain: VRAM_StartVramPath -> EekoYuvToVramPath core FUN_00694300 -> FUN_0068B8A0 (V)
 * which builds an 8-dword descriptor (FUN_0068B1F8) and commits it with
 *     EngDrvOuts(0xC0F11AC8, desc, 8)      <- FUN_00290DA4(r0=base, r1=buf, r2=count)
 * The H twin uses base 0xC0F11A88. This commit is NOT the {addr,val} pair-list API
 * FUN_00290F98, which is why crop_rec's engio_write_hook never saw these writes.
 * Descriptor layout (from the builder):
 *   +0x00 dir: 0 = DOWN(out<in), 1 = UP, 0x80000000 = 1:1 BYPASS  (X1 sits here)
 *   +0x04 ratio pack = (num << 16) | den, out = in * num/den      (= C0F11ACC)
 *   +0x08 phase/step = (((0x2800 << shift)/num + 5)/10) & 0x3ff | shift << 16
 *   +0x10 out-1     +0x14 (in_H-1) | (in_V-1) << 16
 * Measured live: X5 runs dir=1 ratio=0x0020002d (32/45); X1 dir=0x80000000 ratio=0.
 * Desqueeze for 1x3 (3 columns binned => image compressed horizontally) = shrink V,
 * and we express it as 32/(32*N) so the phase/step stays in the same numeric regime
 * as Canon's own working X5 config instead of an untested extreme.
 * PASSIVE half is always on: captures both blocks' descriptors per zoom level, so one
 * dump in X1 + one in X5 hands us Canon's working reference verbatim. */
#define VRZ_HOOK_ADDR 0xFF290DA4      /* EngDrvOuts; cache idx 0x5A0 = free */
#define VRZ_HOOK_ORIG 0xE92D47FC      /* stmdb sp!,{r2-r10,lr} — verified ROM 0x290da4 */
#define VRZ_BASE_V    0xC0F11AC8u
#define VRZ_BASE_H    0xC0F11A88u
extern volatile int __attribute__((weak)) vrz_arm;   /* 0=off 1=log 2=V/2 3=V/3 */
static volatile int      vrz_install_ret = -1;
static volatile uint32_t vrz_hits    = 0;   /* EngDrvOuts calls seen (any base) */
static volatile uint32_t vrz_seen_v  = 0;   /* calls with base == C0F11AC8      */
static volatile uint32_t vrz_seen_h  = 0;
static volatile uint32_t vrz_applied = 0;
static volatile uint32_t vrz_dv[3][8] = {{0}};  /* V descriptor per slot x1/x5/x10 */
static volatile uint32_t vrz_dh[3][8] = {{0}};  /* H descriptor per slot           */
static volatile uint8_t  vrz_ds[3]    = {0,0,0};
static volatile uint32_t vrz_wr[8]    = {0};    /* what we substituted, last time  */
static void FAST vrz_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    vrz_hits++;
    uint32_t base = regs[0];
    /* B770 — 13068/26910/26918 trio forensics ON THE EXISTING EngDrvOuts hook
     * (B769's new hook failed E_PATCH_ALREADY_PATCHED: this vrz hook has owned
     * 0xFF290DA4 since B100). Range-check BEFORE the base early-out; log-only
     * (value/block/caller-LR of the writer call site). */
    {
        uint32_t cnt = regs[2];
        uint32_t* d  = (uint32_t*)regs[1];
        if (cnt <= 0x400 && d && !((uint32_t)d & 3)) {
            for (int i = 0; i < 3; i++) {
                uint32_t t = engf_targets[i];
                if (t >= base && t < base + cnt * 4) {
                    eo_hits[i]++; eo_val[i] = d[(t - base) / 4];
                    eo_start[i] = base; eo_cnt[i] = cnt; eo_lr[i] = regs[13];
                }
            }
        }
    }
    if (base != VRZ_BASE_V && base != VRZ_BASE_H) return;   /* cheap early-out */
    uint32_t* buf = (uint32_t*)regs[1];
    if (!buf || ((uint32_t)buf & 3)) return;
    int slot = b3_slot_for(lv_dispsize);
    vrz_ds[slot] = (uint8_t)lv_dispsize;
    if (base == VRZ_BASE_H) {
        vrz_seen_h++;
        for (int i = 0; i < 8; i++) vrz_dh[slot][i] = buf[i];
        return;
    }
    vrz_seen_v++;
    for (int i = 0; i < 8; i++) vrz_dv[slot][i] = buf[i];
    int a = WEAK_READ(vrz_arm);
    if (a < 2 || WEAK_READ(crop_preset_index) != 1 || lv_dispsize != 1) return;
    /* substitute a vertical DOWN-scale in place, before EngDrvOuts copies it out */
    uint32_t n   = (a == 2) ? 2 : 3;
    uint32_t num = 32, den = 32 * n;
    uint32_t in_v = ((buf[5] >> 16) & 0xFFFF) + 1;
    buf[0] = 0;                                   /* DIR_DOWN (was 0x80000000)   */
    buf[1] = (num << 16) | den;                   /* C0F11ACC ratio pack         */
    buf[2] = (buf[2] & 0xFFFF0000u) | 0x20u;      /* phase for num=32, keep shift */
    if (in_v > n) buf[4] = (in_v / n) - 1;        /* out-1                        */
    for (int i = 0; i < 8; i++) vrz_wr[i] = buf[i];
    vrz_applied++;
}

/* BUILD 101 — LESRSZ complete-entry write (block lives in b4_hook) */
extern volatile int __attribute__((weak)) sqf_arm;   /* 0=off/restore 1=log 2=V/2 3=V/3 */
static volatile uint32_t sqf_nat[19]  = {0};
static volatile uint32_t sqf_saved    = 0;
static volatile uint32_t sqf_addr     = 0;
static volatile uint32_t sqf_base     = 0;
static volatile uint32_t sqf_out_v    = 0;
static volatile uint32_t sqf_applied  = 0;
static volatile uint32_t sqf_restored = 0;
static volatile uint32_t sqf_skipped  = 0;   /* B103: armed b4 calls blocked by content gate */
static volatile uint32_t sqf_gc       = 0;   /* B105: payload +0x164 (g_config V) patches */
/* BUILD 99 — desqueeze via g_config inH (+0x15c); block lives in b4_hook */
extern volatile int __attribute__((weak)) inh_arm;   /* 0=off/restore 1=log 2=H/2 3=H/3 */
static volatile uint32_t inh_applied  = 0;
static volatile uint32_t inh_restores = 0;
static volatile uint32_t inh_live     = 0;
static volatile uint32_t inh_wr       = 0;
/* BUILD 98 — EEKO ratio desqueeze w/o HW-RSZ enable (block lives in b4_hook) */
extern volatile int __attribute__((weak)) dsq_arm;   /* 0=off/restore 1=log 2=gate proof 3=H/3 */
static volatile uint32_t dsq_applied   = 0;
static volatile uint32_t dsq_nop_w     = 0;
static volatile uint32_t dsq_restores  = 0;
static volatile uint32_t dsq_bl_live   = 0;
static volatile uint32_t dsq_g1_seen   = 0xEE;
static volatile uint32_t dsq_tbl_live[4] = {0,0,0,0};
extern volatile int __attribute__((weak)) eeko_sq_arm;  /* 0=off/restore 1=log 2=2:1 3=mild1.5 */
#define SQ_STATE_BASE   0x01E8053C
#define SQ_TBL_BASE     0x01E4C52C
static volatile uint32_t sq_base    = 0;   /* active entry addr (0x01E4CD54 expected) */
static volatile uint32_t sq_idx1    = 0xFFFFFFFF, sq_idx2 = 0xFFFFFFFF;
static volatile uint32_t sq_nat50   = 0xFFFFFFFF, sq_nat54 = 0xFFFFFFFF;  /* captured native */
static volatile uint32_t sq_wr50    = 0, sq_wr54 = 0;                     /* last written */
static volatile uint32_t sq_applied = 0, sq_restored = 0;
static volatile uint32_t sq_acc_live = 0, sq_ac8_live = 0;               /* C0F11ACC/AC8 follow */
static volatile uint32_t sq_paddr   = 0;   /* addr we actually patched (restore target, not live sb) */
static volatile int      sq_patched = 0;                                  /* 1 if tbl currently patched */

/* B771 — synchronous inline substitution at the 4FA9E8 commit chokepoint.
 * Fires at function ENTRY: patch the RAM pair-list, then the displaced original
 * loop commits the substituted values to HW+shadow atomically. Val-match exact,
 * full-armed-set gate; hybrids (X5 values) never match => native = safe. */
/* B772 — SUBSTITUTION DISABLED pending list-format verification: the Err70
 * right after arming+LV-return had elst as the ONLY new active code, and the
 * 0x004FB37C interpretation (runtime RAM literal vs Ghidra base-0 artifact)
 * is UNVERIFIED (ROM offset 0x4fb37c holds no pair list). This build only
 * CAPTURES: first 8 (addr,val) pairs + counters, read-only, walk bounded. */
static volatile uint32_t elst_cap[16] = {0};
static void FAST elst_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    elst_calls++;
    volatile uint32_t * pl = (volatile uint32_t *) ELST_LIST_ADDR;
    uint32_t n = 0;
    for (; pl[0] != 0xFFFFFFFFu && n < 512; pl += 2, n++) {
        if (n < 8) { elst_cap[n*2] = pl[0]; elst_cap[n*2+1] = pl[1]; }
        if (pl[0] == 0xC0F13068u)      elst_seen13++;
        else if (pl[0] == 0xC0F08184u) elst_seen184++;
    }
    if (n > elst_pairs_max) elst_pairs_max = n;
}

/* B769 — passive forensics handlers (decl block at ENGB/ENGO_HOOK_ADDR).
 * regs = &saved r0..r12,lr (trampoline) => regs[13] = caller LR. NO writes. */
static void engb_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    engb_total++;
    uint32_t r = regs[0];
    for (int i = 0; i < 3; i++)
        if (r == engf_targets[i]) {
            eb_hits[i]++; eb_mask[i] = regs[1]; eb_val[i] = regs[2];
            eb_lr[i] = regs[13];
        }
}
static void engio_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    engio_total++;
    uint32_t r = regs[0];
    /* B777b — DISPLAY liveness pulse. The B777 freeze detector keyed on m578_seen
     * and never fired (frz=0) even though the preview was stalled: the MARV writer
     * keeps ticking regardless, so it counts "develop alive", not "frames reach the
     * screen". C0F3B014 is written per displayed frame by the EEKO compositor
     * (dump-proven: V_OV_254 ring, lr=01e08c13, one entry per frame with rising
     * timestamps), so it stops exactly when the display stage stalls — which is the
     * failure we keep chasing. One compare on the hot path. */
    if (r == 0xC0F3B014) v777_disp_pulse++;
    /* B786 — mi hold ALSO here, the highest-rate path we own (~800k calls/dump vs
     * ~70/s in setedmac). The diff of the applied state shows why it is needed:
     * V_OV_TE2T_ACT reads mi=(4,0) in both alive and frozen, but V739_SQF — the
     * LESRSZ/VRAM consumer — computes its base from (5,0) in alive and from (1,4)
     * in frozen. Alive flaps between two X5-family values; we flap between 4 and the
     * X1 native 1, and whichever consumer samples the 1 configures itself for
     * 1904/1274 (hence V739_ENT still showing the X1 bypass entry). saw1=1 proves
     * the excursions are real but rare, so they have to be closed at the finest
     * granularity available, not chased at 5 or 70 Hz. */
    /* B796 — engio (nejrychlejší) mi hold. L8: force mi1=5 (přepiš cokoli !=5→5 v
     * armed X1); L<8: stávající (jen X1-nativ 1→4).
     * B803 SAFETY: force mi=5 JEN v čistém ustáleném X1 (lv_dispsize==1 A pdm zoom==1).
     * Hard freeze 2026-08-15 = force mi=5 prosákl do zoom X1→X5 přechodu → kolize →
     * celá kamera zamrzla (baterka). lv_dispsize==1 navíc k tier_a to uzavře. */
    if (WEAK_READ(fullset_arm) >= 4 && v777_tier_a()) {
        uint32_t em1 = MEM(0x01E8053C + 0x10);
        if (WEAK_READ(fullset_arm) >= 8) {
            if (em1 != 5u && lv_dispsize == 1) { MEM(0x01E8053C + 0x10) = 5u; mi_hook_writes++; }
        } else if (em1 == 1u) {
            MEM(0x01E8053C + 0x10) = 4u;
            mi_saw1++;
            mi_hook_writes++;
        }
    }
    /* B830 — user idea: force mi1=5 (X5 develop entry) in NATIVE x5. The old "force mi=5"
     * dead end was in X1 (ds=1) where the X5 develop loop physically doesn't run -> killed
     * trigger. Here we are NATIVELY in x5 (ds=5, loop runs), so forcing mi1=5 should stick.
     * Fixes the split (develop falls to mi1=1 = X1 entry cd54 -> ghosting). Gated on the
     * x5_1x3 experiment level 2. Value-match: only push 1->5 (leave 4/5 alone). */
    if (WEAK_READ(x5_1x3_arm) >= 2 && lv_dispsize == 5) {
        uint32_t em1x = MEM(0x01E8053C + 0x10);
        if (em1x == 1u) { MEM(0x01E8053C + 0x10) = 5u; mi_hook_writes++; }
    }
    /* B794 — dynamic transition watch (see wt_check). Armed only, hot path, read-only
     * record of state-word transitions + phase. Answers empirically what static x-ref
     * cannot: WHEN mi1 becomes 6 (X10) and WHEN APP sticks at 0x07, in which phase. */
    if (WEAK_READ(fullset_arm) >= 1) {
        uint32_t st = 0x01E8053C;
        wt_check(0, MEM(st + 0x10));   /* mi1 */
        wt_check(1, MEM(st + 0x14));   /* mi2 */
        wt_check(2, MEM(st + 0x2c));   /* APP */
        wt_check(3, MEM(st + 0x28));   /* REQ */
        wt_check(4, MEM(st + 0x90));   /* dyn90 */
        wt_check(5, MEM(st + 0x98));   /* zoom-crop-window dim1 */
        wt_check(6, MEM(st + 0x9c));   /* zoom-crop-window dim2 */
        wt_check(7, v798_pend_mask()); /* B800: pending stage-job maska přes čas — kmitá=pipeline běží (freeze v LCD), konstantní=stojí */
        /* B809 — geometry settling order: these MATCH alive at steady-state
         * (alive-diff), but their SEQUENCE relative to mi1/APP flips is the
         * suspected path/order difference. shamem_read = engio shadow = last
         * committed value. DECIMATED (every 16th engio write): they only change
         * at reconfigure (a burst), so 1/16 still catches the burst order while
         * keeping the hot 290C80 path (~800k/dump) unperturbed. */
        static uint32_t wt_geo_div = 0;
        if ((++wt_geo_div & 0xF) == 0) {
            uint32_t te = v777_te2_entry();
            wt_check(8,  shamem_read(0xC0F08184));           /* Hiv develop-in window (1600 held) */
            wt_check(9,  shamem_read(0xC0F38024) >> 16);     /* develop CH0 window V (1317 native) */
            wt_check(10, te);                                /* te2 active entry base (mi selection result) */
            wt_check(11, MEM(te + 8) & 0xFFFFu);             /* te2 entry V (1080 alive) */
            wt_check(12, MEM(0x01E81A80 + 0x164) & 0xFFFFu); /* g_config develop-out V (0438=1080) */
        }
    }
    /* BUILD 89 — 2:1 sensor bin (gated bin_arm + 1x3 X1), ride Canon engio write. */
    if (WEAK_READ(bin_arm) >= 1 && lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
        uint32_t v = regs[1];
        if (r == 0xC0F08030) {
            bin_hits30++; bin_nat30 = v;
            if (v >= 0xC00 && v <= 0x1000) {          /* full 1x3 read ~3514 (0xdba) */
                regs[1] = v >> 1;                      /* halve = 2:1 bin */
                bin_new30 = regs[1]; bin_applied++;
            }
        } else if (r == 0xC0F08024) {
            bin_hits24++;
            regs[1] = v | 0x100;                        /* bin-enable flag */
        } else if (r == 0xC0F08038) {
            bin_hits38++;
            regs[1] = 0x400;
        }
    }
    /* BUILD 97 — E24 photo darkframe substitution at the single-reg engio chokepoint
     * (Bilal method proper): B96 direct write proved a RECURRING writer re-asserts
     * C0F26808=0x01bd2c78 faster than 5Hz (reverts ≈ every tick) and it updates the
     * ICU shadow too -> the writer flows through the ICU engio path -> substitute
     * inline on every write. e24_eng_hits (unconditional) = writer rate diagnostic. */
    if (r == 0xC0F26808) {
        e24_eng_hits++;
        if (WEAK_READ(e24_arm) >= 1 && lv_dispsize == 1
            && WEAK_READ(crop_preset_index) == 1 && regs[1] == 0x01bd2c78u) {
            regs[1] = 0x4188F800u;
            e24_eng_subs++;
        }
    }
    /* B741 — HIV develop-ingest window raise, single-reg path (twin of the crop_rec
     * engio_write_hook list block; the seen counters decide which path the ROM tbl
     * 0x0095c028 commit actually uses). Value-matched on the native 1317 forms. */
    if (r == 0xC0F08184 || r == 0xC0F26810) {
        int ha = WEAK_READ(hivw_arm);
        if (ha >= 1 && lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
            uint32_t tgt = 0;
            switch (ha) { case 2: tgt = 1600; break; case 3: tgt = 2000; break; case 4: tgt = 2339; break; }
            if (r == 0xC0F08184) {
                hivw_e_seen184++;
                if (tgt && regs[1] == 0x525u) { regs[1] = tgt; hivw_e_subs184++; }
            } else {
                hivw_e_seen810++;
                if (tgt && (regs[1] >> 16) == 0x525u) {
                    regs[1] = (tgt << 16) | (regs[1] & 0xFFFFu);
                    hivw_e_subs810++;
                }
            }
        }
    }
    /* B815 — C0F38024 develop CH0 read-window V HOLD on the REAL commit path.
     * Ghidra-derived (see counter decl): C0F38024 is EngDrvOut'd here at 290C80,
     * never in a 290F98 batch list (B814 d38s=0/0 = the list-hold missed it).
     * Native hi16 = 0x525 (1317); the W-coherent set needs it to match the Hiv
     * window (C0F08184 = 2339) so develop reads the full FOV height. Mirrors the
     * proven hivw val-match: seen unconditionally (path/rate + real form), subst
     * gated on the same d2f_src>=2 arm as the crop_rec producer half + 1x3 X1. */
    if (r == 0xC0F38024) {
        d38_e_seen++;
        d38_e_last = regs[1];
        /* B816 — anyDS: B815 test (id=815) proved d38e=14/0/5250207 = the write DOES
         * cross this hook 14x with hi16=0x525, but subs=0 because the lv_dispsize==1
         * gate was false at write time. C0F38024 is committed during the develop
         * reconfigure / LV re-init, the exact window where lv_dispsize lies (the
         * B744/B753 race that forced hivw to arm=6 "anyDS"). Drop the ds gate; the
         * hi16==0x525 value-match + d2f_src>=2 (only armed in the 1x3 experiment) +
         * 1x3 preset are identity enough. */
        if (WEAK_READ(d2f_src) >= 2
            && WEAK_READ(crop_preset_index) == 1
            && (regs[1] >> 16) == 0x525u) {
            regs[1] = (2339u << 16) | (regs[1] & 0xFFFFu);   /* 0x05250207 -> 0x09230207 */
            d38_e_subs++;
        }
        /* B842 — x5 WIDTH BLOCK step 2: develop follow for the 6804=0x0566011B framing.
         * B841 recon: Canon's own derivation moved the decoder to 0x0437077F (the standard
         * 1920x1080 template) but left C0F38024 at x5-center 0x056303A7 → top pink noise +
         * frozen bottom. Per-mode pair (x1-1x3 proven): lo=0x11B framing ↔ DFE line 2080
         * → 38024 lo = 0x207 (2080/4-1); V follows the decoder template hi (0x437).
         * Val-matched on the exact native x5 word so disarm/revert is trivial. */
        /* B860 — retarget: verbatim x1-1x3 block (6804=0x0962011B) pairs with x1-1x3's own
         * develop value 0x05250207 (Hiv 1317 x lo 0x207), not the 1080p-template chimera
         * 0x04370207 that matched B841's mixed framing. */
        if (WEAK_READ(x5_1x3_arm) >= 3
            && WEAK_READ(crop_preset_index) == 1
            && regs[1] == 0x056303A7u) {
            regs[1] = 0x05250207u;
            d38_e_subs++;
        }
    }
    /* B817b RSHD sampler REMOVED (B822): it called shamem_read ~12500x/cycle on this hot path
     * (~800k engio writes/dump) -> shadow-lookup cost that grows with runtime = the progressive
     * slowdown the user saw. RSHD is already concluded mode-invariant / not the decimate lever
     * (B818: param_4=0x03030303 same X1/X5/X10), so the sampler was dead weight. rshd_* statics
     * keep their last captured values for the BBOX (stale, harmless). */
    /* B820 — complete sensor-bin decimate set on the 290c80 single-reg path. Producer (C0F08
     * bin encoder, Ghidra-proven) + ALL develop/decoder consumers shrunk to a common V_bin so
     * nothing underruns (B89 froze by leaving consumers native = decoder waits 2340, gets ~1189).
     * Hiv (C0F08184) UNCHANGED = no raise = genuinely new vs every dead freeze attempt. hi16
     * range-rewrite avoids guessing exact native words. X1-only feature, gate lv_dispsize==1.
     * V-1 encoding for count-like regs (13068/38024/42014 proven (X-1)); out-window 38070 = V.
     * B822: cheap early-out on bin_set_arm so the disarmed hot path costs one weak read. */
    if (WEAK_READ(bin_set_arm)) {
        uint32_t vb = bin_set_v();
        if (vb && lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
            uint32_t v = regs[1], hi = v >> 16;
            if (r == 0xC0F08030) {                          /* producer: sensor read >>1 */
                if (v >= 0xC00 && v <= 0x1000) { regs[1] = v >> 1; bset_prod++; }
            } else if (r == 0xC0F08024) {                   /* producer: bin-enable bit */
                regs[1] = v | 0x100; bset_prod++;
            } else if (r == 0xC0F08038) {                   /* producer: base/step */
                regs[1] = 0x400; bset_prod++;
            } else if (r == 0xC0F13068) {                   /* decoder (W-1)|(V-1)<<16, nat V=2340 */
                if (hi >= 0x900 && hi <= 0x950) { regs[1] = ((vb - 1) << 16) | (v & 0xFFFF); bset_cons++; }
            } else if (r == 0xC0F38024) {                   /* develop read window, nat hi=0x525 */
                if (hi >= 0x500 && hi <= 0x540) { regs[1] = ((vb - 1) << 16) | (v & 0xFFFF); bset_cons++; }
            } else if (r == 0xC0F42014) {                   /* develop-read desc, nat hi~0x507 (V-1) */
                if (hi >= 0x500 && hi <= 0x530) { regs[1] = ((vb - 1) << 16) | (v & 0xFFFF); bset_cons++; }
            } else if (r == 0xC0F38070) {                   /* develop out window, nat hi~0x508 (=V) */
                if (hi >= 0x500 && hi <= 0x530) { regs[1] = (vb << 16) | (v & 0xFFFF); bset_cons++; }
            }
        }
    }
    /* === B765 — MARV display-mode flag substitution (the alive/frozen single delta) ===
     * V173 diff morning-ALIVE vs now-FROZEN full-set X1 states = exactly ONE reg:
     * C0F08578 = 0 (alive; X5/X10 MARV mode) vs 0x100 (frozen; true-X1 mode).
     * v250 3-way table: 08578 X1=0x100, X5=0, X10=0. => the WORKING preview is
     * "raised X1 develop + X5-style display downstream" (held 200+ s in the morning
     * run); true-X1 downstream cannot display the raised set (develop keeps running,
     * only display stalls). Writer = per-frame MARV writer FUN_00345808 via this
     * very chokepoint (ca=ff345968) => inline val-match substitution 0x100 -> 0,
     * gated on the FULL armed set (hivw>=5 && sel && rw && 1x3 && X1). v190
     * precedent: writing 08578=0 did not freeze. Counter = live rate diagnostic. */
    /* B768 — substitution disabled, log-only. The B767 Err70 crash stack
     * (ASSERT fInitialize==TRUE, PostPostman.c:243; frames ff344968/ff3449f0)
     * runs through the very MARV/PostPostman writer this was clobbering —
     * zeroing its X1 mode flag mid-transition breaks its init contract.
     * B774 RE-ENABLE at master level 2: the B773 test CLOSED the state matrix —
     * alive needs BOTH 13068=0x0437077f AND 08578=0 (morning-alive had both;
     * B765 "symptom" verdict ran with 13068 still native = incomplete set;
     * today 13068 fixed + 08578=0x100 = still frozen). Init-safety vs B767:
     * only substitute after 45 consecutive gated writes (per-frame writer =>
     * ~1.5 s stable armed X1 LV), counter resets on any gate-red => the MARV
     * init window right after a transition is never touched (B765 precedent:
     * 401 subs in stable LV, no Err70). */
    if (r == 0xC0F08578) {
        m578_seen++;
        if (regs[1] == 0x100u && lv_dispsize == 1
            && WEAK_READ(hivw_arm) >= 5 && WEAK_READ(sel_arm) == 1
            && WEAK_READ(rw_arm) >= 1 && WEAK_READ(crop_preset_index) == 1) {
            m578_subs++;
            /* B775 — the B774 45-consecutive-writes grace NEVER fired: the writer
             * emits 0x100 in only ~5% of 08578 writes (53/1059, interleaved with
             * other values) and every non-matching write reset the streak. Grace
             * dropped entirely = revert to B765 semantics (401 subs, zero crashes,
             * transitions included). B767's Err70 re-attributed: it also ran the
             * async 5Hz 13068 EngDrvOut reassert (the real suspect); and the two
             * 2026-08-06 Err70s happened with m578_writes==0 = m578 not required
             * for Err70 at all. */
            /* B777 — TIER B applied gate replaces the failed B774 grace counter.
             * m578's writer is per-frame, so it loses nothing by waiting for the
             * set to be provably live — and waiting is exactly what B767 needed:
             * the Err70 there (ASSERT fInitialize==TRUE, PostPostman.c:243) came
             * from zeroing the MARV X1 mode flag inside its init window. With the
             * full applied gate that window is unreachable by construction, and
             * the B776 chimera (m578=0 on a native rec1 pipeline) cannot recur. */
            if (WEAK_READ(fullset_arm) >= 2 && WEAK_READ(c13_arm) >= 1) {
                if (v777_set_applied() && v777_pdm_x1()) {
                    regs[1] = 0;
                    m578_writes++;
                } else {
                    v777_blocked++;
                }
            }
        }
    }
    /* BUILD 67 — does ICU single-write path ever touch resize dir/ratio (AC8/ACC/BC8/BCC)?
     * mask ~0x104 folds the 4 regs onto AC8. Counts our own pokes too (3 per apply). */
    if ((r & ~0x104u) == 0xC0F11AC8) {
        icu_rsz_seen++; icu_rsz_last_reg = r; icu_rsz_last_val = regs[1];
    }
    /* === BUILD 64 — TIER1 Priority A: develop SOURCE-window Y-shift (buffer-SAFE diagnostic) ===
     * C0F383D0/D4 hi16 = Y-START (native ~0), C0F383DC hi16 = Y-END (native Y-start+~1288). Shift the
     * window DOWN by win_yoff (self-adapting: add to current hi16, no native assumption) keeping span =>
     * pure window MOVE, output size unchanged => cannot hit YUV wall / EDMAC#24 / desync. Reveals: visible
     * band shows lower scene => full FOV IS in develop + C0F38 source window is the crop & holds vs EEKO.
     * Always captures native hi16 (even win_yoff=0). Gated 1x3 X1. [[project_record_safe_develop_downscale_2026_06_09]] */
    if ((r == 0xC0F383D0 || r == 0xC0F383D4 || r == 0xC0F383DC) &&
        lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
        uint32_t v = regs[1];
        uint32_t lo16 = v & 0xFFFF;
        uint32_t cur_hi = (v >> 16) & 0xFFFF;
        win_seen++;
        if (r == 0xC0F383D0) win_d0n = cur_hi;
        else if (r == 0xC0F383D4) win_d4n = cur_hi;
        else win_dcn = cur_hi;
        int wy = WEAK_READ(win_yoff);
        if (wy > 0 && cur_hi < 0x1000) {            /* shift window down, clamp to stay within FOV */
            uint32_t nhi = cur_hi + (uint32_t)wy;
            if (nhi > 0x940) nhi = 0x940;           /* ~2368 < FOV ~2378 */
            regs[1] = (nhi << 16) | lo16;
            win_applied++;
        }
    }
    /* === BUILD 69 — FULL-SET OVERRIDE ENGINE: ride Canon's engio for the ~18-reg output-window set.
     * Self-calibrating + mirror-guard (substitute only after first capture). Band-gate auto-filters
     * mode/constants. arm 1=calib, 2=reassert verbatim, 3=reassert parametric (target_v). */
    {
        int oarm = WEAK_READ(ov_arm);
        if (oarm >= 1 && lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
            if (oarm != (int)ov_last_arm) {          /* arm change: reset captures (fresh calibration) */
                for (int i = 0; i < OV_N; i++) ov_seen[i] = 0;
                ov_seen_cnt = 0; ov_master_v = 0; ov_last_arm = (uint32_t)oarm;
            }
            int oi = ov_idx(r);
            if (oi >= 0) {
                uint32_t v  = regs[1];
                uint32_t hi = (v >> 16) & 0xFFFF;
                /* BUILD 70 — source-window Y-START regs (C0F383D0/D4) carry POSITION (hi16~0), not height.
                 * id=69 band-gate [1240,1320] wrongly rejected them (11 missed incl these 2). Position band
                 * [0,1320] for those; height band [1240,1320] for the rest. */
                int is_ystart = (r == 0xC0F383D0 || r == 0xC0F383D4);
                int is_srcwin = (is_ystart || r == 0xC0F383DC);   /* full develop source window */
                int in_band = is_ystart ? (hi <= 1320) : (hi >= 1240 && hi <= 1320);
                if (in_band) {
                    if (!ov_seen[oi]) {              /* first write = capture, pass through (mirror-guard) */
                        ov_nat[oi] = v; ov_nat_hi[oi] = (uint16_t)hi; ov_seen[oi] = 1; ov_seen_cnt++;
                        if (r == OV_ANCHOR) ov_master_v = hi - OV_ANCHOR_OFF;
                    } else if (oarm >= 2) {          /* re-assert the whole set as Canon re-writes it */
                        uint32_t nv;
                        if (oarm == 2) {             /* verbatim: prove interception+atomicity holds */
                            nv = ov_nat[oi];
                        } else if (oarm == 3) {      /* parametric: hi = target_V + offset[i] */
                            int tv = WEAK_READ(ov_target_v);
                            uint32_t base = (ov_master_v ? ov_master_v : (uint32_t)ov_nat_hi[oi]);
                            uint32_t tgt  = (tv > 0) ? (uint32_t)tv : base;
                            uint32_t off  = (uint32_t)ov_nat_hi[oi] - base;   /* per-reg fixed offset */
                            uint32_t nhi  = tgt + off;
                            nv = (nhi << 16) | (ov_nat[oi] & 0xFFFF);
                        } else {                     /* arm>=4: COHERENT develop source-window SHIFT down.
                                                      * Shift Y-start+Y-end by ov_shift (read a lower band),
                                                      * develop OUTPUT window held native => band-select,
                                                      * buffer-safe. Decisive: does EEKO compositor follow? */
                            int sh = WEAK_READ(ov_shift);
                            if (is_srcwin && sh != 0) {
                                int nhi = (int)ov_nat_hi[oi] + sh;
                                if (nhi < 0) nhi = 0;
                                if (nhi > 0x940) nhi = 0x940;       /* clamp < FOV ~2378 */
                                nv = ((uint32_t)nhi << 16) | (ov_nat[oi] & 0xFFFF);
                            } else {
                                nv = ov_nat[oi];     /* output window + scaler held native */
                            }
                        }
                        regs[1] = nv;
                        ov_appl_cnt++;
                    }
                } else {
                    ov_freeze_guard++;               /* out-of-band write to a set reg (skipped) */
                }
            }
        }
    }
    if (r != 0xC0F13068) return;                /* tight early-return = minimal hot-path cost */
    /* B773 — counters UNGATED (the B766-770 "13068 has no hooked path" verdict was
     * the arm-gating illusion again: seen++ sat behind dev_dec_arm>=1, dumps ran
     * with dda=0). ROM proof 2026-08-06: the committer is the DecodeLosslessRawPath
     * geometry builder FUN_00420454 (chain FUN_003d3f04 "./DevelopPath/
     * DecodeLosslessRawPath.c" -> FUN_003d4248(geom) -> EngDrvOut(0xC0F13068,
     * (W-1)|(V-1)<<16)) = THIS hooked chokepoint. Frozen 0x0923077f = (1920,2340),
     * morning-alive 0x0437077f = (1920,1080). C0F13xxx = lossless-raw DECODER =>
     * the CRASH72-74 EekoSsrawToYuvLvPath semaphore timeouts were the decoder
     * waiting for 2340 rows while develop delivered 1080. */
    uint32_t val = regs[1];
    uint32_t hi  = (val >> 16) & 0xFFFF;
    uint32_t lo  = val & 0xFFFF;
    c13068_seen++;
    c13068_last = val;
    if (hi > c13068_maxhi) c13068_maxhi = hi;
    /* B773 — synchronous inline substitution at the commit chokepoint (Bilal method):
     * decoder V-count -> 1080 to match the V2 set develop out (g164=0x438). Exact
     * val-match IS the identity (B747 lesson) => deliberately NO lv_dispsize gate:
     * the commit lands mid-bounce while dispsize may still read 5 (B766 "commit
     * comes before arming" was really "comes outside the ds==1 window"). Gated on
     * the FULL V2 set armed — decoder@1080 without the set starves the other way. */
    /* B777 — APPLIED-STATE GATE (was: arm flags only). The decoder count must
     * follow the record that is actually loaded: telling the lossless-raw decoder
     * to expect 1080 rows while the NATIVE rec1 develop still emits 1274 is the
     * B776 chimera that froze the pipeline before the set ever landed. TIER A
     * (rec4 live) rather than the full applied gate, because this commit happens
     * INSIDE the reconfigure — the window/out fields are not settled yet at this
     * instant, but the record index already is. */
    if (WEAK_READ(c13_arm) >= 1 && val == 0x0923077fu
        && WEAK_READ(crop_preset_index) == 1
        && WEAK_READ(rw_arm) >= 1 && WEAK_READ(sel_arm) >= 1
        && WEAK_READ(hivw_arm) >= 2 && WEAK_READ(e24_arm) >= 1) {
        if (!v777_tier_a()) { v777_blk_c13++; return; }
        regs[1] = 0x0437077fu;
        c13068_new = 0x0437077fu;
        c13068_patched++;
        return;
    }
    int arm = WEAK_READ(dev_dec_arm);
    if (arm < 1) return;
    if (lv_dispsize != 1 || WEAK_READ(crop_preset_index) != 1) return;
    /* only the count write (high16 ~2339) — leave other C0F13068 writes untouched */
    if (hi >= 0x900 && hi <= 0x960) {
        if (arm >= 2) {
            uint32_t nhi;
            if (arm == 2) {                      /* mild: high16 -= sub */
                uint32_t sub = (uint32_t)WEAK_READ(dev_dec_sub);
                nhi = (sub >= hi) ? hi : (hi - sub);
            } else {                             /* arm>=3 full 2:1 */
                nhi = hi >> 1;
            }
            uint32_t nval = (nhi << 16) | lo;
            regs[1] = nval;                      /* arg substitution -> committed by the displaced str */
            c13068_new = nval;
            c13068_patched++;
        }
    }
}

/* === BUILD 66 — LESRSZ V-ratio builder num/denom substitute (see decl block for full spec) ===
 * patch.c trampoline passes regs=&saved r0..r12,lr and stack=ORIGINAL sp at entry -> stack[0]/
 * stack[1] ARE the caller's outgoing param_5/param_6 in memory, read by the builder body via
 * ldr [sp,#0x20/0x24] after its push -> writing them here = clean arg substitution (same
 * mechanism class as engio_hook regs[1], just stack-side). */
static void lesrsz_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    lesrsz_hits++;
    uint32_t cpc = (uint32_t)PATCH_HOOK_CALLER();
    int unit;
    if      (cpc == 0xFF68B734) unit = 0;  /* HD-V writer FUN_0068b704 -> C0F11BC8 cluster */
    else if (cpc == 0xFF68B8D0) unit = 1;  /* LV-V writer FUN_0068b8a0 -> C0F11AC8 cluster */
    else if (cpc == 0xFF68B7B0) unit = 2;  /* FUN_0068b780 -> C0F11B48 cluster */
    else if (cpc == 0xFF68B94C) unit = 3;  /* FUN_0068b91c -> C0F11548 cluster */
    else                      { unit = 4; lesz_cpc_other = cpc; }
    lesz_cnt[unit]++;
    lesz_den[unit] = stack[0];             /* param_5 = denom (native) */
    lesz_num[unit] = stack[1];             /* param_6 = num   (native) */
    lesz_ds[unit]  = (uint8_t)lv_dispsize;
    if (unit <= 1) {
        uint32_t p7 = stack[2];            /* param_7 = in-dims struct (24B from FUN_0068b3d4/b4f4) */
        if (p7 && !(p7 & 3)) {
            volatile uint32_t* d = (volatile uint32_t*)p7;
            for (int i = 0; i < 6; i++) lesz_in[unit][i] = d[i];
        }
    }
    int arm = WEAK_READ(lesrsz_arm);
    if (arm < 2 || unit > 1) return;
    if (lv_dispsize != 1 || WEAK_READ(crop_preset_index) != 1) return;
    /* substitute num/denom -> builder derives dir=0(SHRINK) + ratio + out-dims coherently.
     * mild = 261/290 ~ 0.90 (visible squeeze probe, output < native = under YUV wall);
     * 2:1  = 261/513 ~ 0.509 (the real uncrop ratio, = Bilal's 0x1050201 class value). */
    if ((unit == 0 && (arm == 2 || arm >= 4)) ||
        (unit == 1 && (arm == 3 || arm >= 4))) {
        uint32_t nd = (arm >= 5) ? 513 : 290;
        stack[0] = nd;                     /* param_5 = denom */
        stack[1] = 261;                    /* param_6 = num   */
        lesz_nden = nd; lesz_nnum = 261;
        lesz_patched++;
    }
}

/* === BUILD 41 (2026-06-03) — dump the 0x6c EEKO SsrawToYuv CONVERSION DESCRIPTOR ==
 * FUN_00511004 (0xFF511004, PathDrvWrap_EekoSsrawToYuvLvPath): malloc(0x6c)+memcpy(dst,
 * param_1, 0x6c) then posts to EEKO. param_1 (r0 @entry) = the EXACT 0x6c block EEKO
 * consumes — the conversion's expected geometry. Agent map: 0x18/0x1c X-window, 0x24/
 * 0x28 Y-window (Y_end-Y_start = expected row count = the deliverable that timed out),
 * 0x5c/0x60/0x64 te2 sub-dims. Dump all 27 words per X1/X5/X10 → REAL numbers, no
 * upstream-struct guessing. Set 0x00 = free (no cache collision). Pure read. */
#define B7_HOOK_ADDR 0xFF511004
#define B7_HOOK_ORIG 0xE92D4070   /* stmdb sp!,{r4,r5,r6,lr} */
static volatile int      b7_install_ret = -1;
static volatile uint32_t b7_hits = 0;
static volatile uint32_t b7_desc[3][27] = {{0}};  /* 0x6c = 27 words */
static volatile uint8_t  b7_ds[3] = {0,0,0};

static void b7_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    b7_hits++;
    uint32_t p1 = regs[0];
    if (!p1 || (p1 & 3)) return;
    int slot = b3_slot_for(lv_dispsize);
    b7_ds[slot] = (uint8_t)lv_dispsize;
    volatile uint32_t* d = (volatile uint32_t*)p1;
    for (int i = 0; i < 27; i++) b7_desc[slot][i] = d[i];
}

/* === BUILD 4 (2026-06-02) — coherent g_config V-input recon/patch @0xFF510FB8 ==
 * CONVERGENCE [[project_final_display_convergence_2026_06_02]]: FUN_00510fb8 (ICU,
 * ROM 0xFF510FB8) allocs the 0x1F0 "__PathDrvWrap_EekoSsrawToYuvLvPa" msg and
 * memcpy(msg, param_1, 0x1F0); msg → IPC cmd3 → fn_153e6 memcpy → g_config
 * @0x01E81A80. So param_1 (=r0 at entry) IS the 0x1F0 g_config SOURCE, byte-1:1.
 * The EEKO compositor FUN_008e34d2 (emits the 1280 window→C0F3B0xx that the LCD
 * scans out) is REBUILT from g_config every reconfigure — so patching the SOURCE
 * here BEFORE the memcpy makes EEKO recompute the whole compositor coherently
 * (native-style mode change), NOT an output-force (those are dead). Coherent V-set
 * (g_config dump offsets, X1 native): +0x44/+0x114 high16=1280, +0x144/+0x164/+0x188
 * low16=1274. RAISE ALL TOGETHER (FUN_008d2940 ratio assert freezes on partial);
 * keep H words (+0x40/+0x110/+0x15c=1904) + te2 ratio NATIVE (vertical only).
 * patch_hook_function = SAFE (no EEKO hand-asm). LOG-FIRST: confirm param_1 carries
 * the V at these offsets before arming (b4_arm exposed via crop_rec menu in next build). */
#define B4_HOOK_ADDR  0xFF510FB8
#define B4_HOOK_ORIG  0xE92D4070   /* stmdb sp!,{r4,r5,r6,lr} (memory-read confirmed) */
#define B4_VMAX       1664
extern volatile int __attribute__((weak)) b4_arm;     /* 0 = LOG/recon only. 1 = PATCH. crop_rec menu. */
extern volatile int __attribute__((weak)) b4_target;  /* staged target V (crop_rec menu). */
extern volatile int __attribute__((weak)) b4_diag;    /* BUILD 45 — 1 = write DISTINCT sentinels (propagation probe). */
/* BUILD 45 readback of the SOURCE buffer right after sentinel write (confirms RMW stuck). */
static volatile uint32_t b4_sent_rb[5] = {0};
static volatile int      b4_install_ret = -1;
static volatile uint32_t b4_hits   = 0;
static volatile uint32_t b4_writes = 0;
static volatile uint32_t b4_p1     = 0;
/* B870 — synchronous EEKO inH substitution in the x5 readout state. ROM-derived
 * (2026-08-18): the develop→EEKO path is SsDevelop FUN_0034310c → FUN_00510fb8
 * (THIS hook, regs[0]=payload) → memcpy 0x1F0 → IPC → EEKO FUN_01e15178 memcpy →
 * SIZE = ratio × payload[+0x15c]. B866 proved the verbatim readout makes ICU
 * rebuild g_config to 1904, but EEKO SIZE stayed 1152 because EVERY payload patch
 * block here gates ds==1 / x1_payload — so in x5 the EEKO IPC payload was never
 * touched → SIZE 1152 vs readout 1904 = the oscillation/flicker the user saw.
 * This block patches payload +0x15c=1904 in the x5 readout state, synchronously
 * (no bounce, no race) = Bilal's method on the real chokepoint, first time in x5. */
/* B870 x5 recon/subst counters — defined early (near line 575) so the BBOX print can see them */
/* per-dispsize native words: [0]=+0x44 [1]=+0x114 [2]=+0x144 [3]=+0x164 [4]=+0x188 [5]=+0x40(H) [6]=+0x15c(H) */
static volatile uint32_t b4_w[3][7] = {{0}};
static volatile uint8_t  b4_ds[3]   = {0,0,0};
/* BUILD 24 — scan the g_config SOURCE msg for ALL fields ~1274 (the INPUT READ-EXTENT
 * set: per-record +0x3c + +0x174/+0x178, separate from +0x164 output — workflow wr7f31mbx).
 * Find every offset whose low16 OR high16 is in [1268,1282] = the V-bearing fields. */
static volatile uint16_t b4_scan_off[20] = {0};
static volatile uint32_t b4_scan_val[20] = {0};
static volatile int      b4_scan_n        = 0;
/* === B812 (2026-08-15) — OPTION 1: decimate-to-fit g_config SOURCE seed =========
 * [[project_bilal_method_actual_source_2026_08_15]] B811 proved the hivw engio raise
 * of the window REVERTS (UP184=525) while the b4 source path is what EEKO recomputes
 * FROM => holds. Seed the SOURCE msg (r0, pre-memcpy) on the rec4 X1 record with the
 * complete coherent V-set:
 *   +0x44/+0x114 hi16 = 2339  window = near-full FOV (RAW_V=2402, under HeadTimer
 *                             cap 2378-ish; 2339 = darkframe/capture rows, e24 size)
 *   +0x144/+0x164 lo16 = 1080 out (rec4 scaler decimates 2339->1080; <= YUV wall 1280)
 *   +0x188 lo16        = 1080 compositor = OUTPUT not window => kills the pink band
 *                             (B806: comp followed window 1599 vs out 1080 = pink;
 *                             X10 native comp(1146)!=out(768) proves comp!=win is legal)
 * te2 ratio / H words NATIVE (untouched). ASSERT-TARGET writes (the 4x-paid val-match
 * lesson): patch whenever gated, skip only if already ours. Native words captured on
 * every UNARMED rec4 pass; restore puts them back on the first unarmed pass after. */
#define D2F_WIN  2339u
#define D2F_OUT  1080u
extern volatile int __attribute__((weak)) d2f_src;   /* crop_rec "B812 decimate2fit"=2 */
static volatile uint32_t d2f_hits     = 0;   /* gated rec4-payload passes seen */
static volatile uint32_t d2f_writes   = 0;   /* armed seed applications */
static volatile uint32_t d2f_restores = 0;   /* native put-backs after disarm */
static volatile uint32_t d2f_nat[5]   = {0}; /* native +0x44/+0x114/+0x144/+0x164/+0x188 */
static volatile int      d2f_nat_ok   = 0;
static volatile int      d2f_dirty    = 0;   /* we own the current field values */

/* === BUILD 77 (2026-07-02) — RSZ quad path activation (Option B, source-coherent) ==
 * [[project_rsz_quad_path_reversed_2026_07_02]] — full Ghidra consumer trace of EEKO
 * table 0x01E4C284 (idx=g_config[0], stride 0x38):
 *   entry +0x00/+0x04 = H scale num/denom, +0x08/+0x0c = V scale num/denom.
 *   FUN_01e15178 (cmd2): IF g_config[1]==0 -> scaledV = q2*g[+0x164]/q3 (work[0xe]
 *   @0x01E81CA8 -> C0F1A00C) AND FUN_01e14bd6 programs the HW RSZ S1/S2 polyphase
 *   units (coef C0F11508+/C0F11548+, enables C0F11110/C0F11114 = EDMAC CH23/24)
 *   FROM THE SAME table words -> crop stage 14a30 -> work[9]@0x01E81C94 ->
 *   C0F11394 = (work[6]-1)|(work[9]-1)<<16. Everything downstream is recomputed
 *   by EEKO from the table + g_config = coherent by construction (Bilal source rule).
 * CRITICAL GATE: 1x3 X1 native payload word[1] (+0x04) == 1 -> quad path OFF and
 *   fn15178 else-branch ASSERTS table quad == {1,1,1,1} (0x10a..0x110). So the set is:
 *   flip payload word[1] 1->0 (here, pre-memcpy = cache-coherent) + patch table V pair.
 *   NEVER patch the table without the flip in the same reconfigure. X5/X10 use entries
 *   5/6 (untouched); restore branch runs on every un-gated hit + power-cycle reloads
 *   the EEKO image (table is static data in eeko_main.bin, no runtime writer).
 * e2 entry proves the path scales V=107/120 natively in another LV mode; asserts
 *   0x472/0x474 (scaledV vs read-win 1280) hold for V>=~425 -> 1/2 (637) is safe.
 * arm: 0=off/restore, 1=log-only (PRE-ARMED), 2=flip w1 only (path-switch proof,
 *   quad native 1/1 -> expect NO visual change), 3=flip + V 1/2 (squash proof),
 *   4=flip + V 107/120 (mild 0.89). Apply/restore both INSIDE this hook =
 *   synchronous with the reconfigure that consumes them (zoom-bounce protocol). */
#define RSZ_TBL_E1_VNUM  0x01E4C2C4   /* 0x01E4C284 + 1*0x38 + 0x08 (X1 entry V num) */
#define RSZ_TBL_E1_VDEN  0x01E4C2C8   /* 0x01E4C284 + 1*0x38 + 0x0c (X1 entry V denom) */
extern volatile int __attribute__((weak)) rsz_arm;   /* crop_rec menu */
static volatile uint32_t rsz_applied   = 0;   /* armed flips (w1 1->0) done */
static volatile uint32_t rsz_restored  = 0;   /* table restore events */
static volatile uint32_t rsz_w1_seen   = 0xEE; /* payload word[1] native, per last X1 hit */
static volatile uint32_t rsz_tbl[4]    = {0}; /* live entry1 +0x00..0x0c at last hit */
static volatile uint32_t rsz_tbl_state = 1;   /* current entry1 V denom we left in RAM (1=native) */
/* BUILD 78 (2026-07-03) — B77 RCA [[project_b77_rsz_test_analysis_2026_07_03]]:
 * flip gate lv_dispsize == WRONG (flips early in zoom-bounce; hook flipped/skipped
 * TRANSITION payloads with foreign content -> g_config settled on X5 record while
 * sensor ran 1x3 X1 = user's "mixer"). Fixes:
 *   (a) CONTENT gate: only the real X1 record (p[0]==1 && p[+0x164] lo16==0x4fa).
 *   (b) table stays patched for the WHOLE armed period (restore only on disarm /
 *       preset exit) -> no apply/restore flip-flop inside one bounce.
 *   (c) diag: 8-event ring (what the hook saw+did) + V_OV_RSZP settled snapshot
 *       (v251 idle task, after camera sits in X1) so we get the settled armed
 *       state even if the user dumps later from X5/X10. */
#define RSZ_X1_V_NATIVE 0x4fa   /* 1274 = X1 develop V low16 @ payload +0x164 */
static volatile uint32_t rsz_ring[8][5] = {{0}};  /* [i] = {ds, p0, p1, p164lo, act} */
static volatile uint32_t rsz_ring_n     = 0;      /* total events (ring idx = n & 7) */
/* BUILD 81 — rec4 read-window raise (see crop_rec block). Fires in b4_hook on the
 * rec4 payload (p[0]==4), gated rw_arm + 1x3 X1. Raises ONLY +0x46 (read V) so the
 * scaler maps a bigger read to rec4's out. [[project_b80_record_switch_verdict_2026_07_03]] */
extern volatile int __attribute__((weak)) rw_arm;   /* crop_rec: 0=off,1=1600,2=1800,3=2100,4=2340 */
static volatile uint32_t rw_applied   = 0;   /* read-win raises done */
static volatile uint32_t rw_tgt       = 0;   /* last target V written */
static volatile uint32_t rw_seen_p0   = 0;   /* last payload record idx seen at b4 */
static volatile uint32_t rw_seen_rwin = 0;   /* +0x46 read-win V seen pre-raise on rec4 */
/* BUILD 82 — COHERENT DECIMATION output-window half. dev_dec_arm>=3 already decimates
 * C0F13068 (engine count) + CH19 (read 2:1) [B62, held-no-crash but no visual = crop is
 * the OUTPUT window]. This b4 half lowers the g_config OUTPUT V-set to ~1170 at the SOURCE
 * so EEKO recomputes the output window coherently. FULL set = input+count+output all ~1170
 * = 1170 decimated rows span full FOV, output window 1170 shows them = uncrop.
 * [[project_b82_direction_synthesis_2026_07_03]] Target 1170 (~2339>>1, matches count). */
extern volatile int __attribute__((weak)) dev_dec_arm;
static volatile uint32_t dec_vset_applied = 0;  /* B82 output-window V-set writes */
static volatile uint32_t dec_vset_tgt     = 0;  /* last target written */
/* act: 0=unarmed pass, 1=flip+patch, 2=restore, 3=armed skip (foreign content),
 *      4=armed X1-content but w1 already 0, 5=armed non-1x3 X1 record -> tbl guard
 * (rszp settled-snapshot statics live above v251_idle_task, which fills them) */


static void b4_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    b4_hits++;
    /* B983 — návrat HD-V jednotky do nativní podoby, taky SYNCHRONNĚ na tomhle chokepointu.
     * Jednotka byla nativně celá nula (nikdy neprogramovaná), takže „restore" = vrátit to,
     * co jsme si při prvním zápisu přečetli. Bez toho by tu naše hodnota zůstala i po
     * vypnutí položky a další běh by měřil zbytek po předchozím (přesně ta past, na kterou
     * BBOX u te2 varuje „LEFTOVER ... POWER CYCLE"). */
    if (b983_wrote && !(WEAK_READ(b983_dec) & 1) && !WEAK_READ(b988_x1)
        && b983_nat_dir != 0xFFFFFFFF) {
        EngDrvOut(B983_HDV_DIR,  b983_nat_dir);      /* směr zpět PRVNÍ = odpojit */
        EngDrvOut(B983_HDV_D5,   b983_nat_d5);
        EngDrvOut(B983_HDV_OUT,  b983_nat_out);
        EngDrvOut(B983_HDV_STEP, b983_nat_step);
        EngDrvOut(B983_HDV_RAT,  b983_nat_rat);
        EngDrvOut(B983_HDV_EN,   b983_nat_en);
        b983_wrote = 0;
    }
    uint32_t p1 = regs[0];
    b4_p1 = p1;
    if (!p1 || (p1 & 3)) return;
    /* B988 — HD-V fit v X1. Sedí ZDE, mimo hradlo `p[0]==5`, protože X1 nese record 1.
     * Nic jiného se nemění: PreviewCtrl, kompozitorové okno i te2 zůstávají nativní na
     * 1274 — jednotka jen nacpe 2339 nasnímaných řádků do těch 1274, které buffer má.
     * Když se objeví spodek obrazu, je páka i cesta prokázaná; desqueeze (na 800) je pak
     * až druhý krok. */
    if (WEAK_READ(b988_x1) && WEAK_READ(crop_preset_index) == 1
        && ((volatile uint32_t*)p1)[0] == 1 && lv_dispsize == 1) {
        b988_hits++;
        if (b983_nat_dir == 0xFFFFFFFF) {
            b983_nat_dir  = shamem_read(B983_HDV_DIR);
            b983_nat_rat  = shamem_read(B983_HDV_RAT);
            b983_nat_step = shamem_read(B983_HDV_STEP);
            b983_nat_out  = shamem_read(B983_HDV_OUT);
            b983_nat_d5   = shamem_read(B983_HDV_D5);
            b983_nat_en   = shamem_read(B983_HDV_EN);
        }
        uint32_t en = shamem_read(B983_LVV_EN);
        if (en == 0 || en == 0xFFFFFFFF) en = 1;
        b983_en_used = en;
        b983_w_rat  = 479u | (261u << 16);                       /* 2339 -> 1274 */
        b983_w_step = (((((0x2800u << 5) / 261u) + 5u) / 10u) & 0x3FFu) | (5u << 16);
        b983_w_out  = 1274u - 1u;
        b983_w_d5   = (1904u - 1u) | ((2339u - 1u) << 16);
        EngDrvOut(B983_HDV_EN,   en);
        EngDrvOut(B983_HDV_RAT,  b983_w_rat);
        EngDrvOut(B983_HDV_STEP, b983_w_step);
        EngDrvOut(B983_HDV_OUT,  b983_w_out);
        EngDrvOut(B983_HDV_D5,   b983_w_d5);
        EngDrvOut(B983_HDV_DIR,  0);
        b988_wrote++; b983_wrote++;
    }
    volatile uint32_t* p = (volatile uint32_t*)p1;
    int ds   = lv_dispsize;
    int slot = b3_slot_for(ds);
    /* recon — always-on, pure read (validates the coherent V-set patch target) */
    b4_ds[slot]   = (uint8_t)ds;
    b4_w[slot][0] = p[0x44/4];
    b4_w[slot][1] = p[0x114/4];
    b4_w[slot][2] = p[0x144/4];
    b4_w[slot][3] = p[0x164/4];
    b4_w[slot][4] = p[0x188/4];
    b4_w[slot][5] = p[0x40/4];
    b4_w[slot][6] = p[0x15c/4];
    /* ===== B947 — X1 poměr (viz block comment u b947_mode) ============================
     * Klíčováno HODNOTOU zprávy (0x770 = 1904 = X1 1x3 inH), ne lv_dispsize: B914/B915/B921
     * třikrát ukázaly, že batch odchází, když ds ještě hlásí starou hodnotu. 3x3 1080p nese
     * jiné inH, takže tenhle klíč je 1x3-specifický.
     *   mode 1/2/4 : poměr 1274/2402 → out zůstává 1274, ale ze VŠECH 2402 řádků
     *   mode 3     : poměr  800/2402 → out 800 = pravý desqueeze (5712:2402 = 2,378)
     *   mode 2/3   : + payload inV = 2402, aby EEKO vědělo, že vstup je celý snímek
     * Nativní poměr se schová při prvním zápisu a při OFF se vrátí (taky synchronně). */
    /* B949 — RESTORE MUSÍ BÝT MIMO KLÍČ. Do B948 byl restore uvnitř `15c==0x770`, takže při
     * zoomu do x5 (jiné inH ve zprávě) zůstal náš poměr v te2 entry natrvalo → EEKO LV path
     * nedostal abort včas → `EekoSsrawToYuvLvPath.c:617 TakeSemaphore(hAbortSem)` = Err70
     * (běh 2026-08-21, `rest=0` i po zoomu). Teď: každá b4 zpráva, která NENÍ X1 1x3 preview,
     * vrátí nativní hodnoty — pořád synchronně v témže hooku (feedback_patch_write_window). */
    {
        int _key = ((p[0x15c/4] & 0xFFFF) == 0x770u);
        int _m   = WEAK_READ(b947_mode);
        if (_key) b947_fires++;
        if (_key && _m > 0) {
            if (!b947_saved) {
                b947_n50 = MEM(B947_TE2_X1 + 0x50);
                b947_n54 = MEM(B947_TE2_X1 + 0x54);
                b947_saved = 1;
            }
            MEM(B947_TE2_X1 + 0x50) = (_m == 3) ? 800u : 0x4FAu;   /* num = cílové out V */
            MEM(B947_TE2_X1 + 0x54) = B947_IN_V;                   /* den = plná výška   */
            b947_subs++;
            if (_m == 2 || _m == 3) {
                p[0x164/4] = (p[0x164/4] & 0xFFFF0000u) | B947_IN_V;   /* inV = 2402 */
                b947_pay++;
            }
        } else if (b947_saved) {
            MEM(B947_TE2_X1 + 0x50) = b947_n50;
            MEM(B947_TE2_X1 + 0x54) = b947_n54;
            b947_saved = 0;
            b947_rest++;
        }
    }
    /* ===== /B947 ==================================================================== */
    /* B870 — x5 readout inH synchronous substitution (see block comment at globals).
     * Recon is always-on (records the native x5 payload = proves the path fires + gives
     * the base values, recon-first). The patch only fires when the anamorf machine is at
     * FULL (level 3, x5 verbatim readout live) so real 1904-wide data exists — inH=1904
     * over 1152 data would underrun (B856). Content-gated on the x5 native inH (0x480)
     * so a transition-race payload (x1 1904 or already-patched) is never double-touched. */
    /* B907 — latch the armed state on ANY pass, not only ds==5. B902's latch could only be
     * set from inside the x5 branch, so the FIRST x5 reconfigure (the zoom-in itself) had to
     * catch anamorf_active>=2 live; if it did not, that pass memcpy'd native dims. The proven
     * flow arms in X1 first (pending_base engages on lv+movie+1x3, no ds gate), so latch here. */
    if (WEAK_READ(anamorf_active) >= 2 && WEAK_READ(crop_preset_index) == 1) b4x5_latch = 1;
    if (WEAK_READ(crop_preset_index) != 1 || WEAK_READ(anamorf_active) == 0) b4x5_latch = 0;
    /* B916 — VALUE-KEY the payload hook, exactly like the engio readout override in B915.
     * The B914 trace proved the x5 sensor batch is written while lv_dispsize STILL READS 1, and
     * the B915 dump shows the consequence for this hook: `b4x5=1/1` = only ONE ds==5 pass was
     * ever seen (a late one), so the reconfigure that actually BUILDS the x5 pipeline went
     * through here classified as ds=1 and left native. Result: readout 1904 + te2 ours + our
     * g_config words, but EEKO's own SIZE stayed 1152x768 (`11394=2ff047f`, `EQUAD outH=1152`,
     * `cH=480 cV=300`) -> YUV stage cannot complete -> `req=17/07`.
     * The payload itself says which pipeline it is building: inH lo16 = 0x480 is the x5
     * geometry (X1 carries 0x770), so key on that instead of on the stale dispsize. */
    int b916_x5msg = ((p[0x15c/4] & 0xFFFF) == 0x480);
    if (ds == 5 || b916_x5msg) {
        b4x5_fires++;
        b4x5_n15c = p[0x15c/4];
        b4x5_n164 = p[0x164/4];
        b4x5_n40  = p[0x40/4];
        b4x5_n144 = p[0x144/4];
        /* B902 — ARMED LATCH. B901 test: fires=2 subs=1 and the final g_config still read
         * g15c=0x480 => the LAST reconfigure of the sequence ran UNPATCHED and reset the dims
         * back to native 1152. anamorf_active is a ramp (0->3) driven by the crop_rec automat,
         * so a reconfigure arriving before it has ramped (or after teardown) slips through the
         * >=2 gate and undoes the previous substitution. Latch it: once the armed state has been
         * seen with the 1x3 preset, every following x5 reconfigure gets the same dims. The
         * substitution is idempotent (force to target), so re-firing costs nothing. The value
         * guard now accepts our own 0x770 as well, so a re-fire on an already-patched payload
         * is a no-op instead of a gate miss. */
        {   /* B907 ring: [0]=aa>=2 [1]=latch [2]=cpi==1 [3]=value guard [4]=substituted */
            uint32_t _r = b4r_n & 3;
            b4r_15c[_r] = p[0x15c/4] & 0xFFFF;
            b4r_164[_r] = p[0x164/4] & 0xFFFF;
            /* B917 — record index carried by this message. The B916 dump ended with
             * `EQUAD idx=1 g1=1` = g_config[0] says RECORD 1 (the X1 record) while the camera
             * is physically in x5 (native x5 has g0=5), and that is the only field left that
             * still disagrees now that SIZE/PreviewCtrl/te2/compositor all sit at 1904x1274.
             * ICU ROM carries NO literal reference to g_config 0x01E81A80 (byte scan: the only
             * hits are inside the EEKO blob at 0xFF8E3xxx), so g_config can only be filled by
             * EEKO out of these payloads - which makes p[0] of the patched message the thing to
             * look at: did we patch an x5-record message, or an X1-record one? Pure read. */
            b4r_p0[_r]  = p[0];
            b4r_g[_r]   = (WEAK_READ(anamorf_phase) >= 3 ? 0x20 : 0)   /* B913 phase gate */
                        | (WEAK_READ(anamorf_active) >= 2 ? 1 : 0)
                        | (b4x5_latch ? 2 : 0)
                        | (WEAK_READ(crop_preset_index) == 1 ? 4 : 0)
                        | (((p[0x15c/4] & 0xFFFF) == 0x480 || (p[0x15c/4] & 0xFFFF) == 0x770) ? 8 : 0);
            b4r_n++;
            /* B960 — týž záznam, ale s časem a se 16 sloty (4 nestačily: v běhu B958 jsme
             * ze čtyř zpráv viděli jen poslední a nešlo poznat, co jsme zapsali). */
            {
                int j = bb4_head;
                bb4[j][0] = (uint32_t)get_ms_clock();
                bb4[j][1] = p[0x15c/4] & 0xFFFF;
                bb4[j][2] = p[0x164/4] & 0xFFFF;
                bb4[j][3] = p[0];
                bb4[j][4] = b4r_g[_r];
                bb4[j][5] = 0;                    /* doplní se po substituci */
                bb4_head = (j + 1) % BB4_N;
                if (bb4_count < BB4_N) bb4_count++;
            }
        }
        /* B913 — the payload patch is a "1904 claim" too, and it was still PREMATURE. The B912
         * run isolated it: te2 stayed native (`te2clone=no pw=0`, the B912 gate worked), and yet
         * in x5 we got `TE2SEL sel=cd54 mi=1/4`, `11394=4f9076f g15c=770 g164=4fa comp=4ff` = the
         * X1 1904x1274 geometry, while the sensor ran x5 native (`6804=0x56601EB`, `X5FW arm=0`)
         * -> stretched cartoon + stall, `req=13/07`, `GSEED ph=1` = the transition never finished
         * so the readout engage never ran. The only write in play was THIS one (`b4x5=1/1`).
         * Same shape as the te2 trap, one layer up: whoever claims 1904 before the 1x3 readout is
         * verified makes the x5 entry incoherent and deadlocks the engage that would fix it.
         * So: patch only reconfigures from phase 3 on, i.e. the bounce that follows the readout
         * verify. The x5 ENTRY now runs fully native and can complete. */
        /* B915 — the phase gate is lifted again: with the value-keyed readout catch the x5
         * entry batch already carries 1904, so the payload dims must flip in that SAME
         * reconfigure. (B913 kept them back and the entry still stalled - proof that holding
         * them back is not what saves the entry; matching the readout is.) */
        /* B956 — VLASTNÍ hradlo, ne přilepení k B928. Kontrola čtením kódu (ne na kameře):
         * `anamorf_active` se plní z `b924_level`, a B950 si nuluje všechny položky B927 →
         * level 0 → `anamorf_active = 0` → i `b4x5_latch` se hned zase shodí (řádek níž).
         * Kdyby B956 viselo na téhle podmínce, NIKDY by s B950 nevystřelilo — přesně ta třída
         * chyby, na kterou padly B915/B916/B920 (armovací blok hradlovaný na něčem, co v tu
         * chvíli hlásí starou hodnotu). B956 si proto stačí presetem 1x3 a hodnotou payloadu. */
        /* B961 — substituce musí být VĚDOMÁ SI ZÁZNAMU (`p[0]` = record index).
         * Černá skříňka B960 to ukázala černě na bílém:
         *   M02 t=66024 in=480/300 rec=5 fl=c  -> nesubstituováno   (x5 zpráva, ta správná!)
         *   M03 t=66317 in=770/4fa rec=1 fl=1c -> 770/962           (X1 zpráva, ta špatná)
         * Výsledek byl `g15c=480 g164=962`, tedy 1152x2402 = nesmysl, a `app` se zaseklo
         * na 0x17. Hodnotová pojistka (`inH == 0x480 || 0x770`) na rozlišení nestačí, protože
         * X1 record nese 1904 nativně. `p[0]` je přitom podle ROM přesně to, co vybírá te2
         * quad entry ([[project_eeko_msg_chokepoint_x5_gap_2026_08_18]]), takže zpráva pro
         * jiný record se nesmí sahat vůbec. */
        if (((WEAK_READ(b928_f_payload) && (WEAK_READ(anamorf_active) >= 2 || b4x5_latch))
             || (WEAK_READ(b956_pay) && p[0] == 5))
            && WEAK_READ(crop_preset_index) == 1
            && ((p[0x15c/4] & 0xFFFF) == 0x480 || (p[0x15c/4] & 0xFFFF) == 0x770)) {
                                                          /* B899: gate relaxed from ==3 to >=2.
             * B898 Err70: gate ==3 too strict → b4_hook never fired during first x5
             * reconfigures → dims stayed 1152 while 1904 data arrived → mismatch → Err70.
             * >=2 fires as soon as readout is active (level 2+), patching dims immediately. */
            /* B871 — EEKO decompile (FUN_01e15178 + FUN_01e14acc, 2026-08-18) proved BOTH
             * axes derive from the payload: out_H/1A00C-H from +0x15c (inH), out_V/1A00C-V
             * from +0x164 (inV). B870 patched only inH → H coherent at 1904 but V stayed
             * 768-derived (1a00c V=767, 11394 V=1273 = mismatch = fp-stall). Patch inV too,
             * to the same 1274 the ICU g_config already holds (cV=0x4fa) = the proven
             * x1-1x3 preview V (FULLCAP 1a00c=0x4f9076f → V=1273=inV-1). Now EEKO derives
             * the whole 1904×1274 geometry coherently from one payload. */
            /* B918 — DECISIVE LOAD TEST + the desqueeze itself, in one word.
             * B917 removed the last visible inconsistency: `B4RING 1f:0480/0300/r5` = the patched
             * message IS the x5 record (r5), `EQUAD idx=5 g1=0`, SIZE/1A00C = 4f9076f, cH/cV =
             * 770/4fa, te2 = ours in bypass, comp=4ff, readout 962011b at entry. Everything the
             * pipeline exposes agrees on 1904x1274 - and the YUV stage STILL never completes
             * (`req=17/07`), so the abort times out (ROM 0xFF511248 = TakeSemaphore(1000ms)).
             * With no inconsistency left, the remaining candidate is plain LOAD: 1904x1274 =
             * 2.43 Mpx per frame vs 1152x768 = 0.88 Mpx that the x5 path natively carries -
             * i.e. Bilal's "width in cost of vertical" wall.
             * The 1x3 readout is horizontally binned 3:1, so the CORRECT preview aspect is the
             * same shrink we need for load: V / 3 = 1274 / 3 = 425. Output becomes 1904x425 =
             * 0.81 Mpx, BELOW the native x5 load, and te2 stays a plain 1/1 bypass (no surgery
             * on the descriptor, no B885-style internal inconsistency): EEKO derives the whole
             * geometry from this one payload, exactly the mechanism B916/B917 proved works.
             * Verdict: image alive -> the wall is load/output size, and this is already the
             * desqueezed aspect. Still wedged -> the wall is structural, back to ROM. */
            p[0x15c/4] = (p[0x15c/4] & 0xFFFF0000u) | 0x770u;   /* inH → 1904 (readout width) */
            /* B956 — inV na PRAVDU readoutu: 0x962 = 2402 řádků, které develop s dosedlou
             * Bilalovou trojicí (`08184=2401`, EDMAC#9) opravdu dostává. Dosud se sem psalo
             * 1274 (X1 preview V) nebo 768 (nativní x5) — obojí menší než skutečný vstup, což
             * je přesně ten „rozstříhaný" mismatch. Poměr se NEMĚNÍ (te2 idx=5 = 1/1), takže
             * SIZE i 1A00C vyjdou 1904x2402 koherentně z jednoho payloadu. */
            if (WEAK_READ(b956_pay) && p[0] == 5) {
                /* ===== B974 — DVĚ VARIANTY, A TA DRUHÁ JE KONEČNĚ VNITŘNĚ BEZROZPORNÁ =====
                 * Sken B973 + kruh daly dohromady tohle: kompozitorové okno `g_config +0x188`
                 * se rovná tomu, co napíšeme do payloadu jako `inV`. Zároveň platí
                 * `SIZE = quad x inV`. Takže:
                 *   varianta 1 (dosud): inV=2402, quad=1/3 -> SIZE=800, ale OKNO=2402  ✗ rozpor
                 *   varianta 2 (nová):  inV=800,  quad=1/1 -> SIZE=800  i  OKNO=800    ✓ shoda
                 * Okno a výstup se rovnají PRÁVĚ TEHDY, když je quad 1/1 — jinak se nutně
                 * rozejdou, protože každé z nich vychází z jiné strany té rovnice. Varianta 2
                 * tím ruší poslední známý nesoulad (ten „chybějící partner" z B102) bez toho,
                 * abych do okna psal zvlášť.
                 * Cenu za to platí develop: musí 2402 nasnímaných řádků vydat jako 800.
                 * Právě k tomu je Bilalova trojice, která teď konečně dosedá (`08184=961`). */
                if (WEAK_READ(b956_pay) == 2)
                    p[0x164/4] = (p[0x164/4] & 0xFFFF0000u) | 0x320u;   /* inV → 800 */
                else
                    p[0x164/4] = (p[0x164/4] & 0xFFFF0000u) | 0x962u;   /* inV → 2402 */
                /* B966 — fn15178 shodí ASSERT, když `payload[+0x04] != 0` a quad ≠ {1,1,1,1}
                 * (B77, [[project_rsz_quad_path_reversed_2026_07_02]]). Od B966 quad idx=5
                 * NENÍ 1/1 (V = 1/3, aby se SIZE vešel do bufferu), takže tohle pole musí být
                 * nula — jinak si Err70 zaděláme sami, a to na úplně jiném místě. */
                /* nulovat jen u varianty 1: assert hrozí jen když quad != {1,1,1,1} */
                /* B983 — a hlavně jen když quad OPRAVDU není 1/1. Při dec=1/3 zůstává quad
                 * 1/1 (fit dělá HD-V jednotka), takže assert nehrozí a pole se nemá nulovat:
                 * B965 s quad 1/1 běžel BEZ nulování a scaler se naprogramoval. */
                if (WEAK_READ(b956_pay) != 2
                    && (MEM(0x01E4C284 + 5*0x38 + 0x08) != 1
                     || MEM(0x01E4C284 + 5*0x38 + 0x0c) != 1))
                    p[0x04/4] = 0;

                /* ===== B983 doplněk 1 — HD-V FIT JEDNOTKA (viz block comment u B983_HDV_*) ==
                 * Tady, synchronně na chokepointu, protože z tiku = hard hang (B903) a v X1
                 * se to nelatchne (B68: cluster se latchuje při init cesty). */
                if (WEAK_READ(b983_dec) & 1) {
                    b983_hits++;
                    if (b983_nat_dir == 0xFFFFFFFF) {          /* nativní podoba jen jednou */
                        b983_nat_dir  = shamem_read(B983_HDV_DIR);
                        b983_nat_rat  = shamem_read(B983_HDV_RAT);
                        b983_nat_step = shamem_read(B983_HDV_STEP);
                        b983_nat_out  = shamem_read(B983_HDV_OUT);
                        b983_nat_en   = shamem_read(B983_HDV_EN);
                        b983_nat_d5   = shamem_read(B983_HDV_D5);
                    }
                    /* enable: hodnota se u téhle periferie nedá odvodit ze zápisu, ale
                     * SOUSEDNÍ jednotka (LV-V, C0F110E4) je v x5 zapnutá a je to tentýž
                     * typ registru téže periferie -> vezmeme její živou hodnotu. Když ji
                     * nepřečteme, spadneme na 1 a log to řekne (`en=`). */
                    uint32_t en = shamem_read(B983_LVV_EN);
                    if (en == 0 || en == 0xFFFFFFFF) en = 1;
                    b983_en_used = en;
                    const uint32_t num = 261u, den = 783u;     /* 2402 x 261/783 = 800 */
                    const uint32_t p3  = 5u;                   /* jako živá LV-V (11ad0 hi16) */
                    uint32_t step = ((((0x2800u << p3) / num) + 5u) / 10u) & 0x3FFu;
                    b983_w_rat  = den | (num << 16);           /* DOWN: den | num<<16 */
                    b983_w_step = step | (p3 << 16);
                    b983_w_out  = 800u - 1u;
                    /* B984 — `desc[5]`, jediné slovo, které Canon u téhle periferie plní:
                     * (in_H-1) | ((in_V-1)<<16), konstanta 0xFFFF0000 přečtená z ROM. */
                    b983_w_d5   = (1904u - 1u) | ((2402u - 1u) << 16);   /* 0x0961076F */
                    EngDrvOut(B983_HDV_EN,   en);
                    EngDrvOut(B983_HDV_RAT,  b983_w_rat);
                    EngDrvOut(B983_HDV_STEP, b983_w_step);
                    EngDrvOut(B983_HDV_OUT,  b983_w_out);
                    EngDrvOut(B983_HDV_D5,   b983_w_d5);
                    EngDrvOut(B983_HDV_DIR,  0);               /* SMĚR AŽ NAKONEC */
                    b983_wrote++;
                }
            }
            /* B930 — varianta „jen H": V ani g_config se nedotýkáme (položky 10/11). */
            else if (WEAK_READ(b928_f_pay_v768))
                p[0x164/4] = (p[0x164/4] & 0xFFFF0000u) | 0x300u;   /* B931: inV → 768 = shoda s 1A00C */
            else if (!WEAK_READ(b928_f_pay_h))
                p[0x164/4] = (p[0x164/4] & 0xFFFF0000u) | 0x4FAu;   /* inV → 1274 */
            /* B918b — ⚠️ CORRECTED by the user's geometry check ("1x3 records ~1920x2340, why are
             * we working with 1904x1274?"). Both numbers are right, they are different stages:
             *   RECORDING : 1904 px wide (each = 3 binned sensor columns -> 5712 = the "5.7K")
             *               x RAW_V = 2402 lines (6804 hi16, measured), read line by line.
             *   PREVIEW   : the LV path carries 1904 x 1274 - V already decimated 2402/1274 =
             *               1.885x, and 1274 sits right under the ~1280 YUV wall.
             * So the preview buffer is NOT at sensor scale, and dividing its V by 3 was wrong:
             *   true content aspect = 5712 : 2402 = 2.378
             *   buffer 1904x1274 shows 1.495  -> stretched 1.59x  (the squeezed preview we see)
             *   buffer 1904x425  shows 4.480  -> OVER-squeezed 1.9x the other way (my error)
             *   buffer 1904x800  shows 2.380  -> 0.999 of the truth = square pixels
             * 800 it is (1904/2.378 = 800.7; the user's 1920x2340 numbers give 780 - same ballpark,
             * ours come from the measured 6804). Load: 1904x800 = 1.52 Mpx, vs 2.43 Mpx at 1274
             * and 0.88 Mpx native x5 - so this is still a real reduction, just not below native.
             * If it stalls, 425 stays available as the pure load probe (0.81 Mpx, wrong aspect
             * on purpose) to separate "too much work" from "structural". */
            p[0x40/4]  = (p[0x40/4]  & 0x0000FFFFu) | (0x770u << 16); /* +0x40 hi16 mirror */
            /* B908 — ⚠️ CORRECTION of B874. The premise "payload +0x1c is memcpy'd to
             * g_config[0x1c]" is FALSE. EEKO FUN_01e153e6 (IPC case 3, "g_config refine",
             * decompiled 2026-08-20; its literal _DAT_01e15584 = 0x01E81A80 = g_config,
             * memory-read confirmed) fills g_config from the payload SPARSELY and SHIFTED:
             *     g_config[+0x0c +4k] = payload[+0x00 +4k]   for k = 0..6
             *   → g_config[+0x1c]     = payload[+0x10]       <- the real source of "g7"
             *   → channels: g_config[+0x38 + i*0x34] = payload[+0x1c + 8i]  (8 B expanded
             *     into a 0x34 stride, i.e. NOT a 1:1 image of the payload at all)
             * So B874 never touched the gate: payload +0x1c is the FIRST CHANNEL's group-A
             * word, which fn_12d2c pushes into the C0F3A pipeline registers — we were zeroing
             * a YUV coefficient, not enabling a stage.
             * The gate matters: in FUN_01e153e6, `if (g_config[+0x1c] == 0)` is exactly what
             * calls FUN_01e149ce (+ FUN_01e1496c) = the LESRSZ / C0F11ACC programming. The
             * B907 run had g1c=1 and 11acc=0 = the scaler stage was never programmed at all,
             * while our te2 descriptor already promised 1904x1274 -> the YUV job could not
             * complete -> the re-bounce's abort timed out = Err70 (EekoSsrawToYuvLvPath.c:617).
             * B873's "native x5 has g7=0, readout state has g7=1" was read off g_config+0x1c,
             * so it names payload +0x10. Force THAT to 0 = same stage behaviour as native x5. */
            b4x5_n10 = p[0x10/4];
            /* B909 — the p[0x10]=0 write from B908 is REMOVED: the B908 dump showed the native
             * payload already carries 0 there (n10=0), so it was a no-op, and the GREF recon
             * killed the premise anyway — g_config+0x1c reads 1 in a perfectly HEALTHY X1 too
             * (GREF ds1: 0c=0 10=0 14=1 18=0 1c=1, 11acc=0), so "1c=1" is not the anomaly.
             * What the same dump did show: 11acc went 0x20002d (x5 native) -> 0 with 11ac8 =
             * 0x80000000, i.e. the LESRSZ stage DID run and DID consume our 1/1 descriptor and
             * programmed BYPASS. Bypass is only correct when the input really is 1904x1274;
             * with the readout left native (6804=0x56601EB) it is a 1152-wide input under a
             * 1904 declaration = underrun = the Err70. The fix is the readout order (B909
             * engage-in-x5), not a stage gate. Keep reading n10 as recon only. */
            /* B877 — te2 dbd4 (x5 LESRSZ mi1=5 @0x01E4DBD4) DIMS 1152→1904. BBOX_ds
             * dump 2026-08-18 PROVED: x5 scaler is ACTIVE (11acc=45/32, g1=0) but its
             * dims are pinned 1152 while SIZE is 1904 → dims mismatch = Err70 (B874).
             * X1 with the same 1904 SIZE + g7=0 is STABLE (scaler bypass there) → 1904
             * itself is fine; only the active x5 scaler's dims must match. Template =
             * mi1=1 (0x01E4C9B4: out 1904×1274). Direct EEKO-table RAM write (B853 path).
             * DIMS-ONLY first (ratio +0x50/+0x54 left native 45/32); desqueeze ratio later. */
            /* B879 — copy the WHOLE proven mi1=1 (x1-record, 1904×1274 scaler) entry into
             * the x5 te2 dbd4 slot. B877/878 patched only +0x00..+0x0c and got Err70 because
             * FUN_0068b1f8 reads all of param_7[0..7] (+0x00..+0x1c), and mi1=1 has
             * +0x04=1920/+0x0c=1280 (not 1904/1274) plus +0x10..+0x1c=120/119/640/637 (I left
             * 0). Half a struct = inconsistent = Err70. Copy the full mi2=0 entry (+0x00..+0x54:
             * out dims, crop, flags, taps, ratio 27/32) from mi1=1 @0x01E4C9B4 → x5 @0x01E4DBD4.
             * Restored by power-cycle (te2 table reloads from ROM boot). */
            /* B886 — clone LESRSZ idx2 (0x01E4CE3C: out 1280×720, ratio H 27/32 / V 19/30 =
             * consistent SHRINK that FITS 0x280000, 1280×720×2=0x1C2000). B885 proved overriding
             * the ratio on the idx1 (1904) clone makes the 11ACC cluster internally inconsistent
             * (param_1[7]=raw +0x00=1904 vs param_1[4]=ratio×dim=635) → recompute fails → 11acc
             * stayed native → still frozen. A WHOLE consistent entry propagates (B880 with idx1).
             * idx2 is a real mode's full consistent entry that already outputs a fitting size, so
             * cloning it wholesale (no override) = consistent + fits → recompute should succeed and
             * NOT overflow. Restored by power-cycle. (720p-ish crop; FOV/desqueeze tuned after.) */
            /* B900 — clone mi1=1,mi2=0 @0x01E4C9B4 + FIX inH/inV fields.
             * B880 PROVEN propagation (11acc=27/32). B880 Err70 = buffer overflow (ROM-verified).
             * B899 BUG: source mi1=1 has +0x28=0/+0x2C=0 (inH/inV empty), but native x5 entry
             * has +0x28=1152/+0x2C=768 (populated). Clone zeroed them → EEKO builder got invalid
             * input dims → fallback to mi1=2 entry → 11acc=19/30 instead of 27/32.
             * FIX: after clone, overwrite +0x28/+0x2C with our target dims (1904×1274). */
            /* B904 — te2 FULL 0xE8 CLONE + HOLE FILL, back here where it belongs: INSIDE the
             * IPC reconfigure, synchronously. Three camera tests pinned this down:
             *  B901 (write here)      -> Err70 gone in x5, descriptors landed, camera alive.
             *  B902 (write here)      -> never ran: the one x5 reconfigure had passed before
             *                            the arm committed, so the hook was not entered again.
             *  B903 (write from tick) -> HARD HANG on arming in x5, battery pull, no CRASH log:
             *                            EEKO reads this table at 62-160 Hz and 4 x 0xE8 = 928
             *                            bytes written under a live pipeline is a torn read.
             * So the trigger problem is solved on the crop_rec side instead: when armed in x5
             * with the descriptors still native, it asks for a zoom bounce (capped at 3), which
             * brings us back through this hook at a moment when the pipeline is down anyway.
             * Contents: (5,0) 0x01E4DBD4 and (5,4) 0x01E4DF74 <- (1,4) 0x01E4CD54, the entry the
             * camera really runs in the WORKING X1 1x3 preview (1904x1274, ratio 1/1, +0xd0=3).
             * (4,4)/(6,4) get their own major's minor-0 - they only need to stop being 232 zero
             * bytes; x10 keeps native geometry (B901: x10 with (6,4) still a hole = Err70).
             * Buffer: 1904*1274*2 = 0x4A0000 < 0x500000 enlarge. Restored by power-cycle. */
            /* B907 — the (5,*) / (6,4) clone normally already happened in X1 (crop_rec
             * pre-write); this stays as the fallback for the case the item was armed only
             * once x5 was already live. (4,4) gets its OWN guard: mi1=4 (develop) is live in
             * X1, so that entry may only be written here, inside the reconfigure. */
            /* B912 — ⚠️ this fallback clone DEFEATED B911. The B911 run shows it plainly:
             * `pw=0/1/0` (our own clone counter never moved) yet `te2clone=yes` and
             * `b4x5=1/1` = the descriptors were written HERE, at the x5-ENTRY reconfigure,
             * which is exactly the moment B911 was designed to keep them native (a 1904
             * descriptor over a still-native readout is what stalls the entry transition).
             * So the fallback may only run once the machine has passed its bounce, i.e. from
             * phase 3 on. Before that the table stays native and the entry can complete. */
            if (WEAK_READ(b928_f_te2) && WEAK_READ(anamorf_phase) >= 3
                && MEM(0x01E4DBD4 + 0xd0) != 3) {
                for (int _i = 0; _i < 0xE8; _i += 4) {
                    uint32_t _v = MEM(0x01E4CD54 + _i);
                    MEM(0x01E4DBD4 + _i) = _v;                      /* (5,0) x5        */
                    MEM(0x01E4DF74 + _i) = _v;                      /* (5,4) the hole  */
                    MEM(0x01E4E3FC + _i) = MEM(0x01E4E05C + _i);    /* (6,4) <- (6,0)  */
                }
            }
            /* B919 — DESQUEEZE PATŘÍ SCALERU, ne payloadu (ROM-derived).
             * B918 rozdělil dva konzumenty: payload inV=800 se propsalo do PreviewCtrl
             * (`EQUAD outV=800`), ale SIZE zůstal 1274 (`11394=4f9076f`, `cV=4fa`) → nová
             * nekoherence → `req=13/07`. Tedy SIZE nečte payload, ale g_config +0x214 (které si
             * v x5 drží hodnoty z X1). Zvedat V přes payload je slepá větev.
             * ROM `FUN_0068b1f8` (Ghidra 0x0248b1f8) dává přesný vzorec resize bloku:
             *   out_dim   = param_6 * in_dim / param_5           (param_2[3], param_2[4])
             *   C0F11AC8  = 0 shrink / 1 enlarge / 0x80000000 když num==den
             *   C0F11ACC  = (menší<<16) | větší
             * Ověřeno proti nativnímu x5: te2 +0x50=0x2d(45) +0x54=0x20(32) → 45/32 enlarge →
             * `11ac8=1`, `11acc=0x0020002d` = přesně to, co dumpy ukazují. Takže
             * **param_6 = te2+0x50 (num), param_5 = te2+0x54 (den)** a výstupní rozměry si
             * builder DOPOČÍTÁ (nečte je z entry) — proto stačí změnit poměr.
             * Cíl 1904×1274 → 1904×799: V poměr 800/1274 = 0.6279 ≈ 32/51.
             * → +0x50 = 32 (0x20), +0x54 = 51 (0x33) → out_V = 32*1274/51 = 799, AC8 = 0 (shrink),
             * ACC = 0x00200033. H zůstává 1/1 (šířku držíme). Zátěž YUV zápisu klesne
             * z 2.43 Mpx na 1.52 Mpx jako vedlejší efekt. */
            /* B922 — TEĎ TEPRVE JAKO BILAL: zvednout i samotnou VÝŠKU NÁHLEDU.
             * B921 poprvé skutečně aplikoval jeho pár (`DVLP 08184=961` = 2401, `ed9s` subs=4,
             * `ya=2401`, po `e24=2` redirectu) — a YUV stage se pořád nehla (`req=17/07`).
             * To dává smysl: enablery výšku jen POVOLUJÍ, samy o sobě ji nevyžádají. U Bilala jde
             * ruku v ruce `Preview_V = 2538` (plná výška pruhu) s recoverem; my jsme pořád žádali
             * jen 1274, takže se nemělo co „recoverovat".
             * SIZE čte `g_config +0x214` (B918), a ten si v x5 drží X1 hodnoty, takže ho musíme
             * přepsat sami — synchronně, tady v reconfigure. Rodina V slov jde s ním.
             * A KONEČNĚ SEDÍ I DESQUEEZE /3: se VSTUPEM 2402 (plná výška) je 1x3 poměr
             * 3:1 přesně `out_V = 2402/3 = 800` = čtvercové pixely
             * ([[project_1x3_preview_geometry_math_2026_08_20]]). Dřív bylo /3 špatně jen proto,
             * že vstup už byl decimovaný na 1274. */
            if (!WEAK_READ(b928_f_pay_h))
            {
                uint32_t g = 0x01E81A80;
                MEM(g + 0x214) = (MEM(g + 0x214) & 0xFFFF0000u) | 0x962u;  /* cV = 2402 (SIZE src) */
                MEM(g + 0x144) = (MEM(g + 0x144) & 0xFFFF0000u) | 0x962u;
                MEM(g + 0x164) = (MEM(g + 0x164) & 0xFFFF0000u) | 0x962u;
                MEM(g + 0x188) = (MEM(g + 0x188) & 0xFFFF0000u) | 0x962u;
            }
            /* B929 — ⚠️ TYHLE ZÁPISY SEM NEPATŘILY. Byly uvnitř payload větve, takže položka
             * „B928-8 readout+payload (BEZ te2)" te2 stejně přepisovala (poměr 1/3 a V dim 2402)
             * — přesně to, co měla vynechat. V dumpu je to vidět: `te2clone=no pw=0/0/0`, a přitom
             * `te2dbd4 50=1 54=3` a `df74 out=0/2402`. Přesunuto pod vlastní gate. */
            if ((WEAK_READ(b928_f_te2) || WEAK_READ(b928_f_ratio))
                && (MEM(0x01E4DBD4 + 0x50) != 1u || MEM(0x01E4DBD4 + 0x54) != 3u)) {
                MEM(0x01E4DBD4 + 0x50) = 1u;  MEM(0x01E4DBD4 + 0x54) = 3u;   /* out_V = in/3 */
                if (WEAK_READ(b928_f_te2)) { MEM(0x01E4DF74 + 0x50) = 1u;  MEM(0x01E4DF74 + 0x54) = 3u; }
            }
            /* B923 — TEĎ TEPRVE VÍME, ODKUD SIZE JE. B922 zapsal `g_config +0x214 = 2402`
             * (`cV=962`, drží) i `+0x164` — a `11394` se ani nehnul (`4f9076f`), stejně jako
             * `EQUAD outV`. Takže ani g_config není zdroj SIZE (B918 to přiřkl `+0x214` — chyba
             * z korelace: X1 g_config nese tytéž hodnoty jako te2 klon).
             * Skutečný zdroj je vidět v samotném dumpu: `TE2SEL selOut` = `MEM(entry+0x00)` /
             * `MEM(entry+0x08)` = 1904 / 1274, a `11394 = (V-1)<<16 | (H-1)` = `4f9076f`
             * = přesně ta dvojice. SIZE tedy nese **výstupní rozměry te2 entry**, a ta je u nás
             * klon z (1,4), tj. 1904×1274 — proto SIZE nikdy nešel jinam, ať jsme psali kamkoli.
             * → nastavit V dim entry na 2402; poměr 1/3 pak dá výstup 1904×800. */
            if (WEAK_READ(b928_f_te2) && MEM(0x01E4DBD4 + 0x08) != 0x962u) {
                MEM(0x01E4DBD4 + 0x08) = 0x962u;   /* (5,0) V dim = 2402 */
                MEM(0x01E4DF74 + 0x08) = 0x962u;   /* (5,4) totéž       */
            }
            {
                static int _hf44 = 0;
                if (!_hf44) {
                    for (int _i = 0; _i < 0xE8; _i += 4)
                        MEM(0x01E4DAEC + _i) = MEM(0x01E4D74C + _i);/* (4,4) <- (4,0)  */
                    _hf44 = 1;
                }
            }

            /* B883 — DOWNSCALE-TO-FIT (2026-08-18, root cause 5-source confirmed). B879 clone
             * set OUTPUT 1904×1274 = 2.4M px > 1.31M LV YUV buffer (case8 0x280000) → the EEKO
             * YUV job overruns the write buffer → EekoSsrawToYuvLvPath abort-timeout = Err70.
             * fn15178 PROVEN: out = (te2_QUAD_num × payload_dim) / te2_QUAD_den. FUN_01e04b94
             * PROVEN: scaler out = in × num/den. So V-DOWNSCALE the output to fit:
             *   SIZE V ratio  = te2 QUAD idx5 (0x01E4C39C) +0x08/+0x0c = 1/3 → SIZE out_V = 1274/3 = 425
             *   scaler V ratio= te2 dbd4 +0x50/+0x54 = 32/96 (shrink 1/3, AC8=0; B854 convention)
             *   out_V dim     = te2 dbd4 +0x08/+0x0c = 425 (0x1A9), consistent
             * H left native (out_H 1904). Output = 1904×425 = 0x18B060 < 0x280000 → FITS.
             * Decisive test of the confirmed cause: if Err70 gone → output overflow was it +
             * we have a stable full-pipeline to then balance H/V for correct desqueeze aspect.
             * (V-only shrink = vertically squished, not final aspect — this tests the MECHANISM.) */
            /* B883b CORRECTION — FUN_0068b1f8 PROVEN: param_2[3] = param_6 × param_7[3] / param_5
             * = ratio × INPUT dim. So te2 dbd4 +0x08/+0x0c are the resize INPUT dims (keep the
             * clone's 1274/1280); the ratio +0x50/+0x54 alone produces the shrunk OUTPUT (1280×32/96
             * = 426). My first B883 also set +0x08/+0x0c=425 → double-shrink (425/3=141) = bug,
             * removed. Now only two ratios shrink V, INPUT dims left intact:
             *   SIZE   (fn15178): te2 QUAD idx5 +0x08/+0x0c = 1/3 → out_V = payload_inV(1274)/3 = 425
             *   scaler (fn0068b1f8): te2 dbd4 +0x50/+0x54 = 32/96 → out_V = in(1280)×32/96 = 426
             * Both ≈425. Output 1904×425 = 0x18B060 < 0x280000 → FITS. */
            /* B884 — ALWAYS downscale after the clone (merged, no separate toggle). The bare
             * mi1=1 clone sets OUTPUT 1904×1274 = 2.4M px > 1.31M YUV buffer → overflow → freeze/
             * Err70 the instant it runs (user: B881-3 alone froze immediately = confirms the
             * output-overflow cause). So the clone and the downscale MUST be one action. Isotropic
             * /3 both axes: output 635×425 = 270k px ≪ 1310720 → fits. (V-only would leave H=1904;
             * clone also carries mi1=1 H ratio 27/32 → keep H+V consistent.) Mechanism test:
             * small output → no freeze? Aspect stays squeezed + FOV cropped (input still 1274) —
             * desqueeze ratio + full-FOV input (payload 2339) are the follow-ups once this holds. */
            /* B885 — SCALER-RATIO ONLY (te2 QUAD SIZE change removed). B884 also set te2 QUAD idx5
             * +0/+4/+8/+0c = 1/3 (SIZE ratio) → test dump: 11acc stayed NATIVE 45/32 + SIZE 1152
             * native + state drift mi2=4 = the QUAD edit DESTABILIZED the recompute so nothing
             * propagated → job ran big → Err70. B880 PROVED the te2 dbd4 ratio alone propagates to
             * 11ACC (got 27/32) via the automat re-bounce. So B885 = only shrink the scaler ratio
             * (te2 dbd4 +0x48/4c/50/54 = 32/96 = 1/3), NO QUAD touch. 11ACC should recompute to
             * 0x00200060 (32/96 shrink, AC8=0) → the actual YUV write (scaler output = input×1/3)
             * shrinks below the buffer. SIZE 11394 stays 1904 (declaration; harmless — B880 ran
             * SIZE 1904 fine, its Err70 was 27/32 output 1606 still overflowing, not SIZE itself). */
            /* B886 — no ratio override; idx2 clone above is already a consistent fitting shrink. */
            (void)WEAK_READ(b883_dsfit);  /* legacy symbol kept for weak-link */
            b4r_g[(b4r_n - 1) & 3] |= 0x10;   /* B907: this pass substituted */
            if (!bbv_done) {   /* B973 — jednorázový sken: kdo v payloadu nese inV */
                bbv_done = 1;
                bbv_inv  = b4r_164[(b4r_n - 1) & 3];      /* nativní inV té zprávy */
                for (uint32_t o = 0; o < 0x1F0 && bbv_n < BBV_N; o += 4) {
                    uint32_t w = p[o / 4];
                    if ((w & 0xFFFF) == bbv_inv || (w >> 16) == bbv_inv) {
                        bbv_off[bbv_n] = o;
                        bbv_val[bbv_n] = w;
                        bbv_n++;
                    }
                }
            }
            {   /* B960 — co jsme do zprávy OPRAVDU zapsali (dosud šlo poznat jen ŽE, ne CO) */
                int j = (bb4_head - 1 + BB4_N) % BB4_N;
                bb4[j][4] |= 0x10;
                bb4[j][5] = ((p[0x15c/4] & 0xFFFF) << 16) | (p[0x164/4] & 0xFFFF);
            }
            b4x5_subs++;
        }
    }
    /* B898 — X1 afull block: RECON ONLY (g7/QUAD/payload approaches ALL DEAD in X1).
     * g7=0 = 7× crash (B889-B891,B897); QUAD SIZE = 4× Err70 (B893-B896);
     * payload raise = Err70; EDMAC skip = dead (B84); HDMI/photo = dead (N9/N10).
     * Buffer enlarge (afull_arm in crop_rec) still active for x5 path. */
    if (ds == 1 && WEAK_READ(afull_arm) == 1
        && WEAK_READ(anamorf_active) != 3) {
        afull_x1_fires++;
        afull_g0 = p[0];
        afull_x1_subs++;
    }
    /* BUILD 24 — scan source for ALL ~1274 V-fields (X1 only). Finds the INPUT
     * read-extent set (per-record +0x3c, +0x174/+0x178) we never patched. */
    if (ds == 1) {
        int n = 0;
        for (int off = 0; off < 0x1f0 && n < 20; off += 4) {
            uint32_t v = p[off >> 2];
            uint32_t lo = v & 0xFFFF, hi = (v >> 16) & 0xFFFF;
            if ((lo >= 1268 && lo <= 1282) || (hi >= 1268 && hi <= 1282)) {
                b4_scan_off[n] = (uint16_t)off;
                b4_scan_val[n] = v;
                n++;
            }
        }
        b4_scan_n = n;
    }
    /* B852 — te2 X5 entry V-squeeze at the SOURCE (0x01E4DBD4 +0x50/+0x54). B851 proved direct
     * C0F11ACC force holds vs EEKO but breaks topology (X1 flip). Seed the source instead: EEKO
     * programs a consistent C0F11ACC from te2 → x5 topology (dbd4/mi5) stays. Runs here (before
     * the 0x1F0 memcpy) so EEKO consumes it the same reconfigure. Gate ds==5 (X5 entry is only
     * live in x5) + 1x3 preset. Idempotent write each reconfigure; disarm → Canon restores native.
     * ALL prior seeds hit the X1 entry 0x01E4C2C4 = dead; THIS is the X5 entry 0x01E4DBD4. */
    {
        int ta = WEAK_READ(te2x5_arm);
        te2x5_v50 = MEM(0x01E4DBD4 + 0x50);   /* recon: current V num (native 0x2d=45) */
        te2x5_v54 = MEM(0x01E4DBD4 + 0x54);   /* recon: current V den (native 0x20=32) */
        if (ta >= 2 && ds == 5 && WEAK_READ(crop_preset_index) == 1) {
            /* B854 — DERIVED values (not guessed). ROM builder FUN_0068b1f8: C0F11ACC = min<<16|max,
             * AC8=0 (shrink) when +0x54>+0x50. Native x5 ACC = 32/45 = 0.71 (isotropic). For a 1x3
             * anamorph the V must shrink relative to H by the squeeze factor N → ACC = 0.71/N.
             * Keep +0x50=32 (min), grow +0x54 = 32×45/(32/ratio)… simplest: +0x54 = 45×N (native
             * max 45 × N). B853 froze visually because 45/64=0.70 ≈ native. Cross-checked vs Bilal's
             * per-AR ratio trend (wider AR → smaller ratio). */
            uint32_t vnum = 0x20, vden;       /* +0x50=32 (min, AC8=0 shrink), grow +0x54 */
            switch (ta) {
                case 2:  vden = 0x5a; break;  /* 32/90  = 0.355 = N≈2 (2:1 desqueeze)   */
                case 3:  vden = 0x87; break;  /* 32/135 = 0.237 = N≈3 (full 1x3 3:1)     */
                case 4:  vden = 0xb4; break;  /* 32/180 = 0.178 = N≈4 (over-squeeze test) */
                default: vden = 0x2d; break;  /* 32/45 = native */
            }
            MEM(0x01E4DBD4 + 0x50) = vnum;
            MEM(0x01E4DBD4 + 0x54) = vden;
            te2x5_subs++;
        }
    }
    /* BUILD 77/78 — RSZ quad path (see block comments above the state vars).
     * Runs BEFORE FUN_00510fb8 body = before the 0x1F0 memcpy + IPC send, so both
     * the payload flip and the EEKO-RAM table write land in the same reconfigure
     * that EEKO consumes. Table reads are always-on recon (validates static map).
     * B78: gate on payload CONTENT, not lv_dispsize (transition race = B77 mixer). */
    {
        int ra = WEAK_READ(rsz_arm);
        rsz_tbl[0] = MEM(0x01E4C2BC);          /* entry1 +0x00 H num  (expect 1) */
        rsz_tbl[1] = MEM(0x01E4C2C0);          /* entry1 +0x04 H den  (expect 1) */
        rsz_tbl[2] = MEM(RSZ_TBL_E1_VNUM);     /* entry1 +0x08 V num */
        rsz_tbl[3] = MEM(RSZ_TBL_E1_VDEN);     /* entry1 +0x0c V den */
        uint32_t p164lo = p[0x164/4] & 0xFFFF;
        int is_x1_payload = (p[0] == 1 && p164lo == RSZ_X1_V_NATIVE);
        if (is_x1_payload) rsz_w1_seen = p[1];
        uint32_t act = 0;
        /* BUILD 79 — RSZ WRITE PATH FULLY NEUTRALIZED (recon/log-only). Both levers
         * this block used are DEAD & dangerous now: (1) w1 flip = EEKO cmd2 freeze
         * [[project_b78_w1flip_dead_verdict_2026_07_03]]; (2) table patch WITHOUT the
         * flip = fn15178 else-branch {1,1,1,1} assert-brick. So we never write the
         * payload or the table here — a persisted menu arm=2/3 is now inert. The
         * coherent lever moved to the SSDEV record selector (sel_hook). We still
         * classify `act` for the ring so the log shows what WOULD have happened. */
        if (ra >= 2 && WEAK_READ(crop_preset_index) == 1) {
            if (p[0] == 1 && p[1] == 1 && !is_x1_payload) {
                act = 5;                                 /* non-1x3 mode-1 record */
            } else if (is_x1_payload) {
                act = (p[1] == 1) ? 1 : 4;               /* 1=would-flip 4=already-0 */
            } else {
                act = 3;                                 /* foreign content */
            }
        } else {
            /* UNARMED: if a stale patched table somehow persists (shouldn't in B79),
             * restore it defensively — but B79 never patches, so this is a no-op. */
            if (rsz_tbl_state != 1) {
                MEM(RSZ_TBL_E1_VNUM) = 1;
                MEM(RSZ_TBL_E1_VDEN) = 1;
                rsz_tbl_state = 1;
                rsz_restored++;
                act = 2;
            }
        }
        uint32_t ri = rsz_ring_n & 7;
        rsz_ring[ri][0] = (uint32_t)ds;
        rsz_ring[ri][1] = p[0];
        rsz_ring[ri][2] = p[1];
        rsz_ring[ri][3] = p164lo;
        rsz_ring[ri][4] = act;
        rsz_ring_n++;
    }
    /* === BUILD 98 (2026-07-30) — EEKO RATIO DESQUEEZE without the HW-RSZ enable ==========
     * [[project_eeko_blob_rom_mapping_2026_07_30]] + [[project_gconfig_x1_x5_resize_template_2026_07_30]]
     * B78 proved g_config[1]=0 (resize branch ON) freezes in X1 — the death was inside
     * FUN_01e14bd6 (HW RSZ unit enable with no ICU-side RSZ topology in the X1 graph).
     * Decoded call order inside the EEKO master recompute FUN_01e15178:
     *    0x01E152CA BL fn1500a  (C0F3A/YUV writer)
     *    0x01E15356 BL fn0f8b2  (outH/outV -> te2 -> compositor)   <-- ratio math LANDS HERE
     *    0x01E15368 BL fn14bd6  (HW RSZ enable, bytes ff f7 35 fc) <-- the B78 killer
     *    0x01E1538A BL fn14acc  (C0F11ACC/LESRSZ)
     * The ratio result reaches te2/compositor BEFORE the RSZ enable => NOP'ing that one BL
     * (Thumb-2, 4 B -> two 16-bit NOPs) keeps the geometry math and skips the unit that froze.
     * EEKO code lives in RAM at 0x01E00000 (ROM 0x8CE640.. is only the boot image), and ARM
     * writes into EEKO RAM are a proven path (B77/B90 tables). Code patch is new though: if
     * EEKO holds an I-cache copy, the NOP won't take -> expect B78-like freeze (power-cycle).
     * Ratios: outH = Hnum*inH/Hden, outV = Vnum*inV/Vden (inH=+0x15c=1904, inV=+0x164=1274).
     * 1x3 desqueeze needs V*3 (=3822, over the ~1280 YUV wall => impossible) or the equivalent
     * H/3 (1904->634, well under any wall) — so arm 3 squeezes H.
     * ORDERING IS SAFETY-CRITICAL: g_config[1]=1 with tbl != {1,1,1,1} hits the EEKO assert
     * (0x10a..0x110) = brick. So the unarmed path restores the table on EVERY hook call (which
     * runs before each 0x1F0 memcpy/IPC), guaranteeing EEKO never sees ratios without the gate. */
#define DSQ_BL_ADDR   0x01E15368u
#define DSQ_BL_ORIG   0xFC35F7FFu   /* bytes ff f7 35 fc = BL fn14bd6 */
#define DSQ_BL_NOP    0xBF00BF00u   /* bytes 00 bf 00 bf = NOP16 ; NOP16 */
#define DSQ_TBL_HNUM  0x01E4C2BC    /* entry1 +0x00 */
#define DSQ_TBL_HDEN  0x01E4C2C0    /* entry1 +0x04 */
    {
        int dq = WEAK_READ(dsq_arm);
        dsq_bl_live = MEM(DSQ_BL_ADDR);
        dsq_tbl_live[0] = MEM(DSQ_TBL_HNUM);
        dsq_tbl_live[1] = MEM(DSQ_TBL_HDEN);
        dsq_tbl_live[2] = MEM(RSZ_TBL_E1_VNUM);
        dsq_tbl_live[3] = MEM(RSZ_TBL_E1_VDEN);
        dsq_g1_seen     = p[1];
        /* Gate on payload CONTENT (B78 lesson: lv_dispsize races the transition). */
        int x1_payload = (p[0] == 1 && (p[0x164/4] & 0xFFFF) == RSZ_X1_V_NATIVE);
        if (dq >= 2 && WEAK_READ(crop_preset_index) == 1 && ds == 1 && x1_payload) {
            if (MEM(DSQ_BL_ADDR) == DSQ_BL_ORIG) { MEM(DSQ_BL_ADDR) = DSQ_BL_NOP; dsq_nop_w++; }
            MEM(DSQ_TBL_HNUM)    = 1;
            MEM(DSQ_TBL_HDEN)    = (dq >= 3) ? 3 : 1;   /* 2 = gate proof (1/1), 3 = H/3 */
            MEM(RSZ_TBL_E1_VNUM) = 1;
            MEM(RSZ_TBL_E1_VDEN) = 1;
            p[1] = 0;                                    /* g1 gate: resize branch ON */
            dsq_applied++;
        } else {
            /* self-healing restore — table FIRST (assert safety), then the code byte */
            if (MEM(DSQ_TBL_HDEN) != 1 || MEM(DSQ_TBL_HNUM) != 1) {
                MEM(DSQ_TBL_HNUM) = 1; MEM(DSQ_TBL_HDEN) = 1;
                MEM(RSZ_TBL_E1_VNUM) = 1; MEM(RSZ_TBL_E1_VDEN) = 1;
                dsq_restores++;
            }
            if (MEM(DSQ_BL_ADDR) == DSQ_BL_NOP) { MEM(DSQ_BL_ADDR) = DSQ_BL_ORIG; dsq_restores++; }
        }
    }
    /* === BUILD 101 (2026-07-30) — LESRSZ display V-resize via the COMPLETE source entry ====
     * B100 settled the write path empirically: EngDrvOuts saw 65294 calls but NEVER base
     * C0F11AC8/A88 (V=0/H=0), and the single-reg path reports icu_rsz n=0 -> neither ICU
     * writer ever touches the display resizer => EEKO programs it, from its own table.
     * That table is 0x01E4C52C (stride 0x488 / 0xE8), the one B90 already reached: B90's
     * write to the ratio field DID show up in C0F11ACC, so the path works.
     * Static diff of the active entries (both live in the EEKO blob):
     *   X1 0x01E4CD54 (bypass)          X5 0x01E4DBD4 (resize ON)
     *   +0x04/+0x0c out_H/out_V = 0/0   1152/768      <- ZERO is why X1 stays bypassed
     *   +0x28/+0x2c second out  = 0/0   1152/768
     *   +0x30/+0x34 flags       = 1/1   0/0
     *   +0x38..+0x44 taps       = 3,4,3,4   5,8,5,8
     *   +0x48/+0x4c, +0x50/+0x54 den/num = 1/1   45/32
     * The builder FUN_0068B1F8 sets dir = 0x80000000 (bypass) exactly when num == den,
     * which is precisely what X1's 1/1 produces — so B90 failed because it wrote ONE ratio
     * pair (reversed) while out dims stayed 0 and the flags stayed at 1.
     * Here we write the WHOLE entry, mirroring X5's structure with our own numbers:
     * out_H = in_H (H untouched), out_V = in_V/N, ratio = 32/(32*N) (num=32 keeps the
     * filter phase in Canon's proven regime), flags 0, taps 5,8,5,8.
     * 1x3 bins 3 columns => the image is compressed horizontally => shrinking V is the
     * desqueeze, and it stays far below the ~1280 YUV wall.
     * EEKO then derives C0F11AC8 (dir) and C0F11ACC (ratio) itself — success is visible
     * as AC8 flipping from 0x80000000 to 0 WITHOUT us writing any MMIO. */
    /* === BUILD 102 (2026-08-01) — three fixes on the B101 block, no new hypothesis ====
     * B101 result: the block DID engage (AC8 80000000->1, ACC=our 0x00200040, zero MMIO
     * written by us) but visually the image was only CROPPED, not scaled down: AD8 went
     * 0x437 (=1080-1) -> 0x86f (=2160-1) = x2 ENLARGE. So with +0x48=64/+0x4c=32 the block
     * computed out = in * (+0x48/+0x4c), i.e. the OPPOSITE orientation of what the X5 entry
     * (45/32 shrinking 1080->768 = x32/45) suggested. Semantics are not derivable statically
     * — this build is the empirical A/B:
     *   (0) ratio pairs SWAPPED: +0x48=+0x50=32 (was 32*n), +0x4c=+0x54=32*n (was 32).
     *       Verdict at the dump: AC8=0 + AD8 < 0x437 = shrink OK; AC8=1 + AD8 > 0x437 = still
     *       enlarge -> neither orientation shrinks -> scaling is driven elsewhere (+0x10.. / AD0).
     *   (a) gate on entry CONTENT (in=1904/1274), not just ds==1: B101 logs 009-011 show the
     *       write leaking into the X5 entry 0x01E4DBD4 during zoom transition (base is computed
     *       from live state while ds still reads 1).
     * ==== BUILD 103 (2026-08-01) — two corrections from the B102 camera test ====
     * B102 VERDICT (logs pt0002_005..012): the swap IS the right orientation — log 010 shows
     * AC8=0 (DOWN), ACC=0x00200040, AD8=0x21b (539 < 0x437) = the shrink criterion met, first
     * real downscale ever. Two problems it also exposed:
     *   (1) B102 restored the entry on ANY gate miss ("self-healing") — but zoom-bounce fires
     *       b4 several times in transition states, so every apply was undone immediately
     *       (log 007: appl=1 rest=1 saved=0 => "nothing happened"). Restore is now back to
     *       DISARM ONLY (B101 semantics); the table is static data, nothing else rewrites it.
     *   (2) menu 4/5 zeroed +0x10..+0x1c "X5-mirror window" — result: V block forced BYPASS
     *       (AC8=80000000, ACC=0) and the H block went insane (A88=1, A8C=0x00010020 = H 1/32),
     *       ending in Err70 (log 012). Those fields are NOT a window mirror: in X1 they feed a
     *       second path (likely the H block). DEAD until the EEKO consumer is decompiled —
     *       the whole fa>=4 branch is removed, menu is back to 0..3.
     * Remaining visual defect at stable shrink = per-line garbage/flicker: LESRSZ outputs
     * out_V lines while the compositor window (g_config +0x184/+0x188, log 012 shows native
     * 0x1de/0x4fa untouched) still presents 1274 => downstream partner is the NEXT recon
     * (semantics first: X5 has +0x188=0x47a=1146, not its out_V 768 — do not guess). */
    {
        static const uint16_t sqf_off[19] = {0x04,0x0c,0x28,0x2c,0x30,0x34,
                                             0x38,0x3c,0x40,0x44,0x48,0x4c,0x50,0x54,
                                             0x10,0x14,0x18,0x1c,0x64};
        int fa = WEAK_READ(sqf_arm);
        uint32_t f1 = MEM(SQ_STATE_BASE + 0x10), f2 = MEM(SQ_STATE_BASE + 0x14);
        uint32_t fb = SQ_TBL_BASE + ((f1 > 0xF) ? 0 : f1) * 0x488 + ((f2 > 0xF) ? 0 : f2) * 0xE8;
        sqf_base = fb;
        static const struct { uint16_t rbn, rbd, qvn, qvd, g164; uint32_t cvh; } sqf_var[] = {
            /* fa=2 */ {1,2,     3,8,    0,    1080},  /* ref = B735 (fit cancel, control) */
            /* fa=3 */ {540,637, 3,8,    0,    1274},  /* FULL FOV: read == compositor emit */
            /* fa=4 */ {1,2,     3,8,    2160, 2160},  /* pad probe: gcfg164 raised with read */
            /* fa=5 */ {270,637, 3,8,    2548, 2548},  /* full FOV x2 compress = DSQ target */
            /* fa=6 */ {1,2,     101,320,0,    1080},  /* out=404 contract probe */
        };
        int vi = (fa < 2) ? 0 : fa - 2; if (vi > 4) vi = 4;
        /* B739 gcfg164 payload patch — OWN gate (B105 lesson: the b4 call carrying the X1
         * payload never simultaneously has the selector on the X1 entry; B106 decoupling
         * made gc fire). Patches the compositor out-count at the SOURCE, pre-memcpy, so
         * the same reconfigure consumes a coherent producer==consumer pair. Idempotent
         * (only rewrites the native 1274); disarm needs no restore — an unpatched pass
         * carries the ROM-template 1274 again. */
        if (fa >= 2 && WEAK_READ(crop_preset_index) == 1 && ds == 1
            && sqf_var[vi].g164 && p[0] == 1 && (p[0x164/4] & 0xFFFF) == 1274) {
            p[0x164/4] = (p[0x164/4] & 0xFFFF0000) | sqf_var[vi].g164;
            sqf_gc++;
        }
        if (fa >= 2 && WEAK_READ(crop_preset_index) == 1 && ds == 1
            && MEM(fb + 0x00) == 1904 && MEM(fb + 0x08) == 1274)   /* content gate (a) */
        {
            /* ==== BUILD 736 (2026-08-02) — B735 verdict: COHERENT SET ACHIEVED. quad 3/8
             * gave stage-2 out 720/480 (law (a) confirmed: out = pad(in +0x00/+0x08) x quad,
             * resize regime only) and the image was CLEAN native-looking with V/2 AND V/3
             * active (canvas 540/360, no scramble, no freeze). "No visual change" is exact:
             * stage-2 FITS any canvas V to the full LCD (native 1080->480, ours 540->480)
             * => LESRSZ shrink is cancelled by the fit. The on-LCD desqueeze lever is the
             * stage-2 OUT V itself = quad V, Canon precedent (2,4): out 404<480 letterbox.
             * Visual V-compress x k vs native needs quad V = 3/(8k).
             * Multi-variant build (user: test several per card pull); fa = menu index. */
            /* ==== BUILD 737 (2026-08-02) — B736 verdict: ALL letterbox variants applied in
             * HW (VP out 240/160 as designed) and the DESQUEEZE RENDERED for the first time
             * (PNG: clean V-compressed band, x2 and x3) — but every out<480 variant = LV
             * STALL after 1-2 frames (B735 out=480 never stalled) => stage-2 out has a 480
             * contract with the ICU VRAM path (VRAM_StartVramPath OUT1 TFT expects full
             * 720x480 frame completion; LV twin runs in EEKO so no ICU hook sees it). */
            /* ==== BUILD 738 (2026-08-04) — B737 verdict: o2 FALSIFIED (dead in mode-3),
             * lever moved to fn_17254's +0x64 (canvas V of the ch 0xb/0xc read DMA;
             * B737 measured AD8 = +0x64 * rB - 1). B738 = read overscan (+0x64=2160,
             * rB=1/2 => downstream bit-identical native). */
            /* ==== BUILD 739 (2026-08-04) — B738 verdict: mechanism EXACT (cv held,
             * AD8=0x437 native, VP canvas 1080, VP out 720/480) yet IMMEDIATE LV stall.
             * => UNIFIED FLOW LAW (explains every stall so far): the VRAM path is a
             * handshaked producer->consumer chain; a consumer asking for MORE lines than
             * its producer emits deadlocks the LV (B738: read 2160 > compositor 1274;
             * B107: read 1080 > compositor 540; B736: TFT 480 > device out 240), while
             * a consumer taking FEWER lines is alive-with-artifacts (B734: 640 < 1274;
             * native X1: reads 1080 of the emitted 1274 = the known preview crop!).
             * X5 native runs exactly at equality (emit 768 == read 768).
             * B739 exploits the law instead of fighting it:
             *   fa=3 FULL-FOV: read EXACTLY what the compositor emits (+0x64=1274,
             *        LIVE164=0x4fa native), rB=540/637 -> 1080 -> native downstream.
             *        Shows the WHOLE develop V (the cropped bottom appears), mild 1.18x
             *        V-compress. Count-coherent at every link => no stall expected.
             *   fa=4 PAD PROBE: gcfg164 (compositor out count, patched AT SOURCE in this
             *        same payload pre-memcpy, B106 mechanism) = 2160 + read 2160 + rB=1/2.
             *        Decides: does the compositor emit gcfg164 lines (padding after its
             *        1274 content -> visible V/2 band) or only content lines (-> stall)?
             *   fa=5 TARGET: gcfg164=2548 + read 2548 + rB=270/637 -> full FOV in a x2
             *        V-compressed top band (the real desqueeze, if fa=4 proves padding).
             *   fa=6 out404 probe (Canon LCD letterbox entry (2,4)) — still untested. */
            if (!sqf_saved) {
                for (int i = 0; i < 19; i++) sqf_nat[i] = MEM(fb + sqf_off[i]);
                sqf_addr = fb; sqf_saved = 1;
            }
            uint32_t out_v = sqf_var[vi].cvh * sqf_var[vi].rbn / sqf_var[vi].rbd; /* device-stage in V, info only */
            /* ==== BUILD 109 (2026-08-01) — mode-3 resize template derived from Canon's OWN
             * table siblings (full-entry dumps of tbl 0x01E4C52C):
             *   (1,4) X1 LCD  = bypass:  out dims 0/0, flags 1/1, pairs 1/1,1/1, +0xd0=3
             *   (2,4) 720p dev = mode-3 WITH V-only resize: out = PADDED IN dims (1280/720),
             *         +0x28/+0x2c stay 0, device quad +0x38..+0x44 untouched, rA=1/1,
             *         rB = 3/4  <- Canon's own V-only shrink in the SAME graph
             *   (1,0) X1 HDMI = resize-active: out dims = padded in (1920/1280 for 1904/1274)
             * => B101-108 wrote out dims as the REDUCED output (637) and clobbered the device
             * quad — that is the derived cause of the pitch mess. Minimal correct diff vs the
             * native bypass entry is SIX fields:
             *   +0x04/+0x0c = 1920/1280 (padded input dims), +0x30/+0x34 = 0 (resize regime),
             *   +0x50 = 1, +0x54 = N (V ratio 1/N; (2,4) precedent has 3/4 here).
             * Everything else (unit-select 120/119/640/637, device quad 3,4,3,4, rA 1/1,
             * +0x28/+0x2c, canvas 1920x1080, +0x5c=100) stays NATIVE. */
            /* ==== BUILD 735 (2026-08-02) — B734 verdict: VP stage-2 out stayed 1440x960 with
             * padded 960/640 too => +0x04/+0x0c is NOT the quad input (it only changed the
             * read-side banding 3->2). Blob dump of ALL table entries pins the model:
             *   (5,0) X5 : in 1152/768, quad 5/8  -> 720x480 (LCD full, resize ACTIVE, works)
             *   (2,4)    : in 1280/720, quad 9/16 & 101/180 -> 720x404 (16:9 letterbox)
             * Two candidate causes of our 1440x960, both matching exactly:
             *   (a) pad(in +0x00/+0x08: 1904/1274 -> 1920/1280) x native X1 quad 3/4
             *   (b) stale stage-2 of entry (6,0) X10: 1152x5/4=1440, 768x5/4=960 (bounce
             *       passes X10; B109 X5 dumps kept 1440x960 => only mode-3 rewrites VP+0x1c)
             * B735 discriminates with ONE change vs B109: device quad = 3/8 (X5 pattern:
             * quad = LCD/input). (a) -> VP18=720/480 + clean; (b) -> VP18 stays 1440/960. */
            MEM(fb + 0x04) = 1920;   MEM(fb + 0x0c) = 1280;    /* padded in (B109/B735 proven) */
            MEM(fb + 0x28) = 0;      MEM(fb + 0x2c) = 0;       /* o2 back to native 0/0 (dead in mode-3, B737) */
            MEM(fb + 0x30) = 0;      MEM(fb + 0x34) = 0;       /* resize regime flags */
            MEM(fb + 0x38) = 3;      MEM(fb + 0x3c) = 8;                    /* quad H: 1920*3/8=720 */
            MEM(fb + 0x40) = sqf_var[vi].qvn; MEM(fb + 0x44) = sqf_var[vi].qvd; /* quad V: out = 1280*qv */
            MEM(fb + 0x50) = sqf_var[vi].rbn; MEM(fb + 0x54) = sqf_var[vi].rbd; /* rB: canvas V * rb */
            MEM(fb + 0x64) = sqf_var[vi].cvh;                  /* canvas V for the ch 0xb/0xc read side (fn_17254) */
            sqf_out_v = out_v; sqf_applied++;
        } else if (fa < 2 && sqf_saved && sqf_addr) {          /* DISARM ONLY -> restore */
            for (int i = 0; i < 19; i++) MEM(sqf_addr + sqf_off[i]) = sqf_nat[i];
            sqf_saved = 0; sqf_restored++;
        } else if (fa >= 2 && sqf_saved) {
            sqf_skipped++;                       /* armed, gate miss: keep entry written */
        }
    }
    /* === BUILD 99 (2026-07-30) — DESQUEEZE via g_config inH (+0x15c), no gate, no code patch ===
     * [[project_eeko_blob_rom_mapping_2026_07_30]] B98 proved the EEKO code patch never executes
     * (I-cache) and that g_config[1] drives EXACTLY two things in FUN_01e15178: the ratio source
     * and the fn14bd6 call. In the native bypass (g1=1) the ratios are forced to 1/1, so:
     *     outH = 1 * g_config[0x57] / 1   (0x57 = dword 87 = +0x15c = inH)
     *     outV = 1 * g_config[0x59] / 1   (0x59 = dword 89 = +0x164 = inV)
     * => writing +0x15c changes the compositor/te2 output width DIRECTLY, with the resize branch
     * still off: no g1 flip (B78), no table write (assert/brick), no EEKO code patch (I-cache).
     * The same field feeds FUN_01e14acc (C0F11ACC/LESRSZ) and the compositor FUN_01e14e92, so one
     * source field => EEKO recomputes the whole chain coherently in one pass. Canon itself varies
     * this field per mode (X1 1904 -> X5 1152), so it is a legitimate per-mode input, not a poke.
     * 1x3 anamorphic desqueeze = shrink H (V*3 would exceed the ~1280 YUV wall): 1904/3 = 634.
     * Idempotent: only patches when the field still holds the X1 native 1904, so a reused struct
     * can't be divided twice. Restore writes 1904 back if we are the ones who changed it. */
#define DSQ_INH_NATIVE 1904
    {
        int ia = WEAK_READ(inh_arm);
        uint32_t cur = p[0x15c/4];
        inh_live = cur;
        int x1_payload = (p[0] == 1 && (p[0x164/4] & 0xFFFF) == RSZ_X1_V_NATIVE);
        if (ia >= 2 && WEAK_READ(crop_preset_index) == 1 && ds == 1 && x1_payload) {
            if (cur == DSQ_INH_NATIVE) {
                uint32_t tgt = (ia == 2) ? (DSQ_INH_NATIVE / 2) : (DSQ_INH_NATIVE / 3);
                p[0x15c/4] = tgt;
                inh_wr = tgt;
                inh_applied++;
            }
        } else if (inh_wr && x1_payload && cur == inh_wr) {
            p[0x15c/4] = DSQ_INH_NATIVE;      /* disarm -> put the native width back */
            inh_wr = 0;
            inh_restores++;
        }
    }
    /* BUILD 90 — EEKO LV-S vertical squeeze via SOURCE table 0x01E4C52C (see decl block above).
     * Synchronous: b4_hook fires on ICU develop-path setup, ahead of EEKO's YuvToVram table read
     * (B77 precedent: ARM write to sibling 0x01E4C284 reached EEKO). Restore uses the STORED
     * patched address (not the freshly-computed sb) so a transient mode change can't corrupt a
     * different mode's entry. Native captured once (static table). Live ACC/AC8 = clobber check. */
    {
        int sqa = WEAK_READ(eeko_sq_arm);
        uint32_t s1 = MEM(SQ_STATE_BASE + 0x10);
        uint32_t s2 = MEM(SQ_STATE_BASE + 0x14);
        uint32_t sb = SQ_TBL_BASE + ((s1 > 0xF) ? 0 : s1) * 0x488 + ((s2 > 0xF) ? 0 : s2) * 0xE8;
        sq_idx1 = s1; sq_idx2 = s2; sq_base = sb;
        if (sqa >= 1 && WEAK_READ(crop_preset_index) == 1 && lv_dispsize == 1) {
            if (sq_nat50 == 0xFFFFFFFF) { sq_nat50 = MEM(sb + 0x50); sq_nat54 = MEM(sb + 0x54); }
            if (sqa >= 2) {
                uint32_t h = 16, v = 32;             /* arm2 = 2:1 shrink (out_V = 16/32 = 0.5) */
                if (sqa == 3) { h = 32; v = 48; }    /* arm3 = mild 1.5:1 (32/48 = 0.667) */
                MEM(sb + 0x50) = h;                  /* te[0x50] = H_factor (denom of vert scale) */
                MEM(sb + 0x54) = v;                  /* te[0x54] = V_factor (num) -> ACC=v|h<<16 */
                sq_wr50 = h; sq_wr54 = v; sq_paddr = sb; sq_patched = 1; sq_applied++;
            } else if (sq_patched && sq_paddr && sq_nat50 != 0xFFFFFFFF) {  /* arm==1: restore */
                MEM(sq_paddr + 0x50) = sq_nat50; MEM(sq_paddr + 0x54) = sq_nat54;
                sq_patched = 0; sq_restored++;
            }
        } else {
            if (sq_patched && sq_paddr && sq_nat50 != 0xFFFFFFFF) {
                MEM(sq_paddr + 0x50) = sq_nat50; MEM(sq_paddr + 0x54) = sq_nat54;
                sq_patched = 0; sq_restored++;
            }
        }
        sq_acc_live = shamem_read(0xC0F11ACC);
        sq_ac8_live = shamem_read(0xC0F11AC8);
    }
    /* BUILD 81 — rec4 read-window raise. ONLY on the rec4 payload (p[0]==4, i.e. the
     * sel_hook record switch is active), gated rw_arm + 1x3 X1. Raise +0x46 (hi16 of
     * the +0x44 dword = V read-window height) so develop reads MORE of the 2340 capture
     * rows; rec4's scaler downscales to its out (~1080) -> FOV grows, out stays <=1280.
     * Leave out fields (+0x144/+0x164) NATIVE = rec4's 1080 -> scaler ratio = readwin/1080. */
    {
        int rwa = WEAK_READ(rw_arm);
        rw_seen_p0 = p[0];
        if (p[0] == 4) rw_seen_rwin = (p[0x44/4] >> 16) & 0xFFFF;
        /* B756 — payload ORDERING ring (the B755 mystery: final g_config readwin
         * ended 0x310=784=X5/rec5 value while window held 1600 => a LATER memcpy
         * carries the X5 readwin into the X1 state). Record EVERY payload pass:
         * (p0<<28)|(ds<<24)|(rwin<<12)|window — who delivers what, in what order. */
        rwring[rwring_n & 7] = ((p[0] & 0xFu) << 28)
                             | (((uint32_t)lv_dispsize & 0xFu) << 24)
                             | (((p[0x44/4] >> 16) & 0xFFFu) << 12)
                             | (shamem_read(0xC0F08184) & 0xFFFu);
        rwring_n++;
        if (rwa >= 1 && WEAK_READ(crop_preset_index) == 1 && lv_dispsize == 1 && p[0] == 4) {
            uint32_t t = 0;
            if      (rwa == 1) t = 1600;
            else if (rwa == 2) t = 1800;
            else if (rwa == 3) t = 2100;
            else if (rwa == 4) t = 2339;   /* B751: == darkframe/capture rows (2340 would
                                            * starve the Hiv correction stream by 1 row) */
            /* B755 — INTERLOCK also on the PAYLOAD half (B754 hole: dest was
             * interlocked but this block fired regardless => readwin 1600 with
             * window 1317 = the mismatch freeze, bounce could not clear it). */
            if (t && shamem_read(0xC0F08184) == t) {
                p[0x44/4] = (p[0x44/4] & 0x0000FFFF) | (t << 16);  /* +0x46 = read-win V */
                rw_tgt = t;
                rw_applied++;
            }
        }
    }
    /* BUILD 83 — CONVERGENCE B80(rec4 output) + B62(CH19 input decimation). B82 froze
     * because g_config OUTPUT +0x164 is EEKO-recomputed (reverted 1170->1274 while input
     * decimated to 1169 = mismatch). [[project_b82_output_eeko_revert_2026_07_03]] FIX:
     * DON'T force the output — let rec4 (sel_arm=1) provide a coherent EEKO-recomputed
     * output (1080, holds/runs per B80). Here we ONLY match rec4's read-window (+0x46 =
     * input-side field, holds like +0x144) to the decimated count so the develop engine
     * expects exactly the 1169 rows CH19 delivers (no err70). Gate rec4 payload (p[0]==4)
     * + dev_dec_arm>=3 (CH19+C0F13068 already 2:1). NO +0x164/+0x144/+0x188 force. */
    /* BUILD 84 — match read-window (+0x46) to the decimated count on WHICHEVER record is
     * active: rec1 (p[0]==1, bypass, NO scaler ratio to break — cleanest) OR rec4 (p[0]==4,
     * scaler, for comparison). User toggles rec4 via sel_arm. B83 froze on rec4 because its
     * scaler ratio is baked 1280->1080; rec1 bypass has no ratio -> decimated 1169 full-FOV
     * rows display 1:1 in the native 1274 window = full FOV + minor letterbox, no mismatch. */
    {
        int dda = WEAK_READ(dev_dec_arm);
        /* B745 MIRROR-GUARD (RCA of B741-step3 + B744-step1 crashes): this block used
         * to fire on dda>=3 ALONE, while the C0F13068/CH19 decimation half was silently
         * dead (count commits via the LIST path, DEVCNT single-reg hook saw 0) => read-win
         * 1169 vs count 2339 => develop semaphore timeout (CRASH72 EekoSsrawToYuvLvPath:617).
         * Now the read-win only follows an ACTUALLY decimated count (same guard as B62's
         * CH19 mirror): no partner fired => nothing patched => native = safe. */
        uint32_t c13g = WEAK_READ(hivw_c13_new);
        if (!c13g) c13g = c13068_new;
        uint32_t ghi = (c13g >> 16) & 0xFFFF;
        if (dda >= 3 && WEAK_READ(crop_preset_index) == 1 && lv_dispsize == 1
            && (p[0] == 1 || p[0] == 4)
            && ghi >= 0x200 && ghi < 0x900) {                   /* count IS decimated */
            p[0x44/4] = (p[0x44/4] & 0x0000FFFF) | (ghi << 16); /* +0x46 read-win = the count itself */
            dec_vset_tgt = ghi;
            dec_vset_applied++;
        }
    }
    /* === B812 — OPTION 1 decimate-to-fit source seed (see decl block above). ===
     * Content-gated on the rec4 X1 record (p[0]==4, out lo16==0x438=1080) per the
     * B78 lesson (content, not lv_dispsize — transition payloads carry foreign
     * geometry). sel_arm=1 makes rec4 the active record; rec1 left untouched. */
    {
        int da = WEAK_READ(d2f_src);
        int is_rec4_x1 = (p[0] == 4 && (p[0x164/4] & 0xFFFF) == 0x438);
        if (is_rec4_x1 && ds == 1 && WEAK_READ(crop_preset_index) == 1) {
            d2f_hits++;
            if (da >= 1) {
                if (!d2f_dirty) {          /* first armed pass: snapshot native */
                    d2f_nat[0] = p[0x44/4];  d2f_nat[1] = p[0x114/4];
                    d2f_nat[2] = p[0x144/4]; d2f_nat[3] = p[0x164/4];
                    d2f_nat[4] = p[0x188/4];
                    d2f_nat_ok = 1;
                }
                /* B813 (da==2): WINDOW-ONLY seed, master W=2302. B812 verdict:
                 * EEKO re-derives out/comp/count from the window itself (comp=W-1,
                 * count=W+1) and DISCARDS a forced +0x188 -> stop writing the out
                 * fields, let the recompute do its job. Producer half (p[8]/p[0xc]
                 * in vssdev_hook) moves off the same W in the same reconfigure. */
                uint32_t win = (da >= 2) ? 2302u : D2F_WIN;
                p[0x44/4]  = (p[0x44/4]  & 0x0000FFFF) | (win << 16);
                p[0x114/4] = (p[0x114/4] & 0x0000FFFF) | (win << 16);
                if (da == 1) {             /* B812 reference level only */
                    p[0x144/4] = (p[0x144/4] & 0xFFFF0000) | D2F_OUT;
                    p[0x164/4] = (p[0x164/4] & 0xFFFF0000) | D2F_OUT;
                    p[0x188/4] = (p[0x188/4] & 0xFFFF0000) | D2F_OUT;
                }
                d2f_dirty = 1;
                d2f_writes++;
            } else if (d2f_dirty && d2f_nat_ok) {
                /* disarmed and the record may still carry our seed -> native back */
                p[0x44/4]  = d2f_nat[0]; p[0x114/4] = d2f_nat[1];
                p[0x144/4] = d2f_nat[2]; p[0x164/4] = d2f_nat[3];
                p[0x188/4] = d2f_nat[4];
                d2f_dirty = 0;
                d2f_restores++;
            }
        }
    }
    /* PATCH — coherent V-set at the SOURCE before the memcpy. NOT armable in this
     * build (b4_arm stays 0). RMW preserves the non-V half of each word. */
    if (WEAK_READ(b4_arm) == 1 && WEAK_READ(crop_preset_index) == 1 /* B46: was crop_preset==17 — enum .bss@0x4 collides w/ index .data@0x4 in .sym => cam_dump weak-reads wrong value (b4w=0). index is reliably exported (CONFIG_INT). [[project_coherent_state_verified_2026_06_05]] */ && ds == 1) {
        int t = WEAK_READ(b4_target);
        if (t >= 1280 && t <= B4_VMAX) {
            uint32_t hi = ((uint32_t)t) << 16;
            uint32_t lo = (uint32_t)t & 0xFFFF;
            /* BUILD 25 (2026-06-02) — STATIC TEMPLATE @0xFF93FAA0 (SSDEV_CON 1x3 g_config
             * template, DAT_00342fe8+0x1f0) decoded: V=1274 has THREE copies +0x144/+0x164/
             * +0x188 (+0x174/+0x178 are NOT V = workflow axis error). b4 raised +0x164/+0x188
             * but NEVER +0x144 → HYPOTHESIS: +0x144 = the INPUT read-extent that stayed 1274
             * → caused err70 (output raised, input clamped). Raise ALL THREE coherently +
             * vBUF (b4_arm master enlarges YUV buffer). te2 UNTOUCHED (X1 1:1 PATH B, no freeze). */
            /* BUILD 26 — CLAMP to the develop PLANE ceiling 1280 (o04->o08 span =
             * 0x280000/0x800). BUILD 25 wrote 1290 = OVERRAN the plane by 10 rows ->
             * err70 (NOT proof the input-read lever fails). Retest at 1280 (native+6,
             * fits plane + vBUF-enlarged YUV buffer) to ISOLATE whether raising the 3
             * V copies actually completes the conversion. If 1280 holds, the lever
             * works and the plane span is the next ceiling to reconstruct. */
            /* BUILD 37 — clamp raised 1280 -> plane ceiling 1536 (the develop plane is
             * now enlarged to 0x300000=1536 rows by the gated patch above). Staged test
             * = b4_target 1290 (the prior err70 point) now fits the enlarged plane → if
             * the conversion COMPLETES, the plane was the ceiling and the lever works. */
            uint32_t pv = (t > 1536) ? 1536u : (uint32_t)t;
            uint32_t plo = pv & 0xFFFF;
            /* BUILD 44 (2026-06-05) — THE MISSING FIELD: +0x46 = V READ-WINDOW source
             * height. id=43 recon + Ghidra (FUN_008e3380/364a) PROVED: +0x46 native =
             * 1280 = V-out(+0x164=1274)+6. Converter reads up to +0x46 source rows, writes
             * +0x164 output rows. Raising +0x164 ALONE (all prior builds) left +0x46=1280
             * → V-out>read-window → converter waits for rows that the window says don't
             * exist → DELIVERY HANG = err70 (NOT an overrun). This is why BUILD 4/5/25/26
             * "crashed": INCOMPLETE SET (missing +0x46), not a wrong branch. Scaling law
             * (Ghidra-verified): producer p[0xc]=t+8 >= +0x46=t+6 >= +0x164=t. +0x46 is the
             * high16 of the dword at +0x44 (native 0x05000000). +0x178 hi16 = read-window
             * CENTER = (+0x46)/2 (cosmetic re-center, else off-center/clip; +0x178 read in
             * g08==0 / X1 branch). te2/H/+0x168/+0x16c UNTOUCHED. [[project_coherent_state_verified_2026_06_05]] */
            uint32_t rw = pv + 6;                 /* read-window = V-out + native 6-row margin */
            if (rw > 1536) rw = 1536;             /* keep within develop plane ceiling */
            if (WEAK_READ(b4_diag) == 1) {
                /* BUILD 45 (2026-06-05) — DISTINCT per-field SENTINELS (offset-encoded) to
                 * trace SOURCE->working-copy propagation. id=44 showed +0x164/+0x178 reached
                 * the working copy but +0x144/+0x188/+0x46 stayed native; 2 Ghidra agents
                 * conflict (no write-back found, yet revert observed). These sentinels +
                 * V_OV_RWSCAN (full 0x1f0 scan) tell us per-field whether each write reaches,
                 * and AT WHAT OFFSET (rules out offset-shift vs overwrite). */
                p[0x144/4] = (p[0x144/4] & 0xFFFF0000) | 1444u;
                p[0x164/4] = (p[0x164/4] & 0xFFFF0000) | 1464u;
                p[0x188/4] = (p[0x188/4] & 0xFFFF0000) | 1488u;
                p[0x44/4]  = (p[0x44/4]  & 0x0000FFFF) | (1446u << 16);
                p[0x178/4] = (p[0x178/4] & 0x0000FFFF) | (1478u << 16);
                b4_sent_rb[0] = p[0x144/4]; b4_sent_rb[1] = p[0x164/4];
                b4_sent_rb[2] = p[0x188/4]; b4_sent_rb[3] = p[0x44/4];
                b4_sent_rb[4] = p[0x178/4];
            } else {
                p[0x144/4] = (p[0x144/4] & 0xFFFF0000) | plo;        /* V-out twin */
                p[0x164/4] = (p[0x164/4] & 0xFFFF0000) | plo;        /* V-out -> EDMAC -> C0F11394 */
                p[0x188/4] = (p[0x188/4] & 0xFFFF0000) | plo;        /* compositor window V */
                p[0x44/4]  = (p[0x44/4]  & 0x0000FFFF) | (rw << 16); /* +0x46 = V READ-WINDOW (THE FIX) */
                p[0x178/4] = (p[0x178/4] & 0x0000FFFF) | ((rw >> 1) << 16); /* +0x17a = read-window center = rw/2 */
            }
            (void)hi; (void)lo;
            b4_writes++;
        }
    }
    if (0) {  /* BUILD 17 dead block retained for history */
        int t = 0; if (t) {
            uint32_t hi = 0, lo = 0;
            /* BUILD 17 — g_config DISPLAY writes DISABLED (producer-isolation test).
             * FUN_00510fb8 = the WRONG (==0 setup) branch per workflow + these raise
             * the DISPLAY window (FUN_008e37b8 reads g_config +0x164) → display asks
             * 1450 while conversion still writes 1274 → over-read. Disable to isolate
             * the producer (vssdev). Re-enable in BUILD 18 once producer is validated. */
            (void)hi;
            /* BUILD 23 — re-enable ONLY +0x164 (V = scaler-V mult, FUN_008e37b8 -> C0F11394).
             * Clean staged test of the DISPLAY-SIZE lever in isolation: does C0F11394 follow
             * b4_target, and does the conversion hang (err70) or have slack? FUN_00510fb8 runs
             * on each LV reconfigure (==0 path setup), so this g_config build carries +0x164=T
             * -> FUN_008e37b8 computes C0F11394 V=T. Start T=1290 (+16 rows). +0x44/+0x188
             * stay native (compositor) — test SIZE alone first to read C0F11394 cleanly. */
            p[0x164/4] = (p[0x164/4] & 0xFFFF0000) | lo;
            b4_writes++;
        }
    }
}

/* === VERIFY (2026-06-17, id=73) — FUN_00511358 0x2ec EEKO-payload block recon =======
 * [[project_icu_eeko_ipc_payload_path_2026_06_17]]: the EEKO config family copies
 * payload+0x180 (0x5b dwords = 0x16c B; 0x180+0x16c = 0x2ec = whole block). ICU
 * FUN_00511358(blk,0) (called from FUN_0034310c = SSDEV_StartSsDevelopPath) registers
 * 0x2ec blocks and cache-flushes the RAM ones (FUN_000c13f0 size 0x2ec) for the
 * coprocessor -> the FLUSHED RAM block is the live EEKO-payload candidate. Two static
 * call sites: ROM template (DAT_00343984+idx*0x2ec = 0xFF943D3C+.., bit30 SET -> flush
 * skipped) and RAM block (param_2[0xb]+0x478, bit30 CLEAR -> flushed). Static read of
 * the ROM template showed +0x180 IDENTICAL across idx0..7 (const 8192/4096) = NOT
 * per-mode -> the per-mode resize geometry, if it exists at +0x180, must live in the
 * RAM block. THIS HOOK captures the runtime param_1 class (ROM/RAM via bit30) + its
 * +0x180 region per dispsize + scans 0x180..0x2ec of the X1 RAM block for dim-like
 * values (1274/2339/784) = decisive: does the live EEKO payload carry resize geometry
 * we could substitute here (hook FUN_00511358 before the cache flush, upstream of EEKO
 * recompute, persists vs B68 MMIO clobber)? PASSIVE, read-only, bounds-checked.
 * Cache set (0x511358>>5)&0x3f = 0x1A = FREE (b4=0x3D b6=0x3A b7=0x00 engio=0x24
 * lesrsz=0x0F vBUF-W=0x39). */
#define B8_HOOK_ADDR 0xFF511358
#define B8_HOOK_ORIG 0xE92D40F8   /* stmdb sp!,{r3,r4,r5,r6,r7,lr} (ROM-read confirmed) */
static volatile int      b8_install_ret = -1;
static volatile uint32_t b8_hits = 0;
static volatile uint32_t b8_p1   = 0;
static volatile uint32_t b8_nrom = 0, b8_nram = 0;   /* call counts by class */
static volatile uint32_t b8_ptr [3][2]    = {{0}};   /* [dispsize-slot][0=ROM,1=RAM] block base */
static volatile uint32_t b8_w180[3][2][8] = {{{0}}}; /* +0x180..+0x19c per slot/class */
static volatile uint16_t b8_soff[32] = {0};          /* id=75: full-struct dim scan offsets */
static volatile uint32_t b8_sval[32] = {0};          /* id=75: full-struct dim scan values  */
static volatile int      b8_sn = 0;
static volatile uint8_t  b8_ds[3] = {0,0,0};
/* id=76: id=75 refuted the CLAUDE.md V-set offsets (0x44/0x114/0x144/0x164/0x188 = const
 * across X1/X5/X10, non-dim). The REAL dim cluster (full-struct scan) sits at 0x68..0x78
 * (800/720, 960/880, 1168/1056, 1200/1200) + 0x98. Retarget per-slot capture there to
 * compare across zoom -> if these differ per mode, this is the live per-mode geometry. */
static const uint16_t    b8_vset_off[6] = {0x68, 0x6c, 0x70, 0x74, 0x78, 0x98};
static volatile uint32_t b8_vset[3][6] = {{0}};      /* [slot][k] first-seen word at b8_vset_off[k] */

static void b8_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    b8_hits++;
    uint32_t p1 = regs[0];
    b8_p1 = p1;
    if (!p1 || (p1 & 3)) return;
    /* id=74 FIX: id=73 captured real payload ptr p1=0x4069xxxx (CACHED ALIAS, bit30
     * set = physical 0x0069xxxx + 0x40000000) but the old guard rejected the whole
     * 0x40000000 range -> nrom=nram=0, B8SCAN n=0 on every dump. Accept the cached
     * alias too. Reading +0x180 dims via the cached alias is fine for passive recon. */
    if (!(p1 < 0x10000000u ||
          (p1 >= 0x40000000u && p1 < 0x50000000u) ||
          p1 >= 0xFF000000u)) return;
    int cls = (p1 & 0x40000000u) ? 0 : 1;   /* bit30 SET = ROM/cached (flush skipped); CLEAR = RAM/flushed */
    if (cls) b8_nram++; else b8_nrom++;
    int ds   = lv_dispsize;
    int slot = b3_slot_for(ds);
    b8_ds[slot] = (uint8_t)ds;
    volatile uint32_t* p = (volatile uint32_t*)p1;
    if (b8_ptr[slot][cls] == 0) {                 /* first of each class per dispsize */
        b8_ptr[slot][cls] = p1;
        for (int i = 0; i < 8; i++) b8_w180[slot][cls][i] = p[(0x180/4) + i];
        for (int k = 0; k < 6; k++) b8_vset[slot][k] = p[b8_vset_off[k] >> 2];  /* id=75 */
    }
    if (ds == 1) {                     /* id=75: scan WHOLE struct 0x00..0x2ec for dim-like halves */
        int n = 0;
        for (int off = 0x00; off < 0x2ec && n < 32; off += 4) {
            uint32_t v  = p[off >> 2];
            uint32_t lo = v & 0xFFFF, hi = (v >> 16) & 0xFFFF;
            if ((lo >= 780 && lo <= 2400) || (hi >= 780 && hi <= 2400)) {
                b8_soff[n] = (uint16_t)off;
                b8_sval[n] = v;
                n++;
            }
        }
        b8_sn = n;
    }
}

/* ========================================================================
 * BUILD 49 (2026-06-06) — FUN_008e37b8 post-memcpy THUMB ROM hook (THE coherent node).
 * Ghidra-verified [[project_hook_point_verified_2026_06_06]]: FUN_008e37b8 (0xFF8E37B8,
 * THUMB) does memcpy(g_config 0x01E81A80, param_1, 0x1f0) @0xFF8E37C6, THEN computes
 * C(source height @0x01E81C9C+0xc) + producer(Preview_Control 0x01E81C70) + EDMAC
 * (C0F11394) all from g_config[0x164] (=MASTER V). Every prior b4 build patched
 * FUN_00510fb8 = the SETUP branch (param_1[0x85]==0); the live per-frame path
 * re-memcpys native values -> +0x164 reverted (only +0x188 stuck, compositor-only ->
 * black bars gone but starve/hang). Patching the g_config DEST HERE (after memcpy,
 * before all consumers) is coherent every reconfigure: FUN_008e37b8 recomputes
 * C/producer/EDMAC from our raised value -> no delivery-hang. patch_hook_function is
 * ARM-only (can't hook Thumb), and there is NO ARM caller / no static dispatch ptr
 * (two Ghidra agents), so this is a hand-assembled Thumb trampoline + 3-word RMW ROM
 * patch (keystone-assembled, capstone-verified — /tmp/e37_build2.py).
 * Hook @0xFF8E37CA: `ldr.w pc,[pc,#4]` -> e37_tramp (RMW because the 4-byte strd @D2
 * blocks any clean 4-aligned 8-byte window; CA-D1 = 4 clean 2-byte instrs). Trampoline
 * calls e37_patch_gconfig (C), re-execs the 4 displaced Thumb instrs (ldr r7=0x01E80390,
 * movs r5#0, ldr r4=0x01E81A80, movs r0#0x11, strd r5,r0,[r7,#0x58]) then returns to
 * 0xFF8E37D6. Gate crop_preset_index==1 && X1. e37_arm(=b4_arm)==0 => passthrough
 * (trampoline runs, patch skipped) = integrity test isolating asm from logic (v260
 * protocol). Install gated by e37_install (crop_rec menu, default 0). Trampoline lives
 * in module memory (ICU-executable, proven by patch_hook_function's logging_hooks). */
#define E37_GCFG   0x01E81A80
#define E37_VMAX   1664
extern volatile int __attribute__((weak)) e37_install;   /* crop_rec menu: 1 = plant ROM hook */
/* b4_arm (PATCH vs passthrough) + b4_target (target V) reused — declared above. */

static volatile uint32_t e37_fires      = 0;   /* trampoline C-handler invocations */
static volatile uint32_t e37_writes     = 0;   /* times g_config actually patched */
static volatile int      e37_patched    = 0;   /* ROM hook planted */
static volatile int      e37_ret        = -1;  /* install rc (3 patch_memory packed) */
static volatile uint32_t e37_tramp_addr = 0;

/* 48-byte Thumb-2 trampoline. keystone-assembled + capstone round-trip verified.
 * cfunc_lit @ +0x28 = 0 (patched at install -> &e37_patch_gconfig). ret_lit @+0x2C =
 * 0xFF8E37D7 (return into FUN_008e37b8 @0xFF8E37D6 | Thumb). DO NOT EDIT BYTES BY HAND. */
static __attribute__((aligned(4))) uint8_t e37_tramp[48] = {
    0x2D,0xE9,0x0F,0x50,  /* +00 push.w {r0-r3,r12,lr}      */
    0x08,0x48,            /* +04 ldr   r0,[pc,#0x20]=cfunc  */
    0x80,0x47,            /* +06 blx   r0                   */
    0xBD,0xE8,0x0F,0x50,  /* +08 pop.w {r0-r3,r12,lr}       */
    0x40,0xF2,0x90,0x37,  /* +0C movw  r7,#0x0390           */
    0xC0,0xF2,0xE8,0x17,  /* +10 movt  r7,#0x01E8 (=0x01E80390) */
    0x00,0x25,            /* +14 movs  r5,#0                */
    0x41,0xF6,0x80,0x24,  /* +16 movw  r4,#0x1A80           */
    0xC0,0xF2,0xE8,0x14,  /* +1A movt  r4,#0x01E8 (=0x01E81A80) */
    0x11,0x20,            /* +1E movs  r0,#0x11             */
    0xC7,0xE9,0x16,0x50,  /* +20 strd  r5,r0,[r7,#0x58]     */
    0xDF,0xF8,0x04,0xF0,  /* +24 ldr.w pc,[pc,#4]=ret_lit   */
    0x00,0x00,0x00,0x00,  /* +28 cfunc_lit (install-patched)*/
    0xD7,0x37,0x8E,0xFF   /* +2C ret_lit = 0xFF8E37D7       */
};

/* Trampoline C handler (no args). Patches g_config DEST after the memcpy, before
 * FUN_008e37b8's C/producer/EDMAC computations. MUST be fast + non-blocking. */
static void e37_patch_gconfig(void)
{
    e37_fires++;
    if (WEAK_READ(b4_arm) != 1) return;                 /* passthrough = integrity test */
    if (WEAK_READ(crop_preset_index) != 1) return;      /* 1x3 only */
    if (lv_dispsize != 1) return;                       /* X1 only */
    int t = WEAK_READ(b4_target);
    if (t < 1280 || t > E37_VMAX) return;
    uint32_t lo = (uint32_t)t & 0xFFFF;
    uint32_t rw = (uint32_t)t + 6;                      /* +0x46 read-window = V+6 (native delta) */
    volatile uint32_t* g = (volatile uint32_t*)E37_GCFG;
    g[0x144/4] = (g[0x144/4] & 0xFFFF0000) | lo;        /* V twin */
    g[0x164/4] = (g[0x164/4] & 0xFFFF0000) | lo;        /* MASTER V -> C/producer/EDMAC->C0F11394 */
    g[0x188/4] = (g[0x188/4] & 0xFFFF0000) | lo;        /* compositor window V */
    g[0x44/4]  = (g[0x44/4]  & 0x0000FFFF) | (rw << 16);/* +0x46 read-window V */
    g[0x178/4] = (g[0x178/4] & 0x0000FFFF) | ((rw >> 1) << 16); /* +0x17a center = rw/2 */
    e37_writes++;
}

/* === OMNIBUS RECON A (2026-06-02) — PROPERTY 0x80000039 (movie-param) capture ==
 * The untouched UPSTREAM config-block layer (consolidation w7m3e3fef). FUN_002e9664
 * @0xFF2E9664 reads a 6-word block {mode,size,framerate,type,zoom,+1} from PROP
 * 0x80000039 and pushes it to WinSystem; the WHOLE LV reconfigure (develop->g_config
 * ->EEKO) derives from it. = Bilal "per-preset source globals" at the Canon PROPERTY
 * layer the project never reached. Capture per dispsize to see if 'size'/'framerate'
 * carry the per-preset geometry/timing. buf[0]=mode buf[1]=size buf[2]=framerate
 * buf[3]=type buf[4]=zoom. PURE RECON (read-only PROP_HANDLER). */
#define PROP_MOVIE_PARAM_5D3 0x80000039
static volatile uint32_t pmv[3][6]  = {{0}};   /* per-dispsize movie-param words */
static volatile uint8_t  pmv_ds[3]  = {0,0,0};
static volatile uint32_t pmv_hits   = 0;
static volatile uint32_t pmv_len    = 0;

PROP_HANDLER(PROP_MOVIE_PARAM_5D3)
{
    pmv_hits++;
    pmv_len = len;
    int slot = b3_slot_for(lv_dispsize);
    pmv_ds[slot] = (uint8_t)lv_dispsize;
    int n = (int)(len >> 2);
    if (n > 6) n = 6;
    if (n < 0) n = 0;
    for (int i = 0; i < n; i++) pmv[slot][i] = buf[i];
}

/* vBUF hook — YUV develop buffer redirect @ 0xFF166170 (str r2,[r0,#0] in
 * mnavLvAllocateWriteMemory FUN_00166080). r2=base, r5=size, r0/r1=out ptrs.
 * When base==0x4EE00000 (type-0xd LV YUV) && armed && 1x3: redirect base->Ext1
 * (0x4A000000) + size->0xE00000. = Bilal recipe step 3 (bigger buffer before V).
 * Build1: redirect only (native V) to validate Ext1 free + consumers follow. */
extern volatile int      __attribute__((weak)) vbuf_arm;
extern volatile uint32_t __attribute__((weak)) vbuf_ext1_base;
extern volatile uint32_t __attribute__((weak)) vbuf_ext1_size;
/* vFINAL coherent ingest-raise. te2 V_in raised in crop_rec idle; C0F08030 (ingest row
 * count) raised HERE via FUN_00491720 hook (param_1[8] = regs[5] @ 0xFF491988). */
extern volatile int      __attribute__((weak)) vfinal_mode;
extern volatile int      __attribute__((weak)) vfinal_vin;
extern volatile int      __attribute__((weak)) vfinal_writes;
extern volatile uint32_t __attribute__((weak)) vfinal_te2[];
extern volatile int      __attribute__((weak)) vcrop_mode;
extern volatile int      __attribute__((weak)) vcrop_writes;
extern volatile uint32_t __attribute__((weak)) vcrop_native_5c;
extern volatile uint32_t __attribute__((weak)) vcrop_native_64;
extern volatile int      __attribute__((weak)) vat_mode;
extern volatile uint32_t __attribute__((weak)) vat_iv4;
extern volatile uint32_t __attribute__((weak)) vat_ent0_live;
extern volatile uint32_t __attribute__((weak)) vat_ent1_live;
extern volatile int      __attribute__((weak)) vat_writes;
extern volatile uint32_t __attribute__((weak)) vat_ent1;
extern volatile uint32_t __attribute__((weak)) vfinal_iv4;
extern volatile uint32_t __attribute__((weak)) vfinal_idx[];
extern volatile uint32_t __attribute__((weak)) vfinal_ent[];
extern volatile int      __attribute__((weak)) vfb_mode;
extern volatile int      __attribute__((weak)) vfb_v;
extern volatile int      __attribute__((weak)) vfb_denom;
extern volatile int      __attribute__((weak)) vfb_edmac_en;
extern volatile int      __attribute__((weak)) vfb_writes;
extern volatile int      __attribute__((weak)) vfb_applied;
extern volatile uint32_t __attribute__((weak)) vfb_te2_vin_live;
extern volatile uint32_t __attribute__((weak)) vfb_size_live;
extern volatile uint32_t __attribute__((weak)) vfb_edmac_live;
extern volatile int      __attribute__((weak)) ved_mode;
extern volatile int      __attribute__((weak)) ved_chan;
extern volatile int      __attribute__((weak)) ved_ya;
extern volatile int      __attribute__((weak)) vsrc_mode;
extern volatile int      __attribute__((weak)) vsrc_v;
extern volatile uint32_t __attribute__((weak)) vsrc_state;
extern volatile uint32_t __attribute__((weak)) vsrc_rec;
extern volatile uint32_t __attribute__((weak)) vsrc_native_v;
extern volatile uint32_t __attribute__((weak)) vsrc_native_h;
extern volatile int      __attribute__((weak)) vsrc_is_ram;
extern volatile int      __attribute__((weak)) vsrc_writes;
/* vTE2T — te2 entry+0x08 (preview V) change-tracker (crop_rec idle, recon). */
extern volatile int      __attribute__((weak)) vte2t_mode;
extern volatile int      __attribute__((weak)) vte2t_v;
extern volatile int      __attribute__((weak)) vte2t_ring_idx;
extern volatile int      __attribute__((weak)) vte2t_changes;
extern volatile int      __attribute__((weak)) vte2t_writes;
extern volatile uint32_t __attribute__((weak)) vte2t_h;
extern volatile uint32_t __attribute__((weak)) vte2t_v_cur;
extern volatile uint32_t __attribute__((weak)) vte2t_30;
extern volatile uint32_t __attribute__((weak)) vte2t_40;
extern volatile uint32_t __attribute__((weak)) vte2t_44;
extern volatile uint32_t __attribute__((weak)) vte2t_50;
extern volatile uint32_t __attribute__((weak)) vte2t_54;
extern volatile uint32_t __attribute__((weak)) vte2t_d0;
extern volatile uint32_t __attribute__((weak)) vte2t_v_first;
extern volatile uint32_t __attribute__((weak)) vte2t_v_min;
extern volatile uint32_t __attribute__((weak)) vte2t_v_max;
extern volatile uint32_t __attribute__((weak)) vte2t_mi1;
extern volatile uint32_t __attribute__((weak)) vte2t_mi2;
extern volatile uint32_t __attribute__((weak)) vte2t_active;
extern volatile uint32_t __attribute__((weak)) vte2t_active_v;
extern volatile uint32_t __attribute__((weak)) vte2t_req;
extern volatile uint32_t __attribute__((weak)) vte2t_app;
extern volatile uint32_t __attribute__((weak)) vte2t_ring_ms[];
extern volatile uint32_t __attribute__((weak)) vte2t_ring_v[];
extern volatile uint32_t __attribute__((weak)) vte2t_ring_src[];
/* vED — SetEDmac WORKER (FUN_ffa02c84, RAM-reloc @0x000124C4) ya-substitute.
 * regs: r0=chan r1=addr r2=EDMAC_INFO* r3=flags. Worker packs size=(ya<<16)|xa
 * from [r2+0x1c]=ya later -> modifying it at entry takes effect. LOG counts +
 * captures native ya/addr for the target channel; PATCH writes ved_ya (gated). */
static volatile int      ved_install_ret  = -1;
static volatile uint32_t ved_hits         = 0;   /* total worker calls seen */
static volatile uint32_t ved_chan_hits    = 0;   /* calls matching ved_chan */
static volatile int      ved_writes       = 0;
static volatile uint32_t ved_last_addr    = 0;
static volatile uint32_t ved_last_info    = 0;
static volatile uint32_t ved_last_native_ya = 0;
static volatile uint32_t ved_last_native_xa = 0;
static void ved_worker_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    ved_hits++;
    /* recon ALWAYS runs when hook installed (read-only, cheap) — independent of
     * ved_mode so we don't miss the channel if menu left OFF. Only PATCH is gated. */
    uint32_t chan = regs[0];
    if (chan != (uint32_t)WEAK_READ(ved_chan)) return;
    uint32_t addr = regs[1], info = regs[2];
    ved_chan_hits++;
    ved_last_addr = addr;
    ved_last_info = info;
    if (info >= 0x1000 && info < 0x40000000 && (info & 3) == 0) {
        ved_last_native_ya = MEM(info + 0x1c);
        ved_last_native_xa = MEM(info + 0x14);
        if (WEAK_READ(ved_mode) >= 2 && lv && lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
            MEM(info + 0x1c) = (uint32_t)WEAK_READ(ved_ya);   /* in-flow line-count substitute */
            ved_writes++;
        }
    }
    (void)stack; (void)pc;
}
/* vSRC prepro V-load hook (FUN_ff492274 @0xFF492390 = `ldr r1,[r0,#0x10]`, r0=rec).
 * Runs DURING reconfigure when LVx1_STATE is live (idle reads garbage). regs[0]=rec
 * (per-mode geometry record). PATCH source MEM(rec+0x10)=vsrc_v if RAM+sane -> the
 * re-executed ldr + all consumers (MARV/buffer/EEKO) reading rec this reconfigure get
 * raised V coherently. LOG resolves reconfigure-time rec ROM/RAM + confirms native=1274. */
static volatile int      vsrch_install_ret = -1;
static volatile uint32_t vsrch_hits = 0, vsrch_writes = 0;
static volatile uint32_t vsrch_last_rec = 0, vsrch_last_v = 0;
static void vsrc_vload_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    vsrch_hits++;
    uint32_t rec = regs[0];
    vsrch_last_rec = rec;
    if (rec >= 0x1000 && rec < 0xFFFFFFF0 && (rec & 3) == 0) {
        uint32_t v = MEM(rec + 0x10);
        vsrch_last_v = v;
        if (WEAK_READ(vsrc_mode) >= 2 && rec < 0xE0000000 &&
            v >= 512 && v <= 2400 &&
            lv && lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
            MEM(rec + 0x10) = (uint32_t)WEAK_READ(vsrc_v);   /* coherent source substitute */
            vsrch_writes++;
        }
    }
    (void)stack; (void)pc;
}
static volatile int      vfinal_v_install_ret = -1;
static volatile int      vfinal_v_hits        = 0;
static volatile uint32_t vfinal_v_native      = 0;
/* vRECON (2026-05-27): the vfinal hook @0xFF491988 fires DURING the 1x3 X1 prepro
 * reconfigure (confirmed: vfinal_v_hits>0). r4 = work-struct base (param_1), r5 = V
 * (work+0x20). At THIS firing moment the LVx1_STATE @0x00032570 is live (unlike idle,
 * where vSRC v2 read garbage). Capture the work-struct + the live per-mode geometry
 * record (state[0x10] -> record, record+0x10 = the COHERENT source V that fans out to
 * MARV+EEKO+buffer). If rec is RAM + rec+0x10==1274 HERE, this firing site is a valid
 * coherent-source patch point. Passive, guarded reads only. */
static volatile uint32_t vrecon_work   = 0;   /* r4 = work-struct base                */
static volatile uint32_t vrecon_w20    = 0;   /* MEM(work+0x20) = V (==regs[5])        */
static volatile uint32_t vrecon_w24    = 0;   /* MEM(work+0x24) = H offset (param_1[9])*/
static volatile uint32_t vrecon_state0 = 0;   /* MEM(0x00032570) = state[0] (sub-buf)  */
static volatile uint32_t vrecon_rec    = 0;   /* MEM(0x00032570+0x10) = record ptr     */
static volatile uint32_t vrecon_rec_v  = 0;   /* MEM(rec+0x10) = coherent source V     */
static volatile uint32_t vrecon_rec_h  = 0;   /* MEM(rec+0x08) = source H              */
static volatile int      vrecon_rec_isram = 0;/* rec in RAM (<0xE0000000) = patchable  */
static void vfinal_v_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    vfinal_v_hits++;
    vfinal_v_native = regs[5];          /* native V (param_1[8]) = C0F08030 ingest (4562). LOG-only.
                                         * First PATCH isolates te2 V_in (scaler ingest); C0F08030
                                         * native=4562 already >2340, so don't touch yet. */
    /* vRECON: work-struct + live per-mode record capture (passive). */
    uint32_t work = regs[4];
    vrecon_work = work;
    if (work >= 0x1000 && work < 0xFFFFFFF0 && (work & 3) == 0) {
        vrecon_w20 = MEM(work + 0x20);
        vrecon_w24 = MEM(work + 0x24);
    }
    vrecon_state0 = MEM(0x00032570);
    uint32_t rec = MEM(0x00032570 + 0x10);   /* state[0x10] = active per-mode record ptr */
    vrecon_rec = rec;
    if (rec >= 0x1000 && rec < 0xFFFFFFF0 && (rec & 3) == 0) {
        vrecon_rec_v = MEM(rec + 0x10);
        vrecon_rec_h = MEM(rec + 0x08);
        vrecon_rec_isram = (rec < 0xE0000000) ? 1 : 0;
    }
    (void)regs; (void)stack; (void)pc;
}
static volatile int      vbuf_install_ret = -1;
static volatile int      vbuf_calls       = 0;
static volatile int      vbuf_hit_4ee     = 0;
static volatile int      vbuf_redir       = 0;
static volatile int      vbuf_last_preset = -1;
static volatile uint32_t vbuf_last_base   = 0;
static void vbuf_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    vbuf_calls++;
    uint32_t base = regs[2];
    vbuf_last_base = base;
    if (base == 0x4EE00000u) {            /* type-0xd LV YUV buffer */
        vbuf_hit_4ee++;
        vbuf_last_preset = (int)WEAK_READ(crop_preset_index);
        /* BUILD 14 — b4_arm is the MASTER coherent switch. Base-relocate engages
         * on EITHER vbuf_arm (standalone, proven-safe native-size test) OR b4_arm
         * (full coherent set). This way flipping B4=PATCH alone brings up the
         * WHOLE set (buffer+V+producer) on ONE reconfigure — no isolated-component
         * arming (that froze: see feedback_deadend_incomplete_set_lens). */
        int master = WEAK_READ(b4_arm);
        if ((WEAK_READ(vbuf_arm) || master) && WEAK_READ(crop_preset_index) == 1) {
            regs[2] = WEAK_READ(vbuf_ext1_base);   /* base -> 0x4A000000 (Ext1) */
            /* SIZE redirect ONLY with b4_arm (coherent with the V raise). The
             * oversized buffer is a GEOMETRY SIGNAL (consumers derive rows from
             * size) → arming it WITHOUT the matching g_config/producer V froze
             * (BUILD 13 logs: vBUF size armed alone = freeze, b4 never fired).
             * Native-size relocate (b4 off) = proven no-freeze. */
            if (master && WEAK_READ(b4_target) > 1280) {
                /* +96 rows margin: vssdev raises develop window to b4_target+38; the
                 * conversion buffer must hold the LARGER (window), so size for
                 * b4_target+96 to avoid an 8-38 row overflow. */
                uint32_t t  = (uint32_t)WEAK_READ(b4_target) + 96u;
                uint32_t sz = (t * 3808u + 0xFFFu) & ~0xFFFu;
                if (sz > 0x4A2000u && sz <= WEAK_READ(vbuf_ext1_size)) regs[5] = sz;
            }
            vbuf_redir++;
        }
    }
}

/* vBUF-W hook — YUV WRITE allocator redirect @ 0xFF165F24 (str r3,[r0,#0] in
 * mnavLvAllocateWriteMemory FUN_00165E30, type-0xd). Agent proved reader (FUN_00166080,
 * hooked @0xFF166170) and WRITER (this, FUN_00165E30) are SEPARATE functions -> we only
 * redirected the reader -> writer wrote native 0x4EE00000 while reader read Ext1 -> flicker.
 * Redirect r3 (write base) -> Ext1 too, so reader+writer agree. Keep native size. */
static volatile int vbuf_w_install_ret = -1;
static volatile int vbuf_w_redir       = 0;
static volatile int vbuf_w_hit         = 0;
static void vbuf_write_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    if (regs[3] == 0x4EE00000u) {            /* type-0xd LV YUV write base */
        vbuf_w_hit++;
        /* BUILD 14 — match reader: engage on vbuf_arm OR b4_arm (master). Writer
         * must agree with reader on base or reader-Ext1/writer-native split tears. */
        if ((WEAK_READ(vbuf_arm) || WEAK_READ(b4_arm)) && WEAK_READ(crop_preset_index) == 1) {
            regs[3] = WEAK_READ(vbuf_ext1_base);   /* -> 0x4A000000, native size kept (r5) */
            vbuf_w_redir++;
        }
    }
}

/* v247 hook — _EngDrvOut entry @ 0xFF290C80. Filter MARV + EEKO targets,
 * push into ring for post-cycle write-order analysis. PASSIVE.
 *
 * v2 (2026-05-17 PM6 update): Drop self-flood from our own crop_rec.c
 * (line 2160-2180 writes 0xC0F0815C as part of reg_override_1x3 every
 * frame, 60%+ of ring entries). Empirical pt0001_001..018: ring
 * dominated by ca=0x16014f34 reg=0xC0F0815C — useless for retrigger
 * analysis. Plus dedicated rings for the V/mode/H trio (08030/24/38)
 * empirically written in lock-step by FUN_00345xxx (pt0001 init dump). */
static void v247_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    /* v250 (2026-05-21) — UNFILTERED snapshot at chokepoint entry. Captures
     * every ICU _EngDrvOut write (incl. self-flood) for completeness. Map
     * accumulates across LV session → final RATE dump emits 3-way diff. */
    v250_record_icu(regs[0], regs[1],
                    (uint32_t)PATCH_HOOK_CALLER(), (int)lv_dispsize);

    uint32_t reg = regs[0];

    /* Self-flood drop — crop_rec.c:2160 reg_override path. Useless for
     * MARV retrigger analysis, dominates ring otherwise. */
    if (reg == 0xC0F0815Cu) { v247_skipped_self++; return; }

    /* Fast range check — most _EngDrvOut calls miss. */
    int is_marv = ((reg & 0xFFFFF000u) == 0xC0F08000u);
    int is_eeko_size   = (reg == 0xC0F11394u);
    int is_eeko_chroma = (reg == 0xC0F1A00Cu);
    int is_lvscale     = (reg == 0xC0F11ACCu);  /* YUV_LV_S_V aspect on screen */
    if (!is_marv && !is_eeko_size && !is_eeko_chroma && !is_lvscale) return;

    int named = -1;
    for (int i = 0; i < 5; i++) {
        if (reg == v247_named_regs[i]) { named = i; break; }
    }
    if (named >= 0) v247_per_reg[named]++;
    if (is_marv)    v247_marv_count++;
    v247_total++;

    int32_t ms = (int32_t)get_ms_clock() - wtrace_t0;
    uint8_t ds = (uint8_t)lv_dispsize;
    uint8_t pr = (uint8_t)(WEAK_READ(crop_preset_index) & 0xff);
    uint32_t lr = (uint32_t)PATCH_HOOK_CALLER();
    uint32_t val = regs[1];

    /* Per-reg dedicated rings for V/mode/H trio (always visible). */
    if (reg == 0xC0F08030u) {
        uint32_t w = v247_m30_w & (V247_M30_RING - 1);
        v247_m30_w = (v247_m30_w + 1) & (V247_M30_RING - 1);
        v247_m30[w].ms = ms; v247_m30[w].dispsize = ds;
        v247_m30[w].preset = pr; v247_m30[w].val = val;
        v247_m30[w].caller_pc = lr;
    } else if (reg == 0xC0F08024u) {
        uint32_t w = v247_m24_w & (V247_M24_RING - 1);
        v247_m24_w = (v247_m24_w + 1) & (V247_M24_RING - 1);
        v247_m24[w].ms = ms; v247_m24[w].dispsize = ds;
        v247_m24[w].preset = pr; v247_m24[w].val = val;
        v247_m24[w].caller_pc = lr;
    } else if (reg == 0xC0F08038u) {
        uint32_t w = v247_m38_w & (V247_M38_RING - 1);
        v247_m38_w = (v247_m38_w + 1) & (V247_M38_RING - 1);
        v247_m38[w].ms = ms; v247_m38[w].dispsize = ds;
        v247_m38[w].preset = pr; v247_m38[w].val = val;
        v247_m38[w].caller_pc = lr;
    }

    /* Main ring captures everything that passes the filter. */
    uint32_t w = v247_ring_w & (V247_RING - 1);
    v247_ring_w = (v247_ring_w + 1) & (V247_RING - 1);

    v247_ring[w].ms        = ms;
    v247_ring[w].reg_idx   = (uint8_t)(named >= 0 ? named : 0xff);
    v247_ring[w].dispsize  = ds;
    v247_ring[w].flags     = pr;
    v247_ring[w].reg       = reg;
    v247_ring[w].val       = val;
    v247_ring[w].caller_pc = lr;
}

/* === v248 (2026-05-17 PM8b) — YUV LV scaler arg tracer (PASSIVE). ===
 *
 * Hook FUN_0068B8A0 @ 0xFF68B8A0 entry. ROM-verified writer of 8-reg cluster
 * C0F11AC8..C0F11AE4 via FUN_0068B1F8 (struct builder) → FUN_00290DA4
 * (EngDrvOuts batch). NOTE: batch writer FUN_00290DA4 does direct *ptr=val
 * loop — BYPASSES _EngDrvOut → v247 hook MISSES these writes entirely.
 * v248 is the only way to see when this cluster is reconfigured.
 *
 * Entry prologue: stmdb sp!,{r4,r5,lr} = 0xE92D4030
 *
 * Args at entry (AAPCS, r0..r3 + stack):
 *   r0 = p1 (struct output ptr or alike)
 *   r1 = p2 (other reg value — written to DAT_0068C584)
 *   r2 = p3 (stride shift byte)
 *   r3 = p4 (mode: 1/2/other)
 *   [sp+0] = p5 (NUMERATOR — uVar6 from FUN_006935D4)
 *   [sp+4] = p6 (DENOMINATOR — uVar4)
 *   [sp+8] = p7 (upstream geom struct ptr — auStack_38)
 *
 * Formula reversed (per [[project-yuv-lv-scaler-reversed-2026-05-17]]):
 *   C0F11AC8 = (p5==p6) ? 0x80000000 : ((p6<p5) ? 0 : 1)
 *   C0F11ACC = (p5==p6) ? 0 : (p5<p6 ? (p6|p5<<16) : (p5|p6<<16))
 *
 * Empirical natives (sweep 2026-05-17):
 *   X1 1x3:  AC8=0x80000000, ACC=0           (bypass)
 *   X5:      AC8=0x1,        ACC=0x0020002D  (ratio 32/45)
 *   X10:     AC8=0x1,        ACC=0x0010002D  (ratio 16/45)
 *
 * Target: confirm fn fires on mode transitions; capture native args to
 * derive correct p5/p6 for 1x3 desqueeze. */
#define V248_RING 16  /* mode transitions are rare; small ring sufficient */
typedef struct {
    int32_t  ms;
    uint8_t  dispsize;
    uint8_t  preset;
    uint16_t pad;
    uint32_t p1;   /* r0 */
    uint32_t p2;   /* r1 */
    uint32_t p3;   /* r2 */
    uint32_t p4;   /* r3 */
    uint32_t p5;   /* [sp+0] */
    uint32_t p6;   /* [sp+4] */
    uint32_t p7;   /* [sp+8] */
    uint32_t caller_pc;
} v248_entry_t;
static volatile v248_entry_t v248_ring[V248_RING];
static volatile uint32_t v248_ring_w     = 0;
static volatile uint32_t v248_total      = 0;
static volatile int      v248_install_ret = -1;

static void v248_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    v248_total++;
    uint32_t w = v248_ring_w & (V248_RING - 1);
    v248_ring_w = (v248_ring_w + 1) & (V248_RING - 1);

    v248_ring[w].ms        = (int32_t)get_ms_clock() - wtrace_t0;
    v248_ring[w].dispsize  = (uint8_t)lv_dispsize;
    v248_ring[w].preset    = (uint8_t)(WEAK_READ(crop_preset_index) & 0xff);
    v248_ring[w].p1        = regs[0];
    v248_ring[w].p2        = regs[1];
    v248_ring[w].p3        = regs[2];
    v248_ring[w].p4        = regs[3];
    /* Stack args — sp at hook entry == sp before prologue (regs[13]). */
    uint32_t *sp = (uint32_t*)regs[13];
    v248_ring[w].p5        = sp[0];  /* numerator */
    v248_ring[w].p6        = sp[1];  /* denominator */
    v248_ring[w].p7        = sp[2];  /* upstream geom struct ptr */
    v248_ring[w].caller_pc = (uint32_t)PATCH_HOOK_CALLER();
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

/* 2026-05-24: per-channel EDMAC geometry snapshot (last call per channel) for
 * the anti-tearing stride hunt. SetEDmac info struct (param_3 @ regs[2]) layout
 * per FUN_00a02c84 reverse: [0]=xa(line width B), [2]=off1a(stride A, +0x24),
 * [3]=off1b(stride B, +0x1C), [6]=h. off1a/off1b = the pitch lever for the
 * LV YUV->VRAM output. Goal: identify LV display channel (cand 0x0B/0x12) +
 * its current stride in 1x3 X1 -> derive 3x-stretch stride for v258. */
/* 2026-05-24 v2: my param_3[] offset guess gave zeros for active 1x3-X1 chans
 * (off fields wrong). Capture RAW 11 dwords (gp+0..+0x28) = full classic Canon
 * EDMAC_INFO (off1a@+0,off1b@+4,off2a@+8,off2b@+c,off3@+10,xa@+14,xb@+18,
 * xn@+1c,ya@+20,yb@+24,yn@+28). Lets us read the TRUE layout from the log. */
typedef struct {
    uint32_t d[11];   /* raw struct dwords gp+0..gp+0x28 */
    uint32_t addr;    /* regs[1] buffer base */
    uint32_t flags;   /* regs[3] */
    uint32_t n;       /* calls seen */
    uint8_t  ds;      /* last dispsize */
} v183_chsnap_t;
static volatile v183_chsnap_t v183_chsnap[V183_HIST];

static void setedmac_hook(uint32_t* regs, uint32_t* stack, uint32_t pc)
{
    uint32_t chan = regs[0];
    if (chan < V183_HIST) v183_hist[chan]++;
    v183_total++;

    /* B779 — the mi hold also lives HERE, not only on the 5 Hz tick. The index
     * flaps within a single dump pass, so a 5 Hz corrective simply cannot cover
     * the windows in which the LESRSZ/VRAM consumer samples it. This hook fires
     * ~70x/s (ed18 4818 in 68 s), the same order as the EEKO recompute that moves
     * it, and it is a hook we already own and already gate the same way. Two RAM
     * reads and a rare write. */
    if (WEAK_READ(fullset_arm) >= 4 && WEAK_READ(crop_preset_index) == 1
        && v777_tier_a()) {
        uint32_t m795_m1 = MEM(0x01E8053C + 0x10);
        int m796_lvl = WEAK_READ(fullset_arm);            /* B796 3-cestná: L8 force5, L7 relax, else strict */
        uint32_t m796_tgt = (m796_lvl >= 8) ? 5u : 4u;
        int m796_bad = (m796_lvl >= 8) ? (m795_m1 != 5u)
                     : (m796_lvl >= 7) ? (m795_m1 != 4u && m795_m1 != 5u)
                     : (m795_m1 != 4u);
        if (m796_bad) {
            if (m795_m1 == 1u) mi_saw1++;
            MEM(0x01E8053C + 0x10) = m796_tgt;
            mi_hook_writes++;
        }
        if (MEM(0x01E8053C + 0x14) != 0u) { MEM(0x01E8053C + 0x14) = 0u; mi_hook_writes++; }
        /* B780 — the display geometry gets asserted on this fast path too. The
         * B778 5 Hz-only version kept losing +0x144 to a re-derive between ticks
         * (three different source forms in three runs); at ~70x/s a re-derive is
         * corrected before the next consumer samples it. Only at master level 5. */
        if (WEAK_READ(fullset_arm) >= 5 && v777_set_applied()) {
            v780_assert_disp_geom();
            if (WEAK_READ(fullset_arm) >= 9) v797_comp_assert();   /* B797 */
        }
    }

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
        /* per-channel RAW EDMAC_INFO snapshot (stride hunt) */
        if (chan < V183_HIST) {
            for (int _k = 0; _k < 11; _k++)
                v183_chsnap[chan].d[_k] = MEM(gp + _k * 4);
            v183_chsnap[chan].addr  = regs[1];
            v183_chsnap[chan].flags = regs[3];
            v183_chsnap[chan].ds    = (uint8_t)lv_dispsize;
            v183_chsnap[chan].n++;
        }
        /* === v258 EDMAC line-count stretch (anti-tearing, NON-EEKO) ===
         * For the LV display channel in 1x3 X1, multiply ya(+0x1c)/yb(+0x20)
         * line counts by yfactor so the output DMA transfers all the lines the
         * v257 YUV stretch produces. y fields are 15-bit (&0x7FFF) -> cap. */
        if (WEAK_READ(v258_mode) && lv_dispsize == 1 &&
            (int)chan == WEAK_READ(v258_chan)) {
            uint32_t f  = (uint32_t)WEAK_READ(v258_yfactor); if (f < 1) f = 1;
            uint32_t cya = MEM(gp + 0x1c);
            uint32_t cyb = MEM(gp + 0x20);
            /* re-capture base only when Canon refreshed (incoming != our write) */
            if (cya != v258_wrote_ya[chan]) v258_base_ya[chan] = cya;
            if (cyb != v258_wrote_yb[chan]) v258_base_yb[chan] = cyb;
            uint32_t nya = v258_base_ya[chan] * f;
            uint32_t nyb = v258_base_yb[chan] * f;
            if (nya > 0x7ffe) nya = 0x7ffe;   /* 15-bit ceiling safety */
            if (nyb > 0x7ffe) nyb = 0x7ffe;
            MEM(gp + 0x1c) = nya;  v258_wrote_ya[chan] = nya;
            MEM(gp + 0x20) = nyb;  v258_wrote_yb[chan] = nyb;
            v258_last_ya = v258_base_ya[chan];   /* diag: true base */
            v258_last_yb = v258_base_yb[chan];
            v258_subst_count++;
        }
        /* === B744 — EDMAC#24 (ch 0x18, Hiv V darkframe) size raise. B741 proved
         * C0F26810 is NOT engio-committed (0 sightings on both engio paths) — it is
         * this channel's transfer geometry, programmed via SetEDmac. Raise yb/ya
         * (value-match on the native 1317 = 0x525) so the darkframe correction
         * covers the raised C0F08184 window. Needs E24=1 (photo buffer capacity). */
        if ((int)chan == 0x18) {
            int ha = WEAK_READ(hivw_arm);
            hivw_ed_seen++;
            hivw_ed_nat_yb = MEM(gp + 0x20);
            if (ha >= 2 && WEAK_READ(crop_preset_index) == 1
                && (ha >= 5 || lv_dispsize == 1)) {
                uint32_t t = 0;
                switch (ha) { case 2: case 5: t = 1600; break;
                              case 3: t = 2000; break;
                              case 4: case 6: t = 2339; break; }
                /* B776 — diff proof: the ALIVE state ran CH18 yb=2339 (26810=
                 * 0x0923..; the only V173 delta!), while our 1600 follow made
                 * the frozen 0x0640 form. At master level >=3 target the alive
                 * value and also correct an earlier 1600 write. */
                /* B777 — TIER A gate on the alive-form retarget: rewriting this
                 * channel to the 2339 alive form while the native rec1 record is
                 * loaded was one of the three B776 chimera writes.
                 * B777b — the level threshold drops from >=3 to >=1. The 2026-08-07
                 * level-1 run came out with 26810=0x0640 (1600) because our hivw
                 * follow paired this channel to the window, but the dump-proven
                 * alive state ran window=1600 AND CH18 yb=2339 — they are NOT the
                 * same number: the window is how much develop INGESTS, this channel
                 * is how much of the capture the darkframe correction COVERS. So
                 * level 1 was building a state we already knew to be frozen. E24
                 * (photo buffer capacity) is armed from level 1, so 2339 is safe. */
                int fs3 = (WEAK_READ(fullset_arm) >= 1 && v777_tier_a());
                if (WEAK_READ(fullset_arm) >= 1 && !fs3) v777_blocked++;
                if (fs3) t = 2339;
                if (t) {
                    uint32_t yb = MEM(gp + 0x20), ya = MEM(gp + 0x1c);
                    if (yb == 0x525u || (fs3 && yb == 1600u)) { MEM(gp + 0x20) = t; hivw_ed_subs++; }
                    if (ya == 0x525u || (fs3 && ya == 1600u)) { MEM(gp + 0x1c) = t; }
                }
            }
            /* B820 — bin decimate: shrink EDMAC#24 (chan 0x18) transfer V to V_bin so the
             * develop-ingest DMA matches the binned delivery (consumer #2). Native yb=0x525. */
            uint32_t vb = bin_set_v();
            if (vb && WEAK_READ(crop_preset_index) == 1 && lv_dispsize == 1) {
                uint32_t yb = MEM(gp + 0x20), ya = MEM(gp + 0x1c);
                if (yb == 0x525u) { MEM(gp + 0x20) = vb; bset_ed++; }
                if (ya == 0x525u) { MEM(gp + 0x1c) = vb; }
            }
        }
        /* === B766 — CH19 consumer-half follow (the REAL alive/frozen delta) ===
         * Full-set X1 alive(morning 011) vs frozen(005) diff beyond V173:
         *   C0F26910 (CH19 size): alive 0x0437.. (1079) vs frozen 0x0923.. (2339)
         *   C0F26918 (CH19 off1b): alive 0xc78 vs frozen 0x118
         *   C0F13068 (develop count): alive 0x0437077f vs frozen 0x0923077f
         * => in the lucky alive path Canon re-derived the develop->preview CONSUMER
         * chain for the 1080-high rec4 out; in the true-X1 path the consumer still
         * waits for 2339 rows that never arrive = display stall (develop itself
         * keeps running: ed18/CH0b grow). Substitute the dump-proven alive values,
         * val-matched on the frozen forms, gated on the FULL armed set. Record-safe:
         * CH19-local fields only (B58/59 proven scope; raw record reads 0d3
         * independently via CH04 slurp). 13068 partner lives in crop_rec c13 walk. */
        if ((int)chan == 0x19
            && WEAK_READ(hivw_arm) >= 5 && WEAK_READ(sel_arm) == 1
            && WEAK_READ(rw_arm) >= 1 && WEAK_READ(crop_preset_index) == 1
            && lv_dispsize == 1) {
            /* B771 — writes RE-ENABLED: writer verified (EngDrvOuts block
             * 0xC0F2690C cnt=8, caller lr=0x12588 = Canon SetEDmac RAM routine);
             * this gp-struct edit happens BEFORE that block write = the atomic
             * point for the CH19 pair. 13068 partner = elst_hook (4FA9E8), same
             * reconfigure instant => the trio lands coherently. */
            /* B777 — TIER A: the CH19 consumer must only be told to expect 1079
             * rows once the rec4 record that produces them is really loaded. */
            if (!v777_tier_a()) {
                v777_blocked++;
            } else {
                int hit = 0;
                if (MEM(gp + 0x20) == 0x923u) { MEM(gp + 0x20) = 0x437u; hit = 1; }
                if (MEM(gp + 0x1c) == 0x923u) { MEM(gp + 0x1c) = 0x437u; hit = 1; }
                if (MEM(gp + 0x04) == 0x118u) { MEM(gp + 0x04) = 0xc78u; hit = 1; }
                if (hit) c19f_subs++;
            }
        }
        /* B875 — EDMAC#9 vertical (Bilal height-recover make-room). Recon always-on:
         * capture native ya (gp+0x20 = vertical line-count, subagent-confirmed vs live
         * CH09 ya=0x437). Raise gated ved9_arm + 1x3, edit ya BEFORE the worker MMIO
         * write (proven doctrine, chan 0x18/0x19 same). Idempotent (Canon writes native
         * each SetEDmac). Member of the coherent develop-ingest set — arm alone is a
         * recon; the raise belongs with e24 make-room + C0F08184 + C0F38024. */
        if ((int)chan == 9 && WEAK_READ(crop_preset_index) == 1) {
            ved9_nat = MEM(gp + 0x20);
            ved9_seen++;
            if (WEAK_READ(ved9_arm) >= 1) {
                uint32_t tgt = (uint32_t)WEAK_READ(ved9_ya);
                if (tgt && MEM(gp + 0x20) != tgt) { MEM(gp + 0x20) = tgt; ved9_subs++; }
            }
        }
        /* === BUILD 55 — CH19 (0x19) off1b 2:1 ROW-SKIP experiment (DECISIVE: does CH19 feed preview?) ===
         * CH19 reads the full-FOV ~2339 capture (0d3). Read every OTHER row: off1b += one source
         * pitch (xb+off1b) so each transfer advances 2 rows; yb /= 2. Spans full FOV at half-V-res.
         * Gate: ch==0x19, full-FOV yb in [2048,4096) (NOT the small/neg RAM-clear use of ch 0x19),
         * 1x3 (crop_preset_index==1), X1. Idempotent: off1b<xb = native (not yet skipped). Pure preview-
         * time EDMAC desc edit (same mechanism as v258), gated, reversible (power-cycle). off1b=gp+0x04,
         * xb=gp+0x18, yb=gp+0x20 (confirmed vs V183 CH19 chsnap: xb=0xd20, yb=0x923, off1b=0x118). */
        /* === BUILD 58 — CH19 develop READ decimation, STAGED armed micro-test ===
         * Record-safety PROVEN (wf_f4bed673, 3 traces+adversarial ALL SAFE): CH19 = Canon develop
         * SSRAW read (0d3) -> EekoSsrawToYuv -> YUV -> EekoYuvToVram -> VRAM = preview-only. Raw 5.7K
         * record reads 0d3 INDEPENDENTLY via CH04 slurp (CONFIG_EDMAC_RAW_SLURP); geom from sensor
         * C0F06800/6804. A read channel reading fewer rows cannot corrupt the buffer the record taps.
         * SCOPE (load-bearing safety): ONLY ch0x19-local regs (off1b +0x04 / yb +0x20). Robust gate
         * targets Canon develop, NOT ML edmac_copy_rectangle (uncompressed-record copy reuses ch0x19):
         *   chan==0x19 & lv_dispsize==1 & crop_preset_index==1 & src in [0d300000,0d400000) (=0d34f62a)
         *   & caller in Canon ROM (>=0xFF000000, ML loads in RAM) & yb in [0x800,0x1000) (full-FOV ~2339).
         * TEST in LOSSLESS (no ch0x19 collision). Staged ch19_arm: 1=passthrough(native writeback=
         * confirm interception harmless+record intact), 2=mild(yb-=ch19_yb_sub=crop-boundary/crash probe),
         * 3=full 2:1(off1b+=pitch,yb/=2=BUILD55 repro). Idempotent (Canon writes native each SetEDmac;
         * off1b<xb guard). Reversible (volatile, power-cycle). [[project_record_safe_develop_downscale_2026_06_09]] */
        /* BUILD 59 — caller>=0xFF000000 gate REMOVED (it blocked ALL CH19 in BUILD58 → applied=0,
         * never tested, never crashed). Scope now = develop CH19 signature: src in 0d3 capture region
         * + full-FOV yb (~2339). Values captured PRE-scope (last + max-yb event) to stay diagnosable.
         * ⚠️ caller no longer distinguishes ML edmac_copy_rectangle (uncompressed-record CH19 reuse) →
         * TEST IN LOSSLESS ONLY for arm>=2 (lossless never touches ch0x19). */
        /* BUILD 61 — CH19 decimation driven by dev_dec_arm (COHERENT w/ C0F13068) OR ch19_arm (manual).
         * dev_dec_arm==1 = log-only => CH19 NOT touched (engio_hook just logs C0F13068). */
        int _ddarm = WEAK_READ(dev_dec_arm);
        int _ch19arm, _ch19sub;
        if (_ddarm >= 2) { _ch19arm = _ddarm; _ch19sub = WEAK_READ(dev_dec_sub); }  /* coherent path */
        else { _ch19arm = WEAK_READ(ch19_arm); _ch19sub = WEAK_READ(ch19_yb_sub); } /* manual CH19-only */
        if (_ch19arm >= 1 && chan == 0x19 && lv_dispsize == 1 &&
            WEAK_READ(crop_preset_index) == 1) {
            uint32_t c_off1b = MEM(gp + 0x04);
            uint32_t c_xb    = MEM(gp + 0x18);
            uint32_t c_yb    = MEM(gp + 0x20);
            uint32_t c_src   = regs[1];
            uint32_t c_cpc   = (uint32_t)PATCH_HOOK_CALLER();
            ch19_seen++;
            /* PRE-scope capture (diagnostic — always, even if scope fails) */
            ch19_src = c_src; ch19_caller_pc = c_cpc;
            ch19_base_yb = c_yb; ch19_base_off1b = c_off1b;
            if (c_yb > ch19_max_yb) { ch19_max_yb = c_yb; ch19_max_src = c_src; ch19_max_cpc = c_cpc; }
            /* develop CH19 scope: reads capture 0d3 + full-FOV (~2339) */
            if (c_src >= 0x0d300000 && c_src < 0x0d400000 && c_yb >= 0x800 && c_yb < 0x1000) {
                ch19_gate_ok++;
                if (_ddarm >= 2) {
                    /* === BUILD 62 — COHERENT MIRROR-GUARD (crash-safe by construction) ===
                     * BUILD61 RCA (wf_48c34882, HIGH): C0F13068 (engine count) is written ONLY at develop
                     * reconfigure (FUN_00492274->FUN_00512b20->FUN_004205c0->FUN_00290c80), CH19 is re-issued
                     * per-frame. Toggling arm mid-stable patched CH19 but NOT C0F13068 => CH19<count => engine
                     * waits for missing rows => err70 (=BUILD59). FIX: CH19 yb MIRRORS the engio-hook's patched
                     * C0F13068 high16 (c13068_new). Patch CH19 ONLY when C0F13068 is actually decimated
                     * (in [0x200,0x900)). => CH19 can NEVER be < count (dangerous/hang direction); worst case
                     * CH19=native>count (engine completes early = safe). Mid-stable (C0F13068 native) => CH19 native
                     * => NO desync, NO crash. After zoom-bounce reconfigure: engio patches C0F13068 -> per-frame
                     * CH19 mirrors it -> coherent. Protocol: arm in X5, zoom-bounce X5->X1. */
                    /* B745: the count is now patched on the LIST path (crop_rec) — the
                     * single-reg DEVCNT hook never sees C0F13068 (0 of 2.1M writes). Use
                     * whichever source actually fired. */
                    uint32_t c13src = WEAK_READ(hivw_c13_new);
                    if (!c13src) c13src = c13068_new;
                    uint32_t thi = (c13src >> 16) & 0xFFFF;       /* last patched C0F13068 count */
                    ch19_c13seen = c13src;
                    if (thi >= 0x200 && thi < 0x900) {           /* C0F13068 IS decimated -> mirror it */
                        MEM(gp + 0x20) = thi;                     /* CH19 yb := C0F13068 count (coherent) */
                        if (_ddarm >= 3 && c_off1b < c_xb) {      /* arm3: 2:1 row-skip = read full FOV decimated */
                            uint32_t pitch = c_xb + c_off1b;
                            MEM(gp + 0x04) = c_off1b + pitch;
                            ch19_new_off1b = c_off1b + pitch;
                        } else {                                  /* arm2: top-window (no skip) */
                            ch19_new_off1b = c_off1b;
                        }
                        ch19_new_yb = thi;
                        ch19_applied++;
                        /* === B747 — ATOMIC READWIN (RCA of the B744-746 chain): the b4
                         * payload pass runs only at reconfigure and BEFORE the engio count
                         * commit, so the guarded readwin never fired => count=1169 +
                         * readwin=native 1280 => develop queue died after ~7 jobs ("nic se
                         * nestalo" = frozen preview), next zoom asserted hJpegMemSuite.
                         * Fix: the SAME per-job pass that mirrors CH19 also fixes the live
                         * g_config dest +0x44 hi16 (develop read-win V, native 0x0500=1280)
                         * to the decimated count — EEKO recompute picks it up immediately,
                         * so count/CH19/readwin change within one job. Value-matched. */
                        {
                            uint32_t g44 = MEM(0x01E81A80 + 0x44);
                            if ((g44 >> 16) == 0x0500u) {
                                MEM(0x01E81A80 + 0x44) = (thi << 16) | (g44 & 0xFFFFu);
                                dd_g44_applied++;
                            }
                            dd_g44_live = MEM(0x01E81A80 + 0x44);
                            /* B749 — complete the V-set: OUT counts must equal what
                             * develop actually produces.
                             * B750 CORRECTION (test: set held, LIVE164=0x491, CH19 ran
                             * past 7 jobs, "a second alive" — then display froze):
                             *  - +0x114 native hi16 is 0x0050, NOT 0x0500 => B749 never
                             *    touched it; semantics unknown => stays OUT of the set.
                             *  - +0x188 is NOT a V-count (B103 warning proven: X5 has
                             *    1146 there, not its out 768) — patching it to 1169
                             *    broke the compositor window => the ~1s freeze. REMOVED
                             *    until fn_01e14e92 semantics are derived in Ghidra.
                             * Applied set = derived-semantics fields only:
                             * +0x44 (readwin, B84), +0x144/+0x164 (V out, X5=768 ✓). */
                            uint32_t gv;
                            gv = MEM(0x01E81A80 + 0x144);
                            if ((gv & 0xFFFFu) == 0x04FAu) {
                                MEM(0x01E81A80 + 0x144) = (gv & 0xFFFF0000u) | thi;
                                dd_gset_applied++;
                            }
                            gv = MEM(0x01E81A80 + 0x164);
                            if ((gv & 0xFFFFu) == 0x04FAu) {
                                MEM(0x01E81A80 + 0x164) = (gv & 0xFFFF0000u) | thi;
                                dd_gset_applied++;
                            }
                            dd_g164_live = MEM(0x01E81A80 + 0x164);
                            dd_g114_live = MEM(0x01E81A80 + 0x114);
                        }
                    } else {                                      /* C0F13068 still native -> DO NOT patch (safe) */
                        ch19_new_yb = c_yb; ch19_new_off1b = c_off1b;
                    }
                } else if (_ch19arm == 1) {                       /* manual passthrough: native writeback (safe) */
                    MEM(gp + 0x04) = c_off1b;
                    MEM(gp + 0x20) = c_yb;
                    ch19_new_off1b = c_off1b; ch19_new_yb = c_yb;
                    ch19_applied++;
                } else if (_ch19arm == 2) {                       /* manual mild: yb -= sub */
                    uint32_t sub = (uint32_t)_ch19sub;
                    if (sub >= c_yb) sub = 0;
                    uint32_t nyb = c_yb - sub;
                    MEM(gp + 0x20) = nyb;
                    ch19_new_off1b = c_off1b; ch19_new_yb = nyb;
                    ch19_applied++;
                } else if (_ch19arm >= 3) {                       /* manual full 2:1 row-skip */
                    if (c_off1b < c_xb) {
                        uint32_t pitch = c_xb + c_off1b;
                        MEM(gp + 0x04) = c_off1b + pitch;
                        MEM(gp + 0x20) = c_yb >> 1;
                        ch19_new_off1b = c_off1b + pitch; ch19_new_yb = c_yb >> 1;
                        ch19_applied++;
                    }
                }
            }
        }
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
        /* v250 (2026-05-21) — also feed snapshot map. EngDrvOuts batch
         * writes vals[0..num-1] to (base, base+4, ..., base+(num-1)*4).
         * Per existing v185 logger pattern. Cap num to defensive 64. */
        uint32_t cap = (num > 64) ? 64 : num;
        uint32_t pc = (uint32_t)PATCH_HOOK_CALLER();
        int ds = (int)lv_dispsize;
        for (uint32_t i = 0; i < cap; i++) {
            v250_record_icu(base + i * 4u, vals[i], pc, ds);
        }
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

        /* BUILD 37 — gated develop-PLANE enlarge, coupled to b4_arm MASTER switch.
         * Applied in TASK context (patch_memory needs it). Takes effect on the NEXT
         * allocation → user must zoom-bounce after arming to force reconfigure (Bilal
         * native reconfigure). Global ROM patch but harmless to other modes (bigger
         * buffer, native content). unpatch on disarm. The V-raise itself is gated to
         * 1x3 X1 in the b4 hook; this plane patch is the matching BUFFER half. */
        {
            /* BUILD 38 — plane patch DISABLED: root-cause = delivery-timeout, NOT
             * overrun (abort trace FUN_00511248). Plane was the WRONG lever; the
             * producer read-height (FUN_00491720 param_1[8], b6 hook) is the real
             * missing half. want=0 forces unpatch if previously applied. */
            int want = 0;
            if (want && !plane_patched) {
                int r1 = patch_memory(0xFF166108, 0xE3A0070A, 0xE3A0070C, "cam_dump B37: dev plane class8 1280->1536");
                int r2 = patch_memory(0xFF166114, 0xE28C270A, 0xE28C270C, "cam_dump B37: dev plane class9 reloc");
                int r3 = patch_memory(0xFF166124, 0xE28C2832, 0xE28C283A, "cam_dump B37: dev plane class10 reloc");
                plane_patch_ret = (r1 & 0xFF) | ((r2 & 0xFF) << 8) | ((r3 & 0xFF) << 16);
                plane_patched = 1;
            } else if (!want && plane_patched) {
                unpatch_memory(0xFF166108);
                unpatch_memory(0xFF166114);
                unpatch_memory(0xFF166124);
                plane_patch_ret = -2;
                plane_patched = 0;
            }
        }

        /* BUILD 49 — install/uninstall the FUN_008e37b8 Thumb ROM hook (gated e37_install).
         * 3-word RMW ROM patch plants `ldr.w pc,[pc,#4]` @0xFF8E37CA -> e37_tramp. Each
         * patch_memory validates the old word (=Ghidra ROM bytes) -> built-in sanity: a
         * mismatch errors out and does NOT plant. Arm e37_install during STABLE X1 (no
         * zoom) so no reconfigure runs FUN_008e37b8 mid-3-write; then zoom-bounce to fire
         * the armed hook (Bilal native reconfigure). cfunc_lit set + sync before plant. */
        {
            int want = (&e37_install) ? (WEAK_READ(e37_install) == 1) : 0;
            if (want && !e37_patched) {
                *(volatile uint32_t*)&e37_tramp[0x28] = (uint32_t)&e37_patch_gconfig; /* Thumb bit via fn-ptr cast */
                e37_tramp_addr = (uint32_t)&e37_tramp[0];
                sync_caches();
                /* BUILD 50 FIX: patch_instruction (is_instruction=1 -> I-CACHE), NOT patch_memory
                 * (=D-cache only -> CPU fetched original -> id=49 fires=0). patch_hook_function
                 * uses patch_instruction; that's why b4 fired but our patch_memory didn't. All 3
                 * words share cache line 0xFF8E37C0 (set 0x3E, free). */
                int r1 = patch_instruction(0xFF8E37C8, 0x4FFFEDD2, 0xF8DFEDD2,        "cam_dump E37: jmp word0 (ldr.w pc lo)");
                int r2 = patch_instruction(0xFF8E37CC, 0x4CFD2500, 0x4CFDF004,        "cam_dump E37: jmp word1 (ldr.w pc hi)");
                int r3 = patch_instruction(0xFF8E37D0, 0xE9C72011, (e37_tramp_addr | 1), "cam_dump E37: jmp target .word");
                e37_ret = (r1 & 0xFF) | ((r2 & 0xFF) << 8) | ((r3 & 0xFF) << 16);
                sync_caches();
                e37_patched = 1;
            } else if (!want && e37_patched) {
                unpatch_memory(0xFF8E37C8);
                unpatch_memory(0xFF8E37CC);
                unpatch_memory(0xFF8E37D0);
                sync_caches();
                e37_ret = -2;
                e37_patched = 0;
            }
        }

        if (is_movie_mode() && lv && cur_preset == 1)
        {
            pt_write_allowed = 1;

            /* v230 EEKO RAM write probe + active H override.
             * Per project_eeko_size_source_verified: MEM(0x01E81C88) = H_raw.
             * Mode 1 (probe): write-and-restore once per toggle (idempotent
             *   write of same value back). Detects ICU writability vs trap.
             * Mode 2 (override): write target H = native_H * h_pct / 100.
             *   Captures native_H on first poll per mode change. */
            uint8_t  mode    = WEAK_READ(v230_mode);
            uint32_t h_pct   = WEAK_READ(v230_h_pct);
            /* v232: if Bilal slider is non-default, prefer it (shared coherent control) */
            uint32_t bilal_pct = WEAK_READ(bilal_h_stretch);
            if (bilal_pct >= 50 && bilal_pct <= 250 && bilal_pct != 100)
                h_pct = bilal_pct;
            if (mode == 1)
            {
                /* Single-shot probe. After one cycle, force mode=0 to disarm.
                 * Even if camera traps, we have logs showing pre-state. */
                if (v230_probe_runs == 0)
                {
                    uint32_t pre = MEM(0x01E81C88);
                    v230_probe_pre_val = pre;
                    /* Write same value back — idempotent. If the address is
                     * read-only or non-mapped, this will trap or be ignored. */
                    MEM(0x01E81C88) = pre;
                    /* Re-read immediately to verify the write succeeded
                     * (or was masked / mirrored to backing store). */
                    uint32_t post = MEM(0x01E81C88);
                    v230_probe_post_val = post;
                    /* Wait one cam_dump tick (~10 ms) and re-read to see if
                     * EEKO overwrote our write during the gap. */
                    msleep(10);
                    v230_probe_post_us  = MEM(0x01E81C88);
                    v230_probe_runs++;
                    /* Auto-disarm — disable mode after one probe cycle. */
                    /* (Cannot directly write to a CONFIG_INT from another
                     *  module; v230_mode is global and set by user via menu.
                     *  We just stop doing work — guard with v230_probe_runs.) */
                }
            }
            else if (mode == 2)
            {
                /* Active override v231 fix: H↔V coherence gate + EEKO-follow.
                 *
                 * v230 bug: cached native + unconditional write suppressed
                 * EEKO mode-change writes (H_chg=1 vs V_chg=13 in pt0002_016).
                 * EEKO updates H→0x480 (m=5), we instantly overwrite back to
                 * 0x770 (cached m=1). V meanwhile flips to 0x300 → composed
                 * C0F11394 = (V_m5)|(H_m1) mismatch → DMA freeze.
                 *
                 * Fix: every poll, re-read BOTH H and V from RAM. Only
                 * override if (H,V) is a known coherent pair AND target
                 * differs from current. At h_pct=100, target==current
                 * always = zero writes = pure no-op = passive.
                 *
                 * Known coherent pairs (from v229+v230 probe ground truth):
                 *   m=1   : H_raw=0x770, V_raw=0x4FA
                 *   m=5/10: H_raw=0x480, V_raw=0x300
                 */
                uint32_t cur_h = MEM(0x01E81C88);
                uint32_t cur_v = MEM(0x01E81C94);
                uint32_t cur_h_lo = cur_h & 0xFFFF;
                uint32_t cur_v_lo = cur_v & 0xFFFF;

                /* Coherence gate: m=5 ONLY. lv_dispsize check + RAM source match.
                 * v214 baseline: m=5 AND m=10 share Preview source 0x480/0x300, so
                 * RAM-only gate would propose writes in m=10 too. Add explicit
                 * lv_dispsize==5 to truly restrict to zoom 5×. */
                int coherent = (lv_dispsize == 5)
                            && (cur_h_lo == 0x480 && cur_v_lo == 0x300);

                /* preview_h_x5 (if set) overrides h_pct path: direct target. */
                uint32_t ph_direct = (uint32_t)WEAK_READ(preview_h_x5);

                if (coherent && (h_pct >= 50 && h_pct <= 250 ||
                                 (ph_direct >= 0x300 && ph_direct <= 0x600)))
                {
                    uint32_t tgt_h_lo;
                    if (ph_direct >= 0x300 && ph_direct <= 0x600 && ph_direct != 0x480)
                        tgt_h_lo = ph_direct;            /* direct user H value */
                    else
                        tgt_h_lo = cur_h_lo * h_pct / 100;
                    if (tgt_h_lo > 0xFFFF) tgt_h_lo = 0xFFFF;
                    uint32_t composed = (cur_h & 0xFFFF0000) | tgt_h_lo;
                    v230_ov_h_native = cur_h;       /* live EEKO value */
                    v230_ov_h_target = composed;
                    v230_ov_mode_seen = (uint32_t)lv_dispsize;
                    /* Write ONLY if our target differs from RAM. This is the
                     * key fix: at h_pct=100, target==current → skip write →
                     * EEKO mode writes are NOT suppressed → V/H stay coherent. */
                    if (composed != cur_h)
                    {
                        MEM(0x01E81C88) = composed;
                        v230_ov_writes++;
                        uint32_t back = MEM(0x01E81C88);
                        v230_ov_last_seen = back;
                        if (back != composed) v230_ov_drift++;

                        /* v234 fan-out — patch 1A00C H source so EEKO 1A00C
                         * write stays coherent with 11394.
                         * mode 1: RAM patch only (MEM(0x01E81BDC) — relies on
                         *         EEKO re-running fn_15178, which doesn't
                         *         happen per-vsync; only on mode change).
                         * mode 2: RAM patch + direct MMIO write c0f1a00c
                         *         (bypasses EEKO trigger requirement).
                         * Verified: log pt0001_010_R shows mode=1 patches RAM
                         * but c0f1a00c MMIO stays at 02ff047f (native) →
                         * 11394↔1A00C divergence → freeze. */
                        int v234m = WEAK_READ(v234_mode);
                        if (v234m >= 1)
                        {
                            uint32_t cur_1a_h = MEM(0x01E81BDC);
                            v234_h_native = cur_1a_h;
                            v234_h_target = tgt_h_lo;
                            if (cur_1a_h != tgt_h_lo)
                            {
                                MEM(0x01E81BDC) = tgt_h_lo;
                                v234_writes++;
                                uint32_t back_h = MEM(0x01E81BDC);
                                v234_h_last_seen = back_h;
                                if (back_h != tgt_h_lo) v234_drift++;
                            }
                            else
                            {
                                v234_h_last_seen = cur_1a_h;
                            }
                        }
                        if (v234m >= 2)
                        {
                            /* Direct c0f1a00c MMIO write — formula
                             * ((V-1)<<16)|(H-1). V_lo from 11394 source
                             * (cur_v_lo, native 0x300 in m=5). H = tgt_h_lo. */
                            uint32_t cur_mmio = MEM(0xc0f1a00c);
                            uint32_t mmio_composed = ((cur_v_lo - 1) << 16) | (tgt_h_lo - 1);
                            v234_mmio_native = cur_mmio;
                            v234_mmio_target = mmio_composed;
                            if (cur_mmio != mmio_composed)
                            {
                                MEM(0xc0f1a00c) = mmio_composed;
                                v234_mmio_writes++;
                                uint32_t back_mmio = MEM(0xc0f1a00c);
                                v234_mmio_last = back_mmio;
                                if (back_mmio != mmio_composed) v234_mmio_drift++;
                            }
                            else
                            {
                                v234_mmio_last = cur_mmio;
                            }
                        }
                    }
                    else
                    {
                        v230_ov_last_seen = cur_h;
                    }
                }
                /* Non-coherent (mode-change transition) or out-of-range h_pct:
                 * do NOTHING. Let EEKO settle. Avoids the m=1/m=5 mismatch race. */
            }
            else
            {
                v230_ov_mode_seen = 0;
            }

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
                /* B932 — 'H' auto-dump zrušen (legacy h1st override, dnes nečteme). */
                if (h1st_pending_dump > 0 && --h1st_pending_dump == 0) { /* no dump */ }
            } else if (h1st_override_active) {
                h1st_override_active = 0;
                h1st_push_ctr        = 0;
            }

            /* Periodic dump every ~12s while in 1x3 mode (BUILD 14: was 60s; the
             * dump task SURVIVES the LCD freeze — logs ran to +143s — so a faster
             * cadence captures armed-fire counters BEFORE the user power-cycles,
             * which resets all statics. Lets us see which component actually fired). */
            /* B932 — periodický dump jen když je něco ARMOVANÉ a s delší periodou;
             * nearmované běhy si dumpuje user ručně (RATE). */
            if (++periodic_ctr >= 6000 && WEAK_READ(anamorf_active) >= 1) {   /* ~60 s */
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
                /* B932 — 'C' auto-dumpy ZRUŠENY (user 2026-08-20: „na začátku se dělají nějaké
                 * automatické dumpy, používáme je? pokud ne, tak pryč, zpomalují workflow").
                 * Byly z dávné investigace Canon portrait bufferu, dnes je nečteme. */
                if (0 && pt_p4_prev && actual_p4 != pt_p4_prev && p4_cooldown == 0) {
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
        /* v225 + v228 auto-stop: polling fires both flush_requests at the
         * same tick (they're co-armed via double-RATE). A single 'X' dump
         * already emits V_OV_228 + V228_E lines (full v228 telemetry in
         * the same WL stream), so pushing a second 'Y' trigger would
         * redundantly re-write the same ~500 KB log file — wasted SD I/O
         * and prolonged LED activity. Clear v228_flush_request silently. */
        if (WEAK_READ(v225_flush_request) || WEAK_READ(v228_flush_request)) {
            int v225_was = WEAK_READ(v225_flush_request);
            int v228_was = WEAK_READ(v228_flush_request);
            v225_flush_request = 0;
            v228_flush_request = 0;
            NotifyBox(3000, "trace DONE\nv225 evts=%d ovf=%d\nv228 evts=%d ovf=%d",
                      (int)WEAK_READ(v225_evt_count),
                      (int)WEAK_READ(v225_overflow),
                      (int)WEAK_READ(v228_evt_count),
                      (int)WEAK_READ(v228_overflow));
            pt_tq_push('X', WEAK_READ(v225_evt_count));
            (void)v225_was; (void)v228_was;
        }
        msleep(10);
    }
    #undef N_SWEEP_VALS
}

/* ---- VSYNC capture — runs in LiveViewTask context via CBR_VSYNC ---- */

static unsigned int cam_dump_vsync_cbr(unsigned int unused)
{
    /* BUILD 19 — DISPLAY-window HOLD (per-VSYNC, beats the g_config clobber).
     * BUILD 18 proved the LIVE g_config +0x164/+0x188 display write (done once in
     * vssdev at develop setup) reverts to native 1274 by dump time → FUN_008e37b8
     * recomputes the display from a per-frame-refreshed g_config → the window tears
     * (race 1450<->1274). Re-assert it EVERY VSYNC so FUN_008e37b8 reads the raised
     * value each frame. Gate b4_disp + b4_arm + 1x3 + X1. Producer (vssdev p[0xc])
     * already holds at setup; this holds the display to match. te2 untouched. */
    if (WEAK_READ(b4_disp) == 1 && WEAK_READ(b4_arm) == 1 && lv &&
        lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
        uint32_t t = (uint32_t)WEAK_READ(b4_target);
        if (t > 1280 && t <= 1664) {
            uint32_t lo = t & 0xFFFF;
            /* BUILD 21 REVERT — +0x44 (compositor seed) async hold = FREEZE (compositor
             * window 1450 vs EEKO SIZE C0F11394 1274 MISMATCH). The real SIZE lever is
             * g_config +0x164 read by FUN_008e37b8 BEFORE its 0x1f0 memcpy (V_out =
             * gconfig[+0x164] in X1) — but that's a THUMB fn, patch_hook_function is
             * ARM-only → needs a hand-assembled Thumb/EEKO-RAM trampoline (next build).
             * Keep +0x164/+0x188 (inert in X1 bypass but harmless) so this build = stable
             * BUILD 19 (producer + buffer hold, no freeze). */
            MEM(0x01E81BE4) = (MEM(0x01E81BE4) & 0xFFFF0000) | lo;  /* g_config +0x164 */
            MEM(0x01E81C08) = (MEM(0x01E81C08) & 0xFFFF0000) | lo;  /* g_config +0x188 */
            vsync_disp_holds++;
        }
    }

    /* BUILD 67 — LESRSZ LV-unit DIRECT POKE (one-shot per arm change) + per-vsync clobber detect.
     * See lesz_pk_* decl block for the full RCA/derivation. arm: 2=mild 0.9 (261/290), 3=2:1
     * (261/513), 4=mild WITHOUT AD0 step (diagnostic if step formula wrong), 0|5=restore natives.
     * Write order: ratio, step, dir LAST (engage after config set). AD0 step self-adapts: keep
     * native p3 (high16), low10 = ((0x2800<<p3)/num+5)/10 per builder FUN_0068b1f8 decompile. */
    {
        int parm = WEAK_READ(lesrsz_arm);
        /* settle guard: only count stable 1x3 X1 vsyncs; any other state resets the streak.
         * Prevents the id=67 freeze (apply landing on the first vsync of X1 entry = mid-reconfigure). */
        if (lv && lv_dispsize == 1 && WEAK_READ(crop_preset_index) == 1) {
            if (lesz_pk_x1streak < 0xFFFFFFF0) lesz_pk_x1streak++;
        } else {
            lesz_pk_x1streak = 0;
        }
        /* shadow base (v174 method — MMIO C0F11xxx reads return 0 from this context, id=67 proven) */
        uint32_t sh_base = 0;
        {
            uint32_t bp = MEM(0x01E02AD0);
            if (bp >= 0x01000000 && bp < 0xC0000000) {
                uint32_t b = MEM(bp);
                if (b >= 0x01000000 && b < 0xC0000000) sh_base = b;
            }
        }
        if (parm != lesz_pk_arm_applied && lesz_pk_x1streak >= LESZ_SETTLE && sh_base) {
            if (parm >= 2 && parm <= 4) {
                if (!lesz_pk_saved) {
                    lesz_pk_nat_ac8 = MEM(sh_base + 0x11AC8);
                    lesz_pk_nat_acc = MEM(sh_base + 0x11ACC);
                    lesz_pk_nat_ad0 = MEM(sh_base + 0x11AD0);
                    lesz_pk_saved = 1;
                }
                uint32_t den   = (parm == 3) ? 513u : 290u;
                uint32_t ratio = den | (261u << 16);          /* shrink: denom | num<<16 */
                uint32_t p3    = (lesz_pk_nat_ad0 >> 16) & 0xFFFF;
                uint32_t step  = (((0x2800u << p3) / 261u) + 5u) / 10u;
                uint32_t ad0   = (step & 0x3FF) | (p3 << 16);
                EngDrvOut(0xC0F11ACC, ratio);
                if (parm != 4) { EngDrvOut(0xC0F11AD0, ad0); lesz_pk_wrote_ad0 = ad0; }
                EngDrvOut(0xC0F11AC8, 0);                     /* dir=SHRINK, engage last */
                lesz_pk_wrote_acc = ratio;
                lesz_pk_applied++;
            } else if ((parm == 0 || parm == 5) && lesz_pk_saved && lesz_pk_arm_applied >= 2) {
                EngDrvOut(0xC0F11AC8, lesz_pk_nat_ac8);       /* bypass back FIRST (disengage) */
                EngDrvOut(0xC0F11AD0, lesz_pk_nat_ad0);
                EngDrvOut(0xC0F11ACC, lesz_pk_nat_acc);
                lesz_pk_restored++;
            }
            lesz_pk_arm_applied = parm;
        }
        /* clobber detect while engaged (SHADOW read): AC8 should stay 0 (ours). != 0 => Canon/EEKO
         * rewrote (id=67: every mode entry rewrites the cluster; LV reinit restores bypass).
         * Count + capture only, do NOT reassert (async-reassert = deadlock class). */
        if (lesz_pk_arm_applied >= 2 && lesz_pk_arm_applied <= 4 && lesz_pk_applied && sh_base) {
            uint32_t cur = MEM(sh_base + 0x11AC8);
            if (cur != 0) {
                lesz_pk_clob++;
                lesz_pk_clob_val = cur;
                lesz_pk_clob_acc = MEM(sh_base + 0x11ACC);
            }
        }
    }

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
                /* BUILD 57 — develop EDMAC CH18/CH19 clobber detector (size yb<<16|xb, off1b) */
                v = MEM(base + 0x26810); v174_val_ch18sz  = v; if (v != v174_last_ch18sz)  { v174_last_ch18sz  = v; v174_chg_ch18sz++;  }
                v = MEM(base + 0x26910); v174_val_ch19sz  = v; if (v != v174_last_ch19sz)  { v174_last_ch19sz  = v; v174_chg_ch19sz++;  }
                v = MEM(base + 0x2681c); v174_val_ch18o1b = v; if (v != v174_last_ch18o1b) { v174_last_ch18o1b = v; v174_chg_ch18o1b++; }
                v = MEM(base + 0x2691c); v174_val_ch19o1b = v; if (v != v174_last_ch19o1b) { v174_last_ch19o1b = v; v174_chg_ch19o1b++; }
            }
        }
    }

    /* v229 — passive sampler of MEM(0x01E81C88) = C0F11394 H source. */
    {
        v229_sample_count++;
        uint32_t cur = MEM(0x01E81C88);
        if (cur != v229_last_val)
        {
            v229_last_val = cur;
            v229_chg_count++;
            uint32_t idx = v229_ring_idx;
            v229_ring_seq [idx] = v174_vsync_count;
            v229_ring_mode[idx] = (uint32_t)lv_dispsize;
            v229_ring_val [idx] = cur;
            uint32_t next = idx + 1;
            if (next >= V229_RING_SIZE) { next = 0; v229_ring_wrap = 1; }
            v229_ring_idx = next;
        }
    }

    /* v230 — passive sampler of MEM(0x01E81C94) = C0F11394 V source. */
    {
        uint32_t cur = MEM(0x01E81C94);
        if (cur != v230_v_last_val)
        {
            v230_v_last_val = cur;
            v230_v_chg_count++;
            uint32_t idx = v230_v_ring_idx;
            v230_v_ring_seq [idx] = v174_vsync_count;
            v230_v_ring_mode[idx] = (uint32_t)lv_dispsize;
            v230_v_ring_val [idx] = cur;
            uint32_t next = idx + 1;
            if (next >= V229_RING_SIZE) { next = 0; v230_v_ring_wrap = 1; }
            v230_v_ring_idx = next;
        }
    }

    /* v234 — passive samplers for c0f1a00c RAM sources.
     * Track changes of MEM(0x01E81BDC)=H_1a00c, MEM(0x01E81BE4)=V_1a00c,
     * MEM(0x01E81A80)=struct base, MEM(0x01E81A84)=branch condition.
     * Also keep per-mode snapshots when mode changes. */
    {
        uint32_t cur_h   = MEM(0x01E81BDC);
        uint32_t cur_v   = MEM(0x01E81BE4);
        uint32_t cur_a80 = MEM(0x01E81A80);
        uint32_t cur_a84 = MEM(0x01E81A84);
        if (cur_h   != v234_h_last_val)   { v234_h_last_val   = cur_h;   v234_h_chg_count++;   }
        if (cur_v   != v234_v_last_val)   { v234_v_last_val   = cur_v;   v234_v_chg_count++;   }
        if (cur_a80 != v234_a80_last_val) { v234_a80_last_val = cur_a80; v234_a80_chg_count++; }
        if (cur_a84 != v234_a84_last_val) { v234_a84_last_val = cur_a84; v234_a84_chg_count++; }
        switch (lv_dispsize) {
            case  1: v234_m1_h  = cur_h; v234_m1_v  = cur_v; break;
            case  5: v234_m5_h  = cur_h; v234_m5_v  = cur_v; break;
            case 10: v234_m10_h = cur_h; v234_m10_v = cur_v; break;
            default: break;
        }
    }

    /* BILAL-TIMING recon — ALWAYS-ON (auto-arm per feedback_auto_arm_default),
     * gated only by valid dispsize. Captures scan-period/V-blank per X1/X5/X10. */
    {
        int tslot = -1;
        switch (lv_dispsize) {
            case  1: tslot = 0; break;
            case  5: tslot = 1; break;
            case 10: tslot = 2; break;
            default: tslot = -1; break;
        }
        if (tslot >= 0) {
            for (int i = 0; i < (int)TMG_N; i++) v_tmg[tslot][i] = shamem_read(tmg_addrs[i]);
            v_tmg_seen[tslot]++;
        }
    }

    /* YTV state sampler (BUILD 12) — capture EekoYuvToVram completion target/count
     * when populated (state @*(0xFF693948) is zeroed between conversions). */
    {
        uint32_t ytvp = MEM(0xFF693948);
        ytv_last_ptr = ytvp;
        if (ytvp && !(ytvp & 3)) {
            volatile uint32_t* st = (volatile uint32_t*)ytvp;
            uint32_t t54 = st[0x54/4], c74 = st[0x74/4];
            if (t54 || c74) {            /* non-zero = active conversion */
                ytv_tgt54 = t54;  ytv_cnt74 = c74;
                ytv_accum = st[0x7c/4];  ytv_tbl = st[0x70/4];  ytv_ed48 = st[0x48/4];
                ytv_seen++;
            }
        }
    }

    /* v235 — per-LV-mode geometry + MMIO snapshot. Gated by v235_enable. */
    if (WEAK_READ(v235_enable))
    {
        /* auto-disarm 15s arm window + push 'X' for auto-dump */
        if (v235_armed) {
            int now_ms = (int)get_ms_clock();
            if ((now_ms - v235_arm_t0) > V235_ARM_MS) {
                v235_armed = 0;
                pt_tq_push('X', 0);
            }
        }
        int slot = -1;
        switch (lv_dispsize) {
            case  1: slot = 0; break;
            case  5: slot = 1; break;
            case 10: slot = 2; break;
            default: slot = -1; break;
        }
        if (slot >= 0)
        {
            int do_capture = (v235_seen[slot] == 0) || (v235_last_mode != slot);
            v235_seen[slot]++;
            if (do_capture)
            {
                /* Probe-read first word; if address is unmapped this will trap.
                 * If it lands here, full read is safe.
                 * Address provenance: ROM literal at 0x00344e08 read as
                 * 0x00056910 — Ghidra inferred as RAM target of memcpy in
                 * FUN_00344bd0 (per project_42xxx_lv_path_caller_chain). */
                volatile uint32_t probe = MEM(0x00056910);
                (void)probe;
                for (int i = 0; i < V235_GEO_W;  i++) v235_geo [slot][i] = MEM(0x00056910 + i*4);
                for (int i = 0; i < V235_SEC_W;  i++) v235_sec [slot][i] = MEM(0x000567C8 + i*4);
                for (int i = 0; i < V235_42_N;   i++) v235_42  [slot][i] = shamem_read(v235_42_addrs[i]);
                for (int i = 0; i < V235_38_N;   i++) v235_38  [slot][i] = shamem_read(v235_38_addrs[i]);
                for (int i = 0; i < V235_EEKO_N; i++) v235_eeko[slot][i] = shamem_read(v235_eeko_addrs[i]);
                v235_ts_ms[slot] = (int)get_ms_clock() - v235_arm_t0;
            }
            v235_last_mode = slot;
        }
    }

    /* v231 — full struct snapshot 16 words from 0x01E81C84. On ANY field
     * change, push 64 B snapshot to ring. */
    {
        int any_chg = 0;
        uint32_t snap[V231_NWORDS];
        for (int i = 0; i < V231_NWORDS; i++)
        {
            uint32_t v = MEM(0x01E81C84 + i * 4);
            snap[i] = v;
            if (v != v231_last_snap[i]) any_chg = 1;
        }
        if (any_chg)
        {
            v231_chg_count++;
            for (int i = 0; i < V231_NWORDS; i++) v231_last_snap[i] = snap[i];
            uint32_t idx = v231_ring_idx;
            v231_ring_seq [idx] = v174_vsync_count;
            v231_ring_mode[idx] = (uint32_t)lv_dispsize;
            for (int i = 0; i < V231_NWORDS; i++) v231_ring_snap[idx][i] = snap[i];
            uint32_t next = idx + 1;
            if (next >= V231_RING_SIZE) { next = 0; v231_ring_wrap = 1; }
            v231_ring_idx = next;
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

        /* v249 — EEKO mode-table snapshot.
         * Per [[project-eeko-yuvtovram-mulexp-full-reverse-2026-05-18]].
         * Cap mode_idx to 0x3F for safety (table size unknown). */
        {
            uint32_t mi = *(volatile uint32_t *)0x01E80600;
            d->v249_mode_idx = mi;
            uint32_t safe_idx = (mi > 0x3F) ? 0 : mi;
            uint32_t te = 0x01E4E694 + safe_idx * 0x8C;
            for (int i = 0; i < 35; i++)
                d->v249_table[i] = *(volatile uint32_t *)(te + i * 4);
            for (int i = 0; i < 48; i++)
                d->v249_scaler_tbl[i] = *(volatile uint32_t *)(0x01E4A6E4 + i * 4);

            /* Multi-region scheduler state2 + table head (X5/X10 zoom path).
             * DAT_008e5b7c = 0x01E8053C, DAT_008e5b80 = 0x01E4C52C, stride 0x488×0xE8. */
            for (int i = 0; i < 16; i++)
                d->v249_state2_hdr[i] = *(volatile uint32_t *)(0x01E8053C + i * 4);
            for (int i = 0; i < 16; i++)
                d->v249_state2_mid[i] = *(volatile uint32_t *)(0x01E8057C + i * 4);
            uint32_t mr_idx1 = *(volatile uint32_t *)(0x01E8053C + 0x10);
            uint32_t mr_idx2 = *(volatile uint32_t *)(0x01E8053C + 0x14);
            uint32_t mr_dyn  = *(volatile uint32_t *)(0x01E8053C + 0x90);
            d->v249_mr_idx1 = mr_idx1;
            d->v249_mr_idx2 = mr_idx2;
            d->v249_mr_dyn  = mr_dyn;
            uint32_t s1 = (mr_idx1 > 0xF) ? 0 : mr_idx1;
            uint32_t s2 = (mr_idx2 > 0xF) ? 0 : mr_idx2;
            uint32_t te2 = 0x01E4C52C + s1 * 0x488 + s2 * 0xE8;
            for (int i = 0; i < 64; i++)
                d->v249_te2[i] = *(volatile uint32_t *)(te2 + i * 4);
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

        if (!pt_write_allowed && !(lv && (d->reason == 'R' || d->reason == 'A'))) {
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
            /* Batched WL: accumulate up to 4 KB before FIO_WriteFile.
             * ~80× fewer SD round-trips for V228_E (32K lines) and V225_E
             * (8K lines) loops → X dump LED from ~3 min to ~2 s. */
            static char wl_buf[4096];
            int wl_pos = 0;
            #define WL_FLUSH() do { \
                if (wl_pos > 0) { \
                    FIO_WriteFile(f, wl_buf, wl_pos); \
                    wl_pos = 0; \
                } \
            } while(0)
            #define WL(fmt, ...) do { \
                int _n = snprintf(ln, sizeof(ln), fmt "\n", ##__VA_ARGS__); \
                if (_n < 0) break; \
                if (_n > (int)sizeof(ln) - 1) _n = (int)sizeof(ln) - 1; \
                if (wl_pos + _n > (int)sizeof(wl_buf)) WL_FLUSH(); \
                if (_n > (int)sizeof(wl_buf)) { \
                    FIO_WriteFile(f, ln, _n); \
                } else { \
                    for (int _i = 0; _i < _n; _i++) wl_buf[wl_pos + _i] = ln[_i]; \
                    wl_pos += _n; \
                } \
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
            WL("ENGIO_AUDIT: total=%d 3b_cnt=%d 3b_buf=%08x 3b_reg=%08x 3b_val=%08x",
               (&engio_audit_total ? engio_audit_total : 0),
               (&engio_audit_3b_count ? engio_audit_3b_count : 0),
               (&engio_audit_3b_last_buf ? engio_audit_3b_last_buf : 0),
               (&engio_audit_3b_last_reg ? engio_audit_3b_last_reg : 0),
               (&engio_audit_3b_last_val ? engio_audit_3b_last_val : 0));
            WL("ENGIO_B070: cnt=%d buf=%08x",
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
            /* v183 per-channel EDMAC geometry snapshot (anti-tearing stride hunt
             * 2026-05-24). For each channel that fired: xa=line width,
             * off1a/off1b = output line STRIDE (the pitch lever for LV YUV->VRAM,
             * decoupled from EEKO scheduler). Identify LV display ch (cand 0x0B/0x12)
             * + baseline stride in 1x3 X1 -> derive 3x-stretch stride for v258. */
            for (int _c = 0; _c < V183_HIST; _c++) {
                if (v183_chsnap[_c].n == 0) continue;
                /* raw EDMAC_INFO: classic layout d0=off1a d1=off1b d2=off2a
                 * d3=off2b d4=off3 d5=xa d6=xb d7=xn d8=ya d9=yb d10=yn */
                volatile v183_chsnap_t* _s = &v183_chsnap[_c];
                WL("V183_CH%02x: n=%d ds=%d fl=%08x ad=%08x | %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x",
                   _c, (int)_s->n, _s->ds, _s->flags, _s->addr,
                   _s->d[0], _s->d[1], _s->d[2], _s->d[3], _s->d[4], _s->d[5],
                   _s->d[6], _s->d[7], _s->d[8], _s->d[9], _s->d[10]);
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
                                /* BUILD 52 — raw/MARV ingest V chain: resolve C0F08030 axis
                                 * (V vs H — internal label conflict) + does MARV read full ~2340 FOV?
                                 * The whole develop+EEKO chain is ~1288 (live MMIO); the crop is at the
                                 * raw->develop boundary. [[project_full_fov_never_enters_develop_2026_06_09]] */
                                0xC0F08030, 0xC0F08024, 0xC0F08184, 0xC0F0815C, 0xC0F08188,
                                /* BUILD 54 — SSLT in/out + develop-ingest EDMAC channel MMIO (zero-hook).
                                 * ch base = C0F26000 + (ch-16)*0x100; +0x0c flags, +0x10 ADDR (source: full
                                 * 0d3 capture or top-windowed?), +0x14/+0x18 size, +0x1c stride/off1b-equiv.
                                 * ch 0x13=SSLT input (THE read window), 0x14=SSLT output, 0x18=develop ingest.
                                 * [[project_armed_plan_sslt_template_2026_06_09]] off1b read-skip lever recon. */
                                0xC0F2630C, 0xC0F26310, 0xC0F26314, 0xC0F26318, 0xC0F2631C, 0xC0F26320, 0xC0F26324, 0xC0F26328,
                                0xC0F2640C, 0xC0F26410, 0xC0F26414, 0xC0F26418, 0xC0F2641C, 0xC0F26420,
                                0xC0F2680C, 0xC0F26810, 0xC0F26814, 0xC0F26818, 0xC0F2681C, 0xC0F26820,
                                /* BUILD 57 — CH19 (develop READ from capture, record-safe) live MMIO block.
                                 * +0x10 = (yb<<16|xb), +0x1c = off1b. Compare to setedmac CH19 (yb=2339,off1b=280
                                 * X1) => held vs clobbered. CH04 (raw producer) for record-boundary cross-check. */
                                0xC0F2690C, 0xC0F26910, 0xC0F26914, 0xC0F26918, 0xC0F2691C, 0xC0F26920, 0xC0F26924,
                                0xC0F0440C, 0xC0F04410, 0xC0F04418, 0xC0F0441C,
                                /* BUILD 65 — EEKO YUV resize (LESRSZ) = the V-DOWNSCALER (wf wdoz3bcvo). Native dump:
                                 * BC8/AC8=dir flag (0x80000000=1:1 bypass=the 1x3 bug, 0=shrink). BCC/ACC=ratio(denom|num<<16).
                                 * A00C/B9C=resize INPUT dims (V<<16|H-1) => U1 ANSWER: V=2339 full FOV reaches resize, or 1317 clamped?
                                 * 04210=YUV_LV buffer size. 110E4/110F4=LV/HD enables. [[project_downscaler_FOUND_lesrsz_2026_06_09]] */
                                0xC0F11BC8, 0xC0F11BCC, 0xC0F11AC8, 0xC0F11ACC,
                                0xC0F1A00C, 0xC0F11B9C, 0xC0F11B8C, 0xC0F04210, 0xC0F110E4, 0xC0F110F4,
                                /* BUILD 67 — full resize cluster rest (builder words [2..7]): AD0/BD0=coeff step,
                                 * AD4..AE4 = geometry-derived. Read per-mode natives (X5 = active enlarge unit
                                 * reference) to compute coherent poke values + reverse p7 in-dims. */
                                0xC0F11AD0, 0xC0F11AD4, 0xC0F11AD8, 0xC0F11ADC, 0xC0F11AE0, 0xC0F11AE4,
                                0xC0F11BD0, 0xC0F11BD4, 0xC0F11BD8, 0xC0F11BDC, 0xC0F11BE0, 0xC0F11BE4,
                                /* BUILD 68 — LV unit neighborhood: A80/A88 = EEKO-written pair (May memory),
                                 * A8C/A9C = candidate LV input dims (analog of B8C/B9C), AC0/AC4 = per-frame
                                 * kicks (v250E). Per-mode X1/X5/X10 map of the ACTIVE unit. */
                                0xC0F11A80, 0xC0F11A84, 0xC0F11A88, 0xC0F11A8C, 0xC0F11A90, 0xC0F11A94,
                                0xC0F11A98, 0xC0F11A9C, 0xC0F11AA0, 0xC0F11AC0, 0xC0F11AC4,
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

                            /* BUILD 60 — broad shadow scan for develop EXPECTED-COUNT register.
                             * SAFE: reads EEKO shadow (RAM via MEM), NOT raw MMIO (no side effects).
                             * Hunt C0F1xxxx (develop/IPIPE) + C0F26xxx (EDMAC) for a word whose lo16
                             * or hi16 is in the count band: ~2339 (0x923, X1) or ~1079 (0x437, X10).
                             * The develop expected-count register (if MMIO-shadowed) = the addr that
                             * shows ~2339 in X1 AND ~1079 in X10 (cross-ref the two dumps). If nothing
                             * besides CH19 (C0F26910) → count is RAM/EEKO-internal (not ICU-reachable).
                             * [[project_record_safe_develop_downscale_2026_06_09]] */
                            {
                                /* BUILD 63 — OUTPUT-WINDOW scan: hunt develop+compositor OUTPUT V register
                                 * (the visible crop ~1274 X1 / ~784 X10). BUILD62 proved input decimation
                                 * (CH19+C0F13068) applies coherently w/o crash but does NOT change the visible
                                 * crop => crop is the OUTPUT window (downstream). Find a per-mode reg = 1274 X1
                                 * AND 784 X10 (cross-ref dumps). Band OUT=[0x4e0,0x520]=1248-1312, [0x300,0x330]=
                                 * 768-816. Scan develop/IPIPE + C0F38(develop) + C0F3A/3B(compositor) + C0F42. */
                                #define _SCANBAND(x) ( ((x)>=0x4e0 && (x)<=0x520) || ((x)>=0x300 && (x)<=0x330) )
                                int nf = 0;
                                static const uint32_t _sr[][2] = {
                                    {0x10000,0x20000},   /* C0F1xxxx develop/IPIPE */
                                    {0x38000,0x39000},   /* C0F38xxx develop window/pack */
                                    {0x3A000,0x3C000},   /* C0F3Axxx/C0F3Bxxx compositor */
                                    {0x42000,0x43000},   /* C0F42xxx develop */
                                };
                                for (int r = 0; r < 4 && nf < 90; r++) {
                                    for (uint32_t off = _sr[r][0]; off < _sr[r][1] && nf < 90; off += 4) {
                                        uint32_t v  = MEM(shadow_base + off);
                                        uint32_t lo = v & 0xFFFF, hi = (v >> 16) & 0xFFFF;
                                        if (_SCANBAND(lo) || _SCANBAND(hi)) {
                                            WL("V_OV_SCAN: reg=%08x val=%08x", (unsigned)(0xC0F00000 + off), (unsigned)v);
                                            nf++;
                                        }
                                    }
                                }
                                WL("V_OV_SCAN_S: ds=%d found=%d (OUT band 1274/784; out-window reg = matches X1 AND X10)", lv_dispsize, nf);
                                #undef _SCANBAND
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
                            /* BUILD 57 — develop EDMAC clobber: chg vs vsync. ~vsync=EEKO per-frame clobber (lever DEAD);
                             * ~0 (mode-switch only)=HELD (record-safe EDMAC decimation lever LIVES). val=last held (size yb<<16|xb). */
                            WL("V174_EDM: vsync=%d | CH18 szchg=%d o1bchg=%d sz=%08x o1b=%08x | CH19 szchg=%d o1bchg=%d sz=%08x o1b=%08x",
                               (int)v174_vsync_count,
                               (int)v174_chg_ch18sz, (int)v174_chg_ch18o1b,
                               (unsigned)v174_val_ch18sz, (unsigned)v174_val_ch18o1b,
                               (int)v174_chg_ch19sz, (int)v174_chg_ch19o1b,
                               (unsigned)v174_val_ch19sz, (unsigned)v174_val_ch19o1b);

                            /* v175 active override — counts ICU writes to EEKO shadow+MMIO.
                             * If v175_writes is rising and shadow R2/R3/R4 (V_SIZE etc)
                             * shows our override value (0x023B0480) → persistence works.
                             * If shadow value reverts despite our writes → EEKO/Canon
                             * overwrites at higher rate than we expected. */
                            WL("V_OV_214: af_ctr=%d   V_OV_218: w=%d s=%d g=%d h=%04x   V_OV_219: w=%d s=%d g=%d h=%04x   V_OV_222: w=%d s=%d r=%d h=%04x",
                               (int)WEAK_READ(v214_afframe_centers),
                               (int)WEAK_READ(v218_writes),
                               (int)WEAK_READ(v218_skips),
                               (int)WEAK_READ(v218_gate_blocks),
                               (unsigned)WEAK_READ(v218_h_target),
                               (int)WEAK_READ(v219_writes),
                               (int)WEAK_READ(v219_skips),
                               (int)WEAK_READ(v219_gate_blocks),
                               (unsigned)WEAK_READ(v219_h_target),
                               (int)WEAK_READ(v222_writes),
                               (int)WEAK_READ(v222_skips),
                               (int)WEAK_READ(v222_restores),
                               (unsigned)WEAK_READ(v222_h_target));
                            WL("V_OV_233: w=%d s=%d g=%d h=%04x  ph=%d pv=%d",
                               (int)WEAK_READ(v233_writes),
                               (int)WEAK_READ(v233_skips),
                               (int)WEAK_READ(v233_gate_blocks),
                               (unsigned)WEAK_READ(v233_h_target),
                               (int)WEAK_READ(preview_h_x5),
                               (int)WEAK_READ(preview_v_x5));
                            WL("V_OV_223: hw=%d vw=%d s=%d r=%d h=%04x v=%04x",
                               (int)WEAK_READ(v223_h_writes),
                               (int)WEAK_READ(v223_v_writes),
                               (int)WEAK_READ(v223_skips),
                               (int)WEAK_READ(v223_restores),
                               (unsigned)WEAK_READ(v223_h_target),
                               (unsigned)WEAK_READ(v223_v_target));
                            WL("V_OV_224: cap=%d evts=%d skips=%d frames=%d disp=%d tot=%d",
                               (int)WEAK_READ(v224_captured),
                               (int)WEAK_READ(v224_capture_evts),
                               (int)WEAK_READ(v224_skips),
                               (int)WEAK_READ(v224_stable_frames),
                               (int)WEAK_READ(v224_last_dispsize),
                               (int)WEAK_READ(v224_total_dwords));
                            /* v224 delta diff — emit only regs that change between modes */
                            if (WEAK_READ(v224_captured) == 0x07 && v224_ranges)
                            {
                                int idx = 0;
                                int emitted = 0;
                                int total_diff = 0;
                                for (int r = 0; v224_ranges[r].count != 0; r++)
                                {
                                    uint32_t cnt = v224_ranges[r].count;
                                    uint32_t base = v224_ranges[r].base;
                                    const char *tag = v224_ranges[r].tag;
                                    for (uint32_t i = 0; i < cnt; i++, idx++)
                                    {
                                        uint32_t v1  = v224_snap_x1[idx];
                                        uint32_t v5  = v224_snap_x5[idx];
                                        uint32_t v10 = v224_snap_x10[idx];
                                        if (v1 != v5 || v5 != v10)
                                        {
                                            total_diff++;
                                            if (emitted < 400)
                                            {
                                                WL("V224_D %s %08x: %08x | %08x | %08x",
                                                   tag, (unsigned)(base + i*4),
                                                   (unsigned)v1, (unsigned)v5, (unsigned)v10);
                                                emitted++;
                                            }
                                        }
                                    }
                                }
                                WL("V224_D_END: total_diff=%d emitted=%d (cap=400)",
                                   total_diff, emitted);
                            }
                            /* v225 (v226) wide windowed trace — emitted every dump */
                            WL("V_OV_225: active=%d arm=%d tick=%d evts=%d ovf=%d win_rem=%d wins=%d capped=%d",
                               (int)WEAK_READ(v225_active),
                               (int)WEAK_READ(v225_arm_pending),
                               (int)WEAK_READ(v225_tick),
                               (int)WEAK_READ(v225_evt_count),
                               (int)WEAK_READ(v225_overflow),
                               (int)WEAK_READ(v225_window_remaining),
                               (int)WEAK_READ(v225_window_opens),
                               (int)WEAK_READ(v225_addr_capped));
                            /* Diagnostic: lv_dispsize observed during trace */
                            {
                                int n = (int)WEAK_READ(v225_disp_seq_idx);
                                if (n > 16) n = 16;
                                if (v225_disp_seq) {
                                    WL("V225_DISP: max=%d n=%d seq=%d %d %d %d %d %d %d %d (now=%d)",
                                       (int)WEAK_READ(v225_max_disp_seen), n,
                                       n>0 ? (int)v225_disp_seq[0] : 0,
                                       n>1 ? (int)v225_disp_seq[1] : 0,
                                       n>2 ? (int)v225_disp_seq[2] : 0,
                                       n>3 ? (int)v225_disp_seq[3] : 0,
                                       n>4 ? (int)v225_disp_seq[4] : 0,
                                       n>5 ? (int)v225_disp_seq[5] : 0,
                                       n>6 ? (int)v225_disp_seq[6] : 0,
                                       n>7 ? (int)v225_disp_seq[7] : 0,
                                       (int)lv_dispsize);
                                }
                            }
                            /* Ring contents emit ONLY on explicit trace flush
                             * ('X' reason). Periodic 'P' dumps (60s) and other
                             * triggers (R, S, C, ...) skip the ~1.6 MB log
                             * payload — otherwise LED blinks every minute
                             * re-writing the same captured events. */
                            if (d->reason == 'X' &&
                                v225_evts && WEAK_READ(v225_evt_count) > 0)
                            {
                                int n = (int)WEAK_READ(v225_evt_count);
                                int cap = (n > 8000) ? 8000 : n;
                                for (int i = 0; i < cap; i++)
                                {
                                    WL("V225_E t=%04d m=%d %08x: %08x -> %08x",
                                       (int)v225_evts[i].tick,
                                       (int)v225_evts[i].mode,
                                       (unsigned)v225_evts[i].addr,
                                       (unsigned)v225_evts[i].old_val,
                                       (unsigned)v225_evts[i].new_val);
                                }
                                WL("V225_E_END: emitted=%d total=%d (cap=8000)",
                                   cap, n);
                            }
                            /* v228 EEKO chokepoint hook telemetry — header on every dump */
                            WL("V_OV_228: active=%d installed=%d evts=%d ovf=%d inst=%d uninst=%d orig=%08x",
                               (int)WEAK_READ(v228_active),
                               (int)WEAK_READ(v228_installed),
                               (int)WEAK_READ(v228_evt_count),
                               (int)WEAK_READ(v228_overflow),
                               (int)WEAK_READ(v228_install_calls),
                               (int)WEAK_READ(v228_uninstall_calls),
                               (unsigned)WEAK_READ(v228_orig_word));
                            /* v257 substitution diagnostic — was logging-invisible
                             * before (chokepoint logs native value pre-subst).
                             * mode: 0=OFF 1=20reg-noSIZE 2=FULL24. subst>0 = fired. */
                            WL("V_OV_257_S: mode=%d subst=%d",
                               (int)WEAK_READ(v257_mode),
                               (int)WEAK_READ(v257_subst_count));
                            /* v258 EDMAC line-count stretch diag: subst>0 = fired;
                             * last_ya/yb = the line-count we multiplied (pre-mult). */
                            WL("V_OV_258_S: mode=%d chan=%02x yf=%d subst=%d last_ya=%08x last_yb=%08x",
                               (int)WEAK_READ(v258_mode), (int)WEAK_READ(v258_chan),
                               (int)WEAK_READ(v258_yfactor), (int)v258_subst_count,
                               v258_last_ya, v258_last_yb);
                            /* vBILAL preview-height recover: live C0F08184/C0F04910.
                             * live!=0 => reg exists/active on 5D3. */
                            WL("V_OV_BILAL: mode=%d rec=%d writes=%d live_8184=%08x live_4910=%08x",
                               (int)WEAK_READ(vbilal_mode), (int)WEAK_READ(vbilal_recover),
                               (int)WEAK_READ(vbilal_writes),
                               (unsigned)WEAK_READ(vbilal_live_8184),
                               (unsigned)WEAK_READ(vbilal_live_4910));
                            /* vEEKO_SRC: EEKO payload V-dim source patch (g_config+0x44).
                             * base_v = captured native V<<16; wrote_v = our scaled write. */
                            WL("V_OV_VEEKO: mode=%d vpct=%d writes=%d base_v=%08x wrote_v=%08x",
                               (int)WEAK_READ(veeko_mode), (int)WEAK_READ(veeko_vpct),
                               (int)WEAK_READ(veeko_writes),
                               (unsigned)WEAK_READ(veeko_base_v),
                               (unsigned)WEAK_READ(veeko_wrote_v));
                            /* vSSDEV atomic payload V substitute @0xFF3432F8.
                             * native_v = V<<16 at fire; wrote_v = our scaled value.
                             * install=0 ok. After test: check C0F11394 changed = atomic propagated. */
                            WL("V_OV_SSDEV: mode=%d vpct=%d inst=%d hits=%d ptr=%08x | V?[7]=%d [8]=%d [b]=%d [c]=%d [14]=%d | H[9]=%d [10]=%d [13]=%d",
                               (int)WEAK_READ(vssdev_mode), (int)WEAK_READ(vssdev_vpct),
                               (int)vssdev_install_ret, (int)vssdev_hits,
                               (unsigned)vssdev_native_v,
                               (int)vssdev_slot[0], (int)vssdev_slot[1], (int)vssdev_slot[2],
                               (int)vssdev_slot[3], (int)vssdev_slot[4],
                               (int)vssdev_slot[5], (int)vssdev_slot[6], (int)vssdev_slot[7]);
                            /* B791: plný FUN_0050a688 input struct (27 dw) per mode.
                             * X1 = ring posledních 4 (seq = pořadí capture, vyšší = novější),
                             * X5/X10 = poslední nativní. 3 řádky (A/B/C) à 9 dw per struct. */
                            WL("V791_SD: x1seq=%d x5cnt=%d x10cnt=%d sub=%d lastc=%03x",
                               (int)vsd_x1_seq, (int)vsd_x5_cnt, (int)vsd_x10_cnt,
                               (int)vsd_sub_cnt, (unsigned)(vsd_sub_lastc & 0xFFFu));
                            #define WL_VSD(tag, seq, arr) do { \
                                WL("V791_SD%s seq=%d A: %08x %08x %08x %08x %08x %08x %08x %08x %08x", \
                                   tag, (int)(seq), (unsigned)(arr)[0], (unsigned)(arr)[1], (unsigned)(arr)[2], \
                                   (unsigned)(arr)[3], (unsigned)(arr)[4], (unsigned)(arr)[5], \
                                   (unsigned)(arr)[6], (unsigned)(arr)[7], (unsigned)(arr)[8]); \
                                WL("V791_SD%s seq=%d B: %08x %08x %08x %08x %08x %08x %08x %08x %08x", \
                                   tag, (int)(seq), (unsigned)(arr)[9], (unsigned)(arr)[10], (unsigned)(arr)[11], \
                                   (unsigned)(arr)[12], (unsigned)(arr)[13], (unsigned)(arr)[14], \
                                   (unsigned)(arr)[15], (unsigned)(arr)[16], (unsigned)(arr)[17]); \
                                WL("V791_SD%s seq=%d C: %08x %08x %08x %08x %08x %08x %08x %08x %08x", \
                                   tag, (int)(seq), (unsigned)(arr)[18], (unsigned)(arr)[19], (unsigned)(arr)[20], \
                                   (unsigned)(arr)[21], (unsigned)(arr)[22], (unsigned)(arr)[23], \
                                   (unsigned)(arr)[24], (unsigned)(arr)[25], (unsigned)(arr)[26]); \
                            } while (0)
                            for (int _ri = 0; _ri < 4; _ri++) {
                                if (!vsd_x1_slotseq[_ri]) continue;
                                WL_VSD("X1", vsd_x1_slotseq[_ri], vsd_x1_ring[_ri]);
                            }
                            if (vsd_x5_cnt)  WL_VSD("X5",  vsd_x5_cnt,  vsd_x5);
                            if (vsd_x10_cnt) WL_VSD("X10", vsd_x10_cnt, vsd_x10);
                            #undef WL_VSD
                            /* vPVCTL: real Preview_Control V source. live_c88/c94: one==1273=V,
                             * ==1903=H. After PATCH: check if C0F11394 changed = propagated. */
                            WL("V_OV_PVCTL: mode=%d sel=%d vpct=%d writes=%d c88=%08x c94=%08x base=%08x wrote=%08x",
                               (int)WEAK_READ(vpvctl_mode), (int)WEAK_READ(vpvctl_addr_sel),
                               (int)WEAK_READ(vpvctl_vpct), (int)WEAK_READ(vpvctl_writes),
                               (unsigned)WEAK_READ(vpvctl_live_c88), (unsigned)WEAK_READ(vpvctl_live_c94),
                               (unsigned)WEAK_READ(vpvctl_base), (unsigned)WEAK_READ(vpvctl_wrote));
                            /* vBUF: YUV buffer redirect. hit_4ee>0 confirms live type-0xd==0x4EE00000.
                             * redir>0 = redirect fired (in 1x3). preset = crop_preset at alloc time. */
                            WL("V_OV_BUF: arm=%d r_inst=%d r_redir=%d | w_inst=%d w_hit=%d w_redir=%d | preset=%d ext1=%08x",
                               (int)WEAK_READ(vbuf_arm), (int)vbuf_install_ret, (int)vbuf_redir,
                               (int)vbuf_w_install_ret, (int)vbuf_w_hit, (int)vbuf_w_redir,
                               (int)vbuf_last_preset, (unsigned)WEAK_READ(vbuf_ext1_base));
                            /* vFINAL: te2[X1] key fields (native V_in @+0x00/+0x08 = the unknown)
                             * + C0F08030 ingest hook state. */
                            WL("V_OV_FINAL: mode=%d vin=%d writes=%d | vh_inst=%d vh_hits=%d vh_native=%08x",
                               (int)WEAK_READ(vfinal_mode), (int)WEAK_READ(vfinal_vin),
                               (int)WEAK_READ(vfinal_writes),
                               (int)vfinal_v_install_ret, (int)vfinal_v_hits, (unsigned)vfinal_v_native);
                            /* vRECON: captured at the CONFIRMED-FIRING prepro hook (vfinal @0xFF491988)
                             * during 1x3 X1 reconfigure. work = work-struct base (param_1); w20=V w24=H-ofs.
                             * rec = live state[0x10] per-mode record; rec_v=MEM(rec+0x10)=coherent source V.
                             * KEY READ: if rec_isram=1 AND rec_v==1274 here -> this firing site is a valid
                             * coherent-source patch point (record live at reconfigure, unlike idle garbage). */
                            WL("V_OV_VRECON: hits=%d work=%08x w20=%d w24=%d | state0=%08x rec=%08x rec_isram=%d rec_v=%d rec_h=%d",
                               (int)vfinal_v_hits, (unsigned)vrecon_work,
                               (int)vrecon_w20, (int)vrecon_w24,
                               (unsigned)vrecon_state0, (unsigned)vrecon_rec,
                               (int)vrecon_rec_isram, (int)vrecon_rec_v, (int)vrecon_rec_h);
                            WL("V_OV_VCROP: mode=%d writes=%d native_5c=%d native_64=%d (te2 stage-3 Y-start/height)",
                               (int)WEAK_READ(vcrop_mode), (int)WEAK_READ(vcrop_writes),
                               (int)WEAK_READ(vcrop_native_5c), (int)WEAK_READ(vcrop_native_64));
                            if (vfinal_te2) {
                                WL("V_OV_FINAL_TE2: +00=%08x +08=%08x +30=%08x +48=%08x +4c=%08x +50=%08x +54=%08x +d0=%08x",
                                   (unsigned)vfinal_te2[0x00/4], (unsigned)vfinal_te2[0x08/4],
                                   (unsigned)vfinal_te2[0x30/4], (unsigned)vfinal_te2[0x48/4],
                                   (unsigned)vfinal_te2[0x4c/4], (unsigned)vfinal_te2[0x50/4],
                                   (unsigned)vfinal_te2[0x54/4], (unsigned)vfinal_te2[0xd0/4]);
                                /* producer chain: IPIPE div(+0x30), stage-1(+0x34), RSZ H(+0x38/+0x3c)
                                 * V(+0x40/+0x44), stage-3 dims(+0x58..+0x64) */
                                WL("V_OV_FINAL_TE2B: +34=%08x +38=%08x +3c=%08x +40=%08x +44=%08x +58=%08x +5c=%08x +60=%08x +64=%08x",
                                   (unsigned)vfinal_te2[0x34/4], (unsigned)vfinal_te2[0x38/4],
                                   (unsigned)vfinal_te2[0x3c/4], (unsigned)vfinal_te2[0x40/4],
                                   (unsigned)vfinal_te2[0x44/4], (unsigned)vfinal_te2[0x58/4],
                                   (unsigned)vfinal_te2[0x5c/4], (unsigned)vfinal_te2[0x60/4],
                                   (unsigned)vfinal_te2[0x64/4]);
                            }
                            /* vAT: RAM areaTable redirect (buffer enlarge step1). ent1_live should
                             * read back our 0x46000000 (-> 0xd-bufB @ Ext1 0x4A000000) when PATCH. */
                            WL("V_OV_VAT: mode=%d writes=%d iv4=%08x ent0=%08x ent1=%08x (tgt=%08x)",
                               (int)WEAK_READ(vat_mode), (int)WEAK_READ(vat_writes),
                               (unsigned)WEAK_READ(vat_iv4), (unsigned)WEAK_READ(vat_ent0_live),
                               (unsigned)WEAK_READ(vat_ent1_live), (unsigned)WEAK_READ(vat_ent1));
                            /* vFB: FINAL coherent atomic ingest-raise. live=natives read this
                             * loop; applied=FUN_008e6ef8 trigger count (mode 3 one-shot). */
                            WL("V_OV_VFB: mode=%d v=%d denom=%d edmac_en=%d writes=%d applied=%d | te2vin=%08x size=%08x edmac=%08x",
                               (int)WEAK_READ(vfb_mode), (int)WEAK_READ(vfb_v),
                               (int)WEAK_READ(vfb_denom), (int)WEAK_READ(vfb_edmac_en),
                               (int)WEAK_READ(vfb_writes), (int)WEAK_READ(vfb_applied),
                               (unsigned)WEAK_READ(vfb_te2_vin_live), (unsigned)WEAK_READ(vfb_size_live),
                               (unsigned)WEAK_READ(vfb_edmac_live));
                            /* vED SetEDmac worker ya-substitute. inst=0 OK / 16=cache collision w/ v183.
                             * chan_hits>0 = worker sees ved_chan; native_ya = line count to compare vs V. */
                            WL("V_OV_VED: mode=%d chan=%02x ya=%d inst=%d hits=%d chan_hits=%d writes=%d | addr=%08x info=%08x nat_ya=%08x nat_xa=%08x",
                               (int)WEAK_READ(ved_mode), (int)WEAK_READ(ved_chan), (int)WEAK_READ(ved_ya),
                               (int)ved_install_ret, (int)ved_hits, (int)ved_chan_hits, (int)ved_writes,
                               (unsigned)ved_last_addr, (unsigned)ved_last_info,
                               (unsigned)ved_last_native_ya, (unsigned)ved_last_native_xa);
                            /* vSRC per-mode geom record V (THE coherent source). rec in ROM
                             * (0xFF91..) = can't RAM-patch; rec in RAM (is_ram=1) = patchable.
                             * native_v should read 1274; writes>0 = patching. Effect on zoom toggle. */
                            WL("V_OV_VSRC: mode=%d v=%d state=%08x rec=%08x is_ram=%d native_v=%d native_h=%d writes=%d",
                               (int)WEAK_READ(vsrc_mode), (int)WEAK_READ(vsrc_v),
                               (unsigned)WEAK_READ(vsrc_state), (unsigned)WEAK_READ(vsrc_rec),
                               (int)WEAK_READ(vsrc_is_ram), (int)WEAK_READ(vsrc_native_v),
                               (int)WEAK_READ(vsrc_native_h), (int)WEAK_READ(vsrc_writes));
                            /* vSRCH = prepro V-load hook (reconfigure-time, state live).
                             * hits>0 = FUN_ff492274 ran; last_rec ROM(0xFF91..)/RAM; last_v should
                             * be 1274 at reconfigure (vs idle garbage); writes>0 = patched source. */
                            WL("V_OV_VSRCH: inst=%d hits=%d writes=%d last_rec=%08x last_v=%d",
                               (int)vsrch_install_ret, (int)vsrch_hits, (int)vsrch_writes,
                               (unsigned)vsrch_last_rec, (int)vsrch_last_v);
                            /* vTE2T: te2 X1 entry+0x08 (preview V_in) lifecycle tracker.
                             * v_cur=live X1-entry V, first/min/max over session, changes=# of +0x08
                             * transitions seen. active_v = per-dispsize active entry V (mi1/mi2 index).
                             * write-once -> changes small/0 (stable); churned -> changes grows. */
                            WL("V_OV_TE2T: mode=%d chg=%d wr=%d | X1: h=%d v=%d first=%d min=%d max=%d | 30=%08x 40=%08x 44=%08x 50=%08x 54=%08x d0=%08x",
                               (int)WEAK_READ(vte2t_mode), (int)WEAK_READ(vte2t_changes),
                               (int)WEAK_READ(vte2t_writes), (int)WEAK_READ(vte2t_h),
                               (int)WEAK_READ(vte2t_v_cur), (int)WEAK_READ(vte2t_v_first),
                               (int)WEAK_READ(vte2t_v_min), (int)WEAK_READ(vte2t_v_max),
                               (unsigned)WEAK_READ(vte2t_30), (unsigned)WEAK_READ(vte2t_40),
                               (unsigned)WEAK_READ(vte2t_44), (unsigned)WEAK_READ(vte2t_50),
                               (unsigned)WEAK_READ(vte2t_54), (unsigned)WEAK_READ(vte2t_d0));
                            WL("V_OV_TE2T_ACT: mi1=%d mi2=%d active=%08x active_v=%d | REQ=%08x APP=%08x",
                               (int)WEAK_READ(vte2t_mi1), (int)WEAK_READ(vte2t_mi2),
                               (unsigned)WEAK_READ(vte2t_active), (int)WEAK_READ(vte2t_active_v),
                               (unsigned)WEAK_READ(vte2t_req), (unsigned)WEAK_READ(vte2t_app));
                            /* === B793 (2026-08-15) — ZOOM-CROP-WINDOW + live LESRSZ ratio ===
                             * ROM analýza dnes (session save 08-15): APP (+0x2c) = completion
                             * bitmaska (bit 0x10 = YUV stage +0x1c doběhla), NE páka. Freeze =
                             * LESRSZ konfiguruje entry (6,0)=X10 geom (45/16, poloviční 578x385)
                             * místo alive (5,0)=X5 (45/32, 1152x768). mi1 mode-mapa (05-22):
                             * X1=1/X5=5/X10=6 → kmitáme develop(4)↔X10(6), alive develop(4)↔X5(5).
                             * Hypotéza: zoom-crop-window state+0x80..0x9c (v 05-22 X10-ONLY
                             * nenulové: +0x90=1,+0x94=2,+0x98=288,+0x9c=192) je v našem applied
                             * X1 stavu nenulové → tlačí display fázi na X10 entry (6). Dump ho +
                             * live LESRSZ ratio z AKTIVNÍ entry (den +0x4c: 0x20=X5 alive,
                             * 0x10=X10 drift). Čistý PASIVNÍ recon. */
                            {
                                uint32_t st = 0x01E8053C;
                                uint32_t ent = V777_TE2_TBL + MEM(st + 0x10) * 0x488u
                                                            + MEM(st + 0x14) * 0xE8u;
                                WL("V793_ZCW: mi=%d/%d dyn90=%08x | zcw80=%08x 84=%08x 88=%08x 8c=%08x 90=%08x 94=%08x 98=%08x 9c=%08x",
                                   (int)MEM(st + 0x10), (int)MEM(st + 0x14), (unsigned)MEM(st + 0x90),
                                   (unsigned)MEM(st + 0x80), (unsigned)MEM(st + 0x84),
                                   (unsigned)MEM(st + 0x88), (unsigned)MEM(st + 0x8c),
                                   (unsigned)MEM(st + 0x90), (unsigned)MEM(st + 0x94),
                                   (unsigned)MEM(st + 0x98), (unsigned)MEM(st + 0x9c));
                                WL("V793_LRAT: ent=%08x r1_48=%d r1_4c=%d r2_50=%d r2_54=%d | expect X5=0x2d/0x20 X10=0x2d/0x10",
                                   (unsigned)ent, (int)MEM(ent + 0x48), (int)MEM(ent + 0x4c),
                                   (int)MEM(ent + 0x50), (int)MEM(ent + 0x54));
                            }
                            /* === B794 — dynamic transition watch dump (user „červ" A) ===
                             * Ring přechodů sledovaných state slov. tag: 0=mi1 1=mi2 2=APP
                             * 3=REQ 4=dyn90 5=zcw98 6=zcw9c. ctx: bit0=rec4live, nib1=pdmzoom,
                             * nib2=ds. Čti jako sekvenci: „mi1→6 při ctx=X, pak APP zůstal 07". */
                            WL("V809_WATCH: cnt=%d (tag:0mi1 1mi2 2APP 3REQ 4dyn90 5zcw98 6zcw9c 7pend 8Hiv 9d38 10te2ent 11te2V 12g164 | ctx=rec4|pdm<<4|ds<<8) ORDERED",
                               (int)wt_cnt);
                            {
                                /* B795 formát fix: ML snprintf neumí %-5s (padding u %s) →
                                 * tiskni tag ČÍSLO (legenda v hlavičce). tag: 0mi1 1mi2 2APP
                                 * 3REQ 4dyn90 5zcw98 6zcw9c. */
                                int total = (int)wt_cnt; if (total > WT_N) total = WT_N;
                                int start = (int)((wt_idx - total) & (WT_N - 1));
                                for (int k = 0; k < total; k++) {
                                    int i = (start + k) & (WT_N - 1);
                                    WL("V794_W[%02d] tag=%d val=%08x ctx=%03x t=%dms",
                                       k, (int)wt_tag[i], (unsigned)wt_val[i],
                                       (unsigned)wt_ctx[i], (int)wt_ms[i]);
                                }
                            }
                            /* === B781 — full dump of the ACTIVE te2 entry =========
                             * EEKO decompile of the VRAM-path master (EekoDecompAt on
                             * 0x01E1744C, 2026-08-07) shows what it actually consumes:
                             *   entry = tbl + state[0x10]*0x488 + state[0x14]*0xe8   (our
                             *           formula, now confirmed from EEKO's own code)
                             *   *(entry + state[0x90]*4) and +8      <- dyn90 sub-index
                             *   *(entry + 0xd0)  = topology mode; anything outside 0..4
                             *                      falls through to a panic call
                             *   *(entry + 0x10/0x14) and +0x48/0x4c compares pick branches
                             * We have never dumped this structure: V_OV_TE2T only logs the
                             * X1 BASE entry 0x01E4CD54 and V_OV_249P_DIFF compares X1 vs X5
                             * — but the entry we now run on is 0x01E4D74C (mi 4,0), and it
                             * has never been inspected in either the alive or the frozen
                             * state. It is the last structure the master reads that our
                             * diff cannot see. Passive, 58 dwords, no behaviour change. */
                            {
                                uint32_t _ae = 0x01E4C52Cu
                                             + MEM(0x01E8053C + 0x10) * 0x488u
                                             + MEM(0x01E8053C + 0x14) * 0xE8u;
                                WL("V781_ACTENT: base=%08x dyn90=%d d0=%08x",
                                   (unsigned)_ae, (int)MEM(0x01E8053C + 0x90),
                                   (unsigned)MEM(_ae + 0xd0));
                                for (int _r = 0; _r < 58; _r += 4) {
                                    WL("V781_AE%02x: %08x %08x %08x %08x", _r * 4,
                                       (unsigned)MEM(_ae + _r * 4),
                                       (unsigned)MEM(_ae + (_r + 1) * 4),
                                       (unsigned)MEM(_ae + (_r + 2) * 4),
                                       (unsigned)MEM(_ae + (_r + 3) * 4));
                                }
                            }
                            /* change-ring: chronological +0x08 transitions (src 0=X1entry 1=active). */
                            if (&vte2t_ring_v[0] && WEAK_READ(vte2t_ring_idx) > 0) {
                                int ri = (int)WEAK_READ(vte2t_ring_idx);
                                int cap = (ri > 32) ? 32 : ri;
                                for (int i = 0; i < cap; i++) {
                                    WL("V_OV_TE2T_R: i=%d src=%d ms=%d v=%d",
                                       i, (int)vte2t_ring_src[i],
                                       (int)vte2t_ring_ms[i], (int)vte2t_ring_v[i]);
                                }
                            }
                            /* areaTable dedication: type 0xc(idx0) 0xd(idx1) 0xe(idx2).
                             * If idx(0xd) unique -> RAM-patch ent(0xd) redirects both read+write
                             * getters (no cache collision). ent(0xd)+0x4000000 = 0x4EE00000 buffer. */
                            if (vfinal_idx && vfinal_ent) {
                                WL("V_OV_AT: iv4=%08x | 0xc idx=%d ent=%08x | 0xd idx=%d ent=%08x | 0xe idx=%d ent=%08x",
                                   (unsigned)WEAK_READ(vfinal_iv4),
                                   (int)vfinal_idx[0], (unsigned)vfinal_ent[0],
                                   (int)vfinal_idx[1], (unsigned)vfinal_ent[1],
                                   (int)vfinal_idx[2], (unsigned)vfinal_ent[2]);
                            }
                            if (d->reason == 'X' &&
                                v228_evts && WEAK_READ(v228_evt_count) > 0)
                            {
                                int n = (int)WEAK_READ(v228_evt_count);
                                int cap = (n > 64000) ? 64000 : n;
                                for (int i = 0; i < cap; i++)
                                {
                                    WL("V228_E m=%d %08x = %08x  lr=%08x ts=%d",
                                       (int)v228_evts[i].mode,
                                       (unsigned)v228_evts[i].addr,
                                       (unsigned)v228_evts[i].val,
                                       (unsigned)v228_evts[i].caller,
                                       (int)v228_evts[i].ts);
                                }
                                WL("V228_E_END: emitted=%d total=%d (cap=64000)",
                                   cap, n);
                            }
                            /* v255 — EEKO IPC cmd-dispatch logger (fn_1B938).
                             * Captures cmd code per dispsize. cmd<<: 0x23/0x37/0x3d
                             * etc. select tbb branch → idx 0x300+n. X1-vs-X5 diff
                             * = which cmd each mode sends (the missing fact). */
                            WL("V_OV_255: active=%d installed=%d evts=%d ovf=%d inst=%d orig=%08x",
                               (int)WEAK_READ(v255_active),
                               (int)WEAK_READ(v255_installed),
                               (int)WEAK_READ(v255_evt_count),
                               (int)WEAK_READ(v255_overflow),
                               (int)WEAK_READ(v255_install_calls),
                               (unsigned)WEAK_READ(v255_orig_word));
                            if (d->reason == 'X' &&
                                v255_evts && WEAK_READ(v255_evt_count) > 0)
                            {
                                int n = (int)WEAK_READ(v255_evt_count);
                                int cap = (n > 8000) ? 8000 : n;
                                for (int i = 0; i < cap; i++)
                                {
                                    WL("V255_C m=%d cmd=%x param=%x ts=%d",
                                       (int)v255_evts[i].mode,
                                       (unsigned)v255_evts[i].cmd,
                                       (unsigned)v255_evts[i].param,
                                       (int)v255_evts[i].ts);
                                }
                                WL("V255_C_END: emitted=%d total=%d", cap, n);
                                /* drain so each window starts fresh */
                                if (&v255_evt_count) v255_evt_count = 0;
                            }
                            /* v256 — YUV-coef override install status */
                            WL("V_OV_256: installed=%d orig=%08x",
                               (int)WEAK_READ(v256_installed),
                               (unsigned)WEAK_READ(v256_orig_word));
                            /* v260 — fn_153e6 entry hook status + sync-write counter */
                            WL("V_OV_V260: mode=%d v=%d writes=%d installed=%d inst_calls=%d orig=%08x check=%08x tag=%08x",
                               (int)WEAK_READ(v260_mode),
                               (int)WEAK_READ(v260_v_target),
                               (int)WEAK_READ(v260_writes),
                               (int)WEAK_READ(v260_installed),
                               (int)WEAK_READ(v260_install_calls),
                               (unsigned)WEAK_READ(v260_orig_word),
                               (unsigned)WEAK_READ(v260_orig_check),
                               (unsigned)WEAK_READ(v260_build_tag));
                            /* === v254 (2026-05-23) — Live ORDER+INTERVAL capture pro v253 target subset.
                             * User-asked: "potrebuju ziva data pro spravnou analyzu" — sbírat
                             * native EEKO write sekvenci na 63 target regs = derive order/interval.
                             * Walks v228_evts[] in arrival order BEFORE drain, emits subset filter
                             * V_OV_254 line per match. ord index = sequential evt# v ringu.
                             * No reason gate, no count cap (subset typically <500/dump). */
                            if (v228_evts && WEAK_READ(v228_evt_count) > 0)
                            {
                                /* Target regs = full v253 override table (kept in-sync manually).
                                 * Sorted for binary search; 63 entries. */
                                static const uint32_t v254_targets[] = {
                                    0xC0F04600, 0xC0F04A00,
                                    0xC0F11008,
                                    0xC0F111C0, 0xC0F111C4, 0xC0F111C8,
                                    0xC0F11340, 0xC0F11380, 0xC0F11388, 0xC0F11394,
                                    0xC0F11400, 0xC0F11404,
                                    0xC0F116A0, 0xC0F116A4,
                                    0xC0F118D0, 0xC0F118D4,
                                    0xC0F1A000, 0xC0F1A004,
                                    0xC0F1D040, 0xC0F1D04C, 0xC0F1D050, 0xC0F1D064,
                                    0xC0F26500, 0xC0F26508, 0xC0F26A00, 0xC0F26B00,
                                    0xC0F2C004,
                                    0xC0F2E100, 0xC0F2E110,
                                    0xC0F39000, 0xC0F39018, 0xC0F39054,
                                    0xC0F39480, 0xC0F394AC,
                                    0xC0F39900, 0xC0F3992C,
                                    0xC0F39D80, 0xC0F39DB0, 0xC0F39DB4, 0xC0F39DB8,
                                    0xC0F3A05C,
                                    0xC0F3A700, 0xC0F3A72C,
                                    0xC0F3AB80, 0xC0F3ABB0, 0xC0F3ABB4, 0xC0F3ABB8,
                                    0xC0F3AD80, 0xC0F3AEC0,
                                    0xC0F3B000, 0xC0F3B014, 0xC0F3B01C,
                                    0xC0F3B054, 0xC0F3B070, 0xC0F3B074,
                                    0xC0F3B0A8, 0xC0F3B0AC, 0xC0F3B0B0,
                                    0xC0F3B0B8, 0xC0F3B0BC, 0xC0F3B0D8, 0xC0F3B0DC,
                                    0xC0F3D000,
                                };
                                const int v254_n_targets = sizeof(v254_targets)/sizeof(v254_targets[0]);
                                int n = (int)WEAK_READ(v228_evt_count);
                                int matched = 0;
                                WL("V_OV_254_HDR: evts=%d targets=%d  (subset ORDER capture for v253 set)",
                                   n, v254_n_targets);
                                for (int i = 0; i < n; i++) {
                                    uint32_t addr = (uint32_t)v228_evts[i].addr;
                                    /* Linear scan — target small (63) so ~O(n*63) fine for n<32k */
                                    for (int t = 0; t < v254_n_targets; t++) {
                                        if (v254_targets[t] == addr) {
                                            WL("V_OV_254: ord=%05d m=%d %08x = %08x  lr=%08x ts=%d",
                                               i,
                                               (int)v228_evts[i].mode,
                                               (unsigned)addr,
                                               (unsigned)v228_evts[i].val,
                                               (unsigned)v228_evts[i].caller,
                                               (int)v228_evts[i].ts);
                                            matched++;
                                            break;
                                        }
                                    }
                                }
                                WL("V_OV_254_END: matched=%d of %d total", matched, n);
                            }
                            /* === v250 (2026-05-21) — Full-chokepoint snapshot dump. ====
                             * ICU map fed continuously by v247_hook. EEKO map built
                             * at dump time by draining v228_evts[] (firmware patch
                             * fires for every EEKO_EngDrvOut → ring → drain here).
                             * Both maps PERSIST across dumps (no clear) so user can
                             * cycle X1/X5/X10, 2× RATE each, final dump has 3-way. */
                            if (v228_evts && WEAK_READ(v228_evt_count) > 0)
                            {
                                int n = (int)WEAK_READ(v228_evt_count);
                                int cap = (n > 64000) ? 64000 : n;
                                /* Use per-event mode captured at write time
                                 * (v228 firmware patch grabs dispsize into
                                 * evt.mode). Current lv_dispsize would be
                                 * wrong if user zoomed between writes. */
                                for (int i = 0; i < cap; i++) {
                                    v250_record_eeko((uint32_t)v228_evts[i].addr,
                                                     (uint32_t)v228_evts[i].val,
                                                     (uint32_t)v228_evts[i].caller,
                                                     (int)v228_evts[i].mode);
                                }
                                /* Reset ring head — v228 stub fills from 0.
                                 * Race: a write between us reading n and
                                 * resetting drops at most a few events; v228
                                 * auto-armed so next dump catches up. */
                                if (&v228_evt_count) v228_evt_count = 0;
                            }
                            WL("V_OV_250I_HDR: unique=%d drops=%d total=%d ds_now=%d",
                               (int)v250_icu_unique, (int)v250_icu_drops,
                               (int)v250_icu_total, (int)lv_dispsize);
                            {
                                int emitted = 0;
                                for (int i = 0; i < V250_MAP_SIZE; i++) {
                                    if (v250_icu_map[i].reg == 0) continue;
                                    WL("V_OV_250I: r=%08x v1=%08x v5=%08x v10=%08x "
                                       "c1=%d c5=%d c10=%d s=%x pc=%08x",
                                       (unsigned)v250_icu_map[i].reg,
                                       (unsigned)v250_icu_map[i].val_x1,
                                       (unsigned)v250_icu_map[i].val_x5,
                                       (unsigned)v250_icu_map[i].val_x10,
                                       (int)v250_icu_map[i].cnt_x1,
                                       (int)v250_icu_map[i].cnt_x5,
                                       (int)v250_icu_map[i].cnt_x10,
                                       (int)v250_icu_map[i].flags,
                                       (unsigned)v250_icu_map[i].first_pc);
                                    emitted++;
                                }
                                WL("V_OV_250I_END: emitted=%d unique=%d",
                                   emitted, (int)v250_icu_unique);
                            }
                            WL("V_OV_250E_HDR: unique=%d drops=%d total=%d ds_now=%d",
                               (int)v250_eeko_unique, (int)v250_eeko_drops,
                               (int)v250_eeko_total, (int)lv_dispsize);
                            {
                                int emitted = 0;
                                for (int i = 0; i < V250_MAP_SIZE; i++) {
                                    if (v250_eeko_map[i].reg == 0) continue;
                                    WL("V_OV_250E: r=%08x v1=%08x v5=%08x v10=%08x "
                                       "c1=%d c5=%d c10=%d s=%x pc=%08x",
                                       (unsigned)v250_eeko_map[i].reg,
                                       (unsigned)v250_eeko_map[i].val_x1,
                                       (unsigned)v250_eeko_map[i].val_x5,
                                       (unsigned)v250_eeko_map[i].val_x10,
                                       (int)v250_eeko_map[i].cnt_x1,
                                       (int)v250_eeko_map[i].cnt_x5,
                                       (int)v250_eeko_map[i].cnt_x10,
                                       (int)v250_eeko_map[i].flags,
                                       (unsigned)v250_eeko_map[i].first_pc);
                                    emitted++;
                                }
                                WL("V_OV_250E_END: emitted=%d unique=%d",
                                   emitted, (int)v250_eeko_unique);
                            }
                            /* v229 — passive watcher of MEM(0x01E81C88) (C0F11394 SIZE source).
                             * Header on every dump. Ring contents on 'P'/'X' dumps. */
                            WL("V_OV_229: samples=%d chg=%d last=%08x ring_idx=%d wrap=%d  (target: m=1 04F90770, m=5 02FF0480)",
                               (int)WEAK_READ(v229_sample_count),
                               (int)WEAK_READ(v229_chg_count),
                               (unsigned)WEAK_READ(v229_last_val),
                               (int)WEAK_READ(v229_ring_idx),
                               (int)WEAK_READ(v229_ring_wrap));
                            if ((d->reason == 'X' || d->reason == 'P') &&
                                WEAK_READ(v229_chg_count) > 0)
                            {
                                int n = (int)WEAK_READ(v229_ring_wrap)
                                        ? V229_RING_SIZE
                                        : (int)WEAK_READ(v229_ring_idx);
                                for (int i = 0; i < n; i++)
                                {
                                    WL("V229_S vsync=%d  m=%d  MEM(01E81C88)=%08x",
                                       (int)v229_ring_seq[i],
                                       (int)v229_ring_mode[i],
                                       (unsigned)v229_ring_val[i]);
                                }
                                WL("V229_S_END: emitted=%d", n);
                            }
                            /* v230 — V source sampler + write probe + override telemetry.
                             * Split into 3 short lines to avoid WL buffer truncation
                             * (single 250-char line got cut in pt0002_016 logs). */
                            WL("V_OV_230_A: mode=%d h_pct=%d v_chg=%d v_last=%08x",
                               (int)WEAK_READ(v230_mode),
                               (int)WEAK_READ(v230_h_pct),
                               (int)WEAK_READ(v230_v_chg_count),
                               (unsigned)WEAK_READ(v230_v_last_val));
                            WL("V_OV_230_B: probe_runs=%d pre=%08x post=%08x post_us=%08x",
                               (int)WEAK_READ(v230_probe_runs),
                               (unsigned)WEAK_READ(v230_probe_pre_val),
                               (unsigned)WEAK_READ(v230_probe_post_val),
                               (unsigned)WEAK_READ(v230_probe_post_us));
                            WL("V_OV_230_C: ov_writes=%d native=%08x target=%08x last=%08x drift=%d mode_seen=%d",
                               (int)WEAK_READ(v230_ov_writes),
                               (unsigned)WEAK_READ(v230_ov_h_native),
                               (unsigned)WEAK_READ(v230_ov_h_target),
                               (unsigned)WEAK_READ(v230_ov_last_seen),
                               (int)WEAK_READ(v230_ov_drift),
                               (int)WEAK_READ(v230_ov_mode_seen));
                            /* v234 — c0f1a00c source watcher + patcher
                             * H@01E81BDC V@01E81BE4 A80@01E81A80 A84@01E81A84
                             * Expected m=5 native: H=0480 V=0300; m=1: H=0770 V=04FA. */
                            WL("V_OV_234_S: mode=%d chg{h=%d v=%d a80=%d a84=%d}  last{h=%08x v=%08x a80=%08x a84=%08x}",
                               (int)WEAK_READ(v234_mode),
                               (int)WEAK_READ(v234_h_chg_count),
                               (int)WEAK_READ(v234_v_chg_count),
                               (int)WEAK_READ(v234_a80_chg_count),
                               (int)WEAK_READ(v234_a84_chg_count),
                               (unsigned)WEAK_READ(v234_h_last_val),
                               (unsigned)WEAK_READ(v234_v_last_val),
                               (unsigned)WEAK_READ(v234_a80_last_val),
                               (unsigned)WEAK_READ(v234_a84_last_val));
                            WL("V_OV_234_M: m1{h=%04x v=%04x} m5{h=%04x v=%04x} m10{h=%04x v=%04x}",
                               (unsigned)WEAK_READ(v234_m1_h),
                               (unsigned)WEAK_READ(v234_m1_v),
                               (unsigned)WEAK_READ(v234_m5_h),
                               (unsigned)WEAK_READ(v234_m5_v),
                               (unsigned)WEAK_READ(v234_m10_h),
                               (unsigned)WEAK_READ(v234_m10_v));
                            WL("V_OV_234_P: w=%d native=%08x target=%08x last=%08x drift=%d",
                               (int)WEAK_READ(v234_writes),
                               (unsigned)WEAK_READ(v234_h_native),
                               (unsigned)WEAK_READ(v234_h_target),
                               (unsigned)WEAK_READ(v234_h_last_seen),
                               (int)WEAK_READ(v234_drift));
                            WL("V_OV_234_M2: w=%d native=%08x target=%08x last=%08x drift=%d",
                               (int)WEAK_READ(v234_mmio_writes),
                               (unsigned)WEAK_READ(v234_mmio_native),
                               (unsigned)WEAK_READ(v234_mmio_target),
                               (unsigned)WEAK_READ(v234_mmio_last),
                               (int)WEAK_READ(v234_mmio_drift));
                            /* v235 — multi-mode geometry+MMIO snapshot */
                            WL("V_OV_236_S: mode=%d hits=%d install=%d ptr=%08x patches=%d skips=%d caller=%08x",
                               (int)WEAK_READ(v236_mode),
                               (int)v236_hook_hits,
                               (int)v236_install_ret,
                               (unsigned)v236_last_ptr,
                               (int)v236_patches,
                               (int)v236_skips_pct100,
                               (unsigned)v236_last_caller);
                            WL("V_OV_236_X1: hits=%d native[8]=%04x [9]=%04x target[8]=%04x",
                               (int)v236_hits_slot[0],
                               (unsigned)v236_native_8[0] & 0xFFFF,
                               (unsigned)v236_native_9[0] & 0xFFFF,
                               (unsigned)v236_target_8[0] & 0xFFFF);
                            WL("V_OV_236_X5: hits=%d native[8]=%04x [9]=%04x target[8]=%04x",
                               (int)v236_hits_slot[1],
                               (unsigned)v236_native_8[1] & 0xFFFF,
                               (unsigned)v236_native_9[1] & 0xFFFF,
                               (unsigned)v236_target_8[1] & 0xFFFF);
                            WL("V_OV_237_S: mode=%d hits=%d install=%d ptr=%08x patches=%d skips=%d pdm_skips=%d caller=%08x",
                               (int)WEAK_READ(v237_mode),
                               (int)v237_hook_hits,
                               (int)v237_install_ret,
                               (unsigned)v237_last_ptr,
                               (int)v237_patches,
                               (int)v237_skips,
                               (int)v237_pdm_skips,
                               (unsigned)v237_last_caller);
                            WL("V_OV_237_X1: hits=%d native=%04x target=%04x fields=%d",
                               (int)v237_hits_slot[0],
                               (unsigned)v237_native_H[0] & 0xFFFF,
                               (unsigned)v237_target_H[0] & 0xFFFF,
                               (int)v237_fields_patched[0]);
                            WL("V_OV_237_X5: hits=%d native=%04x target=%04x fields=%d",
                               (int)v237_hits_slot[1],
                               (unsigned)v237_native_H[1] & 0xFFFF,
                               (unsigned)v237_target_H[1] & 0xFFFF,
                               (int)v237_fields_patched[1]);
                            WL("V_OV_238_S: mode=%d install=%d hits=%d subst=%d passthru=%d last_r2=%08x pct=%d target_H=%04x inited=%d",
                               (int)WEAK_READ(v238_mode),
                               (int)v238_install_ret,
                               (int)v238_hook_hits,
                               (int)v238_subst_count,
                               (int)v238_passthru_count,
                               (unsigned)v238_last_r2,
                               (int)v238_last_pct,
                               (unsigned)v238_target_H & 0xFFFF,
                               (int)v238_geom_inited);
                            /* BUILD 51 — passive SSLT read-geometry recon @ FUN_00344BD0.
                             * r2 = geom SOURCE descriptor (23 words), r0 = master cfg.
                             * Decode: any word ~0x923/0x94a/0x95f (2339/2378/2399) => SSLT
                             * reads FULL FOV (fixable at SSLT downscale); all <=0x526 (1318)
                             * => crop is upstream of SSLT. inst=v238_install_ret (0=ok). */
                            WL("V_OV_SSLTRD_S: inst=%d hits=%d", (int)v238_install_ret, (int)v238_rd_hits);
                            for (int _s = 0; _s < 3; _s++) {
                                WL("V_OV_SSLTRD%d: ds=%d r0=%08x r2=%08x", _s,
                                   (int)v238_rd_ds[_s], (unsigned)v238_rd_r0[_s], (unsigned)v238_rd_r2[_s]);
                                WL("V_OV_SSLTRD%d_2A: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x", _s,
                                   (unsigned)v238_rd_d2[_s][0],(unsigned)v238_rd_d2[_s][1],(unsigned)v238_rd_d2[_s][2],
                                   (unsigned)v238_rd_d2[_s][3],(unsigned)v238_rd_d2[_s][4],(unsigned)v238_rd_d2[_s][5],
                                   (unsigned)v238_rd_d2[_s][6],(unsigned)v238_rd_d2[_s][7],(unsigned)v238_rd_d2[_s][8],
                                   (unsigned)v238_rd_d2[_s][9],(unsigned)v238_rd_d2[_s][10],(unsigned)v238_rd_d2[_s][11]);
                                WL("V_OV_SSLTRD%d_2B: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x", _s,
                                   (unsigned)v238_rd_d2[_s][12],(unsigned)v238_rd_d2[_s][13],(unsigned)v238_rd_d2[_s][14],
                                   (unsigned)v238_rd_d2[_s][15],(unsigned)v238_rd_d2[_s][16],(unsigned)v238_rd_d2[_s][17],
                                   (unsigned)v238_rd_d2[_s][18],(unsigned)v238_rd_d2[_s][19],(unsigned)v238_rd_d2[_s][20],
                                   (unsigned)v238_rd_d2[_s][21],(unsigned)v238_rd_d2[_s][22]);
                                WL("V_OV_SSLTRD%d_0A: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x", _s,
                                   (unsigned)v238_rd_d0[_s][0],(unsigned)v238_rd_d0[_s][1],(unsigned)v238_rd_d0[_s][2],
                                   (unsigned)v238_rd_d0[_s][3],(unsigned)v238_rd_d0[_s][4],(unsigned)v238_rd_d0[_s][5],
                                   (unsigned)v238_rd_d0[_s][6],(unsigned)v238_rd_d0[_s][7],(unsigned)v238_rd_d0[_s][8],
                                   (unsigned)v238_rd_d0[_s][9],(unsigned)v238_rd_d0[_s][10],(unsigned)v238_rd_d0[_s][11]);
                                WL("V_OV_SSLTRD%d_0B: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x", _s,
                                   (unsigned)v238_rd_d0[_s][12],(unsigned)v238_rd_d0[_s][13],(unsigned)v238_rd_d0[_s][14],
                                   (unsigned)v238_rd_d0[_s][15],(unsigned)v238_rd_d0[_s][16],(unsigned)v238_rd_d0[_s][17],
                                   (unsigned)v238_rd_d0[_s][18],(unsigned)v238_rd_d0[_s][19],(unsigned)v238_rd_d0[_s][20],
                                   (unsigned)v238_rd_d0[_s][21],(unsigned)v238_rd_d0[_s][22],(unsigned)v238_rd_d0[_s][23]);
                            }
                            WL("V_OV_239_S: mode=%d hits=%d install=%d p1=%08x patches=%d skips=%d pdm_skips=%d caller=%08x",
                               (int)WEAK_READ(v239_mode),
                               (int)v239_hook_hits,
                               (int)v239_install_ret,
                               (unsigned)v239_last_p1,
                               (int)v239_patches,
                               (int)v239_skips,
                               (int)v239_pdm_skips,
                               (unsigned)v239_last_caller);
                            WL("V_OV_239_X1: hits=%d  p1[9]=%04x [10]=%04x [13]=%04x  → target [9]=%04x [10]=%04x [13]=%04x",
                               (int)v239_hits_slot[0],
                               (unsigned)v239_native[0][0] & 0xFFFF,
                               (unsigned)v239_native[0][1] & 0xFFFF,
                               (unsigned)v239_native[0][2] & 0xFFFF,
                               (unsigned)v239_target[0][0] & 0xFFFF,
                               (unsigned)v239_target[0][1] & 0xFFFF,
                               (unsigned)v239_target[0][2] & 0xFFFF);
                            WL("V_OV_239_X5: hits=%d  p1[9]=%04x [10]=%04x [13]=%04x  → target [9]=%04x [10]=%04x [13]=%04x",
                               (int)v239_hits_slot[1],
                               (unsigned)v239_native[1][0] & 0xFFFF,
                               (unsigned)v239_native[1][1] & 0xFFFF,
                               (unsigned)v239_native[1][2] & 0xFFFF,
                               (unsigned)v239_target[1][0] & 0xFFFF,
                               (unsigned)v239_target[1][1] & 0xFFFF,
                               (unsigned)v239_target[1][2] & 0xFFFF);
                            WL("V_OV_241_S: mode=%d writes=%d skips=%d last_H=%d last_V=%d",
                               (int)WEAK_READ(v241_mode),
                               (int)WEAK_READ(v241_writes),
                               (int)WEAK_READ(v241_skips),
                               (int)WEAK_READ(v241_last_h),
                               (int)WEAK_READ(v241_last_v));
                            /* v249 — EEKO te2 table data-patch diag. Reads X1 entry
                             * @ 0x01E4CD54+0x48..0x54 LIVE so we can see if our
                             * writes stick or are overwritten by EEKO between cycles. */
                            {
                                extern volatile int      __attribute__((weak)) v249_mode;
                                extern volatile int      __attribute__((weak)) v249_writes;
                                extern volatile int      __attribute__((weak)) v249_skips;
                                extern volatile uint32_t __attribute__((weak)) v249_te2_base;
                                extern volatile uint32_t __attribute__((weak)) v249_numer;
                                extern volatile uint32_t __attribute__((weak)) v249_denom;
                                extern volatile uint32_t __attribute__((weak)) v249_te2_pre_numer;
                                extern volatile uint32_t __attribute__((weak)) v249_te2_pre_denom;
                                uint32_t v249_base = WEAK_READ(v249_te2_base);
                                if (v249_base == 0) v249_base = 0x01E4CD54;
                                WL("V_OV_249P_S: mode=%d writes=%d skips=%d base=%08x ovr=%x/%x pre_n=%x pre_d=%x",
                                   (int)WEAK_READ(v249_mode),
                                   (int)WEAK_READ(v249_writes),
                                   (int)WEAK_READ(v249_skips),
                                   (unsigned)v249_base,
                                   (unsigned)WEAK_READ(v249_numer),
                                   (unsigned)WEAK_READ(v249_denom),
                                   (unsigned)WEAK_READ(v249_te2_pre_numer),
                                   (unsigned)WEAK_READ(v249_te2_pre_denom));
                                WL("V_OV_249P_TE2: A88_D=%08x A88_N=%08x AC8_D=%08x AC8_N=%08x  AC8mmio=%08x ACCmmio=%08x",
                                   (unsigned)MEM(v249_base + 0x48),
                                   (unsigned)MEM(v249_base + 0x4C),
                                   (unsigned)MEM(v249_base + 0x50),
                                   (unsigned)MEM(v249_base + 0x54),
                                   (unsigned)shamem_read(0xC0F11AC8),
                                   (unsigned)shamem_read(0xC0F11ACC));
                                /* Field-by-field audit: X1 (current, possibly patched) vs X5
                                 * (proven-working X5 entry). Print only offsets where they
                                 * differ — locates ALL fields that vary between modes. */
                                {
                                    volatile uint32_t *x1 = (volatile uint32_t *)0x01E4CD54;
                                    volatile uint32_t *x5 = (volatile uint32_t *)0x01E4DBD4;
                                    int n_diff = 0;
                                    for (int i = 0; i < 0xE8 / 4; i++) {
                                        if (x1[i] != x5[i]) {
                                            WL("V_OV_249P_DIFF: +%02x  X1=%08x  X5=%08x",
                                               i * 4, (unsigned)x1[i], (unsigned)x5[i]);
                                            n_diff++;
                                            if (n_diff >= 30) break;  /* cap log spam */
                                        }
                                    }
                                    WL("V_OV_249P_DIFF_TOTAL: n_diff=%d (of 58 dwords in te2 entry)",
                                       n_diff);
                                }
                            }
                            /* v252 — EEKO stage 4 enable (11920/24) — falsified empiricky
                             * (same value all modes) ale telemetry zachovaná pro diag. */
                            {
                                extern volatile int __attribute__((weak)) v252_mode;
                                extern volatile int __attribute__((weak)) v252_writes;
                                extern volatile int __attribute__((weak)) v252_skips;
                                WL("V_OV_252_S: mode=%d writes=%d skips=%d  11920=%08x 11924=%08x",
                                   (int)WEAK_READ(v252_mode),
                                   (int)WEAK_READ(v252_writes),
                                   (int)WEAK_READ(v252_skips),
                                   (unsigned)shamem_read(0xC0F11920),
                                   (unsigned)shamem_read(0xC0F11924));
                            }
                            /* v253 — EEKO swap-pair flip / full 63-reg coherent override.
                             * mode 0=OFF 1=LOG 2=8reg-round2 3=FULL-63reg
                             * Live diag = post-write MMIO read of 4 swap pair regs. */
                            {
                                extern volatile int      __attribute__((weak)) v253_mode;
                                extern volatile int      __attribute__((weak)) v253_writes;
                                extern volatile int      __attribute__((weak)) v253_skips;
                                extern volatile uint32_t __attribute__((weak)) v253_live_118d0;
                                extern volatile uint32_t __attribute__((weak)) v253_live_118d4;
                                extern volatile uint32_t __attribute__((weak)) v253_live_1a000;
                                extern volatile uint32_t __attribute__((weak)) v253_live_1a004;
                                WL("V_OV_253_S: mode=%d writes=%d skips=%d  live{118D0=%08x 118D4=%08x 1A000=%08x 1A004=%08x}",
                                   (int)WEAK_READ(v253_mode),
                                   (int)WEAK_READ(v253_writes),
                                   (int)WEAK_READ(v253_skips),
                                   (unsigned)WEAK_READ(v253_live_118d0),
                                   (unsigned)WEAK_READ(v253_live_118d4),
                                   (unsigned)WEAK_READ(v253_live_1a000),
                                   (unsigned)WEAK_READ(v253_live_1a004));
                                /* Extended SIZE + dim block live snapshot (post-cycle) */
                                WL("V_OV_253_SIZE: 11394=%08x 1D04C=%08x 1D050=%08x 1D064=%08x",
                                   (unsigned)shamem_read(0xC0F11394),
                                   (unsigned)shamem_read(0xC0F1D04C),
                                   (unsigned)shamem_read(0xC0F1D050),
                                   (unsigned)shamem_read(0xC0F1D064));
                                /* Sample 6 cluster heads of 63-reg table → confirms FULL mode reaching MMIO */
                                WL("V_OV_253_FULL: 11008=%08x 111C4=%08x 11388=%08x 1D040=%08x 2C004=%08x 39000=%08x 3B000=%08x",
                                   (unsigned)shamem_read(0xC0F11008),
                                   (unsigned)shamem_read(0xC0F111C4),
                                   (unsigned)shamem_read(0xC0F11388),
                                   (unsigned)shamem_read(0xC0F1D040),
                                   (unsigned)shamem_read(0xC0F2C004),
                                   (unsigned)shamem_read(0xC0F39000),
                                   (unsigned)shamem_read(0xC0F3B000));
                            }
                            /* v251 — EEKO g_config @ 0x01E81A80 passive sampler.
                             * Per [[project-eeko-yuv-pipeline-writers-2026-05-21]]:
                             * dumps count + group A/B per channel pro každý seen dispsize.
                             * X5/X10 native = override candidate pro X1 v251 PATCH (Fáze B). */
                            WL("V_OV_251_S: ticks=%d captures=%d last_ds=%d raw_cnt_last=%d seen{x1=%d x5=%d x10=%d}",
                               (int)v251_ticks,
                               (int)v251_captures,
                               (int)v251_last_ds,
                               (int)v251_count_raw_last,
                               (int)v251_seen[0],
                               (int)v251_seen[1],
                               (int)v251_seen[2]);
                            {
                                static const char * const v251_names[V251_NUM_SLOTS] = { "X1", "X5", "X10" };
                                for (int s = 0; s < V251_NUM_SLOTS; s++) {
                                    if (!v251_seen[s]) {
                                        WL("V_OV_251_%s: not-seen", v251_names[s]);
                                        continue;
                                    }
                                    uint32_t cnt = v251_count[s];
                                    if (cnt > V251_MAX_CH) cnt = V251_MAX_CH;
                                    WL("V_OV_251_%s: count=%d", v251_names[s], (int)cnt);
                                    for (uint32_t i = 0; i < cnt; i++) {
                                        WL("V_OV_251_%s_C%d: A=%08x B=%08x",
                                           v251_names[s], (int)i,
                                           (unsigned)v251_groupA[s][i],
                                           (unsigned)v251_groupB[s][i]);
                                    }
                                    /* FULL g_config descriptor [0x00..0x1F0] = IPC payload region.
                                     * EEKO computes ALL stage V from this. Key: GC40/44=H/V,
                                     * GC158/15c=scaler-V src, GC1b8/1bc=SIZE-V src, GC170/174=margin.
                                     * Diff X1 vs X5 = the desqueeze seed. Per project_eeko_stage_v_dataflow_2026_06_01. */
                                    for (int row = 0; row < 16; row++) {
                                        int b = row * 8;
                                        WL("V_OV_251_%s_GC%02x: %08x %08x %08x %08x %08x %08x %08x %08x",
                                           v251_names[s], b * 4,
                                           (unsigned)v251_gcfg_full[s][b+0],
                                           (unsigned)(b+1<V251_GCFG_HDR_DW?v251_gcfg_full[s][b+1]:0),
                                           (unsigned)(b+2<V251_GCFG_HDR_DW?v251_gcfg_full[s][b+2]:0),
                                           (unsigned)(b+3<V251_GCFG_HDR_DW?v251_gcfg_full[s][b+3]:0),
                                           (unsigned)(b+4<V251_GCFG_HDR_DW?v251_gcfg_full[s][b+4]:0),
                                           (unsigned)(b+5<V251_GCFG_HDR_DW?v251_gcfg_full[s][b+5]:0),
                                           (unsigned)(b+6<V251_GCFG_HDR_DW?v251_gcfg_full[s][b+6]:0),
                                           (unsigned)(b+7<V251_GCFG_HDR_DW?v251_gcfg_full[s][b+7]:0));
                                    }
                                    /* Preview_Control computed OUTPUTS @0x01E81C70: SIZE-V@+0x24 (PC20 col1),
                                     * scaler-V@+0x30 (PC30 col0). Track g_config V seed iff EEKO recomputed. */
                                    for (int row = 0; row < 4; row++) {
                                        int b = row * 4;
                                        WL("V_OV_251_%s_PC%02x: %08x %08x %08x %08x",
                                           v251_names[s], b * 4,
                                           (unsigned)v251_pctrl[s][b+0],
                                           (unsigned)v251_pctrl[s][b+1],
                                           (unsigned)v251_pctrl[s][b+2],
                                           (unsigned)v251_pctrl[s][b+3]);
                                    }
                                    /* ratio table @0x01E4C284 (per-mode scaler n0/n4 @ rec+0x00/+0x04,
                                     * stride 0x38=14dw); confirm X1 runtime entry = 1:1 bypass. */
                                    WL("V_OV_251_%s_RAT: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x",
                                       v251_names[s],
                                       (unsigned)v251_ratio[s][0],(unsigned)v251_ratio[s][1],
                                       (unsigned)v251_ratio[s][2],(unsigned)v251_ratio[s][3],
                                       (unsigned)v251_ratio[s][4],(unsigned)v251_ratio[s][5],
                                       (unsigned)v251_ratio[s][6],(unsigned)v251_ratio[s][7],
                                       (unsigned)v251_ratio[s][8],(unsigned)v251_ratio[s][9]);
                                    /* State struct dump @ 0x01E8053C (fn_188b8 state =
                                     * v249 state2). Key offsets: mi1@+0x10, mi2@+0x14,
                                     * dyn@+0x90. Per [[project-eeko-swap-pair-full-chain-2026-05-22]]. */
                                    WL("V_OV_251_%s_STKEY: mi1=%08x mi2=%08x dyn90=%08x p2c=%08x",
                                       v251_names[s],
                                       (unsigned)v251_state[s][0x10/4],
                                       (unsigned)v251_state[s][0x14/4],
                                       (unsigned)v251_state[s][0x90/4],
                                       (unsigned)v251_state[s][0x2c/4]);
                                    /* Full dump 0..+0xA0 of state struct (40 dwords, 5 lines × 8 dwords) */
                                    for (int row = 0; row < 5; row++) {
                                        int b = row * 8;
                                        WL("V_OV_251_%s_ST%02x: %08x %08x %08x %08x %08x %08x %08x %08x",
                                           v251_names[s], b * 4,
                                           (unsigned)v251_state[s][b+0],
                                           (unsigned)v251_state[s][b+1],
                                           (unsigned)v251_state[s][b+2],
                                           (unsigned)v251_state[s][b+3],
                                           (unsigned)v251_state[s][b+4],
                                           (unsigned)v251_state[s][b+5],
                                           (unsigned)v251_state[s][b+6],
                                           (unsigned)v251_state[s][b+7]);
                                    }
                                    /* g_state2 @ 0x01E80390 (v249) — separate region */
                                    for (int row = 0; row < 5; row++) {
                                        int b = row * 8;
                                        WL("V_OV_251_%s_S2%02x: %08x %08x %08x %08x %08x %08x %08x %08x",
                                           v251_names[s], b * 4,
                                           (unsigned)v251_state2[s][b+0],
                                           (unsigned)v251_state2[s][b+1],
                                           (unsigned)v251_state2[s][b+2],
                                           (unsigned)v251_state2[s][b+3],
                                           (unsigned)v251_state2[s][b+4],
                                           (unsigned)v251_state2[s][b+5],
                                           (unsigned)v251_state2[s][b+6],
                                           (unsigned)v251_state2[s][b+7]);
                                    }
                                }
                            }
                            WL("V_OV_246_S: mode=%d hits=%d writes=%d skips=%d native_v=%08x mmio_pre=%08x install=%d caller=%08x",
                               (int)WEAK_READ(v246_mode),
                               (int)v246_hook_hits,
                               (int)v246_writes,
                               (int)v246_skips,
                               (unsigned)v246_native_v,
                               (unsigned)v246_mmio_pre,
                               (int)v246_install_ret,
                               (unsigned)v246_last_caller);
                            /* BUILD 3 — develop MAIN-V recon @0x00183FE0. Per
                             * dispsize: native main V (=job+0x44=OUT+0x04), full
                             * job geom block, crop_preset(enum)/index. Confirms
                             * OUT base==46690, main-V per X1/X5/X10, and whether
                             * crop_preset==17 holds at fire (BUILD 4 gate). */
                            WL("V_OV_B3_S: ir=%d hits=%d writes=%d arm=%d tgt=%d out=%08x caller=%08x",
                               (int)build3_install_ret,
                               (int)build3_hits,
                               (int)build3_writes,
                               (int)WEAK_READ(build3_arm),
                               (int)WEAK_READ(build3_target),
                               (unsigned)build3_out_base,
                               (unsigned)build3_last_caller);
                            for (int s = 0; s < 3; s++) {
                                WL("V_OV_B3_%d: ds=%d cp=%d cpi=%d V=%d(%08x) | g40=%08x g44=%08x g48=%08x g4c=%08x H=%08x out=%08x",
                                   s,
                                   (int)b3_ds[s],
                                   (int)b3_cp[s],
                                   (int)b3_cpi[s],
                                   (int)b3_seen[s], (unsigned)b3_seen[s],
                                   (unsigned)b3_geom[s][0],
                                   (unsigned)b3_geom[s][1],
                                   (unsigned)b3_geom[s][2],
                                   (unsigned)b3_geom[s][3],
                                   (unsigned)b3_geom[s][4],
                                   (unsigned)b3_geom[s][5]);
                            }
                            /* BUILD 4 — g_config V-source @ FUN_00510fb8 param_1.
                             * Confirm 44/114 high16=1280, 144/164/188 low16=1274
                             * (=g_config V-set), changing X1→X5(784/768). Validates
                             * the coherent patch target before arming. */
                            WL("V_OV_B4_S: ir=%d hits=%d writes=%d arm=%d tgt=%d p1=%08x",
                               (int)b4_install_ret, (int)b4_hits, (int)b4_writes,
                               (int)WEAK_READ(b4_arm), (int)WEAK_READ(b4_target),
                               (unsigned)b4_p1);
                            for (int s = 0; s < 3; s++) {
                                WL("V_OV_B4_%d: ds=%d 44=%08x 114=%08x 144=%08x 164=%08x 188=%08x | H40=%08x H15c=%08x",
                                   s, (int)b4_ds[s],
                                   (unsigned)b4_w[s][0], (unsigned)b4_w[s][1],
                                   (unsigned)b4_w[s][2], (unsigned)b4_w[s][3],
                                   (unsigned)b4_w[s][4], (unsigned)b4_w[s][5],
                                   (unsigned)b4_w[s][6]);
                            }
                            /* BUILD 24 — g_config ~1274 field SCAN (find the INPUT
                             * READ-EXTENT set: per-record +0x3c + +0x174/+0x178). Each
                             * pair = offset:value. The V-fields beyond +0x144/+0x164/+0x188
                             * are the missing input-window we must raise WITH +0x164. */
                            {
                                char sb[200]; int sp = 0; sb[0] = 0;
                                for (int i = 0; i < (int)b4_scan_n && i < 20; i++) {
                                    sp += snprintf(sb + sp, sizeof(sb) - sp, "%x=%08x ",
                                                   (unsigned)b4_scan_off[i], (unsigned)b4_scan_val[i]);
                                    if (sp > (int)sizeof(sb) - 20) break;
                                }
                                WL("V_OV_B4SCAN: n=%d | %s", (int)b4_scan_n, sb);
                            }
                            /* BUILD 77 — RSZ quad path status. w1 = payload word[1] native at
                             * last X1 hit (expect 1 unarmed / logs pre-flip value when armed).
                             * tbl = live EEKO entry1 {Hn,Hd,Vn,Vd} (native {1,1,1,1}).
                             * Verification chain (armed, post zoom-bounce): wkE=scaledV
                             * (0x01E81CA8, expect 637 @arm3), wk9=croppedV (0x01E81C94, =wkE
                             * here, crop margins 0), then shadow C0F1A00C V / C0F11394 hi16 /
                             * RSZ V enable C0F11114 + first coef word C0F11548. */
                            {
                                uint32_t rb = 0, r94 = 0, rA0C = 0, rEn = 0, rCf = 0;
                                uint32_t bp = MEM(0x01E02AD0);
                                if (bp >= 0x01000000 && bp < 0xC0000000) {
                                    uint32_t b = MEM(bp);
                                    if (b >= 0x01000000 && b < 0xC0000000) {
                                        rb   = MEM(b + 0x11394);
                                        rA0C = MEM(b + 0x1A00C);
                                        rEn  = MEM(b + 0x11114);
                                        rCf  = MEM(b + 0x11548);
                                    }
                                }
                                r94 = MEM(0x01E81C94);
                                WL("V_OV_RSZ: arm=%d app=%d rst=%d w1=%d st=%d | tbl=%d/%d %d/%d | wkE=%d wk9=%d | 11394=%08x 1A00C=%08x en=%08x cf=%08x",
                                   (int)WEAK_READ(rsz_arm), (int)rsz_applied, (int)rsz_restored,
                                   (int)rsz_w1_seen, (int)rsz_tbl_state,
                                   (int)rsz_tbl[0], (int)rsz_tbl[1], (int)rsz_tbl[2], (int)rsz_tbl[3],
                                   (int)MEM(0x01E81CA8), (int)r94,
                                   (unsigned)rb, (unsigned)rA0C, (unsigned)rEn, (unsigned)rCf);
                                /* BUILD 78 — hook event ring (chronological, oldest first) +
                                 * settled X1 snapshot. act: 1=flip+patch 2=restore 3=foreign
                                 * 4=X1 w1 already 0, 5=non-1x3 X1 tbl-guard. RSZP = state after
                                 * sitting >=2s in X1 (the settled armed truth, transition-free). */
                                {
                                    uint32_t n = rsz_ring_n;
                                    uint32_t cnt = (n > 8) ? 8 : n;
                                    for (uint32_t i = 0; i < cnt; i++) {
                                        uint32_t ri = (n - cnt + i) & 7;
                                        WL("V_OV_RSZR%d: ds=%d p0=%d w1=%d v164=%d act=%d",
                                           (int)i, (int)rsz_ring[ri][0], (int)rsz_ring[ri][1],
                                           (int)rsz_ring[ri][2], (int)rsz_ring[ri][3],
                                           (int)rsz_ring[ri][4]);
                                    }
                                    WL("V_OV_RSZP: seen=%d | g0=%d g1=%d wkE=%d wk9=%d | 11394=%08x 1A00C=%08x en=%08x cf=%08x",
                                       (int)rszp_seen,
                                       (int)rszp[0], (int)rszp[1], (int)rszp[2], (int)rszp[3],
                                       (unsigned)rszp[4], (unsigned)rszp[5],
                                       (unsigned)rszp[6], (unsigned)rszp[7]);
                                }
                                /* BUILD 90 — EEKO LV-S squeeze status. idx1/idx2 = active state
                                 * 0x01E8053C[0x10]/[0x14] (expect 1/4 in 1x3 X1), base=0x01E4CD54.
                                 * nat50/54 = captured native te[0x50]/[0x54] (expect 1/1). wr50/54 =
                                 * last written (arm2=16/32). ACC/AC8 = live C0F11ACC/AC8: if source
                                 * patch reached EEKO, ACC follows te (16/32 -> 0x00100020, AC8=0);
                                 * if ACC stays 0 = EEKO didn't read our tbl write (D-cache stale).
                                 * clob = restore count (unexpected disarms). */
                                WL("V_OV_SQ: arm=%d idx1=%d idx2=%d base=%08x | nat50=%d nat54=%d wr50=%d wr54=%d | appl=%d rest=%d patched=%d | ACC=%08x AC8=%08x",
                                   (int)WEAK_READ(eeko_sq_arm),
                                   (int)sq_idx1, (int)sq_idx2, (unsigned)sq_base,
                                   (int)sq_nat50, (int)sq_nat54, (int)sq_wr50, (int)sq_wr54,
                                   (int)sq_applied, (int)sq_restored, (int)sq_patched,
                                   (unsigned)sq_acc_live, (unsigned)sq_ac8_live);
                                /* BUILD 79 — SSDEV selector recon. Per captured slot:
                                 * selector struct fields p2[0..9] (p2[3]=primary decision,
                                 * p2[1]/[2]/[4]/[5]=sub) + ds at capture + the picked record
                                 * idx read live from the handle (h[0x83]=margin idx, h[0x84]=
                                 * class, h[0x85]=phase, h[2]=record idx). Compare 1x3 X1 slot
                                 * vs 1080p LV (preset OFF) slot -> which p2 field flips rec1->rec4. */
                                WL("V_OV_SEL_S: ir=%d hits=%d | arm=%d applied=%d pre_p1=%d",
                                   (int)sel_install_ret, (int)sel_hits,
                                   (int)WEAK_READ(sel_arm), (int)sel_applied, (int)sel_last_p1_pre);
                                /* BUILD 81 — rec4 read-window raise status. seen_p0=last b4
                                 * payload record idx (4=rec4 active), seen_rwin=+0x46 read-V
                                 * seen on rec4 pre-raise (native 1280), tgt=written target. */
                                WL("V_OV_RW: arm=%d applied=%d tgt=%d | seen_p0=%d seen_rwin=%d",
                                   (int)WEAK_READ(rw_arm), (int)rw_applied, (int)rw_tgt,
                                   (int)rw_seen_p0, (int)rw_seen_rwin);
                                /* BUILD 85 — SSLT producer live-probe status. nat_re/out = native
                                 * SSLT +0x28 read-extent / +0x1c V-out (X1 crop: re=0 out=1280).
                                 * wr = values written when armed. */
                                /* BUILD 89 — 2:1 bin proof status: were 08030/024/038 written via
                                 * engio (hits>0)? nat/new 08030 = 3514->1757 if applied. */
                                WL("V_OV_BIN: arm=%d applied=%d | hits 30=%d 24=%d 38=%d | nat30=%08x new30=%08x",
                                   (int)WEAK_READ(bin_arm), (int)bin_applied,
                                   (int)bin_hits30, (int)bin_hits24, (int)bin_hits38,
                                   (unsigned)bin_nat30, (unsigned)bin_new30);
                                /* BUILD 86 — generic poker status: addr, native, live (=val if held). */
                                WL("V_OV_POKE: arm=%d base=%d off=0x%x val=%d | addr=%08x native=%d live=%d count=%d",
                                   (int)WEAK_READ(poke_arm), (int)WEAK_READ(poke_base),
                                   (unsigned)((uint32_t)WEAK_READ(poke_off) & 0x1FF), (int)WEAK_READ(poke_val),
                                   (unsigned)poke_addr_last, (int)poke_native, (int)poke_live, (int)poke_count);
                                WL("V_OV_SSLTP: ir=%d hits=%d applied=%d | nat re(+28)=%d out(+1c)=%d | wr re=%d out=%d | arm=%d outv=%d",
                                   (int)sslt_install_ret, (int)sslt_hits, (int)sslt_applied,
                                   (int)sslt_nat_re, (int)sslt_nat_out,
                                   (int)sslt_wr_re, (int)sslt_wr_out,
                                   (int)WEAK_READ(sslt_re_arm), (int)WEAK_READ(sslt_out_v));
                                /* BUILD 85 — V-CASCADE: row-count V at each pipeline stage IN ORDER
                                 * so the crop (2340->1280 drop) is visible in one line. RAM structs
                                 * direct; MMIO via EEKO shadow (0x01E02AD0 deref). */
                                {
                                    uint32_t shb = 0, bp = MEM(0x01E02AD0);
                                    if (bp >= 0x01000000 && bp < 0xC0000000) {
                                        uint32_t b = MEM(bp);
                                        if (b >= 0x01000000 && b < 0xC0000000) shb = b;
                                    }
                                    (void)shb;
                                    /* B88 — upstream via shamem_read (MARV/sensor regs not in EEKO
                                     * shadow -> B87 read 0). Full sensor-to-LCD V cascade so the
                                     * 2340->1274 drop stage is visible. */
                                    uint32_t s08_30 = shamem_read(0xC0F08030);   /* sensor read (full=~3514/2 or 2340) */
                                    uint32_t s08_84 = shamem_read(0xC0F08184);   /* Hiv window (crop ~1317) */
                                    uint32_t s08_08 = shamem_read(0xC0F08008);   /* MARV size */
                                    uint32_t sz11 = shamem_read(0xC0F11394);
                                    uint32_t a00c = shamem_read(0xC0F1A00C);
                                    uint32_t sslt_re  = MEM(0x000567c8 + 0x28) & 0xFFFF;
                                    uint32_t sslt_out = MEM(0x000567c8 + 0x1c) & 0xFFFF;
                                    uint32_t g164 = MEM(0x01E81A80 + 0x164) & 0xFFFF;
                                    WL("V_CASCADE: 08030=%08x Hiv(08184)=%08x MARV(08008)=%08x | SSLT rdext(+28)=%d out(+1c)=%d | gcfg164=%d 1A00C=%08x EEKO(11394)=%08x",
                                       (unsigned)s08_30, (unsigned)s08_84, (unsigned)s08_08,
                                       (int)sslt_re, (int)sslt_out,
                                       (int)g164, (unsigned)a00c, (unsigned)sz11);
                                }
                                /* BUILD 87 — FULL SSLT struct (0x567c8, 71 dw) + staged geom
                                 * (0x56910, 23 dw) raw hex. Dump in X5 (has read-extent 2436) AND
                                 * X1 (crop) -> diff to pinpoint the read-extent field offset exactly,
                                 * no more blind poking. */
                                for (int r = 0; r < 72; r += 8) {
                                    WL("V_SSLTFULL_%02x: %08x %08x %08x %08x %08x %08x %08x %08x",
                                       r * 4,
                                       (unsigned)MEM(0x000567c8 + (r+0)*4), (unsigned)MEM(0x000567c8 + (r+1)*4),
                                       (unsigned)MEM(0x000567c8 + (r+2)*4), (unsigned)MEM(0x000567c8 + (r+3)*4),
                                       (unsigned)MEM(0x000567c8 + (r+4)*4), (unsigned)MEM(0x000567c8 + (r+5)*4),
                                       (unsigned)MEM(0x000567c8 + (r+6)*4), (unsigned)MEM(0x000567c8 + (r+7)*4));
                                }
                                for (int r = 0; r < 24; r += 8) {
                                    WL("V_STAGED_%02x: %08x %08x %08x %08x %08x %08x %08x %08x",
                                       r * 4,
                                       (unsigned)MEM(0x00056910 + (r+0)*4), (unsigned)MEM(0x00056910 + (r+1)*4),
                                       (unsigned)MEM(0x00056910 + (r+2)*4), (unsigned)MEM(0x00056910 + (r+3)*4),
                                       (unsigned)MEM(0x00056910 + (r+4)*4), (unsigned)MEM(0x00056910 + (r+5)*4),
                                       (unsigned)MEM(0x00056910 + (r+6)*4), (unsigned)MEM(0x00056910 + (r+7)*4));
                                }
                                /* BUILD 92 (2026-07-29) — V_PREPRO FIXED. B91 used
                                 * mem[0x2D0F8] which is NULL at idle -> sel=0, no deref (dead
                                 * per pt0001_004/006/007_R). Correct LIVE source: SetPrepro/
                                 * StartPrepro use RAM globals *(0xFF491544)=0x00032570 (active
                                 * prepro descriptor ptr) and *(0xFF491A64)=0x00032644 (Hiv
                                 * engine). Walk root -> deref -> engio (addr=val) pair-lists =
                                 * per-mode source. Also dump sensor read-mode timing (C0F06xxx)
                                 * to settle record-safe: photo LV full-FOV @3514 = full-res +
                                 * downstream downsample (safe) vs line-skip (destructive)?
                                 * Diff 1x3 vs mv1080 vs photo LV. PASSIVE reads only. */
                                {
                                    uint32_t pp_desc = MEM(0x00032570);
                                    uint32_t pp_heng = MEM(0x00032644);
                                    WL("V92_PREPRO_G: desc(32570)=%08x heng(32644)=%08x",
                                       (unsigned)pp_desc, (unsigned)pp_heng);
                                    uint32_t roots[2] = { pp_desc, pp_heng };
                                    for (int ri = 0; ri < 2; ri++) {
                                        uint32_t root = roots[ri];
                                        if (root < 0x1000 || root >= 0x40000000) continue;
                                        for (int r = 0; r < 24; r += 8) {
                                            WL("V92_R%d_%02x: %08x %08x %08x %08x %08x %08x %08x %08x",
                                               ri, (unsigned)(r*4),
                                               (unsigned)MEM(root+(r+0)*4), (unsigned)MEM(root+(r+1)*4),
                                               (unsigned)MEM(root+(r+2)*4), (unsigned)MEM(root+(r+3)*4),
                                               (unsigned)MEM(root+(r+4)*4), (unsigned)MEM(root+(r+5)*4),
                                               (unsigned)MEM(root+(r+6)*4), (unsigned)MEM(root+(r+7)*4));
                                        }
                                        /* deref each RAM ptr; if target[0]=C0Fxxxxx -> engio
                                         * (addr=val) pair-list until 0xFFFFFFFF, else first 8 dw. */
                                        for (int i = 0; i < 24; i++) {
                                            uint32_t p = MEM(root + i*4);
                                            if (p < 0x1000 || p >= 0x40000000 || (p & 3)) continue;
                                            if ((MEM(p) & 0xFFF00000) == 0xC0F00000) {
                                                for (int q = 0; q < 42; q += 3) {
                                                    uint32_t a0 = MEM(p+q*8),     v0 = MEM(p+q*8+4);
                                                    uint32_t a1 = MEM(p+(q+1)*8), v1 = MEM(p+(q+1)*8+4);
                                                    uint32_t a2 = MEM(p+(q+2)*8), v2 = MEM(p+(q+2)*8+4);
                                                    WL("V92_P%d_%02d_%02d: %08x=%08x %08x=%08x %08x=%08x",
                                                       ri, i, q, (unsigned)a0,(unsigned)v0,
                                                       (unsigned)a1,(unsigned)v1,(unsigned)a2,(unsigned)v2);
                                                    if (a0==0xFFFFFFFF||a1==0xFFFFFFFF||a2==0xFFFFFFFF) break;
                                                }
                                            } else {
                                                WL("V92_D%d_%02d: %08x %08x %08x %08x %08x %08x %08x %08x",
                                                   ri, i,
                                                   (unsigned)MEM(p+0),(unsigned)MEM(p+4),(unsigned)MEM(p+8),(unsigned)MEM(p+12),
                                                   (unsigned)MEM(p+16),(unsigned)MEM(p+20),(unsigned)MEM(p+24),(unsigned)MEM(p+28));
                                            }
                                        }
                                    }
                                    /* sensor read-mode timing: photo LV vs 1x3 at SAME C0F08030
                                     * -> if line-time/V-total differ, photo uses skip (destructive). */
                                    WL("V92_SENSOR: 06008=%08x 0600C=%08x 06010=%08x 06014=%08x 06084=%08x 06088=%08x 0608C=%08x | 08030=%08x 08184=%08x 08024=%08x",
                                       (unsigned)shamem_read(0xC0F06008), (unsigned)shamem_read(0xC0F0600C),
                                       (unsigned)shamem_read(0xC0F06010), (unsigned)shamem_read(0xC0F06014),
                                       (unsigned)shamem_read(0xC0F06084), (unsigned)shamem_read(0xC0F06088),
                                       (unsigned)shamem_read(0xC0F0608C),
                                       (unsigned)shamem_read(0xC0F08030), (unsigned)shamem_read(0xC0F08184),
                                       (unsigned)shamem_read(0xC0F08024));
                                }
                                /* BUILD 82 — coherent decimation OUTPUT-window half status.
                                 * dda=dev_dec_arm (3=full set: C0F13068 count + CH19 read + this
                                 * output V-set all ~1170). applied=output V-set writes, tgt=1170. */
                                WL("V_OV_DEC: dda=%d rec4_rwin_applied=%d tgt=%d | (B83: rec4 output + CH19/count input; V_OV_DEVCNT/CH19/SEL)",
                                   (int)WEAK_READ(dev_dec_arm), (int)dec_vset_applied, (int)dec_vset_tgt);
                                for (int s = 0; s < SEL_NSLOT; s++) {
                                    if (!sel_seen[s]) continue;
                                    uint32_t hh = sel_handle[s];
                                    uint32_t idx = 0, marg = 0, cls = 0, ph = 0;
                                    if (hh >= 0x1000 && hh < 0x40000000) {
                                        idx  = MEM(hh + 0x08);      /* handle[2] = record idx */
                                        marg = MEM(hh + 0x83*4);    /* margin-table idx */
                                        cls  = MEM(hh + 0x84*4);    /* class */
                                        ph   = MEM(hh + 0x85*4);    /* phase (0 after selector) */
                                    }
                                    WL("V_OV_SEL%d: ds=%d | p2: 0=%x 1=%x 2=%x 3=%x 4=%x 5=%x 6=%x 7=%x 8=%x 9=%x | recIdx=%d marg=%d cls=%d ph=%d",
                                       s, (int)sel_ds[s],
                                       (unsigned)sel_p2[s][0], (unsigned)sel_p2[s][1],
                                       (unsigned)sel_p2[s][2], (unsigned)sel_p2[s][3],
                                       (unsigned)sel_p2[s][4], (unsigned)sel_p2[s][5],
                                       (unsigned)sel_p2[s][6], (unsigned)sel_p2[s][7],
                                       (unsigned)sel_p2[s][8], (unsigned)sel_p2[s][9],
                                       (int)idx, (int)marg, (int)cls, (int)ph);
                                }
                            }
                            /* VERIFY id=73 — B8 (FUN_00511358) 0x2ec EEKO-payload +0x180 recon.
                             * nrom/nram = calls by class (RAM = flushed = live payload). For each
                             * dispsize: ROM-block ptr+w180 (expect const, 0xFF9xxxxx) vs RAM-block
                             * ptr+w180 (0x0xxxxxxx, the live EEKO payload). DECISIVE = does the X1
                             * RAM-block +0x180..+0x2ec scan carry per-mode dims (1274/2339/784)?
                             * If yes -> hook FUN_00511358 (patch +0x180 pre-flush) is the ICU lever. */
                            WL("V_OV_B8: ir=%d hits=%d nrom=%d nram=%d p1=%08x",
                               (int)b8_install_ret, (int)b8_hits,
                               (int)b8_nrom, (int)b8_nram, (unsigned)b8_p1);
                            for (int s = 0; s < 3; s++) {
                                WL("V_OV_B8_ROM%d: ds=%d ptr=%08x | %08x %08x %08x %08x %08x %08x %08x %08x",
                                   s, (int)b8_ds[s], (unsigned)b8_ptr[s][0],
                                   (unsigned)b8_w180[s][0][0], (unsigned)b8_w180[s][0][1],
                                   (unsigned)b8_w180[s][0][2], (unsigned)b8_w180[s][0][3],
                                   (unsigned)b8_w180[s][0][4], (unsigned)b8_w180[s][0][5],
                                   (unsigned)b8_w180[s][0][6], (unsigned)b8_w180[s][0][7]);
                                WL("V_OV_B8_RAM%d: ds=%d ptr=%08x | %08x %08x %08x %08x %08x %08x %08x %08x",
                                   s, (int)b8_ds[s], (unsigned)b8_ptr[s][1],
                                   (unsigned)b8_w180[s][1][0], (unsigned)b8_w180[s][1][1],
                                   (unsigned)b8_w180[s][1][2], (unsigned)b8_w180[s][1][3],
                                   (unsigned)b8_w180[s][1][4], (unsigned)b8_w180[s][1][5],
                                   (unsigned)b8_w180[s][1][6], (unsigned)b8_w180[s][1][7]);
                                /* id=75: per-mode V-set from LOW half [0..0x188]. Compare X1/X5/X10
                                 * -> if these differ per zoom, this is the live per-mode geometry. */
                                WL("V_OV_B8VSET%d: ds=%d | 68=%08x 6c=%08x 70=%08x 74=%08x 78=%08x 98=%08x",
                                   s, (int)b8_ds[s],
                                   (unsigned)b8_vset[s][0], (unsigned)b8_vset[s][1],
                                   (unsigned)b8_vset[s][2], (unsigned)b8_vset[s][3],
                                   (unsigned)b8_vset[s][4], (unsigned)b8_vset[s][5]);
                            }
                            {
                                char sb8[420]; int sp8 = 0; sb8[0] = 0;
                                for (int i = 0; i < (int)b8_sn && i < 32; i++) {
                                    sp8 += snprintf(sb8 + sp8, sizeof(sb8) - sp8, "%x=%08x ",
                                                    (unsigned)b8_soff[i], (unsigned)b8_sval[i]);
                                    if (sp8 > (int)sizeof(sb8) - 20) break;
                                }
                                WL("V_OV_B8SCAN: n=%d | %s", (int)b8_sn, sb8);
                            }
                            /* BUILD 6 — vBUF buffer-redirect recon (component #1).
                             * Confirm BOTH allocator hooks install (r_ir/w_ir=0, not
                             * cache-collision) + fire (calls>0) + see the type-0xd
                             * YUV alloc (hit4ee>0). Unlocks buffer→Ext1 for V raise. */
                            WL("V_OV_VBUF: r_ir=%d calls=%d hit4ee=%d redir=%d last_base=%08x preset=%d | w_ir=%d w_hit=%d w_redir=%d arm=%d",
                               (int)vbuf_install_ret, (int)vbuf_calls, (int)vbuf_hit_4ee,
                               (int)vbuf_redir, (unsigned)vbuf_last_base, (int)vbuf_last_preset,
                               (int)vbuf_w_install_ret, (int)vbuf_w_hit, (int)vbuf_w_redir,
                               (int)WEAK_READ(vbuf_arm));
                            /* BUILD 9 — EekoYuvToVram state recon (producer/completion).
                             * state ptr @ DAT_00693948=0x00693948; FUN_00693998 dispatcher:
                             * +0x54 = completion TARGET (rows EEKO waits for), +0x74 =
                             * segment COUNT, +0x7c = accum, +0x70 = seg table, +0x48 = EDMAC.
                             * Does the target follow g_config V (raised) or stay native 1274
                             * (= producer wall)? Pure read. */
                            {
                                /* BUILD 12 — print vsync-SAMPLED YTV (live state @0xFF693948 ptr
                                 * is zeroed between conversions; ytv_* statics hold last non-zero
                                 * captured during an active conversion). tgt54 in decimal to
                                 * compare vs native 1274/preview-V directly. */
                                /* BUILD 56 — develop-IN param_1 descriptor (FUN_00491720) fields per ds.
                                 * f8=height(param_1[8]), f9=offset, fc=0x41 buf, a7/a8/a9/aa=VRAM_ClearVramPath
                                 * guards (a9 should=0x26, aa=0x10000 on NORMAL branch), 13..1c=SSLT geom. */
                                for (int _s = 0; _s < 3; _s++) {
                                    WL("V_OV_PP%d: ds=%d ir=%d hits=%d | f8=%d f9=%d fc=%08x | a7=%08x a8=%08x a9=%08x aa=%08x",
                                       _s, (int)b6_ds[_s], (int)b6_install_ret, (int)b6_hits,
                                       (int)b6_fld[_s][0], (int)b6_fld[_s][1], (unsigned)b6_fld[_s][2],
                                       (unsigned)b6_fld[_s][13], (unsigned)b6_fld[_s][14], (unsigned)b6_fld[_s][15], (unsigned)b6_fld[_s][16]);
                                    WL("V_OV_PP%d_S: 13..1c: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x", _s,
                                       (unsigned)b6_fld[_s][3],(unsigned)b6_fld[_s][4],(unsigned)b6_fld[_s][5],(unsigned)b6_fld[_s][6],(unsigned)b6_fld[_s][7],
                                       (unsigned)b6_fld[_s][8],(unsigned)b6_fld[_s][9],(unsigned)b6_fld[_s][10],(unsigned)b6_fld[_s][11],(unsigned)b6_fld[_s][12]);
                                }
                                WL("V_OV_CH19: arm=%d sub=%d seen=%d gate_ok=%d applied=%d | LAST src=%08x cpc=%08x yb=%d o1b=%08x | MAXyb=%d src=%08x cpc=%08x | new_yb=%d new_o1b=%08x",
                                   (int)WEAK_READ(ch19_arm), (int)WEAK_READ(ch19_yb_sub),
                                   (int)ch19_seen, (int)ch19_gate_ok, (int)ch19_applied,
                                   (unsigned)ch19_src, (unsigned)ch19_caller_pc,
                                   (int)ch19_base_yb, (unsigned)ch19_base_off1b,
                                   (int)ch19_max_yb, (unsigned)ch19_max_src, (unsigned)ch19_max_cpc,
                                   (int)ch19_new_yb, (unsigned)ch19_new_off1b);
                                /* BUILD 62 — CH19 mirror: c13seen = C0F13068 value CH19 mirrored (coherent proof) */
                                WL("V_OV_CH19M: ddarm=%d | ch19_c13seen=%08x (mirror src) -> ch19_new_yb=%d",
                                   (int)WEAK_READ(dev_dec_arm), (unsigned)ch19_c13seen, (int)ch19_new_yb);
                                /* BUILD 61 — engio C0F13068 develop-count: ir/total(rate)/seen/maxhi(=count ~2339)/patched/last/new */
                                WL("V_OV_DEVCNT: arm=%d sub=%d ir=%d engio_total=%d | c13068 seen=%d maxhi=%d patched=%d | last=%08x new=%08x",
                                   (int)WEAK_READ(dev_dec_arm), (int)WEAK_READ(dev_dec_sub),
                                   (int)engio_install_ret, (int)engio_total,
                                   (int)c13068_seen, (int)c13068_maxhi, (int)c13068_patched,
                                   (unsigned)c13068_last, (unsigned)c13068_new);
                                /* B769 — EngDrvBits/Outs forensics: per target 13068/26910/26918 */
                                WL("V769_HDR: irB=%d irVRZ=%d totB=%d totVRZ=%d",
                                   (int)engb_install_ret, (int)vrz_install_ret,
                                   (int)engb_total, (int)vrz_hits);
                                WL("V771_ELST: ir=%d calls=%d pmax=%d | 13068 seen=%d sub=%d | 184 seen=%d sub=%d",
                                   (int)elst_install_ret, (int)elst_calls, (int)elst_pairs_max,
                                   (int)elst_seen13, (int)elst_sub13,
                                   (int)elst_seen184, (int)elst_sub184);
                                WL("V772_CAP: %08x=%08x %08x=%08x %08x=%08x %08x=%08x | %08x=%08x %08x=%08x %08x=%08x %08x=%08x",
                                   elst_cap[0],elst_cap[1],elst_cap[2],elst_cap[3],
                                   elst_cap[4],elst_cap[5],elst_cap[6],elst_cap[7],
                                   elst_cap[8],elst_cap[9],elst_cap[10],elst_cap[11],
                                   elst_cap[12],elst_cap[13],elst_cap[14],elst_cap[15]);
                                for (int _t = 0; _t < 3; _t++) {
                                    WL("V769_T%d: reg=%08x | Bits n=%d mask=%08x val=%08x lr=%08x | Outs n=%d val=%08x start=%08x cnt=%d lr=%08x",
                                       _t, engf_targets[_t],
                                       (int)eb_hits[_t], eb_mask[_t], eb_val[_t], eb_lr[_t],
                                       (int)eo_hits[_t], eo_val[_t], eo_start[_t],
                                       (int)eo_cnt[_t], eo_lr[_t]);
                                }
                                /* BUILD 64 — develop source-window Y-shift: native Y-start(D0/D4)/Y-end(DC) + shift state */
                                WL("V_OV_WIN: yoff=%d seen=%d applied=%d | D0n=%d D4n=%d DCn=%d (native hi16: Y-start/start/Y-end)",
                                   (int)WEAK_READ(win_yoff), (int)win_seen, (int)win_applied,
                                   (int)win_d0n, (int)win_d4n, (int)win_dcn);
                                /* BUILD 66 — LESRSZ builder hook: ir(0=installed)/hits(fires from ROM?)/per-unit
                                 * native den/num (num==den = bypass bug confirmed; HD/LV expected per-mode) +
                                 * in-dims p7 (U1: V-in 2339 full FOV vs 1317 clamped) + patched/substituted pair. */
                                WL("V_OV_LESRSZ: arm=%d ir=%d hits=%d patched=%d nd=%d nn=%d | HD n=%d ds=%d den=%d num=%d | LV n=%d ds=%d den=%d num=%d | U2 n=%d den=%d num=%d | U3 n=%d den=%d num=%d | Uo n=%d cpc=%08x",
                                   (int)WEAK_READ(lesrsz_arm), (int)lesrsz_install_ret, (int)lesrsz_hits,
                                   (int)lesz_patched, (int)lesz_nden, (int)lesz_nnum,
                                   (int)lesz_cnt[0], (int)lesz_ds[0], (int)lesz_den[0], (int)lesz_num[0],
                                   (int)lesz_cnt[1], (int)lesz_ds[1], (int)lesz_den[1], (int)lesz_num[1],
                                   (int)lesz_cnt[2], (int)lesz_den[2], (int)lesz_num[2],
                                   (int)lesz_cnt[3], (int)lesz_den[3], (int)lesz_num[3],
                                   (int)lesz_cnt[4], (unsigned)lesz_cpc_other);
                                WL("V_OV_LESRSZ_IN: HD p7: %d %d %d %d %d %d | LV p7: %d %d %d %d %d %d",
                                   (int)lesz_in[0][0], (int)lesz_in[0][1], (int)lesz_in[0][2],
                                   (int)lesz_in[0][3], (int)lesz_in[0][4], (int)lesz_in[0][5],
                                   (int)lesz_in[1][0], (int)lesz_in[1][1], (int)lesz_in[1][2],
                                   (int)lesz_in[1][3], (int)lesz_in[1][4], (int)lesz_in[1][5]);
                                /* BUILD 67 — direct-poke diag: applied/restored/wrote + clobber rate (clob vs
                                 * vsync = U2 answer) + live AC8/ACC/AD0 now + ICU single-write counter. */
                                WL("V_OV_LESRSZ2: arm=%d appliedarm=%d applied=%d restored=%d streak=%d | nat ac8=%08x acc=%08x ad0=%08x | wrote acc=%08x ad0=%08x",
                                   (int)WEAK_READ(lesrsz_arm), (int)lesz_pk_arm_applied,
                                   (int)lesz_pk_applied, (int)lesz_pk_restored, (int)lesz_pk_x1streak,
                                   (unsigned)lesz_pk_nat_ac8, (unsigned)lesz_pk_nat_acc, (unsigned)lesz_pk_nat_ad0,
                                   (unsigned)lesz_pk_wrote_acc, (unsigned)lesz_pk_wrote_ad0);
                                WL("V_OV_LESRSZ3: clob=%d val=%08x acc=%08x | LIVE ac8=%08x acc=%08x ad0=%08x | icu_rsz n=%d last r=%08x v=%08x",
                                   (int)lesz_pk_clob, (unsigned)lesz_pk_clob_val, (unsigned)lesz_pk_clob_acc,
                                   (unsigned)MEM(0xC0F11AC8), (unsigned)MEM(0xC0F11ACC), (unsigned)MEM(0xC0F11AD0),
                                   (int)icu_rsz_seen, (unsigned)icu_rsz_last_reg, (unsigned)icu_rsz_last_val);
                                /* BUILD 69 — full-set override engine: seen/applied/master + per-reg native+offset.
                                 * Coherence proof: arm 2/3 keep preview normal => whole-set re-assert holds. */
                                WL("V_OV_FULLSET: arm=%d seen=%d/%d applied=%d master_V=%d tgt=%d guard=%d",
                                   (int)WEAK_READ(ov_arm), (int)ov_seen_cnt, (int)OV_N, (int)ov_appl_cnt,
                                   (int)ov_master_v, (int)WEAK_READ(ov_target_v), (int)ov_freeze_guard);
                                for (int _i = 0; _i < OV_N; _i++) {
                                    int off = ov_master_v ? ((int)ov_nat_hi[_i] - (int)ov_master_v) : 0;
                                    WL("V_OV_FS%d: reg=%08x seen=%d nat=%08x hi=%d off=%+d",
                                       _i, (unsigned)ov_set[_i], (int)ov_seen[_i],
                                       (unsigned)ov_nat[_i], (int)ov_nat_hi[_i], off);
                                }
                                WL("V_OV_BUILD: id=777 b4w=%d b4arm=%d cpIdx=%d tgt=%d | C0F11394=%08x | LIVE164=%08x | b7_hits=%d",
                                   (int)b4_writes,
                                   (int)WEAK_READ(b4_arm), (int)WEAK_READ(crop_preset_index), (int)WEAK_READ(b4_target),
                                   (unsigned)MEM(0xC0F11394), (unsigned)MEM(0x01E81BE4),
                                   (int)b7_hits);
                                /* BUILD 49 — FUN_008e37b8 Thumb ROM hook diag.
                                 * e37inst=menu(1=plant), e37p=ROM-patched, e37ret=3x patch_memory rc
                                 * (0x000000=all OK; nonzero byte=patch_memory error/sanity-fail),
                                 * fires=trampoline ran (asm OK if >0 & no freeze), wr=g_config patched,
                                 * tramp=trampoline addr. g164/g188/g44 = LIVE g_config values. */
                                WL("V_OV_E37: id=50 inst=%d p=%d ret=%08x fires=%d wr=%d tramp=%08x | g144=%08x g164=%08x g188=%08x g44=%08x g178=%08x",
                                   (int)((&e37_install)?WEAK_READ(e37_install):-9), (int)e37_patched, (unsigned)e37_ret,
                                   (int)e37_fires, (int)e37_writes, (unsigned)e37_tramp_addr,
                                   (unsigned)MEM(0x01E81A80+0x144), (unsigned)MEM(0x01E81A80+0x164),
                                   (unsigned)MEM(0x01E81A80+0x188), (unsigned)MEM(0x01E81A80+0x44),
                                   (unsigned)MEM(0x01E81A80+0x178));
                            }
                            /* BUILD 43 (2026-06-04) — VERIFIED complete display read-window recon.
                             * Opus 11-agent fresh decompose + Ghidra-verify (EekoSsrawToYuvLvPath
                             * Core.c): FUN_008e37b8 @0xFF8E37B8 memcpy's param_1 (0x1f0) into
                             * g_config @0x01E81A80 then in ONE pass recomputes display window,
                             * output EDMAC line-count (+0x164) AND the source READ-WINDOW
                             * (+0x42/+0x46/+0x174/+0x178). The old display "V-set" {+0x144/+0x164/
                             * +0x188} was INCOMPLETE — missing the read-window fields that MUST
                             * scale with V or the converter waits for lines that never arrive =
                             * err70 hang (= some past "err70" were THIS, not the producer). Dump
                             * the full field set per mode (ds=lv_dispsize) to learn native values
                             * + their delta vs +0x164, BEFORE arming a complete-payload raise.
                             * PURE PASSIVE read of the live working copy (zero risk, no hook).
                             * G=0x01E81A80: +0x04=ratio-gate(!=0 X1) +0x08=resample-gate
                             * +0x28=rec-count | +0x40(lo)/+0x42(hi),+0x44(lo)/+0x46(hi)=read-win
                             * | +0x144=Vtwin +0x15c=Hpartner(KEEP native) +0x164=Vout
                             * +0x168/+0x16c=0-invariants | +0x174/+0x178=read-win
                             * +0x184/+0x188=compositor window. */
                            {
                                uint32_t G = 0x01E81A80;
                                WL("V_OV_RWA: ds=%d | g04=%08x g08=%08x g28=%08x | g40=%08x g44=%08x",
                                   (int)lv_dispsize, (unsigned)MEM(G+0x04), (unsigned)MEM(G+0x08),
                                   (unsigned)MEM(G+0x28), (unsigned)MEM(G+0x40), (unsigned)MEM(G+0x44));
                                WL("V_OV_RWB: ds=%d | g144=%08x g15c=%08x g164=%08x g168=%08x g16c=%08x | g174=%08x g178=%08x g184=%08x g188=%08x",
                                   (int)lv_dispsize, (unsigned)MEM(G+0x144), (unsigned)MEM(G+0x15c),
                                   (unsigned)MEM(G+0x164), (unsigned)MEM(G+0x168), (unsigned)MEM(G+0x16c),
                                   (unsigned)MEM(G+0x174), (unsigned)MEM(G+0x178),
                                   (unsigned)MEM(G+0x184), (unsigned)MEM(G+0x188));
                                /* BUILD 71 (2026-06-10) — COMPOSITOR descriptor recon
                                 * (passive). Ghidra FUN_008e34d2 (live 1x3 compositor, EEKO
                                 * twin; emits C0F3B window): the visible-band geometry is built
                                 * from this g_config region, NOT reachable via ICU engio (B70:
                                 * EEKO compositor does NOT follow the develop-side set; v127c/
                                 * v140/v165 proved C0F3B direct/engio DEAD). g_config-source is
                                 * the only path. Field map from decompile (param_1 = G):
                                 *   iVar5 = base + g[+0x1b0]*2 + 4  -> +0x1b0 = VERT POSITION
                                 *           (band-select Y-offset, the C0F383Dx analog) <== KEY
                                 *   +0x1b4==0 ? src=(+0x1c0 * +0x1bc), v=+0x1c4
                                 *             : src=iVar5,            v=+0x184   (gate flag)
                                 *   +0x1b8==0 ? h=+0x1d0, w=+0x1cc
                                 *             : h=+0x188(=black-bar V), w=g[+0xc-of-DAT] (gate)
                                 *   +0x1c8/+0x1d4 = +1 increment flags
                                 *   +0x194/+0x19c/+0x1a4/+0x1aa = window-param ptrs into builder
                                 *     FUN_008d2940 (Y-origin may resolve HERE, not +0x1b0).
                                 * Per-mode (ds=lv_dispsize X1/X5/X10) delta identifies which
                                 * field carries the crop offset = the true band-select lever. */
                                WL("V_OV_COMP: ds=%d | g1b0=%08x g1b4=%08x g1b8=%08x | g1bc=%08x g1c0=%08x g1c4=%08x g1c8=%08x | g1cc=%08x g1d0=%08x g1d4=%08x",
                                   (int)lv_dispsize, (unsigned)MEM(G+0x1b0), (unsigned)MEM(G+0x1b4),
                                   (unsigned)MEM(G+0x1b8), (unsigned)MEM(G+0x1bc), (unsigned)MEM(G+0x1c0),
                                   (unsigned)MEM(G+0x1c4), (unsigned)MEM(G+0x1c8), (unsigned)MEM(G+0x1cc),
                                   (unsigned)MEM(G+0x1d0), (unsigned)MEM(G+0x1d4));
                                WL("V_OV_COMPW: ds=%d | g184=%08x g190=%08x g194=%08x g198=%08x g19c=%08x g1a0=%08x g1a4=%08x g1a8=%08x g1aa=%08x",
                                   (int)lv_dispsize, (unsigned)MEM(G+0x184), (unsigned)MEM(G+0x190),
                                   (unsigned)MEM(G+0x194), (unsigned)MEM(G+0x198), (unsigned)MEM(G+0x19c),
                                   (unsigned)MEM(G+0x1a0), (unsigned)MEM(G+0x1a4), (unsigned)MEM(G+0x1a8),
                                   (unsigned)MEM(G+0x1aa));
                                /* BUILD 72 (2026-06-10) — EEKO LESRSZ per-mode ratio TABLE recon
                                 * (passive). Ghidra: EEKO configurator FUN_01e149ce -> FUN_01e05894
                                 * (writes C0F11xxx resize regs via _DAT_01e05e6c+0x44..) sources the
                                 * resize dim-struct (param_6 = the num/denom that set dir/ratio;
                                 * num<denom->shrink, ==->0x80000000 bypass) from a PER-MODE TABLE:
                                 *   base = MEM(0x01e14c2c) ; idx = MEM(MEM(0x01e14c24)) ;
                                 *   entry = base + idx*0x38 ; dim struct @ entry+0x20 (param_6[0..5])
                                 *   + entry+0x30/+0x34 = next-stage (func_0x01e050d6/01e05442) params.
                                 * LESRSZ ratio is NOT a g_config field = this table. KEY UNKNOWNS:
                                 * (1) is `base` EEKO RAM (patchable) or ROM? (2) per-mode dim struct
                                 * X1(=bypass) vs X5/X10(=downscale) = empirical ratio lever values.
                                 * Pointer-GUARDED deref (skip if base/idxptr not plausible). */
                                {
                                    uint32_t tbl_base = MEM(0x01e14c2c);
                                    uint32_t idx_ptr  = MEM(0x01e14c24);
                                    int valid_ip = (idx_ptr >= 0x01000000 && idx_ptr < 0x02000000);
                                    uint32_t idx = valid_ip ? MEM(idx_ptr) : 0xFFFFFFFFu;
                                    int valid_tb = ((tbl_base >= 0x01000000 && tbl_base < 0x02000000) ||
                                                    (tbl_base >= 0xFE000000u));
                                    int idx_ok = valid_ip && idx < 0x40;   /* sane mode index */
                                    uint32_t entry = (valid_tb && idx_ok) ? (tbl_base + idx*0x38) : 0;
                                    WL("V_OV_LESTBL: ds=%d | base=%08x idxp=%08x idx=%d ramTB=%d ramIP=%d entry=%08x",
                                       (int)lv_dispsize, (unsigned)tbl_base, (unsigned)idx_ptr, (int)idx,
                                       (int)valid_tb, (int)valid_ip, (unsigned)entry);
                                    if (entry) {
                                        WL("V_OV_LESDIM: ds=%d | d20=%08x d24=%08x d28=%08x d2c=%08x d30=%08x d34=%08x",
                                           (int)lv_dispsize, (unsigned)MEM(entry+0x20), (unsigned)MEM(entry+0x24),
                                           (unsigned)MEM(entry+0x28), (unsigned)MEM(entry+0x2c),
                                           (unsigned)MEM(entry+0x30), (unsigned)MEM(entry+0x34));
                                    }
                                }
                                /* BUILD 48 (2026-06-06) — assert-margin + live-producer recon
                                 * per Ghidra RCA [[project_ghidra_rca_injection_point_2026_06_06]].
                                 * Strip/buffer-geom @0x01E81C9C: A=+4, C=+0xc feed asserts
                                 * 0x472 (A<((g[0x42]+0x10-2*g[0x174])-A+8)>>1) and
                                 * 0x474 (C<((g[0x46]-C)>>1)-3 i.e. g[0x46]>~3C+6). If C is too
                                 * small for target T, the strip geom is a NEW lever. Producer
                                 * Preview_Control @0x01E81C70: +0xc/+0xe = (numer*g[0x15c|0x164])/denom
                                 * = the LIVE recomputed producer line counts (clobber source). */
                                {
                                    uint32_t SG = 0x01E81C9C;   /* strip/buffer geom */
                                    uint32_t PC = 0x01E81C70;   /* Preview_Control producer */
                                    WL("V_OV_MARGIN: ds=%d | SG+0=%08x A(+4)=%08x SG+8=%08x C(+0xc)=%08x SG+10=%08x | PCc(+0xc)=%08x PCe(+0xe?)=%08x PC10=%08x",
                                       (int)lv_dispsize, (unsigned)MEM(SG+0x00), (unsigned)MEM(SG+0x04),
                                       (unsigned)MEM(SG+0x08), (unsigned)MEM(SG+0x0c), (unsigned)MEM(SG+0x10),
                                       (unsigned)MEM(PC+0x0c), (unsigned)MEM(PC+0x10), (unsigned)MEM(PC+0x14));
                                }
                                /* BUILD 45 — SENTINEL PROPAGATION SCAN. With DIAG on, b4_hook
                                 * writes distinct sentinels 1444/1464/1488/(+0x46)1446/(+0x178)1478
                                 * into the SOURCE. Scan the whole working copy [0..0x1f0] for any
                                 * 16-bit half in [1440,1495] and report offset:half. Reveals per
                                 * field whether each write reached + AT WHAT OFFSET (shift vs lost).
                                 * b4_sent_rb = readback of SOURCE right after write (RMW stuck?). */
                                WL("V_OV_SENTRB: ds=%d src144=%08x src164=%08x src188=%08x src44=%08x src178=%08x",
                                   (int)lv_dispsize, (unsigned)b4_sent_rb[0], (unsigned)b4_sent_rb[1],
                                   (unsigned)b4_sent_rb[2], (unsigned)b4_sent_rb[3], (unsigned)b4_sent_rb[4]);
                                for (int off = 0; off < 0x1f0; off += 2) {
                                    uint32_t w = MEM(G + (off & ~3));
                                    uint32_t hw = (off & 2) ? ((w >> 16) & 0xFFFF) : (w & 0xFFFF);
                                    if (hw >= 1440 && hw <= 1495)
                                        WL("V_OV_RWSCAN: ds=%d off=0x%x val=%d", (int)lv_dispsize, (unsigned)off, (int)hw);
                                }
                            }
                            /* BUILD 41 — the 0x6c EEKO conversion descriptor per mode. KEY (agent
                             * map): w6/w7(0x18/0x1c)=X-window, w9/w10(0x24/0x28)=Y-window
                             * (w10-w9 = expected rows), w23/24/25(0x5c/60/64)=te2 sub-dims. */
                            for (int s = 0; s < 3; s++) {
                                WL("V_OV_B7K_%d: ds=%d | X[6]=%08x X[7]=%08x | Y[9]=%08x Y[10]=%08x | te2[23]=%08x [24]=%08x [25]=%08x",
                                   s, (int)b7_ds[s],
                                   (unsigned)b7_desc[s][6], (unsigned)b7_desc[s][7],
                                   (unsigned)b7_desc[s][9], (unsigned)b7_desc[s][10],
                                   (unsigned)b7_desc[s][23], (unsigned)b7_desc[s][24], (unsigned)b7_desc[s][25]);
                                WL("V_OV_B7A_%d: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x",
                                   s, (unsigned)b7_desc[s][0],(unsigned)b7_desc[s][1],(unsigned)b7_desc[s][2],
                                   (unsigned)b7_desc[s][3],(unsigned)b7_desc[s][4],(unsigned)b7_desc[s][5],
                                   (unsigned)b7_desc[s][6],(unsigned)b7_desc[s][7],(unsigned)b7_desc[s][8],
                                   (unsigned)b7_desc[s][9],(unsigned)b7_desc[s][10],(unsigned)b7_desc[s][11],
                                   (unsigned)b7_desc[s][12],(unsigned)b7_desc[s][13]);
                                WL("V_OV_B7B_%d: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x",
                                   s, (unsigned)b7_desc[s][14],(unsigned)b7_desc[s][15],(unsigned)b7_desc[s][16],
                                   (unsigned)b7_desc[s][17],(unsigned)b7_desc[s][18],(unsigned)b7_desc[s][19],
                                   (unsigned)b7_desc[s][20],(unsigned)b7_desc[s][21],(unsigned)b7_desc[s][22],
                                   (unsigned)b7_desc[s][23],(unsigned)b7_desc[s][24],(unsigned)b7_desc[s][25],
                                   (unsigned)b7_desc[s][26]);
                            }
                            /* BUILD 27 — RESOLUTION DIFFERENTIAL SCAN (user's idea): find ALL
                             * addresses holding the per-mode preview V (X1=1274/0x4fa or 1273/0x4f9).
                             * In X5 the resolution fields become 784(0x310); the addresses that are
                             * 1274 in X1 but NOT in X5 = the mode-dependent RESOLUTION-setting fields
                             * (filters out constants/unrelated). Scan EEKO/g_config/te2 RAM +
                             * develop-struct RAM. Pure read. Capture X1 then X5 (+X10), diff offline. */
                            {
                                /* BUILD 28 — FOCUSED regions + record VALUE (range 700..1320) so we
                                 * see the per-mode value DIRECTLY (1274@X1 -> 784@X5 = a resolution
                                 * field). r0=g_config+Preview_Control (un-truncated), r1=develop
                                 * around 0x567e4 (the mode-dep field found in BUILD 27). */
                                static const uint32_t scan_lo[3] = {0x01E81980, 0x00056400, 0x01E81C00};
                                static const uint32_t scan_hi[3] = {0x01E81E00, 0x00056C00, 0x01E81E80};
                                for (int r = 0; r < 3; r++) {
                                    char sb[440]; int sp = 0, n = 0; sb[0] = 0;
                                    for (uint32_t a = scan_lo[r]; a < scan_hi[r] && sp < 420; a += 4) {
                                        uint32_t v = MEM(a);
                                        if ((v & 0xFFFF) >= 700 && (v & 0xFFFF) <= 1320 && (v >> 16) == 0) {
                                            sp += snprintf(sb + sp, sizeof(sb) - sp, "%08x:%d ",
                                                           (unsigned)a, (unsigned)(v & 0xffff));
                                            n++;
                                        }
                                    }
                                    WL("V_OV_RESSCAN%d: ds=%d region=%08x n=%d | %s",
                                       r, (int)lv_dispsize, (unsigned)scan_lo[r], n, sb);
                                }
                            }
                            /* BUILD 53 — SSLT state struct full dump (the resampler config) — ZERO HOOK.
                             * iRam00344da4 (ptr @0x00344DA4) -> SSLT staging ~0x567c8 (RESSCAN region).
                             * FUN_00344bd0 memcpy(0x11c) builds it; FUN_00345010 sets +0x54=WinOffsetY.
                             * Fields: +0x50/+0x54 = WinOffsetX/Y (top-window position), +0x90../+0xa4.. =
                             * the two 5-tap resampler ratio/phase arrays (= the DOWNSCALE lever), +0xb8..0xdc
                             * = resampler coeffs, +0x00..0x28 = input/output geom. Pure read.
                             * DECODE: is ratio 1:1 (top-window) or downscale? WinOffY=0 (top-aligned)? input vs output V. */
                            {
                                uint32_t sb = MEM(0x00344DA4);   /* live SSLT-state base ptr */
                                uint32_t df = MEM(0x00344DF4);
                                if (!(sb >= 0x1000 && sb < 0x40000000 && (sb & 3) == 0)) sb = 0x000567C8;
                                volatile uint32_t* S = (volatile uint32_t*)sb;
                                WL("V_OV_SSLT_S: ds=%d base=%08x df=%08x", (int)lv_dispsize, (unsigned)sb, (unsigned)df);
                                WL("V_OV_SSLT_GEOM: +00=%08x +04=%08x +08=%08x +0c=%08x +10=%08x +14=%08x +18=%08x +1c=%08x +20=%08x +24=%08x +28=%08x",
                                   (unsigned)S[0],(unsigned)S[1],(unsigned)S[2],(unsigned)S[3],(unsigned)S[4],(unsigned)S[5],(unsigned)S[6],(unsigned)S[7],(unsigned)S[8],(unsigned)S[9],(unsigned)S[10]);
                                WL("V_OV_SSLT_WIN: +50=%08x +54=%08x (WinOffX/Y)", (unsigned)S[0x50/4],(unsigned)S[0x54/4]);
                                WL("V_OV_SSLT_RV: +90=%08x +94=%08x +98=%08x +9c=%08x +a0=%08x | +a4=%08x +a8=%08x +ac=%08x +b0=%08x +b4=%08x",
                                   (unsigned)S[0x90/4],(unsigned)S[0x94/4],(unsigned)S[0x98/4],(unsigned)S[0x9c/4],(unsigned)S[0xa0/4],(unsigned)S[0xa4/4],(unsigned)S[0xa8/4],(unsigned)S[0xac/4],(unsigned)S[0xb0/4],(unsigned)S[0xb4/4]);
                                WL("V_OV_SSLT_CF: +b8=%08x +bc=%08x +c0=%08x +c4=%08x +c8=%08x +cc=%08x +d0=%08x +d4=%08x +d8=%08x +dc=%08x",
                                   (unsigned)S[0xb8/4],(unsigned)S[0xbc/4],(unsigned)S[0xc0/4],(unsigned)S[0xc4/4],(unsigned)S[0xc8/4],(unsigned)S[0xcc/4],(unsigned)S[0xd0/4],(unsigned)S[0xd4/4],(unsigned)S[0xd8/4],(unsigned)S[0xdc/4]);
                            }
                            /* BUILD 31 — EekoYuvToVram producer object @*(0xFF693948), read in
                             * the RATE block (active LV) since the periodic V_OV_YTV sampler reads
                             * it idle/zeroed. Confirms err70 = TARGET(*(obj+0x54)→controller[0xa5])
                             * vs DELIVERABLE(obj+0x6c=Σ suite bytes); decoupled (Ghidra-verified
                             * FUN_00693df4: obj+0x6c never copied to obj+0x54). Per-mode (RATE per
                             * zoom): deliverable, delivered(0x7c), target value, seg count, mode. */
                            {
                                uint32_t op = MEM(0xFF693948);
                                uint32_t p54 = (op>=0x1000 && !(op&3)) ? MEM(op+0x54) : 0;
                                uint32_t p58 = (op>=0x1000 && !(op&3)) ? MEM(op+0x58) : 0;
                                WL("V_OV_EYTV: ds=%d obj=%08x | sum6c=%d deliv7c=%d cur78=%d segN=%d | t54=%08x *t54=%d t58=%08x *t58=%d | mode10=%08x edm48=%08x",
                                   (int)lv_dispsize, (unsigned)op,
                                   (int)(op>=0x1000 && !(op&3) ? MEM(op+0x6c):0),
                                   (int)(op>=0x1000 && !(op&3) ? MEM(op+0x7c):0),
                                   (int)(op>=0x1000 && !(op&3) ? MEM(op+0x78):0),
                                   (int)(op>=0x1000 && !(op&3) ? MEM(op+0x74):0),
                                   (unsigned)p54, (int)((p54>=0x1000 && !(p54&3)) ? MEM(p54):0),
                                   (unsigned)p58, (int)((p58>=0x1000 && !(p58&3)) ? MEM(p58):0),
                                   (unsigned)(op>=0x1000 && !(op&3) ? MEM(op+0x10):0),
                                   (unsigned)(op>=0x1000 && !(op&3) ? MEM(op+0x48):0));
                            }
                            /* BUILD 32 — VRAM controller (PERSISTENT, unlike transient obj 0x389f4).
                             * ctrl = *(0x00026430) (=DAT_00184ae8). FUN_00185548: dims block @ctrl+0x20
                             * (=param_2 for FUN_003444cc: [1]=ctrl+0x24..[8]=ctrl+0x40, [0xb]=ctrl+0x4c
                             * =memory-suite handle). Target counter base = *(ctrl+0x14); target value =
                             * base[0xa5] (ctrl[0xa5]→controller[0xa5] in producer obj+0x54). Look for
                             * a dim = 1280(0x500)@X1 / 784(0x310)@X5 = the per-mode V driving suite+desc.
                             * Pure guarded reads. Per-mode via RATE. */
                            {
                                uint32_t ct = MEM(0x00026430);
                                uint32_t tb = (ct>=0x1000 && !(ct&3)) ? MEM(ct+0x14) : 0;
                                int a5 = (tb>=0x1000 && !(tb&3)) ? (int)MEM(tb+0xa5*4) : -1;
                                int a6 = (tb>=0x1000 && !(tb&3)) ? (int)MEM(tb+0xa6*4) : -1;
                                /* BUILD 33 — split off the target/suite tail (WL truncated it in b32).
                                 * tb=*(ct+0x14)=target counter base; a5/a6 = the row-count gate EEKO
                                 * waits for (controller[0xa5]). suite handle ct+0x4c → deref first 4
                                 * words: a MemorySuite struct usually holds size/count near the head. */
                                uint32_t sh = (ct>=0x1000 && !(ct&3)) ? MEM(ct+0x4c) : 0;
                                WL("V_OV_CTRLT: ds=%d ct=%08x | tb=%08x a5=%d(%08x) a6=%d(%08x) | suite=%08x s0=%08x s4=%08x s8=%08x sc=%08x",
                                   (int)lv_dispsize, (unsigned)ct, (unsigned)tb,
                                   a5, (unsigned)(a5<0?0:a5), a6, (unsigned)(a6<0?0:a6),
                                   (unsigned)sh,
                                   (unsigned)(sh>=0x1000 && !(sh&3) ? MEM(sh+0x00):0),
                                   (unsigned)(sh>=0x1000 && !(sh&3) ? MEM(sh+0x04):0),
                                   (unsigned)(sh>=0x1000 && !(sh&3) ? MEM(sh+0x08):0),
                                   (unsigned)(sh>=0x1000 && !(sh&3) ? MEM(sh+0x0c):0));
                                WL("V_OV_CTRL: ds=%d ct=%08x | 20=%08x 24=%08x 28=%08x 2c=%08x 30=%08x 34=%08x 38=%08x 3c=%08x 40=%08x 44=%08x suite4c=%08x 60=%08x 64=%08x",
                                   (int)lv_dispsize, (unsigned)ct,
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x20):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x24):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x28):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x2c):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x30):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x34):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x38):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x3c):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x40):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x44):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x4c):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x60):0),
                                   (unsigned)(ct>=0x1000 && !(ct&3) ? MEM(ct+0x64):0));
                            }
                            /* BUILD 34 — producer ARM sync hook capture (obj populated mid-arm). */
                            WL("V_OV_B5_S: ir=%d hits=%d", (int)b5_install_ret, (int)b5_hits);
                            for (int s = 0; s < 3; s++) {
                                WL("V_OV_B5_%d: ds=%d | sum6c=%d segN=%d deliv7c=%d mode=%08x *t54=%d edm48=%08x | a0=%08x a1=%08x a2=%08x a3=%08x",
                                   s, (int)b5_ds[s],
                                   (int)b5_obj[s][0], (int)b5_obj[s][1], (int)b5_obj[s][2],
                                   (unsigned)b5_obj[s][3], (int)b5_obj[s][4], (unsigned)b5_obj[s][5],
                                   (unsigned)b5_args[s][0], (unsigned)b5_args[s][1],
                                   (unsigned)b5_args[s][2], (unsigned)b5_args[s][3]);
                            }
                            /* BUILD 35 — develop PLANE allocator state (mnavLvAllocateWriteMemory
                             * FUN_00166080). state = *(*(0x00165ddc)); per class C the slot base =
                             * *(state + *(u8*)(state + C*2 + 0x48)*4 + 0xc). class7 plane=base+0x2000000,
                             * class8 (1280-row Y plane, OUT+0x04)=base+0 sz0x280000, class9=base+0x280000.
                             * GOAL: pin per-mode class-8 base B (expect X1=0x46000000) = the redirect
                             * lever target. State PERSISTS (map config, not per-frame). Pure read. */
                            {
                                uint32_t mp  = MEM(0xFF165DDC);   /* ROM literal = 0x00025e50 (state ptr) */
                                uint32_t iv4 = (mp>=0x1000 && !(mp&3)) ? MEM(mp) : 0;
                                if (iv4>=0x1000 && !(iv4&3)) {
                                    volatile uint8_t* sb = (volatile uint8_t*)iv4;
                                    uint8_t s7 = sb[0x48 + 7*2];
                                    uint8_t s8 = sb[0x48 + 8*2];
                                    uint8_t s9 = sb[0x48 + 9*2];
                                    uint32_t b7 = MEM(iv4 + s7*4 + 0xc);
                                    uint32_t b8 = MEM(iv4 + s8*4 + 0xc);
                                    uint32_t b9 = MEM(iv4 + s9*4 + 0xc);
                                    WL("V_OV_MNAV: ds=%d st=%08x cnt=%08x | s7=%d b7=%08x | s8=%d c8plane=%08x sz=00280000 | s9=%d b9=%08x | ext2=49200000 ext1=4a000000",
                                       (int)lv_dispsize, (unsigned)iv4, (unsigned)MEM(iv4+0xd4),
                                       (int)s7, (unsigned)(b7+0x2000000),
                                       (int)s8, (unsigned)b8,
                                       (int)s9, (unsigned)(b9+0x280000));
                                } else {
                                    WL("V_OV_MNAV: ds=%d state INVALID mp=%08x iv4=%08x", (int)lv_dispsize, (unsigned)mp, (unsigned)iv4);
                                }
                            }
                            /* BUILD 15 — develop-OUT struct geometry RECON (zero-risk, no hook).
                             * OUT base = *(0x00184200) = 0x46690 (RAM, persists after a develop job).
                             * FUN_0034310c reads V/H geometry from it: OUT+0x40/+0x44/+0x48 (from ROM
                             * mode table DAT_000028a0+, via FUN_00184068) + OUT+0x4c = ptr to window
                             * sub-struct (FUN_003426f4-filled: +4 sel, +8/+0c/+10/+14/+18 = dims).
                             * OUT+0x00/+0x04 = job+0x40/+0x44 = BUFFER POINTERS (0x4xxxxxxx), NOT V
                             * (proven by B3 recon — workflow Agent A was wrong). GOAL: find which
                             * field == native preview V (~1274/0x4fa or 1280/0x500) = the EEKO
                             * conversion target to raise for desqueeze. Pure reads, guarded. */
                            {
                                uint32_t outp = MEM(0xFF184200);  /* ROM literal pool slot (runtime 0xFF+); holds OUT base 0x46690 */
                                WL("V_OV_OUTGEOM: out=%08x | +00=%08x +04=%08x +40=%08x +44=%08x +48=%08x +4c=%08x +50=%08x +54=%08x +20=%08x +24=%08x +14=%08x",
                                   (unsigned)outp,
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x00):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x04):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x40):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x44):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x48):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x4c):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x50):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x54):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x20):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x24):0),
                                   (unsigned)(outp>=0x1000 && !(outp&3) ? MEM(outp+0x14):0));
                                uint32_t sub = (outp>=0x1000 && !(outp&3)) ? MEM(outp+0x4c) : 0;
                                WL("V_OV_OUTSUB: sub=%08x | +00=%08x +04=%08x +08=%08x +0c=%08x +10=%08x +14=%08x +18=%08x",
                                   (unsigned)sub,
                                   (unsigned)(sub>=0x1000 && !(sub&3) ? MEM(sub+0x00):0),
                                   (unsigned)(sub>=0x1000 && !(sub&3) ? MEM(sub+0x04):0),
                                   (unsigned)(sub>=0x1000 && !(sub&3) ? MEM(sub+0x08):0),
                                   (unsigned)(sub>=0x1000 && !(sub&3) ? MEM(sub+0x0c):0),
                                   (unsigned)(sub>=0x1000 && !(sub&3) ? MEM(sub+0x10):0),
                                   (unsigned)(sub>=0x1000 && !(sub&3) ? MEM(sub+0x14):0),
                                   (unsigned)(sub>=0x1000 && !(sub&3) ? MEM(sub+0x18):0));
                            }
                            /* BUILD 13 — vSSDEV develop-crop producer (component #4).
                             * slot[3]=p[0xc] native active V (~1288), slot[1]=p[8] window (~1318);
                             * wrote_v = what we forced (=b4_target+8 when armed). */
                            WL("V_OV_VSSDEV: ir=%d hits=%d wrote=%d dispw=%d | active(c)=%08x window(8)=%08x | LIVE 164=%08x 188=%08x disp=%d",
                               (int)vssdev_install_ret, (int)vssdev_hits, (int)vssdev_wrote_v,
                               (int)vssdev_disp_wrote,
                               (unsigned)vssdev_slot[3], (unsigned)vssdev_slot[1],
                               (unsigned)MEM(0x01E81BE4), (unsigned)MEM(0x01E81C08),
                               (int)WEAK_READ(b4_disp));
                            /* B47 producer-persistence probe: postwrite=p[0xc] re-read right
                             * after our store (=t+14 if landed); preread=p[0xc] at NEXT fire's
                             * entry (native 0x5c8≈1480? no — t+14; native 0x508=1288 => reset
                             * between frames). preread==postwrite => write holds across frame;
                             * preread==native(0x508) => descriptor re-init/clobber each frame. */
                            WL("V_OV_VSSPERS: postwrite_c=%08x(%d) preread_c=%08x(%d)",
                               (unsigned)vssdev_postwrite_c, (int)vssdev_postwrite_c,
                               (unsigned)vssdev_preread_c, (int)vssdev_preread_c);
                            {
                                WL("V_OV_YTV: tgt54=%08x(%d) cnt74=%08x accum7c=%08x tbl70=%08x ed48=%08x",
                                   (unsigned)ytv_tgt54, (int)ytv_tgt54, (unsigned)ytv_cnt74,
                                   (unsigned)ytv_accum, (unsigned)ytv_tbl, (unsigned)ytv_ed48);
                            }
                            /* BUILD 3c — marshaller geometry. OUT+0x40..0x6c +
                             * window sub-struct per dispsize. Look for V=0x4fa/
                             * 0x500, H=0x770 to locate the develop geometry V. */
                            WL("V_OV_B3M_S: ir=%d hits=%d p2=%08x",
                               (int)b3m_install_ret, (int)b3m_hits, (unsigned)b3m_p2);
                            for (int s = 0; s < 3; s++) {
                                WL("V_OV_B3M_%d: ds=%d p183=%08x p185=%08x | o40=%08x o44=%08x o48=%08x o4c=%08x o50=%08x o54=%08x o58=%08x o5c=%08x o60=%08x o64=%08x o68=%08x o6c=%08x",
                                   s, (int)b3m_ds[s],
                                   (unsigned)b3m_p183[s], (unsigned)b3m_p185[s],
                                   (unsigned)b3m_out[s][0], (unsigned)b3m_out[s][1],
                                   (unsigned)b3m_out[s][2], (unsigned)b3m_out[s][3],
                                   (unsigned)b3m_out[s][4], (unsigned)b3m_out[s][5],
                                   (unsigned)b3m_out[s][6], (unsigned)b3m_out[s][7],
                                   (unsigned)b3m_out[s][8], (unsigned)b3m_out[s][9],
                                   (unsigned)b3m_out[s][10], (unsigned)b3m_out[s][11]);
                                WL("V_OV_B3MW_%d: w0=%08x w4=%08x w8=%08x wc=%08x w10=%08x w14=%08x w18=%08x w1c=%08x",
                                   s,
                                   (unsigned)b3m_win[s][0], (unsigned)b3m_win[s][1],
                                   (unsigned)b3m_win[s][2], (unsigned)b3m_win[s][3],
                                   (unsigned)b3m_win[s][4], (unsigned)b3m_win[s][5],
                                   (unsigned)b3m_win[s][6], (unsigned)b3m_win[s][7]);
                                /* OMNIBUS-B: OUT+0x00..0x1c — disambiguate OUT+0x04
                                 * (buffer 0x4xxxxxxx vs V 0x4fa/0x500). */
                                WL("V_OV_B3ML_%d: o00=%08x o04=%08x o08=%08x o0c=%08x o10=%08x o14=%08x o18=%08x o1c=%08x",
                                   s,
                                   (unsigned)b3m_lo[s][0], (unsigned)b3m_lo[s][1],
                                   (unsigned)b3m_lo[s][2], (unsigned)b3m_lo[s][3],
                                   (unsigned)b3m_lo[s][4], (unsigned)b3m_lo[s][5],
                                   (unsigned)b3m_lo[s][6], (unsigned)b3m_lo[s][7]);
                                /* BUILD 30 — handle (param_1) inner V scan: live conversion-V
                                 * location. Look for a field = 1280(0x500)@X1 / 784(0x310)@X5. */
                                {
                                    char p1sb[260]; int p1sp = 0; p1sb[0] = 0;
                                    for (int i = 0; i < (int)b3m_p1n[s] && p1sp < 240; i++) {
                                        p1sp += snprintf(p1sb + p1sp, sizeof(p1sb) - p1sp, "%x=%08x ",
                                                         (unsigned)b3m_p1off[s][i], (unsigned)b3m_p1val[s][i]);
                                    }
                                    WL("V_OV_B3MP1_%d: ds=%d n=%d v6c=%08x v70=%08x v15c=%08x v164=%08x | %s",
                                       s, (int)b3m_ds[s], (int)b3m_p1n[s],
                                       (unsigned)b3m_p1v[s][0], (unsigned)b3m_p1v[s][1],
                                       (unsigned)b3m_p1v[s][2], (unsigned)b3m_p1v[s][3], p1sb);
                                }
                            }
                            /* OMNIBUS-B: the [0x85]==0 INIT/reconfigure call OUT+0x00..0x1c */
                            WL("V_OV_B3MINIT: seen=%d ds=%d o00=%08x o04=%08x o08=%08x o0c=%08x o10=%08x o14=%08x o18=%08x o1c=%08x",
                               (int)b3m_init_seen, (int)b3m_init_ds,
                               (unsigned)b3m_init_lo[0], (unsigned)b3m_init_lo[1],
                               (unsigned)b3m_init_lo[2], (unsigned)b3m_init_lo[3],
                               (unsigned)b3m_init_lo[4], (unsigned)b3m_init_lo[5],
                               (unsigned)b3m_init_lo[6], (unsigned)b3m_init_lo[7]);
                            /* OMNIBUS-A: PROPERTY 0x80000039 movie-param per dispsize */
                            WL("V_OV_PMV_S: hits=%d len=%d", (int)pmv_hits, (int)pmv_len);
                            for (int s = 0; s < 3; s++) {
                                WL("V_OV_PMV_%d: ds=%d mode=%08x size=%08x fr=%08x type=%08x zoom=%08x x5=%08x",
                                   s, (int)pmv_ds[s],
                                   (unsigned)pmv[s][0], (unsigned)pmv[s][1], (unsigned)pmv[s][2],
                                   (unsigned)pmv[s][3], (unsigned)pmv[s][4], (unsigned)pmv[s][5]);
                            }
                            /* BILAL-TIMING: scan-period/V-blank/V_total per dispsize.
                             * B14 (C0F06014 TimerB) = vertical/frame period (V_total
                             * key); A08/A0C/A10 + A824-830 = TimerA line scan-period;
                             * RAW804 = (RAW_V<<16)|RAW_H; H713C/7150 = HEAD3/4 YRES.
                             * Compare X1 vs X5: how does Canon scale the V-period when
                             * preview V drops 1280→784? Is there V_total headroom? */
                            WL("V_OV_TMG_S: seen{x1=%d x5=%d x10=%d}",
                               (int)v_tmg_seen[0], (int)v_tmg_seen[1], (int)v_tmg_seen[2]);
                            for (int s = 0; s < 3; s++) {
                                WL("V_OV_TMG_%d: A08=%08x A0C=%08x A10=%08x B14=%08x A824=%08x A828=%08x A82C=%08x A830=%08x RAW804=%08x H713C=%08x H7150=%08x",
                                   s,
                                   (unsigned)v_tmg[s][0], (unsigned)v_tmg[s][1], (unsigned)v_tmg[s][2],
                                   (unsigned)v_tmg[s][3], (unsigned)v_tmg[s][4], (unsigned)v_tmg[s][5],
                                   (unsigned)v_tmg[s][6], (unsigned)v_tmg[s][7], (unsigned)v_tmg[s][8],
                                   (unsigned)v_tmg[s][9], (unsigned)v_tmg[s][10]);
                            }
                            /* v247 — _EngDrvOut tracer. Per-named-reg counts +
                             * ring of last 64 filtered writes. Read newest→oldest
                             * (R00 = most recent). Caller PC tells WHO writes;
                             * dispsize+preset gates fingerprint mode. */
                            WL("V_OV_247_S: ir=%d total=%d marv=%d skip815C=%d 08030=%d 08024=%d 08038=%d 11394=%d 1A00C=%d",
                               (int)v247_install_ret,
                               (int)v247_total,
                               (int)v247_marv_count,
                               (int)v247_skipped_self,
                               (int)v247_per_reg[0],
                               (int)v247_per_reg[1],
                               (int)v247_per_reg[2],
                               (int)v247_per_reg[3],
                               (int)v247_per_reg[4]);
                            /* Per-reg dedicated rings — always visible regardless
                             * of main-ring overflow. Newest first. */
                            for (int _i = 0; _i < V247_M30_RING; _i++) {
                                int _ri = ((int)v247_m30_w - 1 - _i + V247_M30_RING) & (V247_M30_RING - 1);
                                volatile v247_pr_entry_t* _e = &v247_m30[_ri];
                                if (_e->caller_pc == 0 && _e->val == 0 && _e->ms == 0) continue;
                                WL("V247_30_%02d: ms=%+d ds=%d pre=%d val=%08x ca=%08x",
                                   _i, (int)_e->ms, (int)_e->dispsize, (int)_e->preset,
                                   (unsigned)_e->val, (unsigned)_e->caller_pc);
                            }
                            for (int _i = 0; _i < V247_M24_RING; _i++) {
                                int _ri = ((int)v247_m24_w - 1 - _i + V247_M24_RING) & (V247_M24_RING - 1);
                                volatile v247_pr_entry_t* _e = &v247_m24[_ri];
                                if (_e->caller_pc == 0 && _e->val == 0 && _e->ms == 0) continue;
                                WL("V247_24_%02d: ms=%+d ds=%d pre=%d val=%08x ca=%08x",
                                   _i, (int)_e->ms, (int)_e->dispsize, (int)_e->preset,
                                   (unsigned)_e->val, (unsigned)_e->caller_pc);
                            }
                            for (int _i = 0; _i < V247_M38_RING; _i++) {
                                int _ri = ((int)v247_m38_w - 1 - _i + V247_M38_RING) & (V247_M38_RING - 1);
                                volatile v247_pr_entry_t* _e = &v247_m38[_ri];
                                if (_e->caller_pc == 0 && _e->val == 0 && _e->ms == 0) continue;
                                WL("V247_38_%02d: ms=%+d ds=%d pre=%d val=%08x ca=%08x",
                                   _i, (int)_e->ms, (int)_e->dispsize, (int)_e->preset,
                                   (unsigned)_e->val, (unsigned)_e->caller_pc);
                            }
                            for (int _v247i = 0; _v247i < V247_RING; _v247i++) {
                                int _ridx = ((int)v247_ring_w - 1 - _v247i + V247_RING) & (V247_RING - 1);
                                volatile v247_entry_t* _e = &v247_ring[_ridx];
                                if (_e->caller_pc == 0 && _e->reg == 0) continue;
                                WL("V247_R%02d: ms=%+d ds=%d pre=%d reg=%08x val=%08x ca=%08x",
                                   _v247i, (int)_e->ms, (int)_e->dispsize,
                                   (int)_e->flags,
                                   (unsigned)_e->reg, (unsigned)_e->val,
                                   (unsigned)_e->caller_pc);
                            }
                            /* v241 LIVE MMIO read — porovnání s v235 cached snapshot */
                            WL("V_OV_241_LIVE: 38070=%08x 38080=%08x 38094=%08x 42014=%08x 4204C=%08x 42194=%08x 11ACC=%08x",
                               (unsigned)shamem_read(0xC0F38070),
                               (unsigned)shamem_read(0xC0F38080),
                               (unsigned)shamem_read(0xC0F38094),
                               (unsigned)shamem_read(0xC0F42014),
                               (unsigned)shamem_read(0xC0F4204C),
                               (unsigned)shamem_read(0xC0F42194),
                               (unsigned)shamem_read(0xC0F11ACC));
                            /* v248 — YUV LV scaler arg tracer ring.
                             * Per [[project-yuv-lv-scaler-reversed-2026-05-17]]. */
                            WL("V_OV_248_S: ir=%d total=%d 11AC8=%08x 11ACC=%08x 11AD0=%08x 11AD4=%08x",
                               (int)v248_install_ret,
                               (int)v248_total,
                               (unsigned)shamem_read(0xC0F11AC8),
                               (unsigned)shamem_read(0xC0F11ACC),
                               (unsigned)shamem_read(0xC0F11AD0),
                               (unsigned)shamem_read(0xC0F11AD4));
                            for (int _vi = 0; _vi < V248_RING; _vi++) {
                                int _ri = ((int)v248_ring_w - 1 - _vi + V248_RING) & (V248_RING - 1);
                                volatile v248_entry_t* _e = &v248_ring[_ri];
                                if (_e->caller_pc == 0 && _e->p1 == 0 && _e->ms == 0) continue;
                                WL("V248_R%02d: ms=%+d ds=%d pre=%d p1=%08x p2=%08x p3=%08x p4=%08x p5=%08x p6=%08x p7=%08x ca=%08x",
                                   _vi, (int)_e->ms, (int)_e->dispsize, (int)_e->preset,
                                   (unsigned)_e->p1, (unsigned)_e->p2,
                                   (unsigned)_e->p3, (unsigned)_e->p4,
                                   (unsigned)_e->p5, (unsigned)_e->p6, (unsigned)_e->p7,
                                   (unsigned)_e->caller_pc);
                            }
                            /* v249 — EEKO YuvToVramPathForMulExp mode-table snapshot.
                             * Per [[project-eeko-yuvtovram-mulexp-full-reverse-2026-05-18]].
                             * Field map (offsets within entry @ table+idx*0x8C):
                             *   [0]=geom_root_a    (table+0x00, read by FUN_008e74dc)
                             *   [1]=geom_root_b    (table+0x04, read by FUN_008e74dc)
                             *   [2]=geom_blob#1    (table+0x08, read by FUN_008e7492)
                             *   [3]=geom_blob#2    (table+0x0C, read by FUN_008e744c)
                             *   [8]=A88 geom_a     (table+0x20, read by FUN_008e73e2)
                             *   [9]=A88 geom_b     (table+0x24)
                             *   [10]=AC8 DENOM (p6)(table+0x28)    ← AC8 scaler ratio source
                             *   [11]=AC8 NUMER (p5)(table+0x2C)    ← AC8 scaler ratio source
                             *   [18..21]=dual-region geom (table+0x48/4C/50/54, FUN_008e57c6)
                             *   [31]=mode_flag     (table+0x7C, branch direct/2-stage) */
                            WL("V_OV_249_S: mi=%d mi_hex=%08x te_base=%08x",
                               (int)d->v249_mode_idx,
                               (unsigned)d->v249_mode_idx,
                               (unsigned)(0x01E4E694 + ((d->v249_mode_idx > 0x3F) ? 0 : d->v249_mode_idx) * 0x8C));
                            for (int _i = 0; _i < 35; _i += 4) {
                                uint32_t _v0 = d->v249_table[_i];
                                uint32_t _v1 = (_i+1 < 35) ? d->v249_table[_i+1] : 0;
                                uint32_t _v2 = (_i+2 < 35) ? d->v249_table[_i+2] : 0;
                                uint32_t _v3 = (_i+3 < 35) ? d->v249_table[_i+3] : 0;
                                WL("V249_T_+%02x: %08x %08x %08x %08x",
                                   _i*4, (unsigned)_v0, (unsigned)_v1, (unsigned)_v2, (unsigned)_v3);
                            }
                            for (int _i = 0; _i < 16; _i++) {
                                WL("V249_S%02x: id=%08x mmio=%08x init=%08x",
                                   _i,
                                   (unsigned)d->v249_scaler_tbl[_i*3+0],
                                   (unsigned)d->v249_scaler_tbl[_i*3+1],
                                   (unsigned)d->v249_scaler_tbl[_i*3+2]);
                            }
                            /* v249 secondary multi-region scheduler state.
                             * Used by X5/X10 zoom path (FUN_008e5a8c → FUN_008e57c6 → FUN_008d451a).
                             * State2 @ RAM 0x01E8053C. Table @ RAM 0x01E4C52C stride 0x488×0xE8.
                             * Field map: state2+0x10=idx1, +0x14=idx2, +0x90=dyn_offset_field. */
                            WL("V_OV_249_S2: mi1=%d mi2=%d dyn=%d te2_base=%08x",
                               (int)d->v249_mr_idx1,
                               (int)d->v249_mr_idx2,
                               (int)d->v249_mr_dyn,
                               (unsigned)(0x01E4C52C
                                          + ((d->v249_mr_idx1 > 0xF) ? 0 : d->v249_mr_idx1) * 0x488
                                          + ((d->v249_mr_idx2 > 0xF) ? 0 : d->v249_mr_idx2) * 0xE8));
                            for (int _i = 0; _i < 16; _i += 4) {
                                WL("V249_ST2H_+%02x: %08x %08x %08x %08x",
                                   _i*4,
                                   (unsigned)d->v249_state2_hdr[_i+0],
                                   (unsigned)d->v249_state2_hdr[_i+1],
                                   (unsigned)d->v249_state2_hdr[_i+2],
                                   (unsigned)d->v249_state2_hdr[_i+3]);
                            }
                            for (int _i = 0; _i < 16; _i += 4) {
                                WL("V249_ST2M_+%02x: %08x %08x %08x %08x",
                                   (_i + 16)*4,
                                   (unsigned)d->v249_state2_mid[_i+0],
                                   (unsigned)d->v249_state2_mid[_i+1],
                                   (unsigned)d->v249_state2_mid[_i+2],
                                   (unsigned)d->v249_state2_mid[_i+3]);
                            }
                            for (int _i = 0; _i < 64; _i += 4) {
                                WL("V249_T2_+%02x: %08x %08x %08x %08x",
                                   _i*4,
                                   (unsigned)d->v249_te2[_i+0],
                                   (unsigned)d->v249_te2[_i+1],
                                   (unsigned)d->v249_te2[_i+2],
                                   (unsigned)d->v249_te2[_i+3]);
                            }
                            /* v249 LIVE MMIO read — AC8/A88 cluster snapshot (current frame).
                             * If v249_table[10/11] = DENOM/NUMER, then C0F11AC8/ACC reflect
                             * direction flag + packed ratio per FUN_008d42d0 formula. */
                            WL("V_OV_249_LIVE: A80=%08x A88=%08x AC0=%08x AC8=%08x ACC=%08x AD0=%08x AD4=%08x AD8=%08x ADC=%08x AE0=%08x AE4=%08x 110E0=%08x 110E4=%08x",
                               (unsigned)shamem_read(0xC0F11A80),
                               (unsigned)shamem_read(0xC0F11A88),
                               (unsigned)shamem_read(0xC0F11AC0),
                               (unsigned)shamem_read(0xC0F11AC8),
                               (unsigned)shamem_read(0xC0F11ACC),
                               (unsigned)shamem_read(0xC0F11AD0),
                               (unsigned)shamem_read(0xC0F11AD4),
                               (unsigned)shamem_read(0xC0F11AD8),
                               (unsigned)shamem_read(0xC0F11ADC),
                               (unsigned)shamem_read(0xC0F11AE0),
                               (unsigned)shamem_read(0xC0F11AE4),
                               (unsigned)shamem_read(0xC0F110E0),
                               (unsigned)shamem_read(0xC0F110E4));
                            /* v243 — LVGMT gmtUpdateAvailableArea sampler dump.
                             * Per [[project-lvgmt-vrampath-2026-05-17]]. Per-LV-mode
                             * VRAM state captured at hook entry. VisibleParam @ +0x64c
                             * is primary LCD visible area dimension target. */
                            WL("V_OV_243_S: hits=%d install=%d last_p1=%08x last_caller=%08x last_slot=%d",
                               (int)v243_hook_hits,
                               (int)v243_install_ret,
                               (unsigned)v243_last_p1,
                               (unsigned)v243_last_caller,
                               (int)v243_last_slot);
                            /* v244 LVGMT override stats */
                            WL("V_OV_244: mode=%d patches=%d skips=%d p3nat=%d p3wr=%d p5nat=%d p5wr=%d",
                               (int)WEAK_READ(v244_mode),
                               (int)v244_patches,
                               (int)v244_skips,
                               (int)v244_p3_native, (int)v244_p3_written,
                               (int)v244_p5_native, (int)v244_p5_written);
                            for (int v243_s = 0; v243_s < V243_NUM_SLOTS; v243_s++) {
                                const char* v243_m = (v243_s==0)?"X1":((v243_s==1)?"X5":"X10");
                                WL("V_OV_243_%s_S: seen=%d state=%08x f110=%08x fad4=%08x fb84=%08x fe0=%08x caller=%08x ts=%d",
                                   v243_m,
                                   (int)v243_seen[v243_s],
                                   (unsigned)v243_state[v243_s],
                                   (unsigned)v243_flags[v243_s][0],
                                   (unsigned)v243_flags[v243_s][1],
                                   (unsigned)v243_flags[v243_s][2],
                                   (unsigned)v243_flags[v243_s][3],
                                   (unsigned)v243_caller[v243_s],
                                   (int)v243_ts_ms[v243_s]);
                                WL("V_OV_243_%s_AV: %08x %08x %08x %08x %08x %08x",
                                   v243_m,
                                   (unsigned)v243_avail[v243_s][0], (unsigned)v243_avail[v243_s][1],
                                   (unsigned)v243_avail[v243_s][2], (unsigned)v243_avail[v243_s][3],
                                   (unsigned)v243_avail[v243_s][4], (unsigned)v243_avail[v243_s][5]);
                                WL("V_OV_243_%s_VIS: %08x %08x %08x %08x %08x %08x",
                                   v243_m,
                                   (unsigned)v243_visible[v243_s][0], (unsigned)v243_visible[v243_s][1],
                                   (unsigned)v243_visible[v243_s][2], (unsigned)v243_visible[v243_s][3],
                                   (unsigned)v243_visible[v243_s][4], (unsigned)v243_visible[v243_s][5]);
                                WL("V_OV_243_%s_OUT: f66c=%08x f670=%08x f674=%08x",
                                   v243_m,
                                   (unsigned)v243_outfl[v243_s][0],
                                   (unsigned)v243_outfl[v243_s][1],
                                   (unsigned)v243_outfl[v243_s][2]);
                                WL("V_OV_243_%s_LIVE: 38070=%08x 42014=%08x 08030=%08x",
                                   v243_m,
                                   (unsigned)v243_icu_38070[v243_s],
                                   (unsigned)v243_icu_42014[v243_s],
                                   (unsigned)v243_marv_30[v243_s]);
                                /* Full 124B packet dump = 31 u32 (4 lines of 8/8/8/7) */
                                WL("V_OV_243_%s_P0: %08x %08x %08x %08x %08x %08x %08x %08x",
                                   v243_m,
                                   (unsigned)v243_packet[v243_s][0], (unsigned)v243_packet[v243_s][1],
                                   (unsigned)v243_packet[v243_s][2], (unsigned)v243_packet[v243_s][3],
                                   (unsigned)v243_packet[v243_s][4], (unsigned)v243_packet[v243_s][5],
                                   (unsigned)v243_packet[v243_s][6], (unsigned)v243_packet[v243_s][7]);
                                WL("V_OV_243_%s_P1: %08x %08x %08x %08x %08x %08x %08x %08x",
                                   v243_m,
                                   (unsigned)v243_packet[v243_s][8], (unsigned)v243_packet[v243_s][9],
                                   (unsigned)v243_packet[v243_s][10],(unsigned)v243_packet[v243_s][11],
                                   (unsigned)v243_packet[v243_s][12],(unsigned)v243_packet[v243_s][13],
                                   (unsigned)v243_packet[v243_s][14],(unsigned)v243_packet[v243_s][15]);
                                WL("V_OV_243_%s_P2: %08x %08x %08x %08x %08x %08x %08x %08x",
                                   v243_m,
                                   (unsigned)v243_packet[v243_s][16],(unsigned)v243_packet[v243_s][17],
                                   (unsigned)v243_packet[v243_s][18],(unsigned)v243_packet[v243_s][19],
                                   (unsigned)v243_packet[v243_s][20],(unsigned)v243_packet[v243_s][21],
                                   (unsigned)v243_packet[v243_s][22],(unsigned)v243_packet[v243_s][23]);
                                WL("V_OV_243_%s_P3: %08x %08x %08x %08x %08x %08x %08x",
                                   v243_m,
                                   (unsigned)v243_packet[v243_s][24],(unsigned)v243_packet[v243_s][25],
                                   (unsigned)v243_packet[v243_s][26],(unsigned)v243_packet[v243_s][27],
                                   (unsigned)v243_packet[v243_s][28],(unsigned)v243_packet[v243_s][29],
                                   (unsigned)v243_packet[v243_s][30]);
                            }
                            /* Phase 3 MARV native sampler (read-only) — Layer 8 (LCD output compositor).
                             * Source: FUN_00491720 LVx1_StartPreproPath, project_marv_writers_2026_05_17.
                             * C0F08024 = mode flag, C0F08030 = V size, C0F08038 = H ofs+base.
                             * C0F081E4/E8/F0/F4 = enable. C0F08D70..D8C = 9-dword latch (param_1[16]).
                             * C0F0814C = DEFM count, C0F37AE4/AF0/AFC/B08 = ICU mirror. */
                            WL("V_OV_MARV_LIVE: 08024=%08x 08030=%08x 08038=%08x 0814C=%08x 081E4=%08x 081E8=%08x 081F0=%08x 081F4=%08x",
                               (unsigned)shamem_read(0xC0F08024),
                               (unsigned)shamem_read(0xC0F08030),
                               (unsigned)shamem_read(0xC0F08038),
                               (unsigned)shamem_read(0xC0F0814C),
                               (unsigned)shamem_read(0xC0F081E4),
                               (unsigned)shamem_read(0xC0F081E8),
                               (unsigned)shamem_read(0xC0F081F0),
                               (unsigned)shamem_read(0xC0F081F4));
                            WL("V_OV_MARV_LATCH: D70=%08x D74=%08x D78=%08x D7C=%08x D80=%08x D84=%08x D88=%08x D8C=%08x",
                               (unsigned)shamem_read(0xC0F08D70),
                               (unsigned)shamem_read(0xC0F08D74),
                               (unsigned)shamem_read(0xC0F08D78),
                               (unsigned)shamem_read(0xC0F08D7C),
                               (unsigned)shamem_read(0xC0F08D80),
                               (unsigned)shamem_read(0xC0F08D84),
                               (unsigned)shamem_read(0xC0F08D88),
                               (unsigned)shamem_read(0xC0F08D8C));
                            WL("V_OV_MARV_ICU: 37AE4=%08x 37AF0=%08x 37AFC=%08x 37B08=%08x",
                               (unsigned)shamem_read(0xC0F37AE4),
                               (unsigned)shamem_read(0xC0F37AF0),
                               (unsigned)shamem_read(0xC0F37AFC),
                               (unsigned)shamem_read(0xC0F37B08));
                            WL("V_OV_240_S: mode=%d pct=%d v239_stretch=%d v237_zeroes=%d chroma_restores=%d pdm_skips=%d last_3b=%08x last_3c=%08x last_0e_pre=%08x last_0f_pre=%08x",
                               (int)WEAK_READ(v240_mode),
                               (int)WEAK_READ(bilal_h_stretch),
                               (int)v240_v239_stretch,
                               (int)v240_v237_zeroes,
                               (int)v240_chroma_restores,
                               (int)v240_pdm_skips,
                               (unsigned)v240_last_3b_native,
                               (unsigned)v240_last_3c_native,
                               (unsigned)v240_last_0e_pre,
                               (unsigned)v240_last_0f_pre);
                            WL("V_OV_235_S: en=%d armed=%d x1=%d x5=%d x10=%d last=%d arm_age=%d",
                               (int)WEAK_READ(v235_enable),
                               (int)v235_armed,
                               (int)v235_seen[0], (int)v235_seen[1], (int)v235_seen[2],
                               (int)v235_last_mode,
                               v235_armed ? ((int)get_ms_clock() - v235_arm_t0) : -1);
                            for (int mm = 0; mm < V235_NUM_MODES; mm++)
                            {
                                if (v235_seen[mm] == 0) continue;
                                const char *tag = (mm == 0) ? "X1" : (mm == 1) ? "X5" : "X10";
                                WL("V_235_GEO_%s_A: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x",
                                   tag,
                                   (unsigned)v235_geo[mm][0],  (unsigned)v235_geo[mm][1],
                                   (unsigned)v235_geo[mm][2],  (unsigned)v235_geo[mm][3],
                                   (unsigned)v235_geo[mm][4],  (unsigned)v235_geo[mm][5],
                                   (unsigned)v235_geo[mm][6],  (unsigned)v235_geo[mm][7],
                                   (unsigned)v235_geo[mm][8],  (unsigned)v235_geo[mm][9],
                                   (unsigned)v235_geo[mm][10], (unsigned)v235_geo[mm][11]);
                                WL("V_235_GEO_%s_B: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x",
                                   tag,
                                   (unsigned)v235_geo[mm][12], (unsigned)v235_geo[mm][13],
                                   (unsigned)v235_geo[mm][14], (unsigned)v235_geo[mm][15],
                                   (unsigned)v235_geo[mm][16], (unsigned)v235_geo[mm][17],
                                   (unsigned)v235_geo[mm][18], (unsigned)v235_geo[mm][19],
                                   (unsigned)v235_geo[mm][20], (unsigned)v235_geo[mm][21],
                                   (unsigned)v235_geo[mm][22]);
                                WL("V_235_SEC_%s:   %08x %08x %08x %08x %08x %08x %08x %08x",
                                   tag,
                                   (unsigned)v235_sec[mm][0], (unsigned)v235_sec[mm][1],
                                   (unsigned)v235_sec[mm][2], (unsigned)v235_sec[mm][3],
                                   (unsigned)v235_sec[mm][4], (unsigned)v235_sec[mm][5],
                                   (unsigned)v235_sec[mm][6], (unsigned)v235_sec[mm][7]);
                                /* 42xxx — 39 regs across 4 ICU writers. Labels match v235_42_addrs[] indexing. */
                                WL("V_235_42_%s_A: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x   /* 42010,14,18,20,24,28,2C,30,34,40 */",
                                   tag,
                                   (unsigned)v235_42[mm][0],  (unsigned)v235_42[mm][1],
                                   (unsigned)v235_42[mm][2],  (unsigned)v235_42[mm][3],
                                   (unsigned)v235_42[mm][4],  (unsigned)v235_42[mm][5],
                                   (unsigned)v235_42[mm][6],  (unsigned)v235_42[mm][7],
                                   (unsigned)v235_42[mm][8],  (unsigned)v235_42[mm][9]);
                                WL("V_235_42_%s_B: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x   /* 42044,48,4C,50,60,64,70,F0,108,114 */",
                                   tag,
                                   (unsigned)v235_42[mm][10], (unsigned)v235_42[mm][11],
                                   (unsigned)v235_42[mm][12], (unsigned)v235_42[mm][13],
                                   (unsigned)v235_42[mm][14], (unsigned)v235_42[mm][15],
                                   (unsigned)v235_42[mm][16], (unsigned)v235_42[mm][17],
                                   (unsigned)v235_42[mm][18], (unsigned)v235_42[mm][19]);
                                WL("V_235_42_%s_C: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x   /* 42124,128,12C,144,148,14C,150,158,164,194 */",
                                   tag,
                                   (unsigned)v235_42[mm][20], (unsigned)v235_42[mm][21],
                                   (unsigned)v235_42[mm][22], (unsigned)v235_42[mm][23],
                                   (unsigned)v235_42[mm][24], (unsigned)v235_42[mm][25],
                                   (unsigned)v235_42[mm][26], (unsigned)v235_42[mm][27],
                                   (unsigned)v235_42[mm][28], (unsigned)v235_42[mm][29]);
                                WL("V_235_42_%s_D: %08x %08x %08x %08x %08x %08x %08x %08x %08x   /* 42198,204,240,260,2A0,730,734,738,73C */",
                                   tag,
                                   (unsigned)v235_42[mm][30], (unsigned)v235_42[mm][31],
                                   (unsigned)v235_42[mm][32], (unsigned)v235_42[mm][33],
                                   (unsigned)v235_42[mm][34], (unsigned)v235_42[mm][35],
                                   (unsigned)v235_42[mm][36], (unsigned)v235_42[mm][37],
                                   (unsigned)v235_42[mm][38]);
                                WL("V_235_38_%s_A: %08x %08x %08x %08x %08x %08x %08x %08x",
                                   tag,
                                   (unsigned)v235_38[mm][0],  (unsigned)v235_38[mm][1],
                                   (unsigned)v235_38[mm][2],  (unsigned)v235_38[mm][3],
                                   (unsigned)v235_38[mm][4],  (unsigned)v235_38[mm][5],
                                   (unsigned)v235_38[mm][6],  (unsigned)v235_38[mm][7]);
                                WL("V_235_38_%s_C: %08x %08x %08x %08x %08x %08x %08x %08x   /* 38020,24,28,2C, 383D0,D4,D8,DC */",
                                   tag,
                                   (unsigned)v235_38[mm][16], (unsigned)v235_38[mm][17],
                                   (unsigned)v235_38[mm][18], (unsigned)v235_38[mm][19],
                                   (unsigned)v235_38[mm][20], (unsigned)v235_38[mm][21],
                                   (unsigned)v235_38[mm][22], (unsigned)v235_38[mm][23]);
                                WL("V_235_38_%s_B: %08x %08x %08x %08x %08x %08x %08x %08x",
                                   tag,
                                   (unsigned)v235_38[mm][8],  (unsigned)v235_38[mm][9],
                                   (unsigned)v235_38[mm][10], (unsigned)v235_38[mm][11],
                                   (unsigned)v235_38[mm][12], (unsigned)v235_38[mm][13],
                                   (unsigned)v235_38[mm][14], (unsigned)v235_38[mm][15]);
                                WL("V_235_EEKO_%s: 11354=%08x 11394=%08x 1A00C=%08x  ts_ms=%d",
                                   tag,
                                   (unsigned)v235_eeko[mm][0], (unsigned)v235_eeko[mm][1],
                                   (unsigned)v235_eeko[mm][2], v235_ts_ms[mm]);
                            }
                            if ((d->reason == 'X' || d->reason == 'P') &&
                                WEAK_READ(v230_v_chg_count) > 0)
                            {
                                int nv = (int)WEAK_READ(v230_v_ring_wrap)
                                         ? V229_RING_SIZE
                                         : (int)WEAK_READ(v230_v_ring_idx);
                                for (int i = 0; i < nv; i++)
                                {
                                    WL("V230_V vsync=%d  m=%d  MEM(01E81C94)=%08x",
                                       (int)v230_v_ring_seq[i],
                                       (int)v230_v_ring_mode[i],
                                       (unsigned)v230_v_ring_val[i]);
                                }
                                WL("V230_V_END: emitted=%d", nv);
                            }
                            /* v231 — full 64 B struct snapshot ring */
                            WL("V_OV_231: chg=%d ring_idx=%d wrap=%d  (struct @0x01E81C84..+0x40, 16 words)",
                               (int)WEAK_READ(v231_chg_count),
                               (int)WEAK_READ(v231_ring_idx),
                               (int)WEAK_READ(v231_ring_wrap));
                            if ((d->reason == 'X' || d->reason == 'P' || d->reason == 'R' || d->reason == 'A') &&
                                WEAK_READ(v231_chg_count) > 0)
                            {
                                int n231 = (int)WEAK_READ(v231_ring_wrap)
                                           ? V231_RING_SIZE
                                           : (int)WEAK_READ(v231_ring_idx);
                                for (int i = 0; i < n231; i++)
                                {
                                    WL("V231_SS vsync=%d m=%d  +00=%08x +04=%08x +08=%08x +0C=%08x +10=%08x +14=%08x +18=%08x +1C=%08x",
                                       (int)v231_ring_seq[i],
                                       (int)v231_ring_mode[i],
                                       (unsigned)v231_ring_snap[i][0],
                                       (unsigned)v231_ring_snap[i][1],
                                       (unsigned)v231_ring_snap[i][2],
                                       (unsigned)v231_ring_snap[i][3],
                                       (unsigned)v231_ring_snap[i][4],
                                       (unsigned)v231_ring_snap[i][5],
                                       (unsigned)v231_ring_snap[i][6],
                                       (unsigned)v231_ring_snap[i][7]);
                                    WL("V231_SH vsync=%d m=%d  +20=%08x +24=%08x +28=%08x +2C=%08x +30=%08x +34=%08x +38=%08x +3C=%08x",
                                       (int)v231_ring_seq[i],
                                       (int)v231_ring_mode[i],
                                       (unsigned)v231_ring_snap[i][8],
                                       (unsigned)v231_ring_snap[i][9],
                                       (unsigned)v231_ring_snap[i][10],
                                       (unsigned)v231_ring_snap[i][11],
                                       (unsigned)v231_ring_snap[i][12],
                                       (unsigned)v231_ring_snap[i][13],
                                       (unsigned)v231_ring_snap[i][14],
                                       (unsigned)v231_ring_snap[i][15]);
                                }
                                WL("V231_SS_END: emitted=%d", n231);
                            }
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
                            /* BUILD 93 (2026-07-29): full g_config 0x1F0 (124 dw) live.
                             * Dump X1 vs X5 -> diff = coherent resize-on template
                             * (Bilal-style working-vs-broken). Gates [1]/[3]/[5]/[6]/[7]/[9]
                             * at dw<16; inH[0x57]/inV[0x59] dw 0x57/0x59; out-window
                             * [0x1dc..0x1e8] dw 0x77..0x7a. All in this range. */
                            WL("V208_PS: dumping Preview state 0x01E81A80..0x01E81C70 (full 0x1F0)");
                            for (uint32_t a = 0x01E81A80; a < 0x01E81C70; a += 16)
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
                            /* v214 — EXPANDED diagnostic dump for full pipeline trace.
                             * Goal: per-mode (x1/x5/x10) baseline of EVERY register that
                             * v213 cascade left "stranded". Identify whether stranded regs
                             * are mode-variant (=> source exists somewhere) or invariant
                             * (=> hardcoded display target buffer dimensions).
                             *
                             * 1) preview_state full struct +0x100..+0x180 (covers +0x15C
                             *    TRUE H source @ 0x01E81BDC and +0x164 TRUE V @ 0x01E81BE4
                             *    plus surrounding piVar1[0x40..0x60] fields read by EEKO/ICU).
                             * 2) Preview_Control extended 0x01E81C70..0x01E81D00 (covers
                             *    +0x30/+0x38 secondary H/V plus downstream slots). */
                            WL("V214_PS: expanded preview_state 0x01E81B40..0x01E81C00");
                            for (uint32_t a = 0x01E81B40; a < 0x01E81C00; a += 16)
                            {
                                WL("V214_PS%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            WL("V214_PC: extended Preview_Control 0x01E81CB0..0x01E81D00");
                            for (uint32_t a = 0x01E81CB0; a < 0x01E81D00; a += 16)
                            {
                                WL("V214_PC%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            /* 3) IPIPE2 stage full dump 0xC0F11300..0xC0F11400
                             * (covers 11354/11394 + neighbors).
                             * 4) IPIPE3 stage dump 0xC0F11440..0xC0F114C0
                             * (covers 11450 stranded + neighbors).
                             * 5) Post-RSZ 0xC0F11580..0xC0F115A0 + chroma 0xC0F1A000-0x100
                             * + final stages 0xC0F1AC0..0xC0F1AE0. */
                            /* shadow_base is in scope here. Helper: SHRD(reg) =
                             * MEM(shadow_base + (reg & 0x7FFFF)) — what EEKO/ICU last
                             * intended (vs raw MMIO which can race with HW state). */
                            #define SHRD(R) MEM(shadow_base + ((R) & 0x7FFFF))
                            WL("V214_IP2: IPIPE2 0xC0F11300..0xC0F11400");
                            for (uint32_t a = 0xC0F11300; a < 0xC0F11400; a += 16)
                            {
                                WL("V214_IP2%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   SHRD(a + 0), SHRD(a + 4),
                                   SHRD(a + 8), SHRD(a + 12));
                            }
                            WL("V214_IP3: IPIPE3 0xC0F11440..0xC0F114C0");
                            for (uint32_t a = 0xC0F11440; a < 0xC0F114C0; a += 16)
                            {
                                WL("V214_IP3%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   SHRD(a + 0), SHRD(a + 4),
                                   SHRD(a + 8), SHRD(a + 12));
                            }
                            WL("V214_PRSZ580: %08x %08x %08x %08x %08x %08x %08x %08x",
                               SHRD(0xC0F11580), SHRD(0xC0F11584),
                               SHRD(0xC0F11588), SHRD(0xC0F1158C),
                               SHRD(0xC0F11590), SHRD(0xC0F11594),
                               SHRD(0xC0F11598), SHRD(0xC0F1159C));
                            WL("V214_IP4_A088: %08x %08x %08x %08x  (IPIPE4 0xC0F1A080..)",
                               SHRD(0xC0F1A080), SHRD(0xC0F1A088),
                               SHRD(0xC0F1A090), SHRD(0xC0F1A098));
                            WL("V214_IP5_AC8: %08x %08x %08x %08x  (IPIPE5 0xC0F1AC0..)",
                               SHRD(0xC0F1AC0), SHRD(0xC0F1AC8),
                               SHRD(0xC0F1AD0), SHRD(0xC0F1AD8));
                            WL("V214_192C: 0x1192C=%08x  0x11AC8=%08x  0x1A00C=%08x",
                               SHRD(0xC0F1192C),
                               SHRD(0xC0F11AC8),
                               SHRD(0xC0F1A00C));
                            WL("V214_LV: 0x04210=%08x  0x04214=%08x  (LV dest)",
                               SHRD(0xC0F04210), SHRD(0xC0F04214));
                            #undef SHRD
                            /* v216 — RESEARCH DIAGNOSTIC. No override. Captures:
                             *
                             * 1) PathDriveMode struct @ 0x56414 (5D3.123 verified by Bilal).
                             *    Contains REAL Canon pipeline state (post-transition).
                             *    Layout: SM/fps_mode/S/resolution_idx (4×u32),
                             *            zoom_lo/zoom (2×u16), unk_14, DZ, ...
                             *    +0x12 (u16) = zoom — KEY field for stability gate.
                             *    Compare PathDriveMode->zoom vs lv_dispsize. They differ
                             *    DURING transition (lv_dispsize updates first, ->zoom later). */
                            WL("V216_PDM: PathDriveMode @ 0x56414 (5D3.123)");
                            for (uint32_t a = 0x56414; a < 0x56414 + 0x40; a += 16)
                            {
                                WL("V216_PDM%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            /* Decoded: zoom field is u16 at +0x12.
                             * Memory layout: SM(0)|fps(4)|S(8)|res_idx(0xC)|zoom_lo(0x10 u16)|zoom(0x12 u16)... */
                            uint32_t pdm_word_10 = MEM(0x56424);  /* +0x10 */
                            uint16_t pdm_zoom    = (pdm_word_10 >> 16) & 0xFFFF;
                            uint16_t pdm_zoom_lo = pdm_word_10 & 0xFFFF;
                            uint32_t pdm_SM      = MEM(0x56414);
                            uint32_t pdm_S       = MEM(0x5641C);  /* +0x08 */
                            uint32_t pdm_res     = MEM(0x56420);  /* +0x0C */
                            WL("V216_PDM_DEC: SM=%d S=%d res=%d zoom=%d zoom_lo=%d  (vs lv_dispsize=%d)",
                               (int)pdm_SM, (int)pdm_S, (int)pdm_res,
                               (int)pdm_zoom, (int)pdm_zoom_lo,
                               (int)lv_dispsize);
                            /* 2) Bilal's CheckPreviewRegsValuesAndForce formula match.
                             * Compute Bilal expected values from current Preview_V/H
                             * (read from Preview_Control directly: PCC80=H, PCC90=V).
                             * Compare with actual MMIO (shadow). Tells us per-reg if
                             * Bilal's formula is consistent on 5D3 (per memory: it
                             * holds for ~25 of his regs — confirm now).
                             *
                             * Note: Bilal's Preview_V/H are SHIFTED relative to ours.
                             * Per memory project_bilal_check_preview_formula.md:
                             *   Bilal Preview_V = our V_field
                             *   Bilal Preview_H = our H_field
                             * Use Preview_Control[+0x18] = H, +0x24 = V (PCC80, PCC90). */
                            uint32_t prev_h = MEM(0x01E81C88);   /* H primary */
                            uint32_t prev_v = MEM(0x01E81C94);   /* V primary */
                            WL("V216_PVH: Preview_H=0x%x Preview_V=0x%x  (slot @ Preview_Control+0x18/+0x24)",
                               (unsigned)prev_h, (unsigned)prev_v);
                            /* For each Bilal reg, compute expected & compare actual.
                             * Format: regname expected actual delta
                             * delta=0 → formula matches; non-zero → 5D3-specific or stretched. */
                            #define BILALC(name, addr, formula) do { \
                                uint32_t exp = (formula); \
                                uint32_t act = SHRD(addr); \
                                int dlt = (int)(act - exp); \
                                WL("V216_BFM: %s addr=%08x exp=%08x act=%08x delta=%+d", \
                                   name, (unsigned)(addr), (unsigned)exp, (unsigned)act, dlt); \
                            } while(0)
                            #define SHRD(R) MEM(shadow_base + ((R) & 0x7FFFF))
                            BILALC("38070", 0xC0F38070, ((prev_v + 0x9) << 16) + prev_h/4 + 5);
                            BILALC("38078", 0xC0F38078, (((prev_h/4) + 6) << 16) + 1);
                            BILALC("3807C", 0xC0F3807C, ((prev_h/4) + 5) << 16);
                            BILALC("38080", 0xC0F38080, ((prev_v + 0x7) << 16) + 2);
                            BILALC("38084", 0xC0F38084, ((prev_h/4) + 7) << 16);
                            BILALC("38094", 0xC0F38094, (prev_v + 0xa) << 16);
                            BILALC("380A0", 0xC0F380A0, ((prev_h/4) + 7) << 16);
                            BILALC("380A4", 0xC0F380A4, ((prev_h/4) + 7) << 16);
                            BILALC("3A04C", 0xC0F3A04C, ((prev_v + 0x6) << 16) + prev_h/4 + 5);
                            BILALC("3A0A0", 0xC0F3A0A0, ((prev_v + 0xa) << 16) + prev_h + 0xb);
                            BILALC("3A0B0", 0xC0F3A0B0, ((prev_v + 0xa) << 16) + prev_h + 0x8);
                            BILALC("3B054", 0xC0F3B054, ((prev_v + 0x6) << 16) + prev_h + 0x7);
                            BILALC("3B070", 0xC0F3B070, ((prev_v + 0x6) << 16) + prev_h + 0x57);
                            BILALC("3B074", 0xC0F3B074, (prev_v << 16) + prev_h + 0x57);
                            BILALC("3B0DC", 0xC0F3B0DC, (prev_v << 16) + prev_h + 0x4f);
                            BILALC("1A00C", 0xC0F1A00C, (prev_v << 16) + prev_h - 1);
                            #undef BILALC
                            /* 3) IPIPE2/3 cascade match check.
                             * Per FUN_008d3ed4 (ICU IPIPE2 writer), formula:
                             *   11354 = (V_max - 1) << 16 | H
                             *   11394 = (V - 1) << 16 | (H - 1)
                             * Where V/H come from Preview_Control[+0x18/+0x24]. */
                            uint32_t exp_11354 = ((prev_v - 1) << 16) | prev_h;  /* V_max may differ */
                            uint32_t exp_11394 = ((prev_v - 1) << 16) | (prev_h - 1);
                            WL("V216_IP2_CHK: 11354 exp=%08x act=%08x  11394 exp=%08x act=%08x",
                               (unsigned)exp_11354, (unsigned)SHRD(0xC0F11354),
                               (unsigned)exp_11394, (unsigned)SHRD(0xC0F11394));
                            #undef SHRD
                            /* 4) lv_dispsize vs PathDriveMode->zoom DURING TRANSITION.
                             * Use historic ring (V168_RING) as transition witness. */
                            WL("V216_TRANS: lv_dispsize=%d PDM_zoom=%d match=%d  (== required for stable override)",
                               (int)lv_dispsize, (int)pdm_zoom,
                               (int)(lv_dispsize == pdm_zoom ? 1 : 0));
                            /* 6) EEKO firmware deeper data probes — extra mode-table
                             * areas + EEKO state. Look for 11450 source RAM. */
                            WL("V214_EE_E04: EEKO @ 0x01E04000..0x01E04080");
                            for (uint32_t a = 0x01E04000; a < 0x01E04080; a += 16)
                            {
                                WL("V214_EE%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            /* 7) preview_state piVar1[0x40..0x57] area —
                             * fields just BEFORE +0x15C TRUE source. EEKO reads piVar1[0x57]
                             * but maybe also piVar1[0x40-0x55] for output dims. */
                            WL("V214_PSP100: 0x01E81B80..0x01E81BD8 (preview_state +0x100..+0x158)");
                            for (uint32_t a = 0x01E81B80; a < 0x01E81BD8; a += 16)
                            {
                                WL("V214_PSP%03X: %08x %08x %08x %08x",
                                   a & 0xFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            /* v221 — EEKO preview path constants table.
                             * Offline scan: 28× 0x480 + 28× 0x300 distributed across
                             * 0x01E4DBD4..0x01E4E3D0 (1532 B). Earlier dump truncated at DD80
                             * caught only 8 — extending range to capture all 28+28.
                             * If runtime matches offline (cnt=28+28) → static constants
                             * → patchable in v222 for coherent EEKO recompute. */
                            WL("V221_PPT: EEKO preview path table 0x01E4DBD0..0x01E4E400 (2096 B)");
                            for (uint32_t a = 0x01E4DBD0; a < 0x01E4E400; a += 16)
                            {
                                WL("V221_PPT%04X: %08x %08x %08x %08x",
                                   a & 0xFFFF,
                                   MEM(a + 0), MEM(a + 4),
                                   MEM(a + 8), MEM(a + 12));
                            }
                            /* v221 — count occurrences of 0x480/0x300 in extended scan range */
                            uint32_t cnt_480 = 0, cnt_300 = 0;
                            for (uint32_t a = 0x01E4DBD0; a < 0x01E4E400; a += 4)
                            {
                                uint32_t w = MEM(a);
                                if (w == 0x00000480) cnt_480++;
                                else if (w == 0x00000300) cnt_300++;
                            }
                            WL("V221_CNT: 0x480_occurrences=%d 0x300_occurrences=%d (offline expects 28+28)",
                               (int)cnt_480, (int)cnt_300);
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
            /* BUILD 95: E24 photo darkframe redirect status (hook lives in crop_rec,
             * prepro_x1_hook @0xFF491720; weak-read counters — names unique per
             * [[feedback_module_symbol_collision_gotcha]], verify via nm). */
            WL("V95_E24: arm=%d ir=%d/%d/%d hits=%d/%d/%d appl=%d | nat0=%08x natC=%08x natD=%08x | 26808=%08x",
               (int)WEAK_READ(e24_arm), (int)WEAK_READ(e24_install_ret),
               (int)WEAK_READ(e24_install2_ret), (int)WEAK_READ(e24_install3_ret),
               (int)WEAK_READ(e24_hits), (int)WEAK_READ(e24_hits_t),
               (int)WEAK_READ(e24_hits_6), (int)WEAK_READ(e24_applied),
               WEAK_READ(e24_nat_0), WEAK_READ(e24_nat_c), WEAK_READ(e24_nat_d),
               r[88]);
            /* B741 — HIV window raise status: seen/subs on both engio paths + live regs.
             * KEY: which seen counter grows = the commit path; subs>0 = raise landed;
             * live 08184 > 0x525 = holding. */
            WL("V750_DD: c13 lst=%d/%d last=%08x new=%08x | dec_vset appl=%d tgt=%d | g44 ap=%d rs=%d live=%08x",
               (int)WEAK_READ(hivw_c13_seen), (int)WEAK_READ(hivw_c13_subs),
               WEAK_READ(hivw_c13_last), WEAK_READ(hivw_c13_new),
               (int)dec_vset_applied, (int)dec_vset_tgt,
               (int)dd_g44_applied, (int)dd_g44_restores, MEM(0x01E81A80 + 0x44));
            WL("V750_GS: set ap=%d rs=%d | g114=%08x g144=%08x g164=%08x g188=%08x",
               (int)dd_gset_applied, (int)dd_gset_restores,
               MEM(0x01E81A80 + 0x114), MEM(0x01E81A80 + 0x144),
               MEM(0x01E81A80 + 0x164), MEM(0x01E81A80 + 0x188));
            /* B751 — V2 rec4 set status: rec = live record id (4 = rec4 active),
             * rwd = dest read-win raise applied/restored, plus B81 payload ctrs. */
            WL("V751_RW: sel=%d rw=%d | rec=%d g44=%08x rwd=%d/%d | pay p0=%d rwin=%d appl=%d tgt=%d | sel_appl=%d",
               (int)WEAK_READ(sel_arm), (int)WEAK_READ(rw_arm),
               (int)MEM(0x01E81A80), rw_dest_live,
               (int)rw_dest_applied, (int)rw_dest_restores,
               (int)rw_seen_p0, (int)rw_seen_rwin, (int)rw_applied, (int)rw_tgt,
               (int)sel_applied);
            WL("V757_OUT: g164=%08x outfix=%d", MEM(0x01E81A80 + 0x164), (int)rw_out_fixes);
            /* B756 — payload ordering ring: each = (p0<<28)|(ds<<24)|(rwin<<12)|win.
             * Read newest-last (index n&7 wraps). Decodes who delivered which readwin
             * in what order relative to the window commits during a bounce. */
            WL("V756_RING: n=%d %08x %08x %08x %08x %08x %08x %08x %08x",
               (int)rwring_n,
               rwring[0], rwring[1], rwring[2], rwring[3],
               rwring[4], rwring[5], rwring[6], rwring[7]);
            WL("V744_HIVW: arm=%d lst184=%d/%d lst810=%d/%d eng184=%d/%d ed18=%d/%d natyb=%d re184=%d | 08184=%08x 26810=%08x 26808=%08x 13068=%08x",
               (int)WEAK_READ(hivw_arm),
               (int)WEAK_READ(hivw_seen_184), (int)WEAK_READ(hivw_subs_184),
               (int)WEAK_READ(hivw_seen_810), (int)WEAK_READ(hivw_subs_810),
               (int)hivw_e_seen184, (int)hivw_e_subs184,
               (int)hivw_ed_seen, (int)hivw_ed_subs, (int)hivw_ed_nat_yb,
               (int)w184_rewrites,
               shamem_read(0xC0F08184), shamem_read(0xC0F26810),
               shamem_read(0xC0F26808), shamem_read(0xC0F13068));
            /* sighting ring: each = (ds<<28)|(preset<<24)|(committed val) — shows the
             * ds/preset context of every C0F08184 list commit = the race, empirically */
            {
                volatile uint32_t * sr = &hivw_sight[0];   /* weak: NULL if crop_rec absent */
                if (sr) {
                    WL("V744_SIGHT: n=%d %08x %08x %08x %08x",
                       (int)WEAK_READ(hivw_sight_n), sr[0], sr[1], sr[2], sr[3]);
                }
            }
            /* BUILD 100 — display-stage (VRAM path) resizer descriptors, per zoom slot.
             * dir 0x80000000 = 1:1 bypass, 0 = DOWN, 1 = UP; +0x04 = (num<<16)|den. */
            /* BUILD 103 — proven shrink orientation, restore on disarm only, no window
             * writes (menu 4/5 removed — Err70). skip = armed b4 calls the gate blocked. */
            WL("V739_SQF: arm=%d appl=%d rest=%d skip=%d gc=%d saved=%d base=%08x out_v=%d",
               (int)WEAK_READ(sqf_arm), (int)sqf_applied, (int)sqf_restored,
               (int)sqf_skipped, (int)sqf_gc, (int)sqf_saved, sqf_base, (int)sqf_out_v);
            if (sqf_base) {
                WL("V739_ENT: in=%d/%d out=%d/%d o2=%d/%d fl=%d/%d taps=%d,%d,%d,%d den/num=%d/%d,%d/%d cv=%d/%d",
                   (int)MEM(sqf_base+0x00), (int)MEM(sqf_base+0x08),
                   (int)MEM(sqf_base+0x04), (int)MEM(sqf_base+0x0c),
                   (int)MEM(sqf_base+0x28), (int)MEM(sqf_base+0x2c),
                   (int)MEM(sqf_base+0x30), (int)MEM(sqf_base+0x34),
                   (int)MEM(sqf_base+0x38), (int)MEM(sqf_base+0x3c),
                   (int)MEM(sqf_base+0x40), (int)MEM(sqf_base+0x44),
                   (int)MEM(sqf_base+0x48), (int)MEM(sqf_base+0x4c),
                   (int)MEM(sqf_base+0x50), (int)MEM(sqf_base+0x54),
                   (int)MEM(sqf_base+0x60), (int)MEM(sqf_base+0x64));
                WL("V739_WIN: w10=%d w14=%d w18=%d w1c=%d w5c=%d w58=%d",
                   (int)MEM(sqf_base+0x10), (int)MEM(sqf_base+0x14),
                   (int)MEM(sqf_base+0x18), (int)MEM(sqf_base+0x1c),
                   (int)MEM(sqf_base+0x5c), (int)MEM(sqf_base+0x58));
            }
            WL("V739_HW: AC8=%08x ACC=%08x AD0=%08x AD8=%08x | A88=%08x A8C=%08x",
               shamem_read(0xC0F11AC8), shamem_read(0xC0F11ACC), shamem_read(0xC0F11AD0),
               shamem_read(0xC0F11AD8), shamem_read(0xC0F11A88), shamem_read(0xC0F11A8C));
            /* B107 recon: VRAM-path context struct @0x01E81FA4 (= _DAT_01e17960, the global
             * the fn_17186 command wrappers use). Looking for the in_V=1080 geometry source
             * (builder param_12). Dump X1 vs X5 to identify per-mode fields. */
            for (int _q = 0; _q < 24; _q += 6) {
                WL("V739_VP%02x: %08x %08x %08x %08x %08x %08x", _q*4,
                   MEM(0x01E81FA4 + _q*4),      MEM(0x01E81FA4 + _q*4 + 4),
                   MEM(0x01E81FA4 + _q*4 + 8),  MEM(0x01E81FA4 + _q*4 + 12),
                   MEM(0x01E81FA4 + _q*4 + 16), MEM(0x01E81FA4 + _q*4 + 20));
            }
            /* ==== BUILD 740 (2026-08-04) — PASSIVE recon of the ICU VramController.
             * B739 closed the VRAM-path-internal levers structurally (fit cancels shrink,
             * read>canvas 1080 = stall, out<480 = TFT stall, gcfg164 raise = Err70). The
             * remaining lever is the 480 CONTRACT itself, and it is ICU-side data:
             * VRAM_SetVramPathParam FUN_00343F98 maps VramType/ZoomRatio to the SAME
             * (idx,sub) selectors as the EEKO tbl 0x01E4C52C ((1,4) X1 LCD, (5,0) X5,
             * (6,0) X10), and VRAM_StartVramPath FUN_003444CC (caller vramProcessPath
             * FUN_00185548) prints "OUT1 (TFT)" dims from inst+0x2c/+0x30 where
             * inst = MEM(0x00026430) (literal piRam00184ae8). Canon's own (2,4) entry
             * runs out=404 => the expected height is per-config data, not hardwired.
             * This dump identifies the 720/480 fields per zoom mode; the future coherent
             * pair = EEKO entry out<480 + this ICU field, same reconfigure. */
            {
                uint32_t vc = MEM(0x00026430);
                WL("V740_VC: cell=%08x", vc);
                if (vc && !(vc & 3) && vc < 0x50000000) {
                    for (int _q = 0; _q < 32; _q += 8) {
                        WL("V740_VC%02x: %08x %08x %08x %08x %08x %08x %08x %08x", _q*4,
                           MEM(vc + _q*4),      MEM(vc + _q*4 + 4),
                           MEM(vc + _q*4 + 8),  MEM(vc + _q*4 + 12),
                           MEM(vc + _q*4 + 16), MEM(vc + _q*4 + 20),
                           MEM(vc + _q*4 + 24), MEM(vc + _q*4 + 28));
                    }
                }
                WL("V740_ST: %08x %08x %08x %08x %08x %08x %08x %08x",
                   MEM(0x000389F4),      MEM(0x000389F4 + 4),  MEM(0x000389F4 + 8),
                   MEM(0x000389F4 + 12), MEM(0x000389F4 + 16), MEM(0x000389F4 + 20),
                   MEM(0x000389F4 + 24), MEM(0x000389F4 + 28));
            }
            WL("V100_VRZ: arm=%d ir=%d hits=%d V=%d H=%d appl=%d",
               (int)WEAK_READ(vrz_arm), (int)vrz_install_ret, (int)vrz_hits,
               (int)vrz_seen_v, (int)vrz_seen_h, (int)vrz_applied);
            for (int _s = 0; _s < 3; _s++) {
                if (!vrz_ds[_s]) continue;
                WL("V100_V%d: ds=%d dir=%08x ratio=%08x ph=%08x fmt=%08x out=%08x in=%08x w0=%08x w1=%08x",
                   _s, (int)vrz_ds[_s], vrz_dv[_s][0], vrz_dv[_s][1], vrz_dv[_s][2],
                   vrz_dv[_s][3], vrz_dv[_s][4], vrz_dv[_s][5], vrz_dv[_s][6], vrz_dv[_s][7]);
                WL("V100_H%d: ds=%d dir=%08x ratio=%08x ph=%08x fmt=%08x out=%08x in=%08x",
                   _s, (int)vrz_ds[_s], vrz_dh[_s][0], vrz_dh[_s][1], vrz_dh[_s][2],
                   vrz_dh[_s][3], vrz_dh[_s][4], vrz_dh[_s][5]);
            }
            WL("V100_WR: dir=%08x ratio=%08x ph=%08x out=%08x | live AC8=%08x ACC=%08x",
               vrz_wr[0], vrz_wr[1], vrz_wr[2], vrz_wr[4],
               shamem_read(0xC0F11AC8), shamem_read(0xC0F11ACC));
            WL("V99_INH: arm=%d appl=%d rest=%d | +0x15c live=%d wrote=%d (native 1904) | +0x164=%d",
               (int)WEAK_READ(inh_arm), (int)inh_applied, (int)inh_restores,
               (int)inh_live, (int)inh_wr, (int)(MEM(0x01E81A80 + 0x164) & 0xFFFF));
            WL("V98_DSQ: arm=%d appl=%d nopw=%d rest=%d | BL@15368=%08x (orig fc35f7ff/nop bf00bf00)"
               " | tbl e1={%d,%d,%d,%d} | g1seen=%d",
               (int)WEAK_READ(dsq_arm), (int)dsq_applied, (int)dsq_nop_w, (int)dsq_restores,
               dsq_bl_live, (int)dsq_tbl_live[0], (int)dsq_tbl_live[1],
               (int)dsq_tbl_live[2], (int)dsq_tbl_live[3], (int)dsq_g1_seen);
            WL("V96_E24DW: writes=%d reverts=%d last=%08x | eng=%d/%d lst=%d/%d",
               (int)e24_dw_writes, (int)e24_dw_reverts, e24_dw_last,
               (int)e24_eng_hits, (int)e24_eng_subs,
               (int)WEAK_READ(e24_lst_hits), (int)WEAK_READ(e24_lst_subs));
            /* BUILD 94: photo darkframe capture + Hiv V geom structs (photo@0x2EBB8,
             * LVx1@0x325EC) — height fields identify darkframe row counts. */
            WL("V94_HIVPH: ir=%d hits=%d p1=%08x dfV=%08x first=%08x",
               (int)hivph_install_ret, (int)hivph_hits, hivph_p1,
               hivph_addr, hivph_addr_first);
            WL("V94_HIVGEO_CAP: %08x %08x %08x %08x %08x %08x",
               hivph_geom[0], hivph_geom[1], hivph_geom[2],
               hivph_geom[3], hivph_geom[4], hivph_geom[5]);
            {
                volatile uint32_t* gp = (volatile uint32_t*)0x0002EBB8;
                volatile uint32_t* gl = (volatile uint32_t*)0x000325EC;
                WL("V94_HIVGEO_NOW: ph=%08x %08x %08x %08x | lv=%08x %08x %08x %08x",
                   gp[0], gp[1], gp[2], gp[3], gl[0], gl[1], gl[2], gl[3]);
            }
            WL("BARS:    3B038=%08x 3B088=%08x",
               r[93], r[94]);
            WL("EDMAC10: st=%08x sz=%08x addr=%08x",
               r[95], r[96], r[91]);
            WL("EDMAC21: st=%08x addr=%08x sz=%08x",
               r[97], r[98], r[99]);
            WL("EDMAC28: st=%08x addr=%08x sz=%08x",
               r[100], r[101], r[102]);
            /* V_OV_ED21X — resolve channel 0x15 (21 = preview YUV write @0x4EE00000)
             * EDMAC manager state → runtime EDMAC_INFO struct + ya(+0x1c) RAM addr.
             * Globals from rom5d3ff SetEDmac trace (subagent 2026-05-25):
             *   regtbl @0x00022A54 (controller→MMIO base), perch @0x0004EDA0 stride 0x20,
             *   mgr @0x00029B74. ch21: ctrl=0x15>>4=1, sub=0x15&0xf=5. size reg=base+0x14,
             *   ya=size>>16=line count (native 0x2ff=767). Find the per-channel state words
             *   (one = EDMAC_INFO ptr → ya RAM addr to patch). Read-only, sanity-gated. */
            {
                uint32_t regtbl = MEM(0x00022A54);
                uint32_t perch  = 0x0004EDA0 + 0x15 * 0x20;   /* = 0x0004F040 */
                uint32_t s0=0,s1=0,s2=0,s3=0,s4=0,s5=0,mmio=0,sz21=0;
                if (perch >= 0x1000 && perch < 0x40000000) {
                    s0=MEM(perch); s1=MEM(perch+4); s2=MEM(perch+8);
                    s3=MEM(perch+0xc); s4=MEM(perch+0x10); s5=MEM(perch+0x14);
                }
                if (regtbl >= 0x1000 && regtbl < 0x40000000 && (regtbl & 3)==0) {
                    uint32_t ctrl1 = MEM(regtbl + 4);
                    if (ctrl1 >= 0xC0000000) { mmio = ctrl1 + 5*0x100; sz21 = MEM(mmio + 0x14); }
                }
                WL("V_OV_ED21X: regtbl=%08x perch=%08x st=%08x %08x %08x %08x %08x %08x | mmio=%08x sz=%08x ya=%d",
                   regtbl, perch, s0, s1, s2, s3, s4, s5, mmio, sz21, (int)(sz21>>16));
                /* If one of s0..s5 is a RAM ptr (0x000xxxxx/0x01Exxxxx, word-aligned),
                 * deref it as a candidate EDMAC_INFO struct and show its +0x1c (ya). */
                uint32_t cand[6] = {s0,s1,s2,s3,s4,s5};
                for (int _i=0; _i<6; _i++) {
                    uint32_t p = cand[_i];
                    if (p >= 0x1000 && p < 0x40000000 && (p & 3)==0) {
                        WL("V_OV_ED21X_D%d: ptr=%08x +14(xa)=%08x +1c(ya)=%08x +20(yb)=%08x +28(yn)=%08x",
                           _i, p, (unsigned)MEM(p+0x14), (unsigned)MEM(p+0x1c),
                           (unsigned)MEM(p+0x20), (unsigned)MEM(p+0x28));
                    }
                }
            }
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

            WL_FLUSH();
            #undef WL
            #undef WL_FLUSH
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
                /* B934 — referenční dump 'B' ukládá JEN malý preview buffer. Velké buffery
                 * (lvsrc ~0,7 MB + hd ~4,8 MB + hd2 ~4,8 MB) se u něj vynechávají: píše se
                 * automaticky během běhu LV a user hlásil citelný pokles plynulosti.
                 * (Naměřeno: 23,2 fp/s = v normálu 20,8-25,2, takže to není trvalý žrout CPU,
                 * ale ten jednorázový zápis ~11 MB LV zadrhne.) */
                /* B951 — 'T' (záblesk po přepnutí na 1x3) musí být stejně LEHKÝ jako 'B'/'N':
                 * podle B933 zápis několika MB v tu chvíli zmrazí LiveView, a tady jsme přímo
                 * uprostřed rekonfigurace = nejcitlivější okamžik celého běhu. */
                if (d->reason != 'B' && d->reason != 'N' && d->reason != 'T'
                    && lv_src_addr && lv_src_size && lv_src_size < 4*1024*1024) {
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
                if (d->reason != 'B' && d->reason != 'N' && d->reason != 'T' && hd_addr && hd_size < 8*1024*1024) {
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
                if (d->reason != 'B' && d->reason != 'N' && hd_addr2 && hd_addr2 != hd_addr && hd_size < 8*1024*1024) {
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
        if ((now - pt_rate_time) < 50) return 1; /* debounce: same press via both CBRs */

        if ((now - pt_rate_time) < 600) {
            /* Double RATE semantics:
             *   v235_enable=1, !armed  → ARM 15s window (no dump — sampler
             *                            fills during cycle, dump auto-fires
             *                            at 15s timeout in vsync_cbr).
             *   v235_enable=1, armed   → STOP + DUMP (manual end).
             *   v235_enable=0          → IMMEDIATE DUMP (anytime, per user
             *                            request 2026-05-17 — no arming
             *                            sequence required).
             * Single RATE → push 'R' dump (always). */
            if (WEAK_READ(v235_enable)) {
                if (!v235_armed) {
                    for (int s = 0; s < V235_NUM_MODES; s++) v235_seen[s] = 0;
                    v235_last_mode = -1;
                    v235_armed     = 1;
                    v235_arm_t0    = now;
                    NotifyBox(4000, "v235 ARMED 15s\nCycle LV x1/x5/x10 NOW");
                    pt_tq_push('A', 1); /* arm marker, no full dump yet */
                } else {
                    v235_armed = 0;
                    NotifyBox(4000, "v235 STOP\nx1=%d x5=%d x10=%d -> dump",
                              (int)v235_seen[0], (int)v235_seen[1], (int)v235_seen[2]);
                    pt_tq_push('X', 0);
                }
            } else {
                NotifyBox(1000, "DUMP X");
                pt_tq_push('X', 0);
            }
        } else {
            pt_tq_push('R', 0); /* single RATE — manual dump */
        }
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
    /* DISABLED 2026-05-24 (dead experiment; free ICACHE slots for vbuf_w hook):
     * wbitg/wbitg2 (WBITG B0xx compositor — confirmed dead end). */
    /* v183 SetEDmac dispatcher hook (Strategy A — DMA writer recon).
     * 5D3 1.2.3 ROM addr 0xFFA02DB8 is RAM-relocated (above RAM_OFFSET
     * 0xFF9F07C0). Real callable addr = 0xFFA02DB8 - 0xFF9F07C0 = 0x125F8.
     * Per stubs.S comment: "copied to RAM... have to be called from RAM".
     * Entry e92d40fe (STMFD SP!,{R1-R7,LR}) preserved in RAM copy.
     * Args: R0=chan, R1=addr, R2=geom*, R3=flags. Passive only. */
    v183_install_ret   = patch_hook_function(0x000125F8, 0xe92d40fe, &setedmac_hook,
                                             "cam_dump v183: SetEDmac dispatcher");
    /* vED SetEDmac WORKER hook (FUN_ffa02c84 @0xFFA02C84, RAM-reloc to 0x000124C4;
     * RAM_OFFSET 0xFF9F07C0 same as v183). First instr stmdb {r4-r9,lr}=0xe92d43f0.
     * In-flow ya (line-count) substitute for ved_chan. ret=16 (E_PATCH_CACHE_COLLISION)
     * would mean it shares a cache set with the v183 dispatcher hook (0x125F8). */
    ved_install_ret    = patch_hook_function(0x000124C4, 0xe92d43f0, &ved_worker_hook,
                                             "cam_dump vED: SetEDmac worker ya-subst");
    /* vSRC prepro V-load hook: FUN_ff492274 @0xFF492390 = ldr r1,[r0,#0x10] (V load,
     * r0=rec). ROM-resident (0xFF492.. < RAM_OFFSET 0xFF9F07C0) → hook ROM addr directly.
     * Runs during reconfigure when state live → patch MEM(rec+0x10)=vsrc_v coherently. */
    /* vSRC DISABLED 2026-06-02 — free cache-lock slot for vBUF-writer (w_ir=16). */
    /* v185 EngDrvOuts batch hook (Bilal 3rd tier — 5D3 first time found).
     * 0xFF290F28 < RAM_OFFSET (0xFF9F07C0) → ROM-resident, hook directly.
     * Entry e92d407c (STMFD SP!,{R2-R6,LR}). ARM mode.
     * Args: R0=base reg, R1=val_array*, R2=num. Passive logger first. */
    /* v185 DISABLED 2026-06-02 — free cache-lock slot for vBUF-writer. */
    /* v236 — FUN_00508dfc input hook (42xxx geometry override).
     * Entry e92d41f0 (STMFD SP!,{R4-R8,LR}). ARM. Gated by v236_mode.
     * Per [[project-42xxx-lv-path-caller-chain-2026-05-12]]. */
    /* v236 DISABLED 2026-05-24 (dead experiment; free cache slot). */
    /* v237 — FUN_0068df68 input hook (38xxx geometry override).
     * Entry e92d4010 (STMFD SP!,{R4,LR}). ARM. Gated by v237_mode.
     * Per [[project-38xxx-lv-field-mapping-2026-05-12]]. */
    /* v237 DISABLED 2026-05-24 (dead experiment; free cache slot). */
    /* v238 — FUN_00344BD0 entry hook (Bilal-style early geometry substitute).
     * Entry e92d5fff (STMDB SP!,{R0-R12,LR}). ARM. Gated by v238_mode.
     * Per [[project-fun-00344bd0-call-order-38xxx-before-42xxx-2026-05-14]]. */
    /* v238 DISABLED 2026-05-24 (dead experiment; free cache slot). */
    /* v239 — FUN_0050a688 entry hook (Bilal-style source struct H stretch).
     * Entry e92d4ff8 (STMFD SP!,{R3-R11,LR}). ARM. Gated by v239_mode.
     * Modifies auStack_240[9,10,0x13] → coherent stretch downstream incl chroma.
     * Per [[project-fun-0068df68-full-writer-set-2026-05-16]]. */
    /* v239 DISABLED 2026-05-24 (dead experiment; free cache slot). */
    /* v243 — FUN_0016F844 entry hook (LVGMT gmtUpdateAvailableArea sampler).
     * Entry e92d4010 (STMFD SP!,{R4,LR}). ARM. Always-on passive capture.
     * Per [[project-lvgmt-vrampath-2026-05-17]]. */
    /* v243 DISABLED 2026-05-24 (dead experiment; free cache slot). */
    /* v246 PM5-V3: REVERT to CMP-hook @ 0xFF491988 (PM5-V2 entry conflict with
     * existing v150/v151 hook on same address → install=16 ERROR).
     * Empirical from PM5-V1: pt0001_008_C V_OV_243_X1_LIVE 08030=0x924 ⇒
     * regs[5] override DOES propagate to MMIO. Canon retrigger overwrites
     * each frame — idle reassert needed for stable LCD (NEXT SESSION work).
     * Original instr word: 0xE3550901 (CMP r5, #0x4000). */
    /* v246 DISABLED 2026-05-24 (dead experiment; free cache slot). */
    /* vSSDEV — atomic EEKO payload V substitute @ 0xFF3432F8.
     * Orig instr word 0xE58D0050 (str r0,[sp,#0x50]) — Ghidra-verified. */
    /* vSSDEV DISABLED 2026-05-24 (dead — wrong store; free cache slot). */
    /* vBUF — YUV buffer redirect @ 0xFF166170 (str r2,[r0,#0], ARM word 0xE5802000). */
    vbuf_install_ret   = patch_hook_function(0xFF166170, 0xE5802000, &vbuf_hook,
                                             "cam_dump vBUF: YUV read redirect");
    /* vBUF-W — YUV WRITE allocator redirect @ 0xFF165F24 (str r3,[r0,#0], 0xE5803000). */
    vbuf_w_install_ret = patch_hook_function(0xFF165F24, 0xE5803000, &vbuf_write_hook,
                                             "cam_dump vBUF-W: YUV write redirect");
    /* vFINAL — C0F08030 ingest V via FUN_00491720 CMP @0xFF491988 (orig 0xE3550901),
     * override regs[5]=V (like old v246 but value from vfinal_vin). */
    /* vFINAL DISABLED 2026-06-02 — free cache-lock slot for vBUF-writer. */
    /* vSSDEV — SSLT field builder FUN_0050a688 entry @0xFF50A688, prologue
     * 0xe92d4ff8 (STMFD SP!,{R3-R11,LR}). r0 = param_2[6] = V<<16. LOG: capture
     * native SSLT V (the 4562->1274 crop output). PATCH(mode>=2): scale by vpct.
     * This is the SSLT V-crop-widen lever for desqueeze (Step 2b). */
    /* vSSDEV RE-ENABLED 2026-06-02 (BUILD 13) — develop crop V PRODUCER, coordinated
     * with B4 (b4_arm/b4_target). 4th ROM cache-fake hook (vbuf-r/w + B4 + this); fits
     * after the 7-hook free-up. SSLT field builder FUN_0050a688 @0xFF50A688. */
    vssdev_install_ret = patch_hook_function(0xFF50A688, 0xe92d4ff8, &vssdev_hook,
                                             "cam_dump vSSDEV: develop crop V producer");
    /* B801 — frame trigger hook (ssdevProcessPath per-frame counter) */
    fp_install_ret = patch_hook_function(0xFF184068, 0xE92D4070, &fp_hook,
                                         "cam_dump B801 frame-trigger ssdevProcessPath");
    /* B803 — completion cb hook (proč LVDV task čeká) */
    cp_install_ret = patch_hook_function(0xFF5112B8, 0xE92D40F8, &cp_hook,
                                         "cam_dump B803 completion cb");
    /* B817 — RSHD ratio recon: NO hook (0xFF345680 cache-collides with vssdev 0xFF50A688,
     * same I-cache set 0x34 -> E_PATCH_CACHE_COLLISION). Sampled from RAM in engio_hook. */
    /* BUILD 79 — SSDEV selector recon (passive). [[project_rom_template_family_2026_07_03]] */
    sel_install_ret = patch_hook_function(SEL_HOOK_ADDR, SEL_HOOK_ORIG, &sel_hook,
                                          "cam_dump SEL: SSDEV SetSsDevelopPathParam selector");
    /* BUILD 85 — SSLT producer live-probe (debug superstructure v1) */
    sslt_install_ret = patch_hook_function(SSLT_HOOK_ADDR, SSLT_HOOK_ORIG, &sslt_hook,
                                           "cam_dump SSLT: producer read-extent probe");
    /* BUILD 94 — photo Hiv V darkframe address capture (passive, fires on still shot) */
    hivph_install_ret = patch_hook_function(HIVPH_HOOK_ADDR, HIVPH_HOOK_ORIG, &hivph_hook,
                                            "cam_dump HIVPH: photo Hiv V darkframe addr");
    /* BUILD 100 — display-stage resizer descriptors at the EngDrvOuts commit */
    vrz_install_ret = patch_hook_function(VRZ_HOOK_ADDR, VRZ_HOOK_ORIG, &vrz_hook,
                                          "cam_dump VRZ: EngDrvOuts display resizer");
    /* v247 — _EngDrvOut chokepoint MARV+EEKO write tracer (passive).
     * Ghidra-verified: 0xFF290C80 first instr = `str r1,[r0,#0]` word
     * 0xe5801000. Single-instr hook (same mechanism as v246 CMP hook —
     * empirically proven to fire reliably in PM5-V1). Per
     * [[project-marv-writers-2026-05-17]] Phase 3 frequency+order. */
    /* v247 DISABLED 2026-06-02 — free cache-lock slot for vBUF-writer. */
    /* BUILD 3 (2026-06-02) — develop MAIN-V recon hook (RAM-resident low addr,
     * like v183/vED). 0x00183FE0 = str r1,[r4,#0x04] (word 0xE5841004), OUT+0x04
     * = develop main V = job+0x44. Recon-only (build3_arm=0 default); PATCH path
     * present but no menu entry this build. patch_hook_function validates orig. */
    /* B3 DISABLED 2026-06-02 — develop-OUT confirmed dead; free cache slot. */
    /* BUILD 3c — marshaller GEOMETRY recon entry hook (ROM-resident 0xFF34310C).
     * B3 found OUT+0x04 = buffer ptr; geometry is at OUT+0x40.. (mode table) +
     * window sub-struct, finalized before this marshaller call. PURE RECON. */
    /* B3c install DISABLED 2026-06-02 (marshaller geom dead; free cache slot). */
    /* BUILD 4 (2026-06-02) — coherent g_config V-source recon/patch @0xFF510FB8
     * (the 0x1F0 "__PathDrvWrap_EekoSsrawToYuvLvPa" msg builder = g_config source).
     * LOG-first; PATCH path present, b4_arm=0 default (armed via crop_rec menu next). */
    /* B3M RE-ENABLED 2026-06-02 (BUILD 22) — workflow wbpkgb5uy: the PRODUCER (EEKO
     * SSRAW->YUV conversion delivery count) lives in the develop-OUT geometry @0x46690,
     * written by ARM code, seeded at this marshaller FUN_0034310c. Synthesis had axis
     * confusion (claimed OUT+0x1c=V, but +0x15c=H empirically) -> LOG-recon to pin the
     * exact develop-OUT word == 1274 (0x4fa = V) BEFORE patching. Captures OUT+0x00..0x1c
     * (incl param_2[7]=+0x1c) + OUT+0x40..0x6c + window sub-struct, LIVE at dispatch
     * (OUT+0x40+ are written by FUN_00184068 just before this call, so non-zero here). */
    /* BUILD 39 — B3M (marshaller recon) DISABLED to free its ROM cache-lock slot for
     * B6 (b6_ir=16 = E_PATCH_CACHE_COLLISION). B3M recon data already captured. */
    /* BUILD 48 (2026-06-06) — RE-ENABLE B3M (marshaller FUN_0034310c, ARM, set 0x08),
     * SWAP for B6 (sensor read-height = known 3514, recon done). B3M captures the
     * develop-OUT param_2[0]/[1]/[7] (=OUT+0/4/0x1c) + conversion-handle [0x85] branch
     * + [0x6c/0x70/0x15c/0x164] = the LIVE per-frame geometry source per Ghidra RCA
     * [[project_ghidra_rca_injection_point_2026_06_06]]. b6↔b3m cache-collide (BUILD 39),
     * so only one. This recon: b3m ON, b6 OFF, b4_arm should be OFF (native capture). */
    /* BUILD 51 — B3M DISABLED (develop-OUT cropped geom already captured) to free its
     * ROM cache-lock slot for v238 PASSIVE SSLT read-geometry recon (FUN_00344BD0).
     * [[project_recon1_sslt_lever_synthesis_2026_06_09]] */
    (void)B3M_HOOK_ADDR; (void)B3M_HOOK_ORIG; (void)&b3m_hook; b3m_install_ret = -3;
    /* BUILD 56 — v238 (SSLT FUN_00344BD0) DISABLED (read-geom recon done) to free its slot for
     * b6 re-enable (FUN_00491720 develop-IN param_1 descriptor recon = the coherent lever). */
    (void)&v238_hook; v238_install_ret = -3;
    /* B960 — zřetězený hook na DryOS assert (0x23DF4). Uvnitř se NIC nezapisuje na kartu;
     * jen se zmrazí kruh a schová text — zápis obstará naše taska. Instaluje se jen jednou. */
    if (!bb_old_assert) {
        bb_old_assert = (void*)MEM(0x23DF4);
        MEM(0x23DF4) = (uint32_t)&bb_assert_handler;
    }
    b4_install_ret     = patch_hook_function(B4_HOOK_ADDR, B4_HOOK_ORIG, &b4_hook,
                                             "cam_dump B4: g_config V-source patch");
    /* B5 (FUN_00693DF4) DISABLED — wrong producer branch (hits=0, our mode = FUN_00512c14). */
    (void)B5_HOOK_ADDR; (void)B5_HOOK_ORIG; (void)b5_hook;
    /* BUILD 56 — B6 RE-ENABLED (FUN_00491720 @0xFF491744, set 0x3A FREE) = PASSIVE develop-IN
     * param_1 descriptor recon (the ONE descriptor develop init re-derives geometry from + validates;
     * CH19 off1b refuted). b4_arm=OFF = pure dump. [[project_ch19_off1b_test_result_2026_06_09]] */
    b6_install_ret     = patch_hook_function(B6_HOOK_ADDR, B6_HOOK_ORIG, &b6_hook,
                                             "cam_dump b6: develop-IN param_1 descriptor recon");
    b7_install_ret     = patch_hook_function(B7_HOOK_ADDR, B7_HOOK_ORIG, &b7_hook,
                                             "cam_dump B7: 0x6c EEKO conversion descriptor dump");
    /* VERIFY id=73 — B8 (FUN_00511358 0x2ec EEKO-payload +0x180 recon). Cache set 0x1A = free. PASSIVE. */
    b8_install_ret     = patch_hook_function(B8_HOOK_ADDR, B8_HOOK_ORIG, &b8_hook,
                                             "cam_dump B8: 0x2ec EEKO payload +0x180 recon");
    /* BUILD 61 — engio chokepoint hook (FUN_00290c80) for C0F13068 develop-count (coherent w/ CH19).
     * Set 0x24 (no collision). Tight early-return gate (reg!=0xC0F13068). dev_dec_arm default=1 log-only. */
    engio_install_ret  = patch_hook_function(ENGIO_HOOK_ADDR, ENGIO_HOOK_ORIG, &engio_hook,
                                             "cam_dump B61: engio C0F13068 develop-count coherent patch");
    /* B769 — EngDrvBits/EngDrvOuts passive forensics (sets 0x29/0x2D free). */
    engb_install_ret   = patch_hook_function(ENGB_HOOK_ADDR, ENGB_HOOK_ORIG, &engb_hook,
                                             "cam_dump B769: EngDrvBits passive forensics");
    /* B770: EngDrvOuts NOT re-hooked (E_PATCH_ALREADY_PATCHED — vrz_hook owns
     * 0xFF290DA4 since B100); trio capture lives inside vrz_hook instead. */
    /* BUILD 66 LESRSZ hook NOT installed since B771 — movie-LV dead (B67: hits=0)
     * and its cache set 0x0F is needed for the 4FA9E8 commit chokepoint below. */
    /* B771 — the verified missing commit path (see ELST decl block). */
    elst_install_ret   = patch_hook_function(ELST_HOOK_ADDR, ELST_HOOK_ORIG, &elst_hook,
                                             "cam_dump B771: 4FA9E8 pair-list inline substitution");
    /* v248 (2026-05-17 PM8b): YUV LV scaler arg tracer. PASSIVE entry hook
     * on FUN_0068B8A0 to capture native p5/p6 ratio per mode + verify fn
     * fires on zoom transitions. Per [[project-yuv-lv-scaler-reversed-2026-05-17]].
     * Entry prologue: stmdb sp!,{r4,r5,lr} = 0xE92D4030. */
    /* v248 DISABLED 2026-05-24 (dead experiment; free cache slot). */
    /* v250 build 3 (2026-05-21) — full v228 boot-time install.
     * Build 2 root cause: v228_active=1 alone NEDOSTAČUJÍCÍ — install fn
     * (firmware asm patch) musí být explicitně zavolán. Předchozí gate
     * v crop_rec.c:4116 byl (v225_arm_pending AND v228_enable=0 default).
     *
     * Fix scope (per [[project-v250-empirical-3way-2026-05-21]]):
     *  1) crop_rec.c:304 — v228_enable default 0→1 (gate 2)
     *  2) crop_rec.c:637 — static void v228_install → void (expose)
     *  3) Zde — weak-extern invoke z cam_dump_init (gate 1 bypass)
     *
     * Boot-time install ⇒ B.W patch live od chvíle kdy crop_rec loaded.
     * Hook asm pass-through když v228_active=0 (benign do user arm).
     * Setting v228_active=1 zde dělá install OKAMŽITĚ aktivní pro
     * EEKO capture coverage — žádné čekání na 2× RATE. */
    if (&v228_install) {
        v228_install();
    }
    if (&v228_active) {
        v228_active = 1;
    }
    /* v255 — boot-time install of IPC cmd-dispatch logger (fn_1B938).
     * Same rationale as v228: B.W patch live from crop_rec load, passive
     * pass-through until armed. Captures cmd-code stream for X1/X5/X10. */
    if (&v255_install) {
        v255_install();
    }
    if (&v255_active) {
        v255_active = 1;
    }
    /* v256 — boot-install YUV-coef override hook. Passthrough until v256_mode set. */
    if (&v256_install) {
        v256_install();
    }
    /* v260 — boot-install fn_153e6 entry hook (sync-coherent V raise architecture).
     * Trampoline plants B.W as no-op passthrough until v260_mode=1.
     * Per-target sanity check inside v260_install aborts if MEM mismatch. */
    if (&v260_install) {
        v260_install();
    }
    /* v251 — EEKO g_config @ 0x01E81A80 passive sampler (Fáze A — dump only).
     * Per [[project-eeko-yuv-pipeline-writers-2026-05-21]]. Auto-armed, no menu,
     * read-only. Captures per-dispsize (X1/X5/X10) native count + group A/B
     * per channel → enables empirical override derivation for v251 PATCH. */
    task_create("v251_gcfg_sample", 0x1e, 0x1000, v251_idle_task, 0);  /* B820: 0x800->0x1000, the grown BBOX snprintf (rshd+bset varargs) overflowed 2KB (used=1808) -> stack corruption -> freeze even without armed */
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

MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_MOVIE_PARAM_5D3)   /* OMNIBUS-A: movie-param 0x80000039 recon */
MODULE_PROPHANDLERS_END()
