/* Film grain for still JPEGs: decode, add Fujifilm-style grain, re-encode within a byte budget.
 * Portable C99, freestanding (no libc, no heap): callers provide every buffer.
 */
#ifndef ZVGRAIN_H
#define ZVGRAIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fujifilm Grain Effect modes. */
typedef enum {
    ZVG_OFF = 0,
    ZVG_WEAK_SMALL = 1,
    ZVG_WEAK_LARGE = 2,
    ZVG_STRONG_SMALL = 3,
    ZVG_STRONG_LARGE = 4,
} zvg_mode;

typedef enum {
    ZVG_APPLIED = 0,
    ZVG_SKIPPED_OFF,
    ZVG_SKIPPED_UNSUPPORTED, /* not baseline 8-bit YCbCr, unknown mode, or MPF images inside */
    ZVG_SKIPPED_CORRUPT,     /* header parsed but the entropy-coded data does not decode */
    ZVG_SKIPPED_TOO_LARGE,   /* not even the lowest allowed quality (78) fits the budget */
    ZVG_SKIPPED_NO_MEMORY,   /* scratch smaller than zvg_scratch_bytes() */
} zvg_status;

#define ZVG_TILE_DIM 256
#define ZVG_TILE_BYTES (ZVG_TILE_DIM * ZVG_TILE_DIM)
#define ZVG_TILE_WORK_BYTES (ZVG_TILE_BYTES * 2u * sizeof(int32_t))

/* Builds the seamless 256x256 grain texture once; `work` needs ZVG_TILE_WORK_BYTES. */
void zvg_init_tile(uint8_t tile[ZVG_TILE_BYTES], void *work);

/* Scratch bytes zvg_apply() needs for this JPEG and budget; 0 if the JPEG is unsupported. */
size_t zvg_scratch_bytes(const uint8_t *jpeg, size_t len, size_t budget);

/* Adds grain to the JPEG in `jpeg[0..len)` and rewrites it in place when the result fits in
 * `budget` bytes (budget <= buffer capacity). On any status other than ZVG_APPLIED the buffer
 * is left untouched. `*out_len` receives the new length (or `len`), `*quality` the encoder
 * quality used (or 0). APPn segments (EXIF, thumbnail) are kept.
 */
zvg_status zvg_apply(uint8_t *jpeg, size_t len, size_t budget, zvg_mode mode, uint32_t seed,
                     const uint8_t tile[ZVG_TILE_BYTES], void *scratch, size_t scratch_len,
                     size_t *out_len, int *quality);

#ifdef __cplusplus
}
#endif

#endif /* ZVGRAIN_H */
