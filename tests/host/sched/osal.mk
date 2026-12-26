# SCHED-01 S2: the OSAL backend over lib/sched (kernel/duneos_kernel/src/osal_dsched.c) and the
# unchanged conformance suite on the PC port, for 1, 2 and 4 cores (AC10). Uses the variables of
# core.mk; the allocator is the one of the FreeRTOS host run, every capability class is the libc heap.

OSAL_DSCHED_DIR  := $(CURDIR)/sched/osal
DSCHED_PORT_DIR  := $(SCHED_DIR)/port/posix
OSAL_DSCHED_SRC  := $(KSRC)/osal_dsched.c freertos_posix/osal_port_posix.c \
                    osal_conformance_runner.c osal_conformance_suite.c \
                    sched/osal/test_osal_conformance_dsched.c \
                    $(DSCHED_PORT_DIR)/dsched_port_posix.c $(DSCHED_PORT_DIR)/dsched_posix_guard.c
OSAL_DSCHED_WRAP := -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=free,--wrap=printf,--wrap=fprintf,--wrap=puts,--wrap=putchar,--wrap=fputs,--wrap=fputc,--wrap=fwrite,--wrap=fflush,--wrap=vprintf,--wrap=vfprintf

define OSAL_DSCHED_RULE
test_osal_conformance_dsched_$(1): $(OSAL_DSCHED_SRC) $(SCHED_SRC) $(SCHED_HDR) \
        $(OSAL_DSCHED_DIR)/duneos/osal_backend.h osal_conformance.h $(OSAL_HDR)
	$$(CC) $$(CFLAGS) -pthread -DDSCHED_POSIX_CORES=$(1) -I$(OSAL_DSCHED_DIR) -I$(KINC) -I. \
	    -I$(SCHED_DIR)/include -I$(SCHED_DIR) -I$(DSCHED_PORT_DIR) \
	    $(OSAL_DSCHED_SRC) $(SCHED_SRC) $(OSAL_DSCHED_WRAP) -o $$@
endef
$(foreach n,1 2 4,$(eval $(call OSAL_DSCHED_RULE,$(n))))

OSAL_DSCHED_TESTS := test_osal_conformance_dsched_1 test_osal_conformance_dsched_2 test_osal_conformance_dsched_4
TESTS += $(OSAL_DSCHED_TESTS)
all: $(OSAL_DSCHED_TESTS)
