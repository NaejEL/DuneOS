#pragma once

/*
 * The ES8311 behind /dev/dsp (ADR 049 addendum, ADR 009 amendment): register
 * traffic over the kernel I2C bus and the power amplifier line. Compiled only
 * for a board whose board.yaml declares audio.codec.
 */

#include "duneos/es8311.h"

#include <stdbool.h>
#include <stdint.h>

/* Read 0xFD..0xFF once and log the one line the boot shows. -ENODEV when the
 * chip does not answer or is not an ES8311. Allocates nothing. */
int codec_es8311_probe(void);

/* 0 after a good probe. */
bool codec_es8311_present(void);

/* Program the path for `dir` at `rate` and read every register back. -EIO,
 * with the register named in the log, on a bus error or a mismatch; the codec
 * is left powered down then. */
int codec_es8311_open(es8311_dir_t dir, uint32_t rate);

/* New dividers on an open codec. */
int codec_es8311_set_rate(uint32_t rate);

/* Mute and power down. */
void codec_es8311_close(void);

/* Drive the PA line (or only log the edge when the build holds it off). */
void codec_pa_set(bool high);

/* Make the PA pin an output at its inactive level; call once at registration. */
void codec_pa_init(void);
