/* Host entry for the real /bin sources: the app's app_main() runs as a process,
 * its stdin and stdout the pipe ends the test hands it. */
#include <stdlib.h>

void bin_main(void);

int duneos_vfs_list_mounts(char (*out)[32], int max)
{
    (void)out; (void)max;
    return 0;
}

void duneos_exit(int code)
{
    exit(code);
}

int main(void)
{
    bin_main();
    return EXIT_SUCCESS;
}
