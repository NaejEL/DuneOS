# SPEC-SCHED-02 AC12: the Arm half of the scheduler port (arch/arm_cortex_m/sched) and the contract suite
# compile with -Werror, hard-float and soft-float, with clang (always) and the pinned Arm GCC (when fetched).
# Compile only: the programs run in QEMU (sched-qemu-m33).

ARMC_DIR   := $(ROOT)/arch/arm_cortex_m/sched
ARMC_SRC   := $(ARMC_DIR)/dsched_port_armv8m.c sched/contract/contract_core.c sched/contract/contract_suite.c \
              sched/contract/contract_regs.c
ARMC_INC   := -I$(ROOT)/lib/sched/include -I$(ARMC_DIR)/include -I$(ARMC_DIR) -Isched/arm_compile -Isched/contract
ARMC_WARN  := -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-common
ARM_GCC    ?= $(HOME)/.cache/duneos/tools/xpack-arm-none-eabi-gcc-15.2.1-1.1/bin/arm-none-eabi-gcc

.PHONY: sched-arm-compile
sched-arm-compile:
	@for f in $(ARMC_SRC); do \
	  clang --target=thumbv8m.main-none-eabihf -mcpu=cortex-m33 -mfloat-abi=hard $(ARMC_WARN) $(ARMC_INC) -c $$f -o /dev/null || exit 1; \
	  clang --target=thumbv8m.main-none-eabi -mcpu=cortex-m33+nofp -mfloat-abi=soft $(ARMC_WARN) $(ARMC_INC) -c $$f -o /dev/null || exit 1; \
	done
	@if [ -x $(ARM_GCC) ]; then for f in $(ARMC_SRC); do \
	  $(ARM_GCC) -mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16 $(ARMC_WARN) $(ARMC_INC) -c $$f -o /dev/null || exit 1; \
	  $(ARM_GCC) -mcpu=cortex-m33+nofp -mthumb -mfloat-abi=soft $(ARMC_WARN) $(ARMC_INC) -c $$f -o /dev/null || exit 1; \
	done; echo "sched-arm-compile: clang and arm-none-eabi-gcc, hard and soft float, ok"; \
	else echo "sched-arm-compile: clang, hard and soft float, ok (Arm GCC not fetched)"; fi
