#ifndef XY400_RATE_STATS_H
#define XY400_RATE_STATS_H

#include <stdint.h>

typedef struct {
    uint64_t latency_p99_ticks, latency_max_ticks;
    double latency_mean_ticks, latency_sigma_ticks;
    double gap_mean_ticks, gap_sigma_ticks;
} RateStats;

/* offer[i] is taken before waiting for a free payload slot. finish[i] is
   taken after the specified path's output has been checked. Supply one
   path at a time, in original order. Times and reported durations are
   counter ticks. The n-1 completion gaps start at the second completion.
   With a single frame the two gap fields are zero (empty population).
   Returns 0 for missing data, a broken clock/order, or allocation failure.
   Call after the timed work. Inputs are read-only; output is set on success. */
int rate_stats(const uint64_t *offer, const uint64_t *finish, unsigned n,
               RateStats *out);

#endif
