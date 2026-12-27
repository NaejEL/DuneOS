/*
 * arch/xtensa_esp32s3/hal/hal_ir_idf.c — the transmit wait of the comparison backend (test_hal_ll_rmt.c has the shipped one), compiled from its source
 * against a model of the RMT driver. A frame is started once, exactly as written, and
 * waited for in slices; a cancelled one is stopped at the hardware and leaves the channel
 * ready, so the next transmission goes out and no interrupt reads the freed buffer.
 */

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include "tassert.h"

#include "../../arch/xtensa_esp32s3/hal/hal_ir_idf.c"

/* ---- the model of the driver -------------------------------------------------- */

enum { EV_TRANSMIT = 1, EV_WAIT, EV_DISABLE, EV_ENABLE };

static int      g_events[64];
static int      g_nev;
static unsigned g_transmits, g_enables, g_disables;
static const void *g_payload;
static size_t   g_payload_bytes;
static bool     g_enabled;
static bool     g_running;            /* a frame is on the wire */
static unsigned g_wire_ms_left;       /* milliseconds the frame still needs, 0: stalls for ever */
static bool     g_stalls;
static int      g_last_wait_ms;
static unsigned g_logged;             /* calls that timed out inside the driver: each one logs an ERROR line */
static rmt_tx_done_callback_t g_done_cb;
static void *g_done_user;
static int   g_sem_count;
static int   g_sem_takes;
static unsigned g_waited_ms;

static void ev(int e) { if (g_nev < 64) g_events[g_nev++] = e; }

static void model_reset(void)
{
    g_nev = 0;
    g_transmits = g_enables = g_disables = 0;
    g_payload = NULL;
    g_payload_bytes = 0;
    g_running = false;
    g_wire_ms_left = 0;
    g_stalls = false;
    g_waited_ms = 0;
    g_logged = 0;
    g_sem_count = 0;
    g_sem_takes = 0;
}

esp_err_t rmt_new_tx_channel(const rmt_tx_channel_config_t *cfg, rmt_channel_handle_t *out)
{
    (void)cfg;
    *out = (rmt_channel_handle_t)(uintptr_t)0x1000;
    return ESP_OK;
}
esp_err_t rmt_new_simple_encoder(const rmt_simple_encoder_config_t *cfg, rmt_encoder_handle_t *out)
{
    (void)cfg;
    *out = (rmt_encoder_handle_t)(uintptr_t)0x2000;
    return ESP_OK;
}
esp_err_t rmt_del_encoder(rmt_encoder_handle_t enc) { (void)enc; return ESP_OK; }
esp_err_t rmt_del_channel(rmt_channel_handle_t chan) { (void)chan; return ESP_OK; }
esp_err_t rmt_apply_carrier(rmt_channel_handle_t chan, const rmt_carrier_config_t *cfg)
{
    (void)chan; (void)cfg;
    return ESP_OK;
}

esp_err_t rmt_enable(rmt_channel_handle_t chan)
{
    (void)chan;
    ev(EV_ENABLE);
    g_enables++;
    g_enabled = true;
    return ESP_OK;
}

esp_err_t rmt_disable(rmt_channel_handle_t chan)
{
    (void)chan;
    ev(EV_DISABLE);
    g_disables++;
    g_enabled = false;
    g_running = false;        /* the interrupt is silenced: nothing reads the payload any more */
    g_sem_count = 0;
    return ESP_OK;
}

esp_err_t rmt_transmit(rmt_channel_handle_t chan, rmt_encoder_handle_t enc, const void *payload,
                       size_t bytes, const rmt_transmit_config_t *cfg)
{
    (void)chan; (void)enc; (void)cfg;
    if (!g_enabled) return ESP_ERR_INVALID_STATE;
    ev(EV_TRANSMIT);
    g_transmits++;
    g_payload = payload;
    g_payload_bytes = bytes;
    g_running = true;
    return ESP_OK;
}


esp_err_t rmt_tx_register_event_callbacks(rmt_channel_handle_t chan, const rmt_tx_event_callbacks_t *cbs,
                                          void *user)
{
    (void)chan;
    g_done_cb = cbs->on_trans_done;
    g_done_user = user;
    return ESP_OK;
}

static void wire_done(void)
{
    g_running = false;
    rmt_tx_done_event_data_t ev = { 0 };
    if (g_done_cb) g_done_cb((rmt_channel_handle_t)(uintptr_t)0x1000, &ev, g_done_user);
}

osal_sem_t osal_sem_create_binary(void) { return (osal_sem_t)&g_sem_count; }
void osal_sem_destroy(osal_sem_t sem) { (void)sem; }
int osal_sem_give_from_isr(osal_sem_t sem, bool *woken)
{
    (void)sem;
    *woken = false;
    g_sem_count = 1;
    return 0;
}

/* The wait for the done interrupt: time passes only here, a slice at a time. */
int osal_sem_take(osal_sem_t sem, uint32_t timeout_ms)
{
    (void)sem;
    g_sem_takes++;
    g_last_wait_ms = (int)timeout_ms;
    if (g_running && !g_stalls) {
        if (timeout_ms >= g_wire_ms_left) {
            g_waited_ms += g_wire_ms_left;
            g_wire_ms_left = 0;
            wire_done();
        } else {
            g_wire_ms_left -= timeout_ms;
            g_waited_ms += timeout_ms;
        }
    } else if (g_running) {
        g_waited_ms += timeout_ms;
    }
    if (g_sem_count) { g_sem_count = 0; return 0; }
    return -ETIMEDOUT;
}

esp_err_t rmt_tx_wait_all_done(rmt_channel_handle_t chan, int timeout_ms)
{
    (void)chan; (void)timeout_ms;
    ev(EV_WAIT);
    if (!g_running) return ESP_OK;
    g_logged++;
    return ESP_ERR_TIMEOUT;
}

/* ---- the caller --------------------------------------------------------------- */

static unsigned g_go_on_calls;
static unsigned g_cancel_at;      /* the call of go_on that answers false, 0: never */

static bool go_on(void *ctx)
{
    (void)ctx;
    g_go_on_calls++;
    return !(g_cancel_at && g_go_on_calls >= g_cancel_at);
}

static uint32_t g_frame[4] = { LIRC_MODE2_PULSE | 9000, LIRC_MODE2_SPACE | 4500000,
                               LIRC_MODE2_PULSE | 560, LIRC_MODE2_SPACE | 20000000 };

static const duneos_hal_tx_wait_t g_wait = { 100, go_on, NULL };

static void start(void)
{
    model_reset();
    g_go_on_calls = 0;
    g_cancel_at = 0;
    CHECK_INT(duneos_hal_ir_tx_claim(5), 0);
    g_nev = 0;
    g_enables = 0;
}

static void finish(void) { CHECK_INT(duneos_hal_ir_tx_release(), 0); }

static void test_a_whole_frame_is_started_once_exactly_as_written(void)
{
    start();
    g_wire_ms_left = 1000;
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, g_frame, 4, &g_wait), 0);
    CHECK_INT(g_transmits, 1);
    CHECK(g_payload == (const void *)g_frame);
    CHECK_INT(g_payload_bytes, sizeof(g_frame));
    CHECK_INT(g_go_on_calls, 9);          /* ten slices of 100 ms, the last one finishes */
    CHECK_INT(g_disables, 0);
    CHECK_INT(g_waited_ms, 1000);
    CHECK_INT(g_logged, 0);               /* no driver call timed out: no ERROR line, ever */
    finish();
}

static void test_a_slice_never_waits_longer_than_asked(void)
{
    start();
    g_wire_ms_left = 250;
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, g_frame, 4, &g_wait), 0);
    CHECK_INT(g_last_wait_ms, 100);
    finish();
}

static void test_a_cancelled_frame_is_stopped_and_the_channel_is_ready_again(void)
{
    start();
    g_wire_ms_left = 25000;
    g_cancel_at = 3;
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, g_frame, 4, &g_wait), -EINTR);
    CHECK_INT(g_go_on_calls, 3);
    CHECK_INT(g_logged, 0);
    CHECK_INT(g_transmits, 1);
    CHECK(!g_running);                     /* the interrupt no longer reads the buffer */
    CHECK_INT(g_disables, 1);
    CHECK_INT(g_enables, 1);
    CHECK(g_enabled);
    int tail[3] = { g_events[g_nev - 3], g_events[g_nev - 2], g_events[g_nev - 1] };
    CHECK_INT(tail[0], EV_DISABLE);        /* stopped first, then the in-flight frame is recycled, then ready */
    CHECK_INT(tail[1], EV_WAIT);
    CHECK_INT(tail[2], EV_ENABLE);

    g_cancel_at = 0;
    g_wire_ms_left = 300;                  /* the next transmission goes out whole */
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, g_frame, 4, &g_wait), 0);
    CHECK_INT(g_transmits, 2);
    finish();
}

static void test_a_stalled_frame_is_stopped_and_reported(void)
{
    start();
    g_stalls = true;
    uint32_t short_frame[2] = { LIRC_MODE2_PULSE | 560, LIRC_MODE2_SPACE | 1000 };
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, short_frame, 2, &g_wait), -ETIMEDOUT);
    CHECK_INT(g_logged, 0);
    CHECK_INT(g_disables, 1);
    CHECK(g_enabled);
    finish();
}

static void test_without_a_wait_the_frame_is_one_blocking_wait(void)
{
    start();
    g_wire_ms_left = 0;
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, g_frame, 4, NULL), 0);
    CHECK_INT(g_transmits, 1);
    CHECK_INT(g_go_on_calls, 0);
    finish();
}

int main(void)
{
    test_a_whole_frame_is_started_once_exactly_as_written();
    test_a_slice_never_waits_longer_than_asked();
    test_a_cancelled_frame_is_stopped_and_the_channel_is_ready_again();
    test_a_stalled_frame_is_stopped_and_reported();
    test_without_a_wait_the_frame_is_one_blocking_wait();
    return t_report("test_hal_ir_tx");
}
