#include "audio_waveform.h"
#include <stddef.h>

/* PCM 16 kHz. Triangle periods divide every note length; no stored audio or float DSP. */
#define VOLUME 2048
#define FADE_SAMPLES 160 /* 10 ms at each edge */
typedef struct { unsigned length, period; } note_t;
static const note_t s_notice[] = {{1280,32}};
static const note_t s_success[] = {{1280,32},{640,0},{1280,16}};
static const note_t s_warning[] = {{1920,32},{960,0},{1920,32}};
static const note_t s_error[] = {{1280,64},{640,0},{1280,64},{640,0},{1280,64}};
static const note_t s_test[] = {{8000,32}};
typedef struct { const note_t *notes; unsigned count; } sequence_t;
#define SEQUENCE(notes_) {notes_, sizeof(notes_)/sizeof((notes_)[0])}
static const sequence_t s_sequences[] = {
    SEQUENCE(s_notice), SEQUENCE(s_success), SEQUENCE(s_warning),
    SEQUENCE(s_error), SEQUENCE(s_test)
};

unsigned audio_waveform_length(audio_waveform_t waveform)
{
    if ((unsigned)waveform >= AUDIO_WAVE_COUNT) return 0;
    unsigned total=0;
    for (unsigned i=0;i<s_sequences[waveform].count;i++)
        total+=s_sequences[waveform].notes[i].length;
    return total;
}

int16_t audio_waveform_fade(int16_t sample, unsigned position, unsigned total)
{
    if (position>=total) return 0;
    unsigned edge=position<total-1-position?position:total-1-position;
    if (edge>=FADE_SAMPLES) return sample;
    return (int16_t)((int32_t)sample*(int32_t)edge/FADE_SAMPLES);
}

int16_t audio_waveform_sample(audio_waveform_t waveform, unsigned position)
{
    if ((unsigned)waveform>=AUDIO_WAVE_COUNT) return 0;
    const sequence_t *sequence=&s_sequences[waveform];
    for (unsigned i=0;i<sequence->count;i++) {
        const note_t *note=&sequence->notes[i];
        if (position>=note->length) {position-=note->length;continue;}
        if (!note->period) return 0;
        unsigned phase=position%note->period,half=note->period/2,quarter=half/2;
        int level;
        if (phase<quarter) level=(int)(2*phase+1);
        else if (phase<half) level=(int)(2*(half-phase)-1);
        else if (phase<half+quarter) level=-(int)(2*(phase-half)+1);
        else level=-(int)(2*(note->period-phase)-1);
        /* Opposite samples have exactly opposite values, including the symmetric fade. */
        int16_t sample=(int16_t)(level*VOLUME/(int)(half-1));
        return audio_waveform_fade(sample,position,note->length);
    }
    return 0;
}
