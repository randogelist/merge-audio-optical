#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <malloc.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "placement.h"

#include "qft.h"
#include "mf08.h"
#include "extra_views.h"

enum { REFERENCE_SIDE=360, LANES=CCD6_OPERATOR_COUNT, MAX_MICRO=8, MAX_SEGMENTS=4 };
_Static_assert(LANES==6 && CCD6_FIRST_OPERATOR_LP==16, "six orbit cores on the 32 MiB CCD");

typedef struct {
    _Alignas(64) QftBank coefficients[MAX_MICRO];
    unsigned revision, start_phase;
} Magazine;

/* Adjacent mathematical stencil corners can differ by an ulp in the
   archived seed arithmetic. Share checkpoints only for equal coordinates. */
typedef struct {
    double *values;
    unsigned *base,*plus,count;
} Axis;

typedef struct {
    Magazine magazines[MAX_SEGMENTS];
    _Alignas(64) QftBlock product[QFT_TILE_SEEDS];
    _Alignas(64) QftBlock current[QFT_TILE_SEEDS];
    unsigned first_magazine, first_row, rows;
    size_t band_bytes;
    Axis y;
    QftPoint *point;
    uint32_t *pixel;
    size_t vertices, built_slots, applied_slots;
    uint64_t valid;
} Operator;

enum {
    TILE_POINT_TABLE_BYTES = QFT_TILE_SEEDS*(sizeof(QftPoint)+2*sizeof(QftBlock)),
    TILE_PAYLOAD_BYTES = MAX_SEGMENTS*sizeof(Magazine) + TILE_POINT_TABLE_BYTES
};
_Static_assert(QFT_TILE_SEEDS==256 && sizeof(QftPoint)==64 && sizeof(QftBlock)==32,
               "512-coordinate real tangent tile layout");
_Static_assert(offsetof(Magazine,revision)==384 && sizeof(Magazine)==448 && TILE_PAYLOAD_BYTES==34560, "full-tile budget");

typedef struct {
    SetEngine *engine;
    unsigned role;
    HANDLE thread, start, done;
    int pinned;
} Worker;

struct SetEngine {
    Operator op[LANES];
    Axis x;
    Worker workers[LANES];
    volatile LONG cancel, shutdown;
    unsigned revision, start_phase;
    unsigned advance_units, segment_units, segments;
    LoopSpec spec;
    unsigned side, microsteps, lead_steps;
    size_t frame_bytes;
    Mf08Bank mf08;
    Ph07Bank ph07;
    uint64_t checkpoint_units;
    View view;
    int checkpoint_valid,observation_only;
};

static int stopping_tile(SetEngine *engine)
{
    return InterlockedCompareExchange(&engine->cancel,0,0)!=0;
}

static int order_coordinate(const void *a,const void *b)
{
    double x=*(const double *)a, y=*(const double *)b;
    return (x>y)-(x<y);
}

static unsigned coord_index(const Axis *a,double v)
{
    unsigned lo=0, hi=a->count;
    while (lo<hi) {
        unsigned mid=lo+(hi-lo)/2;
        if (a->values[mid]<v) lo=mid+1; else hi=mid;
    }
    return lo;
}

int engine_side_supported(unsigned side)
{
    return side>=LANES && side<=CCD6_MAX_SIDE && side%LANES==0;
}

static int multiply_size(size_t a,size_t b,size_t *result)
{
    if (b && a>SIZE_MAX/b) return 0;
    *result=a*b;
    return 1;
}

static double pixel_center(unsigned side,unsigned index,int vertical)
{
    double delta;
    if (REFERENCE_SIDE%side==0) {
        /* Keep the exact archived subsample center and FP operation order. */
        unsigned stride=REFERENCE_SIDE/side;
        unsigned source=index*stride+(stride-1)/2;
        delta=((double)source+0.5)*0.01;
    } else {
        delta=((double)index+0.5)*(3.6/(double)side);
    }
    return vertical ? 1.8-delta : -1.8+delta;
}

static int make_axis(Axis *a,unsigned side,unsigned offset,unsigned count,int vertical)
{
    /* Both count and side have already been bounded by CCD6_MAX_SIDE. */
    a->values=malloc(2*(size_t)count*sizeof(*a->values));
    a->base=malloc((size_t)count*sizeof(*a->base));
    a->plus=malloc((size_t)count*sizeof(*a->plus));
    if (!a->values || !a->base || !a->plus) return 0;
    for (unsigned i=0;i<count;i++) {
        double v=pixel_center(side,offset+i,vertical);
        a->values[2*i]=v;
        a->values[2*i+1]=v+0.01;
    }
    qsort(a->values,2*count,sizeof(double),order_coordinate);
    a->count=0;
    for (unsigned i=0;i<2*count;i++) {
        double v=a->values[i];
        if (a->count==0 || v!=a->values[a->count-1]) a->values[a->count++]=v;
    }
    for (unsigned i=0;i<count;i++) {
        double v=pixel_center(side,offset+i,vertical);
        a->base[i]=coord_index(a,v);
        a->plus[i]=coord_index(a,v+0.01);
    }
    return 1;
}

static void free_axis(Axis *a)
{
    free(a->values);
    free(a->base);
    free(a->plus);
}

/* Startup work estimate: one unit for each distinct orbit site that a band
   advances and one for each output pixel it colors. The former counts an
   exactly shared coordinate only once inside that band. This model is fixed
   across frames; it makes no assumption about future escape rates. */
static int partition_rows(const Axis *y,unsigned width,unsigned side,size_t limit,
                          unsigned *seen,unsigned bounds[LANES+1])
{
    memset(seen,0,(size_t)y->count*sizeof(*seen));
    unsigned row=0;
    for (unsigned lane=0;lane<LANES;lane++) {
        const unsigned first=row;
        const unsigned last=side-(LANES-1-lane); /* Reserve a row for each remaining worker. */
        const unsigned stamp=lane+1;
        size_t cost=0;
        while (row<last) {
            const unsigned base=y->base[row], plus=y->plus[row];
            unsigned extra=(seen[base]!=stamp)+(base!=plus && seen[plus]!=stamp);
            size_t next=cost+side+(size_t)width*extra;
            if (next>limit) break;
            seen[base]=seen[plus]=stamp;
            cost=next;
            row++;
        }
        if (first==row) return 0;
        if (bounds) bounds[lane]=first;
    }
    if (bounds) bounds[LANES]=row;
    return row==side;
}

static int plan_rows(SetEngine *engine,unsigned bounds[LANES+1])
{
    Axis y={0};
    const unsigned side=engine->side,width=engine->x.count;
    int ok=0;
    if (make_axis(&y,side,0,side,1)) {
        unsigned *seen=malloc((size_t)y.count*sizeof(*seen));
        if (seen) {
            /* Costs are monotone when a band gains rows. A longest feasible
               prefix leaves the shortest suffix; binary search minimizes the
               largest estimated band cost in O(side log(total cost)). */
            size_t lo=0,hi=(size_t)y.count*width+(size_t)side*side;
            while (lo<hi) {
                const size_t mid=lo+(hi-lo)/2;
                if (partition_rows(&y,width,side,mid,seen,NULL)) hi=mid;
                else lo=mid+1;
            }
            ok=partition_rows(&y,width,side,lo,seen,bounds);
            free(seen);
        }
    }
    free_axis(&y);
    return ok;
}

static int prepare_axes(SetEngine *engine)
{
    unsigned bounds[LANES+1];
    size_t pixels;
    if (!multiply_size(engine->side,engine->side,&pixels) ||
        !multiply_size(pixels,sizeof(uint32_t),&engine->frame_bytes) ||
        !make_axis(&engine->x,engine->side,0,engine->side,0) ||
        !plan_rows(engine,bounds)) return 0;
    for (unsigned i=0;i<LANES;i++) {
        Operator *op=&engine->op[i];
        size_t point_bytes;
        op->first_row=bounds[i];
        op->rows=bounds[i+1]-bounds[i];
        op->band_bytes=(size_t)op->rows*engine->side*sizeof(*op->pixel);
        if (!make_axis(&op->y,engine->side,op->first_row,op->rows,1) ||
            !multiply_size(op->y.count,engine->x.count,&op->vertices) ||
            !multiply_size(op->vertices,sizeof(*op->point),&point_bytes)) return 0;
        op->point=_aligned_malloc(point_bytes,64);
        op->pixel=malloc(op->band_bytes);
        if (!op->point || !op->pixel) {
            fprintf(stderr,"ENGINE_ALLOC_FAIL SIDE=%u BAND=%u POINT_BYTES=%zu PIXEL_BYTES=%zu\n",
                    engine->side,i,point_bytes,op->band_bytes);
            return 0;
        }
    }
    return 1;
}

/* Compile the geometric path once on each worker. The tile loop can then
   visit up to four ordered segments while its checkpoint lines are hot. */
static unsigned segment_start(const SetEngine *engine,unsigned segment)
{
    return (engine->start_phase+segment*engine->segment_units)%LOOP_PHASE_PER_LAP;
}

static Magazine *segment_magazine(Operator *op,unsigned segment)
{
    return &op->magazines[(op->first_magazine+segment)%MAX_SEGMENTS];
}

static void compile_chords(Operator *op,const SetEngine *engine)
{
    op->first_magazine=(op->first_magazine+1)%MAX_SEGMENTS;
    for (unsigned i=0;i<engine->segments;i++) {
        Magazine *mag=segment_magazine(op,i);
        const unsigned phase=segment_start(engine,i);
        if (engine->advance_units==0) {
            LoopCoord d=loop_lead_edge(engine->spec);
            qft_compile(&mag->coefficients[0],d.re,d.im);
        } else {
            for (unsigned k=0;k<engine->microsteps;k++) {
                LoopCoord d=loop_segment_micro_edge(engine->spec,phase,engine->segment_units,
                                                    k,engine->microsteps);
                qft_compile(&mag->coefficients[k],d.re,d.im);
            }
        }
        mag->revision=engine->revision;
        mag->start_phase=phase;
    }
}

/* Compose v -> a*v+b*conj(v) after v -> p*v+s*conj(v). */
static QftBlock compose(QftBlock next,QftBlock prev)
{
    return (QftBlock){
        .pr=(next.pr*prev.pr-next.pi*prev.pi)+(next.sr*prev.sr+next.si*prev.si),
        .pi=(next.pr*prev.pi+next.pi*prev.pr)+(next.si*prev.sr-next.sr*prev.si),
        .sr=(next.pr*prev.sr-next.pi*prev.si)+(next.sr*prev.pr+next.si*prev.pi),
        .si=(next.pr*prev.si+next.pi*prev.sr)+(next.si*prev.pr-next.sr*prev.pi)
    };
}

static void advance_tile(Operator *op,QftPoint *points,unsigned count,
                         const QftBank *coeff,unsigned steps)
{
    if (steps==1) {
        _Alignas(64) QftBlock block;
        for (unsigned j=0;j<count;j++) {
            qft_build_block(&points[j],coeff,&block);
            qft_apply_block(&points[j],&block);
        }
        op->built_slots+=count;
        op->applied_slots+=count;
        return;
    }
    for (unsigned j=0;j<count;j++)
        qft_build_block(&points[j],coeff,&op->product[j]);
    for (unsigned k=1;k<steps;k++) {
        for (unsigned j=0;j<count;j++)
            qft_build_block(&points[j],&coeff[k],&op->current[j]);
        for (unsigned j=0;j<count;j++) {
            if (!points[j].alive) continue;
            QftBlock r=compose(op->current[j],op->product[j]);
            if (!isfinite(r.pr) || !isfinite(r.pi) || !isfinite(r.sr) || !isfinite(r.si)) {
                points[j].alive=0;
                continue;
            }
            op->product[j]=r;
        }
    }
    for (unsigned j=0;j<count;j++) qft_apply_block(&points[j],&op->product[j]);
    op->built_slots+=count*steps;
    op->applied_slots+=count;
}

static void advance_lane(SetEngine *engine,Operator *op)
{
    compile_chords(op,engine);
    op->built_slots=op->applied_slots=0;
    const unsigned width=engine->x.count;
    for (size_t base=0;base<op->vertices;base+=QFT_TILE_SEEDS) {
        if (stopping_tile(engine)) return;
        size_t remaining=op->vertices-base;
        unsigned count=remaining>QFT_TILE_SEEDS ? QFT_TILE_SEEDS : (unsigned)remaining;
        QftPoint *points=op->point+base;
        if (!engine->advance_units) {
            for (unsigned j=0;j<count;j++) {
                const size_t id=base+j;
                qft_seed(&points[j],engine->x.values[id%width],op->y.values[id/width]);
            }
            /* The original radial preparation has one commutator per lead kick. */
            const QftBank *lead=segment_magazine(op,0)->coefficients;
            for (unsigned k=0;k<engine->lead_steps;k++) advance_tile(op,points,count,lead,1);
        } else {
            for (unsigned i=0;i<engine->segments;i++)
                advance_tile(op,points,count,segment_magazine(op,i)->coefficients,engine->microsteps);
        }
    }
}

static void observe_lane(SetEngine *engine,Operator *op)
{
    const unsigned width=engine->x.count;
    op->valid=0;
    for (unsigned r=0;r<op->rows;r++) {
        if (stopping_tile(engine)) return;
        const QftPoint *south=op->point+(size_t)op->y.base[r]*width;
        uint32_t *row=op->pixel+(size_t)r*engine->side;
        if (engine->view==VIEW_QFT || engine->view==VIEW_BERRY) {
            const QftPoint *north=op->point+(size_t)op->y.plus[r]*width;
            for (unsigned j=0;j<engine->side;j++) {
                const unsigned west=engine->x.base[j],east=engine->x.plus[j];
                int valid=0;
                if (engine->view==VIEW_BERRY)
                    row[j]=qft_berry_pixel(&south[west],&south[east],&north[east],&north[west],&valid);
                else
                    row[j]=qft_pixel(&south[west],&south[east],&north[east],&north[west],&valid);
                op->valid+=(unsigned)valid;
            }
            continue;
        }
        for (unsigned j=0;j<engine->side;j++) {
            const QftPoint *point=&south[engine->x.base[j]];
            int valid=0;
            if (engine->view==VIEW_MF08)
                row[j]=mf08_pixel(&engine->mf08,point->x,point->y,point->alive,&valid);
            else if (engine->view==VIEW_HALLEY)
                row[j]=mf08_halley_pixel(&engine->mf08,point->x,point->y,point->alive,&valid);
            else if (engine->view==VIEW_GR)
                row[j]=gr_cubic_pixel(point->x,point->y,point->alive,&valid);
            else
                row[j]=ph07_pixel(&engine->ph07,point->x,point->y,point->alive,&valid);
            op->valid+=(unsigned)valid;
        }
    }
}

static DWORD WINAPI worker_main(void *ctx)
{
    Worker *worker=ctx;
    SetEngine *engine=worker->engine;
    worker->pinned=set_pin(CCD6_FIRST_OPERATOR_LP+2u*worker->role);
    SetEvent(worker->done);
    while (WaitForSingleObject(worker->start,INFINITE)==WAIT_OBJECT_0) {
        if (InterlockedCompareExchange(&engine->shutdown,0,0)) break;
        Operator *op=&engine->op[worker->role];
        if (!engine->observation_only) advance_lane(engine,op);
        observe_lane(engine,op);
        SetEvent(worker->done);
    }
    return 0;
}

SetEngine *engine_open(unsigned side)
{
    if (!engine_side_supported(side)) return NULL;
    SetEngine *engine=_aligned_malloc(sizeof(*engine),64);
    if (!engine) return NULL;
    memset(engine,0,sizeof(*engine));
    engine->side=side;
    if (!mf08_compile(&engine->mf08)) {
        fprintf(stderr,"ENGINE_INIT_FAIL=MF08_coefficients\n");
        goto fail;
    }
    if (!prepare_axes(engine)) goto fail;
    for (unsigned r=0;r<LANES;++r) {
        Worker *w=&engine->workers[r];
        w->engine=engine; w->role=r;
        w->start=CreateEventW(NULL,FALSE,FALSE,NULL);
        w->done=CreateEventW(NULL,FALSE,FALSE,NULL);
        if (!w->start || !w->done) goto fail;
        w->thread=CreateThread(NULL,0,worker_main,w,0,NULL);
        if (!w->thread || WaitForSingleObject(w->done,INFINITE)!=WAIT_OBJECT_0 || !w->pinned)
            goto fail;
    }
    if (ccd6_trials_quiet()) return engine;
    printf("MF08_FIRST_JET=PASS W_STAR=%.17g NORMALIZED_A=%.17g "
           "NORMALIZATION_REL_ERROR=%.9g PLUS_CHANNEL_REL_ERROR=%.9g MINUS_CHANNEL_REL_ERROR=%.9g "
           "MF08_KERNEL_BANK_BYTES=%zu\n",engine->mf08.w_star,engine->mf08.a,
           engine->mf08.normalization_rel_error,engine->mf08.plus_channel_rel_error,
           engine->mf08.minus_channel_rel_error,sizeof(engine->mf08));
    printf("ENGINE_SIDE=%u SAMPLES=%zu ORBIT_WORKERS=%u CONTROLLER_LP=28 "
           "JOINED_RASTER=%ux%u BAND_PLAN=minimax_checkpoints_plus_pixels SAMPLE_GRID=%s STENCIL_STEP=0.01 "
           "TANGENT_DIM=512 TABLE_BYTES=%zu MAGAZINE_BYTES=%zu MAGAZINE_SLOTS=%u "
           "FULL_TILE_BUDGET_AT_1_2_4_SEGMENTS=%u,%u,%u TILE_PAYLOAD_BYTES=%u "
           "L1D_REFERENCE_BYTES=49152 L1D_PAYLOAD_PERCENT=%.4f CACHE_RESIDENCY=unmeasured\n",
           side,(size_t)side*side,LANES,side,side,
           REFERENCE_SIDE%side==0 ? "archived_360_subsample" : "uniform_viewport_centers",
           sizeof(engine->op[0].product),sizeof(Magazine),MAX_SEGMENTS,
           (unsigned)(TILE_POINT_TABLE_BYTES+sizeof(Magazine)),
           (unsigned)(TILE_POINT_TABLE_BYTES+2*sizeof(Magazine)),(unsigned)TILE_PAYLOAD_BYTES,
           (unsigned)TILE_PAYLOAD_BYTES,100.0*TILE_PAYLOAD_BYTES/49152.0);
    size_t largest=0,point_bytes=0;
    for (unsigned r=0;r<LANES;r++) {
        Operator *op=&engine->op[r];
        const size_t tile=op->vertices<QFT_TILE_SEEDS ? op->vertices : QFT_TILE_SEEDS;
        if (tile>largest) largest=tile;
        point_bytes+=op->vertices*sizeof(QftPoint);
        printf("ORBIT_WORKER=%u LOGICAL_CPU=%u FIRST_ROW=%u ROW_END_EXCLUSIVE=%u "
               "VERTEX_SLOTS=%zu POINT_BYTES=%zu PRIVATE_BAND_BYTES=%zu MAX_TILE_SEEDS=%zu\n",
               r+1,CCD6_FIRST_OPERATOR_LP+2u*r,op->first_row,op->first_row+op->rows,
               op->vertices,op->vertices*sizeof(QftPoint),op->band_bytes,tile);
    }
    const size_t raster_bytes=4*engine->frame_bytes; /* one combined bands + three host rasters */
    const size_t counted=point_bytes+raster_bytes;
    const size_t l3_bytes=(size_t)32*1024*1024; /* validated by set_bind_process */
    printf("CPU_CHECKPOINT_BYTES=%zu CPU_FOUR_RASTERS_BYTES=%zu COUNTED_CPU_PAYLOAD_BYTES=%zu "
           "CCD_L3_BYTES=%zu COUNTED_PAYLOAD_FITS_L3=%s CACHE_RESIDENCY=unmeasured\n",
           point_bytes,raster_bytes,counted,l3_bytes,counted<=l3_bytes?"yes":"no");
    /* The one-kick path uses a single aligned local block. Magazine metadata at offset
       384 occupy a separate cache line from the selected coefficient banks. */
    for (unsigned m=1;m<=MAX_MICRO;m*=2) {
        size_t one_table=(sizeof(QftBlock)*largest+63)/64*64;
        size_t working=sizeof(QftPoint)*largest+(m==1 ? 64u : 2*one_table);
        size_t bank_lines=(m*sizeof(QftBank)+63)/64*64+64;
        printf("LARGEST_TILE_SEEDS=%zu KICKS_PER_SEGMENT=%u TILE_LINE_BYTES_AT_1_2_4_SEGMENTS=%zu,%zu,%zu\n",
               largest,m,working+bank_lines,working+2*bank_lines,working+4*bank_lines);
    }
    return engine;
fail:
    engine_close(engine); return NULL;
}

static int dispatch_lanes(SetEngine *engine,uint64_t contour_units,
                          int (*cancelled)(void *),void *context)
{
    if (engine->view==VIEW_PH07) engine->ph07=ph07_compile(contour_units);
    InterlockedExchange(&engine->cancel,0);
    HANDLE done[LANES];
    for (unsigned r=0;r<LANES;++r) {
        if (!SetEvent(engine->workers[r].start)) {
            InterlockedExchange(&engine->cancel,1);
            for (unsigned k=0;k<r;k++) WaitForSingleObject(done[k],INFINITE);
            return -1;
        }
        done[r]=engine->workers[r].done;
    }
    for (;;) {
        DWORD wait=WaitForMultipleObjects(LANES,done,TRUE,2);
        if (wait==WAIT_OBJECT_0) break;
        if (wait!=WAIT_TIMEOUT) {
            InterlockedExchange(&engine->cancel,1);
            for (unsigned k=0;k<LANES;k++) WaitForSingleObject(done[k],INFINITE);
            return -1;
        }
        if (cancelled && cancelled(context)) InterlockedExchange(&engine->cancel,1);
    }
    if (stopping_tile(engine) || (cancelled && cancelled(context))) return 0;
    return 1;
}

static void copy_raster(const SetEngine *engine,unsigned char *rgba,uint64_t *valid_count)
{
    uint64_t total=0;
    for (unsigned lane=0;lane<LANES;++lane) {
        const Operator *op=&engine->op[lane];
        memcpy(rgba+(size_t)op->first_row*engine->side*sizeof(*op->pixel),op->pixel,op->band_bytes);
        total+=op->valid;
    }
    *valid_count=total;
}

void engine_set_view(SetEngine *engine,int view)
{
    if (engine && (unsigned)view<VIEW_COUNT) engine->view=(View)view;
}

int engine_reobserve(SetEngine *engine,unsigned char *rgba,size_t bytes,
                     int (*cancelled)(void *),void *context,uint64_t *valid_count)
{
    if (!engine || !engine->checkpoint_valid || !rgba ||
        bytes<engine->frame_bytes || !valid_count) return -1;
    if (cancelled && cancelled(context)) return 0;
    engine->observation_only=1;
    int dispatched=dispatch_lanes(engine,engine->checkpoint_units,cancelled,context);
    if (dispatched==1) copy_raster(engine,rgba,valid_count);
    return dispatched;
}

int engine_advance(SetEngine *engine,unsigned revision,LoopSpec spec,unsigned start_phase,
                   unsigned advance_units,unsigned microsteps,unsigned char *rgba,size_t bytes,
                   int (*cancelled)(void *),void *context,uint64_t *valid_count)
{
    if (!engine || !revision || !loop_valid(spec) || start_phase>=LOOP_PHASE_PER_LAP ||
        (!advance_units && start_phase) || advance_units>MAX_SEGMENTS*LOOP_PHASE_PER_EDGE ||
        (advance_units&(advance_units-1)) ||
        (microsteps!=1 && microsteps!=2 && microsteps!=4 && microsteps!=8) ||
        !rgba || bytes<engine->frame_bytes || !valid_count) return -1;
    if (cancelled && cancelled(context)) return 0;
    if (advance_units && (!engine->checkpoint_valid || engine->revision!=revision ||
        !loop_same(engine->spec,spec) || start_phase!=engine->checkpoint_units%LOOP_PHASE_PER_LAP ||
        UINT64_MAX-engine->checkpoint_units<advance_units)) return -1;
    /* A new orbit starts the PH07 clock at zero. A contour wrap only
       changes the phase index used to select the next QFT segment. */
    const uint64_t next_units=advance_units ? engine->checkpoint_units+advance_units : 0;
    /* A partial advance can write some rows before the cancellation poll.
       Only publish/reuse a checkpoint after all workers complete. */
    engine->checkpoint_valid=0;
    engine->revision=revision; engine->spec=spec; engine->start_phase=start_phase;
    engine->advance_units=advance_units;
    engine->segments=advance_units>LOOP_PHASE_PER_EDGE ? advance_units/LOOP_PHASE_PER_EDGE : 1;
    engine->segment_units=advance_units/engine->segments;
    engine->microsteps=microsteps;
    engine->lead_steps=advance_units ? 0 : loop_lead_steps(spec);
    engine->observation_only=0;
    int dispatched=dispatch_lanes(engine,next_units,cancelled,context);
    if (dispatched!=1) return dispatched;
    const unsigned applies=advance_units ? engine->segments : engine->lead_steps;
    const unsigned builds=advance_units ? applies*microsteps : applies;
    for (unsigned lane=0;lane<LANES;++lane) {
        Operator *op=&engine->op[lane];
        if (op->built_slots!=op->vertices*builds || op->applied_slots!=op->vertices*applies)
            return -1;
        for (unsigned i=0;i<engine->segments;i++) {
            const Magazine *mag=segment_magazine(op,i);
            if (mag->revision!=revision || mag->start_phase!=segment_start(engine,i)) return -1;
        }
    }
    copy_raster(engine,rgba,valid_count);
    engine->checkpoint_units=next_units;
    engine->checkpoint_valid=1;
    return 1;
}

int engine_render(SetEngine *engine,unsigned revision,LoopSpec spec,unsigned tick,unsigned microsteps,
                  unsigned char *rgba,size_t bytes,int (*cancelled)(void *),
                  void *context,uint64_t *valid_count)
{
    if (tick>LOOP_EDGES) return -1;
    const unsigned start=tick ? (tick-1)*LOOP_PHASE_PER_EDGE : 0;
    return engine_advance(engine,revision,spec,start,tick ? LOOP_PHASE_PER_EDGE : 0,
                          microsteps,rgba,bytes,cancelled,context,valid_count);
}

void engine_close(SetEngine *engine)
{
    if (!engine) return;
    InterlockedExchange(&engine->shutdown,1); InterlockedExchange(&engine->cancel,1);
    for (unsigned r=0;r<LANES;++r)
        if (engine->workers[r].start) SetEvent(engine->workers[r].start);
    for (unsigned r=0;r<LANES;++r) {
        Worker *w=&engine->workers[r];
        if (w->thread) { WaitForSingleObject(w->thread,INFINITE); CloseHandle(w->thread); }
    }
    for (unsigned r=0;r<LANES;++r) {
        Worker *w=&engine->workers[r];
        if (w->start) CloseHandle(w->start);
        if (w->done) CloseHandle(w->done);
    }
    for (unsigned i=0;i<LANES;i++) {
        free_axis(&engine->op[i].y);
        free(engine->op[i].pixel);
        _aligned_free(engine->op[i].point);
    }
    free_axis(&engine->x);
    _aligned_free(engine);
}
