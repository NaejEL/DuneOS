/*
 * termios for /dev/uart* and /dev/ttyUSB0 (POSIX_DEVICE_SPECIFIC), defined
 * inside the app over the TCGETS family of ioctls, as musl does. Nothing here
 * is exported by the kernel: no api table row and no ABI change.
 *
 * The values and the struct are duneos/termios.h's, which is Linux's. See its
 * header for what the driver does with them.
 */

#include <errno.h>
#include <stdint.h>
#include <sys/termios.h>

extern int ioctl(int fd, unsigned long req, ...);

static int speed_ok(speed_t speed)
{
    return speed == B0 || speed == BOTHER || duneos_termios_code_rate(speed) != 0;
}

int tcgetattr(int fd, struct termios *t)
{
    return ioctl(fd, TCGETS, t);
}

int tcsetattr(int fd, int optional_actions, const struct termios *t)
{
    unsigned long req;
    switch (optional_actions) {
    case TCSANOW:   req = TCSETS;  break;
    case TCSADRAIN: req = TCSETSW; break;
    case TCSAFLUSH: req = TCSETSF; break;
    default:
        errno = EINVAL;
        return -1;
    }
    return ioctl(fd, req, (void *)(uintptr_t)t);
}

int tcflush(int fd, int queue_selector)
{
    return ioctl(fd, TCFLSH, (void *)(intptr_t)queue_selector);
}

int tcdrain(int fd)
{
    return ioctl(fd, TCSBRK, (void *)(intptr_t)1);
}

speed_t cfgetospeed(const struct termios *t)
{
    return t->c_cflag & CBAUD;
}

speed_t cfgetispeed(const struct termios *t)
{
    speed_t in = (t->c_cflag & CIBAUD) >> IBSHIFT;
    return in ? in : cfgetospeed(t);
}

int cfsetospeed(struct termios *t, speed_t speed)
{
    if (!speed_ok(speed)) {
        errno = EINVAL;
        return -1;
    }
    t->c_cflag = (t->c_cflag & ~(tcflag_t)CBAUD) | speed;
    if (speed != BOTHER) t->c_ospeed = duneos_termios_code_rate(speed);
    return 0;
}

int cfsetispeed(struct termios *t, speed_t speed)
{
    if (!speed_ok(speed)) {
        errno = EINVAL;
        return -1;
    }
    t->c_cflag &= ~(tcflag_t)CIBAUD;
    if (speed == B0) return 0;

    t->c_cflag |= (speed << IBSHIFT) & CIBAUD;
    if (speed != BOTHER) t->c_ispeed = duneos_termios_code_rate(speed);
    return 0;
}

int cfsetspeed(struct termios *t, speed_t speed)
{
    if (cfsetospeed(t, speed) != 0) return -1;
    t->c_cflag &= ~(tcflag_t)CIBAUD;
    t->c_ispeed = t->c_ospeed;
    return 0;
}

void cfmakeraw(struct termios *t)
{
    t->c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    t->c_oflag &= ~(tcflag_t)OPOST;
    t->c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t->c_cflag &= ~(tcflag_t)(CSIZE | PARENB);
    t->c_cflag |= CS8;
}
