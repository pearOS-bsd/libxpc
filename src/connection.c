// SPDX-License-Identifier: BSD-2-Clause
// Connections.  The protocol (observed, docs/WIRE.md): a client makes two ports and sends 'w00t' to the service port with the receive right of the
// first (the server receives the client's messages on it) and a send right of the second (where the client receives).  A message that wants an
// answer carries a send-once right; the answer goes there with id 0x20000000.  The death of the peer is seen as a dead name of our send right.
#include "internal.h"
#include <syslog.h>
#include <Block.h>
#include <errno.h>
#ifndef MACH_NOTIFY_DEAD_NAME
#define MACH_NOTIFY_DEAD_NAME 0110	// <mach/notify.h>, which the open headers lack
#endif

extern void *_os_object_retain(void *);
extern void _os_object_release(void *);

enum { CLIENT_NAMED, CLIENT_ENDPOINT, LISTENER_NAMED, LISTENER_ANON, PEER };
#define LISTENER_FLAG 1
typedef void (^xpc_handler_t)(xpc_object_t);

struct pending {
	struct pending *next;
	mach_port_t port;
	dispatch_source_t source;
	xpc_handler_t handler;
	dispatch_queue_t rq;	// the queue of the reply handler (not retained: the source holds it until its cancel handler)
};
struct conn {
	XPC_HEADER;
	pthread_mutex_t lock;
	int kind;
	uint64_t flags;
	char *name;
	dispatch_queue_t q;		// events, one at a time
	dispatch_queue_t sendq;		// keeps the order of what is sent; suspended until the first resume
	xpc_handler_t handler;
	mach_port_t send;		// client and peer: send right to the other side's receive port
	mach_port_t recv;		// our receive port
	mach_port_t service;		// client: send right of the listener's port
	dispatch_mach_t source;		// the channel that receives on c->recv (Apple's libxpc: dispatch_mach)
	bool activated, cancelled, invalid_told;
	void *context;
	void (*finalizer)(void *);
	audit_token_t token;
	uid_t target_uid;
	struct pending *pending;
	uint64_t lookup_flags;		// what the connection tells launchd when it looks the service up
	unsigned char instance[16];
	bool event_channel;		// xpc_connection_set_event_channel: launchd delivers events to this listener
	uint64_t channel_token;		// ... and a client with a token reaches the subscriber of that event (xpc_event_publisher_fire)
	bool svc_client;		// xpc_connection_create(name): a service of the bundle of the process (launchd's pid domain), not a mach service
	bool legacy;			// xpc_connection_create_mach_service, xpc_connection_set_legacy: a mach service, not a service of the bundle (Apple's 0x4)
	bool internal;			// a connection of the library's own life cycle (_xpc_connection_create_internal_listener): the public activate, resume, suspend and cancel refuse it
	bool svc_listener;		// the listener of an XPC service (xpc_main): checks in with type 6, not 7
	uint8_t bs_type;		// xpc_connection_set_bs_type: 0 none, 1 TBD, 2 launching endpoint, 3 non-launching endpoint
	bool no_logging;		// __xpc_connection_set_logging(c, false)
	char *label;			// the name that sessions print (Apple: the label of the connection's queue)
	char *reason;			// why the connection became invalid (xpc_connection_copy_invalidation_reason)
	xpc_object_t peer_req;		// xpc_connection_set_peer_requirement: every message is checked against it; a listener passes it to its peers
	audit_token_t req_ok;		// the last sender that met it (Apple keeps a map of pid and pid version)
	bool req_ok_valid;
	struct conn *parent;		// a peer: the listener that made it (not retained; Apple's 0x88)
	bool termination_imminent;	// xpc_connection_enable_termination_imminent_event
	int sim_mode;			// xpc_connection_enable_sim2host_4sim: 2
	void *distorter;		// xpc_connection_set_distorter (a block)
	void *binprefs;			// xpc_connection_set_instance_binpref
	qos_class_t qos_floor, qos_fallback;	// applied to the channel when it is made (Apple sets them on its dispatch_mach, which is inactive until connected)
	int qos_relpri;
	xpc_object_t bootstrap[2];	// xpc_connection_set_bootstrap
};
#define C(x) ((struct conn *)(x))
#define OBJ(x) ((xpc_object_t)(x))

static void destroy_receive(mach_port_t p) { if (MACH_PORT_VALID(p)) mach_port_mod_refs(mach_task_self(), p, MACH_PORT_RIGHT_RECEIVE, -1); }
static void drop_send(mach_port_t p) { if (MACH_PORT_VALID(p) || p == MACH_PORT_DEAD) mach_port_deallocate(mach_task_self(), p); }
mach_port_t xpc_new_receive_port(void);
static mach_port_t new_receive(void) { return xpc_new_receive_port(); }
mach_port_t xpc_new_receive_port(void)
{
	mach_port_t p = MACH_PORT_NULL;
	if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p)) return MACH_PORT_NULL;
	mach_port_limits_t l = { .mpl_qlimit = MACH_PORT_QLIMIT_LARGE };
	mach_port_set_attributes(mach_task_self(), p, MACH_PORT_LIMITS_INFO, (mach_port_info_t)&l, MACH_PORT_LIMITS_INFO_COUNT);
	return p;
}

static struct conn *conn_new(int kind, const char *name, dispatch_queue_t target)
{
	struct conn *c = xpc_alloc(XT(connection), sizeof *c);
	pthread_mutex_init(&c->lock, NULL);
	c->kind = kind;
	// a listener has the audit token of its own process (libxpc: _xpc_get_self_audit_token), a client none yet: all ones, pid 0
	if (kind == LISTENER_NAMED || kind == LISTENER_ANON) {
		mach_msg_type_number_t cnt = TASK_AUDIT_TOKEN_COUNT;
		if (task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t)&c->token, &cnt)) memset(&c->token, 0xff, sizeof c->token);
	} else if (kind != PEER) {
		memset(&c->token, 0xff, sizeof c->token);
		c->token.val[5] = 0;
	}
	c->name = name ? strdup(name) : NULL;
	c->q = dispatch_queue_create("com.apple.xpc.connection", NULL);
	c->sendq = dispatch_queue_create("com.apple.xpc.connection.send", NULL);
	dispatch_suspend(c->sendq);
	if (target) dispatch_set_target_queue(c->q, target);
	return c;
}

// The handler that is running may replace itself (libsystem_containermanager does it on the invalid event: xpc_connection_set_event_handler from inside the old
// block): a call holds a reference of the block for its duration (crash of Finder and Calculator under our library: the block was freed under its own feet).
static void call_handler(struct conn *c, xpc_object_t event)
{
	pthread_mutex_lock(&c->lock);
	xpc_handler_t h = c->handler ? Block_copy(c->handler) : NULL;
	pthread_mutex_unlock(&c->lock);
	if (h) { h(event); Block_release(h); }
}

// runs the event handler on the connection's queue
static void deliver(struct conn *c, xpc_object_t event)	// takes a reference of event
{
	_os_object_retain(c);
	dispatch_async(c->q, ^{
		call_handler(c, event);
		xpc_release(event);
		_os_object_release(c);
	});
}

static void fail_pending(struct conn *c, xpc_object_t error);

// called with the lock held
static void drop_ports(struct conn *c)
{
	if (c->source) {
		dispatch_mach_t s = c->source;
		c->source = NULL;
		dispatch_mach_cancel(s);	// the event DISPATCH_MACH_CANCELED destroys the receive right
		dispatch_release(s);
	} else {
		destroy_receive(c->recv);
	}
	c->recv = MACH_PORT_NULL;
	drop_send(c->send);
	c->send = MACH_PORT_NULL;
}

static void invalidate(struct conn *c)
{
	pthread_mutex_lock(&c->lock);
	bool tell = !c->invalid_told;
	c->invalid_told = c->cancelled = true;
	drop_ports(c);
	drop_send(c->service);
	c->service = MACH_PORT_NULL;
	pthread_mutex_unlock(&c->lock);
	fail_pending(c, OBJ(&_xpc_error_connection_invalid));
	if (tell) deliver(c, OBJ(&_xpc_error_connection_invalid));
}

// the other side went away
static void peer_died(struct conn *c)
{
	// a peer is over; a client is told "interrupted" (a named one looks the name up again with its next message; one made from an endpoint
	// cannot, and becomes invalid then)
	if (c->kind == PEER) {
		pthread_mutex_lock(&c->lock);
		if (!c->reason) c->reason = strdup("Client is gone");
		pthread_mutex_unlock(&c->lock);
		invalidate(c);
		return;
	}
	pthread_mutex_lock(&c->lock);
	drop_ports(c);
	drop_send(c->service);
	c->service = MACH_PORT_NULL;	// the next message looks the name up again
	pthread_mutex_unlock(&c->lock);
	fail_pending(c, OBJ(&_xpc_error_connection_interrupted));
	deliver(c, OBJ(&_xpc_error_connection_interrupted));
}

static void watch_death(struct conn *c)
{
	mach_port_t previous = MACH_PORT_NULL;
	kern_return_t kr = mach_port_request_notification(mach_task_self(), c->send, MACH_NOTIFY_DEAD_NAME, 1, c->recv, MACH_MSG_TYPE_MAKE_SEND_ONCE, &previous);
	if (!kr) drop_send(previous);
}

static struct conn *peer_new(struct conn *listener, mach_port_t recv, mach_port_t send);

// PEAR_XPC_TRACE=1: what each connection receives and what a send returns (stderr)
// (a value that starts with / is a file the lines are appended to: a program may close or redirect its stderr)
static FILE *trace_fp(void)
{
	static FILE *f; static int t = -1;
	if (t < 0) {
		const char *v = getenv("PEAR_XPC_TRACE");
		f = !v ? NULL : v[0] == '/' ? fopen(v, "a") : stderr;
		if (f && f != stderr) setvbuf(f, NULL, _IOLBF, 0);
		t = f != NULL;
	}
	return f;
}
static unsigned trace_tid(void) { uint64_t t = 0; pthread_threadid_np(NULL, &t); return (unsigned)t; }
static bool trace_on(void) { return trace_fp() != NULL; }
#define TRACE(...) do { if (trace_on()) { fprintf(trace_fp(), "libxpc[%d.%x]: ", getpid(), trace_tid()); fprintf(trace_fp(), __VA_ARGS__); } } while (0)

static bool peer_allowed(struct conn *c, struct xpc_received *r);
// one message of the channel of c, on the queue of c and inside the callout of the channel: a handler that calls xpc_dictionary_handoff_reply is in the context that
// libdispatch needs for it
static void on_message(struct conn *c, mach_port_t port, struct xpc_received r)
{
	{
		TRACE("kind %d port %x received id %#x ports %zu msg %p\n", c->kind, port, r.id, (size_t)r.nports, (void *)r.msg);
		bool listener = c->kind == LISTENER_NAMED || c->kind == LISTENER_ANON;
		if (r.id == XPC_HANDSHAKE_MSGID && r.nports == 2) {
			if (listener) {
				struct conn *p = peer_new(c, r.ports[0], r.ports[1]);
				// Apple names the queue of a peer "<label of the listener>.peer[<pid>].<address>"; the label of an anonymous listener is "com.apple.xpc.anonymous.<address>"
				if (c->kind == LISTENER_ANON) asprintf(&p->label, "com.apple.xpc.anonymous.%p.peer[%d].%p", (void *)c, (int)r.token.val[5], (void *)p);
				else asprintf(&p->label, "%s.peer[%d].%p", c->name, (int)r.token.val[5], (void *)p);
				p->token = r.token;
				// the listener's handler gets the new connection; it must resume it
				call_handler(c, OBJ(p));
				xpc_release(OBJ(p));
			} else {
				destroy_receive(r.ports[0]);
				drop_send(r.ports[1]);
			}
		} else if (r.id == MACH_NOTIFY_DEAD_NAME && !r.msg) {
			// the notification gives one more reference of the dead name
			pthread_mutex_lock(&c->lock);
			mach_port_t dead = c->send;
			pthread_mutex_unlock(&c->lock);
			mach_port_type_t type = 0;
			if (MACH_PORT_VALID(dead) && !mach_port_type(mach_task_self(), dead, &type) && (type & MACH_PORT_TYPE_DEAD_NAME)) {
				mach_port_deallocate(mach_task_self(), dead);
				peer_died(c);
				return;
			}
		} else if (r.msg && !peer_allowed(c, &r)) {
			// the sender does not meet the requirement (libxpc: __xpc_connection_check_peer_requirement).  Measured: a peer of a listener is closed
			// without a word to its handler; a client is told XPC_ERROR_PEER_CODE_SIGNING_REQUIREMENT and can go on (a reply of that sender is the
			// same error), its handler is never told invalid because of it
			drop_send(r.reply);
			xpc_release(r.msg);
			if (c->kind == PEER) {
				pthread_mutex_lock(&c->lock);
				xpc_handler_t old = c->handler;
				c->handler = NULL;
				c->invalid_told = true;
				pthread_mutex_unlock(&c->lock);
				if (old) Block_release(old);
				invalidate(c);
				return;
			}
			call_handler(c, OBJ(&_xpc_error_peer_code_signing_requirement));
		} else if (r.msg) {
			if (!listener && r.msg->isa == XT(dictionary)) {
				struct xpc_dict_s *d = (void *)r.msg;
				d->reply_port = r.reply;
				d->reply_id = r.id;
				d->conn = (xpc_connection_t)_os_object_retain(c);
				d->token = r.token;
				d->has_token = true;
				xpc_dictionary_mark_received(d, r.id);
				c->token = r.token;
				call_handler(c, r.msg);
				xpc_release(r.msg);
			} else if (listener && r.msg->isa == XT(dictionary) && MACH_PORT_VALID(r.reply)) {
				// a message of an xpc pipe (no handshake): the listener gets a connection of its own for it, as Apple's libxpc does
				// (opendirectoryd, launchd's own services); it has no ports, the answer goes to the reply port of the message
				struct conn *p = conn_new(PEER, c->name, NULL);
				struct xpc_dict_s *d = (void *)r.msg;
				d->reply_port = r.reply;
				d->reply_id = r.id;
				d->conn = (xpc_connection_t)_os_object_retain(p);
				d->token = r.token;
				d->has_token = true;
				xpc_dictionary_mark_received(d, r.id);
				p->token = r.token;
				call_handler(c, OBJ(p));
				deliver(p, r.msg);	// gives the reference of the message away
				xpc_release(OBJ(p));
			} else {
				drop_send(r.reply);
				xpc_release(r.msg);
			}
		}
	}
}

// the peer requirement of the connection: true when there is none or the sender meets it.  The result is kept for the sender of the last message
// (same pid and pid version), as Apple's map does.
static bool peer_allowed(struct conn *c, struct xpc_received *r)
{
	pthread_mutex_lock(&c->lock);
	xpc_object_t req = c->peer_req;
	bool known = c->req_ok_valid && c->req_ok.val[5] == r->token.val[5] && c->req_ok.val[7] == r->token.val[7];
	pthread_mutex_unlock(&c->lock);
	if (!req || known) return true;
	char *why = NULL;
	bool ok = xpc_peer_requirement_match_token(req, &r->token, &why);
	free(why);
	if (ok) {
		pthread_mutex_lock(&c->lock);
		c->req_ok = r->token;
		c->req_ok_valid = true;
		pthread_mutex_unlock(&c->lock);
	}
	return ok;
}

// The channel on the receive right (dispatch_mach_create_f, dispatch_mach_connect): its handler is called on the queue of the connection for every message.
struct chan { struct conn *c; mach_port_t port; };
static void mach_event(void *ctx, dispatch_mach_reason_t reason, dispatch_mach_msg_t dmsg, mach_error_t error)
{
	struct chan *ch = ctx;
	struct conn *c = ch->c;
	(void)error;
	if (reason == DISPATCH_MACH_MESSAGE_RECEIVED) {
		mach_msg_header_t *h = dispatch_mach_msg_get_msg(dmsg, NULL);
		pthread_mutex_lock(&c->lock);
		bool live = !c->cancelled && c->recv == ch->port;
		pthread_mutex_unlock(&c->lock);
		if (!live) { mach_msg_destroy(h); return; }
		struct xpc_received r;
		xpc_parse_message(h, false, &r);
		on_message(c, ch->port, r);
	} else if (reason == DISPATCH_MACH_CANCELED) {
		destroy_receive(ch->port);
		_os_object_release(c);
		free(ch);
	}
}

// with the lock held: the channel that receives on c->recv
static void listen_locked(struct conn *c)
{
	struct chan *ch = malloc(sizeof *ch);
	ch->c = c;
	ch->port = c->recv;
	dispatch_mach_t dm = dispatch_mach_create_f("com.apple.xpc.connection", c->q, ch, mach_event);
	_os_object_retain(c);
	c->source = dm;
	if (c->qos_floor) dispatch_set_qos_class_floor((dispatch_object_t)dm, c->qos_floor, c->qos_relpri);
	if (c->qos_fallback) dispatch_set_qos_class_fallback((dispatch_object_t)dm, c->qos_fallback);
	dispatch_mach_connect(dm, ch->port, MACH_PORT_NULL, NULL);
}

static struct conn *peer_new(struct conn *listener, mach_port_t recv, mach_port_t send)
{
	struct conn *p = conn_new(PEER, listener->name, NULL);
	p->parent = listener;
	p->recv = recv;
	p->send = send;
	pthread_mutex_lock(&listener->lock);
	if (listener->peer_req) p->peer_req = xpc_retain(listener->peer_req);
	pthread_mutex_unlock(&listener->lock);
	mach_port_limits_t l = { .mpl_qlimit = MACH_PORT_QLIMIT_LARGE };
	mach_port_set_attributes(mach_task_self(), recv, MACH_PORT_LIMITS_INFO, (mach_port_info_t)&l, MACH_PORT_LIMITS_INFO_COUNT);
	return p;
}

// 'w00t' (docs/WIRE.md): to the service port, the receive right of SERVER (the service reads what the client sends there) and a send right of CLIENT (the
// service writes there).  A connection does it at its first send, a pipe made by name (xpc_pipe_create) at its first routine (libxpc: _xpc_connection_check_in_with_ports).
kern_return_t xpc_send_handshake(mach_port_t service, mach_port_t server, mach_port_t client)
{
	struct {
		mach_msg_header_t h;
		mach_msg_body_t b;
		mach_msg_port_descriptor_t d[2];
	} m = { 0 };
	m.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0) | MACH_MSGH_BITS_COMPLEX;
	m.h.msgh_size = sizeof m;
	m.h.msgh_remote_port = service;
	m.h.msgh_id = XPC_HANDSHAKE_MSGID;
	m.b.msgh_descriptor_count = 2;
	m.d[0] = (mach_msg_port_descriptor_t){ .name = server, .disposition = MACH_MSG_TYPE_MOVE_RECEIVE, .type = MACH_MSG_PORT_DESCRIPTOR };
	m.d[1] = (mach_msg_port_descriptor_t){ .name = client, .disposition = MACH_MSG_TYPE_MAKE_SEND, .type = MACH_MSG_PORT_DESCRIPTOR };
	return mach_msg(&m.h, MACH_SEND_MSG, sizeof m, 0, MACH_PORT_NULL, 0, MACH_PORT_NULL);
}

// with the lock held: a client gets its two ports and greets the listener
static bool connect_locked(struct conn *c)
{
	if (c->send) return true;
	if (c->kind != CLIENT_NAMED && c->kind != CLIENT_ENDPOINT) return false;
	TRACE("connect %s\n", c->name ? c->name : "?");
	for (int attempt = 0; attempt < 2; attempt++) {
		if (!c->service) {
			if (c->kind != CLIENT_NAMED) return false;
			int e = c->svc_client ? xpc_launchd_lookup_service(c->name, &c->service, c->lookup_flags) : c->event_channel ? xpc_launchd_lookup_channel(c->name, &c->service, c->channel_token) : xpc_launchd_lookup(c->name, &c->service, c->lookup_flags, c->target_uid, c->lookup_flags & 0x24 ? c->instance : NULL);
			if (e) {
				if (!c->reason) asprintf(&c->reason, "Connection init failed at lookup with error %d - %s", e, xpc_strerror(e));
				return false;
			}
		}
		mach_port_t server = new_receive(), client = new_receive();
		if (!server || !client || mach_port_insert_right(mach_task_self(), server, server, MACH_MSG_TYPE_MAKE_SEND)) return false;
		kern_return_t kr = xpc_send_handshake(c->service, server, client);
		if (!kr) {
			c->send = server;
			c->recv = client;
			watch_death(c);
			listen_locked(c);
			return true;
		}
		// not delivered: both rights of the first port and the second port are still ours
		drop_send(server);
		destroy_receive(server);
		destroy_receive(client);
		drop_send(c->service);
		c->service = MACH_PORT_NULL;
		if (c->kind != CLIENT_NAMED) return false;
	}
	return false;
}

/* ---- creation ---- */
XPC_EXPORT xpc_connection_t xpc_connection_create(const char *name, dispatch_queue_t target)
{
	struct conn *c = conn_new(name ? CLIENT_NAMED : LISTENER_ANON, name, target);
	c->svc_client = name != NULL;
	if (!name) {
		c->recv = new_receive();
		if (!c->recv || mach_port_insert_right(mach_task_self(), c->recv, c->recv, MACH_MSG_TYPE_MAKE_SEND)) abort();
		c->service = c->recv;
	}
	return OBJ(c);
}
XPC_EXPORT xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t target, uint64_t flags)
{
	struct conn *c = conn_new(flags & LISTENER_FLAG ? LISTENER_NAMED : CLIENT_NAMED, name, target);
	TRACE("create %s flags %#llx\n", name ? name : "?", (unsigned long long)flags);
	c->flags = flags;
	c->legacy = true;
	return OBJ(c);
}
// libxpc: __xpc_connection_create_internal_listener: the listener of an XPC service (name = the identifier of the service); xpc_main and xpc_handle_service
// activate it (xpc_connection_activate_internal), it checks in with launchd as a listener of type 6
xpc_connection_t xpc_connection_create_internal_listener(const char *name, dispatch_queue_t target)
{
	struct conn *c = conn_new(LISTENER_NAMED, name, target);
	c->flags = LISTENER_FLAG;
	c->svc_listener = true;
	c->internal = true;
	return OBJ(c);
}
XPC_EXPORT xpc_connection_t _xpc_connection_create_internal_listener(const char *name, dispatch_queue_t target) { return xpc_connection_create_internal_listener(name, target); }
// libxpc: xpc_connection_create_listener (xpc_listener_create makes its connection with it): a named listener, as xpc_connection_create_mach_service(.., LISTENER)
// without the "legacy" mark (measured: the same description, the same failure of the check-in; the mark only decides whether the domain is uncorked first)
XPC_EXPORT xpc_connection_t xpc_connection_create_listener(const char *name, dispatch_queue_t target)
{
	struct conn *c = conn_new(LISTENER_NAMED, name, target);
	c->flags = LISTENER_FLAG;
	return OBJ(c);
}
XPC_EXPORT xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t e)
{
	if (!e || e->isa != XT(endpoint)) abort();
	struct conn *c = conn_new(CLIENT_ENDPOINT, NULL, NULL);
	mach_port_t p = ((struct xpc_port_s *)e)->port;
	if (MACH_PORT_VALID(p) && !mach_port_mod_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND, 1)) c->service = p;
	return OBJ(c);
}
XPC_EXPORT xpc_object_t xpc_endpoint_create(xpc_connection_t x)
{
	struct conn *c = C(x);
	mach_port_t p = MACH_PORT_NULL;
	pthread_mutex_lock(&c->lock);
	if (c->kind == LISTENER_ANON || (c->kind == LISTENER_NAMED && c->recv)) {
		if (!mach_port_insert_right(mach_task_self(), c->recv, c->recv, MACH_MSG_TYPE_MAKE_SEND)) p = c->recv;
	} else if (c->kind == CLIENT_NAMED || c->kind == CLIENT_ENDPOINT) {
		if (!c->service && c->kind == CLIENT_NAMED) { if (c->svc_client) xpc_launchd_lookup_service(c->name, &c->service, c->lookup_flags); else xpc_launchd_lookup(c->name, &c->service, c->lookup_flags, c->target_uid, c->lookup_flags & 0x24 ? c->instance : NULL); }
		if (c->service && !mach_port_mod_refs(mach_task_self(), c->service, MACH_PORT_RIGHT_SEND, 1)) p = c->service;
	}
	pthread_mutex_unlock(&c->lock);
	if (!p) return NULL;
	struct xpc_port_s *e = xpc_alloc(XT(endpoint), sizeof *e);
	e->port = p;
	return OBJ(e);
}

/* ---- state ---- */
XPC_EXPORT void xpc_connection_set_event_handler(xpc_connection_t x, xpc_handler_t h)
{
	struct conn *c = C(x);
	xpc_handler_t nh = h ? Block_copy(h) : NULL;
	pthread_mutex_lock(&c->lock);
	xpc_handler_t old = c->handler;
	c->handler = nh;
	pthread_mutex_unlock(&c->lock);
	if (old) Block_release(old);
}
// libxpc: __xpc_connection_set_event_handler_f: the handler is a function; set after the activation it is still set, then API misuse (measured)
XPC_EXPORT void _xpc_connection_set_event_handler_f(xpc_connection_t x, void (*f)(xpc_object_t))
{
	struct conn *c = C(x);
	if (!x || x->isa != XT(connection)) return;
	xpc_handler_t nh = Block_copy(^(xpc_object_t e) { f(e); });
	pthread_mutex_lock(&c->lock);
	xpc_handler_t old = c->handler;
	bool activated = c->activated;
	c->handler = nh;
	pthread_mutex_unlock(&c->lock);
	if (old) Block_release(old);
	if (activated) xpc_api_misuse("_xpc_connection_set_event_handler_f called after connection activation");
}
XPC_EXPORT void xpc_connection_set_target_queue(xpc_connection_t x, dispatch_queue_t target)
{
	dispatch_set_target_queue(C(x)->q, target ? target : dispatch_get_global_queue(0, 0));
}
// the activation of the library's own connections (libxpc: __xpc_connection_activate_internal_listener)
void xpc_connection_activate_internal(xpc_connection_t x)
{
	struct conn *c = C(x);
	pthread_mutex_lock(&c->lock);
	if (c->activated) { pthread_mutex_unlock(&c->lock); return; }
	TRACE("activate %s kind %d\n", c->name ? c->name : "?", c->kind);
	c->activated = true;
	bool failed = false;
	if (!c->cancelled) {
		if (c->kind == LISTENER_NAMED) {
			int ce = c->recv ? 0 : c->svc_listener ? xpc_launchd_checkin_service(c->name, &c->recv) : xpc_launchd_checkin(c->name, &c->recv, c->flags, c->event_channel);	// (a sealed listener checked in already)
			if (ce) {
				failed = true;
				if (!c->reason) asprintf(&c->reason, "Connection init failed at listener activation with error %d - %s", ce, xpc_strerror(ce));
			}
			else listen_locked(c);
		} else if (c->kind == LISTENER_ANON) {
			listen_locked(c);
		} else if (c->kind == PEER && c->recv) {	// (a peer made for a pipe message has no ports)
			watch_death(c);
			listen_locked(c);
		} else if (c->kind == CLIENT_NAMED && !c->send && !connect_locked(c)) {
			// Apple: _xpc_connection_activate_if_needed -> _xpc_connection_init -> _xpc_connection_bootstrap_look_up_slow, on the thread that activates: the look-up
			// (which also starts an on-demand job: the Dock's look-ups of cfprefsd.agent, uninstall.service, dmd.policy at its activations) is made at once, and a service
			// that is not there makes the connection invalid ("failed to do a bootstrap look-up")
			failed = true;
		}
	}
	pthread_mutex_unlock(&c->lock);
	if (failed) invalidate(c);
	dispatch_resume(c->sendq);
}
// libxpc: the public calls refuse a connection of the library's own life cycle ("activate is not allowed on this connection.")
static void not_allowed(struct conn *c, const char *call)
{
	if (!c->internal) return;
	char buf[64];
	snprintf(buf, sizeof buf, "%s is not allowed on this connection.", call);
	xpc_api_misuse(buf);
}
XPC_EXPORT void xpc_connection_activate(xpc_connection_t x)
{
	not_allowed(C(x), "activate");
	xpc_connection_activate_internal(x);
}
XPC_EXPORT void xpc_connection_resume(xpc_connection_t x)
{
	struct conn *c = C(x);
	not_allowed(c, "resume");
	if (!c->activated) xpc_connection_activate_internal(x);
	else dispatch_resume(c->q);
}
XPC_EXPORT void xpc_connection_suspend(xpc_connection_t x) { not_allowed(C(x), "suspend"); dispatch_suspend(C(x)->q); }
XPC_EXPORT void xpc_connection_cancel(xpc_connection_t x)
{
	struct conn *c = C(x);
	not_allowed(c, "cancel");
	pthread_mutex_lock(&c->lock);
	if (!c->reason && !c->invalid_told) c->reason = strdup("xpc_connection_cancel()");
	pthread_mutex_unlock(&c->lock);
	invalidate(c);
}
// NULL while the connection is valid; the caller frees the string
XPC_EXPORT char *xpc_connection_copy_invalidation_reason(xpc_connection_t x)
{
	struct conn *c = C(x);
	pthread_mutex_lock(&c->lock);
	char *r = c->invalid_told && c->reason ? strdup(c->reason) : NULL;
	pthread_mutex_unlock(&c->lock);
	return r;
}
void xpc_connection_dispose(xpc_connection_t x)
{
	struct conn *c = C(x);
	// no source holds the object any more
	drop_send(c->send);
	drop_send(c->service != c->recv ? c->service : MACH_PORT_NULL);
	destroy_receive(c->recv);
	if (c->handler) Block_release(c->handler);
	if (c->peer_req) xpc_release(c->peer_req);
	if (c->distorter) Block_release(c->distorter);
	free(c->binprefs);
	for (int i = 0; i < 2; i++) if (c->bootstrap[i]) xpc_release(c->bootstrap[i]);
	if (!c->activated) dispatch_resume(c->sendq);
	dispatch_release(c->sendq);
	dispatch_release(c->q);
	if (c->finalizer && c->context) c->finalizer(c->context);
	free(c->name);
	free(c->label);
	free(c->reason);
	pthread_mutex_destroy(&c->lock);
}

/* ---- sending ---- */
// the send-once right that a reply dictionary carries, taken out of it
static mach_port_t take_reply(xpc_object_t m)
{
	if (!m || m->isa != XT(dictionary)) return MACH_PORT_NULL;
	struct xpc_dict_s *d = (void *)m;
	if (d->reply_id) return MACH_PORT_NULL;	// a received message: its right is for create_reply
	mach_port_t p = d->reply_port;
	d->reply_port = MACH_PORT_NULL;
	return p;
}
bool xpc_send_reply(xpc_object_t reply)
{
	mach_port_t p = take_reply(reply);
	if (!p) return false;
	if (xpc_send(p, MACH_MSG_TYPE_MOVE_SEND_ONCE, 0, 0, XPC_REPLY_MSGID, reply, 0, 0)) drop_send(p);
	return true;
}

static void send_message_id(xpc_connection_t x, xpc_object_t m, mach_msg_id_t id);
XPC_EXPORT void xpc_connection_send_message(xpc_connection_t x, xpc_object_t m)
{
	if (!m || m->isa != XT(dictionary)) abort();
	if (xpc_send_reply(m)) return;
	send_message_id(x, m, XPC_MSGID);
}
// a notification is a message with id 0x30000000 that nobody answers (decompiled: _xpc_connection_send_notification)
XPC_EXPORT void xpc_connection_send_notification(xpc_connection_t x, xpc_object_t m)
{
	if (!m || m->isa != XT(dictionary)) xpc_api_misuse("Notification types other than dictionaries are not supported.");
	if (((struct xpc_dict_s *)m)->reply_id == XPC_REPLY_MSGID) xpc_api_misuse("Reply messages must not be sent as notifications; use xpc_dictionary_send_reply()");
	send_message_id(x, m, 0x30000000);
}
static void send_message_id(xpc_connection_t x, xpc_object_t m, mach_msg_id_t id)
{
	struct conn *c = C(x);
	xpc_check_sendable(m);
	xpc_object_t copy = xpc_copy(m);
	_os_object_retain(c);
	dispatch_async(c->sendq, ^{
		for (int attempt = 0; attempt < 2; attempt++) {
			pthread_mutex_lock(&c->lock);
			bool ok = !c->cancelled && connect_locked(c);
			mach_port_t dest = ok ? c->send : MACH_PORT_NULL;
			if (ok) mach_port_mod_refs(mach_task_self(), dest, MACH_PORT_RIGHT_SEND, 1);
			bool dead = !c->cancelled && !ok && c->kind != LISTENER_NAMED && c->kind != LISTENER_ANON;
			pthread_mutex_unlock(&c->lock);
			if (!ok) { if (dead) invalidate(c); break; }
			kern_return_t kr = xpc_send(dest, MACH_MSG_TYPE_COPY_SEND, 0, 0, id, copy, 0, 0);
			TRACE("kind %d (%s) send to %x: %s\n", c->kind, c->name ? c->name : "?", dest, kr ? mach_error_string(kr) : "ok");
			drop_send(dest);
			if (kr != MACH_SEND_INVALID_DEST) break;
			peer_died(c);
		}
		xpc_release(copy);
		_os_object_release(c);
	});
}

// sends m asking for an answer; returns the receive right where it will come, or MACH_PORT_NULL
static mach_port_t send_with_reply_port(struct conn *c, xpc_object_t m)
{
	xpc_check_sendable(m);
	pthread_mutex_lock(&c->lock);
	bool ok = !c->cancelled && connect_locked(c);
	mach_port_t dest = ok ? c->send : MACH_PORT_NULL;
	if (ok) mach_port_mod_refs(mach_task_self(), dest, MACH_PORT_RIGHT_SEND, 1);
	bool dead = !c->cancelled && !ok;
	pthread_mutex_unlock(&c->lock);
	if (!ok) { if (dead) invalidate(c); return MACH_PORT_NULL; }
	mach_port_t reply = xpc_new_reply_port();
	kern_return_t kr = xpc_send(dest, MACH_MSG_TYPE_COPY_SEND, reply, MACH_MSG_TYPE_MAKE_SEND_ONCE, XPC_MSGID, m, 0, 0);
	TRACE("send with reply to %s (%x), reply port %x: %s\n", c->name ? c->name : "?", dest, reply, kr ? mach_error_string(kr) : "ok");
	drop_send(dest);
	if (kr) {
		destroy_receive(reply);
		if (kr == MACH_SEND_INVALID_DEST) peer_died(c);
		return MACH_PORT_NULL;
	}
	return reply;
}
static xpc_object_t answer_of(struct conn *c, struct xpc_received *r)
{
	if (!r->msg) return OBJ(&_xpc_error_connection_interrupted);	// the send-once right was destroyed
	drop_send(r->reply);
	if (!peer_allowed(c, r)) {	// a reply of a sender that does not meet the requirement: the caller gets the error
		xpc_release(r->msg);
		return OBJ(&_xpc_error_peer_code_signing_requirement);
	}
	c->token = r->token;
	if (r->msg->isa == XT(dictionary)) {
		struct xpc_dict_s *d = (void *)r->msg;
		d->token = r->token;
		d->has_token = true;
		d->conn = (xpc_connection_t)_os_object_retain(c);
	}
	return r->msg;
}

// takes a pending entry off the list; only one caller gets true
static bool unlink_pending(struct conn *c, struct pending *p)
{
	bool found = false;
	pthread_mutex_lock(&c->lock);
	for (struct pending **pp = &c->pending; *pp; pp = &(*pp)->next)
		if (*pp == p) { *pp = p->next; found = true; break; }
	pthread_mutex_unlock(&c->lock);
	return found;
}
// the reply handler of a pending reply, as a block of its queue; takes the reference of the value
static void deliver_reply(struct pending *p, xpc_object_t value)
{
	xpc_handler_t h = Block_copy(p->handler);
	dispatch_queue_t q = p->rq;
	dispatch_retain(q);
	dispatch_async(q, ^{
		h(value);
		xpc_release(value);
		Block_release(h);
		dispatch_release(q);
	});
}
static void fail_pending(struct conn *c, xpc_object_t error)
{
	for (;;) {
		pthread_mutex_lock(&c->lock);
		struct pending *p = c->pending;
		if (p) c->pending = p->next;
		pthread_mutex_unlock(&c->lock);
		if (!p) return;
		dispatch_source_t s = p->source;
		deliver_reply(p, xpc_retain(error));
		dispatch_source_cancel(s);
	}
}

XPC_EXPORT void xpc_connection_send_message_with_reply(xpc_connection_t x, xpc_object_t m, dispatch_queue_t replyq, xpc_handler_t h)
{
	struct conn *c = C(x);
	if (!m || m->isa != XT(dictionary)) abort();
	xpc_object_t copy = xpc_copy(m);
	xpc_handler_t handler = Block_copy(h);
	dispatch_queue_t rq = replyq ? replyq : c->q;
	dispatch_retain(rq);
	_os_object_retain(c);
	dispatch_async(c->sendq, ^{
		mach_port_t port = send_with_reply_port(c, copy);
		xpc_release(copy);
		if (!port) {
			dispatch_async(rq, ^{
				handler(OBJ(&_xpc_error_connection_invalid));
				Block_release(handler);
				dispatch_release(rq);
				_os_object_release(c);
			});
			return;
		}
		struct pending *p = calloc(1, sizeof *p);
		p->port = port;
		p->handler = handler;
		p->rq = rq;
		p->source = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_RECV, port, 0, rq);
		dispatch_source_set_event_handler(p->source, ^{
			struct xpc_received r;
			if (xpc_recv(port, MACH_RCV_TIMEOUT, 0, &r)) return;
			if (unlink_pending(c, p)) {
				xpc_object_t a = answer_of(c, &r);
				// the handler runs as a block of the queue, not inside the event handler of the source: BoardServices asserts
				// dispatch_assert_queue_barrier(queue) in a reply handler (SystemUIServer died on it)
				deliver_reply(p, a);
				dispatch_source_cancel(p->source);
			} else if (r.msg) {
				xpc_release(r.msg);
			}
		});
		dispatch_source_set_cancel_handler(p->source, ^{
			destroy_receive(port);
			// after the handler that may still be queued
			dispatch_async(c->q, ^{
				Block_release(p->handler);
				dispatch_release(p->source);
				free(p);
				_os_object_release(c);
			});
			dispatch_release(rq);
		});
		pthread_mutex_lock(&c->lock);
		p->next = c->pending;
		c->pending = p;
		pthread_mutex_unlock(&c->lock);
		dispatch_activate(p->source);
	});
}

XPC_EXPORT xpc_object_t xpc_connection_send_message_with_reply_sync(xpc_connection_t x, xpc_object_t m)
{
	struct conn *c = C(x);
	if (!m || m->isa != XT(dictionary) || !c->activated) abort();
	__block mach_port_t port = MACH_PORT_NULL;
	dispatch_sync(c->sendq, ^{ port = send_with_reply_port(c, m); });
	if (!port) return OBJ(&_xpc_error_connection_invalid);
	struct xpc_received r;
	xpc_object_t a = OBJ(&_xpc_error_connection_interrupted);
	if (!xpc_recv(port, 0, 0, &r)) a = answer_of(c, &r);
	destroy_receive(port);
	return a;
}

XPC_EXPORT void xpc_connection_send_barrier(xpc_connection_t x, dispatch_block_t b)
{
	struct conn *c = C(x);
	dispatch_block_t copy = Block_copy(b);
	_os_object_retain(c);
	dispatch_async(c->sendq, ^{
		dispatch_async(c->q, ^{
			copy();
			Block_release(copy);
			_os_object_release(c);
		});
	});
}

/* ---- who is at the other end ---- */
XPC_EXPORT const char *xpc_connection_get_name(xpc_connection_t c) { return C(c)->name; }
XPC_EXPORT uid_t xpc_connection_get_euid(xpc_connection_t c) { return C(c)->token.val[1]; }
XPC_EXPORT gid_t xpc_connection_get_egid(xpc_connection_t c) { return C(c)->token.val[2]; }
// xpc_connection_copy_bundle_id: the attributes of the peer from launchd (service routine 0x2c8 of the interface 2, libxpc: __xpc_connection_copy_attrs with pid -1), key
// "bundle-id"; a connection with a send right asks by that right ("service-port"), one with a known peer by its pid, a client without a connection yet by its own pid and
// the label of its queue.  NULL when launchd has no answer (it has none for most services: measured on macOS 26.7.2 with cfprefsd, containermanagerd).
XPC_EXPORT char *xpc_connection_copy_bundle_id(xpc_connection_t x)
{
	struct conn *c = C(x);
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	pthread_mutex_lock(&c->lock);
	mach_port_t sp = c->send;
	pid_t peer = (pid_t)c->token.val[5];
	pthread_mutex_unlock(&c->lock);
	if (MACH_PORT_VALID(sp)) xpc_dictionary_set_mach_send(d, "service-port", sp);
	else if (peer) { xpc_dictionary_set_int64(d, "pid", peer); xpc_dictionary_set_int64(d, "token.pid", peer); }
	else { xpc_dictionary_set_uint64(d, "type", 5); xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid()); xpc_dictionary_set_string(d, "name", dispatch_queue_get_label(c->q)); }
	char *r = NULL;
	if (!xpc_launchd_routine(0x2c8, d, &reply) && reply) {
		xpc_object_t attrs = xpc_dictionary_get_value(reply, "attrs");
		const char *b = attrs && ((struct xpc_obj *)attrs)->isa == XT(dictionary) ? pear_dictionary_get_string(attrs, "bundle-id") : NULL;
		if (b) r = strdup(b);
	}
	if (reply) xpc_release(reply);
	xpc_release(d);
	return r;
}
XPC_EXPORT pid_t xpc_connection_get_pid(xpc_connection_t c) { return (pid_t)C(c)->token.val[5]; }
XPC_EXPORT pid_t xpc_connection_get_asid(xpc_connection_t c) { return (pid_t)C(c)->token.val[6]; }
XPC_EXPORT void xpc_connection_get_audit_token(xpc_connection_t c, audit_token_t *t) { *t = C(c)->token; }
XPC_EXPORT void xpc_connection_set_context(xpc_connection_t c, void *context) { C(c)->context = context; }
XPC_EXPORT void *xpc_connection_get_context(xpc_connection_t c) { return C(c)->context; }
static void set_live_check(struct conn *c, const char *what)
{
	if (c->activated) xpc_api_misuse(what);
}
XPC_EXPORT void xpc_connection_set_instance(xpc_connection_t x, const unsigned char *uuid)
{
	struct conn *c = C(x);
	set_live_check(c, "Attempt to set instance on a live connection.");
	if (c->kind == LISTENER_NAMED || c->kind == LISTENER_ANON) xpc_api_misuse("Attempt to set instance on a listening connection.");
	c->lookup_flags |= 4;
	memcpy(c->instance, uuid, 16);
}
XPC_EXPORT void xpc_connection_set_oneshot_instance(xpc_connection_t x, const unsigned char *uuid)
{
	xpc_connection_set_instance(x, uuid);
	C(x)->lookup_flags = (C(x)->lookup_flags & ~4ull) | 0x20;
}
XPC_EXPORT void xpc_connection_get_instance(xpc_connection_t x, unsigned char *uuid) { memcpy(uuid, C(x)->instance, 16); }
XPC_EXPORT void xpc_connection_set_non_launching(xpc_connection_t x, bool non_launching)
{
	struct conn *c = C(x);
	set_live_check(c, "Attempt to change the non-launching property on a live connection.");
	c->lookup_flags = non_launching ? c->lookup_flags | 0x80 : c->lookup_flags & ~0x80ull;
}
XPC_EXPORT void xpc_connection_set_privileged(xpc_connection_t x)
{
	struct conn *c = C(x);
	set_live_check(c, "Attempt to set privileged bit on a live connection.");
	if (c->target_uid) xpc_api_misuse("Attempt to set privileged bit on a connection targetting a specific user.");
	c->lookup_flags |= 8;
}
XPC_EXPORT void xpc_connection_set_event_channel(xpc_connection_t x, uint64_t channel)
{
	if (C(x)->kind == PEER) xpc_api_misuse("Can't set event channel on peer connection");
	C(x)->event_channel = true;
	C(x)->channel_token = channel;
}
XPC_EXPORT void xpc_connection_set_finalizer_f(xpc_connection_t c, void (*f)(void *)) { C(c)->finalizer = f; }
XPC_EXPORT void xpc_connection_set_target_uid(xpc_connection_t x, uid_t uid)
{
	struct conn *c = C(x);
	if (!c->legacy) xpc_api_misuse("Attempt to set target UID on a non-MachService connection.");
	if (c->activated) xpc_api_misuse("Attempt to set target UID on a live connection.");
	c->target_uid = uid;
}
XPC_EXPORT void xpc_connection_set_legacy(xpc_connection_t x)
{
	if (C(x)->activated) xpc_api_misuse("Attempt to set non-bundled on a live connection.");
	C(x)->legacy = true;
}

/* ---- the answer to a received message ---- */
XPC_EXPORT xpc_object_t xpc_dictionary_create_reply(xpc_object_t m)
{
	if (!m || m->isa != XT(dictionary)) return NULL;
	struct xpc_dict_s *d = (void *)m;
	if (!d->reply_id || !MACH_PORT_VALID(d->reply_port)) return NULL;
	struct xpc_dict_s *r = (void *)xpc_dictionary_create(NULL, NULL, 0);
	r->reply_port = d->reply_port;
	d->reply_port = MACH_PORT_NULL;
	r->subtype = 2;	// the request moves to the reply, with its transaction (measured: the request has none afterwards)
	r->req_flags = d->req_flags;
	d->req_flags &= (uint8_t)~2;
	if (d->conn) r->conn = (xpc_connection_t)_os_object_retain(d->conn);
	return (xpc_object_t)r;
}
XPC_EXPORT xpc_connection_t xpc_dictionary_get_remote_connection(xpc_object_t m)
{
	return m && m->isa == XT(dictionary) ? ((struct xpc_dict_s *)m)->conn : NULL;
}
XPC_EXPORT void xpc_dictionary_get_audit_token(xpc_object_t m, audit_token_t *t)
{
	memset(t, 0, sizeof *t);
	if (m && m->isa == XT(dictionary) && ((struct xpc_dict_s *)m)->has_token) *t = ((struct xpc_dict_s *)m)->token;
}

/* ---- bootstrap type, logging, kill (libxpc, decompiled; measured in test/bs_names_test.c) ---- */
#define REQUIRE_CONN(x) do { if (!(x) || (x)->isa != XT(connection)) xpc_api_misuse("Given object not of required type."); } while (0)
// 0 none, 1 TBD (named connections only), 2 and 3 specific (a connection from an endpoint or an anonymous listener only)
XPC_EXPORT void xpc_connection_set_bs_type(xpc_connection_t x, int type)
{
	REQUIRE_CONN(x);
	struct conn *c = C(x);
	if (c->activated) xpc_api_misuse("Attempt to change the bs_managed propertyon a live connection.");
	bool unnamed = c->kind == CLIENT_ENDPOINT || c->kind == LISTENER_ANON;
	if (unnamed && (type & 0xff) == 1) xpc_api_misuse("Cannot set TBD when from endpoint or anon.");
	if (!unnamed && ((type & 0xfe) == 2)) xpc_api_misuse("Cannot set specific when not from endpoint.");
	c->bs_type = (uint8_t)(type & 3);
}
XPC_EXPORT int xpc_connection_get_bs_type(xpc_connection_t x)
{
	REQUIRE_CONN(x);
	return C(x)->bs_type;
}
XPC_EXPORT void __xpc_connection_set_logging(xpc_connection_t x, bool on)
{
	REQUIRE_CONN(x);
	C(x)->no_logging = !on;
}
// A listener is made ready (libxpc: __xpc_connection_activate_if_needed(c, 0, 1), "readying"): it has its receive right, and its endpoint is handed out, but it
// does not receive before xpc_connection_activate (measured: a message sent through the endpoint is answered only after the activation).
XPC_EXPORT xpc_object_t xpc_connection_bs_seal_listener(xpc_connection_t x)
{
	REQUIRE_CONN(x);
	struct conn *c = C(x);
	if (c->kind != LISTENER_ANON && c->kind != LISTENER_NAMED) xpc_api_misuse("Sealing is only possible for listeners.");
	pthread_mutex_lock(&c->lock);
	bool failed = c->kind == LISTENER_NAMED && !c->recv && (c->svc_listener ? xpc_launchd_checkin_service(c->name, &c->recv) : xpc_launchd_checkin(c->name, &c->recv, c->flags, c->event_channel));
	pthread_mutex_unlock(&c->lock);
	return failed ? NULL : xpc_endpoint_create(x);
}
// launchd routine 0x32c of the domain: {type 5, handle pid, name = label of the connection's queue, signal}; failures other than ESRCH and ENOENT... are logged
XPC_EXPORT void xpc_connection_kill(xpc_connection_t x, int sig)
{
	REQUIRE_CONN(x);
	struct conn *c = C(x);
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	const char *label = c->name;
	xpc_dictionary_set_uint64(d, "type", 5);
	xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid());
	xpc_dictionary_set_string(d, "name", label ? label : "");
	xpc_dictionary_set_int64(d, "signal", sig);
	int err = xpc_launchd_routine(0x32c, d, &reply);
	if (err) {
		if (err != 3 && err != 0x25)
			syslog(LOG_ERR, "Could not signal service %s: %d: %s", label ? label : "(null)", err, xpc_strerror(err));
	} else if (reply) xpc_release(reply);
	xpc_release(d);
}
/* ---- what sessions need (libxpc: _xpc_connection_is_invalid, _xpc_connection_extract_connection, _xpc_connection_pretty_name, xpc_connection_set_peer_requirement) ---- */
bool xpc_connection_is_invalid(xpc_connection_t x)
{
	struct conn *c = C(x);
	pthread_mutex_lock(&c->lock);
	bool r = c->invalid_told || c->cancelled;
	pthread_mutex_unlock(&c->lock);
	return r;
}
// Apple's xpc_connection_activate looks a named service up at once: a service that is not there makes the connection invalid before the call returns
// (measured: xpc_session_activate on a missing mach service gives "Connection init failed at lookup with error 3 - No such process").  The other
// connections look it up with their first message; this one does it here, for the sessions.
bool xpc_connection_activate_checked(xpc_connection_t x)
{
	struct conn *c = C(x);
	xpc_connection_activate(x);
	pthread_mutex_lock(&c->lock);
	bool bad = false;
	if (!c->cancelled && (c->kind == CLIENT_NAMED || c->kind == CLIENT_ENDPOINT) && !c->send && !connect_locked(c)) bad = true;
	pthread_mutex_unlock(&c->lock);
	if (bad) invalidate(c);
	return !xpc_connection_is_invalid(x);
}
// the connection is taken out of its owner: the old event handler is told it is invalid and let go (Apple: _xpc_connection_extract_connection)
xpc_connection_t xpc_connection_extract(xpc_connection_t x, bool *is_peer)
{
	struct conn *c = C(x);
	if (is_peer) *is_peer = c->kind == PEER;
	pthread_mutex_lock(&c->lock);
	xpc_handler_t h = c->handler;
	c->handler = NULL;
	pthread_mutex_unlock(&c->lock);
	if (h) {
		h(OBJ(&_xpc_error_connection_invalid));
		Block_release(h);
	}
	return x;
}
const char *xpc_connection_pretty_name(xpc_connection_t x)
{
	struct conn *c = C(x);
	if (c->label) return c->label;
	if (c->kind == LISTENER_ANON || c->kind == CLIENT_ENDPOINT) return "(anonymous)";
	return c->name;
}
XPC_EXPORT void xpc_connection_set_peer_requirement(xpc_connection_t x, xpc_object_t requirement)
{
	struct conn *c = C(x);
	pthread_mutex_lock(&c->lock);
	bool twice = c->peer_req != NULL;
	if (!twice) c->peer_req = xpc_retain(requirement);
	pthread_mutex_unlock(&c->lock);
	if (twice) xpc_api_misuse("xpc_connection_set_peer_* family must be called no more than once on a given connection");
}
bool xpc_connection_has_peer_requirement(xpc_connection_t x) { return C(x)->peer_req != NULL; }

/* ---- names that were stubs (round 5, agent E): decompiled in Apple's libxpc, measured with test/connection2_test.c ---- */
extern xpc_object_t xpc_dictionary_create(const char *const *, const xpc_object_t *, size_t);
extern xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t);
extern int xpc_launchd_routine(int, xpc_object_t, xpc_object_t *);
extern xpc_object_t xpc_dictionary_get_value(xpc_object_t, const char *);
extern const unsigned char *pear_dictionary_get_uuid(xpc_object_t, const char *);
extern void xpc_binprefs_add(void *, int, int);
extern void *xpc_binprefs_copy(const void *);
extern uint32_t xpc_binprefs_count(const void *);

static void require_connection(xpc_object_t x)
{
	if (!x || x->isa != XT(connection)) {
		char buf[256];
		snprintf(buf, sizeof buf, "Given object not of required type. Given: %s, required: %s", xpc_type_get_name(x ? x->isa : NULL), xpc_type_get_name(XT(connection)));
		xpc_api_misuse(buf);
	}
}
XPC_EXPORT mach_port_t _xpc_connection_get_recvp_4test(xpc_connection_t x) { return C(x)->recv; }
XPC_EXPORT xpc_connection_t _xpc_connection_get_parent_4test(xpc_connection_t x) { return OBJ(C(x)->parent); }
XPC_EXPORT uint64_t xpc_connection_get_filter_policy_id_4test(xpc_connection_t x)
{
	if (C(x)->kind != PEER) xpc_api_misuse("Only peer connections have a filter policy");
	return 0;
}
XPC_EXPORT void xpc_connection_set_qos_class_floor(xpc_connection_t x, qos_class_t qos, int relpri)
{
	require_connection(x);
	C(x)->qos_floor = qos;
	C(x)->qos_relpri = relpri;
}
XPC_EXPORT void xpc_connection_set_qos_class_fallback(xpc_connection_t x, qos_class_t qos)
{
	require_connection(x);
	C(x)->qos_fallback = qos;
}
XPC_EXPORT void xpc_connection_enable_termination_imminent_event(xpc_connection_t x)
{
	require_connection(x);
	if (C(x)->activated) xpc_api_misuse("Attempt to enable termination-imminent event on a live connection.");
	C(x)->termination_imminent = true;
}
XPC_EXPORT void xpc_connection_enable_sim2host_4sim(xpc_connection_t x)
{
	require_connection(x);
	if (C(x)->activated) xpc_api_misuse("Attempt to change the sim-to-host mode on a live connection.");
	C(x)->sim_mode = 2;
}
XPC_EXPORT void xpc_connection_set_distorter(xpc_connection_t x, void *block)
{
	require_connection(x);
	if (C(x)->distorter) Block_release(C(x)->distorter);
	C(x)->distorter = Block_copy(block);
}
XPC_EXPORT void xpc_connection_set_instance_binpref(xpc_connection_t x, void *binprefs)
{
	struct conn *c = C(x);
	if (c->activated) xpc_api_misuse("Attempt to set instance binpref on a live connection.");
	if (c->kind == LISTENER_NAMED || c->kind == LISTENER_ANON) xpc_api_misuse("Attempt to set instance binpref on a listening connection.");
	if (c->kind == CLIENT_NAMED) xpc_api_misuse("Attempt to set instance binpref on a MachService connection.");
	unsigned char zero[16] = { 0 };
	if (!memcmp(c->instance, zero, 16)) xpc_api_misuse("Attempt to set binpref on a connection without instance uuid.");
	c->binprefs = xpc_binprefs_copy(binprefs);
	if (xpc_binprefs_count(c->binprefs) < 4) xpc_binprefs_add(c->binprefs, -1, -1);
}
// the instance of the service that a peer connection talks to (libxpc: __xpc_get_service_instance: launchd service routine 0x2d0 by pid)
static bool service_instance_of_pid(int pid, unsigned char *uuid)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_int64(d, "pid", pid);
	int err = xpc_launchd_routine(0x2d0, d, &reply);
	xpc_release(d);
	if (err) return false;
	const unsigned char *u = pear_dictionary_get_uuid(reply, "instance");
	if (u) memcpy(uuid, u, 16);
	xpc_release(reply);
	return u != NULL;
}
XPC_EXPORT bool xpc_connection_get_peer_instance(xpc_connection_t x, unsigned char *uuid)
{
	require_connection(x);
	if (C(x)->kind != PEER) xpc_api_misuse("xpc_connection_get_peer_instance() must be called on a peer connection.");
	return service_instance_of_pid((int)C(x)->token.val[5], uuid);
}
XPC_EXPORT bool xpc_get_instance(unsigned char *uuid) { return service_instance_of_pid(getpid(), uuid); }
XPC_EXPORT xpc_object_t xpc_endpoint_create_bs_from_port(mach_port_t p)
{
	if (!MACH_PORT_VALID(p)) xpc_api_misuse("Cannot create endpoint from invalid mach port.");
	struct xpc_port_s *o = xpc_alloc(XT(endpoint), sizeof *o);
	o->port = p;
	return OBJ(o);
}
XPC_EXPORT xpc_object_t xpc_endpoint_create_mach_port_4sim(mach_port_t p) { return xpc_endpoint_create_bs_from_port(p); }
XPC_EXPORT mach_port_t xpc_endpoint_copy_listener_port_4sim(xpc_endpoint_t e)
{
	mach_port_t p = ((struct xpc_port_s *)e)->port;
	if (!MACH_PORT_VALID(p)) return MACH_PORT_DEAD;
	kern_return_t kr = mach_port_mod_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND, 1);
	return kr == KERN_SUCCESS ? p : MACH_PORT_DEAD;
}

int xpc_connection_peer_pid(xpc_connection_t x) { struct conn *c = C(x); return c->kind == PEER ? (int)c->token.val[5] : 0; }
mach_port_t xpc_connection_service_port(xpc_connection_t x) { struct conn *c = C(x); return c->kind == CLIENT_NAMED || c->kind == CLIENT_ENDPOINT ? c->service : MACH_PORT_NULL; }
