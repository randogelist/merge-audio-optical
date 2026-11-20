#ifndef XY400_FADER_H
#define XY400_FADER_H

#include <windows.h>

/* Delivered synchronously after user input changes the control. wParam is
   the child control ID; lParam is the candidate ID or actual axis value. */
#define FADER_CHANGED (WM_APP + 41)

int fader_register(HINSTANCE instance);
HWND fader_create(HWND parent, int control_id, int initial_id);
/* Axes 0, 1 and 2 select X shift (0..7 px), Y shift (0..7 px) and
   coefficient gain (1..8), respectively. */
HWND fader_create_axis(HWND parent, int control_id, unsigned axis, unsigned value);
/* Additional faders use integer positions and a separately formatted readout.
   The control copies the label and the display value. */
HWND fader_create_range(HWND parent,int control_id,const wchar_t *label,
                        int minimum,int maximum,int value);
void fader_readout(HWND fader,const wchar_t *text);
/* Quiet synchronization. Values outside the control's range are ignored. */
void fader_set(HWND fader, unsigned value);
void fader_set_scale(HWND fader,unsigned dpi);
void fader_background(HWND fader, COLORREF color);
/* Call from the main message loop before dialog keyboard translation. */
int fader_route_wheel(HWND parent, const MSG *message);

#endif
