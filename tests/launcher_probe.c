/* External Windows launcher regression helper. Link the unchanged paths.c:
   its wmain converts arguments and ccd6_append_utf8 supplies real share locks.
   No optical engine, GPU, window or audio device is created. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "paths.h"

static int bad_arguments(void)
{
    fputs("LAUNCHER_PROBE_ARGUMENTS=FAIL\n", stderr);
    return 2;
}

int ccd6_entry(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--help")) {
        puts("LAUNCHER_PROBE_MODE=help");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "--ui-check")) {
        if (argc != 3 || !*argv[2]) return bad_arguments();
        puts("LAUNCHER_PROBE_MODE=ui-check");
        printf("LAUNCHER_PROBE_UI_DIRECTORY=%s\n", argv[2]);
        return 0;
    }

    int scout = argc > 1 && !strcmp(argv[1], "--scout");
    const char *csv = NULL;
    unsigned csv_count = 0;
    int requested_status = 0;
    for (int i = scout ? 2 : 1; i < argc;) {
        const char *flag = argv[i++];
        if (scout && !strcmp(flag, "--quick")) continue;
        if (i == argc) return bad_arguments();
        const char *value = argv[i++];
        if (!strcmp(flag, "--csv")) {
            if (!*value) return bad_arguments();
            csv = value;
            ++csv_count;
        } else if (!strcmp(flag, "--probe-exit")) {
            char *end = NULL;
            errno = 0;
            long status = strtol(value, &end, 10);
            if (errno || end == value || *end || status < 0 || status > 255)
                return bad_arguments();
            requested_status = (int)status;
        } else return bad_arguments();
    }
    if (!csv) return bad_arguments();

    printf("LAUNCHER_PROBE_MODE=%s\n", scout ? "scout" : "normal");
    printf("LAUNCHER_PROBE_CSV_COUNT=%u\n", csv_count);
    printf("LAUNCHER_PROBE_CSV=%s\n", csv);
    fflush(stdout);
    FILE *file = ccd6_append_utf8(csv);
    if (!file) {
        fprintf(stderr, "LAUNCHER_PROBE_CSV_OPEN=FAIL ERRNO=%d DETAIL=%s\n",
                errno, strerror(errno));
        return 23;
    }
    int failed = fputs("launcher probe\r\n", file) == EOF;
    if (fclose(file)) failed = 1;
    if (failed) {
        fputs("LAUNCHER_PROBE_CSV_WRITE=FAIL\n", stderr);
        return 24;
    }
    puts("LAUNCHER_PROBE_CSV_OPEN=PASS");
    printf("LAUNCHER_PROBE_EXIT=%d\n", requested_status);
    return requested_status;
}
