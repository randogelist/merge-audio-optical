/* Adaptive neutral QFT kick along an ordered complex-time contour.
   This code specializes the real algebra at q=1/3 and epsilon=sqrt(2/3).
   Binary64 orbit uses the legacy order for the coefficients, complex products
   and quotient. Compute U=conj(z-1)*z in the reduced tangent readout. Use the
   accepted F in the quotient rule. Rejected points are terminal within the
   current sequence. Each displayed color reads a single time boundary. */
#include "qft.h"
#include <math.h>
#include <complex.h>

void qft_compile(QftBank *bank,double step_re,double step_im)
{
    const double q=1.0/3.0, root=sqrt(1.0-q), base=sqrt(q)/sqrt(1.0-q*q);
    const double eps=sqrt(2.0/3.0), er=eps*step_re, ei=eps*step_im;
    *bank=(QftBank){.ar=er*root,.ai=ei*root,.br=er*base,.bi=ei*base,
                    .cr=er/root,.ci=ei/root};
}

void qft_seed(QftPoint *point,double x,double y)
{
    *point=(QftPoint){.x=x,.y=y,.spin_norm=1,.alive=isfinite(x)&&isfinite(y)};
}

_Static_assert(sizeof(QftBlock)*QFT_TILE_SEEDS==8192,
               "one 512-dimensional tangent table occupies 8192 bytes");

void qft_build_block(QftPoint *point,const QftBank *bank,QftBlock *block)
{
    *block=(QftBlock){0};
    if (!point->alive) return;

    const double x=point->x, y=point->y, gx=x-1.0;
    if (bank->cr==0.0 && bank->ci==0.0) {
        block->pr=1.0;
        return;
    }

    const double complex z=x+I*y, g=gx+I*y, cg=conj(g);
    const int real_step=(bank->ci==0.0);
    const double complex a=bank->ar+I*bank->ai;
    const double complex b=bank->br+I*bank->bi;
    const double complex c=bank->cr+I*bank->ci;
    /* Match the archive's real-scalar branch on the real time axis. */
    const double complex den=real_step ? 1.0-(bank->cr*cg)*z : 1.0-(c*cg)*z;
    const double dr=creal(den), di=cimag(den), d2=dr*dr+di*di;
    if (!isfinite(d2) || d2<1e-18) {
        point->alive=0;
        return;
    }
    const double complex num=real_step
        ? (z+bank->ar*g)-((bank->br*cg)*z)*z
        : (z+a*g)-((b*cg)*z)*z;
    const double complex value=num/den;
    const double x1=creal(value), y1=cimag(value), ar=x1-1.0;
    if (!isfinite(x1) || !isfinite(y1) || ar*ar+y1*y1>144.0) {
        point->alive=0;
        return;
    }

    /* p=(1+A-2*B*U+C*F*conj(g))/D, s=z*(C*F-B*z)/D. */
    const double ur=gx*x+y*y, ui=-y;
    if (real_step) {
        const double pr=1.0+bank->ar-2.0*bank->br*ur+bank->cr*(x1*gx+y1*y);
        const double pi=-2.0*bank->br*ui+bank->cr*(y1*gx-x1*y);
        const double vr=bank->cr*x1-bank->br*x, vi=bank->cr*y1-bank->br*y;
        const double sr=x*vr-y*vi, si=x*vi+y*vr;
        const double twice_pi=2.0*(pi*dr-pr*di)/d2;
        *block=(QftBlock){.pr=(pr*dr+pi*di)/d2,.pi=0.5*twice_pi,
                          .sr=(sr*dr+si*di)/d2,.si=(si*dr-sr*di)/d2};
    } else {
        const double complex u=ur+I*ui;
        const double complex p=((1.0+a)-2.0*b*u+(c*value)*cg)/den;
        const double complex v=(z*(c*value-b*z))/den;
        *block=(QftBlock){.pr=creal(p),.pi=cimag(p),.sr=creal(v),.si=cimag(v)};
    }
    point->x=x1;
    point->y=y1;
}

void qft_apply_block(QftPoint *point,const QftBlock *block)
{
    if (!point->alive || (block->pr==1.0 && block->pi==0.0 && block->sr==0.0 && block->si==0.0)) return;
    const double twice_pi=2.0*block->pi;
    const double kr=point->kr+twice_pi*block->si;
    const double ki=point->ki-twice_pi*block->sr;
    const double magnitude=hypot(kr,ki);
    if (!isfinite(magnitude)) {
        point->alive=0;
        return;
    }
    point->kr=kr;
    point->ki=ki;
    const double inv=1.0/(1.0+magnitude);
    point->wr=kr*inv;
    point->wi=ki*inv;
    point->spin_norm=sqrt(1.0+point->wr*point->wr+point->wi*point->wi);
}

static uint32_t channel(double hue,double offset,double brightness)
{
    double x=hue+offset;
    x-=floor(x);
    const double wave=fmin(1.0,fmax(0.0,fabs(6.0*x-3.0)-1.0));
    return (uint32_t)floor(255.0*brightness*((1.0-.88)+.88*wave)+.5);
}

/* Numerator of the normalized spinor overlap in the bounded chart. */
static inline void spinor_link(const QftPoint *a,const QftPoint *b,double *lr,double *li)
{
    *lr=1.0+a->wr*b->wr+a->wi*b->wi;
    *li=a->wr*b->wi-a->wi*b->wr;
}

uint32_t qft_pixel(const QftPoint *sw,const QftPoint *se,
                   const QftPoint *ne,const QftPoint *nw,int *valid)
{
    const QftPoint *q[4]={sw,se,ne,nw};
    const uint32_t dark=UINT32_C(0xff080c16);
    *valid=0;
    if(!sw->alive||!se->alive||!ne->alive||!nw->alive) return dark;
    double hr=1.0, hi=0.0;
    for(unsigned j=0;j<4;j++){
        const QftPoint *a=q[j],*b=q[(j+1u)&3u];
        /* Normalizing the spinors matters for the 1e-12 link admission test.
           The same positive norms cancel out of the admitted unit phase. */
        double lr,li;
        spinor_link(a,b,&lr,&li);
        const double length=hypot(lr,li);
        if(!(length>1e-12*(a->spin_norm*b->spin_norm))) return dark;
        const double re=lr/length,im=li/length;
        const double hnew=hr*re-hi*im;
        hi=hr*im+hi*re;
        hr=hnew;
    }
    const double hn=hypot(hr,hi);
    if(!(hn>1e-12) || !isfinite(hn)) return dark;
    hr/=hn; hi/=hn;
    const double re=sw->wr*hr-sw->wi*hi, im=sw->wr*hi+sw->wi*hr;
    const double mag=hypot(re,im);
    if(!isfinite(mag)) return dark;
    *valid=1;
    if(mag<=1e-15) return UINT32_C(0xff090b0e);
    const double hue=atan2(im,re)/6.283185307179586476925286766559+.5;
    const double bright=.065+.925*(-expm1(-4.0*mag));
    return UINT32_C(0xff000000) | (channel(hue,0,bright)<<16) |
           (channel(hue,2.0/3.0,bright)<<8) | channel(hue,1.0/3.0,bright);
}

int qft_berry_curvature(const QftPoint *sw,const QftPoint *se,
                        const QftPoint *ne,const QftPoint *nw,double *value)
{
    if (!sw->alive || !se->alive || !ne->alive || !nw->alive) return 0;
    const QftPoint *corner[4]={sw,se,ne,nw};
    double hr=1.0, hi=0.0;
    for (unsigned j=0;j<4;++j) {
        const QftPoint *a=corner[j],*b=corner[(j+1u)&3u];
        double lr,li;
        spinor_link(a,b,&lr,&li);
        const double limit=1e-12*(a->spin_norm*b->spin_norm);
        /* At a normal link the real component alone certifies admission.
           Borderline links use the same full norm test as the QFT readout. */
        if (!(fabs(lr)>limit) && !(hypot(lr,li)>limit)) return 0;
        const double new_re=hr*lr-hi*li;
        hi=hr*li+hi*lr;
        hr=new_re;
    }
    /* Positive link normalizers cancel out of arg. For generated w, |w|<=1
       and admitted raw link lengths exceed 1e-12; four factors remain safely
       within the binary64 exponent range. */
    if (!isfinite(hr) || !isfinite(hi) || (hr==0.0 && hi==0.0)) return 0;
    *value=atan2(hi,hr)/(0.01*0.01);
    return 1;
}

uint32_t qft_berry_pixel(const QftPoint *sw,const QftPoint *se,
                         const QftPoint *ne,const QftPoint *nw,int *valid)
{
    double curvature;
    *valid=qft_berry_curvature(sw,se,ne,nw,&curvature);
    if (!*valid) return UINT32_C(0xff080c16);
    const double magnitude=fabs(curvature);
    const double t=magnitude/(0.01+magnitude);
    /* Slate for zero, amber for positive curvature, cyan for negative. */
    const int warm=curvature>=0.0;
    const uint32_t r=(uint32_t)(32.5+t*((warm?255:29)-32));
    const uint32_t g=(uint32_t)(40.5+t*((warm?181:213)-40));
    const uint32_t b=(uint32_t)(55.5+t*((warm?55:248)-55));
    return UINT32_C(0xff000000)|(r<<16)|(g<<8)|b;
}
