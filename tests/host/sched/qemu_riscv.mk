# The port-contract suite, the OSAL conformance suite and the stack-overflow test on QEMU's riscv32 `virt` machine, one
# and two cores. Needs the pinned RISC-V GCC and QEMU; the runner exits 70 when a tool is missing. Not part of `test`.

RV_QEMU := $(ROOT)/tests/qemu/riscv

.PHONY: sched-qemu-riscv sched-qemu-riscv-mutants
sched-qemu-riscv:
	@for kind in contract conformance stackfault; do for cores in 1 2; do \
	  python3 $(RV_QEMU)/run_qemu.py $$kind $$cores || exit $$?; \
	done; done

sched-qemu-riscv-mutants:
	python3 $(RV_QEMU)/riscv_mutants.py
