# BALA-01: the host suites of the balancing app and the SDK pieces under it.
# Included by the Makefile; `make run-<suite>` builds and runs one.

BALA_DIR := $(ROOT)/apps/user/bala
BALA_OFF := $(BALA_DIR)/offline
LEDS_DIR := $(ROOT)/apps/user/bala_leds
BALA_INC := -I$(BALA_DIR) -I$(BALA_OFF) -I$(ROOT)/sdk/control/include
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

test_bala_sim: test_bala_sim.c $(BALA_CORE) $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_sim.c $(BALA_CORE) $(CONTROL) -lm -o $@

test_bala_ctrl: test_bala_ctrl.c $(BALA_CORE) $(BALA_DIR)/bala_keys.c $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) -I$(KINC) test_bala_ctrl.c $(BALA_CORE) $(BALA_DIR)/bala_keys.c $(CONTROL) -lm -o $@

test_bala_cmd: test_bala_cmd.c $(BALA_DIR)/bala_cmd.c $(CONTROL) $(BALA_HDRS)
	$(CC) $(CFLAGS) $(BALA_INC) test_bala_cmd.c $(BALA_DIR)/bala_cmd.c $(CONTROL) -lm -o $@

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

test_bala_run: test_bala_run.c $(BALA_DIR)/bala_run.c $(BALA_DIR)/bala_cmd.c $(BALA_DIR)/bala_log.c \
               $(BALA_DIR)/bala_conf.c $(BALA_CORE) $(CONTROL) $(BALA_HDRS) \
               $(ROOT)/sdk/sensor/include/duneos/imu.h $(ROOT)/sdk/motor/include/duneos/m5bala.h
	$(CC) $(CFLAGS) $(BALA_INC) -I$(ROOT)/sdk/sensor/include -I$(ROOT)/sdk/motor/include -pthread \
	    test_bala_run.c $(BALA_DIR)/bala_run.c $(BALA_DIR)/bala_cmd.c $(BALA_DIR)/bala_log.c \
	    $(BALA_DIR)/bala_conf.c $(BALA_CORE) $(CONTROL) -lm -o $@
