#pragma once

/* Bench builds only (the kernel's CMakeLists.txt): called once, at the end of duneos_vfs_init(). */
void duneos_io_bench(void);
