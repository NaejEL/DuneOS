# SCHED-01 S2: semaphores, queues, event groups, mutexes, timers and critical sections of the core under
# the simulator (AC6 to AC9), for 1, 2 and 4 virtual cores. Uses SCHED_SIMTEST of core.mk.

SCHED_S2_SUITES := sync mutex service s2review
SCHED_S2_TESTS  := $(foreach s,$(SCHED_S2_SUITES),$(foreach n,1 2 4,test_dsched_$(s)_$(n)))
$(foreach s,$(SCHED_S2_SUITES),$(foreach n,1 2 4,$(eval $(call SCHED_SIMTEST,$(s),$(n)))))
$(SCHED_S2_TESTS): sched/sched_s2.h

# The critical sections are the OSAL's: its backend header over the same port calls.
define SCHED_CRITTEST
test_dsched_critical_$(1): sched/test_dsched_critical.c sched/sim/sim.c $(SCHED_SRC) $(SCHED_HDR) \
        sched/sched_s2.h sched/osal/duneos/osal_backend.h
	$$(CC) $$(CFLAGS) $(SCHED_CF) -DDSCHED_SIM_CORES=$(1) -Isched/osal -I$(KINC) $(SCHED_INC) \
	    sched/test_dsched_critical.c sched/sim/sim.c $(SCHED_SRC) -o $$@
endef
SCHED_CRIT_TESTS := $(foreach n,1 2 4,test_dsched_critical_$(n))
$(foreach n,1 2 4,$(eval $(call SCHED_CRITTEST,$(n))))

# The OSAL's timers over the scheduler, in virtual time: the backend and the allocator of the host run.
define SCHED_OSALTEST
test_osal_dsched_period_$(1): sched/test_osal_dsched_period.c sched/sim/sim.c $(KSRC)/osal_dsched.c \
        freertos_posix/osal_port_posix.c $(SCHED_SRC) $(SCHED_HDR) sched/sched_s2.h \
        sched/osal/duneos/osal_backend.h
	$$(CC) $$(CFLAGS) $(SCHED_CF) -DDSCHED_SIM_CORES=$(1) -Isched/osal -I$(KINC) $(SCHED_INC) \
	    sched/test_osal_dsched_period.c sched/sim/sim.c $(KSRC)/osal_dsched.c \
	    freertos_posix/osal_port_posix.c $(SCHED_SRC) -o $$@
endef
SCHED_OSAL_TESTS := $(foreach n,1 2 4,test_osal_dsched_period_$(n))
$(foreach n,1 2 4,$(eval $(call SCHED_OSALTEST,$(n))))

TESTS += $(SCHED_S2_TESTS) $(SCHED_CRIT_TESTS) $(SCHED_OSAL_TESTS)
all: $(SCHED_S2_TESTS) $(SCHED_CRIT_TESTS) $(SCHED_OSAL_TESTS)
