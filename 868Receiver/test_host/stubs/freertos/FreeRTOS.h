/**
 * @file freertos/FreeRTOS.h (host test stub)
 * @brief The small part of FreeRTOS that radio_task.cpp uses, for test_radio_task.cpp: queues are
 *        in-memory FIFOs, nothing blocks, and no task ever runs by itself. A test calls the task
 *        body (radioTaskMain) directly; ulTaskNotifyTake() at the end of each loop pass calls the
 *        hook g_hostNotifyHook, which can change the world (clock, chip) and throw HostTaskStop to
 *        end the endless loop. Included through freertos/task.h, queue.h, semphr.h, idf_additions.h.
 *        Not used together with WiFi.h (it has its own, smaller TaskHandle_t).
 */

#pragma once

#include <Arduino.h>
#include <deque>
#include <functional>
#include <vector>

typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef uint32_t TickType_t;
typedef uint8_t StackType_t;

#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))     // 1 tick = 1 ms, as in the firmware (FREERTOS_HZ 1000)

struct HostQueue {
    size_t itemSize = 0;
    size_t depth = 0;
    std::deque<std::vector<uint8_t>> items;
};
struct HostSem {
    int count = 0;
};
struct HostTask {
    void (*fn)(void*) = nullptr;
    void* arg = nullptr;
    int prio = 0;
};
typedef HostQueue StaticQueue_t;
typedef HostSem StaticSemaphore_t;
typedef HostTask StaticTask_t;
typedef HostQueue* QueueHandle_t;
typedef HostSem* SemaphoreHandle_t;
typedef HostTask* TaskHandle_t;

QueueHandle_t xQueueCreateWithCaps(UBaseType_t length, UBaseType_t itemSize, uint32_t caps);
QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t itemSize, uint8_t* storage, StaticQueue_t* buffer);
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t* buffer);
TaskHandle_t xTaskCreateStatic(void (*fn)(void*), const char* name, uint32_t stackDepth, void* arg,
                               UBaseType_t prio, StackType_t* stack, StaticTask_t* tcb);
BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t ticks);
BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t ticks);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
BaseType_t xTaskNotifyGive(TaskHandle_t t);
uint32_t ulTaskNotifyTake(BaseType_t clearOnExit, TickType_t ticks);
void vTaskDelay(TickType_t ticks);
TaskHandle_t xTaskGetCurrentTaskHandle();
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t);

/* ---- test controls (host_radio.cpp) -------------------------------------------------------------- */
struct HostTaskStop {};                              // thrown by a hook to leave the task loop
extern std::function<void()> g_hostNotifyHook;       // called by ulTaskNotifyTake()
extern bool g_hostFailQueueCaps;                     // xQueueCreateWithCaps() fails (no PSRAM)
extern bool g_hostFailTaskCreate;                    // xTaskCreateStatic() fails
extern TaskHandle_t g_hostCurrentTask;               // xTaskGetCurrentTaskHandle()
extern unsigned g_hostNotifies;                      // xTaskNotifyGive() calls
void hostFreertosReset();
