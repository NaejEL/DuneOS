/* libdune — strtok (POSIX-02): the scan position lives in the app's own .bss. */

#include <string.h>

char *strtok(char *s, const char *delim)
{
    static char *save;
    return strtok_r(s, delim, &save);
}
