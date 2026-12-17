/*
 * libdune_net.c — the two <netdb.h> / <arpa/inet.h> functions that need no
 * kernel state: gai_strerror() and inet_ntoa(). They run inside the app, over
 * what the socket export block already provides.
 */

#include <duneos/socket.h>

const char *gai_strerror(int errcode)
{
    switch (errcode) {
    case 0:           return "Success";
    case EAI_NONAME:  return "Name or service not known";
    case EAI_SERVICE: return "Service not supported for socket type";
    case EAI_FAIL:    return "Non-recoverable failure in name resolution";
    case EAI_MEMORY:  return "Memory allocation failure";
    case EAI_FAMILY:  return "Address family not supported";
    default:          return "Unknown resolver error";
    }
}

/* One buffer per app, as POSIX allows: the result is overwritten by the next
 * call. It goes through inet_ntop, which takes the address by pointer: the
 * exported inet_ntoa_r is lwIP's ip4addr_ntoa_r, whose first parameter is a
 * pointer, not the struct <duneos/socket.h> declares it with. */
char *inet_ntoa(struct in_addr in)
{
    static char buf[INET_ADDRSTRLEN];
    if (!inet_ntop(AF_INET, &in, buf, sizeof(buf))) buf[0] = '\0';
    return buf;
}
