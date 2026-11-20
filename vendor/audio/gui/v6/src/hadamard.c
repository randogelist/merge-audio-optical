#include "hadamard.h"

#include <stdio.h>
#include <string.h>

/* Natural Sylvester order; applying this transform twice gives 8*identity. */
static void transform_line(int32_t *line, unsigned stride)
{
    for (unsigned span = 1; span < 8; span *= 2) {
        for (unsigned start = 0; start < 8; start += 2*span) {
            for (unsigned k = start; k < start + span; ++k) {
                int32_t a = line[k*stride], b = line[(k+span)*stride];
                line[k*stride] = a+b;
                line[(k+span)*stride] = a-b;
            }
        }
    }
}

void oct_transform_plane(unsigned branch, int32_t plane[64])
{
    if (branch != 1)
        for (unsigned c = 0; c < 8; ++c) transform_line(plane+c, 8);
    if (branch != 0)
        for (unsigned r = 0; r < 8; ++r) transform_line(plane+8*r, 1);
}

void oct_forward(unsigned branch, const uint8_t image[8], int16_t coefficients[64])
{
    int32_t plane[64];
    if (branch > 2) {
        memset(coefficients, 0, 64*sizeof(*coefficients));
        return;
    }
    for (unsigned r = 0; r < 8; ++r)
        for (unsigned c = 0; c < 8; ++c)
            plane[8*r+c] = (image[c] >> r) & 1u;
    oct_transform_plane(branch, plane);
    for (unsigned i = 0; i < 64; ++i) coefficients[i] = (int16_t)plane[i];
}

unsigned oct_inverse(unsigned branch, const int16_t coefficients[64], uint8_t image[8])
{
    int32_t plane[64];
    memset(image, 0, 8);
    if (branch > 2) return 64;
    for (unsigned i = 0; i < 64; ++i) plane[i] = coefficients[i];
    oct_transform_plane(branch, plane);

    /* Even arbitrary int16 coefficients give |numerator| <= 64 * 32768.
       Accepting just the two legal numerators checks exact division and
       binary range simultaneously. */
    const int32_t scale = branch == 2 ? 64 : 8;
    unsigned invalid = 0;
    for (unsigned c = 0; c < 8; ++c) {
        unsigned bits = 0;
        for (unsigned r = 0; r < 8; ++r) {
            int32_t v = plane[8*r+c];
            bits |= (unsigned)(v == scale) << r;
            invalid += (unsigned)(v != 0 && v != scale);
        }
        image[c] = (uint8_t)bits;
    }
    return invalid;
}

/* Independent signed-matrix oracle for H[i,j] = (-1)^popcount(i & j).
   This implementation deliberately does direct matrix sums. */
static int hadamard_sign(unsigned i, unsigned j)
{
    static const int sign[8] = {1,-1,-1,1,-1,1,1,-1};
    return sign[i & j];
}

static int32_t reference_at(const int32_t plane[64], unsigned branch, unsigned r, unsigned c)
{
    int32_t total = 0;
    unsigned row_start = branch == 1 ? r : 0, row_end = branch == 1 ? r+1 : 8;
    unsigned col_start = branch == 0 ? c : 0, col_end = branch == 0 ? c+1 : 8;
    for (unsigned i = row_start; i < row_end; ++i) {
        int vertical = branch == 1 ? 1 : hadamard_sign(r,i);
        for (unsigned j = col_start; j < col_end; ++j) {
            int horizontal = branch == 0 ? 1 : hadamard_sign(j,c);
            total += vertical * horizontal * plane[8*i+j];
        }
    }
    return total;
}

static int check_source(const uint8_t image[8])
{
    int32_t input[64];
    for (unsigned r = 0; r < 8; ++r)
        for (unsigned c = 0; c < 8; ++c) input[8*r+c] = (image[c] >> r) & 1u;
    for (unsigned branch = 0; branch < 3; ++branch) {
        int16_t coeff[64];
        uint8_t returned[8];
        oct_forward(branch, image, coeff);
        for (unsigned r = 0; r < 8; ++r)
            for (unsigned c = 0; c < 8; ++c)
                if (coeff[8*r+c] != reference_at(input, branch, r, c)) return 0;
        if (oct_inverse(branch, coeff, returned) || memcmp(image, returned, 8)) return 0;
    }
    return 1;
}

static int check_off_code(unsigned branch, const int16_t coeff[64])
{
    int32_t input[64];
    uint8_t expected[8] = {0}, actual[8];
    const int32_t scale = branch == 2 ? 64 : 8;
    for (unsigned i = 0; i < 64; ++i) input[i] = coeff[i];
    unsigned invalid = 0;
    for (unsigned r = 0; r < 8; ++r) {
        for (unsigned c = 0; c < 8; ++c) {
            int32_t v = reference_at(input, branch, r, c);
            if (v == scale) expected[c] |= (uint8_t)(1u<<r);
            else if (v != 0) ++invalid;
        }
    }
    return invalid && oct_inverse(branch,coeff,actual) == invalid && !memcmp(expected,actual,8);
}

int oct_transform_selftest(void)
{
    static const uint8_t patterns[][8] = {
        {0}, {255,255,255,255,255,255,255,255},
        {170,170,170,170,170,170,170,170}, {0,255,0,255,0,255,0,255},
        {85,170,85,170,85,170,85,170}, {147,18,45,79,96,173,68,215}
    };
    for (unsigned j = 0; j < 64; ++j) {
        uint8_t single[8] = {0};
        single[j%8] = (uint8_t)(1u << (j/8));
        if (!check_source(single)) goto fail;
    }
    for (unsigned k = 0; k < sizeof(patterns)/sizeof(patterns[0]); ++k)
        if (!check_source(patterns[k])) goto fail;

    for (unsigned branch = 0; branch < 3; ++branch) {
        int16_t coeff[64] = {0};
        coeff[9] = 1; /* Fractional inverse coordinates. */
        if (!check_off_code(branch, coeff)) goto fail;
        coeff[9] = branch == 2 ? 128 : 16; /* Integral but nonbinary. */
        if (!check_off_code(branch, coeff)) goto fail;
        for (unsigned j = 0; j < 64; ++j) coeff[j] = j%3 ? INT16_MIN : INT16_MAX;
        if (!check_off_code(branch, coeff)) goto fail;
    }
    puts("PASS three transforms against direct Sylvester matrix sums: 64 single pixels and 6 patterns.");
    puts("PASS exact inverses and off-code rejection: fractional, nonbinary and extreme coefficients.");
    return 1;
fail:
    fputs("FAIL Walsh-Hadamard forward/inverse self-test.\n", stderr);
    return 0;
}
