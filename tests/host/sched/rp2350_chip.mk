# SPEC-SCHED-02: the RP2350 half of the port (clock, timer, doorbell, core 1 start) run on the PC against a model of the
# SIO registers. QEMU's machines have none of these registers, so before this test nothing executed the file.

RPCHIP_DIR := sched/rp2350_chip
RPCHIP_SRC := $(RPCHIP_DIR)/test_dsched_rp2350.c $(ROOT)/arch/rp2350/sched/dsched_rp2350.c

test_dsched_rp2350: $(RPCHIP_SRC) $(RPCHIP_DIR)/rp2350_fake.h $(RPCHIP_DIR)/duneos/dsched_port_arch.h \
                    $(RPCHIP_DIR)/duneos/dsched_chip.h $(ROOT)/arch/rp2350/sched/rp2350_sio.h
	$(CC) $(CFLAGS) -include $(RPCHIP_DIR)/rp2350_fake.h -I$(RPCHIP_DIR) -I$(ROOT)/lib/sched/include \
	    -I$(ROOT)/arch/rp2350/sched $(RPCHIP_SRC) -o $@

TESTS += test_dsched_rp2350
all: test_dsched_rp2350

test_rp2350_ws2812: $(RPCHIP_DIR)/test_ws2812.c $(ROOT)/arch/rp2350/hal/hal_ws2812.c $(ROOT)/arch/rp2350/hal/rp2350_hal.h \
                    $(RPCHIP_DIR)/board_config.h $(RPCHIP_DIR)/ws2812_fake.h
	$(CC) $(CFLAGS) -include $(RPCHIP_DIR)/ws2812_fake.h -I$(RPCHIP_DIR) -I$(ROOT)/arch/rp2350/hal $(RPCHIP_DIR)/test_ws2812.c $(ROOT)/arch/rp2350/hal/hal_ws2812.c -o $@

TESTS += test_rp2350_ws2812
all: test_rp2350_ws2812
