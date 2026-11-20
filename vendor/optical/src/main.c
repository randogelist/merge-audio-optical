#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <immintrin.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "adaptive.h"
#include "close_stats.h"
#include "engine.h"
#include "placement.h"
#include "presenter.h"
#include "probe.h"
#include "scout.h"
#include "spectrum.h"
#include "session.h"
#include "telemetry.h"
#include "window.h"
#include "views.h"

enum { TARGET_FPS=400, DEFAULT_SIDE=1080, LAST_PRESENT_RETRY_MS=250 };

typedef struct {
    unsigned revision,view_revision;
    uint64_t epoch;
    int playing,view;
    LoopSpec spec;
    unsigned steps,speed_units;
} Controls;

typedef struct {
    uint64_t serial,lap,valid,hash;
    unsigned revision,view_revision,phase_start,phase_end,speed_units,segment_count,microsteps,side;
    long long published;
    LoopSpec spec;
    double render_ms;
    int paced,view,held;
} Frame;

typedef struct {
    uint64_t publications,verified,presents,replaced_before_upload,replaced_before_present;
    uint64_t observer_redraws,observer_verified,observer_presented;
    uint64_t intervals,missed_slots,ready_late;
    long long interval_ticks,min_gap,max_gap;
    double work_ms;
    int over_budget;
} Counters;

struct Ccd6Session {
    KnobWindow window;
    FractalPresenter *presenter;
    unsigned capacity_side;
    long long hz;
};

typedef struct {
    CRITICAL_SECTION lock;
    HANDLE command,upload,gpu_ready;
    volatile LONG stop,error,current,current_view,cpu_done,drained;
    Controls controls;
    Spectrum requested_spectrum;
    uint64_t palette_redraws; /* written only by the GPU worker */
    Frame latest,pending,shown;
    Counters stats;
    CloseStats close_stats;
    /* The producer, mailbox and consumer each own a different buffer.
       Their exchange under the lock does not copy pixel data. */
    unsigned char *mail_pixels;
    unsigned char *pixels[3];
    size_t frame_bytes;
    unsigned side,computing;
    long long hz,period;
    uint64_t frame_limit;
    Ccd6Session *session;
    Telemetry *log;
    Probe *probe;
} App;

static LONG atomic_read(volatile LONG *p){ return InterlockedCompareExchange(p,0,0); }

static long long now(void)
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}

static double ms(const App *a,long long ticks){return 1000.0*(double)ticks/(double)a->hz;}

static void stop_app(App *a)
{
    InterlockedExchange(&a->stop,1);
    SetEvent(a->command);
    SetEvent(a->upload);
    SetEvent(a->gpu_ready);
}

static void fail(App *a,const char *reason)
{
    if (!InterlockedExchange(&a->error,1)) fprintf(stderr,"FAILED=%s\n",reason);
    stop_app(a);
}

static int stopping(void *raw){App *a=raw;return atomic_read(&a->stop)!=0;}
typedef struct {App *app;unsigned revision;} RevisionCheck;
static int superseded(void *raw)
{
    RevisionCheck *s=raw;
    return stopping(s->app) || (unsigned)atomic_read(&s->app->current)!=s->revision;
}

static uint64_t hash_pixels(const unsigned char *p,size_t bytes)
{
    uint64_t hash=UINT64_C(14695981039346656037);
    for(size_t j=0;j<bytes;++j)hash=(hash^p[j])*UINT64_C(1099511628211);
    return hash;
}

static void wait_deadline(const App *a,RevisionCheck *check,long long deadline)
{
    long long left;
    while((left=deadline-now())>0 && !superseded(check)) {
        if (left>a->hz/1600) Sleep(0);
        else _mm_pause();
    }
}

static TelemetryEvent record(enum TelemetryKind kind,const Frame *f,long long at)
{
    TelemetryEvent e={0};
    e.kind=kind;e.serial=f->serial;e.revision=f->revision;e.lap=f->lap;
    e.phase_start=f->phase_start;e.phase_end=f->phase_end;e.speed_units=f->speed_units;
    e.segment_count=f->segment_count;e.edge=f->phase_end/LOOP_PHASE_PER_EDGE;
    e.at_qpc=at;e.hash=f->hash;e.valid=f->valid;e.side=f->side;e.microsteps=f->microsteps;
    e.spec=f->spec;e.paced=f->paced;e.render_ms=f->render_ms;
    e.view=f->view;e.held=f->held;
    return e;
}

static void replace_image(unsigned char **left,unsigned char **right)
{
    unsigned char *tmp=*left;
    *left=*right;
    *right=tmp;
}

static int submit(App *a,const TelemetryEvent *event)
{
    if(a->probe)probe_record(a->probe,event);
    return telemetry_submit(a->log,event);
}

static int allocate_frames(App *a)
{
    size_t side=a->side;
    if(!side || side>SIZE_MAX/side/4u)return 0;
    a->frame_bytes=side*side*4u;
    for(unsigned i=0;i<3;++i){
        a->pixels[i]=malloc(a->frame_bytes);
        if(!a->pixels[i])return 0;
    }
    a->mail_pixels=a->pixels[1];
    return 1;
}

static DWORD WINAPI render_thread(void *context)
{
    App *a=context;
    if(!set_pin(CCD6_PUBLISHER_LP)){fail(a,"publisher affinity");return 1;}
    unsigned side=a->side;
    SetEngine *engine=engine_open(side);
    if(!engine){
        if(!stopping(a))fail(a,"six-chain engine setup");
        return 1;
    }
    if(WaitForSingleObject(a->gpu_ready,INFINITE)!=WAIT_OBJECT_0) fail(a,"GPU ready event");

    Frame previous={0};
    uint64_t previous_epoch=0,image_serial=0;
    unsigned last_view_revision=0;
    unsigned char *image=a->pixels[0];
    const size_t bytes=a->frame_bytes;
    AdaptiveQuality quality;
    adaptive_reset(&quality);
    while(!stopping(a)) {
        EnterCriticalSection(&a->lock);
        Controls c=a->controls;
        int seed=c.revision!=previous.revision;
        /* An observation has priority over a queued step. Only evolution
           consumes the step and updates the carried phase. */
        int observe=!seed && last_view_revision!=c.view_revision;
        int run=seed || observe || c.playing || c.steps;
        if (run) {
            if (!seed && !observe && !c.playing) --a->controls.steps;
            a->computing=c.revision;
        }
        LeaveCriticalSection(&a->lock);
        if (!run) {
            if(WaitForSingleObject(a->command,INFINITE)!=WAIT_OBJECT_0)fail(a,"transport event");
            continue;
        }
        if(seed)adaptive_reset(&quality);
        Frame f={0};
        f.revision=c.revision;f.spec=c.spec;f.paced=c.playing && !observe;f.side=side;
        f.view=c.view;f.view_revision=c.view_revision;f.held=observe;
        f.speed_units=c.speed_units;
        f.lap=1;
        unsigned advance=seed || observe?0:c.speed_units;
        if(observe) {
            f.phase_start=f.phase_end=previous.phase_end;
            f.lap=previous.lap;
        } else if(!seed){
            f.phase_start=previous.phase_end%LOOP_PHASE_PER_LAP;
            unsigned end=f.phase_start+advance;
            f.phase_end=end>LOOP_PHASE_PER_LAP?end-LOOP_PHASE_PER_LAP:end;
            f.lap=previous.lap+(previous.phase_end==LOOP_PHASE_PER_LAP || end>LOOP_PHASE_PER_LAP);
            f.segment_count=(advance+LOOP_PHASE_PER_EDGE-1)/LOOP_PHASE_PER_EDGE;
        }
        f.serial=image_serial+1;f.microsteps=observe?0:(seed || a->probe)?1:quality.microsteps;
        RevisionCheck check={a,c.revision};
        long long start=now();
        engine_set_view(engine,c.view);
        int ok=observe?engine_reobserve(engine,image,bytes,superseded,&check,&f.valid):
                       engine_advance(engine,c.revision,c.spec,f.phase_start,advance,f.microsteps,
                              image,bytes,superseded,&check,&f.valid);
        long long rendered=now();
        if(ok<0){fail(a,"orbit or tangent update");break;}
        if(!ok || superseded(&check))continue;
        f.render_ms=ms(a,rendered-start);
        f.hash=hash_pixels(image,bytes);
        const long long ready=now();
        int comparable=f.paced && previous.paced && !seed && c.epoch==previous_epoch;
        /* Exclude edits/resumes from steady-cadence statistics, while still
           honoring the cap on any playing publication following an image. */
        const long long deadline=previous.published+a->period;
        if(f.paced && previous.serial)wait_deadline(a,&check,deadline);
        /* Include post-wait lock acquisition and handoff in the work estimate.
           Pacing sleep/spin itself is excluded. */
        const long long after_wait=now();
        EnterCriticalSection(&a->lock);
        if(stopping(a) || a->controls.revision!=c.revision ||
           (observe && c.view_revision!=a->controls.view_revision)) {
            LeaveCriticalSection(&a->lock);
            continue;
        }
        comparable=comparable && a->controls.epoch==c.epoch;
        if(a->pending.serial)++a->stats.replaced_before_upload;
        replace_image(&a->mail_pixels,&image);
        f.published=now();
        const long long gap=comparable?f.published-previous.published:0;
        uint64_t missed=comparable?(uint64_t)(gap/a->period-1):0;
        int late=comparable && ready>deadline;
        double work=ms(a,(ready-start)+(f.published-after_wait));
        if(!a->probe && !seed && !observe && c.playing && a->controls.epoch==c.epoch)
            adaptive_observe(&quality,work,late || missed!=0);
        a->pending=f;a->latest=f;a->computing=0;
        if(observe)++a->stats.observer_redraws;
        else ++a->stats.publications;
        uint64_t published=a->stats.publications;
        a->stats.work_ms=work;
        a->stats.over_budget=!seed && !observe && (late || missed || work>=2.5);
        if(comparable) {
            Counters *t=&a->stats;
            ++t->intervals;t->interval_ticks+=gap;
            if(!t->min_gap || gap<t->min_gap)t->min_gap=gap;
            if(gap>t->max_gap)t->max_gap=gap;
            t->missed_slots+=missed;t->ready_late+=(unsigned)late;
        }
        LeaveCriticalSection(&a->lock);
        SetEvent(a->upload);
        TelemetryEvent e=record(TELEMETRY_CPU,&f,f.published);
        e.work_ms=work;e.gap_ms=ms(a,gap);e.missed_slots=missed;e.ready_late=late;
        if(comparable)
            close_stats_interval(&a->close_stats,gap,a->hz,ready-previous.published,work,late);
        if(!submit(a,&e)){fail(a,"CPU timing log");break;}
        image_serial=f.serial;
        last_view_revision=c.view_revision;
        if(!observe){previous=f;previous_epoch=c.epoch;}
        if(a->frame_limit && published>=a->frame_limit)break;
        if(a->probe && probe_failed_prefix(a->probe,a->hz))break;
    }
    InterlockedExchange(&a->cpu_done,1);
    SetEvent(a->upload);
    engine_close(engine);
    return 0;
}

static DWORD WINAPI gpu_thread(void *context)
{
    App *a=context;
    if(!set_pin(CCD6_GPU_LP)){fail(a,"GPU affinity");return 1;}
    if(stopping(a))return 0;
    unsigned side=a->side;
    Ccd6Session *session=a->session;
    if(!session->presenter){
        int capacity=(int)session->capacity_side;
        session->presenter=presenter_open(session->window.canvas,capacity,capacity);
    }
    FractalPresenter *gpu=session->presenter;
    if(!gpu || !presenter_set_side(gpu,(int)side,(int)side)){
        fail(a,"GPU viewer setup");return 1;
    }
    SetEvent(a->gpu_ready);
    unsigned char *image=a->pixels[2];
    const size_t bytes=a->frame_bytes;
    Frame resident={0};
    int needs_first_present=0;
    Spectrum displayed_spectrum=spectrum_default();
    Spectrum installed_spectrum=spectrum_default();
    presenter_set_spectrum(gpu,installed_spectrum);
    long long drain_start=0;
    while(!stopping(a)) {
        Frame next={0};
        EnterCriticalSection(&a->lock);
        const Spectrum requested=a->requested_spectrum;
        if(a->pending.serial) {
            if(a->pending.revision==a->controls.revision &&
               a->pending.view_revision==a->controls.view_revision){
                next=a->pending;
                replace_image(&a->mail_pixels,&image);
            } else ++a->stats.replaced_before_upload;
            a->pending.serial=0;
        }
        LeaveCriticalSection(&a->lock);
        if(next.serial) {
            uint64_t hash=0;
            if(!presenter_upload(gpu,image,bytes,&hash) || hash!=next.hash) {
                fail(a,"GPU readback verification");break;
            }
            long long verified=now();
            EnterCriticalSection(&a->lock);
            if(needs_first_present)++a->stats.replaced_before_present;
            if(next.held)++a->stats.observer_verified;
            else ++a->stats.verified;
            LeaveCriticalSection(&a->lock);
            resident=next;
            needs_first_present=1;
            TelemetryEvent e=record(TELEMETRY_GPU_VERIFIED,&resident,verified);
            if(!submit(a,&e)){fail(a,"GPU verification log");break;}
        }
        /* The upload stays resident after presentation. A palette edit can
           redraw the same serial without asking the CPU to evolve it again. */
        if(resident.serial && resident.revision!=(unsigned)atomic_read(&a->current)) {
            if(needs_first_present) {
                EnterCriticalSection(&a->lock);
                ++a->stats.replaced_before_present;
                LeaveCriticalSection(&a->lock);
            }
            resident.serial=0;
            needs_first_present=0;
        }
        int retry_draw=0;
        /* A view-only edit can come back to this same texture while paused.
           Keep the resource available until another upload replaces it. */
        const int view_matches=resident.view==(int)atomic_read(&a->current_view);
        if(resident.serial && view_matches &&
           (needs_first_present || !spectrum_equal(requested,displayed_spectrum))) {
            if(!spectrum_equal(installed_spectrum,requested)) {
                presenter_set_spectrum(gpu,requested);
                installed_spectrum=requested;
            }
            long long accepted=0;
            int r=presenter_draw(gpu,&accepted);
            if(r<0){fail(a,"GPU present");break;}
            retry_draw=!r;
            if(r) {
                displayed_spectrum=requested;
                if(needs_first_present) {
                    EnterCriticalSection(&a->lock);
                    if(resident.held)++a->stats.observer_presented;
                    else ++a->stats.presents;
                    a->shown=resident;
                    LeaveCriticalSection(&a->lock);
                    TelemetryEvent e=record(TELEMETRY_GPU_PRESENT,&resident,accepted);
                    if(!submit(a,&e)){fail(a,"GPU present log");break;}
                    needs_first_present=0;
                } else {
                    ++a->palette_redraws;
                }
            }
        }
        if(atomic_read(&a->cpu_done)) {
            if(!drain_start)drain_start=now();
            EnterCriticalSection(&a->lock);
            int pending=a->pending.serial!=0;
            LeaveCriticalSection(&a->lock);
            if(!pending && (!needs_first_present || !view_matches || ms(a,now()-drain_start)>=LAST_PRESENT_RETRY_MS)){
                if(needs_first_present) {
                    EnterCriticalSection(&a->lock);
                    ++a->stats.replaced_before_present;
                    LeaveCriticalSection(&a->lock);
                }
                InterlockedExchange(&a->drained,1);
                stop_app(a);break;
            }
            if(pending)continue;
        }
        if(WaitForSingleObject(a->upload,retry_draw?1:INFINITE)==WAIT_FAILED) {
            fail(a,"GPU mailbox event");break;
        }
    }
    return 0;
}

static int positive_count(const char *text,uint64_t *out)
{
    if(!text || !*text) return 0;
    for(const char *p=text;*p;++p) if(*p<'0'||*p>'9')return 0;
    errno=0;
    char *end;
    unsigned long long v=strtoull(text,&end,10);
    if(errno || *end || !v)return 0;
    *out=(uint64_t)v;
    return 1;
}

typedef struct {
    const char *csv,*probe_path;
    int ramp,view;
    unsigned side,speed_units;
    uint64_t limit;
} Settings;

static int options(int argc,char **argv,Settings *s)
{
    for(int i=1;i<argc;){
        const char *flag=argv[i++];
        if(!strcmp(flag,"--ramp")){
            s->ramp=1;
            continue;
        }
        if(i==argc)return 0;
        const char *value=argv[i++];
        if(!strcmp(flag,"--csv")){
            if(!*value)return 0;
            s->csv=value;
        }else if(!strcmp(flag,"--view")){
            int view=VIEW_QFT;
            while(view<VIEW_COUNT && strcmp(view_label(view),value)!=0) ++view;
            if(view==VIEW_COUNT)return 0;
            s->view=view;
        }else if(!strcmp(flag,"--frames")){
            if(!positive_count(value,&s->limit))return 0;
        }else if(!strcmp(flag,"--side")){
            uint64_t n;
            if(!positive_count(value,&n) || n>UINT_MAX || !engine_side_supported((unsigned)n))return 0;
            s->side=(unsigned)n;
        }else if(!strcmp(flag,"--speed-units")){
            uint64_t n;
            if(!positive_count(value,&n) || n>256 || (n&(n-1)))return 0;
            s->speed_units=(unsigned)n;
        }else if(!strcmp(flag,"--probe")){
            if(!*value)return 0;
            s->probe_path=value;
        }else return 0;
    }
    if(s->ramp && (s->side || s->probe_path))return 0;
    if(s->probe_path) {
        if(!s->side || (s->limit && s->limit!=CCD6_PROBE_FRAMES) ||
           !_stricmp(s->probe_path,s->csv))return 0;
        if(s->view>=0 && s->view!=VIEW_QFT)return 0; /* Scout and probe use the original QFT baseline. */
        s->limit=CCD6_PROBE_FRAMES;
        s->view=VIEW_QFT;
    }else if(s->view<0){
        s->view=VIEW_MF08;
    }
    if(!s->side)s->side=DEFAULT_SIDE;
    return 1;
}

static void send_controls(App *a,KnobWindow *w)
{
    EnterCriticalSection(&a->lock);
    Controls *c=&a->controls;
    int palette_changed=!spectrum_equal(a->requested_spectrum,w->spectrum);
    a->requested_spectrum=w->spectrum;
    int changed=c->revision!=w->revision || c->playing!=w->playing;
    int view_changed=c->view!=w->view;
    if(view_changed){
        if(!changed)++c->epoch;
        ++c->view_revision;
        c->view=w->view;
        InterlockedExchange(&a->current_view,(LONG)c->view);
    }
    if(changed){
        ++c->epoch;
        c->steps=0;
    }
    c->revision=w->revision;c->spec=w->spec;c->playing=w->playing;
    c->speed_units=w->speed_units;
    InterlockedExchange(&a->current,(LONG)w->revision);
    unsigned extra=w->step_requests;
    w->step_requests=0;
    if(extra>UINT_MAX-c->steps)c->steps=UINT_MAX;
    else c->steps+=extra;
    LeaveCriticalSection(&a->lock);
    if(changed || view_changed || extra)SetEvent(a->command);
    if(palette_changed || view_changed)SetEvent(a->upload);
}

static void usage(void)
{
    puts("QFT512_CCD6_SixViews.exe [--view qft|mf08|gr|ph07|halley|berry] [--csv FILE] [--frames N] [--side N] [--speed-units N]\n"
         "QFT512_CCD6_SixViews.exe --side N --probe RESULT [--csv FILE] [--speed-units N]\n"
         "QFT512_CCD6_SixViews.exe --scout [options]\n"
         "QFT512_CCD6_SixViews.exe --ramp [--csv FILE] [--frames FINAL_COUNT] [--speed-units N]\n"
         "Interactive defaults: MF08 view, side 1080, speed 64 (1x). Esc closes the window.\n"
         "Scout and probe measure the QFT baseline.\n"
         "Ramp: 120 publications at 540, then 120 at 720, then interactive 1080.\n"
         "Choose a multiple of 6 in 6..2160. Choose a power-of-two speed in 1..256.\n"
         "A probe uses one kick per segment: 1 seed, 8 warmup, then up to 64 measured frames.\n"
         "A measured CPU failure can end the probe early.");
}

Ccd6Session *session_open(unsigned capacity_side)
{
    LARGE_INTEGER freq;
    if(!engine_side_supported(capacity_side) || !set_bind_process() || !set_pin(CCD6_GUI_LP) ||
       !QueryPerformanceFrequency(&freq) || freq.QuadPart<=0)return NULL;
    Ccd6Session *session=calloc(1,sizeof(*session));
    if(!session)return NULL;
    session->hz=freq.QuadPart;session->capacity_side=capacity_side;
    if(!knob_open(&session->window)){free(session);return NULL;}
    session->window.view=VIEW_QFT;
    return session;
}

void session_progress(Ccd6Session *session,unsigned side,unsigned trial,unsigned best,
                      unsigned visited,unsigned domain,int exact)
{
    knob_scout_progress(&session->window,side,trial,best,visited,domain,exact);
}

static void print_close_summary(const App *a,const char *mode,const char *reason,long long run_id,
                                int csv_complete,double wall_seconds,const char *csv)
{
    const Counters *s=&a->stats;
    const unsigned side=a->side;
    printf("PERF_SUMMARY_BEGIN MODE=%s STOP=%s RUN_ID=",mode,reason);
    if(run_id>=0)printf("%lld",run_id);else fputs("NA",stdout);
    printf(" SIDE=%u TARGET_FPS=%d\n",side,TARGET_FPS);
    printf("CPU_INTERVAL_SCOPE=%s CPU_PUBLISHED=%" PRIu64 " MISSED_TARGET_SLOTS=%" PRIu64
           " WALL_SECONDS=%.6f\n",strcmp(mode,"interactive")?"paced_pairs_including_warmup":
           "uninterrupted_play_pairs",s->publications,s->missed_slots,wall_seconds);
    printf("OBSERVER_REDRAWS=%" PRIu64 " OBSERVER_GPU_VERIFIED=%" PRIu64
           " OBSERVER_PRESENTS_ACCEPTED=%" PRIu64 " LAST_RASTER_VIEW=%s\n",s->observer_redraws,
           s->observer_verified,s->observer_presented,a->latest.serial?view_label(a->latest.view):"none");
    close_stats_print(stdout,&a->close_stats,a->hz);
    presenter_print_stats(s->publications,s->verified,s->presents,wall_seconds);
    const Spectrum palette=a->session->window.spectrum;
    printf("COLOR_MAPPING=\"%s\" SPECTRUM_HUE_DEG=%d SATURATION_PCT=%d EXPOSURE_EV=%.1f CONTRAST_PCT=%d "
           "PALETTE_REDRAWS=%" PRIu64 "\n",palette_label(palette.mapping),palette.hue_degrees,palette.saturation_pct,
           palette.exposure_tenths/10.,palette.contrast_pct,a->palette_redraws);
    RECT client;
    if(GetClientRect(a->session->window.canvas,&client)){
        unsigned width=(unsigned)(client.right-client.left),height=(unsigned)(client.bottom-client.top);
        printf("PERF_VIEW MODE=windowed STATE=%ux%u CANVAS_PX=%ux%u VISIBLE_STATE_PX=%ux%u "
               "PIXELS_PER_STATE_CELL=1x1\n",side,side,width,height,width<side?width:side,
               height<side?height:side);
    }
    if(a->latest.serial){
        const Frame *f=&a->latest;
        printf("PERF_CONTEXT LAST_SPEED_UNITS=%u LAST_MICROSTEPS=%u LAST_REVISION=%u "
               "LAST_ANGLE_DEG=%d LAST_RADIUS=%.2f LAST_START_RE=%.2f LAST_START_IM=%.2f\n",
               f->speed_units,f->microsteps,f->revision,f->spec.angle_deg,f->spec.radius100/100.,
               f->spec.start_re100/100.,f->spec.start_im100/100.);
    }else puts("PERF_CONTEXT LAST_FRAME=NA");
    printf("CSV_COMPLETE=%s TIMING_CSV=\"%s\"\nPERF_SUMMARY_END\n",
           csv_complete?"yes":"no",csv);
    fflush(stdout);
}

static int run_trial(Ccd6Session *session,unsigned side,unsigned speed,const char *csv,
                     int benchmark,uint64_t limit,Ccd6Trial *out,const char *probe_path)
{
    if(!session || !engine_side_supported(side) || side>session->capacity_side ||
       !speed || speed>256 || (speed&(speed-1)) || !csv || !*csv ||
       (benchmark && !out && !probe_path))return 0;
    KnobWindow *w=&session->window;
    const char *mode=benchmark?(probe_path?"probe":"scout_trial"):"interactive";
    knob_pump(w);
    if(w->quit){
        const App empty={.hz=session->hz,.side=side,.session=session};
        print_close_summary(&empty,mode,"window_closed",-1,0,0.,csv);
        return -1;
    }
    ccd6_quiet_trials(benchmark);
    knob_begin_run(w,side,speed,benchmark);
    App *a=calloc(1,sizeof(*a));
    if(!a)return 0;
    InitializeCriticalSection(&a->lock);
    a->session=session;
    a->hz=session->hz;a->period=(a->hz+TARGET_FPS-1)/TARGET_FPS;
    a->frame_limit=benchmark?CCD6_PROBE_FRAMES:limit;a->side=side;
    a->command=CreateEventW(NULL,FALSE,FALSE,NULL);
    a->upload=CreateEventW(NULL,FALSE,FALSE,NULL);
    a->gpu_ready=CreateEventW(NULL,TRUE,FALSE,NULL);
    int result=0;
    if(!allocate_frames(a)){fprintf(stderr,"FAILED=frame buffers side=%u\n",a->side);goto done;}
    if(!a->command || !a->upload || !a->gpu_ready)goto done;
    if(benchmark){
        a->probe=probe_open(a->side,speed);
        if(!a->probe){fprintf(stderr,"FAILED=probe setup\n");goto done;}
    }
    const long long run_id=now();
    a->log=telemetry_open(csv,run_id,a->hz);
    if(!a->log){fprintf(stderr,"FAILED=timing log initialization\n");goto done;}
    send_controls(a,w);
    if(benchmark && probe_path)puts("PROBE_VIEW=qft");
    if(!benchmark)printf("PROFILE=QFT512_CCD6_SixViews TARGET_CPU_FPS=400 PERIOD_MS=2.500 "
           "LOOPS=1 OPERATOR_WORKERS=6 PUBLISHER_LP=28 GPU_LP=30 GUI_LP=31 "
           "GPU_MAILBOX=latest_verified ORBIT_STATE=carried PHASE_UNITS_PER_EDGE=%u "
           "PHASE_UNITS_PER_LAP=%u SIDE=%u START_SPEED_UNITS=%u START_VIEW=%s CSV=%s\n",
           LOOP_PHASE_PER_EDGE,LOOP_PHASE_PER_LAP,a->side,speed,view_label(w->view),csv);
    const long long workers_start=now();
    HANDLE cpu=CreateThread(NULL,0,render_thread,a,0,NULL);
    HANDLE gpu=CreateThread(NULL,0,gpu_thread,a,0,NULL);
    if(!cpu || !gpu)fail(a,"start workers");
    double cpu_rate=-1,gpu_rate=-1;
    long long last_refresh=0,rate_start=0;
    uint64_t baseline_cpu=0,baseline_gpu=0;
    while(!w->quit && !stopping(a)) {
        knob_pump(w);
        if(w->quit)break;
        send_controls(a,w);
        long long t=now();
        if(!last_refresh || t-last_refresh>=a->hz/20) {
            last_refresh=t;
            EnterCriticalSection(&a->lock);
            Frame shown=a->shown,latest=a->latest;
            unsigned side=a->side,computing=a->computing;
            Counters stats=a->stats;
            LeaveCriticalSection(&a->lock);
            if(!rate_start && stats.publications) {
                rate_start=t;baseline_cpu=stats.publications;baseline_gpu=stats.presents;
            }else if(rate_start && t-rate_start>=a->hz) {
                double seconds=(double)(t-rate_start)/(double)a->hz;
                cpu_rate=(double)(stats.publications-baseline_cpu)/seconds;
                gpu_rate=(double)(stats.presents-baseline_gpu)/seconds;
                if(!benchmark)printf("FRESH_CPU_FPS=%.3f GPU_PRESENTS_PER_S=%.3f GRID=%u SUBSTEPS=%u "
                       "APPLIED_SPEED_UNITS=%u SPEED_X=%.6f LAP=%" PRIu64 " PHASE_END=%u "
                       "WORK_MS=%.4f MISSED_SLOTS=%" PRIu64 " READY_LATE=%" PRIu64 "\n",
                       cpu_rate,gpu_rate,side,latest.microsteps,latest.speed_units,
                       (double)latest.speed_units/LOOP_PHASE_PER_EDGE,latest.lap,latest.phase_end,
                       stats.work_ms,stats.missed_slots,stats.ready_late);
                fflush(stdout);
                rate_start=t;baseline_cpu=stats.publications;baseline_gpu=stats.presents;
            }
            wchar_t stage[120];
            int current_view=shown.revision && shown.revision==w->revision && shown.view==w->view;
            if(current_view){
                LoopCoord pos=loop_phase_position(shown.spec,shown.phase_end);
                swprintf(stage,120,L"Lap %llu  \u00b7  Edge %g/%u  \u00b7  %g\u00d7\n\u03c4 = %.3f %+.3fi",
                         (unsigned long long)shown.lap,(double)shown.phase_end/LOOP_PHASE_PER_EDGE,
                         (unsigned)LOOP_EDGES,(double)shown.speed_units/LOOP_PHASE_PER_EDGE,pos.re,pos.im);
            }else wcscpy(stage,L"Waiting for a verified presentation");
            knob_status(w,current_view?shown.revision:0,computing,shown.serial?shown.render_ms:-1,stage,shown.phase_end);
            knob_performance(w,side,latest.microsteps,cpu_rate,gpu_rate,
                             latest.serial?stats.work_ms:-1,stats.over_budget);
        }
        MsgWaitForMultipleObjects(0,NULL,FALSE,8,QS_ALLINPUT);
    }
    int cancelled=w->quit && !atomic_read(&a->drained);
    stop_app(a);
    /* A DXGI call can need the owner's message dispatch even during teardown. */
    while((cpu && WaitForSingleObject(cpu,0)==WAIT_TIMEOUT) ||
          (gpu && WaitForSingleObject(gpu,0)==WAIT_TIMEOUT)){
        knob_pump(w);
        MsgWaitForMultipleObjects(0,NULL,FALSE,8,QS_ALLINPUT);
    }
    const double worker_wall_seconds=(double)(now()-workers_start)/(double)a->hz;
    if(cpu)CloseHandle(cpu);
    if(gpu)CloseHandle(gpu);
    const int csv_complete=telemetry_close(a->log);
    if(!csv_complete)fail(a,"timing log drain");
    a->log=NULL;
    const Counters s=a->stats;
    double cadence=s.interval_ticks?(double)s.intervals*(double)a->hz/(double)s.interval_ticks:0;
    result=atomic_read(&a->error)?0:cancelled?-1:1;
    if(a->probe && result==1){
        if(!atomic_read(&a->drained) ||
           !(probe_path?probe_save(a->probe,probe_path,a->hz):probe_result(a->probe,a->hz,out))){
            fprintf(stderr,"FAILED=probe completion or result write\n");
            result=0;
        }else if(out)knob_scout_result(w,out->side,out->fps,out->frames,out->verified,out->presented);
    }
    if(!benchmark || result!=1 || probe_path) {
        const char *reason=result==0?"error":cancelled?"window_closed":
                           benchmark?"probe_complete":"frame_limit";
        if(!benchmark)printf("STOP=%s CPU_PUBLISHED=%" PRIu64 " PACED_INTERVALS=%" PRIu64 " CADENCE_FPS=%.6f "
           "MIN_GAP_MS=%.6f MAX_GAP_MS=%.6f MISSED_SLOTS=%" PRIu64 " READY_LATE=%" PRIu64 " "
           "GPU_VERIFIED=%" PRIu64 " PRESENTS_ACCEPTED=%" PRIu64 " REPLACED_BEFORE_UPLOAD=%" PRIu64 " "
           "UNPRESENTED_AFTER_VERIFY=%" PRIu64 " SOURCE_SIDE=%u "
           "LAST_SPEED_UNITS=%u LAST_SPEED_X=%.6f LAST_LAP=%" PRIu64 " LAST_PHASE=%u\n",
           reason,
           s.publications,s.intervals,cadence,
           ms(a,s.min_gap),ms(a,s.max_gap),s.missed_slots,s.ready_late,s.verified,s.presents,
           s.replaced_before_upload,s.replaced_before_present,a->side,a->latest.speed_units,
           (double)a->latest.speed_units/LOOP_PHASE_PER_EDGE,a->latest.lap,a->latest.phase_end);
        print_close_summary(a,mode,reason,run_id,csv_complete,worker_wall_seconds,csv);
    }
done:
    if(a->probe)probe_close(a->probe);
    if(a->command)CloseHandle(a->command);
    if(a->upload)CloseHandle(a->upload);
    if(a->gpu_ready)CloseHandle(a->gpu_ready);
    for(unsigned i=0;i<3;++i)free(a->pixels[i]);
    DeleteCriticalSection(&a->lock);
    free(a);
    return result;
}


int session_run(Ccd6Session *session,unsigned side,unsigned speed,const char *csv,
                int benchmark,uint64_t limit,Ccd6Trial *out)
{
    return run_trial(session,side,speed,csv,benchmark,limit,out,NULL);
}

static DWORD WINAPI close_gpu(void *context)
{
    Ccd6Session *session=context;
    presenter_close(session->presenter);
    return 0;
}

void session_close(Ccd6Session *session)
{
    if(!session)return;
    if(session->presenter){
        HANDLE worker=CreateThread(NULL,0,close_gpu,session,0,NULL);
        if(worker){
            while(WaitForSingleObject(worker,0)==WAIT_TIMEOUT){
                knob_pump(&session->window);
                MsgWaitForMultipleObjects(1,&worker,FALSE,8,QS_ALLINPUT);
            }
            CloseHandle(worker);
        }else presenter_close(session->presenter);
    }
    knob_close(&session->window);
    free(session);
}

/* Each lattice owns its own orbit histories. The window and presenter live
   for the entire run; CPU/GPU telemetry and output serials restart per size. */
static int run_ramp(Ccd6Session *session,const Settings *settings)
{
    const unsigned sides[]={540,720,1080};
    const size_t stages=sizeof(sides)/sizeof(sides[0]);
    for(size_t stage=0;stage<stages;++stage){
        const uint64_t limit=stage+1<stages?120:settings->limit;
        session->window.keep_ramp_controls=stage>0;
        const unsigned speed=stage?session->window.speed_units:settings->speed_units;
        printf("RAMP_STAGE=%zu/%zu SIDE=%u ORBIT=fresh_grid FRAME_LIMIT=",stage+1,stages,sides[stage]);
        if(limit)printf("%" PRIu64 "\n",limit);
        else puts("until_window_closed");
        fflush(stdout);
        int result=session_run(session,sides[stage],speed,settings->csv,0,limit,NULL);
        if(result!=1 || session->window.quit)return result==0?0:-1;
    }
    return 1;
}

int ccd6_entry(int argc,char **argv)
{
    Settings settings={.csv="QFT512_CCD6_SixViews_Timings.csv",.speed_units=LOOP_PHASE_PER_EDGE,.view=-1};
    if(argc>1 && !strcmp(argv[1],"--scout"))return ccd6_scout(argc,argv);
    if(argc==2 && !strcmp(argv[1],"--help")){usage();return 0;}
    if(!options(argc,argv,&settings)){usage();return 2;}
    Ccd6Session *session=session_open(settings.side);
    if(!session)return 1;
    session->window.view=settings.view;
    int rc=settings.ramp?run_ramp(session,&settings):
           run_trial(session,settings.side,settings.speed_units,settings.csv,
                     settings.probe_path!=NULL,settings.limit,NULL,settings.probe_path);
    session_close(session);
    if(!rc)return 1;
    return rc<0 && settings.probe_path?3:0;
}
