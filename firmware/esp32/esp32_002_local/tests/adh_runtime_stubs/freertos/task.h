#pragma once
#include "FreeRTOS.h"
typedef void *TaskHandle_t;
BaseType_t xTaskCreate(void (*entry)(void *), const char *name, uint32_t stack,
                       void *argument, UBaseType_t priority, TaskHandle_t *handle);
void vTaskDelay(TickType_t ticks);
static inline UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task) { (void)task; return 0; }
