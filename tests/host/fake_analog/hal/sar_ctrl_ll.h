#pragma once
typedef enum { SAR_CTRL_LL_POWER_FSM, SAR_CTRL_LL_POWER_ON, SAR_CTRL_LL_POWER_OFF } sar_ctrl_ll_power_t;
void sar_ctrl_ll_set_power_mode(sar_ctrl_ll_power_t mode);
