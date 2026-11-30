/**
 * @file host_radio.cpp
 * @brief Host stubs for radio_task.cpp: GPIO, micro delays, the SPI bus with two simulated
 *        CC1101 chips (host_radio.h), the FreeRTOS subset (stubs/freertos/FreeRTOS.h) and the
 *        task watchdog. Linked into gateway_tests only.
 */

#include "host_radio.h"
#include "hardware_pins.h"
#include "SPI.h"
#include "driver/gpio.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include <string.h>

/* ---- the chips ------------------------------------------------------------------------------- */

void HostCc::reset() {
    memset(cfg, 0, sizeof(cfg));
    memset(status, 0, sizeof(status));
    status[0x31] = 0x14;                 // VERSION
    status[0x35] = 0x01;                 // MARCSTATE IDLE
    patable = 0;
    rx.clear();
    rxOverflow = false;
    txfifo.clear();
    txSent.clear();
    strobes.clear();
    writes.clear();
    stxStaysInTx = false;
    txBytesOverride = -1;
    transfers = 0;
    present = true;
}

unsigned HostCc::strobeCount(uint8_t s) const {
    unsigned n = 0;
    for (uint8_t x : strobes) n += (x == s);
    return n;
}

unsigned HostCc::writeCount(uint8_t reg, int val) const {
    unsigned n = 0;
    for (const auto& w : writes) n += (w.first == reg && (val < 0 || w.second == val));
    return n;
}

int HostCc::lastWrite(uint8_t reg) const {
    int r = -1;
    for (const auto& w : writes) {
        if (w.first == reg) r = w.second;
    }
    return r;
}

namespace {
HostCc g_cc[2];
int g_selected = -1;                     // the chip whose CS is low, -1 = none
unsigned g_pos = 0;                      // bytes of the current transaction so far (0 = next is the header)
uint8_t g_hdr = 0;
unsigned g_usAcc = 0;
bool g_csOverlap = false;

int chipOf(uint8_t pin) { return pin == PIN_CS ? 0 : (pin == PIN_CS2 ? 1 : -1); }

void strobe(HostCc& c, uint8_t s) {
    c.strobes.push_back(s);
    switch (s) {
        case 0x30: {                     // SRES: registers and FIFOs to power-on, logs and VERSION stay
            const uint8_t ver = c.status[0x31];
            memset(c.cfg, 0, sizeof(c.cfg));
            memset(c.status, 0, sizeof(c.status));
            c.status[0x31] = ver;
            c.status[0x35] = 0x01;
            c.patable = 0;
            c.rx.clear();
            c.rxOverflow = false;
            c.txfifo.clear();
            break;
        }
        case 0x34: c.status[0x35] = 0x0D; break;                  // SRX
        case 0x35:                                                // STX
            c.txSent.push_back(c.txfifo);
            c.txfifo.clear();
            c.status[0x35] = c.stxStaysInTx ? 0x13 : 0x01;
            break;
        case 0x36: c.status[0x35] = 0x01; break;                  // SIDLE
        case 0x3A:                                                // SFRX
            c.rx.clear();
            c.rxOverflow = false;
            break;
        case 0x3B: c.txfifo.clear(); break;                       // SFTX
        default: break;
    }
}
}  // namespace

HostCc& hostCc(int module) { return g_cc[module ? 1 : 0]; }

void hostRadioReset() {
    g_cc[0].reset();
    g_cc[1].reset();
    g_selected = -1;
    g_pos = 0;
    g_usAcc = 0;
    g_csOverlap = false;
}

bool hostCsOverlapSeen() { return g_csOverlap; }

/* ---- GPIO and delays ------------------------------------------------------------------------- */

void pinMode(uint8_t, uint8_t) {}

void digitalWrite(uint8_t pin, uint8_t val) {
    const int chip = chipOf(pin);
    if (chip < 0) return;
    if (val == LOW) {
        if (g_selected >= 0 && g_selected != chip) g_csOverlap = true;
        g_selected = chip;
        g_pos = 0;
    } else if (g_selected == chip) {
        g_selected = -1;
        g_pos = 0;
    }
}

int gpio_get_level(gpio_num_t) {
    if (g_selected >= 0 && !g_cc[g_selected].present) {
        hostAdvanceMillis(1);            // a bounded wait for SO to go low must see the clock move
        return 1;
    }
    return 0;
}

int digitalRead(uint8_t pin) { return gpio_get_level(pin); }

void delayMicroseconds(unsigned int us) {
    g_usAcc += us;
    while (g_usAcc >= 1000) {
        g_usAcc -= 1000;
        hostAdvanceMillis(1);
    }
}

/* ---- SPI ------------------------------------------------------------------------------------- */

SPIClass SPI;

void SPIClass::begin(int, int, int, int) {}
void SPIClass::end() {}

uint8_t SPIClass::transfer(uint8_t b) {
    if (g_selected < 0) return 0xFF;
    HostCc& c = g_cc[g_selected];
    if (!c.present) return 0xFF;
    c.transfers++;
    const unsigned idx = g_pos++;
    if (idx == 0) {                      // header
        g_hdr = b;
        const uint8_t addr = b & 0x3F;
        if ((b & 0x80) == 0 && (b & 0x40) == 0 && addr >= 0x30 && addr <= 0x3D) strobe(c, addr);
        return 0x00;
    }
    const unsigned d = idx - 1;          // index of this data byte
    const bool read = (g_hdr & 0x80) != 0;
    const uint8_t addr = g_hdr & 0x3F;
    if (read) {
        if (addr == 0x3F) {              // RX FIFO
            if (c.rx.empty()) return 0x00;
            const uint8_t v = c.rx.front();
            c.rx.pop_front();
            return v;
        }
        if (addr >= 0x30 && addr <= 0x3D) {                       // status register (read + burst bit)
            if (addr == 0x3B) {
                const size_t n = c.rx.size() > 127 ? 127 : c.rx.size();
                return (uint8_t)(n | (c.rxOverflow ? 0x80 : 0));
            }
            if (addr == 0x3A) return (uint8_t)(c.txBytesOverride >= 0 ? c.txBytesOverride : (int)c.txfifo.size());
            return c.status[addr];
        }
        return c.cfg[addr];              // configuration register
    }
    if (addr == 0x3F) {                  // TX FIFO (burst write)
        c.txfifo.push_back(b);
    } else if (addr == 0x3E) {           // PATABLE
        c.patable = b;
    } else if (addr < 0x30) {
        const uint8_t reg = (uint8_t)(addr + d);
        c.cfg[reg] = b;
        c.writes.push_back({reg, b});
    }
    return 0x00;
}

/* ---- FreeRTOS -------------------------------------------------------------------------------- */

std::function<void()> g_hostNotifyHook;
bool g_hostFailQueueCaps = false;
bool g_hostFailTaskCreate = false;
TaskHandle_t g_hostCurrentTask = nullptr;
unsigned g_hostNotifies = 0;

namespace {
HostQueue g_capsQueue;                   // the one "PSRAM" queue
unsigned g_wdtResets = 0;

void initQueue(HostQueue* q, UBaseType_t length, UBaseType_t itemSize) {
    q->items.clear();
    q->depth = length;
    q->itemSize = itemSize;
}
}  // namespace

void hostFreertosReset() {
    g_hostNotifyHook = nullptr;
    g_hostFailQueueCaps = false;
    g_hostFailTaskCreate = false;
    g_hostCurrentTask = nullptr;
    g_hostNotifies = 0;
    g_capsQueue.items.clear();
    g_wdtResets = 0;
}

QueueHandle_t xQueueCreateWithCaps(UBaseType_t length, UBaseType_t itemSize, uint32_t) {
    if (g_hostFailQueueCaps) return nullptr;
    initQueue(&g_capsQueue, length, itemSize);
    return &g_capsQueue;
}

QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t itemSize, uint8_t*, StaticQueue_t* buffer) {
    initQueue(buffer, length, itemSize);
    return buffer;
}

SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t* buffer) {
    buffer->count = 0;
    return buffer;
}

TaskHandle_t xTaskCreateStatic(void (*fn)(void*), const char*, uint32_t, void* arg, UBaseType_t prio, StackType_t*,
                               StaticTask_t* tcb) {
    if (g_hostFailTaskCreate) return nullptr;
    tcb->fn = fn;                        // never run by the stub
    tcb->arg = arg;
    tcb->prio = (int)prio;
    return tcb;
}

BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t) {
    if (!q || q->items.size() >= q->depth) return pdFALSE;
    const uint8_t* p = (const uint8_t*)item;
    q->items.emplace_back(p, p + q->itemSize);
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t) {
    if (!q || q->items.empty()) return pdFALSE;
    memcpy(item, q->items.front().data(), q->itemSize);
    q->items.pop_front();
    return pdTRUE;
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) { return q ? (UBaseType_t)q->items.size() : 0; }

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks) {
    if (s && s->count > 0) {
        s->count--;
        return pdTRUE;
    }
    hostAdvanceMillis(ticks);            // the wait times out
    return pdFALSE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s) {
    if (!s) return pdFALSE;
    s->count = 1;
    return pdTRUE;
}

BaseType_t xTaskNotifyGive(TaskHandle_t) {
    g_hostNotifies++;
    return pdTRUE;
}

uint32_t ulTaskNotifyTake(BaseType_t, TickType_t) {
    if (g_hostNotifyHook) g_hostNotifyHook();
    return 0;
}

void vTaskDelay(TickType_t ticks) { delay(ticks); }
TaskHandle_t xTaskGetCurrentTaskHandle() { return g_hostCurrentTask; }
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 1234; }

/* ---- task watchdog --------------------------------------------------------------------------- */

int esp_task_wdt_add(void*) { return 0; }
int esp_task_wdt_reset() {
    g_wdtResets++;
    return 0;
}
unsigned hostTaskWdtResets() { return g_wdtResets; }
