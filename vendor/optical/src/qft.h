#ifndef CCD32_QFT_KERNEL_H
#define CCD32_QFT_KERNEL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { QFT_TILE_SEEDS = 256 };
/* Complex coefficients A, B, C of the neutral quotient, in binary64 pairs. */
typedef struct { double ar, ai, br, bi, cr, ci; } QftBank;
/* dF(v) = p*v + s*conj(v), in four binary64 coefficients per seed. */
typedef struct { double pr, pi, sr, si; } QftBlock;
typedef struct {
    double x, y, kr, ki;        /* orbit and signed accumulated complex commutator */
    double wr, wi, spin_norm;    /* bounded coordinate and sqrt(1+|w|^2) */
    int alive;
} QftPoint;
void qft_compile(QftBank *bank,double step_re,double step_im);
void qft_seed(QftPoint *point,double x,double y);
/* Build advances z and emits its old-position tangent; apply advances K. */
void qft_build_block(QftPoint *point,const QftBank *bank,QftBlock *block);
void qft_apply_block(QftPoint *point,const QftBlock *block);
uint32_t qft_pixel(const QftPoint *sw,const QftPoint *se,
                   const QftPoint *ne,const QftPoint *nw,int *valid);
/* Signed principal plaquette phase divided by its 0.01 by 0.01 seed area.
   Returns 0 when a corner or a spinor link is rejected. */
int qft_berry_curvature(const QftPoint *sw,const QftPoint *se,
                        const QftPoint *ne,const QftPoint *nw,double *value);
uint32_t qft_berry_pixel(const QftPoint *sw,const QftPoint *se,
                         const QftPoint *ne,const QftPoint *nw,int *valid);
#ifdef __cplusplus
}
#endif
#endif
