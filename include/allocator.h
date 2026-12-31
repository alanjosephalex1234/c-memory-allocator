#ifndef ALLOCATOR_H
#define ALLOCATOR_H

#include <stddef.h>

size_t my_active_region_count(void);
size_t my_active_mapped_bytes(void);

void *my_malloc(size_t size);
void my_free(void *ptr);
void *my_calloc(size_t nmemb, size_t size);
void *my_realloc(void *ptr, size_t size);

void my_destroy(void);
int my_heap_check(void);

#endif