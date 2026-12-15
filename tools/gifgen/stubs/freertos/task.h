// Host stub: task APIs are declared but never used by the renderer.
#pragma once
#include "FreeRTOS.h"

typedef void* TaskHandle_t;
typedef uint8_t StackType_t;
typedef struct { int dummy; } StaticTask_t;
typedef void (*TaskFunction_t)(void*);

static inline BaseType_t xTaskCreate(TaskFunction_t fn, const char* name,
                                     uint32_t stack, void* arg,
                                     UBaseType_t prio, TaskHandle_t* out) {
    (void)fn; (void)name; (void)stack; (void)arg; (void)prio; (void)out;
    return 0;
}
static inline TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char* name,
                                             uint32_t stack, void* arg,
                                             UBaseType_t prio,
                                             StackType_t* stackBuf,
                                             StaticTask_t* tcb) {
    (void)fn; (void)name; (void)stack; (void)arg; (void)prio;
    (void)stackBuf; return (TaskHandle_t)tcb;
}
static inline void vTaskDelay(TickType_t t) { (void)t; }
static inline void vTaskDelete(TaskHandle_t t) { (void)t; }
static inline void vTaskSuspend(TaskHandle_t t) { (void)t; }
static inline UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t) {
    (void)t; return 0;
}
