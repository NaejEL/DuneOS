/*
 * jtag_shell.c — DuneOS interactive shell over the USB-Serial-JTAG console.
 *
 * On the host: minicom -D /dev/ttyACM0 -b 115200
 *
 * main.c installs the USB-Serial-JTAG driver and its VFS when the board's
 * console is usb_jtag; ESP-IDF registers it at /dev/usbserjtag. The shell
 * opens its own fd rather than using fd 0/1, because every captured run
 * rebinds the global fd 1 to the capture sink and never restores it.
 *
 * No SHELL_FLUSH_ON_START: reads block on the driver, so draining the RX
 * buffer at start would hang until the operator typed something.
 */

#define SHELL_BANNER "DuneOS jtag_shell"
#include "../shell_core/shell_core.c"

#define JTAG_CONSOLE_PATH "/dev/usbserjtag"

/*
 * A captured run leaves fd 1 closed, so after a restart (`exit`, crash) open()
 * hands back fd 1 — and the next captured run closes it as "stdout", taking
 * the console with it. Park any fd <= STDERR_FILENO until one lands above.
 */
static int open_console(void)
{
    int parked[STDERR_FILENO + 1];
    int n = 0;
    int fd = open(JTAG_CONSOLE_PATH, O_RDWR);
    while (fd >= 0 && fd <= STDERR_FILENO && n <= STDERR_FILENO) {
        parked[n++] = fd;
        fd = open(JTAG_CONSOLE_PATH, O_RDWR);
    }
    while (n > 0) {
        close(parked[--n]);
    }
    return fd;
}

void app_main(void)
{
    int fd = open_console();
    if (fd < 0) {
        duneos_exit(1);
        return;
    }
    shell_run(fd, fd);
    close(fd);
    duneos_exit(0);
}
