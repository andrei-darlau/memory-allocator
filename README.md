# Custom Memory Allocator (`malloc`, `calloc`, `realloc`, `free`)

This project is my implementation of a minimalistic memory allocator for Linux, following the constraints and goals from the Operating Systems assignment.  
I wanted to fully understand how memory management works under the hood — especially how real allocators combine `brk()`/`sbrk()` with `mmap()`, how fragmentation happens, and how block metadata is managed — so this allocator is built from scratch without relying on the system `malloc`.

---

# 📌 Overview

The allocator provides custom implementations of:

- `os_malloc(size_t size)`
- `os_calloc(size_t nmemb, size_t size)`
- `os_realloc(void *ptr, size_t size)`
- `os_free(void *ptr)`

Internally, it manages memory using:

- `sbrk()` for small/medium blocks  
- `mmap()` for large blocks  
- block metadata stored in a doubly linked list  
- block coalescing  
- block splitting  
- 8-byte alignment for both metadata and payload  
- heap preallocation (128 KB) on first use  

---

# 🧠 Key Concepts Implemented

## ✔ Memory Alignment

All allocated regions — including `struct block_meta` and payload — are aligned to **8 bytes**, which is required by 64-bit architectures.

```
#define ALIGNMENT 8
#define ALIGN(size) (((size) + (ALIGNMENT-1)) & ~(ALIGNMENT-1))
```

## ✔ Block Metadata

Every block starts with:

```c
struct block_meta {
    size_t size;
    int status;
    struct block_meta *prev;
    struct block_meta *next;
};
```

Returned pointers point to the payload (right after the metadata).

## ✔ Block Splitting

If a free block is significantly larger than needed, it is split:

- the first part satisfies the allocation  
- the remaining part becomes a new free block  
- split only happens if the remaining space can fit *another* aligned block  

## ✔ Block Coalescing

Before searching for a block, adjacent free blocks are merged to reduce external fragmentation.  
Coalescing is also used during `os_realloc` if the allocator tries to expand the block in place.

## ✔ Best-fit Search

The allocator searches for the smallest free block that can satisfy the request.  
This reduces internal fragmentation and future splits.

## ✔ Heap Preallocation

On the first small allocation, the allocator preallocates `128 KB` at once using `sbrk()`.  
Later allocations immediately reuse space from that region.

## ✔ `sbrk()` vs `mmap()`

- Blocks **≥ 128 KB** → `mmap()`  
- Smaller blocks → `sbrk()`  

Freed `mmap()` blocks are returned to the OS via `munmap()`.  
Freed `sbrk()` blocks are kept for reuse — the heap is *not* shrunk.