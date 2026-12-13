/**
 * @file hw_test.c
 * @brief Hardware bring-up test (CONFIG_ORION_HW_TEST).
 *
 * blink task  (prio 3, 50 ms): cycles the status LEDs and breathes the
 *             payload LED. Holding Emergency freezes it into a "safe" pattern
 *             (red on, everything else off) so the ISR path is visible.
 * sensor task (prio 2): prints raw counts, millivolts and a derived value
 *             for each ADC sensor.
 * input task  (prio 5): woken by the GPIO ISR through a task notification,
 *             debounces, and prints the ISR-to-task latency.
 */
#include "hw_test.h"
#include "board.h"

#include <inttypes.h>
#include <stdio.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "hw_test";

#define BLINK_PERIOD_MS     50
#define LED_STEP_TICKS      5          /* 5 x 50 ms = 250 ms per status LED */
#define PAYLOAD_STEP_PCT    5
#define DEBOUNCE_MS         30

static void blink_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    int tick = 0;
    int led = 0;
    int pct = 0;
    int dir = PAYLOAD_STEP_PCT;

    for (;;) {
        board_trace_set(true);          /* scope: one pulse per period */
        if (board_emergency_active()) {
            for (int i = 0; i < BOARD_LED_COUNT; i++) {
                board_led_set((board_led_t)i, i == BOARD_LED_WARNING);
            }
            board_payload_set_percent(0);
        } else {
            if (++tick >= LED_STEP_TICKS) {
                tick = 0;
                board_led_set((board_led_t)led, false);
                led = (led + 1) % BOARD_LED_COUNT;
                board_led_set((board_led_t)led, true);
            }
            pct += dir;
            if (pct >= 100 || pct <= 0) {
                pct = pct >= 100 ? 100 : 0;
                dir = -dir;
            }
            board_payload_set_percent((uint8_t)pct);
        }
        board_trace_set(false);
        vTaskDelayUntil(&last, pdMS_TO_TICKS(BLINK_PERIOD_MS));
    }
}

static void sensor_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        int raw[BOARD_SENSOR_COUNT] = {0};
        int mv[BOARD_SENSOR_COUNT] = {0};
        for (int i = 0; i < BOARD_SENSOR_COUNT; i++) {
            if (board_sensor_read_raw((board_sensor_t)i, &raw[i]) != ESP_OK ||
                board_sensor_read_mv((board_sensor_t)i, &mv[i]) != ESP_OK) {
                raw[i] = mv[i] = -1;
            }
        }
        /* LM35: 10 mV per degC. Sun and pot dividers top out near 2.2 V
         * (3.3 V through a 4.7k series resistor), so scale to that for a
         * rough percentage until the real range is calibrated. */
        printf("SENS t=%" PRId64 "ms lm35=%d/%dmV(%d.%dC) sun=%d/%dmV(%d%%) "
               "pot=%d/%dmV(%d%%) btn=%d tilt=%d\n",
               esp_timer_get_time() / 1000,
               raw[BOARD_SENSOR_LM35], mv[BOARD_SENSOR_LM35],
               mv[BOARD_SENSOR_LM35] / 10, mv[BOARD_SENSOR_LM35] % 10,
               raw[BOARD_SENSOR_SUN], mv[BOARD_SENSOR_SUN], mv[BOARD_SENSOR_SUN] * 100 / 2200,
               raw[BOARD_SENSOR_POT], mv[BOARD_SENSOR_POT], mv[BOARD_SENSOR_POT] * 100 / 2200,
               board_emergency_active(), board_tilt_active());
        vTaskDelayUntil(&last, pdMS_TO_TICKS(CONFIG_ORION_HW_TEST_PRINT_MS));
    }
}

static void input_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, UINT32_MAX, &bits, portMAX_DELAY);
        const int64_t woke_us = esp_timer_get_time();

        if (bits & BOARD_EVT_EMERGENCY) {
            const int64_t latency = woke_us - board_emergency_last_edge_us();
            vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));
            if (board_emergency_active()) {
                ESP_LOGW(TAG, "EMERGENCY pressed (ISR->task %" PRId64 " us)", latency);
            } else {
                ESP_LOGI(TAG, "emergency edge rejected as bounce");
            }
        }
        if (bits & BOARD_EVT_TILT) {
            vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));
            ESP_LOGI(TAG, "tilt switch %s", board_tilt_active() ? "CLOSED" : "open");
        }
        /* Edges that arrived during the debounce delay belong to this event. */
        xTaskNotifyStateClear(NULL);
        ulTaskNotifyValueClear(NULL, UINT32_MAX);
    }
}

esp_err_t hw_test_start(void)
{
    TaskHandle_t input = NULL;
    if (xTaskCreate(input_task, "hwt_input", 3072, NULL, 5, &input) != pdPASS ||
        xTaskCreate(blink_task, "hwt_blink", 2048, NULL, 3, NULL) != pdPASS ||
        xTaskCreate(sensor_task, "hwt_sensor", 3072, NULL, 2, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    board_set_input_task(input);
    ESP_LOGI(TAG, "bring-up test running: LEDs cycle, payload breathes, "
                  "sensors print every %d ms, press Emergency to test the ISR",
             CONFIG_ORION_HW_TEST_PRINT_MS);
    return ESP_OK;
}
