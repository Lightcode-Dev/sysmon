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
#ifndef HISTORY_H
#define HISTORY_H

#include "sysmon.h"

#define HIST_MISSING (-1.0f)

#define HIST_LEN 600           /* samples kept: 10 minutes at one sample per second */

/* The values we keep a history of */
#define HS_CPU       0         /* overall CPU usage, percent */
#define HS_MEM       1         /* memory in use, percent */
#define HS_NET_DOWN  2         /* download, bytes per second, summed over the interfaces shown */
#define HS_NET_UP    3         /* upload, the same */
#define HS_DISK_R    4         /* disk reads, bytes per second, summed over the physical disks */
#define HS_DISK_W    5         /* disk writes, the same */
#define HS_GPU       6         /* load of the first GPU, percent */
#define HS_VRAM      7         /* video memory in use on the first GPU, percent */
#define HS_COUNT     8         /* (the two GPU series must stay last: the view drops them without a GPU) */

/* One ring buffer per value. The newest sample is the one written last. */
struct History {
    float v[HS_COUNT][HIST_LEN];
    int head;                  /* where the next sample goes */
    int count;                 /* samples stored, at most HIST_LEN */
    int gpu_seen;              /* 1 once a sample had a GPU: only then do the GPU graphs show */
    unsigned char core[MAX_CORES][HIST_LEN];   /* usage of each CPU core, whole percent */
    int ncores;                /* how many cores have a history */
};

/* Add one sample taken from the latest readings */
void history_push(struct History *h, const struct SystemStatus *status);

/* A stored sample: age 0 is the newest, age 1 the one before, up to count - 1 */
float history_get(const struct History *h, int series, int age);

/* The same for one CPU core (the slot number, 0 up to ncores - 1) */
float history_core_get(const struct History *h, int core, int age);

#endif
