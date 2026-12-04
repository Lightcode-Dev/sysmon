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
#ifndef GPU_INTEL_H
#define GPU_INTEL_H

#include "gpu.h"

/* Find and read every Intel GPU (the i915 and xe drivers) through sysfs. Fills out[0..] (at most
   max entries) and returns how many it wrote. Nothing is needed to build or run this: a machine
   without an Intel GPU just returns 0. The first call looks at /sys/class/drm; later calls only
   re-read the values. */
int intel_scan(struct GpuInfo *out, int max);

/* Forget everything found so far. Safe to call at any time. */
void intel_shutdown(void);

#endif
