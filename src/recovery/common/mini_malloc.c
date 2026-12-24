// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal heap allocator for the RAM-loaded R1869Y recovery platform.
 *
 * The recovery platform is single-threaded and only needs a small, bounded
 * heap: first-fit allocation over an implicit block list with boundary tags
 * provides malloc/calloc/realloc/free/memalign without dlmalloc's size.
 */
#include <malloc.h>
#include <string.h>
#include <asm/global_data.h>

DECLARE_GLOBAL_DATA_PTR;

#define HDR_SIZE	16
#define MIN_BLOCK	24
#define HEAP_ALIGN	8

struct blk {
	u32 size;	/* total block size including this header */
	u32 prev_size;	/* previous block total size (0 for first) */
	u32 used;	/* 1 if allocated */
	u32 pad;
};

static u32 heap_start;
static u32 heap_end;

static inline u32 align_up(u32 x, u32 a)
{
	return (x + a - 1) & ~(a - 1);
}

static inline struct blk *blk_at(u32 addr)
{
	return (struct blk *)addr;
}

static inline struct blk *blk_next(struct blk *b)
{
	return blk_at((u32)b + b->size);
}

int initf_malloc(void)
{
#if CONFIG_IS_ENABLED(SYS_MALLOC_F)
	gd->malloc_limit = CONFIG_VAL(SYS_MALLOC_F_LEN);
	gd->malloc_ptr = 0;
#endif
	return 0;
}

void mem_malloc_init(ulong start, ulong size)
{
	u32 base = (u32)start;
	u32 end = base + (u32)size;
	struct blk *b;

	heap_start = 0;
	heap_end = 0;
	if (!size)
		return;

#if CONFIG_IS_ENABLED(SYS_MALLOC_CLEAR_ON_INIT)
	memset((void *)(ulong)base, 0, size);
#endif
	base = align_up(base, HEAP_ALIGN);
	end &= ~(HEAP_ALIGN - 1);
	if (end < base + HDR_SIZE + HEAP_ALIGN)
		return;

	b = blk_at(base);
	b->size = end - base;
	b->prev_size = 0;
	b->used = 0;
	b->pad = 0;
	heap_start = base;
	heap_end = end;
}

static void *alloc_aligned(size_t alignment, size_t size)
{
	u32 align = (u32)alignment;
	u32 need, baddr;

#if CONFIG_IS_ENABLED(SYS_MALLOC_F)
	if (!(gd->flags & GD_FLG_FULL_MALLOC_INIT))
		return memalign_simple(alignment, size);
#endif
	if (!heap_start || size > 0x7ffff000UL)
		return NULL;
	if (align < HEAP_ALIGN)
		align = HEAP_ALIGN;
	/* Callers only pass powers of two; round up defensively. */
	{
		u32 a = HEAP_ALIGN;

		while (a < align && a < 0x40000000UL)
			a <<= 1;
		align = a;
	}

	need = align_up((u32)size, HEAP_ALIGN) + HDR_SIZE;
	if (need < HDR_SIZE + HEAP_ALIGN)
		need = HDR_SIZE + HEAP_ALIGN;

	for (baddr = heap_start; baddr < heap_end; ) {
		struct blk *b = blk_at(baddr);
		u32 next = baddr + b->size;

		if (!b->size || next > heap_end)
			return NULL;
		if (!b->used) {
			u32 old_size = b->size;
			u32 old_prev = b->prev_size;
			u32 user = align_up(baddr + HDR_SIZE, align);
			u32 lead = user - (baddr + HDR_SIZE);
			u32 total;

			if (lead && lead < HDR_SIZE) {
				user += align;
				lead += align;
			}
			total = lead + need;
			if (total <= old_size) {
				struct blk *h = blk_at(baddr + lead);
				u32 tail = old_size - total;

				if (lead) {
					struct blk *l = b;

					l->size = lead;
					l->prev_size = old_prev;
					l->used = 0;
					l->pad = 0;
					h->prev_size = lead;
				} else {
					h->prev_size = old_prev;
				}
				if (tail >= MIN_BLOCK) {
					struct blk *t = blk_at((u32)h + need);

					h->size = need;
					h->used = 1;
					h->pad = 0;
					t->size = tail;
					t->prev_size = need;
					t->used = 0;
					t->pad = 0;
					if ((u32)t + tail < heap_end)
						blk_next(t)->prev_size = tail;
				} else {
					h->size = need + tail;
					h->used = 1;
					h->pad = 0;
					if (next < heap_end)
						blk_at(next)->prev_size = h->size;
				}
				return h + 1;
			}
		}
		baddr = next;
	}
	return NULL;
}

void *malloc(size_t size)
{
	return alloc_aligned(HEAP_ALIGN, size);
}

void *memalign(size_t alignment, size_t size)
{
	return alloc_aligned(alignment, size);
}

void *calloc(size_t nmemb, size_t size)
{
	size_t total;
	void *p;

	if (!nmemb || !size)
		return malloc(0);
	if (nmemb > (size_t)-1 / size)
		return NULL;
	total = nmemb * size;
	p = malloc(total);
	if (p)
		memset(p, 0, total);
	return p;
}

void free(void *ptr)
{
	struct blk *h;
	u32 after;

#if CONFIG_IS_ENABLED(SYS_MALLOC_F)
	if (!(gd->flags & GD_FLG_FULL_MALLOC_INIT))
		return;
#endif
	if (!ptr)
		return;
	h = (struct blk *)ptr - 1;
	if ((u32)h < heap_start || (u32)h >= heap_end || !h->used)
		return;

	h->used = 0;
	after = (u32)h + h->size;
	if (after < heap_end) {
		struct blk *n = blk_at(after);

		if (!n->used) {
			h->size += n->size;
			after = (u32)h + h->size;
		}
	}
	if (h->prev_size) {
		struct blk *p = blk_at((u32)h - h->prev_size);

		if ((u32)p >= heap_start && (u32)p < heap_end && !p->used) {
			p->size += h->size;
			h = p;
			after = (u32)h + h->size;
		}
	}
	if (after < heap_end)
		blk_at(after)->prev_size = h->size;
}

void *realloc(void *ptr, size_t size)
{
	struct blk *h;
	size_t old;
	void *np;

	if (!ptr)
		return malloc(size);
	if (!size) {
		free(ptr);
		return NULL;
	}
	h = (struct blk *)ptr - 1;
	if ((u32)h < heap_start || (u32)h >= heap_end || !h->used)
		return NULL;
	old = h->size - HDR_SIZE;
	if (old >= size)
		return ptr;
	np = malloc(size);
	if (!np)
		return NULL;
	memcpy(np, ptr, old);
	free(ptr);
	return np;
}
