#include "topology.h"
#include <string.h>

static unsigned first_bit(uint64_t mask)
{
    unsigned n = 0;
    while (!(mask & 1)) { ++n; mask >>= 1; }
    return n;
}

int tri_select(const TriCore *cores, size_t nc, const TriCache *caches, size_t nl,
               uint64_t allowed, int compact, TriPlacement *out)
{
    uint64_t core_union = 0, cache_union = 0;
    if (!out || !cores || (nl && !caches) || nc > 64 || nl > 64) return 0;
    for (size_t i = 0; i < nc; ++i) {
        if (!cores[i].mask || (cores[i].mask & core_union)) return 0;
        core_union |= cores[i].mask;
    }
    if (allowed & ~core_union) return 0;
    for (size_t k = 0; k < nl; ++k) {
        if (!caches[k].mask || (caches[k].mask & cache_union)) return 0;
        cache_union |= caches[k].mask;
        for (size_t i = 0; i < nc; ++i) {
            uint64_t intersection = cores[i].mask & caches[k].mask;
            if (intersection && intersection != cores[i].mask) return 0;
        }
    }

    memset(out, 0, sizeof(*out));
    out->cache_index = -1;
    uint64_t pool = allowed;
    if (compact) {
        /* First qualifying L3 in OS enumeration order. Within a shared L3
           the OS masks establish no distance ordering among physical cores. */
        for (size_t k = 0; k < nl; ++k) {
            unsigned n = 0;
            for (size_t i = 0; i < nc; ++i)
                if (cores[i].mask & allowed & caches[k].mask) ++n;
            if (n >= OCT_ROLE_COUNT) {
                out->cache_index = (int)k;
                out->eligible = n;
                pool &= caches[k].mask;
                break;
            }
        }
        if (out->cache_index < 0) return 0;
    }
    unsigned found = 0;
    uint64_t used = 0;
    for (size_t i = 0; i < nc && found < OCT_ROLE_COUNT; ++i) {
        uint64_t usable = cores[i].mask & pool;
        if (!usable) continue;
        unsigned n = first_bit(usable);
        used |= UINT64_C(1) << n;
        out->cpu[found] = n;
        out->core[found++] = cores[i].id;
    }
    if (found != OCT_ROLE_COUNT) return 0;
    if (!compact) {
        for (size_t k = 0; k < nl; ++k) {
            if (used & ~caches[k].mask) continue;
            out->cache_index = (int)k;
            for (size_t i = 0; i < nc; ++i)
                if (cores[i].mask & allowed & caches[k].mask) ++out->eligible;
            break;
        }
    }
    return 1;
}
