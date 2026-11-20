#include "extra_views.h"
#include "loop.h"
#include <math.h>

static const uint32_t invalid_color=UINT32_C(0xff080c16);

uint32_t gr_cubic_pixel(double x,double y,int alive,int *valid)
{
    *valid=alive && isfinite(x) && isfinite(y);
    if (!*valid) return invalid_color;
    const double scale=50.0/9.0, a=0.100/4.0;
    x*=scale;
    y*=scale;
    /* For |z|>22, |z+(h/4)(z^3+conj(z))| >= |z|(a|z|^2-1-a)
       exceeds |z|. This also avoids evaluating the cubic on enormous inputs. */
    if (fabs(x)>22.0 || fabs(y)>22.0) return UINT32_C(0xffffffff);
    for (unsigned n=0;n<64;++n) {
        const double xx=x*x, yy=y*y;
        const double nx=x*(((1.0+a)+a*xx)-(3.0*a)*yy);
        const double ny=y*(((1.0-a)+(3.0*a)*xx)-a*yy);
        if (nx*nx+ny*ny>22.0*22.0) return UINT32_C(0xffffffff);
        x=nx;
        y=ny;
    }
    return UINT32_C(0xff000000);
}

static const double pi=3.141592653589793238462643383279502884;

Ph07Bank ph07_compile(uint64_t contour_units)
{
    /* One contour lap is one time unit for this observation. Reduce both
       periodic phases in integer units first, also for very long sessions. */
    const double t=(double)contour_units/LOOP_PHASE_PER_LAP;
    const double turn=(double)(contour_units%(2u*LOOP_PHASE_PER_LAP))/LOOP_PHASE_PER_LAP;
    const double omega_t=(pi/4.0)*(double)(contour_units%(8u*LOOP_PHASE_PER_LAP))/LOOP_PHASE_PER_LAP;
    const double decay=exp(-t), half_sine=sin((pi/2.0)*turn);
    const double nr=-expm1(-t)+2.0*decay*half_sine*half_sine;
    const double ni=-decay*sin(pi*turn);
    const double scale=0.5/(1.0+pi*pi);
    return (Ph07Bank){scale*(nr-pi*ni),scale*(ni+pi*nr),omega_t};
}

uint32_t ph07_pixel(const Ph07Bank *bank,double x,double y,int alive,int *valid)
{
    *valid=bank && alive && isfinite(x) && isfinite(y);
    if (!*valid) return invalid_color;
    /* Integer shifts leave all three torus modes unchanged. Reduction before
       applying the translated phases also keeps very large coordinates finite. */
    const double u=2.0*pi*((x-nearbyint(x))-bank->dx)-bank->phase;
    const double v=2.0*pi*((y-nearbyint(y))-bank->dy)-bank->phase;
    /* e^iu + e^iv = 2 cos((u-v)/2) e^(i(u+v)/2). The squared
       magnitude against the reference mode needs two cosines per pixel. */
    const double c=cos(0.5*(u-v)), h=cos(0.5*(u+v));
    const double intensity=(1.0+4.0*c*(c+h))/9.0;
    const uint32_t gray=(uint32_t)(255.0*fmax(0.0,fmin(1.0,intensity))+0.5);
    return UINT32_C(0xff000000)|gray*UINT32_C(0x010101);
}
