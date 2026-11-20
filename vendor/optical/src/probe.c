#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include "probe.h"
#include "paths.h"

typedef struct {
    /* 0 = missing, 1 = observed, 2 = duplicate */
    unsigned char count;
    long long qpc;
} GpuMark;

struct Probe {
    unsigned side, speed;
    unsigned cpu_count, ready_late;
    long long min_ticks, max_ticks;
    volatile LONG invalid;
    /* Separate arrays allow each producer to write independently. A serial
       in CPU's event payload also serves as the initialized flag. */
    TelemetryEvent cpu[CCD6_PROBE_FRAMES];
    GpuMark verified[CCD6_PROBE_FRAMES];
    GpuMark presented[CCD6_PROBE_FRAMES];
};

Probe *probe_open(unsigned side, unsigned speed_units)
{
    if (!side || !speed_units || speed_units>4u*LOOP_PHASE_PER_EDGE ||
        (speed_units&(speed_units-1u))) return NULL;
    Probe *p=calloc(1,sizeof(*p));
    if (p) {
        p->side=side;
        p->speed=speed_units;
    }
    return p;
}

void probe_record(Probe *p, const TelemetryEvent *e)
{
    if (!p) return;
    if (!e || e->serial<1 || e->serial>CCD6_PROBE_FRAMES) {
        InterlockedExchange(&p->invalid,1);
        return;
    }
    size_t i=(size_t)e->serial-1;
    if (e->kind==TELEMETRY_CPU) {
        if (i!=p->cpu_count || e->at_qpc<0 || (i && e->at_qpc<=p->cpu[i-1].at_qpc)) {
            InterlockedExchange(&p->invalid,1);
            return;
        }
        if (i>CCD6_PROBE_WARM) {
            const long long gap=e->at_qpc-p->cpu[i-1].at_qpc;
            if (!p->min_ticks || gap<p->min_ticks) p->min_ticks=gap;
            if (gap>p->max_ticks) p->max_ticks=gap;
            if (e->ready_late) ++p->ready_late;
        }
        p->cpu[i]=*e;
        ++p->cpu_count;
        return;
    }
    GpuMark *mark;
    if (e->kind==TELEMETRY_GPU_VERIFIED) mark=&p->verified[i];
    else if (e->kind==TELEMETRY_GPU_PRESENT) mark=&p->presented[i];
    else {
        InterlockedExchange(&p->invalid,1);
        return;
    }
    if (mark->count) mark->count=2;
    else {
        mark->qpc=e->at_qpc;
        mark->count=1;
    }
}

int probe_failed_prefix(const Probe *p, long long hz)
{
    if (!p || hz<=0 || p->cpu_count<=1+CCD6_PROBE_WARM) return 0;
    /* Ceiling of 2.5 ms and floor of 2.55 ms, without rounding to display
       precision. Quotient and remainder also avoid overflowing hz*51. */
    const long long lower=hz/400+(hz%400!=0);
    const long long upper=(hz/20000)*51+((hz%20000)*51)/20000;
    return p->ready_late || p->min_ticks<lower || p->max_ticks>upper;
}

static int canonical(const Probe *p, unsigned i)
{
    const TelemetryEvent *e=&p->cpu[i];
    unsigned distance=i*p->speed;
    unsigned start=i? (distance-p->speed)%LOOP_PHASE_PER_LAP : 0;
    unsigned end=i? 1+(distance-1)%LOOP_PHASE_PER_LAP : 0;
    unsigned lap=i? 1+(distance-1)/LOOP_PHASE_PER_LAP : 1;
    unsigned segments=i? (p->speed+LOOP_PHASE_PER_EDGE-1)/LOOP_PHASE_PER_EDGE : 0;
    return e->revision && e->revision==p->cpu[0].revision &&
        loop_same(e->spec,p->cpu[0].spec) && loop_valid(e->spec) &&
        e->paced && e->side==p->side && e->speed_units==p->speed &&
        e->microsteps==1 && e->phase_start==start && e->phase_end==end &&
        e->edge==end/LOOP_PHASE_PER_EDGE && e->lap==lap && e->segment_count==segments;
}

int probe_result(Probe *p, long long hz, Ccd6Trial *out)
{
    if (!out) return 0;
    *out=(Ccd6Trial){0};
    if (!p || hz<=0 || p->invalid) return 0;
    const unsigned first=1+CCD6_PROBE_WARM;
    if (p->cpu_count<=first) return 0;
    const int failed=probe_failed_prefix(p,hz);
    const unsigned frames=p->cpu_count-first;
    if (frames<CCD6_PROBE_MEASURE && !failed) return 0;
    int cpu_pass=!failed, gpu_all=(frames==CCD6_PROBE_MEASURE);
    unsigned verified=0, presented=0;
    for (unsigned i=0;i<CCD6_PROBE_FRAMES;++i) {
        if (i>=p->cpu_count) {
            if (p->verified[i].count || p->presented[i].count) return 0;
            continue;
        }
        const TelemetryEvent *e=&p->cpu[i];
        if (e->serial!=i+1 || e->valid>(uint64_t)p->side*p->side || !canonical(p,i)) {
            fprintf(stderr,"Incomplete or invalid CPU probe data at serial %u.\n",i+1);
            return 0;
        }
        if (i<first) continue;
        if (e->missed_slots) cpu_pass=0;
        const GpuMark v=p->verified[i], g=p->presented[i];
        if (v.count) ++verified;
        if (g.count) ++presented;
        if ((v.count && v.qpc<e->at_qpc) ||
            (g.count && (!v.count || g.qpc<v.qpc))) {
            fprintf(stderr,"Inconsistent GPU probe data at serial %u.\n",i+1);
            return 0;
        }
        if (v.count!=1 || g.count!=1) gpu_all=0;
    }
    const TelemetryEvent *last=&p->cpu[p->cpu_count-1];
    long long elapsed=last->at_qpc-p->cpu[first-1].at_qpc;
    double fps=(double)frames*(double)hz/(double)elapsed;
    if (fps<399.-1e-8 || fps>400.+1e-8) cpu_pass=0;
    double min_ms=1000.*(double)p->min_ticks/(double)hz;
    double max_ms=1000.*(double)p->max_ticks/(double)hz;
    if (last->valid>UINT_MAX) return 0;
    *out=(Ccd6Trial){
        .side=p->side, .speed_units=p->speed, .cpu_pass=(unsigned)cpu_pass,
        .gpu_all=(unsigned)gpu_all, .frames=frames, .ready_late=p->ready_late,
        .verified=verified, .presented=presented, .valid_last=(unsigned)last->valid,
        .fps=fps, .min_gap_ms=min_ms, .max_gap_ms=max_ms
    };
    return 1;
}

int probe_save(Probe *p, const char *path, long long hz)
{
    Ccd6Trial t;
    if (!path || !*path || !probe_result(p,hz,&t)) return 0;
    double valid_pct=100.*t.valid_last/((double)t.side*t.side);
    printf("PROBE SIDE=%u SPEED_UNITS=%u CPU_PASS=%u GPU_ALL=%u FRAMES=%u "
           "FPS=%.9f MIN_GAP_MS=%.9f MAX_GAP_MS=%.9f READY_LATE=%u "
           "VERIFIED=%u PRESENTED=%u VALID_LAST=%u VALID_LAST_PERCENT=%.4f\n",
           t.side,t.speed_units,t.cpu_pass,t.gpu_all,t.frames,t.fps,t.min_gap_ms,
           t.max_gap_ms,t.ready_late,t.verified,t.presented,t.valid_last,valid_pct);
    FILE *out=ccd6_fopen_utf8(path,L"w");
    if (!out) {perror(path);return 0;}
    int ok=fprintf(out,"CCD6_V1 %u %u %u %u %u %.12f %.12f %.12f %u %u %u %u\n",
                   t.side,t.speed_units,t.cpu_pass,t.gpu_all,t.frames,t.fps,t.min_gap_ms,
                   t.max_gap_ms,t.ready_late,t.verified,t.presented,t.valid_last)>=0;
    if (fclose(out)!=0) ok=0;
    if (!ok) fprintf(stderr,"Could not save complete probe record in %s.\n",path);
    return ok;
}

void probe_close(Probe *p)
{
    free(p);
}
