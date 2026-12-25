/*
 * jtag_shell.c — DuneOS interactive shell over the USB-Serial-JTAG console.
 *
 * On the host: minicom -D /dev/ttyACM0 -b 115200
 *
 * the ESP-IDF entry (platform.c) installs the USB-Serial-JTAG driver and its VFS when the board's
 * console is usb_jtag; ESP-IDF registers it at /dev/usbserjtag. On a board that shares the
 * connector with TinyUSB (mode B) the kernel installs the driver and the console is the
 * secondary one, /dev/secondary. The shell
 * opens its own fd above 2 rather than using fd 0/1, because every command
 * closes the global fd 1 to bind /dev/shellpipe there.
 *
 * No SHELL_FLUSH_ON_START: reads block, so draining the RX buffer at start would hang until the
 * operator typed something. The shell claims the port as its terminal (ADR 087): the kernel
 * takes Ctrl-C from it, whoever reads, and stops the running command.
 */

#define SHELL_CONSOLE_BLOCKS
#define SHELL_TTY "/dev/usbserjtag"

#define SHELL_BANNER "DuneOS jtag_shell"
#include "../shell_core/shell_core.c"

void app_main(void)
{
    /* A board whose connector is shared with TinyUSB lists this shell beside usb_shell: it
     * has work only when the CDC port has nothing behind it (USB-Serial-JTAG mode). */
    int cdc = shell_open_above_stdio("/dev/ttyGS0", O_RDWR, 0);
    if (cdc >= 0) {
        close(cdc);
        duneos_exit(0);
        return;
    }

    int fd = shell_open_above_stdio("/dev/usbserjtag", O_RDWR, 0);
    if (fd < 0) {
        fd = shell_open_above_stdio("/dev/secondary", O_RDWR, 0);
        if (fd >= 0) setenv("TTY", "/dev/secondary", 1);
    }
    if (fd < 0) {
        duneos_exit(1);
        return;
    }
    shell_run(fd, fd);
    close(fd);
    duneos_exit(0);
}
