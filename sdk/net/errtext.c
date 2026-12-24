#include "duneos/errname.h"

#include <errno.h>
#include <stddef.h>

/* Kept apart from errname.c: only the tools that print a sentence carry the text. */
static const struct {
    int         err;
    const char *text;
} s_texts[] = {
    { EPERM, "Operation not permitted" },
    { ENOENT, "No such file or directory" },
    { EIO, "Input/output error" },
    { ENOMEM, "Out of memory" },
    { EACCES, "Permission denied" },
    { EBUSY, "Device or resource busy" },
    { EEXIST, "File exists" },
    { ENODEV, "No such device" },
    { EINVAL, "Invalid argument" },
    { ENOSPC, "No space left on device" },
    { ENOTSUP, "Operation not supported" },
    { EADDRINUSE, "Address already in use" },
    { EADDRNOTAVAIL, "Cannot assign requested address" },
    { ENETDOWN, "Network is down" },
    { ENETUNREACH, "Network is unreachable" },
    { ECANCELED, "Operation canceled" },
    { ETIMEDOUT, "Connection timed out" },
    { ECONNREFUSED, "Connection refused" },
    { EHOSTUNREACH, "No route to host" },
    { EAFNOSUPPORT, "Address family not supported by protocol" },
    { EFAULT, "Bad address" },
    { E2BIG, "Argument list too long" },
    { EPROTO, "Protocol error" },
    { EAGAIN, "Resource temporarily unavailable" },
    { ESRCH, "No such process" },
    { ENOTTY, "Inappropriate ioctl for device" },
    { ECONNRESET, "Connection reset by peer" },
    { ECONNABORTED, "Software caused connection abort" },
    { ENOTCONN, "Transport endpoint is not connected" },
    { EISCONN, "Transport endpoint is already connected" },
    { EINPROGRESS, "Operation now in progress" },
    { EALREADY, "Operation already in progress" },
    { EINTR, "Interrupted system call" },
    { EPIPE, "Broken pipe" },
    { EBADF, "Bad file descriptor" },
    { EMFILE, "Too many open files" },
    { ENFILE, "Too many open files in system" },
    { ENOBUFS, "No buffer space available" },
    { ENOTSOCK, "Socket operation on non-socket" },
    { EMSGSIZE, "Message too long" },
    { EPROTONOSUPPORT, "Protocol not supported" },
    { EOPNOTSUPP, "Operation not supported" },
    { EDESTADDRREQ, "Destination address required" },
    { ENETRESET, "Network dropped connection on reset" },
    { EHOSTDOWN, "Host is down" },
    { EPROTOTYPE, "Protocol wrong type for socket" },
    { ENOPROTOOPT, "Protocol not available" },
    { EDOM, "Numerical argument out of domain" },
    { ENXIO, "No such device or address" },
};

const char *net_errtext(int err)
{
    if (err < 0) err = -err;
    for (size_t i = 0; i < sizeof(s_texts) / sizeof(s_texts[0]); i++) {
        if (s_texts[i].err == err) return s_texts[i].text;
    }
    return "Input/output error";
}
