#include "duneos/msc_guard.h"

#include <errno.h>

int32_t duneos_msc_guarded_io(const duneos_msc_ops_t *ops, bool is_write,
                              uint32_t bytes, duneos_msc_sense_t *sense)
{
    if (!ops->lock(ops->ctx, DUNEOS_MSC_BUS_WAIT_MS)) {
        sense->key  = DUNEOS_SCSI_SENSE_NOT_READY;
        sense->asc  = DUNEOS_SCSI_ASC_NOT_READY;
        sense->ascq = 0;
        return -1;
    }

    int err = ops->io(ops->ctx);
    ops->unlock(ops->ctx);

    if (err != 0) {
        sense->key  = DUNEOS_SCSI_SENSE_MEDIUM_ERROR;
        sense->asc  = is_write ? DUNEOS_SCSI_ASC_WRITE_ERROR
                               : DUNEOS_SCSI_ASC_READ_ERROR;
        sense->ascq = 0;
        return -1;
    }
    return (int32_t)bytes;
}

void duneos_msc_host_event(duneos_msc_host_t *h, duneos_msc_event_t ev)
{
    h->owned = (ev == DUNEOS_MSC_EV_SECTOR_IO);
}

bool duneos_msc_host_owns(const duneos_msc_host_t *h)
{
    return h->owned;
}

bool duneos_msc_path_on_sd(const char *path)
{
    return path && path[0] == '/' && path[1] == 's' && path[2] == 'd' &&
           (path[3] == '\0' || path[3] == '/');
}

int duneos_msc_path_gate(const char *path, bool host_owns_medium)
{
    return host_owns_medium && duneos_msc_path_on_sd(path) ? -EBUSY : 0;
}
