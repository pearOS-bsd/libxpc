// SPDX-License-Identifier: BSD-2-Clause
// __xpc_pipe_handle_mig (the reply of a MIG routine is sent, what cannot be sent is given back) and xpc_pipe_routine_forward (a received request, with the right to
// answer it, goes on to another service).  Real ports: what arrives, what is given back (the user references of rights).  Apple's and ours print the same.
#include <mach/mach.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xpc/xpc.h>

extern int _xpc_pipe_handle_mig(mach_msg_header_t *, mach_msg_header_t *, int (*)(mach_msg_header_t *, mach_msg_header_t *));
typedef struct _xpc_pipe_s *xpc_pipe_t;
extern xpc_pipe_t xpc_pipe_create_from_port(mach_port_t, uint64_t);
extern void xpc_pipe_invalidate(xpc_pipe_t);
extern int xpc_pipe_routine_forward(xpc_pipe_t, xpc_object_t);
extern xpc_object_t xpc_pipe_create_reply_from_port(mach_port_t);

static mach_port_t newport(void)	// a receive right with a send right
{
	mach_port_t p;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p);
	mach_port_insert_right(mach_task_self(), p, p, MACH_MSG_TYPE_MAKE_SEND);
	return p;
}
static unsigned urefs(mach_port_t p) { mach_port_urefs_t n = 0; mach_port_get_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND, &n); return n; }

static int mode;
static int demux(mach_msg_header_t *in, mach_msg_header_t *out)
{
	(void)in; (void)out;
	return mode != 0;
}

static void receive_show(const char *label, mach_port_t p)
{
	union { mach_msg_header_t h; char b[512]; } m;
	memset(&m, 0, sizeof m);
	kern_return_t kr = mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, p, 200, MACH_PORT_NULL);
	if (kr) { printf("  %s: nothing (%x)\n", label, kr); return; }
	uint32_t magic = 0;
	if (m.h.msgh_size >= 28) memcpy(&magic, (char *)&m.h + 24, 4);
	// a received message: the remote port is what the sender gave as the right to answer, the local one is the port it came to
	printf("  %s: id %x size %u remote bits %x local bits %x answer right %d complex %d first word %x\n", label, m.h.msgh_id, m.h.msgh_size, m.h.msgh_bits & 0x1f, (m.h.msgh_bits >> 8) & 0x1f,
	    m.h.msgh_remote_port != 0, (m.h.msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0, magic);
	if (m.h.msgh_remote_port) mach_port_deallocate(mach_task_self(), m.h.msgh_remote_port);
}

// a reply of the size of mig_reply_error_t
static void make_reply(mach_msg_header_t *out, mach_port_t dest, mach_msg_bits_t disp, int retcode)
{
	memset(out, 0, 0x100);
	out->msgh_bits = disp;
	out->msgh_size = 0x24;
	out->msgh_remote_port = dest;
	out->msgh_id = 0x1234;
	((int *)out)[8] = retcode;
}

static void mig_cases(void)
{
	mach_port_t dest = newport();
	union { mach_msg_header_t h; char b[0x100]; } in, out;
	memset(&in, 0, sizeof in);
	for (int c = 0; c < 9; c++) {
		mode = 1;
		memset(&in, 0, sizeof in);
		in.h.msgh_size = 0x18;
		mach_port_t s = newport();	// a right that the message owns: 3 references
		mach_port_mod_refs(mach_task_self(), s, MACH_PORT_RIGHT_SEND, 2);
		switch (c) {
		case 0: mode = 0; make_reply(&out.h, s, MACH_MSG_TYPE_MOVE_SEND, 0); break;	// the routine did not know the message: the reply is given back
		case 1: make_reply(&out.h, dest, MACH_MSG_TYPE_COPY_SEND, 0); break;
		case 2: make_reply(&out.h, dest, MACH_MSG_TYPE_COPY_SEND, (int)0xfffffecf); break;	// MIG_NO_REPLY: nothing is sent
		case 3: {	// an error: the request's rights are given back, the error reply is sent
			make_reply(&out.h, dest, MACH_MSG_TYPE_COPY_SEND, 5);
			in.h.msgh_bits = MACH_MSGH_BITS_COMPLEX;
			in.h.msgh_size = 0x18 + 4 + 12;
			mach_msg_body_t *b = (void *)(&in.h + 1);
			b->msgh_descriptor_count = 1;
			mach_msg_port_descriptor_t *pd = (void *)(b + 1);
			pd->name = s; pd->disposition = MACH_MSG_TYPE_MOVE_SEND; pd->type = MACH_MSG_PORT_DESCRIPTOR;
			break;
		}
		case 4: make_reply(&out.h, dest, MACH_MSG_TYPE_COPY_SEND, 5); break;	// an error and a simple request
		case 5:	// a complex reply: the return code is not looked at
			make_reply(&out.h, dest, MACH_MSG_TYPE_COPY_SEND | MACH_MSGH_BITS_COMPLEX, 0);
			out.h.msgh_size = 0x1c;
			((mach_msg_body_t *)(&out.h + 1))->msgh_descriptor_count = 0;
			((int *)&out.h)[8] = (int)0xfffffecf;
			break;
		case 6: { mach_port_t dead = newport(); mach_port_mod_refs(mach_task_self(), dead, MACH_PORT_RIGHT_RECEIVE, -1); make_reply(&out.h, dead, MACH_MSG_TYPE_COPY_SEND, 0); break; }	// a dead name
		case 7: make_reply(&out.h, dest, MACH_MSG_TYPE_COPY_SEND, 0); out.h.msgh_size = 4; break;	// not a message
		case 8: make_reply(&out.h, MACH_PORT_NULL, 0, 0); break;	// nobody to send to
		}
		unsigned before = urefs(s);
		int r = _xpc_pipe_handle_mig(&in.h, &out.h, demux);
		printf("case %d: result %d, rights of the message: %u -> %u\n", c, r, before, urefs(s));
		receive_show("arrived", dest);
	}
}

static void forward_cases(void)
{
	mach_port_t service = newport();
	xpc_pipe_t pipe = xpc_pipe_create_from_port(service, 0);
	mach_port_t client = newport();	// where the answer has to come
	mach_port_t so = MACH_PORT_NULL; mach_msg_type_name_t ty;
	mach_port_extract_right(mach_task_self(), client, MACH_MSG_TYPE_MAKE_SEND_ONCE, &so, &ty);
	xpc_object_t msg = xpc_pipe_create_reply_from_port(so);
	xpc_dictionary_set_string(msg, "k", "v");
	printf("forward: %d\n", xpc_pipe_routine_forward(pipe, msg));
	receive_show("at the service", service);
	// the reply of the service goes to the client
	{
		mach_msg_header_t r;
		memset(&r, 0, sizeof r);
		r.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0);
		r.msgh_size = sizeof r;
		r.msgh_id = 0x77;
		union { mach_msg_header_t h; char b[512]; } m;
		memset(&m, 0, sizeof m);
		mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, service, 1, MACH_PORT_NULL);
		(void)r;
	}
	// a request without a right to answer
	xpc_object_t plain = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(plain, "k", "v");
	printf("forward, no reply right: %d\n", xpc_pipe_routine_forward(pipe, plain));
	receive_show("at the service", service);
	// a service that is gone
	mach_port_t gone = newport();
	xpc_pipe_t gp = xpc_pipe_create_from_port(gone, 0);
	mach_port_mod_refs(mach_task_self(), gone, MACH_PORT_RIGHT_RECEIVE, -1);
	printf("forward to a dead service: %d\n", xpc_pipe_routine_forward(gp, plain));
	printf("forward again: %d\n", xpc_pipe_routine_forward(gp, plain));
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc > 1 && argv[1][0] == 'c') {	// a message that is no dictionary stops the process
		xpc_pipe_t p = xpc_pipe_create_from_port(newport(), 0);
		xpc_pipe_routine_forward(p, xpc_string_create("x"));
		return 0;
	}
	mig_cases();
	forward_cases();
	pid_t pid = fork();
	if (pid == 0) { freopen("/dev/null", "w", stderr); xpc_pipe_t p = xpc_pipe_create_from_port(newport(), 0); xpc_pipe_routine_forward(p, xpc_string_create("x")); _exit(0); }
	int status = 0;
	waitpid(pid, &status, 0);
	printf("not a dictionary: %s %d\n", WIFSIGNALED(status) ? "signal" : "exit", WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
	return 0;
}
