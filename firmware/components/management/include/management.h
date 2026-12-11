#pragma once
#include <stddef.h>
#include "card_model.h"
#include "esp_err.h"
#define AQM_ACCOUNT_MAX 32
#define AQM_ACCOUNT_LIMIT_STANDARD 16
typedef struct {
  char id[49], provider[32], account_name[193], remark[193];
  char device_display_name[193];
  bool has_device_display_name;
  bool present, enabled, deploy_enabled, snapshot_only;
  uint32_t revision;
} management_account_t;
typedef struct
{
    unsigned count;
    unsigned slots[AQM_ACCOUNT_MAX];
} management_home_order_t;
/* Stable after management_init(), which runs after configuration geometry is detected. */
unsigned management_account_limit(void);
/* accounts is optional for an order-only read, otherwise it has
 * management_account_limit() entries. Startup may allow a bounded
 * wait for the snapshot's management and storage locks. */
bool management_home_snapshot(management_account_t *accounts, management_home_order_t *order,
                              uint32_t timeout_ms);
bool management_account(unsigned slot, management_account_t *out);
const char *management_account_display_name(const management_account_t *account);
const char *management_account_display_remark(const management_account_t *account);
bool management_settings_load(bool *vertical);
bool management_settings_save(bool vertical);
esp_err_t management_init(void);
/* Initializes NVS before the configuration volume can read its saved geometry. */
esp_err_t management_security_init(void);
/* Call once at the very start of app_main, before ADC/RF/I2S initialization. */
esp_err_t management_entropy_bootstrap(void);
bool management_random(void *out, size_t size);
void management_card_layout(unsigned account, bool stacked, card_layout_t *out);
/* Keep the previous snapshot if the new layout could not be read. */
bool management_card_layout_read(unsigned account, bool stacked, card_layout_t *out);
typedef struct {
  bool usb, lan;
} management_desktop_links_t;
management_desktop_links_t management_desktop_links(bool usb_connected, bool lan_online,
                                                      bool usb_ota, bool lan_ota);

/* Stable device identifier used by management and the local information page. */
const char *management_device_id(void);
