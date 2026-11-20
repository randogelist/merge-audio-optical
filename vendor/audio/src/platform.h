#ifndef XY400_TRI_PLATFORM_H
#define XY400_TRI_PLATFORM_H
#include <stdint.h>

enum { TRI_COMPACT, TRI_BASELINE, TRI_LOGICAL };
int tri_platform_init(int mode);
int tri_platform_reset(void);
unsigned tri_platform_cpu(unsigned role);
int tri_pin(unsigned worker);
uint64_t tri_now(void);
uint64_t tri_frequency(void);
/* Roles 1 and 2 have independent child thread slots. Role 0 uses the caller. */
int tri_launch(unsigned role, void (*fn)(void *), void *arg);
int tri_join(unsigned role);
void tri_relax(void);

#endif
