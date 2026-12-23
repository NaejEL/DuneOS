/*
 * sh_diag.h — how `sh` writes its own stderr. A host test supplies SH_RAW_WRITE
 * to count the writes; the shipped app writes to fd 2.
 */
#ifndef SH_DIAG_H
#define SH_DIAG_H

#include <string.h>
#include <unistd.h>

#include "../../shell_core/shell_errline.h"

#ifndef SH_RAW_WRITE
static inline void sh_raw_write_fd2(const char *data, int len)
{
    while (len > 0) {
        int n = (int)write(STDERR_FILENO, data, (size_t)len);
        if (n <= 0) break;
        data += n;
        len -= n;
    }
}
#define SH_RAW_WRITE sh_raw_write_fd2
#endif

static inline void sh_ewrite(const char *data, int len)
{
    SH_RAW_WRITE(data, len);
}

static inline void sh_out(const char *s)
{
    if (s && *s) sh_ewrite(s, (int)strlen(s));
}

static inline void sh_outln(const char *s)
{
    shell_errline(s, sh_ewrite);
}

#endif
