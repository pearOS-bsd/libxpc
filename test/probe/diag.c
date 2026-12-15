// SPDX-License-Identifier: BSD-2-Clause
// One process with both libraries: ours linked in (the objects of the build), Apple's through dlsym.  One sends, the other reads.
#include <dlfcn.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void *obj;
extern obj xpc_dictionary_create(const char *const *, const obj *, size_t);
extern void xpc_dictionary_set_data(obj, const char *, const void *, size_t);
extern const void *xpc_dictionary_get_data(obj, const char *, size_t *);
extern obj xpc_pipe_create_from_port(mach_port_t, unsigned long long);
extern int xpc_pipe_simpleroutine(obj, obj);
extern int xpc_pipe_receive(mach_port_t, obj *, unsigned long long);
extern char *xpc_copy_description(obj);

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	void *h = dlopen("/usr/lib/system/libxpc.dylib", RTLD_NOW);
	obj (*a_create)(const char *const *, const obj *, size_t) = dlsym(h, "xpc_dictionary_create");
	void (*a_set)(obj, const char *, const void *, size_t) = dlsym(h, "xpc_dictionary_set_data");
	const void *(*a_get)(obj, const char *, size_t *) = dlsym(h, "xpc_dictionary_get_data");
	obj (*a_pipe)(mach_port_t, unsigned long long) = dlsym(h, "xpc_pipe_create_from_port");
	int (*a_send)(obj, obj) = dlsym(h, "xpc_pipe_simpleroutine");
	int (*a_recv)(mach_port_t, obj *, unsigned long long) = dlsym(h, "xpc_pipe_receive");
	static unsigned char big[200000];
	for (int i = 0; i < 200000; i++) big[i] = i * 7;
	for (int k = 0; k < 2; k++) {	// what a message with much inline data looks like on the wire
		mach_port_t p;
		mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p);
		mach_port_insert_right(mach_task_self(), p, p, MACH_MSG_TYPE_MAKE_SEND);
		obj d = a_create(NULL, NULL, 0);
		for (int i = 0; i < (k ? 5 : 1); i++) { char key[8]; snprintf(key, sizeof key, "k%d", i); a_set(d, key, big, 16000); }
		a_send(a_pipe(p, 0), d);
		static union { mach_msg_header_t h; unsigned char b[200000]; } m;
		kern_return_t kr = mach_msg(&m.h, MACH_RCV_MSG, 0, sizeof m, p, 0, 0);
		printf("raw: kr %x bits %08x size %u id %08x\n", kr, m.h.msgh_bits, m.h.msgh_size, m.h.msgh_id);
		unsigned *w = (unsigned *)&m;
		for (int i = 6; i < 20; i++) printf("%08x ", w[i]);
		printf("\n");
	}
	for (int dir = 0; dir < 2; dir++) {
		size_t sizes[] = { 16384, 16385, 200000 };
		for (int k = 0; k < 3; k++) {
			mach_port_t p;
			mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p);
			mach_port_insert_right(mach_task_self(), p, p, MACH_MSG_TYPE_MAKE_SEND);
			obj d = (dir ? a_create : xpc_dictionary_create)(NULL, NULL, 0), m = NULL;
			(dir ? a_set : xpc_dictionary_set_data)(d, "k", big, sizes[k]);
			int s = (dir ? a_send : xpc_pipe_simpleroutine)((dir ? a_pipe : xpc_pipe_create_from_port)(p, 0), d);
			int r = (dir ? xpc_pipe_receive : a_recv)(p, &m, 0);
			size_t n = 0;
			const void *q = !r && m ? (dir ? xpc_dictionary_get_data : a_get)(m, "k", &n) : NULL;
			printf("%s: %zu bytes, send %d receive %d got %zu %s\n", dir ? "Apple sends, ours reads" : "ours sends, Apple reads", sizes[k], s, r, n,
			    q && n == sizes[k] && !memcmp(q, big, n) ? "same" : "BAD");
		}
	}
	return 0;
}
