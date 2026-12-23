// SPDX-License-Identifier: BSD-2-Clause
// xpc_create_from_ce_der(_with_key) on the DER entitlements blob of launchd and on a hand made one, and the runtime's own entitlements: Apple's and ours print the same.
#include <xpc/xpc.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int csops(pid_t, unsigned, void *, size_t);
extern xpc_object_t xpc_create_from_ce_der(const void *, size_t);
extern xpc_object_t xpc_create_from_ce_der_with_key(const void *, size_t, const char *);
extern xpc_object_t _xpc_runtime_get_entitlements_data(void);
extern xpc_object_t _xpc_runtime_get_self_entitlements(void);
extern char *xpc_copy_clean_description(xpc_object_t);

static void dump(const char *what, xpc_object_t o)
{
	if (!o) { printf("%s: NULL\n", what); return; }
	// the order of the keys of a dictionary is not fixed: sorted
	if (xpc_get_type(o) == XPC_TYPE_DICTIONARY) {
		char **keys = calloc(256, sizeof *keys); __block int n = 0;
		xpc_dictionary_apply(o, ^bool(const char *k, xpc_object_t v) { keys[n++] = strdup(k); return n < 256; });
		for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (strcmp(keys[i], keys[j]) > 0) { char *t = keys[i]; keys[i] = keys[j]; keys[j] = t; }
		printf("%s: dictionary with %d keys\n", what, n);
		for (int i = 0; i < n; i++) { char *d = xpc_copy_clean_description(xpc_dictionary_get_value(o, keys[i])); printf("  %s = %s\n", keys[i], d); free(d); }
		return;
	}
	char *d = xpc_copy_clean_description(o); printf("%s: %s\n", what, d); free(d);
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	unsigned char b[8192];
	if (csops(1, 16, b, sizeof b) == 0) {
		size_t n = (size_t)b[4] << 24 | b[5] << 16 | b[6] << 8 | b[7];
		dump("launchd entitlements", xpc_create_from_ce_der(b + 8, n - 8));
		dump("key com.apple.private.pmap.load-trust-cache", xpc_create_from_ce_der_with_key(b + 8, n - 8, "com.apple.private.pmap.load-trust-cache"));
		dump("key com.apple.private.kernel.darkboot", xpc_create_from_ce_der_with_key(b + 8, n - 8, "com.apple.private.kernel.darkboot"));
		dump("missing key", xpc_create_from_ce_der_with_key(b + 8, n - 8, "org.pearos.none"));
		dump("truncated", xpc_create_from_ce_der(b + 8, 40));
		dump("garbage", xpc_create_from_ce_der("not der at all", 14));
		dump("empty", xpc_create_from_ce_der(b + 8, 0));
	}
	// 70 { 02 01 01, b0 { 30 { 0c "a", 02 01 05 } 30 { 0c "s", 0c "x" } 30 { 0c "l", 30 { 01 01 00, 02 02 ff 7f } } 30 { 0c "d", b0 { 30 { 0c "k", 01 01 ff } } } } }
	unsigned char hand[] = { 0x70, 0x34, 0x02, 0x01, 0x01, 0xb0, 0x2f,
		0x30, 0x06, 0x0c, 0x01, 'a', 0x02, 0x01, 0x05,
		0x30, 0x06, 0x0c, 0x01, 's', 0x0c, 0x01, 'x',
		0x30, 0x0f, 0x0c, 0x01, 'l', 0x30, 0x0a, 0x01, 0x01, 0x00, 0x02, 0x02, 0xff, 0x7f, 0x02, 0x01, 0x00,
		0x30, 0x0c, 0x0c, 0x01, 'd', 0xb0, 0x07, 0x30, 0x05, 0x0c, 0x01, 'k', 0x01 };
	dump("hand made", xpc_create_from_ce_der(hand, sizeof hand));
	xpc_object_t d = _xpc_runtime_get_entitlements_data();
	printf("own entitlements data: %s\n", d ? "data" : "NULL");
	dump("own entitlements", _xpc_runtime_get_self_entitlements());
	return 0;
}
