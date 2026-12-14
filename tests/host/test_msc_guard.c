/*
 * kernel/duneos_kernel/src/drivers/usb/msc_guard.c — USB-04, compiled from the
 * shipped source with an injected bus lock and an injected SD transfer.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/msc_guard.h"
#include "tassert.h"

typedef struct {
    bool     grant;
    int      lock_calls;
    uint32_t lock_timeout_ms;
    int      unlock_calls;
    int      io_calls;
    int      io_result;
} fake_t;

static bool fake_lock(void *ctx, uint32_t timeout_ms)
{
    fake_t *f = ctx;
    f->lock_calls++;
    f->lock_timeout_ms = timeout_ms;
    return f->grant;
}

static void fake_unlock(void *ctx)
{
    ((fake_t *)ctx)->unlock_calls++;
}

static int fake_io(void *ctx)
{
    fake_t *f = ctx;
    f->io_calls++;
    return f->io_result;
}

static duneos_msc_ops_t ops_for(fake_t *f)
{
    duneos_msc_ops_t o = { fake_lock, fake_unlock, fake_io, f };
    return o;
}

static void test_lock_available_runs_the_transfer_once(void)
{
    fake_t f = { .grant = true, .io_result = 0 };
    duneos_msc_ops_t o = ops_for(&f);
    duneos_msc_sense_t s = {0};

    CHECK_INT(duneos_msc_guarded_io(&o, false, 512, &s), 512);
    CHECK_INT(f.io_calls, 1);
    CHECK_INT(f.lock_calls, 1);
    CHECK_INT(f.unlock_calls, 1);

    CHECK_INT(duneos_msc_guarded_io(&o, true, 1024, &s), 1024);
    CHECK_INT(f.io_calls, 2);
}

static void test_lock_timeout_never_calls_the_transfer(void)
{
    fake_t f = { .grant = false };
    duneos_msc_ops_t o = ops_for(&f);
    duneos_msc_sense_t s = {0};

    CHECK_INT(duneos_msc_guarded_io(&o, false, 512, &s), -1);
    CHECK_INT(f.io_calls, 0);
    CHECK_INT(f.unlock_calls, 0);
    CHECK_INT(s.key, 0x02);
    CHECK_INT(s.asc, 0x04);

    CHECK_INT(duneos_msc_guarded_io(&o, true, 512, &s), -1);
    CHECK_INT(f.io_calls, 0);
    CHECK_INT(s.key, DUNEOS_SCSI_SENSE_NOT_READY);
}

static void test_io_error_is_a_medium_error_and_is_not_retried(void)
{
    fake_t f = { .grant = true, .io_result = -5 };
    duneos_msc_ops_t o = ops_for(&f);
    duneos_msc_sense_t s = {0};

    CHECK_INT(duneos_msc_guarded_io(&o, false, 512, &s), -1);
    CHECK_INT(f.io_calls, 1);
    CHECK_INT(f.unlock_calls, 1);
    CHECK_INT(s.key, 0x03);
    CHECK_INT(s.asc, DUNEOS_SCSI_ASC_READ_ERROR);

    CHECK_INT(duneos_msc_guarded_io(&o, true, 512, &s), -1);
    CHECK_INT(f.io_calls, 2);
    CHECK_INT(s.key, 0x03);
    CHECK_INT(s.asc, DUNEOS_SCSI_ASC_WRITE_ERROR);
}

static void test_the_bound_is_the_named_constant(void)
{
    fake_t f = { .grant = true };
    duneos_msc_ops_t o = ops_for(&f);
    duneos_msc_sense_t s = {0};

    duneos_msc_guarded_io(&o, false, 512, &s);
    CHECK_INT(f.lock_timeout_ms, DUNEOS_MSC_BUS_WAIT_MS);
    CHECK_INT(DUNEOS_MSC_BUS_WAIT_MS, 1000);
}

static void test_sd_is_ebusy_while_the_host_owns_the_medium(void)
{
    CHECK_INT(duneos_msc_path_gate("/sd", true), -EBUSY);
    CHECK_INT(duneos_msc_path_gate("/sd/apps/x.dap", true), -EBUSY);
    CHECK_INT(duneos_msc_path_gate("/sd/", true), -EBUSY);
}

static void test_sd_is_normal_when_the_medium_is_not_exposed(void)
{
    CHECK_INT(duneos_msc_path_gate("/sd", false), 0);
    CHECK_INT(duneos_msc_path_gate("/sd/apps/x.dap", false), 0);
}

static void test_other_paths_are_never_gated(void)
{
    CHECK_INT(duneos_msc_path_gate("/bin/ls.dap", true), 0);
    CHECK_INT(duneos_msc_path_gate("/tmp/sd/x", true), 0);
    CHECK_INT(duneos_msc_path_gate("/sdx/y", true), 0);
    CHECK_INT(duneos_msc_path_gate("/s", true), 0);
    CHECK_INT(duneos_msc_path_gate("", true), 0);
    CHECK_INT(duneos_msc_path_gate(NULL, true), 0);
}

static void test_a_plugged_cable_alone_does_not_take_the_medium(void)
{
    duneos_msc_host_t h = {0};
    CHECK_INT(duneos_msc_host_owns(&h), 0);
}

static void test_first_sector_transfer_takes_the_medium(void)
{
    duneos_msc_host_t h = {0};
    duneos_msc_host_event(&h, DUNEOS_MSC_EV_SECTOR_IO);
    CHECK_INT(duneos_msc_host_owns(&h), 1);
    duneos_msc_host_event(&h, DUNEOS_MSC_EV_SECTOR_IO);
    CHECK_INT(duneos_msc_host_owns(&h), 1);
}

static void test_detach_gives_the_medium_back(void)
{
    duneos_msc_host_t h = {0};
    duneos_msc_host_event(&h, DUNEOS_MSC_EV_SECTOR_IO);
    duneos_msc_host_event(&h, DUNEOS_MSC_EV_DETACH);
    CHECK_INT(duneos_msc_host_owns(&h), 0);

    duneos_msc_host_event(&h, DUNEOS_MSC_EV_SECTOR_IO);
    CHECK_INT(duneos_msc_host_owns(&h), 1);
}

int main(void)
{
    test_a_plugged_cable_alone_does_not_take_the_medium();
    test_first_sector_transfer_takes_the_medium();
    test_detach_gives_the_medium_back();
    test_lock_available_runs_the_transfer_once();
    test_lock_timeout_never_calls_the_transfer();
    test_io_error_is_a_medium_error_and_is_not_retried();
    test_the_bound_is_the_named_constant();
    test_sd_is_ebusy_while_the_host_owns_the_medium();
    test_sd_is_normal_when_the_medium_is_not_exposed();
    test_other_paths_are_never_gated();
    return t_report("test_msc_guard");
}
