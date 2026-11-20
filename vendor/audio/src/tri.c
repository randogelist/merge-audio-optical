#include "tri.h"
#include "platform.h"
#include "seed.h"
#include "source.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PRODUCER = 0, ENCODER = 1, DECODER = 2, ROLES = 3,
    FPS = 400, SLOTS = 4, CACHE_LINE = 64
};
typedef uint8_t Image[8];
typedef int16_t Pcm[111];

typedef struct {
    Image forward_image;
    Pcm reverse_pcm;
} InputPair;

/* Each of the three aligned regions has a single writer. C rounds the
   structure size up to its alignment, keeping adjacent slots apart. */
typedef struct {
    _Alignas(CACHE_LINE) InputPair input;
    _Alignas(CACHE_LINE) Pcm encoded;
    _Alignas(CACHE_LINE) Image decoded;
} Slot;

typedef struct {
    _Alignas(CACHE_LINE) uint64_t *finish;
    unsigned incorrect;
    uint64_t errors;
} WorkerTrace;

typedef struct {
    _Alignas(CACHE_LINE) atomic_uint count;
} Publication;

typedef struct {
    const BiCodec *codec;
    TriSource source;
    RateResult *result;
    Slot slot[SLOTS];
    WorkerTrace path[2];
    Publication published[ROLES];
    /* One final acknowledgement per worker. The producer observes both
       before granting any writer access to the slot's next generation. */
    Publication finished[2];
    atomic_uint ready;
    atomic_int cancel;
} Trial;

typedef struct {
    Trial *trial;
    unsigned role;
} Worker;

static int cancelled(const Trial *t)
{
    return atomic_load_explicit(&t->cancel, memory_order_acquire);
}

static void stop(Trial *t)
{
    atomic_store_explicit(&t->cancel, 1, memory_order_release);
}

static void publish(Trial *t, unsigned role, unsigned count)
{
    atomic_store_explicit(&t->published[role].count, count, memory_order_release);
}

static int await_count(const Trial *t, const atomic_uint *count, unsigned required)
{
    while (!cancelled(t)) {
        if (atomic_load_explicit(count, memory_order_acquire) >= required) return 1;
        tri_relax();
    }
    return 0;
}

static uint64_t boundary(const RateResult *r, unsigned i)
{
    return r->origin + (r->hz / FPS) * i + (r->hz % FPS) * i / FPS;
}

static unsigned pixel_errors(const Image a, const Image b)
{
    if (memcmp(a, b, sizeof(Image)) == 0) return 0;
    unsigned errors = 0;
    for (unsigned col = 0; col < 8; ++col) {
        unsigned bits = a[col] ^ b[col];
        while (bits) { ++errors; bits &= bits - 1; }
    }
    return errors;
}

static unsigned pcm_errors(const int16_t *a, const int16_t *b, unsigned count)
{
    if (memcmp(a, b, count * sizeof(*a)) == 0) return 0;
    unsigned errors = 0;
    for (unsigned n = 0; n < count; ++n) errors += a[n] != b[n];
    return errors;
}

static void process(void *argument)
{
    const Worker *w = argument;
    Trial *t = w->trial;
    const unsigned role = w->role;
    if (!tri_pin(role)) { stop(t); return; }
    atomic_fetch_add_explicit(&t->ready, 1, memory_order_release);
    WorkerTrace *trace = &t->path[role == ENCODER ? 1 : 0];
    for (unsigned i = 0; i < t->result->n; ++i) {
        /* The producer release publishes both fresh payloads. */
        if (!await_count(t, &t->published[PRODUCER].count, i+1)) return;
        Slot *slot = &t->slot[i % SLOTS];
        const InputPair *pair = &slot->input;
        unsigned phase = i % 4, errors;
        if (role == ENCODER) {
            bi_encode(t->codec, phase, pair->forward_image, slot->encoded);
            publish(t, ENCODER, i+1);
            if (!await_count(t, &t->published[DECODER].count, i+1)) return;
            Pcm returned;
            bi_encode(t->codec, phase, slot->decoded, returned);
            errors = pcm_errors(returned, pair->reverse_pcm, bi_count(t->codec, phase));
        } else {
            bi_decode(t->codec, phase, pair->reverse_pcm, slot->decoded);
            publish(t, DECODER, i+1);
            if (!await_count(t, &t->published[ENCODER].count, i+1)) return;
            Image returned;
            bi_decode(t->codec, phase, slot->encoded, returned);
            errors = pixel_errors(returned, pair->forward_image);
        }
        if (errors) {
            ++trace->incorrect;
            trace->errors += errors;
        }
        /* Keep the comparison and its accounting before the finish timestamp. */
        atomic_signal_fence(memory_order_seq_cst);
        trace->finish[i] = tri_now();
        /* Retain the actual outgoing waveform over the matched prefix.
           Copy after this path's finish timestamp while our slot is owned. */
        if (role == DECODER && i < t->result->matched) {
            size_t bytes = bi_count(t->codec, phase) * sizeof(int16_t);
            memcpy(t->result->matched_pcm[i], slot->encoded, bytes);
        }
        atomic_store_explicit(&t->finished[role-1].count, i+1, memory_order_release);
    }
}

static void produce(Trial *t, uint64_t seed)
{
    RateResult *r = t->result;
    uint64_t previous = tri_now();
    uint64_t forward_tag = DUO_TAG_INIT, reverse_tag = DUO_TAG_INIT;
    /* Workers are pinned and ready. Only the paced arm has a release grid. */
    r->origin = r->paced ? previous + r->hz / 50 : previous;
    for (unsigned i = 0; i < r->n; ++i) {
        if (cancelled(t)) return;
        uint64_t now = tri_now();
        if (r->paced) {
            uint64_t release = boundary(r, i);
            while (now < release && now >= previous) {
                tri_relax();
                previous = now;
                now = tri_now();
            }
        }
        if (now < previous) {
            fputs("Producer clock moved backwards.\n", stderr);
            stop(t);
            return;
        }
        previous = now;
        /* Both arms make an actual offer at the same point, before slot
           reclamation and live source generation. Ring waits count in latency. */
        r->offer[i] = now;
        if (i >= SLOTS) {
            unsigned retired = i - SLOTS + 1;
            if (!await_count(t, &t->finished[0].count, retired) ||
                !await_count(t, &t->finished[1].count, retired)) return;
        }
        InputPair *pair = &t->slot[i % SLOTS].input;
        Image reverse_image;
        tri_generate(&t->source, seed, i, pair->forward_image,
                     reverse_image, pair->reverse_pcm);
        publish(t, PRODUCER, i+1);
        /* The producer alone can recycle this slot. Digest the actual source
           bytes after publication, without retaining each frame's payload. */
        forward_tag = duo_seed_tag(forward_tag, pair->forward_image);
        reverse_tag = duo_seed_tag(reverse_tag, reverse_image);
        if (i + 1 == r->matched) {
            r->prefix_tags[0] = forward_tag;
            r->prefix_tags[1] = reverse_tag;
        }
    }
    r->tags[0] = forward_tag;
    r->tags[1] = reverse_tag;
}

static int collect(Trial *t)
{
    RateResult *r = t->result;
    if (atomic_load(&t->published[PRODUCER].count) != r->n ||
        atomic_load(&t->finished[0].count) != r->n ||
        atomic_load(&t->finished[1].count) != r->n) {
        fputs("Incomplete source or worker stream.\n", stderr);
        return 0;
    }
    for (unsigned path = 0; path < 2; ++path) {
        WorkerTrace *trace = &t->path[path];
        r->incorrect_frames[path] = trace->incorrect;
        r->errors[path] = trace->errors;
        for (unsigned i = 0; i < r->n; ++i) {
            if (trace->finish[i] < r->offer[i] ||
                (i && trace->finish[i] < trace->finish[i-1])) {
                fputs("Inconsistent source or worker clock trace.\n", stderr);
                return 0;
            }
            if (r->paced && trace->finish[i] > boundary(r, i+1)) ++r->late[path];
        }
    }
    uint64_t a = r->finish[0][r->n-1], b = r->finish[1][r->n-1];
    r->elapsed_ticks = (a > b ? a : b) - r->offer[0];
    if (!r->elapsed_ticks) {
        fputs("The complete run is below the timing resolution.\n", stderr);
        return 0;
    }
    return 1;
}

static int run(Trial *t, uint64_t seed)
{
    Worker workers[2] = {{t, ENCODER}, {t, DECODER}};
    if (!tri_pin(PRODUCER) || !tri_source_init(&t->source, t->codec)) return 0;
    if (!tri_launch(ENCODER, process, &workers[0])) return 0;
    int second = tri_launch(DECODER, process, &workers[1]);
    if (!second) stop(t);
    if (second && await_count(t, &t->ready, 2)) produce(t, seed);

    /* If either launch or pin failed the surviving worker sees cancel and
       exits its publication wait. Never free payload storage before joins. */
    int first_joined = tri_join(ENCODER);
    if (!first_joined) stop(t);
    int second_joined = !second || tri_join(DECODER);
    if (!first_joined || !second_joined) {
        fputs("Worker join failed; terminating the trial.\n", stderr);
        exit(EXIT_FAILURE);
    }
    return !cancelled(t) && collect(t);
}

void rate_free(RateResult *r)
{
    if (!r) return;
    free(r->matched_pcm);
    free(r->offer);
    free(r->finish[0]);
    free(r->finish[1]);
    *r = (RateResult){0};
}

int rate_run(const BiCodec *codec, uint64_t seed, unsigned n, unsigned matched,
             int paced, RateResult *out)
{
    if (!out) return 0;
    *out = (RateResult){0};
    uint64_t hz = tri_frequency();
    if (!codec || !n || n > RATE_MAX_FRAMES || !matched || matched > n ||
        (paced != 0 && paced != 1) || hz < FPS) return 0;
    RateResult trace = {.n = n, .matched = matched, .paced = paced, .hz = hz};
    Trial t = {.codec = codec, .result = &trace};
    for (unsigned i = 0; i < ROLES; ++i) atomic_init(&t.published[i].count, 0);
    for (unsigned i = 0; i < 2; ++i) atomic_init(&t.finished[i].count, 0);
    atomic_init(&t.ready, 0);
    atomic_init(&t.cancel, 0);
    size_t bytes = (size_t)n * sizeof(uint64_t);
    trace.offer = malloc(bytes);
    trace.finish[0] = malloc(bytes);
    trace.finish[1] = malloc(bytes);
    size_t pcm_bytes = (size_t)matched * sizeof(*trace.matched_pcm);
    trace.matched_pcm = malloc(pcm_bytes);
    if (!trace.offer || !trace.finish[0] || !trace.finish[1] || !trace.matched_pcm) {
        fputs("Could not allocate the trial timing traces.\n", stderr);
        rate_free(&trace);
        return 0;
    }
    memset(trace.offer, 0xa5, bytes);
    memset(trace.matched_pcm, 0xa5, pcm_bytes);
    for (unsigned i = 0; i < 2; ++i) {
        memset(trace.finish[i], 0xa5, bytes);
        t.path[i].finish = trace.finish[i];
    }
    if (!run(&t, seed)) { rate_free(&trace); return 0; }
    *out = trace;
    return 1;
}
