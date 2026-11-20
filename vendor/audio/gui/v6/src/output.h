#ifndef XY400_SOUND_OUTPUT_H
#define XY400_SOUND_OUTPUT_H

#include <stdint.h>
#include "sound.h"

typedef enum {
    OUTPUT_OFF, OUTPUT_STARTING, OUTPUT_PLAYING, OUTPUT_STOPPING, OUTPUT_ERROR
} OutputState;

typedef struct {
    OutputState state;
    /* frames: input images submitted as PCM. underruns: missing 2.5 ms
       image slots submitted to the DSP. overruns: dropped input images. */
    uint64_t frames, underruns, overruns;
    char message[160];
} OutputView;

/* Called by the UI thread. Start and stop return to the window immediately.
   Call close after the engine's last producer has been joined. */
void output_init(void);
int output_start(void);
void output_stop(void);
void output_close(void);
void output_settings(const SoundSettings *settings);
void output_snapshot(OutputView *out);

/* One checker thread publishes a borrowed 3 x 64 signed coefficient frame.
   Never blocks, allocates, renders, or calls a device. */
void output_push(const int16_t coefficients[3][64]);

#endif
