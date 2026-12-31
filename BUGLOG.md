# Heap Checker Rejected a Valid Free Block

## What 

`my_malloc(32)` succeeded but the following `my_heap_check()` returned false.

## Why

The `else if` for allocated blocks was attached to the inner free-block check. A valid free block with `requested_size == 0` was therefore rejected.

## How

Separated the free-block and allocated-block checks into distinct branches. The regression is the allocation-then-heap-check case; it now passas in `make test` and `make san`.