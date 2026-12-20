// SPDX-License-Identifier: BSD-2-Clause
// Event streams.  As Apple's xpc_set_event_stream_handler (decompiled, macOS 26.7.2): a listener connection named after the stream is made
// (flag listener) with the event channel mark set; every peer connection it gets (launchd's) is given the queue of the caller and an event handler
// that passes each dictionary to the caller's block; an error on the listener is logged.  The listeners are kept in an array for the life of the process.
// Not known: what the event channel mark changes in the check-in with launchd (stored only, see xpc_connection_set_event_channel).
#include "internal.h"
#include <syslog.h>

typedef void (^xpc_handler_t)(xpc_object_t);
extern xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t q, uint64_t flags);
extern void xpc_connection_set_event_handler(xpc_connection_t c, xpc_handler_t h);
extern void xpc_connection_set_target_queue(xpc_connection_t c, dispatch_queue_t q);
extern void xpc_connection_set_event_channel(xpc_connection_t c, uint64_t channel);
extern void xpc_connection_resume(xpc_connection_t c);
extern void xpc_array_append_value(xpc_object_t a, xpc_object_t v);

static pthread_mutex_t listeners_lock = PTHREAD_MUTEX_INITIALIZER;
static xpc_object_t listeners;

XPC_EXPORT void xpc_set_event_stream_handler(const char *stream, dispatch_queue_t queue, xpc_handler_t handler)
{
	if (!queue) queue = dispatch_get_global_queue(0, 0);
	dispatch_retain(queue);
	xpc_handler_t user = Block_copy(handler);
	xpc_connection_t listener = xpc_connection_create_mach_service(stream, NULL, 1 /* XPC_CONNECTION_MACH_SERVICE_LISTENER */);
	xpc_connection_set_event_channel(listener, 0);
	xpc_connection_set_event_handler(listener, ^(xpc_object_t event) {
		if (xpc_get_type(event) == XT(connection)) {
			xpc_connection_set_target_queue(event, queue);
			xpc_connection_set_event_handler(event, ^(xpc_object_t e) {
				if (xpc_get_type(e) == XT(dictionary)) user(e);
			});
			xpc_connection_resume(event);
			return;
		}
		if (event != (xpc_object_t)&_xpc_error_connection_invalid) {
			char *d = xpc_copy_description(event);
			syslog(LOG_WARNING, "Event stream listener got an error: %s", d);
			free(d);
		}
	});
	xpc_connection_resume(listener);
	pthread_mutex_lock(&listeners_lock);
	if (!listeners) listeners = xpc_array_create(NULL, 0);
	xpc_array_append_value(listeners, listener);
	pthread_mutex_unlock(&listeners_lock);
}
