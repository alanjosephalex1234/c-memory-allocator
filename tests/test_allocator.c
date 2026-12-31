#include "allocator.h"

#include <assert.h>
#include <stddef.h>
#include <stdalign.h>
#include <stdint.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdio.h>

typedef void (*trap_case)(void);

static void expect_abort(trap_case action)
{
    pid_t child = fork();
    assert(child >= 0);

    if (child == 0) {
        action();
        _exit(0);
    }

    int status;
    assert(waitpid(child, &status, 0) == child);
    assert(WIFSIGNALED(status));
    assert(WTERMSIG(status) == SIGABRT);
}

static void double_free_case(void)
{
    void *ptr = my_malloc(8);
    if (ptr == NULL) {
        return;
    }

    my_free(ptr);
    my_free(ptr);
}

static void interior_pointer_case(void)
{
    unsigned char *ptr = my_malloc(8);
    if (ptr == NULL) {
        return;
    }

    my_free(ptr + 1);
}

static void foreign_pointer_case(void)
{
    int local_value = 0;
    my_free(&local_value);
}

int main(void)
{
    unsigned char *dirty = my_malloc(64);
    assert(dirty != NULL);

    for (size_t i = 0; i < 64; i++) {
        dirty[i] = 0xFF;
    }

    my_free(dirty);

    unsigned char *zeroed = my_calloc(1, 64);
    assert(zeroed != NULL);

    for (size_t i = 0; i < 64; i++) {
        assert(zeroed[i] == 0);
    }

    my_free(zeroed);
    assert(my_heap_check());

    unsigned char *resized = my_malloc(16);
    assert(resized != NULL);

    for (size_t i = 0; i < 16; i++) {
        resized[i] = (unsigned char)(i + 1);
    }

    unsigned char *smaller = my_realloc(resized, 8);
    assert(smaller != NULL);
    resized = smaller;

    for (size_t i = 0; i < 8; i++) {
        assert(resized[i] == (unsigned char)(i + 1));
    }

    unsigned char *same_size = my_realloc(resized, 8);
    assert(same_size == resized);

    my_free(resized);
    assert(my_heap_check());

    unsigned char *original = my_malloc(16);
    void *blocker = my_malloc(16);
    assert(original != NULL);
    assert(blocker != NULL);

    for (size_t i = 0; i < 16; i++) {
        original[i] = (unsigned char)(i + 20);
    }

    unsigned char *grown = my_realloc(original, 128);
    assert(grown != NULL);
    assert(grown != original);

    for (size_t i = 0; i < 16; i++) {
        assert(grown[i] == (unsigned char)(i + 20));
    }

    for (size_t i = 16; i < 128; i++) {
        grown[i] = (unsigned char)i;
    }

    my_free(blocker);
    my_free(grown);
    assert(my_heap_check());

    unsigned char *survivor = my_malloc(16);
    assert(survivor != NULL);

    for (size_t i = 0; i < 16; i++) {
        survivor[i] = (unsigned char)(i + 40);
    }

    assert(my_realloc(survivor, SIZE_MAX) == NULL);

    for (size_t i = 0; i < 16; i++) {
        assert(survivor[i] == (unsigned char)(i + 40));
    }

    my_free(survivor);
    assert(my_heap_check());

    void *from_null = my_realloc(NULL, 24);
    assert(from_null != NULL);
    my_free(from_null);

    void *to_zero = my_malloc(24);
    assert(to_zero != NULL);
    assert(my_realloc(to_zero, 0) == NULL);

    assert(my_heap_check());

    assert(my_malloc(0) == NULL);
    my_free(NULL);

    assert(my_calloc(0, 100) == NULL);
    assert(my_calloc(100, 0) == NULL);
    assert(my_calloc(SIZE_MAX / 2 + 1, 2) == NULL);

    assert(my_malloc(SIZE_MAX) == NULL);
    assert(my_malloc(SIZE_MAX - 16) == NULL);
    assert(my_malloc(SIZE_MAX / 2) == NULL);

    assert(my_heap_check());

    void *ptrs[256];
    size_t sizes[256];

    for (size_t i = 0; i < 256; i++) {
        sizes[i] = i + 1;
        ptrs[i] = my_malloc(sizes[i]);

        assert(ptrs[i] != NULL);
        assert((uintptr_t)ptrs[i] % alignof(max_align_t) == 0);

        unsigned char *bytes = ptrs[i];
        for (size_t j = 0; j < sizes[i]; j++) {
            bytes[j] = (unsigned char)(i + j);
        }
    }

    assert(my_heap_check());

    for (size_t i = 0; i < 256; i++) {
        unsigned char *bytes = ptrs[i];
        for (size_t j = 0; j < sizes[i]; j++) {
            assert(bytes[j] == (unsigned char)(i + j));
        }
    }

    for (size_t i = 256; i > 0; i--) {
        my_free(ptrs[i - 1]);
    }

    for (size_t i = 0; i < 256; i++) {
        sizes[i] = i + 1;
        ptrs[i] = my_malloc(sizes[i]);

        assert(ptrs[i] != NULL);
        assert((uintptr_t)ptrs[i] % alignof(max_align_t) == 0);

        unsigned char *bytes = ptrs[i];
        for (size_t j = 0; j < sizes[i]; j++) {
            bytes[j] = (unsigned char)(i + j);
        }
    }

    assert(my_heap_check());

    for (size_t i = 0; i < 256; i++) {
        unsigned char *bytes = ptrs[i];
        for (size_t j = 0; j < sizes[i]; j++) {
            assert(bytes[j] == (unsigned char)(i + j));
        }
    }

    for (size_t i = 0; i < 256; i++) {
        my_free(ptrs[i]);
    }

    expect_abort(double_free_case);
    expect_abort(interior_pointer_case);
    expect_abort(foreign_pointer_case);

    size_t large_size = 128U * 1024U;

    unsigned char *large_a = my_malloc(large_size);
    unsigned char *large_b = my_malloc(large_size);
    unsigned char *small = my_malloc(32);

    assert(large_a != NULL);
    assert(large_b != NULL);
    assert(small != NULL);
    assert(my_heap_check());

    large_a[0] = 0xA1;
    large_a[large_size - 1] = 0xA2;
    large_b[0] = 0xB1;
    large_b[large_size - 1] = 0xB2;

    assert(large_a[0] == 0xA1);
    assert(large_a[large_size - 1] == 0xA2);
    assert(large_b[0] == 0xB1);
    assert(large_b[large_size - 1] == 0xB2);

    my_free(small);
    my_free(large_b);
    my_free(large_a);
    assert(my_heap_check());

    void *a = my_malloc(1024);
    void *b = my_malloc(1024);
    void *c = my_malloc(1024);

    assert(a != NULL && b != NULL && c != NULL);
    size_t region_count_before = my_active_region_count();

    my_free(a);
    my_free(c);
    my_free(b);
    assert(my_heap_check());

    void *combined = my_malloc(3 * 1024);
    assert(combined == a);
    assert(my_active_region_count() == region_count_before);

    my_free(combined);
    assert(my_heap_check());

    assert(my_heap_check());
    my_destroy();
    assert(my_heap_check());

    assert(my_active_region_count() == 0);
    assert(my_active_mapped_bytes() == 0);

    puts("allocator tests passed");

    return 0;
}