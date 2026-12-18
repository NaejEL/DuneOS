/*
 * shell_config.h — which of the three builds of shell_cmds.c this is (SCRIPT-04,
 * ADR 074). One source, chosen at compile time:
 *
 *   SHELL_SH    /bin/sh: the whole interpreter and the SCRIPT-04 additions (jobs,
 *               subshells, `&` lists, `wait`).
 *   SHELL_FULL  the SCRIPT-01 interpreter. Always set with SHELL_SH; a resident shell
 *               on a board without PSRAM also has it, so every script that ran in
 *               the shell still does, and only a SCRIPT-04 line is handed to sh.
 *   SHELL_THIN  the line runner of a board with PSRAM: any line that needs the
 *               interpreter is handed to sh. DUNEOS_HAS_PSRAM is the board's fact
 *               (boardgen), so no chip is named here.
 */
#ifndef SHELL_CONFIG_H
#define SHELL_CONFIG_H

#ifdef SHELL_SH
#  ifndef SHELL_FULL
#    define SHELL_FULL 1
#  endif
#elif !defined(SHELL_FULL) && !defined(SHELL_THIN)
#  include <duneos/board.h>
#  if DUNEOS_HAS_PSRAM
#    define SHELL_THIN 1
#  else
#    define SHELL_FULL 1
#  endif
#endif

#endif
