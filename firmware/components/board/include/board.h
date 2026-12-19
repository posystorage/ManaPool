#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "board_pins.h"
#include "battery_run.h"
typedef enum { BOARD_BUTTON_POWER, BOARD_BUTTON_LEFT, BOARD_BUTTON_RIGHT } board_button_t;
typedef struct {
    int raw, pin_mv, input_mv;
    bool valid, calibrated;
    int64_t sampled_us;
    esp_err_t error;
} board_voltage_t;
esp_err_t board_init(void);
bool board_boot_from_deep_sleep(void);
bool board_boot_from_power_key(void);
void board_set_usb_probe_parked(bool parked);
bool board_button_pressed(board_button_t button);
bool board_keys_released(void);
bool board_charger_active(void);
/* In task context, record a pressed key or active touch. */
void board_note_activity(void);
/* Input task publishes whether any key is held, including debounce. */
void board_set_keys_held(bool held);
bool board_online_standby(void);
/* Milliseconds since local interaction, zero while a key is held. */
uint32_t board_idle_ms(void);
bool board_wifi_boot_idle(void);
bool board_battery_rail_enabled(void);
/* Returns the last successful measurement. */
board_voltage_t board_battery_voltage(void);
/* Show boot voltage only until the first confirmed unplug of this boot.
 * Battery start is -1 on external power, 0 at boot or the latest unplug time. */
void board_power_history(int *boot_mv, int64_t *battery_since_us, battery_run_t *previous);
/* Notifies from the board's task after publishing a successful measurement. */
void board_set_battery_callback(void (*callback)(void));
/* Returns the earliest timestamp that satisfies this new sampling request. */
int64_t board_battery_request_sample(void);
esp_err_t board_battery_pause(void);
void board_battery_resume(void);
board_voltage_t board_vbus_voltage(void);
/* Returns whether the last valid reading is fresh, and its hysteresis state. */
bool board_vbus_read_present(bool *present);
bool board_vbus_read_state(bool *present, int64_t *valid_through_us);
/* Runs in the ADC task after a VBUS presence/freshness change and outside its lock. */
void board_set_vbus_callback(void (*callback)(void));
bool board_vbus_present(void);
/* Task context only. Request a new reading and wait at most 20 ticks for it. */
bool board_vbus_absent(void);
/* Supply BAT_SUB before starting playback; amplifier EN remains separate. */
esp_err_t board_amp_power(bool enabled);
void board_amp_enable(bool enabled);
/* Deep-sleep until GPIO4 is pressed. The caller stops the active peripherals. */
esp_err_t board_power_off(void);
