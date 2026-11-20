#ifndef CCD6_PROBE_H
#define CCD6_PROBE_H
#include "telemetry.h"
#include "trial.h"

enum {
    CCD6_PROBE_WARM = 8,
    CCD6_PROBE_MEASURE = 64,
    CCD6_PROBE_FRAMES = 1 + CCD6_PROBE_WARM + CCD6_PROBE_MEASURE
};

typedef struct Probe Probe;
Probe *probe_open(unsigned side, unsigned speed_units);
/* The CPU publisher owns cpu_pub. The GPU worker owns both graphics event
   kinds. Producers may call concurrently, including GPU before CPU logging. */
void probe_record(Probe *probe, const TelemetryEvent *event);
/* CPU producer only, immediately after recording cpu_pub. A measured
   irrevocable timing miss can end the trial before all 64 measurements. */
int probe_failed_prefix(const Probe *probe, long long hz);
/* Call after both producers have joined. A completed measurement of a slow
   candidate is successful and records its performance flags in the result. */
int probe_result(Probe *probe, long long hz, Ccd6Trial *out);
/* The standalone child uses the same assessment, then writes its result. */
int probe_save(Probe *probe, const char *path, long long hz);
void probe_close(Probe *probe);
#endif
