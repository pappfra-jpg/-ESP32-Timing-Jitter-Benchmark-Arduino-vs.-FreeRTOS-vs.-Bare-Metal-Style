/*
 * Level 2: Bare-Metal Style (Direct Register Polling) Timing & Jitter Benchmark
 * Hardware: ESP32 @ 160 MHz | Pinned to Core 1
 */

#include <stdio.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "soc/gpio_struct.h"
#include "esp_cpu.h"
#include "esp_task_wdt.h"
#include "esp_attr.h"

// Uncomment the line below to enable the 137 us Hardware Timer ISR load
// #define ENABLE_ISR_LOAD

#define PIN         26
#define N_SAMPLES   10000
#define WARMUP      10
#define CPU_MHZ     160
#define PERIOD_MS   1

static uint32_t stamps[N_SAMPLES];

#ifdef ENABLE_ISR_LOAD
static volatile uint32_t isr_sink = 0;

static bool IRAM_ATTR timer_isr_callback(gptimer_handle_t timer, const gptimer_alarm_event_data_t *edata, void *user_ctx)
{
    // Simulate short hardware peripheral work (~5-8 us)
    for (int i = 0; i < 120; i++) {
        isr_sink += (i * 7) ^ 0x5A;
    }
    return false;
}
#endif

static void bare_metal_task(void *arg)
{
    const uint32_t period_cycles = (uint32_t)CPU_MHZ * 1000u * PERIOD_MS;
    const uint32_t pin_mask = (1UL << PIN);
    int level = 0;

#ifdef ENABLE_ISR_LOAD
    gptimer_handle_t gptimer = NULL;
    gptimer_config_t timer_config = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000, // 1 MHz = 1 us resolution
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&timer_config, &gptimer));

    gptimer_alarm_config_t alarm_config = {
        .reload_count = 0,
        .alarm_count = 137, // Prime interval to sweep across 1000 us period
        .flags.auto_reload_on_alarm = true,
    };
    ESP_ERROR_CHECK(gptimer_set_alarm_action(gptimer, &alarm_config));

    gptimer_event_callbacks_t cbs = {
        .on_alarm = timer_isr_callback,
    };
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(gptimer, &cbs, NULL));
    ESP_ERROR_CHECK(gptimer_enable(gptimer));
    ESP_ERROR_CHECK(gptimer_start(gptimer));
#endif

    uint32_t next_deadline = esp_cpu_get_cycle_count() + period_cycles;

    for (int i = 0; i < N_SAMPLES; i++) {
        while ((int32_t)(esp_cpu_get_cycle_count() - next_deadline) < 0) {
            // Busy-wait polling CPU cycle counter
        }

        stamps[i] = esp_cpu_get_cycle_count();

        level = !level;
        if (level) {
            GPIO.out_w1ts = pin_mask; // Write 1 To Set (atomic HIGH)
        } else {
            GPIO.out_w1tc = pin_mask; // Write 1 To Clear (atomic LOW)
        }

        next_deadline += period_cycles;
    }

#ifdef ENABLE_ISR_LOAD
    ESP_ERROR_CHECK(gptimer_stop(gptimer));
    ESP_ERROR_CHECK(gptimer_disable(gptimer));
    ESP_ERROR_CHECK(gptimer_del_timer(gptimer));
#endif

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

        uint32_t dev = (diff > period_cycles) ? (diff - period_cycles) : (period_cycles - diff);
        if (dev > max_dev) max_dev = dev;
    }

    uint32_t total_cycles = stamps[N_SAMPLES - 1] - stamps[0];
    uint32_t total_us = total_cycles / CPU_MHZ;
    uint32_t avg = (uint32_t)(sum / count);
    float max_dev_us = (float)max_dev / (float)CPU_MHZ;

    printf("Total time    : %lu us (expected ~%d us)\n", (unsigned long)total_us, (N_SAMPLES - 1) * PERIOD_MS * 1000);
#ifdef ENABLE_ISR_LOAD
    printf("--- Bare-Metal Style (Registers), Under ISR Load ---\n");
#else
    printf("--- Bare-Metal Style (Registers), Idle ---\n");
#endif
    printf("Expected      : %lu cycles\n", (unsigned long)period_cycles);
    printf("Min           : %lu cycles\n", (unsigned long)min);
    printf("Max           : %lu cycles\n", (unsigned long)max);
    printf("Average       : %lu cycles\n", (unsigned long)avg);
    printf("Max deviation : %lu cycles (%.4f us)\n", (unsigned long)max_dev, max_dev_us);

    vTaskDelete(NULL);
}

void app_main(void)
{
    esp_task_wdt_deinit();

    gpio_reset_pin(PIN);
    gpio_set_direction(PIN, GPIO_MODE_OUTPUT);

    xTaskCreatePinnedToCore(bare_metal_task, "bare_metal", 4096, NULL, 5, NULL, 1);
}
