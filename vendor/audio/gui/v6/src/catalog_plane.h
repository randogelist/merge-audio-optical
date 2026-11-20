#ifndef XY400_CATALOG_PLANE_H
#define XY400_CATALOG_PLANE_H

#include <stdint.h>

/* Internal integer-plane kernels. The caller validates the operator and
   bounds the input for signed arithmetic. Inverse returns the exact divisor
   of the reconstructed numerators. Forward returns 1. */
int32_t bank_transform_plane(unsigned id, int inverse, int32_t plane[64]);

#endif
