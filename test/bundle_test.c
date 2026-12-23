// SPDX-License-Identifier: BSD-2-Clause
// xpc_bundle_create, xpc_bundle_create_main, xpc_bundle_get_property: run with Apple's library and with ours, the output must be identical (test/run-mac.sh).
#include <xpc/xpc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <stdlib.h>
extern xpc_object_t xpc_bundle_create(const char *, int);
extern xpc_object_t xpc_bundle_create_main(void);
extern uintptr_t xpc_bundle_get_property(xpc_object_t, int);
extern int xpc_bundle_get_error(xpc_object_t);
extern xpc_object_t xpc_bundle_get_info_dictionary(xpc_object_t);

static void dump(const char *what, xpc_object_t b, const char *strip)
{
	printf("== %s: error %d\n", what, xpc_bundle_get_error(b));
	for (int i = 0; i < 14; i++) {
		uintptr_t v = xpc_bundle_get_property(b, i);
		printf("%d: ", i);
		if (i == 4) {
			struct stat *st = (struct stat *)v;
			printf("stat dev %d mode %o ino %llu\n", st->st_dev, st->st_mode, st->st_ino);
		} else if (i == 7) printf("%s\n", v ? xpc_type_get_name(xpc_get_type((xpc_object_t)v)) : "NULL");
		else if (v > 0x10000) {
			const char *s = (const char *)v;
			if (strip && !strncmp(s, strip, strlen(strip))) printf("<dir>%s\n", s + strlen(strip)); else printf("%s\n", s);
		} else printf("%ld\n", (long)v);
	}
	xpc_object_t d = xpc_bundle_get_info_dictionary(b);
	printf("info dictionary: %s, same as property 7: %d\n", d ? xpc_type_get_name(xpc_get_type(d)) : "NULL", (uintptr_t)d == xpc_bundle_get_property(b, 7));
	if (d) { xpc_object_t e = xpc_dictionary_get_value(d, "CFBundleIdentifier"); printf("id %s\n", e ? xpc_string_get_string_ptr(e) : "none"); }
}
int main(int argc, char **argv)
{
	const char *paths[] = { "/System/Applications/Calculator.app", "/System/Library/CoreServices/Finder.app", "/System/Library/Frameworks/Foundation.framework", "/etc", "/nonexistent", NULL };
	for (int i = 0; paths[i]; i++) dump(paths[i], xpc_bundle_create(paths[i], 0), NULL);
	char *dir = strdup(argv[0]); char *sl = strrchr(dir, '/'); if (sl) *sl = 0; else strcpy(dir, ".");
	char real[4096]; realpath(dir, real); strcat(real, "/");
	dump("main", xpc_bundle_create_main(), real);
	return 0;
}
