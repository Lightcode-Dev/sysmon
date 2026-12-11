/*
 * Regression tests for system and per-core history.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "history.h"

static struct History h;
static struct SystemStatus st;

int main(void)
{
    int i;

    memset(&h, 0, sizeof(h));
    memset(&st, 0, sizeof(st));

    /* 1. Empty history and invalid indices. */
    assert(history_get(&h, HS_CPU, 0) == HIST_MISSING);
    assert(history_core_get(&h, 0, 0) == HIST_MISSING);
    assert(history_get(&h, -1, 0) == HIST_MISSING);
    puts("PASS: empty system history");

    /* 2. Missing RAM is not zero utilization. */
    history_push(&h, &st);
    assert(history_get(&h, HS_MEM, 0) == HIST_MISSING);
    assert(history_get(&h, HS_CPU, 0) == 0.0f);
    puts("PASS: missing RAM and genuine zero");

    /* 3. CPU and RAM percentages. */
    st.cpu_usage_pct = 25.0f;
    st.ram_total_gb = 8.0f;
    st.ram_avail_gb = 6.0f;

    history_push(&h, &st);

    assert(history_get(&h, HS_CPU, 0) == 25.0f);
    assert(history_get(&h, HS_MEM, 0) == 25.0f);
    assert(history_get(&h, HS_MEM, 1) == HIST_MISSING);
    puts("PASS: CPU and RAM percentages");

    /* 4. Network aggregation. */
    st.num_ifaces = 2;
    st.ifaces[0].rx_rate = 1000.0f;
    st.ifaces[0].tx_rate = 2000.0f;
    st.ifaces[1].rx_rate = 3000.0f;
    st.ifaces[1].tx_rate = 4000.0f;

    history_push(&h, &st);

    assert(history_get(&h, HS_NET_DOWN, 0) == 4000.0f);
    assert(history_get(&h, HS_NET_UP, 0) == 6000.0f);
    puts("PASS: network aggregation");

    /* 5. Disk aggregation excludes stacked devices. */
    st.num_diskio = 5;

    strcpy(st.diskio[0].name, "sda");
    strcpy(st.diskio[1].name, "nvme0n1");
    strcpy(st.diskio[2].name, "dm-0");
    strcpy(st.diskio[3].name, "md0");
    strcpy(st.diskio[4].name, "nbd0");

    for (i = 0; i < st.num_diskio; i++) {
        st.diskio[i].read_rate = 512.0f;
        st.diskio[i].write_rate = 1024.0f;
    }

    history_push(&h, &st);

    assert(history_get(&h, HS_DISK_R, 0) == 1024.0f);
    assert(history_get(&h, HS_DISK_W, 0) == 2048.0f);
    puts("PASS: disk aggregation and stacked devices");

    /* 6. Core rounding, clamping and missing values. */
    st.num_cores = 4;
    st.core_usage_pct[0] = 0.0f;
    st.core_usage_pct[1] = 25.6f;
    st.core_usage_pct[2] = 120.0f;
    st.core_usage_pct[3] = -1.0f;

    history_push(&h, &st);

    assert(history_core_get(&h, 0, 0) == 0.0f);
    assert(history_core_get(&h, 1, 0) == 26.0f);
    assert(history_core_get(&h, 2, 0) == 100.0f);
    assert(history_core_get(&h, 3, 0) == HIST_MISSING);
    assert(history_core_get(&h, 0, 1) == HIST_MISSING);
    puts("PASS: per-core history and missing values");

    /* 7. System and core ring buffer wraparound. */
    for (i = 0; i < HIST_LEN + 17; i++) {
        st.cpu_usage_pct = (float)(i % 101);
        st.core_usage_pct[0] = st.cpu_usage_pct;
        history_push(&h, &st);
    }

    assert(h.count == HIST_LEN);

    for (i = 0; i < HIST_LEN; i++) {
        float expected;

        expected = (float)((HIST_LEN + 16 - i) % 101);

        assert(history_get(&h, HS_CPU, i) == expected);
        assert(history_core_get(&h, 0, i) == expected);
    }

    puts("PASS: system and core ring buffer wraparound");

    /* 8. Bounds checking. */
    assert(history_get(&h, HS_CPU, -1) == HIST_MISSING);
    assert(history_get(&h, HS_CPU, HIST_LEN) == HIST_MISSING);
    assert(history_get(&h, HS_COUNT, 0) == HIST_MISSING);
    assert(history_core_get(&h, -1, 0) == HIST_MISSING);
    assert(history_core_get(&h, MAX_CORES, 0) == HIST_MISSING);
    assert(history_core_get(&h, 0, HIST_LEN) == HIST_MISSING);
    puts("PASS: system and core history bounds");

    puts("ALL 8 SYSTEM HISTORY TESTS PASSED");
    return 0;
}
