// xpc_copy_entitlements_data_for_token of this process (signed ad hoc with entitlements by run-mac.sh): same data as Apple's, NULL for an unsigned one
#include <xpc/xpc.h>
#include <bsm/libbsm.h>
#include <mach/mach.h>
#include <stdio.h>
extern xpc_object_t xpc_copy_entitlements_data_for_token(audit_token_t *);
int main(void)
{
	audit_token_t t;
	mach_msg_type_number_t n = TASK_AUDIT_TOKEN_COUNT;
	task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t)&t, &n);
	xpc_object_t d = xpc_copy_entitlements_data_for_token(&t);
	if (!d) { printf("no entitlements\n"); return 0; }
	printf("data of %zu bytes: %.*s\n", xpc_data_get_length(d), 60, (const char *)xpc_data_get_bytes_ptr(d));
	return 0;
}
