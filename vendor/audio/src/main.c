#include "codec.h"
#include "tri.h"
#include "platform.h"
#include "seed.h"
#include "selftest.h"
#include "stats.h"
#include "signal_stats.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_TRIALS = 64 };

static int read_count(const char *s, unsigned limit, unsigned *out)
{
    unsigned n = 0;
    if (!*s) return 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9') return 0;
        n = n * 10u + (unsigned)(*s - '0');
        if (n > limit) return 0;
    }
    if (!n) return 0;
    *out = n;
    return 1;
}

static int read_seed(const char *s, uint64_t *out)
{
    unsigned base = 10;
    uint64_t n = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    if (!*s) return 0;
    for (; *s; ++s) {
        unsigned digit;
        if (*s >= '0' && *s <= '9') digit = (unsigned)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') digit = (unsigned)(*s - 'a') + 10;
        else if (*s >= 'A' && *s <= 'F') digit = (unsigned)(*s - 'A') + 10;
        else return 0;
        if (digit >= base || n > (UINT64_MAX - digit) / base) return 0;
        n = n * base + digit;
    }
    *out = n;
    return 1;
}

static int make_seeds(uint64_t *seeds, unsigned trials, int specified, uint64_t initial)
{
    for (unsigned i = 0; i < trials; ++i) {
        if (specified) {
            seeds[i] = duo_next_seed(initial, i);
            continue;
        }
        unsigned attempts = 0, j;
        do {
            if (++attempts > 32 || !duo_random_seed(&seeds[i])) {
                fputs("Could not obtain distinct random seeds from the operating system.\n", stderr);
                return 0;
            }
            for (j = 0; j < i && seeds[j] != seeds[i]; ++j) {}
        } while (j < i);
    }
    return 1;
}

/* A single count in an otherwise silent input still decodes to black.
   Re-encoding returns digital silence. This checks the distinction between
   arbitrary PCM and the exact codewords used in the reverse-order trial. */
static int check_projection(const BiCodec *codec)
{
    const int16_t off_code[111] = {1};
    const int16_t canonical[111] = {0};
    uint8_t columns[8];
    int16_t pcm[111];
    for (unsigned phase = 0; phase < 4; ++phase) {
        bi_decode(codec, phase, off_code, columns);
        bi_encode(codec, phase, columns, pcm);
        if (memcmp(canonical, pcm, bi_count(codec, phase) * sizeof *pcm)) {
            fputs("FAIL off-code PCM projection.\n", stderr);
            return 0;
        }
    }
    puts("PASS a one-count perturbation of silence returns the canonical silent codeword.");
    return 1;
}

enum { PACED, UNCAPPED, ARMS, PATHS = 2, FPS = 400 };
static const char *const paths[PATHS] = {"image", "canonical PCM"};
static const char *const arms[ARMS] = {"paced", "uncapped"};

typedef struct {
    unsigned trials, seconds, frames;
    int baseline, seeded;
    uint64_t seed;
} Options;

typedef struct {
    RateStats matched[PATHS];
    RateSignal signal;
    int16_t (*pcm)[111];
    uint64_t prefix_tags[2];
    unsigned n, missed[PATHS], wrong[PATHS];
    double elapsed_s, tick_us;
} Arm;

typedef struct {
    uint64_t count;
    double mean, sum_squares;
} Population;

typedef struct {
    Population latency[ARMS][PATHS], gap[ARMS][PATHS];
    uint64_t frames[ARMS], wrong[ARMS], missed, pcm_diffs;
    double seconds[ARMS];
    unsigned exact_pairs;
} Suite;

static void usage(void)
{
    puts("XY400_Trio_RateSigma [--trials 1..64] [--seconds 1..60] [--frames N] [--seed decimal|0xHEX] [--baseline]");
    puts("Default: 4 fresh seeds, 4 s at 400/s and 1048576 uncapped frame pairs per seed.");
    puts("Both arms use the same verified L3/core assignments. First arm alternates by seed.");
    puts("--frames sets uncapped work count (400 * seconds .. 4194304). No rate limiter.");
    puts("--seed alone selects one trial. --baseline explicitly permits first-three-core placement.");
}

static int options(int argc, char **argv, Options *o)
{
    *o = (Options){.seconds = 4, .frames = 1048576};
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--baseline")) o->baseline = 1;
        else if (!strcmp(argv[i], "--seconds") && i+1 < argc && read_count(argv[i+1], 60, &o->seconds)) ++i;
        else if (!strcmp(argv[i], "--frames") && i+1 < argc && read_count(argv[i+1], RATE_MAX_FRAMES, &o->frames)) ++i;
        else if (!strcmp(argv[i], "--trials") && i+1 < argc && read_count(argv[i+1], MAX_TRIALS, &o->trials)) ++i;
        else if (!strcmp(argv[i], "--seed") && i+1 < argc && !o->seeded && read_seed(argv[i+1], &o->seed)) {
            o->seeded = 1; ++i;
        } else return 0;
    }
    if (!o->trials) o->trials = o->seeded ? 1 : 4;
    return o->frames >= o->seconds * FPS;
}

static void latency_row(const char *path, const RateStats *s, double us)
{
    printf("  %-13s %10.3f %10.3f %10.3f %12.3f %12.3f %12.3f\n", path,
           us*s->latency_mean_ticks, us*s->latency_sigma_ticks, us*s->latency_p99_ticks,
           us*s->latency_max_ticks, us*s->gap_mean_ticks, us*s->gap_sigma_ticks);
}

static int measure(const BiCodec *codec, int mode, uint64_t seed, const Options *o, Arm *arm)
{
    RateResult t = {0};
    unsigned m = o->seconds * FPS;
    unsigned n = mode == PACED ? m : o->frames;
    printf("Measuring %s | %u frame pairs\n", arms[mode], n);
    fflush(stdout);
    if (!rate_run(codec, seed, n, m, mode == PACED, &t)) return 0;
    RateStats full[PATHS];
    int ok = t.elapsed_ticks > 0 && t.hz > 0;
    for (unsigned p = 0; p < PATHS && ok; ++p) {
        ok = rate_stats(t.offer, t.finish[p], m, &arm->matched[p]);
        if (ok && n == m) full[p] = arm->matched[p];
        else if (ok) ok = rate_stats(t.offer, t.finish[p], n, &full[p]);
    }
    if (!ok || !rate_signal_stats(codec, (const int16_t (*)[111])t.matched_pcm, m, &arm->signal)) {
        fputs("Timing or PCM statistics could not be computed.\n", stderr);
        rate_free(&t);
        return 0;
    }
    arm->pcm = t.matched_pcm;
    t.matched_pcm = NULL;
    arm->n = n;
    arm->tick_us = 1e6 / t.hz;
    arm->elapsed_s = (double)t.elapsed_ticks / t.hz;
    memcpy(arm->prefix_tags, t.prefix_tags, sizeof arm->prefix_tags);
    memcpy(arm->wrong, t.incorrect_frames, sizeof arm->wrong);
    memcpy(arm->missed, t.late, sizeof arm->missed);
    printf("%s | %.6f s | %.1f pairs/s | %.1f total round trips/s\n",
           arms[mode], arm->elapsed_s, n / arm->elapsed_s, 2.0*n / arm->elapsed_s);
    printf("  full input hashes %016" PRIx64 " %016" PRIx64 " | first %u hashes %016" PRIx64 " %016" PRIx64 "\n",
           t.tags[0], t.tags[1], m, t.prefix_tags[0], t.prefix_tags[1]);
    printf("  incorrect image/PCM frames %u/%u | incorrect pixels/samples %" PRIu64 "/%" PRIu64 "\n",
           t.incorrect_frames[0], t.incorrect_frames[1], t.errors[0], t.errors[1]);
    if (mode == PACED)
        printf("  misses of scheduled 2.5 ms deadline: image %u, PCM %u\n", t.late[0],t.late[1]);
    puts("  Full run (us)       mean      sigma        p99          max     gap mean    gap sigma");
    for (unsigned p = 0; p < PATHS; ++p) latency_row(paths[p], &full[p], arm->tick_us);
    rate_free(&t);
    return 1;
}

/* Merge populations without introducing gaps across distinct trials. */
static void pool(Population *s, uint64_t n, double mean, double sigma)
{
    uint64_t total = s->count + n;
    double d = mean - s->mean;
    s->sum_squares += n*sigma*sigma + d*d*((double)s->count*n/total);
    s->mean += d*((double)n/total);
    s->count = total;
}

static double deviation(const Population *s)
{
    return sqrt(s->sum_squares/s->count);
}

static int run_pair(const BiCodec *codec, const Options *o, unsigned i, uint64_t seed, Suite *suite)
{
    Arm a[ARMS] = {0};
    unsigned m = o->seconds * FPS;
    int ok = 0;
    for (unsigned pass = 0; pass < ARMS; ++pass) {
        unsigned mode = (i + pass) % ARMS;
        if (!measure(codec, mode, seed, o, &a[mode])) goto done;
    }
    if (memcmp(a[PACED].prefix_tags, a[UNCAPPED].prefix_tags, sizeof a[0].prefix_tags)) {
        fputs("Rate pair invalid: matched input fingerprints differ.\n", stderr);
        goto done;
    }
    uint64_t diff = rate_signal_differences(codec, (const int16_t (*)[111])a[PACED].pcm,
                                            (const int16_t (*)[111])a[UNCAPPED].pcm, m);
    if (diff == UINT64_MAX) {
        fputs("Matched PCM sample comparison failed.\n", stderr);
        goto done;
    }
    printf("MATCHED %u pairs | sigma (us)       paced     uncapped       delta\n", m);
    for (unsigned p = 0; p < PATHS; ++p) {
        const RateStats *ps = &a[PACED].matched[p], *us = &a[UNCAPPED].matched[p];
        double before = ps->latency_sigma_ticks*a[PACED].tick_us, after = us->latency_sigma_ticks*a[UNCAPPED].tick_us;
        printf("  %-13s latency          %10.3f %10.3f %+11.3f\n", paths[p], before, after, after-before);
        before = ps->gap_sigma_ticks*a[PACED].tick_us; after = us->gap_sigma_ticks*a[UNCAPPED].tick_us;
        printf("  %-13s gap              %10.3f %10.3f %+11.3f\n", paths[p], before, after, after-before);
    }
    printf("MATCHED PCM | %" PRIu64 " samples | amplitude sigma %.6f -> %.6f PCM16 counts | %" PRIu64 " changed samples\n",
           a[PACED].signal.samples, a[PACED].signal.sigma_counts, a[UNCAPPED].signal.sigma_counts, diff);
    int exact = diff == 0;
    for (unsigned mode = 0; mode < ARMS; ++mode) {
        suite->frames[mode] += a[mode].n;
        suite->seconds[mode] += a[mode].elapsed_s;
        for (unsigned p = 0; p < PATHS; ++p) {
            const RateStats *s = &a[mode].matched[p];
            pool(&suite->latency[mode][p], m, s->latency_mean_ticks*a[mode].tick_us,
                 s->latency_sigma_ticks*a[mode].tick_us);
            pool(&suite->gap[mode][p], m-1, s->gap_mean_ticks*a[mode].tick_us,
                 s->gap_sigma_ticks*a[mode].tick_us);
            if (a[mode].wrong[p]) exact = 0;
            suite->wrong[mode] += a[mode].wrong[p];
        }
    }
    suite->missed += (uint64_t)a[PACED].missed[0] + a[PACED].missed[1];
    suite->pcm_diffs += diff;
    suite->exact_pairs += exact;
    ok = 1;
done:
    free(a[0].pcm); free(a[1].pcm);
    return ok;
}

static void summary(const Suite *s, unsigned trials)
{
    double rate = s->frames[UNCAPPED] / s->seconds[UNCAPPED];
    printf("\nUNCAPPED RATE | %" PRIu64 " frame pairs across %.6f measured s | %.1f pairs/s | %.1f total round trips/s\n",
           s->frames[UNCAPPED],s->seconds[UNCAPPED],rate,2.0*rate);
    puts("POOLED MATCHED SIGMA | microseconds | paced -> uncapped (delta)");
    for (unsigned p = 0; p < PATHS; ++p) {
        double lat0 = deviation(&s->latency[PACED][p]), lat1 = deviation(&s->latency[UNCAPPED][p]);
        double gap0 = deviation(&s->gap[PACED][p]), gap1 = deviation(&s->gap[UNCAPPED][p]);
        printf("  %-13s latency %.3f -> %.3f (%+.3f) | gap %.3f -> %.3f (%+.3f)\n",
               paths[p],lat0,lat1,lat1-lat0,gap0,gap1,gap1-gap0);
    }
    printf("EXACTNESS %s | %u/%u seed pairs exact | incorrect round trips paced/uncapped %" PRIu64 "/%" PRIu64
           " | changed matched PCM samples %" PRIu64 "\n",
           s->exact_pairs == trials ? "PASS" : "FAIL", s->exact_pairs,trials,s->wrong[PACED],s->wrong[UNCAPPED],s->pcm_diffs);
    printf("PACED_400 %s | %" PRIu64 " late of %" PRIu64 " round trips\n",
           s->missed ? "NOT_MET" : "ON_TIME",s->missed,2*s->frames[PACED]);
}

int main(int argc, char **argv)
{
    Options o;
    uint64_t seeds[MAX_TRIALS];
    if (argc==2 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"/?"))) { usage(); return 0; }
    if (!options(argc,argv,&o)) { usage(); return 2; }
    if (!make_seeds(seeds,o.trials,o.seeded,o.seed)) return 1;
    puts("XY400 Trio RateSigma v1 | three-core CPU-only paired rate test | 44.1 kHz mono PCM16");
    printf("%u seed(s), %s | %u matched pairs per seed | %u uncapped pairs per seed\n",
           o.trials,o.seeded?"replay":"OS random",FPS*o.seconds,o.frames);
    BiCodec codec;
    bi_init(&codec);
    if (!bi_selftest(&codec) || !check_projection(&codec)) return 1;
    if (!tri_platform_init(o.baseline ? TRI_BASELINE : TRI_COMPACT)) return 1;
    Suite suite = {0};
    const char *launcher = getenv("XY400_RATE_LAUNCHER");
    if (!launcher || !*launcher) launcher = argv[0];
    int ok = 1;
    for (unsigned i = 0; i < o.trials; ++i) {
        printf("\nPAIR %u/%u | seed=0x%016" PRIx64 "\n", i+1,o.trials,seeds[i]);
        printf("Replay inputs: \"%s\" --seed 0x%016" PRIx64 " --seconds %u --frames %u%s\n",
               launcher,seeds[i],o.seconds,o.frames,o.baseline ? " --baseline" : "");
        if (!run_pair(&codec,&o,i,seeds[i],&suite)) { ok = 0; break; }
    }
    if (!tri_platform_reset() || !ok) return 1;
    summary(&suite,o.trials);
    return suite.exact_pairs != o.trials || suite.missed ? 1 : 0;
}
