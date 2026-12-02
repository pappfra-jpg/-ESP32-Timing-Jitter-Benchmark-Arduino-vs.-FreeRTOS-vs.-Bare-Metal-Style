# ESP32 Real-Time Timing & Jitter Benchmark

A multi-tier benchmarking suite for measuring scheduling determinism, interrupt latency, and clock jitter across three abstraction levels on the **ESP32** (running at **160 MHz**, `CONFIG_FREERTOS_HZ = 1000`, pinned to **Core 1**):

1. **Level 1 (`freertos_benchmark.c`)** — FreeRTOS + ESP-IDF HAL (`vTaskDelayUntil` + `gpio_set_level`)
2. **Level 2 (`bare_metal_benchmark.c`)** — Bare-Metal Polling (CPU cycle counter `CCOUNT` busy-wait + direct `GPIO.out_w1ts`/`w1tc` registers)
3. **Level 3 (`arduino_benchmark.cpp`)** — Arduino Framework (`micros()` polling + `digitalWrite` inside `loopTask`)

---

## Architecture & Test Matrix

Each benchmark toggles **GPIO 26** every **1,000 µs (1 kHz)** for `N_SAMPLES = 10,000` iterations (~10 seconds), recording the exact CPU cycle count immediately before each pin toggle.

| Level | File | Wake Mechanism | GPIO Method | Supported Build Flags |
| :--- | :--- | :--- | :--- | :--- |
| **1** | `freertos_benchmark.c` | `vTaskDelayUntil()` (1 ms tick) | `gpio_set_level()` | `(none)`, `-DENABLE_LOAD` |
| **2** | `bare_metal_benchmark.c` | `esp_cpu_get_cycle_count()` spin | `GPIO.out_w1ts` / `w1tc` | `(none)`, `-DENABLE_ISR_LOAD`, `-DENABLE_MASKED` |
| **3** | `arduino_benchmark.cpp` | `micros()` spin loop | `digitalWrite()` | `(none)`, `-DENABLE_LOAD`, `-DBENCH_LOOP_PRIO=5` |

### Stress Modes
* **Idle (`none`)**: Only the benchmark task runs on `BENCH_CORE` (Core 1).
* **Task Load (`-DENABLE_LOAD`)**: Spawns a priority-1 `busy` task on the same core performing arithmetic/RNG work and brief `portENTER_CRITICAL` spinlocks (simulating driver critical sections).
* **ISR Load (`-DENABLE_ISR_LOAD`)**: Fires a hardware `gptimer` ISR every **137 µs** (prime period to sweep across the 1,000 µs phase) executing simulated peripheral work (~8.5 µs max).
* **Interrupts Masked (`-DENABLE_MASKED`)**: Wraps 110 periods (~110 ms, safely under the 300 ms interrupt watchdog) in `portENTER_CRITICAL` to isolate pure hardware clock behavior.

---

## Understanding the Statistics (`bench_stats.h`)

To avoid startup transients, the first `WARMUP = 10` samples are discarded, leaving `m = N_SAMPLES - WARMUP - 1` (`9,989` samples in standard runs) for analysis. All deltas use unsigned 32-bit subtraction before casting to `int32_t` to handle `CCOUNT` rollover cleanly.

### 1. Period Error (`period[k]`)
Measures cycle-to-cycle interval consistency:
\[\text{period}[k] = (\text{stamps}[i] - \text{stamps}[i-1]) - \text{expected\_cycles}\]
* **Interpretation**: Shows immediate step-to-step stability. Because the schedule uses an absolute target (`vTaskDelayUntil` or `next_deadline += period`), a single late wake-up produces **two** spikes: a positive error when late, followed by an equal negative error on the next cycle as it catches back up.
* **`periods off by > 1 us`**: Counts samples where \(\vert{}\text{period}[k]\vert{} > \text{CPU\_MHZ}\) (160 cycles at 160 MHz).

### 2. Lateness vs. Ideal (`lateness[k]`)
Measures phase deviation against an ideal, drift-free clock anchored at `stamps[warmup]`:
\[\text{raw\_late}[k] = (\text{stamps}[i] - \text{stamps}[\text{warmup}]) - (i - \text{warmup}) \times \text{expected\_cycles}\]
\[\text{lateness}[k] = \text{raw\_late}[k] - \min(\text{raw\_late})\]
* **Interpretation**: A single delayed wake-up appears **once** rather than twice, and any long-term clock drift appears as a linear trend. Subtracting \(\min(\text{raw\_late})\) normalizes the baseline to `0.00 µs` so constant wake-up/interrupt latency offsets disappear (and if `stamps[warmup]` itself was delayed, subtracting the minimum re-anchors the grid to the earliest on-time sample).

### 3. Percentiles (`p0`, `p50`, `p99`, `p99.9`, `p100`)
The arrays are sorted via `qsort` and sampled at `0%` (min), `50%` (median), `99%`, `99.9%`, and `100%` (worst-case max) in both raw CPU cycles and microseconds (`cycles / CPU_MHZ`).

---

## Benchmark Results (160 MHz, Core 1)

### Summary Table

| Benchmark Mode | Off > 1 µs | Period Error (`p50` / `p99` / `p100`) | Lateness vs. Ideal (`p50` / `p99` / `p100`) | Max Masked / ISR |
| :--- | :---: | :---: | :---: | :---: |
| **Bare-metal (Masked)** | `0.00%` | `-0.01` / `+0.04` / `+0.04 µs` | `0.03` / `0.04` / `0.04 µs` | — |
| **Bare-metal (Idle)** | `0.00%` | `0.00` / `0.00` / `0.00 µs` | `0.00` / `0.00` / `0.00 µs` | — |
| **Bare-metal (ISR 137 µs)** | `17.50%` | `0.00` / `+11.70` / `+12.70 µs` | `0.00` / `+11.70` / `+12.70 µs` | `8.48 µs` (ISR) |
| **FreeRTOS + HAL (Idle)** | `0.00%` | `0.00` / `0.00` / `0.00 µs` | `0.00` / `0.00` / `0.00 µs` | — |
| **FreeRTOS + HAL (Load)** | `0.22%` | `0.00` / `+0.24` / `+281.86 µs` | `281.73` / `281.97` / `292.07 µs` | `35.21 µs` (Crit) |
| **Arduino (Idle, Prio 1)** | `0.00%` | `-0.05` / `+0.05` / `+0.05 µs` | `0.00` / `0.05` / `0.05 µs` | — |
| **Arduino (Load, Prio 1)** | `98.74%` | `+0.21` / `+588.88` / `+598.19 µs` | `0.53` / `589.04` / `598.69 µs` | `1014.43 µs` (Crit) |
| **Arduino (Load, Prio 5)** | `0.00%` | `0.00` / `0.00` / `0.00 µs` | `0.00` / `0.00` / `0.00 µs` | `0.00 µs` *(starved)* |

---

### Graphical Comparison

#### 1. Worst-Case Lateness vs. Ideal (`p100` Jitter, Log-Scaled Visual)
```text
Bare-metal (Masked)      |▏ 0.04 µs
Bare-metal (Idle)        |  0.00 µs
FreeRTOS + HAL (Idle)    |  0.00 µs
Arduino (Idle, Prio 1)   |▏ 0.05 µs
Arduino (Load, Prio 5)*  |  0.00 µs  (*busy_task starved)
Bare-metal (ISR 137 µs)  |███ 12.70 µs
FreeRTOS + HAL (Load)    |██████████████████████████████ 292.07 µs
Arduino (Load, Prio 1)   |████████████████████████████████████████████████████████████ 598.69 µs
                         +---------+---------+---------+---------+---------+---------+
                         0        100       200       300       400       500       600 µs
```

#### 2. Tail Latency (`p99` Lateness vs. Ideal)
```text
Bare-metal (Masked)      |▏ 0.04 µs
Bare-metal (Idle)        |  0.00 µs
FreeRTOS + HAL (Idle)    |  0.00 µs
Arduino (Idle, Prio 1)   |▏ 0.05 µs
Bare-metal (ISR 137 µs)  |██ 11.70 µs
FreeRTOS + HAL (Load)    |████████████████████████████ 281.97 µs
Arduino (Load, Prio 1)   |███████████████████████████████████████████████████████████ 589.04 µs
                         +---------+---------+---------+---------+---------+---------+
                         0        100       200       300       400       500       600 µs
```

#### 3. Percentage of Periods Off by > 1 µs
```text
Bare-metal (Masked)      |   0.00 %
Bare-metal (Idle)        |   0.00 %
FreeRTOS + HAL (Idle)    |   0.00 %
Arduino (Idle, Prio 1)   |   0.00 %
Arduino (Load, Prio 5)*  |   0.00 %
FreeRTOS + HAL (Load)    |▏  0.22 %  (22 / 9,989 samples)
Bare-metal (ISR 137 µs)  |██████████▌ 17.50 % (1,748 / 9,989 samples)
Arduino (Load, Prio 1)   |███████████████████████████████████████████████████████████▍ 98.74 %
                         +---------+---------+---------+---------+---------+---------+
                         0%       20%       40%       60%       80%       100%
```

---

## Key Engineering Insights

1. **Cooperative RTOS Blocking vs. Spin-Waiting (`Arduino Prio 1` vs. `Prio 5`)**:
   * At default priority (`1`), Arduino's `loopTask` shares Core 1 equally with `busy_task`. FreeRTOS time-slices them every 1 ms tick, causing **98.74%** of periods to miss by up to **~598 µs**.
   * Raising `loopTask` to priority `5` eliminates jitter (`0.00 µs`), **but completely starves** `busy_task` (`0 cycles` executed) because `micros()` busy-waiting never yields. In production, use `vTaskDelayUntil()` (Level 1) so lower-priority tasks and the Task Watchdog (`TWDT`) can run.
2. **Why `FreeRTOS + HAL (Load)` shows `p50 = 281.73 µs` lateness**:
   * Notice that `period error` has `p50 = 0.00 µs` and only `0.22%` of periods off by > 1 µs, yet median lateness is `281.73 µs`. This occurs because `stamps[warmup]` itself was delayed by ~281.73 µs during an early preemption, while subsequent ticks snapped back to the exact 1 ms hardware tick grid (`min_late = -281.73 µs`), shifting the normalized zero-baseline.
3. **Hardware ISR Preemption (`Bare-metal ISR Load`)**:
   * Even without RTOS context switches, a 137 µs hardware timer ISR (~8.48 µs body + interrupt entry/exit overhead) hits 17.5% of polling deadlines, bounding worst-case jitter to **12.70 µs**.

---

## Building & Running (PlatformIO)

Configure `platformio.ini` using `BENCH_APP` and `BENCH_DEFS`:

```ini
; Example: ESP-IDF FreeRTOS Benchmark with Load
[env:freertos_load]
platform = espressif32
framework = espidf
board = esp32dev
board_build.cmake_extra_args = -DBENCH_APP=1 -DBENCH_DEFS=ENABLE_LOAD

; Example: ESP-IDF Bare-Metal with 137 us ISR Load
[env:baremetal_isr]
platform = espressif32
framework = espidf
board = esp32dev
board_build.cmake_extra_args = -DBENCH_APP=2 -DBENCH_DEFS=ENABLE_ISR_LOAD

; Example: Arduino Framework with Load at Priority 5
[env:arduino_load_p5]
platform = espressif32
framework = arduino
board = esp32dev
build_flags = -DBENCH_APP=3 -DENABLE_LOAD -DBENCH_LOOP_PRIO=5
```
