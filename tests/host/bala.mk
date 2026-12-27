# BALA-01: the host suites of the balancing app and the SDK pieces under it.
# Included by the Makefile; `make run-<suite>` builds and runs one.

BALA_DIR := $(ROOT)/apps/user/bala
BALA_OFF := $(BALA_DIR)/offline
LEDS_DIR := $(ROOT)/apps/user/bala_leds
BALA_INC := -I$(BALA_DIR) -I$(BALA_OFF) -I$(ROOT)/sdk/control/include -I$(KINC)
CONTROL  := $(ROOT)/sdk/control/control.c
BALA_CORE := $(BALA_DIR)/bala_ctrl.c $(BALA_DIR)/bala_est.c $(BALA_DIR)/bala_model.c \
             $(BALA_DIR)/bala_frame.c $(BALA_DIR)/bala_trick.c
# LED-02: what the bars show and the device side that holds the strip. sdk/led/led_strip.c stays out:
# the app has its own 16-pixel handle, and that file is compiled for 256 pixels.
# The effect engine comes through bala_led_fx.c, as the app links it (four effects only).
BALA_LED_SRC  := $(filter-out $(ROOT)/sdk/led/led_strip.c,$(wildcard $(ROOT)/sdk/led/led_*.c)) $(filter-out $(ROOT)/lib/ledfx/led_fx.c,$(wildcard $(ROOT)/lib/ledfx/led_*.c)) $(LEDSTRIP_SRC)
BALA_LED_INC  := -I$(ROOT)/sdk/led/include -I$(ROOT)/lib/ledstrip/include -I$(KINC)
BALA_LED_UNIT := $(BALA_DIR)/bala_led.c $(BALA_DIR)/bala_led_dev.c $(BALA_DIR)/bala_led_fx.c
LED_HDR       ?= $(wildcard $(ROOT)/sdk/led/include/duneos/*.h)
BALA_HDRS := $(wildcard $(BALA_DIR)/*.h) $(wildcard $(LEDS_DIR)/*.h) $(wildcard $(BALA_OFF)/*.h) $(ROOT)/sdk/control/include/duneos/control.h $(ROOT)/lib/ledfx/led_fx.c tassert.h

test_m5bala: test_m5bala.c $(ROOT)/sdk/motor/libm5bala.c $(ROOT)/sdk/motor/include/duneos/m5bala.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/sdk/motor/include -I$(ROOT)/sdk/i2c/include \
	    test_m5bala.c $(ROOT)/sdk/motor/libm5bala.c -o $@

BALA_REMOTE_SRC := $(BALA_DIR)/bala_remote.c $(BALA_DIR)/bala_cmd.c $(ROOT)/sdk/net/drive_remote.c $(ROOT)/sdk/net/httpd.c
BALA_REMOTE_INC := -I$(ROOT)/sdk/net/include -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/motor/include -DHTTPD_PURE_ONLY -pthread

test_bala_sim: test_bala_sim.c $(BALA_CORE) $(BALA_DIR)/bala_conf.c $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_sim.c $(BALA_CORE) $(BALA_DIR)/bala_conf.c $(CONTROL) -lm -o $@

test_bala_ctrl: test_bala_ctrl.c $(BALA_CORE) $(BALA_DIR)/bala_keys.c $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) -I$(KINC) test_bala_ctrl.c $(BALA_CORE) $(BALA_DIR)/bala_keys.c $(CONTROL) -lm -o $@

test_bala_cmd: test_bala_cmd.c $(BALA_DIR)/bala_cmd.c $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_cmd.c $(BALA_DIR)/bala_cmd.c $(CONTROL) -lm -o $@

test_bala_fmath: test_bala_fmath.c $(BALA_DIR)/bala_fmath.c $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_fmath.c $(BALA_DIR)/bala_fmath.c -lm -o $@

test_bala_conf: test_bala_conf.c $(BALA_DIR)/bala_conf.c $(BALA_DIR)/bala_frame.c $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_conf.c $(BALA_DIR)/bala_conf.c $(BALA_DIR)/bala_frame.c -lm -o $@

test_bala_log: test_bala_log.c $(BALA_DIR)/bala_log.c $(BALA_CORE) $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_log.c $(BALA_DIR)/bala_log.c $(BALA_CORE) $(CONTROL) -lm -o $@

test_bala_cli: test_bala_cli.c $(BALA_DIR)/bala_cli.c $(LEDS_DIR)/bala_led_cli.c $(BALA_DIR)/bala_run.c \
               $(BALA_DIR)/bala_cmd.c $(BALA_DIR)/bala_conf.c $(BALA_LED_UNIT) $(BALA_LED_SRC) \
               $(BALA_CORE) $(BALA_DIR)/bala_log.c $(CONTROL) $(BALA_HDRS) $(LED_HDR) \
               $(ROOT)/sdk/sensor/include/duneos/imu.h $(ROOT)/sdk/motor/include/duneos/m5bala.h
	$(CC) $(CFLAGS) $(BALA_INC) -I$(LEDS_DIR) $(BALA_LED_INC) -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/motor/include -pthread \
	    test_bala_cli.c $(BALA_DIR)/bala_cli.c $(LEDS_DIR)/bala_led_cli.c $(BALA_DIR)/bala_run.c \
	    $(BALA_DIR)/bala_cmd.c $(BALA_DIR)/bala_conf.c $(BALA_LED_UNIT) $(BALA_LED_SRC) \
	    $(BALA_DIR)/bala_log.c $(BALA_CORE) $(CONTROL) -lm -o $@

test_bala_ident: test_bala_ident.c $(BALA_OFF)/bala_ident.c $(BALA_DIR)/bala_model.c $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_ident.c $(BALA_OFF)/bala_ident.c $(BALA_DIR)/bala_model.c $(CONTROL) -lm -o $@

test_bala_safe: test_bala_safe.c $(ROOT)/apps/system/bala_safe/bala_safe_core.c $(ROOT)/apps/system/bala_safe/bala_safe_core.h \
                $(ROOT)/sdk/motor/libm5bala.c tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/system/bala_safe -I$(ROOT)/sdk/motor/include -I$(ROOT)/sdk/i2c/include \
	    test_bala_safe.c $(ROOT)/apps/system/bala_safe/bala_safe_core.c $(ROOT)/sdk/motor/libm5bala.c -o $@

test_bala_led: test_bala_led.c $(BALA_LED_UNIT) $(BALA_LED_SRC) $(BALA_HDRS) $(LED_HDR)
	$(CC) $(CFLAGS) $(BALA_INC) $(BALA_LED_INC) test_bala_led.c $(BALA_LED_UNIT) $(BALA_LED_SRC) -lm -o $@

test_bala_led_remote: test_bala_led_remote.c $(BALA_DIR)/bala_led.c $(BALA_DIR)/bala_led_fx.c $(BALA_LED_SRC) $(BALA_HDRS) $(LED_HDR)
	$(CC) $(CFLAGS) $(BALA_INC) $(BALA_LED_INC) -I$(ROOT)/sdk/net/include -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/motor/include test_bala_led_remote.c \
	    $(BALA_DIR)/bala_led.c $(BALA_DIR)/bala_led_fx.c $(BALA_LED_SRC) -lm -o $@

test_bala_run: test_bala_run.c $(BALA_DIR)/bala_run.c $(BALA_DIR)/bala_cmd.c $(BALA_DIR)/bala_log.c \
               $(BALA_DIR)/bala_conf.c $(BALA_CORE) $(CONTROL) $(BALA_HDRS) \
               $(ROOT)/sdk/sensor/include/duneos/imu.h $(ROOT)/sdk/motor/include/duneos/m5bala.h
	$(CC) $(CFLAGS) $(BALA_INC) -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/motor/include -pthread \
	    -Wl,--wrap=malloc,--wrap=clock_gettime,--wrap=clock_nanosleep \
	    test_bala_run.c $(BALA_DIR)/bala_run.c $(BALA_DIR)/bala_cmd.c $(BALA_DIR)/bala_log.c \
	    $(BALA_DIR)/bala_conf.c $(BALA_CORE) $(CONTROL) -lm -o $@

# The run recording on a fake card, and the main screen's plain words.
test_bala_rec: test_bala_rec.c $(BALA_DIR)/bala_rec.c $(BALA_DIR)/bala_log.c $(BALA_DIR)/bala_conf.c $(BALA_DIR)/bala_frame.c \
               $(BALA_CORE) $(CONTROL) $(BALA_HDRS) data/bala_run_sample.csv
	$(CC) $(CFLAGS) $(BALA_INC) -pthread test_bala_rec.c $(BALA_DIR)/bala_rec.c $(BALA_DIR)/bala_log.c $(BALA_DIR)/bala_conf.c \
	    $(BALA_CORE) $(CONTROL) -lm -o $@

test_bala_screen: test_bala_screen.c $(BALA_DIR)/bala_screen.c $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_screen.c $(BALA_DIR)/bala_screen.c -o $@

# BALA-02: the remote's state machine and handlers on fake ops (bala_remote.c has no I/O of its own).
test_bala_remote: test_bala_remote.c $(BALA_DIR)/bala_remote.c $(ROOT)/sdk/net/drive_remote.c \
                  $(ROOT)/sdk/net/httpd.c $(BALA_HDRS) $(ROOT)/sdk/net/include/duneos/httpd.h \
                  $(ROOT)/sdk/net/include/duneos/drive_remote.h
	$(CC) $(CFLAGS) $(BALA_INC) -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/motor/include \
	    -I$(ROOT)/sdk/net/include $(CJSON_INC) -DHTTPD_PURE_ONLY -pthread \
	    test_bala_remote.c $(BALA_DIR)/bala_remote.c $(BALA_DIR)/bala_log.c $(BALA_DIR)/bala_cmd.c $(BALA_CORE) $(CONTROL) \
	    $(ROOT)/sdk/net/drive_remote.c $(ROOT)/sdk/net/httpd.c $(CJSON_SRC) -lm -o $@

test_bala_remote_addrs: test_bala_remote_addrs.c $(BALA_DIR)/bala_remote_addrs.c $(BALA_DIR)/bala_remote_addrs.h \
                        $(BALA_HDRS) tassert.h
	$(CC) $(CFLAGS) -Istubs $(BALA_INC) -I$(ROOT)/sdk/net/include -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/motor/include \
	    test_bala_remote_addrs.c $(BALA_DIR)/bala_remote_addrs.c -o $@

# BALA-02: the test client's parser, URLs and statistics.
test_bala_remote_client: test_bala_remote_client.c $(ROOT)/apps/user/test_bala_remote/tbr_core.c \
                         $(ROOT)/apps/user/test_bala_remote/tbr_core.h tassert.h
	$(CC) $(CFLAGS) -I$(ROOT)/apps/user/test_bala_remote test_bala_remote_client.c \
	    $(ROOT)/apps/user/test_bala_remote/tbr_core.c -o $@
