#ifndef XY400_RATE_SIGNAL_STATS_H
#define XY400_RATE_SIGNAL_STATS_H

#include "codec.h"

typedef struct {
    uint64_t samples;
    double mean_counts, sigma_counts;
} RateSignal;

/* Statistics of the concatenated valid PCM samples across all frames.
   sigma_counts is the population standard deviation in PCM16 counts. */
int rate_signal_stats(const BiCodec *codec, const int16_t (*pcm)[111],
                      unsigned frames, RateSignal *out);

/* Number of unequal valid samples, or UINT64_MAX on invalid input. */
uint64_t rate_signal_differences(const BiCodec *codec, const int16_t (*a)[111],
                                 const int16_t (*b)[111], unsigned frames);

#endif
