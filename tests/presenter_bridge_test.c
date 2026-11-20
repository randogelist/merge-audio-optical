#include "bridge.h"
#include "audio_output.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "presenter_bridge_test:%d: %s\n", __LINE__, #expr); return 0; \
} } while (0)

struct FractalPresenter { int identity; };
static FractalPresenter first = {1}, second = {2};
static int window_token;

static struct {
    FractalPresenter *opened, *passed_presenter;
    void *passed_window;
    int passed_width, passed_height;
    const unsigned char *passed_pixels;
    size_t passed_bytes;
    uint64_t *passed_hash;
    long long *passed_qpc;
    int set_result, upload_result, draw_result;
    uint64_t hash;
    long long qpc, published_qpc;
    unsigned opens, sets, uploads, draws, closes, pushes, faults;
    uint8_t published[OA_GRID_PIXELS];
    char fault[80];
} mock;

FractalPresenter *presenter_open(void *window, int width, int height)
{
    ++mock.opens;
    mock.passed_window = window;
    mock.passed_width = width;
    mock.passed_height = height;
    return mock.opened;
}

int presenter_set_side(FractalPresenter *p, int width, int height)
{
    ++mock.sets;
    mock.passed_presenter = p;
    mock.passed_width = width;
    mock.passed_height = height;
    return mock.set_result;
}

int presenter_upload(FractalPresenter *p, const unsigned char *pixels,
                     size_t bytes, uint64_t *hash)
{
    ++mock.uploads;
    mock.passed_presenter = p;
    mock.passed_pixels = pixels;
    mock.passed_bytes = bytes;
    mock.passed_hash = hash;
    if (hash && mock.upload_result == 1) *hash = mock.hash;
    return mock.upload_result;
}

int presenter_draw(FractalPresenter *p, long long *accepted_qpc)
{
    ++mock.draws;
    mock.passed_presenter = p;
    mock.passed_qpc = accepted_qpc;
    if (accepted_qpc) *accepted_qpc = mock.draw_result == 1 ? mock.qpc : 0;
    return mock.draw_result;
}

void presenter_close(FractalPresenter *p)
{
    ++mock.closes;
    mock.passed_presenter = p;
}

void oa_output_push(const uint8_t gray[OA_GRID_PIXELS], long long accepted_qpc)
{
    ++mock.pushes;
    memcpy(mock.published, gray, sizeof mock.published);
    mock.published_qpc = accepted_qpc;
}

void oa_output_fault(const char *reason)
{
    ++mock.faults;
    snprintf(mock.fault, sizeof mock.fault, "%s", reason);
}

static FractalPresenter *start(int enabled, int side)
{
    memset(&mock, 0, sizeof mock);
    mock.opened = &first;
    mock.set_result = mock.upload_result = mock.draw_result = 1;
    mock.hash = UINT64_C(0x8abc123456789def);
    mock.qpc = 987654321;
    oa_bridge_begin(enabled);
    return oa_presenter_open(&window_token, side, side);
}

static int uniform(unsigned value)
{
    for (unsigned i = 0; i < OA_GRID_PIXELS; ++i)
        if (mock.published[i] != value) return 0;
    return 1;
}

static int pass_through(void)
{
    FractalPresenter *p = start(0, 8);
    CHECK(p == &first && mock.opens == 1);
    CHECK(mock.passed_window == &window_token && mock.passed_width == 8 && mock.passed_height == 8);
    mock.set_result = 0;
    CHECK(oa_presenter_set_side(p, 7, 12) == 0);
    CHECK(mock.sets == 1 && mock.passed_presenter == p && mock.passed_width == 7 && mock.passed_height == 12);
    mock.set_result = 1;
    CHECK(oa_presenter_set_side(p, 4, 4) == 1);
    CHECK(mock.sets == 2 && mock.passed_width == 4 && mock.passed_height == 4);

    unsigned char pixels[4*4*4] = {0};
    uint64_t hash = 123;
    mock.upload_result = 0;
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 0);
    CHECK(hash == 123 && mock.uploads == 1 && mock.passed_presenter == p);
    CHECK(mock.passed_pixels == pixels && mock.passed_bytes == sizeof pixels && mock.passed_hash == &hash);
    mock.upload_result = 1;
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    CHECK(hash == mock.hash && mock.uploads == 2);
    long long accepted = -7;
    for (int status = -1; status <= 1; ++status) {
        mock.draw_result = status;
        CHECK(oa_presenter_draw(p, &accepted) == status);
        CHECK(mock.passed_presenter == p && mock.passed_qpc == &accepted);
        CHECK(accepted == (status == 1 ? mock.qpc : 0));
    }
    CHECK(mock.draws == 3 && mock.pushes == 0 && mock.faults == 0);
    oa_presenter_close(p);
    CHECK(mock.closes == 1 && mock.passed_presenter == p);
    mock.opened = NULL;
    CHECK(oa_presenter_open(&window_token, 9, 10) == NULL);
    CHECK(mock.opens == 2 && mock.passed_width == 9 && mock.passed_height == 10);
    return 1;
}

static int publish_after_acceptance(void)
{
    FractalPresenter *p = start(1, 8);
    unsigned char pixels[8*8*4];
    uint64_t hash = 0;
    long long accepted = 0;
    memset(pixels, 31, sizeof pixels);
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    CHECK(hash == mock.hash && mock.pushes == 0);
    /* The upload's caller immediately reuses its storage. */
    memset(pixels, 190, sizeof pixels);
    mock.draw_result = 0;
    CHECK(oa_presenter_draw(p, &accepted) == 0 && mock.pushes == 0);
    mock.draw_result = -1;
    CHECK(oa_presenter_draw(p, &accepted) == -1 && mock.pushes == 0);
    mock.draw_result = 1;
    CHECK(oa_presenter_draw(p, &accepted) == 1);
    CHECK(mock.pushes == 1 && uniform(31) && mock.published_qpc == mock.qpc);
    mock.qpc += 100;
    CHECK(oa_presenter_draw(p, &accepted) == 1);
    CHECK(oa_presenter_draw(p, &accepted) == 1);
    CHECK(mock.pushes == 1 && mock.faults == 0);
    return 1;
}

static int upload_failures_and_replacement(void)
{
    FractalPresenter *p = start(1, 8);
    unsigned char old_pixels[8*8*4], new_pixels[8*8*4];
    memset(old_pixels, 27, sizeof old_pixels);
    memset(new_pixels, 201, sizeof new_pixels);
    uint64_t hash = 0;
    long long accepted = 0;
    mock.upload_result = 0;
    CHECK(oa_presenter_upload(p, new_pixels, sizeof new_pixels, &hash) == 0);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 0);
    mock.upload_result = 1;
    CHECK(oa_presenter_upload(p, old_pixels, sizeof old_pixels, &hash) == 1);
    mock.upload_result = 0;
    CHECK(oa_presenter_upload(p, new_pixels, sizeof new_pixels, &hash) == 0);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 1 && uniform(27));

    mock.upload_result = 1;
    CHECK(oa_presenter_upload(p, old_pixels, sizeof old_pixels, &hash) == 1);
    mock.draw_result = 0;
    CHECK(oa_presenter_draw(p, &accepted) == 0 && mock.pushes == 1);
    CHECK(oa_presenter_upload(p, new_pixels, sizeof new_pixels, &hash) == 1);
    mock.draw_result = 1;
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 2 && uniform(201));
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 2);
    CHECK(mock.faults == 0);
    return 1;
}

static int shape_changes(void)
{
    FractalPresenter *p = start(1, 8);
    unsigned char pixels[8*8*4];
    memset(pixels, 63, sizeof pixels);
    uint64_t hash = 0;
    long long accepted = 0;
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    mock.set_result = 0;
    CHECK(oa_presenter_set_side(p, 4, 4) == 0);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 1 && uniform(63));
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    mock.set_result = 1;
    CHECK(oa_presenter_set_side(p, 4, 4) == 1);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 1);
    memset(pixels, 132, sizeof pixels);
    CHECK(oa_presenter_upload(p, pixels, 4*4*4, &hash) == 1);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 2 && uniform(132));
    CHECK(mock.faults == 0);

    /* An impossible raster accepted by a mock still preserves the original
       return code, but invalidates the audio candidate and reports the fault. */
    CHECK(oa_presenter_upload(p, pixels, 4*4*4, &hash) == 1);
    CHECK(oa_presenter_upload(p, pixels, 1, &hash) == 1);
    CHECK(mock.faults == 1 && !strcmp(mock.fault, "invalid accepted optical raster"));
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 2);
    return 1;
}

static int disabled_and_lifecycle(void)
{
    FractalPresenter *p = start(0, 8);
    unsigned char pixels[8*8*4];
    memset(pixels, 112, sizeof pixels);
    uint64_t hash = 0;
    long long accepted = 0;
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    CHECK(oa_presenter_draw(p, &accepted) == 1);
    CHECK(oa_presenter_upload(p, NULL, 7, &hash) == 1);
    CHECK(oa_presenter_draw(p, &accepted) == 1);
    CHECK(mock.pushes == 0 && mock.faults == 0);

    p = start(1, 8);
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    /* Unrelated presenters cannot overwrite or publish the owned candidate. */
    CHECK(oa_presenter_set_side(&second, 4, 4) == 1);
    CHECK(oa_presenter_upload(&second, NULL, 7, &hash) == 1);
    CHECK(oa_presenter_draw(&second, &accepted) == 1 && mock.pushes == 0);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 1 && uniform(112));
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    oa_presenter_close(p);
    CHECK(mock.closes == 1 && mock.passed_presenter == p);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 1);

    mock.opened = &second;
    p = oa_presenter_open(&window_token, 8, 8);
    CHECK(p == &second);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 1);
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    oa_bridge_begin(1);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 1);
    p = oa_presenter_open(&window_token, 8, 8);
    CHECK(oa_presenter_upload(p, pixels, sizeof pixels, &hash) == 1);
    CHECK(oa_presenter_draw(p, &accepted) == 1 && mock.pushes == 2 && uniform(112));
    CHECK(mock.faults == 0);
    oa_presenter_close(p);
    CHECK(mock.closes == 2);
    return 1;
}

int main(void)
{
    if (!pass_through() || !publish_after_acceptance() ||
        !upload_failures_and_replacement() || !shape_changes() ||
        !disabled_and_lifecycle()) return EXIT_FAILURE;
    puts("PRESENTER_BRIDGE_TEST=PASS");
    return EXIT_SUCCESS;
}
