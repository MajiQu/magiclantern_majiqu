/* lvfix_m0.inc — M0: PASIVNI ZAZNAMNIK REZIMU NAHLEDU (06.10.2026, priprava dalsich nahledu bez kamery)
 *
 * Kazdy ustaleny rezim LV (novy C0F06804, LV bezi >= 3 s, ne REC, ne menu) se JEDNOU za zapnuti zapise do ML/LOGS/M0_<6804>.TXT:
 * registry, ze kterych se sklada sada FIRE (prepro/PSET/DSET/HEAD/develop/EEKO/LESRSZ/Hiv), zive kopie SSLT deskriptoru a master cfg,
 * okno histogramu a te2 radky x1/720p/x5. U znamych rezimu vedle hodnoty PREDIKCE z vyzkumu (R9 25p, R10 720p, R11 x5)
 * ⇒ „OK“ / „!!“. NIC NEZAPISUJE do HW ani RAM; na kartu jen pres fio_create (ne za REC / start REC).
 * Postup na kamere: projet rezimy (1x3 24p, 1x3 16:9, 1x3 25p, 3x3 45/48/50/60p, 3.3K, 3.5K, nativ 1080p/720p, x5/x10), v kazdem
 * nechat LV bezet ~5 s. Vysledek: memory research_2026_10_06_nahled_binningy/R9..R11 + project_PRIPRAVA_dalsi_nahledy_2026_10_06. */
#define M0_ON 1

/* registr: S = stin engio (shamem_read), M = zivy MEM (EDMAC / RAM) */
typedef struct { uint32_t a; uint8_t mem; const char *nm; } m0_reg_t;
static const m0_reg_t m0_regs[] = {
    { 0xC0F06800u, 0, "6800 readout start" }, { 0xC0F06804u, 0, "6804 readout" }, { 0xC0F06008u, 0, "6008 timer A" },
    { 0xC0F06014u, 0, "6014 timer B" }, { 0xC0F0713Cu, 0, "713C HEAD3" }, { 0xC0F07150u, 0, "7150 HEAD4" },
    { 0xC0F08184u, 0, "08184 prepro V-1" }, { 0xC0F08548u, 0, "08548 RSHD" }, { 0xC0F08180u, 0, "08180 (720p bit)" },
    { 0xC0F37014u, 0, "37014 (720p 0x22)" }, { 0xC0F37A70u, 0, "37A70 PSET" }, { 0xC0F37B8Cu, 0, "37B8C PSET" },
    { 0xC0F37AD0u, 0, "37AD0 PSET" }, { 0xC0F2E02Cu, 0, "2E02C PSET" }, { 0xC0F08B64u, 0, "08B64 PSET" },
    { 0xC0F080B0u, 0, "080B0 PSET" }, { 0xC0F08B6Cu, 0, "08B6C 08184-7" }, { 0xC0F2E03Cu, 0, "2E03C 08184-8" },
    { 0xC0F38024u, 0, "38024 develop in" }, { 0xC0F383D4u, 0, "383D4 okno x0y0" }, { 0xC0F383DCu, 0, "383DC okno x1y1" },
    { 0xC0F38070u, 0, "38070 DSET" }, { 0xC0F38080u, 0, "38080 DSET" }, { 0xC0F38094u, 0, "38094 DSET" },
    { 0xC0F42014u, 0, "42014 DSET" }, { 0xC0F4204Cu, 0, "4204C DSET" }, { 0xC0F11394u, 0, "11394 EEKO size" },
    { 0xC0F1A00Cu, 0, "1A00C develop" }, { 0xC0F1155Cu, 0, "1155C LESRSZ i1 in" }, { 0xC0F11548u, 0, "11548 LESRSZ i1 V" },
    { 0xC0F11508u, 0, "11508 LESRSZ i1 H" }, { 0xC0F1150Cu, 0, "1150C i1 H n|d" }, { 0xC0F11510u, 0, "11510 i1 H p|k" },
    { 0xC0F11514u, 0, "11514 i1 H" }, { 0xC0F11518u, 0, "11518 i1 H out-1" }, { 0xC0F1151Cu, 0, "1151C i1 H in" }, { 0xC0F1154Cu, 0, "1154C i1 V n|d" },
    { 0xC0F11558u, 0, "11558 i1 V out-1" }, { 0x41E81A80u, 1, "EEKO slot idx (81A80)" }, { 0x41E4C284u + 5u * 0x38u, 1, "EEKO tab5 [0] H n" },
    { 0x41E4C284u + 5u * 0x38u + 4u, 1, "EEKO tab5 [1] H d" }, { 0x41E4C284u + 5u * 0x38u + 8u, 1, "EEKO tab5 [2] V n" }, { 0xC0F11AC8u, 0, "11AC8 LESRSZ i2 V" }, { 0xC0F11ACCu, 0, "11ACC LESRSZ i2 V ratio" },
    { 0xC0F11B88u, 0, "11B88 LESRSZ i4" }, { 0xC0F04210u, 0, "04210 YUV ch02" }, { 0xC0F04A10u, 0, "04A10 hdsz ch0A" },
    { 0xC0F04410u, 1, "04410 ch4 RAW yb|xb" }, { 0xC0F26808u, 1, "26808 Hiv adresa" }, { 0xC0F26810u, 1, "26810 Hiv yb|xb" },
    { 0xC0F04A08u, 1, "04A08 develop ptr" }, { 0xC0F26308u, 1, "26308 ch13 ptr" },
    { 0x000567C8u + 0x14u, 1, "SSLT S+0x14 W" }, { 0x000567C8u + 0x1Cu, 1, "SSLT S+0x1C H" },
    { 0x000567C8u + 0x28u, 1, "SSLT S+0x28 x0" }, { 0x000567C8u + 0x2Cu, 1, "SSLT S+0x2C y0" },
    { 0x00056910u + 0x24u, 1, "mcfg +0x24" }, { 0x00056910u + 0x40u, 1, "mcfg +0x40" },
    { 0x000329F8u, 1, "Hiv struct yb (0x329F8)" }, { 0x0002D324u + 0x18u, 1, "2D324+18 vystup" },
    { 0x0002D324u + 0x24u, 1, "2D324+24 p1" }, { 0x0002D324u + 0x28u, 1, "2D324+28 p2" },
    /* FX4 T0 (#16, plan project_PLAN_169): LCD orez Canonu (x5/x10) — predikce x10: 11930 0x00C00120, 11934 0x02400361, 110C0 0x15; x1: 110C0 6 */
    { 0xC0F110C0u, 0, "110C0 LCD zdroj" }, { 0xC0F110D8u, 0, "110D8 vyber zdroje" }, { 0xC0F11928u, 0, "11928 orez" },
    { 0xC0F1192Cu, 0, "1192C orez" }, { 0xC0F11930u, 0, "11930 orez x0y0" }, { 0xC0F11934u, 0, "11934 orez x1y1" },
    { 0xC0F11938u, 0, "11938 orez" }, { 0xC0F1193Cu, 0, "1193C orez" }, { 0xC0F11940u, 0, "11940 orez" }, { 0xC0F11944u, 0, "11944 orez" },
    /* X5T0 (11.10.): sirkove zavisle vystupy SSLT (W_SET §2, predikce nativ 299/298/300) */
    { 0xC0F38078u, 0, "38078 SSLT W" }, { 0xC0F3807Cu, 0, "3807C SSLT W" }, { 0xC0F38084u, 0, "38084 SSLT W" },
    { 0xC0F380A0u, 0, "380A0 SSLT W" }, { 0xC0F380A4u, 0, "380A4 SSLT W" },
    /* X5T1c: pyramida L0 (FUN_0068ff40: 3846C = pitch S+0xCC & 0x7FFF0) + 38434/38444 */
    { 0xC0F38434u, 0, "38434 pyr" }, { 0xC0F38444u, 0, "38444 pyr" }, { 0xC0F38448u, 0, "38448 pyr L0" }, { 0xC0F3844Cu, 0, "3844C pyr L0" },
    { 0xC0F38450u, 0, "38450 pyr L0" }, { 0xC0F38454u, 0, "38454 pyr L0" }, { 0xC0F38458u, 0, "38458 pyr L0" }, { 0xC0F3845Cu, 0, "3845C pyr L0" },
    { 0xC0F38460u, 0, "38460 pyr L0" }, { 0xC0F38464u, 0, "38464 pyr L0" }, { 0xC0F38468u, 0, "38468 pyr L0" }, { 0xC0F3846Cu, 0, "3846C pyr L0 pitch" },
    { 0xC0F38470u, 0, "38470 pyr L0" }, { 0xC0F38474u, 0, "38474 pyr L0" }, { 0xC0F38478u, 0, "38478 pyr L0" }, { 0xC0F3847Cu, 0, "3847C pyr L0" },
    /* X5T3 (LCD_WIDTH_PATH.md): LCD decim/frakce + EEKO ctx 0x01E8053C */
    { 0xC0F11184u, 0, "11184 H decim" }, { 0xC0F11188u, 0, "11188 H decim" }, { 0xC0F11588u, 0, "11588 V decim" }, { 0xC0F11590u, 0, "11590 V decim" },
    { 0xC0F112C8u, 0, "112C8 H frakce" }, { 0xC0F11308u, 0, "11308 V frakce" }, { 0xC0F11314u, 0, "11314 V frakce" },
    { 0x01E8053Cu + 0x0Cu, 1, "EEKO ctx +0C" }, { 0x01E8053Cu + 0x10u, 1, "EEKO ctx +10" }, { 0x01E8053Cu + 0x14u, 1, "EEKO ctx +14" },
    { 0x01E8053Cu + 0x18u, 1, "EEKO ctx +18" }, { 0x01E8053Cu + 0x1Cu, 1, "EEKO ctx +1C" }, { 0x01E8053Cu + 0x20u, 1, "EEKO ctx +20" },
    { 0x01E8053Cu + 0x28u, 1, "EEKO ctx +28" }, { 0x01E8053Cu + 0x2Cu, 1, "EEKO ctx +2C" }, { 0x01E8053Cu + 0x90u, 1, "EEKO ctx +90" },
    /* X5T5: Bilaluv blok (Crop-mood-eosm-filmgate crop_rec ř. 2862–2892): Black_Bar + geometrie 3B/3A (Ph) a 389xx (Ph/4) — stin */
    { 0xC0F3B038u, 0, "3B038 Black_Bar" }, { 0xC0F3B088u, 0, "3B088 Black_Bar" }, { 0xC0F3B054u, 0, "3B054 (Pv+6,Ph+7)" },
    { 0xC0F3B070u, 0, "3B070 (Pv+6,Ph+57)" }, { 0xC0F3B074u, 0, "3B074 (Pv,Ph+57)" }, { 0xC0F3B0D8u, 0, "3B0D8" }, { 0xC0F3B0DCu, 0, "3B0DC (Pv,Ph+4F)" },
    { 0xC0F3A04Cu, 0, "3A04C (Pv+6,Ph/4+5)" }, { 0xC0F3A0A0u, 0, "3A0A0 (Pv+A,Ph+B)" }, { 0xC0F3A0B0u, 0, "3A0B0 (Pv+A,Ph+8)" },
    /* X5L1c (NOC_L1_SYNTEZA §6): ctecka urovne 0 — orez (pad − okraj 14) >> 1 (3279 0x00020002, 3285 0x7FFD7FFD, 3287 0), radek, sirka, roztec */
    { 0xC0F3AC04u, 0, "3AC04 L0A orez" }, { 0xC0F3AC38u, 0, "3AC38 L0B orez" }, { 0xC0F3ABE0u, 0, "3ABE0 L0 radek" }, { 0xC0F3ABFCu, 0, "3ABFC L0 sirka" },
    { 0xC0F3ABECu, 0, "3ABEC L0 roztec" },
    /* X5L1d (research_2026_10_12_L1_uroven/SYNTEZA §2): tabulky develop od ARM kazdy job (FF34310C) — predikce ze statickych ROM tabulek, stejne 3279 i 3287 */
    { 0xC0F2C044u, 0, "2C044 0x31C b20/16" }, { 0xC0F2C058u, 0, "2C058 Postpro" }, { 0xC0F2C05Cu, 0, "2C05C Postpro" }, { 0xC0F2C060u, 0, "2C060 Postpro" },
    { 0xC0F2C064u, 0, "2C064 Postpro" }, { 0xC0F2C068u, 0, "2C068 Postpro" }, { 0xC0F2C06Cu, 0, "2C06C Postpro" }, { 0xC0F2C070u, 0, "2C070 Postpro" },
    { 0xC0F2C074u, 0, "2C074 Postpro" }, { 0xC0F2C078u, 0, "2C078 Postpro" }, { 0xC0F2C07Cu, 0, "2C07C Postpro" }, { 0xC0F2C080u, 0, "2C080 Postpro" },
    { 0xC0F2C084u, 0, "2C084 Postpro" }, { 0xC0F2C088u, 0, "2C088 Postpro" }, { 0xC0F2C08Cu, 0, "2C08C Postpro" }, { 0xC0F2C090u, 0, "2C090 Postpro" },
    { 0xC0F2C094u, 0, "2C094 Postpro" }, { 0xC0F2C098u, 0, "2C098 Postpro" }, { 0xC0F2C09Cu, 0, "2C09C Postpro" }, { 0xC0F2C0A0u, 0, "2C0A0 Postpro" },
    { 0xC0F2C0A4u, 0, "2C0A4 Postpro" }, { 0xC0F2C0A8u, 0, "2C0A8 Postpro" }, { 0xC0F2C0ACu, 0, "2C0AC Postpro" },
    { 0xC0F20000u, 0, "20000 Lotus LUT" }, { 0xC0F20004u, 0, "20004 Lotus LUT" }, { 0xC0F20008u, 0, "20008 Lotus LUT" }, { 0xC0F2000Cu, 0, "2000C Lotus LUT" },
    { 0xC0F3D020u, 0, "3D020 0x318" }, { 0xC0F3D024u, 0, "3D024 0x318" }, { 0xC0F3D028u, 0, "3D028 0x318" }, { 0xC0F3D02Cu, 0, "3D02C 0x318" },
    { 0xC0F38934u, 0, "38934" }, { 0xC0F38960u, 0, "38960" }, { 0xC0F389A4u, 0, "389A4" }, { 0xC0F389B4u, 0, "389B4" },
    { 0xC0F389D4u, 0, "389D4" }, { 0xC0F389E4u, 0, "389E4" }, { 0xC0F389ECu, 0, "389EC" },
};
#define M0_NR (sizeof(m0_regs) / sizeof(m0_regs[0]))

/* predikce: { 6804, nazev, { {reg, hodnota} ..., {0,0} } } — hodnota 0x0 = neznama (jen zapsat) */
typedef struct { uint32_t r6804; const char *nm; uint32_t p[24][2]; } m0_pred_t;
static const m0_pred_t m0_pred[] = {
    { 0x0962011Bu, "1x3 2.46 24p (FIRE; ref.)", { { 0xC0F08184u, 0x905u }, { 0xC0F0713Cu, 0x930u }, { 0xC0F07150u, 2311u }, { 0x000567E4u, 2272u } /* FIRE stin SSLT ⇒ ziva kopie [O] */, { 0, 0 } } },
    { 0x093A011Bu, "1x3 16:9/2.39 24p (FIRE)", { { 0xC0F0713Cu, 0x930u }, { 0xC0F07150u, 2311u }, { 0, 0 } } },
    { 0x0528011Bu, "nativ 1080p (ref.)", { { 0xC0F08184u, 0x525u }, { 0xC0F38024u, 0x05250207u }, { 0xC0F383DCu, 0x05250207u },
      { 0xC0F11394u, 0x04F9076Fu }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0xC0F07150u, 0x527u }, { 0x000567E4u, 1280u }, { 0, 0 } } },
    /* R9: 25p — FIRE nema (init_gate 0) ⇒ ocekavan nativ downstream (pozor: ctl_apply muze menit te2) */
    { 0x08F8011Bu, "1x3 2.46 25p (R9)", { { 0xC0F06014u, 0x9BDu }, { 0xC0F06008u, 0x01800180u }, { 0xC0F0713Cu, 0x8F8u }, { 0xC0F07150u, 0x527u },
      { 0xC0F08184u, 0x525u }, { 0xC0F38024u, 0x05250207u }, { 0xC0F383DCu, 0x05250207u }, { 0xC0F11394u, 0x04F9076Fu }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0, 0 } } },
    { 0x08D6011Bu, "1x3 pomer 25p (R9)", { { 0xC0F06014u, 0x9BDu }, { 0xC0F06008u, 0x01800180u }, { 0xC0F0713Cu, 0x8D6u }, { 0xC0F07150u, 0x527u },
      { 0xC0F08184u, 0x525u }, { 0xC0F11394u, 0x04F9076Fu }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0, 0 } } },
    /* R10: 720p — nativ a 3x3 presety (downstream = nativ 720p) */
    { 0x02B6011Bu, "nativ 720p (R10 ref.)", { { 0xC0F08184u, 0x2B3u }, { 0xC0F1A00Cu, 0x0281076Fu }, { 0xC0F11394u, 0x027F076Fu }, { 0xC0F1155Cu, 0x028104FFu },
      { 0xC0F11ACCu, 0x00030004u }, { 0xC0F38024u, 0x02B30207u }, { 0xC0F383D4u, 0x001D0020u }, { 0xC0F383DCu, 0x02B40207u },
      { 0xC0F0713Cu, 0x2B4u }, { 0xC0F07150u, 0x26Du }, { 0x000567E4u, 656u }, { 0xC0F04210u, 0x018A06F0u }, { 0, 0 } } },
#define M0_720 { 0xC0F08184u, 0x2B3u }, { 0xC0F1A00Cu, 0x0281076Fu }, { 0xC0F11394u, 0x027F076Fu }, { 0xC0F11ACCu, 0x00030004u }, { 0xC0F38024u, 0x02B30207u }, { 0x000567E4u, 656u }
    { 0x0343011Bu, "3x3 60p (R10)", { { 0xC0F06014u, 0x3E8u }, { 0xC0F0713Cu, 0x32Bu }, { 0xC0F07150u, 0x2E5u }, { 0xC0F04410u, 0x03400E38u }, M0_720, { 0, 0 } } },
    { 0x03DE011Bu, "3x3 50p (R10)", { { 0xC0F06014u, 0x4AFu }, { 0xC0F0713Cu, 0x3DEu }, { 0xC0F07150u, 0x3D2u }, { 0xC0F04410u, 0x03DB0E38u }, M0_720, { 0, 0 } } },
    { 0x0438011Bu, "3x3 48p (R10)", { { 0xC0F06014u, 0x4E1u }, { 0xC0F0713Cu, 0x421u }, { 0xC0F07150u, 0x3DBu }, { 0xC0F04410u, 0x04350E38u }, M0_720, { 0, 0 } } },
    { 0x0456011Bu, "3x3 45p (R10)", { { 0xC0F06014u, 0x531u }, { 0xC0F0713Cu, 0x440u }, { 0xC0F07150u, 0x3CFu }, { 0xC0F04410u, 0x04530E38u }, M0_720, { 0, 0 } } },
    /* OG0 (29.10., memory research_2026_10_29_open_gate/SYNTEZA.md): open gate = crop_rec Full-res LV, anam. fullres — downstream = nativ 1080p (crop_rec ho nemeni) [K];
     * 713C/7150 = Canon nativ (0x55E/0x527 [M M0 r1c]) + YRES_DELTA 2612 (fullres; reg_override_HEAD34); anam. jen 713C 0xEEE (reg_override_bits HEAD4 nesaha);
     * 04410 (ch4 yb|xb) M0 cte MEM ⇒ vzdy 0 [M] ⇒ tady ne; predikce 0x0F592894 / 0x0EEB0E38 hlasi OG0 (shamem, jako jadro edmac_get_length) */
    { 0x0F5C02FEu, "open gate Full-res LV (OG0)", { { 0xC0F06800u, 0x00010018u }, { 0xC0F06008u, 0x03170317u }, { 0xC0F06014u, 0xFFEu }, { 0xC0F0713Cu, 0xF92u },
      { 0xC0F07150u, 0xF5Bu }, { 0xC0F38024u, 0x05250207u }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0xC0F11394u, 0x04F9076Fu }, { 0, 0 } } },
    { 0x0EEE011Bu, "anamorphic fullres 1x3 (OG0)", { { 0xC0F06800u, 0x00010017u }, { 0xC0F06008u, 0x01800180u }, { 0xC0F06014u, 0x103Au }, { 0xC0F0713Cu, 0xEEEu },
      { 0xC0F07150u, 0x527u }, { 0xC0F38024u, 0x05250207u }, { 0xC0F1A00Cu, 0x04F9076Fu }, { 0xC0F11394u, 0x04F9076Fu }, { 0, 0 } } },
    /* R11: x5 — nativ, 3.3K, 3.5K CENTER_Z (downstream = nativ x5) */
#define M0_X5 { 0xC0F08184u, 0x563u }, { 0xC0F37A70u, 0x056303A7u }, { 0xC0F08548u, 0x05630E9Cu }, { 0xC0F26810u, 0x05630008u }, { 0xC0F1A00Cu, 0x02FF047Fu }, \
              { 0xC0F11394u, 0x02FF047Fu }, { 0xC0F1155Cu, 0x02FF047Fu }, { 0xC0F11ACCu, 0x0020002Du }, { 0xC0F38070u, 0x0317012Au }, { 0xC0F42014u, 0x0317012Au }, \
              { 0xC0F4204Cu, 0x0316012Au }, { 0xC0F04A10u, 0x03000900u }, { 0xC0F07150u, 0x538u }, { 0x000567E4u, 784u }, { 0x00056934u, 792u }, { 0x000329F8u, 0x563u }
    { 0x056601EBu, "nativ x5 (R11 ref.)", { M0_X5, { 0xC0F383D4u, 0x02080261u }, { 0, 0 } } },
    { 0x076A01C3u, "3.3K x5 (R11)", { M0_X5, { 0xC0F0713Cu, 0x76Au }, { 0xC0F06014u, 0x848u }, { 0xC0F06008u, 0x01D701D7u }, { 0xC0F38024u, 0x05630357u },
      { 0xC0F383D4u, 0x822A8129u }, { 0xC0F383DCu, 0x85428254u } /* X5C1 */, { 0xC0F04410u, 0x07671768u }, { 0, 0 } } },
    { 0x070001EBu, "3.5K x5 CENTER_Z (R11)", { M0_X5, { 0xC0F0713Cu, 0x700u }, { 0xC0F04410u, 0x06FD1998u }, { 0, 0 } } },
    /* X0 (29.10.): sirsi / vyssi CENTER_Z (crop_rec czw_tab) — downstream nativ x5 (okno 299 × 792), IN-A = sirka cteni, ch4 yb = hi − 3, xb = W·14/8 */
    { 0x0683020Bu, "X0 UHD x5 (W 4000)", { M0_X5, { 0xC0F0713Cu, 0x683u }, { 0xC0F06008u, 0x02220222u }, { 0xC0F06014u, 0x725u }, { 0xC0F38024u, 0x056303E7u },
      { 0xC0F383D4u, 0x81D28170u }, { 0xC0F383DCu, 0x84EA829Bu }, { 0xC0F04410u, 0x06801B58u }, { 0, 0 } } },
    { 0x0624022Bu, "X0 4K x5 (W 4256)", { M0_X5, { 0xC0F0713Cu, 0x624u }, { 0xC0F06008u, 0x02400240u }, { 0xC0F06014u, 0x6C6u }, { 0xC0F38024u, 0x05630427u },
      { 0xC0F383D4u, 0x81A28190u }, { 0xC0F383DCu, 0x84BA82BBu }, { 0xC0F04410u, 0x06211D18u }, { 0, 0 } } },
    { 0x07BE01ABu, "X0 3K vys. x5 (W 3232)", { M0_X5, { 0xC0F0713Cu, 0x7BEu }, { 0xC0F06008u, 0x01BF01BFu }, { 0xC0F06014u, 0x8B9u }, { 0xC0F38024u, 0x05630327u },
      { 0xC0F383D4u, 0x82208110u }, { 0xC0F383DCu, 0x8538823Bu }, { 0xC0F04410u, 0x07BB1618u }, { 0, 0 } } },
};
#define M0_NP (sizeof(m0_pred) / sizeof(m0_pred[0]))

#define M0_SEEN 24
static uint32_t m0_seen[M0_SEEN]; static int m0_nseen = 0;
static uint32_t m0_cur = 0, m0_since = 0;
/* ═══ X5T0 (11.10.2026) — PASIVNI zaznam pro 3.3K PLNY ZABER (memory research_2026_10_11_x5_sirka/W_SET.md §4) ═══════════════════
 * Pred sirsim developem (W 1904/2560/3264) zmerit, co W_SET neumi odvodit: zivy blok SSDEV k5 (pole +0x38..+0x18C — adresy bufferu,
 * nebo float konstanty? 0x42440000 = 49.0 = pyramida L4 V, 0x48364000 = 186624 = 432² a +0x184 = 432), vsechna SetEDmac v 3.3K
 * (kanal, adresa, 11 slov deskriptoru: off1a off1b off2a off2b off3 xa xb ya yb xn yn), cely te2 x5 radek dbd4. NIC nezapisuje.
 * Hradlo: crop_rec preset 3.3K (crop_preset_index 3). sed hak = horka cesta ⇒ jen 1 nacteni priznaku mimo 3.3K. */
static volatile uint32_t x5t0_on = 0;
static uint32_t x5_ssd[124], x5_ssd_d = 0, x5_ssd_n = 0, x5_ssd_t = 0;
#define X5_SED_N 32
static uint32_t x5_sed_n[X5_SED_N], x5_sed_a[X5_SED_N], x5_sed_fl[X5_SED_N], x5_sed_p[X5_SED_N], x5_sed_w[X5_SED_N][11];
static volatile uint32_t x5_ssd_sub = 0, x5_ssd_miss = 0, x5_ssd_pre150 = 0, x5_ssd_off1b = 0;
/* X5T13 T-A: EEKO tabulka pomeru developu 0x01E4C284 radek 5 (x5 slot k5; idx = slot word0 = MEM 0x01E81A80) [0]/[1] = H n/d. Cte ji JEN EEKO cmd2
 * FUN_01e15178 (jediny volajici FUN_01e1b938 case 2 = SetPathParam se slotem 0x1F0) hned po memcpy slotu ⇒ tabulka se prepina VYHRADNE v ssd haku spolu
 * se slotem (T-A slot ⇒ 160/80, jakykoli jiny ⇒ zpet 1/1) ⇒ nativni x5 nikdy nedostane 160/80. Sdili ji nativni x5 zoom; radek 6 (x10) se nesaha. Necachovany alias. */
#define X5TA_TAB (0x41E4C284u + 5u * 0x38u)
static volatile uint32_t x5ta_on = 0, x5ta_sv[2], x5ta_set = 0, x5ta_rest = 0, x5ta_bad = 0;
static void x5ta_restore(void) { if (!x5ta_on) return; MEM(X5TA_TAB) = x5ta_sv[0]; MEM(X5TA_TAB + 4u) = x5ta_sv[1]; x5ta_on = 0; x5ta_rest++; }
static void x5ta_apply(void)   /* jen z nativniho 1/1 (jinak nesahat a pocitat) */
{
    if (x5ta_on) return;
    uint32_t n0 = MEM(X5TA_TAB), d0 = MEM(X5TA_TAB + 4u);
    if (n0 != 1u || d0 != 1u) { x5ta_bad++; return; }
    x5ta_sv[0] = n0; x5ta_sv[1] = d0; MEM(X5TA_TAB) = 160u; MEM(X5TA_TAB + 4u) = 80u; x5ta_on = 1; x5ta_set++;
}
/* X5L1v (FX148): SUSAN-0 „dalsi uroven“ slotu L1 podle paky x5_vnx (deklarace u x5_sslt v lvfix.c); jen z x5_ssd_hook (init). x5_vnx 0 = puvodni chovani
 * (+0x178 = 196×824, +0x17C = hodnota ROM zachycena z cerstveho slotu) ⇒ bez paky beze zmeny i pri znovu predanem (uz prevedenem) slotu. */
static void x5_vnx_apply(uint32_t d)
{
    if (x5_vnx == 1u) { MEM(d + 0x178u) = 0u; MEM(d + 0x17Cu) = 0u; x5_vnx_n++; }
    else if (x5_vnx == 2u) { MEM(d + 0x178u) = (392u << 16) | 1608u; MEM(d + 0x17Cu) = x5_vnx_o17c; x5_vnx_n++; }
    else { MEM(d + 0x178u) = (196u << 16) | 824u; MEM(d + 0x17Cu) = x5_vnx_o17c; }
    x5_vnx_rb[0] = MEM(d + 0x178u); x5_vnx_rb[1] = MEM(d + 0x17Cu); x5_vnx_ap++;
}
static void x5_ssd_hook(uint32_t *regs)   /* ssd_hook (init LV, vzacne). X5T0: ssd_chk pousti jen rezim 1..3 ⇒ x5 slot (word0 5) hledat primo */
{
    if (!x5t0_on && !(&crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5))) { x5ta_restore(); x5l1_live = 0; return; }   /* X5T13, X5L1; CZ1: + 3.5K */
    uint32_t hs[2] = { 0u, 0u }, b = MEM(SSD_OBJP);
    if (regs[4] >= 0x1000u && regs[4] < 0x20000000u && !(regs[4] & 3u)) hs[0] = MEM(regs[4] + 0xCu);
    if (b >= 0x1000u && b < 0x20000000u && !(b & 3u)) hs[1] = MEM(b + 0xCu);
    for (int i = 0; i < 2; i++) {
        uint32_t h = hs[i];
        if (h < 0x1000u || h >= 0x20000000u || (h & 3u)) continue;
        uint32_t d = h + 8u;
        uint32_t v144 = MEM(d + 0x144u);
        { const x5w_t *ev = x5w_find(x5_act());   /* FX161: + uz prevedeny slot sady vysky (vystup V h − 16) */
          if (MEM(d) != 5u || (v144 != 768u && v144 != 376u && !(ev && ev->h && v144 == ev->h - 16u))) continue; }   /* slot x5 (k5): rezim 5, vystup V 768 (X5L1: 376 = uz prevedeny na L1) */
        uint32_t w = x5_act(), h150 = MEM(d + 0x150u);
        const x5w_t *e = x5w_find(w);
        if (h150 != 1152u && !(e && h150 == e->wp)) continue;
        x5_ssd_pre150 = h150;
        x5l1_live = (v144 == 376u && e && e->l1b) ? 1u : 0u;   /* X5L1: znovu predany prevedeny slot */
        if (w && e && e->rz) x5ta_apply(); else x5ta_restore();   /* X5T13: tabulka podle slotu, ktery EEKO prave dostane */
        if (w && e && e->l1b == 1u && h150 == e->wp && v144 == 376u && x5_vnx_have) x5_vnx_apply(d);   /* X5L1v: znovu predany prevedeny slot L1 — paka V i tady */
        if (w && e && h150 == 1152u) {   /* X5T1: H rada (W_SET §2; pro 1904 = x1 slot k1); X5T7: sirka pruchodu wd ≠ roztec wp (jako k7) */
            if (e->l1b == 1u) { x5_vnx_o17c = MEM(d + 0x17Cu); x5_vnx_have = 1; }   /* X5L1v: +0x17C z cerstveho slotu Canonu (navrat po V0) */
            MEM(d + 0x13Cu) = e->wd; MEM(d + 0x150u) = e->wp; MEM(d + 0x15Cu) = e->wd; MEM(d + 0x170u) = e->wp; MEM(d + 0x1E4u) = e->wd;
            { uint32_t pw = (e->rz || e->l1b) ? e->sw : e->wd;   /* X5T13 T-A: pyramida = VSTUP developu (3264), vystupni pole = 1632 (Canon k2: pyramida jako k1, vystup 1280) */
              for (uint32_t l = 0; l < 5u; l++) MEM(d + 0x40u + l * 0x34u) = (pw >> l) << 16; }   /* 1904/952/476/238/119, lo16 0 */
            MEM(d + 0x178u) = (MEM(d + 0x178u) & 0xFFFF0000u) | e->l1;                        /* lo = lvlW1 − 12 (k5 584 = 596 − 12; 1904 → 960) */
            /* X5T1c (PYR_LEVEL_FIELDS.md): PADY urovni pyramidy (slovo +0x28 bloku urovne, bloky po 0x34 od +0x38) = (pad + {0,0,12,8,4}) << 16 | {24,12,12,8,4};
             * pad = zarovnani sirky urovne (FUN_0050c464, emulator pyr_emu.py reprodukuje k1–k6). x5 nechal pady x5 (88/44/0/2/3) ⇒ cteni 2032 px = 1778 B
             * (ne nasobek 16) vs zapis 2048 px ⇒ develop nezacal (FX105: 04A08 = start − 1 radek). SSLT W 1920 ⇒ pady 104/52/0/0/0 = x1 slot k1. */
            for (uint32_t l = 0; l < 5u; l++) MEM(d + 0x060u + l * 0x34u) = e->pad[l];   /* X5T2: pady dle sirky (pyr_emu.py) */
            if (e->h) {   /* FX161 (vyska_a1 §2, emulace EEKO cmd2..cmd3 0 assertu): svisla pole = VSTUPY derivace — urovne L0..L4 V hi16 = h >> l (lo16 beze zmeny),
                           * vystup V +0x144/+0x164/+0x1E8 = h − 16, +0x178 hi = L1 V; Ohyear +0x188/+0x19C beze zmeny (krok V 20 587 ≤ 0x8000). Jen cela sada (jinak assert :1140). */
                for (uint32_t l = 0; l < 5u; l++) MEM(d + 0x44u + l * 0x34u) = ((e->h >> l) << 16) | (MEM(d + 0x44u + l * 0x34u) & 0xFFFFu);
                MEM(d + 0x144u) = e->h - 16u; MEM(d + 0x164u) = e->h - 16u; MEM(d + 0x1E8u) = e->h - 16u;
                MEM(d + 0x178u) = ((e->h >> 1) << 16) | (MEM(d + 0x178u) & 0xFFFFu);
                x5hh_sd++; x5hh_rb[0] = MEM(d + 0x44u); x5hh_rb[1] = MEM(d + 0x114u); x5hh_rb[2] = MEM(d + 0x144u); x5hh_rb[3] = MEM(d + 0x178u);   /* readback */
            }
            if (e->tile >= 10u && e->sw > e->wd) {   /* X5T14 V0a (PHOTO_STRIPES_A §4): off1b ctecky urovne (blok l +0x1C) += rozdil delky radku plne pyramidy a vyrezu */
                static const uint8_t bpp[5] = { 7u, 14u, 32u, 32u, 32u };   /* bity/px: L0 14b/2, L1 2×14b/2, L2–L4 2×16b (FUN_01e11760) */
                for (uint32_t l = 0; l < 5u; l++) MEM(d + 0x04Cu + l * 0x34u) += (((e->sw >> l) - (e->wd >> l)) * bpp[l]) / 8u;   /* 1120/1120/1280/640/320 */
                x5_ssd_off1b++;
            }
            if (e->l1b) {   /* X5L1 (FIRE_LIKE_L1.md §3): develop z L1 — blok 0 ← blok 1, pocet urovni 0, pady 8/8, vystup 1632×376 */
                for (uint32_t k = 0; k < 13u; k++) MEM(d + 0x30u + 4u * k) = MEM(d + 0x64u + 4u * k);
                /* X5L1c (NOC_L1_SYNTEZA): blok 0 xb = sirka pruchodu wd; pady = okraj ctecky tak, aby radek zustal radkem SSLT L1 ((sw >> 1) + 32 px = 2912 B):
                 * pad = ((sw >> 1) + 16 − wd) / 2 ⇒ 3285/3286 (1632) 8/8 beze zmeny, 3287 (1620) 14/14 = okraj Canonu 14 ⇒ orez ctecky L0 0 (ne 0x7FFD) */
                { uint32_t p0 = ((e->sw >> 1) + 16u - e->wd) / 2u;
                  MEM(d + 0x40u) = (e->wd << 16) | (MEM(d + 0x40u) & 0xFFFFu); MEM(d + 0x5Cu) = 0u; MEM(d + 0x60u) = (p0 << 16) | p0; }
                MEM(d + 0x28u) = 0u;
                if (e->l1b == 1u) x5_vnx_apply(d);   /* SUSAN-0: rozmery „dalsi“ urovne = L2 (x5_vnx 0); X5L1v: V0/V1 tester */
                MEM(d + 0x144u) = 376u; MEM(d + 0x164u) = 376u; MEM(d + 0x1E8u) = 376u;
                /* X5L1b (FX128 X5EEKO.TXT: assert EekoOhyearKiPrm.c r. 167 v FUN_01e04300 ← FUN_01e14e92 ← cmd2): svisly krok mapy „Ohyear“
                 * ((+0x188 << 16) / V_in) / [+0x1A2] ≤ 0x8000 — 1146/376/6 = 33290 ✗ (nativ 1146/768 = 16298) ⇒ +0x188 · 376/768 (561 ⇒ 16296 = nativ krok) */
                MEM(d + 0x188u) = (MEM(d + 0x188u) * 376u) / 768u;
                x5l1_live = 1; x5l1_sub++;
                x5l1_rb[0] = MEM(d + 0x40u); x5l1_rb[1] = MEM(d + 0x60u); x5l1_rb[2] = MEM(d + 0x13Cu); x5l1_rb[3] = MEM(d + 0x150u);   /* X5L1c readback */
            }
            x5_ssd_sub++;
        }
        for (uint32_t k = 0; k < 124u; k++) x5_ssd[k] = MEM(d + 4u * k);   /* po zasahu = co develop dostal */
        x5_ssd_d = d; x5_ssd_n++; x5_ssd_t = (uint32_t)get_ms_clock();
        return;
    }
    x5_ssd_miss++;
    x5ta_restore();   /* X5T13: slot nepoznan ⇒ nativ */
    x5l1_live = 0;    /* X5L1 */
}
/* X5T1 te2 radky x5 + okno histogramu: zapis HNED pri volbe v menu (EEKO radek prebira az pri initu), navrat pri nativ / mimo 3.3K. */
#define X5T_N 6
#define X5T_NO 20   /* X5L1g: + V vstup/orez +0x08/+0x0C/+0x2C (L1 vystup 376 r.); FX193: + orez x0/y0 +0x20/+0x24; X5HC: + y/x platna +0xE0/+0xDC NA ZACATKU (navrat y 0, x 150 pred pomery — R3) */
static const uint8_t x5t_off[X5T_NO] = { 0xE0, 0xDC, 0x00, 0x04, 0x08, 0x0C, 0x28, 0x2C, 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44, 0x48, 0x4C, 0x50, 0x54, 0x20, 0x24 };
static uint32_t x5t_rw[X5T_N], x5t_sv[X5T_N][X5T_NO];
static volatile uint32_t x5t_n = 0, x5t_set = 0, x5t_rest = 0, x5h_have = 0, x5h_orig[4], x5h_set = 0;
static volatile uint32_t x5h_ctx = 0, x5h_fix = 0;
/* X5T1b: okno histogramu OBNOVOVAT kazdy tik (jako FIRE hist_win_tick v ctl_task). X5T1 ho zapsal jen 1× pred restartem; Canon pri restartu LV
 * zalozil NOVY ctx (MEM(0x2D30C) 0x6a9e4c → 0x6a9d70) s oknem 0,0,720,480 > vystup 288 r. ⇒ IRQ histogramu (bit 0x80) neprijde ⇒ LCD stoji
 * (B1525/B1526) ⇒ ResumeLiveView v crop_rec nedobehl ⇒ displej vypnuty + uilock (FX104 test 11.10.). */
static void x5_hist_tick(void)
{
    uint32_t c = MEM(0x2D30Cu);
    if (c < 0x1000u || c >= 0x20000000u || (c & 3u)) return;
    volatile uint32_t *hw = (volatile uint32_t *)(c + 0xA0u);
    const x5w_t *e = x5w_find(x5t_w);
    uint32_t y1 = (e && x5_out_eff()) ? x5_out_eff() - 1u : e ? e->out - 1u : 287u;   /* FX193: vyska vystupu dle orezu zaznamu */
    if (x5t_w && e) {
        if (c != x5h_ctx) { x5h_ctx = c; x5h_have = 0; }
        if (hw[0] == 0u && hw[1] == 0u && hw[2] == 720u && hw[3] == y1) return;
        if (!x5h_have && hw[2] == 0x2D0u && hw[3] <= 480u) { for (int i = 0; i < 4; i++) x5h_orig[i] = hw[i]; x5h_have = 1; }
        hw[0] = 0u; hw[1] = 0u; hw[2] = 720u; hw[3] = y1; x5h_fix++;
    } else if (x5h_have && c == x5h_ctx && hw[0] == 0u && hw[1] == 0u && hw[2] == 720u && hw[3] < 480u) {
        for (int i = 0; i < 4; i++) hw[i] = x5h_orig[i];
        x5h_have = 0;
    }
}
/* X5T1c: OUT1 slotu (+0x154, pevne 0x48440000; 1152x768x2 konci 0x485F0000, 1904x768x2 az 0x4870B000) — kdo pouziva pamet ZA nativnim koncem?
 * Hash 16 bloku po 0x11B00 B (= 0x485F0000..0x4870B000), 2 vzorky (pri zapisu M0 a o 1 s driv) ⇒ meni se = nekdo ji pouziva. */
static uint32_t x5o_h[2][16]; static volatile uint32_t x5o_n = 0;
static void x5_out1_hash(int k)
{
    for (int b = 0; b < 16; b++) { uint32_t h = 2166136261u, a = 0x485F0000u + (uint32_t)b * 0x11B00u; for (uint32_t i = 0; i < 0x11B00u; i += 256u) h = (h ^ MEM(a + i)) * 16777619u; x5o_h[k][b] = h; }
    x5o_n++;
}
/* X5T2: CERNE PRUHY nad/pod pasem LCD (jako FIRE bars_fill B1521): Canon vystup vystredi, radky mimo nikdo neprepisuje ⇒ zmrzly stary obraz
 * (FX106: „nahore/dole zmrzly artefakt“). 4 display buffery 5D3 (platform consts YUV422_LV_BUFFER_1..4, nezavisle na rezimu).
 * Plan: po aktivaci +0,3 / +1 / +3 s, pak kazde 2 s; po zavreni menu znovu. */
static volatile uint32_t x5b_since = 0, x5b_step = 0, x5b_n = 0;
/* FX266 recon „vlasek dole“ (3.3K 16:9; FX262 orez 364 i FX263 pruhy ±1 r. nepomohly): 1× za sezeni ~5 s po startu prumer Y/U/V 32 vzorku v radcich bot−4..bot+3
 * VRAM bufferu 0 a 1 (bot = spodni hrana obrazu dle out) ⇒ ktery radek je „cizi“ a jakou ma barvu. Jen cteni. */
static void x5_vram_probe(uint32_t out)
{
    static const uint32_t db2[2] = { 0x47000000u, 0x470AF000u };
    const uint32_t bot = (480u - out) / 2u + out;
    for (int b = 0; b < 2; b++) for (int i = 0; i < 8; i++) {   /* FX270: b = 0 leva / 1 prava pulka bufferu 0 (user „vpravo dole“) */
        const int r = (int)bot - 6 + i; uint32_t sy = 0, su = 0, sv = 0;
        if (r >= 0 && r < 480) for (uint32_t k = 0; k < 16u; k++) { const volatile uint8_t *q = (const volatile uint8_t *)(db2[0] + (uint32_t)r * 1440u + ((uint32_t)b * 180u + 4u + k * 11u) * 4u); su += q[0]; sy += q[1]; sv += q[2]; }
        vr_y[b][i] = (uint8_t)(sy / 16u); vr_u[b][i] = (uint8_t)(su / 16u); vr_v[b][i] = (uint8_t)(sv / 16u);
    }
    vr_out = out; vr_bot = bot; vr_n++;
}
static void x5_bars_fill(uint32_t out)
{
    if (ho_ext) { ho_bars++; return; }   /* H1: pevne LCD buffery — na externim vystupu nic (jako bars_fill) */
    if (out >= 480u) return;   /* 2K32: obraz pres celou vysku LCD (2K 3:2 720×480) ⇒ zadne pruhy (jinak FX263 krajni radky = cerna linka) */
    static const uint32_t db[4] = { 0x47000000u, 0x470AF000u, 0x4715E000u, 0x4B546800u };
    uint32_t top = (480u - out) / 2u + 1u, bot = top + out - 2u;   /* FX263: i krajni radek obrazu z obou stran (FX262 [M user] 3.3K 16:9 „mini proužek dole“ i pri orezu 364 ⇒ hypoteza: radek mezi obrazem a pruhem, ktery nikdo neprepisuje; LCD si svuj radek kazdy snimek prepise) */
    for (int k = 0; k < 4; k++) {
        volatile uint32_t *p = (volatile uint32_t *)db[k];
        for (uint32_t y = 0; y < 480u; y++) { if (y >= top && y < bot) continue; for (uint32_t x = 0; x < 360u; x++) p[y * 360u + x] = 0u; }
    }
    x5b_n++;
}
static void x5_bars_tick(uint32_t now)
{
    const x5w_t *e = x5w_find(x5_act());
    static int pm = 0; int ms = gui_menu_shown();
    if (!e || !lv || LV_PAUSED || RECORDING || ms) { if (!e || !lv) x5b_since = 0; if (pm && !ms) {} pm = ms; if (ms) x5b_since = 0; return; }
    pm = ms;
    if (!x5b_since) { x5b_since = now ? now : 1u; x5b_step = 0; return; }
    uint32_t dt = now - x5b_since;
    if ((x5b_step == 0 && dt > 300u) || (x5b_step == 1 && dt > 1000u) || (x5b_step == 2 && dt > 3000u) || (x5b_step >= 3 && dt > 3000u + 2000u * (x5b_step - 2u)))
        { const uint32_t o = (x5_act() == x5t_w && x5_out_eff()) ? x5_out_eff() : e->out; x5_bars_fill(o); x5b_step++; if (x5b_step == 4u) x5_vram_probe(o); }   /* FX193: letterbox dle orezu zaznamu; FX266 recon */
}
/* X5T2b: OSA PRECHODU — kazdou zmenu sirky (aplikovana/te2/act) + 6 s po ni kazdych 500 ms jeden radek do RAM kruhu; M0 ho vypise
 * (FX107: zamrz/„3D efekt“ pri 2560/3264 bez zaznamu). Jen cteni. */
#define X5R_N 48
typedef struct { uint32_t t, req, apl, te2, act, a08, r1a, r94, r10c0, r1192c, rhist, dmv, ssd, sl; } x5r_t;
static x5r_t x5r[X5R_N]; static volatile uint32_t x5r_n = 0, x5r_key = 0xFFFFFFFFu, x5r_t0 = 0, x5r_last = 0;
static void x5r_tick(uint32_t now)
{
    uint32_t key = (&crop_x5_w ? (uint32_t)crop_x5_w : 0u) ^ (x5t_w << 12) ^ (x5_act() << 20) ^ ((uint32_t)lv << 31) ^ ((uint32_t)LV_PAUSED << 30);
    if (key != x5r_key) { x5r_key = key; x5r_t0 = now; x5r_last = 0; }
    if (!x5t0_on || now - x5r_t0 > 6000u || (x5r_last && now - x5r_last < 500u)) return;
    x5r_last = now ? now : 1u;
    uint32_t i = x5r_n % X5R_N, c = MEM(0x2D30Cu);
    x5r[i].t = now; x5r[i].req = &crop_x5_w_req ? (uint32_t)crop_x5_w_req : 0u; x5r[i].apl = &crop_x5_w ? (uint32_t)crop_x5_w : 0u;
    x5r[i].te2 = x5t_w; x5r[i].act = x5_act(); x5r[i].a08 = MEM(0xC0F04A08u); x5r[i].r1a = (uint32_t)shamem_read(0xC0F1A00Cu);
    x5r[i].r94 = (uint32_t)shamem_read(0xC0F11394u); x5r[i].r10c0 = (uint32_t)shamem_read(0xC0F110C0u); x5r[i].r1192c = (uint32_t)shamem_read(0xC0F1192Cu);
    x5r[i].rhist = (c >= 0x1000u && c < 0x20000000u && !(c & 3u)) ? MEM(c + 0xACu) : 0xFFFFu; x5r[i].dmv = x5_dev_mv; x5r[i].ssd = x5_ssd_sub; x5r[i].sl = x5_sl_n;
    x5r_n++;
}
/* X5T5 — BILALUV Black_Bar: FX109 vypis developu = data jen sloupce 0..2047 pri sirce 3264. Bilal (EOSM) nastavuje C0F3B038 = C0F3B088 = 2
 * („Exceed black bar width limit“) u vsech presetu s Preview_H > ~2048, 0 u ~1916. Na 5D3 tyto registry nejsou v ARM ROM listech ani jako literal
 * v EEKO (base + offset) ⇒ zapis MMIO + stin (jako x4_force) 1 s po aktivaci 3264 a pri zmene zpet znovu (max 50×, pocita se). Jen s volbou v menu. */
extern int __attribute__((weak)) crop_x5_bb;
static volatile uint32_t x5bb_n = 0, x5bb_re = 0, x5bb_t = 0, x5bb_pre38 = 0, x5bb_pre88 = 0;
static void x5bb_write(void)
{
    uint32_t sb = *(volatile uint32_t *)(0x00029B7Cu + 8u);
    static const uint32_t rr[2] = { 0xC0F3B038u, 0xC0F3B088u };
    for (int k = 0; k < 2; k++) { *(volatile uint32_t *)rr[k] = 2u; if (sb) *(volatile uint32_t *)((rr[k] & 0x3FFFFu) | sb) = 2u; }
}
static void x5bb_tick(uint32_t now)
{
    /* X5T6: Black_Bar 2 automaticky pro 2048 (EEKO ho nuluje jen pri startu LV cesty FUN_01e08b5c ⇒ zapis po startu drzi); 3264 jen s volbou (test) */
    uint32_t aw = x5_act();
    if (!(aw == 2048u || (aw == 3264u && &crop_x5_bb && crop_x5_bb)) || !lv || LV_PAUSED || RECORDING) { x5bb_t = 0; x5bb_n = 0; return; }
    if (!x5bb_t) { x5bb_t = now ? now : 1u; return; }
    if (now - x5bb_t < 1000u) return;
    if (!x5bb_n) { x5bb_pre38 = (uint32_t)shamem_read(0xC0F3B038u); x5bb_pre88 = (uint32_t)shamem_read(0xC0F3B088u); x5bb_write(); x5bb_n = 1; return; }
    if (x5bb_re < 50u && ((uint32_t)shamem_read(0xC0F3B038u) != 2u || (uint32_t)shamem_read(0xC0F3B088u) != 2u)) { x5bb_write(); x5bb_re++; }
}
/* ═══ X5H (05.11. noc; memory research_2026_11_05_ph/X5H_SYNTEZA.md) — 1x1 Full (a1) i na HDMI 1080 ═══
 * Radek te2 (5,0) v x5 sdili LCD i HDMI 1080 [R FF343F98 + M FX485 „mi 5/0“, konec EDMAC0 buf+4 146 900]. Dnesni X5T1 dava platno (5,0) jen 118–357 r.
 * ⇒ okno histogramu Canonu {0,84,1620,911} i lvfix {0,0,720,out−1} lezi MIMO platno (19/20 sad [E]) = pravdepodobna pricina zamrzu TEST_V10 D
 * (hypoteza; mechanismus = FX485–488 [M]). X5H-A: jen pomery inst2 platna (+0x48..+0x54), topologie 0 beze zmeny ⇒ platno 1620 × out·9/4 (= obraz LCD ×2,25),
 * LCD vetev bit-identicka, per-snimek 79 zapisu adresne shodnych, okno histogramu uvnitr, EDMAC0 v ramci [E 20/20, kalibrace K0 = kamera bajtove].
 * Jen sady s V zvetsenim <= 45/16 (Canon max, x10): K9 1649 na HDMI ⇒ K5 1643 (crop_rec); X5HC: 2.5K / 2K Full / 2K 3:2 nove s mensim platnem (W 1280 / V strop 45/16).
 * Paky (Debug → 1x3 debug, neukladaji se ⇒ po restartu fotaku VYP): x5h_cv = KROK 1 na LCD (platno do HD bufferu 0x0B152000, displej LCD beze zmeny),
 * x5h_hdmi = KROK 2–4 na HDMI 1080 (crop_rec lvfix_x5h_ok ⇒ sada misto Centre; lvplay lvfix_x5h ⇒ prehravac 1x1). X5HC: vystredeni po brane (x5h_ptick, paka x5hc_pos). */
/* X5HC (FX516, memory research_2026_11_06_x5h_hdmi/PORT_LCD_SYNTEZA.md): FX514 foto + FX515 2 vypisy [M] — platno X5H-A 1620 px je TMAVE od sloupce 1280 (HDMI x 1430,
 * Y ~1,6, presne 1279/1280) v ustalenem a1 i v prechodu. Pricina [M + E + R]: topologie 0 v x5 ⇒ inst2 bere orez 3264 px, H ZMENSI (H pred V, var 0) a V ZVETSUJE
 * na radcich sirky platna; V stupen inst2 pri zvetseni zpracuje jen 1280 px radku (Canon sam zvetsuje V jen na radcich <= 1152 [E nativ (5,0)], zmensuje do ~1792 [M R11]).
 * Slozeni L/R (O4 kopie x5cp) na HDMI bezi a platno cte TENTYZ slozeny buffer jako LCD (1 cteci kanal [E]) — „roleta 810..1279“ ve vypisech FX515 = ziva faze PRED
 * A1 ON (vypis 4 s pred a1, buffer jeste neslozeny) ❌ hypoteza „HDMI vidi jen 1 dlazdici“. Oprava: platno = obraz LCD × 16/9 s W <= 1280 (V <= 45/16 ⇒ mensi W),
 * sady s V zmensenim (2K 1:1) beze zmeny 1620. Umisteni = stred (x5h_ptick: te2 +0xDC/+0xE0 az kdyz EEKO bezi s platnem X5HC — brana C0F04010, R3 jako h2y_tick). [E 19/19] */
typedef struct { uint16_t set, w, h, hn, hd, vn, vd, W, H, x, y; } x5h_t;   /* X5HC: + cil umisteni platna x/y (stred; zapis az po brane, x5h_ptick) */
static const x5h_t x5h_tab[] = {
    /* X5HC (06.11. noc, /ml_5d/analysis_x5hc/x5hc_emu.py): V zvetseni jen na radcich <= 1280 px [M FX515/FX514], V <= 45/16; x/y = stred, zapis az po brane C0F04010 (R3) — generovano, needitovat rucne */
    { 1643, 3264, 1836,  20,  51,  49,  25, 1280,  713, 320, 183 },   /* 3.3K 16:9 K5 (Full na HDMI, prehravac) (W 1280, V x1.96, konec +3440000) */
    { 1643, 3264, 1366,  20,  51,  49,  25, 1280,  537, 320, 271 },   /* 3.3K 2.39 (W 1280, V x1.96, konec +3102080) */
    { 1643, 3264, 1388,  20,  51,  47,  24, 1280,  544, 320, 268 },   /* 3.3K 2.35 (W 1280, V x1.96, konec +3117440) */
    { 1643, 3072, 1728,   5,  12,  25,  12, 1280,  720, 320, 180 },   /* 3K 16:9 (W 1280, V x2.08, konec +3455360) */
    { 1643, 3072, 1286,   5,  12,  25,  12, 1280,  537, 320, 271 },   /* 3K 2.39 (W 1280, V x2.08, konec +3102080) */
    { 1643, 3072, 1308,   5,  12,  48,  23, 1280,  546, 320, 267 },   /* 3K 2.35 (W 1280, V x2.09, konec +3121280) */
    { 1643, 2880, 1620,   4,   9,  20,   9, 1280,  724, 320, 178 },   /* 2.8K 16:9 (W 1280, V x2.22, konec +3463040) */
    { 1643, 2880, 1206,   4,   9,  20,   9, 1280,  537, 320, 271 },   /* 2.8K 2.39 (W 1280, V x2.22, konec +3102080) */
    { 1643, 2880, 1226,   4,   9,  20,   9, 1280,  546, 320, 267 },   /* 2.8K 2.35 (W 1280, V x2.22, konec +3121280) */
    { 1643, 2560, 1440, 214, 427,   5,   2, 1280,  725, 320, 177 },   /* 2.5K 16:9 (W 1280, V x2.50, konec +3463040) */
    { 1643, 2560, 1072, 214, 427,   5,   2, 1280,  540, 320, 270 },   /* 2.5K 2.39 (W 1280, V x2.50, konec +3109760) */
    { 1643, 2560, 1090, 214, 427, 138,  55, 1280,  546, 320, 267 },   /* 2.5K 2.35 (W 1280, V x2.51, konec +3121280) */
    { 1643, 1920, 1080,   9,  16,  45,  16, 1080,  613, 420, 233 },   /* 2K 16:9 Full (V 45/16 strop, V x2.81, konec +3247800) */
    { 1643, 1920, 1280,   9,  16,  45,  16, 1080,  720, 420, 180 },   /* 2K 3:2 (V 45/16 strop, V x2.81, konec +3455160) */
    { 1641, 1920, 1080,  27,  32,  27,  32, 1620,  911, 150,  84 },   /* 2K 16:9 1:1 (V<=1 (1620), V x0.84, konec +3820500) */
    { 1803, 3520, 1472,   4,  11,  16,   9, 1280,  526, 320, 277 },   /* 3.5K 2.39 Full (W 1280, V x1.78, konec +3082880) */
    { 1803, 3520, 1498,   4,  11,  16,   9, 1280,  533, 320, 273 },   /* 3.5K 2.35 Full (W 1280, V x1.78, konec +3094400) */
    { 1639, 3264, 1366,  20,  51,  32,  27, 1280,  540, 320, 270 },   /* 3.3K 2.39 Full(old) O4 (W 1280, V x1.19, konec +3109760) */
    { 1799, 3520, 1472,   4,  11,  37,  34, 1280,  533, 320, 273 },   /* 3.5K 2.39 Full(old) (W 1280, V x1.09, konec +3094400) */
    /* X5HC Half (08.11., /ml_5d/analysis_x5hc_half/x5hc_half_emu.py — postup x5hc_emu.py, vstup x5rc HALF5b): 1 blok bez kopie ⇒ jen X5HC (W <= 1280) — generovano, needitovat rucne */
    { 1637, 3264, 1836,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3.3K 16:9 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 3264, 1366,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3.3K 2.39 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 3264, 1388,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3.3K 2.35 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 3072, 1728,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3K 16:9 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 3072, 1286,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3K 2.39 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 3072, 1308,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 3K 2.35 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 2880, 1620,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 2.8K 16:9 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 2880, 1206,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 2.8K 2.39 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 2880, 1226,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 2.8K 2.35 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 2560, 1440,  20,  31,  60,  31, 1280,  743, 320, 168 },   /* 2.5K 16:9 Half (W 1280, V x1.94, konec +3497600) */
    { 1637, 2560, 1072,  20,  31,  29,  15, 1280,  688, 320, 196 },   /* 2.5K 2.39 Half (W 1280, V x1.93, konec +3393920) */
    { 1637, 2560, 1090,  20,  31,  60,  31, 1280,  700, 320, 190 },   /* 2.5K 2.35 Half (W 1280, V x1.94, konec +3416960) */
};
static inline uint32_t x5h_endxy(const x5h_t *xh, uint32_t x, uint32_t y) { return (y + (uint32_t)xh->H - 1u) * 3840u + 2u * (x + xh->W); }   /* konec EDMAC0 − buffer [E] */
#define X5H_N ((int)(sizeof(x5h_tab) / sizeof(x5h_tab[0])))
/* X5HZ (FX517–519, memory research_2026_11_06_x5h_zoom/SYNTEZA.md; user 06.11. „zvetsovat hned“): platno HDMI 1620 px. FX518 [M]: V filtr inst2 jen do sl. 1280
 * (i zmenseni) ⇒ V stupen 1:1 a svisle zvetseni p → q opakovanim radku v kopii x5cp (lvfix.c x5z_copy). te2 (5,0): orez y0'/H (ch' = nasobek p), cteni y0' + H, LCD V
 * frakce ⇒ vystup LCD out. Ozbroji se jen po Z-testu EDMAC (x5z_ztest) a jen pro sady v tabulce, jinak X5HC (1280). Za REC / v bezicim rezimu se stav nemeni.
 * Tabulka generovana /ml_5d/analysis_x5hz/x5hz2_emu.py [E 17/17: 0 assertu, V bypass 0x80000000, LCD out, okno uvnitr, kapacita] + x5hz2_edmac_sim.py [R7 17/17] — needitovat rucne.
 * FX522: + K9 1649 (3.3K 16:9 Full) — na HDMI dosud K5 (crop_rec) ⇒ REC s nahledem nevesel (FX330/FX521 [M]: RD 11–16 ms, komprese 1 s, ASSERT). */
typedef struct { x5h_t g; uint16_t p, q, rows, y0, ch, la, lb, out; } x5z_t;   /* g = 1. clen (x5h_find_z vraci &g); H = g.H = ch·q/p */
static const x5z_t x5z_tab[] = {
    /* { set, rec w, h, inst2 hn, hd, vn, vd, W, H, x, y }, p, q, cteni r. (y0' + H), y0', ch', LCD V n, d, LCD out */
    { { 1649, 3264, 1836,  68, 137,   1,   1, 1620,  900, 150,  90 }, 2,  9,  900,   0, 200,  15,  34, 397 },   /* 3.3K 16:9 Full K9: brana 03830CA8 konec +3801300, chyba 0.8 %, kopie 6.23 MB */
    { { 1643, 3264, 1836,  68, 137,   1,   1, 1620,  910, 150,  85 }, 2,  5,  910,   0, 364,  15,  34, 401 },   /* 3.3K 16:9 K5: brana 038D0CA8 konec +3820500, chyba 0.9 %, kopie 6.80 MB */
    { { 1643, 3264, 1366,  68, 137,   1,   1, 1620,  685, 150, 197 }, 2,  5,  730,  45, 274,  15,  34, 302 },   /* 3.3K 2.39: brana 02AC0CA8 konec +3386580, chyba 0.8 %, kopie 5.12 MB */
    { { 1643, 3264, 1388,  68, 137,   1,   1, 1620,  695, 150, 192 }, 2,  5,  738,  43, 278,  15,  34, 306 },   /* 3.3K 2.35: brana 02B60CA8 konec +3405780, chyba 0.9 %, kopie 5.19 MB */
    { { 1643, 3072, 1728,  48,  91,   1,   1, 1620,  920, 150,  80 }, 3,  8,  929,   9, 345,  11,  25, 404 },   /* 3K 16:9: brana 03970CA8 konec +3839700, chyba 1.3 %, kopie 6.80 MB */
    { { 1643, 3072, 1286,  48,  91,   1,   1, 1620,  688, 150, 196 }, 3,  8,  741,  53, 258,  11,  25, 302 },   /* 3K 2.39: brana 02AF0CA8 konec +3394260, chyba 1.3 %, kopie 5.09 MB */
    { { 1643, 3072, 1308,  48,  91,   1,   1, 1620,  696, 150, 192 }, 3,  8,  747,  51, 261,  18,  41, 305 },   /* 3K 2.35: brana 02B70CA8 konec +3409620, chyba 1.1 %, kopie 5.15 MB */
    { { 1643, 2880, 1620,   9,  16,   1,   1, 1620,  910, 150,  85 }, 5, 14,  930,  20, 325,  25,  56, 406 },   /* 2.8K 16:9: brana 038D0CA8 konec +3820500, chyba 0.3 %, kopie 6.68 MB */
    { { 1643, 2880, 1206,   9,  16,   1,   1, 1620,  672, 150, 204 }, 5, 14,  734,  62, 240,  25,  56, 300 },   /* 2.8K 2.39: brana 029F0CA8 konec +3363540, chyba 0.3 %, kopie 4.93 MB */
    { { 1643, 2880, 1226,   9,  16,   1,   1, 1620,  686, 150, 197 }, 5, 14,  745,  59, 245,  25,  56, 306 },   /* 2.8K 2.35: brana 02AD0CA8 konec +3390420, chyba 0.3 %, kopie 5.03 MB */
    { { 1643, 2560, 1440,  26,  41,   1,   1, 1620,  928, 150,  76 }, 5, 16,  966,  38, 290,  11,  25, 408 },   /* 2.5K 16:9: brana 039F0CA8 konec +3855060, chyba 1.1 %, kopie 6.68 MB */
    { { 1643, 2560, 1072,  26,  41,   1,   1, 1620,  688, 150, 196 }, 5, 16,  763,  75, 215,  11,  25, 302 },   /* 2.5K 2.39: brana 02AF0CA8 konec +3394260, chyba 1.1 %, kopie 4.95 MB */
    { { 1643, 2560, 1090,  26,  41,   1,   1, 1620,  688, 150, 196 }, 5, 16,  762,  74, 215,  11,  25, 302 },   /* 2.5K 2.35: brana 02AF0CA8 konec +3394260, chyba 1.0 %, kopie 4.95 MB */
    { { 1643, 1920, 1080,  27,  32,   1,   1, 1620,  918, 150,  81 }, 4, 17,  993,  75, 216,  15,  34, 405 },   /* 2K 16:9 Full: brana 03950CA8 konec +3835860, chyba 0.9 %, kopie 6.39 MB */
    { { 1643, 1920, 1280,  27,  32,   1,   1, 1620, 1050, 150,  15 }, 6, 25, 1106,  56, 252,   9,  20, 472 },   /* 2K 3:2: brana 04190CA8 konec +4089300, chyba 1.2 %, kopie 7.32 MB */
    { { 1803, 3520, 1472,  29,  63,   1,   1, 1620,  666, 150, 207 }, 4,  9,  685,  19, 296,   4,   9, 296 },   /* 3.5K 2.39 Full: brana 02990CA8 konec +3352020, chyba 0.0 %, kopie 5.56 MB */
    { { 1803, 3520, 1498,  29,  63,   1,   1, 1620,  675, 150, 202 }, 4,  9,  692,  17, 300,   4,   9, 300 },   /* 3.5K 2.35 Full: brana 02A20CA8 konec +3367380, chyba 0.0 %, kopie 5.64 MB */
};
#define X5Z_N ((int)(sizeof(x5z_tab) / sizeof(x5z_tab[0])))
static int x5hz_on = 1;   /* paka lvdbg „1x1 HDMI zoom“ (FX517 test: vychozi ZAP; bez Z-testu OK se neozbroji) */
static volatile uint32_t x5z_zok = 0, x5z_zres = 0, x5z_zt = 0, x5z_act = 0, x5z_zbad[3];   /* Z-test: 0 nebezel, 1 = OK, 3 = selhal ⇒ X5HC; act = te2 se zoomem */
static volatile uint32_t x5z_zml = 0;   /* PH5: Z-test i na ML kanalech 0x19/0x11 (kopie za prehravani 1x1 = pml): 0 nebezel, 1 OK, 3 selhal (vyuziva 05: prehravac pak X5HC) */
/* PH5 (07.11., memory research_2026_11_07_player_hdmi/PREHRAVAC.md): prehravac 1x1 na HDMI kopiruje pres ML kanaly 0x19/0x11 (pml) — zoom tam nikdy nebezel.
 * Paka x5hz_pl (lvdbg „1x1 HDMI zoom player“): 0 = sady prehravace (crop_rec prepis 4) bez zoomu = X5HC 1280 (kopie R = cesta overena na LCD [M 36 sezeni]);
 * 1 = zoom i v prehravaci, jen kdyz Z-test ML kanalu (02) prosel (x5z_zml 1). Plati pri zapisu te2 pred restartem LV (prepnuti prehravacem = vzdy restart);
 * prehrani ve STEJNE sade jako zivy nahled restart nema ⇒ zoom zivého nahledu zustane (hold). */
static int x5hz_pl = 1;
extern int __attribute__((weak)) crop_mood_play_now(void);   /* crop_rec PH5: 4 = prepis prehravace 1x1 */
static volatile uint32_t x5z_plb = 0, x5z_plbn = 0;   /* PH5: posledni vyber te2 pro prehravac zoom zablokoval / pocet takovych zapisu te2 */
static inline int x5z_plblk(void) { return &crop_mood_play_now && crop_mood_play_now() == 4 && (!x5hz_pl || x5z_zml != 1u); }
/* FX518: geometrie kopie se prepne az na hranici restartu (a1 nebezi — cm_a1_off pred kazdym re-initem crop_rec), ne pri zapisu te2 (EEKO te2 cte jen cmd2 = init cesty);
 * kopie navic ztroji jen pri brane C0F04010 = platno sady (lvfix.c x5cp_task, x5z_gate). FX517 [M]: zapis te2 bez restartu ⇒ EEKO 70 s se starym platnem. */
static volatile uint32_t x5z_pend = 0, x5z_pp = 0, x5z_pq = 0, x5z_py0 = 0, x5z_pch = 0, x5z_pgate = 0, x5z_apn = 0, x5z_hold = 0;
static int x5h_cv = 0, x5h_hdmi = 1;   /* paky (int kvuli menu lvdbg); FX514 (user 06.11.: „rovnou to zapni“): X5H na HDMI vychozi ZAP (pojistka ⇒ Centre) */
static int x5hc_pos = 1;   /* X5HC paka (lvdbg „1x1 HDMI centre“): 1 = platno vystredit po brane (x5h_ptick), 0 = 150,0 (geometrie FX515) */
static volatile uint32_t x5h_wr = 0, x5h_wn = 0, x5h_trip = 0, x5h_set_t = 0, x5h_logq = 0, x5h_logn = 0, x5h_dump = 0, x5h_trip_dt = 0;   /* FX514: trip_dt = ms od vstupu do x5 */
volatile uint32_t lvfix_x5h = 0;   /* export (lvplay weak): 1 = paka HDMI, bez pojistky, HDMI 1080 overeno ⇒ prehravac 1x1 smi na HDMI */
static const x5h_t * __attribute__((noinline)) x5h_find_z(uint32_t set, uint32_t rec, uint32_t z)   /* z = 1 ⇒ nejdriv sady X5HZ (B2), jinak X5HC */
{
    if (!rec) return 0;
    if (z) for (int i = 0; i < X5Z_N; i++) if (x5z_tab[i].g.set == set && x5z_tab[i].g.w == (rec >> 16) && x5z_tab[i].g.h == (rec & 0xFFFFu)) return &x5z_tab[i].g;
    for (int i = 0; i < X5H_N; i++) if (x5h_tab[i].set == set && x5h_tab[i].w == (rec >> 16) && x5h_tab[i].h == (rec & 0xFFFFu)) return &x5h_tab[i];
    return 0;
}
static const x5z_t *x5z_of(const x5h_t *xh) { return (xh && xh >= &x5z_tab[0].g && xh <= &x5z_tab[X5Z_N - 1].g) ? (const x5z_t *)xh : 0; }
static int x5z_want(void) { return x5hz_on && x5z_zok == 1u && lvfix_out_lcd() != 1 && r5cp_lk && !x5z_plblk(); }   /* HDMI + Z-test OK + vlastni kanaly; PH5: prehravac jen s pakou a ML Z-testem */
static const x5h_t * __attribute__((noinline)) x5h_find(uint32_t set, uint32_t rec) { return x5h_find_z(set, rec, x5t_w ? x5z_act : (uint32_t)x5z_want()); }   /* geometrie platna AKTIVNIHO zapisu te2 */
static int x5h_hdmi_ver(void)   /* HDMI 1080 overeno: HPD HDMI 1, AV 0, cesta Evf 3, posledni potvrzeny radek te2 = x1 (1,0) nebo x5 (5,0) (ne INFO / zrcadleni) */
{
    if (hdmi_code < 5 || MEM(HP_HPD_HDMI) != 1u || MEM(HP_HPD_AV) != 0u || hp_pdm() != 3u) return 0;
    const uint32_t mi = hp_mi, i = (mi >> 16) & 0xFFu;
    return mi != 0xFFFFFFFFu && (mi & 0xFFFFu) == 0u && (mi >> 24) == 3u && (i == TE2_LCD_I || i == 5u);
}
int lvfix_x5h_ok(uint32_t set, uint32_t rec) { return x5h_hdmi && !x5h_trip && x5h_hdmi_ver() && x5h_find(set, rec) != 0; }   /* export (crop_rec weak): sada smi na HDMI */
static int x5h_cfg(char *b, int n)   /* X5HC: efektivni konfigurace do KONFIG (pravidlo 13) */
{
    const x5h_t *a = x5h_find(1643u, (3264u << 16) | 1836u), *c = x5h_find(1643u, (1920u << 16) | 1080u), *d = x5h_find(1641u, (1920u << 16) | 1080u), *e = x5h_find(1803u, (3520u << 16) | 1472u),
                  *f = x5h_find(1637u, (3264u << 16) | 1836u);   /* HXH1 */
    const int n0 = snprintf(b, (size_t)n, " | X5HC paka %d cv %d sad %d V radek max 1280 stred %d: 16:9 %dx%d@%d,%d 3.5K %dx%d@%d,%d 2KF %dx%d@%d,%d 2K11 %dx%d@%d,%d Half %dx%d@%d,%d vypis A/B v a1",
                    x5h_hdmi, x5h_cv, X5H_N, x5hc_pos, a ? a->W : 0, a ? a->H : 0, a ? a->x : 0, a ? a->y : 0, e ? e->W : 0, e ? e->H : 0, e ? e->x : 0, e ? e->y : 0,
                    c ? c->W : 0, c ? c->H : 0, c ? c->x : 0, c ? c->y : 0, d ? d->W : 0, d ? d->H : 0, d ? d->x : 0, d ? d->y : 0, f ? f->W : 0, f ? f->H : 0, f ? f->x : 0, f ? f->y : 0);   /* HXH1: + Half 3.3K 16:9 */
    if (n0 >= n - 1) return n0;
    return n0 + snprintf(b + n0, (size_t)(n - n0), " | X5HZ paka %d sad %d V 1:1 Z-test %d res %x %d us akt %d %d->%d | PH5 prehravac zoom paka %d zml %d blok %d (%d)", x5hz_on, X5Z_N, (int)x5z_zok, (unsigned)x5z_zres, (int)x5z_zt, (int)x5z_act, (int)x5z_p, (int)x5z_q,
                         x5hz_pl, (int)x5z_zml, (int)x5z_plb, (int)x5z_plbn);
}
static void x5_te2_tick(void)
{
    uint32_t want = x5t_w, wrec = x5t_rec;
    if (!RECORDING) want = (&crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5) && &crop_x5_w_req && x5w_find((uint32_t)crop_x5_w_req)
                            && (lvfix_out_lcd() == 1 || lvfix_x5h_ok((uint32_t)crop_x5_w_req, &crop_x5_rec_req ? (uint32_t)crop_x5_rec_req : 0u))) ? (uint32_t)crop_x5_w_req : 0u;   /* CZ1: + 3.5K (sada 1795); HP1: jen na overenem LCD (jinak radky nativ = Centre); X5H: + overene HDMI 1080 se sadou X5H */
    if (!RECORDING) wrec = (want && &crop_x5_rec_req) ? (uint32_t)crop_x5_rec_req : 0u;   /* FX193: geometrie zaznamu (te2 orez) */
    /* X5HZ (FX518/520): samotna zmena zoomu (sada i zaznam stejne) v uz bezicim rezimu ⇒ az pri dalsi zmene sady / zaznamu (ta restart LV prinese); dokud EEKO
     * aktivni te2 neprevzalo (brana ≠ jeho platno, a1 nebezi — napr. start LV v Centre) nebo mimo LV smi hned (dalsi init cesty cte nove te2). Za REC nikdy. */
    const x5h_t *cur = (x5t_w && x5t_rec) ? x5h_find(x5t_w, x5t_rec) : 0;   /* FX520: geometrie aktivniho te2 — drzet jen kdyz ho EEKO uz prevzalo (brana = jeho platno) */
    const uint32_t adopted = (cur && (uint32_t)shamem_read(0xC0F04010u) == ((((uint32_t)cur->H - 1u) << 16) | (2u * cur->W))) ? 1u : 0u;
    const uint32_t hold = (RECORDING || (want == x5t_w && wrec == x5t_rec && x5t_w && lv && (a1a_st == A1A_ON || adopted))) ? 1u : 0u;
    if (hold && want && (uint32_t)x5z_want() != x5z_act) x5z_hold++;
    const x5h_t *xh = want ? x5h_find_z(want, wrec, hold ? x5z_act : (uint32_t)x5z_want()) : 0;
    uint32_t xw = (xh && (lvfix_out_lcd() != 1 || x5h_cv)) ? 1u : 0u;   /* X5H: na HDMI VZDY (lvfix_x5h_ok zarucil radek), na LCD jen paka kroku 1 */
    if (RECORDING) xw = x5h_wr;   /* za REC sada klipu beze zmeny */
    const x5rc_t *zq = want ? x5rc_find(want, wrec) : 0;
    const x5z_t *zz = (xw && lvfix_out_lcd() != 1) ? x5z_of(xh) : 0;   /* X5HZ: sada B2 (jen HDMI) */
    if (zz && (!zq || zz->y0 < zq->y0 || zz->y0 + zz->ch > zq->y0 + zq->ch || !zz->p || zz->ch % zz->p || (uint32_t)zz->ch * zz->q / zz->p != zz->g.H
               || zz->rows != zz->y0 + zz->g.H || !x5_o4(want))) { x5z_bad++; zz = 0; xh = x5h_find_z(want, wrec, 0u); }   /* nesoulad s x5rc ⇒ X5HC */
    if (!zz && x5z_of(xh)) xh = x5h_find_z(want, wrec, 0u);   /* LCD krok 1 se sadou B2 ⇒ X5HC */
    const uint32_t zw = zz ? 1u : 0u;
    if (want == x5t_w && wrec == x5t_rec && xw == x5h_wr && zw == x5z_act) return;
    if (x5t_w) {   /* navrat (okno histogramu vrati x5_hist_tick) */
        x5z_act = 0; x5z_pq = 0; x5z_pend = 1;   /* X5HZ: kopie dal podle posledniho initu cesty (brana), vypne se na hranici restartu (x5z_tick) */
        x5hb_H = 0;   /* X5H-B: hak develop jobu odzbrojit PRED obnovou te2 */
        for (uint32_t i = 0; i < x5t_n; i++) for (int k = 0; k < X5T_NO; k++) te2_w(x5t_rw[i] + x5t_off[k], x5t_sv[i][k]);
        x5t_n = 0; x5t_w = 0; x5t_rest++; x5h_wr = 0;   /* X5H: navrat vratil i pomery platna (+0x48..+0x54 v x5t_off) */
        x5t_out = 0; x5t_rec = 0;   /* FX193 */
        x5ta_restore();   /* X5T13: odchod z T-A (EEKO tabulku cte jen cmd2 = priprava cesty pres ssd hak ⇒ za behu neskodne) */
    }
    if (!want) return;
    for (uint32_t ii = 0; ii < 7u; ii++) {   /* R1: jen tabulka te2 (i < 7, j < 5); ii 7 = sousedni tabulka (shoda klice tam neni, eeko_main.bin) */
            const uint32_t jj = TE2_ZOOM_LCD_J;   /* HP1: jen sloupec LCD lupy; klic 1152/768 maji i HDMI/AV radky (5,1..3) — LCD platno v nich = zapis mimo buffer [E] */
            uint32_t rw = (TE2R_BASE + ii * 0x488u + jj * 0xE8u) | 0x40000000u;   /* necachovany alias (FX41) */
            if (MEM(rw) != 1152u || MEM(rw + 0x08u) != 768u || MEM(rw + 0x28u) != 1152u || MEM(rw + 0x2Cu) != 768u
                || MEM(rw + 0x38u) != 5u || MEM(rw + 0x3Cu) != 8u || MEM(rw + 0x40u) != 5u || MEM(rw + 0x44u) != 8u || x5t_n >= X5T_N) continue;
            for (int k = 0; k < X5T_NO; k++) x5t_sv[x5t_n][k] = MEM(rw + x5t_off[k]);
            { const x5w_t *ee = x5w_find(want); uint32_t sw = ee ? (ee->lw ? ee->lw : ee->sw) : want;   /* X5T7/X5T8: LCD cte cely radek X */
              te2_w(rw + 0x00u, sw); te2_w(rw + 0x04u, sw); te2_w(rw + 0x28u, sw);    /* vstup + orez sirka */
              if (ee && ee->cx) { te2_w(rw + 0x20u, ee->cx); te2_w(rw + 0x28u, sw - 2u * ee->cx); } }   /* HALF3: LCD orez sloupcu bez chromy (1637); +0x20 je v x5t_off ⇒ navrat do nativu ho obnovi */
            const x5w_t *e = x5w_find(want);   /* X5T2: H decim (0 ÷1, 1 ÷2, 3 ÷4) + frakce ⇒ 720; V totez meritko (V decim jen kdyz sirka po H decim ≤ 1024) */
            te2_w(rw + 0x30u, e->hd); te2_w(rw + 0x38u, e->hn); te2_w(rw + 0x3Cu, e->hdn);
            te2_w(rw + 0x34u, e->vd); te2_w(rw + 0x40u, e->vn); te2_w(rw + 0x44u, e->vdn);
            te2_w(rw + 0x48u, e->i2n); te2_w(rw + 0x4Cu, e->i2d); te2_w(rw + 0x50u, e->i2n); te2_w(rw + 0x54u, e->i2d);   /* platno ≤ 1920x1080 */
            if (xw) { te2_w(rw + 0x48u, xh->hn); te2_w(rw + 0x4Cu, xh->hd); te2_w(rw + 0x50u, xh->vn); te2_w(rw + 0x54u, xh->vd); }   /* X5H-A/X5HC: platno W × H (H zmenseni ⇒ per-snimek poradi beze zmeny [E]); umisteni az x5h_ptick */
            if (e->l1b) { te2_w(rw + 0x08u, 376u); te2_w(rw + 0x0Cu, 376u); te2_w(rw + 0x2Cu, 376u); }   /* X5L1g (FX133: LCD cetlo 768 r. z vystupu 376 r. ⇒ dole cizi pamet): V vstup = vystup L1 */
            if (e->h) { uint32_t v = (e->at == 2u) ? (uint32_t)o4p_of(want)->h : e->h - 16u;   /* CZ3: O4 blok sady volby (1639 608 / 1799 576) */ te2_w(rw + 0x08u, v); te2_w(rw + 0x0Cu, v); te2_w(rw + 0x2Cu, v); x5hh_te2++; }
            {   const x5rc_t *q = x5rc_find(want, wrec);   /* FX193: orez na zaznam (vstup +0x00/+0x08 beze zmeny = cely vystup developu) */
                if (q) { te2_w(rw + 0x20u, q->x0); te2_w(rw + 0x24u, q->y0); te2_w(rw + 0x28u, q->cw); te2_w(rw + 0x2Cu, q->ch);
                         te2_w(rw + 0x30u, q->hd); te2_w(rw + 0x38u, q->hn); te2_w(rw + 0x3Cu, q->hdn); te2_w(rw + 0x34u, q->vd); te2_w(rw + 0x40u, q->vn); te2_w(rw + 0x44u, q->vdn); } }
            if (K5_LCD(want) && k5_lcdv && MEM(rw + 0x34u) == 9u) {   /* FX311: + K9 */   /* FX237 K5 zaloha: 1 = stejne meritko bez kodu 9 (frakce ×2·vn/vdn = zvetseni), 2/3 = bez V skalovani (FX239 vychozi 3) */
                uint32_t vn = 0, vd = 0;
                if (k5_lcdv == 1u) { te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, 2u * MEM(rw + 0x40u)); }
                else if (k5_lcdv == 4u && k5_vfrac(MEM(rw + 0x28u), o4p_of(want)->st, &vn, &vd)) { te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, vn); te2_w(rw + 0x44u, vd); k5_vup_n++; k5_vup_nd = vn << 16 | vd; }   /* FX264 */
                else { te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, 1u); te2_w(rw + 0x44u, 1u); }
                k5_lcdv_n++; }   /* FX185 O4: LCD cte jen horni blok (608 r.) — odpojeno od vysky developu 1264 [M FX133 + E cmd2/LCD] */   /* FX161: V vstup = vystup developu (emu_lcd: 720×405 / 720×394) */
            if (zz) { te2_w(rw + 0x24u, zz->y0); te2_w(rw + 0x08u, zz->rows); te2_w(rw + 0x0Cu, zz->rows); te2_w(rw + 0x2Cu, zz->g.H);   /* X5HZ: orez y0'/H, cteni y0' + H */
                      te2_w(rw + 0x34u, 0u); te2_w(rw + 0x40u, zz->la); te2_w(rw + 0x44u, zz->lb); }   /* LCD V frakce ⇒ LCD out [E]; inst2 = xh (zz->g, V 1/1) vyse */
            x5t_rw[x5t_n++] = rw;
        }
    if (!x5t_n) return;
    {   const x5rc_t *q = x5rc_find(want, wrec); const x5w_t *e0 = x5w_find(want);   /* FX193 */
        if (wrec && !q) x5rc_miss++; else if (q) x5rc_n++;
        x5t_out = q ? q->out : e0 ? e0->out : 0u;
        if (K5_LCD(want) && k5_lcdv >= 2u) { uint32_t vn = 0, vd = 0; const uint32_t ch = q ? q->ch : (uint32_t)o4p_of(want)->h, cw = q ? q->cw : 3264u;   /* FX311: + K9 */
            x5t_out = (k5_lcdv == 4u && k5_vfrac(cw, o4p_of(want)->st, &vn, &vd)) ? ch * vn / vd : ch; } }   /* FX239: V 1:1 ⇒ LCD vyska = orez; FX264: V zvetseni ⇒ floor(ch·n/d) [E emu_vup] */   /* FX239: V 1:1 ⇒ LCD vyska = orez (pruhy a okno histogramu) */
    x5t_w = want; x5t_rec = wrec; x5t_set++;
    x5z_act = zw;   /* X5HZ: geometrie platna te2 (x5h_find, umisteni, okno histogramu); kopie az na hranici restartu (x5z_tick) */
    x5z_plb = (xw && lvfix_out_lcd() != 1 && x5z_plblk()) ? 1u : 0u; if (x5z_plb) x5z_plbn++;   /* PH5 */
    if (zz) { x5z_py0 = zz->y0; x5z_pch = zz->ch; x5z_pp = zz->p; x5z_pgate = (((uint32_t)xh->H - 1u) << 16) | (2u * xh->W); x5z_pq = zz->q; x5t_out = zz->out; } else x5z_pq = 0;   /* x5t_out: LCD radky z ch' */
    x5z_pend = 1;
    x5h_set++;   /* okno histogramu nastavi x5_hist_tick (hned i kazdy dalsi tik) */
    x5h_wr = xw; if (xw) { x5h_wn++; x5h_set_t = (uint32_t)get_ms_clock() | 1u; } x5h_logq = 1;   /* X5H */
    if (xw && xh && lvfix_out_lcd() != 1 && x5t_out) { x5hb_W = xh->W; x5hb_y1 = x5t_out - 1u; x5hb_H = xh->H; }   /* X5H-B: jen HDMI; H naposled = ozbrojeni */
    else x5hb_H = 0;
}
/* X5HC umisteni platna (rl_task po x5_te2_tick, 10×/s): te2 (5,0) +0xE0/+0xDC = stred (x5h_tab) AZ KDYZ EEKO bezi s platnem X5HC — brana C0F04010 = (H−1)<<16 | 2W
 * z posledniho cmd2 [E] — R3 invariant (jako h2y_tick HV3 [M FX490–498]): stare platno v letu (nativ 1620×1080, X5T1 az 1920 siroke) + novy x/y by psalo za radek / za buffer.
 * Navrat y 0 / x 150 = prvni pole x5t_off (restore v x5_te2_tick PRED pomery). Zapis z ticku smi (pravidlo 9): 1 slovo = atomicky, EEKO ho cte pri startu snimku a brana
 * zarucuje, ze kazda kombinace (stare/nove x, y) s bezicim platnem lezi v ramci 1920×1080. Paka x5hc_pos 0 = 150,0 (geometrie FX515). Po vypinaci nic (pravidlo 1). */
static volatile uint32_t x5hp_n = 0, x5hp_wait = 0, x5hp_back = 0;
static void x5h_ptick(void)
{
    if (fx_pwr_ev || !x5h_wr || !x5t_n) return;
    const x5h_t *xh = x5h_find(x5t_w, x5t_rec);
    if (!xh) return;
    const uint32_t rw = x5t_rw[0], tx = x5hc_pos ? xh->x : 150u, ty = x5hc_pos ? xh->y : 0u;
    if (MEM(rw + 0xDCu) == tx && MEM(rw + 0xE0u) == ty) return;
    if (tx == 150u && ty == 0u) { te2_w(rw + 0xE0u, 0u); te2_w(rw + 0xDCu, 150u); x5hp_back++; return; }   /* jako navrat: vzdy v ramci */
    if ((uint32_t)shamem_read(0xC0F04010u) != ((((uint32_t)xh->H - 1u) << 16) | (2u * xh->W)) || tx + xh->W > 1920u || ty + xh->H > 1080u) { x5hp_wait++; return; }
    te2_w(rw + 0xE0u, ty); te2_w(rw + 0xDCu, tx); x5hp_n++;
}
/* X5HZ Z-test (B §5 P1, FX519): tentyz kod jako snimek (x5z_copy_buf, 5 prenosu) na vzoru v fio_malloc bufferu, vlastni kanaly 0x1D/0x21 pod zamkem r5cp_lk, pak CPU kontrola
 * kazdeho slova vystupu proti mape nejblizsiho souseda. Vzory: 2 → 5 (3.3K, W 3264 / P 6528, ch 4 = 2 periody) a 4 → 9 (3.5K, 3584 / 7168, ch 4). FX517/518 [M]: prenosy
 * s opakovanym ctenim i zapornym offsetem OK. 1× za zapnuti, rl_task (m0_tick): HDMI, LV bezi mimo REC/prehravac/menu, hned po startu LV; po vypinaci nic (pravidlo 1).
 * Hotovy test za bezicim rezimem zoom neozbroji hned (hold v x5_te2_tick) — az pri dalsi zmene sady / zaznamu. Bez fio_malloc / zamku ⇒ zok 3 (X5HC).
 * PH5 (07.11., memory research_2026_11_07_player_hdmi/PREHRAVAC.md): 3. vzor 2 → 5 na ML kanalech 0x19 → 0x11 pod edmac_memcpy_res_lock = presne cesta kopie za prehravani 1x1
 * (pa_cpml, x5cp_task pml) — vzory s opakovanym ctenim / zapornym off1 na techto kanalech dosud nikdy nebezely [K]. Vysledek jen x5z_zml (zok = vlastni kanaly beze zmeny).
 * Ne v sezeni prehravace (ps.on): dekoder drzi WR 0x21 = R5_WCH (FX273 [K]). */
static void x5h_put(const char *b);   /* radek do BOOTFIX (definice u x5h_tick) */
static void r5cp_lock_get(void)   /* FX232 zamek kanalu 0x21/0x1D + spojeni 6; FX520: vytvori ho i Z-test (FX519 [M]: zamek az se startem O4 ⇒ Z-test az po 1. zapisu te2) */
{
    if (!r5cp_lk) { uint32_t ids[4] = { 0x00000000u + edmac_channel_to_index(R5_WCH), 0x00010000u + edmac_channel_to_index(R5_RCH), 0x00020006u, 0x00030006u }; r5cp_lk = CreateResLockEntry(ids, 4); }
}
static void x5z_fill(uint32_t b, uint32_t nr, uint32_t P)
{
    for (uint32_t y = 0; y < nr; y++) { volatile uint32_t *v = (volatile uint32_t *)((b + y * P) | 0x40000000u); for (uint32_t i = 0; i < P / 4u; i++) v[i] = 0xA5000000u ^ (y << 12) ^ i; }
}
static uint32_t x5z_check(uint32_t b, uint32_t P, uint32_t W, uint32_t rb0, uint32_t y0, uint32_t ch, uint32_t p, uint32_t q)   /* pocet chybnych slov vystupu y0..y0+H−1 */
{
    const uint32_t cB = q / p, nA = q - p * cB, H = ch * q / p;
    uint32_t bad = 0;
    for (uint32_t t = 0; t < H; t++) {
        const uint32_t m = t / q, r = t % q, k = m * p + (r < nA * (cB + 1u) ? r / (cB + 1u) : nA + (r - nA * (cB + 1u)) / cB);   /* zdrojovy radek orezu (nejblizsi soused) */
        const volatile uint32_t *v = (const volatile uint32_t *)((b + (y0 + t) * P) | 0x40000000u);
        const uint32_t sl = y0 + k, sr = rb0 + y0 + k;
        for (uint32_t i = 0; i < W / 4u; i++) { bad += v[i] != (0xA5000000u ^ (sl << 12) ^ i); bad += v[W / 4u + i] != (0xA5000000u ^ (sr << 12) ^ i); }
    }
    return bad;
}
static void x5z_ztest(void)
{
    if (x5z_zok || !x5hz_on || fx_pwr_ev || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || lvfix_out_lcd() == 1
        || x5cp_busy || pa_x5 || ps.on) return;   /* PH5: + cele sezeni prehravace */
    r5cp_lock_get();
    if (!r5cp_lk) return;   /* FX518: hned po startu LV (pred 1. zapisem te2 sady); i za O4: zamek r5cp_lk serializuje s kopii snimku (< 1 ms) */
    uint32_t res = 0, tz = 0;
    for (uint32_t g = 0; g < 3u; g++) {   /* PH5: g 2 = vzor 2 → 5 na ML kanalech 0x19/0x11 */
        if (g == 2u && (!&edmac_memcpy_res_lock || !&edmac_memcpy_res_unlock)) { res |= 0x400u; break; }
        const uint32_t W = g == 1u ? 3584u : 3264u, P = 2u * W, p = g == 1u ? 4u : 2u, q = g == 1u ? 9u : 5u, Y0 = 2u, CH = 4u, RB0 = 6u;   /* R zdroj r. 8..11, vystup r. 2..2+H−1, presun L pod nej */
        const uint32_t NR = Y0 + CH * q / p + CH;   /* 16 / 15 radku (≤ 108 kB) */
        uint8_t *m = fio_malloc(NR * P + 64u);
        if (!m) { res |= g == 2u ? 0x800u : 0x100u; continue; }   /* PH5: chybejici pamet ML vzoru nemeni zok */
        const uint32_t b = ((uint32_t)m + 31u) & ~31u;
        x5z_fill(b, NR, P);
        if (g < 2u && (LockEngineResources(r5cp_lk) & 1u)) { res |= 0x200u; fio_free(m); break; }
        if (g == 2u) edmac_memcpy_res_lock();   /* PH5: zamek jako x5cp_task pml (0x19/0x11 + spojeni 6) */
        const uint32_t t0 = (uint32_t)get_us_clock();
        const int e = g < 2u ? x5z_copy_buf(R5_RCH, R5_WCH, b, W, P, RB0, Y0, CH, p, q) : x5z_copy_buf(0x19u, 0x11u, b, W, P, RB0, Y0, CH, p, q);
        tz += (uint32_t)get_us_clock() - t0;
        if (g < 2u) UnLockEngineResources(r5cp_lk); else edmac_memcpy_res_unlock();
        const uint32_t bad = e ? 0x10000u + (uint32_t)e : x5z_check(b, P, W, RB0, Y0, CH, p, q);
        x5z_zbad[g] = bad;
        if (bad) res |= 1u << g;
        fio_free(m);
    }
    x5z_zres = res; x5z_zt = tz;
    x5z_zok = (res & 0x303u) ? 3u : 1u;   /* PH5: zoom zivy jen podle vlastnich kanalu (beze zmeny chovani) */
    x5z_zml = (res & 0xC04u) ? 3u : 1u;
    static char zb[200];
    snprintf(zb, sizeof(zb), "t=%d X5HZ Z-test %s | zok %d res %x chybnych slov 2->5 %d 4->9 %d | PH5 ML 0x19/0x11 2->5 %d zml %d | %d us | paka %d\n", (int)get_ms_clock(),
             x5z_zok == 1u ? "OK (p->q, V 1:1)" : "SELHAL ⇒ X5HC 1280", (int)x5z_zok, (unsigned)res, (int)x5z_zbad[0], (int)x5z_zbad[1], (int)x5z_zbad[2], (int)x5z_zml, (int)tz, x5hz_on);
    x5h_put(zb);
}
static void x5z_tick(void)   /* rl_task (m0_tick): cekajici geometrii kopie prevzit, az a1 nebezi (re-init crop_rec vzdy pres cm_a1_off) nebo mimo LV */
{
    if (!x5z_pend || (lv && a1a_st == A1A_ON)) return;
    x5z_q = 0; x5z_y0 = x5z_py0; x5z_ch = x5z_pch; x5z_p = x5z_pp; x5z_H = x5z_pp ? x5z_pch * x5z_pq / x5z_pp : 0u; x5z_gate = x5z_pgate; x5z_q = x5z_pq;   /* q naposled = ozbrojeni */
    x5z_pend = 0; x5z_apn++;
}
static void x5t0_sed(uint32_t *regs)   /* sed_hook */
{
    if (!x5t0_on) return;
    uint32_t ch = regs[0];
    if (ch >= X5_SED_N) return;
    x5_sed_n[ch]++; x5_sed_a[ch] = regs[1]; x5_sed_fl[ch] = regs[3];
    uint32_t p = regs[2];
    if (p >= 0x1000u && p < 0x20000000u && !(p & 3u)) { x5_sed_p[ch] = p; for (int k = 0; k < 11; k++) x5_sed_w[ch][k] = MEM(p + 4u * (uint32_t)k); }
}
/* HFRR (29.10.2026, memory research_2026_10_29_hfrb/IMPLEMENTACE.md): PASIVNI recon pro 3x3 HFR v Canon 1080p (krok 2) — zadny zapis do HW ani RAM Canonu.
 * (a) M0 zaznam 3x3 x1 (6804 0x0528011B, ds 1) ma klic i soubor podle timer B ⇒ 23.976 / 25 / 40 (Frame rate FPS1) kazdy zvlast: M0_0528011B_B<6014>.TXT;
 * (b) slot SSDEV (develop deskriptor 0x1F0) zachyceny pri initu LV ve 3x3 x1 (crop_preset 0 nebo 14) + rozdil proti ROM k1 0xFF93FAA0 =
 *     premisa emulace cmd2 (analysis_hfrb/emu_x1_hfr.py: k1 nativ = M0 bitove, DEV 754–1082 bez assertu). Jen s debug kitem (Mode recorder M0), po vypinaci nic. */
#define HFRR_K1 0xFF93FAA0u   /* ROM slot k1 (x1 1080p), tools/emu ROM_SLOTS */
static uint32_t hfrr_ssd[124], hfrr_n = 0, hfrr_t = 0, hfrr_d = 0;
static inline int hfrr_x1(uint32_t r6) { return r6 == 0x0528011Bu && lv_dispsize == 1 && !x5_act(); }
static inline int m0_tb(uint32_t r6) { return hfrr_x1(r6) || (lv_dispsize == 1 && !x5_act() && video_mode_resolution == 1); }   /* FX508 R10: i Canon 720p (3x3 45..60p) klic + soubor podle timer B ⇒ polo-nastaveny rezim po bounce = vlastni M0_<6804>_B<6014> */
static void hfrr_ssd_hook(uint32_t *regs)   /* ssd_hook (init LV) — jen cteni */
{
    if (!M0_ON || !DBG(DBG_M0) || lvfix_on || lv_dispsize != 1 || x5_act() || !&crop_preset_index || (crop_preset_index != 0 && crop_preset_index != 14)) return;
    uint32_t h1, h2, h = ssd_handle(regs[4], &h1, &h2);
    if (!h) return;
    const uint32_t d = h + 8u;
    for (uint32_t k = 0; k < 124u; k++) hfrr_ssd[k] = MEM(d + 4u * k);
    hfrr_d = d; hfrr_n++; hfrr_t = (uint32_t)get_ms_clock();
}
static void m0_val(uint32_t a, uint8_t mem, uint32_t *v)
{
    *v = (mem || a < 0xC0000000u) ? MEM(a) : (uint32_t)shamem_read(a);
}
static void m0_write(uint32_t r6, uint32_t now)
{
    const m0_pred_t *pp = 0; for (unsigned i = 0; i < M0_NP; i++) if (m0_pred[i].r6804 == r6) pp = &m0_pred[i];
    char x5p[8] = ""; if (x5_act() >= 3270u) snprintf(x5p, sizeof(x5p), "P%d", (int)x5_ph());   /* X5T9: kazda faze dlazdic vlastni zaznam */
    char fn[48]; if (x5_act()) snprintf(fn, sizeof(fn), "ML/LOGS/M0_%08X_W%d%s%s%s%s.TXT", (unsigned)r6, (int)x5_act(), x5p, (&crop_x5_bb && crop_x5_bb) ? "B" : "", m0_sfx, lv_dispsize == 10 ? "_X10" : "");   /* FX171: x10 sady vlastni soubor (klic uz ds mel) */   /* X5L1s: m0_sfx „K1“ = po 2x kosi */   /* X5T1; X5T5 „B“ = Black_Bar */
    else if (m0_tb(r6)) snprintf(fn, sizeof(fn), "ML/LOGS/M0_%08X_B%X.TXT", (unsigned)r6, (unsigned)(shamem_read(0xC0F06014u) & 0xFFFFu));   /* HFRR: 3x3 x1 podle timer B */
    else snprintf(fn, sizeof(fn), lv_dispsize == 10 ? "ML/LOGS/M0_%08X_X10.TXT" : "ML/LOGS/M0_%08X.TXT", (unsigned)r6);   /* FX4: x10 = tentyz 6804 jako x5 */
    FILE *f = fio_create(fn); if (!f) return;
    static char b[8192]; int m = 0, ok = 0, bad = 0;
    m += snprintf(b + m, sizeof(b) - m, "M0 %s | 6804 %08x | %s | t=%d ms | ds %d | lvfix_on %d armed %d init_gate %d crop_preset %d\n",
                  LVFIX_BUILD, (unsigned)r6, pp ? pp->nm : "neznamy rezim (bez predikce)", (int)now, (int)lv_dispsize, (int)lvfix_on, (int)pset_armed, init_gate(),
                  &crop_preset_index ? crop_preset_index : -1);
    m += snprintf(b + m, sizeof(b) - m, "registr                    hodnota     predikce\n");
    for (unsigned k = 0; k < M0_NR; k++) {
        uint32_t v; m0_val(m0_regs[k].a, m0_regs[k].mem, &v);
        uint32_t pv = 0; int hp = 0;
        if (pp) for (int j = 0; pp->p[j][0]; j++) if (pp->p[j][0] == m0_regs[k].a) { pv = pp->p[j][1]; hp = 1; }
        int eq = hp && v == pv;
        if (hp) { if (eq) ok++; else bad++; }
        int nl = snprintf(b + m, sizeof(b) - m, "%s", m0_regs[k].nm); m += nl;   /* DryOS vsnprintf neumi %-26s (06.10.: tiskl „-26s“) */
        while (nl++ < 26 && m < (int)sizeof(b) - 1) b[m++] = ' ';
        m += snprintf(b + m, sizeof(b) - m, " %08x    %s%08x %s\n", (unsigned)v, hp ? "" : "--", hp ? (unsigned)pv : 0u, hp ? (eq ? "OK" : "!!") : "");
        if (m > (int)sizeof(b) - 200) { FIO_WriteFile(f, b, m); m = 0; }
    }
    /* predikce mimo seznam (RAM adresy jako 0x567E4 / 0x56934) */
    if (pp) for (int j = 0; pp->p[j][0]; j++) {
        int inl = 0; for (unsigned k = 0; k < M0_NR; k++) if (m0_regs[k].a == pp->p[j][0]) inl = 1;
        if (inl) continue;
        uint32_t v; m0_val(pp->p[j][0], 0, &v);
        int eq = v == pp->p[j][1]; if (eq) ok++; else bad++;
        m += snprintf(b + m, sizeof(b) - m, "%-26x %08x    %08x %s\n", (unsigned)pp->p[j][0], (unsigned)v, (unsigned)pp->p[j][1], eq ? "OK" : "!!");
    }
    /* okno histogramu (B1526) */
    {   uint32_t c = MEM(0x2D30Cu);
        if (c >= 0x1000u && c < 0x40000000u && !(c & 3u)) m += snprintf(b + m, sizeof(b) - m, "histogram ctx %x: x0 %d y0 %d w %d h %d\n", (unsigned)c,
            (int)MEM(c + 0xA0u), (int)MEM(c + 0xA4u), (int)MEM(c + 0xA8u), (int)MEM(c + 0xACu)); }
    /* te2 radky: x1 cd54, 720p d1dc, x5 dbd4 (+0x08..+0x64) */
    {   static const uint32_t te[3] = { 0x01E4CD54u, 0x01E4D1DCu, 0x01E4DBD4u }; static const char *const tn[3] = { "te2 x1 cd54", "te2 720p d1dc", "te2 x5 dbd4" };
        for (int t = 0; t < 3; t++) { m += snprintf(b + m, sizeof(b) - m, "%s:", tn[t]); for (uint32_t o = 0x08u; o <= 0x64u; o += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM((te[t] + o) | 0x40000000u)); m += snprintf(b + m, sizeof(b) - m, "\n"); } }   /* R1: necache alias (cachovany mohl ukazat starou kopii ARM) */
    /* zive kopie SSLT deskriptoru (0x567C8, 0x11C B) a master cfg (0x56910, 0x5C B) — R11 */
    m += snprintf(b + m, sizeof(b) - m, "SSLT S 567C8:"); for (uint32_t o = 0; o < 0x11Cu; o += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM(0x567C8u + o));
    m += snprintf(b + m, sizeof(b) - m, "\nmcfg 56910:"); for (uint32_t o = 0; o < 0x5Cu; o += 4u) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)MEM(0x56910u + o));
    m += snprintf(b + m, sizeof(b) - m, "\nSSLT hook (FIRE, jen lvfix_on): n %d", (int)ssl_n);
    for (uint32_t i = 0; i < ssl_n && i < SSL_N; i++) m += snprintf(b + m, sizeof(b) - m, " [t %d 6804 %x ds %d S %x +1C %d]", (int)ssl_t[i], (unsigned)ssl_68[i], (int)ssl_ds[i], (unsigned)ssl_src[i], (int)ssl_w[i][7]);
    m += snprintf(b + m, sizeof(b) - m, "\nPREDIKCE: %d OK, %d LISI (!!)\n", ok, bad);
    if (hfrr_x1(r6)) {   /* HFRR */
        FIO_WriteFile(f, b, m); m = 0;
        {   const int ab = &crop_mood_hfr ? crop_mood_hfr(2) : 0, h34 = &crop_mood_hfr ? crop_mood_hfr(3) : 0;
            m += snprintf(b + m, sizeof(b) - m, "HFRR crop_rec radek Frame rate (0 = nativ): A %d B %d HEAD3 %x HEAD4 %x | cil fps x1000 %d | fps z casovacu %d\n",
                          ab >> 16, ab & 0xFFFF, h34 >> 16, h34 & 0xFFFF, &crop_mood_hfr ? crop_mood_hfr(0) : -1, fps_get_current_x1000()); }
        int nd = 0; for (uint32_t k = 0; k < 124u; k++) if (hfrr_ssd[k] != MEM(HFRR_K1 + 4u * k)) nd++;
        m += snprintf(b + m, sizeof(b) - m, "HFRR x1 SSDEV slot n %d t %d d %x | lisi proti ROM k1 %x: %d slov (+off zivy/ROM):", (int)hfrr_n, (int)hfrr_t, (unsigned)hfrr_d, (unsigned)HFRR_K1, hfrr_n ? nd : -1);
        if (hfrr_n) for (uint32_t k = 0; k < 124u && m < (int)sizeof(b) - 300; k++) if (hfrr_ssd[k] != MEM(HFRR_K1 + 4u * k))
            m += snprintf(b + m, sizeof(b) - m, " +%x %x/%x", (unsigned)(4u * k), (unsigned)hfrr_ssd[k], (unsigned)MEM(HFRR_K1 + 4u * k));
        m += snprintf(b + m, sizeof(b) - m, "\nHFRR slot (+0x000..+0x1EC):");
        for (uint32_t i = 0; i < 124u; i++) m += snprintf(b + m, sizeof(b) - m, "%s %x", (i & 7u) ? "" : "\n ", (unsigned)hfrr_ssd[i]);
        m += snprintf(b + m, sizeof(b) - m, "\n");
    }
    if (x5t0_on) {   /* X5T0 */
        FIO_WriteFile(f, b, m); m = 0;
        m += snprintf(b + m, sizeof(b) - m, "X5T9 AW7 A %d B %d c7 %d tof %d %d wt %d | AWD vystupA L %d R %d vystupB L %d R %d | j0 mimo %d | dt AW7->AWD %d..%d us | ev",
            (int)x5_w7[0], (int)x5_w7[1], (int)x5_c7, (int)x5_tof[0], (int)x5_tof[1], (int)x5_wt, (int)x5_dq[0][0], (int)x5_dq[0][1], (int)x5_dq[1][0], (int)x5_dq[1][1],
            (int)x5_j0bad, (int)(x5_dtmin == 0xFFFFFFFFu ? -1 : (int)x5_dtmin), (int)x5_dtmax);
        m += snprintf(b + m, sizeof(b) - m, " | X5T11 kopie ok %d stara %d timeout %d skip %d fail %d trvani %d..%d (posl %d) us zamek posl %d max %d us fn %d",
            (int)x5cp_n, (int)x5cp_stale, (int)x5cp_to, (int)x5cp_skip, (int)x5cp_fail, (int)(x5cp_min == 0xFFFFFFFFu ? -1 : (int)x5cp_min), (int)x5cp_max, (int)x5cp_last, (int)x5cp_lk_last, (int)x5cp_lk_max,
            (&edmac_copy_rectangle_cbr_start && &edmac_memcpy_res_lock) ? 1 : 0);
        for (uint32_t q = (x5_evn > 32u ? x5_evn - 32u : 0u); q < x5_evn; q++) { uint8_t e = x5_ev[q & 31u];
            if (e & 0x80u) m += snprintf(b + m, sizeof(b) - m, " W%s%s", (e & 2u) ? "B" : "A", (e & 1u) ? "R" : "L");   /* %c v DryOS snprintf tiskne 1. argument (FX116) */
            else m += snprintf(b + m, sizeof(b) - m, " D%s%s%s", (e & 4u) ? "B" : "A", (e & 2u) ? "B" : "A", (e & 1u) ? "R" : "L"); }
        m += snprintf(b + m, sizeof(b) - m, "\n");
        m += snprintf(b + m, sizeof(b) - m, "X5T13 T-A tab5 %d/%d/%d/%d on %d set %d rest %d bad %d ulozeno %d/%d | X5T14 off1b %d\n"
            "X5T15 V0b inst %d uninst %d bad %d obj %x mat %x | joby %d done %d prava %d skip %d fail %d visi %d r %d | dtL %d..%d (posl %d) dtR %d..%d (posl %d) us\n"
            "X5T16 AB sslt %d cteni %d bad %d skip %d | zivy S B-A L0 %x L1 %x | 1-shot %d strazce %d osa %d\n", (int)MEM(X5TA_TAB), (int)MEM(X5TA_TAB + 4u), (int)MEM(X5TA_TAB + 8u), (int)MEM(X5TA_TAB + 12u),
            (int)x5ta_on, (int)x5ta_set, (int)x5ta_rest, (int)x5ta_bad, (int)x5ta_sv[0], (int)x5ta_sv[1], (int)x5_ssd_off1b,
            (int)x5d_inst, (int)x5d_uninst, (int)x5d_bad, (unsigned)x5d_obj, (unsigned)(x5d_obj ? MEM(x5d_obj + 0x10u) : 0u), (int)x5d_js, (int)x5d_n, (int)x5d_n2, (int)x5d_skip, (int)x5d_fail, (int)x5d_hang, (int)x5d_r,
            (int)(x5d_dlmin == 0xFFFFFFFFu ? -1 : (int)x5d_dlmin), (int)x5d_dlmax, (int)x5d_dl, (int)(x5d_drmin == 0xFFFFFFFFu ? -1 : (int)x5d_drmin), (int)x5d_drmax, (int)x5d_dr,
            (int)x5ab_sl, (int)x5ab_n, (int)x5ab_bad, (int)x5ab_skip, (unsigned)(MEM(0x567C8u + 0xA4u) - MEM(0x567C8u + 0x90u)), (unsigned)(MEM(0x567C8u + 0xA8u) - MEM(0x567C8u + 0x94u)),
            (int)x5d_shot, (int)x5d_resc, (int)x5d_tl_n);
        { uint32_t ty, cap, st = x5_stage(&ty), qn = x5_jobq(&cap);   /* X5L1c */
          m += snprintf(b + m, sizeof(b) - m, "X5L1c slot L1 sub %d live %d rb +40 %x +60 %x +13C %d +150 %d | stav %d (typ %d) fronta %d/%d | joby %d posun %d\n",
              (int)x5l1_sub, (int)x5l1_live, (unsigned)x5l1_rb[0], (unsigned)x5l1_rb[1], (int)x5l1_rb[2], (int)x5l1_rb[3], (int)st, (int)ty, (int)qn, (int)cap, (int)x5j_all, (int)x5l1_n); }
        if (x5d_tl_n) {   /* X5T16 osa 1-shot */
            m += snprintf(b + m, sizeof(b) - m, "X5T16 osa (dt us od 1. udalosti, udalost, hodnota):");
            for (uint32_t q = 0; q < x5d_tl_n && q < 48u; q++) m += snprintf(b + m, sizeof(b) - m, " %d/%d/%x", (int)(x5d_tl[q][0] - x5d_tl[0][0]), (int)x5d_tl[q][1], (unsigned)x5d_tl[q][2]);
            m += snprintf(b + m, sizeof(b) - m, "\nX5T16 EEKO 0x41E806F0 pred:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ek1[k]);
            m += snprintf(b + m, sizeof(b) - m, "\n  po kicku:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ek3[k]);
            m += snprintf(b + m, sizeof(b) - m, "\n  strazce:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ekw[k]);
            m += snprintf(b + m, sizeof(b) - m, "\n");
        }
        m += snprintf(b + m, sizeof(b) - m, "X5T8b fc %d okno subst %d AW prava %d leva %d faze %d | X5T7 job hak %d n %d prava %d leva %d vraceno %d j0 %x j6 %x h85 %x | X5T5 bb vol %d zapis %d znovu %d pred 38 %x 88 %x | X5T2 bars %d dev_mv %d | X5T1 req %d apl %d te2 %d act %d | sslt stin n %d (ign %d) | ssd sub %d miss %d pred150 %d | te2 radku %d set %d rest %d | hist set %d fix %d now %d,%d,%d,%d\n",
            (int)x5_fc, (int)x5_wsub, (int)x5_aw_r, (int)x5_aw_l, &crop_x5_phase ? crop_x5_phase : -1, x5j_ret, (int)x5j_n, (int)x5j_r, (int)x5j_l, (int)x5j_undo, (unsigned)x5j_j0, (unsigned)x5j_j6, (unsigned)x5j_h85,
            &crop_x5_bb ? crop_x5_bb : -1, (int)x5bb_n, (int)x5bb_re, (unsigned)x5bb_pre38, (unsigned)x5bb_pre88, (int)x5b_n, (int)x5_dev_mv, &crop_x5_w_req ? crop_x5_w_req : -1, &crop_x5_w ? crop_x5_w : -1, (int)x5t_w, (int)x5_act(), (int)x5_sl_n, (int)x5_sl_ign, (int)x5_ssd_sub, (int)x5_ssd_miss,
            (int)x5_ssd_pre150, (int)x5t_n, (int)x5t_set, (int)x5t_rest, (int)x5h_set, (int)x5h_fix,
            (int)MEM(MEM(0x2D30Cu) + 0xA0u), (int)MEM(MEM(0x2D30Cu) + 0xA4u), (int)MEM(MEM(0x2D30Cu) + 0xA8u), (int)MEM(MEM(0x2D30Cu) + 0xACu));
        x5_out1_hash(1);
        m += snprintf(b + m, sizeof(b) - m, "X5T2b OSA (t req apl te2 act 04A08 1A00C 11394 110C0 1192C hist_y1 dev_mv ssd sslt), n %d:\n", (int)x5r_n);
        for (uint32_t q = (x5r_n > X5R_N ? x5r_n - X5R_N : 0); q < x5r_n; q++) { const x5r_t *r = &x5r[q % X5R_N];
            m += snprintf(b + m, sizeof(b) - m, " %d %d %d %d %d %x %x %x %x %x %d %d %d %d\n", (int)r->t, (int)r->req, (int)r->apl, (int)r->te2, (int)r->act, (unsigned)r->a08,
                (unsigned)r->r1a, (unsigned)r->r94, (unsigned)r->r10c0, (unsigned)r->r1192c, (int)r->rhist, (int)r->dmv, (int)r->ssd, (int)r->sl);
            if (m > (int)sizeof(b) - 300) { FIO_WriteFile(f, b, m); m = 0; } }
        m += snprintf(b + m, sizeof(b) - m, "X5T1c OUT1 ocas 0x485F0000..0x4870B000 (16 bloku, 2 vzorky ~1 s, n %d) zmeneno:", (int)x5o_n);
        for (int bb = 0; bb < 16; bb++) m += snprintf(b + m, sizeof(b) - m, " %d", x5o_h[0][bb] != x5o_h[1][bb]);
        m += snprintf(b + m, sizeof(b) - m, " | h1 %x %x %x %x\n", (unsigned)x5o_h[1][0], (unsigned)x5o_h[1][1], (unsigned)x5o_h[1][8], (unsigned)x5o_h[1][15]);
        m += snprintf(b + m, sizeof(b) - m, "X5T0 SSDEV slot d %x n %d t %d (+0x000..+0x1EC):", (unsigned)x5_ssd_d, (int)x5_ssd_n, (int)x5_ssd_t);
        for (uint32_t i = 0; i < 124u; i++) m += snprintf(b + m, sizeof(b) - m, "%s %x", (i & 7u) ? "" : "\n ", (unsigned)x5_ssd[i]);
        m += snprintf(b + m, sizeof(b) - m, "\nX5T0 te2 dbd4 (+0x00..+0xFC):");
        for (uint32_t o = 0; o < 0x100u; o += 4u) m += snprintf(b + m, sizeof(b) - m, "%s %x", (o & 0x1Fu) ? "" : "\n ", (unsigned)MEM((0x01E4DBD4u + o) | 0x40000000u));   /* R1: necache alias */
        m += snprintf(b + m, sizeof(b) - m, "\nX5T0 SetEDmac (ch n adresa flags desk: off1a off1b off2a off2b off3 xa xb ya yb xn yn):\n");
        for (int c = 0; c < X5_SED_N; c++) {
            if (!x5_sed_n[c]) continue;
            m += snprintf(b + m, sizeof(b) - m, " ch %x n %d a %x fl %x p %x:", c, (int)x5_sed_n[c], (unsigned)x5_sed_a[c], (unsigned)x5_sed_fl[c], (unsigned)x5_sed_p[c]);
            for (int k = 0; k < 11; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5_sed_w[c][k]);
            m += snprintf(b + m, sizeof(b) - m, "\n");
            if (m > (int)sizeof(b) - 300) { FIO_WriteFile(f, b, m); m = 0; }
        }
    }
    FIO_WriteFile(f, b, m); FIO_CloseFile(f);
    /* X5D (11.10.2026): VYPIS OBRAZU pri siroke sade — develop OUT (= ML „HD buffer“, REG_EDMAC_WRITE_HD_ADDR 0xC0F04A08) W×768 UYVY a LCD buffer 720×480.
     * Otazka: je vyvolany obraz CELY a spravny (pak je chyba jen v LCD vetvi — radkova pamet orezu ~2048 px, FX108)? Bere se buffer, do ktereho se PRAVE NEPISE. */
    uint32_t w = x5_act();
    if (w && lv_dispsize != 10 && !(x5w_find(w) && x5w_find(w)->at)) {   /* FX172: a1T — M0 jen v zive fazi (stlaceny vyrez), 2× 4 MB zbytecne */   /* FX171: v x10 develop pise jinam (1152×768, 04A08) ⇒ vypis = stary obsah pameti (x10_pink SYNTEZA) — nezapisovat 2,5 MB zbytecne */
        const x5w_t *de = x5w_find(w); uint32_t sww = de ? (de->lw ? de->lw : de->sw) : w;
        uint32_t a08 = MEM(0xC0F04A08u) & 0x0FFFFFFFu, sz = sww * 2u * 768u, A, B;
        if (de && (de->sw == 3264u || de->tile)) { A = 0x0C580000u; B = 0x11680000u; } else { A = 0x0EE00000u; B = 0x14000000u; }   /* DEVA/DEVB (relokace = podminka pya_apply) / nativ sel 0xD A/B */
        uint32_t src = (a08 >= A && a08 < A + sz + 0x10000u) ? B : A;
        if (de && de->tile && de->tile < 12u) src = 0x0C582000u;   /* X5T7: spolecny buffer X = DEVA_BASE + 0x2000 (X5T15 V0b ma A/B) */
        char x5p[8] = ""; if (w >= 3270u) snprintf(x5p, sizeof(x5p), "P%d", (int)x5_ph());
        char fn2[48]; snprintf(fn2, sizeof(fn2), "ML/LOGS/X5DEV%d%s%s%s.YUV", (int)w, x5p, (&crop_x5_bb && crop_x5_bb) ? "B" : "", m0_sfx);
        FILE *g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)(src | 0x40000000u), sz); FIO_CloseFile(g); }
        if (de && ((de->tile >= 8u && de->tile <= 9u) || de->tile >= 12u)) {   /* X5T9 2buf: i buffer B (DEVB_BASE + 0x2000); X5T15 V0b: druhy z A/B */
            snprintf(fn2, sizeof(fn2), "ML/LOGS/X5DEV%d%sb.YUV", (int)w, x5p);
            uint32_t sb2 = (de->tile >= 12u) ? ((src == A) ? B : A) : 0x11682000u;
            g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)(sb2 | 0x40000000u), sz); FIO_CloseFile(g); }
        }
        struct vram_info *lv5 = get_yuv422_vram(); uint32_t lcd = lv5 ? (uint32_t)lv5->vram : 0u;   /* ML: aktualne zobrazovany LV buffer */
        snprintf(fn2, sizeof(fn2), "ML/LOGS/X5LCD%d%s.YUV", (int)w, m0_sfx);
        if (lcd >= 0x40000000u && lcd < 0x60000000u) { g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)lcd, 720u * 480u * 2u); FIO_CloseFile(g); } }
        /* X5L1d L1DUMP (research_2026_10_12_L1_uroven/SYNTEZA §2): PASIVNI dump pyramidy L0 (784 r.) a L1 (392 r.) × roztec 5888 B (A + B na +0xB80) z adres
         * posledni zpravy cmd3 (x5py_adr, pred posunem L1) ⇒ offline: cerna L1 vs L0 (H1 L1 tma ≈ 2048 / H2 ≤ 64). Jen rezimy s AB (3279, 3285–3287). */
        if (de && de->ab && x5py_n) {
            uint32_t a0 = x5py_adr[0] & 0x1FFFFFFFu, a1 = x5py_adr[2] & 0x1FFFFFFFu, s0 = 784u * 5888u, s1 = 392u * 5888u;
            snprintf(fn2, sizeof(fn2), "ML/LOGS/X5PYR%d%s.TXT", (int)w, m0_sfx);
            g = fio_create(fn2);
            if (g) { char h[256]; int hn = snprintf(h, sizeof(h), "X5L1d %s w %d | zprav %d | L0..L4 A/B %x %x %x %x %x %x %x %x %x %x | L0 784 r L1 392 r roztec 5888 B (B na +0xB80)\n",
                         LVFIX_BUILD, (int)w, (int)x5py_n, (unsigned)x5py_adr[0], (unsigned)x5py_adr[1], (unsigned)x5py_adr[2], (unsigned)x5py_adr[3], (unsigned)x5py_adr[4],
                         (unsigned)x5py_adr[5], (unsigned)x5py_adr[6], (unsigned)x5py_adr[7], (unsigned)x5py_adr[8], (unsigned)x5py_adr[9]);
                     FIO_WriteFile(g, h, hn); FIO_CloseFile(g); }
            if (a0 >= 0x00100000u && a0 + s0 < 0x20000000u) { snprintf(fn2, sizeof(fn2), "ML/LOGS/X5L0_%d%s.BIN", (int)w, m0_sfx); g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)(a0 | 0x40000000u), s0); FIO_CloseFile(g); } }
            if (a1 >= 0x00100000u && a1 + s1 < 0x20000000u) { snprintf(fn2, sizeof(fn2), "ML/LOGS/X5L1_%d%s.BIN", (int)w, m0_sfx); g = fio_create(fn2); if (g) { FIO_WriteFile(g, (void *)(a1 | 0x40000000u), s1); FIO_CloseFile(g); } }
        }
    }
}
/* X5T16: osa 1-shot HNED do vlastniho souboru (M0 az za 3 s — kdyby LV mezitim zamrzlo, aspon tohle) */
static volatile uint32_t x5d_fw = 0;
static void x5d_file(void)
{
    if (!x5d_shot) { x5d_fw = 0; return; }
    if (x5d_fw || !x5d_tl_n) return;
    uint32_t age = (uint32_t)get_us_clock() - x5d_tl[0][0];
    if (!(x5d_n2 || x5d_resc || age > 400000u) || RECORDING || !fio_ok()) return;
    x5d_fw = 1;
    FILE *f = fio_create("ML/LOGS/X5D1SHOT.TXT"); if (!f) return;
    static char b[2048]; int m = 0;
    m += snprintf(b + m, sizeof(b) - m, "X5T16 1-shot %s | prava %d strazce %d stari %d us r %d | dtL %d dtR %d | osa:", LVFIX_BUILD, (int)x5d_n2, (int)x5d_resc, (int)age, (int)x5d_r, (int)x5d_dl, (int)x5d_dr);
    for (uint32_t q = 0; q < x5d_tl_n && q < 48u && m < (int)sizeof(b) - 40; q++) m += snprintf(b + m, sizeof(b) - m, " %d/%d/%x", (int)(x5d_tl[q][0] - x5d_tl[0][0]), (int)x5d_tl[q][1], (unsigned)x5d_tl[q][2]);
    m += snprintf(b + m, sizeof(b) - m, "\npred:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ek1[k]);
    m += snprintf(b + m, sizeof(b) - m, "\npo kicku:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ek3[k]);
    m += snprintf(b + m, sizeof(b) - m, "\nstrazce:"); for (int k = 0; k < 16; k++) m += snprintf(b + m, sizeof(b) - m, " %x", (unsigned)x5d_ekw[k]);
    m += snprintf(b + m, sizeof(b) - m, "\n");
    FIO_WriteFile(f, b, m); FIO_CloseFile(f);
}
/* ═══ CZ0 (16.10.2026, fork 3.5K — memory research_2026_10_16_35k_nahled/SYNTEZA.md) — PASIVNI recon 3.5K (crop_rec CENTER_Z = crop_preset_index 5) pro PRESNY plny nahled ═══
 * Co a1 (RAW z RAM → HW cesta, G8 / O4) v CENTER_Z potrebuje a nikdy nebylo zmereno: RAW buffer Canonu (MEM 0x25F1C+0x34: adresa, raw_info rozmery/rozteč, kolize s DEVA/DEVB/
 * A1T_BLK/pyramidou FIRE pool A/fs0 mlv_lite), ch4 (xb/yb, adresa, bezi), HIV 26808/26810, pady IN-A 38080..94 + 3801C, STOP list x5 (x5r_ptr 0x32958), okno 383D4/DC,
 * develop/LCD registry, zaznam mlv_lite (FX193 export) a ZIVOST oblasti (hash 64 vzorku pres necache alias, 2 vzorky po 1 s: zmena = nekdo tam zapisuje).
 * NIC NEZAPISUJE do HW ani do RAM (jen MEM/shamem cteni, radky do BOOTFIX pres fio_ok). Hradlo: LV x5 (ds 5), crop_preset_index 5, ne REC, ne ML menu, ne po vypinaci;
 * 3 s klidu (1. vzorek) + 1 s (2. vzorek) ⇒ 3 radky „CZ0“; max 2 sezeni za zapnuti. Predikce cisel v README buildu, ktery CZ0 nese. */
static uint32_t cz0_t = 0, cz0_st = 0, cz0_n = 0, cz0_h[2][7];
static uint32_t cz0_hash(uint32_t a, uint32_t sz)
{
    uint32_t h = 2166136261u;
    if (a < 0x40000000u || a >= 0x60000000u || sz < 4096u) return 0u;
    for (uint32_t i = 0; i < 64u; i++) h = (h ^ MEM(((a & 0x1FFFFFFFu) | 0x40000000u) + (((sz / 64u) * i) & ~3u))) * 16777619u;
    return h;
}
static void cz0_sample(uint32_t k, uint32_t rb, uint32_t rsz)
{
    cz0_h[k][0] = cz0_hash(rb, rsz);
    cz0_h[k][1] = cz0_hash(DEVA_BASE_X5, 0x880000u);
    cz0_h[k][2] = cz0_hash(DEVB_BASE_X5, 0x880000u);
    cz0_h[k][3] = cz0_hash(A1T_BLK, A1T_BLK_SZ);
    cz0_h[k][4] = cz0_hash(0x4B600000u, 0x930000u);   /* pyramida FIRE pool A L0 (pya_A[0], pya_sz[0]) */
    cz0_h[k][5] = cz0_hash(0x50700000u, 0x930000u);   /* pyramida FIRE pool B L0 (pya_B[0]) */
    cz0_h[k][6] = (&mlvl_fs0 && mlvl_fs0) ? cz0_hash(mlvl_fs0, &mlvl_fs0_sz ? mlvl_fs0_sz : 0u) : 0u;
}
static void cz0_tick(uint32_t now)   /* rl_task (m0_tick) */
{
    int on = lv && !LV_PAUSED && !RECORDING && !fx_pwr_ev && !gui_menu_shown() && lv_dispsize == 5 && &crop_preset_index && crop_preset_index == 5;
    if (!on) { cz0_t = 0; cz0_st = 0; return; }
    if (cz0_st >= 3u || cz0_n >= 2u) return;
    if (!cz0_t) { cz0_t = now ? now : 1u; cz0_st = 1; return; }
    uint32_t rb = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u, rh = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u, rsz = rp * rh;
    if (cz0_st == 1u && now - cz0_t >= 3000u) { cz0_sample(0, rb ? (rb | 0x40000000u) : 0u, rsz); cz0_st = 2; return; }
    if (cz0_st != 2u || now - cz0_t < 4000u) return;
    cz0_sample(1, rb ? (rb | 0x40000000u) : 0u, rsz);
    cz0_st = 3; cz0_n++;
    if (!fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    static char b[640]; int n;   /* FX196: 480 → 640 (radek raw az 506 zn.) + orez n */
    n = snprintf(b, sizeof(b), "t=%d CZ0 3.5K #%d (%s) geo: 6800 %x 6804 %x 6008 %x 6014 %x 713C %x 7150 %x 08184 %x 38024 %x 383D4 %x 383DC %x 38070 %x 37A70 %x | 1A00C %x 11394 %x 04A10 %x 1192C %x 11930 %x 11934 %x 112C8 %x 11308 %x 118B0 %x\n",
                 (int)now, (int)cz0_n, LVFIX_BUILD, (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u), (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u),
                 (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F08184u), (unsigned)shamem_read(0xC0F38024u), (unsigned)shamem_read(0xC0F383D4u),
                 (unsigned)shamem_read(0xC0F383DCu), (unsigned)shamem_read(0xC0F38070u), (unsigned)shamem_read(0xC0F37A70u), (unsigned)shamem_read(0xC0F1A00Cu), (unsigned)shamem_read(0xC0F11394u),
                 (unsigned)shamem_read(0xC0F04A10u), (unsigned)shamem_read(0xC0F1192Cu), (unsigned)shamem_read(0xC0F11930u), (unsigned)shamem_read(0xC0F11934u), (unsigned)shamem_read(0xC0F112C8u),
                 (unsigned)shamem_read(0xC0F11308u), (unsigned)shamem_read(0xC0F118B0u));
    n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    {   struct edmac_info i4 = edmac_get_info(4u); uint32_t q5 = x5r_ptr(0x32958u), same = 0;
        if (q5 >= 0xFF000000u && !(q5 & 3u)) { same = 1; for (uint32_t k = 0; k < 24u; k++) if (MEM(q5 + 4u * k) != MEM(0xFF95C360u + 4u * k)) { same = 0; break; } if (same && MEM(q5 + 96u) != 0xFFFFFFFFu) same = 0; }
        n = snprintf(b, sizeof(b), "t=%d CZ0 raw: Canon RAW %x | raw_info buf %x %dx%d pitch %d akt %d,%d..%d,%d | ch4 bezi %d adr %x 04410 %x xb %d yb %d off1b %d | mlv_lite %dx%d @ %d,%d fs0 %x sz %d | STOP x5 %x shoda %d | pady 80 %x 88 %x 90 %x 94 %x 801C %x | HIV 26808 %x 26810 %x 329F8 %x\n",
                     (int)now, (unsigned)rb, (unsigned)raw_info.buffer, (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (int)raw_info.active_area.x1, (int)raw_info.active_area.y1,
                     (int)raw_info.active_area.x2, (int)raw_info.active_area.y2, (int)(MEM(0xC0F04400u) & 1u), (unsigned)MEM(0xC0F04408u), (unsigned)MEM(0xC0F04410u), (int)i4.xb, (int)i4.yb, (int)i4.off1b,
                     &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1, &mlvl_fs0 ? (unsigned)mlvl_fs0 : 0u, &mlvl_fs0_sz ? (int)mlvl_fs0_sz : -1,
                     (unsigned)q5, (int)same, (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38088u), (unsigned)shamem_read(0xC0F38090u), (unsigned)shamem_read(0xC0F38094u),
                     (unsigned)shamem_read(0xC0F3801Cu), (unsigned)MEM(0xC0F26808u), (unsigned)MEM(0xC0F26810u), (unsigned)MEM(0x000329F8u));
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    {   static const char *const z[2] = { "-", "Z" }; uint32_t re = rb ? rb + rsz : 0u;   /* DryOS snprintf bez %c */
        n = snprintf(b, sizeof(b), "t=%d CZ0 pamet: RAW %x..%x (%d B) | zivost 1 s RAW %s DEVA %s DEVB %s BLK %s pyrA %s pyrB %s fs0 %s | prekryv RAW s DEVA %d DEVB %d BLK %d pyrA %d pyrB %d | SSLT S+14 %x S+1C %x mcfg+24 %x p1 %x p2 %x o18 %x\n",
                     (int)now, (unsigned)rb, (unsigned)re, (int)rsz, z[cz0_h[0][0] != cz0_h[1][0]], z[cz0_h[0][1] != cz0_h[1][1]], z[cz0_h[0][2] != cz0_h[1][2]], z[cz0_h[0][3] != cz0_h[1][3]],
                     z[cz0_h[0][4] != cz0_h[1][4]], z[cz0_h[0][5] != cz0_h[1][5]], z[cz0_h[0][6] != cz0_h[1][6]],
                     (rb && rb < (DEVA_BASE_X5 & 0x1FFFFFFFu) + 0x880000u && re > (DEVA_BASE_X5 & 0x1FFFFFFFu)) ? 1 : 0, (rb && rb < (DEVB_BASE_X5 & 0x1FFFFFFFu) + 0x880000u && re > (DEVB_BASE_X5 & 0x1FFFFFFFu)) ? 1 : 0,
                     (rb && rb < (A1T_BLK & 0x1FFFFFFFu) + A1T_BLK_SZ && re > (A1T_BLK & 0x1FFFFFFFu)) ? 1 : 0, (rb && rb < 0x0B600000u + 0x930000u && re > 0x0B600000u) ? 1 : 0,
                     (rb && rb < 0x10700000u + 0x930000u && re > 0x10700000u) ? 1 : 0,
                     (unsigned)MEM(0x000567C8u + 0x14u), (unsigned)MEM(0x000567C8u + 0x1Cu), (unsigned)MEM(0x00056910u + 0x24u), (unsigned)MEM(0x0002D324u + 0x24u), (unsigned)MEM(0x0002D324u + 0x28u), (unsigned)MEM(0x0002D324u + 0x18u));
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    FIO_CloseFile(f);
}
/* ═══ OG0 (29.10.2026, dev/og — memory research_2026_10_29_open_gate/SYNTEZA.md) — PASIVNI recon OPEN GATE: crop_rec „Full-res LiveView“ (crop_preset_index 12,
 * 6804 0x0F5C02FE, 7,40 fps, RAW 5936×3930) a „anamorphic fullres“ (13, 0x0EEE011B, 15,00 fps, RAW 2080×3820) — v archivu logu 0 mereni.
 * Meri: fps (jadro, stin casovacu), geometrii (shamem stin), RAW buffer ML (raw_info: adresa, rozmery, roztec; > 13,5 MB ⇒ raw.c fio_malloc SRM 0x2727000),
 * ch4 (bezi, ukazatel, 04410, xb/yb), PODIL casu, kdy ch4 bezi (1 vzorek/tik 1..5 s; predikce 96 % / 92 %), RYCHLOST zapisu ch4 (ukazatel +0x08 pred/po ~1 ms
 * cekani, max 8×; predikce 314 800 / 226 900 B/ms = roztec / doba radku) a zivost RAW (hash 64 slov po 4 s). NIC NEZAPISUJE do HW ani RAM (cteni EDMAC ch4
 * C0F044xx = mimo zamcene bloky; stin shamem). Hradlo: LV ds 1, cpi 12/13, ne REC, ne ML menu, ne po vypinaci; 1 s klid, 1..5 s vzorky ⇒ 2 radky „OG0“
 * do BOOTFIX (fio_ok); max 2 zaznamy na rezim za zapnuti. */
static uint32_t og0_t = 0, og0_st = 0, og0_n[2] = { 0, 0 }, og0_s = 0, og0_r = 0, og0_h0 = 0, og0_bw = 0, og0_bwn = 0, og0_bwmn = 0, og0_bwmx = 0, og0_f0 = 0;
static void og0_tick(uint32_t now)   /* rl_task (m0_tick) */
{
    int cpi = &crop_preset_index ? crop_preset_index : -1, k = (cpi == 12) ? 0 : (cpi == 13) ? 1 : -1;
    int on = k >= 0 && lv && !LV_PAUSED && !RECORDING && !fx_pwr_ev && !gui_menu_shown() && lv_dispsize == 1;
    if (!on) { og0_t = 0; og0_st = 0; return; }
    if (og0_st >= 3u || og0_n[k] >= 2u) return;
    if (!og0_t) { og0_t = now ? now : 1u; og0_st = 1; og0_s = 0; og0_r = 0; og0_bw = 0; og0_bwn = 0; og0_bwmn = 0xFFFFFFFFu; og0_bwmx = 0; return; }
    if (now - og0_t < 1000u) return;
    uint32_t rb = (uint32_t)raw_info.buffer & 0x1FFFFFFFu, rp = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u, rh = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u, rsz = rp * rh;
    og0_s++; if (MEM(0xC0F04400u) & 1u) og0_r++;
    if (og0_bwn < 8u && (MEM(0xC0F04400u) & 1u)) {   /* rychlost zapisu ch4: ukazatel pred/po ~1 ms (jen v ramci jednoho snimku) */
        uint32_t a0 = MEM(0xC0F04408u), t0 = (uint32_t)get_us_clock(), t1;
        do t1 = (uint32_t)get_us_clock(); while (t1 - t0 < 1000u && t1 - t0 < 0x80000000u);
        uint32_t a1 = MEM(0xC0F04408u);
        if ((MEM(0xC0F04400u) & 1u) && a1 > a0 && a1 - a0 < 2000000u && t1 - t0 >= 1000u && t1 - t0 < 3000u) {
            uint32_t v = (a1 - a0) * 1000u / (t1 - t0); og0_bw += v; og0_bwn++; if (v < og0_bwmn) og0_bwmn = v; if (v > og0_bwmx) og0_bwmx = v; }
    }
    if (og0_st == 1u) { og0_h0 = cz0_hash(rb ? (rb | 0x40000000u) : 0u, rsz); og0_f0 = (uint32_t)fps_get_current_x1000(); og0_st = 2; return; }
    if (now - og0_t < 5000u) return;
    uint32_t h1 = cz0_hash(rb ? (rb | 0x40000000u) : 0u, rsz);
    og0_st = 3; og0_n[k]++;
    if (!fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    static char b[640]; int n;
    n = snprintf(b, sizeof(b), "t=%d OG0 %s #%d (%s) fps %d/%d | geo: 6800 %x 6804 %x 6008 %x 6014 %x 713C %x 7150 %x 08184 %x 38024 %x 383D4 %x 383DC %x 38080 %x 38094 %x | 1A00C %x 11394 %x 04A10 %x\n",
                 (int)now, k ? "ANAM-FULLRES" : "OPEN-GATE", (int)og0_n[k], LVFIX_BUILD, (int)og0_f0, fps_get_current_x1000(), (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u),
                 (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u), (unsigned)shamem_read(0xC0F0713Cu), (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F08184u),
                 (unsigned)shamem_read(0xC0F38024u), (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu), (unsigned)shamem_read(0xC0F38080u), (unsigned)shamem_read(0xC0F38094u),
                 (unsigned)shamem_read(0xC0F1A00Cu), (unsigned)shamem_read(0xC0F11394u), (unsigned)shamem_read(0xC0F04A10u));
    n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    {   struct edmac_info i4 = edmac_get_info(4u); static const char *const z[2] = { "-", "Z" };
        n = snprintf(b, sizeof(b), "t=%d OG0 raw: raw_info buf %x %dx%d pitch %d bpp %d akt %d,%d..%d,%d (RAW %d B) | ch4 bezi %d/%d vzorku adr %x 04410 %x xb %d yb %d | ch4 zapis B/ms prum %d min %d max %d (n %d) | zivost RAW 4 s %s | mlv_lite %dx%d fs0 %x sz %d\n",
                     (int)now, (unsigned)raw_info.buffer, (int)raw_info.width, (int)raw_info.height, (int)raw_info.pitch, (int)raw_info.bits_per_pixel, (int)raw_info.active_area.x1,
                     (int)raw_info.active_area.y1, (int)raw_info.active_area.x2, (int)raw_info.active_area.y2, (int)rsz, (int)og0_r, (int)og0_s, (unsigned)MEM(0xC0F04408u),
                     (unsigned)shamem_read(0xC0F04410u), (int)i4.xb, (int)i4.yb, og0_bwn ? (int)(og0_bw / og0_bwn) : -1, og0_bwn ? (int)og0_bwmn : -1, (int)og0_bwmx, (int)og0_bwn,
                     z[(og0_h0 != h1) ? 1 : 0], &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_fs0 ? (unsigned)mlvl_fs0 : 0u, &mlvl_fs0_sz ? (int)mlvl_fs0_sz : -1);
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    if (&mlvl_og1) {   /* OG1 (29.10.): mlv_lite uvolnil SRM pro RAW (scenar B: SRM drzel mlv_lite ⇒ raw.c fio_malloc 0) */
        n = snprintf(b, sizeof(b), "t=%d OG1 pokusu %d ok %d | raw buf po pokusu %x | RAW pozadavek %d B | SRM mlv_lite %d -> %d | t posledniho %d ms\n",
                     (int)now, (int)mlvl_og1[0], (int)mlvl_og1[1], (unsigned)mlvl_og1[2], (int)mlvl_og1[3], (int)mlvl_og1[4], (int)mlvl_og1[5], (int)mlvl_og1[6]);
        n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n); }
    FIO_CloseFile(f);
}
/* ═══ CZ5 (17.10., user FX205: „delalo to vsude … barva preskakuje, chvili sum, pak ruzova, zelena, cely blika“; CZRAW1799_1 = sum vsude krome
 * prepaleneho okna = 14b RAW posunuty o ne-nasobek 14 B [jako FX150R 3.3K]) — PASIVNI vzorkovac sumu RAW 10×/s: 32 px RAW r. 900 od sl. 1400 (56 B, necache),
 * metrika m = Σ|p − p+2| / 30 (cisty obraz ~10–300, posun/smeti ~3000–5500). Klic stavu = rezim (cpi) × sada × a1 × menu; 1 radek BOOTFIX na klic po 64 vzorcich
 * (max 12 / zapnuti): retezec C/N (RAW Canonu) a c/n (fs0 = RAW2, kdyz aktivni) + min..max + ch4 pri STOP (16 snimku a1) + cile slurpu ML. Nic nezapisuje do HW/RAM. */
static uint32_t cz5_key = 0xFFFFFFFFu, cz5_i = 0, cz5_nl = 0, cz5_mn = 0, cz5_mx = 0, cz5_done[12], cz5_nd = 0;
static char cz5_s1[68], cz5_s2[68];
static uint32_t cz5_m(uint32_t base, uint32_t pitch)
{
    if (!base || !pitch || pitch > 8000u) return 0xFFFFFFFFu;
    const uint32_t a = ((base & 0x1FFFFFFFu) + 900u * pitch + 2450u);   /* 2450 = 175 × 14 B (zarovnano na blok 8 px) */
    if (a < 0x00100000u || a + 64u > 0x1F000000u) return 0xFFFFFFFFu;
    const volatile uint16_t *w = (const volatile uint16_t *)(a | 0x40000000u);
    uint32_t px[32];
    for (uint32_t k = 0; k < 4u; k++) {
        const volatile uint16_t *q = w + 7u * k; uint32_t w0 = q[0], w1 = q[1], w2 = q[2], w3 = q[3], w4 = q[4], w5 = q[5], w6 = q[6];
        px[8u * k + 0u] = w0 >> 2; px[8u * k + 1u] = ((w0 & 3u) << 12) | (w1 >> 4); px[8u * k + 2u] = ((w1 & 0xFu) << 10) | (w2 >> 6); px[8u * k + 3u] = ((w2 & 0x3Fu) << 8) | (w3 >> 8);
        px[8u * k + 4u] = ((w3 & 0xFFu) << 6) | (w4 >> 10); px[8u * k + 5u] = ((w4 & 0x3FFu) << 4) | (w5 >> 12); px[8u * k + 6u] = ((w5 & 0xFFFu) << 2) | (w6 >> 14); px[8u * k + 7u] = w6 & 0x3FFFu;
    }
    uint32_t sm = 0; for (uint32_t i = 0; i < 30u; i++) sm += (px[i] > px[i + 2u]) ? px[i] - px[i + 2u] : px[i + 2u] - px[i];
    return sm / 30u;
}
static void cz5_tick(uint32_t now)   /* rl_task (m0_tick) */
{
    const int cpi = &crop_preset_index ? crop_preset_index : -1;
    if (!lv || LV_PAUSED || RECORDING || fx_pwr_ev || !(cpi == 3 || cpi == 5) || lv_dispsize != 5 || cz5_nl >= 12u) { cz5_key = 0xFFFFFFFFu; return; }
    const uint32_t a1on = (a1a_st == A1A_ON) ? 1u : 0u, ms = gui_menu_shown() ? 1u : 0u;
    const uint32_t key = ((uint32_t)cpi << 28) | (x5_wm << 4) | (a1on << 1) | ms;
    if (key != cz5_key) { cz5_key = key; cz5_i = 0; cz5_mn = 0xFFFFFFFFu; cz5_mx = 0; return; }
    for (uint32_t k = 0; k < cz5_nd; k++) if (cz5_done[k] == key) return;   /* 1 radek na klic za zapnuti */
    const uint32_t pitch = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u;
    const uint32_t m1 = cz5_m(MEM(0x25F1Cu + 0x34u), pitch), m2 = (r2_act && r2_fs) ? cz5_m(r2_fs, pitch) : 0xFFFFFFFFu;
    if (cz5_i < 64u) {
        cz5_s1[cz5_i] = (m1 == 0xFFFFFFFFu) ? '?' : (m1 >= 1500u) ? 'N' : 'C';
        cz5_s2[cz5_i] = (m2 == 0xFFFFFFFFu) ? '-' : (m2 >= 1500u) ? 'n' : 'c';
        if (m1 != 0xFFFFFFFFu) { if (m1 < cz5_mn) cz5_mn = m1; if (m1 > cz5_mx) cz5_mx = m1; }
        cz5_i++;
        if (cz5_i < 64u) return;
    }
    cz5_s1[64] = 0; cz5_s2[64] = 0;
    if (cz5_nd < 12u) cz5_done[cz5_nd++] = key;
    cz5_nl++;
    if (!fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    static char b[2048]; int n;
    n = snprintf(b, sizeof(b), "t=%d CZ5 RAW sum (%s) cpi %d sada %d a1 %d menu %d pitch %d | RAW %s m %d..%d | fs0 %s | ch4 STOP-baze:", (int)now, LVFIX_BUILD, cpi, (int)x5_wm, (int)a1on, (int)ms, (int)pitch,
                 cz5_s1, cz5_mn == 0xFFFFFFFFu ? -1 : (int)cz5_mn, (int)cz5_mx, cz5_s2);
    for (uint32_t k = 0; k < 16u && n < (int)sizeof(b) - 40; k++) { uint32_t q = (v1_son - 16u + k) & 15u; n += snprintf(b + n, sizeof(b) - n, " %d%s", (int)v1_so[q], (v1_srun >> q) & 1u ? "b" : ""); }
    n += snprintf(b + n, sizeof(b) - n, " | zisk 3803C %x 38040 %x 38048 %x 3804C %x 08030 %x 08024 %x 37AE4 %x 37014 %x", (unsigned)shamem_read(0xC0F3803Cu), (unsigned)shamem_read(0xC0F38040u),
                  (unsigned)shamem_read(0xC0F38048u), (unsigned)shamem_read(0xC0F3804Cu), (unsigned)shamem_read(0xC0F08030u), (unsigned)shamem_read(0xC0F08024u), (unsigned)shamem_read(0xC0F37AE4u), (unsigned)shamem_read(0xC0F37014u));
    n += snprintf(b + n, sizeof(b) - n, " | CZ8 ch4 pri STOP:");
    for (uint32_t k = 0; k < 16u && n < (int)sizeof(b) - 40; k++) { uint32_t q = (cz8_n - 16u + k) & 15u; n += snprintf(b + n, sizeof(b) - n, " %d%s", (int)cz8_so[q], (cz8_run >> q) & 1u ? "b" : ""); }
    n += snprintf(b + n, sizeof(b) - n, " | slurp po STOP us:");
    for (uint32_t k = 0; k < 16u && n < (int)sizeof(b) - 20; k++) { uint32_t q = (slr_ton - 16u + k) & 15u; n += snprintf(b + n, sizeof(b) - n, " %d", (int)cz8_dt[q]); }
    n += snprintf(b + n, sizeof(b) - n, " | CZ9 osa us od STOP (sstop/latch/sstart/e2out/RD/slurp ch4):");
    for (uint32_t k = 1; k <= 16u && n < (int)sizeof(b) - 60; k++) { const cz9_t *e = &cz9_r[(cz8_n + k) & 15u];   /* nejstarsi → nejnovejsi (posledni = rozpracovane okno) */
        n += snprintf(b + n, sizeof(b) - n, " %d/%d/%d/%d/%d/%d:%d", (int)e->ss, (int)e->la, (int)e->st, (int)e->eo, (int)e->rd, (int)e->sl, (int)e->c4); }
    if (n < (int)sizeof(b) - 2) { b[n++] = '\n'; b[n] = 0; } else { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    FIO_WriteFile(f, b, (size_t)n); FIO_CloseFile(f);
}
/* ═══ X0 (29.10.2026, memory research_2026_10_29_uhd/IMPLEMENTACE.md; research_2026_10_17_4k §4) — PASIVNI recon sirsiho / vyssiho CENTER_Z (crop_rec crop_czw 1 UHD / 2 4K / 3 3K vys.) ═══
 * Otazka: dava senzor v x5 platna data za sl. 3744 (UHD W 4000, 4K W 4256) a za r. 1896 (3K vys. 1980 r.)? Nikdo sirsi x5 nez 3744 nezkousel.
 * Sonda cte Canon RAW (MEM 0x25F1C+0x34, necache alias) 2× na tez adrese: baseline 3 s a vzorek 28 s po startu varianty (zivost ≥ 25 s): stredni uroven pasem po 64 sl.
 * na 4 radcich (15/40/65/90 % vysky, sude r.) a pasem po 32 r. ve 3 svislych pruzich po 64 px (L sl. 160, stred, P = W − 96). + geometrie, fps (CZ8 STOP x5), ch4 pri STOP,
 * slurp po STOP, citac zapisu IN-A/okna crop_rec. NIC nezapisuje do HW ani RAM jinych modulu; radky do BOOTFIX jen pres fio_ok. Jednou za zapnuti na variantu.
 * Hradlo: LV x5 (ds 5), crop_preset_index 5, crop_czw 1..3, ne REC, ne ML menu, ne po vypinaci. ~100 k px necache cteni ≈ 10–20 ms v rl_task (2× na variantu). */
#define X0_NR 4u
#define X0_NB 68u
#define X0_NV 64u
static uint16_t x0_cb[2][X0_NR][X0_NB], x0_rb[2][3][X0_NV];   /* [vzorek][radek][pasmo 64 sl.], [vzorek][pruh][pasmo 32 r.] */
static uint32_t x0_st = 0, x0_t0 = 0, x0_var = 0, x0_done = 0, x0_n8[2], x0_ms[2], x0_hn[2], x0_base = 0;
static uint32_t x0_blk(uint32_t a)   /* soucet 8 px 14b bloku (14 B, raw_pixblock jako cz5_m) z necache adresy */
{
    const volatile uint16_t *q = (const volatile uint16_t *)(a | 0x40000000u);
    const uint32_t w0 = q[0], w1 = q[1], w2 = q[2], w3 = q[3], w4 = q[4], w5 = q[5], w6 = q[6];
    return (w0 >> 2) + (((w0 & 3u) << 12) | (w1 >> 4)) + (((w1 & 0xFu) << 10) | (w2 >> 6)) + (((w2 & 0x3Fu) << 8) | (w3 >> 8))
         + (((w3 & 0xFFu) << 6) | (w4 >> 10)) + (((w4 & 0x3FFu) << 4) | (w5 >> 12)) + (((w5 & 0xFFFu) << 2) | (w6 >> 14)) + (w6 & 0x3FFFu);
}
static void x0_sample(uint32_t k, uint32_t base, uint32_t pitch, uint32_t w, uint32_t h)
{
    const uint32_t nb = w / 64u;
    for (uint32_t i = 0; i < X0_NR; i++) {
        const uint32_t r = (h * (15u + 25u * i) / 100u) & ~1u;
        for (uint32_t b = 0; b < X0_NB; b++) {
            uint32_t s = 0;
            if (b < nb) for (uint32_t j = 0; j < 8u; j++) s += x0_blk(base + r * pitch + (b * 8u + j) * 14u);
            x0_cb[k][i][b] = (uint16_t)(b < nb ? s / 64u : 0u);
        }
    }
    const uint32_t cx[3] = { 160u, (w / 2u - 32u) & ~7u, (w - 96u) & ~7u };
    for (uint32_t p = 0; p < 3u; p++)
        for (uint32_t v = 0; v < X0_NV; v++) {
            uint32_t s = 0, n = 0;
            for (uint32_t rr = v * 32u; rr < v * 32u + 32u && rr < h; rr += 4u) { for (uint32_t j = 0; j < 8u; j++) s += x0_blk(base + rr * pitch + (cx[p] / 8u + j) * 14u); n += 64u; }
            x0_rb[k][p][v] = (uint16_t)(n ? s / n : 0u);
        }
    x0_n8[k] = cz8_n; x0_ms[k] = (uint32_t)get_ms_clock(); x0_hn[k] = &crop_czw_n ? (uint32_t)crop_czw_n : 0u;
}
static void x0_tick(uint32_t now)   /* rl_task (m0_tick) */
{
    const int var = &crop_czw ? crop_czw : 0;
    const int on = lv && !LV_PAUSED && !RECORDING && !fx_pwr_ev && !gui_menu_shown() && lv_dispsize == 5 && &crop_preset_index && crop_preset_index == 5 && var >= 1 && var <= 3;
    if (!on || (uint32_t)var != x0_var) { x0_st = 0; x0_var = on ? (uint32_t)var : 0u; return; }
    if (x0_done & (1u << var)) return;
    const uint32_t base = MEM(0x25F1Cu + 0x34u) & 0x1FFFFFFFu, pitch = (int)raw_info.pitch > 0 ? (uint32_t)raw_info.pitch : 0u;
    const uint32_t w = (int)raw_info.width > 0 ? (uint32_t)raw_info.width : 0u, h = (int)raw_info.height > 0 ? (uint32_t)raw_info.height : 0u;
    const int geo_ok = base >= 0x00100000u && base + pitch * h < 0x1F000000u && w >= 1024u && w / 64u <= X0_NB && h >= 512u && h <= X0_NV * 32u && pitch >= w * 14u / 8u && pitch < 8000u;
    if (!x0_st) { x0_st = 1; x0_t0 = now ? now : 1u; if (!x5a1_stop) a1o_stopset(); return; }   /* CZ8 citac STOP x5 i v nativu (jako tester FX153; Centre s x5a1_stop [M FX350/353]) */
    if (x0_st == 1u && now - x0_t0 >= 3000u) { if (!geo_ok) { x0_done |= 1u << var; return; } x0_base = base; x0_sample(0, base, pitch, w, h); x0_st = 2; return; }
    if (x0_st != 2u || now - x0_t0 < 28000u) return;
    if (!geo_ok || base != x0_base) { x0_st = 0; return; }   /* zivost jen na TEZE adrese — novy buffer ⇒ znovu od baseline */
    x0_sample(1, base, pitch, w, h);
    x0_st = 3; x0_done |= 1u << var;
    if (!fio_ok()) return;
    FILE *f = FIO_CreateFileOrAppend("ML/LOGS/BOOTFIX.TXT"); if (!f) return;
    static char b[1400]; int n;
    const uint32_t nb = w / 64u, dt = x0_ms[1] - x0_ms[0], fr = x0_n8[1] - x0_n8[0];
    /* oblasti: OB = pasma 0..1 (sl. 0..127, levy OB 0..145); stara = pasma uvnitr sl. 192..3711 (cteni CENTER_Z 3744); nova = sl. ≥ 3744 (UHD/4K) */
    uint32_t ob = 0, so = 0, no = 0, sn = 0, nn = 0, lo_ = 0, ln = 0, nob = 0;
    for (uint32_t i = 0; i < X0_NR; i++) for (uint32_t bb = 0; bb < nb; bb++) {
        const uint32_t a = x0_cb[0][i][bb], c = x0_cb[1][i][bb], d = a > c ? a - c : c - a, thr = (a / 50u > 16u) ? a / 50u : 16u;
        if (bb < 2u) { ob += c; nob++; }
        else if (bb >= 3u && bb * 64u + 64u <= 3712u) { so += c; no++; if (d > thr) lo_++; }
        else if (bb * 64u >= 3744u) { sn += c; nn++; if (d > thr) ln++; }
    }
    ob = nob ? ob / nob : 0u; so = no ? so / no : 0u; sn = nn ? sn / nn : 0u;
    /* svisle: pasma 32 r. v pruhu stred — stara oblast r. < 1888 (33K 1896), nova ≥ 1888 (3K vys.) */
    uint32_t vo = 0, vno = 0, vl = 0, vn = 0, vnn = 0, vln = 0;
    for (uint32_t v = 0; v < X0_NV && v * 32u + 32u <= h; v++) {
        const uint32_t a = x0_rb[0][1][v], c = x0_rb[1][1][v], d = a > c ? a - c : c - a, thr = (a / 50u > 16u) ? a / 50u : 16u;
        if (v >= 3u && v * 32u + 32u <= 1888u) { vo += c; vno++; if (d > thr) vl++; } else if (v * 32u >= 1888u) { vn += c; vnn++; if (d > thr) vln++; }
    }
    vo = vno ? vo / vno : 0u; vn = vnn ? vn / vnn : 0u;
    static const char *const vnm[4] = { "-", "UHD", "4K", "3K vys." };
    const int fps100 = (dt && fr < 40000u) ? (int)(fr * 100000u / dt) : -1;   /* 32 b (bez __aeabi_uldivmod) */
    n = snprintf(b, sizeof(b), "t=%d X0 %s (%s) czw %d req %d ina %d hak %d | geo 6800 %x 6804 %x 6008 %x 6014 %x 713C %x 7150 %x 08184 %x 38024 %x 383D4 %x 383DC %x | raw %dx%d pitch %d akt %d,%d..%d,%d buf %x | ch4 04410 %x | mlv_lite %dx%d @ %d,%d | fps x100 %d (%d sn / %d ms)\n",
                 (int)now, vnm[var & 3], LVFIX_BUILD, var, &crop_czw_req ? crop_czw_req : -1, &crop_czw_ina ? (int)crop_czw_ina : -1, (int)(x0_hn[1] - x0_hn[0]),
                 (unsigned)shamem_read(0xC0F06800u), (unsigned)shamem_read(0xC0F06804u), (unsigned)shamem_read(0xC0F06008u), (unsigned)shamem_read(0xC0F06014u), (unsigned)shamem_read(0xC0F0713Cu),
                 (unsigned)shamem_read(0xC0F07150u), (unsigned)shamem_read(0xC0F08184u), (unsigned)shamem_read(0xC0F38024u), (unsigned)shamem_read(0xC0F383D4u), (unsigned)shamem_read(0xC0F383DCu),
                 (int)w, (int)h, (int)pitch, (int)raw_info.active_area.x1, (int)raw_info.active_area.y1, (int)raw_info.active_area.x2, (int)raw_info.active_area.y2, (unsigned)base, (unsigned)MEM(0xC0F04410u),
                 &mlvl_rx ? mlvl_rx : -1, &mlvl_ry ? mlvl_ry : -1, &mlvl_sx ? mlvl_sx : -1, &mlvl_sy ? mlvl_sy : -1, fps100, (int)fr, (int)dt);
    n = (n > (int)sizeof(b) - 1) ? (int)sizeof(b) - 1 : n; if (n > 0) FIO_WriteFile(f, b, (size_t)n);
    n = snprintf(b, sizeof(b), "t=%d X0 %s VERDIKT: OB %d | stara sl. 192..3711 %d (zive %d/%d) | NOVA sl. >= 3744 %d (zive %d/%d) | svisle stara r. 96..1887 %d (zive %d/%d) | NOVA r. >= 1888 %d (zive %d/%d) | ch4 pri STOP:",
                 (int)now, vnm[var & 3], (int)ob, (int)so, (int)lo_, (int)no, (int)sn, (int)ln, (int)nn, (int)vo, (int)vl, (int)vno, (int)vn, (int)vln, (int)vnn);
    for (uint32_t k = 0; k < 16u && n < (int)sizeof(b) - 40; k++) { uint32_t q = (cz8_n - 16u + k) & 15u; n += snprintf(b + n, sizeof(b) - n, " %d%s", (int)cz8_so[q], (cz8_run >> q) & 1u ? "b" : ""); }
    n += snprintf(b + n, sizeof(b) - n, " (cely snimek %d) | slurp po STOP us:", (int)(pitch * h));
    for (uint32_t k = 0; k < 16u && n < (int)sizeof(b) - 20; k++) { uint32_t q = (slr_ton - 16u + k) & 15u; n += snprintf(b + n, sizeof(b) - n, " %d", (int)cz8_dt[q]); }
    if (n < (int)sizeof(b) - 2) { b[n++] = '\n'; b[n] = 0; } else { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
    FIO_WriteFile(f, b, (size_t)n);
    for (uint32_t i = 0; i < X0_NR; i++) {   /* 1 radek na radek RAW: pasma 64 sl. baseline/vzorek */
        n = snprintf(b, sizeof(b), "t=%d X0 %s pasma sl. r %d (64 px, baseline/28 s):", (int)now, vnm[var & 3], (int)((h * (15u + 25u * i) / 100u) & ~1u));
        for (uint32_t bb = 0; bb < nb && n < (int)sizeof(b) - 16; bb++) n += snprintf(b + n, sizeof(b) - n, " %d/%d", (int)x0_cb[0][i][bb], (int)x0_cb[1][i][bb]);
        if (n < (int)sizeof(b) - 2) { b[n++] = '\n'; b[n] = 0; } else { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
        FIO_WriteFile(f, b, (size_t)n);
    }
    {   static const char *const pn[3] = { "L sl. 160", "stred", "P sl. W-96" };
        for (uint32_t p = 0; p < 3u; p++) {
            n = snprintf(b, sizeof(b), "t=%d X0 %s pasma r. %s (32 r., baseline/28 s):", (int)now, vnm[var & 3], pn[p]);
            for (uint32_t v = 0; v < X0_NV && v * 32u < h && n < (int)sizeof(b) - 16; v++) n += snprintf(b + n, sizeof(b) - n, " %d/%d", (int)x0_rb[0][p][v], (int)x0_rb[1][p][v]);
            if (n < (int)sizeof(b) - 2) { b[n++] = '\n'; b[n] = 0; } else { n = (int)sizeof(b) - 1; b[n - 1] = '\n'; }
            FIO_WriteFile(f, b, (size_t)n);
        } }
    FIO_CloseFile(f);
}
/* X5H: pojistka (jen HDMI) + radek logu + 1× vypis platna (krok 1 na LCD). rl_task (m0_tick), po vypinaci nic. */
static void x5h_put(const char *b)
{
    if (x5h_logn >= 150u || RECORDING || fx_pwr_ev) return;   /* FX520: 150 (FX519 [M]: 60 radku = ~5 min ⇒ radky vypisu se ztratily) */
    FILE *f = fio_append("ML/LOGS/BOOTFIX.TXT"); if (!f) return;   /* fio_append = fio_ok + DBG_LOG (release bez lvdbg nic) */
    x5h_logn++; FIO_WriteFile(f, (void *)b, strlen(b)); FIO_CloseFile(f);
}
static void x5h_tick(uint32_t now)
{
    if (fx_pwr_ev) return;   /* pravidlo 1 */
    lvfix_x5h = (x5h_hdmi && !x5h_trip && x5h_hdmi_ver()) ? 1u : 0u;
    const uint32_t e0r = MEM(0xC0F04008u);
    {   /* pojistka HDMI: platno (5,0) se 3 tiky po sobe neprepsalo (konec EDMAC0 stoji, zivy nahled ho meni ~kazdy tik [M HV2 98/98]) ⇒ X5H vypnout, zpet do x1 (crop_rec pak Centre) */
        /* FX514 (FX513 [M]: POJISTKA 5 s po sade, maska 0, oprav 2, C0F04008 = konec NATIVNIHO platna ⇒ sada zapsana pri otevrenem menu, x5 az po zavreni ⇒ arm hned pri
         * vstupu do x5 ⇒ pojistka v prechodu (a1/X5H jeste nebezi) = H-trans): odklad 3 s od VSTUPU do x5 (ne od zapisu sady), prah 10 tiku (~1 s) */
        static uint32_t last = 0, same = 0, in_t = 0;
        const int in5 = x5h_wr && lvfix_out_lcd() != 1 && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 5;
        if (!in5) in_t = 0; else if (!in_t) in_t = now | 1u;
        const int arm = in5 && x5h_set_t && now - x5h_set_t > 3000u && now - in_t > 3000u;
        if (!arm) { same = 0; last = 0; }
        else { if (e0r == last) same++; else same = 0; last = e0r;
               if (same >= 10u && !x5h_trip) { x5h_trip = 1; x5h_logq = 2; x5h_trip_dt = now - in_t; int z = 1; prop_request_change(PROP_LV_DISPSIZE, &z, 4); } }
    }
    static uint32_t lt = 0;
    if (x5h_logq || (x5h_wr && now - lt >= 10000u)) {
        const x5h_t *xh = x5t_w ? x5h_find(x5t_w, x5t_rec) : 0;
        const uint32_t rw = x5t_n ? x5t_rw[0] : 0u, c = MEM(0x2D30Cu);
        const int cok = c >= 0x1000u && c < 0x20000000u && !(c & 3u);
        static char b[512]; int n = snprintf(b, sizeof(b), "t=%d X5H %s | paky lcd %d hdmi %d | overeno HDMI %d lvfix_x5h %d trip %d | sada %d zaznam %dx%d radek X5H %d | zapsano %d (n %d) i2 %d/%d %d/%d rb %d %d %d %d | out_lcd %d mi %x out %d | C0F04008 %x",
            (int)now, x5h_logq == 2 ? "POJISTKA (platno stoji) ⇒ X5H VYP, zpet x1" : x5h_logq ? "zmena" : "trva", x5h_cv, x5h_hdmi, x5h_hdmi_ver(), (int)lvfix_x5h, (int)x5h_trip,
            (int)x5t_w, (int)(x5t_rec >> 16), (int)(x5t_rec & 0xFFFFu), xh ? 1 : 0, (int)x5h_wr, (int)x5h_wn, xh ? xh->hn : 0, xh ? xh->hd : 0, xh ? xh->vn : 0, xh ? xh->vd : 0,
            rw ? (int)MEM(rw + 0x48u) : -1, rw ? (int)MEM(rw + 0x4Cu) : -1, rw ? (int)MEM(rw + 0x50u) : -1, rw ? (int)MEM(rw + 0x54u) : -1,
            lvfix_out_lcd(), (unsigned)hp_mi, (int)x5t_out, (unsigned)e0r);
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        const uint32_t tx = rw ? MEM(rw + 0xDCu) : 150u, ty = rw ? MEM(rw + 0xE0u) : 0u;
        n += snprintf(b + n, sizeof(b) - n, " | platno %dx%d @%d,%d cil %d,%d p%d z%d c%d n%d konec +%d buf %x brana %x/%x | okno %d,%d,%d,%d",
                      xh ? xh->W : 0, xh ? xh->H : 0, (int)tx, (int)ty, xh ? xh->x : 0, xh ? xh->y : 0, x5hc_pos, (int)x5hp_n, (int)x5hp_wait, (int)x5hp_back,
                      xh ? (int)x5h_endxy(xh, tx, ty) : 0, xh ? (unsigned)(e0r - x5h_endxy(xh, tx, ty)) : 0u,
                      (unsigned)shamem_read(0xC0F04010u), xh ? (unsigned)((((uint32_t)xh->H - 1u) << 16) | (2u * xh->W)) : 0u,
                      cok ? (int)MEM(c + 0xA0u) : -1, cok ? (int)MEM(c + 0xA4u) : -1, cok ? (int)MEM(c + 0xA8u) : -1, cok ? (int)MEM(c + 0xACu) : -1);
        if (n > (int)sizeof(b) - 1) n = (int)sizeof(b) - 1;
        n += snprintf(b + n, sizeof(b) - n, " | X5HB H %d jobu %d oprav %d pre %x maska %x hak %d ds %d a1 %d/%d | trip po %d ms v x5\n", (int)x5hb_H, (int)x5hb_jn, (int)x5hb_fix, (unsigned)x5hb_pre,
                      (unsigned)*(volatile uint32_t *)(0x01E80548u | 0x40000000u), (int)x5j_ret, (int)lv_dispsize, a1a_st == A1A_ON ? 1 : 0, (int)e3_done, (int)x5h_trip_dt);   /* FX512: H-hist (maska 0x80) vs H-trans (0); FX514 trip_dt; X5HC: stav a1 */
        x5h_put(b); x5h_logq = 0; lt = now;
        if (x5z_q || x5z_n || x5z_fail || x5z_bad || x5z_act || x5z_hold) {   /* X5HZ: kopie se ztrojenim (casy od startu kopie; rezerva = do cteni LCD ~41 ms po AW) */
            static char zb[220];
            snprintf(zb, sizeof(zb), "t=%d X5HZ kopie %d->%d y0 %d ch %d H %d brana %x | ok %d chyb %d (krok %d) bad %d jina brana %d | t %d..%d posl %d us | AW %d..%d us | x5cp %d to %d | prevzeti %d ceka %d drzeno %d\n",
                     (int)now, (int)x5z_p, (int)x5z_q, (int)x5z_y0, (int)x5z_ch, (int)x5z_H, (unsigned)x5z_gate, (int)x5z_n, (int)x5z_fail, (int)x5z_err, (int)x5z_bad, (int)x5z_gmis,
                     x5z_n ? (int)x5z_tmin : 0, (int)x5z_tmax, (int)x5z_tlast, (int)o4_csmin, (int)o4_csmax, (int)x5cp_n, (int)x5cp_to, (int)x5z_apn, (int)x5z_pend, (int)x5z_hold);
            x5h_put(zb);
        }
    }
    /* X5HC vypis (FX515 [M]: vypis 8 s po sade padl do ZIVE faze pred A1 ON ⇒ neslozeny buffer): Y 1920×1080 aktualniho bufferu (HDMI, nebo HD buffer na LCD s pakou kroku 1)
     * jen v ustalenem a1 — A po >= 120 snimcich a1 (~5 s), B >= 25 s po A (zivost: pohyb mezi A a B), ML/LOGS/X5HH_<sada>_<vyska zaznamu>A|B.RAW (+ BMP X5HB_ 960×540 u A na HDMI), jen s DBG_LOG (release nic);
     * souhrn sloupcu platna do logu (tmave sloupce Y < 4 = mez V radku inst2 [M FX515 od 1280]), pasy mimo platno. Max 8 vypisu (2 MB) za zapnuti. fio_ok, ne za REC, po vypinaci nic (vstup x5h_tick). */
    static uint32_t dkey = 0, dph = 0, dta = 0;
    const int hd = lvfix_out_lcd() != 1;
    const uint32_t key = x5t_w ^ (x5t_rec * 7u);
    if (key != dkey) { dkey = key; dph = 0; dta = 0; }
    /* FX528 (user FX527: „u 1847 se sekl bar, ale klip jel dal“): vypis bezi v rl_task jako pl_tick prehravace ⇒ zapis ~3 MB na SD (prehravac soucasne cte .M00)
     * blokoval rl_task az 10 s [M FX527: radky 78,8 → 88,5 s] ⇒ OSD prehravace stalo (FX524–527 „obraz stoji“ = lista; obraz PB7/PZ7 [M] zivy) ⇒ v sezeni prehravace NE. */
    if (DBG(DBG_LOG) && x5h_dump < 8u && dph < 2u && (hd ? x5h_hdmi : x5h_cv) && x5h_wr && !ps.on && !ps.ui_lock && lv && !LV_PAUSED && !RECORDING && !gui_menu_shown() && lv_dispsize == 5
        && a1a_st == A1A_ON && e3_done >= 120u && (dph == 0u || now - dta >= 25000u) && fio_ok()) {
        const x5h_t *xh = x5h_find(x5t_w, x5t_rec);
        const uint32_t rw0 = x5t_n ? x5t_rw[0] : 0u, Xc = rw0 ? MEM(rw0 + 0xDCu) : 150u, Yc = rw0 ? MEM(rw0 + 0xE0u) : 0u;
        const uint32_t buf = xh ? e0r - x5h_endxy(xh, Xc, Yc) : 0u;   /* baze bufferu = konec EDMAC0 − konec sady (jen v klidu mezi snimky: zarovnani 2 KB) */
        if (!xh || Xc != (x5hc_pos ? xh->x : 150u) || Yc != (x5hc_pos ? xh->y : 0u) || (buf & 0x7FFu) || buf < 0x08000000u || buf + 1920u * 1080u * 2u > 0x20000000u) return;   /* umisteni usazene; jinak dalsi tik */
        x5h_dump++;
        const char *ph = dph ? "B" : "A"; dph++; if (dph == 1u) dta = now | 1u;   /* ML snprintf bez %c */
        const uint32_t Wc = xh->W, Hc = xh->H;
        uint8_t *row = malloc(1920u * 8u + 480u * 4u); uint32_t *cs = row ? (uint32_t *)(row + 1920u * 8u) : 0;   /* cs = soucty Y po 4 sloupcich v radcich platna */
        char fn[40]; snprintf(fn, sizeof(fn), "ML/LOGS/X5HH_%d_%d%s.RAW", (int)x5t_w, (int)(x5t_rec & 0xFFFFu), ph);   /* + vyska zaznamu: 2K Full i 3.3K 16:9 = sada 1643 */
        FILE *f = row ? fio_create(fn) : 0; uint32_t sl = 0, nl = 0, sr = 0, nr = 0, sp = 0, np = 0;
        if (row) for (uint32_t k = 0; k < 480u; k++) cs[k] = 0;
        if (f) { for (uint32_t y = 0; y < 1080u; y += 8u) {
                     for (uint32_t r = 0; r < 8u; r++) { const volatile uint8_t *src = (const volatile uint8_t *)((buf + (y + r) * 3840u + 1u) | 0x40000000u);
                         uint8_t *d = row + r * 1920u;
                         for (uint32_t x = 0; x < 1920u; x++) d[x] = src[2u * x];
                         if (y + r >= Yc && y + r < Yc + Hc) { for (uint32_t x = 0; x < 1920u; x += 4u) cs[x >> 2] += (uint32_t)d[x] + d[x + 1u] + d[x + 2u] + d[x + 3u];
                                          for (uint32_t x = 0; x + 8u <= Xc; x += 8u) { sl += d[x]; nl++; }
                                          for (uint32_t x = Xc + Wc + 8u; x < 1920u; x += 8u) { sr += d[x]; nr++; } }
                         else if (!((y + r) & 7u)) for (uint32_t x = 0; x < 1920u; x += 16u) { sp += d[x]; np++; } }   /* mimo radky platna (nad i pod) */
                     FIO_WriteFile(f, row, 8u * 1920u); }
                 FIO_CloseFile(f); }
        int fb_ok = 0; char fb[40]; fb[0] = 0;
        if (row && hd && dph == 1u) {
            snprintf(fb, sizeof(fb), "ML/LOGS/X5HB_%d_%dA.RAW", (int)x5t_w, (int)(x5t_rec & 0xFFFFu));
            FILE *g = fio_create(fb); uint8_t *bv = bmp_vram();
            if (g && bv) { for (int y = BMP_H_MINUS; y < BMP_H_PLUS; y += 8) {
                               for (int r = 0; r < 8; r++) { const uint8_t *src = bv + BM(BMP_W_MINUS, y + r); for (int x = 0; x < BMP_TOTAL_WIDTH; x++) row[r * BMP_TOTAL_WIDTH + x] = src[x]; }
                               FIO_WriteFile(g, row, 8u * (uint32_t)BMP_TOTAL_WIDTH); }
                           fb_ok = 1; }
            if (g) FIO_CloseFile(g);
            {   char fi[40]; snprintf(fi, sizeof(fi), "ML/LOGS/X5HI_%d_%dA.RAW", (int)x5t_w, (int)(x5t_rec & 0xFFFFu));   /* FX522: i idle buffer BMP (FX520/521: idle cerny ⇔ obraz HDMI skryty — hypoteza) */
                FILE *gi = fio_create(fi); uint8_t *bi = bmp_vram_idle();
                if (gi && bi) for (int y = BMP_H_MINUS; y < BMP_H_PLUS; y += 8) {
                    for (int r = 0; r < 8; r++) { const uint8_t *src = bi + BM(BMP_W_MINUS, y + r); for (int x = 0; x < BMP_TOTAL_WIDTH; x++) row[r * BMP_TOTAL_WIDTH + x] = src[x]; }
                    FIO_WriteFile(gi, row, 8u * (uint32_t)BMP_TOTAL_WIDTH); }
                if (gi) FIO_CloseFile(gi); }
        }
        /* souhrn: sloupce platna po 4 px (prumer Y v radcich platna) — tmave skupiny (Y < 4), prvni tmava zleva, prumer platna bez kraje, poslednich 16 px */
        int ndark = 0, fdark = -1; uint32_t mid = 0, edge = 0, nm = 0, ne = 0;
        if (row && f) {
            for (uint32_t k = (Xc + 3u) >> 2; k < ((Xc + Wc) >> 2) && k < 480u; k++) {   /* jen cele skupiny uvnitr platna (c0 >= 0) */
                const uint32_t m = cs[k] / (4u * Hc), c0 = (k << 2) - Xc;
                if (m < 4u) { ndark++; if (fdark < 0) fdark = (int)c0; }
                if (c0 + 16u >= Wc) { edge += m; ne++; } else { mid += m; nm++; }
            }
        }
        if (row) free(row);
        static char b[420]; snprintf(b, sizeof(b), "t=%d X5HC vypis %s %s z %x%s%s | %d %dx%d platno %dx%d@%d,%d a1 %d | tma %d od %d | Y platno %d kraj %d | mimo L %d P %d N/P %d\n",
                              (int)now, ph, f ? fn : "NEJDE", (unsigned)buf, fb_ok ? " + " : "", fb_ok ? fb : "", (int)x5t_w, (int)(x5t_rec >> 16), (int)(x5t_rec & 0xFFFFu), (int)Wc, (int)Hc, (int)Xc, (int)Yc, (int)e3_done,
                              ndark, fdark, nm ? (int)(mid / nm) : -1, ne ? (int)(edge / ne) : -1,
                              nl ? (int)(sl / nl) : -1, nr ? (int)(sr / nr) : -1, np ? (int)(sp / np) : -1);
        x5h_put(b);
    }
}
static void m0_tick(uint32_t now)   /* rl_task 10×/s */
{
    x5t0_on = (&crop_preset_index && (crop_preset_index == 3 || crop_preset_index == 5)) ? 1u : 0u;   /* X5T0: 3.3K vybrany; CZ1: + 3.5K (pasivni zaznam) */
    x5_te2_tick();   /* X5T1 (pred hradly M0: bezi i bez debug zaznamu) */
    x5h_ptick();     /* X5HC: umisteni platna HDMI po brane */
    x5z_ztest();     /* X5HZ: 1× Z-test EDMAC (pred ozbrojenim ztrojeni) */
    x5z_tick();      /* X5HZ: geometrie kopie na hranici restartu */
    x5h_tick(now);   /* X5H: pojistka HDMI, log, vypis platna (krok 1) */
    lvfix_te2w = x5t_w;   /* FX178 */
    lvfix_ld_ok = (ld_fire_on && lvfix_on && pset_armed && lv_dispsize == 1 && !LV_PAUSED) ? 1 : 0;   /* BPP1: plna sada prepro FIRE; FX194 paka ld_fire_on */
    lvfix_te2rec = x5t_rec;   /* FX193 */
    x5_wm = x5_act();   /* X5T12 R2: rezim pro engio hak a kopii (10×/s) */
    x5d_watch();        /* X5T16: strazce 1-shot */
    x5d_file();         /* X5T16: osa do X5D1SHOT.TXT */
    a1_ticks();         /* a1 automat, kryt a1c, GD1, KIB, R4, FX297, FX168 */
    if (!x5k_sem && (x5_wm == 3283u || x5_wm == 3284u)) x5k_need();   /* X5AT: odlozeny kick i pri rucni volbe */
    if ((x5_wm == 3273u || x5_wm == 1636u || x5_o4(x5_wm)) && !x5cp_alive) {   /* CZ3: + 1799 */   /* FX185: + O4 */   /* X5T10 + FX172: uloha az pri pouziti (3273 / a1T 1636) */
        if (!x5cp_sem) { x5cp_done = create_named_semaphore("lvfix_x5cd", 0); x5cp_sem = create_named_semaphore("lvfix_x5cp", 0); }
        r5cp_lock_get();   /* FX232: zamek kanalu 0x21/0x1D + spojeni 6 (jako ML memcpy, jine kanaly) */
        if (x5cp_sem && x5cp_done) { x5cp_quit = 0; x5cp_busy = 0; x5cp_alive = 1; kp_cur = kp_want; task_create("lvfix_x5cp", (int)kp_cur, 0x1000, x5cp_task, 0); }   /* FX254: priorita podle ramene sezeni */
    }
    if (x5cp_alive && x5_wm != 3273u && x5_wm != 1636u && !x5_o4(x5_wm)) {   /* FX172: mimo rezim ≥ 2 s a bez rozpracovane kopie ⇒ uloha skonci (slot zpet); rl_task po vypinaci sem nejde */
        if (!x5cp_off_t) x5cp_off_t = now | 1u;
        else if (now - x5cp_off_t >= 2000u && !x5cp_busy && !x5cp_quit) { x5cp_quit = 1; x5cp_nq++; give_semaphore(x5cp_sem); }
    } else x5cp_off_t = 0;   /* X5T10: uloha az pri 1. pouziti */
    x5_hist_tick();  /* X5T1b: okno histogramu kazdy tik (novy ctx po restartu LV) */
    x5_bars_tick(now);   /* X5T2: cerne pruhy */
    x5r_tick(now);       /* X5T2b: osa prechodu */
    x5bb_tick(now);      /* X5T5: Bilal Black_Bar (jen s volbou) */
    cz0_tick(now);       /* CZ0: pasivni recon 3.5K (CENTER_Z) */
    og2_tick(now);       /* OG2: nahled open gate / anam. fullres (paka og2_en, lvfix_og.inc) */
    og0_tick(now);       /* OG0: pasivni recon open gate / anam. fullres (29.10.) */
    cz5_tick(now);       /* CZ5: vzorkovac sumu RAW (3.3K i 3.5K, nativ i a1) */
    x0_tick(now);        /* X0: pasivni recon UHD / 4K / 3K vys. (crop_czw) */
    if (!M0_ON || !DBG(DBG_M0) || !lv || LV_PAUSED || RECORDING || gui_menu_shown() || ser_on || ps.on) { m0_since = 0; return; }
    uint32_t r6 = (uint32_t)shamem_read(0xC0F06804u), key = r6 ^ (lv_dispsize == 10 ? 0x80000000u : 0u) ^ (x5_act() * 0x9E3779B1u) ^ ((&crop_x5_bb && crop_x5_bb) ? 0x00800000u : 0u) ^ (x5_act() >= 3270u ? (x5_ph() + 1u) << 24 : 0u)
                 ^ (m0_tb(r6) ? ((uint32_t)shamem_read(0xC0F06014u) & 0xFFFFu) << 4 : 0u);   /* HFRR: 3x3 x1 — kazdy Frame rate (timer B) vlastni zaznam */   /* X5T9: faze; FX4: x10; X5T2b: KAZDA sirka vlastni zaznam; X5T5: s Black_Bar zvlast */
    if (key != m0_cur) { m0_cur = key; m0_since = now ? now : 1u; return; }
    { static uint32_t x5o_since = 0; if (m0_since && now - m0_since >= 2000u && x5o_since != m0_since && x5t0_on) { x5o_since = m0_since; x5_out1_hash(0); } }   /* X5T1c: 1. vzorek ~1 s pred zapisem */
    if (!m0_since || now - m0_since < 3000u) return;
    if (&crop_x5_bb && crop_x5_bb && x5_act() == 3264u && (!x5bb_n || now - x5bb_t < 3000u)) return;   /* X5T5: zaznam + vypis az po Black_Bar */
    for (int i = 0; i < m0_nseen; i++) if (m0_seen[i] == key) return;
    if (m0_nseen >= M0_SEEN || !fio_ok()) return;
    m0_seen[m0_nseen++] = key;
    m0_write(r6, now);
}
