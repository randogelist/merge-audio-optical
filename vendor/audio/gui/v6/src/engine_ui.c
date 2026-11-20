#include "engine_ui.h"
#include "bank_selftest.h"
#include "catalog.h"
#include "platform.h"
#include "seed.h"
#include "session.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
static SRWLOCK guard = SRWLOCK_INIT;
static HANDLE worker;
static void lock(void) { AcquireSRWLockExclusive(&guard); }
static void unlock(void) { ReleaseSRWLockExclusive(&guard); }
#else
#include <pthread.h>
static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static pthread_t worker;
static void lock(void) { pthread_mutex_lock(&guard); }
static void unlock(void) { pthread_mutex_unlock(&guard); }
#endif

enum { PRESET_SCAN_FRAMES = 900, MASK_COUNT = 1u << CHAIN_MAX,
       SCAN_FRAMES = PRESET_SCAN_FRAMES + MASK_COUNT,
       CHOICE_BITS = 13, MASK_SHIFT = CHOICE_BITS * CHAIN_MAX };
_Static_assert(MASK_SHIFT + CHAIN_MAX <= 64, "route must fit in one atomic word");

typedef struct {
    unsigned enabled, selected;
    BankPreset remembered[BANK_COUNT];
} LayerControls;

typedef struct {
    LayerControls slots[CHAIN_MAX];
    _Atomic uint64_t published;
} LaneControls;

static EngineView view;
static EngineOutputSink output_sink;
static LaneControls controls[SESSION_LANES];
static atomic_bool stopping;
static int joinable;

/* Only the GUI thread edits the preset banks. One atomic store publishes
   all three switches, IDs and current presets together for a lane. */
static void publish_lane(unsigned lane)
{
    LaneControls *c = &controls[lane];
    uint64_t word = 0;
    for (unsigned layer = 0; layer < CHAIN_MAX; ++layer) {
        const LayerControls *slot = &c->slots[layer];
        unsigned id = slot->selected;
        SessionSelection choice = {id, slot->remembered[id]};
        word |= (uint64_t)session_selection_code(choice) << (CHOICE_BITS * layer);
        word |= (uint64_t)slot->enabled << (MASK_SHIFT + layer);
    }
    atomic_store_explicit(&c->published, word, memory_order_release);
}

static OperatorChain active_slots(const ChainLayer slots[CHAIN_MAX], unsigned mask)
{
    OperatorChain chain = {0};
    /* Preserve the v4 caller's unused tail with prefix masks. Only entries
       below depth execute or participate in route equality. */
    memcpy(chain.layers, slots, sizeof chain.layers);
    for (unsigned i = 0; i < CHAIN_MAX; ++i)
        if (mask & (1u << i)) chain.layers[chain.depth++] = slots[i];
    return chain;
}

static void read_requests(OperatorChain chains[SESSION_LANES], EngineView *editor)
{
    for (unsigned lane = 0; lane < SESSION_LANES; ++lane) {
        uint64_t word = atomic_load_explicit(&controls[lane].published, memory_order_acquire);
        unsigned mask = (unsigned)(word >> MASK_SHIFT);
        ChainLayer slots[CHAIN_MAX];
        for (unsigned layer = 0; layer < CHAIN_MAX; ++layer, word >>= CHOICE_BITS) {
            ChainLayer *choice = &slots[layer];
            choice->id = (unsigned)word & 15;
            choice->preset.x_shift = (unsigned)(word >> 4) & 7;
            choice->preset.y_shift = (unsigned)(word >> 7) & 7;
            choice->preset.gain = 1 + ((unsigned)(word >> 10) & 7);
        }
        chains[lane] = active_slots(slots, mask);
        if (editor) {
            memcpy(editor->slots[lane], slots, sizeof slots);
            editor->enabled_mask[lane] = mask;
        }
    }
}

static OperatorChain initial_chain(unsigned lane)
{
    return (OperatorChain){.depth = 1, .layers = {{lane, bank_ops[lane].preset}}};
}

static void clear_run(void)
{
    view = (EngineView){0};
    for (unsigned b = 0; b < SESSION_LANES; ++b) {
        view.active_chain[b] = initial_chain(b);
        view.active[b] = b;
        view.active_preset[b] = bank_ops[b].preset;
    }
}

static void status_locked(EnginePhase phase, const char *message)
{
    view.phase = phase;
    snprintf(view.message, sizeof view.message, "%s", message);
}

static void finish(EnginePhase phase, const char *message)
{
    lock();
    status_locked(phase, message);
    unlock();
}

void engine_init_with_output(EngineOutputSink sink)
{
    output_sink = sink;
    atomic_init(&stopping, 0);
    for (unsigned lane = 0; lane < SESSION_LANES; ++lane) {
        LaneControls *c = &controls[lane];
        atomic_init(&c->published, 0);
        for (unsigned layer = 0; layer < CHAIN_MAX; ++layer) {
            LayerControls *slot = &c->slots[layer];
            slot->selected = lane;
            slot->enabled = layer == 0;
            for (unsigned id = 0; id < BANK_COUNT; ++id)
                slot->remembered[id] = bank_ops[id].preset;
        }
        publish_lane(lane);
    }
    clear_run();
    status_locked(ENGINE_IDLE, "Ready to start.");
}

void engine_init(void)
{
    engine_init_with_output(NULL);
}

void engine_set_depth(unsigned lane, unsigned depth)
{
    if (lane >= SESSION_LANES || depth > CHAIN_MAX) return;
    for (unsigned i = 0; i < CHAIN_MAX; ++i)
        controls[lane].slots[i].enabled = i < depth;
    publish_lane(lane);
}

void engine_set_layer_enabled(unsigned lane, unsigned slot, int enabled)
{
    if (lane >= SESSION_LANES || slot >= CHAIN_MAX) return;
    controls[lane].slots[slot].enabled = !!enabled;
    publish_lane(lane);
}

void engine_move_layer(unsigned lane, unsigned from, unsigned to)
{
    if (lane >= SESSION_LANES || from >= CHAIN_MAX || to >= CHAIN_MAX || from == to) return;
    LayerControls *slots = controls[lane].slots;
    LayerControls moving = slots[from];
    if (from < to)
        memmove(slots+from, slots+from+1, (to-from)*sizeof *slots);
    else
        memmove(slots+to+1, slots+to, (from-to)*sizeof *slots);
    slots[to] = moving;
    publish_lane(lane);
}

void engine_set_layer(unsigned lane, unsigned layer, unsigned id)
{
    if (lane >= SESSION_LANES || layer >= CHAIN_MAX || id >= BANK_COUNT) return;
    controls[lane].slots[layer].selected = id;
    publish_lane(lane);
}

void engine_set_layer_axis(unsigned lane, unsigned layer, unsigned axis, unsigned value)
{
    if (lane >= SESSION_LANES || layer >= CHAIN_MAX || axis > 2) return;
    LayerControls *slot = &controls[lane].slots[layer];
    BankPreset *p = &slot->remembered[slot->selected];
    if (axis == 2) {
        if (value < 1 || value > 8) return;
        p->gain = value;
    } else {
        if (value > 7) return;
        if (axis == 0) p->x_shift = value;
        else p->y_shift = value;
    }
    publish_lane(lane);
}

void engine_set_lane(unsigned lane, unsigned id)
{
    engine_set_layer(lane, 0, id);
}

void engine_set_axis(unsigned lane, unsigned axis, unsigned value)
{
    engine_set_layer_axis(lane, 0, axis, value);
}

void engine_snapshot(EngineView *out)
{
    if (!out) return;
    lock();
    *out = view;
    read_requests(out->requested_chain, out);
    for (unsigned b = 0; b < SESSION_LANES; ++b) {
        ChainLayer first = session_first_layer(&out->requested_chain[b]);
        out->requested[b] = first.id;
        out->requested_preset[b] = first.preset;
    }
    unlock();
}

void engine_stop(void)
{
    lock();
    if (view.phase == ENGINE_SCAN || view.phase == ENGINE_LIVE) {
        atomic_store_explicit(&stopping, 1, memory_order_release);
        status_locked(ENGINE_DRAINING, "Finishing frames already published.");
    }
    unlock();
}

typedef struct {
    int scan;
    uint64_t issued, counts[SESSION_LANES][BANK_COUNT], swaps[SESSION_LANES], tags[SESSION_LANES];
    OperatorChain previous[SESSION_LANES];
} Plan;

static Plan new_plan(int scan)
{
    Plan p={.scan=scan};
    for(unsigned b=0;b<SESSION_LANES;b++) p.previous[b]=initial_chain(b);
    return p;
}

/* Over 300 positions each candidate visits every value of each axis. At
   each position the scan sweeps depths 1..3, rotating the order by lane. */
static ChainLayer scan_choice(uint64_t index,unsigned lane)
{
    unsigned i=(unsigned)index, id=(i/3+lane)%BANK_COUNT;
    unsigned visit=3*(i/(3*BANK_COUNT))+i%3;
    unsigned step=(visit+lane)%8;
    BankPreset p=bank_ops[id].preset;
    if(visit<8) p.x_shift=step;
    else if(visit<16) p.y_shift=step;
    else if(visit<24) p.gain=1+step;
    else p=(BankPreset){step,(3*step+1)%8,1+(5*step+2)%8};
    return (ChainLayer){id,p};
}

static int supply(void *ctx,uint64_t index,OperatorChain choices[SESSION_LANES])
{
    Plan *plan = ctx;
    if (atomic_load_explicit(&stopping, memory_order_acquire)) return 0;
    if (plan->scan) {
        if (index >= SCAN_FRAMES) return 0;
        for (unsigned b=0; b<SESSION_LANES; ++b) {
            if (index < PRESET_SCAN_FRAMES) {
                choices[b].depth = 1 + (unsigned)((index+b) % CHAIN_MAX);
                for (unsigned layer=0; layer<choices[b].depth; ++layer)
                    choices[b].layers[layer] = scan_choice(index / CHAIN_MAX, b+3*layer);
            } else {
                unsigned step = (unsigned)(index-PRESET_SCAN_FRAMES);
                unsigned mask = (step+b) % MASK_COUNT;
                ChainLayer slots[CHAIN_MAX];
                for (unsigned layer=0; layer<CHAIN_MAX; ++layer) {
                    unsigned position = (layer+step) % CHAIN_MAX;
                    slots[layer] = scan_choice(17,b+3*position);
                }
                choices[b] = active_slots(slots,mask);
            }
        }
    } else {
        read_requests(choices, NULL);
    }
    for (unsigned b=0; b<SESSION_LANES; ++b) {
        if (choices[b].depth) ++plan->counts[b][choices[b].layers[0].id];
        plan->swaps[b] += !chain_equal(&choices[b], &plan->previous[b]);
        plan->tags[b]=session_chain_tag(plan->tags[b], &choices[b]);
        plan->previous[b]=choices[b];
    }
    ++plan->issued;
    return 1;
}

static void checked_frame(void *ctx, const SessionFrame *f)
{
    (void)ctx;
    if (output_sink && f->coefficients) output_sink(f->coefficients);
    lock();
    for (unsigned b=0; b<SESSION_LANES; ++b) {
        if(view.bad_frames[b]==f->bad_frames[b]) {
            if(!view.last_applied[b] || view.swaps[b]!=f->revisions[b])
                view.last_applied[b]=f->checked;
            view.active_chain[b]=f->chains[b];
            view.active[b]=f->ids[b];
            view.active_preset[b]=f->presets[b];
            view.swaps[b]=f->revisions[b];
        }
        view.bad_frames[b] = f->bad_frames[b];
    }
    view.checked = f->checked;
    view.unity = f->unity;
    view.late = f->late;
    unlock();
}

static int exact(const Plan *p, const SessionResult *r)
{
    if (p->issued != r->generated || r->generated != r->checked || r->checked != r->unity)
        return 0;
    for (unsigned b=0; b<SESSION_LANES; ++b) {
        if (r->bad_frames[b] || r->bad_bits[b] || r->invalid[b] || r->bad_ids[b] ||
            r->switches[b]!=p->swaps[b] || r->route_tags[b]!=p->tags[b] ||
            !chain_equal(&r->final_chains[b], &p->previous[b]))
            return 0;
        for (unsigned id=0; id<BANK_COUNT; ++id)
            if (p->counts[b][id] != r->counts[b][id]) return 0;
    }
    return 1;
}

static void run_engine(void)
{
    EnginePhase outcome = ENGINE_ERROR;
    const char *message = "CPU pipeline setup failed.";
    int placed = 0;
    uint64_t seed;
    if (!bank_selftest()) { message = "An operator failed its startup reference check."; goto done; }
    if (atomic_load(&stopping)) goto stopped;
    if (!duo_random_seed(&seed)) { message = "The operating system could not supply a random seed."; goto done; }
    lock();
    view.seed = seed;
    unlock();
#if defined(XY400_TEST_BASELINE) && !defined(_WIN32)
    const int placement = TRI_BASELINE;
#else
    const int placement = TRI_COMPACT;
#endif
    if (!tri_platform_init(placement)) {
        message = "CPU setup failed. This runner requires eight accessible physical cores sharing one L3 cache.";
        goto done;
    }
    placed = 1;
    lock();
    for (unsigned role=0; role<OCT_ROLE_COUNT; ++role) view.cpu[role] = tri_platform_cpu(role);
    view.placement_known = 1;
    unlock();
    if (atomic_load(&stopping)) goto stopped;

    Plan scan=new_plan(1);
    SessionResult r;
    if (!session_run_chains(seed,0,supply,&scan,NULL,&r) || !exact(&scan, &r)) {
        message = "The startup routing or reconstruction check failed.";
        goto done;
    }
    if (r.checked != SCAN_FRAMES) {
        if (atomic_load(&stopping)) goto stopped;
        message = "The startup scan ended before all routes were checked.";
        goto done;
    }
    lock();
    view.scan_passed = 1;
    int start_live = !atomic_load(&stopping);
    if (start_live) status_locked(ENGINE_LIVE, "Checking all three lanes at 400 frames/s.");
    unlock();
    if (!start_live) goto stopped;

    Plan live=new_plan(0);
    if (!session_run_chains(seed,1,supply,&live,checked_frame,&r)) {
        message = "The live CPU pipeline could not complete.";
        goto done;
    }
    if (!exact(&live,&r)) {
        message = "Final checks found a routing or reconstruction error.";
        goto done;
    }
    outcome = ENGINE_DONE;
    if (!r.checked) message = "Stopped before the first live frame.";
    else if (r.late) message = "All frames recovered. Some frames missed their 2.5 ms deadline.";
    else message = "All frames recovered within the 2.5 ms deadline.";
    goto done;
stopped:
    outcome = ENGINE_DONE;
    message = "Stopped before live processing began.";
done:
    if (placed && !tri_platform_reset()) {
        outcome = ENGINE_ERROR;
        message = "The engine could not restore its thread affinity.";
    }
    finish(outcome, message);
}

#ifdef _WIN32
static unsigned __stdcall worker_entry(void *arg)
#else
static void *worker_entry(void *arg)
#endif
{
    (void)arg;
    run_engine();
    return 0;
}

static void join_worker(void)
{
#ifdef _WIN32
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker);
    worker = NULL;
#else
    pthread_join(worker, NULL);
#endif
    joinable = 0;
}

int engine_join_finished(void)
{
    if (!joinable) return 1;
    lock();
    int done = view.phase == ENGINE_DONE || view.phase == ENGINE_ERROR;
    unlock();
    if (done) join_worker();
    return done;
}

int engine_start(void)
{
    if (!engine_join_finished()) return 0;
    lock();
    clear_run();
    atomic_store_explicit(&stopping, 0, memory_order_release);
    status_locked(ENGINE_SCAN, "Checking 10 operators, layer switches and bypass on every lane.");
    unlock();
#ifdef _WIN32
    worker = (HANDLE)_beginthreadex(NULL,0,worker_entry,NULL,0,NULL);
    joinable = worker != NULL;
#else
    joinable = pthread_create(&worker,NULL,worker_entry,NULL) == 0;
#endif
    if (!joinable) finish(ENGINE_ERROR, "Could not start the engine thread.");
    return joinable;
}

void engine_shutdown(void)
{
    engine_stop();
    if (joinable) join_worker();
}
