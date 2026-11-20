#ifndef OA_AUDIO_OUTPUT_H
#define OA_AUDIO_OUTPUT_H
#include <stdint.h>
#include "frame_map.h"

/* The optical producer borrows its grid only during push. All synthesis and
   device calls belong to the separate audio worker. */
void oa_output_begin(int enabled);
void oa_output_push(const uint8_t gray[OA_GRID_PIXELS], long long accepted_qpc);
void oa_output_fault(const char *reason);
int oa_output_end(void);
#endif
