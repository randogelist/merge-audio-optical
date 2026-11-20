#include "mf08.h"
#include <complex.h>
#include <float.h>
#include <math.h>

int mf08_compile(Mf08Bank *bank)
{
    if (!bank) return 0;
    const double pi=3.1415926535897932384626433832795;
    const double complex sp=3084916.0/1348695.0-I*(159356.0/1787805.0);
    const double complex sm=72031.0/82719.0-I*(38959.0/582855.0);
    const double complex cp=-I*sp/(8.0*pi), cm=-I*sm/(8.0*pi);
    /* D is negative imaginary for k=2pi, ell=4pi, K=6pi and K'=8pi. */
    const double complex d=-2.0*(6*pi)*(8*pi)*((2*pi)-(4*pi))/(4.0*I);
    const double complex lp=d/cp, lm=d/cm;
    const double abs_lp=cabs(lp), abs_lm=cabs(lm);
    const double strength=abs_lp*abs_lp+abs_lm*abs_lm;
    /* W^2(W-4)=strength is strictly increasing on [4,infinity). */
    double lo=4.0, hi=4.0+cbrt(strength);
    for (unsigned i=0;i<64;i++) {
        double mid=lo+(hi-lo)*0.5;
        if (mid==lo || mid==hi) break;
        if (mid-4.0 < strength/(mid*mid)) lo=mid;
        else hi=mid;
    }
    const double w=lo+(hi-lo)*0.5, a=4.0/w, b=1.0-a;
    if (!(a>0 && a<1) || !isfinite(w)) return 0;
    const double complex alpha_minus=conj(lp)/w, alpha_plus=conj(lm)/w;
    const double complex target=d/(w*w);
    const double error_plus=cabs((cp/w)*conj(alpha_minus)-target)/cabs(target);
    const double error_minus=cabs((cm/w)*conj(alpha_plus)-target)/cabs(target);
    const double abs_ap=cabs(alpha_plus), abs_am=cabs(alpha_minus);
    const double norm_error=fabs((4.0+abs_ap*abs_ap+abs_am*abs_am)-w)/w;
    const double tolerance=128.0*DBL_EPSILON;
    if (!(error_plus<=tolerance && error_minus<=tolerance && norm_error<=tolerance))
        return 0;
    /* x^3-a*x^2-b = (x-1)*(x^2+b*x+b). */
    *bank=(Mf08Bank){strength,w,a,-b*0.5,0.5*sqrt(b*(3.0+a)),
                     fmax(error_plus,error_minus),norm_error,error_plus,error_minus};
    return 1;
}

/* Outside the root disk, write the same Newton map using 1/z. This also
   handles large finite excursions near a pole without cubing their size. */
static void distant_step(double *x,double *y,double a,double scale)
{
    double u=*x/scale, v=*y/scale;
    double inv=(1.0/scale)/(u*u+v*v);
    double r=u*inv, i=-v*inv;
    double b=1.0-a, c=2.0*a*a/9.0;
    double nr=c*r+b*(r*r-i*i), ni=c*i+2.0*b*r*i;
    double dr=3.0-2.0*a*r, di=-2.0*a*i, d2=dr*dr+di*di;
    *x=(2.0/3.0)*(*x)+a/9.0+(nr*dr+ni*di)/d2;
    *y=(2.0/3.0)*(*y)+(ni*dr-nr*di)/d2;
}

/* Both cubic methods declare convergence using the same residual and distance
   gates, so the comparison on a held orbit has one root-label convention. */
static Mf08Class matched_root(const Mf08Bank *bank,double x,double y,
                              double pr,double pi)
{
    if (pr*pr+pi*pi<=1e-20) {
        double dx=x-1.0;
        if (dx*dx+y*y<=1e-16) return MF08_REAL;
        dx=x-bank->root_pair_re;
        double dy=fabs(y)-bank->root_pair_im;
        if (dx*dx+dy*dy<=1e-16) return y>=0 ? MF08_UPPER : MF08_LOWER;
    }
    return MF08_UNRESOLVED;
}

Mf08Result mf08_classify(const Mf08Bank *bank,double x,double y,int alive)
{
    if (!alive || !bank || !isfinite(x) || !isfinite(y))
        return (Mf08Result){MF08_INVALID,0};
    const double a=bank->a;
    for (unsigned n=0;;n++) {
        double scale=fmax(fabs(x),fabs(y));
        if (scale>4.0) {
            if (n==MF08_MAX_STEPS) return (Mf08Result){MF08_UNRESOLVED,n};
            distant_step(&x,&y,a,scale);
            continue;
        }
        double sqr=x*x-y*y, sqi=2.0*x*y;
        double pr=sqr*(x-a)-sqi*y-(1.0-a), pi=sqr*y+sqi*(x-a);
        Mf08Class root=matched_root(bank,x,y,pr,pi);
        if (root!=MF08_UNRESOLVED) return (Mf08Result){root,n};
        double dr=3.0*sqr-2.0*a*x, di=3.0*sqi-2.0*a*y;
        double d2=dr*dr+di*di;
        if (d2<=1e-28) return (Mf08Result){MF08_SINGULAR,n};
        if (n==MF08_MAX_STEPS) return (Mf08Result){MF08_UNRESOLVED,n};
        x-=(pr*dr+pi*di)/d2;
        y-=(pi*dr-pr*di)/d2;
    }
}

/* With t=1/z, f=P/z^3, d=P'/z^2 and e=P''/(2z), Halley reduces to
   z*(1-f*d/(d*d-f*e)). The multiplier tends to 1/2 as |z| grows. */
static void halley_distant_step(double *x,double *y,double a,double scale)
{
    const double u=*x/scale, v=*y/scale;
    const double inv=(1.0/scale)/(u*u+v*v);
    const double complex t=u*inv-I*(v*inv);
    const double complex at=a*t;
    const double complex f=1.0-at-(1.0-a)*t*t*t;
    const double complex d=3.0-2.0*at, e=3.0-at;
    const double complex ratio=1.0-f*d/(d*d-f*e);
    const double xr=*x, yi=*y;
    *x=xr*creal(ratio)-yi*cimag(ratio);
    *y=xr*cimag(ratio)+yi*creal(ratio);
}

Mf08Result mf08_halley_classify(const Mf08Bank *bank,double x,double y,int alive)
{
    if (!alive || !bank || !isfinite(x) || !isfinite(y))
        return (Mf08Result){MF08_INVALID,0};
    const double a=bank->a, b=1.0-a;
    for (unsigned n=0;;n++) {
        const double scale=fmax(fabs(x),fabs(y));
        if (scale>4.0) {
            if (n==MF08_MAX_STEPS) return (Mf08Result){MF08_UNRESOLVED,n};
            halley_distant_step(&x,&y,a,scale);
            continue;
        }
        const double zr=x*x-y*y, zi=2.0*x*y;
        const double pr=zr*(x-a)-zi*y-b, pi=zr*y+zi*(x-a);
        Mf08Class root=matched_root(bank,x,y,pr,pi);
        if (root!=MF08_UNRESOLVED) return (Mf08Result){root,n};

        /* d=P', e=P''/2; the denominator is d^2-P*e. */
        const double dr=3.0*zr-2.0*a*x, di=3.0*zi-2.0*a*y;
        const double er=3.0*x-a, ei=3.0*y;
        const double qr=dr*dr-di*di-(pr*er-pi*ei);
        const double qi=2.0*dr*di-(pr*ei+pi*er);
        const double norm=qr*qr+qi*qi;
        if (norm<=1e-28) return (Mf08Result){MF08_SINGULAR,n};
        if (n==MF08_MAX_STEPS) return (Mf08Result){MF08_UNRESOLVED,n};
        const double nr=pr*dr-pi*di, ni=pr*di+pi*dr;
        x-=(nr*qr+ni*qi)/norm;
        y-=(ni*qr-nr*qi)/norm;
    }
}

static uint32_t basin_pixel(Mf08Result result,int *valid)
{
    static const unsigned char roots[3][3]={
        {245,197,75}, {41,197,255}, {194,94,247}
    };
    *valid=(result.kind<=MF08_LOWER);
    if (result.kind==MF08_INVALID) return UINT32_C(0xff080c16);
    if (result.kind==MF08_SINGULAR) return UINT32_C(0xfff5f4f0);
    if (result.kind==MF08_UNRESOLVED) return UINT32_C(0xff394455);
    const unsigned char *color=roots[result.kind];
    const unsigned den=12+result.steps;
    unsigned r=(color[0]*12u+den/2)/den;
    unsigned g=(color[1]*12u+den/2)/den;
    unsigned b=(color[2]*12u+den/2)/den;
    return UINT32_C(0xff000000)|(r<<16)|(g<<8)|b;
}

uint32_t mf08_pixel(const Mf08Bank *bank,double x,double y,int alive,int *valid)
{
    return basin_pixel(mf08_classify(bank,x,y,alive),valid);
}

uint32_t mf08_halley_pixel(const Mf08Bank *bank,double x,double y,int alive,int *valid)
{
    return basin_pixel(mf08_halley_classify(bank,x,y,alive),valid);
}
