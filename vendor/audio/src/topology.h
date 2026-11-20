#ifndef XY400_TOPOLOGY_H
#define XY400_TOPOLOGY_H
#include <stddef.h>
#include <stdint.h>

/* One Windows processor group. mask includes all members of the record in
   that group, before the caller's affinity restriction. Sizes are bytes. */
typedef struct { uint64_t mask; unsigned id; } TriCore;
typedef struct { uint64_t mask; unsigned id, bytes, line; } TriCache;
typedef struct {
    unsigned cpu[3], core[3];
    int cache_index;       /* -1 when baseline spans caches or L3 is unknown */
    unsigned eligible;     /* allowed physical cores in the selected L3 */
} TriPlacement;

int tri_select(const TriCore *cores, size_t nc, const TriCache *caches, size_t nl,
               uint64_t allowed, int compact, TriPlacement *out);
#endif
