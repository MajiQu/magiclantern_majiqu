/* lvdbg_e80.c — ERR1 + E80 ABAB (02.12.2026; jen debug kit lvdbg): ERR80 pri prepnuti foto <-> video
 *
 *
 * Recon ERR1 (pasivni, jen RAM; zadny hak v casove kriticke ceste, zadny patch, zadna uloha):
 *   - PROP handlery lvdbg (lvdbg.c) pro PROP_SHOOTING_TYPE / PROP_LV_ACTION / PROP_LV_MOVIE_SELECT / PROP_ERROR_FOR_DISPLAY / PROP_ICU_UILOCK
 *     jen ulozi (ms, hodnota) do kruhu 64 udalosti (e80_prop; uloha PropMgr — zadne cekani, pravidlo 4);
 *   - mlv_lite exportuje casy realloc_buffers / free_buffers, zpozdeni reallocu, icu_uilock pred zamkem a readback paky (mlvl_e80[]);
 *   - tik 10 Hz (kit_tick z rl_task lvfix) cte MEM(0x26798) = cislo Err v GUI (= PROP_ERROR_FOR_DISPLAY [R], v klidu 0).
 * Cyklus = video -> foto -> video (prepinac Live View / Movie). Po navratu (>= max(T + 3 s, 5 s), realloc hotov nebo 12 s) radek PV1 (+ PV1R kruh
 * udalosti cyklu) do BOOTFIX a do souboru sezeni ML/LOGS/E80Snn.TXT — jen pres fio_ok lvfix a jen v klidu (zadna udalost typ / lv / prepinac 2 s).
 * Pri Err != 0 (MEM nebo PROP) trvajicim >= 1 s JEDNOU za zapnuti blok E80 ERR do E80Snn.TXT (stav, mlv_lite, kruh PROP, GUI 0x26780..,
 * Canon DM kruh: nove sloty od startu kitu, max 40 na oddil) + radek PV1 ERR do BOOTFIX. Err stav != vypinac; po 1. udalosti vypinace nic (pravidlo 1).
 *
 * Test ABAB (e80_abab_on, vychozi 1): rameno cyklu k = (s ^ (k >> 1)) & 1 (s = parita cisla sezeni E80Snn ⇒ po ERR80 a restartu zacina druhe rameno),
 * tj. kazda 2 prepnuti jine rameno. Paka mlv_lite mlvl_e80_gate = e80_bmask (B; vychozi 1 = H1 brana) jen OD klidu ve foto poloze (1,5 s) DO zapisu PV1
 * po navratu; jinak 0 (mimo cyklus chovani beze zmeny). Bit 2 (H2, bez UILOCK pri uvolneni) by se predzbrojil uz po PV1 predchoziho cyklu.
 * ML snprintf: jen %d %x %s, pocet konverzi = pocet argumentu. UI anglicky, komentare cesky. */
#include <module.h>
#include <dryos.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <mem.h>

#ifndef LVDBG_BUILD
#define LVDBG_BUILD "dev"
#endif
extern uint32_t shamem_read(uint32_t addr);
extern volatile uint32_t mlvl_e80[18] __attribute__((weak));   /* mlv_lite (popis indexu u definice) */
extern volatile int mlvl_e80_gate __attribute__((weak));
extern volatile int mlvl_e80_tms __attribute__((weak));
extern volatile uint32_t mlvl_mem[11] __attribute__((weak));

volatile int __attribute__((used, section(".data"))) e80_abab_on = 1;   /* ABAB po prepnutich (0 = jen recon, paka se nesaha) */
volatile int __attribute__((used, section(".data"))) e80_bmask = 1;     /* paka v rameni B: 1 = H1 brana reallocu, 2 = H2 free bez UILOCK */

#define E80_ERRA  0x00026798u   /* GUI 0x26700 + 0x98 = cislo Err [R ] */
#define E80_RN    160u   /* MK1: 64 -> 128 (klavesy MS1 + pamet mlv_lite); VQ1: 160 (udalosti V VramStage) */
#define E80_QN    4u
enum { EK_TYP = 1, EK_LV, EK_SEL, EK_ERR, EK_UIL, EK_KEY, EK_MEM, EK_VQ };
static const char *const e80_kn[9] = { "?", "T", "L", "S", "E", "U", "K", "M", "V" };   /* VQ1: V VramStage (vq_ev) */   /* MK1: K klavesa / oprava MS1 (lvtest), M pamet mlv_lite */   /* typ snimani, LV_ACTION (0 start 1 stop), prepinac (2 video), Err, UILOCK */

static int (*e80_fio)(void) = 0; static const volatile uint32_t *e80_pwr = 0;
void e80_bind(int (*fio_ok)(void), const volatile uint32_t *pwr) { e80_fio = fio_ok; e80_pwr = pwr; }
static inline int e80_off(void) { return !e80_pwr || *e80_pwr || ml_shutdown_requested; }   /* pravidlo 1 (a bez attach nic) */
static inline uint32_t e80_rd(uint32_t a) { return *(const volatile uint32_t *)a; }
static inline uint32_t E80(int i) { return &mlvl_e80[0] ? mlvl_e80[i] : 0u; }
static inline int e80_rel(uint32_t t, uint32_t t0) { return (t && t0) ? (int)(int32_t)(t - t0) : -1; }

/* ── kruh PROP (PropMgr: jen ulozit) ── */
typedef struct { uint32_t t, kv; } e80_ev_t;   /* kv = druh << 24 | hodnota & 0xFFFFFF */
static e80_ev_t e80_r[E80_RN];
static volatile uint32_t e80_rn = 0, e80_tq = 0, e80_errv = 0, e80_errt = 0;
void e80_prop(int kind, uint32_t v)
{
    if (e80_off()) return;
    const uint32_t now = (uint32_t)get_ms_clock() | 1u;
    e80_ev_t *e = &e80_r[e80_rn % E80_RN];
    e->t = now; e->kv = ((uint32_t)kind << 24) | (v & 0xFFFFFFu);
    e80_rn++;
    if (kind == EK_ERR) { e80_errv = v; e80_errt = now; }
    else if (kind != EK_UIL && kind < EK_KEY) e80_tq = now;   /* klid = zadna udalost typ / lv / prepinac */
}
static uint32_t e80_lastt(int kind, uint32_t r0)   /* cas posledni udalosti druhu od indexu r0 (0 = zadna) */
{
    const uint32_t n = e80_rn, a = (n - r0 > E80_RN) ? n - E80_RN : r0;
    for (uint32_t i = n; i > a; i--) { const e80_ev_t *e = &e80_r[(i - 1u) % E80_RN]; if ((int)(e->kv >> 24) == kind) return e->t; }
    return 0;
}

/* ── Canon DM kruh (reference_canon_dm_kruh_RAM_2026_11_15; postup lvdbg_zb2.c) ── */
static int e80_okd(uint32_t p) { return p >= 0x1000u && p < 0x60000000u && !(p & 3u); }
static uint32_t e80_ring(void)
{
    const uint32_t dm = e80_rd(0x24A70u); if (!e80_okd(dm)) return 0u;
    const uint32_t k = e80_rd(dm + 0x10u);
    return (e80_okd(k) && e80_rd(k) == 0x4157554Bu) ? k : 0u;   /* „KUWA“ */
}
static uint32_t e80_seq(void) { const uint32_t k = e80_ring(); return k ? e80_rd(k + 4u) : 0u; }
static uint32_t e80_dmb[2] = { 0, 0 }, e80_dmb_ok = 0;   /* citace oddilu pri startu kitu (baseline) */

/* ── cyklus ── */
typedef struct {
    uint32_t k, arm, armt, s, early;
    uint32_t tl, tr, tf;                                   /* t odchodu (prepinac), navratu, finalizace */
    uint32_t fr_s, fr_e, fr_n, fr_uil, fr_g;              /* free z pollu pri odchodu */
    uint32_t ra_s, ra_e, ra_n, ra_d, ra_uil, ra_g, ra_h, ra_mb, ra_srm;   /* realloc po navratu */
    uint32_t lvt, stt, rw_n, rw;                           /* mlv_lite hrana LV / typ; cekani REC */
    uint32_t err_m, err_p, err_pt, dm0, dm1;
    uint32_t vres, vfps, r6804, mem10;
    uint32_t r0, r1;                                       /* kruh PROP: index pri odchodu - 6, pri finalizaci */
    uint32_t n0_fr, n0_ra, n0_h, n0_rw;                    /* citace mlv_lite pri odchodu */
} e80_cyc_t;
static e80_cyc_t e80_c, e80_q[E80_QN];
static uint32_t e80_qn = 0, e80_qw = 0, e80_k = 0, e80_npv = 0, e80_dumped = 0, e80_et0 = 0;
static uint32_t e80_s_fr = 0, e80_s_ra = 0, e80_s_h = 0, e80_s_rw = 0, e80_s_r0 = 0;   /* citace pri poslednim tiku s bezicim movie LV (free z pollu muze predbehnout tik) */
static int e80_st = 0, e80_s = -1;   /* st: 0 start, 1 movie, 2 foto v cyklu, 3 navrat, 5 foto bez cyklu */
static char e80_l[640];              /* radek (jen tik rl_task — static, zasobnik ulohy maly) */

static int e80_cl(int n) { return n < 0 ? 0 : n > (int)sizeof(e80_l) - 1 ? (int)sizeof(e80_l) - 1 : n; }   /* oriznuti na buffer (snprintf vraci delku bez orezu) */
static void e80_fn(char *fn, int n, int s) { snprintf(fn, n, "ML/LOGS/E80S%d%d.TXT", s / 10, s % 10); }
static int e80_arm(uint32_t k) { return (int)((((uint32_t)(e80_s > 0 ? e80_s : 0)) ^ (k >> 1)) & 1u); }
static void e80_lever(int v) { if (e80_abab_on && &mlvl_e80_gate) mlvl_e80_gate = v; }
static void e80_app(const char *fn, const char *b, int n)
{
    if (n <= 0) return;
    FILE *f = FIO_CreateFileOrAppend(fn); if (!f) return;
    FIO_WriteFile(f, (void *)b, (size_t)n); FIO_CloseFile(f);
}
static void e80_session(void)   /* sezeni E80Snn: prvni volne cislo (FIO_GetFileSize jako jmena LVR) + hlavicka; jen v klidu / pri Err, pres fio_ok */
{
    if (e80_s >= 0 || !e80_fio || !e80_fio()) return;
    char fn[32]; uint32_t sz = 0; int i;
    for (i = 0; i < 99; i++) { e80_fn(fn, sizeof(fn), i); if (FIO_GetFileSize(fn, &sz) != 0) break; }
    e80_s = i;
    e80_fn(fn, sizeof(fn), e80_s);
    const int n = snprintf(e80_l, sizeof(e80_l), "E80 START %s | sezeni %d (parita %d) | ABAB %d rameno B paka %d | T %d ms | cyklus = video -> foto -> video, rameno k = (s ^ k/2) & 1, A = paka 0 | Err adr %x | t %d\n",
                           LVDBG_BUILD, e80_s, e80_s & 1, (int)e80_abab_on, (int)e80_bmask, &mlvl_e80_tms ? (int)mlvl_e80_tms : -1, (unsigned)E80_ERRA, (int)get_ms_clock());   /* 8 konverzi = 8 argumentu */
    e80_app(fn, e80_l, e80_cl(n));
}
static int e80_pv1(const e80_cyc_t *c, const char *tag)   /* radek PV1 do e80_l */
{
    return e80_cl(snprintf(e80_l, sizeof(e80_l),
        "t=%d PV1 #%d %s | rameno %s (s %d) paka %d T %d | foto %d ms | odchod: free +%d..+%d (n %d, uil %x, paka %d) | navrat: realloc +%d..+%d (n %d, od pozadavku %d ms, drzeno %d, uil %x, paka %d, shoot %d MB srm %d) | mlv hrana LV +%d typ +%d | REC ceka %d (%d ms) | Err mem %d prop %x (+%d) | DM seq %d->%d | video %d/%d 6804 %x mem %d\n",
        (int)c->tf, (int)c->k, tag, c->arm ? "B" : "A", (int)c->s, (int)c->arm * (int)e80_bmask, &mlvl_e80_tms ? (int)mlvl_e80_tms : -1, e80_rel(c->tr, c->tl),
        e80_rel(c->fr_s, c->tl), e80_rel(c->fr_e, c->tl), (int)c->fr_n, (unsigned)c->fr_uil, (int)c->fr_g,
        e80_rel(c->ra_s, c->tr), e80_rel(c->ra_e, c->tr), (int)c->ra_n, (int)c->ra_d, (int)c->ra_h, (unsigned)c->ra_uil, (int)c->ra_g, (int)c->ra_mb, (int)c->ra_srm,
        e80_rel(c->lvt, c->tr), e80_rel(c->stt, c->tr), (int)c->rw_n, (int)c->rw, (int)c->err_m, (unsigned)c->err_p, e80_rel(c->err_pt, c->tr),
        (int)c->dm0, (int)c->dm1, (int)c->vres, (int)c->vfps, (unsigned)c->r6804, (int)c->mem10));   /* 35 konverzi = 35 argumentu */
}
static int e80_pv1r(const e80_cyc_t *c, uint32_t *i, uint32_t r1)   /* kruh udalosti cyklu (relativne k odchodu), max 16 na radek */
{
    int n = snprintf(e80_l, sizeof(e80_l), "   PV1R #%d (druh hodnota @ms od odchodu; T typ L lv_action S prepinac E err U uilock)", (int)c->k);
    for (int j = 0; j < 16 && *i < r1 && n < (int)sizeof(e80_l) - 40; j++, (*i)++) {
        const e80_ev_t *e = &e80_r[*i % E80_RN];
        n += snprintf(e80_l + n, sizeof(e80_l) - n, " %s%x@%d", e80_kn[(e->kv >> 24) < 9u ? (e->kv >> 24) : 0u], (unsigned)(e->kv & 0xFFFFFFu), e80_rel(e->t, c->tl));
    }
    if (n > (int)sizeof(e80_l) - 2) n = (int)sizeof(e80_l) - 2;
    e80_l[n++] = '\n'; e80_l[n] = 0;
    return n;
}
static void e80_fill_ret(e80_cyc_t *c, uint32_t now)   /* stav po navratu (finalizace / Err) */
{
    c->tf = now;
    c->ra_s = E80(0); c->ra_e = E80(1); c->ra_n = E80(4) - c->n0_ra; c->ra_d = E80(5); c->ra_uil = E80(6); c->ra_g = E80(7);
    c->ra_h = E80(8) - c->n0_h; c->ra_mb = E80(16); c->ra_srm = E80(17); c->lvt = E80(9); c->stt = E80(10);
    c->rw_n = E80(14) - c->n0_rw; c->rw = E80(15);
    c->err_m = e80_rd(E80_ERRA); c->err_p = e80_errv; c->err_pt = e80_errt; c->dm1 = e80_seq();
    c->vres = (uint32_t)video_mode_resolution; c->vfps = (uint32_t)video_mode_fps; c->r6804 = lv ? shamem_read(0xC0F06804u) : 0u;
    c->mem10 = &mlvl_mem[0] ? mlvl_mem[10] : 0u; c->r1 = e80_rn;
}
static void e80_fill_free(e80_cyc_t *c)   /* uvolneni pri odchodu (pred navratem; realloc_buffers pak [2]/[3] prepise) */
{
    c->fr_n = E80(11) - c->n0_fr;
    if (c->fr_n) { c->fr_s = E80(2); c->fr_e = E80(3); c->fr_uil = E80(12); c->fr_g = E80(13); }
}
static void e80_write_q(uint32_t now)   /* 1 hotovy cyklus za tik: PV1 + PV1R do BOOTFIX a E80Snn (klid, fio_ok, ne REC) */
{
    if (e80_qw == e80_qn || RECORDING || !e80_fio || !e80_fio() || (int32_t)(now - e80_tq) < 2000) return;
    e80_session();
    if (e80_s < 0) return;
    const e80_cyc_t *c = &e80_q[e80_qw % E80_QN];
    char fn[32]; e80_fn(fn, sizeof(fn), e80_s);
    int n = e80_pv1(c, c->early ? "BEZ USAZENI" : "OK");
    e80_app("ML/LOGS/BOOTFIX.TXT", e80_l, n); e80_app(fn, e80_l, n);
    uint32_t i = (c->r1 - c->r0 > E80_RN) ? c->r1 - E80_RN : c->r0;
    while (i < c->r1) { n = e80_pv1r(c, &i, c->r1); e80_app(fn, e80_l, n); }
    e80_qw++; e80_npv++;
    NotifyBox(2000, "Photo/video test: %d switches logged", (int)e80_npv);
}
static FILE *e80_f = 0;
static int e80_put(int n)   /* e80_l (n znaku) do otevreneho souboru bloku ERR; vraci 0 (novy zacatek bufferu) */
{
    if (n > (int)sizeof(e80_l) - 1) n = (int)sizeof(e80_l) - 1;
    if (e80_f && n > 0) FIO_WriteFile(e80_f, e80_l, (size_t)n);
    return 0;
}
/* VQ1 (15.12.): pasivni otisk VramStage pro Err70 hJpegMemSuite (VramStage.c:891) [R ROM 5D3 1.2.3]:
 * this = MEM(0x26430) (malloc 0x8C jen v initu FF1848E8), +8 state object (stav = +0x1C, GetState 0x17A74), +0x10 fronta jobu
 * (q[1] pole, q[2] kapacita, q[3] pocet, q[4] index zapisu; celo = pole[(q4 + q2 - q3) % q2]); stav automatu 0 init 1 volno 2 pamet 3 cesta 4 ruseni;
 * LvJob pool 0x463D4 (5 x 0x8C: [0] 1 volny / 0 obsazen, [1] slot, [2] pozice = index stage + 1 po PostNextStage, +0x14 param, +0x38 priznak JPEG, +0x7c suite).
 * FX1047 [M]: H-NULL ❌ (nizka pamet beze zmeny, MEM(0x7C) = 0x6603F792 ≠ 0 ⇒ NULL job assert nevyvola; otisk nizke pameti odstranen ve FX1048);
 * pri Err vsech 5 slotu obsazeno, POZICE 1 (= predan SsDevelop, ne Vram: job ve fronte VramStage ma pozici 2), +0x38 = 1 (cerstvy job pred VramStage:
 * EvfState FF16B83C CreateJob → FF3466C8 nastavi +0x38 = 1, vramPostJob ho pak maze) ⇒ fronta VramStage drzi ZASTARALE ukazatele na recyklovane sloty.
 * Udalost V (kruh): kv bity 8-11 stav, 12-15 pocet ve fronte, 16-18 obsazenych jobu, 20-21 duvod (2 hrana stavu 0/4). Jen cteni, 10 Hz tik rl_task.
 * VQ2 (15.12. vecer): KDY a CIM se slot recykluje = Canon DM trace. DryosDebugMsg (RAM 0x5B90 = ROM FF9F6350) skonci, kdyz store level tridy
 * byte[dm + 0x14 + 3 * trida] > (uroven & 0xF); vychozi 8 u vsech trid [M RAM4 FX332], tridy 0x9B (SsDevelop [LVDV] + VramStage) a 0xAB (LvJob:
 * „PostNextStage (ID, Pos)“ ur. 1, „LiveView CreateJob BufferOver“ ur. 6) jsou v oddilu 1 kruhu KUWA (3120 slotu). Paka lvdbg_vq_dm = 1 (lvtest cast 30)
 * ⇒ tik zapise store level 1 obema tridam (readback, puvodni hodnoty), pri detekci Err je hned vrati (kruh se zmrazi pred vypisem), bez paky vrati;
 * blok ERR vypise az VQ_DMN poslednich zprav oddilu 1 do okamziku zmrazeni. Post level (6) beze zmeny ⇒ nic navic na UART. Po vypinaci nic (e80_off). */
static uint32_t vq_ok = 0, vq_st = 0xFu;
volatile uint32_t __attribute__((used)) lvdbg_vq[5] = { 0, 0, 0, 0, 0 };   /* lvtest (souhrn kroku): [0] DM zprav oddilu 1 od zapnuti VQ2, [1] posledni stav automatu, [2] udalosti V, [3] readback store 9B | AB << 8 | puvodni 9B << 16 | AB << 24, [4] zapisu urovne */
volatile uint32_t __attribute__((used)) lvdbg_vq_dm = 0;   /* paka VQ2 (runtime, vychozi 0): 1 = Canon DM trace tridy 0x9B + 0xAB (store level 1) */
static uint32_t vq_this(void) { const uint32_t t = e80_rd(0x26430u); return (t > 0x1000u && t < 0x20000000u && !(t & 3u)) ? t : 0u; }
static uint32_t vq_state(uint32_t t) { const uint32_t so = t ? e80_rd(t + 8u) : 0u; return e80_okd(so) ? e80_rd(so + 0x1Cu) : 0xFu; }
static uint32_t vq_q(uint32_t t, uint32_t i) { const uint32_t q = t ? e80_rd(t + 0x10u) : 0u; return e80_okd(q) ? e80_rd(q + 4u * i) : 0u; }
static uint32_t vq_pool(void) { uint32_t n = 0; for (uint32_t i = 0; i < 5u; i++) if (!e80_rd(0x463D4u + 0x8Cu * i)) n++; return n; }
static void vq_ev(uint32_t now, uint32_t why, uint32_t st, uint32_t t)
{
    const uint32_t c = vq_q(t, 3u);
    e80_ev_t *x = &e80_r[e80_rn % E80_RN];
    x->t = now | 1u;
    x->kv = ((uint32_t)EK_VQ << 24) | (why << 20) | ((vq_pool() & 7u) << 16) | ((c > 15u ? 15u : c) << 12) | ((st & 0xFu) << 8);
    e80_rn++; lvdbg_vq[2]++;
}
#define VQ_DMN 1600u   /* radku DM ve vypisu (oddil 1 = 3120 slotu; ~400 zprav/s v LV) */
static const uint8_t vq_dmc[2] = { 0x9Bu, 0xABu };
static uint8_t vq_dmo[2] = { 0, 0 };
static uint32_t vq_dmon = 0, vq_dmn = 0, vq_dmc0 = 0, vq_dmfz = 0, vq_dmft = 0;   /* zapnuto, zapisu, citac oddilu 1 pri zapnuti / pri zmrazeni, t zmrazeni */
static uint32_t vq_dmcnt(void) { const uint32_t k = e80_ring(); return k ? e80_rd(k + 60u + 24u) : 0u; }   /* kruh[6 + 15] = citac oddilu 1 */
static volatile uint8_t *vq_lvl(uint32_t c) { const uint32_t dm = e80_rd(0x24A70u); return e80_okd(dm) ? (volatile uint8_t *)(dm + 0x14u + 3u * c) : 0; }
static void vq_dmset(int on)   /* jen 2 bajty konfigurace DM v RAM; readback tehoz bajtu */
{
    if (!vq_lvl(vq_dmc[0]) || !vq_lvl(vq_dmc[1])) return;
    uint32_t rb = 0;
    for (int i = 0; i < 2; i++) { volatile uint8_t *pl = vq_lvl(vq_dmc[i]);
        if (on) { vq_dmo[i] = *pl; *pl = 1u; } else *pl = vq_dmo[i];
        rb |= (uint32_t)*pl << (8 * i); }
    vq_dmon = on ? 1u : 0u; vq_dmn++;
    if (on) vq_dmc0 = vq_dmcnt();
    lvdbg_vq[3] = rb | ((uint32_t)vq_dmo[0] << 16) | ((uint32_t)vq_dmo[1] << 24); lvdbg_vq[4] = vq_dmn;
}
static void vq_tick(uint32_t now)
{
    if (vq_dmon && e80_et0) { vq_dmfz = vq_dmcnt(); vq_dmft = now | 1u; vq_dmset(0); }   /* Err: hned zpet (zmrazit kruh pred vypisem); znovu uz ne */
    else if (!vq_dmon && lvdbg_vq_dm && !vq_dmft && e80_ring()) vq_dmset(1);
    else if (vq_dmon && !lvdbg_vq_dm) vq_dmset(0);
    if (vq_dmon) lvdbg_vq[0] = vq_dmcnt() - vq_dmc0;
    const uint32_t t = vq_this(), st = vq_state(t);
    if (!vq_ok) { vq_ok = 1; vq_st = st; return; }
    if (st != vq_st && (st == 0u || st == 4u || st > 4u || vq_st == 0u || vq_st == 4u)) vq_ev(now, 2u, st, t);
    vq_st = st; lvdbg_vq[1] = st;
}
static void vq_dmdump(uint32_t now)   /* VQ2: zpravy oddilu 1 do okamziku zmrazeni („D seq ms16 us16 text“; cas slotu = tik ms << 16 | C0242014 & 0xFFFF) */
{
    const uint32_t k = e80_ring(), dm = e80_rd(0x24A70u);
    if (!k || !e80_okd(dm)) return;
    const volatile uint32_t *q = (const volatile uint32_t *)(k + 60u);
    const volatile uint8_t *l9 = vq_lvl(0x9Bu), *la = vq_lvl(0xABu);
    const uint32_t cnt = q[4], c6 = q[6], end = vq_dmfz ? vq_dmfz : c6, d = end - vq_dmc0;
    int b = snprintf(e80_l, sizeof(e80_l), "E80 VQ2 DM paka %d zap %d zapisu %d | 9B store %d (puv %d) oddil %d | AB store %d (puv %d) oddil %d | oddil 1 platny %d n %d citac zap %d zmraz %d ted %d | zmrazeno @%d | tik ms %d get_ms %d\n",
                     (int)lvdbg_vq_dm, (int)vq_dmon, (int)vq_dmn, (int)l9[0], (int)vq_dmo[0], (int)l9[2], (int)la[0], (int)vq_dmo[1], (int)la[2],
                     (int)q[3], (int)cnt, (int)vq_dmc0, (int)vq_dmfz, (int)c6, e80_rel(vq_dmft, now), (int)e80_rd(0x24E18u + 8u), (int)(uint32_t)get_ms_clock());   /* 17 konverzi = 17 argumentu */
    b = e80_put(b);
    if (!vq_dmn || !q[3] || cnt < 16u || cnt > 65536u || q[2] >= 0x1000000u || d == 0u || d > 0x100000u) return;
    const uint32_t nn = d < VQ_DMN ? d : VQ_DMN;
    for (uint32_t j = 0; j < nn; j++) {
        if (b > (int)sizeof(e80_l) - 110) b = e80_put(b);
        const uint8_t *o = (const uint8_t *)(k + q[2] + ((end - nn + j + q[5]) % cnt) * 0x54u);
        char tb[0x4C]; uint32_t L = 0;
        for (; L < 0x4Bu && o[8u + L]; L++) tb[L] = (o[8u + L] < 32u || o[8u + L] > 126u) ? ' ' : (char)o[8u + L];
        tb[L] = 0;
        const uint32_t tm = ((const uint32_t *)o)[1];
        b += snprintf(e80_l + b, sizeof(e80_l) - b, "D %d %d %d %s\n", (int)((const uint32_t *)o)[0], (int)(tm >> 16), (int)(tm & 0xFFFFu), tb);   /* 4 = 4 */
    }
    e80_put(b);
}
static void vq_dump(uint32_t now __attribute__((unused)))   /* 2 radky, kazdy zvlast pres e80_put (e80_l 640 B; radek <= ~360 znaku) */
{
    const uint32_t t = vq_this(), q = t ? e80_rd(t + 0x10u) : 0u, qa = vq_q(t, 1u), cap = vq_q(t, 2u), cnt = vq_q(t, 3u), wi = vq_q(t, 4u);
    const uint32_t ok = e80_okd(qa) && cap > 0u && cap <= 8u && cnt <= cap && wi < cap, head = ok ? e80_rd(qa + 4u * ((wi + cap - cnt) % cap)) : 0u;
    int b = snprintf(e80_l, sizeof(e80_l), "E80 VQ1 VramStage this %x stav %d | fronta %x pocet %d kap %d zapis %d celo %x pole",
                     (unsigned)t, (int)vq_state(t), (unsigned)q, (int)cnt, (int)cap, (int)wi, (unsigned)head);   /* 7 konverzi = 7 argumentu */
    for (uint32_t i = 0; ok && i < cap; i++) b += snprintf(e80_l + b, sizeof(e80_l) - b, " %x", (unsigned)e80_rd(qa + 4u * i));
    if (t) b += snprintf(e80_l + b, sizeof(e80_l) - b, " | this 18 %x 24 %x 28 %x 34 %x 40 %x 58 %x 70 %x 78 %x",
                         (unsigned)e80_rd(t + 0x18u), (unsigned)e80_rd(t + 0x24u), (unsigned)e80_rd(t + 0x28u), (unsigned)e80_rd(t + 0x34u),
                         (unsigned)e80_rd(t + 0x40u), (unsigned)e80_rd(t + 0x58u), (unsigned)e80_rd(t + 0x70u), (unsigned)e80_rd(t + 0x78u));   /* 8 = 8 */
    b += snprintf(e80_l + b, sizeof(e80_l) - b, "\n"); e80_put(b);
    b = snprintf(e80_l, sizeof(e80_l), "E80 VQ1 LvJob (j adr [0] id poz param 38 7c)");
    for (uint32_t i = 0; i < 5u; i++) { const uint32_t j = 0x463D4u + 0x8Cu * i;
        b += snprintf(e80_l + b, sizeof(e80_l) - b, " | j%d %x %x %x %x %x %x %x", (int)i, (unsigned)j, (unsigned)e80_rd(j), (unsigned)e80_rd(j + 4u), (unsigned)e80_rd(j + 8u),
                      (unsigned)e80_rd(j + 0x14u), (unsigned)e80_rd(j + 0x38u), (unsigned)e80_rd(j + 0x7Cu)); }   /* 8 = 8 */
    b += snprintf(e80_l + b, sizeof(e80_l) - b, "\n"); e80_put(b);
}

static void e80_dump(uint32_t now, uint32_t m)   /* Err != 0 >= 1 s: JEDNOU za zapnuti (pres fio_ok; vypinac = e80_off); 1 otevreni souboru, zapis po <= 640 B */
{
    e80_dumped = 1;
    e80_session();
    if (e80_s < 0) return;
    char fn[32]; e80_fn(fn, sizeof(fn), e80_s);
    int b;
    if (e80_st == 2 || e80_st == 3) {   /* aktualni cyklus jako PV1 ERR (i do BOOTFIX) */
        if (e80_st == 2) e80_fill_free(&e80_c);
        e80_fill_ret(&e80_c, now);
        b = e80_pv1(&e80_c, e80_st == 2 ? "ERR VE FOTO" : "ERR PO NAVRATU");
        e80_app("ML/LOGS/BOOTFIX.TXT", e80_l, b);
    }
    e80_f = FIO_CreateFileOrAppend(fn); if (!e80_f) return;
    if (e80_st == 2 || e80_st == 3) e80_put(e80_pv1(&e80_c, e80_st == 2 ? "ERR VE FOTO" : "ERR PO NAVRATU"));
    b = snprintf(e80_l, sizeof(e80_l), "E80 ERR t=%d | Err mem %d (%x) prop %x t %d | cyklus #%d stav %d | lv %d movie %d typ %d pauza %d uil %x gui %d menu %d | paka %d T %d | AllocateMemory %d\n",
                 (int)now, (int)m, (unsigned)m, (unsigned)e80_errv, (int)e80_errt, (int)e80_c.k, e80_st, lv ? 1 : 0, is_movie_mode() ? 1 : 0, shooting_type, LV_PAUSED ? 1 : 0,
                 (unsigned)icu_uilock, gui_state, gui_menu_shown() ? 1 : 0, &mlvl_e80_gate ? (int)mlvl_e80_gate : -1, &mlvl_e80_tms ? (int)mlvl_e80_tms : -1,
                 (int)GetFreeMemForAllocateMemory());   /* 17 konverzi = 17 argumentu */
    b = e80_put(b);
    b += snprintf(e80_l + b, sizeof(e80_l) - b, "E80 mlv_lite e80");
    for (int i = 0; i < 18; i++) b += snprintf(e80_l + b, sizeof(e80_l) - b, " %x", (unsigned)E80(i));
    b += snprintf(e80_l + b, sizeof(e80_l) - b, " | mem");
    for (int i = 0; i < 11; i++) b += snprintf(e80_l + b, sizeof(e80_l) - b, " %d", &mlvl_mem[0] ? (int)mlvl_mem[i] : -1);
    {   const uint32_t vt = e80_rd(0x26430u), ok = vt > 0x1000u && vt < 0x20000000u && !(vt & 3u);   /* RSV1: VramStage this (ROM FF184AE8), +0x58 velikost JPEG, +0x34 posledni suite */
        b += snprintf(e80_l + b, sizeof(e80_l) - b, "\nE80 VRAM this %x JPEG %d B suite %x", (unsigned)vt, ok ? (int)e80_rd(vt + 0x58u) : -1, ok ? (unsigned)e80_rd(vt + 0x34u) : 0u); }
    b += snprintf(e80_l + b, sizeof(e80_l) - b, "\nE80 GUI 26780..267BC");
    for (uint32_t a = 0x26780u; a < 0x267C0u; a += 4u) b += snprintf(e80_l + b, sizeof(e80_l) - b, " %x", (unsigned)e80_rd(a));
    b += snprintf(e80_l + b, sizeof(e80_l) - b, "\n");
    b = e80_put(b);
    vq_dump(now);   /* VQ1 */
    b = snprintf(e80_l, sizeof(e80_l), "E80 PROP kruh (vsech %d; druh hodnota @ms od Err; T typ L lv_action S prepinac E err U uilock K klavesa MS1 M pamet mlv_lite V VramStage)", (int)e80_rn);
    {   const uint32_t r1 = e80_rn, r0 = r1 > E80_RN ? r1 - E80_RN : 0u;
        for (uint32_t i = r0; i < r1; i++) {
            if (b > (int)sizeof(e80_l) - 40) { e80_l[b++] = '\n'; b = e80_put(b); }
            const e80_ev_t *e = &e80_r[i % E80_RN];
            b += snprintf(e80_l + b, sizeof(e80_l) - b, " %s%x@%d", e80_kn[(e->kv >> 24) < 9u ? (e->kv >> 24) : 0u], (unsigned)(e->kv & 0xFFFFFFu), e80_rel(e->t, now));
        } }
    b += snprintf(e80_l + b, sizeof(e80_l) - b, "\n");
    b = e80_put(b);
    /* Canon DM kruh: nove sloty od startu kitu (za LV/REC Canon obvykle neuklada nic — DEAD END #53; pri Err mozna ano) */
    const uint32_t k = e80_ring(), dm = e80_rd(0x24A70u);
    b = snprintf(e80_l, sizeof(e80_l), "E80 DM dm %x povoleno %d kruh %x seq %d (pri odchodu %d) baseline %d\n",
                 (unsigned)dm, e80_okd(dm) ? (int)e80_rd(dm + 0xCu) : -1, (unsigned)k, (int)e80_seq(), (int)e80_c.dm0, (int)e80_dmb_ok);   /* 6 konverzi = 6 argumentu */
    b = e80_put(b);
    for (uint32_t p = 0; k && e80_dmb_ok && p < 2u; p++) {
        const volatile uint32_t *q = (const volatile uint32_t *)(k + 60u * p);
        const uint32_t cnt = q[4], c6 = q[6], d = c6 - e80_dmb[p];
        b = snprintf(e80_l, sizeof(e80_l), "E80 DM oddil %d platny %d off %x n %d base %d citac %d -> %d (novych %d)\n",
                     (int)p, (int)q[3], (unsigned)q[2], (int)cnt, (int)q[5], (int)e80_dmb[p], (int)c6, (int)d);   /* 8 konverzi = 8 argumentu */
        if (!q[3] || cnt < 16u || cnt > 65536u || q[2] >= 0x1000000u || d == 0u || d > 0x100000u || (p == 1u && vq_dmn)) { b = e80_put(b); continue; }   /* VQ2: oddil 1 vypise vq_dmdump */
        const uint32_t nn = d < 40u ? d : 40u;
        for (uint32_t j = 0; j < nn; j++) {
            if (b > (int)sizeof(e80_l) - 110) b = e80_put(b);
            const uint32_t idx = (c6 - nn + j + q[5]) % cnt;
            const uint8_t *o = (const uint8_t *)(k + q[2] + idx * 0x54u);
            char tb[0x4C]; uint32_t L = 0;
            for (; L < 0x4Bu && o[8u + L]; L++) tb[L] = (o[8u + L] < 32u || o[8u + L] > 126u) ? ' ' : (char)o[8u + L];
            tb[L] = 0;
            b += snprintf(e80_l + b, sizeof(e80_l) - b, "S %d %d %x %s\n", (int)((const uint32_t *)o)[0], (int)p, (unsigned)((const uint32_t *)o)[1], tb);
        }
        b = e80_put(b);
    }
    vq_dmdump(now);   /* VQ2 */
    FIO_CloseFile(e80_f); e80_f = 0;
}

/* MK1 (15.12.): realokace / uvolneni pameti mlv_lite do kruhu s casem udalosti (mlvl_e80) a stavem pri zjisteni.
 * kv: bity 0-1 udalost (1 realloc_buffers = drzi celou shoot, 2 free_buffers), 2 lv, 3 LV_PAUSED, 4-7 gui_state, 8-11 shooting_type,
 * 12-23 ms od hrany movie LV (mlvl_e80[9]) / 10 (FFF = LV nebezi). FX1043 Err70: realloc 0,48 s po startu LV, LV restart o 7 s pozdeji bez free. */
static void e80_mem(uint32_t ev, uint32_t t)
{
    const uint32_t e = E80(9), d = (e && (int32_t)(t - e) >= 0) ? ((t - e) / 10u > 0xFFEu ? 0xFFEu : (t - e) / 10u) : 0xFFFu;
    e80_ev_t *x = &e80_r[e80_rn % E80_RN];
    x->t = t | 1u;
    x->kv = ((uint32_t)EK_MEM << 24) | ev | (lv ? 4u : 0u) | (LV_PAUSED ? 8u : 0u) | (((uint32_t)gui_state & 0xFu) << 4) | (((uint32_t)shooting_type & 0xFu) << 8) | (d << 12);
    e80_rn++;
}

void e80_tick(uint32_t now)   /* rl_task 10×/s (po vypinaci se nevola; i tak kontrola) */
{
    if (e80_off()) return;
    if (!e80_dmb_ok) { const uint32_t k = e80_ring(); if (k) { e80_dmb[0] = e80_rd(k + 24u); e80_dmb[1] = e80_rd(k + 60u + 24u); } e80_dmb_ok = 1; }   /* kruh[6], kruh[6+15] */

    /* Err (MEM GUI nebo PROP) >= 1 s ⇒ blok jednou za zapnuti */
    const uint32_t m = e80_rd(E80_ERRA);
    if ((m && m < 1000u) || e80_errv) { if (!e80_et0) e80_et0 = now | 1u;
        else if (!e80_dumped && (int32_t)(now - e80_et0) >= 1000 && e80_fio && e80_fio()) e80_dump(now, m); }
    else e80_et0 = 0;

    vq_tick(now);   /* VQ1 (i bez mlv_lite; dump >= 1 s po Err vidi stav posledniho tiku) */
    if (!&mlvl_e80[0]) return;   /* bez mlv_lite jen detekce Err */
    {   static uint32_t r1 = 0, f3 = 0;   /* MK1: konec realloc_buffers / free_buffers */
        const uint32_t a = E80(1), f = E80(3);
        if (a != r1) { r1 = a; e80_mem(1u, a); }
        if (f != f3) { f3 = f; e80_mem(2u, f); } }
    const int mv = is_movie_mode() ? 1 : 0, quiet = (int32_t)(now - e80_tq) >= 1500;
    if (e80_st == 1 && mv && lv && !LV_PAUSED) { e80_s_fr = E80(11); e80_s_ra = E80(4); e80_s_h = E80(8); e80_s_rw = E80(14); e80_s_r0 = e80_rn; }
    switch (e80_st) {
    case 0: e80_st = mv ? 1 : 5; break;
    case 5: if (mv) e80_st = 1; break;
    case 1:
        if (!mv) {   /* odchod video -> foto: novy cyklus */
            memset(&e80_c, 0, sizeof(e80_c));
            e80_c.k = e80_k; e80_c.tl = e80_lastt(EK_SEL, e80_rn > 24u ? e80_rn - 24u : 0u);   /* i kdyz mezitim prisly udalosti UILOCK uvolneni */ if (!e80_c.tl) e80_c.tl = now | 1u;
            e80_c.r0 = e80_s_r0; e80_c.dm0 = e80_seq(); e80_c.s = 0xFFFFFFFFu;
            e80_c.n0_fr = e80_s_fr; e80_c.n0_ra = e80_s_ra; e80_c.n0_h = e80_s_h; e80_c.n0_rw = e80_s_rw;
            e80_st = 2;
        }
        break;
    case 2:
        if (!e80_c.armt && quiet) {   /* klid ve foto poloze: sezeni, rameno, paka */
            e80_fill_free(&e80_c);
            e80_session();
            e80_c.s = (uint32_t)e80_s; e80_c.arm = e80_s >= 0 ? (uint32_t)e80_arm(e80_c.k) : 0u; e80_c.armt = now | 1u;   /* bez sezeni (log vypnut) jen A */
            e80_lever(e80_c.arm ? e80_bmask : 0);
        }
        if (mv) {   /* navrat foto -> video */
            if (!e80_c.armt) { e80_fill_free(&e80_c); e80_c.arm = 0; e80_lever(0); }   /* navrat driv nez klid: rameno A (paka 0) */
            e80_c.tr = e80_lastt(EK_SEL, e80_c.r0); if (!e80_c.tr || (int32_t)(e80_c.tr - e80_c.tl) <= 0) e80_c.tr = now | 1u;
            e80_st = 3;
        }
        break;
    case 3: {
        const int fin = (&mlvl_e80_tms ? (int)mlvl_e80_tms : 1500) + 3000, done = (int)(E80(4) - e80_c.n0_ra) > 0 && (int32_t)(E80(1) - E80(0)) >= 0;
        const int32_t dt = (int32_t)(now - e80_c.tr);
        if (!mv || (dt >= (fin > 5000 ? fin : 5000) && done) || dt >= 12000) {
            e80_c.early = !mv ? 1u : 0u;
            e80_fill_ret(&e80_c, now);
            e80_q[e80_qn % E80_QN] = e80_c; e80_qn++;
            e80_k++;
            e80_lever((e80_arm(e80_k) && (e80_bmask & 2)) ? 2 : 0);   /* mimo cyklus 0; H2 se predzbroji pred odchodem */
            e80_st = 1;   /* !mv ⇒ dalsi tik zalozi novy cyklus */
        }
        } break;
    }
    e80_write_q(now);
}
