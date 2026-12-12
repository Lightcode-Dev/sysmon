# sysmon

A live system monitor for the Linux terminal, written in C90. It reads
`/proc` and `/sys` directly and has no dependencies beyond the C library.

It shows overall and per-core CPU usage (with per-core temperatures on Intel),
memory, network throughput per interface, disk space and disk I/O, and an
interactive process table: sorting, filtering, a collapsible tree view, per-process
disk I/O, a details popup, signalling, mouse support and color themes. Bars fade from
green to red with load, and the layout adapts to the terminal size.

GPU monitoring supports NVIDIA, AMD and Intel hardware, including older
Radeon cards. Historical graphs track system activity and individual GPUs.
Drive temperature monitoring supports NVMe and compatible SATA/ATA drives.

Sysmon supports both 32-bit and 64-bit Linux userspace, with 64-bit
cumulative counters and monotonic timing suitable for long-running systems.

## Install

Arch Linux, from the AUR (the package is called sysmon-tui, the command is sysmon):

    yay -S sysmon-tui

Or build from source as described below.

## Build and run

You need `gcc` and `make` (on Arch: `sudo pacman -S base-devel`).

    make
    ./sysmon

Quit with `q` or Ctrl+C.

Install and uninstall (the prefix defaults to `/usr/local`):

    sudo make install
    sudo make uninstall

For packaging, `DESTDIR` and `PREFIX` are honoured and `CFLAGS` / `LDFLAGS` from the
environment are used (see the included `PKGBUILD`):

    make CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS"
    make DESTDIR="$pkgdir" PREFIX=/usr install

The code builds in GCC's C90 mode (`-ansi -Wall -Wextra -pedantic`)
without warnings, using explicit compiler extensions where required,
including for 64-bit integer types.

## Terminal requirements

A terminal with 256 colors and UTF-8 (kitty, foot, alacritty, most others). The bars and
borders use box-drawing characters; for a plain-ASCII look change `BAR_FULL` /
`BAR_EMPTY` at the top of `ui.c`. Minimum size is 40x12. The process table needs about
5 free rows under the panels, so use a tall window, or a wide one (84+ columns switches
to a two-column layout that leaves more room).

## Keys

| Key                    | Action                                              |
|------------------------|-----------------------------------------------------|
| `j` / `k`, arrows      | move the selection                                  |
| PgUp / PgDn, `g` / `G` | page, jump to top (`g` also un-picks the process) or bottom |
| `c` `m` `p` `u` `n` `o` | sort by CPU, memory, PID, user, name, disk I/O (again = flip) |
| Left / Right           | cycle the sort column                               |
| `r`                    | reverse the order                                   |
| `t`                    | toggle tree view                                    |
| `Space`                | fold or unfold the selected branch (tree view)      |
| `/`                    | filter by command, user or PID (Enter keeps, Esc clears) |
| `Enter` or `i`         | details popup for the selected process              |
| `x`                    | send a signal: `t` = SIGTERM, `k` = SIGKILL, other key cancels |
| `z`                    | pause or resume updates (look around without the list moving) |
| `T`                    | cycle the color theme                               |
| `h`                    | show or hide the History graphs (`h` or Esc goes back) |
| `c`                    | in the History view: switch between the system graphs and one graph per CPU core |
| `g`                    | in the History view: select the next GPU and return to the system graphs |
| `q`                    | quit (closes the popup first if it is open)         |

History (`h`): the last 10 minutes of CPU usage, memory in use, download and upload speed, disk
read and write speed, and (with a GPU) GPU load and video memory, one graph per value, newest on
the right. It takes the whole screen, so the process table is hidden until you press `h` or Esc
again; `z`, `T` and `q` still work there. Press `c` for a second page with one graph per CPU core
(a machine with more cores than the screen has rows shows the first ones and says how many more).
Percent graphs fade from green (low) to red (high) by height; the network and disk graphs rescale
to the busiest moment in view, and each graph also shows its current, maximum and average value.
Network speed is the sum of the interfaces the Network panel lists, so traffic that crosses two of
them (a card and a bridge on top of it) counts twice: hide the extra one with `hide_interfaces`. Disk
speed is the sum of the physical disks; LVM (`dm-*`), software RAID (`md*`) and network block
devices are left out because they repeat the traffic of the disks underneath. Samples are only
recorded while sysmon runs and is not paused, so the graphs start empty.

On systems with multiple GPUs, press `g` in History to cycle between them.
Each GPU has independent utilization and video memory history, associated
with its device identity (normally its PCI address). The heading identifies
the selected GPU.

Unavailable RAM, GPU and per-core history measurements are represented
as `n/a` rather than artificial zeroes when the collector reports them
as unavailable. Network and disk collectors may still report zero when
measurements cannot be obtained. Missing historical samples appear as gaps marked by dots and are
excluded from maximum and average calculations. A genuine zero remains a
valid measurement. Suspended GPUs do not contribute utilization or video
memory samples while asleep.

Mouse: click a row to select it, click the selected row again for details, click a
column header to sort by it, scroll the wheel to move. A click anywhere closes the
popup. While mouse support is on, most terminals need Shift held to select text.

Ctrl+Z suspends sysmon and hands the terminal back in its normal state; `fg` brings it back. Resizing the
window redraws immediately.

Until you pick something, the highlight simply sits on the first row and the list moves under
it. Once you move it (`j`/`k`, arrows or a click) it follows that process by PID and stays on the
same screen row while the list re-sorts around it. `g` or Home returns to the top. Changing the
sort or filter also jumps back to the top. A folded branch shows
`[+N]`, the number of processes it hides; folding is ignored while a filter is active.

## Configuration

Copy `sysmon.conf.example` (installed in `/usr/share/doc/sysmon/`) to
`~/.config/sysmon/config`, or `$XDG_CONFIG_HOME/sysmon/config`. Every option is optional:

    theme = nord          # default, nord, gruvbox, dracula, mono
    mouse = on            # on or off
    tree = off            # start in tree view
    sort = cpu            # cpu, mem, pid, user, name, io
    sort_order = desc     # desc or asc
    hide_interfaces = veth*, docker0   # network interfaces to hide (a trailing * matches any ending)
    hide_down = off                    # on: also hide interfaces whose link is down
    gpu = on                           # on or off: the GPU panel (NVIDIA, AMD or Intel)

Problems in the file (an unknown option, a bad value) are reported in the footer on
start-up, and the rest of the file is still used. The `mono` theme uses no colors at all:
the selected row is shown in reverse video.

## How the numbers are made

- **CPU %**: change in `/proc/stat` idle vs. total ticks between two samples.
- **Per-process CPU %**: change in a process's user+system ticks, divided by the ticks one
  core could have used in that interval. It is percent of one core, so a busy
  multi-threaded process can pass 100.
- **Per-process disk I/O**: change in `read_bytes` + `write_bytes` from `/proc/<pid>/io`
  (real storage traffic; page-cache hits do not count). The kernel only lets you read your
  own processes unless you are root; the rest show `-`.
- **Per-core temperature**: the Intel `coretemp` driver has one sensor per physical core;
  each logical CPU is mapped to its core through `topology/core_id`, so hyperthread
  siblings show the same value. AMD's `k10temp` has no per-core sensors, so only the
  package temperature is shown.
- **Network and disk rates**: byte counters from `/proc/net/dev` and `/proc/diskstats`,
  differenced between samples and divided by the real elapsed time. Loopback, loop and ram devices are skipped.
- **Memory "used"**: total minus `MemAvailable`, like `free` and btop.
- **Swap**: `SwapTotal` minus `SwapFree` from `/proc/meminfo`. zram shows up here when it is used as swap.
- **Load averages**: the first three numbers of `/proc/loadavg`, shown in the header when it is wide enough.
- **CPU clock**: `scaling_cur_freq` in each CPU's `cpufreq` directory, shown next to each core when the panel
  is wide enough.
- **NVMe temperature**: every NVMe controller has a hwmon sensor whose `device` link names the controller, so
  the temperature of `nvme0` is shown on the `nvme0n1` row of the Disks panel.
- **SATA/ATA temperature**: compatible drives expose temperatures through the Linux
  `drivetemp` hwmon driver. Sysmon reads the corresponding `temp1_input` sensor
  under the block device's hwmon directory. If the sensor is unavailable, no
  temperature is displayed.
- **Link dot** in front of each network interface, from `/sys/class/net/<name>/operstate`: green = up,
  red = down, hollow = unknown (loopback and some virtual devices report that).

## Source layout

| File          | Purpose                                                         |
|---------------|-----------------------------------------------------------------|
| `sysmon.c/.h` | collects CPU, temperatures, memory, network, disks              |
| `proc.c/.h`   | reads `/proc/<pid>`, per-process CPU and I/O, sorting, tree, details |
| `gpu.c/.h`    | GPU stats: NVIDIA through NVML, loaded at run time with `dlopen` |
| `gpu_amd.c/.h`| AMD GPU stats from sysfs, and the load of older Radeons from a register |
| `gpu_intel.c/.h` | Intel GPU stats from sysfs (the i915 and xe drivers) |
| `gpu_sysfs.c/.h` | file reading and name lookup shared by the GPU readers |
| `history.c/.h`| the last 10 minutes of samples that the History graphs draw     |
| `config.c/.h` | reads the config file                                           |
| `ui.c/.h`     | drawing (panels, themes, popup), key and mouse handling         |
| `main.c`      | terminal setup, main loop, decoding of keys and mouse reports   |
| `types.h`     | shared 64-bit cumulative counter type                          |
| `tests/`      | automated regression tests                                    |

Limits: 64 CPUs, 8 network interfaces, 8 mounted filesystems, 8 disks, 4 GPUs, 4096 processes and
64 folded branches are tracked; the constants are at the top of `sysmon.h` and `proc.h`.

## Known limitations

- Linux only.
- Per-core temperatures need the `coretemp` driver; without it the column is hidden.
- SATA/ATA temperatures require a compatible drive and the kernel's `drivetemp`
  driver (`sudo modprobe drivetemp` where available). Not all drives expose a
  usable temperature sensor. Temperature polling may affect drive standby
  behaviour.
- GPU panel: NVIDIA cards need the NVIDIA driver (`libnvidia-ml.so.1`, in `nvidia-utils` on Arch),
  loaded dynamically when needed. The NVML library must match sysmon's
  userspace architecture. If NVML is unavailable, detected NVIDIA devices can
  still be listed through sysfs, but detailed measurements may be unavailable.
  AMD and Intel cards require no additional userspace libraries.
  None of this is needed to build sysmon, and machines without such a card are unaffected.
  What an AMD card shows depends on its age:

  | Card                                         | Driver   | Shown                                              |
  |----------------------------------------------|----------|----------------------------------------------------|
  | GCN and newer (RX 400 and up, Ryzen graphics)| amdgpu   | load, video memory, temperature, power, fan, clocks |
  | Radeon HD 2000 to HD 6000 (R600 to Cayman)   | radeon   | video memory, temperature, fan, clock; load if you can open the card's `/dev/dri/renderD*` (the `video` or `render` group) |
  | Radeon 7000 to X1950 and IGPs such as the Xpress 200 (R100 to R580) | radeon | name, video memory; load only with read access to the card's registers |

  Those oldest chips have no sensors and the kernel offers no way to read their registers, so
  sysmon maps the card's register file (`/sys/bus/pci/devices/<card>/resource2`) and looks at the
  "graphics engine busy" bit of the `RBBM_STATUS` register about 100 times in a quick burst each
  second; the share of busy looks is the load, averaged over the last four seconds so that it does
  not jump about. Reading that file needs root, so without it the panel says "Util n/a (no
  permission)". Run sysmon with `sudo` to try it, or give a group read access
  with a udev rule such as (put it in `/etc/udev/rules.d/99-gpu-regs.rules`):

      SUBSYSTEM=="pci", ATTR{vendor}=="0x1002", ATTR{class}=="0x03*", RUN+="/bin/sh -c 'chgrp video /sys%p/resource2; chmod 640 /sys%p/resource2'"

  Intel GPUs (the `i915` and `xe` drivers) show their clock and a load figure. Integrated ones have
  no sensors and no memory of their own (the panel says so); cards with their own memory show no
  memory figure yet. How the load is found depends on what sysmon may read:

  - With permission to open the driver's `perf` counters (root, `CAP_PERFMON`, or
    `kernel.perf_event_paranoid` at 0 or lower) on `i915`, it is the busiest engine's busy time
    (render, copy, video, video enhance): the same numbers `intel_gpu_top` shows, and the panel
    lists each engine's own share, busiest first, on the line below the memory row. Most
    distributions allow this for root only. A way to give a program the permission without
    running it as root is `sudo setcap cap_perfmon+ep /usr/bin/sysmon`; I have not tried that.
  - Without it, and always on `xe`, the load is an estimate: the kernel counts how long the GPU
    spends in its deepest sleep state (RC6), and 100% minus the share of time asleep is shown.
    The panel marks it `Util~`. It is generous: a GPU doing light, steady work such as a video
    encode never goes to sleep, so it reads 100% while using a fraction of the GPU.

  The first reading after start-up shows `n/a`, because a load needs two readings.

  For `radeon` cards the amount of video memory and how much is in use come from two kernel
  ioctls on the card's render node (`/dev/dri/renderD*`), so being in the `video` or `render` group
  is enough. If sysmon cannot open it, it shows the size of the card's PCI memory window instead,
  marked "size only"; that can differ from the real amount, especially on an IGP.

  Sysmon checks GPU runtime power states before collecting detailed metrics.
  Devices reported as suspended are shown as asleep, with unavailable metrics.
  AMD hardware initialization and Intel performance counter initialization
  are deferred until the device is awake.

  If any detected NVIDIA GPU is suspended, sysmon skips NVML polling for all
  NVIDIA GPUs to avoid waking a sleeping device. Consequently, an awake NVIDIA
  GPU may also have unavailable measurements in a mixed-power-state system.

  Polling an already awake GPU may prevent it from returning to sleep.
  Set `gpu = off` if that matters. Physical no-wake behaviour depends on the
  hardware and driver and has not yet been independently verified.
- If `/proc` is mounted with `hidepid`, only your own processes are visible.

## License

sysmon is free software, released under the GNU General Public License, version 3 or (at your option) any later version. See the `LICENSE` file.

## Development and testing

Sysmon includes automated regression tests that exercise production code
without requiring root privileges or physical GPU hardware.

### Running tests

| Command | Description |
|---------|-------------|
| `make test` | Run regression tests using the native architecture |
| `make test64` | Run 64-bit regression tests |
| `make test32` | Run 32-bit regression tests |
| `make check64` | Clean 64-bit application build and regression tests |
| `make check32` | Clean 32-bit application build and regression tests |
| `make check` | Run both architecture checks sequentially |

The architecture-specific checks require a GCC multilib toolchain.
Full application checks also require the `file` utility.

The `check` targets remove generated binaries and object files after
successful completion. Run `make` afterward to restore the native executable.

### Regression coverage

The test suite contains 61 test groups across seven components:

- Monotonic timing and long-uptime arithmetic
- CPU and network counters
- Disk statistics and counter resets
- Process statistics and PID reuse
- System history and unavailable measurements
- Per-GPU history and stable device identities
- Simulated NVIDIA, AMD and Intel GPU collectors

Tests are compiled in strict C90 compiler mode with warnings treated
as errors.

### Continuous integration

GitHub Actions automatically builds and tests sysmon on pushes and pull
requests using independent 32-bit and 64-bit jobs on Ubuntu 24.04.

Simulated GPU tests do not replace physical hardware testing, particularly
for legacy Radeon register access and GPU runtime power management.

The testing infrastructure introduces no additional runtime dependencies
for sysmon.


### Physical hardware testing (v1.7.0)

| Hardware | Validation |
|----------|------------|
| Intel Celeron D 356 / ATI Radeon Xpress 200 | 32-bit and 64-bit executables, legacy GPU monitoring |
| NVIDIA GeForce GTX 1660 Ti | Native 64-bit monitoring and GPU history |
| Intel UHD / NVIDIA GTX 1650 Ti Mobile | Hybrid GPU monitoring and independent GPU history |
| Intel integrated graphics / SATA storage | GPU monitoring and SATA HDD/SSD temperatures |

A 32-bit executable was also tested on a physical system with more than
34 days of uptime, beyond the signed 32-bit millisecond boundary.

The full 32-bit and 64-bit regression suites pass locally and in GitHub
Actions. The physical 32-bit executable tests were performed on 64-bit
Linux kernels; a native 32-bit kernel remains untested.

Physical GPU suspension and resume testing remains outstanding. The hybrid
NVIDIA test system reported Runtime D3 as unsupported. Simulated collector
and history tests cover suspended devices, missing samples and resume
behaviour, but do not establish physical no-wake behaviour.

Stable PCI identities are used where available. Fallback identities may
not remain stable across device enumeration changes. History retains up to
four distinct GPU identities per session; restarting sysmon clears them.

NVML initialization is attempted once per session. If initialization
fails temporarily, restart sysmon to retry.

See [CHANGELOG.md](CHANGELOG.md) for release changes.
