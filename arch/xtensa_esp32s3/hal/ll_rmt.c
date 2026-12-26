/*
 * The RMT block's owner (ll_rmt.h). It replaces the group, the channel objects, the queues and the
 * encoders of ESP-IDF's esp_driver_rmt; the interrupt is one for all channels, taken with the first
 * and given back with the last. The handler is in flash: a flash write longer than the ring's
 * half is a gap in the signal, as it was with ESP-IDF's driver as DuneOS configured it.
 */
#include "ll_rmt.h"

#include "duneos/hal_time.h"

#include "ll_idf.h"

#include "hal/gpio_ll.h"
#include "hal/gpio_types.h"
#include "hal/rmt_periph.h"
#include "soc/rmt_struct.h"

#include <errno.h>

#define RMT_GROUP        0
#define RMT_HW           (&RMT)
/* The block runs from the undivided source, so every channel divides the same clock. */
#define RMT_CLK_SRC      RMT_CLK_SRC_DEFAULT
#define RMT_DIV_MAX      256u       /* 8-bit field where 0 is 256 (hal/rmt_ll.h) */
#define RMT_TX_BLOCKS    RMT_LL_GET(TX_CANDIDATES_PER_INST)
#define RMT_BLOCKS       RMT_LL_GET(CHANS_PER_INST)
#define RMT_RX_FIRST     (RMT_BLOCKS - RMT_LL_GET(RX_CANDIDATES_PER_INST))
#define NANOS_PER_SECOND 1000000000ull
#define OPENING_POLL_MS  1u
#define HALT_POLL_US     10u
/* A symbol is two runs of 32767 ticks at most. */
#define SYMBOL_MAX_TICKS 65534ull
#define MICROS_PER_SECOND 1000000ull

/* Declared by <target>.peripherals.ld; no public header names it. */
typedef struct { struct { uint32_t word[SOC_RMT_MEM_WORDS_PER_CHANNEL]; } block[RMT_BLOCKS]; } rmt_ram_t;
extern rmt_ram_t RMTMEM;

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;
static ll_rmt_link_t  *s_links;       /* what the interrupt serves */
static intr_handle_t   s_intr;
static bool            s_serving;     /* the handler is walking the list */
static bool            s_opening;     /* one open or close at a time */
static uint8_t         s_used;        /* memory blocks, bit n for channel n's */

static void rmt_isr(void *arg)
{
    (void)arg;
    bool woken = false;
    osal_critical_enter_isr(&s_lock);
    s_serving = true;
    ll_rmt_link_t *l = s_links;
    osal_critical_exit_isr(&s_lock);
    for (; l; l = l->next)
        woken |= l->service(l);
    __atomic_store_n(&s_serving, false, __ATOMIC_RELEASE);
    osal_yield_from_isr(woken);
}

static void opening_take(void)
{
    while (__atomic_exchange_n(&s_opening, true, __ATOMIC_ACQUIRE))
        osal_delay_ms(OPENING_POLL_MS);
}

static void opening_give(void)
{
    __atomic_store_n(&s_opening, false, __ATOMIC_RELEASE);
}

/* Both under s_opening. */
static int block_up(void)
{
    if (!ll_clk_src_enable(RMT_CLK_SRC))
        return -EIO;
    LL_PERIPH_ATOMIC() {
        rmt_ll_enable_bus_clock(RMT_GROUP, true);
        rmt_ll_reset_register(RMT_GROUP);
    }
    rmt_ll_mem_power_by_pmu(RMT_HW);
    rmt_ll_mem_set_low_power_mode(RMT_HW, RMT_LL_MEM_LP_MODE_SHUT_DOWN);
    rmt_ll_enable_mem_access_nonfifo(RMT_HW, true);
    rmt_ll_enable_interrupt(RMT_HW, UINT32_MAX, false);
    rmt_ll_clear_interrupt_status(RMT_HW, UINT32_MAX);
#if RMT_LL_SUPPORT(TX_SYNCHRO)
    rmt_ll_tx_clear_sync_group(RMT_HW);
#endif
    /* Shared, as ESP-IDF's driver asks for: a line of its own is one fewer for the radio. */
    esp_err_t err = ll_intr_alloc(soc_rmt_signals[RMT_GROUP].irq, ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_SHARED,
                                  rmt_isr, NULL, &s_intr);
    if (err == ESP_OK)
        return 0;
    LL_PERIPH_ATOMIC() {
        rmt_ll_enable_bus_clock(RMT_GROUP, false);
    }
    ll_clk_src_disable(RMT_CLK_SRC);
    return err == ESP_ERR_NO_MEM ? -ENOMEM : -EIO;
}

static void block_down(void)
{
    (void)ll_intr_free(s_intr);
    s_intr = NULL;
    rmt_ll_mem_force_low_power(RMT_HW);
    LL_PERIPH_ATOMIC() {
        rmt_ll_enable_group_clock(RMT_HW, false);
        rmt_ll_enable_bus_clock(RMT_GROUP, false);
    }
    ll_clk_src_disable(RMT_CLK_SRC);
}

/* The first of `n` free blocks side by side in [first, last), or -1. */
static int blocks_find(unsigned first, unsigned last, unsigned n)
{
    unsigned want = (1u << n) - 1u;
    for (unsigned i = first; i + n <= last; i++)
        if (!(s_used & (want << i)))
            return (int)i;
    return -1;
}

static int channel_div(unsigned ch, uint32_t resolution_hz, uint32_t *div)
{
    uint32_t hz = ll_clk_src_hz(RMT_CLK_SRC, false);
    *div = (hz + resolution_hz / 2) / resolution_hz;
    if (*div == 0 || *div > RMT_DIV_MAX)
        return -EINVAL;
    LL_PERIPH_ATOMIC() {
        rmt_ll_set_group_clock_src(RMT_HW, ch, RMT_CLK_SRC, 1, 1, 0);
        rmt_ll_enable_group_clock(RMT_HW, true);
    }
    return 0;
}

static void link_add(ll_rmt_link_t *l)
{
    osal_critical_enter(&s_lock);
    l->next = s_links;
    s_links = l;
    osal_critical_exit(&s_lock);
}

/* When it returns the handler, which may run on the other core, no longer looks at `l`. */
static void link_drop(ll_rmt_link_t *l)
{
    osal_critical_enter(&s_lock);
    for (ll_rmt_link_t **at = &s_links; *at; at = &(*at)->next)
        if (*at == l) {
            *at = l->next;
            break;
        }
    osal_critical_exit(&s_lock);
    while (__atomic_load_n(&s_serving, __ATOMIC_ACQUIRE)) { }
}

/* ----- transmit ----- */

static bool out_service(ll_rmt_link_t *link)
{
    ll_rmt_out_t *o = (ll_rmt_out_t *)link;
    osal_critical_enter_isr(&s_lock);
    bool ended = ll_rmt_tx_isr(&o->x);
    osal_critical_exit_isr(&s_lock);
    bool woken = false;
    if (ended)
        osal_sem_give_from_isr(o->done, &woken);
    return woken;
}

int ll_rmt_out_open(ll_rmt_out_t *o, int pin, uint32_t resolution_hz, unsigned blocks)
{
    if (!GPIO_IS_VALID_OUTPUT_GPIO(pin) || resolution_hz == 0 || blocks == 0)
        return -EINVAL;
    osal_sem_t done = osal_sem_create_binary();
    if (!done)
        return -ENOMEM;

    opening_take();
    int ch = -1;
    for (; blocks > 0 && ch < 0; blocks--)
        ch = blocks_find(0, RMT_TX_BLOCKS, blocks);
    blocks++;
    uint32_t div = 0;
    int rc = ch < 0 ? -EBUSY : 0;
    bool first = s_used == 0;
    if (rc == 0 && first)
        rc = block_up();
    if (rc == 0) {
        rc = channel_div((unsigned)ch, resolution_hz, &div);
        if (rc != 0 && first)
            block_down();
    }
    if (rc != 0) {
        opening_give();
        osal_sem_destroy(done);
        return rc;
    }
    s_used |= (uint8_t)(((1u << blocks) - 1u) << ch);
    o->blocks = (uint8_t)blocks;
    o->pin = (int8_t)pin;
    o->done = done;
    o->x.hw = RMT_HW;
    o->x.ch = (uint8_t)ch;
    o->x.mem = RMTMEM.block[ch].word;
    o->link.service = out_service;
    ll_rmt_tx_setup(&o->x, div, blocks);
    ll_gpio_route_out(pin, (uint32_t)soc_rmt_signals[RMT_GROUP].channels[ch].tx_sig);
    link_add(&o->link);
    opening_give();
    return 0;
}

void ll_rmt_out_close(ll_rmt_out_t *o)
{
    if (o->blocks == 0)
        return;
    ll_rmt_out_stop(o);
    opening_take();
    link_drop(&o->link);
    gpio_ll_output_disable(GPIO_LL_GET_HW(0), (uint32_t)o->pin);
    ll_gpio_release(o->pin);
    s_used &= (uint8_t)~(((1u << o->blocks) - 1u) << o->x.ch);
    o->blocks = 0;
    if (s_used == 0)
        block_down();
    opening_give();
    osal_sem_destroy(o->done);
    o->done = NULL;
}

void ll_rmt_out_carrier(ll_rmt_out_t *o, uint32_t hz, uint32_t duty_pct)
{
    ll_rmt_tx_carrier(&o->x, hz ? ll_clk_src_hz(RMT_CLK_SRC, false) / hz : 0, duty_pct);
}

void ll_rmt_out_start(ll_rmt_out_t *o, ll_rmt_fill_t fill, void *arg)
{
    (void)osal_sem_take(o->done, 0);
    bool ended = ll_rmt_tx_prepare(&o->x, fill, arg);
    osal_critical_enter(&s_lock);
    ll_rmt_tx_go(&o->x, ended);
    osal_critical_exit(&s_lock);
}

void ll_rmt_out_stop(ll_rmt_out_t *o)
{
    osal_critical_enter(&s_lock);
    bool out = o->x.active;
    if (out)
        ll_rmt_tx_halt(&o->x);
    osal_critical_exit(&s_lock);
    if (!out)
        return;
    uint64_t end = duneos_hal_monotonic_us() + SYMBOL_MAX_TICKS * RMT_DIV_MAX * MICROS_PER_SECOND / ll_clk_src_hz(RMT_CLK_SRC, false);
    while (!ll_rmt_tx_ended(&o->x) && duneos_hal_monotonic_us() < end)
        duneos_hal_delay_us(HALT_POLL_US);
}

/* ----- receive ----- */

#if SOC_RMT_SUPPORT_RX_PINGPONG

static bool in_service(ll_rmt_link_t *link)
{
    ll_rmt_in_t *in = (ll_rmt_in_t *)link;
    uint32_t symbols[LL_RMT_RX_HALF];
    bool woken = false, last, more;
    do {
        osal_critical_enter_isr(&s_lock);
        size_t n = ll_rmt_rx_isr(&in->x, symbols, &last, &more);
        bool mine = in->x.active;
        osal_critical_exit_isr(&s_lock);
        if (mine && (n > 0 || last))
            woken |= in->got(in->arg, symbols, n, last);
        if (last) {
            osal_critical_enter_isr(&s_lock);
            if (in->x.active)
                ll_rmt_rx_arm(&in->x, in->filter_ticks, in->idle_ticks);
            osal_critical_exit_isr(&s_lock);
        }
    } while (more);
    return woken;
}

int ll_rmt_in_open(ll_rmt_in_t *in, int pin, uint32_t resolution_hz, uint32_t filter_ns,
                   uint32_t idle_ticks, ll_rmt_symbols_t got, void *arg)
{
    if (!GPIO_IS_VALID_GPIO(pin) || resolution_hz == 0 || idle_ticks == 0 || idle_ticks > RMT_LL_MAX_IDLE_VALUE)
        return -EINVAL;

    opening_take();
    int ch = blocks_find(RMT_RX_FIRST, RMT_BLOCKS, 1);
    uint32_t div = 0;
    int rc = ch < 0 ? -EBUSY : 0;
    bool first = s_used == 0;
    if (rc == 0 && first)
        rc = block_up();
    if (rc == 0) {
        rc = channel_div((unsigned)ch, resolution_hz, &div);
        if (rc != 0 && first)
            block_down();
    }
    if (rc != 0) {
        opening_give();
        return rc;
    }
    uint64_t filter = (uint64_t)ll_clk_src_hz(RMT_CLK_SRC, false) * filter_ns / NANOS_PER_SECOND;
    in->filter_ticks = (uint8_t)(filter > RMT_LL_MAX_FILTER_VALUE ? RMT_LL_MAX_FILTER_VALUE : filter);
    in->idle_ticks = idle_ticks;
    in->got = got;
    in->arg = arg;
    in->open = true;
    in->x.hw = RMT_HW;
    in->x.ch = (uint8_t)(ch - RMT_RX_FIRST);
    in->x.mem = RMTMEM.block[ch].word;
    in->link.service = in_service;
    s_used |= (uint8_t)(1u << ch);
    ll_rmt_rx_setup(&in->x, div);

    gpio_dev_t *g = GPIO_LL_GET_HW(0);
    ll_pad_func_sel(g, (uint8_t)pin, PIN_FUNC_GPIO);
    gpio_ll_input_enable(g, (uint32_t)pin);
    ll_pad_matrix_in(pin, (uint32_t)soc_rmt_signals[RMT_GROUP].channels[ch].rx_sig);

    link_add(&in->link);
    osal_critical_enter(&s_lock);
    in->x.active = true;
    ll_rmt_rx_arm(&in->x, in->filter_ticks, in->idle_ticks);
    osal_critical_exit(&s_lock);
    opening_give();
    return 0;
}

void ll_rmt_in_close(ll_rmt_in_t *in)
{
    if (!in->open)
        return;
    osal_critical_enter(&s_lock);
    ll_rmt_rx_halt(&in->x);
    osal_critical_exit(&s_lock);
    opening_take();
    link_drop(&in->link);
    unsigned ch = in->x.ch + RMT_RX_FIRST;
    ll_pad_matrix_in(GPIO_MATRIX_CONST_ZERO_INPUT, (uint32_t)soc_rmt_signals[RMT_GROUP].channels[ch].rx_sig);
    s_used &= (uint8_t)~(1u << ch);
    in->open = false;
    if (s_used == 0)
        block_down();
    opening_give();
}

#endif
