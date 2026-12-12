# Changelog

## v1.7.0

### Added

- Independent utilization and video memory history for up to four GPUs.
- GPU selection in History using the `g` key.
- GPU identity and sleep-state information in the History heading.
- SATA/ATA drive temperatures through the Linux drivetemp driver.
- Automated regression tests covering seven components and 61 test groups.
- Independent 32-bit and 64-bit GitHub Actions build and test jobs.

### Fixed

- Monotonic timer overflow on 32-bit systems with extended uptime.
- Truncation of cumulative CPU, disk and process counters.
- Counter reset handling and process identity tracking across PID reuse.
- Unavailable RAM, GPU and per-core history samples being represented as zero.
- Missing GPU history samples affecting maximum and average calculations.
- Legacy AMD GPU smoothing state after interrupted measurements.
- GPU history association when device enumeration order changes.

### Improved

- Suspend-aware GPU sampling and deferred hardware initialization.
- Conservative NVIDIA polling when a detected GPU is suspended.
- NVIDIA device detection when NVML is unavailable.
- Strict C90 cross-architecture build verification.
- No additional runtime dependencies.

### Validation

- 61 automated test groups passing on each architecture.
- Physical testing on four systems covering legacy Radeon, Intel and NVIDIA.
- Physical 32-bit execution on an Intel Celeron D.
- Physical 32-bit execution beyond 34 days of system uptime.
- SATA HDD and SSD temperature monitoring verified.

### Known testing limitations

- Physical GPU suspension and resume remain unverified because the hybrid
  NVIDIA test system reported Runtime D3 as unsupported.
- Physical 32-bit executable tests used 64-bit Linux kernels.
- Simulated power management tests do not establish physical no-wake behaviour.

## Earlier releases

See the GitHub release history for v1.6.0 and earlier versions:

https://github.com/Lightcode-Dev/sysmon/releases
