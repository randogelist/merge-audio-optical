#ifndef PI4_SCOUT_CSV_H
#define PI4_SCOUT_CSV_H

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#include <share.h>
#else
#include <sys/file.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#ifndef CAP_SCOUT
typedef struct ScoutMeasurement {
    int round, position;
    size_t tile_pixels;
    int batch;
#ifdef RANGE_SCOUT
    size_t slot_capacity_pixels;
#endif
    double error;
    uint64_t hash;
    ScoutResult pipeline;
} ScoutMeasurement;

static const char scout_csv_header[] =
    "run_id,utc,platform,round,position,side,frames,depth,passes_per_frame,"
    "stage2_passes,stage3_passes,"
#ifdef BATCH_SCOUT
    "microtile_pixels,"
#else
    "tile_pixels,"
#endif
    "core1_physical,core2_physical,"
    "core3_physical,core4_physical,core1_logical,core2_logical,core3_logical,"
    "core4_logical,core2_l1d_bytes,core3_l1d_bytes,seconds,ms_per_frame,"
    "frames_per_second,full_image_passes_per_second,core2_plan_builds,"
    "core3_plan_builds,core2_fresh_pi_cycles,core3_fresh_pi_cycles,"
    "core2_pair_applications,core3_pair_applications,final_hash,max_abs_error,verify"
#ifdef BATCH_SCOUT
    ",microtiles_per_packet,packet_pixels,messages_core1_to_core2,"
    "messages_core2_to_core3,messages_core3_to_core4"
#endif
#ifdef RANGE_SCOUT
    ",slot_capacity_pixels"
#endif
    ;
#endif

#ifdef _WIN32
typedef __int64 ScoutCsvOffset;
#define SCOUT_CSV_SEEK _fseeki64
#define SCOUT_CSV_TELL _ftelli64
#define SCOUT_CSV_PLATFORM "windows"
#include "paths.h"
static FILE *scout_csv_open(const char *path) { return ccd6_append_utf8(path); }
static int scout_csv_truncate(FILE *f, ScoutCsvOffset end)
{
    return _chsize_s(_fileno(f), end) == 0;
}
#else
typedef off_t ScoutCsvOffset;
#define SCOUT_CSV_SEEK fseeko
#define SCOUT_CSV_TELL ftello
#define SCOUT_CSV_PLATFORM "linux"
static FILE *scout_csv_open(const char *path)
{
    FILE *f = fopen(path, "a+b");
    if (f && flock(fileno(f), LOCK_EX | LOCK_NB) != 0) {
        int saved = errno;
        fclose(f);
        errno = saved;
        return NULL;
    }
    return f;
}
static int scout_csv_truncate(FILE *f, ScoutCsvOffset end)
{
    return ftruncate(fileno(f), end) == 0;
}
#endif


typedef struct {
    FILE *file;
    ScoutCsvOffset original;
    char stamp[32];
} ScoutCsvBatch;

/* A write failure discards this invocation's rows while the file remains locked. */
static int scout_csv_finish(ScoutCsvBatch *batch, const char *path, int ok)
{
    FILE *f = batch->file;
    if (ok && fflush(f)) ok = 0;
    if (!ok) {
        fprintf(stderr, "Failed writing timing CSV %s (%s).\n", path, strerror(errno));
        if (!scout_csv_truncate(f, batch->original))
            fprintf(stderr, "Could not remove the incomplete batch from %s.\n", path);
    }
    if (fclose(f)) {
        fprintf(stderr, "Could not close timing CSV %s (%s).\n", path, strerror(errno));
        ok = 0;
    }
    return ok;
}

static int scout_csv_begin(const char *path, const char *header, ScoutCsvBatch *batch)
{
    time_t now = time(NULL);
    struct tm *utc = (now == (time_t)-1) ? NULL : gmtime(&now);
    if (!utc || !strftime(batch->stamp, sizeof(batch->stamp), "%Y-%m-%dT%H:%M:%SZ", utc)) {
        fputs("Cannot obtain a UTC timestamp for the timing CSV.\n", stderr);
        return 0;
    }
    FILE *f = scout_csv_open(path);
    if (!f) {
        fprintf(stderr, "Cannot open or lock timing CSV %s (%s).\n", path, strerror(errno));
        return 0;
    }
    batch->file = f;
    /* Unbuffered output permits rollback while still holding the write lock. */
    if (setvbuf(f, NULL, _IONBF, 0) || SCOUT_CSV_SEEK(f, 0, SEEK_END)) goto io_error;
    batch->original = SCOUT_CSV_TELL(f);
    if (batch->original < 0) goto io_error;
    if (batch->original == 0) {
        if (fprintf(f, "%s\r\n", header) < 0) return scout_csv_finish(batch,path,0);
        return 1;
    }
    if (SCOUT_CSV_SEEK(f, 0, SEEK_SET)) goto io_error;
    for (const char *c = header; *c; ++c)
        if (fgetc(f) != (unsigned char)*c) goto mismatch;
    int newline = fgetc(f);
    if (newline == '\r') newline = fgetc(f);
    if (newline != '\n') goto mismatch;
    if (SCOUT_CSV_SEEK(f, -1, SEEK_END)) goto io_error;
    if (fgetc(f) != '\n') {
        fprintf(stderr, "Incomplete trailing row in %s. Existing rows preserved.\n", path);
        goto failed;
    }
    if (SCOUT_CSV_SEEK(f, 0, SEEK_END)) goto io_error;
    return 1;
mismatch:
    if (ferror(f)) goto io_error;
    fprintf(stderr, "Timing CSV schema mismatch in %s. Existing rows preserved.\n", path);
    goto failed;
io_error:
    fprintf(stderr, "Cannot inspect timing CSV %s (%s).\n", path, strerror(errno));
failed:
    fclose(f);
    return 0;
}

#ifndef CAP_SCOUT
/* The caller indexes only verified measurements. */
static int scout_append_csv(const char *path, const Placement *p, int side, int frames,
                            int depth, const ScoutMeasurement *rows, size_t nrows)
{
    if (!nrows) return 1;
    ScoutCsvBatch batch;
    if (!scout_csv_begin(path,scout_csv_header,&batch)) return 0;
    FILE *f = batch.file;
    /* The start offset prevents duplicate run IDs even on quick reruns. */
    for (size_t i = 0; i < nrows; ++i) {
        const ScoutMeasurement *m = &rows[i];
        const ScoutResult *s = &m->pipeline;
        double fps = frames / s->seconds;
        if (fprintf(f, "%s-%" PRIu64 ",%s,%s,%d,%d,%d,%d,%d,4,2,2,%zu,"
                    "%d,%d,%d,%d,%d,%d,%d,%d,%lu,%lu,"
                    "%.9f,%.9f,%.6f,%.6f,"
                    "%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ","
                    "%" PRIu64 ",%" PRIu64 ",%016" PRIx64 ",%.9g,PASS",
                    batch.stamp, (uint64_t)batch.original, batch.stamp, SCOUT_CSV_PLATFORM,
                    m->round, m->position, side, frames, depth, m->tile_pixels,
                    p->physical[0], p->physical[1], p->physical[2], p->physical[3],
                    p->logical[0], p->logical[1], p->logical[2], p->logical[3],
                    p->l1d_bytes[1], p->l1d_bytes[2], s->seconds,
                    1000.0 * s->seconds / frames, fps, 4.0 * fps,
                    s->builds[0], s->builds[1], s->cycles[0], s->cycles[1],
                    s->applications[0], s->applications[1], m->hash, m->error) < 0)
            goto rollback;
#ifdef BATCH_SCOUT
        if (fprintf(f, ",%d,%zu,%" PRIu64 ",%" PRIu64 ",%" PRIu64, m->batch,
                    (size_t)m->batch * m->tile_pixels,
                    s->messages[0], s->messages[1], s->messages[2]) < 0)
            goto rollback;
#endif
#ifdef RANGE_SCOUT
        if (fprintf(f, ",%zu", m->slot_capacity_pixels) < 0) goto rollback;
#endif
        if (fputs("\r\n", f) == EOF) goto rollback;
    }
    return scout_csv_finish(&batch,path,1);
rollback:
    return scout_csv_finish(&batch,path,0);
}
#endif
#endif
