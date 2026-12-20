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
	extern void xpc_set_event(const char *, const char *, xpc_object_t);
	extern xpc_object_t xpc_copy_event(const char *, const char *);
	xpc_object_t desc = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(desc, "Notification", "org.pearos.xpcevent.never");
	xpc_set_event("com.apple.notifyd.matching", "org.pearos.event2", desc);
	xpc_object_t got = xpc_copy_event("com.apple.notifyd.matching", "org.pearos.event2");
	printf("copied event: %s, Notification = %s\n", got ? "yes" : "no", got ? xpc_dictionary_get_string(got, "Notification") : "-");
	xpc_set_event("com.apple.notifyd.matching", "org.pearos.event2", NULL);
	printf("after remove: %s\n", xpc_copy_event("com.apple.notifyd.matching", "org.pearos.event2") ? "still there" : "gone");
	xpc_set_event_stream_handler("com.apple.notifyd.matching", dispatch_get_main_queue(), ^(xpc_object_t e) {
		printf("event: %s\n", xpc_dictionary_get_string(e, "XPCEventName"));
		printf("count %zu\n", xpc_dictionary_get_count(e));
		exit(0);
	});
	printf("handler set\n");
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ printf("timeout\n"); exit(1); });
	dispatch_main();
}
