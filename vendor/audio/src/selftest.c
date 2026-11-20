#include "selftest.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Exact global beat clock in reduced units: 44100/(400*8) = 441/32. */
static unsigned boundary(unsigned beat)
{
    return (441 * beat + 16) / 32;
}

/* The eight nonnegative, distinct sine magnitudes in a 28-sample period.
   Reduce the integer phase first to avoid sharing the codec's LUT builder. */
static double reference_mode(unsigned row, unsigned sample)
{
    static const double magnitudes[8] = {
        0.0, 0.22252093395631439, 0.43388373911755812,
        0.62348980185873348, 0.78183148246802980,
        0.90096886790241915, 0.97492791218182362, 1.0
    };
    unsigned k = ((row + 1) * (sample + 1)) % 28;
    int sign = k < 14 ? 1 : -1;
    k %= 14;
    if (k > 7) k = 14 - k;
    return sign * magnitudes[k];
}

static int16_t nearest_count(double value)
{
    return (int16_t)(value < 0 ? value - 0.5 : value + 0.5);
}

static int check_decoding(const BiCodec *codec, unsigned phase,
                          const uint8_t expected[8], const int16_t *pcm,
                          const char *test)
{
    uint8_t actual[8];
    for (unsigned col = 0; col < 8; ++col) actual[col] = (uint8_t)~expected[col];
    bi_decode(codec, phase, pcm, actual);
    for (unsigned col = 0; col < 8; ++col) {
        if (actual[col] != expected[col]) {
            fprintf(stderr, "FAIL %s, phase %u column %u: expected 0x%02X, got 0x%02X\n",
                    test, phase, col, (unsigned)expected[col], (unsigned)actual[col]);
            return 0;
        }
    }
    return 1;
}

static int check_frame(const BiCodec *codec, unsigned phase, unsigned pattern)
{
    uint8_t columns[8];
    int16_t encoded[111], reference[111], threshold[111], disturbed[111];
    unsigned starts[8];
    unsigned frame_start = boundary(phase * 8);
    for (unsigned col = 0; col < 8; ++col) {
        /* Each of the 256 patterns occurs once in every phase and column. */
        columns[col] = (uint8_t)(pattern + 37 * col + 19 * phase);
        starts[col] = boundary(phase * 8 + col) - frame_start;
    }
    /* Seed the destination with an impossible generated level: missed stores
       are observable including the optional zero padding samples. */
    for (unsigned i = 0; i < 111; ++i) encoded[i] = 12345;
    bi_encode(codec, phase, columns, encoded);
    memset(reference, 0, sizeof reference);
    memset(threshold, 0, sizeof threshold);
    for (unsigned col = 0; col < 8; ++col) {
        unsigned end = boundary(phase * 8 + col + 1) - frame_start;
        for (unsigned pos = starts[col]; pos < end; ++pos) {
            unsigned n = pos - starts[col];
            double ideal = 0, near_threshold = 0;
            if (n < 13) {
                for (unsigned row = 0; row < 8; ++row) {
                    unsigned active = (columns[col] >> row) & 1u;
                    double phi = reference_mode(row, n);
                    ideal += 120.0 * active * phi;
                    /* Both coefficient values are positive. Only a threshold
                       near the specified 60 counts recovers these pixels. */
                    near_threshold += (active ? 62.0 : 58.0) * phi;
                }
            }
            reference[pos] = nearest_count(ideal);
            threshold[pos] = nearest_count(near_threshold);
            if (fabs(encoded[pos] - ideal) > 0.500000001) {
                fprintf(stderr, "FAIL forward PCM, phase %u column %u chord 0x%02X "
                        "sample %u: expected nearest to %.9f, got %d\n",
                        phase, col, (unsigned)columns[col], n, ideal, (int)encoded[pos]);
                return 0;
            }
        }
    }
    if (!check_decoding(codec, phase, columns, encoded, "round trip") ||
        !check_decoding(codec, phase, columns, reference, "reference synthesis") ||
        !check_decoding(codec, phase, columns, threshold, "58/62-count coefficients"))
        return 0;
    /* A canonical codeword must be reproduced sample-for-sample in the
       reverse round trip. A perturbed codeword need only retain its image. */
    uint8_t recovered[8];
    bi_decode(codec, phase, encoded, recovered);
    bi_encode(codec, phase, recovered, disturbed);
    unsigned count = boundary((phase + 1) * 8) - frame_start;
    if (memcmp(encoded, disturbed, count * sizeof *encoded) != 0) {
        fprintf(stderr, "FAIL canonical PCM round trip at phase %u pattern %u\n",
                phase, pattern);
        return 0;
    }

    for (unsigned row = 0; row < 8; ++row) {
        memcpy(disturbed, reference, sizeof disturbed);
        for (unsigned col = 0; col < 8; ++col) {
            int direction = (columns[col] & (1u << row)) ? -1 : 1;
            unsigned end = boundary(phase * 8 + col + 1) - frame_start;
            for (unsigned pos = starts[col]; pos < end; ++pos) {
                unsigned n = pos - starts[col];
                /* Signs chosen to push this row's matched coefficient toward
                   the decision boundary as far as the 43-count box allows. */
                int sign = n < 13 && reference_mode(row, n) < 0 ? -1 : 1;
                disturbed[pos] = (int16_t)(reference[pos] + direction * sign * 43);
            }
        }
        if (!check_decoding(codec, phase, columns, disturbed, "43-count adversarial noise"))
            return 0;
    }
    return 1;
}

int bi_selftest(const BiCodec *codec)
{
    for (unsigned phase = 0; phase < 4; ++phase) {
        unsigned expected = boundary((phase + 1) * 8) - boundary(phase * 8);
        if (bi_count(codec, phase) != expected) {
            fprintf(stderr, "FAIL frame clock at phase %u: expected %u PCM samples\n",
                    phase, expected);
            return 0;
        }
        for (unsigned pattern = 0; pattern < 256; ++pattern) {
            if (!check_frame(codec, phase, pattern)) return 0;
        }
    }
    puts("PASS forward PCM and timing: 256 chords at every column in all four clock phases.");
    puts("PASS both identities: every source pixel and every canonical PCM sample reproduced.");
    puts("PASS inverse on reference PCM, 58/62-count decisions and row-directed +/-43-count noise.");
    return 1;
}
