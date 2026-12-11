/*
 * sysmon - live terminal system monitor
 * Copyright (C) 2026 Nathan Burke
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/\>.
 */
#define _POSIX_C_SOURCE 200809L   /* before any #include: keeps -ansi builds happy with the system headers */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include "gpu.h"
#include "gpu_amd.h"
#include "gpu_intel.h"
#include "gpu_sysfs.h"

/* We do not include NVIDIA's header (it is not always installed). Instead we declare the few
   types NVML uses, copied from its documented layout, and look the functions up by name. */
__extension__ typedef unsigned long long nvml_u64;   /* "long long" is not C90, hence __extension__ */

struct nvml_pci {
    char bus_id_legacy[16];
    unsigned int domain, bus, device;
    unsigned int pci_device_id, pci_subsystem_id;
    char bus_id[32];
};

static int (*p_pci)(void *, struct nvml_pci *);
static char g_id[MAX_GPUS][32];

struct nvml_util { unsigned int gpu; unsigned int memory; };
struct nvml_mem { nvml_u64 total; nvml_u64 free; nvml_u64 used; };   /* bytes */

#define NVML_TEMPERATURE_GPU 0
#define NVML_CLOCK_GRAPHICS 0
#define NVML_CLOCK_MEM 2

/* Every NVML call returns 0 on success. A handle to one GPU is an opaque pointer. */
static int (*p_init)(void);
static int (*p_shutdown)(void);
static int (*p_count)(unsigned int *);
static int (*p_handle)(unsigned int, void **);
static int (*p_name)(void *, char *, unsigned int);
static int (*p_util)(void *, struct nvml_util *);
static int (*p_meminfo)(void *, struct nvml_mem *);
static int (*p_temp)(void *, int, unsigned int *);
static int (*p_power)(void *, unsigned int *);        /* milliwatts */
static int (*p_limit)(void *, unsigned int *);        /* milliwatts */
static int (*p_fan)(void *, unsigned int *);
static int (*p_clock)(void *, int, unsigned int *);   /* MHz */

static void *g_lib;                    /* the dlopen handle, NULL when not loaded */
static int g_tried;                    /* 1 once we have tried to load it (we only try once) */
static int g_ok;                       /* 1 if loading and initialising worked */
static int g_count;
static void *g_dev[MAX_GPUS];
static char g_name[MAX_GPUS][48];

/* Look one function up by name. dlsym returns a plain pointer, and C90 does not allow
   converting that to a function pointer with a cast, so copy the bytes across instead. */
#define LOAD(fp, sym) do { void *p_ = dlsym(g_lib, sym); memcpy(&(fp), &p_, sizeof(p_)); } while (0)

static int gpu_open(void) {
    unsigned int n, i;
    size_t k;
    char buf[96];

    g_lib = dlopen("libnvidia-ml.so.1", RTLD_LAZY);
    if (g_lib == NULL) g_lib = dlopen("libnvidia-ml.so", RTLD_LAZY);
    if (g_lib == NULL) return 0;                  /* no NVIDIA driver here */

    LOAD(p_init, "nvmlInit_v2");
    LOAD(p_shutdown, "nvmlShutdown");
    LOAD(p_count, "nvmlDeviceGetCount_v2");
    LOAD(p_handle, "nvmlDeviceGetHandleByIndex_v2");
    LOAD(p_name, "nvmlDeviceGetName");
    LOAD(p_pci, "nvmlDeviceGetPciInfo_v3");
    LOAD(p_util, "nvmlDeviceGetUtilizationRates");
    LOAD(p_meminfo, "nvmlDeviceGetMemoryInfo");
    LOAD(p_temp, "nvmlDeviceGetTemperature");
    LOAD(p_power, "nvmlDeviceGetPowerUsage");
    LOAD(p_limit, "nvmlDeviceGetEnforcedPowerLimit");
    LOAD(p_fan, "nvmlDeviceGetFanSpeed");
    LOAD(p_clock, "nvmlDeviceGetClockInfo");

    /* The first four are essential; the rest are optional and just show "n/a" if missing */
    if (p_init == NULL || p_shutdown == NULL || p_count == NULL || p_handle == NULL) {
        dlclose(g_lib);
        g_lib = NULL;
        return 0;
    }
    if (p_init() != 0) {
        dlclose(g_lib);
        g_lib = NULL;
        return 0;
    }
    n = 0;
    if (p_count(&n) != 0 || n == 0) {
        p_shutdown();
        dlclose(g_lib);
        g_lib = NULL;
        return 0;
    }
    if (n > MAX_GPUS) n = MAX_GPUS;
    g_count = 0;
    for (i = 0; i < n; i++) {
        if (p_handle(i, &g_dev[g_count]) != 0) continue;
        g_name[g_count][0] = '\0';
        if (p_name != NULL && p_name(g_dev[g_count], buf, sizeof(buf)) == 0) {
            buf[sizeof(buf) - 1] = '\0';
            for (k = 0; k < sizeof(g_name[0]) - 1 && buf[k] != '\0'; k++) g_name[g_count][k] = buf[k];
            g_name[g_count][k] = '\0';                      /* the name is cut to fit, if too long */
        } else {
            strcpy(g_name[g_count], "GPU");
        }
        {
            struct nvml_pci pci;
            unsigned int domain, bus, dev, func;

            memset(&pci, 0, sizeof(pci));
            snprintf(g_id[g_count], sizeof(g_id[0]),
                     "nvidia-%u", i);

            if (p_pci != NULL &&
                p_pci(g_dev[g_count], &pci) == 0) {
                pci.bus_id[31] = '\0';
                if (sscanf(pci.bus_id, "%x:%x:%x.%x",
                           &domain, &bus, &dev, &func) == 4)
                    snprintf(g_id[g_count], sizeof(g_id[0]),
                             "%04x:%02x:%02x.%x",
                             domain, bus, dev, func);
            }
        }
        g_count++;
    }
    if (g_count == 0) {
        p_shutdown();
        dlclose(g_lib);
        g_lib = NULL;
        return 0;
    }
    return 1;
}

/* The NVIDIA GPUs, through NVML. Fills out[0..] and returns how many there are (0 without NVML). */
static int nvml_update(struct GpuInfo *out, int max) {
    int i;
    unsigned int v;
    struct nvml_util u;
    struct nvml_mem m;
    struct GpuInfo *d;
    int n;

    if (!g_tried) {                    /* first call: try to load the library, once */
        g_tried = 1;
        g_ok = gpu_open();
    }
    if (!g_ok) return 0;
    n = (g_count < max) ? g_count : max;
    for (i = 0; i < n; i++) {
        d = &out[i];
        memset(d, 0, sizeof(*d));
        strcpy(d->vendor, "NVIDIA");
        strcpy(d->id, g_id[i]);
        strcpy(d->name, g_name[i]);
        if (strncmp(d->name, "NVIDIA ", 7) == 0) memmove(d->name, d->name + 7, strlen(d->name + 7) + 1);
        d->util_pct = -1;
        d->mem_ctrl_pct = -1;
        d->mem_total_gb = 0.0f;
        d->mem_used_gb = -1.0f;
        d->temp = -1;
        d->power_w = -1;
        d->power_limit_w = -1;
        d->fan_pct = -1;
        d->clock_mhz = 0;
        d->mem_clock_mhz = 0;

        if (p_util != NULL && p_util(g_dev[i], &u) == 0) {
            d->util_pct = (int)u.gpu;
            d->mem_ctrl_pct = (int)u.memory;
        }
        if (p_meminfo != NULL && p_meminfo(g_dev[i], &m) == 0) {
            d->mem_total_gb = (float)((double)m.total / 1073741824.0);
            d->mem_used_gb = (float)((double)m.used / 1073741824.0);
        }
        if (p_temp != NULL && p_temp(g_dev[i], NVML_TEMPERATURE_GPU, &v) == 0) d->temp = (int)v;
        if (p_power != NULL && p_power(g_dev[i], &v) == 0) d->power_w = (int)((v + 500u) / 1000u);
        if (p_limit != NULL && p_limit(g_dev[i], &v) == 0) d->power_limit_w = (int)((v + 500u) / 1000u);
        if (p_fan != NULL && p_fan(g_dev[i], &v) == 0) d->fan_pct = (int)v;
        if (p_clock != NULL && p_clock(g_dev[i], NVML_CLOCK_GRAPHICS, &v) == 0) d->clock_mhz = (int)v;
        if (p_clock != NULL && p_clock(g_dev[i], NVML_CLOCK_MEM, &v) == 0) d->mem_clock_mhz = (int)v;
    }
    return n;
}

void gpu_update(struct GpuStatus *status) {
    int n, total, asleep;
    struct GpuInfo sleepers[MAX_GPUS];

#ifdef SYSMON_TEST_ROOT                  /* set only by the tests, to read a made-up directory tree */
    gpu_set_root(SYSMON_TEST_ROOT);
#endif
    /* On a laptop with hybrid graphics the NVIDIA card is usually powered down, and asking NVML
       about it would wake it up (and cost battery). So look at its power state in sysfs first: if
       any detected NVIDIA card is asleep, avoid NVML polling. */
    total = nvidia_sleep_check(sleepers, MAX_GPUS, &asleep);
    if (total > 0 && asleep > 0) {
        memcpy(status->dev, sleepers, (size_t)total * sizeof(sleepers[0]));
        n = total;
    } else {
        n = nvml_update(status->dev, MAX_GPUS);
        if (n == 0 && total > 0) {
            memcpy(status->dev, sleepers,
                   (size_t)total * sizeof(sleepers[0]));
            n = total;
        } else if (n == 1 && total == 1) {
            /* One unambiguous PCI device, even on older NVML. */
            strcpy(status->dev[0].id, sleepers[0].id);
        }
    }
    n += amd_scan(status->dev + n, MAX_GPUS - n);
    n += intel_scan(status->dev + n, MAX_GPUS - n);
    status->count = n;
    status->available = (n > 0);
}

void gpu_shutdown(void) {
    amd_shutdown();
    intel_shutdown();
    if (g_ok && p_shutdown != NULL) p_shutdown();
    if (g_lib != NULL) dlclose(g_lib);
    g_lib = NULL;
    g_ok = 0;
}
