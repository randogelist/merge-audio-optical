/* Integration test for read-only changes to the observation of a held orbit.
   Link to the real engine, placement and finite operator sources. */
#include "engine.h"
#include "placement.h"
#include "views.h"
#include "extra_views.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr,"failed at line %d: %s\n",__LINE__,#condition); exit(1); \
} } while (0)

static const LoopSpec orbit={17,95,0,0};
static const unsigned revision=1;

static int advance(SetEngine *engine,unsigned phase,unsigned units,unsigned kicks,
                   unsigned char *frame,size_t bytes,uint64_t *valid)
{
    return engine_advance(engine,revision,orbit,phase,units,kicks,frame,bytes,NULL,NULL,valid);
}

static uint64_t digest(const unsigned char *frame,size_t bytes)
{
    uint64_t hash=UINT64_C(14695981039346656037);
    for (size_t k=0;k<bytes;++k) hash=(hash^frame[k])*UINT64_C(1099511628211);
    return hash;
}

static int cancel_on_second_poll(void *data)
{
    unsigned *calls=data;
    ++*calls;
    return *calls>=2;
}

static void test_grid(unsigned side)
{
    const size_t bytes=(size_t)side*side*4;
    unsigned char *held=malloc(bytes),*next=malloc(bytes),*basin=malloc(bytes),*out=malloc(bytes);
    CHECK(held && next && basin && out);
    uint64_t held_valid,next_valid,valid,basin_valid;
    SetEngine *engine=engine_open(side);
    CHECK(engine);
    CHECK(advance(engine,0,0,1,out,bytes,&valid)==1);
    CHECK(advance(engine,0,64,1,held,bytes,&held_valid)==1);
    CHECK(advance(engine,64,32,2,next,bytes,&next_valid)==1);
    engine_close(engine);

    engine=engine_open(side);
    CHECK(engine);
    CHECK(engine_reobserve(engine,out,bytes,NULL,NULL,&valid)==-1);
    CHECK(advance(engine,0,0,1,out,bytes,&valid)==1);
    CHECK(advance(engine,0,64,1,out,bytes,&valid)==1);
    CHECK(valid==held_valid && memcmp(out,held,bytes)==0);

    engine_set_view(engine,VIEW_MF08);
    CHECK(engine_reobserve(engine,out,bytes-1,NULL,NULL,&valid)==-1);
    memset(out,0xc3,bytes);
    unsigned calls=0;
    CHECK(engine_reobserve(engine,out,bytes,cancel_on_second_poll,&calls,&valid)==0);
    CHECK(calls>=2);
    for (size_t k=0;k<bytes;k++) CHECK(out[k]==0xc3);
    CHECK(engine_reobserve(engine,basin,bytes,NULL,NULL,&basin_valid)==1);
    CHECK(basin_valid>0 && basin_valid<=(uint64_t)side*side && memcmp(basin,held,bytes)!=0);
    CHECK(engine_reobserve(engine,out,bytes,NULL,NULL,&valid)==1);
    CHECK(valid==basin_valid && memcmp(out,basin,bytes)==0);

    engine_set_view(engine,VIEW_QFT);
    CHECK(engine_reobserve(engine,out,bytes,NULL,NULL,&valid)==1);
    CHECK(valid==held_valid && memcmp(out,held,bytes)==0);
    /* Compare all observers at the same held phase, then restore the first. */
    uint64_t hashes[VIEW_COUNT]={digest(held,bytes),digest(basin,bytes)};
    for (int view=VIEW_GR;view<VIEW_COUNT;++view) {
        engine_set_view(engine,view);
        CHECK(engine_reobserve(engine,out,bytes,NULL,NULL,&valid)==1 && valid>0);
        hashes[view]=digest(out,bytes);
        for (int old=0;old<view;++old) CHECK(hashes[old]!=hashes[view]);
        CHECK(engine_reobserve(engine,basin,bytes,NULL,NULL,&basin_valid)==1);
        CHECK(valid==basin_valid && memcmp(out,basin,bytes)==0);
    }
    engine_set_view(engine,VIEW_QFT);
    CHECK(engine_reobserve(engine,out,bytes,NULL,NULL,&valid)==1);
    CHECK(valid==held_valid && memcmp(out,held,bytes)==0);
    /* Carry one of the new views across a step; verify both are deterministic
       on its destination before comparing the orbit with uninterrupted QFT. */
    engine_set_view(engine,VIEW_HALLEY);
    CHECK(engine_reobserve(engine,basin,bytes,NULL,NULL,&valid)==1);
    CHECK(advance(engine,64,32,2,out,bytes,&valid)==1);
    CHECK(valid>0 && memcmp(out,basin,bytes)!=0);
    CHECK(engine_reobserve(engine,basin,bytes,NULL,NULL,&basin_valid)==1);
    CHECK(basin_valid==valid && memcmp(basin,out,bytes)==0);
    engine_set_view(engine,VIEW_BERRY);
    CHECK(engine_reobserve(engine,out,bytes,NULL,NULL,&valid)==1 && valid>0);
    CHECK(digest(out,bytes)!=hashes[VIEW_BERRY]);
    CHECK(engine_reobserve(engine,basin,bytes,NULL,NULL,&basin_valid)==1);
    CHECK(basin_valid==valid && memcmp(basin,out,bytes)==0);
    engine_set_view(engine,VIEW_QFT);
    CHECK(engine_reobserve(engine,out,bytes,NULL,NULL,&valid)==1);
    CHECK(valid==next_valid && memcmp(out,next,bytes)==0);
    printf("OBSERVATION_CHECK=pass SIDE=%u PIXELS=%" PRIu64,side,(uint64_t)side*side);
    for (int view=0;view<VIEW_COUNT;++view)
        printf(" %s=%016" PRIx64,view_label(view),hashes[view]);
    printf(" NEXT_QFT=%016" PRIx64 "\n",digest(next,bytes));
    engine_close(engine);
    free(held);free(next);free(basin);free(out);
}

/* A zero-radius QFT loop keeps all seed coordinates fixed. PH07 reads
   elapsed contour time even when another view was selected during a lap. */
static void test_absolute_time(void)
{
    enum { side=114, pixels=side*side };
    const LoopSpec fixed={0,0,0,0};
    uint32_t *out=malloc(pixels*sizeof(*out));
    SetEngine *engine=engine_open(side);
    uint64_t valid=0;
    const size_t bytes=pixels*sizeof(*out);
    CHECK(out && engine);
    for (unsigned n=0;n<=2*LOOP_PHASE_PER_LAP;n+=256) {
        engine_set_view(engine,VIEW_GR);
        unsigned start=n?(n-256)%LOOP_PHASE_PER_LAP:0;
        CHECK(engine_advance(engine,1,fixed,start,n?256:0,1,(unsigned char*)out,bytes,NULL,NULL,&valid)==1);
        if (n==0 || n%LOOP_PHASE_PER_LAP==0 || n==LOOP_PHASE_PER_LAP+256) {
            engine_set_view(engine,VIEW_PH07);
            CHECK(engine_reobserve(engine,(unsigned char*)out,bytes,NULL,NULL,&valid)==1);
            CHECK(valid==pixels);
            Ph07Bank bank=ph07_compile(n);
            for (unsigned i=0;i<pixels;++i) {
                double x=-1.8+(i%side+.5)*(3.6/side);
                double y=1.8-(i/side+.5)*(3.6/side);
                int ok;
                CHECK(out[i]==ph07_pixel(&bank,x,y,1,&ok) && ok);
            }
        }
    }
    /* Resetting the orbit is the sole operation that resets this clock. */
    CHECK(engine_advance(engine,2,fixed,0,0,1,(unsigned char*)out,bytes,NULL,NULL,&valid)==1);
    Ph07Bank seed=ph07_compile(0);
    int ok;
    CHECK(out[0]==ph07_pixel(&seed,-1.8+.5*(3.6/side),1.8-.5*(3.6/side),1,&ok) && ok);
    engine_close(engine);
    free(out);
    puts("HELD_CLOCK_CHECK=pass LAPS=2");
}

int main(void)
{
    CHECK(set_bind_process());
    ccd6_quiet_trials(1);
    test_grid(114);
    test_grid(1080);
    test_absolute_time();
    return 0;
}
