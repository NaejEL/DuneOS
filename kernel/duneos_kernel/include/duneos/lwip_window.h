#pragma once

/* The bytes read from a TCP socket that lwIP's thread has not been told of: lwip_window.c. */

struct netconn;
struct tcp_pcb;

/* A socket was made or accepted (vfs/vfs_socket.c). */
void duneos_window_new(struct netconn *conn);

/* On lwIP's thread, data came in for a socket (vfs/vfs_socket.c). */
void duneos_window_data(struct netconn *conn);

/* On lwIP's thread, before it looks at a segment: lwIP includes this file for its hooks. */
void duneos_window_segment(struct tcp_pcb *pcb);
#define LWIP_HOOK_TCP_INPACKET_PCB(pcb, hdr, optlen, opt1len, opt2, p) (duneos_window_segment(pcb), ERR_OK)
