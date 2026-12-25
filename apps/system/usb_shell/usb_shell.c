/*
 * usb_shell.c — DuneOS interactive shell over USB CDC.
 *
 * On the host: minicom -D /dev/ttyACM0 -b 115200
 *         or:  screen /dev/ttyACM0 115200
 *
 * Opens /dev/ttyGS0 (drv_usb_cdc.c — TinyUSB CDC-ACM ring-buffer VFS).
 * Reads block with 100ms timeout; idle reprints prompt after ~5s.
 */

#define SHELL_BANNER "DuneOS usb_shell"
#define SHELL_FLUSH_ON_START
#include "../shell_core/shell_core.c"

#include <errno.h>

void app_main(void)
{
    int fd = shell_open_above_stdio("/dev/ttyGS0", O_RDWR, 0);
    if (fd < 0) {
        /* ENODEV: the board came up in USB-Serial-JTAG mode, where jtag_shell is the shell.
         * Staying put keeps `restart: always` from relaunching a shell that cannot open. */
        if (errno == ENODEV) {
            for (;;) usleep(1000000);
        }
        duneos_exit(1);
        return;
    }
    shell_run(fd, fd);
    close(fd);
    duneos_exit(0);
}
