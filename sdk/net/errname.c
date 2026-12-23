#include "duneos/errname.h"

#include <errno.h>
#include <string.h>

static const struct {
    int         err;
    const char *name;
} s_names[] = {
    { EPERM, "EPERM" },           { ENOENT, "ENOENT" },         { EIO, "EIO" },
    { ENOMEM, "ENOMEM" },         { EACCES, "EACCES" },         { EBUSY, "EBUSY" },
    { EEXIST, "EEXIST" },         { ENODEV, "ENODEV" },         { EINVAL, "EINVAL" },
    { ENOSPC, "ENOSPC" },         { ENOTSUP, "ENOTSUP" },       { EADDRINUSE, "EADDRINUSE" },
    { EADDRNOTAVAIL, "EADDRNOTAVAIL" }, { ENETDOWN, "ENETDOWN" }, { ENETUNREACH, "ENETUNREACH" },
    { ECANCELED, "ECANCELED" },   { ETIMEDOUT, "ETIMEDOUT" },   { ECONNREFUSED, "ECONNREFUSED" },
    { EHOSTUNREACH, "EHOSTUNREACH" }, { EAFNOSUPPORT, "EAFNOSUPPORT" }, { EFAULT, "EFAULT" },
    { E2BIG, "E2BIG" },           { EPROTO, "EPROTO" },         { EAGAIN, "EAGAIN" },
    { ESRCH, "ESRCH" },           { ENOTTY, "ENOTTY" },
};

const char *net_errname(int err)
{
    if (err < 0) err = -err;
    for (size_t i = 0; i < sizeof(s_names) / sizeof(s_names[0]); i++) {
        if (s_names[i].err == err) return s_names[i].name;
    }
    return "EIO";
}

int net_errno_of(const char *name)
{
    for (size_t i = 0; i < sizeof(s_names) / sizeof(s_names[0]); i++) {
        if (strcmp(s_names[i].name, name) == 0) return s_names[i].err;
    }
    return 0;
}
