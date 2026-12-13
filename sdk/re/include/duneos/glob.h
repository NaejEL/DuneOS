#pragma once

/*
 * glob.h — shell-style wildcard matcher shared by the shells and find.
 *
 * Syntax: * (any run), ? (one char), [..] / [!..] / [^..] class with a-z ranges.
 * Recursive backtracking, no heap; a pathological pattern is exponential.
 */

/* Returns 1 when `s` matches `pattern` in full, 0 otherwise. */
int duneos_globmatch(const char *pattern, const char *s);
