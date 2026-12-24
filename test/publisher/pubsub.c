// SPDX-License-Identifier: BSD-2-Clause
// An event stream with a publisher (xpc_event_publisher_*) and a subscriber (a launchd job with LaunchEvents, xpc_set_event_stream_handler).
//   pubsub pub OUT   : publishes the stream org.pearos.dpub: it logs the subscriptions that launchd tells it of, fires an event for each and ends
//   pubsub sub OUT   : the subscriber (started by launchd when an event is fired): it logs every event it gets
// Both write lines to OUT; test/publisher/run.sh runs the four pairs of Apple's and our library and compares the lines.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
typedef xpc_object_t xb;
extern xb xpc_event_publisher_create(const char *, dispatch_queue_t);
extern void xpc_event_publisher_set_handler(xb, void (^)(int, uint64_t, xb));
extern void xpc_event_publisher_set_error_handler(xb, void (^)(int, uint64_t, xb));
extern void xpc_event_publisher_set_initial_load_completed_handler_4remoted(xb, void (^)(void));
extern void xpc_event_publisher_activate(xb);
extern int xpc_event_publisher_fire(xb, uint64_t, xb);
extern int xpc_event_publisher_fire_with_reply_sync(xb, uint64_t, xb);
extern int xpc_event_publisher_get_subscriber_asid(xb, uint64_t);
extern void xpc_set_event_stream_handler(const char *, dispatch_queue_t, void (^)(xb));
#define STREAM "org.pearos.dpub"
static FILE *out;
static void say(const char *fmt, const char *a, const char *b) { fprintf(out, fmt, a, b); fputc('\n', out); fflush(out); }
int main(int argc, char **argv)
{
	if (argc < 3) return 0;		// "pubsub probe": can this signed program run at all (run.sh)
	out = fopen(argv[2], "a");
	if (!strcmp(argv[1], "sub")) {
		xpc_set_event_stream_handler(STREAM, dispatch_get_main_queue(), ^(xb e) {
			const char *name = xpc_dictionary_get_string(e, XPC_EVENT_KEY_NAME ? XPC_EVENT_KEY_NAME : "XPCEventName");
			fprintf(out, "subscriber got %s n=%lld\n", name ? name : "?", (long long)xpc_dictionary_get_int64(e, "n")); fflush(out);
			if (xpc_dictionary_get_int64(e, "n") == 2) exit(0);
		});
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ exit(1); });
		dispatch_main();
	}
	dispatch_queue_t q = dispatch_queue_create("pub", NULL);
	xb pub = xpc_event_publisher_create(STREAM, q);
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	xpc_event_publisher_set_handler(pub, ^(int action, uint64_t token, xb desc) {
		if (action == 0) {
			const char *k = desc ? xpc_dictionary_get_string(desc, "k") : NULL;
			fprintf(out, "publisher: new subscription, descriptor k=%s, asid %s\n", k ? k : "(none)", xpc_event_publisher_get_subscriber_asid(pub, token) >= 0 ? "ok" : "none"); fflush(out);
			for (int n = 1; n <= 2; n++) {
				xb ev = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_int64(ev, "n", n);
				int e = xpc_event_publisher_fire(pub, token, ev);
				fprintf(out, "publisher: fire %d -> %d\n", n, e); fflush(out);
				sleep(1);
			}
			dispatch_semaphore_signal(done);
		} else { fprintf(out, "publisher: action %d\n", action); fflush(out); }
	});
	xpc_event_publisher_set_initial_load_completed_handler_4remoted(pub, ^{ fprintf(out, "publisher: initial load completed\n"); fflush(out); });
	xpc_event_publisher_set_error_handler(pub, ^(int e, uint64_t t, xb d) { fprintf(out, "publisher: error %d\n", e); fflush(out); });
	xpc_event_publisher_activate(pub);
	if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC))) { fprintf(out, "publisher: no subscription in 20 s\n"); return 1; }
	sleep(2);
	return 0;
}
