#include "placement.h"
#include "ccd_placement.h"

/* One pin per application-owned thread. Operator SMT siblings remain available
   to the OS; the two support cores each serve both members of their SMT pair. */
typedef struct { unsigned cpu; const char *role; } ThreadRole;
static const ThreadRole roles[] = {
    {CCD6_FIRST_OPERATOR_LP, "operator_1"}, {18, "operator_2"},
    {20, "operator_3"}, {22, "operator_4"},
    {24, "operator_5"}, {26, "operator_6"},
    {CCD6_PUBLISHER_LP, "sole_publisher"}, {CCD6_CSV_LP, "csv_writer"},
    {CCD6_GPU_LP, "gpu"}, {CCD6_GUI_LP, "gui"}
};

static volatile LONG quiet_trials;
static volatile LONG reported;

/* Bits 0..9 correspond to the role table; bit 16 marks the process report. */
void ccd6_quiet_trials(int on)
{
    InterlockedExchange(&quiet_trials, on != 0);
}

int ccd6_trials_quiet(void)
{
    return InterlockedCompareExchange(&quiet_trials, 0, 0) != 0;
}

static int show_confirmation(unsigned index)
{
    const LONG bit = (LONG)1 << index;
    const LONG previous = InterlockedOr(&reported, bit);
    return !(previous & bit) || !ccd6_trials_quiet();
}

int set_bind_process(void)
{
    if (!ccd32_bind_process()) return 0;
    if (!show_confirmation(16)) return 1;
    puts("PLACEMENT=PASS GROUP=0 PROCESS_MASK=0xffff0000 L3_BYTES=33554432 "
         "PHYSICAL_PAIRS=8 OPERATOR_CORES=6");
    for (size_t i = 0; i < sizeof(roles)/sizeof(roles[0]); ++i) {
        const unsigned cpu = roles[i].cpu;
        const unsigned core = (cpu - CCD6_FIRST_OPERATOR_LP)/2u;
        printf("ROLE=%s PHYSICAL_ORDINAL=%u LOGICAL_CPU=%u SMT_SIBLING=%u "
               "L1D_BYTES=%lu L2_BYTES=%lu\n",
               roles[i].role, 8u + core, cpu, cpu ^ 1u,
               (unsigned long)ccd32_private_l1_bytes[core],
               (unsigned long)ccd32_private_l2_bytes[core]);
    }
    return 1;
}

int set_pin(unsigned cpu)
{
    for (size_t i = 0; i < sizeof(roles)/sizeof(roles[0]); ++i) {
        if (roles[i].cpu != cpu) continue;
        if (!ccd32_bind_thread(cpu, roles[i].role)) return 0;
        if (show_confirmation((unsigned)i))
            printf("AFFINITY_CONFIRMED ROLE=%s GROUP=0 LOGICAL_CPU=%u\n", roles[i].role, cpu);
        return 1;
    }
    fprintf(stderr, "PLACEMENT=FAIL no assigned role on LP%u\n", cpu);
    return 0;
}
