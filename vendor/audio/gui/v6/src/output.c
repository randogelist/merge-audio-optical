#include "output.h"

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <process.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { SLOTS=32, HEADERS=4, IMAGES_PER_HEADER=2,
       PREFILL=HEADERS*IMAGES_PER_HEADER+4 };
_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2 && ATOMIC_INT_LOCK_FREE == 2,
               "output requires lock-free 32- and 64-bit atomics");
_Static_assert(SOUND_RATE == 48000 && SOUND_BLOCK == SOUND_RATE/400, "unexpected DSP cadence");

typedef struct {
    unsigned epoch;
    int16_t data[3][64];
} Packet;

typedef struct {
    HWAVEOUT wave;
    HANDLE event;
    unsigned prepared;
    WAVEHDR headers[HEADERS];
    int16_t pcm[HEADERS][IMAGES_PER_HEADER*SOUND_BLOCK*2];
} Device;

/* A packet slot is written by the checker and released by the audio thread.
   Never reset the slot counters while a producer could own a slot. */
static Packet ring[SLOTS];
static _Alignas(64) _Atomic uint64_t write_at, read_at;
static _Atomic unsigned accepting;
static _Atomic uint64_t dropped;
static unsigned epoch_serial;
static SRWLOCK lock = SRWLOCK_INIT;
static OutputView view;
static SoundSettings settings;
static HANDLE worker, stopping;
static Device dev;

static void set_status(OutputState phase, const char *message)
{
    AcquireSRWLockExclusive(&lock);
    view.state=phase;
    snprintf(view.message,sizeof view.message,"%s",message);
    ReleaseSRWLockExclusive(&lock);
}

void output_init(void)
{
    sound_default(&settings);
    set_status(OUTPUT_OFF,"Sound off.");
}

void output_push(const int16_t coefficients[3][64])
{
    unsigned epoch=atomic_load_explicit(&accepting,memory_order_acquire);
    if(!epoch || !coefficients) return;
    uint64_t w=atomic_load_explicit(&write_at,memory_order_relaxed);
    uint64_t r=atomic_load_explicit(&read_at,memory_order_acquire);
    if(w-r>=SLOTS){
        uint64_t d=atomic_load_explicit(&dropped,memory_order_relaxed);
        if((unsigned)(d>>32)==epoch && (uint32_t)d!=UINT32_MAX)
            atomic_compare_exchange_strong_explicit(&dropped,&d,d+1,memory_order_relaxed,memory_order_relaxed);
        return;
    }
    Packet *p=&ring[w%SLOTS];
    p->epoch=epoch;
    memcpy(p->data,coefficients,sizeof p->data);
    atomic_store_explicit(&write_at,w+1,memory_order_release);
}

static int take(unsigned epoch,int16_t coefficients[3][64])
{
    uint64_t r=atomic_load_explicit(&read_at,memory_order_relaxed);
    uint64_t w=atomic_load_explicit(&write_at,memory_order_acquire);
    while(r!=w){
        Packet *p=&ring[r%SLOTS];
        int fresh=p->epoch==epoch;
        if(fresh) memcpy(coefficients,p->data,sizeof p->data);
        atomic_store_explicit(&read_at,++r,memory_order_release);
        if(fresh) return 1;
    }
    return 0;
}

void output_settings(const SoundSettings *update)
{
    if(!update) return;
    AcquireSRWLockExclusive(&lock);
    settings=*update;
    ReleaseSRWLockExclusive(&lock);
}

void output_snapshot(OutputView *out)
{
    if(!out) return;
    AcquireSRWLockShared(&lock);
    *out=view;
    ReleaseSRWLockShared(&lock);
    out->overruns=(uint32_t)atomic_load_explicit(&dropped,memory_order_relaxed);
}

static void mm_error(char msg[160],const char *where,MMRESULT error)
{
    WCHAR wide[128]={0};
    char description[256]={0};
    if(waveOutGetErrorTextW(error,wide,sizeof wide/sizeof wide[0])==MMSYSERR_NOERROR)
        WideCharToMultiByte(CP_UTF8,0,wide,-1,description,sizeof description,NULL,NULL);
    if(description[0]) snprintf(msg,160,"%s (%u): %.105s",where,(unsigned)error,description);
    else snprintf(msg,160,"%s (Windows audio error %u).",where,(unsigned)error);
}

/* The static headers, PCM storage and event remain valid until WinMM returns
   ownership. In particular, an unexpected driver cleanup failure cannot make
   a pending driver callback reference a dead worker's stack. */
static MMRESULT close_device(void)
{
    if(dev.wave){
        waveOutReset(dev.wave);
        for(unsigned i=0;i<dev.prepared;i++) {
            if(!(dev.headers[i].dwFlags & WHDR_PREPARED)) continue;
            MMRESULT e=waveOutUnprepareHeader(dev.wave,&dev.headers[i],sizeof(WAVEHDR));
            if(e==WAVERR_STILLPLAYING) {
                WaitForSingleObject(dev.event,30);
                waveOutReset(dev.wave);
                e=waveOutUnprepareHeader(dev.wave,&dev.headers[i],sizeof(WAVEHDR));
            }
            if(e!=MMSYSERR_NOERROR && e!=MMSYSERR_INVALHANDLE) return e;
        }
        MMRESULT e=waveOutClose(dev.wave);
        if(e!=MMSYSERR_NOERROR && e!=MMSYSERR_INVALHANDLE) return e;
        dev.wave=NULL;
    }
    if(dev.event) CloseHandle(dev.event);
    memset(&dev,0,sizeof dev);
    return MMSYSERR_NOERROR;
}

static int open_device(char msg[160])
{
    MMRESULT e=close_device();
    if(e!=MMSYSERR_NOERROR){ mm_error(msg,"Releasing previous output",e); return 0; }
    dev.event=CreateEventW(NULL,FALSE,FALSE,NULL);
    if(!dev.event){snprintf(msg,160,"Could not create the playback completion event."); return 0;}
    WAVEFORMATEX fmt={0};
    fmt.wFormatTag=WAVE_FORMAT_PCM; fmt.nChannels=2; fmt.nSamplesPerSec=SOUND_RATE;
    fmt.wBitsPerSample=16; fmt.nBlockAlign=4; fmt.nAvgBytesPerSec=SOUND_RATE*4;
    HWAVEOUT opened=NULL;
    e=waveOutOpen(&opened,WAVE_MAPPER,&fmt,(DWORD_PTR)dev.event,0,CALLBACK_EVENT);
    if(e!=MMSYSERR_NOERROR){ mm_error(msg,"Opening default stereo output",e); return 0; }
    dev.wave=opened;
    for(unsigned i=0;i<HEADERS;i++){
        WAVEHDR *h=&dev.headers[i];
        h->lpData=(LPSTR)dev.pcm[i];
        h->dwBufferLength=(DWORD)sizeof dev.pcm[i];
        e=waveOutPrepareHeader(dev.wave,h,sizeof *h);
        if(e!=MMSYSERR_NOERROR){ mm_error(msg,"Preparing playback buffer",e); return 0; }
        ++dev.prepared;
    }
    return 1;
}

static int submit(unsigned index,unsigned epoch,SoundState *dsp,char msg[160])
{
    SoundSettings current;
    AcquireSRWLockShared(&lock);
    current=settings;
    ReleaseSRWLockShared(&lock);
    unsigned fresh=0;
    for(unsigned b=0;b<IMAGES_PER_HEADER;b++){
        int16_t coefficients[3][64];
        int present=take(epoch,coefficients);
        sound_render(dsp,&current,present?coefficients:NULL,&dev.pcm[index][2*SOUND_BLOCK*b]);
        fresh+=(unsigned)present;
    }
    MMRESULT e=waveOutWrite(dev.wave,&dev.headers[index],sizeof(WAVEHDR));
    if(e!=MMSYSERR_NOERROR){mm_error(msg,"Queuing stereo audio",e);return 0;}
    AcquireSRWLockExclusive(&lock);
    view.frames+=fresh;
    view.underruns+=IMAGES_PER_HEADER-fresh;
    ReleaseSRWLockExclusive(&lock);
    return 1;
}

static unsigned __stdcall playback(void *arg)
{
    unsigned epoch=(unsigned)(uintptr_t)arg;
    char msg[160]={0};
    SoundState dsp;
    sound_reset(&dsp);
    if(!open_device(msg)) goto done;
    /* Four headers consume eight packets; hold another four (10 ms) against
       jitter between the generator and the independent device sample clock. */
    ULONGLONG until=GetTickCount64()+90;
    while(atomic_load_explicit(&write_at,memory_order_acquire)-
          atomic_load_explicit(&read_at,memory_order_relaxed)<PREFILL && GetTickCount64()<until)
        if(WaitForSingleObject(stopping,2)==WAIT_OBJECT_0) goto done;
    for(unsigned i=0;i<HEADERS;i++){
        if(WaitForSingleObject(stopping,0)==WAIT_OBJECT_0) goto done;
        if(!submit(i,epoch,&dsp,msg)) goto done;
    }
    AcquireSRWLockExclusive(&lock);
    if(view.state==OUTPUT_STARTING){
        view.state=OUTPUT_PLAYING;
        snprintf(view.message,sizeof view.message,"Default output, 48 kHz stereo.");
    }
    ReleaseSRWLockExclusive(&lock);
    HANDLE signals[2]={stopping,dev.event};
    unsigned next=0;
    for(;;){
        DWORD event=WaitForMultipleObjects(2,signals,FALSE,2000);
        if(event==WAIT_OBJECT_0) break;
        if(event!=WAIT_OBJECT_0+1 && event!=WAIT_TIMEOUT){
            snprintf(msg,sizeof msg,"The audio completion wait failed.");break;
        }
        if(event==WAIT_TIMEOUT && !(dev.headers[next].dwFlags&WHDR_DONE)){
            snprintf(msg,sizeof msg,"Default output stopped returning audio buffers.");break;
        }
        while(dev.headers[next].dwFlags&WHDR_DONE){
            if(WaitForSingleObject(stopping,0)==WAIT_OBJECT_0) goto done;
            if(!submit(next,epoch,&dsp,msg)) goto done;
            next=(next+1)%HEADERS;
        }
    }
done:
    atomic_store_explicit(&accepting,0,memory_order_release);
    MMRESULT cleanup=close_device();
    if(cleanup!=MMSYSERR_NOERROR && !msg[0]) mm_error(msg,"Closing playback",cleanup);
    set_status(msg[0]?OUTPUT_ERROR:OUTPUT_OFF,msg[0]?msg:"Sound off.");
    return 0;
}

int output_start(void)
{
    if(worker){
        if(WaitForSingleObject(worker,0)!=WAIT_OBJECT_0) return 0;
        CloseHandle(worker); worker=NULL;
    }
    if(!stopping) stopping=CreateEventW(NULL,TRUE,FALSE,NULL);
    if(!stopping || !ResetEvent(stopping)){
        set_status(OUTPUT_ERROR,"Could not create the audio stop event.");return 0;
    }
    if(!++epoch_serial) ++epoch_serial;
    /* New consumer is not running yet. A delayed old producer can publish
       at most one more packet; its old epoch is filtered by take(). */
    atomic_store_explicit(&read_at,atomic_load_explicit(&write_at,memory_order_acquire),memory_order_release);
    atomic_store_explicit(&dropped,(uint64_t)epoch_serial<<32,memory_order_relaxed);
    AcquireSRWLockExclusive(&lock);
    view=(OutputView){.state=OUTPUT_STARTING};
    snprintf(view.message,sizeof view.message,"Opening default stereo output.");
    ReleaseSRWLockExclusive(&lock);
    atomic_store_explicit(&accepting,epoch_serial,memory_order_release);
    worker=(HANDLE)_beginthreadex(NULL,0,playback,(void*)(uintptr_t)epoch_serial,0,NULL);
    if(!worker){
        atomic_store_explicit(&accepting,0,memory_order_release);
        set_status(OUTPUT_ERROR,"Could not start the playback thread.");return 0;
    }
    return 1;
}

void output_stop(void)
{
    atomic_store_explicit(&accepting,0,memory_order_release);
    AcquireSRWLockExclusive(&lock);
    if(view.state==OUTPUT_STARTING || view.state==OUTPUT_PLAYING){
        view.state=OUTPUT_STOPPING;
        snprintf(view.message,sizeof view.message,"Stopping audio.");
    }
    ReleaseSRWLockExclusive(&lock);
    if(stopping) SetEvent(stopping);
}

void output_close(void)
{
    output_stop();
    if(worker){WaitForSingleObject(worker,INFINITE); CloseHandle(worker);worker=NULL;}
    if(stopping){CloseHandle(stopping);stopping=NULL;}
    if(dev.wave || dev.event) close_device();
}

#else
/* The POSIX build exercises the eight-core engine and DSP offline. */
static OutputView view={.state=OUTPUT_OFF};
void output_init(void){view=(OutputView){.state=OUTPUT_OFF};}
int output_start(void){view=(OutputView){.state=OUTPUT_ERROR,.message="Playback requires Windows."};return 0;}
void output_stop(void){view=(OutputView){.state=OUTPUT_OFF};}
void output_close(void){output_stop();}
void output_settings(const SoundSettings *s){(void)s;}
void output_snapshot(OutputView *out){if(out) *out=view;}
void output_push(const int16_t coefficients[3][64]){(void)coefficients;}
#endif
