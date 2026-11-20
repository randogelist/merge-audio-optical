#include "loop.h"
#include <math.h>

int loop_valid(LoopSpec s)
{
    return s.angle_deg >= -180 && s.angle_deg <= 180 &&
           s.radius100 >= 0 && s.radius100 <= 250 &&
           s.start_re100 >= -100 && s.start_re100 <= 100 &&
           s.start_im100 >= -100 && s.start_im100 <= 100;
}

int loop_same(LoopSpec a, LoopSpec b)
{
    return a.angle_deg == b.angle_deg && a.radius100 == b.radius100 &&
           a.start_re100 == b.start_re100 && a.start_im100 == b.start_im100;
}

/* 360 / 64 = 45 eighths of a degree. Integer wrapping gives both ends of
   a circuit the same direction and gives all four axes exact coordinates. */
static LoopCoord direction(int angle_deg, unsigned tick)
{
    const unsigned phase = ((unsigned)(angle_deg + 360) * 8 + (tick % LOOP_EDGES) * 45) % 2880;
    switch (phase) {
    case 0:    return (LoopCoord){1, 0};
    case 720:  return (LoopCoord){0, 1};
    case 1440: return (LoopCoord){-1, 0};
    case 2160: return (LoopCoord){0, -1};
    }
    const double alpha = (double)phase * (3.14159265358979323846 / 1440.0);
    return (LoopCoord){cos(alpha), sin(alpha)};
}

LoopCoord loop_position(LoopSpec s, unsigned tick)
{
    LoopCoord p = {s.start_re100 / 100.0, s.start_im100 / 100.0};
    if (s.radius100 == 0 || tick % LOOP_EDGES == 0) return p;
    const LoopCoord a = direction(s.angle_deg, 0);
    const LoopCoord b = direction(s.angle_deg, tick);
    const double r = s.radius100 / 100.0;
    return (LoopCoord){p.re + r * (b.re-a.re), p.im + r * (b.im-a.im)};
}

LoopCoord loop_edge(LoopSpec s, unsigned tick)
{
    if (!tick || s.radius100 == 0) return (LoopCoord){0, 0};
    const LoopCoord a = direction(s.angle_deg, tick-1);
    const LoopCoord b = direction(s.angle_deg, tick);
    const double r = s.radius100 / 100.0;
    return (LoopCoord){r * (b.re-a.re), r * (b.im-a.im)};
}

/* Fine vertices are on the same circle. At each displayed edge boundary
   use the original direction to share its exact represented position. */
static LoopCoord micro_direction(int angle_deg,unsigned vertex,unsigned microsteps)
{
    if (vertex%microsteps==0) return direction(angle_deg,vertex/microsteps);
    unsigned units=((unsigned)(angle_deg+360)*8*microsteps+vertex*45)%(2880*microsteps);
    if (units%(720*microsteps)==0) {
        unsigned quadrant=units/(720*microsteps);
        return direction(0,quadrant*(LOOP_EDGES/4));
    }
    double alpha=(double)units*(3.14159265358979323846/(1440.0*microsteps));
    return (LoopCoord){cos(alpha),sin(alpha)};
}

LoopCoord loop_micro_edge(LoopSpec s,unsigned tick,unsigned index,unsigned microsteps)
{
    if (tick<1 || tick>LOOP_EDGES || index>=microsteps ||
        (microsteps!=1 && microsteps!=2 && microsteps!=4 && microsteps!=8))
        return (LoopCoord){NAN,NAN};
    if (microsteps==1) return loop_edge(s,tick);
    if (s.radius100==0) return (LoopCoord){0,0};
    unsigned vertex=(tick-1)*microsteps+index;
    LoopCoord a=micro_direction(s.angle_deg,vertex,microsteps);
    LoopCoord b=micro_direction(s.angle_deg,vertex+1,microsteps);
    double r=s.radius100/100.0;
    return (LoopCoord){r*(b.re-a.re),r*(b.im-a.im)};
}

/* A phase unit is 1/64 of an original edge. The finest possible kick is
   another factor of eight smaller. Keeping the vertex index integral makes
   a shared endpoint identical from either adjoining segment, even at wrap. */
LoopCoord loop_phase_position(LoopSpec s,unsigned phase)
{
    phase%=LOOP_PHASE_PER_LAP;
    if (phase%LOOP_PHASE_PER_EDGE==0) return loop_position(s,phase/LOOP_PHASE_PER_EDGE);
    LoopCoord p={s.start_re100/100.0,s.start_im100/100.0};
    if (s.radius100==0) return p;
    LoopCoord a=direction(s.angle_deg,0);
    LoopCoord b=micro_direction(s.angle_deg,phase,LOOP_PHASE_PER_EDGE);
    double r=s.radius100/100.0;
    return (LoopCoord){p.re+r*(b.re-a.re),p.im+r*(b.im-a.im)};
}

LoopCoord loop_segment_micro_edge(LoopSpec s,unsigned start_phase,unsigned units,
                                  unsigned index,unsigned microsteps)
{
    if (start_phase>=LOOP_PHASE_PER_LAP || !units || units>LOOP_PHASE_PER_EDGE ||
        (units&(units-1)) || !(microsteps==1 || microsteps==2 || microsteps==4 || microsteps==8) ||
        index>=microsteps) return (LoopCoord){NAN,NAN};
    if (units==LOOP_PHASE_PER_EDGE && start_phase%LOOP_PHASE_PER_EDGE==0)
        return loop_micro_edge(s,start_phase/LOOP_PHASE_PER_EDGE+1,index,microsteps);
    if (s.radius100==0) return (LoopCoord){0,0};
    const unsigned fine_per_edge=LOOP_PHASE_PER_EDGE*microsteps;
    const unsigned vertex=start_phase*microsteps+index*units;
    LoopCoord a=micro_direction(s.angle_deg,vertex,fine_per_edge);
    LoopCoord b=micro_direction(s.angle_deg,vertex+units,fine_per_edge);
    double r=s.radius100/100.0;
    return (LoopCoord){r*(b.re-a.re),r*(b.im-a.im)};
}

unsigned loop_lead_steps(LoopSpec s)
{
    /* In hundredths, a lead step has length <= 12.5. Compare squared
       integers to avoid an off-by-one at an exact subdivision boundary. */
    const unsigned scaled_norm2 = 4u * (unsigned)(s.start_re100*s.start_re100 +
                                                   s.start_im100*s.start_im100);
    unsigned n = 0;
    while (625u*n*n < scaled_norm2) ++n;
    return n;
}

LoopCoord loop_lead_edge(LoopSpec s)
{
    const unsigned n = loop_lead_steps(s);
    if (!n) return (LoopCoord){0, 0};
    return (LoopCoord){s.start_re100 / (100.0*n), s.start_im100 / (100.0*n)};
}
