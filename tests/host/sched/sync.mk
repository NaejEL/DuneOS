# SCHED-01 S2: semaphores, queues, event groups, mutexes, timers and critical sections of the core under
# the simulator (AC6 to AC9), for 1, 2 and 4 virtual cores. Uses SCHED_SIMTEST of core.mk.

SCHED_S2_SUITES := sync mutex
SCHED_S2_TESTS  := $(foreach s,$(SCHED_S2_SUITES),$(foreach n,1 2 4,test_dsched_$(s)_$(n)))
$(foreach s,$(SCHED_S2_SUITES),$(foreach n,1 2 4,$(eval $(call SCHED_SIMTEST,$(s),$(n)))))
$(SCHED_S2_TESTS): sched/sched_s2.h

TESTS += $(SCHED_S2_TESTS)
all: $(SCHED_S2_TESTS)
