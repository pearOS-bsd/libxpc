// xpc_dictionary_handoff_reply: the handler runs on the queue; the reply that the handler makes reaches the sender; a message without reply port goes to dispatch_async.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <unistd.h>
extern _Bool xpc_dictionary_expects_reply(xpc_object_t);
extern void xpc_dictionary_handoff_reply(xpc_object_t, dispatch_queue_t, dispatch_block_t);
extern void xpc_dictionary_send_reply(xpc_object_t);

int main(void)
{
	dispatch_queue_t q = dispatch_queue_create("handoff.q", NULL);
	xpc_connection_t listener = xpc_connection_create(NULL, q);
	xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
			int wants = xpc_dictionary_expects_reply(m);
			xpc_dictionary_handoff_reply(m, q, ^{
				xpc_object_t r = xpc_dictionary_create_reply(m);
				if (r) { xpc_dictionary_set_int64(r, "wants", wants); xpc_dictionary_send_reply(r); }
				printf("handler ran, request expected a reply: %d\n", wants);
				fflush(stdout);
			});
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(listener);
	xpc_connection_t c = xpc_connection_create_from_endpoint(xpc_endpoint_create(listener));
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) {});
	xpc_connection_resume(c);
	// (a request that waits for a reply goes to dispatch_mach_handoff_reply in Apple's library: not compared, see src/names.c)
	xpc_connection_send_message(c, xpc_dictionary_create(NULL, NULL, 0));	// no reply expected
	sleep(1);
	return 0;
}
