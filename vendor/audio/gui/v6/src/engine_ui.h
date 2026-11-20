#ifndef XY400_ENGINE_UI_H
#define XY400_ENGINE_UI_H

#include <stdint.h>
#include "chain.h"

typedef enum EnginePhase {
    ENGINE_IDLE, ENGINE_SCAN, ENGINE_LIVE, ENGINE_DRAINING, ENGINE_DONE, ENGINE_ERROR
} EnginePhase;

typedef struct {
    EnginePhase phase;
    /* Slots are in editor order, including bypassed positions. Requested
       and active chains contain only enabled slots in execution order. */
    ChainLayer slots[3][CHAIN_MAX];
    unsigned enabled_mask[3];
    OperatorChain requested_chain[3], active_chain[3];
    /* Legacy first executing operator, or BANK_COUNT for an identity chain. */
    unsigned requested[3], active[3], cpu[8];
    BankPreset requested_preset[3], active_preset[3];
    int placement_known, scan_passed;
    uint64_t checked, unity, late, seed, swaps[3], bad_frames[3], last_applied[3];
    char message[192];
} EngineView;

/* Entry points belong to one UI thread. The generator and checker are
   separate workers. IDs and lanes are zero based, last_applied is one based.
   checked==0 means no current-session activation has been confirmed. */
void engine_init(void);
/* Set at startup, before launching the engine. The checker calls this sink
   only for exact live frames. The arrays expire when the call returns. */
typedef void (*EngineOutputSink)(const int16_t coefficients[3][64]);
void engine_init_with_output(EngineOutputSink sink);
int engine_start(void);
/* Compatibility helper enables the first depth slots (0..3). */
void engine_set_depth(unsigned lane, unsigned depth);
/* Slots 0..2 may be edited with either switch position. Moving one slot
   carries its enable flag, selection and all ten saved presets. */
void engine_set_layer_enabled(unsigned lane, unsigned slot, int enabled);
void engine_move_layer(unsigned lane, unsigned from, unsigned to);
void engine_set_layer(unsigned lane, unsigned layer, unsigned id);
void engine_set_layer_axis(unsigned lane, unsigned layer, unsigned axis, unsigned value);
/* Compatibility setters select or edit the first layer. */
void engine_set_lane(unsigned lane, unsigned id);
/* Apply to the lane's selected operator. Axis 0: X roll 0..7; axis 1:
   Y roll 0..7; axis 2: gain 1..8. Invalid arguments have no effect. */
void engine_set_axis(unsigned lane, unsigned axis, unsigned value);
void engine_stop(void);
void engine_snapshot(EngineView *out);
/* Returns 1 if the worker was joined or none exists; 0 while busy. */
int engine_join_finished(void);
void engine_shutdown(void);

#endif
