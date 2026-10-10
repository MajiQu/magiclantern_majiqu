/*
 * lvtest — AUTOTEST prehravace a zaznamu pro 5D3.123 (09.10.2026). T0 = prehravac, T1 = zaznam (REC) + prehrani noveho klipu.
 *
 * User 09.10.: „tester modul, ktery vsechny moznosti sam proklika, hlidac to behem toho sleduje ⇒ otestujes kameru sam
 * a hned vidis, jestli ve vsech testech uspel a jestli je stable.“
 *
 * Jak: menu Debug → „LV autotest“ → Run T0 / Run T1. Zadna vlastni uloha (tabulka uloh DryOS je plna 101/104, prehravac bere 3) —
 * stavovy automat bezi z ticku prehravace (rl_task lvfix 10×/s, lvplay_tapi.h set_tick). Akce = presne to, co dela user:
 * Play s vybranym klipem, ▲▼ jiny klip, MENU konec (lvplay_tapi), REC start/stop (schedule_movie_start/end = press_rec_button).
 * Krok = posloupnost akci (A_PLAY klip typu, A_GOTO za proudu, A_REC 5 s, A_PLAYNEW nejnovejsi klip). Usek prehravani: start ⇒ 6 s
 * proudu ⇒ verdikt z merenych hodnot: dekody a chyby, PB2 RAW zobrazeneho slotu / LCD YUV, PB4 velikosti snimku (vsechny stejne =
 * prazdny klip, 5 b/px), NOUZOVY UKLID v PnnSUM, navrat LV ⇒ OK / CHYBA (+ duvody); chybejici typ klipu ⇒ VYNECHANO.
 * Snimek LCD 360×240 UYVY na usek (ML/LOGS/<T>R<r>S<s><A-C>.YUV) ⇒ PC tools/t0_yuv2png.py ⇒ vizualni kontrola (agent / user).
 * Log ML/LOGS/<T>SUM.TXT (append): hlavicka s konfiguraci, „KROK …“ a akce PRED provedenim (pri zamrznuti je videt kde), radek na usek.
 * T1 (09.10. vecer): klipy M09-1706 a M09-1729 natocene PO prehravani v tomtez bootu = prazdne (kazdy snimek stejne velky);
 * 1701/1703/1704 natocene PRED prehravanim v poradku ⇒ T1 to overi primo.
 * T1c (10.10.): (1) novy klip se overuje ZE SOUBORU (A_CHECK: hlavicky VIDF po blocich, velikosti snimku) BEZ prehravani — T1b tim,
 * ze kazdy novy klip hned prehral, sam vyrabel „prvni REC po prehrani“ a falesne hlasil „prazdne az do restartu“; (2) „LCD cerne“
 * je chyba jen u svetle sceny (RAW prum − cerna z RAWI > 300), tmava scena (FX72 T1: LCD Y 7, snimek platny) = OK.
 * Menu otevrene za testu / konec LV ⇒ test prerusen. Bez lvplay (tapi v2) se nespusti. UI anglicky, logy a komentare cesky.
 * ⚠️ ML snprintf umi jen %d %x %08x %s (zadne %c — T01 tim rozbil log).
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <property.h>
#include <propvalues.h>
#include <config.h>
#include <bmp.h>
#include <vram.h>
#include <shoot.h>
#include <notify_box.h>
#include "../lvplay/lvplay_tapi.h"

#ifndef LVTEST_BUILD
#define LVTEST_BUILD "dev"
#endif

extern const struct lvplay_tapi *lvplay_get_tapi(int ver) __attribute__((weak));
static const struct lvplay_tapi *T = 0;

/* ── scenare ── */
enum { C57 = 0, C57SD = 1, C41 = 2, CNAT = 3, NCAT };
static const char *const cat_name[NCAT] = { "5.7K CF", "5.7K+SD", "4.1K", "1080p" };
enum { A_END = 0, A_PLAY, A_GOTO, A_REC, A_PLAYNEW, A_CHECK };   /* A_CHECK (T1c): nejnovejsi klip ze souboru, bez prehravani */
typedef struct { uint8_t a; int8_t c; } act_t;
typedef struct { const char *name; act_t act[4]; } tstep_t;
static const tstep_t t0_steps[] = {
    { "5.7K CF",                 { { A_PLAY, C57 } } },
    { "5.7K CF znovu",           { { A_PLAY, C57 } } },
    { "5.7K+SD",                 { { A_PLAY, C57SD } } },
    { "5.7K+SD znovu",           { { A_PLAY, C57SD } } },
    { "4.1K",                    { { A_PLAY, C41 } } },
    { "4.1K znovu",              { { A_PLAY, C41 } } },
    { "1080p -> 4.1K",           { { A_PLAY, CNAT }, { A_GOTO, C41 } } },                  /* rano 09.10.: rozsypany sum */
    { "5.7K -> 5.7K+SD -> 4.1K", { { A_PLAY, C57 }, { A_GOTO, C57SD }, { A_GOTO, C41 } } },
};
static const tstep_t t1_steps[] = {
    { "REC pred prehravanim",             { { A_REC, 0 }, { A_CHECK, 0 } } },
    { "REC znovu (bez prehravani)",       { { A_REC, 0 }, { A_CHECK, 0 } } },
    { "5.7K CF, pak REC",                 { { A_PLAY, C57 }, { A_REC, 0 }, { A_CHECK, 0 }, { A_PLAYNEW, 0 } } },
    { "1080p (zmena rezimu), pak REC",    { { A_PLAY, CNAT }, { A_REC, 0 }, { A_CHECK, 0 }, { A_PLAYNEW, 0 } } },
    { "REC po prehrani noveho klipu",     { { A_REC, 0 }, { A_CHECK, 0 } } },
};   /* T1c: kazdy REC se overi ze souboru (A_CHECK) drive, nez se cokoli prehraje */
static const struct { const char *tag; const tstep_t *st; int n; } SC[2] = { { "T0", t0_steps, (int)COUNT(t0_steps) }, { "T1", t1_steps, (int)COUNT(t1_steps) } };
#define SEG_MS   6000u    /* delka useku prehravani od rozjezdu proudu */
#define SNAP_MS  3000u    /* snimek LCD v useku */
#define START_TO 30000u   /* start / prepnuti (vcetne zmeny rezimu LV) */
#define END_TO   30000u   /* konec sezeni + navrat LV */
#define IDLE_TO  45000u   /* prehravac pripraven (po REC ukladani + obnova FIRE) */
#define IDLE_MS  2000u    /* prehravac idle tak dlouho pred akci */
#define REC_MS   5000u    /* delka zaznamu */
#define CHK_PER_TICK 12   /* T1c: hlavicek bloku MLV na tick (seek + 32 B z CF) */
#define CHK_FRAMES   48   /* T1c: kolik VIDF staci (5 s = ~120) */
#define CHK_BLOCKS   400  /* T1c: pojistka proti nekonecnemu retezu */
#define DARK_MARGIN  300u /* T1c: RAW prum − cerna <= 300 ⇒ tmava scena, „LCD cerne“ neni chyba */
#define SNAP_W 360u
#define SNAP_H 240u
#define SNAP_SZ (SNAP_W * SNAP_H * 2u)

static CONFIG_INT("lvtest.rounds", t0_rounds, 2);

enum { ST_OFF = 0, ST_ARM, ST_SCAN, ST_STEP, ST_IDLE_WAIT, ST_WAIT_STREAM, ST_RUN, ST_WAIT_END, ST_REC_ON, ST_REC_RUN, ST_REC_OFF, ST_CHECK, ST_DONE };
static volatile int st = ST_OFF;
static int sc = 0;                       /* scenar (SC) */
static uint32_t st_t = 0, seg_t = 0, idle_since = 0, rec_t = 0, rec_dt = 0;
static int round_i = 0, step_i = 0, act_i = 0, seg_i = 0, scan_i = 0, scan_n = 0, step_bad = 0;
static char cat_name_clip[NCAT][16];     /* nejnovejsi klip kazdeho typu (jmeno; index se po REC posune ⇒ hledat podle jmena) */
static struct lvplay_tclip cat_info[NCAT];
static char rec_prev[16];                /* nejnovejsi klip pred REC */
static int n_ok = 0, n_fail = 0, n_skip = 0;
static char t0_stat[64] = "idle";
static struct lvplay_tstat s0, s1;
static uint8_t *snap[3]; static int snap_have[3];
static int seg_n = 0, seg_pfile[3], seg_bad[3], seg_want = -1; static char seg_line[3][260]; static struct lvplay_tclip seg_clip[3];
static const char *const SEG[3] = { "A", "B", "C" };
/* T1c: kontrola klipu ze souboru (bez prehravani): retez bloku MLV, u VIDF velikost dat = blockSize − 32 − frameSpace */
static FILE *chk_f = 0; static uint32_t chk_off = 0, chk_blocks = 0, chk_n = 0, chk_min = 0, chk_max = 0, chk_sizes[CHK_FRAMES]; static int chk_distinct = 0, chk_err = 0; static struct lvplay_tclip chk_clip;

static const act_t *cur_act(void) { return act_i < 4 ? &SC[sc].st[step_i].act[act_i] : 0; }
static int step_no(void) { return round_i * SC[sc].n + step_i + 1; }

static void t0_log(const char *fmt, ...)
{
    char b[420]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/%sSUM.TXT", SC[sc].tag);
    FILE *f = FIO_CreateFileOrAppend(fn); if (!f) return;
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void go(int s, uint32_t now) { st = s; st_t = now; }
static void go_end(uint32_t now) { idle_since = 0; go(ST_WAIT_END, now); }    /* konec sezeni + navrat LV */
static void go_idle(uint32_t now) { idle_since = 0; go(ST_IDLE_WAIT, now); }  /* pockat na pripraveny prehravac, pak dalsi akce */

/* snimek LCD: kazdy 2. radek, kazda 2. dvojice pixelu (UYVY 4 B, chroma int8) ⇒ 360×240 */
static void snap_take(int k)
{
    if (k < 0 || k > 2 || !snap[k]) return;
    struct vram_info *vi = get_yuv422_vram();
    if (!vi || !vi->vram || vi->width < 720 || vi->height < 480 || vi->pitch < 1440) return;
    const volatile uint32_t *src = (const volatile uint32_t *)((uint32_t)vi->vram | 0x40000000u);
    uint32_t *dst = (uint32_t *)snap[k], pw = (uint32_t)vi->pitch / 4u;
    for (uint32_t y = 0; y < SNAP_H; y++) for (uint32_t x = 0; x < SNAP_W / 2u; x++) dst[y * (SNAP_W / 2u) + x] = src[(2u * y) * pw + 2u * x];
    snap_have[k] = 1;
}
static void snap_write(int k)
{
    if (!snap_have[k]) return;
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/%sR%dS%d%s.YUV", SC[sc].tag, round_i + 1, step_i + 1, SEG[k]);
    FILE *f = FIO_CreateFile(fn); if (f) { FIO_WriteFile(f, snap[k], SNAP_SZ); FIO_CloseFile(f); }
    snap_have[k] = 0;
}
/* NOUZOVY UKLID v souhrnu sezeni (lvfix stream_end pri timeoutu) */
static int pfile_emerg(int p)
{
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/P%02dSUM.TXT", p);
    FILE *f = FIO_OpenFile(fn, O_RDONLY | O_SYNC); if (!f) return -1;
    static char b[2048 + 16]; int hit = 0, keep = 0, r;
    while (!hit && (r = FIO_ReadFile(f, b + keep, 2048)) > 0) {
        int n = keep + r; b[n] = 0;
        for (int i = 0; i + 7 <= n && !hit; i++) if (!memcmp(b + i, "NOUZOVY", 7)) hit = 1;
        keep = n >= 8 ? 8 : n; for (int i = 0; i < keep; i++) b[i] = b[n - keep + i];   /* presah slova pres hranici bloku */
    }
    FIO_CloseFile(f); return hit;
}

/* ── verdikt useku prehravani z rozdilu stavu (s0 = po rozjezdu, s1 = po SEG_MS) ── */
enum { F_START = 1, F_FEWDEC = 2, F_DECERR = 4, F_RAW0 = 8, F_LCDBLACK = 16, F_NOSAMP = 32, F_EMERG = 64, F_END = 128, F_SAMESZ = 256, F_NOCLIP = 512, F_REC = 1024, F_FILE = 2048 };
static void seg_eval(int k, int fail_start)
{
    uint32_t dn = s1.dec_ok - s0.dec_ok, db = s1.dec_bad - s0.dec_bad, pn = s1.pb2_n - s0.pb2_n;
    uint32_t rz = s1.pb2_rzero - s0.pb2_rzero, lb = s1.pb2_lblack - s0.pb2_lblack, d = pn ? pn : 1u;
    const struct lvplay_tclip *c = &seg_clip[k];
    uint32_t ra = (s1.pb2_ra - s0.pb2_ra) / d, blk = c->black ? c->black : 2048u;   /* T1c: cerna z RAWI (5D3 14 bit ~2048) */
    int dark = ra <= blk + DARK_MARGIN;                                              /* tmava scena ⇒ LCD cerne neni chyba */
    int bad = fail_start ? F_START : 0;
    if (!fail_start) {
        if (dn < 30u) bad |= F_FEWDEC;
        if (db) bad |= F_DECERR;
        if (!pn) bad |= F_NOSAMP;
        if (rz) bad |= F_RAW0;
        if (pn && lb * 2u >= pn && !dark) bad |= F_LCDBLACK;
        if (s1.pb4_n >= 5u && s1.pb4_min == s1.pb4_max) bad |= F_SAMESZ;
    }
    seg_bad[k] = bad; seg_pfile[k] = s1.pfile;
    snprintf(seg_line[k], sizeof(seg_line[k]), "%s %s %dx%d%s | P%02d | dek %d (%d.%d/s) chyb %d | PB2 %d vz.: RAW prum %d (cerna %d%s) lok %d prazdnych %d | LCD Y %d lok %d cernych %d | W %d/%d | snimky %d..%d B (%d vz.)",
             SEG[k], c->name, (int)c->W, (int)c->H, c->span ? " +SD" : "", s1.pfile,
             (int)dn, (int)(dn * 1000u / SEG_MS), (int)(dn * 10000u / SEG_MS % 10u), (int)db, (int)pn,
             (int)ra, (int)blk, dark ? ", tmava scena" : "", (int)((s1.pb2_rl - s0.pb2_rl) / d), (int)rz,
             (int)((s1.pb2_ya - s0.pb2_ya) / d), (int)((s1.pb2_yl - s0.pb2_yl) / d), (int)lb, (int)s1.wr_rel, (int)s1.wr_exp,
             (int)s1.pb4_min, (int)s1.pb4_max, (int)s1.pb4_n);
}
static void reasons(int bad, char *o, int n)
{
    static const char *const nm[12] = { "nespustilo se", "malo dekodu", "chyby dekodu", "RAW prazdny", "LCD cerne", "zadny vzorek PB2",
                                        "NOUZOVY UKLID", "LV se nevratilo", "vsechny snimky stejne velke (prazdny klip)", "novy klip nevznikl", "REC selhal",
                                        "soubor klipu nejde precist" };
    int m = 0; o[0] = 0;
    for (int i = 0; i < 12; i++) if (bad & (1 << i)) m += snprintf(o + m, n - m, "%s%s", m ? ", " : "", nm[i]);
}
static void step_finish(int end_bad)
{
    int any = end_bad | step_bad;
    for (int k = 0; k < seg_n; k++) {
        if (pfile_emerg(seg_pfile[k]) > 0) seg_bad[k] |= F_EMERG;
        if ((end_bad & F_END) && k == seg_n - 1) seg_bad[k] |= F_END;   /* nevraceni LV patri poslednimu useku */
        any |= seg_bad[k];
        char r[200]; reasons(seg_bad[k], r, sizeof(r));
        t0_log("   %s | %s%s\n", seg_line[k], seg_bad[k] ? "CHYBA: " : "OK", r);
        snap_write(k);
    }
    if (step_bad) { char r[200]; reasons(step_bad, r, sizeof(r)); t0_log("   krok: CHYBA: %s\n", r); }
    if (any) n_fail++; else n_ok++;
    t0_log("KROK %d/%d %s ⇒ %s\n", step_no(), t0_rounds * SC[sc].n, SC[sc].st[step_i].name, any ? "CHYBA" : "OK");
}

static void t0_free(void) { for (int k = 0; k < 3; k++) if (snap[k]) { free(snap[k]); snap[k] = 0; } }
static void t0_abort(const char *why, uint32_t now)
{
    if (st == ST_OFF || st == ST_DONE) return;
    if (T) T->quit();
    if (RECORDING) schedule_movie_end();
    if (chk_f) { FIO_CloseFile(chk_f); chk_f = 0; }
    t0_log("PRERUSENO: %s (stav %d, kolo %d, krok %d, akce %d)\n", why, st, round_i + 1, step_i + 1, act_i + 1);
    snprintf(t0_stat, sizeof(t0_stat), "aborted: %s", why);
    t0_free(); go(ST_OFF, now);
}
static void next_step(uint32_t now)
{
    step_i++;
    if (step_i >= SC[sc].n) { step_i = 0; round_i++; }
    if (round_i >= t0_rounds) {
        t0_log("=== %s VYSLEDEK: OK %d, CHYBA %d, VYNECHANO %d (z %d kroku) ⇒ %s ===\n", SC[sc].tag, n_ok, n_fail, n_skip, t0_rounds * SC[sc].n, n_fail ? "NESTABILNI" : "VSE OK");
        snprintf(t0_stat, sizeof(t0_stat), "%s done: %d OK, %d FAIL, %d skipped", SC[sc].tag, n_ok, n_fail, n_skip);
        NotifyBox(10000, "Autotest %s done: %d OK, %d FAIL, %d skipped", SC[sc].tag, n_ok, n_fail, n_skip);
        t0_free(); go(ST_DONE, now); return;
    }
    go(ST_STEP, now);
}
/* dalsi akce kroku (po predchozi), nebo konec kroku */
static void act_next(uint32_t now)
{
    act_i++;
    const act_t *a = cur_act();
    if (!a || a->a == A_END) { step_finish(0); next_step(now); return; }
    go_idle(now);
}
/* provest aktualni akci (prehravac je idle) */
static void act_run(uint32_t now)
{
    const act_t *a = cur_act();
    if (a->a == A_REC) {
        T->clips(); struct lvplay_tclip c; snprintf(rec_prev, sizeof(rec_prev), "%s", T->clip(0, &c) ? c.name : "-");
        t0_log("   REC %d s (nejnovejsi pred REC %s, LV 6804 %x)\n", (int)(REC_MS / 1000u), rec_prev, (unsigned)shamem_read(0xC0F06804u));
        schedule_movie_start(); go(ST_REC_ON, now); return;
    }
    if (a->a == A_CHECK) {   /* T1c: nejnovejsi klip ze souboru, bez prehravani */
        T->clips(); struct lvplay_tclip c;
        if (!T->clip(0, &c) || !strcmp(c.name, rec_prev)) { step_bad |= F_NOCLIP; t0_log("   novy klip nevznikl (nejnovejsi %s)\n", c.name); act_next(now); return; }
        chk_clip = c; chk_f = FIO_OpenFile(c.path, O_RDONLY | O_SYNC);
        chk_off = 0; chk_blocks = 0; chk_n = 0; chk_min = chk_max = 0; chk_distinct = 0; chk_err = chk_f ? 0 : 1;
        t0_log("   kontrola %s ze souboru (bez prehravani)%s\n", c.path, chk_f ? "" : ": NEJDE OTEVRIT");
        go(ST_CHECK, now); return;
    }
    if (seg_n >= 3) { t0_log("   (vic nez 3 useky v kroku — konec kroku)\n"); step_finish(0); next_step(now); return; }
    int k = seg_n, idx = -1;
    if (a->a == A_PLAYNEW) {
        T->clips(); struct lvplay_tclip c;
        if (!T->clip(0, &c) || !strcmp(c.name, rec_prev)) { step_bad |= F_NOCLIP; t0_log("   novy klip nevznikl (nejnovejsi %s)\n", c.name); act_next(now); return; }
        seg_clip[k] = c; idx = 0;
    } else {
        idx = T->find(cat_name_clip[(int)a->c]); seg_clip[k] = cat_info[(int)a->c];
        if (idx < 0) { step_bad |= F_NOCLIP; t0_log("   klip %s uz neni na karte\n", cat_name_clip[(int)a->c]); act_next(now); return; }
    }
    seg_i = k; seg_n = k + 1; seg_bad[k] = 0; seg_want = idx; seg_line[k][0] = 0;
    t0_log("   %s %s %s\n", a->a == A_GOTO ? "prepnout na" : "prehrat", SEG[k], seg_clip[k].name);
    if (a->a == A_GOTO) T->goto_clip(idx);
    else if (!T->play(idx)) { struct lvplay_tstat s; T->stat(&s); t0_log("   play(%d) odmitnuto: %s\n", idx, s.why); }
    go(ST_WAIT_STREAM, now);
}

static void t0_tick(uint32_t now)
{
    if (st == ST_OFF || st == ST_DONE) return;
    if (st != ST_ARM && gui_menu_shown()) { t0_abort("menu otevreno", now); return; }
    {   static uint32_t nolv = 0;   /* T1b: po REC lvfix obnovi visici Shrek restartem LV (lv kratce 0) — T1 tim skoncil; prerusit az po 20 s bez LV */
        if (lv || st == ST_ARM) nolv = 0;
        else if (!nolv) nolv = now | 1u;
        else if (now - nolv > 20000u) { nolv = 0; t0_abort("neni LiveView 20 s", now); return; } }
    struct lvplay_tstat s; T->stat(&s);
    switch (st) {
    case ST_ARM:   /* po zavreni menu 3 s klid */
        if (gui_menu_shown()) { st_t = now; return; }
        if (now - st_t < 3000u) return;
        scan_n = T->clips(); scan_i = 0;
        for (int c = 0; c < NCAT; c++) cat_name_clip[c][0] = 0;
        go(ST_SCAN, now); return;
    case ST_SCAN: {   /* 1 hlavicka na tick (cteni karty v rl_task kratce) */
        if (scan_i < scan_n && scan_i < 60) {
            struct lvplay_tclip c;
            if (T->clip(scan_i, &c)) {
                int cat = c.kind == TK_57 ? (c.span ? C57SD : C57) : c.kind == TK_41 ? C41 : c.kind == TK_NAT ? CNAT : -1;
                if (cat >= 0 && !cat_name_clip[cat][0]) { snprintf(cat_name_clip[cat], sizeof(cat_name_clip[cat]), "%s", c.name); cat_info[cat] = c; }
            }
            scan_i++; return;
        }
        t0_log("\n=== %s AUTOTEST (lvtest %s, tapi v%d) | kol %d x %d kroku | LV 6804 %x | klipu na karte %d | usek %d ms, REC %d ms ===\n",
               SC[sc].tag, LVTEST_BUILD, T->ver, t0_rounds, SC[sc].n, (unsigned)shamem_read(0xC0F06804u), scan_n, (int)SEG_MS, (int)REC_MS);
        for (int c = 0; c < NCAT; c++) t0_log("   %s: %s\n", cat_name[c], cat_name_clip[c][0] ? cat_name_clip[c] : "NENI ⇒ kroky s nim VYNECHANY");
        t0_log("   kriteria useku: dek >= 30, 0 chyb, RAW ne prazdny, LCD Y >= 8 v >= 1/2 vzorku (jen svetla scena: RAW prum − cerna > %d), velikosti snimku ruzne (>= 5 vz.), bez NOUZOVY UKLID, LV zpet do %d s\n", (int)DARK_MARGIN, (int)(END_TO / 1000u));
        if (sc == 1) t0_log("   kriteria REC (T1c): klip ze souboru bez prehravani: >= 5 VIDF (max %d) a velikosti snimku ruzne\n", (int)CHK_FRAMES);
        for (int k = 0; k < 3; k++) { snap[k] = malloc(SNAP_SZ); snap_have[k] = 0; }
        if (!snap[0]) t0_log("   (bez snimku LCD: malloc %d B selhal)\n", (int)SNAP_SZ);
        round_i = 0; step_i = 0; n_ok = n_fail = n_skip = 0;
        go(ST_STEP, now); return; }
    case ST_STEP: {
        const tstep_t *p = &SC[sc].st[step_i]; int miss = 0;
        for (int k = 0; k < 4 && p->act[k].a != A_END; k++) if ((p->act[k].a == A_PLAY || p->act[k].a == A_GOTO) && !cat_name_clip[(int)p->act[k].c][0]) miss = 1;
        if (miss) { n_skip++; t0_log("KROK %d/%d %s ⇒ VYNECHANO (chybi klip)\n", step_no(), t0_rounds * SC[sc].n, p->name); next_step(now); return; }
        snprintf(t0_stat, sizeof(t0_stat), "%s round %d step %d/%d: %s", SC[sc].tag, round_i + 1, step_i + 1, SC[sc].n, p->name);
        t0_log("KROK %d/%d %s\n", step_no(), t0_rounds * SC[sc].n, p->name);
        act_i = 0; seg_n = 0; step_bad = 0; go_idle(now); return; }
    case ST_IDLE_WAIT:   /* prehravac pripraven IDLE_MS v kuse, pak akce */
        if (!s.idle) { idle_since = 0;
            if (now - st_t > IDLE_TO) { t0_log("   prehravac neni pripraven %d s: %s\n", (int)(IDLE_TO / 1000u), s.why); step_bad |= F_END; step_finish(0); next_step(now); }
            return; }
        if (!idle_since) { idle_since = now | 1u; return; }
        if (now - idle_since < IDLE_MS) return;
        act_run(now); return;
    case ST_WAIT_STREAM:
        if (s.streaming && !s.switching && s.cur_clip == seg_want) { s0 = s; seg_t = now; go(ST_RUN, now); return; }
        if (now - st_t > START_TO) {
            s0 = s1 = s; seg_eval(seg_i, 1);
            t0_log("   usek %s nespustil do %d s: %s (on %d req %d stream %d prep %d klip %d)\n", SEG[seg_i], (int)(START_TO / 1000u), s.why, s.on, s.req, s.streaming, s.switching, s.cur_clip);
            T->quit(); go_end(now); }
        return;
    case ST_RUN:
        if (!s.streaming || s.cur_clip != seg_want) {   /* proud skoncil sam */
            s1 = s; seg_eval(seg_i, 0); seg_bad[seg_i] |= F_FEWDEC;
            t0_log("   usek %s: proud skoncil sam po %d ms\n", SEG[seg_i], (int)(now - seg_t)); go_end(now); return; }
        if (!snap_have[seg_i] && now - seg_t >= SNAP_MS) snap_take(seg_i);
        if (now - seg_t < SEG_MS) return;
        s1 = s; seg_eval(seg_i, 0);
        {   const act_t *nx = act_i < 3 ? &SC[sc].st[step_i].act[act_i + 1] : 0;
            if (nx && nx->a == A_GOTO) { act_i++; act_run(now); return; } }   /* prepnuti za proudu */
        T->quit(); go_end(now); return;
    case ST_WAIT_END:   /* idle souvisle 500 ms = sezeni skoncilo a rezim LV je vracen */
        if (!s.idle) idle_since = 0; else if (!idle_since) idle_since = now | 1u;
        if (idle_since && now - idle_since >= 500u) { act_next(now); return; }
        if (now - st_t > END_TO) { t0_log("   konec: LV se nevratilo do %d s: %s (on %d req %d)\n", (int)(END_TO / 1000u), s.why, s.on, s.req); step_finish(F_END); next_step(now); }
        return;
    case ST_REC_ON:   /* REC se rozbehl? */
        if (RECORDING) { rec_t = now; t0_log("   REC bezi za %d ms\n", (int)(now - st_t)); go(ST_REC_RUN, now); return; }
        if (now - st_t > 15000u) { step_bad |= F_REC; t0_log("   REC se nerozbehl do 15 s\n"); act_next(now); }
        return;
    case ST_REC_RUN:
        if (!RECORDING) { step_bad |= F_REC; t0_log("   REC skoncil sam po %d ms\n", (int)(now - rec_t)); rec_dt = 0; go(ST_REC_OFF, now); return; }
        if (now - rec_t < REC_MS) return;
        schedule_movie_end(); go(ST_REC_OFF, now); return;
    case ST_CHECK: {   /* T1c: CHK_PER_TICK hlavicek bloku na tick; konec = dost VIDF / konec souboru / chyba */
        static uint8_t h[64] __attribute__((aligned(64))); int done = chk_err || !chk_f;   /* staticky buffer jako pfile_emerg (ne zasobnik) */
        for (int i = 0; i < CHK_PER_TICK && !done; i++) {
            if (FIO_SeekSkipFile(chk_f, (int64_t)chk_off, SEEK_SET) != (int64_t)chk_off || FIO_ReadFile(chk_f, h, 32) != 32) { done = 1; break; }   /* konec souboru */
            uint32_t bs = *(uint32_t *)(h + 4);
            if (bs < 16u || bs > 0x4000000u) { chk_err = 2; done = 1; break; }
            if (!memcmp(h, "VIDF", 4)) {
                uint32_t fs = *(uint32_t *)(h + 28), sz = bs >= 32u + fs ? bs - 32u - fs : 0u;
                if (!chk_n || sz < chk_min) chk_min = sz;
                if (sz > chk_max) chk_max = sz;
                int seen = 0; for (int q = 0; q < chk_distinct; q++) if (chk_sizes[q] == sz) seen = 1;
                if (!seen && chk_distinct < CHK_FRAMES) chk_sizes[chk_distinct++] = sz;
                if (++chk_n >= CHK_FRAMES) done = 1;
            }
            chk_off += bs; if (++chk_blocks >= CHK_BLOCKS) done = 1;
        }
        if (!done) return;
        if (chk_f) { FIO_CloseFile(chk_f); chk_f = 0; }
        int empty = chk_n >= 5u && chk_min == chk_max;
        if (chk_err || chk_n < 5u) step_bad |= F_FILE;
        if (empty) step_bad |= F_SAMESZ;
        t0_log("   KONTROLA %s %dx%d%s cerna %d: bloku %d, VIDF %d, velikosti %d..%d B, ruznych %d%s ⇒ %s\n", chk_clip.name, (int)chk_clip.W, (int)chk_clip.H,
               chk_clip.span ? " +SD" : "", (int)chk_clip.black, (int)chk_blocks, (int)chk_n, (int)chk_min, (int)chk_max, chk_distinct,
               chk_err == 1 ? ", soubor nejde otevrit" : chk_err == 2 ? ", vadny blok" : "",
               chk_err || chk_n < 5u ? "CHYBA (nejde precist)" : empty ? "PRAZDNY (5 b/px)" : "PLNY");
        act_next(now); return; }
    case ST_REC_OFF:   /* REC dobehl + 3 s na dopsani; pak pripraveny prehravac (ST_IDLE_WAIT) */
        if (RECORDING) { rec_dt = 0; if (now - st_t > 20000u) { step_bad |= F_REC; t0_log("   REC se nezastavil do 20 s\n"); t0_abort("REC nejde zastavit", now); } return; }
        if (!rec_dt) { rec_dt = now | 1u; t0_log("   REC zastaven za %d ms (delka %d ms)\n", (int)(now - st_t), (int)(st_t - rec_t)); return; }
        if (now - rec_dt < 3000u) return;
        act_next(now); return;
    }
}

/* ── menu ── */
static int t0_attach(void)   /* poradi initu modulu neni dane ⇒ pripojit i pozdeji (pri spusteni testu) */
{
    if (!T) { T = &lvplay_get_tapi ? lvplay_get_tapi(LVPLAY_TAPI_VER) : 0; if (T) T->set_tick(t0_tick); }
    return T != 0;
}
static void t_start(int which)
{
    if (!t0_attach()) { snprintf(t0_stat, sizeof(t0_stat), "needs lvplay (tapi v%d)", LVPLAY_TAPI_VER); return; }
    if (st != ST_OFF && st != ST_DONE) { t0_abort("zastaveno z menu", (uint32_t)get_ms_clock()); return; }
    sc = which; snprintf(t0_stat, sizeof(t0_stat), "%s starting...", SC[sc].tag);
    go(ST_ARM, (uint32_t)get_ms_clock());
    gui_stop_menu();
}
static MENU_SELECT_FUNC(t0_run_sel) { t_start(0); }
static MENU_SELECT_FUNC(t1_run_sel) { t_start(1); }
static MENU_UPDATE_FUNC(t0_upd)
{
    if (!t0_attach()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs lvplay + lvfix modules.");
    MENU_SET_RINFO("%s", t0_stat);
}
static struct menu_entry lvtest_menu[] = {
    { .name = "LV autotest", .select = menu_open_submenu, .update = t0_upd,
      .help = "Automatic tests: T0 MLV player, T1 recording + playback. Log: ML/LOGS/T0SUM.TXT / T1SUM.TXT + LCD snapshots.",
      .children = (struct menu_entry[]) {
        { .name = "Run T0 (player)", .select = t0_run_sel, .update = t0_upd,
          .help = "Plays every clip type on the card (5.7K CF, 5.7K+SD, 4.1K, 1080p), twice, with clip switches.",
          .help2 = "Point the camera at a detailed scene. ~4 min per round. Opening the menu aborts the test." },
        { .name = "Run T1 (REC)", .select = t1_run_sel, .update = t0_upd,
          .help = "Records 5 s clips (before/after playback), checks each clip from the file (no playback), then plays some back. Needs 5.7K CF + 1080p clips.",
          .help2 = "Run right after power on. Point the camera at a detailed scene. The test clips stay on the card." },
        { .name = "Rounds", .priv = &t0_rounds, .min = 1, .max = 3, .help = "How many times the whole sequence runs." },
        MENU_EOL } },
};

static unsigned int lvtest_init(void)
{
    if (!t0_attach()) printf("lvtest: lvplay chybi (nebo jina verze tapi) => test neaktivni\n");
    menu_add("Debug", lvtest_menu, COUNT(lvtest_menu));
    return 0;
}
static unsigned int lvtest_deinit(void)
{
    if (T) T->set_tick(0);
    t0_free();
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(lvtest_init)
    MODULE_DEINIT(lvtest_deinit)
MODULE_INFO_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(t0_rounds)
MODULE_CONFIGS_END()
