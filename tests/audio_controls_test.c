#include "audio_renderer.h"
#include "audio_anchor.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "audio_controls_test:%d: %s\n", __LINE__, #expr); return 0; \
} } while (0)

enum { SAMPLES = 240 };
static SoundState reference_state;

static void image(uint8_t gray[64], unsigned frame)
{
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 8; ++x) {
            unsigned v = 19*x + 71*y + 113*frame + 37*x*y;
            gray[8*y+x] = (uint8_t)(v ^ (v >> 3) ^ (v << 2));
        }
}

static int silent(const int16_t pcm[SAMPLES])
{
    for (unsigned i = 0; i < SAMPLES; ++i) if (pcm[i]) return 0;
    return 1;
}

static void reference_reset(void)
{
    SoundSettings settings;
    const int16_t black[3][64] = {{0}};
    int16_t discard[SAMPLES];
    sound_default(&settings);
    sound_reset(&reference_state);
    sound_render(&reference_state, &settings, black, discard);
}

/* The released bank API on binary images is an independent route to the
   native default planes. It does not use the new renderer or its reducer. */
static void default_planes(const uint8_t gray[64], int16_t planes[3][64])
{
    for (unsigned lane = 0; lane < 3; ++lane) {
        int64_t sum[64] = {0};
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint8_t packed[8] = {0};
            int16_t transformed[64];
            for (unsigned y = 0; y < 8; ++y)
                for (unsigned x = 0; x < 8; ++x)
                    packed[x] |= (uint8_t)(((gray[8*y+x] >> bit) & 1u) << y);
            bank_forward(lane, bank_ops[lane].preset, packed, transformed);
            for (unsigned i = 0; i < 64; ++i)
                sum[i] += (int64_t)transformed[i] * (INT64_C(1) << bit);
        }
        for (unsigned i = 0; i < 64; ++i) {
            int64_t magnitude = sum[i] < 0 ? -sum[i] : sum[i];
            int value = (int)((magnitude + 127) / 255);
            planes[lane][i] = (int16_t)(sum[i] < 0 ? -value : value);
        }
    }
}

static int model(void)
{
    OAAudioControls controls;
    oa_controls_default(&controls);
    CHECK(oa_controls_valid(&controls) && !controls.muted);
    for (unsigned id = 0; id < SOUND_CONTROL_COUNT; ++id)
        CHECK(controls.sound.value[id] == sound_controls[id].initial);
    for (unsigned lane = 0; lane < 3; ++lane)
        for (unsigned slot = 0; slot < CHAIN_MAX; ++slot) {
            const OAAudioSlot *s = &controls.slots[lane][slot];
            CHECK(s->enabled == (slot == 0) && s->selected == lane);
            for (unsigned id = 0; id < BANK_COUNT; ++id)
                CHECK(!memcmp(&s->remembered[id], &bank_ops[id].preset, sizeof(BankPreset)));
        }
    OAAudioControls original = controls;
    CHECK(!oa_controls_sound(&controls, SOUND_CONTROL_COUNT, 50));
    CHECK(!oa_controls_sound(&controls, SOUND_VOLUME, 101));
    CHECK(!oa_controls_select(&controls, 3, 0, 0));
    CHECK(!oa_controls_select(&controls, 0, CHAIN_MAX, 0));
    CHECK(!oa_controls_select(&controls, 0, 0, BANK_COUNT));
    CHECK(!oa_controls_axis(&controls, 0, 0, 3, 0));
    CHECK(!oa_controls_axis(&controls, 0, 0, 0, 8));
    CHECK(!oa_controls_axis(&controls, 0, 0, 2, 0));
    CHECK(!oa_controls_axis(&controls, 0, 0, 2, 9));
    CHECK(!oa_controls_enable(&controls, 0, 0, -1));
    CHECK(!oa_controls_enable(&controls, 0, 0, 2));
    CHECK(!oa_controls_move(&controls, 0, 3, 0));
    CHECK(!memcmp(&controls, &original, sizeof controls));
    CHECK(!oa_controls_valid(NULL) && !oa_controls_sound(NULL, 0, 0));

    CHECK(oa_controls_select(&controls, 0, 0, 3));
    CHECK(oa_controls_axis(&controls, 0, 0, 0, 5));
    CHECK(oa_controls_axis(&controls, 0, 0, 1, 6));
    CHECK(oa_controls_axis(&controls, 0, 0, 2, 8));
    CHECK(oa_controls_select(&controls, 0, 0, 9));
    CHECK(oa_controls_axis(&controls, 0, 0, 0, 1));
    CHECK(oa_controls_axis(&controls, 0, 0, 1, 2));
    CHECK(oa_controls_axis(&controls, 0, 0, 2, 7));
    CHECK(oa_controls_select(&controls, 0, 0, 3));
    CHECK(controls.slots[0][0].remembered[3].x_shift == 5);
    CHECK(controls.slots[0][0].remembered[3].y_shift == 6);
    CHECK(controls.slots[0][0].remembered[3].gain == 8);
    CHECK(oa_controls_enable(&controls, 0, 1, 1));
    OAAudioSlot moving = controls.slots[0][0];
    CHECK(oa_controls_move(&controls, 0, 0, 2));
    CHECK(!memcmp(&controls.slots[0][2], &moving, sizeof moving));
    OperatorChain chains[3];
    oa_controls_chains(&controls, chains);
    CHECK(chains[0].depth == 2 && chains[0].layers[0].id == 0 && chains[0].layers[1].id == 3);
    CHECK(chains[0].layers[1].preset.gain == 8 && chain_valid(&chains[0]));
    CHECK(oa_controls_move(&controls, 0, 2, 0));
    CHECK(!memcmp(&controls.slots[0][0], &moving, sizeof moving));
    CHECK(oa_controls_enable(&controls, 0, 0, 0));
    CHECK(oa_controls_enable(&controls, 0, 1, 0));
    CHECK(oa_controls_enable(&controls, 0, 2, 0));
    oa_controls_chains(&controls, chains);
    CHECK(chains[0].depth == 0 && chain_valid(&chains[0]));

    OperatorChain untouched[3];
    memset(untouched, 0xa5, sizeof untouched);
    memcpy(chains, untouched, sizeof chains);
    controls.slots[2][2].remembered[9].gain = 0;
    CHECK(!oa_controls_valid(&controls));
    oa_controls_chains(&controls, chains);
    CHECK(!memcmp(chains, untouched, sizeof chains));
    return 1;
}

static int default_equivalence(void)
{
    OAAudioControls controls;
    oa_controls_default(&controls);
    OARenderer *actual = oa_renderer_create();
    aa_renderer *baseline = aa_renderer_create();
    CHECK(actual && baseline);
    uint8_t gray[64];
    int16_t got[SAMPLES], expected[SAMPLES];
    unsigned audible = 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        if (pass) { oa_renderer_reset(actual); aa_renderer_reset(baseline); }
        for (unsigned frame = 0; frame < 96; ++frame) {
            image(gray, frame / 2);
            CHECK(oa_renderer_render(actual, &controls, gray, got) == AA_OK);
            CHECK(aa_renderer_render_gray8(baseline, 8, gray, 64, expected, SAMPLES) == AA_OK);
            CHECK(!memcmp(got, expected, sizeof got));
            audible += !silent(got);
        }
    }
    CHECK(audible);
    oa_renderer_destroy(actual);
    aa_renderer_destroy(baseline);
    return 1;
}

static int settings_reference(void)
{
    OAAudioControls controls;
    oa_controls_default(&controls);
    OARenderer *actual = oa_renderer_create();
    CHECK(actual);
    reference_reset();
    unsigned frame = 0;
    for (unsigned id = 0; id < SOUND_CONTROL_COUNT; ++id) {
        for (unsigned end = 0; end < 2; ++end) {
            unsigned value = end ? sound_controls[id].maximum : sound_controls[id].minimum;
            CHECK(oa_controls_sound(&controls, id, value));
            for (unsigned repeat = 0; repeat < 3; ++repeat) {
                uint8_t gray[64];
                int16_t planes[3][64], got[SAMPLES], expected[SAMPLES];
                image(gray, ++frame);
                default_planes(gray, planes);
                sound_render(&reference_state, &controls.sound,
                             (const int16_t (*)[64])planes, expected);
                CHECK(oa_renderer_render(actual, &controls, gray, got) == AA_OK);
                CHECK(!memcmp(got, expected, sizeof got));
            }
        }
    }
    oa_renderer_destroy(actual);
    printf("AUDIO_SETTINGS_REFERENCE=PASS CONTROLS=%u BLOCKS=%u\n",
           (unsigned)SOUND_CONTROL_COUNT, frame);
    return 1;
}

static int mute_continuity(void)
{
    OAAudioControls controls;
    oa_controls_default(&controls);
    OARenderer *actual = oa_renderer_create();
    aa_renderer *baseline = aa_renderer_create();
    CHECK(actual && baseline);
    int16_t got[SAMPLES], expected[SAMPLES];
    uint8_t gray[64];
    unsigned after_unmute = 0;
    for (unsigned frame = 0; frame < 100; ++frame) {
        controls.muted = frame >= 12 && frame < 72;
        image(gray, frame);
        CHECK(oa_renderer_render(actual, &controls, gray, got) == AA_OK);
        CHECK(aa_renderer_render_gray8(baseline, 8, gray, 64, expected, SAMPLES) == AA_OK);
        if (controls.muted) CHECK(silent(got));
        else CHECK(!memcmp(got, expected, sizeof got));
        if (frame >= 72) after_unmute += !silent(got);
    }
    CHECK(after_unmute);
    oa_renderer_destroy(actual);
    aa_renderer_destroy(baseline);
    return 1;
}

static int failure_atomicity(void)
{
    OAAudioControls controls;
    oa_controls_default(&controls);
    OARenderer *actual = oa_renderer_create();
    aa_renderer *baseline = aa_renderer_create();
    CHECK(actual && baseline);
    int16_t got[SAMPLES], sentinel[SAMPLES], expected[SAMPLES];
    uint8_t gray[64];
    for (unsigned i = 0; i < SAMPLES; ++i) sentinel[i] = (int16_t)(-22000 + (int)i);
    for (unsigned fault = 0; fault < 9; ++fault) {
        OAAudioControls invalid = controls;
        if (fault == 0) invalid.sound.value[SOUND_VOLUME] = 101;
        if (fault == 1) invalid.slots[0][0].selected = BANK_COUNT;
        if (fault == 2) invalid.slots[2][2].remembered[9].gain = 0;
        if (fault == 3) invalid.slots[1][1].enabled = 2;
        if (fault == 4) invalid.muted = 2;
        image(gray, fault + 400);
        memcpy(got, sentinel, sizeof got);
        CHECK(oa_renderer_render(fault == 5 ? NULL : actual,
                                  fault == 6 ? NULL : &invalid,
                                  fault == 7 ? NULL : gray,
                                  fault == 8 ? NULL : got) == AA_BAD_ARGUMENT);
        CHECK(!memcmp(got, sentinel, sizeof got));
        CHECK(oa_renderer_render(actual, &controls, gray, got) == AA_OK);
        CHECK(aa_renderer_render_gray8(baseline, 8, gray, 64, expected, SAMPLES) == AA_OK);
        CHECK(!memcmp(got, expected, sizeof got));
    }
    oa_renderer_destroy(actual);
    aa_renderer_destroy(baseline);
    return 1;
}

/* A 0/255 image has the original binary interpretation. This oracle runs
   the released chain once, not the adapter's eight-plane route. */
static void binary_planes(const OperatorChain chains[3], const uint8_t gray[64],
                           int16_t planes[3][64])
{
    uint8_t packed[8] = {0};
    for (unsigned row = 0; row < 8; ++row)
        for (unsigned col = 0; col < 8; ++col)
            if (gray[8*row+col]) packed[col] |= (uint8_t)(1u << row);
    for (unsigned lane = 0; lane < 3; ++lane) {
        int32_t exact[64];
        chain_forward(&chains[lane], packed, exact);
        int64_t peak = 0;
        for (unsigned i = 0; i < 64; ++i) {
            int64_t magnitude = exact[i] < 0 ? -(int64_t)exact[i] : exact[i];
            if (magnitude > peak) peak = magnitude;
        }
        for (unsigned i = 0; i < 64; ++i) {
            int64_t magnitude = exact[i] < 0 ? -(int64_t)exact[i] : exact[i];
            int64_t rounded = peak <= 512 ? magnitude : (magnitude*512 + peak/2)/peak;
            planes[lane][i] = (int16_t)(exact[i] < 0 ? -rounded : rounded);
        }
    }
}

static int custom_routes(void)
{
    OARenderer *actual = oa_renderer_create();
    CHECK(actual);
    reference_reset();
    unsigned frame = 0;
    for (unsigned bank = 0; bank < BANK_COUNT; ++bank) {
        for (unsigned depth = 0; depth <= CHAIN_MAX; ++depth) {
            OAAudioControls controls;
            oa_controls_default(&controls);
            for (unsigned lane = 0; lane < 3; ++lane)
                for (unsigned slot = 0; slot < CHAIN_MAX; ++slot) {
                    CHECK(oa_controls_select(&controls, lane, slot, (bank+lane+slot)%BANK_COUNT));
                    CHECK(oa_controls_axis(&controls, lane, slot, 0, (bank+lane+slot)%8));
                    CHECK(oa_controls_axis(&controls, lane, slot, 1, (7+lane-slot)%8));
                    CHECK(oa_controls_axis(&controls, lane, slot, 2, 8));
                    CHECK(oa_controls_enable(&controls, lane, slot, slot < depth));
                }
            OperatorChain chains[3];
            oa_controls_chains(&controls, chains);
            for (unsigned repeat = 0; repeat < 3; ++repeat) {
                uint8_t gray[64];
                int16_t planes[3][64], got[SAMPLES], expected[SAMPLES];
                image(gray, ++frame);
                for (unsigned i = 0; i < 64; ++i) gray[i] = gray[i] >= 128 ? 255 : 0;
                binary_planes(chains, gray, planes);
                sound_render(&reference_state, &controls.sound,
                             (const int16_t (*)[64])planes, expected);
                CHECK(oa_renderer_render(actual, &controls, gray, got) == AA_OK);
                CHECK(!memcmp(got, expected, sizeof got));
            }
        }
    }
    oa_renderer_destroy(actual);

    /* Exercise full-range grayscale under maximum legal depth/gain for every
       operator. The unsigned UI domain cannot create narrowing overflow. */
    actual = oa_renderer_create();
    CHECK(actual);
    for (unsigned bank = 0; bank < BANK_COUNT; ++bank) {
        OAAudioControls controls;
        oa_controls_default(&controls);
        for (unsigned lane = 0; lane < 3; ++lane)
            for (unsigned slot = 0; slot < CHAIN_MAX; ++slot) {
                CHECK(oa_controls_select(&controls, lane, slot, bank));
                CHECK(oa_controls_axis(&controls, lane, slot, 2, 8));
                CHECK(oa_controls_enable(&controls, lane, slot, 1));
            }
        for (unsigned repeat = 0; repeat < 4; ++repeat) {
            uint8_t gray[64];
            int16_t got[SAMPLES];
            image(gray, 900 + bank*4 + repeat);
            CHECK(oa_renderer_render(actual, &controls, gray, got) == AA_OK);
            for (unsigned i = 0; i < SAMPLES; ++i)
                CHECK(got[i] >= -SOUND_PEAK && got[i] <= SOUND_PEAK);
        }
    }
    oa_renderer_destroy(actual);
    printf("AUDIO_OPERATOR_REFERENCE=PASS BANKS=%u BINARY_BLOCKS=%u MAX_DEPTH=%u MAX_GAIN=8\n",
           (unsigned)BANK_COUNT, frame, (unsigned)CHAIN_MAX);
    return 1;
}

int main(void)
{
    if (!model() || !default_equivalence() || !settings_reference() ||
        !mute_continuity() || !failure_atomicity() || !custom_routes()) return EXIT_FAILURE;
    puts("AUDIO_CONTROLS=PASS DEFAULT_PCM_EXACT=yes MUTE_HISTORY=preserved INVALID_ATOMIC=yes");
    return EXIT_SUCCESS;
}
