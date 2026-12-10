#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef enum { AUDIO_IDLE,AUDIO_RECORDING,AUDIO_PLAYING,AUDIO_TONE } audio_mode_t;
typedef enum {
    AUDIO_CUE_NOTICE, AUDIO_CUE_SUCCESS, AUDIO_CUE_WARNING, AUDIO_CUE_ERROR,
    AUDIO_CUE_COUNT
} audio_cue_t;
/* ready describes the output service; microphone resources are acquired on first recording. */
typedef struct {bool ready;audio_mode_t mode;uint32_t samples,peak,errors;esp_err_t last_error;} audio_status_t;
esp_err_t audio_init(void);
audio_status_t audio_status(void);
/* Commands return after acceptance; mode is visible immediately and completion errors
 * are reported in status.last_error. Mic setup/allocation failure leaves output available.
 * A DMA stop failure marks ready=false and requires reboot before further requests. */
/* Bounded two-second diagnostic capture. Nothing is written to SD or USB storage. */
esp_err_t audio_record(void);
esp_err_t audio_play_recording(void);
esp_err_t audio_test_tone(void);
/* Nonblocking, bounded cues at a conservative fixed volume. Busy requests are rejected. */
esp_err_t audio_play_cue(audio_cue_t cue);
void audio_cancel(void);
esp_err_t audio_quiesce(void);
/* Hold the stopped microphone clock low until deep sleep or rollback. */
esp_err_t audio_shutdown_hold(void);
esp_err_t audio_shutdown_release(void);
void audio_resume(void);
