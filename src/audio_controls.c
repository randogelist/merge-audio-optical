#include "audio_controls.h"

#include <string.h>

static int valid_preset(BankPreset preset)
{
    return preset.x_shift < 8 && preset.y_shift < 8 &&
           preset.gain >= 1 && preset.gain <= 8;
}

void oa_controls_default(OAAudioControls *controls)
{
    if (!controls) return;
    memset(controls, 0, sizeof *controls);
    sound_default(&controls->sound);
    for (unsigned lane = 0; lane < OA_AUDIO_LANES; ++lane) {
        for (unsigned i = 0; i < CHAIN_MAX; ++i) {
            OAAudioSlot *slot = &controls->slots[lane][i];
            slot->selected = lane;
            slot->enabled = i == 0;
            for (unsigned id = 0; id < BANK_COUNT; ++id)
                slot->remembered[id] = bank_ops[id].preset;
        }
    }
}

int oa_controls_valid(const OAAudioControls *controls)
{
    if (!controls || controls->muted > 1) return 0;
    for (unsigned id = 0; id < SOUND_CONTROL_COUNT; ++id) {
        unsigned value = controls->sound.value[id];
        if (value < sound_controls[id].minimum || value > sound_controls[id].maximum)
            return 0;
    }
    for (unsigned lane = 0; lane < OA_AUDIO_LANES; ++lane) {
        for (unsigned i = 0; i < CHAIN_MAX; ++i) {
            const OAAudioSlot *slot = &controls->slots[lane][i];
            if (slot->enabled > 1 || slot->selected >= BANK_COUNT) return 0;
            for (unsigned id = 0; id < BANK_COUNT; ++id)
                if (!valid_preset(slot->remembered[id])) return 0;
        }
    }
    return 1;
}

int oa_controls_sound(OAAudioControls *controls, unsigned id, unsigned value)
{
    if (!oa_controls_valid(controls) || id >= SOUND_CONTROL_COUNT ||
        value < sound_controls[id].minimum || value > sound_controls[id].maximum)
        return 0;
    controls->sound.value[id] = value;
    return 1;
}

int oa_controls_select(OAAudioControls *controls, unsigned lane, unsigned slot,
                       unsigned operator_id)
{
    if (!oa_controls_valid(controls) || lane >= OA_AUDIO_LANES || slot >= CHAIN_MAX ||
        operator_id >= BANK_COUNT) return 0;
    controls->slots[lane][slot].selected = operator_id;
    return 1;
}

int oa_controls_axis(OAAudioControls *controls, unsigned lane, unsigned slot,
                     unsigned axis, unsigned value)
{
    if (!oa_controls_valid(controls) || lane >= OA_AUDIO_LANES || slot >= CHAIN_MAX ||
        axis >= 3 || (axis < 2 ? value >= 8 : value < 1 || value > 8)) return 0;
    OAAudioSlot *s = &controls->slots[lane][slot];
    BankPreset *preset = &s->remembered[s->selected];
    if (axis == 0) preset->x_shift = value;
    else if (axis == 1) preset->y_shift = value;
    else preset->gain = value;
    return 1;
}

int oa_controls_enable(OAAudioControls *controls, unsigned lane, unsigned slot,
                       int enabled)
{
    if (!oa_controls_valid(controls) || lane >= OA_AUDIO_LANES || slot >= CHAIN_MAX ||
        (enabled != 0 && enabled != 1)) return 0;
    controls->slots[lane][slot].enabled = (unsigned)enabled;
    return 1;
}

int oa_controls_move(OAAudioControls *controls, unsigned lane, unsigned from,
                     unsigned to)
{
    if (!oa_controls_valid(controls) || lane >= OA_AUDIO_LANES ||
        from >= CHAIN_MAX || to >= CHAIN_MAX) return 0;
    if (from == to) return 1;
    OAAudioSlot *slots = controls->slots[lane];
    OAAudioSlot moved = slots[from];
    if (from < to)
        memmove(slots + from, slots + from + 1, (to - from) * sizeof *slots);
    else
        memmove(slots + to + 1, slots + to, (from - to) * sizeof *slots);
    slots[to] = moved;
    return 1;
}

void oa_controls_chains(const OAAudioControls *controls,
                        OperatorChain out[OA_AUDIO_LANES])
{
    if (!out || !oa_controls_valid(controls)) return;
    OperatorChain chains[OA_AUDIO_LANES] = {0};
    for (unsigned lane = 0; lane < OA_AUDIO_LANES; ++lane) {
        for (unsigned i = 0; i < CHAIN_MAX; ++i) {
            const OAAudioSlot *slot = &controls->slots[lane][i];
            if (slot->enabled)
                chains[lane].layers[chains[lane].depth++] =
                    (ChainLayer){slot->selected, slot->remembered[slot->selected]};
        }
    }
    memcpy(out, chains, sizeof chains);
}
