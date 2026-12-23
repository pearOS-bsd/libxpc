// SPDX-License-Identifier: BSD-2-Clause
// __xpc_vtables, the table of the types: for each of the 30 entries the wire id, the name, which operations it has and the size of the object, and what
// copy, equal and hash (called through the table) give for a sample of each type.  Apple's and ours print the same.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <xpc/xpc.h>

typedef xpc_object_t (*copy_fn)(xpc_object_t);
typedef _Bool (*equal_fn)(xpc_object_t, xpc_object_t);
typedef size_t (*hash_fn)(xpc_object_t);
static const char *const cols[] = { "copy", "equal", "hash", "short", "desc", "debug_desc", "debug", "serialize", "deserialize", "wire_length", "dispose" };

int main(void)
{
	xpc_release(xpc_null_create());
	void **t = dlsym(RTLD_DEFAULT, "_xpc_vtables");
	if (!t) { printf("no table\n"); return 1; }
	for (int i = 0; i < 30; i++) {
		void **e = t + i * 20;
		printf("[%d] id %llx name <%s> size %llx has", i, (unsigned long long)e[0], (const char *)e[1], (unsigned long long)e[13]);
		for (int c = 0; c < 11; c++) if (e[2 + c]) printf(" %s", cols[c]);
		int rest = 0;
		for (int k = 14; k < 20; k++) rest |= e[k] != 0;
		printf(" rest %d\n", rest);
	}
	// a sample of each type that can be made without anything else
	uuid_t u = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	xpc_object_t arr = xpc_array_create(NULL, 0);
	xpc_array_append_value(arr, xpc_int64_create(1));
	xpc_object_t dict = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(dict, "k", "v");
	struct { const char *n; int idx; xpc_object_t a, b; } s[] = {
		{ "null", 1, xpc_null_create(), xpc_null_create() },
		{ "bool true", 2, xpc_bool_create(true), xpc_bool_create(true) },
		{ "bool false", 2, xpc_bool_create(false), xpc_bool_create(true) },
		{ "int64", 3, xpc_int64_create(-5), xpc_int64_create(-5) },
		{ "int64 other", 3, xpc_int64_create(-5), xpc_int64_create(6) },
		{ "uint64", 4, xpc_uint64_create(7), xpc_uint64_create(7) },
		{ "double", 5, xpc_double_create(1.5), xpc_double_create(1.5) },
		{ "date", 7, xpc_date_create(99), xpc_date_create(99) },
		{ "data", 8, xpc_data_create("abcde", 5), xpc_data_create("abcde", 5) },
		{ "data other", 8, xpc_data_create("abcde", 5), xpc_data_create("abcdf", 5) },
		{ "string", 9, xpc_string_create("hello"), xpc_string_create("hello") },
		{ "string other", 9, xpc_string_create("hello"), xpc_string_create("hellp") },
		{ "uuid", 10, xpc_uuid_create(u), xpc_uuid_create(u) },
		{ "array", 14, arr, arr },
		{ "dictionary", 15, dict, dict },
	};
	for (size_t i = 0; i < sizeof s / sizeof *s; i++) {
		void **e = t + s[i].idx * 20;
		xpc_object_t c = ((copy_fn)e[2])(s[i].a);
		printf("%s: copy equal %d table-equal %d hash == xpc_hash %d hash stable %d\n", s[i].n, xpc_equal(c, s[i].a), ((equal_fn)e[3])(s[i].a, s[i].b),
		    ((hash_fn)e[4])(s[i].a) == xpc_hash(s[i].a), ((hash_fn)e[4])(s[i].a) == ((hash_fn)e[4])(s[i].b));
	}
	return 0;
}
