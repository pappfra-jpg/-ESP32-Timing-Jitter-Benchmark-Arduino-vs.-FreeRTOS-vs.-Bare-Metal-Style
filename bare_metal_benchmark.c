/*
 * Level 2: Bare-metal style (direct register polling) timing & jitter benchmark.
 *
 * Modes (selected by build flags in platformio.ini):
 *   (none)             idle: nothing else runs on the benchmark core
 *   -DENABLE_ISR_LOAD  a 137 us hardware-timer ISR runs on the same core
 *   -DENABLE_MASKED    interrupts masked for the whole (short) run: the cleanest
 *                      baseline, because even the 1 kHz RTOS tick cannot fire.
 *                      Kept to ~100 periods so the interrupt watchdog (default
 *                      timeout about 300 ms; check your config) does not reset
 *                      the chip. Repeat the run several times for more data.
 */
typedef int bench_baremetal_dummy_t;   // avoids an empty translation unit

#ifndef BENCH_APP
#define BENCH_APP 0
#endif

#if BENCH_APP == 2

#include <stdio.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "soc/gpio_struct.h"
#include "esp_cpu.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "esp_attr.h"
#include "bench_stats.h"
#ifdef ENABLE_ISR_LOAD
#include "driver/gptimer.h"
#endif

#ifndef BENCH_CORE
#define BENCH_CORE 1
#endif

#define PIN         26
#define WARMUP      10
#define CPU_MHZ     CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ
#define PERIOD_MS   1
#define TASK_PRIO   5

#ifdef ENABLE_MASKED
#define N_SAMPLES   110          // ~110 ms with interrupts masked
#else
#define N_SAMPLES   10000
#endif

#if defined(CONFIG_COMPILER_OPTIMIZATION_PERF)
#define OPT_STR "-O2"
#elif defined(CONFIG_COMPILER_OPTIMIZATION_SIZE)
#define OPT_STR "-Os"
#elif defined(CONFIG_COMPILER_OPTIMIZATION_DEBUG)
#define OPT_STR "-Og"
#else
#define OPT_STR "unknown"
#endif

#if defined(ENABLE_ISR_LOAD)
#define MODE_STR "ISR load (137 us timer)"
#elif defined(ENABLE_MASKED)
#define MODE_STR "interrupts masked"
#else
#define MODE_STR "idle"
#endif

static uint32_t stamps[N_SAMPLES];
static uint16_t gaps[N_SAMPLES];   // cycles from the stamp to a 2nd read right after the toggle (saturates at 65535)

#ifdef ENABLE_ISR_LOAD
static volatile uint32_t isr_sink = 0;
static volatile uint32_t isr_count = 0;
static volatile uint32_t isr_max_cycles = 0;

static bool IRAM_ATTR timer_isr_callback(gptimer_handle_t timer,
                                         const gptimer_alarm_event_data_t *edata,
                                         void *user_ctx)
{
    uint32_t t0 = esp_cpu_get_cycle_count();
    for (int i = 0; i < 120; i++) {
        isr_sink += (i * 7) ^ 0x5A;          // simulated peripheral work
    }
    uint32_t d = esp_cpu_get_cycle_count() - t0;
    if (d > isr_max_cycles) isr_max_cycles = d;   // measured, not assumed
    isr_count++;
    return false;
}
#endif

static void bare_metal_task(void *arg)
{
    const uint32_t period_cycles = (uint32_t)CPU_MHZ * 1000u * PERIOD_MS;
    const uint32_t pin_mask = (1UL << PIN);
    int level = 0;
    int64_t t_first_us = 0, t_last_us = 0;

#ifdef ENABLE_ISR_LOAD
    gptimer_handle_t gptimer = NULL;
    gptimer_config_t timer_config = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,                // 1 us per tick
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&timer_config, &gptimer));
    gptimer_alarm_config_t alarm_config = {
        .reload_count = 0,
        .alarm_count = 137,                      // prime, sweeps across the 1000 us period
        .flags.auto_reload_on_alarm = true,
    };
    ESP_ERROR_CHECK(gptimer_set_alarm_action(gptimer, &alarm_config));
    gptimer_event_callbacks_t cbs = { .on_alarm = timer_isr_callback };
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(gptimer, &cbs, NULL));
    ESP_ERROR_CHECK(gptimer_enable(gptimer));
    ESP_ERROR_CHECK(gptimer_start(gptimer));
#endif

#ifdef ENABLE_MASKED
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&lock);
#endif

    uint32_t next_deadline = esp_cpu_get_cycle_count() + period_cycles;

    for (int i = 0; i < N_SAMPLES; i++) {
        while ((int32_t)(esp_cpu_get_cycle_count() - next_deadline) < 0) {
            // busy-wait on the CPU cycle counter
        }

        stamps[i] = esp_cpu_get_cycle_count();   // stamp first, then toggle

        level = !level;
        if (level) {
            GPIO.out_w1ts = pin_mask;            // write-1-to-set: pin high
        } else {
            GPIO.out_w1tc = pin_mask;            // write-1-to-clear: pin low
        }
        {
            uint32_t g = esp_cpu_get_cycle_count() - stamps[i];
            gaps[i] = (g > 65535u) ? 65535u : (uint16_t)g;
        }

        // Second clock for the cross-check (taken after the toggle, so it does
        // not affect the stamps; its small cost is negligible over ~10 s).
        if (i == 0)             t_first_us = esp_timer_get_time();
        if (i == N_SAMPLES - 1) t_last_us  = esp_timer_get_time();

        next_deadline += period_cycles;          // absolute schedule: no drift
    }

#ifdef ENABLE_MASKED
    portEXIT_CRITICAL(&lock);
#endif

#ifdef ENABLE_ISR_LOAD
    ESP_ERROR_CHECK(gptimer_stop(gptimer));
    ESP_ERROR_CHECK(gptimer_disable(gptimer));
    ESP_ERROR_CHECK(gptimer_del_timer(gptimer));
#endif

    uint32_t span_cycles = stamps[N_SAMPLES - 1] - stamps[0];
    int64_t span_us = t_last_us - t_first_us;

    printf("\n=== Bare-metal style, %s ===\n", MODE_STR);
    printf("config: cpu=%d MHz, tick=%d Hz, core=%d, prio=%d, opt=%s, n=%d\n",
           CPU_MHZ, CONFIG_FREERTOS_HZ, BENCH_CORE, TASK_PRIO, OPT_STR, N_SAMPLES);
    printf("expected period       : %lu cycles\n", (unsigned long)period_cycles);
    printf("span by cycle counter : %lu cycles (%.1f us at nominal %d MHz)\n",
           (unsigned long)span_cycles, (double)span_cycles / CPU_MHZ, CPU_MHZ);
    printf("span by esp_timer     : %lld us\n", (long long)span_us);
    if (span_us > 0) {
        printf("measured CPU clock    : %.3f MHz (should match nominal)\n",
               (double)span_cycles / (double)span_us);
    }
#ifdef ENABLE_ISR_LOAD
    printf("ISR: %lu calls, longest %lu cycles (%.2f us)\n",
           (unsigned long)isr_count, (unsigned long)isr_max_cycles,
           (double)isr_max_cycles / CPU_MHZ);
#endif
    bench_report(stamps, N_SAMPLES, WARMUP, period_cycles, CPU_MHZ);
    bench_report_gaps(gaps, N_SAMPLES, WARMUP, CPU_MHZ);

    vTaskDelete(NULL);
}

void app_main(void)
{
    // The polling loop never yields, so the idle task on its core would starve
    // and trip the task watchdog. Disabled for this benchmark only.
    esp_task_wdt_deinit();

    gpio_reset_pin(PIN);
    gpio_set_direction(PIN, GPIO_MODE_OUTPUT);

    xTaskCreatePinnedToCore(bare_metal_task, "bare_metal", 8192, NULL,
                            TASK_PRIO, NULL, BENCH_CORE);
}

#endif  // BENCH_APP == 2
