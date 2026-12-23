// SPDX-License-Identifier: BSD-2-Clause
// XPC service built with xpc_main: answers {op: "echo", s: string} with {r: string, pid-different: true, name: XPC_SERVICE_NAME}
#include <xpc/xpc.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <unistd.h>
#include <dispatch/dispatch.h>
static void peer(xpc_connection_t c)
{
	xpc_connection_set_event_handler(c, ^(xpc_object_t m) {
		if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
		xpc_object_t r = xpc_dictionary_create_reply(m);
		const char *op = xpc_dictionary_get_string(m, "op");
		fprintf(stderr, "op %s %ld\n", op ? op : "?", (long)time(NULL)); setvbuf(stderr, NULL, _IOLBF, 0);
		if (op && !strcmp(op, "echo")) {
			xpc_dictionary_set_string(r, "r", xpc_dictionary_get_string(m, "s"));
			const char *n = getenv("XPC_SERVICE_NAME");
			xpc_dictionary_set_string(r, "XPC_SERVICE_NAME", n ? n : "(none)");
			xpc_dictionary_set_bool(r, "sameparent", getppid() == 1);
		} else if (op && !strcmp(op, "exit")) {
			xpc_dictionary_set_string(r, "r", "bye");
			xpc_connection_send_message(xpc_dictionary_get_remote_connection(m), r);
			dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300*NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ fprintf(stderr, "exit now %ld\n", (long)time(NULL)); exit(0); });
			return;
		}
		xpc_connection_send_message(xpc_dictionary_get_remote_connection(m), r);
	});
	xpc_connection_activate(c);
}
int main(void) { if (getenv("DSVC_ERR")) freopen(getenv("DSVC_ERR"), "a", stderr); xpc_main(peer); return 0; }
