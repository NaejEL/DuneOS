/*
 * glob.c — shell wildcard matcher. See <duneos/glob.h>.
 */

#include "duneos/glob.h"

int duneos_globmatch(const char *p, const char *s)
{
    while (*p) {
        if (*p == '*') {
            p++;
            if (!*p) return 1;
            for (; *s; s++) if (duneos_globmatch(p, s)) return 1;
            return duneos_globmatch(p, s);
        } else if (*p == '?') {
            if (!*s) return 0;
            p++; s++;
        } else if (*p == '[') {
            const char *q = p + 1;
            int neg = (*q == '!' || *q == '^');
            if (neg) q++;
            int hit = 0;
            while (*q && *q != ']') {
                if (q[1] == '-' && q[2] && q[2] != ']') {
                    if ((unsigned char)*s >= (unsigned char)q[0] &&
                        (unsigned char)*s <= (unsigned char)q[2]) hit = 1;
                    q += 3;
                } else { if (*s == *q) hit = 1; q++; }
            }
            if (*q == ']') q++;
            if (!*s || hit == neg) return 0;
            p = q; s++;
        } else {
            if (*p != *s) return 0;
            p++; s++;
        }
    }
    return *s == '\0';
}
