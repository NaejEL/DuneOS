# SCHED-01 S4: the explorer of interleavings (AC17-AC19). Uses the variables of core.mk.
#
#   make test            builds test_dsched_explore_{1,2,3} and runs `fast` (bounded)
#   make sched-explore   the long run of AC17: every schedule up to 2 preemptions on 2 cores where required, at most 2 on 3, plus random schedules
#   make sched-guard     AC19: the same scenarios under the page guard, which reports an access without the lock

EXPLORE_DIR   := sched/explore
EXPLORE_SRC   := $(EXPLORE_DIR)/explore.c $(EXPLORE_DIR)/scenarios.c $(EXPLORE_DIR)/test_dsched_explore.c sched/sim/sim.c
EXPLORE_HDR   := $(EXPLORE_DIR)/explore.h $(SCHED_HDR)
EXPLORE_CORES := 1 2 3
EXPLORE_CF    := -fdata-sections -DSIM_MAX_TASKS=24u

define EXPLORE_RULE
test_dsched_explore_$(1): $(EXPLORE_SRC) $(SCHED_SRC) $(EXPLORE_HDR)
	$$(CC) $$(CFLAGS) $(SCHED_CF) $(EXPLORE_CF) -DDSCHED_SIM_CORES=$(1) $(SCHED_INC) -I$(EXPLORE_DIR) \
	    $(EXPLORE_SRC) $(SCHED_SRC) -o $$@

test_dsched_guard_$(1): $(EXPLORE_SRC) $(EXPLORE_DIR)/explore_guard.c $(SCHED_SRC) $(EXPLORE_HDR) $(EXPLORE_DIR)/guard.ld
	$$(CC) $$(CFLAGS) $(SCHED_CF) $(EXPLORE_CF) -DEX_GUARD -DDSCHED_SIM_CORES=$(1) $(SCHED_INC) -I$(EXPLORE_DIR) \
	    $(EXPLORE_SRC) $(EXPLORE_DIR)/explore_guard.c $(SCHED_SRC) -no-pie -Wl,-T,$(EXPLORE_DIR)/guard.ld -o $$@
endef
$(foreach n,$(EXPLORE_CORES),$(eval $(call EXPLORE_RULE,$(n))))

SCHED_EXPLORE_BINS := $(foreach n,$(EXPLORE_CORES),test_dsched_explore_$(n))
TESTS += $(SCHED_EXPLORE_BINS)
all: $(SCHED_EXPLORE_BINS)

# The long runs. `full` runs the scenarios AC17 names on 2 cores to completion up to 2 preemptions (then 3 within 30 minutes);
# on 3 cores every scenario runs with at most 2 preemptions, then 100000 random schedules each.
.PHONY: sched-explore sched-explore-fast sched-guard sched-mutants sched-fuzz
# What CI runs: the bounded pass on 2 and 3 cores, a few minutes. The long pass and the mutants run on demand.
sched-explore-fast: test_dsched_explore_2 test_dsched_explore_3
	./test_dsched_explore_2 fast
	./test_dsched_explore_3 fast

sched-explore: test_dsched_explore_2 test_dsched_explore_3
	./test_dsched_explore_2 full
	./test_dsched_explore_3 full
	./test_dsched_explore_2 random 100000
	./test_dsched_explore_3 random 100000

sched-guard: test_dsched_guard_1 test_dsched_guard_2 test_dsched_guard_3
	./test_dsched_guard_1 fast
	./test_dsched_guard_2 fast
	./test_dsched_guard_3 fast

# Thousands of seeds on 1, 2 and 4 cores, on demand: make -C tests/host sched-fuzz SEEDS=5000
SEEDS ?= 2000
sched-fuzz: test_dsched_fuzz_1 test_dsched_fuzz_2 test_dsched_fuzz_4
	./test_dsched_fuzz_1 $(SEEDS)
	./test_dsched_fuzz_2 $(SEEDS)
	./test_dsched_fuzz_4 $(SEEDS)

sched-mutants:
	python3 sched/mutants/mutants.py --jobs 4
