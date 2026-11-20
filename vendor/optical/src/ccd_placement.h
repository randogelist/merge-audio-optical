#ifndef CCD32_PLACEMENT_H
#define CCD32_PLACEMENT_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#define CCD32_DOMAIN_MASK ((DWORD_PTR)0xffff0000u)
#define CCD32_L3_BYTES (32u * 1024u * 1024u)

static DWORD ccd32_private_l1_bytes[8];
static DWORD ccd32_private_l2_bytes[8];

static int ccd32_os_error(const char *operation)
{
    DWORD error = GetLastError();
    fprintf(stderr, "PLACEMENT=FAIL %s (Windows error %lu)\n",
            operation, (unsigned long)error);
    return 0;
}

static int ccd32_validate_topology(void)
{
    if (sizeof(DWORD_PTR) != 8 || GetActiveProcessorGroupCount() != 1) {
        fputs("PLACEMENT=FAIL expected 64-bit Windows and one active processor group\n", stderr);
        return 0;
    }
    BYTE *data = NULL;
    DWORD capacity = 0, size;
    for (;;) {
        size = capacity;
        if (GetLogicalProcessorInformationEx(RelationAll,
                  (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)data, &size)) break;
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size <= capacity) {
            ccd32_os_error("GetLogicalProcessorInformationEx");
            free(data);
            return 0;
        }
        BYTE *new_data = (BYTE *)realloc(data, size);
        if (!new_data) {
            fputs("PLACEMENT=FAIL topology buffer allocation\n", stderr);
            free(data);
            return 0;
        }
        data = new_data;
        capacity = size;
    }

    const size_t header = offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor);
    unsigned preceding_cores = 0, target_cores = 0, l3_matches = 0;
    DWORD_PTR seen_core_mask = 0;
    for (DWORD pos = 0; pos < size;) {
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *r =
            (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *)(data + pos);
        if (size - pos < header || r->Size < header || r->Size > size - pos)
            goto malformed;
        if (r->Relationship == RelationProcessorCore) {
            size_t required = header + offsetof(PROCESSOR_RELATIONSHIP, GroupMask)
                                     + sizeof(GROUP_AFFINITY);
            if (r->Size < required || r->Processor.GroupCount != 1 ||
                r->Processor.GroupMask[0].Group != 0) goto malformed;
            DWORD_PTR mask = r->Processor.GroupMask[0].Mask;
            if (!mask || (mask & seen_core_mask)) goto malformed;
            seen_core_mask |= mask;
            if (mask & (DWORD_PTR)0xffffu) ++preceding_cores;
            if (mask & CCD32_DOMAIN_MASK) {
                unsigned i;
                for (i = 0; i < 8; ++i)
                    if (mask == ((DWORD_PTR)3 << (16u + 2u*i))) break;
                if (i == 8) {
                    fputs("PLACEMENT=FAIL unexpected SMT sibling map on logical CPUs 16..31\n", stderr);
                    free(data);
                    return 0;
                }
                ++target_cores;
            }
        } else if (r->Relationship == RelationCache) {
            size_t required = header + offsetof(CACHE_RELATIONSHIP, GroupMask)
                                     + sizeof(GROUP_AFFINITY);
            if (r->Size < required || r->Cache.GroupMask.Group != 0) goto malformed;
            DWORD_PTR mask = r->Cache.GroupMask.Mask;
            if (r->Cache.Level == 3 && (mask & CCD32_DOMAIN_MASK)) {
                if (r->Cache.Type != CacheUnified || mask != CCD32_DOMAIN_MASK ||
                    r->Cache.CacheSize != CCD32_L3_BYTES) {
                    fprintf(stderr, "PLACEMENT=FAIL expected group 0 L3 mask 0xffff0000, "
                            "33554432 bytes; reported 0x%llx, %lu bytes\n",
                            (unsigned long long)mask, (unsigned long)r->Cache.CacheSize);
                    free(data);
                    return 0;
                }
                ++l3_matches;
            }
            for (unsigned role = 0; role < 8; ++role) {
                if (mask != ((DWORD_PTR)3 << (16u + 2u*role))) continue;
                if (r->Cache.Level == 1 && r->Cache.Type == CacheData)
                    ccd32_private_l1_bytes[role] = r->Cache.CacheSize;
                if (r->Cache.Level == 2 && r->Cache.Type == CacheUnified)
                    ccd32_private_l2_bytes[role] = r->Cache.CacheSize;
            }
        }
        pos += r->Size;
    }
    free(data);
    if (preceding_cores != 8 || target_cores != 8 || l3_matches != 1) {
        fprintf(stderr, "PLACEMENT=FAIL expected eight preceding cores, eight target "
                "SMT pairs and one 32 MiB L3; found %u, %u, %u\n",
                preceding_cores, target_cores, l3_matches);
        return 0;
    }
    return 1;

malformed:
    free(data);
    fputs("PLACEMENT=FAIL unexpected Windows processor topology record\n", stderr);
    return 0;
}

/* Call once before starting worker threads. No changes to any other process. */
static int ccd32_bind_process(void)
{
    if (!ccd32_validate_topology()) return 0;
    DWORD_PTR process_mask, system_mask;
    HANDLE process = GetCurrentProcess();
    if (!SetProcessAffinityMask(process, CCD32_DOMAIN_MASK))
        return ccd32_os_error("SetProcessAffinityMask(0xffff0000)");
    if (!GetProcessAffinityMask(process, &process_mask, &system_mask))
        return ccd32_os_error("GetProcessAffinityMask");
    if (process_mask != CCD32_DOMAIN_MASK) {
        fprintf(stderr, "PLACEMENT=FAIL effective process mask 0x%llx\n",
                (unsigned long long)process_mask);
        return 0;
    }
    return 1;
}

static int ccd32_bind_thread(unsigned cpu, const char *role)
{
    const DWORD_PTR wanted = (DWORD_PTR)1 << cpu;
    DWORD_PTR process_mask, system_mask;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask))
        return ccd32_os_error("GetProcessAffinityMask for thread");
    if (process_mask != CCD32_DOMAIN_MASK || !(wanted & process_mask) || !(wanted & system_mask)) {
        fprintf(stderr, "PLACEMENT=FAIL role %s LP%u requires process mask 0xffff0000, "
                "effective process 0x%llx system 0x%llx\n", role, cpu,
                (unsigned long long)process_mask, (unsigned long long)system_mask);
        return 0;
    }
    HANDLE thread = GetCurrentThread();
    if (!SetThreadAffinityMask(thread, wanted))
        return ccd32_os_error("SetThreadAffinityMask");
    GROUP_AFFINITY effective;
    if (!GetThreadGroupAffinity(thread, &effective))
        return ccd32_os_error("GetThreadGroupAffinity");
    if (effective.Group != 0 || effective.Mask != wanted) {
        fprintf(stderr, "PLACEMENT=FAIL role %s effective group %u mask 0x%llx\n",
                role, (unsigned)effective.Group, (unsigned long long)effective.Mask);
        return 0;
    }
    PROCESSOR_NUMBER here;
    GetCurrentProcessorNumberEx(&here);
    if (here.Group != 0 || here.Number != cpu) {
        /* Allow a pending migration before checking the actual CPU. */
        Sleep(1);
        GetCurrentProcessorNumberEx(&here);
    }
    if (here.Group != 0 || here.Number != cpu) {
        fprintf(stderr, "PLACEMENT=FAIL role %s expected 0:%u, executing on %u:%u\n",
                role, cpu, (unsigned)here.Group, (unsigned)here.Number);
        return 0;
    }
    return 1;
}
#endif
