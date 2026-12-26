# SPEC-SCHED-02 B1 (AC11, AC12): the port-contract suite of dsched_port.h on the PC port with 1 and 2 cores.
# The suite owns a stand-in for the scheduler core, so a failure is the port's. Self-contained: this file is read
# before posix.mk.

CONTRACT_POSIX := $(ROOT)/lib/sched/port/posix
CONTRACT_WRAPS := -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=free \
                  -Wl,--wrap=printf,--wrap=fprintf,--wrap=vprintf,--wrap=vfprintf,--wrap=puts,--wrap=putchar \
                  -Wl,--wrap=fputs,--wrap=fputc,--wrap=fwrite,--wrap=fflush

CONTRACT_DIR := sched/contract
CONTRACT_SRC := $(CONTRACT_DIR)/contract_suite.c $(CONTRACT_DIR)/contract_core.c $(CONTRACT_DIR)/contract_regs.c \
                $(CONTRACT_DIR)/contract_pc.c $(CONTRACT_POSIX)/dsched_port_posix.c $(CONTRACT_POSIX)/dsched_posix_guard.c
CONTRACT_HDR := $(CONTRACT_DIR)/contract.h $(wildcard $(ROOT)/lib/sched/include/duneos/*.h) \
                $(CONTRACT_POSIX)/dsched_posix.h $(CONTRACT_POSIX)/duneos/dsched_port_arch.h

define CONTRACT_PC_RULE
test_dsched_contract_$(1): $(CONTRACT_SRC) $(CONTRACT_HDR)
	$$(CC) $$(CFLAGS) -D_DEFAULT_SOURCE -DDSCHED_POSIX_CORES=$(1) -I$(CONTRACT_DIR) -I$(ROOT)/lib/sched/include \
	    -I$(CONTRACT_POSIX) $(CONTRACT_SRC) -pthread $(CONTRACT_WRAPS) -o $$@
endef
$(foreach n,1 2,$(eval $(call CONTRACT_PC_RULE,$(n))))

CONTRACT_TESTS := test_dsched_contract_1 test_dsched_contract_2
TESTS += $(CONTRACT_TESTS)
all: $(CONTRACT_TESTS)
