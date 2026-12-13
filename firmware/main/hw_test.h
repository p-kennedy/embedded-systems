/**
 * @file hw_test.h
 * @brief Bring-up test mode: blink every output, print every sensor,
 *        report every interrupt. Not part of the flight software.
 */
#pragma once
#include "esp_err.h"

/** Start the blink, sensor-print and input-report tasks. */
esp_err_t hw_test_start(void);
