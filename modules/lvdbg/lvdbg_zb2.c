/* lvdbg_zb2.c — SONDA ZB2 zoom bounce x1 → x5 → x1 (24.11.2026; jen debug kit lvdbg — user 24.11.: „v prod nesmi byt diagnostika“).
 * memory research_2026_11_24_x5_hybrid/NAVRH_SONDA_OPRAVA.md §2 (adresy §1, predikce §5). Produkt (lvfix lvg_bounce, crop_rec cm_lv_apply_menu) jen
 * hlasi faze pres hooks.ev (LVFIX_EV_ZB: 0 pred x5, 1 po waitu x5, 2 pred x1 = po brane ZB3, 3 po waitu x1) a uklada ack/ms (lvfix_zb[], crop_zb[]).
 * Kit pri fazi udela snimek stavu Canonu (lvfix_zb.h zb_read: Gmt / WAKU / EVF / AEWB) + lv_dispsize + 6804 + seq DM kruhu do kruhu 4 zaznamu;
 * faze 4 (+600 ms), 5 (+3000 ms), tx1 (1. tick s readoutem x1 zpet) a detektor trvaleho hybridu bere z ticku rl_task (10 Hz). Vypis ML/LOGS/ZB2.TXT
 * (karta ML; test ZBS jen s ML na CF) jen z ticku pres fio_ok, davkove (buffer 4 kB: po 10 s / nad 3 kB / pred ZB2H / pri klidu 15 s / konci LV):
 *   ZB2 START       1× za zapnuti: BUILD_ID + paky lvfix (zb_gate, lvg_stress) = 1. radek sezeni
 *   ZB2 KONFIG1..3  pri 1. LV s objektem Gmt (a pri zmene masky samokontroly, max 4×): adresy, matice, handlery COM_ACT, DM kruh (predikce NAVRH §5.1)
 *   ZB2S            kazdy bounce 1 radek: souhrn fazi + verdikt OK / PRE / HYB / TOUT / ADR / CUT (kategorie = posledni vzorek + pocet, ne „prvnich N“)
 *   ZB2 ANOM / REF  plne radky fazi 0–5: anomalie (HYB, TOUT, ADR, PRE pri splnenem predikatu brany) hned; POSLEDNI zdravy bounce kategorie
 *                   (zdroj × rameno × readout x1, max 6) drzeny v RAM a vypsany pri klidu 15 s / konci LV / pred ZB2H
 *   ZB2H            trvaly hybrid (lv, ne pauza, ne REC, mimo lv_bounce, ds 1, 6804 >> 16 == 0x566 >= 2 s): po 2 s, pak po 10 s, max 3 / epizoda
 *   DMRnn.TXT       kopie Canon DM kruhu z okna bounce (faze 0 → +3 s) — jen kdyz kruh zije (povoleno, podpis KUWA, seq u nektereho bounce roste),
 *                   pro anomalii a 1. zdravy bounce (reference); max 8 souboru za zapnuti, buffer 128 slotu jen z haldy AllocateMemory (pravidlo 6)
 * Pravidla: po vypinaci / SHUT_REQ ev i tick hned return (1); zapis jen pres fio_ok lvfix (2); ev bezi v uloze, ktera vola bounce (rl_task / lvplay /
 * shoot_task) — jen cteni RAM + zapis do RAM kitu, zadne cekani, zadny soubor (4); jedine registry = shamem_read 6804 / 6008 / 6014 (5); do Canonu se
 * nic nepise (7); bez hradel a pak (12). ML snprintf: jen %d %x %s, pocet konverzi = pocet argumentu (overeno skriptem). */
#include <module.h>
#include <dryos.h>
#include <tasks.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <mem.h>
#include "../lvfix/lvfix_api.h"
#include "../lvfix/lvfix_diag.h"
#include "../lvfix/lvfix_zb.h"

#ifndef LVDBG_BUILD
#define LVDBG_BUILD "dev"
#endif
extern uint32_t shamem_read(uint32_t addr);
extern volatile uint32_t __attribute__((weak)) lvfix_zb[ZB_N];     /* lvfix: ack/ms bounce + citace brany ZB3 */
extern volatile int __attribute__((weak)) lvfix_zb_gate, lvfix_lvg_stress;
extern volatile uint32_t __attribute__((weak)) crop_zb[6];         /* crop_rec ZB1: [1] ack x5 [2] ms [3] ack x1 [4] ms */

#define Z2_RN 4u       /* kruh zaznamu bounce */
#define Z2_CN 6        /* kategorie „posledni zdravy“ */
#define Z2_BUF 4096
#define Z2_DMN 128u    /* slotu DM kruhu na okno bounce */
#define Z2_DWB 1800u   /* vypisovy buffer DMR (konec z2_db) */
/* FX801 CLR1: AEWB v akci 4 ceka na CLR_CTRL_CheckRshdMode (FF246BD0) [R]: aw = *(0x24354), clr = *(aw+0x24), kontrola zapnuta *(0x2934C) (0 = hned OK),
 * dstock = *(clr+8), okno DZoom = u16 dstock+0xB4 / +0xB6 (FF242DAC kopie dstock+0xA0), CLR Rshd = clr+0x78 / +0x7A, Alo = clr+0xA4 / +0xA6 (oba = DZoom ⇒ hotovo),
 * clr+0x10 Wait, clr+0x14 / +0x28 (bit 4) blokuji retry. Jen cteni zarovnanych slov RAM (u16 dvojice = 1 slovo: lo +0, hi +2). */
typedef struct { uint32_t f, w, b, fl, rs, al, dz; } z2_clr_t;
static void z2_clrr(z2_clr_t *o)
{
    o->f = o->w = o->b = o->fl = o->rs = o->al = o->dz = 0xFFFFFFFFu;
    const uint32_t aw = zb_rd(0x24354u); if (!zb_okp(aw)) return;
    const uint32_t c = zb_rd(aw + 0x24u); o->f = zb_rd(0x2934Cu); if (!zb_okp(c)) return;
    o->w = zb_rd(c + 0x10u); o->b = zb_rd(c + 0x14u); o->fl = zb_rd(c + 0x28u); o->rs = zb_rd(c + 0x78u); o->al = zb_rd(c + 0xA4u);
    const uint32_t d = zb_rd(c + 8u); if (zb_okp(d)) o->dz = zb_rd(d + 0xB4u);
}
typedef struct { uint32_t t; struct zb_st s; uint32_t ds, r6, dm; z2_clr_t c; } z2_snap_t;
typedef struct {
    uint32_t st;   /* 0 volny, 1 faze 0–2, 2 po fazi 3 (ceka +600 / +3000), 3 hotov k vypisu */
    uint32_t n, src, arm, why, t0, have, x1, left, tx1, a5, m5, a1, m1, gw, gr, adr, dm0, hyb;
    z2_snap_t p[6];
} z2_rec_t;

static int (*z2_fio)(void) = 0; static const volatile uint32_t *z2_pwr = 0, *z2_lbph = 0; static int (*z2_memok)(uint32_t) = 0;
void zb2_bind(int (*fio_ok)(void), const volatile uint32_t *pwr, const volatile uint32_t *lbph, int (*mem_ok)(uint32_t))
{
    z2_fio = fio_ok; z2_pwr = pwr; z2_lbph = lbph; z2_memok = mem_ok;
}
static inline int z2_off(void) { return !z2_pwr || *z2_pwr || ml_shutdown_requested; }   /* pravidlo 1 (a bez attach nic) */

static z2_rec_t z2_r[Z2_RN], z2_cat[Z2_CN];
static z2_rec_t *volatile z2_cur = 0;
static volatile uint32_t z2_bn = 0, z2_c[ZS_NN], z2_last_t = 0;
static char z2_b[Z2_BUF]; static int z2_bl = 0; static uint32_t z2_tfl = 0;
static char z2_l[400];   /* radek (jen tick rl_task — static, zasobnik ulohy maly) */
static const char *const z2_srcn[8] = { "BOOT", "PR", "LAD", "LAD-OFF", "WD", "PLAY", "TEST", "CR" };
static const char *z2_sn(uint32_t s) { return s < 8u ? z2_srcn[s] : "?"; }
static const char *z2_an(uint32_t a) { return a == 0u ? "A" : a == 1u ? "B" : "?"; }

/* ── DM kruh (memory reference_canon_dm_kruh_RAM_2026_11_15; ROM overeno 15.11.): dm = *(0x24A70), kruh = *(dm+0x10) „KUWA“, kruh[1] = globalni seq ── */
static int z2_okd(uint32_t p) { return p >= 0x1000u && p < 0x60000000u && !(p & 3u); }
static uint32_t z2_dm(void) { const uint32_t dm = zb_rd(0x24A70u); return z2_okd(dm) ? dm : 0u; }
static uint32_t z2_ring(void)
{
    const uint32_t dm = z2_dm(); if (!dm) return 0u;
    const uint32_t k = zb_rd(dm + 0x10u);
    return (z2_okd(k) && zb_rd(k) == 0x4157554Bu) ? k : 0u;
}
static uint32_t z2_seq(void) { const uint32_t k = z2_ring(); return k ? zb_rd(k + 4u) : 0u; }

static void z2_snap(z2_snap_t *o, uint32_t now)
{
    o->t = now; zb_read(&o->s, 1); o->ds = (uint32_t)lv_dispsize; o->r6 = lv ? (uint32_t)shamem_read(0xC0F06804u) : 0u; o->dm = z2_seq(); z2_clrr(&o->c);
}
static void z2_out(int n)   /* z2_l (n znaku) do bufferu; plny ⇒ zahodit + pocitat */
{
    if (n <= 0) return;
    if (n > (int)sizeof(z2_l) - 1) { n = (int)sizeof(z2_l) - 1; z2_l[n - 1] = '\n'; }   /* oriznuty radek ukoncit */
    if (z2_bl + n > Z2_BUF) { z2_c[ZS_DROP]++; return; }
    memcpy(z2_b + z2_bl, z2_l, (size_t)n); z2_bl += n;
}
static void z2_flush(uint32_t now)
{
    z2_tfl = now | 1u;
    if (!z2_bl || !z2_fio || !z2_fio()) return;   /* pravidlo 2: za REC / 6 s po klavese REC / po vypinaci ne — zustava v RAM */
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/ZB2.TXT"); if (!f) return;
    FIO_WriteFile(f, z2_b, (size_t)z2_bl); FIO_CloseFile(f); z2_bl = 0;
}

/* ── DMR: kopie slotu DM kruhu v okne bounce (vzor RB1 b70bd172 dmr_tick / dmr_dump; oddil p < 2: kruh[3+15p] platny, slot = kruh + kruh[2+15p]
 * + ((citac + kruh[5+15p]) mod kruh[4+15p]) · 0x54, citac = kruh[6+15p]; slot = [seq][cas][text 0x4C]) ── */
static uint8_t *z2_db = 0;
static volatile uint32_t z2_dst = 0, z2_drec = 0, z2_dlive = 0;   /* dst: 0 nic, 1 okno bezi, 3 nelze (bez pameti / kruhu); dlive = kruh zije (seq roste u bounce) */
static uint32_t z2_dn = 0, z2_dlost = 0, z2_dfile = 0, z2_dref = 0, z2_dc[2], z2_dok[2], z2_dpar[2][3];
static void z2_dbegin(uint32_t n)   /* ev faze 0 (jakakoli uloha): jen cteni citacu kruhu */
{
    if (!z2_dlive || z2_dst == 3u || z2_dfile >= 8u) return;
    const uint32_t k = z2_ring(); if (!k) return;
    for (uint32_t p = 0; p < 2u; p++) { const volatile uint32_t *q = (const volatile uint32_t *)(k + 60u * p);
        z2_dok[p] = (q[3] && q[4] >= 16u && q[4] <= 65536u && q[2] < 0x1000000u) ? 1u : 0u; z2_dc[p] = q[6];
        z2_dpar[p][0] = q[2]; z2_dpar[p][1] = q[4]; z2_dpar[p][2] = q[5]; }
    z2_dn = 0; z2_dlost = 0; z2_drec = n; z2_dst = 1u;
}
static void z2_dtick(void)   /* tick: nove sloty do bufferu kitu (jen cteni RAM + memcpy) */
{
    if (z2_dst != 1u) return;
    const uint32_t k = z2_ring(); if (!k) { z2_dst = 3u; return; }
    if (!z2_db) {
        if (GetFreeMemForAllocateMemory() < 1700000) { z2_dst = 3u; return; }   /* jen kdyz ML malloc bere AllocateMemory (ne shoot_malloc za LV, pravidlo 6) */
        z2_db = (uint8_t *)malloc(Z2_DMN * 0x54u + Z2_DWB);
        if (z2_db && z2_memok && !z2_memok((uint32_t)z2_db)) { free(z2_db); z2_db = 0; }   /* nikdy pamet obrazu Canonu */
        if (!z2_db) { z2_dst = 3u; return; } }
    for (uint32_t p = 0; p < 2u; p++) {
        if (!z2_dok[p]) continue;
        const volatile uint32_t *q = (const volatile uint32_t *)(k + 60u * p);
        const uint32_t cnt = q[4], now = q[6], d = now - z2_dc[p];
        if (cnt != z2_dpar[p][1]) { z2_dok[p] = 0; continue; }
        if (d + 8u >= cnt) { z2_dlost += d; z2_dc[p] = now; continue; }   /* kruh mezitim pretekl */
        for (uint32_t j = 0; j < d && z2_dn < Z2_DMN; j++) {
            const uint32_t idx = (z2_dc[p] + q[5]) % cnt;
            uint8_t *o = z2_db + z2_dn * 0x54u; memcpy(o, (const void *)(k + q[2] + idx * 0x54u), 0x54u); o[0x53] = (uint8_t)(p + 1u);
            z2_dn++; z2_dc[p]++;
        }
    }
}
static void z2_ddump(const z2_rec_t *r, const char *why)   /* DMRnn.TXT (tick, fio_ok) */
{
    if (!z2_db || !z2_dn || z2_dfile >= 8u || !z2_fio || !z2_fio()) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/DMR%d%d.TXT", (int)(z2_dfile / 10u), (int)(z2_dfile % 10u));
    FILE *f = FIO_CreateFile(fn); if (!f) return;
    z2_dfile++; z2_c[ZS_DMF]++;
    char *const w = (char *)(z2_db + Z2_DMN * 0x54u); const int wn = (int)Z2_DWB;
    int m = snprintf(w, wn, "DMR ZB2 %s %s bounce n %d %s %s t0 %d | oddil 0 ok %d off %x n %d base %d | oddil 1 ok %d off %x n %d base %d | slotu %d ztraceno %d\n",
                     LVDBG_BUILD, why, (int)r->n, z2_sn(r->src), z2_an(r->arm), (int)r->t0, (int)z2_dok[0], (unsigned)z2_dpar[0][0], (int)z2_dpar[0][1], (int)z2_dpar[0][2],
                     (int)z2_dok[1], (unsigned)z2_dpar[1][0], (int)z2_dpar[1][1], (int)z2_dpar[1][2], (int)z2_dn, (int)z2_dlost);   /* 16 konverzi = 16 argumentu */
    if (m > wn - 1) m = wn - 1;
    for (uint32_t j = 0; j < z2_dn; j++) {   /* slot: seq, oddil+1, cas (ms << 16 | us & 0xFFFF), text */
        const uint8_t *o = z2_db + j * 0x54u; char tb[0x4C]; uint32_t L = 0;
        for (; L < 0x4Bu && o[8u + L]; L++) tb[L] = (o[8u + L] < 32u || o[8u + L] > 126u) ? ' ' : (char)o[8u + L];
        tb[L] = 0;
        if (m > wn - 200) { FIO_WriteFile(f, w, (size_t)m); m = 0; }
        m += snprintf(w + m, (size_t)(wn - m), "S %d %d %x %s\n", (int)((const uint32_t *)o)[0], (int)o[0x53], (unsigned)((const uint32_t *)o)[1], tb);
        if (m > wn - 1) m = wn - 1;
    }
    if (m > 0) FIO_WriteFile(f, w, (size_t)m);
    FIO_CloseFile(f);
}

/* ── faze z produktu (hooks.ev; uloha volajici bounce) ── */
void zb2_ev(int ev, uint32_t now)
{
    if (z2_off()) return;
    const uint32_t ph = ((uint32_t)ev >> 16) & 0xFu, src = ((uint32_t)ev >> 20) & 0xFu;
    if (ph == 0u) {
        z2_rec_t *r = &z2_r[z2_bn % Z2_RN];
        if (r->st) z2_c[ZS_LOST]++;   /* predchozi zaznam teto pozice jeste nevypsan (tick blokovan) ⇒ prepsan */
        memset(r, 0, sizeof(*r));
        r->n = z2_bn + 1u; r->src = src; r->arm = &lvfix_zb_gate ? (uint32_t)lvfix_zb_gate : 0xFFu;
        r->why = (src != ZB_SRC_CR && &lvfix_zb[0]) ? lvfix_zb[ZB_WHY] : 0u; r->t0 = now;
        r->adr = zb_adr(); z2_snap(&r->p[0], now); r->x1 = r->p[0].r6; r->dm0 = r->p[0].dm; r->have = 1u; r->st = 1u;
        z2_bn++; z2_cur = r; z2_c[ZS_N]++; z2_c[ZS_LT0] = now | 1u; z2_last_t = now | 1u;
        z2_dbegin(r->n);
        return;
    }
    z2_rec_t *const r = z2_cur;
    if (!r || r->st != 1u || r->src != src || ph > 3u) return;
    z2_snap(&r->p[ph], now); r->have |= 1u << ph;
    if (r->p[ph].r6 != r->x1) r->left = 1u;
    const int cr = src == ZB_SRC_CR;
    if (ph == 1u) { if (cr) { if (&crop_zb[0]) { r->a5 = crop_zb[1]; r->m5 = crop_zb[2]; } } else if (&lvfix_zb[0]) { r->a5 = lvfix_zb[ZB_A5]; r->m5 = lvfix_zb[ZB_M5]; } }
    if (ph == 2u && &lvfix_zb[0]) { r->gw = lvfix_zb[ZB_GW]; r->gr = lvfix_zb[ZB_GR]; }
    if (ph == 3u) { if (cr) { if (&crop_zb[0]) { r->a1 = crop_zb[3]; r->m1 = crop_zb[4]; } } else if (&lvfix_zb[0]) { r->a1 = lvfix_zb[ZB_A1]; r->m1 = lvfix_zb[ZB_M1]; }
                    r->st = 2u; }
}

/* ── vypis ── */
static int z2_pre(const z2_rec_t *r)   /* prekurzor (NAVRH §2.4): v fazi 3 ma ML ds 1, Canon NEdokoncil x5 nebo x1 jeste nebezi */
{   /* ⚠️ oprava navrhu: „gs == 5“ samo nestaci — v rameni B je ve fazi 3 gs 5 se ze 1 (x1 zmena uz bezi, §5.3) ⇒ x1 nebezi = ulozen (sv & 1) nebo provedeny zoom != 1 */
    const struct zb_st *s = &r->p[3].s;
    return (r->have & 8u) && ((s->sv & 1u) || s->ze != 1u || s->cd > 0);
}
static int z2_vd(const z2_rec_t *r, int *anom)   /* 0 OK 1 PRE 2 HYB 3 TOUT 4 ADR 5 CUT */
{
    const z2_snap_t *p5 = &r->p[5];
    const int pre = z2_pre(r), adr = r->adr != 0u || !r->p[0].s.g;
    const int tout = ((r->have & 2u) && !r->a5) || ((r->have & 8u) && !r->a1) || r->gr == ZBG_TO;
    const int hyb = r->hyb || ((r->have & 0x20u) && p5->ds == 1u && (p5->r6 >> 16) == 0x566u);
    *anom = adr || tout || hyb || (pre && r->gr == ZBG_OK);   /* PRE pri splnenem predikatu = poruseni predikatu brany ZB3 */
    return adr ? 4 : tout ? 3 : hyb ? 2 : pre ? 1 : (r->have & 0x3Fu) != 0x3Fu ? 5 : 0;
}
static const char *const z2_vdn[6] = { "OK", "PRE", "HYB", "TOUT", "ADR", "CUT" };
static int z2_dmd(const z2_rec_t *r)   /* prirustek seq DM od faze 0 (posledni snimek) */
{
    for (int k = 5; k >= 0; k--) if (r->have & (1u << k)) return (int)(r->p[k].dm - r->dm0);
    return 0;
}
static void z2_lines(const z2_rec_t *r, const char *tag)   /* plne radky fazi */
{
    for (int k = 0; k < 6; k++) {
        if (!(r->have & (1u << k))) continue;
        const z2_snap_t *p = &r->p[k]; const struct zb_st *s = &p->s;
        const int n = snprintf(z2_l, sizeof(z2_l), "ZB2 %s %s %s n %d ph %d dt %d | g %x gs %d ws %d m %x pm %x sv %x cd %d zr %d ze %d zd %d tix %d | es %d ea %x e30 %d aw %d as %d | ds %d 6804 %x | a5 %d m5 %d a1 %d m1 %d gw %d gr %d | dm %d | clr f %x w %x b %x fl %x rs %x al %x dz %x\n",
                               tag, z2_sn(r->src), z2_an(r->arm), (int)r->n, k, (int)(p->t - r->t0), (unsigned)s->g, (int)s->gs, (int)s->ws, (unsigned)s->m, (unsigned)s->pm, (unsigned)s->sv,
                               (int)s->cd, (int)s->zr, (int)s->ze, (int)s->zd, (int)s->tix, (int)s->es, (unsigned)s->ea, (int)s->e30, (int)s->aw, (int)s->as, (int)p->ds, (unsigned)p->r6,
                               (int)r->a5, (int)r->m5, (int)r->a1, (int)r->m1, (int)r->gw, (int)r->gr, (int)(p->dm - r->dm0),
                               (unsigned)p->c.f, (unsigned)p->c.w, (unsigned)p->c.b, (unsigned)p->c.fl, (unsigned)p->c.rs, (unsigned)p->c.al, (unsigned)p->c.dz);   /* 38 konverzi = 38 argumentu */
        z2_out(n);
    }
}
static void z2_catflush(void)   /* posledni zdravy bounce kazde kategorie (pri klidu / konci LV / pred ZB2H) */
{
    for (int c = 0; c < Z2_CN; c++) if (z2_cat[c].n) { z2_lines(&z2_cat[c], "REF"); z2_cat[c].n = 0; }
}
static void z2_catput(const z2_rec_t *r)
{
    int c = -1, old = 0;
    for (int j = 0; j < Z2_CN; j++) if (z2_cat[j].n && z2_cat[j].src == r->src && z2_cat[j].arm == r->arm && z2_cat[j].x1 == r->x1) c = j;
    if (c < 0) for (int j = 0; j < Z2_CN; j++) if (!z2_cat[j].n) { c = j; break; }
    if (c < 0) { for (int j = 1; j < Z2_CN; j++) if (z2_cat[j].n < z2_cat[old].n) old = j; c = old; }
    memcpy(&z2_cat[c], r, sizeof(*r));
}
static void z2_fin(z2_rec_t *r, uint32_t now)
{
    int anom = 0; const int vd = z2_vd(r, &anom), dmd = z2_dmd(r);
    const uint32_t blk = (r->why >> 16) == 0x5Au ? (r->why >> 8) & 0xFFu : 0xFFFFFFFFu;
    const z2_snap_t *p0 = &r->p[0], *p2 = &r->p[2], *p3 = &r->p[3], *p5 = &r->p[5];
    const int n = snprintf(z2_l, sizeof(z2_l), "ZB2S %s %s %x b %d i %d n %d | p0 %d/%d/%d/%d p2 %d/%x/%d/%d/%x p3 %d/%d/%x/%d/%d/%d/%x p5 %d/%x/%x/%d/%d/%d/%x | tx1 %d | a5 %d m5 %d a1 %d m1 %d gw %d gr %d | dm %d f %x | %s\n",
                           z2_sn(r->src), z2_an(r->arm), (unsigned)r->x1, (int)blk, (int)(r->why & 0xFFu), (int)r->n,
                           (int)p0->s.gs, (int)p0->s.ws, (int)p0->s.es, (int)p0->s.cd,
                           (int)p2->s.gs, (unsigned)p2->s.m, (int)p2->s.cd, (int)p2->s.es, (unsigned)p2->r6,
                           (int)p3->s.gs, (int)p3->s.cd, (unsigned)p3->s.sv, (int)p3->s.es, (int)p3->s.e30, (int)p3->s.ze, (unsigned)p3->s.m,
                           (int)p5->s.gs, (unsigned)p5->s.m, (unsigned)p5->s.sv, (int)p5->s.zr, (int)p5->s.ze, (int)p5->s.es, (unsigned)p5->r6,
                           r->tx1 ? (int)r->tx1 : -1, (int)r->a5, (int)r->m5, (int)r->a1, (int)r->m1, (int)r->gw, (int)r->gr, dmd, (unsigned)r->have, z2_vdn[vd]);   /* 39 konverzi = 39 argumentu */
    z2_out(n);
    z2_c[ZS_S]++; z2_c[ZS_LVD] = (uint32_t)vd; z2_c[ZS_LGW] = r->gw; z2_c[ZS_LTX1] = r->tx1;
    if (r->have & 8u) { const int pre = z2_pre(r); if (r->arm == 0u) { z2_c[ZS_A3]++; if (pre) z2_c[ZS_APRE]++; } else if (r->arm == 1u) { z2_c[ZS_B3]++; if (pre) z2_c[ZS_BPRE]++; } }
    if (vd == 2) z2_c[ZS_HYB]++; else if (vd == 3) z2_c[ZS_TOUT]++; else if (vd == 4) z2_c[ZS_ADR]++; else if (vd == 5) z2_c[ZS_CUT]++;
    if (dmd > 0) { z2_c[ZS_DMV]++; z2_dlive = 1u; }
    if (anom) z2_lines(r, "ANOM"); else if (vd != 5) z2_catput(r);
    if (z2_drec == r->n && z2_dst == 1u) { z2_dtick(); if (anom) z2_ddump(r, z2_vdn[vd]); else if (!z2_dref && vd != 5) { z2_dref = 1; z2_ddump(r, "REF"); } z2_dst = 0u; }
    r->st = 0u;
    if (anom || z2_bl > 3 * Z2_BUF / 4) z2_flush(now);
}
static void z2_step(z2_rec_t *r, uint32_t now)   /* tick: tx1, faze 4 / 5, zaznam bez dalsich fazi */
{
    const uint32_t dt = now - r->t0;
    if (lv && (r->have & 8u)) { const uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u);
        if (r6 != r->x1) r->left = 1u; else if (r->left && !r->tx1) r->tx1 = dt ? dt : 1u; }
    if (r->st == 2u && !(r->have & 0x10u) && dt >= 600u) { z2_snap(&r->p[4], now); r->have |= 0x10u; }
    if (r->st == 2u && dt >= 3000u) { z2_snap(&r->p[5], now); r->have |= 0x20u; r->st = 3u; return; }
    if (r != z2_cur || dt > 10000u) r->st = 3u;   /* prepsan novym bounce / faze 3 neprisla ⇒ vypsat, co je (CUT) */
}
static const char *z2_cls(const struct zb_st *s)   /* trida hybridu (NAVRH §2.4) — jen z prectenych hodnot */
{
    static char c[32];
    const int x5 = s->gs == 5u && s->ze == 5u;
    if (s->gs == 5u && !(s->m & 1u) && s->ea == 4u) { snprintf(c, sizeof(c), "H3E-STALL-s%d%s", (int)s->es, x5 ? "-X5" : ""); return c; }
    if (s->gs == 5u && !(s->m & 1u) && s->ea == 0x14u) return x5 ? "H3E-DROP-X5" : "H3E-DROP";
    if (s->gs == 5u && (s->m & 1u) && !(s->m & 2u)) return x5 ? "H3A-X5" : "H3A";
    if (s->gs == 5u) return x5 ? "H3-JINE-X5" : "H3-JINE";
    if (s->gs == 6u && (s->sv & 1u)) return "F2";
    if (s->gs == 6u && !(s->sv & 1u) && s->zr == 5u && (s->ws < 6u || s->ws > 8u)) return "F1";
    if (s->gs == 6u && s->m == 0x13u && !(s->sv & 1u) && s->zr == 1u && s->ze == 1u && s->es == 5u && s->ea == 0x14u) return "NEGMT";
    return "JINE";
}
static uint32_t z2_hs = 0, z2_hl = 0, z2_hk = 0;   /* hybrid: od kdy, posledni radek, radku v epizode */
static void z2_hyb(uint32_t now)
{
    const uint32_t r6 = lv ? (uint32_t)shamem_read(0xC0F06804u) : 0u;
    const int c = lv && !LV_PAUSED && !RECORDING && z2_lbph && !*z2_lbph && lv_dispsize == 1 && (r6 >> 16) == 0x566u;
    if (!c) { z2_hs = 0; z2_hk = 0; return; }
    if (!z2_hs) { z2_hs = now | 1u; return; }
    const uint32_t dur = now - z2_hs;
    if (dur < 2000u || z2_hk >= 3u || (z2_hk && now - z2_hl < 10000u)) return;
    z2_rec_t *const r = z2_cur;
    if (!z2_hk) { if (r && r->st) r->hyb = 1u; z2_catflush(); }
    z2_hk++; z2_hl = now | 1u; z2_c[ZS_H]++;
    struct zb_st s; zb_read(&s, 1); z2_clr_t cl; z2_clrr(&cl);
    const int n = snprintf(z2_l, sizeof(z2_l), "ZB2H %s %s n %d t %d dur %d | gs %d m %x pm %x sv %x cd %d zr %d ze %d zd %d tix %d | ws %d | es %d ea %x e30 %d | aw %d aws %d | ds %d 6804 %x tA %x tB %x | dm %d | %s | clr f %x w %x b %x fl %x rs %x al %x dz %x\n",
                           r ? z2_sn(r->src) : "-", r ? z2_an(r->arm) : "-", r ? (int)r->n : -1, (int)now, (int)dur, (int)s.gs, (unsigned)s.m, (unsigned)s.pm, (unsigned)s.sv, (int)s.cd,
                           (int)s.zr, (int)s.ze, (int)s.zd, (int)s.tix, (int)s.ws, (int)s.es, (unsigned)s.ea, (int)s.e30, (int)s.aw, (int)s.as, (int)lv_dispsize, (unsigned)r6,
                           (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u), r ? (int)(z2_seq() - r->dm0) : 0, z2_cls(&s),
                           (unsigned)cl.f, (unsigned)cl.w, (unsigned)cl.b, (unsigned)cl.fl, (unsigned)cl.rs, (unsigned)cl.al, (unsigned)cl.dz);   /* 33 konverzi = 33 argumentu */
    z2_out(n); z2_flush(now);
}
static uint32_t z2_hdr_on = 0, z2_kn = 0, z2_kadr = 0xFFFFFFFFu;
static void z2_hdr(void)   /* START (1× za zapnuti) + KONFIG pri LV s objektem Gmt */
{
    int n;
    if (!z2_hdr_on) {
        z2_hdr_on = 1;
        n = snprintf(z2_l, sizeof(z2_l), "ZB2 START %s | zb_gate %d lvg_stress %d | lvfix_zb %d crop_zb %d | zaznamu %d kategorii %d buffer %d B | DMR max %d slotu / 8 souboru\n",
                     LVDBG_BUILD, &lvfix_zb_gate ? lvfix_zb_gate : -1, &lvfix_lvg_stress ? lvfix_lvg_stress : -1, &lvfix_zb[0] ? 1 : 0, &crop_zb[0] ? 1 : 0,
                     (int)Z2_RN, (int)Z2_CN, (int)Z2_BUF, (int)Z2_DMN);   /* 9 konverzi = 9 argumentu */
        z2_out(n); }
    if (!lv || LV_PAUSED || z2_kn >= 4u) return;
    const uint32_t g = zb_rd(ZB_A_GMT); if (!zb_okp(g)) return;
    const uint32_t adr = zb_adr(); if (adr == z2_kadr) return;
    z2_kadr = adr; z2_kn++;
    const uint32_t evf = zb_rd(ZB_A_EVF), aw = zb_rd(ZB_A_AEWB), go = zb_rd(g + 0xCu), wo = zb_rd(g + 0x14u), eo = zb_rd(ZB_A_EVFST);
    n = snprintf(z2_l, sizeof(z2_l), "ZB2 KONFIG1 %s | zb_gate %d lvg_stress %d | adr %x | g %x c26280 %x c46388 %x | evf %x aewb %x c4638c %x | so %x\n",
                 LVDBG_BUILD, &lvfix_zb_gate ? lvfix_zb_gate : -1, &lvfix_lvg_stress ? lvfix_lvg_stress : -1, (unsigned)adr, (unsigned)g, (unsigned)zb_rd(0x26280u),
                 (unsigned)zb_rd(0x46388u), (unsigned)evf, (unsigned)aw, (unsigned)zb_rd(0x4638Cu), (unsigned)zb_rd(0x22F08u));   /* 11 konverzi = 11 argumentu */
    z2_out(n);
#define Z2SO(o, k) (zb_okp(o) ? zb_rd((o) + (k)) : 0u)
    n = snprintf(z2_l, sizeof(z2_l), "ZB2 KONFIG2 gS %x %d %d wS %x %d %d eS %x %d %d | h %x %x %x %x | cb %x %x %x\n",
                 (unsigned)Z2SO(go, 0x10u), (int)Z2SO(go, 0x14u), (int)Z2SO(go, 0x18u), (unsigned)Z2SO(wo, 0x10u), (int)Z2SO(wo, 0x14u), (int)Z2SO(wo, 0x18u),
                 (unsigned)Z2SO(eo, 0x10u), (int)Z2SO(eo, 0x14u), (int)Z2SO(eo, 0x18u), (unsigned)zb_rd(0x463B4u), (unsigned)zb_rd(0x463B8u), (unsigned)zb_rd(0x463BCu),
                 (unsigned)zb_rd(0x463C0u), (unsigned)zb_rd(0x4639Cu), (unsigned)zb_rd(0x463A0u), (unsigned)zb_rd(0x463A4u));   /* 16 konverzi = 16 argumentu */
#undef Z2SO
    z2_out(n);
    const uint32_t dm = z2_dm(), k = z2_ring(), ec = zb_okp(evf) ? (zb_rd(evf + 0x10u) & 0xFFu) : 0u;
#define Z2LV(c) (dm ? (int)*(const volatile uint8_t *)(dm + 0x14u + 3u * (c)) : -1)
    n = snprintf(z2_l, sizeof(z2_l), "ZB2 KONFIG3 dm %x en %d mg %x seq %d | lv9a %d lvab %d lv98 %d evfc %x lve %d\n",
                 (unsigned)dm, dm ? (int)zb_rd(dm + 0xCu) : -1, k ? (unsigned)zb_rd(k) : (dm && z2_okd(zb_rd(dm + 0x10u)) ? (unsigned)zb_rd(zb_rd(dm + 0x10u)) : 0u),
                 k ? (int)zb_rd(k + 4u) : -1, Z2LV(0x9Au), Z2LV(0xABu), Z2LV(0x98u), (unsigned)ec, Z2LV(ec));   /* 9 konverzi = 9 argumentu */
#undef Z2LV
    z2_out(n);
}
static uint32_t z2_lv0 = 0;
void zb2_tick(uint32_t now)   /* rl_task 10×/s (po vypinaci se nevola) */
{
    if (z2_off()) return;
    z2_hdr();
    for (uint32_t k = 0; k < Z2_RN; k++) if (z2_r[k].st == 1u || z2_r[k].st == 2u) z2_step(&z2_r[k], now);
    z2_dtick();
    z2_hyb(now);
    for (uint32_t j = 1; j <= Z2_RN; j++) { z2_rec_t *r = &z2_r[(z2_bn + j) % Z2_RN]; if (r->st == 3u) z2_fin(r, now); }   /* od nejstarsiho */
    const uint32_t lvn = lv && !LV_PAUSED ? 1u : 0u;
    if ((z2_lv0 && !lvn) || (z2_last_t && now - z2_last_t >= 15000u)) { z2_catflush(); z2_last_t = 0; z2_flush(now); }   /* konec LV / klid po bounce */
    z2_lv0 = lvn;
    if (z2_bl && (now - z2_tfl >= 10000u || z2_bl > 3 * Z2_BUF / 4)) z2_flush(now);
}
int lvdbg_zb2_stat(uint32_t *o, int n)   /* export (lvtest ZBS weak): souhrn sondy ZB2 (lvfix_zb.h ZS_*) */
{
    int k = 0; for (; k < n && k < (int)ZS_NN; k++) o[k] = z2_c[k];
    return k;
}
