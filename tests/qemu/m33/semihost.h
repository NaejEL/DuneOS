#ifndef QEMU_M33_SEMIHOST_H
#define QEMU_M33_SEMIHOST_H

void sh_puts(const char *s);
void sh_exit(int rc) __attribute__((noreturn));

#endif
