#include <stdbool.h>

#include "duneos/ifupdown_sys.h"

void app_main(void)
{
    ifu_sys_main("ifdown", true);
}
