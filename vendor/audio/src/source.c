#include "source.h"
#include "seed.h"
#include <stdio.h>
#include <string.h>

static double mode(unsigned k)
{
    static const double magnitude[] = {
        0.0, 0.22252093395631439, 0.43388373911755812,
        0.62348980185873348, 0.78183148246802980,
        0.90096886790241915, 0.97492791218182362, 1.0
    };
    k %= 28;
    int sign = k < 14 ? 1 : -1;
    k %= 14;
    return sign * magnitude[k <= 7 ? k : 14 - k];
}

static void assemble(const TriSource *source, unsigned phase,
                     const uint8_t mask[8], int16_t pcm[111])
{
    const uint8_t *offset = source->boundary[phase];
    for (unsigned col = 0; col < 8; ++col) {
        size_t width = offset[col+1] - offset[col];
        memcpy(pcm + offset[col], source->chord[mask[col]], width * sizeof *pcm);
    }
}

static unsigned sample_boundary(unsigned beat)
{
    return (441 * beat + 16) / 32;
}

int tri_source_init(TriSource *source, const BiCodec *codec)
{
    for (unsigned mask = 0; mask < 256; ++mask) {
        for (unsigned n = 0; n < 13; ++n) {
            double sum = 0.0;
            for (unsigned row = 0; row < 8; ++row)
                if (mask & (1u << row)) sum += 120.0 * mode((row+1) * (n+1));
            source->chord[mask][n] = (int16_t)(sum < 0.0 ? sum - 0.5 : sum + 0.5);
        }
        source->chord[mask][13] = 0;
    }
    for (unsigned phase = 0; phase < 4; ++phase) {
        unsigned first = 8 * phase;
        for (unsigned col = 0; col <= 8; ++col)
            source->boundary[phase][col] =
                (uint8_t)(sample_boundary(first + col) - sample_boundary(first));
        unsigned count = source->boundary[phase][8];
        if (count != bi_count(codec, phase)) {
            fprintf(stderr, "FAIL producer PCM length at phase %u.\n", phase);
            return 0;
        }
        /* Cross-check once, outside the paced loop. Each mask occurs in
           each column of each phase, including any zero pad at its end. */
        for (unsigned mask = 0; mask < 256; ++mask) {
            uint8_t cols[8];
            int16_t expected[111], from_table[111];
            for (unsigned col = 0; col < 8; ++col) cols[col] = (uint8_t)(mask + 31 * col);
            bi_encode(codec, phase, cols, expected);
            assemble(source, phase, cols, from_table);
            if (memcmp(expected, from_table, count * sizeof *expected) != 0) {
                fprintf(stderr, "FAIL producer PCM reference, phase %u mask %u.\n", phase, mask);
                return 0;
            }
        }
    }
    return 1;
}

void tri_generate(const TriSource *source, uint64_t seed, unsigned i,
                  uint8_t image_a[8], uint8_t image_b[8], int16_t pcm_b[111])
{
    duo_seed_image(seed, 0, i, image_a);
    duo_seed_image(seed, 1, i, image_b);
    assemble(source, i % 4, image_b, pcm_b);
}
