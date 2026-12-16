#pragma once
#include "FreeRTOS.h"
typedef void *TaskHandle_t;
TickType_t xTaskGetTickCount(void);
BaseType_t xTaskNotifyWait(uint32_t clear_in, uint32_t clear_out, uint32_t *bits, TickType_t wait);
