#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "soc/soc_caps.h"
typedef enum { GPIO_INTR_DISABLE = 0, GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE, GPIO_INTR_ANYEDGE,
               GPIO_INTR_LOW_LEVEL, GPIO_INTR_HIGH_LEVEL } gpio_int_type_t;
#define GPIO_NUM_MAX SOC_GPIO_PIN_COUNT
#define GPIO_PIN_COUNT SOC_GPIO_PIN_COUNT
#if defined(FAKE_ESP32)
#define PIN_FUNC_GPIO 2
#define GPIO_IS_VALID_GPIO(g) ((g) >= 0 && (g) < 40 && (g) != 24 && ((g) < 28 || (g) > 31))
#define GPIO_IS_VALID_OUTPUT_GPIO(g) (GPIO_IS_VALID_GPIO(g) && (g) < 34)
#elif defined(FAKE_ESP32S3)
#define PIN_FUNC_GPIO 1
#define GPIO_IS_VALID_GPIO(g) ((g) >= 0 && (g) < 49 && ((g) < 22 || (g) > 25))
#define GPIO_IS_VALID_OUTPUT_GPIO(g) GPIO_IS_VALID_GPIO(g)
#else
#define PIN_FUNC_GPIO 1
#define GPIO_IS_VALID_GPIO(g) ((g) >= 0 && (g) < 55)
#define GPIO_IS_VALID_OUTPUT_GPIO(g) GPIO_IS_VALID_GPIO(g)
#endif
