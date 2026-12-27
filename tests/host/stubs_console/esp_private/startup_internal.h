#pragma once
#define ESP_OK 0
#define BIT(n) (1u << (n))
#define ESP_SYSTEM_INIT_FN(f, ...) int f(void); int f(void)
