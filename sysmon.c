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
#define _POSIX_C_SOURCE 200809L   /* must come before any #include: enables statvfs/snprintf/access under -ansi */
#include <stdio.h>
#include <dirent.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include "sysmon.h"


#define MAX_THERMAL_ZONES 32

/* Where the kernel exposes sensors and CPU topology (overridable at build time, for testing) */
#ifndef HWMON_DIR
#define HWMON_DIR "/sys/class/hwmon"
#endif
#ifndef CPU_SYS_DIR
#define CPU_SYS_DIR "/sys/devices/system/cpu"
#endif

/* Thermal zone "type" names that mean "the CPU", in priority order */
static const char *cpu_zone_types[] = {
    "x86_pkg_temp",  /* Intel */
    "k10temp",       /* AMD */
    "coretemp",
    "cpu-thermal"    /* ARM boards */
};
#define NUM_CPU_ZONE_TYPES (sizeof(cpu_zone_types) / sizeof(cpu_zone_types[0]))

/* Find the temp file of the CPU thermal zone. Zone numbers are not stable
   between machines or kernels, so we read each zone's "type" instead.
   The result is cached: we only search once. */
static const char *find_cpu_temp_path(void) {
    static char temp_path[80];
    static int searched = 0;
    char type_path[80];
    char type[64];
    FILE *f;
    unsigned int t;
    int zone;

    if (searched) {
        return temp_path[0] != '\0' ? temp_path : NULL;
    }
    searched = 1;

    /* Outer loop is priority, so x86_pkg_temp wins over a generic match */
    for (t = 0; t < NUM_CPU_ZONE_TYPES; t++) {
        for (zone = 0; zone < MAX_THERMAL_ZONES; zone++) {
            sprintf(type_path, "/sys/class/thermal/thermal_zone%d/type", zone);
            f = fopen(type_path, "r");
            if (f == NULL) continue;

            if (fgets(type, sizeof(type), f) != NULL) {
                /* strncmp with the pattern length ignores the trailing newline */
                if (strncmp(type, cpu_zone_types[t], strlen(cpu_zone_types[t])) == 0) {
                    fclose(f);
                    sprintf(temp_path, "/sys/class/thermal/thermal_zone%d/temp", zone);
                    return temp_path;
                }
            }
            fclose(f);
        }
    }
    return NULL;
}

/* Bytes moved between two readings of a network counter. A 32-bit kernel keeps these counters in
   32 bits, so they wrap back to 0 after 4 GB: if the old value fits in 32 bits and the new one is
   smaller, assume one wrap. Anything else that went down means the interface was reset: use 0. */
static double counter_delta(double now, double before) {
    if (now >= before) return now - before;
    if (before < 4294967296.0) return now + 4294967296.0 - before;
    return 0.0;
}

/* Turn the 8 raw /proc/stat counters into "idle" and "total" tick counts.
   Order of t[]: user nice system idle iowait irq softirq steal */
static void times_to_totals(const Counter64 t[8], Counter64 *idle_all,
                            Counter64 *total) {
    *idle_all = t[3] + t[4];                                  /* idle + iowait */
    *total = *idle_all + t[0] + t[1] + t[2] + t[5] + t[6] + t[7];
}

/* Usage % between the previous sample and this one. Updates the stored
   previous values. If no time has passed, keeps the old percentage. */
static float cpu_percent(Counter64 idle, Counter64 total,
                         Counter64 *prev_idle, Counter64 *prev_total,
                         float old_pct) {
    Counter64 total_diff, idle_diff;
    float pct = old_pct;

    /* Establish a baseline and guard against counter resets. */
    if (*prev_total != 0 &&
        total >= *prev_total &&
        idle >= *prev_idle) {
        total_diff = total - *prev_total;
        idle_diff = idle - *prev_idle;

        if (total_diff != 0 && idle_diff <= total_diff) {
            pct = (float)(total_diff - idle_diff)
                / (float)total_diff * 100.0f;
        }
    }
    *prev_total = total;
    *prev_idle = idle;
    return pct;
}

/* Copy src into dst, never writing more than dst_size bytes, always ending in '\0' */
static void copy_str(char *dst, size_t dst_size, const char *src) {
    size_t len = strlen(src);
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

/* Space used on each mounted block-device filesystem (what "df" shows) */
static void read_disk_space(struct SystemStatus *status) {
    FILE *f;
    char line[512];
    char dev[128], mnt[128], fstype[32];
    char seen_dev[MAX_DISKS][128];   /* devices already listed (skips duplicate mounts) */
    struct statvfs vfs;
    double total, used, avail;
    int i, dup;

    status->num_disks = 0;
    f = fopen("/proc/mounts", "r");
    if (f == NULL) return;

    /* Each line: "<device> <mount point> <fstype> <options> 0 0" */
    while (status->num_disks < MAX_DISKS && fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "%127s %127s %31s", dev, mnt, fstype) != 3) continue;

        /* Only real block devices. This drops tmpfs, proc, overlay and so on,
           and loop devices (snap/appimage mounts). */
        if (strncmp(dev, "/dev/", 5) != 0) continue;
        if (strncmp(dev, "/dev/loop", 9) == 0) continue;
        if (strcmp(fstype, "squashfs") == 0) continue;   /* read-only images, always 100% */

        /* Btrfs subvolumes and bind mounts list one device many times: show it once */
        dup = 0;
        for (i = 0; i < status->num_disks; i++) {
            if (strcmp(seen_dev[i], dev) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        if (statvfs(mnt, &vfs) != 0 || vfs.f_blocks == 0) continue;

        /* Same maths as df: used = blocks - free, percent of (used + available to us) */
        total = (double)vfs.f_blocks * (double)vfs.f_frsize;
        used = (double)(vfs.f_blocks - vfs.f_bfree) * (double)vfs.f_frsize;
        avail = (double)vfs.f_bavail * (double)vfs.f_frsize;

        i = status->num_disks;
        strcpy(seen_dev[i], dev);
        copy_str(status->disks[i].mount, sizeof(status->disks[i].mount), mnt);
        copy_str(status->disks[i].fstype, sizeof(status->disks[i].fstype), fstype);
        status->disks[i].total_gb = (float)(total / 1073741824.0);
        status->disks[i].used_gb = (float)(used / 1073741824.0);
        status->disks[i].used_pct = (used + avail > 0.0)
            ? (float)(used / (used + avail) * 100.0) : 0.0f;
        status->num_disks++;
    }
    fclose(f);
}

/* defined further down, next to the other sensor code */
static int nvme_temp_for(const char *disk);
static int sata_temp_for(const char *disk);

static int drive_temp_for(const char *disk) {
    int temp;

    temp = nvme_temp_for(disk);
    if (temp >= 0) return temp;
    return sata_temp_for(disk);
}

/* Read/write speed of each physical disk, from /proc/diskstats.
   Line: "<major> <minor> <name> <reads> <merged> <sectors read> <ms> <writes>
          <merged> <sectors written> ..." Sectors are always 512 bytes. */
static void read_disk_io(struct SystemStatus *status) {
    FILE *f;
    char line[256], name[32], path[64];
    Counter64 rd, wr;
    int i, j;

    f = fopen("/proc/diskstats", "r");
    if (f == NULL) return;

    for (i = 0; i < status->num_diskio; i++) {
        status->diskio[i].seen = 0;
    }

    while (fgets(line, sizeof(line), f) != NULL) {
        /* %*s skips a field. Skip major, minor; read name; skip 2; read sectors
           read; skip 3; read sectors written. */
        if (__extension__ sscanf(line, "%*s %*s %31s %*s %*s %llu %*s %*s %*s %llu",
                   name, &rd, &wr) != 3) continue;

        /* Virtual devices that are not real hardware */
        if (strncmp(name, "loop", 4) == 0 || strncmp(name, "ram", 3) == 0 ||
            strncmp(name, "zram", 4) == 0) continue;

        /* Whole disks have a directory in /sys/block; partitions (sda1,
           nvme0n1p1) do not. That is a reliable way to tell them apart. */
        sprintf(path, "/sys/block/%s", name);
        if (access(path, F_OK) != 0) continue;

        for (i = 0; i < status->num_diskio; i++) {
            if (strcmp(status->diskio[i].name, name) == 0) break;
        }
        if (i == status->num_diskio) {
            if (status->num_diskio >= MAX_DISKIO) continue;
            strcpy(status->diskio[i].name, name);   /* fits: name is at most 31 chars */
            status->diskio[i].read_rate = 0.0f;
            status->diskio[i].write_rate = 0.0f;
            status->num_diskio++;
        } else {
            status->diskio[i].read_rate = (rd >= status->diskio[i].prev_read)
                ? (float)(rd - status->diskio[i].prev_read) * 512.0f / status->dt : 0.0f;
            status->diskio[i].write_rate = (wr >= status->diskio[i].prev_write)
                ? (float)(wr - status->diskio[i].prev_write) * 512.0f / status->dt : 0.0f;
        }
        status->diskio[i].prev_read = rd;
        status->diskio[i].prev_write = wr;
        status->diskio[i].seen = 1;
    }
    fclose(f);

    /* Drop disks that disappeared (e.g. an unplugged USB drive) */
    j = 0;
    for (i = 0; i < status->num_diskio; i++) {
        if (status->diskio[i].seen) {
            if (j != i) status->diskio[j] = status->diskio[i];
            j++;
        }
    }
    status->num_diskio = j;

    for (i = 0; i < status->num_diskio; i++) {
        status->diskio[i].temp = drive_temp_for(status->diskio[i].name);
    }
}

/* Per-core temperatures from the Intel "coretemp" driver. It lists one sensor per
   PHYSICAL core (labelled "Core 0", "Core 1", ...), while /proc/stat lists
   LOGICAL CPUs, so with hyperthreading two logical CPUs share one sensor. Each
   CPU's topology/core_id file says which physical core it belongs to.
   AMD's k10temp has only a package sensor, so there per-core temps stay hidden. */
static void read_core_temps(struct SystemStatus *status) {
    static char sensor_dir[96];           /* e.g. /sys/class/hwmon/hwmon3, cached */
    static int searched = 0;
    static int topo_core[MAX_CORES];      /* cpu number -> physical core id (-1 unknown) */
    static int topo_read[MAX_CORES];
    int phys_temp[MAX_CORES];
    char path[160], label[32];
    FILE *f;
    int i, t, core, milli, cpu;

    status->core_temps_valid = 0;
    for (i = 0; i < status->num_cores; i++) status->core_temp[i] = -1;

    if (!searched) {
        searched = 1;
        for (i = 0; i < 32; i++) {
            sprintf(path, HWMON_DIR "/hwmon%d/name", i);
            f = fopen(path, "r");
            if (f == NULL) continue;
            if (fgets(label, sizeof(label), f) != NULL && strncmp(label, "coretemp", 8) == 0) {
                sprintf(sensor_dir, HWMON_DIR "/hwmon%d", i);
                fclose(f);
                break;
            }
            fclose(f);
        }
    }
    if (sensor_dir[0] == '\0') return;     /* no coretemp driver */

    for (i = 0; i < MAX_CORES; i++) phys_temp[i] = -1;
    for (t = 1; t < 64; t++) {             /* temp1_label, temp2_label, ... until one is missing */
        sprintf(path, "%s/temp%d_label", sensor_dir, t);
        f = fopen(path, "r");
        if (f == NULL) break;
        core = -1;
        if (fgets(label, sizeof(label), f) == NULL || sscanf(label, "Core %d", &core) != 1) core = -1;
        fclose(f);
        if (core < 0 || core >= MAX_CORES) continue;     /* skip the "Package id 0" sensor */

        sprintf(path, "%s/temp%d_input", sensor_dir, t);
        f = fopen(path, "r");
        if (f == NULL) continue;
        if (fscanf(f, "%d", &milli) == 1) phys_temp[core] = milli / 1000;
        fclose(f);
    }

    for (i = 0; i < status->num_cores; i++) {
        cpu = status->core_cpu[i];
        if (cpu < 0 || cpu >= MAX_CORES) continue;
        if (!topo_read[cpu]) {
            topo_read[cpu] = 1;
            topo_core[cpu] = -1;
            sprintf(path, CPU_SYS_DIR "/cpu%d/topology/core_id", cpu);
            f = fopen(path, "r");
            if (f != NULL) {
                if (fscanf(f, "%d", &core) == 1) topo_core[cpu] = core;
                fclose(f);
            }
        }
        core = topo_core[cpu];
        if (core >= 0 && core < MAX_CORES && phys_temp[core] >= 0) {
            status->core_temp[i] = phys_temp[core];
            status->core_temps_valid = 1;
        }
    }
}

/* ---------- Network interface filter and link state ---------- */

static struct {
    char pat[8][24];
    int n;
    int hide_down;
} g_nf;

void net_filter_set(const char *patterns, int hide_down) {
    char buf[128], *tok;

    g_nf.n = 0;
    g_nf.hide_down = hide_down;
    copy_str(buf, sizeof(buf), patterns);
    /* split on commas and spaces */
    for (tok = strtok(buf, ", "); tok != NULL && g_nf.n < 8; tok = strtok(NULL, ", ")) {
        if (strlen(tok) < sizeof(g_nf.pat[0])) {
            strcpy(g_nf.pat[g_nf.n++], tok);
        }
    }
}

/* Do the first n characters of s equal those of p, ignoring case? */
static int nocase_prefix(const char *s, const char *p, size_t n) {
    size_t k;
    for (k = 0; k < n; k++) {
        if (tolower((unsigned char)s[k]) != tolower((unsigned char)p[k])) return 0;
        if (s[k] == '\0') return 0;
    }
    return 1;
}

static int net_hidden(const char *name) {
    int i;
    size_t len;

    for (i = 0; i < g_nf.n; i++) {
        len = strlen(g_nf.pat[i]);
        if (len == 0) continue;
        if (g_nf.pat[i][len - 1] == '*') {
            if (nocase_prefix(name, g_nf.pat[i], len - 1)) return 1;      /* "veth*": starts with veth */
        } else if (nocase_prefix(name, g_nf.pat[i], len) && name[len] == '\0') {
            return 1;                                                      /* exact name */
        }
    }
    return 0;
}

/* /sys/class/net/<name>/operstate says up, down, unknown, dormant, ... */
static int read_link_state(const char *name) {
    char path[80], buf[24];
    FILE *f;
    int r = -1;

    sprintf(path, "/sys/class/net/%s/operstate", name);
    f = fopen(path, "r");
    if (f == NULL) return -1;
    if (fgets(buf, sizeof(buf), f) != NULL) {
        if (strncmp(buf, "up", 2) == 0) r = 1;
        else if (strncmp(buf, "down", 4) == 0 || strncmp(buf, "lowerlayerdown", 14) == 0
                 || strncmp(buf, "notpresent", 10) == 0) r = 0;
    }
    fclose(f);
    return r;
}

/* ---------- SATA/SCSI drive temperature ---------- */

#ifndef BLOCK_SYS_DIR
#define BLOCK_SYS_DIR "/sys/class/block"
#endif

/* The drivetemp hwmon device belongs to the disk's SCSI device.
   Use that relationship rather than guessing from hwmon numbers. */
static int sata_temp_for(const char *disk) {
    char base[256], path[512], name[32];
    DIR *dir;
    struct dirent *entry;
    FILE *f;
    int milli, temp;

    if (strncmp(disk, "sd", 2) != 0) return -1;

    snprintf(base, sizeof(base),
             BLOCK_SYS_DIR "/%s/device/hwmon", disk);

    dir = opendir(base);
    if (dir == NULL) return -1;

    temp = -1;

    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "hwmon", 5) != 0) continue;

        snprintf(path, sizeof(path), "%s/%.40s/name",
                 base, entry->d_name);

        f = fopen(path, "r");
        if (f == NULL) continue;

        if (fscanf(f, "%31s", name) != 1) name[0] = '\0';
        fclose(f);

        if (strcmp(name, "drivetemp") != 0) continue;

        snprintf(path, sizeof(path), "%s/%.40s/temp1_input",
                 base, entry->d_name);

        f = fopen(path, "r");
        if (f == NULL) continue;

        if (fscanf(f, "%d", &milli) == 1 &&
            milli >= 0 && milli <= 150000) {
            temp = milli / 1000;
        }

        fclose(f);
        if (temp >= 0) break;
    }

    closedir(dir);
    return temp;
}

/* ---------- NVMe temperature ---------- */

/* Each NVMe controller (nvme0, nvme1, ...) has a hwmon sensor named "nvme". Its "device" link
   points at the controller, so the link's last component says which drive the sensor belongs
   to. The disk "nvme0n1" belongs to controller "nvme0". The list is built once. */
#define MAX_NVME 4
static char nvme_ctrl[MAX_NVME][16];
static char nvme_temp_path[MAX_NVME][96];
static int nvme_n = 0;
static int nvme_searched = 0;

static void find_nvme_sensors(void) {
    char path[128], name[16], target[128];
    char *base;
    FILE *f;
    ssize_t len;
    int i;

    nvme_searched = 1;
    for (i = 0; i < 32 && nvme_n < MAX_NVME; i++) {
        sprintf(path, HWMON_DIR "/hwmon%d/name", i);
        f = fopen(path, "r");
        if (f == NULL) continue;
        if (fgets(name, sizeof(name), f) == NULL || strncmp(name, "nvme", 4) != 0) {
            fclose(f);
            continue;
        }
        fclose(f);
        sprintf(path, HWMON_DIR "/hwmon%d/device", i);
        len = readlink(path, target, sizeof(target) - 1);
        if (len <= 0) continue;
        target[len] = '\0';
        base = strrchr(target, '/');
        base = (base != NULL) ? base + 1 : target;
        if (strlen(base) >= sizeof(nvme_ctrl[0])) continue;
        strcpy(nvme_ctrl[nvme_n], base);
        sprintf(nvme_temp_path[nvme_n], HWMON_DIR "/hwmon%d/temp1_input", i);
        nvme_n++;
    }
}

/* Temperature in C of the drive called disk (e.g. "nvme0n1"), or -1 */
static int nvme_temp_for(const char *disk) {
    size_t cl;
    int i, milli;
    FILE *f;

    if (!nvme_searched) find_nvme_sensors();
    for (i = 0; i < nvme_n; i++) {
        cl = strlen(nvme_ctrl[i]);
        /* "nvme0" must be followed by 'n', or "nvme1" would also match "nvme10n1" */
        if (strncmp(disk, nvme_ctrl[i], cl) == 0 && disk[cl] == 'n') {
            f = fopen(nvme_temp_path[i], "r");
            if (f == NULL) return -1;
            if (fscanf(f, "%d", &milli) != 1) {
                fclose(f);
                return -1;
            }
            fclose(f);
            return milli / 1000;
        }
    }
    return -1;
}

/* ---------- CPU clock speed ---------- */

/* scaling_cur_freq holds the current clock in kHz and can be read by everyone */
static void read_core_freqs(struct SystemStatus *status) {
    char path[160];
    FILE *f;
    int i, khz, cpu;

    status->core_freq_valid = 0;
    for (i = 0; i < status->num_cores; i++) {
        status->core_mhz[i] = 0;
        cpu = status->core_cpu[i];
        if (cpu < 0) continue;
        sprintf(path, CPU_SYS_DIR "/cpu%d/cpufreq/scaling_cur_freq", cpu);
        f = fopen(path, "r");
        if (f == NULL) continue;
        if (fscanf(f, "%d", &khz) == 1 && khz > 0) {
            status->core_mhz[i] = khz / 1000;
            status->core_freq_valid = 1;
        }
        fclose(f);
    }
}

/* Seconds since the last call. Counters are divided by this, so rates stay right
   even if a frame took longer than planned or sampling was paused. */
static void measure_interval(struct SystemStatus *status) {
    static struct timespec prev;
    static int have_prev = 0;
    struct timespec now;
    double dt;

    clock_gettime(CLOCK_MONOTONIC, &now);
    if (have_prev) {
        dt = (double)(now.tv_sec - prev.tv_sec) + (double)(now.tv_nsec - prev.tv_nsec) / 1e9;
    } else {
        dt = SAMPLE_INTERVAL_SEC;          /* first call: nothing to compare with yet */
    }
    if (dt < 0.05) dt = 0.05;              /* never divide by (almost) zero */
    prev = now;
    have_prev = 1;
    status->dt = (float)dt;
}

void get_system_status(struct SystemStatus *status) {
    FILE *temp_file, *uptime_file, *mem_file, *load_file, *stat_file, *net_file;
    const char *temp_path;
    int millidegrees, mem_total_kb = 0, mem_free_kb = 0, mem_avail_kb = 0;
    int mem_buffers_kb = 0, mem_cached_kb = 0, have_avail = 0;
    int swap_total_kb = 0, swap_free_kb = 0, linkstate;
    float raw_uptime;
    char buffer[256];

    Counter64 t[8];
    Counter64 idle_all, total;
    int cores, cpu_id;
    char line[512], name[16];
    char *p, *colon;
    double rx, tx;
    int len, i, j;

        measure_interval(status);

    /* 1. CPU Usage: the "cpu " line is the overall total, then one
          "cpuN" line per core. They are all at the top of /proc/stat. */
    stat_file = fopen("/proc/stat", "r");
    if (stat_file != NULL) {
        cores = 0;
        while (fgets(buffer, sizeof(buffer), stat_file) != NULL) {
            if (strncmp(buffer, "cpu", 3) != 0) break;   /* past the cpu lines */

            if (buffer[3] == ' ') {
                /* Overall line: "cpu  ..." (note the space after "cpu") */
                if (__extension__ sscanf(buffer, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                           &t[0], &t[1], &t[2], &t[3], &t[4], &t[5], &t[6], &t[7]) == 8) {
                    times_to_totals(t, &idle_all, &total);
                    status->cpu_total_ticks = total;
                    status->cpu_usage_pct = cpu_percent(idle_all, total,
                            &status->prev_idle, &status->prev_total,
                            status->cpu_usage_pct);
                }
            } else if (cores < MAX_CORES) {
                /* Core line: "cpu0 ...". %d reads the CPU number, kept for the temperature lookup */
                if (__extension__ sscanf(buffer, "cpu%d %llu %llu %llu %llu %llu %llu %llu %llu", &cpu_id,
                           &t[0], &t[1], &t[2], &t[3], &t[4], &t[5], &t[6], &t[7]) == 9) {
                    status->core_cpu[cores] = cpu_id;
                    times_to_totals(t, &idle_all, &total);
                    status->core_usage_pct[cores] = cpu_percent(idle_all, total,
                            &status->core_prev_idle[cores],
                            &status->core_prev_total[cores],
                            status->core_usage_pct[cores]);
                    cores++;
                }
            }
        }
        status->num_cores = cores;
        fclose(stat_file);
    }

    /* 2. CPU Temp */
    status->cpu_temp_valid = 0;
    temp_path = find_cpu_temp_path();
    if (temp_path != NULL) {
        temp_file = fopen(temp_path, "r");
        if (temp_file != NULL) {
            if (fscanf(temp_file, "%d", &millidegrees) == 1) {
                status->cpu_temp = millidegrees / 1000;
                status->cpu_temp_valid = 1;
            }
            fclose(temp_file);
        }
    }

    /* 3. Uptime */
    uptime_file = fopen("/proc/uptime", "r");
    if (uptime_file != NULL) {
        if (fscanf(uptime_file, "%f", &raw_uptime) == 1) {
            status->uptime_seconds = (int)raw_uptime;
        }
        fclose(uptime_file);
    }

    /* 4. Memory */
    mem_file = fopen("/proc/meminfo", "r");
    if (mem_file != NULL) {
        while (fgets(buffer, sizeof(buffer), mem_file) != NULL) {
            if (strncmp(buffer, "MemTotal:", 9) == 0) {
                sscanf(buffer, "MemTotal: %d kB", &mem_total_kb);
            }
            if (strncmp(buffer, "MemFree:", 8) == 0) {
                sscanf(buffer, "MemFree: %d kB", &mem_free_kb);
            }
            if (strncmp(buffer, "MemAvailable:", 13) == 0) {
                if (sscanf(buffer, "MemAvailable: %d kB", &mem_avail_kb) == 1) have_avail = 1;
            }
            if (strncmp(buffer, "Buffers:", 8) == 0) {
                sscanf(buffer, "Buffers: %d kB", &mem_buffers_kb);
            }
            if (strncmp(buffer, "Cached:", 7) == 0) {
                sscanf(buffer, "Cached: %d kB", &mem_cached_kb);
            }
            if (strncmp(buffer, "SwapTotal:", 10) == 0) {
                sscanf(buffer, "SwapTotal: %d kB", &swap_total_kb);
            }
            if (strncmp(buffer, "SwapFree:", 9) == 0) {
                sscanf(buffer, "SwapFree: %d kB", &swap_free_kb);
            }
        }
        /* Kernels older than 3.14 have no MemAvailable line: estimate it */
        if (!have_avail) mem_avail_kb = mem_free_kb + mem_buffers_kb + mem_cached_kb;
        status->ram_total_gb = mem_total_kb / (1024.0 * 1024.0);
        status->ram_free_gb = mem_free_kb / (1024.0 * 1024.0);
        status->ram_avail_gb = mem_avail_kb / (1024.0 * 1024.0);
        status->swap_total_gb = swap_total_kb / (1024.0 * 1024.0);
        status->swap_used_gb = (swap_total_kb - swap_free_kb) / (1024.0 * 1024.0);
        fclose(mem_file);
    }

    /* 5. Processes */
    load_file = fopen("/proc/loadavg", "r");
    if (load_file != NULL) {
        /* %*f and %*d/ skip fields without storing them; the return is 1 if the one stored field parsed */
        if (fscanf(load_file, "%f %f %f %*d/%d", &status->load[0], &status->load[1], &status->load[2],
                   &status->total_processes) != 4) {
            status->total_processes = 0;
        }
        fclose(load_file);
    }

    /* 6. Network: /proc/net/dev has 2 header lines, then one line per interface:
          "  eth0: <rx bytes> <7 more rx fields> <tx bytes> <7 more tx fields>" */
    net_file = fopen("/proc/net/dev", "r");
    if (net_file != NULL) {
        for (i = 0; i < status->num_ifaces; i++) {
            status->ifaces[i].seen = 0;   /* re-marked below if still present */
        }

        /* Skip the two header lines */
        if (fgets(line, sizeof(line), net_file) != NULL &&
            fgets(line, sizeof(line), net_file) != NULL) {
            while (fgets(line, sizeof(line), net_file) != NULL) {
                p = line;
                while (*p == ' ') p++;            /* names are right-aligned */
                colon = strchr(p, ':');
                if (colon == NULL) continue;
                len = (int)(colon - p);
                if (len <= 0 || len >= (int)sizeof(name)) continue;
                memcpy(name, p, len);
                name[len] = '\0';
                if (strcmp(name, "lo") == 0) continue;   /* skip loopback */
                if (net_hidden(name)) continue;          /* hidden by the user's config */
                linkstate = read_link_state(name);
                if (g_nf.hide_down && linkstate == 0) continue;

                /* Parse after the colon (it can touch the first number).
                   %*s skips one field: take rx bytes, skip 7, take tx bytes. */
                if (sscanf(colon + 1, "%lf %*s %*s %*s %*s %*s %*s %*s %lf",
                           &rx, &tx) != 2) continue;

                /* Look this interface up by name */
                for (i = 0; i < status->num_ifaces; i++) {
                    if (strcmp(status->ifaces[i].name, name) == 0) break;
                }
                if (i == status->num_ifaces) {
                    /* Not seen before: add it, with a 0 rate for the first sample */
                    if (status->num_ifaces >= MAX_IFACES) continue;
                    strcpy(status->ifaces[i].name, name);   /* fits: len < 16 */
                    status->ifaces[i].rx_rate = 0.0f;
                    status->ifaces[i].tx_rate = 0.0f;
                    status->num_ifaces++;
                } else {
                    status->ifaces[i].rx_rate = (float)counter_delta(rx, status->ifaces[i].prev_rx) / status->dt;
                    status->ifaces[i].tx_rate = (float)counter_delta(tx, status->ifaces[i].prev_tx) / status->dt;
                }
                status->ifaces[i].prev_rx = rx;
                status->ifaces[i].prev_tx = tx;
                status->ifaces[i].link = linkstate;
                status->ifaces[i].seen = 1;
            }
        }
        fclose(net_file);

        /* Drop interfaces that disappeared (e.g. a removed docker veth) */
        j = 0;
        for (i = 0; i < status->num_ifaces; i++) {
            if (status->ifaces[i].seen) {
                if (j != i) status->ifaces[j] = status->ifaces[i];
                j++;
            }
        }
        status->num_ifaces = j;
    }

    /* 6b. Per-core temperatures (needs the core list from step 1) */
    read_core_temps(status);
    read_core_freqs(status);

    /* 7. Disks */
    read_disk_space(status);
    read_disk_io(status);

    /* strncpy does not always add the '\0', so we add it ourselves */
    strncpy(status->status_message, "Live kernel data refreshing...",
            sizeof(status->status_message) - 1);
    status->status_message[sizeof(status->status_message) - 1] = '\0';
}
