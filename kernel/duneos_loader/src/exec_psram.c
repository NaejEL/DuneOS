#include "duneos/exec_psram.h"

#include <errno.h>

int exec_psram_ibus_addr(uint32_t dbus, size_t len, uint32_t *ibus)
{
    if (!ibus || len == 0) return -EINVAL;
    if (dbus < EXEC_PSRAM_DBUS_LOW || dbus >= EXEC_PSRAM_DBUS_HIGH) return -EINVAL;
    if (len > (size_t)(EXEC_PSRAM_DBUS_HIGH - dbus)) return -EINVAL;
    *ibus = dbus - EXEC_PSRAM_DBUS_LOW + EXEC_PSRAM_IBUS_LOW;
    return 0;
}

int exec_psram_round_size(size_t size, size_t *rounded)
{
    if (!rounded || size == 0) return -EINVAL;
    if (size > SIZE_MAX - (EXEC_PSRAM_LINE - 1u)) return -EOVERFLOW;
    *rounded = (size + (EXEC_PSRAM_LINE - 1u)) & ~(size_t)(EXEC_PSRAM_LINE - 1u);
    return 0;
}
