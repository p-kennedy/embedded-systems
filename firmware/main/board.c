/**
 * @file board.c
 * @brief ORION board support: GPIO, LEDC PWM, ADC1 oneshot, ISRs.
 */
#include "board.h"
#include "pins.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "board";

static const gpio_num_t s_led_pins[LED_COUNT] = {
    LED_GREEN_GPIO,
    LED_YELLOW_GPIO,
    LED_RED_GPIO,
    LED_LINK_GPIO,
};

/* LM35 uses 0 dB (up to ~950 mV = 95 degC) for resolution. The two 4.7k
 * dividers top out near 2.2 V so they use 12 dB. */
static const struct
{
    adc_channel_t ch;
    adc_atten_t atten;
} s_adc_cfg[ADC_COUNT] = {
    [ADC_TEMP] = {TEMP_ADC_CHANNEL, ADC_ATTEN_DB_0},
    [ADC_SOLAR] = {SOLAR_ADC_CHANNEL, ADC_ATTEN_DB_12},
    [ADC_BATTERY] = {BATTERY_ADC_CHANNEL, ADC_ATTEN_DB_12},
};
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali[ADC_COUNT];

#define PAYLOAD_MODE LEDC_HIGH_SPEED_MODE
#define PAYLOAD_CHANNEL LEDC_CHANNEL_0
#define PAYLOAD_RES_BITS 10

static TaskHandle_t volatile s_isr_task;
static int64_t volatile s_emergency_edge_us;

/* ISR: timestamp and notify only. Debouncing is done by the control task. */
static void IRAM_ATTR input_isr(void *arg)
{
    const uint32_t bit = (uint32_t)arg;
    if (bit == BOARD_EVT_EMERGENCY)
    {
        s_emergency_edge_us = esp_timer_get_time();
    }
    if (s_isr_task != NULL)
    {
        BaseType_t woken = pdFALSE;
        xTaskNotifyFromISR(s_isr_task, bit, eSetBits, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

static esp_err_t init_outputs(void)
{
    uint64_t mask = 1ULL << TRACE_GPIO;
    for (int i = 0; i < LED_COUNT; i++)
    {
        mask |= 1ULL << s_led_pins[i];
    }
    const gpio_config_t out = {.pin_bit_mask = mask, .mode = GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&out), TAG, "outputs");

    /* Hold the active-low payload pin OFF before LEDC takes it over. */
    gpio_set_level(PAYLOAD_PWM_GPIO, PAYLOAD_ACTIVE_LOW);
    gpio_set_direction(PAYLOAD_PWM_GPIO, GPIO_MODE_OUTPUT);

    const ledc_timer_config_t timer = {
        .speed_mode = PAYLOAD_MODE,
        .duty_resolution = PAYLOAD_RES_BITS,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = PAYLOAD_PWM_FREQ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "ledc timer");
    const ledc_channel_config_t ch = {
        .gpio_num = PAYLOAD_PWM_GPIO,
        .speed_mode = PAYLOAD_MODE,
        .channel = PAYLOAD_CHANNEL,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .flags.output_invert = PAYLOAD_ACTIVE_LOW, /* duty == brightness */
    };
    return ledc_channel_config(&ch);
}

static esp_err_t init_adc(void)
{
    const adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&unit, &s_adc), TAG, "adc unit");
    for (int i = 0; i < ADC_COUNT; i++)
    {
        const adc_oneshot_chan_cfg_t cfg = {.atten = s_adc_cfg[i].atten, .bitwidth = ADC_BITWIDTH_12};
        ESP_RETURN_ON_ERROR(adc_oneshot_config_channel(s_adc, s_adc_cfg[i].ch, &cfg), TAG, "adc ch");
        const adc_cali_line_fitting_config_t cali = {
            .unit_id = ADC_UNIT_1,
            .atten = s_adc_cfg[i].atten,
            .bitwidth = ADC_BITWIDTH_12,
            .default_vref = 1100,
        };
        if (adc_cali_create_scheme_line_fitting(&cali, &s_cali[i]) != ESP_OK)
        {
            s_cali[i] = NULL; /* falls back to a linear estimate */
        }
    }
    return ESP_OK;
}

static esp_err_t init_inputs(void)
{
    const gpio_config_t in = {
        .pin_bit_mask = (1ULL << EMERGENCY_GPIO) | (1ULL << TILT_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&in), TAG, "inputs");
    gpio_set_intr_type(EMERGENCY_GPIO, GPIO_INTR_NEGEDGE); /* press = falling edge */
    ESP_RETURN_ON_ERROR(gpio_install_isr_service(0), TAG, "isr service");
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(EMERGENCY_GPIO, input_isr, (void *)BOARD_EVT_EMERGENCY), TAG, "isr");
    return gpio_isr_handler_add(TILT_GPIO, input_isr, (void *)BOARD_EVT_TILT);
}

esp_err_t board_init(void)
{
    ESP_RETURN_ON_ERROR(init_outputs(), TAG, "outputs");
    for (int i = 0; i < LED_COUNT; i++)
    {
        board_led((board_led_t)i, false);
    }
    board_trace(false);
    ESP_RETURN_ON_ERROR(init_adc(), TAG, "adc");
    ESP_RETURN_ON_ERROR(init_inputs(), TAG, "inputs");
    return ESP_OK;
}

void board_led(board_led_t led, bool on)
{
    if (led < LED_COUNT)
    {
        gpio_set_level(s_led_pins[led], on);
    }
}

void board_payload(uint16_t permille)
{
    if (permille > 1000)
    {
        permille = 1000;
    }
    const uint32_t duty = ((1u << PAYLOAD_RES_BITS) - 1) * permille / 1000u;
    ledc_set_duty(PAYLOAD_MODE, PAYLOAD_CHANNEL, duty);
    ledc_update_duty(PAYLOAD_MODE, PAYLOAD_CHANNEL);
}

void board_trace(bool high)
{
    gpio_set_level(TRACE_GPIO, high);
}

int board_adc_mv(board_adc_t ch)
{
    int raw, mv;
    if (ch >= ADC_COUNT || adc_oneshot_read(s_adc, s_adc_cfg[ch].ch, &raw) != ESP_OK)
    {
        return -1;
    }
    if (s_cali[ch] != NULL && adc_cali_raw_to_voltage(s_cali[ch], raw, &mv) == ESP_OK)
    {
        return mv;
    }
    return raw * (s_adc_cfg[ch].atten == ADC_ATTEN_DB_0 ? 950 : 2450) / 4095;
}

bool board_emergency_pressed(void)
{
    return gpio_get_level(EMERGENCY_GPIO) == 0;
}

bool board_tilted(void)
{
    return gpio_get_level(TILT_GPIO) == TILT_FAULT_LEVEL;
}

void board_set_isr_task(TaskHandle_t task)
{
    s_isr_task = task;
}

int64_t board_emergency_edge_us(void)
{
    return s_emergency_edge_us;
}
