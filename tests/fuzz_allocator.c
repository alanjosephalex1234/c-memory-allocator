#include "allocator.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

typedef struct {
    void *ptr;
    size_t size;
    unsigned char fill_byte;
} live_allocation;

static uint64_t rng_state = UINT64_C(0xC0FFEE1234);

static uint64_t next_random(void)
{
    uint64_t value = rng_state;

    value ^= value >> 12;
    value ^= value << 25;
    value ^= value >> 27;

    rng_state = value;
    return value * UINT64_C(2685821657736338717);
}

#define SLOT_COUNT 128
#define OPERATION_COUNT 25000

static void fill_allocation(const live_allocation *entry)
{
    unsigned char *bytes = entry->ptr;
    for (size_t i = 0; i < entry->size; i++) {
        bytes[i] = entry->fill_byte;
    }
}

static void verify_allocation(const live_allocation *entry)
{
    const unsigned char *bytes = entry->ptr;
    for (size_t i = 0; i < entry->size; i++) {
        assert(bytes[i] == entry->fill_byte);
    }
}

static size_t random_size(void)
{
    uint64_t category = next_random() % 100U;

    if (category < 60U) {
        return 1U + (size_t)(next_random() % 64U);
    }

    if (category < 95U) {
        return 65U + (size_t)(next_random() % 4032U);
    }

    return 65537U + (size_t)(next_random() % 131072U);
}

int main(int argc, char *argv[])
{

    uint64_t seed = UINT64_C(0xC0FFEE1234);

    if (argc > 2) {
        fprintf(stderr, "usage: %s [seed]\n", argv[0]);
        return 2;
    }

    if (argc == 2) {
        char *end = NULL;
        errno = 0;
        unsigned long long parsed = strtoull(argv[1], &end, 0);

        if (errno != 0 || end == argv[1] || *end != '\0' || parsed == 0) {
            fprintf(stderr, "invalid seed\n");
            return 2;
        }

        seed = (uint64_t)parsed;
    }

    rng_state = seed;
    printf("fuzzer seed: %llu\n", (unsigned long long)seed);

    live_allocation slots[SLOT_COUNT] = {0};

    for (size_t operation = 0; operation < OPERATION_COUNT; operation++) {
        size_t slot_index = (size_t)(next_random() % SLOT_COUNT);
        uint64_t action = next_random() % 100U;
        live_allocation *entry = &slots[slot_index];

        if (action < 30U && entry->ptr == NULL) {
            size_t requested_size = random_size();
            void *ptr = my_malloc(requested_size);

            if (ptr != NULL) {
                entry->ptr = ptr;
                entry->size = requested_size;
                entry->fill_byte = (unsigned char)next_random();
                fill_allocation(entry);
            }
        }
        else if (action < 50U && entry->ptr == NULL) {
            size_t requested_size = random_size();
            void *ptr = my_calloc(1, requested_size);

            if (ptr != NULL) {
                unsigned char *bytes = ptr;
                for (size_t i = 0; i < requested_size; i++) {
                    assert(bytes[i] == 0);
                }

                entry->ptr = ptr;
                entry->size = requested_size;
                entry->fill_byte = (unsigned char)next_random();
                fill_allocation(entry);
            }
        }
        else if (action < 75U) {
            size_t old_size = entry->size;
            unsigned char old_fill = entry->fill_byte;

            if (entry->ptr != NULL) {
                verify_allocation(entry);
            }

            size_t new_size = random_size();
            void *new_ptr = my_realloc(entry->ptr, new_size);

            if (new_ptr != NULL) {
                size_t preserved_size =
                    (old_size < new_size) ? old_size : new_size;
                const unsigned char *bytes = new_ptr;

                for (size_t i = 0; i < preserved_size; i++) {
                    assert(bytes[i] == old_fill);
                }

                entry->ptr = new_ptr;
                entry->size = new_size;
                entry->fill_byte = (unsigned char)next_random();
                fill_allocation(entry);
            } else if (entry->ptr != NULL) {
                verify_allocation(entry);
            }
        }
        else if (action >= 75U && entry->ptr != NULL) {
            verify_allocation(entry);
            my_free(entry->ptr);

            entry->ptr = NULL;
            entry->size = 0;
            entry->fill_byte = 0;
        }
        if (operation % 256U == 0U) {
            assert(my_heap_check());
        }
    }

    for (size_t i = 0; i < SLOT_COUNT; i++) {
        if (slots[i].ptr != NULL) {
            verify_allocation(&slots[i]);
            my_free(slots[i].ptr);
        }
    }

    size_t bytes_before_churn = my_active_mapped_bytes();

    for (size_t i = 0; i < 10000; i++) {
        void *ptr = my_malloc(128);
        assert(ptr != NULL);
        my_free(ptr);
    }

    assert(my_heap_check());
    assert(my_active_mapped_bytes() == bytes_before_churn);

    assert(my_heap_check());
    my_destroy();
    assert(my_heap_check());
    assert(my_active_region_count() == 0);
    assert(my_active_mapped_bytes() == 0);

    printf("fuzzer passed: %d operations\n", OPERATION_COUNT);

    return 0;
}