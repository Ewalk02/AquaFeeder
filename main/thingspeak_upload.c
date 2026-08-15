#include "thingspeak_upload.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "feeder_amount.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "thingspeak_store.h"

static const char *TAG = "ts_upload";

#define HTTP_TIMEOUT_MS   15000
#define URL_BUF_SIZE      192
#define WORKER_STACK      12288
#define WORKER_PRIORITY   3
#define RETRY_DELAY_MS    16000
#define MAX_ATTEMPTS      5

typedef enum {
    TS_RESULT_OK = 0,
    TS_RESULT_DISABLED,
    TS_RESULT_NO_KEY,
    TS_RESULT_FAILED,
    TS_RESULT_REJECTED,
} ts_result_t;

typedef struct {
    uint16_t amount_tenths;
} ts_job_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_lock;
static char s_status[THINGSPEAK_STATUS_MAX] = "idle";

static void set_status(const char *status)
{
    if (status == NULL || s_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_status, sizeof(s_status), "%s", status);
    xSemaphoreGive(s_lock);
}

static ts_result_t perform_upload(uint16_t amount_tenths)
{
    thingspeak_config_t config = {0};
    if (thingspeak_store_load(&config) != ESP_OK) {
        ESP_LOGW(TAG, "ThingSpeak config load failed");
        return TS_RESULT_FAILED;
    }

    if (!config.enabled) {
        ESP_LOGW(TAG, "ThingSpeak upload skipped (disabled)");
        return TS_RESULT_DISABLED;
    }
    if (config.api_key[0] == '\0') {
        ESP_LOGW(TAG, "ThingSpeak upload skipped (no key)");
        return TS_RESULT_NO_KEY;
    }

    const double seconds = feeder_amount_tenths_to_seconds(amount_tenths);

    char url[URL_BUF_SIZE];
    const int used =
        snprintf(url, sizeof(url), "https://api.thingspeak.com/update?api_key=%s&field4=%.1f", config.api_key,
                 seconds);
    if (used <= 0 || used >= (int)sizeof(url)) {
        ESP_LOGW(TAG, "ThingSpeak URL too long");
        return TS_RESULT_FAILED;
    }

    esp_http_client_config_t http_config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .keep_alive_enable = false,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };

    esp_http_client_handle_t client = esp_http_client_init(&http_config);
    if (client == NULL) {
        ESP_LOGW(TAG, "ThingSpeak HTTP init failed");
        return TS_RESULT_FAILED;
    }

    char response[32] = {0};
    esp_err_t err = esp_http_client_open(client, 0);
    int status = 0;
    if (err == ESP_OK) {
        esp_http_client_fetch_headers(client);
        status = esp_http_client_get_status_code(client);
        const int len = esp_http_client_read(client, response, (int)sizeof(response) - 1);
        if (len > 0) {
            response[len] = '\0';
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ThingSpeak upload failed: %s", esp_err_to_name(err));
        return TS_RESULT_FAILED;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "ThingSpeak upload HTTP %d", status);
        return TS_RESULT_FAILED;
    }

    const long entry_id = strtol(response, NULL, 10);
    if (entry_id <= 0) {
        ESP_LOGW(TAG, "ThingSpeak update rejected: %s", response);
        return TS_RESULT_REJECTED;
    }

    ESP_LOGI(TAG, "ThingSpeak Field 4=%.1f ok entry %ld", seconds, entry_id);
    return TS_RESULT_OK;
}

static void apply_result(ts_result_t result)
{
    switch (result) {
    case TS_RESULT_OK:
        set_status("ok");
        break;
    case TS_RESULT_DISABLED:
        set_status("disabled");
        break;
    case TS_RESULT_NO_KEY:
        set_status("no_key");
        break;
    case TS_RESULT_FAILED:
        set_status("failed");
        break;
    case TS_RESULT_REJECTED:
        set_status("rejected");
        break;
    }
}

static void worker_task(void *arg)
{
    (void)arg;
    ts_job_t job = {0};

    for (;;) {
        if (xQueueReceive(s_queue, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        uint8_t attempts = 1;
        for (;;) {
            const ts_result_t result = perform_upload(job.amount_tenths);
            if (result == TS_RESULT_OK || result == TS_RESULT_DISABLED || result == TS_RESULT_NO_KEY) {
                apply_result(result);
                break;
            }

            if (attempts >= MAX_ATTEMPTS) {
                apply_result(result);
                ESP_LOGW(TAG, "ThingSpeak giving up after %u attempts", (unsigned)attempts);
                break;
            }

            set_status("retrying");
            ESP_LOGW(TAG, "ThingSpeak retry %u/%u in %d ms", (unsigned)attempts, (unsigned)MAX_ATTEMPTS,
                     RETRY_DELAY_MS);

            ts_job_t newer = {0};
            if (xQueueReceive(s_queue, &newer, pdMS_TO_TICKS(RETRY_DELAY_MS)) == pdTRUE) {
                job = newer;
                attempts = 1;
                continue;
            }
            attempts++;
        }
    }
}

esp_err_t thingspeak_upload_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    s_queue = xQueueCreate(1, sizeof(ts_job_t));
    if (s_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    set_status("idle");

    if (xTaskCreate(worker_task, "ts_upload", WORKER_STACK, NULL, WORKER_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "failed to create ThingSpeak worker");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "ThingSpeak worker started");
    return ESP_OK;
}

void thingspeak_upload_feed_duration(uint16_t amount_tenths)
{
    if (s_queue == NULL) {
        return;
    }

    ts_job_t job = {
        .amount_tenths = amount_tenths,
    };
    if (xQueueOverwrite(s_queue, &job) != pdPASS) {
        ESP_LOGW(TAG, "ThingSpeak queue overwrite failed");
    }
}

void thingspeak_upload_get_status(bool *enabled, bool *configured, char *status, size_t status_len)
{
    thingspeak_config_t config = {0};
    const bool have_config = thingspeak_store_load(&config) == ESP_OK;
    const bool is_enabled = have_config && config.enabled;
    const bool is_configured = have_config && config.api_key[0] != '\0';

    if (enabled != NULL) {
        *enabled = is_enabled;
    }
    if (configured != NULL) {
        *configured = is_configured;
    }
    if (status == NULL || status_len == 0) {
        return;
    }

    if (!is_enabled) {
        snprintf(status, status_len, "disabled");
        return;
    }
    if (!is_configured) {
        snprintf(status, status_len, "no_key");
        return;
    }

    if (s_lock != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        snprintf(status, status_len, "%s", s_status);
        xSemaphoreGive(s_lock);
    } else {
        snprintf(status, status_len, "idle");
    }
}
