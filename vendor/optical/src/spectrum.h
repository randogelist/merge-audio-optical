#ifndef QFT512_SPECTRUM_H
#define QFT512_SPECTRUM_H

typedef enum {
    PALETTE_ORIGINAL, PALETTE_EMBER, PALETTE_OCEAN, PALETTE_ICE_FIRE,
    PALETTE_GRAYSCALE, PALETTE_BINARY, PALETTE_COUNT
} PaletteMapping;

static inline const char *palette_label(PaletteMapping mapping)
{
    static const char *const names[PALETTE_COUNT]={
        "Original", "Ember", "Ocean", "Ice and fire", "Grayscale", "Binary"
    };
    return (unsigned)mapping<PALETTE_COUNT?names[mapping]:names[PALETTE_ORIGINAL];
}

/* UI values use integer slider units. Exposure is in tenths of a stop. */
typedef struct {
    int hue_degrees;
    int saturation_pct;
    int exposure_tenths;
    int contrast_pct;
    PaletteMapping mapping;
} Spectrum;

static inline Spectrum spectrum_default(void)
{
    return (Spectrum){0,100,0,100,PALETTE_ORIGINAL};
}

static inline int spectrum_equal(Spectrum a, Spectrum b)
{
    return a.hue_degrees==b.hue_degrees && a.saturation_pct==b.saturation_pct &&
           a.exposure_tenths==b.exposure_tenths && a.contrast_pct==b.contrast_pct && a.mapping==b.mapping;
}
#endif
