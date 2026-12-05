/*
 * Level 3: Arduino framework timing & jitter benchmark.
 *
 * Modes (build flags in platformio.ini):
 *   (none)             idle
 *   -DENABLE_LOAD      a busy task (priority 1) pinned to the same core as loopTask
 *   -DBENCH_LOOP_PRIO=5  raise loopTask's priority for the run (default: leave at 1)
 *
 * Note: Arduino's setup()/loop() run inside the FreeRTOS task "loopTask",
 * normally on core 1, so BENCH_CORE should stay 1 in this environment.
 */
#ifndef BENCH_APP
#define BENCH_APP 0
#endif

#if BENCH_APP == 3

#include <Arduino.h>
#include "esp_cpu.h"
#include "esp_timer.h"
#include "bench_stats.h"

#ifndef BENCH_CORE
#define BENCH_CORE 1
#endif

#define PIN         26
#define N_SAMPLES   10000
#define WARMUP      10
#define CPU_MHZ     160
#define PERIOD_US   1000

static uint32_t stamps[N_SAMPLES];
static uint16_t gaps[N_SAMPLES];   // cycles from the stamp to a 2nd read right after the toggle (saturates at 65535)

#ifdef ENABLE_LOAD
static TaskHandle_t busy_handle = NULL;
static volatile uint32_t crit_max_cycles = 0;

static void busy_task(void *arg) {
    volatile uint32_t sink = 0;
    portMUX_TYPE spinlock = portMUX_INITIALIZER_UNLOCKED;
    int loop_counter = 0;

    while (1) {
        for (int i = 0; i < 500; i++) {
            sink += (i * 3) ^ esp_random();
        }
        uint32_t c0 = esp_cpu_get_ccount();
        portENTER_CRITICAL(&spinlock);
        for (volatile int j = 0; j < 50; j++) {
            sink++;
        }
        portEXIT_CRITICAL(&spinlock);
        uint32_t c = esp_cpu_get_ccount() - c0;
        if (c > crit_max_cycles) crit_max_cycles = c;

        if (++loop_counter >= 200) {
            loop_counter = 0;
            vTaskDelay(1);
        }
    }
}
#endif

void setup() {
    setCpuFrequencyMhz(CPU_MHZ);     // Arduino defaults to 240 MHz; match the IDF runs
    Serial.begin(115200);
    delay(1000);

    pinMode(PIN, OUTPUT);

#ifdef BENCH_LOOP_PRIO
    vTaskPrioritySet(NULL, BENCH_LOOP_PRIO);
#endif

#ifdef ENABLE_LOAD
    xTaskCreatePinnedToCore(busy_task, "busy", 2048, NULL, 1, &busy_handle, BENCH_CORE);
#endif

    const uint32_t expected = (uint32_t)CPU_MHZ * PERIOD_US;
    int level = LOW;
    int64_t t_first_us = 0, t_last_us = 0;
    uint32_t next_us = micros() + PERIOD_US;

    for (int i = 0; i < N_SAMPLES; i++) {
        while ((int32_t)(micros() - next_us) < 0) {
            // wait for the next microsecond boundary
        }

        stamps[i] = esp_cpu_get_ccount();   // stamp first, then toggle
        level = !level;
        digitalWrite(PIN, level);
        {
            uint32_t g = esp_cpu_get_ccount() - stamps[i];
            gaps[i] = (g > 65535u) ? 65535u : (uint16_t)g;
        }

        if (i == 0)             t_first_us = esp_timer_get_time();
        if (i == N_SAMPLES - 1) t_last_us  = esp_timer_get_time();

        next_us += PERIOD_US;
    }

#ifdef ENABLE_LOAD
    if (busy_handle != NULL) {
        vTaskDelete(busy_handle);
    }
#endif

    uint32_t span_cycles = stamps[N_SAMPLES - 1] - stamps[0];
    int64_t span_us = t_last_us - t_first_us;

#ifdef ENABLE_LOAD
    printf("\n=== Arduino, under task load ===\n");
#else
    printf("\n=== Arduino, idle ===\n");
#endif
#ifdef BENCH_LOOP_PRIO
    const int prio = BENCH_LOOP_PRIO;
#else
    const int prio = 1;
#endif
    printf("config: cpu=%d MHz, core=%d, loop prio=%d, n=%d\n",
           CPU_MHZ, BENCH_CORE, prio, N_SAMPLES);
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
}

void loop() {
    vTaskDelay(portMAX_DELAY);
}

#endif  // BENCH_APP == 3
