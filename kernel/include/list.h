// Doubly linked lists that live inside the things they link.
#pragma once
#include "types.h"

struct list { struct list *next, *prev; };
#define LIST_INIT(l) { &(l), &(l) }

static inline void list_init(struct list *l) { l->next = l->prev = l; }
static inline bool list_empty(const struct list *l) { return l->next == l; }
static inline void list_insert(struct list *n, struct list *prev, struct list *next)
{
	next->prev = n;
	n->next = next;
	n->prev = prev;
	prev->next = n;
}
static inline void list_add(struct list *l, struct list *n) { list_insert(n, l, l->next); }
static inline void list_add_tail(struct list *l, struct list *n) { list_insert(n, l->prev, l); }
static inline void list_del(struct list *n)
{
	n->next->prev = n->prev;
	n->prev->next = n->next;
	n->next = n->prev = n;                    // deleting twice does no harm
}

#define list_entry(p, type, member) container_of(p, type, member)
#define list_first(l, type, member) list_entry((l)->next, type, member)
#define list_for(pos, l, member) \
	for (pos = list_entry((l)->next, __typeof__(*pos), member); &pos->member != (l); \
	     pos = list_entry(pos->member.next, __typeof__(*pos), member))
#define list_for_safe(pos, tmp, l, member) \
	for (pos = list_entry((l)->next, __typeof__(*pos), member), \
	     tmp = list_entry(pos->member.next, __typeof__(*pos), member); &pos->member != (l); \
	     pos = tmp, tmp = list_entry(tmp->member.next, __typeof__(*tmp), member))
