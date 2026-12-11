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
#include <string.h>
#include "history.h"

/* Which disks count towards the total. LVM, software RAID and network block devices repeat the
   traffic of the disks underneath them, so adding them would count everything twice. */
static int counts_for_total(const char *name) {
    if (strncmp(name, "dm-", 3) == 0) return 0;
    if (strncmp(name, "md", 2) == 0 && name[2] >= '0' && name[2] <= '9') return 0;
    if (strncmp(name, "nbd", 3) == 0) return 0;
    return 1;
}

void history_push(struct History *h, const struct SystemStatus *st) {
    float cpu, mem, down, up, dread, dwrite, pct;
    int i, j, slot, k;
    const struct GpuInfo *g;

    cpu = st->cpu_usage_pct;
    mem = HIST_MISSING;
    if (st->ram_total_gb > 0.0f) mem = (1.0f - st->ram_avail_gb / st->ram_total_gb) * 100.0f;

    /* The same interfaces the Network panel lists, added together. Traffic that crosses two of
       them (say a physical card and a bridge on top of it) counts twice: hide the extra
       interface with hide_ifaces in the config if that bothers you. */
    down = 0.0f;
    up = 0.0f;
    for (i = 0; i < st->num_ifaces; i++) {
        down += st->ifaces[i].rx_rate;
        up += st->ifaces[i].tx_rate;
    }

    dread = 0.0f;
    dwrite = 0.0f;
    for (i = 0; i < st->num_diskio; i++) {
        if (!counts_for_total(st->diskio[i].name)) continue;
        dread += st->diskio[i].read_rate;
        dwrite += st->diskio[i].write_rate;
    }

    /* Missing by default, including disconnected GPUs. */
    for (i = 0; i < MAX_GPUS; i++) {
        h->gpu_v[i][0][h->head] = HIST_MISSING;
        h->gpu_v[i][1][h->head] = HIST_MISSING;
        h->gpu_asleep[i] = 0;
    }

    for (i = 0; st->gpu.available &&
         i < st->gpu.count && i < MAX_GPUS; i++) {
        g = &st->gpu.dev[i];
        if (g->id[0] == '\0') continue;

        slot = -1;
        for (j = 0; j < h->gpu_seen; j++) {
            if (strcmp(h->gpu_id[j], g->id) == 0) {
                slot = j;
                break;
            }
        }

        if (slot < 0) {
            if (h->gpu_seen >= MAX_GPUS) continue;
            slot = h->gpu_seen++;
            strcpy(h->gpu_id[slot], g->id);

            /* Earlier samples predate this GPU. */
            for (k = 0; k < HIST_LEN; k++) {
                h->gpu_v[slot][0][k] = HIST_MISSING;
                h->gpu_v[slot][1][k] = HIST_MISSING;
            }
        }

        strcpy(h->gpu_name[slot], g->name);
        h->gpu_asleep[slot] = g->asleep;

        if (g->asleep) continue;

        if (g->util_pct >= 0)
            h->gpu_v[slot][0][h->head] =
                (float)g->util_pct;

        if (g->mem_total_gb > 0.0f &&
            g->mem_used_gb >= 0.0f)
            h->gpu_v[slot][1][h->head] =
                g->mem_used_gb / g->mem_total_gb * 100.0f;
    }

    h->v[HS_CPU][h->head] = cpu;
    h->v[HS_MEM][h->head] = mem;
    h->v[HS_NET_DOWN][h->head] = down;
    h->v[HS_NET_UP][h->head] = up;
    h->v[HS_DISK_R][h->head] = dread;
    h->v[HS_DISK_W][h->head] = dwrite;
    h->ncores = (st->num_cores < MAX_CORES) ? st->num_cores : MAX_CORES;
    for (i = 0; i < MAX_CORES; i++) {
        if (i >= h->ncores || st->core_usage_pct[i] < 0.0f) {
            h->core[i][h->head] = 255;
            continue;
        }
        pct = st->core_usage_pct[i];
        if (pct > 100.0f) pct = 100.0f;
        h->core[i][h->head] = (unsigned char)(pct + 0.5f);
    }
    h->head = (h->head + 1) % HIST_LEN;
    if (h->count < HIST_LEN) h->count++;
}

float history_get(const struct History *h, int series, int age) {
    int idx;

    if (series < 0 || series >= HS_COUNT ||
        age < 0 || age >= h->count) return HIST_MISSING;
    idx = (h->head - 1 - age + 2 * HIST_LEN) % HIST_LEN;     /* the + keeps the result positive */
    if (series >= HS_GPU) {
        if (h->gpu_selected < 0 ||
            h->gpu_selected >= h->gpu_seen)
            return HIST_MISSING;
        return h->gpu_v[h->gpu_selected][series - HS_GPU][idx];
    }
    return h->v[series][idx];
}

float history_core_get(const struct History *h, int core, int age) {
    int idx;

    if (core < 0 || core >= h->ncores ||
        age < 0 || age >= h->count) return HIST_MISSING;
    idx = (h->head - 1 - age + 2 * HIST_LEN) % HIST_LEN;
    if (h->core[core][idx] == 255) return HIST_MISSING;
    return (float)h->core[core][idx];
}
