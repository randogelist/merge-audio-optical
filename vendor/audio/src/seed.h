#ifndef XY400_DUO_SEED_H
#define XY400_DUO_SEED_H

#include <stdint.h>

#define DUO_TAG_INIT UINT64_C(0xcbf29ce484222325)

/* One unpredictable 64-bit seed from the host OS. Returns 0 on failure. */
int duo_random_seed(uint64_t *out);

/* Reproducible 8x8 binary frame. stream must be 0 or 1.
   col 0 receives the low byte; bit 0 denotes the lowest row frequency. */
void duo_seed_image(uint64_t seed, unsigned stream, unsigned frame, uint8_t cols[8]);

/* Trial index zero returns initial. Each additional index selects a unique seed. */
uint64_t duo_next_seed(uint64_t initial, unsigned index);

/* Extend a 64-bit FNV-1a replay fingerprint with the eight column bytes. */
uint64_t duo_seed_tag(uint64_t previous, const uint8_t cols[8]);

#endif
