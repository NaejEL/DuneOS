# ESP-IDF's names for what DuneOS owns (ADR 085), one list for the arch.cmake of every chip: the link sends
# each to a __wrap_<name>. A file of this directory answers those that have a caller in a shipped image. The
# others have no definition at all, so a new caller is a link error and not a second owner brought in silence.

# ll_analog.c. adc2_wifi_acquire and adc2_wifi_release are not here: they replace weak definitions by name.
set(LL_ANALOG_NAMES
    regi2c_ctrl_read_reg regi2c_ctrl_read_reg_mask regi2c_ctrl_write_reg regi2c_ctrl_write_reg_mask
    regi2c_enter_critical regi2c_exit_critical regi2c_saradc_enable regi2c_saradc_disable
    sar_periph_ctrl_init sar_periph_ctrl_power_enable sar_periph_ctrl_power_disable
    sar_periph_ctrl_pwdet_power_acquire sar_periph_ctrl_pwdet_power_release
    sar_periph_ctrl_adc_oneshot_power_acquire sar_periph_ctrl_adc_oneshot_power_release
    sar_periph_ctrl_adc_continuous_power_acquire sar_periph_ctrl_adc_continuous_power_release
    sar_periph_ctrl_adc_reset adc_reset_lock_acquire adc_reset_lock_release
    adc_lock_acquire adc_lock_release adc_lock_try_acquire adc_apb_periph_claim adc_apb_periph_free
    adc_calc_hw_calibration_code adc_set_hw_calibration_code
    adc_load_hw_calibration_chan_compens adc_get_hw_calibration_chan_compens
    temperature_sensor_power_acquire temperature_sensor_power_release temp_sensor_get_raw_value)

# ll_rtc_intr.c
set(LL_RTC_INTR_NAMES
    rtc_isr_register rtc_isr_deregister rtc_isr_noniram_disable rtc_isr_noniram_enable)

# arch/riscv32/hal/ll_ldo.c, the ESP32-P4 only
set(LL_LDO_NAMES esp_ldo_acquire_channel esp_ldo_release_channel esp_ldo_channel_adjust_voltage esp_ldo_dump)

# hal_gpio.c and hal_gpio_names.c
set(LL_GPIO_NAMES
    gpio_install_isr_service gpio_isr_handler_add gpio_isr_handler_remove gpio_config gpio_config_as_analog
    gpio_set_direction gpio_input_enable gpio_output_disable gpio_set_level gpio_get_level gpio_pullup_en
    gpio_pullup_dis gpio_pulldown_en gpio_pulldown_dis gpio_set_intr_type gpio_intr_enable gpio_intr_disable
    gpio_func_sel gpio_iomux_input gpio_iomux_output gpio_matrix_input gpio_matrix_output gpio_reset_pin
    gpio_hold_en gpio_hold_dis gpio_sleep_sel_en gpio_sleep_sel_dis gpio_sleep_set_direction
    gpio_sleep_set_pull_mode gpio_set_drive_capability rtc_gpio_is_valid_gpio rtc_io_number_get)

# The rest of ESP-IDF's GPIO library: no caller in a shipped image. Its own drivers still call some of them,
# so a comparison build that puts one back does not trap them.
set(LL_GPIO_TRAPS
    gpio_isr_register gpio_uninstall_isr_service gpio_output_enable gpio_od_enable gpio_od_disable
    gpio_set_pull_mode gpio_get_drive_capability gpio_get_io_config gpio_dump_io_configuration
    gpio_deep_sleep_hold_en gpio_deep_sleep_hold_dis gpio_force_hold_all gpio_force_unhold_all
    gpio_wakeup_enable gpio_wakeup_disable gpio_wakeup_enable_on_hp_periph_powerdown_sleep
    gpio_wakeup_disable_on_hp_periph_powerdown_sleep
    gpio_glitch_filter_enable gpio_glitch_filter_disable gpio_del_glitch_filter gpio_new_pin_glitch_filter
    gpio_new_flex_glitch_filter gpio_new_etm_event gpio_new_etm_task gpio_etm_event_bind_gpio
    gpio_etm_task_add_gpio gpio_etm_task_rm_gpio
    dedic_gpio_new_bundle dedic_gpio_del_bundle dedic_gpio_bundle_write dedic_gpio_bundle_read_in
    dedic_gpio_bundle_read_out dedic_gpio_get_in_mask dedic_gpio_get_in_offset dedic_gpio_get_out_mask
    dedic_gpio_get_out_offset
    rtc_gpio_init rtc_gpio_deinit rtc_gpio_get_level rtc_gpio_set_level rtc_gpio_set_direction
    rtc_gpio_set_direction_in_sleep rtc_gpio_pullup_en rtc_gpio_pullup_dis rtc_gpio_pulldown_en
    rtc_gpio_pulldown_dis rtc_gpio_set_drive_capability rtc_gpio_get_drive_capability
    rtc_gpio_iomux_func_sel rtc_gpio_iomux_input rtc_gpio_iomux_output rtc_gpio_hold_en rtc_gpio_hold_dis
    rtc_gpio_force_hold_en_all rtc_gpio_force_hold_dis_all rtc_gpio_isolate rtc_gpio_wakeup_enable
    rtc_gpio_wakeup_disable lp_gpio_connect_in_signal lp_gpio_connect_out_signal lp_gpio_matrix_input
    lp_gpio_matrix_output)
