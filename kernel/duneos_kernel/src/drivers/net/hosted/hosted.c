#include "hosted.h"

#include "duneos/klog.h"
#include "duneos/osal.h"

#include <errno.h>
#include <string.h>

static const char *TAG = "duneos/hosted";

#define OUT_FRAMES     8u
#define OUT_WAIT_MS    20u          /* what a sender waits for a free frame */
#define HELLO_MS       1500u
#define POLL_BUSY_MS   20u          /* looks without an interrupt while a reply or a frame is awaited, */
#define POLL_IDLE_MS   1000u        /* and when nothing is */
#define NO_CREDIT_MS   1u
#define OUT_BURST      4u
#define TIMEOUTS_MAX   2u           /* requests without an answer, in a row, before it is taken for dead */
#define CONTROL_TX_MAX (HOSTED_ENVELOPE + 1600u)    /* the longest request carries 1500 bytes of firmware */
#define STACK          4096u
#define STOP_PCT       80u
#define GO_PCT         60u

static struct {
    const hosted_port_t   *port;
    const hosted_client_t *client;
    hosted_link_t  link;
    hosted_hello_t hello;
    bool           said_hello;

    osal_sem_t   wake, answered, raised;
    osal_mutex_t lock;              /* the fields of `call`, `up`, `want_up` */
    osal_rmutex_t one_at_a_time;    /* held by whoever asks something */
    volatile bool up, updating;
    bool want_up;
    int  up_rc;

    struct {
        bool     waiting, answered;
        uint16_t id;
        uint32_t uid;
        int      rc;
        hosted_take_t take;
        void    *ctx;
        size_t   len, sent;         /* of control_tx */
    } call;
    unsigned timeouts;
    unsigned in_vain;               /* resets since the last answer to a request */
    uint32_t reset_at;

    uint8_t *rx;                    /* HOSTED_RX_BUF */
    uint8_t *control_frame;         /* one frame */
    uint8_t *control_tx;            /* CONTROL_TX_MAX */
    uint8_t *control_rx;            /* HOSTED_CONTROL_MAX */
    size_t   control_len;
    bool     control_spoilt;

    uint8_t *frames;                /* OUT_FRAMES of HOSTED_FRAME_MAX */
    uint16_t frame_len[OUT_FRAMES];
    osal_queue_t free_q, ready_q;   /* uint8_t: which frame */
    int      held_back;             /* taken from ready_q and not sent yet, -1 */
} s;

void hosted_wake(void)
{
    if (!osal_in_isr()) {
        (void)osal_sem_give(s.wake);
        return;
    }
    bool woken = false;
    (void)osal_sem_give_from_isr(s.wake, &woken);
    osal_yield_from_isr(woken);
}

/* ---- what comes in ---------------------------------------------------------------- */

static void on_message(const uint8_t *p, size_t n)
{
    const uint8_t *body;
    size_t         len;
    hosted_msg_t   m;
    if (hosted_envelope_open(p, n, &body, &len) != 0 || hosted_msg_open(body, len, &m) != 0) {
        klog_w(TAG, "a control message of %zu bytes makes no sense", n);
        return;
    }
    if (m.kind == HOSTED_EVENT) {
        s.client->event(&m);
        return;
    }
    osal_mutex_lock(s.lock);
    /* a late answer has another uid, and nobody who waits for it */
    if (s.call.waiting && m.uid == s.call.uid && (m.id == s.call.id || m.id == 0)) {
        s.call.answered = true;
        s.call.rc = hosted_reply_status(&m);
        if (s.call.rc == 0 && s.call.take) s.call.take(s.call.ctx, &m);
        s.call.waiting = false;
        (void)osal_sem_give(s.answered);
    }
    osal_mutex_unlock(s.lock);
}

static void on_control(const hosted_frame_t *f)
{
    if (s.control_len + f->len > HOSTED_CONTROL_MAX) s.control_spoilt = true;
    if (!s.control_spoilt) {
        memcpy(s.control_rx + s.control_len, f->data, f->len);
        s.control_len += f->len;
    }
    if (f->flags & HOSTED_MORE_FRAGMENTS) return;
    if (s.control_spoilt) klog_w(TAG, "a control message over %u bytes is dropped", HOSTED_CONTROL_MAX);
    else                  on_message(s.control_rx, s.control_len);
    s.control_len = 0;
    s.control_spoilt = false;
}

static void on_frame(void *ctx, const hosted_frame_t *f)
{
    (void)ctx;
    switch (f->ifc) {
    case HOSTED_IF_STA:
    case HOSTED_IF_AP:
        if (s.up) s.client->data(f->ifc, f->data, f->len);
        break;
    case HOSTED_IF_CONTROL:
        on_control(f);
        break;
    case HOSTED_IF_PRIVATE:
        if (f->kind == HOSTED_KIND_EVENT && hosted_hello_parse(f->data, f->len, &s.hello) == 0)
            s.said_hello = true;
        break;
    default:
        break;                      /* its BLE half talks to nobody here */
    }
}

/* ---- what goes out ----------------------------------------------------------------- */

/* The next fragment of the request under way. 1 sent; 0 when there is none, or the request was replaced
 * while the bus was busy; -errno. */
static int send_control(void)
{
    osal_mutex_lock(s.lock);
    uint32_t uid = s.call.uid;
    size_t len = s.call.len, sent = s.call.sent;
    osal_mutex_unlock(s.lock);
    if (sent == len) return 0;

    size_t         n = len - sent;
    hosted_frame_t f = { .ifc = HOSTED_IF_CONTROL };
    if (n > HOSTED_PAYLOAD_MAX) {
        n = HOSTED_PAYLOAD_MAX;
        f.flags = HOSTED_MORE_FRAGMENTS;
    }
    f.len = (uint16_t)n;
    hosted_frame_head(s.control_frame, &f);
    memcpy(s.control_frame + HOSTED_HEAD, s.control_tx + sent, n);
    int rc = hosted_link_write(&s.link, s.control_frame, HOSTED_HEAD + n);
    memset(s.control_frame, 0, HOSTED_HEAD + n);    /* it may have held a key */
    if (rc < 0) return rc;
    osal_mutex_lock(s.lock);
    /* a request that ran out of time may have made room for another while the bus was busy */
    int went = s.call.uid == uid;
    if (went) s.call.sent = sent + n;
    osal_mutex_unlock(s.lock);
    return went;
}

static int send_frame(void)
{
    uint8_t i;
    if (s.held_back < 0) {
        if (osal_queue_receive(s.ready_q, &i, 0) != 0) return 0;
        s.held_back = i;
    }
    i = (uint8_t)s.held_back;
    int rc = hosted_link_write(&s.link, s.frames + i * HOSTED_FRAME_MAX, s.frame_len[i]);
    if (rc < 0) return rc;
    s.held_back = -1;
    (void)osal_queue_send(s.free_q, &i, 0);
    return 1;
}

/* 1 something went, 0 nothing to send, -EAGAIN not now, -errno. */
static int send_some(void)
{
    int went = 0;
    for (unsigned i = 0; i < OUT_BURST; i++) {
        int rc = send_control();
        if (rc == 0) rc = send_frame();
        if (rc == -EAGAIN) return went ? 1 : rc;
        if (rc < 0) return rc;
        if (rc == 0) break;
        went = 1;
    }
    return went;
}

/* ---- up and down ------------------------------------------------------------------- */

static void drop_frames(void)
{
    uint8_t i;
    if (s.held_back >= 0) {
        i = (uint8_t)s.held_back;
        s.held_back = -1;
        (void)osal_queue_send(s.free_q, &i, 0);
    }
    while (osal_queue_receive(s.ready_q, &i, 0) == 0) (void)osal_queue_send(s.free_q, &i, 0);
}

static void fail_call_locked(int rc)
{
    s.call.len = s.call.sent = 0;
    if (!s.call.waiting) return;
    s.call.rc = rc;
    s.call.waiting = false;
    (void)osal_sem_give(s.answered);
}

static void go_down(int why)
{
    osal_mutex_lock(s.lock);
    bool was_up = s.up;
    s.up = s.updating = false;
    osal_mutex_unlock(s.lock);
    s.control_len = 0;
    s.control_spoilt = false;
    drop_frames();
    if (was_up) {
        if (why) klog_w(TAG, "companion lost: %d", why);        /* 0: a reset we asked for */
        s.client->down();
    }
    /* last: who waited may ask again at once, and its client must know by then */
    osal_mutex_lock(s.lock);
    fail_call_locked(-ENODEV);
    osal_mutex_unlock(s.lock);
}

static int greet(void)
{
    int rc = hosted_link_tell(&s.link, HOSTED_TELL_OPEN);
    uint32_t t0 = osal_uptime_ms();
    while (rc >= 0 && !s.said_hello) {
        if (osal_uptime_ms() - t0 > HELLO_MS) return -ETIMEDOUT;
        rc = hosted_link_read(&s.link, s.rx, on_frame, NULL);
        if (rc == 0) {
            s.port->arm(s.port->bus.ctx);
            (void)osal_sem_take(s.wake, POLL_BUSY_MS);
        }
    }
    if (rc < 0) return rc;
    if (s.hello.version >> 16 > 2) {
        klog_e(TAG, "companion firmware %u is not one we speak with", (unsigned)(s.hello.version >> 16));
        return -EPROTONOSUPPORT;
    }

    hosted_frame_t f = { .ifc = HOSTED_IF_PRIVATE, .kind = HOSTED_KIND_EVENT, .len = HOSTED_CONFIG_LEN };
    hosted_frame_head(s.control_frame, &f);
    (void)hosted_config(s.control_frame + HOSTED_HEAD, s.hello.chip, STOP_PCT, GO_PCT);
    s.link.rx_buffers = s.hello.rx_buffers;
    while ((rc = hosted_link_write(&s.link, s.control_frame, HOSTED_HEAD + HOSTED_CONFIG_LEN)) == -EAGAIN) {
        if (osal_uptime_ms() - t0 > HELLO_MS) return -ETIMEDOUT;
        osal_delay_ms(NO_CREDIT_MS);
    }
    return rc;
}

static void come_up(void)
{
    go_down(0);
    s.said_hello = false;
    int rc = s.port->reset(s.port->bus.ctx);
    hosted_link_begin(&s.link, &s.port->bus);
    if (rc == 0) rc = greet();
    osal_mutex_lock(s.lock);
    s.want_up  = false;
    s.up       = rc == 0;
    s.up_rc    = rc;
    s.timeouts = 0;
    osal_mutex_unlock(s.lock);
    (void)osal_sem_give(s.raised);
}

static void task(void *arg)
{
    (void)arg;
    for (;;) {
        osal_mutex_lock(s.lock);
        bool want_up = s.want_up, up = s.up, waiting = s.call.waiting, dead = s.timeouts >= TIMEOUTS_MAX;
        osal_mutex_unlock(s.lock);
        if (want_up) {
            come_up();
            continue;
        }
        if (!up) {
            (void)osal_sem_take(s.wake, OSAL_WAIT_FOREVER);
            continue;
        }
        int in  = dead ? -ETIMEDOUT : hosted_link_read(&s.link, s.rx, on_frame, NULL);
        int out = in < 0 ? 0 : send_some();
        if (in < 0 || (out < 0 && out != -EAGAIN)) {
            go_down(in < 0 ? in : out);
            continue;
        }
        if (in > 0 || out > 0) continue;
        s.port->arm(s.port->bus.ctx);
        (void)osal_sem_take(s.wake, out < 0 ? NO_CREDIT_MS : waiting ? POLL_BUSY_MS : POLL_IDLE_MS);
    }
}

/* ---- the calls ---------------------------------------------------------------------- */

/* Zeroed: a buffer that goes to the companion rounded up must not carry the kernel's memory. */
static uint8_t *dma_buf(size_t n)
{
    void *p = osal_mem_aligned_alloc(HOSTED_BUS_ALIGN, n, OSAL_MEM_DMA);
    if (p) memset(p, 0, n);
    return p;
}

/* The WiFi's setup and the companion's requests come from two tasks: one starts, the other waits for it. */
static osal_spinlock_t s_once = OSAL_SPINLOCK_INIT;

int hosted_start(const hosted_port_t *port, const hosted_client_t *client)
{
    enum { NEW, UNDER_WAY, DONE };
    static uint8_t state;
    for (uint32_t waited = 0;; waited++) {
        if (state == DONE) return 0;
        osal_critical_enter(&s_once);
        bool first = state == NEW;     /* new, or the start that was under way failed: this caller tries */
        if (first) state = UNDER_WAY;
        bool ready = state == DONE;
        osal_critical_exit(&s_once);
        if (first) break;
        if (ready) return 0;
        if (waited >= HOSTED_START_WAIT_MS) return -EAGAIN;
        osal_delay_ms(1);
    }

    s.port = port;
    s.client = client;
    s.held_back = -1;
    /* kept after a failure: the next try takes up where this one stopped */
    if (!s.wake)          s.wake = osal_sem_create_binary();
    if (!s.answered)      s.answered = osal_sem_create_binary();
    if (!s.raised)        s.raised = osal_sem_create_binary();
    if (!s.lock)          s.lock = osal_mutex_create();
    if (!s.one_at_a_time) s.one_at_a_time = osal_rmutex_create();
    if (!s.free_q)        s.free_q = osal_queue_create(OUT_FRAMES, 1);
    if (!s.ready_q)       s.ready_q = osal_queue_create(OUT_FRAMES, 1);
    if (!s.rx)            s.rx = dma_buf(HOSTED_RX_BUF);
    if (!s.control_frame) s.control_frame = dma_buf(HOSTED_FRAME_MAX);
    if (!s.frames)        s.frames = dma_buf(OUT_FRAMES * HOSTED_FRAME_MAX);
    if (!s.control_tx)    s.control_tx = osal_mem_alloc(CONTROL_TX_MAX, OSAL_MEM_EXTERNAL);
    if (!s.control_rx)    s.control_rx = osal_mem_alloc(HOSTED_CONTROL_MAX, OSAL_MEM_EXTERNAL);

    int rc = (!s.wake || !s.answered || !s.raised || !s.lock || !s.one_at_a_time || !s.free_q || !s.ready_q ||
              !s.rx || !s.control_frame || !s.frames || !s.control_tx || !s.control_rx)
                 ? -ENOMEM : 0;
    if (rc == 0) {
        const osal_task_config_t t = {
            .name = "hosted", .func = task, .stack_size = STACK,
            .priority = (uint8_t)(osal_max_priority() - 4u), .core_id = OSAL_CORE_ANY,
        };
        rc = osal_task_create(&t, NULL);
    }
    osal_critical_enter(&s_once);
    state = rc == 0 ? DONE : NEW;     /* after a failure the next try takes up where this one stopped */
    osal_critical_exit(&s_once);
    if (rc != 0) return rc;
    while (osal_queue_count(s.free_q) < OUT_FRAMES) {
        uint8_t i = (uint8_t)osal_queue_count(s.free_q);
        if (osal_queue_send(s.free_q, &i, 0) != 0) break;
    }
    return 0;
}

bool hosted_is_up(void)
{
    return s.up;
}

void hosted_hello(hosted_hello_t *out)
{
    *out = s.hello;
}

int hosted_update(bool on)
{
    if (!s.lock) return on ? -ENODEV : 0;
    osal_mutex_lock(s.lock);
    s.updating = on && s.up;
    osal_mutex_unlock(s.lock);
    return on && !s.updating ? -ENODEV : 0;
}

static bool writes_firmware(uint16_t call)
{
    return call == HOSTED_UPDATE_BEGIN || call == HOSTED_UPDATE_WRITE || call == HOSTED_UPDATE_END ||
           call == HOSTED_UPDATE_SWITCH;
}

static uint32_t backoff_ms(void)
{
    uint32_t ms = s.in_vain ? HOSTED_BACKOFF_MS : 0;
    for (unsigned i = 1; i < s.in_vain && ms < HOSTED_BACKOFF_MAX_MS; i++) ms *= 2;
    return ms < HOSTED_BACKOFF_MAX_MS ? ms : HOSTED_BACKOFF_MAX_MS;
}

/* What remains of `ms` since `t0`: 0 once it is spent. */
static uint32_t left_after(uint32_t t0, uint32_t ms)
{
    uint32_t spent = osal_uptime_ms() - t0;
    return spent < ms ? ms - spent : 0;
}

/* The caller holds one_at_a_time. */
static int raise_it(hosted_how_t how, uint32_t ms)
{
    if (s.up && how == HOSTED_IF_DOWN) return 0;
    if (s.updating) return -EBUSY;
    if (ms < HOSTED_RESET_MS + HELLO_MS) return -ETIMEDOUT;   /* it could not see a reset through */
    if (how == HOSTED_NOW) s.in_vain = 0;
    if (s.in_vain && osal_uptime_ms() - s.reset_at < backoff_ms()) return -EAGAIN;

    s.in_vain++;
    s.reset_at = osal_uptime_ms();
    (void)osal_sem_take(s.raised, 0);
    osal_mutex_lock(s.lock);
    s.want_up = true;
    osal_mutex_unlock(s.lock);
    hosted_wake();
    int rc = osal_sem_take(s.raised, ms) == 0 ? s.up_rc : -ETIMEDOUT;
    if (rc != 0)
        klog_w(TAG, "companion silent (%d): no other reset for %u s", rc, (unsigned)(backoff_ms() / 1000));
    return rc;
}

int hosted_up(hosted_how_t how)
{
    if (!s.one_at_a_time) return -ENODEV;
    uint32_t t0 = osal_uptime_ms();
    if (osal_rmutex_lock(s.one_at_a_time, HOSTED_UP_MS) != 0) return -ETIMEDOUT;
    uint32_t left = left_after(t0, HOSTED_UP_MS);   /* a caller's budget counts the link's turn too */
    int rc = left ? raise_it(how, left) : -ETIMEDOUT;
    osal_rmutex_unlock(s.one_at_a_time);
    return rc;
}

int hosted_call(const hosted_request_t *rq, hosted_take_t take, void *ctx, uint32_t timeout_ms)
{
    if (writes_firmware(rq->call) && !s.updating) return -EPERM;
    if (!s.up) return -ENODEV;
    uint32_t t0 = osal_uptime_ms();
    if (osal_rmutex_lock(s.one_at_a_time, timeout_ms) != 0) return -ETIMEDOUT;
    uint32_t left = left_after(t0, timeout_ms);
    if (!left) {
        osal_rmutex_unlock(s.one_at_a_time);
        return -ETIMEDOUT;
    }

    static uint32_t uid;
    if (++uid == 0) uid = 1;            /* 0 is what a message without one has */
    int    rc = -ENODEV;
    size_t n = hosted_request_encode(s.control_tx + HOSTED_ENVELOPE, CONTROL_TX_MAX - HOSTED_ENVELOPE, uid, rq);
    if (n == 0) {
        osal_rmutex_unlock(s.one_at_a_time);
        return -EINVAL;
    }
    hosted_envelope(s.control_tx, (uint16_t)n);
    (void)osal_sem_take(s.answered, 0);

    osal_mutex_lock(s.lock);
    bool up = s.up;
    if (up) {
        s.call.id = rq->call;
        s.call.uid = uid;
        s.call.take = take;
        s.call.ctx = ctx;
        s.call.len = HOSTED_ENVELOPE + n;
        s.call.sent = 0;
        s.call.answered = false;
        s.call.waiting = true;
    }
    osal_mutex_unlock(s.lock);
    if (up) {
        hosted_wake();
        (void)osal_sem_take(s.answered, left);
        osal_mutex_lock(s.lock);
        if (s.call.waiting) {
            s.call.waiting = false;
            s.call.rc = -ETIMEDOUT;
            /* half a request in the companion would spoil the next one */
            s.timeouts = s.call.sent == s.call.len ? s.timeouts + 1 : TIMEOUTS_MAX;
        } else {
            s.timeouts = 0;
        }
        rc = s.call.rc;
        bool answered = s.call.answered;
        osal_mutex_unlock(s.lock);
        if (rc == -ETIMEDOUT) {
            klog_w(TAG, "request %u without an answer", (unsigned)rq->call);
            hosted_wake();
        } else if (answered) {
            s.in_vain = 0;
        }
    }
    memset(s.control_tx, 0, CONTROL_TX_MAX);        /* the same */
    osal_rmutex_unlock(s.one_at_a_time);
    return rc;
}

int hosted_tx(uint8_t ifc, const void *frame, size_t len)
{
    if (!frame || len == 0 || len > HOSTED_PAYLOAD_MAX) return -EINVAL;
    if (!s.up) return -ENETDOWN;
    uint8_t i;
    if (osal_queue_receive(s.free_q, &i, OUT_WAIT_MS) != 0) return -ENOBUFS;
    uint8_t *b = s.frames + i * HOSTED_FRAME_MAX;
    hosted_frame_head(b, &(hosted_frame_t){ .ifc = ifc, .len = (uint16_t)len });
    memcpy(b + HOSTED_HEAD, frame, len);
    s.frame_len[i] = (uint16_t)(HOSTED_HEAD + len);
    (void)osal_queue_send(s.ready_q, &i, 0);
    hosted_wake();
    return 0;
}
