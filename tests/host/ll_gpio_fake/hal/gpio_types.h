#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "soc/soc_caps.h"
typedef enum { GPIO_INTR_DISABLE = 0, GPIO_INTR_POSEDGE, GPIO_INTR_NEGEDGE, GPIO_INTR_ANYEDGE,
               GPIO_INTR_LOW_LEVEL, GPIO_INTR_HIGH_LEVEL, GPIO_INTR_MAX } gpio_int_type_t;
typedef int gpio_num_t;
#define GPIO_MODE_DEF_INPUT  1u
#define GPIO_MODE_DEF_OUTPUT 2u
#define GPIO_MODE_DEF_OD     4u
typedef enum { GPIO_MODE_DISABLE, GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, GPIO_MODE_INPUT_OUTPUT, GPIO_MODE_OUTPUT_OD = 6,
               GPIO_MODE_INPUT_OUTPUT_OD } gpio_mode_t;
typedef enum { GPIO_PULLUP_DISABLE, GPIO_PULLUP_ENABLE } gpio_pullup_t;
typedef enum { GPIO_PULLDOWN_DISABLE, GPIO_PULLDOWN_ENABLE } gpio_pulldown_t;
typedef enum { GPIO_PULLUP_ONLY, GPIO_PULLDOWN_ONLY, GPIO_PULLUP_PULLDOWN, GPIO_FLOATING } gpio_pull_mode_t;
typedef enum { GPIO_DRIVE_CAP_0, GPIO_DRIVE_CAP_3 = 3, GPIO_DRIVE_CAP_MAX } gpio_drive_cap_t;
#define GPIO_MATRIX_CONST_ONE_INPUT 0x38
#define GPIO_MATRIX_CONST_ZERO_INPUT 0x3C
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
