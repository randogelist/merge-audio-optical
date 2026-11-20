#include "frame_map.h"

#include <string.h>

static unsigned min_u(unsigned a, unsigned b) { return a < b ? a : b; }
static unsigned max_u(unsigned a, unsigned b) { return a > b ? a : b; }

int oa_frame_to_gray8(const unsigned char *bgra, size_t bytes, unsigned side,
                      uint8_t out[OA_GRID_PIXELS])
{
    if (!bgra || !out || !side || side > 2160u ||
        bytes != (size_t)side * side * 4u) return 0;

    uint8_t grid[OA_GRID_PIXELS];
    uint64_t area = (uint64_t)side * side;
    /* Coordinates are in eighths of an input pixel. Every output cell has
       area side*side, even for sides below eight or not divisible by eight. */
    for (unsigned y = 0; y < OA_GRID_SIDE; ++y) {
        unsigned y0 = y * side, y1 = y0 + side;
        for (unsigned x = 0; x < OA_GRID_SIDE; ++x) {
            unsigned x0 = x * side, x1 = x0 + side;
            uint64_t sum = area / 2u;
            for (unsigned iy = y0 / 8u; iy <= (y1 - 1u) / 8u; ++iy) {
                unsigned wy = min_u(y1, 8u * (iy + 1u)) - max_u(y0, 8u * iy);
                for (unsigned ix = x0 / 8u; ix <= (x1 - 1u) / 8u; ++ix) {
                    unsigned wx = min_u(x1, 8u * (ix + 1u)) - max_u(x0, 8u * ix);
                    const unsigned char *p = bgra + 4u * ((size_t)iy * side + ix);
                    unsigned gray = (77u * p[2] + 150u * p[1] + 29u * p[0] + 128u) >> 8;
                    sum += (uint64_t)gray * wx * wy;
                }
            }
            grid[y * OA_GRID_SIDE + x] = (uint8_t)(sum / area);
        }
    }
    memcpy(out, grid, sizeof grid);
    return 1;
}
