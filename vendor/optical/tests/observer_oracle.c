/* From the package root:
   cc -std=c11 -O2 -ffp-contract=off -Isrc tests/observer_oracle.c src/extra_views.c -lm -o observer_oracle
   ./observer_oracle */
#include "extra_views.h"
#include <complex.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <float.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr,"check failed at line %d: %s\n",__LINE__,#condition); exit(1); \
} } while (0)

static int survives(double complex z)
{
    for (unsigned i=0;i<64;++i) {
        z+=0.025*(z*z*z+conj(z));
        if (cabs(z)>22.0) return 0;
    }
    return 1;
}

static void test_gr(void)
{
    enum { side=1080, count=side*side };
    uint64_t hash=UINT64_C(14695981039346656037);
    unsigned population=0;
    unsigned byte=0;
    for (unsigned k=0;k<count;++k) {
        const unsigned row=k/side,col=k%side;
        const double x=-1.8+(col+.5)*(3.6/side), y=1.8-(row+.5)*(3.6/side);
        int valid=0;
        uint32_t value=gr_cubic_pixel(x,y,1,&valid);
        CHECK(valid);
        int survived=value==UINT32_C(0xff000000);
        CHECK(survived || value==UINT32_C(0xffffffff));
        /* The reference uses complex multiplication in place of the production
           real-coordinate recurrence. Check the entire sampled portrait. */
        CHECK(survived==survives((x+I*y)*(50.0/9.0)));
        population+=(unsigned)survived;
        byte|=(unsigned)survived<<(k%8);
        if (k%8==7) { hash=(hash^byte)*UINT64_C(1099511628211); byte=0; }
    }
    CHECK(population==273476 && hash==UINT64_C(0xb8dbdda44f02d925));
    int valid=1;
    CHECK(gr_cubic_pixel(1,0,0,&valid)==UINT32_C(0xff080c16) && !valid);
    CHECK(gr_cubic_pixel(NAN,0,1,&valid)==UINT32_C(0xff080c16) && !valid);
    CHECK(gr_cubic_pixel(DBL_MAX,0,1,&valid)==UINT32_C(0xffffffff) && valid);
    printf("GR_ORACLE=PASS PIXELS=%u SURVIVED=%u PACKED_MASK=%016" PRIx64 "\n", count,population,hash);
}

static void test_ph07(void)
{
    const uint64_t ticks[]={0,1,63,64,4095,4096,4097,8192,32768,100000,UINT64_C(4611686018427388927),UINT64_MAX};
    const double pi=acos(-1.0);
    unsigned pixels=0;
    for (unsigned j=0;j<sizeof(ticks)/sizeof(ticks[0]);++j) {
        uint64_t n=ticks[j];
        Ph07Bank bank=ph07_compile(n);
        const double t=(double)n/4096;
        /* The transient is below double precision after 40 decay times.
           Reducing the free-wave time by its integer period also gives an
           independent oracle at ticks far beyond the double integer range. */
        const double complex rate=1-I*pi;
        const double complex d=0.5*(t>40 ? 1.0 : 1.0-cexp(-t*rate))/rate;
        const double wtime=(double)(n%32768)/4096*pi/4;
        CHECK(cabs(d-(bank.dx+I*bank.dy))<2e-15);
        for (unsigned k=0;k<500;++k) {
            double x=(389*(int)k%1019-495)/93.0, y=(793*(int)k%727-321)/87.0;
            double complex sum=1+cexp(I*(2*pi*(x-creal(d))-wtime))+
                cexp(I*(2*pi*(y-cimag(d))-wtime));
            int gray=(int)floor(255.0*pow(cabs(sum)/3.0,2)+0.5);
            int valid;
            uint32_t actual=ph07_pixel(&bank,x,y,1,&valid);
            CHECK(valid && actual==(UINT32_C(0xff000000)|(uint32_t)gray*UINT32_C(0x010101)));
            ++pixels;
        }
    }
    Ph07Bank bank=ph07_compile(0);
    int valid;
    CHECK(ph07_pixel(&bank,0,0,1,&valid)==UINT32_C(0xffffffff) && valid);
    CHECK(ph07_pixel(&bank,1.0/3,-1.0/3,1,&valid)==UINT32_C(0xff000000) && valid);
    CHECK(ph07_pixel(&bank,0,INFINITY,1,&valid)==UINT32_C(0xff080c16) && !valid);
    CHECK(ph07_pixel(&bank,0,0,0,&valid)==UINT32_C(0xff080c16) && !valid);
    printf("PH07_ORACLE=PASS PHASOR_PIXELS=%u CLOCK_CASES=%zu\n",pixels,sizeof(ticks)/sizeof(ticks[0]));
}

int main(void)
{
    test_gr(); test_ph07();
    return 0;
}
