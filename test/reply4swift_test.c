// SPDX-License-Identifier: BSD-2-Clause
// xpc_dictionary_send_reply_4SWIFT: a reply made by xpc_dictionary_create_reply and a plain dictionary; Apple's and ours print the same.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <unistd.h>

extern void xpc_dictionary_send_reply_4SWIFT(xpc_object_t, xpc_object_t);
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	dispatch_queue_t q = dispatch_queue_create("r4s.q", NULL);
	xpc_connection_t listener = xpc_connection_create(NULL, q);
	xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
			const char *how = xpc_dictionary_get_string(m, "how");
			xpc_object_t r;
			if (how[0] == 'c') { r = xpc_dictionary_create_reply(m); xpc_dictionary_set_string(r, "answer", "from a reply"); }
			else { r = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(r, "answer", "from a plain dictionary"); xpc_dictionary_set_int64(r, "n", 7); }
			xpc_dictionary_send_reply_4SWIFT(m, r);
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(listener);
	xpc_connection_t c = xpc_connection_create_from_endpoint(xpc_endpoint_create(listener));
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) {});
	xpc_connection_resume(c);
	const char *hows[] = { "created reply", "plain" };
	for (int i = 0; i < 2; i++) {
		xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(m, "how", hows[i]);
		xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, m);
		printf("%s: %s answer '%s' n %lld count %zu\n", hows[i], xpc_type_get_name(xpc_get_type(r)), xpc_dictionary_get_string(r, "answer") ? xpc_dictionary_get_string(r, "answer") : "none", (long long)xpc_dictionary_get_int64(r, "n"), xpc_dictionary_get_count(r));
	}
	return 0;
}
