#ifndef XY400_SWITCH_SESSION_H
#define XY400_SWITCH_SESSION_H

#include <stddef.h>
#include <stdint.h>
#include "chain.h"

enum { SESSION_LANES = 3, SESSION_CANDIDATES = 10 };

/* Called by the generator before publishing zero-based frame. ids initially
   contains the previous active operator for each lane (initially 0,1,2).
   Return positive to publish, zero to stop and drain, negative to abort. */
typedef int (*SessionControl)(void *ctx, uint64_t frame, unsigned ids[SESSION_LANES]);

typedef ChainLayer SessionSelection;

/* Legacy result fields use this sentinel when the effective route is empty. */
static inline ChainLayer session_first_layer(const OperatorChain *chain)
{
    return chain->depth ? chain->layers[0] : (ChainLayer){BANK_COUNT, {0, 0, 1}};
}

/* The 13-bit encoding identifies an operator and its three parameter values. */
static inline unsigned session_selection_code(SessionSelection s)
{
    return s.id | (s.preset.x_shift << 4) | (s.preset.y_shift << 7) |
           ((s.preset.gain-1) << 10);
}

static inline uint64_t session_route_tag(uint64_t previous, SessionSelection s)
{
    return (previous ^ session_selection_code(s)) * UINT64_C(1099511628211);
}

/* One-layer sessions retain their v3 fingerprints. All other depths start
   with a depth token outside the 13-bit selection space, including bypass.
   Enabled layers then contribute their tokens in forward order. */
static inline uint64_t session_chain_tag(uint64_t previous, const OperatorChain *chain)
{
    if (chain->depth != 1)
        previous = (previous ^ (UINT64_C(8192) + chain->depth)) * UINT64_C(1099511628211);
    for (unsigned layer = 0; layer < chain->depth; ++layer)
        previous = session_route_tag(previous, chain->layers[layer]);
    return previous;
}

/* The generator supplies the last published choices to this callback.
   The callback can set any or all of them for the new frame. */
typedef int (*SessionTune)(void *ctx, uint64_t frame, SessionSelection choices[SESSION_LANES]);

typedef int (*SessionChains)(void *ctx, uint64_t frame, OperatorChain choices[SESSION_LANES]);

typedef struct {
    uint64_t generated, checked, unity, late;
    uint64_t elapsed_ticks, hz, source_tag;
    /* switches counts effective chain changes. counts groups nonempty routes
       by their first operator; a bypass frame contributes no operator count. */
    uint64_t switches[SESSION_LANES], counts[SESSION_LANES][SESSION_CANDIDATES];
    uint64_t bad_frames[SESSION_LANES], bad_bits[SESSION_LANES];
    uint64_t invalid[SESSION_LANES], bad_ids[SESSION_LANES];
    unsigned final_ids[SESSION_LANES]; /* BANK_COUNT on a bypassed lane */
    BankPreset final_presets[SESSION_LANES]; /* first layer, matching final_ids */
    OperatorChain final_chains[SESSION_LANES];
    uint64_t route_tags[SESSION_LANES];
    size_t ring_bytes;
} SessionResult;

/* The two borrowed coefficient arrays are available synchronously only on
   exact frames. wide_coefficients is the exact forward output used by the
   inverse. coefficients is the audio monitor: each lane preserves integer
   values for peak <=512, or scales its peak to 512 with nearest rounding. */
typedef struct {
    uint64_t checked, unity, late, revisions[SESSION_LANES], bad_frames[SESSION_LANES];
    unsigned ids[SESSION_LANES]; /* BANK_COUNT on a bypassed lane */
    BankPreset presets[SESSION_LANES];
    OperatorChain chains[SESSION_LANES];
    const int32_t (*wide_coefficients)[64];
    const int16_t (*coefficients)[64];
} SessionFrame;

typedef void (*SessionObserve)(void *ctx, const SessionFrame *frame);
int session_run_observed(uint64_t seed, int paced, SessionControl control,
                         void *ctx, SessionObserve observe, SessionResult *out);
int session_run_chains(uint64_t seed, int paced, SessionChains control, void *ctx,
                       SessionObserve observe, SessionResult *out);
int session_run_tuned(uint64_t seed, int paced, SessionTune control, void *ctx,
                      SessionObserve observe, SessionResult *out);

/* A completed session returns 1 even if some frames failed checks or deadlines.
   A successful empty session has zero elapsed_ticks. Failure returns 0. */
int session_run(uint64_t seed, int paced, SessionControl control, void *ctx,
                SessionResult *out);

#endif
