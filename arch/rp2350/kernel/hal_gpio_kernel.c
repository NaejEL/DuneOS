/* GPIO of the RP2350 over SIO, IO_BANK0 and the pads (datasheet 9). A pin the board forbids is refused. */
#include "duneos/hal_gpio.h"

#include <errno.h>
#include <stdbool.h>

#include "duneos/osal.h"
#include "kernel_irq.h"
#include "rp2350_hal.h"

#include "hardware/regs/addressmap.h"
#include "hardware/regs/intctrl.h"
#include "hardware/regs/io_bank0.h"
#include "hardware/regs/pads_bank0.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/sio.h"

#define FUNCSEL_SIO  5u
#define FUNCSEL_NULL 31u
#define EVENT_BITS   0xFu    /* level low, level high, edge low, edge high */
#define EDGE_BITS    0xCu

#define PAD(pin)       RP2350_REG(PADS_BANK0_BASE + PADS_BANK0_GPIO0_OFFSET + 4u * (pin))
#define CTRL(pin)      RP2350_REG(IO_BANK0_BASE + IO_BANK0_GPIO0_CTRL_OFFSET + 8u * (pin))
#define INTR(pin)      RP2350_REG(IO_BANK0_BASE + IO_BANK0_INTR0_OFFSET + 4u * ((pin) / 8u))
#define INTE(pin)      RP2350_REG(IO_BANK0_BASE + IO_BANK0_PROC0_INTE0_OFFSET + 4u * ((pin) / 8u))
#define INTS(word)     RP2350_REG(IO_BANK0_BASE + IO_BANK0_PROC0_INTS0_OFFSET + 4u * (word))
#define SHIFT(pin)     (4u * ((pin) % 8u))
#define SIO(off)       RP2350_REG(SIO_BASE + (off))

static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;
static struct { duneos_gpio_isr_t fn; void *arg; } s_isr[RP2350_GPIO_COUNT];

static int refused(int gpio)
{
    if (gpio >= 0 && gpio < (int)RP2350_GPIO_COUNT && !((1u << gpio) & RP2350_GPIO_NEVER_DRIVEN_MASK)) return 0;
    errno = EINVAL;
    return -1;
}

int duneos_hal_gpio_count(void)
{
    return RP2350_GPIO_COUNT;
}

static void pad_set(unsigned pin, uint32_t clear, uint32_t set)
{
    osal_critical_enter(&s_mux);
    PAD(pin) = (PAD(pin) & ~clear) | set;
    osal_critical_exit(&s_mux);
}

/* Output enable goes off before the pin changes hands, and on only once its level is known. */
int duneos_hal_gpio_set_dir(int gpio, duneos_gpio_dir_t dir)
{
    if (refused(gpio)) return -1;
    unsigned pin = (unsigned)gpio;
    if (dir != DUNEOS_GPIO_DIR_OUTPUT) SIO(SIO_GPIO_OE_CLR_OFFSET) = 1u << pin;
    rp2350_unreset(RESETS_RESET_IO_BANK0_BITS | RESETS_RESET_PADS_BANK0_BITS);
    pad_set(pin, PADS_BANK0_GPIO0_OD_BITS, PADS_BANK0_GPIO0_IE_BITS);
    CTRL(pin) = FUNCSEL_SIO;
    pad_set(pin, PADS_BANK0_GPIO0_ISO_BITS, 0);
    if (dir == DUNEOS_GPIO_DIR_OUTPUT) SIO(SIO_GPIO_OE_SET_OFFSET) = 1u << pin;
    return 0;
}

int duneos_hal_gpio_set_pull(int gpio, duneos_gpio_pull_t pull)
{
    if (refused(gpio)) return -1;
    uint32_t bits = (pull & DUNEOS_GPIO_PULL_UP ? PADS_BANK0_GPIO0_PUE_BITS : 0u)
                    | (pull & DUNEOS_GPIO_PULL_DOWN ? PADS_BANK0_GPIO0_PDE_BITS : 0u);
    pad_set((unsigned)gpio, PADS_BANK0_GPIO0_PUE_BITS | PADS_BANK0_GPIO0_PDE_BITS, bits);
    return 0;
}

int duneos_hal_gpio_release(int gpio, duneos_gpio_pull_t pull)
{
    if (refused(gpio)) return -1;
    SIO(SIO_GPIO_OE_CLR_OFFSET) = 1u << gpio;
    CTRL(gpio) = FUNCSEL_NULL;
    return duneos_hal_gpio_set_pull(gpio, pull);
}

int duneos_hal_gpio_revoke(int gpio)
{
    return refused(gpio);
}

int duneos_hal_gpio_get_level(int gpio)
{
    if (gpio < 0 || gpio >= (int)RP2350_GPIO_COUNT) {
        errno = EINVAL;
        return -1;
    }
    return (int)((SIO(SIO_GPIO_IN_OFFSET) >> gpio) & 1u);
}

int duneos_hal_gpio_set_level(int gpio, int value)
{
    if (refused(gpio)) return -1;
    SIO(value ? SIO_GPIO_OUT_SET_OFFSET : SIO_GPIO_OUT_CLR_OFFSET) = 1u << gpio;
    return 0;
}

static void events(unsigned pin, uint32_t mask)
{
    INTR(pin) = EDGE_BITS << SHIFT(pin);
    INTE(pin) = (INTE(pin) & ~(EVENT_BITS << SHIFT(pin))) | mask << SHIFT(pin);
}

int duneos_hal_gpio_set_intr(int gpio, duneos_gpio_intr_type_t type, duneos_gpio_isr_t isr, void *arg)
{
    static const uint8_t bits[] = {
        [DUNEOS_GPIO_INTR_DISABLE] = 0x0, [DUNEOS_GPIO_INTR_POSEDGE] = 0x8, [DUNEOS_GPIO_INTR_NEGEDGE] = 0x4,
        [DUNEOS_GPIO_INTR_ANYEDGE] = 0xC, [DUNEOS_GPIO_INTR_LOW_LEVEL] = 0x1, [DUNEOS_GPIO_INTR_HIGH_LEVEL] = 0x2,
    };
    if (refused(gpio)) return -1;
    if ((unsigned)type >= sizeof(bits)) {
        errno = EINVAL;
        return -1;
    }
    osal_critical_enter(&s_mux);
    events((unsigned)gpio, 0);
    s_isr[gpio].fn = type == DUNEOS_GPIO_INTR_DISABLE ? NULL : isr;
    s_isr[gpio].arg = arg;
    if (s_isr[gpio].fn) events((unsigned)gpio, bits[type]);
    osal_critical_exit(&s_mux);
    return 0;
}

int duneos_hal_gpio_wake_arm(int gpio, int active_level, duneos_gpio_isr_t isr, void *arg)
{
    return duneos_hal_gpio_set_intr(gpio, active_level ? DUNEOS_GPIO_INTR_HIGH_LEVEL : DUNEOS_GPIO_INTR_LOW_LEVEL,
                                    isr, arg);
}

void duneos_hal_gpio_wake_mask(int gpio)
{
    if (refused(gpio)) return;
    osal_critical_enter(&s_mux);
    events((unsigned)gpio, 0);
    osal_critical_exit(&s_mux);
}

int duneos_hal_gpio_wake_disarm(int gpio)
{
    return duneos_hal_gpio_set_intr(gpio, DUNEOS_GPIO_INTR_DISABLE, NULL, NULL);
}

static void gpio_irq(void)
{
    for (unsigned word = 0; word * 8u < RP2350_GPIO_COUNT; word++) {
        uint32_t raised = INTS(word);
        while (raised) {
            unsigned pin = word * 8u + (unsigned)__builtin_ctz(raised) / 4u;
            raised &= ~(EVENT_BITS << SHIFT(pin));
            if (pin >= RP2350_GPIO_COUNT) break;
            INTR(pin) = EDGE_BITS << SHIFT(pin);
            if (s_isr[pin].fn) s_isr[pin].fn(s_isr[pin].arg);
        }
    }
}

void kernel_gpio_irq_start(void)
{
    rp2350_unreset(RESETS_RESET_IO_BANK0_BITS | RESETS_RESET_PADS_BANK0_BITS);
    kernel_irq_attach(IO_IRQ_BANK0, gpio_irq);
}
