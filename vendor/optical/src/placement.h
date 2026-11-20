#ifndef QFT512_CCD6_PLACEMENT_H
#define QFT512_CCD6_PLACEMENT_H
enum {
    CCD6_FIRST_OPERATOR_LP = 16,
    CCD6_OPERATOR_COUNT = 6,
    CCD6_PUBLISHER_LP = 28,
    CCD6_CSV_LP = 29,
    CCD6_GPU_LP = 30,
    CCD6_GUI_LP = 31
};
/* Quiet trials retain the first placement/affinity report and all errors. */
void ccd6_quiet_trials(int on);
int ccd6_trials_quiet(void);
int set_bind_process(void);
int set_pin(unsigned cpu);
#endif
