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
#ifndef GPU_H
#define GPU_H

#define MAX_GPUS 4             /* upper limit of GPUs we show */

#define GPU_ENGINES 6          /* most per-engine load figures one GPU can carry */

/* One GPU (NVIDIA through NVML, AMD and Intel through sysfs). Any value the driver would not give us is -1 (or 0 for clocks),
   and the screen shows "n/a" for it. */
struct GpuInfo {
    char id[32]; /* stable device identity */
    char vendor[8];            /* "NVIDIA", "AMD" or "Intel" */
    char name[48];             /* e.g. "GeForce GTX 1660 Ti" */
    int asleep;                /* 1 = powered down to save energy: we did not wake it to read it */
    int util_hint;             /* 1 = the load exists but we may not read it (needs more permission) */
    int shared_mem;            /* 1 = no video memory of its own: it uses main memory (an integrated GPU) */
    int util_est;              /* 1 = util_pct is an estimate (the panel marks it with a ~) */
    int util_pct;              /* how busy the GPU is, 0-100 */
    int mem_ctrl_pct;          /* how busy the memory controller is, 0-100 */
    float mem_total_gb;        /* video memory (0 if unknown) */
    float mem_used_gb;         /* -1 if only the size is known */
    int temp;                  /* degrees C */
    int power_w;               /* power draw in watts */
    int power_limit_w;         /* enforced power limit in watts */
    int fan_pct;               /* fan speed, 0-100 */
    int clock_mhz;             /* graphics clock, 0 if unknown */
    int mem_clock_mhz;         /* memory clock, 0 if unknown */
    int eng_n;                 /* how many per-engine load figures follow (0 = none known) */
    char eng_name[GPU_ENGINES][8];   /* "Render", "Video", ... */
    int eng_pct[GPU_ENGINES];  /* the busy share of each engine, 0-100 */
};

struct GpuStatus {
    int available;             /* 1 if at least one GPU was found */
    int count;
    struct GpuInfo dev[MAX_GPUS];
};

/* Read every GPU: NVIDIA ones first, then AMD, then Intel ones. NVIDIA's management library (libnvidia-ml,
   part of the NVIDIA driver) is loaded at run time with dlopen on the first call, and AMD and Intel
   cards are read from sysfs, so sysmon needs nothing extra to build or to run on a machine without
   such a card: there, available just stays 0. */
void gpu_update(struct GpuStatus *status);

/* Release the library. Safe to call even if it never loaded. */
void gpu_shutdown(void);

#endif
