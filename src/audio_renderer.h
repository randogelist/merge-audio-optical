#ifndef OA_AUDIO_RENDERER_H
#define OA_AUDIO_RENDERER_H

#include <stdint.h>
#include "audio_anchor.h"
#include "audio_controls.h"

typedef struct OARenderer OARenderer;

OARenderer *oa_renderer_create(void);
void oa_renderer_destroy(OARenderer *renderer);
void oa_renderer_reset(OARenderer *renderer);
/* One persistent instance per audio stream; serialize all calls. The model
   and gray plane are borrowed only during this call. Muting zeros output
   after normal DSP/history processing. Bad arguments leave output/history
   unchanged. Exactly 64 input pixels and 240 output samples are required. */
int oa_renderer_render(OARenderer *renderer, const OAAudioControls *controls,
                        const uint8_t gray[64], int16_t pcm[240]);

#endif
