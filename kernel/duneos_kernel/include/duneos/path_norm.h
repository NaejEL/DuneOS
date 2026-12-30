#pragma once

#include <stddef.h>
#include <string.h>

/* Takes `.`, `..` and repeated slashes out of an absolute path, in place, and the slash at its
 * end. No file system here has symbolic links, so the text alone says where `..` leads; a file
 * system could not, as it does not see past its own mount point. */
static inline void duneos_path_normalize(char *p)
{
    size_t r = 0, w = 0;
    if (p[0] != '/') return;
    while (p[r]) {
        while (p[r] == '/') r++;
        size_t n = 0;
        while (p[r + n] && p[r + n] != '/') n++;
        if (n == 0) break;
        if (n == 2 && p[r] == '.' && p[r + 1] == '.') {
            while (w > 0 && p[--w] != '/') continue;
        } else if (n != 1 || p[r] != '.') {
            p[w++] = '/';
            memmove(p + w, p + r, n);
            w += n;
        }
        r += n;
    }
    if (w == 0) p[w++] = '/';
    p[w] = '\0';
}
