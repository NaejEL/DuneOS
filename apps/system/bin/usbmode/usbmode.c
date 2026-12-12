/*
 * usbmode — switch the USB personality the NEXT boot comes up in (SPEC-usb-01).
 *
 *   usbmode otg    next boot = TinyUSB OTG (CDC + MSC), the default
 *   usbmode jtag   next boot = USB-Serial-JTAG (esptool-friendly, no MSC)
 *
 * The choice is a one-shot: it is consumed on the next boot and a cold power
 * cycle always returns to OTG. An unknown or missing argument performs NO write
 * and prints usage.
 *
 * duneos_usb_set_boot_mode is a weak reference — present only on native-USB
 * boards (CONFIG_DUNEOS_DRV_USB_CDC). Elsewhere the switch is meaningless, so
 * it resolves to NULL and the command reports that.
 */

#include <unistd.h>
#include <stdio.h>

#include <duneos/bin_args.h>
#include <duneos/usb_boot_mode.h>

extern void duneos_usb_set_boot_mode(int mode) __attribute__((weak));

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    int mode;
    if (argc < 2 || !duneos_usbmode_parse_arg(argv[1], &mode)) {
        duneos_bin_err("usbmode", "usage: usbmode jtag|otg");
        return;   /* no write on a bad or missing argument */
    }

    if (!duneos_usb_set_boot_mode) {
        duneos_bin_err("usbmode", "not supported on this board");
        return;
    }

    duneos_usb_set_boot_mode(mode);   /* writes the flag and reboots */
}
