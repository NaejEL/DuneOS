#pragma once
/* PicoLibc has no reentrancy record; the kernel's syscall layer only passes the pointer through. */
struct _reent;
