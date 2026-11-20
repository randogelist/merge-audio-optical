#ifndef XY400_OCT_HADAMARD_H
#define XY400_OCT_HADAMARD_H

#include <stdint.h>

/* Branch 0 is H X, 1 is X H, and 2 is H X H, with Sylvester H of order 8.
   image[col] has row 0 in its low bit. Coefficients are row-major. */
/* Internal bounded integer-plane kernel shared by the layered runner. */
void oct_transform_plane(unsigned branch, int32_t plane[64]);
void oct_forward(unsigned branch, const uint8_t image[8], int16_t coefficients[64]);

/* Return the number of reconstructed coordinates outside {0,1}, including
   fractional values. These coordinates are cleared in the packed image.
   Callers must check this count even when the output bits match the source. */
unsigned oct_inverse(unsigned branch, const int16_t coefficients[64], uint8_t image[8]);

int oct_transform_selftest(void);

#endif
