// SPDX-License-Identifier: BSD-2-Clause
// xpc_make_serialization / xpc_create_from_serialization: the bytes and the object that comes back; Apple's and ours print the same.
#include <xpc/xpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void *xpc_make_serialization(xpc_object_t, size_t *);
extern xpc_object_t xpc_create_from_serialization(const void *, size_t);
extern char *xpc_copy_clean_description(xpc_object_t);

static void round(const char *w, xpc_object_t o)
{
	size_t n = 0;
	unsigned char *b = xpc_make_serialization(o, &n);
	printf("%s: %zu:", w, b ? n : 0);
	for (size_t i = 0; b && i < n; i++) printf(" %02x", b[i]);
	printf("\n");
	if (!b) return;
	xpc_object_t r = xpc_create_from_serialization(b, n);
	char *d = r ? xpc_copy_clean_description(r) : strdup("NULL");
	printf("  back: %s\n", d);
	free(d);
	// a cut copy and a changed magic do not come back
	printf("  cut: %s, bad magic: %s\n", xpc_create_from_serialization(b, n - 1) ? "object" : "NULL", (b[0] ^= 1, xpc_create_from_serialization(b, n)) ? "object" : "NULL");
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	round("int", xpc_int64_create(-5));
	round("uint", xpc_uint64_create(7));
	round("double", xpc_double_create(2.5));
	round("string", xpc_string_create("hello"));
	round("data", xpc_data_create("abc", 3));
	round("null", xpc_null_create());
	round("bool", xpc_bool_create(true));
	round("date", xpc_date_create(1234567890));
	unsigned char u[16] = { 1, 2, 3 }; round("uuid", xpc_uuid_create(u));
	xpc_object_t a = xpc_array_create(NULL, 0);
	xpc_array_append_value(a, xpc_int64_create(1)); xpc_array_append_value(a, xpc_string_create("two"));
	round("array", a);
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_value(d, "arr", a);
	round("dictionary", d);
	xpc_object_t withfd = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_fd(withfd, "fd", 1);
	round("dictionary with an fd", withfd);
	xpc_object_t cyc = xpc_dictionary_create(NULL, NULL, 0);
	printf("bad input: %s\n", xpc_create_from_serialization("short", 5) ? "object" : "NULL");
	return 0;
}
