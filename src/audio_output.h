#ifndef OA_AUDIO_OUTPUT_H
#define OA_AUDIO_OUTPUT_H
#include <stdint.h>
#include "frame_map.h"
#include "audio_controls.h"

typedef struct {
    int enabled, muted, running, failed;
    uint64_t presented, fresh, held, dropped, queued;
    unsigned pending;
    char message[160];
} OAAudioOutputView;

/* The optical producer borrows its grid only during push. All synthesis and
   device calls belong to the separate audio worker. */
void oa_output_begin(int enabled);
void oa_output_push(const uint8_t gray[OA_GRID_PIXELS], long long accepted_qpc);
void oa_output_fault(const char *reason);
int oa_output_end(void);
/* UI publishes validated whole configurations. The audio worker snapshots
   them at PCM block boundaries; the optical state is never changed. */
void oa_output_controls(OAAudioControls *out);
int oa_output_update(const OAAudioControls *controls);
void oa_output_snapshot(OAAudioOutputView *out);
#endif
