/*
 * lvdbg_mods.c — prijemce diagnostiky produktovych modulu mimo lvfix (FW1, 24.11.2026; F plan D5).
 *
 * Produkt (mlv_lite, silent/lossless, …) vystavuje jen hak (ukazatel na funkci, 0 = nic, 1 load + vetev); text, casy, soubory a pameti
 * pro mereni jsou tady v kitu. Formaty radku jsou bajtove stejne jako driv v produktu (cte je tools/*.py a lvdbg_lvfix.c).
 * Zapis na kartu jen pres branu lvfix fio_ok (pravidlo 2). Haky se volaji z uloh produktu ⇒ zadne cekani (pravidlo 4).
 * UI anglicky, komentare cesky. ⚠️ ML snprintf umi jen %d %x %08x %s.
 */

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <propvalues.h>
#include <raw.h>
#include <tasks.h>
#include <bmp.h>
#include <patch.h>
#include "../lvfix/lvfix_api.h"
#include "../ui/ui_dlog.h"
#include <edmac.h>
#include <mem.h>
#include "lvdbg_hfr8.h"

extern const struct lvfix_api *lvfix_get_api(int ver) __attribute__((weak));

static FILE *mods_fappend(const char *p)   /* brana lvfix (6 s po klavese zaznamu, za REC, po vypinaci nic) */
{
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    return (lf && lf->fio_ok()) ? FIO_CreateFileOrAppend(p) : 0;
}

/* ── mlv_lite MLVFIX5: raw detekce s opakovanim (driv RAWDET.TXT primo v mlv_lite) ── */
extern void (*mlvl_rawdet_hook)(int ok, int tries, int t0_ms) __attribute__((weak));
volatile uint32_t lvdbg_rd[6] = { 0 };   /* RECF2 (FX816): raw detect v RAM - soubor se 6 s po klavese REC nezapise (fio_ok): [0] volani, [1] FAIL, [2] posl ok, [3] posl pokusu, [4] posl ms, [5] posl t */
static void mods_rawdet(int rd_ok, int rd_n, int rd_t0)
{
    lvdbg_rd[0]++; if (!rd_ok) lvdbg_rd[1]++; lvdbg_rd[2] = (uint32_t)rd_ok; lvdbg_rd[3] = (uint32_t)rd_n; lvdbg_rd[4] = (uint32_t)(get_ms_clock() - rd_t0); lvdbg_rd[5] = (uint32_t)get_ms_clock();
    FILE *f = mods_fappend("ML/LOGS/RAWDET.TXT");
    if (!f) return;
    char b[200];
    int n = snprintf(b, sizeof(b), "t=%d raw detect %s tries %d ms %d | lv %d zoom %d raw_lv %d | raw %dx%d bpp %d buf %x | black %d\n",
        get_ms_clock(), rd_ok ? "OK" : "FAIL", rd_n, get_ms_clock() - rd_t0, lv ? 1 : 0, lv_dispsize, raw_lv_is_enabled(),
        raw_info.width, raw_info.height, raw_info.bits_per_pixel, (int)raw_info.buffer, raw_info.black_level);
    FIO_WriteFile(f, b, n);
    FIO_CloseFile(f);
}

/* ── silent/lossless RB1: kroky posledni komprese (driv lossless_seg v lossless.c). Ctenari beze zmeny: lvfix (rb_* kruh) a lvdbg_lvfix.c
 * (TTL5) maji weak odkazy na lossless_seg / lossless_seg_on ⇒ ted se vazi sem; bez kitu &lossless_seg == 0 (jako bez mlv_lite).
 * [0] po TTL_Prepare, [1] pred TTL_Start, [2] po TTL_Start, [3] po take_semaphore (probuzeni po CBR), [4] po TTL_Stop (us),
 * [5] W = TTL_Prepare cekal v zamku (LockEntry [2] = semafor cekani [R FF295494]), [6] poradi (+1 na konci), [7] run_prio ulohy v ocasu (readback FS5).
 * lossless_seg_on zapina lvfix v PREPARING / kit TTL5; latch pri PREPARED jako driv (`sg` na zacatku komprese). */
volatile uint32_t lossless_seg[8] = { 0 };
volatile uint32_t __attribute__((used, section(".data"))) lossless_seg_on = 0;
extern void (*lossless_stage_hook)(int stage, uint32_t arg) __attribute__((weak));
enum { LOSSLESS_STAGE_PREPARED, LOSSLESS_STAGE_START, LOSSLESS_STAGE_STARTED, LOSSLESS_STAGE_WOKEN, LOSSLESS_STAGE_STOPPED, LOSSLESS_STAGE_DONE };   /* = silent/lossless.h */
static uint32_t mods_sg = 0;
/* ── HFR8 (28.11.2026, memory research_2026_11_28_hfr_minus3_h2): hlidac sekce komprese v Canon 720p za REC (HFR 45–59.94: v ~10–45 % klipu
 * -3 u VSECH snimku jednoho bufferu; vystup bez hlavicky, na slotu entropicka data [M FX790]). Jen cteni: casy (us), CBR kodéru (lossless_cbr_t),
 * kanaly kodéru 0x11 (zapis) / 0x19 (cteni) — start / ukazatel / stav / pripojeni, stin C0F375B4 / C0F13068 (RABBIT jen shamem_read), smerovani
 * read conn 1 (C0F05024). Zaznam komprese se zatridi pri DALSI kompresi podle citacu mlv_lite (mlvl_h7 [4]/[5] komprese b0/b1, [10]/[11] -3).
 * Vypis radek LVR „HFR8“ (lvdbg_lvfix.c rl_write). Nic nezapisuje do HW, nic po vypinaci (za REC jen; compress_task). */
extern volatile uint32_t __attribute__((weak)) lossless_cbr_t;
extern volatile uint32_t __attribute__((weak)) mlvl_h7[16];
extern volatile uint32_t __attribute__((weak)) mlvl_h8[5];   /* HFR9: [2] vstup, [3] cislo snimku, [4] ocekavane bajty RD1 */
volatile struct hfr8_cls hfr8_c[4];
static struct { uint32_t act, ok, cbp, cbs, ts, out, wr1, a11, c1, c11, r375, r130, p11, cbw, c1w, c11w, r375w, r130w, run11;
                uint32_t in, fn, exp, a19, p19, st, ms[2], mw[2];
                uint32_t a4s, p4s, r4s, a4w, p4w, r4w; } h8;   /* HFR9; HFR10 slurp ch 4 at start / CBR */
static uint32_t h8_n[2], h8_e[2];
static uint32_t h9_pa[2], h9_ps[2][8], h9_old = 0;   /* HFR9: vzorky vstupu predchoziho snimku per adresa bufferu (2 zaznamy) */
static void h9_mask(uint32_t *m)   /* EDMAC kanaly 0..47: bezi (stav & 1) — jen cteni */
{
    m[0] = m[1] = 0;
    for (uint32_t ch = 0; ch < 48u; ch++) if (edmac_get_state(ch) & 1u) m[ch >> 5] |= 1u << (ch & 31u);
}
static uint32_t h9_stale(uint32_t in, uint32_t exp)   /* 8 vzorku po 16 B rovnomerne pres ctenou oblast; bit k = vzorek k stejny jako u predchoziho snimku TEHOZ bufferu */
{
    if (!in || exp < 4096u) return 0;
    uint32_t s[8];
    for (uint32_t k = 0; k < 8u; k++) {
        const volatile uint32_t *w = (const volatile uint32_t *)((((in & 0x1FFFFFFFu) + ((exp / 8u) * k + 64u)) & ~15u) | 0x40000000u);
        s[k] = w[0] ^ (w[1] << 7 | w[1] >> 25) ^ (w[2] << 13 | w[2] >> 19) ^ (w[3] << 21 | w[3] >> 11);
    }
    int e = h9_pa[0] == in ? 0 : h9_pa[1] == in ? 1 : -1;
    uint32_t m = 0;
    if (e >= 0) { for (uint32_t k = 0; k < 8u; k++) if (s[k] == h9_ps[e][k]) m |= 1u << k; }
    else { e = (int)h9_old; h9_old ^= 1u; h9_pa[e] = in; m = 0x100u; }   /* 0x100 = bez predchoziho vzorku (1. snimek bufferu) */
    for (uint32_t k = 0; k < 8u; k++) h9_ps[e][k] = s[k];
    return m;
}
static void hfr8_class(void)   /* predchozi zaznam podle citacu mlv_lite (h7_note po navratu kompresi zvysi [4+b], pri -3 i [10+b]) */
{
    if (&mlvl_h7[0] == 0) return;
    const uint32_t n0 = mlvl_h7[4], n1 = mlvl_h7[5], e0 = mlvl_h7[10], e1 = mlvl_h7[11];
    if (h8.ok) {
        int b = -1;
        if (n0 == h8_n[0] + 1u && n1 == h8_n[1]) b = 0; else if (n1 == h8_n[1] + 1u && n0 == h8_n[0]) b = 1;   /* jinak novy klip (reset citacu) */
        if (b >= 0) {
            const int bad = (b ? e1 != h8_e[1] : e0 != h8_e[0]) ? 1 : 0;
            volatile struct hfr8_cls *c = &hfr8_c[2 * b + bad];
            const int32_t d = (int32_t)(h8.cbw - h8.ts);
            if (h8.cbw != h8.cbs && d > 0) { const uint32_t u = (uint32_t)d; c->dsum += u; if (!c->dmin || u < c->dmin) c->dmin = u; if (u > c->dmax) c->dmax = u; c->ld = u; }
            else { c->nocbr++; c->ld = 0; }
            if (h8.cbs != h8.cbp) c->cbrpre++;
            if (((h8.a11 ^ h8.wr1) & 0x1FFFFFFFu) != 0u) c->amis++;
            if ((int32_t)(h8.p11 - h8.a11) <= 0) c->wneg++;
            if (h8.r375w != h8.r375) c->r375++;
            if (h8.r130w != h8.r130) c->r130++;
            if (h8.c1w != h8.c1) c->c1++;
            if (h8.c11w != h8.c11) c->c11++;
            if (h8.run11) c->run11++;
            c->la11 = h8.a11; c->lp11 = h8.p11; c->lout = h8.out; c->lwr1 = h8.wr1; c->lc1 = h8.c1; c->lc11 = h8.c11; c->l375 = h8.r375; c->l130 = h8.r130;
            /* HFR9 */
            c->lin = h8.in; c->inlo |= h8.in & 0xFFFu; if (h8.fn & 1u) c->fodd++;
            if ((int32_t)(h8.p11 - h8.a11) > 0) { c->wsum += h8.p11 - h8.a11; c->wn++; }
            c->lrd = h8.p19 - h8.a19; c->lexp = h8.exp; if (h8.exp && c->lrd + 64u < h8.exp) c->rdinc++;
            if (!(h8.st & 0x100u)) { if (h8.st & 0xFFu) c->stany++; if ((h8.st & 0xFFu) == 0xFFu) c->stall++; c->stmask |= h8.st & 0xFFu; }
            {   /* HFR10: slurp ch 4 progress in permille of the raw frame (pointer - address); only while it targets the same buffer at both points */
                const uint32_t fs = raw_info.frame_size > 0 ? (uint32_t)raw_info.frame_size : 0u;
                if (((h8.a4s ^ h8.in) & 0x1FFFFFFFu) == 0u) c->s4same++;
                if (h8.r4s) c->s4rs++;
                if (h8.r4w) c->s4rw++;
                if (fs && ((h8.a4s ^ h8.a4w) & 0x1FFFFFFFu) == 0u) {
                    const int32_t ds = (int32_t)((h8.p4s & 0x1FFFFFFFu) - (h8.a4s & 0x1FFFFFFFu)), dw = (int32_t)((h8.p4w & 0x1FFFFFFFu) - (h8.a4w & 0x1FFFFFFFu));
                    const uint32_t k = fs / 1000u ? fs / 1000u : 1u;   /* 32-bit: no 64-bit division helper in modules */
                    const uint32_t ps = ds <= 0 ? 0u : (uint32_t)ds / k, pw = dw <= 0 ? 0u : (uint32_t)dw / k;
                    if (!c->s4n) { c->s4mins = c->s4maxs = ps; c->s4minw = c->s4maxw = pw; }
                    c->s4ps += ps; c->s4pw += pw; c->s4n++;
                    if (ps < c->s4mins) c->s4mins = ps;
                    if (ps > c->s4maxs) c->s4maxs = ps;
                    if (pw < c->s4minw) c->s4minw = pw;
                    if (pw > c->s4maxw) c->s4maxw = pw;
                }
                c->ls4a = h8.a4s;
            }
            for (int i = 0; i < 2; i++) {
                if (!c->n) { c->sand[i] = h8.ms[i]; c->wand[i] = h8.mw[i]; }
                c->sor[i] |= h8.ms[i]; c->sand[i] &= h8.ms[i]; c->wor[i] |= h8.mw[i]; c->wand[i] &= h8.mw[i];
            }
            c->n++;
        }
    }
    h8.ok = 0; h8_n[0] = n0; h8_n[1] = n1; h8_e[0] = e0; h8_e[1] = e1;
}
static void hfr8_stage(int stage, uint32_t arg)   /* compress_task: jen cist a ulozit */
{
    if (stage == LOSSLESS_STAGE_PREPARED) {
        hfr8_class();
        h8.act = (video_mode_resolution == 1 && RECORDING && &lossless_cbr_t != 0 && &mlvl_h8[0] != 0) ? 1u : 0u;
        if (h8.act) h8.cbp = lossless_cbr_t;
        return;
    }
    if (!h8.act) return;
    switch (stage) {
    case LOSSLESS_STAGE_START:   h8.cbs = lossless_cbr_t; h8.ts = arg; h8.out = mlvl_h8[0]; h8.wr1 = mlvl_h8[1];
                                 h8.in = mlvl_h8[2]; h8.fn = mlvl_h8[3]; h8.exp = mlvl_h8[4]; h8.st = h9_stale(h8.in, h8.exp); h9_mask(h8.ms);   /* HFR9 */
                                 h8.a4s = edmac_get_address(4); h8.p4s = edmac_get_pointer(4); h8.r4s = edmac_get_state(4) & 1u; break;   /* HFR10 */
    case LOSSLESS_STAGE_STARTED: h8.a11 = edmac_get_address(0x11); h8.c11 = edmac_get_connection(0x11, EDMAC_DIR_WRITE); h8.c1 = shamem_read(0xC0F05024u);
                                 h8.r375 = shamem_read(0xC0F375B4u); h8.r130 = shamem_read(0xC0F13068u); break;
    case LOSSLESS_STAGE_WOKEN:   h8.p11 = edmac_get_pointer(0x11); h8.cbw = lossless_cbr_t; h8.run11 = edmac_get_state(0x11) & 1u;
                                 h8.c11w = edmac_get_connection(0x11, EDMAC_DIR_WRITE); h8.c1w = shamem_read(0xC0F05024u);
                                 h8.a19 = edmac_get_address(0x19); h8.p19 = edmac_get_pointer(0x19); h9_mask(h8.mw);   /* HFR9: cteni RD1, kanaly pri CBR */
                                 h8.a4w = edmac_get_address(4); h8.p4w = edmac_get_pointer(4); h8.r4w = edmac_get_state(4) & 1u;   /* HFR10 */
                                 h8.r375w = shamem_read(0xC0F375B4u); h8.r130w = shamem_read(0xC0F13068u); h8.ok = 1; break;
    }
}
static void mods_lossless_stage(int stage, uint32_t arg)   /* compress_task: jen ulozit a vratit */
{
    hfr8_stage(stage, arg);   /* HFR8 (jen Canon 720p za REC) */
    if (stage == LOSSLESS_STAGE_PREPARED) mods_sg = lossless_seg_on;
    if (!mods_sg) return;
    switch (stage) {
    case LOSSLESS_STAGE_PREPARED: lossless_seg[0] = (uint32_t)get_us_clock(); lossless_seg[5] = arg ? 1u : 0u; break;
    case LOSSLESS_STAGE_START:    lossless_seg[1] = arg; break;
    case LOSSLESS_STAGE_STARTED:  lossless_seg[2] = (uint32_t)get_us_clock(); break;
    case LOSSLESS_STAGE_WOKEN:    lossless_seg[3] = (uint32_t)get_us_clock(); break;
    case LOSSLESS_STAGE_STOPPED:  lossless_seg[4] = (uint32_t)get_us_clock(); lossless_seg[7] = (uint32_t)current_task->run_prio; break;
    case LOSSLESS_STAGE_DONE:     lossless_seg[6]++; break;
    }
}

/* ── jadro KEY1: kruh poslednich 64 GUI udalosti VSECH typu (moduly vidi jen typ 0), driv primo v jadre (gui.c). Jadro vola hak z GUI ulohy
 * ⇒ jen ulozit (pravidlo 4). Ctenar beze zmeny: lvdbg_lvfix.c kib_ov_tick (radky KEY1 pri otevreni ML menu, tools/check_ui2.py) — weak
 * odkazy kib_evr / kib_evn se vazi sem. Kruh plni hak az od initu lvdbg (driv od startu GUI ulohy; KEY1 vypisuje udalosti pred ML menu). */
struct kib_ev { int ms, type, param, obj, arg; };   /* = lvdbg_lvfix.c */
struct kib_ev kib_evr[64] = { { 0 } };
volatile uint32_t kib_evn = 0;
extern void (*kib_gui_event_hook)(int type, int param, int obj, int arg) __attribute__((weak));
static void mods_gui_event(int type, int param, int obj, int arg)
{
    if (type == 2 && param == 0x36) return;   /* KEY1b: typ 2 / 0x36 chodi ~16x/s (FX378 [M]) a vytlacil by vse ostatni */
    struct kib_ev *k = &kib_evr[kib_evn & 63];
    k->ms = get_ms_clock(); k->type = type; k->param = param; k->obj = obj; k->arg = arg;
    kib_evn++;
}

/* ── ui: radky UI.TXT „ui“ (ui_log) a „qm1“ (qm_log) + sonda volnych slotu patchu (FX177), driv primo v ui.mo. Format doslova z ui.c / qmenu.c;
 * buffery a oriznuti jako drive (ui 640 B na zasobniku, qm1 800 B static). ui vola log jen po ready() (brana lvfix), argumenty v poradi formatu. */
static const char mods_fmt_ui[] = "ui %s | %s | KONFIG cbars %d | patch 0x%08x ret %d (ROM 0x%08x) | dlg 0x%08x laid %d | hid %d ext %d mfail %d | HS1 bbar %d (aplik %d) patch ret %d (0x%08x) dlg 0x%08x disp %d win_vis %d infotype %d | FX177 sloty volne %d | RB1 rec jas %d user %d lcdmode %d lvl %d zvyseni %d navratu %d po startu %d | KEY5 mody Q/RATE/Cre/x2 %d/%d/%d/%d videno %d/%d/%d/%d akci %d/%d/%d/%d posl akce %d stav %d gd_btn %d x2 hit %d miss %d qm %d whl %d | QM1 quick %d polozek %d presetu %d | t %d ms\n";
static const char mods_fmt_qm1[] = "qm1 %s | %s | polozek %d presetu %d | otevreni %d odmitnuto %d spolknuto %d fronta plna %d | zavreni rate/menu/play/q/info/rec/lost/mode/cfg %d/%d/%d/%d/%d/%d/%d/%d/%d | zmeny Mode/Res/AR/FR/Av/Tv/ISO/WB/DISO/Bits/GD/Zeb/Peak/FC/Hist/Crop %d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d | SET %d stejny %d aplikace %d bez restartu %d nelze %d posl radek %d ret %d %d ms crop %d/%d ms | config ulozeni %d (%d ms) odlozeno %d ceka %d autosave %d | kresleni %d smazano %d kryt %d | stav polozka %d radek %d vyber %d fps %d av %d iso %d shut %d kelvin %d wb %d diso %d bits %d fire %d zdravy %d zoom %d | t %d ms\n";
static const char mods_fmt_bz1[] = "bz1 %s | %s | Half-shutter Zoom %d uroven %d (1 = 10x) | BUSY patch 0x%08x ret %d | olc54 %d olc15 %d (olc54 1 = BUSY) | uvodni obrazovka konec %d | sloty volne %d | stisk %d | t %d ms\n";
static int mods_ui_ready(void)
{
    const struct lvfix_api *lf = &lvfix_get_api ? lvfix_get_api(LVFIX_API_VER) : 0;
    return lf && lf->fio_ok();
}
static void mods_ui_write(const char *b, int n)
{
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/UI.TXT");
    if (f) { FIO_WriteFile(f, (void *)b, n); FIO_CloseFile(f); }
}
static void mods_ui_log(int id, ...)
{
    va_list ap;
    va_start(ap, id);
    if (id == UI_DL_UI) {
        char b[640];
        int n = vsnprintf(b, sizeof(b) - 1, mods_fmt_ui, ap);   /* = snprintf(b, sizeof(b), …) v ML (stdio.c) */
        if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
        mods_ui_write(b, n);
    } else if (id == UI_DL_BZ1) {   /* BZ1 (28.11.): Canon BUSY pri pulstisku Zoom */
        char b[300];
        int n = vsnprintf(b, sizeof(b) - 1, mods_fmt_bz1, ap);
        if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
        mods_ui_write(b, n);
    } else if (id == UI_DL_QM1) {
        static char b[800];
        int n = vsnprintf(b, sizeof(b) - 1, mods_fmt_qm1, ap);
        if (n > (int)sizeof(b) - 1) n = sizeof(b) - 1;
        mods_ui_write(b, n);
    }
    va_end(ap);
}
static struct ui_dlog mods_ui;
static uint32_t mods_ui_probe[32];
static void mods_ui_init_done(void)   /* FX177: ui init (nacita se posledni) ⇒ volne sloty tabulky patchu (MAX_PATCHES 32) sondou na vlastni RAM, hned vratit */
{
    int n = 0;
    for (; n < 32; n++) if (patch_memory((uintptr_t)&mods_ui_probe[n], 0, 1, "ui: slot probe") != 0) break;
    for (int i = 0; i < n; i++) unpatch_memory((uintptr_t)&mods_ui_probe[i]);
    mods_ui.slots_free = n;
}
static struct ui_dlog mods_ui = { .ready = mods_ui_ready, .log = mods_ui_log, .init_done = mods_ui_init_done, .slots_free = -1 };
extern struct ui_dlog *ui_dl __attribute__((weak));

void lvdbg_lvplay_init(void);   /* lvdbg_lvplay.c: souhrn PnnSUM a PLWAIT prehravace */

/* volano z lvdbg_init (lvdbg.c) */
void lvdbg_mods_init(void)
{
    lvdbg_lvplay_init();
    if (&mlvl_rawdet_hook) mlvl_rawdet_hook = mods_rawdet;
    if (&lossless_stage_hook) lossless_stage_hook = mods_lossless_stage;
    if (&kib_gui_event_hook) kib_gui_event_hook = mods_gui_event;
    if (&ui_dl) ui_dl = &mods_ui;
}
