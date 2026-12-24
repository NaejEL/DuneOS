/* i2ctransfer — send raw I2C messages as one combined transfer, as i2c-tools'. The logic is in
 * i2ctools.c. */

#include "../i2cget/i2ctools_sys.h"

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[I2CT_ARGV_MAX], *cwd;
    int fd = -1;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, I2CT_ARGV_MAX);
    i2ct_io_t io = { sys_open_bus, sys_xfer, sys_out, sys_err, &fd };
    int rc = i2ctransfer_main(argc, argv, &io);
    if (fd >= 0) close(fd);
    if (rc) duneos_exit(rc);
}
