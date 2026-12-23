// SPDX-License-Identifier: BSD-2-Clause
// xpc_string_cache: a table of the strings that are alive, so that one text has one object.  Read in Apple's libxpc (macOS 26.7.2, decompiled: __xpc_string_cache_get_string,
// _xpc_string_cache_for_each, _xpc_string_cache_get_count) and measured with test/string_cache_test.c: a string is looked up by its text, its entry counts the
// lookups, the entry goes when the last reference of the string goes (Apple keeps a weak reference), for_each visits the entries by count, most first.
// The order of entries with the same count is the order of Apple's hash table: not reproduced.
#include "internal.h"
#include <dlfcn.h>

struct cache_entry { struct xpc_string_s *s; unsigned long hits; };
struct xpc_cache_s {
	XPC_HEADER;
	pthread_mutex_t lock;
	struct cache_entry *e;
	size_t n, cap, peak, total;
	char name[];
};
extern xpc_object_t xpc_string_create(const char *);
static void *(*retain_weak)(void *);
static pthread_once_t weak_once = PTHREAD_ONCE_INIT;
static void weak_init(void) { retain_weak = (void *(*)(void *))dlsym(RTLD_DEFAULT, "_os_object_retain_weak"); }

static struct xpc_cache_s *cache_of(xpc_object_t o) { return o && o->isa == XT(string_cache) ? (struct xpc_cache_s *)o : NULL; }
XPC_EXPORT xpc_object_t xpc_string_cache_create(const char *name)
{
	size_t len = strlen(name);
	if (len + 0x31 < len) xpc_api_misuse("Unreasonably large name");
	struct xpc_cache_s *c = xpc_alloc(XT(string_cache), sizeof *c + len + 1);
	pthread_mutexattr_t a;
	pthread_mutexattr_init(&a);
	pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&c->lock, &a);
	memcpy(c->name, name, len + 1);
	return (xpc_object_t)c;
}
void xpc_string_cache_dispose(xpc_object_t o)
{
	struct xpc_cache_s *c = (void *)o;
	for (size_t i = 0; i < c->n; i++) c->e[i].s->cache = NULL;	// the strings outlive their cache
	free(c->e);
	pthread_mutex_destroy(&c->lock);
}
XPC_EXPORT const char *xpc_string_cache_get_name(xpc_object_t o) { struct xpc_cache_s *c = cache_of(o); return c ? c->name : NULL; }
XPC_EXPORT size_t xpc_string_cache_get_count(xpc_object_t o)
{
	struct xpc_cache_s *c = cache_of(o);
	if (!c) return 0;
	pthread_mutex_lock(&c->lock);
	size_t n = c->n;
	pthread_mutex_unlock(&c->lock);
	return n;
}
// a retained string with this text: the one of the table while it lives, else a new one that is put in the table
XPC_EXPORT xpc_object_t xpc_string_create_cached(const char *text, xpc_object_t cache)
{
	struct xpc_cache_s *c = cache_of(cache);
	if (!c) return NULL;
	pthread_mutex_lock(&c->lock);
	xpc_object_t r = NULL;
	for (size_t i = 0; i < c->n && !r; i++) {
		if (strcmp(c->e[i].s->s, text)) continue;
		c->e[i].hits++;
		pthread_once(&weak_once, weak_init);
		r = retain_weak ? (xpc_object_t)retain_weak(c->e[i].s) : xpc_retain((xpc_object_t)c->e[i].s);
		if (!r) { c->e[i] = c->e[--c->n]; i--; }	// the string is on its way out: its entry goes
	}
	if (!r) {
		struct xpc_string_s *s = (void *)xpc_string_create(text);
		s->cache = c;
		if (c->n == c->cap) {
			c->cap = c->cap ? c->cap * 2 : 8;
			c->e = realloc(c->e, c->cap * sizeof *c->e);
			if (!c->e) abort();
		}
		c->e[c->n++] = (struct cache_entry){ s, 1 };
		if (c->n > c->peak) c->peak = c->n;
		c->total++;
		r = (xpc_object_t)s;
	}
	pthread_mutex_unlock(&c->lock);
	return r;
}
void xpc_string_cache_forget(struct xpc_string_s *s)
{
	struct xpc_cache_s *c = s->cache;
	if (!c) return;
	pthread_mutex_lock(&c->lock);
	for (size_t i = 0; i < c->n; i++)
		if (c->e[i].s == s) { c->e[i] = c->e[--c->n]; break; }
	pthread_mutex_unlock(&c->lock);
}
static int by_hits(const void *a, const void *b)
{
	const struct cache_entry *x = a, *y = b;
	return x->hits < y->hits ? 1 : x->hits > y->hits ? -1 : 0;
}
XPC_EXPORT void xpc_string_cache_for_each(xpc_object_t cache, bool (^f)(xpc_object_t, unsigned long))
{
	struct xpc_cache_s *c = cache_of(cache);
	if (!c) return;
	pthread_mutex_lock(&c->lock);
	size_t n = c->n;
	struct cache_entry *copy = malloc((n ? n : 1) * sizeof *copy);
	for (size_t i = 0; i < n; i++) { copy[i] = c->e[i]; xpc_retain((xpc_object_t)copy[i].s); }
	pthread_mutex_unlock(&c->lock);
	qsort(copy, n, sizeof *copy, by_hits);
	size_t i = 0;
	for (; i < n; i++) if (!f((xpc_object_t)copy[i].s, copy[i].hits)) { i++; break; }
	for (size_t j = 0; j < n; j++) xpc_release((xpc_object_t)copy[j].s);
	free(copy);
}
XPC_EXPORT void xpc_dictionary_set_value_with_key_string_cache(xpc_object_t d, const char *key, xpc_object_t value, xpc_object_t cache)
{
	if (cache && cache->isa != XT(string_cache)) {
		char buf[256];
		snprintf(buf, sizeof buf, "Given object not of required type. Given: %s, required: %s", xpc_type_get_name(cache->isa), xpc_type_get_name(XT(string_cache)));
		xpc_api_misuse(buf);
	}
	if (!cache || !value || !key) { xpc_dictionary_set_value(d, key, value); return; }
	if (!d || (d->isa != XT(dictionary) && d->isa != XT(error))) { xpc_dictionary_set_value(d, key, value); return; }
	dict_put_owned_keyobj((struct xpc_dict_s *)d, xpc_string_create_cached(key, cache), xpc_retain(value));
}
