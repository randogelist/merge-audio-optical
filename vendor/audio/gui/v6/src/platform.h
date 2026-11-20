#ifndef XY400_OCT_PLATFORM_H
#define XY400_OCT_PLATFORM_H
#include <stdint.h>

enum { OCT_ROLE_COUNT = 8 };
enum { TRI_COMPACT, TRI_BASELINE };
int tri_platform_init(int mode);
int tri_platform_reset(void);
unsigned tri_platform_cpu(unsigned role);
int tri_pin(unsigned worker);
uint64_t tri_now(void);
uint64_t tri_frequency(void);
/* Roles 1 through 7 have independent child thread slots. Role 0 uses the caller. */
int tri_launch(unsigned role, void (*fn)(void *), void *arg);
int tri_join(unsigned role);
void tri_relax(void);

#endif
