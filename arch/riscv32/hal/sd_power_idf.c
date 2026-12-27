/* The memory card's supply through ESP-IDF's LDO driver, as before: the LDOs of this chip also feed the flash
 * and the PSRAM, so a driver of our own waits for a proof of its registers. */
#include "board_config.h"
#include "duneos/hal_sdmmc.h"
#include "duneos/vfs_errno.h"

#include "sd_pwr_ctrl_by_on_chip_ldo.h"

int duneos_hal_sd_power_on(void)
{
#ifdef DUNEOS_SD_LDO_CHAN
    static sd_pwr_ctrl_handle_t ldo;
    if (ldo) return 0;
    const sd_pwr_ctrl_ldo_config_t cfg = { .ldo_chan_id = DUNEOS_SD_LDO_CHAN };
    esp_err_t err = sd_pwr_ctrl_new_on_chip_ldo(&cfg, &ldo);
    if (err == ESP_OK) err = sd_pwr_ctrl_set_io_voltage(ldo, DUNEOS_SD_LDO_MV);
    return duneos_esp_err_to_errno(err);
#else
    return 0;
#endif
}
