/* SPDX-License-Identifier: BSD-2-Clause */
/* The order xpc_dictionary_apply gives: after inserts, replacements and removals, in a copy and in a dictionary from a property list.
 *  test/run-mac.sh compares the lines with Apple's. */
#include <xpc/xpc.h>
#include <stdio.h>
#include <string.h>

xpc_object_t xpc_create_from_plist(const void *, size_t);

static void
show(const char *what, xpc_object_t d)
{
	printf("%s %zu:", what, xpc_dictionary_get_count(d));
	xpc_dictionary_apply(d, ^bool(const char *k, xpc_object_t v) {
		printf(" %s=%lld", k, xpc_int64_get_value(v));
		return true;
	});
	printf("\n");
}

int
main(void)
{
	static const char *const keys[] = { "com.syn", "com.both", "com.missing", "a", "b", "c", "d", "e", "f", "g", "h", "", "Label",
	    "ProgramArguments", "XPCErrorDescription", "\xc3\xa9t\xc3\xa9", "\xff", "aa", "ab", "ba", "0123456789012345678901234567890123456789" };
	int n = sizeof(keys) / sizeof(keys[0]);
	setvbuf(stdout, NULL, _IONBF, 0);
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);

	for (int i = 0; i < n; i++)
		xpc_dictionary_set_int64(d, keys[i], i);
	show("inserted", d);
	for (int i = 0; i < n; i += 3)
		xpc_dictionary_set_int64(d, keys[i], 100 + i);
	show("replaced", d);
	for (int i = 1; i < n; i += 4)
		xpc_dictionary_set_value(d, keys[i], NULL);
	show("removed", d);
	xpc_object_t c = xpc_copy(d);
	show("copy", c);
	static const char plist[] = "<plist version=\"1.0\"><dict><key>com.syn</key><integer>1</integer><key>com.both</key><integer>2</integer>"
	    "<key>z</key><integer>3</integer><key>y</key><integer>4</integer></dict></plist>";
	show("plist", xpc_create_from_plist(plist, strlen(plist)));
	return 0;
}
