#ifndef CCD32_QFT_ENGINE_H
#define CCD32_QFT_ENGINE_H
#include <stddef.h>
#include <stdint.h>
#include "loop.h"
#include "views.h"

typedef struct SetEngine SetEngine;

enum { CCD6_MAX_SIDE=2160 };
int engine_side_supported(unsigned side);

/* One owner (LP28) dispatches six disjoint horizontal bands and joins them
   into a single square. Tick 0 seeds the viewport and advances to the specified
   starting time. Call ticks 1..LOOP_EDGES in order; the next lap continues
   at tick 1. Restart or recover from partial work by requesting tick 0. Results
   use 1, 2, 4 or 8 internal kicks per contour edge with one accumulated
   commutator. Pixels are native 32-bit 0xFFRRGGBB words, row-major from the upper left. */
SetEngine *engine_open(unsigned side);
/* Select one of the views.h readouts between worker jobs. The selector
   preserves the orbit and its absolute contour clock. */
void engine_set_view(SetEngine *engine,int view);
/* Read the last complete checkpoint again without advancing its phase or
   altering orbit state. As with advance, return 1/0/-1 on success, cancellation
   or error. A cancelled observation leaves the checkpoint reusable. */
int engine_reobserve(SetEngine *engine,unsigned char *rgba,size_t bytes,
                     int (*cancelled)(void *),void *context,uint64_t *valid_count);
/* Advance the carried checkpoint from start_phase by 1,2,4,...,256 phase
   units. Use (0,0) to reseed. For speeds above one original edge, update
   the commutator after each full edge. Return 1 on completion, 0 on
   cancellation and -1 on an invalid request or worker failure. */
int engine_advance(SetEngine *engine,unsigned revision,LoopSpec spec,unsigned start_phase,
                   unsigned advance_units,unsigned microsteps,unsigned char *rgba,size_t bytes,
                   int (*cancelled)(void *),void *context,uint64_t *valid_count);
int engine_render(SetEngine *engine,unsigned revision,LoopSpec spec,unsigned tick,unsigned microsteps,
                  unsigned char *rgba,size_t bytes,int (*cancelled)(void *),
                  void *context,uint64_t *valid_count);
void engine_close(SetEngine *engine);
#endif
