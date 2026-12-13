/* Film grain for still JPEGs. Grain texture and blend ported from FilmPost
 * (prism-research, MIT, see vendor/filmpost/README.md).
 */
#include "zvgrain.h"

#include "fp_jpeg.h"
#include "zvgrain_presets.h"

/* Encoder qualities tried in order until the result fits the byte budget; the floor keeps the
 * result near Sony's Fine/Extra Fine, below it the frame is left without grain. */
static const int QUALITY_LADDER[] = {92, 85, 78};
#define QUALITY_STEPS ((int)(sizeof(QUALITY_LADDER) / sizeof(QUALITY_LADDER[0])))
/* Tile texels per pixel = TILE_SPAN_Q16 / (width * scale_q8 / 256), in Q16 (FilmPost constant). */
#define TILE_SPAN_Q16 (256u * 5200u * 115u)
#define MIN_STEP_Q16 4096u        /* at most 16 pixels per texel */
#define MAX_STEP_Q16 (128u << 16) /* at most 128 texels per pixel */

#define TILE_SHIFT 8u
#define TILE_MASK (ZVG_TILE_DIM - 1u)
#define COARSE_MASK (ZVG_TILE_DIM / 2u - 1u) /* the coarse noise layer is half the tile size */
#define TILE_MIN 24 /* keeps rare noise peaks from producing isolated black or white specks */
#define TILE_MAX 232
#define TILE_POS_MASK 0x00FFFFFFu /* random tile origin, in Q8 texels */

/* Outcome of one decode -> grain -> encode pass. */
typedef enum { PASS_FITS, PASS_TOO_LARGE, PASS_CORRUPT } pass_result;

static uint32_t hash2d(uint32_t x, uint32_t y) {
    uint32_t h = (x * 0x9E3779B1u) ^ (y * 0x85EBCA77u) ^ 0xC2B2AE3Du;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

static int32_t hash_byte(uint32_t x, uint32_t y) {
    return (int32_t)(hash2d(x, y) >> 24) - 128;
}

/* Fine white noise mixed with a 2x coarser layer, then a 3x3 box filter: clustered, film-like. */
void zvg_init_tile(uint8_t tile[ZVG_TILE_BYTES], void *work) {
    int32_t *raw = (int32_t *)work;
    int32_t *filtered = raw + ZVG_TILE_BYTES;

    for (uint32_t y = 0u; y < ZVG_TILE_DIM; ++y) {
        uint32_t cy0 = y >> 1, cy1 = (cy0 + 1u) & COARSE_MASK;
        int32_t fy = (int32_t)(y & 1u);
        for (uint32_t x = 0u; x < ZVG_TILE_DIM; ++x) {
            uint32_t cx0 = x >> 1, cx1 = (cx0 + 1u) & COARSE_MASK;
            int32_t fx = (int32_t)(x & 1u);
            int32_t c0 = hash_byte(cx0, cy0) * (2 - fx) + hash_byte(cx1, cy0) * fx;
            int32_t c1 = hash_byte(cx0, cy1) * (2 - fx) + hash_byte(cx1, cy1) * fx;
            int32_t coarse = (c0 * (2 - fy) + c1 * fy + 2) >> 2;
            int32_t sum = hash_byte(x, y) * 2 + coarse;
            /* Signed division by 3 without a libgcc call. */
            raw[y * ZVG_TILE_DIM + x] = (int32_t)(((int64_t)sum * 0x55555556LL) >> 32) - (sum >> 31);
        }
    }

    int64_t total = 0;
    for (int y = 0; y < ZVG_TILE_DIM; ++y) {
        for (int x = 0; x < ZVG_TILE_DIM; ++x) {
            int32_t s = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    s += raw[((y + dy) & TILE_MASK) * ZVG_TILE_DIM + ((x + dx) & TILE_MASK)];
            /* 3x3 box mean (/9) with FilmPost's 11/4 contrast gain: s * 11 / 36. */
            int32_t v = s >= 0 ? (int32_t)fp_udiv((uint32_t)(s * 11), 36u)
                               : -(int32_t)fp_udiv((uint32_t)(-s * 11), 36u);
            filtered[y * ZVG_TILE_DIM + x] = v;
            total += v;
        }
    }
    int32_t mean = total >= 0 ? (int32_t)(total / ZVG_TILE_BYTES) : -(int32_t)((-total) / ZVG_TILE_BYTES);
    for (size_t i = 0; i < ZVG_TILE_BYTES; ++i) {
        int32_t v = 128 + filtered[i] - mean;
        tile[i] = (uint8_t)(v < TILE_MIN ? TILE_MIN : v > TILE_MAX ? TILE_MAX : v);
    }
}

static uint8_t clamp_u8(int32_t v) {
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* BT.601 full range, as Sony and JFIF encode. */
static void ycbcr_to_rgb(uint8_t y, uint8_t cb, uint8_t cr, uint8_t rgb[3]) {
    int32_t cbs = (int32_t)cb - 128, crs = (int32_t)cr - 128;
    rgb[0] = clamp_u8(y + ((359 * crs + 128) >> 8));
    rgb[1] = clamp_u8(y - ((88 * cbs + 183 * crs + 128) >> 8));
    rgb[2] = clamp_u8(y + ((454 * cbs + 128) >> 8));
}

static void rgb_to_ycbcr(const uint8_t rgb[3], uint8_t *y, uint8_t *cb, uint8_t *cr) {
    int32_t r = rgb[0], g = rgb[1], b = rgb[2];
    *y = clamp_u8((77 * r + 150 * g + 29 * b + 128) >> 8);
    *cb = clamp_u8(128 + ((-43 * r - 85 * g + 128 * b + 128) >> 8));
    *cr = clamp_u8(128 + ((128 * r - 107 * g - 21 * b + 128) >> 8));
}

/* Tile row at a fractional (Q8) vertical position, linearly interpolated. */
static void grain_row(const uint8_t *tile, uint32_t y_q8, uint8_t out[ZVG_TILE_DIM]) {
    uint32_t y0 = (y_q8 >> 8) & TILE_MASK, y1 = (y0 + 1u) & TILE_MASK, fy = y_q8 & 255u;
    const uint8_t *r0 = tile + (y0 << TILE_SHIFT), *r1 = tile + (y1 << TILE_SHIFT);
    for (int i = 0; i < ZVG_TILE_DIM; ++i)
        out[i] = (uint8_t)((r0[i] * (256u - fy) + r1[i] * fy + 128u) >> 8);
}

typedef struct {
    const zvg_preset *preset;
    const uint8_t *tile;
    const uint32_t *x_q8; /* tile column (Q8) per image column */
    uint32_t oy_q16;
    uint32_t step_q16;
    int width;
    int is_420;
} grain_job;

/* Same luma-weighted, mid-symmetric delta on R, G and B; chroma re-averaged per subsampled block. */
static void grain_strip(const grain_job *job, uint8_t *ys, uint8_t *cs, int stride, int y_start, int rows_h) {
    int y_step = job->is_420 ? 2 : 1;
    uint8_t g_rows[2][ZVG_TILE_DIM];
    for (int y = 0; y < rows_h; y += y_step) {
        int rows = (job->is_420 && y + 1 < rows_h) ? 2 : 1;
        uint8_t *crow = cs + (size_t)(job->is_420 ? y >> 1 : y) * (size_t)stride;
        uint8_t *yrow[2];
        for (int sy = 0; sy < rows; ++sy) {
            yrow[sy] = ys + (size_t)(y + sy) * (size_t)stride;
            grain_row(job->tile, (job->oy_q16 + (uint32_t)(y_start + y + sy) * job->step_q16) >> 8, g_rows[sy]);
        }
        for (int x = 0; x < job->width; x += 2) {
            int cols = x + 1 < job->width ? 2 : 1;
            uint8_t cb = crow[x], cr = crow[x + 1];
            uint32_t sum_cb = 0u, sum_cr = 0u, n = 0u;
            for (int sy = 0; sy < rows; ++sy) {
                for (int sx = 0; sx < cols; ++sx) {
                    int px = x + sx;
                    uint8_t rgb[3];
                    ycbcr_to_rgb(yrow[sy][px], cb, cr, rgb);
                    uint32_t xq = job->x_q8[px];
                    uint32_t x0 = (xq >> 8) & TILE_MASK, x1 = (x0 + 1u) & TILE_MASK, fx = xq & 255u;
                    int32_t grain = (int32_t)((g_rows[sy][x0] * (256u - fx) + g_rows[sy][x1] * fx + 128u) >> 8) - 128;
                    uint32_t luma = (54u * rgb[0] + 183u * rgb[1] + 18u * rgb[2] + 128u) >> 8;
                    int32_t weight = job->preset->weight[luma > 255u ? 255u : luma];
                    for (int c = 0; c < 3; ++c) {
                        int32_t headroom = rgb[c] < 128u ? rgb[c] : 255 - rgb[c];
                        rgb[c] = clamp_u8(rgb[c] + ((grain * weight * headroom) >> 16));
                    }
                    uint8_t oy, ocb, ocr;
                    rgb_to_ycbcr(rgb, &oy, &ocb, &ocr);
                    yrow[sy][px] = oy;
                    sum_cb += ocb;
                    sum_cr += ocr;
                    n++;
                }
            }
            /* n is 1, 2 or 4: shift instead of dividing (Cortex-A5 has no divide instruction). */
            uint32_t shift = n == 4u ? 2u : n == 2u ? 1u : 0u;
            uint32_t round = (1u << shift) >> 1;
            crow[x] = (uint8_t)((sum_cb + round) >> shift);
            crow[x + 1] = (uint8_t)((sum_cr + round) >> shift);
        }
    }
}

/* Byte offsets of each scratch region; computed without touching memory. */
typedef struct {
    size_t dec, enc, y_strip, c_strip, x_q8, out, total;
    int stride;
} scratch_plan;

typedef struct {
    fp_jdec_ctx_t *dec;
    fp_jenc_ctx_t *enc;
    uint8_t *y_strip;
    uint8_t *c_strip;
    uint32_t *x_q8;
    uint8_t *out;
    int stride;
} scratch_layout;

static size_t align16(size_t n) {
    return (n + 15u) & ~(size_t)15u;
}

static scratch_plan plan_scratch(const fp_jpeg_info_t *info, size_t budget) {
    scratch_plan p;
    int mcu_h = info->is_420 ? 16 : 8;
    p.stride = (info->width + 15) & ~15;
    p.dec = 0u;
    p.enc = p.dec + align16(sizeof(fp_jdec_ctx_t));
    p.y_strip = p.enc + align16(sizeof(fp_jenc_ctx_t));
    p.c_strip = p.y_strip + align16((size_t)p.stride * (size_t)mcu_h);
    p.x_q8 = p.c_strip + align16((size_t)p.stride * 8u);
    p.out = p.x_q8 + align16((size_t)info->width * sizeof(uint32_t));
    p.total = p.out + align16(budget);
    return p;
}

static scratch_layout place_scratch(const scratch_plan *p, uint8_t *base) {
    scratch_layout l;
    l.dec = (fp_jdec_ctx_t *)(void *)(base + p->dec);
    l.enc = (fp_jenc_ctx_t *)(void *)(base + p->enc);
    l.y_strip = base + p->y_strip;
    l.c_strip = base + p->c_strip;
    l.x_q8 = (uint32_t *)(void *)(base + p->x_q8);
    l.out = base + p->out;
    l.stride = p->stride;
    return l;
}

size_t zvg_scratch_bytes(const uint8_t *jpeg, size_t len, size_t budget) {
    fp_jpeg_info_t info;
    if (fp_jpeg_probe(jpeg, len, &info) != 0) return 0u;
    return plan_scratch(&info, budget).total;
}

/* Grain offsets change with the seed so consecutive shots never share a texture. */
static void place_grain(grain_job *job, uint32_t seed, uint32_t *x_q8) {
    uint32_t denom = ((uint32_t)job->width * job->preset->scale_q8 + 128u) >> 8;
    uint32_t step = fp_udiv(TILE_SPAN_Q16 + (denom >> 1), denom ? denom : 1u);
    job->step_q16 = step < MIN_STEP_Q16 ? MIN_STEP_Q16 : step > MAX_STEP_Q16 ? MAX_STEP_Q16 : step;
    uint32_t h = hash2d(seed, seed * 0x9E3779B9u);
    uint32_t ax = h & TILE_POS_MASK;
    job->oy_q16 = (h >> 8) & TILE_POS_MASK;
    for (int x = 0; x < job->width; ++x) {
        x_q8[x] = ax >> 8;
        ax += job->step_q16;
    }
    job->x_q8 = x_q8;
}

/* One full decode -> grain -> encode pass at one quality. */
static pass_result encode_pass(const uint8_t *jpeg, size_t len, size_t budget, int quality,
                               const fp_jpeg_info_t *info, const scratch_layout *l, const grain_job *job,
                               size_t *size) {
    fp_jpeg_info_t check;
    if (fp_jdec_begin(jpeg, len, l->dec, &check) != 0 || check.width != info->width ||
        check.height != info->height || check.is_420 != info->is_420)
        return PASS_CORRUPT;
    if (fp_jenc_begin(info->width, info->height, info->is_420, quality, info->has_soi, jpeg, len, l->out,
                      budget, l->enc) != 0)
        return PASS_TOO_LARGE;
    int mcu_h = info->is_420 ? 16 : 8;
    for (int my = 0; my < l->dec->mcus_y; ++my) {
        if (fp_jdec_decode_mcu_row(l->dec, my, l->y_strip, l->stride, l->c_strip, l->stride, 0) != 0)
            return PASS_CORRUPT;
        int y_start = my * mcu_h;
        int rows = info->height - y_start < mcu_h ? info->height - y_start : mcu_h;
        grain_strip(job, l->y_strip, l->c_strip, l->stride, y_start, rows);
        if (fp_jenc_encode_mcu_row(l->enc, l->y_strip, l->stride, l->c_strip, l->stride) != 0)
            return PASS_TOO_LARGE;
    }
    *size = fp_jenc_finish(l->enc);
    return *size > 0u && *size <= budget ? PASS_FITS : PASS_TOO_LARGE;
}

static uint32_t read_u32(const uint8_t *p, int little) {
    return little ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
                  : (uint32_t)p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24;
}

static uint32_t read_u16(const uint8_t *p, int little) {
    return little ? (uint32_t)p[0] | (uint32_t)p[1] << 8 : (uint32_t)p[1] | (uint32_t)p[0] << 8;
}

#define MPF_ENTRY_TAG 0xB002u
#define MPF_ENTRY_BYTES 16u

/* True when the APP2 MPF index (CIPA DC-007) places a secondary image, such as the camera's
 * preview, inside jpeg[0..len). Re-encoding would cut it off and leave the index pointing past
 * the end, so such a buffer is left alone. Malformed indexes count as no secondary image. */
static int holds_secondary_image(const uint8_t *jpeg, size_t len) {
    size_t pos = 2u;
    while (pos + 4u <= len && jpeg[pos] == 0xFFu && jpeg[pos + 1u] != 0xDAu) {
        size_t seg = 2u + read_u16(jpeg + pos + 2u, 0);
        if (pos + seg > len) return 0;
        if (jpeg[pos + 1u] == 0xE2u && seg >= 16u && jpeg[pos + 4u] == 'M' && jpeg[pos + 5u] == 'P' &&
            jpeg[pos + 6u] == 'F' && jpeg[pos + 7u] == 0u) {
            const uint8_t *tiff = jpeg + pos + 8u;
            size_t tiff_len = seg - 8u;
            size_t base = pos + 8u;
            int little = tiff[0] == 'I';
            size_t ifd = read_u32(tiff + 4u, little);
            if (ifd + 2u > tiff_len) return 0;
            uint32_t count = read_u16(tiff + ifd, little);
            for (uint32_t i = 0u; i < count && ifd + 2u + 12u * (i + 1u) <= tiff_len; ++i) {
                const uint8_t *tag = tiff + ifd + 2u + 12u * i;
                if (read_u16(tag, little) != MPF_ENTRY_TAG) continue;
                size_t bytes = read_u32(tag + 4u, little);
                size_t at = read_u32(tag + 8u, little);
                if (at > tiff_len || bytes > tiff_len - at) return 0;
                for (size_t e = MPF_ENTRY_BYTES; e + MPF_ENTRY_BYTES <= bytes; e += MPF_ENTRY_BYTES) {
                    size_t offset = read_u32(tiff + at + e + 8u, little);
                    if (offset != 0u && offset < len - base) return 1;
                }
            }
            return 0;
        }
        pos += seg;
    }
    return 0;
}

zvg_status zvg_apply(uint8_t *jpeg, size_t len, size_t budget, zvg_mode mode, uint32_t seed,
                     const uint8_t tile[ZVG_TILE_BYTES], void *scratch, size_t scratch_len,
                     size_t *out_len, int *quality) {
    *out_len = len;
    *quality = 0;
    if (mode == ZVG_OFF) return ZVG_SKIPPED_OFF;
    fp_jpeg_info_t info;
    if (mode < ZVG_WEAK_SMALL || mode > ZVG_STRONG_LARGE || fp_jpeg_probe(jpeg, len, &info) != 0 ||
        holds_secondary_image(jpeg, len))
        return ZVG_SKIPPED_UNSUPPORTED;
    scratch_plan plan = plan_scratch(&info, budget);
    if (!scratch || scratch_len < plan.total) return ZVG_SKIPPED_NO_MEMORY;
    scratch_layout l = place_scratch(&plan, (uint8_t *)scratch);

    grain_job job = {&ZVG_PRESETS[mode - 1], tile, 0, 0u, 0u, info.width, info.is_420};
    place_grain(&job, seed, l.x_q8);
    for (int step = 0; step < QUALITY_STEPS; ++step) {
        size_t size = 0u;
        pass_result pass = encode_pass(jpeg, len, budget, QUALITY_LADDER[step], &info, &l, &job, &size);
        if (pass == PASS_CORRUPT) return ZVG_SKIPPED_CORRUPT;
        if (pass == PASS_FITS) {
            fp_memcpy(jpeg, l.out, size);
            *out_len = size;
            *quality = QUALITY_LADDER[step];
            return ZVG_APPLIED;
        }
    }
    return ZVG_SKIPPED_TOO_LARGE;
}
