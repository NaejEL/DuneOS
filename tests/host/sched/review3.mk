# SCHED-01: the third review: stop and delete from the other core with kernel cost, and the mutations no suite killed.

SCHED_R3_SUITES := review3
SCHED_R3_TESTS  := $(foreach s,$(SCHED_R3_SUITES),$(foreach n,1 2 4,test_dsched_$(s)_$(n)))
$(foreach s,$(SCHED_R3_SUITES),$(foreach n,1 2 4,$(eval $(call SCHED_SIMTEST,$(s),$(n)))))
TESTS += $(SCHED_R3_TESTS)
all: $(SCHED_R3_TESTS)
