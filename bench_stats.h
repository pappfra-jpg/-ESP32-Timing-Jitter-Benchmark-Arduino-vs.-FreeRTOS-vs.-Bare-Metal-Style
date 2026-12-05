#pragma once
/*
 * Shared statistics for all three benchmarks.
 *
 * Input: one cycle-counter stamp per period (taken just before the GPIO toggle).
 * Two views of jitter are reported:
 *   - "period error": (time between consecutive stamps) - expected period.
 *     A single late wake-up shows up twice (late, then early to catch up).
 *   - "lateness vs ideal": how far each stamp is from a perfect schedule that
 *     starts at stamps[warmup]. A single late event shows up once, and drift
 *     would show up as a trend. The smallest value is subtracted so the
 *     constant offset (e.g. the fixed interrupt latency) disappears.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int bench_cmp_i32(const void *a, const void *b)
{
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

static inline void bench_print_percentiles(const char *label, int32_t *v, int m, uint32_t mhz)
{
    qsort(v, m, sizeof(int32_t), bench_cmp_i32);
    const double p[] = {0.0, 50.0, 99.0, 99.9, 100.0};
    printf("%s:", label);
    for (int k = 0; k < 5; k++) {
        int idx = (int)((p[k] / 100.0) * (m - 1));
        printf("  p%g=%ld (%.2f us)", p[k], (long)v[idx], (double)v[idx] / mhz);
    }
    printf("\n");
}

static inline void bench_report(const uint32_t *stamps, int n, int warmup,
                                uint32_t expected, uint32_t mhz)
{
    int m = n - warmup - 1;
    int32_t *period = (int32_t *)malloc(m * sizeof(int32_t));
    int32_t *late   = (int32_t *)malloc(m * sizeof(int32_t));
    if (!period || !late) {
        printf("bench_report: out of memory\n");
        free(period);
        free(late);
        return;
    }

    int32_t min_late = INT32_MAX;
    for (int k = 0; k < m; k++) {
        int i = warmup + 1 + k;
        // Unsigned subtraction first, so counter wrap-around is handled correctly.
        period[k] = (int32_t)(stamps[i] - stamps[i - 1]) - (int32_t)expected;
        late[k]   = (int32_t)(stamps[i] - stamps[warmup]
                              - (uint32_t)(i - warmup) * expected);
        if (late[k] < min_late) min_late = late[k];
    }

    int off = 0;
    for (int k = 0; k < m; k++) {
        late[k] -= min_late;
        if (abs(period[k]) > (int)mhz) off++;      // period off by more than 1 us
    }

    printf("samples used          : %d\n", m);
    printf("periods off by > 1 us : %d (%.2f %%)\n", off, 100.0 * off / m);
    bench_print_percentiles("period error     ", period, m, mhz);
    bench_print_percentiles("lateness vs ideal", late, m, mhz);

    free(period);
    free(late);
}

/*
 * "Read twice" check. The benchmark takes a timestamp just before the toggle and
 * a second one right after it. The gap between them is normally a small constant
 * (the cost of the toggle itself). If an interrupt or a task switch lands between
 * the two reads, the toggle is delayed but the first timestamp still looks on time:
 * the gap then becomes large. So large gaps reveal delays the main statistics miss.
 *
 * Limits: the second read may happen before the write has physically reached the
 * pin, and the gap says nothing about the pin's electrical response. Only an
 * external observer (logic analyzer) sees the real edge.
 */
static inline void bench_report_gaps(const uint16_t *gaps, int n, int warmup, uint32_t mhz)
{
    uint32_t gmin = 65535u, gmax = 0;
    for (int i = warmup + 1; i < n; i++) {
        if (gaps[i] < gmin) gmin = gaps[i];
        if (gaps[i] > gmax) gmax = gaps[i];
    }
    int big = 0;
    for (int i = warmup + 1; i < n; i++) {
        if ((uint32_t)gaps[i] > gmin + mhz) big++;       // more than 1 us above the typical gap
    }
    int m = n - warmup - 1;
    printf("toggle gap (stamp -> 2nd read): min=%lu max=%lu cycles (max %.2f us)%s\n",
           (unsigned long)gmin, (unsigned long)gmax, (double)gmax / mhz,
           gmax >= 65535u ? "  [saturated]" : "");
    printf("samples with gap > min+1us    : %d of %d (%.2f %%)\n", big, m, 100.0 * big / m);
}
