#pragma once
#include "multi_heap.h"

typedef struct list_heap list_heap_t;

list_heap_t *list_heap_register(void *start, size_t size);
void  *list_heap_malloc(list_heap_t *h, size_t size);
void  *list_heap_aligned_alloc(list_heap_t *h, size_t size, size_t align);
void  *list_heap_realloc(list_heap_t *h, void *p, size_t size);
void   list_heap_free(list_heap_t *h, void *p);
size_t list_heap_block_size(void *p);
size_t list_heap_free_size(list_heap_t *h);
bool   list_heap_check(list_heap_t *h);
void   list_heap_get_info(list_heap_t *h, multi_heap_info_t *out);
