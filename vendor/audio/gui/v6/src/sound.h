#ifndef XY400_SOUND_H
#define XY400_SOUND_H

#include <stddef.h>
#include <stdint.h>
#include "sound_fx.h"

enum { SOUND_RATE=48000, SOUND_BLOCK=120, SOUND_CELLS=24,
       SOUND_SIGNATURE_SIZE=48*27*3, SOUND_PEAK=983 };
enum SoundControlId {
    SOUND_VOLUME,
    SOUND_SENSITIVITY, SOUND_PITCH, SOUND_TEXTURE, SOUND_SUSTAIN,
    SOUND_RGB, SOUND_LUMINANCE, SOUND_CHROMA, SOUND_EDGES,
    SOUND_NOISE_GATE, SOUND_IMPACT_CURVE, SOUND_ATTACK, SOUND_PITCH_KICK,
    SOUND_LOCAL_FOCUS, SOUND_STEREO_SPLIT, SOUND_HEIGHT_PITCH, SOUND_LOCAL_HITS,
    SOUND_CELL_VOICES, SOUND_HOTSPOT_BIAS, SOUND_EDGE_SPARK, SOUND_PITCH_SPREAD,
    SOUND_SUBCELL_FOCUS, SOUND_FLOW_PITCH, SOUND_SHARP_ATTACK, SOUND_FLOW_STEREO,
    SOUND_PING_ECHO, SOUND_WIDE_CHORUS, SOUND_WARM_DRIVE, SOUND_RHYTHM_PULSE,
    SOUND_FAST_GATE, SOUND_EDGE_SNAP, SOUND_BIT_CRUSH, SOUND_SAMPLE_HOLD,
    SOUND_CONTROL_COUNT
};
typedef struct { const char *name, *group; unsigned minimum, maximum, initial; } SoundControl;
extern const SoundControl sound_controls[SOUND_CONTROL_COUNT];
typedef struct { unsigned value[SOUND_CONTROL_COUNT]; } SoundSettings;
void sound_format_value(unsigned id,unsigned value,char *out,size_t capacity);
void sound_default(SoundSettings *settings);

typedef struct { uint8_t rgb[SOUND_SIGNATURE_SIZE]; int valid; } SoundSignature;
typedef struct {
    double activity,level,frequency,pan,brightness,rms;
    double leftActivity,rightActivity,leftLevel,rightLevel,leftFrequency,rightFrequency;
    double spatialWidth,microMix;
    double microActivity[SOUND_CELLS],microLevel[SOUND_CELLS],microFrequency[SOUND_CELLS];
    double microSpark[SOUND_CELLS],microFlowX[SOUND_CELLS],microFlowY[SOUND_CELLS],microSteer[SOUND_CELLS];
} SoundNote;
typedef struct {
    SoundSignature previous;
    SoundNote note, held;
    double previousActivity,previousLeft,previousRight,previousMicro[SOUND_CELLS];
    double phase[3],sidePhase[2],sidePitch[2],sideAmp[2],carrier,amplitude,pan;
    double master,texture,age;
    double cellPhase[SOUND_CELLS],cellPitch[SOUND_CELLS],cellEnv[SOUND_CELLS],cellPerc[SOUND_CELLS];
    double cellLeft[SOUND_CELLS],cellRight[SOUND_CELLS];
    double lastSample[2];
    int inGap;
    SoundFx fx;
} SoundState;
void sound_reset(SoundState *state);
/* A NULL plane fades the preceding output to silence and clears old detector/FX
   history. The first valid frame after a gap establishes a new baseline. */
void sound_render(SoundState *state,const SoundSettings *settings,
                  const int16_t coeff[3][64],int16_t stereo[2*SOUND_BLOCK]);
#endif
