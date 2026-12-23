/*
 * reboot — restart the system.
 *
 *   reboot [-d N] [-f]   warm restart (esp_restart), after N seconds with -d
 *   reboot download      reboot into the ROM serial-download mode (SPEC-usb-01),
 *                        so esptool flashes a native-USB board with no G0+RESET.
 *
 * duneos_reboot_download is a weak reference: it exists only on native-USB
 * boards (CONFIG_DUNEOS_DRV_USB_CDC). On a USB-Serial-JTAG board it resolves to
 * NULL — esptool's auto-reset already works there — so `download` degrades to a
 * warm restart with a note. The arguments are parsed in reboot_cli.c, which the host
 * suite tests.
 */

#include <stdio.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/usb_boot_mode.h>

#include "reboot_cli.h"

extern int usleep(unsigned int useconds);
extern void esp_restart(void);
extern void duneos_reboot_download(void) __attribute__((weak));

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    if (argc == 0) {
        duneos_bin_err("reboot", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(REBOOT_EXIT_USAGE);
    }

    reboot_args_t a;
    const char *bad_arg;
    int bad = reboot_parse(argc, argv, &a, &bad_arg);
    if (bad == '-' || (bad == 'd' && bad_arg)) {
        char m[96];
        snprintf(m, sizeof m, bad == 'd' ? "invalid delay '%s'" : "unexpected operand '%s'", bad_arg);
        duneos_bin_err("reboot", m);
        duneos_bin_err("reboot", REBOOT_USAGE);
        duneos_exit(REBOOT_EXIT_USAGE);
    }
    if (bad) {
        duneos_bin_badopt("reboot", (char)bad, REBOOT_USAGE);
        duneos_exit(REBOOT_EXIT_USAGE);
    }

    for (int s = 0; s < a.delay_s; s++) usleep(1000000);

    if (a.download) {
        if (duneos_reboot_download) {
            duneos_reboot_download();   /* does not return */
            return;
        }
        duneos_bin_err("reboot", "download mode unavailable on this board");
    }

    esp_restart();
}
