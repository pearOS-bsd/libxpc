// SPDX-License-Identifier: BSD-2-Clause
// The bootstrap names of libxpc (xpc_endpoint_create_bs_*, xpc_connection_*_bs_type, seal, kill ...): run with Apple's library and with ours, the
// output must be identical (test/run-mac.sh).
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <uuid/uuid.h>

extern xpc_object_t xpc_endpoint_create_bs_named(const char *, int, unsigned char *);
// xpc_endpoint_create_bs_named_user is not in the libxpc of macOS 15 (the link fails there): looked up at run time, asked on macOS 26 and later only
typedef xpc_object_t (*named_user_t)(const char *, unsigned, unsigned char *);
extern xpc_object_t xpc_endpoint_create_bs_service(const char *, const unsigned char *, unsigned char *);
extern bool xpc_endpoint_get_bs_job_handle(xpc_object_t, unsigned char *);
extern void xpc_connection_set_bs_type(xpc_connection_t, int);
extern int xpc_connection_get_bs_type(xpc_connection_t);
extern xpc_object_t xpc_connection_bs_seal_listener(xpc_connection_t);
extern void __xpc_connection_set_logging(xpc_connection_t, bool);
extern void _xpc_runtime_process_has_entered_sandbox(void);
extern void launch_extension_check_in_live_4UIKit(void);
extern void xpc_connection_kill(xpc_connection_t, int);

static void child(const char *what, void (^body)(void))
{
	fflush(stdout);
	pid_t p = fork();
	if (!p) { body(); printf("%s: still running at the end\n", what); fflush(stdout); _exit(7); }
	int st = 0; waitpid(p, &st, 0);
	if (WIFEXITED(st)) printf("%s: exit %d\n", what, WEXITSTATUS(st)); else printf("%s: crashed\n", what);
}
static void ep(const char *what, xpc_object_t e, unsigned char kind)
{
	printf("%s: %s, kind %d\n", what, e ? xpc_type_get_name(xpc_get_type(e)) : "NULL", e ? kind : -1);
}

extern char *xpc_copy_code_signing_identity_for_token(audit_token_t *);
#include <mach/mach.h>

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	unsigned char k = 99;
	const char *svc = "com.apple.system.notification_center", *none = "org.pearos.no-such-service";
	xpc_object_t e;
	e = xpc_endpoint_create_bs_named(svc, 0, &k); ep("named", e, k);
	k = 99; e = xpc_endpoint_create_bs_named(none, 0, &k); ep("named unknown", e, k);
	k = 99; e = xpc_endpoint_create_bs_named("com.apple.cfprefsd.daemon", 1, &k); ep("named privileged", e, k);
	k = 99; e = xpc_endpoint_create_bs_named(none, 1, &k); ep("named privileged unknown", e, k);
	if (__builtin_available(macOS 26.0, *)) {
		named_user_t named_user = (named_user_t)dlsym(RTLD_DEFAULT, "xpc_endpoint_create_bs_named_user");
		if (!named_user) { printf("FAIL: no xpc_endpoint_create_bs_named_user\n"); return 1; }
		k = 99; e = named_user(svc, getuid(), &k); ep("named_user", e, k);
		k = 99; e = named_user(none, getuid(), &k); ep("named_user unknown", e, k);
	}
	uuid_t u; uuid_generate(u);
	k = 99; e = xpc_endpoint_create_bs_service(none, u, &k); ep("service unknown", e, k);
	k = 99; e = xpc_endpoint_create_bs_service(none, NULL, &k); ep("service unknown, no instance", e, k);
	k = 99; e = xpc_endpoint_create_bs_named(svc, 0, &k);
	if (e) {
		uuid_t h = { 0 };
		bool r = xpc_endpoint_get_bs_job_handle(e, h);
		uuid_t z = { 0 };
		printf("job handle of the endpoint: %d, uuid %s\n", r, memcmp(h, z, 16) ? "set" : "zero");
		xpc_connection_t c = xpc_connection_create_from_endpoint(e);
		printf("connection from endpoint: bs_type %d\n", xpc_connection_get_bs_type(c));
		xpc_connection_set_bs_type(c, 2); printf("set 2: %d\n", xpc_connection_get_bs_type(c));
		xpc_connection_set_bs_type(c, 3); printf("set 3: %d\n", xpc_connection_get_bs_type(c));
		xpc_connection_set_bs_type(c, 0); printf("set 0: %d\n", xpc_connection_get_bs_type(c));
		xpc_connection_set_bs_type(c, 4 | 2); printf("set 6: %d\n", xpc_connection_get_bs_type(c));
		child("TBD on an endpoint connection", ^{ xpc_connection_set_bs_type(c, 1); });
		xpc_connection_set_event_handler(c, ^(xpc_object_t m) { });
		xpc_connection_activate(c);
		child("set on a live connection", ^{ xpc_connection_set_bs_type(c, 2); });
		xpc_connection_cancel(c);
	}
	xpc_connection_t n = xpc_connection_create_mach_service(none, NULL, 0);
	printf("named connection: bs_type %d\n", xpc_connection_get_bs_type(n));
	xpc_connection_set_bs_type(n, 1); printf("set 1: %d\n", xpc_connection_get_bs_type(n));
	child("specific on a named connection", ^{ xpc_connection_set_bs_type(n, 2); });
	child("specific 3 on a named connection", ^{ xpc_connection_set_bs_type(n, 3); });
	child("bs_type of a non-connection", ^{ xpc_connection_get_bs_type((xpc_connection_t)xpc_string_create("x")); });
	__xpc_connection_set_logging(n, false); __xpc_connection_set_logging(n, true);
	child("set_logging of a non-connection", ^{ __xpc_connection_set_logging((xpc_connection_t)xpc_string_create("x"), true); });
	xpc_connection_t a = xpc_connection_create(NULL, NULL);
	printf("anonymous listener: bs_type %d\n", xpc_connection_get_bs_type(a));
	xpc_connection_set_bs_type(a, 2); printf("set 2: %d\n", xpc_connection_get_bs_type(a));
	child("TBD on an anonymous listener", ^{ xpc_connection_set_bs_type(a, 1); });
	xpc_connection_set_event_handler(a, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
			xpc_object_t r = xpc_dictionary_create_reply(m);
			xpc_dictionary_set_string(r, "a", "reply");
			xpc_connection_send_message(peer, r);
		});
		xpc_connection_activate(peer);
	});
	xpc_object_t s = xpc_connection_bs_seal_listener(a);
	ep("sealed", s, 0);
	if (s) {
		xpc_connection_t c2 = xpc_connection_create_from_endpoint(s);
		xpc_connection_set_event_handler(c2, ^(xpc_object_t m) { });
		xpc_connection_activate(c2);
		dispatch_semaphore_t sem = dispatch_semaphore_create(0);
		xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_string(m, "q", "x");
		__block const char *got = "nothing";
		xpc_connection_send_message_with_reply(c2, m, dispatch_get_global_queue(0, 0), ^(xpc_object_t ra) {
			got = xpc_get_type(ra) == XPC_TYPE_DICTIONARY ? strdup(xpc_dictionary_get_string(ra, "a")) : "error";
			dispatch_semaphore_signal(sem);
		});
		dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 1 * NSEC_PER_SEC));
		printf("a message through the sealed endpoint, listener not activated: %s\n", got);
		xpc_connection_activate(a);
		dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
		printf("after the activation: %s\n", got);
	}
	child("seal a client", ^{ xpc_connection_bs_seal_listener(n); });
	child("seal a non-connection", ^{ xpc_connection_bs_seal_listener((xpc_connection_t)xpc_string_create("x")); });
	{
		audit_token_t t; mach_msg_type_number_t cnt = TASK_AUDIT_TOKEN_COUNT;
		task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t)&t, &cnt);
		char *id = xpc_copy_code_signing_identity_for_token(&t);
		printf("code signing identity of this process: %s\n", id ? (strncmp(id, "bs_names_test", 13) ? id : "bs_names_test...") : "NULL");
		id = xpc_copy_code_signing_identity_for_token(&t);
		t.val[5] = 1; id = xpc_copy_code_signing_identity_for_token(&t);
		printf("identity of pid 1 with the token of this process: %s\n", id ? id : "NULL");
		memset(&t, 0, sizeof t); t.val[5] = getppid(); id = xpc_copy_code_signing_identity_for_token(&t);
		printf("identity of the parent, other fields zero: %s\n", id ? id : "NULL");
		t.val[5] = 99999;
		id = xpc_copy_code_signing_identity_for_token(&t);
		printf("identity of a process that is not there: %s\n", id ? id : "NULL");
	}
	_xpc_runtime_process_has_entered_sandbox();
	printf("has_entered_sandbox: ok\n");
	child("launch_extension_check_in_live_4UIKit", ^{ launch_extension_check_in_live_4UIKit(); printf("checked in\n"); fflush(stdout); });
	child("kill", ^{ xpc_connection_kill(n, 0); printf("killed\n"); fflush(stdout); });
	return 0;
}
