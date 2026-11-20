#include "session.h"
#include "catalog.h"
#include "platform.h"
#include "seed.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { GENERATOR, FIRST_FORWARD, FIRST_INVERSE = 4, CHECKER = 7,
       FPS = 400, SLOTS = 4, CACHE_LINE = 64 };
_Static_assert((int)SESSION_CANDIDATES == (int)BANK_COUNT, "catalog size mismatch");

typedef struct {
    uint64_t revision;
    OperatorChain chain;
} Route;

typedef struct {
    _Alignas(CACHE_LINE) uint8_t image[8];
    uint64_t ordinal, offer, deadline;
    Route routes[SESSION_LANES];
} Source;

typedef struct {
    _Alignas(CACHE_LINE) uint64_t ordinal;
    unsigned lane;
    Route route;
} Transformed;

typedef struct {
    _Alignas(CACHE_LINE) uint8_t image[8];
    uint64_t ordinal;
    unsigned forward_lane, inverse_lane, invalid;
    Route route;
} Restored;

typedef struct {
    Source source;
    /* Each forward worker owns a 256-byte final coefficient plane. */
    _Alignas(CACHE_LINE) int32_t coefficients[SESSION_LANES][64];
    Transformed forward[SESSION_LANES];
    Restored inverse[SESSION_LANES];
} Slot;

typedef struct { _Alignas(CACHE_LINE) _Atomic uint64_t count; } Progress;

typedef struct {
    Slot slot[SLOTS];
    Progress published[OCT_ROLE_COUNT];
    /* UINT64_MAX means the generator can still produce another frame.
       On graceful stop this becomes the exact count of published frames. */
    Progress end_count;
    atomic_uint ready;
    atomic_int cancel;
    uint64_t first_offer, final_finish;
    SessionResult *result;
    SessionObserve observe;
    void *observe_ctx;
    int paced;
} Trial;

typedef struct { Trial *trial; unsigned role; } Worker;

static int cancelled(const Trial *t)
{
    return atomic_load_explicit(&t->cancel, memory_order_acquire);
}

static void stop(Trial *t)
{
    atomic_store_explicit(&t->cancel, 1, memory_order_release);
}

static int await(const Trial *t, unsigned role, uint64_t required)
{
    while (!cancelled(t)) {
        if (atomic_load_explicit(&t->published[role].count, memory_order_acquire) >= required)
            return 1;
        /* If this ordinal was produced, keep waiting for this specific
           upstream role even after the generator has stopped. */
        if (required > atomic_load_explicit(&t->end_count.count, memory_order_acquire))
            return 0;
        tri_relax();
    }
    return 0;
}

static void publish(Trial *t, unsigned role, uint64_t completed)
{
    atomic_store_explicit(&t->published[role].count, completed, memory_order_release);
}

static void forward_worker(Trial *t, unsigned lane)
{
    for (uint64_t i = 0; await(t, GENERATOR, i+1); ++i) {
        Slot *slot = &t->slot[i % SLOTS];
        Transformed *out = &slot->forward[lane];
        out->route = slot->source.routes[lane];
        chain_forward(&out->route.chain, slot->source.image, slot->coefficients[lane]);
        out->ordinal = slot->source.ordinal;
        out->lane = lane;
        publish(t, FIRST_FORWARD+lane, i+1);
    }
}

static void inverse_worker(Trial *t, unsigned lane)
{
    for (uint64_t i = 0; await(t, FIRST_FORWARD+lane, i+1); ++i) {
        Slot *slot = &t->slot[i % SLOTS];
        const Transformed *in = &slot->forward[lane];
        Restored *out = &slot->inverse[lane];
        out->invalid = chain_inverse(&in->route.chain, slot->coefficients[lane], out->image);
        out->route = in->route;
        out->ordinal = in->ordinal;
        out->forward_lane = in->lane;
        out->inverse_lane = lane;
        publish(t, FIRST_INVERSE+lane, i+1);
    }
}

static int same_route(const Route *a, const Route *b)
{
    return a->revision == b->revision && chain_equal(&a->chain, &b->chain);
}

/* The synthesis signature interprets ±512 as full scale. Keep a quieter
   plane unchanged and preserve relative amplitudes within louder planes.
   int64_t also handles the magnitude of INT32_MIN and the scaling product. */
static void monitor_plane(const int32_t exact[64], int16_t monitor[64])
{
    int64_t peak = 0;
    for (unsigned i = 0; i < 64; ++i) {
        int64_t value = exact[i];
        int64_t magnitude = value < 0 ? -value : value;
        if (magnitude > peak) peak = magnitude;
    }
    if (peak <= 512) {
        for (unsigned i = 0; i < 64; ++i) monitor[i] = (int16_t)exact[i];
        return;
    }
    for (unsigned i = 0; i < 64; ++i) {
        int64_t scaled = (int64_t)exact[i] * 512;
        scaled += scaled < 0 ? -peak/2 : peak/2;
        monitor[i] = (int16_t)(scaled / peak);
    }
}

static unsigned bit_errors(const uint8_t a[8], const uint8_t b[8])
{
    if (memcmp(a, b, 8) == 0) return 0;
    unsigned errors = 0;
    for (unsigned col = 0; col < 8; ++col) {
        unsigned bits = a[col] ^ b[col];
        while (bits) { bits &= bits - 1; ++errors; }
    }
    return errors;
}

static void checker(Trial *t)
{
    SessionResult *r = t->result;
    uint64_t previous = 0;
    for (uint64_t i = 0; ; ++i) {
        unsigned all_good = 1;
        const Slot *slot = &t->slot[i % SLOTS];
        for (unsigned b = 0; b < SESSION_LANES; ++b) {
            if (!await(t, FIRST_INVERSE+b, i+1)) {
                t->final_finish = previous;
                return;
            }
            const Restored *in = &slot->inverse[b];
            unsigned candidate = session_first_layer(&in->route.chain).id;
            unsigned bad_id = slot->source.ordinal != i || in->ordinal != slot->source.ordinal ||
                              in->forward_lane != b || in->inverse_lane != b ||
                              !chain_valid(&in->route.chain) ||
                              !same_route(&in->route, &slot->source.routes[b]);
            if (candidate < BANK_COUNT) ++r->counts[b][candidate];
            if (!bad_id) r->route_tags[b] = session_chain_tag(r->route_tags[b], &in->route.chain);
            unsigned bits = bit_errors(in->image, slot->source.image);
            r->bad_bits[b] += bits;
            r->invalid[b] += in->invalid;
            r->bad_ids[b] += bad_id;
            if (bits || in->invalid || bad_id) {
                ++r->bad_frames[b];
                all_good = 0;
            }
        }
        ++r->checked;
        r->unity += all_good;
        atomic_signal_fence(memory_order_seq_cst);
        uint64_t now = tri_now();
        if (now < slot->source.offer || now < previous) {
            fputs("Inconsistent checker clock.\n", stderr);
            stop(t); return;
        }
        if (t->paced && now > slot->source.deadline) ++r->late;
        if (t->observe) {
            SessionFrame completed = {.checked=r->checked, .unity=r->unity, .late=r->late};
            int16_t monitor[SESSION_LANES][64];
            if (all_good) {
                for (unsigned b = 0; b < SESSION_LANES; ++b)
                    monitor_plane(slot->coefficients[b], monitor[b]);
                completed.coefficients = (const int16_t (*)[64])monitor;
                completed.wide_coefficients = slot->coefficients;
            }
            for (unsigned b = 0; b < SESSION_LANES; ++b) {
                const Route *received = &slot->inverse[b].route;
                completed.chains[b] = received->chain;
                ChainLayer first = session_first_layer(&received->chain);
                completed.ids[b] = first.id;
                completed.presets[b] = first.preset;
                completed.revisions[b] = received->revision;
                completed.bad_frames[b] = r->bad_frames[b];
            }
            t->observe(t->observe_ctx, &completed);
        }
        previous = now;
        /* All three readers of the source and coefficients are now done. */
        publish(t, CHECKER, i+1);
    }
}

static void child(void *arg)
{
    const Worker *w = arg;
    Trial *t = w->trial;
    if (!tri_pin(w->role)) { stop(t); return; }
    atomic_fetch_add_explicit(&t->ready, 1, memory_order_release);
    if (w->role == CHECKER) checker(t);
    else if (w->role < FIRST_INVERSE) forward_worker(t, w->role-FIRST_FORWARD);
    else inverse_worker(t, w->role-FIRST_INVERSE);
}

static void generate(Trial *t, uint64_t seed, SessionChains control, void *ctx)
{
    SessionResult *r = t->result;
    uint64_t previous = tri_now();
    uint64_t release = previous;
    uint64_t remainder = 0, tag = DUO_TAG_INIT;
    OperatorChain active[SESSION_LANES] = {0};
    for (unsigned b = 0; b < SESSION_LANES; ++b) {
        active[b].depth = 1;
        active[b].layers[0] = (ChainLayer){b, bank_ops[b].preset};
    }
    uint64_t revision[SESSION_LANES] = {0};
    const uint64_t hz = r->hz;
    for (uint64_t i = 0; !cancelled(t); ++i) {
        uint64_t now = tri_now();
        if (t->paced) {
            while (now < release && now >= previous && !cancelled(t)) {
                tri_relax();
                previous = now;
                now = tri_now();
            }
        }
        if (cancelled(t)) return;
        if (now < previous) {
            fputs("Inconsistent generator clock.\n", stderr);
            stop(t); return;
        }
        previous = now;
        OperatorChain choices[SESSION_LANES];
        memcpy(choices, active, sizeof choices);
        int action = control(ctx, i, choices);
        if (action == 0 || i == UINT64_MAX-1) {
            /* Every frame through count i has already been published.
               Workers drain to that boundary before exiting. */
            r->generated = i;
            r->source_tag = tag;
            for(unsigned b=0;b<SESSION_LANES;b++){
                r->final_chains[b] = active[b];
                ChainLayer first = session_first_layer(&active[b]);
                r->final_ids[b] = first.id;
                r->final_presets[b] = first.preset;
            }
            memcpy(r->switches, revision, sizeof revision);
            atomic_store_explicit(&t->end_count.count, i, memory_order_release);
            return;
        }
        if (action < 0) { stop(t); return; }
        if (i >= SLOTS && !await(t, CHECKER, i-SLOTS+1)) return;
        Source *source = &t->slot[i % SLOTS].source;
        for (unsigned b = 0; b < SESSION_LANES; ++b) {
            if (!chain_valid(&choices[b])) {
                fputs("Invalid chain supplied by session control.\n", stderr);
                stop(t); return;
            }
            if (!chain_equal(&active[b], &choices[b])) ++revision[b];
            active[b] = choices[b];
            source->routes[b] = (Route){revision[b], active[b]};
        }
        if (i == 0) t->first_offer = now;
        source->offer = now;
        source->ordinal = i;
        if (t->paced) {
            uint64_t interval = hz/FPS;
            remainder += hz%FPS;
            if (remainder >= FPS) { ++interval; remainder -= FPS; }
            if (UINT64_MAX - release < interval) {
                fputs("Session clock exhausted.\n", stderr);
                stop(t); return;
            }
            release += interval;
            source->deadline = release;
        }
        duo_seed_image(seed, 0, i, source->image);
        publish(t, GENERATOR, i+1);
        tag = duo_seed_tag(tag, source->image);
    }
}

int session_run_chains(uint64_t seed, int paced, SessionChains control, void *ctx,
                       SessionObserve observe, SessionResult *out)
{
    if (!out) return 0;
    *out = (SessionResult){0};
    if (!control || (paced != 0 && paced != 1)) return 0;
    uint64_t hz = tri_frequency();
    if (hz < FPS) return 0;
    SessionResult result = {.hz = hz};
    Trial t = {.result = &result, .paced = paced, .observe = observe, .observe_ctx = ctx};
    result.ring_bytes = sizeof t.slot;
    for (unsigned i = 0; i < OCT_ROLE_COUNT; ++i) atomic_init(&t.published[i].count, 0);
    atomic_init(&t.end_count.count, UINT64_MAX);
    atomic_init(&t.ready, 0);
    atomic_init(&t.cancel, 0);
    if (!tri_pin(GENERATOR)) return 0;
    Worker workers[OCT_ROLE_COUNT];
    unsigned role = FIRST_FORWARD;
    for (; role < OCT_ROLE_COUNT; ++role) {
        workers[role] = (Worker){&t, role};
        if (!tri_launch(role, child, &workers[role])) { stop(&t); break; }
    }
    if (role == OCT_ROLE_COUNT) {
        while (!cancelled(&t) &&
               atomic_load_explicit(&t.ready, memory_order_acquire) < OCT_ROLE_COUNT-1)
            tri_relax();
        if (!cancelled(&t)) generate(&t, seed, control, ctx);
    }
    for (unsigned j = FIRST_FORWARD; j < role; ++j) {
        if (!tri_join(j)) {
            fputs("Worker join failed; cannot release the session.\n", stderr);
            exit(EXIT_FAILURE);
        }
    }
    if (cancelled(&t)) return 0;
    for (unsigned b = 0; b < OCT_ROLE_COUNT; ++b)
        if (atomic_load(&t.published[b].count) != result.generated) return 0;
    if (result.checked != result.generated || t.final_finish < t.first_offer) return 0;
    result.elapsed_ticks = t.final_finish - t.first_offer;
    *out = result;
    return 1;
}

/* Adapters let existing one-layer callers keep their callback signatures
   and the exact frame/route fingerprints of v3. */
typedef struct {
    SessionTune tuned;
    SessionControl by_id;
    SessionObserve observe;
    void *ctx;
} SingleLayerControl;

static int single_layer_control(void *context, uint64_t frame, OperatorChain routes[SESSION_LANES])
{
    SingleLayerControl *control = context;
    if (control->tuned) {
        SessionSelection choices[SESSION_LANES];
        for (unsigned b = 0; b < SESSION_LANES; ++b) choices[b] = routes[b].layers[0];
        int action = control->tuned(control->ctx, frame, choices);
        for (unsigned b = 0; b < SESSION_LANES; ++b) routes[b].layers[0] = choices[b];
        return action;
    }
    unsigned ids[SESSION_LANES];
    for (unsigned b = 0; b < SESSION_LANES; ++b) ids[b] = routes[b].layers[0].id;
    int action = control->by_id(control->ctx, frame, ids);
    for (unsigned b = 0; b < SESSION_LANES; ++b) {
        routes[b].layers[0].id = ids[b];
        if (ids[b] < BANK_COUNT) routes[b].layers[0].preset = bank_ops[ids[b]].preset;
    }
    return action;
}

static void single_layer_observe(void *context, const SessionFrame *frame)
{
    SingleLayerControl *control = context;
    control->observe(control->ctx, frame);
}

static int single_layer_run(uint64_t seed, int paced, SingleLayerControl *control,
                            SessionResult *out)
{
    return session_run_chains(seed, paced,
                              control->tuned || control->by_id ? single_layer_control : NULL,
                              control, control->observe ? single_layer_observe : NULL, out);
}

int session_run_tuned(uint64_t seed, int paced, SessionTune control, void *ctx,
                      SessionObserve observe, SessionResult *out)
{
    SingleLayerControl adapter = {.tuned = control, .observe = observe, .ctx = ctx};
    return single_layer_run(seed, paced, &adapter, out);
}

int session_run_observed(uint64_t seed, int paced, SessionControl control, void *ctx,
                         SessionObserve observe, SessionResult *out)
{
    SingleLayerControl adapter = {.by_id = control, .observe = observe, .ctx = ctx};
    return single_layer_run(seed, paced, &adapter, out);
}

int session_run(uint64_t seed, int paced, SessionControl control, void *ctx,
                SessionResult *out)
{
    return session_run_observed(seed, paced, control, ctx, NULL, out);
}
