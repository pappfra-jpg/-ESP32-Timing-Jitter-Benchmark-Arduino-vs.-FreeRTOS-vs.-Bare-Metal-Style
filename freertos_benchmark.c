/*
 * Level 1: FreeRTOS + ESP-IDF HAL timing & jitter benchmark.
 *
 * Modes (build flags in platformio.ini):
 *   (none)         idle: only the periodic task (priority 5) on BENCH_CORE
 *   -DENABLE_LOAD  a priority-1 busy task on the same core, which also masks
 *                  interrupts briefly (portENTER_CRITICAL), like a driver would.
 */
typedef int bench_freertos_dummy_t;   // avoids an empty translation unit

#ifndef BENCH_APP
#define BENCH_APP 0
#endif

#if BENCH_APP == 1

#include <stdio.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_cpu.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "bench_stats.h"

_Static_assert(CONFIG_FREERTOS_HZ >= 1000, "FreeRTOS tick must be >= 1000 Hz for a 1 ms period");

#ifndef BENCH_CORE
#define BENCH_CORE 1
#endif

#define PIN         26
#define N_SAMPLES   10000
#define WARMUP      10
#define CPU_MHZ     CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ
#define PERIOD_MS   1
#define TASK_PRIO   5

#if defined(CONFIG_COMPILER_OPTIMIZATION_PERF)
#define OPT_STR "-O2"
#elif defined(CONFIG_COMPILER_OPTIMIZATION_SIZE)
#define OPT_STR "-Os"
#elif defined(CONFIG_COMPILER_OPTIMIZATION_DEBUG)
#define OPT_STR "-Og"
#else
#define OPT_STR "unknown"
#endif

static uint32_t stamps[N_SAMPLES];
static uint16_t gaps[N_SAMPLES];   // cycles from the stamp to a 2nd read right after the toggle (saturates at 65535)

#ifdef ENABLE_LOAD
static TaskHandle_t busy_handle = NULL;
static volatile uint32_t crit_max_cycles = 0;   // longest interrupt-masked section

static void busy_task(void *arg)
{
    volatile uint32_t sink = 0;
    portMUX_TYPE spinlock = portMUX_INITIALIZER_UNLOCKED;
    int loop_counter = 0;

    while (1) {
        for (int i = 0; i < 500; i++) {
            sink += (i * 3) ^ esp_random();
        }

        uint32_t c0 = esp_cpu_get_cycle_count();
        portENTER_CRITICAL(&spinlock);
        for (volatile int j = 0; j < 50; j++) {
            sink++;
        }
        portEXIT_CRITICAL(&spinlock);
        uint32_t c = esp_cpu_get_cycle_count() - c0;   // measured, not assumed
        if (c > crit_max_cycles) crit_max_cycles = c;

        // Yield briefly every 200 loops so the idle task can run
        if (++loop_counter >= 200) {
            loop_counter = 0;
            vTaskDelay(1);
        }
    }
}
#endif

static void periodic_task(void *arg)
{
    const uint32_t expected = (uint32_t)CPU_MHZ * 1000u * PERIOD_MS;
    TickType_t last_wake = xTaskGetTickCount();
    int level = 0;
    int64_t t_first_us = 0, t_last_us = 0;

    for (int i = 0; i < N_SAMPLES; i++) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(PERIOD_MS));
        stamps[i] = esp_cpu_get_cycle_count();      // stamp first, then toggle
        level = !level;
        gpio_set_level(PIN, level);
        {
            uint32_t g = esp_cpu_get_cycle_count() - stamps[i];
            gaps[i] = (g > 65535u) ? 65535u : (uint16_t)g;
        }

        if (i == 0)             t_first_us = esp_timer_get_time();
        if (i == N_SAMPLES - 1) t_last_us  = esp_timer_get_time();
    }

#ifdef ENABLE_LOAD
    if (busy_handle != NULL) {
        vTaskDelete(busy_handle);
    }
#endif

    uint32_t span_cycles = stamps[N_SAMPLES - 1] - stamps[0];
    int64_t span_us = t_last_us - t_first_us;

#ifdef ENABLE_LOAD
    printf("\n=== FreeRTOS + HAL, under task load ===\n");
#else
    printf("\n=== FreeRTOS + HAL, idle ===\n");
#endif
    printf("config: cpu=%d MHz, tick=%d Hz, core=%d, prio=%d, opt=%s, n=%d\n",
           CPU_MHZ, CONFIG_FREERTOS_HZ, BENCH_CORE, TASK_PRIO, OPT_STR, N_SAMPLES);
    printf("expected period       : %lu cycles\n", (unsigned long)expected);
    printf("span by cycle counter : %lu cycles (%.1f us at nominal %d MHz)\n",
           (unsigned long)span_cycles, (double)span_cycles / CPU_MHZ, CPU_MHZ);
    printf("span by esp_timer     : %lld us\n", (long long)span_us);
    if (span_us > 0) {
        printf("measured CPU clock    : %.3f MHz (should match nominal)\n",
               (double)span_cycles / (double)span_us);
    }
#ifdef ENABLE_LOAD
    printf("longest masked section: %lu cycles (%.2f us)\n",
           (unsigned long)crit_max_cycles, (double)crit_max_cycles / CPU_MHZ);
#endif
    bench_report(stamps, N_SAMPLES, WARMUP, expected, CPU_MHZ);
    bench_report_gaps(gaps, N_SAMPLES, WARMUP, CPU_MHZ);

    vTaskDelete(NULL);
}

void app_main(void)
{
    gpio_reset_pin(PIN);
    gpio_set_direction(PIN, GPIO_MODE_OUTPUT);

#ifdef ENABLE_LOAD
    xTaskCreatePinnedToCore(busy_task, "busy", 2048, NULL, 1, &busy_handle, BENCH_CORE);
#endif
    xTaskCreatePinnedToCore(periodic_task, "periodic", 8192, NULL,
                            TASK_PRIO, NULL, BENCH_CORE);
}

#endif  // BENCH_APP == 1
