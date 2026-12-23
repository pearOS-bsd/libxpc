// SPDX-License-Identifier: BSD-2-Clause
// File transfers (xpc_file_transfer_*, type 0x1a000): what is made from a descriptor and from a path, ids, sizes, the wire form of a transfer in a
// serialization (xpc_make_serialization_with_ool with a block), the receiver's side (transport callbacks, write to a path), the states and what stops the
// process when a call is wrong.  Apple's and ours print the same; the cases that stop the process run in a child.
#include <ctype.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xpc/xpc.h>

typedef xpc_object_t ft_t;
extern ft_t xpc_file_transfer_create_with_fd(int, void (^)(int));
extern ft_t xpc_file_transfer_create_with_path(const char *, void (^)(int));
extern uint64_t xpc_file_transfer_get_size(ft_t);
extern uint64_t xpc_file_transfer_get_transfer_id(ft_t);
extern void xpc_file_transfer_write_to_fd(ft_t, int, void (^)(int));
extern void xpc_file_transfer_write_to_path(ft_t, const char *, void (^)(int));
extern dispatch_io_t xpc_file_transfer_copy_io(ft_t);
extern void xpc_file_transfer_set_transport_writing_callbacks(ft_t, void (^)(ft_t, dispatch_io_t), void (^)(uint64_t));
extern void xpc_file_transfer_write_finished(ft_t, dispatch_queue_t, int);
extern void xpc_file_transfer_send_finished(ft_t, dispatch_queue_t, int);
extern void xpc_file_transfer_cancel(ft_t);
extern void *xpc_make_serialization(xpc_object_t, size_t *);
extern void *xpc_make_serialization_with_ool(xpc_object_t, size_t *, void *);
extern xpc_object_t xpc_create_from_serialization_with_ool(const void *, size_t, void *);
extern char *xpc_copy_short_description(xpc_object_t);
extern char *xpc_copy_clean_description(xpc_object_t);
extern char *xpc_copy_debug_description(xpc_object_t);

static char dir[256], inpath[300], outpath[300];

static void show(const char *label, char *d)	// the addresses of a description differ from run to run
{
	char out[1024]; size_t n = 0;
	for (char *p = d; *p && n < sizeof out - 8; ) {
		if (p[0] == '0' && p[1] == 'x') { p += 2; while (isxdigit((unsigned char)*p)) p++; n += sprintf(out + n, "PTR"); }
		else out[n++] = *p++;
	}
	out[n] = 0;
	printf("%s: %s\n", label, out);
	free(d);
}
static void hex(const unsigned char *p, size_t n) { for (size_t i = 0; i < n; i++) printf("%02x", p[i]); printf("\n"); }
static dispatch_queue_t q;

static ft_t sample(void) { return xpc_file_transfer_create_with_path(inpath, ^(int e) {}); }
static ft_t sample_cbs(void)
{
	ft_t z = sample();
	xpc_file_transfer_set_transport_writing_callbacks(z, ^(ft_t t, dispatch_io_t io) {}, ^(uint64_t id) {});
	return z;
}

// the cases that stop the process, one per child
static void crash_case(int n)
{
	size_t sz = 0;
	void *blk = ^bool(xpc_object_t o) { return true; };
	ft_t a = sample();
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_value(m, "ft", a);
	switch (n) {
	case 0: xpc_file_transfer_cancel(a); break;
	case 1: xpc_file_transfer_cancel(m); break;
	case 2: xpc_file_transfer_cancel(NULL); break;
	case 3: xpc_make_serialization_with_ool(m, &sz, blk); xpc_make_serialization_with_ool(m, &sz, blk); break;	// serialized twice
	case 4: xpc_make_serialization_with_ool(m, &sz, ^bool(xpc_object_t o) { return false; }); break;	// the callback says no
	case 5: xpc_file_transfer_write_to_fd(a, 1, ^(int e) {}); break;	// no transport: the callback is missing
	case 6: { ft_t z = sample_cbs(); xpc_file_transfer_write_to_fd(z, open("/dev/null", O_WRONLY), NULL); break; }	// no completion
	case 7: xpc_file_transfer_set_transport_writing_callbacks(sample_cbs(), ^(ft_t t, dispatch_io_t io) {}, ^(uint64_t id) {}); break;	// twice
	case 8: xpc_file_transfer_write_finished(a, q, 0); break;	// not in progress
	case 9: xpc_make_serialization_with_ool(m, &sz, blk); xpc_file_transfer_send_finished(a, NULL, 0); break;	// completion without a queue
	case 10: xpc_file_transfer_get_size(m); break;
	case 11: xpc_file_transfer_get_transfer_id(NULL); break;
	case 12: xpc_file_transfer_copy_io(m); break;
	case 13: xpc_file_transfer_write_to_path(m, "/dev/null", ^(int e) {}); break;
	case 14: { xpc_make_serialization_with_ool(m, &sz, blk); xpc_release(a); xpc_release(m); break; }	// released while in progress
	case 15: { size_t k; void *b = xpc_make_serialization_with_ool(m, &k, blk); xpc_object_t r = xpc_create_from_serialization_with_ool(b, k, ^(xpc_object_t o) {}); ft_t rf = (ft_t)xpc_dictionary_get_value(r, "ft"); xpc_file_transfer_set_transport_writing_callbacks(rf, ^(ft_t t, dispatch_io_t io) {}, ^(uint64_t id) {}); break; }	// state is INIT: fine, exits 0
	case 16: printf("no ool: serialization of a file transfer: %p\n", (void *)xpc_make_serialization(m, &sz)); break;
	case 17: { xpc_connection_t k = xpc_connection_create(NULL, q); xpc_connection_set_event_handler(k, ^(xpc_object_t ev) {}); xpc_connection_resume(k); xpc_connection_send_message(k, m); sleep(1); break; }	// a connection has no transport for it
	}
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	q = dispatch_queue_create("t", NULL);
	snprintf(dir, sizeof dir, "/tmp/pear-xpc-ft.%d", getpid());
	mkdir(dir, 0700);
	snprintf(inpath, sizeof inpath, "%s/in", dir);
	snprintf(outpath, sizeof outpath, "%s/out", dir);
	FILE *f = fopen(inpath, "w"); fputs("hello world", f); fclose(f);

	int fd = open(inpath, O_RDONLY);
	ft_t a = xpc_file_transfer_create_with_fd(fd, ^(int e) { printf("sender done %d\n", e); });
	printf("type %s size %llu id %llu\n", xpc_type_get_name(xpc_get_type(a)), xpc_file_transfer_get_size(a), xpc_file_transfer_get_transfer_id(a));
	show("description", xpc_copy_description(a));
	show("short", xpc_copy_short_description(a));
	show("clean", xpc_copy_clean_description(a));
	show("debug", xpc_copy_debug_description(a));
	printf("hash==ptr %d equal-self %d equal-other %d\n", xpc_hash(a) == (size_t)a, xpc_equal(a, a), xpc_equal(a, xpc_null_create()));
	xpc_object_t cp = xpc_copy(a);
	printf("copy is the object %d\n", cp == a);
	ft_t b = xpc_file_transfer_create_with_path(inpath, ^(int e) {});
	printf("path: size %llu id %llu\n", xpc_file_transfer_get_size(b), xpc_file_transfer_get_transfer_id(b));
	printf("missing path: %d\n", xpc_file_transfer_create_with_path("/nonexistent/x", ^(int e) {}) != NULL);
	printf("directory path: %d\n", xpc_file_transfer_create_with_path(dir, ^(int e) {}) != NULL);
	int dfd = open(dir, O_RDONLY);
	printf("directory descriptor: %d\n", xpc_file_transfer_create_with_fd(dfd, ^(int e) {}) != NULL);
	int nfd = open("/dev/null", O_RDONLY);
	printf("device descriptor: %d\n", xpc_file_transfer_create_with_fd(nfd, ^(int e) {}) != NULL);
	int sv[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	ft_t s = xpc_file_transfer_create_with_fd(sv[0], ^(int e) {});
	printf("socket: %d size %llu id %llu\n", s != NULL, xpc_file_transfer_get_size(s), xpc_file_transfer_get_transfer_id(s));
	int pf[2]; pipe(pf);
	ft_t p = xpc_file_transfer_create_with_fd(pf[0], ^(int e) {});
	printf("pipe: %d size %llu\n", p != NULL, xpc_file_transfer_get_size(p));
	dispatch_io_t io = xpc_file_transfer_copy_io(a);
	printf("copy_io: %d\n", io != NULL);
	dispatch_release(io);

	// the wire form: the callback of the writer gets the transfer
	size_t n = 0;
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_value(m, "ft", a);
	printf("without a callback: %p\n", xpc_make_serialization_with_ool(m, &n, NULL));
	void *ser = xpc_make_serialization_with_ool(m, &n, ^bool(xpc_object_t o) { printf("writer callback: %s\n", xpc_type_get_name(xpc_get_type(o))); return true; });
	printf("serialized %zu bytes\n", n);
	hex(ser, n);
	show("after the write", xpc_copy_description(a));

	// the reader: its callback gets the transfer and sets the transport
	dispatch_semaphore_t sem = dispatch_semaphore_create(0);
	xpc_object_t r = xpc_create_from_serialization_with_ool(ser, n, ^(xpc_object_t o) {
		printf("reader callback: %s id %llu size %llu\n", xpc_type_get_name(xpc_get_type(o)), xpc_file_transfer_get_transfer_id(o), xpc_file_transfer_get_size(o));
		xpc_file_transfer_set_transport_writing_callbacks(o, ^(ft_t t, dispatch_io_t io) {
			printf("transport: start writing, io %d\n", io != NULL);
			xpc_file_transfer_write_finished(t, q, 0);
		}, ^(uint64_t id) { printf("transport: cancel %llu\n", id); });
	});
	printf("read: %d\n", r != NULL);
	show("received", xpc_copy_description(r));
	printf("without a callback: %p\n", xpc_create_from_serialization_with_ool(ser, n, NULL));
	ft_t rf = (ft_t)xpc_dictionary_get_value(r, "ft");
	xpc_file_transfer_write_to_path(rf, outpath, ^(int e) { printf("receiver done %d\n", e); dispatch_semaphore_signal(sem); });
	dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3000000000ull));
	show("received after", xpc_copy_description(rf));
	struct stat st; printf("output file: %d\n", stat(outpath, &st) == 0);
	xpc_file_transfer_send_finished(a, q, 7);
	dispatch_sync(q, ^{});
	usleep(100000);
	show("sent after", xpc_copy_description(a));
	// the file exists: the open fails and the block is called at once with the error
	ft_t c = sample();
	xpc_file_transfer_write_to_path(c, inpath, ^(int e) { printf("existing file: done %d\n", e); });
	// a transfer that no transport took tells the transport that it is gone
	ft_t u = sample();
	xpc_file_transfer_set_transport_writing_callbacks(u, ^(ft_t t, dispatch_io_t io) {}, ^(uint64_t id) { printf("cancel callback of id %llu\n", id); });
	xpc_release(u);
	// damaged serializations: the bytes end early, the id is 0
	unsigned char *bad = malloc(n);
	printf("short read: %d\n", xpc_create_from_serialization_with_ool(ser, n - 8, ^(xpc_object_t o) { printf("not called\n"); }) != NULL);
	unsigned char zero[8] = { 0 };
	memcpy(bad, ser, n);
	memcpy(bad + 28, zero, 8);	// transfer id 0 (after the magic, the version, the dictionary head, "ft" and the wire id)
	printf("id 0: %d\n", xpc_create_from_serialization_with_ool(bad, n, ^(xpc_object_t o) { printf("not called\n"); }) != NULL);
	fflush(stdout);

	if (argc > 1) { crash_case(atoi(argv[1])); return 0; }	// one case without a child (to look at it in a debugger)
	for (int i = 0; i <= 17; i++) {
		pid_t pid = fork();
		if (pid == 0) { freopen("/dev/null", "w", stderr); crash_case(i); fflush(stdout); _exit(0); }
		int status = 0;
		waitpid(pid, &status, 0);
		printf("case %d: %s %d\n", i, WIFSIGNALED(status) ? "signal" : "exit", WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
	}
	unlink(inpath); unlink(outpath); rmdir(dir);
	return 0;
}
