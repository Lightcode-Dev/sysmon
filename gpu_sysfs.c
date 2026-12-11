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
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "gpu_sysfs.h"

/* File and name helpers shared by the AMD, NVIDIA and Intel readers. */

static char g_root[128];

void gpu_set_root(const char *root) {
    snprintf(g_root, sizeof(g_root), "%s", root);
}

const char *gpu_root(void) {
    return g_root;
}

/* Read the first line of a file into buf, without the newline. Returns 1 on success. */
int sys_read_text(const char *path, char *buf, size_t n) {
    FILE *f;
    size_t len;

    f = fopen(path, "r");
    if (f == NULL) return 0;
    if (fgets(buf, (int)n, f) == NULL) {
        fclose(f);
        return 0;
    }
    fclose(f);
    len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';
    return 1;
}

/* A number from a file. A double holds whole numbers exactly up to 2^53, so byte counts
   above 4 GB are safe even where long is only 32 bits. */
int sys_read_double(const char *path, double *out) {
    char buf[64];
    char *end;

    if (!sys_read_text(path, buf, sizeof(buf))) return 0;
    *out = strtod(buf, &end);
    return end != buf;
}

int sys_read_hex(const char *path, unsigned long *out) {
    char buf[64];
    char *end;

    if (!sys_read_text(path, buf, sizeof(buf))) return 0;
    *out = strtoul(buf, &end, 0);                 /* base 0 accepts the "0x" prefix */
    return end != buf;
}

/* path = dir + "/" + file */
void sys_join(char *out, size_t n, const char *dir, const char *file) {
    snprintf(out, n, "%s/%s", dir, file);
}

/* Replace the first "from" in s by "to" (which must not be longer) */
static void replace_text(char *s, const char *from, const char *to) {
    char *p;

    p = strstr(s, from);
    if (p == NULL) return;
    memmove(p + strlen(to), p + strlen(from), strlen(p + strlen(from)) + 1);
    memcpy(p, to, strlen(to));
}

/* "RC410 [Radeon Xpress 200]" -> "Radeon Xpress 200": the part in the last pair of brackets is
   the marketing name; without brackets the whole text is kept. A leading "AMD ", "ATI " or "Intel "
   goes, and Intel's long "... Processor Integrated Graphics Controller" is cut down to "... Graphics". */
void sys_clean_name(char *out, size_t n, const char *raw) {
    const char *open_b, *close_b, *p;
    char tmp[160];
    size_t len;

    open_b = strrchr(raw, '[');
    close_b = open_b != NULL ? strchr(open_b, ']') : NULL;
    if (open_b != NULL && close_b != NULL && close_b > open_b + 1) {
        p = open_b + 1;
        len = (size_t)(close_b - p);
    } else {
        snprintf(tmp, sizeof(tmp), "%s", raw);
        replace_text(tmp, " Processor Integrated Graphics Controller", " Graphics");
        replace_text(tmp, " Integrated Graphics Controller", " Graphics");
        p = tmp;
        len = strlen(tmp);
    }
    if (len > 4 && (strncmp(p, "AMD ", 4) == 0 || strncmp(p, "ATI ", 4) == 0)) {
        p += 4;
        len -= 4;
    }
    if (len > 6 && strncmp(p, "Intel ", 6) == 0) {
        p += 6;
        len -= 6;
    }
    if (len > n - 1) len = n - 1;
    memcpy(out, p, len);
    out[len] = '\0';
}

/* pci.ids: a vendor line ("1002  Advanced Micro Devices...") at the left edge, then one tab-indented
   line per device ("<tab>5a61  RC410 [Radeon Xpress 200]"); two tabs mean a subsystem, which we skip. */
int sys_pci_name(unsigned long vendor, unsigned long dev, char *out, size_t n) {
    static const char *const paths[] = {
        "/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids", "/usr/pci.ids"
    };
    FILE *f;
    char path[200], line[256], raw[128], vstr[8];
    unsigned long d;
    int i, in_vendor;

    sprintf(vstr, "%04lx", vendor);                   /* pci.ids writes IDs in lower-case hex */

    for (i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "%s%s", g_root, paths[i]);
        f = fopen(path, "r");
        if (f == NULL) continue;
        in_vendor = 0;
        while (fgets(line, sizeof(line), f) != NULL) {
            if (line[0] == '#' || line[0] == '\n') continue;
            if (line[0] != '\t') {                       /* a vendor line (or a class, further down) */
                if (in_vendor) break;                    /* we passed the end of AMD's block */
                in_vendor = (strncmp(line, vstr, 4) == 0);
                continue;
            }
            if (!in_vendor || line[1] == '\t') continue;
            if (sscanf(line + 1, "%lx %127[^\n]", &d, raw) == 2 && d == dev) {
                fclose(f);
                sys_clean_name(out, n, raw);
                return 1;
            }
        }
        fclose(f);
    }
    return 0;
}

/* An entry with nothing known yet: every value is "unknown" */
void sys_blank_info(struct GpuInfo *g, const char *vendor, const char *name) {
    memset(g, 0, sizeof(*g));
    snprintf(g->vendor, sizeof(g->vendor), "%s", vendor);
    snprintf(g->name, sizeof(g->name), "%s", name);
    g->util_pct = -1;
    g->mem_ctrl_pct = -1;
    g->mem_used_gb = -1.0f;
    g->temp = -1;
    g->power_w = -1;
    g->power_limit_w = -1;
    g->fan_pct = -1;
}



/* NVIDIA cards that the proprietary driver runs, found through sysfs without calling NVML (NVML
   would wake a card that is powered down). Reading the vendor, class, device and power state
   files does not wake anything. */
int nvidia_sleep_check(struct GpuInfo *out, int max, int *asleep) {
    DIR *d;
    struct dirent *e;
    char base[260], dir[320], path[360], link[160], state[32], name[48], *drv;
    unsigned long vendor, cls, devid;
    ssize_t len;
    int n;

    *asleep = 0;
    n = 0;
    snprintf(base, sizeof(base), "%s/sys/bus/pci/devices", g_root);
    d = opendir(base);
    if (d == NULL) return 0;
    while ((e = readdir(d)) != NULL && n < max) {
        if (e->d_name[0] == '.') continue;
        snprintf(dir, sizeof(dir), "%s/%.40s", base, e->d_name);
        sys_join(path, sizeof(path), dir, "vendor");
        if (!sys_read_hex(path, &vendor) || vendor != 0x10deul) continue;      /* not NVIDIA */
        sys_join(path, sizeof(path), dir, "class");
        if (!sys_read_hex(path, &cls) || (cls >> 16) != 0x03ul) continue;      /* not a display controller */
        sys_join(path, sizeof(path), dir, "driver");
        len = readlink(path, link, sizeof(link) - 1);
        if (len <= 0) continue;
        link[len] = '\0';
        drv = strrchr(link, '/');
        drv = (drv != NULL) ? drv + 1 : link;
        if (strcmp(drv, "nvidia") != 0) continue;       /* nouveau and others are not read through NVML */
        sys_join(path, sizeof(path), dir, "device");
        if (!sys_read_hex(path, &devid)) devid = 0;
        if (!sys_pci_name(0x10deul, devid, name, sizeof(name))) strcpy(name, "NVIDIA GPU");
        sys_blank_info(&out[n], "NVIDIA", name);
        snprintf(out[n].id, sizeof(out[n].id),
                 "%.31s", e->d_name);
        sys_join(path, sizeof(path), dir, "power/runtime_status");
        if (sys_read_text(path, state, sizeof(state)) && strcmp(state, "suspended") == 0) {
            out[n].asleep = 1;
            (*asleep)++;
        }
        n++;
    }
    closedir(d);
    return n;
}

/* The hwmon directory of a device (".../device/hwmon/hwmonN"), or "" if it has none */
void sys_find_hwmon(const char *devdir, char *out, size_t n) {
    char path[360];
    DIR *d;
    struct dirent *e;

    out[0] = '\0';
    sys_join(path, sizeof(path), devdir, "hwmon");
    d = opendir(path);
    if (d == NULL) return;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "hwmon", 5) == 0) {
            snprintf(out, n, "%s/%.40s", path, e->d_name);
            break;
        }
    }
    closedir(d);
}

/* Temperature, power, fan and clocks from a hwmon directory, as far as the driver provides them.
   Values it does not have are left as they are. */
void sys_read_hwmon(const char *hwmon, struct GpuInfo *g) {
    char path[360];
    double v, pwm, pwm_max, rpm, rpm_max;

    if (hwmon[0] == '\0') return;

    sys_join(path, sizeof(path), hwmon, "temp1_input");                /* millidegrees C */
    if (sys_read_double(path, &v)) g->temp = (int)(v / 1000.0 + 0.5);

    sys_join(path, sizeof(path), hwmon, "power1_average");             /* microwatts */
    if (!sys_read_double(path, &v)) {
        sys_join(path, sizeof(path), hwmon, "power1_input");
        if (!sys_read_double(path, &v)) v = -1.0;
    }
    if (v >= 0.0) g->power_w = (int)(v / 1000000.0 + 0.5);
    sys_join(path, sizeof(path), hwmon, "power1_cap");
    if (sys_read_double(path, &v) && v > 0.0) g->power_limit_w = (int)(v / 1000000.0 + 0.5);

    sys_join(path, sizeof(path), hwmon, "pwm1");                       /* 0 to pwm1_max (255) */
    if (sys_read_double(path, &pwm)) {
        pwm_max = 255.0;
        sys_join(path, sizeof(path), hwmon, "pwm1_max");
        if (!sys_read_double(path, &pwm_max) || pwm_max <= 0.0) pwm_max = 255.0;
        g->fan_pct = (int)(pwm * 100.0 / pwm_max + 0.5);
    } else {
        sys_join(path, sizeof(path), hwmon, "fan1_input");
        if (sys_read_double(path, &rpm)) {
            sys_join(path, sizeof(path), hwmon, "fan1_max");
            if (sys_read_double(path, &rpm_max) && rpm_max > 0.0) g->fan_pct = (int)(rpm * 100.0 / rpm_max + 0.5);
        }
    }

    sys_join(path, sizeof(path), hwmon, "freq1_input");                /* Hz */
    if (sys_read_double(path, &v)) g->clock_mhz = (int)(v / 1000000.0 + 0.5);
    sys_join(path, sizeof(path), hwmon, "freq2_input");
    if (sys_read_double(path, &v)) g->mem_clock_mhz = (int)(v / 1000000.0 + 0.5);
}

/* 1 if the device is powered down to save energy. Reading its power state does not wake it, but
   reading most other files of such a device does, so every reader asks this first. */
int sys_is_asleep(const char *devdir) {
    char path[360], state[32];

    sys_join(path, sizeof(path), devdir, "power/runtime_status");
    return sys_read_text(path, state, sizeof(state)) && strcmp(state, "suspended") == 0;
}
