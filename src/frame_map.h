#ifndef OPTICAL_AUDIO_FRAME_MAP_H
#define OPTICAL_AUDIO_FRAME_MAP_H

#include <stddef.h>
#include <stdint.h>

#define OA_GRID_SIDE 8u
#define OA_GRID_PIXELS 64u

#ifdef __cplusplus
extern "C" {
#endif

/* Convert an exact side*side BGRA raster into the Audio-Anchor gray8 grid.
   The raster is top-left, row-major; its Windows x64 pixels are 0xAARRGGBB.
   Alpha is ignored. Gray conversion precedes area averaging, with the same
   averaging and rounding as Audio-Anchor's full-size gray8 input path.
   Valid sides are 1..2160. Return 1 on success, or 0 without changing out.
   Input is borrowed for this call; no allocation or renderer state is used. */
int oa_frame_to_gray8(const unsigned char *bgra, size_t bytes, unsigned side,
                      uint8_t out[OA_GRID_PIXELS]);

#ifdef __cplusplus
}
#endif
#endif
