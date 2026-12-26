#pragma once
/* Between the kernel image's own files (platform/pico_sdk/kernel). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KERNEL_BOOT_STACK 8192u

/* Bytes of the log to the USB console, dropped when nobody takes them. */
void usb_console_log(const char *text, size_t n);

/* Lets the USB controller answer the host for `ms`, from a task, before a reset. */
void usb_console_settle(unsigned ms);

/* The chip's own number, `n` bytes at most 8. */
void platform_chip_id(uint8_t *id, size_t n);

/* To the ROM's USB drive. */
void platform_reboot_to_drive(void) __attribute__((noreturn));
