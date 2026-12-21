/* The follow step of tail: new data is returned once, a file that shrinks is read again from the top. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../../apps/system/bin/tail/tail_follow.h"
#include "tassert.h"

static void put(int fd, const char *s)
{
    CHECK_INT((int)write(fd, s, strlen(s)), (int)strlen(s));
}

static void test_follow_appends_then_restarts_after_a_truncation(void)
{
    char path[] = "/tmp/tail_follow_XXXXXX";
    int w = mkstemp(path);
    CHECK(w >= 0);
    int r = open(path, O_RDONLY);
    CHECK(r >= 0);
    off_t pos = 0;
    char buf[64];

    CHECK_INT((int)tail_follow_step(r, &pos, buf, sizeof(buf)), 0);
    put(w, "row1\nrow2\n");
    ssize_t n = tail_follow_step(r, &pos, buf, sizeof(buf));
    CHECK_INT((int)n, 10);
    CHECK(memcmp(buf, "row1\nrow2\n", 10) == 0);
    CHECK_INT((int)tail_follow_step(r, &pos, buf, sizeof(buf)), 0);

    put(w, "row3\n");
    n = tail_follow_step(r, &pos, buf, sizeof(buf));
    CHECK_INT((int)n, 5);
    CHECK(memcmp(buf, "row3\n", 5) == 0);

    CHECK_INT(ftruncate(w, 0), 0);
    CHECK_INT((int)lseek(w, 0, SEEK_SET), 0);
    put(w, "new\n");
    n = tail_follow_step(r, &pos, buf, sizeof(buf));
    CHECK_INT((int)n, 4);
    CHECK(memcmp(buf, "new\n", 4) == 0);
    CHECK_INT((int)pos, 4);
    CHECK_INT((int)tail_follow_step(r, &pos, buf, sizeof(buf)), 0);

    close(r);
    close(w);
    unlink(path);
}

int main(void)
{
    test_follow_appends_then_restarts_after_a_truncation();
    return t_report("test_tail_follow");
}
