/*
 * Level 1: FreeRTOS + ESP-IDF HAL Timing & Jitter Benchmark
 * Hardware: ESP32 @ 160 MHz | RTOS Tick: 1000 Hz (CONFIG_FREERTOS_HZ=1000)
 */

#include <stdio.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_cpu.h"
#include "esp_random.h"

// Uncomment the line below to enable the competing background task on Core 0
// #define ENABLE_LOAD

#define PIN         26
#define N_SAMPLES   10000
#define WARMUP      10
#define CPU_MHZ     160
#define PERIOD_MS   1

static uint32_t stamps[N_SAMPLES];

#ifdef ENABLE_LOAD
static TaskHandle_t busy_handle = NULL;

static void busy_task(void *arg)
{
    volatile uint32_t sink = 0;
    portMUX_TYPE spinlock = portMUX_INITIALIZER_UNLOCKED;
    int loop_counter = 0;

    while (1) {
        for (int i = 0; i < 500; i++) {
            sink += (i * 3) ^ esp_random();
        }

        // Simulate a driver briefly masking interrupts
        portENTER_CRITICAL(&spinlock);
        for (volatile int j = 0; j < 50; j++) {
            sink++;
        }
        portEXIT_CRITICAL(&spinlock);

        // Yield briefly every 200 loops so IDLE0 can reset the Task Watchdog
        if (++loop_counter >= 200) {
            loop_counter = 0;
            vTaskDelay(1);
        }
    }
}
#endif

static void periodic_task(void *arg)
{
    TickType_t last_wake = xTaskGetTickCount();
    int level = 0;

    for (int i = 0; i < N_SAMPLES; i++) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(PERIOD_MS));
        stamps[i] = esp_cpu_get_cycle_count();
        level = !level;
        gpio_set_level(PIN, level);
    }

#ifdef ENABLE_LOAD
    if (busy_handle != NULL) {
        vTaskDelete(busy_handle);
    }
#endif

    uint32_t expected = (uint32_t)CPU_MHZ * 1000u * PERIOD_MS;
    uint32_t min = UINT32_MAX, max = 0;
    uint64_t sum = 0;
    uint32_t max_dev = 0;
    int count = 0;

    for (int i = WARMUP + 1; i < N_SAMPLES; i++) {
        uint32_t diff = stamps[i] - stamps[i - 1];
        if (diff < min) min = diff;
        if (diff > max) max = diff;
        sum += diff;
        count++;

        uint32_t dev = (diff > expected) ? (diff - expected) : (expected - diff);
        if (dev > max_dev) max_dev = dev;
    }

    uint32_t total_cycles = stamps[N_SAMPLES - 1] - stamps[0];
    uint32_t total_us = total_cycles / CPU_MHZ;
    uint32_t avg = (uint32_t)(sum / count);
    float max_dev_us = (float)max_dev / (float)CPU_MHZ;

    printf("Total time    : %lu us (expected ~%d us)\n", (unsigned long)total_us, (N_SAMPLES - 1) * PERIOD_MS * 1000);
#ifdef ENABLE_LOAD
    printf("--- FreeRTOS + HAL, Under Task Load ---\n");
#else
    printf("--- FreeRTOS + HAL, Idle ---\n");
#endif
    printf("Tick rate     : %d Hz\n", CONFIG_FREERTOS_HZ);
    printf("Expected      : %lu cycles\n", (unsigned long)expected);
    printf("Min           : %lu cycles\n", (unsigned long)min);
    printf("Max           : %lu cycles\n", (unsigned long)max);
    printf("Average       : %lu cycles\n", (unsigned long)avg);
    printf("Max deviation : %lu cycles (%.4f us)\n", (unsigned long)max_dev, max_dev_us);

    vTaskDelete(NULL);
}

void app_main(void)
{
    gpio_reset_pin(PIN);
    gpio_set_direction(PIN, GPIO_MODE_OUTPUT);

#ifdef ENABLE_LOAD
    xTaskCreatePinnedToCore(busy_task, "busy", 2048, NULL, 1, &busy_handle, 0);
#endif
    xTaskCreatePinnedToCore(periodic_task, "periodic", 4096, NULL, 5, NULL, 0);
}
