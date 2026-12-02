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
static void mods_lossless_stage(int stage, uint32_t arg)   /* compress_task: jen ulozit a vratit */
{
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
