#include "adaptive.h"
#include <math.h>

void adaptive_reset(AdaptiveQuality *quality)
{
    quality->microsteps=1;
    quality->comfortable=0;
}

void adaptive_observe(AdaptiveQuality *quality,double work_ms,int late)
{
    if (!isfinite(work_ms) || work_ms<0.0 || late || work_ms>2.15) {
        if (quality->microsteps>1) quality->microsteps/=2;
        quality->comfortable=0;
    } else if (work_ms<=1.10 && quality->microsteps<ADAPTIVE_MAX_STEPS) {
        if (++quality->comfortable>=24) {
            quality->microsteps*=2;
            quality->comfortable=0;
        }
    } else {
        quality->comfortable=0;
    }
}
