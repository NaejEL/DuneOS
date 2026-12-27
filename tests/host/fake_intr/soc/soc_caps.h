#pragma once
#ifdef FAKE_ONE_CORE                        /* the ESP32-C3 */
#define SOC_CPU_CORES_NUM 1
#else
#define SOC_CPU_CORES_NUM 2
#ifndef __XTENSA__
#define SOC_INT_CLIC_SUPPORTED 1
#endif
#endif
