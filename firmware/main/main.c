/**
 * @file main.c
 * @brief ORION flight software entry point: hardware, queues, tasks.
 *
 * Task design (all pinned to core 1 so they compete and priority decides):
 *   control  prio 12, 20 ms   mission state, outputs, safe mode, payload PWM
 *   sensors  prio 10, 100 ms  ADC acquisition and filtering
 *   comms    prio 5,  event + 500 ms   host protocol, event buffer
 */
#include "app.h"
#include "board.h"
#include "esp_check.h"
#include "esp_log.h"

void app_main(void)
{
    ESP_ERROR_CHECK(board_init());

    /* Single-slot mailboxes keep the newest sample/status; command and
     * reply queues hold short bursts without blocking the control task. */
    sample_q = xQueueCreate(1, sizeof(sample_t));
    status_q = xQueueCreate(1, sizeof(status_t));
    cmd_q = xQueueCreate(8, sizeof(cmd_t));
    out_q = xQueueCreate(16, sizeof(out_msg_t));
    configASSERT(sample_q && status_q && cmd_q && out_q);

    BaseType_t ok = pdPASS;
    ok &= xTaskCreatePinnedToCore(control_task, "control", CONTROL_STACK, NULL, CONTROL_PRIO,
                                  &control_task_handle, APP_CORE);
    ok &= xTaskCreatePinnedToCore(sensors_task, "sensors", SENSORS_STACK, NULL, SENSORS_PRIO,
                                  NULL, APP_CORE);
    ok &= xTaskCreatePinnedToCore(comms_task, "comms", COMMS_STACK, NULL, COMMS_PRIO,
                                  NULL, APP_CORE);
    configASSERT(ok == pdPASS);
    board_set_isr_task(control_task_handle);
    ESP_LOGI("orion", "flight software running");
}
