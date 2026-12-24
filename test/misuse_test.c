// SPDX-License-Identifier: BSD-2-Clause
// What the getters and setters do with NULL and with an object of another type: a value, or the end of the process.  Each call runs in a forked
// child; run with Apple's libxpc and with ours, the output must be identical (test/run-mac.sh).
#include <xpc/xpc.h>
#include <math.h>
extern void *xpc_dictionary_get_pointer(xpc_object_t, const char *);
extern mach_port_t xpc_dictionary_copy_mach_send(xpc_object_t, const char *);
extern mach_port_t xpc_dictionary_extract_mach_recv(xpc_object_t, const char *);
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static xpc_object_t o;	// the argument of the round
#define CALL(expr) do { fflush(stdout); pid_t p = fork(); if (!p) { alarm(10); long long v = (long long)(expr); printf("%s: %lld ", #expr, v); fflush(stdout); _exit(0); } \
	int st; waitpid(p, &st, 0); if (WIFSIGNALED(st)) printf("%s: signal %d\n", #expr, WTERMSIG(st)); else printf("\n"); } while (0)
#define VOID(expr) CALL((expr, 0))

int main(void)
{
	xpc_object_t others[] = { NULL, xpc_int64_create(5), xpc_dictionary_create(NULL, NULL, 0), xpc_array_create(NULL, 0) };
	const char *names[] = { "NULL", "int64", "dictionary", "array" };
	static const uint8_t u[16];
	for (int i = 0; i < 4; i++) {
		o = others[i];
		printf("-- o is %s\n", names[i]);
		CALL(xpc_dictionary_get_bool(o, "k"));
		CALL(xpc_dictionary_get_int64(o, "k"));
		CALL(xpc_dictionary_get_uint64(o, "k"));
		CALL(xpc_dictionary_get_double(o, "k"));
		CALL(xpc_dictionary_get_date(o, "k"));
		CALL(xpc_dictionary_get_string(o, "k"));
		CALL(xpc_dictionary_get_data(o, "k", NULL));
		CALL(xpc_dictionary_get_uuid(o, "k"));
		CALL(xpc_dictionary_get_value(o, "k"));
		CALL(xpc_dictionary_get_array(o, "k"));
		CALL(xpc_dictionary_get_dictionary(o, "k"));
		CALL(xpc_dictionary_dup_fd(o, "k"));
		CALL(xpc_dictionary_get_count(o));
		CALL(xpc_dictionary_apply(o, ^(const char *k, xpc_object_t x) { return (bool)true; }));
		CALL(xpc_dictionary_get_remote_connection(o));
		CALL(xpc_dictionary_create_reply(o));
		CALL(xpc_dictionary_create_connection(o, "k"));
		VOID(xpc_dictionary_set_value(o, "k", NULL));
		VOID(xpc_dictionary_set_bool(o, "k", true));
		VOID(xpc_dictionary_set_int64(o, "k", 1));
		VOID(xpc_dictionary_set_uint64(o, "k", 1));
		VOID(xpc_dictionary_set_double(o, "k", 1));
		VOID(xpc_dictionary_set_date(o, "k", 1));
		VOID(xpc_dictionary_set_string(o, "k", "s"));
		VOID(xpc_dictionary_set_data(o, "k", "s", 1));
		VOID(xpc_dictionary_set_uuid(o, "k", u));
		VOID(xpc_dictionary_set_fd(o, "k", 1));
		CALL(xpc_array_get_count(o));
		CALL(xpc_array_get_bool(o, 0));
		CALL(xpc_array_get_int64(o, 0));
		CALL(xpc_array_get_uint64(o, 0));
		CALL(xpc_array_get_double(o, 0));
		CALL(xpc_array_get_date(o, 0));
		CALL(xpc_array_get_string(o, 0));
		CALL(xpc_array_get_data(o, 0, NULL));
		CALL(xpc_array_get_uuid(o, 0));
		CALL(xpc_array_get_value(o, 0));
		CALL(xpc_array_get_array(o, 0));
		CALL(xpc_array_get_dictionary(o, 0));
		CALL(xpc_array_dup_fd(o, 0));
		CALL(xpc_array_apply(o, ^(size_t k, xpc_object_t x) { return (bool)true; }));
		VOID(xpc_array_append_value(o, NULL));
		VOID(xpc_array_set_int64(o, XPC_ARRAY_APPEND, 1));
		VOID(xpc_array_set_string(o, XPC_ARRAY_APPEND, "s"));
		CALL(xpc_bool_get_value(o));
		CALL(xpc_int64_get_value(o));
		CALL(xpc_uint64_get_value(o));
		CALL(xpc_double_get_value(o));
		CALL(xpc_date_get_value(o));
		CALL(xpc_string_get_length(o));
		CALL(xpc_string_get_string_ptr(o));
		CALL(xpc_data_get_length(o));
		CALL(xpc_data_get_bytes_ptr(o));
		CALL(xpc_data_get_bytes(o, (char[4]){ 0 }, 0, 4));
		CALL(xpc_uuid_get_bytes(o));
		CALL(xpc_fd_dup(o));
		CALL(xpc_get_type(o) != 0);
		CALL(xpc_hash(o) != 0);
		CALL(xpc_equal(o, o));
		CALL(xpc_copy(o) != 0);
		CALL(xpc_copy_description(o) != 0);
		CALL(xpc_dictionary_get_pointer(o, "k") != 0);
		CALL(xpc_dictionary_copy_mach_send(o, "k"));
		CALL(xpc_dictionary_extract_mach_recv(o, "k"));
		CALL(isnan(xpc_dictionary_get_double(o, "missing")));
		CALL(isnan(xpc_array_get_double(o, 0)));
		VOID(xpc_retain(o));
		VOID(xpc_release(o));
	}
	printf("-- an array element of another type\n");
	o = xpc_array_create(NULL, 0); xpc_array_set_string(o, XPC_ARRAY_APPEND, "s");
	CALL(isnan(xpc_array_get_double(o, 0)));
	CALL(xpc_array_get_int64(o, 0));
	CALL(xpc_equal(NULL, o));
	CALL(xpc_equal(o, NULL));
	return 0;
}
