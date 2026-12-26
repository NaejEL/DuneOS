#pragma once
typedef int gpio_num_t;
typedef struct { int unused; } gpio_dev_t;
#define GPIO_IS_VALID_GPIO(n)        ((n) >= 0 && (n) < 49)
#define GPIO_IS_VALID_OUTPUT_GPIO(n) ((n) >= 0 && (n) < 49)
