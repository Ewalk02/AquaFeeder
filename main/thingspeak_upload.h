#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define THINGSPEAK_STATUS_MAX 16

esp_err_t thingspeak_upload_init(void);

/** Queue a Field 4 duration upload (non-blocking). */
void thingspeak_upload_feed_duration(uint16_t amount_tenths);

void thingspeak_upload_get_status(bool *enabled, bool *configured, char *status, size_t status_len);
