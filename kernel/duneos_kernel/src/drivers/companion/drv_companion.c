/*
 * /dev/companion<N> — the firmware facts and the update transport of the chips beside the
 * main one (ADR 076). Mechanism only: which image goes to which chip, and whether, is
 * apps/system/bin/companion's decision (ADR 009). The protocol is companion_core.c; this file
 * is the node, the permission-checked user pointers and one mutex per chip.
 */
#include "board_config.h"

#if !DUNEOS_HAS_COMPANIONS
#error "drv_companion.c is built only for a board that declares `companions:`"
#endif

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "companion_core.h"
#include "duneos/companion.h"
#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"

static const char *TAG = "duneos/drv_companion";

#define COMPANION_DESC(id_, chip_, role_, backend_, image_, version_, max_size_, recovery_) \
    {                                                                  \
        .id = id_, .chip = chip_, .role = role_, .backend = backend_,  \
        .image = image_, .pinned = version_, .max_size = max_size_,    \
        .recovery = recovery_,                                         \
    }

static const companion_desc_t s_descs[DUNEOS_COMPANION_COUNT] = {
    COMPANION_DESC(DUNEOS_COMPANION0_ID, DUNEOS_COMPANION0_CHIP, DUNEOS_COMPANION0_ROLE,
                   DUNEOS_COMPANION0_BACKEND, DUNEOS_COMPANION0_IMAGE, DUNEOS_COMPANION0_VERSION,
                   DUNEOS_COMPANION0_MAX_SIZE, DUNEOS_COMPANION0_RECOVERY),
#if DUNEOS_COMPANION_COUNT > 1
    COMPANION_DESC(DUNEOS_COMPANION1_ID, DUNEOS_COMPANION1_CHIP, DUNEOS_COMPANION1_ROLE,
                   DUNEOS_COMPANION1_BACKEND, DUNEOS_COMPANION1_IMAGE, DUNEOS_COMPANION1_VERSION,
                   DUNEOS_COMPANION1_MAX_SIZE, DUNEOS_COMPANION1_RECOVERY),
#endif
#if DUNEOS_COMPANION_COUNT > 2
    COMPANION_DESC(DUNEOS_COMPANION2_ID, DUNEOS_COMPANION2_CHIP, DUNEOS_COMPANION2_ROLE,
                   DUNEOS_COMPANION2_BACKEND, DUNEOS_COMPANION2_IMAGE, DUNEOS_COMPANION2_VERSION,
                   DUNEOS_COMPANION2_MAX_SIZE, DUNEOS_COMPANION2_RECOVERY),
#endif
#if DUNEOS_COMPANION_COUNT > 3
    COMPANION_DESC(DUNEOS_COMPANION3_ID, DUNEOS_COMPANION3_CHIP, DUNEOS_COMPANION3_ROLE,
                   DUNEOS_COMPANION3_BACKEND, DUNEOS_COMPANION3_IMAGE, DUNEOS_COMPANION3_VERSION,
                   DUNEOS_COMPANION3_MAX_SIZE, DUNEOS_COMPANION3_RECOVERY),
#endif
};

typedef struct {
    duneos_dev_driver_t drv;
    companion_dev_t     dev;
    osal_mutex_t        lock;
    char                name_buf[16];   /* "companionN\0" */
} node_t;

static node_t s_nodes[DUNEOS_COMPANION_COUNT];

static node_t *node_of(duneos_devfd_t *fd)
{
    return &s_nodes[fd->priv[0]];
}

static int fail(int rc)
{
    errno = -rc;
    return -1;
}

static int companion_dev_open(duneos_devfd_t *fd, int flags)
{
    node_t *n = NULL;
    for (unsigned i = 0; i < DUNEOS_COMPANION_COUNT; i++) {
        if (&s_nodes[i].drv == fd->drv) {
            n = &s_nodes[i];
            fd->priv[0] = (uint8_t)i;
        }
    }
    if (!n)
        return fail(-ENODEV);

    osal_mutex_lock(n->lock);
    int rc = companion_open(&n->dev, flags);
    osal_mutex_unlock(n->lock);
    return rc == 0 ? 0 : fail(rc);
}

static int companion_dev_close(duneos_devfd_t *fd)
{
    node_t *n = node_of(fd);
    osal_mutex_lock(n->lock);
    companion_close(&n->dev, fd->oflags);
    osal_mutex_unlock(n->lock);
    return 0;
}

static ssize_t companion_dev_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    if (len && !duneos_supervisor_check_user_ptr(buf, len))
        return fail(-EFAULT);
    node_t *n = node_of(fd);
    osal_mutex_lock(n->lock);
    ssize_t rc = companion_write(&n->dev, buf, len);
    osal_mutex_unlock(n->lock);
    return rc < 0 ? fail((int)rc) : rc;
}

static int companion_dev_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    node_t *n = node_of(fd);
    int rc;

    switch (cmd) {
    case COMPANION_GET_INFO: {
        if (!duneos_supervisor_check_user_ptr(arg, sizeof(companion_info_t)))
            return fail(-EFAULT);
        osal_mutex_lock(n->lock);
        rc = companion_get_info(&n->dev, (companion_info_t *)arg);
        osal_mutex_unlock(n->lock);
        return rc == 0 ? 0 : fail(rc);
    }
    case COMPANION_UPDATE_BEGIN: {
        if (!duneos_supervisor_check_user_ptr(arg, sizeof(uint32_t)))
            return fail(-EFAULT);
        uint32_t size;
        memcpy(&size, arg, sizeof(size));
        osal_mutex_lock(n->lock);
        rc = companion_begin(&n->dev, size);
        osal_mutex_unlock(n->lock);
        if (rc == 0)
            klog_i(TAG, "%s: update begins, %u bytes", n->dev.desc->id, (unsigned)size);
        else
            klog_w(TAG, "%s: update begin refused (%d)", n->dev.desc->id, rc);
        return rc == 0 ? 0 : fail(rc);
    }
    case COMPANION_UPDATE_END:
        osal_mutex_lock(n->lock);
        rc = companion_end(&n->dev);
        osal_mutex_unlock(n->lock);
        if (rc == 0)
            klog_i(TAG, "%s: image written and validated", n->dev.desc->id);
        else
            klog_w(TAG, "%s: update end failed (%d)", n->dev.desc->id, rc);
        return rc == 0 ? 0 : fail(rc);
    case COMPANION_UPDATE_ACTIVATE:
        osal_mutex_lock(n->lock);
        rc = companion_activate(&n->dev);
        osal_mutex_unlock(n->lock);
        if (rc != 0)
            klog_w(TAG, "%s: activate failed (%d)", n->dev.desc->id, rc);
        return rc == 0 ? 0 : fail(rc);
    case COMPANION_UPDATE_ABORT:
        osal_mutex_lock(n->lock);
        rc = companion_abort(&n->dev);
        osal_mutex_unlock(n->lock);
        return rc == 0 ? 0 : fail(rc);
    case COMPANION_RESET:
        osal_mutex_lock(n->lock);
        rc = companion_reset(&n->dev);
        osal_mutex_unlock(n->lock);
        return rc == 0 ? 0 : fail(rc);
    case COMPANION_NOTE: {
        /* fwupd records what it did and why (a forced apply's reason) where a dump of the
         * log will show it: apps have no klog of their own. */
        if (!duneos_supervisor_check_user_ptr(arg, COMPANION_NOTE_MAX))
            return fail(-EFAULT);
        char text[COMPANION_NOTE_MAX];
        memcpy(text, arg, sizeof(text));
        if (!memchr(text, '\0', sizeof(text)))
            return fail(-EINVAL);
        klog_w(TAG, "%s: %s", n->dev.desc->id, text);
        return 0;
    }
    default:
        return fail(-ENOTTY);
    }
}

void drv_companion_register(void)
{
    for (unsigned i = 0; i < DUNEOS_COMPANION_COUNT; i++) {
        node_t *n = &s_nodes[i];

        companion_init(&n->dev, &s_descs[i], i);
        n->lock = osal_mutex_create();
        if (!n->lock) {
            klog_e(TAG, "companion%u: no memory for its lock", i);
            continue;
        }
        snprintf(n->name_buf, sizeof(n->name_buf), "companion%u", i);
        n->drv.name  = n->name_buf;
        n->drv.open  = companion_dev_open;
        n->drv.close = companion_dev_close;
        n->drv.write = companion_dev_write;
        n->drv.ioctl = companion_dev_ioctl;
        if (duneos_dev_register(&n->drv) != 0)
            klog_e(TAG, "%s: duneos_dev_register failed", n->name_buf);
    }
}

DUNEOS_DRIVER_REGISTER(8, drv_companion_register);
