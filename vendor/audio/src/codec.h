#ifndef XY400_BI_CODEC_H
#define XY400_BI_CODEC_H

#include <stdint.h>

/* Fixed binary 8x8 images, 400 images/s, mono PCM16 at 44,100 samples/s.
   Each column byte stores its low-frequency row in bit zero. A caller
   supplies the continuous image index modulo 4 as the phase. */
typedef struct {
    double basis[13][8];
    uint8_t boundary[4][9];
} BiCodec;

void bi_init(BiCodec *codec);
unsigned bi_count(const BiCodec *codec, unsigned phase);
/* Only the first bi_count(codec, phase) PCM samples are written or read. */
void bi_encode(const BiCodec *codec, unsigned phase,
               const uint8_t columns[8], int16_t pcm[111]);
void bi_decode(const BiCodec *codec, unsigned phase,
               const int16_t pcm[111], uint8_t columns[8]);

#endif
