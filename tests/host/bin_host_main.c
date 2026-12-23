/* Host entry for the real /bin sources: the app's app_main() runs as a process,
 * its stdin and stdout the pipe ends the test hands it. */
#include <stdint.h>
#include <stdlib.h>

void bin_main(void);

int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb)
{
    (void)path; (void)total; (void)freeb;
    return -1;
}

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
