// SPDX-License-Identifier: BSD-2-Clause
// xpc_pipe and the requests to launchd (the bootstrap port).  A request is a routine of a pipe: message id 0x40000000 | routine, a dictionary,
// a send-once right for the answer.  Numbers and keys as observed from Apple's library on macOS 26 (docs/WIRE.md).
#include "internal.h"
#include <syslog.h>
#include <errno.h>
#include <pthread.h>

extern mach_port_t bootstrap_port;

#define ROUTINE_REGISTER 0x0cc
#define ROUTINE_CHECKIN 0x0ce
#define ROUTINE_LOOKUP 0x0cf
#define ROUTINE_ENDPOINT_LOOKUP 0x324	// by a connection
#define ROUTINE_LISTENER_CHECKIN 0x325

#define BOOTSTRAP_SUCCESS 0
#define BOOTSTRAP_NOT_PRIVILEGED 1100
#define BOOTSTRAP_UNKNOWN_SERVICE 1102
#define BOOTSTRAP_SERVICE_ACTIVE 1103
#define BOOTSTRAP_BAD_COUNT 1104
#define BOOTSTRAP_NO_MEMORY 1105
#define BOOTSTRAP_NO_CHILDREN 1106

// A pipe made by name (xpc_pipe_create) is a small connection (libxpc: __xpc_pipe_create, _xpc_pipe_check_in_once): two new ports, SERVER (receive and send rights)
// and CLIENT, and at the first routine a 'w00t' to the service port moves the receive right of SERVER and gives a send right of CLIENT; the requests then go to the
// send right of SERVER.  A pipe made from a port (xpc_pipe_create_from_port: launchd's, the bootstrap port) has no such step and sends to the port itself.
// Without the handshake the daemons that listen with xpc_connection (containermanagerd, opendirectoryd...) drop the request (measured on macOS 26.7.2).
struct pipe { XPC_HEADER; mach_port_t port; uint64_t flags; mach_port_t server, client; int checkin; pthread_mutex_t lock; };
int xpc_launchd_routine(int number, xpc_object_t d, xpc_object_t *reply);
static int lookup_endpoint(const char *name, mach_port_t *port, uint64_t type, uint64_t flags, const unsigned char *instance);

static int routine(mach_port_t port, mach_msg_id_t id, xpc_object_t msg, xpc_object_t *reply)
{
	mach_port_t rp = MACH_PORT_NULL;
	*reply = NULL;
	rp = xpc_new_reply_port();
	if (!rp) return ENOMEM;
	int err = EPIPE;
	kern_return_t kr = xpc_send(port, MACH_MSG_TYPE_COPY_SEND, rp, MACH_MSG_TYPE_MAKE_SEND_ONCE, id, msg, 0, 0);
	XPC_LOG("routine %x: send %x\n", id, kr);
	if (!kr) {
		struct xpc_received r;
		kern_return_t kr2 = xpc_recv(rp, 0, 0, &r);
		XPC_LOG("routine %x: receive %x id %x msg %p\n", id, kr2, r.id, (void *)r.msg);
		if (!kr2 && r.msg) {
			if (MACH_PORT_VALID(r.reply)) mach_port_deallocate(mach_task_self(), r.reply);
			*reply = r.msg;
			err = 0;
		} else if (!kr2) {
			err = EIO;	// the request was dropped: the daemon released it, the send-once right died and its notification came (what Apple's libxpc returns: EIO)
		}
	}
	mach_port_mod_refs(mach_task_self(), rp, MACH_PORT_RIGHT_RECEIVE, -1);
	return err;
}

static struct pipe *pipe_new(mach_port_t port, uint64_t flags, bool by_name)	// takes a send right
{
	struct pipe *p = xpc_alloc(XT(pipe), sizeof *p);
	p->port = port;
	p->flags = flags;
	pthread_mutex_init(&p->lock, NULL);
	if (by_name) {
		p->server = xpc_new_receive_port();
		p->client = xpc_new_receive_port();
		if (!p->server || !p->client || mach_port_insert_right(mach_task_self(), p->server, p->server, MACH_MSG_TYPE_MAKE_SEND)) {
			if (p->server) mach_port_mod_refs(mach_task_self(), p->server, MACH_PORT_RIGHT_RECEIVE, -1);
			if (p->client) mach_port_mod_refs(mach_task_self(), p->client, MACH_PORT_RIGHT_RECEIVE, -1);
			p->server = p->client = MACH_PORT_NULL;
		} else {
			p->checkin = 1;	// to be done
		}
	}
	return p;
}
// the port of the requests; the handshake first when the pipe still owes it (1: owed, 0: none, 2: done, 3: refused).  Returns MACH_PORT_NULL when it failed.
static mach_port_t pipe_target(struct pipe *p)
{
	if (p->checkin == 0 || p->checkin == 2) return p->checkin == 2 ? p->server : p->port;
	if (p->checkin == 3) return MACH_PORT_NULL;
	mach_port_t t = MACH_PORT_NULL;
	pthread_mutex_lock(&p->lock);
	if (p->checkin == 1) {
		if (xpc_send_handshake(p->port, p->server, p->client) == KERN_SUCCESS) p->checkin = 2;	// the receive right of server went with the message
		else p->checkin = 3;
	}
	t = p->checkin == 2 ? p->server : MACH_PORT_NULL;
	pthread_mutex_unlock(&p->lock);
	return t;
}
void xpc_pipe_dispose(xpc_object_t x)
{
	struct pipe *p = (void *)x;
	if (MACH_PORT_VALID(p->port)) mach_port_deallocate(mach_task_self(), p->port);
	if (p->checkin == 1) {	// never greeted: both ports are still ours
		if (MACH_PORT_VALID(p->server)) { mach_port_deallocate(mach_task_self(), p->server); mach_port_mod_refs(mach_task_self(), p->server, MACH_PORT_RIGHT_RECEIVE, -1); }
	} else if (p->checkin == 2 && MACH_PORT_VALID(p->server)) {
		mach_port_deallocate(mach_task_self(), p->server);	// the send right of the port the service now holds
	}
	if (MACH_PORT_VALID(p->client)) mach_port_mod_refs(mach_task_self(), p->client, MACH_PORT_RIGHT_RECEIVE, -1);
	pthread_mutex_destroy(&p->lock);
}
XPC_EXPORT xpc_pipe_t xpc_pipe_create_from_port(mach_port_t port, uint64_t flags)
{
	if (MACH_PORT_VALID(port)) mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, 1);
	return (xpc_pipe_t)pipe_new(port, flags, false);
}
XPC_EXPORT xpc_pipe_t xpc_pipe_create(const char *name, uint64_t flags)
{
	mach_port_t port = MACH_PORT_NULL;
	// flag 2 is the privileged pipe: the name is looked up in the system domain (libxpc: _xpc_pipe_create)
	int e = lookup_endpoint(name, &port, flags & 2 ? 1 : 7, (flags & 2) << 2, NULL);
	XPC_LOG("xpc_pipe_create(%s, %llx): %d\n", name, (unsigned long long)flags, e);
	if (e) return NULL;
	return (xpc_pipe_t)pipe_new(port, flags, true);
}
XPC_EXPORT void xpc_pipe_invalidate(xpc_pipe_t x)
{
	struct pipe *p = (void *)x;
	if (MACH_PORT_VALID(p->port)) mach_port_deallocate(mach_task_self(), p->port);
	p->port = MACH_PORT_NULL;
}
XPC_EXPORT int xpc_pipe_routine(xpc_pipe_t x, xpc_object_t msg, xpc_object_t *reply)
{
	struct pipe *p = (void *)x;
	if (!MACH_PORT_VALID(p->port)) return EPIPE;
	mach_port_t t = pipe_target(p);
	if (!t) return EPIPE;	// 0x20 in Apple's: the check-in failed
	int e = routine(t, 0x40000000, msg, reply);
	XPC_LOG("xpc_pipe_routine: %d\n", e);
	return e;
}
XPC_EXPORT int xpc_pipe_routine_with_flags(xpc_pipe_t x, xpc_object_t msg, xpc_object_t *reply, uint64_t flags)
{
	(void)flags;
	return xpc_pipe_routine(x, msg, reply);
}
XPC_EXPORT int xpc_pipe_simpleroutine(xpc_pipe_t x, xpc_object_t msg)
{
	struct pipe *p = (void *)x;
	if (!MACH_PORT_VALID(p->port)) return EPIPE;
	mach_port_t t = pipe_target(p);
	if (!t) return EPIPE;
	return xpc_send(t, MACH_MSG_TYPE_COPY_SEND, 0, 0, XPC_MSGID, msg, 0, 0) ? EPIPE : 0;
}
// the same with a routine number (libxpc: __xpc_pipe_interface_routine, __xpc_pipe_interface_routine_async, __xpc_pipe_interface_simpleroutine, xpc_pipe_routine_async)
XPC_EXPORT int _xpc_pipe_interface_routine(xpc_pipe_t x, int number, xpc_object_t msg, xpc_object_t *reply, uint64_t flags)
{
	(void)flags;
	struct pipe *p = (void *)x;
	if (!MACH_PORT_VALID(p->port)) return EPIPE;
	mach_port_t t = pipe_target(p);
	if (!t) return EPIPE;
	return routine(t, 0x40000000 | number, msg, reply);
}
static int pipe_simple(xpc_pipe_t x, int number, xpc_object_t msg)
{
	struct pipe *p = (void *)x;
	if (!msg || msg->isa != XT(dictionary)) xpc_api_misuse("Messages must be dictionaries.");
	if (!MACH_PORT_VALID(p->port)) return EPIPE;
	mach_port_t t = pipe_target(p);
	if (!t) return EPIPE;
	return xpc_send(t, MACH_MSG_TYPE_COPY_SEND, 0, 0, XPC_MSGID | number, msg, 0, 0) ? EPIPE : 0;	// measured: the id of a message without a reply is 0x10000000 | routine
}
XPC_EXPORT int _xpc_pipe_interface_routine_async(xpc_pipe_t x, int number, xpc_object_t msg, uint32_t flags) { (void)flags; return pipe_simple(x, number, msg); }
XPC_EXPORT int _xpc_pipe_interface_simpleroutine(xpc_pipe_t x, int number, xpc_object_t msg, uint32_t flags) { (void)flags; return pipe_simple(x, number, msg); }
XPC_EXPORT int xpc_pipe_routine_async(xpc_pipe_t x, xpc_object_t msg, uint32_t flags) { (void)flags; return pipe_simple(x, 0, msg); }
// a reply dictionary for a port that was received elsewhere (libxpc: __xpc_dictionary_create_reply_with_port, xpc_pipe_create_reply_from_port)
XPC_EXPORT xpc_object_t _xpc_dictionary_create_reply_with_port(mach_port_t port)
{
	struct xpc_dict_s *r = (void *)xpc_dictionary_create(NULL, NULL, 0);
	r->reply_port = port;
	return (xpc_object_t)r;
}
XPC_EXPORT xpc_object_t xpc_pipe_create_reply_from_port(mach_port_t port) { return MACH_PORT_VALID(port) ? _xpc_dictionary_create_reply_with_port(port) : NULL; }
// the reply port of a request, taken out of it (the mach transport only)
XPC_EXPORT mach_port_t _xpc_dictionary_extract_reply_port(xpc_object_t m)
{
	if (!m || m->isa != XT(dictionary)) return MACH_PORT_NULL;
	struct xpc_dict_s *d = (void *)m;
	mach_port_t p = d->reply_port;
	d->reply_port = MACH_PORT_NULL;
	return p;
}
// the id of the answer of a remote transport (sim to host): receive.c
// server side of a pipe: one message from port; EIO for what is not an XPC message (a 'w00t', a notification)
XPC_EXPORT int xpc_pipe_receive(mach_port_t port, xpc_object_t *msg, uint64_t flags)
{
	(void)flags;
	struct xpc_received r;
	*msg = NULL;
	if (xpc_recv(port, 0, 0, &r)) return EIO;
	if (r.nports) {
		mach_port_mod_refs(mach_task_self(), r.ports[0], MACH_PORT_RIGHT_RECEIVE, -1);
		mach_port_deallocate(mach_task_self(), r.ports[1]);
	}
	// measured: Apple's xpc_pipe_receive takes the ids 0x10000000, 0x20000000 (a reply), 0x30000000 and 0x40000000 only; a message with a routine number (0x40000005) is a MIG one, for xpc_pipe_try_receive
	if (!r.msg || r.msg->isa != XT(dictionary) || (r.id != XPC_MSGID && r.id != XPC_REPLY_MSGID && r.id != 0x30000000 && r.id != 0x40000000)) {
		if (r.msg) xpc_release(r.msg);
		if (MACH_PORT_VALID(r.reply)) mach_port_deallocate(mach_task_self(), r.reply);
		return EIO;
	}
	struct xpc_dict_s *d = (void *)r.msg;
	d->reply_port = r.reply;
	d->reply_id = r.id;
	d->token = r.token;
	d->has_token = true;
	d->subtype = 1;	// libxpc: xpc_receive_mach_msg without a transaction
	d->req_flags = (uint8_t)((r.id == 0x40000000) << 2);
	*msg = r.msg;
	return 0;
}
// libxpc: xpc_pipe_routine_forward: sends a request that was received (its reply right goes with the message, as the right to answer) to the service of the pipe,
// which answers the original sender; the message has the id 0x10000000 and no reply of its own is waited for
XPC_EXPORT int xpc_pipe_routine_forward(xpc_pipe_t x, xpc_object_t msg)
{
	struct pipe *p = (void *)x;
	mach_port_t t = MACH_PORT_VALID(p->port) ? pipe_target(p) : MACH_PORT_NULL;
	if (!t) return EPIPE;	// 0x20: the pipe is not valid, or its check-in failed
	if (!msg || msg->isa != XT(dictionary)) xpc_api_misuse("Messages must be dictionaries.");
	mach_port_t rp = _xpc_dictionary_extract_reply_port(msg);
	kern_return_t kr = xpc_send(t, MACH_MSG_TYPE_COPY_SEND, rp, MACH_MSG_TYPE_MOVE_SEND_ONCE, XPC_MSGID, msg, 0, 0);
	if (!kr) return 0;
	if (MACH_PORT_VALID(p->port)) { mach_port_deallocate(mach_task_self(), p->port); p->port = MACH_PORT_NULL; }	// the pipe is invalid from now on
	return EPIPE;
}
XPC_EXPORT int xpc_pipe_routine_reply(xpc_object_t reply) { return xpc_send_reply(reply) ? 0 : EINVAL; }

/* ---- launchd ---- */
static xpc_object_t request_type(const char *name, uint64_t flags, uint64_t type)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_uint64(d, "flags", flags);
	xpc_dictionary_set_string(d, "name", name);
	xpc_dictionary_set_uint64(d, "type", type);
	return d;
}
static xpc_object_t request(const char *name, uint64_t flags) { return request_type(name, flags, 7); }
// the right of the answer's "port", taken out of its object
static int port_answer_key(xpc_object_t reply, const char *key, xpc_type_t type, mach_port_t *port)
{
	xpc_object_t v = xpc_dictionary_get_value(reply, key);
	if (!v || v->isa != type) {
		int e = (int)pear_dictionary_get_int64(reply, "error");
		return e ? e : ESRCH;
	}
	*port = ((struct xpc_port_s *)v)->port;
	((struct xpc_port_s *)v)->port = MACH_PORT_NULL;
	return 0;
}
static int port_answer(xpc_object_t reply, xpc_type_t type, mach_port_t *port) { return port_answer_key(reply, "port", type, port); }
static int ask(mach_port_t bp, int number, xpc_object_t d, xpc_type_t type, mach_port_t *port)
{
	xpc_object_t reply = NULL;
	int err = MACH_PORT_VALID(bp) ? routine(bp, 0x40000000 | number, d, &reply) : EPIPE;
	if (!err) {
		err = port_answer(reply, type, port);
		xpc_release(reply);
	}
	xpc_release(d);
	return err;
}
static kern_return_t boot_error(int err)
{
	switch (err) {
	case 0: return BOOTSTRAP_SUCCESS;
	case ESRCH: case 113: return BOOTSTRAP_UNKNOWN_SERVICE;
	case EPERM: case EACCES: return BOOTSTRAP_NOT_PRIVILEGED;
	case EBUSY: case EALREADY: case 37 + 1000: return BOOTSTRAP_SERVICE_ACTIVE;
	default: return err;
	}
}
// type 7 is a service of the caller's own domain, type 1 one of the system (privileged pipes)
static int lookup_endpoint(const char *name, mach_port_t *port, uint64_t type, uint64_t flags, const unsigned char *instance)
{
	xpc_object_t d = request_type(name, flags, type);
	if (instance) xpc_dictionary_set_uuid(d, "instance", instance);
	xpc_dictionary_set_uint64(d, "lookup-handle", 0);
	return ask(bootstrap_port, ROUTINE_ENDPOINT_LOOKUP, d, XT(mach_send), port);
}
// flags: what the connection asked for (instance 4, privileged 8, one-shot instance 0x20, non-launching 0x80, as on the wire); privileged
// connections look the name up in the system domain (type 1); measured with test/probe/spy.c and test/set_test.c
int xpc_launchd_lookup(const char *name, mach_port_t *port, uint64_t flags, uid_t uid, const unsigned char *instance)
{
	(void)uid;
	return lookup_endpoint(name, port, flags & 8 ? 1 : 7, flags, instance);
}
// an event channel (xpc_set_event_stream_handler) checks in with flags 0x10 and type 6, measured on Apple's library with test/probe/spy.c
int xpc_launchd_checkin(const char *name, mach_port_t *port, uint64_t flags, bool event_channel)
{
	(void)flags;
	xpc_object_t d = event_channel ? request_type(name, 0x10, 6) : request(name, 0);
	return ask(bootstrap_port, ROUTINE_LISTENER_CHECKIN, d, XT(mach_recv), port);
}
// libxpc: __xpc_connection_bootstrap_look_up_slow (no mach-service flag): {type 5, handle pid, flags, name, lookup-handle 0} to routine 0x324, after the
// pid domain was made (xpc_uncork_domain); measured with lldb on Apple's mach_msg2_internal
int xpc_launchd_lookup_service(const char *name, mach_port_t *port, uint64_t flags)
{
	xpc_uncork_domain();
	xpc_object_t d = request_type(name, flags, 5);
	xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid());
	xpc_dictionary_set_uint64(d, "lookup-handle", 0);
	return ask(bootstrap_port, ROUTINE_ENDPOINT_LOOKUP, d, XT(mach_send), port);
}
// libxpc: a client with an event channel (xpc_connection_set_event_channel(connection, token): the publisher of an event stream firing the event of token) looks the
// stream up with flags 0x10 and the token as "lookup-handle" (__xpc_connection_bootstrap_look_up_slow)
int xpc_launchd_lookup_channel(const char *name, mach_port_t *port, uint64_t token)
{
	xpc_object_t d = request_type(name, 0x10, 7);
	xpc_dictionary_set_uint64(d, "lookup-handle", token);
	return ask(bootstrap_port, ROUTINE_ENDPOINT_LOOKUP, d, XT(mach_send), port);
}
// libxpc: __xpc_activate_endpoint(label, 6, 0, flags): the listener of an XPC service checks in as {type 6, handle 0, flags 0, name}, routine 0x325
int xpc_launchd_checkin_service(const char *name, mach_port_t *port)
{
	xpc_object_t d = request_type(name, 0, 6);
	return ask(bootstrap_port, ROUTINE_LISTENER_CHECKIN, d, XT(mach_recv), port);
}
static kern_return_t look_up(mach_port_t bp, const char *name, mach_port_t *sp, pid_t pid, uint64_t flags)
{
	XPC_LOG("bootstrap_look_up(%s)\n", name);
	static const unsigned char zero[16];
	xpc_object_t d = request(name, flags);
	xpc_dictionary_set_uuid(d, "instance", zero);
	xpc_dictionary_set_int64(d, "targetpid", pid);
	xpc_dictionary_set_mach_send(d, "domain-port", bp);
	*sp = MACH_PORT_NULL;
	return boot_error(ask(bp, ROUTINE_LOOKUP, d, XT(mach_send), sp));
}
XPC_EXPORT kern_return_t bootstrap_look_up(mach_port_t bp, const char *name, mach_port_t *sp) { return look_up(bp, name, sp, 0, 0); }
XPC_EXPORT kern_return_t bootstrap_look_up2(mach_port_t bp, const char *name, mach_port_t *sp, pid_t pid, uint64_t flags) { return look_up(bp, name, sp, pid, flags); }
XPC_EXPORT kern_return_t bootstrap_look_up3(mach_port_t bp, const char *name, mach_port_t *sp, pid_t pid, const unsigned char *instance, uint64_t flags)
{
	(void)instance;
	return look_up(bp, name, sp, pid, flags);
}
XPC_EXPORT kern_return_t bootstrap_check_in(mach_port_t bp, const char *name, mach_port_t *sp)
{
	xpc_object_t d = request(name, 0);
	xpc_dictionary_set_mach_send(d, "domain-port", bp);
	*sp = MACH_PORT_NULL;
	return boot_error(ask(bp, ROUTINE_CHECKIN, d, XT(mach_recv), sp));
}
/* ---- more of bootstrap.h; each request was read with a spy on Apple's mach_msg (test/probe/spy.c) and the answers compared (test/bs_test.c) ---- */
#define ROUTINE_CREATE_SERVER 0xc8
#define ROUTINE_CREATE_SERVICE 0xcd
#define ROUTINE_GET_ROOT 0xd3
// a routine whose answer has no port: success or {error}
static kern_return_t plain(mach_port_t bp, int number, xpc_object_t d)
{
	xpc_object_t reply = NULL;
	int err = MACH_PORT_VALID(bp) ? routine(bp, 0x40000000 | number, d, &reply) : EPIPE;
	if (!err) {
		err = (int)pear_dictionary_get_int64(reply, "error");
		xpc_release(reply);
	}
	xpc_release(d);
	return boot_error(err);
}
XPC_EXPORT kern_return_t bootstrap_register2(mach_port_t bp, const char *name, mach_port_t port, uint64_t flags)
{
	xpc_object_t d = request_type(name, flags, 7);
	xpc_dictionary_set_mach_send(d, "port", port);
	xpc_dictionary_set_mach_send(d, "domain-port", bp);
	return plain(bp, ROUTINE_REGISTER, d);
}
XPC_EXPORT kern_return_t bootstrap_register(mach_port_t bp, const char *name, mach_port_t port) { return bootstrap_register2(bp, name, port, 0); }
// bootstrap_check_in3(bp, name, port, instance out, flags) (libxpc: request {name, flags} to routine 0xce, answer {port, instance}); the instance goes into the
// 16 bytes that the caller gives.  bootstrap_check_in2(bp, name, port, flags) is check_in3 with a zero uuid buffer (disassembly of Apple's: the 4th argument is the flags,
// not an instance; Dock passes 1 and died on a uuid pointer of 1).
XPC_EXPORT kern_return_t bootstrap_check_in3(mach_port_t bp, const char *name, mach_port_t *sp, unsigned char *instance, uint64_t flags)
{
	xpc_object_t d = request(name, flags);
	xpc_dictionary_set_mach_send(d, "domain-port", bp);
	*sp = MACH_PORT_NULL;
	xpc_object_t reply = NULL;
	int err = MACH_PORT_VALID(bp) ? routine(bp, 0x40000000 | ROUTINE_CHECKIN, d, &reply) : EPIPE;
	if (!err) {
		err = port_answer(reply, XT(mach_recv), sp);
		const unsigned char *u = pear_dictionary_get_uuid(reply, "instance");
		if (u && instance) memcpy(instance, u, 16);
		xpc_release(reply);
	}
	xpc_release(d);
	return boot_error(err);
}
XPC_EXPORT kern_return_t bootstrap_check_in2(mach_port_t bp, const char *name, mach_port_t *sp, uint64_t flags)
{
	unsigned char instance[16] = { 0 };
	return bootstrap_check_in3(bp, name, sp, instance, flags);
}
XPC_EXPORT kern_return_t bootstrap_look_up_per_user(mach_port_t bp, const char *name, uid_t uid, mach_port_t *sp)
{
	xpc_object_t d = request_type(name, 0x200, 2);
	xpc_dictionary_set_uint64(d, "handle", uid);
	*sp = MACH_PORT_NULL;
	return boot_error(ask(bp, ROUTINE_LOOKUP, d, XT(mach_send), sp));
}
XPC_EXPORT kern_return_t bootstrap_get_root(mach_port_t bp, mach_port_t *root)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_mach_send(d, "domain-port", bp);
	*root = MACH_PORT_NULL;
	int err = MACH_PORT_VALID(bp) ? routine(bp, 0x40000000 | ROUTINE_GET_ROOT, d, &reply) : EPIPE;
	xpc_release(d);
	if (!err) {
		err = port_answer_key(reply, "rootport", XT(mach_send), root);
		xpc_release(reply);
	}
	return boot_error(err);
}
XPC_EXPORT kern_return_t bootstrap_create_service(mach_port_t bp, const char *name, mach_port_t *sp)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_string(d, "name", name);
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_mach_send(d, "domain-port", bp);
	*sp = MACH_PORT_NULL;
	return plain(bp, ROUTINE_CREATE_SERVICE, d);
}
XPC_EXPORT kern_return_t bootstrap_create_server(mach_port_t bp, const char *cmd, uid_t uid, boolean_t on_demand, mach_port_t *server)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(d, "cmd", cmd);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_value(d, "ondemand", xpc_bool_create(on_demand));
	xpc_dictionary_set_uint64(d, "uid", uid);
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_mach_send(d, "domain-port", bp);
	*server = MACH_PORT_NULL;
	return plain(bp, ROUTINE_CREATE_SERVER, d);
}
// answered by the library without asking launchd (measured): KERN_NOT_SUPPORTED
XPC_EXPORT kern_return_t bootstrap_unprivileged(mach_port_t bp, mach_port_t *unpriv) { (void)bp; *unpriv = MACH_PORT_NULL; return 46; }
XPC_EXPORT kern_return_t bootstrap_status(mach_port_t bp, const char *name, int *status) { (void)bp; (void)name; (void)status; return 46; }
XPC_EXPORT kern_return_t bootstrap_info(mach_port_t bp, void *a, void *b, void *c, void *d, void *e, void *f) { (void)bp; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 46; }
/* ---- events of launchd (xpc_set_event, xpc_copy_event): launchd routines 0x190 and 0x191 of the bootstrap port, request as decompiled and as read
   with test/probe/spy.c: set {stream, name, flags, descriptor} -> {token}, remove = no descriptor, copy {stream, name} -> {event}; failures are {error} ---- */
static int event_routine(int number, xpc_object_t d, xpc_object_t *reply)
{
	*reply = NULL;
	int err = MACH_PORT_VALID(bootstrap_port) ? routine(bootstrap_port, 0x40000000 | number, d, reply) : EPIPE;
	if (!err && *reply) {
		int e = (int)pear_dictionary_get_int64(*reply, "error");
		if (e) { xpc_release(*reply); *reply = NULL; err = e; }
	}
	return err;
}
XPC_EXPORT void xpc_set_event_with_flags(const char *stream, const char *name, xpc_object_t descriptor, uint64_t flags)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_string(d, "stream", stream);
	xpc_dictionary_set_string(d, "name", name);
	xpc_dictionary_set_uint64(d, "flags", flags);
	if (descriptor) xpc_dictionary_set_value(d, "descriptor", descriptor);
	int err = event_routine(0x190, d, &reply);
	if (err) syslog(LOG_ERR, "Could not set XPC event for stream/key: %s/%s: %d: %s", stream, name, err, xpc_strerror(err));
	else if (descriptor) syslog(LOG_INFO, "Subscribed to event %s using token %llu", name, pear_dictionary_get_uint64(reply, "token"));
	if (reply) xpc_release(reply);
	xpc_release(d);
}
XPC_EXPORT void xpc_set_event(const char *stream, const char *name, xpc_object_t descriptor) { xpc_set_event_with_flags(stream, name, descriptor, 0); }
XPC_EXPORT xpc_object_t xpc_copy_event(const char *stream, const char *name)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL, event = NULL;
	if (stream) {
		xpc_dictionary_set_string(d, "stream", stream);
		if (name) xpc_dictionary_set_string(d, "name", name);
	}
	int err = event_routine(0x191, d, &reply);
	if (!err) {
		xpc_object_t v = xpc_dictionary_get_value(reply, "event");
		err = 118;	// Bad response from server
		if (v && v->isa == XT(dictionary)) { event = xpc_retain(v); err = 0; }
		xpc_release(reply);
	}
	if (err && err != 3) syslog(LOG_ERR, "Could not copy XPC event for stream/key: %s/%s: %d: %s", stream ? stream : "(null)", name ? name : "(null)", err, xpc_strerror(err));
	xpc_release(d);
	return event;
}

XPC_EXPORT kern_return_t bootstrap_parent(mach_port_t bp, mach_port_t *parent)
{
	mach_port_mod_refs(mach_task_self(), bp, MACH_PORT_RIGHT_SEND, 1);
	*parent = bp;
	return BOOTSTRAP_SUCCESS;
}
XPC_EXPORT const char *bootstrap_strerror(kern_return_t r)
{
	switch (r) {
	case BOOTSTRAP_SUCCESS: return "Success";
	case BOOTSTRAP_NOT_PRIVILEGED: return "Permission denied";
	case 1101: return "Service name already exists";
	case BOOTSTRAP_UNKNOWN_SERVICE: return "Unknown service name";
	case BOOTSTRAP_SERVICE_ACTIVE: return "Service is already active";
	case BOOTSTRAP_BAD_COUNT: return "Too many lookups were requested in one request";
	case BOOTSTRAP_NO_MEMORY: return "Out of memory";
	case BOOTSTRAP_NO_CHILDREN: return "No children";
	default: return mach_error_string(r);
	}
}

/* ---- vproc: the old names for questions to launchd; NULL is success, as in <vproc.h> ---- */
#define ROUTINE_SWAP_STRING 0x12d
// asks for a property: {outgsk: key}; the answer has it as "out"
static xpc_object_t swap_get(int key)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_uint64(d, "outgsk", (uint64_t)key);
	xpc_dictionary_set_value(d, "self", xpc_bool_create(true));
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_value(d, "get", xpc_bool_create(true));
	xpc_dictionary_set_mach_send(d, "domain-port", bootstrap_port);
	int err = routine(bootstrap_port, 0x40000000 | ROUTINE_SWAP_STRING, d, &reply);
	xpc_release(d);
	return err ? NULL : reply;
}
XPC_EXPORT void *vproc_swap_string(void *vproc, int key, const char *in, char **out)
{
	(void)vproc;
	if (in || !out) return (void *)vproc_swap_string;	// setting is not supported
	xpc_object_t reply = swap_get(key);
	const char *v = reply ? pear_dictionary_get_string(reply, "out") : NULL;
	if (v) *out = strdup(v);
	void *r = v ? NULL : (void *)vproc_swap_string;
	if (reply) xpc_release(reply);
	return r;
}
XPC_EXPORT void *vproc_swap_integer(void *vproc, int key, const int64_t *in, int64_t *out)
{
	(void)vproc;
	if (in || !out) return (void *)vproc_swap_string;
	// VPROC_GSK_IS_MANAGED: not a question to launchd, it is XPC_FLAGS bit 0 of the process (configd asks it and forks itself away from its job on a "no")
	if (key == 5) { *out = (int64_t)(xpc_init_flags() & 1); return NULL; }
	xpc_object_t reply = swap_get(key);
	xpc_object_t v = reply ? xpc_dictionary_get_value(reply, "out") : NULL;
	if (v) *out = pear_dictionary_get_int64(reply, "out");
	void *r = v ? NULL : (void *)vproc_swap_string;
	if (reply) xpc_release(reply);
	return r;
}

// libxpc: __xpc_event_routine_async: the request is sent with a send-once right of reply_port, the answer comes to the port (xpc_pipe_routine_async)
int xpc_launchd_routine_async(int number, xpc_object_t d, mach_port_t reply_port)
{
	if (!MACH_PORT_VALID(bootstrap_port)) return EPIPE;
	int kr = xpc_send(bootstrap_port, MACH_MSG_TYPE_COPY_SEND, reply_port, MACH_MSG_TYPE_MAKE_SEND_ONCE, 0x40000000 | number, d, 0, 0);
	XPC_LOG("routine async %x: send %x\n", number, kr);
	return kr ? EPIPE : 0;
}
/* ---- launchd routines used by other files: a routine of launchd's bootstrap port; 0 or launchd's error, *reply is the answer on success ---- */
int xpc_launchd_routine(int number, xpc_object_t d, xpc_object_t *reply) { return event_routine(number, d, reply); }

/* ---- endpoints made by the name of a bootstrap service (libxpc: __xpc_endpoint_create_bs, _xpc_look_up_endpoint, decompiled; measured in test/bs_names_test.c) ----
   a look-up (routine 0x324) of {type, handle, lookup-handle 0, flags, name, [instance]}; the answer's port is the endpoint's, its "non-launching" says which
   kind (*kind: 2 launching, 3 non-launching, the value that xpc_connection_set_bs_type takes) */
extern bool pear_dictionary_get_bool(xpc_object_t d, const char *key);

static xpc_object_t endpoint_bs(const char *name, uint64_t type, uint64_t handle, const unsigned char *instance, uint64_t flags, uint8_t *kind)
{
	*kind = 0;
	flags |= (instance ? 0x20 : 0) | 0x200;
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", type);
	xpc_dictionary_set_uint64(d, "handle", handle);
	xpc_dictionary_set_uint64(d, "lookup-handle", 0);
	xpc_dictionary_set_uint64(d, "flags", flags);
	xpc_dictionary_set_string(d, "name", name);
	if (flags & 0x24) xpc_dictionary_set_uuid(d, "instance", instance);
	int err = event_routine(ROUTINE_ENDPOINT_LOOKUP, d, &reply);
	xpc_release(d);
	if (err) return NULL;	// 1, 3, 124, 156, 159 are quiet in Apple's; the others are logged by os_assumes, which has no output here
	mach_port_t port = MACH_PORT_NULL;
	bool nonlaunching = pear_dictionary_get_bool(reply, "non-launching");
	if (port_answer_key(reply, "port", XT(mach_send), &port)) { xpc_release(reply); return NULL; }
	xpc_release(reply);
	struct xpc_port_s *e = xpc_alloc(XT(endpoint), sizeof *e);
	e->port = port;
	*kind = nonlaunching ? 3 : 2;
	return (xpc_object_t)e;
}
XPC_EXPORT xpc_object_t xpc_endpoint_create_bs_named(const char *name, int privileged, uint8_t *kind)
{
	return endpoint_bs(name, privileged ? 1 : 7, 0, NULL, (uint64_t)privileged * 8, kind);
}
XPC_EXPORT xpc_object_t xpc_endpoint_create_bs_named_user(const char *name, uid_t uid, uint8_t *kind)
{
	return endpoint_bs(name, 2, uid, NULL, 0, kind);
}
XPC_EXPORT xpc_object_t xpc_endpoint_create_bs_service(const char *name, const unsigned char *instance, uint8_t *kind)
{
	return endpoint_bs(name, 5, (uint64_t)getpid(), instance, 0, kind);
}
// the job handle of the job that the endpoint belongs to: launchd routine 0x3f4 of the job interface, {endpoint} -> {job-handle}
XPC_EXPORT bool xpc_endpoint_get_bs_job_handle(xpc_object_t endpoint, unsigned char *uuid)
{
	mach_port_t p = ((struct xpc_port_s *)endpoint)->port;
	if (p == MACH_PORT_NULL || p == MACH_PORT_DEAD) return false;
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_mach_send(d, "endpoint", p);
	int err = event_routine(0x3f4, d, &reply);
	xpc_release(d);
	if (err) return false;
	const unsigned char *u = pear_dictionary_get_uuid(reply, "job-handle");
	if (u) memcpy(uuid, u, 16);
	xpc_release(reply);
	return u != NULL;
}

// the process asks launchd to check it in as the extension it is (UIKit apps: libxpc _launch_extension_check_in_live_4UIKit): service routine 0x2cc, {type 5, handle pid, self}
XPC_EXPORT void launch_extension_check_in_live_4UIKit(void)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 5);
	xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid());
	xpc_dictionary_set_value(d, "self", xpc_bool_create(true));
	if (!event_routine(0x2cc, d, &reply) && reply) xpc_release(reply);
	xpc_release(d);
}

// One message of a pipe's port that may also be a MIG request (libxpc: xpc_pipe_try_receive): ids 0x10000000 and 0x40000000 are XPC messages (*msg, and the port
// they came to in *recvp); any other id goes to demux(request, reply) as in a MIG server, and its reply is sent.  maxmsgsz is the size of the reply buffer.
XPC_EXPORT int xpc_pipe_try_receive(mach_port_t port, xpc_object_t *msg, mach_port_t *recvp, int (*demux)(mach_msg_header_t *, mach_msg_header_t *), mach_msg_size_t maxmsgsz, uint64_t flags)
{
	(void)flags;
	size_t size = maxmsgsz + 0x34;
	if (size < 0x1000) size = 0x1000;
	mach_msg_header_t *h = malloc(size);
	kern_return_t kr;
	for (;;) {
		kr = mach_msg(h, MACH_RCV_MSG | MACH_RCV_LARGE | MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) | MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT), 0, (mach_msg_size_t)size, port, 0, MACH_PORT_NULL);
		if (kr != MACH_RCV_TOO_LARGE) break;
		size = h->msgh_size + sizeof(mach_msg_audit_trailer_t);
		h = realloc(h, size);
	}
	if (kr) { free(h); return kr == MACH_RCV_PORT_DIED ? ENOTCONN : EIO; }
	if (h->msgh_size < 0x18) { mach_msg_destroy(h); free(h); return EINVAL; }
	if (h->msgh_id == 0x40000000 || h->msgh_id == XPC_MSGID) {
		mach_port_t local = h->msgh_local_port;
		struct xpc_received r;
		xpc_parse_message(h, false, &r);
		free(h);
		if (!r.msg || r.msg->isa != XT(dictionary)) { if (r.msg) xpc_release(r.msg); return EINVAL; }
		struct xpc_dict_s *d = (void *)r.msg;
		d->reply_port = r.reply;
		d->reply_id = r.id;
		d->token = r.token;
		d->has_token = true;
		d->subtype = 1;
		d->req_flags = (uint8_t)((r.id == 0x40000000) << 2);
		*recvp = local;
		*msg = r.msg;
		return 0;
	}
	// MIG (libxpc: __xpc_pipe_handle_mig)
	mach_msg_header_t *reply = calloc(1, maxmsgsz ? maxmsgsz : 0x100);
	int r = _xpc_pipe_handle_mig(h, reply, demux);
	free(reply);
	free(h);
	return r;
}

// libxpc: _xpc_receive_mach_msg_validate_hdr (measured over ids, remote ports and dispositions: test/validate_hdr_test.c): only the ids 0x10000000, 0x20000000, 0x30000000
// and 0x40000000 are valid; the remote port (the reply right of the sender) must be none or a send-once right, for 0x30000000 none
XPC_EXPORT bool xpc_receive_mach_msg_validate_hdr(mach_msg_header_t *h)
{
	uint32_t v = (uint32_t)h->msgh_id + 0xf0000000u;
	uint32_t cls = (v << 4) | (v >> 28);
	if (cls == 2) return h->msgh_remote_port == 0;	// 0x30000000
	if (cls == 0 || cls == 1 || cls == 3) return h->msgh_remote_port == 0 || (h->msgh_bits & 0x1f) == 0x12;	// 0x10000000, 0x20000000, 0x40000000: no right, or a send-once one
	return false;
}
