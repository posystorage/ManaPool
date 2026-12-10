#pragma once
#include <stdint.h>

typedef enum {
    AUDIO_WAVE_NOTICE, AUDIO_WAVE_SUCCESS, AUDIO_WAVE_WARNING, AUDIO_WAVE_ERROR,
    AUDIO_WAVE_TEST, AUDIO_WAVE_COUNT
} audio_waveform_t;

unsigned audio_waveform_length(audio_waveform_t waveform);
int16_t audio_waveform_sample(audio_waveform_t waveform, unsigned position);
int16_t audio_waveform_fade(int16_t sample, unsigned position, unsigned total);
