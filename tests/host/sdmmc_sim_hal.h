#pragma once
/* duneos/hal_sdmmc.h on the simulated controller, the shipped engine between them. One thread: no turns. */
#include "sdmmc_sim.h"
#include "ll_sdmmc_xfer.h"

static ll_sdmmc_t *hx = (ll_sdmmc_t *)(void *)sim_ram;
static uint8_t    *hal_bounce = sim_ram + 16384;
static uint32_t    hal_longest_us[2];
static bool        hal_lines_ok = true;

static bool hal_wait(void *ctx, uint32_t ms)
{
    (void)ctx;
    return sim_until_interrupt(ms) && (ll_sdmmc_isr(hx) & LL_SDMMC_WOKE);
}
static void hal_sync(void *ctx, void *p, size_t n, bool to_dma)
{
    sim_sync(ctx, p, (n + SIM_LINE - 1) / SIM_LINE * SIM_LINE, to_dma);     /* the bounce buffer is whole lines */
}
static const ll_sdmmc_env_t hal_env = { .wait = hal_wait, .sync = hal_sync, .now_us = sim_now_us, .relax = sim_relax };

static void hal_start(void)
{
    sim_start();
    memset(hx, 0, sizeof *hx);
    hx->hw = &sim.hw;
    hx->env = &hal_env;
    hal_longest_us[0] = hal_longest_us[1] = 0;
    if (!ll_sdmmc_init(hx)) sim_viol("the controller does not start");
}

int duneos_hal_sdmmc_open(unsigned slot, const duneos_sdmmc_slot_t *cfg)
{
    hx->allowed[slot] = cfg->allowed;
    ll_sdmmc_set_lines(hx, slot, 1);
    return ll_sdmmc_set_clock(hx, slot, 400) ? 0 : -EIO;
}
void duneos_hal_sdmmc_close(unsigned slot) { (void)ll_sdmmc_set_clock(hx, slot, 0); }
int duneos_hal_sdmmc_set_khz(unsigned slot, uint32_t khz) { return ll_sdmmc_set_clock(hx, slot, khz) ? (int)hx->khz[slot] : -EIO; }
int duneos_hal_sdmmc_set_lines(unsigned slot, unsigned lines) { ll_sdmmc_set_lines(hx, slot, lines); return hal_lines_ok ? 0 : -EINVAL; }

bool duneos_hal_sdmmc_direct(const void *p, size_t n)
{
    uintptr_t a = (uintptr_t)p, base = (uintptr_t)sim_ram;
    return a >= base && a + n <= base + SIM_RAM && a % SIM_LINE == 0 && n % SIM_LINE == 0;
}

int duneos_hal_sdmmc_transfer(unsigned slot, duneos_sdmmc_xfer_t *t)
{
    size_t   n = t->data ? (size_t)t->blocks * t->blklen : 0;
    uint8_t *data = t->data;
    bool     bounced = data && !duneos_hal_sdmmc_direct(data, n);
    if (bounced && n > DUNEOS_SDMMC_BOUNCE) return -EINVAL;
    if (bounced) {
        if (t->write) memcpy(hal_bounce, data, n);
        t->data = hal_bounce;
    }
    uint64_t t0 = sim.ns;
    int rc = ll_sdmmc_do(hx, slot, t);
    uint32_t us = (uint32_t)((sim.ns - t0) / 1000u);
    if (us > hal_longest_us[slot]) hal_longest_us[slot] = us;
    if (bounced) {
        if (!t->write && rc == 0) memcpy(data, hal_bounce, n);
        t->data = data;
    }
    return rc;
}
