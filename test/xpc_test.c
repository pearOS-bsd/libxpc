// SPDX-License-Identifier: BSD-2-Clause
// The same program runs with Apple's libxpc and with ours; its output must be identical (test/run-mac.sh).
//   xpc_test                    values and connections inside one process, bootstrap errors
//   xpc_test server NAME        launchd job: a listener
//   xpc_test client NAME        talks to it
#include <xpc/xpc.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <servers/bootstrap.h>
#include <Block.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef void *xpc_pipe_t;
extern void xpc_dictionary_set_pointer(xpc_object_t, const char *, void *);
extern void *xpc_dictionary_get_pointer(xpc_object_t, const char *);
extern xpc_pipe_t xpc_pipe_create_from_port(mach_port_t, uint64_t);
extern int xpc_pipe_routine(xpc_pipe_t, xpc_object_t, xpc_object_t *);
extern int xpc_pipe_receive(mach_port_t, xpc_object_t *, uint64_t);
extern int xpc_pipe_routine_reply(xpc_object_t);
extern void xpc_dictionary_set_mach_send(xpc_object_t, const char *, mach_port_t);
extern mach_port_t xpc_dictionary_copy_mach_send(xpc_object_t, const char *);

#define CHECK(x) printf("%s %s\n", (x) ? "ok  " : "FAIL", #x)
#define WAIT(s) (dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0)
#define BIG 200000

static xpc_object_t everything(void)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_value(d, "null", xpc_null_create());
	xpc_dictionary_set_bool(d, "bool", true);
	xpc_dictionary_set_int64(d, "int64", -2);
	xpc_dictionary_set_uint64(d, "uint64", 1ull << 40);
	xpc_dictionary_set_double(d, "double", 1.5);
	xpc_dictionary_set_value(d, "date", xpc_date_create(1700000000000000000));
	xpc_dictionary_set_data(d, "data", "abcde", 5);
	xpc_dictionary_set_data(d, "data0", "", 0);
	xpc_dictionary_set_string(d, "string", "pear");
	uuid_t u = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	xpc_dictionary_set_uuid(d, "uuid", u);
	xpc_object_t a = xpc_array_create(NULL, 0);
	xpc_array_set_bool(a, XPC_ARRAY_APPEND, false);
	xpc_array_set_string(a, XPC_ARRAY_APPEND, "");
	xpc_array_set_int64(a, XPC_ARRAY_APPEND, 7);
	xpc_dictionary_set_value(d, "array", a);
	xpc_object_t e = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(e, "k", "v");
	xpc_dictionary_set_value(d, "dict", e);
	return d;
}
// one line per key, sorted, so that it does not depend on the order of a dictionary
static int cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void show(const char *what, xpc_object_t d)
{
	__block int n = 0;
	static char *lines[64];
	xpc_dictionary_apply(d, ^bool(const char *k, xpc_object_t v) {
		char val[256] = "";
		xpc_type_t t = xpc_get_type(v);
		if (t == XPC_TYPE_BOOL) snprintf(val, sizeof val, "%d", xpc_bool_get_value(v));
		else if (t == XPC_TYPE_INT64) snprintf(val, sizeof val, "%lld", xpc_int64_get_value(v));
		else if (t == XPC_TYPE_UINT64) snprintf(val, sizeof val, "%llu", xpc_uint64_get_value(v));
		else if (t == XPC_TYPE_DOUBLE) snprintf(val, sizeof val, "%f", xpc_double_get_value(v));
		else if (t == XPC_TYPE_DATE) snprintf(val, sizeof val, "%lld", xpc_date_get_value(v));
		else if (t == XPC_TYPE_STRING) snprintf(val, sizeof val, "%s/%zu", xpc_string_get_string_ptr(v), xpc_string_get_length(v));
		else if (t == XPC_TYPE_DATA) {
			const unsigned char *p = xpc_data_get_bytes_ptr(v);
			unsigned long sum = 0;
			for (size_t i = 0; i < xpc_data_get_length(v); i++) sum = sum * 31 + p[i];
			snprintf(val, sizeof val, "%zu bytes, sum %lx", xpc_data_get_length(v), sum);
		} else if (t == XPC_TYPE_UUID) { const uint8_t *u = xpc_uuid_get_bytes(v); snprintf(val, sizeof val, "%d..%d", u[0], u[15]); }
		else if (t == XPC_TYPE_ARRAY) snprintf(val, sizeof val, "%zu elements [%d '%s' %lld]", xpc_array_get_count(v), xpc_array_get_bool(v, 0),
		    xpc_array_get_count(v) > 2 ? xpc_array_get_string(v, 1) : "-", xpc_array_get_count(v) > 2 ? xpc_array_get_int64(v, 2) : 0);
		else if (t == XPC_TYPE_DICTIONARY) snprintf(val, sizeof val, "%zu keys", xpc_dictionary_get_count(v));
		if (n < 64) asprintf(&lines[n++], "%s: %s %s %s", what, k, xpc_type_get_name(t), val);
		return true;
	});
	qsort(lines, n, sizeof *lines, cmp);
	for (int i = 0; i < n; i++) { puts(lines[i]); free(lines[i]); }
}
// a description without what differs between runs: addresses
static void describe(const char *what, xpc_object_t o)
{
	char *s = xpc_copy_description(o), *w = s, *r = s;
	while (*r) {
		if (r[0] == '0' && r[1] == 'x' && strspn(r + 2, "0123456789abcdef") >= 8) {
			r += 2 + strspn(r + 2, "0123456789abcdef");
			*w++ = 'A';
			continue;
		}
		*w++ = *r++;
	}
	*w = 0;
	printf("%s: %s\n", what, s);
}

static void values(void)
{
	xpc_object_t d = everything(), c = xpc_copy(d);
	show("values", d);
	CHECK(xpc_get_type(d) == XPC_TYPE_DICTIONARY);
	CHECK(xpc_equal(d, c));
	CHECK(d != c);
	xpc_dictionary_set_int64(c, "int64", 3);
	CHECK(!xpc_equal(d, c));
	CHECK(xpc_dictionary_get_int64(d, "int64") == -2);
	CHECK(xpc_dictionary_get_int64(d, "string") == 0);
	CHECK(xpc_dictionary_get_string(d, "nothing") == NULL);
	CHECK(xpc_dictionary_get_value(d, "nothing") == NULL);
	CHECK(xpc_dictionary_get_dictionary(d, "dict") != NULL);
	CHECK(xpc_dictionary_get_dictionary(d, "array") == NULL);
	size_t n = 99;
	CHECK(xpc_dictionary_get_data(d, "data", &n) && n == 5);
	xpc_dictionary_set_value(c, "int64", NULL);
	printf("count after removing: %zu %zu\n", xpc_dictionary_get_count(d), xpc_dictionary_get_count(c));
	static int here;
	xpc_dictionary_set_pointer(two, "p", &here);
	CHECK(xpc_dictionary_get_pointer(two, "p") == &here);
	CHECK(xpc_dictionary_get_pointer(two, "a") == NULL);
	xpc_object_t b = xpc_bool_create(true);
	CHECK(b == XPC_BOOL_TRUE);
	CHECK(xpc_retain(d) == d);
	xpc_release(d);
	const char *keys[] = { "a", "b" };
	xpc_object_t vals[] = { xpc_int64_create(1), xpc_string_create("x") };
	xpc_object_t two = xpc_dictionary_create(keys, vals, 2);
	show("two", two);
	CHECK(xpc_hash(vals[1]) == xpc_hash(xpc_string_create("x")));
	describe("string", vals[1]);
	describe("int", vals[0]);
	describe("data", xpc_data_create("abc", 3));
	xpc_object_t one = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_double(one, "d", 2.5);
	describe("dict", one);
	xpc_object_t arr = xpc_array_create(vals, 2);
	describe("array", arr);
	describe("invalid", XPC_ERROR_CONNECTION_INVALID);
	printf("%s | %s | %s\n", XPC_ERROR_KEY_DESCRIPTION, xpc_dictionary_get_string(XPC_ERROR_CONNECTION_INVALID, XPC_ERROR_KEY_DESCRIPTION),
	    xpc_dictionary_get_string(XPC_ERROR_CONNECTION_INTERRUPTED, XPC_ERROR_KEY_DESCRIPTION));
	CHECK(xpc_get_type(XPC_ERROR_CONNECTION_INVALID) == XPC_TYPE_ERROR);
}

static int in_process;
// what the server does with a message: the same for the listener in this process and for the launchd job
static void serve(xpc_connection_t peer, xpc_object_t m)
{
	const char *op = xpc_dictionary_get_string(m, "op");
	xpc_object_t r = xpc_dictionary_create_reply(m);
	if (!r) return;
	CHECK(xpc_dictionary_create_reply(m) == NULL);
	if (op && !strcmp(op, "echo")) {
		xpc_object_t b = xpc_dictionary_get_value(m, "body");
		if (b) xpc_dictionary_set_value(r, "body", b);
		xpc_dictionary_set_int64(r, "peer pid", xpc_connection_get_pid(peer));
		xpc_dictionary_set_int64(r, "peer uid", xpc_connection_get_euid(peer));
	} else if (op && !strcmp(op, "fd")) {
		int fd = xpc_dictionary_dup_fd(m, "fd");
		char buf[32] = "";
		ssize_t n = read(fd, buf, sizeof buf - 1);
		xpc_dictionary_set_string(r, "read", n > 0 ? buf : "nothing");
		close(fd);
		int p[2];
		pipe(p);
		write(p[1], "from the server", 15);
		close(p[1]);
		xpc_dictionary_set_fd(r, "fd", p[0]);
		close(p[0]);
	} else if (op && !strcmp(op, "shmem")) {
		void *p = NULL;
		size_t n = xpc_shmem_map(xpc_dictionary_get_value(m, "shmem"), &p);
		xpc_dictionary_set_uint64(r, "size", n);
		if (n) { xpc_dictionary_set_string(r, "saw", p); strcpy(p, "written by the server"); }
	} else if (op && !strcmp(op, "port")) {
		mach_port_t p = xpc_dictionary_copy_mach_send(m, "port");
		mach_msg_header_t h = { MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0), sizeof h, p, MACH_PORT_NULL, MACH_PORT_NULL, 4242 };
		xpc_dictionary_set_int64(r, "sent", mach_msg(&h, MACH_SEND_MSG, sizeof h, 0, 0, 0, 0));
		mach_port_deallocate(mach_task_self(), p);
	} else if (op && !strcmp(op, "noreply")) {
		xpc_release(r);
		return;
	} else if (op && !strcmp(op, "push")) {
		xpc_object_t e = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_string(e, "event", "pushed");
		xpc_connection_send_message(peer, e);
		xpc_release(e);
	} else if (op && !strcmp(op, "cancel")) {
		xpc_release(r);
		xpc_connection_cancel(peer);
		return;
	}
	xpc_connection_send_message(xpc_dictionary_get_remote_connection(m), r);
	xpc_release(r);
}
static void listen_on(xpc_connection_t l)
{
	xpc_connection_set_event_handler(l, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) == XPC_TYPE_DICTIONARY) serve(peer, m);
			else if (!in_process) printf("server: peer %s\n", xpc_dictionary_get_string(m, XPC_ERROR_KEY_DESCRIPTION));
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(l);
}

static xpc_object_t request(const char *op)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_string(d, "op", op);
	return d;
}

static char events[8][64];		// events and replies arrive on different queues: kept here, printed at fixed places
static int nevents, printed;
static void print_events(void) { while (printed < nevents) printf("client event: %s\n", events[printed++]); }

static void client(xpc_connection_t c, int same_process)
{
	dispatch_semaphore_t got = dispatch_semaphore_create(0), event = dispatch_semaphore_create(0), bar = dispatch_semaphore_create(0);
	xpc_connection_set_event_handler(c, ^(xpc_object_t o) {
		const char *t = xpc_dictionary_get_string(o, xpc_get_type(o) == XPC_TYPE_DICTIONARY ? "event" : XPC_ERROR_KEY_DESCRIPTION);
		if (nevents < 8) strlcpy(events[nevents++], t ? t : "?", sizeof events[0]);
		dispatch_semaphore_signal(event);
	});
	xpc_connection_resume(c);

	xpc_object_t m = request("echo");
	xpc_dictionary_set_value(m, "body", everything());
	xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, m);
	CHECK(xpc_get_type(r) == XPC_TYPE_DICTIONARY);
	if (xpc_get_type(r) != XPC_TYPE_DICTIONARY) { printf("no server: %s\n", xpc_dictionary_get_string(r, XPC_ERROR_KEY_DESCRIPTION)); return; }
	CHECK(xpc_equal(xpc_dictionary_get_value(r, "body"), xpc_dictionary_get_value(m, "body")));
	show("echoed", xpc_dictionary_get_value(r, "body"));
	CHECK(xpc_dictionary_get_int64(r, "peer pid") == getpid() || !same_process);
	CHECK(xpc_dictionary_get_int64(r, "peer uid") == geteuid());
	CHECK(xpc_connection_get_euid(c) == geteuid());
	CHECK(xpc_connection_get_pid(c) > 0);

	// data that goes out of line, both ways
	unsigned char *big = malloc(BIG);
	for (int i = 0; i < BIG; i++) big[i] = i * 7;
	m = request("echo");
	xpc_object_t body = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_data(body, "big", big, BIG);
	xpc_dictionary_set_data(body, "limit", big, 0x4000);
	xpc_dictionary_set_data(body, "limit1", big, 0x4001);
	xpc_dictionary_set_value(m, "body", body);
	r = xpc_connection_send_message_with_reply_sync(c, m);
	CHECK(xpc_get_type(r) == XPC_TYPE_DICTIONARY);
	if (xpc_dictionary_get_value(r, "body")) show("big", xpc_dictionary_get_value(r, "body"));
	else printf("big: no body\n");

	// replies arrive on a queue, in order of the requests
	dispatch_queue_t q = dispatch_queue_create("replies", NULL);
	__block int order = 0;
	for (int i = 0; i < 100; i++) {
		m = request("echo");
		xpc_dictionary_set_int64(m, "body", i);
		xpc_connection_send_message_with_reply(c, m, q, ^(xpc_object_t a) {
			if (xpc_dictionary_get_int64(a, "body") == order) order++;
			if (i == 99) dispatch_semaphore_signal(got);
		});
	}
	CHECK(WAIT(got));
	printf("replies in order: %d\n", order);
	xpc_connection_send_barrier(c, ^{ dispatch_semaphore_signal(bar); });
	CHECK(WAIT(bar));

	int p[2];
	pipe(p);
	write(p[1], "from the client", 15);
	close(p[1]);
	m = request("fd");
	xpc_dictionary_set_fd(m, "fd", p[0]);
	close(p[0]);
	r = xpc_connection_send_message_with_reply_sync(c, m);
	printf("server read: %s\n", xpc_dictionary_get_string(r, "read"));
	char buf[32] = "";
	int fd = xpc_dictionary_dup_fd(r, "fd");
	read(fd, buf, sizeof buf - 1);
	printf("client read: %s\n", buf);

	void *map = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
	strcpy(map, "written by the client");
	m = request("shmem");
	xpc_object_t sh = xpc_shmem_create(map, 8192);
	xpc_dictionary_set_value(m, "shmem", sh);
	r = xpc_connection_send_message_with_reply_sync(c, m);
	printf("shmem %llu: server saw '%s', client now sees '%s'\n", xpc_dictionary_get_uint64(r, "size"), xpc_dictionary_get_string(r, "saw"), (char *)map);

	mach_port_t port;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
	mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
	m = request("port");
	xpc_dictionary_set_mach_send(m, "port", port);
	r = xpc_connection_send_message_with_reply_sync(c, m);
	struct { mach_msg_header_t h; char pad[64]; } in = { 0 };
	mach_msg_return_t mr = mach_msg(&in.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof in, port, 3000, 0);
	printf("port: server sent %lld, client received %d id %d\n", xpc_dictionary_get_int64(r, "sent"), mr, in.h.msgh_id);

	r = xpc_connection_send_message_with_reply_sync(c, request("noreply"));
	printf("request dropped by the server: %s\n", xpc_dictionary_get_string(r, XPC_ERROR_KEY_DESCRIPTION));

	while (dispatch_semaphore_wait(event, DISPATCH_TIME_NOW) == 0) {}
	r = xpc_connection_send_message_with_reply_sync(c, request("push"));
	CHECK(WAIT(event));
	print_events();

	m = request("cancel");
	static char last[64];
	xpc_connection_send_message_with_reply(c, m, q, ^(xpc_object_t a) {
		strlcpy(last, xpc_dictionary_get_string(a, XPC_ERROR_KEY_DESCRIPTION), sizeof last);
		dispatch_semaphore_signal(got);
	});
	CHECK(WAIT(got));
	CHECK(WAIT(event));
	printf("reply when the server cancels: %s\n", last);
	usleep(200000);
	print_events();
	xpc_connection_cancel(c);
	CHECK(WAIT(event));
	print_events();
	r = xpc_connection_send_message_with_reply_sync(c, request("echo"));
	printf("after cancel: %s\n", xpc_dictionary_get_string(r, XPC_ERROR_KEY_DESCRIPTION));
}

static void pipes(void)
{
	mach_port_t port;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
	mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
	dispatch_async(dispatch_get_global_queue(0, 0), ^{
		xpc_object_t m = NULL;
		int e = xpc_pipe_receive(port, &m, 0);
		printf("pipe_receive %d\n", e);
		if (e) return;
		xpc_object_t r = xpc_dictionary_create_reply(m);
		xpc_dictionary_set_string(r, "a", xpc_dictionary_get_string(m, "q"));
		printf("pipe_routine_reply %d\n", xpc_pipe_routine_reply(r));
	});
	xpc_object_t q = xpc_dictionary_create(NULL, NULL, 0), a = NULL;
	xpc_dictionary_set_string(q, "q", "question");
	int e = xpc_pipe_routine(xpc_pipe_create_from_port(port, 0), q, &a);
	usleep(200000);
	printf("pipe_routine %d answer %s\n", e, a ? xpc_dictionary_get_string(a, "a") : "none");
}

extern xpc_object_t xpc_create_from_plist(const void *, size_t);
extern xpc_object_t xpc_copy_entitlements_for_self(void);
extern bool _availability_version_check(uint32_t, const uint32_t (*)[2]);
static void plists(void)
{
	const char *xml = "<?xml version=\"1.0\"?><!DOCTYPE plist><plist version=\"1.0\"><dict><key>s</key><string>a &amp; b</string><key>i</key><integer>-5</integer>"
	    "<key>t</key><true/><key>a</key><array><false/><integer>9</integer></array><key>d</key><data>cGVhcg==</data><key>r</key><real>2.5</real><key>e</key><dict/></dict></plist>";
	xpc_object_t x = xpc_create_from_plist(xml, strlen(xml));
	if (x) show("xml plist", x); else puts("xml plist: NULL");
	CFDataRef in = CFDataCreate(NULL, (const UInt8 *)xml, strlen(xml));
	CFPropertyListRef pl = CFPropertyListCreateWithData(NULL, in, 0, NULL, NULL);
	CFDataRef bin = CFPropertyListCreateData(NULL, pl, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
	x = xpc_create_from_plist(CFDataGetBytePtr(bin), CFDataGetLength(bin));
	if (x) show("binary plist", x); else puts("binary plist: NULL");
	CHECK(xpc_create_from_plist("garbage", 7) == NULL);
	xpc_object_t ent = xpc_copy_entitlements_for_self();
	printf("entitlements of an ad hoc program: %s\n", ent ? xpc_type_get_name(xpc_get_type(ent)) : "NULL");
	uint32_t old[1][2] = { { 1, 0x000a0000 } }, future[1][2] = { { 1, 0x00630000 } };
	printf("available: %d %d\n", _availability_version_check(1, old), _availability_version_check(1, future));
}

static void bootstrap_errors(void)
{
	mach_port_t p = 0;
	kern_return_t kr = bootstrap_look_up(bootstrap_port, "org.pearos.nothing", &p);
	printf("look_up unknown: %d %s\n", kr, bootstrap_strerror(kr));
	kr = bootstrap_look_up(bootstrap_port, "com.apple.cfprefsd.daemon", &p);
	printf("look_up known: %d port %d\n", kr, MACH_PORT_VALID(p));
	xpc_connection_t c = xpc_connection_create_mach_service("org.pearos.nothing", NULL, 0);
	xpc_connection_set_event_handler(c, ^(xpc_object_t o) {});
	xpc_connection_resume(c);
	xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, request("echo"));
	printf("unknown service: %s\n", xpc_dictionary_get_string(r, XPC_ERROR_KEY_DESCRIPTION));
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	alarm(60);
	if (getenv("XPC_WHICH")) {
		extern void *dlsym(void *, const char *);
		struct { const char *f; void *b; const char *s; void *a; } info;
		extern int dladdr(const void *, void *);
		dladdr((void *)xpc_dictionary_create, &info);
		fprintf(stderr, "xpc_dictionary_create is in %s\n", info.f);
	}
	if (argc > 2 && !strcmp(argv[1], "server")) {
		alarm(120);
		listen_on(xpc_connection_create_mach_service(argv[2], NULL, XPC_CONNECTION_MACH_SERVICE_LISTENER));
		dispatch_main();
	}
	if (argc > 2 && !strcmp(argv[1], "client")) {
		client(xpc_connection_create_mach_service(argv[2], NULL, 0), 0);
		return 0;
	}
	values();
	plists();
	pipes();
	bootstrap_errors();
	in_process = 1;
	xpc_connection_t l = xpc_connection_create(NULL, NULL);
	listen_on(l);
	client(xpc_connection_create_from_endpoint(xpc_endpoint_create(l)), 1);
	puts("done");
	return 0;
}
