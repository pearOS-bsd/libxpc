// SPDX-License-Identifier: BSD-2-Clause
// xpc_copy_description: the layout of Apple's text (observed on macOS 26, docs/WIRE.md).  Addresses differ from run to run on the Mac too.
#include "internal.h"
#include <fcntl.h>
#include <stdarg.h>
#include <sys/param.h>
#include <time.h>

extern int fileport_makefd(mach_port_t);
XPC_EXPORT size_t xpc_array_get_count(xpc_object_t);
XPC_EXPORT xpc_object_t xpc_array_get_value(xpc_object_t, size_t);

struct buf { char *p; size_t n, cap; };
static void add(struct buf *b, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (b->n + n + 1 > b->cap) {
		b->cap = (b->n + n + 1) * 2;
		b->p = realloc(b->p, b->cap);
		if (!b->p) abort();
	}
	va_start(ap, fmt);
	vsnprintf(b->p + b->n, n + 1, fmt, ap);
	va_end(ap);
	b->n += n;
}
static void tabs(struct buf *b, int n) { while (n--) add(b, "\t"); }

static void describe(struct buf *b, xpc_object_t o, int depth)
{
	xpc_type_t t = o->isa;
	if (t == XT(file_transfer)) {	// libxpc: __xpc_file_transfer_debug_desc: the whole text
		char *d = xpc_file_transfer_describe(o, true);
		add(b, "%s", d);
		free(d);
		return;
	}
	add(b, "<%s: %p>", xpc_type_get_name(t), o);
	if (t == XT(dictionary) || t == XT(error)) {
		struct xpc_dict_s *d = (void *)o;
		if (t == XT(error)) b->n = 0, add(b, "<dictionary: %p>", o);
		add(b, " { count = %zu, transaction: 0, voucher = 0x0, contents =\n", d->n);
		for (size_t i = 0; i < d->n; i++) {
			tabs(b, depth + 1);
			add(b, "\"%s\" => ", d->e[i].key);
			describe(b, d->e[i].val, depth + 1);
			add(b, "\n");
		}
		tabs(b, depth);
		add(b, "}");
	} else if (t == XT(array)) {
		struct xpc_array_s *a = (void *)o;
		add(b, " { count = %zu, capacity = %zu, contents =\n", a->n, a->cap);
		for (size_t i = 0; i < a->n; i++) {
			tabs(b, depth + 1);
			add(b, "%zu: ", i);
			describe(b, a->v[i], depth + 1);
			add(b, "\n");
		}
		tabs(b, depth);
		add(b, "}");
	} else if (t == XT(bool)) {
		add(b, ": %s", ((struct xpc_bool_s *)o)->v ? "true" : "false");
	} else if (t == XT(null)) {
		add(b, ": null-object");
	} else if (t == XT(int64)) {
		add(b, ": %lld", (long long)((struct xpc_num_s *)o)->v.i);
	} else if (t == XT(uint64)) {
		add(b, ": %llu", (unsigned long long)((struct xpc_num_s *)o)->v.u);
	} else if (t == XT(double)) {
		add(b, ": %f", ((struct xpc_num_s *)o)->v.d);
	} else if (t == XT(date)) {
		time_t s = xpc_date_get_value(o) / 1000000000;
		struct tm tm;
		char str[64] = "";
		localtime_r(&s, &tm);
		strftime(str, sizeof str, "%a %b %d %H:%M:%S %Y %Z", &tm);
		add(b, " %s (approx)", str);
	} else if (t == XT(string)) {
		struct xpc_string_s *s = (void *)o;
		add(b, " { string cache = %p, length = %zu, contents = \"%s\" }", (void *)s->cache, s->len, s->s);
	} else if (t == XT(data)) {
		struct xpc_data_s *d = (void *)o;
		add(b, ": { length = %zu bytes, contents = 0x", d->len);
		for (size_t i = 0; i < d->len && i < 64; i++) add(b, "%02x", ((unsigned char *)d->p)[i]);
		add(b, "%s }", d->len > 64 ? "..." : "");
	} else if (t == XT(uuid)) {
		const unsigned char *u = ((struct xpc_uuid_s *)o)->u;
		add(b, " %02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
		    u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
	} else if (t == XT(fd)) {
		int fd = fileport_makefd(((struct xpc_port_s *)o)->port);
		char path[MAXPATHLEN] = "";
		if (fd >= 0) { fcntl(fd, F_GETPATH, path); close(fd); }
		add(b, " { type = (invalid descriptor), path = %s }", path);
	} else if (t == XT(shmem)) {
		uint64_t n = ((struct xpc_shmem_s *)o)->size;
		add(b, ": %llu bytes (%llu pages)", (unsigned long long)n, (unsigned long long)(n / vm_page_size));
	} else if (t == XT(mach_send)) {
		mach_port_t p = ((struct xpc_port_s *)o)->port;
		mach_port_urefs_t urefs = 0;
		mach_port_get_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND, &urefs);
		add(b, " { name = %u, right = send, urefs = %u }", p, urefs);
	} else if (t == XT(mach_recv)) {
		// libxpc: __xpc_mach_recv_desc: the right is looked up in our space
		mach_port_t p = ((struct xpc_port_s *)o)->port;
		const char *right;
		if (p == (mach_port_t)-1) right = "(consumed)";
		else {
			mach_port_urefs_t urefs = 0;
			kern_return_t kr = mach_port_get_refs(mach_task_self(), p, MACH_PORT_RIGHT_RECEIVE, &urefs);
			right = kr == 0 ? "receive" : kr == 15 ? "(none)" : kr == 17 ? "(consumed)" : "(invalid)";
		}
		add(b, " { name = 0x%x, right = %s }", p, right);
	} else if (t == XT(mach_send_once)) {
		// libxpc: __xpc_mach_send_once_desc
		mach_port_t p = ((struct xpc_port_s *)o)->port;
		mach_port_urefs_t urefs = 0;
		kern_return_t kr = mach_port_get_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND_ONCE, &urefs);
		const char *right = kr == 0 ? "send once" : kr == 15 ? "(none)" : kr == 17 ? (mach_port_get_refs(mach_task_self(), p, MACH_PORT_RIGHT_DEAD_NAME, &urefs) == 0 ? "dead-name" : "(invalid)") : "(invalid)";
		add(b, " { name = 0x%x, right = %s }", p, right);
	} else if (t == XT(connection)) {
		add(b, " { connection = %p }", o);
	} else if (t == XT(rich_error)) {
		// measured: the whole text is this one (_xpc_rich_error_desc), without the "<type: address>" head
		b->n = 0;
		add(b, "Can Retry: %d. Description:\"%s\"", ((struct xpc_rich_error_s *)o)->can_retry, ((struct xpc_rich_error_s *)o)->s);
	}
}
XPC_EXPORT char *xpc_copy_description(xpc_object_t o)
{
	if (!o) *(volatile char *)0 = 0;
	struct buf b = { 0 };
	if (!o) return strdup("<null>");
	describe(&b, o, 0);
	return b.p;
}

/* ---- the short and the clean description (decompiled: _xpc_copy_short_description and _xpc_copy_clean_description call the type's own function;
   measured on every value type with test/desc_test.c): a value prints as itself, a dictionary as {key => value} and an array with its children
   in the clean form; the short form of an array is only its count.  Types not measured (fd, shmem, mach ports, connections...) print as xpc_copy_description. */
static void plain(struct buf *b, xpc_object_t o, int depth, bool clean)
{
	xpc_type_t t = o->isa;
	if (t == XT(null)) add(b, "NULL");
	else if (t == XT(bool)) add(b, "%s", ((struct xpc_bool_s *)o)->v ? "true" : "false");
	else if (t == XT(int64)) add(b, "%lld", (long long)((struct xpc_num_s *)o)->v.i);
	else if (t == XT(uint64)) add(b, "%llu", (unsigned long long)((struct xpc_num_s *)o)->v.u);
	else if (t == XT(double)) add(b, "%f", ((struct xpc_num_s *)o)->v.d);
	else if (t == XT(string)) add(b, "%s", ((struct xpc_string_s *)o)->s);
	else if (t == XT(data)) {
		struct xpc_data_s *d = (void *)o;
		add(b, "0x");
		for (size_t i = 0; i < d->len; i++) add(b, "%02x", ((unsigned char *)d->p)[i]);
	} else if (t == XT(date)) {
		time_t s = xpc_date_get_value(o) / 1000000000;
		struct tm tm;
		char str[64] = "";
		localtime_r(&s, &tm);
		strftime(str, sizeof str, "%a %b %d %H:%M:%S %Y %Z", &tm);
		add(b, "%s", str);
	} else if (t == XT(uuid)) {
		const unsigned char *u = ((struct xpc_uuid_s *)o)->u;
		add(b, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
		    u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
	} else if (t == XT(dictionary) || t == XT(error)) {
		struct xpc_dict_s *d = (void *)o;
		add(b, "{\n");
		for (size_t i = 0; i < d->n; i++) {
			tabs(b, depth + 1);
			add(b, "%s => ", d->e[i].key);
			plain(b, d->e[i].val, depth + 1, true);
			add(b, "\n");
		}
		tabs(b, depth);
		add(b, "}");
	} else if (t == XT(array)) {
		struct xpc_array_s *a = (void *)o;
		if (!clean) { add(b, "[<count = %zu>]", a->n); return; }
		add(b, "[<capacity = %zu>\n", a->cap);
		for (size_t i = 0; i < a->n; i++) {
			tabs(b, depth + 1);
			add(b, "%zu: ", i);
			plain(b, a->v[i], depth + 1, true);
			add(b, "\n");
		}
		tabs(b, depth);
		add(b, "]");
	} else if (t == XT(file_transfer)) {
		char *d = xpc_file_transfer_describe(o, false);	// libxpc: __xpc_file_transfer_desc
		add(b, "%s", d);
		free(d);
	} else describe(b, o, depth);
}
XPC_EXPORT char *xpc_copy_short_description(xpc_object_t o) { struct buf b = { 0 }; plain(&b, o, 0, false); return b.p ? b.p : strdup(""); }
XPC_EXPORT char *xpc_copy_clean_description(xpc_object_t o) { struct buf b = { 0 }; plain(&b, o, 0, true); return b.p ? b.p : strdup(""); }
XPC_EXPORT char *xpc_copy_debug_description(xpc_object_t o) { return xpc_copy_description(o); }	// measured: the same text as xpc_copy_description
