/*
 * lvtest — AUTOTEST prehravace (a pozdeji LV / REC) pro 5D3.123, 09.10.2026. Faze T0 = prehravac.
 *
 * User 09.10.: „tester modul, ktery vsechny moznosti sam proklika, hlidac to behem toho sleduje ⇒ otestujes kameru sam
 * a hned vidis, jestli ve vsech testech uspel a jestli je stable.“
 *
 * Jak: menu Debug → „LV autotest“ → Run T0. Zadna vlastni uloha (tabulka uloh DryOS je plna 101/104, prehravac bere 3) —
 * stavovy automat bezi z ticku prehravace (rl_task lvfix 10×/s, lvplay_tapi.h set_tick). Akce = presne to, co dela menu
 * a klavesy uzivatele (Play s vybranym klipem, ▲▼ jiny klip, MENU konec) ⇒ test jde stejnou cestou jako user.
 * Krok = 1–3 useky (klip, pak prepnuti na dalsi). Usek: start ⇒ 6 s proudu ⇒ verdikt podle merenych hodnot:
 *   dekody a chyby (lvplay), PB2 RAW zobrazeneho slotu / LCD YUV, FX67 kam dekoder zapsal, NOUZOVY UKLID v PnnSUM,
 *   navrat LV (idle prehravace) po konci ⇒ OK / CHYBA (+ duvody), chybejici typ klipu ⇒ VYNECHANO.
 * Snimek LCD 360×240 UYVY na usek (ML/LOGS/T0RrSsU.YUV) ⇒ na PC tools/t0_yuv2png.py ⇒ vizualni kontrola (agent / user).
 * Log ML/LOGS/T0SUM.TXT (append): hlavicka s konfiguraci, „KROK …“ PRED akci (pri zamrznuti je videt kde), radek na usek, souhrn.
 * Menu otevrene za testu / konec LV ⇒ test prerusen. Bez lvplay (tapi = 0) se nespusti. UI anglicky, logy a komentare cesky.
 * ⚠️ ML snprintf umi jen %d %x %08x %s.
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <property.h>
#include <propvalues.h>
#include <config.h>
#include <bmp.h>
#include <vram.h>
#include <notify_box.h>
#include "../lvplay/lvplay_tapi.h"

#ifndef LVTEST_BUILD
#define LVTEST_BUILD "dev"
#endif

extern const struct lvplay_tapi *lvplay_get_tapi(int ver) __attribute__((weak));
static const struct lvplay_tapi *T = 0;

/* ── scenare T0 ── */
enum { C57 = 0, C57SD = 1, C41 = 2, CNAT = 3, NCAT };
static const char *const cat_name[NCAT] = { "5.7K CF", "5.7K+SD", "4.1K", "1080p" };
typedef struct { const char *name; int8_t c[3]; } t0_step_t;   /* kategorie klipu po sobe: 1. = Play, dalsi = prepnuti za proudu; -1 = konec */
static const t0_step_t t0_steps[] = {
    { "5.7K CF",                 { C57,   -1,    -1 } },
    { "5.7K CF znovu",           { C57,   -1,    -1 } },   /* odpoledne 09.10.: druhe pusteni = cerno */
    { "5.7K+SD",                 { C57SD, -1,    -1 } },
    { "5.7K+SD znovu",           { C57SD, -1,    -1 } },
    { "4.1K",                    { C41,   -1,    -1 } },
    { "4.1K znovu",              { C41,   -1,    -1 } },
    { "1080p -> 4.1K",           { CNAT,  C41,   -1 } },   /* rano 09.10.: rozsypany sum */
    { "5.7K -> 5.7K+SD -> 4.1K", { C57,   C57SD, C41 } },
};
#define T0_NSTEP ((int)COUNT(t0_steps))
#define SEG_MS   6000u    /* delka useku od rozjezdu proudu */
#define SNAP_MS  3000u    /* snimek LCD v useku */
#define START_TO 30000u   /* start / prepnuti (vcetne zmeny rezimu LV) */
#define END_TO   30000u   /* konec sezeni + navrat LV */
#define IDLE_MS  2000u    /* prehravac idle tak dlouho pred dalsim krokem */
#define SNAP_W 360u
#define SNAP_H 240u
#define SNAP_SZ (SNAP_W * SNAP_H * 2u)

static CONFIG_INT("lvtest.rounds", t0_rounds, 2);

enum { ST_OFF = 0, ST_ARM, ST_SCAN, ST_STEP, ST_IDLE_WAIT, ST_WAIT_STREAM, ST_RUN, ST_WAIT_END, ST_DONE };
static volatile int st = ST_OFF;
static uint32_t st_t = 0, seg_t = 0, idle_since = 0;
static int round_i = 0, step_i = 0, seg_i = 0, scan_i = 0, scan_n = 0;
static int cat_clip[NCAT]; static struct lvplay_tclip cat_info[NCAT];
static int n_ok = 0, n_fail = 0, n_skip = 0;
static char t0_stat[64] = "idle";
/* usek: stav na zacatku a konci, snimek */
static struct lvplay_tstat s0, s1;
static uint8_t *snap[3]; static int snap_have[3];
static int seg_pfile[3], seg_n = 0; static char seg_line[3][240]; static int seg_bad[3];

static void t0_log(const char *fmt, ...)
{
    char b[400]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    if (n <= 0) return;
    if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/T0SUM.TXT"); if (!f) return;
    FIO_WriteFile(f, b, n); FIO_CloseFile(f);
}
static void go(int s, uint32_t now) { st = s; st_t = now; }
static const char *const SEG[3] = { "A", "B", "C" };   /* T02: ML snprintf nezna znakovy format (T01: radky = 128× pismeno, nazvy snimku rozbite) */
static void go_end(uint32_t now) { idle_since = 0; go(ST_WAIT_END, now); }   /* konec sezeni + navrat LV */

/* snimek LCD: kazdy 2. radek, kazda 2. dvojice pixelu (UYVY 4 B) ⇒ 360×240 */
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
    char fn[32]; snprintf(fn, sizeof(fn), "ML/LOGS/T0R%dS%d%s.YUV", round_i + 1, step_i + 1, SEG[k]);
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
        keep = n >= 8 ? 8 : n; for (int i = 0; i < keep; i++) b[i] = b[n - keep + i];   /* presah hledaneho slova pres hranici bloku */
    }
    FIO_CloseFile(f); return hit;
}

/* ── verdikt useku z rozdilu stavu (s0 = po rozjezdu, s1 = po SEG_MS) ── */
enum { F_START = 1, F_FEWDEC = 2, F_DECERR = 4, F_RAW0 = 8, F_LCDBLACK = 16, F_NOSAMP = 32, F_EMERG = 64, F_END = 128 };
static void seg_eval(int k, int want, int fail_start)
{
    uint32_t dn = s1.dec_ok - s0.dec_ok, db = s1.dec_bad - s0.dec_bad, pn = s1.pb2_n - s0.pb2_n;
    uint32_t rz = s1.pb2_rzero - s0.pb2_rzero, lb = s1.pb2_lblack - s0.pb2_lblack, d = pn ? pn : 1u;
    int bad = fail_start ? F_START : 0;
    if (!fail_start) {
        if (dn < 30u) bad |= F_FEWDEC;
        if (db) bad |= F_DECERR;
        if (!pn) bad |= F_NOSAMP;
        if (rz) bad |= F_RAW0;
        if (pn && lb * 2u >= pn) bad |= F_LCDBLACK;
    }
    seg_bad[k] = bad; seg_pfile[k] = s1.pfile;
    snprintf(seg_line[k], sizeof(seg_line[k]), "%s %s %s %dx%d%s | P%02d | dek %d (%d.%d/s) chyb %d | PB2 %d vz.: RAW prum %d lok %d prazdnych %d | LCD Y %d lok %d cernych %d | W %d/%d",
             SEG[k], cat_name[want], cat_info[want].name, (int)cat_info[want].W, (int)cat_info[want].H, cat_info[want].span ? " +SD" : "", s1.pfile,
             (int)dn, (int)(dn * 1000u / SEG_MS), (int)(dn * 10000u / SEG_MS % 10u), (int)db, (int)pn,
             (int)((s1.pb2_ra - s0.pb2_ra) / d), (int)((s1.pb2_rl - s0.pb2_rl) / d), (int)rz,
             (int)((s1.pb2_ya - s0.pb2_ya) / d), (int)((s1.pb2_yl - s0.pb2_yl) / d), (int)lb, (int)s1.wr_rel, (int)s1.wr_exp);
}
static void reasons(int bad, char *o, int n)
{
    static const char *const nm[8] = { "nespustilo se", "malo dekodu", "chyby dekodu", "RAW prazdny (dekoder nezapsal)", "LCD cerne", "zadny vzorek PB2", "NOUZOVY UKLID", "LV se nevratilo" };
    int m = 0; o[0] = 0;
    for (int i = 0; i < 8; i++) if (bad & (1 << i)) m += snprintf(o + m, n - m, "%s%s", m ? ", " : "", nm[i]);
}
static void step_finish(int end_bad)
{
    int any = end_bad;
    for (int k = 0; k < seg_n; k++) {
        int e = pfile_emerg(seg_pfile[k]); if (e > 0) seg_bad[k] |= F_EMERG;
        if ((end_bad & F_END) && k == seg_n - 1) seg_bad[k] |= F_END;   /* nevraceni LV patri poslednimu useku */
        any |= seg_bad[k];
        char r[160]; reasons(seg_bad[k], r, sizeof(r));
        t0_log("   %s | %s%s\n", seg_line[k], seg_bad[k] ? "CHYBA: " : "OK", r);
        snap_write(k);
    }
    if (any) n_fail++; else n_ok++;
    t0_log("KROK %d/%d %s ⇒ %s\n", round_i * T0_NSTEP + step_i + 1, t0_rounds * T0_NSTEP, t0_steps[step_i].name, any ? "CHYBA" : "OK");
}

static void t0_free(void) { for (int k = 0; k < 3; k++) if (snap[k]) { free(snap[k]); snap[k] = 0; } }
static void t0_abort(const char *why, uint32_t now)
{
    if (st == ST_OFF || st == ST_DONE) return;
    if (T) T->quit();
    t0_log("PRERUSENO: %s (stav %d, kolo %d, krok %d, usek %d)\n", why, st, round_i + 1, step_i + 1, seg_i + 1);
    snprintf(t0_stat, sizeof(t0_stat), "aborted: %s", why);
    t0_free(); go(ST_OFF, now);
}
static void next_step(uint32_t now)
{
    step_i++;
    if (step_i >= T0_NSTEP) { step_i = 0; round_i++; }
    if (round_i >= t0_rounds) {
        t0_log("=== T0 VYSLEDEK: OK %d, CHYBA %d, VYNECHANO %d (z %d kroku) ⇒ %s ===\n", n_ok, n_fail, n_skip, t0_rounds * T0_NSTEP, n_fail ? "NESTABILNI" : "VSE OK");
        snprintf(t0_stat, sizeof(t0_stat), "done: %d OK, %d FAIL, %d skipped", n_ok, n_fail, n_skip);
        NotifyBox(10000, "Autotest done: %d OK, %d FAIL, %d skipped", n_ok, n_fail, n_skip);
        t0_free(); go(ST_DONE, now); return;
    }
    go(ST_STEP, now);
}
static void seg_start(int k, uint32_t now)   /* Play (k = 0) nebo prepnuti na dalsi klip kroku */
{
    int c = t0_steps[step_i].c[k], idx = cat_clip[c];
    seg_i = k;
    if (k == 0) { if (!T->play(idx)) { struct lvplay_tstat s; T->stat(&s); t0_log("   play(%d) odmitnuto: %s\n", idx, s.why); } }
    else T->goto_clip(idx);
    go(ST_WAIT_STREAM, now);
}

static void t0_tick(uint32_t now)
{
    if (st == ST_OFF || st == ST_DONE) return;
    if (st != ST_ARM && gui_menu_shown()) { t0_abort("menu otevreno", now); return; }
    if (st != ST_ARM && !lv) { t0_abort("neni LiveView", now); return; }
    struct lvplay_tstat s; T->stat(&s);
    switch (st) {
    case ST_ARM:   /* po zavreni menu 3 s klid */
        if (gui_menu_shown()) { st_t = now; return; }
        if (now - st_t < 3000u) return;
        scan_n = T->clips(); scan_i = 0;
        for (int c = 0; c < NCAT; c++) cat_clip[c] = -1;
        go(ST_SCAN, now); return;
    case ST_SCAN: {   /* 1 hlavicka na tick (cteni karty v rl_task kratce) */
        if (scan_i < scan_n && scan_i < 60) {
            struct lvplay_tclip c;
            if (T->clip(scan_i, &c)) {
                int cat = c.kind == TK_57 ? (c.span ? C57SD : C57) : c.kind == TK_41 ? C41 : c.kind == TK_NAT ? CNAT : -1;
                if (cat >= 0 && cat_clip[cat] < 0) { cat_clip[cat] = scan_i; cat_info[cat] = c; }
            }
            scan_i++; return;
        }
        t0_log("\n=== T0 AUTOTEST prehravace (lvtest %s, tapi v%d) | kol %d x %d kroku | LV 6804 %x | klipu na karte %d | usek %d ms ===\n",
               LVTEST_BUILD, T->ver, t0_rounds, T0_NSTEP, (unsigned)shamem_read(0xC0F06804u), scan_n, (int)SEG_MS);
        for (int c = 0; c < NCAT; c++)
            t0_log("   %s: %s\n", cat_name[c], cat_clip[c] >= 0 ? cat_info[c].name : "NENI ⇒ kroky s nim VYNECHANY");
        t0_log("   kriteria: dek >= 30 za usek, 0 chyb, PB2 RAW ne prazdny (max > 0), LCD Y prum >= 8 v aspon polovine vzorku, bez NOUZOVY UKLID, LV zpet do %d s\n", (int)(END_TO / 1000u));
        for (int k = 0; k < 3; k++) { snap[k] = malloc(SNAP_SZ); snap_have[k] = 0; }
        if (!snap[0]) t0_log("   (bez snimku LCD: malloc %d B selhal)\n", (int)SNAP_SZ);
        round_i = 0; step_i = 0; n_ok = n_fail = n_skip = 0;
        go(ST_STEP, now); return; }
    case ST_STEP: {
        const t0_step_t *p = &t0_steps[step_i]; int miss = 0;
        for (int k = 0; k < 3 && p->c[k] >= 0; k++) if (cat_clip[(int)p->c[k]] < 0) miss = 1;
        if (miss) { n_skip++; t0_log("KROK %d/%d %s ⇒ VYNECHANO (chybi klip)\n", round_i * T0_NSTEP + step_i + 1, t0_rounds * T0_NSTEP, p->name); next_step(now); return; }
        snprintf(t0_stat, sizeof(t0_stat), "round %d step %d/%d: %s", round_i + 1, step_i + 1, T0_NSTEP, p->name);
        idle_since = 0; go(ST_IDLE_WAIT, now); return; }
    case ST_IDLE_WAIT:
        if (!s.idle) { idle_since = 0; if (now - st_t > END_TO) { t0_log("KROK %s: prehravac neni pripraven %d s: %s\n", t0_steps[step_i].name, (int)(END_TO / 1000u), s.why); n_fail++; next_step(now); } return; }
        if (!idle_since) { idle_since = now | 1u; return; }
        if (now - idle_since < IDLE_MS) return;
        seg_n = 0;
        t0_log("KROK %d/%d %s: start (klip %s)\n", round_i * T0_NSTEP + step_i + 1, t0_rounds * T0_NSTEP, t0_steps[step_i].name, cat_info[(int)t0_steps[step_i].c[0]].name);
        seg_start(0, now); return;
    case ST_WAIT_STREAM: {
        int want = cat_clip[(int)t0_steps[step_i].c[seg_i]];
        if (s.streaming && !s.switching && s.cur_clip == want) { s0 = s; seg_t = now; go(ST_RUN, now); return; }
        if (now - st_t > START_TO) {
            s0 = s1 = s; seg_eval(seg_i, t0_steps[step_i].c[seg_i], 1); seg_n = seg_i + 1;
            t0_log("   usek %s nespustil do %d s: %s (on %d req %d stream %d prep %d klip %d)\n", SEG[seg_i], (int)(START_TO / 1000u), s.why, s.on, s.req, s.streaming, s.switching, s.cur_clip);
            T->quit(); go_end(now); }
        return; }
    case ST_RUN:
        if (!s.streaming || s.cur_clip != cat_clip[(int)t0_steps[step_i].c[seg_i]]) {   /* proud skoncil sam */
            s1 = s; seg_eval(seg_i, t0_steps[step_i].c[seg_i], 0); seg_bad[seg_i] |= F_FEWDEC; seg_n = seg_i + 1;
            t0_log("   usek %s: proud skoncil sam po %d ms\n", SEG[seg_i], (int)(now - seg_t)); go_end(now); return; }
        if (!snap_have[seg_i] && now - seg_t >= SNAP_MS) snap_take(seg_i);
        if (now - seg_t < SEG_MS) return;
        s1 = s; seg_eval(seg_i, t0_steps[step_i].c[seg_i], 0); seg_n = seg_i + 1;
        if (seg_i < 2 && t0_steps[step_i].c[seg_i + 1] >= 0) { seg_start(seg_i + 1, now); return; }
        T->quit(); go_end(now); return;
    case ST_WAIT_END:   /* idle souvisle 500 ms = sezeni skoncilo a rezim LV je vracen */
        if (!s.idle) idle_since = 0; else if (!idle_since) idle_since = now | 1u;
        if (idle_since && now - idle_since >= 500u) { step_finish(0); next_step(now); return; }
        if (now - st_t > END_TO) { t0_log("   konec: LV se nevratilo do %d s: %s (on %d req %d)\n", (int)(END_TO / 1000u), s.why, s.on, s.req); step_finish(F_END); next_step(now); }
        return;
    }
}

/* ── menu ── */
static int t0_attach(void)   /* poradi initu modulu neni dane ⇒ pripojit i pozdeji (pri spusteni testu) */
{
    if (!T) { T = &lvplay_get_tapi ? lvplay_get_tapi(LVPLAY_TAPI_VER) : 0; if (T) T->set_tick(t0_tick); }
    return T != 0;
}
static MENU_SELECT_FUNC(t0_run_sel)
{
    if (!t0_attach()) { snprintf(t0_stat, sizeof(t0_stat), "needs lvplay (tapi v%d)", LVPLAY_TAPI_VER); return; }
    if (st != ST_OFF && st != ST_DONE) { t0_abort("zastaveno z menu", (uint32_t)get_ms_clock()); return; }
    snprintf(t0_stat, sizeof(t0_stat), "starting...");
    go(ST_ARM, (uint32_t)get_ms_clock());
    gui_stop_menu();
}
static MENU_UPDATE_FUNC(t0_upd)
{
    if (!t0_attach()) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Needs lvplay + lvfix modules.");
    MENU_SET_RINFO("%s", t0_stat);
}
static struct menu_entry lvtest_menu[] = {
    { .name = "LV autotest", .select = menu_open_submenu, .update = t0_upd,
      .help = "Automatic tests of the 1x3 MLV player (T0). Log: ML/LOGS/T0SUM.TXT + LCD snapshots.",
      .children = (struct menu_entry[]) {
        { .name = "Run T0 (player)", .select = t0_run_sel, .update = t0_upd,
          .help = "Plays every clip type on the card (5.7K CF, 5.7K+SD, 4.1K, 1080p), twice, with clip switches.",
          .help2 = "Point the camera at a detailed scene. ~4 min per round. Opening the menu aborts the test." },
        { .name = "Rounds", .priv = &t0_rounds, .min = 1, .max = 3, .help = "How many times the whole T0 sequence runs." },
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
