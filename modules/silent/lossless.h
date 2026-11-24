/* Lossless raw compression */

#ifndef _lossless_h_
#define _lossless_h_

/* to be called before anything else; 1 = success */
int lossless_init();
/* hardware end time of the last compression (completion callback, us | 1; 0 = none yet) and a hook called right after
 * TTL_Start (in the context of the compressing task) */
extern volatile uint32_t lossless_cbr_t;
extern void (*lossless_started_hook)(void);
/* Debug kit timing taps (set only by the lvdbg module; 0 in release): called in the compressing task at each step of a compression.
 * PREPARED: after TTL_Prepare, arg = LockEntry wait semaphore (non-zero = TTL_Prepare waited for the lock); START: arg = start time (us);
 * STARTED: after TTL_Start; WOKEN: after the completion semaphore; STOPPED: after TTL_Stop; DONE: after TTL_Finish. Must only store and return. */
enum { LOSSLESS_STAGE_PREPARED, LOSSLESS_STAGE_START, LOSSLESS_STAGE_STARTED, LOSSLESS_STAGE_WOKEN, LOSSLESS_STAGE_STOPPED, LOSSLESS_STAGE_DONE };
extern void (*lossless_stage_hook)(int stage, uint32_t arg);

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
