# SPEC-SCHED-02 AC13/AC14: the port-contract suite and the unchanged OSAL conformance suite on QEMU's Cortex-M33
# machines, one core with the FPU (an505) and two cores (an521). Needs the pinned Arm GCC and QEMU fetched by dbt;
# the runner exits 70 when a tool is missing. Not part of `test`: the packages are fetched on demand, and QEMU's
# figures are never times.
#
# sched-qemu-m33-stackfault runs a task off the end of its stack on each core and asserts it is stopped and never
# resumed. It fails until the core has its dsched_stack_fault() entry (SPEC-SCHED-02, REVIEW-3), so it is not in
# sched-qemu-m33.

M33_RUN := python3 $(ROOT)/tests/qemu/m33/run_qemu.py

# The whole kernel, its loader and its shell on the same two machines (needs littlefs-python).
.PHONY: kernel-qemu-m33
kernel-qemu-m33:
	PYTHONPATH=$(ROOT)/tools python3 $(ROOT)/tests/qemu/m33/run_kernel.py an505
	PYTHONPATH=$(ROOT)/tools python3 $(ROOT)/tests/qemu/m33/run_kernel.py an521

.PHONY: sched-qemu-m33 sched-qemu-m33-stackfault
sched-qemu-m33:
	$(M33_RUN) contract an505
	$(M33_RUN) contract an521
	$(M33_RUN) conformance an505
	$(M33_RUN) conformance an521

sched-qemu-m33-stackfault:
	$(M33_RUN) stackfault an505
	$(M33_RUN) stackfault an521
