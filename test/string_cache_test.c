// SPDX-License-Identifier: BSD-2-Clause
// xpc_string_cache: one object per text while it lives, the count of lookups, the end of an entry; Apple's and ours print the same.  Entries with the same count
// come in the order of Apple's hash table, so the strings here have different counts.
#include <xpc/xpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
typedef xpc_object_t cache_t;
extern cache_t xpc_string_cache_create(const char *);
extern xpc_object_t xpc_string_create_cached(const char *, cache_t);
extern size_t xpc_string_cache_get_count(cache_t);
extern const char *xpc_string_cache_get_name(cache_t);
extern void xpc_string_cache_for_each(cache_t, bool (^)(xpc_object_t, unsigned long));
extern void xpc_dictionary_set_value_with_key_string_cache(xpc_object_t, const char *, xpc_object_t, xpc_object_t);
extern char *xpc_copy_clean_description(xpc_object_t);

static void list(cache_t c)
{
	xpc_string_cache_for_each(c, ^bool(xpc_object_t s, unsigned long n) { printf("  entry %s %lu\n", xpc_string_get_string_ptr(s), n); return true; });
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	cache_t c = xpc_string_cache_create("test-cache");
	printf("type %s name %s count %zu\n", xpc_type_get_name(xpc_get_type(c)), xpc_string_cache_get_name(c), xpc_string_cache_get_count(c));
	xpc_object_t z = xpc_string_create_cached("zeta", c), z2 = xpc_string_create_cached("zeta", c), z3 = xpc_string_create_cached("zeta", c);
	xpc_object_t a = xpc_string_create_cached("alpha", c), a2 = xpc_string_create_cached("alpha", c);
	xpc_object_t b = xpc_string_create_cached("beta", c);
	printf("same %d %d %d, count %zu, type %s\n", z == z2, z == z3, a == a2, xpc_string_cache_get_count(c), xpc_type_get_name(xpc_get_type(z)));
	list(c);
	char *d = xpc_copy_clean_description(a); printf("clean: %s\n", d); free(d);
	d = xpc_copy_description(a); printf("has the cache in its description: %d\n", strstr(d, "string cache = 0x0") == NULL); free(d);
	xpc_release(a); printf("one reference of alpha left: count %zu\n", xpc_string_cache_get_count(c));
	xpc_release(a2); printf("alpha gone: count %zu\n", xpc_string_cache_get_count(c));
	xpc_release(b); list(c);
	xpc_object_t again = xpc_string_create_cached("alpha", c);
	printf("alpha again: count %zu\n", xpc_string_cache_get_count(c));
	list(c);
	xpc_string_cache_for_each(c, ^bool(xpc_object_t s, unsigned long n) { printf("  stopped after %s\n", xpc_string_get_string_ptr(s)); return false; });
	printf("name of a string %p, count of a string %zu, create_cached on a string %p\n", (void *)xpc_string_cache_get_name(z), xpc_string_cache_get_count(z), (void *)xpc_string_create_cached("x", z));
	xpc_object_t dict = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_value_with_key_string_cache(dict, "key", xpc_int64_create(5), c);
	xpc_dictionary_set_value_with_key_string_cache(dict, "key2", xpc_int64_create(6), NULL);
	printf("dictionary: %lld %lld %zu\n", (long long)xpc_dictionary_get_int64(dict, "key"), (long long)xpc_dictionary_get_int64(dict, "key2"), xpc_dictionary_get_count(dict));
	pid_t p = fork();
	if (p == 0) { freopen("/dev/null", "w", stderr); xpc_dictionary_set_value_with_key_string_cache(dict, "key3", xpc_int64_create(7), z); _exit(0); }
	int st = 0; waitpid(p, &st, 0); printf("a string for the cache: %s\n", WIFSIGNALED(st) ? "signal" : "returned");
	return 0;
}
