#define SHELL_SH 1
#include "shell_config.h"
#ifdef SHELL_OLD
#error "sh is not SHELL_OLD"
#endif
#ifndef SHELL_FULL
#error "sh carries the full interpreter"
#endif
int shell_config_sh_probe;
