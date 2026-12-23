// SPDX-License-Identifier: BSD-2-Clause
// Event subsystem questions and service attributes that were stubs: Apple's and ours print the same (launchd of the machine, tokens that do not exist).
#include <xpc/xpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern xpc_object_t xpc_copy_event_entitlements(const char *, uint64_t);
extern bool xpc_get_event_name(const char *, uint64_t, char *);
extern bool xpc_get_service_identifier_for_token(uint64_t, char *);
extern uid_t xpc_get_service_uid_for_token(uint64_t);
extern char *xpc_get_service_name_from_pid(int);
extern xpc_object_t xpc_coalition_copy_info(uint64_t);
extern xpc_object_t xpc_copy_bootstrap(void);
extern xpc_object_t xpc_copy_entitlements_for_pid(int);
extern xpc_object_t xpc_copy_domain(void);

static const char *tn(xpc_object_t o) { return o ? xpc_type_get_name(xpc_get_type(o)) : "NULL"; }
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	printf("event entitlements: %s\n", tn(xpc_copy_event_entitlements("com.apple.notifyd.matching", 12345)));
	char buf[256] = "unset";
	printf("event name: %d '%s'\n", xpc_get_event_name("com.apple.notifyd.matching", 12345, buf), buf);
	strcpy(buf, "unset"); printf("service identifier: %d '%s'\n", xpc_get_service_identifier_for_token(12345, buf), buf);
	printf("service uid for token: %u\n", xpc_get_service_uid_for_token(12345));
	char *n = xpc_get_service_name_from_pid(getpid()); printf("service name of this pid: %s\n", n ? n : "NULL");
	n = xpc_get_service_name_from_pid(0); printf("service name of pid 0: %s\n", n ? n : "NULL");
	printf("coalition 0: %s, coalition 999999: %s\n", tn(xpc_coalition_copy_info(0)), tn(xpc_coalition_copy_info(999999)));
	printf("bootstrap: %s\n", tn(xpc_copy_bootstrap()));
	printf("entitlements for this pid: %s, for pid 1: %s\n", tn(xpc_copy_entitlements_for_pid(getpid())), tn(xpc_copy_entitlements_for_pid(1)));
	xpc_object_t d = xpc_copy_domain(); printf("domain: %s %zu\n", tn(d), xpc_dictionary_get_count(d));
	return 0;
}
