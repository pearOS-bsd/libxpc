// SPDX-License-Identifier: BSD-2-Clause
// What a process can be asked about itself and its peers: entitlements (from the kernel's code signing state), the main bundle, the
// version check behind __builtin_available.
#include "internal.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <sys/stat.h>
#include <sys/sysctl.h>

extern int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
extern int csops_audittoken(pid_t pid, unsigned int ops, void *useraddr, size_t usersize, audit_token_t *token);
#define CS_OPS_ENTITLEMENTS_BLOB 7

// the XML entitlements of a process as a dictionary, NULL when there is none
static xpc_object_t entitlements(pid_t pid, audit_token_t *token)
{
	size_t n = 64 * 1024;
	uint8_t *b = calloc(1, n);
	int r = token ? csops_audittoken(pid, CS_OPS_ENTITLEMENTS_BLOB, b, n, token) : csops(pid, CS_OPS_ENTITLEMENTS_BLOB, b, n);
	xpc_object_t d = NULL;
	if (!r) {
		uint32_t len = (uint32_t)b[4] << 24 | (uint32_t)b[5] << 16 | (uint32_t)b[6] << 8 | b[7];
		if (len > 8 && len <= n) d = xpc_create_from_plist(b + 8, len - 8);
	}
	free(b);
	if (d && xpc_get_type(d) != XT(dictionary)) { xpc_release(d); d = NULL; }
	return d;
}
// the entitlements of a peer as the data of its blob (libxpc: __xpc_copy_entitlements_data with csops op 7 and a 0x408 byte buffer, asked again with the size that
// the kernel reports when that was too small); the 8 bytes of the blob header (magic and length, big endian) are cut off.  NULL when there are none.
static xpc_object_t entitlements_data(pid_t pid, audit_token_t *token);
XPC_EXPORT xpc_object_t xpc_copy_entitlements_data_for_token(audit_token_t *token) { return entitlements_data((pid_t)token->val[5], token); }
// the entitlements of a process by its number (libxpc: __xpc_copy_entitlements_data(pid, NULL, 7))
XPC_EXPORT xpc_object_t xpc_copy_entitlements_for_pid(pid_t pid) { return entitlements_data(pid, NULL); }
static xpc_object_t entitlements_data(pid_t pid, audit_token_t *token)
{
	size_t n = 0x408;
	for (int again = 0; again < 2; again++) {
		uint8_t *b = calloc(1, n);
		int r = token ? csops_audittoken(pid, CS_OPS_ENTITLEMENTS_BLOB, b, n, token) : csops(pid, CS_OPS_ENTITLEMENTS_BLOB, b, n);
		if (r && errno == ERANGE && !again) {
			size_t len = (size_t)b[4] << 24 | (size_t)b[5] << 16 | (size_t)b[6] << 8 | b[7];
			free(b);
			if (len <= 8 || len > 16u * 1024 * 1024) return NULL;
			n = len;
			continue;
		}
		xpc_object_t d = NULL;
		if (!r) {
			size_t len = (size_t)b[4] << 24 | (size_t)b[5] << 16 | (size_t)b[6] << 8 | b[7];
			if (len > 8 && len <= n && (b[0] | b[1] | b[2] | b[3])) d = xpc_data_create(b + 8, len - 8);
		}
		free(b);
		return d;
	}
	return NULL;
}
static xpc_object_t one_entitlement(xpc_object_t d, const char *name)
{
	if (d && !name) return d;	// no name: all of them (Apple's: the dictionary itself; BiomeFoundation asks so and crashed on a NULL key)
	xpc_object_t v = d ? xpc_dictionary_get_value(d, name) : NULL;
	if (v) xpc_retain(v);
	if (d) xpc_release(d);
	return v;
}
xpc_object_t xpc_entitlements_for_token(audit_token_t *token) { return entitlements((pid_t)token->val[5], token); }
XPC_EXPORT xpc_object_t xpc_copy_entitlements_for_self(void)
{
	return entitlements(getpid(), NULL);	// NULL for a program without entitlements, as Apple's
}
XPC_EXPORT xpc_object_t xpc_copy_entitlement_for_self(const char *name) { return one_entitlement(entitlements(getpid(), NULL), name); }
XPC_EXPORT xpc_object_t xpc_copy_entitlement_for_token(const char *name, audit_token_t *token)
{
	pid_t pid = token ? (pid_t)token->val[5] : getpid();
	// a token of all -1 (and 0x7fffffff) is no token (disassembly of Apple's)
	if (token && token->val[0] == (unsigned)-1 && token->val[1] == (unsigned)-1 && token->val[2] == (unsigned)-1 && token->val[3] == (unsigned)-1 && token->val[4] == (unsigned)-1 &&
	    token->val[6] == 0x7fffffff && token->val[7] == 0x7fffffff) token = NULL;
	return one_entitlement(entitlements(pid, token), name);
}
XPC_EXPORT xpc_object_t xpc_connection_copy_entitlement_value(xpc_connection_t c, const char *name)
{
	audit_token_t t;
	xpc_connection_get_audit_token(c, &t);
	return one_entitlement(entitlements((pid_t)t.val[5], &t), name);
}

/* ---- bundles (libxpc: xpc_bundle_create, xpc_bundle_create_main, xpc_bundle_get_property; decompiled, and measured on Apple's with test/bundle_test.c) ----
   a bundle has a layout variant (0 an application: Contents/..., 1 a framework: Versions/Current/..., 2 a flat directory: Library/...) that says where its parts are */
struct bundle {
	XPC_HEADER;
	char *path;		// the root of the bundle; NULL when the directory is no bundle
	xpc_object_t info;	// the Info.plist as a dictionary
	int error;		// xpc_bundle_get_error: 0, 2 (nothing there / no Info.plist of a program), 128 (a directory without Info.plist)
	int kind;		// property 0: 1 for the bundle of the running program
	char *origin;		// property 1: the path that was given (the executable for the main bundle)
	int variant;
	char *exe;		// property 3: the executable of the bundle
	struct stat st;		// property 4: stat of the root
	// libxpc: a bundle made by xpc_bundle_create_from_origin is resolved when something is asked of it (__xpc_bundle_resolve), the one of xpc_bundle_create at once
	char *given;		// xpc_bundle_get_path: the path that was given, trailing slashes cut
	bool resolved, sync_ok, populated;
	xpc_object_t services;	// xpc_bundle_copy_services: the bundles of Contents/XPCServices/*.xpc
	dispatch_queue_t cb_queue;
};
static void resolve(struct bundle *b);
// the parts of a layout, indexed by the numbers of properties 8, 9, 11 and 12 (libxpc: __xpc_bundle_variant_create_subpath)
static const char *const layout[3][8] = {
	{ "Contents/MacOS", "Contents/Info.plist", "Contents/XPCServices", "Contents/Resources", "Contents/Library/LoginItems", "Contents/Library/LaunchAgents", "Contents/Library/LaunchDaemons", "Contents" },
	{ "Versions/Current", "Resources/Info.plist", "XPCServices", "Versions/Current/Resources", "Versions/Current/Library/LoginItems", "", "", "Versions/Current" },
	{ "", "Info.plist", "XPCServices", "Resources", "Library/LoginItems", "", "", "" },
};
static const int part_of_type[8] = { 0, 1, 2, 3, 4, 7, 5, 6 };	// type 0..7 -> entry of a layout
static char *subpath(const char *path, int variant, int type)
{
	const char *sub = type >= 0 && type < 8 ? layout[variant][part_of_type[type]] : "";
	char *r = NULL;
	asprintf(&r, "%s%s%s", path ? path : "", path && *path ? "/" : "", sub);
	return r;
}
static char *trim_slashes(const char *path)	// libxpc: __trim_trailing_slashes
{
	char *r = strdup(path);
	size_t n = strlen(r);
	while (n > 1 && r[n - 1] == '/') r[--n] = 0;
	return r;
}
// libxpc: the bundle of an executable (__xpc_bundle_resolve_block_invoke, __xpc_bundle_copy_container): ".../X.app/Contents/MacOS/x" is the application X.app,
// ".../X.framework/Versions/A/x" the framework X.framework, any other path the directory of the file
static char *container_of_executable(const char *exe)
{
	char *p = strdup(exe), *a = strrchr(p, '/');
	if (a && a != p) *a = 0;			// without the executable
	if (strlen(p) >= 15 && !strcmp(p + strlen(p) - 15, "/Contents/MacOS")) { p[strlen(p) - 15] = 0; return p; }
	char *b = strrchr(p, '/');
	if (b && b != p) *b = 0;			// without Versions/A
	if (strlen(p) >= 9 && !strcmp(p + strlen(p) - 9, "/Versions")) { p[strlen(p) - 9] = 0; return p; }
	free(p);
	p = strdup(exe);
	a = strrchr(p, '/');
	if (a && a != p) *a = 0;
	return p;
}
static xpc_object_t read_plist(const char *path)
{
	int fd = open(path, O_RDONLY);
	struct stat st;
	xpc_object_t r = NULL;
	if (fd >= 0 && !fstat(fd, &st) && st.st_size > 0 && st.st_size < 4 << 20) {
		void *p = malloc((size_t)st.st_size);
		if (read(fd, p, (size_t)st.st_size) == st.st_size) r = xpc_create_from_plist(p, (size_t)st.st_size);
		free(p);
	}
	if (fd >= 0) close(fd);
	return r;
}
static void bundle_fill(struct bundle *b, const char *path)
{
	b->origin = strdup(path);
	b->variant = 0;
	if (stat(path, &b->st)) { memset(&b->st, 0, sizeof b->st); b->error = 2; return; }
	char info[PATH_MAX];
	for (int v = 0; v < 3 && !b->info; v++) {
		const char *probe = v == 0 ? "Contents/Info.plist" : v == 1 ? "Versions/Current/Resources/Info.plist" : "Info.plist";
		snprintf(info, sizeof info, "%s/%s", path, probe);
		if ((b->info = read_plist(info))) b->variant = v;
	}
	if (!b->info) { b->error = 128; memset(&b->st, 0, sizeof b->st); return; }
	b->path = strdup(path);
	const char *exe = pear_dictionary_get_string(b->info, "CFBundleExecutable");
	if (exe) {
		char dir[PATH_MAX], real[PATH_MAX], cand[PATH_MAX];
		snprintf(dir, sizeof dir, "%s/%s", path, layout[b->variant][0]);
		snprintf(cand, sizeof cand, "%s/%s", realpath(dir, real) ? real : dir, exe);	// the executable need not exist (frameworks of the system cache)
		b->exe = strdup(cand);
	}
}
XPC_EXPORT xpc_object_t xpc_bundle_create(const char *path, int flags)
{
	struct bundle *b = xpc_alloc(XT(bundle), sizeof *b);
	if (path) {
		b->given = trim_slashes(path);
		if (flags & 2) {	// the path is the executable of the bundle
			char *root = container_of_executable(b->given);
			bundle_fill(b, root);
			free(root);
			free(b->origin);
			b->origin = strdup(path);
			b->kind = 1;
		} else bundle_fill(b, path);
	}
	b->resolved = b->sync_ok = true;
	return (xpc_object_t)b;
}
XPC_EXPORT xpc_object_t xpc_bundle_create_main(void)
{
	struct bundle *b = xpc_alloc(XT(bundle), sizeof *b);
	char exe[PATH_MAX], real[PATH_MAX];
	uint32_t n = sizeof exe;
	b->kind = 1;
	b->resolved = true;
	if (_NSGetExecutablePath(exe, &n) || !realpath(exe, real)) return (xpc_object_t)b;
	char *m = strstr(real, "/Contents/MacOS/");
	if (m) {
		char *app = strndup(real, (size_t)(m - real));
		bundle_fill(b, app);
		free(app);
		free(b->origin);
		b->origin = strdup(real);
		free(b->exe);
		b->exe = strdup(real);
		return (xpc_object_t)b;
	}
	// a program without a bundle: its directory is the root, the section __TEXT,__info_plist its Info.plist
	char *slash = strrchr(real, '/');
	b->origin = strdup(real);
	b->path = strndup(real, slash ? (size_t)(slash - real) : strlen(real));
	b->variant = 2;
	stat(b->path, &b->st);
	const struct mach_header_64 *mh = (const void *)_dyld_get_image_header(0);
	intptr_t slide = _dyld_get_image_vmaddr_slide(0);
	const struct load_command *lc = (const void *)(mh + 1);
	for (uint32_t i = 0; mh && i < mh->ncmds; i++, lc = (const void *)((const char *)lc + lc->cmdsize)) {
		if (lc->cmd != LC_SEGMENT_64) continue;
		const struct segment_command_64 *seg = (const void *)lc;
		const struct section_64 *sec = (const void *)(seg + 1);
		for (uint32_t k = 0; k < seg->nsects; k++)
			if (!strncmp(sec[k].segname, "__TEXT", 16) && !strncmp(sec[k].sectname, "__info_plist", 16))
				b->info = xpc_create_from_plist((const void *)(sec[k].addr + slide), sec[k].size);
	}
	if (!b->info) b->error = 2;
	return (xpc_object_t)b;
}
// libxpc: _xpc_bundle_copy_resource_path (not exported): "<resources>/<name>.<type>" after the bundle was resolved, NULL without a bundle
char *xpc_bundle_copy_resource_path(xpc_object_t x, const char *name, const char *type)
{
	struct bundle *b = (struct bundle *)x;
	if (!b->path) return NULL;
	char *res = subpath(b->path, b->variant, 3), *r = NULL;
	asprintf(&r, "%s/%s.%s", res, name, type);
	free(res);
	return r;
}
static void resolve(struct bundle *b)	// libxpc: __xpc_bundle_resolve, once
{
	if (b->resolved) return;
	b->resolved = true;
	if (b->populated) {	// a populated bundle has what it was given; its executable is its path
		if (b->given) b->path = strdup(b->given);
		if (b->given) b->exe = strdup(b->given);
		return;
	}
	if (b->given) {
		if (b->kind == 1) { char *root = container_of_executable(b->given); bundle_fill(b, root); free(root); free(b->origin); b->origin = strdup(b->given); }
		else bundle_fill(b, b->given);
	}
	if (!b->path) return;
	// the services: Contents/XPCServices/*.xpc, each a bundle of its own (created from its real path)
	b->services = xpc_array_create(NULL, 0);
	char *dir = subpath(b->path, b->variant, 2);
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		size_t n = strlen(e->d_name);
		if (n < 4 || strcmp(e->d_name + n - 4, ".xpc")) continue;
		char *sub = NULL, real[PATH_MAX];
		asprintf(&sub, "%s/%s", dir, e->d_name);
		if (realpath(sub, real)) {
			extern xpc_object_t xpc_bundle_create_from_origin(int, const char *);
			struct bundle *c = (struct bundle *)xpc_bundle_create_from_origin(0, real);
			c->sync_ok = b->sync_ok;
			if (b->cb_queue) { c->cb_queue = b->cb_queue; dispatch_retain(c->cb_queue); }
			xpc_array_append_value(b->services, (xpc_object_t)c);
			xpc_release((xpc_object_t)c);
		}
		free(sub);
	}
	if (d) closedir(d);
	free(dir);
}
// libxpc: xpc_bundle_create_from_origin(origin, path): an object that has only its path; the rest is read when something is asked (resolve)
XPC_EXPORT xpc_object_t xpc_bundle_create_from_origin_with_string_cache(int origin, const char *path, xpc_object_t cache1, xpc_object_t cache2)
{
	(void)cache1; (void)cache2;
	struct bundle *b = xpc_alloc(XT(bundle), sizeof *b);
	b->kind = origin;
	b->given = trim_slashes(path);
	return (xpc_object_t)b;
}
XPC_EXPORT xpc_object_t xpc_bundle_create_from_origin(int origin, const char *path) { return xpc_bundle_create_from_origin_with_string_cache(origin, path, NULL, NULL); }
XPC_EXPORT xpc_object_t xpc_bundle_create_with_string_cache(const char *path, int flags, xpc_object_t cache1, xpc_object_t cache2)
{
	struct bundle *b = (struct bundle *)xpc_bundle_create_from_origin_with_string_cache((flags >> 1) & 1, path, cache1, cache2);
	b->sync_ok = true;
	return (xpc_object_t)b;
}
// libxpc: the callback of xpc_bundle_resolve runs on the queue that was given: callback(bundle, error, context)
XPC_EXPORT void xpc_bundle_resolve_on_queue(xpc_object_t x, dispatch_queue_t cbq, dispatch_queue_t workq, void *ctx, void (*fn)(xpc_object_t, int, void *))
{
	struct bundle *b = (struct bundle *)x;
	if (b->populated) xpc_api_misuse("Attempt to resolve populated bundle.");
	dispatch_retain(workq); dispatch_retain(cbq);
	if (!b->cb_queue) { b->cb_queue = workq; dispatch_retain(workq); }
	xpc_retain(x);
	dispatch_async(workq, ^{
		resolve(b);
		dispatch_async(cbq, ^{ fn(x, b->error, ctx); xpc_release(x); dispatch_release(cbq); });
		dispatch_release(workq);
	});
}
XPC_EXPORT void xpc_bundle_resolve(xpc_object_t x, dispatch_queue_t cbq, void *ctx, void (*fn)(xpc_object_t, int, void *))
{
	xpc_bundle_resolve_on_queue(x, cbq, dispatch_get_global_queue(0, 0), ctx, fn);
}
XPC_EXPORT int xpc_bundle_resolve_sync(xpc_object_t x)
{
	struct bundle *b = (struct bundle *)x;
	if (!b->sync_ok) xpc_api_misuse("assertion failure: \"self->_sync != 0\"");
	resolve(b);
	return b->error;
}
// libxpc: a bundle that exists in the memory only (launchd): its Info.plist and its services are what is given
XPC_EXPORT void xpc_bundle_populate(xpc_object_t x, xpc_object_t info, xpc_object_t services)
{
	struct bundle *b = (struct bundle *)x;
	if (b->kind == 2) xpc_api_misuse("Attempt to populate an unknown bundle type.");
	if (b->cb_queue) xpc_api_misuse("Attempt to populate a non-inert bundle.");
	b->info = info ? xpc_retain(info) : xpc_dictionary_create(NULL, NULL, 0);
	b->services = services ? xpc_retain(services) : xpc_array_create(NULL, 0);
	b->populated = true;
	resolve(b);
}
XPC_EXPORT xpc_object_t xpc_bundle_copy_info_dictionary(xpc_object_t x)
{
	struct bundle *b = (struct bundle *)x;
	resolve(b);
	return b->info ? xpc_retain(b->info) : NULL;
}
XPC_EXPORT xpc_object_t xpc_bundle_copy_services(xpc_object_t x)
{
	struct bundle *b = (struct bundle *)x;
	resolve(b);
	return b->services ? xpc_retain(b->services) : NULL;
}
XPC_EXPORT const char *xpc_bundle_get_path(xpc_object_t x) { return ((struct bundle *)x)->given; }
XPC_EXPORT const char *xpc_bundle_get_executable_path(xpc_object_t x) { struct bundle *b = (struct bundle *)x; resolve(b); return b->exe; }
XPC_EXPORT xpc_object_t xpc_bundle_get_xpcservice_dictionary(xpc_object_t x)
{
	struct bundle *b = (struct bundle *)x;
	resolve(b);
	xpc_object_t v = b->info ? xpc_dictionary_get_value(b->info, "XPCService") : NULL;
	return v && v->isa == XT(dictionary) ? v : NULL;
}
// libxpc: __normalize_cryptex_path: a path below a cryptex mount (/System/Volumes/Preboot/Cryptexes/OS, /private/preboot/Cryptexes/OS) loses that prefix
XPC_EXPORT char *xpc_bundle_copy_normalized_cryptex_path(const char *path)
{
	static const char *const prefixes[] = { "/System/Volumes/Preboot/Cryptexes/OS", "/private/preboot/Cryptexes/OS" };
	for (int i = 0; i < 2; i++) {
		size_t n = strlen(prefixes[i]);
		if (!strncmp(path, prefixes[i], n)) return strdup(path + n);
	}
	return strdup(path);
}
XPC_EXPORT xpc_object_t xpc_bundle_get_info_dictionary(xpc_object_t x) { struct bundle *b = (struct bundle *)x; resolve(b); return b->info; }
XPC_EXPORT int xpc_bundle_get_error(xpc_object_t x) { struct bundle *b = (struct bundle *)x; resolve(b); return b->error; }
// 0 kind, 1 given path, 2 root, 3 executable, 4 struct stat of the root, 5 and 6 and 13 nothing, 7 Info.plist, 8 login items, 9 contents,
// 10 valid, 11 launch daemons, 12 launch agents; the paths of 8, 9, 11 and 12 are made for the call (malloc)
XPC_EXPORT uintptr_t xpc_bundle_get_property(xpc_object_t x, int property)
{
	struct bundle *b = (struct bundle *)x;
	resolve(b);
	switch (property) {
	case 0: return (uintptr_t)(long)b->kind;
	case 1: return (uintptr_t)b->origin;
	case 2: return (uintptr_t)b->path;
	case 3: return (uintptr_t)b->exe;
	case 4: return (uintptr_t)&b->st;
	case 7: return (uintptr_t)b->info;
	case 8: return (uintptr_t)subpath(b->path, b->variant, 4);
	case 9: return (uintptr_t)subpath(b->path, b->variant, 5);
	case 10: return b->path != NULL;
	case 11: return (uintptr_t)subpath(b->path, b->variant, 7);
	case 12: return (uintptr_t)subpath(b->path, b->variant, 6);
	default: return 0;
	}
}
void xpc_bundle_dispose(xpc_object_t o)
{
	struct bundle *b = (void *)o;
	free(b->path);
	free(b->origin);
	free(b->exe);
	free(b->given);
	if (b->info) xpc_release(b->info);
	if (b->services) xpc_release(b->services);
	if (b->cb_queue) dispatch_release(b->cb_queue);
}

/* ---- __builtin_available: is the system at least one of these versions? ---- */
typedef struct { uint32_t platform, version; } build_version_t;
XPC_EXPORT bool _availability_version_check(uint32_t count, const build_version_t v[])
{
	static uint32_t current;
	if (!current) {
		char s[32] = "";
		size_t n = sizeof s - 1;
		unsigned major = 0, minor = 0, patch = 0;
		if (!sysctlbyname("kern.osproductversion", s, &n, NULL, 0)) sscanf(s, "%u.%u.%u", &major, &minor, &patch);
		current = major << 16 | (minor & 0xff) << 8 | (patch & 0xff);
	}
	for (uint32_t i = 0; i < count; i++)
		if (v[i].platform == 1 /* macOS */) return current >= v[i].version;
	return false;
}

// libxpc: a bare ret
XPC_EXPORT void _xpc_runtime_process_has_entered_sandbox(void) {}

// the code signing identity of the process of an audit token (libxpc: __xpc_copy_csops_string, csops CS_OPS_IDENTITY = 11): the blob is {magic, big endian length,
// text}; a text longer than the first 0x408 bytes answers ERANGE and is asked again with the length.  Free the string.
extern int csops_audittoken(pid_t pid, unsigned int ops, void *useraddr, size_t usersize, audit_token_t *token);
XPC_EXPORT char *xpc_copy_code_signing_identity_for_token(audit_token_t *token)
{
	if (!token) return NULL;
	pid_t pid = (pid_t)token->val[5];
	uint8_t first[0x408] = { 0 };
	if (!csops_audittoken(pid, 11, first, sizeof first, token)) {
		uint32_t len = (uint32_t)first[4] << 24 | (uint32_t)first[5] << 16 | (uint32_t)first[6] << 8 | first[7];
		return len >= 8 && len <= sizeof first ? strndup((char *)first + 8, len - 8) : NULL;
	}
	if (errno != ERANGE) return NULL;
	uint32_t len = (uint32_t)first[4] << 24 | (uint32_t)first[5] << 16 | (uint32_t)first[6] << 8 | first[7];
	if (len < 8 || len > 1 << 20) return NULL;
	uint8_t *b = calloc(1, len);
	char *r = NULL;
	if (b && !csops_audittoken(pid, 11, b, len, token)) r = strndup((char *)b + 8, len - 8);
	free(b);
	return r;
}
