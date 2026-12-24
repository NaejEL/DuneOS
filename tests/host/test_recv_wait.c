/*
 * kernel/duneos_kernel/src/recv_wait.c — the wait of duneos_recv, from the shipped
 * source, over a mailbox on a virtual clock.
 */

#include <errno.h>
#include <string.h>

#include "duneos/recv_wait.h"
#include "tassert.h"

#define QCAP 4

typedef struct {
    duneos_msg_t q[QCAP];
    int          n;
    uint32_t     now;
    uint32_t     stop_at;        /* UINT32_MAX: no stop */
    bool         stop_posted;
    bool         stop_pending;
    bool         deliver;        /* the stop ends the call (else a handler ignores it) */
    int          receives;
} fake_t;

static void fake_post(fake_t *f, const duneos_msg_t *m)
{
    if (f->n < QCAP) f->q[f->n++] = *m;
}

static void fake_stop(fake_t *f)
{
    f->stop_posted  = true;
    f->stop_pending = true;
    duneos_msg_t w;
    duneos_recv_wake_msg(&w);
    fake_post(f, &w);
}

static int fake_receive(void *ctx, duneos_msg_t *out, uint32_t timeout_ms)
{
    fake_t *f = ctx;
    f->receives++;
    if (f->n == 0) {
        uint32_t until = timeout_ms == DUNEOS_RECV_FOREVER ? UINT32_MAX : f->now + timeout_ms;
        if (!f->stop_posted && f->stop_at <= until) {
            f->now = f->stop_at;
            fake_stop(f);
        } else {
            f->now = until;
            return -1;
        }
    }
    *out = f->q[0];
    memmove(&f->q[0], &f->q[1], (size_t)(f->n - 1) * sizeof(f->q[0]));
    f->n--;
    return 0;
}

static bool fake_signal_point(void *ctx)
{
    fake_t *f = ctx;
    if (f->stop_pending && f->deliver) {
        f->stop_pending = false;
        return true;
    }
    return false;
}

static uint32_t fake_now(void *ctx)
{
    return ((fake_t *)ctx)->now;
}

static const duneos_recv_ops_t OPS = { fake_receive, fake_signal_point, fake_now };

static fake_t make(uint32_t stop_at)
{
    fake_t f;
    memset(&f, 0, sizeof(f));
    f.stop_at = stop_at;
    f.deliver = true;
    return f;
}

static duneos_msg_t real(const char *s)
{
    duneos_msg_t m;
    memset(&m, 0, sizeof(m));
    strcpy(m.data, s);
    m.len = strlen(s);
    return m;
}

static void test_a_stop_ends_an_idle_wait_at_once(void)
{
    fake_t f = make(30);
    duneos_msg_t out;
    int err = 0;
    CHECK_INT(duneos_recv_wait(&OPS, &f, &out, 5000, &err), -1);
    CHECK_INT(err, EINTR);
    CHECK(f.now < 100);
    CHECK_INT(f.receives, 1);
}

static void test_a_stop_with_a_full_mailbox_loses_no_message(void)
{
    fake_t f = make(UINT32_MAX);
    for (int i = 0; i < QCAP; i++) {
        duneos_msg_t m = real("job");
        fake_post(&f, &m);
    }
    f.stop_posted = true;
    duneos_msg_t out;
    int err = 0;
    CHECK_INT(duneos_recv_wait(&OPS, &f, &out, 5000, &err), 3);
    CHECK_STR(out.data, "job");
    CHECK_INT(err, 0);
    CHECK_INT(f.now, 0);
    CHECK_INT(f.n, QCAP - 1);

    f.stop_pending = true;
    CHECK_INT(duneos_recv_wait(&OPS, &f, &out, 5000, &err), -1);
    CHECK_INT(err, EINTR);
    CHECK(f.now < 100);
}

static void test_an_idle_wait_wakes_once(void)
{
    fake_t f = make(UINT32_MAX);
    duneos_msg_t out;
    int err = 7;
    CHECK_INT(duneos_recv_wait(&OPS, &f, &out, 5000, &err), -1);
    CHECK_INT(err, 0);
    CHECK_INT(f.receives, 1);
    CHECK_INT(f.now, 5000);
}

static void test_a_message_arriving_with_the_stop_is_not_corrupt(void)
{
    fake_t f = make(UINT32_MAX);
    duneos_msg_t m = real("hello");
    fake_post(&f, &m);
    fake_stop(&f);
    f.deliver = false;
    duneos_msg_t out;
    int err = 0;
    CHECK_INT(duneos_recv_wait(&OPS, &f, &out, 5000, &err), 5);
    CHECK_STR(out.data, "hello");
    CHECK_INT(err, 0);

    f.deliver = true;
    CHECK_INT(duneos_recv_wait(&OPS, &f, &out, 5000, &err), -1);
    CHECK_INT(err, EINTR);
}

static void test_a_stop_a_handler_ignores_does_not_end_the_wait(void)
{
    fake_t f = make(100);
    f.deliver = false;
    duneos_msg_t out;
    int err = 0;
    CHECK_INT(duneos_recv_wait(&OPS, &f, &out, 1000, &err), -1);
    CHECK_INT(err, 0);
    CHECK_INT(f.now, 1000);
    CHECK_INT(f.receives, 2);
}

int main(void)
{
    test_a_stop_ends_an_idle_wait_at_once();
    test_a_stop_with_a_full_mailbox_loses_no_message();
    test_an_idle_wait_wakes_once();
    test_a_message_arriving_with_the_stop_is_not_corrupt();
    test_a_stop_a_handler_ignores_does_not_end_the_wait();
    return t_report("recv_wait");
}
