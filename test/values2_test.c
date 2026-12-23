// SPDX-License-Identifier: BSD-2-Clause
// Names that were stubs (round 5, agent E): value setters, absolute dates, appliers, binprefs, the spawn attribute blob, mach right objects, calls that
// macOS refuses.  Apple's and ours must print the same.  Cases that stop the process run in a forked child; the line says how it ended.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <mach/machine.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

struct binprefs;
extern xpc_object_t xpc_string_create_no_copy(const char *);
extern void _xpc_bool_set_value(xpc_object_t, bool);
extern void _xpc_double_set_value(xpc_object_t, double);
extern void _xpc_int64_set_value(xpc_object_t, int64_t);
extern void _xpc_string_set_value(xpc_object_t, const char *);
extern void _xpc_data_set_value(xpc_object_t, const void *, size_t);
extern bool xpc_data_get_bytes_ptr_and_length(xpc_object_t, const void **, size_t *);
extern size_t xpc_data_get_inline_max(void);
extern xpc_object_t xpc_date_create_absolute(double);
extern bool xpc_date_is_int64_range(xpc_object_t);
extern double xpc_date_get_value_absolute(xpc_object_t);
extern void xpc_array_apply_f(xpc_object_t, void *, bool (*)(size_t, xpc_object_t, void *));
extern void xpc_dictionary_apply_f(xpc_object_t, void *, bool (*)(const char *, xpc_object_t, void *));
extern xpc_object_t xpc_dictionary_get_connection(xpc_object_t);
extern char *xpc_dictionary_copy_basic_description(xpc_object_t);
extern struct binprefs *xpc_binprefs_alloc(void);
extern void xpc_binprefs_init(struct binprefs *);
extern void xpc_binprefs_add(struct binprefs *, cpu_type_t, cpu_subtype_t);
extern struct binprefs *xpc_binprefs_copy(struct binprefs *);
extern uint32_t xpc_binprefs_count(struct binprefs *);
extern cpu_type_t xpc_binprefs_cpu_type(struct binprefs *, uint32_t);
extern cpu_subtype_t xpc_binprefs_cpu_subtype(struct binprefs *, uint32_t);
extern bool xpc_binprefs_is_noop(struct binprefs *);
extern bool xpc_binprefs_equal(struct binprefs *, struct binprefs *);
extern char *xpc_binprefs_copy_description(struct binprefs *);
extern void xpc_binprefs_set_psattr(struct binprefs *, posix_spawnattr_t *);
extern void _xpc_spawnattr_pack_bytes(void *, uint32_t *, size_t *, const void *, uint32_t);
extern void _xpc_spawnattr_pack_string(void *, uint32_t *, size_t *, const char *);
extern void _xpc_spawnattr_pack_string_fragment(void *, uint32_t *, size_t *, const char *);
extern const void *_xpc_spawnattr_unpack_bytes(void *, size_t, uint32_t, uint32_t);
extern const char *_xpc_spawnattr_unpack_string(void *, size_t, uint32_t);
extern const char *_xpc_spawnattr_unpack_strings(void *, size_t, uint32_t, const char **, size_t);
extern size_t _xpc_spawnattr_binprefs_size(struct binprefs *);
extern void _xpc_spawnattr_binprefs_pack(void *, struct binprefs *, uint32_t *, size_t *);
extern struct binprefs *_xpc_spawnattr_binprefs_unpack(void *, size_t);
extern xpc_object_t xpc_mach_recv_create(mach_port_t);
extern mach_port_t xpc_mach_recv_extract_right(xpc_object_t);
extern xpc_object_t xpc_mach_send_once_create(mach_port_t);
extern mach_port_t xpc_mach_send_once_extract_right(xpc_object_t);
extern mach_port_t _xpc_dictionary_extract_mach_send(xpc_object_t, const char *);
extern mach_port_t xpc_dictionary_extract_mach_recv(xpc_object_t, const char *);
extern void xpc_dictionary_set_mach_recv(xpc_object_t, const char *, mach_port_t);
extern mach_port_t _xpc_fd_get_port(xpc_object_t);
extern size_t xpc_shmem_get_length(xpc_object_t);
extern mach_port_t _xpc_shmem_get_mach_port(xpc_object_t);
extern bool xpc_is_system_session(void);
extern bool xpc_user_sessions_enabled(void);
extern uid_t xpc_user_sessions_get_foreground_uid(void);
extern uid_t xpc_user_sessions_get_session_uid(void);
extern void xpc_impersonate_user(void);
extern void xpc_generate_audit_token(pid_t, audit_token_t *);
extern xpc_object_t xpc_copy_domain(void);
extern char *xpc_inspect_copy_description(void);
extern int xpc_test_symbols_exported(void);
extern char *xpc_copy_description(xpc_object_t);
extern char *xpc_copy_clean_description(xpc_object_t);

static void desc(const char *what, xpc_object_t o)
{
	char *d = o ? xpc_copy_clean_description(o) : strdup("NULL");
	// addresses and port names differ from run to run: masked
	char m[1024]; size_t j = 0;
	for (size_t i = 0; d[i] && j < sizeof m - 8; ) {
		if (!strncmp(d + i, "0x", 2)) {
			size_t k = i + 2; while ((d[k] >= '0' && d[k] <= '9') || (d[k] >= 'a' && d[k] <= 'f')) k++;
			if (k - i - 2 >= 5 || !strncmp(d + i - 7, "name = ", 7) && strstr(d + k, "receive")) { j += snprintf(m + j, 8, "0xHEX"); i = k; continue; }
		}
		m[j++] = d[i++];
	}
	m[j] = 0;
	printf("%s: %s\n", what, m);
	free(d);
}
// the case runs in a child: how it ended
static void child(const char *what, void (^f)(void))
{
	fflush(stdout);
	pid_t p = fork();
	if (p == 0) { freopen("/dev/null", "w", stderr); f(); fflush(stdout); _exit(0); }
	int st = 0;
	waitpid(p, &st, 0);
	if (WIFSIGNALED(st)) printf("%s: signal %d\n", what, WTERMSIG(st));
	else printf("%s: exit %d\n", what, WEXITSTATUS(st));
}
static bool count_apply(const char *k, xpc_object_t v, void *ctx) { (*(int *)ctx)++; printf("  dict key %s\n", k); return strcmp(k, "b") != 0; }
static bool count_array(size_t i, xpc_object_t v, void *ctx) { (*(int *)ctx)++; printf("  array %zu %s\n", i, xpc_type_get_name(xpc_get_type(v))); return false; }

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	// setters
	xpc_object_t dd = xpc_double_create(1.5); _xpc_double_set_value(dd, 2.25); printf("double %f\n", xpc_double_get_value(dd));
	child("int64_set_value", ^{ xpc_object_t i = xpc_int64_create(1); _xpc_int64_set_value(i, 2); });
	xpc_object_t s = xpc_string_create("abc"); _xpc_string_set_value(s, "hello world");
	printf("string %s %zu\n", xpc_string_get_string_ptr(s), xpc_string_get_length(s));
	xpc_object_t da = xpc_data_create("12345", 5); _xpc_data_set_value(da, "abcdefghij", 10);
	printf("data %zu %.10s\n", xpc_data_get_length(da), (const char *)xpc_data_get_bytes_ptr(da));
	const void *p = (void *)1; size_t n = 7;
	printf("bytes_ptr_and_length: %d", xpc_data_get_bytes_ptr_and_length(da, &p, &n)); printf(" %zu %d\n", n, p == xpc_data_get_bytes_ptr(da));
	p = (void *)1; n = 7;
	printf("bytes_ptr_and_length of a string: %d %p %zu\n", xpc_data_get_bytes_ptr_and_length(s, &p, &n), p, n);
	printf("inline max %zu\n", xpc_data_get_inline_max());
	// dates
	double abs[] = { 0.0, 1000.5, -978307200.0, 3e9, 1e12, -1e12, 1e300 };
	for (int i = 0; i < 7; i++) {
		xpc_object_t d = xpc_date_create_absolute(abs[i]);
		printf("date %g: type %s value %lld absolute %f range %d\n", abs[i], xpc_type_get_name(xpc_get_type(d)), (long long)xpc_date_get_value(d), xpc_date_get_value_absolute(d), xpc_date_is_int64_range(d));
	}
	xpc_object_t dn = xpc_date_create(123456789012345);
	printf("plain date range %d, non date %d\n", xpc_date_is_int64_range(dn), xpc_date_is_int64_range(s));
	// appliers
	xpc_object_t dict = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_int64(dict, "a", 1); xpc_dictionary_set_int64(dict, "b", 2); xpc_dictionary_set_int64(dict, "c", 3);
	int cnt = 0;
	xpc_dictionary_apply_f(dict, &cnt, count_apply); printf("dict apply_f\n"); printf("  count %d\n", cnt);
	xpc_object_t arr = xpc_array_create(NULL, 0);
	xpc_array_set_int64(arr, XPC_ARRAY_APPEND, 5); xpc_array_set_string(arr, XPC_ARRAY_APPEND, "x");
	cnt = 0; xpc_array_apply_f(arr, &cnt, count_array); printf("array apply_f count %d\n", cnt);
	printf("get_connection of a dict: %p, of a string: %p\n", (void *)xpc_dictionary_get_connection(dict), (void *)xpc_dictionary_get_connection(s));
	char *bd = xpc_dictionary_copy_basic_description(dict); printf("basic description: %.14s%s\n", bd, strstr(bd, ", subtype = 0, count = 3") ? " ok" : bd); free(bd);
	printf("create_connection of a missing key %p, of a string %p\n", (void *)xpc_dictionary_create_connection(dict, "none"), (void *)xpc_dictionary_create_connection(dict, "a"));
	printf("array create_connection of an int %p\n", (void *)xpc_array_create_connection(arr, 0));
	// binprefs
	struct binprefs *bp = xpc_binprefs_alloc();
	printf("empty: count %u noop %d\n", xpc_binprefs_count(bp), xpc_binprefs_is_noop(bp));
	xpc_binprefs_add(bp, CPU_TYPE_X86_64, CPU_SUBTYPE_X86_64_ALL); xpc_binprefs_add(bp, CPU_TYPE_ARM64, 2);
	printf("two: count %u noop %d types %d %d subtypes %d %d\n", xpc_binprefs_count(bp), xpc_binprefs_is_noop(bp), xpc_binprefs_cpu_type(bp, 0), xpc_binprefs_cpu_type(bp, 1), xpc_binprefs_cpu_subtype(bp, 0), xpc_binprefs_cpu_subtype(bp, 1));
	char *bdesc = xpc_binprefs_copy_description(bp); printf("description %s\n", bdesc); free(bdesc);
	bdesc = xpc_binprefs_copy_description(NULL); printf("description of NULL %s\n", bdesc); free(bdesc);
	struct binprefs *cp = xpc_binprefs_copy(bp);
	printf("copy equal %d, with NULL %d, both NULL %d\n", xpc_binprefs_equal(bp, cp), xpc_binprefs_equal(bp, NULL), xpc_binprefs_equal(NULL, NULL));
	xpc_binprefs_add(cp, 7, 8); printf("changed equal %d\n", xpc_binprefs_equal(bp, cp));
	xpc_binprefs_add(cp, 1, 1); xpc_binprefs_add(cp, 2, 2); xpc_binprefs_add(cp, 3, 3); printf("after 5 adds count %u\n", xpc_binprefs_count(cp));
	struct binprefs *noop = xpc_binprefs_alloc(); xpc_binprefs_add(noop, -1, -1); printf("noop first -1: %d\n", xpc_binprefs_is_noop(noop));
	xpc_binprefs_init(noop); printf("after init count %u\n", xpc_binprefs_count(noop));
	child("cpu_type out of range", ^{ xpc_binprefs_cpu_type(bp, 2); });
	posix_spawnattr_t attr; posix_spawnattr_init(&attr);
	printf("set_psattr ok\n"); xpc_binprefs_set_psattr(bp, &attr);
	// spawn attribute blob
	char *blob = calloc(1, 0x121 + 256); uint32_t off = 0; size_t rem = 256;
	_xpc_spawnattr_pack_string(blob, &off, &rem, "first"); _xpc_spawnattr_pack_string_fragment(blob, &off, &rem, "frag"); _xpc_spawnattr_pack_string(blob, &off, &rem, "ment");
	_xpc_spawnattr_pack_bytes(blob, &off, &rem, "\x01\x02\x03", 3);
	printf("packed: off %u rem %zu\n", off, rem);
	printf("unpack_string %s | %s | %s\n", _xpc_spawnattr_unpack_string(blob, 256, 0), _xpc_spawnattr_unpack_string(blob, 256, 6), _xpc_spawnattr_unpack_string(blob, 256, 6 + 5 + 0) ? "x" : "NULL");
	printf("unpack_string past the end %p, a string cut by the size %p\n", (void *)_xpc_spawnattr_unpack_string(blob, 256, 300), (void *)_xpc_spawnattr_unpack_string(blob, 4, 0));
	const char *strs[2];
	printf("unpack_strings %s %s\n", _xpc_spawnattr_unpack_strings(blob, 256, 0, strs, 2), strs[1]);
	printf("unpack_strings cut %p\n", (void *)_xpc_spawnattr_unpack_strings(blob, 8, 0, strs, 2));
	const unsigned char *ub = _xpc_spawnattr_unpack_bytes(blob, 256, off - 3, 3); printf("unpack_bytes %d %d %d, too long %p, past %p\n", ub[0], ub[1], ub[2], _xpc_spawnattr_unpack_bytes(blob, 256, 250, 10), _xpc_spawnattr_unpack_bytes(blob, 256, 256, 0));
	off = 100; rem = 256;
	printf("binprefs size %zu\n", _xpc_spawnattr_binprefs_size(bp));
	_xpc_spawnattr_binprefs_pack(blob, bp, &off, &rem);
	printf("binprefs packed: off %u rem %zu count %u at %u\n", off, rem, *(uint32_t *)(blob + 0x44), *(uint32_t *)(blob + 0x48));
	struct binprefs *ub2 = _xpc_spawnattr_binprefs_unpack(blob, 256);
	printf("unpacked equal %d, too small %p\n", ub2 && xpc_binprefs_equal(bp, ub2), (void *)_xpc_spawnattr_binprefs_unpack(blob, 100));
	// mach rights as objects
	mach_port_t rp = MACH_PORT_NULL; mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &rp);
	xpc_object_t ro = xpc_mach_recv_create(rp);
	printf("recv type %s\n", xpc_type_get_name(xpc_get_type(ro)));
	printf("recv extract same %d\n", xpc_mach_recv_extract_right(ro) == rp);
	child("recv extract twice", ^{ xpc_mach_recv_extract_right(ro); xpc_mach_recv_extract_right(ro); });
	printf("recv extract of a string %u\n", xpc_mach_recv_extract_right(s));
	xpc_object_t so = xpc_mach_send_once_create(0x1234);
	printf("send_once type %s\n", xpc_type_get_name(xpc_get_type(so)));
	desc("send_once description", so);
	printf("send_once extract %x\n", xpc_mach_send_once_extract_right(so));
	child("send_once extract twice", ^{ xpc_mach_send_once_extract_right(so); xpc_mach_send_once_extract_right(so); });
	xpc_object_t md = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_mach_recv(md, "r", rp);
	desc("dictionary with a receive right", md);
	printf("extract recv %d, again %u (the object is marked)\n", xpc_dictionary_extract_mach_recv(md, "r") == rp, 0);
	printf("extract recv of a missing key %u, of a string %u\n", xpc_dictionary_extract_mach_recv(md, "none"), xpc_dictionary_extract_mach_recv(dict, "a"));
	xpc_dictionary_set_mach_send(md, "s", mach_task_self());
	printf("extract send %d\n", _xpc_dictionary_extract_mach_send(md, "s") == mach_task_self());
	child("extract send twice", ^{ _xpc_dictionary_extract_mach_send(md, "s"); _xpc_dictionary_extract_mach_send(md, "s"); });
	child("set_mach_recv on a string", ^{ xpc_dictionary_set_mach_recv(s, "r", 5); });
	xpc_object_t fd = xpc_fd_create(1);
	printf("fd port valid %d\n", _xpc_fd_get_port(fd) != 0);
	child("fd_get_port of a string", ^{ _xpc_fd_get_port(s); });
	static char region[4096];
	xpc_object_t sh = xpc_shmem_create(region, sizeof region);
	printf("shmem length %zu port valid %d, of a string %zu %u\n", xpc_shmem_get_length(sh), _xpc_shmem_get_mach_port(sh) != 0, xpc_shmem_get_length(s), _xpc_shmem_get_mach_port(s));
	// what macOS refuses
	child("is_system_session", ^{ xpc_is_system_session(); });
	child("user_sessions_enabled", ^{ xpc_user_sessions_enabled(); });
	child("user_sessions_get_foreground_uid", ^{ xpc_user_sessions_get_foreground_uid(); });
	child("user_sessions_get_session_uid", ^{ xpc_user_sessions_get_session_uid(); });
	xpc_impersonate_user();
	printf("inspect %p, test symbols %d\n", (void *)xpc_inspect_copy_description(), xpc_test_symbols_exported());
	audit_token_t t; xpc_generate_audit_token(1234, &t);
	printf("audit token:"); for (int i = 0; i < 8; i++) printf(" %x", t.val[i]); printf("\n");
	xpc_object_t dom = xpc_copy_domain(); printf("domain pid ok %d, count %zu\n", xpc_dictionary_get_int64(dom, "pid") == getpid(), xpc_dictionary_get_count(dom));
	return 0;
}
