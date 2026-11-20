#include "codec.h"
#include <math.h>

enum { ROWS = 8, COLS = 8, ACTIVE = 13, GAIN = 120 };

/* Four images span exactly 441 samples. Half-sample ties round forward. */
static unsigned sample_boundary(unsigned column)
{
    return (column * 441u + 16u) / 32u;
}

void bi_init(BiCodec *codec)
{
    const double pi = 3.14159265358979323846264338327950288;
    for (unsigned n = 0; n < ACTIVE; ++n) {
        for (unsigned row = 0; row < ROWS; ++row) {
            codec->basis[n][row] = sin((pi * ((n + 1) * (row + 1))) / (ACTIVE + 1));
        }
    }
    for (unsigned phase = 0; phase < 4; ++phase) {
        unsigned first = phase * COLS;
        for (unsigned col = 0; col <= COLS; ++col) {
            codec->boundary[phase][col] =
                (uint8_t)(sample_boundary(first + col) - sample_boundary(first));
        }
    }
}

unsigned bi_count(const BiCodec *codec, unsigned phase)
{
    return codec->boundary[phase % 4][COLS];
}

void bi_encode(const BiCodec *codec, unsigned phase,
               const uint8_t columns[COLS], int16_t pcm[111])
{
    const uint8_t *boundary = codec->boundary[phase % 4];
    for (unsigned col = 0; col < COLS; ++col) {
        double level[ROWS];
        for (unsigned row = 0; row < ROWS; ++row)
            level[row] = (columns[col] & (1u << row)) ? GAIN : 0;
        int16_t *samples = pcm + boundary[col];
        for (unsigned n = 0; n < ACTIVE; ++n) {
            double sum = 0;
            for (unsigned row = 0; row < ROWS; ++row)
                sum += level[row] * codec->basis[n][row];
            /* Peak <= 8*120 counts. Round to nearest, ties away from zero. */
            samples[n] = (int16_t)(sum < 0 ? sum - 0.5 : sum + 0.5);
        }
        if (boundary[col + 1] - boundary[col] > ACTIVE)
            samples[ACTIVE] = 0;
    }
}

void bi_decode(const BiCodec *codec, unsigned phase,
               const int16_t pcm[111], uint8_t columns[COLS])
{
    const uint8_t *boundary = codec->boundary[phase % 4];
    /* Each mode has squared norm 7. Comparing the dot product to 7*A/2
       gives the same decision as dividing the recovered amplitude by 7. */
    const double threshold = GAIN * (ACTIVE + 1) / 4.0;
    for (unsigned col = 0; col < COLS; ++col) {
        double dot[ROWS] = {0};
        const int16_t *samples = pcm + boundary[col];
        for (unsigned n = 0; n < ACTIVE; ++n) {
            double sample = samples[n];
            for (unsigned row = 0; row < ROWS; ++row)
                dot[row] += sample * codec->basis[n][row];
        }
        unsigned decoded = 0;
        for (unsigned row = 0; row < ROWS; ++row) {
            if (dot[row] > threshold) decoded |= 1u << row;
        }
        columns[col] = (uint8_t)decoded;
    }
}
