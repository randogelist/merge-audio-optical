#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "audio_renderer.h"
#include "audio_output.h"

enum { QUEUE_SLOTS = 16, HEADERS = 4, BLOCKS_PER_HEADER = 2,
       CHANNELS = 2, FRAMES_PER_BLOCK = 120, RATE = 48000,
       SAMPLES_PER_BLOCK = CHANNELS * FRAMES_PER_BLOCK };
_Static_assert(RATE == SOUND_RATE && FRAMES_PER_BLOCK == SOUND_BLOCK,
               "the original audio profile defines the device cadence");

typedef struct {
    uint8_t gray[OA_GRID_PIXELS];
    long long accepted;
} Packet;

typedef struct {
    HWAVEOUT wave;
    HANDLE completed;
    unsigned prepared;
    WAVEHDR headers[HEADERS];
    int16_t pcm[HEADERS][BLOCKS_PER_HEADER * SAMPLES_PER_BLOCK];
} Device;

/* Device headers, buffers and callback event have process lifetime even if a
   faulty driver refuses cleanup. A callback never targets a worker stack. */
static Device device;
static struct {
    SRWLOCK lock;
    HANDLE worker, stop;
    volatile LONG error;
    int enabled, running;
    OAAudioControls controls;
    char message[160];
    Packet queue[QUEUE_SLOTS];
    unsigned read_at, count;
    uint64_t presented, consumed, dropped, held, queued, all_returned;
    long long hz, max_age;
} audio;

void oa_output_fault(const char *reason)
{
    if (!InterlockedExchange(&audio.error, 1)) {
        AcquireSRWLockExclusive(&audio.lock);
        snprintf(audio.message, sizeof audio.message, "%s", reason);
        ReleaseSRWLockExclusive(&audio.lock);
        fprintf(stderr, "OPTICAL_AUDIO_ERROR=%s\n", reason);
        fflush(stderr);
    }
}

static int mm_ok(MMRESULT result, const char *where)
{
    if (result == MMSYSERR_NOERROR) return 1;
    char description[160] = {0}, message[240];
    waveOutGetErrorTextA(result, description, (UINT)sizeof description);
    snprintf(message, sizeof message, "%s code=%u %s", where,
             (unsigned)result, description);
    oa_output_fault(message);
    return 0;
}

static int close_device(void)
{
    if (device.wave) {
        if (!mm_ok(waveOutReset(device.wave), "waveOutReset")) return 0;
        for (unsigned i = 0; i < device.prepared; ++i) {
            WAVEHDR *h = &device.headers[i];
            if (!(h->dwFlags & WHDR_PREPARED)) continue;
            MMRESULT result = waveOutUnprepareHeader(device.wave, h, sizeof *h);
            if (result == WAVERR_STILLPLAYING) {
                WaitForSingleObject(device.completed, 30);
                waveOutReset(device.wave);
                result = waveOutUnprepareHeader(device.wave, h, sizeof *h);
            }
            if (!mm_ok(result, "waveOutUnprepareHeader")) return 0;
        }
        if (!mm_ok(waveOutClose(device.wave), "waveOutClose")) return 0;
        device.wave = NULL;
    }
    if (device.completed) CloseHandle(device.completed);
    memset(&device, 0, sizeof device);
    return 1;
}

static int open_device(void)
{
    device.completed = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!device.completed) {
        oa_output_fault("audio completion event allocation");
        return 0;
    }
    WAVEFORMATEX format = {0};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = CHANNELS;
    format.nSamplesPerSec = RATE;
    format.wBitsPerSample = 16;
    format.nBlockAlign = CHANNELS * sizeof(int16_t);
    format.nAvgBytesPerSec = RATE * format.nBlockAlign;
    if (!mm_ok(waveOutOpen(&device.wave, WAVE_MAPPER, &format,
                           (DWORD_PTR)device.completed, 0, CALLBACK_EVENT),
               "waveOutOpen default output")) return 0;
    for (unsigned i = 0; i < HEADERS; ++i) {
        WAVEHDR *h = &device.headers[i];
        h->lpData = (LPSTR)device.pcm[i];
        h->dwBufferLength = (DWORD)sizeof device.pcm[i];
        if (!mm_ok(waveOutPrepareHeader(device.wave, h, sizeof *h),
                   "waveOutPrepareHeader")) return 0;
        ++device.prepared;
    }
    return 1;
}

static void take_or_hold(uint8_t gray[OA_GRID_PIXELS])
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    AcquireSRWLockExclusive(&audio.lock);
    if (audio.count) {
        const Packet *packet = &audio.queue[audio.read_at];
        memcpy(gray, packet->gray, OA_GRID_PIXELS);
        if (packet->accepted > 0 && now.QuadPart > packet->accepted) {
            long long age = now.QuadPart - packet->accepted;
            if (age > audio.max_age) audio.max_age = age;
        }
        audio.read_at = (audio.read_at + 1u) % QUEUE_SLOTS;
        --audio.count;
        ++audio.consumed;
    } else ++audio.held;
    ReleaseSRWLockExclusive(&audio.lock);
}

static int fill_header(unsigned index, OARenderer *renderer,
                        uint8_t held[OA_GRID_PIXELS])
{
    for (unsigned b = 0; b < BLOCKS_PER_HEADER; ++b) {
        OAAudioControls controls;
        oa_output_controls(&controls);
        take_or_hold(held);
        if (oa_renderer_render(renderer, &controls, held,
                               device.pcm[index] + b * SAMPLES_PER_BLOCK) != AA_OK) {
            oa_output_fault("Audio-Anchor rejected an adapter frame");
            return 0;
        }
    }
    if (!mm_ok(waveOutWrite(device.wave, &device.headers[index], sizeof(WAVEHDR)),
               "waveOutWrite")) return 0;
    AcquireSRWLockExclusive(&audio.lock);
    audio.queued += BLOCKS_PER_HEADER;
    ReleaseSRWLockExclusive(&audio.lock);
    return 1;
}

static DWORD WINAPI playback(void *unused)
{
    (void)unused;
    uint8_t held[OA_GRID_PIXELS] = {0};
    OARenderer *renderer = oa_renderer_create();
    if (!renderer) {
        oa_output_fault("Audio-Anchor renderer allocation");
        return 1;
    }
    if (!open_device()) goto done;

    /* Briefly collect four image slots. Device buffers then own twenty ms of
       PCM. Neither this wait nor synthesis ever runs on an optical worker. */
    ULONGLONG until = GetTickCount64() + 20;
    while (GetTickCount64() < until) {
        AcquireSRWLockShared(&audio.lock);
        unsigned ready = audio.count;
        ReleaseSRWLockShared(&audio.lock);
        if (ready >= 4) break;
        if (WaitForSingleObject(audio.stop, 1) == WAIT_OBJECT_0) goto done;
    }
    for (unsigned i = 0; i < HEADERS; ++i) {
        if (WaitForSingleObject(audio.stop, 0) == WAIT_OBJECT_0) goto done;
        if (!fill_header(i, renderer, held)) goto done;
    }
    AcquireSRWLockExclusive(&audio.lock);
    audio.running = 1;
    ReleaseSRWLockExclusive(&audio.lock);
    puts("AUDIO_STATE=PLAYING DEVICE=default RATE_HZ=48000 CHANNELS=2 PCM_BITS=16");
    fflush(stdout);
    HANDLE events[2] = {audio.stop, device.completed};
    unsigned next = 0;
    for (;;) {
        DWORD event = WaitForMultipleObjects(2, events, FALSE, 2000);
        if (event == WAIT_OBJECT_0) break;
        if (event != WAIT_OBJECT_0 + 1 && event != WAIT_TIMEOUT) {
            oa_output_fault("audio device wait failed");
            break;
        }
        if (event == WAIT_TIMEOUT && !(device.headers[next].dwFlags & WHDR_DONE)) {
            oa_output_fault("audio device stopped returning buffers");
            break;
        }
        unsigned returned = 0;
        for (unsigned i = 0; i < HEADERS; ++i)
            returned += (device.headers[i].dwFlags & WHDR_DONE) != 0;
        AcquireSRWLockExclusive(&audio.lock);
        audio.all_returned += returned == HEADERS;
        ReleaseSRWLockExclusive(&audio.lock);
        while (device.headers[next].dwFlags & WHDR_DONE) {
            if (WaitForSingleObject(audio.stop, 0) == WAIT_OBJECT_0) goto done;
            if (!fill_header(next, renderer, held)) goto done;
            next = (next + 1u) % HEADERS;
        }
    }
done:
    close_device();
    oa_renderer_destroy(renderer);
    AcquireSRWLockExclusive(&audio.lock);
    audio.running = 0;
    ReleaseSRWLockExclusive(&audio.lock);
    return (DWORD)(InterlockedCompareExchange(&audio.error, 0, 0) != 0);
}

void oa_output_begin(int enabled)
{
    memset(&audio, 0, sizeof audio);
    InitializeSRWLock(&audio.lock);
    oa_controls_default(&audio.controls);
    audio.enabled = enabled != 0;
    if (!audio.enabled) return;
    LARGE_INTEGER hz;
    if (!QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0) {
        oa_output_fault("audio clock unavailable");
        return;
    }
    audio.hz = hz.QuadPart;
    audio.stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!audio.stop) oa_output_fault("audio stop event allocation");
    puts("OPTICAL_AUDIO=ON SOURCE=accepted_observer_raster PRE_GPU_PALETTE=yes "
         "GRAY_GRID=8x8 AUDIO_UPDATES_PER_SECOND=400 QUEUE_SLOTS=16 "
         "OVERFLOW=drop_newest DEVICE_BUFFER_MS=20");
    fflush(stdout);
}

void oa_output_push(const uint8_t gray[OA_GRID_PIXELS], long long accepted_qpc)
{
    if (!audio.enabled || !gray) return;
    AcquireSRWLockExclusive(&audio.lock);
    ++audio.presented;
    if (InterlockedCompareExchange(&audio.error, 0, 0) || audio.count == QUEUE_SLOTS) {
        ++audio.dropped;
    } else {
        Packet *packet = &audio.queue[(audio.read_at + audio.count) % QUEUE_SLOTS];
        memcpy(packet->gray, gray, OA_GRID_PIXELS);
        packet->accepted = accepted_qpc;
        ++audio.count;
    }
    ReleaseSRWLockExclusive(&audio.lock);
    /* There is one producer. Main joins that producer before output_end. */
    if (!audio.worker && !InterlockedCompareExchange(&audio.error, 0, 0)) {
        AcquireSRWLockExclusive(&audio.lock);
        snprintf(audio.message, sizeof audio.message, "Opening default stereo output.");
        ReleaseSRWLockExclusive(&audio.lock);
        audio.worker = CreateThread(NULL, 0, playback, NULL, 0, NULL);
        if (!audio.worker) oa_output_fault("audio worker allocation");
    }
}

void oa_output_controls(OAAudioControls *out)
{
    if (!out) return;
    AcquireSRWLockShared(&audio.lock);
    *out = audio.controls;
    ReleaseSRWLockShared(&audio.lock);
}

int oa_output_update(const OAAudioControls *controls)
{
    if (!oa_controls_valid(controls)) return 0;
    AcquireSRWLockExclusive(&audio.lock);
    audio.controls = *controls;
    ReleaseSRWLockExclusive(&audio.lock);
    return 1;
}

void oa_output_snapshot(OAAudioOutputView *out)
{
    if (!out) return;
    AcquireSRWLockShared(&audio.lock);
    *out = (OAAudioOutputView){
        .enabled = audio.enabled, .muted = (int)audio.controls.muted,
        .running = audio.running,
        .failed = InterlockedCompareExchange(&audio.error, 0, 0) != 0,
        .presented = audio.presented, .fresh = audio.consumed,
        .held = audio.held, .dropped = audio.dropped,
        .queued = audio.queued, .pending = audio.count
    };
    const char *status = out->failed ? audio.message :
        !out->enabled ? "Sound disabled by --audio-off." :
        out->running ? (out->muted ? "Muted - 48 kHz stereo." : "Playing - default stereo output.") :
        audio.message[0] ? audio.message : "Waiting for the first optical image.";
    snprintf(out->message, sizeof out->message, "%s", status);
    ReleaseSRWLockShared(&audio.lock);
}

int oa_output_end(void)
{
    if (audio.stop) SetEvent(audio.stop);
    if (audio.worker) {
        WaitForSingleObject(audio.worker, INFINITE);
        CloseHandle(audio.worker);
    }
    if (audio.stop) CloseHandle(audio.stop);
    int error = InterlockedCompareExchange(&audio.error, 0, 0) != 0;
    const char *state = !audio.enabled ? "OFF" : error ? "ERROR" :
                        audio.worker ? "STOPPED" : "IDLE";
    printf("OPTICAL_AUDIO_SUMMARY STATE=%s PRESENTED_SNAPSHOTS=%" PRIu64
           " FRESH_BLOCKS=%" PRIu64 " HELD_BLOCKS=%" PRIu64
           " DROPPED_INPUTS=%" PRIu64 " INPUTS_LEFT_AT_CLOSE=%u"
           " PCM_BLOCKS_QUEUED=%" PRIu64 " PCM_SECONDS_QUEUED=%.6f"
           " MAX_INPUT_AGE_MS=%.6f ALL_BUFFERS_RETURNED_EVENTS=%" PRIu64 "\n",
           state, audio.presented, audio.consumed, audio.held, audio.dropped,
           audio.count, audio.queued, (double)audio.queued / 400.,
           audio.hz ? 1000. * (double)audio.max_age / (double)audio.hz : 0.,
           audio.all_returned);
    fflush(stdout);
    audio.worker = NULL;
    audio.stop = NULL;
    return !error;
}
