# SPEC-SCHED-02 AC12: the RP2350 half of the port compiles with -Werror, with clang and the pinned Arm GCC: the files
# every instruction set shares (clock, timer, doorbell, core start, ticket lock) and the Arm glue, with the real chip
# header. The contract suite's own stand-in chip header is not used here.

RPC_ARM  := $(ROOT)/arch/arm_cortex_m/sched
RPC_CHIP := $(ROOT)/arch/rp2350/sched
RPC_SRC  := $(RPC_CHIP)/dsched_rp2350.c $(RPC_CHIP)/dsched_ticket_lock.c $(RPC_CHIP)/dsched_rp2350_arm.c \
            $(RPC_ARM)/dsched_port_armv8m.c
RPC_INC  := -I$(ROOT)/lib/sched/include -I$(RPC_ARM)/include -I$(RPC_ARM) -I$(RPC_CHIP)/include -I$(RPC_CHIP)
RPC_WARN := -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-common

.PHONY: sched-rp2350-compile
sched-rp2350-compile:
	@for f in $(RPC_SRC); do \
	  clang --target=thumbv8m.main-none-eabihf -mcpu=cortex-m33 -mfloat-abi=hard $(RPC_WARN) $(RPC_INC) -c $$f -o /dev/null || exit 1; \
	  clang --target=thumbv8m.main-none-eabi -mcpu=cortex-m33+nofp -mfloat-abi=soft $(RPC_WARN) $(RPC_INC) -c $$f -o /dev/null || exit 1; \
	done
	@if [ -x $(ARM_GCC) ]; then for f in $(RPC_SRC); do \
	  $(ARM_GCC) -mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16 $(RPC_WARN) $(RPC_INC) -c $$f -o /dev/null || exit 1; \
	  $(ARM_GCC) -mcpu=cortex-m33+nofp -mthumb -mfloat-abi=soft $(RPC_WARN) $(RPC_INC) -c $$f -o /dev/null || exit 1; \
	done; echo "sched-rp2350-compile: clang and arm-none-eabi-gcc, hard and soft float, ok"; \
	else echo "sched-rp2350-compile: clang, hard and soft float, ok (Arm GCC not fetched)"; fi
