#pragma once

/*
 * DuneOS Hardware Interface — SD/SDIO host controller
 *
 * One controller for up to two slots, a card or a chip on each: arch/riscv32/hal/hal_sdmmc.c on the ESP32-P4.
 * It moves one command and its data, and knows nothing of what they mean: the memory card's protocol is
 * sd_card.c's, over sd_native.c, and the companion chip's is sdio_card.c's.
 *
 * The hardware does one transfer at a time. The slots take turns: who asks while the other slot's transfer
 * runs is next, so a slot waits for one transfer of the other and no more. Every wait is bounded.
 *
 * 0 or -errno: -ENODEV nobody answered the command, -EILSEQ an answer or data with a bad CRC, -ETIMEDOUT no
 * end in time, -EIO the controller failed, -EPERM the slot does not allow this command, -EINVAL.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DUNEOS_SDMMC_BYTES_MAX  32768u      /* of one transfer */
#define DUNEOS_SDMMC_BLOCK_MAX  512u
#define DUNEOS_SDMMC_BOUNCE     4096u       /* of one transfer from or to a buffer that is not direct */

/* What a turn lasts at most, the bound of the other slot's wait: 64 sectors at 20 MHz on 4 lines, 4 KB at
 * 40 MHz, with the gaps a card leaves between blocks. A memory card adds what it takes to find the first
 * sector, and to store blocks in the middle of a write: 100 and 250 ms are the specification's worst. */
#define DUNEOS_SDMMC_SD_TURN_US   4000u
#define DUNEOS_SDMMC_CHIP_TURN_US 300u

typedef enum {
    DUNEOS_SDMMC_NONE,
    DUNEOS_SDMMC_SHORT,         /* 48 bits: reply[0] */
    DUNEOS_SDMMC_SHORT_PLAIN,   /* the same without a CRC: R3, R4 */
    DUNEOS_SDMMC_LONG,          /* 136 bits: reply[3] the first, reply[0] the last */
} duneos_sdmmc_answer_t;

typedef struct {
    uint8_t   index;            /* CMD0 sends the 74 clocks of a start first, CMD12 may break a transfer off */
    uint8_t   answer;           /* duneos_sdmmc_answer_t */
    bool      write;
    bool      stop;             /* the controller sends CMD12 after the last block */
    uint32_t  arg;
    uint8_t  *data;             /* blocks * blklen bytes, a multiple of 4; or NULL */
    uint32_t  blocks;
    uint32_t  blklen;
    uint32_t  ms;               /* at most, once it is this transfer's turn */
    uint32_t  reply[4];         /* out; 0 without a good answer. With `stop`, reply[1] is the one to CMD12 */
} duneos_sdmmc_xfer_t;

typedef struct {
    int8_t   clk, cmd, d[4];    /* pads; d[1..3] are -1 with one line */
    uint8_t  lines;             /* 1 or 4: what is wired. A slot starts on one line, its clock stopped */
    uint64_t allowed;           /* bit n: CMDn may be sent. The rest never reaches the wire */
} duneos_sdmmc_slot_t;

/* The slot's pads and clock; opened again after a close, never twice. */
int  duneos_hal_sdmmc_open(unsigned slot, const duneos_sdmmc_slot_t *cfg);
void duneos_hal_sdmmc_close(unsigned slot);

/* The rate obtained, at most `khz`, or -errno. */
int  duneos_hal_sdmmc_set_khz(unsigned slot, uint32_t khz);
int  duneos_hal_sdmmc_set_lines(unsigned slot, unsigned lines);

int  duneos_hal_sdmmc_transfer(unsigned slot, duneos_sdmmc_xfer_t *t);

/* The DMA reaches this buffer: it covers whole cache lines. Any other is copied, DUNEOS_SDMMC_BOUNCE bytes at
 * most in one transfer. */
bool duneos_hal_sdmmc_direct(const void *p, size_t n);

/* An SDIO card's interrupt (DAT1 low). `on` is called once per arm, from the interrupt or from arm itself. */
void duneos_hal_sdmmc_irq(unsigned slot, void (*on)(void *ctx), void *ctx);
void duneos_hal_sdmmc_irq_arm(unsigned slot);

/* The longest it waited for its turn and the longest transfer it made, since the last call; the counts are
 * since the start. */
typedef struct { uint32_t wait_us, transfer_us, transfers, failures; } duneos_sdmmc_stats_t;
void duneos_hal_sdmmc_stats(unsigned slot, duneos_sdmmc_stats_t *out);

/* The supply of the memory card's slot, on a board where the chip gives it. On for good. */
int  duneos_hal_sd_power_on(void);
