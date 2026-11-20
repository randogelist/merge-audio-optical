#ifndef OA_AUDIO_CONTROLS_H
#define OA_AUDIO_CONTROLS_H

#include "sound.h"
#include "chain.h"

enum { OA_AUDIO_LANES = 3 };

typedef struct {
    unsigned enabled, selected;
    BankPreset remembered[BANK_COUNT];
} OAAudioSlot;

typedef struct {
    SoundSettings sound;
    OAAudioSlot slots[OA_AUDIO_LANES][CHAIN_MAX];
    unsigned muted;
} OAAudioControls;

void oa_controls_default(OAAudioControls *controls);
int oa_controls_valid(const OAAudioControls *controls);
/* Setters return one on success. Invalid requests leave the model unchanged. */
int oa_controls_sound(OAAudioControls *controls, unsigned id, unsigned value);
int oa_controls_select(OAAudioControls *controls, unsigned lane, unsigned slot,
                       unsigned operator_id);
int oa_controls_axis(OAAudioControls *controls, unsigned lane, unsigned slot,
                     unsigned axis, unsigned value);
int oa_controls_enable(OAAudioControls *controls, unsigned lane, unsigned slot,
                       int enabled);
int oa_controls_move(OAAudioControls *controls, unsigned lane, unsigned from,
                     unsigned to);
/* Enabled slots execute in editor order; zero enabled slots give identity.
   Invalid controls or a null output leave the output unchanged. */
void oa_controls_chains(const OAAudioControls *controls,
                        OperatorChain out[OA_AUDIO_LANES]);

#endif
