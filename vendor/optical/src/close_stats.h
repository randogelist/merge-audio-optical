#ifndef QFT512_CLOSE_STATS_H
#define QFT512_CLOSE_STATS_H

#include <stdint.h>
#include <stdio.h>

/* Zero-initialize for each trial. Only the publisher writes these fields. */
typedef struct {
    uint64_t intervals;
    uint64_t over_2_550_ms;
    uint64_t ready_late;
    uint64_t gap_sum_ticks;
    long long gap_min_ticks;
    long long gap_max_ticks;
    uint64_t ready_sum_ticks;
    long long ready_max_ticks;
    double work_sum_ms;
    double work_max_ms;
} CloseStats;

/* Record one uninterrupted play interval. All ticks share the same QPC clock. */
void close_stats_interval(CloseStats *stats, long long gap_ticks, long long hz,
                          long long ready_ticks, double work_ms, int late);
void close_stats_print(FILE *out, const CloseStats *stats, long long hz);

#endif
