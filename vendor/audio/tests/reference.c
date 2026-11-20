/* Differential check for the default profile. The oracle expands a frame on
   an integer grid and applies the released GUI's binary chain to each bit plane.
   Keep this independent of the package's resampling and Walsh adapter. */
#include "audio_anchor.h"
#include "chain.h"
#include "sound.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_SIDE = 33, SAMPLES = 2 * SOUND_BLOCK };
static SoundState reference;
static SoundSettings settings;

static void reference_reset(void)
{
    int16_t black[3][64] = {{0}}, discarded[SAMPLES];
    sound_default(&settings);
    sound_reset(&reference);
    sound_render(&reference, &settings, black, discarded);
}

static void reference_audio(const uint8_t *pixels, unsigned side, int16_t out[SAMPLES])
{
    uint8_t gray[64];
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 8; ++x) {
            unsigned sum = 0;
            for (unsigned i = 0; i < side; ++i) {
                unsigned row = (y * side + i) / 8;
                for (unsigned j = 0; j < side; ++j) {
                    unsigned col = (x * side + j) / 8;
                    sum += pixels[row * side + col];
                }
            }
            gray[y * 8 + x] = (uint8_t)((sum + side*side/2) / (side*side));
        }
    }
    int16_t monitor[3][64];
    for (unsigned lane = 0; lane < 3; ++lane) {
        OperatorChain chain = {.depth = 1, .layers = {{lane, {0, 0, 1}}}};
        int32_t sums[64] = {0};
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint8_t packed[8] = {0};
            int32_t coeff[64];
            for (unsigned y = 0; y < 8; ++y)
                for (unsigned x = 0; x < 8; ++x)
                    packed[x] |= (uint8_t)(((gray[y * 8 + x] >> bit) & 1u) << y);
            chain_forward(&chain, packed, coeff);
            for (unsigned k = 0; k < 64; ++k)
                sums[k] += coeff[k] * (int32_t)(1u << bit);
        }
        for (unsigned k = 0; k < 64; ++k) {
            int32_t value = sums[k];
            monitor[lane][k] = (int16_t)((value + (value < 0 ? -127 : 127)) / 255);
        }
    }
    sound_render(&reference, &settings, monitor, out);
}

static void fill_packet(uint8_t *packet, unsigned side, unsigned frame, int binary)
{
    memcpy(packet, "VXY1", 4);
    for (unsigned i = 0; i < 4; ++i) packet[4+i] = (uint8_t)(side >> (8*i));
    for (unsigned y = 0; y < side; ++y) {
        for (unsigned x = 0; x < side; ++x) {
            uint32_t u = x*17u + y*205u + frame*113u + x*y*39u;
            uint8_t intensity = (uint8_t)(u ^ (u >> 3) ^ (u << 2));
            packet[8+y*side+x] = binary ? (intensity < 157 ? 255 : 0) : intensity;
        }
    }
}

int main(void)
{
    uint8_t packet[8 + MAX_SIDE * MAX_SIDE];
    int16_t got[SAMPLES], direct[SAMPLES], expected[SAMPLES];
    static const unsigned sides[] = {1, 2, 3, 5, 7, 8, 9, 13, 17, 29, 32, MAX_SIDE};
    unsigned checked = 0;
    int heard = 0;
    aa_renderer *renderer = aa_renderer_create();
    aa_renderer *gray_renderer = aa_renderer_create();
    if (!renderer || !gray_renderer || aa_sample_rate() != SOUND_RATE ||
        aa_channels() != 2 || aa_frames_per_block() != SOUND_BLOCK) return EXIT_FAILURE;
    for (unsigned run = 0; run < 2; ++run) {
        if (run) {
            aa_renderer_reset(renderer);
            aa_renderer_reset(gray_renderer);
        }
        reference_reset();
        const uint8_t oversized[] = {'V','X','Y','1', 255,255,255,255};
        const uint8_t empty[] = {'V','X','Y','1', 0,0,0,0};
        if (aa_renderer_render(renderer, oversized, sizeof oversized, got, SAMPLES) != AA_BAD_FRAME ||
            aa_renderer_render(renderer, empty, sizeof empty, got, SAMPLES) != AA_BAD_FRAME ||
            aa_renderer_render_gray8(gray_renderer, UINT32_MAX, packet, 1, direct, SAMPLES) != AA_BAD_FRAME ||
            aa_renderer_render_gray8(gray_renderer, 0, packet, 0, direct, SAMPLES) != AA_BAD_FRAME ||
            aa_renderer_render_gray8(gray_renderer, 1, NULL, 1, direct, SAMPLES) != AA_BAD_FRAME ||
            aa_renderer_render_gray8(NULL, 1, packet, 1, direct, SAMPLES) != AA_BAD_ARGUMENT ||
            aa_renderer_render_gray8(gray_renderer, 1, packet, 1, NULL, SAMPLES) != AA_BAD_ARGUMENT)
            return EXIT_FAILURE;
        for (unsigned i = 0; i < 128; ++i) {
            int binary = i < 64;
            unsigned side = binary ? 8 : sides[i % (sizeof sides / sizeof *sides)];
            fill_packet(packet, side, i, binary);
            size_t area = (size_t)side * side;
            size_t length = 8 + area;
            /* Failed requests precede each valid one. Output and stream state
               must survive validation failure, including short PCM capacity. */
            for (unsigned k = 0; k < SAMPLES; ++k) got[k] = direct[k] = 1234;
            const uint8_t *pixels = packet + 8;
            if (aa_renderer_render(renderer, packet, length-1, got, SAMPLES) != AA_BAD_FRAME ||
                aa_renderer_render(renderer, packet, length, got, SAMPLES-1) != AA_BAD_ARGUMENT ||
                aa_renderer_render_gray8(gray_renderer, side, pixels, area-1, direct, SAMPLES) != AA_BAD_FRAME ||
                aa_renderer_render_gray8(gray_renderer, side, pixels, area+1, direct, SAMPLES) != AA_BAD_FRAME ||
                aa_renderer_render_gray8(gray_renderer, side, pixels, area, direct, SAMPLES-1) != AA_BAD_ARGUMENT)
                return EXIT_FAILURE;
            for (unsigned k = 0; k < SAMPLES; ++k)
                if (got[k] != 1234 || direct[k] != 1234) return EXIT_FAILURE;
            reference_audio(pixels, side, expected);
            if (aa_renderer_render(renderer, packet, length, got, SAMPLES) ||
                aa_renderer_render_gray8(gray_renderer, side, pixels, area, direct, SAMPLES) ||
                memcmp(got, expected, sizeof got) || memcmp(direct, expected, sizeof direct)) {
                fprintf(stderr, "PCM mismatch at pass %u, frame %u, side %u\n", run, i, side);
                return EXIT_FAILURE;
            }
            for (unsigned k = 0; k < SAMPLES; ++k) heard |= got[k] != 0;
            ++checked;
        }
    }
    aa_renderer_destroy(renderer);
    aa_renderer_destroy(gray_renderer);
    if (!heard) return EXIT_FAILURE;
    printf("PASS %u blocks, %u PCM samples per input API matched the v6 differential oracle.\n",
           checked, checked*SAMPLES);
    return EXIT_SUCCESS;
}
