// included in zebra.c
// always use cropmarkS in plural

static void bvram_mirror_clear();
static void clrscr_mirror();

static void cropmark_cache_update_signature();
static int cropmark_cache_is_valid();
static void default_movie_cropmarks();
static void black_bars();

void cropmark_clear_cache();

static struct bmp_file_t * cropmarks = 0;

static CONFIG_INT( "crop.enable", crop_enabled, 0);  // index of crop file
static CONFIG_INT( "crop.index", crop_index, 0); // index of crop file
static CONFIG_INT( "crop.movieonly", cropmark_movieonly, 0);
static CONFIG_INT("crop.playback", cropmarks_play, 0);
static CONFIG_INT("crop.border", cropmarks_border, 0);   /* KIB GD2 (user 28.10.): sedy 1 px okraj oblasti zaznamu volitelny, vychozi VYP */
/* KIB BAR1 (user 24.11.: „black bary bychom simulovat nemeli, obraz nastavit tak, aby nebylo potreba; kdyz preci jen potreba, tak solid cerne;
 * pruhledne jen lista pod ML overlayem“; memory project_rozhodnuti_black_bary_nesimulovat_2026_11_24): plocha mimo obdelnik zaznamu ve vychozich movie
 * cropmarks 0 Black = solid (idx 02), 1 Clear = bez barvy (jen priznak 0x80 v zrcadle: zebry/peaking jen v obraze). Dim (idx 03, KIB UI1 01.11.) pryc —
 * prekreslil se driv nez nahled ⇒ pruhledne pruhy nove geometrie pres stary obraz (16:9 → 2.46). Novy klic: stara hodnota 1 = Dim by se cetla jako Clear.
 * Obdelnik z naseho nahledu (lvfix, mlv_lite ⇒ kib_crop_rect_is_image) ma letterbox (radky) cerny primo v obraze ⇒ tam nic (jen maska 0x80);
 * sloupce mimo zaznam (2.46 / 16:9 bez Fit, zaznam uzsi nez obraz) Outside frame — lvfix mask_tick je s GD ON nekresli (FX299). */
static CONFIG_INT("crop.outside.v2", cropmarks_outside, 0);
static int kib_rect_img = 0;   /* BAR1: 1 = obdelnik zaznamu je z naseho nahledu (radky mimo nej jsou cerne primo v YUV) */
static int cropmarks_outside_color() { return cropmarks_outside == 0 ? COLOR_BLACK : 0; }
/* KIB HF1: konfigurace cropmarks do logu lvfix GD1 (bit 0 enable, 1 Record frame, 2-3 Outside frame 0 Black 1 Clear, 4 movie only, 5 obdelnik = nas nahled) */
int kib_cropmarks_cfg(void) { return (crop_enabled ? 1 : 0) | (cropmarks_border ? 2 : 0) | ((cropmarks_outside & 3) << 2) | (cropmark_movieonly ? 16 : 0) | (kib_rect_img ? 32 : 0); }

static int cropmark_cache_dirty = 1;
static int crop_dirty = 0; // redraw cropmarks after some time (unit: 0.1s)

static int cropmarks_x = -1;
static int cropmarks_y = -1;

void crop_set_dirty(int value)
{
    crop_dirty = MAX(crop_dirty, value);
}

/* KIB HF2 (user 05.11. FX491/FX492: na HDMI „vychyleny ramecek“ s kotvou vlevo nahore pri prepinani orezu; „pokud bychom ho neuměli fixnout,
 * tak dáme pryč při externím monitoru“): na HDMI 1080 bez ZNAMEHO obdelniku zaznamu (lvfix: sada H2 se prave usazuje / FX489 bez sady) default
 * cropmarks NIC nekresli — zadna plocha mimo (Dim/Black), zadny Record frame, zadny priznak 0x80 (zebry vsude); False color / black_bars_50D
 * dostanou prazdny obdelnik. Nastavuje lvfix (rl_task, jen RAM). LCD (hdmi_code 0) beze zmeny. */
static int kib_crop_hide = 0;
static int kib_crop_hide_n = 0;
void kib_cropmarks_hide_set(int on) { on = !!on; if (on != kib_crop_hide) { kib_crop_hide = on; kib_crop_hide_n++; crop_set_dirty(1); } }
int kib_cropmarks_hide_count(void) { return kib_crop_hide_n; }
static int kib_crop_hidden(void) { return hdmi_code >= 5 && kib_crop_hide; }
/* KIB BAR1: mlv_lite refresh_cropmarks — 1 = obdelnik je z naseho nahledu (lvfix_gd_rect), 0 = geometrie RAW / reset; zmena ⇒ prekreslit */
void kib_crop_rect_is_image(int on) { on = !!on; if (on != kib_rect_img) { kib_rect_img = on; crop_set_dirty(1); } }

static int is_valid_cropmark_filename(char* filename)
{
    int n = strlen(filename);
    if ((n > 4) && (streq(filename + n - 4, ".BMP") || streq(filename + n - 4, ".bmp")) && (filename[0] != '.') && (filename[0] != '_'))
        return 1;
    return 0;
}

#define MAX_CROP_NAME_LEN 15
#define MAX_CROPMARKS 9
static int num_cropmarks = 0;
static int cropmarks_initialized = 0;
static char cropmark_names[MAX_CROPMARKS][MAX_CROP_NAME_LEN];

// Cropmark sorting code contributed by Nathan Rosenquist
static void sort_cropmarks()
{
    int i = 0;
    int j = 0;
    
    char aux[MAX_CROP_NAME_LEN];
    
    for (i=0; i<num_cropmarks; i++)
    {
        for (j=i+1; j<num_cropmarks; j++)
        {
            if (strcmp(cropmark_names[i], cropmark_names[j]) > 0)
            {
                strcpy(aux, cropmark_names[i]);
                strcpy(cropmark_names[i], cropmark_names[j]);
                strcpy(cropmark_names[j], aux);
            }
        }
    }
}

static void find_cropmarks()
{
    struct fio_file file;
    struct fio_dirent * dirent = FIO_FindFirstEx( "ML/CROPMKS/", &file );
    if( IS_ERROR(dirent) )
    {
        NotifyBox(2000, "ML/CROPMKS dir missing\n"
                        "Please copy all ML files!" );
        return;
    }
    int k = 0;
    do {
        if (file.mode & ATTR_DIRECTORY) continue; // is a directory
        if (is_valid_cropmark_filename(file.name))
        {
            if (k >= MAX_CROPMARKS)
            {
                NotifyBox(2000, "TOO MANY CROPMARKS (max=%d)", MAX_CROPMARKS);
                break;
            }
            snprintf(cropmark_names[k], MAX_CROP_NAME_LEN, "%s", file.name);
            k++;
        }
    } while( FIO_FindNextEx( dirent, &file ) == 0);
    FIO_FindClose(dirent);
    num_cropmarks = k;
    sort_cropmarks();
    cropmarks_initialized = 1;
}

static void reload_cropmark()
{
    int i = crop_index;
    static int old_i = -1;
    if (i == old_i) return; 
    old_i = i;
    //~ bmp_printf(FONT_LARGE, 0, 100, "reload crop: %d", i);

    if (cropmarks)
    {
        void* old_crop = cropmarks;
        cropmarks = 0;
        free(old_crop);
    }

    cropmark_clear_cache();
    
    if (!num_cropmarks) return;
    i = COERCE(i, 0, num_cropmarks-1);
    char bmpname[100];
    snprintf(bmpname, sizeof(bmpname), "ML/CROPMKS/%s", cropmark_names[i]);
    cropmarks = bmp_load(bmpname,1);
    if (!cropmarks) bmp_printf(FONT_LARGE, 0, 50, "LOAD ERROR %d:%s   ", i, bmpname);
}

static void
crop_toggle( void* priv, int sign )
{
    crop_index = MOD(crop_index + sign, num_cropmarks);
    //~ reload_cropmark(crop_index);
    crop_set_dirty(10);
}

static MENU_UPDATE_FUNC(crop_display)
{
    int index = crop_index;
    index = COERCE(index, 0, num_cropmarks-1);
    if (crop_enabled) MENU_SET_VALUE(
         num_cropmarks ? cropmark_names[index] : "N/A"
    );
    if (cropmark_movieonly && !is_movie_mode())
        MENU_SET_WARNING(MENU_WARN_NOT_WORKING, "Cropmarks are configured only for movie mode");
}

static MENU_UPDATE_FUNC(crop_display_submenu)
{
    int index = crop_index;
    index = COERCE(index, 0, num_cropmarks-1);
    MENU_SET_NAME(
        "Bitmap (%d/%d)",
         index+1, num_cropmarks
    );
    MENU_SET_VALUE(
        "%s",
         num_cropmarks ? cropmark_names[index] : "N/A"
    );

    if (info->can_custom_draw)
    {
        int h = 170;
        int w = h * 720 / 480;
        //~ int xc = 360 - w/2;
        int xc = 400;
        int yc = info->y + font_large.height * 3 + 10;
        BMP_LOCK( reload_cropmark(); )
        bmp_fill(0, xc, yc, w, h);
        BMP_LOCK( bmp_draw_scaled_ex(cropmarks, xc, yc, w, h, 0); )
        bmp_draw_rect(COLOR_WHITE, xc, yc, w, h);
    }
    
    MENU_SET_ICON(MNI_DICE, (num_cropmarks<<16) + index);
}

static struct menu_entry cropmarks_menu[] = {
    {
        .name = "Cropmarks",
        .priv = &crop_enabled,
        .update    = crop_display,
        .max = 1,
        .help = "Cropmarks or custom grids for framing.",
        .depends_on = DEP_GLOBAL_DRAW,
        .submenu_width = 710,
        .submenu_height = 250,
        .children =  (struct menu_entry[]) {
            {
                .name = "Bitmap",
                .priv = &crop_index, 
                .select = crop_toggle,
                .update    = crop_display_submenu,
                .icon_type = IT_DICE,
                .help = "You can draw your own cropmarks in Paint.",
            },
            {
                .name = "Show in photo mode",
                .priv = &cropmark_movieonly, 
                .max = 1,
                .choices = (const char *[]) {"ON", "OFF"},
                .help = "Cropmarks are mostly used in movie mode.",
            },
            {
                .name = "Show in PLAY mode",
                .priv = &cropmarks_play, 
                .max = 1,
                .help = "You may also have cropmarks in Playback mode.",
            },
            {
                .name = "Outside frame",
                .priv = &cropmarks_outside,
                .max = 1,
                .choices = CHOICES("Black", "Clear"),
                .help = "Where LiveView shows more than is recorded: Black or Clear.",
                .help2 = "Our previews show only the recorded frame. Zebras stay inside.",
            },
            {
                .name = "Record frame",
                .priv = &cropmarks_border,
                .max = 1,
                .help = "Thin gray line around the recorded area (Global Draw ON).",
                .help2 = "Shown after the next redraw (close the menu).",
            },
            MENU_EOL
        },
    },
};

static void cropmark_draw_from_cache()
{
    uint8_t* B = bmp_vram();
    uint8_t* M = get_bvram_mirror();
    get_yuv422_vram();
    ASSERT(B);
    ASSERT(M);
    
    for (int i = os.y0; i < os.y_max; i++)
    {
        for (int j = os.x0; j < os.x_max; j++)
        {
            uint8_t p = B[BM(j,i)];
            uint8_t m = M[BM(j,i)];
            if (!(m & 0x80)) continue;
            if (!(m & 0x7F)) continue;   /* KIB UI1: pruhledna cropmark (Clear) nema co kreslit — jinak by mazala pozadi ML listy (idx 03) */
            if (p != 0 && p != 0x14 && p != 0x3 && p != m) continue;
            B[BM(j,i)] = m & ~0x80;
            #ifdef CONFIG_500D
            asm("nop");
            asm("nop");
            asm("nop");
            asm("nop");
            #endif
        }
    }
}

void cropmark_clear_cache()
{
#ifdef FEATURE_CROPMARKS
    BMP_LOCK(
        /* clear focus peaking, zebras, but leave the old cropmark */
        clrscr_mirror();
        
        /* default_movie_cropmarks needs the old cropmark info, for incremental redrawing */
        /* e.g. if the cropmark shifts a little, it won't redraw the entire thing */
        /* so don't delete it */
        //~ bvram_mirror_clear();
        
        /* fill bvram_mirror with new cropmarks */
        /* note: cropmark pixels are identified in mirror by 0x80 */
        /* this flag does not get transferred to real screen; it's only for mirror */
        default_movie_cropmarks();
    )
#endif
}

static int cropmarks_last_drawn_x = -1;
static int cropmarks_last_drawn_y = -1;

static void cropmarks_clear_last_frame()
{
    if (cropmarks_last_drawn_x != -1 && cropmarks_last_drawn_y != -1)
    {
        int x1 = (cropmarks_last_drawn_x >> 16);
        int x2 = (cropmarks_last_drawn_x & 0xFFFF);
        int y1 = (cropmarks_last_drawn_y >> 16);
        int y2 = (cropmarks_last_drawn_y & 0xFFFF);
        bmp_draw_rect(0, x1, y1, x2-x1, y2-y1);
        bmp_draw_rect(0, x1-1, y1-1, x2-x1+2, y2-y1+2);
        //~ draw_line(x1,y1,x2,y2,0);
        //~ draw_line(x1,y2,x2,y1,0);
        cropmarks_last_drawn_x = -1;
        cropmarks_last_drawn_y = -1;
    }
}

/* only for bitmap cropmarks: if there are any overriden cropmarks, show where they are */
static void cropmarks_draw_frame()
{
    if (cropmarks_x != -1 && cropmarks_y != -1)
    {
        int x1 = (cropmarks_x >> 16);
        int x2 = (cropmarks_x & 0xFFFF);
        int y1 = (cropmarks_y >> 16);
        int y2 = (cropmarks_y & 0xFFFF);
        bmp_draw_rect(COLOR_GRAY(70), x1, y1, x2-x1, y2-y1);
        bmp_draw_rect(COLOR_BLACK, x1-1, y1-1, x2-x1+2, y2-y1+2);
        //~ draw_line(x1,y1,x2,y2,COLOR_RED);
        //~ draw_line(x1,y2,x2,y1,COLOR_RED);
        cropmarks_last_drawn_x = cropmarks_x;
        cropmarks_last_drawn_y = cropmarks_y;
    }
}

static int cropmarks_last_x = -1;
static int cropmarks_last_y = -1;

static int cropmarks_frame_changed()    /* changed since last call to cropmarks_frame_save */
{
    return (cropmarks_last_x != cropmarks_x) || (cropmarks_last_y != cropmarks_y);
}

static void cropmarks_frame_save()
{
    cropmarks_last_x = cropmarks_x;
    cropmarks_last_y = cropmarks_y;
}

static int should_use_default_cropmarks()
{
    return 
        (!crop_enabled) ||
        (cropmark_movieonly && !is_movie_mode() && lv);
}


static void 
cropmark_draw()
{
    if (!get_global_draw()) return;

    get_yuv422_vram(); // just to refresh VRAM params
    clear_lv_afframe_if_dirty();

    #ifdef FEATURE_GHOST_IMAGE
    if (transparent_overlay && !transparent_overlay_hidden && !PLAY_MODE)
    {
        show_overlay();
        zoom_overlay_dirty = 1;
        cropmark_cache_dirty = 1;
    }
    #endif
    crop_dirty = 0;

    reload_cropmark(); // reloads only when changed

    if (cropmarks_frame_changed())
    {
        cropmarks_clear_last_frame();
    }

    // this is very fast
    if (cropmark_cache_is_valid())
    {
        clrscr_mirror();
        cropmark_draw_from_cache();
        //~ bmp_printf(FONT_MED, 50, 50, "crop cached");
        //~ info_led_blink(5, 10, 10);
        goto end;
    }

    if (should_use_default_cropmarks())
    {
        // Cropmarks disabled (or not shown in this mode)
        // Generate and draw default cropmarks
        cropmark_cache_update_signature();
        cropmark_clear_cache();
        cropmark_draw_from_cache();
        //~ info_led_blink(5,50,50);
        goto end;
    }
    
    if (cropmarks) 
    {
        // Cropmarks enabled, but cache is not valid
        if (!lv) msleep(500); // let the bitmap buffer settle, otherwise ML may see black image and not draw anything (or draw half of cropmark)
        clrscr_mirror(); // clean any remaining zebras / peaking
        cropmark_cache_update_signature();
        bvram_mirror_clear();

        if (hdmi_code >= 5 && is_pure_play_movie_mode())
        {   // exception: cropmarks will have some parts of them outside the screen
            bmp_draw_scaled_ex(cropmarks, BMP_W_MINUS+1, BMP_H_MINUS - 50, 960, 640, bvram_mirror);
        }
        else
            bmp_draw_scaled_ex(cropmarks, os.x0, os.y0, os.x_ex, os.y_ex, bvram_mirror);
        //~ info_led_blink(5,50,50);
        //~ bmp_printf(FONT_MED, 50, 50, "crop regen");
        goto end;
    }

end:

    if (!should_use_default_cropmarks() && !kib_crop_hidden())   /* KIB HF2 */
    {
        /* bitmap cropmarks and overriden default cropmarks? show a simple rectangle */
        cropmarks_draw_frame();
    }
    cropmarks_frame_save();
    cropmark_cache_dirty = 0;
    zoom_overlay_dirty = 1;
    crop_dirty = 0;
}

static int cropmark_cache_sig = 0;

static int cropmark_cache_get_signature()
{
    get_yuv422_vram(); // update VRAM params if needed
    int sig = 
        (
            should_use_default_cropmarks() 
                ? (cropmarks_x * 1601 + cropmarks_y * 481)          /* default cropmarks: they get burned in the bvram mirror */
                : (crop_index * 13579 + crop_enabled * 14567)       /* bitmap cropmarks: only the bitmap gets burned in the bvram mirror */
        )
        + (hdmi_code + EXT_MONITOR_RCA) * 315 +                     /* force redraw when changing display type (LCD, HDMI, SD) */
        os.x0*811 + os.y0*467 + os.x_ex*571 + os.y_ex*487 +         /* force redraw when bitmap parameters changed */
        (is_movie_mode() ? 113 : 0) + video_mode_resolution * 8765 /* force redraw when video resolution changed, or when switching between video and photo mode */
        + cropmarks_outside * 7919                                  /* KIB UI1: prekreslit po zmene Outside frame */
        + (hdmi_code >= 5 ? cropmarks_border * 6151 : 0)            /* KIB HF2 (user 05.11. FX491: Record frame OFF ⇒ sede cary „furt zustavaji“): volba
                                                                     * Record frame chybela v podpisu ⇒ cache platna, kreslilo se ze stareho zrcadla. Zatim jen HDMI
                                                                     * (LCD bit-identicke); na LCD stejna chyba — odbrzdit bez brany je samostatne rozhodnuti. */
        + kib_crop_hidden() * 3571;                                 /* KIB HF2: skryti na HDMI (obdelnik neznamy) ⇒ prekreslit */
    return sig;
}

static void cropmark_cache_update_signature()
{
    cropmark_cache_sig = cropmark_cache_get_signature();
}

static int cropmark_cache_is_valid()
{
    if (cropmark_cache_dirty) return 0; // some other ML task asked for redraw
    if (hdmi_code >= 5 && PLAY_MODE) return 0; // unusual geometry - better force full redraw every time
    
    int sig = cropmark_cache_get_signature(); // video mode changed => needs redraw
    if (cropmark_cache_sig != sig) return 0;
    
    return 1; // everything looks alright
}

static void
cropmark_redraw()
{
    if (!cropmarks_initialized) return;
    if (gui_menu_shown()) return; 
    if (!zebra_should_run() && !PLAY_OR_QR_MODE) return;
    if (digic_zoom_overlay_enabled()) return;
    BMP_LOCK(
        cropmark_draw(); 
    )
}

#if 0
void draw_cropmark_area()
{
    get_yuv422_vram();
    bmp_draw_rect(COLOR_BLUE, os.x0, os.y0, os.x_ex, os.y_ex);
    draw_line(os.x0, os.y0, os.x_max, os.y_max, COLOR_BLUE);
    draw_line(os.x0, os.y_max, os.x_max, os.y0, COLOR_BLUE);
    
    bmp_draw_rect(COLOR_RED, HD2BM_X(0), HD2BM_Y(0), HD2BM_DX(vram_hd.width), HD2BM_DY(vram_hd.height));
    draw_line(HD2BM_X(0), HD2BM_Y(0), HD2BM_X(vram_hd.width), HD2BM_Y(vram_hd.height), COLOR_RED);
    draw_line(HD2BM_X(0), HD2BM_Y(vram_hd.height), HD2BM_X(vram_hd.width), HD2BM_Y(0), COLOR_RED);
}

void show_apsc_crop_factor()
{
    int x_ex_crop = os.x_ex * 10/16;
    int y_ex_crop = os.y_ex * 10/16;
    int x_off = (os.x_ex - x_ex_crop)/2;
    int y_off = (os.y_ex - y_ex_crop)/2;
    bmp_draw_rect(COLOR_WHITE, os.x0 + x_off, os.y0 + y_off, x_ex_crop, y_ex_crop);
    bmp_draw_rect(COLOR_BLACK, os.x0 + x_off + 1, os.y0 + y_off + 1, x_ex_crop - 2, y_ex_crop - 2);
}
#endif

static void black_bars()
{
    if (!get_global_draw()) return;
    if (!is_movie_mode()) return;
    if (video_mode_resolution > 1) return; // these are only for 16:9
    int i,j;
    uint8_t * const bvram = bmp_vram();
    get_yuv422_vram();
    ASSERT(bvram);
    for (i = os.y0; i < MIN(os.y_max+1, BMP_H_PLUS); i++)
    {
        if (i < os.y0 + os.off_169 || i > os.y_max - os.off_169)
        {
            int newcolor = (i < os.y0 + os.off_169 - 2 || i > os.y_max - os.off_169 + 2) ? COLOR_BLACK : COLOR_BG;
            for (j = os.x0; j < os.x_max; j++)
            {
                if (bvram[BM(j,i)] == COLOR_BG)
                    bvram[BM(j,i)] = newcolor;
            }
        }
    }
}

static void FAST default_movie_cropmarks()
{
    if (!get_global_draw()) return;
    if (!lv) return;
    if (!is_movie_mode())
    {
        /* no default cropmarks in photo mode */
        bvram_mirror_clear();
        return;
    }
    
    int x,y;
    uint8_t * const bvram = bmp_vram();
    if (!bvram) return;
    uint8_t * const bvram_mirror = get_bvram_mirror();
    get_yuv422_vram();
    if (!bvram_mirror) return;

    int crop_x = cropmarks_x;
    int crop_y = cropmarks_y;
    const int out_color = cropmarks_outside_color();   /* BAR1: Black / Clear (Dim pryc) */
    const int hide = kib_crop_hidden();                 /* KIB HF2: HDMI bez znameho obdelniku ⇒ nic outside (stare pixely se smazou inkrementalne) */

    if(crop_x == -1 || crop_y == -1)
    {
        /* BAR1: obdelnik zaznamu neznamy ⇒ zadne simulovane Canon 16:9 / 4:3 pruhy (upstream default) — cela plocha obrazu, nic mimo */
        crop_x = (os.x0 << 16) | os.x_max;
        crop_y = (os.y0 << 16) | os.y_max;
    }
    
    /*
        doesn't work with HDMI, please fix that, I don't have it
    */
    for (y = os.y0; y < MIN(os.y_max+1, BMP_H_PLUS); y++)
    {
        int x1 = (crop_x >> 16);
        int x2 = (crop_x & 0xFFFF);
        int y1 = (crop_y >> 16);
        int y2 = (crop_y & 0xFFFF);
        
        bool draw = (y < y1 || y > y2);
        
        for (x = os.x0; x < os.x_max; x++)
        {
            int newcolor = 0;
            int newcolor_with_flag = 0;
            int outside = !hide && (draw || (x < x1 || x > x2));
            if (outside)
            {
                /* default cropmarks are black (KIB UI1: Black / Dim / Clear, cropmarks_outside) */
                /* border pixels should be brighter, to be visible in dark */
                /* KIB GD2 (user 27.10.: „tenky ramecek kolem celeho obrazu“ pri GD ON = tento okraj; s GD1 je obdelnik cely nas nahled)
                 * ⇒ jen s volbou Cropmarks → Record frame (vychozi VYP) */
                int border = cropmarks_border && (x > x1-2 && x < x2+2 && y > y1-2 && y < y2+2);
                /* BAR1b (audit 24.11.: lvfix mask_tick s GD ON boky mimo zaznam nekresli, FX299 ⇒ spoleha na tuto plochu): obdelnik z naseho nahledu ⇒
                 * radky nad / pod obrazem nic (letterbox je cerny primo v obraze — zadny problik pri prepnuti 16:9 ⇄ 2.46), sloupce mimo zaznam solid Black */
                const int rows_only = kib_rect_img && !(x < x1 || x > x2);
                newcolor = border ? COLOR_GRAY(70) : rows_only ? 0 : out_color;
            }

            if (outside)
            {
                /* prevent zebras from drawing here (KIB UI1: i pri Clear, kde newcolor = 0) */
                newcolor_with_flag = newcolor | 0x80;
            }

            int idx = BM(x,y);
            if (newcolor_with_flag != bvram_mirror[idx])
            {
                /* anything changed? */
                
                if (newcolor != bvram[idx] && (bvram_mirror[idx] & 0x80) && ((bvram_mirror[idx] & ~0x80) == bvram[idx]))
                {
                    /* pixel from the old cropmark? clear from the main screen too */
                    /* otherwise, cropmark_draw_from_cache will ignore those */
                    /* note: we could clear the entire screen, but redrawing everything looks ugly; incremental redraws look better */
                    bvram[idx] = 0;
                }
                
                bvram_mirror[idx] = newcolor_with_flag;
            }
        }
    }
}

void set_movie_cropmarks(int x, int y, int w, int h)
{
    if (kib_hdmi_full_on())
    {
        /* KIB HF1: obraz H2 na HDMI az ke krajum (2.46 = BMP -120..839) ⇒ bez 1px okraje, proti BMP mezim (ne os: os se
         * prepocita az pri dalsim get_yuv422_vram, mezitim by obdelnik oriznul do stareho os ⇒ Dim pres boky obrazu) */
        x = COERCE(x, BMP_W_MINUS, BMP_W_PLUS-1);
        w = COERCE(w, 0, BMP_W_PLUS-1 - x);
    }
    else
    {
        x = COERCE(x, os.x0+1, os.x_max-1);
        w = COERCE(w, 0, os.x_max-2 - x);
    }
    y = COERCE(y, os.y0+2, os.y_max-2);
    h = COERCE(h, 0, os.y_max-4 - y);
    cropmarks_x = (x << 16) | (x + w);
    cropmarks_y = (y << 16) | (y + h);
}

void reset_movie_cropmarks()
{
    cropmarks_x = cropmarks_y = -1;
}

/* KIB FC3 (user 28.10.: po navratu z menu „cele black bary ruzove“ = False color pres bary, dokud maska vyrezu chybi): obdelnik zaznamu pro FC;
 * 0 = neni nastaven (FC kresli jako ML pres cely obraz) */
int get_movie_cropmarks_rect(int * x1, int * x2, int * y1, int * y2)
{
    if (kib_crop_hidden()) { *x1 = *x2 = os.x0; *y1 = *y2 = os.y0; return 1; }   /* KIB HF2: znamy, ale prazdny ⇒ FC nic, black_bars_50D nekresli pruhy */
    if (cropmarks_x == -1 || cropmarks_y == -1) return 0;
    *x1 = cropmarks_x >> 16; *x2 = cropmarks_x & 0xFFFF;
    *y1 = cropmarks_y >> 16; *y2 = cropmarks_y & 0xFFFF;
    return 1;
}

static void cropmark_step()
{
    /* cropmark frame changed and nobody asked for update? force an update now (once per second) */
    /* food for thought: could this replace the entire crop_set_dirty thingie? */
    static int aux = 0;
    if (!crop_dirty && should_run_polling_action(RECORDING ? 500 : 100, &aux) && cropmarks_frame_changed())
    {
        crop_dirty = 1;
    }

    if (crop_dirty && lv && zebra_should_run())
    {
        crop_dirty--;
        
        //~ bmp_printf(FONT_MED, 50, 100, "crop: cache=%d dirty=%d ", cropmark_cache_is_valid(), crop_dirty);

        // if cropmarks are disabled, we will still draw default cropmarks (fast)
        if (should_use_default_cropmarks()) 
            crop_dirty = MIN(crop_dirty, 2);
        
        // if cropmarks are cached, we can redraw them fast
        if (cropmark_cache_is_valid() && !should_draw_zoom_overlay() && !get_halfshutter_pressed())
            crop_dirty = MIN(crop_dirty, 2);
            
        if (crop_dirty == 0)
            cropmark_redraw();
    }
}
