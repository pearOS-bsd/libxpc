// SPDX-License-Identifier: BSD-2-Clause
// Names of Apple's libxpc that were stubs (round 5, agent E): value helpers, the binary preferences (xpc_binprefs_*) and the pack/unpack of a launchd spawn
// attribute blob, mach right objects.  Each was read in Apple's libxpc (macOS 26.7.2, decompiled: tmp/xpc.dis) and measured with test/values2_test.c
// (Apple's and ours print the same).
#include "internal.h"
#include <math.h>
#include <spawn.h>
#include <mach/machine.h>

extern xpc_type_t xpc_get_type(xpc_object_t);
extern const char *xpc_type_get_name(xpc_type_t);
extern xpc_object_t xpc_dictionary_get_remote_connection(xpc_object_t);
extern xpc_object_t xpc_dictionary_get_value(xpc_object_t, const char *);
extern xpc_object_t xpc_array_get_value(xpc_object_t, size_t);
extern xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t);
extern bool pear_dictionary_apply(xpc_object_t o, bool (^f)(const char *, xpc_object_t));
extern int posix_spawnattr_setarchpref_np(posix_spawnattr_t *, size_t, cpu_type_t *, cpu_subtype_t *, size_t *);

#define IS(o, n) ((o) && (o)->isa == (xpc_type_t)&OBJC_CLASS_$_OS_xpc_##n)
// Apple's message for a call on an object of another type (the class names of the given and the required type)
static void wrong_type(xpc_object_t o, xpc_type_t required) __attribute__((noreturn));
static void wrong_type(xpc_object_t o, xpc_type_t required)
{
	char buf[256];
	snprintf(buf, sizeof buf, "Given object not of required type. Given: %s, required: %s", xpc_type_get_name(xpc_get_type(o)), xpc_type_get_name(required));
	xpc_api_misuse(buf);
}
// "assertion failure" of Apple's library: the process is stopped (os_crash_msg, ud2)
static void assertion_failure(const char *what) __attribute__((noreturn));
static void assertion_failure(const char *what)
{
	fprintf(stderr, "assertion failure: \"%s\" -> 0\n", what);
	abort();	// measured: SIGABRT
}

/* ---- values that are changed in place (launch_data's setters) ---- */
XPC_EXPORT void _xpc_bool_set_value(xpc_object_t o, bool v) { ((struct xpc_bool_s *)o)->v = v; }
XPC_EXPORT void _xpc_double_set_value(xpc_object_t o, double v) { ((struct xpc_num_s *)o)->v.d = v; }
XPC_EXPORT void _xpc_int64_set_value(xpc_object_t o, int64_t v)
{
	(void)o; (void)v;
	xpc_api_misuse("This function, long deprecated, is no longer supported. Please stop using launch_data (or at least switch to launch_data_new_integer).");
}
XPC_EXPORT void _xpc_string_set_value(xpc_object_t o, const char *s)
{
	struct xpc_string_s *x = (void *)o;
	char *n = strdup(s);
	if (!n) return;
	size_t len = strlen(n);
	if (((len & ~(size_t)3) + 8) > 0xffffffffu - 7) xpc_api_misuse("Unreasonably large string");	// libxpc keeps the size in 32 bits
	if (!x->borrowed) free(x->s);
	x->borrowed = false;
	x->s = n;
	x->len = len;
}
XPC_EXPORT void _xpc_data_set_value(xpc_object_t o, const void *p, size_t n)
{
	struct xpc_data_s *d = (void *)o;
	void *m = malloc(n ? n : 1);
	if (!m) abort();
	if (n) memcpy(m, p, n);
	free(d->p);
	d->p = m;
	d->set_len = n;	// xpc_data_get_length keeps the old size (measured), the pointer and length call and the bytes see the new ones
	d->is_set = true;
}
XPC_EXPORT bool xpc_data_get_bytes_ptr_and_length(xpc_object_t o, const void **ptr, size_t *len)
{
	*ptr = NULL;
	*len = 0;
	if (!IS(o, data)) return false;
	struct xpc_data_s *d = (void *)o;
	*ptr = d->p;
	*len = d->is_set ? d->set_len : d->len;
	return true;
}
XPC_EXPORT size_t xpc_data_get_inline_max(void) { return 0; }

/* ---- dates that are seconds since 2001 (a double) ---- */
XPC_EXPORT xpc_object_t xpc_date_create_absolute(double seconds)
{
	struct xpc_num_s *o = xpc_alloc(XT(date), sizeof *o);
	o->v.d = seconds;
	o->absolute = true;
	return (xpc_object_t)o;
}
XPC_EXPORT bool xpc_date_is_int64_range(xpc_object_t o)
{
	if (!IS(o, date)) return false;
	struct xpc_num_s *d = (void *)o;
	if (!d->absolute) return true;
	return fabs((d->v.d + 978307200.0) * 1000000000.0) <= 9.223372036854776e+18;
}

/* ---- applier functions ---- */
XPC_EXPORT void xpc_array_apply_f(xpc_object_t o, void *context, bool (*applier)(size_t, xpc_object_t, void *))
{
	struct xpc_array_s *a = (void *)o;
	if (!a->n) return;
	size_t n = a->n;
	for (size_t i = 0; i < a->n; i++) {
		applier(i, a->v[i], context);	// Apple's loop does not look at the result
		if (a->n != n) xpc_api_misuse("Array mutated during iteration");
	}
}
// the applier's result is not looked at (measured: all entries are visited whatever it returns)
XPC_EXPORT void xpc_dictionary_apply_f(xpc_object_t o, void *context, bool (*applier)(const char *, xpc_object_t, void *))
{
	pear_dictionary_apply(o, ^bool(const char *k, xpc_object_t v) { applier(k, v, context); return true; });
}
XPC_EXPORT xpc_object_t xpc_dictionary_get_connection(xpc_object_t o)
{
	if (!IS(o, dictionary)) return NULL;
	return xpc_dictionary_get_remote_connection(o);
}
XPC_EXPORT xpc_connection_t xpc_dictionary_create_connection(xpc_object_t d, const char *key)
{
	xpc_object_t v = xpc_dictionary_get_value(d, key);
	if (!v || v->isa != XT(endpoint)) return NULL;
	return xpc_connection_create_from_endpoint(v);
}
XPC_EXPORT xpc_connection_t xpc_array_create_connection(xpc_object_t a, size_t i)
{
	xpc_object_t v = xpc_array_get_value(a, i);
	if (!v || v->isa != XT(endpoint)) return NULL;
	return xpc_connection_create_from_endpoint(v);
}
XPC_EXPORT char *xpc_dictionary_copy_basic_description(xpc_object_t o)
{
	char buf[256];
	memset(buf, 0, sizeof buf);
	int n = snprintf(buf, sizeof buf, "<%s: %p>", "dictionary", (void *)o);
	if (n > 255) n = 255;
	snprintf(buf + n, sizeof buf - (size_t)n, ", subtype = %d, count = %u", 0, (unsigned)((struct xpc_dict_s *)o)->n);
	return strdup(buf);
}

/* ---- binary preferences (libxpc: xpc_binprefs, 0x24 bytes: 4 cpu types, 4 subtypes, a count) ---- */
struct binprefs { uint32_t type[4], subtype[4]; uint32_t count; };
XPC_EXPORT struct binprefs *xpc_binprefs_alloc(void) { return calloc(1, sizeof(struct binprefs)); }
XPC_EXPORT void xpc_binprefs_init(struct binprefs *b) { memset(b, 0, sizeof *b); }
XPC_EXPORT void xpc_binprefs_add(struct binprefs *b, cpu_type_t type, cpu_subtype_t subtype)
{
	if (b->count >= 4) return;	// _os_assumes_log: Apple logs and goes on
	b->type[b->count] = (uint32_t)type;
	b->subtype[b->count] = (uint32_t)subtype;
	b->count++;
}
XPC_EXPORT struct binprefs *xpc_binprefs_copy(const struct binprefs *b)
{
	struct binprefs *c = malloc(sizeof *c);
	if (c) memcpy(c, b, sizeof *c);
	return c;
}
XPC_EXPORT uint32_t xpc_binprefs_count(const struct binprefs *b) { return b->count; }
XPC_EXPORT cpu_type_t xpc_binprefs_cpu_type(const struct binprefs *b, uint32_t i)
{
	if (i >= b->count) assertion_failure("i < self->xb_count");
	return (cpu_type_t)b->type[i];
}
XPC_EXPORT cpu_subtype_t xpc_binprefs_cpu_subtype(const struct binprefs *b, uint32_t i)
{
	if (i >= b->count) assertion_failure("i < self->xb_count");
	return (cpu_subtype_t)b->subtype[i];
}
XPC_EXPORT bool xpc_binprefs_is_noop(const struct binprefs *b) { return b->count == 0 || b->type[0] == 0xffffffffu; }
XPC_EXPORT bool xpc_binprefs_equal(const struct binprefs *a, const struct binprefs *b)
{
	if (!a || !b) return !a && !b;
	if (a->count != b->count) return false;
	for (uint32_t i = 0; i < a->count; i++)
		if (xpc_binprefs_cpu_type(a, i) != xpc_binprefs_cpu_type(b, i) || xpc_binprefs_cpu_subtype(a, i) != xpc_binprefs_cpu_subtype(b, i)) return false;
	return true;
}
XPC_EXPORT void xpc_binprefs_set_psattr(const struct binprefs *b, posix_spawnattr_t *attr)
{
	if (posix_spawnattr_setarchpref_np(attr, b->count, (cpu_type_t *)b->type, (cpu_subtype_t *)b->subtype, NULL))
		assertion_failure("posix_spawnattr_setarchpref_np(psattr, self->xb_count, self->xb_cpu_types, self->xb_cpu_subtypes, ((void*)0))");
}
XPC_EXPORT char *xpc_binprefs_copy_description(const struct binprefs *b)
{
	if (!b) return strdup("(null)");
	char *s = NULL;
	size_t cap = 0, len = 0;
	FILE *f = open_memstream(&s, &cap);
	fprintf(f, "%d: [", (int)b->count);
	for (uint32_t i = 0; i < b->count; i++) {
		if (i) fprintf(f, ", ");
		fprintf(f, "%d.%d", (int)xpc_binprefs_cpu_type(b, i), (int)xpc_binprefs_cpu_subtype(b, i));
	}
	fprintf(f, "]");
	fclose(f);
	(void)len;
	return s;
}

/* ---- the blob of the spawn attributes that launchd takes (libxpc: _xpc_spawnattr_*): strings and bytes at offset 0x121 ---- */
#define SPAWN_DATA(base) ((char *)(base) + 0x121)
XPC_EXPORT void _xpc_spawnattr_pack_bytes(void *base, uint32_t *off, size_t *remaining, const void *bytes, uint32_t len)
{
	memcpy(SPAWN_DATA(base) + *off, bytes, len);
	*off += len;
	*remaining -= len;
}
XPC_EXPORT void _xpc_spawnattr_pack_string(void *base, uint32_t *off, size_t *remaining, const char *s)
{
	strcpy(SPAWN_DATA(base) + *off, s);
	size_t n = strlen(s) + 1;
	*off += (uint32_t)n;
	*remaining -= n;
}
XPC_EXPORT void _xpc_spawnattr_pack_string_fragment(void *base, uint32_t *off, size_t *remaining, const char *s)
{
	strcpy(SPAWN_DATA(base) + *off, s);
	size_t n = strlen(s);
	*off += (uint32_t)n;
	*remaining -= n;
}
XPC_EXPORT const void *_xpc_spawnattr_unpack_bytes(void *base, size_t size, uint32_t off, uint32_t len)
{
	if (size <= off || size - off < len) return NULL;
	return SPAWN_DATA(base) + off;
}
XPC_EXPORT const char *_xpc_spawnattr_unpack_string(void *base, size_t size, uint32_t off)
{
	if (size <= off) return NULL;
	size_t room = size - off;
	const char *s = SPAWN_DATA(base) + off;
	return strnlen(s, room) + 1 <= room ? s : NULL;
}
XPC_EXPORT const char *_xpc_spawnattr_unpack_strings(void *base, size_t size, uint32_t off, const char **out, size_t count)
{
	if (size <= off) return NULL;
	uint32_t o = off;
	for (size_t i = 0; i < count; i++) {
		size_t room = size - o;
		const char *s = SPAWN_DATA(base) + o;
		size_t n = strnlen(s, room) + 1;
		if (n > room) return NULL;
		o += (uint32_t)n;
		out[i] = s;
	}
	return out[0];
}
XPC_EXPORT size_t _xpc_spawnattr_binprefs_size(const struct binprefs *b) { return (size_t)xpc_binprefs_count(b) * 8; }
XPC_EXPORT void _xpc_spawnattr_binprefs_pack(void *base, const struct binprefs *b, uint32_t *off, size_t *remaining)
{
	uint32_t n = xpc_binprefs_count(b);
	*(uint32_t *)((char *)base + 0x44) = n;
	size_t size = 0;
	if (n) {
		*(uint32_t *)((char *)base + 0x48) = *off;
		for (uint32_t i = 0; i < n; i++) {
			((uint32_t *)(SPAWN_DATA(base) + *off))[2 * i] = (uint32_t)xpc_binprefs_cpu_type(b, i);
			((uint32_t *)(SPAWN_DATA(base) + *off))[2 * i + 1] = (uint32_t)xpc_binprefs_cpu_subtype(b, i);
		}
		size = (size_t)n * 8;
	} else *(uint32_t *)((char *)base + 0x48) = 0;
	*off += (uint32_t)size;
	*remaining -= size;
}
XPC_EXPORT struct binprefs *_xpc_spawnattr_binprefs_unpack(void *base, size_t size)
{
	uint32_t n = *(uint32_t *)((char *)base + 0x44);
	if (!n) return NULL;
	uint32_t off = *(uint32_t *)((char *)base + 0x48);
	if ((size_t)n * 8 > size - off) return NULL;
	struct binprefs *b = xpc_binprefs_alloc();
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t *p = (const uint32_t *)(SPAWN_DATA(base) + off);
		xpc_binprefs_add(b, (cpu_type_t)p[2 * i], (cpu_subtype_t)p[2 * i + 1]);
	}
	return b;
}

/* ---- mach rights as objects ---- */
// a receive right is marked as taken with -1; a send-once right with -2 (libxpc: xchg of the port field)
XPC_EXPORT xpc_object_t xpc_mach_recv_create(mach_port_t name)
{
	struct xpc_port_s *o = xpc_alloc(XT(mach_recv), sizeof *o);
	o->port = name;
	return (xpc_object_t)o;
}
XPC_EXPORT mach_port_t xpc_mach_recv_extract_right(xpc_object_t o)
{
	if (!IS(o, mach_recv)) return MACH_PORT_NULL;
	mach_port_t p = ((struct xpc_port_s *)o)->port;
	((struct xpc_port_s *)o)->port = (mach_port_t)-1;
	if (p == (mach_port_t)-1) xpc_api_misuse("Attempt to extract a receive right multiple times from the same object. This is unsafe.");
	return p;
}
XPC_EXPORT xpc_object_t xpc_mach_send_once_create(mach_port_t name)
{
	struct xpc_port_s *o = xpc_alloc(XT(mach_send_once), sizeof *o);
	o->port = name;
	return (xpc_object_t)o;
}
XPC_EXPORT mach_port_t xpc_mach_send_once_extract_right(xpc_object_t o)
{
	if (!IS(o, mach_send_once)) return MACH_PORT_NULL;
	mach_port_t p = ((struct xpc_port_s *)o)->port;
	((struct xpc_port_s *)o)->port = (mach_port_t)-2;
	if (p == (mach_port_t)-2) xpc_api_misuse("Send once port already consumed");
	return p;
}
XPC_EXPORT mach_port_t _xpc_mach_send_extract_right(xpc_object_t o)
{
	if (!IS(o, mach_send)) return MACH_PORT_NULL;
	mach_port_t p = ((struct xpc_port_s *)o)->port;
	((struct xpc_port_s *)o)->port = (mach_port_t)-2;
	if (p == (mach_port_t)-2) xpc_api_misuse("Cannot call _xpc_mach_send_extract_right twice");
	return p;
}
// the value of a dictionary entry of one type, or the helper's result
static mach_port_t dict_mach(xpc_object_t d, const char *key, xpc_type_t type, mach_port_t (*extract)(xpc_object_t))
{
	if (!IS(d, dictionary)) return MACH_PORT_NULL;
	xpc_object_t v = xpc_dictionary_get_value(d, key);
	if (!v || v->isa != type) return MACH_PORT_NULL;
	return extract(v);
}
XPC_EXPORT mach_port_t _xpc_dictionary_extract_mach_send(xpc_object_t d, const char *key) { return dict_mach(d, key, XT(mach_send), _xpc_mach_send_extract_right); }
XPC_EXPORT mach_port_t xpc_dictionary_extract_mach_recv(xpc_object_t d, const char *key) { return dict_mach(d, key, XT(mach_recv), xpc_mach_recv_extract_right); }
XPC_EXPORT void xpc_dictionary_set_mach_recv(xpc_object_t d, const char *key, mach_port_t p)
{
	if (!IS(d, dictionary)) wrong_type(d, XT(dictionary));
	xpc_object_t r = xpc_mach_recv_create(p);
	dict_put_owned((struct xpc_dict_s *)d, key, r);
}
XPC_EXPORT mach_port_t _xpc_fd_get_port(xpc_object_t o)
{
	if (!IS(o, fd)) wrong_type(o, XT(fd));
	return ((struct xpc_port_s *)o)->port;
}
XPC_EXPORT size_t xpc_shmem_get_length(xpc_object_t o) { return IS(o, shmem) ? ((struct xpc_shmem_s *)o)->size : 0; }
XPC_EXPORT mach_port_t _xpc_shmem_get_mach_port(xpc_object_t o) { return IS(o, shmem) ? ((struct xpc_shmem_s *)o)->port : MACH_PORT_NULL; }

/* ---- calls that Apple's library refuses on macOS (xpc_api_misuse), and the empty ones ---- */
XPC_EXPORT bool xpc_is_system_session(void) { xpc_api_misuse("xpc_is_system_session() is not supported on macOS"); }
XPC_EXPORT bool xpc_user_sessions_enabled(void) { xpc_api_misuse("xpc_user_sessions_enabled() is not supported on macOS"); }
XPC_EXPORT uid_t xpc_user_sessions_get_foreground_uid(void) { xpc_api_misuse("xpc_user_sessions_get_foreground_uid() is not supported on macOS"); }
XPC_EXPORT uid_t xpc_user_sessions_get_session_uid(void) { xpc_api_misuse("xpc_user_sessions_get_session_uid() is not supported on macOS"); }
XPC_EXPORT xpc_pipe_t xpc_pipe_create_with_user_session_uid(void) { xpc_api_misuse("xpc_pipe_create_with_user_session_uid() is only supported on embedded."); }
XPC_EXPORT void xpc_impersonate_user(void) {}
XPC_EXPORT char *xpc_inspect_copy_description(void) { return NULL; }
XPC_EXPORT char *xpc_inspect_copy_description_local(void) { return NULL; }
XPC_EXPORT char *xpc_inspect_copy_short_description(void) { return NULL; }
XPC_EXPORT char *xpc_inspect_copy_short_description_local(void) { return NULL; }
XPC_EXPORT void xpc_set_idle_handler(void) {}
XPC_EXPORT int xpc_test_symbols_exported(void) { return 0; }
XPC_EXPORT void xpc_generate_audit_token(pid_t pid, audit_token_t *t)
{
	for (int i = 0; i < 5; i++) t->val[i] = (unsigned)-1;
	t->val[5] = (unsigned)pid;
	t->val[6] = 0x7fffffff;
	t->val[7] = 0x7fffffff;
}
// a description of the process for launchd's questions: {pid}
XPC_EXPORT xpc_object_t xpc_copy_domain(void)
{
	extern xpc_object_t xpc_dictionary_create(const char *const *, const xpc_object_t *, size_t);
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_int64(d, "pid", getpid());
	return d;
}
