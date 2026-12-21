#include <errno.h>

/*
 * What `socket` answers on a build with no network layer: -1 and EAFNOSUPPORT, so an app that
 * probes the stack (ifconfig) loads and reports nothing instead of being refused at load time.
 * A file of its own so the host suite compiles the same text the kernel does.
 */
int duneos_socket_absent(int domain, int type, int protocol)
{
    (void)domain; (void)type; (void)protocol;
    errno = EAFNOSUPPORT;
    return -1;
}
