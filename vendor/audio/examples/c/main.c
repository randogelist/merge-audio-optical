#include <audio_anchor.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { SIDE = 8 };

static void draw_frame(uint8_t pixels[SIDE * SIDE], unsigned phase)
{
    for (unsigned y = 0; y < SIDE; ++y) {
        for (unsigned x = 0; x < SIDE; ++x) {
            int dx = abs((int)((x * 32u + phase) & 255u) - 128);
            int dy = abs((int)((y * 32u + 2u * phase) & 255u) - 128);
            pixels[y * SIDE + x] = (uint8_t)(255 - (dx + dy) * 255 / 256);
        }
    }
}

static void set_le(uint8_t *dst, uint32_t value, size_t bytes)
{
    for (size_t i = 0; i < bytes; ++i) {
        dst[i] = (uint8_t)value;
        value >>= 8;
    }
}

static int write_wav_header(FILE *file, uint32_t rate, uint16_t channels)
{
    uint8_t header[44] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E',
                            'f','m','t',' ', 16,0,0,0, 1,0 };
    uint32_t bytes_per_second = rate * channels * 2u;
    set_le(header + 4, 36u + bytes_per_second, 4);
    set_le(header + 22, channels, 2);
    set_le(header + 24, rate, 4);
    set_le(header + 28, bytes_per_second, 4);
    set_le(header + 32, channels * 2u, 2);
    set_le(header + 34, 16, 2);
    header[36] = 'd'; header[37] = 'a'; header[38] = 't'; header[39] = 'a';
    set_le(header + 40, bytes_per_second, 4);
    return fwrite(header, 1, sizeof header, file) == sizeof header;
}

static int render_one_second(FILE *file, aa_renderer *renderer, int16_t *pcm,
                             int rate, int channels, int block_frames)
{
    uint8_t pixels[SIDE * SIDE];
    size_t capacity = (size_t)block_frames * (size_t)channels;
    if (!write_wav_header(file, (uint32_t)rate, (uint16_t)channels)) return 0;

    for (int first = 0; first < rate;) {
        unsigned phase = (unsigned)((uint64_t)first * 256u / (unsigned)rate);
        draw_frame(pixels, phase);
        if (aa_renderer_render_gray8(renderer, SIDE, pixels, sizeof pixels,
                                     pcm, capacity) != AA_OK) return 0;

        int count = block_frames < rate - first ? block_frames : rate - first;
        for (size_t i = 0; i < (size_t)count * (size_t)channels; ++i) {
            uint16_t s = (uint16_t)pcm[i];
            if (fputc((int)(s & 255u), file) == EOF || fputc((int)(s >> 8), file) == EOF)
                return 0;
        }
        first += count;
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        fprintf(stderr, "Usage: audio_anchor_demo [output.wav]\n");
        return 1;
    }
    const char *path = argc == 2 ? argv[1] : "visual.wav";
    int rate = aa_sample_rate(), channels = aa_channels(), block = aa_frames_per_block();
    if (rate <= 0 || channels <= 0 || channels > UINT16_MAX / 2 || block <= 0 ||
        (uint64_t)rate * (unsigned)channels * 2u > UINT32_MAX - 36u ||
        (size_t)block > SIZE_MAX / sizeof(int16_t) / (size_t)channels) {
        fputs("Unsupported output profile for PCM16 WAV.\n", stderr);
        return 1;
    }

    aa_renderer *renderer = aa_renderer_create();
    int16_t *pcm = malloc((size_t)block * (size_t)channels * sizeof *pcm);
    int success = 0;
    if (renderer && pcm) {
        FILE *file = fopen(path, "wb");
        if (file) {
            success = render_one_second(file, renderer, pcm, rate, channels, block);
            if (fclose(file) != 0) success = 0;
        }
    }
    free(pcm);
    aa_renderer_destroy(renderer);
    if (!success) {
        fprintf(stderr, "Could not render or write %s\n", path);
        return 1;
    }
    printf("Wrote %s (%d audio frames, %d Hz, %d channels).\n", path, rate, rate, channels);
    return 0;
}
