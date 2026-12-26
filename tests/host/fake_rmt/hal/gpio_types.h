#pragma once
#define GPIO_IS_VALID_GPIO(p)        ((p) >= 0 && (p) < 49)
#define GPIO_IS_VALID_OUTPUT_GPIO(p) GPIO_IS_VALID_GPIO(p)
