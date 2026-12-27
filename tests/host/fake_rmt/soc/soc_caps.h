#pragma once
/* The two RMT shapes DuneOS's boards have. */
#ifdef FAKE_ESP32
#define SOC_RMT_MEM_WORDS_PER_CHANNEL 64
#else
#define SOC_RMT_MEM_WORDS_PER_CHANNEL 48
#define SOC_RMT_SUPPORT_RX_PINGPONG   1
#endif
