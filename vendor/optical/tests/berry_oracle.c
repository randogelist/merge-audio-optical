/* Compare the reduced plaquette product to a loop of normalized, independently
   rephased two-component spinors. Build with the production qft.c and -lm. */
#include <complex.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "qft.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"failed line %d: %s\n",__LINE__,#x); exit(1); } } while (0)

static QftPoint chart(double x,double y)
{
    return (QftPoint){.wr=x,.wi=y,.spin_norm=sqrt(1+x*x+y*y),.alive=1};
}

static int oracle(const QftPoint *p,double *curvature)
{
    double complex state[4][2];
    for (int j=0;j<4;++j) {
        if (!p[j].alive) return 0;
        double complex w=p[j].wr+I*p[j].wi;
        double complex a=cexp(I*(0.21+j*j*0.127))/sqrt(1+pow(cabs(w),2));
        state[j][0]=a;state[j][1]=a*w;
    }
    double complex loop=1;
    for (int j=0;j<4;++j) {
        int k=(j+1)%4;
        double complex link=conj(state[j][0])*state[k][0]+conj(state[j][1])*state[k][1];
        if (cabs(link)<=1e-12) return 0;
        loop*=link/cabs(link);
    }
    *curvature=carg(loop)/0.0001;
    return 1;
}

static uint32_t random_state=1234567;
static double uniform(void)
{
    random_state=1664525*random_state+1013904223;
    return (random_state+0.5)/4294967296.0;
}

int main(void)
{
    QftPoint p[4];
    const double pi=acos(-1.0);
    double maximum_phase_error=0;
    for (int n=0;n<10000;++n) {
        for (int j=0;j<4;++j) {
            double angle=2*pi*uniform(),radius=sqrt(uniform());
            p[j]=chart(radius*cos(angle),radius*sin(angle));
        }
        double a,b,reverse;
        CHECK(qft_berry_curvature(p,p+1,p+2,p+3,&a) && oracle(p,&b));
        CHECK(qft_berry_curvature(p,p+3,p+2,p+1,&reverse));
        double error=fabs(remainder((a-b)*0.0001,2*pi));
        maximum_phase_error=fmax(maximum_phase_error,error);
        CHECK(error<1e-13);
        CHECK(fabs(remainder((a+reverse)*0.0001,2*pi))<1e-13);
    }
    for(int j=0;j<4;++j) qft_seed(&p[j],0.01*(j==1||j==2),0.01*(j>=2));
    int valid=0;
    double value=1;
    CHECK(qft_berry_curvature(p,p+1,p+2,p+3,&value) && value==0);
    CHECK(qft_berry_pixel(p,p+1,p+2,p+3,&valid)==UINT32_C(0xff202837) && valid);
    p[0].alive=0;
    CHECK(qft_berry_pixel(p,p+1,p+2,p+3,&valid)==UINT32_C(0xff080c16) && !valid);
    p[0]=chart(1,0);p[1]=chart(-1,0);
    CHECK(!qft_berry_curvature(p,p+1,p+2,p+3,&value));
    p[1]=chart(-1+1e-13,0);
    CHECK(!qft_berry_curvature(p,p+1,p+2,p+3,&value));
    p[1]=chart(-1+1e-10,0);
    CHECK(qft_berry_curvature(p,p+1,p+2,p+3,&value));
    p[0]=chart(0,0);p[1]=chart(0.5,0);p[2]=chart(0.5,0.5);p[3]=chart(0,0.5);
    CHECK(qft_berry_curvature(p,p+1,p+2,p+3,&value) && value>0);
    uint32_t warm=qft_berry_pixel(p,p+1,p+2,p+3,&valid);
    CHECK(valid && ((warm>>16)&255)>(warm&255));
    uint32_t cool=qft_berry_pixel(p,p+3,p+2,p+1,&valid);
    CHECK(valid && ((cool>>16)&255)<(cool&255));
    printf("BERRY_ORACLE=PASS GAUGE_REPHASED_CELLS=10000 MAX_PHASE_ERROR_RAD=%.4g\n",maximum_phase_error);
    return 0;
}
