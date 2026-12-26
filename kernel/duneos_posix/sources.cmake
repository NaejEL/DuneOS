# The POSIX and libc layer an SDK without its own gives the kernel (ADR 089): pthreads and semaphores over the
# OSAL, the clocks, the system calls PicoLibc makes, the heap. Paths are absolute from DUNEOS_ROOT.
set(DUNEOS_POSIX_SRCS
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/pthread.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/semaphore.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/clock.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/syscalls.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/console.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/osal_mem.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/multi_heap.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/list_heap.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/tlsf_quiet.c"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src/idf_only.c"
)
set(DUNEOS_POSIX_INCLUDE_DIRS
    "${DUNEOS_ROOT}/kernel/duneos_posix/include"
    "${DUNEOS_ROOT}/kernel/duneos_posix/src"
    "${DUNEOS_ROOT}/third_party/tlsf"
)
