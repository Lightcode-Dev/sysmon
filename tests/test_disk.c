/*
 * Regression tests for production diskstats parsing.
 * No physical disks are accessed or modified.
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <assert.h>

static const char *diskstats_data;

static FILE *test_fopen(const char *path, const char *mode)
{
    FILE *f;

    (void)mode;

    if (strcmp(path, "/proc/diskstats") != 0)
        return NULL;

    if (diskstats_data == NULL)
        return NULL;

    f = tmpfile();
    assert(f != NULL);
    assert(fputs(diskstats_data, f) >= 0);
    rewind(f);
    return f;
}

static int test_access(const char *path, int mode)
{
    (void)mode;

    if (strcmp(path, "/sys/block/sda") == 0)
        return 0;

    return -1;
}

#define fopen test_fopen
#define access test_access
#define BLOCK_SYS_DIR "/dev/null"
#include "../sysmon.c"
#undef access
#undef fopen

static struct SystemStatus st;

int main(void)
{
    Counter64 boundary;

    memset(&st, 0, sizeof(st));
    st.dt = 1.0f;

    boundary = (Counter64)65536UL * 65536UL;

    /* 1. Initial sample establishes a 64-bit baseline. */
    diskstats_data =
        "8 0 sda 1 0 4294967290 0 1 0 5000000000 0\n";

    read_disk_io(&st);

    assert(st.num_diskio == 1);
    assert(st.diskio[0].prev_read == boundary - 6);
    assert(st.diskio[0].prev_write ==
           (Counter64)5000UL * 1000000UL);
    assert(st.diskio[0].read_rate == 0.0f);
    assert(st.diskio[0].write_rate == 0.0f);
    puts("PASS: 64-bit disk counter baseline");

    /* 2. Cross the 32-bit sector counter boundary. */
    diskstats_data =
        "8 0 sda 1 0 4294967306 0 1 0 5000000032 0\n";

    read_disk_io(&st);

    assert(st.diskio[0].prev_read == boundary + 10);
    assert(st.diskio[0].read_rate == 8192.0f);
    assert(st.diskio[0].write_rate == 16384.0f);
    puts("PASS: disk counters cross 32-bit boundary");

    /* 3. Rates account for the actual sample interval. */
    st.dt = 2.0f;

    diskstats_data =
        "8 0 sda 1 0 4294967322 0 1 0 5000000064 0\n";

    read_disk_io(&st);

    assert(st.diskio[0].read_rate == 4096.0f);
    assert(st.diskio[0].write_rate == 8192.0f);
    puts("PASS: disk sampling interval");

    /* 4. Counter reset must not produce a huge rate. */
    diskstats_data =
        "8 0 sda 1 0 10 0 1 0 20 0\n";

    read_disk_io(&st);

    assert(st.diskio[0].read_rate == 0.0f);
    assert(st.diskio[0].write_rate == 0.0f);
    assert(st.diskio[0].prev_read == 10);
    assert(st.diskio[0].prev_write == 20);
    puts("PASS: disk counter reset");

    /* 5. Recover from a reset using the new baseline. */
    st.dt = 1.0f;

    diskstats_data =
        "8 0 sda 1 0 12 0 1 0 24 0\n";

    read_disk_io(&st);

    assert(st.diskio[0].read_rate == 1024.0f);
    assert(st.diskio[0].write_rate == 2048.0f);
    puts("PASS: disk counter reset recovery");

    /* 6. Skip partitions, virtual devices and bad lines. */
    diskstats_data =
        "8 0 sda 1 0 12 0 1 0 24 0\n"
        "8 1 sda1 1 0 12 0 1 0 24 0\n"
        "7 0 loop0 1 0 12 0 1 0 24 0\n"
        "1 0 ram0 1 0 12 0 1 0 24 0\n"
        "malformed line\n";

    read_disk_io(&st);

    assert(st.num_diskio == 1);
    assert(strcmp(st.diskio[0].name, "sda") == 0);
    assert(st.diskio[0].read_rate == 0.0f);
    puts("PASS: disk filtering and malformed input");

    /* 7. Remove a disappeared disk. */
    diskstats_data = "";

    read_disk_io(&st);

    assert(st.num_diskio == 0);
    puts("PASS: disappeared disk");

    /* 8. A returning disk starts with a fresh baseline. */
    diskstats_data =
        "8 0 sda 1 0 9000000000 0 1 0 8000000000 0\n";

    read_disk_io(&st);

    assert(st.num_diskio == 1);
    assert(st.diskio[0].read_rate == 0.0f);
    assert(st.diskio[0].write_rate == 0.0f);
    puts("PASS: returning disk baseline");

    puts("ALL 8 DISK TESTS PASSED");
    return 0;
}
