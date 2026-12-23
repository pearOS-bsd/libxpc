// SPDX-License-Identifier: BSD-2-Clause
// Peer requirements checked against a peer (xpc/peer_requirement.h, xpc_connection_set_peer_*requirement): run with Apple's libxpc and with ours, the
// output must be identical (test/run-mac.sh).  The peer is this process (a listener and a client of an endpoint); it carries the entitlement
// com.apple.security.get-task-allow = true and a code signature.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern xpc_endpoint_t xpc_endpoint_create(xpc_connection_t);
extern int xpc_connection_set_peer_entitlement_exists_requirement(xpc_connection_t, const char *);
extern int xpc_connection_set_peer_entitlement_matches_value_requirement(xpc_connection_t, const char *, xpc_object_t);
extern int xpc_connection_set_peer_team_identity_requirement(xpc_connection_t, const char *);
extern int xpc_connection_set_peer_platform_identity_requirement(xpc_connection_t, const char *);
extern int xpc_connection_set_peer_lightweight_code_requirement(xpc_connection_t, xpc_object_t);
extern int xpc_connection_set_peer_code_signing_requirement(xpc_connection_t, const char *);
extern void xpc_connection_set_peer_requirement(xpc_connection_t, xpc_peer_requirement_t);
extern void xpc_dictionary_send_reply(xpc_object_t);
#define WAIT(s) (dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) == 0)

static void err(const char *what, xpc_rich_error_t e)
{
	if (!e) { printf("%s: no error\n", what); return; }
	char *d = xpc_rich_error_copy_description(e);
	printf("%s: %s\n", what, d);
	free(d);
}
static const char *event_name(xpc_object_t e)
{
	if (e == XPC_ERROR_CONNECTION_INVALID) return "invalid";
	if (e == XPC_ERROR_CONNECTION_INTERRUPTED) return "interrupted";
	if (e == XPC_ERROR_TERMINATION_IMMINENT) return "termination imminent";
	if (xpc_get_type(e) == XPC_TYPE_ERROR) return xpc_dictionary_get_string(e, XPC_ERROR_KEY_DESCRIPTION);
	return xpc_type_get_name(xpc_get_type(e));
}

// a listener that requires req on its peers (via setter), a client that sends one message; says what each side sees
static void scenario(const char *name, bool on_client, int (^setter)(xpc_connection_t))
{
	printf("== %s%s\n", name, on_client ? " (set by the client)" : "");
	dispatch_queue_t q = dispatch_queue_create("peer.q", NULL);
	xpc_connection_t l = xpc_connection_create(NULL, q);
	dispatch_semaphore_t server_done = dispatch_semaphore_create(0), client_done = dispatch_semaphore_create(0);
	__block int server_events = 0;
	xpc_connection_set_event_handler(l, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_target_queue(peer, q);
		xpc_connection_set_event_handler(peer, ^(xpc_object_t ev) {
			if (xpc_get_type(ev) == XPC_TYPE_DICTIONARY) {
				printf("server got message\n");
				xpc_object_t r = xpc_dictionary_create_reply(ev);
				if (r) {
					xpc_dictionary_set_string(r, "ok", "yes");
					xpc_connection_send_message(peer, r);
					xpc_release(r);
				}
			} else {
				server_events |= ev == XPC_ERROR_CONNECTION_INVALID ? 1 : 2;
				if (ev == XPC_ERROR_CONNECTION_INVALID) dispatch_semaphore_signal(server_done);
			}
		});
		xpc_connection_activate(peer);
		if (on_client) {	// a message that nobody asked for
			xpc_object_t push = xpc_dictionary_create_empty();
			xpc_connection_send_message(peer, push);
			xpc_release(push);
		}
	});
	if (!on_client) printf("setter returned %d\n", setter(l));
	xpc_connection_activate(l);
	xpc_endpoint_t ep = xpc_endpoint_create(l);
	xpc_connection_t c = xpc_connection_create_from_endpoint(ep);
	xpc_connection_set_target_queue(c, q);
	__block int client_events = 0;	// (the order of the events and of a reply that fails with them is not what is measured here)
	xpc_connection_set_event_handler(c, ^(xpc_object_t ev) { client_events |= ev == XPC_ERROR_CONNECTION_INTERRUPTED ? 1 : ev == XPC_ERROR_CONNECTION_INVALID ? 2 : xpc_get_type(ev) == XPC_TYPE_DICTIONARY ? 8 : 16; });
	if (on_client) printf("setter returned %d\n", setter(c));
	xpc_connection_activate(c);
	xpc_object_t m = xpc_dictionary_create_empty();
	if (on_client) {	// the connection exists once something is sent: the push of the server needs a message first
		xpc_object_t first = xpc_dictionary_create_empty();
		xpc_connection_send_message(c, first);
		usleep(300000);
	}
	xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, m);
	printf("client reply: %s\n", event_name(r));
	usleep(300000);
	printf("client events: %s%s%s%s\n", client_events & 1 ? "interrupted " : "", client_events & 2 ? "invalid " : "", client_events & 8 ? "message " : "", client_events & 16 ? "other(forbidden) " : "");
	xpc_connection_cancel(c);
	printf("server saw the end: %d\n", WAIT(server_done));
	printf("server events: %s%s\n", server_events & 1 ? "invalid " : "", server_events & 2 ? "other " : "");
	xpc_connection_cancel(l);
	dispatch_sync(q, ^{});
	(void)client_done;
}

static void match(const char *name, xpc_peer_requirement_t r)
{
	// the message that a connection received carries the token of the sender: a listener that matches the first message against r
	dispatch_queue_t q = dispatch_queue_create("match.q", NULL);
	xpc_connection_t l = xpc_connection_create(NULL, q);
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	xpc_connection_set_event_handler(l, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_target_queue(peer, q);
		xpc_connection_set_event_handler(peer, ^(xpc_object_t ev) {
			if (xpc_get_type(ev) != XPC_TYPE_DICTIONARY) return;
			xpc_rich_error_t e = NULL;
			bool ok = xpc_peer_requirement_match_received_message(r, ev, &e);
			printf("match %s: %d\n", name, ok);
			err("  error", e);
			dispatch_semaphore_signal(done);
		});
		xpc_connection_activate(peer);
	});
	xpc_connection_activate(l);
	xpc_connection_t c = xpc_connection_create_from_endpoint(xpc_endpoint_create(l));
	xpc_connection_set_target_queue(c, q);
	xpc_connection_set_event_handler(c, ^(xpc_object_t ev) { (void)ev; });
	xpc_connection_activate(c);
	xpc_connection_send_message(c, xpc_dictionary_create_empty());
	printf("  message arrived: %d\n", WAIT(done));
	xpc_connection_cancel(c);
	xpc_connection_cancel(l);
	dispatch_sync(q, ^{});
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	xpc_rich_error_t e = NULL;
	xpc_object_t yes = xpc_bool_create(true), no = xpc_bool_create(false), str = xpc_string_create("x"), n7 = xpc_int64_create(7);
	xpc_peer_requirement_t r;
	r = xpc_peer_requirement_create_entitlement_exists("com.apple.security.get-task-allow", NULL); match("exists get-task-allow", r);
	r = xpc_peer_requirement_create_entitlement_exists("com.apple.test.other", NULL); match("exists other", r);
	r = xpc_peer_requirement_create_entitlement_matches_value("com.apple.security.get-task-allow", yes, NULL); match("get-task-allow == true", r);
	r = xpc_peer_requirement_create_entitlement_matches_value("com.apple.security.get-task-allow", no, NULL); match("get-task-allow == false", r);
	r = xpc_peer_requirement_create_entitlement_matches_value("com.apple.security.get-task-allow", str, NULL); match("get-task-allow == string", r);
	r = xpc_peer_requirement_create_entitlement_matches_value("com.apple.security.get-task-allow", n7, NULL); match("get-task-allow == 7", r);
	r = xpc_peer_requirement_create_team_identity(NULL, NULL); match("team identity", r);
	r = xpc_peer_requirement_create_platform_identity(NULL, NULL); match("platform identity", r);
	xpc_object_t d = xpc_dictionary_create_empty();
	xpc_dictionary_set_bool(d, "is-init-proc", false);
	r = xpc_peer_requirement_create_lwcr(d, NULL); match("lwcr is-init-proc false", r);
	d = xpc_dictionary_create_empty();
	xpc_dictionary_set_string(d, "signing-identifier", "peer_test");
	r = xpc_peer_requirement_create_lwcr(d, NULL); match("lwcr signing-identifier peer_test", r);
	d = xpc_dictionary_create_empty();
	xpc_dictionary_set_string(d, "signing-identifier", "other");
	r = xpc_peer_requirement_create_lwcr(d, NULL); match("lwcr signing-identifier other", r);
	r = xpc_peer_requirement_create_team_identity("peer_test", NULL); match("team identity peer_test", r);
	r = xpc_peer_requirement_create_platform_identity("peer_test", NULL); match("platform identity peer_test", r);
	scenario("exists get-task-allow", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_entitlement_exists_requirement(c, "com.apple.security.get-task-allow"); });
	scenario("exists other", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_entitlement_exists_requirement(c, "com.apple.test.other"); });
	scenario("matches true", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_entitlement_matches_value_requirement(c, "com.apple.security.get-task-allow", yes); });
	scenario("matches false", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_entitlement_matches_value_requirement(c, "com.apple.security.get-task-allow", no); });
	scenario("team identity", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_team_identity_requirement(c, NULL); });
	scenario("platform identity", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_platform_identity_requirement(c, NULL); });
	scenario("lwcr", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_lightweight_code_requirement(c, d); });
	scenario("code signing anchor apple", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_code_signing_requirement(c, "anchor apple"); });
	scenario("code signing anchor apple generic", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_code_signing_requirement(c, "anchor apple generic"); });
	scenario("code signing garbage", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_code_signing_requirement(c, "this is (not a requirement"); });
	scenario("code signing identifier", false, ^int(xpc_connection_t c) { return xpc_connection_set_peer_code_signing_requirement(c, "identifier \"peer_test\""); });
	// the same requirements set by the client on its connection to this process
	scenario("exists get-task-allow", true, ^int(xpc_connection_t c) { return xpc_connection_set_peer_entitlement_exists_requirement(c, "com.apple.security.get-task-allow"); });
	scenario("exists other", true, ^int(xpc_connection_t c) { return xpc_connection_set_peer_entitlement_exists_requirement(c, "com.apple.test.other"); });
	scenario("code signing anchor apple", true, ^int(xpc_connection_t c) { return xpc_connection_set_peer_code_signing_requirement(c, "anchor apple"); });
	return 0;
}
