#include "signal_stats.h"

#include <math.h>

static int sample_widths(const BiCodec *codec, unsigned widths[4])
{
    if (!codec) return 0;
    for (unsigned phase = 0; phase < 4; ++phase) {
        widths[phase] = bi_count(codec, phase);
        if (!widths[phase] || widths[phase] > 111) return 0;
    }
    return 1;
}

int rate_signal_stats(const BiCodec *codec, const int16_t (*pcm)[111],
                      unsigned frames, RateSignal *out)
{
    unsigned widths[4];
    if (!pcm || !frames || !out || !sample_widths(codec, widths)) return 0;
    uint64_t samples = 0;
    int64_t sum = 0;
    for (unsigned i = 0; i < frames; ++i) {
        unsigned width = widths[i % 4];
        samples += width;
        for (unsigned n = 0; n < width; ++n) sum += pcm[i][n];
    }
    double mean = (double)sum / (double)samples;
    double centered_sum = 0.0;
    for (unsigned i = 0; i < frames; ++i) {
        double frame_sum = 0.0;
        for (unsigned n = 0; n < widths[i % 4]; ++n) {
            double deviation = pcm[i][n] - mean;
            frame_sum += deviation * deviation;
        }
        centered_sum += frame_sum;
    }
    *out = (RateSignal){ samples, mean, sqrt(centered_sum / (double)samples) };
    return 1;
}

uint64_t rate_signal_differences(const BiCodec *codec, const int16_t (*a)[111],
                                 const int16_t (*b)[111], unsigned frames)
{
    unsigned widths[4];
    if (!a || !b || !frames || !sample_widths(codec, widths)) return UINT64_MAX;
    uint64_t differences = 0;
    for (unsigned i = 0; i < frames; ++i)
        for (unsigned n = 0; n < widths[i % 4]; ++n)
            differences += a[i][n] != b[i][n];
    return differences;
}
