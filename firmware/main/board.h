/**
 * @file board.h
 * @brief ORION board support: status LEDs, payload PWM, ADC sensors, INA219
 *        and the two interrupt inputs. Everything pin-specific is in here.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef enum
{
    LED_GREEN,
    LED_YELLOW,
    LED_RED,
    LED_LINK,
    LED_COUNT
} board_led_t;
typedef enum
{
    ADC_TEMP,
    ADC_SOLAR,
    ADC_BATTERY,
    ADC_COUNT
} board_adc_t;

/** Task-notification bits sent by the input ISR. */
#define BOARD_EVT_EMERGENCY (1u << 0)
#define BOARD_EVT_TILT (1u << 1)

/** Bring up all hardware with outputs in the safe state (payload off). */
esp_err_t board_init(void);

void board_led(board_led_t led, bool on);
/** Payload brightness in 0.1 % steps (0..1000). Active-low handled here. */
void board_payload(uint16_t permille);
/** Drive the timing-trace pin (GPIO23). */
void board_trace(bool high);

/** Calibrated pin voltage in mV, or -1 on a read error. */
int board_adc_mv(board_adc_t ch);

/** Payload current from the INA219 in uA. Returns false if the INA219 is
 *  absent or the read failed; the probe is retried every few seconds. */
bool board_ina219_ua(int32_t *ua);

/** Debounce-free pin levels: true = pressed / tilted. */
bool board_emergency_pressed(void);
bool board_tilted(void);

/** Task that receives BOARD_EVT_* bits from the ISR (xTaskNotifyFromISR). */
void board_set_isr_task(TaskHandle_t task);
/** esp_timer timestamp (us) of the latest Emergency edge. */
int64_t board_emergency_edge_us(void);
