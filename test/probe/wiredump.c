// SPDX-License-Identifier: BSD-2-Clause
// Records what Apple's libxpc puts on the wire: a raw Mach receiver dumps every message.
//   wiredump pipe        messages of xpc_pipe routines and of bootstrap_look_up/check_in (request and launchd's answer)
//   wiredump server NAME (launchd job) dumps what a client connection sends to NAME
//   wiredump client NAME sends one message with every type to NAME
#include <xpc/xpc.h>
#include <mach/mach.h>
#include <mach/message.h>
#include <servers/bootstrap.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <spawn.h>
#include <pwd.h>
extern char **environ;

typedef void *xpc_pipe_t;
extern xpc_pipe_t xpc_pipe_create_from_port(mach_port_t, uint64_t);
extern int xpc_pipe_routine(xpc_pipe_t, xpc_object_t, xpc_object_t *);
extern int xpc_pipe_simpleroutine(xpc_pipe_t, xpc_object_t);
extern xpc_object_t xpc_mach_send_create(mach_port_t);

static union { mach_msg_header_t h; uint8_t b[256 * 1024]; } msg;
static mach_port_t pset, odport, odproxy;

static void hexdump(const uint8_t *p, size_t n) {
	for (size_t i = 0; i < n; i += 16) {
		if (i >= 2048 && i + 64 < n) { printf("   ...\n"); i = (n - 32) & ~15ul; }
		printf("   %04zx ", i);
		for (size_t j = 0; j < 16; j++) i + j < n ? printf("%02x%s", p[i + j], (j & 3) == 3 ? " " : "") : printf("  %s", (j & 3) == 3 ? " " : "");
		printf(" |");
		for (size_t j = 0; j < 16 && i + j < n; j++) putchar(p[i + j] >= 32 && p[i + j] < 127 ? p[i + j] : '.');
		printf("|\n");
	}
}
static int recv_dump(mach_port_t port, const char *what, int ms) {
	memset(&msg, 0, 512);
	kern_return_t kr = mach_msg(&msg.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT | MACH_RCV_LARGE, 0, sizeof msg, port, ms, MACH_PORT_NULL);
	if (kr) { printf("== %s: receive 0x%x\n", what, kr); return 0; }
	printf("== %s: bits 0x%08x size %u remote %s local %s voucher %s id 0x%08x\n", what, msg.h.msgh_bits, msg.h.msgh_size,
	    msg.h.msgh_remote_port ? "yes" : "no", msg.h.msgh_local_port ? "yes" : "no", msg.h.msgh_voucher_port ? "yes" : "no", msg.h.msgh_id);
	size_t off = sizeof msg.h;
	if (msg.h.msgh_bits & MACH_MSGH_BITS_COMPLEX) {
		uint32_t n = *(uint32_t *)(msg.b + off); off += 4;
		printf("   descriptors %u\n", n);
		for (uint32_t i = 0; i < n; i++) {
			mach_msg_type_descriptor_t *t = (void *)(msg.b + off);
			if (t->type == MACH_MSG_PORT_DESCRIPTOR) {
				mach_msg_port_descriptor_t *d = (void *)(msg.b + off);
				printf("   port disposition %u\n", d->disposition); off += sizeof *d;
			} else {
				mach_msg_ool_descriptor_t *d = (void *)(msg.b + off);
				printf("   ool type %u size %u dealloc %u copy %u\n", d->type, d->size, d->deallocate, d->copy); off += sizeof *d;
				hexdump(d->address, d->size > 256 ? 256 : d->size);
			}
		}
	}
	printf("   body %zu bytes\n", (size_t)msg.h.msgh_size - off);
	hexdump(msg.b + off, msg.h.msgh_size - off);
	return 1;
}
static mach_port_t newport(void) {
	mach_port_t p; mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p);
	mach_port_insert_right(mach_task_self(), p, p, MACH_MSG_TYPE_MAKE_SEND); return p;
}

static xpc_object_t everything(void) {
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_value(d, "null", xpc_null_create());
	xpc_dictionary_set_bool(d, "t", true);
	xpc_dictionary_set_int64(d, "int64", -2);
	xpc_dictionary_set_uint64(d, "uint64", 3);
	xpc_dictionary_set_double(d, "double", 1.5);
	xpc_dictionary_set_value(d, "date", xpc_date_create(1700000000000000000));
	xpc_dictionary_set_data(d, "data", "abcde", 5);
	xpc_dictionary_set_data(d, "data0", "", 0);
	xpc_dictionary_set_string(d, "string", "pear");
	uuid_t u = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	xpc_dictionary_set_uuid(d, "uuid", u);
	int fd = open("/dev/null", O_RDONLY);
	xpc_dictionary_set_fd(d, "fd", fd);
	void *m = mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
	xpc_dictionary_set_value(d, "shmem", xpc_shmem_create(m, 8192));
	xpc_dictionary_set_mach_send(d, "msend", newport());
	xpc_object_t a = xpc_array_create(NULL, 0);
	xpc_array_set_bool(a, XPC_ARRAY_APPEND, false);
	xpc_array_set_string(a, XPC_ARRAY_APPEND, "");
	xpc_dictionary_set_value(d, "array", a);
	xpc_object_t e = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_value(d, "dict", e);
	return d;
}
extern void xpc_dictionary_set_mach_send(xpc_object_t, const char *, mach_port_t);

static void *pipe_thread(void *arg) {
	xpc_pipe_t p = arg;
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), r = NULL;
	xpc_dictionary_set_string(d, "k", "simple");
	xpc_pipe_simpleroutine(p, d);
	xpc_dictionary_set_string(d, "k", "routine");
	xpc_pipe_routine(p, d, &r);
	return NULL;
}
static void *look_thread(void *arg) {
	mach_port_t sp = 0;
	kern_return_t kr = bootstrap_look_up(bootstrap_port, arg ? arg : "org.pearos.nope", &sp);
	printf("look_up returned 0x%x %s\n", kr, bootstrap_strerror(kr));
	return NULL;
}
// send the request just received to the real launchd with our own reply port, dump the answer and give it to the caller
static void relay(mach_port_t real) {
	static union { mach_msg_header_t h; uint8_t b[64 * 1024]; } req;
	memcpy(&req, &msg, msg.h.msgh_size);
	mach_port_t client = req.h.msgh_remote_port, mine = newport();
	int complex = req.h.msgh_bits & MACH_MSGH_BITS_COMPLEX;
	req.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE) | complex;
	req.h.msgh_remote_port = real; req.h.msgh_local_port = mine; req.h.msgh_voucher_port = 0;
	kern_return_t kr = mach_msg(&req.h, MACH_SEND_MSG, req.h.msgh_size, 0, 0, 0, 0);
	if (kr) { printf("relay send 0x%x\n", kr); return; }
	int proxy = memmem(req.b, req.h.msgh_size, "opendirectoryd.libinfo", 22) != NULL;
	if (!recv_dump(mine, "launchd's answer", 3000)) return;
	if (proxy && (msg.h.msgh_bits & MACH_MSGH_BITS_COMPLEX)) {
		mach_msg_port_descriptor_t *d = (void *)(msg.b + sizeof msg.h + 4);
		odport = d->name;
		odproxy = newport();
		d->name = odproxy;
		d->disposition = MACH_MSG_TYPE_COPY_SEND;
		printf("== proxying opendirectoryd.libinfo: real %x proxy %x\n", odport, odproxy);
		mach_port_move_member(mach_task_self(), odproxy, pset);
	}
	complex = msg.h.msgh_bits & MACH_MSGH_BITS_COMPLEX;
	msg.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0) | complex;
	msg.h.msgh_remote_port = client; msg.h.msgh_local_port = 0; msg.h.msgh_voucher_port = 0;
	mach_msg(&msg.h, MACH_SEND_MSG, msg.h.msgh_size, 0, 0, 0, 0);
}
static void describe(void) {
	xpc_object_t d = everything();
	char *s = xpc_copy_description(d);
	printf("== description\n%s\n", s);
	xpc_dictionary_apply(d, ^bool(const char *k, xpc_object_t v) {
		printf("key %s type %s hash %zu\n", k, xpc_type_get_name(xpc_get_type(v)), xpc_hash(v)); return true; });
	printf("== errors\n%s\n%s\n", xpc_copy_description(XPC_ERROR_CONNECTION_INVALID), xpc_copy_description(XPC_ERROR_CONNECTION_INTERRUPTED));
	printf("%s\n%s\n", XPC_ERROR_KEY_DESCRIPTION, xpc_dictionary_get_string(XPC_ERROR_CONNECTION_INVALID, XPC_ERROR_KEY_DESCRIPTION));
	printf("%s\n", xpc_dictionary_get_string(XPC_ERROR_CONNECTION_INTERRUPTED, XPC_ERROR_KEY_DESCRIPTION));
	printf("%s\n", xpc_dictionary_get_string(XPC_ERROR_TERMINATION_IMMINENT, XPC_ERROR_KEY_DESCRIPTION));
}

int main(int argc, char **argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc > 1 && !strcmp(argv[1], "pipe")) {
		describe();
		mach_port_t p = newport();
		pthread_t t; pthread_create(&t, NULL, pipe_thread, xpc_pipe_create_from_port(p, 0));
		recv_dump(p, "simpleroutine", 3000);
		recv_dump(p, "routine", 3000);
		mach_port_t real = bootstrap_port, fake = newport();
		bootstrap_port = fake;
		pthread_create(&t, NULL, look_thread, NULL);
		if (recv_dump(fake, "bootstrap_look_up unknown", 3000)) { relay(real); pthread_join(t, NULL); }
		bootstrap_port = fake;
		pthread_create(&t, NULL, look_thread, "com.apple.cfprefsd.daemon");
		if (recv_dump(fake, "bootstrap_look_up known", 3000)) { relay(real); pthread_join(t, NULL); }
		bootstrap_port = real;
		return 0;
	}
	if (!strcmp(argv[1], "child")) {
		extern void *vproc_swap_string(void *, int, const char *, char **);
		char *name = NULL;
		void *e = vproc_swap_string(NULL, 6 /* VPROC_GSK_MGR_NAME */, NULL, &name);
		printf("child: manager name %p %s\n", e, name ? name : "(null)");
		mach_port_t sp = 0;
		kern_return_t kr = bootstrap_look_up(bootstrap_port, "com.apple.cfprefsd.daemon", &sp);
		printf("child: look_up 0x%x port %s\n", kr, sp ? "yes" : "no");
		kr = bootstrap_look_up(bootstrap_port, "org.pearos.nope", &sp);
		printf("child: look_up unknown %u %s\n", kr, bootstrap_strerror(kr));
		kr = bootstrap_check_in(bootstrap_port, "org.pearos.nope", &sp);
		printf("child: check_in unknown %u %s\n", kr, bootstrap_strerror(kr));
		struct passwd *pw = getpwuid(getuid());
		printf("child: getpwuid %s\n", pw ? pw->pw_name : "(null)");
		xpc_connection_t c = xpc_connection_create_mach_service("org.pearos.nope2", NULL, 0);
		xpc_connection_set_event_handler(c, ^(xpc_object_t o) { printf("child event %s\n", xpc_copy_description(o)); });
		xpc_connection_resume(c);
		xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
		printf("child reply %s\n", xpc_copy_description(xpc_connection_send_message_with_reply_sync(c, m)));
		return 0;
	}
	if (!strcmp(argv[1], "launchd")) {
		mach_port_t real = bootstrap_port, fake = newport();
		task_set_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, fake);
		char *av[] = { argv[0], "child", NULL }; pid_t pid;
		posix_spawn(&pid, argv[0], NULL, NULL, av, environ);
		task_set_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, real);
		printf("child pid 0x%x\n", pid);
		mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_PORT_SET, &pset);
		mach_port_move_member(mach_task_self(), fake, pset);
		for (int i = 0; i < 40 && recv_dump(pset, "to launchd or the proxy", 4000); i++) {
			if (!msg.h.msgh_remote_port) continue;
			// what arrived on the proxy of opendirectoryd goes to the real one; the rest to launchd
			relay(odproxy && msg.h.msgh_local_port == odproxy ? odport : real);
		}
		return 0;
	}
	if (argc > 2 && !strcmp(argv[1], "server")) {
		mach_port_t svc = 0, *sp = &svc, real = bootstrap_port, fake = newport();
		kern_return_t kr = bootstrap_check_in(real, argv[2], sp);
		printf("check_in 0x%x\n", kr);
		if (kr) return 1;
		mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_PORT_SET, &pset);
		mach_port_move_member(mach_task_self(), svc, pset);
		for (int i = 0; i < 12; i++) {
			if (!recv_dump(pset, "server", 4000)) break;
			if (msg.h.msgh_id == 0x77303074) {	// the first port descriptor is the receive right the client will send to
				mach_msg_port_descriptor_t *d = (void *)(msg.b + sizeof msg.h + 4);
				mach_port_move_member(mach_task_self(), d->name, pset);
			}
		}
		return 0;
	}
	if (argc > 2 && !strcmp(argv[1], "client")) {
		xpc_connection_t c = xpc_connection_create_mach_service(argv[2], NULL, 0);
		xpc_connection_set_event_handler(c, ^(xpc_object_t o) { printf("client event %s\n", xpc_copy_description(o)); });
		xpc_connection_resume(c);
		xpc_object_t d = everything();
		xpc_connection_send_message(c, d);
		xpc_connection_t anon = xpc_connection_create(NULL, NULL);
		xpc_connection_set_event_handler(anon, ^(xpc_object_t o) { });
		xpc_connection_resume(anon);
		xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_value(m, "endpoint", xpc_endpoint_create(anon));
		xpc_dictionary_set_connection(m, "connection", anon);
		xpc_connection_send_message_with_reply(c, m, NULL, ^(xpc_object_t r) { printf("client reply %s\n", xpc_copy_description(r)); });
		void *big = calloc(1, 100000);
		xpc_object_t b = xpc_dictionary_create(NULL, NULL, 0);
		xpc_dictionary_set_data(b, "big", big, 100000);
		xpc_connection_send_message(c, b);
		sleep(2);
		return 0;
	}
	return 2;
}
