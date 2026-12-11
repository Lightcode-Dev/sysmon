#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "history.h"

static struct History h;
static struct SystemStatus st;

static void set_gpu(struct GpuInfo *g, const char *id,
                    int util, float used, int asleep)
{
    memset(g, 0, sizeof(*g));
    strcpy(g->id, id);
    strcpy(g->vendor, "NVIDIA");
    strcpy(g->name, "Test GPU");
    g->util_pct = util;
    g->mem_total_gb = 8.0f;
    g->mem_used_gb = used;
    g->asleep = asleep;
}

static void expect(int gpu, int series, int age,
                   float expected)
{
    float actual;

    h.gpu_selected = gpu;
    actual = history_get(&h, series, age);

    if (actual != expected) {
        fprintf(stderr,
                "FAIL: GPU %d series %d age %d: "
                "expected %.2f, got %.2f\n",
                gpu, series, age, expected, actual);
    }

    assert(actual == expected);
}

int main(void)
{
    struct GpuInfo tmp;
    int i;

    memset(&h, 0, sizeof(h));
    memset(&st, 0, sizeof(st));

    /* 1. Empty history. */
    expect(0, HS_GPU, 0, HIST_MISSING);
    puts("PASS: empty GPU history");

    /* 2. Two identical models, different PCI addresses. */
    st.gpu.available = 1;
    st.gpu.count = 2;

    set_gpu(&st.gpu.dev[0], "0000:01:00.0",
            75, 4.0f, 0);
    set_gpu(&st.gpu.dev[1], "0000:02:00.0",
            25, 2.0f, 0);

    history_push(&h, &st);

    assert(h.gpu_seen == 2);
    expect(0, HS_GPU, 0, 75.0f);
    expect(1, HS_GPU, 0, 25.0f);
    expect(0, HS_VRAM, 0, 50.0f);
    expect(1, HS_VRAM, 0, 25.0f);
    puts("PASS: independent GPU and VRAM histories");

    /* 3. Enumeration order changes. */
    tmp = st.gpu.dev[0];
    st.gpu.dev[0] = st.gpu.dev[1];
    st.gpu.dev[1] = tmp;

    st.gpu.dev[0].util_pct = 35;
    st.gpu.dev[1].util_pct = 85;

    history_push(&h, &st);

    expect(0, HS_GPU, 0, 85.0f);
    expect(1, HS_GPU, 0, 35.0f);
    expect(0, HS_GPU, 1, 75.0f);
    expect(1, HS_GPU, 1, 25.0f);
    puts("PASS: stable identity after enumeration change");

    /* 4. Suspend GPU 0, leaving stale metrics populated. */
    st.gpu.dev[1].asleep = 1;

    history_push(&h, &st);

    expect(0, HS_GPU, 0, HIST_MISSING);
    expect(0, HS_VRAM, 0, HIST_MISSING);
    expect(0, HS_GPU, 1, 85.0f);
    expect(1, HS_GPU, 0, 35.0f);
    assert(h.gpu_asleep[0] == 1);
    puts("PASS: suspended GPU ignores stale measurements");

    /* 5. Resume GPU 0 at genuine zero utilization. */
    st.gpu.dev[1].asleep = 0;
    st.gpu.dev[1].util_pct = 0;
    st.gpu.dev[1].mem_used_gb = 0.0f;

    history_push(&h, &st);

    expect(0, HS_GPU, 0, 0.0f);
    expect(0, HS_VRAM, 0, 0.0f);
    expect(0, HS_GPU, 1, HIST_MISSING);
    expect(0, HS_GPU, 2, 85.0f);
    assert(h.gpu_asleep[0] == 0);
    puts("PASS: resume preserves history and genuine zero");

    /* 6. GPU 0 disappears temporarily. */
    st.gpu.count = 1;
    history_push(&h, &st);

    expect(0, HS_GPU, 0, HIST_MISSING);
    expect(1, HS_GPU, 0, 35.0f);
    assert(h.gpu_seen == 2);
    puts("PASS: temporarily absent GPU");

    /* 7. GPU 0 returns. */
    st.gpu.count = 2;
    st.gpu.dev[1].util_pct = 60;

    history_push(&h, &st);

    expect(0, HS_GPU, 0, 60.0f);
    expect(0, HS_GPU, 1, HIST_MISSING);
    assert(h.gpu_seen == 2);
    puts("PASS: returning GPU retains identity");

    /* 8. Add a GPU after history already exists. */
    st.gpu.count = 3;
    set_gpu(&st.gpu.dev[2], "0000:03:00.0",
            45, 1.0f, 0);

    history_push(&h, &st);

    assert(h.gpu_seen == 3);
    expect(2, HS_GPU, 0, 45.0f);
    expect(2, HS_GPU, 1, HIST_MISSING);
    puts("PASS: newly discovered GPU has no false history");

    /* 9. Fill and wrap the ring buffer. */
    for (i = 0; i < HIST_LEN + 17; i++) {
        st.gpu.dev[0].util_pct = i % 101;
        st.gpu.dev[1].util_pct = 100 - (i % 101);
        history_push(&h, &st);
    }

    assert(h.count == HIST_LEN);

    for (i = 0; i < HIST_LEN; i++) {
        expect(1, HS_GPU, i,
               (float)((HIST_LEN + 16 - i) % 101));
        expect(0, HS_GPU, i,
               (float)(100 -
               ((HIST_LEN + 16 - i) % 101)));
    }

    puts("PASS: ring buffer wraparound");

    /* 10. Invalid selection and history bounds. */
    expect(-1, HS_GPU, 0, HIST_MISSING);
    expect(MAX_GPUS, HS_GPU, 0, HIST_MISSING);
    expect(0, HS_GPU, -1, HIST_MISSING);
    expect(0, HS_GPU, HIST_LEN, HIST_MISSING);
    expect(0, HS_COUNT, 0, HIST_MISSING);
    puts("PASS: invalid selection and history bounds");

    printf("History structure: %lu bytes\n",
           (unsigned long)sizeof(h));

    puts("ALL 10 GPU HISTORY TESTS PASSED");
    return 0;
}
