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
#include <mem.h>
#include <exmem.h>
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

/* ===== R061 — ADRESA RAM PREDLOHY EDMAC#9 ==================================
 * R060 zmerilo, ze `ch9 mm` = same NULY, pritom `MEM()` je v `src/mem.h` (r.81)
 * OBYCEJNE `*(volatile uint32_t*)` — shadow dela az `MEMX()`. ⇒ cteni BYLO
 * prime a deskriptor EDMAC se z CPU proste NECTE (write-only).
 * ⇒ [[feedback_MEM_makro_na_C0F_je_shadow]] je pro `MEM` NEPRAVDA, opravit.
 *
 * Cestu ukazuje Bilal: jeho `EDMAC_9_Vertical_1/2` NEJSOU registry, ale
 * **adresy v ICU RAM** (EOSM 0x5976C/0x5979C, 700D 0x3E120/0x3E150,
 * 100D 0x77170/0x771A0) — vzdy DVOJICE po 0x30 = dvojity buffer predlohy.
 * Pise do predlohy, ne do registru — tentyz princip, ktery jako jediny
 * u nas kdy zabral (te2 cache, [[project_R044_PRULOM_cache_je_paka]]).
 *
 * A my tu adresu uz DRZIME V RUCE a jen ji nelogovali: `edo_hook` dostava
 * `regs[1]` = ukazatel na osmislovni buffer, ktery `EngDrvOuts` sype do
 * `C0F0490C`. Tenhle blok ho jen ZAPISE do logu, spolu s casem a `dispsize`,
 * aby se poznalo, ktery ze ctyr zapisu patri 1x3 X1. PASIVNE. */
#define ED9_RING 4
static volatile uint32_t ed9r_n = 0;
static uint32_t ed9r_buf[ED9_RING], ed9r_ms[ED9_RING];
static uint32_t ed9r_ds[ED9_RING],  ed9r_ca[ED9_RING];
static uint32_t ed9r_w[ED9_RING][8];
/* okoli prvni predlohy: -0x10 .. +0x30 (aby byla videt i pripadna dvojice) */
static uint32_t ed9_env[16];
static volatile uint32_t ed9_env_rev = 0;   /* kolikrat se predloha za behu zmenila */
static uint32_t ed9_env0[16];
static volatile int ed9_env_cap = 0;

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

/* ══ R053: KDO JESTE PISE C0F04A08 ═════════════════════════════════════════
 * R052: `SetEDmac` substituci adresy provedl (`subs=4`) a nase adresa do registru
 * DORAZILA (t=4896 `hdadr=4801000`), ale pak se vratila na Canonovu a uz tam
 * zustala — prestoze vsechna dalsi volani `ch10` substituujeme.
 * ⇒ `SetEDmac` NENI jediny zapisovac. Sedi to i na R047, kde se adresa stridala
 *   mnohem casteji, nez kolik bylo volani `ch10`.
 * Filtr davame do VSECH TRI engio cest naraz — presne tak se za jedno kolo
 * rozhodlo u `C0F115xx` (L15/I15/S15). */
/* dopredne deklarace — `engio_hook` je v souboru driv nez definice techto
 * promennych (HDBUF vypadl z podminky, protoze `hd_addr != 0` uz znamena,
 * ze alokace probehla a paka je zapnuta) */
static uint32_t hd_addr;
static volatile uint32_t te2_n;
/* R059: TimerB substituce — nativ se ZACHYTI v pollu (2599, ne 2600 — nehadat),
 * a substituuje se v okamziku, kdy hodnotu pise Canon/crop_rec. */
static uint32_t fx_nat, fx_tgt;
static volatile uint32_t fx_sub = 0, fx_lsub = 0;

#define A0X_RING 24
static volatile uint32_t a0x_n = 0, a08_sub = 0, a10_sub = 0;
static uint32_t a0x_reg[A0X_RING], a0x_val[A0X_RING], a0x_ca[A0X_RING];
static uint32_t a0x_ms[A0X_RING], a0x_src[A0X_RING];   /* src: 1=single 2=blok 3=list */

/* R054: drzime PRVNICH N, ne poslednich — v R053 se `C0F04A10` v poslednich 12
 * z 50 neobjevil, takze se pise brzy. */
static void a0x_note(uint32_t reg, uint32_t val, uint32_t ca, uint32_t src)
{
    uint32_t i = a0x_n;
    if (i >= A0X_RING) { a0x_n++; return; }
    a0x_reg[i] = reg; a0x_val[i] = val; a0x_ca[i] = ca;
    a0x_ms[i]  = (uint32_t)get_ms_clock(); a0x_src[i] = src;
    a0x_n++;
}

static void edo_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    edo_hits++;
    uint32_t base = regs[0];
    uint32_t *b = (uint32_t *)regs[1];
    if (!b || ((uint32_t)b & 3)) return;

    /* R028: celá rodina C0F37xxx, ne jen dvě přesné báze — blok muze zacinat
     * jinde nez na hlave listu a pak by stary filtr mlcel. */
    /* R031: instance C0F115xx blokove (tudy jde FUN_ff68b91c -> EngDrvOuts) */
    if ((base & 0xFFFFFF00u) == 0xC0F04A00u)
        a0x_note(base, b ? b[0] : 0, (uint32_t)PATCH_HOOK_CALLER(), 2);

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
        /* R061: zaznamenat ADRESU predlohy (= Bilaluv EDMAC_9_Vertical_1),
         * cas a dispsize — at se pozna, ktery zapis patri 1x3 X1. */
        {
            uint32_t j = ed9r_n % ED9_RING;
            ed9r_buf[j] = (uint32_t)b;
            ed9r_ms[j]  = (uint32_t)get_ms_clock();
            ed9r_ds[j]  = (uint32_t)lv_dispsize;
            ed9r_ca[j]  = (uint32_t)PATCH_HOOK_CALLER();
            for (int i = 0; i < 8; i++) ed9r_w[j][i] = b[i];
            ed9r_n++;
        }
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
/* ═══ B1229 — DEKLARACE BILALOVYM ZPUSOBEM: SUBSTITUCE, NE ZAPIS ══════════
 * B1228-A: te2 radky samy nemrznou, **mrzne deklarace** (`engio_write(t4_edmac)`
 * + `engio_write(t4_prod)` z pollu) ⇒ [[project_B1228A_mrzne_DEKLARACE_ne_te2_2026_08_30]].
 *
 * Bilaluv `crop_rec.c` to dela jinak — a jeho vlastnimi slovy:
 *   „EDMAC_24_Redirect is required BEFORE increasing 0xC0F08184 value,
 *    otherwise RAW data would be corrupted"
 *   `switch (reg) { case 0xC0F08184: return (RAW_V - 1) + Preview_V_Recover; }`
 * Tedy: **substituce v okamziku Canonova zapisu** (navratovou hodnotou v hooku),
 * a **redirect MUSI platit driv** nez se zvedne `08184`.
 *
 * ROM 5D3 to potvrzuje: `LVx1_StartPreproPath` (0xFF491720) vola `SetEDmac(0x18,…)`
 * **vickrat** (Hiv H1st / H2nd) se ctvrtym argumentem `0x40000000` — tentyz marker,
 * na ktery ceka Bilal. Jednorazovy zapis z pollu proto nutne trefi spatny pruchod.
 *
 * Hodnota se NEHARDKODUJE: `RAW_V` se cte z `C0F06804` (hi16) a pouziva se
 * Bilalova formule `(RAW_V - 1) + PREVIEW_RECOVER`. Na 5D3 je v 1x3
 * `RAW_V = 0x962 = 2402` ⇒ zaklad 2401.
 * ⚠️ `PREVIEW_RECOVER` je u nej ciste trial-and-error (171/284/22/820) a je to
 * DRUHA promenna — tohle kolo jede na **0**, at je zmena mechanismu izolovana.
 *
 * Substituce se zkousi na VSECH TRECH cestach (single engio, pair-list, SetEDmac)
 * a kazda ma vlastni citac ⇒ z logu se pozna, kterou Canon opravdu pouziva. */
#define E24_ON           1  /* B1261: ZAP. B1260 spadl na ERR70 uz pri V=1300, ackoli nativni producent
                      * hlasi 1317 (`08184=0x525`). Vysvetleni: z 1317 radku RAW snimku je
                      * pro develop pouzitelnych jen ~1274 (zbytek = OB/rezie), takze
                      * develop ceka na radky, ktere nikdy neprijdou -> `TakeSemaphore(hAbortSem)`
                      * vyprsi -> abort. ⇒ Nahoru se nesmi bez ZVEDNUTEHO PRODUCENTA.
                      * V B1254 sice bylo `PROD_ON=1`, ale `08184` zustalo nativnich 525
                      * (zapis nedosedl) ⇒ nebyl to platny test. */
#define PROD_ON          1  /* B1261: ZAP. B1260 spadl na ERR70 uz pri V=1300, ackoli nativni producent
                      * hlasi 1317 (`08184=0x525`). Vysvetleni: z 1317 radku RAW snimku je
                      * pro develop pouzitelnych jen ~1274 (zbytek = OB/rezie), takze
                      * develop ceka na radky, ktere nikdy neprijdou -> `TakeSemaphore(hAbortSem)`
                      * vyprsi -> abort. ⇒ Nahoru se nesmi bez ZVEDNUTEHO PRODUCENTA.
                      * V B1254 sice bylo `PROD_ON=1`, ale `08184` zustalo nativnich 525
                      * (zapis nedosedl) ⇒ nebyl to platny test. */
#define PREVIEW_RECOVER  0
#define E24_ADDR         0x0188F800u   /* foto buffer — MILNIK3 (overeno) */
/* ═══ B1233 — REDIRECT ADRESY VYPNUT: mirili jsme na SPATNY KANAL ═════════
 * Porovnani `StartMem1Edmac` obou tel POZICNE (argumenty i priznaky sedi):
 *     EOSM: SetEDmac(0x12,*r4,…)  SetEDmac(**9**,r4[0xd],…,0x40000000)  SetEDmac(**8**,r4[0xf],…)
 *     5D3 : SetEDmac(0x12,*r4,…)  SetEDmac(**0x18**,r4[0xd],…,0x40000000) SetEDmac(**0x0B**,r4[0xf],…)
 * ⇒ **5D3 ch `0x18` = EOSM ch `9`** (tentyz argument `r4[0xd]`, tytez priznaky)
 *   a **5D3 ch `0x0B` = EOSM ch `8`** (jeho `_2`, o kterem sam psal
 *   „tweaking it has no effect?").
 *
 * Dusledek, ktery meni vyklad: nas „EDMAC#24 redirect" (`C0F26808`) miri na
 * kanal `0x18`, coz je na 5D3 **ekvivalent jeho EDMAC#9** — ne jeho EDMAC#24.
 * Jeho `EDMAC_24_Redirect` je na EOSM **jiny kanal** (programovany pres engio,
 * ne `SetEDmac`) a je to RAW producent. Presmerovavat buffer ch 0x18 do foto
 * bufferu je tedy zasah do darkframe/HIV kanalu — **a to velmi dobre vysvetluje
 * PINK TINT**, ktery se objevil presne s timhle redirectem (B1229).
 * ⇒ Adresu proto NEPRESMEROVAVAME; svisly rozmer (`struct+0x20`) zustava,
 *   protoze to je presne to, co Bilal na kanalu 9 dela — a uz to dosedlo
 *   (`C0F26810` 0x0525_0010 -> 0x0961_0010).
 * ⇒ [[project_B1232_edmac9_je_EOSM_specificke_2026_08_30]] */
#define E24_REDIR_ADDR   0

static volatile uint32_t e24_a_seen = 0, e24_a_sub = 0;   /* C0F26808 adresa */
static volatile uint32_t e24_s_seen = 0, e24_s_sub = 0;   /* C0F26810 velikost */
static volatile uint32_t e24_sed_seen = 0, e24_sed_sub = 0; /* SetEDmac(0x18) */
static volatile uint32_t p84_seen = 0, p84_sub = 0, p84_val = 0;
static volatile uint32_t w24_seen = 0, w24_sub = 0;
static uint32_t e24_st[12]; static volatile uint32_t e24_st_addr = 0;
static volatile int e24_st_cap = 0;
static uint32_t e24_pp[4], e24_pw[4][16];
static volatile uint32_t e24_np = 0;
static volatile uint32_t hd10_sub = 0, hd10_addr = 0, hd10_calls = 0, hd10_gate = 0;
static uint32_t hd10_r2[4];
static uint32_t hd10_st[12];
static uint32_t hd10_cw[2][16], hd10_ca[2];
static volatile uint32_t hd10_ncap = 0;
static volatile uint32_t hd10_done = 0;
static volatile int hd10_cap = 0;
static uint32_t hd10_w[16];
static volatile uint32_t sedh_n[32];
static uint32_t sedh_r2[32], sedh_fl[32];
static volatile uint32_t e24_c18 = 0, e24_c12 = 0, e24_c0b = 0;
static uint32_t e24_pc[4];

/* Bilalova formule, RAW_V ze zivého readoutu */
static inline uint32_t prod_v(void)
{
    uint32_t rawv = (uint32_t)shamem_read(0xC0F06804u) >> 16;
    if (rawv < 0x400u || rawv > 0x1000u) return 0;      /* pojistka proti nesmyslu */
    return rawv - 1u + (uint32_t)PREVIEW_RECOVER;
}
/* hradlo: jen zivy 1x3 readout v X1 (R006 — ne polozka menu) */
static inline int decl_gate(void)
{
    return lv && lv_dispsize == 1 && shamem_read(0xC0F06804u) == 0x0962011Bu;
}

/* ═══ B1235 — PREVIEW GEOMETRIE: JEHO VZOR, NASE REGISTRY ═════════════════
 * User 2026-08-30: „my musime najit co presne to je v EOSM ROM a pak ekvivalent
 * hledat v 5D3. On nam to nasel, jen v jine ROM, my musime hledat podle jeho vzoru."
 *
 * Zjisteno (pocty vyskytu v obou ROM):
 *                     EOSM   5D3
 *   C0F11B9C           65x    **0x**      <- jeho hlavni preview registr
 *   C0F11B8C/BCC/ACC/A8C 65x  **0x**      <- NEEXISTUJI na 5D3
 *   C0F11BC8           66x     1x
 *   C0F1A00C           59x     3x
 *   C0F11394           47x    **27x**     <- na 5D3 dominantni, on ho NESAHA
 * ⇒ Rodina registru je model-specificka. **Bilaluv preview set (11Bxx) na 5D3
 *   proste NENI**; tutez ROLI tu hraje `C0F11394` (+ `C0F1A00C`).
 * ⇒ Neportujeme adresy, portujeme **roli a metodu**: substituce pri commitu.
 *
 * A protoze uplnou mnozinu registru te role neznáme, **klicuje se HODNOTOU**:
 * cokoli, co Canon zapisuje jako nativni preview geometrii
 *     0x04F9076F = (1274-1)<<16 | (1904-1)
 * se prepise na
 *     0x0923076F = (2340-1)<<16 | (1904-1)
 * Tim se trefi `11394`, `1A00C`, `1155C` **i sourozenci, o kterych nevime** —
 * a soucasne se do logu zapise, KTERE registry to byly (uplna mnozina, presne
 * to, co user chtel od zacatku: [[feedback_hledat_nativni_hodnotu_ne_cilovou]]).
 *
 * 2340 (ne 2401) zamerne: musi sedet na `te2 V_in`, odkud uz `C0F1155C` je
 * `0x0923076F`. Producent zustava vys (2401) = rezerva, jak to dela i Bilal
 * („more than actual RAW_V"). */
#define GEO_ON   1  /* B1257: ZAP — te2 i develop musi rikat TOTEZ co payload */
/* ═══ B1257 — JEDNO CISLO PRO CELY RETEZ ══════════════════════════════════
 * B1256 ukazal, ze retez ma DVA nezavisle zdroje a payload neridi oba:
 *     payload +0x144  ->  hdsz (04A10) a preview (1A00C)   ... poslouchaji
 *     te2 radek       ->  resizer (1155C) a develop (11394) ... neposlouchaji
 * V B1256 tedy hdsz+preview rekly 1000, ale te2 zustalo 1274 a develop spadl
 * do x5 tvaru ⇒ freeze. ⇒ [[project_B1255_PAKA_PROKAZANA_2026_08_30]]
 * Ted se OBA zdroje nastavuji na TUTEZ hodnotu, odvozenou z jedine konstanty.
 * `V_TGT = 1000` schvalne MENSI nez nativnich 1274 — nic nepretece a testuje
 * se jen to, jestli jde celym retezem hybat koherentne. Az to pobezi, zvedne
 * se `V_TGT` na 2340 a resi se uz jen velikost HD bufferu. */
#define V_TGT      1400u        /* B1273 — BISEKCE STROPU. B1272 ukazal, ze pri
                                 * 2340 uz **nic nepada** (buffer je nas, 8,5 MB),
                                 * ale `hdsz` hodnotu **nevezme** — zustava 1274.
                                 * Pritom pri 1000 i 1264 ji vzal. Nekde je tedy
                                 * strop; 1400 (+126 nad nativ) ho ma ohranicit.
                                 * ⇒ [[project_B1272_vyska_dosedla_ale_hdsz_ji_nevzal_2026_08_30]] */
#define V_TGT_NUM    32u        /* pomer V_out/g, g = GCD(1280, 1400) = 40 */
#define V_TGT_DEN    35u        /* V_TGT/g = 1400/40                         */
#define V_TGT_REG  (((V_TGT - 1u) << 16) | 0x076Fu)   /* tvar (V-1)<<16|(H-1) */

#define GEO_NAT  0x04F9076Fu
#define GEO_NAT2 0x02FF047Fu    /* x5 tvar — po zmene payloadu tam develop spadne,
                                 * takze klicovat jen na 1274 nestaci (B1255/B1256) */
#define GEO_TGT  V_TGT_REG
#define GEO_RING 8
static volatile uint32_t geo_n = 0, geo_seen = 0, geo_lists = 0;
/* B1238: GEO subs=0 pri 4 listech s 1x3 podpisem ⇒ preview geometrie
 * v engio listech NENI. Otazka je, jestli se `11394`/`1A00C` za behu
 * pisou VUBEC — nebo (jako `C0F11548`, R031) uz jen jednou v ~876 ms,
 * tedy DRIV, nez se nacte modul a nasadi hooky. Tyhle dva citace to
 * rozhodnou: bez jakehokoli hradla, obe cesty. */
static volatile uint32_t g94_seen = 0, ga0_seen = 0;
static uint32_t geo_reg[GEO_RING];

static inline void geo_note(uint32_t reg)
{
    for (uint32_t i = 0; i < geo_n && i < GEO_RING; i++) if (geo_reg[i] == reg) return;
    if (geo_n < GEO_RING) geo_reg[geo_n] = reg;
    geo_n++;
}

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
        /* B1236: predskok — nese tenhle list 1x3 readout? (sebeidentifikace) */
        int list_is_1x3 = 0;
        for (uint32_t q = 0; q < ROV_MAXPAIR && b[2*q] != 0xFFFFFFFFu; q++)
            if (b[2*q] == 0xC0F06804u && b[2*q+1] == 0x0962011Bu) { list_is_1x3 = 1; break; }
        if (list_is_1x3) geo_lists++;

        uint32_t m = 0;
        while (m < ROV_MAXPAIR && b[2 * m] != 0xFFFFFFFFu) {
            uint32_t r15 = b[2 * m];
            if (fx_nat && r15 == 0xC0F06014u && b[2 * m + 1] == fx_nat) {
                b[2 * m + 1] = fx_tgt; fx_lsub++;   /* Bilalovo *(buf+1) */
            }
            /* B1229: tytez tri registry i v pair-listu — Bilal substituuje
             * prave tady (`*(uint32_t*)(regs[1]+4)`). Vlastni citace, at je
             * videt, kterou cestou to Canon na 5D3 opravdu pise. */
            if (E24_ON && r15 == 0xC0F26808u) {
                e24_a_seen++;
                if (E24_REDIR_ADDR && decl_gate() && b[2*m+1] != E24_ADDR) { b[2*m+1] = E24_ADDR; e24_a_sub++; }
            }
            if (E24_ON && r15 == 0xC0F26810u && decl_gate() && e24_a_sub) {
                e24_s_seen++;
                uint32_t v = prod_v();
                if (v && (b[2*m+1] >> 16) != v) {
                    b[2*m+1] = (v << 16) | (b[2*m+1] & 0xFFFFu); e24_s_sub++;
                }
            }
            /* B1236: substituce se NEHRADLUJE zivym `6804` — v B1235 proto
             * nedosedla ani jednou. `C0F11394`/`C0F1A00C` se totiz nastavuji
             * **jednou pri stavbe cesty** (tataz trida jako `C0F11548`, R031),
             * a to je JESTE PRED tim, nez `6804` ohlasi 1x3.
             * ⇒ list se identifikuje SAM: kdyz nese `C0F06804 = 0x0962011B`,
             *   je to 1x3 preset — presne technika, kterou uz mame v `lst_hook`
             *   a kterou pouziva i Bilal (substituce pri commitu listu). */
            if (r15 == 0xC0F11394u) g94_seen++;
            if (r15 == 0xC0F1A00Cu) ga0_seen++;
            if (GEO_ON && list_is_1x3 && (b[2*m+1] == GEO_NAT || b[2*m+1] == GEO_NAT2)) {
                geo_seen++;
                b[2*m+1] = GEO_TGT; geo_note(r15);
            }
            if (PROD_ON && r15 == 0xC0F08184u) {
                p84_seen++;
                /* B1232 OPRAVA: adresa na 5D3 jde pres `SetEDmac`, ne engio,
             * takze hradlo muselo cist `e24_sed_sub`. B1229-B1231 proto
             * `08184` nikdy nepustily (`sub=0`), ackoli redirect DRZEL. */
            if (decl_gate() && e24_s_sub) {   /* B1233: redirect adresy vypnut, hradlo drzi jen velikost */
                    uint32_t v = prod_v();
                    if (v && b[2*m+1] != v) { b[2*m+1] = v; p84_val = v; p84_sub++; }
                }
            }
            if ((r15 & 0xFFFFFF00u) == 0xC0F04A00u)
                a0x_note(r15, b[2 * m + 1], (uint32_t)PATCH_HOOK_CALLER(), 3);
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
    static char h[620];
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
    if (!ed9_cap) {
        for (int i = 0; i < 8; i++) {
            uint32_t a = 0xC0F04900u + 0x0Cu + (uint32_t)i * 4u;
            ed9d[i] = shamem_read(a);
            ed9m[i] = MEM(a);      /* R060: vraci NULY — deskriptor je write-only */
        }
        ed9_cap = 1;
    }

    /* R061: skutecne cteni je z RAM PREDLOHY, ne z registru. Adresu dal
     * `edo_hook` (`regs[1]`). Cte se okoli -0x10..+0x30, aby byla videt
     * i pripadna druha kopie po 0x30 (Bilaluv `_2`), a hlida se, jestli
     * predlohu nekdo za behu prepisuje (`ed9_env_rev`). PASIVNE. */
    if (ed9r_n) {
        uint32_t base = ed9r_buf[0];
        if (base && !(base & 3)) {
            uint32_t st = base - 0x10u;
            for (int i = 0; i < 16; i++) ed9_env[i] = MEM(st + 4u * (uint32_t)i);
            if (!ed9_env_cap) {
                for (int i = 0; i < 16; i++) ed9_env0[i] = ed9_env[i];
                ed9_env_cap = 1;
            } else {
                for (int i = 0; i < 16; i++)
                    if (ed9_env[i] != ed9_env0[i]) { ed9_env_rev++; break; }
            }
        }
    }
}

#define S15_RING 8
static volatile uint32_t s15_n = 0;                      /* single-write na C0F115xx */
static uint32_t s15_reg[S15_RING], s15_val[S15_RING], s15_ca[S15_RING], s15_ms[S15_RING];

/* ═══ B1223 — REASSERT Z HOOKU, NE Z POLLU ════════════════════════════════
 * B1222: `HD subs=12 rev=11` za ~20 s a registr se nehnul. Pricina je ted
 * zmerena, ne odhadnuta: poll je `CBR_SHOOT_TASK` a probehl **6x za 20 s**
 * (~0,3 Hz), kdezto deskriptor `0x1C2F5x` prepisuje Canon **kazdy snimek**
 * (~30 Hz). Reassertovali jsme stokrat pomaleji, nez to nekdo vracel.
 * ⇒ Poll prohral POCTVRTE (R047/R052/R058/B1222) a je to definitivne
 *   vlastnost NASTROJE, ne predlohy.
 *
 * Zapisovatele deskriptoru neznáme (R054: `C0F04A10` se pres engio NIKDY
 * nepise, plni ho EEKO) ⇒ nelze hookovat jeho. Ale nemusime: staci
 * reassertovat z hooku, ktery uz mame a ktery stri­li casto —
 * `engio_hook` mel v B1222 **10 234 zasahu za 27 s = ~380 Hz**.
 * To je 1000x rychlejsi nez poll a o rad rychlejsi nez zapisovatel.
 *
 * Adresy se NEHARDKODUJI: `sub_apply()` je najde vzorem a ulozi do `hd_slot[]`;
 * hook uz jen porovnava 8 slov (levne, bezpecne v ISR kontextu). */
#define HD_SLOTS 8
static uint32_t hd_slot[HD_SLOTS], hd_want[HD_SLOTS];
static volatile uint32_t hd_nslot = 0, hd_hsub = 0;

static inline void hd_hook_reassert(void)
{
    for (uint32_t i = 0; i < hd_nslot; i++) {
        uint32_t a = hd_slot[i];
        if ((uint32_t)MEM(a) != hd_want[i]) { MEM(a) = hd_want[i]; hd_hsub++; }
    }
}

static void engio_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    uint32_t r = regs[0];

    /* B1223: nejcastejsi misto, ktere mame — sem patri reassert deskriptoru */
    if (hd_nslot) hd_hook_reassert();

    /* B1229: redirect EDMAC#24 — SUBSTITUCE v miste zapisu, ne zapis z pollu */
    if (r == 0xC0F26808u) {
        e24_a_seen++;
        /* B1234 OPRAVA: `E24_REDIR_ADDR` v B1233 zahradil jen `SetEDmac` cestu,
         * tuhle NE — proto `26808` porad koncilo na `188F800` (`sub=1851`)
         * a **pink tint zustal**. Redirect adresy je vypnuty na OBOU cestach. */
        if (E24_ON && E24_REDIR_ADDR && decl_gate() && regs[1] != E24_ADDR) {
            regs[1] = E24_ADDR; e24_a_sub++;
        }
    }
    if (r == 0xC0F26810u) {
        e24_s_seen++;
        /* jen horni pulka (pocet radku); spodni bity Canonovy necháváme */
        if (E24_ON && decl_gate() && e24_a_sub) {
            uint32_t v = prod_v();
            if (v && (regs[1] >> 16) != v) {
                regs[1] = (v << 16) | (regs[1] & 0xFFFFu);
                e24_s_sub++;
            }
        }
    }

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

    /* ══ R041: POSLEDNI NEPOKRYTA CESTA — jednoregistrovy zapis do C0F115xx ══
     * R040 dokazal, ze pres pair-list (`L15`) ani blokovy zapis (`I15`) nikdo
     * na C0F115xx nesahne — pri 12138 + 7721 volanich, vcetne bounce.
     * Zbyva tahle treti cesta, kterou jsme nikdy nefiltrovali. Az bude i tady
     * nula, je dokazano, ze C0F11548 se nastavuje PRED nactenim modulu. */
    if ((r & 0xFFFFFF00u) == 0xC0F04A00u)
        a0x_note(r, regs[1], (uint32_t)PATCH_HOOK_CALLER(), 1);

    /* R059: TimerB — perioda snimku. R058 psal z pollu a `crop_rec` to pokazde
     * vratil (`rev=4`), takze se test propustnosti vubec neprovedl. Tohle je
     * potreti tentyz vzorec ⇒ substituujeme V OKAMZIKU ZAPISU, klicovano hodnotou.
     * Na `0xFF290F98` se NESAHA (kolize s crop_rec shodi 1x3 preset, R006/R007). */
    if (fx_nat && r == 0xC0F06014u && regs[1] == fx_nat) {
        regs[1] = fx_tgt; fx_sub++;
    }

    /* ══ R054: SUBSTITUCE PRESNE TAM, KDE PISE CANON ════════════════════════
     * R053 zmeril, ze VSECH 50 zapisu do `C0F04A0x` jde touhle jedinou cestou
     * (jednoregistrovy `_EngDrvOut`, `src=1`) — zadny blok, zadny pair-list.
     * ⇒ Nemusime nic prepisovat za behu ani hledat strukturu; staci podstrcit
     *   hodnotu v okamziku, kdy ji pise Canon, a stop/start kolem toho udela on.
     *   Je to tentyz princip, ktery zabral u te2 cache v R044.
     * Klicuje se REGISTREM a HODNOTOU, ne offsetem ani casem. */
    if (hd_addr && te2_n) {
        if (r == 0xC0F04A08u && regs[1] != hd_addr) {
            regs[1] = hd_addr; a08_sub++;
        } else if (r == 0xC0F04A10u && regs[1] == 0x04FA0EE0u) {
            regs[1] = 0x09240EE0u; a10_sub++;
        }
    }

    if ((r & 0xFFFFFF00u) == 0xC0F11500u) {
        uint32_t j = s15_n % S15_RING;
        s15_reg[j] = r;
        s15_val[j] = regs[1];
        s15_ca[j]  = (uint32_t)PATCH_HOOK_CALLER();
        s15_ms[j]  = (uint32_t)get_ms_clock();
        s15_n++;
    }

    if (r == 0xC0F37A70u || r == 0xC0F37AD0u || r == 0xC0F37B8Cu) {
        p37_seen++;
        p37_last = regs[1];
        p37_ca   = (uint32_t)PATCH_HOOK_CALLER();
    }

    /* ═══ B1234 — OKNO NAHLEDU `C0F38024` MUSI RUST S PRODUCENTEM ══════════
     * B1233: `08184` poprve dosedlo (`961` = 2401) a `26810` = `0x0961_0010`,
     * **ale `38024` zustalo `0x0525_0207`** (hi = 1317). Producent tedy hlasi
     * 2401 radku do okna deklarovaneho na 1317 ⇒ **tearing v zive casti**,
     * presne jak to user popsal.
     *
     * Bilal ma na 700D formuli `C0F38024 = ((RAW_V-1)<<16) + RAW_H - 0x11`.
     * Na 5D3 **NESEDI** (nativne `hi = 1317 = RAW_V-3`, `lo = 519`, kdezto
     * `RAW_H - 0x11 = 266`) ⇒ formuli NEKOPIRUJEME.
     * Misto toho se drzi **vztah, ktery na 5D3 plati nativne**: `38024.hi`
     * == `08184` (obe nativne 1317). Zvedame proto jen horni pulku na tutez
     * hodnotu jako `08184`; **spodni pulku nechavame Canonovu**. */
    if (r == 0xC0F11394u) g94_seen++;
    if (r == 0xC0F1A00Cu) ga0_seen++;

    /* B1235: preview geometrie — klicovana HODNOTOU, ne adresou */
    if (GEO_ON && (regs[1] == GEO_NAT || regs[1] == GEO_NAT2)) {
        geo_seen++;
        if (decl_gate() && te2_n) { regs[1] = GEO_TGT; geo_note(r); }
    }

    if (r == 0xC0F38024u) {
        w24_seen++;
        if (PROD_ON && decl_gate() && e24_s_sub) {
            uint32_t v = prod_v();
            if (v && (regs[1] >> 16) != v) {
                regs[1] = (v << 16) | (regs[1] & 0xFFFFu); w24_sub++;
            }
        }
    }

    if (r == 0xC0F08184u) {
        prod_seen++;
        prod_nat = regs[1];
        /* B1229: Bilalova navratova substituce. ⚠️ AZ KDYZ UZ PLATI REDIRECT
         * („required BEFORE increasing 0xC0F08184, otherwise RAW would be
         * corrupted") — proto hradlo na `e24_a_sub && e24_s_sub`. */
        if (PROD_ON) {
            p84_seen++;
            /* B1232 OPRAVA: adresa na 5D3 jde pres `SetEDmac`, ne engio,
             * takze hradlo muselo cist `e24_sed_sub`. B1229-B1231 proto
             * `08184` nikdy nepustily (`sub=0`), ackoli redirect DRZEL. */
            if (decl_gate() && e24_s_sub) {   /* B1233: redirect adresy vypnut, hradlo drzi jen velikost */
                uint32_t v = prod_v();
                if (v && regs[1] != v) { regs[1] = v; p84_val = v; p84_sub++; }
            }
            return;
        }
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

/* ══ R044: PREPSAT CACHE EEKO (te2 radky) A NECHAT HO VYSLAT ZNOVU ══════════
 * Retez dukazu, ktery sem vede:
 *   R042: pri prestavbe cesty se instance vratila na nativni BEZ jedineho ICU zapisu
 *         (L15/I15/S15/GEN = 0) pri aktualizovanem shadow ⇒ vysila to EEKO.
 *   R043: a NEPREPOCITAVA to z `g_config[0]` — index dosedl, zivy radek byl zmensovaci
 *         (637->540), osmice se presto nezmenila ⇒ konfigurace se pocita jednou pri
 *         bootu (t~876 ms) a pri prestavbe se jen ZNOVU VYSLE z ulozene kopie.
 *   ⇒ Paka je ta ulozena kopie = te2 radek v pameti EEKO. A do te pameti ICU
 *      zapisovat UMI: [[project_MILNIK_entry9_lever_works_2026_08_25]] — zapis do
 *      entry 9 dorazil do C0F1154C presne dle predikce.
 *
 * PROC PET RADKU, NE JEDEN (nejdrazsi poznatek dneska):
 * te2 (EEKO base 0x01E4C52C, krok 0xE8) nese TUTEZ zivou konfiguraci PETKRAT:
 *   idx 5..8: 1904 1920 1274 1280 | 120 119 | 640 637
 *   idx 9   : 1904    0 1274    0 | 120 119 | 640 637   <- sem psal MILNIK
 * MILNIK zmenil JEN entry 9 ⇒ ucebnicova neuplna sada
 * ⇒ [[feedback_deadend_incomplete_set_lens]]. Piseme vsech pet.
 *
 * Semantika slov (odvozena, ne hadana — obe dvojice se kratí GCD):
 *   [0]=H in 1904  [1]=H out 1920  [4]=H out_zkr 120  [5]=H in_zkr 119
 *   [2]=V in 1274  [3]=V out 1280  [6]=V out_zkr 640  [7]=V in_zkr 637
 * Nase zmena (JEN svisle, vodorovne se NESAHA):
 *   [2] 1274 -> 2340      [3] zustava 1280 = OKNO
 *   [6]  640 -> 64        [7]  637 -> 117      GCD(2340,1280)=20
 * Vystup zustava 1280 ⇒ splnuje [[project_lever_rule_corrected_2026_08_25]].
 * Smer se NEZADAVA — generator si ho odvodi (117 > 64 ⇒ ZMENSOVANI).
 *
 * A k tomu deklaracni strana, aby 2340 radku opravdu TEKLO (poradi vynucene
 * [[project_user_edmac24_hypothesis_confirmed_2026_08_25]]: redirect NEJDRIV).
 * C0F11548 SAMI NEPISEME — to je cely smysl tohohle kola. */
/* ═══ B1228 — BISEKCE: co ve skutecnosti mrzne ════════════════════════════
 * B1227 ukazal, ze **zed neni `C0F11394`**: ve VSECH bezich s `TE2SET=1`
 * zustal `11394` nativni (`4F9076F`) **a obraz se presto zastavil** ~12 s po
 * nasazeni; s `TE2SET=0` LV zije. Tim padá R046 („obraz bezi prave kdyz je
 * 11394 nativni") i moje pripsani freezu selektoru v B1226.
 * ⇒ [[project_B1227_zed_NENI_11394_2026_08_30]]
 *
 * `TE2SET` ale delal DVE veci naraz a nikdy nebyly oddelene:
 *   1) te2 radky (V_in=2340, pomer 64/117)
 *   2) deklaraci — EDMAC#24 redirect + `08184=2510` + `38024=0x9230207`
 * Proto se rozpadá na dva priznaky a jedou se dve varianty:
 *   A: TE2_ROWS=1 DEKL_ON=0  -> mrzne? => vinne je te2      <<< TENHLE BUILD
 *   B: TE2_ROWS=0 DEKL_ON=1  -> mrzne? => vinna je deklarace
 * Kontrola (obe 0) uz probehla v B1225 — LV zila.
 * Zadna nova hypoteza; nejdriv se zmeri, CO to je. */
#define TE2_ROWS 1  /* B1257: ZAP — te2 i develop musi rikat TOTEZ co payload */
#define DEKL_ON  0   /* B1229: zustava VYPNUTE — prave tenhle zapis z pollu
                      * mrazil (B1228-A). Deklaraci ted dela SUBSTITUCE. */
#define TE2SET   (TE2_ROWS || DEKL_ON)
/* ═══ B1226 — SONDA: JE SELEKTOR ZAPISOVATELNY? ═══════════════════════════
 * B1225 dokazal, ze `[0x01E8053C+0x10]` (= i1) je ZIVY a mode-dependentni:
 * X1 -> 1, x5/x10 -> 5. Co NEVIME: jestli je to jen odraz stavu, nebo skutecna
 * paka. Presne tohle Bilal popsal jako „I could force x5 preview into x10".
 *
 * Test je jasny a falsifikovatelny: v LV X1 (kde i1=1, radek 1904x1274)
 * prepsat i1 na **5** (skupina 1152x768) a sledovat `C0F1155C`.
 * B1225 dolozil `1155C = (V_in-1)<<16|(H_in-1)` z vybraneho radku, takze:
 *    1155C  0x04F9076F -> 0x02FF047F   ⇒ selektor JE paka
 *    1155C  se nezmeni                 ⇒ je to jen odraz, cte se jinde
 *
 * ⚠️ Bezi az v **15 s**, tedy dlouho PO te2 substituci (~3 s), aby sly obe
 * veci v logu rozlisit casem. te2 sada je prokazatelne bezpecna (R044).
 * ⚠️ Muze zmrazit LV — pak **bounce (x5 a zpet) obraz ozivi**, baterku netahat
 * ([[project_R042_bounce_je_zachrana_a_pise_EEKO_2026_08_29]]). */
#define TE2_FILLOUT 1   /* B1227: doplnit H_out/V_out tam, kde jsou 0 */
#define SEL_FORCE  0   /* B1226: VYPNUTO — zapis i1 za behu LV cestu SHODIL
                        * (chg zamrzlo, 1155C si nechal H skupiny 1) ⇒ selektor
                        * se cte pri konfiguraci cesty, ne zaziva. */
#define SEL_TGT    5
#define SEL_AT_MS  15000u
static volatile uint32_t sf_n = 0, sf_rev = 0, sf_t = 0, sf_nat = 0, sf_1155c_pre = 0;

/* ═══ B1225 — SELEKTOR KONFIGURACE te2 ════════════════════════════════════
 * `fn_01e1744c` v EEKO cte te2 takto (z instrukci, ne z odhadu):
 *     radek = TE2_BASE + [0x01E8053C+0x10]*0x488 + [0x01E8053C+0x14]*0xE8
 * `0x488 = 5 x 0xE8` ⇒ skupina = PET radku (proto „te2 nese konfiguraci petkrat").
 * Nase ziva data lezela na `0x01E4C9B4` = TE2 + 1*0x488 ⇒ ocekavame **i1 = 1**.
 * ⇒ [[reference_kdo_cte_te2_2026_08_30]]
 * Struct je v ROM cely NULOVY — plni se za behu, proto se MERI, neodvozuje. */
#define SEL_TE2  0x01E8053Cu
#define TE2_BASE 0x01E4C52Cu
#define TE2_STEP 0xE8u
#define TE2_LO   5
#define TE2_HI   9
static volatile uint32_t te2_g = 0, te2_act = 0, te2_hit_act = 0;
static volatile uint32_t te2_n = 0, te2_rev = 0;
static uint32_t te2_t = 0, te2_nat[5][4], te2_now[5][4];
static uint32_t te2_oct0[8], te2_oct1[8];
static uint32_t t4_edmac[] = { 0xC0F26808u, 0x0188F800u,
                               0xC0F26810u, 0x09230010u, 0xFFFFFFFFu };
/* R046: SIZE je VYCLENENA z tehle sady — nasazuje se az po SIZE_DELAY, aby byl
 * cisty zivy usek pred zmenou a jednoznacny okamzik zlomu. */
/* ══ R060: BILALUV HEIGHT-RECOVER ══════════════════════════════════════════
 * Bilal narazil na TUTEZ zed a v jeho zdrojaku je i nas symptom doslova:
 *   r.2030 „...I could only get 1073 height (from 1226) in preview ...
 *           EDMAC_24_Redirect and EDMAC_9_Vertical_Change doesn't help ...
 *           something else is causing a limit?"
 *   r.2037 „huh, never mind! figuerd it out, we can just increase
 *           EDMAC_9_Vertical and C0F08184 *more than actual RAW_V*"
 * Prah je ~1280 a NENI to specialita 5D3 — presety s Preview_V<=1280 maji
 * recover 0, vsechny nad 1280 ho maji nenulovy (171/284/22/820, trial-and-error).
 * ⇒ [[project_bilal_eosm_height_wall_answer_2026_08_20]]
 *
 * My jsme drzeli `08184 = 0x923 = 2339 = RAW_V-1`, tedy PRESNE na hranici, nikdy NAD ni.
 * Tenhle build jde nad ni o `RECOVER`.
 *
 * ⚠️ Druhou pulku (EDMAC#9 vertical) ZAMERNE NEPISEME. Kodovani `C0F04910` na 5D3
 * NEZNAME — na EOSM je to prosty pocet (0x453), u nas je pole zabalene (0x009F0200)
 * a zapis 1477 do horni pulky uz jednou shodil stavovy struct na nuly (R012/R013).
 * Proto se deskriptor tohle kolo jen PRECTE (`capture_edmac`) a teprve podle nej
 * se pristi kolo urci, ktere pole nese vysku. Hodnoty se nekopiruji, portuje se metoda. */
#define RECOVER 171
static uint32_t t4_prod[]  = { 0xC0F08184u, 0x00000923u + RECOVER,
                               0xC0F38024u, 0x09230207u, 0xFFFFFFFFu };
/* R051: + `C0F1A00C` — jediny nezvednuty clanek geometrie. Napric R044-R050
 * drzel `0x04F9076F` (1904x1274), zatimco 11394 / 1155C / 08184 / 38024 / 26810
 * i te2 radky uz mluvily o 2340.
 * Dve nohy:
 *  1. Bilaluv `C0F1A00C = (Preview_V<<16)+Preview_H-1`, pise ho VZDY spolu s
 *     C0F11B9C ⇒ [[reference_bilal_exact_preview_solution_2026_08_27]]. Je to
 *     jediny registr z jeho koherentni sady, ktery jsme na 5D3 nikdy nezapsali.
 *  2. ROM: v jedinem pair-listu, kde je (0xFFA1CC30), nese `0x0EFF167F`
 *     = 5760x3840 = plna geometrie snimace ⇒ opravdu `(V-1)<<16|(H-1)`.
 * A ROM taky rekla, ze v te skupine (`A000..A01C`) nese ROZMER JEN `A00C`;
 * zbytek jsou priznaky (1,0,1,1,0,0x101,0xF) ⇒ zadny skryty rozmerovy partner,
 * takze zvednout ho samotny je koherentni.
 * ⚠️ Co ROM NEpotvrdila: ze by se musel rovnat `11394` (v tom listu jsou obe
 * a hodnoty se lisi) — proto „zvednout" ano, „musi byt shodny" ne. */
/* ═══ B1245 — `C0F04A10` PRIMYM ZAPISEM, jako `11394` ══════════════════════
 * B1244 precetl Canonovu strukturu pro `SetEDmac(0x0A)` @0x24BD38:
 *     p3[6]=0x12C, p3[8]=0x437  ⇒  base+0x10 = 0x0437012C  (1079 x 300)
 * Tedy programuje **jiny rezim** (tuhle hodnotu ukazuje `hdsz` pri bounce),
 * ne nasich 1274 x 3808. Klicovani proto spravne nevystrelilo (`subs=0`).
 * ⇒ `C0F04A10 = 0x04FA0EE0` nastavuje volani, ktere NEVIDIME — stejna trida
 *   jako `C0F11394`: jednou pri stavbe cesty, pred nasimi hooky.
 *
 * A `11394` jsme presne timhle vyresili: **primym zapisem**, jakmile deklaraci
 * prevzala substituce a prostredi drzi ([[project_B1239_PRULOM_11394_dosedl_a_LV_zije_2026_08_30]]).
 * Zkousime totez na `04A10`. Nikdo o nej za behu nesoupeři (R054: „C0F04A10
 * NIKDY"), takze zapis nema protihrace.
 * Cil `0x09240EE0` = 2340 radku x 3808 B — koherentne s `11394`/`1155C`.
 * ⚠️ R052 varoval, ze zapis do BEZICIHO kanalu ho muze zastavit; proto az
 * spolu se `SIZE` (12 s), ne driv, a s vlastnim citacem. */
/* ⛔ B1246: `C0F04A10` z teto sady ZASE VEN. Pamet (user 2026-08-30: „koukni,
 * jestli se nam tahle hodnota uz nepovedla prestavit") ukazala, ze
 * **R049/R050 ji uz nastavily** — `hdsz = 0x9240EE0` — ale VZDY spolu
 * s presmerovanou adresou na vlastni 39MB buffer:
 *     R049: `hd pred: adr=13fff120 sz=4fa0ee0  po: adr=44800064 sz=9240ee0`
 *     R050: `HDBUF: adr=4801000 sz=9240ee0`, `kanal po: 1 20030000 4801000 0 9240ee0`
 * Zapsat velikost SAMOTNOU by znamenalo 2340 radku x 3808 B do Canonova
 * bufferu dimenzovaneho na 1274 ⇒ **pretecení o ~4 MB do cizi pameti**.
 * Tataz zasada jako u EDMAC#24 („redirect musi byt PRVNI",
 * [[project_user_edmac24_hypothesis_confirmed_2026_08_25]]).
 * ⇒ Velikost se nasazuje VYHRADNE pres `HDBUF` (alokace + adresa + velikost). */
/* B1258: hodnoty se odvozuji z `V_TGT`. V B1257 tu zustalo natvrdo 0x0923076F
 * (2340) a poll to kazde kolo znovu nasazoval PROTI payloadu i te2, ktere uz
 * mluvily o 1000 ⇒ retez byl zase rozpolceny (te2/resizer 1000, develop 2340).
 * Byla to moje neuklizena konstanta, ne chovani kamery. */
static uint32_t t4_size[]  = { 0xC0F11394u, V_TGT_REG,
                               0xC0F1A00Cu, V_TGT_REG, 0xFFFFFFFFu };
/* ══ R046: IZOLACE develop-OUT SIZE ═════════════════════════════════════════
 * R045: deklarace poprvé drzela (DEKL rev=12), Canonem vyrobena zmensovaci
 * osmice bezela a na ZIVEM dumpu bylo zmensovani POPRVE videt — scena zabirala
 * hornich ~54 %, presne 1274/2340. Ale LV nakonec zamrzla a snimky tekly jen
 * dokud bylo `C0F11394` NATIVNI; posledni snimek prisel v okamziku, kdy SIZE
 * drzelo na 2340. ⇒ Zed se posunula z resizeru na develop-OUT SIZE.
 * Tenhle beh meni JEDINOU promennou: kdy se SIZE nasadi.
 *
 * ROM/mereni k dalsimu kroku (uz NEhadat): `hdsz` = `C0F04A10` = velikost
 * HD develop-OUT EDMAC kanalu, zive `0x04FA0EE0` = 1274 radku x 3808 B
 * (1904 px x 2 B). Pri SIZE=2340 sype develop 2340 radku do kanalu
 * naprogramovaneho na 1274 ⇒ tataz trida problemu jako EDMAC#24
 * ([[project_user_edmac24_hypothesis_confirmed_2026_08_25]]).
 * Cil pro R047: `C0F04A10 = (2340<<16)|3808 = 0x09240EE0` (+ vetsi buffer na
 * `C0F04A08`, jako se delal redirect #24). */
/* ══ R047: HD develop-OUT BUFFER — posledni chybejici clanek ════════════════
 * R046 izoloval zed uplne cise: obraz bezel VZDY, kdyz bylo `C0F11394` nativni,
 * a zastavil se pokazde, kdyz jsme nasadili 2340 (Canon ji 3x vratil, 3x to ozilo).
 * A `C0F04A10` pritom zustala na `0x04FA0EE0` = 1274 radku x 3808 B
 * ⇒ develop dostal prikaz vysypat 2340 radku do kanalu na 1274 = PRESAH.
 *
 * ROM k tomu rekla dve veci:
 *  1. Kanal to UMI — Canon na nem jinde programuje `0EFF0B40` = 3839 x 2880 B
 *     = 10,54 MB, nas cil 2340 x 3808 = 8,50 MB je pod tim.
 *  2. Adresa `C0F04A08` NENI v ROM ani jednou ⇒ pridleuje ji za behu alokator,
 *     takze zadnou "Canonem posvecenou" statickou adresu zkopirovat nejde.
 * ⇒ Buffer si musime nechat pridelit. `shoot_malloc_suite_contig` je overeny
 *    modulovy vzor (pouziva ho `silent.c`) a da SOUVISLOU pamet, coz EDMAC chce.
 *
 * Poradi je stejne jako u EDMAC#24: BUFFER NEJDRIV, teprve pak velikost a SIZE
 * ⇒ [[project_user_edmac24_hypothesis_confirmed_2026_08_25]].
 * Adresa se pise HOLA (bez UNCACHEABLE) — Canonovy vlastni hodnoty (`edff120`,
 * `13fff120`) taky zadny cache bit nemaji. */
static volatile uint32_t sz_on = 0, sz_rev = 0;
/* ═══ B1246 — HDBUF ZNOVU, ted uz v prostredi, ktere DRZI ═════════════════
 * R049/R050 tuhle cestu postavily a **dosedla presne**: `srm_malloc_suite(0)`
 * dal 39 MB, adresa zarovnana na 4 kB s odstranenym UNCACHEABLE aliasem,
 * `hdsz = 0x9240EE0` (2340 x 3808), `SIZE rev=0`.
 * Tehdy to **zamrzlo** — jenze tehdy jela i **deklarace psana `engio_write`
 * z pollu**, o ktere az B1228-A dokazal, ze **freeze zpusobovala ona**, ne
 * geometrie ([[project_B1227_zed_NENI_11394_2026_08_30]]).
 * Dnes deklaraci dela substituce, `11394 = 0x0923076F` drzi a LV zije.
 * ⇒ Stejny experiment, opravene prostredi. A navic uz bez preteceného
 *   zasobniku ([[feedback_poll_bezi_na_8kB_zasobniku_shoot_tasku]]),
 *   ktery mohl minule vysledky zkreslit. */
#define HDBUF    0   /* ⛔ B1247: VYPNUTO PO TVRDEM ZAMRZNUTI (2026-08-30).
                      * B1246 zaplo HDBUF (alokace 39 MB + presmerovani adresy
                      * i velikosti HD develop-OUT). Vysledek: **cerna obrazovka,
                      * zadny error, LED blika po pul sekunde, nutne vytahnout
                      * baterku**. To je horsi trida nez freeze LV — tvrdy hang,
                      * ne zastaveni obrazu.
                      * ⇒ HDBUF je NEBEZPECNY a bez pochopeni PROC uz se nezapina.
                      * Detail: [[project_B1246_HDBUF_tvrdy_hang_2026_08_30]] */
/* ═══ B1268 — ALOKACE JINAK: adresu dat EEKU, ne registru ════════════════
 * B1246 zaplo `HDBUF`, ktery psal `C0F04A08`/`C0F04A10` **primo z pollu** —
 * a skoncilo to tvrdym hangem, protoze alokator tise spadl na `shoot_*`
 * ([[project_B1246_HDBUF_tvrdy_hang_2026_08_30]]).
 * Ted uz vime, ze ten kanal programuje EEKO z g_configu:
 *     `FUN_01e02c58(C+0x3C, S+0x134 - 2 * S+0x150)`,  C+0x3C = index 0x12 = C0F04A00
 * ⇒ misto souboje o registr **dame EEKU nasi adresu do `g_config+0x134`**
 *   (`0x01E81BB4`) a on si kanal naprogramuje sam, vcetne maskovani `& 0xBFFFFFFF`.
 * ⚠️ `r0+0x13C` v ICU payloadu je **nula** (overeno v dumpu B1253) ⇒ adresa se
 *   do payloadu nedava a musi se psat primo do g_configu.
 * 🔒 TVRDE HRADLO PORADI: vyska 2340 se v payloadu substituuje **az kdyz
 *   `C0F04A08` uz ukazuje na NAS buffer**. Dokud ne, zustava 1274 a build se
 *   chova jako pracovni ⇒ nikdy nesypeme 8,9 MB do Canonova bufferu na 4,85 MB. */
#define PLBUF     1
#define PLBUF_G   0x01E81BB4u
static volatile uint32_t plb_n = 0, plb_rev = 0, plb_arm = 0, plb_a08 = 0;

#define HD_ROWS  2340u
#define HD_BYTES 3808u
static struct memSuite *hd_suite = 0;
static uint32_t hd_addr = 0, hd_size = 0;
static volatile uint32_t hd_rev_a = 0, hd_rev_s = 0;
static uint32_t hd_via = 0, hd_chunk = 0, hd_small = 0;
static void *hd_ptr = 0;
/* R049: SONDA ALOKATORU. Dve kola po sobe (R047, R048) padla na tom, ze alokace
 * vratila NULL, a hypoteza o presahu bufferu se tim vubec netestovala.
 * Prestavame hadat, KTERY alokator na 5D3 ve filmovem rezimu funguje, a zmerime to:
 * kazdy kandidat se zkusi, zalogje se KOLIK dal, a pouzije se prvni dost velky.
 * Zaroven se to presouva do `cam_dump_init()` = INIT TASK — R047/R048 alokovaly
 * z `CBR_SHOOT_TASK` uvnitr pollu, a `mlv_lite` i `silent` alokuji z vlastniho
 * tasku (SRM navic ceka na callback + semafor, coz se v CBR nemusi dokoncit). */
#define HD_NEED (HD_ROWS * HD_BYTES)
#define PROBE_N 6
static uint32_t pr_got[PROBE_N];      /* kolik bajtu dal (0 = nic) */
static uint32_t pr_adr[PROBE_N];

/* R050: OPRAVA ADRESY — dve vady zjistene srovnanim s Canonovymi vlastnimi
 * hodnotami na temze kanalu (ne odhad):
 *   1) ZAROVNANI: Canon 0x0EDFF120 / 0x13FFF120 = 32 B, 0x006A3080 = 128 B;
 *      nase 0x44800064 se delila jen 4 B.
 *   2) ALIAS: 0x44800064 ma bit 0x40000000 = UNCACHEABLE na teto platforme
 *      (`src/mem.h`), ktery ML k MEM_DMA alokaci pridava — ale Canon do registru
 *      pise HOLOU fyzickou adresu, zadna z jeho hodnot ten bit nema.
 * Zarovnavame na 0x1000 (s rezervou nad 128 B, ktere Canon nejvic pouziva). */
static uint32_t hd_raw = 0, hd_lost = 0;

static uint32_t hd_fix(uint32_t raw, uint32_t size)
{
    uint32_t phys = raw & ~0x40000000u;
    uint32_t al   = (phys + 0xFFFu) & ~0xFFFu;
    hd_raw  = raw;
    hd_lost = al - phys;
    if (size < hd_lost || (size - hd_lost) < HD_NEED) return 0;
    return al;
}

static void hd_probe(void)
{
    struct memSuite *su;
    void *pt;

    /* 0 — srm_malloc_suite(0)  (vzor mlv_lite pro film) */
    su = srm_malloc_suite(0);
    if (su) {
        struct memChunk *c = GetFirstChunkFromSuite(su);
        pr_got[0] = (uint32_t)GetSizeOfMemoryChunk(c);
        pr_adr[0] = (uint32_t)GetMemoryAddressOfMemoryChunk(c);
        if (pr_got[0] >= HD_NEED) {
            uint32_t a = hd_fix(pr_adr[0], pr_got[0]);
            if (a) { hd_suite = su; hd_via = 1; hd_addr = a; hd_chunk = pr_got[0]; return; }
        }
        srm_free_suite(su);
    }
    /* ⛔ B1247 — FALLBACKY NA `shoot_*` NATVRDO ZAKAZANE ═══════════════════
     * B1246 skoncil **tvrdym hangem** (cerna obrazovka, LED blika po pul
     * sekunde, nutna baterka). Log prezil a rekl proc:
     *     `HDBUF: adr=16001000 sz=9240ee0 **via=3** chunk=2000000`
     * `via=3` = `shoot_malloc_suite(0)`. Overeno ve zdrojaku + stubech:
     *     `shoot_malloc_suite` -> `AllocateMemoryResource(...)` = stub
     *        **0xFF13C1F8** = Canonuv spravce **fotografické** pameti
     *     `srm_malloc_suite`   -> `SRM_AllocateMemoryResourceFor1stJob`
     *        **0xFF0EE3E8** = SRM job alokator (to, co pouziva `mlv_lite`)
     * ⇒ Dostali jsme buffer z pameti, kterou si Canon sam spravuje a muze ji
     *   asynchronne pouzit/uvolnit — a soucasne do ni DMA kanal sypal 8,9 MB.
     *   Odtud hang bez erroru.
     * R049/R050, ktere `hdsz = 0x9240EE0` uspesne nastavily, mely **via=1**
     * (`srm`, `adr=4801000`). Rozdil je prave v alokatoru.
     * ⇒ Pokud se HDBUF nekdy zapne, smi to byt **VYHRADNE via=1**. */
    if (1) return;   /* zadny fallback: bud srm, nebo nic */

    /* 1 — shoot_malloc_suite_contig (vzor silent.c, fotorezim) */
    su = shoot_malloc_suite_contig(HD_NEED);
    if (su) {
        struct memChunk *c = GetFirstChunkFromSuite(su);
        pr_got[1] = (uint32_t)GetSizeOfMemoryChunk(c);
        pr_adr[1] = (uint32_t)GetMemoryAddressOfMemoryChunk(c);
        if (pr_got[1] >= HD_NEED) {
            uint32_t a = hd_fix(pr_adr[1], pr_got[1]);
            if (a) { hd_suite = su; hd_via = 2; hd_addr = a; hd_chunk = pr_got[1]; return; }
        }
        shoot_free_suite(su);
    }
    /* 2 — shoot_malloc_suite(0), vzit NEJVETSI souvisly chunk */
    su = shoot_malloc_suite(0);
    if (su) {
        struct memChunk *c = GetFirstChunkFromSuite(su);
        uint32_t best = 0, ba = 0;
        while (c) {
            uint32_t sz = (uint32_t)GetSizeOfMemoryChunk(c);
            if (sz > best) { best = sz; ba = (uint32_t)GetMemoryAddressOfMemoryChunk(c); }
            c = GetNextMemoryChunk(su, c);
        }
        pr_got[2] = best; pr_adr[2] = ba;
        if (best >= HD_NEED) {
            uint32_t a = hd_fix(ba, best);
            if (a) { hd_suite = su; hd_via = 3; hd_addr = a; hd_chunk = best; return; }
        }
        shoot_free_suite(su);
    }
    /* 3 — fio_malloc */
    pt = fio_malloc(HD_NEED);
    if (pt) {
        pr_got[3] = HD_NEED; pr_adr[3] = (uint32_t)pt;
        hd_ptr = pt; hd_via = 4; hd_addr = hd_fix((uint32_t)pt, HD_NEED); hd_chunk = HD_NEED; return;
    }
    /* 4 — tmp_malloc */
    pt = tmp_malloc(HD_NEED);
    if (pt) {
        pr_got[4] = HD_NEED; pr_adr[4] = (uint32_t)pt;
        hd_ptr = pt; hd_via = 5; hd_addr = hd_fix((uint32_t)pt, HD_NEED); hd_chunk = HD_NEED; return;
    }
    /* 5 — srm_malloc */
    pt = srm_malloc(HD_NEED);
    if (pt) {
        pr_got[5] = HD_NEED; pr_adr[5] = (uint32_t)pt;
        hd_ptr = pt; hd_via = 6; hd_addr = hd_fix((uint32_t)pt, HD_NEED); hd_chunk = HD_NEED; return;
    }
}
static uint32_t hd_ch0[12], hd_ch1[12];
static uint32_t hd_list[] = { 0xC0F04A08u, 0u, 0xC0F04A10u, 0u, 0xFFFFFFFFu };

/* ══ R048: SetEDmac hook — adresu nelze drzet z pollu ═══════════════════════
 * R047 vypsal cely kanal: `C0F04A00` ma JEDINOU adresu na `+0x08` a Canon ji
 * PREPISUJE KAZDY SNIMEK (stridani `edff120` / `13fff120`). Reassert z pollu
 * by tedy nikdy nestihl — u EDMAC#24 to proto taky bezelo v hooku
 * ([[project_MILNIK3_edmac24_redirect_works_2026_08_25]], `subs=3054`).
 *
 * Chokepoint je pojmenovana Canonova funkce. Syrovy disasm `SetEDmac`
 * (ROM predloha 0xFFA02DB8, bezi z RAM 0xFFA02DB8 - RAM_OFFSET 0xFF9F07C0):
 *     push {...} ; mov r4,r0 ; mov r5,r1 ; mov r6,r2 ; mov r7,r3
 *     ldr r1,[pc,-0x228]      ; r1 = tabulka bazi (RAM 0x00022A54)
 *     mov r0,r4,asr #4        ; r0 = ch>>4
 *     ldr r0,[r1,r0,lsl #2]   ; r0 = tbl[ch>>4]
 *     and r1,r4,#0xF          ; r1 = ch&0xF
 *     add r0,r0,r1,lsl #8     ; baze = tbl[ch>>4] + (ch&0xF)<<8
 * ⇒ **r0 = kanal, r1 = adresa.**
 *
 * Cislo kanalu je ODVOZENE, ne hadane — formule sedi na tri nezavisle znama:
 *     ch  9 -> 0xC0F04900   (EDMAC#9,  reference_edmac_reg_map_rom)
 *     ch 24 -> 0xC0F26800   (EDMAC#24, MILNIK3)
 *     ch 10 -> 0xC0F04A00   (nas HD develop-OUT, zmereno dnes)
 * ⇒ **HD develop-OUT = EDMAC kanal 10.**
 *
 * ORIG instrukce se NEHADA — cte se za behu z RAM (RAM kopie se pri bootu
 * relokuje a muze byt uz patchnuta; lekce z DM hooku, R021/R026). */
#define SED_ADDR 0x000125F8u        /* 0xFFA02DB8 - RAM_OFFSET 0xFF9F07C0 */
#define SED_CH   10u
#define SED_RING 12
static int sed_ret = -1;
static uint32_t sed_orig = 0;
static volatile uint32_t sed_hits = 0, sed_ch10 = 0, sed_subs = 0, sed_seen = 0;
static volatile uint32_t sed_szsub = 0, sed_sseen = 0;
static uint32_t sed_sp = 0;
static uint32_t sed_st[SED_RING][8];
static uint32_t sed_c[SED_RING], sed_a[SED_RING], sed_ms[SED_RING];

static void sed_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    sed_hits++;
    uint32_t ch = regs[0];
    /* ═══ B1237 — HISTOGRAM KANALU: crosscheck mapovani 5D3 <-> EOSM ═══════
     * Otazka usera: „mame edmac24 i edmac9 i na 5D3? je to crosschecknute?"
     * Tvrde overeny je zatim JEN kanal `0x18` (shoda v argumentu `r4[0xd]`,
     * priznaku `0x40000000`, poli `struct+0x20` a v doloženém efektu na
     * `C0F26810`). NEOVERENE je, jestli 5D3 pouziva i kanaly **9** a **8**,
     * ktere na EOSM nesou tutez praci — a tim padem jestli `0x18` plni na 5D3
     * OBE role, nebo jen jednu.
     * ⇒ Tenhle histogram to rozhodne: zaznamena KAZDY kanal, ktery `SetEDmac`
     *   za behu dostane, kolikrat, s jakym priznakem a s jakym prvnim `r2`.
     *   Kdyz se 9 ani 8 neobjevi, 5D3 je opravdu nema a `0x18` nese obe role.
     * Ciste mereni, zadny zapis. */
    if (ch < 32u) {
        if (!sedh_n[ch]) { sedh_r2[ch] = regs[2]; sedh_fl[ch] = regs[3]; }
        sedh_n[ch]++;
    }
    /* B1229: kanal 24 (0x18) — ROM ho v `LVx1_StartPreproPath` programuje
     * VICKRAT (Hiv H1st/H2nd), takze adresu menime uvnitr Canonova `SetEDmac`,
     * at stop/start kolem toho udela on sam (tataz uvaha jako R052 u ch10). */
    /* ═══ B1232 — SPRAVNE KANALY: 0x18 / 0x12 / 0x0B, NE devitka ══════════
     * Porovnani obou ROM (2026-08-30):
     *   EOSM `LVx5_StartMem1Edmac`:  SetEDmac(**9**,…,struct=0x5974C,0x40000000)
     *                               SetEDmac(**8**,…,struct=0x596F4)
     *     ⇒ Bilaluv `EDMAC_9_Vertical_1 = 0x5976C = struct9 + **0x20**`
     *              `EDMAC_9_Vertical_2 = 0x5979C = struct9 + 0x50`
     *   5D3 `LVx1_StartMem1Edmac`:   SetEDmac(**0x18**,…), SetEDmac(**0x12**,…),
     *                               SetEDmac(**0x0B**,…)  — **zadna 9 ani 8**
     * ⇒ „EDMAC#9" je cislo specificke pro EOSM. Ekvivalent na 5D3 jsou tyhle tri
     *   kanaly. Rozlozeni struktury je ale STEJNE: nas zachyt ch 0x18 mel svisly
     *   rozmer na `+0x20` (slovo[8] = 0x525) — presne jako Bilaluv `_1`.
     * ⇒ [[project_B1232_edmac9_je_EOSM_specificke_2026_08_30]] */
    /* B1234: zuzeno zpet na **jen `0x18`**. V B1233 substituce zasahla i `ch0B`
     * (`ch0B=1`), jehoz struktura `@0x32594` ma na `+0x20` hodnotu `0xDF` (223),
     * ne 1317 — tedy jsme mu prepsali neco jineho, nez jsme chteli. Kanaly
     * `0x12`/`0x0B` se vrati, az bude jejich pole overene, ne driv. */
    /* ═══ B1240 — HD develop-OUT (ch 0x0A): TATAZ TECHNIKA, spravny kanal ═══
     * B1239: `C0F11394 = 2340` dosedl a LV zila — ale **obraz se nezmenil**,
     * spodek porad rozsypany buffer. Radky tedy nepribyly.
     *
     * Duvod je videt v logu: **`hdsz = C0F04A10 = 0x04FA0EE0` cely beh**
     * = **1274 radku** x 3808 B. Develop tedy porad zapisuje jen 1274 radku
     * do bufferu — a presne tolik sceny je videt (1274/2340 = hornich ~54 %).
     * Deklarace uz mluvi o 2340 vsude, ale **produkce je porad 1274**.
     *
     * `C0F04A10` jsme zkouseli zvednout OSMI cestami (R047–R057) a zadna
     * nevysla; B1223 ukazal, ze jeho RAM deskriptor je jen zrcadlo.
     * ⇒ Ale ted uz mame techniku, ktera na EDMAC funguje a je overena:
     *   **struktura predana do `SetEDmac`, pole `+0x20`, klicovane hodnotou**
     *   (Bilaluv `EDMAC_9_Vertical` = `struct+0x20`; u nas dosedlo na ch `0x18`,
     *   `C0F26810` 0x0525_0010 -> 0x0961_0010).
     * ⇒ [[project_B1232_edmac9_je_EOSM_specificke_2026_08_30]]
     *
     * HD develop-OUT je kanal **`0x0A`** ([[reference_setedmac_kanal_10_2026_08_29]],
     * histogram B1238: `cha` = 11 volani). Cil je **2340** = tolik, kolik uz
     * hlasi `11394`/`1155C`, tedy koherentne s develop stranou (ne 2401). */
    /* ═══ B1242 — ch0A: DODAT STRUKTURU, KTEROU CANON NEPOSILA ════════════
     * Z ROM (`FUN_ffa02c84`, worker `SetEDmac`) je mapovani jiste:
     *     base+0x0C = p3[9]  | p3[10]<<16      base+0x10 = p3[6] | **p3[8]**<<16
     *     base+0x14 = p3[5]  | p3[7] <<16      base+0x18 = p3[1]
     *     base+0x1C = p3[3]                    base+0x20 = p3[0]
     *     base+0x24 = p3[2]                    base+0x28 = p3[4]
     * ⇒ **pocet radku = `p3[8]` = struktura +0x20** — presne to, co jsme nasli
     *   empiricky u ch `0x18` (`+0x18=0x10`, `+0x20=0x525` -> `C0F26810 =
     *   0x0525_0010`, sedi na bit). Crosscheck ROM x mereni **souhlasi**.
     *
     * A hlavne, prvni radek workeru: **`if (param_3 != NULL)`**. Kdyz je
     * struktura NULL, cely blok velikosti se **PRESKOCI** — nastavi se jen
     * adresa a priznaky. Histogram B1238 ukazal pro `cha` prave `r2=0`.
     * ⇒ **Proto osm pokusu (R047–R057) i B1240 selhalo: velikost ch0A se pres
     *   `SetEDmac` vubec neposila.** Nebylo co substituovat.
     *
     * Reseni: strukturu **dodame my**. Slozime ji ze ZIVEHO deskriptoru
     * (rozlozime `base+0x0C..0x28` zpet na `p3[]` podle mapovani vyse),
     * zmenime jedine `p3[8]` na 2340 a predame Canonovi. Descriptor pak zapise
     * jeho vlastni worker — tedy uvnitr jeho stop/start, ne do bezicího kanalu
     * (to bylo poucení z R052). */
    if (E24_ON && ch == 0x0Au) {
        uint32_t st = regs[2];
        /* B1243: `r2 = [0, 0x24BD38, 0, 0]` ⇒ Canon strukturu NEKDY posila
         * a nekdy ne. Nase jednorazova nahrada na NULL volani se proto dala
         * prepsat pozdejsim volanim s jeho vlastni strukturou (porad 1274).
         * ⇒ Resime OBE cesty a **bez jednorazovosti**:
         *   a) `r2 != 0` — patchneme primo v jeho strukture pole `+0x20`
         *      (= `p3[8]`, index potvrzeny z ROM ve `FUN_ffa02c84`),
         *   b) `r2 == 0` — dodame vlastni, jako dosud.
         * Klicovano hodnotou (jen kdyz tam sedi soucasny pocet radku). */
        if (st != 0u && decl_gate() && st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
            uint32_t natyn = (uint32_t)shamem_read(0xC0F04A10u) >> 16;
            if (natyn && natyn != 2340u && (uint32_t)MEM(st + 0x20u) == natyn) {
                MEM(st + 0x20u) = 2340u;
                hd10_sub++;
            }
        }
        /* ═══ B1244 — PODSTRCENA STRUKTURA VYPNUTA ════════════════════════
         * Duvody dva, oba z mereni:
         *  1) `subs=2 hotovo=2` ⇒ obe substituce sly z NULL vetve a `hdsz`
         *     se PRESTO nezmenil ⇒ tudy registr neplnime.
         *  2) User hlasi novy **warning na obrazovce** presne v kole, kdy jsme
         *     zacali Canonovi predavat ukazatel do NASI pameti (`hd10_st`).
         *     Podstrkovat cizimu workeru vlastni buffer je riziko, ktere se
         *     nevyplati drzet zapnute, kdyz to navic nefunguje.
         * ⇒ Nejdriv PRECIST, co Canon ve sve strukture opravdu ma. */
        if (0 && st == 0u && decl_gate()) {
            uint32_t r0C = (uint32_t)shamem_read(0xC0F04A0Cu);
            uint32_t r10 = (uint32_t)shamem_read(0xC0F04A10u);
            uint32_t r14 = (uint32_t)shamem_read(0xC0F04A14u);
            if ((r10 >> 16) && (r10 >> 16) != 2340u) {
                hd10_st[9]  = r0C & 0xFFFFu;   hd10_st[10] = r0C >> 16;
                hd10_st[6]  = r10 & 0xFFFFu;   hd10_st[8]  = 2340u;   /* <<< radky */
                hd10_st[5]  = r14 & 0xFFFFu;   hd10_st[7]  = r14 >> 16;
                hd10_st[1]  = (uint32_t)shamem_read(0xC0F04A18u);
                hd10_st[3]  = (uint32_t)shamem_read(0xC0F04A1Cu);
                hd10_st[0]  = (uint32_t)shamem_read(0xC0F04A20u);
                hd10_st[2]  = (uint32_t)shamem_read(0xC0F04A24u);
                hd10_st[4]  = (uint32_t)shamem_read(0xC0F04A28u);
                regs[2] = (uint32_t)&hd10_st[0];
                hd10_sub++; hd10_done++;
            }
        }
        /* B1241: histogram v B1238 ukazal `cha: r2=0` ⇒ podezreni, ze `SetEDmac`
         * pro tenhle kanal dostava strukturu NULL (nebo ji ma jinde). Zaznamename
         * VSECHNA `r2` a jestli hradlo vubec proslo — bez toho hadame. */
        if (hd10_calls < 4u) hd10_r2[hd10_calls] = st;
        /* B1244: zachytit OBSAH Canonovy struktury (bez hradla, cteni).
         * Hleda se, kde v ni lezi soucasny pocet radku — `+0x20` to nebylo. */
        if (st >= 0x1000u && st < 0x50000000u && !(st & 3u) && hd10_ncap < 2u) {
            for (int k = 0; k < 16; k++)
                hd10_cw[hd10_ncap][k] = (uint32_t)MEM(st + 4u * (uint32_t)k);
            hd10_ca[hd10_ncap] = st; hd10_ncap++;
        }
        hd10_calls++;
        if (decl_gate()) hd10_gate++;
        uint32_t natyn = (uint32_t)shamem_read(0xC0F04A10u) >> 16;   /* 1274 */
        if (decl_gate() && natyn && natyn != 2340u &&
            st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
            if (!hd10_cap) {
                for (int k = 0; k < 16; k++) hd10_w[k] = (uint32_t)MEM(st + 4u*(uint32_t)k);
                hd10_addr = st; hd10_cap = 1;
            }
            for (int k = 0; k < 32; k++) {
                uint32_t a = st + 4u * (uint32_t)k;
                uint32_t w = (uint32_t)MEM(a);
                if (w == natyn) { MEM(a) = 2340u; hd10_sub++; }
                else if ((w >> 16) == natyn && (w & 0xFFFFu) < 0x2000u) {
                    MEM(a) = (2340u << 16) | (w & 0xFFFFu); hd10_sub++;
                }
            }
        }
    }

    if (E24_ON && ch == 0x18u) {
        e24_sed_seen++;
        /* redirect adresy patri JEN produkcnimu kanalu 24 */
        if (E24_REDIR_ADDR && ch == 0x18u && decl_gate() && regs[1] != E24_ADDR) { regs[1] = E24_ADDR; e24_sed_sub++; }

        /* ═══ B1230 — VELIKOST take uvnitr `SetEDmac`, ne pres engio ════════
         * B1229 zmeril: `C0F26810` **se pres engio ani pair-list NEPISE ANI
         * JEDNOU** (`size seen=0`), zatimco adresa sla pres `SetEDmac(0x18)`
         * (`sub=2281`, `26808 = 188F800` — redirect dosedl). Velikost tedy
         * plni Canon **z te struktury v `r2`**, ne zapisem do registru.
         * ⇒ Bilal ji na svych telech substituuje v engio listu
         *   (`data == 0xC0F2680C`, `*(uint32_t*)(regs[1]+4)`); na 5D3 ta cesta
         *   NEEXISTUJE a musi se to udelat tady.
         *
         * Rozlozeni struktury NEZNAME ⇒ **nehada se offset, klicuje se HODNOTOU**
         * (tataz technika jako te2 R044 a `hd_slot`): projede se prvnich 16 slov
         * a nahradi se to, jehoz horni pulka se rovna SOUCASNEMU poctu radku
         * (`shamem_read(C0F26810) >> 16`, nativne `0x525` = 1317). Spodni bity
         * zustavaji Canonovy. Prvni struktura se zaroven vypise, aby pristi kolo
         * vedelo, kde to pole je, i kdyby klicovani minulo. */
        if (decl_gate()) {
            uint32_t st = regs[2];
            uint32_t natyn = (uint32_t)shamem_read(0xC0F26810u) >> 16;
            uint32_t tgt   = prod_v();
            /* ═══ B1231 — VIC UKAZATELU A SIRSI KLICOVANI ═════════════════
             * B1230: klicovani `hi16 == 1317` nenaslo nic (`size sub=0`).
             * Vypsana struktura `@0x325C0` byla `0 0 0 0 0 410 410 0 0 3 0 0`
             * — **zadne 1317 ani 16**, tedy to nebyla ta prava. Zachytavali
             * jsme totiz JEN PRVNI volani, a `LVx1_StartPreproPath` vola
             * `SetEDmac(0x18,…)` **vickrat** (Hiv H1st / H2nd, ruzne
             * `param_1[0xc]` / `[0xd]`) — kazde s jinym `r2`.
             * ⇒ Zachytavaji se **az 4 RUZNE ukazatele** po 16 slovech.
             *
             * A klicuje se **tremi tvary** naraz, at neuhadneme spatny:
             *   a) cele slovo == soucasne `C0F26810` (0x05250010)
             *   b) horni pulka == pocet radku (1317)
             *   c) holé slovo == 1317 (nezabalene pole `yb`)
             * Nahrazuje se vzdy jen svisly rozmer, spodni bity zustavaji. */
            if (st >= 0x1000u && st < 0x50000000u && !(st & 3u)) {
                int known = 0;
                for (uint32_t q = 0; q < e24_np; q++) if (e24_pp[q] == st) known = 1;
                if (!known && e24_np < 4u) {
                    e24_pp[e24_np] = st; e24_pc[e24_np] = ch;
                    for (int k = 0; k < 16; k++)
                        e24_pw[e24_np][k] = (uint32_t)MEM(st + 4u * (uint32_t)k);
                    e24_np++;
                    if (!e24_st_cap) { e24_st_addr = st; e24_st_cap = 1;
                        for (int k = 0; k < 12; k++) e24_st[k] = (uint32_t)MEM(st + 4u*(uint32_t)k); }
                }
                uint32_t nat26810 = (uint32_t)shamem_read(0xC0F26810u);
                if (tgt && natyn && natyn != tgt) {
                    for (int k = 0; k < 32; k++) {
                        uint32_t a = st + 4u * (uint32_t)k;
                        uint32_t w = (uint32_t)MEM(a);
                        if (w == nat26810) {                       /* a) cele slovo */
                            MEM(a) = (tgt << 16) | (w & 0xFFFFu); e24_s_sub++;
                        } else if ((w >> 16) == natyn && (w & 0xFFFFu) < 0x1000u) {
                            MEM(a) = (tgt << 16) | (w & 0xFFFFu); e24_s_sub++;   /* b) */
                        } else if (w == natyn) {                   /* c) holé pole */
                            MEM(a) = tgt; e24_s_sub++;
                            if (ch == 0x18u) e24_c18++; else if (ch == 0x12u) e24_c12++; else e24_c0b++;
                        }
                    }
                }
            }
        }
    }
    if (ch != SED_CH) return;
    sed_ch10++;
    if (sed_seen < SED_RING) {
        sed_c[sed_seen]  = ch;
        sed_a[sed_seen]  = regs[1];
        sed_ms[sed_seen] = (uint32_t)get_ms_clock();
        sed_seen++;
    }
    /* R052: prepisujeme kanal JEN tady, uvnitr Canonova SetEDmac, aby stop/start
     * kolem toho udelal Canon sam. R047-R051 psaly `C0F04A08`/`C0F04A10` z pollu,
     * tedy ZA BEHU kanalu — a presne pres ten zapis sel `C0F04A00` ze 4 na 1
     * (obraz tekl -> stoji). Tady se do bezicího kanálu nesahá.
     * Armuje se uz od zivého 1x3 (ne az od `sz_on`) — v R048/R051 probehla vsechna
     * volani `SetEDmac(ch10)` DRIV, nez se sada nasadila, proto bylo `subs=0`.
     *
     * VELIKOST: `r2` je struktura, ze ktere Canon plni `+0x10`. Jeji rozlozeni
     * NEZNAME, takze se NEHADA — projede se prvnich 12 slov a nahradi se to,
     * ktere se rovna SOUCASNE hodnote `0x04FA0EE0` (1274 x 3808). Klicovani
     * HODNOTOU, ne offsetem. Prvni struktury se zaroven vypisou, at pristi kolo
     * uz vi, kde to pole je. */
    /* R054: substituce se presunula do `engio_hook` (R053: kanal se programuje
     * VYHRADNE jednoregistrovymi zapisy). Tady uz jen merime, aby byla jedna
     * cesta na jeden mechanismus a nemichaly se dva zdroje zmeny. */
    if (0 && hd_addr && te2_n) {
        regs[1] = hd_addr;
        sed_subs++;
        uint32_t sp = regs[2];
        /* R053: puvodni horni mez 0x20000000 byla MOJE domnenka a struktura pod ni
         * nespadla (`sed_sseen=0`, zadny SEDst radek) ⇒ test velikosti vubec
         * neprobehl. Rozsirujeme na 0x50000000, aby se vesel i uncacheable alias
         * `0x4xxxxxxx` — tentyz, jaky nam vraci alokator. Zarovnani na 4 B se
         * kontroluje, at se necte z nezarovnane adresy. */
        sed_sp = sp;
        if (sp >= 0x1000u && sp < 0x50000000u && !(sp & 3u)) {
            if (sed_sseen < SED_RING)
                for (int j = 0; j < 8; j++) sed_st[sed_sseen][j] = (uint32_t)MEM(sp + 4u*(uint32_t)j);
            for (int j = 0; j < 12; j++) {
                if ((uint32_t)MEM(sp + 4u*(uint32_t)j) == 0x04FA0EE0u) {
                    MEM(sp + 4u*(uint32_t)j) = 0x09240EE0u;
                    sed_szsub++;
                }
            }
            if (sed_sseen < SED_RING) sed_sseen++;
        }
    }
}

/* ══ R055: ŽIVÝ SKEN PAMĚTI EEKO — najit, kde lezi geometrie HD bufferu ══════
 * R054 zmeril, ze `C0F04A08` se za cely beh zapise JEDNOU a `C0F04A10` NIKDY,
 * a pritom se `hdadr` i `hdsz` porad meni ⇒ kanal programuje **EEKO**, ne ICU
 * (tentyz podpis jako `C0F11548` v R042).
 * A ROM ty hodnoty neobsahuje vubec (`0x04FA0EE0`, `(1274,3808)`, ani hole `3808`
 * = 0 vyskytu) ⇒ pocitaji se za behu a lezi nekde v EEKO pameti.
 *
 * Jediny mechanismus, ktery kdy na EEKO stavu zabral, je ZAPIS DO JEHO PAMETI
 * (te2 cache, R044). Takze se to hleda uplne stejne, jako se nasly te2 radky:
 * projet `0x01E00000..0x01E90000` a najit
 *   1 = zive `C0F04A10` (velikost)   2 = zive `C0F04A08` (adresa)
 *   3 = dvojice 1274 nasledovana 3808
 * Skenuje se JEDNOU, pri prvnim zivem 1x3 X1, a v NATIVNIM stavu (vsechny paky
 * jsou v tomhle kole vypnute), aby se nasly Canonovy vlastni hodnoty. */
/* ══ R056: SKEN ROZSIREN DO ICU RAM ═════════════════════════════════════════
 * R055 projel celou pamet EEKO (`0x01E00000..0x01E90000`) a nenasel NIC — ani
 * velikost, ani adresu, ani dvojici 1274/3808. Tim padla jedina noha pod zaverem
 * R054, ze kanal programuje EEKO ⇒ [[project_R055_sken_EEKO_nic_a_korekce_2026_08_29]].
 *
 * Vsechny deskriptory, ktere jsme kdy nasli, lezi v ICU RAM:
 *   0x45620 param struktura · 0x45560 cesta · 0x38B58 controller · 0x56970 geom blok
 * ⇒ hledame tam, obema rozsahy najednou.
 *
 * Klice (3. je novy, obecnejsi — ulozeny tvar muze byt „minus jedna"):
 *   1 = zive C0F04A10        2 = zive C0F04A08
 *   3 = slovo, jehoz horni pulka je 1274 nebo 1273  (pocet radku)
 *   4 = dvojice 1274 nasledovana 3808 */
#define SCAN_RING 16
static volatile uint32_t sc_done = 0, sc_n = 0, sc_c1 = 0, sc_c2 = 0, sc_c3 = 0, sc_c4 = 0;
static uint32_t sc_a[SCAN_RING], sc_k[SCAN_RING], sc_w[SCAN_RING][4];
static uint32_t sc_sz = 0, sc_ad = 0, sc_t = 0, sc_ms = 0;
static const uint32_t sc_rng[2][2] = {
    { 0x00001000u, 0x00100000u },   /* ICU RAM — tam bydli vsechny nase deskriptory */
    { 0x01E00000u, 0x01E90000u },   /* EEKO — v R055 prazdne, drzime pro uplnost */
};

static void hd_scan(void)
{
    uint32_t t0 = (uint32_t)get_ms_clock();
    sc_sz = (uint32_t)shamem_read(0xC0F04A10u);
    sc_ad = (uint32_t)shamem_read(0xC0F04A08u);
    sc_t  = t0;
    for (int r = 0; r < 2; r++) {
        for (uint32_t a = sc_rng[r][0]; a < sc_rng[r][1]; a += 4) {
            uint32_t v = (uint32_t)MEM(a);
            uint32_t kind = 0;
            if (sc_sz && v == sc_sz)                    { kind = 1; sc_c1++; }
            else if (sc_ad && v == sc_ad)               { kind = 2; sc_c2++; }
            else if ((v >> 16) == 1274u || (v >> 16) == 1273u) { kind = 3; sc_c3++; }
            else if (v == 1274u && (uint32_t)MEM(a + 4u) == 3808u) { kind = 4; sc_c4++; }
            if (kind && sc_n < SCAN_RING) {
                sc_a[sc_n] = a; sc_k[sc_n] = kind;
                for (int j = 0; j < 4; j++) sc_w[sc_n][j] = (uint32_t)MEM(a - 4u + 4u*(uint32_t)j);
                sc_n++;
            }
        }
    }
    sc_ms  = (uint32_t)get_ms_clock() - t0;
    sc_done = 1;
}

/* ═══ B1222 — VYPIS OKOLI KANDIDATU + DOSAZENI DO PREDLOH ═════════════════
 * User 2026-08-30: „My tam pak právě musíme dosazovat 2340 a nechat to dopočítat,
 * stejně jako to dělal Bilal."
 *
 * B1221 nasel v Canonove RAM 238 vyskytu nativnich hodnot a tri tridy kandidatu
 * ⇒ [[project_B1221_mapa_nativnich_hodnot_2026_08_30]]. Tenhle beh dela dvoje:
 *
 * 1) `ctx_dump()` — vypise OKOLI kazdeho kandidata (hranice struktury).
 *    Te2 v R044 potreboval radky 5–9, ne jeden ⇒ bez znalosti hranic je
 *    dosazeni neuplna sada ([[feedback_deadend_incomplete_set_lens]]).
 *    **Zapisuje se na kartu PRVNI**, jeste pred jakoukoli substituci — kdyby
 *    LV zamrzla, data mame.
 * 2) `sub_apply()` — teprve pak dosadi cilove hodnoty do predloh.
 *
 * ⚠️ Substituce je KLICOVANA HODNOTOU: prepise se jen slovo, ktere se rovna
 * ocekavane NATIVNI hodnote. Slepy zapis na pevnou adresu uz jednou shodil
 * stavovy struct na nuly (R012/R013) — tohle to vylucuje.
 * ⚠️ Adresy se NEHARDKODUJI: hleda se VZOR v okne, takze to prezije i posun. */
#define CTX_ON     1
#define SUB_HD     0     /* B1223: VYPNUTO — deskriptor 0x1C2F5x je ZRCADLO, ne zdroj.
                          * Reassert z hooku (~380 Hz) hodnotu UDRZEL (jen 12 oprav
                          * za 20 s), a `C0F04A10` se presto nehnul ⇒ registr se
                          * odtud neplni. Tataz trida jako `0xE716C` v R057.
                          * Me tvrzeni „Canon to prepisuje kazdy snimek" NEPLATILO. */
#define SUB_E8     0     /* B1225: VYPNUTO. Ta „tabulka" BYLA te2 (TE2_BASE+5*0xE8
                          * = 0x01E4C9B4) a menili jsme jen `V_in`, poměr nechali
                          * na 640/637 ⇒ NEUPLNA SADA, presne ta past
                          * ([[feedback_deadend_incomplete_set_lens]]).
                          * R044 menil V_in 2340 **i** pomer 64/117. Ted merime. */

#define NAT_V      1274u
#define TGT_V      2340u
#define NAT_HDSZ   0x04FA0EE0u   /* 1274 radku x 3808 B */
#define TGT_HDSZ   0x09240EE0u   /* 2340 radku x 3808 B */
#define NAT_HDSZ1  0x04F90EE0u   /* tataz s V-1 */
#define TGT_HDSZ1  0x09230EE0u

static const uint32_t ctx_a[][2] = {
    { 0x001C2F00u, 0x001C3000u },   /* 1) V_total + hdsz predloha  <- NOVE UZEMI */
    { 0x01E4C900u, 0x01E4CD00u },   /* 2) EEKO tabulka krok 0xE8 */
    { 0x01E4C280u, 0x01E4C400u },   /* te2 pro srovnani (znama, funkcni) */
    { 0x00032580u, 0x00032880u },   /* 3) RAM kopie engio listu */
    { 0x0005E500u, 0x0005E580u },
    { 0x0038C980u, 0x0038CA80u },
    { 0x00033C00u, 0x00033E00u },   /* predloha C0F06804 z B1220 */
};
#define CTX_N (sizeof(ctx_a)/sizeof(ctx_a[0]))

static volatile int      ctx_done = 0;
static volatile uint32_t hd_sub = 0, hd_rev = 0, e8_sub = 0, e8_rev = 0, e8_rows = 0;

/* ═══ B1224 — ZIVA PER-MODE KONFIGURACE: JIT ZA UKAZATELEM ════════════════
 * B1223: pri 3x3 -> 1x3 se v RAM zmeni **~200 ukazatelu** z rodiny `0xA5xxxx`
 * na `0xB7Axxx` — v master tabulce presne `0x032574` a `0x03258C`. Ukazatele
 * na ROM listy se pritom nemeni vubec.
 * ⇒ Canon geometrii NEPREPISUJE. **Prepne se na jiny, uz hotovy konfiguracni
 *   blok.** To je Bilalova trida paky (select/toggle among configuration)
 *   ⇒ [[project_B1223_selektor_je_cely_blok_2026_08_30]].
 * A vysvetluje 33 kol neuspechu: menili jsme KOPII, ne VYBER.
 *
 * Cil ukazatele `0xB7A700` lezi na **11,5 MB** — vsechny nase skeny sly nejvys
 * do 4 MB, takze tam nikdy nikdo nekoukal. Uz potreti je hlavni nalez za
 * hranici skenu (B1220 nad 1 MB, B1221 `0x1C2F5x`, ted 11,5 MB).
 *
 * ⚠️ Ukazatel se CTE ZA BEHU — blok se pri kazdem bootu muze alokovat jinam,
 * hardkodovat `0xB7A700` by bylo tipovani. Cil se navic overi (zarovnani
 * a rozumny rozsah), aby se necetla nesmyslna adresa. */
#define SEL_P1 0x00032574u
#define SEL_P2 0x0003258Cu
static volatile uint32_t sel_p1 = 0, sel_p2 = 0;
static volatile int sel_b = 0, sel_n = 0;

static int sel_ok(uint32_t p) { return p && !(p & 3) && p > 0x00100000u && p < 0x20000000u; }

static void sel_dump(const char *tag)
{
    uint32_t p1 = (uint32_t)MEM(SEL_P1), p2 = (uint32_t)MEM(SEL_P2);
    sel_p1 = p1; sel_p2 = p2;
    if (!sel_ok(p1)) return;
    FILE *f = FIO_CreateFile(log_path(tag));
    if (!f) return;
    static char b[4096]; int bl = 0;
    bl = snprintf(b, sizeof(b),
        "# B1224 ziva per-mode konfigurace za ukazatelem, rezim=%s\n"
        "# p1(%x)=%x  p2(%x)=%x\n", tag,
        (unsigned)SEL_P1,(unsigned)p1,(unsigned)SEL_P2,(unsigned)p2);
    uint32_t lo = p1 - 0x100u, hi = p1 + 0x700u;
    for (uint32_t a = lo; a < hi; a += 32) {
        int n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
            "%x: %x %x %x %x %x %x %x %x\n", (unsigned)a,
            (unsigned)MEM(a),    (unsigned)MEM(a+4),  (unsigned)MEM(a+8),  (unsigned)MEM(a+12),
            (unsigned)MEM(a+16), (unsigned)MEM(a+20), (unsigned)MEM(a+24), (unsigned)MEM(a+28));
        bl += n;
        if (bl > (int)sizeof(b) - 160) { FIO_WriteFile(f, b, bl); bl = 0; }
    }
    if (bl) FIO_WriteFile(f, b, bl);
    FIO_CloseFile(f);
}

/* ═══ B1223 — RAM KOPIE MASTER TABULKY, V OBOU REZIMECH ═══════════════════
 * B1222 nasla, ze ROM master tabulka engio listu (`0xFFA22E94`, jejiz baze
 * NENI v ROM ani jednou jako literal a `x-ref` vraci 0 i na `rom1_deep`)
 * ma **RAM KOPII na `0x000326D4`, shoda 9/9** — a RAM je zapisovatelna.
 * ⇒ [[project_B1222_ram_kopie_master_tabulky_2026_08_30]]
 *
 * Tenhle blok ji vypise **DVAKRAT: jednou ve 3x3 a jednou v 1x3**. Rozdil
 * rekne, **ktery index tabulky odpovida kteremu rezimu** — a to je presne
 * ta trida paky, kterou Bilal popsal jako „function which select/toggle
 * among YUV configuration" ([[reference_bilal_selektor_konfigurace_5d3_2026_08_29]]):
 * neprepisovat hodnoty, ale prepnout VYBER.
 *
 * 3x3 vypis se dela HNED pri prvnim zivem 3x3 vzorku (okno je jen ~1,7 s
 * a fixni delay uz nam dvakrat minul — R010, B1220). */
#define MT_LO 0x00032400u
#define MT_HI 0x00032800u
static volatile int mt_b = 0, mt_n = 0;

static void mt_dump(const char *tag)
{
    FILE *f = FIO_CreateFile(log_path(tag));
    if (!f) return;
    static char b[4096]; int bl = 0;
    bl = snprintf(b, sizeof(b), "# B1223 RAM kopie master tabulky, rezim=%s\n", tag);
    for (uint32_t a = MT_LO; a < MT_HI; a += 32) {
        int n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
            "%x: %x %x %x %x %x %x %x %x\n", (unsigned)a,
            (unsigned)MEM(a),    (unsigned)MEM(a+4),  (unsigned)MEM(a+8),  (unsigned)MEM(a+12),
            (unsigned)MEM(a+16), (unsigned)MEM(a+20), (unsigned)MEM(a+24), (unsigned)MEM(a+28));
        bl += n;
        if (bl > (int)sizeof(b) - 160) { FIO_WriteFile(f, b, bl); bl = 0; }
    }
    if (bl) FIO_WriteFile(f, b, bl);
    FIO_CloseFile(f);
}

static void ctx_dump(void)
{
    if (!CTX_ON || ctx_done) return;
    FILE *f = FIO_CreateFile(log_path("CTX.TXT"));
    if (!f) { ctx_done = 1; return; }
    static char b[4096]; int bl = 0;
    bl = snprintf(b, sizeof(b),
        "# B1222 okoli kandidatu z B1221 (nativni stav, PRED substituci)\n"
        "# addr: w0 w1 w2 w3 w4 w5 w6 w7\n");
    FIO_WriteFile(f, b, bl); bl = 0;
    for (unsigned r = 0; r < CTX_N; r++) {
        int n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
                         "\n## %x..%x\n", (unsigned)ctx_a[r][0], (unsigned)ctx_a[r][1]);
        bl += n;
        for (uint32_t a = ctx_a[r][0]; a < ctx_a[r][1]; a += 32) {
            n = snprintf(b + bl, sizeof(b) - (unsigned)bl,
                "%x: %x %x %x %x %x %x %x %x\n", (unsigned)a,
                (unsigned)MEM(a),     (unsigned)MEM(a+4),  (unsigned)MEM(a+8),  (unsigned)MEM(a+12),
                (unsigned)MEM(a+16),  (unsigned)MEM(a+20), (unsigned)MEM(a+24), (unsigned)MEM(a+28));
            bl += n;
            if (bl > (int)sizeof(b) - 160) { FIO_WriteFile(f, b, bl); bl = 0; }
        }
    }
    if (bl) FIO_WriteFile(f, b, bl);
    FIO_CloseFile(f);
    ctx_done = 1;
}

/* Substituce — vzorem, ne adresou; a jen kdyz tam sedi NATIVNI hodnota. */
static void sub_apply(void)
{
    if (!ctx_done) return;                    /* NIKDY pred zapisem vypisu */

    if (SUB_HD && !hd_nslot) {                /* JEDNOU: najit vzorem a zapsat do slotu */
        for (uint32_t a = 0x001C2000u; a < 0x001C4000u && hd_nslot < HD_SLOTS; a += 4) {
            uint32_t w = (uint32_t)MEM(a);
            if (w == NAT_HDSZ)       { hd_slot[hd_nslot] = a; hd_want[hd_nslot] = TGT_HDSZ;  hd_nslot++; }
            else if (w == NAT_HDSZ1) { hd_slot[hd_nslot] = a; hd_want[hd_nslot] = TGT_HDSZ1; hd_nslot++; }
        }
        hd_sub = hd_nslot;                    /* od ted uz drzi hook, ne poll */
    }
    if (SUB_E8) {                             /* EEKO tabulka: vzor 1904 / 1274 / 1280 */
        uint32_t rows = 0;
        for (uint32_t a = 0x01E4C000u; a < 0x01E4D800u; a += 4) {
            if ((uint32_t)MEM(a) != 1904u) continue;
            if ((uint32_t)MEM(a + 0x0Cu) != 1280u) continue;
            uint32_t vi = (uint32_t)MEM(a + 0x08u);
            if (vi == NAT_V) { MEM(a + 0x08u) = TGT_V; if (e8_sub) e8_rev++; e8_sub++; rows++; }
            else if (vi == TGT_V) rows++;     /* uz nase, jen spocitat */
        }
        e8_rows = rows;
    }
}

/* ═══ B1221 — MAPA NATIVNICH HODNOT ═══════════════════════════════════════
 * User 2026-08-30: „Canon nikdy nestaví 2340 a obdobně, není to nativní
 * rozlišení. Musíme znát nativní rozlišení a hledat ty hodnoty právě. Jakmile
 * dohledáme všechna místa, tak by nám to mohlo něco napovědět. My tam pak právě
 * musíme dosazovat 2340 a nechat to dopočítat, stejně jako to dělal Bilal."
 *
 * ⇒ OTOCENI HLEDANI. Dosud jsme hledali CILOVE cislo (2340) — a nasli ho jen tam,
 * kde si ho ML samo spocitalo (`raw_info` @0xDA518, uvnitr ML core). Logicke:
 * Canon 2340 nikde nema, protoze to neni jeho rozliseni.
 * Hleda se proto **NATIVNI** hodnota — a hleda se **UPLNE**, vsechna mista.
 * Teprve pak se do nich dosadi nase cislo a necha se pipeline dopocitat.
 *
 * Nativni hodnoty se **CTOU ZA BEHU z registru**, nehadaji se (CLAUDE.md prav.4):
 *   C0F08184           -> V produkce            (nativ 1317)
 *   C0F38024  hi/lo    -> V/H okna              (1317 / 519)
 *   C0F11394  hi/lo    -> (V-1)/(H-1) develop   (1273 / 1903)
 *   C0F04A10  hi/lo    -> radky/bajty HD        (1274 / 3808)
 *   C0F06014           -> TimerB V_total        (2599)
 *   te2 radek          -> Vin/Vout              (1274 / 1280)
 * a k nim odvozene sousedy (+-1), protoze pipeline stridave uziva V a V-1.
 *
 * ⚠️ ROZSAH — opraveno proti B1220:
 *  - **`0x69500..0xDEB40` = ML core se VYRADI** (RESTARTSTART + velikost
 *    autoexec.bin). V B1220 tvorilo 21 % nalezu = samokontaminace.
 *  - **rozsiruje se nad `0x100000`**, kam sken nikdy nedosahl: `edo_hook` chytil
 *    Canonovy buffery na `0x17CBAC` a `0x24BCA4` ⇒ Canonova RAM tam pokracuje.
 *  - modulovy heap lezi hned nad ML core ⇒ hlasi se `&nv_n` a cely jeho region
 *    se da pri vyhodnoceni odecist (`MOJE:` radek). */
#define NV_ON      1
#define NV_MAXHIT  20000u
#define NV_NVAL    24u
#define ML_LO      0x00069500u
#define ML_HI      0x000DEB40u

static const uint32_t nv_rng[3][2] = {
    { 0x00001000u, 0x00069500u },   /* pod ML core */
    { 0x000DEB40u, 0x00400000u },   /* nad ML core az 4 MB — vc. 0x17CBAC/0x24BCA4 */
    { 0x01E00000u, 0x01E90000u },   /* EEKO */
};

static uint32_t nv_val[NV_NVAL];        /* hledane nativni hodnoty */
static const char *nv_src[NV_NVAL];     /* odkud kazda pochazi */
static volatile uint32_t nv_n = 0, nv_hits = 0, nv_ms = 0, nv_capped = 0;
static volatile int nv_done = 0;

static void nv_add(uint32_t v, const char *src)
{
    if (!v || v > 0x10000u) return;              /* jen rozumne rozmery */
    for (uint32_t i = 0; i < nv_n; i++) if (nv_val[i] == v) return;
    if (nv_n >= NV_NVAL) return;
    nv_val[nv_n] = v; nv_src[nv_n] = src; nv_n++;
}

static void nv_scan(void)
{
    if (!NV_ON || nv_done) return;
    uint32_t t0 = (uint32_t)get_ms_clock();

    /* 1) posbirat nativni hodnoty ZE ZIVYCH REGISTRU */
    uint32_t r;
    r = (uint32_t)shamem_read(0xC0F08184u);  nv_add(r, "08184 V");      nv_add(r+1u, "08184 V+1");
    r = (uint32_t)shamem_read(0xC0F38024u);  nv_add(r >> 16, "38024 V"); nv_add(r & 0xFFFFu, "38024 H");
    r = (uint32_t)shamem_read(0xC0F11394u);  nv_add(r >> 16, "11394 V-1"); nv_add((r >> 16) + 1u, "11394 V");
                                             nv_add(r & 0xFFFFu, "11394 H-1"); nv_add((r & 0xFFFFu) + 1u, "11394 H");
    r = (uint32_t)shamem_read(0xC0F04A10u);  nv_add(r >> 16, "04A10 radky"); nv_add(r & 0xFFFFu, "04A10 bajty");
    r = (uint32_t)shamem_read(0xC0F06014u);  nv_add(r, "06014 V_total");
    {   /* te2 radek 5: Vin / Vout */
        uint32_t b = TE2_BASE + (uint32_t)TE2_LO * TE2_STEP;
        nv_add((uint32_t)MEM(b + 0x08u), "te2 Vin");
        nv_add((uint32_t)MEM(b + 0x0Cu), "te2 Vout");
    }

    /* 2) projit vsechny rozsahy a zapsat KAZDY vyskyt — slovo i obe pulky */
    FILE *f = FIO_CreateFile(log_path("NATIVE.TXT"));
    if (!f) { nv_done = 1; return; }
    static char h[512]; int hn = 0;
    hn = snprintf(h, sizeof(h),
        "# B1221 mapa NATIVNICH hodnot (1x3, nativni beh)\n"
        "# ML core 0x%x..0x%x VYRAZEN ze skenu; moje bss ~0x%x\n"
        "# hledanych hodnot: %d\n", (unsigned)ML_LO,(unsigned)ML_HI,
        (unsigned)(uint32_t)&nv_n, (int)nv_n);
    FIO_WriteFile(f, h, hn);
    for (uint32_t i = 0; i < nv_n; i++) {
        hn = snprintf(h, sizeof(h), "# val %u = %s\n", (unsigned)nv_val[i], nv_src[i]);
        FIO_WriteFile(f, h, hn);
    }
    hn = snprintf(h, sizeof(h), "# addr kind val slovo\n");  /* kind: W=cele slovo H=horni16 L=dolni16 */
    FIO_WriteFile(f, h, hn);

    static char buf[4096]; int bl = 0; uint32_t hit = 0;
    for (int rg = 0; rg < 3 && !nv_capped; rg++) {
        for (uint32_t a = nv_rng[rg][0]; a < nv_rng[rg][1]; a += 4) {
            if (a >= ML_LO && a < ML_HI) continue;         /* nikdy nase ML */
            uint32_t w = (uint32_t)MEM(a);
            if (!w) continue;
            uint32_t hi16 = w >> 16, lo16 = w & 0xFFFFu;
            for (uint32_t i = 0; i < nv_n; i++) {
                uint32_t v = nv_val[i];
                char k = 0;
                if (w == v) k = 'W'; else if (hi16 == v) k = 'H'; else if (lo16 == v) k = 'L';
                if (!k) continue;
                if (hit >= NV_MAXHIT) { nv_capped = 1; break; }
                hit++;
                int ln = snprintf(buf + bl, sizeof(buf) - (unsigned)bl,
                                  "%x %d %d %x\n", (unsigned)a, (int)k, (int)v, (unsigned)w);   /* ML snprintf neumi %c ani %u */
                bl += ln;
                if (bl > (int)sizeof(buf) - 64) { FIO_WriteFile(f, buf, bl); bl = 0; }
                break;                                     /* jedno slovo = jeden zaznam */
            }
            if (nv_capped) break;
        }
    }
    if (bl) FIO_WriteFile(f, buf, bl);
    FIO_CloseFile(f);
    nv_hits = hit; nv_ms = (uint32_t)get_ms_clock() - t0; nv_done = 1;
}

/* ═══ B1251 — LOTUS 2: PASIVNI PER-MODE SNIMEK ZDROJE `hdsz` ══════════════
 * ⚠️ CTE SE POUZE. Zadny zapis, zadny hook, zadna alokace. Riziko = 0.
 *
 * B1250 (prvni verze) dal jeden negativ a jeden zasah
 * ([[project_B1250_LOTUS_kanal_je_C_plus_3C_2026_08_30]]):
 *  ❌ stage deskriptor `D = 0x01E81EE4` (`EekoLotusPathForMovie`) je CELY NULOVY
 *     ⇒ ta cesta v nasem rezimu nebezi, `hdsz` odtud nechodi. Okno zruseno.
 *  ✅ struktura `C = 0x01E80390` (`EekoSsrawToYuvLvPathCore`) je plna a nese
 *     dvojice `{index, priznak}`: `C+0x24=0x18  +0x2c=0x19  +0x34=0x11
 *     **+0x3c=0x12**  +0x44=0x0c`. **`0x12` = EEKO index pro `C0F04A00` = nas
 *     `hdsz` kanal** ⇒ kanalova tabulka z ROM potvrzena z bezici kamery.
 *
 * V `fn_153e6` se kanalu `0x12` nastavuje JEN ADRESA:
 *     FUN_01e02c58(C+0x3C, S+0x134 - 2 * S+0x150),  S = g_config 0x01E81A80
 * Velikost (`base+0x10`) tam nikdo nenastavuje ⇒ bud se `FUN_01e0329e` vola
 * neprimo, nebo se `hdsz` sahne jen jednou pri stavbe cesty. **Merime, nehadame.**
 *
 * CO TENHLE BEH ROZHODNE (proto MUSI projit 3x3 -> 1x3 -> x5):
 *  1) Meni se `hdsz` mezi rezimy? (v x5 ma byt `0x0437012C`) Kdyz ano, nekdo ho
 *     prepisuje per rezim a da se to casovat; kdyz ne, sahá se na nej jen jednou.
 *  2) Ktere pole g_config `S` se hybe SPOLU s nim — proto se ted dumpuje cely
 *     payload `S..S+0x1F0` (mimo jine `S+0x134/0x150/0x154/0x170/0x18C`, ktera
 *     zivi adresu kanalu `0x12`).
 *  3) Jsou ICU kopie `0x04FA0EE0` na `0x1C3DD4/D8/EC` a `0x1C4020` per-rezim?
 *     (nalezeno v `NATIVE.TXT` z B1250; `0xE716C` je uz overene ZRCADLO — R057) */
#define LOTUS_ON   1
#define LOT_WN     420u          /* strop; skutecny pocet = lot_words() */
#define LOT_SLOTS  5             /* 0 = X1 mimo 1x3 (3x3 ref), 1 = X1 1x3 (brzy),
                                  * 2 = x5, 3 = x10, 4 = X1 1x3 POZDE (>12 s).
                                  * 🐛 B1265: tahle konstanta mela byt 5 uz tam, ale moje
                                  * textova nahrada se TISE NEPROVEDLA (nesedel komentar).
                                  * `lot_snap` pritom uz slot 4 pocital ⇒ zapisovalo se
                                  * ZA KONEC vsech poli a rozhazelo to sousedni pole
                                  * (poskozene radky `S`). Odtud i „slot 4 se nenaplnil":
                                  * naplnil, jen mimo pole. **Poucení: kazdou nahradu
                                  * v kodu overit assertem, ne doufat, ze sedla.** */
#define LOT_S      0x01E81A80u   /* g_config = stavovy struct EekoSsrawToYuvLvPathCore */

static const uint32_t lot_rng[][2] = {
    { 0x01E81A80u, 0x01E81C80u },   /* g_config S, cely payload 0x1F0 + rezerva */
    { 0x01E80390u, 0x01E80410u },   /* C  = kanaly SsrawToYuv (tady je 0x12) */
    { 0x01E804C0u, 0x01E80520u },   /* C2 = kanaly Lotus (kontrola, ze je porad nulovy) */
    { 0x001C3DC0u, 0x001C4030u },   /* ICU RAM: kopie 0x04FA0EE0 (B1250) */
    { 0x001C4090u, 0x001C40B0u },   /* ICU RAM: 1274 jako cele slovo */
    { 0x001C44D0u, 0x001C44F0u },
};
#define LOT_RN (sizeof(lot_rng)/sizeof(lot_rng[0]))

static uint32_t lot_w[LOT_SLOTS][LOT_WN];
static uint32_t lot_t[LOT_SLOTS], lot_ds[LOT_SLOTS], lot_r68[LOT_SLOTS];
static uint32_t lot_hdsz[LOT_SLOTS], lot_g94[LOT_SLOTS], lot_ga0[LOT_SLOTS];
static uint32_t lot_prod[LOT_SLOTS], lot_e24[LOT_SLOTS], lot_1155c[LOT_SLOTS];
static uint32_t lot_hdadr[LOT_SLOTS], lot_6014[LOT_SLOTS];
static uint8_t  lot_ok[LOT_SLOTS];
static volatile uint32_t lot_n = 0, lot_cap = 0;

static uint32_t lot_words(void)
{
    uint32_t n = 0;
    for (uint32_t r = 0; r < LOT_RN; r++) n += (lot_rng[r][1] - lot_rng[r][0]) / 4u;
    return n;
}
static uint32_t lot_addr(uint32_t idx)      /* index -> adresa (stejne poradi jako plneni) */
{
    for (uint32_t r = 0; r < LOT_RN; r++) {
        uint32_t n = (lot_rng[r][1] - lot_rng[r][0]) / 4u;
        if (idx < n) return lot_rng[r][0] + 4u * idx;
        idx -= n;
    }
    return 0;
}
static uint32_t lot_get(int slot, uint32_t addr)   /* hodnota na adrese ze snimku */
{
    uint32_t base = 0;
    for (uint32_t r = 0; r < LOT_RN; r++) {
        uint32_t n = (lot_rng[r][1] - lot_rng[r][0]) / 4u;
        if (addr >= lot_rng[r][0] && addr < lot_rng[r][1])
            return lot_w[slot][base + (addr - lot_rng[r][0]) / 4u];
        base += n;
    }
    return 0;
}

/* ═══ B1264 — OCTETY RESIZERU: LESRSZ4 (znamy) vs DISPLAY (v bypassu) ══════
 * Bilal ma na EOSM „YUV (LV) vertical stretch" na **`0xC0F11ACC`** a „YUV (LV)
 * buffer size" na `0xC0F04210`; obojí mu ICU programuje z ~65 per-mode listu.
 * Na 5D3 tytez registry v listech temer nejsou (`11ACC` 0x, `11AC8` 1x) a
 * stupen je v bypassu (`11AC8 = 0x80000000`, `11ACC = 0`).
 * ⇒ [[reference_bilal_vs_eosm_vs_5d3_srovnani_2026_08_30]]
 *
 * 🔑 Semantika se NEHADA — plyne z registroveho vektoru v ROM na `0xFF68C588`,
 * kde jsou instance vypsany po ctverici `base+0x00, +0x04, 0x110xx, +0x08`:
 *     display:  c0f11ac0 c0f11ac4 c0f110e4 **c0f11ac8**
 *     LESRSZ4:  c0f11540 c0f11544 c0f11114 **c0f11548**
 * `11AC8` je tedy TOTEZ pole jako `11548` (stav) a `11ACC` jako `1154C` (pomer).
 * Cely octet by tedy mel byt `11AC8..11AE4` zrcadlem `11548..11564`:
 *     11548 stav | 1154C pomer | 11550 faze | 11558 out-1 | 1155C (V-1)<<16|(H-1)
 *
 * Tenhle beh **jen cte** — nez se do display resizeru zapise, musi byt videt
 * jeho cely octet v obou rezimech. Teprve pak se hodnoty spocitaji, ne odhadnou. */
static const uint32_t lot_reg[] = {
    /* LESRSZ4 — znama, funkcni instance (referencni vzor) */
    0xC0F11540u, 0xC0F11544u, 0xC0F11548u, 0xC0F1154Cu, 0xC0F11550u,
    0xC0F11554u, 0xC0F11558u, 0xC0F1155Cu, 0xC0F11560u, 0xC0F11564u, 0xC0F11114u,
    /* display (LV) — Bilaluv YUV_LV_S_V, na 5D3 v bypassu */
    0xC0F11AC0u, 0xC0F11AC4u, 0xC0F11AC8u, 0xC0F11ACCu, 0xC0F11AD0u,
    0xC0F11AD4u, 0xC0F11AD8u, 0xC0F11ADCu, 0xC0F11AE0u, 0xC0F11AE4u, 0xC0F110E4u,
    /* HD — Bilaluv YUV_HD_S_V + jeho enable */
    0xC0F11BC0u, 0xC0F11BC4u, 0xC0F11BC8u, 0xC0F11BCCu, 0xC0F11BD0u,
    0xC0F11BD4u, 0xC0F11BD8u, 0xC0F11BDCu, 0xC0F110F4u, 0xC0F110ECu,
    /* Bilaluv YUV_LV_Buf a nas hdsz — vedle sebe pro srovnani */
    0xC0F04210u, 0xC0F04214u, 0xC0F04A10u, 0xC0F04A14u,
    /* B1265 — ostatni instance resizeru z registroveho vektoru 0xFF68C580.
     * Hledame tu, ktera nese **720x480** (= LCD). B1264 ukazal, ze 11ACx je
     * na ceste 1080x1920, tedy nejspis HDMI, ne displej.
     * ⇒ [[reference_display_resizer_octet_2026_08_30]] */
    0xC0F11240u, 0xC0F11248u, 0xC0F1124Cu, 0xC0F1125Cu,
    0xC0F118D0u, 0xC0F118D8u, 0xC0F118DCu, 0xC0F118ECu,
    0xC0F11920u, 0xC0F11928u, 0xC0F1192Cu, 0xC0F1193Cu,
    0xC0F11970u, 0xC0F11978u, 0xC0F1197Cu, 0xC0F1198Cu,
    0xC0F11C00u, 0xC0F11C08u, 0xC0F11C38u, 0xC0F11C44u,
    /* B1266 — RETEZ ZA RAW: kompozitor a jeho okna. User 2026-08-30:
     * „pokud zjistime co je raw, tak pak uz je potreba jen zjistit kam se
     * predava nez se dostane na display, jeden z registru musi zustavat stary."
     * Zadny resizer nenese 720x480 (B1265) ⇒ posledni stupen pred displejem
     * je nejspis kompozitor `C0F3B0xx`. Tady se vypise cely jeho blok. */
    0xC0F3B000u, 0xC0F3B004u, 0xC0F3B008u, 0xC0F3B00Cu,
    0xC0F3B02Cu, 0xC0F3B030u, 0xC0F3B034u, 0xC0F3B038u,
    0xC0F3B03Cu, 0xC0F3B050u, 0xC0F3B054u, 0xC0F3B058u,
    0xC0F3B05Cu, 0xC0F3B080u, 0xC0F3B084u, 0xC0F3B088u, 0xC0F3B08Cu,
    /* B1267 — RAW strana: okna nad senzorovym proudem. Zadny EDMAC kanal nenese
     * 1x3 RAW geometrii (~1318 x 3332) ⇒ LV RAW se do RAM nejspis vubec nebufferuje
     * a tece senzor -> HIV -> develop. Pak je `C0F08184` OKNO, ne kanal, a limit
     * je uvnitr develop stupne. Tenhle blok to ma ukazat. */
    0xC0F08000u, 0xC0F08004u, 0xC0F08008u, 0xC0F0800Cu,
    0xC0F08180u, 0xC0F08184u, 0xC0F08188u, 0xC0F0818Cu,
    0xC0F38000u, 0xC0F38004u, 0xC0F38020u, 0xC0F38024u,
    0xC0F383D4u, 0xC0F383DCu, 0xC0F06804u, 0xC0F06014u,
};

/* ═══ B1265 — KTERY EDMAC KANAL JE RAW PRODUCENT? ═════════════════════════
 * User 2026-08-30: „co edmac9? tu mame, edmac 24 taky? prijde mi ze zvednout
 * nejde prave kvuli tomuto."
 * Oprávnené — mapovani kanalu je od B1233 **NEROZHODNUTE**
 * ([[project_B1233_mapovani_kanalu_OTEVRENE_2026_08_30]]):
 *   - pozicni indicie: 5D3 `0x18` sedi ve slotu, kde ma EOSM `9` (= darkframe/HIV)
 *   - a nas redirect adresy kanalu `0x18` opravdu udelal **pink tint** — coz je
 *     presne darkframe symptom
 *   - Bilal pritom `EDMAC_24_Redirect` (kanal 0x18 = 24) pouziva na **RAW
 *     producenta** a rika, ze bez nej se RAW pri zvyseni `08184` korumpuje
 * ⇒ Kdyz jsme celou dobu zvedali velikost **darkframe** kanalu misto RAW
 *   producenta, tvrda zed na 1274 radcich tim davá smysl.
 * Rozhodne to primy vypis: u KAZDEHO kanalu adresa (+0x08) a velikost (+0x10).
 * RAW producent musi mit ~1318 radku (a v 1x3 po nasem zvednuti 2401). */
#define LOT_ED0   0xC0F04000u      /* blok A: kanaly 0x00..0x0D (krok 0x100) */
#define LOT_ED0N  14u
#define LOT_ED1   0xC0F26000u      /* blok B: kanaly 0x10..0x1B */
#define LOT_ED1N  12u
static uint32_t lot_eda[LOT_SLOTS][LOT_ED0N + LOT_ED1N];   /* +0x08 adresa */
static uint32_t lot_eds[LOT_SLOTS][LOT_ED0N + LOT_ED1N];   /* +0x10 velikost */
#define LOT_RN2 (sizeof(lot_reg)/sizeof(lot_reg[0]))
static uint32_t lot_rv[LOT_SLOTS][LOT_RN2];      /* shamem_read (ICU shadow) */
static uint32_t lot_rm[LOT_SLOTS][LOT_RN2];      /* MEM = prime cteni */

static void lot_write(void)
{
    FILE *f = FIO_CreateFile(log_path("LOTUS.TXT"));
    if (!f) return;
    static char b[1500]; int n = 0;
    n = snprintf(b, sizeof(b),
        "# B1251 LOTUS 2 — pasivni snimek (jen cteni). S=1e81a80 C=1e80390 C2=1e804c0\n"
        "# hdsz = C0F04A10; kanal = C+0x3c = index 0x12 (overeno B1250)\n"
        "# slot: 0=X1_mimo_1x3 1=X1_1x3 2=x5 3=x10   (slov v snimku: %d, strop %d%s)\n"
        "# S slot ok ds t_ms 6804 04A10 hdadr 11394 1A00C 08184 26810 1155C 6014\n",
        (int)lot_words(), (int)LOT_WN, lot_cap ? " PRETECENO!" : "");
    for (int i = 0; i < LOT_SLOTS; i++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n,
            "S %d %d %d %d %x %x %x %x %x %x %x %x %x\n",
            i, (int)lot_ok[i], (int)lot_ds[i], (int)lot_t[i], (unsigned)lot_r68[i],
            (unsigned)lot_hdsz[i], (unsigned)lot_hdadr[i], (unsigned)lot_g94[i],
            (unsigned)lot_ga0[i], (unsigned)lot_prod[i], (unsigned)lot_e24[i],
            (unsigned)lot_1155c[i], (unsigned)lot_6014[i]);
    /* pole g_config, ktera zivi kanal 0x12 — rovnou desitkove, at se necte hex */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# G slot S+134 S+150 S+154 S+170 S+18c  (desitkove; adresa kanalu = S+134 - 2*S+150)\n");
    for (int i = 0; i < LOT_SLOTS; i++) {
        if (!lot_ok[i]) continue;
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "G %d %d %d %d %d %d\n", i,
            (int)lot_get(i, LOT_S + 0x134u), (int)lot_get(i, LOT_S + 0x150u),
            (int)lot_get(i, LOT_S + 0x154u), (int)lot_get(i, LOT_S + 0x170u),
            (int)lot_get(i, LOT_S + 0x18Cu));
    }
    /* kanalove indexy — musi zustat 18 19 11 12 0c */
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# C slot C+24 C+2c C+34 C+3c C+44 (hex)\n");
    for (int i = 0; i < LOT_SLOTS; i++) {
        if (!lot_ok[i]) continue;
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "C %d %x %x %x %x %x\n", i,
            (unsigned)lot_get(i, 0x01E803B4u), (unsigned)lot_get(i, 0x01E803BCu),
            (unsigned)lot_get(i, 0x01E803C4u), (unsigned)lot_get(i, 0x01E803CCu),
            (unsigned)lot_get(i, 0x01E803D4u));
    }
    FIO_WriteFile(f, b, n);
    /* B1264: octety resizeru — R = registr, sh = ICU shadow, mm = prime cteni */
    {
        static char rb[1800];
        int rn = snprintf(rb, sizeof(rb), "# R slot registr shadow prime\n");
        for (int sl = 0; sl < LOT_SLOTS; sl++) {
            if (!lot_ok[sl]) continue;
            for (uint32_t k = 0; k < LOT_RN2; k++) {
                if (rn > (int)sizeof(rb) - 48) { FIO_WriteFile(f, rb, rn); rn = 0; }
                rn += snprintf(rb + rn, sizeof(rb) - (unsigned)rn, "R %d %x %x %x\n",
                               sl, (unsigned)lot_reg[k],
                               (unsigned)lot_rv[sl][k], (unsigned)lot_rm[sl][k]);
            }
        }
        if (rn) FIO_WriteFile(f, rb, rn);
    }
    /* B1265: E = kanal, adresa, velikost, radky, bajty — kdo je RAW producent */
    {
        static char eb[1700];
        int en = snprintf(eb, sizeof(eb), "# E slot kanal baze adresa velikost radky bajty\n");
        for (int sl = 0; sl < LOT_SLOTS; sl++) {
            if (!lot_ok[sl]) continue;
            for (uint32_t k = 0; k < LOT_ED0N + LOT_ED1N; k++) {
                uint32_t base = (k < LOT_ED0N) ? LOT_ED0 + 0x100u * k
                                               : LOT_ED1 + 0x100u * (k - LOT_ED0N);
                uint32_t sz = lot_eds[sl][k], ad = lot_eda[sl][k];
                if (!sz && !ad) continue;
                if (en > (int)sizeof(eb) - 64) { FIO_WriteFile(f, eb, en); en = 0; }
                en += snprintf(eb + en, sizeof(eb) - (unsigned)en, "E %d %x %x %x %x %d %d\n",
                               sl, (unsigned)k, (unsigned)base, (unsigned)ad,
                               (unsigned)sz, (int)(sz >> 16), (int)(sz & 0xFFFFu));
            }
        }
        if (en) FIO_WriteFile(f, eb, en);
    }
    /* plny vypis oken — jen nenulova slova */
    static char w[3000];
    uint32_t wn_tot = lot_words();
    for (int i = 0; i < LOT_SLOTS; i++) {
        if (!lot_ok[i]) continue;
        int wn = snprintf(w, sizeof(w), "# --- slot %d (ds=%d) adr hodnota desitkove\n",
                          i, (int)lot_ds[i]);
        for (uint32_t k = 0; k < wn_tot && k < LOT_WN; k++) {
            if (!lot_w[i][k]) continue;
            if (wn > (int)sizeof(w) - 48) { FIO_WriteFile(f, w, wn); wn = 0; }
            wn += snprintf(w + wn, sizeof(w) - (unsigned)wn, "W %x %x %d\n",
                           (unsigned)lot_addr(k), (unsigned)lot_w[i][k], (int)lot_w[i][k]);
        }
        if (wn) FIO_WriteFile(f, w, wn);
    }
    FIO_CloseFile(f);
}

static uint32_t now_ms(void) { return (uint32_t)get_ms_clock(); }

static void lot_snap(uint32_t now, uint32_t since)
{
    if (!LOTUS_ON || !lv) return;
    uint32_t r68 = (uint32_t)shamem_read(0xC0F06804u);
    int slot = -1;
    if (lv_dispsize == 1 && r68 == 0x0962011Bu) {
        /* B1265: prvni snimek hned (slot 1), druhy az po 12 s (slot 4) */
        slot = (since && (now_ms() - since) > 12000u && !lot_ok[4]) ? 4 : 1;
    }
    else if (lv_dispsize == 1) slot = 0;   /* B1251: slot 0 uz
                                     * nevyzaduje presne 3x3 podpis — v B1250 se proto
                                     * nikdy nenaplnil (LV nastartovala rovnou v 1x3). */
    else if (lv_dispsize == 5)  slot = 2;
    else if (lv_dispsize == 10) slot = 3;
    if (slot < 0 || lot_ok[slot]) return;
    /* B1267: slot 0 (3x3) ma **kratsi** cekani. Okno 3x3 trva jen ~1-2 s, nez
     * crop_rec nasadi 1x3, takze 1200 ms ustaleni ho pokazde minulo — proto se
     * slot 0 nenaplnil ani v B1266. Ostatni sloty ustaleni potrebuji. */
    uint32_t wait = (slot == 0) ? 250u : 1200u;
    if (!since || (now - since) < wait) return;

    uint32_t k = 0;
    for (uint32_t r = 0; r < LOT_RN; r++)
        for (uint32_t a = lot_rng[r][0]; a < lot_rng[r][1]; a += 4u) {
            if (k >= LOT_WN) { lot_cap = 1; break; }
            lot_w[slot][k++] = (uint32_t)MEM(a);
        }
    for (uint32_t k = 0; k < LOT_RN2; k++) {
        lot_rv[slot][k] = (uint32_t)shamem_read(lot_reg[k]);
        lot_rm[slot][k] = (uint32_t)MEM(lot_reg[k]);
    }
    for (uint32_t k = 0; k < LOT_ED0N; k++) {
        lot_eda[slot][k] = (uint32_t)shamem_read(LOT_ED0 + 0x100u * k + 0x08u);
        lot_eds[slot][k] = (uint32_t)shamem_read(LOT_ED0 + 0x100u * k + 0x10u);
    }
    for (uint32_t k = 0; k < LOT_ED1N; k++) {
        lot_eda[slot][LOT_ED0N + k] = (uint32_t)shamem_read(LOT_ED1 + 0x100u * k + 0x08u);
        lot_eds[slot][LOT_ED0N + k] = (uint32_t)shamem_read(LOT_ED1 + 0x100u * k + 0x10u);
    }
    lot_ds[slot]    = (uint32_t)lv_dispsize;
    lot_r68[slot]   = r68;
    lot_t[slot]     = now;
    lot_hdsz[slot]  = (uint32_t)shamem_read(0xC0F04A10u);
    lot_hdadr[slot] = (uint32_t)shamem_read(0xC0F04A08u);
    lot_g94[slot]   = (uint32_t)shamem_read(0xC0F11394u);
    lot_ga0[slot]   = (uint32_t)shamem_read(0xC0F1A00Cu);
    lot_prod[slot]  = (uint32_t)shamem_read(0xC0F08184u);
    lot_e24[slot]   = (uint32_t)shamem_read(0xC0F26810u);
    lot_1155c[slot] = (uint32_t)shamem_read(0xC0F1155Cu);
    lot_6014[slot]  = (uint32_t)shamem_read(0xC0F06014u);
    lot_ok[slot]    = 1;
    lot_n++;
    lot_write();                 /* prepsat po kazdem novem slotu — max 4 zapisy */
}

/* ═══ B1252 — PL: ICU STRANA PAYLOADU PRO EEKO (pasivni hook) ═════════════
 * ⚠️ HOOKY JEN CTOU. Zadny zapis do bloku, zadna substituce. Riziko = jako
 * u `sed_hook` (SetEDmac), ktery bezi stabilne od B1233.
 *
 * PROC (B1251 + ROM 2026-08-30):
 *   `hdsz = (g_config+0x144 << 16) | 2*(g_config+0x150)` — overeno bit-presne
 *   v X1/1x3 (1274/1904) i v x5 (768/1152)
 *   ⇒ [[project_B1251_hdsz_vzorec_z_gconfig_2026_08_30]].
 *   g_config (`0x01E81A80`) je stavovy struct EEKO `EekoSsrawToYuvLvPathCore.c`.
 *   Na ICU strane mu odpovida modul **`./PathDrvWrap/EekoRawToSsrawToYuvPath.c`**
 *   (`0xFF3C3510..0xFF3C3B38`) = 12 tenkych obalek, ktere posilaji zpravy pres
 *   **postman**; vsechny vola `FUN_ff161db4` = **`sssRawToYuvPath`** a predava jim
 *   **UKAZATELE na parametrove bloky**:
 *       FUN_ff3c3510(iVar2,0)  FUN_ff3c35a0(iVar10,0)  FUN_ff3c3630(local_154,0)
 *       FUN_ff3c36c0(local_158,0)  FUN_ff3c3750(iVar2+0xd3c,0)
 *   ⇒ [[reference_icu_strana_payloadu_eeko_2026_08_30]].
 *
 * CO TENHLE BEH ROZHODNE:
 *   Ktery z peti bloku nese geometrii — tedy kde v ICU pameti lezi `1274`/`1904`
 *   driv, nez to EEKO dostane. Kdo se v x5 prepne na `768`/`1152`, je ZIVY zdroj;
 *   kdo zustane, je kopie (jako `0x1C4090`, B1251).
 * Teprve pak se v temze hooku substituuje `1274 -> 2340` — synchronne, v miste
 * Canonova predani (Bilaluv zpusob), bez reassertu z pollu. */
#define PL_ON     1
#define PL_N      5
#define PL_WN     160u       /* B1253: okno ptr-0x20 .. ptr+0x260 — musi obsahnout
                              * payload +0x144 (= ptr+0x14C). V B1252b sahalo jen
                              * do +0xD8, takze hledane pole nebylo videt. */
#define PL_SLOTS  2          /* 0 = X1/1x3, 1 = x5 */
#define PL_BACK   0x20u

/* B1252b — OPRAVA CILE. Prvni pokus hookoval `EekoRawToSsrawToYuvPath.c`
 * (`0xFF3C35xx`) = **fotografickou** SSRAW cestu ⇒ `hits = 0`, soubor se ani
 * nevyrobil. Spravny ICU protejsek EEKO `EekoSsrawToYuvLvPathCore.c` je
 * **`./PathDrvWrap/EekoSsrawToYuvLvPath.c`** (`0xFF5111B4`, funkce
 * `0xFF51174C..0xFF511B00`) — pozna se podle **`Lv`** v nazvu.
 * Jeho obalky vola **`FUN_ff34310c` = `SSDEV_StartSsDevelopPath`** (retezec
 * `[DVCN] SSDEV_StartSsDevelopPath S/E`):
 *     FUN_ff51190c(PTR_ff34397c + idx*0x7c4, 0)   idx = *(ushort*)(param_1+0x84)
 *     FUN_ff511994(PTR_ff34399c, 0)
 *     FUN_ff51190c(param_2[10], 0)   FUN_ff511994(param_2[0xd], 0)
 *     FUN_ff511a88(puVar3, 0)
 * (Tabulka `PTR_ff34397c = 0xFF940830`, krok `0x7C4`, je v ROM — prohledana
 * offline a **geometrii nenese**, takze jde o ladici parametry, ne o nas cil.) */
static const uint32_t pl_a[PL_N]  = { 0xFF34310Cu,   /* SSDEV_StartSsDevelopPath */
                                      0xFF51190Cu, 0xFF511994u,
                                      0xFF511A88u, 0xFF511A1Cu };
static const uint32_t pl_o[PL_N]  = { 0xE92D4070u, 0xE92D40F8u, 0xE92D40F8u,
                                      0xE92D40F8u, 0xE92D4038u };   /* prologs overeny z ROM */
static uint32_t pl_w[PL_N][PL_SLOTS][PL_WN];
static uint32_t pl_w2[PL_SLOTS][PL_WN];          /* idx 0: okno kolem r1 (param_2) */
static uint32_t pl_ptr2[PL_SLOTS];
static uint32_t pl_r[PL_N][PL_SLOTS][4];         /* r0..r3 tak, jak prisly */
static uint32_t pl_ptr[PL_N][PL_SLOTS], pl_t[PL_N][PL_SLOTS];
static volatile uint32_t pl_hits[PL_N], pl_bad[PL_N];
static uint8_t  pl_ok[PL_N][PL_SLOTS];
static int      pl_ret[PL_N];
static volatile uint32_t pl_new = 0, pl_done = 0;

/* ═══ B1253 — SUBSTITUCE V PAYLOADU (prvni ZAPIS v teto ceste) ════════════
 * B1252b dokazal, ze `r0 + 0x8` u `SSDEV_StartSsDevelopPath` JE ten blok,
 * ktery se posila do EEKO jako g_config (shoda 23 poli v X1 i x5)
 * ⇒ [[project_B1252b_ICU_payload_nalezen_2026_08_30]].
 * A B1251 dokazal vzorec `hdsz = (g_config+0x144 << 16) | 2*(g_config+0x150)`
 * ⇒ [[project_B1251_hdsz_vzorec_z_gconfig_2026_08_30]].
 * Takze: prepsat **pocet radku** v payloadu driv, nez ho ICU odesle. To je
 * Bilaluv zpusob — substituce v miste Canonova predani, synchronne, zadny
 * reassert z pollu ([[project_B1228A_mrzne_DEKLARACE_ne_te2_2026_08_30]]).
 *
 * Klicuje se HODNOTOU (`== PL_NAT`), ne offsetem naslepo, a jen v 1x3 X1.
 * Sirka `+0x150` se NEMENI (1904 = H_in je spravne).
 *
 * ⚠️ RIZIKO PRETECENI BUFFERU: Canon alokoval HD buffer na 1274 radku
 * (4,85 MB). Pri 2340 do nej EEKO nasype 8,9 MB. Sousedni buffer je az
 * o 0x5200000 dal (`hdadr` strida 0x0EDFF120 / 0x13FFF120), takze presah
 * ~4 MB by mel skoncit v nevyuzitem miste — **ale neni to zaruceno**.
 * Kdyby to tvrde zamrzlo (cerna, LED, baterka) jako
 * [[project_B1246_HDBUF_tvrdy_hang_2026_08_30]], dalsi kolo ma misto
 * `PL_TGT 2340` dat **mensi** hodnotu nez 1274 (napr. 1000) — tim se paka
 * dokaze uplne bezpecne (buffer se zmensi, nic nepretece). */
#define PL_SUB    1          /* B1268: ZAP pod tvrdym hradlem na adresu (PLBUF) */
#define PL_NEED_PROD 0x00000961u  /* substituovat AZ kdyz `C0F08184` uz drzi 2401 */
#define PL_NAT    1274u      /* nativni pocet radku v X1/1x3 (overeno) */
#define PL_TGT    V_TGT      /* ⚠️ B1255 — ZAMERNE MENSI NEZ 1274 (bylo 2340).
                              * B1253b i B1254 skoncily ERR70 se STEJNYMI tremi
                              * asserty (prvni `EekoSsrawToYuvLvPath.c:617` =
                              * abort semafor), **i s plnou koherentni sadou**.
                              * ⇒ Musime oddelit dve moznosti:
                              *   (a) vadi PRESAH (2340 radku do bufferu na 1274),
                              *   (b) vadi JAKAKOLI zmena toho pole.
                              * Zmenseni na 1000 nemuze pretect ⇒ kdyz projde,
                              * plati (a) a resi se alokace; kdyz zase spadne,
                              * plati (b) a paka je jinde/jinak nacasovana.
                              * Cil zpet na 2340 az podle vysledku. */
#define PL_OFF1   0x14Cu     /* r0 + 0x8 + 0x144 = pocet radku */
#define PL_OFF2   0x16Cu     /* r0 + 0x8 + 0x164 = tataz hodnota podruhe */
#define PL_DO2    1          /* i druhou kopii (v X1 i x5 drzi tutez hodnotu) */
/* ═══ B1274 — TRETI POLE: STROP ══════════════════════════════════════════
 * B1273 zmeril, ze `hdsz` jde **snizit, ale ne zvysit**:
 *     1000 -> vzal      1264 -> vzal      1400 -> NEVZAL      2340 -> NEVZAL
 * Strop tedy sedi presne na nativnich **1274**. To vypada na `min(chtena, strop)`.
 * A v payloadu je 1274 **potreti** na `r0+0x190` (= `g_config+0x188`), pricemz
 * v x5 tam je **1146** pri 768 radcich — tedy hodnota VETSI nez pocet radku,
 * co presne sedi na roli „kapacita / maximum".
 * ⇒ Zvedneme i ji. Jedina zmena proti B1273, aby byl vysledek pripsatelny. */
#define PL_OFF3   0x190u
#define PL_DO3    0          /* B1275: VYP. `+0x188` strop NENI — zapis dosedl
                              * (`subs3=2, zpetne3=1400`), `hdsz` zustal 1274,
                              * a navic to **shodilo obraz** (chg=3, age=14 s),
                              * zatimco B1273 bez nej mel LV zivou. */
static volatile uint32_t pl_try = 0, pl_sub = 0, pl_sub2 = 0, pl_rev = 0, pl_seen = 0,
                        pl_t0 = 0, pl_tsub = 0, pl_rb = 0, pl_wait = 0,
                        pl_sub3 = 0, pl_rb3 = 0;

static int pl_okptr(uint32_t a)
{
    if (!a || (a & 3u)) return 0;
    if (a >= 0x1000u && a < 0x20000000u) return 1;              /* bezna RAM */
    if (a >= 0x40001000u && a < 0x60000000u) return 1;          /* uncacheable alias */
    return 0;
}

/* Substituce sama — vola se z hooku, tedy synchronne pred odeslanim bloku. */
static void pl_substitute(uint32_t a)
{
    if (lv_dispsize != 1) return;
    if (shamem_read(0xC0F06804u) != 0x0962011Bu) return;        /* jen 1x3 */
    /* ═══ B1263 — PORADI: PRODUCENT NEJDRIV, TEPRVE POTOM VYSKA ═════════════
     * Merení v B1262 (pracovni build, bez zapisu do payloadu) ukazalo casovani:
     *     stavba cesty ~2-3 s   |   te2 3 895 ms   |   producent/SIZE 16 304 ms
     * Substituce payloadu ale bezi **pri stavbe cesty**, tedy v dobe, kdy
     * `C0F08184` je jeste nativnich 1317 (0x525). Develop pak dostane pokyn
     * cist vic radku, nez producent posila, ceka na ne a
     * `TakeSemaphore(hAbortSem)` vyprsi ⇒ ERR70. Presne to se stalo v B1260
     * (V=1300, producent nativni) i v B1261 (producent se nestihl nasadit,
     * `08184` zustalo 525) ⇒ [[project_B1260_nahoru_padne_uz_pri_plus26_2026_08_30]].
     *
     * ⇒ Substituce se **odemkne az ve chvili, kdy producent uz drzi 2401**.
     * Prakticky: prvni stavba cesty probehne nativne (obraz = pracovni stav),
     * producent se zvedne, a **zoom-bounce (x5 -> 1x3) cestu prestavi znovu** —
     * teprve ten druhy pruchod dostane 2340.
     * Bezpecnostni dusledek: kdyz uzivatel nebouncne, build se chova presne
     * jako pracovni B1262 ([[feedback_drzet_pracovni_build_na_karte]]). */
    /* B1268: hradlo na `08184` ZRUSENO — `0x18` je shading a skutecny RAW kanal
     * (`C0F04400`) uz sam nese 2400 radku ⇒ na producenta neni na co cekat.
     * ⇒ [[project_B1267_RAW_KANAL_NALEZEN_2026_08_30]]
     * Misto nej plati tvrdsi hradlo: vyska az kdyz kanal ukazuje na NAS buffer. */
    if (PLBUF) {
        if (!hd_addr || hd_via != 1u) { pl_wait++; return; }
        uint32_t a08 = (uint32_t)shamem_read(0xC0F04A08u);
        plb_a08 = a08;
        /* 🐛 B1272: hradlo porovnavalo `a08` s `hd_addr` NA ROVNOST — jenze EEKO
         * pocita `adr = pole - 2*sirka`, takze registr drzi `hd_addr - 3808`
         * (`0x04801000 -> 0x04800120`, overeno v B1271 na bit). Rovnost tedy
         * nemohla nastat NIKDY a vyska se nezvedla, ackoli presmerovani DRZELO.
         * ⇒ Ted se testuje, jestli adresa lezi v NASEM chunku. */
        uint32_t lo = (hd_addr > 0x2000u) ? (hd_addr - 0x2000u) : 0u;
        uint32_t hi = hd_addr + hd_chunk;
        if (!((a08 & 0x3FFFFFFFu) >= lo && (a08 & 0x3FFFFFFFu) < hi)) { pl_wait++; return; }
        plb_arm = 1;
    }
    /* B1253b — ODLOZENE NASAZENI ZRUSENO. V B1253 melo 8s zpozdeni oddelit
     * „zdrave LV pred" od „efekt po", ale stalo na domnence, ze se hook vola
     * kazdy snimek. NEVOLA: `SSDEV_StartSsDevelopPath` bezi **jen pri stavbe
     * cesty** (`hits=38`, vsechny do t=2257 ms) ⇒ `try=0`, zapis nikdy neprisel.
     * Ted se substituuje hned pri prvnim volani; oddeleni v case zajisti
     * zoom-bounce (x5 -> 1x3), ktery cestu prestavi a hook zavola znovu. */
    uint32_t now = (uint32_t)get_ms_clock();
    if (!pl_t0) pl_t0 = now ? now : 1;
    pl_try++;
    volatile uint32_t *p1 = (volatile uint32_t *)(a + PL_OFF1);
    uint32_t v1 = *p1;
    if (v1 == PL_NAT)      { *p1 = PL_TGT; pl_sub++; pl_seen++;
                             if (!pl_tsub) pl_tsub = now ? now : 1;
                             pl_rb = *p1; }                       /* zpetne cteni */
    else if (v1 == PL_TGT) { pl_seen++; }                        /* drzi z minula */
    else                   { pl_rev++; }                         /* neco jineho */
    if (PL_DO2) {
        volatile uint32_t *p2 = (volatile uint32_t *)(a + PL_OFF2);
        if (*p2 == PL_NAT) { *p2 = PL_TGT; pl_sub2++; }
    }
    if (PL_DO3) {                       /* B1274: strop (g_config+0x188) */
        volatile uint32_t *p3 = (volatile uint32_t *)(a + PL_OFF3);
        if (*p3 == PL_NAT) { *p3 = PL_TGT; pl_sub3++; }
        pl_rb3 = *p3;
    }
}

/* ═══ B1271 — ADRESA BUFFERU SE PODSTRCI V `param_2` ══════════════════════
 * Dohledano merenim: `g_config+0x134` ma v celem EEKO obrazu **jediny
 * zapisovac** — `FUN_01e153e6` (`0x01E1544E`), ktery tam kopiruje pole
 * z IPC payloadu. A ta hodnota (`0x4EE00000` / `0x54000000`) je v ICU
 * v **`param_2` u `SSDEV_StartSsDevelopPath`**:
 *     param_2 = 0x46690 (develop-job struct)
 *       +0x18 = 0x4EE00000   <- buffer A
 *       +0x1C = 0x54000000   <- buffer B  (obe hodnoty jsme videli v g_configu)
 *       +0x28/+0x34 = ukazatele 0x4069xxxx = presne bloky, ktere pak dostavaji
 *                     obalky EekoSsrawToYuvLvPath.c (nase hooky idx 2 a 3)
 * ⇒ Podstrcime svoje adresy PRAVE TADY — synchronne, v okamziku, kdy ICU job
 *   predava dal. Zadny reassert z pollu, zadny zavod.
 * Dvojity buffer zustava zachovan: dostane dve RUZNE adresy z naseho 41 MB
 * chunku, aby se nemenilo chovani pipeline. */
#define PLBUF_A  0x18u
#define PLBUF_B  0x1Cu
static volatile uint32_t plb_bs = 0, plb_brev = 0;
static uint32_t plb_bufA = 0, plb_bufB = 0;

static void pl_bufsub(uint32_t p2)
{
    if (!PLBUF || !hd_addr || hd_via != 1u) return;
    if (!p2 || (p2 & 3u)) return;
    if (lv_dispsize != 1 || shamem_read(0xC0F06804u) != 0x0962011Bu) return;
    if (!plb_bufA) {
        plb_bufA = hd_addr;
        plb_bufB = (hd_addr + HD_NEED + 0xFFFu) & ~0xFFFu;   /* druhy buffer za prvnim */
        if ((plb_bufB + HD_NEED) > (hd_addr + hd_chunk)) plb_bufB = plb_bufA;
    }
    volatile uint32_t *a = (volatile uint32_t *)(p2 + PLBUF_A);
    volatile uint32_t *b = (volatile uint32_t *)(p2 + PLBUF_B);
    if (*a != plb_bufA) { if (plb_bs) plb_brev++; *a = plb_bufA; plb_bs++; }
    if (*b != plb_bufB) { *b = plb_bufB; }
}

static void pl_capture(int i, uint32_t *regs)
{
    pl_hits[i]++;
    uint32_t a = regs[0];
    /* B1253: puvodni filtr zahazoval **uncacheable alias `0x4xxxxxxx`**, ktery
     * Canon bezne pouziva — proto melo idx 2/3/4 v B1252b `bad = hits`. */
    if (!pl_okptr(a)) { pl_bad[i]++; return; }

    if (i == 0) pl_bufsub(regs[1]);          /* B1271: adresa bufferu do param_2 */
    if (PL_SUB && i == 0) pl_substitute(a);  /* teprve pak vyska (pod hradlem) */
    int slot;
    if (lv_dispsize == 1 && shamem_read(0xC0F06804u) == 0x0962011Bu) slot = 0;
    else if (lv_dispsize == 5) slot = 1;
    else return;
    if (pl_ok[i][slot]) return;
    uint32_t b = a - PL_BACK;
    for (uint32_t k = 0; k < PL_WN; k++) pl_w[i][slot][k] = (uint32_t)MEM(b + 4u * k);
    for (int q = 0; q < 4; q++) pl_r[i][slot][q] = regs[q];
    if (i == 0) {                       /* stavitel: jeste okno kolem param_2 */
        uint32_t a2 = regs[1];
        if (pl_okptr(a2)) {
            uint32_t b2 = a2 - PL_BACK;
            for (uint32_t k = 0; k < PL_WN; k++) pl_w2[slot][k] = (uint32_t)MEM(b2 + 4u * k);
            pl_ptr2[slot] = a2;
        }
    }
    pl_ptr[i][slot] = a;
    pl_t[i][slot]   = (uint32_t)get_ms_clock();
    pl_ok[i][slot]  = 1;
    pl_new = 1;
}
static void pl_h0(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(0, regs); }
static void pl_h1(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(1, regs); }
static void pl_h2(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(2, regs); }
static void pl_h3(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(3, regs); }
static void pl_h4(uint32_t *regs, uint32_t *stack, uint32_t pc) { (void)stack;(void)pc; pl_capture(4, regs); }

static void pl_write(void)
{
    FILE *f = FIO_CreateFile(log_path("PAYLOAD.TXT"));
    if (!f) return;
    static char b[1600]; int n = 0;
    n = snprintf(b, sizeof(b),
        "# B1252 PAYLOAD — ICU strana (jen cteni). Modul EekoRawToSsrawToYuvPath.c\n"
        "# hdsz = (g_config+0x144 << 16) | 2*(g_config+0x150)\n"
        "# X1/1x3: 1274 a 1904   |   x5: 768 a 1152\n"
        "# H idx addr hits bad ret ptr_X1 ptr_x5 t_X1 t_x5\n");
    for (int i = 0; i < PL_N; i++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "H %d %x %d %d %d %x %x %d %d\n",
            i, (unsigned)pl_a[i], (int)pl_hits[i], (int)pl_bad[i], (int)pl_ret[i],
            (unsigned)pl_ptr[i][0], (unsigned)pl_ptr[i][1],
            (int)pl_t[i][0], (int)pl_t[i][1]);
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
        "# SUB on=%d nat=%d tgt=%d off1=%x off2=%x t0=%d tsub=%d zpetne=%d | try=%d sub=%d sub2=%d drzi=%d jine=%d ceka=%d\n"
        "# PLBUF on=%d via=%d adr=%x chunk=%x | armed=%d a08=%x gcfg=%x\n"
        "# PLBUF2 bufA=%x bufB=%x | subs=%d navratu=%d\n"
        "# STROP off3=%x subs3=%d zpetne3=%d\n",
        (int)PL_SUB, (int)PL_NAT, (int)PL_TGT, (unsigned)PL_OFF1, (unsigned)PL_OFF2,
        (int)pl_t0, (int)pl_tsub, (int)pl_rb, (int)pl_try, (int)pl_sub, (int)pl_sub2, (int)pl_seen, (int)pl_rev, (int)pl_wait,
        (int)PLBUF, (int)hd_via, (unsigned)hd_addr, (unsigned)hd_chunk,
        (int)plb_arm, (unsigned)plb_a08, (unsigned)MEM(PLBUF_G),
        (unsigned)plb_bufA, (unsigned)plb_bufB, (int)plb_bs, (int)plb_brev,
        (unsigned)PL_OFF3, (int)pl_sub3, (int)pl_rb3);
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# R idx slot r0 r1 r2 r3\n");
    for (int i = 0; i < PL_N; i++)
        for (int sl = 0; sl < PL_SLOTS; sl++) {
            if (!pl_ok[i][sl]) continue;
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "R %d %d %x %x %x %x\n", i, sl,
                (unsigned)pl_r[i][sl][0], (unsigned)pl_r[i][sl][1],
                (unsigned)pl_r[i][sl][2], (unsigned)pl_r[i][sl][3]);
        }
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# P slot ptr_param2\n");
    for (int sl = 0; sl < PL_SLOTS; sl++)
        n += snprintf(b + n, sizeof(b) - (unsigned)n, "P %d %x\n", sl, (unsigned)pl_ptr2[sl]);
    /* M = kde v bloku lezi hledane hodnoty (offset vuci ptr, muze byt zaporny) */
    n += snprintf(b + n, sizeof(b) - (unsigned)n,
                  "# M idx slot off hodnota   (off vuci ukazateli)\n");
    for (int i = 0; i < PL_N; i++)
        for (int sl = 0; sl < PL_SLOTS; sl++) {
            if (!pl_ok[i][sl]) continue;
            for (uint32_t k = 0; k < PL_WN; k++) {
                uint32_t v = pl_w[i][sl][k];
                int want = sl == 0 ? (v == 1274u || v == 1275u || v == 1273u ||
                                      v == 1904u || v == 1903u || v == 3808u)
                                   : (v ==  768u || v ==  769u || v ==  767u ||
                                      v == 1152u || v == 1151u || v == 2304u);
                if (!want) continue;
                if (n > (int)sizeof(b) - 60) break;
                n += snprintf(b + n, sizeof(b) - (unsigned)n, "M %d %d %d %d\n",
                              i, sl, (int)(4 * (int)k - (int)PL_BACK), (int)v);
            }
        }
    /* D = pole, ktere se mezi X1 a x5 ZMENILO = kandidat na zivy zdroj */
    n += snprintf(b + n, sizeof(b) - (unsigned)n, "# D idx off X1 x5\n");
    for (int i = 0; i < PL_N; i++) {
        if (!pl_ok[i][0] || !pl_ok[i][1]) continue;
        for (uint32_t k = 0; k < PL_WN; k++) {
            uint32_t v0 = pl_w[i][0][k], v1 = pl_w[i][1][k];
            if (v0 == v1) continue;
            if (n > (int)sizeof(b) - 60) break;
            n += snprintf(b + n, sizeof(b) - (unsigned)n, "D %d %d %d %d\n",
                          i, (int)(4 * (int)k - (int)PL_BACK), (int)v0, (int)v1);
        }
    }
    FIO_WriteFile(f, b, n);
    /* cele bloky, jen nenulova slova */
    static char w[3000];
    for (int i = 0; i < PL_N; i++)
        for (int sl = 0; sl < PL_SLOTS; sl++) {
            if (!pl_ok[i][sl]) continue;
            int wn = snprintf(w, sizeof(w), "# --- blok %d slot %d ptr=%x\n",
                              i, sl, (unsigned)pl_ptr[i][sl]);
            for (uint32_t k = 0; k < PL_WN; k++) {
                if (!pl_w[i][sl][k]) continue;
                if (wn > (int)sizeof(w) - 48) { FIO_WriteFile(f, w, wn); wn = 0; }
                wn += snprintf(w + wn, sizeof(w) - (unsigned)wn, "W %d %x %d\n",
                               (int)(4 * (int)k - (int)PL_BACK),
                               (unsigned)pl_w[i][sl][k], (int)pl_w[i][sl][k]);
            }
            if (wn) FIO_WriteFile(f, w, wn);
        }
    /* druhe okno stavitele (param_2) */
    for (int sl = 0; sl < PL_SLOTS; sl++) {
        if (!pl_ptr2[sl]) continue;
        int wn = snprintf(w, sizeof(w), "# --- param_2 slot %d ptr=%x\n",
                          sl, (unsigned)pl_ptr2[sl]);
        for (uint32_t k = 0; k < PL_WN; k++) {
            if (!pl_w2[sl][k]) continue;
            if (wn > (int)sizeof(w) - 48) { FIO_WriteFile(f, w, wn); wn = 0; }
            wn += snprintf(w + wn, sizeof(w) - (unsigned)wn, "V %d %x %d\n",
                           (int)(4 * (int)k - (int)PL_BACK),
                           (unsigned)pl_w2[sl][k], (int)pl_w2[sl][k]);
        }
        if (wn) FIO_WriteFile(f, w, wn);
    }
    FIO_CloseFile(f);
}

/* ═══ R062 — DIFERENCNI MAPA GEOMETRIE PRI ZMENE ROZLISENI ══════════════════
 * User 2026-08-30: „rozliseni je nase, ta pipeline neni delana na toto rozliseni.
 * Spise jsme meli najit vsechna mista, kde se originalni hodnoty ukazuji a ktere
 * teoreticky musime ovlivnit. Idealne je rozlisit prepinanim rozliseni a hledat je."
 *
 * ⇒ Konec hledani po jednom registru. Tohle vyrobi MAPU: vsechna slova v RAM,
 * ktera se zmeni PRAVE prepnutim 3x3 -> 1x3. To je presne mnozina mist, kde
 * pipeline drzi svou predstavu o geometrii — vcetne predloh, ktere do registru
 * teprve potecou (Bilaluv `EDMAC_9_Vertical_1` je presne takove misto).
 *
 * Metoda (klasicky tri-snimkovy diff, aby sum neprebil signal):
 *   A  = snimek v 3x3
 *   B  = snimek v 3x3 o ~1,5 s pozdeji   -> sum1 = (A != B)
 *   A' = snimek v 3x3 o ~3 s pozdeji     -> sum |= (A' != B)   (druhy vzorek sumu)
 *   C  = zive cteni v 1x3 po ustaleni    -> zapis (B != C) && !sum
 * Bez sumove masky by vysledek byl utopeny v citacich a bufferech.
 *
 * ⚠️ Tenhle beh je ZAMERNE UPLNE NATIVNI (`TE2SET=0`, zadna deklarace, zadny
 * recover) — jinak by v diffu byly nase vlastni zapisy misto Canonovych hodnot.
 *
 * Rozsahy = `sc_rng`, tedy uz OVERENE (R055/R056 je cetly bez padu):
 *   0x00001000..0x00100000 ICU RAM  (Bilalovy predlohy 0x3E120/0x5976C/0x77170
 *                                    i nase 0xE716C lezi vsechny tady)
 *   0x01E00000..0x01E90000 EEKO     (te2 cache)
 * ⇒ 0x18F000 B = 408 576 slov na snimek; dva snimky + maska ≈ 3,3 MB.
 * Pamet: `srm_malloc_suite(0)` z INIT tasku — jedina cesta, ktera na 5D3 ve
 * filmovem rezimu neco vrati (39 MB) ⇒ [[project_R049_alokace_vysla_adresa_je_spatna_2026_08_29]]. */
#define DIFF_ON     0   /* B1269: VYP. Diff mapa (R062) uz splnila ucel a jeji
                         * `df_alloc()` brala CELOU srm pamet, takze na buffer
                         * pro develop nezbylo nic (`via=0` v B1268). Volani je
                         * z initu odstranene; tenhle prepinac to jen potvrzuje,
                         * aby se `df_*` kod nespoustel s nulovym poolem. */
#define DIFF_MAXHIT 12000u
#define DF_GAP      300u     /* rozestup vzorku sumu v 3x3 — okno je jen ~2 s */
#define DF_SETTLE   2500u    /* po prepnuti do 1x3 nechat pipeline ustalit.
                              * 2,5 s = OVERENA hodnota z B1092 („snimek se poridi sam
                              * 2,5 s po ustaleni kazdeho noveho rezimu"), ne odhad. */

static struct memSuite *df_suite = 0;
static uint32_t *df_b = 0;          /* referencni snimek 3x3 */
static uint32_t *df_t = 0;          /* pracovni snimek (A, pak A') */
static uint8_t  *df_noise = 0;      /* bitmapa: 1 = mesto se meni samo od sebe */
static uint32_t  df_words = 0;
static uint32_t  df_pool = 0, df_poolsz = 0;

static volatile int      df_phase = 0;   /* 0 cekam, 1 mam A, 2 mam masku, 3 hotovo */
static volatile uint32_t df_tA=0, df_tB=0, df_tC=0;
static volatile uint32_t df_noise_n=0, df_hits=0, df_capped=0, df_ms=0;
static volatile uint32_t df_nsamp=0, df_snap_ms=0;   /* kolik vzorku sumu se stihlo */

/* index snimku -> adresa v RAM */
static uint32_t df_addr(uint32_t i)
{
    uint32_t n0 = (sc_rng[0][1] - sc_rng[0][0]) / 4u;
    if (i < n0) return sc_rng[0][0] + i * 4u;
    return sc_rng[1][0] + (i - n0) * 4u;
}

static void df_snap(uint32_t *dst)
{
    uint32_t i = 0;
    for (int r = 0; r < 2; r++)
        for (uint32_t a = sc_rng[r][0]; a < sc_rng[r][1]; a += 4)
            dst[i++] = (uint32_t)MEM(a);
}

/* zapis vysledku — bufferovane, po radcich by to trvalo desitky sekund */
static void df_write(void)
{
    FILE *f = FIO_CreateFile(log_path("DIFF.TXT"));
    if (!f) return;
    static char buf[4096]; int bl = 0;
    static char h[256];
    int n = snprintf(h, sizeof(h),
        "# R062 diferencni mapa 3x3 -> 1x3 (nativni beh, zadne nase zapisy)\n"
        "# tA=%d tB=%d tC=%d ms  slov=%d  snimek=%dms  vzorku_sumu=%d%s\n"
        "# sum=%d  nalezu=%d%s\n"
        "# addr old new\n",
        (int)df_tA,(int)df_tB,(int)df_tC,(int)df_words,
        (int)df_snap_ms,(int)df_nsamp,
        df_nsamp ? "" : "  <<< BEZ SUMOVE MASKY, 3x3 okno bylo prilis kratke",
        (int)df_noise_n,(int)df_hits, df_capped ? " (STROP!)" : "");
    FIO_WriteFile(f, h, n);

    uint32_t hit = 0;
    for (uint32_t i = 0; i < df_words; i++) {
        if (df_noise[i >> 3] & (1u << (i & 7))) continue;
        uint32_t a = df_addr(i);
        uint32_t nv = (uint32_t)MEM(a);
        if (nv == df_b[i]) continue;
        if (hit >= DIFF_MAXHIT) { df_capped = 1; break; }
        hit++;
        int ln = snprintf(buf + bl, sizeof(buf) - (unsigned)bl,
                          "%x %x %x\n", (unsigned)a, (unsigned)df_b[i], (unsigned)nv);
        bl += ln;
        if (bl > (int)sizeof(buf) - 64) { FIO_WriteFile(f, buf, bl); bl = 0; }
    }
    if (bl) FIO_WriteFile(f, buf, bl);
    FIO_CloseFile(f);
    df_hits = hit;
}

static void df_step(uint32_t now, int is3x3, int is1x3)
{
    if (!DIFF_ON || !df_b || df_phase == 3) return;

    /* ═══ FAZE 3x3 — ZADNE FIXNI CEKANI ════════════════════════════════════
     * User 2026-08-30: „v 3x3 si udelej delay… nemuzu to ovlivnit, prepne se
     * samo celkem rychle." Okno JE kratke: v R060 je 3x3 v t=948 a 1x3 uz
     * v t=3138 ⇒ ~2 s, a rozhoduje o nem crop_rec, ne uzivatel.
     * ⚠️ Fixni delay uz nam DVAKRAT minul (R010: 1200 ms i 3000 ms) ⇒ misto
     * cekani se bere PRVNI vzorek, jakmile je LV zive a readout jeste 3x3,
     * a dalsi se pridavaji po `DF_GAP`, dokud 3x3 trva. Kolik se jich stihne,
     * tolik zpresni sumovou masku — a beh nikdy neprijde o referenci.
     *
     * 🔑 Kdyz je potreba 3x3 DLOUHE: **vypnout Crop mood**. Pak se nic samo
     * neprepne a 3x3 trva libovolne dlouho ⇒ vzorku sumu desitky misto ctyr.
     * Je to protokol z **B1092** („Crop mood OFF -> film LV X1 ~8 s = nativni
     * 3x3 reference") ⇒ [[project_recon_round_b1092_predregistered_2026_08_25]]. */
    if (is3x3) {
        if (df_phase == 0) {                       /* B = referencni snimek */
            uint32_t t0 = (uint32_t)get_ms_clock();
            df_snap(df_b);
            df_snap_ms = (uint32_t)get_ms_clock() - t0;
            df_tA = df_tB = now; df_phase = 1;
            return;
        }
        if (df_phase == 1 && (now - df_tB) >= DF_GAP) {   /* dalsi vzorek sumu */
            df_snap(df_t);
            for (uint32_t i = 0; i < df_words; i++)
                if (df_t[i] != df_b[i] && !(df_noise[i >> 3] & (1u << (i & 7)))) {
                    df_noise[i >> 3] |= (uint8_t)(1u << (i & 7)); df_noise_n++;
                }
            df_nsamp++; df_tB = now;
        }
        return;
    }

    /* ═══ FAZE 1x3 — az po ustaleni ════════════════════════════════════════
     * Referenci mame i kdyby se stihl jediny snimek (`nsamp=0`); pak je ale
     * vysledek bez sumove masky a je to v hlavicce souboru videt. */
    if (df_phase == 1 && is1x3) {
        if (!df_tC) { df_tC = now; return; }
        if ((now - df_tC) < DF_SETTLE) return;
        uint32_t t0 = (uint32_t)get_ms_clock();
        df_write();
        df_ms = (uint32_t)get_ms_clock() - t0;
        df_phase = 3;
    }
}

static void df_alloc(void)
{
    if (!DIFF_ON) return;
    df_words = ((sc_rng[0][1] - sc_rng[0][0]) + (sc_rng[1][1] - sc_rng[1][0])) / 4u;
    uint32_t need = df_words * 4u * 2u + ((df_words + 7u) / 8u) + 0x1000u;
    struct memSuite *su = srm_malloc_suite(0);
    if (!su) return;
    struct memChunk *c = GetFirstChunkFromSuite(su);
    if (!c) { srm_free_suite(su); return; }
    uint32_t a  = (uint32_t)GetMemoryAddressOfMemoryChunk(c);
    uint32_t sz = (uint32_t)GetSizeOfMemoryChunk(c);
    if (!a || sz < need) { srm_free_suite(su); return; }
    a = (a + 63u) & ~63u;                     /* R049: zarovnat, ne 4 B */
    df_suite = su; df_pool = a; df_poolsz = sz;
    df_b     = (uint32_t *)a;
    df_t     = (uint32_t *)(a + df_words * 4u);
    df_noise = (uint8_t  *)(a + df_words * 8u);
    for (uint32_t i = 0; i < (df_words + 7u) / 8u; i++) df_noise[i] = 0;
}

/* ══ R057: PREDLOHA VELIKOSTI HD BUFFERU V ICU RAM ══════════════════════════
 * R056 nasel `0x04FA0EE0` (= 1274 x 3808) DVAKRAT vedle sebe na `0x000E716C`
 * a `0x000E7170`, obklopene nulami ⇒ [[reference_hd_velikost_v_RAM_0xE716C_2026_08_29]].
 * Dve kopie sedi na dve stridajici se adresy bufferu ⇒ deskriptor dvojiteho bufferu.
 * `C0F04A10` se pritom NIKDY nezapisuje pres engio (R054) ⇒ registr se plni odsud.
 *
 * Princip je tentyz, ktery jediny v teto serii kdy zabral (te2 cache, R044):
 * NEPSAT do registru, prepsat PREDLOHU a nechat Canona registr naplnit.
 *
 * ⚠️ SMER JE ZAMERNE DOLU. Cil je 2340 radku, ale kdyby registr rekl 2340 a
 * skutecna alokace mela 1274, DMA by pretekla do cizi pameti. Proto se nejdriv
 * BEZPECNE dokazuje mechanismus: 1274 -> **1273**, tedy o radek MIN. Kdyz
 * `C0F04A10` nasleduje na `4f90ee0`, je predloha pakou a teprve pak se pujde nahoru
 * (spolu s vlastnim, dost velkym bufferem).
 * Klicuje se HODNOTOU (`0x04FA0EE0`), takze se nikdy nepise pres neco jineho. */
#define E7_SET  0   /* R058: mrtve — ta dve slova jsou zrcadlo, ne predloha */
#define E7_A    0x000E716Cu
#define E7_B    0x000E7170u
#define E7_NAT  0x04FA0EE0u
#define E7_TGT  0x04F90EE0u      /* 1273 x 3808 — o jeden radek MIN, bezpecny smer */
#define E7_WIN  0x000E7100u
#define E7_WN   32
static volatile uint32_t e7_n = 0, e7_rev = 0;
static uint32_t e7_t = 0, e7_a0 = 0, e7_b0 = 0, e7_win[E7_WN];

/* ══ R058: TEST PROPUSTNOSTI — prodlouzit snimkovou periodu ═════════════════
 * Od R046 stoji vsechno na jednom pevnem faktu: `C0F11394 = 2340` obraz zastavi,
 * vsechno ostatni drzi. Vyklad „je to presah HD bufferu" byl ale DOMNENKA — stal
 * jen na tom, ze `hdsz` zustava 1274 — a **nikdy se neotestoval**, protoze `hdsz`
 * se nepodarilo zmenit ani jednou z OSMI cest (poll, `SetEDmac`, `_EngDrvOut`,
 * RAM predloha) ⇒ [[project_R057_predloha_je_jen_zrcadlo_2026_08_29]].
 *
 * Zbyva druha vetev, ohlasena uz v R051: **develop nestihne 2340 radku ve snimkove
 * periode**. Testuje se primo a JEDNOU promennou — periodu prodlouzime 2x.
 *
 * ⚠️ POZOR NA VYKLAD: `CLAUDE.md` ma `C0F06xxx` na dead-listu jako PAKU pro tear
 * (senzor ma V-headroom, V_total 2600 vs RAW_V 2402). Tady se nepouziva jako paka,
 * ale jako RIZENA PROMENNA testu — a i kdyby test vysel, reseni to samo o sobe
 * neni (nizsi fps je cena, ne cil). Tuhle distinkci nesmichat.
 *
 * TimerB `C0F06014` = V_total; vetsi hodnota = delsi perioda = nizsi fps.
 * Nativ se CTE za behu, nehada se, a nasobi dvema. */
#define FPSX     0   /* R060: vypnuto — R059 propustnost vyloucil */
#define TMR_B    0xC0F06014u
#define FPS_MUL  2
static volatile uint32_t fx_n = 0, fx_rev = 0;
static uint32_t fx_t = 0;

/* R060: SIZE se NENASAZUJE. `C0F11394` nas zastavilo 13 kol po sobe a Bilal ho
 * v souvislosti s vyskou nahledu vubec nezminuje — jeho cesta je 08184 + EDMAC#9.
 * Tenhle beh testuje JEHO cestu, ne nasi. */
/* ═══ B1239 — `C0F11394` ZKUSIT PRIMO, ted uz s funkcni sadou ═════════════
 * Retez uzavren (2026-08-30):
 *  - `C0F11394` se za behu **nepise ani jednou** (`g94_seen=0`, `ga0_seen=0`)
 *    a to i pres bounce ⇒ neni to zavod, nikdo o nej nesoupeři.
 *  - V EEKO je jeho zapisovatel `fn_01E074D8` (formule `(V-1)<<16|(H-1)`,
 *    `V = [src+0x10]`, v modu 2 delene TREMI = 1x3 binning), ale **nema v celem
 *    EEKO image zadneho volajiciho** (ani BL, ani B.W, ani ukazatel) ⇒ mrtvy kod.
 *  - V ICU patri `C0F11394` do tabulky dvojic registru `@0xFF68B7DC`, tedy do
 *    rodiny generatoru `FUN_ff68b1f8` / `FUN_ff68b91c` — a ta se v X1 **NEVOLA**
 *    (R030: `GEN hits=0`).
 * ⇒ V X1 se `C0F11394` nastavi **jednou pri stavbe cesty** (jako `C0F11548`,
 *   R031) a **uz nikdy**. Nikdo ho nedrzi, nikdo ho nevraci.
 *
 * A hlavne: B1227 dokazal, ze **zed neni `11394`** — mrzela DEKLARACE psana
 * `engio_write` z pollu, kterou uz nahradila substituce a LV zije.
 * ⇒ Tedy poprve muzeme `11394` zapsat primo, v sestave, ktera drzi.
 * Zapisuje se az v 12 s, dlouho po te2 (~3 s) a po deklaraci, aby sel pripadny
 * efekt v case jednoznacne pripsat. */
#define SIZE_DELAY 12000
static uint32_t sz_t = 0, sz_chg0 = 0, sz_hd0[2], sz_hd1[2];
/* R045: v R044 se deklaracni strana VRATILA na nativni behem ~2 s (t=3126 zapsano,
 * t=5169 uz SIZE zpet, t=13221 vsechno zpet) — psalo se totiz JEN JEDNOU.
 * Resizer pak cekal 2340 radku, ale producent dodaval 1274. Tohle to drzi. */
static volatile uint32_t t4_rev = 0;
static uint32_t t4_after[5];

/* ══ R043: SELEKTOROVA PAKA — zmenit VSTUP EEKO, ne registr ═════════════════
 * R042 zmeril dve veci, ktere dohromady davaji tenhle test:
 *  1. Zapis hodnot do C0F11548 mrzne BEZ OHLEDU na casovani (i pri prestavbe cesty).
 *  2. Obnovu instance po bounci NEVIDELA ani jedna ze CTYR ICU cest
 *     (L15/I15/S15/GEN = 0) pri aktualizovanem shadow ⇒ programuje ji EEKO.
 * ⇒ Paka nemuze byt na registru. Musi byt na VSTUPU EEKO.
 *
 * EEKO vybira radek podle `g_config[0]` z tabulky 0x01E4C284 (krok 0x38)
 * ⇒ [[reference_EEKO_CESTA_ROZKLICOVANA_2026_08_29]]. Tabulka prectena z ROM
 * (ROM 0xFF91A8C4, EEKO base overen shodou celeho blobu):
 *     idx 1 : 1 -> 1        1:1        <- ZIVY v 1x3 X1
 *     idx 2 : 107 -> 120    1.12       zvetsuje
 *     idx 3 : 637 -> 426    0.669      ZMENSUJE
 *     idx 4 : 637 -> 540    0.848      ZMENSUJE  <- Canon ho pouziva ve FOTO LV (1274->1080)
 * Berem idx 4: jedina zmensovaci konfigurace, o ktere vime, ze na tomhle
 * kremiku prokazatelne bezi. Vstup 637 sedi na soucasny tok (637/640).
 * NIC SE NEHADA — je to Canonuv vlastni radek, jen jinak vybrany.
 *
 * A ZALEZI NA POradi: g_config[0] se prepise DRIV, nez prijde bounce, protoze
 * instanci EEKO preprogramuje prave pri navratu z x5 (R042, t=10269).
 * Bounce je zaroven ZACHRANNA BRZDA — R042 ukazal, ze zmrzlou LV ozivi. */
#define GSEL     0   /* R044: vypnuto — R043 dokazal, ze g_config[0] vyber neridi */
static volatile uint32_t gsel_n = 0, gsel_rev = 0;
static uint32_t gsel_t = 0, gsel_nat = 0xFFFFFFFFu, gsel_after = 0xFFFFFFFFu;
static uint32_t gsel_oct0[8], gsel_oct1[8];

/* R042/A: kdy vlastne bezi init? R031 nasel C0F11548 uz v t~876 ms; prvni poll
 * ctecky byva az t~990 ms. Tahle jedna hodnota rozhodne, jestli muze byt modul
 * vubec nekdy dost brzy, nebo jestli je ta cesta principialne zavrena. */
static uint32_t t_init = 0;

/* ══ R042/B: SELEKTOR KONFIGURACE — Bilaluv vlastni nalez na 5D3 ════════════
 * Bilal, unor 2023, o 5D3: „Now I found the function which SELECT/TOGGLE among
 * YUV configuration (or at least sets zoom ratio?), I could FORCE x5 preview into
 * x10 preview (vice versa) for the first time."
 * A precedens ze 700D: „By LOCKING THE REGISTERS BETWEEN x5 AND x10 you can bring
 * x10 real-time preview into x5 vice versa."
 * ⇒ On nemenil HODNOTY, on menil VYBER konfigurace. To vysvetluje, proc nam
 * 7 kol zapisu hodnot mrzlo.
 *
 * Nas kandidat na tutez funkci: `FUN_ff323660(param_1, dst, IDX, mode, flag)`
 * — podle `idx` v r2 poskládá deskriptor cesty do RAM `0x00045560` (`+0x08` = engio list).
 * `FF15ADC8` ji vola 7x s idx = 0,1,5,6,2,0xF,0x10.
 * ⇒ [[reference_kdo_aplikuje_engio_listy_5d3_2026_08_29]]
 *
 * TOHLE KOLO JE PASIVNI: jen zaznam, ktere idx a od koho v realu tecou, at pak
 * substituce miri na konkretni volani a ne naslepo. */
#define SEL_HOOK_ADDR 0xFF323660u
#define SEL_HOOK_ORIG 0xE92D41F0u        /* push {r4,r5,r6,r7,r8,lr} */
#define SEL_RING 24
static int sel_ret = -1;
static volatile uint32_t sel_hits = 0, sel_seen = 0;
static uint32_t sel_r0[SEL_RING], sel_dst[SEL_RING], sel_idx[SEL_RING], sel_r3[SEL_RING];
static uint32_t sel_ca[SEL_RING], sel_ms[SEL_RING], sel_ds[SEL_RING], sel_r68[SEL_RING];

static void sel_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    sel_hits++;
    uint32_t i = sel_seen % SEL_RING;
    sel_r0[i]  = regs[0];
    sel_dst[i] = regs[1];
    sel_idx[i] = regs[2];
    sel_r3[i]  = regs[3];
    sel_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    sel_ds[i]  = (uint32_t)lv_dispsize;
    sel_r68[i] = (uint32_t)shamem_read(0xC0F06804u);
    sel_ms[i]  = (uint32_t)get_ms_clock();
    sel_seen++;
}

/* ══ R042/C: SADA ZAPSANA PRI PRESTAVBE CESTY, ne na ustalene LV ════════════
 * R033-R039 psaly celou sadu na USTALENOU LV a vzdy zamrzly. R040/R041 dokazaly,
 * ze pri bounce se cesta PRESTAVUJE (`b4_hook` strili 4x, stridave x5 a 1x3) —
 * a to je jedine casovani, ktere jsme nikdy nezkusili. B983 navic ukazal, ze
 * synchronni zapis primo v `b4_hooku` dosedne.
 * Poradi je dane [[project_user_edmac24_hypothesis_confirmed_2026_08_25]]:
 * redirect MUSI byt prvni, jinak se 2340 radku sype do bufferu na 1318.
 * Hodnoty jsou z MILNIK 4 / R035-R036, kde vsechny prokazatelne DOSEDLY (rev=0). */
#define B4SET 0   /* R043: vypnuto — R042 dokazal, ze zapis hodnot mrzne bez ohledu na casovani */
static volatile uint32_t b4set_n = 0;
static uint32_t b4set_t = 0, b4set_oct[8], b4set_prod[3];
static uint32_t b4s_edmac[] = { 0xC0F26808u, 0x0188F800u,
                                0xC0F26810u, 0x09230010u, 0xFFFFFFFFu };
static uint32_t b4s_prod[]  = { 0xC0F08184u, 0x00000923u,
                                0xC0F38024u, 0x09230207u,
                                0xC0F11394u, 0x0923076Fu, 0xFFFFFFFFu };
static uint32_t b4s_oct[]   = { 0xC0F11548u, 0x00000000u,   /* ZMENSOVANI (out<in) */
                                0xC0F1154Cu, 0x00400075u,   /* 64/117 = 2340->1280 */
                                0xC0F11550u, 0x00090000u,   /* faze (R034: neskodna) */
                                0xC0F11554u, 0x00000000u,
                                0xC0F11558u, 0x000004FFu,   /* out-1 = 1279 = okno */
                                0xC0F1155Cu, 0x0923076Fu,   /* in = 2340 x 1904 */
                                0xC0F11560u, 0x00000000u,
                                0xC0F11564u, 0x00000000u, 0xFFFFFFFFu };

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

    /* R042/C — cela koherentni sada PRI PRESTAVBE, jednou, jen na 1x3 pruchodu */
    if (B4SET && !b4set_n && p[0] == 1u
        && shamem_read(0xC0F06804) == 0x0962011Bu)
    {
        b4set_n++;
        b4set_t = (uint32_t)get_ms_clock();
        engio_write(b4s_edmac);                  /* 1 — redirect NEJDRIV */
        engio_write(b4s_prod);                   /* 2 — producent + develop-OUT SIZE */
        engio_write(b4s_oct);                    /* 3 — osmice resizeru */
        b4set_prod[0] = (uint32_t)shamem_read(0xC0F08184u);
        b4set_prod[1] = (uint32_t)shamem_read(0xC0F38024u);
        b4set_prod[2] = (uint32_t)shamem_read(0xC0F11394u);
        for (int k = 0; k < 8; k++)
            b4set_oct[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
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
        static char h[400];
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
static volatile uint32_t gen_hits = 0, gen_seen = 0, gen_sub = 0;
static uint32_t gen_ca[GEN_RING], gen_in[GEN_RING], gen_out[GEN_RING];
static uint32_t gen_p2[GEN_RING], gen_p4[GEN_RING], gen_ds[GEN_RING], gen_ms[GEN_RING];
/* R040: param_7 = ukazatel na ROZMEROVOU strukturu (generator z ni bere +0x14 osmice).
 * Syrovy disasm FUN_ff68b1f8: `ldr r4,[sp,#40]` = param_7, pak `ldr r0,[r4,#8]` ...
 * Jeji rozlozeni NEZNAME — tohle kolo je prvni, co ji uvidi. */
static uint32_t gen_dp[GEN_RING], gen_dw[GEN_RING][8];

/* R040: substituce pomeru primo v argumentech Canonova generatoru.
 * DEFAULT 0 (jen cteni) — zapnout az AZ BUDE ZNAME rozlozeni gen_dw, protoze
 * zmena samotneho pomeru pri nezmenenych rozmerech da vystup 1274*64/117 = 697
 * do okna 1280, coz podle [[project_lever_rule_corrected_2026_08_25]] zabiji
 * obraz stejne jako vystup vetsi nez okno. */
#define GEN_SUB     0
#define GEN_SUB_IN  117      /* 2340/1280, GCD=20 => 117/64 */
#define GEN_SUB_OUT 64

static void gen_hook(uint32_t *regs, uint32_t *stack, uint32_t pc)
{
    gen_hits++;
    uint32_t i = gen_seen % GEN_RING;
    uint32_t in  = stack ? stack[0] : 0;
    uint32_t out = stack ? stack[1] : 0;
    uint32_t dp  = stack ? stack[2] : 0;
    gen_ca[i]  = (uint32_t)PATCH_HOOK_CALLER();
    gen_p2[i]  = regs[1];
    gen_p4[i]  = regs[3];
    gen_in[i]  = in;
    gen_out[i] = out;
    gen_dp[i]  = dp;
    if (dp >= 0x1000u && dp < 0x20000000u)
        for (int j = 0; j < 8; j++) gen_dw[i][j] = (uint32_t)MEM(dp + 4u * (uint32_t)j);
    else
        for (int j = 0; j < 8; j++) gen_dw[i][j] = 0;
    gen_ds[i]  = (uint32_t)lv_dispsize;
    gen_ms[i]  = (uint32_t)get_ms_clock();
    gen_seen++;
    /* klicovano HODNOTOU, ne lv_dispsize — zive X1 ma presne 637/640 */
    if (GEN_SUB && stack && in == 637u && out == 640u) {
        stack[0] = (uint32_t)GEN_SUB_IN;
        stack[1] = (uint32_t)GEN_SUB_OUT;
        gen_sub++;
    }
}

/* ══ R040: BOUNCE — donutit Canona CESTU PRESTAVET ═══════════════════════════
 * R030 mel tenhle hook armovany uz od nacteni modulu a presto `hits=0`, a R031
 * ukazal, ze `C0F11548` je SET-ONCE (nastaveno v t~876 ms, 26 s se ho nikdo
 * nedotkne). ⇒ V bezici X1 LV se konfigurator resizeru NEVOLA — chybi SPOUSTEC.
 * Bilal na EOSM ma tentyz problem a resi ho nativnim zoom-bounce; tohle je jeho
 * ekvivalent na 5D3. Bounce jde pres PROP_LV_DISPSIZE pod uilockem, jako to dela
 * jeho `crop_rec.c` (ff. 3125-3129), s odstupem od startu LV, at se cesta ustali.
 * JEDINA otazka tohohle kola: prestavi bounce cestu tak, ze generator vystreli? */
#define BOUNCE       1
#define BOUNCE_DELAY 3000
extern void gui_uilock(int what);
static int bnc_req = 0, bnc_done = 0, bnc_ds0 = 0, bnc_ds1 = 0;
static uint32_t bnc_gen0 = 0, bnc_gen1 = 0;
static uint32_t bnc_before[8], bnc_after[8];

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
/* R040: VYPNUTO. Tohle kolo netestuje nas zapis do MMIO, ale to,
 * jestli osmici postavi CANON SAM po prestavbe cesty. */
#define FULL_SET 0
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
static volatile uint32_t fs_step = 0, gc_wr = 0, gc_rev = 0, g1_rev = 0;
static uint32_t g1_after = 0xFFFFFFFFu;
static uint32_t fs_t[5];
static uint32_t fs_after_e[2], fs_after_p[3], fs_after_g[4];
static volatile uint32_t size_rev = 0;

#define OCT_WRITE 0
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

/* ══ R041: ZAVOLAT CANONUV KONFIGURATOR SAM ═════════════════════════════════
 * R040 uzavrel vsechny pasivni cesty: bounce cestu prokazatelne prestavel
 * (x5 a zpet, b4_hook 4x, engio listy z LVx1_StartPreproPath), a presto
 * `FUN_ff68b91c` nevystrelil a osmice se nezmenila. ⇒ C0F11548 se nastavuje
 * jednou pri inicializaci a zadny hook behem LV ji nechyti.
 *
 * Zbyva Bilaluv princip dotazeny do konce: NEPSAT do MMIO, ale nechat celou
 * koherentni praci (enable reg, faze, poradi jednotek, resource lock) udelat
 * CANONA — jen mu podstrcit jine cislo. Vstup do jeho konfiguratoru zname:
 *     FUN_ff5132dc(struct*)  "__PathDrvWrap_EekoLesserResizePathController"
 * a jeho ZIVOU, uplne vyplnenou strukturu taky: RAM 0x00045620
 * (literal @0xFF15F334, predava se v FUN_ff15f49c).
 *
 * NIC SE NEHADA: bereme Canonovu vlastni strukturu, zkopirujeme ji a menime
 * v kopii JEDINE dve pole — svisly pomer:
 *     +0x30 = V OUT   640 -> 64      (2340 -> 1280, GCD 20 => 117/64)
 *     +0x34 = V IN    637 -> 117
 * Smer osmice se NEZADAVA — generator si ho odvodi porovnanim
 * (`IN < OUT` = zvetseni), takze 117 > 64 znamena ZMENSOVANI.
 * ⇒ [[reference_kde_se_bere_637_640_v_X1_2026_08_29]]
 *
 * SAMO-HRADLO: volame JEN kdyz `+0x30/+0x34` opravdu ctou 640/637, tedy kdyz
 * ta struktura POPISUJE ZIVY NAHLED. Kdyz ne, jen se zaloguje a NEVOLA se
 * (klicujeme HODNOTOU, ne lv_dispsize ⇒ [[STAV_AKTUALNI]]).
 *
 * ⚠️ RIZIKO: tohle je nejinvazivnejsi krok, jaky jsme udelali — konfigurator
 * bere resource lock a prepisuje registry. Muze to skoncit tvrdym zatuhnutim
 * (vyndat baterii). Proto se PRED volanim vynuti zapis logu, aby i po hangu
 * bylo v READER.TXT videt, ze jsme se k volani dostali a s jakymi hodnotami. */
#define CFG_CALL   0   /* R042: vypnuto — struktura 0x45620 je nulova (R041) a jedna paka na jeden test */
#define CFG_STRUCT 0x00045620u
#define CFG_CTRL   0x00038B58u
#define CFG_FUN    0xFF5132DCu
#define CFG_V_OUT  64
#define CFG_V_IN   117
/* 0 = jeste nic · 1 = klic nesedi, NEVOLANO · 2 = tesne pred volanim · 3 = po navratu */
static volatile int cfg_state = 0;
static int cfg_t = 0;
static uint32_t cfg_before[20], cfg_copy[20], cfg_ctrl[8], cfg_oct[8];

static void write_row(void)
{
    if (!rows)
    {
        len = snprintf(buf, sizeof(buf),
            "cam_dump v2 (2026-08-27) — pasivni ctecka, zadny zapis do pipeline\n"
            "t ds req app mi1 6804 08184 38024 11394 1a00c "
            "11548 1154c 1155c 11ac8 11acc 3b054 383d4 383dc g0 g1 chg age "
            "hdadr hdsz ed9 a00 i1 i2 te2row\n");
    }

    if (len >= (int)sizeof(buf) - 200) return;

    len += snprintf(buf + len, sizeof(buf) - len,
        "%d %d %x %x %d %x %x %x %x %x %x %x %x %x %x %x %x %x %d %d %d %d %x %x %x %x %d %d %x\n",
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
        (unsigned)shamem_read(0xC0F04910u),
        (unsigned)shamem_read(0xC0F04A00u),
        /* B1225: selektor konfigurace te2 — indexy ze structu 0x01E8053C
         * (`fn_01e1744c`: radek = TE2_BASE + i1*0x488 + i2*0xE8)
         * ⇒ [[reference_kdo_cte_te2_2026_08_30]] */
        (int)MEM(SEL_TE2 + 0x10u),
        (int)MEM(SEL_TE2 + 0x14u),
        (unsigned)(TE2_BASE + (uint32_t)MEM(SEL_TE2 + 0x10u) * 0x488u
                            + (uint32_t)MEM(SEL_TE2 + 0x14u) * 0xE8u));

    rows++;

    FILE *f = FIO_CreateFile(log_path("READER.TXT"));
    if (f)
    {
        FIO_WriteFile(f, buf, len);
        static char ft[2400];   /* R028: +3 radky, at se nic tise neusekne */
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
            "CTX:   hotovo=%d | HD sloty=%d hook_subs=%d | E8 subs=%d rev=%d radku=%d | MT 3x3=%d 1x3=%d\n"
            "NATIV: n=%d nalezu=%d cap=%d %dms  moje_bss=%x  (ML 69500..deb40 vyrazen)\n"
            "DIFF:  faze=%d slov=%d pool=%x sz=%x snimek=%dms | tA=%d tB=%d tC=%d vzorku=%d | sum=%d nalezu=%d cap=%d zapis=%dms\n"
            "ED9R:  n=%d envrev=%d   <- adresa RAM predlohy (= Bilaluv EDMAC_9_Vertical_1)\n"
            "  #0 buf=%x ms=%d ds=%d ca=%x | %x %x %x %x %x %x %x %x\n"
            "  #1 buf=%x ms=%d ds=%d ca=%x | %x %x %x %x %x %x %x %x\n"
            "  #2 buf=%x ms=%d ds=%d ca=%x | %x %x %x %x %x %x %x %x\n"
            "  #3 buf=%x ms=%d ds=%d ca=%x | %x %x %x %x %x %x %x %x\n"
            "  env0 (buf-0x10..+0x30): %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x\n"
            "  envN (ted):             %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x %x\n"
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
            (int)ctx_done,(int)hd_nslot,(int)hd_hsub,(int)e8_sub,(int)e8_rev,(int)e8_rows,(int)mt_b,(int)mt_n,
            (int)sel_b,(int)sel_n,(unsigned)sel_p1,(unsigned)sel_p2,
            (unsigned)MEM(SEL_TE2),(unsigned)MEM(SEL_TE2+4u),
            (unsigned)MEM(SEL_TE2+8u),(unsigned)MEM(SEL_TE2+0xCu),
            (int)MEM(SEL_TE2+0x10u),(int)MEM(SEL_TE2+0x14u),(int)MEM(0x01E805CCu),
            (unsigned)(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x00u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x04u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x08u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x0Cu),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x10u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x14u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x18u),
            (int)MEM(TE2_BASE+(uint32_t)MEM(SEL_TE2+0x10u)*0x488u+(uint32_t)MEM(SEL_TE2+0x14u)*0xE8u+0x1Cu),
            (int)nv_n,(int)nv_hits,(int)nv_capped,(int)nv_ms,(unsigned)(uint32_t)&nv_n,
            (int)df_phase,(int)df_words,(unsigned)df_pool,(unsigned)df_poolsz,(int)df_snap_ms,
            (int)df_tA,(int)df_tB,(int)df_tC,(int)df_nsamp,
            (int)df_noise_n,(int)df_hits,(int)df_capped,(int)df_ms,
            (int)ed9r_n, (int)ed9_env_rev,
            (unsigned)ed9r_buf[0],(int)ed9r_ms[0],(int)ed9r_ds[0],(unsigned)ed9r_ca[0],
            (unsigned)ed9r_w[0][0],(unsigned)ed9r_w[0][1],(unsigned)ed9r_w[0][2],(unsigned)ed9r_w[0][3],
            (unsigned)ed9r_w[0][4],(unsigned)ed9r_w[0][5],(unsigned)ed9r_w[0][6],(unsigned)ed9r_w[0][7],
            (unsigned)ed9r_buf[1],(int)ed9r_ms[1],(int)ed9r_ds[1],(unsigned)ed9r_ca[1],
            (unsigned)ed9r_w[1][0],(unsigned)ed9r_w[1][1],(unsigned)ed9r_w[1][2],(unsigned)ed9r_w[1][3],
            (unsigned)ed9r_w[1][4],(unsigned)ed9r_w[1][5],(unsigned)ed9r_w[1][6],(unsigned)ed9r_w[1][7],
            (unsigned)ed9r_buf[2],(int)ed9r_ms[2],(int)ed9r_ds[2],(unsigned)ed9r_ca[2],
            (unsigned)ed9r_w[2][0],(unsigned)ed9r_w[2][1],(unsigned)ed9r_w[2][2],(unsigned)ed9r_w[2][3],
            (unsigned)ed9r_w[2][4],(unsigned)ed9r_w[2][5],(unsigned)ed9r_w[2][6],(unsigned)ed9r_w[2][7],
            (unsigned)ed9r_buf[3],(int)ed9r_ms[3],(int)ed9r_ds[3],(unsigned)ed9r_ca[3],
            (unsigned)ed9r_w[3][0],(unsigned)ed9r_w[3][1],(unsigned)ed9r_w[3][2],(unsigned)ed9r_w[3][3],
            (unsigned)ed9r_w[3][4],(unsigned)ed9r_w[3][5],(unsigned)ed9r_w[3][6],(unsigned)ed9r_w[3][7],
            (unsigned)ed9_env0[0],(unsigned)ed9_env0[1],(unsigned)ed9_env0[2],(unsigned)ed9_env0[3],
            (unsigned)ed9_env0[4],(unsigned)ed9_env0[5],(unsigned)ed9_env0[6],(unsigned)ed9_env0[7],
            (unsigned)ed9_env0[8],(unsigned)ed9_env0[9],(unsigned)ed9_env0[10],(unsigned)ed9_env0[11],
            (unsigned)ed9_env0[12],(unsigned)ed9_env0[13],(unsigned)ed9_env0[14],(unsigned)ed9_env0[15],
            (unsigned)ed9_env[0],(unsigned)ed9_env[1],(unsigned)ed9_env[2],(unsigned)ed9_env[3],
            (unsigned)ed9_env[4],(unsigned)ed9_env[5],(unsigned)ed9_env[6],(unsigned)ed9_env[7],
            (unsigned)ed9_env[8],(unsigned)ed9_env[9],(unsigned)ed9_env[10],(unsigned)ed9_env[11],
            (unsigned)ed9_env[12],(unsigned)ed9_env[13],(unsigned)ed9_env[14],(unsigned)ed9_env[15],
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
            static char tb[460];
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
                static char gl[400];
                int ln = snprintf(gl, sizeof(gl),
                    "  GEN[%d] t=%d ds=%d caller=%x in=%d out=%d p2=%x p4=%d dp=%x\n"
                    "    dims: %x %x %x %x %x %x %x %x\n",
                    (int)k, (int)gen_ms[k], (int)gen_ds[k], (unsigned)gen_ca[k],
                    (int)gen_in[k], (int)gen_out[k], (unsigned)gen_p2[k], (int)gen_p4[k],
                    (unsigned)gen_dp[k],
                    (unsigned)gen_dw[k][0],(unsigned)gen_dw[k][1],(unsigned)gen_dw[k][2],
                    (unsigned)gen_dw[k][3],(unsigned)gen_dw[k][4],(unsigned)gen_dw[k][5],
                    (unsigned)gen_dw[k][6],(unsigned)gen_dw[k][7]);
                FIO_WriteFile(f, gl, ln);
            }

        /* R044: te2 cache + co z ni EEKO vyslal */
        {
            /* B1227: vlastni maly zapis — hlavni blok je obri snprintf a
             * pridavani do nej uz jednou rozhodilo argumenty (B1226 vypsal
             * `cil=1` misto 5 a `trefen=1274`). Radsi separatni volani. */
            {
                static char sb[900];   /* B1236: bylo 420 a blok se OREZAL — v B1235 se nevypsal vubec */
                int sn = snprintf(sb, sizeof(sb),
                    "B1229: E24 adr seen=%d sub=%d | size seen=%d sub=%d | SetEDmac(0x18) seen=%d sub=%d\n"
                    "       08184 seen=%d sub=%d val=%d (recover=%d) | 38024 seen=%d sub=%d | redirADR=%d\n"
                    "       GEO (4f9076f->923076f): 1x3_listu=%d subs=%d ruznych_reg=%d: %x %x %x %x %x %x %x %x\n"
                    "       SELF: on=%d cil=%d n=%d rev=%d t=%dms i1_nat=%d 1155C pred=%x ted=%x\n",
                    (int)e24_a_seen,(int)e24_a_sub,(int)e24_s_seen,(int)e24_s_sub,
                    (int)e24_sed_seen,(int)e24_sed_sub,
                    (int)p84_seen,(int)p84_sub,(int)p84_val,(int)PREVIEW_RECOVER,
                    (int)w24_seen,(int)w24_sub,(int)E24_REDIR_ADDR,
                    (int)geo_lists,(int)geo_seen,(int)geo_n,

                    (unsigned)geo_reg[0],(unsigned)geo_reg[1],(unsigned)geo_reg[2],(unsigned)geo_reg[3],
                    (unsigned)geo_reg[4],(unsigned)geo_reg[5],(unsigned)geo_reg[6],(unsigned)geo_reg[7],
                    (int)e24_c18,(int)e24_c12,(int)e24_c0b,(int)e24_np,
                    (unsigned)e24_pc[0],(unsigned)e24_pp[0],(unsigned)e24_pw[0][0],(unsigned)e24_pw[0][1],(unsigned)e24_pw[0][2],(unsigned)e24_pw[0][3],(unsigned)e24_pw[0][4],(unsigned)e24_pw[0][5],(unsigned)e24_pw[0][6],(unsigned)e24_pw[0][7],(unsigned)e24_pw[0][8],(unsigned)e24_pw[0][9],(unsigned)e24_pw[0][10],(unsigned)e24_pw[0][11],(unsigned)e24_pw[0][12],(unsigned)e24_pw[0][13],(unsigned)e24_pw[0][14],(unsigned)e24_pw[0][15],
                    (unsigned)e24_pc[1],(unsigned)e24_pp[1],(unsigned)e24_pw[1][0],(unsigned)e24_pw[1][1],(unsigned)e24_pw[1][2],(unsigned)e24_pw[1][3],(unsigned)e24_pw[1][4],(unsigned)e24_pw[1][5],(unsigned)e24_pw[1][6],(unsigned)e24_pw[1][7],(unsigned)e24_pw[1][8],(unsigned)e24_pw[1][9],(unsigned)e24_pw[1][10],(unsigned)e24_pw[1][11],(unsigned)e24_pw[1][12],(unsigned)e24_pw[1][13],(unsigned)e24_pw[1][14],(unsigned)e24_pw[1][15],
                    (unsigned)e24_pc[2],(unsigned)e24_pp[2],(unsigned)e24_pw[2][0],(unsigned)e24_pw[2][1],(unsigned)e24_pw[2][2],(unsigned)e24_pw[2][3],(unsigned)e24_pw[2][4],(unsigned)e24_pw[2][5],(unsigned)e24_pw[2][6],(unsigned)e24_pw[2][7],(unsigned)e24_pw[2][8],(unsigned)e24_pw[2][9],(unsigned)e24_pw[2][10],(unsigned)e24_pw[2][11],(unsigned)e24_pw[2][12],(unsigned)e24_pw[2][13],(unsigned)e24_pw[2][14],(unsigned)e24_pw[2][15],
                    (unsigned)e24_pc[3],(unsigned)e24_pp[3],(unsigned)e24_pw[3][0],(unsigned)e24_pw[3][1],(unsigned)e24_pw[3][2],(unsigned)e24_pw[3][3],(unsigned)e24_pw[3][4],(unsigned)e24_pw[3][5],(unsigned)e24_pw[3][6],(unsigned)e24_pw[3][7],(unsigned)e24_pw[3][8],(unsigned)e24_pw[3][9],(unsigned)e24_pw[3][10],(unsigned)e24_pw[3][11],(unsigned)e24_pw[3][12],(unsigned)e24_pw[3][13],(unsigned)e24_pw[3][14],(unsigned)e24_pw[3][15],

                    (int)TE2_ROWS,(int)DEKL_ON,
                    (int)te2_g,(int)te2_act,(int)te2_hit_act,(int)TE2_FILLOUT,
                    (int)MEM(SEL_TE2+0x10u),(int)MEM(SEL_TE2+0x14u),
                    (int)SEL_FORCE,(int)SEL_TGT,(int)sf_n,(int)sf_rev,(int)sf_t,(int)sf_nat,
                    (unsigned)sf_1155c_pre,(unsigned)shamem_read(0xC0F1155Cu));
                FIO_WriteFile(f, sb, sn);
                /* B1238: histogram vlastnim zapisem — v B1237 ho velky snprintf
                 * ORIZL (uz podruhe tataz past). Male bloky, ne jeden obri. */
                {
                    static char hb[900]; int hn = 0;
                    hn = snprintf(hb, sizeof(hb),
                        "B1238: SetEDmac histogram (ch:pocet r2 priznak) — crosscheck 5D3<->EOSM\n");
                    for (uint32_t c = 0; c < 32u; c++) {
                        if (!sedh_n[c]) continue;
                        if (hn > (int)sizeof(hb) - 60) break;
                        hn += snprintf(hb + hn, sizeof(hb) - (unsigned)hn,
                                       "   ch%x: %d  r2=%x fl=%x\n",
                                       (unsigned)c,(int)sedh_n[c],
                                       (unsigned)sedh_r2[c],(unsigned)sedh_fl[c]);
                    }
                    hn += snprintf(hb + hn, sizeof(hb) - (unsigned)hn,
                        "B1238: zapisu do 11394=%d 1A00C=%d (single/list, BEZ hradla)\n",
                        (int)g94_seen,(int)ga0_seen);
                    FIO_WriteFile(f, hb, hn);
                }
                /* B1241: VLASTNI maly zapis. Sdileny buffer mi uz POCTVRTE
                 * orizl diagnostiku (B1226 TE2/SELF, B1235 GEO, B1237 a B1240
                 * histogram) ⇒ od ted kazdy novy blok vlastnim `snprintf`. */
                {
                    static char db[700]; int dn = 0;
                    dn = snprintf(db, sizeof(db),
                        "B1241: HD ch0A — volani=%d subs=%d hradlo_ok=%d hotovo=%d | r2: %x %x %x %x\n"
                        "       natyn=%d (z C0F04A10)\n"
                        "       Canon struct[0] @%x: %x %x %x %x %x %x %x %x %x %x %x %x\n"
                        "       Canon struct[1] @%x: %x %x %x %x %x %x %x %x %x %x %x %x\n",
                        (int)hd10_calls,(int)hd10_sub,(int)hd10_gate,(int)hd10_done,
                        (unsigned)hd10_r2[0],(unsigned)hd10_r2[1],
                        (unsigned)hd10_r2[2],(unsigned)hd10_r2[3],
                        (int)((uint32_t)shamem_read(0xC0F04A10u) >> 16),
                        (unsigned)hd10_ca[0],
                        (unsigned)hd10_cw[0][0],(unsigned)hd10_cw[0][1],(unsigned)hd10_cw[0][2],(unsigned)hd10_cw[0][3],
                        (unsigned)hd10_cw[0][4],(unsigned)hd10_cw[0][5],(unsigned)hd10_cw[0][6],(unsigned)hd10_cw[0][7],
                        (unsigned)hd10_cw[0][8],(unsigned)hd10_cw[0][9],(unsigned)hd10_cw[0][10],(unsigned)hd10_cw[0][11],
                        (unsigned)hd10_ca[1],
                        (unsigned)hd10_cw[1][0],(unsigned)hd10_cw[1][1],(unsigned)hd10_cw[1][2],(unsigned)hd10_cw[1][3],
                        (unsigned)hd10_cw[1][4],(unsigned)hd10_cw[1][5],(unsigned)hd10_cw[1][6],(unsigned)hd10_cw[1][7],
                        (unsigned)hd10_cw[1][8],(unsigned)hd10_cw[1][9],(unsigned)hd10_cw[1][10],(unsigned)hd10_cw[1][11]);
                    FIO_WriteFile(f, db, dn);
                }
            }
            static char tb[1800];
            int tn = snprintf(tb, sizeof(tb),
                "TE2:   on=%d n=%d rev=%d t=%dms   radky %d..%d  (Vin/Vout/outzkr/inzkr)\n"
                "  nat: %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d\n"
                "  ted: %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d  %d/%d/%d/%d\n"
                "  DEKL rev=%d | 26808=%x 26810=%x 08184=%x 38024=%x 11394=%x\n"
                "  SIZE: on=%d t=%dms rev=%d | chg pri nasazeni=%d ted=%d | 1a00c=%x\n"
                "        hd pred: adr=%x sz=%x   po: adr=%x sz=%x\n"
                "  HDBUF: on=%d suite=%x adr=%x sz=%x via=%d chunk=%x small=%d\n"
                "         raw=%x -> zarovnano=%x (zahozeno %d B)\n"
                "  SED:   ins=%d orig=%x hits=%d ch10=%d subs=%d szsub=%d sp=%x\n"
                "  FPS:   on=%d n=%d rev=%d t=%dms | TimerB nat=%d -> cil=%d ted=%d | subs=%d list=%d\n"
                "  E7:    on=%d n=%d rev=%d t=%dms | nat A=%x B=%x -> ted A=%x B=%x | cil=%x\n"
                "  SCAN:  done=%d t=%dms trvani=%dms | hledano sz=%x adr=%x\n"
                "         nalezeno: velikost=%d adresa=%d hornipulka1274=%d dvojice=%d\n"
                "  A0X:   zapisu do C0F04A0x = %d   (src 1=single 2=blok 3=list)\n"
                "         substituce: a08=%d a10=%d\n"
                "  PROBE: potreba=%d | srmSuite=%d shootContig=%d shootSuite=%d fio=%d tmp=%d srm=%d\n"
                "    kanal pred: %x %x %x %x %x %x %x %x %x %x %x %x\n"
                "    kanal po  : %x %x %x %x %x %x %x %x %x %x %x %x\n"
                "  oct pred: %x %x %x %x %x %x %x %x\n"
                "  oct po  : %x %x %x %x %x %x %x %x\n",
                (int)TE2SET, (int)te2_n, (int)te2_rev, (int)te2_t, (int)TE2_LO, (int)TE2_HI,
                (int)te2_nat[0][0],(int)te2_nat[0][1],(int)te2_nat[0][2],(int)te2_nat[0][3],
                (int)te2_nat[1][0],(int)te2_nat[1][1],(int)te2_nat[1][2],(int)te2_nat[1][3],
                (int)te2_nat[2][0],(int)te2_nat[2][1],(int)te2_nat[2][2],(int)te2_nat[2][3],
                (int)te2_nat[3][0],(int)te2_nat[3][1],(int)te2_nat[3][2],(int)te2_nat[3][3],
                (int)te2_nat[4][0],(int)te2_nat[4][1],(int)te2_nat[4][2],(int)te2_nat[4][3],
                (int)te2_now[0][0],(int)te2_now[0][1],(int)te2_now[0][2],(int)te2_now[0][3],
                (int)te2_now[1][0],(int)te2_now[1][1],(int)te2_now[1][2],(int)te2_now[1][3],
                (int)te2_now[2][0],(int)te2_now[2][1],(int)te2_now[2][2],(int)te2_now[2][3],
                (int)te2_now[3][0],(int)te2_now[3][1],(int)te2_now[3][2],(int)te2_now[3][3],
                (int)te2_now[4][0],(int)te2_now[4][1],(int)te2_now[4][2],(int)te2_now[4][3],
                (int)t4_rev,
                (unsigned)t4_after[0],(unsigned)t4_after[1],(unsigned)t4_after[2],
                (unsigned)t4_after[3],(unsigned)t4_after[4],
                (int)sz_on,(int)sz_t,(int)sz_rev,(int)sz_chg0,(int)lv_chg,
                (unsigned)shamem_read(0xC0F1A00Cu),
                (unsigned)sz_hd0[0],(unsigned)sz_hd0[1],
                (unsigned)sz_hd1[0],(unsigned)sz_hd1[1],
                (int)HDBUF,(unsigned)(uint32_t)hd_suite,(unsigned)hd_addr,(unsigned)hd_size,
                (int)hd_via,(unsigned)hd_chunk,(int)hd_small,
                (unsigned)hd_raw,(unsigned)hd_addr,(int)hd_lost,
                (int)sed_ret,(unsigned)sed_orig,(int)sed_hits,(int)sed_ch10,(int)sed_subs,(int)sed_szsub,
                (unsigned)sed_sp,
                (int)FPSX,(int)fx_n,(int)fx_rev,(int)fx_t,
                (int)fx_nat,(int)fx_tgt,(int)shamem_read(TMR_B),(int)fx_sub,(int)fx_lsub,
                (int)E7_SET,(int)e7_n,(int)e7_rev,(int)e7_t,
                (unsigned)e7_a0,(unsigned)e7_b0,
                (unsigned)MEM(E7_A),(unsigned)MEM(E7_B),(unsigned)E7_TGT,
                (int)sc_done,(int)sc_t,(int)sc_ms,(unsigned)sc_sz,(unsigned)sc_ad,
                (int)sc_c1,(int)sc_c2,(int)sc_c3,(int)sc_c4,
                (int)a0x_n,(int)a08_sub,(int)a10_sub,
                (int)HD_NEED,(int)pr_got[0],(int)pr_got[1],(int)pr_got[2],
                (int)pr_got[3],(int)pr_got[4],(int)pr_got[5],
                (unsigned)hd_ch0[0],(unsigned)hd_ch0[1],(unsigned)hd_ch0[2],(unsigned)hd_ch0[3],
                (unsigned)hd_ch0[4],(unsigned)hd_ch0[5],(unsigned)hd_ch0[6],(unsigned)hd_ch0[7],
                (unsigned)hd_ch0[8],(unsigned)hd_ch0[9],(unsigned)hd_ch0[10],(unsigned)hd_ch0[11],
                (unsigned)hd_ch1[0],(unsigned)hd_ch1[1],(unsigned)hd_ch1[2],(unsigned)hd_ch1[3],
                (unsigned)hd_ch1[4],(unsigned)hd_ch1[5],(unsigned)hd_ch1[6],(unsigned)hd_ch1[7],
                (unsigned)hd_ch1[8],(unsigned)hd_ch1[9],(unsigned)hd_ch1[10],(unsigned)hd_ch1[11],
                (unsigned)te2_oct0[0],(unsigned)te2_oct0[1],(unsigned)te2_oct0[2],
                (unsigned)te2_oct0[3],(unsigned)te2_oct0[4],(unsigned)te2_oct0[5],
                (unsigned)te2_oct0[6],(unsigned)te2_oct0[7],
                (unsigned)te2_oct1[0],(unsigned)te2_oct1[1],(unsigned)te2_oct1[2],
                (unsigned)te2_oct1[3],(unsigned)te2_oct1[4],(unsigned)te2_oct1[5],
                (unsigned)te2_oct1[6],(unsigned)te2_oct1[7]);
            FIO_WriteFile(f, tb, tn);
        }

        /* R043: selektorova paka na g_config[0] */
        {
            static char qb[330];
            int qn = snprintf(qb, sizeof(qb),
                "GSEL:  cil=%d nat=%d ted=%d rev=%d t=%dms\n"
                "  oct pred: %x %x %x %x %x %x %x %x\n"
                "  oct po  : %x %x %x %x %x %x %x %x\n",
                (int)GSEL, (int)gsel_nat, (int)gsel_after, (int)gsel_rev, (int)gsel_t,
                (unsigned)gsel_oct0[0],(unsigned)gsel_oct0[1],(unsigned)gsel_oct0[2],
                (unsigned)gsel_oct0[3],(unsigned)gsel_oct0[4],(unsigned)gsel_oct0[5],
                (unsigned)gsel_oct0[6],(unsigned)gsel_oct0[7],
                (unsigned)gsel_oct1[0],(unsigned)gsel_oct1[1],(unsigned)gsel_oct1[2],
                (unsigned)gsel_oct1[3],(unsigned)gsel_oct1[4],(unsigned)gsel_oct1[5],
                (unsigned)gsel_oct1[6],(unsigned)gsel_oct1[7]);
            FIO_WriteFile(f, qb, qn);
        }

        /* R042: init cas, selektor konfigurace, sada zapsana pri prestavbe */
        {
            static char rb[300];
            int rn = snprintf(rb, sizeof(rb),
                "T:     init=%dms   (C0F11548 nastavena uz v ~876ms — R031)\n"
                "B4SET: on=%d n=%d t=%dms | prod 08184=%x 38024=%x 11394=%x\n"
                "  oct: %x %x %x %x %x %x %x %x\n"
                "SEL:   ins=%d hits=%d seen=%d      <- FUN_ff323660 (vyber konfigurace)\n",
                (int)t_init, (int)B4SET, (int)b4set_n, (int)b4set_t,
                (unsigned)b4set_prod[0],(unsigned)b4set_prod[1],(unsigned)b4set_prod[2],
                (unsigned)b4set_oct[0],(unsigned)b4set_oct[1],(unsigned)b4set_oct[2],
                (unsigned)b4set_oct[3],(unsigned)b4set_oct[4],(unsigned)b4set_oct[5],
                (unsigned)b4set_oct[6],(unsigned)b4set_oct[7],
                (int)sel_ret, (int)sel_hits, (int)sel_seen);
            FIO_WriteFile(f, rb, rn);
            for (uint32_t k = 0; k < E7_WN; k += 8) {
                char wb[150];
                int wn = snprintf(wb, sizeof(wb),
                    "  E7win %x: %x %x %x %x %x %x %x %x\n",
                    (unsigned)(E7_WIN + 4u * k),
                    (unsigned)e7_win[k],(unsigned)e7_win[k+1],(unsigned)e7_win[k+2],
                    (unsigned)e7_win[k+3],(unsigned)e7_win[k+4],(unsigned)e7_win[k+5],
                    (unsigned)e7_win[k+6],(unsigned)e7_win[k+7]);
                FIO_WriteFile(f, wb, wn);
            }
            for (uint32_t k = 0; k < SCAN_RING && k < sc_n; k++) {
                char cb2[150];
                int cn2 = snprintf(cb2, sizeof(cb2),
                    "  SCAN[%d] typ=%d adr=%x | %x [%x] %x %x\n",
                    (int)k, (int)sc_k[k], (unsigned)sc_a[k],
                    (unsigned)sc_w[k][0],(unsigned)sc_w[k][1],
                    (unsigned)sc_w[k][2],(unsigned)sc_w[k][3]);
                FIO_WriteFile(f, cb2, cn2);
            }
            for (uint32_t k = 0; k < A0X_RING && k < a0x_n; k++) {
                char ab[140];
                int an = snprintf(ab, sizeof(ab),
                    "  A0X[%d] t=%d src=%d reg=%x val=%x ca=%x\n",
                    (int)k, (int)a0x_ms[k], (int)a0x_src[k], (unsigned)a0x_reg[k],
                    (unsigned)a0x_val[k], (unsigned)a0x_ca[k]);
                FIO_WriteFile(f, ab, an);
            }
            for (uint32_t k = 0; k < SED_RING && k < sed_sseen; k++) {
                char eb[150];
                int en = snprintf(eb, sizeof(eb),
                    "  SEDst[%d]: %x %x %x %x %x %x %x %x\n", (int)k,
                    (unsigned)sed_st[k][0],(unsigned)sed_st[k][1],(unsigned)sed_st[k][2],
                    (unsigned)sed_st[k][3],(unsigned)sed_st[k][4],(unsigned)sed_st[k][5],
                    (unsigned)sed_st[k][6],(unsigned)sed_st[k][7]);
                FIO_WriteFile(f, eb, en);
            }
            for (uint32_t k = 0; k < SEL_RING && k < sel_seen; k++) {
                char sb[150];
                int sn = snprintf(sb, sizeof(sb),
                    "  SEL[%d] t=%d ds=%d 6804=%x idx=%d dst=%x r0=%x r3=%x ca=%x\n",
                    (int)k, (int)sel_ms[k], (int)sel_ds[k], (unsigned)sel_r68[k],
                    (int)sel_idx[k], (unsigned)sel_dst[k], (unsigned)sel_r0[k],
                    (unsigned)sel_r3[k], (unsigned)sel_ca[k]);
                FIO_WriteFile(f, sb, sn);
            }
        }

        /* R041: single-write lov + volani konfiguratoru */
        {
            static char cb[600];
            int cn = snprintf(cb, sizeof(cb),
                "S15:   single-write na C0F115xx n=%d\n"
                "CFG:   on=%d state=%d t=%dms  (0 nic / 1 klic nesedi / 2 PRED volanim / 3 po navratu)\n"
                "  struct@45620: %x %x %x %x %x %x %x %x %x %x\n"
                "                %x %x %x %x %x %x %x %x %x %x\n"
                "  ctrl@38B58  : %x %x %x %x %x %x %x %x\n"
                "  oct po      : %x %x %x %x %x %x %x %x\n",
                (int)s15_n, (int)CFG_CALL, (int)cfg_state, (int)cfg_t,
                (unsigned)cfg_before[0],(unsigned)cfg_before[1],(unsigned)cfg_before[2],
                (unsigned)cfg_before[3],(unsigned)cfg_before[4],(unsigned)cfg_before[5],
                (unsigned)cfg_before[6],(unsigned)cfg_before[7],(unsigned)cfg_before[8],
                (unsigned)cfg_before[9],
                (unsigned)cfg_before[10],(unsigned)cfg_before[11],(unsigned)cfg_before[12],
                (unsigned)cfg_before[13],(unsigned)cfg_before[14],(unsigned)cfg_before[15],
                (unsigned)cfg_before[16],(unsigned)cfg_before[17],(unsigned)cfg_before[18],
                (unsigned)cfg_before[19],
                (unsigned)cfg_ctrl[0],(unsigned)cfg_ctrl[1],(unsigned)cfg_ctrl[2],
                (unsigned)cfg_ctrl[3],(unsigned)cfg_ctrl[4],(unsigned)cfg_ctrl[5],
                (unsigned)cfg_ctrl[6],(unsigned)cfg_ctrl[7],
                (unsigned)cfg_oct[0],(unsigned)cfg_oct[1],(unsigned)cfg_oct[2],
                (unsigned)cfg_oct[3],(unsigned)cfg_oct[4],(unsigned)cfg_oct[5],
                (unsigned)cfg_oct[6],(unsigned)cfg_oct[7]);
            FIO_WriteFile(f, cb, cn);
            for (uint32_t k = 0; k < S15_RING && k < s15_n; k++) {
                char sl[120];
                int sn = snprintf(sl, sizeof(sl),
                    "  S15[%d] t=%d reg=%x val=%x ca=%x\n",
                    (int)k, (int)s15_ms[k], (unsigned)s15_reg[k],
                    (unsigned)s15_val[k], (unsigned)s15_ca[k]);
                FIO_WriteFile(f, sl, sn);
            }
        }

        /* R040: vysledek bounce — vystrelil generator? */
        {
            static char bb[300];
            int bn = snprintf(bb, sizeof(bb),
                "BNC:   on=%d req=%d done=%dms ds %d->%d | GEN hits %d->%d  sub=%d\n"
                "  before: %x %x %x %x %x %x %x %x\n"
                "  after : %x %x %x %x %x %x %x %x\n",
                (int)BOUNCE, (int)bnc_req, (int)bnc_done, (int)bnc_ds0, (int)bnc_ds1,
                (int)bnc_gen0, (int)bnc_gen1, (int)gen_sub,
                (unsigned)bnc_before[0],(unsigned)bnc_before[1],(unsigned)bnc_before[2],
                (unsigned)bnc_before[3],(unsigned)bnc_before[4],(unsigned)bnc_before[5],
                (unsigned)bnc_before[6],(unsigned)bnc_before[7],
                (unsigned)bnc_after[0],(unsigned)bnc_after[1],(unsigned)bnc_after[2],
                (unsigned)bnc_after[3],(unsigned)bnc_after[4],(unsigned)bnc_after[5],
                (unsigned)bnc_after[6],(unsigned)bnc_after[7]);
            FIO_WriteFile(f, bb, bn);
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
                "  gcfg:  %d %d %d %d | g1=%d g1rev=%d\n",
                (int)fs_step, (int)fs_t[0], (int)fs_t[1], (int)fs_t[2],
                (int)gc_wr, (int)gc_rev,
                (unsigned)fs_after_e[0],(unsigned)fs_after_e[1],
                (unsigned)fs_after_p[0],(unsigned)fs_after_p[1],
                (unsigned)fs_after_p[2],(int)size_rev,
                (int)fs_after_g[0],(int)fs_after_g[1],(int)fs_after_g[2],(int)fs_after_g[3],
                (int)g1_after,(int)g1_rev);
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

    /* R057: predloha velikosti — okno se vypise PRED prvnim zapisem */
    if (E7_SET && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu)
    {
        if (e7_n == 0) {
            for (int k = 0; k < E7_WN; k++)
                e7_win[k] = (uint32_t)MEM(E7_WIN + 4u * (uint32_t)k);
            e7_a0 = (uint32_t)MEM(E7_A);
            e7_b0 = (uint32_t)MEM(E7_B);
            e7_t  = now ? now : 1;
        }
        if ((uint32_t)MEM(E7_A) == E7_NAT) { MEM(E7_A) = E7_TGT; if (e7_n) e7_rev++; }
        if ((uint32_t)MEM(E7_B) == E7_NAT) { MEM(E7_B) = E7_TGT; if (e7_n) e7_rev++; }
        e7_n++;
    }

    /* R055: sken JEDNOU, v nativnim stavu */
    if (!sc_done && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu)
        hd_scan();

    /* R060: precist cely deskriptor EDMAC#9 (stin i primy MMIO) — nikdy nebezel */
    if (lv && lv_dispsize == 1 && shamem_read(0xC0F06804u) == 0x0962011Bu)
        capture_edmac();

    /* B1223: master tabulka ve 3x3 — HNED, okno je jen ~1,7 s */
    if (!mt_b && lv && shamem_read(0xC0F06804u) == 0x0528011Bu) {
        mt_dump("MT3x3.TXT");
        sel_dump("SEL3x3.TXT");           /* B1224: a rovnou i za ukazatelem */
        mt_b = 1; sel_b = 1;
    }
    /* B1223: a v 1x3 po ustaleni */
    if (mt_b && !mt_n && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu && lv_since && (now - lv_since) > 5000u) {
        mt_dump("MT1x3.TXT");
        sel_dump("SEL1x3.TXT");
        mt_n = 1; sel_n = 1;
    }

    /* B1222: nejdriv VYPIS okoli (na kartu), teprve pak substituce */
    if (lv && lv_dispsize == 1 && shamem_read(0xC0F06804u) == 0x0962011Bu &&
        lv_since && (now - lv_since) > 7000u) {
        ctx_dump();
        sub_apply();
    }

    /* B1226: sonda selektoru — az v 15 s, aby byla v logu oddelena od te2 */
    if (SEL_FORCE && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu &&
        lv_since && (now - lv_since) > SEL_AT_MS) {
        uint32_t cur = (uint32_t)MEM(SEL_TE2 + 0x10u);
        if (!sf_n) {
            sf_nat = cur;
            sf_1155c_pre = (uint32_t)shamem_read(0xC0F1155Cu);
            sf_t = now ? now : 1;
        }
        if (cur != (uint32_t)SEL_TGT) {
            if (sf_n) sf_rev++;               /* vratilo se = nekdo prepisuje */
            MEM(SEL_TE2 + 0x10u) = (uint32_t)SEL_TGT;
            sf_n++;
        }
    }

    /* B1252: zapsat payload mapu, kdyz hook chytil neco noveho.
     * FIO se VOLA Z POLLU, nikdy z hooku. */
    /* B1252b: soubor se zapise VZDY — i kdyz hook nechytil nic. Bez toho
     * se v B1252 nedalo rozlisit „hook nesedl" od „funkce se nevolala". */
    /* B1270: soubor se prepisuje PRUBEZNE (kazdych 5 s), ne jen jednou v 6. s.
     * V B1269 se zapsal v 6 s a uz nikdy — takze citace `PLBUF` v nem byly
     * stare a nedalo se poznat, jestli se adresa vubec zapisuje. */
    {
        static uint32_t pl_last = 0;
        if (PL_ON && lv && (pl_new || !pl_done ||
                            (pl_last && (now - pl_last) > 5000u))) {
            pl_new = 0; pl_done++; pl_last = now ? now : 1; pl_write();
        }
        if (!pl_last) pl_last = now ? now : 1;
    }

    /* B1271: zapis do `g_config+0x134` **z pollu ZRUSEN** — prohraval zavod
     * (9 zapisu / 8 navratu, [[project_B1270_gconfig_zapis_z_pollu_prohrava_2026_08_30]]).
     * Adresa se ted substituuje synchronne v `param_2` u
     * `SSDEV_StartSsDevelopPath` (viz `pl_bufsub`). */

    /* B1250: LOTUS — pasivni per-mode snimek stage deskriptoru `hdsz`.
     * Jen cteni, bez hradla na rezim: sam si vybere slot (3x3 / 1x3 / x5 / x10). */
    lot_snap(now, lv_since);

    /* B1221: mapa nativnich hodnot — jednou, v ustalenem 1x3 */
    if (NV_ON && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu && lv_since && (now - lv_since) > 6000u)
        nv_scan();

    /* R062: diferencni mapa 3x3 -> 1x3. Bezi cely beh, sam se posouva fazemi. */
    if (lv) {
        uint32_t r68 = (uint32_t)shamem_read(0xC0F06804u);
        df_step(now, r68 == 0x0528011Bu, (r68 == 0x0962011Bu && lv_dispsize == 1));
    }

    /* R058: nejdriv prodlouzit periodu, at se pipeline ustali na nove rychlosti,
     * a teprve pak geometrie */
    if (FPSX && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu)
    {
        if (fx_n == 0) {
            fx_nat = (uint32_t)shamem_read(TMR_B);
            fx_tgt = fx_nat * (uint32_t)FPS_MUL;
            fx_t   = now ? now : 1;
        }
        /* R059: z pollu se UZ NEPISE — prohravalo to. Jen merime. */
        if (fx_tgt && (uint32_t)shamem_read(TMR_B) != fx_tgt) fx_rev++;
        fx_n++;
    }

    /* R044: prepsat vsech pet te2 radku + deklaracni strana; PRED bouncem */
    if (TE2SET && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu)
    {
        if (te2_n == 0) {
            for (int k = 0; k < 8; k++)
                te2_oct0[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
            for (int r = 0; r < 5; r++) {
                uint32_t b = TE2_BASE + (uint32_t)(TE2_LO + r) * TE2_STEP;
                te2_nat[r][0] = (uint32_t)MEM(b + 0x08u);
                te2_nat[r][1] = (uint32_t)MEM(b + 0x0Cu);
                te2_nat[r][2] = (uint32_t)MEM(b + 0x18u);
                te2_nat[r][3] = (uint32_t)MEM(b + 0x1Cu);
            }
            te2_t = now ? now : 1;
            /* R049: alokace se presunula do cam_dump_init() — viz hd_probe() */
        }
        /* ═══ B1226 — te2 substituce ridena ZIVYM selektorem ═══════════════
         * B1225 zmeril, ze radek si EEKO pocita jako
         *     TE2_BASE + i1*0x488 + i2*0xE8,  i1/i2 ze structu 0x01E8053C
         * a v LV X1 je **i1=1, i2=4** ⇒ aktivni radek je `0x01E4CD54`.
         * ⇒ [[project_B1225_selektor_je_zivy_2026_08_30]]
         *
         * Skupina se proto uz NEBERE z konstanty (`TE2_LO = 5`), ale ze zivého
         * `i1`. V X1 vyjde tataz adresa (`TE2 + 1*0x488 = 0x01E4C9B4`), takze
         * proti R044 se nic nemeni — ale kdyby se `i1` zmenil (zoom, bounce),
         * psali bychom do skupiny, ktera se opravdu cte, misto do slepe.
         *
         * ⚠️ Pise se VSECH PET radku skupiny, protoze aktivni je i2=4 a ten ma
         * `+0x04`/`+0x0C` VYNULOVANE — vzor podle `+0x0C` by ho minul (presne
         * tim padlo `SUB_E8` v B1221–B1224). Sada je R044: `V_in=2340` **a**
         * pomer `64/117` (2340*64/117 = 1280 presne); `+0x0C` se NESAHA.
         * ⇒ [[feedback_deadend_incomplete_set_lens]] */
        uint32_t g   = (uint32_t)MEM(SEL_TE2 + 0x10u);
        uint32_t act = (uint32_t)MEM(SEL_TE2 + 0x14u);
        if (g > 7u) g = 1u;                       /* pojistka proti nesmyslu */
        te2_g = g; te2_act = act;
        uint32_t bad = 0;
        for (int r = 0; r < 5; r++) {
            uint32_t b = TE2_BASE + g * 0x488u + (uint32_t)r * TE2_STEP;
            if ((uint32_t)r == act) te2_hit_act = 1;   /* trefili jsme cteny radek? */
            /* ═══ B1227 — VYPLNIT VYNULOVANA VYSTUPNI POLE ═════════════════
             * User 2026-08-30 po B1226: „stale chybi vice vstupnich radku,
             * stale je ve spodni casti rozsypany buffer."
             * Log mu dal za pravdu: `1155C -> 2339` a osmice se prepla do
             * zmensovani, ale **`C0F11394` zustal `4F9076F` (1274) cely beh**
             * ⇒ develop porad vypousti jen 1274 skutecnych radku, spodnich
             * ~46 % je nedotceny buffer.
             *
             * Hypoteza: aktivni radek `i2=4` ma `+0x04` (H_out) a `+0x0C`
             * (V_out) **VYNULOVANE** (`1904 0 1274 0 ...`), takze vystupni
             * velikost nema pipeline z ceho dopocitat — a rucne nasazeny
             * `11394` je pak nekoherentni a obraz stoji (R045/R046).
             * ⇒ Vyplnit radek CELY a `11394` NESAHAT; at si ho dopocita sama.
             *   Presne uzivateluv postup: „dosazovat a nechat dopocitat".
             * ⚠️ Nula tam muze byt zamerny sentinel (konec seznamu / „jako
             * predchozi") — proto vlastni priznak, at je nalez pripsatelny. */
            if (!TE2_ROWS) continue;              /* varianta B: radky se nepisou */
            if (TE2_FILLOUT) {
                if ((uint32_t)MEM(b + 0x04u) == 0u) { MEM(b + 0x04u) = 1920u; bad++; }
                if ((uint32_t)MEM(b + 0x0Cu) == 0u) { MEM(b + 0x0Cu) = 1280u; bad++; }
            }
            if ((uint32_t)MEM(b + 0x08u) != V_TGT)     { MEM(b + 0x08u) = V_TGT;     bad++; }
            if ((uint32_t)MEM(b + 0x18u) != V_TGT_NUM) { MEM(b + 0x18u) = V_TGT_NUM; bad++; }
            if ((uint32_t)MEM(b + 0x1Cu) != V_TGT_DEN) { MEM(b + 0x1Cu) = V_TGT_DEN; bad++; }
            te2_now[r][0] = (uint32_t)MEM(b + 0x08u);
            te2_now[r][1] = (uint32_t)MEM(b + 0x0Cu);
            te2_now[r][2] = (uint32_t)MEM(b + 0x18u);
            te2_now[r][3] = (uint32_t)MEM(b + 0x1Cu);
        }
        if (te2_n == 0) {
            if (DEKL_ON) {
                engio_write(t4_edmac);        /* redirect NEJDRIV */
                engio_write(t4_prod);         /* producent + develop-OUT SIZE */
            }
        } else {
            if (bad) te2_rev += bad;
            /* R045: DRZET deklaracni stranu, aby producent a resizer mluvily
             * o teze vysce. Prepisuje se jen kdyz se opravdu lisi. */
            uint32_t d = 0;
            if ((uint32_t)shamem_read(0xC0F26810u) != 0x09230010u) d++;
            if ((uint32_t)shamem_read(0xC0F08184u) != 0x00000923u + RECOVER) d++;
            if ((uint32_t)shamem_read(0xC0F38024u) != 0x09230207u) d++;
            if (DEKL_ON && d) { engio_write(t4_edmac); engio_write(t4_prod); t4_rev += d; }

            /* R046: SIZE az po prodleve — a od te chvile se drzi */
            if (te2_t && (now - te2_t) > SIZE_DELAY) {
                if (!sz_on) {
                    sz_chg0  = lv_chg;
                    sz_hd0[0] = (uint32_t)shamem_read(0xC0F04A08u);
                    sz_hd0[1] = (uint32_t)shamem_read(0xC0F04A10u);
                    for (int k = 0; k < 12; k++)
                        hd_ch0[k] = (uint32_t)shamem_read(0xC0F04A00u + 4u * (uint32_t)k);
                    sz_t = now ? now : 1;
                    /* R052: `hd_list` se z pollu UZ NEPISE — dela to SetEDmac hook */
                    engio_write(t4_size);
                    sz_on = 1;
                } else {
                    /* R052: adresu ani velikost z pollu nedrzime — jen merime */
                    if (hd_addr && (uint32_t)shamem_read(0xC0F04A08u) != hd_addr) hd_rev_a++;
                    if (hd_addr && (uint32_t)shamem_read(0xC0F04A10u) != hd_size) hd_rev_s++;
                    if ((uint32_t)shamem_read(0xC0F11394u) != V_TGT_REG ||
                        (uint32_t)shamem_read(0xC0F1A00Cu) != V_TGT_REG) {
                        engio_write(t4_size); sz_rev++;
                    }
                }
                for (int k = 0; k < 12; k++)
                    hd_ch1[k] = (uint32_t)shamem_read(0xC0F04A00u + 4u * (uint32_t)k);
                sz_hd1[0] = (uint32_t)shamem_read(0xC0F04A08u);
                sz_hd1[1] = (uint32_t)shamem_read(0xC0F04A10u);
            }
        }
        t4_after[0] = (uint32_t)shamem_read(0xC0F26808u);
        t4_after[1] = (uint32_t)shamem_read(0xC0F26810u);
        t4_after[2] = (uint32_t)shamem_read(0xC0F08184u);
        t4_after[3] = (uint32_t)shamem_read(0xC0F38024u);
        t4_after[4] = (uint32_t)shamem_read(0xC0F11394u);
        te2_n++;
        if (bnc_done)
            for (int k = 0; k < 8; k++)
                te2_oct1[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
    }

    /* R043: prepnout vyber konfigurace EEKO — MUSI byt pred bouncem */
    if (GSEL && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu)
    {
        if (gsel_n == 0) {
            gsel_nat = (uint32_t)MEM(GC_BASE);
            gsel_t   = now ? now : 1;
            for (int k = 0; k < 8; k++)
                gsel_oct0[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
            MEM(GC_BASE) = (uint32_t)GSEL;
            gsel_n = 1;
        } else if ((uint32_t)MEM(GC_BASE) != (uint32_t)GSEL) {
            MEM(GC_BASE) = (uint32_t)GSEL;      /* Canon ho vraci? spocitej to */
            gsel_rev++;
        }
        gsel_after = (uint32_t)MEM(GC_BASE);
        if (bnc_done)                            /* stav osmice PO bounci */
            for (int k = 0; k < 8; k++)
                gsel_oct1[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
    }

    /* R040: JEDINA PAKA TOHOHLE KOLA — bounce, ktery ma prestavet LV cestu.
     * Snimame stav osmice PRED a PO, a kolik zasahu generatoru pribylo. */
    if (BOUNCE && !bnc_done && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804) == 0x0962011Bu &&
        lv_since && (now - lv_since) > BOUNCE_DELAY)
    {
        int z;
        bnc_req++;
        bnc_ds0  = (int)lv_dispsize;
        bnc_gen0 = gen_hits;
        for (int k = 0; k < 8; k++)
            bnc_before[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
        gui_uilock(UILOCK_EVERYTHING);
        z = 5; prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
        z = 1; prop_request_change_wait(PROP_LV_DISPSIZE, &z, 4, 1000);
        gui_uilock(UILOCK_NONE);
        bnc_ds1  = (int)lv_dispsize;
        bnc_gen1 = gen_hits;
        for (int k = 0; k < 8; k++)
            bnc_after[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
        bnc_done = now ? now : 1;
    }

    /* R041: JEDINA PAKA — az bounce dobehne a cesta se ustali */
    if (CFG_CALL && bnc_done && cfg_state == 0 && lv && lv_dispsize == 1 &&
        shamem_read(0xC0F06804u) == 0x0962011Bu && (now - bnc_done) > 2000)
    {
        for (int k = 0; k < 20; k++) cfg_before[k] = (uint32_t)MEM(CFG_STRUCT + 4u * (uint32_t)k);
        for (int k = 0; k < 8;  k++) cfg_ctrl[k]   = (uint32_t)MEM(CFG_CTRL   + 4u * (uint32_t)k);
        cfg_t = now ? now : 1;
        if (cfg_before[12] == 640u && cfg_before[13] == 637u) {
            for (int k = 0; k < 20; k++) cfg_copy[k] = cfg_before[k];
            cfg_copy[12] = (uint32_t)CFG_V_OUT;
            cfg_copy[13] = (uint32_t)CFG_V_IN;
            cfg_state = 2;
            write_row();                 /* log PRED volanim — prezije i hard hang */
            ((void (*)(uint32_t *))CFG_FUN)(cfg_copy);
            cfg_state = 3;
            for (int k = 0; k < 8; k++)
                cfg_oct[k] = (uint32_t)shamem_read(0xC0F11548u + 4u * (uint32_t)k);
        } else {
            cfg_state = 1;               /* struktura nepopisuje nahled ⇒ NEVOLAT */
        }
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
            /* R039: g_config[1] = 0 — HRADLO resize vetve. Ve vsech bezich R033-R038
             * bylo g1=1 a memory rika, ze pri 1 resize vetev NEBEZI
             * ([[reference_who_writes_11548_in_X1_2026_08_25]]); MILNIK 5 mel g1=0
             * a pomer tam dosedl. Vyska zustava 1300 jako v R038, aby JEDINA
             * zmena proti nemu byl tenhle zapis. */
            MEM(GC_BASE + 0x04u) = 0;
            g1_after = (uint32_t)MEM(GC_BASE + 0x04u);
            gc_wr++; fs_t[2] = now ? now : 1;
            for (int k = 0; k < 4; k++) fs_after_g[k] = (uint32_t)MEM(GC_BASE + gc_off[k]);
            fs_step = 3;
        } else {                                  /* 4 — reassert g_config + hlidat SIZE */
            for (int k = 0; k < 4; k++)
                if (MEM(GC_BASE + gc_off[k]) != 1300) {
                    MEM(GC_BASE + gc_off[k]) = 1300; gc_rev++;
                }
            if ((uint32_t)shamem_read(0xC0F11394u) != 0x0513076Fu) size_rev++;
            if (MEM(GC_BASE + 0x04u) != 0) { MEM(GC_BASE + 0x04u) = 0; g1_rev++; }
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
    t_init = (uint32_t)get_ms_clock();
    /* R062: pamet pro diferencni mapu — z INIT tasku, jinak `srm` vraci NULL
     * ⇒ [[project_R049_alokace_vysla_adresa_je_spatna_2026_08_29]] */
    /* 🐛 B1269: PORADI ALOKACI. `df_alloc()` bere `srm_malloc_suite(0)`, coz je
     * CELA SRM job pamet, a **nikdy ji nevraci** (`df_suite = su`). Kdyz bezel
     * prvni, `hd_probe()` uz dostal NULL ⇒ v B1268 `via=0 adr=0` a cely test
     * se neprovedl. Diff mapa (R062) uz nema pouziti, takze ma prednost buffer. */
    if (HDBUF || PLBUF) {
        hd_probe();
        if (hd_addr) {
            hd_size  = (HD_ROWS << 16) | HD_BYTES;
            hd_list[1] = hd_addr;
            hd_list[3] = hd_size;
        } else {
            hd_small = 1;   /* nic dost velkeho */
        }
    }
    sslt_ret = patch_hook_function(SSLT_HOOK_ADDR, SSLT_HOOK_ORIG, &sslt_hook,
                                   "cam_dump RAMP: SSLT out-window +0x1c");
    /* B1252 — pasivni hooky na ICU obalky EekoRawToSsrawToYuvPath.c.
     * Jen ctou ukazatel v r0 a okoli bloku; nic nemeni. */
    if (PL_ON) {
        void (*const pl_fn[PL_N])(uint32_t *, uint32_t *, uint32_t) =
            { &pl_h0, &pl_h1, &pl_h2, &pl_h3, &pl_h4 };
        for (int i = 0; i < PL_N; i++)
            pl_ret[i] = patch_hook_function(pl_a[i], pl_o[i], pl_fn[i],
                                            "cam_dump B1252: Eeko payload wrapper");
    }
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
    /* R048 — SetEDmac (RAM kopie); ORIG se CTE, nehada */
    sed_orig = (uint32_t)MEM(SED_ADDR);
    sed_ret  = patch_hook_function(SED_ADDR, sed_orig, &sed_hook,
                                   "cam_dump SED: SetEDmac ch10 = HD develop-OUT");

    /* R042 — selektor konfigurace (Bilaluv "select/toggle among YUV configuration") */
    sel_ret = patch_hook_function(SEL_HOOK_ADDR, SEL_HOOK_ORIG, &sel_hook,
                                  "cam_dump SEL: FUN_ff323660 (vyber konfigurace podle idx)");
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
static unsigned int cam_dump_deinit(void)
{
    if (hd_suite) {
        if (hd_via == 1) srm_free_suite(hd_suite); else shoot_free_suite(hd_suite);
        hd_suite = 0;
    }
    if (hd_ptr) { free(hd_ptr); hd_ptr = 0; }
    return 0;
}

MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, cam_dump_poll, 0)
MODULE_CBRS_END()

MODULE_INFO_START()
    MODULE_INIT(cam_dump_init)
    MODULE_DEINIT(cam_dump_deinit)
MODULE_INFO_END()
