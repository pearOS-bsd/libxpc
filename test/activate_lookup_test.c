// xpc_connection_activate looks a named service up at once (Apple: _xpc_connection_activate_if_needed -> _xpc_connection_init -> _xpc_connection_bootstrap_look_up_slow):
// a service that is not there makes the connection invalid without any message sent.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <unistd.h>

int main(void)
{
	dispatch_semaphore_t sem = dispatch_semaphore_create(0);
	xpc_connection_t c = xpc_connection_create_mach_service("org.pearos.activate.missing", dispatch_get_global_queue(0, 0), 0);
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) {
		printf("missing service: %s\n", e == XPC_ERROR_CONNECTION_INVALID ? "XPC_ERROR_CONNECTION_INVALID" : "other event");
		dispatch_semaphore_signal(sem);
	});
	xpc_connection_activate(c);
	long r = dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
	printf("invalid without a send: %s\n", r == 0 ? "yes" : "no");

	xpc_connection_cancel(c);
	return 0;
}
