/* lvdbg_lvfix.c — diagnostika lvfix PRESUNUTA do debug kitu (UK8, 11.11.2026; nastroj kitgen.py).
 * Kod je doslova z lvfix (stejne formatovaci retezce a podminky spusteni); stav lvfix cte pres tabulku lvfix_dst
 * (jmena = makra v lvfix_dst_kit.h). Bez kitu nic z toho v prod neexistuje. Zapis na kartu jen pres brany lvfix (fio_ok).
 * LVFIX_BUILD = git describe tehoz stromu (Makefile lvdbg; lvdbg a lvfix z jednoho commitu — kontrola hash tabulky pri attach). */
#include "lvfix_decl.h"
#include "../lvfix/lvfix_dst.h"
#include "lvfix_dst_kit.h"
#include "lvfix_inl.h"
#include "../mlv_lite/mlvl_diag.h"   /* telemetrie mlv_lite: mlvl_xxx = makra nad mlvl_get_diag() */
#include "../ui/ui_diag.h"           /* telemetrie ui: ui_k6_xxx = makra nad ui_get_diag() */
#include "../crop_rec/crop_diag.h"     /* stav crop_rec pro log: crop_xxx = makra nad crop_get_diag() */
/* ═══ KS1 (02.12.2026, uklid blobu): SDILENY SCRATCH logovacich bufferu ulohy rl_task.
 * Driv mela kazda logovaci funkce vlastni `static char b[N]` (77 bufferu, .bss ~86 kB), prestoze vsechny bezi jen v rl_task a dve najednou jen ve volanich nize.
 * Ted jeden blok lvdbg_ks: kazda funkce v nem ma svuj ramec (struct = jeji buffery vedle sebe), ramce funkci se prekryvaji (union).
 * Funkce volane z funkce s bufferem (tm_text / r4_text z rl_write, o4_log z a1a_log_stop, be_dump z bf_bootend, rc70_log z dg1_log)
 * maji ramec v oblasti `sub` za oblasti `top` ⇒ volajici a volany se neprekryvaji.
 * PODMINKY (overeno 02.12. grafem volani lvfix + kitu):
 *   1. funkce bezi JEN v rl_task (udalosti hooks.ev / hooks.log emitovane jen z rl_task, kit_tick) — ne z haku, ctl_task, lvplay, compress_task;
 *   2. buffer se v kazdem volani nejdriv zapise od zacatku (snprintf / n = 0) a precte jen v tomtez volani (zadny stav mezi volanimi);
 *   3. funkce v `top` nevola jinou funkci s bufferem v `top` (jen do `sub`), funkce v `sub` nevolaji zadnou funkci s bufferem.
 * Nova funkce s bufferem jen pri 1–3: radek KS_<fn>, jmeno do KS_TOP / KS_SUB, pred funkci `#define <buffer> ks_<fn>_<buffer>`, za ni #undef;
 * jinak obycejny `static char` (napr. e2_write bezi i z lvplay, c169h_log_k v ctl_task). Rozmer je jen v seznamu (jediny zdroj).
 * Ve funkci zustal na miste puvodni deklarace jen komentar (napr. „b[4096]: KS1“). Druhy buffer stejneho jmena v teze funkci je prejmenovany
 * (rl_write tb2b, o4_log c5b, r0_log g2, x5h_log b2); p25_tick b -> bk (b je tam i clen struktury). rl_write hh zustava static
 * (ve scratch by GCC jinak alokoval registry — dukaz „beze zmeny“ je bajtova shoda kodu). LVDBG_KS_OFF = kazdy buffer zvlast (static, bez sdileni). */
#define KS_rl_write(X) X(top, rl_write, fb, char, [4096]) X(top, rl_write, tb2, char, [4096]) X(top, rl_write, tb2b, char, [4096])
#define KS_o4_evlog(X) X(top, o4_evlog, b, char, [560])
#define KS_a1a_log_stop(X) X(top, a1a_log_stop, b, char, [640]) X(top, a1a_log_stop, c2, char, [1200]) X(top, a1a_log_stop, c6, char, [300])
#define KS_r0_log(X) X(top, r0_log, b, char, [1024]) X(top, r0_log, c, char, [640]) X(top, r0_log, g, char, [360]) X(top, r0_log, p, char, [420]) X(top, r0_log, fs5, char, [200]) X(top, r0_log, fs6, char, [420]) X(top, r0_log, kc1, char, [1024]) X(top, r0_log, rb1, char, [1500]) X(top, r0_log, kd, char, [200]) X(top, r0_log, bf1, char, [720]) X(top, r0_log, tmb, char, [900]) X(top, r0_log, tme, char, [140]) X(top, r0_log, h2, char, [1100]) X(top, r0_log, h3, char, [300]) X(top, r0_log, e, char, [380]) X(top, r0_log, w4, char, [520]) X(top, r0_log, w5, char, [300]) X(top, r0_log, w7, char, [300]) X(top, r0_log, e2, char, [900]) X(top, r0_log, e3, char, [512]) X(top, r0_log, g2, char, [400]) X(top, r0_log, d, char, [700]) X(top, r0_log, d2, char, [720])
#define KS_r0_log_menu(X) X(top, r0_log_menu, b, char, [240])
#define KS_bf_bootend(X) X(top, bf_bootend, b, char, [1024])
#define KS_ply_write(X) X(top, ply_write, b, char, [4096])
#define KS_p25_tick(X) X(top, p25_tick, bk, char, [900])
#define KS_c13x_tick(X) X(top, c13x_tick, b, char, [640])
#define KS_gd1_tick(X) X(top, gd1_tick, b, char, [1000])
#define KS_hd_log_step(X) X(top, hd_log_step, b, char, [5400])
#define KS_kib_ov_tick(X) X(top, kib_ov_tick, b, char, [1100])
#define KS_dg1_log(X) X(top, dg1_log, b, char, [300])
#define KS_hz1_log_k(X) X(top, hz1_log_k, c, char, [220]) X(top, hz1_log_k, b, char, [300])
#define KS_zc1_log_k(X) X(top, zc1_log_k, b, char, [300])
#define KS_m0_write(X) X(top, m0_write, b, char, [8192])
#define KS_x5_sess_log(X) X(top, x5_sess_log, b, char, [560])
#define KS_f10_tick(X) X(top, f10_tick, b, char, [280])
#define KS_hm_draw(X) X(top, hm_draw, hb, char, [240])
#define KS_x5d_file(X) X(top, x5d_file, b, char, [2048])
#define KS_cz0_tick(X) X(top, cz0_tick, b, char, [640])
#define KS_og0_tick(X) X(top, og0_tick, b, char, [640])
#define KS_cz5_tick(X) X(top, cz5_tick, b, char, [2048])
#define KS_fx297_tick(X) X(top, fx297_tick, b, char, [440])
#define KS_ob_tick(X) X(top, ob_tick, b, char, [560])
#define KS_zb1_put(X) X(top, zb1_put, b, char, [700])
#define KS_x0_tick(X) X(top, x0_tick, b, char, [1400])
#define KS_hp_log(X) X(top, hp_log, b, char, [400])
#define KS_hd1_tick(X) X(top, hd1_tick, b, char, [1024]) X(top, hd1_tick, b2, char, [2000])
#define KS_x5z_zlog(X) X(top, x5z_zlog, zb, char, [200])
#define KS_x5h_log(X) X(top, x5h_log, b, char, [512]) X(top, x5h_log, zb, char, [220]) X(top, x5h_log, b2, char, [420])
#define KS_o4l_log_k(X) X(top, o4l_log_k, b, char, [520])
#define KS_a1a_log_on_k(X) X(top, a1a_log_on_k, b, char, [560])
#define KS_r1_log_k(X) X(top, r1_log_k, b, char, [800])
#define KS_lck_log_k(X) X(top, lck_log_k, b, char, [64])
#define KS_cm_log_k(X) X(top, cm_log_k, cb, char, [640])
#define KS_a1a_snelze_k(X) X(top, a1a_snelze_k, b, char, [200])
#define KS_tm_text(X) X(sub, tm_text, tb, char, [1300])
#define KS_r4_text(X) X(sub, r4_text, rb, char, [4096])
#define KS_o4_log(X) X(sub, o4_log, c5, char, [300]) X(sub, o4_log, c3, char, [1200]) X(sub, o4_log, c5b, char, [1400]) X(sub, o4_log, c7, char, [300]) X(sub, o4_log, c8, char, [1100]) X(sub, o4_log, c6, char, [2700])
#define KS_be_dump(X) X(sub, be_dump, b, char, [3072])
#define KS_rc70_log(X) X(sub, rc70_log, b, char, [1100])
#define KS_TOP(F) F(rl_write) F(o4_evlog) F(a1a_log_stop) F(r0_log) F(r0_log_menu) F(bf_bootend) F(ply_write) F(p25_tick) F(c13x_tick) F(gd1_tick) F(hd_log_step) F(kib_ov_tick) F(dg1_log) F(hz1_log_k) F(zc1_log_k) F(m0_write) F(x5_sess_log) F(f10_tick) F(hm_draw) F(x5d_file) F(cz0_tick) F(og0_tick) F(cz5_tick) F(fx297_tick) F(ob_tick) F(zb1_put) F(x0_tick) F(hp_log) F(hd1_tick) F(x5z_zlog) F(x5h_log) F(o4l_log_k) F(a1a_log_on_k) F(r1_log_k) F(lck_log_k) F(cm_log_k) F(a1a_snelze_k)
#define KS_SUB(F) F(tm_text) F(r4_text) F(o4_log) F(be_dump) F(rc70_log)
#define KS_EXTS(fn) KS_##fn(KS_EXT)
#ifndef LVDBG_KS_OFF
#define KS_FIELD(reg, fn, mem, type, dims) type mem dims __attribute__((aligned(8)));
#define KS_STRUCT(fn) struct { KS_##fn(KS_FIELD) } fn;
static struct { union { KS_TOP(KS_STRUCT) } top; union { KS_SUB(KS_STRUCT) } sub; } lvdbg_ks __attribute__((used, aligned(8)));
#define KS_SET(reg, fn, mem, type, dims) asm(".set ks_" #fn "_" #mem ", lvdbg_ks + %c0" :: "i"(offsetof(__typeof__(lvdbg_ks), reg.fn.mem)));
#define KS_SETS(fn) KS_##fn(KS_SET)
static void __attribute__((used)) ks_syms(void) { KS_TOP(KS_SETS) KS_SUB(KS_SETS) }   /* jen definice navesti ks_<fn>_<buffer> (asm .set), nevola se */
#define KS_EXT(reg, fn, mem, type, dims) extern type ks_##fn##_##mem dims __attribute__((aligned(4)));   /* = navesti v lvdbg_ks (aligned 4 jako static) */
#else
#define KS_EXT(reg, fn, mem, type, dims) static type ks_##fn##_##mem dims;
#endif
KS_TOP(KS_EXTS) KS_SUB(KS_EXTS)
/* ═══ UK8: presunute deklarace (makra, typy, extern, data, inline) ═══ */
/* AB1b (31.10.): cisty POMOCNY CTENI Canon RAM (zadny hook, zadny zapis), akumulace mezi vzorky AB1 (~10Ã/s, rl_task):
 * K1 = popcount(ctx+0x2C) = historie preskoku alokace sady v FF16C1F4 [R] (dobry <= 1, mirny 1â6, AABB ~16, AAAA 28â32); K2 = ctx+0x38/+0x3C/+0x30;
 * K3 = delta MEM(S+0xCC)/s, S = MEM(0x25E50) (dobry ~24/s, AABB ~12/s, AAAA ~0â3/s); K4 = MEM(MEM(0x25EC0+0x40)+8) (DOF preview; ocekavano 0) + delta MEM(0x25EF4)/s (VD ~24/s).
 * ctx z tabulky 0x5670C (evf_ctx_find). Ukazatele se pred ctenim overuji (rozsah 0x1000..0x1FFFFFFF, zarovnani) â cteni CPU-zapsane RAM beznym MEM (ne necache alias: dirty radky). */
static volatile uint32_t ab1_klast = 0, ab1_k3 = 0;
static volatile uint32_t ab1_kn = 0, ab1_ksum = 0, ab1_kmax = 0, ab1_kor = 0, ab1_kt = 0, ab1_kt3 = 0, ab1_k3p = 0, ab1_k4vd = 0, ab1_k4p = 0, ab1_k38 = 0, ab1_k3c = 0, ab1_k30 = 0, ab1_kdof = 0, ab1_kctx = 0;   /* UK8: z rozdelene deklarace lvfix */
static int ab1_okf(void); static void ab1_step(uint32_t now);   /* definice nize (presunuto z lvfix) */
#define HF2_RN 6u
static int16_t hf2_r[HF2_RN][7]; static uint32_t hf2_rt[HF2_RN], hf2_rn = 0;   /* HF2 diag (hf2_ring_k): x1 x2 y1 y2 os.x0 os.x_ex zdroj|HF1<<4 */
static void hf2_ring_k(uint32_t now);   /* definice nize (presunuto z lvfix) */
/* ═══ API PRO lvplay (prehravac MLV, samostatny modul od 05.10.) — lvfix_api.h ═══════════════════════════════════════════
 * Prehravac ridi sezeni pres tyto funkce; lvfix o nem vi jen pres ps (stav) a cl (tick, release, log). */
/* AB1 (31.10.2026) — RECON „pomaleho Canon sezeni“ (typ B): PASIVNI, 0 paka, jen za debug kitem (lvdbg). Canon STOP→START je v nekterych bootech o 0,15–0,35 ms
 * pomalejsi (DMA beze zmeny), pricina neznama (H1 ISR, H2 uklohy/cache, H3 rozlozeni kodu v cache, H4 pamet). Kazdy vzorek (rl_task, mimo REC/menu/prehravac, po >= 6 s nepretrzitem LV,
 * 15 s mezi vzorky, max 40/boot) zmeri: CPU smycku s cli (cista rychlost) a bez cli (+ISR = H1), cteni cached 4 kB (H2/H3), nekesovane (H4), 300 volani funkce modulu (H3) — 7 pokusu,
 * min/med/max us; k tomu z poslednich plne zaznamenanych vterin LV: pyramida/s, okno max, sw, full, fz, teplotu. Jednou otisk: adresy kodu/dat modulu (H3: ruzne mezi boty?), pamet.
 * RC2 (01.11.): sondy CPU/ISR/cache/pamet ODSTRANENY — 10 bootu [M] identicke i v nejhorsim sezeni (H1/H2/H4 ❌), navic cli ~75 us v testovaci sade; zustava otisk + K1–K4 + s-1. */
static volatile uint32_t ab1_n = 0, ab1_since = 0, ab1_last = 0, ab1_fp = 0;
extern int efic_temp;
extern const struct lvplay_tapi *lvplay_get_tapi(int ver) __attribute__((weak));
static inline int ab1_pok(uint32_t p) { return p >= 0x1000u && p < 0x1FFFFF00u && !(p & 3u); }
static uint32_t a1a_nflog = 0, a1a_nlog = 0;   /* UK8: z rozdelene deklarace lvfix */
#define CM_LOGMAX 80u   /* CC1: fazi do BOOTFIX (driv 20 ⇒ T2 25 min zalogoval jen prvnich ~5 min) */
/* souhrn sezeni prehravace v RAM: za sezeni s klientem (sp_cl) jde radek do souhrnu lvplay (cl->log = PnnSUM.TXT, buffer od kitu);
 * mimo sezeni nic (vlastni SnnSUM.TXT serie testu uz neexistuje — ser_sum byl vzdy 0). */
#define SP(...) do { if (sp_cl) { char *b_ = cl->log; int c_ = cl->log_cap, *n_ = cl->log_len; \
                     if (b_ && *n_ < c_ - 2) { *n_ += snprintf(b_ + *n_, c_ - *n_, __VA_ARGS__); if (*n_ > c_ - 2) *n_ = c_ - 2; } } } while (0)
static void a1a_put(const char *b);   /* radek do BOOTFIX (definice nize, presunuto z lvfix) */
static uint32_t sp_crc0, sp_dt, sp_sv[16];   /* kit: snimek testu (CRC zdroje pri zbrojeni, doba, verdikt pred nulovanim citacu) */
static volatile uint32_t ky_cfg = 0;   /* UK8: z rozdelene deklarace lvfix */
static const char *const ky_ken[KE_N] = { "REC", "LV", "RESUME", "MENU", "ZOOM", "ZRAM", "APPLY" };   /* ZR1 ZRAM: navrat ze zoomu na x1 s nahledem z RAM (do 1. snimku z RAM) */   /* FX682 MENU: zavreni ML menu v 5.8K / 5.7K 1.53, nahled z RAM jeste nebezi (OG2 pod menu stoji) */
static const char *const ky_ktn[8] = { "LIVE", "C13", "C13N", "C11A", "C11N", "C33", "OG", "ZM" };   /* ZM (FX785): nativni zoom z celku 1x1 */
static char ky_lb[560];   /* + HDMI band probe segment */
static volatile int ky_ln = 0;
static volatile uint32_t ky_llost = 0;
static uint32_t og2_nlog = 0;   /* UK8: z rozdelene deklarace lvfix */
#define OG2_NLOG 24u
static char og2_b[512];
static volatile uint32_t c169_logn = 0;   /* UK8: z rozdelene deklarace lvfix */
static volatile uint32_t c169h_logn = 0;   /* UK8: z rozdelene deklarace lvfix */
static volatile uint32_t lvg_logn = 0;   /* UK8: z rozdelene deklarace lvfix */
/* LVG1 ARBITR — jedine misto, kde lvfix restartuje LV (zoom x1→x5→x1, ~1,3 s cerno, rl_task blokovana <= 2,1 s).
 * Stav (drive lv_bounce_x): po vypinaci / SHUT_REQ NIC (pravidlo 1, ani log), ne za REC, jen zive LV x1 mimo menu, ne behem jineho reinitu (lb_ph;
 * lvplay vola pres API ze sve ulohy). Rozpocet (lvg_gate): jiny zdroj nez posledni reinit az po LVG_GAP_MS (tataz porucha ⇒ 1 oprava; vlastni retez
 * mechanismu — bs 2. pokus, PR kontrola po 3 s, LAD → stara pojistka — ma vlastni strop a projde), hlidac vzdy az po LVG_GAP_MS; max LVG_MAX_MIN / 60 s.
 * Po kazdem reinitu kontrola za LVG_CHK_MS (lvg_tick): FIRE zdravy ⇒ LT_LVG_OK. Log 1 radek BOOTFIX pres fio_append (DBG Log to card + fio_ok). */
static const char *const lvg_name[LVG_SRC_N] = { "BOOT", "PR", "LAD", "LAD-OFF", "WD", "PLAY", "TEST" };
static uint32_t hfrr_ssd[124], hfrr_n = 0, hfrr_t = 0, hfrr_d = 0, hfrr_vr = 0;   /* hfrr_vr = zachyceno v Canon 720p (HP1R) */
static volatile uint32_t x5h_logn = 0, x5h_dump = 0;   /* UK8: z rozdelene deklarace lvfix */
static void x5h_put(const char *b);   /* HM2: radek do BOOTFIX (definice lvfix_m0.inc) */
static inline uint32_t x5h_endxy(const x5h_t *xh, uint32_t x, uint32_t y) { return (y + (uint32_t)xh->H - 1u) * 3840u + 2u * (x + xh->W); }   /* konec EDMAC0 − buffer [E] */
/* X5HZ Z-test (B §5 P1, FX519): tentyz kod jako snimek (x5z_copy_buf, 5 prenosu) na vzoru v fio_malloc bufferu, vlastni kanaly 0x1D/0x21 pod zamkem r5cp_lk, pak CPU kontrola
 * kazdeho slova vystupu proti mape nejblizsiho souseda. Vzory: 2 → 5 (3.3K, W 3264 / P 6528, ch 4 = 2 periody) a 4 → 9 (3.5K, 3584 / 7168, ch 4). FX517/518 [M]: prenosy
 * s opakovanym ctenim i zapornym offsetem OK. 1× za zapnuti, rl_task (m0_tick): HDMI, LV bezi mimo REC/prehravac/menu, hned po startu LV; po vypinaci nic (pravidlo 1).
 * Hotovy test za bezicim rezimem zoom neozbroji hned (hold v x5_te2_tick) — az pri dalsi zmene sady / zaznamu. Bez fio_malloc / zamku ⇒ zok 3 (X5HC).
 * PH5 (07.11.): 3. vzor 2 → 5 na ML kanalech 0x19 → 0x11 pod edmac_memcpy_res_lock = presne cesta kopie za prehravani 1x1
 * (pa_cpml, x5cp_task pml) — vzory s opakovanym ctenim / zapornym off1 na techto kanalech dosud nikdy nebezely [K]. Vysledek jen x5z_zml (zok = vlastni kanaly beze zmeny).
 * Ne v sezeni prehravace (ps.on): dekoder drzi WR 0x21 = R5_WCH (FX273 [K]). */
static void x5h_put(const char *b);   /* radek do BOOTFIX (definice u x5h_tick) */
/* ═══ HD1 (28.10.2026, R10 A5) — PASIVNI RECON EXTERNIHO VYSTUPU pro pozdejsi test s monitorem: radek HDMI1 do BOOTFIX ═══════════════════
 * Jen cteni: property vystupu, stav EEKO (necache alias), aktivni radek te2, zobrazovane buffery *(*(0x24758 + 0/4) + 4), vram_lv, adresy zapisovacich
 * EDMAC (ktery kanal se hybe = kanal HDMI; ch5 = LCD), citace H1/LAD/pruhu/bounce, volna pamet. Zapis jen fio_append (Log to card + fio_ok: ne za REC,
 * ne 6 s po klavese REC, ne po vypinaci); rl_task po vypinaci spi. Kdy: 1× 10 s po 1. startu LV (reference, i na LCD), 2 s po udalosti vystupu
 * (pripojeni / odpojeni / kod / zrcadleni) a dokud je externi vystup aktivni 1×/10 s; strop HO1_MAX radku za zapnuti. */
#define HO1_MAX 150u   /* HV2: 40 ⇒ FX488 log uriznut po 377 s */
static uint32_t ho1_ea[14];   /* adresy zapisovacich EDMAC ch 0–6 (C0F04x08) a 0x10–0x16 (C0F26x08) pri poslednim vzorku */
static volatile uint32_t ho1_n = 0, ho1_mv = 0, ho1_evl = 0, ho1_evt = 0, ho1_last = 0, ho1_lv0 = 0, ho1_ref = 0, ho1_s = 0;
extern volatile int __attribute__((weak)) crop_hp_defer, crop_hp_centre;
extern volatile int __attribute__((weak)) crop_hp_rearm;
#define CROP_X0_TOP   50   /* = crop_rec CROP_X0_TOP: OB posun X0 UHD / 3K (UK17 konstanta, driv paka crop_x0_top) — jen log (ob_tick, kit KONFIG X0F1) */
#define CROP_X0_TOP4K 58   /* = crop_rec CROP_X0_TOP4K: OB posun X0 4K 2.71 (X0F5; driv paka crop_x0_top4k) — jen log (ob_tick, kit KONFIG X0F5) */
extern volatile int __attribute__((weak)) crop_33k_h1, crop_h1_cur, crop_h1_set, crop_h1_back, crop_h1_skip;   /* FX319 H1: HEAD1 (VD) = posun OB (paka, aktualni, zapisu, navratu, vynechano po vypinaci) */
extern int crop_czw __attribute__((weak)), crop_czw_req __attribute__((weak));   /* X0: crop_rec varianta cteni CENTER_Z (0 3.5K, 1 UHD, 2 4K, 3 3K vys.) — KONFIG + sonda X0 (lvfix_m0.inc) */
extern volatile int crop_czw_ina __attribute__((weak));   /* X0: paka IN-A/okno (1 koherentne) + citac zapisu v engio haku */
static uint32_t fx297_nlog = 0, e2f_epl = 0, e2f_fire = 0, e2f_th = 0, e2f_done = 0;
/* ═══ OG0 (29.10.2026, dev/og) — PASIVNI recon OPEN GATE: crop_rec „Full-res LiveView“ (crop_preset_index 12,
 * 6804 0x0F5C02FE, 7,40 fps, RAW 5936×3930) a „anamorphic fullres“ (13, 0x0EEE011B, 15,00 fps, RAW 2080×3820) — v archivu logu 0 mereni.
 * Meri: fps (jadro, stin casovacu), geometrii (shamem stin), RAW buffer ML (raw_info: adresa, rozmery, roztec; > 13,5 MB ⇒ raw.c fio_malloc SRM 0x2727000),
 * ch4 (bezi, ukazatel, 04410, xb/yb), PODIL casu, kdy ch4 bezi (1 vzorek/tik 1..5 s; predikce 96 % / 92 %), RYCHLOST zapisu ch4 (ukazatel +0x08 pred/po ~1 ms
 * cekani, max 8×; predikce 314 800 / 226 900 B/ms = roztec / doba radku) a zivost RAW (hash 64 slov po 4 s). NIC NEZAPISUJE do HW ani RAM (cteni EDMAC ch4
 * C0F044xx = mimo zamcene bloky; stin shamem). Hradlo: LV ds 1, cpi 12/13, ne REC, ne ML menu, ne po vypinaci; 1 s klid, 1..5 s vzorky ⇒ 2 radky „OG0“
 * do BOOTFIX (fio_ok); max 2 zaznamy na rezim za zapnuti. */
/* ═══ ZB1 (FX673, FX671: v 1x3 5.7K pri zoomu ~1 s „velke pruhledne ML listy nahore a dole“, mozna i jinde) — PASIVNI recon, jen s debug kitem.
 * Kandidati [K]: (a) vychozi movie cropmarks jadra (Outside frame Dim = index 3 COLOR_TRANSPARENT_BLACK, v zrcadle bvram priznak 0x80; GD1 [M] cm 4 = Dim) se starym
 * obdelnikem 1x3 z lvfix_gd_rect, dokud mlv_lite refresh_cropmarks neprepocita (v x5 s RAW is_zoom_mode_so_no_zebras = 0 ⇒ cropmarks se kresli i v zoomu);
 * (b) ML info listy (lens.c should_draw_bottom_bar = 1, kdyz je Canon brana zavrena). Po kazde zmene lv_dispsize (LV, mimo REC / menu) 25 vzorku po 100 ms:
 * BMP index v x 360 na y 12 / 70 / 410 / 470 + nibble (1 zrcadlo 0x80 na y 70, 2 na y 410, 4 Canon brana zavrena, 8 obdelnik movie cropmarks nastaven).
 * 1 radek „ZB1“ do BOOTFIX za prechod (max 8 za zapnuti). Jen cteni RAM (BMP, zrcadlo, promenne jadra); nic nekresli, po vypinaci nic. */
#define ZB1_N 25u
static uint32_t zb1_ds = 0, zb1_from = 0, zb1_to = 0, zb1_k = 0, zb1_act = 0, zb1_lines = 0, zb1_edges = 0, zb1_s[ZB1_N][2];
static int zb1_y1 = -1, zb1_y2 = -1;
/* ═══ X0 (29.10.2026) — PASIVNI recon sirsiho / vyssiho CENTER_Z (crop_rec crop_czw 1 UHD / 2 4K / 3 3K vys.) ═══
 * Otazka: dava senzor v x5 platna data za sl. 3744 (UHD W 4000, 4K W 4256) a za r. 1896 (3K vys. 1980 r.)? Nikdo sirsi x5 nez 3744 nezkousel.
 * Sonda cte Canon RAW (MEM 0x25F1C+0x34, necache alias) 2× na tez adrese: baseline 3 s a vzorek 28 s po startu varianty (zivost ≥ 25 s): stredni uroven pasem po 64 sl.
 * na 4 radcich (15/40/65/90 % vysky, sude r.) a pasem po 32 r. ve 3 svislych pruzich po 64 px (L sl. 160, stred, P = W − 96). + geometrie, fps (CZ8 STOP x5), ch4 pri STOP,
 * slurp po STOP, citac zapisu IN-A/okna crop_rec. NIC nezapisuje do HW ani RAM jinych modulu; radky do BOOTFIX jen pres fio_ok. Jednou za zapnuti na variantu.
 * Hradlo: LV x5 (ds 5), crop_preset_index 5, crop_czw 1..3, ne REC, ne ML menu, ne po vypinaci. ~100 k px necache cteni ≈ 10–20 ms v rl_task (2× na variantu). */
#define X0_NR 4u
#define X0_NB 68u
#define X0_NV 64u
static uint16_t x0_cb[2][X0_NR][X0_NB], x0_rb[2][3][X0_NV];   /* [vzorek][radek][pasmo 64 sl.], [vzorek][pruh][pasmo 32 r.] */
static uint32_t x0_st = 0, x0_t0 = 0, x0_var = 0, x0_done = 0, x0_n8[2], x0_ms[2], x0_hn[2], x0_base = 0;
static volatile uint32_t apo_logged = 0, apo_log_t = 0;   /* UK8: z rozdelene deklarace lvfix */
static volatile uint32_t hm_sw_t = 0, hm_sw_last = 0, hm_n = 0, hm_logged = 0;   /* UK8: z rozdelene deklarace lvfix */
static volatile uint32_t hw_bad_t = 0;   /* UK8: z rozdelene deklarace lvfix */
static volatile uint32_t x5r_key = 0xFFFFFFFFu, x5r_t0 = 0, x5r_last = 0;   /* UK8: z rozdelene deklarace lvfix */
extern volatile uint32_t __attribute__((weak)) mlvl_og1[7];      /* OG1 (29.10.): mlv_lite uvolnil SRM pro RAW open gate / anam. fullres — popis u deklarace v mlv_lite */
extern volatile int __attribute__((weak)) crop_edo_n1;
extern volatile int __attribute__((weak)) crop_f10, crop_x5_wn10;
/* FX168 I1: 1 radek stavu na LV sezeni v 3.3K x5 (BOOTFIX, 3 s po startu sezeni; max 20 na zapnuti) — boot test „3.3K full“ (R6 I1): sada, okno, L1, alloc/s.
 * Jen cteni + 1 append pres fio_append (fio_ok, DBG_LOG; po vypinaci ani za REC nic). */
static uint32_t x5ss_t = 0, x5ss_st = 0, x5ss_n = 0, x5ss_a0 = 0;
extern int fps_get_current_x1000();   /* jadro (fps.h): fps ze stinu casovacu A/B */
/* FX446 TTLM (30.10. noc): FX445 [M] — komprese 1x3 za REC NEzacina v okne STOP→START (TTL_Start 0/438 pred START, jediny -3 mel start 32,4 ms po STOP).
 * H-C37b [H]: TTL bezi jeste pri dalsim STOP listu (41,7 ms; STOP pise C0F37270 = 0x80000000, [M FX241] zapis do C0F37270 za behu TTL zabil kompresi 7/7) ⇒ -3.
 * Cisty merici kod (zadny zasah do chovani): pre() v compress_task pred TTL snimne posledni STOP + citac STOPu, post() po kompresi zapise
 * tabulku [dalsi STOP behem TTL][chyba], histogramy startu (TTL − posl. STOP) a delky TTL po 2 ms a prvnich 8 chyb. Jen 1x3 (ne ES2 / r5_keep). */
static volatile uint32_t tm_s0 = 0, tm_t0 = 0, tm_n0 = 0, tm_ok = 0, tm_tab[2][2], tm_hs[24], tm_hd[24], tm_ev[8][6], tm_evn = 0, tm_all = 0;
/* FX171 F10: kontrola okna IN-A v x10 presetu „3.3K full“ — 1 radek BOOTFIX za x10 sezeni po 2 s klidu:
 * stin 383D4/DC (readback zapisu crop_rec) + citace haku za okno (wn10 = haky s potlacenou sadou, edo = vsechny haky 33K; predikce wn10 == edo > 0). Jen cteni. */
static uint32_t f10_t = 0, f10_done = 0, f10_n = 0, f10_w0 = 0, f10_e0 = 0;
static const uint32_t hw_heads[8] = { 0x4AE00000u, 0x4D600000u, 0x50000000u, 0x52800000u, 0x56000000u, 0x58800000u, 0x5B000000u, 0x5D800000u };
static uint8_t hw_ok[8];
/* X5T16: osa 1-shot HNED do vlastniho souboru (M0 az za 3 s — kdyby LV mezitim zamrzlo, aspon tohle) */
static volatile uint32_t x5d_fw = 0;
/* ═══ CZ0 (16.10.2026, fork 3.5K) — PASIVNI recon 3.5K (crop_rec CENTER_Z = crop_preset_index 5) pro PRESNY plny nahled ═══
 * Co a1 (RAW z RAM → HW cesta, G8 / O4) v CENTER_Z potrebuje a nikdy nebylo zmereno: RAW buffer Canonu (MEM 0x25F1C+0x34: adresa, raw_info rozmery/rozteč, kolize s DEVA/DEVB/
 * A1T_BLK/pyramidou FIRE pool A/fs0 mlv_lite), ch4 (xb/yb, adresa, bezi), HIV 26808/26810, pady IN-A 38080..94 + 3801C, STOP list x5 (x5r_ptr 0x32958), okno 383D4/DC,
 * develop/LCD registry, zaznam mlv_lite (FX193 export) a ZIVOST oblasti (hash 64 vzorku pres necache alias, 2 vzorky po 1 s: zmena = nekdo tam zapisuje).
 * NIC NEZAPISUJE do HW ani do RAM (jen MEM/shamem cteni, radky do BOOTFIX pres fio_ok). Hradlo: LV x5 (ds 5), crop_preset_index 5, ne REC, ne ML menu, ne po vypinaci;
 * 3 s klidu (1. vzorek) + 1 s (2. vzorek) ⇒ 3 radky „CZ0“; max 2 sezeni za zapnuti. Predikce cisel v README buildu, ktery CZ0 nese. */
static uint32_t cz0_t = 0, cz0_st = 0, cz0_n = 0, cz0_h[2][7];
static uint32_t og0_t = 0, og0_st = 0, og0_n[2] = { 0, 0 }, og0_s = 0, og0_r = 0, og0_h0 = 0, og0_bw = 0, og0_bwn = 0, og0_bwmn = 0, og0_bwmx = 0, og0_f0 = 0;
/* ═══ CZ5 (17.10., FX205; CZRAW1799_1 = sum vsude krome
 * prepaleneho okna = 14b RAW posunuty o ne-nasobek 14 B [jako FX150R 3.3K]) — PASIVNI vzorkovac sumu RAW 10×/s: 32 px RAW r. 900 od sl. 1400 (56 B, necache),
 * metrika m = Σ|p − p+2| / 30 (cisty obraz ~10–300, posun/smeti ~3000–5500). Klic stavu = rezim (cpi) × sada × a1 × menu; 1 radek BOOTFIX na klic po 64 vzorcich
 * (max 12 / zapnuti): retezec C/N (RAW Canonu) a c/n (fs0 = RAW2, kdyz aktivni) + min..max + ch4 pri STOP (16 snimku a1) + cile slurpu ML. Nic nezapisuje do HW/RAM. */
static uint32_t cz5_key = 0xFFFFFFFFu, cz5_i = 0, cz5_nl = 0, cz5_mn = 0, cz5_mx = 0, cz5_done[12], cz5_nd = 0;
static char cz5_s1[68], cz5_s2[68];
/* MOD47: 27.09. vyslovne chce tlacitko ⇒ JEDNORAZOVY zapis citacu na klik (mimo REC).
 * Vyjimka z pravidla „zadne logy na kartu“: zadny prubezny log, zadny zapis pri vypinani. */
static int zap_last = -1;
static char m0_sfx[4] = "";
static int m0_nseen;
static uint32_t m0_cur;
/* registr: S = stin engio (shamem_read), M = zivy MEM (EDMAC / RAM) */
typedef struct { uint32_t a; uint8_t mem; const char *nm; } m0_reg_t;
static const m0_reg_t m0_regs[] = {
    { 0xC0F06800u, 0, "6800 readout start" }, { 0xC0F06804u, 0, "6804 readout" }, { 0xC0F06008u, 0, "6008 timer A" },
    { 0xC0F06014u, 0, "6014 timer B" }, { 0xC0F0713Cu, 0, "713C HEAD3" }, { 0xC0F07150u, 0, "7150 HEAD4" },
    { 0xC0F08184u, 0, "08184 prepro V-1" }, { 0xC0F08548u, 0, "08548 RSHD" }, { 0xC0F08180u, 0, "08180 (720p bit)" },
    { 0xC0F37014u, 0, "37014 (720p 0x22)" }, { 0xC0F37A70u, 0, "37A70 PSET" }, { 0xC0F37B8Cu, 0, "37B8C PSET" },
    { 0xC0F37AD0u, 0, "37AD0 PSET" }, { 0xC0F2E02Cu, 0, "2E02C PSET" }, { 0xC0F08B64u, 0, "08B64 PSET" },
    { 0xC0F080B0u, 0, "080B0 PSET" }, { 0xC0F08B6Cu, 0, "08B6C 08184-7" }, { 0xC0F2E03Cu, 0, "2E03C 08184-8" },
    { 0xC0F38024u, 0, "38024 develop in" }, { 0xC0F383D4u, 0, "383D4 okno x0y0" }, { 0xC0F383DCu, 0, "383DC okno x1y1" },
    { 0xC0F38070u, 0, "38070 DSET" }, { 0xC0F38080u, 0, "38080 DSET" }, { 0xC0F38094u, 0, "38094 DSET" },
    { 0xC0F42014u, 0, "42014 DSET" }, { 0xC0F4204Cu, 0, "4204C DSET" }, { 0xC0F11394u, 0, "11394 EEKO size" },
    { 0xC0F1A00Cu, 0, "1A00C develop" }, { 0xC0F1155Cu, 0, "1155C LESRSZ i1 in" }, { 0xC0F11548u, 0, "11548 LESRSZ i1 V" },
    { 0xC0F11508u, 0, "11508 LESRSZ i1 H" }, { 0xC0F1150Cu, 0, "1150C i1 H n|d" }, { 0xC0F11510u, 0, "11510 i1 H p|k" },
    { 0xC0F11514u, 0, "11514 i1 H" }, { 0xC0F11518u, 0, "11518 i1 H out-1" }, { 0xC0F1151Cu, 0, "1151C i1 H in" }, { 0xC0F1154Cu, 0, "1154C i1 V n|d" },
    { 0xC0F11558u, 0, "11558 i1 V out-1" }, { 0x41E81A80u, 1, "EEKO slot idx (81A80)" }, { 0x41E4C284u + 5u * 0x38u, 1, "EEKO tab5 [0] H n" },
    { 0x41E4C284u + 5u * 0x38u + 4u, 1, "EEKO tab5 [1] H d" }, { 0x41E4C284u + 5u * 0x38u + 8u, 1, "EEKO tab5 [2] V n" }, { 0xC0F11AC8u, 0, "11AC8 LESRSZ i2 V" }, { 0xC0F11ACCu, 0, "11ACC LESRSZ i2 V ratio" },
    { 0xC0F11B88u, 0, "11B88 LESRSZ i4" }, { 0xC0F04210u, 0, "04210 YUV ch02" }, { 0xC0F04A10u, 0, "04A10 hdsz ch0A" },
    { 0xC0F04410u, 1, "04410 ch4 RAW yb|xb" }, { 0xC0F26808u, 1, "26808 Hiv adresa" }, { 0xC0F26810u, 1, "26810 Hiv yb|xb" },
    { 0xC0F04A08u, 1, "04A08 develop ptr" }, { 0xC0F26308u, 1, "26308 ch13 ptr" },
    { 0x000567C8u + 0x14u, 1, "SSLT S+0x14 W" }, { 0x000567C8u + 0x1Cu, 1, "SSLT S+0x1C H" },
    { 0x000567C8u + 0x28u, 1, "SSLT S+0x28 x0" }, { 0x000567C8u + 0x2Cu, 1, "SSLT S+0x2C y0" },
    { 0x00056910u + 0x24u, 1, "mcfg +0x24" }, { 0x00056910u + 0x40u, 1, "mcfg +0x40" },
    { 0x000329F8u, 1, "Hiv struct yb (0x329F8)" }, { 0x0002D324u + 0x18u, 1, "2D324+18 vystup" },
    { 0x0002D324u + 0x24u, 1, "2D324+24 p1" }, { 0x0002D324u + 0x28u, 1, "2D324+28 p2" },
    /* FX4 T0 (#16, plan project_PLAN_169): LCD orez Canonu (x5/x10) — predikce x10: 11930 0x00C00120, 11934 0x02400361, 110C0 0x15; x1: 110C0 6 */
    { 0xC0F110C0u, 0, "110C0 LCD zdroj" }, { 0xC0F110D8u, 0, "110D8 vyber zdroje" }, { 0xC0F11928u, 0, "11928 orez" },
    { 0xC0F1192Cu, 0, "1192C orez" }, { 0xC0F11930u, 0, "11930 orez x0y0" }, { 0xC0F11934u, 0, "11934 orez x1y1" },
    { 0xC0F11938u, 0, "11938 orez" }, { 0xC0F1193Cu, 0, "1193C orez" }, { 0xC0F11940u, 0, "11940 orez" }, { 0xC0F11944u, 0, "11944 orez" },
    /* X5T0 (11.10.): sirkove zavisle vystupy SSLT (W_SET §2, predikce nativ 299/298/300) */
    { 0xC0F38078u, 0, "38078 SSLT W" }, { 0xC0F3807Cu, 0, "3807C SSLT W" }, { 0xC0F38084u, 0, "38084 SSLT W" },
    { 0xC0F380A0u, 0, "380A0 SSLT W" }, { 0xC0F380A4u, 0, "380A4 SSLT W" },
    /* X5T1c: pyramida L0 (FUN_0068ff40: 3846C = pitch S+0xCC & 0x7FFF0) + 38434/38444 */
    { 0xC0F38434u, 0, "38434 pyr" }, { 0xC0F38444u, 0, "38444 pyr" }, { 0xC0F38448u, 0, "38448 pyr L0" }, { 0xC0F3844Cu, 0, "3844C pyr L0" },
    { 0xC0F38450u, 0, "38450 pyr L0" }, { 0xC0F38454u, 0, "38454 pyr L0" }, { 0xC0F38458u, 0, "38458 pyr L0" }, { 0xC0F3845Cu, 0, "3845C pyr L0" },
    { 0xC0F38460u, 0, "38460 pyr L0" }, { 0xC0F38464u, 0, "38464 pyr L0" }, { 0xC0F38468u, 0, "38468 pyr L0" }, { 0xC0F3846Cu, 0, "3846C pyr L0 pitch" },
    { 0xC0F38470u, 0, "38470 pyr L0" }, { 0xC0F38474u, 0, "38474 pyr L0" }, { 0xC0F38478u, 0, "38478 pyr L0" }, { 0xC0F3847Cu, 0, "3847C pyr L0" },
    /* X5T3 (LCD_WIDTH_PATH.md): LCD decim/frakce + EEKO ctx 0x01E8053C */
    { 0xC0F11184u, 0, "11184 H decim" }, { 0xC0F11188u, 0, "11188 H decim" }, { 0xC0F11588u, 0, "11588 V decim" }, { 0xC0F11590u, 0, "11590 V decim" },
    { 0xC0F112C8u, 0, "112C8 H frakce" }, { 0xC0F11308u, 0, "11308 V frakce" }, { 0xC0F11314u, 0, "11314 V frakce" },
    { 0x01E8053Cu + 0x0Cu, 1, "EEKO ctx +0C" }, { 0x01E8053Cu + 0x10u, 1, "EEKO ctx +10" }, { 0x01E8053Cu + 0x14u, 1, "EEKO ctx +14" },
    { 0x01E8053Cu + 0x18u, 1, "EEKO ctx +18" }, { 0x01E8053Cu + 0x1Cu, 1, "EEKO ctx +1C" }, { 0x01E8053Cu + 0x20u, 1, "EEKO ctx +20" },
    { 0x01E8053Cu + 0x28u, 1, "EEKO ctx +28" }, { 0x01E8053Cu + 0x2Cu, 1, "EEKO ctx +2C" }, { 0x01E8053Cu + 0x90u, 1, "EEKO ctx +90" },
    /* X5T5: Bilaluv blok (Crop-mood-eosm-filmgate crop_rec ř. 2862–2892): Black_Bar + geometrie 3B/3A (Ph) a 389xx (Ph/4) — stin */
    { 0xC0F3B038u, 0, "3B038 Black_Bar" }, { 0xC0F3B088u, 0, "3B088 Black_Bar" }, { 0xC0F3B054u, 0, "3B054 (Pv+6,Ph+7)" },
    { 0xC0F3B070u, 0, "3B070 (Pv+6,Ph+57)" }, { 0xC0F3B074u, 0, "3B074 (Pv,Ph+57)" }, { 0xC0F3B0D8u, 0, "3B0D8" }, { 0xC0F3B0DCu, 0, "3B0DC (Pv,Ph+4F)" },
    { 0xC0F3A04Cu, 0, "3A04C (Pv+6,Ph/4+5)" }, { 0xC0F3A0A0u, 0, "3A0A0 (Pv+A,Ph+B)" }, { 0xC0F3A0B0u, 0, "3A0B0 (Pv+A,Ph+8)" },
    /* X5L1c (NOC_L1_SYNTEZA §6): ctecka urovne 0 — orez (pad − okraj 14) >> 1 (3279 0x00020002, 3285 0x7FFD7FFD, 3287 0), radek, sirka, roztec */
    { 0xC0F3AC04u, 0, "3AC04 L0A orez" }, { 0xC0F3AC38u, 0, "3AC38 L0B orez" }, { 0xC0F3ABE0u, 0, "3ABE0 L0 radek" }, { 0xC0F3ABFCu, 0, "3ABFC L0 sirka" },
    { 0xC0F3ABECu, 0, "3ABEC L0 roztec" },
    /* X5L1d: tabulky develop od ARM kazdy job (FF34310C) — predikce ze statickych ROM tabulek, stejne 3279 i 3287 */
    { 0xC0F2C044u, 0, "2C044 0x31C b20/16" }, { 0xC0F2C058u, 0, "2C058 Postpro" }, { 0xC0F2C05Cu, 0, "2C05C Postpro" }, { 0xC0F2C060u, 0, "2C060 Postpro" },
    { 0xC0F2C064u, 0, "2C064 Postpro" }, { 0xC0F2C068u, 0, "2C068 Postpro" }, { 0xC0F2C06Cu, 0, "2C06C Postpro" }, { 0xC0F2C070u, 0, "2C070 Postpro" },
    { 0xC0F2C074u, 0, "2C074 Postpro" }, { 0xC0F2C078u, 0, "2C078 Postpro" }, { 0xC0F2C07Cu, 0, "2C07C Postpro" }, { 0xC0F2C080u, 0, "2C080 Postpro" },
    { 0xC0F2C084u, 0, "2C084 Postpro" }, { 0xC0F2C088u, 0, "2C088 Postpro" }, { 0xC0F2C08Cu, 0, "2C08C Postpro" }, { 0xC0F2C090u, 0, "2C090 Postpro" },
    { 0xC0F2C094u, 0, "2C094 Postpro" }, { 0xC0F2C098u, 0, "2C098 Postpro" }, { 0xC0F2C09Cu, 0, "2C09C Postpro" }, { 0xC0F2C0A0u, 0, "2C0A0 Postpro" },
    { 0xC0F2C0A4u, 0, "2C0A4 Postpro" }, { 0xC0F2C0A8u, 0, "2C0A8 Postpro" }, { 0xC0F2C0ACu, 0, "2C0AC Postpro" },
    { 0xC0F20000u, 0, "20000 Lotus LUT" }, { 0xC0F20004u, 0, "20004 Lotus LUT" }, { 0xC0F20008u, 0, "20008 Lotus LUT" }, { 0xC0F2000Cu, 0, "2000C Lotus LUT" },
    { 0xC0F3D020u, 0, "3D020 0x318" }, { 0xC0F3D024u, 0, "3D024 0x318" }, { 0xC0F3D028u, 0, "3D028 0x318" }, { 0xC0F3D02Cu, 0, "3D02C 0x318" },
    { 0xC0F38934u, 0, "38934" }, { 0xC0F38960u, 0, "38960" }, { 0xC0F389A4u, 0, "389A4" }, { 0xC0F389B4u, 0, "389B4" },
    { 0xC0F389D4u, 0, "389D4" }, { 0xC0F389E4u, 0, "389E4" }, { 0xC0F389ECu, 0, "389EC" },
};
#define M0_NR (sizeof(m0_regs) / sizeof(m0_regs[0]))
/* predikce: { 6804, nazev, { {reg, hodnota} ..., {0,0} } } — hodnota 0x0 = neznama (jen zapsat) */
typedef struct { uint32_t r6804; const char *nm; uint32_t p[24][2]; } m0_pred_t;
static const m0_pred_t m0_pred[] = {
    { 0x0962011Bu, "1x3 2.46 24p (FIRE; ref.)", { { 0xC0F08184u, 0x905u }, { 0xC0F0713Cu, 0x930u }, { 0xC0F07150u, 2311u }, { 0x000567E4u, 2272u } /* FIRE stin SSLT ⇒ ziva kopie [O] */, { 0, 0 } } },
    { 0x093A011Bu, "1x3 16:9/2.39 24p (FIRE)", { { 0xC0F0713Cu, 0x930u }, { 0xC0F07150u, 2311u }, { 0, 0 } } },
    { 0x0528011Bu, "nativ 1080p (ref.)", { { 0xC0F08184u, 0x525u }, { 0xC0F38024u, 0x05250207u }, { 0xC0F383DCu, 0x05250207u },
      { 0xC0F11394u, 0x04F9076Fu }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0xC0F07150u, 0x527u }, { 0x000567E4u, 1280u }, { 0, 0 } } },
    /* R9: 25p — FIRE nema (init_gate 0) ⇒ ocekavan nativ downstream (pozor: ctl_apply muze menit te2) */
    { 0x08F8011Bu, "1x3 2.46 25p (R9)", { { 0xC0F06014u, 0x9BDu }, { 0xC0F06008u, 0x01800180u }, { 0xC0F0713Cu, 0x8F8u }, { 0xC0F07150u, 0x527u },
      { 0xC0F08184u, 0x525u }, { 0xC0F38024u, 0x05250207u }, { 0xC0F383DCu, 0x05250207u }, { 0xC0F11394u, 0x04F9076Fu }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0, 0 } } },
    { 0x08D6011Bu, "1x3 pomer 25p (R9)", { { 0xC0F06014u, 0x9BDu }, { 0xC0F06008u, 0x01800180u }, { 0xC0F0713Cu, 0x8D6u }, { 0xC0F07150u, 0x527u },
      { 0xC0F08184u, 0x525u }, { 0xC0F11394u, 0x04F9076Fu }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0, 0 } } },
    /* R10: 720p — nativ a 3x3 presety (downstream = nativ 720p) */
    { 0x02B6011Bu, "nativ 720p (R10 ref.)", { { 0xC0F08184u, 0x2B3u }, { 0xC0F1A00Cu, 0x0281076Fu }, { 0xC0F11394u, 0x027F076Fu }, { 0xC0F1155Cu, 0x028104FFu },
      { 0xC0F11ACCu, 0x00030004u }, { 0xC0F38024u, 0x02B30207u }, { 0xC0F383D4u, 0x001D0020u }, { 0xC0F383DCu, 0x02B40207u },
      { 0xC0F0713Cu, 0x2B4u }, { 0xC0F07150u, 0x26Du }, { 0x000567E4u, 656u }, { 0xC0F04210u, 0x018A06F0u }, { 0, 0 } } },
#define M0_720 { 0xC0F08184u, 0x2B3u }, { 0xC0F1A00Cu, 0x0281076Fu }, { 0xC0F11394u, 0x027F076Fu }, { 0xC0F11ACCu, 0x00030004u }, { 0xC0F38024u, 0x02B30207u }, { 0x000567E4u, 656u }
    { 0x0343011Bu, "3x3 60p (R10)", { { 0xC0F06014u, 0x3E8u }, { 0xC0F0713Cu, 0x32Bu }, { 0xC0F07150u, 0x2E5u }, { 0xC0F04410u, 0x03400E38u }, M0_720, { 0, 0 } } },
    { 0x03DE011Bu, "3x3 50p (R10)", { { 0xC0F06014u, 0x4AFu }, { 0xC0F0713Cu, 0x3DEu }, { 0xC0F07150u, 0x3D2u }, { 0xC0F04410u, 0x03DB0E38u }, M0_720, { 0, 0 } } },
    { 0x0438011Bu, "3x3 48p (R10)", { { 0xC0F06014u, 0x4E1u }, { 0xC0F0713Cu, 0x421u }, { 0xC0F07150u, 0x3DBu }, { 0xC0F04410u, 0x04350E38u }, M0_720, { 0, 0 } } },
    { 0x0456011Bu, "3x3 45p (R10)", { { 0xC0F06014u, 0x531u }, { 0xC0F0713Cu, 0x440u }, { 0xC0F07150u, 0x3CFu }, { 0xC0F04410u, 0x04530E38u }, M0_720, { 0, 0 } } },
    /* OG0 (29.10.): open gate = crop_rec Full-res LV, anam. fullres — downstream = nativ 1080p (crop_rec ho nemeni) [K];
     * 713C/7150 = Canon nativ (0x55E/0x527 [M M0 r1c]) + YRES_DELTA 2612 (fullres; reg_override_HEAD34); anam. jen 713C 0xEEE (reg_override_bits HEAD4 nesaha);
     * 04410 (ch4 yb|xb) M0 cte MEM ⇒ vzdy 0 [M] ⇒ tady ne; predikce 0x0F592894 / 0x0EEB0E38 hlasi OG0 (shamem, jako jadro edmac_get_length) */
    { 0x0F5C02FEu, "open gate Full-res LV (OG0)", { { 0xC0F06800u, 0x00010018u }, { 0xC0F06008u, 0x03170317u }, { 0xC0F06014u, 0xFFEu }, { 0xC0F0713Cu, 0xF92u },
      { 0xC0F07150u, 0xF5Bu }, { 0xC0F38024u, 0x05250207u }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0xC0F11394u, 0x04F9076Fu }, { 0, 0 } } },
    { 0x0EEE011Bu, "anamorphic fullres 1x3 (OG0)", { { 0xC0F06800u, 0x00010017u }, { 0xC0F06008u, 0x01800180u }, { 0xC0F06014u, 0x103Au }, { 0xC0F0713Cu, 0xEEEu },
      { 0xC0F07150u, 0x527u }, { 0xC0F38024u, 0x05250207u }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0xC0F11394u, 0x04F9076Fu }, { 0, 0 } } },
    /* R11: x5 — nativ, 3.3K, 3.5K CENTER_Z (downstream = nativ x5) */
#define M0_X5 { 0xC0F08184u, 0x563u }, { 0xC0F37A70u, 0x056303A7u }, { 0xC0F08548u, 0x05630E9Cu }, { 0xC0F26810u, 0x05630008u }, { 0xC0F1A00Cu, 0x02FF047Fu }, \
              { 0xC0F11394u, 0x02FF047Fu }, { 0xC0F1155Cu, 0x02FF047Fu }, { 0xC0F11ACCu, 0x0020002Du }, { 0xC0F38070u, 0x0317012Au }, { 0xC0F42014u, 0x0317012Au }, \
              { 0xC0F4204Cu, 0x0316012Au }, { 0xC0F04A10u, 0x03000900u }, { 0xC0F07150u, 0x538u }, { 0x000567E4u, 784u }, { 0x00056934u, 792u }, { 0x000329F8u, 0x563u }
    { 0x056601EBu, "nativ x5 (R11 ref.)", { M0_X5, { 0xC0F383D4u, 0x02080261u }, { 0, 0 } } },
    { 0x076A01C3u, "3.3K x5 (R11)", { M0_X5, { 0xC0F0713Cu, 0x76Au }, { 0xC0F06014u, 0x848u }, { 0xC0F06008u, 0x01D701D7u }, { 0xC0F38024u, 0x05630357u },
      { 0xC0F383D4u, 0x822A8129u }, { 0xC0F383DCu, 0x85428254u } /* X5C1 */, { 0xC0F04410u, 0x07671768u }, { 0, 0 } } },
    { 0x070001EBu, "3.5K x5 CENTER_Z (R11)", { M0_X5, { 0xC0F0713Cu, 0x700u }, { 0xC0F04410u, 0x06FD1998u }, { 0, 0 } } },
    /* X0 (29.10.): sirsi / vyssi CENTER_Z (crop_rec czw_tab) — downstream nativ x5 (okno 299 × 792), IN-A = sirka cteni, ch4 yb = hi − 3, xb = W·14/8 */
    { 0x063E020Bu, "X0 UHD x5 (W 4000)", { M0_X5, { 0xC0F0713Cu, 0x63Eu }, { 0xC0F06008u, 0x02220222u }, { 0xC0F06014u, 0x725u }, { 0xC0F38024u, 0x056303E7u },
      { 0xC0F383D4u, 0x81D28170u }, { 0xC0F383DCu, 0x84EA829Bu }, { 0xC0F04410u, 0x06801B58u }, { 0, 0 } } },
    { 0x0624022Bu, "X0 4K x5 (W 4256)", { M0_X5, { 0xC0F0713Cu, 0x624u }, { 0xC0F06008u, 0x02400240u }, { 0xC0F06014u, 0x6C6u }, { 0xC0F38024u, 0x05630427u },
      { 0xC0F383D4u, 0x81A28190u }, { 0xC0F383DCu, 0x84BA82BBu }, { 0xC0F04410u, 0x06211D18u }, { 0, 0 } } },
    { 0x07BE01ABu, "X0 3K vys. x5 (W 3232)", { M0_X5, { 0xC0F0713Cu, 0x7BEu }, { 0xC0F06008u, 0x01BF01BFu }, { 0xC0F06014u, 0x8B9u }, { 0xC0F38024u, 0x05630327u },
      { 0xC0F383D4u, 0x82208110u }, { 0xC0F383DCu, 0x8538823Bu }, { 0xC0F04410u, 0x07BB1618u }, { 0, 0 } } },
};
#define M0_NP (sizeof(m0_pred) / sizeof(m0_pred[0]))
#define M0_SEEN 24
static uint32_t m0_seen[M0_SEEN];
static int m0_nseen = 0;
static uint32_t m0_cur = 0, m0_since = 0;
static uint32_t x5o_h[2][16];
static volatile uint32_t x5o_n = 0;
/* HFRR (29.10.2026): PASIVNI recon pro 3x3 HFR v Canon 1080p (krok 2) — zadny zapis do HW ani RAM Canonu.
 * (a) M0 zaznam 3x3 x1 (6804 0x0528011B, ds 1) ma klic i soubor podle timer B ⇒ 23.976 / 25 / 40 (Frame rate FPS1) kazdy zvlast: M0_0528011B_B<6014>.TXT;
 * (b) slot SSDEV (develop deskriptor 0x1F0) zachyceny pri initu LV ve 3x3 x1 (crop_preset 0 nebo 14) + rozdil proti ROM k1 0xFF93FAA0 =
 *     premisa emulace cmd2 (analysis_hfrb/emu_x1_hfr.py: k1 nativ = M0 bitove, DEV 754–1082 bez assertu). Jen s debug kitem (Mode recorder M0), po vypinaci nic. */
#define HFRR_K1 0xFF93FAA0u   /* ROM slot k1 (x1 1080p), tools/emu ROM_SLOTS */
static inline int hfrr_x1(uint32_t r6) { return r6 == 0x0528011Bu && lv_dispsize == 1 && !x5_act(); }
static inline int m0_tb(uint32_t r6) { return hfrr_x1(r6) || (lv_dispsize == 1 && !x5_act() && video_mode_resolution == 1); }   /* FX508 R10: i Canon 720p (3x3 45..60p) klic + soubor podle timer B ⇒ polo-nastaveny rezim po bounce = vlastni M0_<6804>_B<6014> */
static volatile int32_t lat_smax = 0;   /* UK8: z rozdelene deklarace lvfix */
static uint32_t e7_t0 = 0;   /* UK8: z rozdelene deklarace lvfix */
static volatile uint32_t dg_logged = 0;   /* UK8: z rozdelene deklarace lvfix */
/* DIS1 (crop_rec): dual ISO — volby + citace jen pro log (cteni) */
#define DIS_RD(x) (&(x) ? (int)(x) : -1)
extern volatile int __attribute__((weak)) crop_cz_cut;   /* CZ11/CZ12: crop_rec — radku cteni senzoru mene ve 3.5K (vsechny Preview; jen log) */
extern volatile int crop_p25_sub __attribute__((weak));
#define HPT_MASK (*(volatile uint32_t *)0x00024CACu)
static volatile uint32_t gd1_sn = 0, gd1_sgd = 0, gd1_sset = 0, gd1_szsr = 0, gd1_sdfe = 0, gd1_smz = 0, gd1_nlog = 0;
extern volatile int __attribute__((weak)) crop_cm_2kp_v;    /* FX299: crop_rec volba Preview 2K (0 Full K5 / 1 1:1) */
static void gd1_tick(uint32_t now);   /* FX299 (definice u lvfix_native_preview) */
static void kib_ov_tick(uint32_t now);   /* KIB HG1/KEY1 (definice u dbg_osd_step) */
extern volatile uint32_t kib_hg[] __attribute__((weak));            /* HG1: rup pokusu, uspechu, zmen bufferu, ms zmeny, adresa, CBR */
struct kib_ev { int ms, type, param, obj, arg; };
extern struct kib_ev kib_evr[] __attribute__((weak));               /* KEY1: kruh 64 GUI udalosti vsech typu (gui.c) */
extern volatile uint32_t kib_evn __attribute__((weak));
extern int falsecolor_draw, falsecolor_palette, hist_draw;
extern int falsecolor_rate __attribute__((weak));
static void p25_tick(uint32_t now);   /* P25 (definice za ob_tick) */
extern int bitdepth_cfg __attribute__((weak));   /* FX348: crop_rec Bit depth (0 = 14 b, 1..4 = 8/9/10/12 b analog; jen do KONFIG) */
static volatile uint32_t lat_n = 0;
static char lat_task[11];
extern volatile uint32_t __attribute__((weak)) crop_sio_nrec;   /* K2: crop_rec SIO haky za REC bez prace navic (RC13 konstanta) — pocet REC od zapnuti */
extern int get_global_draw_setting(void);   /* FX299 GD1 */
extern int console_visible;
static uint32_t con_n = 0, con_tv = 0, con_vis0 = 0, con_boot = 0, con_fail = 0;
volatile uint32_t lvdbg_con_req = 0;   /* RECF1 (FX813): lvtest pri „REC se nerozbehl“ ++ ⇒ snimek konzole ML (mlv_lite printf) do CONSOLE.TXT, mimo REC */
static uint32_t con_req_done = 0;
/* FX78 (10.10.): FIOGRD se drzi v RAM a pise se VZDY CELY (CreateFile) — pripojovani na teto SD dava od FX74 same nuly (hlidac byl slepy
 * presne tam, kde ma merit: STAV radky po vypinaci). STAV navic: udalost abortu 0x2D330, ukazatele ch 0x13/0x14 (C0F26308/26408). */
/* FX95 (11.10., PASIVNI diagnostika — jen cteni RAM, chovani beze zmeny): Canon Beep OFF = 5/5 ciste, ON = 6/9 dioda; REPORT3_beep.md:
 * v ICU cesta vypnuti na PROP_BEEP nezavisi (pipak = MPU), jedina vazba = GUI prepousti props do WinSys jako udalosti (H1: MPU dorucuje
 * PROP_BEEP pri vypinani ⇒ CtrlSrv preklesluje = „inflate“ v FX83/FX86). P1 Beep cache GUI 0x26878 (1 = Enable), P2 kruh props GUI
 * 0x4A11C (12 B: prop, hodnota/ukazatel, velikost; 0x401 zaznamu, index 0x26D48), P3 fronty Winsys (msg_queue 0x29F0C+0x1C / Timer +0x24),
 * fbneg = WINSYS_BMP_DIRTY_BIT_NEG (0x32334+0x2C, 1 = Canon GUI front buffer vypnut), ASIF slot 0x2440C / SoundDev 0x2446C. */
/* msg_queue_count: dryos.h */
extern int beep_enabled;
extern char *get_config_preset_name(void);
static int kg_text(char *b, int n);   /* FX97 brana karty (definice u fx_pwr_hook) */
static int dg_state(int k);   /* FX279: DMA straz (definice u dg_hook) */
static int x5h_cfg(char *b, int n);   /* X5HC: KONFIG segment (definice lvfix_m0.inc) */
static int uk_cfg(char *b, int n);    /* UK0: KONFIG segment volby z karty + paky (definice za cbars_mode) */
static const char *const kg_nm[KG_N] = { "create", "open", "write", "read", "remove", "mkdir", "find1", "findn", "size", "seek" };
extern int mlvl_huff __attribute__((weak));   /* HUF1: mlv_lite Smaller files option (raw.smaller_files) */
extern volatile uint32_t kib_bt[8] __attribute__((weak));   /* BT1: jadro boot-hack.c — casy ms kroku startu */
extern volatile uint32_t kib_mod_place[4] __attribute__((weak));   /* PIN1: jadro mem.c mem_alloc_top_aligned (module.pin) */
extern volatile uint32_t boot_screen_rd_n __attribute__((weak)), boot_screen_rd_pre __attribute__((weak)), boot_screen_rd_t __attribute__((weak)), boot_screen_rd_pal __attribute__((weak));   /* BS1: jadro boot_screen.c */
static const char *const be_name[] = { "bmp_off", "bmp_on", "clrscr", "redraw", "fb_ENABLE", "fb_disable", "REINIT", "nase_prekresleni", "nase_bmp_on", "lv=1", "lv=0", "paused", "resume" };
/* UK0 (AUDIT 11.11.: od fx559 byl jediny radek KONFIG v bufferu 8 kB useknuty na 7906 znaku a radek KIB vypadl): KONFIG se sklada do bufferu
 * alokovaneho jen pri zapisu (kit) a zapisuje se po radcich <= KF_LINE znaku, rez na hranici segmentu " | ". 1. radek zacina „FX95 KONFIG“
 * (stable_check: druhy takovy radek = novy start), dalsi „KONFIG+k“. Kdyz buffer nestaci, posledni radek konci „KONFIG USEKNUTO“. */
#define KF_LINE 1000
#define KF_CAP  16384
/* ═══ PLAY2 / E2 — JEDEN SNIMEK SHREKU (SSLT) Z PAMETI PRES ADUNPACK ═════════════════════════════════════
 * Agent 5 (EEKO EekoRawToSsrawPathCore FUN_01e1377c + DarkOperationPath ff3d0ef4, 28.09.): Shrek A zdroj C0F38018 (0 prepro / 1 pamet),
 * port-2 = ADUNPACK (C0F08070) krmeny RD EDMAC na connection 0. Test: po stisku menu 1× v SSLT kicku (hook 0xFF344EE4 = mov r1,#31,
 * vetev Shrek A, PRED ConnectWrite(0x13)) prepnout Shrek na pamet a pustit ZIVY RAW buffer (MEM(0x25F50), 14 bit, 3640 B × 2399 r.)
 * pres RD ch 0x08 (volny, E0). Rollback na dalsim STOP listu. Canon pri dalsim kicku sam vrati 38018=0 / 3801C.
 * PREDIKCE: ch 0x08 dojede do ~10–25 ms; 1 snimek LCD z pameti (mozna strih/jina cerna/mix), dalsi zase zivy; zadne ERR70. */
static volatile uint32_t e4_ab13 = 0, e4_ab14 = 0;   /* PLAY4d */
static volatile uint32_t e7_vn = 0, e7_dn = 0;
static uint32_t e7_vmeta[16][5];   /* t_ms, w, pitch, h, e3_done */
static uint32_t e7_dmeta[4][3];    /* base, t_ms, e3_done */
#define TSR_FL 100u
static volatile uint32_t tsr_n = 0, tsr_d = 0, tsr_li = 0, tsr_lost = 0;
static inline uint8_t tsr_c8(uint32_t v) { return (uint8_t)(v > 255u ? 255u : v); }

static volatile uint32_t rg_used = 0;   /* UK8: z rozdelene deklarace lvfix */
/* PL71 (04.10.): MERENI startu klipu — prvnich 24 STOPu kazdeho klipu (fl, rows, wait, okno STOP→START PRED snimkem) a LVR
 * zapsany JEDNIM FIO_WriteFile z nekesovaneho bufferu (PL70: logy vadnych klipu useknute hned za hlavickou). */
#define PM_N 24
static uint32_t pm_f[PM_N], pm_w[PM_N];
static char *rl_buf = 0;
static uint32_t rl_len = 0;
#define RL_BUF_SZ 65536u
static void rl_app(const void *p, int n) { if (!rl_buf || n <= 0) return; if (rl_len + (uint32_t)n > RL_BUF_SZ) n = (int)(RL_BUF_SZ - rl_len); memcpy(rl_buf + rl_len, p, n); rl_len += (uint32_t)n; }
static uint32_t og2_state(void);   /* OG3: sezeni << 16 | selhanych startu << 8 | stav automatu (lvfix_og.inc) — LVR */
extern volatile int __attribute__((weak)) lvfix_hdog_on;          /* HDOG (02.12.): lvfix paka nahledu z RAM (5.8K / 5.7K 1.53) na HDMI 1080 */
extern volatile uint32_t __attribute__((weak)) lvfix_hdog_n[4];    /* HDOG: povoleno / odmitnuto / sezeni OG2 s ext. vystupem / snimku bezici */
extern volatile int __attribute__((weak)) lvfix_x5hf_on;          /* X5HF: lvfix platno 1x1 Full na HDMI do 1920 px (0 = jen overene radky, TEST bit 0 vsechny, bit 1 X0, bit 2 zadne) */
extern volatile uint32_t __attribute__((weak)) lvfix_x5hf_n[10];   /* X5HF: indexy X5F_* v lvfix_api.h (0 ozbrojeno, 1 odmitnuto, 2 kopii X5HF, 6 akt, 7 brana, 8 prevzeti) */
extern volatile uint32_t __attribute__((weak)) lvfix_x5cp_tfail;   /* RV1 (D1): lvfix — uloha kopie O4 nevznikla */
extern int __attribute__((weak)) sd_require_cfg(void);
extern volatile uint32_t __attribute__((weak)) mlvl_cpk[7];      /* FS5: mlv_lite ocas komprese nad Evf (citace) */
extern int __attribute__((weak)) lvfix_ttl_keep(void);            /* FS5: lvfix */
static void hflat_log(void);
extern volatile int crop_x5w_skip __attribute__((weak)), crop_x5w_wr __attribute__((weak)), crop_x5w_recn __attribute__((weak));   /* FX467 */   /* crop_rec F1 (jen do KONFIG) */
static volatile int rl_fps1k = 0, rl_hfr = 0, rl_cpi = -1, rl_ab = 0, rl_h34 = 0;   /* HFR1: klip — fps z casovacu, cil HFR crop_rec a crop_preset_index pri startu REC (jen LVR); FPS1: + casovace radku */
static volatile uint32_t hk_us_all[HK_N], hk_us_slow[HK_N], hk_win_all = 0, hk_win_slow = 0;
static wl_t wl_buf[1];   /* LVP1 (blob): jen nejpomalejsi okno (stredni / nejrychlejsi pryc, -1560 B) */
static uint32_t ml_t[16], ml_d[16], ml_c[16], ml_b[16], ms_t[16], ms_c[16], ml_can = 0, ml_n = 0;   /* MOD65: prumerna osa listu */
static uint32_t sio0[12], sio1[12], sio_ok = 0;
/* MOD50 — PO SNIMCICH pri REC: vystupni velikost kodéru JPCORE (TTL ctx 0x315dc+0x34 = 0x31610, pise ji jen
 * JpCoreCompleteCBR ff3dcbc8) + vysledek cekani. H1 stale give ⇒ stejna hodnota 2x po sobe; H2 preteceni ⇒ odlehla velikost. */
#define FR_N 420
static uint32_t fr_t[FR_N], fr_f[FR_N], fr_sz[FR_N];
static uint32_t fr_us[FR_N], fr_st[FR_N], fr_hk[FR_N], fr_cn[FR_N];   /* MOD61: nase hooky v okne, Canon cast (START - konec naseho cekani) */   /* MOD60: cas STOP listu (us) a nasledujiciho START listu */
/* TTL5 (17.11. — 5.8K 6 fps REC: komprese se nahodne zasekne [M FX660 jp_size stoji 7 STOPu]):
 * v klipu OG3 (5.8K / 5.7K 1.53) u KAZDEHO STOP listu snimek stavu komprese do kruhu poslednich TT_N STOPu — jen cteni RAM mlv_lite/lossless (zadne MMIO,
 * zadne cekani). Casy: tc0 = mlvl_ttl[1] (pred lossless), seg0 = po TTL_Prepare (zamek), seg1 = pred TTL_Start, cbr = HW konec (CBR), seg3 = probuzeni,
 * end = mlvl_ttl[2]. Rozlisi H1 HW visi pres STOP (bezi bez CBR ~1 s ⇒ -2), H2 zamek v TTL_Prepare, H3 compress_task nema praci, H4 pomala HW (> 166 ms).
 * lossless_seg_on zapina kit jen na dobu klipu OG3 (RB1: 4 cteni hodin za kompresi), na konci klipu vraci. */
#define TT_N 96u
static uint32_t tt_w[TT_N][9], tt_n = 0, tt_on = 0, tt_seg0 = 0;
static void tt_note(uint32_t stop)   /* lvr_stop (STOP list): jen RAM */
{
    uint32_t *w = tt_w[tt_n % TT_N]; tt_n++;
    const int hv = &mlvl_ttl[0] != 0, hs = &lossless_seg[0] != 0;
    w[0] = stop;
    w[1] = hv ? ((mlvl_ttl[0] ? 0x80000000u : 0u) | (mlvl_ttl[3] & 0xFFFFFFu)) : 0u;
    w[2] = hv ? mlvl_ttl[1] : 0u;
    w[3] = hv ? mlvl_ttl[2] : 0u;
    w[4] = (&lossless_cbr_t != 0) ? lossless_cbr_t : 0u;
    w[5] = hs ? lossless_seg[0] : 0u;
    w[6] = hs ? lossless_seg[1] : 0u;
    w[7] = hs ? lossless_seg[3] : 0u;
    w[8] = ((&mlvl_tc[0] != 0) ? ((mlvl_tc[14] > 255u ? 255u : mlvl_tc[14]) << 24) : 0u) | (hs ? (((lossless_seg[5] & 1u) << 23) | (lossless_seg[6] & 0x7FFFFFu)) : 0u);
}
/* R40F (FX707, 20.11.2026): PASIVNI sonda faze ½ (3x3 40p) — jen cteni RAM ve stavajicich tapech STOP / START
 * (zadny novy hak, zadny zapis do HW, zadne MMIO): cas VD Canonu MEM(0x46008) = C0242014 & 0xFFFFF pri kazdem VD (ExactData 0x458F8 + 0x710, FF169470 [R 01.11.],
 * tataz domena jako get_us_clock), historie preskoku obsluhy Evf MEM(ctx + 0x2C), ctx = MEM(0x33724) (bit 0 = tato obsluha preskocila AW7 [R]), slurp ML
 * (lvfix slr_n / slr_t / slr_b). Za REC po snimcich (index = STOP list fr), mimo REC kruh R4_N snimku, pri startu REC zkopirovan ⇒ LVR „R40F PRED REC“. */
#define R4_N 64u
#define R4_W 6u   /* t STOP, t START, historie, VD pri START, slr_t, slurpu od predch. START | slr_b << 7 */
static uint32_t fr_vds[FR_N], fr_vdt[FR_N], fr_h[FR_N], fr_slt[FR_N]; static uint8_t fr_sl8[FR_N];
static uint32_t r4_ring[R4_N][R4_W], r4_snap[R4_N][R4_W], r4_n = 0, r4_sn = 0, r4_sln = 0;
#define R4_VD() (MEM(0x00046008u) & 0xFFFFFu)
/* HE1 (FX711, 20.11.2026): PASIVNI sonda HeadError (jen kit = lvdbg). ISR HEADERROR FF4FA3C4 (IRQ 0x6C) po acku
 * typu (prymy str do C0F070E0/E8/F0/72CC/72D0) vola MEM(0x33708)(MEM(0x33724)) = NotifyHeadErrorCBR FF16AB64 (ctx+0x3C := 1 ⇒ pristi obsluha Evf bez AW7)
 * [R overeno 20.11.: r5 = 0x336F8 (literal FF4F9FD8), FF4FA648 ldr r1,[r5,#0x10]; ldrne r0,[r5,#0x2C]; blxne r1; registrace FF4FA660 pise 0x336F8+0x10 a +0x2C].
 * Zamek faze ½ za REC = HE po kazde A-obsluze (A→S 452/452 [M]); typ a cas HE nikdy nemeren ⇒ obal: v tapu START (LV, ne za REC) jen ve 3x3 39 fps (x1, radek id 1)
 * a pred vypinacem — MEM(0x33708) nenulovy a ne obal ⇒ orig := ukazatel, ukazatel := obal (Canon pri LiveViewPathMode prepise ⇒ znovu); mimo 40p vrati orig.
 * Obal (kontext ISR): jen cteni RAM / MMIO do kruhu (C0F070DC zbytek po acku — blok C0F07 neni zamceny; ch4 C0F04400/08 cte lvfix bezne; Shrek 0x2D328/2C,
 * VD 0x46008, ctx+0x2C = RAM), pak orig(ctx). Po vypinaci nic nezapisuje ani neinstaluje, obal jen predava (pravidlo 1). Zapis ukazatele = slovo RAM, ISR cte
 * stary nebo novy (oba platne). */
#define HE_N 64u
#define HE_W 8u
static volatile uint32_t he_orig = 0, he_n = 0, he_inst = 0, he_rest = 0, he_pwr = 0, he_lvc = 0, he_lvl = 0, he_lv0 = 0, he_lvseg = 0, he_recn = 0;
static uint32_t he_ring[HE_N][HE_W];   /* t us, C0F070DC, C0F04408, priznaky (1 ch4 bezi, 2 REC, 4 Shrek1, 8 Shrek2, 16 fr_on), VD, ctx+0x2C, snimek (fr_n / r4_n), posl. x1 STOP */
static uint8_t fr_hen[FR_N]; static uint32_t fr_het[FR_N];   /* HE1: HE v intervalu po STOPu i (pocet, cas posledniho) */
static uint32_t r4_hist(void) { const uint32_t c = MEM(0x00033724u); return c ? MEM(c + 0x2Cu) : 0xFFFFFFFFu; }
static void he_wrap(void *ctx)   /* HE1: kontext ISR HEADERROR — jen cteni + kruh, pak puvodni CBR Canonu */
{
    const uint32_t o = he_orig;
    if (!fx_pwr_ev) {
        const uint32_t k = he_n++, t = (uint32_t)get_us_clock(), c = (uint32_t)ctx;
        uint32_t *e = he_ring[k % HE_N];
        e[0] = t; e[1] = MEM(0xC0F070DCu); e[2] = MEM(0xC0F04408u);
        e[3] = (MEM(0xC0F04400u) & 1u) | (RECORDING ? 2u : 0u) | (MEM(0x0002D328u) ? 4u : 0u) | (MEM(0x0002D32Cu) ? 8u : 0u) | (fr_on ? 16u : 0u);
        e[4] = R4_VD(); e[5] = c ? MEM(c + 0x2Cu) : 0xFFFFFFFFu; e[6] = fr_on ? fr_n : r4_n; e[7] = hd_tstop;
        if (fr_on) { he_recn++; if (fr_n > 0 && fr_n <= FR_N) { const uint32_t i = fr_n - 1u; if (fr_hen[i] < 255u) fr_hen[i]++; fr_het[i] = t; } }
        else he_lvc++;
    } else he_pwr++;
    if (o) ((void (*)(void *))o)(ctx);
}
static void he_arm(void)   /* HE1: tap START mimo REC — obal jen ve 3x3 39 fps (x1, radek id 1), jinak vratit puvodni */
{
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    const uint32_t cur = MEM(0x00033708u), w = (uint32_t)&he_wrap;
    const int want = lv_dispsize == 1 && &crop_mood_hfr && crop_mood_hfr(10) == 1;   /* FX719: id radku 1 (39 fps), ne B */
    if (want) { if (cur && cur != w) { he_orig = cur; MEM(0x00033708u) = w; he_inst++; } }
    else if (cur == w && he_orig) { MEM(0x00033708u) = he_orig; he_rest++; }
}
static void lvr_stop(uint32_t fl, uint32_t r, uint32_t w)   /* UK8 C2: tap stop (kit) — PL71 + MOD50 po snimcich */
{
    if (tt_on) tt_note(hd_tstop);   /* TTL5 (pred branou fr_on/FR_N: kruh i v dlouhem klipu) */
    if (RECORDING && pm_n < PM_N) { uint32_t k = pm_n++; pm_f[k] = (fl & 0xFFu) | ((r & 0xFFFu) << 8) | ((w > 0xFFFu ? 0xFFFu : w) << 20); pm_w[k] = hd_lastwin; }   /* PL71 */
    if (!fr_on || fr_n >= FR_N) return;
    uint32_t i = fr_n++;
    fr_t[i] = (uint32_t)get_ms_clock();
    fr_us[i] = hd_tstop; fr_st[i] = 0; fr_hk[i] = 0; fr_cn[i] = 0;
    fr_f[i] = fl | ((r & 0xFFFu) << 4) | ((w > 0xFFFFu ? 0xFFFFu : w) << 16);
    fr_sz[i] = MEM(0x00031610u);
    fr_hen[i] = 0; fr_het[i] = 0;   /* HE1 */
    fr_vds[i] = R4_VD(); fr_vdt[i] = 0; fr_h[i] = 0xFFFFFFFFu; fr_slt[i] = 0; fr_sl8[i] = 0;   /* R40F: VD tohoto snimku (STOP je ~0,5–1,4 ms po HEAD3, dalsi VD az +3,36 ms) */
}
static volatile uint32_t sw_tend = 0;
/* LFP1 (lvfix): citace zkratky rov mimo REC do LVR (sonda okna LVP1 odlozena 15.12.) */
extern volatile uint32_t lvfix_lfp __attribute__((weak));
extern volatile uint32_t lvfix_lfp_c[4] __attribute__((weak));
extern volatile uint32_t lvfix_lfp_m[2] __attribute__((weak));
extern volatile uint32_t lvfix_lfe __attribute__((weak));   /* LFE1 (lvfix): predfiltr engio; paka jen ve FX1039, od FX1040 konstanta */
extern volatile uint32_t lvfix_lfe_c[2] __attribute__((weak));
static void lvr_win(void)   /* UK8 C2: tap win (kit) — MOD61 mereni okna STOP→START */
{
    if (!fr_on) { win_on = 0; return; }   /* MOD65: znovu, ale casuje JEN rov (listy ~13/okno). MOD63: mereni casu vypnuto (rusi). MOD62: MOD61 otevrel okno i mimo REC a nikdy nezavrel ⇒ mereni ve vsech hoocich trvale ⇒ freeze */
    sw_tend = (uint32_t)get_us_clock();
    hk_acc = 0; hk_cnt = 0; for (int i = 0; i < HK_N; i++) hk_cur[i] = 0;
    wl_cur.n = 0; win_t0 = sw_tend; sw_lastw = 0; win_on = 1;
}
static void win_close(uint32_t t, uint32_t fi)   /* na START listu */
{
    if (!win_on) return;
    win_on = 0;
    uint32_t canon = t - sw_tend, hk = hk_acc;
    if (fi < 420u) { fr_hk[fi] = hk; fr_cn[fi] = canon; }
    for (int i = 0; i < HK_N; i++) hk_us_all[i] += hk_cur[i];
    hk_win_all++;
    if (canon >= 2700u) { for (int i = 0; i < HK_N; i++) hk_us_slow[i] += hk_cur[i]; hk_win_slow++; }
    wl_cur.canon = canon; wl_cur.hk = hk;
    /* MOD65: slot 0 = nejpomalejsi okno, slot 2 = nejrychlejsi, slot 1 = prvni „stredni“ (2400–2600) */
    if (!wl_buf[0].n || canon > wl_buf[0].canon) wl_buf[0] = wl_cur;
    for (uint32_t j = 0; j < wl_cur.n && j < 16u; j++) { ml_t[j] += wl_cur.t[j]; ml_d[j] += wl_cur.d[j]; ml_c[j]++; ml_b[j] = wl_cur.b[j];
        if (canon >= 2700u) { ms_t[j] += wl_cur.t[j]; ms_c[j]++; } }
    ml_can += canon; ml_n++;
}
static void lvr_start(uint32_t t)   /* UK8 C2: tap start (kit) — MOD60 cas START listu, MOD61 konec okna */
{
    {   const uint32_t sn = slr_n, d = sn - r4_sln; r4_sln = sn;   /* R40F: slurpu ML od predchoziho START (jen cteni RAM) */
        const uint32_t s8 = (d > 15u ? 15u : d) | (slr_b ? 0x80u : 0u), h = r4_hist(), vd = R4_VD();
        if (fr_on) { if (fr_n > 0 && fr_n <= FR_N && !fr_st[fr_n - 1]) { const uint32_t i = fr_n - 1; fr_vdt[i] = vd; fr_h[i] = h; fr_slt[i] = slr_t; fr_sl8[i] = (uint8_t)s8; } }
        else { const uint32_t hc = he_lvc, hd = hc - he_lvl; he_lvl = hc;   /* HE1: HE od minuleho START (LV) */
               uint32_t *e = r4_ring[r4_n % R4_N]; e[0] = hd_tstop; e[1] = t; e[2] = h; e[3] = vd; e[4] = slr_t; e[5] = s8 | ((hd > 255u ? 255u : hd) << 8); r4_n++; }
    }
    if (!RECORDING) he_arm();   /* HE1 (FX711): obal CBR HeadError jen ve 3x3 40p LV */
    if (fr_on && fr_n > 0 && fr_n <= FR_N && !fr_st[fr_n - 1]) fr_st[fr_n - 1] = t;   /* MOD60 */
    if (fr_on && fr_n > 0) win_close(t, fr_n - 1);   /* MOD61 */
}
#define tb ks_tm_text_tb   /* [1300] ve sdilenem scratch (KS1) */
static const char *tm_text(int *len)   /* FX446: text mereni do LVR (po kazdem klipu; kumulativne od zapnuti) */
{
    /* tb[1300]: KS1 */
    int m = snprintf(tb, sizeof(tb), "FX446 TTLM 1x3: snimku %d | dalsi STOP behem TTL: ne %d (chyb %d), ano %d (chyb %d) | STOP listu s bezicim TTL %d\n"
                     "FX446 hist start TTL-STOP po 2 ms: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n"
                     "FX446 hist delka TTL po 2 ms: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
                     (int)tm_all, (int)(tm_tab[0][0] + tm_tab[0][1]), (int)tm_tab[0][1], (int)(tm_tab[1][0] + tm_tab[1][1]), (int)tm_tab[1][1], (int)tm_run,
                     (int)tm_hs[0], (int)tm_hs[1], (int)tm_hs[2], (int)tm_hs[3], (int)tm_hs[4], (int)tm_hs[5], (int)tm_hs[6], (int)tm_hs[7], (int)tm_hs[8], (int)tm_hs[9], (int)tm_hs[10], (int)tm_hs[11], (int)tm_hs[12], (int)tm_hs[13], (int)tm_hs[14], (int)tm_hs[15], (int)tm_hs[16], (int)tm_hs[17], (int)tm_hs[18], (int)tm_hs[19], (int)tm_hs[20], (int)tm_hs[21], (int)tm_hs[22], (int)tm_hs[23],
                     (int)tm_hd[0], (int)tm_hd[1], (int)tm_hd[2], (int)tm_hd[3], (int)tm_hd[4], (int)tm_hd[5], (int)tm_hd[6], (int)tm_hd[7], (int)tm_hd[8], (int)tm_hd[9], (int)tm_hd[10], (int)tm_hd[11], (int)tm_hd[12], (int)tm_hd[13], (int)tm_hd[14], (int)tm_hd[15], (int)tm_hd[16], (int)tm_hd[17], (int)tm_hd[18], (int)tm_hd[19], (int)tm_hd[20], (int)tm_hd[21], (int)tm_hd[22], (int)tm_hd[23]);   /* 54 konverzi = 54 argumentu */
    if (m > (int)sizeof(tb) - 1) m = (int)sizeof(tb) - 1;
    for (uint32_t i = 0; i < tm_evn && i < 8u && m < (int)sizeof(tb) - 150; i++)
        m += snprintf(tb + m, sizeof(tb) - m, "FX446 chyba #%d: start %d us po STOP, delka %d us, dalsi STOP behem TTL %d (pocet %d), sz %d, snimek %d\n", (int)i, (int)tm_ev[i][0], (int)tm_ev[i][1], (int)tm_ev[i][2], (int)tm_ev[i][4], (int)tm_ev[i][3], (int)tm_ev[i][5]);   /* 7 konverzi = 7 argumentu */
    if (m > (int)sizeof(tb) - 1) m = (int)sizeof(tb) - 1;
    *len = m; return tb;
}
#undef tb
#define RG_CAP 3u
#define RL_NS   20
static uint32_t rl_hn = 0, rl_lastrow = 0xFFFFFFFFu;
static uint32_t rl_s[RL_NS][9];
static int rl_ns = 0;
static void rl_add(const volatile char *row)
{
    uint32_t e = CS_W;
    while (e > 0 && row[e - 1u] == ' ') e--;
    if (!rl_hist) return;   /* UK8 C1: pool jen s kitem */
    for (uint32_t k = 0; k < e; k++) rl_hist[(rl_hn++) % RL_HIST] = row[k];
    rl_hist[(rl_hn++) % RL_HIST] = '\n';
}
static void rl_capture(void)
{
    cs_find();
    if (!cs_buf || !cs_idx) return;
    const volatile char *cb = (const volatile char *)cs_buf;
    uint32_t row = (MEM(cs_idx) % (CS_W * CS_H)) / CS_W;
    if (rl_lastrow == 0xFFFFFFFFu) {
        for (uint32_t r = 1; r <= CS_H - 1u; r++) rl_add(cb + ((row + r) % CS_H) * CS_W);
        rl_lastrow = row; return;
    }
    while (rl_lastrow != row) { rl_add(cb + rl_lastrow * CS_W); rl_lastrow = (rl_lastrow + 1u) % CS_H; }
}
static void rl_sample(uint32_t t)
{
    if (rl_ns >= RL_NS) return;
    uint32_t *v = rl_s[rl_ns++];
    v[0] = t; v[1] = RECORDING; v[2] = sw_n; v[3] = sw_w; v[4] = sw_max; v[5] = sw_to; v[6] = sw_low; v[7] = hd_n; v[8] = hd_skip;
}
/* MOD63: rozdily citacu za REC log (co se substituuje KAZDY snimek, kolik volani ma ktery hook) */
#define CS_NV 27
static uint32_t cs0[CS_NV + 14], ps0[PSET_N];
static void cs_snap(uint32_t *o)
{
    uint32_t v[CS_NV] = { engio_calls, h3_seen, h3_sub, h4_eseen, h4_esub, h4_seen, h4_sub, prod_seen, p84_seen, p84_sub,
        e24_a_seen, e24_a_sub, e24_s_seen, e24_s_sub, edo_hits, edo_fsub, rov_hits, sed_hits,
        cs_sum(x4_sub, 4), cs_sum(pset_subn, PSET_N), cs_sum(dset_subn, DSET_N), geo_lists,
        ps_rov, ps_eng, eng_win, rov_win, sed_win };
    for (int i = 0; i < CS_NV; i++) o[i] = v[i];
    for (int i = 0; i < 14; i++) o[CS_NV + i] = hk_calls[i];
}
static const char *cs_nm[CS_NV + 14] = { "engio_calls","h3_seen","h3_sub","h4_eseen","h4_esub","h4_seen(rov)","h4_sub(rov)","prod_seen","p84_seen","p84_sub",
    "e24_a_seen","e24_a_sub","e24_s_seen","e24_s_sub","edo_hits","edo_fsub","rov_hits","sed_hits","x4_sub","pset_sub","dset_sub","geo_lists","pset_pres_rov","pset_pres_engio","engio_v_okne","rov_v_okne","sed_v_okne",
    "call_sslt","call_engio","call_b4","call_edo","call_gen","call_rov","call_sed","call_ssd","call_vbuf","call_pya_gr","call_pya_aw","call_vbt","call_sel","call_vsp" };
static int rs1_text(char *b, int n);   /* RS1 (FX349, definice u r0_rec_cbr) */
static int p25_rec_text(char *b, int n);   /* P25 (definice za ob_tick) */
#define LVR_MAX 1000   /* LV1K (T2 All FX694 [M] LVR00..99 plne od ~33. min, klip s CHYBOU krok 277 bez LVR): LVR00..LVR99, pak LVR100..LVR999 (8.3 OK) */
/* LVN1 (26.11., All fx745 [M]): ❌ „LVR%02d“ pro i >= 100 DryOS NEvypise 3 cifry — desitky bere z tabulky znaku: 100 ⇒ „LVR“ (NUL, bez pripony), 110–169 ⇒ a0–f9,
 * 170 „!“, 180 mezera, 190 „R“, 200 „O“, od 210 znak, ktery FAT odmitne ⇒ „Zapis logu selhal“ u KAZDEHO dalsiho klipu. ⇒ i >= 100 jen „%d“ bez sirky (LVR100.TXT = 8.3).
 * rl_dead: po 1. chybe vytvoreni / zapisu LVR uz do restartu nic (pravidlo 3: po chybe zapisu stop). */
static void lvr_name(char *fn, int n, int i) { if (i < 100) snprintf(fn, n, "ML/LOGS/LVR%02d.TXT", i); else snprintf(fn, n, "ML/LOGS/LVR%d.TXT", i); }
static int rl_dead = 0;
static int rl_next = 0;   /* LV1K: od tohoto cisla hledat volne jmeno (za zapnuti jen roste) — ne ~1000 FIO_GetFileSize od 0 po kazdem klipu */
static int r4_d20(uint32_t a, uint32_t b) { int d = (int)((a - b) & 0xFFFFFu); return d >= 0x80000 ? d - 0x100000 : d; }   /* R40F: a − b v 20bit us */
static int r4_pc8(uint32_t h) { int c = 0; for (int k = 0; k < 8; k++) c += (int)((h >> k) & 1u); return c; }
static void r4_sort(int *v, int n) { for (int i = 1; i < n; i++) { const int x = v[i]; int j = i - 1; while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; } v[j + 1] = x; } }
static int r4_tmp[2][FR_N];
static int r4_m(uint32_t i, uint32_t nn) { return (i + 1u < nn && fr_st[i]) ? r4_d20(fr_vds[i + 1u], fr_st[i] & 0xFFFFFu) : -999999; }   /* rezerva: VD(i+1) − START(i) */
#define rb ks_r4_text_rb   /* [4096] ve sdilenem scratch (KS1) */
static void __attribute__((noinline)) r4_text(void)   /* R40F: z rl_write (rl_task) — souhrn klipu + po snimcich (preset 14) + kruh pred REC */
{
    /* rb[4096]: KS1 */ int n;
    const uint32_t nn = fr_n < FR_N ? fr_n : FR_N;
    uint32_t cn[2] = { 0, 0 }, sk[2] = { 0, 0 }, sl[4] = { 0, 0, 0, 0 }, slb = 0, late = 0, dl = 0, vds = 0, hbad = 0; int mn[2] = { 0, 0 }, dmin = 999999, dmax = -999999;
    for (uint32_t i = 0; i < nn; i++) {
        const int c = (fr_f[i] & 0xFu) ? 1 : 0; cn[c]++;
        if (fr_h[i] == 0xFFFFFFFFu) hbad++; else if (fr_h[i] & 1u) sk[c]++;
        if (i + 1u < nn && fr_vdt[i]) { if (fr_vdt[i] == fr_vds[i + 1u]) dl++; else if (fr_vdt[i] == fr_vds[i]) vds++; }
        const uint32_t s8 = fr_sl8[i]; sl[(s8 & 15u) > 3u ? 3u : (s8 & 15u)]++; if (s8 & 0x80u) slb++;
        if (i > 0 && (s8 & 15u)) { const int d = (int)(fr_slt[i] - fr_us[i - 1u]); if (d < dmin) dmin = d; if (d > dmax) dmax = d; if (d > 20000) late++; }
    }
    int per = -1, q = 0;   /* perioda VD (median, kontrola semantiky 0x46008: ~25 010 us) — pres r4_tmp[0], pak rezervy po tridach */
    for (uint32_t i = 0; i + 1u < nn; i++) r4_tmp[0][q++] = r4_d20(fr_vds[i + 1u], fr_vds[i]);
    r4_sort(r4_tmp[0], q); if (q) per = r4_tmp[0][q / 2];
    for (uint32_t i = 0; i < nn; i++) { const int c = (fr_f[i] & 0xFu) ? 1 : 0, m = r4_m(i, nn); if (m != -999999) r4_tmp[c][mn[c]++] = m; }
    r4_sort(r4_tmp[0], mn[0]); r4_sort(r4_tmp[1], mn[1]);
    const int ab = rl_ab;
    n = snprintf(rb, sizeof(rb), "R40F klip: E40 konst %d, radek A %d B %d | STOPu %d (fl0 %d, ch4 bezi %d) | preskok AW7 (ctx+0x2C b0) fl0 %d bezi %d, historie necitelna %d | START po dalsim VD %d, VD shoda %d | perioda VD med %d us\n",
                 &lvfix_e40[0] ? (int)lvfix_e40[0] : -1, ab >> 16, ab & 0xFFFF, (int)nn, (int)cn[0], (int)cn[1], (int)sk[0], (int)sk[1], (int)hbad, (int)dl, (int)vds, per);
    rl_app(rb, n);
    if (&lvfix_e40[0]) {   /* E40 (FX708): citace klipu (lvfix.c e40_*) */
        n = snprintf(rb, sizeof(rb), "R40F E40 klip %d (konst %d): ISR %d zbrojeno %d pozde %d bez vsync %d ch4 bezi %d nd0 %d | x1 STOP %d, s nasim zbrojenim %d (ch4 stal %d), bez neho s ch4 %d | slurp ML preskocen %d normalne %d | zbrojeni po STOP min %d max %d us | F-E odmitnuto %d\n",
                     (int)lvfix_e40[1], (int)lvfix_e40[0], (int)lvfix_e40[2], (int)lvfix_e40[3], (int)lvfix_e40[4], (int)lvfix_e40[5], (int)lvfix_e40[6], (int)lvfix_e40[7],
                     (int)lvfix_e40[8], (int)lvfix_e40[9], (int)lvfix_e40[10], (int)lvfix_e40[15], (int)lvfix_e40[11], (int)lvfix_e40[12], (int)lvfix_e40[13], (int)lvfix_e40[14], (int)lvfix_e40[16]);
        rl_app(rb, n);
    }
    if (&lvfix_lvf1[0]) {   /* LVF1 (FX710): paka + usek LV pred timto REC (od minuleho PREPARING) */
        n = snprintf(rb, sizeof(rb), "R40F LVF1: konst %d | usek LV pred REC: STOPu 40p %d, s act %d | engio videno %d odfiltrovano %d propusteno %d | edo odfiltrovano %d | zruseno zive %d\n",
                     (int)lvfix_lvf1[0], (int)lvfix_lvf1[9], (int)lvfix_lvf1[10], (int)lvfix_lvf1[11], (int)lvfix_lvf1[12], (int)lvfix_lvf1[13],
                     (int)lvfix_lvf1[14], (int)lvfix_lvf1[15]);
        rl_app(rb, n);
    }
    {   uint32_t hs = 0, hb = 0; for (uint32_t i = 0; i < nn; i++) if (fr_hen[i]) { hs++; if (fr_h[i] != 0xFFFFFFFFu && !(fr_h[i] & 1u)) hb++; }   /* HE1: snimky s HE, z nich po A-obsluze */
        n = snprintf(rb, sizeof(rb), "R40F HE1: kit 1 | obal instalaci %d navratu %d, orig %x, ukazatel ted %x | HE za tento REC %d (snimku s HE %d, z nich A %d), v LV od minuleho PREPARING %d, celkem %d, po vypinaci %d\n",
                     (int)he_inst, (int)he_rest, (unsigned)he_orig, (unsigned)MEM(0x00033708u), (int)he_recn, (int)hs, (int)hb, (int)he_lvseg, (int)he_n, (int)he_pwr);
        rl_app(rb, n);
        const uint32_t hn = he_n, h0 = hn > 16u ? hn - 16u : 0u; n = 0;
        for (uint32_t k = h0; k < hn; k++) {   /* posl. 16: dt od posl. x1 STOP, typ C0F070DC, priznaky, ch4 ukazatel, VD − STOP, ctx+0x2C, snimek */
            const uint32_t *e = he_ring[k % HE_N];
            n += snprintf(rb + n, sizeof(rb) - n, "R40F HE1 #%d: po STOP %d us | 70DC %x | prizn %x | ch4 %x | VD-STOP %d us | hist %x | snimek %d\n",
                          (int)k, (int)(e[0] - e[7]), (unsigned)e[1], (unsigned)e[3], (unsigned)e[2], r4_d20(e[4], e[7] & 0xFFFFFu), (unsigned)e[5], (int)e[6]);
            if (n > (int)sizeof(rb) - 200) { rl_app(rb, n); n = 0; }
        }
        if (n) rl_app(rb, n);
    }
    n = snprintf(rb, sizeof(rb), "R40F rezerva m = VD(k+1) - START(k) us: fl0 n %d min %d p5 %d med %d | ch4 bezi n %d min %d p5 %d med %d | slurpu na interval 0:%d 1:%d 2:%d 3+:%d, pri bezicim ch4 %d | slurp po predch. STOP min %d max %d us, pozde (>20 ms) %d\n",
                 mn[0], mn[0] ? r4_tmp[0][0] : 0, mn[0] ? r4_tmp[0][mn[0] / 20] : 0, mn[0] ? r4_tmp[0][mn[0] / 2] : 0,
                 mn[1], mn[1] ? r4_tmp[1][0] : 0, mn[1] ? r4_tmp[1][mn[1] / 20] : 0, mn[1] ? r4_tmp[1][mn[1] / 2] : 0,
                 (int)sl[0], (int)sl[1], (int)sl[2], (int)sl[3], (int)slb, dmin == 999999 ? 0 : dmin, dmax == -999999 ? 0 : dmax, (int)late);
    rl_app(rb, n);
    if (rl_cpi != 14) return;   /* tabulky jen 3x3 presetu 14 (40p / 25p) — LVR buffer 64 kB */
    n = snprintf(rb, sizeof(rb), "\n=== R40F PO SNIMCICH n=%d: i fl rows preskok hist8 m_us dl sl_n sl_b slurp_po_predch_stop_us start_minus_stop_us he_n he_minus_start_us ===\n", (int)nn);
    rl_app(rb, n);
    n = 0;
    for (uint32_t i = 0; i < nn; i++) {
        const uint32_t s8 = fr_sl8[i], h = fr_h[i];
        n += snprintf(rb + n, sizeof(rb) - n, "%d %d %d %d %d %d %d %d %d %d %d %d %d\n", (int)i, (int)(fr_f[i] & 0xFu), (int)((fr_f[i] >> 4) & 0xFFFu),
                      h == 0xFFFFFFFFu ? -1 : (int)(h & 1u), h == 0xFFFFFFFFu ? -1 : r4_pc8(h), r4_m(i, nn),
                      (i + 1u < nn && fr_vdt[i]) ? (fr_vdt[i] == fr_vds[i + 1u] ? 1 : 0) : -1, (int)(s8 & 15u), (int)(s8 >> 7),
                      (i > 0 && (s8 & 15u)) ? (int)(fr_slt[i] - fr_us[i - 1u]) : -1, fr_st[i] ? (int)(fr_st[i] - fr_us[i]) : -1,
                      (int)fr_hen[i], (fr_hen[i] && fr_st[i]) ? (int)(fr_het[i] - fr_st[i]) : -999999);
        if (n > (int)sizeof(rb) - 80) { rl_app(rb, n); n = 0; }
    }
    if (n) rl_app(rb, n);
    const uint32_t rn = r4_sn < R4_N ? r4_sn : R4_N, k0 = r4_sn - rn;
    n = snprintf(rb, sizeof(rb), "\n=== R40F PRED REC (LV, posl. %d z %d snimku): k t_stop_ms start_minus_stop_us preskok hist8 m_us sl_n sl_b slurp_po_predch_stop_us he_n ===\n", (int)rn, (int)r4_sn);
    rl_app(rb, n);
    n = 0;
    for (uint32_t k = k0; k < r4_sn; k++) {
        const uint32_t *e = r4_snap[k % R4_N], *x = (k + 1u < r4_sn) ? r4_snap[(k + 1u) % R4_N] : 0, *pv = (k > k0) ? r4_snap[(k - 1u) % R4_N] : 0;
        const uint32_t *e0 = r4_snap[k0 % R4_N];
        n += snprintf(rb + n, sizeof(rb) - n, "%d %d %d %d %d %d %d %d %d %d\n", (int)(k - k0), (int)((e[0] - e0[0]) / 1000u), (int)(e[1] - e[0]),
                      e[2] == 0xFFFFFFFFu ? -1 : (int)(e[2] & 1u), e[2] == 0xFFFFFFFFu ? -1 : r4_pc8(e[2]), x ? r4_d20(x[3], e[1] & 0xFFFFFu) : -999999,
                      (int)(e[5] & 15u), (int)((e[5] >> 7) & 1u), (pv && (e[5] & 15u)) ? (int)(e[4] - pv[0]) : -1, (int)((e[5] >> 8) & 0xFFu));
        if (n > (int)sizeof(rb) - 80) { rl_app(rb, n); n = 0; }
    }
    if (n) rl_app(rb, n);
}
#undef rb
#define fb ks_rl_write_fb   /* [4096] ve sdilenem scratch (KS1) */
#define tb2 ks_rl_write_tb2   /* [4096] ve sdilenem scratch (KS1) */
#define tb2b ks_rl_write_tb2b   /* [4096] ve sdilenem scratch (KS1) */
static void rl_write(uint32_t t0)
{
    if (fx_pwr_ev || rl_dead) return;   /* LV1K: pravidlo 1 — po vypinaci ani hledani jmena na karte; LVN1: po chybe zapisu LVR uz nic */
    int lvr_tall, lvr_tml; tasks_count(&lvr_tall, &lvr_tml);   /* CL6 */
    char fn[32]; uint32_t sz; int i;
    for (i = rl_next; i < LVR_MAX; i++) { lvr_name(fn, sizeof(fn), i); if (FIO_GetFileSize(fn, &sz) != 0) break; }   /* LVN1 */
    if (i >= LVR_MAX) { NotifyBox(4000, "LVR00..999 plne - smaz ML/LOGS/LVR*"); return; }
    if (!rl_buf) { NotifyBox(4000, "LVR: bez bufferu"); return; }
    rl_len = 0;
    FILE *f = (FILE *)1;   /* PL71: vse do rl_buf, na kartu az na konci jednim zapisem */
    char b[768]; int n;   /* CL7: hlavicka > 320 (CL2/CL6 pole) — snprintf vraci plnou delku ⇒ rl_app cetl za bufferem */
    n = snprintf(b, sizeof(b), LVFIX_BUILD " %s | REC start t=%d ms | start-skip %d | early-abort %d | rov preskoceno %d listu %d rychle %d prenauc %d | ZAHOZENO %d (z toho fl0 %d, fl4/8 %d; skip_fn %x) | flicker OFF %d/%d tab=%x +4=%x puvodni=%x | abort ch4 %d (selhal %d) | fix=%d arb=%d | konzole @%x idx @%x (idx=%d) | CL2 fio blok %d (za REC %d) | CL6 uloh %d/%d (ML %d)\n",
                 fn, (int)t0, (int)rs_sk, (int)sw_early, (int)rc_skip, (int)rc_used, (int)rc_fast, (int)rc_relearn, (int)sk_n, (int)sk_n0, (int)sk_n4, (unsigned)sk_fn, (int)flk_n, (int)flk_rest, (unsigned)flk_cur, (unsigned)flk_cur4, (unsigned)flk_orig, (int)sw_ab, (int)sw_abf, (int)lvfix_on, 0 /* UK5: arb44 = konstanta 0 (format logu beze zmeny) */, (unsigned)cs_buf, (unsigned)cs_idx, cs_idx ? (int)MEM(cs_idx) : -1, (int)fio_blk, (int)fio_blk_rec, lvr_tall, (int)task_max, lvr_tml);
    rl_app(b, n);
    n = snprintf(b, sizeof(b), "FX76 PAMET pri REC: malloc %d, AllocateMemory %d\n", GetFreeMemForMalloc(), GetFreeMemForAllocateMemory());   /* 10.10.: SD „File create error / Write error“ po FX74/75 (+17 kB) — halda? */
    rl_app(b, n);
    n = lvg_konfig(b, (int)sizeof(b) - 2); b[n++] = '\n';   /* LVG1: citace od zapnuti pri tomto klipu */
    rl_app(b, n);
    if (&mlvl_mem[0] != 0)
    {
        n = snprintf(b, sizeof(b), "MEM1 mlv_lite pamet (od zapnuti): realokaci %d (bez pameti %d), bity stavu posledni %x | uvolneno po REC %d, RAW vyp %d | obnova v klidu %d | REC: realokace pri startu %d, odmitnuto %d | start REC shoot %d MB SRM %d MB\n",
                     (int)mlvl_mem[0], (int)mlvl_mem[1], (unsigned)mlvl_mem[2], (int)mlvl_mem[3], (int)mlvl_mem[4], (int)mlvl_mem[5], (int)mlvl_mem[6], (int)mlvl_mem[7], (int)mlvl_mem[8], (int)mlvl_mem[9]);
        rl_app(b, n);
    }
    if (&mlvl_srm[0] != 0)   /* SRM1 (17.11.): bloky SRM mlv_lite pri alokaci / OG1 / startu REC / uvolneni — kde se v 5.8K ztraci 2. blok */
    {
        const uint32_t cnt = mlvl_srm[0], k0 = cnt > 6u ? cnt - 6u : 0u;
        n = snprintf(b, sizeof(b), "SRM1 bloky SRM mlv_lite: udalosti %d (posl. 6; d 1 alok 2 OG1 3 REC 4 uvoln.) | SRM2 pokusu %d, bloku po %d | FB1X %d |", (int)cnt,
                     &mlvl_og1b[0] ? (int)mlvl_og1b[0] : -1, &mlvl_og1b[0] ? (int)mlvl_og1b[1] : -1, &mlvl_fb1x ? (int)mlvl_fb1x : -1);
        for (uint32_t k = k0; k < cnt && n < (int)sizeof(b) - 90; k++) {
            const uint32_t o = 1u + (k % 6u) * 6u;
            n += snprintf(b + n, sizeof(b) - n, " [t %d d%d n%d %x %x raw %x fs0 %x]", (int)(mlvl_srm[o] & 0x0FFFFFFFu), (int)(mlvl_srm[o] >> 28), (int)mlvl_srm[o + 1],
                          (unsigned)mlvl_srm[o + 2], (unsigned)mlvl_srm[o + 3], (unsigned)mlvl_srm[o + 4], (unsigned)mlvl_srm[o + 5]);
        }
        b[n++] = '\n';
        rl_app(b, n);
    }
    if (&mlvl_wg[0] != 0 && &mlvl_sdw[0] != 0)   /* SDW2 (17.11.): 5.8K — 1. REC v sezeni dlouhy, dalsi SD skoro nic [M FX659 191 / 12 / 21 / 13 sn.]; FX307 + SDW1
                                                  * (kumulativne od zapnuti) i po klipu mimo 1x1 ⇒ rozdil LVR po klipu n a n−1 = zapisy CF / SD v klipu n */
    {
        uint32_t a[2][7];
        for (int t = 0; t < 2; t++) { const volatile uint32_t *g = &mlvl_wg[16 * t];
            a[t][0] = g[0] + g[1] + g[2] + g[3]; a[t][1] = g[4] + g[5] + g[6] + g[7]; a[t][2] = g[8] + g[9] + g[10] + g[11];
            a[t][3] = g[12]; a[t][4] = g[13]; a[t][5] = g[14]; a[t][6] = g[15]; }
        n = snprintf(b, sizeof(b), "SDW2 zapisovace (kumul.): CF zapisu %d kB %d ms %d konec n/s/f %d/%d/%d zkr %d | SD zapisu %d kB %d ms %d konec n/s/f %d/%d/%d zkr %d",
                     (int)a[0][0], (int)a[0][1], (int)a[0][2], (int)a[0][3], (int)a[0][4], (int)a[0][5], (int)a[0][6],
                     (int)a[1][0], (int)a[1][1], (int)a[1][2], (int)a[1][3], (int)a[1][4], (int)a[1][5], (int)a[1][6]);
        n += snprintf(b + n, sizeof(b) - n, " | SDW1 startu %d nevytvoren %d soubor %d hlavicka %d REC stop %d RV1 %d\n",
                      (int)mlvl_sdw[0], (int)mlvl_sdw[1], (int)mlvl_sdw[3], (int)mlvl_sdw[4], (int)mlvl_sdw[5], (int)mlvl_sdw[6]);
        rl_app(b, n);
    }
    if (&mlvl_blk[0] != 0)
    {
        n = snprintf(b, sizeof(b), "BLK1 cerna klipu (14 b): zmerena %d, zapsana %d | pevna od zapnuti %d | FIRE %d\n",
                     (int)mlvl_blk[0], (int)mlvl_blk[1], (int)mlvl_blk[2], lvfix_on ? 1 : 0);
        rl_app(b, n);
    }
    if (&mlvl_bits[0] != 0)
    {
        static const int an[5] = { 14, 8, 9, 10, 12 };   /* crop_rec bitdepth ⇒ bity analog */
        n = snprintf(b, sizeof(b), "BIT1 hloubka klipu: kontejner %d b, efektivni %d b (digitalni zisk), analog crop_rec %d b (bitdepth %d), white %d, output_format %d\n",
                     (int)mlvl_bits[0], (int)mlvl_bits[1], mlvl_bits[2] < 5u ? an[mlvl_bits[2]] : -1, (int)mlvl_bits[2], (int)mlvl_bits[3], (int)mlvl_bits[4]);
        rl_app(b, n);
        hflat_log();   /* HFLAT1 */
        n = snprintf(b, sizeof(b), "PBLK1 Preview black N %d (podil R %d B %d kroku G, procent): zapisu za REC %d, navratu 0x7800 %d\n", 8, 100, 100, &crop_pblk_n ? (int)crop_pblk_n : -1, &crop_pblk_rst ? (int)crop_pblk_rst : -1);
        rl_app(b, n);
    }
    n = rs1_text(b, sizeof(b)); if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1; rl_app(b, n);   /* FX349 RS1 */
    n = snprintf(b, sizeof(b), "HFR1 klip: fps x1000 %d (casovace pri startu REC) | crop_rec HFR cil %d (0 = fps Canonu) | crop_preset %d | ds %d | zahozeno na startu %d | FPS1 radek A %d B %d HEAD3 0x%x HEAD4 0x%x\n",
                 rl_fps1k, rl_hfr, rl_cpi, (int)lv_dispsize, (int)rs_sk, rl_ab >> 16, rl_ab & 0xFFFF, rl_h34 >> 16, rl_h34 & 0xFFFF);
    rl_app(b, n);
    if (&mlvl_huf[0] != 0) {   /* HUF1: Smaller files - Huffman table of the clip (mlv_lite huf_rec_start); every clip, also with the option OFF (= comparison) */
        const volatile uint32_t *u = mlvl_huf;
        const int avg = u[9] ? (int)(u[10] / u[9]) : 0;
        n = snprintf(b, sizeof(b), "HUF1 klip: volba %d | startu s volbou %d | rezim %d (2 podle nahranych snimku) tabulka na startu %d (0 Canon 2 pevna) duvod %d | cesta %d hloubka %d | odhad %d promile Canonu, %d b/px x100 (slot %d) | start %d us | snimku %d prum %d KiB max %d B | konec %d (1 obnoveno 2 lisi 3 vypinac) | tab %x\n",
                     &mlvl_huff ? mlvl_huff : -1, (int)u[0], (int)u[14], (int)u[1], (int)u[2], (int)(u[3] >> 8), (int)(u[3] & 0xFFu), (int)u[4], (int)u[5], (int)u[6], (int)u[8],
                     (int)u[9], avg, (int)u[11], (int)u[12], (unsigned)u[13]);   /* 16 konverzi = 16 argumentu */
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        rl_app(b, n);
        if (u[14] == 2u) {   /* HUF2 (FX902): rezim 2 - tabulka podle nahranych snimku (mlv_lite huf_rec_adapt / huf_decide) */
            n = snprintf(b, sizeof(b), "HUF2 klip (rezim 2, tabulka podle nahranych snimku): rozhodnuti %d, zmen %d, nouzove na Canon %d | tabulka na konci %d (0 Canon 1 klip 2 pevna), pouzite maska %x | posledni odhad: pouzita %d, pevna %d, klipova %d promile Canonu (%d b/px x100, vzorku %d) | max %d us na snimek | skutecne %d b/px x100\n",
                         (int)u[17], (int)u[18], (int)u[19], (int)u[23], (unsigned)u[21], (int)u[4], (int)u[24], (int)u[25], (int)u[5], (int)u[22], (int)u[20],
                         (&mlvl_rx && &mlvl_ry && mlvl_rx > 0 && mlvl_ry > 0 && u[9]) ? (int)((uint64_t)u[10] * 1024u * 800u / u[9] / ((uint64_t)mlvl_rx * (uint64_t)mlvl_ry)) : -1);   /* 12 konverzi = 12 argumentu */
            if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
            rl_app(b, n);
        }
    }
    if (rl_cpi == 12 || rl_cpi == 13) {   /* OG3: klip Crop mood 5.8K / 5.7K 1.53 (nebo starych Presets 12/13) */
        n = snprintf(b, sizeof(b), "OG3 klip: rezim %d (cfg %d) | fps cil x1000 %d, B %d, hak reg %d | zaznam mlv_lite %dx%d | raw_info %dx%d roztec %d buf %x | OG2 sezeni %d, start selhal %d, stav %d (0 OFF 1 ON 2 STOP 3 FAULT)\n",
                     &crop_mood_og ? crop_mood_og(0) : -1, &crop_mood_og ? crop_mood_og(5) : -1, &crop_mood_og ? crop_mood_og(2) : -1, &crop_mood_og ? crop_mood_og(3) : -1,
                     &crop_mood_og ? crop_mood_og(4) : -1, &mlvl_rx ? (int)mlvl_rx : -1, &mlvl_ry ? (int)mlvl_ry : -1,
                     (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (unsigned)raw_info.buffer, (int)(og2_state() >> 16), (int)((og2_state() >> 8) & 0xFFu), (int)(og2_state() & 0xFFu));
        rl_app(b, n);
        {   /* OG5: nahled OG2 za REC (citace klipu lvfix og2_rc, PREPARING .. dalsi PREPARING; popis indexu u og2_rclip v lvfix_og.inc) */
            const volatile uint32_t *c = og2_rc;
            const uint32_t rdd = c[OG5_RDD], wn = c[OG5_WN];
            n = snprintf(b, sizeof(b), "OG5 klip: rezim %x (1 = nahled za REC, +pv<<4; 0x100 OG2 nebezel, 0x200+ duvod 2 ne 5.8K 4 ne ON 8 perioda) | perioda %d us, termin %d us, T_c max %d us | STOPu za REC %d, rezervaci %d",
                         (unsigned)c[OG5_ACT], (int)c[OG5_PER], (int)c[OG5_DL], (int)c[OG5_TCMAX], (int)c[OG5_STOPS], (int)c[OG5_RES]);   /* 6 konverzi = 6 argumentu */
            if (n > (int)sizeof(b) - 200) n = (int)sizeof(b) - 200;
            n += snprintf(b + n, sizeof(b) - n, " | RD start %d konec %d prum %d max %d us, z double-bufferu %d, roztrzenych %d | bez a1: TTL pri STOP %d, komprese cekala %d, latch %d, e11 %d",
                          (int)c[OG5_RDS], (int)rdd, rdd ? (int)(c[OG5_RDSUM] / rdd) : -1, (int)c[OG5_RDMAX], (int)c[OG5_SRC], (int)c[OG5_TEAR], (int)c[OG5_SKTTL], (int)c[OG5_SKWAIT], (int)c[OG5_LSKIP], (int)c[OG5_E11SK]);   /* 10 = 10 */
            if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
            b[n++] = '\n'; rl_app(b, n);   /* 2 radky (b[768]) */
            n = snprintf(b, sizeof(b), "OG5 komprese:");
            n += snprintf(b + n, sizeof(b) - n, " cekala %d prum %d max %d us (bez cekani %d), pustil konec RD %d / termin %d, RD zrusen v terminu %d",
                          (int)wn, wn ? (int)(c[OG5_WSUM] / wn) : -1, (int)c[OG5_WMAX], (int)c[OG5_NW], (int)c[OG5_GRD], (int)c[OG5_GDL], (int)c[OG5_ABORT]);   /* 7 = 7 */
            if (n > (int)sizeof(b) - 160) n = (int)sizeof(b) - 160;
            n += snprintf(b + n, sizeof(b) - n, " | STOP - konec TTL min %d us (n %d) | H_LATCH: rollback bez C0F37/08 %d, konec odlozen %d, emergency odlozen %d | HP termin chyba %d | konec sezeni %x | ch4 pri STOP za REC %d, v sezeni pred REC %d\n",
                          (int)(int32_t)c[OG5_TRMIN], (int)c[OG5_TRN], (int)c[OG5_RBSKIP], (int)c[OG5_FPEND], (int)c[OG5_KDEF], (int)c[OG5_HPBAD], (unsigned)c[OG5_WHY], (int)c[OG5_C4STOP], (int)c[OG5_C4SES]);   /* 9 = 9 */
            if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
            rl_app(b, n);
        }
        if (&mlvl_vs[0] != 0) {   /* SLOT1: vsync a sloty klipu OG3 */
            n = snprintf(b, sizeof(b), "SLOT1 klip: vsync za REC %d, odeslano kompresi %d, navrat buffer_full %d, nastaveni neplatne %d, bez slotu %d (frame_count %d) | SLOT2 slot 0 vracen po mereni v menu (od zapnuti) %d | SND2 klipu 5.8K bez zvuku %d",
                         (int)mlvl_vs[0], (int)mlvl_vs[1], (int)mlvl_vs[2], (int)mlvl_vs[3], (int)mlvl_vs[4], (int)mlvl_vs[5], (int)mlvl_vs[6], (int)mlvl_vs[7]);   /* 8 konverzi = 8 argumentu */
            if (n > (int)sizeof(b) - 160) n = (int)sizeof(b) - 160;
            if (&mlvl_bst[0] != 0) n += snprintf(b + n, sizeof(b) - n, " | BUF1 konec REC: ve fronte %d sn., v bufferu %d KiB, min volnych slotu %d\n",
                                                 (int)mlvl_bst[16], (int)mlvl_bst[17], mlvl_bst[18] == 0xFFFFFFFFu ? -1 : (int)mlvl_bst[18]);
            else b[n++] = '\n';
            rl_app(b, n);
            for (int k = 0; k < 2; k++) {
                const volatile uint32_t *s = mlvl_sl[k];
                n = snprintf(b, sizeof(b), "SLOT1 %s: total %d valid %d capture %d | i:stav(0 FREE 1 RES 2 CAP 4 FULL 5 WR)/KiB@adr>>16:", k ? "1. bez slotu" : "pred 1. snimkem", (int)s[16], (int)s[17], (int)s[18]);
                for (int i = 0; i < 16 && n < (int)sizeof(b) - 40; i++) {
                    if (s[i] == 0xFFFFFFFFu) break;
                    n += snprintf(b + n, sizeof(b) - n, " %d:%d/%d@%x", i, (int)(s[i] & 0xFu), (int)(((s[i] >> 4) & 0xFFFu) * 64u), (unsigned)(s[i] >> 16));
                }
                if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
                b[n++] = '\n';
                rl_app(b, n);
            }
        }
    }
    if (c169_own) {   /* C169: klip 3x3 16:9 se skutecnym orezem nahledu */
        n = c169_text(b, (int)sizeof(b) - 2); if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
        b[n++] = '\n'; rl_app(b, n); }
    n = snprintf(b, sizeof(b), "BPP1 RAW hloubka: roztec ch4 klipu %d (posledni %d, SetEDmac(4) %d) => %d b | ld_ok %d\n", (int)sw_p4clip, (int)sw_pitch4, (int)sw_p4n,
                 (int)(sw_p4clip * 8u / 2080u), (int)lvfix_ld_ok);
    rl_app(b, n);
    n = p25_rec_text(b, sizeof(b)); if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1; rl_app(b, n);   /* P25 */
    {   /* FX250: paka HP tohoto klipu + okno klipu (START − STOP vc. cekani) + okno MIMO REC 16 s pred REC */
        static uint16_t hh[256]; for (int k = 0; k < 256; k++) hh[k] = 0;
        uint32_t nw = 0, wmax = 0, nbad = 0;
        for (uint32_t i = 1; i < fr_n && i < FR_N; i++) { if (!fr_st[i] || !fr_us[i]) continue; const uint32_t d = fr_st[i] - fr_us[i]; if (d >= 100000u) continue;
            nw++; if (d > wmax) wmax = d; uint32_t k = d < 1500u ? 0u : (d - 1500u) / 10u; if (k > 255u) k = 255u; hh[k]++;
            if ((fr_f[i] & 2u) || (((fr_f[i] >> 4) & 0xFFFu) < LM->ch4_early)) nbad++; }
        uint32_t med = 0, p95 = 0, c = 0;
        for (uint32_t k = 0; k < 256u && nw; k++) { c += hh[k]; if (!med && c * 2u >= nw) med = 1500u + k * 10u + 5u; if (!p95 && c * 100u >= nw * 95u) { p95 = 1500u + k * 10u + 5u; break; } }
        const uint32_t fs = rs_n ? rs_n : (fr_n ? fr_n : 1u);   /* FX251: jmenovatel = vsechny snimky klipu (fr_* jen prvnich ~15 s) */
        n = snprintf(b, sizeof(b), "FX250 HP %d (klip %d, ABAB 0, snimku klipu %d, roztrzenych v klipu %d) | rychla vetev rov: listu %d, preskoceno %d (%d/100 sn) | EDO v okne za REC %d/100 sn | okno prvnich %d sn med %d p95 %d max %d us (vadnych %d) | mimo REC 16 s pred REC (%d): max/s",
                     (int)(rq.on | hp_log_on), (int)hp_clip, (int)rs_n, (int)rs_tear, (int)(rq.n ? rq.n : hp_log_n), (int)rq.hit, (int)(rq.hit * 100u / fs), (int)(eng_rwin * 100u / fs), (int)nw, (int)med, (int)p95, (int)wmax, (int)nbad, (int)ow_snap_ok);
        static const char *const ow_nm[4] = { "", " | >2600/s", " | >2700/s", " | pyramida/s" };
        for (int q = 0; q < 4; q++) {
            if (q && n < (int)sizeof(b) - 24) n += snprintf(b + n, sizeof(b) - n, "%s", ow_nm[q]);
            for (int j = 0; j < 16 && n < (int)sizeof(b) - 16; j++) n += snprintf(b + n, sizeof(b) - n, " %d", (int)ow_snap[j][q]);
        }
        if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
        b[n++] = '\n';
        rl_app(b, n);
        /* FX252 CM53: posledni faze mimo REC (po REC: s pyr >2700 max hit miss mism) */
        n = snprintf(b, sizeof(b), "FX252 CM53 mimo REC (crop_rec %d, faze %d s, celkem %d):", &crop_aclive ? 1 : 0, (int)CM_PH_S, (int)cm_n);
        {   const uint32_t c0 = cm_n > 12u ? cm_n - 12u : 0u;
            for (uint32_t j = c0; j < cm_n && n < (int)sizeof(b) - 48; j++) { const cmph_t *q = &cm_r[j % CM_RN]; n += snprintf(b + n, sizeof(b) - n, " [%d: %d %d %d %d %d %d %d]", (int)q->post, (int)q->s, (int)q->pyr, (int)q->n27, (int)q->wmax, (int)q->hit, (int)q->miss, (int)q->mism); } }
        if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
        b[n++] = '\n';
        rl_app(b, n);
    }
    { int tml = 0; const char *tmt = tm_text(&tml); rl_app(tmt, tml); }   /* FX446 TTLM do LVR */
    n = snprintf(b, sizeof(b), "\n=== PO REC (PL68): cbr %d obnov %d | pred: full/s %d rows %d pyramida %d duvod %x (1 pset 2 gate 4 full 8 rows 10 frozen 20 pyramida) | reinit %d | po reinitu full/s %d pyramida %d ===\n",
                 (int)pr_cbr, (int)pr_n, (int)(pr_full0 & 0xFFFFu), (int)pr_rows0, (int)pr_pyr0, (unsigned)pr_why, (int)pr_bounce, pr_full1 ? (int)(pr_full1 & 0xFFFFu) : -1, (int)pr_pyr1);
    if (n >= (int)sizeof(b)) n = (int)sizeof(b) - 1;
    rl_app(b, n);
    {   /* CL9: jmena uloh ML (CL8: po „Raw detect error“ ML 20 → 21 natrvalo = visici uloha — ktera?) */
        tattr_t a; n = snprintf(b, sizeof(b), "ULOHY ML:");
        for (int id = 1; id <= (int)task_max && n < (int)sizeof(b) - 40; id++) {
            if (is_taskid_valid(1, id, &a) != 0) continue;
            const char *nm = a.name ? a.name : "?";
            if (task_is_ml(nm)) n += snprintf(b + n, sizeof(b) - n, " %s(%d/%d)", nm, a.state, a.wait_id);
        }
        n += snprintf(b + n, sizeof(b) - n, "\n"); if (n >= (int)sizeof(b)) n = (int)sizeof(b) - 1;
        rl_app(b, n);
    }
    n = snprintf(b, sizeof(b), "\n=== DIS1 dual ISO: seen %d c0 %x lv %d prep %d | listy jedno ISO %d dual %d recovery %d | Timer B preset %d nativ %d posl %x | haky 3x3 %d ===\n",
                 DIS_RD(crop_diso_seen), (unsigned)DIS_RD(crop_diso_c0), DIS_RD(crop_diso_lv), DIS_RD(crop_diso_prep), DIS_RD(crop_diso_n1), DIS_RD(crop_diso_nd), DIS_RD(crop_diso_nk),
                 DIS_RD(crop_diso_tbn), DIS_RD(crop_diso_tbnat), (unsigned)DIS_RD(crop_diso_tbv), DIS_RD(crop_diso_hkn));
    rl_app(b, n);
    n = snprintf(b, sizeof(b), "\n=== CITACE (kumulativni od zapnuti) ===\nt_ms rec stop_listu cekano max_us to br start_listu zh\n");
    rl_app(b, n);
    for (int k = 0; k < rl_ns; k++) {
        uint32_t *v = rl_s[k];
        n = snprintf(b, sizeof(b), "%d %d %d %d %d %d %d %d %d\n", (int)(v[0] - t0), (int)v[1], (int)v[2], (int)v[3], (int)v[4], (int)v[5], (int)v[6], (int)v[7], (int)v[8]);
        rl_app(b, n);
    }
    n = snprintf(b, sizeof(b), "\n=== PO SNIMCICH (STOP list) n=%d: i t_ms fl rows wait_us jp_size stop_us start_minus_stop_us canon_us nase_hooky_us ===\nfl: 1=cekano 2=TIMEOUT 4=brzo(r<1500) 8=mimo 16=abort selhal 0=RAW hotovy\n", (int)fr_n);
    rl_app(b, n);
    {   /* fb[4096]: KS1 */ int fl = 0;   /* po blocich — mene zapisu behem REC */
        for (uint32_t k = 0; k < fr_n && k < FR_N; k++) {
            fl += snprintf(fb + fl, sizeof(fb) - fl, "%d %d %d %d %d %x %d %d %d %d\n", (int)k, (int)(fr_t[k] - t0), (int)(fr_f[k] & 0xFu),
                           (int)((fr_f[k] >> 4) & 0xFFFu), (int)(fr_f[k] >> 16), (unsigned)fr_sz[k],
                           (int)(fr_us[k] - fr_us[0]), fr_st[k] ? (int)(fr_st[k] - fr_us[k]) : -1, (int)fr_cn[k], (int)fr_hk[k]);   /* MOD60/61 */
            if (fl > (int)sizeof(fb) - 64) { rl_app(fb, fl); fl = 0; }
        }
        if (fl) rl_app(fb, fl);
    }
    r4_text();   /* R40F (FX707) */
    if (tt_n) {   /* TTL5: kruh poslednich STOPu klipu OG3 — casy v us vuci TOMUTO STOPu (zaporne = pred nim) */
        const uint32_t nn = tt_n < TT_N ? tt_n : TT_N, k0 = tt_n - nn;
        const uint32_t tn = (&mlvl_tc[0] != 0) ? mlvl_tc[4] : 0u;
        uint32_t run = 0, rmax = 0;
        for (uint32_t k = k0; k < tt_n; k++) { if (tt_w[k % TT_N][1] & 0x80000000u) { run++; if (run > rmax) rmax = run; } else run = 0; }
        n = snprintf(b, sizeof(b), "\n=== TTL5 komprese u STOP listu (OG3, poslednich %d z %d STOPu): klip kompresi %d chyb %d T_c prum %d min %d max %d us | nejdelsi rada STOPu s bezici TTL %d | seg %d ===\n",
                     (int)nn, (int)tt_n, (int)tn, (&mlvl_tc[0] != 0) ? (int)mlvl_tc[14] : -1, tn ? (int)(mlvl_tc[5] / tn) : 0, tn ? (int)mlvl_tc[6] : 0, tn ? (int)mlvl_tc[7] : 0, (int)rmax,
                     (&lossless_seg_on != 0) ? 1 : 0);
        rl_app(b, n);
        n = snprintf(b, sizeof(b), "i stop_ms bezi pocet chyb hotovo zamek tc0 seg0 seg1 cbr seg3 end (us vuci STOP; tc0 pred lossless, seg0 po TTL_Prepare, seg1 pred TTL_Start, cbr HW konec, seg3 probuzeni, end konec SW)\n");
        rl_app(b, n);
        {   /* tb2[4096]: KS1 */ int tl = 0;
            for (uint32_t k = k0; k < tt_n; k++) {
                const uint32_t *w = tt_w[k % TT_N], s = w[0];
                tl += snprintf(tb2 + tl, sizeof(tb2) - tl, "%d %d %d %d %d %d %d %d %d %d %d %d %d\n", (int)k, (int)((s - tt_w[k0 % TT_N][0]) / 1000u),
                               (w[1] & 0x80000000u) ? 1 : 0, (int)(w[1] & 0xFFFFFFu), (int)(w[8] >> 24), (int)(w[8] & 0x7FFFFFu), (int)((w[8] >> 23) & 1u),
                               (int)(w[2] - s), (int)(w[5] - s), (int)(w[6] - s), (int)(w[4] - s), (int)(w[7] - s), (int)(w[3] - s));   /* 13 konverzi = 13 argumentu */
                if (tl > (int)sizeof(tb2) - 128) { rl_app(tb2, tl); tl = 0; }
            }
            if (tl) rl_app(tb2, tl);
        }
    }
    {   static const char *hn[HK_N] = { "sslt","engio","b4","edo","gen","rov","sed","ssd","vbuf","pya_gr","pya_aw","vbt","sel","vsp" };
        n = snprintf(b, sizeof(b), "\n=== NASE HOOKY V OKNE STOP->START: prumer us na okno (vse n=%d | pomala canon>=2700 n=%d) ===\n", (int)hk_win_all, (int)hk_win_slow);
        rl_app(b, n);
        for (int i = 0; i < HK_N; i++) {
            n = snprintf(b, sizeof(b), "%s %d %d\n", hn[i], hk_win_all ? (int)(hk_us_all[i] / hk_win_all) : 0, hk_win_slow ? (int)(hk_us_slow[i] / hk_win_slow) : 0);
            rl_app(b, n);
        }
        n = snprintf(b, sizeof(b), "\n=== PRUMERNA OSA LISTU (oken %d, canon prumer %d us): idx list t_prumer t_pomala(>=2700) rov_us ===\n", (int)ml_n, ml_n ? (int)(ml_can / ml_n) : 0);
        rl_app(b, n);
        for (int j = 0; j < 16; j++) if (ml_c[j]) { n = snprintf(b, sizeof(b), "%d %x %d %d %d\n", j, (unsigned)ml_b[j], (int)(ml_t[j] / ml_c[j]), ms_c[j] ? (int)(ms_t[j] / ms_c[j]) : -1, (int)(ml_d[j] / ml_c[j])); rl_app(b, n); }
        if (&lvfix_lfp_c[0]) {   /* LFP1: citace lvfix od minuleho LVR (paka = 1 od FX1036 konstanta, starsi lvfix = jeji hodnota) */
            static uint32_t q0[4]; uint32_t q[4]; for (int j = 0; j < 4; j++) { q[j] = lvfix_lfp_c[j]; }
            const uint32_t mo = &lvfix_lfp_m[0] ? lvfix_lfp_m[0] : 0xFFFFFFFFu, ml = &lvfix_lfp_m[0] ? lvfix_lfp_m[1] : 0xFFFFFFFFu;
            if (&lvfix_lfp_m[0]) lvfix_lfp_m[0] = 0;   /* OR po LVR */
            n = snprintf(b, sizeof(b), "LFP1 paka %d | hned %d uceni %d poz %d rq %d | maska OR %x posl %x\n",
                         &lvfix_lfp ? (int)lvfix_lfp : 1, (int)(q[0] - q0[0]), (int)(q[1] - q0[1]), (int)(q[3] - q0[3]), (int)q[2], (unsigned)mo, (unsigned)ml);   /* 7 konverzi = 7 argumentu */
            rl_app(b, n); for (int j = 0; j < 4; j++) q0[j] = q[j]; }
        if (&lvfix_lfe_c[0]) {   /* LFE1: paka + citace predfiltru engio od minuleho LVR */
            static uint32_t e0[2]; const uint32_t e1 = lvfix_lfe_c[0], e2 = lvfix_lfe_c[1];
            n = snprintf(b, sizeof(b), "LFE1 paka %d | vraceno hned %d propusteno %d\n", &lvfix_lfe ? (int)lvfix_lfe : 1, (int)(e1 - e0[0]), (int)(e2 - e0[1]));   /* 3 konverze = 3 argumenty */
            rl_app(b, n); e0[0] = e1; e0[1] = e2; }
        for (int c = 0; c < 1; c++) {
            wl_t *x = &wl_buf[c]; if (!x->n) continue;
            n = snprintf(b, sizeof(b), "\n=== OKNO %s: canon=%d us nase(rov)=%d us, listu %d (list t_od_konce_cekani_us rov_us) ===\n", c == 0 ? "NEJPOMALEJSI" : (c == 1 ? "STREDNI" : "NEJRYCHLEJSI"), (int)x->canon, (int)x->hk, (int)x->n);
            rl_app(b, n);
            for (uint32_t j = 0; j < x->n && j < WL_N; j++) { n = snprintf(b, sizeof(b), "%x %d %d\n", (unsigned)x->b[j], (int)x->t[j], (int)x->d[j]); rl_app(b, n); }
        }
    }
    {   uint32_t c1[CS_NV + 14]; cs_snap(c1);   /* MOD63 */
        n = snprintf(b, sizeof(b), "\n=== CITACE ZA REC LOG (snimku %d): jmeno rozdil na_snimek_x100 ===\n", (int)fr_n);
        rl_app(b, n);
        for (int i = 0; i < CS_NV + 14; i++) {
            uint32_t d = c1[i] - cs0[i];
            n = snprintf(b, sizeof(b), "%s %d %d\n", cs_nm[i], (int)d, fr_n ? (int)(d * 100u / fr_n) : 0);
            rl_app(b, n);
        }
        for (int q = 0; q < PSET_N; q++) { n = snprintf(b, sizeof(b), "pset %x sub %d\n", (unsigned)pset_reg[q], (int)(pset_subn[q] - ps0[q])); rl_app(b, n); }
    }
    n = snprintf(b, sizeof(b), "\n=== SetEDmac(4) VOLAJICI (volajici posl_cil celkem za_REC) used=%d over=%d ===\n", (int)s4_used, (int)s4_over);
    rl_app(b, n);
    for (uint32_t k = 0; k < s4_used && k < S4_N; k++) {
        n = snprintf(b, sizeof(b), "%x %x %d %d\n", (unsigned)s4_ca[k], (unsigned)s4_d[k], (int)s4_n[k], (int)s4_nrec[k]);
        rl_app(b, n);
    }
    for (uint32_t c = 0; (*lvdbg_lvd->rg) && c < RG_CAP && c < rg_used; c++) {   /* MOD59 */
        rg_t *x = &(*lvdbg_lvd->rg)[c];
        /* tb2b[4096]: KS1 */ int tl = 0;
        tl += snprintf(tb2b + tl, sizeof(tb2b) - tl, "\n=== OSA #%d %s: snimek i=%d, udalost na vzorku %d z %d (150 us) ===\ndt_us bezi(b0=ch4,b1=0A,b2=0B,b3=12,b4=13,b5=15,b6=18) p4 p0A p0B p12 p13 p15 p18 cil4\n",
                       (int)c, x->kind ? "TIMEOUT" : "NORMAL", (int)x->fi, (int)x->trig, (int)x->tot);
        uint32_t cnt = x->tot < RG_N ? x->tot : RG_N, st = x->tot - cnt;
        for (uint32_t j = 0; j < cnt; j++) {
            uint32_t i = (st + j) % RG_N;
            tl += snprintf(tb2b + tl, sizeof(tb2b) - tl, "%d %x %x %x %x %x %x %x %x %x\n", (int)x->dt[i], (unsigned)x->a[i],
                           (unsigned)x->p[i][0], (unsigned)x->p[i][1], (unsigned)x->p[i][2], (unsigned)x->p[i][3],
                           (unsigned)x->p[i][4], (unsigned)x->p[i][5], (unsigned)x->p[i][6], (unsigned)x->p[i][7]);
            if (tl > (int)sizeof(tb2b) - 128) { rl_app(tb2b, tl); tl = 0; }
        }
        if (tl) rl_app(tb2b, tl);
    }
    const char *am = get_assert_msg();
    if (am && am[0]) { rl_app("\n=== POSLEDNI ASSERT ===\n", 25); rl_app((void *)am, strlen(am)); }
    else rl_app("\n=== POSLEDNI ASSERT: zadny ===\n", 32);
    n = snprintf(b, sizeof(b), "\n=== KONZOLE ML od startu REC -20 radku (%d B) ===\n", (int)rl_hn);
    rl_app(b, n);
    if (rl_hn <= RL_HIST) rl_app(rl_hist, rl_hn);
    else { uint32_t st = rl_hn % RL_HIST; rl_app(rl_hist + st, RL_HIST - st); rl_app(rl_hist, st); }
    if (cs_buf && cs_idx) {   /* rozpracovany radek */
        char t[CS_W + 2]; const volatile char *cb = (const volatile char *)cs_buf;
        uint32_t row = (MEM(cs_idx) % (CS_W * CS_H)) / CS_W, e = CS_W;
        while (e > 0 && cb[row * CS_W + e - 1u] == ' ') e--;
        for (uint32_t k = 0; k < e; k++) t[k] = cb[row * CS_W + k];
        t[e] = '\n'; rl_app(t, e + 1u);
    }
    {   /* PL72: ADTG/CMOS hooky crop_rec (CM7) — rozdil za logovane snimky */
        char q[300]; uint32_t d[12], nf = fr_n ? fr_n : 1u; for (int k = 0; k < 12; k++) d[k] = sio1[k] - sio0[k];   /* K2: 200 ⇒ 300 (konec radku se useknul) */
        int m = snprintf(q, sizeof(q), "\n=== SIO (PL72/CM7) ok %d ver %d snimku %d | ADTG volani/sn %d slov/sn %d shodnych %d zmenenych %d us/sn %d | CMOS volani/sn %d slov/sn %d shodnych %d zmenenych %d us/sn %d | 1. zmena klic %x | K2 REC c. %d ===\n",
            (int)sio_ok, (int)sio1[11], (int)nf, (int)(d[0] / nf), (int)(d[1] / nf), (int)d[2], (int)d[3], (int)(d[4] / nf), (int)(d[5] / nf), (int)(d[6] / nf), (int)d[7], (int)d[8], (int)(d[9] / nf), (unsigned)sio1[10],
            &crop_sio_nrec ? (int)crop_sio_nrec : -1);
        rl_app(q, m);
    }
    {   /* PL71: START KLIPU */
        char q[96]; int m = snprintf(q, sizeof(q), "\n=== START KLIPU (PL71) prvnich %d STOPu: i fl rows wait win_pred ===\n", (int)pm_n); rl_app(q, m);
        for (uint32_t k = 0; k < pm_n && k < PM_N; k++) { m = snprintf(q, sizeof(q), "%d %d %d %d %d\n", (int)k, (int)(pm_f[k] & 0xFFu), (int)((pm_f[k] >> 8) & 0xFFFu), (int)(pm_f[k] >> 20), (int)pm_w[k]); rl_app(q, m); }
    }
    if (!(*lvdbg_lvd->fio_ok)()) { NotifyBox(3000, "LVR odlozen (REC / karta)"); return; }   /* LV1K: zapis jen pres fio_ok (pravidlo 2; zahrnuje RECORDING — driv jen ta) */
    f = FIO_CreateFile(fn);
    if (!f) { rl_dead = 1; NotifyBox(4000, "Zapis logu selhal - LVR vypnuto do restartu"); return; }   /* LVN1 */
    { int wr = FIO_WriteFile(f, rl_buf, rl_len); FIO_CloseFile(f); if (wr != (int)rl_len) { rl_dead = 1; NotifyBox(4000, "LVR zapis %d/%d - LVR vypnuto do restartu", wr, (int)rl_len); return; } }
    rl_last = i; rl_next = i + 1;   /* SB2: bez beep() (Sound OFF ⇒ pipalo ~3 s po kazdem klipu); LV1K: dalsi hledani od i + 1 */
    NotifyBox(5000, "Stahovani logu dokonceno\n%s", fn);
}
#undef fb
#undef tb2
#undef tb2b
static void o4_log(void);   /* FX188 */
#define b ks_o4_evlog_b   /* [560] ve sdilenem scratch (KS1) */
static void o4_evlog(uint32_t i)   /* FX190: 1 radek na vadny snimek (z rl_task, a1a_put = fio_ok, ne REC, ne po vypinaci) */
{
    /* b[560]: KS1 */ const o4ev_t *e = &o4_ev[i];
    snprintf(b, sizeof(b), "t=%d FX190 vadny snimek #%d (sn %d): od e2_hook %d us | RD start %d us po e2_hook (-1 = nezacal) | RD stav %x ukazatel %x zdroj %x | ch13 %x ch14 %x | e11 timeout celkem %d | HP navrat %x | slurpu %d | kopie bezi %d | rewindu %d | FX256 e11 tiku %d 1. tik %d us tiche %d stare %d | HPTimer zahozeno v snimku %d bity %x\n",
             (int)e->t, (int)i + 1, (int)e->fr, (int)e->age, e->st == 0xFFFFFFFFu ? -1 : (int)e->st, (unsigned)e->rds, (unsigned)e->rdp, (unsigned)e->src, (unsigned)e->c13, (unsigned)e->c14,
             (int)e->to, (unsigned)e->hpr, (int)e->sl, (int)e->cpb, (int)e->rw, (int)e->tk, e->t1 == 0xFFFFFFFFu ? -1 : (int)e->t1, (int)e->xs, (int)e->old, (int)e->dd, (unsigned)e->hb);
    a1a_put(b);
}
#undef b
#define b ks_a1a_log_stop_b   /* [640] ve sdilenem scratch (KS1) */
#define c2 ks_a1a_log_stop_c2   /* [1200] ve sdilenem scratch (KS1) */
#define c6 ks_a1a_log_stop_c6   /* [300] ve sdilenem scratch (KS1) */
static void a1a_log_stop(void)
{
    /* b[640]: KS1 */ const uint32_t *v = a1a_lv, dt = v[1] ? v[1] : 1u, f10 = dt >= 100000u ? v[0] * 10u / (dt / 1000u) : v[0] * 10000u / dt;
    snprintf(b, sizeof(b), "t=%d FX170 A1 STOP #%d %s duvod %x | %d ms, snimku %d (%d.%d sn/s) | pozadavek->konec %d ms | RD abort %d rewind %d | latch>3,5ms %d max %d us | V1 cely %d 6336 %d jiny %d | konec V 1733 %d jiny %d | alloc %d/s | wmiss %d P on %d | po konci: 383D4 %x a1win %d lv %d pauza %d ds %d | starty %d stopy %d kill %d\n",
             (int)get_ms_clock(), (int)(a1a_nstop + a1a_nkill), a1a_lkill ? "KILL" : "ok", (unsigned)v[13], (int)v[1], (int)v[0], (int)(f10 / 10u), (int)(f10 % 10u), (int)v[2], (int)v[3], (int)v[4],
             (int)v[5], (int)v[6], (int)v[7], (int)v[8], (int)v[9], (int)v[10], (int)v[11], (int)v[12], (int)v[14], (int)v[15],
             (unsigned)a1s_rb1, &crop_x5_a1win ? crop_x5_a1win : -1, lv ? 1 : 0, LV_PAUSED ? 1 : 0, (int)lv_dispsize, (int)a1a_non, (int)a1a_nstop, (int)a1a_nkill);
    a1a_put(b);
    {   /* c2[1200]: KS1 */   /* FX172: sada + cas RD (1635 = G8, 1636 = plochy) + a1T (dlazdice, poradi, vystup, kopie) */
        snprintf(c2, sizeof(c2), "t=%d FX172 a1 sada %d: RD %d..%d us | a1T RD L %d R %d | AW7->RD %d..%d us ord ok %d bad %d | dq A %d/%d/%d B %d/%d/%d | kopie ok %d to %d skip %d fail %d stara %d %d..%d us posl %d zamek max %d | uloha kopie alive %d konce %d | dump %d | FX173 kopie %s casnych %d | LCD cte %d zavod %d (%d..%d us po AW) | sutr %d iso %d | cerna %d | FX175 cerny start %d (naplneni %d, zahozeni %d) | FX178 zoom 5x %d (%d ms) menu bez bounce %d zi %d | FX179 cerno zoom %d (GetRead %d) | FX180 navrat z 10x %d (%d ms) | FX182 LCD 112C8 %x 11308 %x 11314 %x 1192C %x\n",
                 (int)get_ms_clock(), (int)x5a1_wt, (int)e3_rdmin, (int)e3_rdmax, (int)a1t_rd[0], (int)a1t_rd[1], (int)a1t_dtmin, (int)a1t_dtmax, (int)a1t_ord_ok, (int)a1t_ord_bad,
                 (int)a1t_dq[0][0], (int)a1t_dq[0][1], (int)a1t_dq[0][2], (int)a1t_dq[1][0], (int)a1t_dq[1][1], (int)a1t_dq[1][2],
                 (int)x5cp_n, (int)x5cp_to, (int)x5cp_skip, (int)x5cp_fail, (int)x5cp_stale, (int)x5cp_min, (int)x5cp_max, (int)x5cp_last, (int)x5cp_lk_max, (int)x5cp_alive, (int)x5cp_nq, 0,
                 x5a1_wt != 1636u ? "-" : a1t_mode ? "CASNA" : "POZDNI", (int)a1t_kne, (int)a1t_gr, (int)a1t_race, (int)a1t_grdmin, (int)a1t_grdmax, (int)lens_info.raw_shutter, (int)lens_info.raw_iso, (int)a1t_nclr, (int)a1t_nblk, (int)a1t_nfill, (int)a1t_ninv,
                 &crop_zm_n ? crop_zm_n : -1, &crop_zm_t ? crop_zm_t : -1, &crop_nb_n ? crop_nb_n : -1, &crop_zi_ret ? crop_zi_ret : -1, (int)a1t_nzb, (int)a1t_nzbg, &crop_zm_xn ? crop_zm_xn : -1, &crop_zm_xt ? crop_zm_xt : -1,
                 (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (unsigned)shamem_read(0xC0F11314u), (unsigned)shamem_read(0xC0F1192Cu));
        a1a_put(c2); }
    if (X5_35(x5a1_wt)) {   /* FX244: + 1803; CZ3: kde ch4 skoncil (FX203: V1 „jiny“ ve vsech snimcich 3.5K) — je RAW cely? */
        /* c6[300]: KS1 */
        snprintf(c6, sizeof(c6), "t=%d CZ3 V1 3.5K sada %d CZ10 %s (RD ze slurpu %d, zaloha %d): cely %d jiny %d | CZ7 cekani na RAW pred STOP: on %d n %d dotekalo %d (max %d B) cekani max %d us prumer %d us strop %d | vypisu %d\n", (int)get_ms_clock(), (int)x5a1_wt, "A", 0, 0,
                 (int)v1_cnt[0], (int)v1_cnt[2], 0, 0, 0, 0, 0, 0, 0, 0);   /* UK24: CZ7 / CZ10 / vypisy CZ pryc ⇒ 0 (format beze zmeny) */
        a1a_put(c6); }
    o4_log();
}
#undef b
#undef c2
#undef c6
#define c5 ks_o4_log_c5   /* [300] ve sdilenem scratch (KS1) */
#define c3 ks_o4_log_c3   /* [1200] ve sdilenem scratch (KS1) */
#define c5b ks_o4_log_c5b   /* [1400] ve sdilenem scratch (KS1) */
#define c7 ks_o4_log_c7   /* [300] ve sdilenem scratch (KS1) */
#define c8 ks_o4_log_c8   /* [1100] ve sdilenem scratch (KS1) */
#define c6 ks_o4_log_c6   /* [2700] ve sdilenem scratch (KS1) */
static void o4_log(void)   /* FX188: radky O4 / RAW2 / kopie + PH0 — za STOP a jednou po 30 s a1 (log i bez STOPu) */
{
    if (x5a1_wt == 1641u) {   /* c5[300]: KS1 */   /* FX191 2K: presun pyramidy, cerny start */
        snprintf(c5, sizeof(c5), "t=%d FX191 2K sada 1641: pyramida FIRE AW+GR L0 %d L1 %d L2 %d L3 %d L4 %d mimo %d | cerny druh %d | snimku %d\n",
                 (int)get_ms_clock(), (int)o4_pyn[0], (int)o4_pyn[1], (int)o4_pyn[2], (int)o4_pyn[3], (int)o4_pyn[4], (int)o4_pyskip, (int)a1t_blk_kind, (int)e3_done);
        a1a_put(c5); }
    if (x5_o4(x5a1_wt)) {   /* c3[1200]: KS1 */   /* FX185 O4: RD (R1/R2), sonda trhliny ch4, readback deskriptoru, kopie; CZ3: + 1799 */
        snprintf(c3, sizeof(c3), "t=%d FX185 O4 %s (R1 vadne %d): snimku O4 %d geo bad %d | RD A %d B start %d hotovo %d skip %d nedojelo %d mezera A->B max %d us | ch4 konec A: posl %d min %d max %d n %d necinny %d | ch4 konec RD: posl %d min %d max %d n %d necinny %d | RAW %x | rb 0C %x 10 %x 14 %x 18 %x 1C %x 20 %x 28 %x | kopie: dev bezi %d | dump %d | KONTROLA SADY h %d te2 V %d dev V %d (slot +44 %x +144 %d, haky sl %d sd %d te2 %d) | FX186 pyramida FIRE %d: AW+GR L0 %d L1 %d L2 %d L3 %d L4 %d mimo %d | job %x %x %x %x %x | VERDIKT %s\n",
                 (int)get_ms_clock(), o4_cur == 1u ? "R1" : "R2", (int)o4_r1bad, (int)o4_nfr, (int)o4_geo_bad, (int)o4_nA, (int)o4_nB, (int)o4_nBd, (int)o4_bskip, (int)o4_unf, (int)o4_bgap,
                 (int)o4_c4[0][0], (int)o4_c4[0][1], (int)o4_c4[0][2], (int)o4_c4n[0][0], (int)o4_c4n[0][1], (int)o4_c4[1][0], (int)o4_c4[1][1], (int)o4_c4[1][2], (int)o4_c4n[1][0], (int)o4_c4n[1][1],
                 (unsigned)o4_rawb, (unsigned)o4_rb[0], (unsigned)o4_rb[1], (unsigned)o4_rb[2], (unsigned)o4_rb[3], (unsigned)o4_rb[4], (unsigned)o4_rb[5], (unsigned)o4_rb[6], (int)o4_cpdv, 0,
                 x5w_find(x5a1_wt) ? (int)x5w_find(x5a1_wt)->h : -1, (int)O4_H,   /* CZ3: h sady (1280 / 1216) */ (int)x5hh_rb[2], (unsigned)x5hh_rb[0], (int)x5hh_rb[2], (int)x5hh_sl, (int)x5hh_sd, (int)x5hh_te2,
                 (int)o4_pyr, (int)o4_pyn[0], (int)o4_pyn[1], (int)o4_pyn[2], (int)o4_pyn[3], (int)o4_pyn[4], (int)o4_pyskip,
                 (unsigned)o4_job[0], (unsigned)o4_job[1], (unsigned)o4_job[2], (unsigned)o4_job[3], (unsigned)o4_job[4],
                 (o4_nfr && !o4_geo_bad && (!o4_pyr || (o4_pyn[1] + 8u >= o4_nfr && !o4_pyskip)) && o4_unf <= 3u && !o4_bskip && !x5cp_to && !x5cp_fail && x5cp_n + 3u >= o4_nfr && x5w_find(x5a1_wt) && x5hh_rb[2] == x5w_find(x5a1_wt)->h - 16u) ? "OK" : "VADA");   /* CZ3: vystup V = h − 16 (1264 / 1200) */
        a1a_put(c3);
        snprintf(c3, sizeof(c3), "t=%d FX187 RAW2 on %d aktivni %d: fs0 %x sz %d gen %d (mlv_lite %d) | slurp RAW1 %d RAW2 %d mimo %d novy fs0 %d | RD z RAW1 %d RAW2 %d | ch4 pri konci RD: v ctenem %d jinde %d (konec A %d/%d) | V1 cely %d 6336 %d jiny %d\n",
                 (int)get_ms_clock(), (int)raw2_on, (int)r2_act, (unsigned)r2_fs, &mlvl_fs0_sz ? (int)mlvl_fs0_sz : -1, (int)r2_gen, &mlvl_fs0 ? 1 : 0, (int)r2_n[0], (int)r2_n[1], (int)r2_skip, (int)r2_inv,
                 (int)r2_rd[0], (int)r2_rd[1], (int)o4_c4n[1][0], (int)o4_c4x[1], (int)o4_c4n[0][0], (int)o4_c4x[0], (int)v1_cnt[0], (int)v1_cnt[1], (int)v1_cnt[2]);
        a1a_put(c3);
        snprintf(c3, sizeof(c3), "t=%d FX188 kopie %s: start po AW %d..%d us, rezerva konec kopie->LCD %d..%d us, zavod %d, LCD bez cerstve kopie %d | casna: kopii %d, cekani max %d tiku, timeout %d | RAW zdroj behem RD zmenen/stejny: RAW1 %d/%d RAW2 %d/%d | snimku %d | FX190 vadnych %d, rewind %d (pri nedojetem RD %d, posl. %d us po e2_hook, RD bezel %d), HP chyba %d, e11 ok %d timeout %d\n",
                 (int)get_ms_clock(), o4_ck ? "CASNA (B)" : "POZDNI (A)", (int)o4_csmin, (int)o4_csmax, (int)o4_mgmin, (int)o4_mgmax, (int)o4_race, (int)o4_nocp,
                 (int)o4_ekick, (int)o4_etmax, (int)o4_eto, (int)o4_rch[0], (int)o4_rsm[0], (int)o4_rch[1], (int)o4_rsm[1], (int)e3_done,
                 (int)o4_evn, (int)o4_rwn, (int)o4_rwunf, (int)o4_rwage, (int)o4_rwrd, (int)o4_hpbad, (int)e11_ok, (int)e11_to);
        a1a_put(c3);
        {   /* c5b[1400]: KS1 */   /* FX252 rozklad kopie R; FX254: 720 → 1400 (+ FX253/FX254 pole) */
            int m = snprintf(c5b, sizeof(c5b), "t=%d FX252 KOPIE R: kopii %d | probuzeni max %d (>5 ms %d) | zamek max %d | EDMAC max %d (>5 ms %d) | CBR->uloha max %d (>5 ms %d) | zavod pravy %d / pozdni probuzeni %d | bez kopie zadana %d / nezadana %d (vynech. develop bezi %d, skip %d) | nejhorsi [t ms wake/lock/edma/post kick-po-AW fl]:",
                             (int)get_ms_clock(), (int)cpx_n, (int)cpx_wmax, (int)cpx_w5, (int)cpx_lmax, (int)cpx_emax, (int)cpx_e5, (int)cpx_pmax, (int)cpx_p5, (int)o4_race_t, (int)o4_race_l, (int)o4_nocp_k, (int)o4_nocp_s, (int)o4_cpdv, (int)x5cp_skip);
            if (m < (int)sizeof(c5b) - 260) m += snprintf(c5b + m, sizeof(c5b) - m, " | FX253 HP casovace (kumul., paka %d): OVERRUN e11 %d kopie %d e38 %d cz10 %d | chyba %d %d %d %d | hned %d %d %d %d | posl %x |",
                          (int)hpk_on, (int)hpk_ovr[0], (int)hpk_ovr[1], (int)hpk_ovr[2], (int)hpk_ovr[3], (int)hpk_err[0], (int)hpk_err[1], (int)hpk_err[2], (int)hpk_err[3],
                          (int)hpk_now[0], (int)hpk_now[1], (int)hpk_now[2], (int)hpk_now[3], (unsigned)hpk_last);
            if (m < (int)sizeof(c5b) - 260) m += snprintf(c5b + m, sizeof(c5b) - m, " FX254 priorita kopie %x (sezeni %d, restartu %d) | kumul. %x: kopii %d >5 ms %d max %d zavod %d bez %d | %x: kopii %d >5 ms %d max %d zavod %d bez %d |",
                          (unsigned)kp_cur, (int)kp_nses, (int)kp_rst, (unsigned)kp_lo, (int)kp_n[0], (int)kp_w5[0], (int)kp_wmax[0], (int)kp_rt[0], (int)kp_nc[0],
                          (unsigned)kp_hi, (int)kp_n[1], (int)kp_w5[1], (int)kp_wmax[1], (int)kp_rt[1], (int)kp_nc[1]);
            for (int i = 0; i < 6 && m < (int)sizeof(c5b) - 64; i++) if (cpx_w[i].t) m += snprintf(c5b + m, sizeof(c5b) - m, " [%d %d/%d/%d/%d %d %d]", (int)cpx_w[i].t, (int)cpx_w[i].wake, (int)cpx_w[i].lock, (int)cpx_w[i].edma, (int)cpx_w[i].post, (int)cpx_w[i].kaw, (int)cpx_w[i].fl);
            if (m > (int)sizeof(c5b) - 2) m = (int)sizeof(c5b) - 2;
            c5b[m++] = '\n'; c5b[m] = 0;
            a1a_put(c5b); }
        if (cps_n) {   /* CPS1 */
            /* c7[300]: KS1 */
            snprintf(c7, sizeof(c7), "t=%d CPS1 kopie R za prehravani: kopii %d (dekoder bezel pri startu %d) | >5 ms %d (z toho dekoder pri startu %d) | posl: %d us dekoder %x | 19 stav %x prenos %d B | 11 stav %x prenos %d B | 21 %x 2B %x\n",
                     (int)get_ms_clock(), (int)cps_n, (int)cps_d0n, (int)cps_slow, (int)cps_slowd0, (int)cps_s[0], (unsigned)cps_s[1], (unsigned)cps_s[2], (int)cps_s[3], (unsigned)cps_s[4], (int)cps_s[5], (unsigned)cps_s[6], (unsigned)cps_s[7]);
            a1a_put(c7);
            if (cps_cn_ok) {   /* CPS2: snimek spojeni pri 1. blokaci (3 radky, kazdy jeden snprintf) */
                int m = snprintf(c7, sizeof(c7), "CPS2 beh kanalu 00-0F %x 10-1F %x 20-2F %x | PACK32 08090 %x 08094 %x 08264 %x 08268 %x 08100 %x 08114 %x 08398 %x 082D4 %x\n",
                                 (unsigned)cps_run[0], (unsigned)cps_run[1], (unsigned)cps_run[2], (unsigned)cps_pk[0], (unsigned)cps_pk[1], (unsigned)cps_pk[2], (unsigned)cps_pk[3], (unsigned)cps_pk[4], (unsigned)cps_pk[5], (unsigned)cps_pk[6], (unsigned)cps_pk[7]);
                a1a_put(c7); (void)m;
                /* c8[1100]: KS1 */ int k = snprintf(c8, sizeof(c8), "CPS2 stin C0F05000+:");
                for (int i = 0; i < 88 && k < (int)sizeof(c8) - 12; i++) k += snprintf(c8 + k, sizeof(c8) - k, " %x", (unsigned)cps_cn[i]);
                if (k > (int)sizeof(c8) - 2) k = (int)sizeof(c8) - 2;
                c8[k++] = '\n'; c8[k] = 0; a1a_put(c8);
            } }
        {   /* c6[2700]: KS1 */   /* FX256 recon retezu e11 + ISR HPTimer DryOS (za sezeni); FX258: + sev L/R a predcasny kick kopie R */
            int m = snprintf(c6, sizeof(c6), "t=%d FX256 HPTimer: ISR zahozeno za sezeni %d (celkem %d) bity %x maska %x | e11 tiche konce %d stare tiky %d (posl. %d us) tiku/snimek max %d | zavod pravy v menu %d",
                     (int)get_ms_clock(), (int)(HPT_DISC - hpt_d0), (int)HPT_DISC, (unsigned)HPT_BITS, (unsigned)HPT_MASK, (int)e11_xs, (int)e11_old, (int)e11_oldage, (int)e11_tkmax, (int)o4_race_tm);
            m += snprintf(c6 + m, sizeof(c6) - m, " | FX261 JAS (pasivne): klip %d g_reg x1000 %d stin 42748 %x | Y x10 pred %d za %d (n %d) tma pred %d za %d | FX260 ziva faze LCD: n %d adr %x vel %x (max %x) pool %x | DEV ukazatel max ziva %x a1 %x | FX259 zadrzeno (stary ukazatel) %d timeout %d (paka %d) | FX258 sev (mimo/REC): kopii %d/%d predcasne %d/%d kick<3ms %d/%d 3-8ms %d/%d | skok %d/%d posun %d/%d (textura %d/%d) | skoky [t rec kaw pre sev/zaklad posun-3 n]:",
                          (int)jas_klip, (int)jas_g, (unsigned)jas_rb, (int)jy_ps, jy_rk ? (int)(jy_rs / jy_rk) : -1, (int)jy_rk, (int)jy_pt, jy_rk ? (int)(jy_rt / jy_rk) : -1,
                          (int)lgr_n, (unsigned)lgr_a, (unsigned)lgr_sz, (unsigned)lgr_szmax, (unsigned)lgr_pool, (unsigned)lgr_dmax[0], (unsigned)lgr_dmax[1],
                          (int)o4_estale, (int)o4_eto, (int)pk_on, (int)sm_n[0], (int)sm_n[1], (int)sm_pre[0], (int)sm_pre[1], (int)sm_k3[0], (int)sm_k3[1], (int)sm_k8[0], (int)sm_k8[1], (int)sm_jmp[0], (int)sm_jmp[1], (int)sm_sh[0], (int)sm_sh[1], (int)sm_tex[0], (int)sm_tex[1]);
            for (uint32_t j = 0; j < 12u && j < sm_jn && m < (int)sizeof(c6) - 64; j++) { const smj_t *q = &sm_j[(sm_jn - 1u - j) % 12u];
                m += snprintf(c6 + m, sizeof(c6) - m, " [%d %d %d %d %d/%d %d %d]", (int)q->t, (int)q->rec, (int)q->kaw, (int)q->pre, (int)q->seam, (int)q->base, (int)q->sh - 3, (int)q->n); }
            if (m < (int)sizeof(c6) - 200) { m += snprintf(c6 + m, sizeof(c6) - m, " | FX267 Y x10 po 0,5 s pred REC:");
                for (int i = 0; i < 6; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %d", (int)jt_pfz[i]);
                m += snprintf(c6 + m, sizeof(c6) - m, " | za REC:");
                for (int i = 0; i < 16 && m < (int)sizeof(c6) - 12; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %d", jt_rn[i] ? (int)(jt_racc[i] / jt_rn[i]) : -1);
                m += snprintf(c6 + m, sizeof(c6) - m, " | FX268 dolni pulka pred:");
                for (int i = 0; i < 6 && m < (int)sizeof(c6) - 12; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %d", (int)jb_pfz[i]);
                m += snprintf(c6 + m, sizeof(c6) - m, " za:");
                for (int i = 0; i < 16 && m < (int)sizeof(c6) - 12; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %d", jt_rn[i] ? (int)(jb_racc[i] / jt_rn[i]) : -1);
                m += snprintf(c6 + m, sizeof(c6) - m, " | REC rezim pred RECORDING %d ms", (jrm_t && jrec_t) ? (int)(jrec_t - jrm_t) : -9999); }
            if (m < (int)sizeof(c6) - 260) { m += snprintf(c6 + m, sizeof(c6) - m, " | FX269 vlasek paka %d zacerneno %d (radek %d) vynech %d | FX270 REC bez nahledu %d (paka %d) | FX268 EDMAC v DEV (sken %d) [ch st adr +C +10 +14 +18]:", (int)vl_on, (int)vl_n, (int)vl_r, (int)vl_skip, (int)r0_np_n, (int)r0_np, (int)ecs_done);
                for (uint32_t j = 0; j < ecs_n && j < 4u && m < (int)sizeof(c6) - 64; j++) m += snprintf(c6 + m, sizeof(c6) - m, " [%x %x %x %x %x %x %x]", (unsigned)ecs_r[j][0], (unsigned)ecs_r[j][1], (unsigned)ecs_r[j][2], (unsigned)ecs_r[j][3], (unsigned)ecs_r[j][4], (unsigned)ecs_r[j][5], (unsigned)ecs_r[j][6]); }
            if (m < (int)sizeof(c6) - 300) { m += snprintf(c6 + m, sizeof(c6) - m, " | FX266 VRAM spodni hrana out %d bot %d (n %d) [b0 L r-6..r+1 Y.U.V | b0 R]:", (int)vr_out, (int)vr_bot, (int)vr_n);
                for (int b = 0; b < 2; b++) for (int i = 0; i < 8 && m < (int)sizeof(c6) - 20; i++) m += snprintf(c6 + m, sizeof(c6) - m, " %x.%x.%x", (unsigned)vr_y[b][i], (unsigned)vr_u[b][i], (unsigned)vr_v[b][i]); }
            if (m > (int)sizeof(c6) - 2) m = (int)sizeof(c6) - 2;
            c6[m++] = '\n'; c6[m] = 0;
            a1a_put(c6); lgr_n = 0; lgr_szmax = 0; lgr_dmax[0] = 0; lgr_dmax[1] = 0; } }   /* FX260: ziva faze se sbira mezi sezenimi ⇒ nulovat az po vypisu */
}
#undef c5
#undef c3
#undef c5b
#undef c7
#undef c8
#undef c6
static struct { uint32_t v, c, x5, r08, r14, r04, r3c, n0, t0, n2, t2; } p25r;
static void __attribute__((noinline)) p25_rec(int ph)   /* rs1_cap (rl_task): REC start (0) / konec (2) — pocet a cas posledniho STOP listu (1x3 x1 sw_n / hd_tstop, 1x1 x5 r0_n / r0_tstop) */
{
    if (ph == 0) {
        memset(&p25r, 0, sizeof(p25r)); p25r.v = 1u; p25r.c = &crop_p25 ? (uint32_t)crop_p25 : 0u; p25r.x5 = (&crop_preset_index && crop_preset_index == 3 && lv_dispsize == 5) ? 1u : 0u;
        p25r.r08 = (uint32_t)shamem_read(0xC0F06008u); p25r.r14 = (uint32_t)shamem_read(0xC0F06014u); p25r.r04 = (uint32_t)shamem_read(0xC0F06804u); p25r.r3c = (uint32_t)shamem_read(0xC0F0713Cu);
        p25r.n0 = p25r.x5 ? r0_n : sw_n; p25r.t0 = p25r.x5 ? r0_tstop : hd_tstop;
    } else if (ph == 2 && p25r.v == 1u) {
        p25r.v = 2u; p25r.n2 = p25r.x5 ? r0_n : sw_n; p25r.t2 = p25r.x5 ? r0_tstop : hd_tstop;
    }
}
static int __attribute__((noinline)) p25_rec_text(char *b, int n)
{
    if (!p25r.v) return snprintf(b, n, "P25 klip: nezachycen\n");
    p25p_t p; p25_pred((int)p25r.c, (int)p25r.x5, &p);
    const int A = (int)(p25r.r08 & 0xFFFFu) + 1, B = (int)(p25r.r14 & 0xFFFFu) + 1, fp = p25_fps1k((uint32_t)p.a, (uint32_t)p.b);
    const uint32_t dn = (p25r.v == 2u && p25r.t0) ? p25r.n2 - p25r.n0 : 0u, dt = (p25r.v == 2u && p25r.t0) ? p25r.t2 - p25r.t0 : 0u;
    const int fm = p25_fpsm(dn, dt), d = fm && fp ? fm - fp : 0;
    return snprintf(b, n, "P25 klip: kod %d (%s) | casovace pri startu REC A %d B %d (pred %d %d) 6804 %x 713C %x => fps x1000 %d | STOPu %d za %d us => zmereno fps x1000 %d (predikce %d, rozdil %d) => %s\n",
                    (int)p25r.c, p25r.x5 ? "1x1" : "1x3", A, B, p.a, p.b, (unsigned)p25r.r04, (unsigned)p25r.r3c, p25_fps1k((uint32_t)A, (uint32_t)B), (int)dn, (int)dt, fm, fp, d,
                    !fm ? "nemereno" : (d >= -25 && d <= 25) ? "OK" : "LISI");
}
/* RS1 (FX349, pasivne): stav REC rezimu z rl_task na hrane REC (nezavisle na mlv_lite CBR / R0) ⇒ do LVR. FX349 [M] klip 8: odhalil falesnou pojistku R0 (FX350). */
static struct { uint32_t v, v1, v2; int32_t dtp, ka1; uint32_t npre, hold, keepm, npcur, wait, nto, es2a, keep, a1st, x5, wt, x5on, o4, kill0;
                uint32_t a1st1, keep1, es2n1, kill1, hold2, kill2, nhto2; } rs1;
static volatile uint32_t r0_nfail = 0;   /* RS1: R0 souhrn se nezapsal (BOOTFIX nejde otevrit) */
static void rs1_cap(int ph, uint32_t now)
{
    p25_rec(ph);   /* P25: STOPy klipu (start / konec REC) */
    if (ph == 0) {
        memset(&rs1, 0, sizeof(rs1)); rs1.v = 1u;
        rs1.dtp = (r0_tprep && (int32_t)(now - r0_tprep) < 10000) ? (int32_t)(now - r0_tprep) : -1; rs1.ka1 = r0_ka1;
        rs1.npre = r0_npre; rs1.hold = r0_hold; rs1.keepm = r0_keepm; rs1.npcur = r0_npcur; rs1.wait = r0_wait; rs1.nto = r0_nto;
        rs1.es2a = es2_act; rs1.keep = r5_keep; rs1.a1st = a1a_st; rs1.x5 = x5_act(); rs1.wt = x5a1_wt; rs1.x5on = x5a1_on; rs1.o4 = o4_cur;
        rs1.kill0 = a1a_nkill;
    } else if (ph == 1 && rs1.v && !rs1.v1) {
        rs1.v1 = 1u; rs1.a1st1 = a1a_st; rs1.keep1 = r5_keep; rs1.es2n1 = es2_n; rs1.kill1 = a1a_nkill;
    } else if (ph == 2 && rs1.v && !rs1.v2) {
        rs1.v2 = 1u; rs1.hold2 = r0_hold; rs1.kill2 = a1a_nkill; rs1.nhto2 = r0_nhto;
    }
}
static int rs1_text(char *b, int n)
{
    if (!rs1.v) return snprintf(b, n, "RS1 stav REC: nezachycen\n");
    return snprintf(b, n, "RS1 stav REC (start): PREPARING pred %d ms, klip %d, hold %d, keep maska %x (100 keep 1 np 2 r5 4 a1 8 sada 10 x5 20 o4 40 x5a1), a1 ON pred %d ms, np %d, cekani %d ms, nedobehl %d | es2 %d r5_keep %d a1 stav %d x5 %d wt %d x5a1 %d o4 %d"
                    " | +1 s: zachyceno %d a1 stav %d r5_keep %d es2 n %d kill %d -> %d | konec REC: zachyceno %d hold %d kill %d pojistka R0 %d | R0 zapis selhal %d\n",
                    (int)rs1.dtp, (int)rs1.npre, (int)rs1.hold, (unsigned)rs1.keepm, (int)rs1.ka1, (int)rs1.npcur, (int)rs1.wait, (int)rs1.nto,
                    (int)rs1.es2a, (int)rs1.keep, (int)rs1.a1st, (int)rs1.x5, (int)rs1.wt, (int)rs1.x5on, (int)rs1.o4,
                    (int)rs1.v1, (int)rs1.a1st1, (int)rs1.keep1, (int)rs1.es2n1, (int)rs1.kill0, (int)rs1.kill1,
                    (int)rs1.v2, (int)rs1.hold2, (int)rs1.kill2, (int)rs1.nhto2, (int)r0_nfail);
}
static void r0_tc_copy(uint32_t *t) { for (int q = 0; q < 16; q++) t[q] = (&mlvl_tc[0] != 0) ? mlvl_tc[q] : 0u; }
/* RB1 M3 DMR (zachyt Canon DM kruhu za REC, DMRnn.TXT) odstranen UK16: dead end #53 — Canon za REC do kruhu nic neuklada (seq beze zmeny);
 * kod zustava v tagu fx643 (diag-archiv-2026-11-16). Malloc ~52 kB pri startu kazdeho klipu s kitem + memcpy 10×/s za REC tim odpada. */
#define b ks_r0_log_b   /* [1024] ve sdilenem scratch (KS1) */
#define c ks_r0_log_c   /* [640] ve sdilenem scratch (KS1) */
#define g ks_r0_log_g   /* [360] ve sdilenem scratch (KS1) */
#define p ks_r0_log_p   /* [420] ve sdilenem scratch (KS1) */
#define fs5 ks_r0_log_fs5   /* [200] ve sdilenem scratch (KS1) */
#define fs6 ks_r0_log_fs6   /* [420] ve sdilenem scratch (KS1) */
#define kc1 ks_r0_log_kc1   /* [1024] ve sdilenem scratch (KS1) */
#define rb1 ks_r0_log_rb1   /* [1500] ve sdilenem scratch (KS1) */
#define kd ks_r0_log_kd   /* [200] ve sdilenem scratch (KS1) */
#define bf1 ks_r0_log_bf1   /* [720] ve sdilenem scratch (KS1) */
#define tmb ks_r0_log_tmb   /* [900] ve sdilenem scratch (KS1) */
#define tme ks_r0_log_tme   /* [140] ve sdilenem scratch (KS1) */
#define h2 ks_r0_log_h2   /* [1100] ve sdilenem scratch (KS1) */
#define h3 ks_r0_log_h3   /* [300] ve sdilenem scratch (KS1) */
#define e ks_r0_log_e   /* [380] ve sdilenem scratch (KS1) */
#define w4 ks_r0_log_w4   /* [520] ve sdilenem scratch (KS1) */
#define w5 ks_r0_log_w5   /* [300] ve sdilenem scratch (KS1) */
#define w7 ks_r0_log_w7   /* [300] ve sdilenem scratch (KS1) */
#define e2 ks_r0_log_e2   /* [900] ve sdilenem scratch (KS1) */
#define e3 ks_r0_log_e3   /* [512] ve sdilenem scratch (KS1) */
#define g2 ks_r0_log_g2   /* [400] ve sdilenem scratch (KS1) */
#define d ks_r0_log_d   /* [700] ve sdilenem scratch (KS1) */
#define d2 ks_r0_log_d2   /* [720] ve sdilenem scratch (KS1) */
static void r0_log(uint32_t now)   /* 1 radek po klipu 1x1 (rl_task, mimo REC a po STOPPED, fio_ok) */
{
    /* b[1024]: KS1 */ uint32_t t[16]; r0_tc_copy(t);   /* FX276: 720 → 900 (+ cerna BMP); FX299: 1024 (+ predano a1c) */
    const uint32_t tn = t[4];
    int n = snprintf(b, sizeof(b), "t=%d R0 REC 1x1 %s: klip %d | x5_act %d preset %d | zaznam %dx%d | a1 pred REC %d cekani %d ms nedobehl %d | STOP x5 %d ch4 bezi %d inv %d radky %d..%d (RAW %d) plny %d / -3..31 %d / -32..255 %d / horsi %d",
                     (int)now, LVFIX_BUILD, (int)r0_npre, (int)(r0_mode & 0xFFFFu), (int)(r0_mode >> 16), &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1,
                     (int)r0_was, (int)r0_wait, (int)r0_nto, (int)r0_n, (int)r0_run, (int)r0_inv, r0_rmin == 0xFFFFFFFFu ? -1 : (int)r0_rmin, (int)r0_rmax, (int)raw_info.height,
                     (int)r0_b[0], (int)r0_b[1], (int)r0_b[2], (int)r0_b[3]);
    if (n < (int)sizeof(b) - 80) n += snprintf(b + n, sizeof(b) - n, " | X5W1 skip %d wr %d rec %d", &crop_x5w_skip ? crop_x5w_skip : -1,
                                            &crop_x5w_wr ? crop_x5w_wr : -1, &crop_x5w_recn ? crop_x5w_recn : -1);   /* FX467 crop_rec paka L3 (weak) */
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | slurp po STOP n %d %d..%d us pozde %d ch4 bezi %d | T_c klip n %d prum %d min %d max %d nad 41,7 ms %d | prum %d kB | snimku %d buffer_full %d chyb %d | T_c menu n %d posl %d min %d max %d vynech a1 %d | hold to %d | FX276 cerna BMP bez nahledu %d (kresleni %d, znovu %d, paka %d, FX299 predano a1c %d) | R4b1 v2 fiktivni RD: arm %d give %d hpbad %d | komprese cekala n %d prum %d max %d us bez cekani %d termin %d\n",
                  (int)r0_sln, r0_slmin == 0xFFFFFFFFu ? -1 : (int)r0_slmin, (int)r0_slmax, (int)r0_sllate, (int)r0_slb,
                  (int)tn, tn ? (int)(t[5] / tn) : 0, (int)t[6], (int)t[7], (int)t[8], tn ? (int)(t[9] / tn) : 0, (int)t[11], (int)t[12], (int)t[14],
                  (int)t[0], (int)t[1], (int)t[2], (int)t[3], (int)t[10], (int)r0_nhto, (int)r0_npcur, (int)r0_blk_n, (int)r0_blk_re, (int)r0_npblk, (int)r0_hand,
                  (int)r4b_arm, (int)r4b_give, (int)r4b_hpbad, (int)r4b_n, r4b_n ? (int)(r4b_sum / r4b_n) : 0, (int)r4b_max, (int)r4b_nw, (int)r4b_to);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) { r0_nfail++; return; }   /* RS1: driv tise ztraceno */
    r0_nlog++; FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
    {   /* c[640]: KS1 */ uint32_t a[16]; for (int q = 0; q < 16; q++) a[q] = (&mlvl_a38[0] != 0) ? mlvl_a38[q] : 0u;   /* FX232: R5 + R5-0 (1. neshoda VIDF) */
        int m = snprintf(c, sizeof(c), "  R5 O4 za REC: on %d keep pri PREPARING %d | engio za REC %d | TTL bezi pri STOP %d ⇒ snimek bez a1 %d, rollback bez C0F37/08 %d (paka %d) | DSUNPACK stop po RD %d (paka %d) | ch4 cekani pred slurpem n %d prum %d max %d us timeout %d | RD cekal na slurp %d (paka %d) na TTL %d (max STOP+%d us) vynechan TTL %d buffer %d roztrzen %d (bez TTL %d) | REC rezim STOPu %d cekani %d ms (to %d) | T_c odhad %d us termin STOP+%d us | rezervace %d, komprese pustena RD %d / terminem %d | zdroj RD cil slurpu %d bez %d | ch4 bezel pri RD (bez abortu) %d V1 %d | kopie 0x1D/0x21 %d busy %d zamek %d | A3803 neshod %d: slot %d ptr %x size %d st %d fn %d hdr fn %d bs %d fc %d t %d | sous %x %d / %x %d | fs %x %x\n",
                     1, (int)(r5_res ? 1 : 0), (int)r5_eng, (int)r5_ttlstop, (int)r5_lskip, (int)r5_rbskip, 1, (int)r5_xoffn, 1, (int)r5_c4w, r5_c4w ? (int)(r5_c4wsum / r5_c4w) : 0, (int)r5_c4wmax, (int)r5_c4wto, 0, 0, (int)r5_tw, (int)r5_twmax, (int)r5_rdskip, (int)r5_bufskip, (int)r5_tear, (int)r5_tear_st, (int)r5_rmstops, (int)r0_wait, (int)r5_twait, (int)r5_tc, (int)r5_dl, (int)r5_res, (int)r5_rdgive, (int)r5_dlgive, (int)r5_srcn, (int)r5_srcno,
                     (int)r5_ch4, (int)r5_v1, (int)r5cp_n, (int)r5cp_busy, (int)r5cp_lkfail,
                     (int)a[0], (int)a[1], (unsigned)a[2], (int)a[3], (int)a[4], (int)a[5], (int)a[6], (int)a[7], (int)a[8], (int)a[9], (unsigned)a[10], (int)a[11], (unsigned)a[12], (int)a[13], (unsigned)a[14], (unsigned)a[15]);
        if (m > (int)sizeof(c) - 1) m = (int)sizeof(c) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, c, (size_t)m); FIO_CloseFile(f); } }
    {   /* g[360]: KS1 */   /* FX320 */
        int m = snprintf(g, sizeof(g), "  FX320 HEAD1 7050 %x (crop akt %d) | TTL pri STOP %d po 64 sn. %d %d %d %d | termin pri RD: odklad max %d ms, pusteno koncem RD %d / STOPem %d, vynuceno %d | TTL start − konec RD n %d prum %d0 max %d0 us, > 1 ms %d\n",
                         (unsigned)shamem_read(0xC0F07050u), &crop_h1_cur ? crop_h1_cur : -1, (int)r5_ttlstop, (int)r5_ttlq[0], (int)r5_ttlq[1], (int)r5_ttlq[2], (int)r5_ttlq[3],
                         (int)r5_dlremax, (int)r5_dlrd, (int)r5_dlstop, (int)r5_dlforce, (int)r5_gn, r5_gn ? (int)(r5_gs / r5_gn) : 0, (int)r5_gmax, (int)r5_g1);
        if (m > (int)sizeof(g) - 1) m = (int)sizeof(g) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, g, (size_t)m); FIO_CloseFile(f); } }
    {   /* p[420]: KS1 */   /* FX321 */
        uint32_t q[6], l[4]; for (int k = 0; k < 6; k++) q[k] = 0u; for (int k = 0; k < 4; k++) l[k] = (&mlvl_cpk[0] != 0) ? mlvl_cpk[3 + k] : 0u;   /* UK8 C4: mlvl_lag (mlv_lite FX321) odstranen v UK6 ⇒ 0 (format radku beze zmeny) */
        int m = snprintf(p, sizeof(p), "  FX321 klip ES2 %d (zvyseni %d prio %x): dotazu %d, zvyseno %d vraceno %d chyb %d (ret %d) run_prio %x -> %x | TTL pri STOP: HW hotovo %d (max %d us pred STOP) / HW bezi %d, z toho do latche hotovo %d / bezi %d | konec SW − HW n %d prum %d max %d us, > 1 ms %d\n",
                         (int)(es2_act ? es2_clip : 0u), (int)es2_act, R5_CPRIO, (int)r5_cpbn, (int)q[0], (int)q[1], (int)q[2], (int)q[3], (unsigned)q[4], (unsigned)q[5],
                         (int)r5_hws, (int)r5_hwsmax, (int)r5_hwr, (int)r5_hwl, (int)r5_hwlr, (int)l[0], l[0] ? (int)(l[1] / l[0]) : 0, (int)l[2], (int)l[3]);   /* 19 konverzi = 19 argumentu */
        if (m > (int)sizeof(p) - 1) m = (int)sizeof(p) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, p, (size_t)m); FIO_CloseFile(f); } }
    if (&mlvl_cpk[0] != 0) {   /* fs5[200]: KS1 */   /* FS5: ocas komprese nad Evf ve Full ostrem (kumulativne od zapnuti) */
        int m = snprintf(fs5, sizeof(fs5), "  FS5 ocas komprese: r5_cpt %d klip %d | hook bez navratu %d, komprese s keep %d, run_prio zvysena po kompresi %d\n",
                         1, (&lvfix_ttl_keep ? 1 : 0), (int)mlvl_cpk[0], (int)mlvl_cpk[2], (int)mlvl_cpk[1]);   /* UK14: paka r5_cpt = konstanta 1 (format beze zmeny) */
        if (m > (int)sizeof(fs5) - 1) m = (int)sizeof(fs5) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, fs5, (size_t)m); FIO_CloseFile(f); } }
    if (&r5_ltdc[0] != 0) {   /* fs6[420]: KS1 */   /* FS6: rozhodnuti a1 v latchi ve Full ostrem (klip) */
        const volatile uint32_t *c = r5_ltdc;
        const uint32_t pk = c[15] | (((r0_mode & 0xFFFFu) == 1643u && &mlvl_rx && &mlvl_ry && mlvl_rx == 3264 && mlvl_ry == 1836) ? 2u : 0u);   /* UK14: bit „K5 16:9“ (Full ostry) z R0 (driv lvfix fsk) */
        int m = snprintf(fs6, sizeof(fs6), "  FS6 a1 v latchi: r5_ltd %d FS7 r5_fsa %d klip: politika %d K5_16:9 %d brana %d ES2 %d FS5 %d FS6 %d | odlozeno ve STOP %d: a1 v latchi %d, bez a1 (TTL bezi) %d, rezervace uvolnena %d | SW konec po STOP max %d us, kose 0,5/1/1,5/2/>2 ms %d %d %d %d %d | latch max %d us | posl. a1 sn. %d SW %d us, posl. bez a1 sn. %d latch %d us\n",
                         1, 1, (int)(pk & 1u), (int)((pk >> 1) & 1u), (int)((pk >> 2) & 1u), (int)((pk >> 3) & 1u), (int)((pk >> 4) & 1u), (int)((pk >> 5) & 1u), (int)c[0], (int)c[1], (int)c[2], (int)c[3], (int)c[4], (int)c[5], (int)c[6], (int)c[7], (int)c[8], (int)c[9], (int)c[10],
                         (int)c[11], (int)c[12], (int)c[13], (int)c[14]);   /* 23 konverzi = 23 argumentu; UK14: paky r5_ltd, r5_fsa = konstanty 1 */
        if (m > (int)sizeof(fs6) - 1) m = (int)sizeof(fs6) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, fs6, (size_t)m); FIO_CloseFile(f); } }
    {   /* kc1[1024]: KS1 */   /* FX633 KC1 + K-B (klip; FX634: 53 konverzi = 53 argumentu); UK17: K-B paka + PREPARING = konstanty 1 (kb_on/kb_onp pryc, format beze zmeny) */
        int m = snprintf(kc1, sizeof(kc1), "  KC1 klip sada %d: K-B paka %d (PREPARING %d) ozbrojeno %d | rozhodnuti %d keep %d drop %d bez odhadu %d, readback 2. volani %d, mlv_lite hook bez navratu +%d | rezerva min %d posl %d us, HW posl %d us, priprava tc0->TTL_Start prum %d max %d us | DeadLine %d, neuplne s DL %d bez DL %d bez kopie %d (ES2b %d CB1 %d) | komprese %d c>0 %d (TTL pri STOP %d) nezmereno %d c max %d us | kose c (<-2, -2..+1 po 0,25, >=1 ms) %d %d %d %d %d %d %d %d %d %d %d %d %d %d | H n %d max %d us kose (<3,5, 3,5..5 po 0,25, >=5 ms) %d %d %d %d %d %d %d %d | RD n %d prum %d max %d us\n",
                         (int)(r0_mode & 0xFFFFu), 1, 1, (int)kb_arm, (int)kb_c[0], (int)kb_c[1], (int)kb_c[2], (int)kb_c[3], (int)kb_c[4], (&mlvl_cpk[0] != 0) ? (int)(mlvl_cpk[0] - kb_cpk0) : -1, (int)kb_mmin, (int)kb_mlast, (int)kb_c[5], kb_c[0] ? (int)(kb_c[6] / kb_c[0]) : 0, (int)kb_c[7], (int)kc_c[0], (int)kc_c[1], (int)kc_c[2], (int)kc_c[3], (int)es2_ab_n, (int)cb1_ab, (int)kc_c[4], (int)kc_c[5], (int)r5_ttlstop, (int)kc_c[6], (int)kc_cmax, (int)kc_ch[0], (int)kc_ch[1], (int)kc_ch[2], (int)kc_ch[3], (int)kc_ch[4], (int)kc_ch[5], (int)kc_ch[6], (int)kc_ch[7], (int)kc_ch[8], (int)kc_ch[9], (int)kc_ch[10], (int)kc_ch[11], (int)kc_ch[12], (int)kc_ch[13], (int)g1_hn, (int)g1_hmax, (int)kc_hh[0], (int)kc_hh[1], (int)kc_hh[2], (int)kc_hh[3], (int)kc_hh[4], (int)kc_hh[5], (int)kc_hh[6], (int)kc_hh[7], (int)kc_c[7], kc_c[7] ? (int)(kc_c[8] / kc_c[7]) : 0, (int)kc_c[9]);
        if (m > (int)sizeof(kc1) - 1) m = (int)sizeof(kc1) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, kc1, (size_t)m); FIO_CloseFile(f); } }
    if (rb_sg[0] || rb_ehk[12] || rb_nn[0]) {   /* rb1[1500]: KS1 */   /* RB1 (15.11.): recon rozpoctu snimku za klip (popis u rb_sg v lvfix) */
        const volatile uint32_t *g = rb_sg; const uint32_t n0 = g[0] ? g[0] : 1u, nk = g[8] ? g[8] : 1u, nd = g[15] ? g[15] : 1u, nr = (g[0] > g[25]) ? g[0] - g[25] : 1u, nb = g[25] ? g[25] : 1u;
        int m = snprintf(rb1, sizeof(rb1), "  RB1 klip sada %d: seg_on %d zmereno %d W %d | priprava A tc0->po Prepare prum %d max %d, B nase prum %d max %d, C TTL_Start prum %d max %d | priprava (tc0->po Start) s RD n %d prum %d, bez RD n %d prum %d"
                         " | dle startu po STOP (<5 / 5-6,5 / 6,5-7,5 / >7,5 ms) n %d %d %d %d prum %d %d %d %d"
                         " | ocas nad Evf n %d: D CBR->probuzeni prum %d max %d, E TTL_Stop prum %d max %d, F TTL_Finish prum %d max %d | pod Evf n %d: D %d E %d F prum %d max %d | HW prum %d min %d max %d us | nekonzist %d nezmereno %d\n",
                         (int)(r0_mode & 0xFFFFu), (&lossless_seg_on != 0) ? (int)lossless_seg_on : -1, (int)g[0], (int)g[1], (int)(g[2] / n0), (int)g[3], (int)(g[4] / n0), (int)g[5], (int)(g[6] / n0), (int)g[7],
                         (int)(g[0] - g[25]), (int)(g[27] / nr), (int)g[25], (int)(g[26] / nb),
                         (int)g[28], (int)g[30], (int)g[32], (int)g[34], g[28] ? (int)(g[29] / g[28]) : 0, g[30] ? (int)(g[31] / g[30]) : 0, g[32] ? (int)(g[33] / g[32]) : 0, g[34] ? (int)(g[35] / g[34]) : 0,
                         (int)g[8], (int)(g[9] / nk), (int)g[10], (int)(g[11] / nk), (int)g[12], (int)(g[13] / nk), (int)g[14], (int)g[15], (int)(g[16] / nd), (int)(g[17] / nd), (int)(g[18] / nd), (int)g[19],
                         (int)(g[20] / n0), g[21] == 0xFFFFFFFFu ? -1 : (int)g[21], (int)g[22], (int)g[23], (int)g[24]);   /* 39 konverzi = 39 argumentu */
        if (m > (int)sizeof(rb1) - 1) m = (int)sizeof(rb1) - 1;
        { const volatile uint32_t *h = rb_ehk; const uint32_t np = rb_pk[2] ? rb_pk[2] : 1u, ne = rb_e2[0] ? rb_e2[0] : 1u, nn = rb_nn[0] ? rb_nn[0] : 1u;
          m += snprintf(rb1 + m, sizeof(rb1) - m, "  RB1b E = SW konec - ISR ch4 dalsiho (kose <-1, -1..+1,5 po 0,25, >=1,5 ms) %d %d %d %d %d %d %d %d %d %d %d %d neplatne %d max %d us"
                        " | pk START list - st n %d (ROM %d obsah %d) prum %d max %d us | eh e2_hook n %d prum %d max %d us | STOP->START engio prum %d max %d, listu prum %d max %d (n %d)"
                        " | st dle zapisu pri STOP (zadny / CF / SD / oba) n %d %d %d %d prum %d %d %d %d us\n",
                        (int)h[0], (int)h[1], (int)h[2], (int)h[3], (int)h[4], (int)h[5], (int)h[6], (int)h[7], (int)h[8], (int)h[9], (int)h[10], (int)h[11], (int)h[12], (int)rb_emax,
                        (int)rb_pk[2], (int)rb_pk[0], (int)rb_pk[1], (int)(rb_pk[3] * 10u / np), (int)(rb_pk[4] * 10u),
                        (int)rb_e2[0], (int)(rb_e2[1] / ne), (int)rb_e2[2], (int)(rb_nn[1] / nn), (int)rb_nn[2], (int)(rb_nn[3] / nn), (int)rb_nn[4], (int)rb_nn[0],
                        (int)rb_wst[0], (int)rb_wst[2], (int)rb_wst[4], (int)rb_wst[6], rb_wst[0] ? (int)(rb_wst[1] * 10u / rb_wst[0]) : 0, rb_wst[2] ? (int)(rb_wst[3] * 10u / rb_wst[2]) : 0,
                        rb_wst[4] ? (int)(rb_wst[5] * 10u / rb_wst[4]) : 0, rb_wst[6] ? (int)(rb_wst[7] * 10u / rb_wst[6]) : 0); }   /* 14 + 5 + 3 + 5 + 8 = 35 konverzi = 35 argumentu (UK16: DMR pryc) */
        if (m > (int)sizeof(rb1) - 1) m = (int)sizeof(rb1) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, rb1, (size_t)m); FIO_CloseFile(f); } }
    {   /* kd[200]: KS1 */   /* K-D1 (15.11.): predfiltr engio za REC — paka, readback, citace klipu */
        const uint32_t nf = kd1_c[0] ? kd1_c[0] : 1u;
        int m = snprintf(kd, sizeof(kd), "  KD1 klip sada %d: paka kd1_on %d ozbrojeno %d | snimku s predfiltrem %d, preskoceno %d (%d/sn), propusteno %d (%d/sn)\n",
                         (int)(r0_mode & 0xFFFFu), 1, (int)kd1_c[3], (int)kd1_c[0], (int)kd1_c[1], (int)(kd1_c[1] / nf), (int)kd1_c[2], (int)(kd1_c[2] / nf));   /* 8 konverzi = 8 argumentu; UK17: paka kd1_on = konstanta 1 (format beze zmeny) */
        if (m > (int)sizeof(kd) - 1) m = (int)sizeof(kd) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, kd, (size_t)m); FIO_CloseFile(f); } }
    if (&mlvl_bst[0] != 0) {   /* bf1[720]: KS1 */   /* BUF1: rozvrzeni slotu mlv_lite + stav bufferu pri konci klipu (C = v bufferu pri buffer_full) */
        uint32_t s[25]; for (int k = 0; k < 25; k++) s[k] = mlvl_bst[k];
        int m = snprintf(bf1, sizeof(bf1), "  BUF1 rozvrzeni: paka %d (readback %d) hacks small %d more %d | klip od zapnuti %d BUF1 %d | slotu %d = %d KiB, ocasy vyuzite %d / nevyuzite %d KiB | chunku %d KiB: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d"
                         " | pri konci REC: ve fronte %d sn., v bufferu %d KiB | min volnych slotu %d | max zapis CF %d / SD %d ms | max snimek %d B | zapisu > 32 MiB %d, skupin ukoncenych stropem %d | max_frame_size %d B\n",
                         1, (int)(s[1] & 0xFFu), (int)((s[1] >> 8) & 0xFFu), (int)((s[1] >> 16) & 0xFFu), (int)s[2], (int)s[0],
                         (int)s[3], (int)s[4], (int)s[5], (int)s[6], (int)s[7],
                         (int)(s[8] & 0xFFFFu), (int)(s[8] >> 16), (int)(s[9] & 0xFFFFu), (int)(s[9] >> 16), (int)(s[10] & 0xFFFFu), (int)(s[10] >> 16), (int)(s[11] & 0xFFFFu), (int)(s[11] >> 16),
                         (int)(s[12] & 0xFFFFu), (int)(s[12] >> 16), (int)(s[13] & 0xFFFFu), (int)(s[13] >> 16), (int)(s[14] & 0xFFFFu), (int)(s[14] >> 16), (int)(s[15] & 0xFFFFu), (int)(s[15] >> 16),
                         (int)s[16], (int)s[17], s[18] == 0xFFFFFFFFu ? -1 : (int)s[18], (int)s[19], (int)s[20], (int)s[21], (int)s[22], (int)s[23], (int)s[24]);   /* 6 + 5 + 16 + 9 = 36 konverzi = 36 argumentu; UK14: paka mlvl_buf1 = konstanta 1 */
        if (m > (int)sizeof(bf1) - 1) m = (int)sizeof(bf1) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, bf1, (size_t)m); FIO_CloseFile(f); } }
    {   /* tmb[900]: KS1 */   /* FX446 TTLM */
        int m = snprintf(tmb, sizeof(tmb), "  FX446 TTLM 1x3: snimku %d | dalsi STOP behem TTL: ne %d (chyb %d), ano %d (chyb %d) | STOP listu s bezicim TTL %d\n"
                         "  FX446 hist start TTL-STOP po 2 ms: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n"
                         "  FX446 hist delka TTL po 2 ms: %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
                         (int)tm_all, (int)(tm_tab[0][0] + tm_tab[0][1]), (int)tm_tab[0][1], (int)(tm_tab[1][0] + tm_tab[1][1]), (int)tm_tab[1][1], (int)tm_run,
                         (int)tm_hs[0], (int)tm_hs[1], (int)tm_hs[2], (int)tm_hs[3], (int)tm_hs[4], (int)tm_hs[5], (int)tm_hs[6], (int)tm_hs[7], (int)tm_hs[8], (int)tm_hs[9], (int)tm_hs[10], (int)tm_hs[11], (int)tm_hs[12], (int)tm_hs[13], (int)tm_hs[14], (int)tm_hs[15], (int)tm_hs[16], (int)tm_hs[17], (int)tm_hs[18], (int)tm_hs[19], (int)tm_hs[20], (int)tm_hs[21], (int)tm_hs[22], (int)tm_hs[23],
                         (int)tm_hd[0], (int)tm_hd[1], (int)tm_hd[2], (int)tm_hd[3], (int)tm_hd[4], (int)tm_hd[5], (int)tm_hd[6], (int)tm_hd[7], (int)tm_hd[8], (int)tm_hd[9], (int)tm_hd[10], (int)tm_hd[11], (int)tm_hd[12], (int)tm_hd[13], (int)tm_hd[14], (int)tm_hd[15], (int)tm_hd[16], (int)tm_hd[17], (int)tm_hd[18], (int)tm_hd[19], (int)tm_hd[20], (int)tm_hd[21], (int)tm_hd[22], (int)tm_hd[23]);   /* 6 + 24 + 24 = 54 konverzi = 54 argumentu */
        if (m > (int)sizeof(tmb) - 1) m = (int)sizeof(tmb) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, tmb, (size_t)m); FIO_CloseFile(f); } }
    for (uint32_t i = 0; i < tm_evn && i < 8u; i++) {   /* FX446: prvnich 8 chyb komprese v 1x3 */
        /* tme[140]: KS1 */
        int m = snprintf(tme, sizeof(tme), "  FX446 chyba #%d: start %d us po STOP, delka %d us, dalsi STOP behem TTL %d (pocet %d), sz %d, snimek %d\n", (int)i, (int)tm_ev[i][0], (int)tm_ev[i][1], (int)tm_ev[i][2], (int)tm_ev[i][4], (int)tm_ev[i][3], (int)tm_ev[i][5]);   /* 7 konverzi = 7 argumentu */
        if (m > (int)sizeof(tme) - 1) m = (int)sizeof(tme) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, tme, (size_t)m); FIO_CloseFile(f); } }
    {   /* h2[1100]: KS1 */   /* FX322; FX325 */
        int m = snprintf(h2, sizeof(h2), "  FX322 HW brana (klip ES2 %d, zapnuto %d): propusteno %d (stop vstupu komprese %d) | RD v propustenem: dobehl %d, > 6 ms %d, bezi ve STOP %d | TTL_Stop behem RD %d / po RD %d | RD po terminu %d, zaseknuty zrusen %d, vzorky:",
                         (int)(es2_act ? es2_clip : 0u), 0, 0, 0, 0, 0, 0, 0, 0, (int)r5h_n, (int)r5_rdstkn);   /* 11 konverzi = 11 argumentu; UK14: HW brana odstranena ⇒ jeji pole 0 (format pro vyhodnocovace) */
        for (uint32_t k = 0; k < r5h_k && k < R5H_N && m < (int)sizeof(h2) - 1; k++)
            m += snprintf(h2 + m, sizeof(h2) - m, " [sn %d rd %d us la %d st %d 3C %d zdroj %x posun termin %d konec %d bezi %d zrusen %d ch13 %d ch14 %d ch4 %d zapis %d cil %x]", (int)r5h[k][11], (int)r5h[k][0], (int)r5h[k][1], (int)r5h[k][2], (int)r5h[k][3], (unsigned)r5h[k][10], (int)r5h[k][4], (int)r5h[k][5], (int)r5h[k][6], (int)r5h[k][7], (int)r5h[k][8], (int)r5h[k][9], (int)r5h[k][12], (int)r5h[k][13], (unsigned)r5h[k][14]);   /* 15 konverzi = 15 argumentu */
        if (m < (int)sizeof(h2) - 1) m += snprintf(h2 + m, sizeof(h2) - m, " | zdroje RD %x %d, %x %d, %x %d, %x %d, jine %d", (unsigned)r5s_a[0], (int)r5s_c[0], (unsigned)r5s_a[1], (int)r5s_c[1], (unsigned)r5s_a[2], (int)r5s_c[2], (unsigned)r5s_a[3], (int)r5s_c[3], (int)r5s_x);   /* 9 konverzi = 9 argumentu */
        if (m < (int)sizeof(h2) - 1) m += snprintf(h2 + m, sizeof(h2) - m, "\n");
        if (m > (int)sizeof(h2) - 1) m = (int)sizeof(h2) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, h2, (size_t)m); FIO_CloseFile(f); } }
    if (es2_act) {   /* h3[300]: KS1 */   /* FX326 */
        int m = snprintf(h3, sizeof(h3), "  FX326 neuplne %d, z toho RD predchoziho intervalu >= 4,8 ms po ISR %d | RD >= 4,8 ms celkem %d (max %d us):", (int)es2_pc_n, (int)es2_pc_late, (int)g1_rd48, (int)g1_rdmax);   /* 4 konverze = 4 argumenty */
        for (uint32_t k = 0; k < es2_pc_n && k < 4u && m < (int)sizeof(h3) - 1; k++)
            m += snprintf(h3 + m, sizeof(h3) - m, " [sn %d hw %d st %d brana %d fl %x]", (int)es2_pc[k][0], (int)es2_pc[k][1], (int)es2_pc[k][2], (int)es2_pc[k][3], (unsigned)es2_pc[k][4]);   /* 5 konverzi = 5 argumentu */
        if (m < (int)sizeof(h3) - 1) m += snprintf(h3 + m, sizeof(h3) - m, "\n");
        if (m > (int)sizeof(h3) - 1) m = (int)sizeof(h3) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, h3, (size_t)m); FIO_CloseFile(f); } }
    {   /* e[380]: KS1 */   /* FX246 ES; FX272 abort ch4 */
        int m = snprintf(e, sizeof(e), "  ES early slurp: paka %d brana %d ret %d site %x | zbrojeno ve STOP %d (%d..%d us po STOP), ch4 jeste bezel %d | slurp ML preskocen %d, z toho proud uz tekl %d | ztraceno %d, jiny cil %d (abort %d) | termin min %d us | FX272 ch4 abort po cekani %d nezabral %d (paka %d) | CB1 ch4 ve STOP bezel %d, abort %d nezabral %d dotekl %d\n",
                     1, (int)es_ok, es_ret, (unsigned)es_site, (int)es_arm, (int)es_tmin, (int)es_tmax, (int)es_busy, (int)es_skip, (int)es_flow, (int)es_lost, (int)es_mis, (int)es_mab, (int)R5_DLMIN, (int)r5_c4abn, (int)r5_c4abf, 1, (int)cb1_n, (int)cb1_ab, (int)cb1_f, (int)cb1_mv);
        if (m > (int)sizeof(e) - 1) m = (int)sizeof(e) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, e, (size_t)m); FIO_CloseFile(f); } }
    if (&mlvl_wr[0] != 0) {   /* w4[520]: KS1 */   /* FX310: 300 nestacilo (FX309 usekly konec radku) */   /* FX304: zapis na karty za klip (mlv_lite vlakno 0 CF, 1 SD) — rychlost ve FIO_WriteFile a cas mimo zapis */
        uint32_t q[8]; for (int k = 0; k < 8; k++) q[k] = mlvl_wr[k];
        int m = snprintf(w4, sizeof(w4), "  FX304 zapis CF %d kB %d ms (MB/s x10 %d) mimo %d ms n %d | SD %d kB %d ms (MB/s x10 %d) mimo %d ms n %d | x5_act %d | FX308 prisunuto CAPTURING %d (paka %d) | FX309 keep maska %x (100 keep 1 np 2 r5 4 a1 8 sada 10 x5 20 o4 40 x5a1) a1 ON pred %d ms | R0 ztracen %d (maska %x) | TTL odlozen za RD %d vynucen %d\n",
                         (int)q[0], (int)q[1], q[1] ? (int)((q[0] >> 10) * 10000u / q[1]) : 0, (int)q[2], (int)q[3], (int)q[4], (int)q[5], q[5] ? (int)((q[4] >> 10) * 10000u / q[5]) : 0, (int)q[6], (int)q[7], (int)x5_act(),
                         &mlvl_linkcap_n ? (int)mlvl_linkcap_n : -1, &mlvl_linkcap ? (int)mlvl_linkcap : -1, (unsigned)r0_keepm, (int)r0_ka1, (int)r0_lost, (unsigned)r0_lostm, (int)r5_dldefer, (int)r5_dlforce);
        if (m > (int)sizeof(w4) - 1) m = (int)sizeof(w4) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, w4, (size_t)m); FIO_CloseFile(f); } }
    if (&mlvl_sdw[0] != 0) {   /* w5[300]: KS1 */   /* SDW1 (FX541 klip 5: SD 0 kB, bez .M00): ktera cesta mlv_lite vynechala SD — pasivne, kumulativne od zapnuti */
        int m = snprintf(w5, sizeof(w5), "  SDW1 SD zapisovac (od zapnuti): startu se spanning %d | nevytvoren %d (kod %x) | SD soubor nevytvoren %d | hlavicka nezapsana %d | SDR1 Require SD card %d, REC zastaven %d | RV1 zapis SD selhal za REC %d | x5cp uloha nevznikla %d\n",
                         (int)mlvl_sdw[0], (int)mlvl_sdw[1], (unsigned)mlvl_sdw[2], (int)mlvl_sdw[3], (int)mlvl_sdw[4], &sd_require_cfg ? sd_require_cfg() : -1, (int)mlvl_sdw[5],
                         (int)mlvl_sdw[6], &lvfix_x5cp_tfail ? (int)lvfix_x5cp_tfail : -1);
        if (m > (int)sizeof(w5) - 1) m = (int)sizeof(w5) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, w5, (size_t)m); FIO_CloseFile(f); } }
    if (&mlvl_wg[0] != 0) for (int t = 0; t < 2; t++) {   /* w7[300]: KS1 */   /* FX307: zapisy podle poctu snimku ve skupine (n / kB / ms) + duvod konce skupiny */
        uint32_t g[16]; for (int k = 0; k < 16; k++) g[k] = mlvl_wg[16 * t + k];
        int m = snprintf(w7, sizeof(w7), "  FX307 skupiny %s: 1 sn n %d %d kB %d ms | 2 sn n %d %d kB %d ms | 3 sn n %d %d kB %d ms | 4+ sn n %d %d kB %d ms | konec: nepripraven %d nesouvisly %d fronta %d | zkraceno pred pretecenim %d\n",
                         t ? "SD" : "CF", (int)g[0], (int)g[4], (int)g[8], (int)g[1], (int)g[5], (int)g[9], (int)g[2], (int)g[6], (int)g[10], (int)g[3], (int)g[7], (int)g[11], (int)g[12], (int)g[13], (int)g[14], (int)g[15]);
        if (m > (int)sizeof(w7) - 1) m = (int)sizeof(w7) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, w7, (size_t)m); FIO_CloseFile(f); } }
    if (es2_act) {   /* e2[900]: KS1 */   /* FX314P: delsi */   /* FX301 ES2 (zbrojeni ch4 v ISR) + ES2b + interval STOP — jen klip 3.3K 16:9 Full */
        int m = snprintf(e2, sizeof(e2), "  FX301 ES2 zbrojeno v ISR %d (dt %d..%d us vuci STOP, n %d) | pozde %d bez vsync %d ch4 bezel %d bez cile %d | CBR registrace %d | ES2b abort %d nezabral %d dotekalo %d | interval STOP-41708 n %d %d..%d us mimo 300 us %d | FX304 RD pozde vynechan %d (prah %d us) | FX314P ctx %x (+10 %x +30 %x +40 %x) +3C po VD → bez AW7 %d / ale AW7 %d, bez +3C → bez AW7 %d / ok %d, neovereno %d | FX306 klip ES2 %d | neuplny bez nahledu %d | r. 9/10/levyOB cely %d %d %d | neuplne [c4 r9 r10 OB]: %d %d %d %d | %d %d %d %d | %d %d %d %d | %d %d %d %d (n %d)\n",
                         (int)es2_n, (int)es2_dtmin, (int)es2_dtmax, (int)es2_dtn, (int)es2_late, (int)es2_nov, (int)es2_busy, (int)es2_nd0, (int)es2_reg, (int)es2_ab_n, (int)es2_ab_f, (int)es2_ab_mv,
                         (int)es2_ivn, (int)es2_ivmin, (int)es2_ivmax, (int)es2_ivbad, (int)r5_rdlate_n, (int)R5_RDLATE,
                         (unsigned)EVF_CTX, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x10u) : 0u, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x30u) : 0u, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x40u) : 0u, (int)aw_ag, (int)aw_d1, (int)aw_d0, (int)aw_ok, (int)aw_nv,
                         (int)es2_clip, (int)es2_skrd_n, (int)es2_ref[1], (int)es2_ref[2], (int)es2_ref[3],
                         (int)es2_pk[0][0], (int)es2_pk[0][1], (int)es2_pk[0][2], (int)es2_pk[0][3], (int)es2_pk[1][0], (int)es2_pk[1][1], (int)es2_pk[1][2], (int)es2_pk[1][3],
                         (int)es2_pk[2][0], (int)es2_pk[2][1], (int)es2_pk[2][2], (int)es2_pk[2][3], (int)es2_pk[3][0], (int)es2_pk[3][1], (int)es2_pk[3][2], (int)es2_pk[3][3], (int)es2_pk_n);
        if (m > (int)sizeof(e2) - 1) m = (int)sizeof(e2) - 1;
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, e2, (size_t)m); FIO_CloseFile(f); }
        {   /* e3[512]: KS1 */   /* FX316: aw7_dl (casy okna ISR→START awt_* pryc v UK24 ⇒ 0, format beze zmeny); FX317 420 → 512 (radek FX317 ~400) */
            m = snprintf(e3, sizeof(e3), "  FX316 aw7_dl aktivni %d (prah %d0 us) ctx %x (tabulka %x, shod %d) +30 %x +40 %x | vynulovano %d ponechano %d neovereno %d | casy n %d: engio okno prum %d max %d (volani %d) e2_hookA prum %d max %d e2_hook prum %d max %d rollback prum %d max %d v1 prum %d max %d a1p prum %d max %d\n",
                         (int)aw7_act, (int)AW7_HMIN, (unsigned)evf_ctx, (unsigned)EVF_CBRT, (int)evf_ctx_m, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x30u) : 0u, evf_ctx ? (unsigned)MEM(EVF_CTX + 0x40u) : 0u,
                         (int)aw7_clr, (int)aw7_keep, (int)aw7_nv, 0, 0, 0, 0, 0, 0, 0, 0,
                         0, 0, 0, 0, 0, 0);
            if (m > (int)sizeof(e3) - 1) m = (int)sizeof(e3) - 1;
            f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, e3, (size_t)m); FIO_CloseFile(f); }
            m = snprintf(e3, sizeof(e3), "  FX317 bez otisku %d, bez v1_stop %d | H (ISR ch4 -> START hak) n %d >3,5 ms %d >3,7 ms %d >4,0 ms %d max %d us | RD po ISR n %d >4,5 ms %d >4,8 ms %d max %d us | VD (+3C) pred START hakem %d, pred RD %d; RD >4,5 ms s VD pred START %d bez %d | STOP hak R0..R4b prum %d max %d us\n",
                         (int)g1_hashn, (int)g1_v1n,
                         (int)g1_hn, (int)g1_h35, (int)g1_h37, (int)g1_h40, (int)g1_hmax, (int)g1_rdn, (int)g1_rd45, (int)g1_rd48, (int)g1_rdmax,
                         (int)g1_vdst, (int)g1_vdrd, (int)g1_lvd, (int)g1_lnvd, 0, 0);   /* FX317: 17 konverzi = 17 argumentu */
            if (m > (int)sizeof(e3) - 1) m = (int)sizeof(e3) - 1;
            f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, e3, (size_t)m); FIO_CloseFile(f); } } }
    for (uint32_t k = 0; k < r5w_n && k < R5W_N; k++) {   /* FX238 hlidac TTL */
        /* g2[400]: KS1 */ const volatile uint32_t *w = r5w[k];
        const int m = snprintf(g2, sizeof(g2), "  R5W #%d TTL %d bezi %d us | RD19 st %d cteno %d dl %x | WR11 st %d zapsano %d dl %x | +3 ms: cteno %d zapsano %d st %x | stavy %x (1 RD2A 2 ch4 4 1D 8 21 16 ch13 32 ch14) RD2A %d ch4 %d | 08060 %x 37270 %x\n",
                           (int)k, (int)w[12], (int)w[0], (int)w[1], (int)w[2], (unsigned)w[3], (int)w[4], (int)w[5], (unsigned)w[6], (int)w[13], (int)w[14], (unsigned)w[15], (unsigned)w[7], (int)w[8], (int)w[9], (unsigned)w[10], (unsigned)w[11]);
        f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, g2, (size_t)(m > (int)sizeof(g2) - 1 ? (int)sizeof(g2) - 1 : m)); FIO_CloseFile(f); }
    }
    if (r5_trn) {   /* FX234: osa REC — 4 snimky na radek; casy v 0,1 ms po STOP (sl slurp, rd start..konec RD, tt TTL start..konec), c4 radky ch4 pri STOP, fl viz r5t_t */
        /* d[700]: KS1 */ const uint32_t nn = r5_trn < R5_TRN ? r5_trn : R5_TRN;   /* FX312: delsi zaznam; FX314P jeste delsi */
        for (uint32_t j0 = 0; j0 < nn; j0 += 4u) {
            int m = snprintf(d, sizeof(d), "  R5T");
            for (uint32_t j = j0; j < j0 + 4u && j < nn; j++) {
                uint32_t fi = j;
                if (j >= 40u && r5_trn > R5_TRN) { const uint32_t base = r5_trn - 8u; for (uint32_t q = 0; q < 8u; q++) if (40u + ((base + q - 40u) & 7u) == j) { fi = base + q; break; } }
                const r5t_t *e = &r5_tr[j];
                m += snprintf(d + m, sizeof(d) - m, " | #%d sl %d w %d c4 %d rd %d..%d tt %d..%d fl %x r %d hw %d e %d n %d a %d k %d st %d la %d ds %d sd %d x %x", (int)fi, e->sl == 0xFFFFu ? -1 : (int)(e->sl / 10u), (int)e->x, (int)e->c4,
                              e->rg == 0xFFFFu ? -1 : (int)(e->rg / 10u), e->re == 0xFFFFu ? -1 : (int)(e->re / 10u), e->ts == 0xFFFFu ? -1 : (int)(e->ts / 10u), e->te == 0xFFFFu ? -1 : (int)(e->te / 10u), (int)e->fl,
                              e->c4r == 0xFFFFu ? -1 : (int)e->c4r, e->hw == 0xFFFFu ? -1 : (int)(e->hw / 10u), e->c4e == 0xFFFFu ? -1 : (int)e->c4e, (int)e->n7, (int)e->a7, e->kc == 0xFFFFu ? -1 : (int)(e->kc / 10u), (int)e->st, (int)e->la, (int)e->ds, (int)e->sd, (unsigned)e->x3);   /* FX303: r = c4r, hw v 0,1 ms; FX309: e = c4 pri konci RD; FX312: n7, a7, kopie LCD */
                if (m > (int)sizeof(d) - 2) { m = (int)sizeof(d) - 2; break; }
            }
            d[m++] = '\n';
            f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, d, (size_t)m); FIO_CloseFile(f); }
        }
    }
    if (r5_trn && (rb_sg[0] || rb_nn[0] || rb_pk[0] || rb_pk[1])) {   /* RB1: R5U = paralelni zaznam k R5T (tytez #), casy v us (E −99999 = neplatne), rb viz rbu_t */
        /* d2[720]: KS1 */ const uint32_t nn = r5_trn < R5_TRN ? r5_trn : R5_TRN;
        for (uint32_t j0 = 0; j0 < nn; j0 += 4u) {
            int m = snprintf(d2, sizeof(d2), "  R5U");
            for (uint32_t j = j0; j < j0 + 4u && j < nn; j++) {
                uint32_t fi = j;
                if (j >= 40u && r5_trn > R5_TRN) { const uint32_t base = r5_trn - 8u; for (uint32_t q = 0; q < 8u; q++) if (40u + ((base + q - 40u) & 7u) == j) { fi = base + q; break; } }
                const rbu_t *u = &rb_u[j];
                m += snprintf(d2 + m, sizeof(d2) - m, " | #%d tp %d tq %d tl %d E %d pk %d eh %d ne %d nl %d rb %x", (int)fi, (int)u->tp * 10, (int)u->tq * 10, (int)u->tl * 10,
                              u->ee == (int16_t)0x7FFF ? -99999 : (int)u->ee * 10, (int)u->pk * 10, (int)u->eh * 10, (int)u->ne, (int)u->nl, (unsigned)u->rb);   /* 10 konverzi = 10 argumentu */
                if (m > (int)sizeof(d2) - 2) { m = (int)sizeof(d2) - 2; break; }
            }
            d2[m++] = '\n';
            f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, d2, (size_t)m); FIO_CloseFile(f); }
        }
    }
}
#undef b
#undef c
#undef g
#undef p
#undef fs5
#undef fs6
#undef kc1
#undef rb1
#undef kd
#undef bf1
#undef tmb
#undef tme
#undef h2
#undef h3
#undef e
#undef w4
#undef w5
#undef w7
#undef e2
#undef e3
#undef g2
#undef d
#undef d2
#define b ks_r0_log_menu_b   /* [240] ve sdilenem scratch (KS1) */
static void r0_log_menu(uint32_t now)   /* R0A: T_c v pohotovosti (mlv_lite meri pomer v ML menu kazde 2 s) — 1 radek po zavreni menu */
{
    /* b[240]: KS1 */ uint32_t t[16]; r0_tc_copy(t);
    int n = snprintf(b, sizeof(b), "t=%d R0A T_c menu %s: n %d posl %d us min %d max %d | velikost %d B | zaznam %dx%d | vynech a1 %d | x5_act %d preset %d\n",
                     (int)now, LVFIX_BUILD, (int)t[0], (int)t[1], (int)t[2], (int)t[3], (int)t[13], &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, (int)t[10],
                     (int)x5_act(), &crop_preset_index ? crop_preset_index : -1);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    r0_nlog++; FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
#undef b
static uint32_t og2_state(void) { return ((og2_nses & 0xFFFFu) << 16) | ((og2_nfail & 0xFFu) << 8) | (og2_st & 0xFFu); }   /* OG3: pro LVR */
static void lvr_init(void)   /* UK8 C2: kit pri initu lvfix (hooks.init) — buffer LVR jen s kitem */
{
    rl_buf = (char *)fio_malloc(RL_BUF_SZ);   /* PL71 */
}
/* UK8 C2: REC log LVR, R0 / O4 radky — kit (lvdbg) dostava udalosti DIAG_EV; telo = drivejsi kod rl_task / r0_tick / a1a_tick beze zmeny */
static void lvr_ev(int ev, uint32_t now)
{
    static uint32_t t0 = 0, ts = 0;
    const int rec = (ev & LVFIX_EV_F_REC) ? 1 : 0;
    switch (ev & 0xFF) {
    case LVFIX_EV_LVR_START:
        rl_hn = 0; rl_lastrow = 0xFFFFFFFFu; rl_ns = 0;
        fr_n = 0; fr_on = 1;   /* MOD50 */
        he_recn = 0; he_lvseg = he_lvc - he_lv0; he_lv0 = he_lvc;   /* HE1: klip / usek LV od minuleho PREPARING */
        r4_sn = r4_n; for (uint32_t q = 0; q < R4_N; q++) for (uint32_t w = 0; w < R4_W; w++) r4_snap[q][w] = r4_ring[q][w];   /* R40F: kruh LV pred REC (tap START ho za REC nepise) */
        cs_snap(cs0); for (int q = 0; q < PSET_N; q++) ps0[q] = pset_subn[q];   /* MOD63/64 */
        /* PL65: sk_fn nastaven uz pri startu modulu (lvfix_init), gating SK_OK() */
        /* MOD60: HP sonda MOD59 vypnuta (rusi casovani) */
        t0 = now; ts = now; rs1_cap(0, now);   /* FX349 RS1 */
        rl_fps1k = fps_get_current_x1000(); rl_hfr = &crop_mood_hfr ? crop_mood_hfr(0) : -1; rl_cpi = &crop_preset_index ? crop_preset_index : -1;   /* HFR1 (rl_task, ne hak) */
        rl_ab = &crop_mood_hfr ? crop_mood_hfr(2) : 0; rl_h34 = &crop_mood_hfr ? crop_mood_hfr(3) : 0;   /* FPS1: casovace bezicího radku Frame rate (RAM crop_rec) */
        tt_n = 0; tt_on = (rl_cpi == 12 || rl_cpi == 13) ? 1u : 0u;   /* TTL5: jen klip OG3 */
        if (tt_on && &lossless_seg_on != 0) { tt_seg0 = lossless_seg_on; lossless_seg_on = 1; }   /* lvfix ho v PREPARING nastavil (rb_on = 0 mimo 1x1 s nahledem) */
        { uint32_t *q = crop_rec_sio_stats(); sio_ok = q ? 1u : 0u; if (q) for (int k = 0; k < 12; k++) sio0[k] = q[k]; }   /* PL72 */
        rl_capture(); rl_sample(now);
        break;
    case LVFIX_EV_LVR_RECEND:
        rs1_cap(2, now);   /* FX349 RS1 */
        break;
    case LVFIX_EV_LVR_RUN:
        rl_capture();
        if (rec && now - t0 >= 1000u) rs1_cap(1, now);   /* FX349 RS1: REC + 1 s (jednou) */
        if (now - ts >= 1000u) { ts = now; rl_sample(now); }
        break;
    case LVFIX_EV_LVR_END:
        fr_on = 0; rg_run = 0; msleep(20);   /* MOD59: sonda stop */
        if (tt_on) { tt_on = 0; if (&lossless_seg_on != 0) lossless_seg_on = tt_seg0; }   /* TTL5: kruh zmrazit, seg vratit */
        rl_capture(); rl_sample(now);
        { uint32_t *q = crop_rec_sio_stats(); if (q) for (int k = 0; k < 12; k++) sio1[k] = q[k]; }   /* PL72 */
        { rg_t *m = (*lvdbg_lvd->rg); (*lvdbg_lvd->rg) = 0; if (m) free(m); }
        break;
    case LVFIX_EV_LVR_WRITE:
        if (DBG(DBG_RECLOG)) rl_write(t0);
        break;
    case LVFIX_EV_R0LOG:  r0_log(now); break;
    case LVFIX_EV_R0MENU: r0_log_menu(now); break;
    case LVFIX_EV_A1STOP: a1a_log_stop(); break;
    case LVFIX_EV_O4LOG:  o4_log(); break;
    case LVFIX_EV_O4EV:   o4_evlog((uint32_t)ev >> 16); break;
    }
}
static char hf_lb[600];
static void hflat_log(void)
{
    const int n = snprintf(hf_lb, sizeof(hf_lb), "HFLAT4 Hiv H flat %d (0 Off 1 Smooth 2 Flat): seen %d sub %d bad %d chg %d slotu %d | T0 src %x med e/o %d/%d min %d max %d dist %d head %x %x %x %x | T1 src %x med e/o %d/%d min %d max %d dist %d head %x %x %x %x\n",
        &crop_mood_hflat ? crop_mood_hflat() : -1, (int)hf_seen, (int)hf_sub, (int)hf_bad, (int)hf_chg, (int)hf_nsl,
        (unsigned)hf_src[0], (int)hf_med[0][0], (int)hf_med[0][1], (int)hf_min[0], (int)hf_max[0], (int)hf_dist[0], hf_head[0][0], hf_head[0][1], hf_head[0][2], hf_head[0][3],
        (unsigned)hf_src[1], (int)hf_med[1][0], (int)hf_med[1][1], (int)hf_min[1], (int)hf_max[1], (int)hf_dist[1], hf_head[1][0], hf_head[1][1], hf_head[1][2], hf_head[1][3]);
    rl_app(hf_lb, n);
}

static int con_has_text(void)
{
    cs_find(); if (!cs_buf) return 0;
    const volatile char *cb = (const volatile char *)cs_buf;
    for (uint32_t k = 0; k < CS_W * CS_H; k++) if (cb[k] != ' ') return 1;
    return 0;
}
/* CON1 (17.10.): snimek konzole ML (cs_write, MOD48) do ML/LOGS/CONSOLE.TXT — kdyz konzole vyskoci (console_visible 0→1) za 1,5 s (text dopsany)
 * a 1× 20 s po startu, pokud v ni neco je. Max 4 za zapnuti. Jen z rl_task (ten po vypinaci spi), pres fio_append (fio_ok: po vypinaci /
 * za REC / PREPARING nic, snimek se jen odlozi). „Console log to card“ OFF = nic. Jen cteni RAM jadra (adresy z literalu, MOD48).
 * Volba = konfigurace lvdbg (lvdbg.c, klic lvdbg.conlog). */
extern int lvdbg_conlog;
static int con_save(uint32_t now, const char *why)
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/CONSOLE.TXT"); if (!f) return 0;
    char h[160]; int hn = snprintf(h, sizeof(h), "\nt=%d CON1 konzole #%d (%s): %s | visible %d | buf %x idx %x\n",
                                   (int)now, (int)con_n + 1, LVFIX_BUILD, why, console_visible, (unsigned)cs_buf, (unsigned)cs_idx);
    if (hn > (int)sizeof(h) - 1) hn = (int)sizeof(h) - 1;
    FIO_WriteFile(f, h, hn); cs_write(f); FIO_CloseFile(f);
    con_n++; return 1;
}
static void con_step(uint32_t now)   /* rl_task, 10×/s */
{
    if (!lvdbg_conlog || con_n >= 4u || con_fail >= 5u || RECORDING) return;   /* za REC nic (cekajici snimek zustane) */
    int v = console_visible ? 1 : 0;
    if (v && !con_vis0) con_tv = now ? now : 1u;
    con_vis0 = v;
    int k = (con_tv && now - con_tv >= 1500u) ? 1 : (!con_boot && now >= 20000u) ? 2 : (lvdbg_con_req != con_req_done) ? 3 : 0;
    if (k == 2 && !con_has_text()) { con_boot = 1; return; }
    if (!k || !(*lvdbg_lvd->fio_ok)()) return;
    if (!con_save(now, k == 1 ? "konzole vyskocila" : k == 2 ? "20 s po startu" : "REC se nerozbehl (lvtest RECF1)")) { con_fail++; return; }
    if (k == 1) con_tv = 0; else if (k == 2) con_boot = 1; else con_req_done = lvdbg_con_req;
}
static int fx95_konfig(char *b, int n)   /* efektivni konfigurace (procesni pravidlo 4) */
{
    /* FX96 (11.10.): + baterie % / vykon (PROP_BATTERY_REPORT), teplota EFIC raw (PROP_EFIC_TEMP), Auto cleaning (sweep mode 0x26700+0x244: 1 = Enable)
     * — dioda dnes rano ~65 %, odpoledne 1/25 pri stejnem kodu ⇒ podminky prostredi do logu, ne z pameti */
    int r = snprintf(b, n, "FX95 KONFIG | beep canon %d ml %d | raw %d | lvfix %d eeko %d | fbneg %d | preset %s | FX96 bat %d pct perf %d teplota %d C autoclean %d",
                    (int)MEM(0x26878u), beep_enabled, raw_lv_is_enabled(), (int)lvfix_cfg, (int)eekocrop_cfg, (int)MEM(0x32334u + 0x2Cu),
                    get_config_preset_name() ? get_config_preset_name() : "-", GetBatteryLevel(), GetBatteryPerformance(), (int)efic_temp * 60 / 100 - 65, (int)MEM(0x26700u + 0x244u));
    if (r > n - 1) r = n - 1;
    r += uk_cfg(b + r, n - r);   /* UK0 (AUDIT 11.11.: volby LVFIX.CFG a paky v KONFIG chybely) */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | F1 HEAD1 1x3 %d r. (crop_rec, RC3 konstanta) | S9 LAD-OFF nativ, F1b, NAT od apl.", &crop_13_h1 ? crop_13_h1 : -1);
    if (r > n - 1) r = n - 1;
    {   const int pv = &crop_mood_prev ? crop_mood_prev() : -1;
        r += snprintf(b + r, n - r, " | FX348 Bit depth cfg %d (0 = 14 b, 4 = 12 b) Preview 3.3K %d 3.5K %d (2 Half, 3 Full, 4/0 Centre) | HALF1 Half za REC %d OB50 Half %d", &bitdepth_cfg ? bitdepth_cfg : -1, pv < 0 ? -1 : pv & 0xFF, pv < 0 ? -1 : (pv >> 8) & 0xFF, 1, &crop_x5_h169 ? crop_x5_h169 : -1);
        if (r > n - 1) r = n - 1;
        r += snprintf(b + r, n - r, " | HL1 Half-lean %d vypnuto %d (38024 %x RD %d B +%d B okno x %d..%d)", (int)!hl_off, (int)hl_off, (unsigned)HL_W, (int)HL_RL, (int)HL_C, (int)HL_X1, (int)HL_X1 + 519); }
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | X0 UHD/4K/3K vys. czw %d req %d (0 3.5K 1 UHD 2 4K 3 3K) IN-A+okno %d hak %d sonda X0 1", &crop_czw ? crop_czw : -1, &crop_czw_req ? crop_czw_req : -1, &crop_czw_ina ? (int)crop_czw_ina : -1, -1);
    if (r > n - 1) r = n - 1;
    {   const int ab = &crop_mood_hfr ? crop_mood_hfr(2) : 0, h34 = &crop_mood_hfr ? crop_mood_hfr(3) : 0;
        r += snprintf(b + r, n - r, " | FPS1 3x3 Frame rate id %d (0 23.976, 1 39, 2 25) cil %d fps x1000 (0 = Canon) bezi A %d B %d HEAD3 0x%x HEAD4 0x%x (0 = nativ) zachyceni %d SK_MODE 3x3 HFR",
                      &crop_mood_hfr ? crop_mood_hfr(1) : -1, &crop_mood_hfr ? crop_mood_hfr(0) : -1, ab >> 16, ab & 0xFFFF, h34 >> 16, h34 & 0xFFFF, &crop_mood_hfr ? crop_mood_hfr(4) : -1); }
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | "); if (r > n - 1) r = n - 1;
    r += c169_text(b + r, n - r);   /* C169 */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | C169H 3x3 16:9 HDMI cfg %d (0 VYP 1 T0 2 T3) mozno %d vlastnik %d zivy %d (%d) | seen %d sub %d rb %d miss %d bad %d navrat %d | hak HV8 %d selhal %d posun %d bounce %d",
                  c169h_cfg, (int)c169h_can(), (int)c169h_own, (int)c169h_live, (int)c169h_livn, (int)c169h_seen, (int)c169h_sub, (int)c169h_rb, (int)c169h_miss, (int)c169h_bad, (int)c169h_rest,
                  (int)hv8_ret, (int)c169h_hookf, (int)hv8_add, (int)c169h_bn);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | HFLAT1 Hiv H flat %d (0 = Off; Hivshd H tabulky plochou jen za REC 1x3 10/12 b)", &crop_mood_hflat ? crop_mood_hflat() : -1);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | PBLK1 Preview black %d (0 = Off; C0F37AE0/AEC/AF8/B04 = 0x7800 + N za REC 10/12 b)", 8);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | PUSH1 Preview boost -%d EV (0 = Auto, jen nahled 10/12 b za REC)", 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | LEG1 Legacy presets %d (0 = stare menu schovane, 1 = viditelne, 2 = odstraneno LEG2; Crop mood OFF = nativ) crop_preset_index %d", &crop_mood_legacy ? crop_mood_legacy() : -1, &crop_preset_index ? crop_preset_index : -1);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | OG3 Crop mood full-res %d (1 5.8K, 2 5.7K 1.53) cfg %d | fps x1000 %d B %d (hak reg %d) | nahled OG2 pozadavek %d (paka %d)",
                  &crop_mood_og ? crop_mood_og(0) : -1, &crop_mood_og ? crop_mood_og(5) : -1, &crop_mood_og ? crop_mood_og(2) : -1, &crop_mood_og ? crop_mood_og(3) : -1,
                  &crop_mood_og ? crop_mood_og(4) : -1, (int)og2_req(), (int)og2_en);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | OG5 OG2 za REC (konstanta od FX668), 5.8K nahled z RAM (konstanta od UK40), OG5RZ rezerva deadline 2.46 za REC 1,5 ms (konstanta od FX1022)");
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | HDOG nahled z RAM na HDMI paka %d (1 = z RAM na overenem HDMI 1080 = vychozi, 0 = TEST Canon) povoleno %d odmitnuto %d sezeni %d snimku %d",
                  &lvfix_hdog_on ? lvfix_hdog_on : -1, &lvfix_hdog_n[0] ? (int)lvfix_hdog_n[0] : -1, &lvfix_hdog_n[0] ? (int)lvfix_hdog_n[1] : -1,
                  &lvfix_hdog_n[0] ? (int)lvfix_hdog_n[2] : -1, &lvfix_hdog_n[0] ? (int)lvfix_hdog_n[3] : -1);   /* 5 konverzi = 5 argumentu */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | X5HF HDMI 1920 paka %d (0 overene radky, TEST b0 vse 1x1, b1 X0, b2 zadne) ozbr %d odm %d kopii %d akt %d brana %x prevz %d",
                  &lvfix_x5hf_on ? lvfix_x5hf_on : -1, &lvfix_x5hf_n[0] ? (int)lvfix_x5hf_n[0] : -1, &lvfix_x5hf_n[0] ? (int)lvfix_x5hf_n[1] : -1, &lvfix_x5hf_n[0] ? (int)lvfix_x5hf_n[2] : -1,
                  &lvfix_x5hf_n[0] ? (int)lvfix_x5hf_n[6] : -1, &lvfix_x5hf_n[0] ? (unsigned)lvfix_x5hf_n[7] : 0u, &lvfix_x5hf_n[0] ? (int)lvfix_x5hf_n[8] : -1);   /* 7 konverzi = 7 argumentu */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX353 SD overclock %d (1 160 / 2 192 / 3 240 MHz zapis, cteni 96 MHz)", menu_get_value_from_script("Movie", "SD Overclock"));
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | BUF1 paka %d (konstanta 1 = vzdy pri kompresi, UK14; readback init %d) | mlv_lite Small hacks %d More hacks %d (readback 0 0 0 = init mlv_lite jeste neprobehl, plati radek BUF1 klipu)",
                  &mlvl_bst[0] ? 1 : -1, &mlvl_bst[0] ? (int)(mlvl_bst[1] & 0xFFu) : -1, &mlvl_bst[0] ? (int)((mlvl_bst[1] >> 8) & 0xFFu) : -1, &mlvl_bst[0] ? (int)((mlvl_bst[1] >> 16) & 0xFFu) : -1);   /* 4 konverze = 4 argumenty */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX170 a1 automat %d settle %d ms FX295 ceka na RAW %d (FX297 2 = soubezne) FX296 kryt %d FX297 PLAY bez stopu a1 %d RC4 settle 400 konst %d", 1, (int)A1A_SETTLE, 2, (int)a1c_on, (int)a1k_play, 1);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX171 F10 crop_f10 %d (crop_rec %d)", &crop_f10 ? crop_f10 : -1, &crop_f10 ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX172 a1T en %d B0 %d dump %d (sada 1636 %d)", (int)a1t_en, (int)a1t_b0, 0, x5w_find(1636u) ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX173 kopie casna %d", 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX175 cerny start %d", (int)a1t_blank);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX177 x5 indikator ret %d (ROM %x)", &crop_zi_ret ? crop_zi_ret : -1, (unsigned)MEM(0xFF637D74u));
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX178 a1 pod menu %d", 1);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX181 Half sada 1637 %d orez LCD %d", x5w_find(1637u) ? 1 : 0, x5w_find(1637u) ? (int)x5w_find(1637u)->cx : -1);   /* HALF3 */
    if (r > n - 1) r = n - 1;
    {   const x5rc_t *q169 = x5rc_find(1637u, (3264u << 16) | 1836u), *q239 = x5rc_find(1637u, (3264u << 16) | 1366u), *q235 = x5rc_find(1637u, (3264u << 16) | 1388u);   /* HALF5 */
        r += snprintf(b + r, n - r, " | FX183 Half dump %d | HALF5b Half vyska LCD 3.3K 16:9 %d 2.39 %d 2.35 %d (V 135/124, cely vyrez)", 0, q169 ? (int)q169->out : -1, q239 ? (int)q239->out : -1, q235 ? (int)q235->out : -1); }
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX185 O4 sada 1639 %d rd %d dump %d PH0 %d", x5w_find(1639u) ? 1 : 0, (int)o4_rd, 0, 0);
    r += snprintf(b + r, n - r, " | FX239 K5 sada 1643 %d (Preview Full REC, krok RD %d, blok %d r., x5rc %d) LCD V varianta %d (0 kod 9 x2, 1 frakce x2, 2/3 bez kodu 9 V 1:1, 4 V frakce zvetseni krok*720/cw) | Full REC: REC s nahledem podle rozpoctu komprese (FX249 konec RD + T_c ≤ r5_ttlmax) | FX311 K9 sada 1649 %d (krok RD %d, blok %d r., x5rc %d) crop_k9 %d | 2K32 2K 3:2 x5rc K5 %d (LCD 720x480)", x5w_find(1643u) ? 1 : 0, (int)o4p_of(1643u)->st, (int)o4p_of(1643u)->h, (int)(x5rc_find(1643u, (3264u << 16) | 1836u) ? 1 : 0), (int)k5_lcdv,
                  x5w_find(1649u) ? 1 : 0, (int)o4p_of(1649u)->st, (int)o4p_of(1649u)->h, (int)(x5rc_find(1649u, (3264u << 16) | 1836u) ? 1 : 0), &crop_k9 ? crop_k9 : -1, (int)(x5rc_find(1643u, (1920u << 16) | 1280u) ? 1 : 0));
    r += snprintf(b + r, n - r, " | FX242 3.3K Full REC 2.39/2.35 cteni -%d r. (blanking pro slurp) | FX265 16:9 cteni -%d/-%d/-%d r. (3K/2.8K/2.5K, 3.3K plne)", &crop_33k_cut ? (int)crop_33k_cut : -1,
                  &crop_169_cut3k ? (int)crop_169_cut3k : -1, &crop_169_cut28 ? (int)crop_169_cut28 : -1, &crop_169_cut25 ? (int)crop_169_cut25 : -1);
    r += snprintf(b + r, n - r, " | FX243 zaznam na miste nahledu (mlv_lite sy + cut/2) | termin komprese od STOP+%d us", (int)R5_DLB);
    r += snprintf(b + r, n - r, " | FX246 ES early slurp %d (brana %d ret %d site %x, termin min %d us) | FX247 REC s nahledem jen Full REC (1643/1803) | FX249 r5_ttlmax %d us", 1, (int)es_ok, es_ret, (unsigned)es_site, (int)R5_DLMIN, (int)R5_TTLMAX);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX250 HP rychla vetev rov za REC 1x3 %d (FX251 konstanta), PL64 engio za REC hned 1, okno mimo REC po s -> LVR | FX252 CM53 cache adtg mimo REC v 1x3 ON, kapacita 32 (faze logu %d s, crop_rec %d) + rozklad kopie R | FX253 HP casovace s kontrolou navratu %d (FX256: 0x15 bez opakovani, e2_state pred armovanim e11, recon HPTimer maska %x) | FX254 priorita ulohy kopie R %x (pocatecni 1a do 1. sezeni O4; rameno logu kp_lo %x) | FX259 kick po developu %d | FX261 jas za REC: jen pasivni mereni (FX275, zapis 42748 odstranen)", 1, (int)CM_PH_S, &crop_aclive ? 1 : 0, (int)hpk_on, (unsigned)HPT_MASK, (unsigned)kp_hi, (unsigned)kp_lo, (int)pk_on);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | X0F1 Full X0: UHD 1905 %d (blok %d r. krok %d, x5rc %d, lean %x / %d B) 3K 1545 %d (blok %d r., x5rc %d, lean %x / %d B) za REC s nahledem (R5), OB posun %d aplikovano %d | X0F3 Full half UHD 1909 %d (blok %d r. krok %d, x5rc %d) 3K 1549 %d (blok %d r., x5rc %d)",
                  x5w_find(1905u) ? 1 : 0, (int)o4p_of(1905u)->h, (int)o4p_of(1905u)->st, x5rc_find(1905u, (3840u << 16) | 1536u) ? 1 : 0, (unsigned)O4L_WUHD, (int)O4L_RLUHD,
                  x5w_find(1545u) ? 1 : 0, (int)o4p_of(1545u)->h, x5rc_find(1545u, (3072u << 16) | 1920u) ? 1 : 0, (unsigned)O4L_W3K, (int)O4L_RL3K, &crop_x0_top_ap ? CROP_X0_TOP : -1, &crop_x0_top_ap ? crop_x0_top_ap : -1,   /* UK17: OB posun = konstanta (format beze zmeny) */
                  x5w_find(1909u) ? 1 : 0, (int)o4p_of(1909u)->h, (int)o4p_of(1909u)->st, x5rc_find(1909u, (3840u << 16) | 1536u) ? 1 : 0,
                  x5w_find(1549u) ? 1 : 0, (int)o4p_of(1549u)->h, x5rc_find(1549u, (3072u << 16) | 1920u) ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | X0F4 Half X0: UHD 1907 %d (h %d, x5rc %d, RD +%d B) 3K 1547 %d (h %d, x5rc %d, RD +%d B) lean 38024 %x / %d B, okno x1 %d, pojistka hl_off %d",
                  x5w_find(1907u) ? 1 : 0, x5w_find(1907u) ? (int)x5w_find(1907u)->h : -1, x5rc_find(1907u, (3840u << 16) | 1536u) ? 1 : 0, (int)hl_c(1907u),
                  x5w_find(1547u) ? 1 : 0, x5w_find(1547u) ? (int)x5w_find(1547u)->h : -1, x5rc_find(1547u, (3072u << 16) | 1920u) ? 1 : 0, (int)hl_c(1547u), (unsigned)HL_W, (int)HL_RL, (int)HL_X1, (int)hl_off);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | X0F5 4K 2.71: Full 2025 %d (blok %d r. krok %d, x5rc %d, r0 %d) Full half 2029 %d (blok %d r. krok %d, x5rc %d, r0 %d) Half 2027 %d (h %d, x5rc %d, r0 %d, RD +%d B) lean 38024 %x / %d B, A1H n %d, OB posun 4K %d",
                  x5w_find(2025u) ? 1 : 0, (int)o4p_of(2025u)->h, (int)o4p_of(2025u)->st, x5rc_find(2025u, (4096u << 16) | 1510u) ? 1 : 0, x0_r0(2025u),
                  x5w_find(2029u) ? 1 : 0, (int)o4p_of(2029u)->h, (int)o4p_of(2029u)->st, x5rc_find(2029u, (4096u << 16) | 1510u) ? 1 : 0, x0_r0(2029u),
                  x5w_find(2027u) ? 1 : 0, x5w_find(2027u) ? (int)x5w_find(2027u)->h : -1, x5rc_find(2027u, (4096u << 16) | 1510u) ? 1 : 0, x0_r0(2027u), (int)hl_c(2027u),
                  (unsigned)O4L_W4K, (int)O4L_RL4K, (int)A1H_N4K, &crop_x0_top_ap ? CROP_X0_TOP4K : -1);   /* UK17: OB posun 4K = konstanta (format beze zmeny) */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX633 K-C 4K Full 3/4 sada 2031 %d (blok %d r. krok %d, x5rc %d, r0 %d, FACE1 1984x496), 4K Preview Full = 2031 (2025 k uklidu) | K-B FS5 jen pred STOP kb_on %d (TAIL %d REZ %d us, FX634 zaklad tc0) | KC1 celoklipove citace 1 | RB1 recon rozpoctu (kit): R5U + RB1/RB1b (DMR pryc UK16) | K-D1 predfiltr engio za REC kd1_on %d (2 = ABAB po klipech)",
                  x5w_find(2031u) ? 1 : 0, (int)o4p_of(2031u)->h, (int)o4p_of(2031u)->st, x5rc_find(2031u, (4096u << 16) | 1510u) ? 1 : 0, x0_r0(2031u), 1, (int)KB_TAIL, (int)KB_REZ, 1);   /* UK17: kb_on, kd1_on = konstanty 1 (format beze zmeny) */
    r += snprintf(b + r, n - r, " | FX244 3.5K Full REC sada 1803 %d (krok RD %d, blok %d r., lean 38024 %x / %d B, x5rc %d) cteni -%d r. navic (blanking pro slurp)", x5w_find(1803u) ? 1 : 0, (int)o4p_of(1803u)->st, (int)o4p_of(1803u)->h, (unsigned)O4L_W35, (int)O4L_RL35, x5rc_find(1803u, (3520u << 16) | 1472u) ? 1 : 0, &crop_35k_cut ? (int)crop_35k_cut : -1);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX186 pyramida 1639 FIRE %d (A %x B %x)", (int)o4_pyr, (unsigned)pya_A[0], (unsigned)pya_B[0]);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | RC70 (FX706) snimek ch6 + kanaly developu + Fencing 0x24324 + stav LVFACE pri kazdem Add, kruh ch6 64 x 100 ms (i u Fencing uprostred, max 8; jen cteni, kit) | MHC2 lvface pri startu REC = Canon COM_ACT 0xC (konstanta mlv_lite; export %d) | AWS2 suspend AEWB pri startu REC = Canon COM_ACT 0xC (konstanta mlv_lite; export %d) | E2 diag lvfix sm/jy/jas/ek/dsq jen kit mimo REC, prod nikdy",
                  &mlvl_lvf[0] ? 1 : 0, &mlvl_aws_c[0] ? 1 : 0);
    if (r > n - 1) r = n - 1;
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX187 RAW2 %d (mlv_lite export %d, fs0 %x)", (int)raw2_on, &mlvl_fs0 ? 1 : 0, &mlvl_fs0 ? (unsigned)mlvl_fs0 : 0u);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX188 kopie O4 casna (B) | FX190 zaznam vadnych snimku");
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX191 1x1 2K sada 1641 %d, REC blok 1x1 %d", x5w_find(1641u) ? 1 : 0, &crop_cm_norec ? crop_cm_norec : -1);
    if (r > n - 1) r = n - 1;   /* FX195: orez i pred DIS1 */
    r += snprintf(b + r, n - r, " | DIS1 dual ISO lv %d tb %d 3x3 %d seen %d c0 %x", DIS_RD(crop_diso_lv), DIS_RD(crop_diso_tb), DIS_RD(crop_diso_3x3), DIS_RD(crop_diso_seen), (unsigned)DIS_RD(crop_diso_c0));
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX193 presne nahledy: tab %d, crop_rec rec %d, mlv_lite ramovani %d", (int)X5RC_N, &crop_x5_rec_req ? 1 : 0, &mlvl_rx ? 1 : 0);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | P25 Frame rate 25 volba %d aplikovano %d (0 = 23.976, 1 = 1x3 25,000 A384 B2500 cteni 0x8F8 (v1.0 VYP), 3 = 1x1 33K A480 B2000 cteni 1712) zapisu B %d terminy R5 -%d us",
                  &crop_p25_req ? crop_p25_req : -1, &crop_p25 ? crop_p25 : -1, &crop_p25_sub ? (int)crop_p25_sub : -1, (int)p25_dt());
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | 25x deskriptor %s (DEV %d SSLT %d 08184 %d H4 %d H3 %x ch4 %d/%d/%d full %d) te2 %s (export %d, prepnuti %d) 25c orez 2.46 %d/%d %d/%d %d/%d LCD h %d",
                  LM->name, (int)LM->dev_v, (int)lm_sslt(LM), (int)lm_p84(LM), (int)lm_h4(LM), (unsigned)lm_h3(LM), (int)LM->ch4_max, (int)LM->ch4_early, (int)LM->ch4_low, (int)LM->rows_full,
                  lm_te2->name, (int)lvfix_te2m, (int)p25x_te2n,
                  (int)lm_te2->c246_x0, (int)lm_te2->c246_w, (int)lm_te2->c246_hn, (int)lm_te2->c246_hd, (int)lm_te2->c246_vn, (int)lm_te2->c246_vd, (int)te2_lcd_h(lm_te2, 0));
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX194 BPP1: roztec ch4 %d, LD ve FIRE %d (ld_ok %d)", (int)sw_pitch4, (int)ld_fire_on, (int)lvfix_ld_ok);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | %s CON1 konzole log %d", LVFIX_BUILD, (int)lvdbg_conlog);   /* FX199 (+ ID buildu v KONFIG) */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | H0 te2 x1 jen radek LCD (%d,%d) | H1 vnejsi vystup ext %d (surove %d: hdmi %d av %d ML %d) kod %d hout %x", (int)TE2_LCD_I, (int)TE2_LCD_J,
                  (int)lvfix_ext, (int)ho_ext, (int)ho_conn, (int)ho_rca, ext_monitor_hdmi, (int)ho_code, (unsigned)ho_hout);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | H2 HDMI preview volba %d (0 Native 1 Same as LCD 2 Fill width; prevzato %d, HV4 fill %d) radky HDMI (1,0..3) %d",
                  &crop_mood_hdmi2 ? crop_mood_hdmi2() : -1, (int)h2_on, (int)h4_on, (int)h2_n);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | HV8 Fill posun vstupu hak %d @%x (ROM %x) posun %d B | pasy strop %d us lockstep"
                  " | HV9 strop sirky platna %d (posun jen 16:9 %d / 2:1 %d / UHD %d / 25p 16:9 %d px; 2.39 %d, 25p 2.46 %d px inst2 H %d/%d, %d/%d)"
                  " | HB1 boot HDMI kontrola %d reinitu %d mrtvych kontrol %d",
                  (int)hv8_ret, (unsigned)HV8_ADDR, (unsigned)MEM(HV8_ADDR), (int)hv8_add, (int)H8B_US,
                  1770, (int)h8_t[1].W, (int)h8_t[4].W, (int)h8_t[5].W, (int)h8_t[7].W, (int)h3_t[2][0].W, (int)h3_t[6][0].W,
                  (int)h3_t[2][0].hn, (int)h3_t[2][0].hd, (int)h3_t[6][0].hn, (int)h3_t[6][0].hd, (int)bs_hdmi_chk, (int)bs_hdmi_n, (int)bs_hdmi_dead);
    if (r > n - 1) r = n - 1;
    r += x5h_cfg(b + r, n - r);   /* X5HC */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | APO2 Auto power off prop h 1 seen %d last %d zero %d GUI 93 %d", (int)apo_seen, (int)apo_last, (int)apo_zero, (int)apo_93);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | R1 te2 kopie bad %d red %d kopie %x pooly pred %d/7 rb %d/7 diff %d pokusu %d", (int)r1_bad, (int)r1_red, (unsigned)r1_copy, (int)r1_pre, (int)r1_rb, (int)r1_diff, (int)r1_try);
    r += snprintf(b + r, n - r, " | CZ3 3.5K Fast sada 1795 %d Full sada 1799 %d (r0 -75, H %d r., cerny start Fast) lcd dump %d | CZ7 cekani RAW pred STOP %d | CZ10 ABAB RD po slurpu %d | CZ12 3.5K Centre/Fast/Full cteni -%d r.", x5w_find(1795u) ? 1 : 0, x5w_find(1799u) ? 1 : 0, (int)A1H_N35, 0, 0, 0, &crop_cz_cut ? (int)crop_cz_cut : -1);
    r += snprintf(b + r, n - r, " | CZ4 test 3.5K (Canon/Zero/Off/Row+1) volba %d", -1);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | R4a RD kazdy k-ty snimek on %d | A0 druhe dvere (conn0 UNPACK24 / IN-B) on %d", 0, 0);
    r += snprintf(b + r, n - r, " | FX236 R5 O4 za REC (ochrana ch4 pred slurpem, RD az po slurpu %d, conn 1 jen bez TTL, RD ne z psaneho bufferu, osa REC; engio hak i za REC; Full 1639: a1 pres REC, RAW REC rezim, RD prvni, kopie 0x1D/0x21) on %d kopie %d crop_rec a1rec %d mlv_lite a38 %d | FX272 abort ch4 po cekani za REC %d", 0, 1, 1, &crop_x5_a1rec ? 1 : 0, &mlvl_a38[0] != 0 ? 1 : 0, 1);
    r += snprintf(b + r, n - r, " | FX231 O4L Full 1639 lean trvale (38024 %x, RD radek %d B) on %d", (unsigned)O4L_W, (int)O4L_RL, 2);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | R4b1 v2 fiktivni RD za REC 1x1 STOP+2,9..8,9 ms (rezervace ve STOP x5), komprese ceka max 8 ms: on %d", 0);
    if (r > n - 1) r = n - 1;
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | PLAY1 prehravac 1x1 v a1 (zdroj RD = slot prehravace, dekod x5 bez PACK32) en %d API %d | FX273 WR dekodu 0x06 %d | FX274 kopie R za prehravani ML memcpy %d | FX279 PL37 DMA straz on %d ret %d (DG1 jen nase kanaly 04 11 19 1D 21 2A 2B, 06 jen s pa_wr6)", (int)pa_en, (int)LVFIX_API_VER, 0, (int)pa_cpml, dg_state(0), dg_state(1));
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | R0 REC 1x1 (Fast 1635 / Half 1637 / 3.5K Centre, CF nebo spanning) en %d cbr %d mlv_lite cf %d tc %d | FX276 cerna BMP za REC bez nahledu %d", (int)r0_en, (int)r0_cbr,
                  (void *)mlvl_rec_cf != (void *)ret_0 ? 1 : 0, &mlvl_tc[0] != 0 ? 1 : 0, (int)r0_npblk);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX299 GD1 hradlo %d rect %d msk %d (mlv_lite %d) | FX299 2K Preview cm_2kp %d (0 Full K5 / 1 1:1) | FX299 kryt od PREPARING + predani a1c | FX301 ES2 (3.3K 16:9 Full REC s nahledem %d) | FX302 R4 topskip paka %d (crop_rec %d) | FX308 mlv_lite prisunuti CAPTURING %d | FX310 priorita komprese %x | FX316 aw7_dl (prah %d0 us)",
                  (int)gd1_on, (int)gd1_rect, (int)gd1_msk, &mlvl_gd[0] != 0 ? 1 : 0, &crop_cm_2kp_v ? crop_cm_2kp_v : -1, (int)es_ok, &crop_33k_top ? crop_33k_top : -1, &crop_33k_top ? 1 : 0, &mlvl_linkcap ? (int)mlvl_linkcap : -1, &mlvl_cprio ? (unsigned)mlvl_cprio : 0u, (int)AW7_HMIN);
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | FX319 HEAD1 (VD) = posun OB v 3.3K 16:9 x5: paka %d", &crop_33k_h1 ? crop_33k_h1 : -1);   /* FX319: 1 konverze = 1 argument */
    if (r > n - 1) r = n - 1;
    r += lvg_konfig(b + r, n - r);   /* LVG1 */
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | 13X orezy 1x3 24p: klic crop_rec %d te2 geo %d lcd_out %d tab (klic:x0,y0,w,h H V=LCD)", fx7_ratio(), te2_geo, (int)lcd_out);
    for (int i = 1; i < 7; i++) {
        const struct c13x *c = c13x_of(&lm_1x3_24, i);
        if (!c) continue;
        if (r > n - 1) r = n - 1;
        r += snprintf(b + r, n - r, " %d:%d,%d,%d,%d %d·%d/%d %d·%d/%d=%d", i, (int)c->x0, (int)c->y0, (int)c->w, (int)c->h, (int)c->hdec, (int)c->hn, (int)c->hd, (int)c->vdec, (int)c->vn, (int)c->vd, (int)te2_lcd_h(&lm_1x3_24, i));
    }
    if (r > n - 1) r = n - 1;
    r += snprintf(b + r, n - r, " | K2 SIO za REC bez prace navic (konstanta) REC c. %d", &crop_sio_nrec ? (int)crop_sio_nrec : -1);
    if (r > n - 1) r = n - 1;
    return r + kg_text(b + r, n - r);
}
static int kg_text(char *b, int n)   /* do KONFIG radku */
{
    uint32_t p = 0, k = 0; for (int i = 0; i < KG_N; i++) { p += kg_pass[i]; k += kg_blk[i]; }
    int r = snprintf(b, n, " | FX97 brana %d/%d test %s on %d pruchodu %d blok %d", kg_inst, KG_N, kg_test == 1 ? "OK" : kg_test == 0 ? "SELHAL" : "-", (int)kg_on, (int)p, (int)k);
    for (int i = 0; i < KG_N && r < n - 24; i++) if (kg_ret[i] != 0) r += snprintf(b + r, n - r, " %s:%d", kg_nm[i], kg_ret[i]);
    return r;
}
extern volatile uint32_t __attribute__((weak)) lvfix_iepal[3];   /* IE1 (lvfix bs_task) */
extern volatile uint32_t __attribute__((weak)) lvfix_bepx[8];   /* BE2 (lvfix bs_task) */
#define b ks_be_dump_b   /* [3072] ve sdilenem scratch (KS1) */
static void be_dump(void)
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    /* b[3072]: KS1 */ int n = snprintf(b, sizeof(b), "=== BOOT SCREEN udalosti (cas x10 ms od zapnuti), hacky %d %d %d %d %d %d nop %d %d %d, celkem %d:", be_ret[0], be_ret[1], be_ret[2], be_ret[3], be_ret[4], be_ret[5], be_nop_ret[0], be_nop_ret[1], be_nop_ret[2], (int)be_n);
    for (uint32_t i = 0; i < be_n && i < BE_N && n < (int)sizeof(b) - 40; i++) n += snprintf(b + n, sizeof(b) - n, " %d:%s", (int)be_t[i], be_name[be_k[i]]);
    if (&lvfix_bepx[0]) {   /* BE2 (02.12.): smazani nasi vrstvy pod intrem — cas x10 ms, maska necernych bodu kontroly (b0..b7 = rohy LH PH LD PD, stred nahore / dole, vlevo / vpravo), barva */
        n += snprintf(b + n, sizeof(b) - n, " | BE2 smazani vrstvy %d:", (int)lvfix_bepx[0]);
        for (uint32_t i = 0; i < lvfix_bepx[0] && i < 7u && n < (int)sizeof(b) - 40; i++) { const uint32_t w = lvfix_bepx[1u + i];
            n += snprintf(b + n, sizeof(b) - n, " %d maska %x barva %d", (int)(w >> 16), (int)((w >> 8) & 0xFFu), (int)(w & 0xFFu)); } }
    n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
#undef b
static void konfig_write(FILE *f, const char *s, int n)
{
    char hdr[24]; int k = 0, line = 1;
    while (k < n) {
        int e = n;
        if (n - k > KF_LINE) {   /* posledni " | " v okne; bez nej natvrdo KF_LINE */
            e = k + KF_LINE;
            for (int c = k + KF_LINE - 3; c > k; c--) if (s[c] == ' ' && s[c + 1] == '|' && s[c + 2] == ' ') { e = c; break; }
        }
        if (line > 1) { const int h = snprintf(hdr, sizeof(hdr), "KONFIG+%d", line); FIO_WriteFile(f, hdr, h); }
        FIO_WriteFile(f, (void *)(s + k), e - k); FIO_WriteFile(f, "\n", 1);
        k = e; line++;
    }
}
#define b ks_bf_bootend_b   /* [1024] ve sdilenem scratch (KS1) */
static void bf_bootend(void)   /* UK8 C3: BOOTFIX na konci uvodu (CL6, KIB, KONFIG, BE) — kit */
{
    { int a, m; tasks_count(&a, &m); FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
    if (f) { /* b[1024]: KS1 */ int n = snprintf(b, sizeof(b), "CL6 uloh po startu %d/%d (ML %d) | FX76 pamet: malloc %d, AllocateMemory %d | INTRO start %d faze2 %d konec %d ms (min %d) | OG2 drzeni %d ms%s | "
                 "MEM1 kod modulu %s (lvfix bss %x) pool %x %d B | AllocateMemory po nacteni modulu volne %d max blok %d\n", a, (int)task_max, m, GetFreeMemForMalloc(), GetFreeMemForAllocateMemory(),
                 (int)intro_t0, (int)intro_t2, (int)get_ms_clock(), INTRO_MIN_MS, (int)(bs_ogw & 0x7FFFFFFFu), (bs_ogw & 0x80000000u) ? " STROP" : "",
                 mem1_low((uint32_t)r1_buf) ? "AllocateMemory OK" : "SHOOT PAMET (ERR70 riziko)", (unsigned)(uint32_t)r1_buf, (unsigned)mem1_pool, (int)mem1_sz, (int)mem1_free0, (int)mem1_max0);
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        FIO_WriteFile(f, b, n);
        {   /* KIB: build + casy uvodni obrazovky (UK0: samostatny zapis hned za CL6 ⇒ nikdy neuseknuty) */
            struct tm rt; LoadCalendarFromRTC(&rt);   /* RC2: cas startu (RTC kamery) pro pauzu mezi starty */
            n = snprintf(b, sizeof(b), "KIB %s | rtc %04d-%02d-%02d %02d:%02d:%02d up %d ms | jadro obrazovka %d ms, paleta0 pri nacteni %x, znovu izolovano %d | lvfix init %d..%d ms | BT1 vstup/mem/karta/fonty/menu/init_funcs/show %d %d %d %d %d %d %d"
                          " | BS1 redraw drzeno n %d (pred prevzetim %d) 1. v %d ms pal0 %x | IE1 bila textu: tiku %d, nekryci %d, hodnota %x\n",
                          LVFIX_BUILD, rt.tm_year + 1900, rt.tm_mon + 1, rt.tm_mday, rt.tm_hour, rt.tm_min, rt.tm_sec, (int)get_ms_clock(), (int)boot_screen_t0, (unsigned)bs_pal0, (int)boot_screen_reiso, (int)intro_t0, (int)bp_init_end,
                          &kib_bt ? (int)kib_bt[0] : -1, &kib_bt ? (int)kib_bt[1] : -1, &kib_bt ? (int)kib_bt[2] : -1, &kib_bt ? (int)kib_bt[3] : -1, &kib_bt ? (int)kib_bt[4] : -1, &kib_bt ? (int)kib_bt[5] : -1, &kib_bt ? (int)kib_bt[6] : -1,
                          &boot_screen_rd_n ? (int)boot_screen_rd_n : -1, &boot_screen_rd_pre ? (int)boot_screen_rd_pre : -1,
                          &boot_screen_rd_t ? (int)boot_screen_rd_t : -1, &boot_screen_rd_pal ? (unsigned)boot_screen_rd_pal : 0u,
                          &lvfix_iepal[0] ? (int)lvfix_iepal[0] : -1, &lvfix_iepal[0] ? (int)lvfix_iepal[1] : -1, &lvfix_iepal[0] ? (unsigned)lvfix_iepal[2] : 0u);   /* BS1 (weak: older core -1); IE1 (22.12.) */
            if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
            FIO_WriteFile(f, b, n); }
        if (&kib_mod_place) {   /* PIN1: umisteni bloku modulu (stav 0 = stara cesta malloc / module.pin OFF) */
            const uint32_t s = kib_mod_place[0];
            n = snprintf(b, sizeof(b), "PIN1 umisteni modulu: stav %d (1 nahore, 2 malo mista, 3 vypln selhala, 4 blok selhal, 5 vypln jinde, 0 stare) vypln %d mezera %d | blok %x surovy %x | oblast pred %d\n",
                         (int)(s & 15u), (int)((s >> 4) & 15u), (int)(s >> 16), (unsigned)kib_mod_place[2], (unsigned)kib_mod_place[1], (int)kib_mod_place[3]);
            if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
            FIO_WriteFile(f, b, n); }
        {   char *kb = malloc(KF_CAP);   /* UK0: jen s kitem (f != 0), uvolni se hned */
            if (kb) { int kn = fx95_konfig(kb, KF_CAP - 32);
                      if (kn >= KF_CAP - 33) { kn = KF_CAP - 33; kn += snprintf(kb + kn, 32, " | KONFIG USEKNUTO"); }   /* snprintf vraci i delku, ktera se nevesla */
                      konfig_write(f, kb, kn); free(kb); }
            else FIO_WriteFile(f, "FX95 KONFIG malloc selhal\n", 26); }
        FIO_CloseFile(f); } }
    be_dump();
}
#undef b
#define b ks_ply_write_b   /* [4096] ve sdilenem scratch (KS1) */
static void ply_write(void)
{
    char fn[32]; uint32_t sz; int i;
    for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVP%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    if (i >= 100) return;
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    /* b[4096]: KS1 */ int n = 0;
    n += snprintf(b + n, sizeof(b) - n, LVFIX_BUILD " %s | hook ret %d, volani %d | raw_buf MEM(0x25F50)=%x | pya_A %x %x %x %x %x | pya_B %x %x %x %x %x | DEV A %x B %x\n",
                  fn, ply_ret, (int)ply_calls, (unsigned)MEM(0x25F1Cu + 0x34u), (unsigned)pya_A[0], (unsigned)pya_A[1], (unsigned)pya_A[2], (unsigned)pya_A[3], (unsigned)pya_A[4],
                  (unsigned)pya_B[0], (unsigned)pya_B[1], (unsigned)pya_B[2], (unsigned)pya_B[3], (unsigned)pya_B[4], (unsigned)DEVA_BASE, (unsigned)DEVB_BASE);
    n += snprintf(b + n, sizeof(b) - n, "ch13 dst %x ch14 dst %x ch0A %x\n", (unsigned)MEM(0xC0F26308u), (unsigned)MEM(0xC0F26408u), (unsigned)MEM(0xC0F04A08u));
    /* PLAY1b — E0 (agent 4): stav cesty pamet→Shrek. Predikce: 38018=0, 08070=0x80000000 (ADUNPACK vyp), 37010[8:6]!=2, aspon 1 volny RD kanal */
    {   static const uint32_t e0[] = { 0xC0F38018u, 0xC0F37010u, 0xC0F37070u, 0xC0F3702Cu, 0xC0F08070u, 0xC0F08074u, 0xC0F08BB8u, 0xC0F08BC0u, 0xC0F08260u, 0xC0F05020u, 0xC0F38818u };
        n += snprintf(b + n, sizeof(b) - n, "E0 shamem:");
        for (int k = 0; k < (int)(sizeof(e0) / 4); k++) n += snprintf(b + n, sizeof(b) - n, " %x=%x", (unsigned)e0[k], (unsigned)shamem_read(e0[k]));
        static const uint8_t rch[] = { 0x08, 0x09, 0x0B, 0x0C, 0x0D, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x28, 0x29, 0x2A, 0x2B };
        n += snprintf(b + n, sizeof(b) - n, "\nRD kanaly (ch bezi ptr):");
        for (int k = 0; k < (int)sizeof(rch); k++) {
            uint32_t ch = rch[k], base = (ch >> 4 == 0 ? 0xC0F04000u : ch >> 4 == 1 ? 0xC0F26000u : 0xC0F30000u) + ((ch & 0xFu) << 8);
            n += snprintf(b + n, sizeof(b) - n, " %x:%d:%x", (unsigned)ch, (int)(MEM(base) & 1u), (unsigned)MEM(base + 8u));
        }
        n += snprintf(b + n, sizeof(b) - n, "\n");
    }
    for (uint32_t j = 0; j < ply_n && j < 6u; j++) {
        n += snprintf(b + n, sizeof(b) - n, "zprava %d t=%d:", (int)j, (int)(ply_us[j] - ply_us[0]));
        for (int k = 0; k < 27; k++) n += snprintf(b + n, sizeof(b) - n, " %02x:%x", k * 4, (unsigned)ply_msg[j][k]);
        n += snprintf(b + n, sizeof(b) - n, "\n");
    }
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
    NotifyBox(3000, "PLAY1 log %s", fn);   /* SB2: bez beep() */
}
#undef b
static void e7_vsave(uint32_t t0)   /* rl_task: zobrazovany LCD buffer ⇒ LVEnnVk.422 */
{
    if (e7_idx < 0 || e7_vn >= 16u) return;
    struct vram_info *v = get_yuv422_vram(); if (!v || !v->vram) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02dV%X.422", e7_idx, (unsigned)e7_vn);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t k = e7_vn++;
    e7_vmeta[k][0] = (uint32_t)get_ms_clock() - t0; e7_vmeta[k][1] = v->width; e7_vmeta[k][2] = v->pitch; e7_vmeta[k][3] = v->height; e7_vmeta[k][4] = e3_done;
    FIO_WriteFile(f, v->vram, v->pitch * v->height); FIO_CloseFile(f);
}
static void e10_psave(uint32_t base, uint32_t t0)   /* pyramida L0 (0x940000 B) ⇒ LVEnnPk.RAW */
{
    if (e7_idx < 0 || e7_dn >= 4u) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02dP%X.RAW", e7_idx, (unsigned)(base == 0x4B600000u ? 0 : 1));
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    FIO_WriteFile(f, (void *)base, 0x940000u); FIO_CloseFile(f);
}
static void e31_ssave(void)   /* PLAY31: zdrojovy RAW buffer (MEM(0x25F50)) ⇒ LVEnnS.RAW, 3640 × 2400 B */
{
    uint32_t b = (E10_PAT == 4 && e39_buf) ? ((uint32_t)e39_buf & ~0x40000000u) : MEM(0x25F1Cu + 0x34u);
    if (e7_idx < 0 || !b) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02dS.RAW", e7_idx);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    FIO_WriteFile(f, (void *)(b | 0x40000000u), 3640u * ((E10_PAT == 4) ? 2342u : 2400u)); FIO_CloseFile(f);
}
static void e7_dsave(uint32_t base, uint32_t t0)   /* rl_task: develop buffer (3808 B × 2266 r. UYVY) ⇒ LVEnnDk.422 */
{
    if (e7_idx < 0 || e7_dn >= 4u) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02dD%X.422", e7_idx, (unsigned)e7_dn);
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    uint32_t k = e7_dn++; e7_dmeta[k][0] = base; e7_dmeta[k][1] = (uint32_t)get_ms_clock() - t0; e7_dmeta[k][2] = e3_done;
    FIO_WriteFile(f, (void *)base, 3808u * 2266u); FIO_CloseFile(f);
}
static void e2_write(void)
{
    char fn[32]; uint32_t sz; int i;
    if (ser_on) { i = 0; snprintf(fn, sizeof(fn), "ML/LOGS/S%02dV%X.TXT", (int)ser_idx, (unsigned)ser_vi); }   /* SER1 */
    else if (e7_idx >= 0) { i = e7_idx; snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02d.TXT", i); }
    else { for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVE%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; } }
    if (i >= 100) return;
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    static char b[2048]; int n = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY43/E3 %s | hook ret %d, kicku %d | stav %d | zdroj %x | ch08 dojel %d za %d us | rollback za %d us | ch13 pri STOPu ptr %x bezi %d\n",
                  fn, e2_ret, (int)e2_kick, (int)e2_state, (unsigned)e2_src, (int)e2_rd_n, e2_rd_n ? (int)(e2_rd_t - e2_t0) : -1, (int)(e2_rb_t - e2_t0),
                  (unsigned)e2_ch13_stop, (int)e2_ch13_act);
    n += snprintf(b + n, sizeof(b) - n, "radky developu dalsich snimku: %d %d %d %d | wd %d\n", (int)e2_rows_after[0], (int)e2_rows_after[1], (int)e2_rows_after[2], (int)e2_rows_after[3], (int)wd_n);
    n += snprintf(b + n, sizeof(b) - n, "E3: snimku %d (posun %d r.) ch08 min %d max %d us | abort13 %d abort14 %d\n", (int)e3_done, (int)E3_SHIFT, (int)e3_rdmin, (int)e3_rdmax, (int)e4_ab13, (int)e4_ab14);
    FIO_WriteFile(f, b, n); n = 0;
    {   static char zb[4096]; int m = 0;
        m += snprintf(zb + m, sizeof(zb) - m, "PLAY14 orig 37000 %x 37004 %x 37008 %x 37010 %x 3702C %x 37074 %x | Canon zapisy C0F38xxx+37010 za testu: %d (substituci %d) | sn cesta(1 engio,2 list) reg puvodni nova\n", (unsigned)e14_o[0], (unsigned)e14_o[1], (unsigned)e14_o[2], (unsigned)e14_o[3], (unsigned)e14_o[4], (unsigned)e14_o[5], (int)e12_n, (int)e12_sub);
        for (uint32_t i = 0; i < e12_n && i < E12_N; i++) {
            m += snprintf(zb + m, sizeof(zb) - m, "Z %d %d %x %x %x\n", (int)e12_fr[i], (int)e12_src[i], (unsigned)(e12_a[i] & 0xFFFFFu), (unsigned)e12_v[i], (unsigned)e12_nv[i]);
            if (m > (int)sizeof(zb) - 64) { FIO_WriteFile(f, zb, m); m = 0; }
        }
        if (m) FIO_WriteFile(f, zb, m);
        e12_n = 0; e12_sub = 0;
    }
    n += snprintf(b + n, sizeof(b) - n, "PLAY43 develop substituce: zprav %d, prepsano poli %d, sada Shreku %d\n", (int)e42_msg, (int)e42_sub, (int)e43_set); e43_set = 0; e42_msg = e42_sub = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY38 abort ch4 (ochrana zdroje): %d\n", (int)e38_ab); e38_ab = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY32 osa RD sn.10 (us bajty bezi):");
    for (uint32_t k = 0; k < e32_n; k++) n += snprintf(b + n, sizeof(b) - n, " %d:%d:%d", (int)e32_t[k], (int)(e32_p[k] - (e32_src & 0x3FFFFFFFu)), (int)e32_run[k]);
    n += snprintf(b + n, sizeof(b) - n, "\n"); e32_n = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY11 start po ch13: ok %d timeout %d | cekani us:", (int)e11_ok, (int)e11_to); for (int k = 0; k < 12; k++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)e11_w[k]); n += snprintf(b + n, sizeof(b) - n, "\n"); e11_ok = e11_to = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY9 Canon zapisy 08214/08DB0 behem testu %d (posledni %x)\n", (int)e9_cw, (unsigned)e9_last); e9_cw = 0;
    n += snprintf(b + n, sizeof(b) - n, "PLAY6 previnuti %d (selhalo %d) CLC13 %x CLC14 %x\n", (int)e6_rw, (int)e6_rw_fail, (unsigned)MEM(0x0002D334u), (unsigned)MEM(0x0002D338u));
    n += snprintf(b + n, sizeof(b) - n, "ch13 regs:");
    for (uint32_t a = 0xC0F26300u; a <= 0xC0F26328u; a += 4u) n += snprintf(b + n, sizeof(b) - n, " %02x:%x", (unsigned)(a & 0xFFu), (unsigned)MEM(a));
    n += snprintf(b + n, sizeof(b) - n, "\n");
    n += snprintf(b + n, sizeof(b) - n, "Shrek A shamem:");
    for (uint32_t a = 0xC0F38000u; a <= 0xC0F380A4u; a += 4u) n += snprintf(b + n, sizeof(b) - n, " %02x:%x", (unsigned)(a & 0xFFu), (unsigned)shamem_read(a));
    n += snprintf(b + n, sizeof(b) - n, " | 38824:%x 3881C:%x 38804:%x", (unsigned)MEM(0xC0F38824u), (unsigned)MEM(0xC0F3881Cu), (unsigned)MEM(0xC0F38804u));
    n += snprintf(b + n, sizeof(b) - n, " | 38120:%x 38124:%x 38800:%x 38808:%x\n", (unsigned)shamem_read(0xC0F38120u), (unsigned)shamem_read(0xC0F38124u), (unsigned)shamem_read(0xC0F38800u), (unsigned)shamem_read(0xC0F38808u));
    FIO_WriteFile(f, b, n);
    {   static char db[4096]; int m = 0;
        m += snprintf(db + m, sizeof(db) - m, "PO SNIMCICH (b31 = bezi): i ch13 ch14 ch08 ch08_us nove_ulohy_developu flagy(+8<<16|+4) int(388E8<<16|380E8) ch13_pri_dojeti_ch08 ch14_pri_dojeti\n");
        for (uint32_t i = 0; i < d4_n && i < D4_N; i++) {
            m += snprintf(db + m, sizeof(db) - m, "%d %x %x %x %d %d %x %x %x %x\n", (int)i, (unsigned)d4_c13[i], (unsigned)d4_c14[i], (unsigned)d4_c08[i], (int)d4_rd[i], (int)d4_ply[i], (unsigned)d4_fl[i], (unsigned)d4_int[i], (unsigned)d8_mid13[i], (unsigned)d8_mid14[i]);
            if (m > (int)sizeof(db) - 80) { FIO_WriteFile(f, db, m); m = 0; }
        }
        if (m) FIO_WriteFile(f, db, m);
    }
    if (e7_st) {   static char tb[4096]; int m = 0;   /* PLAY7; UK8 C1: jen s poolem kitu */
        m += snprintf(tb + m, sizeof(tb) - m, "E7 REGS:");
        for (unsigned k = 0; k < E7_NR; k++) m += snprintf(tb + m, sizeof(tb) - m, " %x", (unsigned)(e7_r[k] & 0xFFFFFu));
        m += snprintf(tb + m, sizeof(tb) - m, "\n");
        for (uint32_t i = 0; i < d4_n && i < D4_N; i++) for (int w = 0; w < 2; w++) {
            m += snprintf(tb + m, sizeof(tb) - m, "E7 %s %d:", w ? "SP" : "ST", (int)i);
            for (unsigned k = 0; k < E7_NR; k++) m += snprintf(tb + m, sizeof(tb) - m, " %x", (unsigned)(w ? e7_sp[i][k] : e7_st[i][k]));
            m += snprintf(tb + m, sizeof(tb) - m, "\n");
            if (m > (int)sizeof(tb) - 400) { FIO_WriteFile(f, tb, m); m = 0; }
        }
        for (int w = 0; w < 4; w++) for (int h = 0; h < 2; h++) {
            m += snprintf(tb + m, sizeof(tb) - m, "E7 BLK%d %s t=%x:", w, h ? "B" : "A", (unsigned)e7_bt[w]);
            for (int k = 0; k < 128; k++) m += snprintf(tb + m, sizeof(tb) - m, " %x", (unsigned)e7_blk[w][h][k]);
            m += snprintf(tb + m, sizeof(tb) - m, "\n");
            FIO_WriteFile(f, tb, m); m = 0;
        }
        for (uint32_t k = 0; k < e7_vn; k++) m += snprintf(tb + m, sizeof(tb) - m, "E7 V%X t=%d w=%d pitch=%d h=%d sn=%d\n", (unsigned)k, (int)e7_vmeta[k][0], (int)e7_vmeta[k][1], (int)e7_vmeta[k][2], (int)e7_vmeta[k][3], (int)e7_vmeta[k][4]);
        for (uint32_t k = 0; k < e7_dn; k++) m += snprintf(tb + m, sizeof(tb) - m, "E7 D%X base=%x t=%d sn=%d\n", (unsigned)k, (unsigned)e7_dmeta[k][0], (int)e7_dmeta[k][1], (int)e7_dmeta[k][2]);
        if (m) FIO_WriteFile(f, tb, m);
    }
    {   static char pb[4096]; int m = 0;
        m += snprintf(pb + m, sizeof(pb) - m, "PROFIL pred (buf %x) / uprostred (buf %x), mame %d:\n", (unsigned)pf_base_pre, (unsigned)pf_base_mid, (int)pf_have);
        for (int i = 0; i < PF_N; i++) {
            m += snprintf(pb + m, sizeof(pb) - m, "%d %d\n", (int)pf_pre[i], (int)pf_mid[i]);
            if (m > (int)sizeof(pb) - 32) { FIO_WriteFile(f, pb, m); m = 0; }
        }
        if (m) FIO_WriteFile(f, pb, m);
        pf_have = 0;
    }
    FIO_CloseFile(f);
    if (!ser_on) NotifyBox(3000, "E2 log %s", fn);   /* SB2: bez beep() */
}
static int p25_band(int x0, int x1)   /* prumer RAW 16 r. od active y1 + 200, sloupce x0..x1 − cerna; -9999 = nelze */
{
    const int y0 = raw_info.active_area.y1 + 200, m = ob_mean(y0, y0 + 16, x0, x1, 1);
    return m < 0 ? -9999 : m - raw_info.black_level;
}
#define bk ks_p25_tick_bk   /* [900] ve sdilenem scratch (KS1) */
static void __attribute__((noinline)) p25_tick(uint32_t now)
{
    static uint32_t key = 0xFFFFFFFFu, t_a = 0, tm_a = 0, n_a = 0, ts_a = 0, e3_a = 0, have = 0, done = 0, nlog = 0;
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    if (!lv || LV_PAUSED) { key = 0xFFFFFFFFu; return; }   /* konec sezeni LV */
    const int c = &crop_p25 ? crop_p25 : 0, cpi = &crop_preset_index ? crop_preset_index : -1;
    const uint32_t x5 = x5_act(), is13 = lvfix_on ? 1u : 0u, is11 = (cpi == 3 && lv_dispsize == 5) ? 1u : 0u;
    const uint32_t k = ((uint32_t)c & 15u) | (((uint32_t)cpi & 255u) << 4) | ((x5 & 0xFFFFu) << 12) | (is13 << 28) | (is11 << 29);
    if (k != key) { key = k; done = 0; t_a = 0; have = 0; }
    if (done || nlog >= 20u) return;
    if (RECORDING || r0_hold || gui_menu_shown() || (!is13 && !is11)) { t_a = 0; have = 0; return; }
    if (!t_a) { t_a = now | 1u; return; }
    if ((int32_t)(now - t_a) < 4000) return;   /* nabeh FIRE / a1 */
    if (!have) { have = 1u; tm_a = now; n_a = sw_n; ts_a = hd_tstop; e3_a = e3_done; return; }
    if ((int32_t)(now - tm_a) < 3000) return;   /* 3 s mereni */
    done = 1u; nlog++;
    p25p_t p; p25_pred(c, (int)is11, &p);
    const uint32_t r08 = (uint32_t)shamem_read(0xC0F06008u), r14 = (uint32_t)shamem_read(0xC0F06014u), r04 = (uint32_t)shamem_read(0xC0F06804u), r3c = (uint32_t)shamem_read(0xC0F0713Cu);
    const int A = (int)(r08 & 0xFFFFu) + 1, B = (int)(r14 & 0xFFFFu) + 1, hi = (int)(r04 >> 16), h3 = (int)(r3c & 0xFFFFu);
    const int fps_t = p25_fps1k((uint32_t)A, (uint32_t)B), fps_p = p25_fps1k((uint32_t)p.a, (uint32_t)p.b);
    const int h3vd = B > h3 ? (B - h3) * A / 24 : -1, blank = B > hi ? (B - hi) * A / 24 : -1;
    const int h3vd_p = p.h3 > 0 ? (p.b - p.h3) * p.a / 24 : -1, blank_p = p.hi > 0 ? (p.b - p.hi) * p.a / 24 : -1;
    const int ok = A == p.a && B == p.b && (p.h3 < 0 || h3 == p.h3) && (p.hi < 0 || hi == p.hi);
    const int fm = is13 ? p25_fpsm(sw_n - n_a, hd_tstop - ts_a) : -1;   /* 1x3: STOP listy x1 / cas mezi STOPy */
    const int fa1 = (is11 && (int32_t)(now - tm_a) > 0) ? (int)((e3_done - e3_a) * 1000000u / (now - tm_a)) : -1;   /* 1x1: a1 snimky / ms */
    const uint32_t q = (ow_i - 1u) & 15u;
    const int x1 = raw_info.active_area.x1, x2 = raw_info.active_area.x2, xm = (x1 + x2) / 2;
    const int bl = raw_info.buffer ? p25_band(x1, x1 + 48) : -9999, bm = raw_info.buffer ? p25_band(xm - 24, xm + 24) : -9999, br = raw_info.buffer ? p25_band(x2 - 48, x2) : -9999;
    const char *edge = (bm == -9999 || br == -9999) ? "nelze" : bm < 300 ? "scena tmava" : br * 4 < bm ? "CERNY PRUH VPRAVO?" : "OK";
    /* bk[900]: KS1 */
    int n = snprintf(bk, sizeof(bk), "t=%d P25 %s: kod %d (volba %d, zapisu B %d) rezim %s crop_preset %d x5 %d | 25x deskriptor %s te2 %s DEV %d SSLT %d 08184 %d H3 %x ch4 %d/%d/%d | PREDIKCE A %d B %d fps x1000 %d H3-VD %d us blank %d us | "
                     "readback 6008 %x 6014 %x 6804 %x 713C %x => A %d B %d fps x1000 %d H3-VD %d us blank (B-hi) %d us | VERDIKT casovace %s | "
                     "zmereno sn/s x1000 %d (1x3 STOPy %d) a1 sn/s x1000 %d | 1x3 okno posl. s max %d us >2,6 ms %d pozde %d pyr opak./s %d | develop/s cele %d cast %d zahoz %d | "
                     "RAW pasy - cerna (%d): L %d stred %d P %d => okraj %s | ycut %d mlv_lite %dx%d @ %d,%d\n",
                     (int)now, LVFIX_BUILD, c, &crop_p25_req ? crop_p25_req : -1, &crop_p25_sub ? (int)crop_p25_sub : -1, is13 ? "1x3" : "1x1", cpi, (int)x5,
                     LM->name, lm_te2->name, (int)LM->dev_v, (int)lm_sslt(LM), (int)lm_p84(LM), (unsigned)lm_h3(LM), (int)LM->ch4_max, (int)LM->ch4_early, (int)LM->ch4_low,
                     p.a, p.b, fps_p, h3vd_p, blank_p,
                     (unsigned)r08, (unsigned)r14, (unsigned)r04, (unsigned)r3c, A, B, fps_t, h3vd, blank, ok ? "OK" : "LISI",
                     fm, (int)(sw_n - n_a), fa1, (int)ow_r[q][0], (int)ow_r[q][1], (int)ow_r[q][2], (int)pyr_rep_s, (int)dv_s_full, (int)dv_s_part, (int)dv_s_drop,
                     (int)raw_info.black_level, bl, bm, br, edge, crop_rec_ycut(), &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1);
    if (n > (int)sizeof(bk) - 1) n = (int)sizeof(bk) - 1;
    if (!(*lvdbg_lvd->fio_ok)()) return;   /* 25x: zapis jen pres fio_ok (pravidlo 2) */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    FIO_WriteFile(f, bk, (size_t)n); FIO_CloseFile(f);
}
#undef bk
/* 13X (03.11.2026): PASIVNI kontrola orezu nahledu 1x3 — 1 radek BOOTFIX za LV sezeni a geometrii te2
 * (i 2.46 / 16:9 = zakladna pro srovnani), 3 s po ustaleni, mimo REC / menu / prehravac, strop 16 za start. Zadny zapis do HW, jen rl_task (ne hak); zapis jen pres fio_ok
 * (pravidlo 2). PREDIKCE z te2 radku: 11930 = y0 << 16 | x0, 11934 = (y0 + h − 1) << 16 | (x0 + w − 1), 110C0 0x15 [E emu_lcd_13x.py].
 * RC13 (03.11.): ❌ noha „radku LCD = 04010 hi + 1“ — [M] FX484 04010 = 0x04370F00 ve VSECH rezimech (i nezmenene 2.46) ⇒ neni vystup LCD;
 * VERDIKT jen z 11930/11934/110C0 (3/3 shoda s emulaci v 5.7K / 5.4K / 4.7K), 04010 vypsan jako info, radky LCD = predikce (vizualne overuje user). */
#define b ks_c13x_tick_b   /* [640] ve sdilenem scratch (KS1) */
static void __attribute__((noinline)) c13x_tick(uint32_t now)
{
    static uint32_t key = 0xFFFFFFFFu, t_a = 0, done = 0, nlog = 0;
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    if (!lv || LV_PAUSED || !lvfix_on || !pset_armed || lv_dispsize != 1 || !te2r_row) { key = 0xFFFFFFFFu; return; }
    const uint32_t k = ((uint32_t)te2_geo & 0xFFu) | ((uint32_t)eeko_crop_on << 8) | ((lm_te2 == &lm_1x3_25) ? 0x200u : 0u);
    if (k != key) { key = k; done = 0; t_a = 0; }
    if (done || nlog >= 16u) return;
    if (RECORDING || gui_menu_shown() || (*lvdbg_lvd->ps).on || te2_geo < 0) { t_a = 0; return; }
    if (!t_a) { t_a = now | 1u; return; }
    if ((int32_t)(now - t_a) < 3000) return;   /* bounce / init LCD cesty */
    done = 1u; nlog++;
    const uint32_t rw = te2r_row, x0 = MEM(rw + 0x20u), y0 = MEM(rw + 0x24u), w = MEM(rw + 0x28u), h = MEM(rw + 0x2Cu);
    const uint32_t m30 = (uint32_t)shamem_read(0xC0F11930u), m34 = (uint32_t)shamem_read(0xC0F11934u), mc0 = (uint32_t)shamem_read(0xC0F110C0u), m90 = (uint32_t)shamem_read(0xC0F11590u),
                   m08 = (uint32_t)shamem_read(0xC0F11308u), mc8 = (uint32_t)shamem_read(0xC0F112C8u), m10 = (uint32_t)shamem_read(0xC0F04010u);
    const uint32_t p30 = (y0 << 16) | x0, p34 = ((y0 + h - 1u) << 16) | (x0 + w - 1u), pout = lcd_out ? lcd_out : lm_hw_out(lm_te2);
    const int ok = m30 == p30 && m34 == p34 && mc0 == 0x15u;
    int gx = -1, gy = -1, gw = -1, gh = -1; if (!lvfix_gd_rect(&gx, &gy, &gw, &gh)) gx = gy = gw = gh = -1;
    /* b[640]: KS1 */
    int n = snprintf(b, sizeof(b), "t=%d 13X LCD %s: klic crop_rec %d te2 geo %d (%s, orez 13X %d) | te2 orez %d,%d,%d,%d H %d·%d/%d V %d·%d/%d | PREDIKCE 11930 %x 11934 %x 110C0 15 LCD %d r. | "
                     "MMIO 11930 %x 11934 %x 110C0 %x 11590 %x 11308 %x 112C8 %x (04010 %x info) | VERDIKT %s | hist %d,%d,%d,%d | gd %d,%d,%d,%d | zaznam mlv_lite %dx%d @ %d,%d (active x %d..%d y %d..%d) 6804 %x\n",
                     (int)now, LVFIX_BUILD, fx7_ratio(), te2_geo, lm_te2->name, c13x_of(lm_te2, te2_geo) ? 1 : 0,
                     (int)x0, (int)y0, (int)w, (int)h, (int)MEM(rw + 0x30u), (int)MEM(rw + 0x38u), (int)MEM(rw + 0x3Cu), (int)MEM(rw + 0x34u), (int)MEM(rw + 0x40u), (int)MEM(rw + 0x44u),
                     (unsigned)p30, (unsigned)p34, (int)pout,
                     (unsigned)m30, (unsigned)m34, (unsigned)mc0, (unsigned)m90, (unsigned)m08, (unsigned)mc8, (unsigned)m10, ok ? "OK" : "LISI",
                     (int)hw_now[0], (int)hw_now[1], (int)hw_now[2], (int)hw_now[3], gx, gy, gw, gh,
                     &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1,
                     raw_info.active_area.x1, raw_info.active_area.x2, raw_info.active_area.y1, raw_info.active_area.y2, (unsigned)shamem_read(0xC0F06804u));
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    if (!(*lvdbg_lvd->fio_ok)()) return;   /* pravidlo 2 */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
#undef b
extern int zebra_should_run(void), display_filter_enabled(void), should_draw_zoom_overlay(void);   /* jadro ML (driv deklarace v lvfix u sondy jas_step) */
#define b ks_gd1_tick_b   /* [1000] ve sdilenem scratch (KS1) */
static void gd1_tick(uint32_t now)   /* rl_task (a1_ticks): vzorky 10×/s, 1 radek za 10 s (GD v menu ON, jinak jen 3× za start), strop 30 */
{
    static uint32_t lt = 0;
    if (fx_pwr_ev || !lv) return;
    gd1_sn++;
    if (get_global_draw()) gd1_sgd++;
    if (get_global_draw_setting()) gd1_sset++;
    if (zebra_should_run()) gd1_szsr++;
    if (display_filter_enabled()) gd1_sdfe++;
    if (should_draw_zoom_overlay()) gd1_smz++;
    if (gd1_nlog >= 30u || gui_menu_shown() || RECORDING || r0_hold || LV_PAUSED) return;
    if (lt && (int32_t)(now - lt) < 10000) return;
    if (!get_global_draw_setting() && gd1_nlog >= 3u) return;
    lt = now | 1u;
    int yn = -1, yp = -1, yi = -1, yt[4] = { -1, -1, -1, -1 };
    if (gd1_rok) { const int x = (int)gd1_lx, y = (int)gd1_ly, w = (int)gd1_lw, h = (int)gd1_lh; yn = gd1_yrow(y - 3, x, w); yp = gd1_yrow(y + h + 2, x, w); yi = gd1_yrow(y + h / 2, x, w);
        /* GD5 (s False color mimo REC „~2 % obrazu pod hornim black barem ruzovy prouzek“ = ARRI fialova Y 0–6?): jas prvnich radku uvnitr obdelniku */
        yt[0] = gd1_yrow(y + 1, x, w); yt[1] = gd1_yrow(y + 4, x, w); yt[2] = gd1_yrow(y + 8, x, w); yt[3] = gd1_yrow(y + 12, x, w); }
    /* b[1000]: KS1 */
    int n = snprintf(b, sizeof(b), "t=%d GD1 %s: vzorku %d gd %d menu %d zsr %d dfe %d mz %d | hradlo dotazu %d nativ %d bity %x | mlv_lite should %d hradlem %d Framing %d rect %d kill %d frozen %d | lvfix rect dotazu %d ok %d posl %d,%d %dx%d | Y nad %d pod %d uvnitr %d horni r. +1 %d +4 %d +8 %d +12 %d | ctl smycek %d | x5_act %d ds %d lvfix_on %d | HF1 stav %d zap %d jadro %d/%d os %d,%d %dx%d cm %x | MF1 menu %d",
                     (int)now, LVFIX_BUILD, (int)gd1_sn, (int)gd1_sgd, (int)gd1_sset, (int)gd1_szsr, (int)gd1_sdfe, (int)gd1_smz, (int)gd1_q, (int)gd1_nat, (unsigned)gd1_why,
                     &mlvl_gd[0] ? (int)mlvl_gd[0] : -1, &mlvl_gd[0] ? (int)mlvl_gd[1] : -1, &mlvl_gd[0] ? (int)mlvl_gd[2] : -1, &mlvl_gd[0] ? (int)mlvl_gd[3] : -1, &mlvl_gd[0] ? (int)mlvl_gd[4] : -1, &mlvl_gd[0] ? (int)mlvl_gd[5] : -1,
                     (int)gd1_rq, (int)gd1_rok, (int)gd1_lx, (int)gd1_ly, (int)gd1_lw, (int)gd1_lh, yn, yp, yi, yt[0], yt[1], yt[2], yt[3], (int)ctl_loops, (int)x5_act(), (int)lv_dispsize, (int)lvfix_on,
                     (int)hf1_state, (int)hf1_on_n, kib_hdmi_full_on(), kib_hdmi_full_count(), os.x0, os.y0, os.x_ex, os.y_ex, (unsigned)kib_cropmarks_cfg(), kib_menu_hdmi_fit_count());
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    /* KIB HF2 diag: prechod sady (tiky), zdroj obdelniku lvfix, posledni zmeny obdelniku jadra (t:x1..x2,y1..y2 os x0/w z zdroj+16·HF1) */
    {   /* KEY6 (ui): co za REC prislo na klavesy a kolikrat se akce zahodila (musi platit „za REC zadne tlacitko krome REC a vypinace“) */
        extern int lvdbg_pl_c2_take(void);   /* lvdbg_lvplay.c (tapi lvplay) */
        n += snprintf(b + n, sizeof(b) - n, " | KEY6 za REC udalosti %d akce zahozena %d spolknuto %d | PL-C2 vzato %d", &ui_k6_n ? (int)ui_k6_n : -1, &ui_k6_act ? (int)ui_k6_act : -1,
                      &ui_k6_eat ? (int)ui_k6_eat : -1, lvdbg_pl_c2_take());
        if (&ui_k6_cnt[0]) for (int i = 0; i < 6 && ui_k6_cnt[i]; i++) { if (n > (int)sizeof(b) - 1) break; n += snprintf(b + n, sizeof(b) - n, " %x x%d", (unsigned)ui_k6_code[i], (int)ui_k6_cnt[i]); } }
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    {   extern volatile int crop_hp_rearm __attribute__((weak));   /* FX526 crop_rec: navrat sady 1x1 po overeni HDMI (paka natrvalo 1) */
        n += snprintf(b + n, sizeof(b) - n, " | HP1 navrat sady %d paka %d", &crop_hp_rearm ? crop_hp_rearm : -1, 1); }
    n += snprintf(b + n, sizeof(b) - n, " | HF2 prechod %d zdroj %d skryto %d/%d zmen %d:", (int)hf2_tr, (int)hf2_src, (int)hf2_hide, (int)hf2_hide_n, (int)hf2_rn);
    for (uint32_t i = hf2_rn > HF2_RN ? hf2_rn - HF2_RN : 0u; i < hf2_rn && n < (int)sizeof(b) - 64; i++) { const uint32_t q = i % HF2_RN;
        n += snprintf(b + n, sizeof(b) - n, " %d:%d..%d,%d..%d os %d/%d z%d", (int)hf2_rt[q], (int)hf2_r[q][0], (int)hf2_r[q][1], (int)hf2_r[q][2], (int)hf2_r[q][3], (int)hf2_r[q][4], (int)hf2_r[q][5], (int)hf2_r[q][6]); }
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    b[n++] = '\n'; b[n] = 0;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    gd1_nlog++; FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
#undef b
static void bs_regs_log_k(const char *why);   /* FL1 D6 (definice nize, presunuto z lvfix) */
#define b ks_hd_log_step_b   /* [5400] ve sdilenem scratch (KS1) */
static void hd_log_step(uint32_t now)   /* z rl_task: 1× za epizodu, 5 s od zacatku */
{
    {   static uint32_t ln = 0;   /* FX40: kazde vypnuti patche ⇒ radek s duvodem */
        if (fx40_n != ln && (*lvdbg_lvd->fio_ok)()) { FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
            if (f) { char b[140]; int n = snprintf(b, sizeof(b), "t=%d FX40 PATCH VYP #%d duvod %d (1 off 2 nativ 3 vypinac 4x zoom 6 vypinani 5 pojistka) t=%d geo pred %d | dispsize %d menu %d\n",
                     (int)now, (int)fx40_n, (int)fx40_why, (int)fx40_t, (int)(int32_t)fx40_geo, (int)lv_dispsize, (int)gui_menu_shown()); FIO_WriteFile(f, b, n); FIO_CloseFile(f); ln = fx40_n; } } }
    if (!DBG(DBG_FREEZE) || !hd_since || hd_log || now - hd_since < 5000u) return;
    hd_log = 1;
    bs_regs_log_k("LV FREEZE (CL3)");
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    /* b[5400]: KS1 */ int n = 0;
    for (int k = 0; k < 5; k++) n += snprintf(b + n, sizeof(b) - n, "  %s\n", hd_line[k]);
    /* FX4 (#8, pasivne): datova cesta senzor→prepro stoji? STOP list dava prepro vstup do resetu (08020/08090/08130/08180 = 0x80000000),
     * START ho uvolni. Stin (co se naposled zapsalo) v okamziku zamrzu. */
    n += snprintf(b + n, sizeof(b) - n, "  FX4 prepro stin:");
    {   static const uint32_t pr[] = { 0xC0F08000u, 0xC0F0800Cu, 0xC0F08020u, 0xC0F08090u, 0xC0F08130u, 0xC0F08180u, 0xC0F08184u, 0xC0F08BF0u, 0xC0F05020u, 0xC0F05024u };
        for (unsigned q = 0; q < sizeof(pr) / sizeof(pr[0]); q++) n += snprintf(b + n, sizeof(b) - n, " %x=%x", (unsigned)(pr[q] & 0xFFFFFu), (unsigned)shamem_read(pr[q])); }
    n += snprintf(b + n, sizeof(b) - n, "\n  CL8 osa (t_ms menu gm lv|pau<<1|rec<<2 sw full fz ch4st ch4p ch4sz 6804 | FX36 lcd dvd | FX37 s13 s14 p13 | FX38 r13 r14 m18 p14 h18 c13 c14):\n");
    uint32_t i0 = ht_n > HT_N ? ht_n - HT_N : 0;
    for (uint32_t i = i0; i < ht_n && n < (int)sizeof(b) - 90; i++) { ht_t *e = &ht[i % HT_N];
        n += snprintf(b + n, sizeof(b) - n, "  %d %d %d %d %d %d %d %x %x %x %x | %d %d | %d %d %x | %d %d %d %x %x %d %d\n", (int)e->t, e->menu, e->gm, e->lvp, e->sw, e->full, e->fz,
                      (unsigned)e->ch4st, (unsigned)e->ch4p, (unsigned)e->ch4sz, (unsigned)e->r6804, e->lcd, e->dvd, e->s13, e->s14, (unsigned)e->p13,
                      e->r13, e->r14, e->m18, (unsigned)e->p14, (unsigned)e->h18, e->c13, e->c14); }
    if (n >= (int)sizeof(b)) n = (int)sizeof(b) - 1;
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
#undef b
static void tsr_tick(uint32_t now)
{
    if (!lvfix_dbgkit || !tsr_r) return;   /* UK8 C1: + pool kitu */
    if (ow_i != tsr_li) {
        if (tsr_li && lvfix_on && lv && !LV_PAUSED && !bs_active && !(*lvdbg_lvd->ps).on) {
            const uint32_t k = (ow_i - 1u) & 15u; tsr_e *e = &tsr_r[tsr_n % TSR_N];
            uint32_t h = ab1_klast, pc = 0; while (h) { pc += h & 1u; h >>= 1; }
            e->t = now / 1000u; e->om = ow_r[k][0]; e->mean = (uint16_t)(ow_mean_last > 65535u ? 65535u : ow_mean_last);
            e->o26 = tsr_c8(ow_r[k][1]); e->late = tsr_c8(ow_r[k][2]); e->pyr = tsr_c8(ow_r[k][3]); e->k1 = tsr_c8(pc); e->k3 = tsr_c8(ab1_k3);
            e->tmp = tsr_c8((uint32_t)efic_temp);
            e->fl = (uint8_t)((RECORDING ? 1 : 0) | (gui_menu_shown() ? 2 : 0) | (ab1_okf() ? 4 : 0) | (lv_dispsize == 1 ? 8 : 0));
            tsr_n++; }
        tsr_li = ow_i; }
    if (tsr_n - tsr_d > TSR_N) { tsr_lost += tsr_n - tsr_d - TSR_N; tsr_d = tsr_n - TSR_N; }
    if (tsr_n - tsr_d >= TSR_FL && ab1_okf()) {
        FILE *f = (FIO_CreateFileOrAppend)("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
        int n = snprintf(tsr_buf, TSR_BUF_SZ, "t=%d TS1 %s | n %d (ztraceno %d) | t_s:okno_max/prumer/o26/late/pyr/k1/k3/tmp/fl:", (int)now, LVFIX_BUILD, (int)(tsr_n - tsr_d), (int)tsr_lost);
        for (uint32_t i = tsr_d; i < tsr_n && n < (int)TSR_BUF_SZ - 60; i++) { const tsr_e *e = &tsr_r[i % TSR_N];
            n += snprintf(tsr_buf + n, TSR_BUF_SZ - n, " %d:%d/%d/%d/%d/%d/%d/%d/%d/%d", (int)e->t, (int)e->om, (int)e->mean, (int)e->o26, (int)e->late, (int)e->pyr, (int)e->k1, (int)e->k3, (int)e->tmp, (int)e->fl); }
        n += snprintf(tsr_buf + n, TSR_BUF_SZ - n, "\n");
        FIO_WriteFile(f, tsr_buf, n); FIO_CloseFile(f); tsr_d = tsr_n; }
}
static int dg_state(int k) { return k ? dg_ret : 1; }
static int uk_cfg(char *b, int n)   /* UK0: volby z ML/SETTINGS/LVFIX.CFG (uzivatel je muze mit jinak nez cista instalace) + runtime paky */
{
    int r = 0;
    for (int p = 1; p >= 0; p--) {
        if (r < n - 1) r += snprintf(b + r, n - r, p ? " | CFG" : " | PAKY");
        for (unsigned i = 0; i < COUNT(uk_cfg_tab); i++) if (uk_cfg_tab[i].persist == p && r < n - 1) r += snprintf(b + r, n - r, " %s %d", uk_cfg_tab[i].key, *uk_cfg_tab[i].v);
    }
    return r > n - 1 ? n - 1 : r;
}
static int x5h_cfg(char *b, int n)   /* X5HC: efektivni konfigurace do KONFIG (pravidlo 13) */
{
    const x5h_t *a = x5h_find(1643u, (3264u << 16) | 1836u), *c = x5h_find(1643u, (1920u << 16) | 1080u), *d = x5h_find(1641u, (1920u << 16) | 1080u), *e = x5h_find(1803u, (3520u << 16) | 1472u),
                  *f = x5h_find(1637u, (3264u << 16) | 1836u);   /* HXH1 */
    const int n0 = snprintf(b, (size_t)n, " | X5HC paka %d cv %d sad %d V radek max 1280 stred %d: 16:9 %dx%d@%d,%d 3.5K %dx%d@%d,%d 2KF %dx%d@%d,%d 2K11 %dx%d@%d,%d Half %dx%d@%d,%d vypis A/B v a1",
                    x5h_hdmi, x5h_cv, X5H_N, x5hc_pos, a ? a->W : 0, a ? a->H : 0, a ? a->x : 0, a ? a->y : 0, e ? e->W : 0, e ? e->H : 0, e ? e->x : 0, e ? e->y : 0,
                    c ? c->W : 0, c ? c->H : 0, c ? c->x : 0, c ? c->y : 0, d ? d->W : 0, d ? d->H : 0, d ? d->x : 0, d ? d->y : 0, f ? f->W : 0, f ? f->H : 0, f ? f->x : 0, f ? f->y : 0);   /* HXH1: + Half 3.3K 16:9 */
    if (n0 >= n - 1) return n0;
    const x5h_t *g = x5h_find(2031u, (4096u << 16) | 1510u), *u = x5h_find(1905u, (3840u << 16) | 1536u), *k = x5h_find(1545u, (3072u << 16) | 1920u),
                  *q = x5h_find(1549u, (3072u << 16) | 1920u);   /* K-H1x (24.11.): X0 Full na HDMI = radky X0 na konci x5h_tab */
    const int n1 = n0 + snprintf(b + n0, (size_t)(n - n0), " | K-H1x X5H radku %d X0: 4KF %dx%d@%d,%d UHDF %dx%d@%d,%d 3KF %dx%d@%d,%d 3KFH %dx%d@%d,%d", X5H_N,
                    g ? g->W : 0, g ? g->H : 0, g ? g->x : 0, g ? g->y : 0, u ? u->W : 0, u ? u->H : 0, u ? u->x : 0, u ? u->y : 0,
                    k ? k->W : 0, k ? k->H : 0, k ? k->x : 0, k ? k->y : 0, q ? q->W : 0, q ? q->H : 0, q ? q->x : 0, q ? q->y : 0);
    if (n1 >= n - 1) return n1;
    return n1 + snprintf(b + n1, (size_t)(n - n1), " | X5HZ paka %d sad %d V 1:1 Z-test %d res %x %d us akt %d %d->%d | PH5 prehravac zoom paka %d zml %d blok %d (%d)", x5hz_on, X5Z_N, (int)x5z_zok, (unsigned)x5z_zres, (int)x5z_zt, (int)x5z_act, (int)x5z_p, (int)x5z_q,
                         x5hz_pl, (int)x5z_zml, (int)x5z_plb, (int)x5z_plbn);
}
/* KIB HG1 / KEY1 (28.10.): pasivni zapis citacu jadra, nic nemeni.
 * HG1: 28 s po zapnuti histogramu (0→1) radek s osou 30 s z ht (lcd sn/s, menu, fz)
 * + citace raw (strop 4). KEY1: pri otevreni ML menu nove GUI udalosti z kruhu jadra, 16 na radek (strop 12 radku). Zapis jen fio_append. */
#define b ks_kib_ov_tick_b   /* [1100] ve sdilenem scratch (KS1) */
static void kib_ov_tick(uint32_t now)
{
    static uint32_t hg_t = 0, hg_l = 0, h0[6], key_l = 0, key_n = 0;
    static int hg_prev = 0, menu_prev = 0;
    if (fx_pwr_ev || !&kib_hg || !&kib_evr || !&kib_evn) return;
    /* b[1100]: KS1 */
    /* HG1 */
    const int h = hist_draw ? 1 : 0;
    if (h && !hg_prev && lv && !hg_t && hg_l < 4u) { hg_t = now | 1u; for (int i = 0; i < 6; i++) h0[i] = kib_hg[i]; }
    hg_prev = h;
    if (hg_t && (int32_t)(now - hg_t) >= 28000) {
        int r = snprintf(b, sizeof(b), "t=%d HG1 %s: histogram ON v t=%d | raw_update_params +%d ok +%d | raw_lv_buffer zmen +%d posl t=%d adr %x | CBR_RAW_INFO_UPDATE +%d | hist %d gd %d | osa s od ON:lcd/menu/fz",
                         (int)now, LVFIX_BUILD, (int)hg_t, (int)(kib_hg[0] - h0[0]), (int)(kib_hg[1] - h0[1]), (int)(kib_hg[2] - h0[2]), (int)kib_hg[3], (unsigned)kib_hg[4],
                         (int)(kib_hg[5] - h0[5]), h, get_global_draw());
        const uint32_t nn = ht_n < HT_N ? ht_n : HT_N;
        for (uint32_t j = ht_n - nn; j < ht_n && r < (int)sizeof(b) - 24; j++) {
            const ht_t *e = &ht[j % HT_N];
            r += snprintf(b + r, sizeof(b) - r, " %d:%d/%d/%d", (int)((int32_t)(e->t - hg_t) / 1000), (int)e->lcd, (int)e->menu, (int)e->fz);
        }
        r += snprintf(b + r, sizeof(b) - r, "\n");
        FILE *f = fio_append("ML/LOGS/BOOTFIX.TXT");
        if (f) { FIO_WriteFile(f, b, (size_t)(r < (int)sizeof(b) ? r : (int)sizeof(b) - 1)); FIO_CloseFile(f); }
        hg_t = 0; hg_l++;
    }
    /* F1M (R6): 1x3 mimo REC jednou za 30 s souhrn osy ht (opakovani sady s13 = zaskuby AABB/DeadLine) + rameno F1
     * (crop_h1_cur, readback HEAD1) + GD/FC ⇒ srovnani F1 0/24 × GD OFF/ON v jednom sezeni (strop 40) */
    static uint32_t f1_t = 0, f1_l = 0;
    if (lv && lvfix_on && !RECORDING && f1_l < 40u && ht_n >= 30u && (!f1_t || (int32_t)(now - f1_t) >= 30000)) {
        int s13 = 0, n3 = 0, mx = 0, lmin = 255, mn = 0;
        for (uint32_t j = ht_n - 30u; j < ht_n; j++) { const ht_t *e = &ht[j % HT_N];
            s13 += e->s13; if (e->s13 > 3) n3++; if (e->s13 > mx) mx = e->s13; if (e->lcd < lmin) lmin = e->lcd; if (e->menu) mn++; }
        const int r = snprintf(b, sizeof(b), "t=%d F1M %s: 30 s | opak s13 %d (s >3: %d, max %d) | lcd min %d | menu s %d | F1 rameno %d HEAD1 %x | gd %d fc %d obnova %d\n",
                               (int)now, LVFIX_BUILD, s13, n3, mx, lmin, mn, &crop_h1_cur ? crop_h1_cur : -1, (unsigned)shamem_read(0xC0F07050u),
                               get_global_draw(), falsecolor_draw, &falsecolor_rate ? falsecolor_rate : -1);
        FILE *f = fio_append("ML/LOGS/BOOTFIX.TXT");
        if (f) { FIO_WriteFile(f, b, (size_t)(r < (int)sizeof(b) ? r : (int)sizeof(b) - 1)); FIO_CloseFile(f); f1_l++; }
        f1_t = now | 1u;
    }
    /* KEY1 */
    const int m = gui_menu_shown() ? 1 : 0;
    if (m && !menu_prev && key_l < 12u) {
        const uint32_t e1 = kib_evn; uint32_t e0 = key_n;
        if (e1 - e0 > 64u) e0 = e1 - 64u;
        while (e0 < e1 && key_l < 12u) {
            int r = snprintf(b, sizeof(b), "t=%d KEY1 %s: udalosti %d..%d (ms pred menu:typ:param:arg)", (int)now, LVFIX_BUILD, (int)e0, (int)e1 - 1);
            for (int c = 0; c < 16 && e0 < e1; c++, e0++) {
                const struct kib_ev *k = &kib_evr[e0 & 63u];
                r += snprintf(b + r, sizeof(b) - r, " %d:%d:%x:%x", (int)(now - (uint32_t)k->ms), k->type, k->param, k->arg);
            }
            r += snprintf(b + r, sizeof(b) - r, "\n");
            FILE *f = fio_append("ML/LOGS/BOOTFIX.TXT");
            if (f) { FIO_WriteFile(f, b, (size_t)(r < (int)sizeof(b) ? r : (int)sizeof(b) - 1)); FIO_CloseFile(f); }
            key_l++;
        }
        key_n = e1;
    }
    menu_prev = m;
    /* CR86 (FX526): B trvale = gate otevreny pri GUI 86 mimo menu; radek pri zmene L1/L0/FBW (az po konci behu FBW), strop 30 */
    {   static uint32_t run_t = 0, cr_l = 0, s1 = 0, s0 = 0, sw = 0;
        run_t = (lv && CR86_GM() == 86 && !m && !canon_gui_front_buffer_disabled()) ? 1u : 0u;   /* FX527: FBW vzorkuje smycka PL42; tady jen „bezi beh“ (radek az po nem) */
        if (!run_t && cr_l < 30u && (lvfix_cr86[0] != s1 || lvfix_cr86[1] != s0 || lvfix_cr86[9] != sw)) {
            extern int kill_canon_gui_mode __attribute__((weak));
            const int r = snprintf(b, sizeof(b), "t=%d CR86 %s: kcg %d gd %d hdmi %d | L1 %d L0 %d P %d M %d N %d | L t %d %d %d %d | FBW n %d max %d ms posl %d | wb %x %x real %x idle %x\n",
                                   (int)now, LVFIX_BUILD, &kill_canon_gui_mode ? kill_canon_gui_mode : -1, get_global_draw(), hdmi_code,
                                   (int)lvfix_cr86[0], (int)lvfix_cr86[1], (int)lvfix_cr86[2], (int)lvfix_cr86[3], (int)lvfix_cr86[4],
                                   (int)lvfix_cr86[5], (int)lvfix_cr86[6], (int)lvfix_cr86[7], (int)lvfix_cr86[8], (int)lvfix_cr86[9], (int)lvfix_cr86[10], (int)lvfix_cr86[11],
                                   (unsigned)MEM(0x32334u), (unsigned)MEM(0x32338u), (unsigned)bmp_vram_real(), (unsigned)bmp_vram_idle());
            FILE *f = fio_append("ML/LOGS/BOOTFIX.TXT");
            if (f) { FIO_WriteFile(f, b, (size_t)(r < (int)sizeof(b) ? r : (int)sizeof(b) - 1)); FIO_CloseFile(f); cr_l++; }
            s1 = lvfix_cr86[0]; s0 = lvfix_cr86[1]; sw = lvfix_cr86[9];
        }
    }
}
#undef b
/* DBG OSD (08.10., vypisy debug na obrazovku) — z rl_task 2×/s v 1x3/nativ LV mimo menu/prehravac/uvodni obrazovku.
 * Zdroj = posledni sekunda osy ht (CL8/FX36/FX37) + hlidace Shrek/latence. Jen BMP text vlevo nahore, zadny zapis na kartu. */
static void dbg_osd_step(uint32_t now)
{
    static uint32_t lt = 0; static int shown = 0;
    int on = DBG(DBG_OSD) && lv && !LV_PAUSED && !gui_menu_shown() && !(*lvdbg_lvd->ps).on && !bs_active && ht_n;
    if (!on) { if (shown) { bmp_fill(COLOR_EMPTY, 0, 34, 720, 3 * 14); shown = 0; } return; }
    if (lt && now - lt < 500u) return;
    lt = now ? now : 1u; shown = 1;
    const ht_t *e = &ht[(ht_n - 1u) % HT_N]; int f = FONT(FONT_SMALL, COLOR_WHITE, COLOR_BLACK);
    bmp_printf(f, 8, 34, "%s%s a%d | sw %d full %d lcd %d | fz %d   ", lvfix_on ? "1x3" : "nat", eeko_crop_on ? " crop" : "", (int)pset_armed,
               e->sw, e->full, e->lcd, e->fz);
    bmp_printf(f, 8, 48, "SSLT hang %d s13 %d s14 %d | lat n %d max %d us %s   ", 0, e->s13, e->s14, (int)lat_n, (int)lat_smax, lat_task);
    if (DBG(DBG_OSD) >= 2) bmp_printf(f, 8, 62, "6804 %x rows %d | pr %d n %d | ch4 busy %d/%d ab %d fail %d   ", (unsigned)e->r6804, (int)dv_lastrows, (int)pr_state, (int)pr_n, (int)slw_busy, (int)slr_n, (int)slw_ab, (int)slw_to);
    lat_smax = 0;
}
/* RC70 (FX701, 19.11.2026): ERR70 617 = ch6 bezi pri Add (pauza LV po REC) bez
 * predchoziho assertu ⇒ kdo ch6 drzi: EEKO develop (FaceYuv) nebo ARM FencingMan (ConnectWriteEDmac(6, 0x12), CBR 0xFF0FD938)?
 * (1) snimek pri KAZDEM Add: dgs_snap z dg_hook lvfix (uloha RscMgr) — JEN cteni MMIO EDMAC / RAM do static, zadny zapis, FIO ani cekani;
 *     +0x30 a C0F04F10/F14 schvalne NEcteme (semantika neoverena — cteni nesmi sezrat preruseni kanalu).
 * (2) kruh 64 vzorku ch6 v kit_tick (rl_task 10×/s, po vypinaci se nevola); zmrazi se pri 1. Add (baseline) a pri Add s bezicim ch6, max RC_RDUMPS vypisu.
 * Zapis az v dg1_log (rl_task, brana fio_ok). */
static const uint32_t dgs_adr[] = {
    0xC0F04600u, 0xC0F04604u, 0xC0F04608u, 0xC0F04634u,   /* ch6: ctrl (bit0 bezi), flags, ukazatel, abort (3 = abort zapsan, ISR ho nevycistil) */
    0xC0F26500u, 0xC0F26508u, 0xC0F26534u,                /* ch 0x15 (YUV vystup jobu) */
    0xC0F04900u, 0xC0F04908u, 0xC0F04934u,                /* ch 0x09 */
    0xC0F04A00u, 0xC0F04A08u, 0xC0F04A34u,                /* ch 0x0A */
    0xC0F26A00u, 0xC0F26A08u, 0xC0F26A34u,                /* ch 0x1A (cteni jobu) */
    0xC0F26B00u, 0xC0F26B08u, 0xC0F26B34u,                /* ch 0x1B (cteni jobu) */
    0xC0F26300u, 0xC0F26308u, 0xC0F26334u,                /* ch 0x13 (e6_rewind) */
    0xC0F26400u, 0xC0F26408u, 0xC0F26434u,                /* ch 0x14 (e6_rewind) */
    0xC0F30A00u, 0xC0F30A08u, 0xC0F30A34u,                /* ch 0x2A (RD lvfix, 1x1 a1) */
    0x0004EE60u, 0x0004EE64u, 0x0004EE68u, 0x0004EE6Cu,   /* ARM ovladac ch6 (0x4EDA0 + 6·0x20): stav, stin flags, complete CBR (0x120F0 dummy / 0xFF0FD938 FencingA), abort CBR */
    0x0004EE70u, 0x0004EE74u, 0x0004EE78u, 0x0004EE7Cu,
    0x000242FCu, 0x00024324u,                             /* FencingMan +0, +0x28 = 1 prave ve st5 LVFACE [M FX702 648/648] (FX702 misto konstantniho +0x1C) */
    0x41E80728u, 0x41E803E8u, 0x41E803ECu, 0x41E803A4u,   /* EEKO pres alias (slaba noha, WB D-cache): S, g2+0x58 bity hotovo, g2+0x5C maska, g2+0x14 */
    0x41E81A9Cu, 0x41E81AA0u, 0x41E81694u,                /* EEKO cfg, cfg, cb tabulka ch6 */
};
#define DGS_N ((int)COUNT(dgs_adr))
#define RC_RN 64
#define RC_RDUMPS 8   /* FX702: + Add s prerusenym Fencingem (4 → 8) */
static volatile uint32_t dgs_v[DGS_N + 3];   /* hodnoty dgs_adr + MMIO C0F05018 + stin ARM shamem_read(C0F05018) (spojeni zapisu ch6; 0x12 = FencingMan) + stav LVFACE (FX702) */
static volatile uint32_t dgs_t = 0, dgs_n = 0, dgs_logged = 0, dgs_c6 = 0, dgs_c6n = 0;   /* cas snimku, pocet, zapsano, ch6 bezi do ExMem1, kolikrat */
/* MHC1/MHC2: trida ch6 pri Add podle FX701 [M 216/216]: stin 3 ⇔ EEKO FaceYuv (konec 0x144F0D3C), stin 0x12 ⇔ Fencing FEN_WORK 0x144A2000–0x144C4000
 * (konce pruchodu 0x144B4C00 / 0x144C18C0; jinde = useknut stopem LVFACE — nativni, neskodne [M FX702]); [n, ch6 bezi, Fencing, uprostred, face 5, fen != 0] */
static volatile uint32_t dgs_mid = 0, dgs_cnt[6];
static int rc_face(void)   /* stav automatu LVFACE (jako TK2 SMS1 / mlv_lite lvface_end_canon): B = MEM(0x240F4), so = MEM(B+0xC) tridy MEM(0x22F08), stav so+0x1C; -1 neplatny */
{
    const uint32_t b = MEM(0x240F4u);
    if (b < 0x1000u || b >= 0x20000000u || (b & 3u)) return -1;
    const uint32_t so = MEM(b + 0xCu);
    if (so < 0x1000u || so >= 0x20000000u || (so & 3u) || MEM(so) != MEM(0x22F08u)) return -1;
    return (int)MEM(so + 0x1Cu);
}
typedef struct { uint32_t t, c, p, cs, cbr, fen, s, fc; } rcr_t;   /* 32 B: cas, C0F04600, C0F04608, stin C0F05018, CBR ch6 0x4EE68, 0x24324 (st5), EEKO S, stav LVFACE (FX702) */
static rcr_t rcr[RC_RN]; static volatile uint32_t rcr_i = 0, rcr_frz = 0, rcr_frz_add = 0, rcr_dumps = 0;
static void dgs_snap(void)   /* uloha RscMgr (z dg_hook pred nasim abortem): jen cteni */
{
    for (int i = 0; i < DGS_N; i++) dgs_v[i] = MEM(dgs_adr[i]);
    dgs_v[DGS_N] = MEM(0xC0F05018u); dgs_v[DGS_N + 1] = (uint32_t)shamem_read(0xC0F05018u); dgs_v[DGS_N + 2] = (uint32_t)rc_face();
    const uint32_t p6 = dgs_v[2] & 0x3FFFFFFFu;
    dgs_c6 = ((dgs_v[0] & 1u) && p6 >= 0x0AE00000u && p6 < 0x15000000u) ? 1u : 0u; if (dgs_c6) dgs_c6n++;
    const uint32_t fen = (dgs_v[DGS_N + 1] == 0x12u) ? 1u : 0u;
    dgs_mid = (!dgs_c6 && fen && p6 != 0x144B4C00u && p6 != 0x144C18C0u) ? 1u : 0u;
    uint32_t fbz = 0; for (int i = 0; i < DGS_N; i++) if (dgs_adr[i] == 0x00024324u) fbz = dgs_v[i];   /* 0x24324 = 1 prave ve st5 [M FX702 648/648] */
    dgs_cnt[0]++; dgs_cnt[1] += dgs_c6; dgs_cnt[2] += fen; dgs_cnt[3] += dgs_mid; dgs_cnt[4] += (dgs_v[DGS_N + 2] == 5u); dgs_cnt[5] += (fbz != 0u);
    dgs_t = (uint32_t)get_ms_clock();
    if (!rcr_frz && rcr_dumps < RC_RDUMPS && (dgs_c6 || dgs_mid || dgs_n == 0u)) { rcr_frz = 1; rcr_frz_add = dgs_n + 1u; }   /* baseline 1. Add + Add s bezicim ch6 / prerusenym Fencingem */
    dgs_n++;
}
static void rcr_tick(uint32_t now)   /* kit_tick (rl_task 10×/s): vzorek ch6, dokud kruh neni zmrazen */
{
    if (rcr_frz || fx_pwr_ev) return;
    rcr_t *e = &rcr[rcr_i % RC_RN];
    e->t = now; e->c = MEM(0xC0F04600u); e->p = MEM(0xC0F04608u); e->cs = (uint32_t)shamem_read(0xC0F05018u);
    e->cbr = MEM(0x0004EE68u); e->fen = MEM(0x00024324u); e->s = MEM(0x41E80728u); e->fc = (uint32_t)rc_face();
    rcr_i++;
}
#define b ks_rc70_log_b   /* [1100] ve sdilenem scratch (KS1) */
static void rc70_log(uint32_t now)   /* rl_task: radek snimku za kazde Add + vypis kruhu pri zmrazeni */
{
    /* b[1100]: KS1 */   /* FX702: radek Add (48 hodnot) + souhrn MHC */
    if (dgs_n == dgs_logged || fx_pwr_ev || !(*lvdbg_lvd->fio_ok)()) return;
    const uint32_t k = dgs_n; int n = 0;
    if (dgs_logged == 0u) {   /* legenda (jednou za zapnuti): poradi adres v radcich RC70 */
        n = snprintf(b, sizeof(b), "RC70 legenda (FX706): snimek pri Add = adresy");
        for (int i = 0; i < DGS_N && n < (int)sizeof(b) - 12; i++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)dgs_adr[i]);
        n += snprintf(b + n, sizeof(b) - n, " + MMIO C0F05018 + stin C0F05018 + stav LVFACE | kruh RC70R: t c6 ptr6 stin5018 cbr6 fen24324 S face\n");
        FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, b, (size_t)(n > (int)sizeof(b) - 1 ? (int)sizeof(b) - 1 : n)); FIO_CloseFile(f); }
    }
    dgs_logged = k;
    n = snprintf(b, sizeof(b), "t=%d RC70 Add #%d (t snimku %d): ch6 bezi do ExMem1 %d (celkem %d) |", (int)now, (int)k, (int)dgs_t, (int)dgs_c6, (int)dgs_c6n);
    for (int i = 0; i < DGS_N + 3 && n < (int)sizeof(b) - 12; i++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)dgs_v[i]);
    n += snprintf(b + n, sizeof(b) - n, "\n");
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, "   MHC2 Add #%d Fencing uprostred %d | kumul.: Add %d ch6 bezi %d Fencing %d uprostred %d face5 %d fen %d | lvface pri startu REC (Canon COM_ACT 0xC): post ok %d chyba %d bez obj. %d\n",
                  (int)k, (int)dgs_mid, (int)dgs_cnt[0], (int)dgs_cnt[1], (int)dgs_cnt[2], (int)dgs_cnt[3], (int)dgs_cnt[4], (int)dgs_cnt[5],
                  &mlvl_lvf[0] ? (int)mlvl_lvf[0] : -1, &mlvl_lvf[0] ? (int)mlvl_lvf[1] : -1, &mlvl_lvf[0] ? (int)mlvl_lvf[2] : -1);   /* 11 konverzi = 11 argumentu */
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    if (&mlvl_aws_c[0]) n += snprintf(b + n, sizeof(b) - n, "   AWS2 Add #%d | AEWB Canon: post ok %d chyba %d straz %d | posledni REC: aewb pred %d po %d gmt %d | po postu st9 %d\n",
                  (int)k, (int)mlvl_aws_c[0], (int)mlvl_aws_c[1], (int)mlvl_aws_c[2], (int)mlvl_aws_c[3], (int)mlvl_aws_c[4], (int)mlvl_aws_c[6], (int)mlvl_aws_c[5]);   /* 8 konverzi = 8 argumentu */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, b, (size_t)(n > (int)sizeof(b) - 1 ? (int)sizeof(b) - 1 : n)); FIO_CloseFile(f); }
    if (!rcr_frz) return;
    const uint32_t cnt = rcr_i < RC_RN ? rcr_i : RC_RN, i0 = rcr_i - cnt;
    n = snprintf(b, sizeof(b), "RC70R kruh pro Add #%d (vzorku %d, vypis %d/%d):\n", (int)rcr_frz_add, (int)cnt, (int)(rcr_dumps + 1u), (int)RC_RDUMPS);
    for (uint32_t j = 0; j < cnt; j++) {
        const rcr_t *e = &rcr[(i0 + j) % RC_RN];
        n += snprintf(b + n, sizeof(b) - n, "RC70R %d %x %x %x %x %x %x %d\n", (int)e->t, (unsigned)e->c, (unsigned)e->p, (unsigned)e->cs, (unsigned)e->cbr, (unsigned)e->fen, (unsigned)e->s, (int)e->fc);
        if (n > (int)sizeof(b) - 110 || j + 1u == cnt) {   /* radek ≤ ~100 B ⇒ zapsat po davkach */
            FILE *g = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (g) { FIO_WriteFile(g, b, (size_t)(n > (int)sizeof(b) - 1 ? (int)sizeof(b) - 1 : n)); FIO_CloseFile(g); }
            n = 0;
        }
    }
    rcr_dumps++; rcr_i = 0; rcr_frz = 0;   /* kruh znovu od nuly (vzorky po Add patri dalsimu klipu) */
}
#undef b
#define b ks_dg1_log_b   /* [300] ve sdilenem scratch (KS1) */
static void dg1_log(uint32_t now)   /* UK8 C3: FX279 DG1 (driv inline v rl_task) */
{
    rc70_log(now);   /* RC70 (FX701–FX703) */
        if (dg_calls != dg_logged && !fx_pwr_ev && (*lvdbg_lvd->fio_ok)()) {   /* FX279: radek za kazde Add (DMA straz) */
            /* b[300]: KS1 */ dg_logged = dg_calls;   /* DG1: + cizi nechane kanaly, ukazatel ch6, cizi bezici po cekani, lv v okamziku haku */
            int n = snprintf(b, sizeof(b), "t=%d PL37 DMA straz Add #%d: zastaveno %d nasich kanalu (maska lo %x hi %x) | cizi nechano lo %x hi %x (ch6 %x), po cekani bezi lo %x hi %x | Add s cizim %d | celkem %d, kumul. maska %x %x, cekani max %d us | lv v haku %d\n",
                             (int)now, (int)dg_calls, (int)dg_last_n, (unsigned)dg_last_lo, (unsigned)dg_last_hi, (unsigned)dg_last_flo, (unsigned)dg_last_fhi, (unsigned)dg_f6p,
                             (unsigned)dg_last_rlo, (unsigned)dg_last_rhi, (int)dg_fn, (int)dg_aborts, (unsigned)dg_mask_lo, (unsigned)dg_mask_hi, (int)dg_wait_max, (int)dg_last_lv);
            FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, b, (size_t)(n > (int)sizeof(b) - 1 ? (int)sizeof(b) - 1 : n)); FIO_CloseFile(f); } }
}
#undef b
/* FL1 D3: automat rl_state REC logu LVR (driv konec smycky rl_task lvfix; podminky a poradi udalosti beze zmeny). Volani = kazdy tik
 * rl_task za kontrolou vypinace (po vypinaci se nevola). rl_state zustava v lvfix (cte ho info menu kitu). */
static void rls_step(int rec, uint32_t now)
{
    static int was = 0; static uint32_t t0 = 0, t_recend = 0;
    if (rec && !was && !(*lvdbg_lvd->rl_state)) {
        t0 = now; (*lvdbg_lvd->rl_state) = 1;
        lvr_ev(LVFIX_EV_LVR_START | LVFIX_EV_F_REC, now);
    }
    if (was && !rec) { t_recend = now; if ((*lvdbg_lvd->rl_state)) lvr_ev(LVFIX_EV_LVR_RECEND, now); }
    was = rec;
    if (!(*lvdbg_lvd->rl_state)) return;
    if ((*lvdbg_lvd->rl_state) == 2) {   /* PL67: zapis LVR nikdy behem REC — az 3 s po konci REC, po obnove FIRE (PL68) a klipu 1x1 po STOPPED (R0) */
        if (!rec && !pr_state && !r0_hold && t_recend && now - t_recend >= 3000u && !gui_menu_shown()) { lvr_ev(LVFIX_EV_LVR_WRITE, now); (*lvdbg_lvd->rl_state) = 0; }
        return;
    }
    lvr_ev(LVFIX_EV_LVR_RUN | (rec ? LVFIX_EV_F_REC : 0), now);
    if (now - t0 >= RL_MS || !rec) {
        lvr_ev(LVFIX_EV_LVR_END | (rec ? LVFIX_EV_F_REC : 0), now);
        (*lvdbg_lvd->rl_state) = 2;   /* PL67: jen sber, zapis po REC */
        if (!rec && !t_recend) t_recend = now;
    }
}
/* UK8 C3: dalsi logy / OSD lvfix pro kit (udalosti DIAG_EV >= LVFIX_EV_BOOTEND); tela = drivejsi kod lvfix beze zmeny */
static void x5_sess_log(uint32_t now); static void f10_tick(uint32_t now); static void apo_tick(uint32_t now); static void heapwatch_step(uint32_t now);   /* FL1 D3 (definice nize) */
static void hm_draw(uint32_t now); static void lvg2_tick(uint32_t now); static void x5d_file(void); static void x5r_tick(uint32_t now);
static void cz0_tick(uint32_t now); static void og0_tick(uint32_t now); static void cz5_tick(uint32_t now); static int ttlm_pre(void); static void ttlm_post(uint32_t t_end, int sz);
static void x0_tick(uint32_t now); static void ob_tick(uint32_t now); static void fx297_tick(uint32_t now); static void zb1_tick(uint32_t now); static void cz8_stop(void);   /* FL1 D7 */
static void hp_log(uint32_t now); static void hd1_tick(uint32_t now);
static void x5h_log(uint32_t now); static void x5z_zlog(uint32_t now); static void x5h_put(const char *b); static void hfrr_ssd_hook(uint32_t *regs);
static void lvg_log_k(uint32_t now, int src, uint32_t why, const char *what); static void c169_log_k(uint32_t now, const char *what); static void c169h_log_k(uint32_t now, const char *what);   /* FL1 D6 */
static void lad_off_log_k(uint32_t now, const char *what, uint32_t p); static void fx8_lad_log_k(uint32_t now, const char *what, uint32_t p); static void o4l_log_k(uint32_t now, uint32_t end);
static void a1a_log_on_k(uint32_t now); static void bs_ref_save_k(void); static void r1_log_k(uint32_t now); static void lck_log_k(uint32_t now); static void fx8_eeko_log_k(uint32_t now); static void ky_log_k(const char *why, uint32_t now); static void ky_flush_k(void); static void ky_cfg_log_k(uint32_t now);
static void og2_log_stop_k(uint32_t now, uint32_t kill); static void og2_log_nelze_k(uint32_t now, int cpi, int raw); static void og2_log_snelze_k(uint32_t now, uint32_t k, int r); static void og2_log_on_k(uint32_t now);
static void hz1_put(const char *b)   /* HZ1: vlastni rozpocet radku (FX780: sdileny strop a1a_put 100 dosel v 124 s => 1x1 bez radku); straze jako a1a_put */
{
    if (RECORDING || fx_pwr_ev) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
#define c ks_hz1_log_k_c   /* [220] ve sdilenem scratch (KS1) */
#define b ks_hz1_log_k_b   /* [300] ve sdilenem scratch (KS1) */
static void hz1_log_k(uint32_t now)   /* HZ1 (FX779/FX781): pulstisk = zoom (HZ5: 5x / 10x = hz_zt) — 1 radek ~1,5 s po navratu, pri zahozeni a pri blokaci (max 40 na zapnuti) */
{
    static uint32_t e0, b0, d0, k0, kind, t10, tb, nl;
    if (hz_nblk != k0 && nl < 40u) {   /* blokovano / zadna cesta: 1x za stisk */
        /* c[220]: KS1 */ k0 = hz_nblk; nl++;
        snprintf(c, sizeof(c), "t=%d HZ1 pulstisk BLOKOVANO #%d duvod %x | ds %d sada %d crop_zm %d cerno %d lv %d\n", (int)now, (int)hz_nblk, (unsigned)hz_why,
                 (int)lv_dispsize, (int)x5a1_wt, &crop_zm ? crop_zm : -1, (int)a1t_zb, lv ? 1 : 0);
        hz1_put(c);
    }
    const uint32_t ne = hz_n1 + hz_n5;
    if (ne != e0) { e0 = ne; kind = hz_mode; t10 = 0; }   /* novy vstup do 10x */
    if (hz_mode && !t10 && lv_dispsize == (int)hz_zt && (hz_mode == 1u || (&crop_zm && crop_zm && &crop_zm_done && (int32_t)((uint32_t)crop_zm_done - hz_t) >= 0)))
        t10 = now - hz_t + 1u;   /* + 1: 0 = cil jeste nevideny; 1x1: az po dokonceni crop_rec (celek je take ds 5) */
    if (hz_nback != b0) { b0 = hz_nback; tb = now | 1u; }
    const int drop = (hz_ndrop != d0);
    if (drop) d0 = hz_ndrop;
    if (!drop && !(tb && (int32_t)(now - tb) >= 1500)) return;   /* signed: tb = now | 1 (FX786: unsigned now - tb = -1 => logged at once) */
    if (!drop) tb = 0;
    if (nl >= 40u) return;
    nl++;
    /* b[300]: KS1 */
    snprintf(b, sizeof(b), "t=%d HZ1 pulstisk %dx %s #%d z %s: do %dx %d ms | %s: ds %d sada %d crop_zm %d cerno %d lv %d | z x1 %d z 1x1 %d navratu %d zahozeno %d\n",
             (int)now, (int)hz_zt, drop ? "ZAHOZENO" : "navrat", (int)ne, kind == 5u ? "1x1" : "x1", (int)hz_zt, t10 ? (int)(t10 - 1u) : -1, drop ? "ted" : "1,5 s po navratu",
             (int)lv_dispsize, (int)x5a1_wt, &crop_zm ? crop_zm : -1, (int)a1t_zb, lv ? 1 : 0, (int)hz_n1, (int)hz_n5, (int)hz_nback, (int)hz_ndrop);
    hz1_put(b);
}
#undef c
#undef b
#define b ks_zc1_log_k_b   /* [300] ve sdilenem scratch (KS1) */
static void zc1_log_k(uint32_t now)   /* ZC1 (FX784): 1 radek na prechod zoomu v 1x1 (kryt a1c) — po odkryti nebo 4 s po predani (max 30 na zapnuti) */
{
    static uint32_t n0, e0, tp, nl;
    if (zc_n != n0) { n0 = zc_n; tp = now | 1u; }
    const int end = (zc_tend != e0);
    if (end) e0 = zc_tend;
    if (!tp || !(end || (int32_t)(now - tp) > 4000) || nl >= 30u) return;   /* signed (tp = now | 1) */
    tp = 0; nl++;
    /* b[300]: KS1 */
    const int dn = &crop_zm_done ? crop_zm_done : 0;
    snprintf(b, sizeof(b), "t=%d ZC1 zoom %s #%d: predani crop_rec %d ms po klavese (%s) | crop_rec hotovo %d ms | odkryti %d ms | ds %d crop_zm %d a1 %d | KRYT2 prekresleni %d\n",
             (int)now, zc_kind == 1u ? "celek->5x" : zc_kind == 2u ? "celek->10x pulstisk" : "10x->celek", (int)zc_n, (int)(zc_td - zc_t0),
             zc_cov == 1u ? "pod krytem" : zc_cov == 2u ? "jiny kryt" : "BEZ krytu", dn ? (int)((uint32_t)dn - zc_t0) : -1,
             end ? (int)(zc_tend - zc_t0) : -1, (int)lv_dispsize, &crop_zm ? crop_zm : -1, a1a_st == A1A_ON ? 1 : 0, (int)ky_rd);
    hz1_put(b);
}
#undef b
/* RLS1 (17.12.2026): rl_task (ticky lvfix + prehravac + test, overlaye) neudelal pruchod 6 s => 1 zaznam z ctl_task: kde stoji (faze, uloha, navratove adresy ze
 * zasobniku) a stav vsech uloh cekajicich na semafor / mutex. Duvod: zamrz pod overlayem po menu nenechal v logu nic, protoze vsechny logy pise prave rl_task.
 * Jen cteni RAM + fio_append (fio_ok, DBG_LOG); po vypinaci a ve FOTO se nevola (ctl_task spi); max 3 za zapnuti. */
extern volatile uint32_t lvfix_rl_ph[] __attribute__((weak));
extern int kryt_active(void) __attribute__((weak));
static struct task *rst_tsk = 0;   /* rl_task (HDLOG = jeho uloha) */
static char rst_b[700];
static int rst_bt(char *o, int n)   /* navratove adresy rl_task od ulozeneho kontextu nahoru */
{
    const uint32_t *t = (const uint32_t *)rst_tsk; if (!t) return 0;
    const uint32_t lo = rst_tsk->stackStartAddr, hi = lo + rst_tsk->stackSize; uint32_t sp = 0;
    if (lo < 0x1000u || hi > 0x20000000u || hi <= lo) return snprintf(o, n, " zasobnik ? %x %x", (unsigned)lo, (unsigned)hi);
    for (int k = 16; k < 24 && !sp; k++) if (t[k] > lo && t[k] < hi && !(t[k] & 3u)) sp = t[k];   /* task->context (kolem +0x50) */
    int m = snprintf(o, n, " zasobnik %x..%x ctx %x:", (unsigned)lo, (unsigned)hi, (unsigned)sp), c = 0;
    for (uint32_t a = sp ? sp : lo; a < hi && c < 28 && m < n - 12; a += 4u) {
        const uint32_t v = MEM(a);
        if ((v & 3u) || !((v >= 0x1000u && v < 0x01000000u) || v >= 0xFF0C0000u)) continue;
        const uint32_t i = MEM(v - 4u);
        if ((i & 0xFF000000u) != 0xEB000000u && (i & 0xFFFFFFF0u) != 0xE12FFF30u) continue;   /* pred navratovou adresou je BL / BLX */
        m += snprintf(o + m, n - m, " %x", (unsigned)v); c++;
    }
    return m;
}
static void rst_step(uint32_t now)   /* ctl_task, 20x/s */
{
    static uint32_t v0 = 0, t0 = 0, tc = 0, n = 0; static int done = 0;
    if (!lvfix_dbgkit || !&lvfix_rl_ph[0]) return;
    const uint32_t v = lvfix_rl_ph[1];
    if (v != v0 || !t0 || now - tc > 1000u || RECORDING) { v0 = v; t0 = now | 1u; done = 0; }
    tc = now;
    if (done || n >= 3u || (int32_t)(now - t0) < 6000) return;
    done = 1; n++;
    FILE *f = fio_append("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    int m = snprintf(rst_b, sizeof(rst_b), "t=%d RLS1 %s rl_task stoji %d ms (faze %d) | lv %d pauza %d ds %d displej %d menu %d GUI %d | overlay %d druh %d od %d ms | OG2 st %d snimku %d | ceka obj %x duvod %d |",
                     (int)now, LVFIX_BUILD, (int)(now - t0), (int)lvfix_rl_ph[0], lv ? 1 : 0, LV_PAUSED ? 1 : 0, (int)lv_dispsize, display_is_on() ? 1 : 0, gui_menu_shown() ? 1 : 0, (int)MEM(0x26574u),
                     &kryt_active ? kryt_active() : -1, (int)ky_ke, (int)(now - ky_t0), (int)og2_st, (int)e3_done, rst_tsk ? (unsigned)rst_tsk->waitObjId : 0u, rst_tsk ? (int)rst_tsk->sleepReason : -1);   /* 17 konverzi = 17 argumentu */
    if (m > (int)sizeof(rst_b) - 1) m = (int)sizeof(rst_b) - 1;
    m += rst_bt(rst_b + m, (int)sizeof(rst_b) - 2 - m);
    if (m > (int)sizeof(rst_b) - 2) m = (int)sizeof(rst_b) - 2;
    rst_b[m++] = '\n'; FIO_WriteFile(f, rst_b, (size_t)m);
    m = snprintf(rst_b, sizeof(rst_b), "RLS1 ulohy na semaforu / mutexu (jmeno:stav/ceka):");
    for (int id = 1; id <= (int)task_max; id++) {
        tattr_t a; if (is_taskid_valid(1, id, &a) != 0 || (a.wait_id != 1 && a.wait_id != 5)) continue;
        if (m > (int)sizeof(rst_b) - 48) { FIO_WriteFile(f, rst_b, (size_t)m); m = 0; }
        m += snprintf(rst_b + m, sizeof(rst_b) - m, " %s:%d/%d", a.name ? a.name : "?", (int)a.state, (int)a.wait_id);
    }
    rst_b[m++] = '\n'; FIO_WriteFile(f, rst_b, (size_t)m); FIO_CloseFile(f);
}
static void dbgk_ev(int ev, uint32_t now)
{
    switch (ev & 0xFF) {
    case LVFIX_EV_BOOTEND: bf_bootend(); break;
    case LVFIX_EV_OSD:     dbg_osd_step(now); break;
    case LVFIX_EV_CON:     con_step(now); hz1_log_k(now); zc1_log_k(now); break;   /* + HZ1 (FX779), ZC1 (FX784) */
    case LVFIX_EV_PLY:     ply_write(); break;
    case LVFIX_EV_E2DUMP:  e7_dsave(pf_base_mid, e7_t0); e10_psave(0x4B600000u, e7_t0); e10_psave(0x50700000u, e7_t0); e31_ssave(); break;
    case LVFIX_EV_E7V:     e7_vsave(e7_t0); break;
    case LVFIX_EV_E2W:     e2_write(); break;
    case LVFIX_EV_DG1:     dg1_log(now); break;
    case LVFIX_EV_DGSNAP:  dgs_snap(); break;   /* RC70: uloha RscMgr, jen cteni */
    case LVFIX_EV_HDLOG:   rst_tsk = current_task; hd_log_step(now); break;
    case LVFIX_EV_P25:     p25_tick(now); break;
    case LVFIX_EV_C13X:    c13x_tick(now); break;
    case LVFIX_EV_TSR:     tsr_tick(now); break;
    case LVFIX_EV_AB1:     ab1_step(now); break;   /* FL3: AB1 recon (rl_task) */
    case LVFIX_EV_HF2:     hf2_ring_k(now); break;   /* FL3: HF2 kruh cropmarks (ho1_tick) */
    case LVFIX_EV_GD1:     gd1_tick(now); break;
    case LVFIX_EV_KIBOV:   kib_ov_tick(now); break;
    case LVFIX_EV_X5SESS:  x5_sess_log(now); break;      /* FL1 D3: recon / logy z ticku lvfix (a1_ticks, wd_step, rl_task, ctl_task, m0_tick) */
    case LVFIX_EV_F10:     f10_tick(now); break;
    case LVFIX_EV_APO:     apo_tick(now); break;
    case LVFIX_EV_HEAPW:   heapwatch_step(now); break;
    case LVFIX_EV_HM:      hm_draw(now); break;
    case LVFIX_EV_LVG2:    rst_step(now); lvg2_tick(now); break;          /* ctl_task (po fx_pwr_ev guardu) */
    case LVFIX_EV_X5D:     x5d_file(); break;
    case LVFIX_EV_X5R:     x5r_tick(now); break;
    case LVFIX_EV_CZ0:     cz0_tick(now); break;
    case LVFIX_EV_OG0:     og0_tick(now); break;
    case LVFIX_EV_CZ5:     cz5_tick(now); break;
    case LVFIX_EV_RLS:     rls_step((ev & LVFIX_EV_F_REC) ? 1 : 0, now); break;
    case LVFIX_EV_X0:      x0_tick(now); break;            /* FL1 D7: recon X0 / OB / E2 / ZB1 (m0_tick, a1_ticks) */
    case LVFIX_EV_OB:      ob_tick(now); break;
    case LVFIX_EV_FX297:   fx297_tick(now); break;
    case LVFIX_EV_ZB1:     zb1_tick(now); break;
    case LVFIX_EV_HP1:     hp_log(now); break;            /* ho1_tick (rl_task) */
    case LVFIX_EV_HD1:     hd1_tick(now); break;
    case LVFIX_EV_X5H:     x5h_log(now); break;            /* x5h_tick (m0_tick) */
    case LVFIX_EV_X5HZ:    x5z_zlog(now); break;           /* x5z_ztest (m0_tick) */
    }
}
static void x5_out1_hash(int k)
{
    for (int b = 0; b < 16; b++) { uint32_t h = 2166136261u, a = 0x485F0000u + (uint32_t)b * 0x11B00u; for (uint32_t i = 0; i < 0x11B00u; i += 256u) h = (h ^ MEM(a + i)) * 16777619u; x5o_h[k][b] = h; }
    x5o_n++;
}
static void m0_val(uint32_t a, uint8_t mem, uint32_t *v)
{
    *v = (mem || a < 0xC0000000u) ? MEM(a) : (uint32_t)shamem_read(a);
}
#define b ks_m0_write_b   /* [8192] ve sdilenem scratch (KS1) */
static void m0_write(uint32_t r6, uint32_t now)
{
    const m0_pred_t *pp = 0; for (unsigned i = 0; i < M0_NP; i++) if (m0_pred[i].r6804 == r6) pp = &m0_pred[i];
    char x5p[8] = ""; if (x5_act() >= 3270u) snprintf(x5p, sizeof(x5p), "P%d", (int)x5_ph());   /* X5T9: kazda faze dlazdic vlastni zaznam */
    char fn[48]; if (x5_act()) snprintf(fn, sizeof(fn), "ML/LOGS/M0_%08X_W%d%s%s%s%s.TXT", (unsigned)r6, (int)x5_act(), x5p, "", m0_sfx, lv_dispsize == 10 ? "_X10" : "");   /* FX171: x10 sady vlastni soubor (klic uz ds mel) */   /* X5L1s: m0_sfx „K1“ = po 2x kosi */   /* X5T1; X5T5 „B“ = Black_Bar */
    else if (m0_tb(r6)) snprintf(fn, sizeof(fn), "ML/LOGS/M0_%08X_B%X.TXT", (unsigned)r6, (unsigned)(shamem_read(0xC0F06014u) & 0xFFFFu));   /* HFRR: 3x3 x1 podle timer B */
    else snprintf(fn, sizeof(fn), lv_dispsize == 10 ? "ML/LOGS/M0_%08X_X10.TXT" : "ML/LOGS/M0_%08X.TXT", (unsigned)r6);   /* FX4: x10 = tentyz 6804 jako x5 */
    FILE *f = fio_create(fn); if (!f) return;
    /* b[8192]: KS1 */ int m = 0, ok = 0, bad = 0;
    m += snprintf(b + m, sizeof(b) - m, "M0 %s | 6804 %08x | %s | t=%d ms | ds %d | lvfix_on %d armed %d init_gate %d crop_preset %d\n",
                  LVFIX_BUILD, (unsigned)r6, pp ? pp->nm : "neznamy rezim (bez predikce)", (int)now, (int)lv_dispsize, (int)lvfix_on, (int)pset_armed, init_gate(),
                  &crop_preset_index ? crop_preset_index : -1);
    m += snprintf(b + m, sizeof(b) - m, "registr                    hodnota     predikce\n");
    for (unsigned k = 0; k < M0_NR; k++) {
        uint32_t v; m0_val(m0_regs[k].a, m0_regs[k].mem, &v);
        uint32_t pv = 0; int hp = 0;
        if (pp) for (int j = 0; pp->p[j][0]; j++) if (pp->p[j][0] == m0_regs[k].a) { pv = pp->p[j][1]; hp = 1; }
        int eq = hp && v == pv;
        if (hp) { if (eq) ok++; else bad++; }
        int nl = snprintf(b + m, sizeof(b) - m, "%s", m0_regs[k].nm); m += nl;   /* DryOS vsnprintf neumi %-26s (06.10.: tiskl „-26s“) */
        while (nl++ < 26 && m < (int)sizeof(b) - 1) b[m++] = ' ';
        m += snprintf(b + m, sizeof(b) - m, " %08x    %s%08x %s\n", (unsigned)v, hp ? "" : "--", hp ? (unsigned)pv : 0u, hp ? (eq ? "OK" : "!!") : "");
        if (m > (int)sizeof(b) - 200) { FIO_WriteFile(f, b, m); m = 0; }
    }
    /* predikce mimo seznam (RAM adresy jako 0x567E4 / 0x56934) */
    if (pp) for (int j = 0; pp->p[j][0]; j++) {
        int inl = 0; for (unsigned k = 0; k < M0_NR; k++) if (m0_regs[k].a == pp->p[j][0]) inl = 1;
        if (inl) continue;
        uint32_t v; m0_val(pp->p[j][0], 0, &v);
        int eq = v == pp->p[j][1]; if (eq) ok++; else bad++;
        m += snprintf(b + m, sizeof(b) - m, "%-26x %08x    %08x %s\n", (unsigned)pp->p[j][0], (unsigned)v, (unsigned)pp->p[j][1], eq ? "OK" : "!!");
    }
    /* okno histogramu (B1526) */
    {   uint32_t c = MEM(0x2D30Cu);
        if (c >= 0x1000u && c < 0x40000000u && !(c & 3u)) m += snprintf(b + m, sizeof(b) - m, "histogram ctx %x: x0 %d y0 %d w %d h %d\n", (unsigned)c,
            (int)MEM(c + 0xA0u), (int)MEM(c + 0xA4u), (int)MEM(c + 0xA8u), (int)MEM(c + 0xACu)); }
    /* te2 radky: x1 cd54, 720p d1dc, x5 dbd4 (+0x08..+0x64) */
    {   static const uint32_t te[3] = { 0x01E4CD54u, 0x01E4D1DCu, 0x01E4DBD4u }; static const char *const tn[3] = { "te2 x1 cd54", "te2 720p d1dc", "te2 x5 dbd4" };
        for (int t = 0; t < 3; t++) { m += snprintf(b + m, sizeof(b) - m, "%s:", tn[t]); for (uint32_t o = 0x08u; o <= 0x64u; o += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM((te[t] + o) | 0x40000000u)); m += snprintf(b + m, sizeof(b) - m, "\n"); } }   /* R1: necache alias (cachovany mohl ukazat starou kopii ARM) */
    /* zive kopie SSLT deskriptoru (0x567C8, 0x11C B) a master cfg (0x56910, 0x5C B) — R11 */
    m += snprintf(b + m, sizeof(b) - m, "SSLT S 567C8:"); for (uint32_t o = 0; o < 0x11Cu; o += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM(0x567C8u + o));
    m += snprintf(b + m, sizeof(b) - m, "\nmcfg 56910:"); for (uint32_t o = 0; o < 0x5Cu; o += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM(0x56910u + o));
    m += snprintf(b + m, sizeof(b) - m, "\nSSLT hook (FIRE, jen lvfix_on): n %d", (int)ssl_n);
    for (uint32_t i = 0; i < ssl_n && i < SSL_N; i++) m += snprintf(b + m, sizeof(b) - m, " [t %d 6804 %x ds %d S %x +1C %d]", (int)ssl_t[i], (unsigned)ssl_68[i], (int)ssl_ds[i], (unsigned)ssl_src[i], (int)ssl_w[i][7]);
    m += snprintf(b + m, sizeof(b) - m, "\nPREDIKCE: %d OK, %d LISI (!!)\n", ok, bad);
    if (hfrr_x1(r6)) {   /* HFRR */
        FIO_WriteFile(f, b, m); m = 0;
        {   const int ab = &crop_mood_hfr ? crop_mood_hfr(2) : 0, h34 = &crop_mood_hfr ? crop_mood_hfr(3) : 0;
            m += snprintf(b + m, sizeof(b) - m, "HFRR crop_rec radek Frame rate (0 = nativ): A %d B %d HEAD3 %x HEAD4 %x | cil fps x1000 %d | fps z casovacu %d\n",
                          ab >> 16, ab & 0xFFFF, h34 >> 16, h34 & 0xFFFF, &crop_mood_hfr ? crop_mood_hfr(0) : -1, fps_get_current_x1000()); }
        int nd = 0; for (uint32_t k = 0; k < 124u; k++) if (hfrr_ssd[k] != MEM(HFRR_K1 + 4u * k)) nd++;
        m += snprintf(b + m, sizeof(b) - m, "HFRR x1 SSDEV slot n %d t %d d %x | lisi proti ROM k1 %x: %d slov (+off zivy/ROM):", (int)hfrr_n, (int)hfrr_t, (unsigned)hfrr_d, (unsigned)HFRR_K1, hfrr_n ? nd : -1);
        if (hfrr_n) for (uint32_t k = 0; k < 124u && m < (int)sizeof(b) - 300; k++) if (hfrr_ssd[k] != MEM(HFRR_K1 + 4u * k))
            m += snprintf(b + m, sizeof(b) - m, " +%x %x/%x", (unsigned)(4u * k), (unsigned)hfrr_ssd[k], (unsigned)MEM(HFRR_K1 + 4u * k));
        m += snprintf(b + m, sizeof(b) - m, "\nHFRR slot (+0x000..+0x1EC):");
        for (uint32_t i = 0; i < 124u; i++) m += snprintf(b + m, sizeof(b) - m, "%s %x", (i & 7u) ? "" : "\n ", (unsigned)hfrr_ssd[i]);
        m += snprintf(b + m, sizeof(b) - m, "\n");
    }
    else if (video_mode_resolution == 1 && lv_dispsize == 1 && !x5_act()) {   /* HP1R (28.11.): slot SSDEV v Canon 720p proti ROM k2 0xFF93FC90 (klic HP1: w0 2, +144 = +164 = 720, +188 650) */
        FIO_WriteFile(f, b, m); m = 0;
        const uint32_t k2 = 0xFF93FC90u;
        int nd = 0; for (uint32_t k = 0; k < 124u; k++) if (hfrr_ssd[k] != MEM(k2 + 4u * k)) nd++;
        m += snprintf(b + m, sizeof(b) - m, "HP1R 720p SSDEV slot n %d t %d d %x zachyceno v 720p %d | w0 %d 13C %d 144 %d 150 %d 164 %d 178 %x 188 %d | lisi proti ROM k2 %x: %d slov (+off zivy/ROM):",
                      (int)hfrr_n, (int)hfrr_t, (unsigned)hfrr_d, (int)hfrr_vr, (int)hfrr_ssd[0], (int)hfrr_ssd[0x13Cu / 4u], (int)hfrr_ssd[0x144u / 4u], (int)hfrr_ssd[0x150u / 4u],
                      (int)hfrr_ssd[0x164u / 4u], (unsigned)hfrr_ssd[0x178u / 4u], (int)hfrr_ssd[0x188u / 4u], (unsigned)k2, hfrr_n ? nd : -1);
        if (hfrr_n) for (uint32_t k = 0; k < 124u && m < (int)sizeof(b) - 300; k++) if (hfrr_ssd[k] != MEM(k2 + 4u * k))
            m += snprintf(b + m, sizeof(b) - m, " +%x %x/%x", (unsigned)(4u * k), (unsigned)hfrr_ssd[k], (unsigned)MEM(k2 + 4u * k));
        m += snprintf(b + m, sizeof(b) - m, "\n");
    }
    if (x5t0_on) {   /* X5T0 */
        FIO_WriteFile(f, b, m); m = 0;
        m += snprintf(b + m, sizeof(b) - m, "X5T9 AW7 A %d B %d c7 %d tof %d %d wt %d | AWD vystupA L %d R %d vystupB L %d R %d | j0 mimo %d | dt AW7->AWD %d..%d us | ev",
            (int)x5_w7[0], (int)x5_w7[1], (int)x5_c7, (int)x5_tof[0], (int)x5_tof[1], (int)x5_wt, (int)x5_dq[0][0], (int)x5_dq[0][1], (int)x5_dq[1][0], (int)x5_dq[1][1],
            (int)x5_j0bad, (int)(x5_dtmin == 0xFFFFFFFFu ? -1 : (int)x5_dtmin), (int)x5_dtmax);
        m += snprintf(b + m, sizeof(b) - m, " | X5T11 kopie ok %d stara %d timeout %d skip %d fail %d trvani %d..%d (posl %d) us zamek posl %d max %d us fn %d",
            (int)x5cp_n, (int)x5cp_stale, (int)x5cp_to, (int)x5cp_skip, (int)x5cp_fail, (int)(x5cp_min == 0xFFFFFFFFu ? -1 : (int)x5cp_min), (int)x5cp_max, (int)x5cp_last, (int)x5cp_lk_last, (int)x5cp_lk_max,
            (&edmac_copy_rectangle_cbr_start && &edmac_memcpy_res_lock) ? 1 : 0);
        for (uint32_t q = (x5_evn > 32u ? x5_evn - 32u : 0u); q < x5_evn; q++) { uint8_t e = x5_ev[q & 31u];
            if (e & 0x80u) m += snprintf(b + m, sizeof(b) - m, " W%s%s", (e & 2u) ? "B" : "A", (e & 1u) ? "R" : "L");   /* %c v DryOS snprintf tiskne 1. argument (FX116) */
            else m += snprintf(b + m, sizeof(b) - m, " D%s%s%s", (e & 4u) ? "B" : "A", (e & 2u) ? "B" : "A", (e & 1u) ? "R" : "L"); }
        m += snprintf(b + m, sizeof(b) - m, "\n");
        m += snprintf(b + m, sizeof(b) - m, "X5T13 T-A tab5 %d/%d/%d/%d on %d set %d rest %d bad %d ulozeno %d/%d | X5T14 off1b %d\n"
            "X5T15 V0b inst %d uninst %d bad %d obj %x mat %x | joby %d done %d prava %d skip %d fail %d visi %d r %d | dtL %d..%d (posl %d) dtR %d..%d (posl %d) us\n"
            "X5T16 AB sslt %d cteni %d bad %d skip %d | zivy S B-A L0 %x L1 %x | 1-shot %d strazce %d osa %d\n", (int)MEM(X5TA_TAB), (int)MEM(X5TA_TAB + 4u), (int)MEM(X5TA_TAB + 8u), (int)MEM(X5TA_TAB + 12u),
            (int)x5ta_on, (int)x5ta_set, (int)x5ta_rest, (int)x5ta_bad, (int)x5ta_sv[0], (int)x5ta_sv[1], (int)x5_ssd_off1b,
            (int)x5d_inst, (int)x5d_uninst, (int)x5d_bad, (unsigned)x5d_obj, (unsigned)(x5d_obj ? MEM(x5d_obj + 0x10u) : 0u), (int)x5d_js, (int)x5d_n, (int)x5d_n2, (int)x5d_skip, (int)x5d_fail, (int)x5d_hang, (int)x5d_r,
            (int)(x5d_dlmin == 0xFFFFFFFFu ? -1 : (int)x5d_dlmin), (int)x5d_dlmax, (int)x5d_dl, (int)(x5d_drmin == 0xFFFFFFFFu ? -1 : (int)x5d_drmin), (int)x5d_drmax, (int)x5d_dr,
            (int)x5ab_sl, (int)x5ab_n, (int)x5ab_bad, (int)x5ab_skip, (unsigned)(MEM(0x567C8u + 0xA4u) - MEM(0x567C8u + 0x90u)), (unsigned)(MEM(0x567C8u + 0xA8u) - MEM(0x567C8u + 0x94u)),
            (int)x5d_shot, (int)x5d_resc, (int)x5d_tl_n);
        { uint32_t ty, cap, st = x5_stage(&ty), qn = x5_jobq(&cap);   /* X5L1c */
          m += snprintf(b + m, sizeof(b) - m, "X5L1c slot L1 sub %d live %d rb +40 %x +60 %x +13C %d +150 %d | stav %d (typ %d) fronta %d/%d | joby %d posun %d\n",
              (int)x5l1_sub, (int)x5l1_live, (unsigned)x5l1_rb[0], (unsigned)x5l1_rb[1], (int)x5l1_rb[2], (int)x5l1_rb[3], (int)st, (int)ty, (int)qn, (int)cap, (int)x5j_all, (int)x5l1_n); }
        if (x5d_tl_n) {   /* X5T16 osa 1-shot */
            m += snprintf(b + m, sizeof(b) - m, "X5T16 osa (dt us od 1. udalosti, udalost, hodnota):");
            for (uint32_t q = 0; q < x5d_tl_n && q < 48u; q++) m += snprintf(b + m, sizeof(b) - m, " %d/%d/%x", (int)(x5d_tl[q][0] - x5d_tl[0][0]), (int)x5d_tl[q][1], (unsigned)x5d_tl[q][2]);
            m += snprintf(b + m, sizeof(b) - m, "\nX5T16 EEKO 0x41E806F0 pred:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ek1[k]);
            m += snprintf(b + m, sizeof(b) - m, "\n  po kicku:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ek3[k]);
            m += snprintf(b + m, sizeof(b) - m, "\n  strazce:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ekw[k]);
            m += snprintf(b + m, sizeof(b) - m, "\n");
        }
        m += snprintf(b + m, sizeof(b) - m, "X5T8b fc %d okno subst %d AW prava %d leva %d faze %d | X5T7 job hak %d n %d prava %d leva %d vraceno %d j0 %x j6 %x h85 %x | X5T5 bb vol %d zapis %d znovu %d pred 38 %x 88 %x | X5T2 bars %d dev_mv %d | X5T1 req %d apl %d te2 %d act %d | sslt stin n %d (ign %d) | ssd sub %d miss %d pred150 %d | te2 radku %d set %d rest %d | hist set %d fix %d now %d,%d,%d,%d\n",
            (int)x5_fc, (int)x5_wsub, (int)x5_aw_r, (int)x5_aw_l, 0, x5j_ret, (int)x5j_n, (int)x5j_r, (int)x5j_l, (int)x5j_undo, (unsigned)x5j_j0, (unsigned)x5j_j6, (unsigned)x5j_h85,
            -1, (int)x5bb_n, (int)x5bb_re, (unsigned)x5bb_pre38, (unsigned)x5bb_pre88, (int)x5b_n, (int)x5_dev_mv, &crop_x5_w_req ? crop_x5_w_req : -1, &crop_x5_w ? crop_x5_w : -1, (int)x5t_w, (int)x5_act(), (int)x5_sl_n, (int)x5_sl_ign, (int)x5_ssd_sub, (int)x5_ssd_miss,
            (int)x5_ssd_pre150, (int)x5t_n, (int)x5t_set, (int)x5t_rest, (int)x5h_set, (int)x5h_fix,
            (int)MEM(MEM(0x2D30Cu) + 0xA0u), (int)MEM(MEM(0x2D30Cu) + 0xA4u), (int)MEM(MEM(0x2D30Cu) + 0xA8u), (int)MEM(MEM(0x2D30Cu) + 0xACu));
        x5_out1_hash(1);
        m += snprintf(b + m, sizeof(b) - m, "X5T2b OSA (t req apl te2 act 04A08 1A00C 11394 110C0 1192C hist_y1 dev_mv ssd sslt), n %d:\n", (int)x5r_n);
        for (uint32_t q = (x5r_n > X5R_N ? x5r_n - X5R_N : 0); q < x5r_n; q++) { const x5r_t *r = &x5r[q % X5R_N];
            m += snprintf(b + m, sizeof(b) - m, " %d %d %d %d %d %x %x %x %x %x %d %d %d %d\n", (int)r->t, (int)r->req, (int)r->apl, (int)r->te2, (int)r->act, (unsigned)r->a08,
                (unsigned)r->r1a, (unsigned)r->r94, (unsigned)r->r10c0, (unsigned)r->r1192c, (int)r->rhist, (int)r->dmv, (int)r->ssd, (int)r->sl);
            if (m > (int)sizeof(b) - 300) { FIO_WriteFile(f, b, m); m = 0; } }
        m += snprintf(b + m, sizeof(b) - m, "X5T1c OUT1 ocas 0x485F0000..0x4870B000 (16 bloku, 2 vzorky ~1 s, n %d) zmeneno:", (int)x5o_n);
        for (int bb = 0; bb < 16; bb++) m += snprintf(b + m, sizeof(b) - m, " %d", x5o_h[0][bb] != x5o_h[1][bb]);
        m += snprintf(b + m, sizeof(b) - m, " | h1 %x %x %x %x\n", (unsigned)x5o_h[1][0], (unsigned)x5o_h[1][1], (unsigned)x5o_h[1][8], (unsigned)x5o_h[1][15]);
        m += snprintf(b + m, sizeof(b) - m, "X5T0 SSDEV slot d %x n %d t %d (+0x000..+0x1EC):", (unsigned)x5_ssd_d, (int)x5_ssd_n, (int)x5_ssd_t);
        for (uint32_t i = 0; i < 124u; i++) m += snprintf(b + m, sizeof(b) - m, "%s %x", (i & 7u) ? "" : "\n ", (unsigned)x5_ssd[i]);
        m += snprintf(b + m, sizeof(b) - m, "\nX5T0 te2 dbd4 (+0x00..+0xFC):");
        for (uint32_t o = 0; o < 0x100u; o += 4u) m += snprintf(b + m, sizeof(b) - m, "%s %x", (o & 0x1Fu) ? "" : "\n ", (unsigned)MEM((0x01E4DBD4u + o) | 0x40000000u));   /* R1: necache alias */
        m += snprintf(b + m, sizeof(b) - m, "\nX5T0 SetEDmac (ch n adresa flags desk: off1a off1b off2a off2b off3 xa xb ya yb xn yn):\n");
        for (int c = 0; c < X5_SED_N; c++) {
            if (!x5_sed_n[c]) continue;
            m += snprintf(b + m, sizeof(b) - m, " ch %x n %d a %x fl %x p %x:", c, (int)x5_sed_n[c], (unsigned)x5_sed_a[c], (unsigned)x5_sed_fl[c], (unsigned)x5_sed_p[c]);
            for (int k = 0; k < 11; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5_sed_w[c][k]);
            m += snprintf(b + m, sizeof(b) - m, "\n");
            if (m > (int)sizeof(b) - 300) { FIO_WriteFile(f, b, m); m = 0; }
        }
    }
    FIO_WriteFile(f, b, m); FIO_CloseFile(f);
    /* X5D (11.10.2026): VYPIS OBRAZU pri siroke sade — develop OUT (= ML „HD buffer“, REG_EDMAC_WRITE_HD_ADDR 0xC0F04A08) W×768 UYVY a LCD buffer 720×480.
     * Otazka: je vyvolany obraz CELY a spravny (pak je chyba jen v LCD vetvi — radkova pamet orezu ~2048 px, FX108)? Bere se buffer, do ktereho se PRAVE NEPISE. */
    uint32_t w = x5_act();
    if (w && lv_dispsize != 10 && !(x5w_find(w) && x5w_find(w)->at)) {   /* FX172: a1T — M0 jen v zive fazi (stlaceny vyrez), 2× 4 MB zbytecne */   /* FX171: v x10 develop pise jinam (1152×768, 04A08) ⇒ vypis = stary obsah pameti (x10_pink SYNTEZA) — nezapisovat 2,5 MB zbytecne */
        const x5w_t *de = x5w_find(w); uint32_t sww = de ? (de->lw ? de->lw : de->sw) : w;
        uint32_t a08 = MEM(0xC0F04A08u) & 0x0FFFFFFFu, sz = sww * 2u * 768u, A, B;
        if (de && (de->sw == 3264u || de->tile)) { A = 0x0C580000u; B = 0x11680000u; } else { A = 0x0EE00000u; B = 0x14000000u; }   /* DEVA/DEVB (relokace = podminka pya_apply) / nativ sel 0xD A/B */
        uint32_t src = (a08 >= A && a08 < A + sz + 0x10000u) ? B : A;
        if (de && de->tile && de->tile < 12u) src = 0x0C582000u;   /* X5T7: spolecny buffer X = DEVA_BASE + 0x2000 (X5T15 V0b ma A/B) */
        char x5p[8] = ""; if (w >= 3270u) snprintf(x5p, sizeof(x5p), "P%d", (int)x5_ph());
        char fn2[48]; snprintf(fn2, sizeof(fn2), "ML/LOGS/X5DEV%d%s%s%s.YUV", (int)w, x5p, "", m0_sfx);
        FILE *g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)(src | 0x40000000u), sz); FIO_CloseFile(g); }
        if (de && ((de->tile >= 8u && de->tile <= 9u) || de->tile >= 12u)) {   /* X5T9 2buf: i buffer B (DEVB_BASE + 0x2000); X5T15 V0b: druhy z A/B */
            snprintf(fn2, sizeof(fn2), "ML/LOGS/X5DEV%d%sb.YUV", (int)w, x5p);
            uint32_t sb2 = (de->tile >= 12u) ? ((src == A) ? B : A) : 0x11682000u;
            g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)(sb2 | 0x40000000u), sz); FIO_CloseFile(g); }
        }
        struct vram_info *lv5 = get_yuv422_vram(); uint32_t lcd = lv5 ? (uint32_t)lv5->vram : 0u;   /* ML: aktualne zobrazovany LV buffer */
        snprintf(fn2, sizeof(fn2), "ML/LOGS/X5LCD%d%s.YUV", (int)w, m0_sfx);
        if (lcd >= 0x40000000u && lcd < 0x60000000u) { g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)lcd, 720u * 480u * 2u); FIO_CloseFile(g); } }
        /* X5L1d L1DUMP: PASIVNI dump pyramidy L0 (784 r.) a L1 (392 r.) × roztec 5888 B (A + B na +0xB80) z adres
         * posledni zpravy cmd3 (x5py_adr, pred posunem L1) ⇒ offline: cerna L1 vs L0 (H1 L1 tma ≈ 2048 / H2 ≤ 64). Jen rezimy s AB (3279, 3285–3287). */
        if (de && de->ab && x5py_n) {
            uint32_t a0 = x5py_adr[0] & 0x1FFFFFFFu, a1 = x5py_adr[2] & 0x1FFFFFFFu, s0 = 784u * 5888u, s1 = 392u * 5888u;
            snprintf(fn2, sizeof(fn2), "ML/LOGS/X5PYR%d%s.TXT", (int)w, m0_sfx);
            g = fio_create(fn2);
            if (g) { char h[256]; int hn = snprintf(h, sizeof(h), "X5L1d %s w %d | zprav %d | L0..L4 A/B %x %x %x %x %x %x %x %x %x %x | L0 784 r L1 392 r roztec 5888 B (B na +0xB80)\n",
                         LVFIX_BUILD, (int)w, (int)x5py_n, (unsigned)x5py_adr[0], (unsigned)x5py_adr[1], (unsigned)x5py_adr[2], (unsigned)x5py_adr[3], (unsigned)x5py_adr[4],
                         (unsigned)x5py_adr[5], (unsigned)x5py_adr[6], (unsigned)x5py_adr[7], (unsigned)x5py_adr[8], (unsigned)x5py_adr[9]);
                     FIO_WriteFile(g, h, hn); FIO_CloseFile(g); }
            if (a0 >= 0x00100000u && a0 + s0 < 0x20000000u) { snprintf(fn2, sizeof(fn2), "ML/LOGS/X5L0_%d%s.BIN", (int)w, m0_sfx); g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)(a0 | 0x40000000u), s0); FIO_CloseFile(g); } }
            if (a1 >= 0x00100000u && a1 + s1 < 0x20000000u) { snprintf(fn2, sizeof(fn2), "ML/LOGS/X5L1_%d%s.BIN", (int)w, m0_sfx); g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)(a1 | 0x40000000u), s1); FIO_CloseFile(g); } }
        }
    }
}
#undef b
static void m0_rec(uint32_t now)   /* UK8 C3b: M0 — 1× zapis kazdeho noveho rezimu LV (driv konec m0_tick; kit) */
{
    if (!DBG(DBG_M0) || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || ser_on || (*lvdbg_lvd->ps).on) { m0_since = 0; return; }
    uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u), key = r6 ^ (lv_dispsize == 10 ? 0x80000000u : 0u) ^ (x5_act() * 0x9E3779B1u) ^ (x5_act() >= 3270u ? (x5_ph() + 1u) << 24 : 0u)
                 ^ (m0_tb(r6) ? ((uint32_t)shamem_read(0xC0F06014u) & 0xFFFFu) << 4 : 0u);   /* HFRR: 3x3 x1 — kazdy Frame rate (timer B) vlastni zaznam */   /* X5T9: faze; FX4: x10; X5T2b: KAZDA sirka vlastni zaznam; X5T5: s Black_Bar zvlast */
    if (key != m0_cur) { m0_cur = key; m0_since = now ? now : 1u; return; }
    { static uint32_t x5o_since = 0; if (m0_since && now - m0_since >= 2000u && x5o_since != m0_since && x5t0_on) { x5o_since = m0_since; x5_out1_hash(0); } }   /* X5T1c: 1. vzorek ~1 s pred zapisem */
    if (!m0_since || now - m0_since < 3000u) return;
    for (int i = 0; i < m0_nseen; i++) if (m0_seen[i] == key) return;
    if (m0_nseen >= M0_SEEN || !(*lvdbg_lvd->fio_ok)()) return;
    m0_seen[m0_nseen++] = key;
    m0_write(r6, now);
}
#define b ks_x5_sess_log_b   /* [560] ve sdilenem scratch (KS1) */
static void x5_sess_log(uint32_t now)
{
    int on = lv && !LV_PAUSED && !RECORDING && !fx_pwr_ev && &crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5) && lv_dispsize == 5;   /* CZ1: + 3.5K */
    if (!on) { x5ss_t = 0; x5ss_st = 0; return; }
    if (x5ss_st >= 3u || x5ss_n >= 20u) return;
    if (!x5ss_t) { x5ss_t = now ? now : 1u; x5ss_st = 1; return; }
    uint32_t S = MEM(0x25E50u), al = (S >= 0x1000u && S < 0x40000000u && !(S & 3u)) ? MEM(S + 0xCCu) : 0u;
    if (x5ss_st == 1u && now - x5ss_t >= 2000u) { x5ss_a0 = al; x5ss_st = 2; return; }
    if (x5ss_st != 2u || now - x5ss_t < 3000u) return;
    x5ss_st = 3; x5ss_n++;
    if (!(*lvdbg_lvd->fio_ok)()) return;   /* FX193 */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    /* b[560]: KS1 */ int n = snprintf(b, sizeof(b), "t=%d FX168 X5 sezeni %d (%s): x5_act %d crop_x5_w %d req %d x5t_w %d | okno 383D4 %x 383DC %x a1win %d hy1 %d | SSLT vyska subst %d | L1 n1 %d skip %d | alloc %d/s | 6804 %x\n",
                         (int)now, (int)x5ss_n, LVFIX_BUILD, (int)x5_act(), &crop_x5_w ? crop_x5_w : -1, &crop_x5_w_req ? crop_x5_w_req : -1, (int)x5t_w,
                         (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), &crop_x5_a1win ? crop_x5_a1win : -1, 0, (int)x5hh_sl,
                         &crop_edo_n1 ? crop_edo_n1 : -1, -1, (int)(al - x5ss_a0), (unsigned)shamem_read(0xC0F06804u));
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;   /* FX196: static 400 + orez */
    if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    {   uint32_t c2 = MEM(0x2D30Cu), hy = (c2 >= 0x1000u && c2 < 0x20000000u && !(c2 & 3u)) ? MEM(c2 + 0xACu) : 0xFFFFu;   /* FX193: ramovani = zaznam (predikce README) */
        n = snprintf(b, sizeof(b), "t=%d FX193 RAMOVANI sada %d zaznam %x (apl %x, te2 %x) out %d/%d hist y1 %d | LCD 11930 %x 11934 %x 112C8 %x 11308 %x 118B0 %x 11304 %x 11310 %x | K5 V var %d vup %d nd %x | mlv_lite %dx%d @ %d,%d | tab %d miss %d\n",
                     (int)now, (int)x5t_w, &crop_x5_rec_req ? (unsigned)crop_x5_rec_req : 0u, &crop_x5_rec ? (unsigned)crop_x5_rec : 0u, (unsigned)x5t_rec, (int)x5t_out, (int)x5_out_eff(), (int)hy,
                     (unsigned)shamem_read(0xC0F11930u), (unsigned)shamem_read(0xC0F11934u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (unsigned)shamem_read(0xC0F118B0u),
                     (unsigned)shamem_read(0xC0F11304u), (unsigned)shamem_read(0xC0F11310u), (int)k5_lcdv, (int)k5_vup_n, (unsigned)k5_vup_nd,
                     &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1, (int)x5rc_n, (int)x5rc_miss);
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    FIO_CloseFile(f);
}
#undef b
static int ttlm_pre(void)
{
    tm_ok = 0;
    if (!RECORDING || fx_pwr_ev || !hd_tstop || r5_keep || !lvfix_tgt13()) return 0;
    tm_s0 = hd_tstop; tm_n0 = sw_n; tm_t0 = (uint32_t)get_us_clock(); tm_ok = 1;
    return 0;
}
static void ttlm_post(uint32_t t_end, int sz)
{
    if (!tm_ok) return;
    tm_ok = 0;
    const uint32_t rs = tm_t0 - tm_s0, dur = t_end - tm_t0, ov = (sw_n != tm_n0) ? 1u : 0u, er = sz < 0 ? 1u : 0u;
    if (rs > 100000u || dur > 200000u) return;
    tm_all++; tm_tab[ov][er]++;
    { uint32_t k = rs / 2000u; if (k > 23u) k = 23u; tm_hs[k]++; }
    { uint32_t k = dur / 2000u; if (k > 23u) k = 23u; tm_hd[k]++; }
    if (er && tm_evn < 8u) { const uint32_t i = tm_evn++; tm_ev[i][0] = rs; tm_ev[i][1] = dur; tm_ev[i][2] = ov; tm_ev[i][3] = (uint32_t)sz; tm_ev[i][4] = sw_n - tm_n0; tm_ev[i][5] = tm_all; }
}
static void apo_tick(uint32_t now)   /* rl_task 1×/s: citace APO2 do BOOTFIX (po detekci fio_ok = 0 ⇒ nic) */
{
    if (apo_seen == apo_logged || (apo_log_t && now - apo_log_t < 10000u) || !(*lvdbg_lvd->fio_ok)()) return;
    apo_logged = apo_seen; apo_log_t = now ? now : 1u;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[120]; int n = snprintf(b, sizeof(b), "t=%d APO2 Auto power off prop: seen %d last %d zero %d | GUI 93 %d\n", (int)now, (int)apo_seen, (int)apo_last, (int)apo_zero, (int)apo_93);
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
#define b ks_f10_tick_b   /* [280] ve sdilenem scratch (KS1) */
static void f10_tick(uint32_t now)
{
    if (!(lv && !LV_PAUSED && lv_dispsize == 10 && !RECORDING && !gui_menu_shown() && is_movie_mode() && x5_full(x5_act()))) { f10_t = 0; f10_done = 0; return; }
    const uint32_t w = &crop_x5_wn10 ? (uint32_t)crop_x5_wn10 : 0u, e = &crop_edo_n1 ? (uint32_t)crop_edo_n1 : 0u;
    if (f10_done) return;
    if (!f10_t) { f10_t = now | 1u; f10_w0 = w; f10_e0 = e; return; }
    if (now - f10_t < 2000u) return;
    f10_done = 1; f10_n++;
    /* b[280]: KS1 */
    snprintf(b, sizeof(b), "t=%d FX171 F10 x10 #%d: 383D4 %x 383DC %x (X5C1 822a8129/85428254, sada 1635 822a800e/84a281b1) | crop_f10 %d | haky za %d ms: wn10 %d edo %d\n",
             (int)now, (int)f10_n, (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), &crop_f10 ? crop_f10 : -1, (int)(now - f10_t), (int)(w - f10_w0), (int)(e - f10_e0));
    a1a_put(b);
}
#undef b
#define hb ks_hm_draw_hb   /* [240] ve sdilenem scratch (KS1) */
static void hm_draw(uint32_t now)
{
    static uint32_t drawn = 0;
    if (sw_n != hm_sw_last) { hm_sw_last = sw_n; hm_sw_t = now; }
    const char *why = 0; uint32_t since = 0;
    if (hm_kt && !RECORDING && !hm_ks && now - hm_kt >= 4000u && now - hm_kt < 120000u && lv && !gui_menu_shown()) { why = "A start"; since = hm_kt; }
    else if (RECORDING && SK_MODE() && hm_sw_t && now - hm_sw_t >= 2000u) { why = "B frames"; since = hm_sw_t; }
    else if (hm_ks && RECORDING && now - hm_ks >= 6000u) { why = "C stop"; since = hm_ks; }
    if (!why || !lvfix_dbgkit || now - drawn < 500u) return;   /* U13: bez debug kitu nic nekreslit */
    drawn = now; hm_n++;
    if (hm_logged != since && !RECORDING) {   /* HM2 (FX554 [M] „HANG A“ bez stopy v logu): 1 radek za epizodu (mimo REC, x5h_put = fio_ok + jen debug kit) */
        /* hb[240]: KS1 */ hm_logged = since;
        snprintf(hb, sizeof(hb), "t=%d HM2 HANG %s %d ms od klavesy %d | REC %d lv %d pau %d menu %d rr %d pr %d pl %d | 1x1 REC ok %d ne %d (odmitnuto vc. lupy %d) | x5 %d ds %d zm %d\n",
                 (int)now, why, (int)(now - since), (int)hm_lk, (int)RECORDING, (int)lv, (int)LV_PAUSED, (int)gui_menu_shown(), rr_busy(now), (int)pr_state, (int)(*lvdbg_lvd->ps).on,
                 (int)r0_nok, (int)r0_nno, (int)a1a_nrec, (int)x5_act(), (int)lv_dispsize, (&crop_zm && crop_zm) ? 1 : 0);
        x5h_put(hb); }
    uint32_t dev = MEM(0x39960u + 4u), s50 = 0xFFu, s4c = 0xFFu;   /* SD: reference_SD_cteni_zamceny_priznak_sdReadBlk */
    if (dev >= 0x1000u && dev < 0x20000000u) { s50 = MEM(dev + 0x50u); s4c = MEM(dev + 0x4Cu); }
    int fnt = FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK);
    bmp_printf(fnt, 0,  60, "%s HANG %s %ds #%d                    ", LVFIX_BUILD, why, (int)((now - since) / 1000u), (int)hm_n);
    bmp_printf(fnt, 0,  84, "REC %d lv %d pau %d menu %d rr %d bs %d pr %d pl %d    ", (int)RECORDING, (int)lv, (int)LV_PAUSED, (int)gui_menu_shown(),
               rr_busy(now), (int)bs_active, (int)pr_state, (int)(*lvdbg_lvd->ps).on);
    bmp_printf(fnt, 0, 108, "sw %d (+%d) rs %d hd %d hsk %d          ", (int)sw_n, (int)(sw_n - hm_sw0), (int)rs_n, (int)hd_n, (int)hd_skip);
    bmp_printf(fnt, 0, 132, "early %d ab %d/%d to %d sk %d rsk %d       ", (int)sw_early, (int)sw_ab, (int)sw_abf, (int)sw_to, (int)sk_n, (int)rs_sk);
    bmp_printf(fnt, 0, 156, "ch4 %x p %x dev %d fz %d 6804 %x   ", (unsigned)MEM(0xC0F04400u), (unsigned)MEM(0xC0F04408u), (int)dv_lastrows,
               (int)wd_frozen, (unsigned)shamem_read(0xC0F06804u));
    bmp_printf(fnt, 0, 180, "SD 50=%x 4C=%x | fio blk %d rec %d       ", (unsigned)s50, (unsigned)s4c, (int)fio_blk, (int)fio_blk_rec);
}
#undef hb
static void heapwatch_step(uint32_t now)
{
    uint32_t sp = MEM(0x24D3Cu); if (sp < 0x1000u || sp >= 0x40000000u || (sp & 3u)) return;
    uint32_t sig = MEM(sp + 4u); hw_checks++;
    for (int i = 0; i < 8; i++) {
        if (i < 4 && lv) { hw_ok[i] = 0; continue; }   /* za LV patri ExMem1 LV (Sub) — zadna halda */
        int ok = MEM(hw_heads[i] + 0x28u) == sig;
        if (ok) { hw_ok[i] = 1; continue; }
        if (hw_ok[i] && !hpw_bad) {   /* byla v poradku a ted neni ⇒ nekdo prepsal */
            hpw_bad = 1; hw_bad_h = hw_heads[i]; hw_bad_t = now; hw_bad_lv = lv ? 1u : 0u;
            FILE *f = FIO_CreateFile("ML/LOGS/HEAPBAD.TXT");
            if (f) { char b[640]; int n = snprintf(b, sizeof(b), "HALDA %x PREPSANA t=%d lv=%d podpis %x | hlavicka:", (unsigned)hw_heads[i], (int)now, (int)hw_bad_lv, (unsigned)sig);
                     for (int k = 0; k < 16; k++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)MEM(hw_heads[i] + 4u * (uint32_t)k));
                     static const uint32_t chs[6] = { 0x04u, 0x0Au, 0x13u, 0x14u, 0x15u, 0x18u };
                     n += snprintf(b + n, sizeof(b) - n, "\nkanaly (ch bezi ptr):");
                     for (int k = 0; k < 6; k++) { uint32_t bb = edm_base(chs[k]); n += snprintf(b + n, sizeof(b) - n, " %x:%d:%x", (unsigned)chs[k], (int)(MEM(bb) & 1u), (unsigned)MEM(bb + 8u)); }
                     n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
            if (lvfix_dbgkit) beep_times(3);   /* UK0 (AUDIT 11.11.): v prod nepipat (zadna hlaska, log nevznika) */
        }
        hw_ok[i] = 0;
    }
}
static void x5r_tick(uint32_t now)
{
    if (!lvfix_dbgkit) return;   /* CZ1: pasivni recon jen s debug kitem (vystup jen do logu / kruhu kitu) */
    uint32_t key = (&crop_x5_w ? (uint32_t)crop_x5_w : 0u) ^ (x5t_w << 12) ^ (x5_act() << 20) ^ ((uint32_t)lv << 31) ^ ((uint32_t)LV_PAUSED << 30);
    if (key != x5r_key) { x5r_key = key; x5r_t0 = now; x5r_last = 0; }
    if (!x5t0_on || now - x5r_t0 > 6000u || (x5r_last && now - x5r_last < 500u)) return;
    x5r_last = now ? now : 1u;
    uint32_t i = x5r_n % X5R_N, c = MEM(0x2D30Cu);
    x5r[i].t = now; x5r[i].req = &crop_x5_w_req ? (uint32_t)crop_x5_w_req : 0u; x5r[i].apl = &crop_x5_w ? (uint32_t)crop_x5_w : 0u;
    x5r[i].te2 = x5t_w; x5r[i].act = x5_act(); x5r[i].a08 = MEM(0xC0F04A08u); x5r[i].r1a = (uint32_t)shamem_read(0xC0F1A00Cu);
    x5r[i].r94 = (uint32_t)shamem_read(0xC0F11394u); x5r[i].r10c0 = (uint32_t)shamem_read(0xC0F110C0u); x5r[i].r1192c = (uint32_t)shamem_read(0xC0F1192Cu);
    x5r[i].rhist = (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) ? MEM(c + 0xACu) : 0xFFFFu; x5r[i].dmv = x5_dev_mv; x5r[i].ssd = x5_ssd_sub; x5r[i].sl = x5_sl_n;
    x5r_n++;
}
#define b ks_x5d_file_b   /* [2048] ve sdilenem scratch (KS1) */
static void x5d_file(void)
{
    if (!x5d_shot) { x5d_fw = 0; return; }
    if (x5d_fw || !x5d_tl_n) return;
    uint32_t age = (uint32_t)get_us_clock() - x5d_tl[0][0];
    if (!(x5d_n2 || x5d_resc || age > 400000u) || RECORDING || !(*lvdbg_lvd->fio_ok)()) return;
    x5d_fw = 1;
    FILE *f = fio_create("ML/LOGS/X5D1SHOT.TXT"); if (!f) return;
    /* b[2048]: KS1 */ int m = 0;
    m += snprintf(b + m, sizeof(b) - m, "X5T16 1-shot %s | prava %d strazce %d stari %d us r %d | dtL %d dtR %d | osa:", LVFIX_BUILD, (int)x5d_n2, (int)x5d_resc, (int)age, (int)x5d_r, (int)x5d_dl, (int)x5d_dr);
    for (uint32_t q = 0; q < x5d_tl_n && q < 48u && m < (int)sizeof(b) - 40; q++) m += snprintf(b + m, sizeof(b) - m, " %d/%d/%x", (int)(x5d_tl[q][0] - x5d_tl[0][0]), (int)x5d_tl[q][1], (unsigned)x5d_tl[q][2]);
    m += snprintf(b + m, sizeof(b) - m, "\npred:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ek1[k]);
    m += snprintf(b + m, sizeof(b) - m, "\npo kicku:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ek3[k]);
    m += snprintf(b + m, sizeof(b) - m, "\nstrazce:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ekw[k]);
    m += snprintf(b + m, sizeof(b) - m, "\n");
    FIO_WriteFile(f, b, m); FIO_CloseFile(f);
}
#undef b
static void cz0_sample(uint32_t k, uint32_t rb, uint32_t rsz)
{
    cz0_h[k][0] = cz0_hash(rb, rsz);
    cz0_h[k][1] = cz0_hash(DEVA_BASE_X5, 0x880000u);
    cz0_h[k][2] = cz0_hash(DEVB_BASE_X5, 0x880000u);
    cz0_h[k][3] = cz0_hash(A1T_BLK, A1T_BLK_SZ);
    cz0_h[k][4] = cz0_hash(0x4B600000u, 0x930000u);   /* pyramida FIRE pool A L0 (pya_A[0], pya_sz[0]) */
    cz0_h[k][5] = cz0_hash(0x50700000u, 0x930000u);   /* pyramida FIRE pool B L0 (pya_B[0]) */
    cz0_h[k][6] = (&mlvl_fs0 && mlvl_fs0) ? cz0_hash(mlvl_fs0, &mlvl_fs0_sz ? mlvl_fs0_sz : 0u) : 0u;
}
#define b ks_cz0_tick_b   /* [640] ve sdilenem scratch (KS1) */
static void cz0_tick(uint32_t now)   /* rl_task (m0_tick) */
{
    if (!lvfix_dbgkit) return;   /* CZ1: pasivni recon jen s debug kitem (vystup jen do logu / kruhu kitu) */
    int on = lv && !LV_PAUSED && !RECORDING && !fx_pwr_ev && !gui_menu_shown() && lv_dispsize == 5 && &crop_preset_index && crop_preset_index == 5;
    if (!on) { cz0_t = 0; cz0_st = 0; return; }
    if (cz0_st >= 3u || cz0_n >= 2u) return;
    if (!cz0_t) { cz0_t = now ? now : 1u; cz0_st = 1; return; }
    uint32_t rb = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u, rh = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u, rsz = rp * rh;
    if (cz0_st == 1u && now - cz0_t >= 3000u) { cz0_sample(0, rb ? (rb | 0x40000000u) : 0u, rsz); cz0_st = 2; return; }
    if (cz0_st != 2u || now - cz0_t < 4000u) return;
    cz0_sample(1, rb ? (rb | 0x40000000u) : 0u, rsz);
    cz0_st = 3; cz0_n++;
    if (!(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    /* b[640]: KS1 */ int n;   /* FX196: 480 → 640 (radek raw az 506 zn.) + orez n */
    n = snprintf(b, sizeof(b), "t=%d CZ0 3.5K #%d (%s) geo: 6800 %x 6804 %x 6008 %x 6014 %x 713C %x 7150 %x 08184 %x 38024 %x 383D4 %x 383DC %x 38070 %x 37A70 %x | 1A00C %x 11394 %x 04A10 %x 1192C %x 11930 %x 11934 %x 112C8 %x 11308 %x 118B0 %x\n",
                 (int)now, (int)cz0_n, LVFIX_BUILD, (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u), (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u),
                 (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F08184u), (unsigned)shamem_read(0xC0F38024u), (unsigned)shamem_read(0xC0F383D4u),
                 (unsigned)shamem_read(0xC0F383DCu), (unsigned)shamem_read(0xC0F38070u), (unsigned)shamem_read(0xC0F37A70u), (unsigned)shamem_read(0xC0F1A00Cu), (unsigned)shamem_read(0xC0F11394u),
                 (unsigned)shamem_read(0xC0F04A10u), (unsigned)shamem_read(0xC0F1192Cu), (unsigned)shamem_read(0xC0F11930u), (unsigned)shamem_read(0xC0F11934u), (unsigned)shamem_read(0xC0F112C8u),
                 (unsigned)shamem_read(0xC0F11308u), (unsigned)shamem_read(0xC0F118B0u));
    n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    {   struct edmac_info i4 = edmac_get_info(4u); uint32_t q5 = x5r_ptr(0x32958u), same = 0;
        if (q5 >= 0xFF000000u && !(q5 & 3u)) { same = 1; for (uint32_t k = 0; k < 24u; k++) if (MEM(q5 + 4u * k) != MEM(0xFF95C360u + 4u * k)) { same = 0; break; } if (same && MEM(q5 + 96u) != 0xFFFFFFFFu) same = 0; }
        n = snprintf(b, sizeof(b), "t=%d CZ0 raw: Canon RAW %x | raw_info buf %x %dx%d pitch %d akt %d,%d..%d,%d | ch4 bezi %d adr %x 04410 %x xb %d yb %d off1b %d | mlv_lite %dx%d @ %d,%d fs0 %x sz %d | STOP x5 %x shoda %d | pady 80 %x 88 %x 90 %x 94 %x 801C %x | HIV 26808 %x 26810 %x 329F8 %x\n",
                     (int)now, (unsigned)rb, (unsigned)raw_info.buffer, (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (int)raw_info.active_area.x1, (int)raw_info.active_area.y1,
                     (int)raw_info.active_area.x2, (int)raw_info.active_area.y2, (int)(MEM(0xC0F04400u) & 1u), (unsigned)MEM(0xC0F04408u), (unsigned)MEM(0xC0F04410u), (int)i4.xb, (int)i4.yb, (int)i4.off1b,
                     &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1, &mlvl_fs0 ? (unsigned)mlvl_fs0 : 0u, &mlvl_fs0_sz ? (int)mlvl_fs0_sz : -1,
                     (unsigned)q5, (int)same, (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38088u), (unsigned)shamem_read(0xC0F38090u), (unsigned)shamem_read(0xC0F38094u),
                     (unsigned)shamem_read(0xC0F3801Cu), (unsigned)MEM(0xC0F26808u), (unsigned)MEM(0xC0F26810u), (unsigned)MEM(0x000329F8u));
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    {   static const char *const z[2] = { "-", "Z" }; uint32_t re = rb ? rb + rsz : 0u;   /* DryOS snprintf bez %c */
        n = snprintf(b, sizeof(b), "t=%d CZ0 pamet: RAW %x..%x (%d B) | zivost 1 s RAW %s DEVA %s DEVB %s BLK %s pyrA %s pyrB %s fs0 %s | prekryv RAW s DEVA %d DEVB %d BLK %d pyrA %d pyrB %d | SSLT S+14 %x S+1C %x mcfg+24 %x p1 %x p2 %x o18 %x\n",
                     (int)now, (unsigned)rb, (unsigned)re, (int)rsz, z[cz0_h[0][0] != cz0_h[1][0]], z[cz0_h[0][1] != cz0_h[1][1]], z[cz0_h[0][2] != cz0_h[1][2]], z[cz0_h[0][3] != cz0_h[1][3]],
                     z[cz0_h[0][4] != cz0_h[1][4]], z[cz0_h[0][5] != cz0_h[1][5]], z[cz0_h[0][6] != cz0_h[1][6]],
                     (rb && rb < (DEVA_BASE_X5 & 0x1FFFFFFFu) + 0x880000u && re > (DEVA_BASE_X5 & 0x1FFFFFFFu)) ? 1 : 0, (rb && rb < (DEVB_BASE_X5 & 0x1FFFFFFFu) + 0x880000u && re > (DEVB_BASE_X5 & 0x1FFFFFFFu)) ? 1 : 0,
                     (rb && rb < (A1T_BLK & 0x1FFFFFFFu) + A1T_BLK_SZ && re > (A1T_BLK & 0x1FFFFFFFu)) ? 1 : 0, (rb && rb < 0x0B600000u + 0x930000u && re > 0x0B600000u) ? 1 : 0,
                     (rb && rb < 0x10700000u + 0x930000u && re > 0x10700000u) ? 1 : 0,
                     (unsigned)MEM(0x000567C8u + 0x14u), (unsigned)MEM(0x000567C8u + 0x1Cu), (unsigned)MEM(0x00056910u + 0x24u), (unsigned)MEM(0x0002D324u + 0x24u), (unsigned)MEM(0x0002D324u + 0x28u), (unsigned)MEM(0x0002D324u + 0x18u));
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    FIO_CloseFile(f);
}
#undef b
#define b ks_og0_tick_b   /* [640] ve sdilenem scratch (KS1) */
static void og0_tick(uint32_t now)   /* rl_task (m0_tick) */
{
    if (!lvfix_dbgkit) return;   /* CZ1: pasivni recon jen s debug kitem (vystup jen do logu / kruhu kitu) */
    int cpi = &crop_preset_index ? crop_preset_index : -1, k = (cpi == 12) ? 0 : (cpi == 13) ? 1 : -1;
    int on = k >= 0 && lv && !LV_PAUSED && !RECORDING && !fx_pwr_ev && !gui_menu_shown() && lv_dispsize == 1;
    if (!on) { og0_t = 0; og0_st = 0; return; }
    if (og0_st >= 3u || og0_n[k] >= 2u) return;
    if (!og0_t) { og0_t = now ? now : 1u; og0_st = 1; og0_s = 0; og0_r = 0; og0_bw = 0; og0_bwn = 0; og0_bwmn = 0xFFFFFFFFu; og0_bwmx = 0; return; }
    if (now - og0_t < 1000u) return;
    uint32_t rb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u, rh = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u, rsz = rp * rh;
    og0_s++; if (MEM(0xC0F04400u) & 1u) og0_r++;
    if (og0_bwn < 8u && (MEM(0xC0F04400u) & 1u)) {   /* rychlost zapisu ch4: ukazatel pred/po ~1 ms (jen v ramci jednoho snimku) */
        uint32_t a0 = MEM(0xC0F04408u), t0 = (uint32_t)get_us_clock(), t1;
        do t1 = (uint32_t)get_us_clock(); while (t1 - t0 < 1000u && t1 - t0 < 0x80000000u);
        uint32_t a1 = MEM(0xC0F04408u);
        if ((MEM(0xC0F04400u) & 1u) && a1 > a0 && a1 - a0 < 2000000u && t1 - t0 >= 1000u && t1 - t0 < 3000u) {
            uint32_t v = (a1 - a0) * 1000u / (t1 - t0); og0_bw += v; og0_bwn++; if (v < og0_bwmn) og0_bwmn = v; if (v > og0_bwmx) og0_bwmx = v; }
    }
    if (og0_st == 1u) { og0_h0 = cz0_hash(rb ? (rb | 0x40000000u) : 0u, rsz); og0_f0 = (uint32_t)fps_get_current_x1000(); og0_st = 2; return; }
    if (now - og0_t < 5000u) return;
    uint32_t h1 = cz0_hash(rb ? (rb | 0x40000000u) : 0u, rsz);
    og0_st = 3; og0_n[k]++;
    if (!(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    /* b[640]: KS1 */ int n;
    n = snprintf(b, sizeof(b), "t=%d OG0 %s #%d (%s) fps %d/%d | geo: 6800 %x 6804 %x 6008 %x 6014 %x 713C %x 7150 %x 08184 %x 38024 %x 383D4 %x 383DC %x 38080 %x 38094 %x | 1A00C %x 11394 %x 04A10 %x\n",
                 (int)now, k ? "ANAM-FULLRES" : "OPEN-GATE", (int)og0_n[k], LVFIX_BUILD, (int)og0_f0, fps_get_current_x1000(), (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u),
                 (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u), (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F08184u),
                 (unsigned)shamem_read(0xC0F38024u), (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38094u),
                 (unsigned)shamem_read(0xC0F1A00Cu), (unsigned)shamem_read(0xC0F11394u), (unsigned)shamem_read(0xC0F04A10u));
    n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    {   struct edmac_info i4 = edmac_get_info(4u); static const char *const z[2] = { "-", "Z" };
        n = snprintf(b, sizeof(b), "t=%d OG0 raw: raw_info buf %x %dx%d pitch %d bpp %d akt %d,%d..%d,%d (RAW %d B) | ch4 bezi %d/%d vzorku adr %x 04410 %x xb %d yb %d | ch4 zapis B/ms prum %d min %d max %d (n %d) | zivost RAW 4 s %s | mlv_lite %dx%d fs0 %x sz %d\n",
                     (int)now, (unsigned)raw_info.buffer, (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (int)raw_info.bits_per_pixel, (int)raw_info.active_area.x1,
                     (int)raw_info.active_area.y1, (int)raw_info.active_area.x2, (int)raw_info.active_area.y2, (int)rsz, (int)og0_r, (int)og0_s, (unsigned)MEM(0xC0F04408u),
                     (unsigned)shamem_read(0xC0F04410u), (int)i4.xb, (int)i4.yb, og0_bwn ? (int)(og0_bw / og0_bwn) : -1, og0_bwn ? (int)og0_bwmn : -1, (int)og0_bwmx, (int)og0_bwn,
                     z[(og0_h0 != h1) ? 1 : 0], &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_fs0 ? (unsigned)mlvl_fs0 : 0u, &mlvl_fs0_sz ? (int)mlvl_fs0_sz : -1);
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    if (&mlvl_og1) {   /* OG1 (29.10.): mlv_lite uvolnil SRM pro RAW (scenar B: SRM drzel mlv_lite ⇒ raw.c fio_malloc 0) */
        n = snprintf(b, sizeof(b), "t=%d OG1 pokusu %d ok %d | raw buf po pokusu %x | RAW pozadavek %d B | SRM mlv_lite %d -> %d | t posledniho %d ms\n",
                     (int)now, (int)mlvl_og1[0], (int)mlvl_og1[1], (unsigned)mlvl_og1[2], (int)mlvl_og1[3], (int)mlvl_og1[4], (int)mlvl_og1[5], (int)mlvl_og1[6]);
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    FIO_CloseFile(f);
}
#undef b
#define b ks_cz5_tick_b   /* [2048] ve sdilenem scratch (KS1) */
static void cz5_tick(uint32_t now)   /* rl_task (m0_tick) */
{
    if (!lvfix_dbgkit) return;   /* CZ1: pasivni recon jen s debug kitem (vystup jen do logu / kruhu kitu) */
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    if (!lv || LV_PAUSED || RECORDING || fx_pwr_ev || !(cpi == 3 || cpi == 5) || lv_dispsize != 5 || cz5_nl >= 12u) { cz5_key = 0xFFFFFFFFu; return; }
    const uint32_t a1on = (a1a_st == A1A_ON) ? 1u : 0u, ms = gui_menu_shown() ? 1u : 0u;
    const uint32_t key = ((uint32_t)cpi << 28) | (x5_wm << 4) | (a1on << 1) | ms;
    if (key != cz5_key) { cz5_key = key; cz5_i = 0; cz5_mn = 0xFFFFFFFFu; cz5_mx = 0; return; }
    for (uint32_t k = 0; k < cz5_nd; k++) if (cz5_done[k] == key) return;   /* 1 radek na klic za zapnuti */
    const uint32_t pitch = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u;
    const uint32_t m1 = cz5_m(MEM(0x25F1Cu + 0x34u), pitch), m2 = (r2_act && r2_fs) ? cz5_m(r2_fs, pitch) : 0xFFFFFFFFu;
    if (cz5_i < 64u) {
        cz5_s1[cz5_i] = (m1 == 0xFFFFFFFFu) ? '?' : (m1 >= 1500u) ? 'N' : 'C';
        cz5_s2[cz5_i] = (m2 == 0xFFFFFFFFu) ? '-' : (m2 >= 1500u) ? 'n' : 'c';
        if (m1 != 0xFFFFFFFFu) { if (m1 < cz5_mn) cz5_mn = m1; if (m1 > cz5_mx) cz5_mx = m1; }
        cz5_i++;
        if (cz5_i < 64u) return;
    }
    cz5_s1[64] = 0; cz5_s2[64] = 0;
    if (cz5_nd < 12u) cz5_done[cz5_nd++] = key;
    cz5_nl++;
    if (!(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    /* b[2048]: KS1 */ int n;
    n = snprintf(b, sizeof(b), "t=%d CZ5 RAW sum (%s) cpi %d sada %d a1 %d menu %d pitch %d | RAW %s m %d..%d | fs0 %s | ch4 STOP-baze:", (int)now, LVFIX_BUILD, cpi, (int)x5_wm, (int)a1on, (int)ms, (int)pitch,
                 cz5_s1, cz5_mn == 0xFFFFFFFFu ? -1 : (int)cz5_mn, (int)cz5_mx, cz5_s2);
    for (uint32_t k = 0; k < 16u && n < (int)sizeof(b) - 40; k++) { uint32_t q = (v1_son - 16u + k) & 15u; n += snprintf(b + n, sizeof(b) - n, " %d%s", (int)v1_so[q], (v1_srun >> q) & 1u ? "b" : ""); }
    n += snprintf(b + n, sizeof(b) - n, " | zisk 3803C %x 38040 %x 38048 %x 3804C %x 08030 %x 08024 %x 37AE4 %x 37014 %x", (unsigned)shamem_read(0xC0F3803Cu), (unsigned)shamem_read(0xC0F38040u),
                  (unsigned)shamem_read(0xC0F38048u), (unsigned)shamem_read(0xC0F3804Cu), (unsigned)shamem_read(0xC0F08030u), (unsigned)shamem_read(0xC0F08024u), (unsigned)shamem_read(0xC0F37AE4u), (unsigned)shamem_read(0xC0F37014u));
    n += snprintf(b + n, sizeof(b) - n, " | CZ8 ch4 pri STOP:");
    for (uint32_t k = 0; k < 16u && n < (int)sizeof(b) - 40; k++) { uint32_t q = (cz8_n - 16u + k) & 15u; n += snprintf(b + n, sizeof(b) - n, " %d%s", (int)cz8_so[q], (cz8_run >> q) & 1u ? "b" : ""); }
    n += snprintf(b + n, sizeof(b) - n, " | CZ9 osa us od STOP (sstop/latch/sstart/e2out/RD/slurp ch4):");
    for (uint32_t k = 1; k <= 16u && n < (int)sizeof(b) - 60; k++) { const cz9_t *e = &cz9_r[(cz8_n + k) & 15u];   /* nejstarsi → nejnovejsi (posledni = rozpracovane okno) */
        n += snprintf(b + n, sizeof(b) - n, " %d/%d/%d/%d/%d/%d:%d", (int)e->ss, (int)e->la, (int)e->st, (int)e->eo, (int)e->rd, (int)e->sl, (int)e->c4); }
    if (n < (int)sizeof(b) - 2) { b[n++] = '\n'; b[n] = 0; } else { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
#undef b
static void lvg2_tick(uint32_t now)   /* LVG2: viz komentar u deklarace (log-only) */
{
    static uint32_t t_last = 0, hash_last = 0, addr_last = 0, since = 0;
    if (!lvg2_on || !lvfix_dbgkit) return;   /* UK0 (AUDIT 11.11.): sonda jen s debug kitem (vystup jen do logu kitu) */
    if (!lv || LV_PAUSED || fx_pwr_ev || gui_menu_shown()) { since = 0; t_last = 0; return; }   /* menu / pauza / vypinac = nehodnotit */
    if (t_last && (uint32_t)(now - t_last) < 100u) return;
    t_last = now ? now : 1u;
    const uint32_t a = ho1_disp(0x24758u + (ho_ext ? 4u : 0u));
    if (!a) { since = 0; lvg2_noaddr++; return; }
    const volatile uint32_t *q = (const volatile uint32_t *)((a & 0x1FFFFFFFu) | 0x40000000u);
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < 64u; i++) h = (h ^ q[i * 977u]) * 16777619u;   /* 64 vzorku rozptylenych po bufferu (64 × 977 slov < 250 kB) */
    lvg2_n++;
    if (a == addr_last && h == hash_last) {
        if (!since) since = t_last;
        const uint32_t d = (uint32_t)(now - since);
        if (d > lvg2_max) { lvg2_max = d; lvg2_last_w = x5_act(); lvg2_last_rec = RECORDING ? 1u : 0u; lvg2_last_t = now; }
    } else {
        if (since) { const uint32_t d = (uint32_t)(now - since); if (d >= 1000u) { lvg2_ge1s++; lvg2_last_ms = d; } }
        since = 0;
    }
    addr_last = a; hash_last = h;
}
static void cz8_stop(void)   /* CZ8 pasivne (3 cteni): ch4 pri STOP x5 i v nativu + cas STOP pro slurp; CZ9 zaznam okna po STOP (kit pres LVFIX_LOG_CZ8) */
{
    {   uint32_t k = cz8_n++ & 15u, cb = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu;   /* CZ8 pasivne (3 cteni): ch4 pri STOP i v nativu + cas STOP pro slurp */
        cz8_so[k] = (int32_t)((MEM(0xC0F04408u) & 0x1FFFFFFFu) - cb); if (MEM(0xC0F04400u) & 1u) cz8_run |= 1u << k; else cz8_run &= ~(1u << k);
        { cz9_t *e = &cz9_r[(k + 1u) & 15u]; e->ss = 0; e->la = 0; e->st = 0; e->eo = 0; e->rd = 0; e->sl = 0; e->c4 = cz8_so[k]; }   /* CZ9: zaznam okna po tomto STOP (index cz8_n) */
        cz8_tstop = (uint32_t)get_us_clock(); }
}
static void fx297_put(const char *b)
{
    if (fx297_nlog >= 40u || RECORDING || fx_pwr_ev) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    fx297_nlog++; FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
#define b ks_fx297_tick_b   /* [440] ve sdilenem scratch (KS1) */
static void fx297_tick(uint32_t now)   /* rl_task (a1_ticks) */
{
    if (fx_pwr_ev) return;
    /* b[440]: KS1 */
    if (e2f_ep != e2f_epl) { e2f_epl = e2f_ep; e2f_fire = lvfix_on ? 1u : 0u; e2f_th = 0; e2f_done = 0; }   /* nova epocha: rezim v 1. tiku */
    if (e2f_ep && !e2f_done) {
        const uint32_t tu = (uint32_t)get_us_clock(), el = (tu - e2f_t0) / 1000u;
        if (!e2f_fire) e2f_done = 1;
        else {
            if (!e2f_th && fire_healthy()) e2f_th = el + 1u;
            if ((e2f_th && e2f_f6) || el > 8000u || tu - e2f_tl > 120000u) {   /* hotovo / strop 8 s / epocha skoncila */
                e2f_done = 1;
                snprintf(b, sizeof(b), "t=%d FX297 E2 FIRE epocha %d: 1. plny %d ms (snimek %d), 3 plne v rade %d ms, 6 v rade %d ms (snimek %d), 1. zdravy %d ms | snimku %d za %d ms | 6804 %x\n",
                         (int)now, (int)e2f_ep, e2f_f1 ? (int)e2f_f1 - 1 : -1, (int)e2f_n1, e2f_f3 ? (int)e2f_f3 - 1 : -1, e2f_f6 ? (int)e2f_f6 - 1 : -1, (int)e2f_n6,
                         e2f_th ? (int)e2f_th - 1 : -1, (int)e2f_nfr, (int)el, (unsigned)shamem_read(0xC0F06804u));
                fx297_put(b);
            }
        }
    }
}
#undef b
/* ═══ X5T (FX153) — reference STOP list x5 i v nativu, vypis osy, okna haku 1 s (RO / HEADERROR ISR / DeadLine) — jeden volny slot postupne ═══ */
static void a1o_stopset(void)   /* jako x5a1_prep: STOP list x5 = 0xFF95FD6C s obsahem x1 0xFF95C360 (12 dvojic) [K FX152] — jinak bez reference */
{
    uint32_t q5 = x5r_ptr(0x32958u), same = 0;
    if (q5 == 0xFF95FD6Cu) { same = 1; for (uint32_t k = 0; k < 24u; k++) if (MEM(q5 + 4u * k) != MEM(0xFF95C360u + 4u * k)) { same = 0; break; } if (same && MEM(q5 + 96u) != 0xFFFFFFFFu) same = 0; }
    x5a1_stop = same ? q5 : 0u;
}
#define b ks_ob_tick_b   /* [560] ve sdilenem scratch (KS1) */
static void ob_tick(uint32_t now)
{
    static uint32_t done = 0, nlog = 0;
    const int x0 = (X5_X0(x5_act()) || X5_X0H(x5_act())) ? 1 : 0;   /* X0F2: + X0 Full (OB posun CROP_X0_TOP); X0F4: + X0 Half */
    if (fx_pwr_ev || !lv || (!x0 && ((x5_act() != 1643u && x5_act() != 1649u) || !&crop_x5_rec || crop_x5_rec != ((3264 << 16) | 1836)))) { done = 0; return; }   /* FX311: + K9 */
    if (done || nlog >= 10u || LV_PAUSED || RECORDING || r0_hold || gui_menu_shown() || a1a_st != A1A_ON || e3_done < 48u || !raw_info.buffer) return;
    done = 1u; nlog++;
    const int ay1 = raw_info.active_area.y1, ax1 = raw_info.active_area.x1;
    const int top = ob_mean(0, 10, 200, 3200, 100), img = ob_mean(ay1 + 100, ay1 + 110, 200, 3200, 100), lob = ob_mean(ay1 + 100, ay1 + 300, 16, ax1 > 32 ? ax1 - 16 : 16, 8);
    const uint32_t op = *(volatile uint32_t *)0x2D1D4u; uint16_t oi[6] = { 0 };
    if (op >= 0x1000u && op < 0x20000000u && !(op & 1u)) for (int k = 0; k < 6; k++) oi[k] = *(volatile uint16_t *)(op + 2u * (uint32_t)k);
    /* b[560]: KS1 */   /* FX319: + HEAD1 */
    int n = snprintf(b, sizeof(b), "t=%d FX302 R4 OB %s: topskip paka %d aplikovano %d | 6800 %x 6804 %x | FX319 HEAD1 paka %d akt %d 7050 %x (zapsano %d zpet %d vynech %d) | RAW %dx%d active y1 %d x1 %d y2 %d | cerna ML %d levy OB %d | RAW r. 0..9 %d obraz %d | ObInteg %d %d %d %d %d %d (priznak %x) | a1 r0 %d | mlv_lite zaznam %dx%d @ %d,%d\n",
                     (int)now, LVFIX_BUILD, x0 ? (&crop_x0_top_ap ? (X5_4K(x5_act()) ? CROP_X0_TOP4K : CROP_X0_TOP) : -1) : &crop_33k_top ? crop_33k_top : -1, x0 ? (&crop_x0_top_ap ? crop_x0_top_ap : -1) : &crop_33k_top_ap ? crop_33k_top_ap : -1, (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u),
                     &crop_33k_h1 ? crop_33k_h1 : -1, &crop_h1_cur ? crop_h1_cur : -1, (unsigned)shamem_read(0xC0F07050u), &crop_h1_set ? crop_h1_set : -1, &crop_h1_back ? crop_h1_back : -1, &crop_h1_skip ? crop_h1_skip : -1,
                     raw_info.width, raw_info.height, ay1, ax1, raw_info.active_area.y2, raw_info.black_level, lob, top, img,
                     (int)oi[0], (int)oi[1], (int)oi[2], (int)oi[3], (int)oi[4], (int)oi[5], (unsigned)*(volatile uint32_t *)0x2D1C8u, (int)x5a1_r0,
                     &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
#undef b
#define b ks_zb1_put_b   /* [700] ve sdilenem scratch (KS1) */
static void zb1_put(uint32_t now)
{
    if (zb1_lines >= 8u || !(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    zb1_lines++;
    /* b[700]: KS1 */ int n = snprintf(b, sizeof(b), "t=%d ZB1 (%s) zoom %d -> %d (prechod %d) | crop_preset %d lvfix_on %d x5_act %d | GD %d cropmarks cfg %x rect y %d..%d | RAW %d | ZM1 %d | vzorky po 100 ms (y12 y70 y410 y470 + 1 m70 2 m410 4 brana 8 rect):",
                         (int)now, LVFIX_BUILD, (int)zb1_from, (int)zb1_to, (int)zb1_edges, &crop_preset_index ? crop_preset_index : -1, (int)lvfix_on, (int)x5_act(),
                         get_global_draw(), kib_cropmarks_cfg(), zb1_y1, zb1_y2, raw_lv_is_enabled(), &lvinfo_zoom_hide ? lvinfo_zoom_hide : -1);   /* 14 konverzi = 14 argumentu; FX682 ZM1 */
    for (uint32_t i = 0; i < zb1_k && n < (int)sizeof(b) - 16; i++) n += snprintf(b + n, sizeof(b) - n, " %08x%x", (unsigned)zb1_s[i][0], (unsigned)zb1_s[i][1]);
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    b[n++] = '\n';
    FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
#undef b
static void zb1_tick(uint32_t now)   /* rl_task (m0_tick) 10×/s */
{
    if (!lvfix_dbgkit || fx_pwr_ev) return;
    const uint32_t ds = (uint32_t)lv_dispsize;
    const int ok = lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && display_is_on();
    if (!ok) { if (zb1_act) { zb1_put(now); zb1_act = 0; } zb1_ds = 0; return; }   /* zmena zoomu pod menu / pauzou se nepocita */
    if (zb1_ds && ds != zb1_ds) {   /* novy prechod zoomu */
        if (zb1_act) zb1_put(now);
        zb1_edges++; zb1_from = zb1_ds; zb1_to = ds; zb1_k = 0; zb1_y1 = zb1_y2 = -1; zb1_act = 1;
    }
    zb1_ds = ds;
    if (!zb1_act) return;
    {   const uint8_t *m = get_bvram_mirror();
        const uint32_t px = ((uint32_t)bmp_getpixel(360, 12) << 24) | ((uint32_t)bmp_getpixel(360, 70) << 16) | ((uint32_t)bmp_getpixel(360, 410) << 8) | (uint32_t)bmp_getpixel(360, 470);
        uint32_t fl = 0;
        if (m && (m[360 + 70 * BMPPITCH] & 0x80u)) fl |= 1u;
        if (m && (m[360 + 410 * BMPPITCH] & 0x80u)) fl |= 2u;
        if (canon_gui_front_buffer_disabled()) fl |= 4u;
        {   int x1, x2, y1, y2; if (get_movie_cropmarks_rect(&x1, &x2, &y1, &y2)) { fl |= 8u; if (zb1_y1 < 0) { zb1_y1 = y1; zb1_y2 = y2; } } }
        zb1_s[zb1_k][0] = px; zb1_s[zb1_k][1] = fl; zb1_k++;
    }
    if (zb1_k >= ZB1_N) { zb1_put(now); zb1_act = 0; }
}
static void x0_sample(uint32_t k, uint32_t base, uint32_t pitch, uint32_t w, uint32_t h)
{
    const uint32_t nb = w / 64u;
    for (uint32_t i = 0; i < X0_NR; i++) {
        const uint32_t r = (h * (15u + 25u * i) / 100u) & ~1u;
        for (uint32_t b = 0; b < X0_NB; b++) {
            uint32_t s = 0;
            if (b < nb) for (uint32_t j = 0; j < 8u; j++) s += x0_blk(base + r * pitch + (b * 8u + j) * 14u);
            x0_cb[k][i][b] = (uint16_t)(b < nb ? s / 64u : 0u);
        }
    }
    const uint32_t cx[3] = { 160u, (w / 2u - 32u) & ~7u, (w - 96u) & ~7u };
    for (uint32_t p = 0; p < 3u; p++)
        for (uint32_t v = 0; v < X0_NV; v++) {
            uint32_t s = 0, n = 0;
            for (uint32_t rr = v * 32u; rr < v * 32u + 32u && rr < h; rr += 4u) { for (uint32_t j = 0; j < 8u; j++) s += x0_blk(base + rr * pitch + (cx[p] / 8u + j) * 14u); n += 64u; }
            x0_rb[k][p][v] = (uint16_t)(n ? s / n : 0u);
        }
    x0_n8[k] = cz8_n; x0_ms[k] = (uint32_t)get_ms_clock(); x0_hn[k] = 0u;   /* citac zapisu crop_czw_n crop_rec uz nema */
}
#define b ks_x0_tick_b   /* [1400] ve sdilenem scratch (KS1) */
static void x0_tick(uint32_t now)   /* rl_task (m0_tick) */
{
    const int var = &crop_czw ? crop_czw : 0;
    const int on = lv && !LV_PAUSED && !RECORDING && !fx_pwr_ev && !gui_menu_shown() && lv_dispsize == 5 && &crop_preset_index && crop_preset_index == 5 && var >= 1 && var <= 3;
    if (!on || (uint32_t)var != x0_var) { x0_st = 0; x0_var = on ? (uint32_t)var : 0u; return; }
    if (x0_done & (1u << var)) return;
    const uint32_t base = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu, pitch = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u;
    const uint32_t w = (int)raw_info.width > 0 ? (uint32_t)raw_info.width : 0u, h = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u;
    const int geo_ok = base >= 0x00100000u && base + pitch * h < 0x1F000000u && w >= 1024u && w / 64u <= X0_NB && h >= 512u && h <= X0_NV * 32u && pitch >= w * 14u / 8u && pitch < 8000u;
    if (!x0_st) { x0_st = 1; x0_t0 = now ? now : 1u; if (!x5a1_stop) a1o_stopset(); return; }   /* CZ8 citac STOP x5 i v nativu (jako tester FX153; Centre s x5a1_stop [M FX350/353]) */
    if (x0_st == 1u && now - x0_t0 >= 3000u) { if (!geo_ok) { x0_done |= 1u << var; return; } x0_base = base; x0_sample(0, base, pitch, w, h); x0_st = 2; return; }
    if (x0_st != 2u || now - x0_t0 < 28000u) return;
    if (!geo_ok || base != x0_base) { x0_st = 0; return; }   /* zivost jen na TEZE adrese — novy buffer ⇒ znovu od baseline */
    x0_sample(1, base, pitch, w, h);
    x0_st = 3; x0_done |= 1u << var;
    if (!(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    /* b[1400]: KS1 */ int n;
    const uint32_t nb = w / 64u, dt = x0_ms[1] - x0_ms[0], fr = x0_n8[1] - x0_n8[0];
    /* oblasti: OB = pasma 0..1 (sl. 0..127, levy OB 0..145); stara = pasma uvnitr sl. 192..3711 (cteni CENTER_Z 3744); nova = sl. ≥ 3744 (UHD/4K) */
    uint32_t ob = 0, so = 0, no = 0, sn = 0, nn = 0, lo_ = 0, ln = 0, nob = 0;
    for (uint32_t i = 0; i < X0_NR; i++) for (uint32_t bb = 0; bb < nb; bb++) {
        const uint32_t a = x0_cb[0][i][bb], c = x0_cb[1][i][bb], d = a > c ? a - c : c - a, thr = (a / 50u > 16u) ? a / 50u : 16u;
        if (bb < 2u) { ob += c; nob++; }
        else if (bb >= 3u && bb * 64u + 64u <= 3712u) { so += c; no++; if (d > thr) lo_++; }
        else if (bb * 64u >= 3744u) { sn += c; nn++; if (d > thr) ln++; }
    }
    ob = nob ? ob / nob : 0u; so = no ? so / no : 0u; sn = nn ? sn / nn : 0u;
    /* svisle: pasma 32 r. v pruhu stred — stara oblast r. < 1888 (33K 1896), nova ≥ 1888 (3K vys.) */
    uint32_t vo = 0, vno = 0, vl = 0, vn = 0, vnn = 0, vln = 0;
    for (uint32_t v = 0; v < X0_NV && v * 32u + 32u <= h; v++) {
        const uint32_t a = x0_rb[0][1][v], c = x0_rb[1][1][v], d = a > c ? a - c : c - a, thr = (a / 50u > 16u) ? a / 50u : 16u;
        if (v >= 3u && v * 32u + 32u <= 1888u) { vo += c; vno++; if (d > thr) vl++; } else if (v * 32u >= 1888u) { vn += c; vnn++; if (d > thr) vln++; }
    }
    vo = vno ? vo / vno : 0u; vn = vnn ? vn / vnn : 0u;
    static const char *const vnm[4] = { "-", "UHD", "4K", "3K vys." };
    const int fps100 = (dt && fr < 40000u) ? (int)(fr * 100000u / dt) : -1;   /* 32 b (bez __aeabi_uldivmod) */
    n = snprintf(b, sizeof(b), "t=%d X0 %s (%s) czw %d req %d ina %d hak %d | geo 6800 %x 6804 %x 6008 %x 6014 %x 713C %x 7150 %x 08184 %x 38024 %x 383D4 %x 383DC %x | raw %dx%d pitch %d akt %d,%d..%d,%d buf %x | ch4 04410 %x | mlv_lite %dx%d @ %d,%d | fps x100 %d (%d sn / %d ms)\n",
                 (int)now, vnm[var & 3], LVFIX_BUILD, var, &crop_czw_req ? crop_czw_req : -1, &crop_czw_ina ? (int)crop_czw_ina : -1, (int)(x0_hn[1] - x0_hn[0]),
                 (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u), (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u), (unsigned)shamem_read(0xC0F0713Cu),
                 (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F08184u), (unsigned)shamem_read(0xC0F38024u), (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu),
                 (int)w, (int)h, (int)pitch, (int)raw_info.active_area.x1, (int)raw_info.active_area.y1, (int)raw_info.active_area.x2, (int)raw_info.active_area.y2, (unsigned)base, (unsigned)MEM(0xC0F04410u),
                 &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1, fps100, (int)fr, (int)dt);
    n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    n = snprintf(b, sizeof(b), "t=%d X0 %s VERDIKT: OB %d | stara sl. 192..3711 %d (zive %d/%d) | NOVA sl. >= 3744 %d (zive %d/%d) | svisle stara r. 96..1887 %d (zive %d/%d) | NOVA r. >= 1888 %d (zive %d/%d) | ch4 pri STOP:",
                 (int)now, vnm[var & 3], (int)ob, (int)so, (int)lo_, (int)no, (int)sn, (int)ln, (int)nn, (int)vo, (int)vl, (int)vno, (int)vn, (int)vln, (int)vnn);
    for (uint32_t k = 0; k < 16u && n < (int)sizeof(b) - 40; k++) { uint32_t q = (cz8_n - 16u + k) & 15u; n += snprintf(b + n, sizeof(b) - n, " %d%s", (int)cz8_so[q], (cz8_run >> q) & 1u ? "b" : ""); }
    n += snprintf(b + n, sizeof(b) - n, " (cely snimek %d)", (int)(pitch * h));
    if (n < (int)sizeof(b) - 2) { b[n++] = '\n'; b[n] = 0; } else { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    FIO_WriteFile(f, b, (size_t)n);
    for (uint32_t i = 0; i < X0_NR; i++) {   /* 1 radek na radek RAW: pasma 64 sl. baseline/vzorek */
        n = snprintf(b, sizeof(b), "t=%d X0 %s pasma sl. r %d (64 px, baseline/28 s):", (int)now, vnm[var & 3], (int)((h * (15u + 25u * i) / 100u) & ~1u));
        for (uint32_t bb = 0; bb < nb && n < (int)sizeof(b) - 16; bb++) n += snprintf(b + n, sizeof(b) - n, " %d/%d", (int)x0_cb[0][i][bb], (int)x0_cb[1][i][bb]);
        if (n < (int)sizeof(b) - 2) { b[n++] = '\n'; b[n] = 0; } else { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
        FIO_WriteFile(f, b, (size_t)n);
    }
    {   static const char *const pn[3] = { "L sl. 160", "stred", "P sl. W-96" };
        for (uint32_t p = 0; p < 3u; p++) {
            n = snprintf(b, sizeof(b), "t=%d X0 %s pasma r. %s (32 r., baseline/28 s):", (int)now, vnm[var & 3], pn[p]);
            for (uint32_t v = 0; v < X0_NV && v * 32u < h && n < (int)sizeof(b) - 16; v++) n += snprintf(b + n, sizeof(b) - n, " %d/%d", (int)x0_rb[0][p][v], (int)x0_rb[1][p][v]);
            if (n < (int)sizeof(b) - 2) { b[n++] = '\n'; b[n] = 0; } else { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
            FIO_WriteFile(f, b, (size_t)n);
        } }
    FIO_CloseFile(f);
}
#undef b
static int h4_tex(uint32_t buf, uint32_t x, uint32_t y)   /* HV4: textura Y = Σ|Y(x+2k+2) − Y(x+2k)| k < 16 (replikace / cerna ⇒ ~0 = mez sirky 2048); −1 neplatne */
{
    if (y >= 1080u || x + 34u > 1920u) return -1;
    int t = 0; uint32_t p = h2_y(buf, x, y);
    if (p == 0xFFFFu) return -1;
    for (uint32_t k = 1; k <= 16u; k++) { const uint32_t q = h2_y(buf, x + 2u * k, y); t += (int)(q > p ? q - p : p - q); p = q; }
    return t;
}
static int h4_edge(uint32_t buf, uint32_t xe, uint32_t y, int right)   /* HV5: textura Y 12 px u okraje platna (uvnitr): vlevo od xe dovnitr, vpravo pred xe */
{
    if (y >= 1080u || xe > 1920u || (right ? xe < 14u : xe + 14u > 1920u)) return -1;
    const uint32_t x0 = right ? xe - 13u : xe;
    int t = 0; uint32_t p = h2_y(buf, x0, y);
    if (p == 0xFFFFu) return -1;
    for (uint32_t k = 1; k <= 12u; k++) { const uint32_t q = h2_y(buf, x0 + k, y); t += (int)(q > p ? q - p : p - q); p = q; }
    return t;
}
static int h4_vrt(uint32_t buf, uint32_t x)   /* HV7: Σ |Y(x,r) − Y(x,r+1)| pres 16 dvojic radku od stredu platna (1,0); −1 neplatne */
{
    if (h3_m[0] == 0xFFu || x >= 1920u || h3_H[0] < 40u) return -1;
    int t = 0;
    const uint32_t y0 = h3_ty[0] + h3_H[0] / 2u - 8u;
    for (uint32_t k = 0; k < 16u; k++) {
        const uint32_t a = h2_y(buf, x, y0 + k), c = h2_y(buf, x, y0 + k + 1u);
        if (a == 0xFFFFu || c == 0xFFFFu) return -1;
        t += (int)(a > c ? a - c : c - a);
    }
    return t;
}
static int h2_line(char *b, int sz, uint32_t now, uint32_t i1, uint32_t j1, uint32_t disp_hdmi)
{
    int n = snprintf(b, sz, "t=%d HDMI2 volba %d (prevzato %d, %dx, bad %d) ext13 %x h2 %d | radky n %d seen %d sub %d miss %d rb %d set %d zaloha %d navrat %d",
                     (int)now, &crop_mood_hdmi2 ? crop_mood_hdmi2() : -1, (int)h2_on, (int)h2_lat, (int)h2_bad, (unsigned)lvfix_ext13, (int)lvfix_h2,
                     (int)h2_n, (int)h2_seen, (int)h2_sub, (int)h2_miss, (int)h2_rb, (int)h2_set, (int)h2_fb, (int)h2_rest);
    for (uint32_t k = 0; k < h2_n && n < sz - 48; k++) {
        const uint32_t rw = h2_rw[k];
        n += snprintf(b + n, sz - n, " | (1,%d) V %d/%d -> %x +08 %d", (int)(((rw & ~0x40000000u) - TE2R_BASE - TE2_LCD_I * 0x488u) / 0xE8u),
                      (int)(h2_pre[k] >> 16), (int)(h2_pre[k] & 0xFFFFu), (unsigned)h2_post[k], (int)MEM(rw + 0x08u));
    }
    if (n < sz - 700) {   /* HV4/HV5: + ~330 znaku */
        n += snprintf(b + n, sz - n, " | HV3 sada %d/%d (FX489 %d, RAW %d, top3 %d, hold %d/%d) cil (1,0) %d,%d %dx%d brana %x (1,1) %d,%d brana %x | 04010 %x (1,0) x %d D0 %d"
                      " | HV2 hist okno %d,%d,%d,%d set %d hdmi %d bad %d maska EEKO %x EDMAC0 zmen %d / %d tiku | HV1 y (1,0) %d (1,1) %d zapsano %d ceka %d pasy bufferu %d/%d hotovo %d radku %d preskoceno %d",
                      (int)h3_m[0], (int)h3_m[1], (int)h3_fb, h3_raw(), (int)h3_t3, (int)lvfix_raw_hold, (int)h3_hold_n, (int)h3_tx[0], (int)h3_ty[0], (int)h3_W[0], (int)h3_H[0], (unsigned)h3_gate[0],
                      (int)h3_tx[1], (int)h3_ty[1], (unsigned)h3_gate[1], (unsigned)shamem_read(0xC0F04010u),
                      (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xDCu) | 0x40000000u), (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xD0u) | 0x40000000u),
                      (int)hw_now[0], (int)hw_now[1], (int)hw_now[2], (int)hw_now[3], (int)hw_set, (int)hw_hdmi, (int)hw_bad,
                      (unsigned)*(volatile uint32_t *)(0x01E80548u | 0x40000000u), (int)hv2_chg, (int)hv2_tk, (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xE0u) | 0x40000000u),
                      (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0xE8u + 0xE0u) | 0x40000000u), (int)h2y_set, (int)h2y_wait, (int)h2b_n, (int)h4b_n, (int)h2b_done, (int)h2b_rows, (int)h2b_skip);
        hv2_chg = 0; hv2_tk = 0;
        {   const uint32_t r0 = (TE2R_BASE + TE2_LCD_I * 0x488u) | 0x40000000u, ym = h3_m[0] != 0xFFu ? h3_ty[0] + h3_H[0] / 2u : 540u;   /* HV4: radek (1,0), stred platna */
            n += snprintf(b + n, sz - n, " | HV4 fill %d pozad %d zive %d sada %d zaloha %d i1 %d/%d %d/%d okno %d,%d,%d,%d i2 %d/%d %d/%d tx %d zapisu %d mekke %d tvrde %d baze %d cerna %x tex %d %d %d %d",
                          (int)h4_on, (int)h4_req, (int)h4_live, (int)h4_m, (int)h4_fb, (int)MEM(r0 + 0x10u), (int)MEM(r0 + 0x14u), (int)MEM(r0 + 0x18u), (int)MEM(r0 + 0x1Cu),
                          (int)MEM(r0 + 0x58u), (int)MEM(r0 + 0x5Cu), (int)MEM(r0 + 0x60u), (int)MEM(r0 + 0x64u),
                          (int)MEM(r0 + 0x48u), (int)MEM(r0 + 0x4Cu), (int)MEM(r0 + 0x50u), (int)MEM(r0 + 0x54u), (int)h4tx_n, (int)h4tx_w, (int)h4tx_soft, (int)h4tx_hard,
                          (int)h4b_n, (unsigned)h2b_fill, h4_tex(disp_hdmi, 64u, ym), h4_tex(disp_hdmi, 960u, ym), h4_tex(disp_hdmi, 1700u, ym), h4_tex(disp_hdmi, 1880u, ym));
            if (h3_m[0] != 0xFFu) {   /* HV5 sonda okraje (zuby vpravo 2.39 FX492): r. 1/8,3/8,5/8,7/8 platna: textura 12 px uvnitr | Y pasu 4 px vne; vlevo, vpravo */
                const uint32_t xl = h3_tx[0], xr = h3_tx[0] + h3_W[0];
                n += snprintf(b + n, sz - n, " okraj L/P");
                for (uint32_t q = 1; q < 8u; q += 2u) {
                    const uint32_t yy = h3_ty[0] + h3_H[0] * q / 8u;
                    n += snprintf(b + n, sz - n, " %d,%d/%d,%d", h4_edge(disp_hdmi, xl, yy, 0), xl >= 4u ? (int)h2_y(disp_hdmi, xl - 4u, yy) : -1,
                                  h4_edge(disp_hdmi, xr, yy, 1), xr + 4u < 1920u ? (int)h2_y(disp_hdmi, xr + 4u, yy) : -1);
                }
                /* HV7 (pruh vpravo FX494 = data jinych radku za platnym vystupem inst1 ~1908): svisly rozdil Σ pres 16 dvojic radku |Y(x,r) − Y(x,r+1)| vlevo (x0+40)
                 * a vpravo (pravy okraj − 120/40/8); pruh z jinych radku ⇒ vpravo vyrazne vic nez vlevo a nez o 80 px dal (skok) */
                n += snprintf(b + n, sz - n, " vrt L %d P %d %d %d", h4_vrt(disp_hdmi, xl + 40u), h4_vrt(disp_hdmi, xr - 120u), h4_vrt(disp_hdmi, xr - 40u), h4_vrt(disp_hdmi, xr - 8u));
            } }
        if (n < sz - 420) {   /* HV8: posun vstupu (paka, hak, citace, pre → post, readback vstupniho EDMAC C0F04808 = konec cteni) + rychle pasy */
            const uint32_t ia = MEM(0xC0F04808u), iv = MEM(0xC0F04810u), isz = (((iv >> 16) & 0x7FFFu) + 1u) * (iv & 0xFFFFu);
            n += snprintf(b + n, sz - n, " | HV8 hak %d seen %d sub %d rej %d posun %d B sada %d zmen %d pre %x post %x A %x B %x | vstup C0F04808 %x vel %x zacatek %x"
                          " | orez (1,0) %d (log %d zap %d) | pasy %d ms od sady %d ms tik %d/%d us %d B redo %d baze %x %x %x %x %x %x",
                          (int)hv8_ret, (int)hv8_seen, (int)hv8_sub, (int)hv8_rej, (int)hv8_add, (int)hv8_m, (int)hv8_chg, (unsigned)hv8_pre, (unsigned)hv8_post,
                          (unsigned)hv8_a0, (unsigned)hv8_a1, (unsigned)ia, (unsigned)iv, (unsigned)(ia - isz),
                          (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0x20u) | 0x40000000u), (int)hv8_x0l, (int)hv8_x0w,
                          (int)h8b_ms, (int)h8b_ms_set, (int)h8b_us, (int)h8b_us_max, (int)h8b_bytes, (int)h8b_redo,
                          (unsigned)(h4b_n > 0u ? h4b_a[0] | (h4b_c[0] ? 1u : 0u) | (h4b_d[0] ? 2u : 0u) : 0u), (unsigned)(h4b_n > 1u ? h4b_a[1] | (h4b_c[1] ? 1u : 0u) | (h4b_d[1] ? 2u : 0u) : 0u),
                          (unsigned)(h4b_n > 2u ? h4b_a[2] | (h4b_c[2] ? 1u : 0u) | (h4b_d[2] ? 2u : 0u) : 0u), (unsigned)(h4b_n > 3u ? h4b_a[3] | (h4b_c[3] ? 1u : 0u) | (h4b_d[3] ? 2u : 0u) : 0u),
                          (unsigned)(h4b_n > 4u ? h4b_a[4] | (h4b_c[4] ? 1u : 0u) | (h4b_d[4] ? 2u : 0u) : 0u), (unsigned)(h4b_n > 5u ? h4b_a[5] | (h4b_c[5] ? 1u : 0u) | (h4b_d[5] ? 2u : 0u) : 0u));
        }
        n += snprintf(b + n, sz - n, " | C169H cfg %d vlastnik %d zivy %d/%d (1,0) +08 %d +1C %d +5C %d", c169h_cfg, (int)c169h_own, (int)c169h_live, (int)c169h_livn,
                      (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0x08u) | 0x40000000u), (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0x1Cu) | 0x40000000u), (int)MEM((TE2R_BASE + TE2_LCD_I * 0x488u + 0x5Cu) | 0x40000000u));
        n += snprintf(b + n, sz - n, " | mi %d/%d | EDMAC0 adr %x EDMAC5 adr %x | vel (+0x10) W ch 0-6, 0x10-0x16:", (int)i1, (int)j1, (unsigned)MEM(0xC0F04008u), (unsigned)MEM(0xC0F04508u));
        for (uint32_t c = 0; c < 14u; c++) n += snprintf(b + n, sz - n, " %x", (unsigned)MEM(c < 7u ? 0xC0F04010u + c * 0x100u : 0xC0F26010u + (c - 7u) * 0x100u));   /* kanal platna = vel (H-1)<<16 | 2·W [E] */
        n += snprintf(b + n, sz - n, " | HDMI buf %x Y obraz %d pas %d sloupec %d\n", (unsigned)disp_hdmi, (int)h2_y(disp_hdmi, 960u, 300u), (int)h2_y(disp_hdmi, 960u, 900u), (int)h2_y(disp_hdmi, 60u, 540u));
    } else if (n < sz - 1) { b[n++] = '\n'; b[n] = 0; }
    if (n > sz - 1) { n = sz - 1; b[n - 1] = '\n'; }
    return n;
}
#define b ks_hp_log_b   /* [400] ve sdilenem scratch (KS1) */
static void hp_log(uint32_t now)
{
    static uint32_t nl = 0;
    if (!hp_logq || nl >= 12u) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");   /* fio_append */
    if (!f) return;   /* brana zavrena ⇒ znovu priste */
    /* b[400]: KS1 */
    const uint32_t g = MEM(0x240F8u), gv = (g >= 0x1000u && g < 0x20000000u && !(g & 3u)) ? MEM(g + 0x120u) : 0xFFFFFFFFu;   /* GMT pozadovany OutputType — jen log */
    int n = snprintf(b, sizeof(b), "t=%d HP1 %s vystup %s | mi %d/%d cesta %x (zmen %d) | HPD hdmi %d av %d (jine %d) gmt %x pdm %x/%x | lvfix_ext %x ho_ext %x (prop hdmi %d av %d ML ext %d hdmi_code %d) | crop_rec x5 odlozeno %d Centre %d navrat %d (paka %d) | lvfix_on %d x5_act %d crop %d lv %d\n",
                     (int)now, LVFIX_BUILD, hp_ext ? "EXTERNI" : hp_lcd ? "LCD" : hp_hw ? "EXTERNI(HPD)" : "?", (int)((hp_mi >> 16) & 0xFFu), (int)(hp_mi & 0xFFFFu), (unsigned)(hp_mi >> 24), (int)hp_n,
                     (int)MEM(HP_HPD_HDMI), (int)MEM(HP_HPD_AV), (int)hp_bad, (unsigned)gv, (unsigned)MEM(HP_PDM_ZOOM), (unsigned)MEM(HP_PDM_OUT), (unsigned)lvfix_ext, (unsigned)ho_ext,
                     (int)ho_conn, (int)ho_rca, ext_monitor_hdmi, hdmi_code, &crop_hp_defer ? crop_hp_defer : -1, &crop_hp_centre ? crop_hp_centre : -1,
                     &crop_hp_rearm ? crop_hp_rearm : -1, 1, (int)lvfix_on, (int)x5_act(), &crop_preset_index ? crop_preset_index : -1, (int)lv);
    if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
    hp_logq = 0; nl++;
}
#undef b
#define b ks_hd1_tick_b   /* [1024] ve sdilenem scratch (KS1) */
#define b2 ks_hd1_tick_b2   /* [2000] ve sdilenem scratch (KS1) */
static void hd1_tick(uint32_t now)   /* HD1 (kit): 1×/s pohyb zapisovacich EDMAC + radky HDMI1/HDMI2 do BOOTFIX (driv konec ho1_tick) */
{
    if (now - ho1_s >= 1000u) {   /* 1×/s: ktere zapisovaci EDMAC se za 1 s pohnuly */
        uint32_t m = 0;
        for (uint32_t k = 0; k < 14u; k++) {
            const uint32_t a = MEM(k < 7u ? 0xC0F04008u + k * 0x100u : 0xC0F26008u + (k - 7u) * 0x100u);
            if (a != ho1_ea[k]) m |= 1u << k;
            ho1_ea[k] = a;
        }
        ho1_mv = m; ho1_s = now;
    }
    if (ho1_n >= HO1_MAX) return;
    if (!lv || LV_PAUSED) ho1_lv0 = 0; else if (!ho1_lv0) ho1_lv0 = now | 1u;
    if (!ho1_ref) ho1_evl = ho_ev;   /* pocatecni hodnoty property (nacteni modulu) jdou do reference */
    else if (ho1_evl != ho_ev) { ho1_evl = ho_ev; ho1_evt = now | 1u; }
    int why = 0;
    if (ho1_evt && (int32_t)(now - ho1_evt) >= 2000) why = 2;
    else if (!ho1_ref && ho1_lv0 && (int32_t)(now - ho1_lv0) >= 10000) why = 1;
    else if (ho1_ref && (ho_ext || lvfix_ext) && (int32_t)(now - ho1_last) >= 10000) why = 3;
    if (!why) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");   /* fio_append */
    if (!f) return;   /* brana zavrena (REC, release bez logu) ⇒ znovu priste */
    #define U(a) (*(volatile uint32_t *)((a) | 0x40000000u))
    const uint32_t st = 0x01E8053Cu, i1 = U(st + 0x10u), j1 = U(st + 0x14u);
    const uint32_t rw = (i1 < 7u && j1 < 5u) ? TE2R_BASE + i1 * 0x488u + j1 * 0xE8u : 0u;
    /* b[1024]: KS1 */ int n = 0;
    n += snprintf(b + n, sizeof(b) - n, "t=%d HDMI1 %s #%d | ext %d (surove %d) prop hdmi %d kod %d hout %x av %d udalosti %d | ML ext_monitor_hdmi %d hdmi_code %d",
                  (int)now, why == 1 ? "reference po startu LV" : why == 2 ? "udalost vystupu" : "trva", (int)ho1_n + 1, (int)lvfix_ext, (int)ho_ext, (int)ho_conn, (int)ho_code,
                  (unsigned)ho_hout, (int)ho_rca, (int)ho_ev, ext_monitor_hdmi, hdmi_code);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | EEKO vetve lcd %d platno %d hdmi %d mi %d/%d", (int)U(st + 0x18u), (int)U(st + 0x1Cu), (int)U(st + 0x20u), (int)i1, (int)j1);
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    if (rw) n += snprintf(b + n, sizeof(b) - n, " radek +08 %d +0C %d platno %d/%d %d/%d +D0 %d +D4 %d", (int)U(rw + 0x08u), (int)U(rw + 0x0Cu),
                          (int)U(rw + 0x48u), (int)U(rw + 0x4Cu), (int)U(rw + 0x50u), (int)U(rw + 0x54u), (int)U(rw + 0xD0u), (int)U(rw + 0xD4u));
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | disp LCD %x HDMI %x | vram %x %dx%d p %d | EDMAC zmena 1 s %x (bit 0-6 = ch 0-6, 7-13 = ch 0x10-0x16) ch5 %x",
                  (unsigned)ho1_disp(0x24758u), (unsigned)ho1_disp(0x24758u + 4u), (unsigned)(uint32_t)vram_lv.vram, vram_lv.width, vram_lv.height, vram_lv.pitch,
                  (unsigned)ho1_mv, (unsigned)MEM(0xC0F04508u));
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    n += snprintf(b + n, sizeof(b) - n, " | lvfix_on %d te2p_rows %d te2s_n %d x5_act %d crop %d | pruhy %d (potlaceno %d, x5 %d) LAD %d poj %d LAD-OFF %d (potlaceno tiku %d) bounce %d off %d nat %d | volno malloc %d kB alloc %d kB\n",
                  (int)lvfix_on, (int)te2p_rows, (int)te2s_n, (int)x5_act(), &crop_preset_index ? crop_preset_index : -1, (int)bars_n, (int)ho_bars, (int)x5b_n,
                  (int)lvfix_tev[LT_LAD], (int)lvfix_tev[LT_LAD_POJ], (int)lvfix_tev[LT_OFF], (int)ho_lad, (int)lb_n, (int)lvfix_rest, (int)nat_rest,
                  GetFreeMemForMalloc() / 1024, GetFreeMemForAllocateMemory() / 1024);
    if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    #undef U
    FIO_WriteFile(f, b, (size_t)n);
    {   /* b2[2000]: KS1 */ const int n2 = h2_line(b2, (int)sizeof(b2), now, i1, j1, ho1_disp(0x24758u + 4u));   /* H2: radek HDMI2 (vzdy s HDMI1); HV4/HV5 +500 B (max 761 [M FX490] + ~330) */
        FIO_WriteFile(f, b2, (size_t)n2); }
    FIO_CloseFile(f);
    if (why == 1) ho1_ref = 1;
    if (why == 2) ho1_evt = 0;
    ho1_last = now; ho1_n++;
}
#undef b
#undef b2
#define zb ks_x5z_zlog_zb   /* [200] ve sdilenem scratch (KS1) */
static void x5z_zlog(uint32_t now)   /* kit: radek vysledku Z-testu (x5z_zres / x5z_zt = res / tz z x5z_ztest) */
{
    /* zb[200]: KS1 */
    snprintf(zb, sizeof(zb), "t=%d X5HZ Z-test %s | zok %d res %x chybnych slov 2->5 %d 4->9 %d | PH5 ML 0x19/0x11 2->5 %d zml %d | %d us | paka %d\n", (int)now,
             x5z_zok == 1u ? "OK (p->q, V 1:1)" : "SELHAL ⇒ X5HC 1280", (int)x5z_zok, (unsigned)x5z_zres, (int)x5z_zbad[0], (int)x5z_zbad[1], (int)x5z_zbad[2], (int)x5z_zml, (int)x5z_zt, x5hz_on);
    x5h_put(zb);
}
#undef zb
/* X5H: pojistka (jen HDMI) + radek logu + 1× vypis platna (krok 1 na LCD). rl_task (m0_tick), po vypinaci nic. */
static void x5h_put(const char *b)
{
    if (x5h_logn >= 150u || RECORDING || fx_pwr_ev) return;   /* FX520: 150 (FX519 [M]: 60 radku = ~5 min ⇒ radky vypisu se ztratily) */
    FILE *f = fio_append("ML/LOGS/BOOTFIX.TXT"); if (!f) return;   /* fio_append = fio_ok + DBG_LOG (release bez lvdbg nic) */
    x5h_logn++; FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
#define b ks_x5h_log_b   /* [512] ve sdilenem scratch (KS1) */
#define zb ks_x5h_log_zb   /* [220] ve sdilenem scratch (KS1) */
#define b2 ks_x5h_log_b2   /* [420] ve sdilenem scratch (KS1) */
static void x5h_log(uint32_t now)   /* kit (z x5h_tick, rl_task, po vypinaci se nevola): radek X5H pri zmene / 10 s, X5HZ kopie, 1x vypis platna X5HC */
{
    const uint32_t e0r = MEM(0xC0F04008u);
    static uint32_t lt = 0;
    if (x5h_logq || (x5h_wr && now - lt >= 10000u)) {
        const x5h_t *xh = x5t_w ? x5h_find(x5t_w, x5t_rec) : 0;
        const uint32_t rw = x5t_n ? x5t_rw[0] : 0u, c = MEM(0x2D30Cu);
        const int cok = c >= 0x1000u && c < 0x20000000u && !(c & 3u);
        /* b[512]: KS1 */ int n = snprintf(b, sizeof(b), "t=%d X5H %s | paky lcd %d hdmi %d | overeno HDMI %d lvfix_x5h %d trip %d | sada %d zaznam %dx%d radek X5H %d | zapsano %d (n %d) i2 %d/%d %d/%d rb %d %d %d %d | out_lcd %d mi %x out %d | C0F04008 %x",
            (int)now, x5h_logq == 2 ? "POJISTKA (platno stoji) ⇒ X5H VYP, zpet x1" : x5h_logq ? "zmena" : "trva", x5h_cv, x5h_hdmi, x5h_hdmi_ver(), (int)lvfix_x5h, (int)x5h_trip,
            (int)x5t_w, (int)(x5t_rec >> 16), (int)(x5t_rec & 0xFFFFu), xh ? 1 : 0, (int)x5h_wr, (int)x5h_wn, xh ? xh->hn : 0, xh ? xh->hd : 0, xh ? xh->vn : 0, xh ? xh->vd : 0,
            rw ? (int)MEM(rw + 0x48u) : -1, rw ? (int)MEM(rw + 0x4Cu) : -1, rw ? (int)MEM(rw + 0x50u) : -1, rw ? (int)MEM(rw + 0x54u) : -1,
            lvfix_out_lcd(), (unsigned)hp_mi, (int)x5t_out, (unsigned)e0r);
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        const uint32_t tx = rw ? MEM(rw + 0xDCu) : 150u, ty = rw ? MEM(rw + 0xE0u) : 0u;
        n += snprintf(b + n, sizeof(b) - n, " | platno %dx%d @%d,%d cil %d,%d p%d z%d c%d n%d konec +%d buf %x brana %x/%x | okno %d,%d,%d,%d",
                      xh ? xh->W : 0, xh ? xh->H : 0, (int)tx, (int)ty, xh ? xh->x : 0, xh ? xh->y : 0, x5hc_pos, (int)x5hp_n, (int)x5hp_wait, (int)x5hp_back,
                      xh ? (int)x5h_endxy(xh, tx, ty) : 0, xh ? (unsigned)(e0r - x5h_endxy(xh, tx, ty)) : 0u,
                      (unsigned)shamem_read(0xC0F04010u), xh ? (unsigned)((((uint32_t)xh->H - 1u) << 16) | (2u * xh->W)) : 0u,
                      cok ? (int)MEM(c + 0xA0u) : -1, cok ? (int)MEM(c + 0xA4u) : -1, cok ? (int)MEM(c + 0xA8u) : -1, cok ? (int)MEM(c + 0xACu) : -1);
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        n += snprintf(b + n, sizeof(b) - n, " | X5HB H %d jobu %d oprav %d pre %x maska %x hak %d ds %d a1 %d/%d | trip po %d ms v x5\n", (int)x5hb_H, (int)x5hb_jn, (int)x5hb_fix, (unsigned)x5hb_pre,
                      (unsigned)*(volatile uint32_t *)(0x01E80548u | 0x40000000u), (int)x5j_ret, (int)lv_dispsize, a1a_st == A1A_ON ? 1 : 0, (int)e3_done, (int)x5h_trip_dt);   /* FX512: H-hist (maska 0x80) vs H-trans (0); FX514 trip_dt; X5HC: stav a1 */
        x5h_put(b); x5h_logq = 0; lt = now;
        if (x5z_q || x5z_n || x5z_fail || x5z_bad || x5z_act || x5z_hold) {   /* X5HZ: kopie se ztrojenim (casy od startu kopie; rezerva = do cteni LCD ~41 ms po AW) */
            /* zb[220]: KS1 */
            snprintf(zb, sizeof(zb), "t=%d X5HZ kopie %d->%d y0 %d ch %d H %d brana %x | ok %d chyb %d (krok %d) bad %d jina brana %d | t %d..%d posl %d us | AW %d..%d us | x5cp %d to %d | prevzeti %d ceka %d drzeno %d\n",
                     (int)now, (int)x5z_p, (int)x5z_q, (int)x5z_y0, (int)x5z_ch, (int)x5z_H, (unsigned)x5z_gate, (int)x5z_n, (int)x5z_fail, (int)x5z_err, (int)x5z_bad, (int)x5z_gmis,
                     x5z_n ? (int)x5z_tmin : 0, (int)x5z_tmax, (int)x5z_tlast, (int)o4_csmin, (int)o4_csmax, (int)x5cp_n, (int)x5cp_to, (int)x5z_apn, (int)x5z_pend, (int)x5z_hold);
            x5h_put(zb);
        }
    }
    /* X5HC vypis (FX515 [M]: vypis 8 s po sade padl do ZIVE faze pred A1 ON ⇒ neslozeny buffer): Y 1920×1080 aktualniho bufferu (HDMI, nebo HD buffer na LCD s pakou kroku 1)
     * jen v ustalenem a1 — A po >= 120 snimcich a1 (~5 s), B >= 25 s po A (zivost: pohyb mezi A a B), ML/LOGS/X5HH_<sada>_<vyska zaznamu>A|B.RAW (+ BMP X5HB_ 960×540 u A na HDMI), jen s DBG_LOG (release nic);
     * souhrn sloupcu platna do logu (tmave sloupce Y < 4 = mez V radku inst2 [M FX515 od 1280]), pasy mimo platno. Max 8 vypisu (2 MB) za zapnuti. fio_ok, ne za REC, po vypinaci nic (vstup x5h_tick). */
    static uint32_t dkey = 0, dph = 0, dta = 0;
    const int hd = lvfix_out_lcd() != 1;
    const uint32_t key = x5t_w ^ (x5t_rec * 7u);
    if (key != dkey) { dkey = key; dph = 0; dta = 0; }
    /* FX528 (FX527): vypis bezi v rl_task jako pl_tick prehravace ⇒ zapis ~3 MB na SD (prehravac soucasne cte .M00)
     * blokoval rl_task az 10 s [M FX527: radky 78,8 → 88,5 s] ⇒ OSD prehravace stalo (FX524–527 „obraz stoji“ = lista; obraz PB7/PZ7 [M] zivy) ⇒ v sezeni prehravace NE. */
    if (DBG(DBG_LOG) && x5h_dump < 8u && dph < 2u && (hd ? x5h_hdmi : x5h_cv) && x5h_wr && !(*lvdbg_lvd->ps).on && !(*lvdbg_lvd->ps).ui_lock && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 5
        && a1a_st == A1A_ON && e3_done >= 120u && (dph == 0u || now - dta >= 25000u) && (*lvdbg_lvd->fio_ok)()) {
        const x5h_t *xh = x5h_find(x5t_w, x5t_rec);
        const uint32_t rw0 = x5t_n ? x5t_rw[0] : 0u, Xc = rw0 ? MEM(rw0 + 0xDCu) : 150u, Yc = rw0 ? MEM(rw0 + 0xE0u) : 0u;
        const uint32_t buf = xh ? e0r - x5h_endxy(xh, Xc, Yc) : 0u;   /* baze bufferu = konec EDMAC0 − konec sady (jen v klidu mezi snimky: zarovnani 2 KB) */
        if (!xh || Xc != (x5hc_pos ? xh->x : 150u) || Yc != (x5hc_pos ? xh->y : 0u) || (buf & 0x7FFu) || buf < 0x08000000u || buf + 1920u * 1080u * 2u > 0x20000000u) return;   /* umisteni usazene; jinak dalsi tik */
        x5h_dump++;
        const char *ph = dph ? "B" : "A"; dph++; if (dph == 1u) dta = now | 1u;   /* ML snprintf bez %c */
        const uint32_t Wc = xh->W, Hc = xh->H;
        uint8_t *row = malloc(1920u * 8u + 480u * 4u); uint32_t *cs = row ? (uint32_t *)(row + 1920u * 8u) : 0;   /* cs = soucty Y po 4 sloupcich v radcich platna */
        char fn[40]; snprintf(fn, sizeof(fn), "ML/LOGS/X5HH_%d_%d%s.RAW", (int)x5t_w, (int)(x5t_rec & 0xFFFFu), ph);   /* + vyska zaznamu: 2K Full i 3.3K 16:9 = sada 1643 */
        FILE *f = row ? fio_create(fn) : 0; uint32_t sl = 0, nl = 0, sr = 0, nr = 0, sp = 0, np = 0;
        if (row) for (uint32_t k = 0; k < 480u; k++) cs[k] = 0;
        if (f) { for (uint32_t y = 0; y < 1080u; y += 8u) {
                     for (uint32_t r = 0; r < 8u; r++) { const volatile uint8_t *src = (const volatile uint8_t *)((buf + (y + r) * 3840u + 1u) | 0x40000000u);
                         uint8_t *d = row + r * 1920u;
                         for (uint32_t x = 0; x < 1920u; x++) d[x] = src[2u * x];
                         if (y + r >= Yc && y + r < Yc + Hc) { for (uint32_t x = 0; x < 1920u; x += 4u) cs[x >> 2] += (uint32_t)d[x] + d[x + 1u] + d[x + 2u] + d[x + 3u];
                                          for (uint32_t x = 0; x + 8u <= Xc; x += 8u) { sl += d[x]; nl++; }
                                          for (uint32_t x = Xc + Wc + 8u; x < 1920u; x += 8u) { sr += d[x]; nr++; } }
                         else if (!((y + r) & 7u)) for (uint32_t x = 0; x < 1920u; x += 16u) { sp += d[x]; np++; } }   /* mimo radky platna (nad i pod) */
                     FIO_WriteFile(f, row, 8u * 1920u); }
                 FIO_CloseFile(f); }
        int fb_ok = 0; char fb[40]; fb[0] = 0;
        if (row && hd && dph == 1u) {
            snprintf(fb, sizeof(fb), "ML/LOGS/X5HB_%d_%dA.RAW", (int)x5t_w, (int)(x5t_rec & 0xFFFFu));
            FILE *g = fio_create(fb); uint8_t *bv = bmp_vram();
            if (g && bv) { for (int y = BMP_H_MINUS; y < BMP_H_PLUS; y += 8) {
                               for (int r = 0; r < 8; r++) { const uint8_t *src = bv + BM(BMP_W_MINUS, y + r); for (int x = 0; x < BMP_TOTAL_WIDTH; x++) row[r * BMP_TOTAL_WIDTH + x] = src[x]; }
                               FIO_WriteFile(g, row, 8u * (uint32_t)BMP_TOTAL_WIDTH); }
                           fb_ok = 1; }
            if (g) FIO_CloseFile(g);
            {   char fi[40]; snprintf(fi, sizeof(fi), "ML/LOGS/X5HI_%d_%dA.RAW", (int)x5t_w, (int)(x5t_rec & 0xFFFFu));   /* FX522: i idle buffer BMP (FX520/521: idle cerny ⇔ obraz HDMI skryty — hypoteza) */
                FILE *gi = fio_create(fi); uint8_t *bi = bmp_vram_idle();
                if (gi && bi) for (int y = BMP_H_MINUS; y < BMP_H_PLUS; y += 8) {
                    for (int r = 0; r < 8; r++) { const uint8_t *src = bi + BM(BMP_W_MINUS, y + r); for (int x = 0; x < BMP_TOTAL_WIDTH; x++) row[r * BMP_TOTAL_WIDTH + x] = src[x]; }
                    FIO_WriteFile(gi, row, 8u * (uint32_t)BMP_TOTAL_WIDTH); }
                if (gi) FIO_CloseFile(gi); }
        }
        /* souhrn: sloupce platna po 4 px (prumer Y v radcich platna) — tmave skupiny (Y < 4), prvni tmava zleva, prumer platna bez kraje, poslednich 16 px */
        int ndark = 0, fdark = -1; uint32_t mid = 0, edge = 0, nm = 0, ne = 0;
        if (row && f) {
            for (uint32_t k = (Xc + 3u) >> 2; k < ((Xc + Wc) >> 2) && k < 480u; k++) {   /* jen cele skupiny uvnitr platna (c0 >= 0) */
                const uint32_t m = cs[k] / (4u * Hc), c0 = (k << 2) - Xc;
                if (m < 4u) { ndark++; if (fdark < 0) fdark = (int)c0; }
                if (c0 + 16u >= Wc) { edge += m; ne++; } else { mid += m; nm++; }
            }
        }
        if (row) free(row);
        /* b2[420]: KS1 */ snprintf(b2, sizeof(b2), "t=%d X5HC vypis %s %s z %x%s%s | %d %dx%d platno %dx%d@%d,%d a1 %d | tma %d od %d | Y platno %d kraj %d | mimo L %d P %d N/P %d\n",
                              (int)now, ph, f ? fn : "NEJDE", (unsigned)buf, fb_ok ? " + " : "", fb_ok ? fb : "", (int)x5t_w, (int)(x5t_rec >> 16), (int)(x5t_rec & 0xFFFFu), (int)Wc, (int)Hc, (int)Xc, (int)Yc, (int)e3_done,
                              ndark, fdark, nm ? (int)(mid / nm) : -1, ne ? (int)(edge / ne) : -1,
                              nl ? (int)(sl / nl) : -1, nr ? (int)(sr / nr) : -1, np ? (int)(sp / np) : -1);
        x5h_put(b2);
    }
}
#undef b
#undef zb
#undef b2
static void hfrr_ssd_hook(uint32_t *regs)   /* ssd_hook (init LV) — jen cteni */
{
    const int v720 = video_mode_resolution == 1;   /* HP1R (28.11.): i Canon 720p (3x3 45–59.94) = klic slotu pro HP1 (sonda HF7P0 slot za behu cte 0) */
    if (!DBG(DBG_M0) || lv_dispsize != 1 || x5_act()) return;
    if (!v720 && (lvfix_on || !&crop_preset_index || (crop_preset_index != 0 && crop_preset_index != 14))) return;
    hfrr_vr = v720 ? 1u : 0u;
    uint32_t h1, h2, h = ssd_handle(regs[4], &h1, &h2);
    if (!h) return;
    const uint32_t d = h + 8u;
    for (uint32_t k = 0; k < 124u; k++) hfrr_ssd[k] = MEM(d + 4u * k);
    hfrr_d = d; hfrr_n++; hfrr_t = (uint32_t)get_ms_clock();
}
static void c169_log_k(uint32_t now, const char *what)   /* udalost do BOOTFIX (max 32 za zapnuti, jen pres fio_ok, ne po vypinaci) */
{
    if (c169_logn >= 32u || fx_pwr_ev || !(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    c169_logn++;
    const uint32_t rw = c169_rw();
    char b[640];
    int n = snprintf(b, sizeof(b), "t=%d C169 %s | te2 %x: +20 %d +24 %d +28 %d +2C %d +38 %d +3C %d | 6804 %x disp %d ch5 %x | ", (int)now, what, (unsigned)rw,
                     (int)MEM(rw + 0x20u), (int)MEM(rw + 0x24u), (int)MEM(rw + 0x28u), (int)MEM(rw + 0x2Cu), (int)MEM(rw + 0x38u), (int)MEM(rw + 0x3Cu),
                     (unsigned)shamem_read(0xC0F06804u), (int)lv_dispsize, (unsigned)MEM(0xC0F04508u));
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    n += c169_text(b + n, (int)sizeof(b) - 2 - n);
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    b[n++] = '\n';
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void c169h_log_k(uint32_t now, const char *what)   /* udalost do BOOTFIX (max 24 za zapnuti, jen pres fio_ok, ne po vypinaci) */
{
    if (c169h_logn >= 24u || fx_pwr_ev || !(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    c169h_logn++;
    static char b[400];
    const uint32_t rw = c169h_rw();
    const int n = snprintf(b, sizeof(b), "t=%d C169H %s | cfg %d mozno %d vlastnik %d zivy %d | (1,0) +08 %d +1C %d +48 %d +50 %d +5C %d +D0 %d x %d | 04010 %x radek %d,%d"
                           " | seen %d sub %d rb %d miss %d bad %d navrat %d hak %d (selhal %d) posun %d bounce %d\n",
                           (int)now, what, c169h_cfg, (int)c169h_can(), (int)c169h_own, (int)c169h_live, (int)MEM(rw + 0x08u), (int)MEM(rw + 0x1Cu), (int)MEM(rw + 0x48u),
                           (int)MEM(rw + 0x50u), (int)MEM(rw + 0x5Cu), (int)MEM(rw + 0xD0u), (int)MEM(rw + 0xDCu), (unsigned)shamem_read(0xC0F04010u),
                           (int)*(volatile uint32_t *)((0x01E8053Cu + 0x10u) | 0x40000000u), (int)*(volatile uint32_t *)((0x01E8053Cu + 0x14u) | 0x40000000u),
                           (int)c169h_seen, (int)c169h_sub, (int)c169h_rb, (int)c169h_miss, (int)c169h_bad, (int)c169h_rest, (int)hv8_ret, (int)c169h_hookf, (int)hv8_add, (int)c169h_bn);
    FIO_WriteFile(f, b, n < (int)sizeof(b) ? n : (int)sizeof(b) - 1); FIO_CloseFile(f);
}
static void lvg_log_k(uint32_t now, int src, uint32_t why, const char *what)
{
    if (lvg_logn >= 48u) return;   /* strop radku za zapnuti */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    lvg_logn++;
    char b[300]; int n = snprintf(b, sizeof(b), "t=%d LVG %s %s | duvod %x | full/s %d rows %d fz %d half %d 6804 %x lvfix %d | reinit %d ok %d odm %d det %d giveup %d | rezim %d\n",
                                  (int)now, (src >= 0 && src < LVG_SRC_N) ? lvg_name[src] : "?", what, (unsigned)why, (int)dv_s_full, (int)dv_lastrows, (int)wd_frozen, (int)fz_half,
                                  (unsigned)shamem_read(0xC0F06804u), (int)lvfix_on, (int)lvfix_tev[LT_LVG], (int)lvfix_tev[LT_LVG_OK], (int)lvfix_tev[LT_LVG_DENY],
                                  (int)lvfix_tev[LT_LVG_DET], (int)lvfix_tev[LT_LVG_GIVEUP], lvg_eff());
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void lad_off_log_k(uint32_t now, const char *what, uint32_t p)
{
    if (!(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    #define U(a) (*(volatile uint32_t *)((a) | 0x40000000u))
    char b[520]; int n = snprintf(b, sizeof(b), "t=%d FX8 LAD-OFF %s | ch5 %x | FX40 #%d pred %d ms duvod %d | bounce #%d ret %d | 6804 %x | EEKO maska %x +28 %x +2C %x mi %x out %dx%d",
                                  (int)now, what, (unsigned)p, (int)fx40_n, (int)(now - fx40_t), (int)fx40_why, (int)fx8_offb, (int)fx8_offr, (unsigned)shamem_read(0xC0F06804u),
                                  (unsigned)U(0x01E80548u), (unsigned)U(0x01E8053Cu + 0x28u), (unsigned)U(0x01E8053Cu + 0x2Cu),
                                  (unsigned)((U(0x01E8053Cu + 0x10u) << 16) | (U(0x01E8053Cu + 0x14u) & 0xFFFFu)), (int)U(0x01E81F74u + 4u), (int)U(0x01E81F74u + 0x10u));
    /* FX342 [M]: radek te2 v DRAM pri zaseku = po bounce (nativ) ⇒ stary radek v D-cache EEKO. S9: aktivni radek z mi (i,j) (log FX342 tiskl te2r_row = (1,0), aktivni je (1,4))
     * + podpis HW LCD (shamem jako M0): zasek 11590 04F9077F / 04FF077F, 112C8 001C0911, 11308 00550311; zdravy nativ 027F03BF / 00550304 / 00550304. */
    {   const uint32_t i1 = U(0x01E8053Cu + 0x10u), j1 = U(0x01E8053Cu + 0x14u);
        const uint32_t row = (i1 < 7u && j1 < 5u) ? (0x41E4C52Cu + i1 * 0x488u + j1 * 0xE8u) : te2r_row;
        static const uint8_t o[17] = { 0x00, 0x08, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0xD0 };
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        n += snprintf(b + n, sizeof(b) - n, " | LCD 11590 %x 112C8 %x 11308 %x | R1 red %d pool %x", (unsigned)shamem_read(0xC0F11590u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (int)r1_red, (unsigned)MEM(r1_pool[5]));
        if (row) { if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
            n += snprintf(b + n, sizeof(b) - n, " | te2 %x:", (unsigned)row);
            for (int k = 0; k < 17 && n < (int)sizeof(b) - 12; k++) n += snprintf(b + n, sizeof(b) - n, " %x", (unsigned)MEM(row + o[k])); } }
    #undef U
    if (n > (int)sizeof(b) - 2) n = (int)sizeof(b) - 2;
    b[n++] = '\n';
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void fx8_lad_log_k(uint32_t now, const char *what, uint32_t p)
{
    if (!(*lvdbg_lvd->fio_ok)()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[320]; int n = snprintf(b, sizeof(b), "t=%d FX8 LAD %s | ch5 %x | od konce prehravace %d ms | FIRE v rade %d, patch n %d | 6804 %x disp %d | bounce %d ok %d, stara %d | LCD 11590 %x 112C8 %x 11308 %x | R1 red %d pool %x\n",
                                  (int)now, what, (unsigned)p, fx8_pse ? (int)(now - fx8_pse) : -1, (int)e2f_run, (int)eeko_crop_n, (unsigned)shamem_read(0xC0F06804u),
                                  display_is_on() ? 1 : 0, (int)fx8_nb, (int)fx8_ok2, (int)fx8_fb,
                                  (unsigned)shamem_read(0xC0F11590u), (unsigned)shamem_read(0xC0F112C8u), (unsigned)shamem_read(0xC0F11308u), (int)r1_red, (unsigned)MEM(r1_pool[5]));   /* S9: zrcadlo te2 v D-cache EEKO pri ZAPNUTI (hypoteza) */
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void bs_regs_log_k(const char *why)
{
    if (!(*lvdbg_lvd->fio_ok)()) return;   /* CL2: i cteni FIREREF ne za REC / startu REC */
    uint32_t ref[WD_NR]; int have = 0;
    {   char b[400]; memset(b, 0, sizeof(b));
        if (read_file("ML/DATA/FIREREF.TXT", b, sizeof(b) - 1) > 0) { char *q = b; have = 1;
            for (int i = 0; i < WD_NR; i++) { ref[i] = (uint32_t)strtoul(q, &q, 16); if (!q || !*q) { if (i < WD_NR - 1) have = 0; break; } } } }
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[700]; int n = snprintf(b, sizeof(b), "t=%d %s | rows %d full/s %d part %d drop %d other %d frozen %d armed %d 6804 %x | odlisne od reference:", (int)get_ms_clock(), why,
        (int)dv_lastrows, (int)dv_s_full, (int)dv_s_part, (int)dv_s_drop, (int)dv_s_other, (int)wd_frozen, (int)pset_armed, (unsigned)shamem_read(0xC0F06804u));
    if (!have) n += snprintf(b + n, sizeof(b) - n, " (reference zatim neni)");
    else for (int i = 0; i < WD_NR; i++) { uint32_t v = (uint32_t)shamem_read(wd_reg[i]); if (v != ref[i]) n += snprintf(b + n, sizeof(b) - n, " %x:%x(ref %x)", (unsigned)(wd_reg[i] & 0xFFFFFu), (unsigned)v, (unsigned)ref[i]); }
    n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void bs_ref_save_k(void)
{
    uint32_t sz; if (FIO_GetFileSize("ML/DATA/FIREREF.TXT", &sz) == 0) return;
    FIO_CreateDirectory("ML/DATA"); FILE *f = FIO_CreateFile("ML/DATA/FIREREF.TXT"); if (!f) return;
    char b[400]; int n = 0; for (int i = 0; i < WD_NR; i++) n += snprintf(b + n, sizeof(b) - n, "%x ", (unsigned)shamem_read(wd_reg[i]));
    n += snprintf(b + n, sizeof(b) - n, "\n"); FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
#define b ks_o4l_log_k_b   /* [520] ve sdilenem scratch (KS1) */
static void o4l_log_k(uint32_t now, uint32_t end)
{
    /* b[520]: KS1 */ const uint32_t dt = now - o4l_ts, al = a1a_alloc() - o4l_s[3];
    snprintf(b, sizeof(b), "t=%d O4L faze %d %s%s | %d ms snimku %d | RD n %d min %d max %d prum %d us | lean RD %d mis %d bad %d prepnuti %d | rewind %d fail %d | alloc/s %d | ord ok %d bad %d geo_bad %d | 38024 prvni %x posl %x | RD rb 10 %x 14 %x 18 %x 1C %x | latch max %d us | slurp max %d us\n",
             (int)now, (int)o4l_ph, X5_HALF(x5a1_wt) ? "trvale L (Half-lean W 2176, radek 3808 B)" : "trvale L (lean W 1760, radek 3080 B)", end ? " (konec sezeni)" : "", (int)dt, (int)(e3_done - o4l_s[0]),
             (int)o4l_rdn, o4l_rdmin == 0xFFFFFFFFu ? -1 : (int)o4l_rdmin, (int)o4l_rdmax, o4l_rdn ? (int)(o4l_rdsum / o4l_rdn) : -1,
             (int)(o4l_nl - o4l_s[7]), (int)(o4l_mis - o4l_s[8]), (int)(o4l_bad - o4l_s[9]), (int)o4l_sw,
             (int)(e6_rw - o4l_s[1]), (int)(e6_rw_fail - o4l_s[2]), dt ? (int)(al * 1000u / dt) : 0,
             (int)(a1t_ord_ok - o4l_s[4]), (int)(a1t_ord_bad - o4l_s[5]), (int)(o4_geo_bad - o4l_s[6]),
             (unsigned)o4l_rbf, (unsigned)shamem_read(0xC0F38024u), (unsigned)o4l_rb[0], (unsigned)o4l_rb[1], (unsigned)o4l_rb[2], (unsigned)o4l_rb[3], (int)r4a_latmax, (int)r4a_slmax);
    a1a_put(b);
    snprintf(b, sizeof(b), "  O4L faze %d ukazatel: RD nedojel %d (ukazatel na konci dat %d) stall %d\n",
             (int)o4l_ph, (int)(o4l_unf - o4l_s[10]), (int)(o4l_unfend - o4l_s[11]), (int)o4l_stl);   /* U13: casova osa ukazatele (recon sonda FX230) pryc */
    a1a_put(b);
}
#undef b
#define b ks_a1a_log_on_k_b   /* [560] ve sdilenem scratch (KS1) */
static void a1a_log_on_k(uint32_t now)
{
    /* b[560]: KS1 */
    snprintf(b, sizeof(b), "t=%d FX170 A1 ON #%d: od LV x5 %d %d ms, od klidu %d ms (settle %d) | 1. snimek do %d ms po zbrojeni | jas %s (H prep %d) | rb0 %x wmiss %d arm->latch %d us | okno 383D4 %x a1win %d | P on %d bad %d H notab %d Vsub %d | snimku %d | a1e beg %d end %d kill %d fail %d | FX294 WAIT blok %x (posl %x) naposled +%d ms od LV x5 | FX296 kryt %d ms (epizod %d, prekresleni %d, strop %d)\n",
             (int)now, (int)a1a_non, (int)x5a1_wt, (int)(a1a_t0 - a1a_tlv), (int)(a1a_t0 - a1a_tc), (int)a1a_sset, a1a_tf ? (int)(a1a_tf - a1a_t0) : -1, a1a_jok ? "0x12+P+H" : "0x10 bez P/H", (int)a1a_hp,
             (unsigned)a1s_rb0, (int)a1s_wmiss, (int)a1s_dl, (unsigned)shamem_read(0xC0F383D4u), &crop_x5_a1win ? crop_x5_a1win : -1, (int)a1p_on, (int)a1p_bad, (int)a1h_notab, (int)a1h_vsub,
             (int)e3_done, (int)a1e_nbeg, (int)a1e_nend, (int)a1e_nkill, (int)a1e_fail, (unsigned)a1a_sbb, (unsigned)a1a_sbl, (int)a1a_sbt, (int)a1c_last, (int)a1c_n, (int)a1c_rd, (int)a1c_ncap);
    a1a_put(b);
    if (X5_35(x5a1_wt) && a1a_non <= 6u) a1a_put(a1a_tb);   /* CZ4: + Full; FX244: + Full REC */
    if (x5a1_wt == 1795u || x5a1_wt == 1799u) NotifyBox(2500, "3.5K test A: RD as before");   /* CZ10 (rameno B pryc v UK24; 1795/1799 viz plan C U8) */   /* CZ1: geometrie brany (RAW/ch4/okno/pady/STOP) i pri uspechu — 3.5K dosud nemerena [O] */
}
#undef b
static void og2_put(const char *b)   /* 1 radek do BOOTFIX (fio_ok); ne za REC, ne po vypinaci */
{
    if (og2_nlog >= OG2_NLOG || RECORDING || fx_pwr_ev || !(*lvdbg_lvd->fio_ok)()) return;
    if (og2_rec || og2_prep) return;   /* OG5: klip s nahledem za REC (PREPARING..STOPPED) — mlv_lite zaklada / dopisuje soubory, citace nese LVR kitu */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    og2_nlog++; FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
static void og2_log_stop_k(uint32_t now, uint32_t kill)   /* kit: radek OG2 STOP (z og2_end, po uklidu stavu) */
{
    const uint32_t dt = now - og2_t0 ? now - og2_t0 : 1u;
    snprintf(og2_b, sizeof(og2_b), "t=%d OG2 STOP #%d (%s) %s duvod %x%s | %d ms, snimku %d = %d sn/s x100 | RD %d..%d us, RD mimo RAM %d, RD bezel pri STOP %d | ch13 timeout %d/%d | ch4 bezel pri RD %d, pri STOP %d | rewind %d (selhalo %d) | zivost RAW %d/%d vzorku | e12 sub %d skip %d | og2_en %d r0 %d c0 %d | FX59 abort ziveho ch4 %d\n",
             (int)now, (int)og2_nses, LVFIX_BUILD, og2_k == 1u ? "OPEN-GATE" : "ANAM-FULLRES", (unsigned)og2_why, kill ? " KILL" : "", (int)dt, (int)e3_done, (int)((uint64_t)e3_done * 100000u / dt),
             e3_rdmin == 0xFFFFFFFFu ? -1 : (int)e3_rdmin, (int)e3_rdmax, (int)og2_rdbad, (int)(e2_rdab - og2_rdab0), (int)e11_to, (int)(e11_ok + e11_to), (int)ser_ch4_seen, (int)og2_c4s,
             (int)e6_rw, (int)e6_rw_fail, (int)og2_hchg, (int)og2_hn, (int)e12_sub, (int)a1f_e12skip, (int)og2_pv, (int)og2_r0, (int)og2_c0, (int)og2_slwab);   /* OG3: og2_en ⇒ efektivni pozadavek sezeni; FX679: aborty od zapnuti */
    og2_put(og2_b);
}
/* OG3: Crop mood 5.8K / 5.7K 1.53 chce nahled, ale RAW neni (RAW video OFF) nebo ma jinou geometrii ⇒ 1× na start LV hlaska + radek BOOTFIX.
 * FX670: jen TRVALY stav — RAW video VYP (volba mlv_lite), nebo RAW buffer s KONZISTENTNI raw_info (roztec = sirka × bpp / 8), oboji beze zmeny >= 4 s.
 * Prechodny stav po prepnuti z jineho rezimu (FX668 [M]: 5936x3930 roztec 3640 do OG1 / raw_update, ~4–6 s po startu LV) nebo chybejici buffer pri RAW ON
 * (OG1 mlv_lite jeste nedobehl) nic nehlasi (og2_ng_tr = tiku v prechodnem stavu, do radku NELZE). */
static void og2_log_nelze_k(uint32_t now, int cpi, int raw)   /* kit: radek OG2 NELZE (z og2_nogeo) */
{
    const uint32_t rb = (uint32_t)raw_info.buffer, rw = (uint32_t)raw_info.width, rh = (uint32_t)raw_info.height, rp = (uint32_t)raw_info.pitch, bpp = (uint32_t)raw_info.bits_per_pixel;
    snprintf(og2_b, sizeof(og2_b), "t=%d OG2 NELZE (%s) cpi %d pozadavek %d RAW video %d | 6804 %x | raw buf %x %dx%d pitch %d bpp %d (ocekavano 5936x3930/10388 nebo 2080x3820/3640) | prechodnych tiku %d\n",
             (int)now, LVFIX_BUILD, cpi, (int)og2_req(), raw, (unsigned)shamem_read(0xC0F06804u), (unsigned)rb, (int)rw, (int)rh, (int)rp, (int)bpp, (int)og2_ng_tr);   /* 12 konverzi = 12 argumentu */
    og2_put(og2_b);
}
static void og2_log_snelze_k(uint32_t now, uint32_t k, int r)   /* kit: radek OG2 START NELZE (z og2_tick) */
{
    snprintf(og2_b, sizeof(og2_b), "t=%d OG2 START NELZE (%s) rezim %d kod %d | IN-A stin 38080 %x 38088 %x 38090 %x 38094 %x | raw %x %dx%d pitch %d\n", (int)now, LVFIX_BUILD, (int)k, r,
             (unsigned)pn_80, (unsigned)pn_88, (unsigned)pn_90, (unsigned)pn_94, (unsigned)raw_info.buffer, (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch);
    og2_put(og2_b);
}
static void og2_log_on_k(uint32_t now)   /* kit: radek OG2 ON (z og2_tick, 2 s po startu sezeni) */
{
    snprintf(og2_b, sizeof(og2_b), "t=%d OG2 ON #%d (%s) %s | snimku %d za %d ms | RD %d..%d us | zdroj %x pitch %d r0 %d c0 %d | H %d (RD %d r.) | RD 30A0C %x 10 %x 14 %x 18 %x 1C %x 24 %x 28 %x | ch13 to %d/%d | ch4 pri RD %d | tail %d | start po menu %d (celkem %d)\n",
             (int)now, (int)og2_nses, LVFIX_BUILD, og2_k == 1u ? "OPEN-GATE" : "ANAM-FULLRES", (int)e3_done, (int)(now - og2_t0), e3_rdmin == 0xFFFFFFFFu ? -1 : (int)e3_rdmin, (int)e3_rdmax,
             (unsigned)e2_src, (int)og2_pitch, (int)og2_r0, (int)og2_c0, (int)PN_H(), (int)(PN_H() + 62u),
             (unsigned)shamem_read(E18_BASE + 0x0Cu), (unsigned)shamem_read(E18_BASE + 0x10u), (unsigned)shamem_read(E18_BASE + 0x14u), (unsigned)shamem_read(E18_BASE + 0x18u),
             (unsigned)shamem_read(E18_BASE + 0x1Cu), (unsigned)shamem_read(E18_BASE + 0x24u), (unsigned)shamem_read(E18_BASE + 0x28u), (int)e11_to, (int)(e11_ok + e11_to), (int)ser_ch4_seen, (int)og2_clr, (int)og2_lastfast, (int)og2_nfast);
    og2_put(og2_b);
}
static void ky_flush_k(void)   /* kit: zapis radku posledni epizody z tiku */
{
    if (!ky_ln || !(*lvdbg_lvd->fio_ok)() || fx_pwr_ev || ml_shutdown_requested) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, ky_lb, (size_t)ky_ln); FIO_CloseFile(f); }
    ky_ln = 0;
}
extern volatile uint32_t __attribute__((weak)) crop_hb[6], lvfix_hp1_need, lvfix_hp1[48];   /* HB1 (crop_rec auto restart HP1 po zapnuti v 720p HFR) */
static void ky_log_k(const char *why, uint32_t now)   /* kit: jen naformatovat (bez FIO, i v uloze lvplay pri ustupu); zapise ky_flush z tiku */
{
    if (ky_ln) ky_llost++;
    char *b = ky_lb;
    const int n = snprintf(b, sizeof(ky_lb), "t=%d KRYT2 ep %d %s: kryt %d ms (vlastnik hotov +%d ms) | cil %s pripraven %d ms, ziv %d ms | konec %s | 6804 %x ds %d | prekr %d paleta %d tab %d displej %d bmp_on %d | klaves %d (KL1 uvod %d a1c %d) | hdmi %d gd %d | OG2 1. snimek %d ms (epizod OG %d, strop %d)\n",
                           (int)now, (int)ky_ep, ky_ken[ky_ke], (int)(now - ky_t0), ky_tok ? (int)(ky_tok - ky_t0) : -1, ky_ktn[ky_tgt], ky_rdy_t ? (int)(ky_rdy_t - ky_t0) : -1,
                           ky_ziv_t ? (int)(ky_ziv_t - ky_t0) : -1, why, (unsigned)ky_r6, (int)ky_ds, (int)ky_rd, (int)ky_re, (int)ky_tab, (int)ky_dsp, (int)ky_bmpon, (int)ky_keys, (int)kl_eat[1], (int)kl_eat[2], ky_hd, ky_gd,
                           ky_og_t ? (int)(ky_og_t - ky_t0) : -1, (int)ky_ogn, (int)ky_ogcap);   /* 24 konverzi = 24 argumentu */
    int m = n > (int)sizeof(ky_lb) - 2 ? (int)sizeof(ky_lb) - 2 : n;
    if (m > 0 && b[m - 1] == '\n') m--;   /* HB1 pripojit na tentyz radek */
    if (ky_hd) {   /* sonda pasu HDMI (H1 pas prorazeny v real / H2 HDMI ukazuje idle / H3 prechod bez tohoto krytu) */
        m += snprintf(b + m, sizeof(ky_lb) - m, " | HDMI pasy (vzorku %d): pas real %d idle %d, okno real %d idle %d",
                      (int)ky_pb[0], (int)ky_pb[1], (int)ky_pb[2], (int)ky_pb[3], (int)ky_pb[4]);   /* 5 konverzi = 5 argumentu */
        if (m > (int)sizeof(ky_lb) - 2) m = (int)sizeof(ky_lb) - 2; }
    if (&crop_hb[0] && &lvfix_hp1[0])
        m += snprintf(b + m, sizeof(ky_lb) - m, " | HB1 restart %d (intro %d) n1 %d n2 %d odm %d t %d need %d | HP1 kl %d/%d apl %d vyp %d\n",
                      (int)crop_hb[0], (int)crop_hb[5], (int)crop_hb[1], (int)crop_hb[2], (int)crop_hb[3], (int)crop_hb[4], (int)lvfix_hp1_need,
                      (int)lvfix_hp1[0], (int)lvfix_hp1[2], (int)lvfix_hp1[13], (int)lvfix_hp1[14]);   /* 11 konverzi = 11 argumentu */
    else m += snprintf(b + m, sizeof(ky_lb) - m, "\n");
    ky_ln = m > (int)sizeof(ky_lb) - 1 ? (int)sizeof(ky_lb) - 1 : m;
}
static void ky_cfg_log_k(uint32_t now)   /* kit: 1 radek KRYT2 konfig (KR1) po zapnuti */
{
    if (!ky_cfg && (*lvdbg_lvd->fio_ok)()) { ky_cfg = 1;
        char b[280]; const int n = snprintf(b, sizeof(b), "t=%d KRYT2 konfig (KR1): vstupy REC LV RESUME MENU(OG) ZOOM(1x1) ZRAM(OG, lupa projde) | tlacitka za krytu spolknuta (KL1: i uvodni obrazovka + a1c; lvplay Loading + priprava sezeni) | sem %x | strop 4 s (C11A 5 s, OG 9 s, REC Saving + 4 s)\n",   /* FX668: 160 B usekalo konec radku [M FX667: dalsi zaznam na temze radku] */
                                            (int)now, (unsigned)(uint32_t)ky_sem);
        FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (f) { FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f); } }
}
static void c169h_info(char *b, int n)   /* debug kit: stav vpravo v menu */
{
    snprintf(b, n, "%s | live %d bad %d", c169h_own ? (c169h_live ? "active" : "armed") : c169h_can() ? "idle" : "blocked", (int)c169h_livn, (int)c169h_bad);
}
static void c169_info(char *b, int n)   /* debug kit: stav vpravo v menu */
{
    snprintf(b, n, "%s | init %d bad %d", c169_app ? "active" : c169_own ? "armed" : lvfix_c169_ok ? "idle" : "blocked", (int)c169_init, (int)c169_bad);
}
static MENU_SELECT_FUNC(lvfix_zapis)
{
    char fn[32]; uint32_t sz; int i;
    if (!RECORDING) { ply_n = 0; ply_arm = 1; }   /* PLAY1: po stisku 6 zprav developu ⇒ LVPnn.TXT */
    for (i = 0; i < 100; i++) { snprintf(fn, sizeof(fn), "ML/LOGS/LVF%02d.TXT", i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    if (i >= 100) { NotifyBox(3000, "LVF00..99 full - delete ML/LOGS/LVF*"); return; }
    FILE *f = FIO_CreateFile(fn);
    if (!f) { NotifyBox(3000, "Write failed"); return; }
    char b[512];
    int n = snprintf(b, sizeof(b),
        "PLAY6 %s t=%d ms E2[ret %d arm %d stav %d kick %d rd %d] wd %d (pozdni/s %d max %d, duvod %d reg %x, naucen %d maska %x) dev/s cele %d cast %d vypadek %d jine %d radku %d test %d lvg_det %d\nfix=%d arb=%d E0C=%x arb_sub=%d arb_seen=%d\n"
        "stop_listu=%d cekano=%d max_us=%d to=%d br=%d\n"
        "start_listu=%d zh=%d stop_start_max_us=%d mezera_max_us=%d\n",
        fn, (int)get_ms_clock(), e2_ret, (int)e2_arm, (int)e2_state, (int)e2_kick, (int)e2_rd_n, (int)wd_n, (int)wd_fps, (int)wd_late_max, (int)wd_why, (unsigned)wd_why_reg, (int)wd_have, (unsigned)wd_mask, (int)dv_s_full, (int)dv_s_part, (int)dv_s_drop, (int)dv_s_other, (int)dv_lastrows, (int)wd_test_n, (int)lvfix_tev[LT_LVG_DET], (int)lvfix_on, 0 /* UK5: arb44 = konstanta 0 (format logu beze zmeny) */, (unsigned)shamem_read(0xC0F30E0Cu), 0, (int)arb_seen,
        (int)sw_n, (int)sw_w, (int)sw_max, (int)sw_to, (int)sw_low,
        (int)hd_n, (int)hd_skip, (int)hd_max, (int)hd_gapmax);
    FIO_WriteFile(f, b, n);
    const char *am = get_assert_msg();
    if (am && am[0]) { FIO_WriteFile(f, "\n=== POSLEDNI ASSERT ===\n", 25); FIO_WriteFile(f, (void *)am, strlen(am)); }
    else FIO_WriteFile(f, "\n=== POSLEDNI ASSERT: zadny ===\n", 32);
    cs_write(f);
    FIO_CloseFile(f);
    zap_last = i;
    NotifyBox(3000, "Written %s", fn);
}
static void zapis_info(char *b, int n)
{
    if ((*lvdbg_lvd->rl_state)) snprintf(b, n, "REC log running...");
    else if (rl_last >= 0) { if (rl_last < 100) snprintf(b, n, "REC log LVR%02d", rl_last); else snprintf(b, n, "REC log LVR%d", rl_last); }   /* LVN1 */
    else if (zap_last >= 0) snprintf(b, n, "last LVF%02d", zap_last);
    else snprintf(b, n, "to%d br%d zh%d", (int)sw_to, (int)sw_low, (int)hd_skip);
}
static void zapis_act(void) { lvfix_zapis(0, 1); }
static void lvfix_info(char *b, int n)   /* LVFIX_MOD2: selhani instalace hooku (0 = OK); jinak stin E0C (MOD45/46) + citace prepnuti */
{
    if (sslt_ret || engio_ret || edo_ret || rov_ret || sed_ret || ssd_ret || pya_gr_ret || pya_aw_ret)
        snprintf(b, n, "HOOK ERR s%d e%d d%d r%d sd%d ss%d g%d a%d", (int)sslt_ret, (int)engio_ret, (int)edo_ret, (int)rov_ret,
                 (int)sed_ret, (int)ssd_ret, pya_gr_ret, pya_aw_ret);
    else
        snprintf(b, n, "E0C %x s%d/%d to%d br%d zh%d", (unsigned)shamem_read(0xC0F30E0Cu), 0, (int)arb_seen,
                 (int)sw_to, (int)sw_low, (int)hd_skip);
}
static void hw_info(char *b, int n)
{
    if (hpw_bad) snprintf(b, n, "BAD %x lv%d", (unsigned)hw_bad_h, (int)hw_bad_lv);
    else snprintf(b, n, "ok %d | g%d a%d h%d", (int)hw_checks, (int)dg_calls, (int)dg_aborts, dg_ret);
}
static void lvg_info(char *b, int n)   /* LVG1: ucinny rezim + citace (vpravo v menu) */
{
    static const char *const e[3] = { "OFF", "Log only", "ON" };
    snprintf(b, n, "%s | det %d fix %d ok %d", e[lvg_eff()], (int)lvfix_tev[LT_LVG_DET], (int)lvg_n[LVG_WD], (int)lvfix_tev[LT_LVG_OK]);
}
extern volatile uint32_t kib_r1_st __attribute__((weak)), kib_r1_copy __attribute__((weak)), kib_r1_t __attribute__((weak)),
    kib_r1_t0 __attribute__((weak)), kib_r1_n __attribute__((weak)), kib_r1_lv __attribute__((weak)), kib_r1_pre __attribute__((weak));   /* R1 jadra (boot-hack.c) */
extern volatile uint32_t kib_gpw[4] __attribute__((weak)), kib_gpw_n __attribute__((weak));   /* GUI 95/91/89 v jadru (gui.c): param << 24 | ms */
extern volatile uint32_t kib_r1_aw0 __attribute__((weak)), kib_r1_aw __attribute__((weak)), kib_r1_awt __attribute__((weak)), kib_r1_lvt __attribute__((weak));   /* EEKO bezi (Gmt +0xB8C) / lv v jadru */
extern volatile uint32_t kib_r1_tt __attribute__((weak));   /* start init ulohy ML (jadro) */
extern volatile uint32_t kib_r1_src __attribute__((weak)), kib_r1_vd __attribute__((weak)), kib_r1_dpre __attribute__((weak)), kib_r1_prep_ok __attribute__((weak));   /* FX810: R1 v dispatcheru */
#define b ks_r1_log_k_b   /* [800] ve sdilenem scratch (KS1) */
static void r1_log_k(uint32_t now)   /* kit: radek R1 te2 kopie (r1_logq nastavuje produkt) */
{
    if (!r1_logq || !(*lvdbg_lvd->fio_ok)()) return;
    r1_logq = 0;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    const uint32_t an = MEM(0x41F2004Cu + 0x24u);
    char nm[24] = "-"; if (an >= 0x01E00000u && an < 0x01F3FFE8u) { for (int i = 0; i < 23; i++) { nm[i] = *(volatile char *)((an + (uint32_t)i) | 0x40000000u); if (!nm[i]) break; } nm[23] = 0; }
    /* b[800]: KS1 */ int n = snprintf(b, sizeof(b), "t=%d R1 te2 kopie: bad %d red %d (#%d, t %d) kopie %x pooly pred %d/7 rb %d/7 diff %d pruchodu %d | ztraceno %d pokusu %d | pool 18A70 %x | EEKO assert ř. %d %s\n",
                          (int)now, (int)r1_bad, (int)r1_red, (int)r1_n, (int)r1_t, (unsigned)r1_copy, (int)r1_pre, (int)r1_rb, (int)r1_diff, (int)r1_pass,
                          (int)r1_lost, (int)r1_try, (unsigned)MEM(r1_pool[5]), (int)MEM(0x41F2004Cu + 0x20u), nm);
    if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    if (&kib_r1_st && n > 0) {   /* R1 jadra: stav, cas presmerovani vs. 1. dotaz, lv v okamziku presmerovani, prevzeti lvfix */
        n--;   /* bez '\n' */
        n += snprintf(b + n, sizeof(b) - n, " | JADRO st %d t %d lv %d (1. dotaz t %d pooly %d/7, dotazu %d) kopie %x prevzato %d\n",
                      (int)kib_r1_st, (int)kib_r1_t, (int)kib_r1_lv, (int)kib_r1_t0, (int)kib_r1_pre, (int)kib_r1_n, (unsigned)kib_r1_copy,
                      (kib_r1_copy && r1_copy == kib_r1_copy) ? 1 : 0);
        if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
        if (&kib_r1_awt && n > 0 && n < (int)sizeof(b) - 100) {   /* EEKO bezi (Gmt +0xB8C, 0xEE = bez objektu) pri 1. dotazu / pri R1; 1. cas EEKO bezi / lv 1 */
            n--;
            n += snprintf(b + n, sizeof(b) - n, " | EEKO bezi 1. dotaz %x R1 %x, od t %d | lv 1 od t %d | init uloha ML od t %d\n", (unsigned)kib_r1_aw0, (unsigned)kib_r1_aw, (int)kib_r1_awt, (int)kib_r1_lvt, &kib_r1_tt ? (int)kib_r1_tt : -1);
            if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
        }
        if (&kib_r1_src && n > 0 && n < (int)sizeof(b) - 90) {   /* FX810: kdo presmeroval (1 dispatcher, 2 poll), priprava z ROM, overeni RAM == kopie */
            n--;
            n += snprintf(b + n, sizeof(b) - n, " | zdroj %d (1 dispatcher 2 poll) prep ROM %d pooly v disp %d/7 overeni rozdil %d\n", (int)kib_r1_src, (int)kib_r1_prep_ok, (int)kib_r1_dpre, (int)kib_r1_vd);
            if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
        }
        if (&kib_gpw_n && n > 0 && n < (int)sizeof(b) - 120) {   /* GUI 95/91/89 v jadru od startu: kod@ms (prvni 4) */
            n--;
            n += snprintf(b + n, sizeof(b) - n, " | GUI 95/91/89 n %d: %d@%d %d@%d %d@%d %d@%d\n", (int)kib_gpw_n,
                          (int)(kib_gpw[0] >> 24), (int)(kib_gpw[0] & 0xFFFFFFu), (int)(kib_gpw[1] >> 24), (int)(kib_gpw[1] & 0xFFFFFFu),
                          (int)(kib_gpw[2] >> 24), (int)(kib_gpw[2] & 0xFFFFFFu), (int)(kib_gpw[3] >> 24), (int)(kib_gpw[3] & 0xFFFFFFu));
            if (n > (int)sizeof(b) - 1) { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
        }
    }
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
#undef b
static void fx8_eeko_log_k(uint32_t now)   /* kit: radek FX8 EEKO orez (z ctl_apply po patchi) */
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
    if (f) { char b[200]; int n = snprintf(b, sizeof(b), "t=%d FX8 EEKO orez: slova %x/%x ⇒ %x/%x (patch %d, n %d) | te2 %x +00 %d +08 %d orez %d,%d,%d,%d | 6804 %x pomer %d lcd_out %d\n",
             (int)now, (unsigned)eeko_crop_was, (unsigned)eeko_src_was, (unsigned)MEM(EEKO_CROP_A), (unsigned)MEM(EEKO_SRC_A), (int)eeko_crop_on, (int)eeko_crop_n, (unsigned)te2r_row, (int)MEM(te2r_row), (int)MEM(te2r_row + 8u),
             (int)MEM(te2r_row + 0x20u), (int)MEM(te2r_row + 0x24u), (int)MEM(te2r_row + 0x28u), (int)MEM(te2r_row + 0x2Cu), (unsigned)shamem_read(0xC0F06804u), te2_geo, (int)lcd_out);
             FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
}
#define b ks_lck_log_k_b   /* [64] ve sdilenem scratch (KS1) */
static void lck_log_k(uint32_t now)   /* kit: radek LCK1 */
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
    if (f) { /* b[64]: KS1 */ int n = snprintf(b, sizeof(b), "LCK1 LOADING.LCK ret %d v %d ms\n", lck_ret, (int)now); FIO_WriteFile(f, b, n); FIO_CloseFile(f); }
}
#undef b
#define cb ks_cm_log_k_cb   /* [640] ve sdilenem scratch (KS1) */
static void cm_log_k(uint32_t now)   /* kit: radek CM53 (po kazdem 2. uzavreni faze, z wd_step) */
{
    if (!(cm_n & 1u) && cm_n <= CM_LOGMAX && (*lvdbg_lvd->fio_ok)()) { 
        FILE *fb = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT");
        if (fb) { /* cb[640]: KS1 */ int m = snprintf(cb, sizeof(cb), "t=%d FX252 CM53 mimo REC par %d (1x3, %d s/faze, prerusena >= 5 s se pocita) [po REC: s pyr >2700 max hit miss mism | novy plna zmena dlouhy vyprazd]:", (int)now, (int)(cm_n / 2u), (int)CM_PH_S);
            for (uint32_t j = cm_n - 2u; j < cm_n && m < (int)sizeof(cb) - 48; j++) { const cmph_t *q = &cm_r[j % CM_RN]; m += snprintf(cb + m, sizeof(cb) - m, " [%d: %d %d %d %d %d %d %d | %d %d %d %d %d]", (int)q->post, (int)q->s, (int)q->pyr, (int)q->n27, (int)q->wmax, (int)q->hit, (int)q->miss, (int)q->mism,
                                                                                                          (int)q->mnew, (int)q->mfull, (int)q->mchg, (int)q->mlong, (int)q->fl); }
            if (m > (int)sizeof(cb) - 2) m = (int)sizeof(cb) - 2;
            cb[m++] = '\n'; FIO_WriteFile(fb, cb, (size_t)m); FIO_CloseFile(fb); } }
}
#undef cb
static void ser_flush(void)   /* zapis souhrnu sezeni (lvplay PnnSUM.TXT) */
{
    if (sp_cl) cl->log_flush();
}
static uint32_t ser_src_crc(void)   /* 37 radku zdroje (kazdy 64.) — prepsal nekdo zdroj za testu? */
{
    if (!e39_buf) return 0;
    volatile uint32_t *b = (volatile uint32_t *)((uint32_t)e39_buf | 0x40000000u); uint32_t h = 0x5EED;
    for (uint32_t k = 0; k < 37u; k++) for (uint32_t w = 0; w < 910u; w++) h = ((h << 5) | (h >> 27)) ^ b[k * 64u * 910u + w];
    return h;
}
static void a1a_put(const char *b)   /* 1 radek do BOOTFIX (FIO_CreateFileOrAppend = fio_append: fio_ok + DBG_LOG); ne za REC, ne po vypinaci, max 30 na zapnuti */
{
    if (a1a_nlog >= 100u || RECORDING || fx_pwr_ev) return;   /* FX185: 45 → 60 (+ radky O4/PH0); FX258: 60 → 100 (FX257 6 sezeni = 60 ⇒ konec 6. chybel) */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    a1a_nlog++; FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
#define b ks_a1a_snelze_k_b   /* [200] ve sdilenem scratch (KS1) */
static void a1a_snelze_k(uint32_t now, int r, int hp)   /* kit: radek A1 START NELZE (max 3 na zapnuti) + text a1e_begin */
{
    if (a1a_nflog < 3u) { /* b[200]: KS1 */ a1a_nflog++;
        snprintf(b, sizeof(b), "t=%d FX170 A1 START NELZE #%d (a1e_begin %d, H %d) | selhani v LV sezeni %d%s\n", (int)now, (int)a1a_nflog, r, hp, (int)a1a_nfail, a1a_st == A1A_FAULT ? " => FAULT do dalsiho startu LV" : "");
        a1a_put(b); a1a_put(a1a_tb); }
}
#undef b
static void sp_log_k(int k, uint32_t a0, uint32_t a1, uint32_t a2)   /* kit: souhrn sezeni prehravace (PnnSUM pres cl->log); k = druh mista v lvfix */
{
    (void)a2;
    switch (k) {
    case 0: {
        const ser_var_t *v = (const ser_var_t *)a0; SP("V%X %s: NEPROVEDENO (LV neni pripraveno 15 s)\n", (unsigned)ser_vi, v->name); ser_flush();
        } break;
    case 1: {
        sp_crc0 = ser_src_crc();
        } break;
    case 2: {
        SP("NATIV: test nenabehl za 4 s | e2_arm %d e2_state %d e6_first %d kick %d | 2D324+18 %x\n", (int)e2_arm, (int)e2_state, (int)e6_first, (int)e2_kick, (unsigned)MEM(0x0002D324u + 0x18u));
        } break;
    case 3: {
        uint32_t t_end = (uint32_t)get_ms_clock(), dt = t_end - svx.t_arm; if (!dt) dt = 1; sp_dt = dt;
        } break;
    case 4: {
        uint32_t n = d4_n < D4_N ? d4_n : D4_N, fl_lo1 = 0, fl_hi1 = 0, rd_ok = 0;
        for (uint32_t i = 0; i < n; i++) { if ((d4_fl[i] & 0xFFFFu) == 1u) fl_lo1++; if ((d4_fl[i] >> 16) == 1u) fl_hi1++; if (d4_rd[i] != 0xFFFFFFFFu) rd_ok++; }
        uint32_t crc1 = ser_src_crc(), hdm = hd_max, set = e43_set, sub42 = e42_sub, ab = e38_ab, c4 = ser_ch4_seen, alt = ser_alt_sub, ok11 = e11_ok, to11 = e11_to, sub12 = e12_sub;
        uint32_t c1 = (uint32_t)shamem_read(0xC0F05024u), p_ok = (MEM(0x0002D324u + 0x24u) == ser_bp1 && MEM(0x0002D324u + 0x28u) == ser_bp2);
        const uint32_t q[16] = { n, fl_lo1, fl_hi1, rd_ok, crc1, hdm, set, sub42, ab, c4, alt, ok11, to11, sub12, c1, p_ok };
        for (int i = 0; i < 16; i++) sp_sv[i] = q[i];
        } break;
    case 5: {
        const ser_var_t *v = svx.v; int have_src = svx.have_src; uint32_t crc0 = sp_crc0, cf0 = svx.cf0, cs0 = svx.cs0, ok = svx.ok, dt = sp_dt;
        const uint32_t n = sp_sv[0], fl_lo1 = sp_sv[1], fl_hi1 = sp_sv[2], rd_ok = sp_sv[3], crc1 = sp_sv[4], hdm = sp_sv[5], set = sp_sv[6], sub42 = sp_sv[7], ab = sp_sv[8], c4 = sp_sv[9];
        const uint32_t alt = sp_sv[10], ok11 = sp_sv[11], to11 = sp_sv[12], sub12 = sp_sv[13], c1 = sp_sv[14], p_ok = sp_sv[15];
        SP("V%X %s: %s | sn %d/%d za %d ms (fps10 dev %d, STOPu %d) | flagy lo1 %d hi1 %d /%d | RD dojel %d (%d..%d us) | sada %d | dev subst %d | T4 subst %d | e12 subst %d\n",
           (unsigned)ser_vi, v->name, ok ? "DOBEHL" : "NOUZOVY UKLID (timeout)", (int)e3_done, (int)v->frames, (int)dt, (int)((ser_cf - cf0) * 10000u / dt), (int)(ser_cs - cs0),
           (int)fl_lo1, (int)fl_hi1, (int)n, (int)rd_ok, (int)e3_rdmin, (int)e3_rdmax, (int)set, (int)sub42, (int)alt, (int)sub12);
        SP("   zdroj %s crc %x→%x %s | abort ch4 %d (bezel bez abortu %d) | start po ch13 ok %d to %d | hd_max %d us | conn1 po %x | p1/p2 po finish %s | cap %d\n",
           have_src ? "OK" : "0!", (unsigned)crc0, (unsigned)crc1, crc0 == crc1 ? "beze zmeny" : "ZMENEN", (int)ab, (int)c4, (int)ok11, (int)to11, (int)hdm, (unsigned)c1, p_ok ? "OK" : "JINE", (int)cap_have);
        ser_flush();
        } break;
    case 6: {
        const int nb = (int)a0, b1 = (int)a1;
        SP("   po reinitu (%s): fps10 %d %s rows %d | p1/p2 %s | otisk rozdilu %d | conn1 mimo test 0E %d", nb ? "VYNECHAN FX298 - nasleduje PB6 / PX6" : b1 ? "ok" : "SELHAL", (int)ck_fps10, ck_frozen ? "STOJI" : "zive",
           (int)ck_rows, ck_p ? "OK" : "JINE", (int)ck_ot, (int)ser_conn1_bad);
        } break;
    case 7: {
        const int b2 = (int)a0, h = (int)a1;
        SP(" | 2. reinit (%s): fps10 %d %s p %s otisk %d", b2 ? "ok" : "SELHAL", (int)ck_fps10, ck_frozen ? "STOJI" : "zive", ck_p ? "OK" : "JINE", (int)ck_ot);
        if (!h) { SP(" ⇒ ZAMORENO, SERIE PRERUSENA"); }
        } break;
    case 8: {
        const int h = (int)a0;
        SP(" ⇒ %s\n", h ? "LV CISTE" : "LV ZAMORENE");
        if (ck_ot) {   /* otisk: co se lisi od T0 (mimo tekave) */
            int c = 0; SP("   otisk:");
            for (int i = 0; i < ot_n && c < 24; i++) if (!ot_vol[i] && ot_cur[i] != ot_base[i]) { SP(" %x:%x>%x", (unsigned)(ot_r[i] & 0xFFFFFu), (unsigned)ot_base[i], (unsigned)ot_cur[i]); c++; }
            SP("\n");
        }
        ser_flush();
        } break;
    case 9: {
        const uint32_t step = a0; const int32_t row0 = (int32_t)a1;
        if (step != hr_step || row0 != hr_row0) SP("DC2 hw_rd: krok %d -> %d, row0 %d -> %d (snimku decimovano %d, mimo RAM %d)\n", (int)hr_step, (int)step, (int)hr_row0, (int)row0, (int)hr_n, (int)hr_skip);
        } break;
    case 10: {
        const uint32_t H = PN_H();
        SP("NATIV 1080p (PL87): 6804 %x | stin IN-A 38080 %x 38088 %x 38090 %x 38094 %x ⇒ H %d | pad 38080 %x 38088 %x 38094 hi %x | RD %d r. | 2D324+18 %x p1 %x p2 %x\n",
           (unsigned)shamem_read(0xC0F06804u), (unsigned)pn_80, (unsigned)pn_88, (unsigned)pn_90, (unsigned)pn_94, (int)H, (unsigned)tb_80(), (unsigned)tb_88(), (unsigned)tb_94hi(), (int)(H + 62u),
           (unsigned)MEM(0x0002D324u + 0x18u), (unsigned)MEM(0x0002D324u + 0x24u), (unsigned)MEM(0x0002D324u + 0x28u));
        } break;
    case 11: {
        SP("NATIV sady pyramidy (diagnostika): nauceno %d | L0 A %x B %x | rozpeti %x | zivost LV: VD %d alloc %d za %d ms\n", (int)pn_nL, (unsigned)pn_L0[0],
           (unsigned)(pn_nL > 1u ? pn_L0[1] : 0u), (unsigned)pn_span, (int)a0, (int)a1, (int)a2);   /* lvfix api_nat_enter: dvd, dal, dt (brana PL720 v HP1 B) */
        } break;
    case 12: {
        SP("NATIV SADY: STOP stejna sada %d x, zmena %d x ⇒ Shrek %s | substituce poli %d\nNATIV DENIK (t_us typ hodnota sada/nsub/same):", (int)pn_eq, (int)pn_chg,
           pn_chg > pn_eq ? "STRIDA (develop cte minulou, bez substituce)" : "STOJI (substituce)", (int)e42_sub);
        for (uint32_t i = 0; i < pn_dn; i++) SP("%s%d %s %x %d/%d/%d", (i % 4u) ? " | " : "\n", (int)(pn_dt[i] & 0x7FFFFFFFu), (pn_dt[i] >> 31) ? "DEV" : "STOP", (unsigned)pn_dv[i],
                                                (int)(pn_dx[i] & 0xFFu), (int)((pn_dx[i] >> 8) & 0xFFu), (int)(pn_dx[i] >> 16));
        SP("\n");
        } break;
    case 13: {
        if (hr_n || hr_skip) SP("DC2 sezeni: snimku decimovano %d, mimo RAM (bez decimace) %d\n", (int)hr_n, (int)hr_skip);
        } break;
    case 14: {
        const uint32_t t = a0;
        SP("PLAY1 a1 ZASTAVENO pred resetem LV: stav %d za %d ms\n", (int)a1a_st, (int)((uint32_t)get_ms_clock() - t));
        } break;
    case 15: {
        if (pa_x5) SP("PLAY1 a1 ODPOJENO po %d ms: snimku a1 ze slotu %d (a1 celkem %d) | a1 mimo ON %d x | dekod x5: STOP x5 podvrzen %d, list bez PACK32 %d / s C0F08090 %d | RD O4 nedojel %d, RD mimo RAM %d, a1 kill %d | FX273 WR dekodu 0x06 %d / 0x21 %d (paka %d) | FX274 kopie R pres ML memcpy %d (paka %d) | PH5 X5HZ %d->%d: kopii pml %d ok %d chyb %d (kod %d) jina brana %d bad %d | t max %d us, > 25 ms %d\n",
                      (int)((uint32_t)get_ms_clock() - pa_t0), (int)pa_n, (int)(e3_done - pa_s[0]), (int)pa_off_n, (int)dec_x5n[0], (int)dec_x5n[1], (int)dec_x5n[2],
                      (int)(o4_unf - pa_s[1]), (int)(x5a1_rd_bad - pa_s[2]), (int)(a1e_nkill - pa_s[3]), (int)pa_wr6n[0], (int)pa_wr6n[1], 0, (int)pa_cpmln, (int)pa_cpml,
                      (int)x5z_p, (int)x5z_q, (int)pz_pml, (int)(x5z_n - pz_s[0]), (int)(x5z_fail - pz_s[1]), (int)pz_err, (int)(x5z_gmis - pz_s[2]), (int)(x5z_bad - pz_s[3]), (int)pz_tmax, (int)pz_slow);
        } break;
    case 16: {
        SP("PLAY1 a1 REZERVACE: sada %d, RAW automatu uvolnen %d (ch4 %d)\n", (int)pa_set, (int)pa_rawrel, (int)(MEM(0xC0F04400u) & 1u));
        } break;
    case 17: {
        const uint32_t *g = (const uint32_t *)a0;
        SP("PLAY1 a1 PRIPOJENO: sada %d krok %d r0 %d radku RD %d O4 %d (nb %d db %d) | RAW %dx%d roztec %d | slot: nad radkem 0 %d r., od radku 0 %d r. | B0 %d | a1 snimku %d | FX297 PLAY bez stopu a1 %d (paka %d), a1 startu %d | PH5 X5HZ kopie %d->%d (q 0 = bez zoomu) brana %x C0F04010 %x\n",
           (int)x5a1_wt, (int)x5a1_step, (int)x5a1_r0, (int)x5a1_rows, (int)x5_o4(x5a1_wt), (int)o4q->nb, (int)o4q->db, (int)g[2], (int)g[1], (int)g[0], (int)g[3], (int)g[4], (int)a1t_b0, (int)e3_done, (int)a1k_pn, (int)a1k_play, (int)a1a_non,
           (int)x5z_p, (int)x5z_q, (unsigned)x5z_gate, (unsigned)shamem_read(0xC0F04010u));
        } break;
    default: break;
    }
}
static void ab1_acc(uint32_t now)
{
    if ((int32_t)(now - ab1_kt) < 100) return;
    ab1_kt = now | 1u;
    const uint32_t c = evf_ctx_find(); ab1_kctx = c;
    if (ab1_pok(c) && ab1_pok(c + 0x40u)) {
        const uint32_t h = MEM(c + 0x2Cu); uint32_t pc = 0, v = h; while (v) { pc += v & 1u; v >>= 1; }
        ab1_kn++; ab1_ksum += pc; if (pc > ab1_kmax) ab1_kmax = pc; ab1_klast = h; ab1_kor |= h;
        ab1_k38 = MEM(c + 0x38u); ab1_k3c = MEM(c + 0x3Cu); ab1_k30 = MEM(c + 0x30u);
    }
    if ((int32_t)(now - ab1_kt3) >= 1000) {   /* K3 / K4 delty za ~1 s */
        const uint32_t dt = now - ab1_kt3; const uint32_t S = MEM(0x25E50u);
        if (ab1_kt3 && ab1_pok(S) && ab1_pok(S + 0xCCu)) { const uint32_t v = MEM(S + 0xCCu); ab1_k3 = (v - ab1_k3p) * 1000u / (dt ? dt : 1u); ab1_k3p = v; }
        else if (ab1_pok(S) && ab1_pok(S + 0xCCu)) ab1_k3p = MEM(S + 0xCCu);
        { const uint32_t v = MEM(0x25EF4u); if (ab1_kt3) ab1_k4vd = (v - ab1_k4p) * 1000u / (dt ? dt : 1u); ab1_k4p = v; }
        { const uint32_t p1 = MEM(0x25EC0u + 0x40u); ab1_kdof = (ab1_pok(p1) && ab1_pok(p1 + 8u)) ? MEM(p1 + 8u) : 0xFFFFFFFFu; }
        ab1_kt3 = now | 1u;
    }
}
static int ab1_okf(void)   /* klidne zive 1x3 LV, nic nerozdelane, karta pripravena */
{
    return lvfix_on && lv && !LV_PAUSED && lv_dispsize == 1 && !RECORDING && !gui_menu_shown() && !(*lvdbg_lvd->ps).on && !bs_active && !pr_state && !lb_ph && !FATAL_UP
           && !fx_pwr_ev && !ml_shutdown_requested && (*lvdbg_lvd->fio_ok)();
}
static void ab1_step(uint32_t now)
{
    if (!lvfix_dbgkit) return;
    const int ok = ab1_okf();
    if (!ok) { ab1_since = 0; return; }
    ab1_acc(now);   /* AB1b: K1–K4 prubezne, jen cteni RAM */
    if (!ab1_since) { ab1_since = now | 1u; return; }
    if ((int32_t)(now - ab1_since) < 6000 || (ab1_last && (int32_t)(now - ab1_last) < 15000) || ab1_n >= 40u) return;
    ab1_last = now | 1u;
    int pyr = -1, lmx = -1, sw = -1, fl = -1, fz = -1;
    { const uint32_t hn = ht_n; if (hn >= 2u) { const ht_t *e = &ht[(hn - 2u) % HT_N]; pyr = e->s13; lmx = e->lmax; sw = e->sw; fl = e->full; fz = e->fz; } }
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    char b[700]; int n = 0;
    if (!ab1_fp) {
        ab1_fp = 1;
        n += snprintf(b + n, sizeof(b) - n, "AB1 FP | lvfix kod %x data %x (offset 8k %x %x) | lvplay %x mlv_lite %x crop_rec %x | malloc %d alloc %d\n", (unsigned)(uint32_t)&ab1_acc, (unsigned)(uint32_t)&ab1_kn,
                      (unsigned)((uint32_t)&ab1_acc & 0x1FFFu), (unsigned)((uint32_t)&ab1_kn & 0x1FFFu), &lvplay_get_tapi ? (unsigned)(uint32_t)&lvplay_get_tapi : 0u,
                      &mlvl_ttl[0] ? (unsigned)(uint32_t)&mlvl_ttl[0] : 0u, &crop_preset_index ? (unsigned)(uint32_t)&crop_preset_index : 0u, GetFreeMemForMalloc(), GetFreeMemForAllocateMemory());
        FIO_WriteFile(f, b, n); n = 0;
    }
    n += snprintf(b + n, sizeof(b) - n, "t=%d AB1 n %d 6804 %x | temp raw %d C %d | s-1: pyr %d lmax %d sw %d full %d fz %d | K1 n %d avg10 %d max %d last %x or %x | K2 38 %x 3c %x 30 %x | K3 %d/s | K4 dof %x vd %d/s ctx %x\n",
                  (int)now, (int)ab1_n, (unsigned)shamem_read(0xC0F06804u), (int)efic_temp, (int)efic_temp * 60 / 100 - 65, pyr, lmx, sw, fl, fz,
                  (int)ab1_kn, ab1_kn ? (int)(ab1_ksum * 10u / ab1_kn) : -1, (int)ab1_kmax, (unsigned)ab1_klast, (unsigned)ab1_kor, (unsigned)ab1_k38, (unsigned)ab1_k3c, (unsigned)ab1_k30, (int)ab1_k3, (unsigned)ab1_kdof, (int)ab1_k4vd, (unsigned)ab1_kctx);
    ab1_kn = 0; ab1_ksum = 0; ab1_kmax = 0; ab1_kor = 0;
    if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
    ab1_n++;
}
/* KIB HF2 (05.11. FX492: „anchor point do leveho horniho rohu … pokud bychom ho neumeli fixnout, tak dame pryc pri externim monitoru“):
 * H2 na HDMI ma obdelnik zaznamu jen s USAZENOU sadou HV3/HV4 (te2 x/y = cil, tj. po cmd2 a h2y); behem prechodu orezu (stare platno, nove pole)
 * a bez sady (FX489) jadro default cropmarks na HDMI NEKRESLI (Dim / Record frame / 0x80). Nativ a LCD beze zmeny (LCD: jadro hlida hdmi_code). */
static void hf2_ring_k(uint32_t now)   /* kit: kruh zmen obdelniku cropmarks jadra + os ML (HF2, log GD1) — z ho1_tick po skryti cropmarks */
{
    int c[4] = { -1, -1, -1, -1 };
    if (!get_movie_cropmarks_rect(&c[0], &c[1], &c[2], &c[3])) c[0] = c[1] = c[2] = c[3] = -1;
    const int v[7] = { c[0], c[1], c[2], c[3], os.x0, os.x_ex, (int)hf2_src | (kib_hdmi_full_on() ? 16 : 0) };
    if (hf2_rn) { const uint32_t k = (hf2_rn - 1u) % HF2_RN; int same = 1; for (int i = 0; i < 7; i++) if (hf2_r[k][i] != (int16_t)v[i]) same = 0; if (same) return; }
    const uint32_t q = hf2_rn % HF2_RN;
    for (int i = 0; i < 7; i++) hf2_r[q][i] = (int16_t)v[i];
    hf2_rt[q] = now; hf2_rn++;
}
/* ═══ UK8: vstup kitu (rucne psany; vse vyse je presunuto z lvfix kitgen.py) ═══════════════════════════════════════════════════
 * lvdbg.c vola pri attach (slot 0): kontrola, ze tabulka stavu lvfix je z tehoz zdroje (hash + pocet), pak tapy presunute diagnostiky. */
void zb2_ev(int ev, uint32_t now); void zb2_tick(uint32_t now);   /* ZB2 (lvdbg_zb2.c): sonda zoom bounce */
void zb2_bind(int (*fok)(void), const volatile uint32_t *pwr, const volatile uint32_t *lbph, int (*mem_ok)(uint32_t));
void e80_tick(uint32_t now); void e80_bind(int (*fok)(void), const volatile uint32_t *pwr);   /* ERR1 / E80 ABAB (lvdbg_e80.c): ERR80 foto <-> video */
void hf7_tick(uint32_t now); void hf7_bind(int (*fok)(void), const volatile uint32_t *pwr);   /* HF7P0 (lvdbg_hf7.c): pasivni recon HFR L2 (slot, SSLT, platno 04A08) */
static void kit_ev(int ev, uint32_t now)   /* hooks.ev: C2 udalosti LVR/R0/O4 (lvr_ev), C3 >= LVFIX_EV_BOOTEND (dbgk_ev) */
{
    if ((ev & 0xFF) == LVFIX_EV_ZB) zb2_ev(ev, now);   /* ZB2: faze bounce (uloha volajiciho — jen cteni RAM) */
    else if ((ev & 0xFF) == LVFIX_EV_M0) m0_rec(now);   /* C3b */
    else if ((ev & 0xFF) >= LVFIX_EV_BOOTEND) dbgk_ev(ev, now); else lvr_ev(ev, now);
}
static void kit_log(int kind, uint32_t a0, uint32_t a1, uint32_t a2)   /* FL1: hooks.log (v3) — kontext volajiciho lvfix */
{
    switch (kind & 0xFF) {   /* bity 8..15 = poddruh / zdroj (FL3: drive switch (kind) ⇒ poddruh != 0 se zahodil) */
    case LVFIX_LOG_TTLM: if (!a0) ttlm_pre(); else ttlm_post(a1, (int)a2); break;   /* FX446 (mlv_lite compress_task) */
    case LVFIX_LOG_CZ8:  cz8_stop(); break;   /* STOP list x5 (sw_stop_wait) */
    case LVFIX_LOG_SSD:  hfrr_ssd_hook((uint32_t *)a0); break;   /* ssd_hook (init LV): HFRR pasivni zachyt slotu SSDEV */
    case LVFIX_LOG_OG2: { const int k = (kind >> 8) & 0xFF; if (k == 0) og2_log_stop_k(a0, a1); else if (k == 1) og2_log_nelze_k(a0, (int)a1, (int)a2); else if (k == 2) og2_log_snelze_k(a0, a1, (int)a2); else og2_log_on_k(a0); } break;
    case LVFIX_LOG_KRYT: { const int k = (kind >> 8) & 0xFF; if (k == 0) ky_log_k((const char *)a0, a1); else if (k == 1) ky_flush_k(); else ky_cfg_log_k(a0); } break;
    case LVFIX_LOG_MISC: { const int k = (kind >> 8) & 0xFF; if (k == 0) r1_log_k(a0); else if (k == 1) lck_log_k(a0); else if (k == 2) fx8_eeko_log_k(a0);
                           else if (k == 3) cm_log_k(a0); else if (k == 4) a1a_snelze_k(a0, (int)a1, (int)a2); } break;
    case LVFIX_LOG_SP: sp_log_k((kind >> 8) & 0xFF, a0, a1, a2); break;   /* souhrn sezeni prehravace (PnnSUM) */
    case LVFIX_LOG_LVG: lvg_log_k(a0, (kind >> 8) & 0xFF, a1, (const char *)a2); break;
    case LVFIX_LOG_C169: c169_log_k(a0, (const char *)a1); break;
    case LVFIX_LOG_C169H: c169h_log_k(a0, (const char *)a1); break;
    case LVFIX_LOG_LADOFF: lad_off_log_k(a0, (const char *)a1, a2); break;
    case LVFIX_LOG_FX8LAD: fx8_lad_log_k(a0, (const char *)a1, a2); break;
    case LVFIX_LOG_O4L: o4l_log_k(a0, a1); break;
    case LVFIX_LOG_A1ALON: a1a_log_on_k(a0); break;
    case LVFIX_LOG_BSREGS: bs_regs_log_k((const char *)a0); break;
    case LVFIX_LOG_BSREF: bs_ref_save_k(); break;
    }
}
void tk2_tick(uint32_t now, int (*fok)(void), const volatile uint32_t *pwr);   /* TK2 (lvdbg_tk2.c): ulohy a CPU za LV i za REC */
/* FL2 (D4): test hlidace (menu Tests „1x3 watchdog test“, driv automat v rl_task lvfix): 8 s po zapnuti prepinace, mimo menu, v LV x1 mimo REC
 * ⇒ lvfix inject D1 na 3 s (odmitne, dokud hlidac neni naucen ⇒ ceka dal); po provedeni se prepinac sam vypne. Neuklada se. */
static int wdt_menu = 0; static uint32_t wdt_t = 0;
static int (*kit_inject)(int kind, uint32_t ms) = 0;
static void wdt_tick(uint32_t now)
{
    if (wdt_menu && !wdt_t) wdt_t = now | 1u;
    if (!wdt_menu) wdt_t = 0;
    if (wdt_menu && wdt_t && (int32_t)(now - wdt_t) >= 8000 && lv && !LV_PAUSED && !RECORDING && lv_dispsize == 1 && !gui_menu_shown()
        && kit_inject && kit_inject(LVFIX_INJ_D1, 3000u) == 0) { wdt_menu = 0; wdt_t = 0; }
}
static void kit_tick(uint32_t now) { tk2_tick(now, lvdbg_lvd->fio_ok, &fx_pwr_ev); rcr_tick(now); zb2_tick(now); hf7_tick(now); wdt_tick(now); e80_tick(now); }   /* RC70: kruh ch6; ZB2: sonda zoom bounce */   /* &fx_pwr_ev = ukazatel lvfix (makro lvfix_dst_kit.h) */   /* rl_task 10×/s (po vypinaci se nevola) */
int lvdbg_lvfix_attach(const struct lvfix_diag *d, struct lvfix_diag_hooks *h)
{
    if (!d || !d->dst || d->dst_hash != LVFIX_DST_HASH || d->dst_n != LVFIX_DST_N) return -1;
    lvdbg_lvd = d->dst; kit_inject = d->inject;
    zb2_bind(d->fio_ok, &fx_pwr_ev, &lb_ph, mem1_low);   /* ZB2: brana zapisu, vypinac, faze lv_bounce lvfix, kontrola haldy (pres tabulku stavu) */
    hf7_bind(d->fio_ok, &fx_pwr_ev);   /* HF7P0: brana zapisu, vypinac */
    e80_bind(d->fio_ok, &fx_pwr_ev);   /* E80: brana zapisu, vypinac */
    h->ev = kit_ev; h->stop = lvr_stop; h->win = lvr_win; h->start = lvr_start; h->log = kit_log;
    h->tick = kit_tick;   /* TK2 */
    return 0;
}
void lvdbg_lvfix_init(void) { if (lvdbg_lvd) lvr_init(); }   /* z hooks.init (cam_dump_init lvfix) */
/* ═══ FL2 (D2): menu Debug → „1x3 debug“ (driv tabulka dbg_items v lvfix, lvfix_dbg.h). Polozky jen zde; lvfix vystavuje jen promenne (tabulka stavu).
 * Poradi polozek persist 1 = poradi bitu masek lvdbg.m1 / lvdbg.m2 (lvdbg.c) — NEMENIT (ulozene hodnoty uzivatele). Ukazatele do lvfix jsou znamy az po attach
 * ⇒ tabulka (static) se doplni v lvdbg_lvfix_menu(); seznam KIT_ITEMS je jediny zdroj (radek = hodnota + polozka). */
#include "lvdbg_menu.h"
static const char *const dch_osd[] = { "OFF", "Basic", "Detail" };
static const char *const dch_wdt[] = { "OFF", "D1 inject 3 s" };
static const char *const dch_lvg[] = { "Auto", "OFF", "Log only", "ON" };   /* LVG1: lvg_mode */
static const char *const dch_fix[] = { "OFF (asintes_orig)", "ON (FIRE)" };
static const char *const dch_fit[] = { "Wide + lines", "Fit record" };
static const char * const c169h_choices[] = { "OFF", "ON" };   /* C169-H paka c169h_cfg (T3 test odstranen) */
#define KIT_ITEMS(X) \
    X(&dbg_v[DBG_LOG], "Log to card", "All lvfix logs on the card (BOOTFIX.TXT, LVR, FIOGRD...). OFF = nothing written by lvfix.", "Master switch: the checks below write only when this is ON.", \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_LCDDUMP], "LCD dumps (FX24)", "2x dump of the 4 LCD buffers 12 s after the crop starts (6 files, ~4 MB).", "Heavy card write - turn OFF when not needed.", \
      1, 0, 0, DBG_GRP_CHECK, 1, 0, 0) /* FX64: def 0 — 4 MB vypis pri bootu sam zpusobuje vypadky snimku pyramidy */ \
    X(&dbg_v[DBG_SHREK], "Shrek hang guard", "Ring of 48 frames (FX42) + line per hang of pyramid ch 0x13/0x14 (FX44 SSLT VISI).", "Each hang line also shows bars_fill / card ops / frame latency before it.", \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_LAT], "Frame latency guard", "Frame-to-frame time (STOP) vs average; > 0.4 ms off = spike (when, how much, which task ran).", "Shown in the hang line and on screen.", \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_TASKS], "Task switch recorder", "Records every DryOS task switch; on a late frame (> 0.4 ms) logs which tasks ran in the last ~6 ms (TASKS LAT).", "Needs Frame latency guard. Hook stays until power off.", \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_FIRE], "FIRE entry log (FX48)", "20 s axis after each switch into a 1x3 mode (sw/full/lcd fps, health check).", 0, \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_SMOOTH], "Smoothness axis (FX36)", "Once 32 s after start: 30 s per-second axis (fps, Shrek channels).", 0, \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_FREEZE], "Freeze snapshot (CL3)", "On LV freeze: state + registers + 30 s axis into BOOTFIX.", 0, \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_M0], "Mode recorder (M0)", "Once per new LV mode: register set into M0_<6804>.TXT.", 0, \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_RECLOG], "REC log after clip", "15 s record during REC, written after the clip as LVRnn.TXT.", 0, \
      1, 1, 0, DBG_GRP_CHECK, 1, 0, 0) \
    X(&dbg_v[DBG_OSD], "On-screen stats", "Live text in 1x3 LV: fps sw/full/lcd, freeze, Shrek hangs, frame latency.", "Detail = + 6804, rows, armed, health check.", \
      2, 0, dch_osd, DBG_GRP_SCREEN, 1, 0, 0) \
    X(&wdt_menu, "1x3 watchdog test", "TEST, 8 s after switching on (outside menus): D1 inject = Preview guard sees 'develop < 1/2 full frames' for 3 s (waits until learned).", "The switch then turns itself off.", \
      1, 0, dch_wdt, DBG_GRP_TEST, 0, 0, 0) \
    X(0, "1x3 write values", "SET = writes LVFnn.TXT now (needs Log to card).", "Counters add up from camera power on.", \
      0, 0, 0, DBG_GRP_TEST, 0, zapis_act, zapis_info) \
    X(0, "DMA guard", "When LV ends, abort DMA channels still writing into LV memory (heap test T3).", 0, \
      0, 0, 0, DBG_GRP_TEST, 0, 0, hw_info) /* UK5: jen info (DMA straz vzdy) */ \
    X(&lvfix_cfg, "1x3 LV fix", "1x3 preview fix (whole scene, desqueezed). OFF = original asintes preview.", "After a change restart LiveView (playback and back) to apply it fully.", \
      1, 0, dch_fix, DBG_GRP_SET, 0, 0, lvfix_info) /* MNU1: prepinace lvfix drive v menu Movie (vychozi rozhodnute), hodnoty dal v LVFIX.CFG */ \
    X(&eekocrop_cfg, "1x3 EEKO crop patch", "ON: clean 16:9/2.46 preview (Canon LCD path patched). OFF: Canon LCD path untouched (bars). Applies after a power cycle.", "Leave ON (OFF only for troubleshooting).", \
      1, 0, 0, DBG_GRP_SET, 0, 0, 0) \
    X(&c169_cfg, "3x3 16:9 real crop", "C169: Crop mood 3x3 16:9 (23.976/25) preview shows only the recorded rows, black above/below (same Canon LCD patch as 1x3).", "OFF = native preview + Canon 16:9 bars (Display > Canon screen). Applies at the next LV restart. Not saved.", \
      1, 0, 0, DBG_GRP_SET, 0, 0, c169_info) \
    X(&c169h_cfg, "3x3 16:9 on HDMI", "C169-H: 3x3 16:9 (23.976/25) on an HDMI 1080 monitor fills the whole screen (MLV player gallery + 16:9 clips; HDMI preview Same as LCD / Fill width).", "Default ON (T0). OFF = native 3:2 picture on HDMI. T3 = topology test variant. Applies at the next LV restart. Not saved.", \
      1, 0, c169h_choices, DBG_GRP_SET, 0, 0, c169h_info) \
    X(&lvg_mode, "Preview guard", "Watches the steady 1x3 preview (develop < 1/2 full frames, frozen image, register drift) and restarts LiveView to fix it (max 3x per LV session).", "Auto = ON without the debug kit, Log only with it (detect + log, no restart). Not saved.", \
      3, 0, dch_lvg, DBG_GRP_SET, 0, 0, lvg_info) \
    X(&bs_on, "1x3 boot screen", "Black loading screen after power on until the 1x3 preview is ready (auto LV restart if it starts broken).", "Problems are logged to ML/LOGS/BOOTFIX.TXT.", \
      1, 0, 0, DBG_GRP_SET, 0, 0, 0) \
    X(&fit169, "1x3 16:9 preview", "Fit record: the 4.1K 16:9 preview shows exactly the recorded width (1360) over the full screen width.", "Wide + lines: ~20 px more per side + record lines. Applies after an LV restart (mode switch / power cycle).", \
      1, 0, dch_fit, DBG_GRP_SET, 0, 0, 0) \
    X(&rl_on, "1x3 16:9 record lines", "In the 1x3 16:9 preview (Wide + lines): two vertical lines where the recorded frame ends.", 0, \
      1, 0, 0, DBG_GRP_SET, 0, 0, 0) \
    X(&lvdbg_conlog, "Console log to card", "Saves the ML console text to ML/LOGS/CONSOLE.TXT when it pops up, and once 20 s after power on (max 4x).", "Never writes after the power switch or during REC (waits until REC ends). OFF = nothing written.", \
      1, 0, 0, DBG_GRP_SET, 0, 0, 0)
#define KIT_ROW(v, nm, h, h2, ...) { nm, h, h2, 0, __VA_ARGS__ },
#define KIT_BIND(v, ...) kit_items[i++].val = (int *)(v);
static struct lvdbg_item kit_items[] = { KIT_ITEMS(KIT_ROW) };
static const struct lvdbg_menu kit_menu = { (int)COUNT(kit_items), kit_items };
const struct lvdbg_menu *lvdbg_lvfix_menu(void)
{
    if (!lvdbg_lvd) return 0;
    int i = 0;
    KIT_ITEMS(KIT_BIND)
    return &kit_menu;
}
