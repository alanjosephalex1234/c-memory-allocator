# C Memory Allocator

## Overview

This project implements a custom C memory allocator that gets regions from Linux with `mmap` and divides them into aligned blocks for allocations.

## Allocation strategy

`my_malloc` uses first-fit: it scans regions and their blocks in order, then uses the first free block large enough for the request. Large free blocks are split when the remainder can hold another valid block.

## Memory Layout

```text
mapped region:
[region metadata][alignment padding][block][block]...

block:
[header + padding][payload][footer + padding]
```

## API contracts

- `my_malloc(0)` returns `NULL`.
- `my_free(NULL)` does nothing.
- `my_calloc` checks multiplication overflow and zeros the requested bytes.
- `my_realloc(NULL, size)` behaves like `my_malloc(size)`.
- `my_realloc(ptr, 0)` frees `ptr` and returns `NULL`.
- If a nonzero `my_realloc` request fails, the original allocation remains valid.
- Invalid, interior, and already-freed pointers passed to `my-free` abort.
- `my_destroy` unmaps all regions. `my_heap_check` returns nonzero when the heap is valid.

## Build and test

```sh
make
make test
make san
make clean
```

## Test results

- `make test`: passed.
- `make san`: passed with AddressSanitizer, UBSan, and LeakSanitizer.
- Fuzzer: 25,000 operations; seed `828927513140`.
- Fixed-size churn: 10,000 allocation/free cycles with no increase in mapped bytes.