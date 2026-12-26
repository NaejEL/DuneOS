#pragma once
#include <stdbool.h>
typedef enum { DAC_CHAN_0, DAC_CHAN_1 } dac_channel_t;
void dac_ll_sync_by_adc(bool enable);
void dac_ll_pad_power_down(dac_channel_t channel);
