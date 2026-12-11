/*
 * Regression tests for production process collection.
 * Simulated procfs: no real processes are modified.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <assert.h>

static const char *stat_data;
static const char *cmd_data;
static int present = 1;
static int emitted;
static int cmd_reads;
static struct dirent entry;

static DIR *test_opendir(const char *path)
{
    assert(strcmp(path, "/proc") == 0);
    emitted = 0;
    return (DIR *)(void *)&entry;
}

static struct dirent *test_readdir(DIR *dir)
{
    (void)dir;

    if (!present || emitted)
        return NULL;

    emitted = 1;
    strcpy(entry.d_name, "1234");
    return &entry;
}

static int test_closedir(DIR *dir)
{
    (void)dir;
    return 0;
}

static int test_stat(const char *path, struct stat *sb)
{
    (void)path;
    (void)sb;
    return -1;
}

static FILE *test_fopen(const char *path, const char *mode)
{
    const char *data;
    FILE *f;

    (void)mode;

    if (strcmp(path, "/proc/1234/stat") == 0) {
        data = stat_data;
    } else if (strcmp(path, "/proc/1234/cmdline") == 0) {
        data = cmd_data;
        cmd_reads++;
    } else {
        return NULL;
    }

    if (data == NULL)
        return NULL;

    f = tmpfile();
    assert(f != NULL);
    assert(fputs(data, f) >= 0);
    rewind(f);
    return f;
}

#define opendir test_opendir
#define readdir test_readdir
#define closedir test_closedir
#define stat(path, sb) test_stat(path, sb)
#define fopen test_fopen
#include "../proc.c"
#undef fopen
#undef stat
#undef closedir
#undef readdir
#undef opendir

static struct ProcList pl;
static char stat_line[512];

static void sample(Counter64 utime, Counter64 stime,
                   Counter64 starttime, Counter64 total)
{
    __extension__ snprintf(
        stat_line, sizeof(stat_line),
        "1234 (worker) S 1 "
        "0 0 0 0 0 0 0 0 0 "
        "%llu %llu 0 0 20 0 1 0 %llu 4096 1\n",
        utime, stime, starttime);

    stat_data = stat_line;

    proc_update(&pl, 1, total, 4.0f, 1.0f);
}

static struct ProcInfo *current(void)
{
    assert(pl.count == 1);
    return &pl.buf[pl.cur][0];
}

int main(void)
{
    Counter64 boundary, start, total;
    struct ProcInfo *p;

    memset(&pl, 0, sizeof(pl));

    boundary = (Counter64)65536UL * 65536UL;
    start = boundary + 100;
    total = boundary * 12;

    /* 1. Parse and retain large process counters. */
    cmd_data = "original-worker";

    sample(boundary - 20, 10, start, total);

    p = current();

    assert(p->pid == 1234);
    assert(p->ticks == boundary - 10);
    assert(p->starttime == start);
    assert(p->prev_ticks == p->ticks);
    assert(p->cpu_pct == 0.0f);
    assert(strcmp(p->cmd, "original-worker") == 0);
    puts("PASS: 64-bit process counter baseline");

    /* 2. Cross the unsigned 32-bit tick boundary. */
    sample(boundary + 20, 20, start, total + 100);

    p = current();

    assert(p->ticks == boundary + 40);
    assert(p->prev_ticks == boundary - 10);
    assert(p->cpu_pct == 50.0f);
    puts("PASS: process ticks cross 32-bit boundary");

    /* 3. Existing process retains its cached command. */
    assert(cmd_reads == 1);
    assert(strcmp(p->cmd, "original-worker") == 0);
    puts("PASS: stable process identity and command cache");

    /* 4. Genuine zero CPU utilization. */
    sample(boundary + 20, 20, start, total + 200);

    assert(current()->cpu_pct == 0.0f);
    puts("PASS: genuine zero process utilization");

    /* 5. Reused PID with identical low 32 starttime bits. */
    cmd_data = "replacement-worker";

    sample(boundary + 70, 20,
           start + boundary, total + 300);

    p = current();

    assert(p->starttime == start + boundary);
    assert(p->prev_ticks == p->ticks);
    assert(p->cpu_pct == 0.0f);
    assert(strcmp(p->cmd, "replacement-worker") == 0);
    assert(cmd_reads == 2);
    puts("PASS: PID reuse with 64-bit starttime");

    /* 6. New process begins accumulating CPU usage. */
    sample(boundary + 95, 20,
           start + boundary, total + 400);

    assert(current()->cpu_pct == 25.0f);
    puts("PASS: PID reuse baseline recovery");

    /* 7. System counter reset. */
    sample(boundary + 120, 20,
           start + boundary, 100);

    assert(current()->cpu_pct == 0.0f);
    assert(pl.prev_total_ticks == 100);
    puts("PASS: system tick counter reset");

    /* 8. Process counter reset. */
    sample(10, 5, start + boundary, 200);

    assert(current()->cpu_pct == 0.0f);
    puts("PASS: process tick counter reset");

    /* 9. Recover after counter resets. */
    sample(60, 5, start + boundary, 300);

    assert(current()->cpu_pct == 50.0f);
    puts("PASS: process counter reset recovery");

    /* 10. Process disappears and returns. */
    present = 0;

    proc_update(&pl, 1, 400, 4.0f, 1.0f);

    assert(pl.count == 0);

    present = 1;

    sample(100, 5, start + boundary, 500);

    assert(current()->cpu_pct == 0.0f);
    assert(current()->prev_ticks == current()->ticks);
    puts("PASS: disappeared and returning process");

    puts("ALL 10 PROCESS TESTS PASSED");
    return 0;
}
