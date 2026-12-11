/* Host tests for zvgrain. Usage: test_zvgrain <real camera JPEG>
 * Without an argument the tests that need a real JPEG are skipped.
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

typedef struct {
    uint8_t *data;
    size_t len;
} blob;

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

static blob copy_of(blob src) {
    blob b = {malloc(src.len), src.len};
    memcpy(b.data, src.data, src.len);
    return b;
}

static uint8_t tile[ZVG_TILE_BYTES];
static const char *output_dir = NULL;

typedef struct {
    int ok;
    int width;
    int height;
    double mean_y;
} decoded;

/* Decodes with the same baseline decoder; build.py re-checks written outputs with Pillow. */
static decoded decode(const uint8_t *jpeg, size_t len) {
    decoded r = {0, 0, 0, 0.0};
    fp_jpeg_info_t info;
    if (fp_jpeg_probe(jpeg, len, &info) != 0) return r;
    int stride = (info.width + 15) & ~15;
    int rows = (info.height + 15) & ~15;
    uint8_t *y = malloc((size_t)stride * rows);
    uint8_t *c = malloc((size_t)stride * rows);
    fp_jdec_ctx_t *ctx = malloc(sizeof(fp_jdec_ctx_t));
    if (fp_jpeg_decode(jpeg, len, y, stride, c, stride, ctx, &info) == 0) {
        double sum = 0.0;
        for (int row = 0; row < info.height; ++row)
            for (int col = 0; col < info.width; ++col) sum += y[(size_t)row * stride + col];
        r.ok = 1;
        r.width = info.width;
        r.height = info.height;
        r.mean_y = sum / ((double)info.width * info.height);
    }
    free(y);
    free(c);
    free(ctx);
    return r;
}

static zvg_status apply(blob *work, size_t budget, zvg_mode mode, uint32_t seed, size_t *out_len, int *quality) {
    size_t need = zvg_scratch_bytes(work->data, work->len, budget);
    void *scratch = need ? malloc(need) : NULL;
    zvg_status st = zvg_apply(work->data, work->len, budget, mode, seed, tile, scratch, need, out_len, quality);
    free(scratch);
    return st;
}

static void write_output(const char *name, const uint8_t *data, size_t len) {
    if (!output_dir) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", output_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(data, 1, len, f);
    fclose(f);
}

static void test_off_leaves_jpeg_identical(blob photo) {
    printf("off leaves the JPEG identical\n");
    blob work = copy_of(photo);
    size_t out_len = 0;
    int quality = -1;
    zvg_status st = zvg_apply(work.data, work.len, work.len, ZVG_OFF, 1u, tile, NULL, 0, &out_len, &quality);
    CHECK(st == ZVG_SKIPPED_OFF, "status %d", st);
    CHECK(out_len == photo.len, "out_len %zu", out_len);
    CHECK(quality == 0, "quality %d", quality);
    CHECK(memcmp(work.data, photo.data, photo.len) == 0, "bytes changed");
    free(work.data);
}

static void test_weak_small_adds_grain_within_budget(blob photo) {
    printf("weak small adds grain within the byte budget\n");
    decoded before = decode(photo.data, photo.len);
    CHECK(before.ok, "fixture does not decode");
    blob work = copy_of(photo);
    size_t out_len = 0;
    int quality = 0;
    zvg_status st = apply(&work, photo.len, ZVG_WEAK_SMALL, 7u, &out_len, &quality);
    CHECK(st == ZVG_APPLIED, "status %d", st);
    CHECK(out_len > 0 && out_len <= photo.len, "out_len %zu of budget %zu", out_len, photo.len);
    CHECK(quality >= 60 && quality <= 100, "quality %d", quality);
    CHECK(out_len != photo.len || memcmp(work.data, photo.data, photo.len) != 0, "output equals input");
    decoded after = decode(work.data, out_len);
    CHECK(after.ok, "output does not decode");
    CHECK(after.width == before.width && after.height == before.height, "size %dx%d vs %dx%d",
          after.width, after.height, before.width, before.height);
    CHECK(after.mean_y > before.mean_y - 2.0 && after.mean_y < before.mean_y + 2.0,
          "mean luma %.2f vs %.2f", after.mean_y, before.mean_y);
    printf("  %zu -> %zu bytes at quality %d, mean luma %.2f -> %.2f\n", photo.len, out_len, quality,
           before.mean_y, after.mean_y);
    free(work.data);
}

static void test_tiny_budget_is_too_large_and_untouched(blob photo) {
    printf("a budget no quality fits is skipped and leaves the JPEG untouched\n");
    blob work = copy_of(photo);
    size_t out_len = 0;
    int quality = -1;
    zvg_status st = apply(&work, 64u * 1024u, ZVG_STRONG_SMALL, 1u, &out_len, &quality);
    CHECK(st == ZVG_SKIPPED_TOO_LARGE, "status %d", st);
    CHECK(out_len == photo.len && quality == 0, "out_len %zu quality %d", out_len, quality);
    CHECK(memcmp(work.data, photo.data, photo.len) == 0, "bytes changed");
    free(work.data);
}

static void test_truncated_scan_is_corrupt_and_untouched(blob photo) {
    printf("a truncated scan is rejected and left untouched\n");
    blob work = {malloc(photo.len / 2), photo.len / 2};
    memcpy(work.data, photo.data, work.len);
    size_t out_len = 0;
    int quality = -1;
    zvg_status st = apply(&work, work.len, ZVG_WEAK_SMALL, 1u, &out_len, &quality);
    CHECK(st == ZVG_SKIPPED_CORRUPT, "status %d", st);
    CHECK(memcmp(work.data, photo.data, work.len) == 0, "bytes changed");
    free(work.data);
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
    CHECK(memcmp(work.data, photo.data, photo.len) == 0, "bytes changed");
    free(scratch);
    free(work.data);
}

static void test_non_jpeg_is_unsupported(void) {
    printf("non-JPEG input and unknown modes are unsupported\n");
    uint8_t png[64] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    uint8_t before[64];
    memcpy(before, png, sizeof png);
    size_t out_len = 0;
    int quality = -1;
    zvg_status st = zvg_apply(png, sizeof png, sizeof png, ZVG_WEAK_SMALL, 1u, tile, NULL, 0, &out_len, &quality);
    CHECK(st == ZVG_SKIPPED_UNSUPPORTED, "status %d", st);
    CHECK(memcmp(png, before, sizeof png) == 0, "bytes changed");
    CHECK(zvg_scratch_bytes(png, sizeof png, sizeof png) == 0, "scratch for non-JPEG");
    st = zvg_apply(png, sizeof png, sizeof png, (zvg_mode)9, 1u, tile, NULL, 0, &out_len, &quality);
    CHECK(st == ZVG_SKIPPED_UNSUPPORTED, "unknown mode status %d", st);
}

/* Grains a copy of `photo` in a buffer of `budget` bytes (at least photo.len). */
static blob grained_within(blob photo, size_t budget, zvg_mode mode, uint32_t seed, int *quality) {
    blob work = {malloc(budget), photo.len};
    memcpy(work.data, photo.data, photo.len);
    size_t out_len = 0;
    zvg_status st = apply(&work, budget, mode, seed, &out_len, quality);
    CHECK(st == ZVG_APPLIED, "mode %d seed %u status %d", mode, seed, st);
    work.len = out_len;
    return work;
}

static blob grained(blob photo, zvg_mode mode, uint32_t seed, int *quality) {
    return grained_within(photo, photo.len, mode, seed, quality);
}

static int same_bytes(blob a, blob b) {
    return a.len == b.len && memcmp(a.data, b.data, a.len) == 0;
}

static void test_seed_controls_the_pattern(blob photo) {
    printf("the same seed repeats the pattern, another seed changes it\n");
    int q;
    blob a = grained(photo, ZVG_WEAK_SMALL, 11u, &q);
    blob b = grained(photo, ZVG_WEAK_SMALL, 11u, &q);
    blob c = grained(photo, ZVG_WEAK_SMALL, 12u, &q);
    CHECK(same_bytes(a, b), "same seed differs");
    CHECK(!same_bytes(a, c), "different seeds give identical output");
    free(a.data);
    free(b.data);
    free(c.data);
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

static void test_metadata_kept_verbatim(blob photo) {
    printf("EXIF (with its thumbnail), XMP and MPF segments are kept byte for byte\n");
    int q;
    blob out = grained(photo, ZVG_STRONG_LARGE, 3u, &q);
    blob before = metadata_segments(photo);
    blob after = metadata_segments(out);
    CHECK(before.len > 1000, "fixture has only %zu metadata bytes", before.len);
    CHECK(same_bytes(before, after), "metadata %zu -> %zu bytes or content changed", before.len, after.len);
    free(before.data);
    free(after.data);
    free(out.data);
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

/* Flat mid-grey 4:2:2 frame at quality 100: the residual after grain is then grain alone. */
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
    static const char *names[] = {"", "weak small", "weak large", "strong small", "strong large"};
    grain_stats st[5];
    for (int mode = ZVG_WEAK_SMALL; mode <= ZVG_STRONG_LARGE; ++mode) {
        int q = 0;
        blob out = grained_within(flat, 3008u * 2000u * 2u, (zvg_mode)mode, 5u, &q);
        st[mode] = residual_stats(&orig, out);
        printf("  %-12s q%d  hf energy %6.2f  lag-4 corr %.3f\n", names[mode], q, st[mode].hf_energy, st[mode].lag4);
        free(out.data);
    }
    CHECK(st[ZVG_STRONG_SMALL].hf_energy > 1.5 * st[ZVG_WEAK_SMALL].hf_energy, "strong small not rougher");
    CHECK(st[ZVG_STRONG_LARGE].hf_energy > 1.5 * st[ZVG_WEAK_LARGE].hf_energy, "strong large not rougher");
    CHECK(st[ZVG_WEAK_LARGE].lag4 > st[ZVG_WEAK_SMALL].lag4 + 0.1, "weak large not coarser");
    CHECK(st[ZVG_STRONG_LARGE].lag4 > st[ZVG_STRONG_SMALL].lag4 + 0.1, "strong large not coarser");
    free(orig.y);
    free(flat.data);
}

/* Every mode on the real frame, written out for a visual check. */
static void test_every_mode_applies_to_camera_jpeg(blob photo) {
    printf("every mode applies to a camera JPEG\n");
    static const char *files[] = {"", "weak_small.jpg", "weak_large.jpg", "strong_small.jpg", "strong_large.jpg"};
    for (int mode = ZVG_WEAK_SMALL; mode <= ZVG_STRONG_LARGE; ++mode) {
        int q = 0;
        blob out = grained(photo, (zvg_mode)mode, 5u, &q);
        printf("  %s: %zu bytes at q%d\n", files[mode], out.len, q);
        write_output(files[mode], out.data, out.len);
        free(out.data);
    }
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
        blob photo = read_file(argv[1]);
        if (!photo.data) {
            printf("cannot read %s\n", argv[1]);
            return 2;
        }
        if (argc > 2) output_dir = argv[2];
        test_off_leaves_jpeg_identical(photo);
        test_weak_small_adds_grain_within_budget(photo);
        test_tiny_budget_is_too_large_and_untouched(photo);
        test_truncated_scan_is_corrupt_and_untouched(photo);
        test_small_scratch_is_no_memory(photo);
        test_seed_controls_the_pattern(photo);
        test_metadata_kept_verbatim(photo);
        test_every_mode_applies_to_camera_jpeg(photo);
        free(photo.data);
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
