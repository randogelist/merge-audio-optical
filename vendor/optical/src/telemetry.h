#ifndef QFT512_TELEMETRY_H
#define QFT512_TELEMETRY_H
#include <stdint.h>
#include "loop.h"

typedef struct Telemetry Telemetry;
enum TelemetryKind { TELEMETRY_CPU, TELEMETRY_GPU_VERIFIED, TELEMETRY_GPU_PRESENT };

typedef struct {
    enum TelemetryKind kind;
    uint64_t serial, lap, hash, valid, missed_slots;
    unsigned revision, edge, side, microsteps;
    unsigned phase_start, phase_end, speed_units, segment_count;
    LoopSpec spec;
    int paced, ready_late, view, held;
    long long at_qpc;
    double work_ms, render_ms, gap_ms;
} TelemetryEvent;

/* Keep path valid until close. Submit copies its data before returning.
   Join both producers before close. Each function reports failure to its
   caller, including queue overflow and a failed final file write. */
Telemetry *telemetry_open(const char *path,long long run_id,long long hz);
int telemetry_submit(Telemetry *log,const TelemetryEvent *event);
int telemetry_close(Telemetry *log);
#endif
