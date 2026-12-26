#pragma once
/* What the bare image needs of a processor, under names both architectures give. */
#include "arm_cpu.h"

#define cpu_irqs_off arm_cpsid
#define cpu_nop      arm_nop
