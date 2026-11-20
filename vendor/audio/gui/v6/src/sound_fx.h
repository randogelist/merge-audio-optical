#ifndef XY400_SOUND_FX_H
#define XY400_SOUND_FX_H

/* Stereo effects from FRAKTALFAKTUR QFT Native v0.3.36, at 48 kHz.
   Storage belongs to the playback thread, including both fixed delay lines. */
enum { SOUND_ECHO_FRAMES = 11520, SOUND_CHORUS_FRAMES = 2048 };

typedef struct {
    double previous_input, highpass, fir1, fir2, z1, z2;
} SoundCleanChannel;

typedef struct {
    float echo[SOUND_ECHO_FRAMES][2], chorus[SOUND_CHORUS_FRAMES][2];
    unsigned echo_pos, chorus_pos;
    double fx[4], cuts[4], phase_chorus, phase_pulse;
    double detector, gate_gain, low[2], held[2];
    int gate_open;
    unsigned hold_remaining;
    SoundCleanChannel clean[2];
} SoundFx;

void sound_fx_reset(SoundFx *state);
void sound_fx_process(SoundFx *state, const double fx[4], const double cuts[4],
                      double sample[2], double volume);

#endif
