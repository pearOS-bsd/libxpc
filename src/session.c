// SPDX-License-Identifier: BSD-2-Clause
// Sessions, listeners (xpc/session.h, xpc/listener.h), rich errors and peer requirements (xpc/peer_requirement.h): the API that Swift's XPCSession,
// XPCListener and XPCPeerRequirement use.  As Apple's libxpc (decompiled, macOS 26.7.2): a session is a state machine around one xpc connection
// (states 1 inactive, 2 extracted, 3 active, 4 canceling, 5 canceled), a listener around a listener connection that makes a session of every peer.
// The connection code is src/connection.c; the texts and the order of the steps are measured with test/session_test.c.
#include "internal.h"
#include <Block.h>
#include <ctype.h>
#include <stdarg.h>

typedef void (^handler_t)(xpc_object_t);
typedef void (^reply_handler_t)(xpc_object_t, xpc_object_t);
extern xpc_connection_t xpc_connection_create(const char *name, dispatch_queue_t target);
extern xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t target, uint64_t flags);
extern xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t e);
extern xpc_connection_t xpc_connection_create_listener(const char *name, dispatch_queue_t target);
extern void xpc_connection_set_event_handler(xpc_connection_t c, handler_t h);
extern void xpc_connection_set_target_queue(xpc_connection_t c, dispatch_queue_t q);
extern void xpc_connection_activate(xpc_connection_t c);
extern void xpc_connection_send_message(xpc_connection_t c, xpc_object_t m);
extern xpc_object_t xpc_connection_send_message_with_reply_sync(xpc_connection_t c, xpc_object_t m);
extern void xpc_connection_send_message_with_reply(xpc_connection_t c, xpc_object_t m, dispatch_queue_t q, handler_t h);
extern char *xpc_connection_copy_invalidation_reason(xpc_connection_t c);
extern void xpc_connection_set_oneshot_instance(xpc_connection_t c, const unsigned char *uuid);
extern void xpc_connection_set_target_uid(xpc_connection_t c, uid_t uid);
extern void xpc_connection_set_legacy(xpc_connection_t c);
extern xpc_object_t xpc_array_create_empty(void);
extern xpc_object_t xpc_dictionary_create_empty(void);
extern void xpc_dictionary_set_bool(xpc_object_t d, const char *key, bool v);
extern void *_os_object_retain(void *);
extern void _os_object_release(void *);

static char *vformat(const char *fmt, ...)
{
	va_list ap;
	char *s = NULL;
	va_start(ap, fmt);
	if (vasprintf(&s, fmt, ap) < 0) abort();
	va_end(ap);
	return s;
}
#define MISUSE(...) do { char *m_ = vformat(__VA_ARGS__); xpc_api_misuse(m_); } while (0)

/* ---- rich errors (libxpc: _xpc_rich_error_create_no_copy; the string is not empty) ---- */
xpc_object_t xpc_rich_error_create(const char *description, bool can_retry)
{
	if (!description || !*description) return NULL;
	struct xpc_rich_error_s *e = xpc_alloc(XT(rich_error), sizeof *e);
	e->can_retry = can_retry;
	e->s = strdup(description);
	e->len = strlen(description);
	return (xpc_object_t)e;
}
XPC_EXPORT char *xpc_rich_error_copy_description(xpc_object_t e) { return strdup(((struct xpc_rich_error_s *)e)->s); }
XPC_EXPORT bool xpc_rich_error_can_retry(xpc_object_t e) { return ((struct xpc_rich_error_s *)e)->can_retry; }
// what a peer requirement answers when a dictionary cannot become the data of a requirement (libxpc: __xpc_rich_error_peer_requirement_convert_failed, a global)
static struct xpc_rich_error_s convert_failed = { .isa = &OBJC_CLASS_$_OS_xpc_rich_error, .ref_cnt = XPC_GLOBAL_REFCNT, .xref_cnt = XPC_GLOBAL_REFCNT,
	.s = (char *)"Unable to convert LWCR dictionary to LWCR data", .len = 46 };

/* ---- peer requirements ---- */
// libxpc: an object with an LWCR (the requirement as data) and the function that matches it; here the requirement is kept as the dictionary
enum { REQ_LWCR, REQ_LEGACY };
struct peer_req { XPC_HEADER; int kind; xpc_object_t lwcr; char *legacy; };
void xpc_listener_cancel(xpc_object_t x);
static bool xpc_listener_activate_internal(xpc_object_t l, int *state, xpc_object_t *error_out);
extern int xpc_connection_set_peer_code_signing_requirement(xpc_connection_t c, const char *requirement);
extern void xpc_connection_set_target_user_session_uid(xpc_connection_t c, uid_t uid);

/* ---- sessions ---- */
enum { S_INACTIVE = 1, S_EXTRACTED, S_ACTIVE, S_CANCELING, S_CANCELED };
static const char *const state_names[] = { "Inactive", "Extracted", "Active", "Canceling", "Canceled" };
// why a session was canceled
enum { R_MANUAL = 1, R_INTERRUPTED, R_INVALIDATED, R_PEER_REJECTED, R_PEER_FORBIDDEN, R_EXTRACTED };
struct cancel_reason { int reason; xpc_object_t error; };
struct session {
	XPC_HEADER;
	handler_t cancel_handler;
	handler_t incoming;
	pthread_mutex_t lock;
	int state;
	struct cancel_reason *cancel;
	int inflight;			// sends with a reply that are not answered
	unsigned flags;			// 1: made for a peer of a listener, 2: extracted
	xpc_connection_t conn;
	dispatch_queue_t q;
};
#define S(x) ((struct session *)(x))
struct listener {
	XPC_HEADER;
	handler_t incoming_session;
	pthread_mutex_t lock;
	int state;			// 1 inactive, 2 active, 3 canceled
	xpc_connection_t conn;
	dispatch_queue_t q;
};
#define L(x) ((struct listener *)(x))

// the queue of a session: it targets the queue of the caller (or the default one) and remembers it as its context (a sync send must not come from it)
static dispatch_queue_t make_queue(dispatch_queue_t target, const char *label)
{
	dispatch_queue_t q = dispatch_queue_create_with_target(label, NULL, target ? target : dispatch_get_global_queue(0, 0));
	dispatch_set_context(q, target);
	return q;
}

static int session_state(struct session *s)
{
	pthread_mutex_lock(&s->lock);
	int r = s->state;
	pthread_mutex_unlock(&s->lock);
	return r;
}
static const char *state_name(int st) { return st >= 1 && st <= 5 ? state_names[st - 1] : "Unknown"; }

static char *concise(xpc_connection_t c, const char *what)
{
	return vformat("%s<%s>", what, c ? (xpc_connection_pretty_name(c) ?: "(null)") : "No Connection");
}
XPC_EXPORT char *xpc_session_copy_description(xpc_object_t x)
{
	char *id = concise(S(x)->conn, "Session");
	char *r = vformat("%s(%s)", id, state_name(session_state(S(x))));
	free(id);
	return r;
}

static void cancel_with_reason(struct session *s, int reason, xpc_object_t error);
static xpc_object_t error_for_reason(struct session *s, int reason)
{
	switch (reason) {
	case R_MANUAL: return xpc_rich_error_create("Session manually canceled", false);
	case R_INTERRUPTED: return xpc_rich_error_create("Underlying connection interrupted", false);
	case R_INVALIDATED: {
		char *why = xpc_connection_copy_invalidation_reason(s->conn);
		char *d = vformat("%s. Reason: %s", "Underlying connection was invalidated", why ?: "Unknown");
		free(why);
		xpc_object_t e = xpc_rich_error_create(d, false);
		free(d);
		return e;
	}
	case R_PEER_FORBIDDEN: return xpc_rich_error_create("Peer forbidden (code signing)", false);
	case R_EXTRACTED: return xpc_rich_error_create("Underlying connection extracted", false);
	}
	return NULL;	// peer rejected: the error was made by the caller
}
static void cancel_after(struct session *s, int reason) { cancel_with_reason(s, reason, error_for_reason(s, reason)); }

// the end of a session: the state is "canceled" at once (or "canceling" while a reply is awaited), then the handlers go
static void cancel_with_reason(struct session *s, int reason, xpc_object_t error)
{
	pthread_mutex_lock(&s->lock);
	if (!s->cancel) {	// the first reason is the one that stays
		s->cancel = calloc(1, sizeof *s->cancel);
		s->cancel->reason = reason;
		s->cancel->error = error;
	} else if (error) xpc_release(error);
	if (s->state == S_CANCELED) { pthread_mutex_unlock(&s->lock); return; }
	s->state = S_CANCELING;
	if (s->inflight) { pthread_mutex_unlock(&s->lock); return; }	// canceled when the last reply is in
	if (s->conn && !(s->flags & 2)) {
		xpc_connection_set_event_handler(s->conn, ^(xpc_object_t e) { (void)e; });
		xpc_connection_cancel(s->conn);
	}
	s->state = S_CANCELED;
	handler_t h = s->cancel_handler;
	xpc_object_t e = s->cancel->error;
	if (h) {
		xpc_retain(e);
		dispatch_async(s->q, ^{ h(e); xpc_release(e); });
	}
	bool peer = s->flags & 1;
	xpc_retain((xpc_object_t)s);
	dispatch_async(s->q, ^{
		pthread_mutex_lock(&s->lock);
		if (s->incoming) Block_release(s->incoming);
		s->incoming = NULL;
		if (s->cancel_handler) Block_release(s->cancel_handler);
		s->cancel_handler = NULL;
		pthread_mutex_unlock(&s->lock);
		xpc_release((xpc_object_t)s);	// the reference that the session holds for its life
		if (peer) xpc_release((xpc_object_t)s);
	});
	pthread_mutex_unlock(&s->lock);
}
static void decrement_inflight(struct session *s)
{
	pthread_mutex_lock(&s->lock);
	bool last = s->inflight > 0 ? --s->inflight == 0 : true;
	int st = s->state;
	pthread_mutex_unlock(&s->lock);
	if (last && st == S_CANCELING) {
		xpc_retain((xpc_object_t)s);
		dispatch_async(s->q, ^{ cancel_with_reason(s, 0, NULL); xpc_release((xpc_object_t)s); });
	}
}

static void session_event(struct session *s, xpc_object_t ev)
{
	int st = session_state(s);
	if (st != S_EXTRACTED && st != S_ACTIVE) return;	// "Received event on inactive Session"
	if (xpc_get_type(ev) == XT(dictionary)) {
		if (st != S_ACTIVE) return;
		pthread_mutex_lock(&s->lock);
		handler_t h = s->incoming ? Block_copy(s->incoming) : NULL;
		pthread_mutex_unlock(&s->lock);
		if (h) { h(ev); Block_release(h); }
		return;		// no handler: the message is dropped (Apple faults: "Incoming message to %s is dropped because incoming message handler isn't set")
	}
	if (ev == (xpc_object_t)&_xpc_error_connection_interrupted) cancel_after(s, R_INTERRUPTED);
	else if (ev == (xpc_object_t)&_xpc_error_connection_invalid) cancel_after(s, st == S_EXTRACTED ? R_EXTRACTED : R_INVALIDATED);
	else if (ev == (xpc_object_t)&_xpc_error_peer_code_signing_requirement) cancel_after(s, R_PEER_FORBIDDEN);
	// termination imminent: nothing to do
}

// libxpc: __xpc_session_create_with_connection(connection, queue, flags, is_peer, error_out)
static xpc_object_t session_new(xpc_connection_t c, dispatch_queue_t q, uint64_t flags, bool is_peer, xpc_object_t *error_out)
{
	xpc_connection_set_target_queue(c, q);
	struct session *s = xpc_alloc(XT(session), sizeof *s);
	pthread_mutex_init(&s->lock, NULL);
	s->state = S_INACTIVE;
	dispatch_retain(q);
	s->q = q;
	s->conn = xpc_retain(c);
	xpc_retain((xpc_object_t)s);	// the session lives until it is canceled
	xpc_connection_set_event_handler(c, ^(xpc_object_t ev) { session_event(s, ev); });
	if (!(flags & 1)) {
		pthread_mutex_lock(&s->lock);
		s->state = S_ACTIVE;
		pthread_mutex_unlock(&s->lock);
		if (!xpc_connection_activate_checked(c)) {
			cancel_after(s, R_INVALIDATED);
			if (error_out) *error_out = xpc_retain(s->cancel->error);
			xpc_release((xpc_object_t)s);
			return NULL;
		}
	}
	if (is_peer) {
		s->flags |= 1;
		xpc_retain((xpc_object_t)s);
	}
	return (xpc_object_t)s;
}
void xpc_session_dispose(xpc_object_t o)
{
	if (o->isa == XT(session)) {
		struct session *s = S(o);
		if (s->conn) xpc_release(s->conn);
		if (s->q) dispatch_release(s->q);
		if (s->incoming) Block_release(s->incoming);
		if (s->cancel_handler) Block_release(s->cancel_handler);
		if (s->cancel) { if (s->cancel->error) xpc_release(s->cancel->error); free(s->cancel); }
		pthread_mutex_destroy(&s->lock);
	} else if (o->isa == XT(listener)) {
		struct listener *l = L(o);
		if (l->conn) xpc_release(l->conn);
		if (l->q) dispatch_release(l->q);
		if (l->incoming_session) Block_release(l->incoming_session);
		pthread_mutex_destroy(&l->lock);
	} else {
		struct peer_req *r = (void *)o;
		if (r->lwcr) xpc_release(r->lwcr);
		free(r->legacy);
	}
}

#define SESSION_QUEUE "com.apple.session.queue"
XPC_EXPORT xpc_object_t xpc_session_create_xpc_service(const char *name, dispatch_queue_t target, uint64_t flags, xpc_object_t *error_out)
{
	if (flags & 2) xpc_api_misuse("Attempting to set privileged flag on connection to XPC Service.");
	dispatch_queue_t q = make_queue(target, SESSION_QUEUE);
	xpc_connection_t c = xpc_connection_create(name, q);
	xpc_object_t s = session_new(c, q, flags, false, error_out);
	dispatch_release(q);
	xpc_release(c);
	return s;
}
XPC_EXPORT xpc_object_t xpc_session_create_mach_service(const char *name, dispatch_queue_t target, uint64_t flags, xpc_object_t *error_out)
{
	dispatch_queue_t q = make_queue(target, SESSION_QUEUE);
	xpc_connection_t c = xpc_connection_create_mach_service(name, q, flags & 2);
	xpc_object_t s = session_new(c, q, flags, false, error_out);
	dispatch_release(q);
	xpc_release(c);
	return s;
}
XPC_EXPORT xpc_object_t xpc_session_create_xpc_endpoint(xpc_endpoint_t endpoint, dispatch_queue_t target, uint64_t flags, xpc_object_t *error_out)
{
	dispatch_queue_t q = make_queue(target, SESSION_QUEUE);
	xpc_connection_t c = xpc_connection_create_from_endpoint(endpoint);
	xpc_object_t s = session_new(c, q, flags, false, error_out);
	dispatch_release(q);
	xpc_release(c);
	return s;
}
// Swift's XPCSession(fromConnection:): the connection of someone else becomes the session's
XPC_EXPORT xpc_object_t _xpc_session_create_from_connection_4SWIFT(xpc_connection_t conn, dispatch_queue_t target, uint64_t flags, xpc_object_t *error_out)
{
	if (flags >= 2) MISUSE("invalid flags value %llu", (unsigned long long)flags);
	dispatch_queue_t q = make_queue(target, SESSION_QUEUE);
	bool was_peer = false;
	xpc_connection_t c = xpc_connection_extract(conn, &was_peer);
	xpc_object_t s = session_new(c, q, flags, was_peer, error_out);
	dispatch_release(q);
	return s;
}
XPC_EXPORT xpc_connection_t _xpc_session_extract_connection_4SWIFT(xpc_object_t x)
{
	struct session *s = S(x);
	pthread_mutex_lock(&s->lock);
	if (s->state != S_INACTIVE) {
		int st = s->state;
		pthread_mutex_unlock(&s->lock);
		MISUSE("Session must be inactive to extract the connection, not %s", state_name(st));
	}
	s->state = S_EXTRACTED;
	pthread_mutex_unlock(&s->lock);
	xpc_retain(s->conn);
	s->flags |= 2;
	return xpc_connection_extract(s->conn, NULL);
}
XPC_EXPORT audit_token_t *_xpc_session_get_peer_audit_token_4SWIFT(audit_token_t *out, xpc_object_t x)
{
	memset(out, 0, sizeof *out);
	xpc_connection_get_audit_token(S(x)->conn, out);
	return out;
}

static void assert_inactive(struct session *s, const char *what)
{
	int st = session_state(s);
	if (st != S_INACTIVE) MISUSE("Session must be inactive to %s, but session is %s", what, state_name(st));
}
XPC_EXPORT void xpc_session_set_incoming_message_handler(xpc_object_t x, handler_t h)
{
	struct session *s = S(x);
	pthread_mutex_lock(&s->lock);
	if (s->state != S_INACTIVE) {
		int st = s->state;
		pthread_mutex_unlock(&s->lock);
		MISUSE("Session must be inactive to set the message handler, not %s", state_name(st));
	}
	if (s->incoming) Block_release(s->incoming);
	s->incoming = h ? Block_copy(h) : NULL;
	pthread_mutex_unlock(&s->lock);
}
XPC_EXPORT void xpc_session_set_cancel_handler(xpc_object_t x, handler_t h)
{
	struct session *s = S(x);
	pthread_mutex_lock(&s->lock);
	if (s->state != S_INACTIVE) {
		int st = s->state;
		pthread_mutex_unlock(&s->lock);
		MISUSE("Session must be inactive to set the cancel handler, not %s", state_name(st));
	}
	if (s->cancel_handler) Block_release(s->cancel_handler);
	s->cancel_handler = h ? Block_copy(h) : NULL;
	pthread_mutex_unlock(&s->lock);
}
XPC_EXPORT void xpc_session_set_target_queue(xpc_object_t x, dispatch_queue_t target)
{
	struct session *s = S(x);
	pthread_mutex_lock(&s->lock);
	if (s->state != S_INACTIVE) {
		int st = s->state;
		pthread_mutex_unlock(&s->lock);
		MISUSE("Session must be inactive to set the cancel handler, not %s", state_name(st));	// (Apple's text)
	}
	if (s->q) dispatch_release(s->q);
	s->q = make_queue(target, SESSION_QUEUE);
	xpc_connection_set_target_queue(s->conn, s->q);
	pthread_mutex_unlock(&s->lock);
}

// 1 when the session is activated here; the state before otherwise
static bool activate_locked(struct session *s)
{
	s->state = S_ACTIVE;
	return xpc_connection_activate_checked(s->conn);
}
static void activate_handle_error(struct session *s, xpc_object_t *error_out)
{
	cancel_after(s, R_INVALIDATED);
	if (error_out) {
		pthread_mutex_lock(&s->lock);
		xpc_object_t e = s->cancel->error;
		pthread_mutex_unlock(&s->lock);
		*error_out = xpc_retain(e);
	}
}
// used by the listener: activate a session that is new, whatever else its state
static int activate_if_new(struct session *s, xpc_object_t *error_out)
{
	pthread_mutex_lock(&s->lock);
	int st = s->state;
	bool ok = true;
	if (st == S_INACTIVE) ok = activate_locked(s);
	pthread_mutex_unlock(&s->lock);
	if (st == S_INACTIVE && !ok) activate_handle_error(s, error_out);
	return st;
}
XPC_EXPORT bool xpc_session_activate(xpc_object_t x, xpc_object_t *error_out)
{
	struct session *s = S(x);
	pthread_mutex_lock(&s->lock);
	int st = s->state;
	if (st == S_INACTIVE) {
		bool ok = activate_locked(s);
		pthread_mutex_unlock(&s->lock);
		if (!ok) activate_handle_error(s, error_out);
		return ok;
	}
	pthread_mutex_unlock(&s->lock);
	xpc_api_misuse(st == S_ACTIVE ? "Attempting to activate an already active session" : st == S_CANCELING ? "Attempting to activate a canceling session"
	               : st == S_CANCELED ? "Attempting to activate a canceled session" : "Attempting to activate a session in an unknown state");
}
XPC_EXPORT void xpc_session_cancel(xpc_object_t x)
{
	struct session *s = S(x);
	if (session_state(s) == S_INACTIVE) xpc_api_misuse("Attempting to cancel an inactive session");
	cancel_with_reason(s, R_MANUAL, xpc_rich_error_create("Session manually canceled", false));
}
// libxpc: __xpc_session_cancel_peer (xpc_listener_reject_peer)
XPC_EXPORT void xpc_listener_reject_peer(xpc_object_t x, const char *reason)
{
	char *d = vformat("Peer rejected with reason: %s", reason);
	xpc_object_t e = xpc_rich_error_create(d, false);
	free(d);
	cancel_with_reason(S(x), R_PEER_REJECTED, e);
}

static xpc_object_t error_during_cancelation(int st)
{
	return xpc_rich_error_create(st == S_CANCELING ? "Attempting to send message using a session that's canceling" : "Attempting to send message using a canceled session", false);
}
#define NOT_ACTIVE "Attempting to send a message using a session that is neither active or canceled."
XPC_EXPORT xpc_object_t xpc_session_send_message(xpc_object_t x, xpc_object_t m)
{
	struct session *s = S(x);
	int st = session_state(s);
	if (st <= S_EXTRACTED) xpc_api_misuse(NOT_ACTIVE);
	if (st == S_CANCELING || st == S_CANCELED) return error_during_cancelation(st);
	xpc_connection_send_message(s->conn, m);
	return NULL;
}
// the reply was an error of the connection: the session is over; the error of the cancelation is what the caller gets (libxpc: __xpc_session_cancel_after_reply_error)
static xpc_object_t cancel_after_reply_error(struct session *s, xpc_object_t reply)
{
	int reason = reply == (xpc_object_t)&_xpc_error_connection_invalid ? R_INVALIDATED : reply == (xpc_object_t)&_xpc_error_peer_code_signing_requirement ? R_PEER_FORBIDDEN : R_INTERRUPTED;
	cancel_after(s, reason);
	pthread_mutex_lock(&s->lock);
	xpc_object_t e = s->cancel->error;
	pthread_mutex_unlock(&s->lock);
	return e ? xpc_retain(e) : NULL;
}
XPC_EXPORT xpc_object_t xpc_session_send_message_with_reply_sync(xpc_object_t x, xpc_object_t m, xpc_object_t *error_out)
{
	struct session *s = S(x);
	int st = session_state(s);
	if (st <= S_EXTRACTED) xpc_api_misuse(NOT_ACTIVE);
	void *ctx = dispatch_get_context(s->q);
	if (ctx) dispatch_assert_queue_not((dispatch_queue_t)ctx);
	if (st == S_CANCELING || st == S_CANCELED) {
		xpc_object_t e = error_during_cancelation(st);
		if (error_out) *error_out = e; else xpc_release(e);
		return NULL;
	}
	pthread_mutex_lock(&s->lock);
	s->inflight++;
	pthread_mutex_unlock(&s->lock);
	xpc_object_t r = xpc_connection_send_message_with_reply_sync(s->conn, m);
	decrement_inflight(s);
	if (!r) return NULL;
	if (xpc_get_type(r) != XT(error)) return r;
	xpc_object_t e = cancel_after_reply_error(s, r);
	if (error_out) *error_out = e; else if (e) xpc_release(e);
	return NULL;
}
typedef void (^reply_t)(xpc_object_t, xpc_object_t);
XPC_EXPORT void xpc_session_send_message_with_reply_async(xpc_object_t x, xpc_object_t m, reply_t h)
{
	struct session *s = S(x);
	int st = session_state(s);
	if (st <= S_EXTRACTED) xpc_api_misuse(NOT_ACTIVE);
	reply_t handler = Block_copy(h);
	if (st == S_CANCELING || st == S_CANCELED) {
		xpc_object_t e = error_during_cancelation(st);
		dispatch_async(s->q, ^{ handler(NULL, e); xpc_release(e); Block_release(handler); });
		return;
	}
	xpc_retain(x);
	pthread_mutex_lock(&s->lock);
	s->inflight++;
	pthread_mutex_unlock(&s->lock);
	xpc_connection_send_message_with_reply(s->conn, m, s->q, ^(xpc_object_t reply) {
		decrement_inflight(s);
		if (xpc_get_type(reply) != XT(error)) handler(reply, NULL);
		else {
			xpc_object_t e = cancel_after_reply_error(s, reply);
			if (e) { handler(NULL, e); xpc_release(e); }
		}
		Block_release(handler);
		xpc_release((xpc_object_t)s);
	});
}
XPC_EXPORT void xpc_session_set_target_user_session_uid(xpc_object_t x, uid_t uid)
{
	assert_inactive(S(x), "set target user session UID");
	xpc_connection_set_target_user_session_uid(S(x)->conn, uid);
}
XPC_EXPORT void xpc_session_set_instance(xpc_object_t x, const unsigned char *uuid)
{
	assert_inactive(S(x), "set instance");
	xpc_connection_set_oneshot_instance(S(x)->conn, uuid);
}
XPC_EXPORT void xpc_session_set_peer_requirement(xpc_object_t x, xpc_object_t requirement)
{
	assert_inactive(S(x), "set peer requirement");
	xpc_connection_set_peer_requirement(S(x)->conn, requirement);
}
XPC_EXPORT int xpc_session_set_peer_code_signing_requirement(xpc_object_t x, const char *requirement)
{
	return xpc_connection_set_peer_code_signing_requirement(S(x)->conn, requirement);
}

/* ---- listeners ---- */
static const char *const listener_state_names[] = { "Inactive", "Active", "Canceled" };
static int listener_state(struct listener *l)
{
	pthread_mutex_lock(&l->lock);
	int r = l->state;
	pthread_mutex_unlock(&l->lock);
	return r;
}
XPC_EXPORT char *xpc_listener_copy_description(xpc_object_t x)
{
	int st = listener_state(L(x));
	char *id = concise(L(x)->conn, "Listener");
	char *r = vformat("%s(%s)", id, st >= 1 && st <= 3 ? listener_state_names[st - 1] : "Unknown");
	free(id);
	return r;
}
static void listener_event(struct listener *l, xpc_object_t ev)
{
	if (listener_state(l) != 2) return;	// "Received event on inactive Listener"
	if (ev == (xpc_object_t)&_xpc_error_connection_invalid || ev == (xpc_object_t)&_xpc_error_connection_interrupted) return;
	if (xpc_get_type(ev) != XT(connection)) return;	// "Received object of unsupported type"
	xpc_object_t err = NULL;
	xpc_object_t s = session_new(ev, l->q, 1, true, &err);
	if (!s) { if (err) xpc_release(err); return; }
	handler_t h = l->incoming_session;
	if (h) h(s);
	err = NULL;
	int st = activate_if_new(S(s), &err);
	if (err) xpc_release(err);
	(void)st;	// 1: activated here; 2: the handler extracted the connection; 3, 5: it activated or rejected the session itself
	xpc_release(s);
}
// libxpc: __xpc_listener_create_with_connection(connection, queue, flags, handler, error_out)
static xpc_object_t listener_new(xpc_connection_t c, dispatch_queue_t q, uint64_t flags, handler_t h, xpc_object_t *error_out)
{
	struct listener *l = xpc_alloc(XT(listener), sizeof *l);
	pthread_mutex_init(&l->lock, NULL);
	l->state = 1;
	l->conn = xpc_retain(c);
	dispatch_retain(q);
	l->q = q;
	l->incoming_session = h ? Block_copy(h) : NULL;
	xpc_retain((xpc_object_t)l);
	xpc_connection_set_event_handler(c, ^(xpc_object_t ev) { listener_event(l, ev); });
	if (!(flags & 1)) {
		int st;
		if (!xpc_listener_activate_internal((xpc_object_t)l, &st, error_out)) {
			xpc_release((xpc_object_t)l);
			return NULL;
		}
	}
	return (xpc_object_t)l;
}

XPC_EXPORT xpc_object_t xpc_listener_create(const char *service, dispatch_queue_t target, uint64_t flags, handler_t h, xpc_object_t *error_out)
{
	if ((flags & 6) == 6) xpc_api_misuse("Cannot force the listener to be both a MachService and a XPCService");
	dispatch_queue_t q = make_queue(target, "com.apple.listener.queue");
	xpc_connection_t c = xpc_connection_create_listener(service, q);
	if ((flags & 2) || !(flags & 4)) xpc_connection_set_legacy(c);	// libxpc: not for a listener that is an XPCService only
	xpc_object_t l = listener_new(c, q, flags, h, error_out);
	dispatch_release(q);
	xpc_release(c);
	return l;
}
XPC_EXPORT xpc_object_t xpc_listener_create_anonymous(dispatch_queue_t target, uint64_t flags, handler_t h)
{
	dispatch_queue_t q = make_queue(target, "com.apple.listener.queue");
	xpc_connection_t c = xpc_connection_create(NULL, q);
	xpc_object_t err = NULL;
	xpc_object_t l = listener_new(c, q, flags, h, &err);
	if (err) xpc_release(err);
	dispatch_release(q);
	xpc_release(c);
	return l;
}
XPC_EXPORT xpc_object_t xpc_listener_create_endpoint(xpc_object_t l) { return xpc_endpoint_create(L(l)->conn); }

static bool xpc_listener_activate_internal(xpc_object_t x, int *state, xpc_object_t *error_out)
{
	struct listener *l = L(x);
	pthread_mutex_lock(&l->lock);
	*state = l->state;
	if (l->state != 1) { pthread_mutex_unlock(&l->lock); return false; }
	xpc_retain(x);
	l->state = 2;
	xpc_connection_activate(l->conn);
	bool bad = xpc_connection_is_invalid(l->conn);
	pthread_mutex_unlock(&l->lock);
	if (!bad) return true;
	char *why = xpc_connection_copy_invalidation_reason(l->conn);
	if (error_out) {
		char *d = vformat("Unable to activate listener: %s", why ?: "(null)");
		*error_out = xpc_rich_error_create(d, false);
		free(d);
	}
	free(why);
	xpc_listener_cancel(x);
	return false;
}
XPC_EXPORT bool xpc_listener_activate(xpc_object_t x, xpc_object_t *error_out)
{
	int st;
	bool ok = xpc_listener_activate_internal(x, &st, error_out);
	if (st == 1) return ok;
	xpc_api_misuse(st == 2 ? "Attempting to activate an already active listener" : "Attempting to activate a listener in an unknown state");
}
XPC_EXPORT void xpc_listener_cancel(xpc_object_t x)
{
	struct listener *l = L(x);
	pthread_mutex_lock(&l->lock);
	int st = l->state;
	if (st != 3) {
		if (l->conn) {
			xpc_connection_set_event_handler(l->conn, ^(xpc_object_t e) { (void)e; });
			xpc_connection_cancel(l->conn);
		}
		l->state = 3;
		if (st == 2) xpc_release(x);
		dispatch_async(l->q, ^{ xpc_release(x); });
	}
	pthread_mutex_unlock(&l->lock);
}
XPC_EXPORT int xpc_listener_set_peer_code_signing_requirement(xpc_object_t x, const char *requirement)
{
	return xpc_connection_set_peer_code_signing_requirement(L(x)->conn, requirement);
}
XPC_EXPORT void xpc_listener_set_peer_requirement(xpc_object_t x, xpc_object_t requirement)
{
	int st = listener_state(L(x));
	if (st != 1) MISUSE("Listener must be inactive to %s, but listener is %s", "set peer requirement", st >= 1 && st <= 3 ? listener_state_names[st - 1] : "Unknown");
	xpc_connection_set_peer_requirement(L(x)->conn, requirement);
}
XPC_EXPORT void xpc_listener_set_incoming_session_handler(xpc_object_t x, handler_t h)
{
	struct listener *l = L(x);
	int st = listener_state(l);
	if (st != 1) MISUSE("Listener must be inactive to %s, but listener is %s", "set incoming session handler", st >= 1 && st <= 3 ? listener_state_names[st - 1] : "Unknown");
	if (l->incoming_session) Block_release(l->incoming_session);
	l->incoming_session = h ? Block_copy(h) : NULL;
}

/* ---- peer requirements (xpc/peer_requirement.h) ----
   Apple's requirement is a lightweight code requirement (LWCR, the DER form of a dictionary) that the kernel's AMFI checks against the code signature
   of the peer by its audit token.  Measured on macOS 26 (AMFI off, as pearOS):
   - creating one checks it against the calling process itself: a requirement that AMFI cannot judge (a key it does not know: "LWCR invalid:
     Requirement not satisfied: <key>") is refused, with the rich error when error_out is given and NULL otherwise; a requirement that the process
     does not meet is fine (it is the peer that has to meet it)
   - a dictionary that does not become LWCR data (empty, a nested empty one, a double...): "Unable to convert LWCR dictionary to LWCR data"
   Here AMFI is not there: the requirement is kept as the dictionary and judged in user space against the entitlements that the kernel reports for the
   token (csops, as xpc_copy_entitlement_for_token); what needs a code signature that pearOS does not have is not met. */
static const char *const lwcr_keys[] = { "signing-identifier", "team-identifier", "team-identifier-for-current-process", "is-init-proc",
	"is-sip-protected", "on-system-volume", "on-authorized-authapfs-volume", "validation-category", "cdhash", "entitlements", "launch-type",
	"parent-proc", "responsible-proc", "$or", "$and", "$not", NULL };

static bool convertible(xpc_object_t v)
{
	xpc_type_t t = xpc_get_type(v);
	if (t == XT(bool) || t == XT(int64) || t == XT(string) || t == XT(data) || t == XT(uint64)) return true;
	if (t == XT(dictionary)) {
		struct xpc_dict_s *d = (void *)v;
		if (!d->n) return false;
		for (size_t i = 0; i < d->n; i++) if (!convertible(d->e[i].val)) return false;
		return true;
	}
	if (t == XT(array)) {
		struct xpc_array_s *a = (void *)v;
		for (size_t i = 0; i < a->n; i++) if (!convertible(a->v[i])) return false;
		return true;
	}
	return false;
}
static xpc_object_t req_new(int kind, xpc_object_t lwcr, const char *legacy)
{
	struct peer_req *r = xpc_alloc(XT(peer_requirement), sizeof *r);
	r->kind = kind;
	if (lwcr) r->lwcr = xpc_retain(lwcr);
	if (legacy) r->legacy = strdup(legacy);
	return (xpc_object_t)r;
}
static xpc_object_t req_error(const char *fmt, const char *arg)
{
	char *d = vformat(fmt, arg);
	xpc_object_t e = xpc_rich_error_create(d, false);
	free(d);
	return e;
}
XPC_EXPORT xpc_object_t xpc_peer_requirement_create_lwcr(xpc_object_t lwcr, xpc_object_t *error_out)
{
	xpc_type_t t = xpc_get_type(lwcr);
	if (t == XT(data)) {	// the DER form: not parsed here
		if (error_out) *error_out = xpc_rich_error_create("LWCR invalid: failed to construct an LWCR from the provided buffer (error: 1)", false);
		return NULL;
	}
	if (t != XT(dictionary)) MISUSE("Attempting to create peer requirement with invalid type: %s", xpc_type_get_name(t));
	if (!convertible(lwcr)) {
		if (error_out) *error_out = xpc_retain((xpc_object_t)&convert_failed);
		return NULL;
	}
	struct xpc_dict_s *d = (void *)lwcr;
	for (size_t i = 0; i < d->n; i++) {
		bool known = false;
		for (int k = 0; lwcr_keys[k]; k++) if (!strcmp(lwcr_keys[k], d->e[i].key)) known = true;
		if (!known) {
			if (error_out) *error_out = req_error("LWCR invalid: Requirement not satisfied: %s", d->e[i].key);
			return NULL;
		}
	}
	return req_new(REQ_LWCR, lwcr, NULL);
}
static xpc_object_t entitlement_requirement(xpc_object_t query, xpc_object_t *error_out)
{
	xpc_object_t reqs = xpc_dictionary_create_empty(), ents = xpc_dictionary_create_empty();
	xpc_dictionary_set_value(ents, "$query", query);
	xpc_dictionary_set_value(reqs, "entitlements", ents);
	xpc_object_t r = xpc_peer_requirement_create_lwcr(reqs, error_out);
	xpc_release(ents);
	xpc_release(reqs);
	return r;
}
static xpc_object_t int_array(int64_t a)
{
	xpc_object_t v = xpc_array_create_empty(), n = xpc_int64_create(a);
	xpc_array_append_value(v, n);
	xpc_release(n);
	return v;
}
static xpc_object_t select_key(const char *name)
{
	xpc_object_t sel = xpc_array_create_empty(), one = xpc_int64_create(1), nm = xpc_string_create(name);
	xpc_array_append_value(sel, one);
	xpc_array_append_value(sel, nm);
	xpc_release(one);
	xpc_release(nm);
	return sel;
}
XPC_EXPORT xpc_object_t xpc_peer_requirement_create_entitlement_exists(const char *entitlement, xpc_object_t *error_out)
{
	xpc_object_t query = xpc_array_create_empty(), sel = select_key(entitlement);
	xpc_array_append_value(query, sel);
	xpc_object_t r = entitlement_requirement(query, error_out);
	xpc_release(sel);
	xpc_release(query);
	return r;
}
XPC_EXPORT xpc_object_t xpc_peer_requirement_create_entitlement_matches_value(const char *entitlement, xpc_object_t value, xpc_object_t *error_out)
{
	xpc_type_t t = xpc_get_type(value);
	int64_t op = t == XT(bool) ? 5 : t == XT(int64) ? 3 : t == XT(string) ? 7 : 0;
	if (!op) MISUSE("Attempting to set entitlement matching value with unsupported value type: %s", xpc_type_get_name(t));
	xpc_object_t query = xpc_array_create_empty(), sel = select_key(entitlement), cmp = int_array(op);
	xpc_array_append_value(cmp, value);
	xpc_array_append_value(query, sel);
	xpc_array_append_value(query, cmp);
	xpc_object_t r = entitlement_requirement(query, error_out);
	xpc_release(cmp);
	xpc_release(sel);
	xpc_release(query);
	return r;
}
static xpc_object_t identity_requirement(const char *signing_identifier, bool team, xpc_object_t *error_out)
{
	xpc_object_t d = xpc_dictionary_create_empty();
	if (team) xpc_dictionary_set_bool(d, "team-identifier-for-current-process", true);
	if (signing_identifier) xpc_dictionary_set_string(d, "signing-identifier", signing_identifier);
	xpc_object_t cat = int_array(team ? 5 : 1);	// (the categories of the query are Apple's: _xpc_create_lwcr_query_for_validation_category)
	xpc_dictionary_set_value(d, "validation-category", cat);
	xpc_release(cat);
	xpc_object_t r = xpc_peer_requirement_create_lwcr(d, error_out);
	xpc_release(d);
	return r;
}
XPC_EXPORT xpc_object_t xpc_peer_requirement_create_team_identity(const char *signing_identifier, xpc_object_t *error_out)
{
	return identity_requirement(signing_identifier, true, error_out);
}
XPC_EXPORT xpc_object_t xpc_peer_requirement_create_platform_identity(const char *signing_identifier, xpc_object_t *error_out)
{
	return identity_requirement(signing_identifier, false, error_out);
}
// a code signing requirement of the old kind: its text is the requirement
xpc_object_t xpc_peer_requirement_create_legacy_code_signing(const char *requirement) { return req_new(REQ_LEGACY, NULL, requirement); }

// the entitlement query: [[1, name]] exists, [[1, name], [5|3|7, value]] has that value
static bool query_matches(xpc_object_t query, xpc_object_t ents)
{
	if (xpc_get_type(query) != XT(array) || !((struct xpc_array_s *)query)->n) return false;
	struct xpc_array_s *q = (void *)query;
	xpc_object_t sel = q->v[0];
	if (xpc_get_type(sel) != XT(array) || ((struct xpc_array_s *)sel)->n != 2) return false;
	xpc_object_t name = ((struct xpc_array_s *)sel)->v[1];
	if (xpc_get_type(name) != XT(string) || !ents) return false;
	xpc_object_t v = xpc_dictionary_get_value(ents, ((struct xpc_string_s *)name)->s);
	if (!v) return false;
	if (q->n == 1) return true;
	struct xpc_array_s *cmp = (void *)q->v[1];
	if (xpc_get_type((xpc_object_t)cmp) != XT(array) || cmp->n != 2) return false;
	xpc_object_t want = cmp->v[1];
	if (xpc_get_type(v) != xpc_get_type(want)) return false;
	if (xpc_get_type(v) == XT(bool)) return ((struct xpc_bool_s *)v)->v == ((struct xpc_bool_s *)want)->v;
	if (xpc_get_type(v) == XT(int64)) return ((struct xpc_num_s *)v)->v.i == ((struct xpc_num_s *)want)->v.i;
	if (xpc_get_type(v) == XT(string)) return !strcmp(((struct xpc_string_s *)v)->s, ((struct xpc_string_s *)want)->s);
	return false;
}
extern int csops_audittoken(pid_t pid, unsigned int ops, void *useraddr, size_t usersize, audit_token_t *token);
#define CS_OPS_STATUS 0
#define CS_OPS_IDENTITY 11
#define CS_OPS_TEAMID 14
#define CS_PLATFORM_BINARY 0x04000000
// what the kernel says of the code signature of a process: the flags, the signing identifier and the team (an empty string when it has none)
static bool cs_string(audit_token_t *t, unsigned op, char *out, size_t n)
{
	char buf[256] = "";
	out[0] = 0;
	if (csops_audittoken((pid_t)t->val[5], op, buf, sizeof buf - 1, t)) return false;
	buf[sizeof buf - 1] = 0;
	strlcpy(out, buf, n);
	return true;
}
static bool cs_flags(audit_token_t *t, uint32_t *flags) { return csops_audittoken((pid_t)t->val[5], CS_OPS_STATUS, flags, sizeof *flags, t) == 0; }

static bool bool_is(xpc_object_t v, bool want) { return xpc_get_type(v) == XT(bool) && ((struct xpc_bool_s *)v)->v == want; }
// one key of a requirement against the process of the token
static bool key_matches(const char *key, xpc_object_t v, audit_token_t *token, xpc_object_t *ents)
{
	if (!strcmp(key, "entitlements")) {
		if (!*ents) *ents = xpc_entitlements_for_token(token);
		xpc_object_t q = xpc_dictionary_get_value(v, "$query");
		return q && query_matches(q, *ents);
	}
	if (!strcmp(key, "is-init-proc")) return xpc_get_type(v) == XT(bool) && ((struct xpc_bool_s *)v)->v == (token->val[5] == 1);
	if (!strcmp(key, "signing-identifier")) {
		char id[256];
		return xpc_get_type(v) == XT(string) && cs_string(token, CS_OPS_IDENTITY, id, sizeof id) && !strcmp(id, ((struct xpc_string_s *)v)->s);
	}
	if (!strcmp(key, "team-identifier-for-current-process")) {
		audit_token_t self;
		char mine[64], theirs[64];
		task_info_t ti = (task_info_t)&self;
		mach_msg_type_number_t cnt = TASK_AUDIT_TOKEN_COUNT;
		if (task_info(mach_task_self(), TASK_AUDIT_TOKEN, ti, &cnt)) return false;
		return bool_is(v, true) && cs_string(&self, CS_OPS_TEAMID, mine, sizeof mine) && cs_string(token, CS_OPS_TEAMID, theirs, sizeof theirs) && mine[0] && !strcmp(mine, theirs);
	}
	if (!strcmp(key, "validation-category")) {	// 1: platform binary; 5: signed with a team (the numbers are this library's)
		uint32_t f = 0;
		char team[64];
		struct xpc_array_s *a = (void *)v;
		if (xpc_get_type(v) != XT(array) || !a->n) return false;
		int64_t cat = ((struct xpc_num_s *)a->v[0])->v.i;
		if (cat == 1) return cs_flags(token, &f) && (f & CS_PLATFORM_BINARY);
		return cs_string(token, CS_OPS_TEAMID, team, sizeof team) && team[0];
	}
	return false;	// what needs more of the code signature than the kernel tells is not met
}
// true when the process of the token meets the requirement; *why names the key that it does not meet (the caller frees it)
bool xpc_peer_requirement_match_token(xpc_object_t requirement, audit_token_t *token, char **why)
{
	struct peer_req *r = (void *)requirement;
	if (r->kind != REQ_LWCR) {
		// measured with AMFI off: no requirement string is met, not even "identifier" of the peer's own identifier; the text is the one of AMFI
		if (why) *why = strdup("Requirement not satisfied: Constraint not matched");
		return false;
	}
	xpc_object_t ents = NULL;
	struct xpc_dict_s *d = (void *)r->lwcr;
	for (size_t i = 0; i < d->n; i++) {
		if (!key_matches(d->e[i].key, d->e[i].val, token, &ents)) {
			if (why) *why = strdup("Requirement not satisfied: Constraint not matched");
			if (ents) xpc_release(ents);
			return false;
		}
	}
	if (ents) xpc_release(ents);
	return true;
}
XPC_EXPORT bool _xpc_peer_requirement_match_token(xpc_object_t requirement, xpc_object_t *error_out, audit_token_t token)
{
	char *why = NULL;
	bool ok = xpc_peer_requirement_match_token(requirement, &token, &why);
	if (!ok && error_out) {
		char *d = vformat("LWCR requirement doesn't match: %s (%d)", why ?: "", 1);
		*error_out = xpc_rich_error_create(d, false);
		free(d);
	}
	free(why);
	return ok;
}
extern void xpc_dictionary_get_audit_token(xpc_object_t m, audit_token_t *t);
XPC_EXPORT bool xpc_peer_requirement_match_received_message(xpc_object_t requirement, xpc_object_t message, xpc_object_t *error_out)
{
	audit_token_t t;
	memset(&t, 0, sizeof t);
	xpc_dictionary_get_audit_token(message, &t);
	return _xpc_peer_requirement_match_token(requirement, error_out, t);
}

/* ---- xpc_connection_set_peer_*requirement: the requirement is made and set; 22 (EINVAL) when it cannot be made ---- */
static int set_made(xpc_connection_t c, xpc_object_t r)
{
	if (!r) return 22;
	xpc_connection_set_peer_requirement(c, r);
	xpc_release(r);
	return 0;
}
XPC_EXPORT int xpc_connection_set_peer_entitlement_exists_requirement(xpc_connection_t c, const char *entitlement)
{
	return set_made(c, xpc_peer_requirement_create_entitlement_exists(entitlement, NULL));
}
XPC_EXPORT int xpc_connection_set_peer_entitlement_matches_value_requirement(xpc_connection_t c, const char *entitlement, xpc_object_t value)
{
	return set_made(c, xpc_peer_requirement_create_entitlement_matches_value(entitlement, value, NULL));
}
XPC_EXPORT int xpc_connection_set_peer_team_identity_requirement(xpc_connection_t c, const char *signing_identifier)
{
	return set_made(c, xpc_peer_requirement_create_team_identity(signing_identifier, NULL));
}
XPC_EXPORT int xpc_connection_set_peer_platform_identity_requirement(xpc_connection_t c, const char *signing_identifier)
{
	return set_made(c, xpc_peer_requirement_create_platform_identity(signing_identifier, NULL));
}
XPC_EXPORT int xpc_connection_set_peer_lightweight_code_requirement(xpc_connection_t c, xpc_object_t lwcr)
{
	return set_made(c, xpc_peer_requirement_create_lwcr(lwcr, NULL));
}
XPC_EXPORT int xpc_connection_set_peer_code_signing_requirement(xpc_connection_t c, const char *requirement)
{
	if (xpc_connection_has_peer_requirement(c)) xpc_api_misuse("xpc_connection_set_peer_code_signing_requirement() must be called no more than once");
	// Apple's Security parses the text and answers EINVAL for one that is not a requirement; a text with unbalanced parentheses or quotes is what is refused here
	int depth = 0, quotes = 0;
	for (const char *p = requirement; p && *p; p++) {
		if (*p == '"') quotes ^= 1;
		else if (!quotes && *p == '(') depth++;
		else if (!quotes && *p == ')' && --depth < 0) break;
	}
	if (!requirement || !*requirement || depth || quotes) return 22;
	return set_made(c, xpc_peer_requirement_create_legacy_code_signing(requirement));
}
XPC_EXPORT void xpc_connection_set_target_user_session_uid(xpc_connection_t c, uid_t uid)
{
	(void)c; (void)uid;
	xpc_api_misuse("Setting target user session is only supported on embedded.");
}
