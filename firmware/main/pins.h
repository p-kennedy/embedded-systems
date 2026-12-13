/**
 * @file pins.h
 * @brief ORION pin map for the FireBeetle ESP32 (DFR0478).
 *
 * Source of truth: ORION Final Circuit and Wiring Guide, section 10
 * ("Use the same assignments in all team firmware"). Board labels are the
 * printed FireBeetle silkscreen names. See docs/hardware.md for the
 * strapping-pin review and the wiring checks behind these choices.
 */
#pragma once
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/* ---- Analogue inputs (ADC1 only, so Wi-Fi can be used later) ---------- */
#define ADC_SENSOR_UNIT        ADC_UNIT_1
#define PIN_LM35_ADC_CH        ADC_CHANNEL_0   /* A0, GPIO36: LM35 Vout, 10 mV/degC   */
#define PIN_SUN_ADC_CH         ADC_CHANNEL_3   /* A1, GPIO39: GL5528 LDR divider (sun) */
#define PIN_POT_ADC_CH         ADC_CHANNEL_6   /* A2, GPIO34: potentiometer wiper      */

/* ---- Outputs ----------------------------------------------------------- */
#define PIN_LED_PAYLOAD        GPIO_NUM_25     /* D2: LEDC PWM, ACTIVE-LOW (sinks via INA219 path) */
#define PAYLOAD_ACTIVE_LOW     1
#define PAYLOAD_PWM_FREQ_HZ    1000
#define PIN_LED_POWER          GPIO_NUM_26     /* D3: green status, active-high  */
#define PIN_LED_ORBIT          GPIO_NUM_27     /* D4: yellow status, active-high */
#define PIN_LED_WARNING        GPIO_NUM_13     /* D7: red status, active-high    */
#define PIN_LED_COMMS          GPIO_NUM_2      /* D9: onboard LED. STRAPPING PIN, see docs/hardware.md */
#define PIN_TIMING_TRACE       GPIO_NUM_23     /* MOSI: free pin for scope / logic analyser traces */

/* Buzzer is optional and not fitted in the final wiring guide. GPIO5 (D8) is
 * a strapping pin; only enable once it is wired as described in hardware.md. */
#define BOARD_HAS_BUZZER       0
#define PIN_BUZZER             GPIO_NUM_5      /* D8. STRAPPING PIN */

/* ---- Interrupt inputs (external 10k pull-ups to 3.3 V, switch to GND) --- */
#define PIN_BTN_EMERGENCY      GPIO_NUM_14     /* BCLK: emergency pushbutton, active-low, ISR */
#define PIN_TILT_SWITCH        GPIO_NUM_16     /* DI: tilt switch, ISR on both edges          */

/* ---- I2C (MPU6050 + INA219, shared bus) -------------------------------- */
#define PIN_I2C_SDA            GPIO_NUM_21
#define PIN_I2C_SCL            GPIO_NUM_22
#define I2C_FREQ_HZ            100000
#define MPU6050_ADDR           0x68
#define INA219_ADDR            0x40            /* provisional until the DIP switches are checked */
