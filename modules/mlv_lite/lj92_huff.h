/* lj92_huff.h -- Huffman tables for the 5D3 lossless (LJ92) encoder, used by mlv_lite "Smaller files".
 * Plain C without camera dependencies: the same code is built on the PC for the unit test (/ml_5d/analysis_lj92/huf_unit.c).
 *
 * The 5D3 encoder (JP57, set up by TTL_SetupEncoder from a RAM copy of ParameterTable 0x00030005) codes 14-bit LJ92 with two
 * components (even / odd columns of a RAW row), predictor 1 (left neighbour of the same component) and one DHT table used for
 * both components; the table is written into every frame header, so files stay self-describing. Canon's table has 15 symbols
 * (SSSS 0..14), codes of at most 10 bits, and never uses the all-ones code. A table of exactly that shape is what this file
 * builds; a 16-symbol table with 13-bit codes made the encoder produce nothing (memory DEAD_ENDS #55).
 * Canon's table is tuned for 14-bit data; with fewer bits of signal (crop_rec Bit depth, digital gain) most residuals are small
 * and a table built for them codes the same pixels in fewer bits (lossless: decoding gives back the identical RAW data).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef _lj92_huff_h_
#define _lj92_huff_h_

#include <stdint.h>
#include <string.h>

#define LJH_NSYM 15   /* SSSS 0..14 (14-bit samples) */
#define LJH_LMAX 10   /* longest code (as Canon's table) */

typedef struct { uint8_t bits[16]; uint8_t vals[LJH_NSYM]; } ljh_table_t;   /* JPEG DHT: BITS[16] + HUFFVAL[15] */

/* SSSS category of a prediction residual */
static inline int ljh_ssss(int d)
{
    if (d < 0) d = -d;
    return d ? 32 - __builtin_clz((unsigned)d) : 0;
}

/* residual histogram of one run of consecutive samples of a row: predictor 1 per component = the sample two positions to the left
 * (the first two samples have no left neighbour of their component and are skipped) */
static inline void ljh_hist_run(const uint16_t *p, int n, uint32_t *h)
{
    for (int x = 2; x < n; x++) h[ljh_ssss((int)p[x] - (int)p[x - 2])]++;
}

/* expected size in bits: Huffman code + SSSS extra bits per sample */
static inline uint64_t ljh_cost(const uint32_t *h, const uint8_t *L)
{
    uint64_t b = 0;
    for (int s = 0; s < LJH_NSYM; s++) b += (uint64_t)h[s] * (uint64_t)(L[s] + s);
    return b;
}

/* code lengths of a DHT table; 0 = ok, -1 = not a complete table of the 15 symbols */
static inline int ljh_lengths_of(const uint8_t *bits, const uint8_t *vals, uint8_t *L)
{
    int k = 0;
    memset(L, 0, LJH_NSYM);
    for (int l = 1; l <= 16; l++)
        for (int n = 0; n < bits[l - 1]; n++)
        {
            if (k >= LJH_NSYM || vals[k] >= LJH_NSYM || L[vals[k]]) return -1;
            L[vals[k++]] = (uint8_t)l;
        }
    return k == LJH_NSYM ? 0 : -1;
}

/* 1 = the shape the encoder accepts: 15 symbols, codes <= LJH_LMAX bits, Kraft sum < 1 and no all-ones code */
static inline int ljh_shape_ok(const ljh_table_t *t)
{
    uint8_t L[LJH_NSYM];
    if (ljh_lengths_of(t->bits, t->vals, L)) return 0;
    uint32_t kraft = 0;
    for (int s = 0; s < LJH_NSYM; s++)
    {
        if (L[s] > LJH_LMAX) return 0;
        kraft += 1u << (16 - L[s]);
    }
    if (kraft >= 1u << 16) return 0;
    uint32_t code = 0;   /* canonical codes (JPEG Annex C) */
    for (int l = 1; l <= 16; l++)
    {
        for (int n = 0; n < t->bits[l - 1]; n++)
        {
            if (code == (1u << l) - 1u) return 0;
            code++;
        }
        code <<= 1;
    }
    return 1;
}

/* canonical table from code lengths: symbols ordered by (length, symbol) */
static inline void ljh_table_from_lengths(const uint8_t *L, ljh_table_t *t)
{
    int k = 0;
    memset(t, 0, sizeof(*t));
    for (int l = 1; l <= 16; l++)
        for (int s = 0; s < LJH_NSYM; s++)
            if (L[s] == l) { t->vals[k++] = (uint8_t)s; t->bits[l - 1]++; }
}

/* Optimal code lengths <= LJH_LMAX for the histogram (package-merge). Every one of the 15 symbols gets a code (a zero count weighs
 * 2/1024 of a sample); a 16th reserved symbol, lighter than all, takes one of the longest codes and is left out of the table,
 * so the all-ones code stays unused as in Canon's table. Static work arrays (~1.5 kB, no stack). */
typedef struct { uint64_t w; uint8_t c[16]; } ljh_pm_t;
static inline void ljh_lengths(const uint32_t *h, uint8_t *L)
{
    static ljh_pm_t leaf[16], cur[32], pk[16];
    for (int i = 0; i < 16; i++)
    {
        memset(leaf[i].c, 0, sizeof(leaf[i].c));
        leaf[i].c[i] = 1;
        leaf[i].w = i < LJH_NSYM ? ((uint64_t)h[i] << 10) + 2u : 1u;
    }
    for (int i = 1; i < 16; i++)   /* insertion sort by weight (stable) */
        for (int j = i; j > 0 && leaf[j].w < leaf[j - 1].w; j--) { ljh_pm_t x = leaf[j]; leaf[j] = leaf[j - 1]; leaf[j - 1] = x; }
    memcpy(cur, leaf, sizeof(leaf));
    int nc = 16;
    for (int lev = 1; lev < LJH_LMAX; lev++)
    {
        const int np = nc / 2;
        for (int i = 0; i < np; i++)
        {
            pk[i].w = cur[2 * i].w + cur[2 * i + 1].w;
            for (int k = 0; k < 16; k++) pk[i].c[k] = (uint8_t)(cur[2 * i].c[k] + cur[2 * i + 1].c[k]);
        }
        int a = 0, b = 0, n = 0;   /* merge the leaves with the packages (leaf first on equal weight) */
        while (a < 16 || b < np) cur[n++] = (b >= np || (a < 16 && leaf[a].w <= pk[b].w)) ? leaf[a++] : pk[b++];
        nc = n;
    }
    uint8_t ln[16] = { 0 };
    for (int i = 0; i < 2 * 16 - 2; i++)
        for (int k = 0; k < 16; k++) ln[k] = (uint8_t)(ln[k] + cur[i].c[k]);
    int m = 0;
    for (int k = 0; k < 16; k++) if (ln[k] > m) m = ln[k];
    if (ln[15] < m)   /* the reserved symbol must have (one of) the longest codes */
    {
        int j = 0;
        while (ln[j] != m) j++;
        ln[j] = ln[15]; ln[15] = (uint8_t)m;
    }
    memcpy(L, ln, LJH_NSYM);
}

/* Fixed tables of Canon's shape, built offline from 5D3 data (research_2026_12_05_lj92_huffman, tables.json):
 * LA = analog bit depth (crop_rec Bit depth, 1x1 / 1x3), LD = digital gain (mlv_lite, 3x3). Used when they code the clip
 * better than the per-clip table would be trusted to (see mlv_lite huf_rec_start). No fixed 14-bit table: it is worse than Canon's. */
#define LJH_PATH_LA 1
#define LJH_PATH_LD 2
typedef struct { uint8_t path, depth; ljh_table_t t; } ljh_fixed_t;
static const ljh_fixed_t ljh_fixed[] = {
    { LJH_PATH_LA, 12, { { 0,2,3,1,1,1,1,0,1,5,0,0,0,0,0,0 }, { 3,4,1,2,5,0,6,7,8,9,10,11,12,13,14 } } },
    { LJH_PATH_LA, 10, { { 0,3,1,1,1,1,1,0,0,7,0,0,0,0,0,0 }, { 1,2,3,0,4,5,6,7,8,9,10,11,12,13,14 } } },
    { LJH_PATH_LA,  9, { { 0,3,1,1,1,1,1,0,0,7,0,0,0,0,0,0 }, { 1,2,3,0,4,5,6,7,8,9,10,11,12,13,14 } } },
    { LJH_PATH_LA,  8, { { 0,3,1,1,1,1,0,0,7,1,0,0,0,0,0,0 }, { 1,2,3,0,4,5,6,8,9,10,11,12,13,14,7 } } },
    { LJH_PATH_LD, 12, { { 0,2,3,1,1,1,1,0,1,5,0,0,0,0,0,0 }, { 3,4,0,2,5,1,6,7,8,9,10,11,12,13,14 } } },
    { LJH_PATH_LD, 11, { { 0,3,1,1,1,1,0,2,1,5,0,0,0,0,0,0 }, { 1,2,3,0,4,5,6,7,8,9,10,11,12,13,14 } } },
    { LJH_PATH_LD, 10, { { 0,3,1,1,1,1,1,0,0,7,0,0,0,0,0,0 }, { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14 } } },
    { LJH_PATH_LD,  9, { { 1,1,1,1,1,1,0,2,0,7,0,0,0,0,0,0 }, { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14 } } },
    { LJH_PATH_LD,  8, { { 1,1,1,1,1,1,0,2,0,7,0,0,0,0,0,0 }, { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14 } } },
};

static inline const ljh_table_t *ljh_fixed_for(int path, int depth)
{
    for (unsigned i = 0; i < sizeof(ljh_fixed) / sizeof(ljh_fixed[0]); i++)
        if (ljh_fixed[i].path == path && ljh_fixed[i].depth == depth) return &ljh_fixed[i].t;
    return 0;
}

#endif
