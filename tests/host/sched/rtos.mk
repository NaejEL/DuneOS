# FreeRTOS's API over the scheduler core (platform/esp_idf/sched/freertos), on the PC port. Two programs:
# the OSAL suite through osal_freertos.c, and a test of the API itself, also run on upstream FreeRTOS,
# which is the reference for what each call answers.

RTOS_DIR   := $(ROOT)/platform/esp_idf/sched/freertos
RTOS_LOWER := $(KSRC)/osal_dsched.c $(RTOS_DIR)/rtos_queue.c $(RTOS_DIR)/rtos_task.c sched/osal/rtos/rtos_extra.c \
              sched/osal/rtos/rtos_host.c $(DSCHED_PORT_DIR)/dsched_port_posix.c \
              $(DSCHED_PORT_DIR)/dsched_posix_guard.c $(SCHED_SRC)
RTOS_HDR   := $(RTOS_DIR)/rtos_internal.h $(RTOS_DIR)/include/duneos/rtos_local.h $(SCHED_HDR) \
              $(OSAL_DSCHED_DIR)/duneos/osal_backend.h sched/osal/rtos/FreeRTOSConfig.h $(OSAL_HDR)
RTOS_FRT   := -isystem sched/osal/rtos $(FRT_INC)

# One object of everything below FreeRTOS's API. The OSAL calls it defines are renamed, so that a program
# may hold the FreeRTOS backend of the OSAL above it.
define RTOS_LOWER_RULE
rtos_lower_$(1).o: $(RTOS_LOWER) $(RTOS_HDR)
	$$(CC) $$(CFLAGS) -pthread -r -nostdlib -DOSAL_DSCHED_FREERTOS -DDSCHED_POSIX_CORES=$(1) $(RTOS_FRT) \
	    -I$(OSAL_DSCHED_DIR) -I$(KINC) -I$(RTOS_DIR) -I$(RTOS_DIR)/include -I$(SCHED_DIR)/include -I$(SCHED_DIR) \
	    -I$(DSCHED_PORT_DIR) $(RTOS_LOWER) -o rtos_lower_$(1).tmp
	nm --defined-only rtos_lower_$(1).tmp | sed -n 's/.* \(osal_[a-z0-9_]*\)$$$$/\1 lower_\1/p' > rtos_lower_$(1).names
	objcopy --redefine-syms=rtos_lower_$(1).names rtos_lower_$(1).tmp $$@

test_osal_conformance_rtos_$(1): sched/osal/test_osal_conformance_rtos.c osal_conformance_runner.c \
        osal_conformance_suite.c osal_conformance.h $(KSRC)/osal_freertos.c freertos_posix/osal_port_posix.c rtos_lower_$(1).o
	$$(CC) $$(CFLAGS) -pthread $(RTOS_FRT) -Ifreertos_posix -I$(KINC) -I. \
	    sched/osal/test_osal_conformance_rtos.c osal_conformance_runner.c osal_conformance_suite.c \
	    $(KSRC)/osal_freertos.c freertos_posix/osal_port_posix.c rtos_lower_$(1).o $(OSAL_DSCHED_WRAP) -o $$@
endef
$(foreach n,1 2,$(eval $(call RTOS_LOWER_RULE,$(n))))

test_rtos_api_dsched: sched/osal/test_rtos_api.c rtos_lower_1.o
	$(CC) $(CFLAGS) -pthread -DRTOS_ADAPTER $(RTOS_FRT) sched/osal/test_rtos_api.c rtos_lower_1.o \
	    freertos_posix/osal_port_posix.c -I$(OSAL_DSCHED_DIR) -I$(KINC) -I$(SCHED_DIR)/include -I$(DSCHED_PORT_DIR) \
	    $(OSAL_DSCHED_WRAP) -o $@

test_rtos_api_freertos: sched/osal/test_rtos_api.c freertos_posix/malloc_guard.c $(FRT_OBJS)
	$(CC) $(CFLAGS) -pthread -Ifreertos_posix $(FRT_INC) sched/osal/test_rtos_api.c freertos_posix/malloc_guard.c \
	    $(FRT_OBJS) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=free,--wrap=pthread_join -o $@

test_boot_guard: sched/test_boot_guard.c $(RTOS_DIR)/boot_guard.c $(RTOS_DIR)/boot_guard.h tassert.h
	$(CC) $(CFLAGS) -I. -I$(RTOS_DIR) sched/test_boot_guard.c $(RTOS_DIR)/boot_guard.c -o $@

S3_SCHED := $(ROOT)/arch/xtensa_esp32s3/sched
test_s3_alarm: sched/test_s3_alarm.c $(S3_SCHED)/dsched_esp32s3.c $(S3_SCHED)/esp32s3_regs.h $(SCHED_HDR) tassert.h
	$(CC) $(CFLAGS) -I. -I$(S3_SCHED) -I$(ROOT)/arch/xtensa_lx7/sched -I$(SCHED_DIR)/include -I$(DSCHED_PORT_DIR) \
	    sched/test_s3_alarm.c -o $@

test_flash_ask: sched/test_flash_ask.c $(RTOS_DIR)/flash_ask.h tassert.h
	$(CC) $(CFLAGS) -I. -I$(RTOS_DIR) sched/test_flash_ask.c -o $@

RTOS_TESTS := test_boot_guard test_flash_ask test_s3_alarm test_osal_conformance_rtos_1 test_rtos_api_dsched test_rtos_api_freertos
TESTS += $(RTOS_TESTS)
all: $(RTOS_TESTS)
