/*
 * Regression tests for the production monotonic timer.
 * Substitute clock_gettime without changing the system clock.
 */
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#include <assert.h>

static struct timespec fake_time;

static int test_clock_gettime(clockid_t clock_id,
                              struct timespec *ts)
{
    assert(clock_id == CLOCK_MONOTONIC);
    *ts = fake_time;
    return 0;
}

#define clock_gettime test_clock_gettime
#define main sysmon_application_main
#include "../main.c"
#undef main
#undef clock_gettime

int main(void)
{
    TimeMs before, after, expected;

    assert(sizeof(TimeMs) == 8);

    /* 1. Ordinary millisecond conversion. */
    fake_time.tv_sec = 123;
    fake_time.tv_nsec = 456789000L;

    assert(now_ms() == 123456L);
    puts("PASS: monotonic millisecond conversion");

    /* 2. Cross the signed 32-bit millisecond boundary. */
    fake_time.tv_sec = 2147483L;
    fake_time.tv_nsec = 647000000L;

    before = now_ms();
    assert(before == (TimeMs)2147483647L);

    fake_time.tv_nsec = 648000000L;
    after = now_ms();

    assert(after == before + 1);
    assert(after > before);
    puts("PASS: signed 32-bit timer boundary");

    /* 3. Cross the unsigned 32-bit millisecond boundary. */
    fake_time.tv_sec = 4294967L;
    fake_time.tv_nsec = 295000000L;

    before = now_ms();

    fake_time.tv_nsec = 296000000L;
    after = now_ms();

    expected = (TimeMs)65536L * 65536L;

    assert(before == expected - 1);
    assert(after == expected);
    puts("PASS: unsigned 32-bit timer boundary");

    /* 4. Simulated one-year uptime. */
    fake_time.tv_sec = 31536000L;
    fake_time.tv_nsec = 123000000L;

    expected = (TimeMs)31536000L * 1000L + 123L;

    assert(now_ms() == expected);
    puts("PASS: one-year monotonic uptime");

    /* 5. Sampling deadline across a second boundary. */
    fake_time.tv_sec = 31536000L;
    fake_time.tv_nsec = 900000000L;

    before = now_ms();

    fake_time.tv_sec++;
    fake_time.tv_nsec = 100000000L;

    after = now_ms();

    assert(after - before == 200);
    assert(before + 1000L - after == 800);
    puts("PASS: long-uptime sampling deadline");

    puts("ALL 5 TIMER TESTS PASSED");
    return 0;
}
