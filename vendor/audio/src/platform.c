#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "platform.h"
#include "topology.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t timer_hz;
enum { ROLES = 3 };
static const char *const names[ROLES] = { "generator", "encoder", "decoder" };
static unsigned cpu[ROLES];
typedef struct {
    void (*fn)(void *);
    void *arg;
} Callback;
static Callback callbacks[ROLES];

unsigned tri_platform_cpu(unsigned role) { return cpu[role]; }

uint64_t tri_frequency(void) { return timer_hz; }

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <process.h>

static WORD group;
static HANDLE workers[ROLES];

static int win_failure(const char *operation)
{
    fprintf(stderr, "%s failed (Windows error %lu).\n", operation, (unsigned long)GetLastError());
    return 0;
}

static unsigned first_cpu(KAFFINITY mask)
{
    unsigned n = 0;
    while (!(mask & 1)) { ++n; mask >>= 1; }
    return n;
}

static GROUP_AFFINITY original_thread;
static int saved_affinity;
typedef struct {
    TriCore cores[64], dies[64];
    TriCache caches[64];
    unsigned nc, nd, nl;
} WinTopology;

int tri_platform_reset(void)
{
    if (!saved_affinity) return 1;
    if (!SetThreadGroupAffinity(GetCurrentThread(), &original_thread, NULL))
        return win_failure("Restoring caller affinity");
    saved_affinity = 0;
    return 1;
}

static int group_mask(const void *record, size_t size, size_t start,
                      unsigned count, WORD which, uint64_t *result)
{
    if (!count || start > size || count > (size-start)/sizeof(GROUP_AFFINITY)) return 0;
    const GROUP_AFFINITY *masks = (const GROUP_AFFINITY *)((const char *)record + start);
    *result = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (masks[i].Group != which) continue;
        if (*result || !masks[i].Mask) return 0;
        *result = masks[i].Mask;
    }
    return 1;
}

static int win_records(const void *buffer, size_t bytes, WORD which, WinTopology *topo)
{
    typedef SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX Record;
    unsigned core_id = 0, l3_id = 0, die_id = 0;
    memset(topo, 0, sizeof(*topo));
    for (size_t pos = 0; pos < bytes; ) {
        if (bytes-pos < offsetof(Record, Processor) || pos % _Alignof(Record)) return 0;
        const Record *r = (const Record *)((const char *)buffer + pos);
        const size_t size = r->Size;
        if (size < offsetof(Record, Processor) || size > bytes-pos) return 0;
        uint64_t mask;
        if (r->Relationship == RelationProcessorCore || r->Relationship == RelationProcessorDie) {
            size_t start = offsetof(Record, Processor.GroupMask);
            if (size < start ||
                !group_mask(r, size, start, r->Processor.GroupCount, which, &mask)) return 0;
            if (r->Relationship == RelationProcessorCore) {
                if (mask) {
                    if (topo->nc == 64) return 0;
                    topo->cores[topo->nc++] = (TriCore){mask, core_id};
                }
                ++core_id;
            } else {
                if (mask) {
                    if (topo->nd == 64) return 0;
                    topo->dies[topo->nd++] = (TriCore){mask, die_id};
                }
                ++die_id;
            }
        } else if (r->Relationship == RelationCache) {
            size_t start = offsetof(Record, Cache.GroupMasks);
            if (size < start) return 0;
            if (r->Cache.Level == 3 && r->Cache.Type == CacheUnified) {
                unsigned count = r->Cache.GroupCount;
                /* Earlier Windows SDK layouts defined one GroupMask in this
                   slot, with GroupCount occupying two formerly reserved bytes. */
                if (!count && size == start + sizeof(GROUP_AFFINITY)) count = 1;
                if (!group_mask(r, size, start, count, which, &mask)) return 0;
                if (mask) {
                    if (topo->nl == 64) return 0;
                    topo->caches[topo->nl++] = (TriCache){mask, l3_id,
                        r->Cache.CacheSize, r->Cache.LineSize};
                }
                ++l3_id;
            }
        }
        pos += size;
    }
    return 1;
}

static int win_topology(WinTopology *topo)
{
    DWORD bytes = 0;
    if (GetLogicalProcessorInformationEx(RelationAll, NULL, &bytes) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || !bytes)
        return win_failure("Sizing Windows topology");
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        void *buffer = malloc(bytes);
        if (!buffer) { fputs("Topology allocation failed.\n", stderr); return 0; }
        if (GetLogicalProcessorInformationEx(RelationAll, buffer, &bytes)) {
            int ok = win_records(buffer, bytes, group, topo);
            free(buffer);
            if (!ok) fputs("Malformed Windows processor/cache topology.\n", stderr);
            return ok;
        }
        DWORD err = GetLastError();
        free(buffer);
        if (err != ERROR_INSUFFICIENT_BUFFER || !bytes) {
            SetLastError(err); return win_failure("Reading Windows topology");
        }
    }
    fputs("Windows topology changed during enumeration.\n", stderr);
    return 0;
}

int tri_platform_init(int mode)
{
    DWORD_PTR proc_mask, system_mask;
    GROUP_AFFINITY thread;
    LARGE_INTEGER hz;
    USHORT groups = 1;
    WORD proc_group;
    if (!tri_platform_reset()) return 0;
    if (!QueryPerformanceFrequency(&hz) || hz.QuadPart <= 0)
        return win_failure("Reading the performance-counter frequency");
    timer_hz = (uint64_t)hz.QuadPart;
    if (!GetProcessGroupAffinity(GetCurrentProcess(), &groups, &proc_group) || groups != 1) {
        fputs("This tester requires one unambiguous Windows process group.\n", stderr);
        return 0;
    }
    if (!GetThreadGroupAffinity(GetCurrentThread(), &thread) ||
        !GetProcessAffinityMask(GetCurrentProcess(), &proc_mask, &system_mask))
        return win_failure("Reading processor affinity");
    if (thread.Group != proc_group) {
        fputs("Windows process and thread groups disagree.\n", stderr);
        return 0;
    }
    group = thread.Group;
    KAFFINITY available = thread.Mask & proc_mask & system_mask;
    if (mode == TRI_LOGICAL) {
        KAFFINITY left = available;
        for (unsigned role = 0; role < ROLES; ++role) {
            if (!left) { fputs("Three allowed logical processors are required.\n", stderr); return 0; }
            cpu[role] = first_cpu(left);
            left &= left - 1;
        }
        printf("Logical-only diagnostic placement, group %u.\n", (unsigned)group);
        for (unsigned role = 0; role < ROLES; ++role)
            printf("  %s: logical CPU %u\n", names[role], cpu[role]);
    } else {
        if (mode != TRI_COMPACT && mode != TRI_BASELINE) return 0;
        WinTopology topo;
        TriPlacement selected;
        if (!win_topology(&topo)) return 0;
        printf("Windows group %u | allowed mask 0x%016" PRIx64
               " | %u unified L3 record(s) in group\n", (unsigned)group, (uint64_t)available, topo.nl);
        if (!tri_select(topo.cores, topo.nc, topo.caches, topo.nl, available,
                        mode == TRI_COMPACT, &selected)) {
            fputs(mode == TRI_COMPACT ?
                  "Compact placement unavailable: Windows topology must establish three distinct allowed physical cores under one unambiguous unified L3.\n" :
                  "Baseline placement unavailable: three distinct allowed cores could not be established from the topology.\n", stderr);
            return 0;
        }
        if (selected.cache_index >= 0) {
            TriCache c = topo.caches[selected.cache_index];
            printf("SHARED_L3 | unified L3 record %u | group mask 0x%016" PRIx64
                   " | %u bytes | %u-byte lines | %u eligible physical cores\n",
                   c.id, c.mask, c.bytes, c.line, selected.eligible);
        } else {
            puts("Baseline has no common unified L3 record for the selected cores.");
        }
        uint64_t used = 0;
        for (unsigned role = 0; role < ROLES; ++role) {
            cpu[role] = selected.cpu[role];
            used |= UINT64_C(1) << cpu[role];
            printf("  %s: core record %u / logical CPU %u\n", names[role], selected.core[role], cpu[role]);
        }
        unsigned common = 0, die = 0;
        for (unsigned i = 0; i < topo.nd; ++i)
            if ((topo.dies[i].mask & used) == used) { ++common; die = topo.dies[i].id; }
        if (common == 1) printf("Windows processor-die record %u contains all three logical CPUs.\n", die);
        else puts("Windows did not identify a unique common processor-die record.");
    }
    original_thread = thread;
    saved_affinity = 1;
    printf("QPC frequency: %" PRIu64 " ticks/s.\n", timer_hz);
    return 1;
}

int tri_pin(unsigned worker)
{
    if (worker >= ROLES) return 0;
    GROUP_AFFINITY target = {0}, actual;
    PROCESSOR_NUMBER running;
    target.Group = group;
    target.Mask = ((KAFFINITY)1 << cpu[worker]);
    if (!SetThreadGroupAffinity(GetCurrentThread(), &target, NULL) ||
        !GetThreadGroupAffinity(GetCurrentThread(), &actual)) return win_failure("Pinning the worker");
    GetCurrentProcessorNumberEx(&running);
    if (actual.Group != group || actual.Mask != target.Mask ||
        running.Group != group || running.Number != cpu[worker]) {
        fprintf(stderr, "Unable to confirm processor affinity for worker %u.\n", worker); return 0;
    }
    return 1;
}

uint64_t tri_now(void)
{
    LARGE_INTEGER now;
    if (!QueryPerformanceCounter(&now)) { win_failure("Reading QPC"); exit(EXIT_FAILURE); }
    return (uint64_t)now.QuadPart;
}

void tri_relax(void) { YieldProcessor(); }

static unsigned __stdcall thread_entry(void *arg)
{
    Callback *cb = arg;
    cb->fn(cb->arg);
    return 0;
}

int tri_launch(unsigned role, void (*fn)(void *), void *arg)
{
    if (!role || role >= ROLES || workers[role] || !fn) return 0;
    callbacks[role] = (Callback){fn, arg};
    workers[role] = (HANDLE)_beginthreadex(NULL, 0, thread_entry, &callbacks[role], 0, NULL);
    if (!workers[role]) { perror("Creating worker"); return 0; }
    return 1;
}

int tri_join(unsigned role)
{
    if (!role || role >= ROLES || !workers[role]) return 0;
    if (WaitForSingleObject(workers[role], INFINITE) != WAIT_OBJECT_0)
        return win_failure("Joining worker");
    if (!CloseHandle(workers[role])) return win_failure("Closing worker handle");
    workers[role] = NULL;
    return 1;
}

#elif defined(__linux__)
#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#include <immintrin.h>
#endif

static pthread_t workers[ROLES];
static int worker_live[ROLES];
typedef struct { long package, core; } Core;

static int sys_value(unsigned n, const char *name, long *value)
{
    char path[128];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%u/topology/%s", n, name);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fscanf(f, "%ld", value) == 1 && *value >= 0;
    fclose(f);
    return ok;
}

static int sys_core(unsigned n, Core *id)
{
    return sys_value(n, "physical_package_id", &id->package) && sys_value(n, "core_id", &id->core);
}

static int proc_core(unsigned n, Core *id)
{
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (!f) return 0;
    char line[512];
    long proc = -1;
    id->package = id->core = -1;
    while (fgets(line, sizeof line, f)) {
        long v;
        if (sscanf(line, "processor : %ld", &v) == 1) proc = v;
        if (proc != (long)n) continue;
        if (sscanf(line, "physical id : %ld", &v) == 1) id->package = v;
        if (sscanf(line, "core id : %ld", &v) == 1) id->core = v;
        if (id->package >= 0 && id->core >= 0) break;
    }
    fclose(f); return id->package >= 0 && id->core >= 0;
}

static int pin_cpu(unsigned n)
{
    cpu_set_t target, actual;
    CPU_ZERO(&target); CPU_SET((int)n, &target);
    return sched_setaffinity(0, sizeof target, &target) == 0 &&
           sched_getaffinity(0, sizeof actual, &actual) == 0 &&
           CPU_EQUAL(&target,&actual) && sched_getcpu() == (int)n;
}

static int cpuid_core(unsigned n, Core *id)
{
#if defined(__x86_64__) || defined(__i386__)
    if (!pin_cpu(n)) return 0;
    unsigned maximum = __get_cpuid_max(0, NULL);
    const unsigned leaves[] = {0x1f, 0xb};
    for (unsigned i = 0; i < 2; ++i) {
        if (maximum < leaves[i]) continue;
        unsigned eax, ebx, ecx, edx;
        __cpuid_count(leaves[i], 0, eax, ebx, ecx, edx);
        if (!(ebx & 0xffff) || ((ecx >> 8) & 0xff) != 1) continue;
        unsigned shift = eax & 31u, apic = edx;
        __cpuid_count(leaves[i], 1, eax, ebx, ecx, edx);
        if (!(ebx & 0xffff) || ((ecx >> 8) & 0xff) != 2) continue;
        /* Global x2APIC ID with SMT bits removed includes package and die. */
        id->package = 0; id->core = (long)(apic >> shift);
        return 1;
    }
#else
    (void)n; (void)id;
#endif
    return 0;
}

static int find_distinct(const cpu_set_t *allowed, int (*identify)(unsigned,Core *), Core chosen[ROLES])
{
    unsigned found = 0;
    for (unsigned i = 0; i < CPU_SETSIZE; ++i) {
        Core id;
        if (!CPU_ISSET((int)i, allowed) || !identify(i, &id)) continue;
        unsigned j = 0;
        while (j < found && (chosen[j].package != id.package || chosen[j].core != id.core)) ++j;
        if (j < found) continue;
        cpu[found] = i; chosen[found++] = id;
        if (found == ROLES) return 1;
    }
    return 0;
}

static cpu_set_t original_thread;
static int saved_affinity;

int tri_platform_reset(void)
{
    if (!saved_affinity) return 1;
    if (sched_setaffinity(0, sizeof original_thread, &original_thread)) {
        perror("Restoring caller affinity"); return 0;
    }
    saved_affinity = 0;
    return 1;
}

static int cache_field(unsigned cpu_id, unsigned index, const char *field,
                       char *value, size_t capacity)
{
    char path[160];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%u/cache/index%u/%s",
             cpu_id, index, field);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(value, (int)capacity, f) && strchr(value, '\n');
    fclose(f);
    if (ok) value[strcspn(value, "\n")] = 0;
    return ok;
}

/* Linux's cache id names a single instance at a given type and level.
   Keep the package too and require the physical core id on the same CPU. */
static int linux_l3(unsigned cpu_id, long *id)
{
    char path[128], value[64];
    snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%u/cache", cpu_id);
    DIR *dir = opendir(path);
    if (!dir) return 0;
    struct dirent *entry;
    int found = 0;
    while ((entry = readdir(dir))) {
        unsigned index;
        char tail;
        if (sscanf(entry->d_name, "index%u%c", &index, &tail) != 1) continue;
        if (!cache_field(cpu_id, index, "level", value, sizeof value) || strcmp(value, "3") ||
            !cache_field(cpu_id, index, "type", value, sizeof value) || strcmp(value, "Unified")) continue;
        long n;
        if (found || !cache_field(cpu_id, index, "id", value, sizeof value) ||
            sscanf(value, "%ld%c", &n, &tail) != 1 || n < 0) { found = 0; break; }
        *id = n;
        found = 1;
    }
    closedir(dir);
    return found;
}

static int linux_compact(const cpu_set_t *allowed, Core selected[ROLES])
{
    typedef struct { Core core; unsigned logical; long cache; } CpuInfo;
    CpuInfo info[CPU_SETSIZE];
    unsigned used = 0;
    for (unsigned i = 0; i < CPU_SETSIZE; ++i) {
        if (!CPU_ISSET((int)i, allowed)) continue;
        CpuInfo item;
        if (!sys_core(i, &item.core) || !linux_l3(i, &item.cache)) continue;
        item.logical = i;
        info[used++] = item;
    }
    for (unsigned k = 0; k < used; ++k) {
        unsigned count = 0;
        for (unsigned j = k; j < used; ++j) {
            if (info[k].core.package != info[j].core.package || info[k].cache != info[j].cache) continue;
            unsigned n = 0;
            while (n < count && selected[n].core != info[j].core.core) ++n;
            if (n != count) continue;
            cpu[count] = info[j].logical;
            selected[count++] = info[j].core;
            if (count == ROLES) {
                printf("SHARED_L3 | Linux sysfs package %ld / unified L3 id %ld\n",
                       info[k].core.package, info[k].cache);
                return 1;
            }
        }
    }
    fputs("Compact placement unavailable: Linux sysfs must establish three distinct allowed physical cores sharing one unified L3 id.\n", stderr);
    return 0;
}

int tri_platform_init(int mode)
{
    struct timespec t;
    cpu_set_t allowed;
    if (!tri_platform_reset()) return 0;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0 ||
        sched_getaffinity(0, sizeof allowed, &allowed) != 0) { perror("Platform initialization"); return 0; }
    timer_hz = UINT64_C(1000000000);
    if (CPU_COUNT(&allowed) < ROLES) { fputs("At least three allowed logical processors are required.\n",stderr); return 0; }
    if (mode == TRI_LOGICAL) {
        unsigned found = 0;
        for (unsigned i = 0; i < CPU_SETSIZE && found < ROLES; ++i)
            if (CPU_ISSET((int)i, &allowed)) cpu[found++] = i;
        puts("Logical-only diagnostic placement.");
        for (unsigned role = 0; role < ROLES; ++role)
            printf("  %s: logical CPU %u\n", names[role], cpu[role]);
    } else {
        Core cores[ROLES];
        const char *source = "sysfs";
        if (mode == TRI_COMPACT) {
            if (!linux_compact(&allowed, cores)) return 0;
        } else if (mode != TRI_BASELINE) return 0;
        else if (!find_distinct(&allowed, sys_core, cores)) {
            source = "/proc/cpuinfo";
            if (!find_distinct(&allowed, proc_core, cores)) {
                source = "CPUID topology";
                int found = find_distinct(&allowed, cpuid_core, cores);
                if (sched_setaffinity(0,sizeof allowed,&allowed) != 0) { perror("Restoring affinity"); return 0; }
                if (!found) { fputs("Three distinct allowed core identities could not be established.\n", stderr); return 0; }
            }
        }
        printf("Linux-exposed processor-core topology (%s).\n", source);
        for (unsigned role = 0; role < ROLES; ++role)
            printf("  %s: package/core %ld/%ld / logical CPU %u\n", names[role],
                   cores[role].package, cores[role].core, cpu[role]);
    }
    original_thread = allowed;
    saved_affinity = 1;
    puts("CLOCK_MONOTONIC, nanosecond units.");
    return 1;
}

int tri_pin(unsigned worker)
{
    if (worker < ROLES && pin_cpu(cpu[worker])) return 1;
    fprintf(stderr, "Unable to establish processor affinity for worker %u.\n",worker); return 0;
}

uint64_t tri_now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) { perror("clock_gettime"); exit(EXIT_FAILURE); }
    return (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
}

void tri_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
    _mm_pause();
#elif defined(__aarch64__)
    __asm__ volatile ("yield");
#endif
}

static void *thread_entry(void *arg)
{
    Callback *cb = arg;
    cb->fn(cb->arg);
    return NULL;
}

int tri_launch(unsigned role, void (*fn)(void *), void *arg)
{
    if (!role || role >= ROLES || worker_live[role] || !fn) return 0;
    callbacks[role] = (Callback){fn, arg};
    int rc = pthread_create(&workers[role], NULL, thread_entry, &callbacks[role]);
    if (rc) { fprintf(stderr, "Creating worker failed (%s).\n", strerror(rc)); return 0; }
    worker_live[role] = 1;
    return 1;
}

int tri_join(unsigned role)
{
    if (!role || role >= ROLES || !worker_live[role]) return 0;
    int rc = pthread_join(workers[role], NULL);
    if (rc) { fprintf(stderr, "Joining worker failed (%s).\n", strerror(rc)); return 0; }
    worker_live[role] = 0;
    return 1;
}
#else
#error Windows or Linux required
#endif
