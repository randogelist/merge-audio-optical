#include "audio_anchor.h"
#include "hadamard.h"
#include "sound.h"

#include <stdlib.h>
#include <string.h>

enum { CHANNELS = 2, SAMPLES_PER_BLOCK = CHANNELS * SOUND_BLOCK };

struct aa_renderer {
    SoundState sound;
    SoundSettings settings;
};

int aa_sample_rate(void) { return SOUND_RATE; }
int aa_channels(void) { return CHANNELS; }
int aa_frames_per_block(void) { return SOUND_BLOCK; }

void aa_renderer_reset(aa_renderer *renderer)
{
    static const int16_t black[3][64] = {{0}};
    if (renderer) {
        int16_t discard[SAMPLES_PER_BLOCK];
        sound_reset(&renderer->sound);
        sound_default(&renderer->settings);
        sound_render(&renderer->sound, &renderer->settings, black, discard);
    }
}

aa_renderer *aa_renderer_create(void)
{
    aa_renderer *renderer = malloc(sizeof *renderer);
    aa_renderer_reset(renderer);
    return renderer;
}

void aa_renderer_destroy(aa_renderer *renderer)
{
    free(renderer);
}

/* Use units of 1/8 input pixel. Each output cell then covers side*side
   square units, including when the input has fewer than eight rows. */
static uint64_t horizontal_sum(const uint8_t *row, uint64_t begin, uint64_t end)
{
    size_t first = (size_t)(begin / 8);
    size_t last = (size_t)((end - 1) / 8);
    if (first == last) return (end - begin) * row[first];

    uint64_t inner = 0;
    for (size_t i = first + 1; i < last; ++i) inner += row[i];
    return (8 - begin % 8) * row[first] + 8 * inner + (1 + (end - 1) % 8) * row[last];
}

static int32_t cell_average(const uint8_t *pixels, uint32_t side,
                            unsigned x, unsigned y, uint64_t area)
{
    uint64_t x0 = (uint64_t)x * side, x1 = x0 + side;
    uint64_t y0 = (uint64_t)y * side, y1 = y0 + side;
    /* One row contribution is at most 8*255*side. A whole-cell numerator
       can require 72 bits for the largest representable packet. */
    uint64_t sum = area / 2;
    unsigned carry = 0;
    for (uint64_t pos = y0; pos < y1;) {
        uint64_t next = (pos / 8 + 1) * 8;
        if (next > y1) next = y1;
        const uint8_t *row = pixels + (size_t)(pos / 8) * side;
        uint64_t term = (next - pos) * horizontal_sum(row, x0, x1);
        sum += term;
        carry += sum < term;
        pos = next;
    }

    /* Usually one division suffices. If a numerator exceeds uint64_t,
       subtract whole cell areas until its high word is zero. A gray8
       average is at most 255, so this loop has a fixed upper bound. */
    unsigned quotient = 0;
    while (carry) {
        carry -= sum < area;
        sum -= area;
        ++quotient;
    }
    return (int32_t)(quotient + sum / area);
}

static void make_planes(const uint8_t *pixels, uint32_t side, uint64_t area,
                        int16_t planes[3][64])
{
    int32_t image[64];
    if (side == 8) {
        for (unsigned i = 0; i < 64; ++i) image[i] = pixels[i];
    } else {
        for (unsigned y = 0; y < 8; ++y)
            for (unsigned x = 0; x < 8; ++x)
                image[8*y + x] = cell_average(pixels, side, x, y, area);
    }
    for (unsigned lane = 0; lane < 3; ++lane) {
        int32_t transformed[64];
        memcpy(transformed, image, sizeof image);
        oct_transform_plane(lane, transformed);
        for (unsigned i = 0; i < 64; ++i) {
            int32_t v = transformed[i];
            planes[lane][i] = (int16_t)((v + (v < 0 ? -127 : 127)) / 255);
        }
    }
}

static int render_plane(aa_renderer *renderer, uint32_t side,
                        const uint8_t *pixels, size_t pixel_bytes, int16_t *out)
{
    uint64_t area = (uint64_t)side * side;
    if (!pixels || !side || area != pixel_bytes) return AA_BAD_FRAME;

    int16_t planes[3][64];
    make_planes(pixels, side, area, planes);
    sound_render(&renderer->sound, &renderer->settings, (const int16_t (*)[64])planes, out);
    return AA_OK;
}

int aa_renderer_render_gray8(aa_renderer *renderer, uint32_t side,
                             const uint8_t *pixels, size_t pixel_bytes,
                             int16_t *out, size_t sample_capacity)
{
    if (!renderer || !out || sample_capacity < SAMPLES_PER_BLOCK) return AA_BAD_ARGUMENT;
    return render_plane(renderer, side, pixels, pixel_bytes, out);
}

int aa_renderer_render(aa_renderer *renderer, const uint8_t *packet,
                       size_t bytes, int16_t *out, size_t sample_capacity)
{
    if (!renderer || !out || sample_capacity < SAMPLES_PER_BLOCK) return AA_BAD_ARGUMENT;
    if (!packet || bytes < 8 || memcmp(packet, "VXY1", 4)) return AA_BAD_FRAME;
    uint32_t side = (uint32_t)packet[4] | ((uint32_t)packet[5] << 8) |
                    ((uint32_t)packet[6] << 16) | ((uint32_t)packet[7] << 24);
    return render_plane(renderer, side, packet + 8, bytes - 8, out);
}
