// SPDX-License-Identifier: BSD-2-Clause
// The names that were stubs: run with Apple's libxpc and with ours, the output must be identical (test/run-mac.sh).
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <launch.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <mach/mach.h>
#include <sys/mman.h>

extern char *xpc_strerror(int);
extern double xpc_date_get_value_absolute(xpc_object_t);
extern xpc_object_t xpc_string_create_no_copy(const char *);
extern int xpc_endpoint_compare(xpc_object_t, xpc_object_t);
extern bool _xpc_runtime_is_app_sandboxed(void);
extern bool xpc_dictionary_expects_reply(xpc_object_t);
extern void xpc_dictionary_send_reply(xpc_object_t);
extern char *xpc_connection_copy_invalidation_reason(xpc_connection_t);
extern xpc_endpoint_t xpc_endpoint_create(xpc_connection_t);
extern void xpc_transaction_begin(void), xpc_transaction_end(void);
extern void xpc_transaction_exit_clean(void), xpc_transaction_interrupt_clean_exit(void);
extern void xpc_transactions_enable(void);
extern int xpc_transaction_try_exit_clean(void);
extern void *os_transaction_create(const char *);
extern char *os_transaction_copy_description(void *);
extern const char *os_transaction_get_description(void *);
extern uint64_t os_transaction_get_timestamp(void *);
extern int os_transaction_needs_more_time(void);
extern xpc_object_t xpc_mach_send_create_with_disposition(mach_port_t, int);
extern xpc_object_t xpc_shmem_create_readonly(void *, size_t);
extern mach_port_t xpc_mach_send_copy_right(xpc_object_t);
extern void xpc_connection_send_notification(xpc_connection_t, xpc_object_t);
extern void *vproc_transaction_begin(void *);
extern void vproc_transaction_end(void *, void *);
extern void *vproc_standby_begin(void *);
extern void vproc_standby_end(void *, void *);
extern launch_data_t launch_data_new_errno(int);
extern bool launch_data_set_errno(launch_data_t, int);
extern int launch_get_fd(void);
extern size_t launch_data_pack(launch_data_t, void *, size_t, int *, size_t *);
extern launch_data_t launch_data_unpack(void *, size_t, int *, size_t, size_t *, size_t *);

#define WAIT(s) (dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0)

static void child(const char *what, void (^body)(void));
static void strerrors(void)
{
	for (int i = -2; i < 200; i++) printf("strerror %d: %s\n", i, xpc_strerror(i));
}

static void values(void)
{
	mach_port_t rp;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &rp);
	xpc_object_t ms = xpc_mach_send_create_with_disposition(rp, 0x14);
	mach_port_t cp = xpc_mach_send_copy_right(ms);
	printf("mach_send made from a receive right: copy right valid %d\n", cp != MACH_PORT_NULL && cp != MACH_PORT_DEAD);
	mach_port_t sp = MACH_PORT_NULL; mach_port_type_t ty = 0;
	mach_port_insert_right(mach_task_self(), rp, rp, MACH_MSG_TYPE_MAKE_SEND); mach_port_type(mach_task_self(), rp, &ty);
	xpc_object_t ms2 = xpc_mach_send_create_with_disposition(rp, 0x13);
	printf("copy-disposition right valid %d\n", xpc_mach_send_copy_right(ms2) != MACH_PORT_NULL);
	xpc_object_t ms3 = xpc_mach_send_create_with_disposition(0x12345, 0x13);
	printf("a bad name gives dead %d\n", xpc_mach_send_copy_right(ms3) == MACH_PORT_DEAD || xpc_mach_send_copy_right(ms3) == MACH_PORT_NULL);
	child("invalid disposition", ^{ xpc_mach_send_create_with_disposition(rp, 0x99); });
	size_t pg = 16384; char *buf = mmap(NULL, pg, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0); strcpy(buf, "readonly text");
	xpc_object_t sh = xpc_shmem_create_readonly(buf, pg);
	void *map = NULL; size_t n = xpc_shmem_map(sh, &map);
	printf("readonly shmem: mapped %d size ok %d text '%s'\n", map != NULL, n == pg, map ? (char *)map : "");
	child("write to the readonly shmem", ^{ ((char *)map)[0] = 'X'; printf("write worked\n"); fflush(stdout); });
	xpc_object_t d = xpc_date_create(1700000000000000000);
	printf("date absolute %.3f value %lld\n", xpc_date_get_value_absolute(d), xpc_date_get_value(d));
	printf("absolute of a non-date %.1f\n", xpc_date_get_value_absolute(xpc_string_create("x")));
	static const char text[] = "no copy";
	xpc_object_t s = xpc_string_create_no_copy(text);
	printf("no_copy: '%s' len %zu same pointer %d\n", xpc_string_get_string_ptr(s), xpc_string_get_length(s), xpc_string_get_string_ptr(s) == text);
	xpc_object_t copy = xpc_copy(s);
	printf("copy of it: '%s' equal %d\n", xpc_string_get_string_ptr(copy), xpc_equal(s, copy));
	printf("sandboxed %d\n", _xpc_runtime_is_app_sandboxed());
}

static void connections(void)
{
	dispatch_queue_t q = dispatch_queue_create("t", NULL);
	xpc_connection_t l = xpc_connection_create(NULL, q);
	dispatch_semaphore_t got = dispatch_semaphore_create(0);
	xpc_connection_set_event_handler(l, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
			int n = xpc_dictionary_get_int64(m, "n");
			printf("server: n %d expects_reply %d\n", n, xpc_dictionary_expects_reply(m));
			printf("server: a fresh dictionary expects_reply %d\n", xpc_dictionary_expects_reply(xpc_dictionary_create(NULL, NULL, 0)));
			if (n == 1) {
				xpc_object_t r = xpc_dictionary_create_reply(m);
				printf("server: the reply expects_reply %d\n", xpc_dictionary_expects_reply(r));
				printf("server: the request still expects_reply %d\n", xpc_dictionary_expects_reply(m));
				xpc_dictionary_set_string(r, "answer", "via send_reply");
				xpc_dictionary_send_reply(r);
				xpc_release(r);
			} else if (n == 2) {
				xpc_object_t r = xpc_dictionary_create_reply(m);
				xpc_dictionary_set_string(r, "answer", "via send_message");
				xpc_connection_send_message(xpc_dictionary_get_remote_connection(m), r);
				xpc_release(r);
			}
			dispatch_semaphore_signal(got);
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(l);
	xpc_endpoint_t ep = xpc_endpoint_create(l), ep2 = xpc_endpoint_create(l);
	printf("endpoint compare same %d\n", xpc_endpoint_compare(ep, ep));
	int c = xpc_endpoint_compare(ep, ep2);
	printf("endpoint compare of two %d (%d)\n", c, xpc_endpoint_compare(ep2, ep) == -c);
	xpc_connection_t c1 = xpc_connection_create_from_endpoint(ep);
	xpc_connection_set_event_handler(c1, ^(xpc_object_t e) { });
	xpc_connection_resume(c1);
	for (int n = 1; n <= 3; n++) {
		xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_int64(m, "n", n);
		if (n == 3) xpc_connection_send_message(c1, m);
		else {
			xpc_object_t r = xpc_connection_send_message_with_reply_sync(c1, m);
			printf("client: reply %s\n", xpc_get_type(r) == XPC_TYPE_DICTIONARY ? xpc_dictionary_get_string(r, "answer") : "(error)");
		}
		xpc_release(m);
		WAIT(got);
	}
	{ xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_int64(m, "n", 4); xpc_connection_send_notification(c1, m); xpc_release(m); WAIT(got); }
	char *why = xpc_connection_copy_invalidation_reason(c1);
	printf("reason before cancel: %s\n", why ? why : "(null)");
	dispatch_semaphore_t inv = dispatch_semaphore_create(0);
	xpc_connection_set_event_handler(c1, ^(xpc_object_t e) { if (e == XPC_ERROR_CONNECTION_INVALID) dispatch_semaphore_signal(inv); });
	xpc_connection_cancel(c1);
	WAIT(inv);
	why = xpc_connection_copy_invalidation_reason(c1);
	printf("reason after cancel: %s\n", why ? why : "(null)");
	free(why);

	xpc_connection_t nx = xpc_connection_create_mach_service("org.pearos.no-such-service", q, 0);
	dispatch_semaphore_t inv2 = dispatch_semaphore_create(0);
	xpc_connection_set_event_handler(nx, ^(xpc_object_t e) { if (e == XPC_ERROR_CONNECTION_INVALID) dispatch_semaphore_signal(inv2); });
	xpc_connection_resume(nx);
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_connection_send_message(nx, m);
	printf("invalid arrived %d\n", WAIT(inv2));
	why = xpc_connection_copy_invalidation_reason(nx);
	printf("reason of a missing service: %s\n", why ? why : "(null)");
	free(why);
}

// each case in a child: a transaction decides whether the process may end
static void child(const char *what, void (^body)(void))
{
	fflush(stdout);
	pid_t p = fork();
	if (!p) { body(); printf("%s: still running at the end\n", what); fflush(stdout); _exit(7); }
	int st = 0; waitpid(p, &st, 0);
	if (WIFEXITED(st)) printf("%s: exit %d\n", what, WEXITSTATUS(st)); else printf("%s: crashed\n", what);
}

static void transactions(void)
{
	child("exit_clean without a transaction", ^{ xpc_transaction_exit_clean(); });
	child("exit_clean with one open", ^{ xpc_transactions_enable(); xpc_transaction_begin(); xpc_transaction_exit_clean(); printf("after exit_clean\n"); fflush(stdout); xpc_transaction_end(); });
	child("exit_clean with one open, not enabled", ^{ xpc_transaction_begin(); xpc_transaction_exit_clean(); printf("after exit_clean\n"); fflush(stdout); xpc_transaction_end(); });
	child("exit_clean, interrupted", ^{ xpc_transactions_enable(); xpc_transaction_begin(); xpc_transaction_exit_clean(); xpc_transaction_interrupt_clean_exit(); xpc_transaction_end(); });
	child("try_exit_clean with one open", ^{ xpc_transaction_begin(); printf("try returned %d\n", xpc_transaction_try_exit_clean()); fflush(stdout); xpc_transaction_end(); });
	child("try_exit_clean with none", ^{ xpc_transaction_try_exit_clean(); });
	child("os_transaction held", ^{
		xpc_transactions_enable();
		void *t = os_transaction_create("org.pearos.test");
		xpc_transaction_exit_clean();
		printf("held, description '%s'\n", os_transaction_get_description(t)); fflush(stdout);
		os_release(t);
	});
	void *t = os_transaction_create("a description");
	char *d = os_transaction_copy_description(t);
	uint64_t ts = os_transaction_get_timestamp(t);
	printf("description '%s' '%s' timestamp set %d needs_more_time %d\n", os_transaction_get_description(t), d, ts != 0, os_transaction_needs_more_time());
	free(d);
	child("vproc transaction held", ^{
		xpc_transactions_enable();
		void *h = vproc_transaction_begin(NULL);
		printf("handle set %d\n", h != NULL);
		xpc_transaction_exit_clean();
		printf("held\n"); fflush(stdout);
		vproc_transaction_end(NULL, h);
	});
	printf("standby handle set %d\n", vproc_standby_begin(NULL) != NULL);
	child("over-end", ^{ xpc_transaction_end(); });
}

// launch_data: the old API, now objects of libxpc
static char *keys[8]; static int nkeys;
static void iter(launch_data_t v, const char *k, void *ctx) { static char buf[8][64]; snprintf(buf[nkeys], 64, "%s type %d", k, launch_data_get_type(v)); keys[nkeys] = buf[nkeys]; nkeys++; }
static int cmp(const void *a, const void *b) { return strcmp(*(char **)a, *(char **)b); }
static void launchdata(void)
{
	launch_data_t i = launch_data_new_integer(-5), b = launch_data_new_bool(true), r = launch_data_new_real(2.5), s = launch_data_new_string("pear");
	launch_data_t o = launch_data_new_opaque("abc", 3), e = launch_data_new_errno(13);
	printf("types %d %d %d %d %d %d\n", launch_data_get_type(i), launch_data_get_type(b), launch_data_get_type(r), launch_data_get_type(s), launch_data_get_type(o), launch_data_get_type(e));
	printf("values %lld %d %.1f %s %zu %.3s errno %d\n", launch_data_get_integer(i), launch_data_get_bool(b), launch_data_get_real(r), launch_data_get_string(s), launch_data_get_opaque_size(o), (char *)launch_data_get_opaque(o), launch_data_get_errno(e));
	child("set_integer", ^{ launch_data_set_integer(i, 77); printf("now %lld\n", launch_data_get_integer(i)); fflush(stdout); });
	child("set_bool", ^{ launch_data_set_bool(b, false); printf("now %d\n", launch_data_get_bool(b)); fflush(stdout); });
	child("set_real", ^{ launch_data_set_real(r, -1.25); printf("now %.2f\n", launch_data_get_real(r)); fflush(stdout); });
	child("set_string", ^{ launch_data_set_string(s, "bsd"); printf("now %s\n", launch_data_get_string(s)); fflush(stdout); });
	child("set_opaque", ^{ launch_data_set_opaque(o, "wxyz", 4); printf("now %zu\n", launch_data_get_opaque_size(o)); fflush(stdout); });
	child("set_errno", ^{ launch_data_set_errno(e, 5); printf("now %d\n", launch_data_get_errno(e)); fflush(stdout); });
	child("set_integer same value", ^{ launch_data_t x = launch_data_new_integer(5); launch_data_set_integer(x, 5); printf("now %lld\n", launch_data_get_integer(x)); fflush(stdout); });
	child("set_integer on zero", ^{ launch_data_t x = launch_data_alloc(LAUNCH_DATA_INTEGER); launch_data_set_integer(x, 9); printf("now %lld\n", launch_data_get_integer(x)); fflush(stdout); });
	child("set_bool true on true", ^{ launch_data_t x = launch_data_new_bool(true); launch_data_set_bool(x, true); printf("now %d\n", launch_data_get_bool(x)); fflush(stdout); });
	child("set_bool false on false", ^{ launch_data_t x = launch_data_alloc(LAUNCH_DATA_BOOL); launch_data_set_bool(x, false); printf("now %d\n", launch_data_get_bool(x)); fflush(stdout); });
	child("set_bool true on false", ^{ launch_data_t x = launch_data_alloc(LAUNCH_DATA_BOOL); launch_data_set_bool(x, true); printf("now %d\n", launch_data_get_bool(x)); fflush(stdout); });
	child("set_errno on fresh", ^{ launch_data_t x = launch_data_alloc(LAUNCH_DATA_ERRNO); launch_data_set_errno(x, 9); printf("now %d\n", launch_data_get_errno(x)); fflush(stdout); });
	child("set_opaque on fresh", ^{ launch_data_t x = launch_data_alloc(LAUNCH_DATA_OPAQUE); launch_data_set_opaque(x, "qq", 2); printf("now %zu\n", launch_data_get_opaque_size(x)); fflush(stdout); });
	child("get_type of a fresh dictionary reply", ^{ xpc_object_t x = xpc_dictionary_create(NULL, NULL, 0); printf("type %d\n", launch_data_get_type((launch_data_t)x)); fflush(stdout); });
	child("new_fd", ^{ launch_data_t f = launch_data_new_fd(1); int fd = launch_data_get_fd(f); printf("fd type %d xpc type %s dup %d same %d\n", launch_data_get_type(f), xpc_type_get_name(xpc_get_type((xpc_object_t)f)), fd >= 0, fd == 1); xpc_object_t o = xpc_copy((xpc_object_t)f); printf("copy %s\n", xpc_type_get_name(xpc_get_type(o))); fflush(stdout); });
	child("new_machport", ^{ launch_data_t f = launch_data_new_machport(1); printf("port type %d xpc type %s get_machport %d\n", launch_data_get_type(f), xpc_type_get_name(xpc_get_type((xpc_object_t)f)), launch_data_get_machport(f)); fflush(stdout); });
	launch_data_t d = launch_data_alloc(LAUNCH_DATA_DICTIONARY), a = launch_data_alloc(LAUNCH_DATA_ARRAY);
	printf("empty: dict %zu array %zu string '%s' int %lld bool %d\n", launch_data_dict_get_count(d), launch_data_array_get_count(a), launch_data_get_string(launch_data_alloc(LAUNCH_DATA_STRING)), launch_data_get_integer(launch_data_alloc(LAUNCH_DATA_INTEGER)), launch_data_get_bool(launch_data_alloc(LAUNCH_DATA_BOOL)));
	launch_data_dict_insert(d, i, "int"); launch_data_dict_insert(d, s, "str"); launch_data_dict_insert(d, a, "arr");
	launch_data_array_set_index(a, b, 0); launch_data_array_set_index(a, r, 1);
	printf("dict %zu array %zu\n", launch_data_dict_get_count(d), launch_data_array_get_count(a));
	printf("lookup str '%s' missing %p arr[1] %.2f\n", launch_data_get_string(launch_data_dict_lookup(d, "str")), (void *)launch_data_dict_lookup(d, "nope"), launch_data_get_real(launch_data_array_get_index(a, 1)));
	launch_data_dict_iterate(d, iter, NULL);
	qsort(keys, nkeys, sizeof *keys, cmp);
	for (int k = 0; k < nkeys; k++) printf("  iterate: %s\n", keys[k]);
	launch_data_dict_remove(d, "int");
	printf("after remove %zu\n", launch_data_dict_get_count(d));
	launch_data_t c = launch_data_copy(d);
	printf("copy type %d count %zu\n", launch_data_get_type(c), launch_data_dict_get_count(c));
	launch_data_dict_insert(d, launch_data_new_integer(1), "later");
	printf("copy after a later insert: %zu, original %zu\n", launch_data_dict_get_count(c), launch_data_dict_get_count(d));
	launch_data_free(c);
	{ char buf[256]; int fds[4]; size_t nf = 4, off = 0, fo = 0;
	  printf("pack %zu unpack %p get_fd %d\n", launch_data_pack(launch_data_new_integer(5), buf, sizeof buf, fds, &nf), (void *)launch_data_unpack(buf, sizeof buf, NULL, 0, &off, &fo), launch_get_fd()); }
	child("alloc fd", ^{ launch_data_t x = launch_data_alloc(LAUNCH_DATA_FD); printf("fd alloc %p\n", (void *)(x != NULL)); fflush(stdout); });
	child("alloc machport", ^{ launch_data_t x = launch_data_alloc(LAUNCH_DATA_MACHPORT); printf("port alloc %p\n", (void *)(x != NULL)); fflush(stdout); });
	child("get_string of an integer", ^{ launch_data_t x = launch_data_new_integer(3); printf("string %p integer-of-string %lld\n", (void *)launch_data_get_string(x), launch_data_get_integer(launch_data_new_string("x"))); fflush(stdout); });
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	const char *which = argc > 1 ? argv[1] : "all";
	if (!strcmp(which, "all") || !strcmp(which, "strerror")) strerrors();
	if (!strcmp(which, "all") || !strcmp(which, "values")) values();
	if (!strcmp(which, "all") || !strcmp(which, "connections")) connections();
	if (!strcmp(which, "all") || !strcmp(which, "transactions")) transactions();
	if (!strcmp(which, "all") || !strcmp(which, "launch")) launchdata();
	return 0;
}
