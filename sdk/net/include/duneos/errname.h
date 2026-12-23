#pragma once

/* The name of an errno value ("EBUSY"), for state files and messages that name a
 * refusal. A value the table does not know reads "EIO". Pure. */
const char *net_errname(int err);

/* The libc sentence of the same value ("Connection refused"), the text BusyBox and
 * Linux tools print. A value the table does not know reads "Input/output error". */
const char *net_errtext(int err);

/* The reverse: the value of a name ("EBUSY"), or 0 for "none" or an unknown name. */
int net_errno_of(const char *name);
