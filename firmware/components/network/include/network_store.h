#pragma once
#include "esp_err.h"
#include "network_policy.h"
esp_err_t network_store_load(network_credentials_t *out);
/* confirmed_missing is true only when neither settings file exists. */
esp_err_t network_store_load_status(network_credentials_t *out, bool *confirmed_missing);
esp_err_t network_store_save(const network_credentials_t *credentials);
