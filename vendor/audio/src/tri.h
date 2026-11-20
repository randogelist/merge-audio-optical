#ifndef XY400_RATE_TRI_H
#define XY400_RATE_TRI_H
#include "codec.h"

enum { RATE_MAX_FRAMES = 4194304 };

/* One observation per offered frame pair, kept in stream order. Path 0 is the
   image source and path 1 the canonical PCM source. Raw times are host ticks.
   A successful run transfers its trace and PCM arrays to the caller. */
typedef struct {
    unsigned n, matched;
    int paced;
    uint64_t hz, origin, elapsed_ticks;
    uint64_t *offer, *finish[2];
    /* First matched forward encodings, with bi_count(codec, i%4) valid samples. */
    int16_t (*matched_pcm)[111];
    uint64_t tags[2], prefix_tags[2];
    unsigned late[2], incorrect_frames[2];
    uint64_t errors[2]; /* Incorrect pixels (0), or PCM samples (1). */
} RateResult;

int rate_run(const BiCodec *codec, uint64_t seed, unsigned n, unsigned matched,
             int paced, RateResult *out);
void rate_free(RateResult *result);
#endif
