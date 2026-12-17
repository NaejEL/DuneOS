#pragma once

/*
 * lwIP start seam. The ESP-IDF implementation
 * (arch/xtensa_esp32s3/hal/lwip_start_idf.c) also seeds the TCP initial
 * sequence numbers with IDF's hook; a port with another stack supplies its
 * own. No lwIP or SDK type appears here.
 */

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Start lwIP's TCP/IP thread and return once it runs. 0 on success, -ENOMEM
 * or -ETIMEDOUT otherwise (ADR 001). Call it once: a second call would start a
 * second thread.
 */
int hal_lwip_start(void);

#ifdef __cplusplus
}
#endif
