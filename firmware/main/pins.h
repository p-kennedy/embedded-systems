#pragma once
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/* Analogue inputs (ADC1 only: Wi-Fi safe) */
#define PIN_LDR_ADC_CH        ADC_CHANNEL_0   /* GPIO36, A0 */
#define PIN_SUN_ADC_CH        ADC_CHANNEL_3   /* GPIO39, A1 */
#define PIN_LM35_ADC_CH       ADC_CHANNEL_6   /* GPIO34, A2 */
#define PIN_POT_ADC_CH        ADC_CHANNEL_7   /* GPIO35, A3 */

/* Outputs */
#define PIN_LED_PAYLOAD       GPIO_NUM_25     /* D2, LEDC PWM */
#define PIN_LED_POWER         GPIO_NUM_26     /* D3 */
#define PIN_LED_ORBIT         GPIO_NUM_27     /* D4 */
#define PIN_LED_WARNING       GPIO_NUM_13     /* D7 */
#define PIN_LED_COMMS         GPIO_NUM_2      /* D9, onboard */
#define PIN_TIMING_TRACE      GPIO_NUM_23     /* MOSI */
#define PIN_BUZZER            GPIO_NUM_5      /* D8, optional */

/* Inputs */
#define PIN_BTN_EMERGENCY     GPIO_NUM_18     /* SCK, ISR */
#define PIN_BTN_RECOVER       GPIO_NUM_19     /* MISO */

/* I2C (optional MPU6050) */
#define PIN_I2C_SDA           GPIO_NUM_21
#define PIN_I2C_SCL           GPIO_NUM_22
