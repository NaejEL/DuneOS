# SCHED-01 S1: the scheduler core under the simulator. Included by the Makefile (`include sched/*.mk`);
# each step adds its own *.mk beside this one.

SCHED_DIR := $(ROOT)/lib/sched
SCHED_INC := -I$(SCHED_DIR)/include -I$(SCHED_DIR) -Isched/sim -I.
SCHED_SRC := $(SCHED_DIR)/dsched.c $(SCHED_DIR)/dsched_timer.c $(SCHED_DIR)/dsched_class.c \
             $(SCHED_DIR)/dsched_sync.c $(SCHED_DIR)/dsched_service.c
SCHED_HDR := $(wildcard $(SCHED_DIR)/include/duneos/*.h) $(SCHED_DIR)/dsched_internal.h \
             sched/sim/sim.h sched/sim/duneos/dsched_port_arch.h tassert.h
SCHED_CF  := -D_DEFAULT_SOURCE -DDSCHED_CHECKS

# One source, three binaries: the simulator's core count is a compile-time constant of the port.
define SCHED_SIMTEST
test_dsched_$(1)_$(2): sched/test_dsched_$(1).c sched/sim/sim.c $(SCHED_SRC) $(SCHED_HDR)
	$$(CC) $$(CFLAGS) $(SCHED_CF) -DDSCHED_SIM_CORES=$(2) $(SCHED_INC) sched/test_dsched_$(1).c \
	    sched/sim/sim.c $(SCHED_SRC) -o $$@
endef

SCHED_S1_SUITES := core timer task trace review
SCHED_S1_TESTS  := $(foreach s,$(SCHED_S1_SUITES),$(foreach n,1 2 4,test_dsched_$(s)_$(n)))
$(foreach s,$(SCHED_S1_SUITES),$(foreach n,1 2 4,$(eval $(call SCHED_SIMTEST,$(s),$(n)))))
TESTS += $(SCHED_S1_TESTS)
all: $(SCHED_S1_TESTS)
