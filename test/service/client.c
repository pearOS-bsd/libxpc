// SPDX-License-Identifier: BSD-2-Clause
#include <xpc/xpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dispatch/dispatch.h>
extern int xpc_add_bundle(const char *, uint64_t);
int main(int argc, char **argv)
{
	if (argc > 1) xpc_add_bundle(argv[1], 0); int e = 0;
	printf("xpc_add_bundle: %d\n", e);
	xpc_connection_t c = xpc_connection_create("org.pearos.dsvc", NULL);
	dispatch_semaphore_t gone = dispatch_semaphore_create(0);
	xpc_connection_set_event_handler(c, ^(xpc_object_t ev) { printf("event: %s\n", xpc_get_type(ev) == XPC_TYPE_ERROR ? xpc_dictionary_get_string(ev, XPC_ERROR_KEY_DESCRIPTION) : "msg"); fflush(stdout); if (ev == XPC_ERROR_CONNECTION_INTERRUPTED) dispatch_semaphore_signal(gone); });
	xpc_connection_activate(c);
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(m, "op", "echo"); xpc_dictionary_set_string(m, "s", "hello");
	xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, m);
	if (xpc_get_type(r) == XPC_TYPE_DICTIONARY) {
		printf("r=%s name=%s\n", xpc_dictionary_get_string(r, "r"), xpc_dictionary_get_string(r, "XPC_SERVICE_NAME"));
	} else printf("reply error: %s\n", xpc_dictionary_get_string(r, XPC_ERROR_KEY_DESCRIPTION));
	xpc_dictionary_set_string(m, "op", "exit");
	r = xpc_connection_send_message_with_reply_sync(c, m);
	printf("exit: %s\n", xpc_get_type(r) == XPC_TYPE_DICTIONARY ? xpc_dictionary_get_string(r, "r") : xpc_dictionary_get_string(r, XPC_ERROR_KEY_DESCRIPTION));
	printf("interrupted seen: %s\n", dispatch_semaphore_wait(gone, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)) ? "no" : "yes"); fflush(stdout);
	// after exit the service is started again on demand
	r = xpc_connection_send_message_with_reply_sync(c, m = ({ xpc_object_t x = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(x, "op", "echo"); xpc_dictionary_set_string(x, "s", "again"); x; }));
	printf("again: %s\n", xpc_get_type(r) == XPC_TYPE_DICTIONARY ? xpc_dictionary_get_string(r, "r") : xpc_dictionary_get_string(r, XPC_ERROR_KEY_DESCRIPTION));
	return 0;
}
