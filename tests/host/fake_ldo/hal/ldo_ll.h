#pragma once
#include <stdbool.h>
#include <stdint.h>
#define LDO_LL_RECOMMEND_MAX_VOLTAGE_MV 2700
#define LDO_LL_RECOMMEND_MIN_VOLTAGE_MV 500
#define LDO_LL_RAIL_VOLTAGE_MV          3300
#define LDO_ID2UNIT(id) ((id) - 1)
enum { LDO_LL_UNIT_OWNER_HW, LDO_LL_UNIT_OWNER_SW };
#define ldo_ll_is_valid_ldo_channel(id) ((id) >= 1 && (id) <= 4)
typedef struct { struct { struct { bool xpd; } pmu_ext_ldo; } ext_ldo[6]; } fake_pmu_t;
extern fake_pmu_t PMU;
void ldo_ll_set_owner(int unit, int owner);
void ldo_ll_enable_ripple_suppression(int unit, bool on);
void ldo_ll_voltage_to_dref_mul(int unit, int mv, uint8_t *dref, uint8_t *mul, bool *rail);
void ldo_ll_adjust_voltage(int unit, uint8_t dref, uint8_t mul, bool rail);
void ldo_ll_enable(int unit, bool on);
void ldo_ll_enable_current_limit(int unit, bool on);
