# SPEC-SCHED-02: the RP2350 half of the port (clock, timer, doorbell, core 1 start) run on the PC against a model of the
# SIO registers. QEMU's machines have none of these registers, so before this test nothing executed the file.

RPCHIP_DIR := sched/rp2350_chip
RPCHIP_SRC := $(RPCHIP_DIR)/test_dsched_rp2350.c $(ROOT)/arch/rp2350/sched/dsched_rp2350.c

test_dsched_rp2350: $(RPCHIP_SRC) $(RPCHIP_DIR)/rp2350_fake.h $(RPCHIP_DIR)/duneos/dsched_port_arch.h \
                    $(RPCHIP_DIR)/duneos/dsched_chip.h $(ROOT)/arch/rp2350/sched/rp2350_sio.h
	$(CC) $(CFLAGS) -include $(RPCHIP_DIR)/rp2350_fake.h -I$(RPCHIP_DIR) -I$(ROOT)/lib/sched/include \
	    -I$(ROOT)/arch/rp2350/sched $(RPCHIP_SRC) -o $@

test_rp2350_park: $(RPCHIP_DIR)/test_rp2350_park.c $(ROOT)/arch/rp2350/kernel/rp2350_park.c \
                  $(ROOT)/arch/rp2350/kernel/rp2350_park.h tassert.h
	$(CC) $(CFLAGS) -I. -I$(RPCHIP_DIR) -I$(ROOT)/lib/sched/include -I$(ROOT)/arch/rp2350/sched \
	    $(RPCHIP_DIR)/test_rp2350_park.c -o $@

TESTS += test_dsched_rp2350 test_rp2350_park
all: test_dsched_rp2350 test_rp2350_park

# hal_ws2812.c reads the pico-sdk register headers, which the host suite does not fetch: tools/dbt/tests/test_rp2350_ws2812.py
# builds and runs test_ws2812.c against them.
