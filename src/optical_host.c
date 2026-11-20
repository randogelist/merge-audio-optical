/* Only this translation unit redirects the runner's presentation calls.
   Both upstream trees, including main.c, remain byte-identical. */
#define ccd6_entry oa_original_entry
#define presenter_open oa_presenter_open
#define presenter_set_side oa_presenter_set_side
#define presenter_upload oa_presenter_upload
#define presenter_draw oa_presenter_draw
#define presenter_close oa_presenter_close
#define knob_open oa_knob_open
#define knob_begin_run oa_knob_begin_run
#define knob_pump oa_knob_pump
#define knob_close oa_knob_close
#include "../vendor/optical/src/main.c"
#undef ccd6_entry
#undef presenter_open
#undef presenter_set_side
#undef presenter_upload
#undef presenter_draw
#undef presenter_close
#undef knob_open
#undef knob_begin_run
#undef knob_pump
#undef knob_close

#include "bridge.h"
#include "audio_output.h"
#include "merged_ui.h"

int ccd6_entry(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--ui-check")) {
        /* Exercises the real interface in external Windows CI. No optical
           engine or presenter is created, and no frame starts playback. */
        oa_bridge_begin(0);
        oa_output_begin(1);
        int result = oa_ui_check(argv[2]);
        int audio_ok = oa_output_end();
        return result ? result : audio_ok ? 0 : 1;
    }
    char **forwarded = calloc((size_t)argc + 1u, sizeof *forwarded);
    if (!forwarded) return 1;
    int count = 0, enabled = 1, help = 0;
    for (int i = 0; i < argc; ++i) {
        if (i && !strcmp(argv[i], "--audio-off")) enabled = 0;
        else {
            if (i && !strcmp(argv[i], "--help")) help = 1;
            forwarded[count++] = argv[i];
        }
    }
    if (help) {
        puts("OpticalAudio.exe: original six-view optical runner plus Audio-Anchor.\n"
             "One window: Optical, Operators and Sound control pages.\n"
             "Additional option: --audio-off (original optical execution without sound).\n"
             "Audio follows accepted observer rasters before GPU palette controls.\n"
             "The original CPU topology and discrete Direct3D12 requirements apply.");
        enabled = 0;
    }
    oa_bridge_begin(enabled);
    oa_output_begin(enabled);
    int result = oa_original_entry(count, forwarded);
    int audio_ok = oa_output_end();
    free(forwarded);
    return result ? result : audio_ok ? 0 : 1;
}
