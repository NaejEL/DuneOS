#pragma once

/*
 * <duneos/soundcard.h> — the OSS PCM subset served by /dev/dsp (ADR 049).
 *
 * Every number below is Linux's <linux/soundcard.h> value, including the
 * (int) cast Linux's _SIO/_SIOWR macros apply: SPEED, SETFMT and CHANNELS do
 * not fit a positive int, and a driver that compares them as unsigned against
 * the int the devfs ioctl callback receives would answer ENOTTY.
 *
 * Usage (blocking, interleaved S16_LE; capture only where the board has a codec mic):
 *
 *   int fd = open("/dev/dsp", O_WRONLY);       // EBUSY while another holds it
 *   int fmt = AFMT_S16_LE, ch = 1, rate = 16000;
 *   ioctl(fd, SNDCTL_DSP_SETFMT, &fmt);         // each arg is written back
 *   ioctl(fd, SNDCTL_DSP_CHANNELS, &ch);        // with the value in force
 *   ioctl(fd, SNDCTL_DSP_SPEED, &rate);
 *   write(fd, samples, bytes);                  // may return a short count
 *   close(fd);                                  // drains first
 *
 * Deviations from Linux OSS, each named in ADR 049:
 *   - the default format after open() is AFMT_S16_LE, not AFMT_U8, and it is
 *     the only format; any other SETFMT request is written back as S16_LE;
 *   - one write() accepts at most one DMA ring of bytes and returns that short
 *     count, so a caller loops (the libc's stdio already does);
 *   - O_RDWR is refused with EINVAL, and so is O_RDONLY unless the board's mic sits behind
 *     a codec (board.yaml audio.codec): then O_RDONLY captures and read() returns at most one
 *     DMA ring of samples. A PDM mic is not served.
 */

#include <stdint.h>

extern int ioctl(int fd, unsigned long request, ...);

#define SNDCTL_DSP_RESET     ((int)0x00005000u)  /* _SIO  ('P', 0)       */
#define SNDCTL_DSP_SYNC      ((int)0x00005001u)  /* _SIO  ('P', 1)       */
#define SNDCTL_DSP_SPEED     ((int)0xC0045002u)  /* _SIOWR('P', 2, int)  */
#define SNDCTL_DSP_SETFMT    ((int)0xC0045005u)  /* _SIOWR('P', 5, int)  */
#define SNDCTL_DSP_CHANNELS  ((int)0xC0045006u)  /* _SIOWR('P', 6, int)  */

#define AFMT_QUERY           0x00000000
#define AFMT_S16_LE          0x00000010
