#include "bare_cpu.h"
#include "bare.h"
#include "board_config.h"
#include "bare_cmd.h"
#include "bare_internal.h"
#include "bare_log.h"
#include "rp2350_hal.h"
#include "tusb.h"


static bare_log_reader_t usb_reader;
static bare_log_reader_t uart_reader;
static bare_cmd_state_t usb_cmd;
static bare_cmd_state_t uart_cmd;
static int usb_was_connected;
static volatile unsigned commands_served;
static char uart_pending[64];
static size_t uart_pending_len;
static size_t uart_pending_pos;

void bare_console_init(void)
{
    rp2350_uart0_init(bare_clock_peri_hz(), DUNEOS_UART0_BAUD, DUNEOS_UART0_TX_PIN, DUNEOS_UART0_RX_PIN);
    bare_usb_init();
}

static bare_cmd_t count(bare_cmd_t cmd)
{
    if (cmd != BARE_CMD_NONE)
        commands_served++;
    return cmd;
}

unsigned bare_console_command_count(void)
{
    return commands_served;
}

static void run(bare_cmd_t cmd)
{
    switch (cmd) {
    case BARE_CMD_LOG:
        bare_log_rewind(&usb_reader);
        bare_log_rewind(&uart_reader);
        uart_pending_len = uart_pending_pos = 0;
        break;
    case BARE_CMD_BOOTSEL:
        bare_print("going to the USB drive\r\n");
        bare_reboot_to_drive();
    case BARE_CMD_FAULT_BAD_ADDRESS:
        bare_print("fault: bad address\r\n");
        bare_console_flush(100);
        bare_arch_inject_fault(0);
        break;
    case BARE_CMD_FAULT_ILLEGAL:
        bare_print("fault: illegal instruction\r\n");
        bare_console_flush(100);
        bare_arch_inject_fault(1);
        break;
    case BARE_CMD_FAULT_HANG:
        bare_print("fault: endless loop, interrupts masked\r\n");
        bare_console_flush(100);
        bare_arch_inject_fault(2);
        break;
    case BARE_CMD_FAULT_IRQSTACK:
        if (!bare_arch_irqstack_limited()) {
            bare_print("fault irqstack: this image sets no limit on the interrupt stack, so there is none to overflow: "
                       "nothing done (use an image of the scheduler suites)\r\n");
            break;
        }
        bare_print("fault: an interrupt that overflows its stack\r\n");
        bare_console_flush(100);
        bare_arch_inject_fault(3);
        break;
    case BARE_CMD_HELP:
        bare_print(bare_cmd_help());
        break;
    case BARE_CMD_UNKNOWN:
        bare_print("unknown command\r\n");
        bare_print(bare_cmd_help());
        break;
    case BARE_CMD_NONE:
        break;
    }
}

static void drain_usb(void)
{
    int connected = tud_cdc_connected();
    if (connected && !usb_was_connected)
        bare_log_rewind(&usb_reader);
    usb_was_connected = connected;
    if (!connected)
        return;
    char buf[64];
    uint32_t lost;
    uint32_t room = tud_cdc_write_available();
    if (room == 0)
        return;
    size_t n = bare_log_read(&usb_reader, buf, room < sizeof buf ? room : sizeof buf, &lost);
    if (n)
        tud_cdc_write(buf, (uint32_t)n);
    tud_cdc_write_flush();
}

static void drain_uart(void)
{
    for (;;) {
        if (uart_pending_pos == uart_pending_len) {
            uart_pending_pos = 0;
            uint32_t lost;
            uart_pending_len = bare_log_read(&uart_reader, uart_pending, sizeof uart_pending, &lost);
            if (uart_pending_len == 0)
                return;
        }
        if (!rp2350_uart0_try_put((uint8_t)uart_pending[uart_pending_pos]))
            return;
        uart_pending_pos++;
    }
}

void bare_console_poll(void)
{
    tud_int_handler(0);
    tud_task();
    while (tud_cdc_available()) {
        char c;
        if (tud_cdc_read(&c, 1) == 1)
            run(count(bare_cmd_feed(&usb_cmd, c)));
    }
    int c;
    while ((c = rp2350_uart0_try_get()) >= 0)
        run(count(bare_cmd_feed(&uart_cmd, (char)c)));
    drain_usb();
    drain_uart();
}

void bare_console_flush(unsigned ms)
{
    uint64_t end = rp2350_time_us() + (uint64_t)ms * 1000u;
    while (rp2350_time_us() < end)
        bare_console_poll();
}

void bare_usb_poll(void)
{
    bare_console_poll();
    bare_watchdog_service();
}
