#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include "telemetry.h"
#include "views.h"
#include "placement.h"
#define CAP_SCOUT
#include "scout_csv.h"

enum { QUEUE_SIZE=4096, BATCH_SIZE=64, ROW_BYTES=768 };
#define CPU_COLUMNS "angle_deg,radius,start_re,start_im,time_re,time_im,side,operator_steps," \
    "valid_pixels,bgra_fnv1a64,paced,budget_ms,work_ms,render_ms,slack_ms,gap_ms,ready_late,missed_slots," \
    "phase_start,phase_end,speed_units,speed_multiplier,segment_count"
static const char csv_header[]="run_id,event,serial,revision,lap,edge,qpc,qpc_hz,run_ms,view,held," CPU_COLUMNS;

struct Telemetry {
    CRITICAL_SECTION lock;
    HANDLE wake,thread;
    ScoutCsvBatch batch;
    const char *path;
    char gpu_empty_payload[sizeof(CPU_COLUMNS)+2];
    long long run_id,hz;
    TelemetryEvent queue[QUEUE_SIZE];
    unsigned head,count;
    int stop,overflow,io_failed,io_errno;
    uint64_t submitted,written;
};

static int encode_row(char *buf,size_t capacity,Telemetry *log,const TelemetryEvent *e)
{
    const char *kind=e->kind==TELEMETRY_CPU?(e->held?"cpu_view":"cpu_pub"):
                     e->kind==TELEMETRY_GPU_VERIFIED?"gpu_verified":"gpu_present";
    int n=snprintf(buf,capacity,
        "%lld,%s,%" PRIu64 ",%u,%" PRIu64 ",%u,%lld,%lld,%.6f,%s,%d,",
        log->run_id,kind,e->serial,e->revision,e->lap,e->edge,e->at_qpc,log->hz,
        1000.0*(double)(e->at_qpc-log->run_id)/(double)log->hz,view_label(e->view),e->held);
    if (n<0 || (size_t)n>=capacity) return -1;
    int end;
    if (e->kind==TELEMETRY_CPU) {
        const LoopCoord t=loop_phase_position(e->spec,e->phase_end);
        end=snprintf(buf+n,capacity-(size_t)n,
            "%d,%.2f,%.2f,%.2f,%.17g,%.17g,%u,%u,%" PRIu64 ",%016" PRIx64
            ",%d,2.500000,%.6f,%.6f,%.6f,%.6f,%d,%" PRIu64 ",%u,%u,%u,%.8f,%u\r\n",
            e->spec.angle_deg,e->spec.radius100/100.0,e->spec.start_re100/100.0,
            e->spec.start_im100/100.0,t.re,t.im,e->side,e->microsteps,e->valid,e->hash,
            e->paced,e->work_ms,e->render_ms,2.5-e->work_ms,e->gap_ms,e->ready_late,e->missed_slots,
            e->phase_start,e->phase_end,e->speed_units,(double)e->speed_units/LOOP_PHASE_PER_EDGE,e->segment_count);
    } else {
        /* The serial joins graphics events to their CPU publication, including
           its image hash. Empty CPU-only measurements stay empty in the CSV. */
        end=snprintf(buf+n,capacity-(size_t)n,"%s",log->gpu_empty_payload);
    }
    return end<0 || (size_t)end>=capacity-(size_t)n ? -1 : n+end;
}

static DWORD WINAPI writer(void *context)
{
    Telemetry *log=context;
#ifdef _WIN32
    if (!set_pin(CCD6_CSV_LP)) {
        errno=EINVAL;
        goto failed;
    }
#endif
    TelemetryEvent events[BATCH_SIZE];
    char buffer[ROW_BYTES*BATCH_SIZE];
    for (;;) {
        EnterCriticalSection(&log->lock);
        const unsigned take=log->count>BATCH_SIZE?BATCH_SIZE:log->count;
        for (unsigned i=0;i<take;i++) events[i]=log->queue[(log->head+i)%QUEUE_SIZE];
        log->head=(log->head+take)%QUEUE_SIZE;
        log->count-=take;
        const int stop=log->stop;
        LeaveCriticalSection(&log->lock);
        if (!take) {
            if (stop) break;
            if (WaitForSingleObject(log->wake,INFINITE)!=WAIT_OBJECT_0) goto failed;
            continue;
        }
        size_t used=0;
        for (unsigned i=0;i<take;i++) {
            const int n=encode_row(buffer+used,sizeof(buffer)-used,log,&events[i]);
            if (n<0) goto failed;
            used+=(size_t)n;
        }
        if (fwrite(buffer,1,used,log->batch.file)!=used) goto failed;
        const ScoutCsvOffset committed=SCOUT_CSV_TELL(log->batch.file);
        if (committed<0) goto failed;
        log->batch.original=committed;
        log->written+=take;
    }
    return 0;
failed:
    log->io_errno=errno?errno:EIO;
    EnterCriticalSection(&log->lock);
    log->io_failed=1;
    LeaveCriticalSection(&log->lock);
    return 1;
}

Telemetry *telemetry_open(const char *path,long long run_id,long long hz)
{
    if (!path || !path[0] || hz<=0) return NULL;
    Telemetry *log=calloc(1,sizeof(*log));
    if (!log) return NULL;
    if (!scout_csv_begin(path,csv_header,&log->batch)) {free(log);return NULL;}
    log->path=path;log->run_id=run_id;log->hz=hz;
    /* An empty GPU payload has exactly the separators in the CPU payload. */
    size_t used=0;
    for (const char *c=CPU_COLUMNS;*c;c++)
        if (*c==',') log->gpu_empty_payload[used++]=',';
    memcpy(log->gpu_empty_payload+used,"\r\n",3);
    InitializeCriticalSection(&log->lock);
    log->wake=CreateEventW(NULL,FALSE,FALSE,NULL);
    if (log->wake) log->thread=CreateThread(NULL,0,writer,log,0,NULL);
    if (!log->thread) {
        if (log->wake) CloseHandle(log->wake);
        DeleteCriticalSection(&log->lock);
        scout_csv_finish(&log->batch,path,1);
        free(log);
        return NULL;
    }
    return log;
}

int telemetry_submit(Telemetry *log,const TelemetryEvent *e)
{
    if (!log || !e) return 0;
    EnterCriticalSection(&log->lock);
    log->submitted++;
    int wake=log->count==0;
    if (log->count==QUEUE_SIZE) log->overflow=1;
    const int ok=!log->stop && !log->io_failed && !log->overflow;
    if (ok) {
        log->queue[(log->head+log->count)%QUEUE_SIZE]=*e;
        ++log->count;
    }
    LeaveCriticalSection(&log->lock);
    if (ok && wake) SetEvent(log->wake);
    return ok;
}

int telemetry_close(Telemetry *log)
{
    if (!log) return 0;
    EnterCriticalSection(&log->lock);
    log->stop=1;
    LeaveCriticalSection(&log->lock);
    SetEvent(log->wake);
    WaitForSingleObject(log->thread,INFINITE);
    CloseHandle(log->thread);
    CloseHandle(log->wake);
    if (log->io_failed) errno=log->io_errno;
    int ok=scout_csv_finish(&log->batch,log->path,!log->io_failed);
    const uint64_t lost=log->submitted-log->written;
    if (lost || log->overflow || log->io_failed) ok=0;
    if (!ok || !ccd6_trials_quiet())
        printf("CSV_ROWS_WRITTEN=%" PRIu64 " CSV_RECORDS_LOST=%" PRIu64
               " CSV_OVERFLOW=%d CSV_COMPLETE=%s\n",log->written,lost,log->overflow,ok?"yes":"no");
    DeleteCriticalSection(&log->lock);
    free(log);
    return ok;
}
