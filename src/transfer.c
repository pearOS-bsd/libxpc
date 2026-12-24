// SPDX-License-Identifier: BSD-2-Clause
// File transfers (xpc_file_transfer_*, the type 0x1a000).  What the functions do was read in Apple's libxpc (macOS 26.7.2) and measured with
// test/transfer_test.c: a transfer has an id of the process (the next number, from 1), a dictionary of properties (the size, key "s") and a state
// (0 new, 1 in progress, 2 finished).  Its bytes do not travel with the message: the serializer hands the object to a block of the caller (the "ool"
// callback of xpc_make_serialization_with_ool), which starts the transport; the receiver gets the object from the callback of its reader.
#include "internal.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <objc/runtime.h>
#include <sys/stat.h>

extern xpc_object_t os_transaction_create(const char *description);
extern xpc_object_t xpc_dictionary_create(const char *const *, const xpc_object_t *, size_t);
extern void xpc_dictionary_set_uint64(xpc_object_t, const char *, uint64_t);
extern uint64_t pear_dictionary_get_uint64(xpc_object_t, const char *);

#define IS_FT(o) ((o) && (o)->isa == XT(file_transfer))
typedef void (^done_block)(int);
typedef void (^start_block)(xpc_object_t, dispatch_io_t);
typedef void (^cancel_block)(uint64_t);

static uint64_t last_id;

// libxpc: __xpc_file_transfer_create
struct xpc_file_transfer_s *xpc_file_transfer_new(void)
{
	struct xpc_file_transfer_s *ft = xpc_alloc(XT(file_transfer), sizeof *ft);
	ft->id = __atomic_add_fetch(&last_id, 1, __ATOMIC_SEQ_CST);
	if (!ft->id) xpc_assert_fail("self->file_transfer_id != 0");
	ft->props = xpc_dictionary_create(NULL, NULL, 0);
	return ft;
}

// libxpc: __xpc_file_transfer_create_io_for_fd: the descriptor is guarded (close and dup are refused) by the address of the transfer, and the io closes it
typedef int (*change_fdguard_fn)(int, const uint64_t *, unsigned, const uint64_t *, unsigned, int *);
typedef int (*guarded_close_fn)(int, const uint64_t *);
static dispatch_io_t io_for_fd(struct xpc_file_transfer_s *ft, int fd)
{
	static change_fdguard_fn change; static guarded_close_fn gclose; static int looked;
	if (!looked) { change = (change_fdguard_fn)dlsym(RTLD_DEFAULT, "change_fdguard_np"); gclose = (guarded_close_fn)dlsym(RTLD_DEFAULT, "guarded_close_np"); looked = 1; }
	uint64_t guard = (uint64_t)(uintptr_t)ft;
	bool guarded = change && gclose;
	if (guarded) {
		int fdflags = 0;
		if (change(fd, NULL, 0, &guard, 0xf, &fdflags) == -1) xpc_assert_fail("change_fdguard_np(fd, ((void*)0), 0, &guard, guard_flags, &fd_flags)");
	}
	guarded_close_fn gc = gclose;
	dispatch_io_t io = dispatch_io_create(DISPATCH_IO_STREAM, fd, dispatch_get_global_queue(0, 0), ^(int err) {
		(void)err;
		if (guarded) gc(fd, &guard); else close(fd);
	});
	if (!io) xpc_assert_fail("io");
	return io;
}

static struct xpc_file_transfer_s *create_with_fd_impl(int fd, struct stat *st, done_block completion)
{
	mode_t m = st->st_mode & S_IFMT;
	if (m != S_IFREG && m != S_IFSOCK && m != S_IFIFO) xpc_api_misuse("BUG IN CLIENT OF libxpc: attempt to create file transfer from unusual file type");
	struct xpc_file_transfer_s *ft = xpc_file_transfer_new();
	ft->send_cb = Block_copy(completion);
	ft->flags |= 2;
	xpc_dictionary_set_uint64(ft->props, "s", m == S_IFREG ? (uint64_t)st->st_size : (uint64_t)-1);	// a socket or a pipe has no size
	ft->io = io_for_fd(ft, fd);
	return ft;
}
XPC_EXPORT xpc_object_t xpc_file_transfer_create_with_fd(int fd, done_block completion)
{
	struct stat st;
	memset(&st, 0, sizeof st);
	if (fstat(fd, &st) == -1) xpc_assert_fail("rc");
	mode_t m = st.st_mode & S_IFMT;
	if (m != S_IFREG && m != S_IFSOCK && m != S_IFIFO) return NULL;	// a directory, a device: NULL, the descriptor stays the caller's
	return (xpc_object_t)create_with_fd_impl(fd, &st, completion);
}
XPC_EXPORT xpc_object_t xpc_file_transfer_create_with_path(const char *path, done_block completion)
{
	int fd = open(path, O_RDONLY);
	if (fd == -1) return NULL;
	struct stat st;
	memset(&st, 0, sizeof st);
	if (fstat(fd, &st) == -1) xpc_assert_fail("rc");
	if ((st.st_mode & S_IFMT) != S_IFREG) { close(fd); return NULL; }	// only a regular file
	return (xpc_object_t)create_with_fd_impl(fd, &st, completion);
}

// "Not yet implemented" in Apple's library as well
XPC_EXPORT void xpc_file_transfer_cancel(xpc_object_t ft)
{
	if (!IS_FT(ft)) xpc_wrong_type(ft, XT(file_transfer));
	fprintf(stderr, "Not yet implemented\n");
	__builtin_trap();
}
XPC_EXPORT uint64_t xpc_file_transfer_get_size(xpc_object_t o)
{
	if (!IS_FT(o)) xpc_wrong_type(o, XT(file_transfer));
	return pear_dictionary_get_uint64(((struct xpc_file_transfer_s *)o)->props, "s");
}
XPC_EXPORT uint64_t xpc_file_transfer_get_transfer_id(xpc_object_t o)
{
	if (!IS_FT(o)) xpc_wrong_type(o, XT(file_transfer));
	return ((struct xpc_file_transfer_s *)o)->id;
}
XPC_EXPORT dispatch_io_t xpc_file_transfer_copy_io(xpc_object_t o)
{
	if (!IS_FT(o)) xpc_wrong_type(o, XT(file_transfer));
	struct xpc_file_transfer_s *ft = (void *)o;
	dispatch_retain(ft->io);
	return ft->io;
}

// the receiver: the transport writes the data to the descriptor; completion gets the result
static void write_to_fd_impl(struct xpc_file_transfer_s *ft, int fd, done_block completion)
{
	if (ft->state != XPC_FT_INIT) xpc_assert_fail("self->state == XPC_FILE_TRANSFER_STATE_INIT");
	ft->state = XPC_FT_IN_PROGRESS;
	ft->txn = os_transaction_create("com.apple.xpc.file_transfer.incoming");
	if (!completion) xpc_assert_fail("cb != ((void*)0)");
	ft->write_cb = Block_copy(completion);
	ft->io = io_for_fd(ft, fd);
	// the transport callback is not checked: a transfer that no transport owns stops here, as in Apple's library
	((start_block)ft->start_writing)((xpc_object_t)ft, ft->io);
}
XPC_EXPORT void xpc_file_transfer_write_to_fd(xpc_object_t o, int fd, done_block completion)
{
	if (!IS_FT(o)) xpc_wrong_type(o, XT(file_transfer));
	write_to_fd_impl((struct xpc_file_transfer_s *)o, fd, completion);
}
XPC_EXPORT void xpc_file_transfer_write_to_path(xpc_object_t o, const char *path, done_block completion)
{
	if (!IS_FT(o)) xpc_wrong_type(o, XT(file_transfer));
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);	// 0xa01: an existing file is not overwritten
	if (fd != -1) { write_to_fd_impl((struct xpc_file_transfer_s *)o, fd, completion); return; }
	if (errno == 0) xpc_assert_fail("(*__error()) != 0");
	completion(errno);	// called at once, on this thread
}

XPC_EXPORT void xpc_file_transfer_set_transport_writing_callbacks(xpc_object_t o, start_block start, cancel_block cancel)
{
	if (!IS_FT(o)) xpc_wrong_type(o, XT(file_transfer));
	struct xpc_file_transfer_s *ft = (void *)o;
	if (ft->state != XPC_FT_INIT) xpc_assert_fail("self->state == XPC_FILE_TRANSFER_STATE_INIT");
	if (ft->start_writing) xpc_assert_fail("self->transport_start_writing == ((void*)0)");
	if (ft->cancel_writing) xpc_assert_fail("self->transport_cancel_writing == ((void*)0)");
	ft->start_writing = Block_copy(start);
	ft->cancel_writing = Block_copy(cancel);
}

// the transport is done: the completion block is called on queue with the result, and the transaction ends
static void finished(struct xpc_file_transfer_s *ft, void **slot, dispatch_queue_t q, int err)
{
	if (ft->state != XPC_FT_IN_PROGRESS) xpc_assert_fail("self->state == XPC_FILE_TRANSFER_STATE_IN_PROGRESS");
	ft->state = XPC_FT_DONE;
	done_block cb = (done_block)*slot;
	if (cb) {
		if (!q) xpc_assert_fail("q != ((void*)0)");
		dispatch_async(q, ^{ cb(err); Block_release(cb); });
		*slot = NULL;
	}
	if (!ft->txn) xpc_assert_fail("self->transaction != ((void*)0)");
	xpc_release(ft->txn);
	ft->txn = NULL;
}
XPC_EXPORT void xpc_file_transfer_write_finished(xpc_object_t o, dispatch_queue_t q, int err)
{
	if (!IS_FT(o)) xpc_wrong_type(o, XT(file_transfer));
	finished((struct xpc_file_transfer_s *)o, &((struct xpc_file_transfer_s *)o)->write_cb, q, err);
}
XPC_EXPORT void xpc_file_transfer_send_finished(xpc_object_t o, dispatch_queue_t q, int err)
{
	if (!IS_FT(o)) xpc_wrong_type(o, XT(file_transfer));
	finished((struct xpc_file_transfer_s *)o, &((struct xpc_file_transfer_s *)o)->send_cb, q, err);
}

// libxpc: __xpc_file_transfer_dispose
void xpc_file_transfer_dispose(xpc_object_t o)
{
	struct xpc_file_transfer_s *ft = (void *)o;
	if (ft->state == XPC_FT_IN_PROGRESS) xpc_assert_fail("self->state != XPC_FILE_TRANSFER_STATE_IN_PROGRESS");
	if (ft->write_cb) Block_release(ft->write_cb);
	if (ft->send_cb) Block_release(ft->send_cb);
	if (ft->start_writing) Block_release(ft->start_writing);
	if (ft->cancel_writing) {
		if (ft->state == XPC_FT_INIT) ((cancel_block)ft->cancel_writing)(ft->id);	// the transport never took it: it is told which one went
		Block_release(ft->cancel_writing);
	}
	if (ft->io) { dispatch_io_close(ft->io, 0); dispatch_release(ft->io); }
	xpc_release(ft->props);
}

// libxpc: __xpc_file_transfer_desc, __xpc_file_transfer_debug_desc: the text of xpc_copy_description is the debug one
char *xpc_file_transfer_describe(xpc_object_t o, bool debug)
{
	struct xpc_file_transfer_s *ft = (void *)o;
	char *s = NULL;
	if (debug) asprintf(&s, "<%s: %p> { id = %lld, state = %d, transaction = %s }", "file transfer", (void *)o, (long long)ft->id, ft->state, ft->txn ? "YES" : "NO");
	else asprintf(&s, "<%s> { id = %lld, state = %d, transaction = %s }", "file transfer", (long long)ft->id, ft->state, ft->txn ? "YES" : "NO");
	return s;
}
