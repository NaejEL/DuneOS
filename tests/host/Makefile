ifeq ($(origin CC),default)
CC      := gcc
endif
CFLAGS  ?= -std=c17 -O1 -g
CFLAGS  += -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L
# Ubuntu's gcc, the one of the CI, sets this by itself and warns on a write() whose result is dropped.
CFLAGS  += -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3

ROOT    := ../..

TESTS   := test_re test_i2c_decode test_known_yaml test_elf_validate \
           test_elf_scan test_appmeta test_manifest_depth test_ld2450 \
           test_input_intent test_ui_vkbd test_ui_action_menu test_enc_decode \
           test_enc_replay test_enc_reconcile test_button_debounce test_input_sleep_ready \
           test_data_path test_cc1101 test_shell_fd_guard test_settings_model \
           test_fs_perm test_sh_rights test_svc_policy test_slot_life test_recv_wait test_abort_report test_vfs_socket_asan test_captured_state test_app_heap test_app_arena \
           test_wifiscan_model test_game_intents test_pn532 test_pn532_hsu \
           test_nfc_file test_nfc_dict test_nfc_card test_nfc_ndef test_nfc_names test_nfc_read \
           test_nfc_write test_nfc_emulate test_nfc_probe \
           test_pcm_params test_es8311_seq test_tone test_ir_mode2 test_ir_decode test_ir_learn test_launcher_core test_launcher_model \
           test_ir_encode test_ir_file test_sub_file test_sub_capture \
           test_wav test_rtttl test_osal_sem test_osal_queue test_osal_mutex \
           test_tvbgone test_usb_boot_mode test_usb_touch test_splash_geom test_osal_mem \
           test_screen_idle test_battery_adc test_glob test_smbus test_captured_pool \
           test_st7789_seq test_fb_xform test_st7701_init test_captured_stdout test_load_imports \
           test_ui_icon_path test_tmpfs_store test_shell_redir_policy \
           test_stack_stash test_thread_reg test_lazy_sync test_tmpfs_readdir test_shell_run_path test_liveness test_idle_guard \
           test_msc_guard test_mtp test_sd_admin test_sd_wake test_sd_lostwrite test_sd_cli test_i2c_cli test_i2c_tools test_gpio_tools test_icon_svg test_icon_render test_iconcache_scan \
           test_prefs test_ui_theme_pref test_ui_wallpaper \
           test_settime test_sntp test_backlight_level test_backlight_pref test_backlight_dsi_order \
           test_board_info test_flash_boot test_input_prefs test_shell_bg test_shell_bg_sh test_shellpipe test_kill_cli test_idle_cli test_exec_pool test_exec_pool_single \
           test_exec_pool_s3 test_exec_write test_child_wait test_child_background test_shell_run01 test_shell_run01_sh test_shell_run01_old test_shell_exit \
           test_shell_exit_sh test_shell_exit_old test_sh_restricted test_shell_fit01 test_shell_fit01_old test_shell_fit01_vars_old test_shell_fit01_vars_sh \
           test_shell_session test_shell_blocking test_start_stop_daemon test_stdout_relay test_shell_wait test_bin_pipeline test_exec_psram \
           test_shell_exec_args test_shell_complete test_shell_complete_sh test_shell_script test_shell_script_full test_shell_handoff test_shell_handoff_full test_shell_jobs test_tmpfs_control test_bin_noargs test_bin_close\
           test_twdt_report test_gfx_band test_klog_ring \
           test_tone_ui test_ui_icon_cache test_ui_carousel_dirty test_dlog test_ui_cache_cfg test_gfx_backends test_shot test_libdisp test_wifi_netif test_netdev test_netdev_layout test_lwip_dhcps test_netdev_ifconfig test_drv_wifi test_drv_wifi_board test_wifi_ap test_httpd test_psk_file test_wifi_hosted test_raw80211 test_gfx_alpha test_gfx_wide test_gfx_font_pin test_image_dr test_ui_hint test_ui_statusbar test_poll_shim test_libdune_str test_vfs_mount test_vfs_fdtable test_vfs_wait test_vfs_dispatch test_vfs_socket test_vfs_devfs test_vfs_lfs test_vfs_fat_map test_spidev_abi test_spidev_msg test_termios test_boot_core test_vfs_console test_boot_core_hold_low test_ip5306 test_posix_time test_posix_keys test_api_layout test_posix_env test_posix_envfn test_posix_signal test_spawn_status test_spawn_args test_spawn_actions test_libdune_net test_init_after test_radar_pace test_radar_hint test_edit_buf test_edit_save test_reloc_riscv test_companion test_fwupd test_fwupd_hash posix_suite/test_psx_harness test_auth

# SCHED-02
TESTS += test_bare_image

# The WiFi companion
TESTS += test_hosted_rpc test_hosted_link test_hosted test_hosted_sdio test_hal_ll_sdmmc test_sdmmc_turn test_sd_native test_hosted_sdmmc
# The kernel without ESP-IDF
TESTS += test_reloc_arm test_boot_record
# MEASURE-01
TESTS += test_measure

# BENCH-FIX-01
TESTS += test_settings_menu test_net_exclusive test_exec_replay

# PWR-03
TESTS += test_pm_lock

# NET-RAM-01
TESTS += test_netmem test_netmem_silent test_netmem_probe test_netmem_bringup

# NET-RAM-02
TESTS += test_wifi_policy test_lwipstats test_lwipstats_file test_heap_regions
TESTS += test_chunk_pool test_heap_map test_heap_map_64 test_heap_map_psram

# The heap: the allocator, then the memory of each chip
HEAP_CHIPS := esp32 esp32s3 esp32s3_psram esp32p4 rp2350
TESTS += test_dheap test_dheap_debug test_dheap_grain8 $(addprefix test_dheap_,$(HEAP_CHIPS)) test_multi_heap_dheap

# IDF-611-01: the log line has a console handle of its own
TESTS += test_log_line

# The USB device: descriptors, TinyUSB's OS layer, the stack against a fake controller
TESTS += test_usb_desc_1 test_usb_desc_2 test_usb_desc_3 test_usb_desc_4 test_usb_desc_5 test_tusb_osal test_usb_device

# WIFI-BLOB-02
TESTS += test_osal_evgrp test_osal_utimer test_osal_misc
TESTS += test_wifi_blob_osi test_wifi_blob_events

# OSAL-05A, OSAL-05B
TESTS += test_osal_conformance test_osal_conformance_runner test_osal_conformance_freertos

# OSAL-05 AC15: the two-core tests of that suite against a backend with a fault seeded in
TESTS += test_osal_conformance_faults test_osal_conformance_faults_freertos

# APP-DATA-01
TESTS += test_share_path

# PINMUX-01
TESTS += test_pinmux test_drv_i2c_ungrouped test_i2c_bus test_thread_place

# The AXP202 power chip: its driver, its battery backend
TESTS += test_axp202 test_axp202_battery

# Touch: controller, event ring, gestures; the carousel under a finger
TESTS += test_touch test_touch_ft6236 test_touch_cst3530 test_btn_click test_ui_statusbar_round test_ui_one_way test_spidev_msg_words test_ui_carousel_drag test_evtest_fmt_touch

# HAL-LL-01: the LEDC divider arithmetic of hal_pwm.c, a header with no SDK include
TESTS += test_hal_ll_pwm test_hal_ll_uart
TESTS += test_console_dev_1 test_console_dev_2 test_console_dev_3 test_console_dev_4

# HAL-LL-01 LL-5: the I2C transfer engine of hal_i2c.c (ll_i2c_xfer.h), the shipped text, against a
# register-level fake of the I2C block, once per chip shape
TESTS += test_hal_ll_i2c_esp32 test_hal_ll_i2c_s3 test_hal_ll_i2c_p4

# The SPI transfer engine of hal_spi.c (ll_spi_xfer.h), the shipped text, against a fake controller,
# once per way the DMA is attached; and the SD card protocol against a simulated card
TESTS += test_hal_ll_spi_esp32 test_hal_ll_spi_s3 test_sd_card

# HAL-LL-01 LL-7: the shipped hal_gpio.c, staged so that its quoted includes reach ll_gpio_fake/,
# against a recording fake of the GPIO block on the three chip layouts
GPIO_HAL    := $(ROOT)/arch/xtensa_esp32s3/hal
GPIO_CHIPS  := esp32 esp32s3 esp32p4
TESTS += $(addprefix test_hal_ll_gpio_,$(GPIO_CHIPS))

gpio_stage/hal_gpio.c: $(GPIO_HAL)/hal_gpio.c $(GPIO_HAL)/hal_gpio_names.c $(GPIO_HAL)/hal_gpio_priv.h
	mkdir -p gpio_stage
	cp $(GPIO_HAL)/hal_gpio.c $(GPIO_HAL)/hal_gpio_names.c $(GPIO_HAL)/hal_gpio_priv.h gpio_stage/

test_hal_ll_gpio_esp32: test_hal_ll_gpio.c gpio_stage/hal_gpio.c $(wildcard ll_gpio_fake/*.h ll_gpio_fake/*/*.h) $(GPIO_HAL)/ll_pad.h $(ROOT)/kernel/duneos_kernel/include/duneos/hal_usb.h tassert.h
	$(CC) $(CFLAGS) -DFAKE_ESP32 -Ill_gpio_fake -I$(GPIO_HAL) -I$(KINC) test_hal_ll_gpio.c -o $@
test_hal_ll_gpio_esp32s3: test_hal_ll_gpio.c gpio_stage/hal_gpio.c $(wildcard ll_gpio_fake/*.h ll_gpio_fake/*/*.h) $(GPIO_HAL)/ll_pad.h $(ROOT)/kernel/duneos_kernel/include/duneos/hal_usb.h tassert.h
	$(CC) $(CFLAGS) -DFAKE_ESP32S3 -Ill_gpio_fake -I$(GPIO_HAL) -I$(KINC) test_hal_ll_gpio.c -o $@
test_hal_ll_gpio_esp32p4: test_hal_ll_gpio.c gpio_stage/hal_gpio.c $(wildcard ll_gpio_fake/*.h ll_gpio_fake/*/*.h) $(GPIO_HAL)/ll_pad.h $(ROOT)/kernel/duneos_kernel/include/duneos/hal_usb.h tassert.h
	$(CC) $(CFLAGS) -DFAKE_ESP32P4 -Ill_gpio_fake -I$(GPIO_HAL) -I$(KINC) test_hal_ll_gpio.c -o $@

# The encoder's counting engine (ll_pcnt_enc.h) and its decoder over a model of the pulse counter
TESTS += test_hal_ll_pcnt
test_hal_ll_pcnt: test_hal_ll_pcnt.c $(GPIO_HAL)/ll_pcnt_enc.h fake_pcnt/hal/pcnt_ll.h \
                  $(ROOT)/kernel/duneos_kernel/src/drivers/input/enc_decode.c tassert.h
	$(CC) $(CFLAGS) -DLL_PCNT_HOST_TEST -I$(GPIO_HAL) -Ifake_pcnt -I$(ROOT)/kernel/duneos_kernel/src/drivers/input test_hal_ll_pcnt.c \
	    $(ROOT)/kernel/duneos_kernel/src/drivers/input/enc_decode.c -o $@

# The infrared and strip HALs over ll_rmt.c, staged so that their quoted ll_idf.h is the stand-in,
# against a model of the RMT on the two chips that have one in use
TESTS += test_hal_ll_rmt_esp32 test_hal_ll_rmt_s3
RMTLL_FILES := hal_ir.c hal_ledstrip.c ll_rmt.c ll_rmt.h ll_rmt_xfer.h
RMTLL_STAGE := $(addprefix rmt_stage/,$(RMTLL_FILES))
$(RMTLL_STAGE): rmt_stage/%: $(GPIO_HAL)/%
	mkdir -p rmt_stage
	cp $< $@
RMTLL_DEPS := test_hal_ll_rmt.c $(RMTLL_STAGE) $(wildcard fake_rmt/*.h fake_rmt/*/*.h) \
              $(ROOT)/kernel/duneos_kernel/src/drivers/ir/rf_tx_pack.c $(ROOT)/lib/ledstrip/ledstrip_core.c tassert.h
RMTLL_CC    = $(CC) $(CFLAGS) $(RMTLL_CHIP) -Ifake_rmt -Irmt_stage -I$(ROOT)/kernel/duneos_kernel/include \
              -I$(ROOT)/lib/ledstrip/include test_hal_ll_rmt.c $(ROOT)/kernel/duneos_kernel/src/drivers/ir/rf_tx_pack.c \
              $(ROOT)/lib/ledstrip/ledstrip_core.c -o $@
test_hal_ll_rmt_esp32: RMTLL_CHIP := -DFAKE_ESP32
test_hal_ll_rmt_esp32: $(RMTLL_DEPS)
	$(RMTLL_CC)
test_hal_ll_rmt_s3: $(RMTLL_DEPS)
	$(RMTLL_CC)

# The I2S HAL, its ring and its divider, staged so that its quoted ll_idf.h and ll_gdma.h are the
# stand-ins, against a model of the cyclic DMA
TESTS += test_hal_ll_i2s
I2SLL_STAGE := $(addprefix i2s_stage/,hal_i2s.c ll_pcm_ring.h ll_i2s_div.h)
$(I2SLL_STAGE): i2s_stage/%: $(GPIO_HAL)/%
	mkdir -p i2s_stage
	cp $< $@
test_hal_ll_i2s: test_hal_ll_i2s.c $(I2SLL_STAGE) $(wildcard fake_i2s/*.h fake_i2s/*/*.h) tassert.h
	$(CC) $(CFLAGS) -Ifake_i2s -Ii2s_stage -I$(ROOT)/kernel/duneos_kernel/include test_hal_ll_i2s.c -o $@

# The interrupt lines (ll_intr.c) over a model of the cores, for each chip
TESTS += test_hal_ll_intr_s3 test_hal_ll_intr_esp32 test_hal_ll_intr_p4 test_hal_ll_intr_c3
INTRLL_CC = $(CC) $(CFLAGS) $(INTRLL_CHIP) -no-pie -fno-pie -Ifake_intr -I$(GPIO_HAL) -I$(ROOT)/kernel/duneos_kernel/include \
            test_hal_ll_intr.c -lpthread -o $@
test_hal_ll_intr_s3: INTRLL_CHIP := -D__XTENSA__=1
test_hal_ll_intr_esp32: INTRLL_CHIP := -D__XTENSA__=1 -DCONFIG_IDF_TARGET_ESP32=1
test_hal_ll_intr_c3: INTRLL_CHIP := -DFAKE_ONE_CORE=1
test_hal_ll_intr_s3 test_hal_ll_intr_esp32 test_hal_ll_intr_p4 test_hal_ll_intr_c3: test_hal_ll_intr.c $(GPIO_HAL)/ll_intr.c $(GPIO_HAL)/ll_intr.h \
                    $(wildcard fake_intr/*.h fake_intr/*/*.h) tassert.h
	$(INTRLL_CC)

# The clock and reset gates (ll_gates.c) over one flag per gate
TESTS += test_hal_ll_gates
GATES_STAGE := gates_stage/ll_gates.c gates_stage/ll_gates.h
$(GATES_STAGE): gates_stage/%: $(GPIO_HAL)/%
	mkdir -p gates_stage
	cp $< $@
test_hal_ll_gates: test_hal_ll_gates.c $(GATES_STAGE) $(wildcard fake_gates/*.h fake_gates/*/*.h) tassert.h
	$(CC) $(CFLAGS) -Ifake_gates -Igates_stage -I$(ROOT)/kernel/duneos_kernel/include test_hal_ll_gates.c -o $@

# The analog side (ll_analog.c) for each chip, and the RTC block's interrupt (ll_rtc_intr.c)
TESTS += test_hal_ll_analog_s3 test_hal_ll_analog_esp32 test_hal_ll_analog_p4 test_hal_ll_rtc_intr
ANALOG_STAGE := $(addprefix analog_stage/,ll_analog.c ll_rtc_intr.c ll_intr.h)
$(ANALOG_STAGE): analog_stage/%: $(GPIO_HAL)/%
	mkdir -p analog_stage
	cp $< $@
test_hal_ll_analog_s3: ANALOG_CHIP := ESP32S3
test_hal_ll_analog_esp32: ANALOG_CHIP := ESP32
test_hal_ll_analog_p4: ANALOG_CHIP := ESP32P4
test_hal_ll_analog_s3 test_hal_ll_analog_esp32 test_hal_ll_analog_p4: test_hal_ll_analog.c $(ANALOG_STAGE) \
                    $(wildcard fake_analog/*.h fake_analog/*/*.h) tassert.h
	$(CC) $(CFLAGS) -DCONFIG_IDF_TARGET_$(ANALOG_CHIP)=1 -Ifake_analog -Ianalog_stage \
	    -I$(ROOT)/kernel/duneos_kernel/include test_hal_ll_analog.c -lpthread -o $@
test_hal_ll_rtc_intr: test_hal_ll_rtc_intr.c $(ANALOG_STAGE) $(wildcard fake_rtcintr/*.h fake_rtcintr/*/*.h fake_intr/*.h fake_intr/*/*.h) tassert.h
	$(CC) $(CFLAGS) -Ifake_rtcintr -Ifake_intr -Ianalog_stage -I$(ROOT)/kernel/duneos_kernel/include \
	    test_hal_ll_rtc_intr.c -lpthread -o $@

# The ESP32-P4's display and its pixel accelerator (hal_dsi_display.c, ll_ppa.c). The DMA's addresses are 32 bits.
TESTS += test_hal_ll_dsi
DSI_STAGE := $(addprefix dsi_stage/,hal_dsi_display.c ll_ppa.c ll_ppa.h ll_ppa_fit.h ll_dma2d.h ll_dsi_timing.h)
$(DSI_STAGE): dsi_stage/%: $(ROOT)/arch/riscv32/hal/%
	mkdir -p dsi_stage
	cp $< $@
test_hal_ll_dsi: test_hal_ll_dsi.c $(DSI_STAGE) $(wildcard fake_dsi/*.h fake_dsi/*/*.h) tassert.h
	$(CC) $(CFLAGS) -no-pie -fno-pie -Ifake_dsi -Idsi_stage -I$(ROOT)/kernel/duneos_kernel/include test_hal_ll_dsi.c -o $@

# The ESP32-P4's own supply outputs (ll_ldo.c)
TESTS += test_hal_ll_ldo
ldo_stage/ll_ldo.c: $(ROOT)/arch/riscv32/hal/ll_ldo.c
	mkdir -p ldo_stage
	cp $< $@
test_hal_ll_ldo: test_hal_ll_ldo.c ldo_stage/ll_ldo.c $(wildcard fake_ldo/*.h fake_ldo/*/*.h) tassert.h
	$(CC) $(CFLAGS) -Ifake_ldo -Ildo_stage -I$(ROOT)/kernel/duneos_kernel/include test_hal_ll_ldo.c -o $@

# LED-01: the strip arithmetic shared by the kernel node and the SDK, and the SDK's colour maths
LEDSTRIP_INC := -I$(ROOT)/lib/ledstrip/include
LEDSTRIP_SRC := $(ROOT)/lib/ledstrip/ledstrip_core.c
LEDSTRIP_HDR := $(ROOT)/lib/ledstrip/include/duneos/ledstrip_core.h
TESTS += test_ledstrip_timing test_ledstrip_frame test_ledstrip_stage

test_ledstrip_stage: test_ledstrip_stage.c $(ROOT)/lib/ledstrip/include/duneos/ledstrip_stage.h tassert.h
	$(CC) $(CFLAGS) $(LEDSTRIP_INC) test_ledstrip_stage.c -o $@

test_ledstrip_timing: test_ledstrip_timing.c $(LEDSTRIP_SRC) $(LEDSTRIP_HDR) tassert.h
	$(CC) $(CFLAGS) $(LEDSTRIP_INC) test_ledstrip_timing.c $(LEDSTRIP_SRC) -o $@

test_ledstrip_frame: test_ledstrip_frame.c $(LEDSTRIP_SRC) $(LEDSTRIP_HDR) tassert.h
	$(CC) $(CFLAGS) $(LEDSTRIP_INC) test_ledstrip_frame.c $(LEDSTRIP_SRC) -o $@

# The SDK colour maths and effect engine (sdk/led), over the host libm for the references.
LED_INC   := -I$(ROOT)/sdk/led/include -I$(ROOT)/lib/ledstrip/include -I$(ROOT)/kernel/duneos_kernel/include
LED_SRC   := $(wildcard $(ROOT)/sdk/led/led_*.c) $(wildcard $(ROOT)/lib/ledfx/led_*.c) $(LEDSTRIP_SRC) led_wrap_ioctl.c
LED_HDR   := $(wildcard $(ROOT)/sdk/led/include/duneos/*.h) $(LEDSTRIP_HDR)
LED_TESTS := test_led_math test_led_color test_led_tables test_led_perceptual test_led_gradient \
             test_led_blend test_led_noise test_led_output test_led_fx test_led_strip test_led_snippet
TESTS += $(LED_TESTS)

$(LED_TESTS): %: %.c $(LED_SRC) $(LED_HDR) tassert.h
	$(CC) $(CFLAGS) $(LED_INC) $< $(LED_SRC) -lm -Wl,--wrap=ioctl -o $@

# LED-RING-01: the ring's pure unit and the policy helper, over lib/ledfx.
TESTS += test_ledring test_led_ring_policy

test_ledring: test_ledring.c $(ROOT)/lib/ledstrip/ledring.c $(LED_SRC) $(LED_HDR) \
              $(ROOT)/lib/ledstrip/include/duneos/ledring.h tassert.h
	$(CC) $(CFLAGS) $(LED_INC) test_ledring.c $(ROOT)/lib/ledstrip/ledring.c $(LED_SRC) -lm -Wl,--wrap=ioctl -o $@

# The table of theme palettes a ring board's board_config.h carries, as bspgen writes it
# (tools/dbt/board_facts.py: standard library only), for test_led_ring_policy to compare with lib/ledfx.
ledring_theme_table.gen.h: $(ROOT)/tools/dbt/board_facts.py $(ROOT)/sdk/ui/include/duneos/ui_themes_table.h \
                           $(ROOT)/sdk/ui/include/duneos/ui_themes.h $(ROOT)/lib/ledfx/led_tables.c
	PYTHONPATH=$(ROOT)/tools python3 -c "from dbt import board_facts; print(chr(10).join(board_facts.ledring_theme_defines()))" > $@

test_led_ring_policy: test_led_ring_policy.c ledring_theme_table.gen.h $(ROOT)/lib/ledstrip/ledring.c $(LED_SRC) $(LED_HDR) \
                      $(ROOT)/sdk/ui/include/duneos/ui_themes_table.h tassert.h
	$(CC) $(CFLAGS) $(LED_INC) -I. -I$(ROOT)/sdk/ui/include test_led_ring_policy.c \
	    $(ROOT)/lib/ledstrip/ledring.c $(ROOT)/sdk/led/ring_prefs.c $(LED_SRC) -lm -Wl,--wrap=ioctl -o $@

# BALA-01 (rules at the end of the file)
TESTS += test_control test_m5bala test_bala_sim test_bala_ctrl test_bala_cmd test_bala_conf
TESTS += test_bala_log test_bala_cli test_bala_ident test_bala_safe test_bala_run test_bala_led
TESTS += test_bala_rec test_bala_screen test_tail_follow
TESTS += test_ui_gauge test_bala_fmath

# BALA-02: the web remote (rules at the end of the file)
TESTS += test_getentropy test_httpd_sock test_drive_remote test_httpc test_bala_remote test_bala_remote_client test_bala_remote_addrs test_bala_led_remote

# NET-SVC-01 (rules at the end of the file)
TESTS += test_ap_auth test_ifupdown test_networking

# BALA-01 IMU
TESTS += test_imu_mpu

# SUBGHZ-04
TESTS += test_rf_tx_pack test_sub_rolling test_sub_decode test_sub_encode test_sub_region

# MAIN-FIX-02 (rules at the end of the file)
TESTS += test_free_output test_cdc_tx test_shell_one_write test_shell_one_write_sh

# The conformance suite's host oracle: every area app of apps/user/posix_suite built
# against the host libc through the harness. A case that is not board-only must PASS.
PSX_DIR   := $(ROOT)/apps/user/posix_suite
PSX_AREAS := threads sync time timeconv fs fdio signals spawn sockets ifaces libc libcfmt mathexp mathpow mathsin mathatan mathhyp mathahyp mathsinf mathhypf mathspecial mathgamma mathlgamma mathexpf mathspecialf mathround matharith
PSX_BINS  := $(addprefix posix_suite/run_,$(PSX_AREAS))
# glibc's fortified write() is warn_unused_result; the harness writes to stdout and has
# nothing to do on a short write, and its sources are digested into the board results.
PSX_CFLAGS := -Wno-unused-result

posix_suite/test_psx_harness: posix_suite/test_psx_harness.c $(PSX_DIR)/harness/psx.c $(PSX_DIR)/harness/psx.h tassert.h
	$(CC) $(CFLAGS) $(PSX_CFLAGS) -DPSX_HOST -pthread -I$(PSX_DIR)/harness posix_suite/test_psx_harness.c $(PSX_DIR)/harness/psx.c -o $@

define psx_rule
posix_suite/run_$(1): $(PSX_DIR)/$(1)/$(1).c $(PSX_DIR)/harness/psx.c $(PSX_DIR)/harness/psx_net.c $(PSX_DIR)/harness/psx.h posix_suite/host_main.c
	$$(CC) $$(CFLAGS) $$(PSX_CFLAGS) -DPSX_HOST -pthread -I$(PSX_DIR)/harness $$< $(PSX_DIR)/harness/psx.c $(PSX_DIR)/harness/psx_net.c \
	    posix_suite/host_main.c -lm -o $$@
endef
$(foreach area,$(PSX_AREAS),$(eval $(call psx_rule,$(area))))

# The shared pure ELF32 reader (ADR 043): one source, one include dir, for the
# kernel-side suites and the SDK-side one alike.
ELF_INC := -I$(ROOT)/lib/elf/include
ELF_SRC := $(ROOT)/lib/elf/elf_parse.c
ELF_HDR := $(ROOT)/lib/elf/include/duneos/elf_parse.h \
           $(ROOT)/lib/elf/include/duneos/elf.h
LIMITS_HDR := $(ROOT)/lib/elf/include/duneos/loader_limits.h
LOADER_INC := -I$(ROOT)/kernel/duneos_loader/include
APPMETA_SRC := $(ROOT)/sdk/app/libappmeta.c
CJSON_INC := -I$(ROOT)/third_party/cjson
CJSON_SRC := $(ROOT)/third_party/cjson/cJSON.c

# Fuzzing (LEG-26). libFuzzer needs clang; override FUZZ_CC for another one.
FUZZ_CC        ?= clang
FUZZ_SECONDS   ?= 60
FUZZ_CORPUS    ?= fuzz_corpus
FUZZ_ARTIFACTS ?= fuzz_artifacts
FUZZ_CFLAGS    ?= -std=c17 -O1 -g -Wall -Wextra -Werror \
                  -fsanitize=fuzzer,address,undefined \
                  -fno-sanitize-recover=all


# Host-compilable kernel units with no test of their own yet: compiled here so
# the host build breaks the moment they regain a target-only dependency.
HOSTUNITS := elf_parse.o

all: $(TESTS) $(HOSTUNITS) $(PSX_BINS)

elf_parse.o: $(ELF_SRC) $(ELF_HDR)
	$(CC) $(CFLAGS) $(ELF_INC) -c $< -o $@

test_re: test_re.c $(ROOT)/sdk/re/re.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/re/include test_re.c $(ROOT)/sdk/re/re.c -o $@

test_glob: test_glob.c $(ROOT)/sdk/re/glob.c $(ROOT)/sdk/re/include/duneos/glob.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/re/include test_glob.c $(ROOT)/sdk/re/glob.c -o $@

test_smbus: test_smbus.c $(ROOT)/sdk/i2c/smbus.c $(ROOT)/sdk/i2c/include/duneos/smbus.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/i2c/include -I$(ROOT)/kernel/duneos_kernel/include test_smbus.c $(ROOT)/sdk/i2c/smbus.c -o $@

test_i2c_decode: test_i2c_decode.c $(ROOT)/sdk/proto/i2c_decode.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/proto/include test_i2c_decode.c $(ROOT)/sdk/proto/i2c_decode.c -o $@

# DATA-02: the store-location helpers call duneos_data_path(); the test
# defines it (and mkdir()) itself, so libdune.h is the only kernel piece used.
test_known_yaml: test_known_yaml.c known_yaml_cases.h tassert.h \
                 $(ROOT)/sdk/net/known_yaml.c \
                 $(ROOT)/sdk/net/include/duneos/known_yaml.h \
                 $(ROOT)/kernel/duneos_kernel/include/duneos/libdune.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_known_yaml.c \
	    $(ROOT)/sdk/net/known_yaml.c -o $@

test_sntp: test_sntp.c $(ROOT)/apps/system/ntpd/sntp.c \
           $(ROOT)/apps/system/ntpd/sntp.h tassert.h
	$(CC) $(CFLAGS) -DSNTP_PURE_ONLY -I$(ROOT)/apps/system/ntpd test_sntp.c \
	    $(ROOT)/apps/system/ntpd/sntp.c -o $@

test_ld2450: test_ld2450.c $(ROOT)/sdk/sensor/libld2450.c \
             $(ROOT)/sdk/sensor/include/duneos/ld2450.h \
             $(ROOT)/kernel/duneos_kernel/src/drivers/termios_dev.c \
             $(ROOT)/libdune/src/libdune_termios.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/sensor/include \
	    -I$(ROOT)/kernel/duneos_kernel/src/drivers \
	    -I$(ROOT)/kernel/duneos_kernel/include test_ld2450.c \
	    $(ROOT)/sdk/sensor/libld2450.c \
	    $(ROOT)/kernel/duneos_kernel/src/drivers/termios_dev.c \
	    $(ROOT)/libdune/src/libdune_termios.c -o $@

# The two pure halves of the input-portability layer. Both are compiled with the
# same -Wall -Wextra -Werror as everything else here, which is the gate that
# keeps them free of ESP-IDF, FreeRTOS and any fd: a dependency creeping back in
# breaks this build before it reaches a board.
test_input_intent: test_input_intent.c $(ROOT)/sdk/input/libinput.c \
                   $(ROOT)/sdk/input/include/duneos/input.h \
                   $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/input/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_input_intent.c $(ROOT)/sdk/input/libinput.c -o $@

# SETTINGS-07: the input preferences applied to a topology, from the shipped core.
test_input_prefs: test_input_prefs.c $(ROOT)/sdk/input/libinput.c \
                  $(ROOT)/sdk/input/include/duneos/input.h \
                  $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/input/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_input_prefs.c $(ROOT)/sdk/input/libinput.c -o $@

# INPUT-03c: what an intent means to snake and tetris, compiled from the SHIPPED
# sdk/game/game_intents.c with the shipped libinput core (for the has_keyboard
# branch and the hint labels). -Werror here keeps the mapping free of ESP-IDF,
# FreeRTOS, gfx and any fd.
test_game_intents: test_game_intents.c $(ROOT)/sdk/game/game_intents.c \
                   $(ROOT)/sdk/game/include/duneos/game_intents.h \
                   $(ROOT)/sdk/input/libinput.c $(ROOT)/sdk/input/include/duneos/input.h \
                   $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/game/include -I$(ROOT)/sdk/input/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_game_intents.c $(ROOT)/sdk/game/game_intents.c \
	    $(ROOT)/sdk/input/libinput.c -o $@

EDIT_DIR := $(ROOT)/apps/system/bin/edit

# EDIT-01: the text model and the atomic save of `edit`, the shipped files.
test_edit_buf: test_edit_buf.c $(EDIT_DIR)/edit_buf.c $(EDIT_DIR)/edit_buf.h tassert.h
	$(CC) $(CFLAGS) -I$(EDIT_DIR) test_edit_buf.c $(EDIT_DIR)/edit_buf.c -o $@

test_edit_save: test_edit_save.c $(EDIT_DIR)/edit_save.c $(EDIT_DIR)/edit_save.h tassert.h
	$(CC) $(CFLAGS) -I$(EDIT_DIR) test_edit_save.c $(EDIT_DIR)/edit_save.c -o $@

test_ui_vkbd: test_ui_vkbd.c $(ROOT)/sdk/ui/ui_vkbd.c \
              $(ROOT)/sdk/ui/include/duneos/ui_vkbd.h \
              $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_ui_vkbd.c $(ROOT)/sdk/ui/ui_vkbd.c -o $@

# ASSETS-01 / ICONS-02: the icon cache search path (SD before flash), the slot
# sizes of each board and the carousel's 1:1 blit, from the SHIPPED
# sdk/ui/ui_carousel.c and ui_themes.c with the gfx/ui/image symbols stubbed.
test_ui_icon_path: test_ui_icon_path.c $(ROOT)/sdk/ui/ui_carousel.c \
                   theme_model.c theme_model.h $(ROOT)/sdk/ui/ui_themes.c \
                   $(ROOT)/sdk/ui/include/duneos/ui_carousel.h \
                   $(ROOT)/sdk/ui/include/duneos/ui_themes.h \
                   $(ROOT)/sdk/ui/include/duneos/ui_themes_table.h \
                   $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/sdk/image/include -I$(ROOT)/kernel/duneos_kernel/include \
	    test_ui_icon_path.c $(ROOT)/sdk/ui/ui_carousel.c theme_model.c -o $@

# SETTINGS-02: the system theme. The test includes the SHIPPED ui_themes.c through
# theme_model.c, which serves the theme file from memory (to clear its per-process
# state between cases) and links the shipped ui.c, with
# gfx and the pref calls stubbed.
test_ui_theme_pref: test_ui_theme_pref.c $(ROOT)/sdk/ui/ui.c $(ROOT)/sdk/ui/ui_themes.c \
                    theme_model.c theme_model.h \
                    $(ROOT)/sdk/ui/include/duneos/ui.h \
                    $(ROOT)/sdk/ui/include/duneos/ui_themes.h \
                    $(ROOT)/sdk/ui/include/duneos/ui_themes_table.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_ui_theme_pref.c $(ROOT)/sdk/ui/ui.c -o $@

# SETTINGS-08: the wallpaper pref, its save and the streamed draw, from the
# SHIPPED sdk/ui/ui_wallpaper.c (included by the test), with the file calls,
# malloc, gfx and the pref stubbed.
test_ui_wallpaper: test_ui_wallpaper.c $(ROOT)/sdk/ui/ui_wallpaper.c \
                   $(ROOT)/sdk/ui/include/duneos/ui_wallpaper.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/sdk/image/include -I$(ROOT)/kernel/duneos_kernel/include \
	    test_ui_wallpaper.c -o $@

# TEMBED-UI-02: the decoded icon cache, from the SHIPPED sdk/ui/ui_icon_cache.c
# (included by the test) with open/read/close/malloc counted.
test_ui_icon_cache: test_ui_icon_cache.c $(ROOT)/sdk/ui/ui_icon_cache.c \
                    $(ROOT)/sdk/ui/include/duneos/ui_icon_cache.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include -I$(ROOT)/sdk/image/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_ui_icon_cache.c -o $@

# TEMBED-UI-02: the carousel's dirty rectangles and partial repaint, from the
# SHIPPED ui_carousel.c and ui_themes.c with gfx and ui stubbed onto canvases.
test_ui_carousel_dirty: test_ui_carousel_dirty.c $(ROOT)/sdk/ui/ui_carousel.c \
                        theme_model.c theme_model.h $(ROOT)/sdk/ui/ui_themes.c \
                        $(ROOT)/sdk/ui/include/duneos/ui_carousel.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/sdk/image/include -I$(ROOT)/kernel/duneos_kernel/include \
	    test_ui_carousel_dirty.c $(ROOT)/sdk/ui/ui_carousel.c \
	    theme_model.c -o $@

test_ui_carousel_drag: test_ui_carousel_drag.c $(ROOT)/sdk/ui/ui_carousel.c theme_model.c theme_model.h \
                       $(ROOT)/sdk/ui/ui_themes.c $(ROOT)/sdk/ui/include/duneos/ui_carousel.h tassert.h
	$(CC) $(CFLAGS) -DDUNEOS_HAVE_TOUCH=1 -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/sdk/image/include -I$(KINC) test_ui_carousel_drag.c $(ROOT)/sdk/ui/ui_carousel.c \
	    theme_model.c -o $@

# TEMBED-UI-02: dlog's SD-only path, from the SHIPPED sdk/log/dlog.c (included).
test_dlog: test_dlog.c $(ROOT)/sdk/log/dlog.c $(ROOT)/sdk/log/logfmt.c $(ROOT)/sdk/log/include/duneos/dlog.h \
           $(ROOT)/sdk/log/include/duneos/logfmt.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/log/include test_dlog.c -o $@

# TEMBED-UI-02: on a board without /dev/fb0 (nofb0/_board.h) the pixel caches are
# compiled out and the headers answer "no cache".
test_ui_cache_cfg: test_ui_cache_cfg.c $(ROOT)/sdk/ui/include/duneos/ui_cache_cfg.h \
                   $(ROOT)/sdk/ui/include/duneos/ui_icon_cache.h \
                   $(ROOT)/sdk/ui/include/duneos/ui_wallpaper.h tassert.h nofb0/_board.h
	$(CC) $(CFLAGS) -Inofb0 -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_ui_cache_cfg.c -o $@

# The board's display backend alone is compiled (sdk/display/gfx_backends.h).
test_gfx_backends: test_gfx_backends.c $(ROOT)/sdk/display/gfx_backends.h \
                   $(ROOT)/sdk/display/gfx_priv.h tassert.h nofb0/_board.h
	$(CC) $(CFLAGS) -Inofb0 -I$(ROOT)/sdk/display -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_gfx_backends.c -o $@

test_ui_one_way: test_ui_one_way.c $(ROOT)/sdk/ui/ui_action_menu.c $(ROOT)/sdk/ui/include/duneos/ui_step.h tassert.h
	$(CC) $(CFLAGS) -DDUNEOS_INPUT_ONE_WAY=1 -I$(ROOT)/sdk/ui/include -I$(KINC) test_ui_one_way.c \
	    $(ROOT)/sdk/ui/ui_action_menu.c -o $@

test_ui_action_menu: test_ui_action_menu.c $(ROOT)/sdk/ui/ui_action_menu.c \
                     $(ROOT)/sdk/ui/include/duneos/ui_action_menu.h \
                     $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_ui_action_menu.c $(ROOT)/sdk/ui/ui_action_menu.c -o $@

# ENC-01: the encoder count -> detent decode, compiled from the SHIPPED kernel
# source. -Werror here is what keeps it free of ESP-IDF and FreeRTOS, so both HAL
# backends can keep calling it from ISR and task context alike.
ENC_DIR := $(ROOT)/kernel/duneos_kernel/src/drivers/input
test_enc_decode: test_enc_decode.c $(ENC_DIR)/enc_decode.c $(ENC_DIR)/enc_decode.h tassert.h
	$(CC) $(CFLAGS) -I$(ENC_DIR) test_enc_decode.c $(ENC_DIR)/enc_decode.c -o $@

# ENC-02: A/B pin traces through a model of the PCNT unit as hal_encoder.c
# configures it, feeding the SHIPPED decode.
test_enc_replay: test_enc_replay.c $(ENC_DIR)/enc_decode.c $(ENC_DIR)/enc_decode.h tassert.h
	$(CC) $(CFLAGS) -I$(ENC_DIR) test_enc_replay.c $(ENC_DIR)/enc_decode.c -o $@

# SETTINGS-02: duneos_pref_get/set from the SHIPPED libdune_prefs.c, on an
# in-memory model of open/read/write/rename.
test_prefs: test_prefs.c $(ROOT)/libdune/src/libdune_prefs.c \
            $(ROOT)/kernel/duneos_kernel/include/duneos/libdune.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/kernel/duneos_kernel/include \
	    test_prefs.c $(ROOT)/libdune/src/libdune_prefs.c -o $@

# POSIX-02: the pure libc functions libdune defines, from the SHIPPED sources.
# Renamed dune_* so the host libc's own copies are not what the test runs.
LIBDUNE_STR_SRC := $(ROOT)/libdune/src/libdune_strto.c \
                   $(ROOT)/libdune/src/libdune_strtok.c \
                   $(ROOT)/libdune/src/libdune_rand.c \
                   $(ROOT)/libdune/src/libdune_strdup.c
LIBDUNE_STR_REN := -Dstrtoll=dune_strtoll -Dstrtoull=dune_strtoull \
                   -Datoll=dune_atoll -Datol=dune_atol -Dstrtok=dune_strtok \
                   -Drand=dune_rand -Dsrand=dune_srand -Dstrdup=dune_strdup \
                   -Dstrndup=dune_strndup
test_libdune_str: test_libdune_str.c $(LIBDUNE_STR_SRC) tassert.h
	$(CC) $(CFLAGS) $(LIBDUNE_STR_REN) test_libdune_str.c \
	    $(LIBDUNE_STR_SRC) -o $@

# POSIX-06: gai_strerror and inet_ntoa from the SHIPPED libdune/src/libdune_net.c.
test_libdune_net: test_libdune_net.c $(ROOT)/libdune/src/libdune_net.c \
                  $(ROOT)/kernel/duneos_kernel/include/duneos/socket.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/kernel/duneos_kernel/include \
	    -Dgai_strerror=dune_gai_strerror -Dinet_ntoa=dune_inet_ntoa \
	    -Dinet_ntop=fake_inet_ntop \
	    test_libdune_net.c $(ROOT)/libdune/src/libdune_net.c -o $@

# DATA-01: compiled from the SHIPPED libdune/src/libdune_data.c. The test
# defines mkdir() and duneos_fs_info() itself, so each case sets what /data
# looks like and counts the directory creations.
test_data_path: test_data_path.c $(ROOT)/libdune/src/libdune_data.c \
                $(ROOT)/kernel/duneos_kernel/include/duneos/libdune.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/kernel/duneos_kernel/include \
	    test_data_path.c $(ROOT)/libdune/src/libdune_data.c -o $@

# APP-DATA-01: the read-only share lookup, compiled from the SHIPPED source; stat()
# is stubbed by the test. The nm check keeps the helpers allocation-free.
test_share_path: test_share_path.c $(ROOT)/libdune/src/libdune_share.c \
                 $(ROOT)/kernel/duneos_kernel/include/duneos/libdune.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/kernel/duneos_kernel/include -c \
	    $(ROOT)/libdune/src/libdune_share.c -o $@.o
	! nm $@.o | grep -E ' U (malloc|calloc|realloc)$$'
	$(CC) $(CFLAGS) -I$(ROOT)/kernel/duneos_kernel/include \
	    test_share_path.c $(ROOT)/libdune/src/libdune_share.c -o $@

# PERM-01: the kernel's FS_WRITE decision, compiled from the SHIPPED source.
# -Werror here is what keeps fs_perm.c free of ESP-IDF and FreeRTOS.
KSRC := $(ROOT)/kernel/duneos_kernel/src
KINC := $(ROOT)/kernel/duneos_kernel/include

# CAT-CTRLC-01: the line discipline's pure unit and the terminal session over it
TESTS += test_n_tty test_tty_session test_tty_jtag test_hal_usj

test_n_tty: test_n_tty.c $(KSRC)/tty/n_tty.c $(KINC)/duneos/n_tty.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) -DN_TTY_SRC='"$(KSRC)/tty/n_tty.c"' -DN_TTY_HDR='"$(KINC)/duneos/n_tty.h"' \
	    test_n_tty.c $(KSRC)/tty/n_tty.c -o $@

test_tty_session: test_tty_session.c $(KSRC)/tty/n_tty.c $(KSRC)/tty/tty_session.c $(KSRC)/tty/tty_stdin.c \
                  $(KSRC)/child_table.c $(KSRC)/osal_pthread.c $(KINC)/duneos/tty.h \
                  $(KINC)/duneos/tty_stdin.h $(KINC)/duneos/child_table.h tassert.h
	$(CC) $(CFLAGS) -pthread -D_GNU_SOURCE -I$(KINC) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc \
	    test_tty_session.c $(KSRC)/tty/n_tty.c $(KSRC)/tty/tty_session.c $(KSRC)/tty/tty_stdin.c \
	    $(KSRC)/child_table.c $(KSRC)/osal_pthread.c -o $@

# The USB Serial/JTAG terminal: the platform's one call and the kernel layer over it, over a fake port.
test_tty_jtag: test_tty_jtag.c $(KSRC)/tty/n_tty.c $(KSRC)/tty/tty_session.c $(KSRC)/tty/tty_jtag.c \
               $(ROOT)/platform/esp_idf/duneos_entry/jtag_port.c $(KSRC)/child_table.c \
               $(KSRC)/drivers/termios_dev.c $(KSRC)/osal_pthread.c $(KINC)/duneos/tty_jtag.h tassert.h
	$(CC) $(CFLAGS) -pthread -D_GNU_SOURCE -I$(KINC) test_tty_jtag.c \
	    $(KSRC)/tty/n_tty.c $(KSRC)/tty/tty_session.c $(KSRC)/tty/tty_jtag.c \
	    $(ROOT)/platform/esp_idf/duneos_entry/jtag_port.c $(KSRC)/child_table.c \
	    $(KSRC)/drivers/termios_dev.c $(KSRC)/osal_pthread.c -o $@

# The port itself, over a model of the block (stubs_usj/).
USJ := $(ROOT)/arch/xtensa_esp32s3/hal/hal_usj.c
test_hal_usj: test_hal_usj.c $(USJ) $(KINC)/duneos/hal_usj.h $(KSRC)/osal_pthread.c $(wildcard stubs_usj/*.h stubs_usj/*/*.h) tassert.h
	mkdir -p usj_stage && cp $(USJ) usj_stage/   # away from the real ll_idf.h beside it
	$(CC) $(CFLAGS) -pthread -D_GNU_SOURCE -Istubs_usj -I$(KINC) test_hal_usj.c usj_stage/hal_usj.c $(KSRC)/osal_pthread.c -o $@

# Listed after `all:`, whose prerequisites were expanded when it was read: name them again.
all: test_n_tty test_tty_session test_tty_jtag test_hal_usj

SH_DIR := $(ROOT)/apps/system/bin/sh

test_sh_rights: test_sh_rights.c $(SH_DIR)/sh_rights.h $(KSRC)/fs_perm.c $(KINC)/duneos/fs_perm.h tassert.h
	$(CC) $(CFLAGS) -I$(SH_DIR) -I$(KINC) test_sh_rights.c $(KSRC)/fs_perm.c \
	    -Wl,--wrap=getppid -Wl,--wrap=open -o $@

test_fs_perm: test_fs_perm.c $(KSRC)/fs_perm.c $(KINC)/duneos/fs_perm.h \
              $(KINC)/duneos/abi.h tassert.h
	$(CC) $(CFLAGS) -DCONFIG_DUNEOS_DRV_COMPANION=1 -I$(KINC) test_fs_perm.c $(KSRC)/fs_perm.c -o $@

# PORT-P4-10: the update protocol of one companion chip, from the shipped source against a fake
# backend and a fake liveness guard.
COMPANION_DIR := $(KSRC)/drivers/companion
test_companion: test_companion.c $(COMPANION_DIR)/companion_core.c $(COMPANION_DIR)/companion_core.h \
                $(KINC)/duneos/companion.h $(KINC)/duneos/hal_companion.h \
                $(KINC)/duneos/liveness_guard.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) -I$(COMPANION_DIR) test_companion.c \
	    $(COMPANION_DIR)/companion_core.c -o $@

# PORT-P4-10: fwupd's decisions and its hash-while-streaming, from the shipped sources.
FWUPD_DIR := $(ROOT)/apps/system/bin/companion
FWUPD_SRCS := $(FWUPD_DIR)/fwupd_core.c $(FWUPD_DIR)/sha256.c
FWUPD_DEPS := $(FWUPD_SRCS) $(FWUPD_DIR)/fwupd_core.h $(FWUPD_DIR)/sha256.h \
              $(KINC)/duneos/companion.h tassert.h
test_fwupd: test_fwupd.c $(FWUPD_DEPS)
	$(CC) $(CFLAGS) -I$(FWUPD_DIR) -I$(KINC) test_fwupd.c $(FWUPD_SRCS) -o $@
test_fwupd_hash: test_fwupd_hash.c $(FWUPD_DEPS)
	$(CC) $(CFLAGS) -I$(FWUPD_DIR) -I$(KINC) test_fwupd_hash.c $(FWUPD_SRCS) -o $@

test_settime: test_settime.c $(KSRC)/settime.c $(KINC)/duneos/settime.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_settime.c $(KSRC)/settime.c -o $@

# POSIX-03: clock_nanosleep and cond var timeouts, from the SHIPPED source.
test_posix_time: test_posix_time.c $(KSRC)/posix_time.c $(KINC)/duneos/posix_time.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_posix_time.c $(KSRC)/posix_time.c -o $@

# POSIX-03: libdune's thread-specific data, over host pthreads. The test includes
# the unit itself so it can rename the names the host already defines.
test_posix_keys: test_posix_keys.c $(ROOT)/libdune/src/libdune_key.c tassert.h
	$(CC) $(CFLAGS) -pthread test_posix_keys.c -o $@

# POSIX-04: the environment block a child inherits, from the shipped source.
test_posix_env: test_posix_env.c $(KSRC)/posix_env.c $(KINC)/duneos/posix_env.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_posix_env.c $(KSRC)/posix_env.c -o $@

# POSIX-04: libdune's environment and the lock layer under it, over host pthreads.
# The test includes the units themselves so it can rename what the host defines.
test_posix_envfn: test_posix_envfn.c $(ROOT)/libdune/src/libdune_env.c \
                  $(ROOT)/libdune/src/libdune_lock.c tassert.h
	$(CC) $(CFLAGS) -pthread test_posix_envfn.c -o $@

# POSIX-04: the signal table (libdune), the safe-point decision (kernel) and the
# kill() checks (child table), from the shipped sources.
test_posix_signal: test_posix_signal.c $(ROOT)/libdune/src/libdune_signal.c \
                   $(KSRC)/posix_signal.c $(KSRC)/child_table.c $(KSRC)/supervisor_policy.c \
                   $(KINC)/duneos/posix_signal.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_posix_signal.c $(KSRC)/posix_signal.c \
	    $(KSRC)/child_table.c $(KSRC)/supervisor_policy.c -o $@

# POSIX-03: duneos_api_t keeps the layout of ABI 9 (new members only appended).
test_api_layout: test_api_layout.c $(KINC)/duneos/api.h $(KINC)/duneos/slot_row.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_api_layout.c -o $@

# STOP-FORCE-01: the wait of duneos_recv, from the SHIPPED source.
test_recv_wait: test_recv_wait.c $(KSRC)/recv_wait.c $(KINC)/duneos/recv_wait.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_recv_wait.c $(KSRC)/recv_wait.c -o $@

# STOP-FORCE-01: the report a kernel abort leaves in the klog ring, from the SHIPPED source.
test_abort_report: test_abort_report.c $(KSRC)/abort_report.c $(KINC)/duneos/abort_report.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_abort_report.c $(KSRC)/abort_report.c -o $@

# SVC-01: the supervisor's restart-after-exit decision, from the SHIPPED source.
# -Werror here is what keeps supervisor_policy.c free of ESP-IDF and FreeRTOS.
test_svc_policy: test_svc_policy.c $(KSRC)/supervisor_policy.c \
                 $(KINC)/duneos/supervisor_policy.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_svc_policy.c $(KSRC)/supervisor_policy.c -o $@

# The life of an app slot, the shipped source under AddressSanitizer.
test_slot_life: test_slot_life.c $(KSRC)/slot_life.c $(KINC)/duneos/slot_life.h tassert.h
	$(CC) $(CFLAGS) -fsanitize=address -fno-omit-frame-pointer -pthread -I$(KINC) test_slot_life.c $(KSRC)/slot_life.c -o $@

# TWDT-01: the devfs select registration table and the task-watchdog record, from
# the SHIPPED sources. -Werror here keeps them free of ESP-IDF and FreeRTOS.

# RAM-03: the klog ring's validation, append and read, from the SHIPPED source.
# -Werror here keeps klog_ring.c free of ESP-IDF and FreeRTOS.
test_klog_ring: test_klog_ring.c $(KSRC)/klog_ring.c $(KINC)/duneos/klog_ring.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_klog_ring.c $(KSRC)/klog_ring.c -o $@

# LINUX-04: /dev/kmsg records, from the shipped drv_klog.c over the shipped klog_ring.c.
TESTS += test_kmsg
all: test_kmsg

test_kmsg: test_kmsg.c $(KSRC)/drivers/drv_klog.c $(KSRC)/klog_ring.c $(KINC)/duneos/klog.h \
           $(KINC)/duneos/dev_driver.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_kmsg.c $(KSRC)/klog_ring.c -o $@

# OSAL-04: /dev/raw80211 from the shipped source against a fake hal_wifi.
test_raw80211: test_raw80211.c $(KSRC)/drivers/net/drv_raw80211.c \
               $(KINC)/duneos/hal_wifi.h $(KINC)/duneos/dev_driver.h \
               $(KINC)/duneos/raw80211_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_raw80211.c $(KSRC)/drivers/net/drv_raw80211.c -o $@

# NET-RAM-02: wpa_supplicant's retry and temporary-join decisions, and iw join's arguments, as shipped.
test_wifi_policy: test_wifi_policy.c $(ROOT)/apps/system/wpa_supplicant/wifi_policy.c \
                  $(ROOT)/apps/system/wpa_supplicant/wifi_policy.h $(KINC)/duneos/wifi.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/wpa_supplicant -I$(KINC) test_wifi_policy.c \
	    $(ROOT)/apps/system/wpa_supplicant/wifi_policy.c -o $@

test_lwipstats: test_lwipstats.c $(KSRC)/drivers/net/lwipstats.c $(KSRC)/drivers/net/lwipstats.h \
                $(KINC)/duneos/hal_lwip.h tassert.h
	$(CC) $(CFLAGS) -DLWIPSTATS_HOST -I$(KINC) -I$(KSRC)/drivers/net test_lwipstats.c \
	    $(KSRC)/drivers/net/lwipstats.c -o $@

test_heap_regions: test_heap_regions.c $(KSRC)/heap_regions_fmt.c $(KINC)/duneos/heap_regions.h \
                   $(KINC)/duneos/hal_heap.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_heap_regions.c $(KSRC)/heap_regions_fmt.c -o $@

test_lwipstats_file: test_lwipstats_file.c $(KSRC)/drivers/net/lwipstats.c $(KSRC)/drivers/net/lwipstats.h \
                     $(KINC)/duneos/hal_lwip.h tassert.h
	$(CC) $(CFLAGS) '-DLWIPSTATS_FILE="test_lwipstats_file.out"' '-DLWIPSTATS_DIR="test_lwipstats_dir"' \
	    -I$(KINC) -I$(KSRC)/drivers/net test_lwipstats_file.c $(KSRC)/drivers/net/lwipstats.c -o $@

# NET-RAM-01: the network memory ledger's shipped source, as the object the network tests link.
# The host build publishes nowhere (NETMEM_FILE) and registers no driver (NETMEM_HOST).
NETMEM_SRC := $(KSRC)/drivers/net/netmem.c
NETMEM_HDR := $(KINC)/duneos/netmem.h $(KINC)/duneos/ambient.h
NETMEM_OBJ := netmem_host.o
$(NETMEM_OBJ): $(NETMEM_SRC) $(NETMEM_HDR)
	$(CC) $(CFLAGS) -pthread -I$(KINC) -DNETMEM_HOST '-DNETMEM_FILE="/nonexistent/netmem"' -c $(NETMEM_SRC) -o $@

# N3: the WiFi STA link driver on the netdev registry, compiled from the shipped
# sources against a simulated lwIP (stubs/lwip) and a fake hal_wifi seam defined in the test.
NETDEV_SRC := $(KSRC)/drivers/net/netdev.c
NETDEV_DEPS := $(NETDEV_SRC) $(NETMEM_OBJ) $(KINC)/duneos/netdev.h $(KINC)/duneos/net.h $(KINC)/duneos/hal_lwip.h \
               stubs/lwip/lwip_sim.c stubs/lwip/lwip_sim.h stubs/lwip/lwip_fake.h
LWIP_SIM := stubs/lwip/lwip_sim.c

test_wifi_netif: test_wifi_netif.c $(KSRC)/drivers/net/wifi_netif.c \
                 $(KSRC)/drivers/net/wifi_netif.h $(KSRC)/osal_pthread.c \
                 $(KINC)/duneos/hal_wifi.h $(NETDEV_DEPS) tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) -I$(KSRC)/drivers/net test_wifi_netif.c \
	    $(KSRC)/drivers/net/wifi_netif.c $(NETDEV_SRC) $(LWIP_SIM) $(KSRC)/osal_pthread.c -o $@

# NET-CORE-01: the registry (netdev.c) and its userspace face (netdev_ioctl.c) from the shipped
# sources, against the simulated lwIP, fake links and a fake DHCP-server seam. The waits are
# shortened so the abandoned-request cases finish quickly; the drain bound stays far above the
# microseconds a held frame needs, so the concurrency case never depends on timing.
test_netdev: test_netdev.c $(NETDEV_SRC) $(KSRC)/drivers/net/netdev_ioctl.c $(OSAL_SRC) $(OSAL_HDR) \
             $(NETDEV_DEPS) $(KINC)/duneos/supervisor.h tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) -DNETDEV_CALL_TIMEOUT_MS=150 -DNETDEV_SLOT_WAIT_MS=40 \
	    -DNETDEV_FRAME_DRAIN_MS=500 test_netdev.c $(NETDEV_SRC) $(KSRC)/drivers/net/netdev_ioctl.c $(LWIP_SIM) $(OSAL_SRC) -o $@

# NET-CORE-02a: the one lwIP start, from the WiFi and the Ethernet path, in either order and at once.
TESTS += test_netdev_stack_start
test_netdev_stack_start: test_netdev_stack_start.c $(NETDEV_SRC) $(OSAL_SRC) $(OSAL_HDR) \
                         $(NETDEV_DEPS) tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) test_netdev_stack_start.c $(NETDEV_SRC) $(LWIP_SIM) \
	    $(OSAL_SRC) -o $@

# lwIP's operating system layer from the shipped source, over the OSAL's pthread backend; lwip_port/
# holds the few lines of lwIP's headers it needs.
TESTS += test_lwip_sys_arch
test_lwip_sys_arch: test_lwip_sys_arch.c $(KSRC)/drivers/net/lwip_sys_arch.c $(OSAL_SRC) $(OSAL_HDR) \
                    $(KINC)/duneos/backend/lwip/arch/sys_arch.h $(wildcard lwip_port/lwip/*.h) tassert.h
	$(CC) $(CFLAGS) -pthread -Ilwip_port -I$(KINC)/duneos/backend/lwip -I$(KINC) test_lwip_sys_arch.c \
	    $(KSRC)/drivers/net/lwip_sys_arch.c $(OSAL_SRC) -o $@

# NET-CORE-02a: the Ethernet driver from the shipped source over a fake HAL (stubs/hal_eth_fake.c).
HAL_ETH_FAKE := stubs/hal_eth_fake.c stubs/hal_eth_fake.h $(KINC)/duneos/hal_eth.h
TESTS += test_drv_eth
test_drv_eth: test_drv_eth.c $(KSRC)/drivers/net/drv_eth.c $(HAL_ETH_FAKE) \
              $(KINC)/duneos/eth_ioctl.h $(KINC)/duneos/netdev.h tassert.h
	$(CC) $(CFLAGS) -Istubs -I$(KINC) -I$(KSRC)/drivers/net test_drv_eth.c stubs/hal_eth_fake.c -o $@

# NET-CORE-02a: eth0 on the registry: eth_netif.c, netdev.c and netdev_ioctl.c as shipped, the simulated
# lwIP and a fake Ethernet HAL.
ETH_NETIF_SRC := $(KSRC)/drivers/net/eth_netif.c
TESTS += test_eth_netif
test_eth_netif: test_eth_netif.c $(ETH_NETIF_SRC) $(KSRC)/drivers/net/eth_netif.h $(NETDEV_SRC) \
                $(KSRC)/drivers/net/netdev_ioctl.c $(OSAL_SRC) $(OSAL_HDR) $(HAL_ETH_FAKE) $(NETDEV_DEPS) \
                $(KINC)/duneos/supervisor.h tassert.h
	$(CC) $(CFLAGS) -pthread -Wl,--wrap=netdev_register,--wrap=pbuf_alloc,--wrap=tcpip_input -Istubs -I$(KINC) -I$(KSRC)/drivers/net test_eth_netif.c $(ETH_NETIF_SRC) \
	    $(NETDEV_SRC) $(KSRC)/drivers/net/netdev_ioctl.c stubs/hal_eth_fake.c $(LWIP_SIM) $(OSAL_SRC) -o $@
# Listed after `all:`, whose prerequisites were expanded when it was read: name them again.
all: test_netdev_stack_start test_lwip_sys_arch test_drv_eth test_eth_netif

# The wired link's two pure halves: the clause 22 PHY against a fake one behind MDIO, and the
# EMAC's descriptor rings against a model of its DMA.
ETH_PHY_SRC := $(KSRC)/drivers/net/eth_phy.c $(KSRC)/drivers/net/eth_phy_lan8720.c
TESTS += test_eth_phy test_emac_ring
test_eth_phy: test_eth_phy.c $(ETH_PHY_SRC) $(KINC)/duneos/eth_phy.h tassert.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -Istubs -I$(KINC) test_eth_phy.c $(ETH_PHY_SRC) -o $@
test_emac_ring: test_emac_ring.c $(ROOT)/arch/xtensa_esp32/hal/ll_emac_ring.h tassert.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -I$(ROOT)/arch/xtensa_esp32/hal test_emac_ring.c -o $@
all: test_eth_phy test_emac_ring

# NET-CORE-01: the app headers' struct ifreq, ifaddrs and rtentry against the kernel's, size and offset
# by size and offset. The POSIX headers come first on the include path: <net/if.h> is the app's.
test_netdev_layout: test_netdev_layout.c $(ROOT)/sdk/net/include/posix/net/if.h \
                    $(ROOT)/sdk/net/include/posix/ifaddrs.h $(ROOT)/sdk/net/include/posix/net/route.h \
                    $(KINC)/duneos/net.h $(KINC)/duneos/socket.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include/posix -I$(KINC) test_netdev_layout.c -o $@

# NET-CORE-01: the shipped ESP-IDF DHCP-server glue against a stub dhcpserver and the simulated
# TCP/IP thread: one server per interface, no caller memory handed to lwIP, an abandoned request.
test_lwip_dhcps: test_lwip_dhcps.c $(ROOT)/arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c \
                 $(KINC)/duneos/hal_lwip.h stubs/dhcpserver/dhcpserver.h \
                 stubs/dhcpserver/dhcpserver_options.h $(NETDEV_DEPS) $(OSAL_SRC) tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) -DHAL_LWIP_CALL_TIMEOUT_MS=150 \
	    -DHAL_LWIP_SLOT_WAIT_MS=40 test_lwip_dhcps.c \
	    $(ROOT)/arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c $(LWIP_SIM) $(OSAL_SRC) -o $@

# NET-CORE-01: ifconfig's pure formatting unit, compiled as shipped.
test_netdev_ifconfig: test_netdev_ifconfig.c $(ROOT)/apps/system/bin/ifconfig/ifconfig_fmt.c \
                   $(ROOT)/apps/system/bin/ifconfig/ifconfig_fmt.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/bin/ifconfig test_netdev_ifconfig.c \
	    $(ROOT)/apps/system/bin/ifconfig/ifconfig_fmt.c -o $@

# NET-FIX-01: the non-WiFi `socket` answer (-1/EAFNOSUPPORT), compiled as shipped.
TESTS += test_netdev_nosocket
test_netdev_nosocket: test_netdev_nosocket.c $(KSRC)/drivers/net/netdev_nosocket.c tassert.h
	$(CC) $(CFLAGS) test_netdev_nosocket.c $(KSRC)/drivers/net/netdev_nosocket.c -o $@

# NET-FIX-01: ping's datagram matching unit, compiled as shipped.
TESTS += test_ping_match
test_ping_match: test_ping_match.c $(ROOT)/apps/system/bin/ping/ping_match.c \
                 $(ROOT)/apps/system/bin/ping/ping_match.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/bin/ping test_ping_match.c \
	    $(ROOT)/apps/system/bin/ping/ping_match.c -o $@

# NET-FIX-01: the call-time permission decision of the interface ioctls, compiled as shipped
# over a stub of the supervisor's attribution rule.
TESTS += test_supervisor_perm
test_supervisor_perm: test_supervisor_perm.c $(KSRC)/drivers/net/netdev_perm.c $(KSRC)/fs_perm.c \
                      $(KINC)/duneos/supervisor.h $(KINC)/duneos/fs_perm.h tassert.h
	$(CC) $(CFLAGS) -DCONFIG_DUNEOS_DRV_COMPANION=1 -I$(KINC) test_supervisor_perm.c \
	    $(KSRC)/drivers/net/netdev_perm.c $(KSRC)/fs_perm.c -o $@
# Listed after `all:`, whose prerequisites were expanded when it was read: name them again.
all: test_netdev_nosocket test_ping_match test_supervisor_perm

test_twdt_report: test_twdt_report.c $(KSRC)/twdt_report.c $(KINC)/duneos/twdt_report.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_twdt_report.c $(KSRC)/twdt_report.c -o $@

# EXIT-01: the captured-run decision, compiled from the SHIPPED source. -Werror
# here is what keeps captured_state.c free of ESP-IDF and FreeRTOS.
test_captured_state: test_captured_state.c $(KSRC)/captured_state.c \
                     $(KINC)/duneos/captured_state.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_captured_state.c $(KSRC)/captured_state.c -o $@

# SETTINGS-03: the text of /board.info, from the SHIPPED formatter. -Werror here
# is what keeps board_info.h free of ESP-IDF; libappmeta is the launcher's parser.
test_board_info: test_board_info.c $(KSRC)/board_info.h \
                 $(APPMETA_SRC) $(ELF_SRC) $(KINC)/duneos/abi.h tassert.h $(ELF_HDR) $(LIMITS_HDR)
	$(CC) $(CFLAGS) $(ELF_INC) -I$(KINC) -I$(KSRC) -I$(ROOT)/sdk/app/include \
	    test_board_info.c $(APPMETA_SRC) $(ELF_SRC) -o $@

# PSRAM-EXEC-01: the data-bus to instruction-bus translation and the line
# rounding, from the SHIPPED source. -Werror here keeps exec_psram.c free of
# ESP-IDF and FreeRTOS.
test_exec_psram: test_exec_psram.c $(ROOT)/kernel/duneos_loader/src/exec_psram.c \
                 $(ROOT)/kernel/duneos_loader/include/duneos/exec_psram.h tassert.h
	$(CC) $(CFLAGS) $(LOADER_INC) test_exec_psram.c \
	    $(ROOT)/kernel/duneos_loader/src/exec_psram.c -o $@

# PWR-01: the screen inactivity decision, from the SHIPPED source. -Werror here
# is what keeps screen_idle.c free of ESP-IDF and FreeRTOS.
# ADR 067: the wake-lock ledger and the deep-sleep decisions, pure like screen_idle.
test_pm_lock: test_pm_lock.c $(KSRC)/power/pm_lock.c $(KSRC)/power/pm_suspend.c \
              $(KINC)/duneos/pm_lock.h $(KINC)/duneos/pm_suspend.h $(KINC)/duneos/pm_ioctl.h \
              $(KINC)/duneos/hal_sleep.h $(KINC)/duneos/platform.h tassert.h \
              $(ROOT)/apps/system/bin/power/power_msg.h
	$(CC) $(CFLAGS) -I$(KINC) -I$(ROOT)/apps/system/bin/power test_pm_lock.c $(KSRC)/power/pm_lock.c $(KSRC)/power/pm_suspend.c -o $@

test_screen_idle: test_screen_idle.c $(KSRC)/power/screen_idle.c \
                  $(KINC)/duneos/screen_idle.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_screen_idle.c $(KSRC)/power/screen_idle.c -o $@

# INPUT-ISR-01: the pure halves of event-driven input, from the SHIPPED sources.
# -Werror here is what keeps them free of ESP-IDF and FreeRTOS, so the ISR and the
# power task can call them.
test_button_debounce: test_button_debounce.c $(ENC_DIR)/btn_debounce.c \
                      $(ENC_DIR)/btn_debounce.h tassert.h
	$(CC) $(CFLAGS) -I$(ENC_DIR) test_button_debounce.c $(ENC_DIR)/btn_debounce.c -o $@

test_input_sleep_ready: test_input_sleep_ready.c $(ENC_DIR)/input_sleep.c \
                        $(ENC_DIR)/input_sleep.h $(KINC)/duneos/screen_idle.h tassert.h
	$(CC) $(CFLAGS) -I$(ENC_DIR) -I$(KINC) test_input_sleep_ready.c \
	    $(ENC_DIR)/input_sleep.c -o $@

test_enc_reconcile: test_enc_reconcile.c $(ENC_DIR)/enc_reconcile.c \
                    $(ENC_DIR)/enc_reconcile.h $(ENC_DIR)/enc_decode.c tassert.h
	$(CC) $(CFLAGS) -I$(ENC_DIR) test_enc_reconcile.c $(ENC_DIR)/enc_reconcile.c \
	    $(ENC_DIR)/enc_decode.c -o $@

# PORT-P4-03: the logical-to-panel transform of a rotated /dev/fb0.
test_fb_xform: test_fb_xform.c $(ROOT)/lib/fb_xform/fb_xform.c \
               $(ROOT)/lib/fb_xform/include/duneos/fb_xform.h \
               $(ROOT)/kernel/duneos_kernel/include/duneos/fb_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/lib/fb_xform/include -I$(ROOT)/kernel/duneos_kernel/include \
	    test_fb_xform.c $(ROOT)/lib/fb_xform/fb_xform.c -o $@

# SCHED-02: the formatter, the text log and the command parser of the RP2350 bare image.
BARE := $(ROOT)/platform/pico_sdk
test_bare_image: test_bare_image.c $(BARE)/bare_fmt.c $(BARE)/bare_log.c $(BARE)/bare_cmd.c \
                 $(BARE)/bare_fmt.h $(BARE)/bare_log.h $(BARE)/bare_cmd.h tassert.h
	$(CC) $(CFLAGS) -I$(BARE) test_bare_image.c $(BARE)/bare_fmt.c $(BARE)/bare_log.c \
	    $(BARE)/bare_cmd.c -o $@

# PORT-P4-03: the ST7701S init table against its transcribed source.
test_st7701_init: test_st7701_init.c $(ROOT)/lib/st7701/st7701_init.c \
                  $(ROOT)/lib/st7701/include/duneos/st7701.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/lib/st7701/include test_st7701_init.c \
	    $(ROOT)/lib/st7701/st7701_init.c -o $@

# DUP-02: the ST7789 command layer shared by the kernel fb driver and libst7789
# (ADR 043), from the SHIPPED source.
ST7789_INC := -I$(ROOT)/lib/st7789/include
ST7789_SRC := $(ROOT)/lib/st7789/st7789_seq.c
test_st7789_seq: test_st7789_seq.c $(ST7789_SRC) \
                 $(ROOT)/lib/st7789/include/duneos/st7789_seq.h tassert.h
	$(CC) $(CFLAGS) $(ST7789_INC) test_st7789_seq.c $(ST7789_SRC) -o $@

# MAGIC-05: the battery conversion math, from the SHIPPED source. -Werror here
# is what keeps battery_math.c free of ESP-IDF and FreeRTOS.
BATT_DIR := $(KSRC)/drivers/battery
test_battery_adc: test_battery_adc.c $(BATT_DIR)/battery_math.c $(BATT_DIR)/battery_math.h \
                  tassert.h
	$(CC) $(CFLAGS) -I$(BATT_DIR) test_battery_adc.c $(BATT_DIR)/battery_math.c -o $@

# TLSF-01: which heap an app's malloc/free belongs to, from the SHIPPED source.
# -Werror here is what keeps app_heap.c free of ESP-IDF and FreeRTOS.
test_app_heap: test_app_heap.c $(KSRC)/app_heap.c $(KINC)/duneos/app_heap.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_app_heap.c $(KSRC)/app_heap.c -o $@

# TLSF-02: lending the captured pool to the host slot and taking it back, from
# the SHIPPED source. -Werror here is what keeps captured_pool.c free of ESP-IDF
# and FreeRTOS.
test_captured_pool: test_captured_pool.c $(KSRC)/captured_pool.c \
                    $(KSRC)/app_heap.c $(KINC)/duneos/captured_pool.h \
                    $(KINC)/duneos/app_heap.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_captured_pool.c $(KSRC)/captured_pool.c \
	    $(KSRC)/app_heap.c -o $@

# SUP-03: the stack a restarting service keeps across its relaunch, from the
# SHIPPED source. -Werror here keeps stack_stash.c free of ESP-IDF and FreeRTOS.
# POSIX-07: the registry an exiting app's threads are reaped from.
test_thread_reg: test_thread_reg.c $(KSRC)/thread_reg.c \
                 $(KINC)/duneos/thread_reg.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_thread_reg.c $(KSRC)/thread_reg.c -o $@

# MAIN-FIX-01 G1: the sync objects an exiting app never destroyed.
test_lazy_sync: test_lazy_sync.c $(KSRC)/lazy_sync.c \
                $(KINC)/duneos/lazy_sync.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_lazy_sync.c $(KSRC)/lazy_sync.c -o $@

test_stack_stash: test_stack_stash.c $(KSRC)/stack_stash.c \
                  $(KINC)/duneos/stack_stash.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_stack_stash.c $(KSRC)/stack_stash.c -o $@

# The pin-group arbitration, from the shipped source, against a fake HAL and a stub group table.
test_pinmux: test_pinmux.c $(KSRC)/drivers/pinmux.c $(KSRC)/drivers/pinmux.h \
             stubs_pinmux/board_config.h tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs_pinmux -I$(KINC) -I$(KSRC)/drivers test_pinmux.c $(KSRC)/drivers/pinmux.c -o $@

test_i2c_bus: test_i2c_bus.c $(KSRC)/drivers/i2c_bus.c $(KSRC)/drivers/i2c_bus.h $(KSRC)/osal_pthread.c tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs_i2c_plain -I$(KINC) -I$(KSRC)/drivers \
	    -DDUNEOS_I2C0_SDA_PIN=21 -DDUNEOS_I2C0_SCL_PIN=22 -DDUNEOS_I2C0_FREQ_HZ=100000 \
	    test_i2c_bus.c $(KSRC)/osal_pthread.c -o $@

test_drv_i2c_ungrouped: test_drv_i2c_ungrouped.c $(KSRC)/drivers/drv_i2c.c \
                        stubs_i2c_plain/board_config.h tassert.h
	$(CC) $(CFLAGS) -Istubs_i2c_plain -I$(KINC) -I$(KSRC)/drivers test_drv_i2c_ungrouped.c -o $@

# BRICK-01: the liveness sections, from the SHIPPED source. -Werror here keeps
# liveness.c free of ESP-IDF and FreeRTOS.
test_liveness: test_liveness.c $(KSRC)/liveness.c $(KINC)/duneos/liveness.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_liveness.c $(KSRC)/liveness.c -o $@

# WDT-LS-01: when an I/O boundary must block so IDLE0 runs, from the SHIPPED source.
test_idle_guard: test_idle_guard.c $(KSRC)/idle_guard.c $(KINC)/duneos/idle_guard.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_idle_guard.c $(KSRC)/idle_guard.c -o $@

# TMPFS-01: the chunked file store behind /tmp, from the SHIPPED header with a
# fake heap. -Werror here keeps tmpfs_store.h free of ESP-IDF and FreeRTOS.
test_tmpfs_store: test_tmpfs_store.c $(KINC)/duneos/tmpfs_store.h \
                  $(KINC)/duneos/chunk_pool.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_tmpfs_store.c -o $@

# RAM-05: the fixed chunk pool behind /tmp, and the idle-RAM policy of the ESP32-S3, each from
# the SHIPPED header.
test_chunk_pool: test_chunk_pool.c $(KINC)/duneos/chunk_pool.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_chunk_pool.c -o $@

IDF_LOG := $(ROOT)/platform/esp_idf/log
test_log_line: test_log_line.c $(IDF_LOG)/log_line.c $(IDF_LOG)/log_line.h tassert.h
	$(CC) $(CFLAGS) -I$(IDF_LOG) test_log_line.c $(IDF_LOG)/log_line.c -o $@

HEAP_DIR  := $(ROOT)/lib/heap
HEAP_INC  := -I$(HEAP_DIR)/include -I$(HEAP_DIR) -I$(KINC) -I$(ROOT)/arch/xtensa_esp32/hal -I$(ROOT)/arch/xtensa_esp32s3/hal \
             -I$(ROOT)/arch/riscv32/hal -I$(ROOT)/arch/rp2350/hal
HEAP_HDR  := $(wildcard $(HEAP_DIR)/include/duneos/*.h $(HEAP_DIR)/*.h $(ROOT)/arch/*/hal/heap_*.h) $(KINC)/duneos/heap_map.h

test_heap_map: test_heap_map.c $(HEAP_HDR) tassert.h
	$(CC) $(CFLAGS) $(HEAP_INC) -DS3_DCACHE_KB=16 -DS3_PSRAM=0 test_heap_map.c -o $@
test_heap_map_64: test_heap_map.c $(HEAP_HDR) tassert.h
	$(CC) $(CFLAGS) $(HEAP_INC) -DS3_DCACHE_KB=64 -DS3_PSRAM=0 test_heap_map.c -o $@
test_heap_map_psram: test_heap_map.c $(HEAP_HDR) tassert.h
	$(CC) $(CFLAGS) $(HEAP_INC) -DS3_DCACHE_KB=32 -DS3_PSRAM=1 test_heap_map.c -o $@

test_dheap test_dheap_debug test_dheap_grain8: test_dheap.c $(HEAP_DIR)/dheap.c $(HEAP_HDR) tassert.h
	$(CC) $(CFLAGS) -DDHEAP_COUNT_STEPS $(if $(findstring debug,$@),-DDHEAP_DEBUG) $(if $(findstring grain8,$@),-DDHEAP_GRAIN=8u) \
	    $(HEAP_INC) test_dheap.c $(HEAP_DIR)/dheap.c -o $@

$(addprefix test_dheap_,$(HEAP_CHIPS)): test_dheap_%: test_dheap_regions.c $(wildcard $(HEAP_DIR)/dheap*.c) $(HEAP_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -DDHEAP_TESTS -DCHIP_$(shell echo $* | tr a-z A-Z) $(if $(findstring rp2350,$@),-DDHEAP_GRAIN=8u) \
	    $(HEAP_INC) test_dheap_regions.c \
	    $(HEAP_DIR)/dheap.c $(HEAP_DIR)/dheap_plan.c $(HEAP_DIR)/dheap_regions.c -o $@

test_multi_heap_dheap: test_multi_heap.c $(HEAP_DIR)/multi_heap_dheap.c $(HEAP_DIR)/dheap.c $(HEAP_HDR) \
                       $(ROOT)/kernel/duneos_posix/include/multi_heap.h tassert.h
	$(CC) $(CFLAGS) -iquote $(ROOT)/kernel/duneos_posix/include $(HEAP_INC) test_multi_heap.c \
	    $(HEAP_DIR)/multi_heap_dheap.c $(HEAP_DIR)/dheap.c -o $@

test_hal_ll_pwm: test_hal_ll_pwm.c $(ROOT)/arch/xtensa_esp32s3/hal/ll_pwm_div.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/arch/xtensa_esp32s3/hal test_hal_ll_pwm.c -o $@

HAL_LL_I2C_DEPS := test_hal_ll_i2c.c $(ROOT)/arch/xtensa_esp32s3/hal/ll_i2c_xfer.h \
                   fake_i2c/hal/i2c_ll.h fake_i2c/hal/i2c_types.h fake_i2c/soc/soc_caps.h tassert.h
test_hal_ll_i2c_esp32: $(HAL_LL_I2C_DEPS)
	$(CC) $(CFLAGS) -DFAKE_ESP32 -DLL_I2C_HOST_TEST -pthread -I$(ROOT)/arch/xtensa_esp32s3/hal -Ifake_i2c test_hal_ll_i2c.c -o $@
test_hal_ll_i2c_s3: $(HAL_LL_I2C_DEPS)
	$(CC) $(CFLAGS) -DFAKE_S3 -DLL_I2C_HOST_TEST -pthread -I$(ROOT)/arch/xtensa_esp32s3/hal -Ifake_i2c test_hal_ll_i2c.c -o $@
test_hal_ll_i2c_p4: $(HAL_LL_I2C_DEPS)
	$(CC) $(CFLAGS) -DFAKE_P4 -DLL_I2C_HOST_TEST -pthread -I$(ROOT)/arch/xtensa_esp32s3/hal -Ifake_i2c test_hal_ll_i2c.c -o $@

HAL_LL_SPI_DEPS := test_hal_ll_spi.c $(ROOT)/arch/xtensa_esp32s3/hal/ll_spi_xfer.h fake_spi/hal/spi_ll.h \
                   fake_spi/hal/gdma_ll.h fake_spi/hal/dma_types.h fake_spi/soc/soc_caps.h tassert.h
test_hal_ll_spi_esp32: $(HAL_LL_SPI_DEPS)
	$(CC) $(CFLAGS) -DFAKE_ESP32 -DLL_SPI_HOST_TEST -I$(ROOT)/arch/xtensa_esp32s3/hal -Ifake_spi test_hal_ll_spi.c -o $@
test_hal_ll_spi_s3: $(HAL_LL_SPI_DEPS)
	$(CC) $(CFLAGS) -DFAKE_S3 -DLL_SPI_HOST_TEST -I$(ROOT)/arch/xtensa_esp32s3/hal -Ifake_spi test_hal_ll_spi.c -o $@

SD_STORAGE := $(KSRC)/drivers/storage
test_sd_card: test_sd_card.c sd_card_sim.h $(SD_STORAGE)/sd_card.c $(SD_STORAGE)/sd_spi.c \
              $(KINC)/duneos/sd_card.h $(KINC)/duneos/sd_spi.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_sd_card.c $(SD_STORAGE)/sd_card.c $(SD_STORAGE)/sd_spi.c -o $@

# HAL-LL-01 LL-6: the shipped hal_uart.c against a register-level model of the UART block. It is
# compiled from a copy placed in its own directory, so that its quoted include of ll_idf.h finds
# the stand-in of stubs_uart_ll/ and not the real header next to it.
UARTLL_BUILD := build_hal_ll_uart
UARTLL_SRC   := $(ROOT)/arch/xtensa_esp32s3/hal/hal_uart.c
$(UARTLL_BUILD)/hal_uart_under_test.c: $(UARTLL_SRC)
	mkdir -p $(UARTLL_BUILD)
	cp $< $@
test_hal_ll_uart: test_hal_ll_uart.c $(UARTLL_BUILD)/hal_uart_under_test.c $(KSRC)/osal_pthread.c \
                  $(wildcard stubs_uart_ll/*.h stubs_uart_ll/*/*.h) $(KINC)/duneos/hal_uart.h \
                  $(ROOT)/arch/xtensa_esp32s3/hal/ll_pad.h $(KINC)/duneos/hal_usb.h tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs_uart_ll -I$(UARTLL_BUILD) -I$(ROOT)/arch/xtensa_esp32s3/hal -I$(KINC) test_hal_ll_uart.c \
	    $(KSRC)/osal_pthread.c -o $@

# The shipped hal_adc.c, staged so that its quoted ll_idf.h is the stand-in, on the two chips it serves.
ADCLL_BUILD := build_hal_ll_adc
TESTS += test_hal_ll_adc_esp32 test_hal_ll_adc_s3
$(ADCLL_BUILD)/hal_adc_under_test.c: $(ROOT)/arch/xtensa_esp32s3/hal/hal_adc.c
	mkdir -p $(ADCLL_BUILD)
	cp $< $@
ADCLL_DEPS := test_hal_ll_adc.c $(ADCLL_BUILD)/hal_adc_under_test.c $(KINC)/duneos/hal_adc.h \
              $(wildcard stubs_adc_ll/*.h stubs_adc_ll/*/*.h) tassert.h
ADCLL_INC  := -Istubs_adc_ll -I$(ADCLL_BUILD) -I$(ROOT)/arch/xtensa_esp32s3/hal -I$(KINC)
test_hal_ll_adc_esp32: $(ADCLL_DEPS)
	$(CC) $(CFLAGS) -DFAKE_ESP32 $(ADCLL_INC) test_hal_ll_adc.c -o $@
test_hal_ll_adc_s3: $(ADCLL_DEPS)
	$(CC) $(CFLAGS) -DFAKE_ESP32S3 $(ADCLL_INC) test_hal_ll_adc.c -o $@

# The pad calls of the HAL files (ll_pad.h) over the stub pad LL of stubs_uart_ll, with the ESP32-P4
# USB-bit model: nothing may write a USB controller's bit on GPIO24-27 while the PHYs are swapped.
TESTS += test_hal_ll_pad
test_hal_ll_pad: test_hal_ll_pad.c $(wildcard stubs_uart_ll/*.h stubs_uart_ll/*/*.h) \
                 $(ROOT)/arch/xtensa_esp32s3/hal/ll_pad.h $(KINC)/duneos/hal_usb.h tassert.h
	$(CC) $(CFLAGS) -Istubs_uart_ll -I$(ROOT)/arch/xtensa_esp32s3/hal -I$(KINC) test_hal_ll_pad.c -o $@

# The console files, for each console a board can have (stubs_console/sdkconfig.h).
ENTRY := $(ROOT)/platform/esp_idf/duneos_entry
test_console_dev_%: test_console_dev.c $(ENTRY)/console_dev.c $(ENTRY)/console_dev.h $(KINC)/duneos/hal_uart.h \
                    $(KINC)/duneos/hal_usj.h $(OSAL_SRC) $(OSAL_HDR) $(wildcard stubs_console/*.h stubs_console/*/*.h) tassert.h
	$(CC) $(CFLAGS) -DTEST_CONSOLE=$* -D_DEFAULT_SOURCE -pthread -Istubs_console -I$(ENTRY) -I$(KINC) \
	    test_console_dev.c $(OSAL_SRC) -o $@

# TMPFS-03: the SHIPPED vfs_tmp.c, #included, against host stand-ins for
# dirent.h / duneos/vfs.h (tests/host/stubs, searched first) and the
# real host OSAL: `ls /tmp` must list every file, and two open streams must not
# share a position.
test_tmpfs_readdir: test_tmpfs_readdir.c $(KSRC)/vfs_tmp.c $(KINC)/duneos/tmpfs_store.h \
                    stubs/dirent.h stubs/duneos/vfs.h $(KSRC)/osal_pthread.c \
                    stubs/hal_heap_map_none.c tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) \
	    -DCONFIG_DUNEOS_TMPFS_RESERVE_KB=0 test_tmpfs_readdir.c $(KSRC)/osal_pthread.c \
	    stubs/hal_heap_map_none.c -o $@

# TMPFS-03: where `run <name>` looks, from the shipped header and a fake filesystem.
test_shell_run_path: test_shell_run_path.c \
                     $(ROOT)/apps/system/shell_core/shell_run_path.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/shell_core test_shell_run_path.c -o $@

# SCRIPT-01: the completeness check, line continuation and the block accumulator,
# from the shipped header.
test_shell_complete: test_shell_complete.c \
                     $(ROOT)/apps/system/shell_core/shell_complete.h tassert.h
	$(CC) $(CFLAGS) -DSHELL_THIN -I$(ROOT)/apps/system/shell_core test_shell_complete.c -o $@

test_shell_complete_sh: test_shell_complete.c \
                        $(wildcard $(ROOT)/apps/system/shell_core/*.h) tassert.h
	$(CC) $(CFLAGS) -DSHELL_SH -I$(ROOT)/apps/system/shell_core test_shell_complete.c -o $@

# SCRIPT-01: the SHIPPED interpreter (shell_cmds.c, #included) against a sandbox
# directory, a counted heap and stub child commands: parameters, functions, case,
# continuation, scripts by name and the nesting bound. The shell bounds its
# snprintf writes on purpose (a long path is cut, not overrun): -Wformat-truncation
# still reports them, but does not fail this build.
SHELL_STUB_SRC := shell_stubs.c shell_stubs.h
SHELL_INCS := -I$(ROOT)/apps/system/shell_core -I$(ROOT)/sdk/re/include -I$(ROOT)/kernel/duneos_kernel/include

test_shell_script: test_shell_script.c $(SHELL_STUB_SRC) stubs/close_eio.c \
                   $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) \
                   $(wildcard $(ROOT)/apps/system/bin/sh/*.[ch]) \
                   $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_script.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

# SCRIPT-04: the SCRIPT-01 interpreter a resident shell keeps on a board without PSRAM.
test_shell_script_full: test_shell_script.c $(SHELL_STUB_SRC) stubs/close_eio.c \
                        $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DFULL_RUNNER $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_script.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

# SHELL-RUN-01: the search path, `run` gone and the jobs, in the three builds of the
# shipped shell (THIN: the line runner of a board with PSRAM, SH: /bin/sh, OLD: the
# resident shell of a board without).
SHELL_RUN01_DEPS := test_shell_run01.c $(SHELL_STUB_SRC) stubs/close_eio.c \
                    $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) \
                    $(wildcard $(ROOT)/apps/system/bin/sh/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h

test_shell_run01: $(SHELL_RUN01_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_THIN $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_run01.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_run01_sh: $(SHELL_RUN01_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_SH $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_run01.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

test_sh_restricted: test_sh_restricted.c $(SHELL_STUB_SRC) stubs/close_eio.c $(KSRC)/fs_perm.c \
                    $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) \
                    $(wildcard $(ROOT)/apps/system/bin/sh/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_SH $(SHELL_INCS) -I$(ROOT)/apps/system/bin/sh -Wl,--wrap=close \
	    test_sh_restricted.c shell_stubs.c stubs/close_eio.c $(KSRC)/fs_perm.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_run01_old: $(SHELL_RUN01_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_OLD_BUILD $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_run01.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

SHELL_EXIT_DEPS := test_shell_exit.c $(SHELL_STUB_SRC) stubs/close_eio.c \
                   $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) \
                   $(wildcard $(ROOT)/apps/system/bin/sh/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h

test_shell_exit: $(SHELL_EXIT_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_THIN $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_exit.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_exit_sh: $(SHELL_EXIT_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_SH $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_exit.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_exit_old: $(SHELL_EXIT_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_OLD_BUILD $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_exit.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

# FIT-01: the completion table, the variable table and `help`, in the two resident builds.
SHELL_FIT01_DEPS := test_shell_fit01.c $(SHELL_STUB_SRC) stubs/close_eio.c \
                    $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) \
                    $(ROOT)/apps/system/shell_core/help.txt $(ROOT)/sdk/re/glob.c tassert.h

test_shell_fit01: $(SHELL_FIT01_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_THIN $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_fit01.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_fit01_old: $(SHELL_FIT01_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_OLD_BUILD $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_fit01.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_fit01_vars_old: test_shell_fit01_vars.c $(SHELL_FIT01_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_OLD_BUILD $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_fit01_vars.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_fit01_vars_sh: test_shell_fit01_vars.c $(SHELL_FIT01_DEPS)
	$(CC) $(CFLAGS) -Wno-error=format-truncation -DSHELL_SH $(SHELL_INCS) -Wl,--wrap=close \
	    test_shell_fit01_vars.c shell_stubs.c stubs/close_eio.c $(ROOT)/sdk/re/glob.c -o $@

SSD_DIR := $(ROOT)/apps/system/bin/start-stop-daemon

test_start_stop_daemon: test_start_stop_daemon.c $(SSD_DIR)/ssd_cli.c $(SSD_DIR)/ssd_cli.h $(SSD_DIR)/start-stop-daemon.c tassert.h
	$(CC) $(CFLAGS) -Wno-unused-result -I$(SSD_DIR) -I$(ROOT)/kernel/duneos_kernel/include test_start_stop_daemon.c $(SSD_DIR)/ssd_cli.c -o $@

test_shell_handoff_full: test_shell_handoff_full.c shell_config_sh.c \
                         $(ROOT)/apps/system/shell_core/shell_config.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/shell_core test_shell_handoff_full.c shell_config_sh.c -o $@

# SCRIPT-04: the line runner and sh side by side, joined by the hand-off.
test_shell_handoff: test_shell_handoff.c shell_unit_runner.c shell_unit_sh.c shell_units.h \
                    $(SHELL_STUB_SRC) $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) \
                    $(wildcard $(ROOT)/apps/system/bin/sh/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation $(SHELL_INCS) test_shell_handoff.c \
	    shell_unit_runner.c shell_unit_sh.c shell_stubs.c $(ROOT)/sdk/re/glob.c -o $@

# SCRIPT-04: the job table, from the shipped header.
test_shell_jobs: test_shell_jobs.c $(ROOT)/apps/system/shell_core/shell_jobs.h \
                 $(ROOT)/apps/system/shell_core/shell_wait.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/shell_core test_shell_jobs.c -o $@

# SHELL-BG-01: `run -b` option split and the trailing `&`, from the shipped header.
test_shell_bg: test_shell_bg.c $(wildcard $(ROOT)/apps/system/shell_core/*.h) tassert.h
	$(CC) $(CFLAGS) -DSHELL_THIN -I$(ROOT)/apps/system/shell_core test_shell_bg.c -o $@

test_shell_bg_sh: test_shell_bg.c $(wildcard $(ROOT)/apps/system/shell_core/*.h) tassert.h
	$(CC) $(CFLAGS) -DSHELL_SH -I$(ROOT)/apps/system/shell_core test_shell_bg.c -o $@

# SHELL-BG-01: /dev/shellpipe's owner filter, from the shipped driver.
test_shellpipe: test_shellpipe.c $(KSRC)/drivers/drv_shellpipe.c \
                $(KINC)/duneos/shellpipe.h $(KINC)/duneos/osal.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_shellpipe.c -o $@

# SHELL-SPAWN-01: the foreground-child records, the stdout/pipe buffer and the
# shell's pure wait helpers, each from the shipped source.
test_child_wait: test_child_wait.c $(KSRC)/child_table.c $(KINC)/duneos/child_table.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_child_wait.c $(KSRC)/child_table.c -o $@

# SHELL-RUN-01: a shell job does not take the captured pool.
test_child_background: test_child_background.c $(KSRC)/child_table.c $(KSRC)/captured_pool.c \
                       $(KINC)/duneos/child_table.h $(KINC)/duneos/captured_pool.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_child_background.c $(KSRC)/child_table.c \
	    $(KSRC)/captured_pool.c -o $@

# POSIX-05: the status word, the argument block, the file-action plan and the spawnp
# search, from the shipped spawn_core.c and child_table.c.
test_spawn_status: test_spawn_status.c $(KSRC)/spawn_core.c $(KSRC)/child_table.c $(KSRC)/fs_perm.c \
                   $(KINC)/duneos/spawn_core.h $(KINC)/duneos/child_table.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_spawn_status.c $(KSRC)/spawn_core.c $(KSRC)/child_table.c \
	    $(KSRC)/fs_perm.c -o $@

test_spawn_args: test_spawn_args.c $(KSRC)/spawn_core.c $(KSRC)/child_table.c $(KSRC)/fs_perm.c \
                 $(KINC)/duneos/spawn_core.h $(KINC)/duneos/bin_args.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_spawn_args.c $(KSRC)/spawn_core.c $(KSRC)/child_table.c \
	    $(KSRC)/fs_perm.c -o $@

test_spawn_actions: test_spawn_actions.c $(KSRC)/spawn_core.c $(KSRC)/fs_perm.c \
                    $(KINC)/duneos/spawn_core.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_spawn_actions.c $(KSRC)/spawn_core.c $(KSRC)/fs_perm.c -o $@

test_stdout_relay: test_stdout_relay.c $(KSRC)/stdout_relay.c $(KINC)/duneos/stdout_relay.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_stdout_relay.c $(KSRC)/stdout_relay.c -o $@

test_tail_follow: test_tail_follow.c $(ROOT)/apps/system/bin/tail/tail_follow.h tassert.h
	$(CC) $(CFLAGS) test_tail_follow.c -o $@

test_thread_place: test_thread_place.c $(KSRC)/thread_place.c $(KINC)/duneos/thread_place.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_thread_place.c $(KSRC)/thread_place.c -o $@

test_shell_wait: test_shell_wait.c $(ROOT)/apps/system/shell_core/shell_wait.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/shell_core test_shell_wait.c -o $@

DIAG_DIR := $(KSRC)/diag

# MEASURE-01: histogram percentiles, interrupt-off run tracking and the report lines, from the
# SHIPPED sources. -Werror keeps them free of ESP-IDF; only measure.c touches the SDK.
MEASURE_SRC := $(DIAG_DIR)/measure_hist.c $(DIAG_DIR)/measure_irq.c $(DIAG_DIR)/measure_fmt.c \
               $(DIAG_DIR)/measure_sched.c
test_measure: test_measure.c measure_golden.h $(MEASURE_SRC) $(DIAG_DIR)/measure_hist.h \
              $(DIAG_DIR)/measure_irq.h $(DIAG_DIR)/measure_fmt.h $(DIAG_DIR)/measure_sched.h tassert.h
	$(CC) $(CFLAGS) -I$(DIAG_DIR) test_measure.c $(MEASURE_SRC) -o $@

# AUDIO-01: /dev/dsp's OSS negotiation, from the SHIPPED kernel source. -Werror
# here is what keeps pcm_params.c free of ESP-IDF and FreeRTOS.
AUDIO_DIR := $(KSRC)/drivers/audio
test_pcm_params: test_pcm_params.c $(AUDIO_DIR)/pcm_params.c $(AUDIO_DIR)/pcm_params.h \
                 $(AUDIO_DIR)/pcm_codec.c $(AUDIO_DIR)/pcm_codec.h \
                 $(KINC)/duneos/soundcard.h tassert.h
	$(CC) $(CFLAGS) -I$(AUDIO_DIR) -I$(KINC) test_pcm_params.c \
	    $(AUDIO_DIR)/pcm_params.c $(AUDIO_DIR)/pcm_codec.c -o $@

# PORT-P4-09: the ES8311 register sequences, from the SHIPPED lib/es8311 source.
test_es8311_seq: test_es8311_seq.c $(ROOT)/lib/es8311/es8311_seq.c \
                 $(ROOT)/lib/es8311/include/duneos/es8311.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/lib/es8311/include test_es8311_seq.c \
	    $(ROOT)/lib/es8311/es8311_seq.c -o $@

# AUDIO-01: the shipped tone generator; the same -Werror build keeps sdk/audio
# free of anything an app cannot link.
test_tone: test_tone.c $(ROOT)/sdk/audio/libtone.c \
           $(ROOT)/sdk/audio/include/duneos/tone.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/audio/include test_tone.c \
	    $(ROOT)/sdk/audio/libtone.c -o $@

test_ui_hint: test_ui_hint.c $(ROOT)/sdk/ui/include/duneos/ui_hint.h \
              $(ROOT)/apps/user/wifi/wifi_hint.h \
              $(ROOT)/apps/user/wifiscan/wifiscan_hint.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/apps/user/wifi -I$(ROOT)/apps/user/wifiscan \
	    test_ui_hint.c -o $@

# SDK-SLIM-01: the status bar's pixels for each ambient state, from the SHIPPED
# gfx.c, gfx_alpha.c, ui.c, ui_themes.c and ui_statusbar.c on an offscreen canvas.
test_ui_statusbar: test_ui_statusbar.c $(ROOT)/sdk/ui/ui_statusbar.c $(ROOT)/sdk/ui/ui.c \
                   theme_model.c theme_model.h $(ROOT)/sdk/ui/ui_themes.c \
                   $(ROOT)/sdk/display/gfx.c $(ROOT)/sdk/display/gfx_alpha.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_ui_statusbar.c -o $@
test_ui_statusbar_round: test_ui_statusbar.c $(ROOT)/sdk/ui/ui_statusbar.c $(ROOT)/sdk/ui/ui.c \
                   theme_model.c theme_model.h $(ROOT)/sdk/ui/ui_themes.c \
                   $(ROOT)/sdk/display/gfx.c $(ROOT)/sdk/display/gfx_alpha.c tassert.h
	$(CC) $(CFLAGS) -Wno-unused-function -DDUNEOS_DISPLAY_CORNER_RADIUS=23 -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_ui_statusbar.c -o $@

# BALA-01: the gauge widgets' placement and their rectangle, from the shipped sources.
test_ui_gauge: test_ui_gauge.c $(ROOT)/sdk/ui/ui_gauge.c $(ROOT)/sdk/ui/include/duneos/ui_gauge.h \
               $(ROOT)/sdk/ui/ui.c theme_model.c theme_model.h $(ROOT)/sdk/ui/ui_themes.c \
               $(ROOT)/sdk/display/gfx.c $(ROOT)/sdk/display/gfx_alpha.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_ui_gauge.c -lm -o $@

test_tone_ui: test_tone_ui.c $(ROOT)/apps/user/tone/tone_ui.h \
              $(ROOT)/sdk/input/libinput.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/user/tone -I$(ROOT)/sdk/input/include \
	    -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_tone_ui.c $(ROOT)/sdk/input/libinput.c -o $@

# AUDIO-02: the shipped WAV and RTTTL decoders. The same -Werror build is what
# keeps sdk/audio free of ESP-IDF, FreeRTOS and any fd — each test links only
# the pure decoder sources (librtttl renders through the shipped libtone).
AUDIO_INC := -I$(ROOT)/sdk/audio/include
test_wav: test_wav.c $(ROOT)/sdk/audio/libwav.c \
          $(ROOT)/sdk/audio/include/duneos/audio_decode.h \
          $(ROOT)/sdk/audio/include/duneos/tone.h tassert.h
	$(CC) $(CFLAGS) $(AUDIO_INC) test_wav.c $(ROOT)/sdk/audio/libwav.c -o $@

test_rtttl: test_rtttl.c $(ROOT)/sdk/audio/librtttl.c $(ROOT)/sdk/audio/libtone.c \
            $(ROOT)/sdk/audio/include/duneos/audio_decode.h \
            $(ROOT)/sdk/audio/include/duneos/tone.h tassert.h
	$(CC) $(CFLAGS) $(AUDIO_INC) test_rtttl.c \
	    $(ROOT)/sdk/audio/librtttl.c $(ROOT)/sdk/audio/libtone.c -o $@

# The shipped userspace CC1101 library, production transport included: the
# same -Werror build is what keeps sdk/radio free of ESP-IDF and FreeRTOS.
test_cc1101: test_cc1101.c $(ROOT)/sdk/radio/libcc1101.c \
             $(ROOT)/sdk/radio/include/duneos/cc1101.h \
             $(ROOT)/kernel/duneos_kernel/include/duneos/spidev.h \
             $(ROOT)/kernel/duneos_kernel/include/duneos/gpio_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/radio/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_cc1101.c $(ROOT)/sdk/radio/libcc1101.c -o $@

# 24.12: /dev/spidev's Linux layout and its pure request/message half, and
# termios on the UARTs: the shipped headers, the pure kernel mappings and
# libdune's wrappers. The test defines ioctl() itself, so each wrapper's
# request is seen; the same -Werror build keeps the kernel halves free of
# ESP-IDF.
DRV_DIR := $(KSRC)/drivers
test_spidev_abi: test_spidev_abi.c $(KINC)/duneos/spidev.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_spidev_abi.c -o $@

test_spidev_msg: test_spidev_msg.c $(DRV_DIR)/spidev_msg.c $(DRV_DIR)/spidev_msg.h \
                 $(KINC)/duneos/spidev.h tassert.h
	$(CC) $(CFLAGS) -I$(DRV_DIR) -I$(KINC) test_spidev_msg.c \
	    $(DRV_DIR)/spidev_msg.c -o $@

test_spidev_msg_words: test_spidev_msg.c $(DRV_DIR)/spidev_msg.c $(DRV_DIR)/spidev_msg.h \
                 $(KINC)/duneos/spidev.h tassert.h
	$(CC) $(CFLAGS) -DCONFIG_DUNEOS_SPI_WORDS=1 -I$(DRV_DIR) -I$(KINC) test_spidev_msg.c \
	    $(DRV_DIR)/spidev_msg.c -o $@

test_termios: test_termios.c $(DRV_DIR)/termios_dev.c $(DRV_DIR)/termios_dev.h \
              $(ROOT)/libdune/src/libdune_termios.c $(KINC)/duneos/termios.h \
              $(KINC)/sys/termios.h $(KINC)/duneos/hal_uart.h tassert.h
	$(CC) $(CFLAGS) -I$(DRV_DIR) -I$(KINC) test_termios.c \
	    $(DRV_DIR)/termios_dev.c $(ROOT)/libdune/src/libdune_termios.c -o $@

# STOP-FORCE-01: the write of /dev/ttyS0 in pieces, from the shipped drv_uart.c.
TESTS += test_drv_uart

# STOP-FORCE-01: the transmit wait of hal_ir_idf.c over a model of the RMT driver.
test_hal_ir_tx: test_hal_ir_tx.c $(ROOT)/arch/xtensa_esp32s3/hal/hal_ir_idf.c \
                $(KSRC)/drivers/ir/rf_tx_pack.c tassert.h
	$(CC) $(CFLAGS) -Istubs_rmt -I$(KSRC)/drivers/ir -I$(ROOT)/kernel/duneos_kernel/include \
	    test_hal_ir_tx.c $(KSRC)/drivers/ir/rf_tx_pack.c -o $@
TESTS += test_hal_ir_tx
all: test_drv_uart test_hal_ir_tx

test_drv_uart: test_drv_uart.c $(KSRC)/drivers/drv_uart.c $(DRV_DIR)/termios_dev.c $(DRV_DIR)/termios_dev.h \
               $(KINC)/duneos/hal_uart.h $(KINC)/duneos/dev_driver.h stubs_uart/board_config.h tassert.h
	$(CC) $(CFLAGS) -Istubs_uart -I$(KINC) -I$(DRV_DIR) test_drv_uart.c $(DRV_DIR)/termios_dev.c -o $@

# SUBGHZ-02: the pure ".sub" reader/writer. sub_file.c itself touches no fd and
# no ESP-IDF; AC4 requires its frequency-band check to reach the shipped
# cc1101_freq_word, so libcc1101.c is linked alongside it (nothing else). The
# same -Werror gate keeps both free of anything an app cannot link.
test_sub_file: test_sub_file.c $(ROOT)/sdk/radio/sub_file.c \
               $(ROOT)/sdk/radio/include/duneos/sub_file.h \
               $(ROOT)/sdk/radio/libcc1101.c \
               $(ROOT)/sdk/radio/include/duneos/cc1101.h \
               $(ROOT)/kernel/duneos_kernel/include/duneos/spidev.h \
               $(ROOT)/kernel/duneos_kernel/include/duneos/gpio_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/radio/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_sub_file.c $(ROOT)/sdk/radio/sub_file.c \
	    $(ROOT)/sdk/radio/libcc1101.c -o $@

# SUBGHZ-03: the pure capture converter and name picker, plus the worst case
# through the shipped sub_serialize()/sub_parse().
test_sub_capture: test_sub_capture.c $(ROOT)/sdk/radio/sub_capture.c \
                  $(ROOT)/sdk/radio/include/duneos/sub_capture.h \
                  $(ROOT)/sdk/radio/sub_file.c \
                  $(ROOT)/sdk/radio/include/duneos/sub_file.h \
                  $(ROOT)/sdk/radio/libcc1101.c \
                  $(ROOT)/sdk/radio/include/duneos/cc1101.h \
                  $(KINC)/duneos/lirc_ioctl.h \
                  $(KINC)/duneos/spidev.h $(KINC)/duneos/gpio_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/radio/include -I$(KINC) \
	    test_sub_capture.c $(ROOT)/sdk/radio/sub_capture.c \
	    $(ROOT)/sdk/radio/sub_file.c $(ROOT)/sdk/radio/libcc1101.c -o $@

# NFC-01: the shipped userspace PN532 library, production transport included:
# the same -Werror build is what keeps sdk/nfc free of ESP-IDF and FreeRTOS.
test_pn532: test_pn532.c $(ROOT)/sdk/nfc/libpn532.c \
            $(ROOT)/sdk/nfc/include/duneos/pn532.h \
            $(ROOT)/kernel/duneos_kernel/include/duneos/i2c_ioctl.h \
            $(ROOT)/kernel/duneos_kernel/include/duneos/gpio_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/nfc/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_pn532.c $(ROOT)/sdk/nfc/libpn532.c -o $@

# NFC-02: the .nfc card model, format, dictionary, NDEF parser, saved-list
# names and the read state machine. All pure: the same -Werror build keeps
# sdk/nfc free of ESP-IDF, FreeRTOS and any fd. The file test and the NDEF
# test also run under AddressSanitizer (every parse is on an exact-size block).
NFC_INC := -I$(ROOT)/sdk/nfc/include
NFC_HDR := $(wildcard $(ROOT)/sdk/nfc/include/duneos/nfc_*.h)
NFC_SAN := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

test_nfc_file: test_nfc_file.c $(ROOT)/sdk/nfc/nfc_file.c $(ROOT)/sdk/nfc/nfc_card.c \
               $(NFC_HDR) tassert.h fixtures/nfc/ntag215.nfc
	$(CC) $(CFLAGS) $(NFC_SAN) $(NFC_INC) test_nfc_file.c \
	    $(ROOT)/sdk/nfc/nfc_file.c $(ROOT)/sdk/nfc/nfc_card.c -o $@

test_nfc_dict: test_nfc_dict.c $(ROOT)/sdk/nfc/nfc_dict.c $(NFC_HDR) tassert.h
	$(CC) $(CFLAGS) $(NFC_INC) test_nfc_dict.c $(ROOT)/sdk/nfc/nfc_dict.c -o $@

test_nfc_card: test_nfc_card.c $(ROOT)/sdk/nfc/nfc_card.c $(NFC_HDR) tassert.h
	$(CC) $(CFLAGS) $(NFC_INC) test_nfc_card.c $(ROOT)/sdk/nfc/nfc_card.c -o $@

test_nfc_ndef: test_nfc_ndef.c $(ROOT)/sdk/nfc/nfc_ndef.c $(ROOT)/sdk/nfc/nfc_card.c \
               $(NFC_HDR) tassert.h
	$(CC) $(CFLAGS) $(NFC_SAN) $(NFC_INC) test_nfc_ndef.c \
	    $(ROOT)/sdk/nfc/nfc_ndef.c $(ROOT)/sdk/nfc/nfc_card.c -o $@

test_nfc_names: test_nfc_names.c $(ROOT)/sdk/nfc/nfc_names.c $(ROOT)/sdk/nfc/nfc_card.c \
                $(ROOT)/sdk/nfc/nfc_file.c $(NFC_HDR) tassert.h
	$(CC) $(CFLAGS) $(NFC_INC) test_nfc_names.c $(ROOT)/sdk/nfc/nfc_names.c \
	    $(ROOT)/sdk/nfc/nfc_card.c $(ROOT)/sdk/nfc/nfc_file.c -o $@

test_nfc_read: test_nfc_read.c $(ROOT)/sdk/nfc/nfc_reader.c $(ROOT)/sdk/nfc/nfc_card.c \
               $(ROOT)/sdk/nfc/nfc_file.c $(ROOT)/sdk/nfc/nfc_dict.c \
               $(ROOT)/sdk/nfc/libpn532.c $(NFC_HDR) \
               $(ROOT)/sdk/nfc/include/duneos/pn532.h tassert.h
	$(CC) $(CFLAGS) $(NFC_INC) -I$(ROOT)/kernel/duneos_kernel/include test_nfc_read.c \
	    $(ROOT)/sdk/nfc/nfc_reader.c $(ROOT)/sdk/nfc/nfc_card.c $(ROOT)/sdk/nfc/nfc_file.c \
	    $(ROOT)/sdk/nfc/nfc_dict.c $(ROOT)/sdk/nfc/libpn532.c -o $@

test_nfc_write: test_nfc_write.c $(ROOT)/sdk/nfc/nfc_write.c $(ROOT)/sdk/nfc/nfc_card.c \
                $(ROOT)/sdk/nfc/libpn532.c $(NFC_HDR) \
                $(ROOT)/sdk/nfc/include/duneos/pn532.h tassert.h
	$(CC) $(CFLAGS) $(NFC_INC) -I$(ROOT)/kernel/duneos_kernel/include test_nfc_write.c \
	    $(ROOT)/sdk/nfc/nfc_write.c $(ROOT)/sdk/nfc/nfc_card.c $(ROOT)/sdk/nfc/libpn532.c -o $@

test_nfc_emulate: test_nfc_emulate.c $(ROOT)/sdk/nfc/nfc_emulate.c $(ROOT)/sdk/nfc/nfc_ndef.c \
                  $(ROOT)/sdk/nfc/nfc_card.c $(ROOT)/sdk/nfc/nfc_file.c \
                  $(ROOT)/sdk/nfc/libpn532.c $(NFC_HDR) \
                  $(ROOT)/sdk/nfc/include/duneos/pn532.h tassert.h \
                  fixtures/nfc/ntag215_ndef_url.nfc
	$(CC) $(CFLAGS) $(NFC_INC) -I$(ROOT)/kernel/duneos_kernel/include test_nfc_emulate.c \
	    $(ROOT)/sdk/nfc/nfc_emulate.c $(ROOT)/sdk/nfc/nfc_ndef.c $(ROOT)/sdk/nfc/nfc_card.c \
	    $(ROOT)/sdk/nfc/nfc_file.c $(ROOT)/sdk/nfc/libpn532.c -o $@

test_nfc_probe: test_nfc_probe.c $(ROOT)/sdk/nfc/nfc_probe.c $(ROOT)/sdk/nfc/nfc_card.c \
                $(ROOT)/sdk/nfc/libpn532.c $(NFC_HDR) \
                $(ROOT)/sdk/nfc/include/duneos/pn532.h tassert.h
	$(CC) $(CFLAGS) $(NFC_INC) -I$(ROOT)/kernel/duneos_kernel/include test_nfc_probe.c \
	    $(ROOT)/sdk/nfc/nfc_probe.c $(ROOT)/sdk/nfc/nfc_card.c $(ROOT)/sdk/nfc/libpn532.c -o $@

# NFC-USB-01: the HSU<->I2C transport the USB-CDC relay carries arbitrary PN532
# frames over. Pure and fd-free like the framing half of libpn532.c; the same
# -Werror build keeps it free of ESP-IDF, FreeRTOS and any fd.
test_pn532_hsu: test_pn532_hsu.c $(ROOT)/sdk/nfc/libpn532_hsu.c \
            $(ROOT)/sdk/nfc/include/duneos/pn532_hsu.h \
            $(ROOT)/sdk/nfc/include/duneos/pn532.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/nfc/include \
	    test_pn532_hsu.c $(ROOT)/sdk/nfc/libpn532_hsu.c -o $@

# IR-01: RMT level runs -> LIRC mode2, compiled from the SHIPPED kernel unit.
# -Werror here is what keeps ir_mode2.c free of ESP-IDF and FreeRTOS, so the
# RMT ISR and this host build run the same code.
IR_DIR := $(ROOT)/kernel/duneos_kernel/src/drivers/ir
test_ir_mode2: test_ir_mode2.c $(IR_DIR)/ir_mode2.c $(IR_DIR)/ir_mode2.h \
               $(KINC)/duneos/lirc_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(IR_DIR) -I$(KINC) test_ir_mode2.c $(IR_DIR)/ir_mode2.c -o $@

# SUBGHZ-04: the sub-GHz transmit packer, mode2 words -> RMT symbols, from the
# shipped kernel unit that hal_ir.c's encoder callback runs.
test_rf_tx_pack: test_rf_tx_pack.c $(IR_DIR)/rf_tx_pack.c $(KINC)/duneos/rf_tx_pack.h \
                 $(KINC)/duneos/lirc_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(IR_DIR) -I$(KINC) test_rf_tx_pack.c $(IR_DIR)/rf_tx_pack.c -o $@

# SUBGHZ-04: the pure KeeLoq-shaped frame recogniser (labels, never decodes).
test_sub_rolling: test_sub_rolling.c $(ROOT)/sdk/radio/sub_rolling.c \
                  $(ROOT)/sdk/radio/include/duneos/sub_rolling.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/radio/include \
	    test_sub_rolling.c $(ROOT)/sdk/radio/sub_rolling.c -o $@

# SUBGHZ-04 S4: the static-protocol decoder and encoder (Princeton, CAME, Nice FLO,
# Linear, GateTX, Holtek) and the KeeLoq label, from the shipped sub_proto.c.
SUB_PROTO_SRC := $(ROOT)/sdk/radio/sub_proto.c $(ROOT)/sdk/radio/sub_rolling.c \
                 $(ROOT)/sdk/radio/sub_file.c $(ROOT)/sdk/radio/libcc1101.c
SUB_PROTO_HDR := $(ROOT)/sdk/radio/include/duneos/sub_proto.h \
                 $(ROOT)/sdk/radio/include/duneos/sub_file.h \
                 $(ROOT)/sdk/radio/include/duneos/sub_rolling.h tassert.h
test_sub_decode: test_sub_decode.c $(SUB_PROTO_SRC) $(SUB_PROTO_HDR)
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/radio/include -I$(KINC) test_sub_decode.c $(SUB_PROTO_SRC) -o $@
test_sub_encode: test_sub_encode.c $(SUB_PROTO_SRC) $(SUB_PROTO_HDR)
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/radio/include -I$(KINC) test_sub_encode.c $(SUB_PROTO_SRC) -o $@

# SUBGHZ-04 S3: file names, the frequency lists, the hopper and the peak hold.
test_sub_region: test_sub_region.c $(ROOT)/sdk/radio/sub_names.c $(ROOT)/sdk/radio/libcc1101.c \
                 $(ROOT)/sdk/radio/include/duneos/sub_names.h \
                 $(ROOT)/sdk/radio/include/duneos/cc1101.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/radio/include -I$(KINC) \
	    test_sub_region.c $(ROOT)/sdk/radio/sub_names.c $(ROOT)/sdk/radio/libcc1101.c -o $@

# IR-01, IR-03: the shipped userspace decoders, the fourteen Flipper protocols
# over mode2 samples.
IR_SDK := $(ROOT)/sdk/ir
IR_HDRS := $(IR_SDK)/include/duneos/ir_decode.h $(IR_SDK)/include/duneos/ir_encode.h \
           $(IR_SDK)/include/duneos/ir_file.h $(IR_SDK)/ir_timing.h
test_ir_decode: test_ir_decode.c $(IR_SDK)/ir_decode.c $(IR_HDRS) \
                $(KINC)/duneos/lirc_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(IR_SDK)/include -I$(KINC) \
	    test_ir_decode.c $(IR_SDK)/ir_decode.c -o $@

# RADIO-FOLLOWUP-01: the frames of one learned signal joined into a raw record.
test_ir_learn: test_ir_learn.c $(IR_SDK)/ir_learn.c $(IR_SDK)/include/duneos/ir_learn.h \
               $(KINC)/duneos/lirc_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(IR_SDK)/include -I$(KINC) \
	    test_ir_learn.c $(IR_SDK)/ir_learn.c -o $@

# IR-02: the shipped encoders, round-tripped through the shipped decoder — one
# build links both so a timing constant that drifts between them fails here.
test_ir_encode: test_ir_encode.c $(IR_SDK)/ir_encode.c $(IR_SDK)/ir_decode.c $(IR_HDRS) \
                $(KINC)/duneos/lirc_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(IR_SDK)/include -I$(KINC) \
	    test_ir_encode.c $(IR_SDK)/ir_encode.c $(IR_SDK)/ir_decode.c -o $@

# IR-02, IR-03: the shipped Flipper .ir reader, serializer and editor, over the
# hand-written fixtures. The allocation functions are wrapped: the reader must
# not call them (the test fails if it does).
test_ir_file: test_ir_file.c $(IR_SDK)/ir_file.c $(IR_SDK)/ir_decode.c $(IR_HDRS) \
              $(wildcard fixtures/ir/*.ir) tassert.h
	$(CC) $(CFLAGS) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc \
	    -I$(IR_SDK)/include -I$(KINC) test_ir_file.c $(IR_SDK)/ir_file.c $(IR_SDK)/ir_decode.c -o $@

# IR-03 AC14: opt-in, not part of `test`. Every .ir file of a Flipper-IRDB checkout
# through the reader: make -C tests/host irdb-corpus IRDB_DIR=/path/to/Flipper-IRDB
irdb_corpus: irdb_corpus.c $(IR_SDK)/ir_file.c $(IR_SDK)/ir_decode.c $(IR_HDRS)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -I$(IR_SDK)/include -I$(KINC) irdb_corpus.c $(IR_SDK)/ir_file.c \
	    $(IR_SDK)/ir_decode.c -o $@

irdb-corpus: irdb_corpus
	IRDB_DIR="$(IRDB_DIR)" ./irdb_corpus

# TVBGONE-01: the tvbgone app's pure half (the built-in power-code table and
# the sweep cursor), compiled from the SHIPPED app source and round-tripped
# through the SHIPPED encoder/decoder — one build links all three, so a timing
# or field drift between them fails here. ir_decode.h gives the frame type; the
# app include dir gives tvbgone_model.h.
TVBGONE_DIR := $(ROOT)/apps/user/tvbgone
test_tvbgone: test_tvbgone.c $(TVBGONE_DIR)/tvbgone_model.c \
              $(TVBGONE_DIR)/tvbgone_model.h \
              $(ROOT)/sdk/ir/ir_encode.c $(ROOT)/sdk/ir/ir_decode.c $(IR_HDRS) \
              $(KINC)/duneos/lirc_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(TVBGONE_DIR) -I$(ROOT)/sdk/ir/include -I$(KINC) \
	    test_tvbgone.c $(TVBGONE_DIR)/tvbgone_model.c \
	    $(ROOT)/sdk/ir/ir_encode.c $(ROOT)/sdk/ir/ir_decode.c -o $@

# SHELL-01: the shipped helper, #included with open/close stubbed by the test.
test_shell_fd_guard: test_shell_fd_guard.c \
                     $(ROOT)/apps/system/shell_core/shell_fd_guard.c tassert.h
	$(CC) $(CFLAGS) test_shell_fd_guard.c -o $@

# TMPFS-02: the shell's failed-write decisions, from the shipped header.
test_shell_redir_policy: test_shell_redir_policy.c \
                         $(ROOT)/apps/system/shell_core/shell_redir_policy.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/shell_core test_shell_redir_policy.c -o $@

# SHELL-02: fd 1 of a captured run, from the SHIPPED loader, shell and
# captured-state sources against a model of the global fd table.
test_captured_stdout: test_captured_stdout.c \
                      $(ROOT)/kernel/duneos_loader/src/captured_stdout.c \
                      $(ROOT)/apps/system/shell_core/shell_fd_guard.c \
                      $(KSRC)/captured_state.c $(KINC)/duneos/captured_state.h \
                      $(KINC)/duneos/shellpipe.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_captured_stdout.c $(KSRC)/captured_state.c -o $@

# MEM-01: the exec pool's extent allocator, from the shipped source. -Werror here
# keeps exec_pool.c free of ESP-IDF and FreeRTOS.
test_exec_pool: test_exec_pool.c $(ROOT)/kernel/duneos_loader/src/exec_pool.c \
                $(ROOT)/kernel/duneos_loader/include/duneos/exec_pool.h tassert.h
	$(CC) $(CFLAGS) $(LOADER_INC) test_exec_pool.c \
	    $(ROOT)/kernel/duneos_loader/src/exec_pool.c -o $@

# NET-RAM-04: the pool as the targets without overflow ranges compile it.
test_exec_pool_single: test_exec_pool_single.c $(ROOT)/kernel/duneos_loader/src/exec_pool.c \
                $(ROOT)/kernel/duneos_loader/include/duneos/exec_pool.h tassert.h
	$(CC) $(CFLAGS) $(LOADER_INC) -DDUNEOS_EXEC_POOL_MAX_OVERFLOW=0 test_exec_pool_single.c \
	    $(ROOT)/kernel/duneos_loader/src/exec_pool.c -o $@

# EXEC-OVERFLOW-S3: the pool as the ESP32-S3 compiles it, a fixed range and two overflow slots.
test_exec_pool_s3: test_exec_pool_s3.c $(ROOT)/kernel/duneos_loader/src/exec_pool.c \
                $(ROOT)/kernel/duneos_loader/include/duneos/exec_pool.h tassert.h
	$(CC) $(CFLAGS) $(LOADER_INC) -DDUNEOS_EXEC_POOL_MAX_OVERFLOW=2 test_exec_pool_s3.c \
	    $(ROOT)/kernel/duneos_loader/src/exec_pool.c -o $@

# NET-RAM-04: the word-only writes into the plain ESP32's IRAM-only exec pool, against a
# fake memory that aborts on any access but an aligned 32-bit load or store.
test_exec_write: test_exec_write.c $(ROOT)/kernel/duneos_loader/src/exec_write.c \
                 $(ROOT)/kernel/duneos_loader/src/reloc_slot0.c \
                 $(ROOT)/kernel/duneos_loader/include/duneos/exec_write.h \
                 $(ROOT)/kernel/duneos_loader/include/duneos/reloc_slot0.h tassert.h
	$(CC) $(CFLAGS) $(LOADER_INC) -I$(KINC) -DCONFIG_DUNEOS_KERNEL_SILENT test_exec_write.c \
	    $(ROOT)/kernel/duneos_loader/src/exec_write.c $(ROOT)/kernel/duneos_loader/src/reloc_slot0.c -o $@

# LOADER-01: the shipped import check against a stub export table.
test_load_imports: test_load_imports.c \
                   $(ROOT)/kernel/duneos_loader/src/load_imports.c \
                   $(ROOT)/kernel/duneos_loader/src/load_imports.h \
                   $(ELF_SRC) $(ELF_HDR) $(KINC)/duneos/abi.h tassert.h
	$(CC) $(CFLAGS) $(ELF_INC) -I$(KINC) \
	    -I$(ROOT)/kernel/duneos_loader/src test_load_imports.c \
	    $(ROOT)/kernel/duneos_loader/src/load_imports.c $(ELF_SRC) -o $@

# The Settings app's pure half, compiled from the shipped app source: no libdune,
# no gfx, so a target-only dependency creeping in breaks this build.
SETTINGS_DIR := $(ROOT)/apps/user/settings
test_settings_model: test_settings_model.c $(SETTINGS_DIR)/settings_model.c \
                     $(SETTINGS_DIR)/settings_model.h $(SETTINGS_DIR)/duneos.yaml \
                     theme_model.c theme_model.h $(ROOT)/sdk/ui/ui_themes.c \
                     $(KINC)/duneos/sd_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(SETTINGS_DIR) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include -I$(KINC) \
	    $(LED_INC) -DSETTINGS_MANIFEST='"$(abspath $(SETTINGS_DIR))/duneos.yaml"' \
	    test_settings_model.c $(SETTINGS_DIR)/settings_model.c \
	    theme_model.c $(LED_SRC) -lm -Wl,--wrap=ioctl -o $@

# BENCH-FIX-01: the Settings menu repaints when its highlight moves.
test_settings_menu: test_settings_menu.c $(SETTINGS_DIR)/settings_menu.c \
                    $(SETTINGS_DIR)/settings_menu.h $(ROOT)/sdk/ui/ui_action_menu.c tassert.h
	$(CC) $(CFLAGS) -I$(SETTINGS_DIR) -I$(ROOT)/sdk/ui/include -I$(ROOT)/sdk/display/include -I$(KINC) \
	    test_settings_menu.c $(SETTINGS_DIR)/settings_menu.c $(ROOT)/sdk/ui/ui_action_menu.c \
	    $(ROOT)/sdk/ui/ui_action_menu_draw.c -o $@

test_exec_replay: test_exec_replay.c $(ROOT)/kernel/duneos_loader/src/exec_pool.c \
                  $(ROOT)/kernel/duneos_loader/include/duneos/exec_pool.h \
                  fixtures/exec_replay.txt tassert.h
	$(CC) $(CFLAGS) $(LOADER_INC) -DDUNEOS_EXEC_POOL_MAX_OVERFLOW=0 \
	    -DEXEC_TRACE='"$(abspath fixtures/exec_replay.txt)"' test_exec_replay.c \
	    $(ROOT)/kernel/duneos_loader/src/exec_pool.c -o $@

test_net_exclusive: test_net_exclusive.c $(ROOT)/sdk/net/net_exclusive.c \
                    $(ROOT)/sdk/net/include/duneos/net_exclusive.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include test_net_exclusive.c \
	    $(ROOT)/sdk/net/net_exclusive.c -o $@

# WIFISCAN-01: the wifiscan app's pure half, compiled from the shipped app
# source. wifi.h is the only kernel piece used: the record layout of the blob.
WIFISCAN_DIR := $(ROOT)/apps/user/wifiscan
test_wifiscan_model: test_wifiscan_model.c $(WIFISCAN_DIR)/wifiscan_model.c \
                     $(WIFISCAN_DIR)/wifiscan_model.h \
                     $(ROOT)/kernel/duneos_kernel/include/duneos/wifi.h tassert.h
	$(CC) $(CFLAGS) -I$(WIFISCAN_DIR) -I$(ROOT)/kernel/duneos_kernel/include -I$(ROOT)/sdk/net/include \
	    test_wifiscan_model.c $(WIFISCAN_DIR)/wifiscan_model.c -o $@

# LAUNCH-01 (categories): the launcher's pure half, compiled from the shipped
# app source. appmeta.h and input_ioctl.h are headers only: no SDK display or
# input .c, so a gfx or fd dependency creeping in breaks this build.
LAUNCHER_DIR := $(ROOT)/apps/user/launcher
LAUNCHER_CORE := $(ROOT)/apps/user/launcher_core
LAUNCHER_CORE_SRC := $(LAUNCHER_CORE)/lc_catalog.c $(LAUNCHER_CORE)/lc_session.c
LAUNCHER_CORE_HDR := $(LAUNCHER_CORE)/include/launcher_core.h $(LAUNCHER_CORE)/lc_sys.h

# LAUNCHER-03: the front-end-neutral core, from the SHIPPED sources, with no
# sdk/display and no sdk/ui file in the link: the catalogue and the index-driven
# selection / verdict / launch / iconcache calls, over doubles for the card, the
# manifest reader, tmpfs and the supervisor (lc_doubles.h). libappmeta is the real
# requires check. A gfx or ui dependency creeping into the core breaks this build.
test_launcher_core: test_launcher_core.c lc_doubles.h $(LAUNCHER_CORE_SRC) \
                    $(LAUNCHER_CORE_HDR) $(APPMETA_SRC) $(ELF_SRC) $(ELF_HDR) $(LIMITS_HDR) \
                    $(ROOT)/sdk/app/include/duneos/appmeta.h \
                    $(ROOT)/sdk/log/include/duneos/dlog.h \
                    $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -DLC_HOST_DOUBLES $(ELF_INC) -I. -I$(LAUNCHER_CORE)/include \
	    -I$(ROOT)/sdk/app/include -I$(ROOT)/sdk/log/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_launcher_core.c $(LAUNCHER_CORE_SRC) $(APPMETA_SRC) $(ELF_SRC) -o $@

# The carousel front's navigation, from the shipped launcher_model.c and the core's
# grouping (lc_catalog.c); no gfx, no ui, no fd.
test_launcher_model: test_launcher_model.c $(LAUNCHER_DIR)/launcher_model.c \
                     $(LAUNCHER_DIR)/launcher_model.h \
                     $(LAUNCHER_CORE)/lc_catalog.c $(LAUNCHER_CORE)/include/launcher_core.h \
                     $(ROOT)/sdk/app/include/duneos/appmeta.h \
                     $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(LAUNCHER_DIR) -I$(LAUNCHER_CORE)/include -I$(ROOT)/sdk/app/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_launcher_model.c $(LAUNCHER_DIR)/launcher_model.c \
	    $(LAUNCHER_CORE)/lc_catalog.c -o $@

test_elf_validate: test_elf_validate.c elf_corpus.c elf_corpus.h $(ELF_SRC) tassert.h \
                   $(ELF_HDR) $(LIMITS_HDR)
	$(CC) $(CFLAGS) $(ELF_INC) test_elf_validate.c elf_corpus.c $(ELF_SRC) -o $@

test_elf_scan: test_elf_scan.c elf_corpus.c elf_corpus.h $(ELF_SRC) tassert.h \
               $(ELF_HDR) $(LIMITS_HDR)
	$(CC) $(CFLAGS) $(ELF_INC) test_elf_scan.c elf_corpus.c $(ELF_SRC) -o $@

# DUP-01: the SDK-side consumer of the shared reader, compiled from the SHIPPED
# sdk/app/libappmeta.c and the SHIPPED lib/elf/elf_parse.c — no copy of either.
# -Wall -Wextra -Werror is the gate that keeps libappmeta free of anything an
# app cannot link.
test_appmeta: test_appmeta.c elf_corpus.c elf_corpus.h $(APPMETA_SRC) $(ELF_SRC) tassert.h \
              $(ROOT)/sdk/app/include/duneos/appmeta.h $(ELF_HDR) $(LIMITS_HDR) \
              $(ROOT)/kernel/duneos_kernel/include/duneos/input_ioctl.h
	$(CC) $(CFLAGS) $(ELF_INC) -I$(ROOT)/sdk/app/include \
	    -I$(ROOT)/kernel/duneos_kernel/include \
	    test_appmeta.c elf_corpus.c $(APPMETA_SRC) $(ELF_SRC) -o $@

# LEG-41: cJSON is linked in at its STOCK nesting limit on purpose — the test
# asserts that what the pre-parse bound rejects is what cJSON would have
# descended into. Do not pass -DCJSON_NESTING_LIMIT here.
test_manifest_depth: test_manifest_depth.c \
                     $(ROOT)/kernel/duneos_loader/src/manifest_depth.c \
                     $(ROOT)/kernel/duneos_loader/include/duneos/manifest_depth.h \
                     $(CJSON_SRC) tassert.h
	$(CC) $(CFLAGS) $(LOADER_INC) $(CJSON_INC) test_manifest_depth.c \
	    $(ROOT)/kernel/duneos_loader/src/manifest_depth.c $(CJSON_SRC) -o $@

# OSAL-S4: the host pthread backend of duneos/osal.h (AC7), built with gcc and
# no ESP-IDF. -Werror is the gate that keeps osal_pthread.c free of any
# target-only dependency; -pthread links the POSIX threads the semaphore, queue
# and mutex logic is tested across. osal_pthread.c is #ifndef ESP_PLATFORM, so
# it is a no-op in the ESP-IDF kernel build (which compiles osal_freertos.c).
OSAL_SRC := $(KSRC)/osal_pthread.c
OSAL_HDR := $(KINC)/duneos/osal.h $(KINC)/duneos/hal_time.h

OSAL_NOMEM_OBJ := osal_pthread_nomem.o

# OSAL-04: the WiFi control plane (drv_wifi.c) with its lwIP interface, compiled
# from the shipped sources against the pthread OSAL, a fake lwIP and a fake
# hal_wifi. osal_mem_info is the test's own, so the OSAL's copy is renamed away.
$(OSAL_NOMEM_OBJ): $(OSAL_SRC) $(OSAL_HDR)
	$(CC) $(CFLAGS) -pthread -I$(KINC) -Dosal_mem_info=osal_pthread_mem_info -c $(OSAL_SRC) -o $@

test_drv_wifi: test_drv_wifi.c $(KSRC)/drivers/net/drv_wifi.c \
               $(KSRC)/drivers/net/wifi_netif.c $(KSRC)/drivers/net/wifi_netif.h \
               $(KSRC)/drivers/net/wifi_ap_netif.c $(KSRC)/drivers/net/wifi_ap_netif.h \
               $(OSAL_NOMEM_OBJ) $(KINC)/duneos/hal_wifi.h $(KINC)/duneos/hal_lwip.h \
               $(KINC)/duneos/wifi.h $(NETDEV_DEPS) tassert.h \
               $(ETH_NETIF_SRC) $(HAL_ETH_FAKE)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -Istubs -I$(KINC) -I$(KSRC)/drivers/net \
	    test_drv_wifi.c $(KSRC)/drivers/net/drv_wifi.c $(KSRC)/drivers/net/wifi_netif.c \
	    $(KSRC)/drivers/net/wifi_ap_netif.c $(KSRC)/drivers/net/wifi_ap_auth.c $(NETDEV_SRC) $(LWIP_SIM) $(OSAL_NOMEM_OBJ) $(NETMEM_OBJ) \
	    $(ETH_NETIF_SRC) stubs/hal_eth_fake.c -o $@

# The same suite with the board figure board.yaml's `wifi_min_free_internal` gives the pre-flight
# (the CardPuter's 44144 B), so both sides of each threshold run.
test_drv_wifi_board: test_drv_wifi.c $(KSRC)/drivers/net/drv_wifi.c \
               $(KSRC)/drivers/net/wifi_netif.c $(KSRC)/drivers/net/wifi_netif.h \
               $(KSRC)/drivers/net/wifi_ap_netif.c $(KSRC)/drivers/net/wifi_ap_netif.h \
               $(OSAL_NOMEM_OBJ) $(KINC)/duneos/hal_wifi.h $(KINC)/duneos/hal_lwip.h \
               $(KINC)/duneos/wifi.h $(NETDEV_DEPS) tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -DDUNEOS_WIFI_MIN_FREE_INTERNAL=44144 -DDUNEOS_WIFI_MIN_LARGEST_BLOCK=12288 -Istubs -I$(KINC) \
	    -I$(KSRC)/drivers/net \
	    test_drv_wifi.c $(KSRC)/drivers/net/drv_wifi.c $(KSRC)/drivers/net/wifi_netif.c \
	    $(KSRC)/drivers/net/wifi_ap_netif.c $(KSRC)/drivers/net/wifi_ap_auth.c $(NETDEV_SRC) $(LWIP_SIM) $(OSAL_NOMEM_OBJ) $(NETMEM_OBJ) \
	    $(ETH_NETIF_SRC) stubs/hal_eth_fake.c -o $@

# WIFI-AP-01: the soft-AP state machine and its lwIP interface, from the shipped sources, against
# a fake lwIP, a fake hal_wifi, a fake DHCP seam and a fake pid.
test_wifi_ap: test_wifi_ap.c $(KSRC)/drivers/net/drv_wifi.c \
              $(KSRC)/drivers/net/wifi_netif.c $(KSRC)/drivers/net/wifi_netif.h \
              $(KSRC)/drivers/net/wifi_ap_netif.c $(KSRC)/drivers/net/wifi_ap_netif.h \
              $(OSAL_NOMEM_OBJ) $(KINC)/duneos/hal_wifi.h $(KINC)/duneos/hal_lwip.h \
              $(KINC)/duneos/wifi.h $(NETDEV_DEPS) tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -Istubs -I$(KINC) -I$(KSRC)/drivers/net \
	    test_wifi_ap.c $(KSRC)/drivers/net/drv_wifi.c $(KSRC)/drivers/net/wifi_netif.c \
	    $(KSRC)/drivers/net/wifi_ap_netif.c $(KSRC)/drivers/net/wifi_ap_auth.c $(NETDEV_SRC) $(KSRC)/drivers/net/netdev_ioctl.c \
	    $(LWIP_SIM) $(OSAL_NOMEM_OBJ) $(NETMEM_OBJ) -o $@

# WIFI-AP-01: the SDK HTTP server's parser and formatter (no socket call), and the passphrase file
# reader. httpd.c is compiled with HTTPD_PURE_ONLY, so the socket glue is not in this binary.
test_httpd: test_httpd.c $(ROOT)/sdk/net/httpd.c $(ROOT)/sdk/net/include/duneos/httpd.h tassert.h
	$(CC) $(CFLAGS) -DHTTPD_PURE_ONLY -I$(ROOT)/sdk/net/include test_httpd.c \
	    $(ROOT)/sdk/net/httpd.c -o $@

test_psk_file: test_psk_file.c $(ROOT)/sdk/net/psk_file.c $(ROOT)/sdk/net/include/duneos/psk_file.h \
               tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include test_psk_file.c $(ROOT)/sdk/net/psk_file.c -o $@

HOSTED_DIR := $(KSRC)/drivers/net/hosted
HOSTED_SAN := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
test_hosted_rpc: test_hosted_rpc.c hosted_vectors.h $(wildcard $(HOSTED_DIR)/*) tassert.h
	$(CC) $(CFLAGS) $(HOSTED_SAN) -I$(HOSTED_DIR) test_hosted_rpc.c $(HOSTED_DIR)/pb.c \
	    $(HOSTED_DIR)/hosted_frame.c $(HOSTED_DIR)/hosted_rpc.c -o $@

test_hosted_link: test_hosted_link.c c6_sim.h $(wildcard $(HOSTED_DIR)/*) tassert.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread $(HOSTED_SAN) -I$(HOSTED_DIR) test_hosted_link.c \
	    $(HOSTED_DIR)/hosted_link.c $(HOSTED_DIR)/hosted_frame.c -o $@

HOSTED_SIM := c6_sim.h c6_sim_wifi.h c6_sim_port.h stubs_hosted/board_config.h
HOSTED_SRC := $(wildcard $(HOSTED_DIR)/*.c)
HOSTED_FLAGS := $(CFLAGS) -D_GNU_SOURCE \
                -DHOSTED_BACKOFF_MS=100u -DHOSTED_BACKOFF_MAX_MS=400u -pthread $(HOSTED_SAN) \
                -Istubs_hosted -Istubs -I$(KINC) -I$(HOSTED_DIR) -I$(KSRC)/drivers/net
test_hosted: test_hosted.c $(HOSTED_SRC) $(wildcard $(HOSTED_DIR)/*.h) $(HOSTED_SIM) $(OSAL_SRC) $(OSAL_HDR) \
             $(KINC)/duneos/hal_wifi.h $(KINC)/duneos/hal_companion.h $(COMPANION_DIR)/companion_core.c tassert.h
	$(CC) $(HOSTED_FLAGS) test_hosted.c $(HOSTED_SRC) $(COMPANION_DIR)/companion_core.c $(OSAL_SRC) -o $@

test_wifi_hosted: test_wifi_hosted.c $(HOSTED_SRC) $(wildcard $(HOSTED_DIR)/*.h) $(HOSTED_SIM) \
                  $(KSRC)/drivers/net/drv_wifi.c $(KSRC)/drivers/net/wifi_netif.c \
                  $(KSRC)/drivers/net/wifi_netif.h $(KSRC)/drivers/net/wifi_ap_netif.c \
                  $(KSRC)/drivers/net/wifi_ap_netif.h $(OSAL_NOMEM_OBJ) $(KINC)/duneos/hal_wifi.h \
                  $(KINC)/duneos/hal_lwip.h $(KINC)/duneos/wifi.h $(NETDEV_DEPS) tassert.h
	$(CC) $(HOSTED_FLAGS) test_wifi_hosted.c $(HOSTED_SRC) $(COMPANION_DIR)/companion_core.c \
	    $(KSRC)/drivers/net/drv_wifi.c $(KSRC)/drivers/net/wifi_netif.c \
	    $(KSRC)/drivers/net/wifi_ap_netif.c $(KSRC)/drivers/net/wifi_ap_auth.c \
	    $(NETDEV_SRC) $(LWIP_SIM) $(OSAL_NOMEM_OBJ) $(NETMEM_OBJ) -o $@

test_hosted_sdio: test_hosted_sdio.c $(ROOT)/arch/xtensa_esp32s3/hal/hosted_sdio.c $(wildcard $(HOSTED_DIR)/*.h) \
                  $(wildcard stubs_sdmmc/*.h stubs_sdmmc/*/*.h) $(KINC)/duneos/vfs_errno.h $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread $(HOSTED_SAN) -Istubs_sdmmc -I$(KINC) -I$(KSRC)/drivers -I$(HOSTED_DIR) \
	    test_hosted_sdio.c $(ROOT)/arch/xtensa_esp32s3/hal/hosted_sdio.c $(OSAL_SRC) -o $@

# The controller's DMA addresses are 32 bits wide: the buffers must be below 4 GB.
test_hal_ll_sdmmc: test_hal_ll_sdmmc.c sdmmc_sim.h fake_sdmmc/hal/sdmmc_ll.h $(ROOT)/arch/riscv32/hal/ll_sdmmc_xfer.h \
                   $(KINC)/duneos/hal_sdmmc.h tassert.h
	$(CC) $(CFLAGS) $(HOSTED_SAN) -no-pie -fno-pie -DLL_SDMMC_HOST_TEST -Ifake_sdmmc -I. -I$(ROOT)/arch/riscv32/hal -I$(KINC) \
	    test_hal_ll_sdmmc.c -o $@

test_sd_native: test_sd_native.c sdmmc_sim_hal.h sdmmc_sim.h sd_native_sim.h fake_sdmmc/hal/sdmmc_ll.h \
                $(ROOT)/arch/riscv32/hal/ll_sdmmc_xfer.h $(SD_STORAGE)/sd_card.c $(SD_STORAGE)/sd_native.c \
                $(KINC)/duneos/hal_sdmmc.h $(KINC)/duneos/sd_card.h $(KINC)/duneos/sd_native.h tassert.h
	$(CC) $(CFLAGS) $(HOSTED_SAN) -no-pie -fno-pie -DLL_SDMMC_HOST_TEST -Ifake_sdmmc -I. -I$(ROOT)/arch/riscv32/hal -I$(KINC) \
	    test_sd_native.c $(SD_STORAGE)/sd_card.c $(SD_STORAGE)/sd_native.c -o $@

SDIO_SRC := $(KSRC)/drivers/net/hosted_sdmmc.c $(KSRC)/drivers/sdio_card.c $(HOSTED_DIR)/hosted_link.c $(HOSTED_DIR)/hosted_frame.c
test_hosted_sdmmc: test_hosted_sdmmc.c sdmmc_sim_hal.h sdmmc_sim.h c6_sdio_sim.h c6_sim.h fake_sdmmc/hal/sdmmc_ll.h \
                   $(ROOT)/arch/riscv32/hal/ll_sdmmc_xfer.h $(SDIO_SRC) $(wildcard $(HOSTED_DIR)/*.h) \
                   $(KINC)/duneos/hal_sdmmc.h $(KINC)/duneos/sdio_card.h stubs_sdmmc/board_config.h tassert.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread $(HOSTED_SAN) -no-pie -fno-pie -DLL_SDMMC_HOST_TEST -Ifake_sdmmc -Istubs_sdmmc -I. \
	    -I$(ROOT)/arch/riscv32/hal -I$(KINC) -I$(KSRC)/drivers -I$(HOSTED_DIR) test_hosted_sdmmc.c $(SDIO_SRC) -o $@

test_sdmmc_turn: test_sdmmc_turn.c $(ROOT)/arch/riscv32/hal/ll_sdmmc_turn.h $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread $(HOSTED_SAN) -I$(ROOT)/arch/riscv32/hal -I$(KINC) test_sdmmc_turn.c $(OSAL_SRC) -o $@

test_osal_sem: test_osal_sem.c $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) test_osal_sem.c $(OSAL_SRC) -o $@

test_osal_queue: test_osal_queue.c $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) test_osal_queue.c $(OSAL_SRC) -o $@

test_osal_mem: test_osal_mem.c $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) test_osal_mem.c $(OSAL_SRC) -o $@

test_osal_mutex: test_osal_mutex.c $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) test_osal_mutex.c $(OSAL_SRC) -o $@

# WIFI-BLOB-02: the calls a vendor blob's OS adapter needs (ADR 078, class C).
test_osal_evgrp: test_osal_evgrp.c $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) test_osal_evgrp.c $(OSAL_SRC) -o $@

test_osal_utimer: test_osal_utimer.c $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) test_osal_utimer.c $(OSAL_SRC) -o $@

test_osal_misc: test_osal_misc.c $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) test_osal_misc.c $(OSAL_SRC) -o $@

# The WiFi blob's OS adapter, its OSAL half (arch/xtensa_esp32s3/hal/wifi_blob_*.c), on the host backend.
WIFI_BLOB_DIR := $(ROOT)/arch/xtensa_esp32s3/hal
WIFI_BLOB_CC   = $(CC) $(CFLAGS) -pthread -DIRAM_ATTR= -I$(KINC) -I$(WIFI_BLOB_DIR)

test_wifi_blob_osi: test_wifi_blob_osi.c $(WIFI_BLOB_DIR)/wifi_blob_osal.c $(WIFI_BLOB_DIR)/wifi_blob.h $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(WIFI_BLOB_CC) test_wifi_blob_osi.c $(WIFI_BLOB_DIR)/wifi_blob_osal.c $(OSAL_SRC) \
	    -Wl,--wrap=osal_mem_alloc,--wrap=osal_mem_calloc,--wrap=osal_mem_free,--wrap=osal_queue_create,--wrap=osal_utimer_create,--wrap=osal_queue_send_from_isr -o $@

test_wifi_blob_events: test_wifi_blob_events.c $(WIFI_BLOB_DIR)/wifi_blob_events.c $(WIFI_BLOB_DIR)/wifi_blob.h $(WIFI_BLOB_DIR)/wifi_events.h $(KINC)/duneos/hal_wifi.h $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(WIFI_BLOB_CC) test_wifi_blob_events.c $(WIFI_BLOB_DIR)/wifi_blob_events.c $(OSAL_SRC) \
	    -Wl,--wrap=osal_task_create,--wrap=osal_queue_create -o $@

# OSAL-05A: the backend contract (ADR 050) as a suite that sees only duneos/osal.h, run on the
# host pthread backend, single-core (the runner asserts OSAL_NUM_CORES == 1 at compile time).
# The suite is also syntax-checked for two cores, so the two-core tests cannot rot unseen.
test_osal_conformance: test_osal_conformance.c osal_conformance_runner.c osal_conformance_suite.c \
                       osal_conformance.h $(OSAL_SRC) $(OSAL_HDR)
	$(CC) $(CFLAGS) -fsyntax-only -DOSAL_NUM_CORES=2 -I$(KINC) -I. osal_conformance_suite.c
	$(CC) $(CFLAGS) -pthread -I$(KINC) -I. test_osal_conformance.c osal_conformance_runner.c \
	    osal_conformance_suite.c $(OSAL_SRC) -o $@

test_osal_conformance_runner: test_osal_conformance_runner.c osal_conformance_runner.c \
                              osal_conformance.h $(OSAL_HDR)
	$(CC) $(CFLAGS) -I$(KINC) -I. test_osal_conformance_runner.c osal_conformance_runner.c -o $@

# OSAL-05B: the same suite, scheduler tests included, on the standard FreeRTOS backend
# (osal_freertos.c) over upstream FreeRTOS-Kernel's GCC/Posix port, one core. The kernel is
# the pinned submodule third_party/freertos-kernel, built here and in no target image;
# freertos_posix/ holds the port's config and its two osal backend headers, which shadow the
# ones of include/duneos/. A checkout without the submodule fails and names it.
FRT      := $(ROOT)/third_party/freertos-kernel
FRT_PORT := $(FRT)/portable/ThirdParty/GCC/Posix
FRT_SRCS := $(FRT)/tasks.c $(FRT)/queue.c $(FRT)/list.c $(FRT)/timers.c $(FRT)/event_groups.c \
            $(FRT)/portable/MemMang/heap_3.c $(FRT_PORT)/port.c $(FRT_PORT)/utils/wait_for_event.c
FRT_OBJS := $(foreach s,$(FRT_SRCS),frt_$(notdir $(basename $(s))).o)
FRT_INC  := -isystem $(FRT)/include -isystem $(FRT_PORT) -isystem $(FRT_PORT)/utils

$(FRT_SRCS):
	@echo "ERROR: $@ is missing: the third_party/freertos-kernel submodule is not checked out." >&2
	@echo "       Run: git submodule update --init third_party/freertos-kernel" >&2
	@exit 1

define FRT_OBJ_RULE
frt_$(notdir $(basename $(1))).o: $(1) freertos_posix/FreeRTOSConfig.h
	$$(CC) -std=gnu17 -O1 -g -w -pthread -Ifreertos_posix $$(FRT_INC) -c $(1) -o $$@
endef
$(foreach s,$(FRT_SRCS),$(eval $(call FRT_OBJ_RULE,$(s))))

test_osal_conformance_freertos: test_osal_conformance_freertos.c osal_conformance_runner.c \
        osal_conformance_suite.c osal_conformance.h $(KSRC)/osal_freertos.c $(OSAL_HDR) \
        freertos_posix/osal_port_posix.c freertos_posix/malloc_guard.c freertos_posix/FreeRTOSConfig.h \
        freertos_posix/duneos/osal_backend.h freertos_posix/duneos/osal_freertos_port.h $(FRT_OBJS)
	$(CC) $(CFLAGS) -pthread -Ifreertos_posix -I$(KINC) -I. $(FRT_INC) \
	    test_osal_conformance_freertos.c osal_conformance_runner.c osal_conformance_suite.c \
	    $(KSRC)/osal_freertos.c freertos_posix/osal_port_posix.c freertos_posix/malloc_guard.c $(FRT_OBJS) \
	    -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=free,--wrap=pthread_join -o $@

# The two-core tests of the suite, each run clean and with one OSAL call broken by a link-time
# wrapper: the clean run passes and the seeded run fails, or the test proves nothing on a target.
FAULT_WRAPS := -Wl,--wrap=osal_sem_give,--wrap=osal_mutex_lock,--wrap=osal_queue_send,--wrap=osal_evgrp_set,--wrap=osal_task_delete,--wrap=osal_utimer_stop,--wrap=osal_mutex_lock_timeout

test_osal_conformance_faults: test_osal_conformance_faults.c osal_conformance_runner.c \
        osal_conformance_suite.c osal_conformance.h $(OSAL_SRC) $(OSAL_HDR)
	$(CC) $(CFLAGS) -pthread -DFAULT_BACKEND_PTHREAD -I$(KINC) -I. test_osal_conformance_faults.c \
	    osal_conformance_runner.c osal_conformance_suite.c $(OSAL_SRC) \
	    $(FAULT_WRAPS),--wrap=osal_critical_enter,--wrap=osal_critical_exit -o $@

test_osal_conformance_faults_freertos: test_osal_conformance_faults.c osal_conformance_runner.c \
        osal_conformance_suite.c osal_conformance.h $(KSRC)/osal_freertos.c $(OSAL_HDR) \
        freertos_posix/osal_port_posix.c freertos_posix/malloc_guard.c freertos_posix/FreeRTOSConfig.h \
        freertos_posix/duneos/osal_backend.h freertos_posix/duneos/osal_freertos_port.h $(FRT_OBJS)
	$(CC) $(CFLAGS) -pthread -DFAULT_BACKEND_FREERTOS -Ifreertos_posix -I$(KINC) -I. $(FRT_INC) \
	    test_osal_conformance_faults.c osal_conformance_runner.c osal_conformance_suite.c \
	    $(KSRC)/osal_freertos.c freertos_posix/osal_port_posix.c freertos_posix/malloc_guard.c $(FRT_OBJS) \
	    -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=free,--wrap=pthread_join \
	    $(FAULT_WRAPS) -o $@

# SPEC-usb-01: the pure download-bit / USB-mode-flag logic, compiled from the
# SHIPPED kernel source. -Werror here keeps usb_boot_mode.c free of ESP-IDF,
# FreeRTOS and any register access, so only drv_usb.c holds target-only code.
USB_DIR := $(KSRC)/drivers/usb
test_usb_boot_mode: test_usb_boot_mode.c $(USB_DIR)/usb_boot_mode.c \
                    $(KINC)/duneos/usb_boot_mode.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_usb_boot_mode.c $(USB_DIR)/usb_boot_mode.c -o $@

# The descriptors, once per combination of classes the kernel can be built with.
USB_CASE_1 := -DCONFIG_DUNEOS_DRV_USB_CDC=1 -DCONFIG_DUNEOS_DRV_USB_MTP=1
USB_CASE_2 := -DCONFIG_DUNEOS_DRV_USB_MTP=1
USB_CASE_3 := -DCONFIG_DUNEOS_DRV_USB_CDC=1 -DCONFIG_DUNEOS_DRV_USB_MSC=1
USB_CASE_4 := -DCONFIG_DUNEOS_DRV_USB_MSC=1
USB_CASE_5 := -DCONFIG_DUNEOS_DRV_USB_CDC=1
test_usb_desc_%: test_usb_desc.c $(USB_DIR)/usb_desc.c $(USB_DIR)/usb_desc.h $(KINC)/duneos/mtp_identity.h tassert.h
	$(CC) $(CFLAGS) -DUSB_CASE=$* $(USB_CASE_$*) -I$(USB_DIR) -I$(KINC) test_usb_desc.c $(USB_DIR)/usb_desc.c -o $@

TUSB_PORT := $(USB_DIR)/tusb
test_tusb_osal: test_tusb_osal.c $(TUSB_PORT)/tusb_osal.c $(TUSB_PORT)/tusb_osal.h $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -DSTART_MS=300u -pthread -I$(TUSB_PORT) -I$(KINC) test_tusb_osal.c $(TUSB_PORT)/tusb_osal.c \
	    $(OSAL_SRC) -o $@

# The kernel's own tusb_config.h and OS layer. TinyUSB is compiled apart: its warnings are not ours.
TUSB := $(ROOT)/third_party/tinyusb/src
TUSB_INC := -Istubs/usb -I$(TUSB_PORT) -I$(TUSB) -DCONFIG_DUNEOS_DRV_USB_CDC=1 -DCONFIG_IDF_TARGET_ESP32S3=1
TUSB_OBJ := tusb_tusb.o tusb_tusb_fifo.o tusb_usbd.o tusb_usbd_control.o tusb_cdc_device.o
vpath %.c $(TUSB) $(TUSB)/common $(TUSB)/device $(TUSB)/class/cdc
tusb_%.o: %.c $(TUSB_PORT)/tusb_config.h $(TUSB_PORT)/tusb_os_custom.h $(TUSB_PORT)/tusb_osal.h
	$(CC) -std=gnu17 -O1 -g -w $(TUSB_INC) -c $< -o $@
test_usb_device: test_usb_device.c $(TUSB_OBJ) $(USB_DIR)/drv_usb_cdc.c $(USB_DIR)/drv_usb_cdc_sync.c \
                 $(USB_DIR)/drv_usb_cdc_priv.h $(USB_DIR)/cdc_tx.c $(USB_DIR)/usb_touch.c $(USB_DIR)/usb_desc.c \
                 $(TUSB_PORT)/tusb_osal.c $(KSRC)/drivers/termios_dev.c $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(filter-out -std=c17,$(CFLAGS)) -std=gnu17 -Wno-unused-parameter -pthread $(TUSB_INC) -I$(USB_DIR) -I$(KSRC)/drivers -I$(KINC) \
	    test_usb_device.c $(TUSB_OBJ) $(USB_DIR)/drv_usb_cdc.c $(USB_DIR)/drv_usb_cdc_sync.c $(USB_DIR)/cdc_tx.c \
	    $(USB_DIR)/usb_touch.c $(USB_DIR)/usb_desc.c $(TUSB_PORT)/tusb_osal.c $(KSRC)/drivers/termios_dev.c \
	    $(OSAL_SRC) -o $@

# RESET-01: the 1200/2400-baud touch trigger, from the SHIPPED source.
test_usb_touch: test_usb_touch.c $(USB_DIR)/usb_touch.c \
                $(KINC)/duneos/usb_touch.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_usb_touch.c $(USB_DIR)/usb_touch.c -o $@

# USB-04: one MSC sector transfer behind a bounded bus lock, from the SHIPPED
# source. -Werror here keeps msc_guard.c free of ESP-IDF, FreeRTOS and TinyUSB.
test_msc_guard: test_msc_guard.c $(USB_DIR)/msc_guard.c \
                $(KINC)/duneos/msc_guard.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_msc_guard.c $(USB_DIR)/msc_guard.c -o $@

# SD-BUSY-01: the MTP responder (handle table, datasets, VFS mapping) from the
# SHIPPED source against an in-memory filesystem. -Werror here keeps mtp.c free of
# ESP-IDF, FreeRTOS and TinyUSB; only drv_usb_mtp.c touches them.
test_mtp: test_mtp.c $(USB_DIR)/mtp.c $(USB_DIR)/mtp_index.c $(KINC)/duneos/mtp.h \
          $(KINC)/duneos/mtp_index.h $(KINC)/duneos/mtp_identity.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_mtp.c $(USB_DIR)/mtp.c $(USB_DIR)/mtp_index.c -o $@

# SETTINGS-05: the /dev/sdctl decision, the /sd handle ledger and the boot-sector
# label reader, from the SHIPPED source. -Werror here keeps sd_admin.c free of
# ESP-IDF and FreeRTOS.
test_sd_admin: test_sd_admin.c $(KSRC)/sd_admin.c $(KINC)/duneos/sd_admin.h \
               $(KINC)/duneos/sd_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_sd_admin.c $(KSRC)/sd_admin.c -o $@

# SD-WAKE-01: the recovery of a card cut in the middle of a block, against a fake card.
test_sd_wake: test_sd_wake.c $(KSRC)/sd_wake.c $(KINC)/duneos/sd_wake.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_sd_wake.c $(KSRC)/sd_wake.c -o $@

# A failed CMD25 is not acknowledged: ESP-IDF's replayed sequence over the shipped header.
test_sd_lostwrite: test_sd_lostwrite.c $(KINC)/duneos/sd_lostwrite.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_sd_lostwrite.c -o $@

# mount, umount and mkfs.vfat without the kernel or libdune, from the SHIPPED sources.
SDFS_BIN_DIR := $(ROOT)/apps/system/bin/mount
test_sd_cli: test_sd_cli.c $(SDFS_BIN_DIR)/sd_msg.c $(SDFS_BIN_DIR)/sd_msg.h \
             $(SDFS_BIN_DIR)/sdfs_cli.c $(SDFS_BIN_DIR)/sdfs_cli.h \
             $(KINC)/duneos/sd_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(SDFS_BIN_DIR) -I$(KINC) test_sd_cli.c $(SDFS_BIN_DIR)/sd_msg.c $(SDFS_BIN_DIR)/sdfs_cli.c -o $@

# The i2c-tools commands' pure half (arguments, messages, output) and `i2c_watch`'s arguments,
# from the SHIPPED sources.
I2CT_DIR := $(ROOT)/apps/system/bin/i2cget
I2CW_DIR := $(ROOT)/apps/system/bin/i2c_watch
GPIOT_DIR := $(ROOT)/apps/system/bin/gpioget
test_i2c_tools: test_i2c_tools.c $(I2CT_DIR)/i2ctools.c $(I2CT_DIR)/i2ctools.h tassert.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -I$(I2CT_DIR) -I$(KINC) test_i2c_tools.c $(I2CT_DIR)/i2ctools.c -o $@

test_i2c_cli: test_i2c_cli.c $(I2CW_DIR)/i2c_watch_cli.c $(I2CW_DIR)/i2c_watch_cli.h $(I2CT_DIR)/i2ctools.c tassert.h
	$(CC) $(CFLAGS) -I$(I2CW_DIR) -I$(I2CT_DIR) -I$(KINC) test_i2c_cli.c $(I2CW_DIR)/i2c_watch_cli.c $(I2CT_DIR)/i2ctools.c -o $@

test_gpio_tools: test_gpio_tools.c $(GPIOT_DIR)/gpiotools_impl.h $(GPIOT_DIR)/gpiotools.h tassert.h
	$(CC) $(CFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -I$(GPIOT_DIR) -I$(KINC) test_gpio_tools.c -o $@

# PROC-01: the `kill` bin's pure half (messages, exit status), from the SHIPPED
# source. -Werror here keeps kill_cli.c free of libdune and any fd.
KILL_BIN_DIR := $(ROOT)/apps/system/bin/kill
test_kill_cli: test_kill_cli.c $(KILL_BIN_DIR)/kill_cli.c $(KILL_BIN_DIR)/kill_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(KILL_BIN_DIR) test_kill_cli.c $(KILL_BIN_DIR)/kill_cli.c -o $@

# The `test_idle` board fixture's pure half (argument parsing, wait chunks), from the SHIPPED source.
IDLE_APP_DIR := $(ROOT)/apps/user/test_idle
test_idle_cli: test_idle_cli.c $(IDLE_APP_DIR)/idle_cli.c $(IDLE_APP_DIR)/idle_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(IDLE_APP_DIR) test_idle_cli.c $(IDLE_APP_DIR)/idle_cli.c -o $@

# ICONS-03: the SVG icon renderer prototype, compiled from tools/iconproto
# with the nanosvg rasterizer it is built on.
ICONPROTO := $(ROOT)/tools/iconproto
ICONLIB   := $(ICONPROTO)/icon_svg.c $(ICONPROTO)/icon_render.c $(ICONPROTO)/icon_raster.c
ICONDEPS  := $(ICONLIB) $(wildcard $(ICONPROTO)/*.h) \
             $(ROOT)/third_party/nanosvg/nanosvgrast.h $(ROOT)/third_party/nanosvg/nanosvg.h \
             tassert.h
ICONINC   := -I. -I$(ICONPROTO) -I$(ROOT)/third_party/nanosvg -Wdouble-promotion

test_icon_svg: $(ICONPROTO)/test_icon_svg.c $(ICONDEPS)
	$(CC) $(CFLAGS) $(ICONINC) $(ICONPROTO)/test_icon_svg.c $(ICONLIB) -o $@

test_icon_render: $(ICONPROTO)/test_icon_render.c $(ICONDEPS)
	$(CC) $(CFLAGS) $(ICONINC) $(ICONPROTO)/test_icon_render.c $(ICONLIB) -o $@

# ICONS-02: the iconcache bin's pure half (which images are missing, in what
# order), from the SHIPPED source over a fake filesystem. -Werror here keeps it
# free of libdune, appmeta and any fd.
ICONCACHE_DIR := $(ROOT)/apps/system/iconcache
test_iconcache_scan: test_iconcache_scan.c $(ICONCACHE_DIR)/iconcache_scan.c \
                     $(ICONCACHE_DIR)/iconcache_scan.h tassert.h
	$(CC) $(CFLAGS) -I$(ICONCACHE_DIR) test_iconcache_scan.c \
	    $(ICONCACHE_DIR)/iconcache_scan.c -o $@

# SPLASH-01: the procedural mark's centring/scaling geometry, compiled from the
# SHIPPED splash app with SPLASH_GEOM_TEST_ONLY so only the pure helper builds.
# -Werror here is what keeps splash_mark_geom() free of gfx, libdune and any fd.
SPLASH_DIR := $(ROOT)/apps/user/splash
test_splash_geom: test_splash_geom.c $(SPLASH_DIR)/splash.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/display/include test_splash_geom.c -o $@

# SETTINGS-04: the backlight driver's pure percent -> hardware mapping and the
# SDK helper's pref parser, both compiled from the shipped sources.
BACKLIGHT_DIR := $(ROOT)/kernel/duneos_kernel/src/drivers/backlight
test_backlight_level: test_backlight_level.c $(BACKLIGHT_DIR)/backlight_level.c \
                      $(BACKLIGHT_DIR)/backlight_level.h tassert.h
	$(CC) $(CFLAGS) -I$(BACKLIGHT_DIR) test_backlight_level.c \
	    $(BACKLIGHT_DIR)/backlight_level.c -o $@

# PORT-P4-03: the driver on a MIPI-DSI board, where the panel lights the screen before
# the PWM exists. Built from the shipped source with a board_config.h of its own.
test_backlight_dsi_order: test_backlight_dsi_order.c $(BACKLIGHT_DIR)/drv_backlight.c \
                          $(BACKLIGHT_DIR)/backlight_level.c $(OSAL_NOMEM_OBJ) tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -Istubs_backlight -I$(KINC) \
	    -I$(BACKLIGHT_DIR) -I$(KSRC)/vfs test_backlight_dsi_order.c $(BACKLIGHT_DIR)/drv_backlight.c \
	    $(BACKLIGHT_DIR)/backlight_level.c $(OSAL_NOMEM_OBJ) -o $@

test_backlight_pref: test_backlight_pref.c $(ROOT)/sdk/display/backlight.c \
                     $(ROOT)/sdk/display/include/duneos/backlight.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/display/include test_backlight_pref.c -o $@

# SHELL-SPAWN-01: the real ls/grep/wc sources as host processes (stdin is
# /dev/shellpipe's stand-in), joined by pipes the way the shell joins a streaming
# pipeline.
BINSRC := $(ROOT)/apps/system/bin
# Host gcc sees through the bins' fixed buffers and fortifies write() (the firmware build warns about neither).
BINFLAGS := -Wno-format-truncation -Wno-unused-result -I$(KINC) -I$(ROOT)/sdk/re/include \
            '-DDUNEOS_EXEC_ARGS_PATH=(getenv("T_ARGS"))' \
            '-DDUNEOS_SHELLPIPE_OPEN_PATH="/dev/stdin"' -Dapp_main=bin_main
bin_ls: bin_host_main.c $(BINSRC)/ls/ls.c $(BINSRC)/ls/ls_fmt.c $(BINSRC)/ls/ls_fmt.h $(KINC)/duneos/bin_args.h
	$(CC) $(CFLAGS) $(BINFLAGS) -I$(BINSRC)/ls bin_host_main.c $(BINSRC)/ls/ls.c $(BINSRC)/ls/ls_fmt.c -o $@
bin_wc: bin_host_main.c $(BINSRC)/wc/wc.c $(KINC)/duneos/bin_args.h
	$(CC) $(CFLAGS) $(BINFLAGS) bin_host_main.c $(BINSRC)/wc/wc.c -o $@
bin_grep: bin_host_main.c $(BINSRC)/grep/grep.c $(ROOT)/sdk/re/re.c $(KINC)/duneos/bin_args.h
	$(CC) $(CFLAGS) $(BINFLAGS) bin_host_main.c $(BINSRC)/grep/grep.c $(ROOT)/sdk/re/re.c -o $@
test_bin_pipeline: test_bin_pipeline.c bin_ls bin_wc bin_grep \
                   $(ROOT)/apps/system/shell_core/shell_wait.h $(KINC)/duneos/bin_args.h tassert.h
	$(CC) $(CFLAGS) -Wno-format-truncation -I$(KINC) -I$(ROOT)/apps/system/shell_core \
	    '-DDUNEOS_EXEC_ARGS_PATH=(getenv("T_ARGS"))' '-DDUNEOS_SHELLPIPE_OPEN_PATH=(getenv("T_PIPE"))' \
	    test_bin_pipeline.c -o $@

# SHELL-ARGS-01: the checked exec-args writer, from the shipped header.
test_shell_exec_args: test_shell_exec_args.c \
                      $(ROOT)/apps/system/shell_core/shell_exec_args.h \
                      $(ROOT)/apps/system/shell_core/shell_wait.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/shell_core test_shell_exec_args.c -o $@

# SHELL-ARGS-01: the SHIPPED vfs_tmp.c with a simulated free heap and mutex.
test_tmpfs_control: test_tmpfs_control.c $(KSRC)/vfs_tmp.c $(KINC)/duneos/tmpfs_store.h \
                    stubs/dirent.h stubs/duneos/vfs.h stubs/hal_heap_map_none.c tassert.h
	$(CC) $(CFLAGS) -Istubs -I$(KINC) -DCONFIG_DUNEOS_TMPFS_RESERVE_KB=32 \
	    test_tmpfs_control.c stubs/hal_heap_map_none.c -o $@

# `service` against a supervisor stub, with init.yaml where the test puts it.
bin_service: bin_host_main.c $(BINSRC)/service/service.c stubs/supervisor_stub.c $(KINC)/duneos/bin_args.h
	$(CC) $(CFLAGS) $(BINFLAGS) -I$(KINC) '-DSERVICE_INIT_FLASH=(getenv("T_INIT"))' \
	    '-DSERVICE_INIT_SD=(getenv("T_INIT_SD"))' \
	    bin_host_main.c $(BINSRC)/service/service.c stubs/supervisor_stub.c -o $@
test_bin_noargs: test_bin_noargs.c bin_service tassert.h
	$(CC) $(CFLAGS) test_bin_noargs.c -o $@

# SD-ESP32-01: cp and touch with a close() that fails with EIO (--wrap=close).
bin_cp_eio: bin_host_main.c $(BINSRC)/cp/cp.c stubs/close_eio.c $(KINC)/duneos/bin_args.h
	$(CC) $(CFLAGS) $(BINFLAGS) -Wl,--wrap=close bin_host_main.c $(BINSRC)/cp/cp.c stubs/close_eio.c -o $@
bin_touch_eio: bin_host_main.c $(BINSRC)/touch/touch.c stubs/close_eio.c $(KINC)/duneos/bin_args.h
	$(CC) $(CFLAGS) $(BINFLAGS) -Wl,--wrap=close bin_host_main.c $(BINSRC)/touch/touch.c stubs/close_eio.c -o $@
test_bin_close: test_bin_close.c bin_cp_eio bin_touch_eio tassert.h
	$(CC) $(CFLAGS) test_bin_close.c -o $@

# LINUX-01: exit statuses and stderr diagnostics of the real bins, run as host processes.
BIN_EXIT_NEW := cat mkdir mv rm head tail find du df cp sed touch sha256sum
BINX_find     := $(ROOT)/sdk/re/glob.c
BINX_sha256sum := $(ROOT)/lib/sha256/sha256.c
BINX_sed      := $(ROOT)/sdk/re/re.c
BINX_du       := $(ROOT)/apps/system/bin/du/du_walk.c
BINX_df       := $(ROOT)/apps/system/bin/df/df_fmt.c
BINX_tail     := $(ROOT)/apps/system/bin/tail/tail_cli.c
define BIN_RULE
bin_$(1): bin_host_main.c $(BINSRC)/$(1)/$(1).c $(BINX_$(1)) $(KINC)/duneos/bin_args.h
	$$(CC) $$(CFLAGS) $$(BINFLAGS) -I$(ROOT)/lib/sha256/include -I$(BINSRC)/$(1) bin_host_main.c $(BINSRC)/$(1)/$(1).c $(BINX_$(1)) -o $$@
endef
$(foreach b,$(BIN_EXIT_NEW),$(eval $(call BIN_RULE,$(b))))
BIN_EXIT_ALL := ls wc grep service $(BIN_EXIT_NEW)
TESTS += test_bin_exit_codes
all: test_bin_exit_codes
test_bin_exit_codes: test_bin_exit_codes.c $(addprefix bin_,$(BIN_EXIT_ALL)) tassert.h
	$(CC) $(CFLAGS) test_bin_exit_codes.c -o $@

# GFX-AUTO-01: the shipped gfx.c is #included by the test, with its kernel-facing
# calls and libdisp replaced by recording stubs.
test_gfx_band: test_gfx_band.c $(ROOT)/sdk/display/gfx.c \
               $(ROOT)/sdk/display/include/duneos/gfx.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/display/include -I$(ROOT)/kernel/duneos_kernel/include \
	    test_gfx_band.c -o $@

# UI-ALPHA-01: the blend maths and the primitives of sdk/display/gfx_alpha.c, on a
# buffer and on a stream context, from the SHIPPED sources.
test_gfx_alpha: test_gfx_alpha.c $(ROOT)/sdk/display/gfx.c $(ROOT)/sdk/display/gfx_alpha.c \
                $(ROOT)/sdk/display/gfx_priv.h $(ROOT)/sdk/display/include/duneos/gfx.h \
                $(ROOT)/sdk/display/include/duneos/gfx_blend.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/display/include -I$(ROOT)/sdk/ui/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_gfx_alpha.c -o $@

# PORT-P4-03: libgfx on an 800 x 480 /dev/fb0, with AddressSanitizer so a per-row stack
# buffer written past its end aborts the run.
test_gfx_wide: test_gfx_wide.c $(ROOT)/sdk/display/gfx.c $(ROOT)/sdk/display/gfx_alpha.c \
               $(ROOT)/sdk/display/gfx_priv.h $(ROOT)/sdk/display/include/duneos/gfx.h tassert.h
	$(CC) $(CFLAGS) -fsanitize=address -fno-omit-frame-pointer \
	    -I$(ROOT)/sdk/display/include -I$(ROOT)/sdk/ui/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_gfx_wide.c -o $@

# SDK-SLIM-02: every byte through gfx_text and gfx_text_over against a copy of the
# 8x8 table, from the SHIPPED gfx.c and gfx_alpha.c.
test_gfx_font_pin: test_gfx_font_pin.c $(ROOT)/sdk/display/gfx.c $(ROOT)/sdk/display/gfx_alpha.c \
                   $(ROOT)/sdk/display/gfx_priv.h $(ROOT)/sdk/display/include/duneos/gfx.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/display/include -I$(ROOT)/sdk/ui/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_gfx_font_pin.c -o $@

# UI-ALPHA-01: .dr format 0 and 1 through the SHIPPED sdk/image/libimage.c.
test_image_dr: test_image_dr.c $(ROOT)/sdk/image/libimage.c \
               $(ROOT)/sdk/image/include/duneos/image.h \
               $(ROOT)/sdk/display/include/duneos/gfx_blend.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/image/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_image_dr.c -o $@

# ICONS-PACK-01: the icon pack reader, from the SHIPPED libicon_pack.c,
# libicon_pack_blit.c and libimage.c over packs the test builds on disk.
test_icon_pack: test_icon_pack.c $(ROOT)/sdk/image/libicon_pack.c \
                $(ROOT)/sdk/image/libicon_pack_blit.c $(ROOT)/sdk/image/libimage.c \
                $(ROOT)/sdk/image/include/duneos/icon_pack.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/image/include -I$(ROOT)/sdk/display/include \
	    -I$(ROOT)/kernel/duneos_kernel/include test_icon_pack.c \
	    $(ROOT)/sdk/image/libicon_pack.c $(ROOT)/sdk/image/libicon_pack_blit.c \
	    $(ROOT)/sdk/image/libimage.c -o $@

# SHOTS-01: the capture format helpers, and libdisp's mirror to /dev/shot0, from
# the SHIPPED sources.
test_shot: test_shot.c $(ROOT)/kernel/duneos_kernel/include/duneos/shot_format.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/kernel/duneos_kernel/include test_shot.c -o $@

test_libdisp: test_libdisp.c $(ROOT)/sdk/display/libdisp.c \
              $(ROOT)/sdk/display/include/duneos/disp.h \
              $(ROOT)/kernel/duneos_kernel/include/duneos/shot_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/display/include -I$(ROOT)/kernel/duneos_kernel/include \
	    test_libdisp.c -o $@

# poll() over select(): the pure pollfd <-> fd_set translation and the vfs.h
# error mapping, compiled from the shipped kernel sources (no ESP-IDF: the device
# entry point sits behind ESP_PLATFORM).
test_poll_shim: test_poll_shim.c $(KSRC)/vfs_poll.c $(KINC)/duneos/vfs_poll.h \
                $(KINC)/duneos/poll.h $(KINC)/duneos/vfs_errno.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_poll_shim.c $(KSRC)/vfs_poll.c -o $@

# VFS-NATIVE-01 S0: the native VFS core, compiled from the shipped sources.
# test_vfs_wait counts the allocator through --wrap (GNU ld) to prove a wait
# allocates nothing.
VFS_DIR := $(KSRC)/vfs
VFS_HDR := $(KINC)/duneos/vfs_backend.h $(KINC)/duneos/vfs_mount.h \
           $(KINC)/duneos/vfs_fdtable.h $(KINC)/duneos/vfs_wait.h \
           $(KINC)/duneos/vfs_dispatch.h

test_vfs_mount: test_vfs_mount.c $(VFS_DIR)/vfs_mount.c $(VFS_HDR) tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_vfs_mount.c $(VFS_DIR)/vfs_mount.c -o $@

test_vfs_fdtable: test_vfs_fdtable.c $(VFS_DIR)/vfs_fdtable.c $(OSAL_SRC) $(OSAL_HDR) $(VFS_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) test_vfs_fdtable.c $(VFS_DIR)/vfs_fdtable.c $(OSAL_SRC) -o $@

test_vfs_wait: test_vfs_wait.c $(VFS_DIR)/vfs_wait.c $(OSAL_SRC) $(OSAL_HDR) $(VFS_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc \
	    test_vfs_wait.c $(VFS_DIR)/vfs_wait.c $(OSAL_SRC) -o $@

# PHASE-28.5: the console names the core VFS hands to the SDK's passthrough.
test_vfs_console: test_vfs_console.c $(VFS_DIR)/vfs_console.c $(VFS_DIR)/vfs_mount.c \
                  $(KINC)/duneos/vfs_console.h $(VFS_HDR) tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_vfs_console.c $(VFS_DIR)/vfs_console.c \
	    $(VFS_DIR)/vfs_mount.c -o $@

# PHASE-28.5: the SDK-neutral boot core, compiled unmodified without ESP_PLATFORM
# against a fake platform. The stubs name what the real headers pull in from the SDK
# (esp_err_t, the SD driver's types); --wrap keeps the stack-mark file in the test's
# own directory.
BOOT_DIR := $(ROOT)/kernel/duneos_boot
test_boot_core: test_boot_core.c $(BOOT_DIR)/duneos_boot.c $(BOOT_DIR)/include/duneos/boot.h \
                $(KINC)/duneos/platform.h $(KINC)/duneos/hal_sleep.h stubs_boot/esp_err.h stubs_boot/board_config.h \
                stubs_boot/duneos/vfs.h stubs/hal_heap_map_none.c tassert.h
	$(CC) $(CFLAGS) -DCONFIG_DUNEOS_LIVENESS_TEST_HOOK -Istubs_boot -I$(KINC) \
	    $(LOADER_INC) -I$(BOOT_DIR)/include -Wl,--wrap=mkdir,--wrap=open \
	    test_boot_core.c $(BOOT_DIR)/duneos_boot.c stubs/hal_heap_map_none.c -o $@

# The same boot core on a board that holds a pin low (the M5Stack Core's speaker amplifier).
test_boot_core_hold_low: test_boot_core.c $(BOOT_DIR)/duneos_boot.c $(BOOT_DIR)/include/duneos/boot.h \
                $(KINC)/duneos/platform.h stubs_boot/esp_err.h stubs_boot_hold/board_config.h \
                stubs_boot/duneos/vfs.h stubs/hal_heap_map_none.c tassert.h
	$(CC) $(CFLAGS) -DCONFIG_DUNEOS_LIVENESS_TEST_HOOK -Istubs_boot_hold -Istubs_boot -I$(KINC) \
	    $(LOADER_INC) -I$(BOOT_DIR)/include -Wl,--wrap=mkdir,--wrap=open \
	    test_boot_core.c $(BOOT_DIR)/duneos_boot.c stubs/hal_heap_map_none.c -o $@

# The IP5306 battery backend, from the shipped source, against a fake SMBus.
test_ip5306: test_ip5306.c $(ROOT)/sdk/sensor/libip5306.c $(ROOT)/sdk/sensor/include/duneos/battery.h \
             stubs_ip5306/_board.h $(ROOT)/apps/system/battery_daemon/sample_period.h tassert.h
	$(CC) $(CFLAGS) -Istubs_ip5306 -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/i2c/include -I$(KINC) \
	    test_ip5306.c $(ROOT)/sdk/sensor/libip5306.c -o $@

# The AXP202 driver behind /dev/i2c-0, and its battery backend, from the shipped sources.
test_axp202: test_axp202.c $(KSRC)/drivers/power/drv_axp202.c $(wildcard $(KSRC)/drivers/power/*axp202*) \
             $(KSRC)/drivers/drv_i2c.c stubs_axp202/board_config.h tassert.h
	$(CC) $(CFLAGS) -include stubs_axp202/board_config.h -Istubs_axp202 -I$(KINC) -I$(KSRC)/drivers \
	    test_axp202.c -o $@

test_axp202_battery: test_axp202_battery.c $(ROOT)/sdk/sensor/libaxp202.c \
                     $(ROOT)/sdk/sensor/include/duneos/battery.h stubs_ip5306/_board.h tassert.h
	$(CC) $(CFLAGS) -Istubs_ip5306 -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/i2c/include -I$(KINC) \
	    test_axp202_battery.c $(ROOT)/sdk/sensor/libaxp202.c -o $@

test_btn_click: test_btn_click.c $(KSRC)/drivers/input/btn_click.c $(KSRC)/drivers/input/btn_click.h tassert.h
	$(CC) $(CFLAGS) -I$(KSRC)/drivers test_btn_click.c $(KSRC)/drivers/input/btn_click.c -o $@

TOUCH_SHARED := $(KSRC)/drivers/input/touch_point.c $(KSRC)/drivers/input/touch_bus.c
test_touch_ft6236 test_touch_cst3530: test_touch_%: test_touch_%.c $(KSRC)/drivers/input/touch_%.c $(TOUCH_SHARED) \
                   $(KSRC)/drivers/input/input_work.h $(KSRC)/drivers/input/touch_bus.h stubs_touch/board_config.h tassert.h
	$(CC) $(CFLAGS) -Istubs_touch -I$(KINC) -I$(KSRC)/drivers $< $(TOUCH_SHARED) -o $@

test_touch: test_touch.c $(KSRC)/drivers/input/touch_point.c $(KSRC)/drivers/input/touch_point.h \
            $(ROOT)/sdk/input/libinput.c $(ROOT)/sdk/input/include/duneos/input.h \
            $(ROOT)/sdk/ui/ui_vkbd.c $(KINC)/duneos/input_ioctl.h tassert.h
	$(CC) $(CFLAGS) -DDUNEOS_HAVE_TOUCH=1 -I$(KINC) -I$(KSRC)/drivers/input -I$(ROOT)/sdk/input/include \
	    -I$(ROOT)/sdk/ui/include test_touch.c $(KSRC)/drivers/input/touch_point.c \
	    $(ROOT)/sdk/input/libinput.c $(ROOT)/sdk/ui/ui_vkbd.c -o $@

# The `after:` ordering of duneos_init_run, from the shipped init.c, against a fake supervisor.
test_init_after: test_init_after.c $(KSRC)/init.c stubs_init/strlcpy_compat.h $(KINC)/duneos/init.h stubs_boot/board_config.h \
                 tassert.h
	$(CC) $(CFLAGS) -include stubs_init/strlcpy_compat.h -Istubs_boot -I$(KINC) test_init_after.c $(KSRC)/init.c $(KSRC)/power/pm_suspend.c -o $@

# The radar main loop's minimum wait, from the shipped radar_pace.h.
test_radar_pace: test_radar_pace.c $(ROOT)/apps/user/radar/radar_pace.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/user/radar test_radar_pace.c -o $@

# The radar control line, from the shipped radar_hint.h.
test_radar_hint: test_radar_hint.c $(ROOT)/apps/user/radar/radar_hint.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/user/radar test_radar_hint.c -o $@

# VFS-NATIVE-01 S1: the dispatch over the S0 mount and fd tables, fake backends.
test_vfs_dispatch: test_vfs_dispatch.c $(VFS_DIR)/vfs_dispatch.c $(VFS_DIR)/vfs_mount.c \
                   $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c $(OSAL_SRC) $(OSAL_HDR) $(VFS_HDR) tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) test_vfs_dispatch.c $(VFS_DIR)/vfs_dispatch.c \
	    $(VFS_DIR)/vfs_mount.c $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c $(OSAL_SRC) -o $@

# The registry for test_vfs_socket, which fakes duneos_net_stack_up itself to test a socket opened
# before the stack is up: the registry's own is renamed in this object only.
NETDEV_SOCK_OBJ := netdev_for_socket.o
$(NETDEV_SOCK_OBJ): $(NETDEV_DEPS)
	$(CC) $(CFLAGS) -Istubs -I$(KINC) -Dduneos_net_stack_up=netdev_registry_stack_up -c $(NETDEV_SRC) -o $@

# NET-CORE-02a: the network layer, eth_netif.c and drv_eth.c with CONFIG_DUNEOS_DRV_ETH and without
# CONFIG_DUNEOS_DRV_WIFI: no WiFi source is linked, so a reference to one is an undefined symbol.
NET_ONLY_SRC := $(NETDEV_SRC) $(KSRC)/drivers/net/netdev_ioctl.c $(KSRC)/drivers/net/netdev_perm.c \
                $(KSRC)/fs_perm.c $(VFS_DIR)/vfs_socket.c $(VFS_DIR)/vfs_dispatch.c $(VFS_DIR)/vfs_mount.c \
                $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c $(ETH_NETIF_SRC) $(KSRC)/drivers/net/drv_eth.c
TESTS += test_net_ethonly
test_net_ethonly: test_net_ethonly.c $(NET_ONLY_SRC) $(KSRC)/drivers/net/eth_netif.h $(HAL_ETH_FAKE) \
                  $(NETDEV_DEPS) $(OSAL_SRC) $(OSAL_HDR) $(VFS_HDR) $(KINC)/duneos/vfs_socket.h \
                  stubs/lwip/sockets.h stubs/lwip/api.h tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) -I$(KSRC)/drivers/net -DCONFIG_DUNEOS_DRV_ETH=1 \
	    -DCONFIG_DUNEOS_DRV_COMPANION=1 test_net_ethonly.c $(NET_ONLY_SRC) stubs/hal_eth_fake.c \
	    $(LWIP_SIM) $(OSAL_SRC) $(NETMEM_OBJ) -o $@
all: test_net_ethonly

# VFS-NATIVE-01 S3: the SHIPPED vfs_socket.c on the real dispatch, tables and wait
# queues, over a fake lwIP (stubs/lwip); the allocator is counted through --wrap.
test_vfs_socket: test_vfs_socket.c $(VFS_DIR)/vfs_socket.c $(VFS_DIR)/vfs_dispatch.c \
                 $(VFS_DIR)/vfs_mount.c $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c \
                 $(OSAL_SRC) $(OSAL_HDR) $(VFS_HDR) $(KINC)/duneos/vfs_socket.h \
                 stubs/lwip/sockets.h stubs/lwip/api.h stubs/lwip/netdb.h stubs/lwip/priv/sockets_priv.h \
                 $(KINC)/duneos/net_stack.h $(KINC)/duneos/supervisor_policy.h $(NETDEV_DEPS) \
                 $(KSRC)/drivers/net/netdev_ioctl.c $(NETDEV_SOCK_OBJ) tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=osal_sem_give,--wrap=osal_sem_destroy \
	    test_vfs_socket.c $(VFS_DIR)/vfs_socket.c $(VFS_DIR)/vfs_dispatch.c \
	    $(VFS_DIR)/vfs_mount.c $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c \
	    $(NETDEV_SOCK_OBJ) $(KSRC)/drivers/net/netdev_ioctl.c $(LWIP_SIM) $(OSAL_SRC) $(NETMEM_OBJ) -o $@

# STOP-FORCE-01: the same suite under AddressSanitizer: an answer that reaches a freed stack,
# a freed semaphore or a freed request is a report, and a request that is never freed is a leak.
test_vfs_socket_asan: test_vfs_socket.c $(VFS_DIR)/vfs_socket.c $(VFS_DIR)/vfs_dispatch.c \
                 $(VFS_DIR)/vfs_mount.c $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c \
                 $(OSAL_SRC) $(OSAL_HDR) $(VFS_HDR) $(KINC)/duneos/vfs_socket.h \
                 stubs/lwip/sockets.h stubs/lwip/api.h stubs/lwip/netdb.h stubs/lwip/priv/sockets_priv.h \
                 $(KINC)/duneos/net_stack.h $(KINC)/duneos/supervisor_policy.h $(NETDEV_DEPS) \
                 $(KSRC)/drivers/net/netdev_ioctl.c $(NETDEV_SOCK_OBJ) tassert.h
	$(CC) $(CFLAGS) -fsanitize=address -fno-omit-frame-pointer -pthread -Istubs -I$(KINC) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=osal_sem_give,--wrap=osal_sem_destroy \
	    test_vfs_socket.c $(VFS_DIR)/vfs_socket.c $(VFS_DIR)/vfs_dispatch.c \
	    $(VFS_DIR)/vfs_mount.c $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c \
	    $(NETDEV_SOCK_OBJ) $(KSRC)/drivers/net/netdev_ioctl.c $(LWIP_SIM) $(OSAL_SRC) $(NETMEM_OBJ) -o $@

# VFS-NATIVE-01 S2: the SHIPPED vfs_dev.c, #included, mounted on the real dispatch
# (mount, fd and wait tables) with fake drivers: the open/read/write path, select
# and poll waits, task and ISR notify, stop-wake, reaping, and the allocator
# counted through --wrap to prove a wait allocates nothing.
test_vfs_devfs: test_vfs_devfs.c $(KSRC)/vfs_dev.c $(VFS_DIR)/vfs_dispatch.c $(VFS_DIR)/vfs_mount.c \
                $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c $(OSAL_SRC) $(OSAL_HDR) $(VFS_HDR) \
                stubs/dirent.h stubs/duneos/vfs.h $(KINC)/duneos/dev_driver.h tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc \
	    test_vfs_devfs.c $(VFS_DIR)/vfs_dispatch.c $(VFS_DIR)/vfs_mount.c \
	    $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c $(OSAL_SRC) -o $@

# Build and run one suite: make run-test_control
run-%: %
	./$*

# BALA-01
test_control: test_control.c $(ROOT)/sdk/control/control.c $(ROOT)/sdk/control/include/duneos/control.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/control/include test_control.c $(ROOT)/sdk/control/control.c -lm -o $@

# The IMU generic half and the MPU backend, from the shipped sources, against a fake SMBus.
test_imu_mpu: test_imu_mpu.c $(ROOT)/sdk/sensor/imu.c $(ROOT)/sdk/sensor/libmpu9250.c \
              $(ROOT)/sdk/sensor/include/duneos/imu.h stubs_imu/_board.h tassert.h
	$(CC) $(CFLAGS) -Istubs_imu -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/i2c/include -I$(KINC) \
	    test_imu_mpu.c $(ROOT)/sdk/sensor/imu.c $(ROOT)/sdk/sensor/libmpu9250.c -lm -o $@

include bala.mk
include sched/*.mk

# Expanded a second time, once the whole file is read: a suite added to TESTS further down is built too,
# instead of running from a stale binary on a PC and being "not found" in a fresh checkout.
.SECONDEXPANSION:
test: all $$(TESTS)
	@rc=0; \
	for t in $(TESTS); do \
		if [ "$$t" = test_osal_conformance_freertos ] || [ "$$t" = test_osal_conformance_faults_freertos ]; then \
			timeout 300 ./$$t; st=$$?; \
			[ $$st -eq 0 ] || rc=1; \
			[ $$st -ne 124 ] || echo "$$t: hung, killed after 300 s"; \
		else ./$$t || rc=1; fi; \
	done; \
	for t in $(PSX_BINS); do \
		PSX_ROOT=$(CURDIR)/posix_suite/scratch ./$$t || rc=1; \
	done; \
	exit $$rc

# The fuzz targets are deliberately NOT reachable from `all` or `test`: the
# unit suite must stay runnable on a machine with no clang.
fuzz: fuzz_elf_validate

fuzz_elf_validate: fuzz_elf_validate.c $(ELF_SRC) $(ELF_HDR)
	@command -v $(FUZZ_CC) >/dev/null 2>&1 || { \
		echo "ERROR: '$(FUZZ_CC)' not found — the fuzz target needs a libFuzzer-capable compiler."; \
		echo "       Install clang (Debian/Ubuntu: apt install clang; Arch: pacman -S clang),"; \
		echo "       or point FUZZ_CC at one: make -C tests/host fuzz FUZZ_CC=clang-18"; \
		exit 1; }
	@echo 'int LLVMFuzzerTestOneInput(const unsigned char *d, unsigned long n){(void)d;(void)n;return 0;}' > .fuzzprobe.c
	@$(FUZZ_CC) -fsanitize=fuzzer .fuzzprobe.c -o .fuzzprobe 2>/dev/null || { \
		rm -f .fuzzprobe.c .fuzzprobe; \
		echo "ERROR: $(FUZZ_CC) does not support -fsanitize=fuzzer."; \
		echo "       Install the compiler-rt fuzzer runtime (Debian/Ubuntu: apt install libclang-rt-dev),"; \
		echo "       or point FUZZ_CC at a clang that ships it."; \
		exit 1; }
	@rm -f .fuzzprobe.c .fuzzprobe
	$(FUZZ_CC) $(FUZZ_CFLAGS) $(ELF_INC) fuzz_elf_validate.c $(ELF_SRC) -o $@

# Time-bounded run seeded with the malformed-ELF corpus. A crash writes a
# reproducer under $(FUZZ_ARTIFACTS)/ and returns non-zero.
fuzz-run: fuzz_elf_validate test_elf_validate
	./test_elf_validate --dump-corpus $(FUZZ_CORPUS)
	mkdir -p $(FUZZ_ARTIFACTS)
	./fuzz_elf_validate -max_total_time=$(FUZZ_SECONDS) -timeout=25 \
		-artifact_prefix=$(FUZZ_ARTIFACTS)/ $(FUZZ_CORPUS)

clean:
	rm -rf posix_suite/scratch gpio_stage usj_stage $(UARTLL_BUILD)
	rm -f frt_*.o tusb_*.o fatfs_*.o $(PSX_BINS) irdb_corpus test_share_path.o lfs_core.o lfs_util.o osal_pthread_nomem.o netdev_for_socket.o netmem_host.o test_netmem.out test_netmem_silent.out test_lwipstats_file.out bin_ls bin_wc bin_grep bin_stop bin_start bin_restart $(addprefix bin_,$(BIN_EXIT_NEW)) $(TESTS) $(HOSTUNITS) known_yaml_test_*.tmp fuzz_elf_validate \
	      elf_scan_*/* appmeta_*/* \
	      .fuzzprobe .fuzzprobe.c fuzz_ran.marker
	rm -rf $(FUZZ_CORPUS) $(FUZZ_ARTIFACTS) elf_scan_* appmeta_*

# One suite: make run-test_netdev builds it and runs it.
run-%: %
	./$*

.PHONY: all test clean fuzz fuzz-run irdb-corpus

# VFS-NATIVE-01 S4: the native LittleFS backend on the third_party/littlefs core, mounted
# over real images through a file-backed HAL. The core is built as the kernel builds it
# (no logging), under its own flags: third-party code is not held to -Wextra here.
LFS_DIR := $(ROOT)/third_party/littlefs
LFS_FLAGS := -std=c17 -O1 -g -Wall -DLFS_NO_DEBUG -DLFS_NO_WARN -DLFS_NO_ERROR

lfs_core.o: $(VFS_DIR)/lfs_stat_attr.c $(VFS_DIR)/lfs_stat_attr.h $(LFS_DIR)/lfs.c $(LFS_DIR)/lfs.h
	$(CC) $(LFS_FLAGS) -I$(LFS_DIR) -c $(VFS_DIR)/lfs_stat_attr.c -o $@

lfs_util.o: $(LFS_DIR)/lfs_util.c $(LFS_DIR)/lfs_util.h
	$(CC) $(LFS_FLAGS) -I$(LFS_DIR) -c $(LFS_DIR)/lfs_util.c -o $@

test_vfs_lfs: test_vfs_lfs.c $(VFS_DIR)/vfs_lfs.c lfs_core.o lfs_util.o $(OSAL_SRC) $(OSAL_HDR) \
              $(KINC)/duneos/vfs_lfs.h $(KINC)/duneos/hal_flash.h tassert.h \
              fixtures/sysbin_flashimg.lfsimg fixtures/data_esp_littlefs.lfsimg
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -I$(KINC) -I$(LFS_DIR) test_vfs_lfs.c \
	    $(VFS_DIR)/vfs_lfs.c lfs_core.o lfs_util.o $(OSAL_SRC) -o $@

# The flash driver on a simulated chip, then LittleFS on it with the power cut at every write.
TESTS += test_nor_chip test_hal_flash test_hal_flash_esp32 test_hal_flash_esp32_none test_hal_cache
NOR_DIR := $(ROOT)/lib/norflash
NOR_HDR := $(NOR_DIR)/include/duneos/nor_chip.h $(NOR_DIR)/include/duneos/nor_table.h nor_sim.h tassert.h

test_nor_chip: test_nor_chip.c $(NOR_DIR)/nor_table.c $(NOR_HDR)
	$(CC) $(CFLAGS) -I$(NOR_DIR)/include -I. test_nor_chip.c $(NOR_DIR)/nor_table.c -o $@

test_hal_flash: test_hal_flash.c $(ROOT)/arch/xtensa_esp32s3/hal/hal_flash.c fake_flash/fake_chip.h $(NOR_DIR)/nor_table.c \
                $(NOR_HDR) $(VFS_DIR)/vfs_lfs.c lfs_core.o lfs_util.o $(OSAL_SRC) $(OSAL_HDR) \
                $(KINC)/duneos/vfs_lfs.h $(KINC)/duneos/hal_flash.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -DLL_FLASH_HOST_TEST -pthread -I$(NOR_DIR)/include -Ifake_flash -I. -I$(KINC) \
	    -I$(LFS_DIR) test_hal_flash.c $(ROOT)/arch/xtensa_esp32s3/hal/hal_flash.c $(NOR_DIR)/nor_table.c \
	    $(VFS_DIR)/vfs_lfs.c lfs_core.o lfs_util.o $(OSAL_SRC) -o $@

# The same on the ESP32: a window over 6 KiB of the partition, then none.
test_hal_flash_esp32 test_hal_flash_esp32_none: test_hal_flash
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -DLL_FLASH_HOST_TEST -DFAKE_ROOM=$(if $(findstring none,$@),0,6144) -pthread \
	    -I$(NOR_DIR)/include -Ifake_flash -I. -I$(KINC) -I$(LFS_DIR) test_hal_flash.c \
	    $(ROOT)/arch/xtensa_esp32s3/hal/hal_flash.c $(NOR_DIR)/nor_table.c $(VFS_DIR)/vfs_lfs.c lfs_core.o lfs_util.o \
	    $(OSAL_SRC) -o $@

# The shipped hal_cache.c, staged so that its quoted ll_idf.h is the stand-in of fake_cache/.
CACHELL_BUILD := build_hal_ll_cache
$(CACHELL_BUILD)/hal_cache_under_test.c: $(ROOT)/arch/xtensa_esp32s3/hal/hal_cache.c
	mkdir -p $(CACHELL_BUILD)
	cp $< $@
test_hal_cache: test_hal_cache.c $(CACHELL_BUILD)/hal_cache_under_test.c $(wildcard fake_cache/*.h fake_cache/hal/*.h) \
                $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -Ifake_cache -I$(CACHELL_BUILD) -I. -I$(KINC) test_hal_cache.c \
	    $(CACHELL_BUILD)/hal_cache_under_test.c $(OSAL_SRC) -o $@

# FLASH-BOOT-01: the shipped LittleFS backend and core over a counting RAM flash, with the
# shipped /board.info decision on top.
test_flash_boot: test_flash_boot.c $(KSRC)/board_info.c $(KSRC)/board_info.h $(VFS_DIR)/vfs_lfs.c \
                 lfs_core.o lfs_util.o $(OSAL_SRC) $(OSAL_HDR) $(KINC)/duneos/vfs_lfs.h \
                 $(KINC)/duneos/hal_flash.h $(KINC)/duneos/abi.h tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -I$(KINC) -I$(KSRC) -I$(LFS_DIR) test_flash_boot.c \
	    $(KSRC)/board_info.c $(VFS_DIR)/vfs_lfs.c lfs_core.o lfs_util.o $(OSAL_SRC) -o $@

# FLASH-LOOKUP-01: flash reads of a stat, an ls and a manifest scan, with the shipped ls decision.
TESTS += test_flash_lookup
all: test_flash_lookup
test_flash_lookup: test_flash_lookup.c $(VFS_DIR)/vfs_lfs.c lfs_core.o lfs_util.o $(OSAL_SRC) $(OSAL_HDR) \
                   $(ROOT)/apps/system/bin/ls/ls_fmt.c $(ROOT)/apps/system/bin/ls/ls_fmt.h \
                   $(KINC)/duneos/vfs_lfs.h $(KINC)/duneos/hal_flash.h tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -I$(KINC) -I$(LFS_DIR) -I$(ROOT)/apps/system/bin/ls \
	    test_flash_lookup.c $(VFS_DIR)/vfs_lfs.c $(ROOT)/apps/system/bin/ls/ls_fmt.c lfs_core.o lfs_util.o $(OSAL_SRC) -o $@

# FatFs as the kernel builds it (third_party/fatfs, vfs/fat/ffconf.h). Its warnings are not ours.
FATFS := $(ROOT)/third_party/fatfs
FATFS_INC := -I$(FATFS) -I$(VFS_DIR)/fat -I$(KINC)
fatfs_%.o: $(FATFS)/%.c $(FATFS)/ff.h $(VFS_DIR)/fat/ffconf.h
	$(CC) -std=gnu17 -O1 -g -w $(FATFS_INC) -c $< -o $@

test_vfs_fat_map: test_vfs_fat_map.c $(VFS_DIR)/vfs_fat_map.c $(VFS_DIR)/vfs_fat_map.h $(VFS_DIR)/fat/ffconf.h tassert.h
	$(CC) $(CFLAGS) $(FATFS_INC) -I$(VFS_DIR) test_vfs_fat_map.c $(VFS_DIR)/vfs_fat_map.c -o $@

TESTS += test_vfs_fat test_vfs_fat_psram
all: test_vfs_fat test_vfs_fat_psram
test_vfs_fat test_vfs_fat_psram: test_vfs_fat.c $(VFS_DIR)/vfs_fat.c $(VFS_DIR)/vfs_fat_map.c $(VFS_DIR)/fat/fat_port.c \
              $(VFS_DIR)/fat/fat_port.h $(KINC)/duneos/vfs_fat.h $(KINC)/duneos/sd_slot.h fatfs_ff.o fatfs_ffunicode.o \
              $(OSAL_SRC) $(OSAL_HDR) tassert.h
	$(CC) $(CFLAGS) $(if $(filter %_psram,$@),-DCONFIG_SPIRAM=1) -pthread -D_DEFAULT_SOURCE $(FATFS_INC) -I$(VFS_DIR) \
	    test_vfs_fat.c $(VFS_DIR)/vfs_fat.c $(VFS_DIR)/vfs_fat_map.c $(VFS_DIR)/fat/fat_port.c fatfs_ff.o \
	    fatfs_ffunicode.o $(OSAL_SRC) -o $@

# PORT-P4-01: the RISC-V relocation arithmetic the loader calls, compiled from the shipped source.
test_reloc_riscv: test_reloc_riscv.c $(ROOT)/arch/riscv32/reloc/loader_reloc_riscv.c \
                  $(ROOT)/arch/riscv32/reloc/loader_reloc_riscv.h $(ELF_HDR) tassert.h
	$(CC) $(CFLAGS) $(ELF_INC) -I$(ROOT)/arch/riscv32/reloc test_reloc_riscv.c \
	    $(ROOT)/arch/riscv32/reloc/loader_reloc_riscv.c -o $@

test_reloc_arm: test_reloc_arm.c $(ROOT)/arch/arm_cortex_m/reloc/loader_reloc_arm.c \
                $(ROOT)/arch/arm_cortex_m/reloc/loader_reloc_arm.h $(ELF_HDR) tassert.h
	$(CC) $(CFLAGS) $(ELF_INC) -I$(ROOT)/arch/arm_cortex_m/reloc test_reloc_arm.c \
	    $(ROOT)/arch/arm_cortex_m/reloc/loader_reloc_arm.c -o $@


PICO_KERNEL := $(ROOT)/platform/pico_sdk/kernel
test_boot_record: test_boot_record.c $(PICO_KERNEL)/boot_record.c $(PICO_KERNEL)/boot_record.h tassert.h
	$(CC) $(CFLAGS) -I$(PICO_KERNEL) -I$(ROOT)/platform/pico_sdk -I$(ROOT)/arch/rp2350/hal \
	    -I$(ROOT)/tests/host/sched/rp2350_chip test_boot_record.c $(PICO_KERNEL)/boot_record.c -o $@

# NET-RAM-01: the network memory ledger from its shipped source, with klog and then with the
# kernel silenced (the record must not depend on klog_d); `free`'s formatting unit; the probe app's
# pure unit. The ledger's own file is a scratch path of the test (NETMEM_FILE).
test_netmem: test_netmem.c $(NETMEM_SRC) $(NETMEM_HDR) $(OSAL_NOMEM_OBJ) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) -DNETMEM_HOST '-DNETMEM_FILE="test_netmem.out"' '-DPUBLISHED="test_netmem.out"' \
	    test_netmem.c $(NETMEM_SRC) $(OSAL_NOMEM_OBJ) -o $@

test_netmem_bringup: test_netmem_bringup.c $(NETMEM_SRC) $(NETMEM_HDR) $(OSAL_NOMEM_OBJ) \
                     $(KINC)/duneos/hal_heap.h tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) -DNETMEM_HOST -DNETMEM_BRINGUP_PROBE '-DNETMEM_FILE="/nonexistent/netmem"' \
	    test_netmem_bringup.c $(NETMEM_SRC) $(OSAL_NOMEM_OBJ) -o $@

test_netmem_silent: test_netmem.c $(NETMEM_SRC) $(NETMEM_HDR) $(OSAL_NOMEM_OBJ) tassert.h
	$(CC) $(CFLAGS) -pthread -I$(KINC) -DCONFIG_DUNEOS_KERNEL_SILENT -DNETMEM_HOST \
	    '-DNETMEM_FILE="test_netmem_silent.out"' '-DPUBLISHED="test_netmem_silent.out"' test_netmem.c $(NETMEM_SRC) \
	    $(OSAL_NOMEM_OBJ) -o $@

NETMEM_PROBE_DIR := $(ROOT)/apps/user/test_netmem
test_netmem_probe: test_netmem_probe.c $(NETMEM_PROBE_DIR)/probe_core.c $(NETMEM_PROBE_DIR)/probe_core.h tassert.h
	$(CC) $(CFLAGS) -I$(NETMEM_PROBE_DIR) test_netmem_probe.c $(NETMEM_PROBE_DIR)/probe_core.c -o $@

# BALA-02: getentropy's kernel wrapper over a fake HAL and a fake pointer check.
test_getentropy: test_getentropy.c $(KSRC)/entropy.c $(KINC)/duneos/hal_random.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_getentropy.c $(KSRC)/entropy.c -o $@

# BALA-02: httpd.c's socket half over the host's loopback sockets (stubs/duneos/socket.h);
# the malloc wraps count allocations while the server runs.
test_httpd_sock: test_httpd_sock.c $(ROOT)/sdk/net/httpd.c $(ROOT)/sdk/net/include/duneos/httpd.h \
                 stubs/duneos/socket.h tassert.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc \
	    -Wl,--wrap=getifaddrs -Wl,--wrap=freeifaddrs \
	    -I$(ROOT)/sdk/net/include -idirafter stubs test_httpd_sock.c $(ROOT)/sdk/net/httpd.c -o $@

test_drive_remote: test_drive_remote.c $(ROOT)/sdk/net/drive_remote.c \
                   $(ROOT)/sdk/net/include/duneos/drive_remote.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include test_drive_remote.c $(ROOT)/sdk/net/drive_remote.c -lm -o $@

# BALA-02: httpc.c's pure half; the socket glue is compiled out.
test_httpc: test_httpc.c $(ROOT)/sdk/net/httpc.c $(ROOT)/sdk/net/include/duneos/httpc.h tassert.h
	$(CC) $(CFLAGS) -DHTTPC_PURE_ONLY -I$(ROOT)/sdk/net/include test_httpc.c $(ROOT)/sdk/net/httpc.c -o $@

# GPIO v2 chardev: Linux's uAPI numbers and layouts, and the line-request engine
# over a fake chip through the shipped devfs and the native dispatch.
TESTS += test_gpio_v2_abi test_gpio_v2
all: test_gpio_v2_abi test_gpio_v2

test_gpio_v2_abi: test_gpio_v2_abi.c $(KINC)/duneos/gpio_ioctl.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_gpio_v2_abi.c -o $@

test_gpio_v2: test_gpio_v2.c $(KSRC)/drivers/gpio/gpio_v2.c $(KSRC)/drivers/gpio/gpio_v2.h \
              $(KINC)/duneos/gpio_ioctl.h $(KSRC)/vfs_dev.c $(VFS_DIR)/vfs_dispatch.c $(VFS_DIR)/vfs_mount.c \
              $(VFS_DIR)/vfs_fdtable.c $(VFS_DIR)/vfs_wait.c $(OSAL_SRC) $(OSAL_HDR) $(VFS_HDR) \
              stubs/dirent.h stubs/duneos/vfs.h $(KINC)/duneos/dev_driver.h tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs -I$(KINC) test_gpio_v2.c $(KSRC)/drivers/gpio/gpio_v2.c \
	    $(VFS_DIR)/vfs_dispatch.c $(VFS_DIR)/vfs_mount.c $(VFS_DIR)/vfs_fdtable.c \
	    $(VFS_DIR)/vfs_wait.c $(OSAL_SRC) -o $@

# LINUX-04: /sys and /proc. The attribute engine, the power_supply and backlight tree, and the
# text of the process, memory, mount and route files, from the shipped sources.
TESTS += test_sysattr test_procfs test_proc_net_route
all: test_sysattr test_procfs test_proc_net_route

ATTRFS_SRC := $(VFS_DIR)/vfs_attrfs.c $(VFS_DIR)/vfs_attrfs.h $(OSAL_SRC) $(OSAL_HDR) \
              $(KINC)/duneos/vfs_backend.h tassert.h

test_sysattr: test_sysattr.c $(VFS_DIR)/vfs_sysfs.c $(VFS_DIR)/vfs_sysfs.h $(ATTRFS_SRC) stubs_iio/board_config.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -Istubs_iio -I$(KINC) -I$(VFS_DIR) test_sysattr.c $(VFS_DIR)/vfs_sysfs.c \
	    $(VFS_DIR)/vfs_attrfs.c $(OSAL_SRC) -o $@

TESTS += test_iio_adc
test_iio_adc: test_iio_adc.c $(KSRC)/drivers/adc/drv_iio_adc.c $(KSRC)/drivers/battery/battery_adc.h \
              $(KSRC)/drivers/pinmux.c $(KSRC)/drivers/pinmux.h $(VFS_DIR)/vfs_sysfs.c $(VFS_DIR)/vfs_sysfs.h \
              $(ATTRFS_SRC) stubs_iio/board_config.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -DTEST_IIO -pthread -Istubs_iio -I$(KINC) -I$(VFS_DIR) -I$(KSRC)/drivers \
	    test_iio_adc.c $(KSRC)/drivers/adc/drv_iio_adc.c $(KSRC)/drivers/pinmux.c $(VFS_DIR)/vfs_sysfs.c \
	    $(VFS_DIR)/vfs_attrfs.c $(OSAL_SRC) -o $@

test_procfs: test_procfs.c $(VFS_DIR)/vfs_procfmt.c $(VFS_DIR)/vfs_procfmt.h $(ATTRFS_SRC)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -pthread -I$(KINC) -I$(VFS_DIR) test_procfs.c $(VFS_DIR)/vfs_procfmt.c \
	    $(VFS_DIR)/vfs_attrfs.c $(OSAL_SRC) -o $@

test_proc_net_route: test_proc_net_route.c $(VFS_DIR)/vfs_procfmt.c $(VFS_DIR)/vfs_procfmt.h \
                     $(ROOT)/apps/system/bin/route/route_fmt.c \
                     $(ROOT)/apps/system/bin/route/route_fmt.h tassert.h
	$(CC) $(CFLAGS) -I$(VFS_DIR) -I$(ROOT)/apps/system/bin/route test_proc_net_route.c \
	    $(VFS_DIR)/vfs_procfmt.c $(ROOT)/apps/system/bin/route/route_fmt.c -o $@

# LINUX-01: the shell's conventions (echo, 2>, test, exit, PATH, export, no silent truncation)
# against the shipped shell_cmds.c in each of its three builds, and the bin argument cap.
TESTS += test_shell_linux01_thin test_shell_linux01_full test_shell_linux01_sh test_bin_args_overflow
all: test_shell_linux01_thin test_shell_linux01_full test_shell_linux01_sh test_bin_args_overflow
LINUX01_DEPS := test_shell_linux01.c $(SHELL_STUB_SRC) $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) \
                $(ROOT)/sdk/re/glob.c tassert.h
LINUX01_CC = $(CC) $(CFLAGS) -Wno-error=format-truncation $(SHELL_INCS) test_shell_linux01.c shell_stubs.c \
             $(ROOT)/sdk/re/glob.c

test_shell_linux01_thin: $(LINUX01_DEPS)
	$(LINUX01_CC) -DTHIN_RUNNER -o $@
test_shell_linux01_full: $(LINUX01_DEPS)
	$(LINUX01_CC) -DFULL_RUNNER -o $@
test_shell_linux01_sh: $(LINUX01_DEPS)
	$(LINUX01_CC) -o $@

test_bin_args_overflow: test_bin_args_overflow.c $(KINC)/duneos/bin_args.h tassert.h
	$(CC) $(CFLAGS) -Wno-format-truncation -I$(KINC) '-DDUNEOS_EXEC_ARGS_PATH=(getenv("T_ARGS"))' \
	    test_bin_args_overflow.c -o $@

# LINUX-02: the pure half of each command that took its Linux name, flags and output, from the
# SHIPPED sources.
L2 := $(ROOT)/apps/system/bin
LINUX02_TESTS := test_sleep_cli test_killall_cli test_ps_fmt test_free_fmt test_df_fmt test_du_walk \
                 test_evtest_fmt test_route_fmt test_ls_fmt test_tail_cli test_i2cdetect_cli test_logread_cli test_reboot_cli test_ping_fmt test_iw_cli test_wpa_cli
TESTS += $(LINUX02_TESTS)

# The slot rows as `service` reads them, from the SHIPPED service.c and the kernel's row
# writer, under AddressSanitizer so a row past the bin's array is a report.
TESTS += test_service_slots
all: test_service_slots

test_service_slots: test_service_slots.c service_slots_kernel.c \
                     $(ROOT)/apps/system/bin/service/service.c $(KINC)/duneos/slot_info.h \
                     $(KINC)/duneos/slot_row.h $(KINC)/duneos/bin_args.h tassert.h
	$(CC) $(CFLAGS) -fsanitize=address -fno-omit-frame-pointer -I$(KINC) \
	    test_service_slots.c service_slots_kernel.c -o $@
all: $(LINUX02_TESTS)

test_sleep_cli: test_sleep_cli.c $(L2)/sleep/sleep_cli.c $(L2)/sleep/sleep_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/sleep test_sleep_cli.c $(L2)/sleep/sleep_cli.c -o $@

test_killall_cli: test_killall_cli.c $(KILL_BIN_DIR)/kill_cli.c $(KILL_BIN_DIR)/kill_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(KILL_BIN_DIR) test_killall_cli.c $(KILL_BIN_DIR)/kill_cli.c -o $@

test_ps_fmt: test_ps_fmt.c $(L2)/ps/ps_fmt.c $(L2)/ps/ps_fmt.h $(L2)/ps/proc_list.c $(L2)/ps/proc_list.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/ps test_ps_fmt.c $(L2)/ps/ps_fmt.c $(L2)/ps/proc_list.c -o $@

test_free_fmt: test_free_fmt.c $(L2)/free/free_fmt.c $(L2)/free/free_fmt.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/free test_free_fmt.c $(L2)/free/free_fmt.c -o $@

test_df_fmt: test_df_fmt.c $(L2)/df/df_fmt.c $(L2)/df/df_fmt.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/df test_df_fmt.c $(L2)/df/df_fmt.c -o $@

test_du_walk: test_du_walk.c $(L2)/du/du_walk.c $(L2)/du/du_walk.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/du test_du_walk.c $(L2)/du/du_walk.c -o $@

test_evtest_fmt: test_evtest_fmt.c $(L2)/evtest/evtest_fmt.c $(L2)/evtest/evtest_fmt.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) -I$(L2)/evtest test_evtest_fmt.c $(L2)/evtest/evtest_fmt.c -o $@

test_evtest_fmt_touch: test_evtest_fmt.c $(L2)/evtest/evtest_fmt.c $(L2)/evtest/evtest_fmt.h tassert.h
	$(CC) $(CFLAGS) -DDUNEOS_HAVE_TOUCH=1 -I$(KINC) -I$(L2)/evtest test_evtest_fmt.c $(L2)/evtest/evtest_fmt.c -o $@

test_route_fmt: test_route_fmt.c $(L2)/route/route_fmt.c $(L2)/route/route_fmt.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/route test_route_fmt.c $(L2)/route/route_fmt.c -o $@

test_ls_fmt: test_ls_fmt.c $(L2)/ls/ls_fmt.c $(L2)/ls/ls_fmt.h tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -I$(L2)/ls test_ls_fmt.c $(L2)/ls/ls_fmt.c -o $@

test_tail_cli: test_tail_cli.c $(L2)/tail/tail_cli.c $(L2)/tail/tail_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/tail test_tail_cli.c $(L2)/tail/tail_cli.c -o $@

test_i2cdetect_cli: test_i2cdetect_cli.c $(L2)/i2cdetect/i2cdetect_cli.c $(L2)/i2cdetect/i2cdetect_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/i2cdetect test_i2cdetect_cli.c $(L2)/i2cdetect/i2cdetect_cli.c -o $@

TESTS += test_dmesg_cli test_syslogd_prev test_path_norm test_lsblk_cli
all: test_dmesg_cli test_syslogd_prev test_path_norm test_lsblk_cli
test_lsblk_cli: test_lsblk_cli.c $(L2)/lsblk/lsblk_cli.c $(L2)/lsblk/lsblk_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/lsblk test_lsblk_cli.c $(L2)/lsblk/lsblk_cli.c -o $@
test_path_norm: test_path_norm.c $(KINC)/duneos/path_norm.h $(BINSRC)/rm/rm_refuse.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) test_path_norm.c -o $@
test_dmesg_cli: test_dmesg_cli.c $(L2)/dmesg/dmesg_cli.c $(L2)/dmesg/dmesg_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/dmesg test_dmesg_cli.c $(L2)/dmesg/dmesg_cli.c -o $@
test_syslogd_prev: test_syslogd_prev.c $(ROOT)/apps/system/syslogd/syslogd.c \
                   $(ROOT)/apps/system/syslogd/syslogd_cli.c $(ROOT)/sdk/log/logfmt.c tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -Wno-unused-result -Dapp_main=syslogd_main -I$(ROOT)/apps/system/syslogd \
	    -I$(ROOT)/sdk/log/include -I$(KINC) test_syslogd_prev.c $(ROOT)/apps/system/syslogd/syslogd_cli.c \
	    $(ROOT)/sdk/log/logfmt.c -o $@

test_logread_cli: test_logread_cli.c $(L2)/logread/logread_cli.c $(L2)/logread/logread_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/logread test_logread_cli.c $(L2)/logread/logread_cli.c -o $@

test_reboot_cli: test_reboot_cli.c $(L2)/reboot/reboot_cli.c $(L2)/reboot/reboot_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/reboot test_reboot_cli.c $(L2)/reboot/reboot_cli.c -o $@

test_ping_fmt: test_ping_fmt.c $(L2)/ping/ping_fmt.c $(L2)/ping/ping_fmt.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/ping test_ping_fmt.c $(L2)/ping/ping_fmt.c -o $@

test_iw_cli: test_iw_cli.c $(L2)/iw/iw_cli.c $(L2)/iw/iw_cli.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/iw test_iw_cli.c $(L2)/iw/iw_cli.c -o $@

test_wpa_cli: test_wpa_cli.c $(L2)/wpa_cli/wpa_cli_cli.c $(L2)/wpa_cli/wpa_cli_cli.h \
              $(ROOT)/sdk/net/include/duneos/known_yaml.h tassert.h
	$(CC) $(CFLAGS) -I$(L2)/wpa_cli -I$(ROOT)/sdk/net/include test_wpa_cli.c $(L2)/wpa_cli/wpa_cli_cli.c -o $@
# MAIN-FIX-02 E1: `free` with six-digit values, from the SHIPPED free.c, under
# AddressSanitizer so a write() past the formatting buffer is a report.
test_free_output: test_free_output.c $(ROOT)/apps/system/bin/free/free.c \
                  $(ROOT)/apps/system/bin/free/free_fmt.c $(ROOT)/apps/system/bin/free/free_fmt.h \
                  $(KINC)/duneos/bin_args.h tassert.h
	$(CC) $(CFLAGS) -Wno-format-truncation -fsanitize=address -fno-omit-frame-pointer \
	    -I$(KINC) -I$(ROOT)/apps/system/bin/free test_free_output.c -o $@

# MAIN-FIX-02 E2: shell_core.c's line writer, from the SHIPPED source.
test_shell_one_write: test_shell_one_write.c $(SHELL_STUB_SRC) \
                      $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation -Wno-unused-function $(SHELL_INCS) \
	    test_shell_one_write.c shell_stubs.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_one_write_sh: test_shell_one_write_sh.c $(SHELL_STUB_SRC) \
                         $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation -Wno-unused-function $(SHELL_INCS) \
	    test_shell_one_write_sh.c shell_stubs.c $(ROOT)/sdk/re/glob.c -o $@

# SHELL-RUN-01 AC8: the telnet loop of shell_core.c ends a session and its jobs, from the SHIPPED source.
test_shell_session: test_shell_session.c $(SHELL_STUB_SRC) \
                    $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation -Wno-unused-function $(SHELL_INCS) \
	    test_shell_session.c shell_stubs.c $(ROOT)/sdk/re/glob.c -o $@

# SHELL-RUN-01 AC6: a console whose read blocks, the loop of shell_core.c built with SHELL_CONSOLE_BLOCKS.
test_shell_blocking: test_shell_blocking.c $(SHELL_STUB_SRC) \
                     $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation -Wno-unused-function $(SHELL_INCS) \
	    test_shell_blocking.c shell_stubs.c $(ROOT)/sdk/re/glob.c -o $@

# MAIN-FIX-02 E2: the CDC TX policy, from the SHIPPED cdc_tx.c.
test_cdc_tx: test_cdc_tx.c $(USB_DIR)/cdc_tx.c $(USB_DIR)/cdc_tx.h tassert.h
	$(CC) $(CFLAGS) -I$(USB_DIR) test_cdc_tx.c $(USB_DIR)/cdc_tx.c -o $@

# NET-SVC-01: ifupdown's parser, apply step and the networking service core, over fakes.
test_ifupdown: test_ifupdown.c $(ROOT)/sdk/net/ifupdown.c $(ROOT)/sdk/net/confline.c $(ROOT)/sdk/net/errtext.c \
               $(ROOT)/sdk/net/include/duneos/ifupdown.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include test_ifupdown.c $(ROOT)/sdk/net/ifupdown.c \
	    $(ROOT)/sdk/net/confline.c $(ROOT)/sdk/net/errtext.c -o $@

test_networking: test_networking.c $(ROOT)/sdk/net/ifupdown.c $(ROOT)/sdk/net/confline.c $(ROOT)/sdk/net/errtext.c \
                 $(ROOT)/sdk/net/include/duneos/ifupdown.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include test_networking.c $(ROOT)/sdk/net/ifupdown.c \
	    $(ROOT)/sdk/net/confline.c $(ROOT)/sdk/net/errtext.c -o $@

# NET-SVC-01: the AP security request, from the shipped pure mapping source.
test_ap_auth: test_ap_auth.c $(KSRC)/drivers/net/wifi_ap_auth.c $(KSRC)/drivers/net/wifi_ap_auth.h \
              $(KINC)/duneos/hal_wifi.h $(KINC)/duneos/wifi.h tassert.h
	$(CC) $(CFLAGS) -I$(KINC) -I$(KSRC)/drivers/net test_ap_auth.c $(KSRC)/drivers/net/wifi_ap_auth.c -o $@

# NET-SVC-01 (dnsmasq, wget): the pure parsers and apply steps over fakes.
TESTS += test_dnsmasq test_wget
all: test_dnsmasq test_wget

test_dnsmasq: test_dnsmasq.c $(ROOT)/apps/system/dnsmasq/dnsmasq_conf.c $(ROOT)/apps/system/dnsmasq/dnsmasq_conf.h \
                $(ROOT)/sdk/net/confline.c $(ROOT)/sdk/net/errname.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include test_dnsmasq.c $(ROOT)/apps/system/dnsmasq/dnsmasq_conf.c \
	    $(ROOT)/sdk/net/confline.c $(ROOT)/sdk/net/errname.c -o $@

test_wget: test_wget.c $(ROOT)/apps/system/bin/wget/wget_cli.c $(ROOT)/apps/system/bin/wget/wget_cli.h \
            $(ROOT)/sdk/net/errtext.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include test_wget.c $(ROOT)/apps/system/bin/wget/wget_cli.c \
	    $(ROOT)/sdk/net/errtext.c -o $@

# NET-SVC-01 (hostapd, hostapd_cli): the parser and the daemon core over fakes, the CLI core.
TESTS += test_hostapd test_hostapd_cli
all: test_hostapd test_hostapd_cli

HOSTAPD_SRC := $(ROOT)/apps/system/hostapd
HOSTAPD_CLI_SRC := $(ROOT)/apps/system/bin/hostapd_cli

test_hostapd: test_hostapd.c $(HOSTAPD_SRC)/hostapd_core.c $(HOSTAPD_SRC)/hostapd_core.h \
              $(ROOT)/sdk/log/logfmt.c $(ROOT)/sdk/log/include/duneos/logfmt.h \
              $(HOSTAPD_CLI_SRC)/hostapd_cli_core.c $(HOSTAPD_CLI_SRC)/hostapd_cli_core.h \
              $(ROOT)/sdk/net/hostapd_conf.c $(ROOT)/sdk/net/include/duneos/hostapd_conf.h \
              $(KINC)/duneos/wifi.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include -I$(ROOT)/sdk/log/include -I$(KINC) -I$(HOSTAPD_SRC) -I$(HOSTAPD_CLI_SRC) \
	    test_hostapd.c $(HOSTAPD_SRC)/hostapd_core.c $(HOSTAPD_CLI_SRC)/hostapd_cli_core.c \
	    $(ROOT)/sdk/net/hostapd_conf.c $(ROOT)/sdk/net/confline.c $(ROOT)/sdk/net/errname.c \
	    $(ROOT)/sdk/log/logfmt.c -o $@

test_hostapd_cli: test_hostapd_cli.c $(HOSTAPD_CLI_SRC)/hostapd_cli_core.c $(HOSTAPD_CLI_SRC)/hostapd_cli_core.h \
                  $(ROOT)/sdk/net/hostapd_conf.c $(KINC)/duneos/wifi.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include -I$(KINC) -I$(HOSTAPD_CLI_SRC) \
	    test_hostapd_cli.c $(HOSTAPD_CLI_SRC)/hostapd_cli_core.c $(ROOT)/sdk/net/hostapd_conf.c \
	    $(ROOT)/sdk/net/confline.c $(ROOT)/sdk/net/errname.c -o $@

# LINUX-03: the daemons take the Linux daemon's name, flags and configuration format.
TESTS += test_dlog_format test_syslogd_conf test_telnetd_args test_ntpd_conf test_wpa_conf test_wpa_ctrl test_wpa_daemon test_wpa_migrate test_kb_config test_dlog_ring
all: test_dlog_format test_syslogd_conf test_telnetd_args test_ntpd_conf test_wpa_conf test_wpa_ctrl test_wpa_daemon test_wpa_migrate test_kb_config test_dlog_ring

test_dlog_format: test_dlog_format.c $(ROOT)/sdk/log/logfmt.c $(ROOT)/sdk/log/include/duneos/logfmt.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/log/include test_dlog_format.c $(ROOT)/sdk/log/logfmt.c -o $@

test_dlog_ring: test_dlog_ring.c $(ROOT)/sdk/log/dlog_ring.c $(ROOT)/sdk/log/include/duneos/dlog.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/log/include test_dlog_ring.c -o $@

SYSLOGD_SRC := $(ROOT)/apps/system/syslogd
test_syslogd_conf: test_syslogd_conf.c $(SYSLOGD_SRC)/syslogd_cli.c $(SYSLOGD_SRC)/syslogd_cli.h \
                   $(ROOT)/sdk/log/logfmt.c $(ROOT)/sdk/log/include/duneos/logfmt.h tassert.h
	$(CC) $(CFLAGS) -I$(SYSLOGD_SRC) -I$(ROOT)/sdk/log/include test_syslogd_conf.c \
	    $(SYSLOGD_SRC)/syslogd_cli.c $(ROOT)/sdk/log/logfmt.c -o $@

TELNETD_SRC := $(ROOT)/apps/system/telnetd
test_telnetd_args: test_telnetd_args.c $(TELNETD_SRC)/telnetd_args.c $(TELNETD_SRC)/telnetd_args.h tassert.h
	$(CC) $(CFLAGS) -I$(TELNETD_SRC) test_telnetd_args.c $(TELNETD_SRC)/telnetd_args.c -o $@

NTPD_SRC := $(ROOT)/apps/system/ntpd
test_ntpd_conf: test_ntpd_conf.c $(NTPD_SRC)/ntpd_conf.c $(NTPD_SRC)/ntpd_conf.h $(NTPD_SRC)/sntp.c $(NTPD_SRC)/sntp.h tassert.h
	$(CC) $(CFLAGS) -DSNTP_PURE_ONLY -I$(NTPD_SRC) test_ntpd_conf.c $(NTPD_SRC)/ntpd_conf.c \
	    $(NTPD_SRC)/sntp.c -o $@

WPA_SRC := $(ROOT)/apps/system/wpa_supplicant
test_wpa_conf: test_wpa_conf.c $(ROOT)/sdk/net/wpa_conf.c $(ROOT)/sdk/net/include/duneos/wpa_conf.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include test_wpa_conf.c $(ROOT)/sdk/net/wpa_conf.c -o $@

test_wpa_ctrl: test_wpa_ctrl.c $(WPA_SRC)/wpa_ctrl.c $(WPA_SRC)/wpa_ctrl.h $(ROOT)/sdk/net/wpa_conf.c \
               $(ROOT)/sdk/net/wpa_scan.c $(ROOT)/sdk/net/include/duneos/wpa_scan.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include -I$(WPA_SRC) -I$(KINC) test_wpa_ctrl.c \
	    $(WPA_SRC)/wpa_ctrl.c $(ROOT)/sdk/net/wpa_conf.c $(ROOT)/sdk/net/wpa_scan.c -o $@

# FIT-01: the daemon's start (-B, a second copy) and its reply buffer, from the shipped
# wpa_supplicant.c with the files, the kernel and the heap stood in for.
test_wpa_daemon: test_wpa_daemon.c $(WPA_SRC)/wpa_supplicant.c $(WPA_SRC)/wpa_ctrl.c $(WPA_SRC)/wpa_ctrl.h \
                 $(WPA_SRC)/wifi_policy.c $(ROOT)/sdk/net/wpa_conf.c $(ROOT)/sdk/net/wpa_scan.c \
                 $(ROOT)/sdk/log/logfmt.c tassert.h
	$(CC) $(CFLAGS) -Wno-error=format-truncation -I$(ROOT)/sdk/net/include -I$(ROOT)/sdk/log/include -I$(WPA_SRC) -I$(KINC) \
	    test_wpa_daemon.c $(WPA_SRC)/wpa_ctrl.c $(WPA_SRC)/wifi_policy.c $(ROOT)/sdk/net/wpa_conf.c \
	    $(ROOT)/sdk/net/wpa_scan.c $(ROOT)/sdk/log/logfmt.c -o $@

MIGRATE_SRC := $(ROOT)/apps/system/wpa_migrate
test_wpa_migrate: test_wpa_migrate.c $(MIGRATE_SRC)/wpa_migrate.c $(MIGRATE_SRC)/wpa_migrate.h \
                  $(ROOT)/sdk/net/wpa_conf.c $(ROOT)/sdk/net/known_yaml.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/net/include -I$(MIGRATE_SRC) -I$(KINC) test_wpa_migrate.c \
	    $(MIGRATE_SRC)/wpa_migrate.c $(ROOT)/sdk/net/wpa_conf.c $(ROOT)/sdk/net/known_yaml.c -o $@

KB_SRC := $(ROOT)/apps/system/kb_iomatrix
test_kb_config: test_kb_config.c $(KB_SRC)/kb_config.c $(KB_SRC)/kb_config.h tassert.h
	$(CC) $(CFLAGS) -I$(KB_SRC) test_kb_config.c $(KB_SRC)/kb_config.c -o $@

# SERIAL-RX-01: files to the SD card over the serial shell. The receiver (lib/xymodem), the
# digest (lib/sha256), the `stty` operands and the shell's Ctrl-C rule, from the SHIPPED sources.
XYM_DIR  := $(ROOT)/lib/xymodem
XYM_SRC  := $(XYM_DIR)/xymodem.c $(XYM_DIR)/xym_posix.c
XYM_HDR  := $(wildcard $(XYM_DIR)/include/duneos/*.h)
CTRLC_TESTS := test_shell_ctrlc test_shell_ctrlc_thin test_shell_ctrlc_poll test_shell_ctrlc_sh
SERIALRX_TESTS := test_xymodem test_sha256 test_stty_cli test_shell_tty test_shell_tty_thin \
                  $(CTRLC_TESTS)
TESTS += $(SERIALRX_TESTS)
all: $(SERIALRX_TESTS)

test_xymodem: test_xymodem.c $(XYM_SRC) $(XYM_HDR) tassert.h
	$(CC) $(CFLAGS) -I$(XYM_DIR)/include test_xymodem.c $(XYM_SRC) -o $@

test_sha256: test_sha256.c $(ROOT)/lib/sha256/sha256.c $(ROOT)/lib/sha256/include/duneos/sha256.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/lib/sha256/include test_sha256.c $(ROOT)/lib/sha256/sha256.c -o $@

test_stty_cli: test_stty_cli.c $(L2)/stty/stty_cli.c $(L2)/stty/stty_cli.h tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -I$(L2)/stty test_stty_cli.c $(L2)/stty/stty_cli.c -o $@

test_shell_tty: test_shell_tty.c $(SHELL_STUB_SRC) \
                $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -Wno-error=format-truncation -Wno-unused-function $(SHELL_INCS) \
	    test_shell_tty.c shell_stubs.c $(ROOT)/sdk/re/glob.c -o $@

test_shell_tty_thin: test_shell_tty.c $(SHELL_STUB_SRC) \
                     $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -DTTY_THIN -Wno-error=format-truncation -Wno-unused-function $(SHELL_INCS) \
	    test_shell_tty.c shell_stubs.c $(ROOT)/sdk/re/glob.c -o $@

# A Ctrl-C at every point of a line, in the four builds of the shell.
test_shell_ctrlc_thin: CTRLC_DEF := -DCTRLC_THIN
test_shell_ctrlc_poll: CTRLC_DEF := -DCTRLC_POLL
test_shell_ctrlc_sh:   CTRLC_DEF := -DSHELL_SH
$(CTRLC_TESTS): test_shell_ctrlc.c $(SHELL_STUB_SRC) \
                $(wildcard $(ROOT)/apps/system/shell_core/*.[ch]) $(ROOT)/sdk/re/glob.c tassert.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(CTRLC_DEF) -Wno-error=format-truncation -Wno-unused-function $(SHELL_INCS) \
	    test_shell_ctrlc.c shell_stubs.c $(ROOT)/sdk/re/glob.c -o $@

# The receiver as a host process on a pseudo-terminal (tools/dbt/tests/test_xymodem_pty.py): the
# shipped rb.c and the shipped console code, the terminal being the pty slave named by $TTY.
bin_rb: bin_host_main.c $(BINSRC)/rb/rb.c $(XYM_SRC) $(XYM_DIR)/xym_tty.c $(XYM_HDR) $(KINC)/duneos/bin_args.h
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE $(BINFLAGS) -I$(XYM_DIR)/include bin_host_main.c $(BINSRC)/rb/rb.c \
	    $(XYM_SRC) $(XYM_DIR)/xym_tty.c -o $@

# TLSF-ARENA: the app arena's heap behind its lock, from the SHIPPED source,
# over a fake multi_heap that counts tasks inside it.
test_app_arena: test_app_arena.c $(KSRC)/app_arena.c $(KINC)/duneos/app_arena.h \
                $(KSRC)/osal_pthread.c stubs_arena/multi_heap.h tassert.h
	$(CC) $(CFLAGS) -pthread -Istubs_arena -I$(KINC) test_app_arena.c $(KSRC)/app_arena.c \
	    $(KSRC)/osal_pthread.c -o $@

# TELNET-LOGIN-01: sha512crypt, shadow, the telnet line reader, the failure gate, login and passwd.
# shadow_verify.c is built with sha512crypt renamed, so the suite can count one hash per check.
AUTH_SRC := $(ROOT)/lib/auth
AUTH_INC := -I$(AUTH_SRC)/include -I$(ROOT)/apps/system/shell_core

test_auth: test_auth.c $(wildcard $(AUTH_SRC)/*.c) $(wildcard $(AUTH_SRC)/include/duneos/*.h) \
           $(ROOT)/apps/system/shell_core/shell_tty.h tassert.h
	$(CC) $(CFLAGS) $(AUTH_INC) -Dsha512crypt=counted_crypt -c $(AUTH_SRC)/shadow_verify.c -o test_auth_verify.o
	$(CC) $(CFLAGS) $(AUTH_INC) test_auth.c test_auth_verify.o $(AUTH_SRC)/sha512.c $(AUTH_SRC)/shadow.c \
	    $(AUTH_SRC)/tn_line.c $(AUTH_SRC)/auth_gate.c $(AUTH_SRC)/auth_cli.c $(AUTH_SRC)/auth_files.c -o $@

# The hooks under the kernel's PicoLibc on ESP-IDF, from the SHIPPED sources (platform/esp_idf/esp_libc).
LIBC_DIR := $(ROOT)/platform/esp_idf/esp_libc
LIBC_INC := -Istubs_libc -I$(KINC)
TESTS += test_libc_lock test_libc_atomic test_libc_clock test_libc_abort
all: test_libc_lock test_libc_atomic test_libc_clock test_libc_abort
test_libc_lock: test_libc_lock.c $(LIBC_DIR)/lock.c stubs_libc/sys/lock.h tassert.h
	$(CC) $(CFLAGS) $(LIBC_INC) -Dabort=fake_abort -c $(LIBC_DIR)/lock.c -o libc_lock.o
	$(CC) $(CFLAGS) $(LIBC_INC) -pthread test_libc_lock.c libc_lock.o -o $@
test_libc_atomic: test_libc_atomic.c $(LIBC_DIR)/atomic.c stubs_libc/soc/soc.h tassert.h
	$(CC) $(CFLAGS) $(LIBC_INC) -pthread -fno-builtin test_libc_atomic.c $(LIBC_DIR)/atomic.c -o $@
test_libc_clock: test_libc_clock.c $(LIBC_DIR)/clock.c stubs_libc/clock_names.h stubs_libc/rom/rtc.h tassert.h
	$(CC) $(CFLAGS) $(LIBC_INC) -D_DEFAULT_SOURCE -DOSAL_BACKEND_FREERTOS_ESP_IDF -include stubs_libc/clock_names.h \
	    -c $(LIBC_DIR)/clock.c -o libc_clock.o
	$(CC) $(CFLAGS) $(LIBC_INC) -D_DEFAULT_SOURCE test_libc_clock.c libc_clock.o -o $@
test_libc_abort: test_libc_abort.c $(LIBC_DIR)/abort.c $(wildcard stubs_libc_abort/*.h stubs_libc_abort/*/*.h) tassert.h
	$(CC) $(CFLAGS) -Istubs_libc_abort -Dabort=our_abort -D__assert_func=our_assert_func -c $(LIBC_DIR)/abort.c -o libc_abort.o
	$(CC) $(CFLAGS) test_libc_abort.c libc_abort.o -o $@
