#pragma once

#include <stddef.h>

typedef struct multi_heap_info *multi_heap_handle_t;

typedef struct {
    size_t total_free_bytes;
    size_t largest_free_block;
} multi_heap_info_t;

void *multi_heap_malloc(multi_heap_handle_t heap, size_t size);
void *multi_heap_aligned_alloc(multi_heap_handle_t heap, size_t size, size_t alignment);
void  multi_heap_free(multi_heap_handle_t heap, void *p);
void  multi_heap_get_info(multi_heap_handle_t heap, multi_heap_info_t *info);
