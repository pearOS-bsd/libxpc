// SPDX-License-Identifier: BSD-2-Clause
// A launchd job with LaunchEvents (test/events.sh) receives one event of the notifyd stream and prints it.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
extern void xpc_set_event_stream_handler(const char *, dispatch_queue_t, void (^)(xpc_object_t));
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	xpc_set_event_stream_handler("com.apple.notifyd.matching", dispatch_get_main_queue(), ^(xpc_object_t e) {
		printf("event: %s\n", xpc_dictionary_get_string(e, "XPCEventName"));
		printf("count %zu\n", xpc_dictionary_get_count(e));
		exit(0);
	});
	printf("handler set\n");
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ printf("timeout\n"); exit(1); });
	dispatch_main();
}
