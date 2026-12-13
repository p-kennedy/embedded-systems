/**
 * @file pins.h
 * @brief ORION pin map for the FireBeetle ESP32 (DFR0478).
 *
 * Copied from the ORION Final Circuit and Wiring Guide, section 10
 * ("Use the same assignments in all team firmware"). The block at the end
 * adds the few firmware-only settings that the guide does not cover.
 */
#ifndef ORION_PINS_H
#define ORION_PINS_H

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/* Analogue sensors (ADC1) */
#define TEMP_GPIO 36
#define SOLAR_GPIO 39
#define BATTERY_GPIO 34
#define TEMP_ADC_CHANNEL ADC_CHANNEL_0
#define SOLAR_ADC_CHANNEL ADC_CHANNEL_3
#define BATTERY_ADC_CHANNEL ADC_CHANNEL_6

/* I2C communication */
#define I2C_SDA_GPIO 21
#define I2C_SCL_GPIO 22
#define I2C_FREQ_HZ 100000
#define MPU6050_ADDR 0x68
#define INA219_ADDR 0x40

/* Status LEDs */
#define LED_GREEN_GPIO 26
#define LED_YELLOW_GPIO 27
#define LED_RED_GPIO 13

/* Payload */
#define PAYLOAD_PWM_GPIO 25
#define PAYLOAD_ACTIVE_LOW 1
#define PAYLOAD_PWM_FREQ 1000

/* Interrupt inputs */
#define EMERGENCY_GPIO 14
#define TILT_GPIO 16

/* ---- Firmware-only additions (not in the wiring guide) ----------------- */

/** Onboard blue LED (D9). Shows the host link. Strapping pin: output only. */
#define LED_LINK_GPIO 2
/** Unused pin (MOSI) driven high while the control task runs, for a scope. */
#define TRACE_GPIO 23

/** Level of GPIO16 that means "tilted". A ball tilt switch conducts when
 *  upright, so tilting it opens the switch and the pull-up reads high.
 *  Change to 0 if your switch closes when tilted. */
#define TILT_FAULT_LEVEL 1

/** INA219 shunt resistor. The DFRobot SEN0291 uses 10 mOhm; most generic
 *  INA219 breakouts use 100 mOhm (marked R100). */
#define INA219_SHUNT_MOHM 10

#endif /* ORION_PINS_H */
