/*
 * cam_dump — minimalni PASIVNI ctecka LV pipeline pro 5D3.123
 *
 * Prepsano 2026-08-27 od nuly. Predchozi cam_dump mel 16 500 radku a ~1000 buildu
 * nanosu; tenhle ma pod 150 a NIC NEZAPISUJE do pipeline — jen cte MMIO shadow a RAM.
 * Jmeno modulu i jmena logu jsou zamerne stejna jako driv, aby navazujici skripty
 * (`analyze_run.sh`, pretahovani z karty) fungovaly beze zmeny.
 *
 * Vystup: ML/LOGS/pt0<DDHHMMSS>_READER.TXT — prepisuje se CELY kazdych 500 ms,
 * takze prezije i tvrde zatuhnuti (feedback_robustni_ctecka_misto_uzkych_karet).
 *
 * Sloupce (proc zrovna tyhle):
 *   req/app  = 0x01E8053C +0x28 / +0x2c — `lv_path_transition_busy()` je `req != app`
 *   mi1      = +0x10 — index rezimu: X1=1 · x5=5 · X10=6
 *   6804     = readout (3x3 = 0528011b · 1x3 = 0962011b · x5 = 056601eb)
 *   08184    = HIV okno V · 38024 = okno nahledu na RAW bufferu
 *   11394    = develop OUT · 1a00c = vstup resizeru
 *   11548/4C/5C = LESRSZ instance 4 (stav / pomer / rozmery)
 *   11ac8/CC = display resizer (v X1 bypass)
 *   3b054    = okno kompozitoru
 *   g0/g1    = g_config[0]/[1] (hradlo EEKO quadu)
 *
 * ⚠️ ML `snprintf` umi jen %d %x %08x %s — zadne %u ani sirky typu %-8d.
 */

#include <module.h>
#include <dryos.h>
#include <property.h>
#include <propvalues.h>
#include <bmp.h>
#include <menu.h>
#include <config.h>
#include <vram.h>
#include <patch.h>
#include <notify_box.h>
#include <beep.h>

#define ST_BASE   0x01E8053Cu          /* state struct (fn_188b8 base) */
#define G_CONFIG  0x01E81A80u

#define ROWS_MAX  60
#define PERIOD_MS 500

static char     buf[9000];
static int      len  = 0;
static int      rows = 0;
static uint32_t last_ms = 0;
static uint32_t run_no  = 0;

/* Zivost LV bufferu (prevzato z B932 stareho modulu): levny kontrolni soucet
 * 256 vzorku po 1 kB nad `vram_lv.vram`, kazdy pruchod. Bez tohohle se obraz
 * z dumpu NESMI vykladat — zmrzly buffer vypada jako platny snimek.
 * `chg` = pocet zmen od startu, `age` = ms od posledni zmeny (age >= 1000 => FROZEN). */
static uint32_t lv_sum = 0, lv_chg = 0, lv_last_ms = 0;

/* ===== RAMPA 1 — zvednuti okna nahledu u ZDROJE ==============================
 * Paka: `param_1[+0x1c]` na vstupu `FUN_00344BD0` (SSLT dispatcher), PRED jeho
 * `memcpy(0x000567C8, param_1, 0x11c)`. Nativne **1280**.
 * Retez (odvozen 2026-08-27 z Ghidry, overen na cistem baseline):
 *     +0x1c=1280 -> FUN_0050AAFC: p[8] = 1280 + 38 = 1318
 *                -> FUN_0050A688: out[0x14] = 1317
 *                -> C0F38024 = 0x05250207     <- ZMERENO nativne
 * Senzor v 1x3 dava 2402 radku, okno bere 1318 => ~45 % spodku pada pod stul.
 *
 * PROC NAHORU: B85 (2026-07-03) tuhle paku uz testoval, ale **dolu** (1280->1170):
 * DRZELA, dosahla displeje, BEZ freeze — jen tearing dole (out < okno kompozitoru).
 * Nahoru ji nikdy nikdo nezkusil, a Bilal vysku VZDY ZVYSUJE.
 *
 * PREDIKCE (zapsana PRED testem):
 *   +0x1c = 1440  ->  p[8] = 1478  ->  C0F38024 = 0x05C50207  (hi16 = 1477 = 0x5C5)
 *   `C0F08184` mozna NENASLEDUJE (B1111: nejsou to proste zrcadla)
 *   `C0F3B054` zustane 0x4ff0777 (1280) => mozny tearing/stale pas, jako u B85 opacne
 *   Freeze NEcekam — pака je v opacnem smeru prokazane bezpecna. Kdyz prijde,
 *   je poprve verohodny, protoze zaklad je cisty.
 * ============================================================================= */
#define SSLT_HOOK_ADDR 0xFF344BD0
#define SSLT_HOOK_ORIG 0xE92D5FFF        /* stmdb sp!,{r0-r12,lr} */
/* ===== R009 — SLADENA SADA, OBE VETVE ROVINY NARAZ =========================
 * Rovina 1317 ma DVA nezavisle zdroje (nalez 2026-08-27):
 *   A) ROM pair-list 0xFF95BCD0:  C0F08184 · C0F37A70 · C0F37AD0 · C0F37B8C
 *   B) SSLT struct +0x1c (RAM):   -> C0F38024 · C0F383DC
 * Kazdy nas dosavadni pokus zvedl jen JEDNU:
 *   R001 jen B (+0x1c=1440)  -> registr dosedl, obraz BEZ ZMENY
 *   R008 jen A (08184=2117)  -> registr dosedl, rev=0, obraz ZMRZL
 * Obe naraz NIKDY. Tohle je ta prvni cela sada.
 *
 * Cil N = 1478 radku (nativ 1318, tedy +12 %). Proc zrovna 1478: je to hodnota,
 * o ktere z R001 VIME, ze ji vetev B unese a obraz u ni bezi 31 s zive.
 *     SSLT +0x1c = N - 38 = 1440
 *     C0F08184   = N - 1  = 1477 = 0x5C5
 *     C0F37A70/37AD0/37B8C = ((N-1)<<16) | 0x207 = 0x05C50207
 * Nizka hodnota je zamer: overit KOHERENCI, ne dosahnout FOV.
 *
 * Buffer neni prekazka: HD buffer pise EDMAC C0F04A00 a Canon ho jinde
 * programuje az na 3840x2881 B = 11,1 MB; nas cil pri plne vysce je 8,72 MB.
 * Nove sloupce `hdadr`/`hdsz` to zmeri primo.
 * ========================================================================== */
#define RAMP_OUT_V     0              /* vetev B: SSLT +0x1c (nativ 1280) */

extern int __attribute__((weak)) crop_preset_index;   /* orig crop_rec: 1 = 1x3 */

static volatile int      sslt_ret     = -1;
static volatile uint32_t sslt_hits    = 0;
static volatile uint32_t sslt_applied = 0;
static volatile uint32_t sslt_nat     = 0;

/* ===== R002 — POSUN OKNA NAHLEDU DOLU =======================================
 * R001 zvedl `C0F38024` (velikost) na 1477 a obraz se NEZMENIL. Duvod:
 * `C0F383D4 = (y1<<16)|x1` a `C0F383DC = (y2<<16)|x2` jsou ROHY okna na RAW
 * bufferu (Bilal je pouziva v `center_canon_preview`, ř. 3749-3750), a ty
 * zustaly nativni: y1=29, y2=1317 => okno se nepohnulo, jen se prekreslila
 * deklarovana velikost.
 *
 * Nativne (zmereno na cistem baseline):
 *     383D4 = 0x001D0020  -> y1 = 29,   x1 = 32
 *     383DC = 0x05250207  -> y2 = 1317, x2 = 519      (vyska okna 1288 radku)
 * Senzor v 1x3 dava 2402 radku ⇒ dolu je misto az do ~y2 = 2402.
 *
 * Tenhle test okno POSUNE o +800 radku, vyska zustava stejna:
 *     y1 = 829, y2 = 2117
 * PREDIKCE: nahled ukaze scenu o ~800 radku niz — tedy spodek, ktery jsme
 * nikdy nevideli. Musi to byt na prvni pohled videt. Vyska se nemeni, takze
 * zadny preteceni bufferu necekam a obraz ma dal tect.
 * ============================================================================ */
#define ENGIO_HOOK_ADDR 0xFF290C80
#define ENGIO_HOOK_ORIG 0xE5801000       /* str r1,[r0,#0x0] */
#define PAN_DOWN        0                /* B-vetev: pan VYPNUT, izolujeme hradlo */

/* ===== R004 — DOROVNAT PRODUCENTA =========================================
 * R003 zmeril PRESNE, proc je spodek zmrzly:
 *     okno nativne   29..1317 (vyska 1288)
 *     okno po posunu 829..2117
 *     producent konci na 1317, protoze `C0F08184` = 0x525 zustal nativni
 *     prekryv 829..1317 = 489 radku;  489/1288 x 480 = 182,2 radku LCD
 *     ZMERENO: 182 zivych radku  ⇒ shoda na desetinu radku
 * Spotrebitel (okno) se posunul, PRODUCENT ne.
 *
 * `C0F08184` je presne ten registr, ktery Bilal nastavuje VZDY SPOLU s oknem
 * (`(RAW_V-1) + Preview_V_Recover`). Zvednuti je znamo jako bezpecne — B1111
 * ho dalo na 2339 a LV prezilo.
 *
 * PREDIKCE (zapsana PRED testem):
 *   08184 = 2117 (0x845) ⇒ producent dosahne az na spodni hranu okna
 *   ⇒ zivy pas se rozsiri z 182 radku na (temer) celych 480
 *   ⇒ pokud zustane zmrzly pas, hranice se posune a rekne, KDO dalsi nestaci
 * ========================================================================== */
#define PROD_END        0             /* vetev A: C0F08184 (nativ 1317) */
#define PLANE_VAL       0x05C50207u      /* vetev A: 37A70/37AD0/37B8C (nativ 0x05250207) */

/* ===== R005 — SPRAVNA CESTA K `C0F08184` ===================================
 * R004 melo `PROD seen=0`: registr NEPROCHAZI single-write cestou `0xFF290C80`.
 * Duvod nalezen v ROM (sken 2026-08-27): `C0F08184` je v 5D3 ROM **vyhradne
 * v pair-listech**, 10 vyskytu, per-mode hodnoty:
 *     1317 (X1 film i foto) · 1379 (x5) · 691 (60p)
 * ⇒ commituje ho **pair-list writer `FUN_00290F98`** (= ENGIO_WRITE), tedy
 * presne Bilaluv chokepoint. Handler dostava v `regs[0]` pole dvojic
 * (adresa, hodnota) ukoncene `0xFFFFFFFF`.
 *
 * ⚠️ Cisty `crop_rec` si na tutez adresu instaluje vlastni hook. Muze dojit ke
 * kolizi — proto se navratovy kod instalace TISKNE (`lst ins=`), aby se to
 * poznalo z logu a ne az z chybejiciho efektu.
 * ========================================================================== */
#define LIST_HOOK_ADDR  0xFF290F98
#define LIST_HOOK_ORIG  0xE51FC15C

static volatile int      lst_ret  = -1;
static volatile uint32_t lst_hits = 0, lst_seen = 0, lst_subs = 0, lst_skip = 0, lst_nat = 0;

static void list_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    lst_hits++;
    uint32_t *b = (uint32_t *)regs[0];
    if (!b) return;

    /* R006 — KLIC Z TEHOZ OBJEKTU, KTERY PATCHUJEME.
     * R005 substituoval podle `crop_preset_index` (= polozka MENU) a trefil se
     * do 3x3 konfigurace: cely beh mel `6804 = 528011b`, presto `08184` dosedlo
     * na 2117 a okno se posunulo. To je presne korenova pricina zapsana
     * 2026-08-26 (`project_ROOT_CAUSE_armed_into_3x3`) — a zopakoval jsem ji.
     * Ziveho `C0F06804` se ptat nejde: v okamziku commitu jeste drzi STAROU
     * hodnotu (setup listu prepina rezim teprve tim commitem).
     * ⇒ Klic se bere Z LISTU SAMOTNEHO: substituuj jen tehdy, kdyz TENTYZ list
     *   nese `C0F06804 = 0x0962011B`. Je to sebeidentifikujici a na casovani
     *   nezavisle. */
    uint32_t *p;
    int is_1x3 = 0, off = -1;
    for (p = b; *p != 0xFFFFFFFFu; p += 2)
    {
        if (*p == 0xC0F06804u && p[1] == 0x0962011Bu) is_1x3 = 1;
        if (*p == 0xC0F08184u) { off = (int)(p - b); lst_nat = p[1]; }
    }
    if (off < 0) return;
    lst_seen++;
    if (!is_1x3) { lst_skip++; return; }
    if (!PROD_END) return;
    b[off + 1] = PROD_END;
    lst_subs++;
}

static volatile int      engio_ret  = -1;
static volatile uint32_t pan_seen   = 0;
static volatile uint32_t pan_subs   = 0;
static volatile uint32_t pan_nat_d4 = 0;
static volatile uint32_t pan_nat_dc = 0;
static volatile uint32_t prod_seen = 0, prod_subs = 0, prod_rev = 0, prod_nat = 0;
static volatile uint32_t plane_subs = 0, plane_rev = 0;
static volatile uint32_t p37_seen = 0, p37_last = 0, p37_ca = 0;
static volatile uint32_t f37_n = 0;              /* R028: cela rodina C0F37xxx */
static uint32_t f37_reg = 0, f37_val = 0, f37_ca = 0;
static volatile uint32_t ed9_nat = 0, ed9_subs = 0, ed9_rev = 0;

/* ===== R014 — CELY DESKRIPTOR EDMAC#9, PASIVNE =============================
 * Kodovani nalezeno v ML `src/edmac.c` (`edmac_get_info`):
 *     base+0x0C = (yn<<16)|xn      base+0x10 = (yb<<16)|xb   <- "Size B"
 *     base+0x14 = (ya<<16)|xa      base+0x18 = off1b
 *     base+0x1C = off2b            base+0x20 = off1a
 *     base+0x24 = off2a            base+0x28 = off3
 * a `base(kanal) = {0xC0F04000,0xC0F26000,0xC0F30000}[ch>>4] + ((ch&0xF)<<8)`
 *   ⇒ kanal 9 = 0xC0F04900, kanal 24 (0x18) = 0xC0F04800.
 *
 * ⚠️ `C0F04910` NENI hlavni velikost — je to blok B (`yb`/`xb`). Bilaluv komentar
 * „Size B" to rika presne. Zapsat tam 1477 misto nativnich 159 byl 9x nesmysl
 * a shodilo to stavovy struct na nuly (R012).
 * Tenhle blok jen CTE cely deskriptor, aby se dalo urcit, ktere pole nese vysku
 * a jaka hodnota tam patri. Zadny zapis. */
static uint32_t ed9d[8], ed9m[8];
static int ed9_cap = 0;

/* R015 — OPRAVA MERENI. `shamem_read()` cte STINOVOU kopii hodnot, ktere prosly
 * engio cestou. EDMAC deskriptory se nastavuji pres `SetEDmac` primym zapisem do
 * MMIO, takze ve stinu NEJSOU — R014 proto vratilo same nuly (krome `+0x10`,
 * ktery jsme tam sami zapsali my v R012).
 * Ctou se proto OBE varianty vedle sebe: `sh` = stin, `mm` = primy MMIO. */
/* ===== R016 — ZACHYTIT CANONUV VLASTNI ZAPIS DESKRIPTORU ===================
 * Dekompilace `SetEDmac` (0xFFA02DB8) -> worker `FUN_00802C84` dala definitivni
 * mapu (a sedi na ML `struct edmac_info` do jednoho):
 *     base+0x0C = (yn<<16)|xn   maska 0x0FFF1FFF
 *     base+0x10 = (yb<<16)|xb   maska 0x7FFFFFFE   <- „Size B"
 *     base+0x14 = (ya<<16)|xa   maska 0x7FFFFFFE
 *     base+0x18 = off1b   +0x1C = off2b   +0x20 = off1a   +0x24 = off2a   +0x28 = off3
 * a cely deskriptor se zapisuje JEDNIM BLOKOVYM ZAPISEM 8 registru od `base+0x0C`
 * pres `EngDrvOuts`. ⇒ Tady je videt VSECH OSM hodnot naraz, presne jak je Canon
 * posila — misto abychom hadali jedno pole.
 *
 * `yb` ma 15 bitu, takze 1477 se tam VEJDE; R012 tedy nespadlo na rozsah, ale na to,
 * ze jsme menili 1 pole z 8. Ctení MMIO tu nepomuze (vraci nuly) a stin ma jen
 * to, co samo proslo engio cestou.
 *
 * Kanal 9 = 0xC0F04900 ⇒ blok zacina na 0xC0F0490C. PASIVNE, zadny zapis. */
#define EDO_HOOK_ADDR 0xFF290DA4
#define EDO_HOOK_ORIG 0xE92D47FC

static volatile int      edo_ret  = -1;
static volatile uint32_t edo_hits = 0, edo_ch9 = 0;
static uint32_t edo_w[8];

/* ===== R019 — ZACHYTIT BLOKY ROVINY ========================================
 * Sken ROM (2026-08-28) nasel kompaktni per-mode listy roviny na `0xFFE637E0`+:
 *   `C0F37A6C..37AAC` (17 dvojic) a `C0F37B88..37BDC` (18 dvojic), oboje 4x
 *   (rovina 3950 foto / 1380 x5 / 1318 X1 / 692 60p) ⇒ rovina = 35 registru,
 *   z toho se mezi rezimy meni DEVET. My psali TRI.
 *   ⇒ [[reference_rovina_je_9_registru_ne_3_2026_08_28]]
 *
 * Hodnoty pro nas cil ale z ROM dopocitat NEJDE: pomer `37A84hi/V` je
 * 0,917 (X1) / 0,941 (x5) / 0,918 (foto) — zadna cista formule, a odvozovat ji
 * ze tri bodu je numerologie.
 * ⇒ Misto hadani se zachyti, co Canon v kazdem rezimu SKUTECNE zapisuje.
 * Bloky se pisou pres `EngDrvOuts` stejne jako EDMAC deskriptory, takze staci
 * rozsirit filtr uz existujiciho hooku. Ciste pasivni.
 *
 * ⚠️ x5 sadu NELZE prehrat verbatim (user 2026-08-28): x5 cte vodorovne jinak
 * (readout H_kod 491 vs 283; rovina H 936 vs 520), takze by se nastavil H, ktery
 * readout nedodava. Menit lze jen svisla pole. */
#define PLA_BASE  0xC0F37A6Cu
#define PLB_BASE  0xC0F37B88u
static volatile uint32_t edo_pla = 0, edo_plb = 0;
static volatile uint32_t blk_n = 0;
static uint32_t blk_base = 0, blk_w0 = 0, blk_ca = 0;
static uint32_t pla_w[17], plb_w[18];

/* ══ R031: LOV NA C0F115xx — kdo v X1 zapisuje instanci C0F11548 ═════════════
 * R030 dokazal, ze FUN_ff68b91c se v X1 NEVOLA (hits=0), ale hodnota
 * 1154c=0x027D0280 v shadow JE ⇒ musela projit jednou ze dvou cest:
 *   ROV = engio_write pair-list (0xFF290F9C)  ... 12270 volani/beh
 *   EDO = EngDrvOuts blokovy zapis (0xFF290DA4) ... 7887 volani/beh
 * Filtrujeme obe na C0F115xx. Pasivni. */
#define I15_RING 6
static volatile uint32_t i15_n = 0;                      /* blokovy zapis */
static uint32_t i15_base[I15_RING], i15_ca[I15_RING], i15_ds[I15_RING], i15_ms[I15_RING];
static uint32_t i15_w[I15_RING][8];
#define L15_RING 8
static volatile uint32_t l15_n = 0;                      /* pair-list */
static uint32_t l15_reg[L15_RING], l15_val[L15_RING], l15_ca[L15_RING];
static uint32_t l15_ds[L15_RING], l15_ms[L15_RING];

static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    edo_hits++;
    uint32_t base = regs[0];
    uint32_t *b = (uint32_t *)regs[1];
    if (!b || ((uint32_t)b & 3)) return;

    /* R028: celá rodina C0F37xxx, ne jen dvě přesné báze — blok muze zacinat
     * jinde nez na hlave listu a pak by stary filtr mlcel. */
    /* R031: instance C0F115xx blokove (tudy jde FUN_ff68b91c -> EngDrvOuts) */
    if ((base & 0xFFFFFF00u) == 0xC0F11500u) {
        uint32_t j = i15_n % I15_RING;
        i15_base[j] = base;
        i15_ca[j]   = (uint32_t)PATCH_HOOK_CALLER();
        i15_ds[j]   = (uint32_t)lv_dispsize;
        i15_ms[j]   = (uint32_t)get_ms_clock();
        for (int k = 0; k < 8; k++) i15_w[j][k] = b[k];
        i15_n++;
    }

    if ((base & 0xFFFFF000u) == 0xC0F37000u) {
        blk_n++;
        blk_base = base;
        blk_w0   = b[0];
        blk_ca   = (uint32_t)PATCH_HOOK_CALLER();
    }

    if (base == 0xC0F0490Cu) {                       /* EDMAC#9 deskriptor */
        for (int i = 0; i < 8; i++) edo_w[i] = b[i];
        edo_ch9++;
        return;
    }
    if (base == PLA_BASE) {                          /* rovina, blok A */
        for (int i = 0; i < 17; i++) pla_w[i] = b[i];
        edo_pla++;
        return;
    }
    if (base == PLB_BASE) {                          /* rovina, blok B */
        for (int i = 0; i < 18; i++) plb_w[i] = b[i];
        edo_plb++;
        return;
    }
}

/* ===== R028 — KDO PISE ROVINU: SNIFFER PAIR-LISTU =========================
 * Dekompilace `LVx1_StartPreproPath` (0xFF49175C, 2026-08-28) ukazala, ze
 * per-snimkova prestavba rovinu NEPISE — sype jen stineni (`C0F37AE4/AF0/AFC/B08`)
 * a Hivshd/DEFM. ⇒ [[reference_startprepropath_nesaha_na_rovinu_2026_08_28]]
 *
 * A merenim uz vime, ze rovina nechodi ani jednou z cest, ktere hlidame:
 *     beh pt028141839:  P37 seen=0   (single write, `_EngDrvOut` 0xFF290C80)
 *                       PLA n=0 PLB n=0  (blok, `EngDrvOuts` 0xFF290DA4)
 * pritom oba hooky prokazatelne strili (`pan_seen=8`, `edo_hits=11482`).
 * ⇒ Zbyva treti cesta: PAIR-LIST pres `engio_write` 0xFF290F98 — presne format,
 *   v jakem ty listy v ROM lezi (`c0f37a6c 00000002 c0f37a70 05250207 ...`).
 *
 * Na 0xFF290F98 sahat NESMIME (kolize s hookem `crop_rec`, R006 => dva behy
 * zustaly ve 3x3). Reseni: hooknout NASLEDUJICI instrukci.
 *     ff290f98: e51fc15c  ldr ip,[pc,#-0x15c]
 *     ff290f9c: e8900006  ldm r0,{r1,r2}      <- r0 je porad pair list
 * Na `+4` tedy jeste plati r0 = seznam a `LR` = volajici (zadne BL mezitim).
 * Instrukce neni PC-relativni, takze je bezpecne ji presunout do trampoliny.
 * crop_rec si nechava F98, my bereme F9C — zadna kolize, obe se provedou.
 *
 * `rov_hits` pocita VSECHNY commity, aby nula u `rov_seen` byla dukaz, ne ticho
 * ⇒ [[feedback_diagnostika_vlastni_kanal]]. Cely hook je jen cteni. */
#define ROV_HOOK_ADDR 0xFF290F9Cu
#define ROV_HOOK_ORIG 0xE8900006u        /* ldm r0,{r1,r2} */
#define ROV_RING      6
#define ROV_MAXPAIR   128                /* strop proti utrzenemu seznamu */

static volatile int      rov_ret  = -1;
static volatile uint32_t rov_hits = 0;   /* vsechny commity pair-listu */
static volatile uint32_t rov_seen = 0;   /* jen listy nesouci C0F37xxx */
static uint32_t rov_ca[ROV_RING], rov_lp[ROV_RING], rov_np[ROV_RING];
static uint32_t rov_ms[ROV_RING], rov_r68[ROV_RING];
static uint32_t rov_v[ROV_RING][9];

/* devitka, ktera se mezi rezimy skutecne meni
 * ⇒ [[reference_rovina_je_9_registru_ne_3_2026_08_28]] */
static const uint32_t ROV_REG[9] = {
    0xC0F37A70u, 0xC0F37A74u, 0xC0F37A78u, 0xC0F37A80u, 0xC0F37A84u,
    0xC0F37B88u, 0xC0F37B8Cu, 0xC0F37B90u, 0xC0F37B98u };

static void rov_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    rov_hits++;
    uint32_t *b = (uint32_t *)regs[0];
    if (!b || ((uint32_t)b & 3)) return;

    /* R031: hledej C0F115xx i v pair-listu (dela se PRED filtrem C0F37xxx,
     * ktery jinak zaznam zahodi pres `if (!found) return;`) */
    {
        uint32_t m = 0;
        while (m < ROV_MAXPAIR && b[2 * m] != 0xFFFFFFFFu) {
            uint32_t r15 = b[2 * m];
            if ((r15 & 0xFFFFFF00u) == 0xC0F11500u) {
                uint32_t j = l15_n % L15_RING;
                l15_reg[j] = r15;
                l15_val[j] = b[2 * m + 1];
                l15_ca[j]  = (uint32_t)PATCH_HOOK_CALLER();
                l15_ds[j]  = (uint32_t)lv_dispsize;
                l15_ms[j]  = (uint32_t)get_ms_clock();
                l15_n++;
            }
            m++;
        }
    }

    uint32_t vals[9];
    for (int k = 0; k < 9; k++) vals[k] = 0;

    int found = 0;
    uint32_t n = 0;
    while (n < ROV_MAXPAIR && b[2 * n] != 0xFFFFFFFFu) {
        uint32_t r = b[2 * n];
        if ((r & 0xFFFFF000u) == 0xC0F37000u) {
            found = 1;
            for (int k = 0; k < 9; k++)
                if (r == ROV_REG[k]) vals[k] = b[2 * n + 1];
        }
        n++;
    }
    if (!found) return;

    uint32_t i = rov_seen % ROV_RING;
    rov_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    rov_lp[i]  = (uint32_t)b;
    rov_np[i]  = n;
    rov_ms[i]  = (uint32_t)get_ms_clock();
    rov_r68[i] = shamem_read(0xC0F06804u);
    for (int k = 0; k < 9; k++) rov_v[i][k] = vals[k];
    rov_seen++;
}

/* ===== R025 — VSECHNY ZAPISY VYPNUTY (Err70, 2026-08-28) ==================
 * User: „obraz je freeznuty ... slo do err70".
 * Pricina: pri praci na DebugMsg odposlechu jsem nechal ZAPNUTE vsechny paky
 * z R009/R012/R017 (`RAMP_OUT_V=1440`, `PROD_END=1477`, `G164_VAL=1478`) a
 * stavel na ne pasivni diagnostiku. Kamera tedy cely cas jela se sadou, o ktere
 * VIME, ze pada na x5 geometrii a hladovi — az to doslo do Err70.
 * ⇒ PRAVIDLO: kdyz se pridava diagnostika, paky se VYPINAJI. Nikdy nestavet
 *   merici nastroj nad ozbrojenou konfiguraci.
 * Tenhle build: RAMP_OUT_V=0 · PROD_END=0 · G164_VAL=0 · PAN_DOWN=0 ·
 *               GATE_OPEN=0 · DM_ARM=0 · trojice se nepise ⇒ ciste PASIVNI.
 * ========================================================================== */

/* ===== R020 — ODPOSLECH CANONOVÝCH DEBUG ZPRAV =============================
 * `DryosDebugMsg` je v RAM na 0x00005B90 (ML stub: 0xFF9F6350 - RAM_OFFSET
 * 0xFF9F07C0), prvni instrukce `0xE92D000F` = `stmfd sp!,{r0-r3}` (varargs).
 * Sedi na `func_0x02e05b90` z dekompilace `LVx1_SetPreproPath` i `SetEDmac`.
 *
 * PROC: Canon o cele prepro ceste mluvi sam. V ROM jsou pro KAZDY rezim tytez
 * zpravy, mimo jine:
 *     0xFF4915B4  LVx1_SetPreproPath[%d]
 *     0xFF491AD0  LVx1_StartPreproPath  Hiv_H1st Start
 *     0xFF491AFC  LVx1_StartPreproPath  Hiv_H1st InComplete   <- SELHANI
 *     0xFF491EBC  LVx1_StartPreproPath  Hiv[%#lx][%#lx]       <- parametry roviny
 * R017 spadl na x5 geometrii POTICHU; s timhle by Canon rekl proc.
 *
 * NAVRH: hook nic neformatuje a nezapisuje — jen ulozi cas, ukazatel na
 * formatovaci retezec a dva argumenty. Retezec je v ROM, takze se da vypsat
 * az pri dumpu (`%s` na ten ukazatel), mimo horkou cestu.
 * FILTR: jen rodina *PreproPath (0xFF491000..0xFF49C000), SSDEV a asserty —
 * bez nej by kruh zahltily tisice zprav za sekundu (proto stock `dm-spy`
 * tridu 21 rovnou zahazuje).
 *
 * ⚠️ `arg2` se cte ze `stack[0]` podle AAPCS (args 1-4 v r0-r3, dalsi na zasobniku).
 * U zprav s jednim argumentem je to smeti — proto se u kazde radky tiskne i `fmt`,
 * aby slo poznat, kolik argumentu ta zprava vlastne ma. */
static const char *log_path(const char *name);   /* definice niz */

/* R026 — HOOK NA CIL SKOKU, ne na prepsane misto.
 * Na `0x5B90` (DryosDebugMsg) uz je `b 0x85F90` — patchnul to ML patch manager
 * (u 0xE5708 lezi ulozena puvodni instrukce `e92d000f`, jeho podpis). Proto tam
 * `patch_hook_function` vraci E_PATCH_OLD_VALUE_MISMATCH.
 * ⇒ Hookujeme CIL. Na 0x85F90 je `e92d000c` = `stmfd sp!,{r2,r3}`, tedy prvni
 * instrukce te funkce; v tu chvili jsou r0-r3 jeste PUVODNI argumenty DebugMsg:
 *     r0 = class, r1 = level, r2 = fmt, r3 = arg1
 * Overeno ctenim za behu (dva nezavisle behy daly totez). */
#define DM_HOOK_ADDR  0x00085F90u
#define DM_HOOK_ORIG  0xE92D000Cu
#define DM_RING       1024

static volatile int      dm_ret  = -1;
static volatile uint32_t dm_seen = 0, dm_n = 0;
static uint32_t dm_ms[DM_RING], dm_fmt[DM_RING], dm_a1[DM_RING], dm_a2[DM_RING];
/* R028 — VOLAJICI. Ghidra xref na retezec `LVx1_StartPreproPath` vraci 0 (projekt
 * `rom1_full` je light analyza, `Subroutine References` je vypnuty), takze funkci
 * staticky nenajdeme. Ale na `0x5B90` je SKOK, ne volani ⇒ `LR` porad drzi
 * navratovou adresu do volajiciho. Zaznamename ji a mame adresu z bezici kamery. */
static uint32_t dm_ca[DM_RING];
static uint32_t dm_words[4];
/* R022 — na 0x5B90 je `ea0200fe` = nepodmineny skok. Cil se spocita z instrukce:
 *     target = adresa + 8 + (imm24 << 2),  imm24 = instr & 0xFFFFFF
 * Zbyla tri slova (`e92d41f0 e59f612c e1a05001`) presne odpovidaji ROM od
 * 0xFF9F6354, takze RAM kopie JE ta funkce — jen ma prvni instrukci prepsanou.
 * ⇒ hookovat se musi CIL skoku. Tenhle beh ho jen precte. */
static uint32_t dm_tgt = 0, dm_tw[6];
#define DM_ARM 1        /* R026: hookujeme cil skoku (0x85F90) */

/* ===== R023 — PREVZIT LOGOVANI OD ML, AUTOMATICKY =========================
 * ML ma `dm-spy` uz v jadre a je NAINSTALOVANY (skok na 0x5B90 -> `my_DebugMsg`
 * na 0x85F90, ktera zacina `if (!buf) return;`). Rucne se ovlada polozkou
 * **Debug -> „DM Log"**:
 *     1. stisk  = `buf = fio_malloc(1 MB)` + patch DryosDebugMsg, hlaska
 *                 „Now logging... ALL DebugMsg's :)"
 *     2. stisk  = `dump_seg(buf, len, "dm.log")`, hlaska „Saved %d bytes"
 *
 * Tenhle blok to dela ZA UZIVATELE:
 *   - pri nacteni modulu jednou zavola `debug_intercept()` => zacne logovat
 *     (kdyby uz beh probihal, prvni volani ho ulozi a vynuluje — taky v poradu)
 *   - po poslednim dumpu zavola podruhe => ulozi `dm.log` na kartu
 * Zadne nase patchovani, zadna kolize — jen pouzivame, co ML uz umi.
 *
 * ⚠️ `my_DebugMsg` zahazuje tridu 21 (engio), takze `SetEDmac` v logu nebude.
 * Prepro rodina jede tridou 0xAD, ta se zachyti — a o tu nam jde. */
/* ⛔ `debug_intercept` NENI v tabulce symbolu jadra (`5D3_123.sym`: 0 vyskytu,
 * zatimco `dump_seg`, `patch_hook_function`, `NotifyBox`, `shamem_read` tam jsou).
 * Volani by zpusobilo, ze se modul VUBEC NENACTE (nerozpusteny symbol).
 * ⇒ Start logovani musi udelat uzivatel jednim stiskem Debug -> „DM Log".
 *
 * Ulozit uz ale zvladneme sami: `dump_seg` exportovany JE, a ukazatel na ML
 * buffer se da precist z literaloveho poolu trampoliny:
 *     0x85F94: `e59f3068` = ldr r3,[pc,#0x68]  ⇒  literal na 0x85F94+8+0x68 = 0x86004
 *     MEM(0x86004)        = &buf
 *     MEM(MEM(0x86004))   = samotny buffer
 * `len` je dalsi static ze stejneho souboru, takze bude nekde vedle `&buf`.
 * Tenhle beh to jen PRECTE, at nehadam. */
#define DM_AUTO 0
#define DM_LIT  0x00086004u
static uint32_t dm_lit = 0, dm_bufp = 0, dm_near[6];
static volatile int dm_armed = 0;

/* R027 — UZSI FILTR + OKNO KOLEM PRECHODU.
 * Prvni beh: `videno=367481`, filtrem proslo `15466`, kruh 192 ⇒ ulozeno jen
 * poslednich **84 ms** z 30 s behu. Prechod do 1x3 (~2800 ms) byl davno pryc.
 * Zahlcuji zpravy opakovane KAZDY SNIMEK:
 *     [WBITG] · [FST] · [AEITG] (0xFF499xxx) · Rec_HD_* (0xFF497xxx)
 * ⇒ filtr jen na `LVx1_*` rodinu (0xFF491000..0xFF492200) + SSDEV + asserty,
 *   kruh 1024, a hlavne: sber se ARMUJE az pri prepnuti do 1x3 a ZASTAVI se,
 *   kdyz je kruh plny ⇒ dostaneme presne to okno, ktere nas zajima. */
static int dm_keep(uint32_t f)
{
    if (f >= 0xFF491000u && f < 0xFF492200u) return 1;   /* LVx1_* prepro path */
    if (f >= 0xFF342F00u && f < 0xFF343100u) return 1;   /* SSDEV_SetSsDevelopPathParam */
    if (f == 0xFF9F2115u || f == 0xFF8CE975u || f == 0xFF9FCA9Bu) return 1;  /* asserty */
    return 0;
}

static void dm_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    dm_seen++;
    if (!dm_armed || dm_n >= DM_RING) return;   /* okno: od prepnuti do 1x3, do naplneni */
    uint32_t f = regs[2];
    if (!dm_keep(f)) return;
    uint32_t i = dm_n;
    dm_ms[i]  = (uint32_t)get_ms_clock();
    dm_fmt[i] = f;
    dm_a1[i]  = regs[3];
    dm_a2[i]  = stack ? stack[0] : 0;
    dm_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    dm_n++;
}

static void write_dm(void)
{
    FILE *f = FIO_CreateFile(log_path("DM.TXT"));
    if (!f) return;
    char h[620];
    int n = snprintf(h, sizeof(h),
        "cam_dump DM — ins=%d videno=%d ulozeno=%d (kruh %d, plny=%d) arm=%d \n"
        "skutecne na 0x5b90: %08x %08x %08x %08x   (cekal jsem %08x)\n"
        "skok -> 0x%x: %08x %08x %08x %08x %08x %08x\n"
        "ML buf: &buf=0x%x buf=0x%x | okoli: %08x %08x %08x %08x %08x %08x\n"
        "t fmt a1 a2 volajici | zprava\n", (int)dm_ret, (int)dm_seen, (int)dm_n, (int)DM_RING,
        (int)(dm_n >= DM_RING), (int)DM_ARM,
        (unsigned)dm_words[0], (unsigned)dm_words[1],
        (unsigned)dm_words[2], (unsigned)dm_words[3], (unsigned)DM_HOOK_ORIG,
        (unsigned)dm_tgt, (unsigned)dm_tw[0], (unsigned)dm_tw[1], (unsigned)dm_tw[2],
        (unsigned)dm_tw[3], (unsigned)dm_tw[4], (unsigned)dm_tw[5],
        (unsigned)dm_lit, (unsigned)dm_bufp,
        (unsigned)dm_near[0],(unsigned)dm_near[1],(unsigned)dm_near[2],
        (unsigned)dm_near[3],(unsigned)dm_near[4],(unsigned)dm_near[5]);
    FIO_WriteFile(f, h, n);
    uint32_t cnt = (dm_n < DM_RING) ? dm_n : DM_RING;
    for (uint32_t k = 0; k < cnt; k++) {
        uint32_t i = k;
        char l[220];
        int ln = snprintf(l, sizeof(l), "%d %x %x %x %x | %s\n",
                          (int)dm_ms[i], (unsigned)dm_fmt[i],
                          (unsigned)dm_a1[i], (unsigned)dm_a2[i], (unsigned)dm_ca[i],
                          (char *)dm_fmt[i]);
        FIO_WriteFile(f, l, ln);
    }
    FIO_CloseFile(f);
}

static void capture_edmac(void)
{
    if (ed9_cap) return;
    for (int i = 0; i < 8; i++) {
        uint32_t a = 0xC0F04900u + 0x0Cu + (uint32_t)i * 4u;
        ed9d[i] = shamem_read(a);
        ed9m[i] = MEM(a);
    }
    ed9_cap = 1;
}

static void engio_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    uint32_t r = regs[0];

    /* ===== R011 — KDO OBNOVUJE TROJICI? =====================================
     * `C0F37A70` a `C0F37B8C` se v ROM vyskytuji VYHRADNE v pair-listech; do kodu
     * se nedostanou. Odkaz na list `0xFF95BCD0` je v ROM jen JEDEN (tabulka
     * 0xFFA22E9C) a na tu tabulku neukazuje nic — ani bajtovy sken, ani Ghidra
     * xref. ⇒ adresuje se pocitane (baze+index), staticka analyza sem nedosahne.
     *
     * Otazka se tim obraci na behovou: chodi obnova pres SINGLE-write cestu
     * (`_EngDrvOut`, tenhle hook), nebo pres pair-list (`0xFF290F98`, kam sahat
     * nesmime kvuli kolizi s crop_rec)?
     * Kdyz `p37_seen > 0`, mame ji v ruce a muzeme substituovat primo tady —
     * bez souboje, protoze bychom psali PRESNE v okamziku, kdy pise Canon.
     * `p37_ca` zachyti volajiciho => rovnou vime, ktera funkce to je. */
    /* R028: nejdriv catch-all na celou rodinu — at „nula" znamena „nikdo",
     * a ne „nikdo z te trojice, kterou jsme si vybrali". */
    if ((r & 0xFFFFF000u) == 0xC0F37000u) {
        f37_n++;
        f37_reg = r;
        f37_val = regs[1];
        f37_ca  = (uint32_t)PATCH_HOOK_CALLER();
    }

    if (r == 0xC0F37A70u || r == 0xC0F37AD0u || r == 0xC0F37B8Cu) {
        p37_seen++;
        p37_last = regs[1];
        p37_ca   = (uint32_t)PATCH_HOOK_CALLER();
    }

    if (r == 0xC0F08184u) {
        prod_seen++;
        prod_nat = regs[1];
        if (!PROD_END) return;
        if (shamem_read(0xC0F06804) != 0x0962011Bu) return;   /* R006: zivy readout */
        if (lv_dispsize != 1) return;
        regs[1] = PROD_END;
        prod_subs++;
        return;
    }

    if (r != 0xC0F383D4u && r != 0xC0F383DCu) return;
    pan_seen++;
    if (r == 0xC0F383D4u) pan_nat_d4 = regs[1]; else pan_nat_dc = regs[1];

    if (!PAN_DOWN) return;
    /* R006 — hradlo na ZIVY readout, ne na polozku menu. R005 s menu-hradlem
     * posunul okno ve 3x3 (cely beh 6804=528011b) = zmereny nesmysl. */
    if (shamem_read(0xC0F06804) != 0x0962011Bu) return;
    if (lv_dispsize != 1) return;

    uint32_t y = (regs[1] >> 16) + PAN_DOWN;
    regs[1] = (y << 16) | (regs[1] & 0xFFFFu);
    pan_subs++;
}

/* ===== B-VETEV, KROK 1 — PASIVNI RECON IPC PAYLOADU ========================
 * Cil vetve B (user 2026-08-27): otevrit zmensovaci stupen = EEKO quad, ktery je
 * v X1 zavreny hradlem `g_config[1]`. Hradlo je overene SYROVYM disasmem:
 *     1e151da  ldr r0,[r4,#4]     <- r4 = g_config (0x01E81A80)
 * a `g_config` je prosta kopie IPC payloadu (0x1F0 B), kterou `fn15178` memcpy-uje
 * jako PRVNI instrukci. ⇒ patchovat lze jen payload U ZDROJE.
 *
 * Zdroj je `FUN_00510FB8` — dekompilace potvrzuje: alokuje 0x1F0 pod jmenem
 * `__PathDrvWrap_EekoSsrawToYuvLvPath` a dela `memcpy(alloc, param_1, 0x1F0)`.
 *
 * ⚠️ PROC RECON A NE ROVNOU PATCH:
 * Pamet tvrdi „`b4_hook` v X1 NEVYSTRELI NIKDY" (4 pruchody, vsechny ds=5/10,
 * vsechny s x5 geometrii 1152x768). To si ale ODPORUJE s dnesnim cistym baseline:
 * v X1 je `C0F11394 = 4f9076f` = 1274x1904, tedy X1 geometrie — a tu EEKO pocita
 * z `g_config`. Kdyby zadny X1 payload neprisel, muselo by tam byt 768.
 * ⇒ Stare mereni je nejspis neuplne (modul nacteny az po setupu?). Tohle kolo to
 * rozhodne: hook od nacteni modulu, ZADNE hradlo, ZADNY zapis, jen zaznam.
 * ========================================================================== */
#define B4_HOOK_ADDR  0xFF510FB8
#define B4_HOOK_ORIG  0xE92D4070        /* stmdb sp!,{r4,r5,r6,lr} */
#define B4_RING       6

static volatile int      b4_ret  = -1;
static volatile uint32_t b4_hits = 0;
static uint32_t b4_ds[B4_RING], b4_g0[B4_RING], b4_g1[B4_RING];
static uint32_t b4_h[B4_RING], b4_v[B4_RING], b4_r6804[B4_RING];

/* ===== B-VETEV, KROK 2 — OTEVRIT HRADLO QUADU ==============================
 * Recon (beh `pt027180626`) rozhodl spor a vyvratil stary verdikt:
 *     B4[0] ds=1 6804=56601eb g0=5 g1=0 H=1152 V=768    <- x5 payload
 *     B4[1] ds=1 6804=962011b g0=1 g1=1 H=1904 V=1274   <- X1 1x3 payload PRICHAZI
 * ⇒ „b4_hook v X1 nevystreli nikdy" NEPLATI. Payload s X1 geometrii chodi
 * a nese hradlo `p[1] = 1` primo v sobe.
 * Taky je videt, PROC se stare mereni zmylilo: `B4[0]` ma `ds=1`, ale nese x5
 * payload — `lv_dispsize` v tu chvili LZE. Spolehlivy klic je `g0` + zivy `6804`.
 *
 * Paka: `p[1] = 0` = otevrit EEKO quad, tedy jediny stupen, ktery na 5D3
 * prokazatelne svisle zmensuje (v x5 dela 1380 -> 768).
 * Klic: `p[0] == 1` (X1 entry) A zivy `6804 == 0x0962011B` (1x3) — obe z TEHOZ
 * okamziku, jedno z patchovaneho objektu, druhe z HW.
 * JEDNA PAKA: pan i producent jsou vypnute, at je videt jen tenhle ucinek.
 * ========================================================================== */
#define GATE_OPEN 0                      /* VYPNUTO: g1=0 samotne je mrtve (11548 -> bypass) */

/* ===== R017 — ZDROJ CISLA 1274 =============================================
 * Otazka „kdo omezuje develop-OUT na 1274" ma odpoved: NIKDO ho neomezuje,
 * ICU to cislo posle. Dve nezavisle nohy:
 *   ROM  (26.8.): `C0F11394` se v celem firmwaru pise na JEDINEM miste — EEKO
 *                 setter 0x01E07488, hodnota z `r4[0x18]`, bez hradla.
 *   MERENI (dnes): zachyceny X1 payload nese `V = 1274` PRIMO:
 *                 `B4[1] g0=1 g1=1 H=1904 V=1274`
 * `g_config` je prosta kopie payloadu, `fn15178` pocita `outV = pomer x g[+0x164]`,
 * a pomer je v X1 `1/1` ⇒ 1274 projde beze zmeny az do registru.
 * Uplne stejny mechanismus jako v x5, kde payload nese `V = 768`.
 *
 * ⚠️ Samotne `g164` se NIKDY netestovalo: 26.8. se menilo vzdy SPOLU s `g1=0`,
 * a dnes vime, ze `g1=0` samo odstavi ICU resizer do bypassu ⇒ ty dva pokusy se
 * navzajem znehodnotily.
 *
 * Tenhle build doplnuje `g164` k jiz drzici rovine 1478 ⇒ POPRVE koherentne:
 *     rovina (SSLT +0x1c = 1440, C0F08184 = 1477)  a  develop-OUT = 1478
 * PREDIKCE: `C0F11394` = 0x05C5076F (1478x1904); `hdsz` ukaze, jestli HD buffer
 * poroste s nim; `chg` ma byt lepsi nez 28 z R011 (tam byl vystup MENSI nez rovina). */
#define G164_VAL 0                    /* payload +0x164, nativne 1274; 0 = vypnuto */

static volatile uint32_t b4_subs = 0, g164_subs = 0;

static void b4_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    uint32_t a = regs[0];                 /* param_1 = payload, jeste PRED memcpy */
    if (!a || (a & 3)) return;
    volatile uint32_t *p = (volatile uint32_t *)a;
    uint32_t i = b4_hits % B4_RING;
    b4_ds[i]    = (uint32_t)lv_dispsize;
    b4_g0[i]    = p[0];                   /* index rezimu */
    b4_g1[i]    = p[1];                   /* HRADLO quadu */
    b4_h[i]     = p[0x15c / 4];
    b4_v[i]     = p[0x164 / 4];
    b4_r6804[i] = shamem_read(0xC0F06804);
    b4_hits++;

    if (G164_VAL && p[0] == 1u && shamem_read(0xC0F06804) == 0x0962011Bu
        && p[0x164 / 4] != (uint32_t)G164_VAL) {
        p[0x164 / 4] = (uint32_t)G164_VAL;
        g164_subs++;
    }

    if (!GATE_OPEN) return;
    if (p[0] != 1u) return;                                  /* jen X1 entry */
    if (shamem_read(0xC0F06804) != 0x0962011Bu) return;      /* jen zivy 1x3 */
    if (p[1] == 0u) return;                                  /* uz otevrene */
    p[1] = 0u;
    b4_subs++;
}

static void sslt_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    sslt_hits++;
    uint32_t a = regs[0];
    if (!a || (a & 3)) return;
    volatile uint32_t *p = (volatile uint32_t *)a;
    sslt_nat = p[0x1c / 4];                       /* vzdy zaznamenat, i bez zapisu */

    /* R007 — hradlo na ZIVY readout. Z dekompilace `LVx1_SetPreproPath`
     * (`FUN_00491470`) je videt poradi:
     *     FUN_00290F98(pair list)   <- commituje i C0F06804 a C0F08184
     *     FUN_00344BD0(...)         <- TENHLE hook
     * Takze v okamziku, kdy sem dojdeme, uz je readout prepnuty a `6804` drzi
     * spravnou hodnotu. Zadny catch-22 jako u pair-list hooku. */
    if (shamem_read(0xC0F06804) != 0x0962011Bu) return;
    if (lv_dispsize != 1) return;

    /* R008 — zapis `C0F08184` se ODSUD PRESUNUL do polling CBR (viz nize):
     * v okamziku SSLT hooku jeste readout 1x3 NENI. Ten pair list sice nese
     * `C0F08184`, ale hodnotu `6804 = 0x0962011B` v nem NENI — tu vyrabi
     * `crop_rec` vlastnim overridem, jinou cestou. */

    if (RAMP_OUT_V) { p[0x1c / 4] = RAMP_OUT_V; sslt_applied++; }
}

static void lv_liveness_tick(void)
{
    uint32_t a = (uint32_t)vram_lv.vram;
    if (!a) return;
    uint32_t sum = 0;
    for (int i = 0; i < 256; i++) sum = (sum << 1) ^ MEM(a + (uint32_t)i * 1024u);
    if (sum != lv_sum)
    {
        lv_sum = sum;
        lv_chg++;
        lv_last_ms = (uint32_t)get_ms_clock();
    }
}

/* Unikatni prefix z RTC (DDHHMMSS), jednou za sezeni — prevzato z puvodniho
 * cam_dump (B989). Pri vypadku RTC se spadne na uptime, at se aspoň v ramci
 * jednoho sezeni nic neprepisuje. */
static void init_run_no(void)
{
    if (run_no) return;
    struct tm now;
    now.tm_mday = 0; now.tm_hour = 0; now.tm_min = 0; now.tm_sec = 0;
    LoadCalendarFromRTC(&now);
    uint32_t st = (uint32_t)((now.tm_mday % 100) * 1000000
                           + (now.tm_hour % 100) * 10000
                           + (now.tm_min  % 100) * 100
                           +  now.tm_sec  % 100);
    if (!st) st = (uint32_t)(get_seconds_clock() & 0xFFFFFF);
    run_no = st;
}

static const char *log_path(const char *name)
{
    static char lp[64];
    snprintf(lp, sizeof(lp), "ML/LOGS/pt0%08d_%s", (int)run_no, name);
    return lp;
}

/* ===== DUMP OBRAZU =========================================================
 * Dva snimky LV VRAM v ruznych casech po prepnuti do 1x3. Format je zamerne
 * TOTOZNY se starym modulem, aby `analyze_run.sh` fungoval beze zmeny:
 *   pt<id>_001_B.yuv / .log   ~5 s v 1x3
 *   pt<id>_002_T.yuv / .log   ~15 s v 1x3
 * `.yuv` = surove UYVY 720x480 (691 200 B) z `vram_lv.vram`.
 *
 * PROC DVA: rozdil mezi nimi je MERITELNY dukaz, ktera cast obrazu se obnovuje.
 * Kdyz je spodni pas v obou bajtove shodny a horni cast se lisi, mame cerne
 * na bilem „spodek je zmrzly" — misto odhadu od oka.
 * ========================================================================== */
#define DUMP_W 720
#define DUMP_H 480

static uint32_t dump0_ms = 0, dump1_ms = 0, dump2_ms = 0;
static uint32_t lv_since = 0;
static uint32_t lv1x3_since = 0;
static volatile int dumps_done = 0;

static void write_dump(const char *num, const char *tag)
{
    uint32_t a = (uint32_t)vram_lv.vram;
    if (!a) return;

    char nm[24];
    snprintf(nm, sizeof(nm), "%s_%s.yuv", num, tag);
    FILE *f = FIO_CreateFile(log_path(nm));
    if (f)
    {
        FIO_WriteFile(f, (void *)a, DUMP_W * DUMP_H * 2);
        FIO_CloseFile(f);
    }

    snprintf(nm, sizeof(nm), "%s_%s.log", num, tag);
    f = FIO_CreateFile(log_path(nm));
    if (f)
    {
        char h[400];
        int n = snprintf(h, sizeof(h),
            "=== DUMP %s R=%s t=%dms ds=%d ===\n"
            "SENSOR:  06804=%08x 08184=%08x\n"
            "CH0:     38024=%08x 383D4=%08x 383DC=%08x\n"
            "DEV:     11394=%08x 1A00C=%08x 1155C=%08x 3B054=%08x\n"
            "LVBUF:   chg=%d age=%dms  vram=%08x w=%d h=%d pitch=%d\n",
            num, tag, (int)get_ms_clock(), (int)lv_dispsize,
            (unsigned)shamem_read(0xC0F06804), (unsigned)shamem_read(0xC0F08184),
            (unsigned)shamem_read(0xC0F38024), (unsigned)shamem_read(0xC0F383D4),
            (unsigned)shamem_read(0xC0F383DC),
            (unsigned)shamem_read(0xC0F11394), (unsigned)shamem_read(0xC0F1A00C),
            (unsigned)shamem_read(0xC0F1155C), (unsigned)shamem_read(0xC0F3B054),
            (int)lv_chg, (int)((uint32_t)get_ms_clock() - lv_last_ms),
            (unsigned)a, (int)vram_lv.width, (int)vram_lv.height, (int)vram_lv.pitch);
        FIO_WriteFile(f, h, n);
        FIO_CloseFile(f);
    }
    dumps_done++;
}

/* ══ R030: kdo v X1 vola generator, ktery pise C0F11548 ═══════════════════════
 * FUN_ff68b91c(p1, p2, p3, p4, p5=in, p6=out, p7):
 *     FUN_ff68b1f8(buf, p1,p3,p4,p5,p6,p7)   <- generator osmice
 *     _EngDrvOut(C0F11114, p2)
 *     FUN_ff290da4(C0F11548, buf, 8)         <- blokovy zapis cele instance
 * Pravidla generatoru (ROM, 3 nezavisle nohy): out<in => +0x00=0 · out==in => BYPASS
 *                                              out>in => +0x00=1 (ZVETSENI)
 * Zive v 1x3 X1: 11548=1, 1154c=27d0280 = 637/640 (zkraceno GCD z 1274/1280).
 * Ma 12 volajicich; tenhle hook zjisti, KTERY z nich v X1 strili a s jakymi in/out.
 * AAPCS: p1-p4 v r0-r3, p5=stack[0], p6=stack[1], p7=stack[2].
 * PASIVNI — jen cte, nic nemeni. */
#define GEN_HOOK_ADDR 0xFF68B91Cu
#define GEN_HOOK_ORIG 0xE92D4030u     /* stmfd sp!,{r4,r5,lr} = 1. instrukce */
#define GEN_RING 10
static int gen_ret = -1;
static volatile uint32_t gen_hits = 0, gen_seen = 0;
static uint32_t gen_ca[GEN_RING], gen_in[GEN_RING], gen_out[GEN_RING];
static uint32_t gen_p2[GEN_RING], gen_p4[GEN_RING], gen_ds[GEN_RING], gen_ms[GEN_RING];

static void gen_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    gen_hits++;
    uint32_t i = gen_seen % GEN_RING;
    gen_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    gen_p2[i]  = regs[1];
    gen_p4[i]  = regs[3];
    gen_in[i]  = stack ? stack[0] : 0;
    gen_out[i] = stack ? stack[1] : 0;
    gen_ds[i]  = (uint32_t)lv_dispsize;
    gen_ms[i]  = (uint32_t)get_ms_clock();
    gen_seen++;
}

/* ══ R033: PRVNI AKTIVNI ZAPIS — cela osmice instance C0F11548 ═══════════════
 * Vsechny hodnoty jsou SPOCITANE z Canonova generatoru (FUN_ff68b1f8), ne hadane:
 *   p5/p6 = ZKRACENY pomer; pro 2340->1280 je GCD=20 => 117/64
 *   +0x00 = 0            out<in => zmensovani
 *   +0x04 = 0x00400075   = p6<<16|p5 = 64/117
 *   +0x08 = 0x00090000   = ((0x2800<<9)/64+5)/10 & 0x3ff | 9<<16   (jedine nejiste pole)
 *   +0x10 = 0x000004FF   = out-1 = 1279  ⇒ VYSTUP ZUSTAVA 1280 = okno
 *   +0x14 = 0x0923076F   = (2340-1)<<16 | (1904-1)
 * Proc vystup 1280: [[project_lever_rule_corrected_2026_08_25]] — vystup musi ODPOVIDAT
 * oknu, mensi zabiji stejne jako vetsi. Tenhle zapis okno nemeni.
 * Proc jen osmice a zatim BEZ develop-OUT 2340 (user 2026-08-29): nejdriv overit,
 * ze zapis vubec drzi; teprve pak pridat zbytek.
 * Zapisuje se PAIR-LISTEM pres engio_write => atomicky, jak to dela Canon. */
/* ══ R038: IZOLACNI TEST — vadi REZIM, nebo VELIKOST SKOKU? ═════════════════
 * R037 vyvratil mez 0,56 (0,5614 zamrzlo stejne jako 0,547). Jediny prezivsi beh
 * R034 se od freezu lisi VE DVOU vecech naraz: rezim (+0x00=1 vs 0) A vstup
 * (1274 nativni vs 2280/2340). Nelze rozhodnout — proto tenhle test meni JEN JEDNO:
 *   rezim = 0 (ZMENSOVANI), ale vstup jen 1300 (o 26 radku nad nativem),
 *   pomer 64/65 = 0,985 => vysoko nad cimkoli spornym, vystup 1280 = okno beze zmeny.
 * PREZIJE  => rezim 0 je v poradku, vadi VELIKOST SKOKU vstupu (1274 -> 2280 = +1006)
 * ZAMRZNE  => vadi SAMOTNY rezim +0x00=0 v X1
 * ══ (puvodne R037: TEST DOLNI MEZE POMERU ═══════════════════════════════════════════
 * R033/R035/R036 vzdy zamrzly s pomerem 64/117 = 0,547. R034 s 637/640 = 0,995 zila.
 * Tri nezavisle indicie ukazuji na dolni mez ~0,56 (ROM minimum 0,5634;
 * MILNIK2 0,501 = skoro mrtve; nase 0,547 = freeze).
 * Tenhle beh je TATAZ sada, jen CELA posunuta na V=2280 misto 2340
 *   => pomer 32/57 = 0,5614 — TESNE NAD domnelou mezi, vystup zustava 1280 = okno.
 * PREZIJE  => mez potvrzena, reseni je KASKADA (jako EOSM: 1728->960->640->720->480)
 * ZAMRZNE  => mez neplati, vinen je rezim +0x00=0 (zmensovani) sam o sobe
 * ══ (puvodne R035: PLNA KOHERENTNI SADA) — 2340 az do okna ════════════════════════════
 * R034 dokazal: zapis osmice je bezpecny, kdyz hodnoty ODPOVIDAJI toku.
 * R033 zamrzl, protoze +0x14 rikalo 2340, ale teklo 1274.
 * Tahle karta tedy zvedne i SKUTECNY tok — sada z MILNIK 4 (id=1113), ve
 * stejnem poradi, jak si vynutil [[project_user_edmac24_hypothesis_confirmed]]:
 * redirect MUSI byt prvni, jinak se 2340 radku sype do bufferu na 1318.
 *   krok 1  EDMAC#24 redirect + velikost   C0F26808=188f800, C0F26810=9230010
 *   krok 2  producent                      C0F08184=923,     C0F38024=9230207
 *   krok 3  g_config vyskova ctverice      +0x144/+0x164/+0x214/+0x228 = 2340
 *   krok 4  osmice resizeru                C0F11548.. (2340 -> 1280)
 * Kazdy krok ma vlastni citac, aby pri freeze bylo videt, ktery clanek nedrzel.
 * g_config se podle MILNIK 4 VRACI (wr=1274) => krok 3 se reassertuje a pocita `gcrev`. */
#define FULL_SET 1
#define GC_BASE  0x01E81A80u
static const uint32_t gc_off[4] = { 0x144u, 0x164u, 0x214u, 0x228u };
static uint32_t fs_edmac[] = { 0xC0F26808u, 0x0188F800u,
                               0xC0F26810u, 0x05130010u, 0xFFFFFFFFu };
/* R036: + C0F11394 (develop-OUT SIZE). R035 ukazal, ze g_config=2340 sam nestaci —
 * SIZE zustal 0x04F9076F (1274), protoze prepocet v X1 nechodi. Zapisujeme primo;
 * dnesek 3x dolozil, ze primy engio_write do teto rodiny DRZI (rev=0). */
static uint32_t fs_prod[]  = { 0xC0F08184u, 0x00000513u,
                               0xC0F38024u, 0x05130207u,
                               0xC0F11394u, 0x0513076Fu,
                               0xFFFFFFFFu };
static volatile uint32_t fs_step = 0, gc_wr = 0, gc_rev = 0;
static uint32_t fs_t[5];
static uint32_t fs_after_e[2], fs_after_p[3], fs_after_g[4];
static volatile uint32_t size_rev = 0;

#define OCT_WRITE 1
static volatile uint32_t oct_done = 0, oct_rev = 0, oct_tries = 0;
static uint32_t oct_after[8];
/* R034 — IZOLACNI TEST. R033 zapsal celou cilovou osmici a LV zamrzla presne
 * v okamziku zapisu. Dva kandidati: (a) nepravdivy vstup +0x14=2340 (tece 1274),
 * (b) faze +0x08=0x00090000, jejiz spodnich 10 bitu vyslo 0 (8192 & 0x3ff) —
 * jedine pole, ktere jsem odvodil s NEJISTOTOU.
 * Tenhle list je BAJTOVE SHODNY s nativni osmici az na +0x08. Jedina zmena.
 *   nativ: 1 27d0280 90333 0 4ff 4f9076f 0 0
 *   test:  1 27d0280 90000 0 4ff 4f9076f 0 0
 *                       ^^^^^ jen tohle
 * ZAMRZNE  => vinna je faze, musim ji dopocitat spravne.
 * NEZAMRZNE => faze je v poradku, vinny byl vstup ⇒ dalsi karta = osmice
 *             SPOLU s develop-OUT 2340. */
static uint32_t oct_list[] = {
    0xC0F11548u, 0x00000000u,     /* zmensovani (out<in) */
    0xC0F1154Cu, 0x00400041u,     /* R038: pomer 64/65 = 0.985 — vysoko nad vsim */
    0xC0F11550u, 0x00090000u,     /* faze — R034 overil, ze je neskodna */
    0xC0F11554u, 0x00000000u,
    0xC0F11558u, 0x000004FFu,     /* out-1 = 1279 => vystup 1280 = okno */
    0xC0F1155Cu, 0x0513076Fu,     /* in = 1300 x 1904 — jen +26 radku nad nativem */
    0xC0F11560u, 0x00000000u,
    0xC0F11564u, 0x00000000u,
    0xFFFFFFFFu
};

static void write_row(void)
{
    if (!rows)
    {
        len = snprintf(buf, sizeof(buf),
            "cam_dump v2 (2026-08-27) — pasivni ctecka, zadny zapis do pipeline\n"
            "t ds req app mi1 6804 08184 38024 11394 1a00c "
            "11548 1154c 1155c 11ac8 11acc 3b054 383d4 383dc g0 g1 chg age "
            "hdadr hdsz ed9\n");
    }

    if (len >= (int)sizeof(buf) - 200) return;

    len += snprintf(buf + len, sizeof(buf) - len,
        "%d %d %x %x %d %x %x %x %x %x %x %x %x %x %x %x %x %x %d %d %d %d %x %x %x\n",
        (int)get_ms_clock(), (int)lv_dispsize,
        (unsigned)MEM(ST_BASE + 0x28u),
        (unsigned)MEM(ST_BASE + 0x2Cu),
        (int)MEM(ST_BASE + 0x10u),
        (unsigned)shamem_read(0xC0F06804),
        (unsigned)shamem_read(0xC0F08184),
        (unsigned)shamem_read(0xC0F38024),
        (unsigned)shamem_read(0xC0F11394),
        (unsigned)shamem_read(0xC0F1A00C),
        (unsigned)shamem_read(0xC0F11548),
        (unsigned)shamem_read(0xC0F1154C),
        (unsigned)shamem_read(0xC0F1155C),
        (unsigned)shamem_read(0xC0F11AC8),
        (unsigned)shamem_read(0xC0F11ACC),
        (unsigned)shamem_read(0xC0F3B054),
        (unsigned)shamem_read(0xC0F383D4),
        (unsigned)shamem_read(0xC0F383DC),
        (int)MEM(G_CONFIG),
        (int)MEM(G_CONFIG + 4u),
        (int)lv_chg,
        (int)((uint32_t)get_ms_clock() - lv_last_ms),
        /* HD (YUV) buffer — kanal EDMAC base C0F04A00.
         * `+0x08` adresa, `+0x10` velikost `(yn<<16)|xn`, kde yn = radky-1
         * a xn = bajty na radek -1. Nativne cekame yn=1273, xn=3807
         * (1904 px x 2 B) => 0x04F90EDF.
         * Proc to tady je: sken ROM ukazal, ze Canon na TOMTEZ kanalu jinde
         * programuje az 3840x2881 B = 11,1 MB, coz je 3x vic nez nas cil
         * 1904x2402x2 = 8,72 MB ⇒ velikost bufferu neni zed. Ale kolik DRAM
         * je pro LV SKUTECNE vyhrazeno, z ROM vycist nejde — jen odsud. */
        (unsigned)shamem_read(0xC0F04A08u),
        (unsigned)shamem_read(0xC0F04A10u),
        (unsigned)shamem_read(0xC0F04910u));

    rows++;

    FILE *f = FIO_CreateFile(log_path("READER.TXT"));
    if (f)
    {
        FIO_WriteFile(f, buf, len);
        char ft[2400];   /* R028: +3 radky, at se nic tise neusekne */
        int fn = snprintf(ft, sizeof(ft),
            "RAMPA: cil=%d ins=%d hits=%d appl=%d nat+0x1c=%d\n"
            "PAN:   o=%d ins=%d seen=%d subs=%d nat383d4=%x nat383dc=%x\n"
            "PROD:  cil=%d seen=%d subs=%d rev=%d nat08184=%x\n"
            "ROVINA: cil=%x subs=%d rev=%d  (37A70/37AD0/37B8C)\n"
            "P37:   seen=%d last=%x caller=%x\n"
            "ROV:   ins=%d hits=%d seen=%d          <- pair-list 0xFF290F9C\n"
            "F37:   n=%d reg=%x val=%x caller=%x    <- single write\n"
            "BLK:   n=%d base=%x w0=%x caller=%x    <- blokovy zapis\n"
            "ED9:   nat=%x subs=%d rev=%d cap=%d\n"
            "  ch9 sh 0C=%x 10=%x 14=%x 18=%x 1C=%x 20=%x 24=%x 28=%x\n"
            "  ch9 mm 0C=%x 10=%x 14=%x 18=%x 1C=%x 20=%x 24=%x 28=%x\n"
            "EDO:   ins=%d hits=%d ch9=%d | 0C=%x 10=%x 14=%x 18=%x 1C=%x 20=%x 24=%x 28=%x\n"
            "PLA:   n=%d 70=%x 74=%x 78=%x 80=%x 84=%x\n"
            "PLB:   n=%d 88=%x 8C=%x 90=%x 98=%x\n"
            "LST:   ins=%d hits=%d seen=%d subs=%d skip3x3=%d nat=%x\n"
            "DUMPY: %d  (3x3 ref v %dms, 1x3 v %dms a %dms)\n"
            "B4:    ins=%d hits=%d subs=%d gate=%d | g164 cil=%d subs=%d\n",
            (int)RAMP_OUT_V, (int)sslt_ret, (int)sslt_hits,
            (int)sslt_applied, (int)sslt_nat,
            (int)PAN_DOWN, (int)engio_ret, (int)pan_seen, (int)pan_subs,
            (unsigned)pan_nat_d4, (unsigned)pan_nat_dc,
            (int)PROD_END, (int)prod_seen, (int)prod_subs, (int)prod_rev,
            (unsigned)prod_nat,
            (unsigned)PLANE_VAL, (int)plane_subs, (int)plane_rev,
            (int)p37_seen, (unsigned)p37_last, (unsigned)p37_ca,
            (int)rov_ret, (int)rov_hits, (int)rov_seen,
            (int)f37_n, (unsigned)f37_reg, (unsigned)f37_val, (unsigned)f37_ca,
            (int)blk_n, (unsigned)blk_base, (unsigned)blk_w0, (unsigned)blk_ca,
            (unsigned)ed9_nat, (int)ed9_subs, (int)ed9_rev, (int)ed9_cap,
            (unsigned)ed9d[0],(unsigned)ed9d[1],(unsigned)ed9d[2],(unsigned)ed9d[3],
            (unsigned)ed9d[4],(unsigned)ed9d[5],(unsigned)ed9d[6],(unsigned)ed9d[7],
            (unsigned)ed9m[0],(unsigned)ed9m[1],(unsigned)ed9m[2],(unsigned)ed9m[3],
            (unsigned)ed9m[4],(unsigned)ed9m[5],(unsigned)ed9m[6],(unsigned)ed9m[7],
            (int)edo_ret, (int)edo_hits, (int)edo_ch9,
            (unsigned)edo_w[0],(unsigned)edo_w[1],(unsigned)edo_w[2],(unsigned)edo_w[3],
            (unsigned)edo_w[4],(unsigned)edo_w[5],(unsigned)edo_w[6],(unsigned)edo_w[7],
            (int)edo_pla, (unsigned)pla_w[1],(unsigned)pla_w[2],(unsigned)pla_w[3],
            (unsigned)pla_w[5],(unsigned)pla_w[6],
            (int)edo_plb, (unsigned)plb_w[0],(unsigned)plb_w[1],(unsigned)plb_w[2],
            (unsigned)plb_w[4],
            (int)lst_ret, (int)lst_hits, (int)lst_seen, (int)lst_subs,
            (int)lst_skip, (unsigned)lst_nat,
            (int)dumps_done, (int)dump0_ms, (int)dump1_ms, (int)dump2_ms,
            (int)b4_ret, (int)b4_hits, (int)b4_subs, (int)GATE_OPEN,
            (int)G164_VAL, (int)g164_subs);
        FIO_WriteFile(f, ft, fn);
        /* ── R029: ZIVY RADEK EEKO TABULKY POMERU (vstup generatoru pro C0F11548) ──
         * Cesta (ROM 2026-08-29): g_config[0] @0x01E81A80 = idx
         *   -> radek 0x01E4C284 + idx*0x38  ([+8]=in, [+0xC]=out)
         *   -> FUN_01e14bd6 -> FUN_01e05c90 vyrobi 8 slov
         *   -> blokovy zapis na C0F11548.
         * Adresu POCITAME za behu z g_config[0], aby se overil i sam index
         * (nespolehat na predpoklad idx==1). Cteni je pasivni.
         * Pravidla generatoru: out<in => +0x00=0, ratio=out<<16|in
         *                      out==in => +0x00=0x80000000 (BYPASS)
         *                      out>in  => +0x00=1, ratio=in<<16|out   */
        {
            uint32_t tix  = MEM(0x01E81A80u);
            uint32_t trow = 0x01E4C284u + tix * 0x38u;
            char tb[460];
            int tn = snprintf(tb, sizeof(tb),
                "TBL:   idx=%d row=%x  in[+08]=%d out[+0C]=%d\n"
                "  w0-6:  %x %x %x %x %x %x %x\n"
                "  w7-13: %x %x %x %x %x %x %x\n"
                "  I1[11548]: %x %x %x %x %x %x %x %x\n"
                "  I2[11AC8]: %x %x %x %x %x %x %x %x\n",
                (int)tix, (unsigned)trow,
                (int)MEM(trow + 8u), (int)MEM(trow + 0xCu),
                (unsigned)MEM(trow+0x00u),(unsigned)MEM(trow+0x04u),(unsigned)MEM(trow+0x08u),
                (unsigned)MEM(trow+0x0Cu),(unsigned)MEM(trow+0x10u),(unsigned)MEM(trow+0x14u),
                (unsigned)MEM(trow+0x18u),
                (unsigned)MEM(trow+0x1Cu),(unsigned)MEM(trow+0x20u),(unsigned)MEM(trow+0x24u),
                (unsigned)MEM(trow+0x28u),(unsigned)MEM(trow+0x2Cu),(unsigned)MEM(trow+0x30u),
                (unsigned)MEM(trow+0x34u),
                /* R032: CELE osmice obou instanci — bez poli +0x08/+0x0C/+0x18/+0x1C
                 * nelze koherentni sadu spocitat (generator je pocita z p3/p7,
                 * ktere staticky neznam). Ctou se ze shadow, pasivne. */
                (unsigned)shamem_read(0xC0F11548u),(unsigned)shamem_read(0xC0F1154Cu),
                (unsigned)shamem_read(0xC0F11550u),(unsigned)shamem_read(0xC0F11554u),
                (unsigned)shamem_read(0xC0F11558u),(unsigned)shamem_read(0xC0F1155Cu),
                (unsigned)shamem_read(0xC0F11560u),(unsigned)shamem_read(0xC0F11564u),
                (unsigned)shamem_read(0xC0F11AC8u),(unsigned)shamem_read(0xC0F11ACCu),
                (unsigned)shamem_read(0xC0F11AD0u),(unsigned)shamem_read(0xC0F11AD4u),
                (unsigned)shamem_read(0xC0F11AD8u),(unsigned)shamem_read(0xC0F11ADCu),
                (unsigned)shamem_read(0xC0F11AE0u),(unsigned)shamem_read(0xC0F11AE4u));
            FIO_WriteFile(f, tb, tn);
        }

        /* R030: kdo vola generator C0F11548 a s jakym in/out */
        {
            char gb[160];
            int gn = snprintf(gb, sizeof(gb),
                "GEN:   ins=%d hits=%d seen=%d      <- FUN_ff68b91c -> C0F11548\n",
                (int)gen_ret, (int)gen_hits, (int)gen_seen);
            FIO_WriteFile(f, gb, gn);
            for (uint32_t k = 0; k < GEN_RING && k < gen_seen; k++) {
                char gl[170];
                int ln = snprintf(gl, sizeof(gl),
                    "  GEN[%d] t=%d ds=%d caller=%x in=%d out=%d p2=%x p4=%d\n",
                    (int)k, (int)gen_ms[k], (int)gen_ds[k], (unsigned)gen_ca[k],
                    (int)gen_in[k], (int)gen_out[k], (unsigned)gen_p2[k], (int)gen_p4[k]);
                FIO_WriteFile(f, gl, ln);
            }

        /* R031: vysledek lovu na C0F115xx */
        {
            char hb[130];
            int hn = snprintf(hb, sizeof(hb),
                "I15:   blok n=%d   L15: pairlist n=%d      <- lov na C0F115xx\n",
                (int)i15_n, (int)l15_n);
            FIO_WriteFile(f, hb, hn);
            char fb[230];
            int fn2 = snprintf(fb, sizeof(fb),
                "FSET:  step=%d t=%d/%d/%d gcwr=%d gcrev=%d\n"
                "  edmac: 26808=%x 26810=%x | prod: 08184=%x 38024=%x 11394=%x srev=%d\n"
                "  gcfg:  %d %d %d %d\n",
                (int)fs_step, (int)fs_t[0], (int)fs_t[1], (int)fs_t[2],
                (int)gc_wr, (int)gc_rev,
                (unsigned)fs_after_e[0],(unsigned)fs_after_e[1],
                (unsigned)fs_after_p[0],(unsigned)fs_after_p[1],
                (unsigned)fs_after_p[2],(int)size_rev,
                (int)fs_after_g[0],(int)fs_after_g[1],(int)fs_after_g[2],(int)fs_after_g[3]);
            FIO_WriteFile(f, fb, fn2);
            char ob[210];
            int on = snprintf(ob, sizeof(ob),
                "OCT:   on=%d done=%dms tries=%d rev=%d\n"
                "  after: %x %x %x %x %x %x %x %x\n",
                (int)OCT_WRITE, (int)oct_done, (int)oct_tries, (int)oct_rev,
                (unsigned)oct_after[0],(unsigned)oct_after[1],(unsigned)oct_after[2],
                (unsigned)oct_after[3],(unsigned)oct_after[4],(unsigned)oct_after[5],
                (unsigned)oct_after[6],(unsigned)oct_after[7]);
            FIO_WriteFile(f, ob, on);
            for (uint32_t k = 0; k < I15_RING && k < i15_n; k++) {
                char rl[210];
                int rn = snprintf(rl, sizeof(rl),
                    "  I15[%d] t=%d ds=%d base=%x ca=%x | %x %x %x %x %x %x %x %x\n",
                    (int)k, (int)i15_ms[k], (int)i15_ds[k], (unsigned)i15_base[k],
                    (unsigned)i15_ca[k],
                    (unsigned)i15_w[k][0],(unsigned)i15_w[k][1],(unsigned)i15_w[k][2],
                    (unsigned)i15_w[k][3],(unsigned)i15_w[k][4],(unsigned)i15_w[k][5],
                    (unsigned)i15_w[k][6],(unsigned)i15_w[k][7]);
                FIO_WriteFile(f, rl, rn);
            }
            for (uint32_t k = 0; k < L15_RING && k < l15_n; k++) {
                char rl[130];
                int rn = snprintf(rl, sizeof(rl),
                    "  L15[%d] t=%d ds=%d reg=%x val=%x ca=%x\n",
                    (int)k, (int)l15_ms[k], (int)l15_ds[k],
                    (unsigned)l15_reg[k], (unsigned)l15_val[k], (unsigned)l15_ca[k]);
                FIO_WriteFile(f, rl, rn);
            }
        }
        }
        for (uint32_t k = 0; k < B4_RING && k < b4_hits; k++) {
            char rl[120];
            int rn = snprintf(rl, sizeof(rl),
                "  B4[%d] ds=%d 6804=%x g0=%d g1=%d H=%d V=%d\n",
                (int)k, (int)b4_ds[k], (unsigned)b4_r6804[k],
                (int)b4_g0[k], (int)b4_g1[k], (int)b4_h[k], (int)b4_v[k]);
            FIO_WriteFile(f, rl, rn);
        }
        for (uint32_t k = 0; k < ROV_RING && k < rov_seen; k++) {
            char rl[220];
            int rn = snprintf(rl, sizeof(rl),
                "  ROV[%d] t=%d 6804=%x caller=%x list=%x dvojic=%d | "
                "A70=%x A74=%x A78=%x A80=%x A84=%x B88=%x B8C=%x B90=%x B98=%x\n",
                (int)k, (int)rov_ms[k], (unsigned)rov_r68[k], (unsigned)rov_ca[k],
                (unsigned)rov_lp[k], (int)rov_np[k],
                (unsigned)rov_v[k][0], (unsigned)rov_v[k][1], (unsigned)rov_v[k][2],
                (unsigned)rov_v[k][3], (unsigned)rov_v[k][4], (unsigned)rov_v[k][5],
                (unsigned)rov_v[k][6], (unsigned)rov_v[k][7], (unsigned)rov_v[k][8]);
            FIO_WriteFile(f, rl, rn);
        }
        FIO_CloseFile(f);
    }
    write_dm();
}

static unsigned int cam_dump_poll(unsigned int ctx)
{
    init_run_no();
    lv_liveness_tick();          /* kazdy pruchod, ne jen pri zapisu radku */

    uint32_t now = (uint32_t)get_ms_clock();

    /* R005 — 3x3 REFERENCE ve stejnem behu.
     * Doted se porovnavalo napric behy, coz je slaby dukaz. `001_B` se proto bere
     * jeste ve 3x3, s odstupem 3 s od startu LV, at se stihne ustalit (user:
     * „driv jsme delali delay, aby se stihla provest"). Test puvodu obrazu tim
     * dostane referenci z TEHOZ sezeni. */
    if (lv)
    {
        if (!lv_since) lv_since = now;
        /* R010 — ZADNE CEKANI. User: „je to celkem rychlovka, co to tam problikne."
         * Dve kola po sobe (1200 ms i 3000 ms) referenci minula. Bereme prvni
         * vzorek, kdy je LV zive a readout jeste 3x3. */
        if (!dump0_ms && shamem_read(0xC0F06804) == 0x0528011Bu)
        { dump0_ms = now; write_dump("001", "B"); }
    }

    /* R035: plna sada po krocich, gated na zive 1x3 X1 */
    if (FULL_SET && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804) == 0x0962011Bu)
    {
        if (fs_step == 0) {                       /* 1 — EDMAC#24 NEJDRIV */
            engio_write(fs_edmac); fs_t[0] = now ? now : 1;
            fs_after_e[0] = (uint32_t)shamem_read(0xC0F26808u);
            fs_after_e[1] = (uint32_t)shamem_read(0xC0F26810u);
            fs_step = 1;
        } else if (fs_step == 1) {                /* 2 — producent */
            engio_write(fs_prod); fs_t[1] = now ? now : 1;
            fs_after_p[0] = (uint32_t)shamem_read(0xC0F08184u);
            fs_after_p[1] = (uint32_t)shamem_read(0xC0F38024u);
            fs_after_p[2] = (uint32_t)shamem_read(0xC0F11394u);
            fs_step = 2;
        } else if (fs_step == 2) {                /* 3 — g_config ctverice */
            for (int k = 0; k < 4; k++) MEM(GC_BASE + gc_off[k]) = 1300;
            gc_wr++; fs_t[2] = now ? now : 1;
            for (int k = 0; k < 4; k++) fs_after_g[k] = (uint32_t)MEM(GC_BASE + gc_off[k]);
            fs_step = 3;
        } else {                                  /* 4 — reassert g_config + hlidat SIZE */
            for (int k = 0; k < 4; k++)
                if (MEM(GC_BASE + gc_off[k]) != 1300) {
                    MEM(GC_BASE + gc_off[k]) = 1300; gc_rev++;
                }
            if ((uint32_t)shamem_read(0xC0F11394u) != 0x0513076Fu) size_rev++;
        }
    }

    /* R033/R035: osmice resizeru — az PO tom, co tece 2340 */
    if (OCT_WRITE && FULL_SET && fs_step >= 3 && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804) == 0x0962011Bu)
    {
        if (!oct_done)
        {
            oct_tries++;
            engio_write(oct_list);
            oct_done = now ? now : 1;
            for (int k = 0; k < 8; k++)
                oct_after[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * k);
        }
        else if ((uint32_t)shamem_read(0xC0F11550u) != 0x00090000u)
        {
            oct_rev++;          /* nekdo nam to vratil — pocitame, ne hadame */
        }
    }

    /* ===== R008 — `C0F08184` z polling CBR ===================================
     * Doklad, ze to staci: R005 zmerilo, ze pair list s `C0F08184` se commituje
     * za cele sezeni **dvakrat** (`LST seen=2`), oboje brzy pri setupu, a pote uz
     * hodnotu nikdo nemeni (v tabulce drzi `525` po celou 1x3 fazi, 43 vzorku).
     * ⇒ pozdni zapis by mel drzet. `rev` pocita, kolikrat se hodnota vratila —
     * kdyby ji nekdo prepisoval, poznat to z logu, ne z domenky. */
    if (PROD_END && lv && shamem_read(0xC0F06804) == 0x0962011Bu && lv_dispsize == 1)
    {
        capture_edmac();
        uint32_t cur = shamem_read(0xC0F08184u);
        if (cur != (uint32_t)PROD_END) {
            if (prod_subs) prod_rev++;          /* uz jsme psali a je to zpatky */
            EngDrvOutLV(0xC0F08184u, PROD_END);
            prod_subs++;
        }
        /* zbytek vetve A — tri clenove tehoz cisla v pair-listu */
        /* ===== R010 — NEPRAT SE ==================================================
         * R009: `ROVINA subs=423 rev=422` — Canon ty tri registry prepisuje zpet
         * zhruba KAZDY SNIMEK (~17/s). My je psali z pollingu porad dokola =>
         * roztrhany stav kazdy frame, a obraz zmrzl (43 ze 47 vzorku).
         * `C0F08184` se pritom zapsal DVAKRAT a DRZEL (`rev=0`).
         * ⇒ Rovina ma dva druhy clenu: **set-once** (08184) a **aktivne udrzovane**
         *   (37A70/37AD0/37B8C). Do jednoho pytle nepatri.
         * Tenhle build zapise trojici NEJVYS JEDNOU a dal uz jen POZORUJE, kolikrat
         * se vratila. Tim se oddeli otazka „vadi hodnota?" od „vadi souboj?". */
        /* ===== R012 — EDMAC#9 SPOLU S `C0F08184` ===============================
         * User 2026-08-27: „nechce to zvednout i edmac 9?" — ANO, a je to
         * doslova v Bilalove zdrojaku (r. 2274-2278 + 2283):
         *     MEM(EDMAC_9_Vertical_1) = (RAW_V-1) + Preview_V_Recover;
         *     MEM(EDMAC_9_Vertical_2) = (RAW_V-1) + Preview_V_Recover;
         *     case 0xC0F08184: return (RAW_V-1) + Preview_V_Recover;
         * = TATAZ hodnota do obou, komentar u nej: „it's being set in 0xC0F04910
         * register which control EDMAC#9 Size B".
         * My jsme zvedli jen `08184` ⇒ zase pulka sady, presne jako u roviny.
         *
         * ⚠️ KODOVANI NEZNAME. Stary log ukazoval `04910 = 0x009F0200`, coz na
         * prosty pocet radku nevypada. Proto se meni JEN HORNI PULKA a dolni se
         * zachova; nativni hodnota se loguje, takze pripadnou chybu v interpretaci
         * pozname z jednoho behu a ne az z chovani. */
        {
            uint32_t nat9 = shamem_read(0xC0F04910u);
            if (!ed9_nat) ed9_nat = nat9;
            /* ===== R013 — ZAPIS VYPNUT, PREDPOKLAD BYL SPATNY ==================
             * Zmereno: `nat = 0x009F0200` (hi=159, lo=512). Ani jedno neodpovida
             * rovine 1318 radku, ani staremu udaji „nat=1079". Muj predpoklad, ze
             * svisly rozmer je v horni pulce, tedy NEPLATI — zapsal jsem 1477 misto
             * 159, tj. devitinasobek, a stavovy struct spadl na nuly
             * (`req=0 app=0 mi1=0 g0=0 g1=0` v t=25826).
             * Registr se v ROM nevyskytuje ani jednou jako literal (nastavuje se pres
             * `SetEDmac` s indexem kanalu = pocitana adresa), takze kodovani z ROM
             * vycist nejde. Do doby, nez ho zname, se sem NEPISE — jen loguje. */
            uint32_t want9 = nat9;               /* = zadna zmena */
            if (0 && nat9 != want9) {
                if (ed9_subs) ed9_rev++;
                EngDrvOutLV(0xC0F04910u, want9);
                ed9_subs++;
            }
        }
        static int plane_done = 1;   /* trojici NEPSAT, jen pozorovat */
        static const uint32_t PLANE_REG[3] = { 0xC0F37A70u, 0xC0F37AD0u, 0xC0F37B8Cu };
        if (!plane_done) {
            for (int k = 0; k < 3; k++) { EngDrvOutLV(PLANE_REG[k], PLANE_VAL); plane_subs++; }
            plane_done = 1;
        } else {
            for (int k = 0; k < 3; k++)
                if (shamem_read(PLANE_REG[k]) != PLANE_VAL) { plane_rev++; break; }
        }
    }

    /* dumpy: az kdyz jsme v 1x3 a LV bezi */
    if (lv && shamem_read(0xC0F06804) == 0x0962011Bu)
    {
        dm_armed = 1;                       /* R027: sber az od prechodu do 1x3 */
        if (!lv1x3_since) lv1x3_since = now;
        if (!dump1_ms && now - lv1x3_since >= 5000u)  { dump1_ms = now; write_dump("002", "T"); }
        if (!dump2_ms && now - lv1x3_since >= 15000u) {
            dump2_ms = now; write_dump("003", "N");
            /* User 2026-08-27: chce vedet PRIMO NA FOTAKU, kdy je hotovo a muze
             * vytahnout kartu. Az po obou dumpech, at do nich prekryv nezasahuje. */
            beep();
            NotifyBox(8000, "HOTOVO - dumpy zapsany\nmuzes vypnout a vytahnout kartu");
        }
    }

    if (now - last_ms >= PERIOD_MS && rows < ROWS_MAX)
    {
        last_ms = now;
        write_row();
    }
    return 0;
}

static unsigned int cam_dump_init(void)
{
    sslt_ret = patch_hook_function(SSLT_HOOK_ADDR, SSLT_HOOK_ORIG, &sslt_hook,
                                   "cam_dump RAMP: SSLT out-window +0x1c");
    engio_ret = patch_hook_function(ENGIO_HOOK_ADDR, ENGIO_HOOK_ORIG, &engio_hook,
                                    "cam_dump PAN: preview window corners");
    /* ===== R007 — HOOK ODSTRANEN, KOLIDOVAL S crop_rec ======================
     * `crop_rec` (i ten cisty) si na TUTEZ adresu instaluje vlastni hook
     * („crop_rec: video timers hook") a PRAVE PRES NEJ aplikuje 1x3 preset.
     * My jsme se tam nainstalovali driv (pri nacteni modulu), crop_rec az pri
     * zapnuti presetu ⇒ jeho hook nesedl ⇒ preset se nikdy neaplikoval.
     * Doklad: vsech 5 behu BEZ tohohle hooku doslo do 1x3 (`6804=962011b`),
     * oba behy S nim zustaly ve 3x3 (60/60 vzorku `528011b`), i kdyz R006 uz
     * nic nezapisoval (`subs=0`).
     * ⇒ Na `0xFF290F98` se sahat NESMI, dokud tam ma crop_rec svuj hook. */
    lst_ret = -99;
    b4_ret = patch_hook_function(B4_HOOK_ADDR, B4_HOOK_ORIG, &b4_hook,
                                 "cam_dump B4: IPC payload recon (pasivni)");
    edo_ret = patch_hook_function(EDO_HOOK_ADDR, EDO_HOOK_ORIG, &edo_hook,
                                  "cam_dump EDO: EngDrvOuts EDMAC#9 descriptor");

    /* R030 — generator instance C0F11548. Kolize vylouceny: crop_rec drzi 0xFF290F98
     * (viz R006/R007), tohle je jina funkce v jinem bloku. */
    gen_ret = patch_hook_function(GEN_HOOK_ADDR, GEN_HOOK_ORIG, &gen_hook,
                                  "cam_dump GEN: FUN_ff68b91c (pise C0F11548)");

    /* R028 — F9C, ne F98: crop_rec drzi F98, kolize by shodila 1x3 preset (R006). */
    rov_ret = patch_hook_function(ROV_HOOK_ADDR, ROV_HOOK_ORIG, &rov_hook,
                                  "cam_dump ROV: kdo commituje rovinu (pair-list)");
    /* R021 — PRVNI BEH VRATIL ins=8 = E_PATCH_OLD_VALUE_MISMATCH ⇒ na 0x5B90
     * neni `0xE92D000F`. Adresa je nejspis spravna (ML ji pouziva pro stub
     * DryosDebugMsg: 0xFF9F6350 - RAM_OFFSET 0xFF9F07C0), ale RAM kopie se od
     * ROM predlohy lisi — pri bootu se relokuje.
     * ⇒ NEHADAT. Precist skutecnou instrukci a az podle ni nastavit ORIG.
     * Patch se v tomhle behu NEPOKOUSI. */
    dm_lit  = MEM(DM_LIT);
    dm_bufp = dm_lit ? MEM(dm_lit) : 0;
    for (int i = 0; i < 6; i++) dm_near[i] = dm_lit ? MEM(dm_lit + (uint32_t)i * 4) : 0;
    for (int i = 0; i < 4; i++) dm_words[i] = MEM(0x00005B90u + (uint32_t)i * 4);
    if ((dm_words[0] >> 24) == 0xEAu) {              /* b <target> */
        uint32_t imm = dm_words[0] & 0x00FFFFFFu;
        if (imm & 0x00800000u) imm |= 0xFF000000u;   /* znamenko */
        dm_tgt = 0x00005B90u + 8u + (imm << 2);
        for (int i = 0; i < 6; i++) dm_tw[i] = MEM(dm_tgt + (uint32_t)i * 4);
    }
    if (DM_ARM) {
        dm_ret = patch_hook_function(DM_HOOK_ADDR, DM_HOOK_ORIG, &dm_hook,
                                     "cam_dump DM: Canon DebugMsg tap");
    }
    return 0;
}
static unsigned int cam_dump_deinit(void) { return 0; }

MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, cam_dump_poll, 0)
MODULE_CBRS_END()

MODULE_INFO_START()
    MODULE_INIT(cam_dump_init)
    MODULE_DEINIT(cam_dump_deinit)
MODULE_INFO_END()
