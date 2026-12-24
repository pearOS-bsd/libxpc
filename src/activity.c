// SPDX-License-Identifier: BSD-2-Clause
// xpc_activity_*.  As Apple's libxpc (decompiled, macOS 26.7.2; the names of the log lines are Apple's), and measured on the Mac VM: an activity is NOT
// scheduled by the process or by dasd.  The process hands the criteria dictionary to launchd (xpc_set_event, stream "com.apple.xpc.activity", the name of
// the activity, the criteria with the key _SequenceNumber added); the publisher of that stream (on the Mac: UserEventAgent, which submits it to dasd through
// CTS) sends an event of the stream when the activity is to run: {XPCEventName, _SequenceNumber, _ReplyEndpoint}.  The process opens a connection to the
// endpoint, asks for the state RUN ({state: 2}, replied with {state: 2, eligible}) and calls the handler.  When the handler returns (and on every
// xpc_activity_set_state) the new state goes over the same connection ({state, completion_status}).
// A process that is not a launchd job ("unmanaged": XPC_FLAGS bit 0 clear) connects to the mach service com.apple.xpc.activity.unmanaged instead.
// pearOS has no UserEventAgent and no dasd: nothing ever sends an event, an activity with criteria stays in the state WAIT and its handler is not called
// (the same as an unmanaged process on the Mac, measured with test/activity_test.c); an activity registered with XPC_ACTIVITY_CHECK_IN gets its
// handler called once with the state CHECK_IN, as on the Mac.  There is no scheduler here.
// The control channel (xpc_activity_run/list/debug) is Apple's: a connection to com.apple.xpc.activity.control on a suspended queue below the activity queue; an
// event of the stream com.apple.xpc.activity.control with _ReplyEndpoint replaces that connection (the managed case).
// Not done: the events of the unmanaged service (no server
// known), the run loop reason of CoreFoundation while an activity runs, the criteria checks of the later states that only dasd makes.
#include "internal.h"

typedef void (^xpc_handler_t)(xpc_object_t);
typedef void (^act_handler_t)(xpc_object_t);
extern void xpc_set_event(const char *stream, const char *name, xpc_object_t descriptor);
extern xpc_object_t xpc_copy_event(const char *stream, const char *name);
extern void xpc_set_event_stream_handler(const char *stream, dispatch_queue_t queue, xpc_handler_t handler);
extern xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t q, uint64_t flags);
extern xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t e);
extern void xpc_connection_set_event_handler(xpc_connection_t c, xpc_handler_t h);
extern void xpc_connection_set_target_queue(xpc_connection_t c, dispatch_queue_t q);
extern void xpc_connection_activate(xpc_connection_t c);
extern void xpc_connection_send_message(xpc_connection_t c, xpc_object_t m);
extern void xpc_connection_send_message_with_reply(xpc_connection_t c, xpc_object_t m, dispatch_queue_t q, xpc_handler_t h);
extern xpc_object_t os_transaction_create(const char *description);
extern bool xpc_bool_get_value(xpc_object_t);
extern int64_t xpc_int64_get_value(xpc_object_t);
extern uint64_t xpc_uint64_get_value(xpc_object_t);
extern void xpc_dictionary_set_bool(xpc_object_t, const char *, bool);
extern int64_t pear_dictionary_get_int64(xpc_object_t, const char *);

#define IS(o, n) ((o) && (o)->isa == (xpc_type_t)&OBJC_CLASS_$_OS_xpc_##n)
#define STREAM "com.apple.xpc.activity"

enum { ST_CHECK_IN = 0, ST_WAIT = 1, ST_RUN = 2, ST_DEFER = 3, ST_CONTINUE = 4, ST_DONE = 5 };
enum { F_RUNNING = 1, F_ELIGIBLE = 2, F_REPEATING = 4, F_REGISTERED = 8 };

struct registration;
struct activity {
	XPC_HEADER;
	char *name;
	xpc_object_t criteria;		// the dictionary, the check-in marker or NULL
	dispatch_queue_t queue;		// its own serial queue
	act_handler_t handler;
	int64_t state, pending_state;
	xpc_object_t conn;		// to the publisher (from _ReplyEndpoint), or the unmanaged service
	mach_port_t conn_port;
	uint64_t generation, last_seqno;
	uint64_t seqno;			// of the criteria this activity was given
	xpc_object_t txn;		// os_transaction while the activity runs
	unsigned flags;
	struct registration *reg;
	struct activity *next, *prev;	// the activities of a registration
	struct handler_entry *handlers;	// eligibility changed handlers
	xpc_object_t unmanaged_pending;
};
struct handler_entry { struct activity *act; act_handler_t block; struct handler_entry *next, *prev; };

// one per name, outlives the activities
struct registration {
	char *name;
	xpc_object_t criteria;
	uint64_t seqno;			// of the criteria (-1: unregistered)
	struct activity *first;
	struct registration *next, *prev;
	uint64_t pending_seqno;		// an event that came before the process asked for it
	xpc_object_t pending_endpoint, pending_txn;
};

static struct xpc_string_s check_in_obj = { .isa = &OBJC_CLASS_$_OS_xpc_string, .ref_cnt = XPC_GLOBAL_REFCNT, .xref_cnt = XPC_GLOBAL_REFCNT, .s = (char *)"<CHECK-IN>", .len = 10 };
XPC_EXPORT xpc_object_t XPC_ACTIVITY_CHECK_IN = (xpc_object_t)&check_in_obj;
#define CHECK_IN ((xpc_object_t)&check_in_obj)

static dispatch_queue_t aq;		// every list below is touched on it only
static struct registration *regs;
static bool managed;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static void dispatch_event(xpc_object_t event, xpc_object_t unmanaged_conn);
static void set_state_private(struct activity *a, int64_t state, int64_t status);
static void unregister_activity(struct activity *a);
XPC_EXPORT void xpc_activity_set_criteria(xpc_object_t xa, xpc_object_t criteria);
extern const char *_xpc_event_key_name;
extern void xpc_connection_cancel(xpc_connection_t c);
extern struct xpc_bool_s _xpc_bool_true;

static void init_once(void)
{
	const char *f = getenv("XPC_FLAGS");
	managed = (strtoll(f ? f : "0x0", NULL, 16) & 1) != 0;
	aq = dispatch_queue_create("com.apple.xpc.activity", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_BACKGROUND, 0));
	if (managed) xpc_set_event_stream_handler(STREAM, dispatch_get_global_queue(QOS_CLASS_BACKGROUND, 0), ^(xpc_object_t e) { dispatch_event(e, NULL); });
}
static void init(void) { pthread_once(&once, init_once); }

static struct registration *find_registration(const char *name)	// on aq; makes it when there is none
{
	for (struct registration *r = regs; r; r = r->next) if (!strcmp(r->name, name)) return r;
	struct registration *r = calloc(1, sizeof *r);
	r->name = strdup(name);
	r->next = regs;
	if (regs) regs->prev = r;
	regs = r;
	return r;
}
static void reg_free(struct registration *r)
{
	if (r->prev) r->prev->next = r->next; else regs = r->next;
	if (r->next) r->next->prev = r->prev;
	free(r->name);
	free(r);
}

static void normalize_integer(xpc_object_t d, const char *key)
{
	xpc_object_t v = xpc_dictionary_get_value(d, key);
	if (!v) return;
	if (v->isa == XT(uint64)) { uint64_t u = xpc_uint64_get_value(v); xpc_dictionary_set_int64(d, key, u < 0x7fffffffffffffffull ? (int64_t)u : 0x7fffffffffffffffll); }
	else if (v->isa == XT(int64) && xpc_int64_get_value(v) < 0) xpc_dictionary_set_value(d, key, NULL);
}
static void normalize_criteria(xpc_object_t d)
{
	if (!d) return;
	normalize_integer(d, "Delay");
	normalize_integer(d, "RandomInitialDelay");
	normalize_integer(d, "GracePeriod");
	normalize_integer(d, "Interval");
}

static void call_handler(struct activity *a)	// on a->queue
{
	dispatch_assert_queue(a->queue);
	if (a->handler) a->handler((xpc_object_t)a);
	int64_t s = a->pending_state ? a->pending_state : a->state;
	switch (s) {
	case ST_CHECK_IN: case ST_DEFER: case ST_DONE: set_state_private(a, ST_WAIT, 0); break;
	case ST_WAIT: case ST_CONTINUE: break;
	case ST_RUN: set_state_private(a, ST_DONE, 0); break;
	default: abort();
	}
}

static void notify_eligibility(struct activity *a)
{
	xpc_retain((xpc_object_t)a);
	dispatch_async(aq, ^{
		for (struct handler_entry *h = a->handlers; h; h = h->next) {
			act_handler_t blk = Block_copy(h->block);
			xpc_retain((xpc_object_t)a);
			dispatch_async(a->queue, ^{ blk((xpc_object_t)a); Block_release(blk); xpc_release((xpc_object_t)a); });
		}
		xpc_release((xpc_object_t)a);
	});
}
static void set_eligible(struct activity *a, bool e)
{
	bool was = a->flags & F_ELIGIBLE;
	a->flags = (a->flags & ~F_ELIGIBLE) | (e ? F_ELIGIBLE : 0);
	if (was && !e) notify_eligibility(a);
}

static void end_running(struct activity *a)
{
	if (!(a->flags & F_RUNNING)) return;
	a->flags &= ~F_RUNNING;
	if (a->txn) { xpc_release(a->txn); a->txn = NULL; }
}

// the answer of the publisher to a state we sent ({state, eligible}): Apple's _xpc_activity_set_state_from_cts
static void set_state_from_cts(struct activity *a, xpc_object_t reply)	// on a->queue
{
	dispatch_assert_queue(a->queue);
	int64_t s = pear_dictionary_get_int64(reply, "state");
	if (a->state == s && a->last_seqno == a->seqno) return;
	a->state = s;
	a->last_seqno = a->seqno;
	a->pending_state = 0;
	switch (s) {
	case ST_RUN: {
		xpc_object_t e = xpc_dictionary_get_value(reply, "eligible");
		if (e) set_eligible(a, e == (xpc_object_t)&_xpc_bool_true);
		call_handler(a);
		break;
	}
	case ST_DONE:
		if (!(a->flags & F_REPEATING)) dispatch_sync(aq, ^{ unregister_activity(a); });
		end_running(a);
		break;
	case ST_WAIT: case ST_DEFER: end_running(a); break;
	}
}

// what Apple does when the criteria were changed while a connection is open (kept for the unmanaged case): the state is answered by the process itself
static void set_state_fakereply(struct activity *a)
{
	xpc_object_t r = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_int64(r, "state", a->pending_state);
	set_state_from_cts(a, r);
	xpc_release(r);
}

static void set_state_private(struct activity *a, int64_t state, int64_t status)
{
	if (state == ST_CHECK_IN) {
		dispatch_assert_queue(a->queue);
		a->state = 0;
		call_handler(a);
	} else if (a->conn && a->pending_state != state) {
		a->pending_state = state;
		uint64_t gen = a->generation;
		xpc_retain((xpc_object_t)a);
		dispatch_async(a->queue, ^{
			if (gen == a->generation) {
				xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
				xpc_dictionary_set_int64(m, "state", state);
				if (state == ST_DONE) xpc_dictionary_set_int64(m, "completion_status", status);
				xpc_retain((xpc_object_t)a);
				xpc_connection_send_message_with_reply(a->conn, m, a->queue, ^(xpc_object_t r) {
					if (r->isa == XT(error)) set_state_fakereply(a); else set_state_from_cts(a, r);
					xpc_release((xpc_object_t)a);
				});
				xpc_release(m);
			} else {
				xpc_retain((xpc_object_t)a);
				dispatch_async(a->queue, ^{ set_state_fakereply(a); xpc_release((xpc_object_t)a); });
			}
			xpc_release((xpc_object_t)a);
		});
	}
}

/* ---- registrations (all on aq) ---- */
static void unregister_activity(struct activity *a)	// ___xpc_activity_unregister
{
	if (!(a->flags & F_REGISTERED)) return;
	a->flags &= ~F_REGISTERED;
	if (a->prev) a->prev->next = a->next; else a->reg->first = a->next;
	if (a->next) a->next->prev = a->prev;
	a->next = a->prev = NULL;
	xpc_release((xpc_object_t)a);
}
// reg without activity: all of them; returns true when it was the last registration of the name (the event is removed from launchd then)
static bool unregister_reg(struct registration *r, struct activity *a)
{
	if (a) unregister_activity(a);
	else while (r->first) unregister_activity(r->first);
	bool last = r->first == NULL;
	if (last) {
		if (managed) xpc_set_event(STREAM, r->name, NULL);
		if (r->pending_txn) { xpc_release(r->pending_txn); r->pending_txn = NULL; }
		if (r->criteria) { xpc_release(r->criteria); r->criteria = NULL; }
		if (r->pending_endpoint) { xpc_release(r->pending_endpoint); r->pending_endpoint = NULL; }
		if (a) reg_free(r);
		else { r->pending_seqno = 0; r->seqno = (uint64_t)-1; }
	}
	return last;
}

static void unmanaged_connect(struct activity *a, struct registration *r)
{
	if (a->conn) { xpc_connection_cancel(a->conn); xpc_release(a->conn); }
	xpc_connection_t c = xpc_connection_create_mach_service("com.apple.xpc.activity.unmanaged", dispatch_get_global_queue(QOS_CLASS_BACKGROUND, 0), 0);
	xpc_retain((xpc_object_t)a);
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) {
		// events of the unmanaged service: no server is known (nothing answers on the Mac VM), so only the reconnect of Apple's handler is done
		if (e == (xpc_object_t)&_xpc_error_connection_interrupted) xpc_activity_set_criteria((xpc_object_t)a, a->criteria);
		else if (e->isa == XT(dictionary)) dispatch_event(e, c);
	});
	xpc_connection_activate(c);
	a->conn = c;
	a->generation++;
}

// __xpc_activity_set_criteria: on aq, the registration takes the criteria and tells launchd
static void reg_set_criteria(struct registration *r, struct activity *a, xpc_object_t criteria)
{
	if (r->criteria) xpc_release(r->criteria);
	if (criteria == CHECK_IN) {
		r->criteria = managed ? xpc_copy_event(STREAM, r->name) : NULL;
		if (r->criteria) { r->seqno = pear_dictionary_get_uint64(r->criteria, "_SequenceNumber"); normalize_criteria(r->criteria); }
		else r->seqno = 1;
	} else {
		r->seqno++;
		r->criteria = criteria;
		xpc_dictionary_set_uint64(criteria, "_SequenceNumber", r->seqno);
		if (managed) xpc_set_event(STREAM, r->name, criteria);
		else {
			unmanaged_connect(a, r);
			xpc_object_t m = xpc_copy(r->criteria);
			xpc_dictionary_set_string(m, "name", r->name);
			xpc_connection_send_message(a->conn, m);
			xpc_release(m);
		}
	}
	if (a->criteria && a->criteria != CHECK_IN) xpc_release(a->criteria);
	if (r->criteria) {
		a->criteria = xpc_retain(r->criteria);
		xpc_object_t iv = xpc_dictionary_get_value(a->criteria, "Interval");
		a->flags = (a->flags & ~F_REPEATING) | (iv && xpc_int64_get_value(iv) != 0 ? F_REPEATING : 0);
		xpc_object_t rp = xpc_dictionary_get_value(a->criteria, "Repeating");
		if (rp) a->flags = (a->flags & ~F_REPEATING) | (xpc_bool_get_value(rp) ? F_REPEATING : 0);
	} else {
		a->criteria = NULL;
		a->flags &= ~F_REPEATING;
	}
	a->seqno = r->seqno;
}

/* ---- the events of the stream ---- */
static void event_handler_of_connection(xpc_object_t event, xpc_object_t conn_event_dict, uint64_t seqno, xpc_connection_t conn, bool unmanaged);
static void setup_control_channel(xpc_object_t event);
static void dispatch_event(xpc_object_t event, xpc_object_t uconn)
{
	bool unmanaged = uconn != NULL;
	const char *name = pear_dictionary_get_string(event, unmanaged ? "name" : _xpc_event_key_name);
	if (!name) return;
	if (!unmanaged && !strcmp(name, "com.apple.xpc.activity.control")) { setup_control_channel(event); return; }
	xpc_object_t txn = os_transaction_create(name);
	uint64_t seqno = pear_dictionary_get_uint64(event, "_SequenceNumber");
	xpc_object_t endpoint = unmanaged ? NULL : xpc_dictionary_get_value(event, "_ReplyEndpoint");
	__block struct activity *found = NULL;
	char *nm = strdup(name);
	dispatch_sync(aq, ^{
		struct registration *r = find_registration(nm);
		bool newer = false;
		struct activity *a = r->first, *nx;
		for (; a; a = nx) {
			nx = a->next;
			if (a->state == ST_CHECK_IN && a->criteria == CHECK_IN) reg_set_criteria(r, a, CHECK_IN);	// still checking in: ask launchd again
			if (a->seqno == seqno) {
				if (unmanaged && a->conn != uconn) continue;	// an event of another connection than the one of the activity: ignored
				found = (struct activity *)xpc_retain((xpc_object_t)a);
				break;
			}
			if (a->seqno > seqno) { newer = true; continue; }		// the event is older than the activity: nothing to do
			if (seqno > r->seqno) continue;
			if (unregister_reg(r, a)) { r = NULL; break; }			// an older activity than the event: unregistered
		}
		if (!r || newer || found) return;
		if (r->seqno == (uint64_t)-1) return;
		r->pending_seqno = seqno;						// the event came before the process asked for it
		if (r->pending_txn) xpc_release(r->pending_txn);
		r->pending_txn = xpc_retain(txn);
		if (r->pending_endpoint) { xpc_release(r->pending_endpoint); r->pending_endpoint = NULL; }
		if (endpoint) r->pending_endpoint = xpc_retain(endpoint);
	});
	free(nm);
	if (found) {
		struct activity *a = found;
		if (unmanaged) {	// the unmanaged service tells the eligibility with the event
			xpc_object_t el = xpc_dictionary_get_value(event, "eligible");
			if (el) set_eligible(a, el == (xpc_object_t)&_xpc_bool_true);
		}
		if (endpoint) xpc_retain(endpoint);
		xpc_retain(event);
		xpc_retain(txn);
		dispatch_async(a->queue, ^{
			if (!(a->flags & F_RUNNING)) { a->flags |= F_RUNNING; a->txn = xpc_retain(txn); }
			xpc_release(txn);
			if (unmanaged) {	// {run: true} starts it, other events only change the eligibility
				if (xpc_dictionary_get_value(event, "run") == (xpc_object_t)&_xpc_bool_true) {
					a->flags |= F_ELIGIBLE;
					set_state_private(a, ST_RUN, 0);
				}
				xpc_release(event);
				xpc_release((xpc_object_t)a);
				return;
			}
			if (endpoint && a->conn && ((struct xpc_port_s *)endpoint)->port != a->conn_port) {
				xpc_connection_cancel(a->conn); xpc_release(a->conn); a->conn = NULL;
			}
			if (endpoint && !a->conn) {
				xpc_connection_t c = xpc_connection_create_from_endpoint(endpoint);
				xpc_connection_set_target_queue(c, aq);
				a->conn = c;
				a->conn_port = ((struct xpc_port_s *)endpoint)->port;
				uint64_t sq = seqno;
				xpc_object_t ev = event;
				xpc_retain(ev);
				xpc_connection_set_event_handler(c, ^(xpc_object_t e) {
					// the publisher tells us that the eligibility changed: {eligible: bool}
					if (e->isa != XT(dictionary)) return;
					xpc_object_t el = xpc_dictionary_get_value(e, "eligible");
					const char *n = pear_dictionary_get_string(ev, _xpc_event_key_name);
					if (!el || !n) return;
					struct registration *r = find_registration(n);
					for (struct activity *x = r->first; x; x = x->next)
						if (x->seqno == sq && x->conn == c) set_eligible(x, el == (xpc_object_t)&_xpc_bool_true);
				});
				xpc_connection_activate(c);
			}
			if (endpoint) xpc_release(endpoint);
			xpc_release(event);
			a->flags |= F_ELIGIBLE;
			set_state_private(a, ST_RUN, 0);
			xpc_release((xpc_object_t)a);
		});
	}
	xpc_release(txn);
}

/* ---- the API ---- */
XPC_EXPORT void xpc_activity_set_criteria(xpc_object_t xa, xpc_object_t criteria)
{
	struct activity *a = (struct activity *)xa;
	init();
	xpc_object_t c = criteria;
	if (c != CHECK_IN) { c = xpc_copy(criteria); normalize_criteria(c); }
	xpc_retain(xa);
	dispatch_async(a->queue, ^{
		__block xpc_object_t pending_event = NULL, pending_txn = NULL;
		int64_t state = c != CHECK_IN;
		dispatch_sync(aq, ^{
			if (!(a->flags & F_REGISTERED)) { if (c != CHECK_IN) xpc_release(c); return; }	// unregistered meanwhile
			struct registration *r = find_registration(a->name);
			reg_set_criteria(r, a, c);
			if ((r->pending_seqno || r->pending_endpoint) && r->pending_seqno >= r->seqno) {
				pending_event = xpc_dictionary_create(NULL, NULL, 0);
				xpc_dictionary_set_string(pending_event, _xpc_event_key_name, r->name);
				xpc_dictionary_set_uint64(pending_event, "_SequenceNumber", r->pending_seqno);
				if (r->pending_endpoint) xpc_dictionary_set_value(pending_event, "_ReplyEndpoint", r->pending_endpoint);
				pending_txn = r->pending_txn;
				r->pending_txn = NULL;
			}
			if (r->pending_seqno || r->pending_endpoint || r->pending_txn) {
				r->pending_seqno = 0;
				if (r->pending_endpoint) { xpc_release(r->pending_endpoint); r->pending_endpoint = NULL; }
				if (r->pending_txn) { xpc_release(r->pending_txn); r->pending_txn = NULL; }
			}
		});
		set_state_private(a, state, 0);
		if (pending_event) {
			if (c == CHECK_IN) {
				xpc_retain(pending_event);
				dispatch_async(dispatch_get_global_queue(QOS_CLASS_BACKGROUND, 0), ^{ dispatch_event(pending_event, NULL); xpc_release(pending_event); });
			}
			xpc_release(pending_event);
		}
		if (pending_txn) xpc_release(pending_txn);
		xpc_release(xa);
	});
}

XPC_EXPORT void xpc_activity_register(const char *identifier, xpc_object_t criteria, void (^handler)(xpc_object_t))
{
	init();
	struct activity *a = xpc_alloc(XT(activity), sizeof *a);
	a->name = strdup(identifier);
	char *label;
	if (asprintf(&label, "com.apple.xpc.activity.%s", identifier) < 0) abort();
	a->queue = dispatch_queue_create(label, dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_BACKGROUND, 0));
	free(label);
	a->handler = Block_copy(handler);
	if (criteria == CHECK_IN) a->criteria = CHECK_IN;
	dispatch_sync(aq, ^{
		struct registration *r = find_registration(identifier);
		if (r->seqno == (uint64_t)-1) r->seqno = 0;
		a->reg = r;
		a->next = r->first;
		if (r->first) r->first->prev = a;
		r->first = a;
		a->flags |= F_REGISTERED;
		xpc_retain((xpc_object_t)a);
	});
	xpc_activity_set_criteria((xpc_object_t)a, criteria);
	xpc_release((xpc_object_t)a);
}

XPC_EXPORT void xpc_activity_unregister(const char *identifier)
{
	init();
	dispatch_sync(aq, ^{ unregister_reg(find_registration(identifier), NULL); });
}

XPC_EXPORT int64_t xpc_activity_get_state(xpc_object_t a) { struct activity *x = (void *)a; return x->pending_state ? x->pending_state : x->state; }
XPC_EXPORT bool xpc_activity_should_defer(xpc_object_t a) { return !(((struct activity *)a)->flags & F_ELIGIBLE); }

XPC_EXPORT bool xpc_activity_set_state_with_completion_status(xpc_object_t xa, int64_t state, int64_t status)
{
	struct activity *a = (void *)xa;
	if (status && state != ST_DONE) return false;
	int64_t cur = a->pending_state ? a->pending_state : a->state;
	bool ok = false;
	if (cur == ST_CONTINUE) ok = state == ST_DONE || state == ST_DEFER;
	else if (cur == ST_RUN) ok = state >= ST_DEFER && state <= ST_DONE;
	if (!ok) return false;
	set_state_private(a, state, status);
	return true;
}
XPC_EXPORT bool xpc_activity_set_state(xpc_object_t a, int64_t state) { return xpc_activity_set_state_with_completion_status(a, state, 0); }
XPC_EXPORT bool xpc_activity_set_completion_status(xpc_object_t a, int64_t status) { return xpc_activity_set_state_with_completion_status(a, ST_DONE, status); }

XPC_EXPORT xpc_object_t xpc_activity_copy_criteria(xpc_object_t xa)
{
	struct activity *a = (void *)xa;
	__block xpc_object_t r = NULL;
	init();
	dispatch_sync(aq, ^{
		if (!a->criteria || a->criteria == CHECK_IN) return;
		r = xpc_copy(a->criteria);
		if (r) xpc_dictionary_set_value(r, "_SequenceNumber", NULL);
	});
	return r;
}
XPC_EXPORT char *xpc_activity_copy_identifier(xpc_object_t a) { struct activity *x = (void *)a; return x->name ? strdup(x->name) : NULL; }
XPC_EXPORT dispatch_queue_t xpc_activity_copy_dispatch_queue(xpc_object_t a) { struct activity *x = (void *)a; dispatch_retain(x->queue); return x->queue; }

XPC_EXPORT bool xpc_activity_should_be_data_budgeted(xpc_object_t xa)
{
	struct activity *a = (void *)xa;
	__block bool r = false;
	init();
	dispatch_sync(aq, ^{
		const char *p = pear_dictionary_get_string(a->criteria, "Priority");
		if (!p || !strncmp(p, "Maintenance", 11)) { r = true; return; }
		xpc_object_t b = xpc_dictionary_get_value(a->criteria, "DataBudgeting");
		if (b) r = xpc_bool_get_value(b);
	});
	return r;
}
// answered 0 by Apple's library, as are the two defer_until names
XPC_EXPORT int xpc_activity_defer_until_percentage(xpc_object_t a, int p) { (void)a; (void)p; return 0; }
XPC_EXPORT int xpc_activity_defer_until_network_change(xpc_object_t a) { (void)a; return 0; }
XPC_EXPORT int xpc_activity_get_percentage(xpc_object_t a) { (void)a; return 0; }

XPC_EXPORT void *xpc_activity_add_eligibility_changed_handler(xpc_object_t xa, void (^handler)(xpc_object_t))
{
	struct activity *a = (void *)xa;
	init();
	dispatch_assert_queue_not(aq);
	struct handler_entry *h = calloc(1, sizeof *h);
	h->act = (struct activity *)xpc_retain(xa);
	h->block = Block_copy(handler);
	dispatch_sync(aq, ^{
		h->next = a->handlers;
		if (a->handlers) a->handlers->prev = h;
		a->handlers = h;
	});
	xpc_retain(xa);
	act_handler_t blk = Block_copy(handler);
	dispatch_async(a->queue, ^{ blk(xa); Block_release(blk); xpc_release(xa); });	// called once at once with the current state
	return h;
}
XPC_EXPORT void xpc_activity_remove_eligibility_changed_handler(void *handle)
{
	struct handler_entry *h = handle;
	dispatch_assert_queue_not(aq);
	dispatch_sync(aq, ^{
		if (h->next) h->next->prev = h->prev;
		if (h->prev) h->prev->next = h->next; else h->act->handlers = h->next;
	});
	xpc_release((xpc_object_t)h->act);
	Block_release(h->block);
	free(h);
}

void xpc_activity_dispose(xpc_object_t o)
{
	struct activity *a = (void *)o;
	end_running(a);
	free(a->name);
	if (a->queue) dispatch_release(a->queue);
	if (a->handler) Block_release(a->handler);
	if (a->conn) { xpc_connection_cancel(a->conn); xpc_release(a->conn); }
	if (a->criteria && a->criteria != CHECK_IN) xpc_release(a->criteria);
}

// ---- the control channel (decompiled: __xpc_activity_create_control_channel, __xpc_activity_setup_control_channel, xpc_activity_run/list/debug)
static dispatch_queue_t control_queue;
static xpc_connection_t control_connection;
static pthread_once_t control_once = PTHREAD_ONCE_INIT;
extern dispatch_queue_t dispatch_queue_create_with_target(const char *label, dispatch_queue_attr_t attr, dispatch_queue_t target);

static pthread_once_t queue_once = PTHREAD_ONCE_INIT;
static void control_queue_fn(void)
{
	control_queue = dispatch_queue_create_with_target("com.apple.xpc.activity.control", NULL, aq);
	dispatch_suspend(control_queue);
}
static void control_once_fn(void)
{
	pthread_once(&queue_once, control_queue_fn);
	if (control_connection) return;	// the channel of the managed case is there
	xpc_connection_t c = xpc_connection_create_mach_service("com.apple.xpc.activity.control", control_queue, 0);
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) { (void)e; });
	control_connection = c;
	xpc_connection_activate(c);
	dispatch_resume(control_queue);
}
static void create_control_channel(void) { init(); pthread_once(&control_once, control_once_fn); }

static void setup_control_channel(xpc_object_t event)
{
	if (!managed) xpc_api_misuse("assertion failure: \"!_xpc_activity_is_unmanaged()\" -> 0");
	if (control_queue && control_connection) {
		xpc_connection_cancel(control_connection);
		xpc_release(control_connection);
		dispatch_suspend(control_queue);
	}
	pthread_once(&queue_once, control_queue_fn);	// Apple's queue exists by then (its stream handler ran after the first use); a managed process that never used the channel has none yet
	xpc_object_t ep = xpc_dictionary_get_value(event, "_ReplyEndpoint");
	xpc_connection_t c = ep ? xpc_connection_create_from_endpoint(ep) : NULL;
	if (!c) { control_connection = NULL; return; }
	xpc_connection_set_target_queue(c, control_queue);
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) { (void)e; });
	xpc_connection_activate(c);
	control_connection = c;
	dispatch_resume(control_queue);
}

// the reply of the scheduler: {Result: int64}; an error object answers 5 (EIO)
static void control_send(xpc_object_t msg, void (^done)(xpc_object_t reply))
{
	dispatch_async(control_queue, ^{
		xpc_connection_send_message_with_reply(control_connection, msg, aq, ^(xpc_object_t r) { done(r); });
		xpc_release(msg);
	});
}
static int result_of(xpc_object_t r) { int64_t v = pear_dictionary_get_int64(r, "Result"); return r->isa == XT(dictionary) ? (int)v : 5; }

XPC_EXPORT void xpc_activity_run(const char *identifier, void (^handler)(int result))
{
	create_control_channel();
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(m, "Command", "Run");
	xpc_dictionary_set_string(m, "Identifier", identifier);
	handler = Block_copy(handler);
	control_send(m, ^(xpc_object_t r) { handler(result_of(r)); });
}
XPC_EXPORT void xpc_activity_list(const char *identifier, void (^handler)(xpc_object_t list))
{
	create_control_channel();
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(m, "Command", "List");
	if (identifier) xpc_dictionary_set_string(m, "Identifier", identifier);
	handler = Block_copy(handler);
	control_send(m, ^(xpc_object_t r) { handler(xpc_dictionary_get_value(r, "List")); });
}
XPC_EXPORT void xpc_activity_debug(const char *identifier, uint64_t flags, void (^handler)(int result))
{
	create_control_channel();
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(m, "Command", "Debug");
	xpc_dictionary_set_string(m, "Identifier", identifier);
	xpc_dictionary_set_uint64(m, "Flags", flags);
	handler = Block_copy(handler);
	control_send(m, ^(xpc_object_t r) { handler(result_of(r)); });
}
XPC_EXPORT void xpc_activity_set_network_threshold(void) {}
