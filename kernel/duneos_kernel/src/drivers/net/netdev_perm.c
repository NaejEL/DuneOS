/*
 * Call-time permission for the interface-changing ioctls (DUNEOS_PERM_NET_ADMIN,
 * ADR 079), judged on whoever the supervisor says the calling task acts for. Kept
 * apart from supervisor.c so tests/host/test_supervisor_perm.c compiles it as
 * shipped; the attribution rule is duneos_supervisor_current_owner().
 */

#include "duneos/supervisor.h"

#include "duneos/fs_perm.h"
#include "duneos/klog.h"

#include <errno.h>

#define TAG "duneos/supervisor"

int duneos_supervisor_perm_permit(uint32_t perm, const char *what)
{
    uint32_t    perms;
    const char *name;
    int owned = duneos_supervisor_current_owner(&perms, &name);
    uint32_t missing = perm & ~perms;
    if (missing == 0) return 0;

    char bits[48];
    duneos_perm_names(missing, bits, sizeof(bits));
    klog_w(TAG, "%s '%s': %s denied, no %s",
           owned == 0 ? "app" : "unattributed task", name ? name : "?",
           what ? what : "call", bits);
    return -EPERM;
}
