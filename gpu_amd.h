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
#ifndef GPU_AMD_H
#define GPU_AMD_H

#include "gpu.h"

/* Find and read every AMD/ATI GPU. Fills out[0..] (at most max entries) and returns how many it
   wrote. Nothing is needed to build or run this: a machine without an AMD GPU just returns 0.
   The first call looks at /sys/class/drm; later calls only re-read the values. */
int amd_scan(struct GpuInfo *out, int max);

/* The NVIDIA cards that use the proprietary driver, found through sysfs only: fills out[0..]
   (at most max entries), returns how many there are, and sets *asleep to how many of them are
   powered down to save energy (their entries have asleep set). Used so that NVML is not called
   for a card that is asleep, which would wake it. */
int nvidia_sleep_check(struct GpuInfo *out, int max, int *asleep);

/* Release the register mapping and the device files. Safe to call at any time. */
void amd_shutdown(void);

/* For tests only: every absolute path (/sys/..., /usr/share/...) gets this text put in front,
   so a made-up directory tree can stand in for a real machine. Call before the first amd_scan. */
void amd_set_root(const char *root);

#endif
