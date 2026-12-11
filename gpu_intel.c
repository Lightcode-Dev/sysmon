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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "gpu_intel.h"
#include "gpu_sysfs.h"

/* What sysfs tells us about an Intel GPU, which has no sensors of its own on integrated parts:
     the clock it actually runs at (MHz), and
     how long it has spent in its deepest sleep state ("RC6" on i915, "GT C6" on xe), as a counter
     of milliseconds. Over an interval, the share of time NOT asleep is a good measure of how
     busy the GPU was: 100% minus the sleep share. It is an estimate (the GPU is awake while it
     waits for work too), but it needs no special permission, unlike the per-engine counters that
     intel_gpu_top reads through perf.
   The files differ between the drivers (names checked against the Linux source):
     i915: <card>/gt/gt0/rps_act_freq_mhz and rc6_residency_ms, or on older kernels
           <card>/gt_act_freq_mhz and <card>/power/rc6_residency_ms
     xe:   <card>/device/tile0/gt0/freq0/act_freq and gtidle/idle_residency_ms
   When we are allowed to (root, CAP_PERFMON, or perf_event_paranoid at 0 or less) the i915 driver's
   perf counters are used instead: the time each engine (render, copy, video, video enhance) spent
   busy, which are the numbers intel_gpu_top shows; the busiest engine is reported. That is exact
   where the sleep-state estimate saturates: a video encode keeps the GPU awake, and so "100%",
   while using a fraction of it.
   Reading the residency counter wakes a GPU that is powered down, so the power state is checked
   first. Intel's integrated GPU is always PCI device 0000:00:02.0; anything else is a card with
   its own memory (which we do not read yet). */

#define PMU_ENGINES 6

/* The start of the kernel's struct perf_event_attr (the first 64 bytes, PERF_ATTR_SIZE_VER0), which is all
   we need. It is declared here because the kernel's own header uses unnamed unions that C90 lacks. */
__extension__ typedef unsigned long long perf_u64;
struct perf_attr {
    unsigned int type;             /* the PMU's number, from sysfs */
    unsigned int size;
    perf_u64 config;               /* which counter */
    perf_u64 sample_period;        /* 0: we only count, we never sample */
    perf_u64 sample_type;
    perf_u64 read_format;
    perf_u64 flags;                /* the bit field; all zero means "start counting when opened" */
    unsigned int wakeup_events;
    unsigned int bp_type;
    perf_u64 config1;
};

extern long syscall(long number, ...);   /* <unistd.h> declares it only with GNU extensions on */

struct IntelDev {
    char dir[200];                 /* .../cardN/device */
    char slot[24];                 /* PCI address, e.g. 0000:00:02.0 */
    char name[48];
    char freq_path[260];           /* actual clock in MHz, "" if there is none */
    char res_path[260];            /* idle residency in ms, "" if there is none */
    char hwmon[320];
    int integrated;                /* shares main memory */
    int have_prev;                 /* a previous residency reading exists */
    double prev_res;               /* residency (ms) at the previous reading */
    double prev_time;              /* and the time (ms) of that reading */
    int is_xe;
    char rc6_enable_path[260];
    int rc6_checked;
    int pmu_tried;                 /* we looked for the perf counters */
    int pmu_n;                     /* how many engine counters are open */
    int pmu_fd[PMU_ENGINES];
    int pmu_eng[PMU_ENGINES];      /* which engine (index into the label list) each counter is */
    double pmu_prev[PMU_ENGINES];  /* busy time (ns) at the previous reading */
    int pmu_last[PMU_ENGINES];     /* each engine's busy share at the latest reading, -1 if unknown */
    double pmu_prev_time;
    int pmu_have_prev;
};

static struct IntelDev g_intel[MAX_GPUS];
static int g_intel_n;
static int g_intel_tried;

static double now_ms(void) {
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

/* The first of a few places a file may live; "" if none exists */
static void first_readable(char *out, size_t n, const char *a, const char *b) {
    out[0] = '\0';
    if (access(a, R_OK) == 0) snprintf(out, n, "%s", a);
    else if (b != NULL && access(b, R_OK) == 0) snprintf(out, n, "%s", b);
}

static void intel_discover(void) {
    int card;
    char cdir[200], path[260], alt[260], en_path[260], link[160], *base, *slot;
    unsigned long vendor, devid;
    ssize_t len;
    int is_xe;
    struct IntelDev *a;

    g_intel_tried = 1;
    for (card = 0; card < 32 && g_intel_n < MAX_GPUS; card++) {
        a = &g_intel[g_intel_n];
        memset(a, 0, sizeof(*a));
        snprintf(cdir, sizeof(cdir), "%s/sys/class/drm/card%d", gpu_root(), card);
        sys_join(a->dir, sizeof(a->dir), cdir, "device");
        sys_join(path, sizeof(path), a->dir, "vendor");
        if (!sys_read_hex(path, &vendor) || vendor != 0x8086ul) continue;      /* not Intel */

        sys_join(path, sizeof(path), a->dir, "driver");
        len = readlink(path, link, sizeof(link) - 1);
        if (len <= 0) continue;
        link[len] = '\0';
        base = strrchr(link, '/');
        base = (base != NULL) ? base + 1 : link;
        if (strcmp(base, "i915") == 0) is_xe = 0;
        else if (strcmp(base, "xe") == 0) is_xe = 1;
        else continue;                                 /* some other driver: nothing we can read */

        sys_join(path, sizeof(path), a->dir, "device");
        if (!sys_read_hex(path, &devid)) devid = 0;
        if (!sys_pci_name(0x8086ul, devid, a->name, sizeof(a->name))) sprintf(a->name, "Intel GPU %04lx", devid);

        /* Integrated graphics sit at PCI address 0000:00:02.0: the "device" link ends with it */
        len = readlink(a->dir, link, sizeof(link) - 1);
        if (len > 0) {
            link[len] = '\0';
            slot = strrchr(link, '/');
            slot = (slot != NULL) ? slot + 1 : link;
            a->integrated = (strcmp(slot, "0000:00:02.0") == 0);
            snprintf(a->slot, sizeof(a->slot), "%.23s", slot);
        }

        a->is_xe = is_xe;
        if (is_xe) {
            sys_join(path, sizeof(path), a->dir, "tile0/gt0/freq0/act_freq");
            first_readable(a->freq_path, sizeof(a->freq_path), path, NULL);
            sys_join(path, sizeof(path), a->dir, "tile0/gt0/gtidle/idle_residency_ms");
            first_readable(a->res_path, sizeof(a->res_path), path, NULL);
        } else {
            sys_join(path, sizeof(path), cdir, "gt/gt0/rps_act_freq_mhz");
            sys_join(alt, sizeof(alt), cdir, "gt_act_freq_mhz");
            first_readable(a->freq_path, sizeof(a->freq_path), path, alt);
            sys_join(path, sizeof(path), cdir, "gt/gt0/rc6_residency_ms");
            sys_join(alt, sizeof(alt), cdir, "power/rc6_residency_ms");
            first_readable(a->res_path, sizeof(a->res_path), path, alt);
            /* rc6_enable is a bit mask: 0 means RC6 is switched off, and then the counter never moves */
            sys_join(path, sizeof(path), cdir, "gt/gt0/rc6_enable");
            sys_join(alt, sizeof(alt), cdir, "power/rc6_enable");
            first_readable(en_path, sizeof(en_path), path, alt);
            snprintf(a->rc6_enable_path,
                     sizeof(a->rc6_enable_path), "%s", en_path);
        }
        sys_find_hwmon(a->dir, a->hwmon, sizeof(a->hwmon));
        g_intel_n++;
    }
}

/* Open the engine busy counters of this GPU. The integrated GPU's PMU is called "i915"; the PMU of
   any other card is "i915_" plus its PCI address with the colons turned into underscores. Each
   event's number is written in sysfs as "config=0x...". Any failure (no permission, no such
   counter) just leaves fewer counters, and with none we fall back to the sleep-state estimate. */
static const char *const engine_label[PMU_ENGINES] = {
    "Render", "Blitter", "Video", "Video 2", "VidEnh", "Compute"
};

static void pmu_open(struct IntelDev *a) {
    static const char *const engines[PMU_ENGINES] = {
        "rcs0-busy", "bcs0-busy", "vcs0-busy", "vcs1-busy", "vecs0-busy", "ccs0-busy"
    };
    char pmu[48], base[260], path[320], text[64];
    double type;
    unsigned long config;
    struct perf_attr attr;
    int e, fd, k;

    a->pmu_tried = 1;
    a->pmu_n = 0;
    if (a->is_xe) return;                          /* xe has different counters */
    if (a->integrated) {
        strcpy(pmu, "i915");
    } else {
        snprintf(pmu, sizeof(pmu), "i915_%.30s", a->slot);
        for (k = 0; pmu[k] != '\0'; k++) if (pmu[k] == ':') pmu[k] = '_';
    }
    snprintf(base, sizeof(base), "%s/sys/bus/event_source/devices/%s", gpu_root(), pmu);
    sys_join(path, sizeof(path), base, "type");
    if (!sys_read_double(path, &type)) return;

    for (e = 0; e < PMU_ENGINES; e++) {
        snprintf(text, sizeof(text), "events/%s", engines[e]);
        sys_join(path, sizeof(path), base, text);
        if (!sys_read_text(path, text, sizeof(text)) || sscanf(text, "config=%lx", &config) != 1) continue;
        memset(&attr, 0, sizeof(attr));
        attr.type = (unsigned int)type;
        attr.size = (unsigned int)sizeof(attr);
        attr.config = (perf_u64)config;
        /* system-wide (pid -1) on CPU 0, no group, close on exec (the flag value 8) */
        fd = (int)syscall(SYS_perf_event_open, &attr, -1, 0, -1, 8UL);
        if (fd >= 0) {
            a->pmu_fd[a->pmu_n] = fd;
            a->pmu_eng[a->pmu_n] = e;
            a->pmu_last[a->pmu_n] = -1;
            a->pmu_n++;
        }
    }
}

/* The busiest engine's share of the time since the previous call, in percent. -1 if there is no
   counter or this is the first reading (a rate needs two). */
static int pmu_busy_pct(struct IntelDev *a) {
    int i, ok;
    perf_u64 v;
    double t, pct, best;

    t = now_ms();
    best = -1.0;
    ok = 0;
    for (i = 0; i < a->pmu_n; i++) {
        if (read(a->pmu_fd[i], &v, sizeof(v)) != (ssize_t)sizeof(v)) continue;   /* the count of busy nanoseconds */
        ok = 1;
        a->pmu_last[i] = -1;
        if (a->pmu_have_prev && t > a->pmu_prev_time && (double)v >= a->pmu_prev[i]) {
            pct = ((double)v - a->pmu_prev[i]) / 1000000.0 / (t - a->pmu_prev_time) * 100.0;
            if (pct > 100.0) pct = 100.0;
            a->pmu_last[i] = (int)(pct + 0.5);
            if (pct > best) best = pct;
        }
        a->pmu_prev[i] = (double)v;
    }
    a->pmu_prev_time = t;
    a->pmu_have_prev = ok;
    if (best < 0.0) return -1;
    if (best > 100.0) best = 100.0;
    return (int)(best + 0.5);
}

static void read_one(struct IntelDev *a, struct GpuInfo *g) {
    double v, t, share;
    unsigned long enabled;
    int pct, e;

    sys_blank_info(g, "Intel", a->name);
    if (a->slot[0] != '\0')
        snprintf(g->id, sizeof(g->id), "%s", a->slot);
    else
        snprintf(g->id, sizeof(g->id), "intel-%d",
                 (int)(a - g_intel));
    g->shared_mem = a->integrated;

    /* Reading the counters would wake a GPU that is powered down */
    if (sys_is_asleep(a->dir)) {
        g->asleep = 1;
        a->have_prev = 0;
        a->pmu_have_prev = 0;
        return;
    }

    if (a->freq_path[0] != '\0' && sys_read_double(a->freq_path, &v)) g->clock_mhz = (int)(v + 0.5);

    if (!a->rc6_checked) {
        a->rc6_checked = 1;
        if (a->res_path[0] != '\0' &&
            a->rc6_enable_path[0] != '\0' &&
            sys_read_hex(a->rc6_enable_path, &enabled) &&
            enabled == 0) {
            a->res_path[0] = '\0';
        }
    }

    if (!a->pmu_tried) pmu_open(a);
    if (a->pmu_n > 0) {
        pct = pmu_busy_pct(a);                     /* exact: the busiest engine's busy time */
        if (pct >= 0) {
            g->util_pct = pct;
            for (e = 0; e < a->pmu_n; e++) {         /* and each engine's own share, for the panel */
                if (a->pmu_last[e] < 0) continue;
                snprintf(g->eng_name[g->eng_n], sizeof(g->eng_name[0]), "%s", engine_label[a->pmu_eng[e]]);
                g->eng_pct[g->eng_n] = a->pmu_last[e];
                g->eng_n++;
            }
        }
    } else if (a->res_path[0] != '\0' && sys_read_double(a->res_path, &v)) {
        g->util_est = 1;                           /* an estimate from the sleep state */
        t = now_ms();
        if (a->have_prev && t > a->prev_time && v >= a->prev_res) {
            share = (v - a->prev_res) / (t - a->prev_time) * 100.0;   /* % of the time spent asleep */
            if (share > 100.0) share = 100.0;
            g->util_pct = (int)(100.0 - share + 0.5);
        }
        a->prev_res = v;
        a->prev_time = t;
        a->have_prev = 1;
    }

    sys_read_hwmon(a->hwmon, g);
}

int intel_scan(struct GpuInfo *out, int max) {
    int i;

    if (!g_intel_tried) intel_discover();
    for (i = 0; i < g_intel_n && i < max; i++) read_one(&g_intel[i], &out[i]);
    return i;
}

void intel_shutdown(void) {
    int i, e;

    for (i = 0; i < g_intel_n; i++) {
        for (e = 0; e < g_intel[i].pmu_n; e++) close(g_intel[i].pmu_fd[e]);
        g_intel[i].pmu_n = 0;
    }
    g_intel_n = 0;
    g_intel_tried = 0;
}
