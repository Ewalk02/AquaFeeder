#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define THINGSPEAK_API_KEY_MAX 16

typedef struct {
    bool enabled;
    char api_key[THINGSPEAK_API_KEY_MAX + 1];
} thingspeak_config_t;

esp_err_t thingspeak_store_init(void);
esp_err_t thingspeak_store_load(thingspeak_config_t *out);
esp_err_t thingspeak_store_save(const thingspeak_config_t *config);
