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
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "gpu_amd.h"
#include "gpu_sysfs.h"
#include "gpu_amd_ids.h"

/* How an AMD GPU can be read depends on its age and driver:
     amdgpu (GCN and newer):  everything is in plain sysfs files, no special permission.
     radeon, every age:       the amount of video memory and how much is used come from two DRM
                              ioctls on the render node (no root needed, being in the video or
                              render group is enough). Temperature, fan and clock are in sysfs.
     radeon, R600 to Cayman:  the load comes from the
                              GRBM_STATUS register, which the kernel lets any user read through a
                              DRM ioctl (on a render node, so being in the video/render group is enough).
     radeon, R100 to R580:    the kernel offers no way to read registers. The only way is to map the
                              card's register BAR and read RBBM_STATUS ourselves, which needs read
                              access to the BAR's file in sysfs (root, or a udev rule: see the README).
   In both register cases bit 31 means "the graphics engine is busy right now". One look at it
   says only busy or idle, so we look many times in a short burst and report the share of looks
   that were busy: the same idea as radeontop. */

#define BUSY_NONE  0
#define BUSY_SYSFS 1               /* gpu_busy_percent (amdgpu) */
#define BUSY_MMIO  2               /* RBBM_STATUS through the mapped register BAR (R100 to R580) */
#define BUSY_IOCTL 3               /* GRBM_STATUS through the DRM info ioctl (R600 to Cayman) */

#define RBBM_STATUS 0x0e40u        /* R100 to R580 (radeon_reg.h) */
#define GRBM_STATUS 0x8010u        /* R600 and newer (r600d.h) */
#define STATUS_BUSY 0x80000000u    /* bit 31: RBBM_ACTIVE / GUI_ACTIVE */
#define BUSY_LOOKS 100             /* how many times we look per update ... */
#define BUSY_GAP_NS 200000L        /* ... with this pause between looks: the burst takes about 25 ms */
#define BUSY_SMOOTH 4              /* ... and the load shown is the average of this many seconds' bursts */

/* The DRM "info" ioctl of the radeon driver (include/uapi/drm/radeon_drm.h), declared here so
   we need no libdrm. request 0x24 means "read the register whose offset is stored in *value". */
__extension__ typedef unsigned long long amd_u64;
struct amd_radeon_info {
    unsigned int request;
    unsigned int pad;
    amd_u64 value;
};
#define AMD_RADEON_INFO_READ_REG 0x24
#define AMD_RADEON_INFO_VRAM_USAGE 0x1e   /* the result is a 64-bit number of bytes */
#define AMD_DRM_IOCTL_RADEON_INFO _IOWR('d', 0x40 + 0x27, struct amd_radeon_info)

/* DRM_IOCTL_RADEON_GEM_INFO: how much video memory the card has (bytes) */
struct amd_gem_info {
    amd_u64 gart_size;
    amd_u64 vram_size;
    amd_u64 vram_visible;
};
#define AMD_DRM_IOCTL_RADEON_GEM_INFO _IOWR('d', 0x40 + 0x1c, struct amd_gem_info)

struct AmdDev {
    char dir[200];                 /* .../cardN/device */
    char hwmon[320];               /* the hwmon directory, empty if there is none */
    char name[48];
    int is_amdgpu;
    int is_radeon;
    int busy_mode;
    int initialized;
    unsigned long devid;
    int no_permission;             /* a load source exists but we may not open it */
    volatile unsigned char *mmio;  /* mapped register BAR (BUSY_MMIO) */
    size_t mmio_len;
    int fd;                        /* DRM node (BUSY_IOCTL), -1 if none */
    double aperture;               /* size of BAR 0 in bytes (the video memory window) */
    double vram_total;             /* real video memory in bytes, from the ioctl (0 if unknown) */
    int smooth[BUSY_SMOOTH];       /* the last few bursts' results, for averaging */
    int smooth_n;                  /* how many of them are filled in */
    int smooth_i;                  /* where the next one goes */
};

static struct AmdDev g_amd[MAX_GPUS];
static int g_amd_n;
static int g_amd_tried;


/* ---- small file helpers ---- */

/* ---- names ---- */

/* libdrm's amdgpu.ids has the marketing name for each device and revision: "73FF,<tab>C7,<tab>name" */
static int lookup_amdgpu_ids(unsigned long dev, unsigned long rev, char *out, size_t n) {
    FILE *f;
    char path[200], line[256], raw[128];
    unsigned long d, r;

    snprintf(path, sizeof(path), "%s/usr/share/libdrm/amdgpu.ids", gpu_root());
    f = fopen(path, "r");
    if (f == NULL) return 0;
    while (fgets(line, sizeof(line), f) != NULL) {
        if (line[0] == '#') continue;
        if (sscanf(line, "%lx , %lx , %127[^\n]", &d, &r, raw) == 3 && d == dev && r == rev) {
            fclose(f);
            sys_clean_name(out, n, raw);
            return 1;
        }
    }
    fclose(f);
    return 0;
}

/* ---- finding the GPUs ---- */

static int cmp_id(const void *a, const void *b) {
    return (int)*(const unsigned short *)a - (int)*(const unsigned short *)b;
}

static int is_legacy_radeon(unsigned long id) {
    unsigned short key;

    key = (unsigned short)id;
    return bsearch(&key, legacy_radeon_ids, (size_t)NUM_LEGACY_RADEON_IDS, sizeof(legacy_radeon_ids[0]),
                   cmp_id) != NULL;
}

/* Map the register BAR (BAR 2 on these chips) read-only. */
static void open_mmio(struct AmdDev *a) {
    char path[240];
    struct stat st;
    int fd;
    void *p;

    sys_join(path, sizeof(path), a->dir, "resource2");
    fd = open(path, O_RDONLY | O_SYNC);
    if (fd < 0) {
        a->no_permission = (errno == EACCES || errno == EPERM);
        return;
    }
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)(RBBM_STATUS + 4)) {
        close(fd);
        return;
    }
    p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);                                    /* the mapping stays valid after the file is closed */
    if (p == MAP_FAILED) {
        a->no_permission = (errno == EACCES || errno == EPERM);
        return;
    }
    a->mmio = (volatile unsigned char *)p;
    a->mmio_len = (size_t)st.st_size;
    a->busy_mode = BUSY_MMIO;
}

/* Open the render node of this GPU: the DRM ioctls below work on it for ordinary users in the
   video or render group. If it exists but we may not open it and want_hint is set, remember that
   so the panel can say "no permission". */
static void open_drm(struct AmdDev *a, int want_hint) {
    char path[240], dev[300];
    DIR *d;
    struct dirent *e;

    sys_join(path, sizeof(path), a->dir, "drm");
    d = opendir(path);
    if (d == NULL) return;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "renderD", 7) == 0) {
            snprintf(dev, sizeof(dev), "%s/dev/dri/%.40s", gpu_root(), e->d_name);
            a->fd = open(dev, O_RDWR);
            if (a->fd >= 0) break;
            if (want_hint && (errno == EACCES || errno == EPERM)) a->no_permission = 1;
        }
    }
    closedir(d);
}

/* The real size of video memory (for an IGP: the part of main memory set aside for it) */
static void read_vram_total(struct AmdDev *a) {
    struct amd_gem_info info;

    memset(&info, 0, sizeof(info));
    if (ioctl(a->fd, AMD_DRM_IOCTL_RADEON_GEM_INFO, &info) == 0 && info.vram_size > 0) {
        a->vram_total = (double)info.vram_size;
    }
}

/* Video memory in use right now, in bytes; -1 if the driver will not say */
static double read_vram_used(struct AmdDev *a) {
    struct amd_radeon_info req;
    amd_u64 used;

    used = 0;
    req.request = AMD_RADEON_INFO_VRAM_USAGE;
    req.pad = 0;
    req.value = (amd_u64)(unsigned long)&used;       /* the kernel writes the 8-byte result here */
    if (ioctl(a->fd, AMD_DRM_IOCTL_RADEON_INFO, &req) != 0) return -1.0;
    return (double)used;
}

static void amd_initialize(struct AmdDev *a) {
    char path[260];
    struct stat st;

    a->initialized = 1;
    sys_find_hwmon(a->dir, a->hwmon, sizeof(a->hwmon));

    sys_join(path, sizeof(path), a->dir, "gpu_busy_percent");
    if (access(path, R_OK) == 0) {
        a->busy_mode = BUSY_SYSFS;
    } else if (a->is_radeon) {
        open_drm(a, !is_legacy_radeon(a->devid));
        if (is_legacy_radeon(a->devid)) open_mmio(a);
        else if (a->fd >= 0) a->busy_mode = BUSY_IOCTL;
        if (a->fd >= 0) read_vram_total(a);
    }

    sys_join(path, sizeof(path), a->dir, "resource0");
    if (!a->is_amdgpu && stat(path, &st) == 0)
        a->aperture = (double)st.st_size;
}

static void amd_discover(void) {
    int card;
    char path[260], link[160], *base;
    unsigned long vendor, devid, rev;
    struct AmdDev *a;
    ssize_t len;

    g_amd_tried = 1;
    for (card = 0; card < 32 && g_amd_n < MAX_GPUS; card++) {
        a = &g_amd[g_amd_n];
        memset(a, 0, sizeof(*a));
        a->fd = -1;
        snprintf(a->dir, sizeof(a->dir), "%s/sys/class/drm/card%d/device", gpu_root(), card);
        sys_join(path, sizeof(path), a->dir, "vendor");
        if (!sys_read_hex(path, &vendor) || vendor != 0x1002ul) continue;      /* not AMD/ATI */
        sys_join(path, sizeof(path), a->dir, "device");
        if (!sys_read_hex(path, &devid)) continue;
        sys_join(path, sizeof(path), a->dir, "revision");
        if (!sys_read_hex(path, &rev)) rev = 0;

        /* Which kernel driver has it? The "driver" link points at .../drivers/amdgpu or radeon */
        sys_join(path, sizeof(path), a->dir, "driver");
        len = readlink(path, link, sizeof(link) - 1);
        if (len > 0) {
            link[len] = '\0';
            base = strrchr(link, '/');
            base = (base != NULL) ? base + 1 : link;
            a->is_amdgpu = (strcmp(base, "amdgpu") == 0);
            a->is_radeon = (strcmp(base, "radeon") == 0);
        }

        a->name[0] = '\0';
        if (!(a->is_amdgpu && lookup_amdgpu_ids(devid, rev, a->name, sizeof(a->name))) &&
            !sys_pci_name(0x1002ul, devid, a->name, sizeof(a->name))) {
            sprintf(a->name, "AMD GPU %04lx", devid);
        }

        a->devid = devid;

        g_amd_n++;
    }
}

/* ---- reading ---- */

/* One look at the "busy" bit. Returns 1 and the register value, or 0 if it cannot be read. */
static int read_status(struct AmdDev *a, unsigned int *v) {
    struct amd_radeon_info req;
    unsigned int reg;

    if (a->busy_mode == BUSY_MMIO) {
        *v = *(volatile unsigned int *)(a->mmio + RBBM_STATUS);
        return 1;
    }
    reg = GRBM_STATUS;                            /* in: the register to read; out: its value */
    req.request = AMD_RADEON_INFO_READ_REG;
    req.pad = 0;
    req.value = (amd_u64)(unsigned long)&reg;
    if (ioctl(a->fd, AMD_DRM_IOCTL_RADEON_INFO, &req) != 0) return 0;
    *v = reg;
    return 1;
}

/* Look many times in quick succession; the share of "busy" looks is the load. -1 if unreadable.
   A value of all ones means the card did not answer (it is powered down), which we do not trust. */
static int sample_busy(struct AmdDev *a) {
    int i, busy;
    unsigned int v;
    struct timespec gap;

    gap.tv_sec = 0;
    gap.tv_nsec = BUSY_GAP_NS;
    busy = 0;
    for (i = 0; i < BUSY_LOOKS; i++) {
        if (!read_status(a, &v) || v == 0xffffffffu) return -1;
        if (v & STATUS_BUSY) busy++;
        nanosleep(&gap, NULL);
    }
    return (busy * 100 + BUSY_LOOKS / 2) / BUSY_LOOKS;
}

/* One burst of 100 looks is a noisy measure (a few percent of a second), so the load shown is the
   average of the last few bursts. It lags a little behind a sudden change, but stops jumping. */
static int smooth_add(struct AmdDev *a, int pct) {
    int i, sum;

    a->smooth[a->smooth_i] = pct;
    a->smooth_i = (a->smooth_i + 1) % BUSY_SMOOTH;
    if (a->smooth_n < BUSY_SMOOTH) a->smooth_n++;
    sum = 0;
    for (i = 0; i < a->smooth_n; i++) sum += a->smooth[i];
    return (sum + a->smooth_n / 2) / a->smooth_n;
}

static void read_one(struct AmdDev *a, struct GpuInfo *g) {
    char path[260];
    double v;
    int pct;

    sys_blank_info(g, "AMD", a->name);
    {
        char link[512];
        char *base;
        ssize_t len;

        len = readlink(a->dir, link, sizeof(link) - 1);
        if (len > 0) {
            link[len] = '\0';
            base = strrchr(link, '/');
            snprintf(g->id, sizeof(g->id), "%.31s",
                     base != NULL ? base + 1 : link);
        } else {
            snprintf(g->id, sizeof(g->id), "amd-%d",
                     (int)(a - g_amd));
        }
    }

    /* A card that is powered down to save energy (a laptop's second GPU) must not be woken by us:
       reading most of its files would do that. Its power state can be read safely. */
    if (sys_is_asleep(a->dir)) {
        g->asleep = 1;
        a->smooth_n = 0;
        a->smooth_i = 0;
        return;
    }

    if (!a->initialized) amd_initialize(a);

    if (a->busy_mode == BUSY_SYSFS) {
        sys_join(path, sizeof(path), a->dir, "gpu_busy_percent");
        if (sys_read_double(path, &v)) g->util_pct = (int)v;
    } else if (a->busy_mode == BUSY_MMIO || a->busy_mode == BUSY_IOCTL) {
        pct = sample_busy(a);
        if (pct >= 0) g->util_pct = smooth_add(a, pct);
        else {
            a->smooth_n = 0;
            a->smooth_i = 0;
        }
    } else if (a->no_permission) {
        g->util_hint = 1;
    }
    if (g->util_pct > 100) g->util_pct = 100;

    sys_join(path, sizeof(path), a->dir, "mem_busy_percent");
    if (sys_read_double(path, &v)) g->mem_ctrl_pct = (int)v;

    sys_join(path, sizeof(path), a->dir, "mem_info_vram_total");           /* amdgpu: bytes */
    if (sys_read_double(path, &v) && v > 0.0) {
        g->mem_total_gb = (float)(v / 1073741824.0);
        sys_join(path, sizeof(path), a->dir, "mem_info_vram_used");
        if (sys_read_double(path, &v)) g->mem_used_gb = (float)(v / 1073741824.0);
    } else if (a->vram_total > 0.0) {                                  /* radeon: from the DRM ioctls */
        g->mem_total_gb = (float)(a->vram_total / 1073741824.0);
        v = read_vram_used(a);
        if (v >= 0.0) g->mem_used_gb = (float)(v / 1073741824.0);
    } else if (a->aperture > 0.0) {                                    /* radeon without the ioctl: window size only */
        g->mem_total_gb = (float)(a->aperture / 1073741824.0);
    }

    sys_read_hwmon(a->hwmon, g);
}

int amd_scan(struct GpuInfo *out, int max) {
    int i;

    if (!g_amd_tried) amd_discover();
    for (i = 0; i < g_amd_n && i < max; i++) read_one(&g_amd[i], &out[i]);
    return i;
}

void amd_shutdown(void) {
    int i;

    for (i = 0; i < g_amd_n; i++) {
        if (g_amd[i].mmio != NULL) munmap((void *)g_amd[i].mmio, g_amd[i].mmio_len);
        if (g_amd[i].fd >= 0) close(g_amd[i].fd);
        g_amd[i].mmio = NULL;
        g_amd[i].fd = -1;
    }
    g_amd_n = 0;
    g_amd_tried = 0;
}
