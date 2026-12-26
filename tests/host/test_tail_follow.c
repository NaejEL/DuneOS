/* What `tail -f` reads: new data once, and a file that was truncated from its new start. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../apps/system/bin/tail/tail_follow.h"
#include "tassert.h"

static void expect(int fd, const char *want)
{
    char buf[64];
    ssize_t n = tail_follow_read(fd, buf, sizeof(buf));
    CHECK_INT((int)n, (int)strlen(want));
    CHECK(n < 0 || memcmp(buf, want, (size_t)n) == 0);
}

int main(void)
{
    FILE *w = tmpfile();
    CHECK(w != NULL);
    char path[64];
    snprintf(path, sizeof(path), "/dev/fd/%d", fileno(w));
    FILE *rf = fopen(path, "r");
    CHECK(rf != NULL);
    int r = fileno(rf);

    expect(r, "");
    fputs("row1\nrow2\n", w);
    fflush(w);
    expect(r, "row1\nrow2\n");
    expect(r, "");
    fputs("row3\n", w);
    fflush(w);
    expect(r, "row3\n");
    CHECK_INT(ftruncate(fileno(w), 0), 0);
    rewind(w);
    fputs("new\n", w);
    fflush(w);
    expect(r, "new\n");
    expect(r, "");

    int p[2];
    CHECK_INT(pipe(p), 0);
    close(p[1]);
    expect(p[0], "");
    return t_report("test_tail_follow");
}
