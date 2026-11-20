#include "seed.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#elif defined(__linux__)
#include <errno.h>
#include <sys/random.h>
#else
#error OS-based random seeds require Windows or Linux
#endif

int duo_random_seed(uint64_t *out)
{
    if (!out) return 0;
    uint64_t value;
#if defined(_WIN32)
    NTSTATUS status = BCryptGenRandom(NULL, (PUCHAR)&value, (ULONG)sizeof value,
                                      BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!BCRYPT_SUCCESS(status)) return 0;
#else
    unsigned char *dst = (unsigned char *)&value;
    size_t done = 0;
    while (done < sizeof value) {
        ssize_t n = getrandom(dst + done, sizeof value - done, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        done += (size_t)n;
    }
#endif
    *out = value;
    return 1;
}

/* SplitMix64's finalizer. Both multipliers are odd and each XOR-shift
   is reversible. All arithmetic below takes place modulo 2^64. */
static uint64_t mix64(uint64_t x)
{
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}

void duo_seed_image(uint64_t seed, unsigned stream, unsigned frame, uint8_t cols[8])
{
    uint64_t counter = UINT64_C(2) * frame + stream + 1;
    uint64_t word = mix64(seed + UINT64_C(0x9e3779b97f4a7c15) * counter);
    for (unsigned col = 0; col < 8; ++col) {
        cols[col] = (uint8_t)word;
        word >>= 8;
    }
}

uint64_t duo_next_seed(uint64_t initial, unsigned index)
{
    return initial ^ mix64(index);
}

uint64_t duo_seed_tag(uint64_t previous, const uint8_t cols[8])
{
    for (unsigned col = 0; col < 8; ++col)
        previous = (previous ^ cols[col]) * UINT64_C(0x100000001b3);
    return previous;
}
