/* What only ESP-IDF's build has: programs embedded in the kernel image, a record of its task watchdog. */
#include "duneos/twdt_report.h"
#include "duneos/vfs.h"

const duneos_blob_entry_t g_duneos_blobs[1];
const int                 g_duneos_blob_count = 0;

bool twdt_hook_take_boot_line(char *buf, size_t len)
{
    (void)buf;
    (void)len;
    return false;
}
