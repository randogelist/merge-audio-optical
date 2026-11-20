/* Build with a C11 compiler from the extracted package.
   cc -O2 -ffp-contract=off -Isrc tests/halley_oracle.c src/mf08.c -lm -o halley_oracle */
#include "mf08.h"
#include <complex.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void check(int ok,const char *message)
{
    if (!ok) {
        fprintf(stderr,"FAIL %s\n",message);
        exit(1);
    }
}

/* Direct, unreduced complex update using the first two derivatives of the
   polynomial in closed form; all ordinary reference seeds stay in range. */
static Mf08Result reference(double complex z,double a)
{
    const double b=1.0-a;
    const double complex pair=(-b+I*sqrt(4*b-b*b))/2;
    const double complex roots[]={1.0,pair,conj(pair)};
    for (unsigned n=0;;++n) {
        const double complex p=z*z*z-a*z*z-b;
        if (cabs(p)<=1e-10) {
            for (int j=0;j<3;++j) {
                if (cabs(z-roots[j])<=1e-8)
                    return (Mf08Result){(Mf08Class)j,n};
            }
        }
        const double complex d=3*z*z-2*a*z, dd=6*z-2*a;
        const double complex denom=2*d*d-p*dd;
        if (cabs(denom)<=2e-14) return (Mf08Result){MF08_SINGULAR,n};
        if (n==MF08_MAX_STEPS) return (Mf08Result){MF08_UNRESOLVED,n};
        z-=2*p*d/denom;
    }
}

static double denom_at(double x,double a)
{
    const double p=x*x*x-a*x*x-(1-a), d=3*x*x-2*a*x;
    return 2*d*d-p*(6*x-2*a);
}

static void check_seed(const Mf08Bank *bank,double x,double y)
{
    const Mf08Result h=mf08_halley_classify(bank,x,y,1);
    const Mf08Result r=reference(x+I*y,bank->a);
    if (h.kind!=r.kind || h.steps!=r.steps) {
        fprintf(stderr,"seed %.17g %+.17gi, got %d/%u expected %d/%u\n",
                x,y,h.kind,h.steps,r.kind,r.steps);
        exit(1);
    }
}

int main(void)
{
    Mf08Bank bank;
    check(mf08_compile(&bank),"bank");
    for (int iy=0;iy<93;++iy) {
        for (int ix=0;ix<107;++ix)
            check_seed(&bank,-1.8+(ix+.5)*3.6/107,-1.8+(iy+.5)*3.6/93);
    }
    check_seed(&bank,8.15,-32.0);
    check_seed(&bank,1e10,-1e10);
    Mf08Result h=mf08_halley_classify(&bank,0,0,1);
    check(h.kind==MF08_UNRESOLVED && h.steps==32,"critical zero is fixed");
    double lo=0, hi=bank.a;
    for (unsigned k=0;k<64;k++) {
        const double mid=(lo+hi)/2;
        if (denom_at(mid,bank.a)<0) lo=mid;
        else hi=mid;
    }
    h=mf08_halley_classify(&bank,(lo+hi)/2,0,1);
    check(h.kind==MF08_SINGULAR && h.steps==0,"finite pole");
    h=mf08_halley_classify(&bank,DBL_MAX,-DBL_MAX,1);
    check(h.kind==MF08_UNRESOLVED && h.steps==32,"extreme finite");
    int valid;
    check(mf08_halley_pixel(&bank,1,0,1,&valid)==UINT32_C(0xfff5c54b) && valid,"real root color");
    check(mf08_halley_pixel(&bank,bank.root_pair_re,bank.root_pair_im,1,&valid)
          ==UINT32_C(0xff29c5ff) && valid,"upper root color");
    check(mf08_halley_pixel(&bank,bank.root_pair_re,-bank.root_pair_im,1,&valid)
          ==UINT32_C(0xffc25ef7) && valid,"lower root color");
    check(mf08_halley_pixel(&bank,1,0,0,&valid)==UINT32_C(0xff080c16) && !valid,"dead seed");
    check(mf08_halley_pixel(&bank,0,NAN,1,&valid)==UINT32_C(0xff080c16) && !valid,"invalid seed");
    puts("HALLEY_ORACLE=PASS BASIN_AND_ITERATION_COUNTS=9953 CRITICAL_POLE_AND_EXTREME=PASS");
    return 0;
}
