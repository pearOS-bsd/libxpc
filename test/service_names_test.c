// SPDX-License-Identifier: BSD-2-Clause
// The names of the XPC service machinery that a program can call without being a service: bundles (create from origin, resolve, populate, services, cryptex path),
// the bootstrap of the process, the service name of a pid, is-a-service.  Prints the same with Apple's libxpc and with ours.
// cc -w -O0 service_names_test.c -o t; ./t BUNDLEDIR   (BUNDLEDIR: an application with an XPC service in Contents/XPCServices)
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
typedef xpc_object_t xb;
extern xb xpc_bundle_create(const char *, int);
extern xb xpc_bundle_create_main(void);
extern xb xpc_bundle_create_from_origin(int, const char *);
extern xb xpc_bundle_create_with_string_cache(const char *, int, xb, xb);
extern const char *xpc_bundle_get_path(xb);
extern const char *xpc_bundle_get_executable_path(xb);
extern xb xpc_bundle_copy_info_dictionary(xb);
extern xb xpc_bundle_get_info_dictionary(xb);
extern xb xpc_bundle_get_xpcservice_dictionary(xb);
extern xb xpc_bundle_copy_services(xb);
extern int xpc_bundle_resolve_sync(xb);
extern void xpc_bundle_resolve(xb, dispatch_queue_t, void *, void (*)(xb, int, void *));
extern void xpc_bundle_populate(xb, xb, xb);
extern int xpc_bundle_get_error(xb);
extern uintptr_t xpc_bundle_get_property(xb, int);
extern char *xpc_bundle_copy_normalized_cryptex_path(const char *);
extern xb xpc_copy_bootstrap(void);
extern char *xpc_get_service_name_from_pid(int);
extern int xpc_is_xpcservice(void);
extern int xpc_add_bundle_with_lwcr(const char *, uint64_t, xb);
extern void xpc_add_bundle(const char *, uint64_t);

static const char *s(const char *x) { return x ? x : "(null)"; }
static void show(const char *what, xb b, const char *root)
{
	const char *p = xpc_bundle_get_path(b);
	printf("%s: path %s\n", what, p ? (strncmp(p, root, strlen(root)) ? p : p + strlen(root)) : "(null)");
	const char *e = xpc_bundle_get_executable_path(b);
	printf("%s: exe %s\n", what, e ? (strncmp(e, root, strlen(root)) ? e : e + strlen(root)) : "(null)");
	xb i = xpc_bundle_copy_info_dictionary(b);
	printf("%s: info %s, id %s\n", what, i ? "yes" : "no", i ? s(xpc_dictionary_get_string(i, "CFBundleIdentifier")) : "-");
	if (i) xpc_release(i);
	xb x = xpc_bundle_get_xpcservice_dictionary(b);
	printf("%s: XPCService %s\n", what, x ? xpc_dictionary_get_string(x, "ServiceType") ? xpc_dictionary_get_string(x, "ServiceType") : "yes" : "no");
	printf("%s: error %d\n", what, xpc_bundle_get_error(b));
}
static dispatch_semaphore_t sem;
static void done(xb b, int err, void *ctx) { printf("resolve callback: error %d, context %s\n", err, (char *)ctx); dispatch_semaphore_signal(sem); }
int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	char root[PATH_MAX], given[PATH_MAX]; realpath(argv[1], root);
	snprintf(given, sizeof given, "%s/", root);
	xb b = xpc_bundle_create_from_origin(0, given);	// the trailing slash is cut; only the path can be asked before the bundle is resolved (Apple's crashes otherwise)
	printf("from origin: path %s\n", xpc_bundle_get_path(b) + strlen(root) - 8);
	sem = dispatch_semaphore_create(0);
	xpc_bundle_resolve(b, dispatch_get_global_queue(0, 0), "ctx", done);
	dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
	show("from origin", b, root);
	xb sv = xpc_bundle_copy_services(b);
	printf("services: %zu\n", sv ? xpc_array_get_count(sv) : 0);
	if (sv) xpc_release(sv);
	xb c = xpc_bundle_create(given, 0);
	show("create", c, root);
	xb d = xpc_bundle_create_with_string_cache(given, 0, NULL, NULL);
	xpc_bundle_resolve_sync(d);
	show("with string cache", d, root);
	char exe[PATH_MAX]; snprintf(exe, sizeof exe, "%s/Contents/MacOS/client", root);
	xb ex = xpc_bundle_create(exe, 2);	// flag 2: the path is the executable of the bundle
	show("from the executable", ex, root);
	xb sv2 = xpc_bundle_copy_services(d);
	printf("services of the synchronous bundle: %zu\n", sv2 ? xpc_array_get_count(sv2) : 0);
	for (size_t k = 0; sv2 && k < xpc_array_get_count(sv2); k++) show("service", xpc_array_get_value(sv2, k), root);
	xb n = xpc_bundle_create_with_string_cache("/nonexistent/Thing.app", 0, NULL, NULL);
	printf("nonexistent: info %p exe %s services %p\n", (void *)xpc_bundle_get_xpcservice_dictionary(n), s(xpc_bundle_get_executable_path(n)), (void *)xpc_bundle_copy_services(n));
	printf("nonexistent: error %d\n", xpc_bundle_get_error(n));
	xb p = xpc_bundle_create_from_origin(0, "/virtual/Pop.app");
	printf("populate: path %s\n", xpc_bundle_get_path(p));
	xb info = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(info, "CFBundleIdentifier", "org.pearos.pop");
	xb sx = xpc_array_create(NULL, 0);
	xpc_bundle_populate(p, info, sx);
	show("populated", p, root);
	xb ps = xpc_bundle_copy_services(p);
	printf("populated services: %zu\n", ps ? xpc_array_get_count(ps) : 99);
	char *q = xpc_bundle_copy_normalized_cryptex_path("/System/Volumes/Preboot/Cryptexes/OS/System/Library/Foo");
	char *q2 = xpc_bundle_copy_normalized_cryptex_path("/usr/lib/foo");
	printf("cryptex: %s | %s\n", q, q2);
	xb boot = xpc_copy_bootstrap();
	printf("copy_bootstrap: %s\n", boot ? "dictionary" : "NULL");
	char *name = xpc_get_service_name_from_pid(getpid());
	printf("service name of this pid: %s\n", s(name));
	printf("service name of pid 0: %s\n", s(xpc_get_service_name_from_pid(0)));
	printf("is xpcservice: %d\n", xpc_is_xpcservice());
	xb lw = xpc_dictionary_create(NULL, NULL, 0);
	printf("add_bundle_with_lwcr: %d\n", xpc_add_bundle_with_lwcr(root, 0, lw));
	return 0;
}
