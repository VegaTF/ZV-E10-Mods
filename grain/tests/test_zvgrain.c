/* Host tests for zvgrain. Usage: test_zvgrain [camera JPEG as saved on the SD card] [output folder]
 * Without a camera JPEG only the synthetic-frame tests run.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/zvgrain.h"
#include "fp_jpeg.h"

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...)                                              \
    do {                                                              \
        checks++;                                                     \
        if (!(cond)) {                                                \
            failures++;                                               \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);             \
            printf(__VA_ARGS__);                                      \
            printf("\n");                                             \
        }                                                             \
    } while (0)

#define FIRST_MODE ZVG_WEAK_SMALL
#define LAST_MODE ZVG_STRONG_LARGE
#define MAX_MEAN_LUMA_SHIFT 2.0
#define BEST_QUALITY 92
#define LOWEST_QUALITY 78

static const char *MODE_FILES[] = {"", "weak_small.jpg", "weak_large.jpg", "strong_small.jpg", "strong_large.jpg"};

typedef struct {
    uint8_t *data;
    size_t len;
} blob;

static uint8_t tile[ZVG_TILE_BYTES];
static const char *output_dir = NULL;

static blob read_file(const char *path) {
    blob b = {NULL, 0};
    FILE *f = fopen(path, "rb");
    if (!f) return b;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b.data = malloc((size_t)n);
    b.len = fread(b.data, 1, (size_t)n, f);
    fclose(f);
    return b;
}

static void write_output(const char *name, blob b) {
    if (!output_dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", output_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(b.data, 1, b.len, f);
    fclose(f);
}

static blob copy_of(blob src) {
    blob b = {malloc(src.len), src.len};
    memcpy(b.data, src.data, src.len);
    return b;
}

static int same_bytes(blob a, blob b) {
    return a.len == b.len && memcmp(a.data, b.data, a.len) == 0;
}

static uint32_t read32(const uint8_t *p, int little) {
    return little ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
                  : (uint32_t)p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24;
}

static uint16_t read16(const uint8_t *p, int little) {
    return little ? (uint16_t)(p[0] | p[1] << 8) : (uint16_t)(p[1] | p[0] << 8);
}

/* Fixture prep: the primary image of an SD-card file, using its MPF index (CIPA DC-007).
 * The camera holds this image in its own buffer, apart from the preview. */
static blob main_image_of(blob file) {
    size_t pos = 2;
    while (pos + 4 <= file.len && file.data[pos] == 0xFF && file.data[pos + 1] != 0xDA) {
        size_t seg = 2u + ((size_t)file.data[pos + 2] << 8 | file.data[pos + 3]);
        if (file.data[pos + 1] == 0xE2 && memcmp(file.data + pos + 4, "MPF", 4) == 0) {
            const uint8_t *tiff = file.data + pos + 8;
            int little = tiff[0] == 'I';
            const uint8_t *ifd = tiff + read32(tiff + 4, little);
            for (uint16_t i = 0, n = read16(ifd, little); i < n; ++i) {
                const uint8_t *entry = ifd + 2 + 12 * i;
                if (read16(entry, little) == 0xB002) {
                    const uint8_t *first = tiff + read32(entry + 8, little);
                    blob main = {file.data, read32(first + 4, little)};
                    return copy_of(main);
                }
            }
        }
        pos += seg;
    }
    return copy_of(file);
}

typedef struct {
    uint8_t *y;
    int width;
    int height;
    int stride;
} luma_plane;

static luma_plane decode_luma(blob jpeg) {
    luma_plane l = {NULL, 0, 0, 0};
    fp_jpeg_info_t info;
    if (fp_jpeg_probe(jpeg.data, jpeg.len, &info) != 0) return l;
    l.stride = (info.width + 15) & ~15;
    size_t rows = (size_t)((info.height + 15) & ~15);
    l.y = malloc((size_t)l.stride * rows);
    uint8_t *c = malloc((size_t)l.stride * rows);
    fp_jdec_ctx_t *ctx = malloc(sizeof(fp_jdec_ctx_t));
    if (fp_jpeg_decode(jpeg.data, jpeg.len, l.y, l.stride, c, l.stride, ctx, &info) == 0) {
        l.width = info.width;
        l.height = info.height;
    }
    free(c);
    free(ctx);
    return l;
}

static double mean_luma(const luma_plane *l) {
    double sum = 0.0;
    for (int row = 0; row < l->height; ++row)
        for (int col = 0; col < l->width; ++col) sum += l->y[(size_t)row * l->stride + col];
    return sum / ((double)l->width * l->height);
}

/* Concatenated APPn and COM segments, in file order, up to the first SOF/SOS. */
static blob metadata_segments(blob jpeg) {
    blob out = {malloc(jpeg.len), 0};
    size_t pos = 2;
    while (pos + 4 <= jpeg.len && jpeg.data[pos] == 0xFF) {
        uint8_t marker = jpeg.data[pos + 1];
        if (marker == 0xDA || marker == 0xC0) break;
        size_t seg = 2u + ((size_t)jpeg.data[pos + 2] << 8 | jpeg.data[pos + 3]);
        if ((marker >= 0xE0 && marker <= 0xEF) || marker == 0xFE) {
            memcpy(out.data + out.len, jpeg.data + pos, seg);
            out.len += seg;
        }
        pos += seg;
    }
    return out;
}

typedef struct {
    zvg_status status;
    blob out; /* the buffer after the call, `len` = reported length */
    int quality;
} result;

/* Runs zvg_apply on a copy of `photo` inside a buffer of `budget` bytes (at least photo.len). */
static result run(blob photo, size_t budget, zvg_mode mode, uint32_t seed) {
    result r;
    r.out.data = malloc(budget);
    memcpy(r.out.data, photo.data, photo.len);
    size_t need = zvg_scratch_bytes(photo.data, photo.len, budget);
    void *scratch = need ? malloc(need) : NULL;
    r.quality = -1;
    r.status = zvg_apply(r.out.data, photo.len, budget, mode, seed, tile, scratch, need, &r.out.len, &r.quality);
    free(scratch);
    return r;
}

static void expect_untouched(result r, blob photo, zvg_status expected) {
    CHECK(r.status == expected, "status %d, expected %d", r.status, expected);
    CHECK(r.out.len == photo.len && r.quality == 0, "out_len %zu quality %d", r.out.len, r.quality);
    CHECK(memcmp(r.out.data, photo.data, photo.len) == 0, "bytes changed");
}

/* ---- Synthetic frames: always run ---- */

static void test_non_jpeg_is_unsupported(void) {
    printf("non-JPEG input and unknown modes are unsupported\n");
    uint8_t png[64] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    blob input = {png, sizeof png};
    result r = run(input, input.len, ZVG_WEAK_SMALL, 1u);
    expect_untouched(r, input, ZVG_SKIPPED_UNSUPPORTED);
    free(r.out.data);
    CHECK(zvg_scratch_bytes(png, sizeof png, sizeof png) == 0, "scratch for non-JPEG");
    r = run(input, input.len, (zvg_mode)9, 1u);
    expect_untouched(r, input, ZVG_SKIPPED_UNSUPPORTED);
    free(r.out.data);
}

typedef struct {
    double hf_energy; /* mean squared horizontal+vertical first difference of the residual */
    double lag4;      /* residual autocorrelation at four pixels: higher means coarser grain */
} grain_stats;

/* Statistics of (grained - original) luma over the centre half of the frame. */
static grain_stats residual_stats(const luma_plane *orig, blob out) {
    grain_stats g = {0.0, 0.0};
    luma_plane o = decode_luma(out);
    CHECK(o.width == orig->width && o.height == orig->height, "output does not decode");
    if (o.width != orig->width) return g;
    double sum_sq = 0.0, sum_lag = 0.0, sum_diff = 0.0;
    size_t n = 0;
    for (int y = orig->height / 4; y < orig->height * 3 / 4; ++y) {
        for (int x = orig->width / 4; x < orig->width * 3 / 4; ++x) {
            size_t i = (size_t)y * orig->stride + x;
            double r = (double)o.y[i] - orig->y[i];
            double right = (double)o.y[i + 1] - orig->y[i + 1];
            double down = (double)o.y[i + orig->stride] - orig->y[i + orig->stride];
            double far = (double)o.y[i + 4] - orig->y[i + 4];
            sum_sq += r * r;
            sum_lag += r * far;
            sum_diff += (right - r) * (right - r) + (down - r) * (down - r);
            n++;
        }
    }
    g.hf_energy = sum_diff / (double)n;
    g.lag4 = sum_sq > 0.0 ? sum_lag / sum_sq : 0.0;
    free(o.y);
    return g;
}

/* Flat 4:2:2 frame at quality 100: the residual after grain is then grain alone. */
static blob flat_grey_jpeg(int width, int height, uint8_t luma) {
    size_t plane = (size_t)width * (size_t)height;
    uint8_t *y = malloc(plane);
    uint8_t *c = malloc(plane);
    memset(y, luma, plane);
    memset(c, 128, plane);
    blob b = {malloc(plane), 0};
    fp_jenc_ctx_t *enc = malloc(sizeof(fp_jenc_ctx_t));
    b.len = fp_jpeg_encode(y, width, c, width, width, height, 0, 100, NULL, 0, b.data, plane, enc);
    free(enc);
    free(y);
    free(c);
    return b;
}

static void test_modes_differ_like_fuji_grain(void) {
    printf("Strong is rougher than Weak; Large is coarser than Small (flat grey frame)\n");
    blob flat = flat_grey_jpeg(3008, 2000, 118);
    CHECK(flat.len > 0, "synthetic frame did not encode");
    luma_plane orig = decode_luma(flat);
    grain_stats st[LAST_MODE + 1];
    for (int mode = FIRST_MODE; mode <= LAST_MODE; ++mode) {
        result r = run(flat, 3008u * 2000u * 2u, (zvg_mode)mode, 5u);
        CHECK(r.status == ZVG_APPLIED, "mode %d status %d", mode, r.status);
        st[mode] = residual_stats(&orig, r.out);
        printf("  %-16s hf energy %6.2f  lag-4 corr %.3f\n", MODE_FILES[mode], st[mode].hf_energy, st[mode].lag4);
        free(r.out.data);
    }
    CHECK(st[ZVG_STRONG_SMALL].hf_energy > 1.5 * st[ZVG_WEAK_SMALL].hf_energy, "strong small not rougher");
    CHECK(st[ZVG_STRONG_LARGE].hf_energy > 1.5 * st[ZVG_WEAK_LARGE].hf_energy, "strong large not rougher");
    CHECK(st[ZVG_WEAK_LARGE].lag4 > st[ZVG_WEAK_SMALL].lag4 + 0.1, "weak large not coarser");
    CHECK(st[ZVG_STRONG_LARGE].lag4 > st[ZVG_STRONG_SMALL].lag4 + 0.1, "strong large not coarser");
    free(orig.y);
    free(flat.data);
}

/* ---- Camera JPEG ---- */

static void test_sd_file_with_preview_is_left_alone(blob file) {
    printf("a file that also holds its MPF preview is refused, not silently cut\n");
    result r = run(file, file.len, ZVG_WEAK_SMALL, 1u);
    expect_untouched(r, file, ZVG_SKIPPED_UNSUPPORTED);
    free(r.out.data);
}

static void test_off_leaves_jpeg_identical(blob photo) {
    printf("off leaves the JPEG identical\n");
    result r = run(photo, photo.len, ZVG_OFF, 1u);
    expect_untouched(r, photo, ZVG_SKIPPED_OFF);
    free(r.out.data);
}

static void test_every_mode_keeps_frame_quality_and_metadata(blob photo) {
    printf("every mode: same frame, best quality, metadata byte for byte, grain added\n");
    luma_plane before = decode_luma(photo);
    CHECK(before.width > 0, "fixture does not decode");
    double before_mean = mean_luma(&before);
    blob meta_before = metadata_segments(photo);
    CHECK(meta_before.len > 1000, "fixture has only %zu metadata bytes", meta_before.len);
    for (int mode = FIRST_MODE; mode <= LAST_MODE; ++mode) {
        result r = run(photo, photo.len, (zvg_mode)mode, 7u);
        CHECK(r.status == ZVG_APPLIED, "mode %d status %d", mode, r.status);
        CHECK(r.out.len > 0 && r.out.len <= photo.len, "mode %d out_len %zu", mode, r.out.len);
        CHECK(r.quality == BEST_QUALITY, "mode %d quality %d", mode, r.quality);
        CHECK(!same_bytes(r.out, photo), "mode %d output equals input", mode);
        luma_plane after = decode_luma(r.out);
        CHECK(after.width == before.width && after.height == before.height, "mode %d size %dx%d", mode,
              after.width, after.height);
        double after_mean = after.width ? mean_luma(&after) : 0.0;
        CHECK(after_mean > before_mean - MAX_MEAN_LUMA_SHIFT && after_mean < before_mean + MAX_MEAN_LUMA_SHIFT,
              "mode %d mean luma %.2f vs %.2f", mode, after_mean, before_mean);
        blob meta_after = metadata_segments(r.out);
        CHECK(same_bytes(meta_before, meta_after), "mode %d metadata changed", mode);
        printf("  %-16s %zu -> %zu bytes at q%d, mean luma %.2f -> %.2f\n", MODE_FILES[mode], photo.len, r.out.len,
               r.quality, before_mean, after_mean);
        write_output(MODE_FILES[mode], r.out);
        free(meta_after.data);
        free(after.y);
        free(r.out.data);
    }
    free(meta_before.data);
    free(before.y);
}

static void test_tight_budget_steps_down_one_quality(blob photo) {
    printf("a budget just below the best-quality result steps down one quality, no further\n");
    result best = run(photo, photo.len, ZVG_STRONG_SMALL, 2u);
    CHECK(best.status == ZVG_APPLIED && best.quality == BEST_QUALITY, "baseline status %d q%d", best.status,
          best.quality);
    size_t budget = best.out.len - 1;
    free(best.out.data);
    blob work = copy_of(photo);
    size_t need = zvg_scratch_bytes(work.data, work.len, budget);
    void *scratch = malloc(need);
    size_t out_len = 0;
    int quality = -1;
    zvg_status st = zvg_apply(work.data, work.len, budget, ZVG_STRONG_SMALL, 2u, tile, scratch, need, &out_len,
                              &quality);
    CHECK(st == ZVG_APPLIED, "status %d", st);
    CHECK(quality < BEST_QUALITY && quality > LOWEST_QUALITY, "quality %d", quality);
    CHECK(out_len <= budget, "out_len %zu over budget %zu", out_len, budget);
    printf("  budget %zu -> %zu bytes at q%d\n", budget, out_len, quality);
    free(scratch);
    free(work.data);
}

static void test_budget_below_lowest_quality_is_too_large(blob photo) {
    printf("a budget no allowed quality fits is skipped and leaves the JPEG untouched\n");
    blob work = copy_of(photo);
    size_t budget = 64u * 1024u;
    size_t need = zvg_scratch_bytes(work.data, work.len, budget);
    void *scratch = malloc(need);
    size_t out_len = 0;
    int quality = -1;
    zvg_status st = zvg_apply(work.data, work.len, budget, ZVG_STRONG_SMALL, 1u, tile, scratch, need, &out_len,
                              &quality);
    CHECK(st == ZVG_SKIPPED_TOO_LARGE, "status %d", st);
    CHECK(out_len == photo.len && quality == 0, "out_len %zu quality %d", out_len, quality);
    CHECK(same_bytes(work, photo), "bytes changed");
    free(scratch);
    free(work.data);
}

static void test_truncated_scan_is_corrupt_and_untouched(blob photo) {
    printf("a truncated scan is rejected and left untouched\n");
    blob half = {photo.data, photo.len / 2};
    result r = run(half, half.len, ZVG_WEAK_SMALL, 1u);
    expect_untouched(r, half, ZVG_SKIPPED_CORRUPT);
    free(r.out.data);
}

static void test_small_scratch_is_no_memory(blob photo) {
    printf("scratch below zvg_scratch_bytes is refused\n");
    blob work = copy_of(photo);
    size_t need = zvg_scratch_bytes(work.data, work.len, work.len);
    CHECK(need > 0, "scratch size 0");
    void *scratch = malloc(need - 1);
    size_t out_len = 0;
    int quality = -1;
    zvg_status st = zvg_apply(work.data, work.len, work.len, ZVG_WEAK_SMALL, 1u, tile, scratch, need - 1,
                              &out_len, &quality);
    CHECK(st == ZVG_SKIPPED_NO_MEMORY, "status %d", st);
    CHECK(same_bytes(work, photo), "bytes changed");
    free(scratch);
    free(work.data);
}

static void test_seed_controls_the_pattern(blob photo) {
    printf("the same seed repeats the pattern, another seed changes it\n");
    result a = run(photo, photo.len, ZVG_WEAK_SMALL, 11u);
    result b = run(photo, photo.len, ZVG_WEAK_SMALL, 11u);
    result c = run(photo, photo.len, ZVG_WEAK_SMALL, 12u);
    CHECK(same_bytes(a.out, b.out), "same seed differs");
    CHECK(!same_bytes(a.out, c.out), "different seeds give identical output");
    free(a.out.data);
    free(b.out.data);
    free(c.out.data);
}

int main(int argc, char **argv) {
    void *tile_work = malloc(ZVG_TILE_WORK_BYTES);
    zvg_init_tile(tile, tile_work);
    free(tile_work);

    test_non_jpeg_is_unsupported();
    test_modes_differ_like_fuji_grain();
    if (argc < 2) {
        printf("SKIP: no camera JPEG given; real-photo tests not run\n");
    } else {
        blob file = read_file(argv[1]);
        if (!file.data) {
            printf("cannot read %s\n", argv[1]);
            return 2;
        }
        if (argc > 2) output_dir = argv[2];
        blob photo = main_image_of(file);
        CHECK(photo.len < file.len, "fixture has no MPF preview after the main image");
        test_sd_file_with_preview_is_left_alone(file);
        test_off_leaves_jpeg_identical(photo);
        test_every_mode_keeps_frame_quality_and_metadata(photo);
        test_tight_budget_steps_down_one_quality(photo);
        test_budget_below_lowest_quality_is_too_large(photo);
        test_truncated_scan_is_corrupt_and_untouched(photo);
        test_small_scratch_is_no_memory(photo);
        test_seed_controls_the_pattern(photo);
        free(photo.data);
        free(file.data);
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
