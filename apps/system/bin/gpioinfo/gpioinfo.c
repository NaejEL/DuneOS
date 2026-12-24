/* gpioinfo — list GPIO lines, libgpiod v2's syntax. The logic is in gpiotools_impl.h. */

#define GPIOT_INFO
#include "../gpioget/gpiotools_sys.h"
#include "../gpioget/gpiotools_impl.h"

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[GPIOT_ARGV_MAX], *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, GPIOT_ARGV_MAX);
    gpiot_io_t io = GPIOT_IO("gpioinfo");
    int rc = gpioinfo_main(argc, argv, &io);
    if (rc) duneos_exit(rc);
}
