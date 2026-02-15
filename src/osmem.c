// SPDX-License-Identifier: BSD-3-Clause

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "osmem.h"
#include "unistd.h"
#include "sys/mman.h"
#include "block_meta.h"

// slide-uri IIS
#define ALIGNMENT 8
#define ALIGN(size) (((size) + (ALIGNMENT-1)) & ~(ALIGNMENT-1))
#define BLOCK_SIZE ALIGN(sizeof(struct block_meta))
#define MMAP_THRESHOLD (128 * 1024)
#define PAGESIZE (4 * 1024)

struct block_meta *start;
struct block_meta *end;

int min(int a, int b)
{
	if (a < b)
		return a;
	return b;
}

struct block_meta *find_best_block(size_t size, size_t threshold)
{
	struct block_meta *curr = start;

	if (curr == NULL)
		return NULL;

	struct block_meta *best_block = NULL;
	size_t best_size = __INT32_MAX__;

	while (curr->next && curr->next->status != STATUS_MAPPED) {
		// MMAPED le am aruncat la coada
		if (curr->status == STATUS_FREE && curr->size >= size && curr->size < best_size) {
			best_block = curr;
			best_size = curr->size;
		}
		curr = curr->next;
	}
	if (size < threshold && best_block == NULL && curr->status == STATUS_FREE)
		// ultimul bloc e liber, dar nu are destul size
		return curr;

	if (best_block == NULL) {
		end = curr;
		// toate cele libere sunt prea mici
		return NULL;
	}
	best_block->size = best_size;
	return best_block;
}

void merge_free_blocks(void)
{	// pentru a preveni defragmentarea
	struct block_meta *curr;

	for (curr = start; curr && curr->next;) {
		if (curr->status == STATUS_FREE && curr->next->status == STATUS_FREE) {
			curr->size += curr->next->size + BLOCK_SIZE;
			curr->next = curr->next->next;
		} else {
			curr = curr->next;
		}
	}
}

void push_to_end(struct block_meta *block)
{
	if (end == NULL) {
		// block e primul block care a fost MMAPPED
		block->next = NULL;
		block->prev = NULL;
		return;
	}

	while (end->next)
		end = end->next;

	block->next = end->next;
	end->next = block;
	block->prev = end;
}

void split(struct block_meta *prealloc, size_t size)
{
	size_t free_size = prealloc->size - size;

	// daca blocul e prea mic, nu facem nimic
	if (free_size <= BLOCK_SIZE)
		return;

	struct block_meta *set_free = (void *)prealloc + size + BLOCK_SIZE;

	set_free->next = prealloc->next;
	set_free->prev = prealloc;
	set_free->size = free_size - BLOCK_SIZE;
	set_free->status = STATUS_FREE;

	if (prealloc->next)
		prealloc->next->prev = set_free;

	prealloc->next = set_free;
	prealloc->size = size;
}

void *alloc(size_t size, size_t threshold)
{
	struct block_meta *new_block;
	size_t alloc_size = ALIGN(size);

	if (alloc_size <= 0)
		return NULL;

	merge_free_blocks();
	struct block_meta *free = find_best_block(alloc_size, threshold);

	if (free == NULL) {
		if (alloc_size + BLOCK_SIZE >= threshold) {
			new_block = mmap(0, alloc_size + BLOCK_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
			DIE(new_block == MAP_FAILED, "mmap");
			new_block->status = STATUS_MAPPED;
			new_block->size = alloc_size;
		} else {
			if (start && start->status != STATUS_MAPPED) {
				new_block = sbrk(alloc_size + BLOCK_SIZE);
				DIE(new_block == MAP_FAILED, "sbrk");
				new_block->size = alloc_size;
				new_block->status = STATUS_ALLOC;
			} else {
				new_block = sbrk(MMAP_THRESHOLD);
				DIE(new_block == MAP_FAILED, "sbrk");
				new_block->size = MMAP_THRESHOLD - BLOCK_SIZE;
				new_block->status = STATUS_ALLOC;
			}
		}

		// aruncam MMAPED la coada
		push_to_end(new_block);

		split(new_block, alloc_size);

		if (start == NULL && new_block->status == STATUS_ALLOC)
			start = new_block;

		return ++new_block;
	}

	new_block = free;
	if (new_block->size > alloc_size + BLOCK_SIZE) { // daca e prea mare
		split(new_block, alloc_size);
		new_block->status = STATUS_ALLOC;
		return ++new_block;
	}

	if (new_block->size < alloc_size) { // daca e prea mic
		DIE(sbrk(ALIGN(alloc_size - new_block->size)) == MAP_FAILED, "sbrk");
		new_block->size = alloc_size;
	}
	new_block->status = STATUS_ALLOC;

	return ++new_block;
}


void *os_malloc(size_t size)
{
	return alloc(size, MMAP_THRESHOLD);
}

void os_free(void *ptr)
{
	if (ptr == NULL) // ne luam prank
		return;

	struct block_meta *to_free = ptr - BLOCK_SIZE;

	if (to_free->status == STATUS_FREE) // ne luam prank mai grav
		return;

	if (to_free->status == STATUS_ALLOC) {
		to_free->status = STATUS_FREE;
		return;
	}

	// ramane MAPPED, trebuie sa facem unmap la previous
	if (ptr == start + 1 && to_free->next == NULL) // e singurul bloc
		start = NULL;
	if (to_free->prev != NULL) // nu e primul bloc
		to_free->prev->next = to_free->next;
	if (to_free->next != NULL) // nu e ultimul bloc
		to_free->next->prev = to_free->prev;

	munmap(to_free, to_free->size + BLOCK_SIZE);
}

void *os_calloc(size_t nmemb, size_t size)
{
	void *ptr = alloc(nmemb * size, PAGESIZE);

	if (ptr == NULL)
		return NULL;

	memset(ptr, 0, nmemb * size);

	return ptr;
}

void *os_realloc(void *ptr, size_t size)
{
	// ptr == NULL -> malloc
	if (ptr == NULL)
		return os_malloc(size);

	// cineva nu stie sa faca free si pune realloc(ptr, 0)
	if (size == 0) {
		os_free(ptr);
		return NULL;
	}

	struct block_meta *old_block = ptr - BLOCK_SIZE;
	size_t alloc_size = ALIGN(size);

	if (old_block->status == STATUS_FREE)
		return NULL;

	if (old_block->status == STATUS_MAPPED) {
		// daca e MAPPED, trebuie sa dam unmap la blocul vechi si sa dam map la unul nou
		void *new_ptr = os_malloc(size);

		if (new_ptr == NULL)
			return NULL;

		memcpy(new_ptr, ptr, min(alloc_size, old_block->size));
		os_free(ptr);

		return new_ptr;
	}

	// size < old_size, deci doar trebuie sa dam split la bloc si free la rest
	if (old_block->size >= alloc_size) {
		if (old_block->size > alloc_size + BLOCK_SIZE)
			split(old_block, alloc_size);
		return ptr;
	}

	// poate avem noroc avem noroc si sunt cateva libere urmatoarele
	if (old_block->next && old_block->next->status == STATUS_FREE &&
		old_block->size + old_block->next->size + BLOCK_SIZE >= alloc_size) {
		merge_free_blocks();
		old_block->size += old_block->next->size + BLOCK_SIZE;
		old_block->next = old_block->next->next;
		if (old_block->next)
			old_block->next->prev = old_block;

		// daca am alocat prea mult
		if (old_block->size > alloc_size + BLOCK_SIZE)
			split(old_block, alloc_size);
		return ptr;
	}

	if (old_block->next == NULL) {
		// daca e ultimul bloc, putem sa-l extindem
		if (old_block->status == STATUS_ALLOC && old_block->size + alloc_size < MMAP_THRESHOLD) {
			DIE(sbrk(alloc_size - old_block->size) == MAP_FAILED, "sbrk");
			old_block->size = alloc_size;
			return ptr;
		}
	}

	void *new_ptr = os_malloc(size);

	if (new_ptr == NULL)
		return NULL;

	memcpy(new_ptr, ptr, min(size, old_block->size));
	os_free(ptr);

	return new_ptr;
}
