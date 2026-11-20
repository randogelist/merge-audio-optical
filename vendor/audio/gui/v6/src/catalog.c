#include "catalog.h"
#include "catalog_plane.h"
#include "hadamard.h"

#include <string.h>

const BankOperator bank_ops[BANK_COUNT] = {
    {"Vertical Walsh",         {0, 0, 1}},
    {"Horizontal Walsh",       {0, 0, 1}},
    {"2D Walsh",               {0, 0, 1}},
    {"Horizontal difference",  {0, 0, 1}},
    {"Vertical difference",    {0, 0, 1}},
    {"2D difference",          {0, 0, 1}},
    {"Horizontal Haar",        {0, 0, 1}},
    {"2D Haar",                {0, 0, 1}},
    {"Horizontal 5/3",         {0, 0, 1}},
    {"2D 5/3",                 {0, 0, 1}}
};

static int valid(unsigned id, BankPreset p)
{
    return id < BANK_COUNT && p.x_shift < 8 && p.y_shift < 8 && p.gain >= 1 && p.gain <= 8;
}

static void roll(const uint8_t src[8], uint8_t dst[8], unsigned x, unsigned y)
{
    for (unsigned col = 0; col < 8; ++col) {
        unsigned value = src[col];
        dst[(col+x)%8] = (uint8_t)((value << y) | (value >> (8-y)));
    }
}

static void difference(int32_t *v, unsigned step)
{
    for (unsigned i = 7; i > 0; --i) v[i*step] -= v[(i-1)*step];
}

static void integrate(int32_t *v, unsigned step)
{
    for (unsigned i = 1; i < 8; ++i) v[i*step] += v[(i-1)*step];
}

/* One level: low[0..3] = even + odd, high[4..7] = even - odd. */
static void haar(int32_t *v, unsigned step)
{
    int32_t out[8];
    for (unsigned k = 0; k < 4; ++k) {
        int32_t even = v[2*k*step], odd = v[(2*k+1)*step];
        out[k] = even+odd;
        out[k+4] = even-odd;
    }
    for (unsigned i = 0; i < 8; ++i) v[i*step] = out[i];
}

static void inverse_haar(int32_t *v, unsigned step)
{
    int32_t out[8];
    for (unsigned k = 0; k < 4; ++k) {
        int32_t sum = v[k*step], detail = v[(k+4)*step];
        out[2*k] = sum+detail;
        out[2*k+1] = sum-detail;
    }
    for (unsigned i = 0; i < 8; ++i) v[i*step] = out[i];
    /* Leave the factor of two intact. Test the final numerators exactly
       after all dimensions have been reconstructed. */
}

static int32_t floor_quotient(int32_t value, int32_t divisor)
{
    return value/divisor - (value%divisor < 0);
}

/* Reversible integer CDF 5/3, four lows followed by four highs.
   Predict each odd sample from its adjacent evens. At the right boundary
   repeat even[3]. Update each even from adjacent details, repeating high[0]
   on the left. Both predict and update use mathematical floor. */
static void wavelet53(int32_t *v, unsigned step)
{
    int32_t out[8];
    for (unsigned k = 0; k < 4; ++k) {
        unsigned right = k < 3 ? k+1 : k;
        int32_t estimate = floor_quotient(v[2*k*step] + v[2*right*step], 2);
        out[4+k] = v[(2*k+1)*step] - estimate;
    }
    for (unsigned k = 0; k < 4; ++k) {
        unsigned left = k ? k-1 : 0;
        out[k] = v[2*k*step] + floor_quotient(out[4+left]+out[4+k]+2, 4);
    }
    for (unsigned i = 0; i < 8; ++i) v[i*step] = out[i];
}

static void inverse_wavelet53(int32_t *v, unsigned step)
{
    int32_t out[8];
    for (unsigned k = 0; k < 4; ++k) {
        unsigned left = k ? k-1 : 0;
        out[2*k] = v[k*step] - floor_quotient(v[(4+left)*step]+v[(4+k)*step]+2, 4);
    }
    for (unsigned k = 0; k < 4; ++k) {
        unsigned right = k < 3 ? k+1 : k;
        out[2*k+1] = v[(4+k)*step] + floor_quotient(out[2*k]+out[2*right], 2);
    }
    for (unsigned i = 0; i < 8; ++i) v[i*step] = out[i];
}

typedef void (*LineOp)(int32_t *, unsigned);

typedef struct {
    LineOp forward, inverse;
    unsigned horizontal, vertical;
    int32_t inverse_scale;
} Separable;

/* Seven non-Walsh entries, in catalog order. Analysis applies rows then
   columns; the inverse undoes the columns first, including for lifting. */
static const Separable separable[] = {
    {difference, integrate,          1, 0, 1},
    {difference, integrate,          0, 1, 1},
    {difference, integrate,          1, 1, 1},
    {haar,       inverse_haar,       1, 0, 2},
    {haar,       inverse_haar,       1, 1, 4},
    {wavelet53,  inverse_wavelet53,  1, 0, 1},
    {wavelet53,  inverse_wavelet53,  1, 1, 1}
};

_Static_assert(sizeof separable / sizeof *separable + 3 == BANK_COUNT, "operator count");

int32_t bank_transform_plane(unsigned id, int inverse, int32_t plane[64])
{
    if (id < 3) {
        oct_transform_plane(id, plane);
        return inverse ? (id == 2 ? 64 : 8) : 1;
    }
    const Separable *op = &separable[id-3];
    if (inverse) {
        if (op->vertical)
            for (unsigned c = 0; c < 8; ++c) op->inverse(plane+c, 8);
        if (op->horizontal)
            for (unsigned r = 0; r < 8; ++r) op->inverse(plane+8*r, 1);
        return op->inverse_scale;
    }
    if (op->horizontal)
        for (unsigned r = 0; r < 8; ++r) op->forward(plane+8*r, 1);
    if (op->vertical)
        for (unsigned c = 0; c < 8; ++c) op->forward(plane+c, 8);
    return 1;
}

void bank_forward(unsigned id, BankPreset p, const uint8_t image[8], int16_t coeff[64])
{
    if (!valid(id, p)) { memset(coeff, 0, 64*sizeof(*coeff)); return; }
    uint8_t shifted[8];
    const uint8_t *input = image;
    if (p.x_shift || p.y_shift) {
        roll(image, shifted, p.x_shift, p.y_shift);
        input = shifted;
    }
    if (id < 3) {
        oct_forward(id, input, coeff);
    } else {
        int32_t v[64];
        for (unsigned r = 0; r < 8; ++r)
            for (unsigned c = 0; c < 8; ++c)
                v[8*r+c] = (input[c] >> r) & 1u;
        bank_transform_plane(id, 0, v);
        for (unsigned i = 0; i < 64; ++i) coeff[i] = (int16_t)v[i];
    }
    if (p.gain != 1)
        for (unsigned i = 0; i < 64; ++i)
            coeff[i] = (int16_t)(coeff[i]*(int32_t)p.gain);
}

unsigned bank_inverse(unsigned id, BankPreset p, const int16_t coeff[64], uint8_t image[8])
{
    if (!valid(id, p)) { memset(image, 0, 8); return 64; }
    int16_t normal[64];
    const int16_t *input = coeff;
    if (p.gain != 1) {
        for (unsigned i = 0; i < 64; ++i) {
            if (coeff[i] % (int)p.gain) { memset(image, 0, 8); return 64; }
            normal[i] = (int16_t)(coeff[i]/(int)p.gain);
        }
        input = normal;
    }
    unsigned invalid = 0;
    if (id < 3) {
        invalid = oct_inverse(id, input, image);
    } else {
        int32_t v[64];
        for (unsigned i = 0; i < 64; ++i) v[i] = input[i];
        const int32_t scale = bank_transform_plane(id, 1, v);
        for (unsigned c = 0; c < 8; ++c) {
            unsigned bits = 0;
            for (unsigned r = 0; r < 8; ++r) {
                int32_t vrc = v[8*r+c];
                bits |= (unsigned)(vrc == scale) << r;
                invalid += (unsigned)(vrc != 0 && vrc != scale);
            }
            image[c] = (uint8_t)bits;
        }
    }
    if (p.x_shift || p.y_shift) {
        uint8_t shifted[8];
        roll(image, shifted, (8-p.x_shift)%8, (8-p.y_shift)%8);
        memcpy(image, shifted, 8);
    }
    return invalid;
}
