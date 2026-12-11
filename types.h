#ifndef SYSMON_TYPES_H
#define SYSMON_TYPES_H

/*
 * Exact 64-bit cumulative counters on both 32-bit
 * and 64-bit systems.
 *
 * Use the compiler extension to retain support for
 * GCC's C90 compilation mode.
 */
__extension__ typedef unsigned long long Counter64;

#endif
