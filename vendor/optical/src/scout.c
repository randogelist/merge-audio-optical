#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "placement.h"
#include "session.h"
#include "probe.h"
#include "scout.h"
#define CAP_SCOUT
#include "scout_csv.h"

enum { REPEATS=3, SIDE_STRIDE=6, DEFAULT_CEILING=1080 };
static const char summary_header[]=
    "sweep_id,trial,side,speed_units,operator_steps,frames,cpu_pass,gpu_all,fps,"
    "min_gap_ms,max_gap_ms,ready_late,gpu_verified,presents_accepted,valid_last";

typedef struct {
    unsigned max_side,speed;
    int show,quick;
    const char *csv;
} Search;

static int positive(const char *s,unsigned *number)
{
    unsigned n=0;
    if (!s || !*s) return 0;
    for (;*s;s++) {
        unsigned digit=(unsigned)(*s-'0');
        if (digit>9 || n>(UINT_MAX-digit)/10) return 0;
        n=n*10+digit;
    }
    *number=n;
    return n>0;
}

static void usage(void)
{
    puts("QFT512_CCD6_SixViews.exe --scout [--quick] [--max-side N] [--speed-units U] [--csv PATH] [--no-view]\n"
         "Sides are multiples of 6 from 6 through 2160. Default ceiling 1080.\n"
         "Speed units 1,2,4,...,256. 64 is 1x. Close the scout window to cancel.\n"
         "Default searches the full domain for the two maxima. --quick reports the best tested.");
}

static int parse(int argc,char **argv,Search *cfg)
{
    for (int i=2;i<argc;++i) {
        const char *flag=argv[i];
        if (!strcmp(flag,"--no-view")) {cfg->show=0;continue;}
        if (!strcmp(flag,"--quick")) {cfg->quick=1;continue;}
        if (++i>=argc) return 0;
        const char *value=argv[i];
        if (!strcmp(flag,"--csv")) {
            if (!*value) return 0;
            cfg->csv=value;
        } else if (!strcmp(flag,"--max-side")) {
            if (!positive(value,&cfg->max_side) || !engine_side_supported(cfg->max_side)) return 0;
        } else if (!strcmp(flag,"--speed-units")) {
            if (!positive(value,&cfg->speed) || cfg->speed>4*LOOP_PHASE_PER_EDGE ||
                (cfg->speed&(cfg->speed-1))) return 0;
        } else return 0;
    }
    return 1;
}

static int record_trial(ScoutCsvBatch *summary,long long id,unsigned trial,const Ccd6Trial *r)
{
    if (fprintf(summary->file,"%lld,%u,%u,%u,1,%u,%u,%u,%.9f,%.9f,%.9f,%u,%u,%u,%u\r\n",
            id,trial,r->side,r->speed_units,r->frames,r->cpu_pass,r->gpu_all,r->fps,
            r->min_gap_ms,r->max_gap_ms,r->ready_late,r->verified,r->presented,r->valid_last)<0 ||
        fflush(summary->file)) return 0;
    ScoutCsvOffset committed=SCOUT_CSV_TELL(summary->file);
    if (committed<0) return 0;
    summary->original=committed;
    return 1;
}

enum { VISITED=1, CPU_QUALIFIED=2, GPU_QUALIFIED=4 };

typedef struct {
    const Search *cfg;
    Ccd6Session *session;
    ScoutCsvBatch *summary;
    long long sweep_id;
    unsigned best_cpu,best_gpu,visited,completed_trials;
    unsigned best_cpu_frames,best_cpu_presents;
    double best_cpu_seconds;
    unsigned char decisions[CCD6_MAX_SIDE/SIDE_STRIDE+1];
    int io_ok;
} Sweep;

/* Each higher successful bound remains valid as the search continues. A side
   below the CPU bound can stop after a GPU failure because its residual CPU
   trials can no longer improve either maximum. */
static int test_side(Sweep *s,unsigned side)
{
    const Search *cfg=s->cfg;
    if (side>cfg->max_side || side<=s->best_gpu) return 0;
    unsigned char *decision=&s->decisions[side/SIDE_STRIDE];
    if (*decision&VISITED) return 0;
    ++s->visited;
    unsigned domain=cfg->max_side/SIDE_STRIDE;
    int cpu_possible=1,gpu_possible=1;
    unsigned side_frames=0,side_presents=0;
    double side_seconds=0.;
    for (unsigned trial=1;trial<=REPEATS;trial++) {
        session_progress(s->session,side,trial,s->best_cpu,s->visited,domain,!cfg->quick);
        Ccd6Trial r;
        int result=session_run(s->session,side,cfg->speed,cfg->csv,1,CCD6_PROBE_FRAMES,&r);
        if (result!=1) {
            fprintf(stderr,"SCOUT_STOP=%s AT_SIDE=%u TRIAL=%u\n",
                    result<0?"cancelled":"probe_error",side,trial);
            return result<0?3:1;
        }
        if (!record_trial(s->summary,s->sweep_id,trial,&r)) {
            s->io_ok=0;
            return 1;
        }
        ++s->completed_trials;
        side_frames+=r.frames;
        side_presents+=r.presented;
        if(r.fps>0.)side_seconds+=r.frames/r.fps;
        cpu_possible=cpu_possible && r.cpu_pass && r.frames==CCD6_PROBE_MEASURE;
        gpu_possible=gpu_possible && cpu_possible && r.gpu_all;
        if (trial==REPEATS && cpu_possible) {
            *decision|=CPU_QUALIFIED;
            if (side>s->best_cpu) {
                s->best_cpu=side;
                s->best_cpu_frames=side_frames;
                s->best_cpu_presents=side_presents;
                s->best_cpu_seconds=side_seconds;
            }
            if (gpu_possible) {
                *decision|=GPU_QUALIFIED;
                s->best_gpu=side;
            }
            session_progress(s->session,side,trial,s->best_cpu,s->visited,domain,!cfg->quick);
        }
        printf("SCOUT SIDE=%u TRIAL=%u/%u FPS=%.3f CPU=%s GPU=%u/%u "
               "BEST_CPU=%u BEST_GPU=%u\n",side,trial,(unsigned)REPEATS,r.fps,
               r.cpu_pass?"pass":"fail",r.presented,r.frames,s->best_cpu,s->best_gpu);
        fflush(stdout);
        if (!cpu_possible || (!gpu_possible && side<=s->best_cpu)) break;
    }
    *decision|=VISITED;
    return 0;
}

/* Establish a useful first image and lower bounds before visiting costly high
   resolutions. A failed bracket guides ordering only. */
static int seed_bounds(Sweep *s)
{
    const unsigned descending[]={180,144,108,72,36,6};
    const unsigned ascending[]={252,288,360,540,720,1080,1440,1800,2160};
    const unsigned first=s->cfg->max_side<216?s->cfg->max_side:216;
    int rc=test_side(s,first);
    if (rc) return rc;
    for (size_t i=0;i<sizeof(descending)/sizeof(*descending) && !s->best_gpu;i++) {
        if (descending[i]>=first) continue;
        rc=test_side(s,descending[i]);
        if (rc) return rc;
    }
    if (!(s->decisions[first/SIDE_STRIDE]&CPU_QUALIFIED)) return 0;
    for (size_t i=0;i<sizeof(ascending)/sizeof(*ascending);i++) {
        unsigned side=ascending[i]<s->cfg->max_side?ascending[i]:s->cfg->max_side;
        if (side<=first) break;
        rc=test_side(s,side);
        if (rc || side==s->cfg->max_side || !(s->decisions[side/SIDE_STRIDE]&CPU_QUALIFIED)) break;
    }
    return rc;
}

static unsigned current_best(const Sweep *s,int gpu)
{
    return gpu?s->best_gpu:s->best_cpu;
}

/* Refine only the gap between the current best and nearest included higher
   failed side. Larger, isolated passing sizes can exist outside this gap. */
static int refine_bracket(Sweep *s,int gpu)
{
    unsigned low=current_best(s,gpu);
    if (low>=s->cfg->max_side) return 0;
    unsigned upper=low+SIDE_STRIDE;
    while (upper<s->cfg->max_side && !(s->decisions[upper/SIDE_STRIDE]&VISITED))
        upper+=SIDE_STRIDE;
    for (unsigned side=upper;side>current_best(s,gpu);side-=SIDE_STRIDE) {
        int rc=test_side(s,side);
        if (rc) return rc;
    }
    return 0;
}

static int search_sizes(Sweep *s)
{
    int rc=seed_bounds(s);
    if (rc) return rc;
    if (s->cfg->quick) {
        /* Include 360 and its multiples explicitly because the .01 stencil
           can share more vertex coordinates on these grids. */
        const unsigned special[]={90,120,180,240,360,720,1080};
        for (size_t i=0;i<sizeof(special)/sizeof(*special);i++) {
            rc=test_side(s,special[i]);
            if (rc) return rc;
        }
        rc=refine_bracket(s,0);
        if (!rc) rc=refine_bracket(s,1);
        if (rc) return rc;
    } else {
        /* Joint GPU qualification implies CPU qualification. Thus every size
           above the lower (GPU) bound could improve at least one objective.
           With no GPU winner, this loop reaches side six. */
        for (unsigned side=s->cfg->max_side;side>s->best_gpu;side-=SIDE_STRIDE) {
            rc=test_side(s,side);
            if (rc) return rc;
        }
    }
    printf("SCOUT_COMPLETE=1 SEARCH=%s TESTED_SIDES=%u DOMAIN_SIDES=%u CEILING=%u "
           "STRIDE=%d SPEED_X=%.6g ",s->cfg->quick?"quick":"exact",s->visited,
           s->cfg->max_side/SIDE_STRIDE,s->cfg->max_side,SIDE_STRIDE,
           (double)s->cfg->speed/LOOP_PHASE_PER_EDGE);
    if (s->cfg->quick)
        printf("BEST_TESTED_6CORE_JOINED_SIDE=%u BEST_TESTED_GPU_COMPLETE_SIDE=%u\n",s->best_cpu,s->best_gpu);
    else
        printf("LARGEST_6CORE_JOINED_SIDE=%u LARGEST_GPU_COMPLETE_SIDE=%u\n",s->best_cpu,s->best_gpu);
    fflush(stdout);
    return 0;
}

int ccd6_scout(int argc,char **argv)
{
    Search cfg={.max_side=DEFAULT_CEILING,.speed=LOOP_PHASE_PER_EDGE,.show=1,
                .csv="QFT512_CCD6_SixViews_Timings.csv"};
    if (argc==3 && !strcmp(argv[2],"--help")) {usage();return 0;}
    if (!parse(argc,argv,&cfg)) {usage();return 2;}
    const char suffix[]=".scout.csv";
    size_t n=strlen(cfg.csv);
    char *report=malloc(n+sizeof(suffix));
    if (!report) return 1;
    memcpy(report,cfg.csv,n);
    memcpy(report+n,suffix,sizeof(suffix));
    unsigned first=cfg.max_side<216?cfg.max_side:216;
    printf("SCOUT_BEGIN VIEW=qft SEARCH=%s FIRST_SIDE=%u CEILING=%u STRIDE=6 REPEATS=3 TARGET_FPS=400 "
           "PRESET=A KICKS_PER_SEGMENT=1 SPEED_UNITS=%u WARM_FRAMES=%d MEASURED_FRAMES=%d\n"
           "SCOUT_SUMMARY_CSV=%s\n",cfg.quick?"quick":"exact",first,cfg.max_side,cfg.speed,
           CCD6_PROBE_WARM,CCD6_PROBE_MEASURE,report);
    fflush(stdout);
    LARGE_INTEGER start;
    ScoutCsvBatch summary;
    if (!QueryPerformanceCounter(&start) || !scout_csv_begin(report,summary_header,&summary)) {
        free(report);
        return 1;
    }
    ccd6_quiet_trials(1);
    Ccd6Session *session=session_open(cfg.max_side);
    Sweep sweep={.cfg=&cfg,.session=session,.summary=&summary,.sweep_id=start.QuadPart,.io_ok=1};
    int status=session?search_sizes(&sweep):1;
    if (!scout_csv_finish(&summary,report,sweep.io_ok)) status=1;
    printf("SCOUT_DIAGNOSTICS SEARCH_STOP=%s COMPLETED_TRIALS=%u SIDES_STARTED=%u "
           "BEST_TESTED_CPU_SIDE=%u BEST_TESTED_GPU_SIDE=%u ",
           status==3?"window_closed":status?"error":"complete",sweep.completed_trials,
           sweep.visited,sweep.best_cpu,sweep.best_gpu);
    if(sweep.best_cpu_seconds>0.)
        printf("BEST_CPU_SIDE_AVG_FPS=%.6f BEST_CPU_SIDE_PRESENTS=%u/%u ",
               sweep.best_cpu_frames/sweep.best_cpu_seconds,sweep.best_cpu_presents,sweep.best_cpu_frames);
    else fputs("BEST_CPU_SIDE_AVG_FPS=NA ",stdout);
    printf("SCOUT_CSV=\"%s\"\n",report);
    fflush(stdout);
    ccd6_quiet_trials(0);
    if (!status && cfg.show && sweep.best_cpu) {
        printf("INTERACTIVE_VIEWER SIDE=%u GPU_COMPLETE_SIDE=%u\n",sweep.best_cpu,sweep.best_gpu);
        fflush(stdout);
        if (!session_run(session,sweep.best_cpu,cfg.speed,cfg.csv,0,0,NULL)) status=1;
    }
    session_close(session);
    free(report);
    return status;
}
