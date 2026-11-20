#include "bank_selftest.h"
#include "catalog.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum { PIXELS = 64, PATTERN_COUNT = 6, FIXTURES = PIXELS + PATTERN_COUNT,
       PRESET_COUNT = 5 };

static const BankPreset presets[PRESET_COUNT] = {
    {0,0,1}, {3,0,1}, {0,5,1}, {0,0,8}, {3,5,7}
};

/* bank_reference.py generates these FNV-1a64 golden values using
   direct signed matrix sums or the specified filter equations. Each covers
   the 70 input frames, with row-major coefficients as little-endian int16. */
static const uint64_t golden[BANK_COUNT][PRESET_COUNT] = {
    {UINT64_C(0xbac074cf6d05f9d8), UINT64_C(0x84581cf11995b0c4), UINT64_C(0x2874aa21ca30e1c5), UINT64_C(0x383d9bf51db1fa18), UINT64_C(0x0f2740c59173235d)},
    {UINT64_C(0x3536ef001b0d1d41), UINT64_C(0x49d95eb582e15e3d), UINT64_C(0xa15ece99d5777539), UINT64_C(0x5185eaaf2cb79b15), UINT64_C(0x3c979298cca1d54d)},
    {UINT64_C(0xc7e23f78f316d355), UINT64_C(0xa9d8974ca7c0c641), UINT64_C(0x0ba87a531dc2cff5), UINT64_C(0x6160e3f6c0dd14ff), UINT64_C(0x7b331f6d83aa6e2b)},
    {UINT64_C(0x293ef4aa2dd5d021), UINT64_C(0x64c15f67549195d6), UINT64_C(0x6532de92b512aca1), UINT64_C(0xcb350a25417df135), UINT64_C(0x1127c03c40abc322)},
    {UINT64_C(0xd0ad85ff4e3a572b), UINT64_C(0x71bbcd67094e475b), UINT64_C(0xebcfad57342a44df), UINT64_C(0x939caa892026d520), UINT64_C(0xcd48653dc0595041)},
    {UINT64_C(0x90d3eb05be1e2b96), UINT64_C(0xb8f1d6ea792440af), UINT64_C(0x326c8456cbaba1db), UINT64_C(0x1f61de399c78ad50), UINT64_C(0xce176beae9e55864)},
    {UINT64_C(0x5e533452daeed47d), UINT64_C(0x2bd41d2a62b56cb1), UINT64_C(0xd1b6c3d2183e5145), UINT64_C(0x1002150f267be305), UINT64_C(0xc8e6ccffc4756e55)},
    {UINT64_C(0x7a6837acdfe7a9b1), UINT64_C(0x66e5ce89a9bf111c), UINT64_C(0x3ce52c38a556b7d9), UINT64_C(0x454def789a65a24d), UINT64_C(0x076609d15ec17e00)},
    {UINT64_C(0x7a20e6102af7c327), UINT64_C(0x141945d516f3cec6), UINT64_C(0xd090e6445e0c02ab), UINT64_C(0x3e8dc44430f1e8c0), UINT64_C(0x1771c5fb2babb862)},
    {UINT64_C(0xae06ddacd992bbe8), UINT64_C(0x6814589f698022f9), UINT64_C(0x32b3a94cdedcb9ce), UINT64_C(0xa103f210200f0828), UINT64_C(0xbd8b48c23b090147)},
};

static void fixture(unsigned index, uint8_t image[8])
{
    static const uint8_t patterns[PATTERN_COUNT][8] = {
        {0}, {255,255,255,255,255,255,255,255}, {170,170,170,170,170,170,170,170},
        {0,255,0,255,0,255,0,255}, {85,170,85,170,85,170,85,170},
        {147,18,45,79,96,173,68,215}
    };
    if (index < PIXELS) {
        memset(image, 0, 8);
        image[index % 8] = (uint8_t)(1u << (index / 8));
    } else {
        memcpy(image, patterns[index-PIXELS], 8);
    }
}

static uint64_t hash_coefficients(uint64_t tag, const int16_t coefficients[64])
{
    const uint64_t prime = UINT64_C(0x100000001b3);
    for (unsigned i = 0; i < PIXELS; ++i) {
        const uint16_t v = (uint16_t)coefficients[i];
        tag = (tag ^ (v & 255u)) * prime;
        tag = (tag ^ (v >> 8)) * prime;
    }
    return tag;
}

static int check_preset(unsigned id, unsigned test)
{
    const BankPreset p = test == 0 ? bank_ops[id].preset : presets[test];
    uint64_t tag = UINT64_C(0xcbf29ce484222325);
    for (unsigned i = 0; i < FIXTURES; ++i) {
        uint8_t source[8], returned[8];
        int16_t coefficients[PIXELS];
        fixture(i,source);
        bank_forward(id,p,source,coefficients);
        tag = hash_coefficients(tag,coefficients);
        if (bank_inverse(id,p,coefficients,returned) || memcmp(source,returned,8)) {
            fprintf(stderr,"Candidate %u inverse failed on preset %u, fixture %u.\n",id+1,test,i);
            return 0;
        }
    }
    if (tag == golden[id][test]) return 1;
    fprintf(stderr,"Candidate %u preset %u coefficients differ from the reference: %016" PRIx64 " vs %016" PRIx64 ".\n",
            id+1,test,tag,golden[id][test]);
    return 0;
}

static int check_invalid(unsigned id)
{
    uint8_t returned[8];
    int16_t coefficients[PIXELS] = {0};
    /* 32767 exceeds every candidate's fixed-preset binary-image bound. */
    coefficients[17] = INT16_MAX;
    if (!bank_inverse(id,bank_ops[id].preset,coefficients,returned)) return 0;
    /* One count cannot be produced by the internal gain-seven preset. */
    coefficients[17] = 1;
    return bank_inverse(id,presets[4],coefficients,returned) != 0;
}

int bank_selftest(void)
{
    for (unsigned id = 0; id < BANK_COUNT; ++id) {
        for (unsigned j = 0; j < PRESET_COUNT; ++j)
            if (!check_preset(id,j)) return 0;
        if (!check_invalid(id)) {
            fprintf(stderr,"Candidate %u accepted an off-code coefficient plane.\n",id+1);
            return 0;
        }
    }
    printf("BANK_SELFTEST PASS | %u candidates | %u independent golden fingerprints | %u exact round trips | %u malformed planes rejected\n",
           BANK_COUNT, BANK_COUNT*PRESET_COUNT, BANK_COUNT*PRESET_COUNT*FIXTURES, 2u*BANK_COUNT);
    return 1;
}
