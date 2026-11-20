/* Embed the original implementation under private names. Its input reducer,
   default-route behavior, renderer state and reset logic remain unchanged.
   The ordinary AudioAnchor API can coexist in differential-test executables. */
#define aa_renderer oa_native_renderer
#define aa_sample_rate oa_native_sample_rate
#define aa_channels oa_native_channels
#define aa_frames_per_block oa_native_frames_per_block
#define aa_renderer_reset oa_native_renderer_reset
#define aa_renderer_create oa_native_renderer_create
#define aa_renderer_destroy oa_native_renderer_destroy
#define aa_renderer_render_gray8 oa_native_renderer_render_gray8
#define aa_renderer_render oa_native_renderer_render
#include "../vendor/audio/native/audio_anchor.c"
#undef aa_renderer
#undef aa_sample_rate
#undef aa_channels
#undef aa_frames_per_block
#undef aa_renderer_reset
#undef aa_renderer_create
#undef aa_renderer_destroy
#undef aa_renderer_render_gray8
#undef aa_renderer_render

#include "audio_renderer.h"
#include <limits.h>

struct OARenderer { oa_native_renderer *native; };

OARenderer *oa_renderer_create(void)
{
    OARenderer *renderer = malloc(sizeof *renderer);
    if (!renderer) return NULL;
    renderer->native = oa_native_renderer_create();
    if (!renderer->native) { free(renderer); return NULL; }
    return renderer;
}

void oa_renderer_destroy(OARenderer *renderer)
{
    if (!renderer) return;
    oa_native_renderer_destroy(renderer->native);
    free(renderer);
}

void oa_renderer_reset(OARenderer *renderer)
{
    if (renderer) oa_native_renderer_reset(renderer->native);
}

static int native_routes(const OperatorChain chains[OA_AUDIO_LANES])
{
    for (unsigned lane = 0; lane < OA_AUDIO_LANES; ++lane) {
        const OperatorChain *chain = &chains[lane];
        if (chain->depth != 1 || chain->layers[0].id != lane) return 0;
        BankPreset p = chain->layers[0].preset, original = bank_ops[lane].preset;
        if (p.x_shift != original.x_shift || p.y_shift != original.y_shift ||
            p.gain != original.gain) return 0;
    }
    return 1;
}

/* The original session monitor preserves quiet coefficients and scales a
   louder plane to peak 512 with signed nearest rounding. int64 intermediates
   cover both the bitplane sum and the scaling product. */
static void monitor(const int32_t exact[64], int16_t out[64])
{
    int64_t peak = 0;
    for (unsigned i = 0; i < 64; ++i) {
        int64_t value = exact[i];
        int64_t magnitude = value < 0 ? -value : value;
        if (magnitude > peak) peak = magnitude;
    }
    for (unsigned i = 0; i < 64; ++i) {
        if (peak <= 512) out[i] = (int16_t)exact[i];
        else {
            int64_t scaled = (int64_t)exact[i] * 512;
            scaled += scaled < 0 ? -peak / 2 : peak / 2;
            out[i] = (int16_t)(scaled / peak);
        }
    }
}

static int custom_planes(const OperatorChain chains[OA_AUDIO_LANES],
                          const uint8_t gray[64], int16_t out[3][64])
{
    uint8_t packed[8][8] = {{0}};
    for (unsigned bit = 0; bit < 8; ++bit)
        for (unsigned row = 0; row < 8; ++row)
            for (unsigned col = 0; col < 8; ++col)
                packed[bit][col] |= (uint8_t)(((gray[8 * row + col] >> bit) & 1u) << row);

    for (unsigned lane = 0; lane < OA_AUDIO_LANES; ++lane) {
        int64_t weighted[64] = {0};
        for (unsigned bit = 0; bit < 8; ++bit) {
            int32_t plane[64];
            /* Reuse binary kernels even for Haar/5/3 integer lifting. Do not
               assume those rounded operators are linear on arbitrary gray8. */
            chain_forward(&chains[lane], packed[bit], plane);
            for (unsigned i = 0; i < 64; ++i)
                weighted[i] += (int64_t)plane[i] * (INT64_C(1) << bit);
        }
        int32_t exact[64];
        for (unsigned i = 0; i < 64; ++i) {
            int64_t value = weighted[i];
            value = (value + (value < 0 ? -127 : 127)) / 255;
            /* Valid original chains bound this by 512^3. Keep the narrowing
               explicit if a future upstream contract changes. */
            if (value < INT32_MIN || value > INT32_MAX) return 0;
            exact[i] = (int32_t)value;
        }
        monitor(exact, out[lane]);
    }
    return 1;
}

int oa_renderer_render(OARenderer *renderer, const OAAudioControls *controls,
                        const uint8_t gray[64], int16_t pcm[240])
{
    if (!renderer || !renderer->native || !gray || !pcm || !oa_controls_valid(controls))
        return AA_BAD_ARGUMENT;
    OperatorChain chains[OA_AUDIO_LANES];
    oa_controls_chains(controls, chains);
    if (native_routes(chains)) {
        renderer->native->settings = controls->sound;
        int result = oa_native_renderer_render_gray8(renderer->native, 8, gray, 64, pcm, 240);
        if (result != AA_OK) return result;
    } else {
        int16_t planes[OA_AUDIO_LANES][64];
        if (!custom_planes(chains, gray, planes)) return AA_BAD_ARGUMENT;
        renderer->native->settings = controls->sound;
        sound_render(&renderer->native->sound, &renderer->native->settings,
                     (const int16_t (*)[64])planes, pcm);
    }
    if (controls->muted) memset(pcm, 0, 240 * sizeof *pcm);
    return AA_OK;
}
