/* C port of visual_sound_effects.hpp (v0.3.16), visual_sound_cuts.hpp
   (v0.3.17) and visual_sound_clean.hpp (v0.3.33), from the user's
   FRAKTALFAKTUR_QFT_STRUCTURE_NATIVE_v0_3_36 distribution. */
#include "sound_fx.h"
#include <math.h>
#include <string.h>

#define TAU 6.2831853071795864769

static double clamp(double x, double low, double high)
{
    return x < low ? low : (x > high ? high : x);
}

void sound_fx_reset(SoundFx *s)
{
    memset(s, 0, sizeof *s);
    s->gate_gain = 1.0;
    s->gate_open = 1;
}

static double chorus_at(const SoundFx *s, unsigned channel, double delay)
{
    double at = s->chorus_pos + (double)SOUND_CHORUS_FRAMES - delay;
    if (at >= SOUND_CHORUS_FRAMES) at -= SOUND_CHORUS_FRAMES;
    const unsigned i = (unsigned)at, j = (i + 1u) % SOUND_CHORUS_FRAMES;
    const double fraction = at - i;
    return (1.0 - fraction) * s->chorus[i][channel] + fraction * s->chorus[j][channel];
}

static void effects(SoundFx *s, double v[2])
{
    const double echo = s->fx[0], chorus = s->fx[1], drive = s->fx[2], pulse = s->fx[3];
    const double dry[2] = {clamp(v[0], -1, 1), clamp(v[1], -1, 1)};
    const double delayed[2] = {s->echo[s->echo_pos][0], s->echo[s->echo_pos][1]};

    /* Delay lines keep the dry history even when the wet controls are zero. */
    for (unsigned ch = 0; ch < 2; ++ch) {
        s->echo[s->echo_pos][ch] = (float)clamp(dry[ch] + .61 * echo * delayed[1-ch], -1, 1);
        if (echo > 0) {
            const double wet = .47 * echo;
            v[ch] = v[ch] * (1.0 - .20 * wet) + wet * delayed[ch];
        }
    }
    s->echo_pos = (s->echo_pos + 1u) % SOUND_ECHO_FRAMES;
    if (chorus > 0) {
        const double wet = .54 * chorus;
        v[0] = v[0] * (1.0 - .32 * wet) + wet * chorus_at(s, 0, 785. + 245. * sin(s->phase_chorus));
        v[1] = v[1] * (1.0 - .32 * wet) + wet * chorus_at(s, 1, 790. + 245. * cos(s->phase_chorus));
    }
    s->chorus[s->chorus_pos][0] = (float)dry[0];
    s->chorus[s->chorus_pos][1] = (float)dry[1];
    s->chorus_pos = (s->chorus_pos + 1u) % SOUND_CHORUS_FRAMES;
    s->phase_chorus += TAU * .71 / 48000.;
    if (s->phase_chorus >= TAU) s->phase_chorus -= TAU;
    if (drive > 0) {
        const double strength = 1 + 8 * drive, attenuation = 1 + 1.8 * drive;
        for (unsigned ch=0; ch<2; ++ch) v[ch] = tanh(strength * v[ch]) / attenuation;
    }
    if (pulse > 0) {
        const double factor = 1.0 - .82 * pulse * (.5 + .5 * sin(s->phase_pulse));
        v[0] *= factor;
        v[1] *= factor;
    }
    s->phase_pulse += TAU * (3.0 + 9.0 * pulse) / 48000.;
    if (s->phase_pulse >= TAU) s->phase_pulse -= TAU;
    if (echo || chorus || drive || pulse) {
        v[0] = clamp(v[0], -1, 1);
        v[1] = clamp(v[1], -1, 1);
    }
}

static void cuts(SoundFx *s, double v[2])
{
    const double gate = s->cuts[0], snap = s->cuts[1], bits = s->cuts[2], hold = s->cuts[3];
    if (!gate && !snap && !bits && !hold) return;
    for (unsigned ch = 0; ch < 2; ++ch) {
        if (snap > 0) {
            s->low[ch] += (v[ch] - s->low[ch]) * .11;
            v[ch] += 1.35 * snap * (v[ch] - s->low[ch]);
        } else s->low[ch] = 0;
    }
    if (gate > 0) {
        const double peak = fmax(fabs(v[0]), fabs(v[1]));
        s->detector += (peak - s->detector) * (peak > s->detector ? .038 : .00095);
        const double threshold = .002 + .030 * gate * gate;
        if (s->detector >= threshold) s->gate_open = 1;
        else if (s->detector < .62 * threshold) s->gate_open = 0;
        s->gate_gain += (s->gate_open - s->gate_gain) * (s->gate_open ? .058 : .032 + .14 * gate);
        const double gain = 1.0 - gate * (1.0 - s->gate_gain);
        v[0] *= gain;
        v[1] *= gain;
    } else {
        s->gate_open = 1;
        s->gate_gain = 1;
        s->detector = 0;
    }
    if (bits > 0) {
        const int depth = 14 - (int)lround(10.0 * bits);
        const double steps = (double)((1u << depth) - 1u);
        for (unsigned ch = 0; ch < 2; ++ch) {
            const double quant = nearbyint(clamp(v[ch],-1,1)*steps) / steps;
            v[ch] += (quant - v[ch]) * (.94 * bits);
        }
    }
    if (hold > 0) {
        const unsigned period = 1u + (unsigned)lround(31.0 * hold * hold);
        if (!s->hold_remaining) {
            s->held[0] = v[0];
            s->held[1] = v[1];
            s->hold_remaining = period - 1u;
        } else --s->hold_remaining;
        if (period > 1)
            for (unsigned ch = 0; ch < 2; ++ch) v[ch] += (s->held[ch] - v[ch]) * (.96 * hold);
    } else s->hold_remaining = 0;
    v[0] = clamp(v[0],-1,1);
    v[1] = clamp(v[1],-1,1);
}

static double clean(SoundCleanChannel *s, double x)
{
    const double damping = sqrt(3.) / sqrt(8.);
    const double b0 = .25 / (1. + damping), b1 = .50 / (1. + damping);
    const double a1 = -1. / (1. + damping), a2 = (1. - damping) / (1. + damping);
    if (!isfinite(x)) {
        memset(s, 0, sizeof *s);
        return 0;
    }
    const double high = x - s->previous_input + .998430438 * s->highpass;
    s->previous_input = x;
    s->highpass = high;
    const double smooth = .25 * high + .5 * s->fir1 + .25 * s->fir2;
    s->fir2 = s->fir1;
    s->fir1 = high;
    const double low = b0 * smooth + s->z1;
    s->z1 = b1 * smooth - a1 * low + s->z2;
    s->z2 = b0 * smooth - a2 * low;
    if (low > .70) return .70 + .28 * tanh((low - .70) / .28);
    if (low < -.70) return -.70 + .28 * tanh((low + .70) / .28);
    return low;
}

void sound_fx_process(SoundFx *s,const double fx[4],const double cut[4],
                      double sample[2],double volume)
{
    for (unsigned i=0; i<4; ++i) {
        s->fx[i] += (clamp(fx[i],0,1)-s->fx[i]) * .0014;
        s->cuts[i] += (clamp(cut[i],0,1)-s->cuts[i]) * .002;
    }
    effects(s,sample);
    cuts(s,sample);
    sample[0] = clean(&s->clean[0],sample[0] * volume);
    sample[1] = clean(&s->clean[1],sample[1] * volume);
}
