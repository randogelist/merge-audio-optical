#ifndef CCD6_TRIAL_H
#define CCD6_TRIAL_H

typedef struct {
    unsigned side, speed_units, cpu_pass, gpu_all, frames;
    unsigned ready_late, verified, presented, valid_last;
    double fps, min_gap_ms, max_gap_ms;
} Ccd6Trial;

#endif
