// SPDX-License-Identifier: BSD-2-Clause
// What a process can be asked about itself and its peers: entitlements (from the kernel's code signing state), the main bundle, the
// version check behind __builtin_available.
#include "internal.h"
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
};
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
	const char *exe = xpc_dictionary_get_string(b->info, "CFBundleExecutable");
	if (exe) {
		char dir[PATH_MAX], real[PATH_MAX], cand[PATH_MAX];
		snprintf(dir, sizeof dir, "%s/%s", path, layout[b->variant][0]);
		snprintf(cand, sizeof cand, "%s/%s", realpath(dir, real) ? real : dir, exe);	// the executable need not exist (frameworks of the system cache)
		b->exe = strdup(cand);
	}
}
XPC_EXPORT xpc_object_t xpc_bundle_create(const char *path, int flags)
{
	(void)flags;
	struct bundle *b = xpc_alloc(XT(bundle), sizeof *b);
	if (path) bundle_fill(b, path);
	return (xpc_object_t)b;
}
XPC_EXPORT xpc_object_t xpc_bundle_create_main(void)
{
	struct bundle *b = xpc_alloc(XT(bundle), sizeof *b);
	char exe[PATH_MAX], real[PATH_MAX];
	uint32_t n = sizeof exe;
	b->kind = 1;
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
XPC_EXPORT xpc_object_t xpc_bundle_get_info_dictionary(xpc_object_t b) { return ((struct bundle *)b)->info; }
XPC_EXPORT int xpc_bundle_get_error(xpc_object_t b) { return ((struct bundle *)b)->error; }
// 0 kind, 1 given path, 2 root, 3 executable, 4 struct stat of the root, 5 and 6 and 13 nothing, 7 Info.plist, 8 login items, 9 contents,
// 10 valid, 11 launch daemons, 12 launch agents; the paths of 8, 9, 11 and 12 are made for the call (malloc)
XPC_EXPORT uintptr_t xpc_bundle_get_property(xpc_object_t x, int property)
{
	struct bundle *b = (struct bundle *)x;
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
	if (b->info) xpc_release(b->info);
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
