# SCHED-01 S4 (AC21-AC23): the size and locked-section figures, written to project/sched-figures.md.
# Needs the ESP-IDF toolchains (xtensa-esp32s3-elf-gcc, riscv32-esp-elf-gcc) and clang with the llvm binutils;
# a missing one stops the run and names it.
.PHONY: sched-figures
sched-figures:
	python3 sched/figures/figures.py
