#pragma once

/*
 * DuneOS terminal interface for /dev/uart* and /dev/ttyGS0, copied from Linux
 * (ADR 019): struct termios, the c_iflag/c_oflag/c_cflag/c_lflag bits, the
 * speed codes and the TCGETS family of ioctls, all with Linux's values.
 *
 * The kernel's drivers and libdune include this one header, so the two cannot
 * disagree. It is deliberately not ESP-IDF's <sys/termios.h>, whose values
 * differ (B115200 is 17 there, 010002 here); nothing in the kernel includes
 * that one for these ioctls.
 *
 *   int fd = open("/dev/uart1", O_RDWR);
 *   struct termios t;
 *   tcgetattr(fd, &t);
 *   cfmakeraw(&t);
 *   cfsetspeed(&t, B115200);          // or c_cflag |= BOTHER and c_ospeed = n
 *   tcsetattr(fd, TCSANOW, &t);
 *
 * Deviations from Linux, all deliberate:
 *   - The ioctl carries this libc-level struct, c_ispeed and c_ospeed included,
 *     directly. Linux's kernel splits it into termios and termios2.
 *   - Only the line is applied: speed, CSIZE, PARENB/PARODD, CSTOPB and
 *     CRTSCTS. CRTSCTS is refused (EINVAL) on a port the board routes no
 *     RTS/CTS pins to, which is every port today. CMSPAR is EINVAL. The input
 *     and output speeds must agree. The c_oflag bits are stored and reported
 *     but never acted on. A port a shell claimed with ioctl(fd, TIOCSCTTY, 0)
 *     is a terminal (ADR 087): its ISIG, VINTR, NOFLSH and ICRNL bits are
 *     applied, and Ctrl-C stops the foreground program whoever reads. A port
 *     nobody claimed passes every byte unchanged. Not applied: ICANON, ECHO and
 *     the rest of c_lflag, VEOF, VERASE, VKILL, VQUIT, VSUSP, VLNEXT, VWERASE
 *     and IXON; shells keep their own line editor.
 *   - TIOCSCTTY takes no argument and makes the caller's shell the terminal's
 *     owner (EPERM for a second one, ENOTTY on a port that is no terminal).
 *     There are no process groups: tcsetpgrp, TIOCSPGRP, TIOCGPGRP and
 *     tcgetsid do not exist, the kernel derives the foreground from the
 *     shell's children, and a background job that reads the terminal gets EIO
 *     (Linux stops it with SIGTTIN).
 *   - VMIN and VTIME are stored and reported, but every read() still returns
 *     within 100 ms, with 0 bytes when the line is idle, whatever they say.
 *     A blocking read would remove the safe point a stop request relies on.
 *     The one exception is fd 0 of a child of a terminal's owner: it blocks
 *     until a byte arrives, and ends with EINTR within 100 ms of a stop.
 *   - A set value lives until reboot. The board's default_baud is the boot
 *     value. Where a port is also the ESP-IDF console (the T-Embed's
 *     /dev/uart0), changing its rate moves the console text with it.
 *   - /dev/ttyGS0 is a USB CDC port: its termios is accepted and reported
 *     back, with no effect on the wire.
 *   - tcsendbreak, tcflow, isatty and job control do not exist.
 */

#include <stddef.h>
#include <stdint.h>

typedef unsigned int  tcflag_t;
typedef unsigned char cc_t;
typedef unsigned int  speed_t;

#define NCCS 32

struct termios {
    tcflag_t c_iflag;
    tcflag_t c_oflag;
    tcflag_t c_cflag;
    tcflag_t c_lflag;
    cc_t     c_line;
    cc_t     c_cc[NCCS];
    speed_t  c_ispeed;
    speed_t  c_ospeed;
};

_Static_assert(sizeof(struct termios) == 60,
               "struct termios must keep glibc's 60-byte layout");
_Static_assert(offsetof(struct termios, c_line) == 16 &&
               offsetof(struct termios, c_cc) == 17 &&
               offsetof(struct termios, c_ispeed) == 52,
               "struct termios field offsets must match glibc");

/* c_cc indices */
#define VINTR     0
#define VQUIT     1
#define VERASE    2
#define VKILL     3
#define VEOF      4
#define VTIME     5
#define VMIN      6
#define VSWTC     7
#define VSTART    8
#define VSTOP     9
#define VSUSP     10
#define VEOL      11
#define VREPRINT  12
#define VDISCARD  13
#define VWERASE   14
#define VLNEXT    15
#define VEOL2     16

/* c_iflag */
#define IGNBRK  0000001
#define BRKINT  0000002
#define IGNPAR  0000004
#define PARMRK  0000010
#define INPCK   0000020
#define ISTRIP  0000040
#define INLCR   0000100
#define IGNCR   0000200
#define ICRNL   0000400
#define IUCLC   0001000
#define IXON    0002000
#define IXANY   0004000
#define IXOFF   0010000
#define IMAXBEL 0020000
#define IUTF8   0040000

/* c_oflag */
#define OPOST   0000001
#define OLCUC   0000002
#define ONLCR   0000004
#define OCRNL   0000010
#define ONOCR   0000020
#define ONLRET  0000040
#define OFILL   0000100
#define OFDEL   0000200

/* c_cflag: speed codes */
#define CBAUD    0010017
#define B0       0000000
#define B50      0000001
#define B75      0000002
#define B110     0000003
#define B134     0000004
#define B150     0000005
#define B200     0000006
#define B300     0000007
#define B600     0000010
#define B1200    0000011
#define B1800    0000012
#define B2400    0000013
#define B4800    0000014
#define B9600    0000015
#define B19200   0000016
#define B38400   0000017
#define BOTHER   0010000
#define B57600   0010001
#define B115200  0010002
#define B230400  0010003
#define B460800  0010004
#define B500000  0010005
#define B576000  0010006
#define B921600  0010007
#define B1000000 0010010
#define B1152000 0010011
#define B1500000 0010012
#define B2000000 0010013
#define B2500000 0010014
#define B3000000 0010015
#define B3500000 0010016
#define B4000000 0010017

/* The input speed, when it is not the output's: a B* code shifted by IBSHIFT.
 * Zero means "same as the output speed". */
#define IBSHIFT  16
#define CIBAUD   002003600000

/* c_cflag: framing and control */
#define CSIZE   0000060
#define CS5     0000000
#define CS6     0000020
#define CS7     0000040
#define CS8     0000060
#define CSTOPB  0000100
#define CREAD   0000200
#define PARENB  0000400
#define PARODD  0001000
#define HUPCL   0002000
#define CLOCAL  0004000
#define CMSPAR  010000000000
#define CRTSCTS 020000000000

/* c_lflag */
#define ISIG    0000001
#define ICANON  0000002
#define XCASE   0000004
#define ECHO    0000010
#define ECHOE   0000020
#define ECHOK   0000040
#define ECHONL  0000100
#define NOFLSH  0000200
#define TOSTOP  0000400
#define ECHOCTL 0001000
#define ECHOPRT 0002000
#define ECHOKE  0004000
#define FLUSHO  0010000
#define PENDIN  0040000
#define IEXTEN  0100000
#define EXTPROC 0200000

/* tcsetattr() optional_actions */
#define TCSANOW   0
#define TCSADRAIN 1
#define TCSAFLUSH 2

/* tcflush() queue_selector */
#define TCIFLUSH  0
#define TCOFLUSH  1
#define TCIOFLUSH 2

/* ioctl requests the drivers answer (Linux's generic numbers) */
#define TCGETS   0x5401
#define TCSETS   0x5402
#define TCSETSW  0x5403
#define TCSETSF  0x5404
#define TCSBRK   0x5409
#define TCFLSH   0x540B
#define TIOCSCTTY 0x540E

/* The speed codes with a numeric rate; BOTHER means c_ispeed / c_ospeed hold it. */
typedef struct {
    speed_t  code;
    uint32_t rate;
} duneos_termios_speed_t;

static const duneos_termios_speed_t k_duneos_termios_speeds[] = {
    { B50, 50 },         { B75, 75 },         { B110, 110 },
    { B134, 134 },       { B150, 150 },       { B200, 200 },
    { B300, 300 },       { B600, 600 },       { B1200, 1200 },
    { B1800, 1800 },     { B2400, 2400 },     { B4800, 4800 },
    { B9600, 9600 },     { B19200, 19200 },   { B38400, 38400 },
    { B57600, 57600 },   { B115200, 115200 }, { B230400, 230400 },
    { B460800, 460800 }, { B500000, 500000 }, { B576000, 576000 },
    { B921600, 921600 }, { B1000000, 1000000 }, { B1152000, 1152000 },
    { B1500000, 1500000 }, { B2000000, 2000000 }, { B2500000, 2500000 },
    { B3000000, 3000000 }, { B3500000, 3500000 }, { B4000000, 4000000 },
};

#define DUNEOS_TERMIOS_NSPEEDS \
    (sizeof(k_duneos_termios_speeds) / sizeof(k_duneos_termios_speeds[0]))

/* The rate a B* code stands for; 0 for B0, BOTHER or a code that is not one. */
static inline uint32_t duneos_termios_code_rate(speed_t code)
{
    for (size_t i = 0; i < DUNEOS_TERMIOS_NSPEEDS; i++)
        if (k_duneos_termios_speeds[i].code == code)
            return k_duneos_termios_speeds[i].rate;
    return 0;
}

/* The B* code for a rate, or BOTHER when the rate has none. */
static inline speed_t duneos_termios_rate_code(uint32_t rate)
{
    for (size_t i = 0; i < DUNEOS_TERMIOS_NSPEEDS; i++)
        if (k_duneos_termios_speeds[i].rate == rate)
            return k_duneos_termios_speeds[i].code;
    return BOTHER;
}
