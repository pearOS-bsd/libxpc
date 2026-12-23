// SPDX-License-Identifier: BSD-2-Clause
// The xpc_activity names in a process that is not a launchd job (unmanaged): Apple's and ours must print the same.  No scheduler answers: an activity
// with criteria stays out of RUN; one registered with XPC_ACTIVITY_CHECK_IN gets its handler called once with CHECK_IN.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char *xpc_copy_clean_description(xpc_object_t);
extern bool xpc_activity_set_completion_status(xpc_activity_t, long);
extern bool xpc_activity_should_be_data_budgeted(xpc_activity_t);
extern int xpc_activity_get_percentage(xpc_activity_t);
extern xpc_object_t xpc_activity_copy_criteria(xpc_activity_t);
extern char *xpc_activity_copy_identifier(xpc_activity_t);
extern dispatch_queue_t xpc_activity_copy_dispatch_queue(xpc_activity_t);
extern void *xpc_activity_add_eligibility_changed_handler(xpc_activity_t, void (^)(xpc_activity_t));
extern void xpc_activity_remove_eligibility_changed_handler(void *);

static void show(const char *what, xpc_object_t o)
{
	if (!o) { printf("%s: NULL\n", what); return; }
	// the order of the keys of a dictionary is not the same in both libraries: print the keys we set in a fixed order
	printf("%s: count %zu", what, xpc_dictionary_get_count(o));
	const char *k[] = { "Repeating", "Interval", "Delay", "GracePeriod", "Priority", "_SequenceNumber" };
	for (int i = 0; i < 6; i++) { xpc_object_t v = xpc_dictionary_get_value(o, k[i]); if (v) { char *d = xpc_copy_clean_description(v); printf(" %s=%s(%s)", k[i], d, xpc_type_get_name(xpc_get_type(v))); free(d); } }
	printf("\n");
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	printf("check_in type %s, %s\n", xpc_type_get_name(xpc_get_type(XPC_ACTIVITY_CHECK_IN)), xpc_string_get_string_ptr(XPC_ACTIVITY_CHECK_IN));
	xpc_object_t crit = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_int64(crit, XPC_ACTIVITY_INTERVAL, 5);
	xpc_dictionary_set_uint64(crit, XPC_ACTIVITY_DELAY, 7);
	xpc_dictionary_set_int64(crit, XPC_ACTIVITY_GRACE_PERIOD, -3);
	xpc_dictionary_set_bool(crit, XPC_ACTIVITY_REPEATING, true);
	xpc_dictionary_set_string(crit, XPC_ACTIVITY_PRIORITY, XPC_ACTIVITY_PRIORITY_UTILITY);
	__block int calls = 0;
	__block xpc_activity_t act = NULL;
	__block long first_state = -1;
	xpc_activity_register("org.pearos.test.act1", crit, ^(xpc_activity_t a) { calls++; act = a; first_state = xpc_activity_get_state(a); });
	__block int ci_calls = 0; __block long ci_state = -1; __block bool ci_set_ok = true;
	xpc_activity_register("org.pearos.test.act2", XPC_ACTIVITY_CHECK_IN, ^(xpc_activity_t a) {
		ci_calls++; ci_state = xpc_activity_get_state(a);
		ci_set_ok = xpc_activity_set_state(a, XPC_ACTIVITY_STATE_DONE);	// not allowed from CHECK_IN
		char *id = xpc_activity_copy_identifier(a); printf("check-in handler for %s, criteria %s\n", id, xpc_activity_copy_criteria(a) ? "yes" : "NULL"); free(id);
	});
	usleep(700000);
	printf("criteria activity: handler calls %d\n", calls);
	printf("check-in activity: handler calls %d state %ld set_state(DONE) %d\n", ci_calls, ci_state, (int)ci_set_ok);
	// an activity object that was never handed to a handler: make one that only lives in a handler of a check-in registration
	xpc_activity_register("org.pearos.test.act3", XPC_ACTIVITY_CHECK_IN, ^(xpc_activity_t a) {
		printf("act3 id %s\n", xpc_activity_copy_identifier(a));
		printf("act3 should_defer %d\n", (int)xpc_activity_should_defer(a));
		printf("act3 percentage %d\n", xpc_activity_get_percentage(a));
		xpc_activity_set_criteria(a, crit);
		dispatch_queue_t q = xpc_activity_copy_dispatch_queue(a);
		printf("act3 queue label %s\n", dispatch_queue_get_label(q));
		__block int n = 0;
		void *h = xpc_activity_add_eligibility_changed_handler(a, ^(xpc_activity_t x) { n++; });
		usleep(200000);
		printf("act3 eligibility handler calls %d\n", n);
		xpc_activity_remove_eligibility_changed_handler(h);
		xpc_object_t cc = xpc_activity_copy_criteria(a);
		show("act3 criteria", cc);
		printf("act3 state after set_criteria %ld\n", (long)xpc_activity_get_state(a));
		act = a;
	});
	usleep(900000);
	if (act) {
		printf("act3 criteria later");
		show("", xpc_activity_copy_criteria(act));
		printf("act3 state later %ld, data_budgeted %d, should_defer %d\n", (long)xpc_activity_get_state(act), (int)xpc_activity_should_be_data_budgeted(act), (int)xpc_activity_should_defer(act));
	}
	xpc_activity_unregister("org.pearos.test.act1");
	xpc_activity_unregister("org.pearos.test.act2");
	xpc_activity_unregister("org.pearos.test.act3");
	xpc_activity_unregister("org.pearos.test.never");
	printf("done\n");
	return 0;
}
