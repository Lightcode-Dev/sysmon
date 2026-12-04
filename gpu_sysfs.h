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
#ifndef GPU_SYSFS_H
#define GPU_SYSFS_H

#include <stddef.h>
#include "gpu.h"

/* Shared by the code that reads AMD, NVIDIA and Intel GPUs from sysfs. */

/* For tests only: every absolute path (/sys/..., /usr/share/...) gets this text put in front, so a
   made-up directory tree can stand in for a real machine. Call before the first scan. */
void gpu_set_root(const char *root);
const char *gpu_root(void);

/* First line of a file without the newline (1 = read), or a number from it. A double holds whole
   numbers exactly up to 2^53, so byte counts above 4 GB are safe even where long is 32 bits. */
int sys_read_text(const char *path, char *buf, size_t n);
int sys_read_double(const char *path, double *out);
int sys_read_hex(const char *path, unsigned long *out);          /* accepts a 0x prefix */
void sys_join(char *out, size_t n, const char *dir, const char *file);   /* dir/file */

/* "RC410 [Radeon Xpress 200]" -> "Radeon Xpress 200", and long Intel names made shorter */
void sys_clean_name(char *out, size_t n, const char *raw);
/* The name of a PCI device from pci.ids; 1 if found */
int sys_pci_name(unsigned long vendor, unsigned long dev, char *out, size_t n);

/* An entry with nothing known yet: every value is "unknown" */
void sys_blank_info(struct GpuInfo *g, const char *vendor, const char *name);

void sys_find_hwmon(const char *devdir, char *out, size_t n);
void sys_read_hwmon(const char *hwmon, struct GpuInfo *g);
int sys_is_asleep(const char *devdir);

/* The NVIDIA cards that use the proprietary driver, found through sysfs only: fills out[0..]
   (at most max entries), returns how many there are, and sets *asleep to how many of them are
   powered down to save energy (their entries have asleep set). Used so that NVML is not called
   for a card that is asleep, which would wake it. */
int nvidia_sleep_check(struct GpuInfo *out, int max, int *asleep);

#endif
