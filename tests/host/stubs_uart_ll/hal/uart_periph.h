#pragma once
#include <stdint.h>
#define SOC_UART_HP_NUM 3
typedef enum { SOC_UART_PERIPH_SIGNAL_TX = 0, SOC_UART_PERIPH_SIGNAL_RX = 1, SOC_UART_PERIPH_SIGNAL_MAX = 6 } soc_uart_periph_signal_t;
#define UART_PERIPH_SIGNAL(IDX, PIN) (uart_periph_signal[(IDX)].pins[(PIN)].signal)
typedef struct {
    int32_t default_gpio : 15;
    int32_t iomux_func   : 4;
    uint32_t input       : 1;
    uint32_t signal      : 12;
} uart_periph_sig_t;
typedef struct { const uart_periph_sig_t pins[SOC_UART_PERIPH_SIGNAL_MAX]; const int irq; } uart_signal_conn_t;
static const uart_signal_conn_t uart_periph_signal[SOC_UART_HP_NUM] = {
    { .pins = { [0] = { 43, 0, 0, 14 }, [1] = { 44, 0, 1, 14 } }, .irq = 27 },
    { .pins = { [0] = { 17, 0, 0, 17 }, [1] = { 18, 0, 1, 17 } }, .irq = 28 },
    { .pins = { [0] = { -1, -1, 0, 20 }, [1] = { -1, -1, 1, 20 } }, .irq = 29 },
};
