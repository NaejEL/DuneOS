# SCHED-01 S1: the scheduler core under the simulator. Included by the Makefile (`include sched/*.mk`);
# each step adds its own *.mk beside this one.

SCHED_DIR := $(ROOT)/lib/sched
SCHED_INC := -I$(SCHED_DIR)/include -I$(SCHED_DIR) -I$(CURDIR)/sched/sim
SCHED_SRC := $(SCHED_DIR)/dsched.c $(SCHED_DIR)/dsched_timer.c $(SCHED_DIR)/dsched_class.c \
             $(SCHED_DIR)/dsched_sync.c $(SCHED_DIR)/dsched_service.c
SCHED_HDR := $(wildcard $(SCHED_DIR)/include/duneos/*.h) $(SCHED_DIR)/dsched_internal.h
