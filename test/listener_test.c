// SPDX-License-Identifier: BSD-2-Clause
// xpc_connection_create_listener, _xpc_connection_create_internal_listener, _xpc_connection_set_event_handler_f and _xpc_bs_main: Apple's and ours print the same
// (test/run-mac.sh).  Each case runs in a forked child.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern xpc_connection_t xpc_connection_create_listener(const char *name, dispatch_queue_t q);
extern xpc_connection_t _xpc_connection_create_internal_listener(const char *name, dispatch_queue_t q);
extern void _xpc_connection_set_event_handler_f(xpc_connection_t c, void (*f)(xpc_object_t));
extern void xpc_bs_main(void);
extern void xpc_connection_set_instance(xpc_connection_t, const unsigned char *);
extern void xpc_connection_set_target_uid(xpc_connection_t, uid_t);
extern char *xpc_copy_clean_description(xpc_object_t);

static void child(const char *what, void (^body)(void))
{
	printf("%s: ", what); fflush(stdout);
	pid_t p = fork();
	if (!p) { alarm(8); body(); fflush(stdout); _exit(0); }
	int st = 0; waitpid(p, &st, 0);
	if (WIFSIGNALED(st)) printf("crashed (signal %d)\n", WTERMSIG(st)); else if (WEXITSTATUS(st)) printf("exit %d\n", WEXITSTATUS(st));
}
static void describe(const char *what, xpc_connection_t c)
{
	const char *n = xpc_connection_get_name(c);
	printf("%s: name %s, pid %s, euid %u, egid %u\n", what, n ? n : "(null)", xpc_connection_get_pid(c) == getpid() ? "ours" : xpc_connection_get_pid(c) == 0 ? "0" : "other", xpc_connection_get_euid(c), xpc_connection_get_egid(c));
}
static dispatch_semaphore_t sem;
static void handler_f(xpc_object_t e)
{
	if (xpc_get_type(e) == XPC_TYPE_ERROR) printf("  f: error %s\n", e == XPC_ERROR_CONNECTION_INVALID ? "invalid" : e == XPC_ERROR_CONNECTION_INTERRUPTED ? "interrupted" : "other");
	else if (xpc_get_type(e) == XPC_TYPE_CONNECTION) { printf("  f: a peer\n"); xpc_connection_set_event_handler(e, ^(xpc_object_t m) { if (xpc_get_type(m) == XPC_TYPE_DICTIONARY) { printf("  f: peer got a message, n = %lld\n", xpc_dictionary_get_int64(m, "n")); xpc_object_t r = xpc_dictionary_create_reply(m); xpc_dictionary_set_int64(r, "n", xpc_dictionary_get_int64(m, "n") + 1); xpc_connection_send_message(xpc_dictionary_get_remote_connection(m), r); } }); xpc_connection_resume(e); }
	else printf("  f: other event\n");
	fflush(stdout);
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	dispatch_queue_t q = dispatch_queue_create("t", NULL);
	sem = dispatch_semaphore_create(0);
	printf("-- create\n");
	child("create_listener description", ^{ xpc_connection_t c = xpc_connection_create_listener("org.pearos.nonexistent.listener", q); printf("type %s\n", xpc_type_get_name(xpc_get_type(c))); describe("  listener", c); });
	child("create_mach_service(listener) description", ^{ xpc_connection_t c = xpc_connection_create_mach_service("org.pearos.nonexistent.listener", q, XPC_CONNECTION_MACH_SERVICE_LISTENER); describe("  mach service", c); });
	child("internal listener description", ^{ xpc_connection_t c = _xpc_connection_create_internal_listener("org.pearos.nonexistent.listener", q); describe("  internal", c); });
	child("create(name) description", ^{ xpc_connection_t c = xpc_connection_create("org.pearos.nonexistent.listener", q); describe("  client", c); });
	child("create_listener with a NULL queue", ^{ xpc_connection_t c = xpc_connection_create_listener("org.pearos.nonexistent.listener", NULL); describe("  no queue", c); });
	child("set_instance on a listener", ^{ xpc_connection_t c = xpc_connection_create_listener("org.pearos.nonexistent.listener", q); unsigned char u[16] = {1}; xpc_connection_set_instance(c, u); printf("  survived\n"); });
	child("set_target_uid on a listener", ^{ xpc_connection_t c = xpc_connection_create_listener("org.pearos.nonexistent.listener", q); xpc_connection_set_target_uid(c, 501); printf("  survived\n"); });
	child("set_target_uid on a mach service listener", ^{ xpc_connection_t c = xpc_connection_create_mach_service("org.pearos.nonexistent.listener", q, XPC_CONNECTION_MACH_SERVICE_LISTENER); xpc_connection_set_target_uid(c, 501); printf("  survived\n"); });
	child("set_target_uid on a mach service client", ^{ xpc_connection_t c = xpc_connection_create_mach_service("org.pearos.nonexistent.listener", q, 0); xpc_connection_set_target_uid(c, 501); printf("  survived\n"); });
	child("set_target_uid on create(name)", ^{ xpc_connection_t c = xpc_connection_create("org.pearos.nonexistent.listener", q); xpc_connection_set_target_uid(c, 501); printf("  survived\n"); });
	child("set_target_uid on an anonymous listener", ^{ xpc_connection_t c = xpc_connection_create(NULL, q); xpc_connection_set_target_uid(c, 501); printf("  survived\n"); });
	child("set_target_uid on an internal listener", ^{ xpc_connection_t c = _xpc_connection_create_internal_listener("org.pearos.nonexistent.listener", q); xpc_connection_set_target_uid(c, 501); printf("  survived\n"); });
	child("get_pid of a client and a mach service client", ^{ xpc_connection_t c = xpc_connection_create("x.y", q), d = xpc_connection_create_mach_service("x.y", q, 0); printf("  pids %d %d euid %u %u asid %u %u\n", xpc_connection_get_pid(c), xpc_connection_get_pid(d), xpc_connection_get_euid(c), xpc_connection_get_euid(d), xpc_connection_get_asid(c), xpc_connection_get_asid(d)); });
	child("get_pid of a listener", ^{ xpc_connection_t c = xpc_connection_create_listener("org.pearos.nonexistent.listener", q); printf("  pid is ours %d euid %d\n", xpc_connection_get_pid(c) == getpid(), xpc_connection_get_euid(c) == geteuid()); });
	printf("-- activation (no such service in launchd)\n");
	for (int k = 0; k < 3; k++) {
		const char *kinds[] = { "create_listener", "create_mach_service(listener)", "internal listener" };
		child(kinds[k], ^{
			xpc_connection_t c = k == 0 ? xpc_connection_create_listener("org.pearos.nonexistent.listener", q) : k == 1 ? xpc_connection_create_mach_service("org.pearos.nonexistent.listener", q, XPC_CONNECTION_MACH_SERVICE_LISTENER) : _xpc_connection_create_internal_listener("org.pearos.nonexistent.listener", q);
			xpc_connection_set_event_handler(c, ^(xpc_object_t e) { printf("  block: %s\n", xpc_get_type(e) == XPC_TYPE_ERROR ? (e == XPC_ERROR_CONNECTION_INVALID ? "invalid" : "other error") : "event"); fflush(stdout); dispatch_semaphore_signal(sem); });
			xpc_connection_activate(c);
			if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC))) printf("  no event\n");
			char *r = xpc_connection_copy_invalidation_reason(c); printf("  reason: %s\n", r ? r : "(none)"); free(r);
		});
	}
	printf("-- _xpc_connection_set_event_handler_f\n");
	child("_f handler of an anonymous listener, one message", ^{
		xpc_connection_t l = xpc_connection_create(NULL, q);
		_xpc_connection_set_event_handler_f(l, handler_f);
		xpc_connection_activate(l);
		xpc_connection_t c = xpc_connection_create_from_endpoint(xpc_endpoint_create(l));
		xpc_connection_set_event_handler(c, ^(xpc_object_t e) {});
		xpc_connection_resume(c);
		xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_int64(m, "n", 41);
		xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, m);
		printf("  reply n = %lld\n", xpc_dictionary_get_int64(r, "n"));
		xpc_connection_cancel(l); sleep(1);	// the invalid event is delivered on a queue: 200 ms was not always enough on a loaded CI runner
	});
	child("_f twice, the second one wins", ^{
		xpc_connection_t l = xpc_connection_create(NULL, q);
		_xpc_connection_set_event_handler_f(l, handler_f);
		xpc_connection_set_event_handler(l, ^(xpc_object_t e) { if (xpc_get_type(e) == XPC_TYPE_ERROR) printf("  block: error\n"); else printf("  block: peer\n"); });
		_xpc_connection_set_event_handler_f(l, handler_f);
		xpc_connection_activate(l);
		xpc_connection_cancel(l); sleep(1);	// the invalid event is delivered on a queue: 200 ms was not always enough on a loaded CI runner
	});
	child("_f after activation", ^{ xpc_connection_t l = xpc_connection_create(NULL, q); xpc_connection_set_event_handler(l, ^(xpc_object_t e) {}); xpc_connection_activate(l); _xpc_connection_set_event_handler_f(l, handler_f); printf("  survived\n"); });
	child("block handler after activation", ^{ xpc_connection_t l = xpc_connection_create(NULL, q); xpc_connection_set_event_handler(l, ^(xpc_object_t e) {}); xpc_connection_activate(l); xpc_connection_set_event_handler(l, ^(xpc_object_t e) {}); printf("  survived\n"); });
	child("_f on a cancelled connection", ^{ xpc_connection_t l = xpc_connection_create(NULL, q); xpc_connection_set_event_handler(l, ^(xpc_object_t e) {}); xpc_connection_cancel(l); _xpc_connection_set_event_handler_f(l, handler_f); printf("  survived\n"); });
	printf("-- _xpc_bs_main\n");
	child("xpc_bs_main in a process that is no XPC service", ^{ xpc_bs_main(); printf("  returned\n"); });
	return 0;
}
