/**
 * @file sensors.c
 * @brief Sensors task (priority 10, every 100 ms): reads the ADC and the
 *        INA219, filters them and publishes the latest sample to Control
 *        through a length-one queue (xQueueOverwrite never blocks).
 */
#include "app.h"
#include "board.h"
#include "esp_timer.h"

#define OVERSAMPLE 8      /* ADC reads averaged per channel per period */
#define EMA_SHIFT  2      /* filter weight 1/4 for the newest reading */

/* Divider full-scale voltages: 3.3 V through 4.7k into a 10k load. */
#define SOLAR_FULL_MV 2200
#define KNOB_FULL_MV  2250

static volatile bool s_stale_test;

void sensors_set_stale_test(bool on)
{
    s_stale_test = on;
}

static int read_avg_mv(board_adc_t ch)
{
    int sum = 0;
    for (int i = 0; i < OVERSAMPLE; i++) {
        const int mv = board_adc_mv(ch);
        if (mv < 0) {
            return -1;
        }
        sum += mv;
    }
    return sum / OVERSAMPLE;
}

/* Integer exponential moving average; seeded by the first reading. */
static int32_t ema(int32_t *state, int32_t x, bool *seeded)
{
    if (!*seeded) {
        *state = x << 8;
        *seeded = true;
    }
    *state += ((x << 8) - *state) >> EMA_SHIFT;
    return *state >> 8;
}

static uint8_t pct(int mv, int full)
{
    const int p = mv * 100 / full;
    return (uint8_t)(p < 0 ? 0 : p > 100 ? 100 : p);
}

void sensors_task(void *arg)
{
    (void)arg;
    int32_t f_temp = 0, f_sun = 0, f_knob = 0, f_ua = 0;
    bool s_temp = false, s_sun = false, s_knob = false, s_ua = false;
    TickType_t last = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(SENSORS_PERIOD_MS));

        const int temp = read_avg_mv(ADC_TEMP);
        const int sun = read_avg_mv(ADC_SOLAR);
        const int knob = read_avg_mv(ADC_BATTERY);
        if (temp < 0 || sun < 0 || knob < 0 || s_stale_test) {
            continue;   /* no publish: Control sees the sample go stale */
        }

        sample_t s = {
            .t_us = esp_timer_get_time(),
            .temp_dc = (int16_t)ema(&f_temp, temp, &s_temp),   /* LM35: 10 mV/degC = 1 mV per 0.1 degC */
            .sun_pct = pct(ema(&f_sun, sun, &s_sun), SOLAR_FULL_MV),
            .knob_pct = pct(ema(&f_knob, knob, &s_knob), KNOB_FULL_MV),
            .payload_ua = -1,
        };
        int32_t ua;
        if (board_ina219_ua(&ua)) {
            s.payload_ua = ema(&f_ua, ua < 0 ? 0 : ua, &s_ua);
        } else {
            s_ua = false;
        }
        xQueueOverwrite(sample_q, &s);
    }
}
