#pragma once
#include <stdint.h>
/* The test's PSRAM is an array of its own. */
extern unsigned char fake_psram[64];
#define SOC_EXTRAM_DATA_LOW  ((uintptr_t)fake_psram)
#define SOC_EXTRAM_DATA_HIGH ((uintptr_t)fake_psram + sizeof(fake_psram))
