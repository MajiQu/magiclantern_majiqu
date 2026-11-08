/* cscan_core.c — jadro „Clip scan (CF)“ (CS1, FX557, 08.11.2026). Vklada ho lvtest.c (#include) a PC test tools/cscan_host_test.c (stejny kod).
 *
 * Proc: T2 All 08.11. [M] krok 83 — M08-1744.MLV (1x3 5.7K 8 b) 1 opakovany snimek (cislo +1, stejna velikost VIDF, stejny FNV 64 B ze stredu dat),
 * ale bez cisla snimku, casu a rozsahu shody. User 08.11.: „postav ten build, muzeme ho pouzit i v budoucnu; rychlejsi jeden krok navic na kamere
 * nez vyndavat kartu a presouvat“.
 *
 * Co: jeden MLV soubor (CF cast) po blocich bez prehravani. RAWI = rozmer, bpp, cerna, bila (bila 2250 = 8 b analog). VIDF = cislo, timestamp
 * (us od startu klipu, dolnich 32 b), velikost dat, FNV 64 B ze stredu dat (PRESNE jako T2 KONTROLA ⇒ musi najit totez). Kandidat = stejna velikost
 * + stejny vzorek s predchozim (d1: cislo +1) nebo predpredchozim (d2: cislo +2 — dvojity buffer mlv_lite by pri neprepsanem bufferu dal snimek
 * o 2 zpet). Kandidat ⇒ CELA data obou snimku po CS_BUF (shodnych bloku, rozdilnych slov, 1. rozdilny bajt) + kontrola metody: tymz zpusobem
 * bezny par (snimek pred A vs A) — musi se lisit, jinak je porovnani k nicemu. dt sousednich cisel: median, min, max, mimo 0,8–1,25× medianu.
 *
 * Rozhrani od vkladajiciho souboru: cs_ok() (smi se dal cist), cs_rd(f, off, dst, n) (seek + read, 1 = OK), cs_yield(), cs_app(fmt, …) (radek logu),
 * buffery cs_a, cs_b (CS_BUF, DMA-bezpecne) a cs_fr (CS_FMAX). ML snprintf: jen %d %x %s, pocet konverzi = pocet argumentu. */

#define CS_BUF   32768u   /* blok cteni celych dat (2 buffery) */
#define CS_FMAX  2048u    /* snimku klipu v pameti; delsi klip ⇒ dt mimo / kontrola jen v prvnich 2048 (60 s klip CF ≈ 1150) */
#define CS_CAND  6u       /* kandidatu na klip s celym porovnanim (pocitaji se vsechny) */
#define CS_BLK   20000u   /* pojistka retezu bloku */

typedef struct { uint32_t fn, ts, off, sz; } cs_fr_t;                 /* cislo, timestamp us, offset dat v souboru, velikost dat */
typedef struct { cs_fr_t a, b; uint32_t d; int32_t ia; } cs_cand_t;   /* b opakuje a (d = b.fn − a.fn); ia = index a v cs_fr (−1 = mimo) */
typedef struct { uint32_t nb, eq, dw; int32_t first; } cs_cmp_t;       /* bloku, shodnych bloku, rozdilnych slov, 1. rozdilny bajt (−1 zadny, −2 chyba cteni) */
typedef struct { uint32_t clips, frames, d1, d2, dclips, dtclips, err; } cs_tot_t;

static uint8_t *cs_a = 0, *cs_b = 0;
static cs_fr_t *cs_fr = 0;
static uint16_t cs_dth[256];   /* dt po 0,5 ms pro median (255 = >= 127,5 ms) */
static cs_tot_t cs_t;
static char cs_bad[160];       /* jmena klipu s opakovanim (do souhrnu) */

static uint32_t cs_fnv(const uint32_t *w, int n)   /* = T2 KONTROLA (FNV-1a po 32b slovech) */
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ w[i]) * 16777619u;
    return h;
}

static void cs_cmp(void *f, uint32_t oa, uint32_t ob, uint32_t sz, cs_cmp_t *r)   /* cela data dvou snimku po CS_BUF */
{
    r->nb = r->eq = r->dw = 0; r->first = -1;
    for (uint32_t p = 0; p < sz; p += CS_BUF) {
        const uint32_t n = sz - p < CS_BUF ? sz - p : CS_BUF, nw = n / 4u;
        if (!cs_rd(f, oa + p, cs_a, n) || !cs_rd(f, ob + p, cs_b, n)) { r->first = -2; return; }
        const uint32_t *x = (const uint32_t *)cs_a, *y = (const uint32_t *)cs_b;
        uint32_t d = 0, i0 = 0;
        for (uint32_t i = 0; i < nw; i++) if (x[i] != y[i]) { if (!d) i0 = i * 4u; d++; }
        for (uint32_t i = nw * 4u; i < n; i++) if (cs_a[i] != cs_b[i]) { if (!d) i0 = i; d++; }
        r->nb++;
        if (!d) r->eq++;
        else { r->dw += d; if (r->first < 0) r->first = (int32_t)(p + i0); }
        cs_yield();
    }
}

static int32_t cs_dt_at(int32_t i, uint32_t nst)   /* dt snimku i k predchozimu v cs_fr, −1 = neni soused */
{
    if (i <= 0 || (uint32_t)i >= nst || cs_fr[i].fn != cs_fr[i - 1].fn + 1u) return -1;
    return (int32_t)(cs_fr[i].ts - cs_fr[i - 1].ts);
}

/* jeden klip (soubor uz otevreny); vraci 0 = cely, 1 = zastaveno (cs_ok), 2 = vadny blok, 3 = pojistka retezu */
static int cs_clip(void *f, const char *name)
{
    uint32_t off = 0, blk = 0, nv = 0, fnmin = 0xFFFFFFFFu, fnmax = 0, szmin = 0, szmax = 0, nd1 = 0, nd2 = 0, nc = 0, dtn = 0, dtmin = 0, dtmax = 0;
    uint32_t W = 0, H = 0, bpp = 0, blv = 0, wlv = 0, h1 = 0, h2 = 0;
    int err = 0, n1 = 0, n2 = 0; int32_t i1 = -1, i2 = -1;
    cs_fr_t p1, p2;
    static cs_cand_t cand[CS_CAND];
    memset(&p1, 0, sizeof(p1)); memset(&p2, 0, sizeof(p2));
    memset(cs_dth, 0, sizeof(cs_dth));
    for (;;) {
        if (!cs_rd(f, off, cs_a, 32)) break;   /* konec souboru / stop */
        const uint32_t bs = *(const uint32_t *)(cs_a + 4);
        if (bs < 16u || bs > 0x4000000u) { err = 2; break; }
        if (!memcmp(cs_a, "RAWI", 4)) {
            if (bs >= 56u && cs_rd(f, off, cs_a, 56)) {
                W = *(const uint16_t *)(cs_a + 16); H = *(const uint16_t *)(cs_a + 18);
                bpp = *(const uint32_t *)(cs_a + 44); blv = *(const uint32_t *)(cs_a + 48); wlv = *(const uint32_t *)(cs_a + 52);
            }
        } else if (!memcmp(cs_a, "VIDF", 4)) {
            cs_fr_t c;
            const uint32_t fs = *(const uint32_t *)(cs_a + 28);
            c.fn = *(const uint32_t *)(cs_a + 16); c.ts = *(const uint32_t *)(cs_a + 8);
            c.sz = bs >= 32u + fs ? bs - 32u - fs : 0u; c.off = off + 32u + fs;
            uint32_t hm = 0;
            if (c.sz >= 4096u && cs_rd(f, c.off + ((c.sz / 2u) & ~63u), cs_a, 64)) hm = cs_fnv((const uint32_t *)cs_a, 16);
            const int32_t ic = nv < CS_FMAX ? (int32_t)nv : -1;
            if (ic >= 0) cs_fr[ic] = c;
            if (!nv || c.sz < szmin) szmin = c.sz;
            if (c.sz > szmax) szmax = c.sz;
            if (c.fn < fnmin) fnmin = c.fn;
            if (c.fn > fnmax) fnmax = c.fn;
            if (n1 && c.fn == p1.fn + 1u) {
                const uint32_t dt = c.ts - p1.ts;
                if (!dtn || dt < dtmin) dtmin = dt;
                if (dt > dtmax) dtmax = dt;
                dtn++; cs_dth[dt / 500u < 255u ? dt / 500u : 255u]++;
            }
            if (n1 && hm && c.fn == p1.fn + 1u && c.sz == p1.sz && hm == h1) {
                if (nc < CS_CAND) { cand[nc].a = p1; cand[nc].b = c; cand[nc].d = 1; cand[nc].ia = i1; nc++; }
                nd1++;
            }
            if (n2 && hm && c.fn == p2.fn + 2u && c.sz == p2.sz && hm == h2) {
                if (nc < CS_CAND) { cand[nc].a = p2; cand[nc].b = c; cand[nc].d = 2; cand[nc].ia = i2; nc++; }
                nd2++;
            }
            p2 = p1; h2 = h1; i2 = i1; n2 = n1;
            p1 = c; h1 = hm; i1 = ic; n1 = 1;
            nv++;
        }
        off += bs;
        if (++blk >= CS_BLK) { err = 3; break; }
        if (!(blk & 31u)) cs_yield();
    }
    if (!err && !cs_ok()) err = 1;
    /* median dt z histogramu, pak dt mimo 0,8–1,25× (jen snimky v cs_fr) */
    uint32_t med = 0;
    { uint32_t s = 0; for (int b = 0; b < 256; b++) { s += cs_dth[b]; if (dtn && s * 2u >= dtn) { med = (uint32_t)b * 500u + 250u; break; } } }
    const uint32_t nst = nv < CS_FMAX ? nv : CS_FMAX;
    uint32_t nout = 0, ofn[3], odt[3];
    for (uint32_t i = 1; i < nst && med; i++) {
        const int32_t dt = cs_dt_at((int32_t)i, nst);
        if (dt < 0) continue;
        if ((uint32_t)dt * 5u < med * 4u || (uint32_t)dt * 4u > med * 5u) { if (nout < 3u) { ofn[nout] = cs_fr[i].fn; odt[nout] = (uint32_t)dt; } nout++; }
    }
    cs_app("%s %dx%d bpp %d cerna %d bila %d | VIDF %d cisla %d..%d | %d..%d B | dt med %d us, %d..%d (paru %d, mimo 0.8-1.25x %d) | opak. d1 %d d2 %d%s\n",
           name, (int)W, (int)H, (int)bpp, (int)blv, (int)wlv, (int)nv, nv ? (int)fnmin : 0, (int)fnmax, (int)szmin, (int)szmax,
           (int)med, (int)dtmin, (int)dtmax, (int)dtn, (int)nout, (int)nd1, (int)nd2,
           err == 1 ? " | ZASTAVENO" : err == 2 ? " | VADNY BLOK" : err == 3 ? " | POJISTKA RETEZU" : "");
    for (uint32_t k = 0; k < nout && k < 3u; k++) cs_app("   dt mimo: snimek %d dt %d us\n", (int)ofn[k], (int)odt[k]);
    for (uint32_t k = 0; k < nc && cs_ok(); k++) {
        const cs_cand_t *q = &cand[k];
        const int32_t ib = q->ia >= 0 ? q->ia + (int32_t)q->d : -1;
        const int32_t dpre = q->ia >= 0 ? cs_dt_at(q->ia, nst) : -1, dpost = ib >= 0 ? cs_dt_at(ib + 1, nst) : -1;
        cs_cmp_t r, rc; r.first = rc.first = -3; rc.nb = rc.eq = rc.dw = 0;
        cs_cmp(f, q->a.off, q->b.off, q->b.sz, &r);
        int32_t cfn = -1;
        if (q->ia > 0 && cs_ok()) {   /* kontrola metody: snimek pred A vs A (bezny par) */
            const cs_fr_t *pa = &cs_fr[q->ia - 1];
            cfn = (int32_t)pa->fn;
            cs_cmp(f, pa->off, q->a.off, pa->sz < q->a.sz ? pa->sz : q->a.sz, &rc);
        }
        cs_app("   OPAKOVANY d%d: snimek %d = snimek %d | %d B | dt %d us (pred %d, po %d) | cela data: shodnych bloku %d z %d (32 kB), rozdilnych slov %d, 1. rozdil %d B%s\n",
               (int)q->d, (int)q->b.fn, (int)q->a.fn, (int)q->b.sz, (int)(q->b.ts - q->a.ts), (int)dpre, (int)dpost, (int)r.eq, (int)r.nb, (int)r.dw, (int)r.first,
               r.first == -2 ? " (CHYBA CTENI)" : r.first == -1 ? " ⇒ BITOVE SHODNE" : " ⇒ LISI SE");
        if (cfn >= 0)
            cs_app("      kontrola metody (snimek %d vs %d, bezny par): shodnych bloku %d z %d, rozdilnych slov %d ⇒ %s\n",
                   (int)cfn, (int)q->a.fn, (int)rc.eq, (int)rc.nb, (int)rc.dw, rc.first == -2 ? "CHYBA CTENI" : rc.eq < rc.nb ? "OK (lisi se)" : "METODA NEROZLISI");
    }
    if (nc < nd1 + nd2) cs_app("   (dalsich %d kandidatu bez celeho porovnani)\n", (int)(nd1 + nd2 - nc));
    cs_t.clips++; cs_t.frames += nv; cs_t.d1 += nd1; cs_t.d2 += nd2; if (nout) cs_t.dtclips++; if (err >= 2) cs_t.err++;
    if (nd1 + nd2) {
        cs_t.dclips++;
        const int l = (int)strlen(cs_bad);
        if (l + 14 < (int)sizeof(cs_bad)) snprintf(cs_bad + l, sizeof(cs_bad) - l, "%s%s", l ? " " : "", name);
    }
    return err;
}
