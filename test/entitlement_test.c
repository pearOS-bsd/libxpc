// xpc_copy_entitlement_for_token / _for_self with a NULL name (all entitlements) and an invalid token: same answers as Apple's
#include <xpc/xpc.h>
#include <bsm/libbsm.h>
#include <stdio.h>
#include <string.h>
extern xpc_object_t xpc_copy_entitlement_for_token(const char *, audit_token_t *);
int main(void)
{
	audit_token_t t;
	memset(&t, 0xff, sizeof t);
	t.val[6] = t.val[7] = 0x7fffffff;
	xpc_object_t a = xpc_copy_entitlement_for_token(NULL, NULL), b = xpc_copy_entitlement_for_token("com.apple.no.such.entitlement", NULL), c = xpc_copy_entitlement_for_token(NULL, &t);
	printf("null name, no token: %s\n", a ? (xpc_get_type(a) == XPC_TYPE_DICTIONARY ? "dictionary" : "other") : "(null)");
	printf("unknown name: %s\n", b ? "value" : "(null)");
	printf("null name, invalid token: %s\n", c ? (xpc_get_type(c) == XPC_TYPE_DICTIONARY ? "dictionary" : "other") : "(null)");
	return 0;
}
