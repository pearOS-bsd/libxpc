// SPDX-License-Identifier: BSD-2-Clause
// Registers an activity (interval 5 s, repeating), prints the state at each callback with the time since start.  Apple's and our libxpc must print the same.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

extern xpc_activity_state_t xpc_activity_get_state(xpc_activity_t);
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(int argc, char **argv)
{
	double t0 = now();
	int secs = argc > 1 ? atoi(argv[1]) : 25;
	xpc_object_t crit = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_int64(crit, XPC_ACTIVITY_INTERVAL, 5);
	xpc_dictionary_set_int64(crit, XPC_ACTIVITY_GRACE_PERIOD, 1);
	xpc_dictionary_set_bool(crit, XPC_ACTIVITY_REPEATING, true);
	__block int n = 0;
	xpc_activity_register("com.pearos.test.activity", crit, ^(xpc_activity_t a) {
		xpc_activity_state_t s = xpc_activity_get_state(a);
		printf("%6.2f state=%ld defer=%d run#%d\n", now() - t0, (long)s, (int)xpc_activity_should_defer(a), n);
		fflush(stdout);
		if (s == XPC_ACTIVITY_STATE_RUN) { n++; xpc_activity_set_state(a, XPC_ACTIVITY_STATE_DONE); }
	});
	printf("registered\n"); fflush(stdout);
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, secs * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ xpc_activity_unregister("com.pearos.test.activity"); printf("unregistered\n"); exit(0); });
	dispatch_main();
}
