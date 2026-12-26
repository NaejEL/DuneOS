#include "touch_bus.h"

#include "drv_input_priv.h"
#include "board_config.h"

#if DUNEOS_TOUCH_I2C_ID == 0
#include "../i2c_bus.h"
#else
#include "duneos/hal_i2c.h"
#endif

#include <errno.h>

static touch_point_t s_last;

#if DUNEOS_TOUCH_I2C_ID == 0
int touch_bus_init(void) { return 0; }

int touch_transfer(uint8_t addr, uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len)
{
    struct i2c_msg m[2] = {
        { .addr = addr, .flags = 0,        .len = tx_len, .buf = tx },
        { .addr = addr, .flags = I2C_M_RD, .len = rx_len, .buf = rx },
    };
    int n = rx_len ? 2 : 1;
    return i2c_transfer(m, n) == n ? 0 : -EIO;
}
#else
static duneos_hal_i2c_t *s_bus;

int touch_bus_init(void)
{
    duneos_hal_i2c_config_t cfg = {
        .port    = DUNEOS_TOUCH_I2C_ID,
        .sda_pin = DUNEOS_TOUCH_SDA_PIN,
        .scl_pin = DUNEOS_TOUCH_SCL_PIN,
        .freq_hz = DUNEOS_TOUCH_I2C_FREQ_HZ,
    };
    s_bus = duneos_hal_i2c_init(&cfg);
    return s_bus ? 0 : -EIO;
}

int touch_transfer(uint8_t addr, uint8_t *tx, uint16_t tx_len, uint8_t *rx, uint16_t rx_len)
{
    return duneos_hal_i2c_write_read(s_bus, addr, tx, tx_len, rx, rx_len) == 0 ? 0 : -EIO;
}
#endif

static void emit(uint8_t type, uint16_t code, int32_t value)
{
    input_event_t ev = { .type = type, .code = code, .value = value };
    drv_input_push_event(&ev);
}

void touch_report(touch_point_t p)
{
    if (p.down)
        p = touch_to_screen(p, DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT, DUNEOS_TOUCH_TURNS);
    bool press = p.down && !s_last.down;
    if (press)
        emit(INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS);
    if (p.down) {
        if (press || p.x != s_last.x) emit(INPUT_EV_ABS, ABS_X, p.x);
        if (press || p.y != s_last.y) emit(INPUT_EV_ABS, ABS_Y, p.y);
    } else if (s_last.down) {
        emit(INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE);
    }
    s_last = p;
}

bool touch_is_down(void)
{
    return s_last.down;
}
