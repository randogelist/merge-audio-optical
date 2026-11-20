#ifndef CCD32_QFT_FADER_H
#define CCD32_QFT_FADER_H

#include <windows.h>

/* User changes synchronously send the control ID in wParam and value in lParam. */
#define FADER_CHANGED (WM_APP + 41)

int fader_register(HINSTANCE instance);
HWND fader_create_range(HWND parent, int control_id, const wchar_t *label,
                        int minimum, int maximum, int value);
void fader_readout(HWND fader, const wchar_t *text);
/* Draw one tick per value on a short discrete range and accent its reference stop. */
void fader_mark_stops(HWND fader, int reference);
/* Synchronize a preset silently. Out-of-range values are ignored. */
void fader_set(HWND fader, int value);
void fader_background(HWND fader, COLORREF color);
/* Route each wheel message before keyboard or normal message dispatch. */
int fader_route_wheel(HWND parent, const MSG *message);
#endif
