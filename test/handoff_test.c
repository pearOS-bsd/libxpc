// xpc_dictionary_handoff_reply: the handler runs on the queue; the reply that the handler makes reaches the sender; a message without reply port goes to dispatch_async.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <unistd.h>
extern _Bool xpc_dictionary_expects_reply(xpc_object_t);
extern void xpc_dictionary_handoff_reply(xpc_object_t, dispatch_queue_t, dispatch_block_t);
extern void xpc_dictionary_send_reply(xpc_object_t);

extern void xpc_dictionary_handoff_reply_f(xpc_object_t, dispatch_queue_t, void *, dispatch_function_t);
static void handoff_f(void *ctx)
{
	xpc_object_t m = ctx, r = xpc_dictionary_create_reply(m);
	printf("_f handler ran\n"); fflush(stdout);
	xpc_dictionary_send_reply(r);
	xpc_release(m);
}

int main(void)
{
	dispatch_queue_t q = dispatch_queue_create("handoff.q", NULL);
	xpc_connection_t listener = xpc_connection_create(NULL, q);
	xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
			int wants = xpc_dictionary_expects_reply(m);
			xpc_retain(m);	// the handler runs after this callout, when the dictionary would be gone
			xpc_dictionary_handoff_reply(m, q, ^{
				xpc_object_t r = xpc_dictionary_create_reply(m);
				if (r) { xpc_dictionary_set_int64(r, "wants", wants); xpc_dictionary_send_reply(r); }
				printf("handler ran, request expected a reply: %d\n", wants);
				fflush(stdout);
				xpc_release(m);
			});
			printf("callout returns, request expected a reply: %d\n", wants);
			fflush(stdout);
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(listener);
	xpc_connection_t c = xpc_connection_create_from_endpoint(xpc_endpoint_create(listener));
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) {});
	xpc_connection_resume(c);
	xpc_connection_send_message(c, xpc_dictionary_create(NULL, NULL, 0));	// no reply expected
	sleep(1);
	// a request that waits for a reply goes to dispatch_mach_handoff_reply (Apple's library, and ours since its receive path is a dispatch_mach channel):
	// the handler runs after the callout that delivered the request, then the reply reaches the sender
	for (int i = 0; i < 3; i++) {
		xpc_object_t reply = xpc_connection_send_message_with_reply_sync(c, xpc_dictionary_create(NULL, NULL, 0));
		printf("client %d: reply %s, wants %lld\n", i, xpc_get_type(reply) == XPC_TYPE_DICTIONARY ? "dictionary" : "other",
		    xpc_get_type(reply) == XPC_TYPE_DICTIONARY ? (long long)xpc_dictionary_get_int64(reply, "wants") : -1LL);
		fflush(stdout);
	}
	// _f variant, on a queue of its own
	dispatch_queue_t q2 = dispatch_queue_create("handoff.q2", NULL);
	xpc_connection_t l2 = xpc_connection_create(NULL, q);
	xpc_connection_set_event_handler(l2, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
			xpc_retain(m);
			xpc_dictionary_handoff_reply_f(m, q2, m, handoff_f);
			printf("callout of the _f request returns\n"); fflush(stdout);
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(l2);
	xpc_connection_t c2 = xpc_connection_create_from_endpoint(xpc_endpoint_create(l2));
	xpc_connection_set_event_handler(c2, ^(xpc_object_t e) {});
	xpc_connection_resume(c2);
	xpc_object_t r2 = xpc_connection_send_message_with_reply_sync(c2, xpc_dictionary_create(NULL, NULL, 0));
	printf("client _f: reply %s\n", xpc_get_type(r2) == XPC_TYPE_DICTIONARY ? "dictionary" : "other"); fflush(stdout);
	return 0;
}
