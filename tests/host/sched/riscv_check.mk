# The scheduler core, the RP2350 half and the Hazard3 port compile with clang and the pinned RISC-V GCC, and linked
# together they leave unresolved only what an image provides. Exit 70 when the GCC is not fetched
# (python3 tools/dbt/toolchain/_neutral_fetch.py fetch riscv-none-elf-gcc).

RISCV_BIN := $(HOME)/.cache/duneos/tools/xpack-riscv-none-elf-gcc-15.2.0-1/bin
RISCV_GCC ?= $(RISCV_BIN)/riscv-none-elf-gcc
RISCV_NM  ?= $(RISCV_BIN)/riscv-none-elf-nm
RISCV_OUT := $(if $(TMPDIR),$(TMPDIR),.)/riscv-check
RISCV_PORT := $(ROOT)/arch/riscv_hazard3/sched
RISCV_CHIP := $(ROOT)/arch/rp2350/sched
RISCV_SRC := $(addprefix $(ROOT)/lib/sched/,dsched.c dsched_timer.c dsched_class.c dsched_sync.c dsched_service.c) \
             $(addprefix $(RISCV_CHIP)/,dsched_rp2350.c dsched_ticket_lock.c) \
             $(addprefix $(RISCV_PORT)/,dsched_port_riscv.c dsched_rp2350_riscv.c dsched_trap_riscv.S)
RISCV_OBJ := $(addprefix $(RISCV_OUT)/,$(addsuffix .o,$(notdir $(RISCV_SRC))))
RISCV_INC := -I$(ROOT)/lib/sched/include -I$(ROOT)/lib/sched -I$(RISCV_PORT)/include -I$(RISCV_PORT) \
             -I$(RISCV_CHIP)/include -I$(RISCV_CHIP)
RISCV_ARCH := -march=rv32ima_zicsr_zifencei_zba_zbb_zbs_zbkb_zca_zcb_zcmp -mabi=ilp32
RISCV_CLANG_ARCH := --target=riscv32-none-elf -march=rv32imac_zicsr_zifencei_zba_zbb_zbs -mabi=ilp32
RISCV_FLAGS := -std=c17 -O2 -Wall -Wextra -Werror -ffreestanding -fno-common
RISCV_ALLOWED := dsched_riscv_fatal

.PHONY: sched-riscv-check
sched-riscv-check:
	@for f in $(RISCV_SRC); do \
	  clang $(RISCV_CLANG_ARCH) $(RISCV_FLAGS) $(RISCV_INC) -c $$f -o /dev/null || exit 1; \
	done
	@if [ ! -x $(RISCV_GCC) ]; then echo "sched-riscv-check: the RISC-V GCC is not fetched (_neutral_fetch.py fetch riscv-none-elf-gcc)"; exit 70; fi
	@mkdir -p $(RISCV_OUT)
	@for f in $(RISCV_SRC); do \
	  $(RISCV_GCC) $(RISCV_ARCH) $(RISCV_FLAGS) $(RISCV_INC) -c $$f -o $(RISCV_OUT)/$$(basename $$f).o || exit 1; \
	done
	@$(RISCV_GCC) $(RISCV_ARCH) -nostdlib -Wl,-r $(RISCV_OBJ) -o $(RISCV_OUT)/all.o
	@un=$$($(RISCV_NM) -u $(RISCV_OUT)/all.o | awk '{print $$2}' | sort -u); \
	bad=""; for s in $$un; do case " $(RISCV_ALLOWED) " in *" $$s "*) ;; *) bad="$$bad $$s";; esac; done; \
	if [ -n "$$bad" ]; then echo "sched-riscv-check: unresolved beyond the image's part:$$bad"; exit 1; fi; \
	echo "sched-riscv-check: clang and riscv-none-elf-gcc, ok"
