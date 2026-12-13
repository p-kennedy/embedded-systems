/**
 * @file main.c
 * @brief ORION flight software entry point.
 */
#include "board.h"
#include "hw_test.h"

#include "esp_check.h"
#include "esp_log.h"
#include "sdkconfig.h"


void app_main(void)
{
    ESP_ERROR_CHECK(board_init());

#if CONFIG_ORION_HW_TEST
    ESP_ERROR_CHECK(hw_test_start());
#else
    /* Flight tasks (control, sensors, comms) are started here once written. */
    board_led_set(BOARD_LED_POWER, true);
    ESP_LOGI("orion", "hardware test disabled; no flight tasks yet");
#endif
}
