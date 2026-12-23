// SPDX-License-Identifier: BSD-2-Clause
// AMFI, the system version, reboot and other calls of Apple's libxpc that were stubs.  Read in Apple's libxpc (macOS 26.7.2, decompiled: tmp/xpc.dis);
// measured with test/system_test.c where the call changes nothing.
#include "internal.h"
#include <errno.h>
#include <spawn.h>
#include <sys/sysctl.h>

extern int __sandbox_ms(const char *policy, int call, void *arg);
extern int posix_spawnattr_setmacpolicyinfo_np(posix_spawnattr_t *, const char *, void *, size_t);
extern int _xpc_domain_routine(int, xpc_object_t, xpc_object_t *);
extern xpc_object_t xpc_dictionary_create(const char *const *, const xpc_object_t *, size_t);
extern void xpc_dictionary_set_uint64(xpc_object_t, const char *, uint64_t);
extern void xpc_dictionary_set_string(xpc_object_t, const char *, const char *);

/* ---- AMFI: calls of the mac policy "AMFI" (mac_syscall) ---- */
static bool amfi_sysctl_is_one(const char *name)
{
	uint64_t v = 0;
	size_t len = 8;
	int r = sysctlbyname(name, &v, &len, NULL, 0);
	return r == 0 && v == 1;
}
XPC_EXPORT bool amfi_developer_mode_resolved(void) { return amfi_sysctl_is_one("security.mac.amfi.developer_mode_resolved"); }
XPC_EXPORT bool amfi_developer_mode_status(void) { return amfi_sysctl_is_one("security.mac.amfi.developer_mode_status"); }
XPC_EXPORT int amfi_interface_authorize_local_signing(const void *cdhash20)
{
	unsigned char buf[20];
	memcpy(buf, cdhash20, 20);
	return __sandbox_ms("AMFI", 0x64, buf);
}
XPC_EXPORT int amfi_interface_query_bootarg_state(uint64_t *out)
{
	if (!out) return EINVAL;
	*out = 0;
	uint64_t v = 0;
	int r = __sandbox_ms("AMFI", 0x60, &v);
	if (r) return errno;
	*out = v;
	return 0;
}
XPC_EXPORT int amfi_launch_constraint_set_spawnattr(posix_spawnattr_t *attr, void *constraint, size_t len)
{
	if (!attr || !constraint || len - 1 >= 0x3fff) return EINVAL;
	return posix_spawnattr_setmacpolicyinfo_np(attr, "AMFI", constraint, len);
}
XPC_EXPORT int amfi_interface_cdhash_in_trustcache(const void *cdhash, size_t len, uint64_t *out)
{
	if (!cdhash || len != 20 || !out) return EINVAL;
	*out = 0;
	struct { unsigned char hash[20]; uint32_t pad; uint64_t result; } a = { .pad = 0xaaaaaaaa };
	memcpy(a.hash, cdhash, 20);
	if (__sandbox_ms("AMFI", 0x5f, &a)) return errno;
	*out = a.result;
	return 0;
}
XPC_EXPORT int amfi_restricted_execution_mode_enable(void) { return __sandbox_ms("AMFI", 0x67, NULL); }
XPC_EXPORT bool amfi_restricted_execution_mode_status(void) { return __sandbox_ms("AMFI", 0x68, NULL) == 0; }
// the local signing keys: a private key of 0x91 bytes (the last byte is a flag), a public key of 0x61 bytes; the answer is 2 when the kernel's key is the one
// that was asked for ("memcmp equal" doubled), 0 when it differs, the errno of the call otherwise
XPC_EXPORT int amfi_interface_get_local_signing_private_key(void *key)
{
	if (!key) return EINVAL;
	unsigned char zero[0x91] = { 0 };
	memset(key, 0, 0x91);
	struct { void *p; uint64_t len; } a = { key, 0x91 };
	int r = __sandbox_ms("AMFI", 0x61, &a);
	if (r) return r;
	return memcmp(key, zero, 0x91) == 0 ? 2 : 0;
}
XPC_EXPORT int amfi_interface_get_local_signing_public_key(void *key)
{
	if (!key) return EINVAL;
	unsigned char zero[0x61] = { 0 };
	memset(key, 0, 0x61);
	struct { void *p; uint64_t len; } a = { key, 0x61 };
	int r = __sandbox_ms("AMFI", 0x62, &a);
	if (r) return r;
	return memcmp(key, zero, 0x61) == 0 ? 2 : 0;
}
XPC_EXPORT int amfi_interface_set_local_signing_public_key(const void *key)
{
	unsigned char zero[0x61] = { 0 };
	if (!key || memcmp(key, zero, 0x61) == 0) return EINVAL;
	unsigned char copy[0x61];
	memcpy(copy, key, 0x61);
	struct { void *p; uint64_t len; } a = { copy, 0x61 };
	return __sandbox_ms("AMFI", 0x63, &a);
}
struct amfi_error { int code; char message[0x400]; };
XPC_EXPORT bool amfi_launch_constraint_matches_process(const void *constraint, size_t len, struct amfi_error *err, audit_token_t token)
{
	if (!constraint || !len) {
		if (err) { err->code = 5; strlcpy(err->message, "No Constraint provided", sizeof err->message); }
		return false;
	}
	if (len > 0x4000) {
		if (err) { err->code = 5; strlcpy(err->message, "Constraint too large", sizeof err->message); }
		return false;
	}
	struct amfi_error local;
	memset(&local, 0, sizeof local);
	local.code = 5;
	struct amfi_error *e = err ? err : &local;
	struct { audit_token_t token; const void *constraint; uint32_t len; uint32_t pad0; void *out; uint32_t outlen; uint32_t pad1; } a;
	memcpy(&a.token, &token, sizeof token);
	a.constraint = constraint;
	a.len = (uint32_t)len;
	a.out = e;
	a.outlen = 0x404;
	if (__sandbox_ms("AMFI", 0x66, &a)) return false;
	return e->code == 0;
}

/* ---- os_system_version: read once, from sysctl kern.osproductversion (the plist is the fallback) ---- */
struct os_version { uint32_t major, minor, patch; };
static struct os_version current_version = { 26, 7, 0 }, ios_support_version = { 26, 7, 0 }, sim_host_version = { 26, 7, 0 };
static pthread_once_t version_once = PTHREAD_ONCE_INIT;
static void parse_version(const char *s, struct os_version *v)
{
	struct os_version t = { 0, 0, 0 };
	if (sscanf(s, "%u.%u.%u", &t.major, &t.minor, &t.patch) > 0) *v = t;
}
static bool sysctl_version(const char *name, struct os_version *v)
{
	char buf[0x30] = "";
	size_t len = sizeof buf;
	if (sysctlbyname(name, buf, &len, NULL, 0)) return false;
	parse_version(buf, v);
	return true;
}
static void plist_version(const char *key, struct os_version *v)
{
	FILE *f = fopen("/System/Library/CoreServices/SystemVersion.plist", "r");
	if (!f) return;
	char line[512], want[64];
	snprintf(want, sizeof want, "<key>%s</key>", key);
	bool next = false;
	while (fgets(line, sizeof line, f)) {
		if (next) {
			char *a = strstr(line, "<string>");
			if (a) parse_version(a + 8, v);
			break;
		}
		if (strstr(line, want)) next = true;
	}
	fclose(f);
}
static void version_init(void)
{
	if (!sysctl_version("kern.osproductversion", &current_version)) plist_version("ProductVersion", &current_version);
	if (!sysctl_version("kern.iossupportversion", &ios_support_version)) plist_version("iOSSupportVersion", &ios_support_version);
	if (!sysctl_version("kern.osproductversion", &sim_host_version)) plist_version("ProductVersion", &sim_host_version);
}
XPC_EXPORT int os_system_version_get_current_version(struct os_version *v) { pthread_once(&version_once, version_init); *v = current_version; return 0; }
XPC_EXPORT int os_system_version_get_ios_support_version(struct os_version *v) { pthread_once(&version_once, version_init); *v = ios_support_version; return 0; }
XPC_EXPORT int os_system_version_sim_get_current_host_version(struct os_version *v) { pthread_once(&version_once, version_init); *v = sim_host_version; return 0; }

/* ---- reboot ---- */
XPC_EXPORT int reboot3(uint64_t flags, ...)
{
	va_list ap;
	va_start(ap, flags);
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 1);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_uint64(d, "flags", flags);
	int err;
	if (flags & (1ull << 56)) {
		int purpose = va_arg(ap, int);
		if ((unsigned)(purpose - 1) > 0x63) { xpc_release(d); va_end(ap); return EINVAL; }
		xpc_dictionary_set_uint64(d, "userreboot_purpose", (uint64_t)(int64_t)purpose);
	}
	if (flags & (1ull << 55)) {
		const char *root = va_arg(ap, const char *);
		if (root) xpc_dictionary_set_string(d, "incoming_root", root);
	}
	va_end(ap);
	err = _xpc_domain_routine(0x335, d, &reply);
	xpc_release(d);
	if (reply) xpc_release(reply);
	return err;
}
XPC_EXPORT void *reboot2(void)
{
	int rc = reboot3(0);
	if (rc) { errno = rc; return (void *)reboot2; }
	return NULL;
}

/* ---- labels ---- */
XPC_EXPORT const char *xpc_exit_reason_get_label(int reason)
{
	static const char *const labels[] = { "XPC_EXIT_REASON_RESERVED", "XPC_EXIT_REASON_UNKNOWN_IPC", "XPC_EXIT_REASON_EXTENSION_CHECK_IN_TIMEOUT", "XPC_EXIT_REASON_SIGTERM_TIMEOUT",
	    "XPC_EXIT_REASON_ABANDONED", "XPC_EXIT_REASON_SANDBOX_FILTERED_IPC", "XPC_EXIT_REASON_FAST_LOGOUT", "XPC_EXIT_REASON_UNMANAGED", "XPC_EXIT_REASON_FAULT" };
	return reason >= 1 && reason <= 9 ? labels[reason - 1] : NULL;
}
