/* TK2 (16.11.2026) — ULOHY A CPU ZA LV I ZA RAW REC (jen debug kit lvdbg; produkt beze zmeny).
 * Jadro ML tskmon za RAW REC nemeri (src/tskmon.c:328–334 „full speed“)
 * ⇒ vlastni retezeny task_dispatch_hook (precedent FX54 ts_hook, bezel na kamere): pri kazdem prepnuti pricte cas od minuleho prepnuti uloze,
 * ktera do ted bezela (casovac DIGIC 20 b us C0242014 = tentyz zdroj jako tskmon). Cas preruseni (ISR, napr. VD tik AEWB) dostane prerusena
 * uloha (5D3 bez ISR haku). Odber 1×/s z ticku rl_task (10×/s) pod cli; okna:
 *   W0 LV klid 10 s (1× za boot, LV ≥ 5 s bez REC / menu), W1 REC 0–3 s, W2 REC 3 s → konec (+ posledni cela s, max za s), W3 po REC 8 s (od 1,5 s po obnove LV),
 *   W4 okno KROKU lvtest (FX874: start / stop lvdbg_tk2_step, mimo REC; souhrn vraci lvtest do T2 logu, na kartu nic).
 * Snimky tabulek (VD callbacky 0x56734, cleny dirigenta LV 0x46380/0x46398/0x463B0, handle AEWB / lvface) ve W0, REC +3 s, W3 +3 s.
 * Zivost FaceYuv: 10×/s soucet 4 × 16 B na 0x544C4000 (+0x8000 k), zmena = zivy zapis lvface/EEKO FACE.
 * Pravidla: za REC nic na kartu (radky klipu az po W3, jen pres fio_ok, ne po vypinaci); po udalosti vypinace hak = jen pruchod (*pwr), tick lvfix
 * po vypinaci nevola; zadna nova uloha, zadny patch kodu (task_dispatch_hook = exportovany RAM ukazatel jadra), jen cteni RAM + casovace. */
#include <module.h>
#include <dryos.h>
#include <tasks.h>
#include <propvalues.h>
#include <menu.h>
#include "../mlv_lite/mlvl_diag.h"   /* telemetrie mlv_lite: mlvl_xxx = makra nad mlvl_get_diag() */

#ifndef LVDBG_BUILD
#define LVDBG_BUILD "dev"
#endif
extern unsigned int task_max;
extern int is_taskid_valid(int hidden, int task_id, void *task_attr);

volatile int tk2_en = 0;   /* polozka menu „Task CPU (TK2)“ — vychozi VYP (FX643: ladici hak jen kdyz se meri; lvtest ho zapne na dobu T2), bez CONFIG */

#define TK2_N 128u
#define TK2_TIMER (*(volatile uint32_t *)0xC0242014u)
static void (*tk2_prev)() = 0;
static volatile uint32_t tk2_inst = 0, tk2_on = 0, tk2_t = 0, tk2_id = TK2_N - 1u, tk2_sw = 0, tk2_acc[TK2_N], tk2_wk[TK2_N];   /* tk2_wk = probuzeni (prepnuti NA ulohu) */
static const volatile uint32_t *tk2_pwr = 0;

/* DS3 (FX1101): while lvfix decodes inside DEC_START (lvfix_ds_trp != 0, layout in lvfix.c DS1_TR): who gets the CPU.
 * Dispatcher context (IRQ off): RAM writes into the lvfix record only, 2 searches over 16 slots. */
extern volatile uint32_t *volatile lvfix_ds_trp __attribute__((weak));
static uint32_t ds3_nm(const struct task *n)
{
    uint32_t v = 0;
    if (n && n->name) for (int i = 0; i < 4 && n->name[i]; i++) v |= (uint32_t)(uint8_t)n->name[i] << (8 * i);
    return v;
}
static volatile uint32_t *ds3_slot(volatile uint32_t *p, uint32_t id)
{
    for (int i = 0; i < 16; i++) { volatile uint32_t *s = &p[4 + 3 * i]; if (s[0] == id) return s; if (!s[0]) { s[0] = id; return s; } }
    return 0;
}
static void ds3_rec(const struct task *n, uint32_t t)
{
    volatile uint32_t *const p = lvfix_ds_trp;
    if (!p) return;
    const uint32_t id = n ? n->taskId : 0xFFFFFFFFu, nm = ds3_nm(n);
    volatile uint32_t *s = ds3_slot(p, p[3]);
    if (s) s[2] += (t - p[2]) & 0xFFFFFu;
    s = ds3_slot(p, id);
    if (s) s[1] = nm;
    const uint32_t k = p[0]++;
    if (k < 48u) { p[4 + 48 + 2 * k] = ((t - p[1]) & 0xFFFFFu) << 12 | (id & 0xFFFu); p[4 + 48 + 2 * k + 1] = nm; }
    p[2] = t; p[3] = id;
}
static void tk2_disp(void *a, void *b, void *c)   /* dispecer DryOS (IRQ vypnute): jen registry + 1 cteni casovace */
{
    if (tk2_prev) ((void (*)(void *, void *, void *))tk2_prev)(a, b, c);   /* jadro (tskmon) / jiny hak */
    if (!tk2_on || *tk2_pwr) return;   /* po 1. udalosti vypinace jen pruchod (pravidlo 1) */
    const uint32_t t = TK2_TIMER;
    tk2_acc[tk2_id] += (t - tk2_t) & 0xFFFFFu; tk2_t = t;
    const struct task *n = current_task;   /* FX643: 5D3 = stary DryOS ⇒ 1. arg haku je context**, dalsi uloha v HIJACK_TASK_ADDR = current_task (boot-hack.c:225, FX54 ts_hook) */
    tk2_id = n ? (n->taskId & (TK2_N - 1u)) : (TK2_N - 1u); tk2_sw++; tk2_wk[tk2_id]++;
    if (&lvfix_ds_trp) ds3_rec(n, t);
    (void)a;
}

typedef struct { uint32_t sum[TK2_N], wk[TK2_N]; uint32_t us, sw, sec, fy_chg, fy_n; } tk2_win_t;
static tk2_win_t tk2_w[5];   /* W0..W3 klip, W4 okno kroku lvtest (FX874) */
static volatile uint32_t tk2_sarm = 0;   /* W4 ozbrojene (lvdbg_tk2_step) */
static uint32_t tk2_last[TK2_N], tk2_max[TK2_N], tk2_lastsw = 0, tk2_lastus = 0, tk2_loc[TK2_N], tk2_lwk[TK2_N];
#define TK2_SNW 37
static uint32_t tk2_sn[3][TK2_SNW]; static int tk2_snh[3];   /* 0 LV (W0), 1 REC +3 s, 2 po REC (W3 +3 s) */
static uint32_t tk2_ts = 0, tk2_clip = 0, tk2_rec = 0, tk2_rt0 = 0, tk2_rt1 = 0, tk2_pend = 0, tk2_lvt = 0, tk2_w0done = 0, tk2_w0t = 0, tk2_lost = 0, tk2_fy = 0, tk2_hdr = 0;
static int tk2_prevst = 0;   /* stav pri minulem odberu: 1 LV klid, 2 REC, 0 jine */
static char tk2_b[640];   /* VD radek ~480 znaku nejhur */

static int tk2_ram(uint32_t a) { return a >= 0x1000u && a < 0x20000000u && !(a & 3u); }
/* TK2b (FX704): jmeno + priorita uloh zachycene ZA REC (1×/s, jen nove ulohy s nenulovym casem) — zapisovace mlv_lite raw_rec_task (0x19/0x1A) po REC zaniknou,
 * jmeno pri zapisu po REC pak bylo „?“ (FX700/FX702 ~2–3 % CPU bez jmena). 128 × 16 B + 128 B .bss; nuluje start REC. */
static char tk2_nm[TK2_N][16]; static uint8_t tk2_np[TK2_N];
static void tk2_names(void)   /* tk2_tick ve REC po odberu (tk2_loc platne): RAM cteni tabulky uloh, zadny zapis mimo vlastni pole */
{
    for (uint32_t i = 1; i < TK2_N; i++) {
        if (!tk2_loc[i] || tk2_nm[i][0]) continue;
        struct task_attr_str ta; const int ok = is_taskid_valid(1, (int)i, &ta) == 0; const char *n = (ok && ta.name) ? (const char *)ta.name : "?";
        int j = 0; for (; j < 15 && n[j]; j++) tk2_nm[i][j] = n[j]; tk2_nm[i][j] = 0; tk2_np[i] = ok ? (uint8_t)ta.pri : 0xFFu; }
}
static const char *tk2_name(uint32_t i)   /* ziva jmeno; zanikla uloha ⇒ jmeno zachycene za REC */
{
    const char *n = get_task_name_from_id((int)i);
    return (n && n[0] && strcmp(n, "?")) ? n : (tk2_nm[i][0] ? tk2_nm[i] : "?");
}
static int tk2_sost(uint32_t x, int via_c)   /* stav automatu DryOS (−1 = neplatny objekt); via_c: x je ctx a objekt je MEM(x + 0xC) */
{
    if (via_c) { if (!tk2_ram(x)) return -1; x = MEM(x + 0xCu); }
    if (!tk2_ram(x) || MEM(x) != MEM(0x22F08u)) return -1;
    return (int)MEM(x + 0x1Cu);
}
static void tk2_snap(int k)
{
    uint32_t *s = tk2_sn[k]; int i = 0;
    for (int j = 0; j < 10; j++) s[i++] = MEM(0x56734u + 4u * j);   /* RegisterVDInterruptCBR FF33FB4C: 5 × { cb, arg } */
    for (int j = 0; j < 18; j++) s[i++] = MEM(0x46380u + 4u * j);   /* dirigent LV FF17B548: obj 0x46380 / notify 0x46398 / cb 0x463B0, 6 clenu [R agent C] */
    s[i++] = MEM(0x26280u); s[i++] = MEM(0x292CCu); s[i++] = MEM(0x25FA4u); s[i++] = MEM(0x24354u); s[i++] = MEM(0x25F94u);   /* VD handle AEWB / lvface, ctx A / lvface */
    /* SMS1 (agent A §8): stav automatu = so+0x1C, so = stavovy objekt tridy MEM(0x22F08) (jako 0x17A74); Gmt MEM(0x26280)+0xC, AEWB MEM(0x24354)+0xC, lvface MEM(0x25F94) a MEM(0x240F4)+0xC */
    s[i++] = (uint32_t)tk2_sost(MEM(0x26280u), 1); s[i++] = (uint32_t)tk2_sost(MEM(0x24354u), 1); s[i++] = (uint32_t)tk2_sost(MEM(0x25F94u), 0); s[i++] = (uint32_t)tk2_sost(MEM(0x240F4u), 1);
    tk2_snh[k] = 1;
}
static uint32_t tk2_fysum(void) { uint32_t s = 0; for (uint32_t k = 0; k < 4u; k++) for (uint32_t j = 0; j < 4u; j++) s += MEM(0x544C4000u + k * 0x8000u + 4u * j); return s; }
static void tk2_wreset(tk2_win_t *w) { memset(w, 0, sizeof(*w)); }
static void tk2_add(tk2_win_t *w, uint32_t us, uint32_t sw) { for (uint32_t i = 0; i < TK2_N; i++) { w->sum[i] += tk2_loc[i]; w->wk[i] += tk2_lwk[i]; } w->us += us; w->sw += sw; w->sec++; }
static uint32_t tk2_ps(uint32_t v, uint32_t us)   /* us za s = v / (us / 1e6) bez 64 b deleni */
{
    const uint32_t k = us / 1000u; if (!k) return 0;
    return v / k * 1000u + (v % k) * 1000u / k;
}
/* jmena: Canon velka pismena (+ idle, systemtask), ML mala (tasks.c:295); zapisovace / komprese zvlast */
static int tk2_kind(const char *nm)
{
    if (!nm || !nm[0] || nm[0] == '?') return 3;
    if (!strcmp(nm, "idle") || !strcmp(nm, "PowerMgr")) return 0;
    if (!strcmp(nm, "raw_rec_task") || !strcmp(nm, "compress_task")) return 2;
    if (nm[0] >= 'a' && nm[0] <= 'z' && strcmp(nm, "systemtask")) return 1;
    return 3;
}
static void tk2_cls(const tk2_win_t *w, uint32_t *o)   /* o[0] idle, [1] PowerMgr, [2] ML, [3] zapis, [4] Canon (us za s) */
{
    uint32_t a[5] = { 0, 0, 0, 0, 0 };
    for (uint32_t i = 1; i < TK2_N; i++) { if (!w->sum[i]) continue;
        const char *nm = tk2_name(i); const int k = tk2_kind(nm);   /* TK2b: zanikle zapisovace driv „?“ ⇒ trida Canon (zapis podhodnocen ~2–3 %) */
        if (k == 0) a[strcmp(nm, "idle") ? 1 : 0] += w->sum[i]; else a[k == 1 ? 2 : k == 2 ? 3 : 4] += w->sum[i]; }
    a[4] += w->sum[0];
    for (int k = 0; k < 5; k++) o[k] = tk2_ps(a[k], w->us);
}
static void tk2_line(FILE *f, int m) { if (m > (int)sizeof(tk2_b) - 1) m = (int)sizeof(tk2_b) - 1; if (m > 0) FIO_WriteFile(f, tk2_b, (size_t)m); }
static void tk2_top(FILE *f, const char *tag, uint32_t clip, const uint32_t *v, const uint32_t *wk, uint32_t us, int rows)   /* nejvetsi ulohy (us za s [/ probuzeni za s]), 8 na radek */
{
    uint8_t used[TK2_N]; memset(used, 0, sizeof(used));
    for (int r = 0; r < rows; r++) {
        int m = snprintf(tk2_b, sizeof(tk2_b), "TK2 %s klip %d r%d:", tag, (int)clip, r + 1), q = 0;
        for (; q < 8; q++) {
            uint32_t bi = 0, bv = 0; for (uint32_t i = 0; i < TK2_N; i++) if (!used[i] && v[i] > bv) { bv = v[i]; bi = i; }
            if (!bv) break;
            used[bi] = 1;
            if (wk) m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " %d=%s:%d/%d", (int)bi, bi ? tk2_name(bi) : "?", (int)tk2_ps(bv, us), (int)tk2_ps(wk[bi] * 1000u, us) / 1000);
            else m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " %d=%s:%d", (int)bi, bi ? tk2_name(bi) : "?", (int)tk2_ps(bv, us));
            if (m > (int)sizeof(tk2_b) - 48) break; }
        if (!q) break;   /* TK2b: zadna dalsi uloha s nenulovym casem ⇒ prazdny radek nepsat */
        m += snprintf(tk2_b + m, sizeof(tk2_b) - m, "\n"); tk2_line(f, m); }
}
static void tk2_wline(FILE *f, int k, uint32_t now)
{
    const tk2_win_t *w = &tk2_w[k]; uint32_t c[5]; tk2_cls(w, c);
    const uint32_t ms = w->us / 1000u;
    const uint32_t idl = (c[0] + c[1]) > 1000000u ? 1000000u : (c[0] + c[1]);
    const uint32_t h = &mlvl_bst[0] ? mlvl_bst[1] : 0u;
    int m = snprintf(tk2_b, sizeof(tk2_b), "TK2 W%d klip %d t=%d: %d ms (%d s), prepnuti %d (%d/s), busy %d promile, idle %d PowerMgr %d us/s, ML %d us/s, zapis+komprese %d us/s, Canon %d us/s | hacks small %d more %d\n",
                     k, (int)tk2_clip, (int)now, (int)ms, (int)w->sec, (int)w->sw, (int)(w->sec ? tk2_ps(w->sw, w->us) : 0), (int)((1000000u - idl) / 1000u), (int)c[0], (int)c[1], (int)c[2], (int)c[3], (int)c[4],
                     h ? (int)((h >> 8) & 0xFFu) : -1, h ? (int)((h >> 16) & 0xFFu) : -1);
    tk2_line(f, m);
    if (w->sec) { char tg[4] = { 'T', (char)('0' + k), 0, 0 }; tk2_top(f, tg, tk2_clip, w->sum, w->wk, w->us, k == 1 ? 2 : k == 2 ? 6 : 4); }   /* TK2b: vsechny ulohy (W2 az 48, W3 32, W1 16; driv 16/16/8) */
}
static void tk2_vdline(FILE *f, int k)
{
    if (!tk2_snh[k]) return;
    const uint32_t *s = tk2_sn[k];
    int m = snprintf(tk2_b, sizeof(tk2_b), "TK2 VD klip %d %s: cb/arg %x/%x %x/%x %x/%x %x/%x %x/%x", (int)tk2_clip, k == 0 ? "LV" : k == 1 ? "REC3s" : "poREC",
                     (int)s[0], (int)s[1], (int)s[2], (int)s[3], (int)s[4], (int)s[5], (int)s[6], (int)s[7], (int)s[8], (int)s[9]);
    m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " | LV obj %x %x %x %x %x %x", (int)s[10], (int)s[11], (int)s[12], (int)s[13], (int)s[14], (int)s[15]);
    m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " ntf %x %x %x %x %x %x", (int)s[16], (int)s[17], (int)s[18], (int)s[19], (int)s[20], (int)s[21]);
    m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " cb %x %x %x %x %x %x", (int)s[22], (int)s[23], (int)s[24], (int)s[25], (int)s[26], (int)s[27]);
    m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " | 26280 %x | aewb h %x face h %x | ctx 24354 %x 25F94 %x", (int)s[28], (int)s[29], (int)s[30], (int)s[31], (int)s[32]);
    m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " | SMS1 stav gmt %d aewb %d face %d (B+0xC %d)\n", (int)s[33], (int)s[34], (int)s[35], (int)s[36]);
    tk2_line(f, m);
}
static void tk2_hdr_write(FILE *f)
{
    int m = snprintf(tk2_b, sizeof(tk2_b), "TK2 %s | kit uloh+CPU: hak dispecera %d (pred %x, nas %x) | task_max %d | ISR cas = prerusena uloha (5D3 bez ISR haku) | tskmon jadra za RAW REC nemeri | T radky id=jmeno:us/s/probuzeni/s, 10000 us/s = 1 proc. CPU\n",
                     LVDBG_BUILD, (int)tk2_inst, (int)(uintptr_t)tk2_prev, (int)(uintptr_t)&tk2_disp, (int)task_max);
    tk2_line(f, m);
    for (int id = 1; id <= (int)task_max && id < (int)TK2_N; id++) {   /* seznam uloh jako Debug → Show tasks (prio, stav, cekani, zasobnik) */
        struct task_attr_str ta; if (is_taskid_valid(1, id, &ta) != 0) continue;
        m = snprintf(tk2_b, sizeof(tk2_b), "TK2 U %d %s p %x st %d w %d stk %d/%d\n", id, ta.name ? (const char *)ta.name : "?", (int)ta.pri, (int)ta.state, (int)ta.wait_id, (int)ta.used, (int)ta.size);
        tk2_line(f, m); }
}
static void tk2_write_w0(int (*fio_ok)(void))
{
    if (!fio_ok || !fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    if (!tk2_hdr) { tk2_hdr_write(f); tk2_hdr = 1; }
    tk2_wline(f, 0, (uint32_t)get_ms_clock()); tk2_vdline(f, 0);
    int m = snprintf(tk2_b, sizeof(tk2_b), "TK2 F klip %d: FaceYuv 544C4000 W0 zmen %d z %d tiku\n", (int)tk2_clip, (int)tk2_w[0].fy_chg, (int)tk2_w[0].fy_n); tk2_line(f, m);
    FIO_CloseFile(f);
}
static void tk2_write_clip(uint32_t now, int (*fio_ok)(void))
{
    if (!fio_ok || !fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    if (!tk2_hdr) { tk2_hdr_write(f); tk2_hdr = 1; }
    for (int k = 1; k <= 3; k++) tk2_wline(f, k, now);
    {   int m = snprintf(tk2_b, sizeof(tk2_b), "TK2 P klip %d: posledni cela s REC, prepnuti %d | nejvetsi ulohy (us v te s):\n", (int)tk2_clip, (int)tk2_lastsw); tk2_line(f, m);
        tk2_top(f, "P", tk2_clip, tk2_last, 0, tk2_lastus ? tk2_lastus : 1u, 1);
        m = snprintf(tk2_b, sizeof(tk2_b), "TK2 M klip %d: max za s (W2, %d s) nejvetsi:\n", (int)tk2_clip, (int)tk2_w[2].sec); tk2_line(f, m);
        tk2_top(f, "M", tk2_clip, tk2_max, 0, 1000000u, 1); }
    tk2_vdline(f, 1); tk2_vdline(f, 2);
    {   int m = snprintf(tk2_b, sizeof(tk2_b), "TK2 N klip %d: ulohy za REC, ktere po REC zanikly (id=jmeno/prio):", (int)tk2_clip), n = 0;   /* TK2b */
        for (uint32_t i = 1; i < TK2_N && m < (int)sizeof(tk2_b) - 40; i++) {
            if (!tk2_nm[i][0]) continue;
            const char *z = get_task_name_from_id((int)i); if (z && z[0] && strcmp(z, "?")) continue;
            m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " %d=%s/%x", (int)i, tk2_nm[i], (int)tk2_np[i]); n++; }
        m += snprintf(tk2_b + m, sizeof(tk2_b) - m, " | celkem %d\n", n); tk2_line(f, m); }
    {   const uint32_t rms = tk2_rt1 - tk2_rt0, ck = &mlvl_wr[0] ? mlvl_wr[0] : 0u, cm = &mlvl_wr[0] ? mlvl_wr[1] : 0u, sk = &mlvl_wr[0] ? mlvl_wr[4] : 0u, sm = &mlvl_wr[0] ? mlvl_wr[5] : 0u;
        int m = snprintf(tk2_b, sizeof(tk2_b), "TK2 F klip %d: FaceYuv 544C4000 zmen / tiku: W1 %d/%d W2 %d/%d W3 %d/%d\n", (int)tk2_clip,
                         (int)tk2_w[1].fy_chg, (int)tk2_w[1].fy_n, (int)tk2_w[2].fy_chg, (int)tk2_w[2].fy_n, (int)tk2_w[3].fy_chg, (int)tk2_w[3].fy_n); tk2_line(f, m);
        m = snprintf(tk2_b, sizeof(tk2_b), "TK2 Z klip %d: REC %d ms | CF %d KiB FIO %d ms (%d promile) | SD %d KiB FIO %d ms (%d promile) | ztraceno klipu %d\n", (int)tk2_clip, (int)rms,
                     (int)ck, (int)cm, rms ? (int)(cm * 1000u / rms) : -1, (int)sk, (int)sm, rms ? (int)(sm * 1000u / rms) : -1, (int)tk2_lost); tk2_line(f, m); }
    FIO_CloseFile(f);
}

/* rl_task (lvfix, 10×/s; po udalosti vypinace se nevola): instalace haku, zivost FaceYuv, 1×/s odber a okna, zapis po REC */
void tk2_tick(uint32_t now, int (*fio_ok)(void), const volatile uint32_t *pwr)
{
    if (!pwr || *pwr) return;
    if (!tk2_en) {   /* FX643: vypnuto ⇒ hak odpojit (jen kdyz jsme posledni v retezu; jinak zustane pruchod tk2_on 0) */
        tk2_on = 0;
        if (tk2_inst) { const int o = cli(); if (task_dispatch_hook == (void (*)())tk2_disp) { task_dispatch_hook = tk2_prev; tk2_inst = 0; } sei(o); }
        return; }
    if (!tk2_inst) {
        tk2_pwr = pwr;
        const int o = cli(); tk2_prev = task_dispatch_hook; if (tk2_prev != (void (*)())tk2_disp) task_dispatch_hook = (void (*)())tk2_disp; tk2_t = TK2_TIMER; sei(o);
        tk2_inst = 1; tk2_ts = now; }
    tk2_on = 1u;
    const int st = RECORDING ? 2 : (LV_NON_PAUSED && !gui_menu_shown()) ? 1 : 0;
    {   const uint32_t s = tk2_fysum(); const int w = st == 2 ? (now - tk2_rt0 <= 3000u ? 1 : 2) : -1;   /* FaceYuv 10×/s */
        tk2_win_t *fw = w >= 0 ? &tk2_w[w] : (st == 1 && !tk2_w0done && !tk2_clip && tk2_w0t && now - tk2_w0t >= 5000u) ? &tk2_w[0] : (st == 1 && tk2_pend && tk2_lvt && now - tk2_lvt >= 1500u) ? &tk2_w[3] : 0;
        if (fw) { fw->fy_n++; if (s != tk2_fy) fw->fy_chg++; }
        tk2_fy = s; }
    if (st == 2 && !tk2_rec) {   /* zacatek REC */
        if (tk2_pend) tk2_lost++;
        tk2_rec = 1; tk2_rt0 = now; tk2_clip++; tk2_pend = 1; tk2_lvt = 0;
        tk2_wreset(&tk2_w[1]); tk2_wreset(&tk2_w[2]); tk2_wreset(&tk2_w[3]); memset(tk2_last, 0, sizeof(tk2_last)); memset(tk2_max, 0, sizeof(tk2_max)); tk2_lastsw = tk2_lastus = 0;
        tk2_snh[1] = tk2_snh[2] = 0; memset(tk2_nm, 0, sizeof(tk2_nm)); }
    if (st != 2 && tk2_rec) { tk2_rec = 0; tk2_rt1 = now; }
    if (st == 1) { if (!tk2_w0t) tk2_w0t = now; if (tk2_pend && !tk2_lvt) tk2_lvt = now; } else { tk2_w0t = 0; if (st == 0) tk2_lvt = 0; }
    if (now - tk2_ts < 1000u) return;
    tk2_ts = now;
    uint32_t sw, us = 0;
    {   const int o = cli(); for (uint32_t i = 0; i < TK2_N; i++) { tk2_loc[i] = tk2_acc[i]; tk2_acc[i] = 0; tk2_lwk[i] = tk2_wk[i]; tk2_wk[i] = 0; } sw = tk2_sw; tk2_sw = 0; sei(o); }
    for (uint32_t i = 0; i < TK2_N; i++) us += tk2_loc[i];
    const int same = st == tk2_prevst; tk2_prevst = st;
    if (tk2_sarm && st != 2) tk2_add(&tk2_w[4], us, sw);   /* W4 (FX874): kazdy odber mimo REC; za hladoveni rl_task dispecer scita dal (tk2_acc) ⇒ odber po mezere ji pokryje */
    if (st == 2) {
        const int w = (now - tk2_rt0 <= 3000u) ? 1 : 2;
        tk2_add(&tk2_w[w], us, sw); tk2_names();   /* TK2b */
        if (w == 2 && same) {
            for (uint32_t i = 0; i < TK2_N; i++) { tk2_last[i] = tk2_loc[i]; if (tk2_loc[i] > tk2_max[i]) tk2_max[i] = tk2_loc[i]; } tk2_lastsw = sw; tk2_lastus = us;
            if (!tk2_snh[1]) tk2_snap(1); }
        return; }
    if (st == 1 && same && !tk2_w0done && tk2_clip == 0 && tk2_w0t && now - tk2_w0t >= 5000u) {   /* W0: LV klid po startu */
        tk2_add(&tk2_w[0], us, sw);
        if (tk2_w[0].sec == 5u) tk2_snap(0);
        if (tk2_w[0].sec >= 10u) { tk2_w0done = 1; tk2_write_w0(fio_ok); }
        return; }
    if (tk2_pend) {
        if (st == 1 && same && tk2_lvt && now - tk2_lvt >= 1500u) {
            tk2_add(&tk2_w[3], us, sw);
            if (tk2_w[3].sec == 3u) tk2_snap(2);
            if (tk2_w[3].sec >= 8u) { tk2_write_clip(now, fio_ok); tk2_pend = 0; } }
        else if (tk2_rt1 && now - tk2_rt1 > 60000u) { tk2_write_clip(now, fio_ok); tk2_pend = 0; }   /* LV se do 60 s neobnovil ⇒ bez W3 */
    }
}

/* lvtest (weak): souhrn posledniho klipu po REC — [0] busy W2 promile, [1] busy W0, [2..10] us/s W2: AeWb, LVFACE, LVC_FACE, CLR_CALC, Evf, compress_task,
 * raw_rec_task (soucet), lvfix_x5cp, CtrlSrv; [11] Σ ML; [12] prepnuti/s W2, [13] FaceYuv zmen W2, [14] tiku W2, [15] klip; vraci pocet vyplnenych (0 = kit vypnuty / bez dat) */
#define TK2_NM 9
int lvdbg_tk2_clip(int32_t *o, int n)
{
    if (!o || n < 16 || !tk2_clip) return 0;
    static const char *const nm[TK2_NM] = { "AeWb", "LVFACE", "LVC_FACE", "CLR_CALC", "Evf", "compress_task", "raw_rec_task", "lvfix_x5cp", "CtrlSrv" };
    const tk2_win_t *w = &tk2_w[2]; uint32_t v[TK2_NM], c[5], c0[5];
    for (int k = 0; k < TK2_NM; k++) v[k] = 0;
    for (uint32_t i = 1; i < TK2_N; i++) { if (!w->sum[i]) continue; const char *t = tk2_name(i);   /* TK2b: raw_rec_task driv vzdy 0 (po REC zanikla) */
        for (int k = 0; k < TK2_NM; k++) if (t && !strcmp(t, nm[k])) v[k] += w->sum[i]; }
    tk2_cls(w, c); tk2_cls(&tk2_w[0], c0);
    const uint32_t i2 = c[0] + c[1] > 1000000u ? 1000000u : c[0] + c[1], i0 = c0[0] + c0[1] > 1000000u ? 1000000u : c0[0] + c0[1];
    o[0] = w->us ? (int32_t)((1000000u - i2) / 1000u) : -1; o[1] = tk2_w[0].us ? (int32_t)((1000000u - i0) / 1000u) : -1;
    for (int k = 0; k < TK2_NM; k++) o[2 + k] = (int32_t)tk2_ps(v[k], w->us);
    o[11] = (int32_t)c[2]; o[12] = w->sec ? (int32_t)tk2_ps(w->sw, w->us) : -1; o[13] = (int32_t)w->fy_chg; o[14] = (int32_t)w->fy_n; o[15] = (int32_t)tk2_clip;
    return 16;
}
/* lvtest (weak, FX874): okno KROKU W4. cmd 1 = start (nulovat, ozbrojit), vraci 0;
 * cmd 0 = stop + souhrn: o[0] busy promile (−1 = bez odberu), [1] PowerMgr (= volno) us/s, [2] ML us/s, [3] zapis+komprese us/s, [4] Canon us/s, [5] s (skutecne), [6] prepnuti/s;
 * txt = nejvetsi ulohy „id=jmeno:us/s/probuzeni/s“ (max 10; FX875 + probuzeni = prepnuti NA ulohu, 59.94 sezeni 7600–9500 prepnuti/s); vraci 7.
 * cmd 2 (FX876, po stop) = txt ulohy serazene podle PROBUZENI/s „id=jmeno:probuzeni/s/us/s“ (max 10; FX875: 14449–18970 prepnuti/s, top podle CPU je nevysvetlil);
 * vraci soucet probuzeni/s. Vola lvtest z rl_task (tataz uloha jako tk2_tick ⇒ bez zamku). */
int lvdbg_tk2_step(int cmd, int32_t *o, int n, char *txt, int tn)
{
    if (cmd == 1) { tk2_wreset(&tk2_w[4]); tk2_sarm = 1; return 0; }
    if (cmd == 2) {   /* podle probuzeni (okno uz zastavene) */
        const tk2_win_t *w = &tk2_w[4]; uint32_t sum = 0;
        if (!txt || tn < 48) return 0;
        txt[0] = 0; if (!w->sec) return 0;
        uint8_t used[TK2_N]; memset(used, 0, sizeof(used)); int m = 0;
        for (uint32_t i = 0; i < TK2_N; i++) sum += w->wk[i];
        for (int q = 0; q < 10 && m < tn - 40; q++) {
            uint32_t bi = 0, bv = 0; for (uint32_t i = 0; i < TK2_N; i++) if (!used[i] && w->wk[i] > bv) { bv = w->wk[i]; bi = i; }
            if (!bv) break;
            used[bi] = 1;
            m += snprintf(txt + m, tn - m, " %d=%s:%d/%d", (int)bi, bi ? tk2_name(bi) : "?", (int)tk2_ps(bv, w->us), (int)tk2_ps(w->sum[bi], w->us)); }
        return (int)tk2_ps(sum, w->us);   /* bez ×1000: 150 s × 19000/s by se blizilo 2^32 */
    }
    tk2_sarm = 0;
    const tk2_win_t *w = &tk2_w[4]; uint32_t c[5];
    if (txt && tn > 0) txt[0] = 0;
    if (!o || n < 7) return 0;
    tk2_cls(w, c);
    const uint32_t idl = (c[0] + c[1]) > 1000000u ? 1000000u : (c[0] + c[1]);
    o[0] = w->sec ? (int32_t)((1000000u - idl) / 1000u) : -1; o[1] = (int32_t)c[1]; o[2] = (int32_t)c[2]; o[3] = (int32_t)c[3]; o[4] = (int32_t)c[4];
    o[5] = (int32_t)(w->us / 1000000u); o[6] = w->sec ? (int32_t)tk2_ps(w->sw, w->us) : -1;   /* FX877: skutecny cas (w->us), ne pocet odberu — za hladoveni rl_task odber pokryva nekolik s (FX874/875 „14–19k prepnuti/s“ = chyba meridla) */
    if (txt && tn > 48 && w->sec) {
        uint8_t used[TK2_N]; memset(used, 0, sizeof(used)); int m = 0;
        for (int q = 0; q < 10 && m < tn - 40; q++) {
            uint32_t bi = 0, bv = 0; for (uint32_t i = 0; i < TK2_N; i++) if (!used[i] && w->sum[i] > bv) { bv = w->sum[i]; bi = i; }
            if (!bv) break;
            used[bi] = 1;
            m += snprintf(txt + m, tn - m, " %d=%s:%d/%d", (int)bi, bi ? tk2_name(bi) : "?", (int)tk2_ps(bv, w->us), (int)tk2_ps(w->wk[bi] * 1000u, w->us) / 1000); }
    }
    return 7;
}
/* lvtest (weak): zapnout / vypnout mereni na dobu testu; vraci predchozi stav (lvtest ho na konci vrati) */
int lvdbg_tk2_set(int on) { const int p = tk2_en; tk2_en = on ? 1 : 0; return p; }
