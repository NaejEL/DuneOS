#pragma once
/* The netconn fields vfs_socket.c reads and the callback it installs. */
#include <stdint.h>

typedef uint16_t u16_t;

#define MEMP_NUM_NETCONN 20

enum netconn_evt {
    NETCONN_EVT_RCVPLUS,
    NETCONN_EVT_RCVMINUS,
    NETCONN_EVT_SENDPLUS,
    NETCONN_EVT_SENDMINUS,
    NETCONN_EVT_ERROR
};

struct netconn;
typedef void (*netconn_callback)(struct netconn *, enum netconn_evt, u16_t len);

struct netconn {
    netconn_callback callback;
    union {
        int   socket;
        void *ptr;
    } callback_arg;
};
