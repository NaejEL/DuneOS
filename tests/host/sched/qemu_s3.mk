# The bring-up checks, the port-contract suite and the OSAL conformance suite on Espressif's QEMU, two LX7 cores. Needs
# ESP-IDF and its qemu-xtensa; the runner exits 70 when one is missing. Not part of `test`.

S3_QEMU := $(ROOT)/tests/qemu/esp32s3

.PHONY: sched-qemu-s3 sched-qemu-s3-mutants
sched-qemu-s3:
	@for image in bringup contract; do python3 $(S3_QEMU)/run_qemu.py $$image || exit $$?; done
	@python3 $(S3_QEMU)/run_qemu.py clauses --tries 3

sched-qemu-s3-mutants:
	python3 $(S3_QEMU)/xtensa_mutants.py
