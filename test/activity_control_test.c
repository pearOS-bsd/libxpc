// SPDX-License-Identifier: BSD-2-Clause
// xpc_activity_run, xpc_activity_list, xpc_activity_debug, xpc_activity_set_network_threshold in a process that is not a launchd job: Apple's and ours must
// print the same (the control service answers the same, or nothing answers and no handler runs).
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern void xpc_activity_run(const char *, void (^)(int));
extern void xpc_activity_list(const char *, void (^)(xpc_object_t));
extern void xpc_activity_debug(const char *, uint64_t, void (^)(int));
extern void xpc_activity_set_network_threshold(void);

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	xpc_activity_set_network_threshold();
	printf("threshold ok\n");
	dispatch_semaphore_t s = dispatch_semaphore_create(0);
	xpc_activity_run("org.pearos.no.such.activity", ^(int r) { printf("run: %d\n", r); dispatch_semaphore_signal(s); });
	printf("run waited: %s\n", dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC)) ? "timeout" : "answered");
	xpc_activity_debug("org.pearos.no.such.activity", 3, ^(int r) { printf("debug: %d\n", r); dispatch_semaphore_signal(s); });
	printf("debug waited: %s\n", dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC)) ? "timeout" : "answered");
	xpc_activity_list("org.pearos.no.such.activity", ^(xpc_object_t l) {
		printf("list: %s count %zu\n", l ? xpc_type_get_name(xpc_get_type(l)) : "NULL", l && xpc_get_type(l) == XPC_TYPE_DICTIONARY ? xpc_dictionary_get_count(l) : 0);
		dispatch_semaphore_signal(s); });
	printf("list waited: %s\n", dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC)) ? "timeout" : "answered");
	xpc_activity_list(NULL, ^(xpc_object_t l) {
		printf("list all: %s\n", l ? xpc_type_get_name(xpc_get_type(l)) : "NULL");
		dispatch_semaphore_signal(s); });
	printf("list all waited: %s\n", dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC)) ? "timeout" : "answered");
	return 0;
}
