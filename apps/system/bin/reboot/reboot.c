/*
 * reboot — restart the system.
 *
 *   reboot            warm restart (esp_restart)
 *   reboot download   reboot into the ROM serial-download mode (SPEC-usb-01),
 *                     so esptool flashes a native-USB board with no G0+RESET.
 *
 * duneos_reboot_download is a weak reference: it exists only on native-USB
 * boards (CONFIG_DUNEOS_DRV_USB_CDC). On a USB-Serial-JTAG board it resolves to
 * NULL — esptool's auto-reset already works there — so `download` degrades to a
 * warm restart with a note.
 */

#include <unistd.h>
#include <string.h>
#include <stdio.h>

#include <duneos/bin_args.h>
#include <duneos/usb_boot_mode.h>

#define USAGE "usage: reboot [download]"

extern void esp_restart(void);
extern void duneos_reboot_download(void) __attribute__((weak));

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("reboot", o.bad, USAGE); duneos_exit(1); }
    if (argc - o.argi > 1 || (argc > o.argi && strcmp(argv[o.argi], "download") != 0)) {
        duneos_bin_err("reboot", USAGE);
        duneos_exit(1);
    }

    if (argc > o.argi) {
        if (duneos_reboot_download) {
            duneos_reboot_download();   /* does not return */
            return;
        }
        duneos_bin_err("reboot", "download mode unavailable on this board");
    }

    esp_restart();
}
