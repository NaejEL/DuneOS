# The SDK-neutral source and include list of the loader (ADR 065). Included by the
# component file of each SDK (kernel/duneos_loader/CMakeLists.txt for ESP-IDF), which
# registers it. Nothing here names an SDK component or a build command.
#
# The includer provides DUNEOS_ROOT. This file sets DUNEOS_LOADER_SRCS,
# DUNEOS_LOADER_INCLUDE_DIRS and DUNEOS_LOADER_PRIV_INCLUDE_DIRS. Paths are relative to
# this directory or absolute from DUNEOS_ROOT.

# ADR 043: lib/elf/ is the shared pure ELF32 reader, owned by neither the
# kernel nor the SDK. It is compiled in place here the way third_party/cjson
# already is, and referenced by apps as $ROOT/lib/elf/elf_parse.c.
set(DUNEOS_LOADER_SRCS
    "src/loader.c"
    "src/manifest_depth.c"
    "src/load_imports.c"
    "src/exec_pool.c"
    "src/exec_write.c"
    "src/reloc_slot0.c"
    "src/exec_psram.c"
    "${DUNEOS_ROOT}/lib/elf/elf_parse.c"
    "${DUNEOS_ROOT}/third_party/cjson/cJSON.c"
)
set(DUNEOS_LOADER_INCLUDE_DIRS
    "include"
    "${DUNEOS_ROOT}/lib/elf/include"
)
set(DUNEOS_LOADER_PRIV_INCLUDE_DIRS
    "src"
    "${DUNEOS_ROOT}/third_party/cjson"
    # Header only here: the RISC-V relocation arithmetic is compiled by arch/riscv32/arch.cmake.
    "${DUNEOS_ROOT}/arch/riscv32/reloc"
)
