// SPDX-License-Identifier: BSD-2-Clause
// The request that a dictionary received by a connection carries: it holds a transaction until it goes, the reply that is made from it takes the transaction
// over (the request has none afterwards, a second reply is refused), the answer that comes back has none.  A listener and a client in one process.
// Apple's and ours print the same.
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <xpc/xpc.h>
extern unsigned char _xpc_dictionary_get_transaction(xpc_object_t);
int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	dispatch_queue_t q = dispatch_queue_create("q", NULL);
	xpc_connection_t l = xpc_connection_create(NULL, q);
	dispatch_semaphore_t sem = dispatch_semaphore_create(0);
	xpc_connection_set_event_handler(l, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
			printf("received: transaction %d\n", _xpc_dictionary_get_transaction(m) & 0xff);
			xpc_object_t r = xpc_dictionary_create_reply(m);
			printf("after create_reply, request: transaction %d\n", _xpc_dictionary_get_transaction(m) & 0xff);
			printf("second create_reply: %d\n", xpc_dictionary_create_reply(m) != NULL);
			printf("reply: transaction %d\n", _xpc_dictionary_get_transaction(r) & 0xff);
			xpc_connection_send_message(xpc_dictionary_get_remote_connection(m), r);
			dispatch_semaphore_signal(sem);
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(l);
	xpc_connection_t c = xpc_connection_create_from_endpoint(xpc_endpoint_create(l));
	xpc_connection_set_event_handler(c, ^(xpc_object_t m) {});
	xpc_connection_resume(c);
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(m, "k", "v");
	printf("made here: transaction %d\n", _xpc_dictionary_get_transaction(m) & 0xff);
	xpc_object_t rep = xpc_connection_send_message_with_reply_sync(c, m);
	printf("answer: transaction %d\n", _xpc_dictionary_get_transaction(rep) & 0xff);
	dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
	return 0;
}
