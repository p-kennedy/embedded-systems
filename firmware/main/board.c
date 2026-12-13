/**
 * @file board.c
 * @brief ORION board bring-up: GPIO, LEDC PWM, ADC1 oneshot and input ISRs.
 */
#include "board.h"
#include "pins.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "board";

/* ---- LEDs ------------------------------------------------------------- */
static const gpio_num_t s_led_pins[BOARD_LED_COUNT] = {
    [BOARD_LED_POWER]   = PIN_LED_POWER,
    [BOARD_LED_ORBIT]   = PIN_LED_ORBIT,
    [BOARD_LED_WARNING] = PIN_LED_WARNING,
    [BOARD_LED_COMMS]   = PIN_LED_COMMS,
};
static bool s_led_state[BOARD_LED_COUNT];

/* ---- Payload PWM ------------------------------------------------------ */
#define PAYLOAD_LEDC_MODE     LEDC_HIGH_SPEED_MODE
#define PAYLOAD_LEDC_TIMER    LEDC_TIMER_0
#define PAYLOAD_LEDC_CHANNEL  LEDC_CHANNEL_0
#define PAYLOAD_LEDC_RES      LEDC_TIMER_10_BIT

/* ---- ADC -------------------------------------------------------------- */
typedef struct {
    const char     *name;
    adc_channel_t   channel;
    adc_atten_t     atten;
    adc_cali_handle_t cali;   /* NULL if calibration is unavailable */
} sensor_cfg_t;

/* LM35 uses 0 dB (about 100..950 mV) for resolution: 10 mV/degC means
 * 95 degC full scale, well beyond the demo's critical threshold. The divider
 * circuits swing up to about 2.2 V, so they use 12 dB (150..2450 mV). */
static sensor_cfg_t s_sensors[BOARD_SENSOR_COUNT] = {
    [BOARD_SENSOR_LM35] = { "lm35", PIN_LM35_ADC_CH, ADC_ATTEN_DB_0,  NULL },
    [BOARD_SENSOR_SUN]  = { "sun",  PIN_SUN_ADC_CH,  ADC_ATTEN_DB_12, NULL },
    [BOARD_SENSOR_POT]  = { "pot",  PIN_POT_ADC_CH,  ADC_ATTEN_DB_12, NULL },
};
static adc_oneshot_unit_handle_t s_adc;

/* ---- Inputs ----------------------------------------------------------- */
static TaskHandle_t volatile s_input_task;
static int64_t volatile s_emergency_edge_us;

/* ------------------------------------------------------------------------ */

static esp_err_t init_status_leds(void)
{
    uint64_t mask = (1ULL << PIN_TIMING_TRACE);
    for (int i = 0; i < BOARD_LED_COUNT; i++) {
        mask |= 1ULL << s_led_pins[i];
    }
#if BOARD_HAS_BUZZER
    mask |= 1ULL << PIN_BUZZER;
#endif
    const gpio_config_t cfg = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "status LED gpio_config");
    for (int i = 0; i < BOARD_LED_COUNT; i++) {
        board_led_set((board_led_t)i, false);
    }
    gpio_set_level(PIN_TIMING_TRACE, 0);
#if BOARD_HAS_BUZZER
    gpio_set_level(PIN_BUZZER, 0);
#endif
    return ESP_OK;
}

static esp_err_t init_payload_pwm(void)
{
    /* Hold the active-low payload pin at its OFF level before LEDC takes it,
     * so the LED never flashes on during start-up. */
    gpio_set_level(PIN_LED_PAYLOAD, PAYLOAD_ACTIVE_LOW ? 1 : 0);
    gpio_set_direction(PIN_LED_PAYLOAD, GPIO_MODE_OUTPUT);

    const ledc_timer_config_t timer = {
        .speed_mode = PAYLOAD_LEDC_MODE,
        .duty_resolution = PAYLOAD_LEDC_RES,
        .timer_num = PAYLOAD_LEDC_TIMER,
        .freq_hz = PAYLOAD_PWM_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "ledc timer");

    const ledc_channel_config_t ch = {
        .gpio_num = PIN_LED_PAYLOAD,
        .speed_mode = PAYLOAD_LEDC_MODE,
        .channel = PAYLOAD_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = PAYLOAD_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
        /* Inverting in hardware means duty == brightness for callers. */
        .flags.output_invert = PAYLOAD_ACTIVE_LOW,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ch), TAG, "ledc channel");
    return ESP_OK;
}

static bool cali_create(adc_channel_t ch, adc_atten_t atten, adc_cali_handle_t *out)
{
    esp_err_t err = ESP_ERR_NOT_SUPPORTED;
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    const adc_cali_curve_fitting_config_t cfg = {
        .unit_id = ADC_SENSOR_UNIT, .chan = ch, .atten = atten,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_cali_create_scheme_curve_fitting(&cfg, out);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    (void)ch;
    const adc_cali_line_fitting_config_t cfg = {
        .unit_id = ADC_SENSOR_UNIT, .atten = atten,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        /* Only used when the chip has no Vref/Two-Point eFuse values. */
        .default_vref = 1100,
    };
    err = adc_cali_create_scheme_line_fitting(&cfg, out);
#endif
    if (err != ESP_OK) {
        *out = NULL;
        ESP_LOGW(TAG, "ADC calibration unavailable for ch%d (%s); using linear estimate",
                 ch, esp_err_to_name(err));
    }
    return err == ESP_OK;
}

static esp_err_t init_adc(void)
{
    const adc_oneshot_unit_init_cfg_t unit = { .unit_id = ADC_SENSOR_UNIT };
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&unit, &s_adc), TAG, "adc unit");

    for (int i = 0; i < BOARD_SENSOR_COUNT; i++) {
        const adc_oneshot_chan_cfg_t cfg = {
            .atten = s_sensors[i].atten,
            .bitwidth = ADC_BITWIDTH_12,
        };
        ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(s_adc, s_sensors[i].channel, &cfg),
                            TAG, "adc channel %s", s_sensors[i].name);
        cali_create(s_sensors[i].channel, s_sensors[i].atten, &s_sensors[i].cali);
    }
    return ESP_OK;
}

/* Kept minimal: timestamp, notify, yield. Debounce happens in the task. */
static void IRAM_ATTR input_isr(void *arg)
{
    const uint32_t bit = (uint32_t)arg;
    if (bit == BOARD_EVT_EMERGENCY) {
        s_emergency_edge_us = esp_timer_get_time();
    }
    TaskHandle_t task = s_input_task;
    if (task != NULL) {
        BaseType_t woken = pdFALSE;
        xTaskNotifyFromISR(task, bit, eSetBits, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

static esp_err_t init_inputs(void)
{
    /* External 10k pull-ups are fitted; the internal pull-up is enabled too
     * so an unplugged wire reads "not pressed" rather than floating. */
    const gpio_config_t btn = {
        .pin_bit_mask = 1ULL << PIN_BTN_EMERGENCY,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,        /* press = falling edge */
    };
    ESP_RETURN_ON_ERROR(gpio_config(&btn), TAG, "emergency gpio");

    const gpio_config_t tilt = {
        .pin_bit_mask = 1ULL << PIN_TILT_SWITCH,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE,        /* report tilt and un-tilt */
    };
    ESP_RETURN_ON_ERROR(gpio_config(&tilt), TAG, "tilt gpio");

    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {   /* already installed is fine */
        return err;
    }
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(PIN_BTN_EMERGENCY, input_isr,
                                             (void *)BOARD_EVT_EMERGENCY), TAG, "emergency isr");
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(PIN_TILT_SWITCH, input_isr,
                                             (void *)BOARD_EVT_TILT), TAG, "tilt isr");
    return ESP_OK;
}

/* ---- Public API -------------------------------------------------------- */

esp_err_t board_init(void)
{
    ESP_RETURN_ON_ERROR(init_status_leds(), TAG, "leds");
    ESP_RETURN_ON_ERROR(init_payload_pwm(), TAG, "payload");
    ESP_RETURN_ON_ERROR(init_adc(), TAG, "adc");
    ESP_RETURN_ON_ERROR(init_inputs(), TAG, "inputs");
    ESP_LOGI(TAG, "board ready");
    return ESP_OK;
}

void board_led_set(board_led_t led, bool on)
{
    if (led >= BOARD_LED_COUNT) {
        return;
    }
    s_led_state[led] = on;
    gpio_set_level(s_led_pins[led], on ? 1 : 0);
}

void board_led_toggle(board_led_t led)
{
    if (led < BOARD_LED_COUNT) {
        board_led_set(led, !s_led_state[led]);
    }
}

esp_err_t board_payload_set_percent(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    const uint32_t duty = (BOARD_PAYLOAD_DUTY_MAX * (uint32_t)percent) / 100u;
    ESP_RETURN_ON_ERROR(ledc_set_duty(PAYLOAD_LEDC_MODE, PAYLOAD_LEDC_CHANNEL, duty), TAG, "duty");
    return ledc_update_duty(PAYLOAD_LEDC_MODE, PAYLOAD_LEDC_CHANNEL);
}

esp_err_t board_sensor_read_raw(board_sensor_t s, int *raw)
{
    if (s >= BOARD_SENSOR_COUNT || raw == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return adc_oneshot_read(s_adc, s_sensors[s].channel, raw);
}

esp_err_t board_sensor_read_mv(board_sensor_t s, int *mv)
{
    int raw;
    ESP_RETURN_ON_ERROR(board_sensor_read_raw(s, &raw), TAG, "read");
    if (s_sensors[s].cali != NULL) {
        return adc_cali_raw_to_voltage(s_sensors[s].cali, raw, mv);
    }
    /* Uncalibrated fallback: nominal full-scale per attenuation. */
    const int full_mv = (s_sensors[s].atten == ADC_ATTEN_DB_0) ? 950 : 2450;
    *mv = raw * full_mv / 4095;
    return ESP_OK;
}

const char *board_sensor_name(board_sensor_t s)
{
    return (s < BOARD_SENSOR_COUNT) ? s_sensors[s].name : "?";
}

void board_set_input_task(TaskHandle_t task)
{
    s_input_task = task;
}

bool board_emergency_active(void)
{
    return gpio_get_level(PIN_BTN_EMERGENCY) == 0;
}

bool board_tilt_active(void)
{
    return gpio_get_level(PIN_TILT_SWITCH) == 0;
}

int64_t board_emergency_last_edge_us(void)
{
    return s_emergency_edge_us;
}

void board_trace_set(bool high)
{
    gpio_set_level(PIN_TIMING_TRACE, high ? 1 : 0);
}
