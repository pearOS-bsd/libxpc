// SPDX-License-Identifier: BSD-2-Clause
// xpc_pipe_try_receive: an XPC message goes to the caller, a message with another id to the demux function, whose reply is sent; Apple's and ours print the same.
#include <xpc/xpc.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef void *pipe_t;
extern pipe_t xpc_pipe_create_from_port(mach_port_t, uint64_t);
extern int xpc_pipe_try_receive(mach_port_t, xpc_object_t *, mach_port_t *, int (*)(mach_msg_header_t *, mach_msg_header_t *), mach_msg_size_t, uint64_t);
extern int xpc_pipe_routine(pipe_t, xpc_object_t, xpc_object_t *);
extern int xpc_pipe_routine_reply(xpc_object_t);

static mach_port_t server;
static int demux(mach_msg_header_t *in, mach_msg_header_t *out)
{
	printf("demux: id %#x\n", in->msgh_id);
	if (in->msgh_id != 0x1234) return 0;
	out->msgh_bits = MACH_MSGH_BITS(MACH_MSGH_BITS_REMOTE(in->msgh_bits), 0);
	out->msgh_remote_port = in->msgh_remote_port;
	out->msgh_local_port = MACH_PORT_NULL;
	out->msgh_size = 36;
	out->msgh_id = in->msgh_id + 100;
	((int *)out)[8] = 0;
	return 1;
}
static void *serve(void *a)
{
	for (int i = 0; i < 3; i++) {
		xpc_object_t m = NULL; mach_port_t rp = 0;
		int e = xpc_pipe_try_receive(server, &m, &rp, demux, 256, 0);
		printf("try_receive %d: %s, port is the server %d\n", i, e ? "error" : m ? "xpc message" : "handled", rp == server);
		printf("  result %d\n", e);
		if (m) { xpc_object_t r = xpc_dictionary_create_reply(m); xpc_dictionary_set_string(r, "k", "v"); xpc_pipe_routine_reply(r); }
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
	int e = xpc_pipe_routine(p, xpc_dictionary_create(NULL, NULL, 0), &reply);
	printf("xpc_pipe_routine: %d %s\n", e, reply ? xpc_dictionary_get_string(reply, "k") : "NULL");
	// a MIG request with a reply port
	mach_port_t rp; mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &rp);
	struct { mach_msg_header_t h; int pad[4]; } req; memset(&req, 0, sizeof req);
	req.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
	req.h.msgh_size = sizeof req; req.h.msgh_remote_port = server; req.h.msgh_local_port = rp; req.h.msgh_id = 0x1234;
	mach_msg(&req.h, MACH_SEND_MSG, sizeof req, 0, 0, 0, 0);
	struct { mach_msg_header_t h; char b[256]; } rep;
	kern_return_t kr = mach_msg(&rep.h, MACH_RCV_MSG, 0, sizeof rep, rp, 5000, 0);
	printf("MIG reply: %x id %#x\n", kr, kr ? 0 : rep.h.msgh_id);
	req.h.msgh_id = 0x9999; req.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0); req.h.msgh_local_port = 0;
	mach_msg(&req.h, MACH_SEND_MSG, sizeof req, 0, 0, 0, 0);
	pthread_join(t, NULL);
	return 0;
}
