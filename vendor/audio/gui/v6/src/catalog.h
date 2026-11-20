#ifndef XY400_OPERATOR_BANK_H
#define XY400_OPERATOR_BANK_H

#include <stdint.h>

enum { BANK_COUNT = 10 };

typedef struct {
    unsigned x_shift, y_shift, gain;
} BankPreset;

typedef struct {
    const char *name;
    BankPreset preset;
} BankOperator;

/* Internal IDs are zero-based. The console displays IDs 1 through 10.
   Positive X rolls pixels right and positive Y rolls them down modulo 8.
   Gain multiplies the signed transform coefficients. Valid shifts are
   0..7 and valid integer gains are 1..8. Each operator defaults to zero shifts and unit gain.
   image[col] stores row zero in its low bit. Coefficients are row-major. */
extern const BankOperator bank_ops[BANK_COUNT];

void bank_forward(unsigned id, BankPreset p, const uint8_t image[8],
                  int16_t coefficients[64]);
/* Returns zero exactly for codewords. A malformed ID, preset, or indivisible
   coefficient gain invalidates the block (64). Otherwise the result counts
   fractional or nonbinary reconstructed pixels, which are cleared. */
unsigned bank_inverse(unsigned id, BankPreset p, const int16_t coefficients[64],
                      uint8_t image[8]);

#endif
