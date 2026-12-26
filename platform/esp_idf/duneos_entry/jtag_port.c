/*
 * The USB Serial/JTAG port as bytes, for the terminal of a shell (ADR 087). The only call into
 * ESP-IDF's driver is a read that does not wait: the driver's file-system read blocks for ever
 * on a lock it holds, which a task deleted inside it would leave taken for the next shell.
 */

#include "duneos/platform.h"

#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if SOC_USB_SERIAL_JTAG_SUPPORTED
#include "driver/usb_serial_jtag.h"
#endif

int duneos_platform_jtag_take(void *buf, size_t n)
{
#if SOC_USB_SERIAL_JTAG_SUPPORTED
    if (!n || !usb_serial_jtag_is_driver_installed()) return 0;
    int got = usb_serial_jtag_read_bytes(buf, (uint32_t)n, 0);
    return got > 0 ? got : 0;
#else
    (void)buf; (void)n;
    return 0;
#endif
}
