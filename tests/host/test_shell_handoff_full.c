/*
 * SCRIPT-04, ADR 074: a resident shell on a board without PSRAM is SCRIPT-01 as it
 * was (SHELL_OLD): shell_config.h makes it so for a SHELL_FULL build, and neither
 * `sh` nor the thin runner of a board with PSRAM is one.
 */
#include <stdio.h>

#include "tassert.h"

#define SHELL_FULL 1
#include "shell_config.h"
#ifndef SHELL_OLD
#error "a SHELL_FULL build that is not sh must be SHELL_OLD"
#endif

int main(void)
{
    CHECK(1);
    return t_report("test_shell_handoff_full");
}
