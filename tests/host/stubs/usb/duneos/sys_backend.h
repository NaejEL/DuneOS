#pragma once
#include <stddef.h>
void duneos_sys_log_sink(void (*console)(const char *text, size_t n));
