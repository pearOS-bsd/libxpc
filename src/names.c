// SPDX-License-Identifier: BSD-2-Clause
// Names of Apple's library that were stubs.  What each does was read in Apple's libxpc (macOS 26.7.2, decompiled) and measured by running
// test/names_test.c with Apple's library; docs/development/LIBXPC.md in pearOS-bsd/docs lists the evidence.
#include "internal.h"
#include <dlfcn.h>
#include <objc/runtime.h>

struct xpc_dict_s;
extern int xpc_fd_dup(xpc_object_t o);
extern size_t xpc_dictionary_get_count(xpc_object_t d);
extern bool pear_dictionary_apply(xpc_object_t o, bool (^f)(const char *, xpc_object_t));
extern void xpc_array_set_value(xpc_object_t a, size_t i, xpc_object_t v);
extern xpc_object_t xpc_array_get_value(xpc_object_t o, size_t i);
extern size_t xpc_array_get_count(xpc_object_t o);
extern xpc_object_t xpc_fd_create(int fd);
extern const char *xpc_string_get_string_ptr(xpc_object_t o);
extern xpc_object_t xpc_data_create(const void *p, size_t n);
extern xpc_object_t xpc_bool_create(bool v);
extern int64_t xpc_int64_get_value(xpc_object_t o);
extern uint64_t xpc_uint64_get_value(xpc_object_t o);
extern double xpc_double_get_value(xpc_object_t o);
extern bool xpc_bool_get_value(xpc_object_t o);
extern const void *xpc_data_get_bytes_ptr(xpc_object_t o);
extern size_t xpc_data_get_length(xpc_object_t o);
extern xpc_object_t xpc_uint64_create(uint64_t v);
extern xpc_object_t xpc_double_create(double v);
extern xpc_object_t xpc_int64_create(int64_t v);

/* ---- API misuse: Apple's library stops the caller with a message ---- */
void xpc_api_misuse(const char *what)
{
	fprintf(stderr, "BUG IN CLIENT OF libxpc: XPC API Misuse: %s\n", what);
	__builtin_trap();	// Apple's __xpc_api_misuse ends in ud2 (SIGILL), the message is in the crash info
}
// "assertion failure" of Apple's library (os_crash_msg): SIGABRT (measured on a file transfer in a state it does not allow)
void xpc_assert_fail(const char *what)
{
	fprintf(stderr, "assertion failure: \"%s\" -> 0\n", what);
	abort();
}
// Apple's message for a call on an object of another type: the names of the Objective-C classes of the given and the required type (nil for NULL)
void xpc_wrong_type(xpc_object_t o, xpc_type_t required)
{
	char buf[256];
	snprintf(buf, sizeof buf, "Given object not of required type. Given: %s, required: %s", o ? class_getName((Class)o->isa) : "nil", class_getName((Class)required));
	xpc_api_misuse(buf);
	__builtin_unreachable();
}
#define IS(o, n) ((o) && (o)->isa == (xpc_type_t)&OBJC_CLASS_$_OS_xpc_##n)
#define REQUIRE(o, n) do { if (!IS(o, n)) xpc_api_misuse("Given object not of required type."); } while (0)

/* ---- xpc_strerror: launchd's errors 107...165 have texts of their own, everything else is strerror (libxpc: _xpc_strerror) ---- */
static const char *const launchd_errors[] = {
	"Malformed bundle",
	"Invalid path",
	"Invalid property list",
	"Invalid or missing service identifier",
	"Invalid or missing Program/ProgramArguments",
	"Could not find specified domain",
	"Could not find specified service",
	"The specified username does not exist",
	"The specified group does not exist",
	"Routine not yet implemented",
	"(n/a)",
	"Bad response from server",
	"Service is disabled",
	"Bad subsystem destination for request",
	"Path not searched for services",
	"Path had bad ownership/permissions",
	"Service stub created",
	"Domain is tearing down",
	"Domain does not support specified action",
	"Request type is no longer supported",
	"The specified service did not ship with the operating system",
	"The specified path is not a bundle",
	"The service was superseded by a later version",
	"The system encountered a condition where behavior was undefined",
	"Out of order requests",
	"Request for stale data",
	"Multiple errors were returned; see stderr",
	"Service cannot load in requested session",
	"Process is not managed",
	"Action not allowed on singleton service",
	"Service does not support the specified action",
	"Service cannot be loaded on this hardware",
	"Service cannot presently execute",
	"Service name is reserved or invalid",
	"Reentrancy avoided",
	"Operation only supported on development builds",
	"Requested entry was cached",
	"Requestor lacks required entitlement",
	"Endpoint is hidden",
	"Domain is in on-demand-only mode",
	"The specified service did not ship in the requestor's bundle",
	"The specified service path was not in the service cache",
	"Could not find a bundle of the given identifier through LaunchServices",
	"Operation not permitted while System Integrity Protection is engaged",
	"A complete hack",
	"Service cannot load in current boot environment",
	"Completely unexpected error",
	"Requestor is not a platform binary",
	"Refusing to execute/trust quarantined program/file",
	"Domain creation with that UID is not allowed anymore",
	"System service is not in system service allow list",
	"Service cannot be loaded on current os variant",
	"Sandbox restriction",
	"Service cannot be loaded with current boot-args",
	"Service cannot be launched because of BTM policy",
	"Codesigning issue",
	"Security policy issue",
	"The executable did not ship in the bundle",
	"Unknown error",
};
XPC_EXPORT char *xpc_strerror(int e)
{
	if (e >= 107 && e <= 165) return (char *)launchd_errors[e - 107];
	return strerror(e);
}

/* ---- replies ---- */
// a received message knows whether its sender waits for an answer, until the reply is made (measured: 0 then)
XPC_EXPORT bool xpc_dictionary_expects_reply(xpc_object_t m)
{
	if (!IS(m, dictionary)) return false;
	struct xpc_dict_s *d = (void *)m;
	return MACH_PORT_VALID(d->reply_port);
}
// sends the reply made by xpc_dictionary_create_reply on the connection of the request (libxpc: xpc_connection_send_message of the reply)
XPC_EXPORT void xpc_dictionary_send_reply(xpc_object_t reply)
{
	REQUIRE(reply, dictionary);
	struct xpc_dict_s *d = (void *)reply;
	if (d->reply_id) xpc_api_misuse("Attempt to send non-message dictionary as reply");	// a received request is not a reply
	if (!xpc_send_reply(reply)) return;	// no one waits for it: nothing to send
}

/* ---- small values ---- */
XPC_EXPORT double xpc_date_get_value_absolute(xpc_object_t o)
{
	if (!IS(o, date)) return 0.0;
	if (((struct xpc_num_s *)o)->absolute) return ((struct xpc_num_s *)o)->v.d;
	return (double)((struct xpc_num_s *)o)->v.i / 1000000000.0 - 978307200.0;	// seconds since 2001-01-01
}
XPC_EXPORT xpc_object_t xpc_string_create_no_copy(const char *s)
{
	struct xpc_string_s *o = xpc_alloc(XT(string), sizeof *o);
	o->s = (char *)s;
	o->len = strlen(s);
	o->borrowed = true;
	return (xpc_object_t)o;
}
XPC_EXPORT int xpc_endpoint_compare(xpc_object_t a, xpc_object_t b)
{
	REQUIRE(a, endpoint);
	REQUIRE(b, endpoint);
	mach_port_t x = ((struct xpc_port_s *)a)->port, y = ((struct xpc_port_s *)b)->port;
	return (x > y) - (x < y);
}
// a process with a container (the app sandbox) has a path for it (libxpc: sandbox_container_path_for_pid, asked once)
XPC_EXPORT bool _xpc_runtime_is_app_sandboxed(void)
{
	static dispatch_once_t once;
	static bool sandboxed;
	dispatch_once(&once, ^{
		int (*path_for_pid)(pid_t, char *, size_t) = (int (*)(pid_t, char *, size_t))dlsym(RTLD_DEFAULT, "sandbox_container_path_for_pid");
		char buf[1024] = "";
		if (path_for_pid && path_for_pid(getpid(), buf, sizeof buf) == 0 && buf[0]) sandboxed = true;
	});
	return sandboxed;
}
// a boolean of its own, which can be changed (the constants true and false cannot)
XPC_EXPORT xpc_object_t _xpc_bool_create_distinct(bool v)
{
	struct xpc_bool_s *o = xpc_alloc(XT(bool), sizeof *o);
	o->v = v;
	return (xpc_object_t)o;
}

/* ---- launch_data: the old API of launchd's liblaunch, over XPC objects as in Apple's libxpc (measured with test/names_test.c) ---- */
enum { LD_DICTIONARY = 1, LD_ARRAY, LD_FD, LD_INTEGER, LD_REAL, LD_BOOL, LD_STRING, LD_OPAQUE, LD_ERRNO, LD_MACHPORT };
typedef xpc_object_t launch_data_t;

XPC_EXPORT launch_data_t launch_data_alloc(int t)
{
	switch (t) {
	case LD_DICTIONARY: return xpc_dictionary_create(NULL, NULL, 0);
	case LD_ARRAY: return xpc_array_create(NULL, 0);
	case LD_OPAQUE: return xpc_data_create(NULL, 0);
	case LD_STRING: return xpc_string_create("");
	case LD_BOOL: return _xpc_bool_create_distinct(false);
	case LD_INTEGER: return xpc_int64_create(0);
	case LD_REAL: return xpc_double_create(0);
	case LD_ERRNO: return xpc_uint64_create(0);
	}
	xpc_api_misuse("You cannot create a launch_data_t of this type anymore");
}
XPC_EXPORT int launch_data_get_type(launch_data_t d)
{
	if (IS(d, dictionary)) return LD_DICTIONARY;
	if (IS(d, array)) return LD_ARRAY;
	if (IS(d, fd)) return LD_FD;
	if (IS(d, int64)) return LD_INTEGER;
	if (IS(d, double)) return LD_REAL;
	if (IS(d, bool)) return LD_BOOL;
	if (IS(d, string)) return LD_STRING;
	if (IS(d, data)) return LD_OPAQUE;
	if (IS(d, uint64)) return LD_ERRNO;
	if (IS(d, mach_recv)) return LD_MACHPORT;
	xpc_api_misuse("Unknown xpc_type_t, this should not happen");
}
XPC_EXPORT void launch_data_free(launch_data_t d) { xpc_release(d); }
XPC_EXPORT launch_data_t launch_data_copy(launch_data_t d) { return xpc_copy(d); }

XPC_EXPORT size_t launch_data_dict_get_count(launch_data_t d) { return xpc_dictionary_get_count(d); }
XPC_EXPORT bool launch_data_dict_insert(launch_data_t d, launch_data_t what, const char *key) { xpc_dictionary_set_value(d, key, what); return true; }
XPC_EXPORT launch_data_t launch_data_dict_lookup(launch_data_t d, const char *key) { return xpc_dictionary_get_value(d, key); }
XPC_EXPORT bool launch_data_dict_remove(launch_data_t d, const char *key) { xpc_dictionary_set_value(d, key, NULL); return true; }
XPC_EXPORT void launch_data_dict_iterate(launch_data_t d, void (*cb)(launch_data_t, const char *, void *), void *ctx)
{
	pear_dictionary_apply(d, ^bool(const char *k, xpc_object_t v) { cb(v, k, ctx); return true; });
}
XPC_EXPORT bool launch_data_array_set_index(launch_data_t a, launch_data_t what, size_t i) { xpc_array_set_value(a, i, what); return true; }
XPC_EXPORT launch_data_t launch_data_array_get_index(launch_data_t a, size_t i) { return xpc_array_get_value(a, i); }
XPC_EXPORT size_t launch_data_array_get_count(launch_data_t a) { return xpc_array_get_count(a); }

XPC_EXPORT launch_data_t launch_data_new_integer(long long n) { return xpc_int64_create(n); }
XPC_EXPORT launch_data_t launch_data_new_bool(bool b) { return xpc_bool_create(b); }
XPC_EXPORT launch_data_t launch_data_new_real(double r) { return xpc_double_create(r); }
XPC_EXPORT launch_data_t launch_data_new_string(const char *s) { return xpc_string_create(s); }
XPC_EXPORT launch_data_t launch_data_new_opaque(const void *p, size_t n) { return xpc_data_create(p, n); }
XPC_EXPORT launch_data_t launch_data_new_errno(int e) { return xpc_uint64_create((uint64_t)e); }
XPC_EXPORT launch_data_t launch_data_new_fd(int fd) { return xpc_fd_create(fd); }
XPC_EXPORT launch_data_t launch_data_new_machport(mach_port_t p)
{
	struct xpc_port_s *o = xpc_alloc(XT(mach_recv), sizeof *o);
	o->port = p;
	return (xpc_object_t)o;
}

// what Apple's library does with the setters (measured): integers and the constants true and false cannot be set (the process stops),
// a real and a string can always be set, an opaque only while it is empty, an errno never changes
XPC_EXPORT bool launch_data_set_integer(launch_data_t d, long long n) { (void)d; (void)n; __builtin_trap(); }
XPC_EXPORT bool launch_data_set_bool(launch_data_t d, bool b)
{
	if (!IS(d, bool) || d->ref_cnt == XPC_GLOBAL_REFCNT) __builtin_trap();
	((struct xpc_bool_s *)d)->v = b;
	return true;
}
XPC_EXPORT bool launch_data_set_real(launch_data_t d, double r)
{
	if (IS(d, double)) ((struct xpc_num_s *)d)->v.d = r;
	return true;
}
XPC_EXPORT bool launch_data_set_string(launch_data_t d, const char *s)
{
	if (!IS(d, string)) return true;
	struct xpc_string_s *o = (void *)d;
	char *n = strdup(s);
	if (!n) abort();
	if (!o->borrowed) free(o->s);
	o->s = n; o->len = strlen(s); o->borrowed = false;
	return true;
}
XPC_EXPORT bool launch_data_set_opaque(launch_data_t d, const void *p, size_t n)
{
	if (!IS(d, data)) return true;
	struct xpc_data_s *o = (void *)d;
	if (o->len) return true;
	void *c = malloc(n ? n : 1);
	if (!c) abort();
	memcpy(c, p, n);
	free(o->p);
	o->p = c; o->len = n;
	return true;
}
XPC_EXPORT bool launch_data_set_errno(launch_data_t d, int e) { (void)d; (void)e; return true; }

XPC_EXPORT long long launch_data_get_integer(launch_data_t d) { return xpc_int64_get_value(d); }
XPC_EXPORT bool launch_data_get_bool(launch_data_t d) { return xpc_bool_get_value(d); }
XPC_EXPORT double launch_data_get_real(launch_data_t d) { return xpc_double_get_value(d); }
XPC_EXPORT const char *launch_data_get_string(launch_data_t d) { return xpc_string_get_string_ptr(d); }
XPC_EXPORT void *launch_data_get_opaque(launch_data_t d) { return (void *)xpc_data_get_bytes_ptr(d); }
XPC_EXPORT size_t launch_data_get_opaque_size(launch_data_t d) { return xpc_data_get_length(d); }
XPC_EXPORT int launch_data_get_errno(launch_data_t d) { return (int)xpc_uint64_get_value(d); }
XPC_EXPORT int launch_data_get_fd(launch_data_t d) { return xpc_fd_dup(d); }
XPC_EXPORT mach_port_t launch_data_get_machport(launch_data_t d) { return IS(d, mach_recv) ? ((struct xpc_port_s *)d)->port : MACH_PORT_NULL; }

// the old wire format of launchd is gone: Apple's library packs nothing, unpacks nothing and has no descriptor to wait on (measured)
XPC_EXPORT size_t launch_data_pack(launch_data_t d, void *where, size_t len, int *fd_where, size_t *fd_cnt) { (void)d; (void)where; (void)len; (void)fd_where; (void)fd_cnt; return 0; }
XPC_EXPORT launch_data_t launch_data_unpack(void *data, size_t size, int *fds, size_t fd_cnt, size_t *data_offset, size_t *fd_offset)
{
	(void)data; (void)size; (void)fds; (void)fd_cnt; (void)data_offset; (void)fd_offset;
	return NULL;
}
XPC_EXPORT int launch_get_fd(void) { return -1; }

// xpc_dictionary_handoff_reply(original, queue, handler) (libxpc: __xpc_mach_message_request_handoff_reply, decompiled): a request that waits for a reply goes to
// dispatch_mach_handoff_reply(queue, reply port, handler): the handler runs on the queue after the callout of the channel that delivered the request, and
// libdispatch lends the priority of the waiting sender to it.  That is legal only inside the callout of a dispatch_mach channel: ours receives connections with one
// (connection.c); a request that came another way (xpc_pipe_receive, the reply of a message) goes to dispatch_async, as a request without a reply to give does in
// Apple's library (measured, test/handoff_test.c).
static mach_port_t handoff_port(xpc_object_t original)
{
	if (!original || original->isa != XT(dictionary)) xpc_api_misuse("Given object not of required type.");
	struct xpc_dict_s *d = (void *)original;
	if (!d->conn) xpc_api_misuse("XPC Dictionary is not a message");
	return d->reply_port;
}
XPC_EXPORT void xpc_dictionary_handoff_reply(xpc_object_t original, dispatch_queue_t queue, dispatch_block_t handler)
{
	mach_port_t p = handoff_port(original);
	if (MACH_PORT_VALID(p) && dispatch_mach_can_handoff_4libxpc()) dispatch_mach_handoff_reply(queue, p, handler);
	else dispatch_async(queue, handler);
}
XPC_EXPORT void xpc_dictionary_handoff_reply_f(xpc_object_t original, dispatch_queue_t queue, void *context, dispatch_function_t function)
{
	mach_port_t p = handoff_port(original);
	if (MACH_PORT_VALID(p) && dispatch_mach_can_handoff_4libxpc()) dispatch_mach_handoff_reply_f(queue, p, context, function);
	else dispatch_async_f(queue, context, function);
}

// xpc_dictionary_send_reply_4SWIFT(original, reply) (libxpc, decompiled): the reply is sent as it is when it was made by xpc_dictionary_create_reply; a plain dictionary is
// copied into a reply of the original (Swift builds the reply as a plain dictionary)
XPC_EXPORT void xpc_dictionary_send_reply_4SWIFT(xpc_object_t original, xpc_object_t reply)
{
	extern xpc_object_t xpc_dictionary_create_reply(xpc_object_t);
	extern bool pear_dictionary_apply(xpc_object_t o, bool (^f)(const char *, xpc_object_t));
	extern void xpc_dictionary_set_value(xpc_object_t, const char *, xpc_object_t);
	if (!original || original->isa != XT(dictionary)) xpc_api_misuse("Given object not of required type. Given: nil, required: dictionary");
	struct xpc_dict_s *o = (void *)original;
	if (!o->conn) xpc_api_misuse("Attempting to merge reply with non-received dictionary");
	if (!reply || reply->isa != XT(dictionary)) xpc_api_misuse("Given object not of required type. Given: nil, required: dictionary");
	struct xpc_dict_s *r = (void *)reply;
	if (!r->reply_id && MACH_PORT_VALID(r->reply_port)) { xpc_dictionary_send_reply(reply); return; }
	if (!MACH_PORT_VALID(o->reply_port)) xpc_api_misuse("Attempting to send reply dictionary without valid reply port. Did you call xpc_dictionary_create_reply() or XPCDictionary.createReply()?");
	xpc_object_t nr = xpc_dictionary_create_reply(original);
	pear_dictionary_apply(reply, ^bool(const char *k, xpc_object_t v) { xpc_dictionary_set_value(nr, k, v); return true; });
	xpc_dictionary_send_reply(nr);
	xpc_release(nr);
}
