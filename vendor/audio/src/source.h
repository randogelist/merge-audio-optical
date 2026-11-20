#ifndef XY400_TRI_SOURCE_H
#define XY400_TRI_SOURCE_H

#include "codec.h"

typedef struct {
    int16_t chord[256][14];   /* 13 active PCM samples and one possible pad */
    uint8_t boundary[4][9];
} TriSource;

/* Build the fixed chord alphabet and compare its assembled PCM to the codec
   before a trial. The alphabet is independent of trial seed or duration. */
int tri_source_init(TriSource *source, const BiCodec *codec);

/* Live producer step. Write both independent image masks and the canonical
   PCM input for stream B. Only the valid PCM prefix for this phase is set. */
void tri_generate(const TriSource *source, uint64_t seed, unsigned i,
                  uint8_t image_a[8], uint8_t image_b[8], int16_t pcm_b[111]);

#endif
