#ifndef QFT_ADAPTIVE_400_H
#define QFT_ADAPTIVE_400_H
#include "engine.h"
enum { ADAPTIVE_FPS=400, ADAPTIVE_MAX_STEPS=8 };

typedef struct {
    unsigned microsteps;
    unsigned comfortable;
} AdaptiveQuality;
void adaptive_reset(AdaptiveQuality *quality);
void adaptive_observe(AdaptiveQuality *quality,double work_ms,int late);

#endif
