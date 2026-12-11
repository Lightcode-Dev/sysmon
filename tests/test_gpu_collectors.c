/*
 * Regression tests for production GPU collectors.
 * All sysfs data is simulated. NVML and perf calls are intercepted.
 */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>
#include <dlfcn.h>
#include "gpu.h"
#include "gpu_sysfs.h"

static char root[] = "/tmp/sysmon-gpu-XXXXXX";
static int nvml_calls;
static int perf_calls;
static long fake_seconds = 100;

void *__wrap_dlopen(const char *name, int flags)
{
    (void)name;
    (void)flags;
    nvml_calls++;
    return NULL;
}

long __wrap_syscall(long number, ...)
{
    (void)number;
    perf_calls++;
    return -1;
}

int __wrap_clock_gettime(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    ts->tv_sec = fake_seconds;
    ts->tv_nsec = 0;
    return 0;
}

static void cleanup(void)
{
    char command[256];

    snprintf(command, sizeof(command), "rm -rf -- %s", root);
    if (system(command) != 0)
        fprintf(stderr, "Warning: GPU fixture cleanup failed.\n");
}

static void directories(const char *relative)
{
    char path[512];
    char *p;

    snprintf(path, sizeof(path), "%s/%s", root, relative);

    for (p = path + strlen(root) + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(path, 0700);
            *p = '/';
        }
    }

    (void)mkdir(path, 0700);
}

static void put(const char *relative, const char *value)
{
    char path[512];
    char parent[512];
    char *slash;
    FILE *f;

    snprintf(parent, sizeof(parent), "%s", relative);
    slash = strrchr(parent, '/');

    if (slash != NULL) {
        *slash = '\0';
        directories(parent);
    }

    snprintf(path, sizeof(path), "%s/%s", root, relative);

    f = fopen(path, "w");
    assert(f != NULL);
    assert(fputs(value, f) >= 0);
    assert(fclose(f) == 0);
}

static void link_path(const char *relative, const char *dest)
{
    char path[512];
    char parent[512];
    char *slash;

    snprintf(parent, sizeof(parent), "%s", relative);
    slash = strrchr(parent, '/');

    if (slash != NULL) {
        *slash = '\0';
        directories(parent);
    }

    snprintf(path, sizeof(path), "%s/%s", root, relative);
    assert(symlink(dest, path) == 0);
}

#define NV "sys/bus/pci/devices/0000:01:00.0/"
#define NV2 "sys/bus/pci/devices/0000:04:00.0/"
#define AMD "sys/bus/pci/devices/0000:03:00.0/"
#define INTEL "sys/bus/pci/devices/0000:00:02.0/"
#define RC6 "sys/class/drm/card1/gt/gt0/"

static void setup(void)
{
    assert(mkdtemp(root) != NULL);
    assert(atexit(cleanup) == 0);

    put(NV "vendor", "0x10de\n");
    put(NV "class", "0x030000\n");
    put(NV "device", "0x2182\n");
    put(NV "power/runtime_status", "suspended\n");
    link_path(NV "driver", "/fake/drivers/nvidia");

    put(NV2 "vendor", "0x10de\n");
    put(NV2 "class", "0x030000\n");
    put(NV2 "device", "0x2182\n");
    put(NV2 "power/runtime_status", "active\n");
    link_path(NV2 "driver", "/fake/drivers/nvidia");

    put(AMD "vendor", "0x1002\n");
    put(AMD "device", "0x73ff\n");
    put(AMD "revision", "0xc7\n");
    put(AMD "power/runtime_status", "suspended\n");
    link_path(AMD "driver", "/fake/drivers/amdgpu");

    link_path("sys/class/drm/card0/device",
              "../../../bus/pci/devices/0000:03:00.0");

    put(INTEL "vendor", "0x8086\n");
    put(INTEL "device", "0x9bc4\n");
    put(INTEL "power/runtime_status", "suspended\n");
    link_path(INTEL "driver", "/fake/drivers/i915");

    link_path("sys/class/drm/card1/device",
              "../../../bus/pci/devices/0000:00:02.0");

    put(RC6 "rc6_enable", "0\n");
    put(RC6 "rc6_residency_ms", "1000\n");
    put(RC6 "rps_act_freq_mhz", "900\n");

    put("sys/bus/event_source/devices/i915/type", "17\n");
    put("sys/bus/event_source/devices/i915/events/rcs0-busy",
        "config=0x1\n");

    gpu_set_root(root);
}

static struct GpuStatus status;

static struct GpuInfo *find_gpu(const char *id)
{
    int i;

    for (i = 0; i < status.count; i++) {
        if (strcmp(status.dev[i].id, id) == 0)
            return &status.dev[i];
    }

    assert(0);
    return NULL;
}

static void unknown(struct GpuInfo *g)
{
    assert(g->util_pct == -1);
    assert(g->mem_used_gb == -1.0f);
    assert(g->mem_total_gb == 0.0f);
    assert(g->temp == -1);
    assert(g->power_w == -1);
    assert(g->clock_mhz == 0);
}

int main(void)
{
    struct GpuInfo *g;

    setup();

    /* 1. Cold start with suspended devices. */
    gpu_update(&status);

    assert(status.available);
    assert(status.count == 4);
    assert(nvml_calls == 0);
    assert(perf_calls == 0);

    g = find_gpu("0000:01:00.0");
    assert(g->asleep);
    unknown(g);

    g = find_gpu("0000:03:00.0");
    assert(g->asleep);
    unknown(g);

    g = find_gpu("0000:00:02.0");
    assert(g->asleep);
    assert(g->shared_mem);
    unknown(g);

    puts("PASS: suspended GPU cold start");

    /* 2. Mixed NVIDIA power states bypass NVML. */
    g = find_gpu("0000:04:00.0");
    assert(!g->asleep);
    unknown(g);
    assert(nvml_calls == 0);

    puts("PASS: mixed NVIDIA power states");

    /* 3. AMD initialization must wait until resume.
       The load and hwmon files only appear now. */
    put(AMD "gpu_busy_percent", "67\n");
    put(AMD "mem_busy_percent", "25\n");
    put(AMD "mem_info_vram_total", "8589934592\n");
    put(AMD "mem_info_vram_used", "2147483648\n");
    put(AMD "hwmon/hwmon0/temp1_input", "51000\n");
    put(AMD "power/runtime_status", "active\n");

    gpu_update(&status);

    g = find_gpu("0000:03:00.0");

    assert(!g->asleep);
    assert(g->util_pct == 67);
    assert(g->mem_ctrl_pct == 25);
    assert(g->mem_total_gb == 8.0f);
    assert(g->mem_used_gb == 2.0f);
    assert(g->temp == 51);

    puts("PASS: deferred AMD initialization");

    /* 4. AMD suspension must hide stale measurements. */
    put(AMD "power/runtime_status", "suspended\n");

    gpu_update(&status);

    g = find_gpu("0000:03:00.0");
    assert(g->asleep);
    unknown(g);

    puts("PASS: suspended AMD measurements");

    /* 5. Genuine zero is not an unavailable value. */
    put(AMD "gpu_busy_percent", "0\n");
    put(AMD "mem_info_vram_used", "0\n");
    put(AMD "power/runtime_status", "active\n");

    gpu_update(&status);

    g = find_gpu("0000:03:00.0");
    assert(!g->asleep);
    assert(g->util_pct == 0);
    assert(g->mem_used_gb == 0.0f);

    puts("PASS: AMD resume and genuine zero");

    /* 6. Intel RC6 and PMU setup must be deferred.
       RC6 was disabled during discovery but is enabled now. */
    put(RC6 "rc6_enable", "1\n");
    put(INTEL "power/runtime_status", "active\n");

    gpu_update(&status);

    g = find_gpu("0000:00:02.0");

    assert(!g->asleep);
    assert(g->clock_mhz == 900);
    assert(g->util_est);
    assert(g->util_pct == -1);
    assert(perf_calls == 1);

    puts("PASS: deferred Intel RC6 and PMU initialization");

    /* 7. 750 ms asleep in a 1000 ms interval = 25% busy. */
    fake_seconds++;
    put(RC6 "rc6_residency_ms", "1750\n");

    gpu_update(&status);

    g = find_gpu("0000:00:02.0");
    assert(g->util_pct == 25);
    assert(g->util_est);
    assert(perf_calls == 1);

    puts("PASS: Intel residency utilization");

    /* 8. Suspend and discard the old residency baseline. */
    put(INTEL "power/runtime_status", "suspended\n");

    gpu_update(&status);

    g = find_gpu("0000:00:02.0");
    assert(g->asleep);
    unknown(g);

    fake_seconds += 10;
    put(RC6 "rc6_residency_ms", "11750\n");
    put(INTEL "power/runtime_status", "active\n");

    gpu_update(&status);

    g = find_gpu("0000:00:02.0");
    assert(!g->asleep);
    assert(g->util_pct == -1);

    fake_seconds++;
    put(RC6 "rc6_residency_ms", "12750\n");

    gpu_update(&status);

    assert(find_gpu("0000:00:02.0")->util_pct == 0);
    assert(perf_calls == 1);

    puts("PASS: Intel suspend and resume baseline");

    /* 9. NVIDIA resumes but NVML is unavailable. */
    put(NV "power/runtime_status", "active\n");

    gpu_update(&status);

    assert(nvml_calls == 2);
    assert(status.count == 4);

    g = find_gpu("0000:01:00.0");
    assert(!g->asleep);
    unknown(g);

    g = find_gpu("0000:04:00.0");
    assert(!g->asleep);
    unknown(g);

    puts("PASS: NVIDIA fallback retains PCI identities");

    /* 10. Subsequent suspension retains device identity. */
    put(NV "power/runtime_status", "suspended\n");

    gpu_update(&status);

    assert(status.count == 4);
    assert(nvml_calls == 2);
    assert(find_gpu("0000:01:00.0")->asleep);
    assert(!find_gpu("0000:04:00.0")->asleep);
    assert(!find_gpu("0000:03:00.0")->asleep);
    assert(!find_gpu("0000:00:02.0")->asleep);

    puts("PASS: stable GPU identities across power states");

    gpu_shutdown();

    puts("ALL 10 GPU COLLECTOR TESTS PASSED");
    return 0;
}
