#ifndef OA_BRIDGE_H
#define OA_BRIDGE_H
#include "presenter.h"

void oa_bridge_begin(int enabled);
FractalPresenter *oa_presenter_open(void *hwnd, int width, int height);
int oa_presenter_set_side(FractalPresenter *p, int width, int height);
int oa_presenter_upload(FractalPresenter *p, const unsigned char *pixels,
                        size_t bytes, uint64_t *readback_hash);
int oa_presenter_draw(FractalPresenter *p, long long *accepted_qpc);
void oa_presenter_close(FractalPresenter *p);
#endif
