#pragma once
/* The cores, each with 32 lines: the test keeps the registers. */
#include <stdbool.h>
#include <stdint.h>
typedef void (*esp_cpu_intr_handler_t)(void *arg);
typedef enum { ESP_CPU_INTR_TYPE_LEVEL, ESP_CPU_INTR_TYPE_EDGE } esp_cpu_intr_type_t;
int      esp_cpu_get_core_id(void);
void     esp_cpu_intr_edge_ack(int line);
void     esp_cpu_intr_set_priority(int line, int level);
void     esp_cpu_intr_set_type(int line, esp_cpu_intr_type_t type);
bool     esp_cpu_intr_has_handler(int line);
void     esp_cpu_intr_set_handler(int line, esp_cpu_intr_handler_t fn, void *arg);
void     esp_cpu_intr_enable(uint32_t lines);
void     esp_cpu_intr_disable(uint32_t lines);
uint32_t esp_cpu_intr_get_enabled_mask(void);
typedef struct { int priority; esp_cpu_intr_type_t type; uint32_t flags; } esp_cpu_intr_desc_t;
#define ESP_CPU_INTR_DESC_FLAG_SPECIAL 0x01
#define ESP_CPU_INTR_DESC_FLAG_RESVD   0x02
void     esp_cpu_intr_get_desc(int core, int line, esp_cpu_intr_desc_t *out);
