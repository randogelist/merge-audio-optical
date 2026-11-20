#ifndef QFT512_COMPLEX_LOOP_H
#define QFT512_COMPLEX_LOOP_H
enum { LOOP_EDGES=64, LOOP_PHASE_PER_EDGE=64, LOOP_PHASE_PER_LAP=LOOP_EDGES*LOOP_PHASE_PER_EDGE };
typedef struct { int angle_deg, radius100, start_re100, start_im100; } LoopSpec;
typedef struct { double re, im; } LoopCoord;
int loop_valid(LoopSpec s);
int loop_same(LoopSpec a, LoopSpec b);
LoopCoord loop_position(LoopSpec s,unsigned tick);
LoopCoord loop_edge(LoopSpec s,unsigned tick); /* arriving edge 1..64 */
LoopCoord loop_micro_edge(LoopSpec s,unsigned tick,unsigned index,unsigned microsteps);
LoopCoord loop_phase_position(LoopSpec s,unsigned phase);
/* One segment moves forward by 1..64 dyadic phase units. Index is 0..m-1. */
LoopCoord loop_segment_micro_edge(LoopSpec s,unsigned start_phase,unsigned units,
                                  unsigned index,unsigned microsteps);
unsigned loop_lead_steps(LoopSpec s);
LoopCoord loop_lead_edge(LoopSpec s);
#endif
