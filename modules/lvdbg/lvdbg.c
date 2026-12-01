/*
 * lvdbg — LADICI MENU pro lvfix (5D3.123), 08.10.2026.
 *
 * User 08.10.: „detailnejsi debug, moznost zapnout specificke kontroly, vypisy na obrazovku; cele menu schovat za modul —
 * kdyz se modul vypne, z nabidky moznost zmizi.“ ⇒ modul = prepinac release/debug:
 *   bez lvdbg  — lvfix bezi jako RELEASE (vsechny prepinace DBG 0: zadne logy na kartu, vypisy, hlidace, OSD),
 *   s lvdbg    — menu Debug → „1x3 debug“ (Settings / Checks & logs / Screen / Tests), hodnoty ulozene v konfiguraci lvdbg
 *                (prvni spusteni = vychozi hodnoty z lvfix, tj. dosavadni chovani dev buildu).
 * Polozky jsou v kitu (lvdbg_lvfix.c, seznam KIT_ITEMS; od FL2 24.11.2026 — driv tabulka dbg_items v lvfix), hodnoty lvfix pres tabulku stavu.
 * UK8 (11.11.2026): lvdbg je i slot 0 diag API lvfix (lvfix_diag.h v2) — diagnostika lvfix (logy BOOTFIX/LVR/R0/O4/M0/E2, On-screen stats,
 * recon) zije v lvdbg_lvfix.c (presunuta doslova nastrojem kitgen/, stav lvfix cte pres tabulku lvfix_dst). Bez lvdbg = PROD: lvfix nic
 * z toho nema, nealokuje ani nepise. Zadna vlastni uloha ani hak: kod bezi z udalosti lvfix (rl_task, STOP/START list).
 * UI anglicky, komentare cesky. ⚠️ ML snprintf umi jen %d %x %08x %s.
 */

#include <module.h>
#include <dryos.h>
#include <menu.h>
#include <config.h>
#include <property.h>   /* E80: PROP_SHOOTING_TYPE / PROP_LV_ACTION / PROP_LV_MOVIE_SELECT / PROP_ICU_UILOCK */
#include "lvdbg_menu.h"
#include "../lvfix/lvfix_diag.h"

extern const struct lvfix_diag *lvfix_get_diag(int ver) __attribute__((weak));

/* UK8 (11.11.): lvdbg = slot 0 diag API lvfix (lvfix_diag.h). Diagnostika, ktera driv zila v lvfix, se stehuje sem; lvfix bez kitu
 * nic nealokuje, nesbira ani nepise. C1: diag pool (LVR historie, E12/E7 zaznam prehravace, TS1) alokuje kit v hooks.init
 * (vola ho lvfix z initu, na miste driv mem1_alloc ⇒ mereni AllocateMemory v BOOTFIX CL6 je pred poolem jako driv). */
static const struct lvfix_diag *LD = 0;
int lvdbg_lvfix_attach(const struct lvfix_diag *d, struct lvfix_diag_hooks *h);   /* lvdbg_lvfix.c (presunuta diagnostika lvfix) */
void lvdbg_lvplay_menu(void);   /* lvdbg_lvplay.c (FM1): menu prehravace (drive v lvplay) */
void lvdbg_mods_init(void);   /* lvdbg_mods.c (FW1): haky diagnostiky produktovych modulu (mlv_lite, lossless, jadro, ui, lvplay) */
void lvdbg_lvfix_init(void);
static int lvd_ok = 0;   /* tabulka stavu lvfix sedi (hash) ⇒ LVR / R0 / O4 logy z kitu */
static void kit_init(void)
{
    const uint32_t n = LD->mem(0, 0);
    void *p = malloc(n);   /* netemporalni ⇒ AllocateMemory (lvfix odmitne pamet obrazu Canonu) */
    if (p && LD->mem(p, n)) { free(p); p = 0; }
    if (!p) printf("lvdbg: diag pool %d B nelze => bez LVR historie / E12 / E7 / TS1\n", (int)n);
    if (lvd_ok) lvdbg_lvfix_init();   /* C2: buffer LVR (driv lvfix cam_dump_init) */
}
static struct lvfix_diag_hooks kit_hooks = { .init = kit_init };

/* ulozene hodnoty prepinacu persist (po 4 bitech, poradi = poradi v tabulce lvfix); -1 = jeste neulozeno ⇒ def */
static CONFIG_INT("lvdbg.m1", dbg_m1, -1);
static CONFIG_INT("lvdbg.m2", dbg_m2, -1);
#define DBG_PMAX 16
CONFIG_INT("lvdbg.conlog", lvdbg_conlog, 1);   /* CON1 „Console log to card“ (lvdbg_lvfix.c; driv lvfix.conlog — neukladal se) */

static const struct lvdbg_menu *D = 0;
static uint32_t last_m1 = 0, last_m2 = 0;

static void masks_now(uint32_t *m1, uint32_t *m2)
{
    *m1 = *m2 = 0; int k = 0;
    for (int i = 0; i < D->n && k < DBG_PMAX; i++) { const struct lvdbg_item *it = &D->items[i];
        if (!it->persist || !it->val) continue;
        uint32_t v = (uint32_t)*it->val & 0xFu;
        if (k < 8) *m1 |= v << (4 * k); else *m2 |= v << (4 * (k - 8));
        k++; }
}
static void apply_saved(void)
{
    int k = 0;
    for (int i = 0; i < D->n && k < DBG_PMAX; i++) { const struct lvdbg_item *it = &D->items[i];
        if (!it->persist || !it->val) continue;
        int m = k < 8 ? dbg_m1 : dbg_m2, v = it->def;
        if (m != -1) v = ((uint32_t)m >> (4 * (k & 7))) & 0xFu;
        if (v > it->max) v = it->def;
        *it->val = v; k++; }
    masks_now(&last_m1, &last_m2);
}
/* po kazde zmene v menu: ulozit masku (ML zapise konfiguraci pri vypnuti); lvfix cte prepinace DBG primo */
static void sync_masks(void)
{
    uint32_t m1, m2; masks_now(&m1, &m2);
    if (m1 == last_m1 && m2 == last_m2) return;
    last_m1 = m1; last_m2 = m2; dbg_m1 = (int)m1; dbg_m2 = (int)m2;
}

static MENU_SELECT_FUNC(act_select)
{
    const struct lvdbg_item *it = (const struct lvdbg_item *)priv;
    if (it && it->action) it->action();
}
static MENU_UPDATE_FUNC(item_upd)
{
    if (!D) return;
    const struct lvdbg_item *it = 0;
    if (entry->select == act_select) it = (const struct lvdbg_item *)entry->priv;
    else for (int i = 0; i < D->n; i++) if ((void *)D->items[i].val == entry->priv) { it = &D->items[i]; break; }
    if (!it) return;
    if (it->persist) sync_masks();
    if (it->info) { char b[48]; b[0] = 0; it->info(b, sizeof(b)); if (b[0]) MENU_SET_RINFO("%s", b); }
}
static MENU_UPDATE_FUNC(top_upd)
{
    if (!D) MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "lvfix not loaded (or other version) - nothing to debug.");
    else MENU_SET_RINFO("%s", LVDBG_BUILD);
}

static const char *grp_name[DBG_GRP_N] = { "Checks & logs", "Screen", "Tests", "Settings" };
static const char *grp_help[DBG_GRP_N] = {
    "Passive checks and logs to the card (all OFF without this module).",
    "Live debug text on the LiveView screen.",
    "1x3 tests and experiments (moved here from the Movie menu).",
    "lvfix switches (moved here from the Movie menu). Leave at default: ON / Fit record.",
};
static const int grp_order[DBG_GRP_N] = { DBG_GRP_SET, DBG_GRP_CHECK, DBG_GRP_SCREEN, DBG_GRP_TEST };   /* MNU1: Settings nahore */
static struct menu_entry grp_entries[DBG_GRP_N + 1];
extern void ml_fatal_request(void);   /* jadro (debug.c): jen priznak, hlaska „restart required“ kresli jadro */
static MENU_SELECT_FUNC(fatal_test_select) { (void)priv; (void)delta; ml_fatal_request(); }   /* PROD3 (user 07.11.): z jadra sem — jen s debug kitem */
extern volatile int tk2_en;   /* TK2 (lvdbg_tk2.c) */
static struct menu_entry lvdbg_menu[] = {
    {
        .name     = "1x3 debug",
        .select   = menu_open_submenu,
        .update   = top_upd,
        .help     = "lvfix debug: checks, logs, on-screen stats, tests.",
        .help2    = "Unload the lvdbg module (Modules) = release: no checks, no logs.",
        .children = grp_entries,
    },
    {
        .name     = "Fatal error test",
        .select   = fatal_test_select,
        .help     = "Simulates a fatal (Err 70) error: shows the message.",
        .help2    = "Does not call Canon's handler. Switch the camera off and on afterwards.",
    },
    {
        .name     = "Task CPU (TK2)",
        .priv     = (int *)&tk2_en,
        .max      = 1,
        .help     = "Logs CPU time per task in LV and during REC to BOOTFIX (TK2 lines).",
        .help2    = "Default OFF. LV autotest turns it on for the test. Written after REC only.",
    },
};

/* podmenu se staví z tabulky lvfix za behu (pocty polozek zna jen lvfix) */
static int build_menu(void)
{
    int ng = 0;
    for (int gi = 0; gi < DBG_GRP_N; gi++) { const int g = grp_order[gi];
        int c = 0; for (int i = 0; i < D->n; i++) if (D->items[i].group == g) c++;
        if (!c) continue;
        struct menu_entry *ch = malloc(sizeof(struct menu_entry) * (c + 1));
        if (!ch) return -1;
        memset(ch, 0, sizeof(struct menu_entry) * (c + 1));
        int k = 0;
        for (int i = 0; i < D->n; i++) { const struct lvdbg_item *it = &D->items[i];
            if (it->group != g) continue;
            struct menu_entry *e = &ch[k++];
            e->name = it->name; e->help = it->help; e->help2 = it->help2; e->update = item_upd;
            if (it->val) { e->priv = it->val; e->max = it->max; e->choices = (const char **)it->choices; }
            else { e->priv = (void *)it; e->select = act_select; } }
        ch[c].priv = MENU_EOL_PRIV;
        struct menu_entry *ge = &grp_entries[ng++];
        ge->name = grp_name[g]; ge->help = grp_help[g]; ge->select = menu_open_submenu; ge->children = ch;
    }
    grp_entries[ng].priv = MENU_EOL_PRIV;
    return ng;
}

static unsigned int lvdbg_init(void)
{
    lvdbg_mods_init();   /* FW1 */
    if (&lvfix_get_diag && (LD = lvfix_get_diag(LVFIX_DIAG_VER)) != 0) {   /* UK8; attach slotu 0 zapne lvfix_dbgkit */
        lvd_ok = lvdbg_lvfix_attach(LD, &kit_hooks) == 0;
        if (!lvd_ok) printf("lvdbg: tabulka stavu lvfix nesedi (jiny build) => bez LVR / R0 / O4 / menu\n");
        if (LD->attach(LVFIX_DIAG_SLOT_DBG, &kit_hooks) != 0) LD = 0; }
    D = lvd_ok ? lvdbg_lvfix_menu() : 0;   /* FL2: polozky menu v kitu, ukazatele do lvfix z tabulky stavu */
    if (D) { apply_saved(); build_menu(); }
    else grp_entries[0].priv = MENU_EOL_PRIV;
    menu_add("Debug", lvdbg_menu, COUNT(lvdbg_menu));
    lvdbg_lvplay_menu();   /* FM1 */
    return 0;
}

static unsigned int lvdbg_deinit(void) { if (LD) { LD->attach(LVFIX_DIAG_SLOT_DBG, 0); LD = 0; } return 0; }

/* ERR1 / E80 (02.12.2026, lvdbg_e80.c): udalosti zmeny typu snimani pro ERR80 foto <-> video — handler JEN ulozi (ms, hodnota) do kruhu (PropMgr, pravidlo 4) */
#define PROP_ERROR_FOR_DISPLAY 0x80030023   /* MPU vlastnost (ROM tabulka FF9257E0), hodnota = cislo Err v GUI (research_2026_12_01_err80 §2) */
void e80_prop(int kind, uint32_t v);
PROP_HANDLER(PROP_SHOOTING_TYPE)     { e80_prop(1, buf[0]); }
PROP_HANDLER(PROP_LV_ACTION)         { e80_prop(2, buf[0]); }
PROP_HANDLER(PROP_LV_MOVIE_SELECT)   { e80_prop(3, buf[0]); }
PROP_HANDLER(PROP_ERROR_FOR_DISPLAY) { e80_prop(4, buf[0]); }
PROP_HANDLER(PROP_ICU_UILOCK)        { e80_prop(5, buf[0]); }

MODULE_INFO_START()
    MODULE_INIT(lvdbg_init)
    MODULE_DEINIT(lvdbg_deinit)
MODULE_INFO_END()

MODULE_PROPHANDLERS_START()   /* E80 (lvdbg_e80.c) */
    MODULE_PROPHANDLER(PROP_SHOOTING_TYPE)
    MODULE_PROPHANDLER(PROP_LV_ACTION)
    MODULE_PROPHANDLER(PROP_LV_MOVIE_SELECT)
    MODULE_PROPHANDLER(PROP_ERROR_FOR_DISPLAY)
    MODULE_PROPHANDLER(PROP_ICU_UILOCK)
MODULE_PROPHANDLERS_END()

MODULE_CONFIGS_START()
    MODULE_CONFIG(dbg_m1)
    MODULE_CONFIG(dbg_m2)
    MODULE_CONFIG(lvdbg_conlog)   /* FL2: Console log to card */
MODULE_CONFIGS_END()
