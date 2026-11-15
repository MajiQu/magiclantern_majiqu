/* Lossless raw compression */

#ifndef _lossless_h_
#define _lossless_h_

/* to be called before anything else; 1 = success */
int lossless_init();
/* lvfix FX321: cas HW konce posledni komprese (CBR, us | 1) a hak volany hned po TTL_Start (kontext volajici ulohy) */
extern volatile uint32_t lossless_cbr_t;
extern void (*lossless_started_hook)(void);
/* RB1 (15.11., memory research_2026_11_14_rozpocet_snimku A §5 M1 / B §5 K-O0): kroky posledni komprese, jen kdyz lossless_seg_on (lvfix: klip REC
 * s nahledem a debug kit): [0] po TTL_Prepare, [1] pred TTL_Start, [2] po TTL_Start, [3] po take_semaphore (probuzeni po CBR), [4] po TTL_Stop (us),
 * [5] W = TTL_Prepare cekal v zamku (LockEntry [2] = semafor cekani [R FF295494]), [6] poradi (+1 na konci), [7] run_prio ulohy v ocasu (readback FS5) */
extern volatile uint32_t lossless_seg[8];
extern volatile uint32_t lossless_seg_on;

/* returns output size if successful, negative on error */
int lossless_compress_raw(struct raw_info * raw_info, struct memSuite * output_memsuite);

/* compress a rectangle cropped from a source buffer */
/* similar to edmac_copy_rectangle */
int lossless_compress_raw_rectangle(
    struct memSuite * dst_suite, void * src,
    int src_width, int src_x, int src_y,
    int width, int height
);

int lossless_decompress_raw(
    struct memSuite * src, void * dst,
    int width, int height,
    int output_bpp
);


#endif
