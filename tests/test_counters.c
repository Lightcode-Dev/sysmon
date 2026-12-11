/*
 * White-box regression tests for production counter helpers.
 * Include the implementation to access private static functions
 * without exporting additional production symbols.
 */
#include "../sysmon.c"
#include <assert.h>

int main(void)
{
    Counter64 boundary, large;
    Counter64 idle, total;
    Counter64 prev_idle, prev_total;
    Counter64 t[8];
    float pct;

    boundary = (Counter64)65536UL * (Counter64)65536UL;
    large = boundary * 12;

    /* 1. Counter width and parsing beyond 32 bits. */
    assert(sizeof(Counter64) == 8);
    assert((__extension__ sscanf("50000000000", "%llu",
                                &total)) == 1);
    assert(total == (Counter64)50000UL * 1000000UL);
    puts("PASS: 64-bit counter width and parsing");

    /* 2. Production CPU total calculation. */
    t[0] = boundary;
    t[1] = 100;
    t[2] = 200;
    t[3] = boundary * 2;
    t[4] = 300;
    t[5] = 400;
    t[6] = 500;
    t[7] = 600;

    times_to_totals(t, &idle, &total);

    assert(idle == boundary * 2 + 300);
    assert(total == boundary * 3 + 2100);
    puts("PASS: CPU totals beyond 32-bit range");

    /* 3. First sample establishes the baseline. */
    prev_idle = 0;
    prev_total = 0;

    pct = cpu_percent(large, large * 2,
                      &prev_idle, &prev_total, 0.0f);

    assert(pct == 0.0f);
    assert(prev_idle == large);
    assert(prev_total == large * 2);
    puts("PASS: CPU baseline initialization");

    /* 4. Cross the unsigned 32-bit boundary. */
    prev_idle = boundary - 100;
    prev_total = boundary - 10;

    pct = cpu_percent(boundary - 50, boundary + 90,
                      &prev_idle, &prev_total, 0.0f);

    assert(pct == 50.0f);
    assert(prev_total == boundary + 90);
    puts("PASS: CPU counter crosses 32-bit boundary");

    /* 5. Small deltas at very large counter values. */
    prev_idle = large;
    prev_total = large * 2;

    pct = cpu_percent(large + 750, large * 2 + 1000,
                      &prev_idle, &prev_total, 0.0f);

    assert(pct == 25.0f);
    puts("PASS: large cumulative CPU counters");

    /* 6. Counter reset preserves previous utilization. */
    pct = cpu_percent(10, 20,
                      &prev_idle, &prev_total, 25.0f);

    assert(pct == 25.0f);
    assert(prev_idle == 10);
    assert(prev_total == 20);

    pct = cpu_percent(60, 120,
                      &prev_idle, &prev_total, pct);

    assert(pct == 50.0f);
    puts("PASS: CPU counter reset and recovery");

    /* 7. No elapsed ticks. */
    pct = cpu_percent(60, 120,
                      &prev_idle, &prev_total, 50.0f);

    assert(pct == 50.0f);
    puts("PASS: unchanged CPU counters");

    /* 8. Invalid idle delta. */
    pct = cpu_percent(90, 130,
                      &prev_idle, &prev_total, 50.0f);

    assert(pct == 50.0f);
    assert(prev_idle == 90);
    assert(prev_total == 130);
    puts("PASS: invalid CPU idle delta");

    /* 9. Genuine idle and full utilization. */
    pct = cpu_percent(190, 230,
                      &prev_idle, &prev_total, 50.0f);

    assert(pct == 0.0f);

    pct = cpu_percent(190, 330,
                      &prev_idle, &prev_total, pct);

    assert(pct == 100.0f);
    puts("PASS: genuine zero and full CPU utilization");

    /* 10. Production network counter calculations. */
    assert(counter_delta(2000.0, 1000.0) == 1000.0);
    assert(counter_delta(6.0, 4294967290.0) == 12.0);
    assert(counter_delta(5000000100.0,
                         5000000000.0) == 100.0);
    assert(counter_delta(10.0, 5000000000.0) == 0.0);
    assert(counter_delta(100.0, 100.0) == 0.0);
    puts("PASS: network deltas, wraparound and reset");

    puts("ALL 10 COUNTER TESTS PASSED");
    return 0;
}
