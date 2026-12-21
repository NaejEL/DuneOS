#include "psx.h"

#ifdef PSX_HOST
void psx_net_up(void) {}
#else
#include <duneos/wifi.h>

void psx_net_up(void) { (void)duneos_wifi_init(); }
#endif
