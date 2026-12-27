/*
 * The link to the WiFi companion (drivers/net/hosted/hosted_link.c), the shipped source, over a simulated
 * one (c6_sim.h): its counters where they wrap, its flow control, and what goes wrong.
 */
#include "c6_sim.h"
#include "tassert.h"

static hosted_link_t l;
static uint8_t       rx[HOSTED_RX_BUF] __attribute__((aligned(HOSTED_BUS_ALIGN)));

static unsigned s_frames;
static size_t   s_bytes;
static bool     s_wrong;

/* Every frame carries its own number: the first byte, and the rest filled with it. */
static void on_frame(void *ctx, const hosted_frame_t *f)
{
    (void)ctx;
    uint8_t want = (uint8_t)s_frames++;
    for (size_t i = 0; i < f->len; i++) if (f->data[i] != want) s_wrong = true;
    s_bytes += f->len;
}

static unsigned s_sent;
static void sends(size_t n)
{
    uint8_t b[HOSTED_PAYLOAD_MAX];
    memset(b, (uint8_t)s_sent++, sizeof b);
    c6_send(HOSTED_IF_STA, 0, 0, b, n);
}

static void begin(void)
{
    c6_reset();
    memset(&c6.fault, 0, sizeof c6.fault);
    hosted_link_begin(&l, &c6_bus);
    l.rx_buffers = SIM_BUFFERS;
    s_frames = s_sent = 0;
    s_bytes = 0;
    s_wrong = false;
}

static int drain(void)
{
    int rc;
    while ((rc = hosted_link_read(&l, rx, on_frame, NULL)) > 0) {}
    return rc;
}

static void test_receive(void)
{
    begin();
    CHECK_INT(drain(), 0);
    sends(60);
    CHECK_INT(hosted_link_read(&l, rx, on_frame, NULL), 1);
    CHECK_INT(s_frames, 1);
    CHECK_INT(c6.raised, 0);                       /* acknowledged */
    CHECK_INT(hosted_link_read(&l, rx, on_frame, NULL), 0);

    /* a full queue in one read, longer than the buffer: frames cut by every chunk */
    for (int i = 0; i < 20; i++) sends(HOSTED_PAYLOAD_MAX - (size_t)i * 7);
    CHECK_INT(drain(), 0);
    CHECK_INT(s_frames, 21);
    CHECK(!s_wrong);

    /* every place a chunk can cut a head or a payload */
    for (size_t n = 1; n < 80; n++) {
        begin();
        for (size_t left = HOSTED_READ_CHUNK - n; left;) {
            size_t k = left > 1000 ? 900 : left - HOSTED_HEAD;
            sends(k);
            left -= k + HOSTED_HEAD;
        }
        sends(200);
        sends(1);
        CHECK_INT(drain(), 0);
        CHECK_INT(s_frames, s_sent);
        CHECK(!s_wrong);
    }
}

/* 2^20 bytes and 2^12 buffers: a few minutes of traffic. */
static void test_counters_that_wrap(void)
{
    begin();
    size_t want = 0;
    for (int i = 0; i < 2500; i++) {
        size_t n = 1 + (size_t)(i * 37) % HOSTED_PAYLOAD_MAX;
        sends(n);
        want += n;
        if (i % 5 == 0) CHECK_INT(drain(), 0);
    }
    CHECK_INT(drain(), 0);
    CHECK(want > SIM_FIFO);
    CHECK_INT(s_bytes, want);
    CHECK(!s_wrong);

    uint8_t frame[HOSTED_FRAME_MAX] = { 0 };
    hosted_frame_head(frame, &(hosted_frame_t){ .ifc = HOSTED_IF_STA, .len = 100 });
    for (int i = 0; i < 9000; i++) CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 100), 0);
    CHECK_INT(c6.written, 9000);
    CHECK_INT(l.tx_buffers, 9000 % 4096);
}

static void test_credits(void)
{
    begin();
    c6.written = 0;
    c6.fault.hoard = true;
    uint8_t frame[HOSTED_FRAME_MAX] = { 0 };
    hosted_frame_head(frame, &(hosted_frame_t){ .ifc = HOSTED_IF_CONTROL, .len = 1 });
    for (unsigned i = 0; i < SIM_BUFFERS; i++) CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), 0);
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), -EAGAIN);
    CHECK_INT(c6.written, SIM_BUFFERS);             /* never one it has no room for */
    c6_give_back(2);
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), 0);
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), 0);
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), -EAGAIN);
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_FRAME_MAX + 1), -EINVAL);
}

static void test_flow_control(void)
{
    begin();
    uint8_t wifi[HOSTED_FRAME_MAX] = { 0 }, control[HOSTED_FRAME_MAX] = { 0 };
    hosted_frame_head(wifi, &(hosted_frame_t){ .ifc = HOSTED_IF_AP, .len = 1 });
    hosted_frame_head(control, &(hosted_frame_t){ .ifc = HOSTED_IF_CONTROL, .len = 1 });
    c6_raise(C6_STOP);
    CHECK_INT(drain(), 0);
    CHECK_INT(hosted_link_write(&l, wifi, HOSTED_HEAD + 1), -EAGAIN);
    CHECK_INT(hosted_link_write(&l, control, HOSTED_HEAD + 1), 0);
    c6_raise(C6_GO);
    CHECK_INT(drain(), 0);
    CHECK_INT(hosted_link_write(&l, wifi, HOSTED_HEAD + 1), 0);
    c6_raise(C6_STOP);
    c6_raise(C6_GO);                                /* both before we look: never held for ever */
    CHECK_INT(drain(), 0);
    CHECK_INT(hosted_link_write(&l, wifi, HOSTED_HEAD + 1), 0);
}

/* ---- faults ------------------------------------------------------------------------- */

static int s_late;
static int late_reg_write(void *ctx, uint32_t reg, const void *buf, size_t n)
{
    if (reg == 0xd4 && s_late) {        /* a packet between the look and its acknowledgement */
        s_late--;
        sends(50);
    }
    return c6_reg_write(ctx, reg, buf, n);
}

static void test_a_packet_during_the_acknowledgement(void)
{
    begin();
    hosted_bus_t bus = c6_bus;
    bus.reg_write = late_reg_write;
    hosted_link_begin(&l, &bus);
    l.rx_buffers = SIM_BUFFERS;
    for (unsigned i = 1; i <= 3; i++) {
        s_late = 1;
        sends(50);
        CHECK_INT(drain(), 0);
        CHECK_INT(s_frames, 2 * i);     /* its interrupt was wiped, the counter tells */
        CHECK_INT(c6.raised, 0);
    }
    CHECK(!s_wrong);
}

static void test_an_interrupt_that_stays(void)
{
    for (int i = 0; i < 2; i++) {
        begin();
        c6.fault.stuck = i ? C6_NEW_PACKET : 1u << 17;      /* ours, or one we do not know */
        int looks = 0;
        while (hosted_link_read(&l, rx, on_frame, NULL) > 0 && looks < 100) looks++;
        CHECK(looks < 10);
        sends(80);
        for (looks = 0; hosted_link_read(&l, rx, on_frame, NULL) > 0 && looks < 100;) looks++;
        CHECK(looks < 10);
        CHECK_INT(s_frames, 1);
    }
}

static void test_a_failed_transfer(void)
{
    begin();
    sends(700);
    c6.fault.fail_reads = 1;
    CHECK_INT(drain(), 0);              /* those frames are lost, the link is not */
    CHECK_INT(s_frames, 0);
    CHECK_INT(l.bad_reads, 1);
    s_frames = s_sent;
    sends(700);
    CHECK_INT(drain(), 0);
    CHECK_INT(s_frames, s_sent);
    CHECK(!s_wrong);

    for (int i = 0; i < 3; i++) {       /* a bus that no longer works */
        sends(10);
        c6.fault.fail_reads = 1;
        CHECK_INT(hosted_link_read(&l, rx, on_frame, NULL), i < 2 ? 1 : -EIO);
    }

    begin();
    c6.written = 0;
    uint8_t frame[HOSTED_FRAME_MAX] = { 0 };
    hosted_frame_head(frame, &(hosted_frame_t){ .ifc = HOSTED_IF_STA, .len = 1 });
    c6.fault.fail_writes = 1;
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), 0);        /* sent again */
    CHECK_INT(c6.written, 1);
    c6.fault.fail_writes = 2;
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), -EIO);
    CHECK_INT(l.tx_buffers, 1);
    c6.fault.fail_regs = 1;
    CHECK_INT(hosted_link_read(&l, rx, on_frame, NULL), -EIO);
}

static void test_a_companion_that_restarted(void)
{
    begin();
    for (int i = 0; i < 10; i++) sends(500);
    CHECK_INT(drain(), 0);
    c6_reset();
    CHECK_INT(hosted_link_read(&l, rx, on_frame, NULL), -EPIPE);        /* fewer bytes than we have read */

    begin();
    uint8_t frame[HOSTED_FRAME_MAX] = { 0 };
    hosted_frame_head(frame, &(hosted_frame_t){ .ifc = HOSTED_IF_STA, .len = 1 });
    for (unsigned i = 0; i < SIM_BUFFERS; i++) CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), 0);
    c6_reset();                                                         /* and fewer buffers */
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), -EAGAIN);  /* as many as filled: not yet told */
    hosted_link_begin(&l, &c6_bus);
    l.rx_buffers = SIM_BUFFERS;
    l.tx_buffers = 30;
    CHECK_INT(hosted_link_write(&l, frame, HOSTED_HEAD + 1), -EPIPE);

    begin();
    sends(100);
    c6.fault.garble = true;
    CHECK_INT(hosted_link_read(&l, rx, on_frame, NULL), -EPIPE);
    begin();
    sends(100);
    c6_lock(); c6.length += 5; c6.tail += 5; c6_unlock();               /* half a frame */
    CHECK_INT(hosted_link_read(&l, rx, on_frame, NULL), -EPIPE);
}

static void test_the_data_path(void)
{
    begin();
    CHECK(!c6.open);
    CHECK_INT(hosted_link_tell(&l, HOSTED_TELL_OPEN), 0);
    CHECK(c6.open);
    CHECK_INT(hosted_link_tell(&l, HOSTED_TELL_CLOSE), 0);
    CHECK(!c6.open);
}

int main(void)
{
    test_receive();
    test_counters_that_wrap();
    test_credits();
    test_flow_control();
    test_a_packet_during_the_acknowledgement();
    test_an_interrupt_that_stays();
    test_a_failed_transfer();
    test_a_companion_that_restarted();
    test_the_data_path();
    (void)c6_hello; (void)c6_wait;
    free(c6.fifo);
    return t_report("test_hosted_link");
}
