#include "thingspeak_store.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "ts_store";
static const char *NVS_NS = "feeder";
static const char *NVS_KEY = "thingspeak";

static void set_defaults(thingspeak_config_t *config)
{
    memset(config, 0, sizeof(*config));
    config->enabled = false;
}

esp_err_t thingspeak_store_init(void)
{
    return ESP_OK;
}

esp_err_t thingspeak_store_load(thingspeak_config_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    set_defaults(out);

    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    size_t len = sizeof(*out);
    err = nvs_get_blob(handle, NVS_KEY, out, &len);
    nvs_close(handle);

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        set_defaults(out);
        return ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "load failed: %s", esp_err_to_name(err));
        set_defaults(out);
        return err;
    }

    out->api_key[THINGSPEAK_API_KEY_MAX] = '\0';
    return ESP_OK;
}

esp_err_t thingspeak_store_save(const thingspeak_config_t *config)
{
    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    thingspeak_config_t to_save = *config;
    to_save.api_key[THINGSPEAK_API_KEY_MAX] = '\0';

    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_blob(handle, NVS_KEY, &to_save, sizeof(to_save));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "ThingSpeak config saved (enabled=%d key=%s)", to_save.enabled,
                 to_save.api_key[0] != '\0' ? "set" : "empty");
    } else {
        ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(err));
    }
    return err;
}
