# ESP32 Timing & Jitter Benchmark: Arduino vs. FreeRTOS vs. Bare-Metal Style

An empirical study measuring periodic task determinism (1 ms GPIO toggle over 10,000 samples) across three software abstraction layers on the ESP32 (`160 MHz` fixed CPU clock, `1000 Hz` RTOS tick rate).

## 1. Benchmark Summary Table

All tests were executed on an **ESP32 (rev v3.1)** locked at **160 MHz** (`160,000 cycles` = `1.000 ms` ideal period) over `10,000` samples (`10` warmup samples discarded).

| Abstraction Layer | Condition | Expected (cycles) | Min (cycles) | Max (cycles) | Average (cycles) | Max Jitter (cycles) | Max Jitter (µs) |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **Bare-Metal Style (Registers)** | Idle (Core 1) | 160,000 | 159,998 | 160,002 | 160,000 | **2** | **0.0125 µs** |
| **Bare-Metal Style (Registers)** | Under ISR Load (137 µs timer) | 160,000 | 157,024 | 162,979 | 160,000 | **2,979** | **18.6187 µs** |
| **FreeRTOS + ESP-IDF HAL** | Idle (Core 0) | 160,000 | 160,000 | 160,000 | 160,000 | **0** | **0.0000 µs** |
| **FreeRTOS + ESP-IDF HAL** | Under Task Load (Priority 5 vs 1) | 160,000 | 158,406 | 161,594 | 160,000 | **1,594** | **9.9625 µs** |
| **Arduino Framework** | Idle (Core 1) | 160,000 | 159,954 | 160,050 | 160,000 | **50** | **0.3125 µs** |
| **Arduino Framework** | Under Task Load (Equal Priority 1) | 160,000 | 66,402 | 253,598 | 160,009 | **93,598** | **584.9875 µs** |

---

## 2. Key Architectural Findings

### A. Bare-Metal Style (Direct Register Polling)
* **Idle (`0.0125 µs` jitter):** Polling the hardware CPU cycle counter (`esp_cpu_get_cycle_count()`) and toggling GPIO 26 directly via `GPIO.out_w1ts` / `GPIO.out_w1tc` achieves sub-15-nanosecond precision. The ±2 cycle spread reflects the 4-instruction granularity of the `while` polling loop.
* **Under ISR Load (`18.62 µs` jitter):** When a non-harmonic hardware timer interrupt (`137 µs` period) fires on Core 1, the CPU pauses the main loop to service the ISR. Because the loop tracks an absolute deadline (`next_deadline += period_cycles`), any delayed toggle (`162,979` cycles) is immediately compensated on the next sample (`157,024` cycles), resulting in **zero long-term clock drift** (`9,999,000 µs` exact total runtime).

### B. FreeRTOS + ESP-IDF HAL (`vTaskDelayUntil`)
* **Idle (`0.00 µs` jitter):** Both the 160 MHz CPU clock and the 1000 Hz RTOS tick timer derive from the same physical crystal oscillator. Without competing tasks, the scheduler wakes the task at the exact same cycle offset every millisecond.
* **Under Task Load (`9.96 µs` jitter):** Pinning `periodic_task` (Priority 5) and `busy_task` (Priority 1) to Core 0 demonstrates **preemptive scheduling**. Whenever `busy_task` enters a critical section (`portENTER_CRITICAL`), interrupts are temporarily masked for ~10 µs (`1,594` cycles), delaying the 1 ms tick interrupt. Once interrupts re-enable, FreeRTOS immediately preempts `busy_task` and restores the schedule on the following tick.

### C. Arduino Framework (`micros()` + `digitalWrite()`)
* **Idle (`0.31 µs` jitter):** Arduino's `setup()` and `loop()` run inside a hidden FreeRTOS task (`loopTask`, Priority 1) on Core 1. Calling `micros()` (64-bit APB timer division) and `digitalWrite()` (pin lookup + register masking) introduces ±50 cycles of software overhead compared to bare-metal registers.
* **Under Task Load (`584.99 µs` jitter):** Because `loopTask` runs at **Priority 1**—the exact same priority as `busy_task`—FreeRTOS cannot preempt `busy_task` immediately. Instead, the two tasks share Core 1 via **round-robin time-slicing** every 1 ms tick (`252,886` cycles late followed by `67,110` cycles catch-up), degrading timing accuracy by nearly **60×** compared to prioritized FreeRTOS tasks.

---

## 3. Repository Structure

* `README.md` — Full benchmark report, methodology, and analysis.
* `freertos_benchmark.c` — Level 1: ESP-IDF FreeRTOS implementation (`IDLE` and `UNDER_LOAD` modes).
* `bare_metal_benchmark.c` — Level 2: Register-level polling implementation (`IDLE` and `ISR_LOAD` modes).
* `arduino_benchmark.cpp` — Level 3: Arduino framework implementation (`IDLE` and `UNDER_LOAD` modes).
* `platformio.ini` — Multi-environment PlatformIO configuration (`espidf` at 1000 Hz tick + `arduino` at 160 MHz).

---

## 4. How to Reproduce

1. **ESP-IDF / FreeRTOS & Bare-Metal (`[env:esp32dev_idf]`):**
   * Set `CONFIG_FREERTOS_HZ=1000` and `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_160=y` in `sdkconfig.defaults`.
   * Toggle `#define TEST_MODE` at the top of `freertos_benchmark.c` or `bare_metal_benchmark.c` to switch between Idle and Load tests.
2. **Arduino (`[env:esp32dev_arduino]`):**
   * Use `setCpuFrequencyMhz(160);` at the start of `setup()` to match the 160 MHz hardware baseline (Arduino defaults to 240 MHz on ESP32).
   * Uncomment `#define ENABLE_LOAD` in `arduino_benchmark.cpp` to spawn the equal-priority competing task on Core 1.
