#ifndef CCD6_EXTRA_VIEWS_H
#define CCD6_EXTRA_VIEWS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* dx,dy are in transverse coordinate units; phase is the common wave phase
   omega*t reduced modulo 2*pi. The three coefficients are shared by a frame. */
typedef struct { double dx,dy,phase; } Ph07Bank;

Ph07Bank ph07_compile(uint64_t contour_units);
uint32_t ph07_pixel(const Ph07Bank *bank,double x,double y,int alive,int *valid);
uint32_t gr_cubic_pixel(double x,double y,int alive,int *valid);

#ifdef __cplusplus
}
#endif
#endif
