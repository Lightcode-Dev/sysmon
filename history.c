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
#include "history.h"

void history_push(struct History *h, const struct SystemStatus *st) {
    float cpu, mem, down, up, gpu, vram;
    int i;

    cpu = st->cpu_usage_pct;
    mem = 0.0f;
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

    gpu = 0.0f;
    vram = 0.0f;
    if (st->gpu.available && st->gpu.count > 0) {
        h->gpu_seen = 1;
        if (st->gpu.dev[0].util_pct >= 0) gpu = (float)st->gpu.dev[0].util_pct;
        if (st->gpu.dev[0].mem_total_gb > 0.0f && st->gpu.dev[0].mem_used_gb >= 0.0f) {
            vram = st->gpu.dev[0].mem_used_gb / st->gpu.dev[0].mem_total_gb * 100.0f;
        }
    }

    h->v[HS_CPU][h->head] = cpu;
    h->v[HS_MEM][h->head] = mem;
    h->v[HS_NET_DOWN][h->head] = down;
    h->v[HS_NET_UP][h->head] = up;
    h->v[HS_GPU][h->head] = gpu;
    h->v[HS_VRAM][h->head] = vram;
    h->head = (h->head + 1) % HIST_LEN;
    if (h->count < HIST_LEN) h->count++;
}

float history_get(const struct History *h, int series, int age) {
    int idx;

    if (age < 0 || age >= h->count) return 0.0f;
    idx = (h->head - 1 - age + 2 * HIST_LEN) % HIST_LEN;     /* the + keeps the result positive */
    return h->v[series][idx];
}
