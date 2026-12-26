/* lvfix_decl.h — GENEROVANO modules/lvdbg/kitgen/kitgen.py z lvfix.c + *.inc (needitovat; po zmene lvfix: kitgen.py gen).
 * Deklarace lvfix pro presunutou diagnostiku v kitu: makra, typy, extern (vc. weak symbolu jinych modulu), v poradi zdroje.
 * Bez definic a bez static (stav lvfix = lvfix_dst.h). */
#ifndef LVFIX_DECL_H
#define LVFIX_DECL_H
#include <module.h>
#include <dryos.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <mem.h>
#include <exmem.h>
#include <menu.h>
#include <config.h>
#include <vram.h>
#include "boot_screen.h"   /* core boot screen (take-over, release name, palette) */
#include "lvfix_api.h"   /* interface for lvplay (player); task helpers */
#include "lvfix_mode.h"  /* preview mode descriptor */
extern int __attribute__((weak)) crop_p25, __attribute__((weak)) crop_p25_req;
#define LM (lm_c)
#include <raw.h>
#define HP_HPD_HDMI 0x23E74u   /* master PROP_HDMI_CHANGE (1 = connected) */
#define HP_HPD_AV   0x23E6Cu   /* master PROP_USBRCA_MONITOR */
#define HP_PDM_ZOOM 0x56424u   /* PathDriveMode+0x10 */
#define HP_PDM_OUT  0x5643Cu   /* PathDriveMode+0x28 = OutputType of the path (0 LCD, 1/2 AV, 3/4 HDMI 1080, 7/8 480p/576p) */
extern int __attribute__((weak)) crop_mood_hdmi2(void);
#define lvfix_on (lvfix_cfg && !lvfix_ext13 && lvfix_tgt13())
#define PN_STUCK_N 8u
#define PN_DN 96
enum { LGP_80, LGP_88, LGP_94HI, LGR_80, LGR_88, LGR_90, LGR_94 };
#define PN_H() ((pn_94 >> 16) & 0x1FFFu)
struct hw_geo {
    int kind;                                          /* LVM_13 / LVM_NAT */
    uint32_t (*pad)(int k);                            /* IN-A values (LGP_* / LGR_*) */
    uint32_t (*rd_yb)(uint32_t yb);                    /* RD lines for e2_hook (yb = 1x3 value of the build) */
};
extern int crop_mood_og(int cfg) __attribute__((weak));
extern volatile int __attribute__((weak)) crop_ram13_lv;
extern int __attribute__((weak)) crop_menu_close_relv(void);
#define RAM13 (&crop_ram13_lv && crop_ram13_lv && !lvfix_ext)
#define RAM13_RUN (RAM13 && video_mode_fps == 24)   /* RAM13 in Canon 1080p 23.976: in other movie modes Crop mood runs native (crop_rec
#define OG2_A3_YN   408u
#define OG2_A3_T    282u    /* 1st image IN-A row = 28 + (1288 - 780) / 2; even = Bayer phase of RAW 61 (as IN-A 28 today) */
#define OG2_A3_R0   61u     /* 1st image RAW row (= top edge on the LCD today) */
#define OG2_A3_Z    2401u   /* black top band: RAW Z + 3j, j < T (black tail >= 2400) */
#define OG2_A3_IMG  780u    /* image IN-A rows of the centred shape (T .. T + 779 = RAW R0 + 3k) */
#define OG2_A3_LAST 3262u   /* = R0 + 3 * (1350 - T - 1); 11.88 MB < 13.52 MB Canon default RAW buffer (both shapes read <= this) */
#define lvfix_og2c 1u   /* decided (constant) */   /* 1 = centred RD shape (measured centred 46..192 of 240, RD time unchanged, 0 lost frames) */
#define OG2_A2_T    46u     /* 1st image IN-A row = 28 + 18; even = Bayer phase of RAW 61 */
#define OG2_A2_Z    3821u   /* black top band: RAW Z + 3j, j < T */
enum { OG5_ACT = 0, OG5_STOPS, OG5_RES, OG5_SKTTL, OG5_SKWAIT, OG5_RDS, OG5_RDD, OG5_RDSUM, OG5_RDMAX, OG5_WN, OG5_WSUM, OG5_WMAX, OG5_GRD, OG5_GDL,
       OG5_ABORT, OG5_RBSKIP, OG5_LSKIP, OG5_E11SK, OG5_TRMIN, OG5_TRN, OG5_TEAR, OG5_SRC, OG5_DL, OG5_FPEND, OG5_KDEF, OG5_HPBAD, OG5_PER, OG5_TCMAX, OG5_NW, OG5_WHY, OG5_C4STOP, OG5_C4SES, OG5_N };
enum { KT_LIVE = 0, KT_C13, KT_C13N, KT_C11A, KT_C11N, KT_C33, KT_OG, KT_ZM };
#define hw_nat (hg->kind == LVM_NAT)
#define PL_HW_ON (lvfix_on || hw_nat || x5a1_on)
#define IS13V(v)  (lm_is(&lm_1x3_24, (uint32_t)(v)) || lm_is(&lm_1x3_25, (uint32_t)(v)))   /* live readout = one of the 1x3 FIRE modes (24p / 25x) */
#include <patch.h>
#include <notify_box.h>
#include <beep.h>
#include <lens.h>
#include <edmac.h>                     /* edmac_get_info() parses the descriptor */
#include "lvfix_diag.h"   /* diag API (kit: lvdbg slot 0, lvtest slot 1) */
#define DIAG_EV(e, t)       do { void (*const t_)(int, uint32_t) = dh_ev; if (t_) t_((e), (t)); } while (0)
#define DIAG_STOP(f, r, w)  do { void (*const t_)(uint32_t, uint32_t, uint32_t) = dh_stop; if (t_) t_((f), (r), (w)); } while (0)
#define DIAG_WIN()          do { void (*const t_)(void) = dh_win; if (t_) t_(); } while (0)
#define DIAG_START(t)       do { void (*const t_)(uint32_t) = dh_start; if (t_) t_(t); } while (0)
#define DIAG_EV2(c, a)      do { void (*const t_)(uint32_t, uint32_t) = dh_ev2; if (t_) t_((c), (a)); } while (0)
#define DIAG_LOG(k, a, b, c) do { void (*const t_)(int, uint32_t, uint32_t, uint32_t) = dh_log; if (t_) t_((k), (a), (b), (c)); } while (0)
enum { DBG_LOG, DBG_LCDDUMP, DBG_SHREK, DBG_LAT, DBG_TASKS, DBG_FIRE, DBG_SMOOTH, DBG_FREEZE, DBG_M0, DBG_RECLOG, DBG_OSD, DBG_N };
#define DBG(i) (dbg_v[(i)])
extern WEAK_FUNC(ret_0) int mlvl_rec_cf(void);
extern WEAK_FUNC(ret_0) int crop_rec_ycut(void);
extern volatile int __attribute__((weak)) crop_x0_top_ap;
extern volatile int __attribute__((weak)) crop_33k_top, crop_33k_top_ap, crop_k9;
extern volatile uint32_t __attribute__((weak)) mlvl_ttl[4];
extern volatile uint32_t __attribute__((weak)) mlvl_cpk[7];
extern volatile uint32_t __attribute__((weak)) lossless_seg[8], lossless_seg_on, mlvl_wbusy[2];
extern void __attribute__((weak)) mlvl_prelock(void);
extern volatile uint32_t __attribute__((weak)) lossless_cbr_t;
extern volatile uint32_t __attribute__((weak)) mlvl_tc[16];
extern volatile uint32_t __attribute__((weak)) mlvl_mem[11];
extern volatile uint32_t __attribute__((weak)) mlvl_bits[5];
#define FIO_CreateFile(p)         fio_create(p)
#define FIO_CreateFileOrAppend(p) fio_append(p)
#define FIO_RemoveFile(p)         fio_remove(p)
#define FIO_RenameFile(a, b)      fio_rename(a, b)
#define FIO_CreateDirectory(p)    fio_mkdir(p)
#define SSLT_HOOK_ADDR 0xFF344BD0
#define SSLT_HOOK_ORIG 0xE92D5FFF        /* stmdb sp!,{r0-r12,lr} */
#define DEV_V          (LM->dev_v)   /* = 2266, CEILING: 2336 DeadLine 96 pct, 2304 DeadLine 51 pct, 2272 ~4 pct */
#define DSQ_NUM        (LM->dsq_num)  /* 16; LCD desqueeze (was 16/39 = 464 rows) */
#define DSQ_DEN        (LM->dsq_den)  /* 64; 16/32 (0.5, safe range; 16/39 OK, 16/64+16/63 = stall) */
#define DSQ_DECIM      (LM->dsq_decim) /* 1; te2 +0x34 V decimation: 1 = /2 (native), 3 = /4 (/4*32/39 = 480 rows was live) */
#define SSLT_SH_V      lm_sslt(LM)    /* = ceil32(DEV_V+6) = 2272 = 71*32 (L4 142) */
#define SSL_N 8
extern int __attribute__((weak)) crop_preset_index;
extern int crop_mood_hflat(void) __attribute__((weak));
extern int __attribute__((weak)) crop_lv_target;
extern int __attribute__((weak)) crop_x5_w;
extern int __attribute__((weak)) crop_x5_w_req;
extern int __attribute__((weak)) crop_cm_norec;
extern volatile int __attribute__((weak)) crop_rt_prio, crop_rt_ppr;
extern volatile int __attribute__((weak)) mlvl_rx, mlvl_ry, mlvl_sx, mlvl_sy;
typedef struct { uint16_t set, w, h, x0, y0, cw, ch; uint8_t hd, hn, hdn, vd, vn, vdn; uint16_t out; } x5rc_t;
#define X5RC_N ((int)(sizeof(x5rc_tab) / sizeof(x5rc_tab[0])))
extern int __attribute__((weak)) crop_x5_rec_req;
extern int __attribute__((weak)) crop_x5_rec;
extern volatile int lvfix_dbgkit;
typedef struct { uint32_t w, l1, pad[5], hd, hn, hdn, vd, vn, vdn, i2n, i2d, out, sw, wd, wp, tile, lw, rz, ab, l1b, h, at, cx; } x5w_t;
#define X5WT_N 43
#define DEVA_BASE_X5 0x4C580000u   /* = DEVA_BASE / DEVB_BASE (defined later at pya_apply) */
#define DEVB_BASE_X5 0x51680000u
extern void *edmac_copy_rectangle_cbr_start(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h, void (*cbr_r)(void *), void (*cbr_w)(void *), void *cbr_ctx) __attribute__((weak));
extern void edmac_copy_rectangle_adv_cleanup(void) __attribute__((weak));
extern void edmac_memcpy_res_lock(void) __attribute__((weak));
extern void edmac_memcpy_res_unlock(void) __attribute__((weak));
#define A1T_BLK (DEVA_BASE_X5 + 0x4A4000u)
#define A1T_BLK_SZ 0x3DC000u
typedef struct { uint16_t set, h, m, nb; uint32_t xb, db, cpw, wpb, st; } o4p_t;
#define X5_X0(w) ((w) == 1905u || (w) == 1545u || (w) == 2025u || (w) == 2031u)   /* X0 sets: Full (step 5), 4K Full, 4K Full 3/4 (step 7) */
#define X5_4K(w) ((w) == 2025u || (w) == 2031u)
#define O4L_SET(w) ((w) == 1639u || (w) == 1643u || (w) == 1803u || (w) == 1649u || X5_X0(w))   /* O4-lean sets: 1639/K5/K9 W 1760 (row 3080 B), 1803 W 1920 (3360 B), X0 Full (lean as 1803) */
#define X5_35(w) ((w) == 1795u || (w) == 1799u || (w) == 1803u || X5_X0(w))   /* CENTER_Z sets: 3.5K 1795/1799/1803, X0 Full (CENTER_Z readout, A1H_N35) */
#define K5_LCD(w) ((w) == 1643u || (w) == 1649u)   /* sets with the LCD V variant k5_lcdv (RD step from o4p) */
#define R5_SET(w) ((w) == 1643u || (w) == 1641u || (w) == 1803u || (w) == 1649u || X5_X0(w))   /* REC with preview: K5 1643, 2K 1:1 1641, 3.5K Full REC 1803, K9 1649, X0 Full */   /* Full 1639 is not in the set: during REC it is the heavy O4 without shortened readout (measured) */
#define O4_H  ((uint32_t)o4q->h)
#define O4_M  ((uint32_t)o4q->m)
#define O4_NB ((uint32_t)o4q->nb)
#define O4_DB (o4q->db)
#define O4L_W  0x056301B7u   /* W 1760 (multiple of 16 px => row 3080 B = 110 x 28 B, = 0 mod 8); with W 1736 / 3038 B the RD never finished, the pointer stopped exactly at the end of data */
#define O4L_RL 3080u
#define O4L_W35  0x056301DFu   /* 3.5K Full REC (1803) W 1920 = end of IN-A window 13..472 x4 px (1888) + 32 px reserve (3.3K 1760 vs 1732); multiple of 32 px => row 3360 B = 120 x 28 B */
#define O4L_RL35 3360u
#define O4L_WUHD  0x05630207u   /* UHD Full (1905) W 2080 = end of IN-A window 13..512 x4 px (2048) + 32 px; row 3640 B = 130 x 28 B */
#define O4L_RLUHD 3640u
#define O4L_W3K   0x056301A7u   /* 3K 1.60 Full (1545) W 1696 = end of window 13..416 (1664) + 32 px; row 2968 B = 106 x 28 B */
#define O4L_RL3K  2968u
#define O4L_W4K   0x05630227u   /* 4K Full / Full 3/4 (2025 / 2031) W 2208 = end of IN-A window 32..539 x4 px (2156) + 52 px; row 3864 B = 138 x 28 B */
#define O4L_RL4K  3864u
#define R5_DLMAX 45u      /* ms: postpone the compression deadline while RD runs (in practice until STOP, which resets the postponement) */
#define R5_CPRIO 0x0E     /* compress_task priority from waiting for RD until TTL_Start (Evf 0x0F, mlvl_cprio 0x10) */
#define R5_DLSTK 10000u   /* us: compression deadline during REC at most STOP + 10 ms (normal RD ends by ~7.7 ms, max 10.1 ms, measured) */
#define R5H_N 4
#define R5S_N 4
#define R5_DLB 41700u
extern int crop_p25 __attribute__((weak)), crop_p25_req __attribute__((weak));
#define P25_X5_DT 1713u
#define R5_DLMIN 8500u   /* deadline never before the end of RD (~7.8 ms); 16:9 formula 5 874 */
#define R5W_N 3u
#define R5_TRN 48u
typedef struct { uint16_t sl, c4, rg, re, ts, te, c4r, hw, c4e, kc, st, la; uint8_t fl, x, n7, a7, ds, sd, x3; } r5t_t;
#define EVF_CBRT 0x0005670Cu
#define EVF_CTX evf_ctx
#define AW7_HMIN 350u   /* 10 us units (3.5 ms) */
#define R5_RCH 0x1Du
#define R5_WCH 0x21u
extern volatile uint32_t __attribute__((weak)) mlvl_fs0, mlvl_fs0_sz, mlvl_fs0_gen;
typedef struct { uint32_t t, fr, age, st, rds, rdp, src, c13, c14, to, hpr, sl, cpb, rw, tk, t1, xs, old, dd, hb; } o4ev_t;
typedef struct { uint32_t t, kaw, seam, base; uint8_t rec, pre, sh, n; } smj_t;
typedef struct { uint32_t t, wake, lock, edma, post, kaw, fl; } cpx_t;
#define X5Z_DEV_USABLE 8904704u   /* DEVA/DEVB from +0x2000 */
#define HPT_DISC (*(volatile uint32_t *)0x00024CB8u)
#define HPT_BITS (*(volatile uint32_t *)0x00024CBCu)
#define X5AB_OFF 0xB80u   /* offset of stream B L0/L1 (Canon 0x800) */
#define X5D_MAT_ROM 0xFF8055BCu
#define X5D_PC_ROM  0xFF184450u
#define X5D_EK 0x41E806F0u
#define X5K_E0 0xC0F04A00u
#define X5K_E8 0xC0F04A08u
extern int __attribute__((weak)) crop_x5_cm(int m);
extern volatile int __attribute__((weak)) crop_a1_hold, crop_a1_live;
extern volatile int __attribute__((weak)) crop_x5_a1rec;
extern void __attribute__((weak)) crop_pv_set(uint32_t g);
extern volatile int __attribute__((weak)) crop_x5_8024, crop_x5_a1win;
extern int GetBatteryLevel(void);
extern volatile int __attribute__((weak)) crop_zm, crop_zm_req, crop_zm_n, crop_zm_t, crop_nb_n, crop_zm_done, crop_zm_xreq, crop_zm_xn, crop_zm_xt;
#define A1F() (x5a1_on || og2_on)   /* also open gate preview (TB, live RAW): no e38/e7/e32 diagnostics, e12 from 4th frame; F1-F4 always in a1; a1_fast only logged */
#define A1H_N0   1380u
#define A1H_N    1733u
#define A1H_N35  1700u   /* 3.5K: stream 0x12 3744 x 1700 = 11 138 400 B (89 rows before the end of RAW). Measured with 1789 rows (margin ~2 rows
#define A1H_NUHD 1705u   /* UHD 1905: stream 0x12 = whole RAW 7000 x 1596 = 11 172 000 B / 6552 (like 3.3K, n = RAW, measured) */
#define A1H_N3K  1709u   /* 3K 1.60 1545: 5656 x 1980 / 6552 (1700 would leave RAW rows >= 1969 not refreshed in a1) */
#define A1H_N4K  1784u   /* 4K (2025/2031): 7448 x 1570 / 6552 (RAW not shifted, like OB50 UHD/3K; OB 58 66 units past data) => P 0x06F703A7, 08184 0x6F7 */
#define A1H_NMAX 1789u   /* alloc size / upper bound of n = max(3.3K 1733, 3.5K 1789); not A1H_N35 (1700): a1h_prep(1733) would fail => 3.3K without P+H */
#define A1H_DESC 0x000329D8u   /* desc of V-table ch 0x18 (ROM literal FF494960); H1st/H2nd use 0x329AC => untouched */
#define A1A_SETTLE 400u
extern int __attribute__((weak)) lvplay_takes_play(void);
#define A1A_OFF 0u
#define A1A_WAIT 1u
#define A1A_ON 2u
#define A1A_STOP 3u
#define A1A_FAULT 4u
extern volatile uint32_t __attribute__((weak)) crop_ad0_n[3];
#define V1_N 400u
typedef struct { uint32_t f; uint16_t tin, tout; } v1_e;
typedef struct { uint16_t ss, la, st, eo, rd, sl; int32_t c4; } cz9_t;
#define CZ9_EV(f) do { if (cz8_tstop) { uint32_t _d = (uint32_t)get_us_clock() - cz8_tstop; cz9_t *_e = &cz9_r[cz8_n & 15u]; if (!_e->f) _e->f = (uint16_t)(_d > 65535u ? 65535u : (_d ? _d : 1u)); } } while (0)
#define V1_OUT(b) do { if (x5a1_on && v1_ts) { v1_pout = (uint32_t)get_us_clock() - v1_ts; v1_pfl |= (b); } } while (0)
typedef struct { uint32_t n, ms, al, c3c, run13, run14, st13, st14, o13, o14, lf, l13, l14, f[4], p13[4], c13[4], p14[4], c14[4]; } x5q_t;
#define X5W_NR 4
typedef struct { uint32_t n, smp, al, mis, unk, chg, run4, sh[7], mr[X5W_NR]; } x5w_st;
extern volatile int kib_pwr_off __attribute__((weak));
#define ENGIO_HOOK_ADDR 0xFF290C80
#define ENGIO_HOOK_ORIG 0xE5801000       /* str r1,[r0,#0x0] */
#define EDO_HOOK_ADDR 0xFF290DA4
#define EDO_HOOK_ORIG 0xE92D47FC
#define TE2R_RUN_INIT 1   /* ON, but the te2 row is written only BEFORE init (TE2_PREINIT), not at runtime */
#define E24_RUN_INIT 1   /* ON. Measured: capture ch 0x04 = 2399, prepro ch 0x17
#define E24_ON  (e24_run)
#define PROD_RUN_INIT    1
#define PROD_ON          prod_run
#define HIVT_ROWS        (LM->hivt_rows)   /* 2402 */
#define HIVT_NAT         (LM->nat->hivt)   /* 0x01BD2C78 */
#define HIVT_KEY(v)      ((((uint32_t)(v)) & ~0x40000000u) == HIVT_NAT)
#define E24_REDIR_ADDR   (hivt_ready)
#define HIVT_NEW(old)    (hivt_addr | (((uint32_t)(old)) & 0x40000000u))
#define PSET_N    9
#define stair_cur (lm_p84(LM))   /* 08184 of the active mode, read live: a copy of ARM_ROWS - 1 taken at arming would go stale on a 24p <-> 25x switch */
#define DSET_N 5
#define DSET_DELTA lm_dset_delta(LM)   /* per-mode delta; 0x42A = 2344 - 1278 gives a 2340-row output */
#define DSET_KEY(v)  (((((uint32_t)(v)) >> 16) >= LM->nat->dset_lo) && ((((uint32_t)(v)) >> 16) <= LM->nat->dset_hi))
#define DSET_MAP(v)  (((((uint32_t)(v)) >> 16) + DSET_DELTA) << 16 | (((uint32_t)(v)) & 0xFFFFu))
#define H3_KEY(v) lm_h3_key(LM, (v))   /* 1x3 with the 24p ratio has HEAD3 0x93A (= RAW_V 2362) */
#define H3_NEW  lm_h3(LM)   /* = 08184 + 43 = 0x930 */
#define H4_NAT  (LM->nat->h4)   /* 0x527 */
#define H4_NEW  lm_h4(LM)   /* = ARM_ROWS+1 = 08184+2 = 2295 */
#define PSET_KEY(v)  lm_pset_key(LM, (uint32_t)(v))   /* hi16 0x524..0x961 */
#define PSET_MAP(v)  ((stair_cur << 16) | (((uint32_t)(v)) & 0xFFFFu))
#define ROV_HOOK_ADDR 0xFF290F9Cu
#define ROV_HOOK_ORIG 0xE8900006u        /* ldm r0,{r1,r2} */
#define ROV_MAXPAIR   512                /* ROM list 0xFF95BCD0 has 196 pairs and C0F37AD0 is at position 146: a limit of 128 never substituted it */
#define RC_N 32
#define RC_LEARN 2u   /* not 8: with 8 the last timeout hit frame 8 (learning phase, our hooks 320 us) */
#define RC_P 6
#define RQ_N 12u
extern volatile int crop_aclive __attribute__((weak));
extern int crop_mood_hfr(int cfg) __attribute__((weak));
extern volatile uint32_t crop_ac_lhit __attribute__((weak)), crop_ac_lmiss __attribute__((weak)), crop_ac_mism __attribute__((weak));
extern volatile uint32_t crop_ac_mnew __attribute__((weak)), crop_ac_mfull __attribute__((weak)), crop_ac_mchg __attribute__((weak)), crop_ac_mlong __attribute__((weak)), crop_ac_fl __attribute__((weak));
#define CM_PH_S 20u
#define CM_RN 24u
typedef struct { uint8_t post, s; uint16_t pyr, n27, wmax, hit, miss, mism, mnew, mfull, mchg, mlong, fl; } cmph_t;
extern void AbortEDmac(unsigned int channel);
#define HK_N 14
#define WL_N 64
typedef struct { uint32_t n, canon, hk; uint32_t b[WL_N], t[WL_N], d[WL_N]; } wl_t;
#define RT_CPRIO 0x0F   /* original ML compress_task priority (= Evf); lvfix sets mlvl_cprio 0x10 at load */
#define PYR_REP_MAX 3u
#define PYR_BAD_SEC 3u
#define K4_N 12u
#define K4_Z 2u
extern void edmac_raw_slurp(void *dst, int w, int h);
extern void raw_lv_vsync(void);
#define R5_TTLMAX 39500u   /* REC with preview only when RD end + T_c <= this (us after STOP); measured: 16:9 3.3K breaks from 41.2 ms, OK <= 40.4 */   /* 16:9 Full REC with preview during REC overloads the bus (measured) - experiment only */
#define R5_RDLATE 5000u   /* us: frames went incomplete (10/10) with RD 5.09-5.16 ms after the ISR, normal clips max 4.45 ms => recording safeguard */
#define A3_TAIL 32u     /* rows: counted as aligned at the x1 STOP (1x3 REC measured: normal >= 2375 of 2400) */
#define A3_WIN  1500u   /* us: completion right after the x1 STOP */
#define A3_RN   64u
typedef struct { uint16_t r0, rsl, tin, trd, trde, tsl, tc; uint8_t fl, nc; } a3e_t;
#define A3F_RUN0  1u   /* ch4 running at the STOP */
#define A3F_RUNSL 2u   /* ch4 running at the ML slurp */
#define A3F_SLWAB 4u   /* SLW aborted ch4 at the slurp */
#define A3F_OG2   8u   /* preview from RAM running */
#define A3F_FIRE 16u   /* 1x3 live preview (FIRE) running */
#define A3F_ARM  32u   /* ch4 armed by us at this STOP (lvfix_a3_arm) */
#define A3F_ABST 64u   /* a capture still running at the STOP was aborted before arming */
#define A3F_REC 128u   /* x1 STOP during REC */
#define lvfix_a3_arm 1u   /* decided (constant) */   /* arm ch4 at the x1 STOP with the 2.46 preview from RAM (decided [M FX951 + FX952]: with OG2PF 0/693 lost) */
#define lvfix_og5to 1u   /* decided (constant) */   /* default 1 (measured: 0 waits ended before the deadline; where the RD is cut: OG5RZ / OG5SV) */
#define lvfix_og5rs 1u   /* decided (constant) */   /* default: product set */
#define OG5RS_US 40u
#define lvfix_og5rv 1u   /* decided (constant) */   /* default: product set */
#define lvfix_og6rw 1u   /* decided (constant) */   /* default: product set */
#define lvfix_og7ed 1u   /* decided (constant) */   /* default: product set */
#define lvfix_og8c4 1u   /* decided (constant) */   /* default: product set */
#define lvfix_og9pf 1u   /* decided (constant) */   /* default: product set */
#define lvfix_og11lr 1u   /* decided (constant) */   /* default: product set */
#define OG12_DL 2750u   /* us after the x1 STOP: late */
#define lvfix_og13lv 15u   /* decided (constant) */   /* default: product set */
#define OG13_LV(b) ((lvfix_og13lv & (b)) && !RECORDING && !fx_pwr_ev && og2_on && og2_k == 3u && a3_on && e3_done >= 4u && !lvfix_on && !(*lvdbg_lvd->ps).on && lv_dispsize == 1)
#define lvfix_og14pk 1u   /* decided (constant) */   /* default: product set */
#define OGR_N 80u
#define lvfix_es246 1u   /* decided (constant) */   /* default 1: without it the late ML slurp tears recorded frames (2 per 5 s clip, measured) */
#define lvfix_og2db 1u   /* decided (constant) */
#define lvfix_a3off 1u   /* decided (constant) */   /* default: product set */
#define A3X_N    32u     /* lists per frame (+ marks of our hooks: 0xA0 end of our x1 STOP hook, 0xA1 / 0xA2 latch hook e2_hookA start / end, 0xA3 end of our START hook;
#define A3X_LN   32u     /* distinct list addresses (id 255 = table full) */
#define A3X_TMAX 6000u   /* us after the x1 STOP */
#define SLW_WAIT_US 150u
#define R59_US() MEM(0xC0242014u)   /* raw 20-bit us counter (timing frames) */
#define KB_TAIL 350u   /* us: SW tail after the HW end of compression (mlv_lite releases the resources later): wake-up + TTL_Stop, measured 34 + 225 */
#define KB_REZ  200u   /* us: margin */
extern void (*task_dispatch_hook)();
#define FIRE_FULL_MIN 20u
#define LVG_GAP_MS 5000u    /* a source other than the last reinit (and the watchdog always) only after 5 s = the same failure is not repaired twice */
#define LVG_MAX_MIN 6u      /* cap of reinits per 60 s from all sources (1..8; loop guard); currently max bs 2 + LAD 3 or PR 3 */
#define LVG_WD_MAX 3u       /* watchdog: cap of reinits per LV session (lv edge 0->1 / Crop mood change) => GIVEUP */
#define LVG_CHK_MS 3000u    /* FIRE health check after a reinit */
enum { LVG_BOOT = 0, LVG_PR, LVG_LAD, LVG_OFF, LVG_WD, LVG_PLAY, LVG_TEST, LVG_SRC_N };
extern volatile int lvfix_dbgkit;
extern volatile uint32_t __attribute__((weak)) crop_e1[32];
extern WEAK_FUNC(ret_0) uint32_t * crop_rec_sio_stats(void);
#define RS_START_N 4u
#ifndef LVFIX_BUILD
#define LVFIX_BUILD "dev"   /* the build ID is supplied by the Makefile from `git describe` */
#endif
#define SK_OK() (rs_n <= RS_START_N)
#define SK_MODE() (lvfix_on || (&crop_preset_index && lv_dispsize == 1 && (crop_preset_index == 0 || (&crop_mood_hfr && crop_mood_hfr(0)))))
#define S4_N 12
#define RG_N   450u
#define RG_CH  7u
typedef struct { uint32_t kind, fi, trig, end, tot; uint32_t dt[RG_N]; uint32_t p[RG_N][RG_CH + 1]; uint8_t a[RG_N]; } rg_t;
#define SV_NO_CH4AB 8u   /* no ch4 abort (raw OFF) - only count when ch4 is running */
#define SV_NO_870   16u  /* do not write 38870/3887C (copy A->B) - skew 0 */
#define SV_TB     1024u  /* recipe S0 (DSUNPACK 08060, port 2), only Shrek IN-B -> IN-A (3801C=0x22, fall back to A) */
#define TB_ON() (ser_on && (ser_fl & SV_TB))
#define SV_SEQ    4096u  /* source = sequence of decoded frames (ser_seq[e3_done % ser_seq_n]) */
#define SV_LIVE   8192u   /* source = ML RAW buffer from row 0 (last live frame, real colours) - no checkerboard */
#define SV_EXT_SRC  32u  /* source = decoded MLV frame (ser_ext), not the checkerboard */
#define SER_ALTREG(r) ((r) == 0xC0F3845Cu || (r) == 0xC0F3847Cu || (r) == 0xC0F3848Cu || (r) == 0xC0F384ACu || (r) == 0xC0F384BCu || \
                       (r) == 0xC0F384DCu || (r) == 0xC0F384ECu || (r) == 0xC0F3850Cu || (r) == 0xC0F3851Cu || (r) == 0xC0F3853Cu)
typedef struct { uint16_t tp, pk; int16_t ee; uint8_t tq, tl, eh, ne, nl, rb; } rbu_t;
#define RB_ACC(s, m, v) do { (s) += (v); if ((v) > (m)) (m) = (v); } while (0)
#define OG8_SH(r) (*(volatile uint32_t *)(MEM(0x29B84u) | ((r) & 0x3FFFFu)))   /* Canon register shadow (ROM FF290D1C) */
#define E12_N 1200
#define E14_REG(r) ((r) == 0xC0F37000u || (r) == 0xC0F37004u || (r) == 0xC0F37008u || (r) == 0xC0F37010u || (r) == 0xC0F3702Cu || (r) == 0xC0F37074u)
typedef struct { uint8_t idx; uint32_t r6804; uint16_t s, c, lcd, f2d, f2n; } hp1_set_t;
#define HP1_S_NAT  656u            /* native 720p SSLT (+0x1C of ROM 0xFF967D5C) */
#define HP1_VN     27u             /* te2 (2,4) V fraction without the decimation (R-B): C x 27/80 LCD rows */
#define HP1_VD     80u
#define HP1_F2     (0x41E4C284u + 2u * 0x38u + 0x28u)   /* FACE2: EEKO FACE row 2 (slot 2 = 720p x1) +0x28 V large, uncached alias (like FACE1 row 5) */
#define NAT_HP1    3u              /* nat_own: te2 (2,4) owner */
#define HP1F_WIN 2048u   /* full-scan calls after an init event (~170 frames at 12 lists / frame) */
#define HP1F_WIN0 24u    /* full-scan calls when HP1 is armed again (2 frames; the known lists are forgotten) */
#define HP1F_KN  32u     /* list addresses seen without a key (12 lists / frame; room for double-buffered RAM lists) */
#define FH_N0    692u                 /* rows of Canon's 720p V-table (desc yb 0x2B3 + 1) */
#define FH_NMAX  1028u                /* buffer rows = max 08184 + 1 of hp1_sets (45 fps 1027); fh_build refuses a larger set */
#define FH_DESC  0x00032F5Cu          /* V descriptor (RAM, data image ROM 0xFFA2371C) */
#define FH_STOP  0xFF966940u          /* 720p STOP list (pointer in RAM 0x33058); Canon aborts ch 0x18 only after it (FF49AE9C) */
enum { FH_SEEN = 0, FH_SUB, FH_LSRC, FH_NOTAB, FH_M84, FH_STALE, FH_BUILD, FH_RES, FH_TAB, FH_CSRC,   /* 0..9 */
       FH_RBBAD, FH_VBAD, FH_PASS, FH_PASSYB, FH_STOPC, FH_DEFER, FH_NIDX };
#define FH_WORDS (4u * FH_NMAX + 8u)
#define PL7_STOP  0xFF966940u   /* 720p STOP list (ROM; pointer in RAM 0x33058) */
#define PL7_START 0xFF9668D8u   /* 720p START list (ROM) */
enum { PL7_SEEN = 0, PL7_SEENC, PL7_RB, PL7_DSUP, PL7_RS, PL7_RSMS, PL7_RSBAD, PL7_H, PL7_STALL, PL7_PROG, PL7_N };
#define LFP_STEADY 24u
#define TE2R_BASE 0x01E4C52Cu
#define TE2_LCD_I 1u   /* te2 row of the LCD at x1 = (mi1 1, mi2 4), measured; other j = HDMI / AV outputs (see ctl_apply) */
#define TE2_LCD_J 4u
#define TE2_ZOOM_LCD_J 0u   /* in zoom the LCD reads (5,0) at x5 / (6,0) at x10 (measured; VramType 0 => mi2 0 in zoom);
#define TE2R_VIN  (lm_te2->dev_v)   /* height of the develop output of the mode the te2 row is written for (the selected target) */          /* +0x08 = resizer input (native 1274) */
#define TE2_SZ 0x1FB8u   /* 6*0x488 + 4*0xE8 + 0xE8 */
#define MEM1_LOW 0x01E00000u   /* physical addresses below the EEKO regions = heap / AllocateMemory; above = Canon image memory (shoot / SRM) */
extern volatile uint32_t kib_r1_st __attribute__((weak));
extern volatile uint32_t kib_r1_copy __attribute__((weak));
#define SSD_HOOK_ADDR 0xFF183EC0u   /* 2nd instruction after BL 0xFF342DF4 (0xFF183EBC is left free for the pyramid write-side hook) */
#define SSD_HOOK_ORIG 0xE5900014u   /* ldr r0,[r0,#20], read from ROM1.BIN; ssd_hook uses only regs[4], which this instruction does not change */
#define SSD_OBJP      0x00026408u   /* literal [0xFF183B44]: fallback pointer to the handle */
#define SSD_NAT_V     1274u         /* slot k1 +0x144, read from ROM */
#define SSD_RUN_INIT  3             /* 0 = passive, 1 = V 1080, 2 = V 2154, 3 = V DEV_V */
#define SSD_N 6
#define SSD_F 16
#define DUMP_W 720
#define DUMP_H 480
extern int get_global_draw(void);
extern int gui_state, lv_paused, mirror_down;
#define HW_OUT (lcd_out ? lcd_out : lm_hw_out(lm_te2))   /* LCD output height from te2 (= mode of the next / running init) */
#define HW_W 720u
#define SEDC_W    11u          /* p3[0..10] = exactly the range the worker reads */
#define SEDC_FIX  8            /* first N calls */
#define SEDC_LAST 8            /* last N (ring buffer) */
#define SEDC_SL   (SEDC_FIX + SEDC_LAST)
#define PYA_GR    0xFF16609Cu      /* cmp r6,#17  (GetRead) */
#define PYA_GR_O  0xE3560011u
#define PYA_AW    0xFF165E3Cu      /* ldr r2,[r2,#0]  (AllocateWrite) */
#define PYA_AW_O  0xE5922000u
#define DEVA_BASE 0x4C580000u      /* free area of pool A (canary GAP 0x4C580000..0x4CE00000) */
#define DEVA_SIZE (LM->dev_buf)       /* >= (2266+1) x 3808 = 0x83B9A0 */
#define DEVB_MV   1
#define DEVB_BASE 0x51680000u
#define SED_ADDR 0x000125F8u        /* 0xFFA02DB8 - RAM_OFFSET 0xFF9F07C0 */
#define SED_CH   10u
#define SED_RING 12
#ifndef DUMP_W
#define DUMP_W 720
#endif
#ifndef DUMP_H
#define DUMP_H 480
#endif
extern void gui_uilock(int what);
#define TE2S_N 20   /* saved: crop +0x20..+0x2C, H decim/fraction +0x30/+0x38/+0x3C, topology +0xD0, inst1 H +0x10/+0x14, window +0x58..+0x64 */
#define H2_NROW 4u
typedef struct { uint16_t kx0, ky0, kw, kh, kvin; uint8_t d0; uint16_t wx, wy, ww, wh; uint8_t hn, hd, vn, vd; uint16_t W, H, x, y; uint32_t gate; } h3s_t;
#define H3_N 8
typedef struct { uint8_t d0; uint16_t i1hd, i1vd, wx, wy, ww, wh; uint8_t hn, hd, vn, vd; uint16_t W, H, x, y; uint32_t gate; } h4s_t;
#define HV8_ADDR 0xFF512C14u   /* FUN_00512c14: push {r0-fp,lr} (ROM1.BIN); I-cache idx 0x400, not shared with any other ROM patch */
#define HV8_ORIG 0xE92D4FFFu
#define H8B_US 40000u   /* time budget of the band per rl_task tick (us). Smaller budgets stretch the repaint: 2000 => ~5 s, 6000 => 1.0-3.0 s (30-100 MB/s)
#define H4W_N 14u
enum { W_I2VN, W_I2VD, W_I2HN, W_I2HD, W_I1HD, W_I1HN, W_I1VN, W_I1VD, W_VIN, W_D0, W_WX, W_WW, W_WY, W_WH };
#define FX17_D0 0   /* 0 = canvas topology stays native; 1 = +0xD0 = 0 as in Canon x10 */
#define FX19_I1 0   /* 0 = inst1 stays active: in x1 the canvas takes its input from inst1 (topology 3, block 0x20); with inst1 bypassed it got no data */
#define FX8_SRC 0   /* 0 = Canon crop source 0x10 (= input EDMAC, not inst2); 1 = source 6 (inst1 H output) */
#define EEKO_CROP_A (0x01E176B8u | 0x40000000u)   /* uncached alias */
#define EEKO_CROP_ORG 0x2D06D001u
#define EEKO_CROP_NEW 0x2D01D201u
#define EEKO_SRC_A (0x01E176BCu | 0x40000000u)   /* uncached alias */
#define EEKO_SRC_ORG  0x2010D108u
#define EEKO_SRC_NEW  0x2006D108u
extern int __attribute__((weak)) crop_rec_ratio(void);
#define FX7_X0 278u   /* = recorded RAW x 432 - 154; aligning to 288 (multiple of 32) did not help a stalled LCD, so alignment is not the cause */
#define FX7_SCALE 1   /* 1 = 16:9 crop + scaling to 720x399; 0 = crop only, scaling as for the other ratios */
struct c13x { uint16_t x0, y0, w, h, hdec, hn, hd, vdec, vn, vd; };
#define EEKO_REL_A1 (0x01E17A28u | 0x40000000u)   /* uncached alias */
#define EEKO_REL_O1   0xD0012805u
#define EEKO_REL_N1   0xD2012805u
#define EEKO_REL_A2   (0x01E17A2Cu | 0x40000000u)   /* uncached alias */
#define EEKO_REL_O2   0xD1252806u
#define EEKO_REL_N2   0xD1252801u
#define FX21_REL 0   /* 0: canvas release needs +0xD0 = 0; the canvas then writes its 1920 px output over the LCD (pink stripes) */
#define EEKO_L1_A (0x01E18B08u | 0x40000000u)   /* uncached alias */
#define EEKO_L1_O 0x2806D001u
#define EEKO_L1_N 0x2801D201u
#define EEKO_L2_A (0x01E18B10u | 0x40000000u)   /* uncached alias */
#define EEKO_L2_O 0xD1092800u
#define EEKO_L2_N 0xBF002800u
#define FX25_LREL 1   /* 1 = crop release in the LCD branch */
#define TL_N 900u
#define GAP_BASE 0x4C580000u   /* rest of the free area of pool A after the new pyramid */   /* candidate for L0 of set A (inside pool A) */
#define GAP_END  0x4CE00000u
#define GAP_N    8u
typedef struct { uint32_t absolute, relative, absolute_avg, relative_avg, microseconds; } cd_tl_t;
extern volatile int __attribute__((weak)) ml_fatal_state;
#define FATAL_UP (&ml_fatal_state && ml_fatal_state)
#define MSK_RAW_X0  154
#define MSK_LCD_X0  3
#define MSK_TOP     ((int)(480u - HW_OUT) / 2)   /* 98 */
#define MSK_H       ((int)HW_OUT)                /* 283 */
#define RL_CROP_X0 238
#define NAT_C169 2u
#define C169_Y0  96u           /* first recorded row in the develop buffer (RAW 133 - 37) */
#define C169_H   1080u         /* recorded rows, 16:9 */
#define C169_W   1904u         /* crop input width = te2 +0x00 native (input EDMAC) */
struct c169_set { uint16_t v[10]; uint16_t out; uint16_t msk; uint32_t sig; };
extern int __attribute__((weak)) crop_mood_c169(void);
extern volatile int __attribute__((weak)) crop_reinit_now;
#define c169_log(now, what) DIAG_LOG(LVFIX_LOG_C169, (now), (uint32_t)(what), 0)   /* log line = kit (c169_log_k), the product only has the tap */
#define C169H_SHIFT (96u * 3808u)   /* variant 1: input shift = 96 lines x pitch of 1904 px (0x59400 B, 32 B aligned) */
#define C169H_GATE  0x04370F00u     /* C0F04010 of the 1920x1080 canvas (on (1,0) only with the target set; native 04370CA8, measured) */
#define C169H_NW    7
#define c169h_log(now, what) DIAG_LOG(LVFIX_LOG_C169H, (now), (uint32_t)(what), 0)   /* log line = kit (c169h_log_k), the product only has the tap */
#define C169_HOLD_MS 6000u   /* the longest regular wait: player preparation <= 3 s + crop_rec 1.3 s + te2 wait 0.4 s */
#define HD7_W  1280u   /* canvas width = HDMI buffer pitch of (2,0) */
#define HD7_BH 540u    /* HDMI buffer rows in 720p */
#define HD7_VN 9u      /* canvas V fraction: 1280 x 0.75 x DEV / 1904 = VIN x 0.4496 */
#define HD7_VD 20u
extern void console_puts(const char *str);
extern const char *get_assert_msg(void);
#define CS_W 80u
#define CS_H 21u
#define RL_HIST 32768u
#define RL_MS   15000u
#define FLK_PTR   (0x000263B4u + 0x18u)
#define FLK_NOP   0xFF33BB88u
#define WD_NR 19
#include "lvfix_zb.h"
#define lvg_log(now, src, why, what) DIAG_LOG(LVFIX_LOG_LVG | (int)(((uint32_t)(src) & 0xFFu) << 8), (now), (why), (uint32_t)(what))   /* the log line is in the kit (lvg_log_k), the product only has the tap */
#define SWP_N 32u
extern int handle_common_events_startup(struct event * event);
extern int config_autosave, module_autoload_disabled;
extern int GetBatteryLevel(void), GetBatteryPerformance(void);
#define KG_N 10
typedef uint32_t (*kg_fn)(uint32_t, uint32_t, uint32_t, uint32_t);
#define KG_GATE(i) static uint32_t kg_g##i(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { \
    if (kg_on || (kg_test_task && (void *)current_task == kg_test_task)) { kg_blk[i]++; return 0xFFFFFFFFu; } \
    kg_pass[i]++; return ((kg_fn)kg_tgt[i])(a, b, c, d); }
#define FX8_OK2_MS  8000u   /* stage 2: this long after a bounce without a new stall = resolved (bounce ~1-2 s + 6 s of operation) */
#define FX8_NB      3u      /* cap of reinits with the patch per power-on (protection against a loop) */
#define FX8_OFFWIN_MS 15000u
#define FX8_OFFN      7u   /* ~1.4 s (in native mode ch5 otherwise changes the buffer every frame, measured 77-150 changes per window) */
#define lad_off_log(now, what, p) DIAG_LOG(LVFIX_LOG_LADOFF, (now), (uint32_t)(what), (p))   /* the log line is in the kit (lad_off_log_k); the product only has the tap */
#define fx8_lad_log(now, what, p) DIAG_LOG(LVFIX_LOG_FX8LAD, (now), (uint32_t)(what), (p))   /* the log line is in the kit (fx8_lad_log_k); the product only has the tap */
extern int kib_global_draw_lv(int on) __attribute__((weak));
#define bs_regs_log(why) DIAG_LOG(LVFIX_LOG_BSREGS, (uint32_t)(why), 0, 0)   /* the log line is in the kit (bs_regs_log_k); the product only has the tap */
#define bs_ref_save() DIAG_LOG(LVFIX_LOG_BSREF, 0, 0, 0)   /* the log line is in the kit (bs_ref_save_k); the product only has the tap */
#define BE_N 96
#define BE_NOTIFYBOX ((uint32_t)&NotifyBox)   /* sd_uhs message = nop during the boot screen; address from the symbol */
#define INTRO_THANKS_MS 1500
#define INTRO_MIN_MS    3000
#define IS " \x87 "   /* name separator: small centred dot (glyph 0x87 of the ML RBF fonts term12 / argnor23); a separate literal, so the hex escape never runs into a name */
#undef IS
extern void __attribute__((weak)) boot_screen_led(int on);
#define IA_FILE "ML/MODULES/LVFIX.MO"
#define IA_LEN  (720 * 480 + 4)
#define BS_OG_CAP 9000u
#define LCK_MIN_MS 10000u
#define PLY_ADDR 0xFF511004u
#define PLY_ORIG 0xE92D4070u   /* push {r4,r5,r6,lr} - checked against the ROM dump */
#define E4_EXTRA 32u   /* ch13/14 stop at L0 row ~2271 (0x0BEDFF00) every frame => Shrek waits for more rows (flush) */
#define E3_SHIFT 300u    /* source shift in rows */
#define JR_N 256u
#define W(a, v) hw_w((uint32_t)(a), (uint32_t)(v))
#define WL(a, v) wl_w((uint32_t)(a), (uint32_t)(v))
#define D4_N 48
#define E18_CH 0x2Au   /* Canon uses 0x28 in LV (C0F05040=0xC every frame) => free idx 14 (edmac-memcpy.c 5D3: read 0 5 7 11 14 15) */
#define E18_BASE 0xC0F30A00u
#define E7_NR (sizeof(e7_r) / 4)
#define E10_PAT 4   /* 4 = checkerboard (e39_buf); 3 = 4 packings x 2 brightness levels; 2 = diagnostic pattern (13 brightness bands in 5D3 packing); 1 = stripes 0x00/0xFF; 0 = live RAW +300 rows */
#define E21_DS 1   /* 1 = unpacker 08060 (Canon RAW processing), 0 = UNPACK24 08070 */
#define E23_FMT 0x20u   /* raw_twk.c MODE_14BIT=0x20 (ML raw buffer); 0x30 = output of the lossless decoder */
#undef W
#define PF_N 283
typedef struct { const char *name; uint32_t fl, frames, r70, r7C, xreg, xval; const uint32_t *xl; } ser_var_t;
#define R7C_P43 ((16u + 486u) << 16 | 16u)
#define R70_T1  0x08E701E6u
#define SER_PH(...) snprintf(ser_ph, sizeof(ser_ph), __VA_ARGS__)
#define OT_MAX 224
#define CAP_L0  (2368u * 512u)
#define CAP_DEV (142u * 3808u)
#define CAP_V   (1440u * 486u)
#define SV_PROG_MS 2000u   /* >= 14 frames at 7.4 fps, 120 at 59.94 */
#define PS_HW_ARMED() (e38_cont || e2_arm || e2_state || e3_left || e3_route)   /* the memory source path still redirects something */
typedef struct { uint32_t n, ms, al, jobs, c3c, f[4], run13, run14, run4, smp, alg, mis, unk, chg, d_n, d_0a, d_13, d_2a, d_4, sl_n, sl_b, sl_a, sl_t; } x5a_st;
typedef struct { uint32_t frames, step, v1, g8, tap, p, h, p1s; int32_t r0; } a1e_cfg_t;
#define o4l_log(now, end) DIAG_LOG(LVFIX_LOG_O4L, (now), (end), 0)   /* the line is formatted by the kit (o4l_log_k), the product only taps */
#define a1a_log_on(now) DIAG_LOG(LVFIX_LOG_A1ALON, (now), 0, 0)   /* the line is formatted by the kit (a1a_log_on_k), the product only taps */
extern WEAK_FUNC(ret_0) int kib_hdmi_full_on(void);
extern WEAK_FUNC(ret_0) int kib_hdmi_full_count(void);
extern WEAK_FUNC(ret_0) int kib_cropmarks_cfg(void);
extern WEAK_FUNC(ret_0) int kib_menu_hdmi_fit_count(void);
extern volatile int __attribute__((weak)) lvinfo_zoom_hide;
extern void __attribute__((weak)) lvinfo_zoom_clear(void);
typedef struct { int a, b, h3, hi; } p25p_t;
typedef struct { void *address; int depth_type, is_not_16bpp, x_2, x_1, x_mul, y_2, ysize_raw, y_mul; } dec_args_t;
#define DEC_SETUP   ((void (*)(dec_args_t *, void (*)(int *), void (*)(int *), int *, int *))0xFF3D3F04u)
#define DEC_START   ((int (*)(struct memSuite *))0xFF3D3FCCu)
#define DEC_CLEANUP ((int (*)(void))0xFF3D4130u)
#define RES_TRYLOCK ((int (*)(void *))0xFF2958CCu)
#define D_PITCH 3640u
#define D_ROWS  2342u
#define SMP_N 112
#define SN_N 704
#define DEC_AP_N 4   /* only [0] is used (C0F08BF0 in ser_dec_live); the SN_N (704) capacity of the old list experiments: git log -S dec_ap_n */
#define RR_TEXT "Saving..."   /* TODO: replace with an icon */
extern int kib_notice(const char *txt) __attribute__((weak));
#define RR_CAP_MS     15000u   /* cap (safety limit) */
#define RR_CAP_FIN_MS 35000u   /* cap while mlv_lite has not finished the clip end (SD writer up to 30 s); mlv_lite would not start REC anyway (key only from RAW_IDLE) */
#define RR_FIRE_N     12u      /* full develop frames in a row (12 / 23.976 fps = 0.5 s) instead of the 1 s window of pr_state (2.2 s) */
extern int mlvl_rec_state(void) __attribute__((weak));
#define KY_W 0x1C   /* white cover text (index unused by Canon) */
#define KY_G 0x1D   /* grey subtitle */
enum { KE_REC = 0, KE_LV, KE_RESUME, KE_MENU, KE_ZOOM, KE_ZRAM, KE_APPLY, KE_N };
extern int lvplay_busy(void) __attribute__((weak));
#define BL_AUTO_MS 6000u   /* AUTO cover only this long after a transition edge (never in the middle of shooting) */
#define A1_BOOT_N 12u
#define ky_flush() DIAG_LOG(LVFIX_LOG_KRYT | (1 << 8), 0, 0, 0)
#define ky_log(why, now) DIAG_LOG(LVFIX_LOG_KRYT | (0 << 8), (uint32_t)(why), (now), 0)
#define ky_cfg_log(now) DIAG_LOG(LVFIX_LOG_KRYT | (2 << 8), (now), 0, 0)
extern volatile uint32_t mlvl_qrec[3] __attribute__((weak));
#define HT_N 30
typedef struct { uint32_t t, ch4st, ch4p, ch4sz, r6804; uint16_t sw, full; uint8_t menu, gm, lvp, fz, lcd, dvd, s13, s14, r13, r14, m18, c13, c14; uint32_t p13, p14, h18; uint16_t lmax; } ht_t;
#define TSR_N 256
typedef struct { uint32_t t; uint16_t om, mean; uint8_t o26, late, pyr, k1, k3, tmp, fl, pad; } tsr_e;
#define TSR_BUF_SZ 5400
#define CR86_GM() (*(volatile int *)0x26574)   /* 5D3 consts.h CURRENT_GUI_MODE (= lvplay PL_GUIMODE; measured 86 for the whole session) */
extern uint32_t LCD_Palette[];
#define X5_SED_N 32
#define X5TA_TAB (0x41E4C284u + 5u * 0x38u)
#define FACE1_ROW (X5TA_TAB + 0x20u)
#define X5T_N 6
#define X5T_NO 20   /* + V input/crop +0x08/+0x0C/+0x2C (L1 out 376 rows), crop x0/y0 +0x20/+0x24, canvas y/x +0xE0/+0xDC first (restored to y 0, x 150 before the ratios) */
#define X5R_N 48
typedef struct { uint32_t t, req, apl, te2, act, a08, r1a, r94, r10c0, r1192c, rhist, dmv, ssd, sl; } x5r_t;
typedef struct { uint16_t set, w, h, hn, hd, vn, vd, W, H, x, y; } x5h_t;
#define X5H_N ((int)(sizeof(x5h_tab) / sizeof(x5h_tab[0])))
typedef struct { x5h_t g; uint16_t p, q, rows, y0, ch, la, lb, out; } x5z_t;
#define X5Z_N ((int)(sizeof(x5z_tab) / sizeof(x5z_tab[0])))
extern int __attribute__((weak)) crop_mood_play_now(void);
typedef struct { x5h_t g; uint16_t rw, rh, fn, fd, wx, wy, ww, wh, vn, vd; } t4_t;
#define T4_NO ((int)sizeof(t4_off))
enum { OG2_OFF = 0, OG2_ON = 1, OG2_STOP = 2, OG2_FAULT = 3 };
#define OG2_CALM_MENU 300
#define MO1_MS 400u
#define OG2_RDROWS 1350
#define og2_log_stop(now, kill) DIAG_LOG(LVFIX_LOG_OG2 | (0 << 8), (now), (kill), 0)
#define OG2_BOOT_N (og2_k == 1u ? 6u : 12u)
#define og2_log_nelze(now, cpi, raw) DIAG_LOG(LVFIX_LOG_OG2 | (1 << 8), (now), (uint32_t)(cpi), (uint32_t)(raw))
#define og2_log_snelze(now, k, r) DIAG_LOG(LVFIX_LOG_OG2 | (2 << 8), (now), (k), (uint32_t)(r))
#define og2_log_on(now) DIAG_LOG(LVFIX_LOG_OG2 | (3 << 8), (now), 0, 0)
#define OG5_PMIN  160000u   /* us: shortest STOP->STOP period with preview during REC (6 fps 166 800) */
#define OG5_PMAX  260000u   /* us: longest (5 fps 200 200; otherwise the period measurement is invalid) */
#define OG5_TC    116000u   /* us: T_c 5.8K (measured max 115 600) */
#define OG5_TC_AF  40000u   /* us: T_c 5.7K 1.53 */
#define OG5_PMIN_AF 60000u  /* us: period 5.7K 1.53 (15 fps 66 650) */
#define OG5_PMAX_AF 75000u
#define OG5_TC_A3   26000u
#define OG5_PMIN_A3 38000u
#define OG5_PMAX_A3 46000u
#define OG5_REZ_A3  1500u   /* us: 2.46 (OG5RZ; measured min. compression end -> STOP 1.69..1.81 ms, FX957 + FX1021) */
#define OG5_REZ     3000u   /* us: TTL end before the next STOP (compress_task wakeup + RD abort + STOP criterion - 0.8 ms) */
#define OG5_DLMIN  12000u   /* us: deadline never before the end of RD Centre (~STOP + 11 ms) */
#define OG5_PMINC 130000u   /* us: shortest period with preview during REC (7.4 fps 135 100), Centre only */
#define OG5_C4N       10u   /* session frames without ch4 running at STOP before 7.4 fps Centre during REC is allowed */
#define H4B_N 6u
extern WEAK_FUNC(ret_0) int get_movie_cropmarks_rect(int *x1, int *x2, int *y1, int *y2);
#define HD7_NB 6u
extern volatile int __attribute__((weak)) ui_hszoom, ui_hszlvl;
extern void set_lv_zoom(int zoom);
extern int is_manual_focus(void);
extern int liveview_display_idle(void);
#define HZ_MS 400u
extern int crop_preset_index __attribute__((weak));
extern volatile int crop_ph_nat __attribute__((weak));
extern volatile uint32_t mlvl_e80[18] __attribute__((weak));
#define lvfix_og2pf 1u   /* decided (constant) */   /* decided [M FX952 ABAB: START -280 us, 0/693 lost]; during REC only with lvfix_es246 */
#define HF_N 2080u
#define HF_SL 4u   /* measured: bad 6076/6486 = Canon reads the table from more than 2 addresses => key by CONTENT (signature), 4 slots */
#define HF_N5 3744u
extern int GetSizeOfMaxRegion(int *max_region);
#endif
