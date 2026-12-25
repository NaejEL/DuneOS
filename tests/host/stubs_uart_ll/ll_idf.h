#pragma once

/* Host stand-in for arch/xtensa_esp32s3/hal/ll_idf.h: the same names, counting what the real
 * ones would do to the chip, so a test can say how many times a clock was taken or a pad was
 * routed. The interrupt line is the model's: see hal/uart_ll.h. */

#include <stdbool.h>
#include <stdint.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define BIT64(n) (1ULL << (n))
typedef void (*intr_handler_t)(void *);
typedef struct uart_intr_handle { intr_handler_t fn; void *arg; int source; } *intr_handle_t;
typedef int gpio_num_t_ll;

extern unsigned g_periph_atomic, g_clk_enable, g_clk_disable, g_gpio_route_out, g_gpio_release,
                g_iomux_out, g_iomux_in, g_matrix_in, g_reserve;
extern int g_atomic_depth;

#define LL_PERIPH_ATOMIC() \
    for (int _once = (g_periph_atomic++, g_atomic_depth++, 0); !_once; _once = 1, g_atomic_depth--)

static inline uint32_t ll_clk_src_hz(int src, bool exact) { (void)exact; return src == 1 ? 80000000u : src == 2 ? 40000000u : 0u; }
static inline bool ll_clk_src_enable(int src) { (void)src; g_clk_enable++; return true; }
static inline void ll_clk_src_disable(int src) { (void)src; g_clk_disable++; }
static inline void ll_gpio_route_out(int gpio, uint32_t sig) { (void)gpio; (void)sig; g_gpio_route_out++; }
static inline void ll_gpio_release(int gpio) { (void)gpio; g_gpio_release++; }

static inline esp_err_t gpio_iomux_output(int gpio, int func) { (void)gpio; (void)func; g_iomux_out++; return 0; }
static inline esp_err_t gpio_iomux_input(int gpio, int func, uint32_t sig) { (void)gpio; (void)func; (void)sig; g_iomux_in++; return 0; }
static inline esp_err_t gpio_matrix_input(int gpio, uint32_t sig, bool inv) { (void)gpio; (void)sig; (void)inv; g_matrix_in++; return 0; }
static inline uint64_t esp_gpio_reserve(uint64_t mask) { (void)mask; g_reserve++; return 0; }

extern bool g_intr_fail;
esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t handler, void *arg, intr_handle_t *ret);
esp_err_t ll_intr_free(intr_handle_t handle);
