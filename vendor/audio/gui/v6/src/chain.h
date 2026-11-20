#ifndef XY400_OPERATOR_CHAIN_H
#define XY400_OPERATOR_CHAIN_H

#include "catalog.h"

enum { CHAIN_MAX = 3 };

typedef struct {
    unsigned id;
    BankPreset preset;
} ChainLayer;

typedef struct {
    unsigned depth; /* 0 is identity, with all layer slots bypassed. */
    ChainLayer layers[CHAIN_MAX];
} OperatorChain;

int chain_valid(const OperatorChain *chain);
/* Compare active layers only. Unused slots may hold editor selections. */
int chain_equal(const OperatorChain *a, const OperatorChain *b);

/* At depth zero the output is the unpacked binary image, one value per site.
   Each enabled layer rolls the integer plane, transforms it, then applies gain.
   Row zero corresponds to the low bit of each source column.
   With binary input the magnitude after d layers is at most 512^d. */
void chain_forward(const OperatorChain *chain, const uint8_t image[8], int32_t out[64]);
/* Returns zero exactly for valid codewords of the specified chain. */
unsigned chain_inverse(const OperatorChain *chain, const int32_t coeff[64], uint8_t image[8]);

#endif
