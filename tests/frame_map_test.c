#include "frame_map.h"
#include "audio_anchor.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "frame_map_test:%d: %s\n", __LINE__, #expr); return 0; \
} } while (0)

struct guarded_grid {
    uint8_t before[16], pixels[OA_GRID_PIXELS], after[16];
};

static int guards_intact(const struct guarded_grid *grid)
{
    for (unsigned i = 0; i < 16; ++i)
        if (grid->before[i] != 0xa5 || grid->after[i] != 0xa5) return 0;
    return 1;
}

static int known_images(void)
{
    struct guarded_grid grid;
    memset(&grid, 0xa5, sizeof grid);
    /* BGRA: red, green / blue, white. Transparent alpha must be ignored. */
    const unsigned char colors[] = {
        0, 0, 255, 0,  0, 255, 0, 255,
        255, 0, 0, 17,  255, 255, 255, 1
    };
    const uint8_t expected[] = {77, 149, 29, 255};
    CHECK(oa_frame_to_gray8(colors, sizeof colors, 2, grid.pixels));
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 8; ++x)
            CHECK(grid.pixels[8*y+x] == expected[2*(y/4)+(x/4)]);
    CHECK(guards_intact(&grid));

    unsigned char ramp[8*8*4];
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 8; ++x) {
            unsigned char *p = ramp + 4*(8*y+x);
            p[0] = p[1] = p[2] = (uint8_t)(32*y+3*x);
            p[3] = (uint8_t)(x+y);
        }
    }
    CHECK(oa_frame_to_gray8(ramp, sizeof ramp, 8, grid.pixels));
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 8; ++x)
            CHECK(grid.pixels[8*y+x] == 32*y+3*x);
    CHECK(guards_intact(&grid));

    /* One white corner pixel in a 6x6 frame covers the first 8x8 cell
       completely, its right/bottom neighbors by 1/3, and the diagonal by 1/9. */
    unsigned char corner[6*6*4] = {255, 255, 255, 0};
    CHECK(oa_frame_to_gray8(corner, sizeof corner, 6, grid.pixels));
    for (unsigned i = 0; i < 64; ++i) {
        unsigned value = i == 0 ? 255u : (i == 1 || i == 8) ? 85u : i == 9 ? 28u : 0u;
        CHECK(grid.pixels[i] == value);
    }
    CHECK(guards_intact(&grid));
    return 1;
}

static int invalid_inputs(void)
{
    const unsigned char pixel[4] = {255, 1, 80, 0};
    struct guarded_grid grid, original;
    memset(&grid, 0xa5, sizeof grid);
    original = grid;
    CHECK(!oa_frame_to_gray8(NULL, 4, 1, grid.pixels));
    CHECK(!oa_frame_to_gray8(pixel, 4, 1, NULL));
    CHECK(!oa_frame_to_gray8(pixel, 0, 0, grid.pixels));
    CHECK(!oa_frame_to_gray8(pixel, 3, 1, grid.pixels));
    CHECK(!oa_frame_to_gray8(pixel, 5, 1, grid.pixels));
    CHECK(!oa_frame_to_gray8(pixel, 4, 2, grid.pixels));
    CHECK(!oa_frame_to_gray8(pixel, (size_t)2161*2161*4, 2161, grid.pixels));
    CHECK(!oa_frame_to_gray8(pixel, SIZE_MAX, UINT_MAX, grid.pixels));
    CHECK(memcmp(&grid, &original, sizeof grid) == 0);
    return 1;
}

/* Independent input generation: gray is the specified color conversion.
   The unchanged Audio-Anchor full-image path is the resampling/DSP oracle. */
static void fill_frame(unsigned char *bgra, uint8_t *gray, unsigned side,
                       unsigned frame)
{
    for (unsigned y = 0; y < side; ++y) {
        for (unsigned x = 0; x < side; ++x) {
            size_t i = (size_t)y * side + x;
            unsigned r = (x*17u + y*41u + frame*71u) & 255u;
            unsigned g = (x*83u + y*11u + frame*23u) & 255u;
            unsigned b = (x*37u + y*97u + frame*53u) & 255u;
            bgra[4*i] = (uint8_t)b;
            bgra[4*i+1] = (uint8_t)g;
            bgra[4*i+2] = (uint8_t)r;
            bgra[4*i+3] = (uint8_t)(x+y+frame);
            gray[i] = (uint8_t)((77*r+150*g+29*b+128)/256);
        }
    }
}

static int differential_stream(void)
{
    const unsigned sides[] = {6, 8, 12, 24, 1, 3, 7, 13, 1080, 2160, 8};
    const size_t max_pixels = (size_t)2160*2160;
    unsigned char *bgra = malloc(4*max_pixels);
    uint8_t *gray = malloc(max_pixels);
    aa_renderer *mapped = aa_renderer_create(), *full = aa_renderer_create();
    int channels = aa_channels(), block_frames = aa_frames_per_block();
    int16_t actual[240], expected[240];
    struct guarded_grid grid;
    unsigned checked = 0;
    int heard = 0, ok = 0;
    memset(&grid, 0xa5, sizeof grid);
    if (!bgra || !gray || !mapped || !full || channels != 2 || block_frames != 120 ||
        aa_sample_rate() != 48000) goto done;

    for (unsigned pass = 0; pass < 2; ++pass) {
        if (pass) { aa_renderer_reset(mapped); aa_renderer_reset(full); }
        for (unsigned n = 0; n < sizeof sides / sizeof *sides; ++n) {
            unsigned side = sides[n];
            size_t count = (size_t)side * side;
            for (unsigned frame = 0; frame < 3; ++frame) {
                fill_frame(bgra, gray, side, 3*n+frame);
                if (!oa_frame_to_gray8(bgra, 4*count, side, grid.pixels) ||
                    !guards_intact(&grid) ||
                    aa_renderer_render_gray8(mapped, 8, grid.pixels, 64, actual, 240) != AA_OK ||
                    aa_renderer_render_gray8(full, side, gray, count, expected, 240) != AA_OK ||
                    memcmp(actual, expected, sizeof actual)) {
                    fprintf(stderr, "PCM mismatch: pass=%u side=%u frame=%u\n", pass, side, frame);
                    goto done;
                }
                for (unsigned i = 0; i < 240; ++i) heard |= actual[i] != 0;
                ++checked;
            }
        }
    }
    ok = heard;
    if (ok) printf("FRAME_MAP_AUDIO_EQUIVALENCE=PASS BLOCKS=%u PCM_SAMPLES=%u\n", checked, 240*checked);
done:
    free(bgra);
    free(gray);
    aa_renderer_destroy(mapped);
    aa_renderer_destroy(full);
    return ok;
}

int main(void)
{
    if (!known_images() || !invalid_inputs() || !differential_stream()) return EXIT_FAILURE;
    puts("FRAME_MAP_TEST=PASS");
    return EXIT_SUCCESS;
}
