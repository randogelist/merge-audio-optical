#ifndef QFT512_ADAPTIVE400_WINDOW_H
#define QFT512_ADAPTIVE400_WINDOW_H
#include <windows.h>
#include "loop.h"
#include "spectrum.h"
#include "views.h"

enum {
    CONTROL_PRESET_A=5101, CONTROL_PRESET_B, CONTROL_PRESET_C, CONTROL_ANGLE,
    CONTROL_PLAY, CONTROL_STEP, CONTROL_RESTART, CONTROL_LOOP_SPEED,
    CONTROL_RADIUS=5109, CONTROL_START_RE, CONTROL_START_IM,
    CONTROL_HUE, CONTROL_SATURATION, CONTROL_EXPOSURE, CONTROL_CONTRAST, CONTROL_RESET_COLORS, CONTROL_MAPPING,
    CONTROL_VIEW_QFT, CONTROL_VIEW_MF08, CONTROL_VIEW_GR, CONTROL_VIEW_PH07,
    CONTROL_VIEW_HALLEY, CONTROL_VIEW_BERRY
};
typedef struct {
    HWND hwnd,canvas,angle_slider,radius_slider,start_re_slider,start_im_slider,speed_slider;
    HWND mapping_combo,hue_slider,saturation_slider,exposure_slider,contrast_slider;
    HWND status_label,detail_label,presets[3],play_button,step_button;
    HWND rates_label,quality_label,work_label;
    HFONT text_font,label_font,title_font;
    int quit,playing,preset,dpi,panel_x,panel_width,canvas_side,over_budget,probe_locked;
    int keep_ramp_controls,mapping_open,view;
    Spectrum spectrum;
    PaletteMapping mapping_before_open;
    LoopSpec spec,saved[3];
    unsigned speed_units,revision,step_requests,shown_revision,shown_phase,source_side,scout_side;
    unsigned last_side,last_measured,last_verified,last_presented;
    double last_cpu_fps;
} KnobWindow;
int knob_open(KnobWindow *w);
void knob_begin_run(KnobWindow *w,unsigned side,unsigned speed_units,int benchmark);
void knob_scout_progress(KnobWindow *w,unsigned side,unsigned trial,unsigned best,
                         unsigned visited,unsigned domain,int exact);
void knob_scout_result(KnobWindow *w,unsigned side,double fps,unsigned measured,
                       unsigned verified,unsigned presented);
void knob_pump(KnobWindow *w);
void knob_status(KnobWindow *w,unsigned displayed,unsigned computing,
                 double last_ms,const wchar_t *stage,unsigned shown_phase);
void knob_performance(KnobWindow *w,unsigned side,unsigned m,double cpu_fps,
                      double gpu_fps,double work_ms,int over_budget);
void knob_close(KnobWindow *w);
#endif
