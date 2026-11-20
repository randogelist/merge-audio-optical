#ifndef OA_MERGED_UI_H
#define OA_MERGED_UI_H
#include "window.h"

int oa_knob_open(KnobWindow *window);
void oa_knob_begin_run(KnobWindow *window, unsigned side,
                       unsigned speed_units, int benchmark);
void oa_knob_pump(KnobWindow *window);
void oa_knob_close(KnobWindow *window);

/* External native Windows diagnostics. Does not open an engine, GPU or
   playback device. The caller initializes the audio control model first. */
int oa_ui_check(const char *output_directory);
#endif
