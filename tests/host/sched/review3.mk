# SCHED-01: the third review: stop and delete from the other core with kernel cost, and the mutations no suite killed.

SCHED_R3_SUITES := review3
SCHED_R3_TESTS  := $(foreach s,$(SCHED_R3_SUITES),$(foreach n,1 2 4,test_dsched_$(s)_$(n)))
$(foreach s,$(SCHED_R3_SUITES),$(foreach n,1 2 4,$(eval $(call SCHED_SIMTEST,$(s),$(n)))))
TESTS += $(SCHED_R3_TESTS)
all: $(SCHED_R3_TESTS)

# The wider random schedules (fuzz7 of the third review): a short pass in `make test`, a long one by hand
# (`make sched-random SEEDS=5000`), a bounded one in CI.
SCHED_RANDOM_TESTS := $(foreach n,1 2 4,test_dsched_random_$(n))
define SCHED_RANDOM_RULE
test_dsched_random_$(1): sched/test_dsched_random.c sched/sim/sim.c $(SCHED_SRC) $(SCHED_HDR)
	$$(CC) $$(CFLAGS) $(SCHED_CF) -DSIM_MAX_TASKS=24u -DDSCHED_SIM_CORES=$(1) $(SCHED_INC) \
	    sched/test_dsched_random.c sched/sim/sim.c $(SCHED_SRC) -o $$@
endef
$(foreach n,1 2 4,$(eval $(call SCHED_RANDOM_RULE,$(n))))
TESTS += $(SCHED_RANDOM_TESTS)
all: $(SCHED_RANDOM_TESTS)

.PHONY: sched-random
sched-random: $(SCHED_RANDOM_TESTS)
	@for n in 1 2 4; do nice -n 19 ./test_dsched_random_$$n $(or $(SEEDS),5000) $(or $(FIRST),1) || exit 1; done
