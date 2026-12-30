#pragma once
/* A flash operation that stops both cores and changes nothing, for the conformance build: the chip is asked for its
 * identity. A read goes through the caches and stops nobody. 0 or -errno. */

int duneos_diag_flash_id(void);
