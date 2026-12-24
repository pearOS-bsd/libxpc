// SPDX-License-Identifier: BSD-2-Clause
// Sessions, rich errors and peer requirements (xpc/session.h, xpc/peer_requirement.h): run with Apple's libxpc and with ours, the output must be identical.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <Availability.h>
#define PEER_REQUIREMENTS (__MAC_OS_X_VERSION_MAX_ALLOWED >= 260000)	// xpc/peer_requirement.h is new in macOS 26 (the SDK of 15 has no type, no function)

// a description with the addresses cut out ("0x7f...": run to run they differ)
static void show(const char *what, const char *d)
{
	char buf[2048];
	size_t n = 0;
	if (!d) { printf("%s: (null)\n", what); return; }
	for (const char *p = d; *p && n < sizeof buf - 8; p++) {
		if (p[0] == '0' && p[1] == 'x' && isxdigit((unsigned char)p[2])) {
			p += 2;
			while (isxdigit((unsigned char)*p)) p++;
			p--;
			n += snprintf(buf + n, 8, "0xADDR");
		} else if (p[0] == '.' && !strncmp(p, ".peer[", 6)) {	// the pid of the peer in the name of its connection
			n += snprintf(buf + n, 16, ".peer[PID]");
			p += 5;
			while (*p != ']') p++;
		} else buf[n++] = *p;
	}
	buf[n] = 0;
	printf("%s: %s\n", what, buf);
}
static void err(const char *what, xpc_rich_error_t e)
{
	if (!e) { printf("%s: no error\n", what); return; }
	char *d = xpc_rich_error_copy_description(e);
	printf("%s: error can_retry=%d type=%s\n", what, xpc_rich_error_can_retry(e), xpc_type_get_name(xpc_get_type(e)));
	show("  description", d);
	free(d);
	d = xpc_copy_description(e);
	show("  xpc_copy_description", d);
	free(d);
}
#if PEER_REQUIREMENTS
static void req(const char *what, xpc_peer_requirement_t r, xpc_rich_error_t e)
{
	printf("%s: %s\n", what, r ? "created" : "NULL");
	if (r) {
		printf("  type=%s\n", xpc_type_get_name(xpc_get_type(r)));
		xpc_release(r);
	}
	if (e) err("  error", e);
}
#endif

extern xpc_listener_t xpc_listener_create_anonymous(dispatch_queue_t, uint64_t, void (^)(xpc_session_t));
extern xpc_endpoint_t xpc_listener_create_endpoint(xpc_listener_t);
extern void xpc_dictionary_send_reply(xpc_object_t);
extern xpc_session_t xpc_session_create_xpc_endpoint(xpc_endpoint_t, dispatch_queue_t, xpc_session_create_flags_t, xpc_rich_error_t *);
#define WAIT(s) (dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0)

// the names that Swift's XPCSession and XPCListener use: a listener that answers, a session that asks, the end of both
static void loopback(void)
{
	__block xpc_session_t peer = NULL;
	dispatch_semaphore_t got_peer = dispatch_semaphore_create(0), peer_gone = dispatch_semaphore_create(0);
	dispatch_queue_t q = dispatch_queue_create("test.q", NULL);
	xpc_listener_t l = xpc_listener_create_anonymous(q, 1, ^(xpc_session_t p) {
		peer = p;
		xpc_retain(p);
		xpc_session_set_incoming_message_handler(p, ^(xpc_object_t m) {
			xpc_object_t reply = xpc_dictionary_create_reply(m);
			if (reply) {
				xpc_dictionary_set_string(reply, "echo", xpc_dictionary_get_string(m, "text"));
				xpc_dictionary_send_reply(reply);
			}
		});
		xpc_session_set_cancel_handler(p, ^(xpc_rich_error_t e) {
			char *d = xpc_rich_error_copy_description(e);
			show("peer cancel handler", d);
			free(d);
			dispatch_semaphore_signal(peer_gone);
		});
		dispatch_semaphore_signal(got_peer);
	});
	printf("listener: %s\n", l ? "created" : "NULL");
	char *d = xpc_listener_copy_description(l);
	show("listener description", d);
	free(d);
	xpc_rich_error_t e = NULL;
	printf("listener activate: %d\n", xpc_listener_activate(l, &e));
	d = xpc_listener_copy_description(l);
	show("listener description", d);
	free(d);
	xpc_endpoint_t ep = xpc_listener_create_endpoint(l);
	printf("endpoint: %s\n", ep ? "created" : "NULL");
	xpc_session_t s = xpc_session_create_xpc_endpoint(ep, q, XPC_SESSION_CREATE_INACTIVE, &e);
	printf("session from endpoint: %s\n", s ? "created" : "NULL");
	d = xpc_session_copy_description(s);
	show("session description", d);
	free(d);
	dispatch_semaphore_t client_gone = dispatch_semaphore_create(0);
	xpc_session_set_cancel_handler(s, ^(xpc_rich_error_t err) {
		char *dd = xpc_rich_error_copy_description(err);
		show("client cancel handler", dd);
		free(dd);
		dispatch_semaphore_signal(client_gone);
	});
	e = NULL;
	printf("session activate: %d\n", xpc_session_activate(s, &e));
	d = xpc_session_copy_description(s);
	show("session description", d);
	free(d);
	xpc_object_t m = xpc_dictionary_create_empty();
	xpc_dictionary_set_string(m, "text", "hello");
	e = NULL;
	xpc_object_t r = xpc_session_send_message_with_reply_sync(s, m, &e);
	printf("reply sync: %s %s\n", r ? xpc_type_get_name(xpc_get_type(r)) : "NULL", r ? xpc_dictionary_get_string(r, "echo") : "");
	err("  err", e);
	printf("peer arrived: %d\n", WAIT(got_peer));
	d = xpc_session_copy_description(peer);
	show("peer description", d);
	free(d);
	dispatch_semaphore_t replied = dispatch_semaphore_create(0);
	xpc_session_send_message_with_reply_async(s, m, ^(xpc_object_t rep, xpc_rich_error_t ee) {
		printf("reply async: %s %s\n", rep ? xpc_type_get_name(xpc_get_type(rep)) : "NULL", rep ? xpc_dictionary_get_string(rep, "echo") : "");
		err("  err", ee);
		dispatch_semaphore_signal(replied);
	});
	printf("async reply came: %d\n", WAIT(replied));
	xpc_rich_error_t se = xpc_session_send_message(s, m);
	err("send_message", se);
	xpc_session_cancel(s);
	d = xpc_session_copy_description(s);
	show("session description after cancel", d);
	free(d);
	printf("client cancel handler ran: %d\n", WAIT(client_gone));
	printf("peer cancel handler ran: %d\n", WAIT(peer_gone));
	d = xpc_session_copy_description(peer);
	show("peer description after", d);
	free(d);
	e = NULL;
	se = xpc_session_send_message(s, m);
	err("send_message on canceled", se);
	xpc_listener_cancel(l);
	d = xpc_listener_copy_description(l);
	show("listener description after cancel", d);
	free(d);
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
#if PEER_REQUIREMENTS
	xpc_rich_error_t e = NULL;
	xpc_peer_requirement_t r;
	r = xpc_peer_requirement_create_entitlement_exists("com.apple.test.exists", &e); req("exists", r, e); e = NULL;
	xpc_object_t v = xpc_string_create("value");
	r = xpc_peer_requirement_create_entitlement_matches_value("com.apple.test.string", v, &e); req("matches string", r, e); e = NULL;
	xpc_release(v);
	v = xpc_bool_create(true);
	r = xpc_peer_requirement_create_entitlement_matches_value("com.apple.test.bool", v, NULL); req("matches bool", r, NULL);
	v = xpc_int64_create(7);
	r = xpc_peer_requirement_create_entitlement_matches_value("com.apple.test.int", v, NULL); req("matches int64 (the type is checked later)", r, NULL);
	r = xpc_peer_requirement_create_team_identity("com.apple.test", &e); req("team", r, e); e = NULL;
	r = xpc_peer_requirement_create_team_identity(NULL, &e); req("team null", r, e); e = NULL;
	r = xpc_peer_requirement_create_platform_identity("com.apple.test", &e); req("platform", r, e); e = NULL;
	xpc_object_t q = xpc_dictionary_create_empty();
	r = xpc_peer_requirement_create_lwcr(q, &e); req("lwcr empty dictionary", r, e); e = NULL;
	xpc_release(q);
#endif
	loopback();
	return 0;
}
