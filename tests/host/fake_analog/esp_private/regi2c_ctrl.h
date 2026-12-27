#pragma once
extern int g_bus_clock;
#define ANALOG_CLOCK_ENABLE()  { g_bus_clock++; }
#define ANALOG_CLOCK_DISABLE() { g_bus_clock--; }
