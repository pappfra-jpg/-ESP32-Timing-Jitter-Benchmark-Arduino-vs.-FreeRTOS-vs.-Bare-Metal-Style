# ESP32 timing & jitter benchmark: bare-metal style vs FreeRTOS vs Arduino - phase 1

A learning project on **timing determinism**: a 1 ms periodic GPIO toggle is implemented at three software layers on an ESP32-WROOM, then disturbed with different loads to see where the delay comes from.

> [!WARNING]
> **Every number here was measured by the CPU it is testing.** No external instrument (logic analyzer, scope) has been used yet. The results show how regular the *software believes* its schedule is, not what happens on the pin. An analyzer would **validate** the findings, not create them: large effects are real because the toggle is executed by the same CPU that was delayed, while sub-microsecond numbers are not trustworthy. See [Limits](#limits-of-the-measurement).

## Setup

ESP32-WROOM dev module (rev v3.1), fixed 160 MHz, FreeRTOS tick 1000 Hz, `-O2`, benchmark pinned to core 1, toggling GPIO 26. PlatformIO espressif32 7.0.1, ESP-IDF 6.0.1 (Arduino framework version not recorded). 10,000 toggles per run, first 10 discarded (9,989 used). Measured December 2026.

## Experiment

Every test toggles the pin once per millisecond and stores the CPU cycle counter just before each toggle (160,000 cycles = 1 ms). Statistics are computed after the run, never during it. Deadlines are absolute, so a late toggle is followed by an early one and the average is always exact: that is why **percentiles** are used.

| | Bare-metal style | FreeRTOS (ESP-IDF) | Arduino |
|---|---|---|---|
| Wait method | busy-wait on cycle counter | `vTaskDelayUntil` (sleeps) | busy-wait on `micros()` |
| Pin access | direct registers | `gpio_set_level()` | `digitalWrite()` |
| Task priority | 5 | 5 | 1 (`loopTask`) |
| Load tested | 137 µs timer ISR (≈ 8.5 µs long); interrupts masked | priority-1 busy task | priority-1 busy task (same priority) |

**Truly bare metal is not possible with ESP-IDF:** the ROM and bootloader always run first and `app_main` always runs inside a FreeRTOS task, so "bare-metal style" means register-level code, one polling task and (in the masked test) interrupts off. Flash cache, shared buses and the second core remain, which makes the ESP32 a poor platform for a true bare-metal comparison. An OS-free environment (e.g. Rust `esp-hal`, not tried) or a simpler MCU would be better for that. Arduino *is* FreeRTOS. The columns differ in wait method, priority and load, not only in software layer, so they are **not a clean comparison of layers**.

**Metrics** (`src/bench_stats.h`): *period error* = time since the previous stamp minus 1 ms; *periods off by > 1 µs*; percentiles p50/p99/p99.9/p100; *toggle gap* = cycles between the stamp and a second counter read right after the toggle (large gaps mean something intervened).

## Results

![Results](docs/img/fig_results.png)

| Test | Periods off > 1 µs | p99 error | Worst error | Toggle cost* |
|---|---|---|---|---|
| Bare-metal, idle | 0 % | 0.03 µs | 0.04 µs | 8 cycles |
| Bare-metal, IRQs masked (99 samples) | 0 % | 0.03 µs | 0.03 µs | 8 cycles |
| Bare-metal, 137 µs ISR | 17.50 % | 11.93 µs | 12.94 µs | 8 cycles |
| FreeRTOS, idle | 0 % | 0 | 0 | 55 cycles |
| FreeRTOS, low-priority load | 0.20 % | 0.24 µs | 593.73 µs | 55 cycles |
| Arduino, idle | 0 % | 0.26 µs | 0.26 µs | 77 cycles |
| Arduino, same-priority load | 98.74 % | 573.02 µs | 581.41 µs | 77 cycles |

\*minimum gap between the two counter reads: the software cost of the toggle path (includes the second read), not the electrical edge.

- **Idle:** all layers hold the schedule within 0.3 µs. FreeRTOS shows exactly 0, probably (unverified) because the tick and the measuring counter share a clock, so a constant delay cancels.
- **Toggle cost** grows with the layer: ~0.05 µs (registers), ~0.34 µs (`gpio_set_level`), ~0.48 µs (`digitalWrite`).
- **ISR:** delays about 8.75 % of toggles (1,748 off periods ÷ 2) by up to 12.96 µs. A simple model, (12.96 µs − 1 µs) / 137 µs = 8.73 %, matches, but this is only a consistency check: the 12.96 µs comes from the same run.
- **Same-priority load (Arduino):** the error is bimodal (about ±0.58 ms) in 98.7 % of periods, consistent with every other toggle being late. Hypothesis (not verified): round-robin time slicing at the 1 ms tick, which equals the toggle period.
- **Lower-priority load (FreeRTOS):** 99.8 % of periods are within 1 µs, but about 10 rare wake-ups are displaced by hundreds of µs. The size changed between runs (≈ 282 µs, then ≈ 594 µs), so the cause is **unknown**.

## Limits of the measurement

![Measurement chain](docs/img/fig_limits.png)

**How much to trust each finding without an analyzer:**

| Finding | Confidence |
|---|---|
| ISR delays ~9 % of toggles by up to ~13 µs | **High** that it happens and for the order of magnitude; exact size unvalidated |
| Same-priority load delays alternate toggles by ~0.58 ms (Arduino) | **High** that it happens; the time-slicing cause is a hypothesis |
| Toggle cost 8 / 55 / 77 cycles | **Medium-high**: CPU-side path cost, includes the second read |
| Rare FreeRTOS outliers of hundreds of µs | **Medium**: probably real, cause unknown |
| Idle jitter below 0.3 µs, FreeRTOS exactly 0 | **Low**: shared clocks and the observer effect dominate |
| Absolute latency to the pin edge | **Not measured** |

Why the large effects are credible: a delayed CPU cannot toggle the pin early. The remaining unobserved part (register write to electrical edge) is expected to be small, but it has not been measured. The gap check bounds the stamp-to-write window: the largest gap seen was 86 cycles (0.54 µs).

1. **No independent observer.** The timestamp is taken before the toggle by the CPU being disturbed. It shows when the code read the clock, not when the pin changed.
2. **The cross-checks are not independent.** Cycle counter vs `esp_timer` (160.000 MHz) uses the same crystal, so only the multiplier is checked. The gap check only covers the short window between stamp and write. The ISR model reuses its own data.
3. **Constant delays are invisible.** They cancel in every metric: absolute latency from deadline to pin edge is **not measured**.
4. **The measurement changes the result.** Between the two runs only the second counter read was added, and the idle worst error moved from 0 to 6 cycles (bare-metal) and from 8 to 42 cycles (Arduino). Sub-microsecond numbers are specific to one build. I did not re-run the old firmware to separate this from run-to-run variation.
5. **Few runs.** Two runs per configuration. The ISR off-count was identical (1,748) in both, the FreeRTOS-load deviations were not (282 µs vs 594 µs).
6. **Known tooling flaws.** Lateness is referenced to the minimum, which shifts the baseline in the FreeRTOS-load row (use period error). "Longest masked section" is measured outside the lock, so it includes preemption (35 µs FreeRTOS, 1,017 µs Arduino are upper bounds). Only percentiles are stored, not raw data. The masked test has only 99 samples. The `arduino_load_prio5` environment is **invalid** (the load never ran) and is kept only for transparency.

**Not claimed:** the real edge timing on the pin, absolute latency, crystal accuracy, "Arduino is slower than FreeRTOS", or that differences below 1 µs are meaningful.

**How to validate:** put a logic analyzer on GPIO 26 and compare edge-to-edge intervals with the tables above. A 24 MS/s analyzer (41.7 ns) can check the µs-scale findings (13 µs ISR delay, 0.6 ms Arduino delays) but not ±6 cycles (37.5 ns). A hardware capture loopback (e.g. MCPWM or RMT) is a partially independent alternative (not yet checked for ESP-IDF 6.0.1).

## Reproduce

Each test is a PlatformIO environment; flash one at a time and read the `===` line of the output to confirm which test ran:

```
pio run -e baremetal_idle -t upload -t monitor
```

`baremetal_idle`, `baremetal_isr`, `baremetal_masked`, `freertos_idle`, `freertos_load`, `arduino_idle`, `arduino_load`. After changing `sdkconfig.defaults`, delete `.pio/` and `sdkconfig.*`. Press EN on the board to repeat a run. ESP-IDF environments select their source file in `src/CMakeLists.txt` (`build_src_filter` does not work with ESP-IDF).

```
├── CMakeLists.txt   platformio.ini   sdkconfig.defaults
├── src/             CMakeLists.txt, bench_stats.h, bare_metal_benchmark.c,
│                    freertos_benchmark.c, arduino_benchmark.cpp
├── results/         raw output of run 1 and run 2
└── docs/            make_figures.py, img/
```

## Next steps

- [ ] Validate with a logic analyzer
- [ ] Fix `arduino_load_prio5` (needs a sleeping periodic task and a load that really runs) and add a polling FreeRTOS variant, so the wait method stops being a confounder
- [ ] Store raw per-period data; reference lateness to the median; measure the critical section inside the lock
- [ ] Investigate the FreeRTOS outliers; repeat each test ≥ 5 times
- [ ] Optional: a true OS-free run (or a simpler MCU) for the bare-metal comparison

No license chosen yet.
