/**
 * @file board.h
 * @brief Board support for ORION: status LEDs, payload PWM, ADC sensors and
 *        interrupt inputs. Everything pin-specific lives behind this API.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/** Status LEDs (all active-high except payload, which has its own API). */
typedef enum {
    BOARD_LED_POWER = 0,   /**< green, D3 / GPIO26  */
    BOARD_LED_ORBIT,       /**< yellow, D4 / GPIO27 */
    BOARD_LED_WARNING,     /**< red, D7 / GPIO13    */
    BOARD_LED_COMMS,       /**< onboard, D9 / GPIO2 */
    BOARD_LED_COUNT
} board_led_t;

/** Analogue sensors on ADC1. */
typedef enum {
    BOARD_SENSOR_LM35 = 0, /**< A0 / GPIO36 */
    BOARD_SENSOR_SUN,      /**< A1 / GPIO39, GL5528 divider */
    BOARD_SENSOR_POT,      /**< A2 / GPIO34 */
    BOARD_SENSOR_COUNT
} board_sensor_t;

/** Notification bits sent by the input ISR to the registered task. */
#define BOARD_EVT_EMERGENCY   (1u << 0)
#define BOARD_EVT_TILT        (1u << 1)

/** Maximum payload duty value (LEDC resolution). */
#define BOARD_PAYLOAD_DUTY_MAX ((1u << 10) - 1)

/**
 * Initialise all GPIO, LEDC and ADC hardware. Outputs start in the safe
 * state: status LEDs off, payload LED off (pin held HIGH, it is active-low).
 * Interrupts are armed but only notify once a task is registered.
 */
esp_err_t board_init(void);

void board_led_set(board_led_t led, bool on);
void board_led_toggle(board_led_t led);

/** Set payload brightness in percent (0..100). Inversion is handled here. */
esp_err_t board_payload_set_percent(uint8_t percent);

/** Raw 12-bit reading. */
esp_err_t board_sensor_read_raw(board_sensor_t s, int *raw);
/** Calibrated pin voltage in millivolts (falls back to a linear estimate). */
esp_err_t board_sensor_read_mv(board_sensor_t s, int *mv);
const char *board_sensor_name(board_sensor_t s);

/**
 * Register the task that receives BOARD_EVT_* bits via xTaskNotifyFromISR
 * (eSetBits). Debouncing is the receiving task's job; the ISR only notifies.
 */
void board_set_input_task(TaskHandle_t task);

/** Level of the inputs (true = pressed / tilted, i.e. pin low). */
bool board_emergency_active(void);
bool board_tilt_active(void);

/** Timestamp (esp_timer, us) of the last Emergency edge, for latency checks. */
int64_t board_emergency_last_edge_us(void);

/** Drive the timing-trace pin (GPIO23) for scope measurements. */
void board_trace_set(bool high);
