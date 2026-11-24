/* crop_rec_tapi.h — testovaci rozhrani crop_rec pro modul lvtest (T2 „varianta jako menu“, jen RAM).
 *
 * Smer zavislosti: lvtest -> crop_rec, nikdy naopak. crop_rec exportuje pro test JEDINY symbol crop_get_tapi(); lvtest ho ma jako weak
 * (bez crop_rec nebo pri jine verzi = 0 ⇒ dotcene kroky se vynechaji). Volby se nastavuji stejnou cestou jako v menu Crop mood
 * (cm_sync / restart LV), nic se neuklada do configu; navrat voleb usera = restore(). Bez lvtest se nic z toho nevola.
 * Verze: pridavat jen na konec struktury a zvysit CROP_TAPI_VER. */
#ifndef CROP_REC_TAPI_H
#define CROP_REC_TAPI_H

#define CROP_TAPI_VER 1

struct crop_tapi {
    int ver;
    int  (*t2set)(int mode, int pi);       /* rezim (0 OFF / 1 1x3 / 2 3x3 / 3 1x1) + radek tabulky jako menu; mode -1 = volby usera zpet */
    int  (*t2opt)(int key, int val);       /* volba jako menu (1 3x3 Frame rate id, 2 5.8K Frame rate, 3 5.8K Preview, 4 2K Preview); readback, -1 = neplatne */
    void (*t2fr)(int id);                  /* radek 3x3 Frame rate (23.976 / 25 / 39) pro dalsi prepis 3x3 crop_mood_play 2 | 0x1000; -1 = vychozi */
    void (*prevset)(int fr);               /* Preview 3.3K/3K/2.8K/2.5K jako menu (2 Half, 3 Full, 4 Centre; 0x100.. rodina CENTER_Z); sada od dalsiho restartu LV */
    void (*restore)(void);                 /* volby usera zpet (Resolution / Aspect ratio mlv_lite, Preview, radek T2) — konec i preruseni testu */
    int  (*pending)(void);                 /* zvoleny rezim jeste neaplikovan (bezici LV jine nez volby) */
    int  (*rec_dims)(int *w, int *h);      /* rozmery zaznamu efektivniho rezimu z tabulek (0 = neznamy) */
    int  (*p11_eff)(void);                 /* efektivni preset 1x1 (config / prepis), -1 = LV neni 1x1 */
    int  (*push_bits)(void);               /* push nahledu za REC v EV podle analog. bitu (0 = 14 b) */
    const volatile uint32_t *push_n;       /* pocet REC s pushem C0F42744 (od zapnuti) */
    const volatile int *h1n;               /* pocet seznamu rezimu 1x3 od zapnuti (HEAD1, info) */
};

const struct crop_tapi *crop_get_tapi(int ver);

#endif
