/*
 * Read-out of the ESP32-P4's supply outputs (chosen at configure time with the chip probe, see arch.cmake): never
 * in a shipped image. It stands in front of the driver, ESP-IDF's or ll_ldo.c, and notes every request with the
 * registers of the four outputs before and after it. The first note is what the boot loader left. It writes nothing.
 */
#include <stdint.h>

#include "duneos/driver_init.h"
#include "duneos/klog.h"
#include "esp_ldo_regulator.h"
#include "esp_rom_spiflash.h"
#include "ll_idf.h"
#include "soc/efuse_struct.h"
#include "soc/pmu_struct.h"

static const char *TAG = "duneos/ldo_probe";

/* The driver behind this file. */
#if HAL_LDO_PROBE_LL
#define BACKEND "ll"
#define DRIVER(name) ll_probed_##name
#else
#define BACKEND "idf"
#define DRIVER(name) __real_esp_ldo_##name
#endif
esp_err_t DRIVER(acquire_channel)(const esp_ldo_channel_config_t *c, esp_ldo_channel_handle_t *out);
esp_err_t DRIVER(release_channel)(esp_ldo_channel_handle_t h);
esp_err_t DRIVER(channel_adjust_voltage)(esp_ldo_channel_handle_t h, int mv);

#define OUTPUTS 4
#define NOTES   10

typedef struct {
    uint32_t ctrl[OUTPUTS], ana[OUTPUTS], active;
} regs_t;

static struct {
    const char *what;
    uintptr_t   caller;
    int         id, mv, rc;
    uint32_t    flags;
    regs_t      before, after;
} s_note[NOTES];
static uint32_t s_notes;

static void regs_read(regs_t *r)
{
    static const uint8_t block[OUTPUTS] = { 0, 3, 1, 4 };
    for (int i = 0; i < OUTPUTS; i++) {
        r->ctrl[i] = PMU.ext_ldo[block[i]].pmu_ext_ldo.val;
        r->ana[i] = PMU.ext_ldo[block[i]].pmu_ext_ldo_ana.val;
    }
    r->active = PMU.hp_sys[0].regulator0.val;
}

static uint32_t note_begin(const char *what, uintptr_t caller, int id, int mv, uint32_t flags)
{
    uint32_t n = __atomic_fetch_add(&s_notes, 1, __ATOMIC_RELAXED);
    if (n < NOTES) {
        s_note[n].what = what;
        s_note[n].caller = caller;
        s_note[n].id = id;
        s_note[n].mv = mv;
        s_note[n].flags = flags;
        regs_read(&s_note[n].before);
    }
    return n;
}

static esp_err_t note_end(uint32_t n, esp_err_t rc)
{
    if (n < NOTES) {
        regs_read(&s_note[n].after);
        s_note[n].rc = rc;
    }
    return rc;
}

#define CALLER() ((uintptr_t)__builtin_return_address(0))

esp_err_t __wrap_esp_ldo_acquire_channel(const esp_ldo_channel_config_t *c, esp_ldo_channel_handle_t *out)
{
    uint32_t n = note_begin("acquire", CALLER(), c ? c->chan_id : -1, c ? c->voltage_mv : -1,
                            c ? c->flags.adjustable | c->flags.owned_by_hw << 1 : 0);
    return note_end(n, DRIVER(acquire_channel)(c, out));
}

esp_err_t __wrap_esp_ldo_release_channel(esp_ldo_channel_handle_t h)
{
    return note_end(note_begin("release", CALLER(), 0, 0, 0), DRIVER(release_channel)(h));
}

esp_err_t __wrap_esp_ldo_channel_adjust_voltage(esp_ldo_channel_handle_t h, int mv)
{
    return note_end(note_begin("adjust", CALLER(), 0, mv, 0), DRIVER(channel_adjust_voltage)(h, mv));
}

static void regs_print(const char *when, const regs_t *r)
{
    klog_i(TAG, "  %s vo1 %08x %08x vo2 %08x %08x vo3 %08x %08x vo4 %08x %08x active %08x", when,
           (unsigned)r->ctrl[0], (unsigned)r->ana[0], (unsigned)r->ctrl[1], (unsigned)r->ana[1], (unsigned)r->ctrl[2],
           (unsigned)r->ana[2], (unsigned)r->ctrl[3], (unsigned)r->ana[3], (unsigned)r->active);
}

static void ldo_probe_run(void)
{
    regs_t now;
    regs_read(&now);
    klog_i(TAG, "backend=%s, esp-idf 6.1.1, calibration %08x %08x %08x, %u requests", BACKEND,
           (unsigned)EFUSE.rd_mac_sys_2.val, (unsigned)EFUSE.rd_mac_sys_3.val, (unsigned)EFUSE.rd_mac_sys_4.val,
           (unsigned)s_notes);
    /* Who holds the rail bit of an output its register does not (bit 7 clear): 0 a constant 1, 2 the register. */
    klog_i(TAG, "rail bit by efuse: %u %u %u %u, flash chip %06x", (unsigned)EFUSE.rd_repeat_data4.pxa0_tieh_sel_0,
           (unsigned)EFUSE.rd_repeat_data4.pxa0_tieh_sel_1, (unsigned)EFUSE.rd_repeat_data4.pxa0_tieh_sel_2,
           (unsigned)EFUSE.rd_repeat_data4.pxa0_tieh_sel_3,
           (unsigned)g_rom_flashchip.device_id);
    for (uint32_t n = 0; n < s_notes && n < NOTES; n++) {
        klog_i(TAG, "%u %s output %d, %d mV, flags %x, from %08x: %d", (unsigned)n, s_note[n].what, s_note[n].id,
               s_note[n].mv, (unsigned)s_note[n].flags, (unsigned)s_note[n].caller, s_note[n].rc);
        regs_print("before", &s_note[n].before);
        regs_print("after ", &s_note[n].after);
    }
    regs_print("now   ", &now);
}

DUNEOS_DRIVER_REGISTER(9, ldo_probe_run);
