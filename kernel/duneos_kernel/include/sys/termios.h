#pragma once

/*
 * What `#include <termios.h>` reaches in a DuneOS app: PicoLibc's termios.h
 * is only `#include <sys/termios.h>`, and PicoLibc ships no such header. The
 * types and values are DuneOS's own, with Linux's numbers (duneos/termios.h);
 * the functions are defined inside the app by libdune over ioctl().
 */

#include "duneos/termios.h"

#ifdef __cplusplus
extern "C" {
#endif

int tcgetattr(int fd, struct termios *t);
int tcsetattr(int fd, int optional_actions, const struct termios *t);
int tcflush(int fd, int queue_selector);
int tcdrain(int fd);

speed_t cfgetispeed(const struct termios *t);
speed_t cfgetospeed(const struct termios *t);
int     cfsetispeed(struct termios *t, speed_t speed);
int     cfsetospeed(struct termios *t, speed_t speed);
int     cfsetspeed(struct termios *t, speed_t speed);
void    cfmakeraw(struct termios *t);

#ifdef __cplusplus
}
#endif
