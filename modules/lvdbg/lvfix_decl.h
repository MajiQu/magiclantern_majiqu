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
#include "boot_screen.h"   /* KIB: uvodni obrazovka jadra (prevzeti, nazev vydani, paleta) */
#include "lvfix_api.h"   /* rozhrani pro lvplay (prehravac); task/ld_dots pomucky */
#include "lvfix_mode.h"  /* deskriptor rezimu nahledu (06.10. refaktor) */
extern int __attribute__((weak)) crop_p25, __attribute__((weak)) crop_p25_req;
#define LM (lm_c)
#include <raw.h>
#define HP_HPD_HDMI 0x23E74u   /* master PROP_HDMI_CHANGE (1 = pripojeno) */
#define HP_HPD_AV   0x23E6Cu   /* master PROP_USBRCA_MONITOR */
#define HP_PDM_ZOOM 0x56424u   /* PathDriveMode+0x10 */
#define HP_PDM_OUT  0x5643Cu   /* PathDriveMode+0x28 = OutputType cesty (0 LCD, 1/2 AV, 3/4 HDMI 1080, 7/8 480p/576p) */
extern int __attribute__((weak)) crop_mood_hdmi2(void);
#define lvfix_on (lvfix_cfg && !lvfix_hold && !lvfix_ext13 && lvfix_tgt13())
#define PN_DN 96
enum { LGP_80, LGP_88, LGP_94HI, LGR_80, LGR_88, LGR_90, LGR_94 };
#define PN_H() ((pn_94 >> 16) & 0x1FFFu)
struct hw_geo {
    int kind;                                          /* LVM_13 / LVM_NAT */
    uint32_t (*pad)(int k);                            /* hodnoty IN-A (LGP_* / LGR_*) */
    uint32_t (*rd_yb)(uint32_t yb);                    /* radku RD e2_hook (yb = 1x3 hodnota podle buildu) */
};
extern int crop_mood_og(int cfg) __attribute__((weak));
enum { OG5_ACT = 0, OG5_STOPS, OG5_RES, OG5_SKTTL, OG5_SKWAIT, OG5_RDS, OG5_RDD, OG5_RDSUM, OG5_RDMAX, OG5_WN, OG5_WSUM, OG5_WMAX, OG5_GRD, OG5_GDL,
       OG5_ABORT, OG5_RBSKIP, OG5_LSKIP, OG5_E11SK, OG5_TRMIN, OG5_TRN, OG5_TEAR, OG5_SRC, OG5_DL, OG5_FPEND, OG5_KDEF, OG5_HPBAD, OG5_PER, OG5_TCMAX, OG5_NW, OG5_WHY, OG5_C4STOP, OG5_C4SES, OG5_N };
#define hw_nat (hg->kind == LVM_NAT)
#define PL_HW_ON (lvfix_on || hw_nat || x5a1_on)
#define IS13V(v)  (lm_is(&lm_1x3_24, (uint32_t)(v)) || lm_is(&lm_1x3_25, (uint32_t)(v)))   /* 25x: zivy readout = nektery rezim 1x3 FIRE (24p / 25x) */
#include <patch.h>
#include <notify_box.h>
#include <beep.h>
#include <lens.h>
#include <edmac.h>                     /* B1406: edmac_get_info() parsuje deskriptor */
#include "lvfix_dbg.h"
#include "lvfix_diag.h"   /* UK1: diag API (kit: lvdbg slot 0, lvtest slot 1) */
#define DIAG_EV(e, t)       do { void (*const t_)(int, uint32_t) = dh_ev; if (t_) t_((e), (t)); } while (0)
#define DIAG_STOP(f, r, w)  do { void (*const t_)(uint32_t, uint32_t, uint32_t) = dh_stop; if (t_) t_((f), (r), (w)); } while (0)
#define DIAG_WIN()          do { void (*const t_)(void) = dh_win; if (t_) t_(); } while (0)
#define DIAG_START(t)       do { void (*const t_)(uint32_t) = dh_start; if (t_) t_(t); } while (0)
enum { DBG_LOG, DBG_LCDDUMP, DBG_SHREK, DBG_LAT, DBG_TASKS, DBG_FIRE, DBG_SMOOTH, DBG_FREEZE, DBG_M0, DBG_RECLOG, DBG_OSD, DBG_N };
#define DBG(i) (dbg_v[(i)])
extern WEAK_FUNC(ret_0) int mlvl_rec_cf(void);
extern WEAK_FUNC(ret_0) int crop_rec_ycut(void);
extern volatile int __attribute__((weak)) crop_x5_h169;
extern volatile int __attribute__((weak)) crop_x0_top_ap;
#define CROP_X0_TOP   50   /* = crop_rec CROP_X0_TOP: OB posun X0 UHD / 3K (UK17 konstanta, driv paka crop_x0_top) — jen log (ob_tick, kit KONFIG X0F1) */
#define CROP_X0_TOP4K 58   /* = crop_rec CROP_X0_TOP4K: OB posun X0 4K 2.71 (X0F5; driv paka crop_x0_top4k) — jen log (ob_tick, kit KONFIG X0F5) */
extern volatile int __attribute__((weak)) crop_33k_top, crop_33k_top_ap, crop_k9;
extern volatile int __attribute__((weak)) crop_33k_h1, crop_h1_cur, crop_h1_set, crop_h1_back, crop_h1_skip;
extern volatile uint32_t __attribute__((weak)) mlvl_ttl[4];
extern volatile uint32_t __attribute__((weak)) mlvl_cpk[7];
extern volatile uint32_t __attribute__((weak)) lossless_seg[8], lossless_seg_on, mlvl_wbusy[2];
extern volatile uint32_t __attribute__((weak)) mlvl_cpb[6], lossless_cbr_t;
extern volatile uint32_t __attribute__((weak)) mlvl_tc[16];
extern volatile uint32_t __attribute__((weak)) mlvl_og1[7];
extern volatile uint32_t __attribute__((weak)) mlvl_mem[11];
extern volatile uint32_t __attribute__((weak)) mlvl_bits[5];
#define FIO_CreateFile(p)         fio_create(p)
#define FIO_CreateFileOrAppend(p) fio_append(p)
#define FIO_RemoveFile(p)         fio_remove(p)
#define FIO_RenameFile(a, b)      fio_rename(a, b)
#define FIO_CreateDirectory(p)    fio_mkdir(p)
#define SSLT_HOOK_ADDR 0xFF344BD0
#define SSLT_HOOK_ORIG 0xE92D5FFF        /* stmdb sp!,{r0-r12,lr} */
#define DEV_V          (LM->dev_v)   /* = 2266, B1514: STROP — 2336 DeadLine 96 pct (B1511), 2304 DeadLine 51 pct (B1513), 2272 ~4 pct */
#define DSQ_NUM        (LM->dsq_num)  /* 16; B1520: desqueeze LCD (bylo 16/39 = 464 r.) */
#define DSQ_DEN        (LM->dsq_den)  /* 64; B1524: 16/32 (0,5 — bezpecne pasmo; 16/39 OK, 16/64+16/63 = stall) */
#define DSQ_DECIM      (LM->dsq_decim) /* 1; B1524: te2 +0x34 V decimace: 1 = /2 (nativ), 3 = /4 (B1474 /4·32/39 = 480 r. zil) */
#define SSLT_SH_V      lm_sslt(LM)    /* = ceil32(DEV_V+6) = 2272 = 71*32 (L4 142) */
#define SSL_N 8
extern int __attribute__((weak)) crop_preset_index;
extern int crop_mood_hflat(void) __attribute__((weak));
extern int __attribute__((weak)) crop_lv_target;
extern int __attribute__((weak)) crop_x5_w;
extern int __attribute__((weak)) crop_x5_w_req;
extern int __attribute__((weak)) crop_cm_norec;
extern volatile int __attribute__((weak)) mlvl_rx, mlvl_ry, mlvl_sx, mlvl_sy;
typedef struct { uint16_t set, w, h, x0, y0, cw, ch; uint8_t hd, hn, hdn, vd, vn, vdn; uint16_t out; } x5rc_t;
#define X5RC_N ((int)(sizeof(x5rc_tab) / sizeof(x5rc_tab[0])))
extern int __attribute__((weak)) crop_x5_rec_req;
extern int __attribute__((weak)) crop_x5_rec;
extern volatile int lvfix_dbgkit;
typedef struct { uint32_t w, l1, pad[5], hd, hn, hdn, vd, vn, vdn, i2n, i2d, out, sw, wd, wp, tile, lw, rz, ab, l1b, h, at, cx; } x5w_t;
#define X5WT_N 50   /* FX311: + K9 1649; X0F1: + UHD 1905, 3K 1545; X0F3: + Full half 1909, 1549; X0F4: + Half 1907, 1547; X0F5: + 4K 2025, 2029, 2027; FX633: + 4K Full ¾ 2031 */
extern int __attribute__((weak)) crop_x5_phase;
#define DEVA_BASE_X5 0x4C580000u   /* = DEVA_BASE / DEVB_BASE (definovane az u pya_apply) */
#define DEVB_BASE_X5 0x51680000u
extern void *edmac_copy_rectangle_cbr_start(void *dst, void *src, int src_width, int src_x, int src_y, int dst_width, int dst_x, int dst_y, int w, int h, void (*cbr_r)(void *), void (*cbr_w)(void *), void *cbr_ctx) __attribute__((weak));
extern void edmac_copy_rectangle_adv_cleanup(void) __attribute__((weak));
extern void edmac_memcpy_res_lock(void) __attribute__((weak));
extern void edmac_memcpy_res_unlock(void) __attribute__((weak));
#define A1T_BLK (DEVA_BASE_X5 + 0x4A4000u)
#define A1T_BLK_SZ 0x3DC000u
typedef struct { uint16_t set, h, m, nb; uint32_t xb, db, cpw, wpb, st; } o4p_t;
#define X5_X0(w) ((w) == 1905u || (w) == 1545u || (w) == 1909u || (w) == 1549u || (w) == 2025u || (w) == 2029u || (w) == 2031u)   /* X0F3: + Full half (krok 9); X0F5: + 4K Full / Full half; FX633: + 4K Full ¾ */
#define X5_X0H(w) ((w) == 1907u || (w) == 1547u || (w) == 2027u)   /* X0F5: + 4K Half */
#define X5_HALF(w) ((w) == 1637u || X5_X0H(w))   /* X0F4: sady Half (1 blok bez kopie R, Half-lean HL1, spolecna pojistka hl_off) */
#define X5_4K(w) ((w) == 2025u || (w) == 2029u || (w) == 2027u || (w) == 2031u)
#define O4L_SET(w) ((w) == 1639u || (w) == 1643u || (w) == 1803u || (w) == 1649u || X5_X0(w) || (X5_HALF(w) && !hl_off))   /* X0F4: Half = 1637 + X0 Half */   /* X0F1: + X0 Full (lean jako 1803) */   /* HL1: + Half (W 2176), dokud pojistka hl_off nezasahla */   /* FX311: + K9 (W 1760 jako K5) */   /* FX237: sady s O4-lean (W 1760, radek 3080 B; 1799 = 3.5K bez lean); FX244: + 1803 (W 1920, 3360 B) */
#define X5_35(w) ((w) == 1795u || (w) == 1799u || (w) == 1803u || X5_X0(w) || X5_X0H(w))   /* sady CENTER_Z (X0F1: + X0 Full — cteni CENTER_Z, A1H_N35, hlidani paky hiv; X0F4: + X0 Half) */
#define K5_LCD(w) ((w) == 1643u || (w) == 1649u)   /* FX311: sady s LCD V variantou k5_lcdv (krok RD z o4p) */
#define HL_W  0x0563021Fu   /* IN-A W 2176 (nasobek 32 px ⇒ radek 3808 B = 68 × 56 B) */
#define HL_RL 3808u
#define HL_C  1176u         /* RD start +RAW sl. 672 (· 14 b / 8 B) — okno IN-A o 672 px vlevo ⇒ tytez RAW sl. */
#define HL_X1 18u
#define HL_C4K 1904u        /* X0F5: 4K Half 2027 — start RD +RAW sl. 1088 (okno IN-A 18..537 = 1637) ⇒ DEV <-> RAW 1182.. (stred zaznamu −2 px) [O k4/geom_4k §4] */
#define R5_SET(w) ((w) == 1643u || (w) == 1803u || (w) == 1649u || X5_X0(w) || (X5_X0H(w) && !hl_off) || ((w) == 1637u && (!hl_off || !(&crop_x5_h169 && crop_x5_h169))))   /* X0F4: + X0 Half (po pojistce hl_off REC bez nahledu, r0_rec_no) */   /* FX311: + K9; HALF1: + Half; HALF2: 3.3K 16:9 Half bez nahledu jen po pojistce hl_off */   /* FX247: REC s nahledem jen v sadach Full REC (K5 3.3K / 3.5K); Full 1639 za REC = tezke O4 bez zkraceni cteni [M FX233–241] */   /* FX244: sady 3.5K (CENTER_Z): Fast, Full, Full REC */
#define O4_H  ((uint32_t)o4q->h)
#define O4_M  ((uint32_t)o4q->m)
#define O4_NB ((uint32_t)o4q->nb)
#define O4_DB (o4q->db)
#define O4L_W  0x056301B7u   /* FX230: W 1760 (nasobek 16 px ⇒ radek 3080 B = 110 × 28 B, ≡ 0 mod 8) — FX229 W 1736 / 3038 B: RD nikdy nedojel [M], ukazatel stal presne na konci dat */
#define O4L_RL 3080u
#define O4L_W35  0x056301DFu   /* FX244: 3.5K Full REC (1803) W 1920 = konec okna IN-A 13..472 ·4 px (1888) + 32 px rezerva (3.3K 1760 vs 1732); nasobek 32 px ⇒ radek 3360 B = 120 × 28 B, ≡ 0 mod 8 [O geom_35k_k5] */
#define O4L_RL35 3360u
#define O4L_WUHD  0x05630207u   /* X0F1: UHD Full (1905) W 2080 = konec okna IN-A 13..512 ·4 px (2048) + 32 px; radek 3640 B = 130 × 28 B [O geom_x0_full] */
#define O4L_RLUHD 3640u
#define O4L_W3K   0x056301A7u   /* X0F1: 3K 1.60 Full (1545) W 1696 = konec okna 13..416 (1664) + 32 px; radek 2968 B = 106 × 28 B */
#define O4L_RL3K  2968u
#define O4L_W4K   0x05630227u   /* X0F5: 4K Full / Full half (2025 / 2029; FX633 + 2031) W 2208 = konec okna IN-A 32..539 ·4 px (2156) + 52 px; radek 3864 B = 138 × 28 B [O k4/geom_4k §1.1] */
#define O4L_RL4K  3864u
#define R5_DLMAX 45u      /* ms: odklad terminu komprese, dokud RD bezi (fakticky do STOP, ktery odklad nuluje) */
#define R5_CPRIO 0x0E     /* priorita compress_task od cekani na RD do TTL_Start (Evf 0x0F, mlvl_cprio 0x10) */
#define R5_DLSTK 10000u   /* us: termin komprese za REC nejpozdeji STOP + 10 ms (bezny RD konci do ~7,7, max 10,1 ms [M FX172]) */
#define R5H_N 4
#define R5S_N 4
#define R5_DLB 41700u
extern int crop_p25 __attribute__((weak)), crop_p25_req __attribute__((weak));
#define P25_X5_DT 1713u
#define R5_DLMIN 8500u   /* FX246: termin nikdy pred koncem RD (~7,8 ms); 16:9 vzorec 5 874 (U13: paka r5_dlmin ⇒ konstanta) */
#define R5W_N 3u
#define R5_TRN 48u
typedef struct { uint16_t sl, c4, rg, re, ts, te, c4r, hw, c4e, kc, st, la; uint8_t fl, x, n7, a7, ds, sd, x3; } r5t_t;
#define EVF_CBRT 0x0005670Cu
#define EVF_CTX evf_ctx
#define AW7_HMIN 350u   /* 10 us (3,5 ms) */
#define R5_RCH 0x1Du
#define R5_WCH 0x21u
#define PH0_NB 62u                       /* FX185 PH0 (ph0_tick u a1a_tick): bloky 256 KB oblasti FIRE poolu A/B */
extern volatile uint32_t __attribute__((weak)) mlvl_fs0, mlvl_fs0_sz, mlvl_fs0_gen;
typedef struct { uint32_t t, fr, age, st, rds, rdp, src, c13, c14, to, hpr, sl, cpb, rw, tk, t1, xs, old, dd, hb; } o4ev_t;
typedef struct { uint32_t t, kaw, seam, base; uint8_t rec, pre, sh, n; } smj_t;
typedef struct { uint32_t t, wake, lock, edma, post, kaw, fl; } cpx_t;
#define X5Z_DEV_USABLE 8904704u   /* DEVA/DEVB od +0x2000 [K, B §2] */
#define HPT_DISC (*(volatile uint32_t *)0x00024CB8u)
#define HPT_BITS (*(volatile uint32_t *)0x00024CBCu)
#define X5AB_OFF 0xB80u   /* X5T16: offset proudu B L0/L1 (Canon 0x800) */
#define X5PR_N 48
#define X5D_MAT_ROM 0xFF8055BCu
#define X5D_PC_ROM  0xFF184450u
#define X5D_EK 0x41E806F0u
#define X5K_E0 0xC0F04A00u
#define X5K_E8 0xC0F04A08u
extern int __attribute__((weak)) crop_x5_cm(int m);
extern volatile int __attribute__((weak)) crop_edo_n1, crop_edo_skip;
extern volatile int __attribute__((weak)) crop_a1_hold, crop_a1_live;
extern volatile int __attribute__((weak)) crop_x5_a1rec;
extern volatile int __attribute__((weak)) crop_x5_8024, crop_x5_hy1, crop_x5_a1win;
extern int GetBatteryLevel(void);
extern volatile int __attribute__((weak)) crop_f10, crop_x5_wn10;
extern volatile int __attribute__((weak)) crop_zm, crop_zm_req, crop_zm_n, crop_zm_t, crop_menu_run, crop_nb_n, crop_zm_done, crop_zm_xreq, crop_zm_xn, crop_zm_xt;
#define A1F() (x5a1_on || og2_on)   /* OG2: i nahled open gate (TB, zivy RAW) bez e38/e7/e32 diagnostiky, e12 od 4. snimku; FX167 I0: F1–F4 natrvalo v a1 (produkt = jedine chovani, R4 §4); a1_fast jen do logu */
#define A1H_N0   1380u
#define A1H_N    1733u
#define A1H_N35  1700u   /* CZ6 3.5K: proud 0x12 3744 × 1700 = 11 138 400 B (89 r. pred koncem RAW) — FX206 [M]: s 1789 r. (rezerva ~2 r. do HEAD3 0x700) proud v kazdem 2. snimku
#define A1H_NUHD 1705u   /* X0F1: UHD 1905 — proud 0x12 = cely RAW 7000 × 1596 = 11 172 000 B / 6552 (jako 3.3K n = RAW [M]; ROWS.md §2.7) */
#define A1H_N3K  1709u   /* X0F1: 3K 1.60 1545 — 5656 × 1980 / 6552 (1700 by nechal RAW r. >= 1969 v a1 neobnovene) */
#define A1H_N4K  1784u   /* X0F5: 4K (2025/2029/2027) — 7448 × 1570 / 6552 (neposunuty RAW jako OB50 UHD/3K [M]; s OB 58 o 66 j. za daty) ⇒ P 0x06F703A7, 08184 0x6F7 */
#define A1H_NMAX 1789u   /* CZ10b: velikost alokace / horni mez n = max(3.3K 1733, 3.5K CZ1 1789) — FX207–210 omylem A1H_N35 (1700) ⇒ 3.3K a1h_prep(1733) −5 ⇒ 3.3K bez P+H (jas 0,65×) [M FX209/210] */
#define A1H_DESC 0x000329D8u   /* desc V-tabulky ch 0x18 (literal ROM FF494960) [K]; H1st/H2nd maji 0x329AC ⇒ netknute */
#define A1A_SETTLE 400u
extern int __attribute__((weak)) lvplay_takes_play(void);
#define A1A_OFF 0u
#define A1A_WAIT 1u
#define A1A_ON 2u
#define A1A_STOP 3u
#define A1A_FAULT 4u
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
#define TE2R_RUN_INIT 1 /* B1493 zpet */   /* B1460: ZAP — ale te2 radek se pise JEN PRED initem (TE2_PREINIT), ne za behu */
#define E24_RUN_INIT 1   /* B1436: ZAP — posledni chybejici clanek.
#define E24_ON  (e24_run)
#define PROD_RUN_INIT    1
#define PROD_ON          prod_run
#define HIVT_ON          1
#define HIVT_ROWS        (LM->hivt_rows)   /* 2402 */
#define HIVT_NAT         (LM->nat->hivt)   /* 0x01BD2C78 */
#define HIVT_KEY(v)      ((((uint32_t)(v)) & ~0x40000000u) == HIVT_NAT)
#define E24_REDIR_ADDR   (HIVT_ON && hivt_ready)
#define HIVT_NEW(old)    (hivt_addr | (((uint32_t)(old)) & 0x40000000u))
#define PSET_N    9
#define stair_cur (lm_p84(LM))   /* 25x: 08184 aktivniho rezimu (driv RAM kopie ARM_ROWS − 1 z armovani — pri prepnuti 24p ⇄ 25x by zustala stara) */
#define DSET_N 5
#define DSET_DELTA lm_dset_delta(LM)   /* B1498: bylo 0x42A (2344-1278) */
#define DSET_KEY(v)  (((((uint32_t)(v)) >> 16) >= LM->nat->dset_lo) && ((((uint32_t)(v)) >> 16) <= LM->nat->dset_hi))
#define DSET_MAP(v)  (((((uint32_t)(v)) >> 16) + DSET_DELTA) << 16 | (((uint32_t)(v)) & 0xFFFFu))
#define H3_KEY(v) lm_h3_key(LM, (v))   /* R169: 1x3 s pomerem 24p ma HEAD3 0x93A (= RAW_V 2362) */
#define H3_NEW  lm_h3(LM)   /* = 08184 + 43 = 0x930 */
#define H4_NAT  (LM->nat->h4)   /* 0x527 */
#define H4_NEW  lm_h4(LM)   /* = ARM_ROWS+1 = 08184+2 = 2295 */
#define PSET_KEY(v)  lm_pset_key(LM, (uint32_t)(v))   /* hi16 0x524..0x961 */
#define PSET_MAP(v)  ((stair_cur << 16) | (((uint32_t)(v)) & 0xFFFFu))
#define ROV_HOOK_ADDR 0xFF290F9Cu
#define ROV_HOOK_ORIG 0xE8900006u        /* ldm r0,{r1,r2} */
#define ROV_MAXPAIR   512                /* B1509: bylo 128 — ROM list 0xFF95BCD0 ma 196 paru, C0F37AD0 je na pozici 146 ⇒ nikdy nesubstituovan */
#define RC_N 32
#define RC_LEARN 2u   /* MOD69: bylo 8 — MOD68 posledni timeout = snimek 8 (faze uceni, nase hooky 320 us) */
#define RC_P 6
#define RQ_N 12u
extern volatile int crop_aclive __attribute__((weak));
extern int crop_czw __attribute__((weak)), crop_czw_req __attribute__((weak));
extern volatile int crop_czw_ina __attribute__((weak)), crop_czw_n __attribute__((weak));
extern int crop_mood_hfr(int cfg) __attribute__((weak));
extern int fps_get_current_x1000();
extern volatile uint32_t crop_ac_lhit __attribute__((weak)), crop_ac_lmiss __attribute__((weak)), crop_ac_mism __attribute__((weak));
extern volatile uint32_t crop_ac_mnew __attribute__((weak)), crop_ac_mfull __attribute__((weak)), crop_ac_mchg __attribute__((weak)), crop_ac_mlong __attribute__((weak)), crop_ac_fl __attribute__((weak));
#define CM_PH_S 20u
#define CM_RN 24u
#define CM_LOGMAX 80u   /* CC1: fazi do BOOTFIX (driv 20 ⇒ T2 25 min zalogoval jen prvnich ~5 min) */
typedef struct { uint8_t post, s; uint16_t pyr, n27, wmax, hit, miss, mism, mnew, mfull, mchg, mlong, fl; } cmph_t;
extern void AbortEDmac(unsigned int channel);
#define HK_N 14
#define WL_N 64
typedef struct { uint32_t n, canon, hk; uint32_t b[WL_N], t[WL_N], d[WL_N]; } wl_t;
#define PYR_REP_MAX 3u
#define PYR_BAD_SEC 3u
#define K4_N 12u
#define K4_Z 2u
#define FX42_N 48
typedef struct { uint32_t t, ch4p, p13, p14, p0a, sl; uint8_t ch4st, r, c, h, sln, sb, w7, r7, wp, rp; } fx42_e;
extern void edmac_raw_slurp(void *dst, int w, int h);
extern void raw_lv_vsync(void);
#define R5_TTLMAX 39500u   /* U13: paka r5_ttlmax ⇒ konstanta. FX249: REC s nahledem jen kdyz konec RD + T_c ≤ tohle (us po STOP) — FX246 [M] 16:9 3.3K rozbiti od 41,2 ms, OK ≤ 40,4 */   /* FX247: 16:9 Full REC s nahledem za REC (FX246 [M] ✗ sbernice) — jen experiment */
#define R5_RDLATE 5000u   /* us: FX327 [M FX326] po HEAD1 neuplne 10/10 po RD 5,09–5,16 ms po ISR, bezne klipy max 4,45 ms ⇒ pojistka zaznamu (FX305: pred HEAD1 nepomahala) */
#define SLW_WAIT_US 150u
#define KB_TAIL 750u   /* us: ocas SW po HW konci komprese s FS5 [M FX632 „konec SW − HW“ ~0,72 ms] */
#define KB_REZ  200u   /* us: rezerva */
extern void (*task_dispatch_hook)();
#define TS_N 64
typedef struct { uint32_t t; const char *nm; } ts_e;
#define FIRE_FULL_MIN 20u
#define LVG_GAP_MS 5000u    /* U13: paka ⇒ konstanta; jiny zdroj nez posledni reinit (a hlidac vzdy) az po 5 s = tataz porucha se neopravuje 2× */
#define LVG_MAX_MIN 6u      /* U13: paka ⇒ konstanta; strop reinitu / 60 s ze vsech zdroju (1..8; smycka) — dnes max bs 2 + LAD 3 nebo PR 3 */
#define LVG_WD_MAX 3u       /* U13: paka ⇒ konstanta; hlidac: strop reinitu na LV sezeni (hrana lv 0→1 / zmena Crop mood) ⇒ GIVEUP */
#define LVG_CHK_MS 3000u    /* U13: paka ⇒ konstanta; kontrola zdravi FIRE po reinitu (jako PL68 stav 2) */
enum { LVG_BOOT = 0, LVG_PR, LVG_LAD, LVG_OFF, LVG_WD, LVG_PLAY, LVG_TEST, LVG_SRC_N };
extern volatile int lvfix_dbgkit;
extern volatile uint32_t __attribute__((weak)) crop_e1[32];
extern WEAK_FUNC(ret_0) uint32_t * crop_rec_sio_stats(void);
#define RS_START_N 4u
#ifndef LVFIX_BUILD
#define LVFIX_BUILD "dev"   /* ID buildu dodava Makefile z `git describe` (TODO #11) */
#endif
#define SK_OK() (rs_n <= RS_START_N)
#define SK_MODE() (lvfix_on || (&crop_preset_index && lv_dispsize == 1 && (crop_preset_index == 0 || (&crop_mood_hfr && crop_mood_hfr(0)))))
#define TBX_N   400u
typedef struct { uint32_t t0, dst0, n, tstart, tsed, dsed, fi; uint32_t dt[TBX_N], p[TBX_N], d[TBX_N]; uint8_t a[TBX_N]; } tbx_t;
#define S4_N 12
#define RG_N   450u
#define RG_CH  7u
typedef struct { uint32_t kind, fi, trig, end, tot; uint32_t dt[RG_N]; uint32_t p[RG_N][RG_CH + 1]; uint8_t a[RG_N]; } rg_t;
#define SV_PAD_OFF  1u   /* T5: IN-B bez pad rezimu */
#define SV_ALT_SRC  2u   /* T2: zdroj stridave src / src+280 B (doplnkova sachovnice) */
#define SV_ALT_SET  4u   /* T4: adresy sad pyramidy stridave A/B po snimcich (substituce v engio/listu) */
#define SV_NO_CH4AB 8u   /* T3: bez abortu ch4 (raw OFF) — jen pocitat, kdyz ch4 bezi */
#define SV_NO_870   16u  /* T1b: 38870/3887C nepsat (kopie A→B) — SER1: zkoseni 0 */
#define SV_P4096    64u
#define SV_SPLIT   128u
#define SV_TA      256u  /* SER15 T-A: zdroj = pamet → ctecka 085D0 (RD 0x2A na RCon8) → prepro → Shrek IN-A (nativni LV topologie) */
#define TA_ON() (ser_on && (ser_fl & SV_TA))
#define SV_TB     1024u  /* SER17 TA2-1: recept S0 (DSUNPACK 08060, port 2), jen Shrek IN-B → IN-A (3801C=0x22, pad do A) */
#define SV_TBN    2048u  /* SER17: s SV_TB nechat SSLT p1/p2 nativni (jinak p1=4 port 2, p2=0x10011 IN-A) */
#define TB_ON() (ser_on && (ser_fl & SV_TB))
#define SV_SEQ    4096u  /* SER24: zdroj = sekvence dekodovanych snimku (ser_seq[e3_done % ser_seq_n]) */
#define SV_LIVE   8192u   /* zdroj = ML RAW buffer od r. 0 (posledni zivy snimek, skutecne barvy) — bez sachovnice */
#define SV_DEC3  16384u   /* off1b = 2·xb ⇒ kazdy 3. radek (lichy krok ⇒ Bayer zachovan); yb beze zmeny ⇒ cte za konec snimku */
#define SV_DEC2  32768u   /* off1b = xb ⇒ kazdy 2. radek (KONTROLA: sudy krok ⇒ Bayer rozbity, cekame spatne barvy) */
#define SV_DEC3S 65536u   /* DEC3 ve skupinach: ya+1 = 780 r., yn = 2, off3 skok na zacatek ⇒ 3× tentyz decimovany snimek, nic za koncem */
#define SV_TA2     512u  /* SER16 TA2: + crossbar C0F370xx foto hodnoty (37070=0x1C12, 37078=0x4181205, 3707C=0x12, 37074=0x180012) */
#define SV_EXT_SRC  32u  /* SER2 D4: zdroj = dekodovany MLV snimek (ser_ext), ne sachovnice */
#define SER_ALTREG(r) ((r) == 0xC0F3845Cu || (r) == 0xC0F3847Cu || (r) == 0xC0F3848Cu || (r) == 0xC0F384ACu || (r) == 0xC0F384BCu || \
                       (r) == 0xC0F384DCu || (r) == 0xC0F384ECu || (r) == 0xC0F3850Cu || (r) == 0xC0F3851Cu || (r) == 0xC0F3853Cu)
typedef struct { uint16_t tp, pk; int16_t ee; uint8_t tq, tl, eh, ne, nl, rb; } rbu_t;
#define RB_ACC(s, m, v) do { (s) += (v); if ((v) > (m)) (m) = (v); } while (0)
#define E12_N 1200
#define E14_REG(r) ((r) == 0xC0F37000u || (r) == 0xC0F37004u || (r) == 0xC0F37008u || (r) == 0xC0F37010u || (r) == 0xC0F3702Cu || (r) == 0xC0F37074u)
#define TE2R_BASE 0x01E4C52Cu
#define TE2_LCD_I 1u   /* H0: radek te2 LCD x1 = (mi1 1, mi2 4) [M FX17 100/100]; ostatni j = HDMI / AV vystupy (viz ctl_apply) */
#define TE2_LCD_J 4u
#define TE2_ZOOM_LCD_J 0u   /* HP1 (04.11.): LCD v lupe cte (5,0) x5 / (6,0) x10 [M log „mi 5/0“ 11×, „mi 6/0“; R VramType 0 ⇒ mi2 0 v zoomu];
#define TE2R_VIN  (lm_te2->dev_v)   /* B1498, bylo 2340; 25x: vyska developu rezimu, pro ktery se te2 pise (cil volby) */          /* B1435: +0x08 vstup resizeru, bylo 1274 */
#define TE2_SZ 0x1FB8u   /* 6·0x488 + 4·0xE8 + 0xE8 */
#define MEM1_LOW 0x01E00000u   /* fyzicka adresa pod regiony EEKO = halda / AllocateMemory; vys = pamet obrazu Canonu (shoot / SRM) */
#define SSD_HOOK_ADDR 0xFF183EC0u   /* B1472: o 1 instr. dal (idx 0x6C0) — 0xFF183EBC (idx 0x6A0) uvolnen pro zapisovou stranu pyramidy */   /* hned ZA `BL 0xFF342DF4` */
#define SSD_HOOK_ORIG 0xE5900014u   /* ldr r0,[r0,#20] — z ROM1.BIN; ssd_hook pouziva jen regs[4], ten se nemeni */   /* ldr r0,[sp] — cteno z ROM1.BIN, nehadano */
#define SSD_OBJP      0x00026408u   /* literal [0xFF183B44] — zaloha na handle */
#define SSD_NAT_V     1274u         /* slot k1 +0x144, cteno z ROM */
#define SSD_RUN_INIT  3 /* B1493 zpet */             /* 0 = PASIVNI · 1 = V 1080 · 2 = V 2154 · 3 = V 2340 */
#define SSD_N 6
#define SSD_F 16
#define DUMP_W 720
#define DUMP_H 480
extern int get_global_draw(void);
extern int liveview_display_idle(void);
extern int zebra_should_run(void);
extern int should_draw_zoom_overlay(void);
extern int display_filter_enabled(void);
extern int menu_active_and_not_hidden(void);
extern int job_state_ready_to_take_pic(void);
extern int gui_state, lv_paused, mirror_down;
#define EK_U(a) (*(volatile uint32_t *)(0x40000000u | (a)))
#define HW_OUT (lcd_out ? lcd_out : lm_hw_out(lm_te2))   /* 25x: vystup LCD podle te2 (= rezim dalsiho / bezici initu) */
#define HW_W 720u
#define SEDC_W    11u          /* p3[0..10] = presne rozsah, ktery worker cte */
#define SEDC_FIX  8            /* prvnich N volani */
#define SEDC_LAST 8            /* poslednich N (kruhove) */
#define SEDC_SL   (SEDC_FIX + SEDC_LAST)
#define PYA_GR    0xFF16609Cu      /* cmp r6,#17  (GetRead) */
#define PYA_GR_O  0xE3560011u
#define PYA_AW    0xFF165E3Cu      /* ldr r2,[r2,#0]  (AllocateWrite) */
#define PYA_AW_O  0xE5922000u
#define DEVA_BASE 0x4C580000u      /* volna oblast poolu A (kanarek GAP 0x4C580000..0x4CE00000) */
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
#define TE2S_N 20   /* FX6: + orez +0x20..+0x2C; FX7: + H decim/frakce +0x30/+0x38/+0x3C; FX17: + topologie platna +0xD0; FX19: + inst1 H +0x10/+0x14; HV3: + okno platna +0x58..+0x64 */
#define H2_NROW 4u
typedef struct { uint16_t kx0, ky0, kw, kh, kvin; uint8_t d0; uint16_t wx, wy, ww, wh; uint8_t hn, hd, vn, vd; uint16_t W, H, x, y; uint32_t gate; } h3s_t;
#define H3_N 8
typedef struct { uint8_t d0; uint16_t i1hd, i1vd, wx, wy, ww, wh; uint8_t hn, hd, vn, vd; uint16_t W, H, x, y; uint32_t gate; } h4s_t;
#define HV8_ADDR 0xFF512C14u   /* FUN_00512c14: push {r0-fp,lr} [K ROM1.BIN]; I-cache idx 0x400 — zadny jiny ROM patch (R10 tabulka) */
#define HV8_ORIG 0xE92D4FFFu
#define H8B_US 40000u   /* HQ3 (FX502 [M]: po kosi zpet 0,4–0,6 s malovani + restart LV ⇒ user „1–2 s poblikava“) ⇒ 40 ms. HV8 C / HV9 / HQ1: casovy strop pasu za tik rl_task (us); 2000 ⇒ ~5 s [M FX497]; 6000 ⇒ 1,0–3,0 s [M FX498/499, 30–100 MB/s] = stary obraz
#define H4W_N 14u
enum { W_I2VN, W_I2VD, W_I2HN, W_I2HD, W_I1HD, W_I1HN, W_I1VN, W_I1VD, W_VIN, W_D0, W_WX, W_WW, W_WY, W_WH };
#define FX6_T1 1   /* FX29b TEST (orez ZAP). FX28: PRACOVNI BUILD = orezova cesta VYP (s ni dioda pri vypnuti / baterka). Testy 16:9 jen v testovacich buildech. FX17: ZAP s topologii x10 (+0xD0 = 0) — FX9 bylo VYP (ch5 nedokoncen se zdrojem 0x10 i 6) */
#define FX17_D0 0   /* FX29b: platno nativni (FX26). FX27: zpet FX24 konfigurace (topologie 0 — cesta dokoncuje snimky) */
#define FX19_I1 0   /* FX29b: inst1 aktivni (FX26). FX27: zpet bypass (FX24). FX26: inst1 AKTIVNI — v x1 z nej bere platno (topologie 3, blok 0x20); FX25 s bypassem: maska 0x10 = platno bez dat */
#define FX8_SRC 0   /* FX30: zdroj 0x10 (konfigurace FX26). FX29b: zdroj orezu 6 = vystup inst1 (FX26 se zdrojem 0x10: vstup cetli inst1 i orez ⇒ maska 0x80). FX19: zpet Canonuv zdroj 0x10 (= VSTUPNI EDMAC, ne inst2!). FX18: zdroj orezu 6 (inst1 H) + topologie x10 (FX17: vsechny bloky spusteny, ch5 nedokoncen ⇒ zdroj 0x10 = inst2 v x1 bez vstupu) */
#define EEKO_CROP_A (0x01E176B8u | 0x40000000u)   /* FX41: necachovany alias */
#define EEKO_CROP_ORG 0x2D06D001u
#define EEKO_CROP_NEW 0x2D01D201u
#define EEKO_SRC_A (0x01E176BCu | 0x40000000u)   /* FX41: necachovany alias */
#define EEKO_SRC_ORG  0x2010D108u
#define EEKO_SRC_NEW  0x2006D108u
extern int __attribute__((weak)) crop_rec_ratio(void);
#define FX7_X0 278u   /* FX7b: 288 (zarovnani) stalo taky ⇒ zarovnani neni pricina; zpet presny zaznam RAW 432 − 154 */
#define FX7_SCALE 1   /* FX32: V 6/17 ⇒ 720×399 (16:9) v konfiguraci FX26 (FX31 T2a 720×283 ZDRAVY). FX7a: 0 = jen orez (T2a); 1 = orez + skalovani 720×399 (FX7, LCD stalo) */
struct c13x { uint16_t x0, y0, w, h, hdec, hn, hd, vdec, vn, vd; };
#define EEKO_REL_A1 (0x01E17A28u | 0x40000000u)   /* FX41: necachovany alias */
#define EEKO_REL_O1   0xD0012805u
#define EEKO_REL_N1   0xD2012805u
#define EEKO_REL_A2   (0x01E17A2Cu | 0x40000000u)   /* FX41 */
#define EEKO_REL_O2   0xD1252806u
#define EEKO_REL_N2   0xD1252801u
#define FX21_REL 0   /* FX29b (FX26). FX27: zpet (FX24). FX25: VYP — uvolneni v PLATNE vyzaduje +0xD0 0 a platno pak zapisuje svuj vystup (1920) pres LCD (FX24 vypis: buffer SPRAVNY, LCD ukazuje ruzove pruhy) */
#define EEKO_L1_A (0x01E18B08u | 0x40000000u)   /* FX41: necachovany alias */
#define EEKO_L1_O 0x2806D001u
#define EEKO_L1_N 0x2801D201u
#define EEKO_L2_A (0x01E18B10u | 0x40000000u)   /* FX41 */
#define EEKO_L2_O 0xD1092800u
#define EEKO_L2_N 0xBF002800u
#define FX25_LREL 1   /* FX29b: uvolneni v LCD vetvi (FX26) */
#define TL_N 900u
#define GAP_BASE 0x4C580000u   /* B1473: zbytek volne oblasti poolu A za novou pyramidou */   /* B1472: kandidat pro L0 sady A (uvnitr poolu A) */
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
#define RLPH(n) do { rl_ph = (n); rl_ph_t = (uint32_t)get_ms_clock(); rl_ph_n++; } while (0)
extern volatile uint32_t __attribute__((weak)) crop_hfr_run;
extern uint32_t crop_hfr_key(uint32_t reg, uint32_t v) __attribute__((weak));
#define NAT_HFR  1u
#define NAT_C169 2u
#define C169_Y0  96u           /* prvni radek zaznamu v developu (RAW 133 − 37) */
#define C169_H   1080u         /* radky zaznamu 16:9 */
#define C169_W   1904u         /* sirka vstupu orezu = te2 +0x00 nativ (vstupni EDMAC) */
#define C169_OUT 405u          /* vyska LCD vystupu [E] = 1080 / 2 · 3/4 */
#define C169_SIG 0x021B03B7u   /* C0F11590 po initu s orezem [E]; shamem_read LCD vetve = emulace v 18/18 archivnich radcich LAD [M] */
extern int __attribute__((weak)) crop_mood_c169(void);
#define C169H_SHIFT (96u * 3808u)   /* T0: posun vstupu = 96 r. × roztec 1904 px (0x59400 B, zarovnani 32 B) */
#define C169H_GATE  0x04370F00u     /* C0F04010 platna 1920×1080 (na (1,0) jen cilova sada; nativ 04370CA8 [M]) */
#define C169H_NW    7
#define HFRH_NW 7
extern void console_puts(const char *str);
extern const char *get_assert_msg(void);
#define CS_W 80u
#define CS_H 21u
#define RL_HIST 32768u
#define RL_MS   15000u
#define FLK_PTR   (0x000263B4u + 0x18u)
#define FLK_NOP   0xFF33BB88u
#define WD_NR 19
extern int handle_common_events_startup(struct event * event);
extern int config_autosave, module_autoload_disabled;
extern int GetBatteryLevel(void), GetBatteryPerformance(void);
#define KG_N 10
typedef uint32_t (*kg_fn)(uint32_t, uint32_t, uint32_t, uint32_t);
#define KG_GATE(i) static uint32_t kg_g##i(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { \
    if (kg_on || (kg_test_task && (void *)current_task == kg_test_task)) { kg_blk[i]++; return 0xFFFFFFFFu; } \
    kg_pass[i]++; return ((kg_fn)kg_tgt[i])(a, b, c, d); }
#define FX8_OK2_MS  8000u   /* stupen 2: tak dlouho po bounce bez noveho zaseku = vyreseno (bounce ~1–2 s + 6 s provozu) */
#define FX8_NB      3u      /* strop reinitu s patchem za zapnuti (ochrana pred smyckou) */
#define FX8_OFFWIN_MS 15000u
#define FX8_OFFN      7u   /* ~1,4 s (v nativu ch5 jinak meni buffer kazdy snimek [M FX337: 77–150 zmen / okno]) */
extern int kib_global_draw_lv(int on) __attribute__((weak));
#define BE_N 96
#define BE_NOTIFYBOX ((uint32_t)&NotifyBox)   /* PL49: hlaska sd_uhs = nop po dobu boot screen; PL53: podle symbolu (driv 0x89C68) */
#define INTRO_THANKS_MS 1500
#define INTRO_MIN_MS    3000
extern void __attribute__((weak)) boot_screen_led(int on);
#define PM_MON  0
#define PM_DAY  27
#define PM_MON2 8
#define PM_DAY2 24
#define PM_FILE "ML/MODULES/LVFIX.MO"
#define PM_LEN  (720 * 480 + 4)
#define BS_OG_CAP 9000u
#define LCK_MIN_MS 10000u
#define PLY_ADDR 0xFF511004u
#define PLY_ORIG 0xE92D4070u   /* push {r4,r5,r6,lr} — overeno ROM1.BIN */
#define E4_EXTRA 32u   /* PLAY4c: PLAY4b ch13/14 stoji na L0 r. ~2271 (0x0BEDFF00) kazdy snimek ⇒ Shrek ceka na dalsi radky (flush) */
#define E3_SHIFT 300u    /* E3: posun zdroje v radcich */
#define JR_N 256u
#define W(a, v) hw_w((uint32_t)(a), (uint32_t)(v))
#define D4_N 48
#define E18_CH 0x2Au   /* PLAY19: 0x28 pouziva Canon v LV (C0F05040=0xC kazdy snimek) ⇒ volny idx 14 (edmac-memcpy.c 5D3: read 0 5 7 11 14 15) */
#define E18_BASE 0xC0F30A00u
#define E7_NR (sizeof(e7_r) / 4)
#define E10_PAT 4   /* PLAY39: 4 = sachovnice ve vlastnim srm bufferu; PLAY36: zivy RAW; PLAY35: 7 baleni v p7=2; PLAY29: zivy RAW +300 r. (PLAY28 L0 perioda 7 B = spravne rozbaleni); PLAY26: zpet 13 pasu (ML baleni); PLAY25: 3 = 4 baleni x 2 jasy; PLAY24: 2 = diagnosticky vzor (13 pasu jasu v 5D3 baleni); 1 = pruhy 0x00/0xFF; 0 = zivy RAW +300 r. */
#define E21_DS 1   /* PLAY21: 1 = rozbalovac 08060 (Canon RAW processing), 0 = UNPACK24 08070 */
#define E23_FMT 0x20u   /* PLAY27: raw_twk.c MODE_14BIT=0x20 (ML raw buffer); 0x30 = vystup dekoderu lossless (agent 10c) */
#undef W
#define PF_N 283
typedef struct { const char *name; uint32_t fl, frames, r70, r7C, xreg, xval; const uint32_t *xl; } ser_var_t;
#define R7C_P43 ((16u + 486u) << 16 | 16u)
#define R70_T1  0x08E701E6u
#define SER_PH(...) snprintf(ser_ph, sizeof(ser_ph), __VA_ARGS__)
#define SER_SUM_SZ 49152
#define SP(...) do { char *b_ = sp_cl ? cl->log : ser_sum; int c_ = sp_cl ? cl->log_cap : SER_SUM_SZ, *n_ = sp_cl ? cl->log_len : &ser_sn; \
                     if (b_ && *n_ < c_ - 2) { *n_ += snprintf(b_ + *n_, c_ - *n_, __VA_ARGS__); if (*n_ > c_ - 2) *n_ = c_ - 2; } } while (0)
#define OT_MAX 224
#define CAP_L0  (2368u * 512u)
#define CAP_DEV (142u * 3808u)
#define CAP_V   (1440u * 486u)
typedef struct { uint32_t n, ms, al, jobs, c3c, f[4], run13, run14, run4, smp, alg, mis, unk, chg, d_n, d_0a, d_13, d_2a, d_4, sl_n, sl_b, sl_a, sl_t; } x5a_st;
typedef struct { uint32_t frames, step, v1, g8, tap, p, h, p1s; int32_t r0; } a1e_cfg_t;
extern WEAK_FUNC(ret_0) int kib_hdmi_full_on(void);
extern WEAK_FUNC(ret_0) int kib_hdmi_full_count(void);
extern WEAK_FUNC(ret_0) int kib_cropmarks_cfg(void);
extern WEAK_FUNC(ret_0) int kib_menu_hdmi_fit_count(void);
#define HF2_RN 6u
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
#define RR_TEXT "Saving..."   /* PL84: user (TODO: nahradit ikonou) */
#define RR_CAP_MS     15000u   /* strop (pojistka) jako PL83 */
#define RR_CAP_FIN_MS 35000u   /* strop, dokud mlv_lite konec klipu nedokoncil (SD zapisovac az 30 s) — REC by mlv_lite stejne nespustil (klavesa jen z RAW_IDLE) */
#define RR_FIRE_N     12u      /* RR1: plnych snimku developu v rade (12 / 23,976 sn/s = 0,5 s) misto 1s okna PL68 (2,2 s) */
extern int mlvl_rec_state(void) __attribute__((weak));
#define KY_W 0x1C   /* bily text krytu (index Canonem nepouzity, 03604d61) */
#define KY_G 0x1D   /* sedy podtitul */
enum { KE_REC = 0, KE_LV, KE_RESUME, KE_MENU, KE_N };
enum { KT_LIVE = 0, KT_C13, KT_C13N, KT_C11A, KT_C11N, KT_C33, KT_OG };
extern int lvplay_busy(void) __attribute__((weak));
#define HT_N 30
typedef struct { uint32_t t, ch4st, ch4p, ch4sz, r6804; uint16_t sw, full; uint8_t menu, gm, lvp, fz, lcd, dvd, s13, s14, r13, r14, m18, c13, c14; uint32_t p13, p14, h18; uint16_t lmax; } ht_t;
extern int efic_temp;
extern const struct lvplay_tapi *lvplay_get_tapi(int ver) __attribute__((weak));
#define TSR_N 256
typedef struct { uint32_t t; uint16_t om, mean; uint8_t o26, late, pyr, k1, k3, tmp, fl, pad; } tsr_e;
#define TSR_BUF_SZ 5400
#define CR86_GM() (*(volatile int *)0x26574)   /* 5D3 consts.h CURRENT_GUI_MODE (= lvplay PL_GUIMODE, GL12 [M] 86 po cele sezeni) */
extern uint32_t LCD_Palette[];
#define M0_ON 1
#define X5_SED_N 32
#define X5TA_TAB (0x41E4C284u + 5u * 0x38u)
#define FACE1_ROW (X5TA_TAB + 0x20u)
#define X5T_N 6
#define X5T_NO 20   /* X5L1g: + V vstup/orez +0x08/+0x0C/+0x2C (L1 vystup 376 r.); FX193: + orez x0/y0 +0x20/+0x24; X5HC: + y/x platna +0xE0/+0xDC NA ZACATKU (navrat y 0, x 150 pred pomery — R3) */
#define X5R_N 48
typedef struct { uint32_t t, req, apl, te2, act, a08, r1a, r94, r10c0, r1192c, rhist, dmv, ssd, sl; } x5r_t;
typedef struct { uint16_t set, w, h, hn, hd, vn, vd, W, H, x, y; } x5h_t;
#define X5H_N ((int)(sizeof(x5h_tab) / sizeof(x5h_tab[0])))
typedef struct { x5h_t g; uint16_t p, q, rows, y0, ch, la, lb, out; } x5z_t;
#define X5Z_N ((int)(sizeof(x5z_tab) / sizeof(x5z_tab[0])))
extern int __attribute__((weak)) crop_mood_play_now(void);
#define ZB1_N 25u
#define X0_NR 4u
#define X0_NB 68u
#define X0_NV 64u
enum { OG2_OFF = 0, OG2_ON = 1, OG2_STOP = 2, OG2_FAULT = 3 };
#define OG2_NLOG 24u
#define OG2_CALM_MENU 300
#define OG2_RDROWS 1350
#define OG5_PMIN  160000u   /* us: nejkratsi perioda STOP→STOP s nahledem za REC (6 fps 166 800) */
#define OG5_PMAX  260000u   /* us: nejdelsi (5 fps 200 200; jinak mereni periody neplatne) */
#define OG5_TC    116000u   /* us: T_c 5.8K [M FX662 max 115 600] */
#define OG5_TC_AF  40000u   /* us: T_c 5.7K 1.53 */
#define OG5_PMIN_AF 60000u  /* us: perioda 5.7K 1.53 (15 fps 66 650) */
#define OG5_PMAX_AF 75000u
#define OG5_REZ     3000u   /* us: konec TTL pred dalsim STOP (probuzeni compress_task + abort RD + kriterium STOP − 0,8 ms) */
#define OG5_DLMIN  12000u   /* us: termin nikdy pred koncem RD Centre (~STOP + 11 ms) */
#define OG5_PMINC 130000u   /* us: nejkratsi perioda s nahledem za REC (7.4 fps 135 100) — jen Centre */
#define OG5_C4N       10u   /* snimku sezeni bez ch4 pri STOP pred povolenim 7.4 Centre za REC */
#define OGT_NLOG 100u   /* radku OGT1 na zapnuti */
#define OGT_WN   150u   /* snimku na okno (7.4 fps 20 s, 6 fps 25 s, 5 fps 30 s); za REC okno az do konce klipu */
#define OGT_WMIN 8u     /* kratsi okno (prechod) se zahodi */
#define OGT_RN   12u    /* posledni snimky okna do radku „kruh“ (jen okno s vadnym snimkem) */
#define OGT_PQ   4u     /* fronta uzavrenych oken k zapisu (okno pred REC se zapise az po STOPPED ⇒ okno klipu nesmi propadnout) */
typedef struct { uint16_t sl, slr, rd, rdr, re, rer, is, c4, fl; } ogt_f;
typedef struct {
    uint32_t ctx, t0, dur, n, fps, b, h3, og, rec, menu;
    uint32_t okn, oks, okmin, okmax, okni;           /* dopsane (ch4 v dalsim STOP stoji): slurp po STOP soucet / min / max us; dopsane bez ISR v intervalu */
    uint32_t bdn, bds, bdmin, bdmax;                 /* nedopsane s cistym startem (ch4 pri slurpu stal) */
    uint32_t bln, live, c4out, nsl0, nsl2, mmin, mmax;   /* nedopsane po zivem prezbrojeni; ch4 zivy pri slurpu; ch4 mimo cil; bez slurpu; 2 slurpy; chybejicich radku */
    uint32_t slh[8];
    uint32_t nis, nisl, rimin, rimax; int32_t tsmin, tsmax, mgmin; uint32_t mgneg;
    uint32_t nrd, rdmin, rdmax, rdidle, rdwait, rdflow, rdbef, remin, remax, rermax;
    uint32_t chk, chkd, chko, bh[8];
    ogt_f r[OGT_RN]; uint32_t rn;
} ogt_w;
#define HO1_MAX 150u   /* HV2: 40 ⇒ FX488 log uriznut po 377 s */
#define H4B_N 6u
extern volatile int __attribute__((weak)) crop_hp_defer, crop_hp_centre;
extern volatile int __attribute__((weak)) crop_hp_rearm;
extern int __attribute__((weak)) crop_hp_rearm_on(void);
extern volatile int __attribute__((weak)) cm_720_nb, crop_nb7_n, crop_b7_n;
#define HF_N 2080u
#define HF_SL 4u   /* HFLAT2: FX407 [M] bad 6076/6486 = Canon cte tabulku z vic nez 2 adres ⇒ klic podle OBSAHU (podpis), 4 sloty */
#define HF_N5 3744u
extern int GetSizeOfMaxRegion(int *max_region);
#endif
