#include "chain.h"
#include "catalog_plane.h"

#include <string.h>

int chain_valid(const OperatorChain *chain)
{
    if (!chain || chain->depth > CHAIN_MAX) return 0;
    for (unsigned i = 0; i < chain->depth; ++i) {
        const ChainLayer *layer = &chain->layers[i];
        if (layer->id >= BANK_COUNT || layer->preset.x_shift >= 8 ||
            layer->preset.y_shift >= 8 || layer->preset.gain < 1 ||
            layer->preset.gain > 8) return 0;
    }
    return 1;
}

int chain_equal(const OperatorChain *a, const OperatorChain *b)
{
    if (!a || !b || a->depth != b->depth || a->depth > CHAIN_MAX) return 0;
    for (unsigned i = 0; i < a->depth; ++i) {
        const ChainLayer *x = &a->layers[i], *y = &b->layers[i];
        if (x->id != y->id || x->preset.x_shift != y->preset.x_shift ||
            x->preset.y_shift != y->preset.y_shift || x->preset.gain != y->preset.gain)
            return 0;
    }
    return 1;
}

static void roll_plane(int32_t plane[64], unsigned dx, unsigned dy)
{
    if (!(dx | dy)) return;
    int32_t shifted[64];
    for (unsigned r = 0; r < 8; ++r) {
        unsigned row = 8*((r+dy)%8);
        for (unsigned c = 0; c < 8; ++c)
            shifted[row + (c+dx)%8] = plane[8*r+c];
    }
    memcpy(plane, shifted, sizeof shifted);
}

void chain_forward(const OperatorChain *chain, const uint8_t image[8], int32_t out[64])
{
    if (!chain_valid(chain)) {
        memset(out, 0, 64*sizeof(*out));
        return;
    }
    for (unsigned r = 0; r < 8; ++r)
        for (unsigned c = 0; c < 8; ++c)
            out[8*r+c] = (image[c] >> r) & 1u;

    for (unsigned i = 0; i < chain->depth; ++i) {
        const ChainLayer *layer = &chain->layers[i];
        roll_plane(out, layer->preset.x_shift, layer->preset.y_shift);
        bank_transform_plane(layer->id, 0, out);
        if (layer->preset.gain != 1)
            for (unsigned j = 0; j < 64; ++j)
                out[j] *= (int32_t)layer->preset.gain;
    }
}

unsigned chain_inverse(const OperatorChain *chain, const int32_t coeff[64], uint8_t image[8])
{
    memset(image, 0, 8);
    if (!chain_valid(chain)) return 64;
    int32_t plane[64];
    memcpy(plane, coeff, sizeof plane);

    for (unsigned remaining = chain->depth; remaining; --remaining) {
        const ChainLayer *layer = &chain->layers[remaining-1];
        const int32_t gain = (int32_t)layer->preset.gain;
        /* An earlier layer can multiply the magnitude by at most 512. After
           removing this gain, the current transform can contribute at most
           another factor 64. Thus even malformed data passed to the inverse
           kernels is bounded by 64 * 512^2 = 2^24. Walsh and cumulative
           difference grow at most 64x in two dimensions. Haar and 5/3 have
           smaller intermediate sums, so all arithmetic fits signed int32. */
        const int32_t previous_limit = INT32_C(1) << (9*(remaining-1));
        const int32_t transform_limit = 64*previous_limit;
        for (unsigned j = 0; j < 64; ++j) {
            if (gain != 1) {
                if (plane[j] % gain) return 64;
                plane[j] /= gain;
            }
            if (plane[j] < -transform_limit || plane[j] > transform_limit)
                return 64;
        }

        const int32_t scale = bank_transform_plane(layer->id, 1, plane);
        for (unsigned j = 0; j < 64; ++j) {
            if (scale != 1) {
                if (plane[j] % scale) return 64;
                plane[j] /= scale;
            }
            if (plane[j] < -previous_limit || plane[j] > previous_limit)
                return 64;
        }
        roll_plane(plane, (8-layer->preset.x_shift)%8, (8-layer->preset.y_shift)%8);
    }

    unsigned invalid = 0;
    for (unsigned c = 0; c < 8; ++c) {
        unsigned bits = 0;
        for (unsigned r = 0; r < 8; ++r) {
            int32_t value = plane[8*r+c];
            bits |= (unsigned)(value == 1) << r;
            invalid += (value != 0 && value != 1);
        }
        image[c] = (uint8_t)bits;
    }
    return invalid;
}
