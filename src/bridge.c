#include "bridge.h"
#include "audio_output.h"
#include "frame_map.h"
#include <string.h>

/* The unchanged runner has one presenter, owned by its GPU thread. No
   borrowed optical buffer or GPU resource crosses into the audio worker. */
static struct {
    FractalPresenter *presenter;
    unsigned side;
    int enabled, pending;
    uint8_t gray[OA_GRID_PIXELS];
} tap;

void oa_bridge_begin(int enabled)
{
    memset(&tap, 0, sizeof tap);
    tap.enabled = enabled != 0;
}

FractalPresenter *oa_presenter_open(void *hwnd, int width, int height)
{
    FractalPresenter *p = presenter_open(hwnd, width, height);
    if (p) {
        tap.presenter = p;
        tap.side = width > 0 && width == height ? (unsigned)width : 0;
        tap.pending = 0;
    }
    return p;
}

int oa_presenter_set_side(FractalPresenter *p, int width, int height)
{
    int result = presenter_set_side(p, width, height);
    if (result == 1 && p == tap.presenter) {
        tap.side = width > 0 && width == height ? (unsigned)width : 0;
        tap.pending = 0;
    }
    return result;
}

int oa_presenter_upload(FractalPresenter *p, const unsigned char *pixels,
                        size_t bytes, uint64_t *readback_hash)
{
    int result = presenter_upload(p, pixels, bytes, readback_hash);
    if (result == 1 && tap.enabled && p == tap.presenter) {
        tap.pending = oa_frame_to_gray8(pixels, bytes, tap.side, tap.gray);
        if (!tap.pending) oa_output_fault("invalid accepted optical raster");
    }
    return result;
}

int oa_presenter_draw(FractalPresenter *p, long long *accepted_qpc)
{
    int result = presenter_draw(p, accepted_qpc);
    if (result == 1 && tap.enabled && p == tap.presenter && tap.pending) {
        oa_output_push(tap.gray, accepted_qpc ? *accepted_qpc : 0);
        tap.pending = 0;
    }
    return result;
}

void oa_presenter_close(FractalPresenter *p)
{
    if (p == tap.presenter) {
        tap.presenter = NULL;
        tap.pending = 0;
        tap.side = 0;
    }
    presenter_close(p);
}
