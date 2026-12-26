# SCHED-01: the faults of REVIEW-2 and their siblings, and the random-operation fuzz of the core, for 1, 2 and 4
# virtual cores. Uses SCHED_SIMTEST of core.mk.

SCHED_CORE2_SUITES := core2 core3 core4
SCHED_CORE2_TESTS  := $(foreach s,$(SCHED_CORE2_SUITES),$(foreach n,1 2 4,test_dsched_$(s)_$(n)))
$(foreach s,$(SCHED_CORE2_SUITES),$(foreach n,1 2 4,$(eval $(call SCHED_SIMTEST,$(s),$(n)))))
TESTS += $(SCHED_CORE2_TESTS)
all: $(SCHED_CORE2_TESTS)

# The random-operation fuzz: a short pass in `make test`, a long one by hand (`make sched-fuzz SEEDS=5000`). The
# simulator checks every block of its pool after each step, so the pool is made small.
SCHED_FUZZ_TESTS := $(foreach n,1 2 4,test_dsched_fuzz_$(n))
define SCHED_FUZZ_RULE
test_dsched_fuzz_$(1): sched/test_dsched_fuzz.c sched/sim/sim.c $(SCHED_SRC) $(SCHED_HDR)
	$$(CC) $$(CFLAGS) $(SCHED_CF) -DSIM_MAX_TASKS=24u -DDSCHED_SIM_CORES=$(1) $(SCHED_INC) \
	    sched/test_dsched_fuzz.c sched/sim/sim.c $(SCHED_SRC) -o $$@
endef
$(foreach n,1 2 4,$(eval $(call SCHED_FUZZ_RULE,$(n))))
TESTS += $(SCHED_FUZZ_TESTS)
all: $(SCHED_FUZZ_TESTS)

.PHONY: sched-fuzz
sched-fuzz: $(SCHED_FUZZ_TESTS)
	@for n in 1 2 4; do nice -n 19 ./test_dsched_fuzz_$$n $(or $(SEEDS),5000) $(or $(FIRST),1) || exit 1; done
