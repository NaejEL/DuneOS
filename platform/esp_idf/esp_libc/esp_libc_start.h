#pragma once

/* In this order, on core 0, before any other task. The first needs only .data and .bss, the second a counting
 * esp_timer and a calibrated slow clock, the third the console in the file system and no file opened before it. */
void esp_libc_init(void);
void esp_libc_time_init(void);
void esp_libc_init_global_stdio(const char *device);
