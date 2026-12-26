# SPEC-SCHED-02 AC16: the scheduler core and the RP2350 files every instruction set shares (clock, timer, doorbell, core
# start, ticket lock) compile with the pinned RISC-V GCC for the Hazard3 cores (rv32imac_zicsr_zifencei), and linked
# together they leave unresolved only what a RISC-V port has to provide. The Hazard3 port is not written; this proves
# the common half has no Arm instruction and no Arm header in it.
#
# RISCV_GCC is fetched by `python3 tools/dbt/toolchain/neutral_fetch.py fetch riscv-none-elf-gcc`; exit 70 when it is not.

RISCV_BIN := $(HOME)/.cache/duneos/tools/xpack-riscv-none-elf-gcc-15.2.0-1/bin
RISCV_GCC ?= $(RISCV_BIN)/riscv-none-elf-gcc
RISCV_NM  ?= $(RISCV_BIN)/riscv-none-elf-nm
RISCV_OUT := $(if $(TMPDIR),$(TMPDIR),.)/riscv-check
RISCV_SRC := $(ROOT)/lib/sched/dsched.c $(ROOT)/lib/sched/dsched_timer.c $(ROOT)/lib/sched/dsched_class.c \
             $(ROOT)/lib/sched/dsched_sync.c $(ROOT)/lib/sched/dsched_service.c \
             $(ROOT)/arch/rp2350/sched/dsched_rp2350.c $(ROOT)/arch/rp2350/sched/dsched_ticket_lock.c
RISCV_OBJ := $(addprefix $(RISCV_OUT)/,$(notdir $(RISCV_SRC:.c=.o)))
RISCV_INC := -I$(ROOT)/lib/sched/include -I$(ROOT)/lib/sched -Isched/riscv_compile \
             -I$(ROOT)/arch/rp2350/sched/include -I$(ROOT)/arch/rp2350/sched
RISCV_FLAGS := -march=rv32imac_zicsr_zifencei -mabi=ilp32 -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-common
RISCV_ALLOWED := dsched_port_ctx_init dsched_port_switch_request dsched_port_idle_wait dsched_port_panic \
                 dsched_arch_irq_enable dsched_arch_send_event

.PHONY: sched-riscv-check
sched-riscv-check:
	@if [ ! -x $(RISCV_GCC) ]; then echo "sched-riscv-check: the RISC-V GCC is not fetched (neutral_fetch.py fetch riscv-none-elf-gcc)"; exit 70; fi
	@mkdir -p $(RISCV_OUT)
	@for f in $(RISCV_SRC); do \
	  $(RISCV_GCC) $(RISCV_FLAGS) $(RISCV_INC) -c $$f -o $(RISCV_OUT)/$$(basename $$f .c).o || exit 1; \
	done
	@$(RISCV_GCC) -march=rv32imac_zicsr_zifencei -mabi=ilp32 -nostdlib -Wl,-r $(RISCV_OBJ) -o $(RISCV_OUT)/all.o
	@un=$$($(RISCV_NM) -u $(RISCV_OUT)/all.o | awk '{print $$2}' | sort -u); \
	bad=""; for s in $$un; do case " $(RISCV_ALLOWED) " in *" $$s "*) ;; *) bad="$$bad $$s";; esac; done; \
	if [ -n "$$bad" ]; then echo "sched-riscv-check: unresolved beyond the port:$$bad"; exit 1; fi; \
	echo "sched-riscv-check: riscv-none-elf-gcc rv32imac_zicsr_zifencei, unresolved: $$un" | tr '\n' ' '; echo
