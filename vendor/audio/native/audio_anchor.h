#ifndef AUDIO_ANCHOR_H
#define AUDIO_ANCHOR_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(AA_BUILD_DLL)
#define AA_API __declspec(dllexport)
#elif defined(__GNUC__) && !defined(_WIN32)
#define AA_API __attribute__((visibility("default")))
#else
#define AA_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct aa_renderer aa_renderer;

enum {
    AA_OK = 0,
    AA_BAD_FRAME = 1,
    AA_BAD_ARGUMENT = 2
};

/* Each instance owns its own stream history. Serialize calls on an instance.
   Create returns NULL on allocation failure. Reset returns to a black baseline. */
AA_API aa_renderer *aa_renderer_create(void);
AA_API void aa_renderer_destroy(aa_renderer *renderer);
AA_API void aa_renderer_reset(aa_renderer *renderer);

/* Current output profile. These properties are independent of VXY1. */
AA_API int aa_sample_rate(void);
AA_API int aa_channels(void);
AA_API int aa_frames_per_block(void);

/* Render exactly one VXY1 packet: "VXY1", LE uint32 side, then side*side
   row-major gray8 pixels. Output is interleaved, native-endian signed PCM16.
   sample_capacity counts individual int16_t values. A failed call leaves
   both the renderer history and output unchanged. */
AA_API int aa_renderer_render(aa_renderer *renderer, const uint8_t *packet,
                              size_t bytes, int16_t *out, size_t sample_capacity);

/* Render the same frame directly from its contiguous gray8 plane. Row zero
   is the top row, and x increases to the right. Pass exactly side*side bytes
   for a nonzero side. The plane is borrowed only for this call. PCM capacity
   and failure behavior are identical to aa_renderer_render. */
AA_API int aa_renderer_render_gray8(aa_renderer *renderer, uint32_t side,
                                    const uint8_t *pixels, size_t pixel_bytes,
                                    int16_t *out, size_t sample_capacity);

#ifdef __cplusplus
}
#endif
#endif
