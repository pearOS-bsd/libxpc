// SPDX-License-Identifier: BSD-2-Clause
// Pipe routines with a number, async routines, reply dictionaries made from a port: a server in the same process (a receive port, xpc_pipe_receive); Apple's and
// ours print the same.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void *pipe_t;
extern _Bool xpc_dictionary_expects_reply(xpc_object_t);
extern pipe_t xpc_pipe_create_from_port(mach_port_t, uint64_t);
extern int xpc_pipe_receive(mach_port_t, xpc_object_t *, uint64_t);
extern int xpc_pipe_routine_reply(xpc_object_t);
extern int _xpc_pipe_interface_routine(pipe_t, int, xpc_object_t, xpc_object_t *, uint64_t);
extern int _xpc_pipe_interface_routine_async(pipe_t, int, xpc_object_t, uint32_t);
extern int _xpc_pipe_interface_simpleroutine(pipe_t, int, xpc_object_t, uint32_t);
extern int xpc_pipe_routine_async(pipe_t, xpc_object_t, uint32_t);
extern xpc_object_t xpc_pipe_create_reply_from_port(mach_port_t);
extern xpc_object_t _xpc_dictionary_create_reply_with_port(mach_port_t);
extern mach_port_t _xpc_dictionary_extract_reply_port(xpc_object_t);
extern uint64_t _xpc_dictionary_get_reply_msg_id(xpc_object_t);
extern uint64_t _xpc_dictionary_extract_reply_msg_id(xpc_object_t);

static mach_port_t server;
static void *serve(void *arg)
{
	for (int i = 0; i < 6; i++) {
		xpc_object_t m = NULL;
		int e = xpc_pipe_receive(server, &m, 0);
		if (e || !m) { printf("server %d: receive %d\n", i, e); continue; }
		const char *what = xpc_dictionary_get_string(m, "what");
		xpc_object_t r = NULL;
		int wants = xpc_dictionary_expects_reply(m);
		printf("server %d: %s, expects a reply %d, reply msg id %llu\n", i, what, wants, (unsigned long long)_xpc_dictionary_get_reply_msg_id(m));
		fflush(stdout);
		if (wants) {
			if (i == 1) { mach_port_t rp = _xpc_dictionary_extract_reply_port(m); printf("  extracted a reply port: %d, again %u\n", rp != 0, _xpc_dictionary_extract_reply_port(m)); r = xpc_pipe_create_reply_from_port(rp); }
			else r = xpc_dictionary_create_reply(m);
			xpc_dictionary_set_string(r, "answer", what);
			printf("  reply sent: %d\n", xpc_pipe_routine_reply(r));
		}
		fflush(stdout);
	}
	return NULL;
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &server);
	mach_port_insert_right(mach_task_self(), server, server, MACH_MSG_TYPE_MAKE_SEND);
	pthread_t t; pthread_create(&t, NULL, serve, NULL);
	pipe_t p = xpc_pipe_create_from_port(server, 0);
	xpc_object_t reply = NULL;
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(m, "what", "interface routine 5");
	int e = _xpc_pipe_interface_routine(p, 5, m, &reply, 0);
	printf("interface routine: %d answer %s\n", e, reply ? xpc_dictionary_get_string(reply, "answer") : "NULL");
	reply = NULL; m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(m, "what", "interface routine 0, reply from a port");
	e = _xpc_pipe_interface_routine(p, 0, m, &reply, 0);
	printf("second: %d answer %s\n", e, reply ? xpc_dictionary_get_string(reply, "answer") : "NULL");
	m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(m, "what", "simple 7");
	e = _xpc_pipe_interface_simpleroutine(p, 7, m, 0); usleep(300000); printf("simpleroutine: %d\n", e);
	m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(m, "what", "async 8");
	e = _xpc_pipe_interface_routine_async(p, 8, m, 0); usleep(300000); printf("interface async: %d\n", e);
	m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(m, "what", "pipe_routine_async");
	e = xpc_pipe_routine_async(p, m, 0); usleep(300000); printf("pipe routine async: %d\n", e);
	usleep(300000);
	printf("reply with port 0: %p, with a valid one: %s\n", (void *)xpc_pipe_create_reply_from_port(0), xpc_type_get_name(xpc_get_type(_xpc_dictionary_create_reply_with_port(server))));
	printf("reply msg id of a plain dictionary %llu %llu, extract port %u\n", (unsigned long long)_xpc_dictionary_get_reply_msg_id(xpc_dictionary_create(NULL, NULL, 0)), (unsigned long long)_xpc_dictionary_extract_reply_msg_id(xpc_dictionary_create(NULL, NULL, 0)), _xpc_dictionary_extract_reply_port(xpc_dictionary_create(NULL, NULL, 0)));
	m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(m, "what", "last");
	reply = NULL; e = _xpc_pipe_interface_routine(p, 3, m, &reply, 0); printf("last: %d %s\n", e, reply ? xpc_dictionary_get_string(reply, "answer") : "NULL");
	pthread_join(t, NULL);
	return 0;
}
