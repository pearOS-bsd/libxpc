// xpc_pipe_create by name: the pipe of a connection listener of the system (containermanagerd) answers a request of Apple's library and must answer one of ours.
// Needs the 'w00t' handshake of the pipe (found with lldb on Apple's mach_msg2 calls, docs/development/LIBXPC.md); without it the daemon drops the request.
#include <xpc/xpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern void *xpc_pipe_create(const char *, uint64_t);
extern int xpc_pipe_routine(void *, xpc_object_t, xpc_object_t *);

static void show(xpc_object_t o, int depth)
{
	xpc_object_t t = (xpc_object_t)xpc_get_type(o);
	if (t == XPC_TYPE_DICTIONARY) {
		xpc_dictionary_apply(o, ^bool(const char *k, xpc_object_t v) {
			printf("%*s%s:", depth * 2, "", k);
			if (xpc_get_type(v) == XPC_TYPE_DICTIONARY) { printf("\n"); show(v, depth + 1); }
			else if (xpc_get_type(v) == XPC_TYPE_UINT64) printf(" uint64 %llu\n", xpc_uint64_get_value(v));
			else if (xpc_get_type(v) == XPC_TYPE_BOOL) printf(" bool %d\n", xpc_bool_get_value(v));
			else printf(" other\n");
			return true;
		});
	}
}

int main(int argc, char **argv)
{
	const char *name = argc > 1 ? argv[1] : "com.apple.containermanagerd";
	void *p = xpc_pipe_create(name, 0);
	printf("pipe %s\n", p ? "created" : "NULL");
	if (!p) return 0;
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0), r = NULL;
	xpc_dictionary_set_uint64(m, "type", 1);
	xpc_dictionary_set_string(m, "name", "x");
	int rc = xpc_pipe_routine(p, m, &r);
	printf("rc %d reply %s\n", rc, r ? "yes" : "no");
	if (r) show(r, 1);
	// a second routine on the same pipe: the handshake is done once
	r = NULL;
	rc = xpc_pipe_routine(p, m, &r);
	printf("again rc %d reply %s\n", rc, r ? "yes" : "no");
	return 0;
}
