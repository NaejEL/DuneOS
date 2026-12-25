/*
 * Quadrature encoder HAL — GPIO polling fallback (weak symbols).
 *
 * Used on architectures without hardware PCNT (RISC-V, ARM, simulator).
 * On Xtensa ESP32-S3, arch/xtensa_esp32s3/hal/hal_encoder.c provides the
 * strong-symbol PCNT implementation, causing the linker to discard these.
 *
 * Polls A+B GPIO every 2 ms; decodes via Gray-code transition table into a
 * running count that enc_decode turns into detents (DETENT_COUNTS transitions
 * each, board-declared, 4 by default), remainder kept.
 * Callback is invoked from task context (no ISR restrictions).
 *
 * Alias limit: the poll sees one quadrature state per 2 ms. Two transitions
 * between polls look like no motion (two counts lost, phase slips), three look
 * like one count the other way. No decode can recover that; it caps reliable
 * input at one transition per poll, i.e. 500 counts/s — a fast flick exceeds it.
 * A board that needs fast rotation needs the PCNT backend.
 */

#include "duneos/hal_encoder.h"

#include "board_config.h"   /* DUNEOS_ENCODER_COUNTS_PER_DETENT; undefined here = silently 4 */

/* Same board-declared ratio the PCNT backend uses — the two were independent
 * literals both reading 4, which is how a 2-count detent stayed invisible. */
#ifdef DUNEOS_ENCODER_COUNTS_PER_DETENT
#define DETENT_COUNTS DUNEOS_ENCODER_COUNTS_PER_DETENT
#else
#define DETENT_COUNTS 4
#endif
#include "duneos/hal_gpio.h"
#include "input/enc_decode.h"

#include "duneos/osal.h"

#include <stdlib.h>
#include <errno.h>

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
#include "input/enc_decode_trace.h"
#endif

struct duneos_hal_encoder_s {
    int                     pin_a;
    int                     pin_b;
    duneos_hal_encoder_cb_t cb;
    void                   *ctx;
    osal_task_t             task;
};

/*
 * Transition table: index = (prev_ab << 2) | cur_ab
 * +1 = CW step, -1 = CCW step, 0 = no valid transition.
 * Derived from Gray-code: CW = 00→10→11→01→00.
 */
static const int8_t s_trans[16] = {
/*         cur:  00   01   10   11  */
/* prev 00 */     0,  -1,  +1,   0,
/* prev 01 */    +1,   0,   0,  -1,
/* prev 10 */    -1,   0,   0,  +1,
/* prev 11 */     0,  +1,  -1,   0,
};

static void enc_poll_task(void *arg)
{
    duneos_hal_encoder_t *enc = arg;
    uint8_t prev_ab = (uint8_t)((duneos_hal_gpio_get_level(enc->pin_a) << 1)
                                | duneos_hal_gpio_get_level(enc->pin_b));
    uint32_t count = 0;
    enc_decode_t dec;
    enc_decode_init(&dec, DETENT_COUNTS, 0);

    while (1) {
        uint8_t cur_ab = (uint8_t)((duneos_hal_gpio_get_level(enc->pin_a) << 1)
                                   | duneos_hal_gpio_get_level(enc->pin_b));
        if (cur_ab != prev_ab) {
            count += (uint32_t)s_trans[(prev_ab << 2) | cur_ab];
            prev_ab = cur_ab;
            int32_t detents = enc_decode_feed(&dec, (int32_t)count);
            for (; detents > 0; detents--) enc->cb(1, enc->ctx);
            for (; detents < 0; detents++) enc->cb(-1, enc->ctx);
        }
        osal_delay_ms(2);
    }
}

__attribute__((weak))
duneos_hal_encoder_t *duneos_hal_encoder_open(const duneos_hal_encoder_config_t *cfg)
{
    if (!cfg || !cfg->cb) { errno = EINVAL; return NULL; }

    duneos_hal_encoder_t *enc = malloc(sizeof(*enc));
    if (!enc) { errno = ENOMEM; return NULL; }
    enc->pin_a = cfg->pin_a;
    enc->pin_b = cfg->pin_b;
    enc->cb    = cfg->cb;
    enc->ctx   = cfg->ctx;

    duneos_hal_gpio_set_dir(cfg->pin_a, DUNEOS_GPIO_DIR_INPUT);
    duneos_hal_gpio_set_pull(cfg->pin_a, DUNEOS_GPIO_PULL_UP);
    duneos_hal_gpio_set_dir(cfg->pin_b, DUNEOS_GPIO_DIR_INPUT);
    duneos_hal_gpio_set_pull(cfg->pin_b, DUNEOS_GPIO_PULL_UP);

    const osal_task_config_t poll_cfg = {
        .name       = "enc_fallback",
        .func       = enc_poll_task,
        .arg        = enc,
        .stack_size = 1024,
        .priority   = 6,
        .core_id    = OSAL_CORE_ANY,
    };
    if (osal_task_create(&poll_cfg, &enc->task) != 0) {
        free(enc);
        errno = ENOMEM;
        return NULL;
    }
    return enc;
}

__attribute__((weak))
void duneos_hal_encoder_close(duneos_hal_encoder_t *enc)
{
    if (!enc) return;
    osal_task_delete(enc->task);
    free(enc);
}

/* Nothing to park: the polling task is the whole backend. */
__attribute__((weak))
int duneos_hal_encoder_park(duneos_hal_encoder_t *enc)
{
    (void)enc;
    return -ENOTSUP;
}

__attribute__((weak))
void duneos_hal_encoder_resume(duneos_hal_encoder_t *enc)
{
    (void)enc;
}

__attribute__((weak))
bool duneos_hal_encoder_wake_active(const duneos_hal_encoder_t *enc)
{
    (void)enc;
    return false;
}

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
__attribute__((weak))
int enc_trace_read(enc_trace_t *out)
{
    (void)out;
    return -ENOTSUP;
}
#endif
