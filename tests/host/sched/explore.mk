# SCHED-01 S4: the explorer of interleavings (AC17-AC19). Uses the variables of core.mk.
#
#   make test            builds test_dsched_explore_{1,2,3} and runs `fast` (bounded)
#   make sched-explore   the long run of AC17: exhaustive where required on 2 cores, bounded on 3, plus random schedules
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
