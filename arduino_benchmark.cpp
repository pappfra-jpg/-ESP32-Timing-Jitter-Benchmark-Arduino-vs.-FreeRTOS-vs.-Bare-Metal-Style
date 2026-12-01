/*
 * Level 3: Arduino Framework Timing & Jitter Benchmark
 * Hardware: ESP32 locked to 160 MHz | loopTask runs on Core 1 @ Priority 1
 */

#include <Arduino.h>
#include "esp_cpu.h"

// Uncomment the line below to enable the competing background task on Core 1
// #define ENABLE_LOAD

#define PIN         26
#define N_SAMPLES   10000
#define WARMUP      10
#define CPU_MHZ     160
#define PERIOD_US   1000

static uint32_t stamps[N_SAMPLES];

#ifdef ENABLE_LOAD
static TaskHandle_t busy_handle = NULL;

static void busy_task(void *arg) {
    volatile uint32_t sink = 0;
    portMUX_TYPE spinlock = portMUX_INITIALIZER_UNLOCKED;
    int loop_counter = 0;

    while (1) {
        for (int i = 0; i < 500; i++) {
            sink += (i * 3) ^ esp_random();
        }
        portENTER_CRITICAL(&spinlock);
        for (volatile int j = 0; j < 50; j++) {
            sink++;
        }
        portEXIT_CRITICAL(&spinlock);

        if (++loop_counter >= 200) {
            loop_counter = 0;
            vTaskDelay(1);
        }
    }
}
#endif

void setup() {
    setCpuFrequencyMhz(160); // Lock CPU to 160 MHz to match ESP-IDF baseline
    Serial.begin(115200);
    delay(1000);

    pinMode(PIN, OUTPUT);

#ifdef ENABLE_LOAD
    // Pin background task to Core 1 (same core and priority as Arduino loopTask)
    xTaskCreatePinnedToCore(busy_task, "busy", 2048, NULL, 1, &busy_handle, 1);
#endif

    int level = LOW;
    uint32_t next_us = micros() + PERIOD_US;

    for (int i = 0; i < N_SAMPLES; i++) {
        while ((int32_t)(micros() - next_us) < 0) {
            // Wait for next microsecond boundary
        }

        stamps[i] = esp_cpu_get_cycle_count();
        level = !level;
        digitalWrite(PIN, level);

        next_us += PERIOD_US;
    }

#ifdef ENABLE_LOAD
    if (busy_handle != NULL) {
        vTaskDelete(busy_handle);
    }
#endif

    uint32_t expected = (uint32_t)CPU_MHZ * PERIOD_US;
    uint32_t min_c = UINT32_MAX, max_c = 0;
    uint64_t sum = 0;
    uint32_t max_dev = 0;
    int count = 0;

    for (int i = WARMUP + 1; i < N_SAMPLES; i++) {
        uint32_t diff = stamps[i] - stamps[i - 1];
        if (diff < min_c) min_c = diff;
        if (diff > max_c) max_c = diff;
        sum += diff;
        count++;

        uint32_t dev = (diff > expected) ? (diff - expected) : (expected - diff);
        if (dev > max_dev) max_dev = dev;
    }

    uint32_t total_cycles = stamps[N_SAMPLES - 1] - stamps[0];
    uint32_t total_us = total_cycles / CPU_MHZ;
    uint32_t avg = (uint32_t)(sum / count);
    float max_dev_us = (float)max_dev / (float)CPU_MHZ;

    Serial.printf("Total time    : %lu us (expected ~%d us)\n", (unsigned long)total_us, (N_SAMPLES - 1) * PERIOD_US);
#ifdef ENABLE_LOAD
    Serial.println("--- Arduino Framework, Under Task Load ---");
#else
    Serial.println("--- Arduino Framework, Idle ---");
#endif
    Serial.printf("Expected      : %lu cycles\n", (unsigned long)expected);
    Serial.printf("Min           : %lu cycles\n", (unsigned long)min_c);
    Serial.printf("Max           : %lu cycles\n", (unsigned long)max_c);
    Serial.printf("Average       : %lu cycles\n", (unsigned long)avg);
    Serial.printf("Max deviation : %lu cycles (%.4f us)\n", (unsigned long)max_dev, max_dev_us);
}

void loop() {
    vTaskDelay(portMAX_DELAY);
}
