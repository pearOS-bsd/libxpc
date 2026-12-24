// SPDX-License-Identifier: BSD-2-Clause
// Event publishers (libxpc: xpc_event_publisher_*): a process that owns an event stream.  Decompiled from Apple's libxpc 3102.160.5 (macOS 26.7.2); the routines
// are launchd's event routines of the bootstrap port: 0x192 name of a token {stream, token} -> {name}, 0x193 the subscriptions {stream} -> {events: [token,
// descriptor, ...], initial-load-completed}, 0x194 the keepalive state {stream, token, state}, 0x196 "tell me when the subscriptions change" {stream}, answered to a
// port of the publisher (xpc_pipe_routine_async), 0x197 the asid of the subscriber {stream, token} -> {asid}, 0x198 set an event {stream, token, flags, subscriber-pid,
// descriptor} -> {token}, 0x199 copy an event {stream, token, subscriber-pid} -> {event}, 0x19c create a subscription {stream, name, descriptor, subscriber-pid} -> {token}.
// An event is fired over a connection to the stream with the event channel mark of the token.
#include "internal.h"
#include <errno.h>
#include <syslog.h>

typedef void (^xpc_handler_t)(xpc_object_t);
typedef void (^pub_handler_t)(int action, uint64_t token, xpc_object_t descriptor);	// action 0 a subscription is new, 1 it is gone, 2 the first list arrived
extern xpc_object_t xpc_array_create_empty(void);
extern xpc_object_t xpc_dictionary_create_empty(void);
extern xpc_object_t xpc_array_get_value(xpc_object_t a, size_t i);
extern size_t xpc_array_get_count(xpc_object_t a);
extern uint64_t xpc_array_get_uint64(xpc_object_t a, size_t i);
extern bool pear_dictionary_get_bool(xpc_object_t d, const char *key);
extern void xpc_dictionary_set_bool(xpc_object_t d, const char *key, bool v);
extern void xpc_dictionary_set_value(xpc_object_t d, const char *key, xpc_object_t v);
extern xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t q, uint64_t flags);
extern void xpc_connection_set_event_channel(xpc_connection_t c, uint64_t channel);
extern void xpc_connection_set_event_handler(xpc_connection_t c, xpc_handler_t h);
extern void xpc_connection_activate(xpc_connection_t c);
extern void xpc_connection_send_message(xpc_connection_t c, xpc_object_t m);
extern void xpc_connection_send_message_with_reply(xpc_connection_t c, xpc_object_t m, dispatch_queue_t q, xpc_handler_t h);
extern xpc_object_t xpc_connection_send_message_with_reply_sync(xpc_connection_t c, xpc_object_t m);
extern void xpc_connection_send_barrier(xpc_connection_t c, dispatch_block_t b);
extern void xpc_connection_cancel(xpc_connection_t c);
extern const char *_xpc_event_key_name;
extern int xpc_pipe_receive(mach_port_t port, xpc_object_t *msg, uint64_t flags);

struct sub { uint64_t token; xpc_connection_t conn; };
struct publisher {
	XPC_HEADER;
	dispatch_queue_t q;		// its own queue, named after the stream
	int state;			// 0 made, 1 active, 2 cancelled
	dispatch_queue_t hq;		// the queue of the handlers (the one of xpc_event_publisher_create)
	pub_handler_t handler;
	pub_handler_t error_handler;	// called with the error in "token"
	void (^initial_load)(void);
	dispatch_source_t source;
	struct sub *subs; size_t nsubs; bool have_list;
	int error;
	uint16_t throttle_a, throttle_b;
	char name[];
};
#define P(x) ((struct publisher *)(x))

XPC_EXPORT xpc_object_t xpc_event_publisher_create(const char *name, dispatch_queue_t queue)
{
	struct publisher *p = xpc_alloc(XT(event_publisher), sizeof *p + strlen(name) + 1);
	strcpy(p->name, name);
	p->q = dispatch_queue_create(name, NULL);
	p->hq = queue;
	dispatch_retain(queue);
	return (xpc_object_t)p;
}
XPC_EXPORT void xpc_event_publisher_set_handler(xpc_object_t x, pub_handler_t h)
{
	struct publisher *p = P(x);
	pub_handler_t c = h ? Block_copy(h) : NULL;
	dispatch_sync(p->q, ^{ pub_handler_t old = p->handler; p->handler = c; if (old) Block_release(old); });
}
XPC_EXPORT void xpc_event_publisher_set_error_handler(xpc_object_t x, pub_handler_t h)
{
	struct publisher *p = P(x);
	pub_handler_t c = h ? Block_copy(h) : NULL;
	dispatch_sync(p->q, ^{ pub_handler_t old = p->error_handler; p->error_handler = c; if (old) Block_release(old); });
}
XPC_EXPORT void xpc_event_publisher_set_initial_load_completed_handler_4remoted(xpc_object_t x, void (^h)(void))
{
	struct publisher *p = P(x);
	void (^c)(void) = h ? Block_copy(h) : NULL;
	dispatch_sync(p->q, ^{ void (^old)(void) = p->initial_load; p->initial_load = c; if (old) Block_release(old); });
}
XPC_EXPORT void xpc_event_publisher_set_throttling(xpc_object_t x, uint16_t window)
{
	if (window <= 2) xpc_api_misuse("xpc_event_publisher_set_throttling: the window must be greater than 2");
	struct publisher *p = P(x);
	dispatch_sync(p->q, ^{ if (!p->state) { p->throttle_a = window / 2; p->throttle_b = window; } });
}

static int event_routine(int number, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(number, d, reply); }
static xpc_object_t request(struct publisher *p)
{
	xpc_object_t d = xpc_dictionary_create_empty();
	xpc_dictionary_set_string(d, "stream", p->name);
	return d;
}

// libxpc: __xpc_event_publisher_error: launchd removed the publisher (0x7c) or could not be reached (5) is only logged; any other error cancels it
static void cancel_locked(struct publisher *p);
static void publisher_error(struct publisher *p, int e)
{
	if (p->error) return;
	if (e == 5 || e == 0x7c) {
		syslog(LOG_NOTICE, e == 5 ? "Publisher %s was unable talk to launchd" : "Publisher %s is removed by launchd", p->name);
		return;
	}
	syslog(LOG_ERR, "Canceling event publisher for %s because of error: %d - %s", p->name, e, xpc_strerror(e));
	p->error = e;
	cancel_locked(p);
}

// libxpc: __xpc_event_publisher_set_subscriptions: the list of launchd is {events: [token, descriptor, ...]}
static void set_subscriptions(struct publisher *p, xpc_object_t reply)
{
	xpc_object_t events = xpc_dictionary_get_value(reply, "events");
	bool loaded = pear_dictionary_get_bool(reply, "initial-load-completed");
	if (!events || xpc_get_type(events) != XT(array)) xpc_api_misuse("Bogus subscription list: not an array");
	size_t n = xpc_array_get_count(events);
	if (n & 1) xpc_api_misuse("Bogus subscription list: odd count");
	size_t count = n / 2;
	struct sub *ns = calloc(count ? count : 1, sizeof *ns);
	for (size_t i = 0; i < count; i++) {
		ns[i].token = xpc_array_get_uint64(events, 2 * i);
		if (!ns[i].token) xpc_api_misuse("Bogus subscription list: token 0");
	}
	struct sub *old = p->subs; size_t nold = p->nsubs; bool had = p->have_list;
	// a connection of a token that stays is kept
	for (size_t i = 0; i < nold; i++) {
		size_t k;
		for (k = 0; k < count && ns[k].token != old[i].token; k++);
		if (k < count) { ns[k].conn = old[i].conn; old[i].conn = NULL; }
	}
	pub_handler_t h = p->handler;
	for (size_t i = 0; i < nold; i++) {	// gone
		size_t k;
		for (k = 0; k < count && ns[k].token != old[i].token; k++);
		if (k < count) continue;
		uint64_t tok = old[i].token;
		if (h) { pub_handler_t hh = Block_copy(h); dispatch_async(p->hq, ^{ hh(1, tok, NULL); Block_release(hh); }); }
		if (old[i].conn) xpc_connection_cancel(old[i].conn);
	}
	for (size_t i = 0; i < count; i++) {	// new
		size_t k;
		for (k = 0; k < nold && old[k].token != ns[i].token; k++);
		if (k < nold) continue;
		uint64_t tok = ns[i].token;
		xpc_object_t desc = xpc_copy(xpc_array_get_value(events, 2 * i + 1));
		if (h) { pub_handler_t hh = Block_copy(h); dispatch_async(p->hq, ^{ hh(0, tok, desc); xpc_release(desc); Block_release(hh); }); }
		else xpc_release(desc);
	}
	if (!had && h) { pub_handler_t hh = Block_copy(h); dispatch_async(p->hq, ^{ hh(2, 0, NULL); Block_release(hh); }); }
	if (loaded && p->initial_load) {
		void (^il)(void) = p->initial_load;
		p->initial_load = NULL;
		dispatch_async(p->hq, ^{ il(); Block_release(il); });
	}
	free(old);
	p->subs = ns; p->nsubs = count; p->have_list = true;
}
static void fetch_subscriptions(struct publisher *p)
{
	xpc_object_t d = request(p), reply = NULL;
	int e = event_routine(0x193, d, &reply);
	xpc_release(d);
	if (e) { publisher_error(p, e); return; }
	set_subscriptions(p, reply);
	xpc_release(reply);
}
static void arm_poll(struct publisher *p)
{
	if (p->state != 1) return;
	xpc_object_t d = request(p);
	int e = xpc_launchd_routine_async(0x196, d, (mach_port_t)dispatch_source_get_handle(p->source));
	xpc_release(d);
	if (e) publisher_error(p, e);
}

XPC_EXPORT void xpc_event_publisher_activate(xpc_object_t x)
{
	struct publisher *p = P(x);
	dispatch_sync(p->q, ^{
		if (p->state) return;
		p->state = 1;
		mach_port_t port = xpc_new_reply_port();	// launchd answers to a send-once right of it: the port needs the reply port semantics
		p->source = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_RECV, port, 0, p->q);
		xpc_retain(x);
		dispatch_source_set_cancel_handler(p->source, ^{ mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1); xpc_release(x); });
		dispatch_source_set_event_handler(p->source, ^{
			xpc_object_t msg = NULL;
			int e = xpc_pipe_receive(port, &msg, 0);
			if (!e && msg) e = (int)pear_dictionary_get_int64(msg, "error");
			if (msg) xpc_release(msg);
			if (e) { publisher_error(p, e); return; }
			fetch_subscriptions(p);
			arm_poll(p);
		});
		dispatch_activate(p->source);
	});
	xpc_retain(x);
	dispatch_async(p->q, ^{
		if (p->state == 1) { fetch_subscriptions(p); arm_poll(p); }
		xpc_release(x);
	});
}

static void cancel_locked(struct publisher *p)
{
	if (p->state == 2) return;
	p->state = 2;
	if (p->source) dispatch_source_cancel(p->source);
	for (size_t i = 0; i < p->nsubs; i++) if (p->subs[i].conn) xpc_connection_cancel(p->subs[i].conn);
	if (p->error_handler && p->error) {
		pub_handler_t eh = Block_copy(p->error_handler);
		int e = p->error;
		dispatch_async(p->hq, ^{ eh(e, 0, NULL); Block_release(eh); });
	}
}
void xpc_event_publisher_dispose(xpc_object_t x)
{
	struct publisher *p = P(x);
	if (p->source) dispatch_source_cancel(p->source);
	for (size_t i = 0; i < p->nsubs; i++) if (p->subs[i].conn) { xpc_connection_cancel(p->subs[i].conn); xpc_release(p->subs[i].conn); }
	free(p->subs);
	if (p->handler) Block_release(p->handler);
	if (p->error_handler) Block_release(p->error_handler);
	if (p->initial_load) Block_release(p->initial_load);
	dispatch_release(p->q);
	dispatch_release(p->hq);
}

// libxpc: xpc_get_event_name(stream, token, char name[0x80]): routine 0x192
XPC_EXPORT bool xpc_get_event_name(const char *stream, uint64_t token, char *name)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_string(d, "stream", stream);
	xpc_dictionary_set_uint64(d, "token", token);
	int e = event_routine(0x192, d, &reply);
	xpc_release(d);
	if (!e) {
		const char *n = pear_dictionary_get_string(reply, "name");
		if (n) { strlcpy(name, n, 0x80); xpc_release(reply); return true; }
		xpc_release(reply);
		e = 0x76;
	}
	syslog(LOG_ERR, "Could not get event name for stream/token: %s/%llu: %d: %s", stream, token, e, xpc_strerror(e));
	return false;
}

// libxpc: __xpc_event_publisher_fire_impl: find the subscription of the token, take or make its connection, put the name of the event in the message and let the block send it
static int fire_impl(struct publisher *p, uint64_t token, xpc_object_t event, void (^send)(xpc_connection_t c, xpc_object_t m, int *err))
{
	xpc_object_t ev = event ? xpc_retain(event) : xpc_dictionary_create_empty();
	char name[0x80] = { 0 };
	__block int err = 0;
	__block xpc_connection_t conn = NULL;
	if (!xpc_get_event_name(p->name, token, name)) { xpc_release(ev); return 0x84; }
	dispatch_sync(p->q, ^{
		if (p->state == 2) { err = 0x59; return; }
		struct sub *s = NULL;
		for (size_t i = 0; i < p->nsubs; i++) if (p->subs[i].token == token) s = &p->subs[i];
		if (!s) { err = 0x84; return; }
		if (s->conn) { conn = xpc_retain(s->conn); return; }
		xpc_connection_t c = xpc_connection_create_mach_service(p->name, p->q, 0);
		xpc_connection_set_event_channel(c, token);
		xpc_connection_set_event_handler(c, ^(xpc_object_t e) {
			if (xpc_get_type(e) != XT(error)) return;
			if (e != (xpc_object_t)&_xpc_error_connection_invalid) return;
			for (size_t i = 0; i < p->nsubs; i++) if (p->subs[i].token == token && p->subs[i].conn == c) p->subs[i].conn = NULL;
			xpc_release(c);
		});
		xpc_connection_activate(c);
		s->conn = xpc_retain(c);
		conn = c;
	});
	if (!err) {
		xpc_dictionary_set_string(ev, _xpc_event_key_name, name);
		send(conn, ev, &err);
	}
	if (conn) xpc_release(conn);
	xpc_release(ev);
	return err;
}
XPC_EXPORT int xpc_event_publisher_fire(xpc_object_t x, uint64_t token, xpc_object_t event)
{
	return fire_impl(P(x), token, event, ^(xpc_connection_t c, xpc_object_t m, int *e) { (void)e; xpc_connection_send_message(c, m); });
}
XPC_EXPORT int xpc_event_publisher_fire_noboost(xpc_object_t x, uint64_t token, xpc_object_t event)
{
	return fire_impl(P(x), token, event, ^(xpc_connection_t c, xpc_object_t m, int *e) { (void)e; xpc_connection_send_message(c, m); });
}
// (publisher, token, barrier block): no message of its own (an empty event with the name), the barrier goes over the connection of the token
XPC_EXPORT int xpc_event_publisher_fire_barrier(xpc_object_t x, uint64_t token, dispatch_block_t barrier)
{
	return fire_impl(P(x), token, NULL, ^(xpc_connection_t c, xpc_object_t m, int *e) { (void)m; (void)e; xpc_connection_send_barrier(c, barrier); });
}
XPC_EXPORT int xpc_event_publisher_fire_with_reply(xpc_object_t x, uint64_t token, xpc_object_t event, dispatch_queue_t q, xpc_handler_t handler)
{
	return fire_impl(P(x), token, event, ^(xpc_connection_t c, xpc_object_t m, int *e) { (void)e; xpc_connection_send_message_with_reply(c, m, q, handler); });
}
XPC_EXPORT xpc_object_t xpc_event_publisher_fire_with_reply_sync(xpc_object_t x, uint64_t token, xpc_object_t event)
{
	__block xpc_object_t r = NULL;
	int e = fire_impl(P(x), token, event, ^(xpc_connection_t c, xpc_object_t m, int *err) { (void)err; r = xpc_connection_send_message_with_reply_sync(c, m); });
	return e ? NULL : r;
}

// 0x198: the event of a token is set; the answer's token is given back
XPC_EXPORT int xpc_event_publisher_set_event(xpc_object_t x, uint64_t token, xpc_object_t descriptor, int subscriber_pid, uint64_t *out)
{
	struct publisher *p = P(x);
	xpc_object_t d = request(p), reply = NULL;
	xpc_dictionary_set_uint64(d, "token", token);
	xpc_dictionary_set_uint64(d, "flags", 0);
	xpc_dictionary_set_int64(d, "subscriber-pid", subscriber_pid);
	if (descriptor) xpc_dictionary_set_value(d, "descriptor", descriptor);
	int e = event_routine(0x198, d, &reply);
	if (e) syslog(LOG_ERR, "Could not set XPC event for stream/token/subscriber: %s/%llu/%d: %d: %s", p->name, token, subscriber_pid, e, xpc_strerror(e));
	else {
		if (out) *out = pear_dictionary_get_uint64(reply, "token");
		xpc_object_t r = reply;
		dispatch_sync(p->q, ^{ set_subscriptions(p, r); });
		xpc_release(reply);
	}
	xpc_release(d);
	return e;
}
XPC_EXPORT xpc_object_t xpc_event_publisher_copy_event(xpc_object_t x, uint64_t token, int subscriber_pid)
{
	struct publisher *p = P(x);
	xpc_object_t d = request(p), reply = NULL, ev = NULL;
	xpc_dictionary_set_uint64(d, "token", token);
	xpc_dictionary_set_int64(d, "subscriber-pid", subscriber_pid);
	int e = event_routine(0x199, d, &reply);
	if (!e) {
		xpc_object_t v = xpc_dictionary_get_value(reply, "event");
		e = 0x76;
		if (v && xpc_get_type(v) == XT(dictionary)) { ev = xpc_retain(v); e = 0; }
		xpc_release(reply);
	}
	if (e && e != 3) syslog(LOG_ERR, "Could not copy XPC event for stream/token/subscriber: %s/%llu/%d: %d: %s", p->name, token, subscriber_pid, e, xpc_strerror(e));
	xpc_release(d);
	return ev;
}
// (publisher, stream, name, descriptor, subscriber pid, *token): the stream is a parameter of its own (disassembly)
XPC_EXPORT int xpc_event_publisher_create_subscription(xpc_object_t x, const char *stream, const char *name, xpc_object_t descriptor, int subscriber_pid, uint64_t *out)
{
	struct publisher *p = P(x);
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_string(d, "stream", stream);
	xpc_dictionary_set_string(d, "name", name);
	xpc_dictionary_set_value(d, "descriptor", descriptor);
	xpc_dictionary_set_int64(d, "subscriber-pid", subscriber_pid);
	int e = event_routine(0x19c, d, &reply);
	xpc_release(d);
	if (e) { syslog(LOG_ERR, "Could not create subscription for stream/event/subscriber: %s/%s/%d: %d: %s", stream, name, subscriber_pid, e, xpc_strerror(e)); return e; }
	uint64_t t = pear_dictionary_get_uint64(reply, "token");
	if (!t) { xpc_release(reply); return 0x76; }
	*out = t;
	xpc_object_t r = reply;
	dispatch_sync(p->q, ^{ set_subscriptions(p, r); });
	xpc_release(reply);
	return 0;
}
XPC_EXPORT int xpc_event_publisher_set_subscriber_keepalive(xpc_object_t x, uint64_t token, bool state)
{
	xpc_object_t d = request(P(x)), reply = NULL;
	xpc_dictionary_set_uint64(d, "token", token);
	xpc_dictionary_set_bool(d, "state", state);
	int e = event_routine(0x194, d, &reply);
	if (!e && reply) xpc_release(reply);
	xpc_release(d);
	return e;
}
XPC_EXPORT int xpc_event_publisher_get_subscriber_asid(xpc_object_t x, uint64_t token)
{
	struct publisher *p = P(x);
	xpc_object_t d = request(p), reply = NULL;
	xpc_dictionary_set_uint64(d, "token", token);
	int e = event_routine(0x197, d, &reply);
	xpc_release(d);
	if (e) { syslog(LOG_ERR, "Could not get asid for stream/token: %s/%llu: %d: %s", p->name, token, e, xpc_strerror(e)); return -1; }
	int a = (int)pear_dictionary_get_int64(reply, "asid");
	xpc_release(reply);
	return a;
}
