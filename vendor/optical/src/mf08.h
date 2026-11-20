#ifndef CCD6_MF08_H
#define CCD6_MF08_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* MF07 fixed orbital certificate, MF08 normalization, in g=m=hbar=1 units. */
typedef struct {
    double strength, w_star, a;
    double root_pair_re, root_pair_im;
    double max_channel_rel_error, normalization_rel_error;
    double plus_channel_rel_error, minus_channel_rel_error;
} Mf08Bank;

enum { MF08_MAX_STEPS = 32 };

typedef enum {
    MF08_REAL = 0,
    MF08_UPPER,
    MF08_LOWER,
    MF08_SINGULAR,
    MF08_UNRESOLVED,
    MF08_INVALID
} Mf08Class;

typedef struct {
    Mf08Class kind;
    unsigned steps;  /* completed Newton updates */
} Mf08Result;

int mf08_compile(Mf08Bank *bank);
Mf08Result mf08_classify(const Mf08Bank *bank,double x,double y,int alive);
Mf08Result mf08_halley_classify(const Mf08Bank *bank,double x,double y,int alive);
/* Output is native 0xFFRRGGBB. Valid counts converged roots only. */
uint32_t mf08_pixel(const Mf08Bank *bank,double x,double y,int alive,int *valid);

uint32_t mf08_halley_pixel(const Mf08Bank *bank,double x,double y,int alive,int *valid);

#ifdef __cplusplus
}
#endif
#endif
