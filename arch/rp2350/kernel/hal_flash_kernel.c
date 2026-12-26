/*
 * The flash behind the kernel's own code: reads through the XIP window, erases and programs through the boot
 * ROM. While the ROM talks to the chip nothing can be fetched from flash, so the writer masks its interrupts, the
 * other core waits in RAM (rp2350_park.h), and everything from flash_begin() to flash_end() is in RAM or in the
 * ROM. One 4 KB sector or one 256 B page at a time, both cores running in between.
 */
#include "duneos/hal_flash.h"

#include <errno.h>
#include <string.h>

#include "board_config.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "rp2350_hal.h"
#include "rp2350_park.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/pads_qspi.h"
#include "hardware/regs/qmi.h"

#define SECTOR      4096u
#define PAGE        256u
#define BLOCK       65536u
#define BLOCK_ERASE 0xD8u
#define XIP_SETUP_WORDS 64u
#define QSPI_PADS   6u

struct duneos_hal_flash {
    const char *label;
    uint32_t    at;
    uint32_t    size;
};

static const struct duneos_hal_flash s_zones[] = {
    { "sysbin",   DUNEOS_FLASH_SYSBIN_OFFSET,   DUNEOS_FLASH_SYSBIN_SIZE },
    { "userdata", DUNEOS_FLASH_USERDATA_OFFSET, DUNEOS_FLASH_USERDATA_SIZE },
};

static struct {
    void (*connect)(void);
    void (*exit_xip)(void);
    void (*flush_cache)(void);
    void (*erase)(uint32_t at, size_t n, uint32_t block, uint8_t command);
    void (*program)(uint32_t at, const uint8_t *data, size_t n);
} s_rom;

/* The ROM leaves in boot RAM, which cannot be executed, a function that puts back the read mode it found. */
static uint32_t     s_xip_setup[XIP_SETUP_WORDS];
static osal_mutex_t s_lock;
static uint8_t      s_page[PAGE];

#define QMI(r)          RP2350_REG(XIP_QMI_BASE + QMI_##r##_OFFSET)
#define FIELD(v, f)     (((v) & QMI_##f##_BITS) >> QMI_##f##_LSB)
#define QUAD_READ       0xEBu
#define CONTINUOUS      0xA0u    /* the mode byte after which the flash takes a next address without a command */
#define QUAD_DIVISOR    2u       /* 75 MHz at 150: the pico-sdk's, for the same part */
#define QUAD_RXDELAY    2u

/* The commands of Winbond, which the other makers of same_commands() took over with the same meaning. */
#define READ_ID         0x9Fu
#define READ_STATUS_1   0x05u
#define READ_STATUS_2   0x35u
#define WRITE_STATUS    0x01u    /* both registers */
#define WRITE_STATUS_2  0x31u
#define VOLATILE_WRITE  0x50u    /* the next status write is forgotten at power off */
#define QUAD_ENABLE     0x02u
#define PROBE_WORDS     4u

static uint32_t s_probe[PROBE_WORDS];   /* the start of the kernel, to know that a way of reading works */
static bool     s_quad;

/* From here to reads_start() the flash takes commands and nothing can be fetched from it. */
RP2350_IN_RAM static void reads_stop(uint32_t pads[QSPI_PADS])
{
    for (unsigned i = 0; i < QSPI_PADS; i++)
        pads[i] = RP2350_REG(PADS_QSPI_BASE + PADS_QSPI_GPIO_QSPI_SCLK_OFFSET + 4u * i);
    s_rom.connect();
    s_rom.exit_xip();
}

/* The boot ROM's way of reading. */
RP2350_IN_RAM static void reads_start(const uint32_t pads[QSPI_PADS])
{
    s_rom.flush_cache();
    ((void (*)(void))((uintptr_t)s_xip_setup | 1u))();
    for (unsigned i = 0; i < QSPI_PADS; i++)
        RP2350_REG(PADS_QSPI_BASE + PADS_QSPI_GPIO_QSPI_SCLK_OFFSET + 4u * i) = pads[i];
}

/* One command on one data line, its answer in the bytes after the first. Not from flash. */
RP2350_IN_RAM static void serial_command(uint8_t *bytes, unsigned n)
{
    QMI(DIRECT_CSR) = 30u << QMI_DIRECT_CSR_CLKDIV_LSB | QMI_DIRECT_CSR_EN_BITS | QMI_DIRECT_CSR_AUTO_CS0N_BITS;
    while (QMI(DIRECT_CSR) & QMI_DIRECT_CSR_BUSY_BITS) {
    }
    for (unsigned i = 0; i < n; i++) QMI(DIRECT_TX) = bytes[i];     /* at most the four the FIFO holds */
    while ((QMI(DIRECT_CSR) & (QMI_DIRECT_CSR_TXEMPTY_BITS | QMI_DIRECT_CSR_BUSY_BITS)) != QMI_DIRECT_CSR_TXEMPTY_BITS) {
    }
    for (unsigned i = 0; i < n; i++) bytes[i] = (uint8_t)QMI(DIRECT_RX);
    QMI(DIRECT_CSR) = 0;
}

RP2350_IN_RAM static uint8_t status(uint8_t which)
{
    uint8_t c[2] = { which, 0 };
    serial_command(c, sizeof(c));
    return c[1];
}

static struct {
    uint8_t id[4];           /* from the second: maker, kind, size */
    uint8_t before, after;   /* status register 2 */
    bool    known, wrong;    /* a maker whose commands are these; quad reads gave something else than the flash holds */
} s_found;

RP2350_IN_RAM static bool same_commands(uint8_t maker)
{
    /* Winbond, GigaDevice, Puya, XTX, Boya, Zbit, XMC */
    return maker == 0xEFu || maker == 0xC8u || maker == 0x85u || maker == 0x0Bu || maker == 0x68u || maker == 0x5Eu
           || maker == 0x20u;
}

/* A flash sold with its quad mode off reads on two lines. It is turned on until the next power off: nothing permanent
 * is written. */
RP2350_IN_RAM static void quad_enable(void)
{
    s_found.id[0] = READ_ID;
    serial_command(s_found.id, sizeof(s_found.id));
    s_found.before = s_found.after = status(READ_STATUS_2);
    s_found.known = same_commands(s_found.id[1]);
    for (unsigned way = 0; way < 2u && s_found.known && !(s_found.after & QUAD_ENABLE); way++) {
        uint8_t allow = VOLATILE_WRITE, on = (uint8_t)(s_found.before | QUAD_ENABLE);
        uint8_t one[2] = { WRITE_STATUS_2, on }, both[3] = { WRITE_STATUS, status(READ_STATUS_1), on };
        serial_command(&allow, 1);
        if (way == 0) serial_command(one, sizeof(one));
        else serial_command(both, sizeof(both));
        s_found.after = status(READ_STATUS_2);
    }
    s_quad = s_found.after & QUAD_ENABLE;
}

/* The boot ROM reads safely, not fast: a command before every address, at a lower clock. What the pico-sdk's second
 * stage (boot2_w25q080.S) sets instead takes a third to a half of the time. Checked at each use, and given up if the
 * flash answers something else. */
RP2350_IN_RAM static void fast_read(void)
{
    if (!s_quad) return;
    uint32_t pad = PADS_QSPI_BASE + PADS_QSPI_GPIO_QSPI_SCLK_OFFSET;
    RP2350_REG(pad) = (RP2350_REG(pad) & ~PADS_QSPI_GPIO_QSPI_SCLK_DRIVE_BITS)
                      | 2u << PADS_QSPI_GPIO_QSPI_SCLK_DRIVE_LSB | PADS_QSPI_GPIO_QSPI_SCLK_SLEWFAST_BITS;
    QMI(M0_TIMING) = 1u << QMI_M0_TIMING_COOLDOWN_LSB | QUAD_RXDELAY << QMI_M0_TIMING_RXDELAY_LSB
                     | QUAD_DIVISOR << QMI_M0_TIMING_CLKDIV_LSB;
    QMI(M0_RCMD) = QUAD_READ << QMI_M0_RCMD_PREFIX_LSB | CONTINUOUS << QMI_M0_RCMD_SUFFIX_LSB;
    uint32_t format = QMI_M0_RFMT_PREFIX_WIDTH_VALUE_S << QMI_M0_RFMT_PREFIX_WIDTH_LSB
                      | QMI_M0_RFMT_ADDR_WIDTH_VALUE_Q << QMI_M0_RFMT_ADDR_WIDTH_LSB
                      | QMI_M0_RFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M0_RFMT_SUFFIX_WIDTH_LSB
                      | QMI_M0_RFMT_DUMMY_WIDTH_VALUE_Q << QMI_M0_RFMT_DUMMY_WIDTH_LSB
                      | QMI_M0_RFMT_DATA_WIDTH_VALUE_Q << QMI_M0_RFMT_DATA_WIDTH_LSB
                      | QMI_M0_RFMT_SUFFIX_LEN_VALUE_8 << QMI_M0_RFMT_SUFFIX_LEN_LSB
                      | QMI_M0_RFMT_DUMMY_LEN_VALUE_16 << QMI_M0_RFMT_DUMMY_LEN_LSB;
    const volatile uint32_t *flash = (const volatile uint32_t *)XIP_NOCACHE_NOALLOC_BASE;
    QMI(M0_RFMT) = format | QMI_M0_RFMT_PREFIX_LEN_VALUE_8 << QMI_M0_RFMT_PREFIX_LEN_LSB;
    (void)flash[0];
    QMI(M0_RFMT) = format;
    for (unsigned i = 0; i < PROBE_WORDS; i++) s_quad = s_quad && flash[i] == s_probe[i];
    if (s_quad) return;
    s_found.wrong = true;
    uint32_t pads[QSPI_PADS];
    reads_stop(pads);
    reads_start(pads);
}

RP2350_IN_RAM static void ask_quad(void)
{
    uint32_t pads[QSPI_PADS];
    reads_stop(pads);
    quad_enable();
    reads_start(pads);
    fast_read();
}

static void go_fast(void)
{
    uint32_t cmd = QMI(M0_RCMD), clock = QMI(M0_TIMING);
    for (unsigned i = 0; i < PROBE_WORDS; i++) s_probe[i] = RP2350_REG(XIP_NOCACHE_NOALLOC_BASE + 4u * i);
    dsched_irq_t irq = rp2350_park_other_core();
    ask_quad();
    rp2350_release_other_core(irq);
    klog_i("duneos/flash", "boot ROM read with 0x%02x at 1/%u, now 0x%02x at 1/%u", (unsigned)FIELD(cmd, M0_RCMD_PREFIX),
           (unsigned)FIELD(clock, M0_TIMING_CLKDIV), (unsigned)FIELD(QMI(M0_RCMD), M0_RCMD_PREFIX),
           (unsigned)FIELD(QMI(M0_TIMING), M0_TIMING_CLKDIV));
    if (s_quad && s_found.before == s_found.after) return;
    klog_i("duneos/flash", "flash %02x %02x %02x, status 2 was %02x, is %02x: %s", s_found.id[1], s_found.id[2],
           s_found.id[3], s_found.before, s_found.after,
           s_quad ? "quad reads turned on until power off"
           : !s_found.known ? "quad reads are off, and this maker's commands are not known"
           : s_found.wrong ? "quad reads gave wrong data" : "the flash refused to turn quad reads on");
}

static int start(void)
{
    if (s_lock) return 0;
    s_rom.connect = rp2350_rom_lookup('I' | 'F' << 8, RP2350_ROM_FUNC_FLAG);
    s_rom.exit_xip = rp2350_rom_lookup('E' | 'X' << 8, RP2350_ROM_FUNC_FLAG);
    s_rom.flush_cache = rp2350_rom_lookup('F' | 'C' << 8, RP2350_ROM_FUNC_FLAG);
    s_rom.erase = rp2350_rom_lookup('R' | 'E' << 8, RP2350_ROM_FUNC_FLAG);
    s_rom.program = rp2350_rom_lookup('R' | 'P' << 8, RP2350_ROM_FUNC_FLAG);
    if (!s_rom.connect || !s_rom.exit_xip || !s_rom.flush_cache || !s_rom.erase || !s_rom.program) return -ENOSYS;
    for (unsigned i = 0; i < XIP_SETUP_WORDS; i++) s_xip_setup[i] = RP2350_REG(BOOTRAM_BASE + 4u * i);
    s_lock = osal_mutex_create();
    if (!s_lock) return -ENOMEM;
    go_fast();
    return 0;
}

/* data NULL erases the sector at `at`, else its page is programmed. */
RP2350_IN_RAM static void flash_op(uint32_t at, const uint8_t *data)
{
    uint32_t pads[QSPI_PADS];
    reads_stop(pads);
    if (data) s_rom.program(at, data, PAGE);
    else s_rom.erase(at, SECTOR, BLOCK, BLOCK_ERASE);
    reads_start(pads);
    fast_read();
}

static void guarded_op(uint32_t at, const uint8_t *data)
{
    dsched_irq_t irq = rp2350_park_other_core();
    flash_op(at, data);
    rp2350_release_other_core(irq);
}

int duneos_hal_flash_open(const char *label, duneos_hal_flash_t **out)
{
    int rc = start();
    if (rc != 0) return rc;
    for (unsigned i = 0; i < sizeof(s_zones) / sizeof(s_zones[0]); i++) {
        if (strcmp(s_zones[i].label, label) != 0) continue;
        *out = (duneos_hal_flash_t *)&s_zones[i];
        return 0;
    }
    return -ENOENT;
}

size_t duneos_hal_flash_size(const duneos_hal_flash_t *flash)
{
    return flash->size;
}

static bool outside(const duneos_hal_flash_t *flash, uint32_t off, size_t n)
{
    return off > flash->size || n > flash->size - off;
}

int duneos_hal_flash_read(const duneos_hal_flash_t *flash, uint32_t off, void *buf, size_t n)
{
    if (outside(flash, off, n)) return -EINVAL;
    memcpy(buf, (const void *)(uintptr_t)(XIP_BASE + flash->at + off), n);
    return 0;
}

/* The chip programs whole pages; the bytes around the caller's are ones, which programming leaves as they are. */
int duneos_hal_flash_write(const duneos_hal_flash_t *flash, uint32_t off, const void *buf, size_t n)
{
    if (outside(flash, off, n)) return -EINVAL;
    const uint8_t *src = buf;
    uint32_t at = flash->at + off;
    osal_mutex_lock(s_lock);
    while (n) {
        uint32_t in_page = at % PAGE;
        size_t take = PAGE - in_page < n ? PAGE - in_page : n;
        memset(s_page, 0xFF, sizeof(s_page));
        memcpy(s_page + in_page, src, take);
        guarded_op(at - in_page, s_page);
        at += (uint32_t)take;
        src += take;
        n -= take;
    }
    osal_mutex_unlock(s_lock);
    return 0;
}

int duneos_hal_flash_erase(const duneos_hal_flash_t *flash, uint32_t off, size_t n)
{
    if (outside(flash, off, n) || off % SECTOR || n % SECTOR) return -EINVAL;
    osal_mutex_lock(s_lock);
    for (; n; n -= SECTOR, off += SECTOR) guarded_op(flash->at + off, NULL);
    osal_mutex_unlock(s_lock);
    return 0;
}
