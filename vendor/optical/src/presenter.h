#ifndef CCD32_FRACTAL_PRESENTER_H
#define CCD32_FRACTAL_PRESENTER_H

#include <stddef.h>
#include <stdint.h>
#include "spectrum.h"

typedef struct FractalPresenter FractalPresenter;

/* A single owner thread uses this API. HWND belongs to the permanent image
   child. Keep window message dispatch running on its UI owner until close.
   Width and height set both the maximum and initial source dimensions. */
FractalPresenter *presenter_open(void *hwnd, int width, int height);

/* Start a trial within the original width and height. Completed work is
   retired before the active shape changes. The window retains its last
   displayed image until a fresh verified upload is drawn. Returns 1 on
   success. An invalid shape returns 0 and preserves the current trial. */
int presenter_set_side(FractalPresenter *p, int width, int height);

/* Upload a row-major image of 0xFFRRGGBB uint32 words, top row first. Read its
   bytes back and compare against the caller's immutable input before making
   it available to draw. Supply exactly four bytes per active source pixel.
   Returns 1 on success, setting the verified FNV-1a hash. */
int presenter_upload(FractalPresenter *p, const unsigned char *pixels,
                     size_t bytes, uint64_t *readback_hash);

/* Set display controls on the graphics owner thread. A held verified frame
   can immediately be drawn with the new controls. */
void presenter_set_spectrum(FractalPresenter *p, Spectrum spectrum);

/* Present latest verified image. On successful DXGI acceptance return 1 and
   set accepted_qpc. If busy, hidden, or there is no image, return 0 for retry.
   On failure return -1. Safe to repeat when a held view needs repaint. */
int presenter_draw(FractalPresenter *p, long long *accepted_qpc);

/* Count each published serial once. The wall duration covers all included
   trials, including setup, pauses and drain within the chosen timing window. */
void presenter_print_stats(uint64_t publications, uint64_t verified,
                           uint64_t accepted, double wall_seconds);

void presenter_close(FractalPresenter *p);

#endif
