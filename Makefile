CC = gcc
CFLAGS ?= -O2
WARN = -Wall -Wextra -pedantic -ansi
PREFIX ?= /usr/local
OBJS = main.o sysmon.o proc.o config.o ui.o gpu.o gpu_sysfs.o gpu_amd.o gpu_intel.o history.o

.PHONY: clean install uninstall test test32 test64 check check32 check64

# Extra libraries, only where the C library needs them. Each test links a tiny program without
# the library and adds it only if that fails:
#   -lrt: glibc older than 2.17 keeps clock_gettime in librt
#   -ldl: glibc older than 2.34 keeps dlopen (used to load NVIDIA's library) in libdl
HASH := \#
RTTEST = printf '%s\n' '$(HASH)include <time.h>' 'int main(void) { struct timespec t; return clock_gettime(CLOCK_MONOTONIC, &t); }'
DLTEST = printf '%s\n' '$(HASH)include <dlfcn.h>' 'int main(void) { return dlopen("x", RTLD_LAZY) == 0; }'
NEEDS_RT := $(shell $(RTTEST) | $(CC) $(CFLAGS) $(LDFLAGS) -x c - -o /dev/null >/dev/null 2>&1 && echo no || echo yes)
NEEDS_DL := $(shell $(DLTEST) | $(CC) $(CFLAGS) $(LDFLAGS) -x c - -o /dev/null >/dev/null 2>&1 && echo no || echo yes)
LIBS =
ifeq ($(NEEDS_RT),yes)
LIBS += -lrt
endif
ifeq ($(NEEDS_DL),yes)
LIBS += -ldl
endif

sysmon: $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) $(OBJS) $(LIBS) -o sysmon

%.o: %.c
	$(CC) $(CFLAGS) $(WARN) -c $<

main.o: main.c sysmon.h gpu.h proc.h config.h ui.h history.h types.h
sysmon.o: sysmon.c sysmon.h gpu.h types.h
gpu.o: gpu.c gpu.h gpu_amd.h gpu_intel.h gpu_sysfs.h
gpu_sysfs.o: gpu_sysfs.c gpu_sysfs.h gpu.h
gpu_amd.o: gpu_amd.c gpu_amd.h gpu_amd_ids.h gpu_sysfs.h gpu.h
gpu_intel.o: gpu_intel.c gpu_intel.h gpu_sysfs.h gpu.h
history.o: history.c history.h sysmon.h types.h
proc.o: proc.c proc.h sysmon.h types.h
config.o: config.c config.h proc.h types.h
ui.o: ui.c ui.h proc.h sysmon.h gpu.h history.h types.h

install: sysmon
	install -Dm755 sysmon $(DESTDIR)$(PREFIX)/bin/sysmon
	install -Dm644 sysmon.conf.example $(DESTDIR)$(PREFIX)/share/doc/sysmon/sysmon.conf.example
	install -Dm644 README.md $(DESTDIR)$(PREFIX)/share/doc/sysmon/README.md

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/sysmon
	rm -rf $(DESTDIR)$(PREFIX)/share/doc/sysmon

# Regression tests exercise production code.
TEST_FLAGS = $(WARN) -Werror -UNDEBUG
TEST_SUFFIX ?= native

test:
	$(CC) $(CFLAGS) $(TEST_FLAGS) -I. tests/test_gpu_history.c history.c $(LDFLAGS) -o tests/test_gpu_history$(TEST_SUFFIX)
	./tests/test_gpu_history$(TEST_SUFFIX)
	$(CC) $(CFLAGS) $(TEST_FLAGS) -I. tests/test_history.c history.c $(LDFLAGS) -o tests/test_history$(TEST_SUFFIX)
	./tests/test_history$(TEST_SUFFIX)
	$(CC) $(CFLAGS) $(TEST_FLAGS) -I. tests/test_counters.c $(LDFLAGS) $(LIBS) -o tests/test_counters$(TEST_SUFFIX)
	./tests/test_counters$(TEST_SUFFIX)
	$(CC) $(CFLAGS) $(TEST_FLAGS) -ffunction-sections -fdata-sections -I. tests/test_timer.c $(LDFLAGS) -Wl,--gc-sections $(LIBS) -o tests/test_timer$(TEST_SUFFIX)
	./tests/test_timer$(TEST_SUFFIX)
	$(CC) $(CFLAGS) $(TEST_FLAGS) -I. tests/test_disk.c $(LDFLAGS) $(LIBS) -o tests/test_disk$(TEST_SUFFIX)
	./tests/test_disk$(TEST_SUFFIX)
	$(CC) $(CFLAGS) $(TEST_FLAGS) -I. tests/test_proc.c $(LDFLAGS) $(LIBS) -o tests/test_proc$(TEST_SUFFIX)
	./tests/test_proc$(TEST_SUFFIX)
	$(CC) $(CFLAGS) $(TEST_FLAGS) -I. tests/test_gpu_collectors.c gpu.c gpu_sysfs.c gpu_amd.c gpu_intel.c $(LDFLAGS) -Wl,--wrap=dlopen -Wl,--wrap=syscall -Wl,--wrap=clock_gettime $(LIBS) -o tests/test_gpu_collectors$(TEST_SUFFIX)
	./tests/test_gpu_collectors$(TEST_SUFFIX)

test64:
	$(MAKE) test CFLAGS="$(CFLAGS) -m64" TEST_SUFFIX=64

test32:
	$(MAKE) test CFLAGS="$(CFLAGS) -m32" TEST_SUFFIX=32

# Full application and regression checks.
# Build sequentially because both architectures share object files.
check:
	$(MAKE) check64
	$(MAKE) check32

check64:
	$(MAKE) clean
	$(MAKE) sysmon CFLAGS="$(CFLAGS) -m64 -Werror"
	file ./sysmon
	$(MAKE) test64
	$(MAKE) clean

check32:
	$(MAKE) clean
	$(MAKE) sysmon CFLAGS="$(CFLAGS) -m32 -Werror"
	file ./sysmon
	$(MAKE) test32
	$(MAKE) clean

clean:
	rm -f *.o sysmon
	rm -f tests/test_gpu_history32 tests/test_gpu_history64 tests/test_gpu_historynative
	rm -f tests/test_history32 tests/test_history64 tests/test_historynative
	rm -f tests/test_counters32 tests/test_counters64 tests/test_countersnative
	rm -f tests/test_timer32 tests/test_timer64 tests/test_timernative
	rm -f tests/test_disk32 tests/test_disk64 tests/test_disknative
	rm -f tests/test_proc32 tests/test_proc64 tests/test_procnative
	rm -f tests/test_gpu_collectors32 tests/test_gpu_collectors64 tests/test_gpu_collectorsnative
