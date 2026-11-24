/* lvfix_zb.h — ZB2 / ZB3 (24.11.2026): stav zoom bounce v Canonu (Gmt, WAKU, EVF, AEWB) JEN CTENIM RAM.
 * Spolecne pro opravu ZB3 (lvfix: brana x1 pozadavku), sondu ZB2 (lvdbg, debug kit) a harness ZBS (lvtest) — jedno misto adres a predikatu.
 * Zdroj: memory research_2026_11_24_x5_hybrid/NAVRH_SONDA_OPRAVA.md §1 (ROM 5D3 1.2.3); klicove body overeny disasm 24.11. (ML/LOGS/ROM1.BIN):
 *   FF0DDCA8 / FF0DDD58  gmt = *(0x240F8) (malloc 0xBA0, 0 mimo LV); FF0DDD18–40 GMTState +0xC, WAKU +0x14
 *   FF170660–68          gmtCheckModeChangeStatus: +0x504 == 0x13 (maska hotovo EVF 0x01 | AEWB 0x02 | OICU 0x10) ⇒ FF17068C +0xAD8 = 4
 *   FF17042C–40          gmtModeChange provede zmenu jen pri +0x500 == 0x11 && +0xAD8 <= 0, jinak gmtSaveModeChangeEvent (+0xAD4 |= 1)
 *   FF171700–28          kazdy VD: +0xAD8 >= 0 ⇒ −1; pri 0 ve stavu 6 gmtIssueSavedEvent, pak −1
 *   FF16C5C0 / FF16D7D4–E8  evf +0x40 = cekajici akce (0x14 = zadna), +0x30 = 1. snimek noveho rezimu; FF2402BC aewb +0x50 = 1 (akce 4 rozpracovana)
 *   FF17B548             COM_ACT: kontext clena i = *(0x46380 + 4i), handler = *(0x463B0 + 4i) (EVF i 1, AEWB i 3)
 * Stavove objekty = struct state_object ML (matice +0x10, vstupu +0x14, stavu +0x18, stav +0x1C). Ukazatel plati jen v RAM 0x1000..0x1FFFFFFF
 * zarovnany, jinak stav 0xFF / pole 0. Nic se nezapisuje, zadny hak, zadne MMIO. Cteni bez zamku (slova, benigni zavod — hodnota muze byt o 1 prechod stara). */
#ifndef LVFIX_ZB_H
#define LVFIX_ZB_H

#define ZB_A_GMT     0x000240F8u   /* gmt objekt (LiveView manager) */
#define ZB_A_EVFST   0x00025F1Cu   /* EvfState (= ML EVF_STATE) */
#define ZB_A_EVF     0x00046384u   /* objekt EVF (COM_ACT ctx[1]) */
#define ZB_A_AEWB    0x00024354u   /* objekt AEWB (= ctx[3] 0x4638C) */
#define ZB_M_GMT     0xFF802DD8u   /* matice GMTState 26 vstupu × 13 stavu */
#define ZB_M_WAKU    0xFF804A1Cu   /* matice WAKU 20 × 12 */
#define ZB_M_EVF     0xFF801E70u   /* matice EvfState 15 × 10 */

struct zb_st {
    uint32_t g;            /* objekt Gmt (0 = LV nebezi / neplatny) */
    uint32_t gs, ws;       /* stav GMTState, WAKU (0xFF = neplatny ukazatel) */
    uint32_t m, pm, sv;    /* +0x504 maska hotovo (cil 0x13), +0x500 povoleni (0x11), +0xAD4 ulozene udalosti (bit 0 = zoom) */
    int32_t  cd;           /* +0xAD8 odpocet VD po zmene (−1 klid, 4..1 odklad) */
    uint32_t zr, ze, zd;   /* zoom pozadovany +0x66C, provedeny +0xB80, doruceny property +0xA44 (zd jen full) */
    uint32_t tix;          /* +0x110 index tabulky rezimu (jen full) */
    uint32_t es, ea, e30;  /* stav EvfState, evf +0x40 cekajici akce (0x14 zadna), evf +0x30 1. snimek */
    uint32_t aw, as;       /* aewb +0x50 (1 = akce 4 rozpracovana), stav AEWBState (jen full) */
};

static inline uint32_t zb_rd(uint32_t a) { return *(const volatile uint32_t *)a; }
static inline int zb_okp(uint32_t p) { return p >= 0x1000u && p < 0x20000000u && !(p & 3u); }
static inline uint32_t zb_sst(uint32_t so) { return zb_okp(so) ? zb_rd(so + 0x1Cu) : 0xFFu; }
static inline int zb_so_ok(uint32_t so, uint32_t mat, uint32_t ni, uint32_t ns)
{
    return zb_okp(so) && zb_rd(so + 0x10u) == mat && zb_rd(so + 0x14u) == ni && zb_rd(so + 0x18u) == ns;
}
/* Samokontrola adres proti ROM (0 = vse sedi). Bity: 1 gmt neplatny (LV nebezi), 2 ctx 0x26280 != gmt, 4 ctx 0x46388 != gmt, 8 GMTState,
 * 0x10 WAKU, 0x20 EvfState (matice / rozmery), 0x40 objekt EVF, 0x80 objekt AEWB / ctx 0x4638C, 0x100 handlery COM_ACT EVF / OICU / AEWB. */
static inline uint32_t zb_adr(void)
{
    const uint32_t g = zb_rd(ZB_A_GMT);
    if (!zb_okp(g)) return 1u;
    uint32_t b = 0;
    if (zb_rd(0x00026280u) != g) b |= 2u;
    if (zb_rd(0x00046388u) != g) b |= 4u;
    if (!zb_so_ok(zb_rd(g + 0xCu), ZB_M_GMT, 26u, 13u)) b |= 8u;
    if (!zb_so_ok(zb_rd(g + 0x14u), ZB_M_WAKU, 20u, 12u)) b |= 0x10u;
    if (!zb_so_ok(zb_rd(ZB_A_EVFST), ZB_M_EVF, 15u, 10u)) b |= 0x20u;
    if (!zb_okp(zb_rd(ZB_A_EVF))) b |= 0x40u;
    {   const uint32_t aw = zb_rd(ZB_A_AEWB); if (!zb_okp(aw) || zb_rd(0x0004638Cu) != aw) b |= 0x80u; }
    if (zb_rd(0x000463B4u) != 0xFF16A638u || zb_rd(0x000463B8u) != 0xFF17B53Cu || zb_rd(0x000463BCu) != 0xFF0FFBF0u) b |= 0x100u;
    return b;
}
/* Snimek stavu; full = 0 jen pole predikatu (produkt), 1 i zd / tix / as (sonda). */
static inline void zb_read(struct zb_st *s, int full)
{
    const uint32_t g = zb_rd(ZB_A_GMT), ok = zb_okp(g);
    s->g = ok ? g : 0u;
    s->gs = ok ? zb_sst(zb_rd(g + 0xCu)) : 0xFFu;   s->ws = ok ? zb_sst(zb_rd(g + 0x14u)) : 0xFFu;
    s->m = ok ? zb_rd(g + 0x504u) : 0u;            s->pm = ok ? zb_rd(g + 0x500u) : 0u;           s->sv = ok ? zb_rd(g + 0xAD4u) : 0u;
    s->cd = ok ? (int32_t)zb_rd(g + 0xAD8u) : 0;    s->zr = ok ? zb_rd(g + 0x66Cu) : 0u;          s->ze = ok ? zb_rd(g + 0xB80u) : 0u;
    s->es = zb_sst(zb_rd(ZB_A_EVFST));
    {   const uint32_t ev = zb_rd(ZB_A_EVF); s->ea = zb_okp(ev) ? zb_rd(ev + 0x40u) : 0xFFu; s->e30 = zb_okp(ev) ? zb_rd(ev + 0x30u) : 0xFFu; }
    {   const uint32_t aw = zb_rd(ZB_A_AEWB); s->aw = zb_okp(aw) ? zb_rd(aw + 0x50u) : 0xFFu;
        s->as = (full && zb_okp(aw)) ? zb_sst(zb_rd(aw + 0xCu)) : 0xFFu; }
    s->zd = (full && ok) ? zb_rd(g + 0xA44u) : 0u; s->tix = (full && ok) ? zb_rd(g + 0x110u) : 0u;
}
/* lvdbg_zb2_stat (kit lvdbg → lvtest ZBS, weak): souhrn sondy ZB2 od zapnuti (kumulativne; lvtest bere rozdil za blok). */
enum { ZS_N = 0,   /* bounce (faze 0) */
       ZS_S,       /* zaznamu dokonceno (radek ZB2S) */
       ZS_A3, ZS_APRE, ZS_B3, ZS_BPRE,   /* rameno A (zb_gate 0) / B (1): bounce s fazi 3, z toho prekurzor PRE (ds 1 driv, nez Canon dokoncil x5 / spustil x1: faze 3 sv & 1 || ze != 1 || cd > 0) */
       ZS_HYB, ZS_TOUT, ZS_ADR, ZS_CUT,  /* verdikt HYB (hybrid na +3 s nebo ZB2H), TOUT (timeout waitu / brany), ADR (samokontrola adres), CUT (faze chybi) */
       ZS_H,       /* radku ZB2H (trvaly hybrid) */
       ZS_DROP,    /* radku zahozeno (plny buffer, karta nesmi) */
       ZS_LOST,    /* zaznamu prepsano pred vypisem */
       ZS_DMV,     /* bounce s rostoucim seq DM kruhu (kruh zije) */
       ZS_DMF,     /* souboru DMRnn.TXT */
       ZS_LVD,     /* posledni verdikt: 0 OK 1 PRE 2 HYB 3 TOUT 4 ADR 5 CUT */
       ZS_LGW,     /* posledni cekani brany ms */
       ZS_LTX1,    /* posledni tx1 ms (readout x1 zpet; 0 = nezmereno) */
       ZS_LT0,     /* cas faze 0 posledniho bounce (get_ms_clock) — okno po bounce crop_rec v lvtest */
       ZS_NN };
/* P_x1 (ZB3, NAVRH §3.1): Canon dokoncil x5 — Gmt klid (stav 6, maska 0x13, povoleno 0x11, odpocet hotov, nic ulozeno), WAKU prijme zoom (6/7/8),
 * zoom pozadovany = provedeny = 5, EVF s5 bez cekajici akce s 1. snimkem x5, AEWB bez rozpracovane akce ⇒ x1 pozadavek Canon provede hned (gmtModeChange). */
static inline int zb_px1(const struct zb_st *s)
{
    return s->g && s->gs == 6u && s->m == 0x13u && s->pm == 0x11u && s->cd <= 0 && !(s->sv & 1u) && s->ws >= 6u && s->ws <= 8u
        && s->zr == 5u && s->ze == 5u && s->es == 5u && s->ea == 0x14u && s->e30 == 1u && s->aw == 0u;
}
#endif
