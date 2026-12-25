# SCHED-01 S3: the PC port of the scheduler core (lib/sched/port/posix), real time and real parallelism.
# The programs run on one host thread per core, so they are real-time tests, unlike the simulator's.

POSIX_DIR   := $(ROOT)/lib/sched/port/posix
POSIX_INC   := -I$(ROOT)/lib/sched/include -I$(ROOT)/lib/sched -I$(POSIX_DIR) -I.
POSIX_CORE  := $(ROOT)/lib/sched/dsched.c $(ROOT)/lib/sched/dsched_timer.c $(ROOT)/lib/sched/dsched_class.c \
               $(ROOT)/lib/sched/dsched_sync.c $(ROOT)/lib/sched/dsched_service.c
POSIX_SRC   := $(POSIX_DIR)/dsched_port_posix.c $(POSIX_DIR)/dsched_posix_guard.c
POSIX_HDR   := $(wildcard $(ROOT)/lib/sched/include/duneos/*.h) $(ROOT)/lib/sched/dsched_internal.h \
               $(POSIX_DIR)/dsched_posix.h $(POSIX_DIR)/duneos/dsched_port_arch.h
# Programs that link the port also link these wraps: a task stopped by a signal inside malloc() or stdio
# would hold a libc lock that the next task of its core waits for (dsched_posix_guard.c).
POSIX_WRAPS := -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=free \
               -Wl,--wrap=printf,--wrap=fprintf,--wrap=vprintf,--wrap=vfprintf,--wrap=puts,--wrap=putchar \
               -Wl,--wrap=fputs,--wrap=fputc,--wrap=fwrite,--wrap=fflush
POSIX_CF    := -D_DEFAULT_SOURCE

# One source, three binaries: the number of cores is a compile-time constant of the port.
define POSIX_TEST
test_dsched_$(1)_$(2): sched/test_dsched_$(1).c $(POSIX_CORE) $(POSIX_SRC) $(POSIX_HDR) tassert.h
	$$(CC) $$(CFLAGS) $(POSIX_CF) -DDSCHED_POSIX_CORES=$(2) $(POSIX_INC) sched/test_dsched_$(1).c \
	    $(POSIX_CORE) $(POSIX_SRC) -pthread $(POSIX_WRAPS) -o $$@
endef

POSIX_TESTS := $(foreach n,1 2 4,test_dsched_posix_$(n))
$(foreach n,1 2 4,$(eval $(call POSIX_TEST,posix,$(n))))
TESTS += $(POSIX_TESTS)
all: $(POSIX_TESTS)
