/* Host stand-in for duneos/socket.h: the host's own socket headers, so the SDK's socket
 * code (sdk/net/httpd.c, httpc.c) compiles unchanged against loopback sockets. */
#ifndef HOST_STUB_DUNEOS_SOCKET_H
#define HOST_STUB_DUNEOS_SOCKET_H

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#endif
