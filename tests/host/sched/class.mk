# SCHED-01 S3: the classes, budgets, weights, placement and accounting under the simulator (virtual time).
# Independent of core.mk (included after this file), so it carries its own variable names.

CLASS_DIR := $(ROOT)/lib/sched
CLASS_INC := -I$(CLASS_DIR)/include -I$(CLASS_DIR) -Isched/sim -I.
CLASS_SRC := $(CLASS_DIR)/dsched.c $(CLASS_DIR)/dsched_timer.c $(CLASS_DIR)/dsched_class.c \
             $(CLASS_DIR)/dsched_sync.c $(CLASS_DIR)/dsched_service.c
CLASS_HDR := $(wildcard $(CLASS_DIR)/include/duneos/*.h) $(CLASS_DIR)/dsched_internal.h \
             sched/sim/sim.h sched/sim/duneos/dsched_port_arch.h sched/sched_test.h sched/class_test.h tassert.h
CLASS_CF  := -D_DEFAULT_SOURCE -DDSCHED_CHECKS

define CLASS_SIMTEST
test_dsched_$(1)_$(2): sched/test_dsched_$(1).c sched/sim/sim.c $(CLASS_SRC) $(CLASS_HDR)
	$$(CC) $$(CFLAGS) $(CLASS_CF) -DDSCHED_SIM_CORES=$(2) $(CLASS_INC) sched/test_dsched_$(1).c \
	    sched/sim/sim.c $(CLASS_SRC) -o $$@
endef

CLASS_SUITES := budget fair place audit proof fuzz
CLASS_TESTS  := $(foreach s,$(CLASS_SUITES),$(foreach n,1 2 4,test_dsched_$(s)_$(n)))
$(foreach s,$(CLASS_SUITES),$(foreach n,1 2 4,$(eval $(call CLASS_SIMTEST,$(s),$(n)))))
TESTS += $(CLASS_TESTS)
all: $(CLASS_TESTS)
