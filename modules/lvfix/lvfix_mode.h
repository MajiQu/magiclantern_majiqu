/* lvfix_mode.h — DESKRIPTOR REZIMU NAHLEDU (06.10.2026, refaktor krok 1, R8 audit)
 *
 * Vse, cim se FIRE (oprava LV nahledu) lisi podle rezimu, je na JEDNOM miste: novy rezim = novy radek tabulky,
 * ne nove konstanty po souboru. Mereni dava jen par poli (dev_v, h3_off, prahy REC); zbytek se ODVOZUJE
 * stejnymi vztahy, jake ma nativni Canon seznam (overeno mereni B1491–B1527, memory research_2026_10_06_nahled_binningy/R8).
 *
 * Krok 1: jediny rezim (1x3 24p), deskriptor je `static const` a cte se pres konstantni ukazatel LM ⇒ gcc vse slozi
 * na konstanty, strojovy kod hacku REC cesty je bajtove shodny (tools/lvfix_semcmp.sh = 0 rozdilu).
 * Pole jsou uint32_t zamerne: vyrazy zustanou unsigned jako drivejsi konstanty s priponou u. */
#ifndef LVFIX_MODE_H
#define LVFIX_MODE_H

/* Canonuv nativni seznam, ze ktereho FIRE vychazi (klice substituci = nativni hodnoty). Sdileny vsemi X1 rezimy. */
struct lvfix_native {
    uint32_t p84;          /* 08184 = vyska prepro − 1 (0x525 = 1317) */
    uint32_t sslt;         /* SSLT deskriptor +0x1C (1280) */
    uint32_t prev_v;       /* Preview_V developu (1278) */
    uint32_t h4;           /* HEAD4 C0F07150 (0x527 = 08184 + 2) */
    uint32_t dset_lo, dset_hi;   /* pasmo hi16 vystupnich registru developu (0x500..0x510) */
    uint32_t hivt;         /* adresa Canonovy Hiv-V tabulky ch 0x18 */
    uint32_t hivt_rows;    /* jeji pocet radku (1318) */
};

struct lvfix_mode {
    const char *name;
    uint32_t r6804[2];     /* zivy C0F06804 rezimu (2 readouty se stejnou sadou: 2.46 a pomery) */
    uint32_t h3_nat[2];    /* HEAD3 C0F0713C, jak ho pise crop_rec (klic substituce) */
    const struct lvfix_native *nat;
    /* FIRE — MERENE */
    uint32_t dev_v;        /* vyska developu = strop DeadLine (B1511–B1514) */
    uint32_t h3_off;       /* HEAD3 = 08184 + h3_off (B1491–B1492) */
    uint32_t hivt_rows;    /* vlastni Hiv-V tabulka = RAW_V radku */
    /* LCD: vystup = dev_v / dsq_div · dsq_num / dsq_den (te2 +0x34 decimace, +0x40/+0x44 frakce) */
    uint32_t dsq_decim, dsq_div, dsq_num, dsq_den;
    /* zdravi / REC okno (radky ch4 pri STOPu) */
    uint32_t rows_full;    /* develop vyrobil cely snimek (≈ dev_v − 66) */
    uint32_t ch4_max;      /* r ≥ ch4_max ⇒ nesmysl / cizi snimek */
    uint32_t ch4_early;    /* r < ch4_early ⇒ snimek nedojede ⇒ hned abort (PL69) */
    uint32_t ch4_low;      /* r < ch4_low ⇒ RAW moc brzo (MOD42) */
    uint32_t dev_buf;      /* develop buffer A/B (≥ (dev_v + 1) · 3808) */
    uint32_t p84_fix;      /* FX50 F2: 0 = 08184 odvodit (SSLT + 37); jinak pevne 08184 ⇒ HEAD3/HEAD4/STOP a REC okno beze zmeny, Shrek kratsi */
    /* FX62 16:9 (crop_rec ratios 3, fit169): orez developu x0..x0+w (= zaznam RAW x − 154), H frakce hn/hd (w → 720 px), V vn/vd (desqueeze 3:1) ⇒ LCD 720 × dev_v·vn/vd */
    uint32_t c169_x0, c169_w, c169_hn, c169_hd, c169_vn, c169_vd;
    /* 25c 2.46 s orezem (zaznam uzsi nez develop): orez developu x0..x0+w, H ÷2 · hn/hd (w/2 → 720 px), V ÷2 · vn/vd ⇒ LCD 720 × dev_v/2·vn/vd; w 0 = bez orezu (cely vstup, desqueeze) */
    uint32_t c246_x0, c246_w, c246_hn, c246_hd, c246_vn, c246_vd;
};

/* ── odvozene velicny (stejne vztahy jako nativ: 1280 → 1317 → 1319) ── */
static inline uint32_t lm_sslt(const struct lvfix_mode *m)  { return (m->dev_v + 6u + 31u) / 32u * 32u; }   /* ceil32(DEV+6): L4 pyramidy sude (B1510) */
static inline uint32_t lm_p84(const struct lvfix_mode *m)   { return m->p84_fix ? m->p84_fix : lm_sslt(m) + 37u; }   /* 08184 = SSLT + 37 (FX50: pevne) */
static inline uint32_t lm_h4(const struct lvfix_mode *m)    { return lm_p84(m) + 2u; }                      /* HEAD4 = 08184 + 2 */
static inline uint32_t lm_h3(const struct lvfix_mode *m)    { return lm_p84(m) + m->h3_off; }
static inline uint32_t lm_dset_delta(const struct lvfix_mode *m) { return m->dev_v + 4u - m->nat->prev_v; } /* Preview_V = DEV + 4 */
static inline uint32_t lm_hw_out(const struct lvfix_mode *m) { return (m->dev_v / m->dsq_div) * m->dsq_num / m->dsq_den; }
static inline int lm_is(const struct lvfix_mode *m, uint32_t r6804) { return r6804 == m->r6804[0] || r6804 == m->r6804[1]; }
static inline int lm_h3_key(const struct lvfix_mode *m, uint32_t v) { return v == m->h3_nat[0] || v == m->h3_nat[1]; }
/* PSET klic: hi16 od nativni vysky prepro − 1 po RAW_V − 1 (kazdy krok schodiste) */
static inline int lm_pset_key(const struct lvfix_mode *m, uint32_t v) { uint32_t hi = v >> 16; return hi >= m->nat->p84 - 1u && hi <= m->hivt_rows - 1u; }

static const struct lvfix_native lm_nat_x1 = {
    .p84 = 0x525u, .sslt = 1280u, .prev_v = 1278u, .h4 = 0x527u, .dset_lo = 0x500u, .dset_hi = 0x510u,
    .hivt = 0x01BD2C78u, .hivt_rows = 1318u,
};

/* 1x3 5.7K 24p: 2.46 (0x0962011B, 2402 r.) a 2.39/2.35/16:9 (0x093A011B, 2362 r., R169) — tataz sada lezi pod obema readouty */
static const struct lvfix_mode lm_1x3_24 = {
    .name = "1x3 24p", .r6804 = { 0x0962011Bu, 0x093A011Bu }, .h3_nat = { 0x94Au, 0x93Au }, .nat = &lm_nat_x1,
    /* FX50 F2 (08.10., zamrz #8 = Shrek 0x13/0x14 resetovan STOPem pred ocasy L1–L4): develop 2266 → 2234 ⇒ SSLT 2272 → 2240 (−32 r.),
     * 08184 PEVNE 2309 (= puvodni 2272 + 37) ⇒ HEAD3/HEAD4 a STOP se neposunou (REC okno, prahy ch4 beze zmeny) ⇒ Shrek konci o 32 r. driv
     * pred STOPem. Nahled −1,4 % vysky; RAW zaznam (Hiv-V 2402 r., ch4) se nemeni. */
    .dev_v = 2266u, .h3_off = 43u, .hivt_rows = 2402u,   /* FX52: F2 (2234) VYVRACENA — FX50 zvisel v 22,9 s, user tearing + freeze */
    .dsq_decim = 1u, .dsq_div = 2u, .dsq_num = 16u, .dsq_den = 64u,
    .rows_full = 2200u, .ch4_max = 2400u, .ch4_early = 2375u, .ch4_low = 1500u,   /* rows_full = dev_v − 66 */
    .dev_buf = 0x880000u, .p84_fix = 0u,
    .c169_x0 = 278u, .c169_w = 1360u, .c169_hn = 9u, .c169_hd = 17u, .c169_vn = 3u, .c169_vd = 17u,   /* FX62 [M]: 720×399 */
};

/* 25x (29.10.2026, memory research_2026_10_29_25x/IMPLEMENTACE.md, /ml_5d/analysis_25x): 1x3 PRESNE 25,000 fps = crop_rec kod crop_p25 1 — cteni 0x08F8011B (2296 r., jako stary
 * crop_rec set_25fps; 0x08D6011B = stary set_25fps s pomerem, jen ze stareho menu), casovace A 384 / B 2500. Sada = FIRE posunuta o −106 r. cteni s temiz vztahy:
 *   DEV 2138 ⇒ SSLT 2144 (67·32, L4 134 sude) ⇒ 08184 2181 ⇒ HEAD4 2183; HEAD3 = RAW konec − 50 = 2246 (0x8C6) jako 24p (2402 − 50 = 0x930) ⇒ h3_off 65
 *   (STOP pada do stejneho mista proudu ⇒ prahy ch4 = 24p − 106: max 2294 = RAW 2294 r., early 2269, low 1394); HEAD3 > SSLT/HEAD4 (B1492: HEAD3 pod koncem SSLT = freeze).
 *   Okna pri A 384: H3→VD 254 r. = 4,064 ms (24p 3,978 [M]), RAW konec→VD 3,264 (24p 3,176), SSLT→VD 5,696 (24p 5,262; 5,26 = DeadLine ~4 % [M B1514]).
 *   Hiv-V tabulka = tataz 2402 r. jako 24p (Hiv ch 0x18 cte 08184 + 1 = 2182 r. ⇒ nadmnozina, R9). LCD [E emu_lcd_25x.py]: 2.46 720×267, 16:9 orez 294/1320 6/11 2/11 720×388;
 *   25c: 2.46 = orez 38/1832 (zaznam 1832 × 2234) ⇒ 720×280 [E emu_lcd_25c.py]. */
static const struct lvfix_mode lm_1x3_25 = {
    .name = "1x3 25p", .r6804 = { 0x08F8011Bu, 0x08D6011Bu }, .h3_nat = { 0x8F8u, 0x8D6u }, .nat = &lm_nat_x1,
    .dev_v = 2138u, .h3_off = 65u, .hivt_rows = 2402u,
    .dsq_decim = 1u, .dsq_div = 2u, .dsq_num = 16u, .dsq_den = 64u,
    .rows_full = 2072u, .ch4_max = 2294u, .ch4_early = 2269u, .ch4_low = 1394u,   /* rows_full = dev_v − 66; ch4 = 24p − 106 */
    .dev_buf = 0x880000u, .p84_fix = 0u,
    .c169_x0 = 294u, .c169_w = 1320u, .c169_hn = 6u, .c169_hd = 11u, .c169_vn = 2u, .c169_vd = 11u,   /* zaznam 16:9 25p 1320 × 2228 @ RAW x 448 */
    /* 25c (user 29.10.: 2,58:1 „nudle“ ⇒ 2.46): zaznam 1832 × 2234 @ RAW x 192 (stred 1108 = 16:9) ⇒ develop x0 38; 916·180/229 = 720, 1069·60/229 = 280
     * [E /ml_5d/analysis_25c/emu_lcd_25c.py: 0 assertu, LCD 720×280, 11590 0x042C0393, 11308 0x00043CE5, 112C8 0x0001B4E5; struktura ÷2/÷2 = nativni 2.46] */
    .c246_x0 = 38u, .c246_w = 1832u, .c246_hn = 180u, .c246_hd = 229u, .c246_vn = 60u, .c246_vd = 229u,
};

#endif
