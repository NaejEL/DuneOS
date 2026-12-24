#pragma once

/*
 * The client side of wpa_supplicant's control interface. Named deviation from Linux: no
 * /var/run/wpa_supplicant/<if> socket. A request is a line of text sent to the
 * "wpa_supplicant" app's mailbox (64 bytes); a line too long for it, a key among them, goes
 * through /run/wpa_req and the mailbox carries only "CTRL". The daemon answers into
 * /run/wpa_reply, a sequence byte followed by the reply text, which this client waits for.
 *
 * The verbs are wpa_supplicant's (PING, STATUS, SCAN, SCAN_RESULTS, LIST_NETWORKS,
 * ADD_NETWORK, SET_NETWORK, GET_NETWORK, SELECT_NETWORK, ENABLE_NETWORK, DISABLE_NETWORK,
 * REMOVE_NETWORK, SAVE_CONFIG, DISCONNECT, RECONNECT) and DUNEOS_SURVEY_PASSIVE.
 */

#include <stddef.h>

#define WPA_DAEMON_NAME  "wpa_supplicant"
#define WPA_REQ_PATH     "/run/wpa_req"
#define WPA_REPLY_PATH   "/run/wpa_reply"
#define WPA_REPLY_MAX    2800   /* bytes of reply text: DUNEOS_WIFI_SURVEY_MAX rows of SCAN_RESULTS */
#define WPA_CTRL_VERB    "CTRL"
#define WPA_MAILBOX_MAX  59     /* a request this short goes in the mailbox itself */

/* Sends a request and does not wait for the answer. 0, or -ENOENT when the daemon is not
 * running. */
int wpa_client_send(const char *cmd);

/* Sends a request and waits up to timeout_ms for its answer, copied NUL-terminated into
 * reply (cap bytes, cut to fit). 0, -ENOENT when the daemon is not running, -ETIMEDOUT. */
int wpa_client_request(const char *cmd, char *reply, size_t cap, int timeout_ms);

/* The reply now in /run/wpa_reply, NUL-terminated into reply (cap bytes, cut to fit): its
 * sequence byte, or -1 when there is none. A caller that sent a request with
 * wpa_client_send() polls wpa_client_reply_seq() for a change, then reads it with this. */
int wpa_client_reply(char *reply, size_t cap);

/* The reply a request is waiting on: the sequence byte of /run/wpa_reply now (-1 if none). */
int wpa_client_reply_seq(void);
