#include "close_stats.h"

#include <inttypes.h>

void close_stats_interval(CloseStats *stats, long long gap_ticks, long long hz,
                          long long ready_ticks, double work_ms, int late)
{
    if (hz <= 0 || gap_ticks <= 0 || ready_ticks < 0) return;

    /* 2.550 ms = 51 / 20000 seconds. Split the integer expression to
       preserve strict comparison at the threshold without overflow. */
    long long gap_limit = (hz / 20000) * 51 + ((hz % 20000) * 51) / 20000;
    if (!stats->intervals || gap_ticks < stats->gap_min_ticks)
        stats->gap_min_ticks = gap_ticks;
    if (gap_ticks > stats->gap_max_ticks) stats->gap_max_ticks = gap_ticks;
    if (ready_ticks > stats->ready_max_ticks) stats->ready_max_ticks = ready_ticks;
    if (work_ms > stats->work_max_ms) stats->work_max_ms = work_ms;
    stats->intervals++;
    stats->gap_sum_ticks += (uint64_t)gap_ticks;
    stats->ready_sum_ticks += (uint64_t)ready_ticks;
    stats->work_sum_ms += work_ms;
    stats->over_2_550_ms += (gap_ticks > gap_limit);
    stats->ready_late += (late != 0);
}

void close_stats_print(FILE *out, const CloseStats *stats, long long hz)
{
    if (!stats->intervals || hz <= 0) {
        fputs("CPU_PACED_INTERVALS=0 AVG_FPS=NA AVG_FRAME_MS=NA MIN_FRAME_MS=NA "
              "WORST_FRAME_MS=NA GAPS_OVER_2_550_MS=0 READY_LATE=0\n"
              "CPU_AVG_WORK_MS=NA CPU_MAX_WORK_MS=NA AVG_READY_AFTER_PREVIOUS_MS=NA "
              "MAX_READY_AFTER_PREVIOUS_MS=NA\n", out);
        return;
    }
    const double n = (double)stats->intervals;
    const double ms_per_tick = 1000.0 / (double)hz;
    const double seconds = (double)stats->gap_sum_ticks / (double)hz;
    fprintf(out, "CPU_PACED_INTERVALS=%" PRIu64 " AVG_FPS=%.6f AVG_FRAME_MS=%.6f "
                 "MIN_FRAME_MS=%.6f WORST_FRAME_MS=%.6f GAPS_OVER_2_550_MS=%" PRIu64
                 " READY_LATE=%" PRIu64 "\n",
            stats->intervals, n / seconds, seconds * 1000.0 / n,
            (double)stats->gap_min_ticks * ms_per_tick, (double)stats->gap_max_ticks * ms_per_tick,
            stats->over_2_550_ms, stats->ready_late);
    fprintf(out, "CPU_AVG_WORK_MS=%.6f CPU_MAX_WORK_MS=%.6f AVG_READY_AFTER_PREVIOUS_MS=%.6f "
                 "MAX_READY_AFTER_PREVIOUS_MS=%.6f\n",
            stats->work_sum_ms / n, stats->work_max_ms,
            (double)stats->ready_sum_ticks * ms_per_tick / n,
            (double)stats->ready_max_ticks * ms_per_tick);
}
