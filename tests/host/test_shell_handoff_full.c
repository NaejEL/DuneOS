/*
 * SCRIPT-04: on a board without PSRAM the resident shell keeps the SCRIPT-01
 * interpreter, and only what SCRIPT-04 added is handed to /bin/sh.
 */
#define SHELL_FULL 1
#include <stdio.h>

#include "shell_handoff.h"
#include "tassert.h"

int main(void)
{
    static const char *const kept[] = {
        "ls /bin", "if true; then echo y; fi", "for i in 1 2; do echo $i; done", "f() { echo a; }",
        "x=$(ls)", "echo \"$(ls)\"", "echo $((1+2))", "s.sh", "./s.sh x", "run s.sh", "source f", ". f",
        "local x", "shift", "return 2", "break", "continue", "{ echo a; }", "echo '$!'", "echo $?",
        "ls &", "ls & ", "ls &; echo x", "echo a # (b)", "echo \"(x)\"", "echo 'a & b'", "",
        "case x in x) echo x;; esac", "case a in (a|b) echo p;; (c) echo q;; esac",
    };
    for (unsigned i = 0; i < sizeof(kept) / sizeof(kept[0]); i++) {
        if (shell_needs_sh(kept[i])) fprintf(stderr, "  kept line sent to sh: %s\n", kept[i]);
        CHECK(!shell_needs_sh(kept[i]));
    }
    static const char *const sent[] = {
        "(cd /tmp; ls)", "echo a; (echo b)", "a & b", "ls | wc -l &", "ls > /tmp/o &", "a & wait",
        "jobs", "wait", "wait %1", "echo $!", "echo \"$!\"", "echo a & echo b", "&",
        "echo a | (cat)", "if true; then (ls); fi", "ls &; echo x &; ls & echo y",
    };
    for (unsigned i = 0; i < sizeof(sent) / sizeof(sent[0]); i++) {
        if (!shell_needs_sh(sent[i])) fprintf(stderr, "  line kept by the runner: %s\n", sent[i]);
        CHECK(shell_needs_sh(sent[i]));
    }
    return t_report("test_shell_handoff_full");
}
