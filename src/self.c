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
static xpc_object_t one_entitlement(xpc_object_t d, const char *name)
{
	xpc_object_t v = d ? xpc_dictionary_get_value(d, name) : NULL;
	if (v) xpc_retain(v);
	if (d) xpc_release(d);
	return v;
}
XPC_EXPORT xpc_object_t xpc_copy_entitlements_for_self(void)
{
	return entitlements(getpid(), NULL);	// NULL for a program without entitlements, as Apple's
}
XPC_EXPORT xpc_object_t xpc_copy_entitlement_for_self(const char *name) { return one_entitlement(entitlements(getpid(), NULL), name); }
XPC_EXPORT xpc_object_t xpc_copy_entitlement_for_token(const char *name, audit_token_t *token)
{
	return one_entitlement(entitlements(token ? (pid_t)token->val[5] : getpid(), token), name);
}
XPC_EXPORT xpc_object_t xpc_connection_copy_entitlement_value(xpc_connection_t c, const char *name)
{
	audit_token_t t;
	xpc_connection_get_audit_token(c, &t);
	return one_entitlement(entitlements((pid_t)t.val[5], &t), name);
}

/* ---- the main bundle: an application's Contents/Info.plist, else the __TEXT,__info_plist section of the program ---- */
struct bundle { XPC_HEADER; char *path; xpc_object_t info; int error; };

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
XPC_EXPORT xpc_object_t xpc_bundle_create_main(void)
{
	struct bundle *b = xpc_alloc(XT(bundle), sizeof *b);
	char exe[PATH_MAX], real[PATH_MAX];
	uint32_t n = sizeof exe;
	if (_NSGetExecutablePath(exe, &n) || !realpath(exe, real)) return (xpc_object_t)b;
	char *m = strstr(real, "/Contents/MacOS/");
	if (m) {
		char info[PATH_MAX];
		snprintf(info, sizeof info, "%.*s/Contents/Info.plist", (int)(m - real), real);
		b->info = read_plist(info);
		b->path = strndup(real, (size_t)(m - real));
	} else {
		char *slash = strrchr(real, '/');
		b->path = strndup(real, slash ? (size_t)(slash - real) : strlen(real));
		// the section of the main program, found in its load commands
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
	}
	if (!b->info) b->info = xpc_dictionary_create(NULL, NULL, 0);
	return (xpc_object_t)b;
}
XPC_EXPORT xpc_object_t xpc_bundle_get_info_dictionary(xpc_object_t b) { return ((struct bundle *)b)->info; }
XPC_EXPORT int xpc_bundle_get_error(xpc_object_t b) { return ((struct bundle *)b)->error; }
void xpc_bundle_dispose(xpc_object_t o)
{
	struct bundle *b = (void *)o;
	free(b->path);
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
