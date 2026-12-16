/* cscan_core.c — jadro „Clip scan (CF)“ (CS1 FX557, CS2 FX558; 08.11.2026). Vklada ho lvtest.c (#include) a PC test tools/cscan_host_test.c (stejny kod).
 *
 * Proc: T2 All 08.11. [M] krok 83 — M08-1744.MLV (1x3 5.7K 8 b) „1 opakovany snimek“ (cislo +1, stejna velikost VIDF, stejny FNV 64 B ze stredu dat).
 * 08.11.: „postav ten build, muzeme ho pouzit i v budoucnu; rychlejsi jeden krok navic na kamere nez vyndavat kartu“.
 * CS1 [M FX557]: byl to FALESNY POPLACH detektoru — snimek 6 vs 5 stejna velikost (nejmensi zarovnana 2 950 592 B) a stejnych 64 B uprostred, ale cela
 * data shodnych bloku 0 z 91, rozdilnych slov 676 656 z 737 648; i bezny par 4 vs 5 ma ~8 % slov shodnych na stejnych pozicich (plocha mista tmave 8 b
 * sceny = stejny vzor LJ92) ⇒ 1 okno nestaci. CS2: T2 potvrzuje kandidata 8 okny (cs_win8, ploche okno se nepocita); tady se pocita jen bitova shoda.
 *
 * Co: jeden MLV soubor (CF cast) po blocich bez prehravani. RAWI = rozmer, bpp, cerna, bila (2250 = 8 b analog). VIDF = cislo, timestamp
 * (us od startu klipu, dolnich 32 b), velikost dat, FNV 64 B ze stredu dat (jako T2 KONTROLA). Kandidat = stejna velikost + stejny vzorek s predchozim
 * (d1: cislo +1) nebo predpredchozim (d2: cislo +2 — dvojity buffer mlv_lite by pri neprepsanem bufferu dal snimek o 2 zpet). Kandidat ⇒ CELA data
 * obou snimku po CS_BUF (shodnych bloku, rozdilnych slov, 1. rozdilny bajt; shodny zacatek >= 10 % = castecne stara data) + co by rekla T2 (cs_win8) + kontrola metody.
 * CS2 hloubkove (jeden vybrany klip): CELA data VSECH sousednich paru ⇒ bitove shodne, nejpodobnejsi par, pary s < 50 % rozdilnych slov (castecne stara data).
 *
 * Rozhrani od vkladajiciho souboru: cs_ok() (smi se dal cist), cs_rd(f, off, dst, n) (seek + read, 1 = OK), cs_yield(), cs_prog(k, n) (prubeh
 * hloubkoveho porovnani), cs_app(fmt, …) (radek logu), buffery cs_a, cs_b (CS_BUF, DMA-bezpecne) a cs_fr (CS_FMAX).
 * ML snprintf: jen %d %x %s, zadne procento, pocet konverzi = pocet argumentu. */

#define CS_BUF   131072u  /* blok cteni celych dat (2 buffery); CS1 [M]: ~3 ms na cteni ⇒ vetsi blok = mene cteni */
#define CS_FMAX  2048u    /* snimku klipu v pameti; delsi klip ⇒ dt mimo / hloubkove jen prvnich 2048 (60 s klip CF ≈ 1150) */
#define CS_CAND  6u       /* kandidatu na klip s celym porovnanim (pocitaji se vsechny) */
#define CS_BLK   20000u   /* pojistka retezu bloku */
#define CS_SIM   500u     /* hloubkove: par s rozdilnymi slovy pod 500 promile = podobny (vypsat) */

typedef struct { uint32_t fn, ts; uint64_t off; uint32_t sz; } cs_fr_t;   /* cislo, timestamp us, offset dat v souboru (64 b — UK16: klip > 4 GiB), velikost dat */
typedef struct { cs_fr_t a, b; uint32_t d; int32_t ia; } cs_cand_t;   /* b opakuje a (d = b.fn − a.fn); ia = index a v cs_fr (−1 = mimo) */
typedef struct { uint32_t nb, eq, dw; int32_t first; } cs_cmp_t;       /* bloku, shodnych bloku, rozdilnych slov, 1. rozdilny bajt (−1 zadny, −2 chyba cteni) */
typedef struct { uint32_t clips, frames, cand, d1, d2, part, refut, dclips, dtclips, err, pairs, psame, psim; } cs_tot_t;
typedef int (*cs_rdfn_t)(void *f, uint32_t off, void *dst, uint32_t n);   /* jen cs_win8: offsety relativne k zakladu volajiciho (2 sousedni snimky < 4 GiB od sebe) */

static uint8_t *cs_a = 0, *cs_b = 0;
static cs_fr_t *cs_fr = 0;
static uint16_t cs_dth[256];   /* dt po 0,5 ms pro median (255 = >= 127,5 ms) */
static cs_tot_t cs_t;
static char cs_bad[160];       /* jmena klipu s bitove opakovanym snimkem (do souhrnu) */
static uint8_t cs_w1[64] __attribute__((aligned(64))), cs_w2[64] __attribute__((aligned(64)));   /* okna cs_win8 (male cteni, kesovana pamet OK) */

static uint32_t cs_fnv(const uint32_t *w, int n)   /* = T2 KONTROLA (FNV-1a po 32b slovech) */
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) h = (h ^ w[i]) * 16777619u;
    return h;
}

static int cs_flat64(const uint8_t *w)   /* okno = opakujici se vzor s periodou <= 16 B (beh stejneho kodu LJ92 = ploche misto obrazu) */
{
    for (int p = 1; p <= 16; p++) { int k = p; while (k < 64 && w[k] == w[k - p]) k++; if (k == 64) return 1; }
    return 0;
}

/* CS2: potvrzeni kandidata pro T2 — 8 oken po 64 B ve stredech osmin dat (1/16, 3/16 … 15/16; stred dat, ktery uz kandidata vybral, mezi nimi neni).
 * Vraci pocet shodnych oken (−1 = chyba cteni), *inf = z nich neplochych. Neploche shodne okno na stejnem offsetu = stejny obsah az sem (LJ92 je proud bitu,
 * jina data pred nim posunou zarovnani) ⇒ inf >= 2: 8 z 8 = opakovany snimek, mene = castecne stara data (vada); inf < 2 = vyvracen (jen plocha mista). */
static int cs_win8(void *f, cs_rdfn_t rd, uint32_t oa, uint32_t ob, uint32_t sz, int *inf)
{
    int eq = 0; *inf = 0;
    for (uint32_t q = 0; q < 8u; q++) {
        const uint32_t o = ((sz / 16u) * (2u * q + 1u)) & ~63u;
        if (o + 64u > sz || !rd(f, oa + o, cs_w1, 64) || !rd(f, ob + o, cs_w2, 64)) return -1;
        if (!memcmp(cs_w1, cs_w2, 64)) { eq++; if (!cs_flat64(cs_w1)) (*inf)++; }
    }
    return eq;
}

static void cs_cmp(void *f, uint64_t oa, uint64_t ob, uint32_t sz, cs_cmp_t *r)   /* cela data dvou snimku po CS_BUF */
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

static uint64_t cs_rdbase = 0;   /* UK16: zaklad pro cs_win8 (32 b okna relativne k snimku A) — jako chk_rdbase v T2 KONTROLE (FX643) */
static int cs_rd_cb(void *f, uint32_t off, void *dst, uint32_t n) { return cs_rd(f, cs_rdbase + off, dst, n); }

/* jeden klip (soubor uz otevreny); deep = vsechny sousedni pary cele; vraci 0 = cely, 1 = zastaveno (cs_ok), 2 = vadny blok, 3 = pojistka retezu */
/* CS3 (FX1060, 16.12.2026): spodni radky NEKOMPRIMOVANEHO klipu (Data format 14-bit; velikost dat = W × H × bpp / 8). FX1059 [M]: v 5.7K konci proud RAW
 * ~10 r. pred koncem ch4 (HEAD3 0x94A < 6804 0x962) ⇒ jsou spodni radky v ZAZNAMU stary obsah? Za snimek otisk (FNV) kazdeho z CS3_R spodnich radku
 * a CS3_R kontrolnich (r. H-64..H-49, vzdy zapsane) ⇒ shoda se STEJNYM radkem nekterého z CS3_K predchozich snimku = radek v tomto snimku nezapsan
 * (sum ISO meni kazdy zapsany radek). Souvisle od posledniho radku, odstup (cislo snimku) nejnovejsi shody posledniho radku. Kontrolni radky se shodovat
 * nesmeji (jinak scena / metoda). Ploche radky (prvnich 64 slov stejnych: cerna / saturace) se nehodnoti. Komprimovany klip (LJ92) ⇒ jen poznamka. */
#define CS3_R 16u
#define CS3_K 40u
#define CS3_H(k) ((uint32_t *)cs_b + (k) * (2u * CS3_R + 1u))   /* ring otisku v cs_b (5 kB; cs_b pouziva jen cs_cmp az PO pruchodu klipem); [2·CS3_R] = cislo snimku */
static uint32_t cs3_n, cs3_fr, cs3_hit, cs3_ssum, cs3_smin, cs3_smax, cs3_ctl, cs3_flat, cs3_err, cs3_cmp, cs3_lag[CS3_K + 1u];
static void cs3_reset(void) { cs3_n = cs3_fr = cs3_hit = cs3_ssum = cs3_smin = cs3_smax = cs3_ctl = cs3_flat = cs3_err = cs3_cmp = 0; memset(cs3_lag, 0, sizeof(cs3_lag)); }
static int cs3_unc(uint32_t sz, uint32_t W, uint32_t H, uint32_t bpp)   /* nekomprimovany = data presne W × H × bpp / 8 (+ zarovnani < 64 kB) */
{
    const uint64_t n = (uint64_t)W * H * bpp / 8u;
    return W && H && bpp && (uint64_t)sz >= n && (uint64_t)sz < n + 65536u;
}
static void cs3_frame(void *f, const cs_fr_t *c, uint32_t W, uint32_t H, uint32_t bpp)
{
    const uint32_t P = W * bpp / 8u, nw = P / 4u;
    uint32_t h[2u * CS3_R];
    if (!P || (P & 3u) || H < 64u || CS3_R * P > CS_BUF || !cs_b) { cs3_err++; return; }
    for (uint32_t part = 0; part < 2u; part++) {   /* 0 = spodek r. H-16..H-1, 1 = kontrola r. H-64..H-49 */
        const uint32_t r0 = part ? H - 64u : H - CS3_R;
        if (!cs_rd(f, c->off + (uint64_t)r0 * P, cs_a, CS3_R * P)) { cs3_err++; return; }
        for (uint32_t j = 0; j < CS3_R; j++) {
            const uint32_t *w = (const uint32_t *)(cs_a + j * P);
            uint32_t fl = 1u;
            for (uint32_t i = 1; i < nw && i < 64u; i++) if (w[i] != w[0]) { fl = 0; break; }
            h[part * CS3_R + j] = fl ? 0u : (cs_fnv(w, (int)nw) | 1u);   /* 0 = plochy (nehodnotit) */
            if (fl) cs3_flat++;
        }
    }
    const uint32_t nk = cs3_n < CS3_K ? cs3_n : CS3_K;
    uint32_t sn = 0, lag = 0;
    for (int j = (int)CS3_R - 1; j >= 0; j--) {   /* souvisle od posledniho radku */
        uint32_t m = 0, best = 0;
        if (h[j]) for (uint32_t k = 0; k < nk; k++) if (CS3_H(k)[j] == h[j]) { if (!m || CS3_H(k)[2u * CS3_R] > best) best = CS3_H(k)[2u * CS3_R]; m = 1u; }
        if (!m) break;
        if (j == (int)CS3_R - 1) { const uint32_t d = c->fn - best; lag = d < CS3_K ? d : CS3_K; }
        sn++;
    }
    for (uint32_t j = CS3_R; j < 2u * CS3_R; j++) if (h[j]) for (uint32_t k = 0; k < nk; k++) if (CS3_H(k)[j] == h[j]) { cs3_ctl++; break; }
    if (sn) { cs3_hit++; cs3_lag[lag]++; }
    if (!cs3_fr || sn < cs3_smin) cs3_smin = sn;
    if (sn > cs3_smax) cs3_smax = sn;
    cs3_fr++; cs3_ssum += sn;
    const uint32_t sl = cs3_n % CS3_K;
    memcpy(CS3_H(sl), h, sizeof(h)); CS3_H(sl)[2u * CS3_R] = c->fn; cs3_n++;
}
static void cs3_log(void)
{
    if (!cs3_fr && !cs3_err) { if (cs3_cmp) cs_app("   CS3 spodek: klip komprimovany (lossless, %d sn.) - spodek jen u Data format 14-bit\n", (int)cs3_cmp); return; }
    uint32_t lb = 0;
    for (uint32_t k = 1; k <= CS3_K; k++) if (cs3_lag[k] > cs3_lag[lb]) lb = k;
    cs_app("   CS3 spodek (nekomprimovany, posl. %d r. vs tytez r. az %d sn. zpet): snimku %d | posl. r. stary %d (souvisle od konce r. min %d, prum %d, max %d) | odstup nejcastejsi %d (%d x) | kontrolni r. H-64..H-49 shod %d | plochych r. %d, chyb %d ⇒ %s\n",
           (int)CS3_R, (int)CS3_K, (int)cs3_fr, (int)cs3_hit, (int)cs3_smin, cs3_fr ? (int)(cs3_ssum / cs3_fr) : 0, (int)cs3_smax, (int)lb, (int)cs3_lag[lb],
           (int)cs3_ctl, (int)cs3_flat, (int)cs3_err,
           !cs3_fr ? "nic nehodnoceno" : cs3_ctl ? "NEPLATNE (shoda i v kontrolnich r. = scena / metoda)" : cs3_hit * 2u > cs3_fr ? "SPODEK SE NEZAPISUJE (stary obsah)" : cs3_hit ? "obcas stary spodek" : "spodek cerstvy");   /* 13 konverzi = 13 argumentu */
}
static int cs_clip(void *f, const char *name, int deep)
{
    uint64_t off = 0;   /* UK16: 64 b — uint32 pretekl na 4 GiB (stejna vada jako T2 KONTROLA pred FX643: „vadny blok“ presne na 2^32) */
    uint32_t nnull = 0, blk = 0, nv = 0, fnmin = 0xFFFFFFFFu, fnmax = 0, szmin = 0, szmax = 0, nd1 = 0, nd2 = 0, nc = 0, dtn = 0, dtmin = 0, dtmax = 0;
    uint32_t W = 0, H = 0, bpp = 0, blv = 0, wlv = 0, h1 = 0, h2 = 0, conf1 = 0, conf2 = 0, cpart = 0, refut = 0;
    int err = 0, n1 = 0, n2 = 0; int32_t i1 = -1, i2 = -1;
    cs_fr_t p1, p2;
    static cs_cand_t cand[CS_CAND];
    memset(&p1, 0, sizeof(p1)); memset(&p2, 0, sizeof(p2));
    memset(cs_dth, 0, sizeof(cs_dth));
    cs3_reset();   /* CS3 */
    for (;;) {
        if (!cs_rd(f, off, cs_a, 32)) break;   /* konec souboru / stop */
        const uint32_t bs = *(const uint32_t *)(cs_a + 4);
        const int isnull = !memcmp(cs_a, "NULL", 4);
        if (isnull) nnull++;
        if (bs < 16u || (bs > 0x4000000u && !isnull)) { err = 2; break; }   /* UK16 (= FX643 KONTROLA): NULL na konci chunku muze byt velky */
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
            if (cs3_unc(c.sz, W, H, bpp)) cs3_frame(f, &c, W, H, bpp); else if (W) cs3_cmp++;   /* CS3 (cte do cs_a az po hm) */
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
    cs_app("%s %dx%d bpp %d cerna %d bila %d | VIDF %d cisla %d..%d | %d..%d B | dt med %d us, %d..%d (paru %d, mimo 0.8-1.25x %d) | kandidati (vzorek) d1 %d d2 %d | precteno %d MiB, NULL %d%s%s\n",
           name, (int)W, (int)H, (int)bpp, (int)blv, (int)wlv, (int)nv, nv ? (int)fnmin : 0, (int)fnmax, (int)szmin, (int)szmax,
           (int)med, (int)dtmin, (int)dtmax, (int)dtn, (int)nout, (int)nd1, (int)nd2, (int)(off >> 20), (int)nnull, off > 0xFFFFFFFFull ? " (> 4 GiB)" : "",
           err == 1 ? " | ZASTAVENO" : err == 2 ? " | VADNY BLOK" : err == 3 ? " | POJISTKA RETEZU" : "");
    for (uint32_t k = 0; k < nout && k < 3u; k++) cs_app("   dt mimo: snimek %d dt %d us\n", (int)ofn[k], (int)odt[k]);
    cs3_log();   /* CS3 */
    for (uint32_t k = 0; k < nc && cs_ok(); k++) {
        const cs_cand_t *q = &cand[k];
        const int32_t ib = q->ia >= 0 ? q->ia + (int32_t)q->d : -1;
        const int32_t dpre = q->ia >= 0 ? cs_dt_at(q->ia, nst) : -1, dpost = ib >= 0 ? cs_dt_at(ib + 1, nst) : -1;
        cs_cmp_t r, rc; r.first = rc.first = -3; rc.nb = rc.eq = rc.dw = 0;
        int inf = 0; cs_rdbase = q->a.off; const int w8 = cs_win8(f, cs_rd_cb, 0u, (uint32_t)(q->b.off - q->a.off), q->b.sz, &inf); cs_rdbase = 0;   /* UK16: relativne */
        cs_cmp(f, q->a.off, q->b.off, q->b.sz, &r);
        const int same = r.first == -1 && r.nb > 0, part = !same && r.first >= 0 && (uint32_t)r.first >= q->b.sz / 10u;   /* part: shodny zacatek >= 10 % dat */
        if (same) { if (q->d == 1u) conf1++; else conf2++; } else if (part) cpart++; else if (r.first >= 0) refut++;
        const char *t2v = w8 < 0 ? "chyba cteni" : inf >= 2 ? (w8 == 8 ? "OPAKOVANY" : "CASTECNE") : "vyvracen";
        int32_t cfn = -1;
        if (q->ia > 0 && cs_ok()) {   /* kontrola metody: snimek pred A vs A (bezny par) */
            const cs_fr_t *pa = &cs_fr[q->ia - 1];
            cfn = (int32_t)pa->fn;
            cs_cmp(f, pa->off, q->a.off, pa->sz < q->a.sz ? pa->sz : q->a.sz, &rc);
        }
        cs_app("   KANDIDAT d%d: snimek %d vs %d | %d B | dt %d us (pred %d, po %d) | cela data: shodnych bloku %d z %d (%d kB), rozdilnych slov %d z %d, 1. rozdil %d B | T2 okna 8x64 B: shodnych %d, neplochych %d (T2: %s) ⇒ %s\n",
               (int)q->d, (int)q->b.fn, (int)q->a.fn, (int)q->b.sz, (int)(q->b.ts - q->a.ts), (int)dpre, (int)dpost, (int)r.eq, (int)r.nb, (int)(CS_BUF / 1024u),
               (int)r.dw, (int)(q->b.sz / 4u), (int)r.first, w8, inf, t2v,
               r.first == -2 ? "CHYBA CTENI" : same ? "OPAKOVANY (bitove shodny)" : part ? "CASTECNE OPAKOVANY (shodny zacatek dat)" : "vyvracen (lisi se)");
        if (cfn >= 0)
            cs_app("      kontrola metody (snimek %d vs %d, bezny par): shodnych bloku %d z %d, rozdilnych slov %d ⇒ %s\n",
                   (int)cfn, (int)q->a.fn, (int)rc.eq, (int)rc.nb, (int)rc.dw, rc.first == -2 ? "CHYBA CTENI" : rc.eq < rc.nb ? "OK (lisi se)" : "METODA NEROZLISI");
    }
    if (nc < nd1 + nd2) cs_app("   (dalsich %d kandidatu bez celeho porovnani)\n", (int)(nd1 + nd2 - nc));
    /* CS2 hloubkove: vsechny sousedni pary cele (jen snimky v cs_fr, jen cislo +1) */
    uint32_t pn = 0, psame = 0, psim = 0, bestp = 0xFFFFFFFFu, bfn = 0, sfn[5], spm[5];
    if (deep && !err) {
        uint32_t ntot = 0;
        for (uint32_t i = 1; i < nst; i++) if (cs_fr[i].fn == cs_fr[i - 1].fn + 1u) ntot++;
        for (uint32_t i = 1; i < nst && cs_ok(); i++) {
            const cs_fr_t *a = &cs_fr[i - 1], *b = &cs_fr[i];
            if (b->fn != a->fn + 1u) continue;
            cs_prog((int)pn + 1, (int)ntot);
            cs_cmp_t r; const uint32_t sz = a->sz < b->sz ? a->sz : b->sz;
            cs_cmp(f, a->off, b->off, sz, &r);
            if (r.first == -2) break;
            const uint32_t wk = sz / 4000u;   /* slov na 1 promile (bez 64b deleni — modul nema __aeabi_uldivmod) */
            uint32_t pm = wk ? r.dw / wk : 1000u;   /* rozdilnych slov v promile (chyba zaokrouhleni < 0,1 %) */
            if (pm > 1000u) pm = 1000u;
            pn++;
            if (r.first == -1) psame++;
            if (pm < bestp) { bestp = pm; bfn = b->fn; }
            if (pm < CS_SIM) { if (psim < 5u) { sfn[psim] = b->fn; spm[psim] = pm; } psim++; }
        }
        if (!cs_ok()) err = 1;
        cs_app("   HLOUBKOVE (cela data vsech sousednich paru): paru %d z %d | bitove shodnych %d | pod %d promile rozdilnych slov %d | nejpodobnejsi: snimek %d vs %d, rozdilnych slov %d promile%s\n",
               (int)pn, (int)ntot, (int)psame, (int)CS_SIM, (int)psim, pn ? (int)bfn : -1, pn ? (int)bfn - 1 : -1, pn ? (int)bestp : -1, err == 1 ? " | ZASTAVENO" : "");
        for (uint32_t k = 0; k < psim && k < 5u; k++) cs_app("      podobny par: snimek %d vs %d, rozdilnych slov %d promile\n", (int)sfn[k], (int)sfn[k] - 1, (int)spm[k]);
    }
    if (nd1 + nd2) cs_app("   ⇒ kandidatu %d: bitove opakovanych d1 %d d2 %d, castecne %d, vyvraceno %d\n", (int)(nd1 + nd2), (int)conf1, (int)conf2, (int)cpart, (int)refut);
    cs_t.clips++; cs_t.frames += nv; cs_t.cand += nd1 + nd2; cs_t.d1 += conf1; cs_t.d2 += conf2; cs_t.part += cpart; cs_t.refut += refut;
    cs_t.pairs += pn; cs_t.psame += psame; cs_t.psim += psim;
    if (nout) cs_t.dtclips++;
    if (err >= 2) cs_t.err++;
    if (conf1 + conf2 + cpart + psame) {
        cs_t.dclips++;
        const int l = (int)strlen(cs_bad);
        if (l + 14 < (int)sizeof(cs_bad)) snprintf(cs_bad + l, sizeof(cs_bad) - l, "%s%s", l ? " " : "", name);
    }
    return err;
}
