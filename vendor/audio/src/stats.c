#include "stats.h"
#include <math.h>
#include <stdlib.h>

typedef struct {
    uint64_t origin;
    unsigned n;
    double mean, m2;
} Moments;

/* Subtract the first observation in integer ticks so a large common offset
   cannot erase sub-double-ULP differences before computing the variance. */
static void observe(Moments *m, uint64_t ticks)
{
    if (!m->n) m->origin = ticks;
    double value = ticks >= m->origin ? (double)(ticks - m->origin)
                                       : -(double)(m->origin - ticks);
    double delta = value - m->mean;
    ++m->n;
    m->mean += delta / m->n;
    m->m2 += delta * (value - m->mean);
}

static int cmp_ticks(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

int rate_stats(const uint64_t *offer, const uint64_t *finish, unsigned n,
               RateStats *out)
{
    if (!offer || !finish || !out || n == 0 || n > 4194304u) return 0;
    uint64_t *ordered = malloc(n * sizeof(*ordered));
    if (!ordered) return 0;

    Moments latency = {0}, gap = {0};
    for (unsigned i = 0; i < n; ++i) {
        if (finish[i] < offer[i] ||
            (i && (offer[i] < offer[i-1] || finish[i] < finish[i-1]))) {
            free(ordered);
            return 0;
        }
        ordered[i] = finish[i] - offer[i];
        observe(&latency, ordered[i]);
        if (i) observe(&gap, finish[i] - finish[i-1]);
    }
    qsort(ordered, n, sizeof(*ordered), cmp_ticks);
    RateStats result = {0};
    /* Zero-based index of the nearest-rank 99th percentile: ceil(.99*n)-1. */
    result.latency_p99_ticks = ordered[n-1-n/100u];
    result.latency_max_ticks = ordered[n-1];
    free(ordered);

    result.latency_mean_ticks = (double)latency.origin + latency.mean;
    result.latency_sigma_ticks = sqrt(latency.m2 / latency.n);
    if (gap.n) {
        /* Telescoping gaps also yield an exact integer numerator for mean. */
        result.gap_mean_ticks = (double)(finish[n-1] - finish[0]) / gap.n;
        result.gap_sigma_ticks = sqrt(gap.m2 / gap.n);
    }
    *out = result;
    return 1;
}
