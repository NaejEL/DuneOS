/*
 * The SDIO transport of the WiFi companion (hosted_sdio.c, the shipped source) on a fake of ESP-IDF's SDMMC
 * driver: the reset's order, whole blocks, and above all its interrupt task, which must never reach
 * ESP-IDF's limit (an error line each time) nor be inside the driver when the slot is taken down.
 */
#include "driver/sdmmc_host.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "esp_log.h"
#include "net/hosted/hal_wifi_hosted.h"
#include "sdmmc_cmd.h"
#include "tassert.h"

#include <errno.h>
#include <stdatomic.h>
#include <string.h>

static char        s_trace[2048];
static osal_sem_t  s_line;                      /* DAT1 low */
static atomic_int  s_waiting, s_limits, s_wakes, s_inits, s_deinits_under_a_wait;
static int         s_fail_inits;
static bool        s_slot, s_ready;
static uint32_t    s_addr, s_fn0[0x120];
static size_t      s_n;
static int         s_level[2] = { 3, 3 };

static void trace(const char *what) { if (strlen(s_trace) + strlen(what) + 2 < sizeof s_trace) { strcat(s_trace, what); strcat(s_trace, " "); } }

void klog_write(char l, const char *t, const char *f, ...) { (void)l; (void)t; (void)f; }
void hosted_wake(void) { atomic_fetch_add(&s_wakes, 1); }

int duneos_hal_gpio_set_dir(int pin, duneos_gpio_dir_t d) { CHECK_INT(pin, 54); CHECK_INT(d, DUNEOS_GPIO_DIR_OUTPUT); trace("out"); return 0; }
int duneos_hal_gpio_set_level(int pin, int v) { CHECK_INT(pin, 54); trace(v ? "high" : "low"); return 0; }

void esp_log_level_set(const char *tag, esp_log_level_t l) { s_level[strcmp(tag, "SD_HOST") != 0] = l; }
esp_log_level_t esp_log_level_get(const char *tag) { return s_level[strcmp(tag, "SD_HOST") != 0]; }

esp_err_t sdmmc_host_init(void) { return s_slot ? ESP_ERR_INVALID_STATE : ESP_OK; }
esp_err_t sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *c)
{
    CHECK_INT(slot, 1); CHECK_INT(c->width, 4); CHECK_INT(c->d1, 15); CHECK(!s_slot);
    s_slot = true; trace("slot");
    return ESP_OK;
}
esp_err_t sdmmc_host_deinit_slot(int slot)
{
    (void)slot;
    if (atomic_load(&s_waiting)) atomic_fetch_add(&s_deinits_under_a_wait, 1);
    CHECK_INT(s_level[0], ESP_LOG_NONE);
    s_slot = false; trace("noslot");
    return ESP_OK;
}
esp_err_t sdmmc_card_init(const sdmmc_host_t *h, sdmmc_card_t *c)
{
    CHECK(s_slot); CHECK_INT(h->max_freq_khz, 40000); CHECK(h->dma_aligned_buffer != NULL); CHECK_INT(atomic_load(&s_waiting), 0);
    atomic_fetch_add(&s_inits, 1); trace("card");
    if (s_fail_inits) { s_fail_inits--; return ESP_ERR_TIMEOUT; }
    *c = (sdmmc_card_t){ .host = *h, .real_freq_khz = 40000, .log_bus_width = 2 };
    s_ready = false;
    return ESP_OK;
}
esp_err_t sdmmc_io_read_byte(sdmmc_card_t *c, uint32_t fn, uint32_t reg, uint8_t *out)
{
    (void)c; (void)fn; CHECK_INT(reg, 3);
    *out = s_ready ? 2 : 0; s_ready = true;
    return ESP_OK;
}
esp_err_t sdmmc_io_write_byte(sdmmc_card_t *c, uint32_t fn, uint32_t reg, uint8_t in, uint8_t *out)
{
    (void)c; (void)out;
    if (fn == 0) s_fn0[reg] = in;
    return ESP_OK;
}
esp_err_t sdmmc_io_read_bytes(sdmmc_card_t *c, uint32_t fn, uint32_t a, void *d, size_t n) { (void)c; (void)d; CHECK_INT(fn, 1); s_addr = a; s_n = n; return ESP_OK; }
esp_err_t sdmmc_io_write_bytes(sdmmc_card_t *c, uint32_t fn, uint32_t a, const void *d, size_t n) { (void)d; return sdmmc_io_read_bytes(c, fn, a, NULL, n); }
esp_err_t sdmmc_io_read_blocks(sdmmc_card_t *c, uint32_t fn, uint32_t a, void *d, size_t n) { CHECK_INT(n % 512, 0); return sdmmc_io_read_bytes(c, fn, a, d, n); }
esp_err_t sdmmc_io_write_blocks(sdmmc_card_t *c, uint32_t fn, uint32_t a, const void *d, size_t n) { CHECK_INT(n % 512, 0); return sdmmc_io_write_bytes(c, fn, a, d, n); }
esp_err_t sdmmc_io_wait_int(sdmmc_card_t *c, uint32_t ticks)
{
    (void)c;
    if (ticks != osal_ms_to_ticks(OSAL_WAIT_FOREVER)) atomic_fetch_add(&s_limits, 1);
    atomic_store(&s_waiting, 1);
    int rc = osal_sem_take(s_line, ticks);
    atomic_store(&s_waiting, 0);
    return rc == 0 ? ESP_OK : ESP_ERR_TIMEOUT;
}

static bool soon(atomic_int *what, int n)
{
    for (int i = 0; i < 1000 && atomic_load(what) < n; i++) osal_delay_ms(1);
    return atomic_load(what) >= n;
}

int main(void)
{
    const hosted_port_t *p = &hosted_port;
    s_line = osal_sem_create_binary();

    uint32_t t0 = osal_uptime_ms();
    CHECK_INT(p->reset(NULL), 0);
    CHECK(osal_uptime_ms() - t0 <= HOSTED_RESET_MS);
    CHECK_STR(s_trace, "slot out high low high card ");         /* esp_hosted's order */
    CHECK_INT(s_fn0[0x02], 2);
    CHECK_INT(s_fn0[0x04], 3);
    CHECK_INT(s_fn0[0x10] | s_fn0[0x11] << 8, 512);
    CHECK_INT(s_fn0[0x110] | s_fn0[0x111] << 8, 512);
    CHECK_INT(s_level[0], 3);
    CHECK_INT(s_level[1], 3);

    uint8_t b[4096];
    CHECK_INT(p->bus.data_read(NULL, 0x1f7dd, b, 35), 0);
    CHECK(s_addr == 0x1f7dd && s_n == 512);
    CHECK_INT(p->bus.data_write(NULL, 0x1f200, b, 1536), 0);
    CHECK(s_addr == 0x1f200 && s_n == 1536);
    CHECK_INT(p->bus.reg_read(NULL, 0x3ff55050, b, 20), 0);
    CHECK(s_addr == 0x50 && s_n == 20);

    /* not armed: not in the driver; armed: one wait, however long, and one wake for one interrupt */
    osal_delay_ms(30);
    CHECK_INT(atomic_load(&s_waiting), 0);
    p->arm(NULL);
    CHECK(soon(&s_waiting, 1));
    osal_delay_ms(400);
    CHECK_INT(atomic_load(&s_limits), 0);
    CHECK_INT(atomic_load(&s_wakes), 0);
    osal_sem_give(s_line);
    CHECK(soon(&s_wakes, 1));
    osal_delay_ms(30);
    CHECK_INT(atomic_load(&s_waiting), 0);

    /* a reset while it waits, twice, the second with a companion that takes three tries */
    for (int i = 0; i < 2; i++) {
        p->arm(NULL);
        CHECK(soon(&s_waiting, 1));
        s_trace[0] = '\0';
        s_fail_inits = i * 2;
        /* the fake cannot see its own death: the wait is over once its task is gone */
        atomic_store(&s_waiting, 0);
        CHECK_INT(p->reset(NULL), 0);
        /* the direction of the reset line was set by the first reset of all: the driver reserves the pad once */
        CHECK_STR(s_trace, i ? "noslot slot high low high card noslot slot card noslot slot card "
                             : "noslot slot high low high card ");
        CHECK_INT(atomic_load(&s_waiting), 0);
        int w = atomic_load(&s_wakes);
        p->arm(NULL);
        CHECK(soon(&s_waiting, 1));
        osal_sem_give(s_line);
        CHECK(soon(&s_wakes, w + 1));                           /* one task waits, not two */
        osal_delay_ms(30);
        CHECK_INT(atomic_load(&s_wakes), w + 1);
    }

    /* nobody there */
    s_fail_inits = 1000;
    t0 = osal_uptime_ms();
    CHECK_INT(p->reset(NULL), -ETIMEDOUT);
    CHECK(osal_uptime_ms() - t0 <= HOSTED_RESET_MS);
    p->arm(NULL);                                               /* no task: nothing waits */
    osal_delay_ms(30);
    CHECK_INT(atomic_load(&s_waiting), 0);
    s_fail_inits = 0;
    s_trace[0] = '\0';
    CHECK_INT(p->reset(NULL), 0);
    /* a reset that failed may mean the line was made an input: the next one asks its direction again */
    CHECK_STR(s_trace, "noslot slot out high low high card ");
    osal_delay_ms(30);
    CHECK_INT(atomic_load(&s_waiting), 0);                      /* what was armed then is forgotten */
    CHECK_INT(atomic_load(&s_limits), 0);
    CHECK_INT(atomic_load(&s_deinits_under_a_wait), 0);
    return t_report("test_hosted_sdio");
}
