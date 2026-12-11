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
    write_output("weak_small.jpg", work.data, out_len);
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

int main(int argc, char **argv) {
    void *tile_work = malloc(ZVG_TILE_WORK_BYTES);
    zvg_init_tile(tile, tile_work);
    free(tile_work);

    test_non_jpeg_is_unsupported();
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
        free(photo.data);
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
