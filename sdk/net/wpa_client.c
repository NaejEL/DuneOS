#include "duneos/wpa_client.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include "duneos/libdune.h"

extern int usleep(unsigned int usec);

static void wipe(void *buf, size_t len)
{
    volatile unsigned char *p = buf;
    for (size_t i = 0; i < len; i++) p[i] = 0;
}

int wpa_client_reply_seq(void)
{
    int fd = open(WPA_REPLY_PATH, O_RDONLY);
    if (fd < 0) return -1;
    uint8_t b;
    int n = (int)read(fd, &b, 1);
    close(fd);
    return n == 1 ? (int)b : -1;
}

int wpa_client_reply(char *reply, size_t cap)
{
    if (cap == 0) return -1;
    reply[0] = '\0';
    int fd = open(WPA_REPLY_PATH, O_RDONLY);
    if (fd < 0) return -1;
    uint8_t buf[WPA_REPLY_MAX + 1];
    int n = (int)read(fd, buf, sizeof buf);
    close(fd);
    if (n < 1) return -1;
    size_t len = (size_t)(n - 1);
    if (len >= cap) len = cap - 1;
    memcpy(reply, buf + 1, len);
    reply[len] = '\0';
    int seq = (int)buf[0];
    wipe(buf, sizeof buf);
    return seq;
}

static int post(const char *cmd)
{
    size_t len = strlen(cmd);
    if (len <= WPA_MAILBOX_MAX)
        return duneos_send(WPA_DAEMON_NAME, cmd, len + 1) < 0 ? -ENOENT : 0;

    int fd = open(WPA_REQ_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -EIO;
    ssize_t w = write(fd, cmd, len);
    close(fd);
    if (w != (ssize_t)len) return -EIO;
    return duneos_send(WPA_DAEMON_NAME, WPA_CTRL_VERB, sizeof(WPA_CTRL_VERB)) < 0 ? -ENOENT : 0;
}

int wpa_client_send(const char *cmd)
{
    return post(cmd);
}

int wpa_client_request(const char *cmd, char *reply, size_t cap, int timeout_ms)
{
    if (cap == 0) return -EINVAL;
    reply[0] = '\0';
    int before = wpa_client_reply_seq();
    int rc = post(cmd);
    if (rc != 0) return rc;

    for (int waited = 0; waited <= timeout_ms; waited += 100) {
        int seq = wpa_client_reply(reply, cap);
        if (seq >= 0 && seq != before) return 0;
        usleep(100 * 1000);
    }
    reply[0] = '\0';
    return -ETIMEDOUT;
}
