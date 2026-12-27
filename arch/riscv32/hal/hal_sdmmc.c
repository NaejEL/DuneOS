/*
 * SDMMC HAL backend — duneos/hal_sdmmc.h on the ESP32-P4's controller, on the low-level layer
 * (hal/sdmmc_ll.h), not on ESP-IDF's driver (ADR 085). The transfer itself is ll_sdmmc_xfer.h; this file
 * holds what needs the chip: the gate, the clock, the pads, the interrupt, the bounce buffer, and the turns
 * of the two slots.
 *
 * Slot 0 is wired to its pads by the IO MUX, slot 1 goes through the GPIO matrix. The interrupt handler is
 * a flash function (RAM-02).
 */
#include "duneos/hal_sdmmc.h"

#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_idf.h"
#include "ll_sdmmc_xfer.h"

#include "esp_cache.h"
#include "esp_private/esp_cache_private.h"
#include "hal/sdmmc_periph.h"
#include "soc/interrupts.h"
#include "soc/sdmmc_pins.h"

#include <errno.h>

static const char *TAG = "duneos/hal_sdmmc";

#define SLOTS         2u
#define TURN_MS       3000u         /* more than any transfer of the other slot may last */
#define BOUNCE        DUNEOS_SDMMC_BOUNCE
#define CACHE_LINE      128u          /* of either cache */
#define DRIVE         3             /* the strongest, as ESP-IDF's driver sets for slot 0 */
#define ID_KHZ        400u

static ll_sdmmc_t s_x;
static uint8_t    s_bounce[BOUNCE] __attribute__((aligned(CACHE_LINE)));

static struct {
    osal_spinlock_t lock;           /* the interrupt mask, and the turns */
    intr_handle_t   intr;
    osal_sem_t      done;
    int8_t          owner;          /* the slot whose turn it is, -1 */
    bool            waits[SLOTS];
    osal_sem_t      go[SLOTS];
    osal_mutex_t    one[SLOTS];     /* one caller per slot at a time */
    bool            open[SLOTS];
    duneos_sdmmc_slot_t cfg[SLOTS];
    void          (*on_io[SLOTS])(void *ctx);
    void           *io_ctx[SLOTS];
    uint32_t        wait_us[SLOTS], transfer_us[SLOTS];
} s = { .lock = OSAL_SPINLOCK_INIT, .owner = -1 };

/* ---- the engine's surroundings --------------------------------------------------------- */

static bool env_wait(void *ctx, uint32_t ms)
{
    (void)ctx;
    return osal_sem_take(s.done, ms) == 0;
}

static void env_sync(void *ctx, void *p, size_t n, bool to_dma)
{
    (void)ctx;
    size_t line = esp_cache_get_line_size_by_addr(p);
    if (line == 0) return;
    (void)esp_cache_msync(p, (n + line - 1) / line * line,
                          to_dma ? ESP_CACHE_MSYNC_FLAG_DIR_C2M : ESP_CACHE_MSYNC_FLAG_DIR_M2C);
}

static uint64_t env_now_us(void *ctx)
{
    (void)ctx;
    return duneos_hal_monotonic_us();
}

static void env_relax(void *ctx)
{
    (void)ctx;
    duneos_hal_delay_us(1);
}

static const ll_sdmmc_env_t k_env = { .wait = env_wait, .sync = env_sync, .now_us = env_now_us, .relax = env_relax };

static void isr(void *arg)
{
    (void)arg;
    osal_critical_enter_isr(&s.lock);
    uint32_t said = ll_sdmmc_isr(&s_x);
    osal_critical_exit_isr(&s.lock);
    if (said & LL_SDMMC_WOKE) (void)osal_sem_give_from_isr(s.done, NULL);
    for (unsigned i = 0; i < SLOTS; i++)
        if (said & 2u << i && s.on_io[i]) s.on_io[i](s.io_ctx[i]);
}

/* ---- turns ------------------------------------------------------------------------------- */

/* One caller per slot, so at most one waits, and who gives the turn back hands it over. */
static int turn_take(unsigned slot)
{
    osal_critical_enter(&s.lock);
    bool mine = s.owner < 0;
    if (mine) s.owner = (int8_t)slot;
    else      s.waits[slot] = true;
    osal_critical_exit(&s.lock);
    if (mine || osal_sem_take(s.go[slot], TURN_MS) == 0) return 0;

    osal_critical_enter(&s.lock);
    mine = s.owner == (int8_t)slot;         /* it came just now */
    s.waits[slot] = false;
    osal_critical_exit(&s.lock);
    if (!mine) return -ETIMEDOUT;
    (void)osal_sem_take(s.go[slot], 0);
    return 0;
}

static void turn_give(unsigned slot)
{
    unsigned other = slot ^ 1u;
    osal_critical_enter(&s.lock);
    bool hand = s.waits[other];
    s.waits[other] = false;
    s.owner = hand ? (int8_t)other : -1;
    osal_critical_exit(&s.lock);
    if (hand) (void)osal_sem_give(s.go[other]);
}

static int enter(unsigned slot)
{
    if (slot >= SLOTS || !s.one[slot]) return -EINVAL;
    osal_mutex_lock(s.one[slot]);
    uint64_t t0 = duneos_hal_monotonic_us();
    int rc = s.open[slot] ? turn_take(slot) : -ENODEV;
    if (rc != 0) {
        osal_mutex_unlock(s.one[slot]);
        return rc;
    }
    uint32_t us = (uint32_t)(duneos_hal_monotonic_us() - t0);
    if (us > s.wait_us[slot]) s.wait_us[slot] = us;
    return 0;
}

static void leave(unsigned slot)
{
    turn_give(slot);
    osal_mutex_unlock(s.one[slot]);
}

/* ---- the controller and the pads ------------------------------------------------------------ */

static int controller_up(void)
{
    if (s.intr) return 0;
    if (!s.done) s.done = osal_sem_create_binary();
    for (unsigned i = 0; i < SLOTS; i++) {
        if (!s.go[i])  s.go[i] = osal_sem_create_binary();
        if (!s.one[i]) s.one[i] = osal_mutex_create();
        if (!s.done || !s.go[i] || !s.one[i]) return -ENOMEM;
    }
    if (!ll_clk_src_enable(SDMMC_CLK_SRC_PLL160M) ||
        ll_clk_src_hz(SDMMC_CLK_SRC_PLL160M, false) != LL_SDMMC_SRC_KHZ * 1000u) {
        klog_e(TAG, "the 160 MHz clock is not there");
        return -EIO;
    }
    s_x.hw  = SDMMC_LL_GET_HW(0);
    s_x.env = &k_env;
    LL_PERIPH_ATOMIC() {
        sdmmc_ll_enable_bus_clock(0, true);
        sdmmc_ll_reset_register(0);
        sdmmc_ll_set_clock_div(s_x.hw, LL_SDMMC_HOST_DIV);
        sdmmc_ll_select_clk_source(s_x.hw, SDMMC_CLK_SRC_PLL160M);
        sdmmc_ll_init_phase_delay(s_x.hw);
    }
    duneos_hal_delay_us(10);
    if (!ll_sdmmc_init(&s_x)) {
        klog_e(TAG, "the controller does not leave its reset");
        return -EIO;
    }
    if (ll_intr_alloc(ETS_SDIO_HOST_INTR_SOURCE, 0, isr, NULL, &s.intr) != ESP_OK) return -EIO;
    return 0;
}

static void pad_open(int gpio, unsigned slot, uint32_t signal, bool input)
{
    gpio_dev_t *g = GPIO_LL_GET_HW(0);
    ll_gpio_reserve(gpio);
    gpio_ll_pulldown_dis(g, (uint32_t)gpio);
    if (slot == 0) {                        /* the board has pull-ups on the card's lines */
        gpio_ll_input_enable(g, (uint32_t)gpio);
        ll_pad_iomux_out(gpio, SDMMC_LL_IOMUX_FUNC);
        gpio_ll_set_drive_capability(g, (uint32_t)gpio, DRIVE);
        return;
    }
    gpio_ll_pullup_en(g, (uint32_t)gpio);
    if (input) ll_pad_signal_in(gpio, signal);
    ll_pad_matrix_out(gpio, signal);
}

/* DAT3 high while a memory card starts: low would ask it for SPI mode. */
static void pad_high(int gpio)
{
    gpio_dev_t *g = GPIO_LL_GET_HW(0);
    ll_gpio_reserve(gpio);
    gpio_ll_set_level(g, (uint32_t)gpio, 1);
    ll_pad_matrix_out(gpio, SIG_GPIO_OUT_IDX);
}

static bool pads_fit(unsigned slot, const duneos_sdmmc_slot_t *c)
{
    if ((c->lines != 1 && c->lines != 4) || c->clk < 0 || c->cmd < 0) return false;
    for (unsigned i = 0; i < c->lines; i++) if (c->d[i] < 0) return false;
    if (slot != 0) return true;
    const sdmmc_slot_io_info_t *p = &sdmmc_slot_gpio_num[0];
    return c->clk == p->clk && c->cmd == p->cmd && c->d[0] == p->d0 &&
           (c->lines == 1 || (c->d[1] == p->d1 && c->d[2] == p->d2 && c->d[3] == p->d3));
}

int duneos_hal_sdmmc_open(unsigned slot, const duneos_sdmmc_slot_t *cfg)
{
    if (slot >= SLOTS || !cfg || !pads_fit(slot, cfg)) return -EINVAL;
    int rc = controller_up();
    if (rc != 0) return rc;
    osal_mutex_lock(s.one[slot]);
    if (s.open[slot]) rc = -EBUSY;
    else              rc = turn_take(slot);
    if (rc == 0) {
        const sdmmc_slot_info_t    *info = &sdmmc_slot_info[slot];
        const sdmmc_slot_io_info_t *sig  = &sdmmc_slot_gpio_sig[slot];
        ll_pad_matrix_in(GPIO_MATRIX_CONST_ONE_INPUT, info->card_int);         /* DAT1 alone interrupts */
        ll_pad_matrix_in(GPIO_MATRIX_CONST_ZERO_INPUT, info->card_detect);     /* there */
        ll_pad_matrix_in(GPIO_MATRIX_CONST_ZERO_INPUT, info->write_protect);   /* not protected */
        pad_open(cfg->clk, slot, (uint32_t)sig->clk, false);
        pad_open(cfg->cmd, slot, (uint32_t)sig->cmd, true);
        pad_open(cfg->d[0], slot, (uint32_t)sig->d0, true);
        if (cfg->lines == 4) {
            pad_open(cfg->d[1], slot, (uint32_t)sig->d1, true);
            pad_open(cfg->d[2], slot, (uint32_t)sig->d2, true);
            pad_high(cfg->d[3]);
        }
        s.cfg[slot] = *cfg;
        sdmmc_ll_enable_ddr_mode(s_x.hw, slot, false);
        ll_sdmmc_set_lines(&s_x, slot, 1);
        rc = ll_sdmmc_set_clock(&s_x, slot, ID_KHZ) ? 0 : -EIO;
        s.open[slot] = rc == 0;
        turn_give(slot);
    }
    osal_mutex_unlock(s.one[slot]);
    return rc;
}

/* The controller stays: the other slot may be in use, and starting it again costs nothing to keep. */
void duneos_hal_sdmmc_close(unsigned slot)
{
    if (enter(slot) != 0) return;
    osal_critical_enter(&s.lock);
    ll_sdmmc_io_arm(&s_x, slot, false);
    s.on_io[slot] = NULL;
    osal_critical_exit(&s.lock);
    (void)ll_sdmmc_set_clock(&s_x, slot, 0);
    const duneos_sdmmc_slot_t *c = &s.cfg[slot];
    const int8_t pad[] = { c->clk, c->cmd, c->d[0], c->d[1], c->d[2], c->d[3] };
    for (unsigned i = 0; i < (c->lines == 4 ? 6u : 3u); i++) {
        gpio_ll_output_disable(GPIO_LL_GET_HW(0), (uint32_t)pad[i]);
        ll_gpio_release(pad[i]);
    }
    s.open[slot] = false;
    leave(slot);
}

int duneos_hal_sdmmc_set_khz(unsigned slot, uint32_t khz)
{
    int rc = enter(slot);
    if (rc != 0) return rc;
    rc = ll_sdmmc_set_clock(&s_x, slot, khz) ? (int)s_x.khz[slot] : -EIO;
    leave(slot);
    return rc;
}

int duneos_hal_sdmmc_set_lines(unsigned slot, unsigned lines)
{
    int rc = enter(slot);
    if (rc != 0) return rc;
    if (lines != 1 && (lines != 4 || s.cfg[slot].lines != 4)) {
        rc = -EINVAL;
    } else {
        if (lines == 4) {
            ll_gpio_release(s.cfg[slot].d[3]);
            pad_open(s.cfg[slot].d[3], slot, (uint32_t)sdmmc_slot_gpio_sig[slot].d3, true);
        }
        ll_sdmmc_set_lines(&s_x, slot, lines);
    }
    leave(slot);
    return rc;
}

/* ---- transfers ---------------------------------------------------------------------------------- */

bool duneos_hal_sdmmc_direct(const void *p, size_t n)
{
    size_t line = esp_cache_get_line_size_by_addr(p);
    if (line < 4) line = 4;
    return (uintptr_t)p % line == 0 && n % line == 0;
}

int duneos_hal_sdmmc_transfer(unsigned slot, duneos_sdmmc_xfer_t *t)
{
    size_t n = t->data ? (size_t)t->blocks * t->blklen : 0;
    if (t->index > 63 || t->ms == 0) return -EINVAL;
    if (t->data && (n == 0 || n % 4 || n > DUNEOS_SDMMC_BYTES_MAX || t->blklen > DUNEOS_SDMMC_BLOCK_MAX)) return -EINVAL;
    uint8_t *data = t->data;
    bool     bounced = data && !duneos_hal_sdmmc_direct(data, n);
    if (bounced && n > BOUNCE) return -EINVAL;

    int rc = enter(slot);
    if (rc != 0) return rc;
    if (!(s.cfg[slot].allowed >> t->index & 1u)) {
        leave(slot);
        return -EPERM;
    }
    if (bounced) {
        if (t->write) memcpy(s_bounce, data, n);
        t->data = s_bounce;
    }
    uint64_t t0 = duneos_hal_monotonic_us();
    rc = ll_sdmmc_do(&s_x, slot, t);
    uint32_t us = (uint32_t)(duneos_hal_monotonic_us() - t0);
    if (us > s.transfer_us[slot]) s.transfer_us[slot] = us;
    if (bounced) {
        if (!t->write && rc == 0) memcpy(data, s_bounce, n);
        t->data = data;
    }
    leave(slot);
    return rc;
}

/* ---- the card's interrupt -------------------------------------------------------------------------- */

void duneos_hal_sdmmc_irq(unsigned slot, void (*on)(void *ctx), void *ctx)
{
    if (slot >= SLOTS || !s.open[slot]) return;
    osal_critical_enter(&s.lock);
    ll_sdmmc_io_arm(&s_x, slot, false);
    s.on_io[slot] = on;
    s.io_ctx[slot] = ctx;
    osal_critical_exit(&s.lock);
}

/* The controller sees DAT1 fall, not that it is low: a card that asked while it was not armed is seen by
 * the pad. */
void duneos_hal_sdmmc_irq_arm(unsigned slot)
{
    if (slot >= SLOTS || !s.open[slot] || !s.on_io[slot]) return;
    osal_critical_enter(&s.lock);
    ll_sdmmc_io_arm(&s_x, slot, true);
    int  dat1 = s.cfg[slot].d[1];
    bool low = dat1 >= 0 && gpio_ll_get_level(GPIO_LL_GET_HW(0), (uint32_t)dat1) == 0;
    if (low) ll_sdmmc_io_arm(&s_x, slot, false);
    osal_critical_exit(&s.lock);
    if (low) s.on_io[slot](s.io_ctx[slot]);
}

void duneos_hal_sdmmc_longest(unsigned slot, uint32_t *wait_us, uint32_t *transfer_us)
{
    if (slot >= SLOTS) return;
    if (wait_us)     *wait_us = s.wait_us[slot];
    if (transfer_us) *transfer_us = s.transfer_us[slot];
    s.wait_us[slot] = s.transfer_us[slot] = 0;
}
