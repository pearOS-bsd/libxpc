// SPDX-License-Identifier: BSD-2-Clause
// Values: scalars, data, strings, uuid, ports, shared memory, arrays and dictionaries, with copy, equality and hash.
#include "internal.h"
#include <math.h>
#include <Block.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <sys/mman.h>
#include <sys/time.h>

extern int fileport_makeport(int, mach_port_t *);
extern int fileport_makefd(mach_port_t);
extern void *_os_object_retain(void *);
extern void _os_object_release(void *);

#define ISA(n) .isa = &OBJC_CLASS_$_OS_xpc_##n, .ref_cnt = XPC_GLOBAL_REFCNT, .xref_cnt = XPC_GLOBAL_REFCNT
XPC_EXPORT struct xpc_bool_s _xpc_bool_true = { ISA(bool), .v = true };
XPC_EXPORT struct xpc_bool_s _xpc_bool_false = { ISA(bool), .v = false };
static struct xpc_obj null_object = { ISA(null) };

// measured (test/misuse_test.c): NULL given to retain, release, copy, hash or xpc_copy_description is a segmentation fault, xpc_get_type(NULL) is NULL
static void null_argument(xpc_object_t o) { if (!o) *(volatile char *)0 = 0; }
XPC_EXPORT xpc_object_t xpc_retain(xpc_object_t o) { null_argument(o); return _os_object_retain(o); }
XPC_EXPORT void xpc_release(xpc_object_t o) { null_argument(o); _os_object_release(o); }
XPC_EXPORT xpc_type_t xpc_get_type(xpc_object_t o) { return o ? o->isa : NULL; }

// the name in xpc_type_get_name is the one of the C type, with blanks for mach rights as Apple prints them
static const struct { xpc_type_t t; const char *name; uint32_t wire; } types[] = {
#define T(n, id) { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_##n, #n, id },
	XPC_CLASSES(T)
#undef T
};
XPC_EXPORT const char *xpc_type_get_name(xpc_type_t t)
{
	if (t == XT(mach_send)) return "mach send right";
	if (t == XT(mach_recv)) return "mach receive right";
	if (t == XT(mach_send_once)) return "mach send once right";
	if (t == XT(string_cache)) return "string cache";
	if (t == XT(file_transfer)) return "file transfer";
	if (t == XT(service_instance)) return "service instance";
	// measured on macOS 26: a rich error is a type with a name; sessions, listeners and peer requirements are extension types without one
	// (_xpc_type_get_name: "<unknown>" when __xpc_get_extension_type_vtable finds none)
	if (t == XT(rich_error)) return "rich error";
	if (t == XT(session) || t == XT(listener) || t == XT(peer_requirement)) return "<unknown>";
	for (size_t i = 0; i < sizeof types / sizeof *types; i++)
		if (types[i].t == t) return types[i].name;
	return "<unknown>";
}

#define IS(o, n) ((o) && (o)->isa == (xpc_type_t)&OBJC_CLASS_$_OS_xpc_##n)

static void *num(xpc_type_t t)
{
	return xpc_alloc(t, sizeof(struct xpc_num_s));
}
XPC_EXPORT xpc_object_t xpc_null_create(void) { return &null_object; }
XPC_EXPORT xpc_object_t xpc_bool_create(bool v) { return (xpc_object_t)(v ? &_xpc_bool_true : &_xpc_bool_false); }
XPC_EXPORT bool xpc_bool_get_value(xpc_object_t o) { return IS(o, bool) && ((struct xpc_bool_s *)o)->v; }
#define SCALAR(name, cls, ctype, field) \
	XPC_EXPORT xpc_object_t xpc_##name##_create(ctype v) { struct xpc_num_s *o = num(XT(cls)); o->v.field = v; return (xpc_object_t)o; } \
	XPC_EXPORT ctype xpc_##name##_get_value(xpc_object_t o) { return IS(o, cls) ? ((struct xpc_num_s *)o)->v.field : 0; }
SCALAR(int64, int64, int64_t, i)
SCALAR(uint64, uint64, uint64_t, u)
SCALAR(double, double, double, d)
XPC_EXPORT xpc_object_t xpc_date_create(int64_t v) { struct xpc_num_s *o = num(XT(date)); o->v.i = v; return (xpc_object_t)o; }
// an absolute date (xpc_date_create_absolute) is seconds since 2001 as a double: nanoseconds since 1970, 0 when they do not fit (libxpc: xpc_date_get_value)
XPC_EXPORT int64_t xpc_date_get_value(xpc_object_t o)
{
	if (!IS(o, date)) return 0;
	struct xpc_num_s *d = (struct xpc_num_s *)o;
	if (!d->absolute) return d->v.i;
	double ns = (d->v.d + 978307200.0) * 1000000000.0;
	if (fabs(ns) > 9.223372036854776e+18) return 0;
	return (int64_t)ns;
}
XPC_EXPORT xpc_object_t xpc_date_create_from_current(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return xpc_date_create((int64_t)tv.tv_sec * 1000000000 + tv.tv_usec * 1000);
}

XPC_EXPORT xpc_object_t xpc_data_create(const void *p, size_t n)
{
	struct xpc_data_s *o = xpc_alloc(XT(data), sizeof *o);
	o->len = n;
	o->p = malloc(n ? n : 1);
	if (!o->p) abort();
	if (n && p) memcpy(o->p, p, n);
	return (xpc_object_t)o;
}
XPC_EXPORT xpc_object_t xpc_data_create_with_dispatch_data(dispatch_data_t dd)
{
	const void *p = NULL;
	size_t n = 0;
	dispatch_data_t m = dispatch_data_create_map(dd, &p, &n);
	xpc_object_t o = xpc_data_create(p, n);
	dispatch_release(m);
	return o;
}
XPC_EXPORT const void *xpc_data_get_bytes_ptr(xpc_object_t o) { return IS(o, data) && ((struct xpc_data_s *)o)->len ? ((struct xpc_data_s *)o)->p : NULL; }
XPC_EXPORT size_t xpc_data_get_length(xpc_object_t o) { return IS(o, data) ? ((struct xpc_data_s *)o)->len : 0; }
XPC_EXPORT size_t xpc_data_get_bytes(xpc_object_t o, void *buf, size_t off, size_t length)
{
	size_t n = xpc_data_get_length(o);
	if (off >= n) return 0;
	if (length > n - off) length = n - off;
	memcpy(buf, (char *)((struct xpc_data_s *)o)->p + off, length);
	return length;
}

XPC_EXPORT xpc_object_t xpc_string_create(const char *s)
{
	struct xpc_string_s *o = xpc_alloc(XT(string), sizeof *o);
	o->s = strdup(s);
	if (!o->s) abort();
	o->len = strlen(s);
	return (xpc_object_t)o;
}
XPC_EXPORT xpc_object_t xpc_string_create_with_format_and_arguments(const char *fmt, va_list ap)
{
	char *s = NULL;
	if (vasprintf(&s, fmt, ap) < 0) abort();
	xpc_object_t o = xpc_string_create(s);
	free(s);
	return o;
}
XPC_EXPORT xpc_object_t xpc_string_create_with_format(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	xpc_object_t o = xpc_string_create_with_format_and_arguments(fmt, ap);
	va_end(ap);
	return o;
}
XPC_EXPORT const char *xpc_string_get_string_ptr(xpc_object_t o) { return IS(o, string) ? ((struct xpc_string_s *)o)->s : NULL; }
XPC_EXPORT size_t xpc_string_get_length(xpc_object_t o) { return IS(o, string) ? ((struct xpc_string_s *)o)->len : 0; }

XPC_EXPORT xpc_object_t xpc_uuid_create(const unsigned char u[16])
{
	struct xpc_uuid_s *o = xpc_alloc(XT(uuid), sizeof *o);
	memcpy(o->u, u, 16);
	return (xpc_object_t)o;
}
XPC_EXPORT const uint8_t *xpc_uuid_get_bytes(xpc_object_t o) { return IS(o, uuid) ? ((struct xpc_uuid_s *)o)->u : NULL; }

static xpc_object_t port_object(xpc_type_t t, mach_port_t p)	// takes the right
{
	struct xpc_port_s *o = xpc_alloc(t, sizeof *o);
	o->port = p;
	return (xpc_object_t)o;
}
XPC_EXPORT xpc_object_t xpc_fd_create(int fd)
{
	mach_port_t p = MACH_PORT_NULL;
	if (fileport_makeport(fd, &p)) return NULL;
	return port_object(XT(fd), p);
}
XPC_EXPORT int xpc_fd_dup(xpc_object_t o) { return IS(o, fd) ? fileport_makefd(((struct xpc_port_s *)o)->port) : -1; }
XPC_EXPORT xpc_object_t xpc_mach_send_create(mach_port_t p)
{
	if (MACH_PORT_VALID(p) && mach_port_mod_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND, 1)) p = MACH_PORT_DEAD;
	return port_object(XT(mach_send), p);
}
static mach_port_t copy_send(mach_port_t p)
{
	if (MACH_PORT_VALID(p) && mach_port_mod_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND, 1)) return MACH_PORT_NULL;
	return p;
}
// 0x11 moves the right in, 0x13 copies it, 0x14 makes one from a receive right (decompiled; a failure gives a dead name)
XPC_EXPORT xpc_object_t xpc_mach_send_create_with_disposition(mach_port_t p, int disposition)
{
	if (MACH_PORT_VALID(p) && disposition != 0x11) {
		kern_return_t kr;
		if (disposition == 0x13) kr = mach_port_mod_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND, 1);
		else if (disposition == 0x14) kr = mach_port_insert_right(mach_task_self(), p, p, MACH_MSG_TYPE_MAKE_SEND);
		else xpc_api_misuse("Invalid disposition");
		if (kr) p = MACH_PORT_DEAD;
	}
	return port_object(XT(mach_send), p);
}
XPC_EXPORT mach_port_t xpc_mach_send_copy_right(xpc_object_t o) { return IS(o, mach_send) ? copy_send(((struct xpc_port_s *)o)->port) : MACH_PORT_NULL; }
XPC_EXPORT mach_port_t xpc_mach_send_get_right(xpc_object_t o) { return IS(o, mach_send) ? ((struct xpc_port_s *)o)->port : MACH_PORT_NULL; }

static xpc_object_t shmem_create(void *region, size_t length, vm_prot_t prot)
{
	memory_object_size_t size = length;
	mach_port_t entry = MACH_PORT_NULL;
	if (mach_make_memory_entry_64(mach_task_self(), &size, (memory_object_offset_t)(uintptr_t)region, prot | MAP_MEM_VM_SHARE, &entry, MACH_PORT_NULL))
		return NULL;
	struct xpc_shmem_s *o = xpc_alloc(XT(shmem), sizeof *o);
	o->port = entry;
	o->size = size;
	return (xpc_object_t)o;
}
XPC_EXPORT xpc_object_t xpc_shmem_create(void *region, size_t length) { return shmem_create(region, length, VM_PROT_READ | VM_PROT_WRITE); }
XPC_EXPORT xpc_object_t xpc_shmem_create_readonly(void *region, size_t length) { return shmem_create(region, length, VM_PROT_READ); }
XPC_EXPORT size_t xpc_shmem_map(xpc_object_t o, void **region)
{
	if (!IS(o, shmem)) return 0;
	struct xpc_shmem_s *s = (struct xpc_shmem_s *)o;
	vm_address_t a = 0;
	// a read-only entry (xpc_shmem_create_readonly, here or at the sender) maps read-only
	if (vm_map(mach_task_self(), &a, s->size, 0, VM_FLAGS_ANYWHERE, s->port, 0, FALSE, VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_SHARE) &&
	    vm_map(mach_task_self(), &a, s->size, 0, VM_FLAGS_ANYWHERE, s->port, 0, FALSE, VM_PROT_READ, VM_PROT_READ, VM_INHERIT_SHARE))
		return 0;
	*region = (void *)a;
	return s->size;
}

/* ---- arrays ---- */
void array_put_owned(struct xpc_array_s *a, xpc_object_t v)
{
	if (a->n == a->cap) {
		a->cap = a->cap ? a->cap * 2 : 8;
		a->v = realloc(a->v, a->cap * sizeof *a->v);
		if (!a->v) abort();
	}
	a->v[a->n++] = v;
}
XPC_EXPORT xpc_object_t xpc_array_create(const xpc_object_t *v, size_t n)
{
	struct xpc_array_s *a = xpc_alloc(XT(array), sizeof *a);
	a->cap = (n + 4) * 2;	// as Apple's, whose description shows it
	a->v = malloc(a->cap * sizeof *a->v);
	if (!a->v) abort();
	for (size_t i = 0; v && i < n; i++) array_put_owned(a, xpc_retain(v[i]));
	return (xpc_object_t)a;
}
XPC_EXPORT xpc_object_t xpc_array_create_empty(void) { return xpc_array_create(NULL, 0); }
#define XPC_ARRAY_APPEND ((size_t)-1)
// libxpc: a setter on something that is not the container (a NULL pointer too) is API misuse: SIGILL (measured: xpc_dictionary_set_string(NULL...), xpc_array_set_value(string...))
static void wrong_container(xpc_object_t o, xpc_type_t required) __attribute__((noreturn));
static void wrong_container(xpc_object_t o, xpc_type_t required)
{
	char buf[256];
	snprintf(buf, sizeof buf, "Given object not of required type. Given: %s, required: %s", o ? xpc_type_get_name(o->isa) : "(null)", xpc_type_get_name(required));
	xpc_api_misuse(buf);
}
static struct xpc_array_s *array(xpc_object_t o) { return IS(o, array) ? (struct xpc_array_s *)o : NULL; }
static void array_set_owned(xpc_object_t o, size_t i, xpc_object_t v)
{
	struct xpc_array_s *a = array(o);
	if (!a) wrong_container(o, XT(array));
	if (i != XPC_ARRAY_APPEND && i > a->n) xpc_api_misuse("Attempt to access an out-of-bounds index.");
	if (i == XPC_ARRAY_APPEND || i == a->n) {	/* the index of the end appends: Apple's launch_data_array_set_index counts on it */ array_put_owned(a, v); return; }
	xpc_release(a->v[i]);
	a->v[i] = v;
}
XPC_EXPORT void xpc_array_set_value(xpc_object_t a, size_t i, xpc_object_t v) { array_set_owned(a, i, xpc_retain(v)); }
XPC_EXPORT void xpc_array_append_value(xpc_object_t a, xpc_object_t v) { if (!array(a)) wrong_container(a, XT(array)); array_set_owned(a, XPC_ARRAY_APPEND, xpc_retain(v)); }
XPC_EXPORT size_t xpc_array_get_count(xpc_object_t o) { return array(o) ? array(o)->n : 0; }
// not an array: NULL; an index at or beyond the count: misuse (decompiled, measured: Apple's library aborts on xpc_array_get_value(a, 9) of a 1-element array)
XPC_EXPORT xpc_object_t xpc_array_get_value(xpc_object_t o, size_t i)
{
	if (!array(o)) return NULL;
	if (i >= array(o)->n) xpc_api_misuse("Attempt to access an out-of-bounds index.");
	return array(o)->v[i];
}
bool pear_array_apply(xpc_object_t o, bool (^f)(size_t, xpc_object_t))
{
	struct xpc_array_s *a = array(o);
	for (size_t i = 0; a && i < a->n; i++)
		if (!f(i, a->v[i])) return false;
	return true;
}

/* ---- dictionaries ----
   The order xpc_dictionary_apply gives is Apple's (libxpc of macOS 26.7.2, _hash_bucket, _xpc_dictionary_insert, _xpc_dictionary_apply_node_f): a table of 7 buckets, hash djb2
   of the key over signed chars ("XPCErrorDescription" goes to bucket 0), walked from bucket 0, the newest key of a bucket first (a key that is set again counts as new).  The
   entries of a received message come after those, in the order of the message.  d->e is kept in that order. */
static struct xpc_dict_s *dict(xpc_object_t o) { return o && (o->isa == XT(dictionary) || o->isa == XT(error)) ? (struct xpc_dict_s *)o : NULL; }
static unsigned bucket(const char *key)
{
	uint64_t h = 5381;
	if (!strcmp(key, "XPCErrorDescription")) return 0;
	while (*key) h = h * 33 + (uint64_t)(int64_t)(signed char)*key++;
	return (unsigned)(h % 7);
}
static struct xpc_entry *find(struct xpc_dict_s *d, const char *key)
{
	for (size_t i = 0; d && i < d->n; i++)
		if (!strcmp(d->e[i].key, key)) return &d->e[i];
	return NULL;
}
static void drop(struct xpc_dict_s *d, struct xpc_entry *e)
{
	free(e->key);
	if (e->keyobj) xpc_release(e->keyobj);
	xpc_release(e->val);
	memmove(e, e + 1, (d->n - (size_t)(e - d->e) - 1) * sizeof *e);
	d->n--;
}
static void insert_at(struct xpc_dict_s *d, size_t at, const char *key, xpc_object_t v, bool wire)
{
	if (d->n == d->cap) {
		d->cap = d->cap ? d->cap * 2 : 8;
		d->e = realloc(d->e, d->cap * sizeof *d->e);
		if (!d->e) abort();
	}
	memmove(d->e + at + 1, d->e + at, (d->n - at) * sizeof *d->e);
	d->e[at] = (struct xpc_entry){ .key = strdup(key), .val = v, .wire = wire };
	d->n++;
}
static struct xpc_entry *put(struct xpc_dict_s *d, const char *key, xpc_object_t v)
{
	char *copy = strdup(key);		// key may be the one of the entry that goes
	struct xpc_entry *e = find(d, copy);
	unsigned b = bucket(copy);
	size_t at = 0;

	if (e) drop(d, e);
	while (at < d->n && !d->e[at].wire && bucket(d->e[at].key) < b) at++;
	insert_at(d, at, copy, v, false);
	free(copy);
	return &d->e[at];
}
void dict_put_owned(struct xpc_dict_s *d, const char *key, xpc_object_t v) { put(d, key, v); }
void dict_put_owned_keyobj(struct xpc_dict_s *d, xpc_object_t keystring, xpc_object_t v)
{
	put(d, ((struct xpc_string_s *)keystring)->s, v)->keyobj = keystring;
}
void dict_put_owned_wire(struct xpc_dict_s *d, const char *key, xpc_object_t v)
{
	struct xpc_entry *e = find(d, key);
	if (e) { xpc_release(e->val); e->val = v; return; }
	insert_at(d, d->n, key, v, true);
}
XPC_EXPORT xpc_object_t xpc_dictionary_create(const char *const *keys, const xpc_object_t *values, size_t n)
{
	struct xpc_dict_s *d = xpc_alloc(XT(dictionary), sizeof *d);
	for (size_t i = 0; keys && i < n; i++)
		if (values[i]) dict_put_owned(d, keys[i], xpc_retain(values[i]));
	return (xpc_object_t)d;
}
XPC_EXPORT xpc_object_t xpc_dictionary_create_empty(void) { return xpc_dictionary_create(NULL, NULL, 0); }
// a NULL value removes the key
XPC_EXPORT void xpc_dictionary_set_value(xpc_object_t o, const char *key, xpc_object_t v)
{
	struct xpc_dict_s *d = dict(o);
	if (!d) wrong_container(o, XT(dictionary));
	if (!key) return;
	if (v) { dict_put_owned(d, key, xpc_retain(v)); return; }
	struct xpc_entry *e = find(d, key);
	if (e) drop(d, e);
}
XPC_EXPORT xpc_object_t xpc_dictionary_get_value(xpc_object_t o, const char *key)
{
	struct xpc_entry *e = find(dict(o), key);
	return e ? e->val : NULL;
}
XPC_EXPORT size_t xpc_dictionary_get_count(xpc_object_t o) { return dict(o) ? dict(o)->n : 0; }
bool pear_dictionary_apply(xpc_object_t o, bool (^f)(const char *, xpc_object_t))
{
	struct xpc_dict_s *d = dict(o);
	for (size_t i = 0; d && i < d->n; i++)
		if (!f(d->e[i].key, d->e[i].val)) return false;
	return true;
}
static void set_owned(xpc_object_t o, const char *key, xpc_object_t v)
{
	if (!dict(o)) wrong_container(o, XT(dictionary));
	if (key && v) dict_put_owned(dict(o), key, v);
	else if (v) xpc_release(v);
}

XPC_EXPORT bool xpc_array_apply(xpc_object_t o, bool (^f)(size_t, xpc_object_t))
{
	if (!array(o)) wrong_container(o, XT(array));
	return pear_array_apply(o, f);
}
XPC_EXPORT bool xpc_dictionary_apply(xpc_object_t o, bool (^f)(const char *, xpc_object_t))
{
	if (!dict(o)) wrong_container(o, XT(dictionary));
	return pear_dictionary_apply(o, f);
}

/* ---- typed accessors of both containers ----
   measured (test/misuse_test.c): a typed getter of a dictionary stops the process when the object is no dictionary (NULL too), the getters of an
   array answer 0; a double that is not there, or is of another type, is NaN.  pear_dictionary_get_* answer 0 and are for the library itself */
#define ACCESSORS(name, ctype, create, get) \
	XPC_EXPORT void xpc_dictionary_set_##name(xpc_object_t d, const char *k, ctype v) { set_owned(d, k, create(v)); } \
	ctype pear_dictionary_get_##name(xpc_object_t d, const char *k) { return get(xpc_dictionary_get_value(d, k)); } \
	XPC_EXPORT ctype xpc_dictionary_get_##name(xpc_object_t d, const char *k) { if (!dict(d)) wrong_container(d, XT(dictionary)); return pear_dictionary_get_##name(d, k); } \
	XPC_EXPORT void xpc_array_set_##name(xpc_object_t a, size_t i, ctype v) { array_set_owned(a, i, create(v)); } \
	XPC_EXPORT ctype xpc_array_get_##name(xpc_object_t a, size_t i) { return get(xpc_array_get_value(a, i)); }
ACCESSORS(bool, bool, xpc_bool_create, xpc_bool_get_value)
ACCESSORS(int64, int64_t, xpc_int64_create, xpc_int64_get_value)
ACCESSORS(uint64, uint64_t, xpc_uint64_create, xpc_uint64_get_value)
static double double_of(xpc_object_t o) { return IS(o, double) ? xpc_double_get_value(o) : __builtin_nan(""); }
ACCESSORS(double, double, xpc_double_create, double_of)
ACCESSORS(date, int64_t, xpc_date_create, xpc_date_get_value)
ACCESSORS(string, const char *, xpc_string_create, xpc_string_get_string_ptr)

XPC_EXPORT void xpc_dictionary_set_uuid(xpc_object_t d, const char *k, const unsigned char u[16]) { set_owned(d, k, xpc_uuid_create(u)); }
const uint8_t *pear_dictionary_get_uuid(xpc_object_t d, const char *k) { return xpc_uuid_get_bytes(xpc_dictionary_get_value(d, k)); }
XPC_EXPORT const uint8_t *xpc_dictionary_get_uuid(xpc_object_t d, const char *k) { if (!dict(d)) wrong_container(d, XT(dictionary)); return pear_dictionary_get_uuid(d, k); }
XPC_EXPORT void xpc_array_set_uuid(xpc_object_t a, size_t i, const unsigned char u[16]) { array_set_owned(a, i, xpc_uuid_create(u)); }
XPC_EXPORT const uint8_t *xpc_array_get_uuid(xpc_object_t a, size_t i) { return xpc_uuid_get_bytes(xpc_array_get_value(a, i)); }
XPC_EXPORT void xpc_dictionary_set_data(xpc_object_t d, const char *k, const void *p, size_t n) { set_owned(d, k, xpc_data_create(p, n)); }
XPC_EXPORT void xpc_array_set_data(xpc_object_t a, size_t i, const void *p, size_t n) { array_set_owned(a, i, xpc_data_create(p, n)); }
static const void *data_of(xpc_object_t o, size_t *n)
{
	if (n) *n = xpc_data_get_length(o);
	return xpc_data_get_bytes_ptr(o);
}
const void *pear_dictionary_get_data(xpc_object_t d, const char *k, size_t *n) { return data_of(xpc_dictionary_get_value(d, k), n); }
XPC_EXPORT const void *xpc_dictionary_get_data(xpc_object_t d, const char *k, size_t *n) { if (!dict(d)) wrong_container(d, XT(dictionary)); return pear_dictionary_get_data(d, k, n); }
XPC_EXPORT const void *xpc_array_get_data(xpc_object_t a, size_t i, size_t *n) { return data_of(xpc_array_get_value(a, i), n); }
XPC_EXPORT xpc_object_t xpc_dictionary_get_dictionary(xpc_object_t d, const char *k)
{
	xpc_object_t v = xpc_dictionary_get_value(d, k);
	return IS(v, dictionary) ? v : NULL;
}
XPC_EXPORT xpc_object_t xpc_dictionary_get_array(xpc_object_t d, const char *k)
{
	xpc_object_t v = xpc_dictionary_get_value(d, k);
	return IS(v, array) ? v : NULL;
}
XPC_EXPORT xpc_object_t xpc_array_get_dictionary(xpc_object_t a, size_t i)
{
	xpc_object_t v = xpc_array_get_value(a, i);
	return IS(v, dictionary) ? v : NULL;
}
XPC_EXPORT xpc_object_t xpc_array_get_array(xpc_object_t a, size_t i)
{
	xpc_object_t v = xpc_array_get_value(a, i);
	return IS(v, array) ? v : NULL;
}
XPC_EXPORT void xpc_dictionary_set_fd(xpc_object_t d, const char *k, int fd) { set_owned(d, k, xpc_fd_create(fd)); }
XPC_EXPORT int xpc_dictionary_dup_fd(xpc_object_t d, const char *k) { return xpc_fd_dup(xpc_dictionary_get_value(d, k)); }
XPC_EXPORT void xpc_array_set_fd(xpc_object_t a, size_t i, int fd) { array_set_owned(a, i, xpc_fd_create(fd)); }
XPC_EXPORT int xpc_array_dup_fd(xpc_object_t a, size_t i) { return xpc_fd_dup(xpc_array_get_value(a, i)); }
XPC_EXPORT void xpc_dictionary_set_mach_send(xpc_object_t d, const char *k, mach_port_t p) { set_owned(d, k, xpc_mach_send_create(p)); }
XPC_EXPORT mach_port_t xpc_dictionary_copy_mach_send(xpc_object_t d, const char *k) { return xpc_mach_send_copy_right(xpc_dictionary_get_value(d, k)); }
XPC_EXPORT void xpc_array_set_mach_send(xpc_object_t a, size_t i, mach_port_t p) { array_set_owned(a, i, xpc_mach_send_create(p)); }
XPC_EXPORT mach_port_t xpc_array_copy_mach_send(xpc_object_t a, size_t i) { return xpc_mach_send_copy_right(xpc_array_get_value(a, i)); }
// a connection goes into a container as an endpoint of it (observed on the wire)
XPC_EXPORT void xpc_dictionary_set_connection(xpc_object_t d, const char *k, xpc_connection_t c) { set_owned(d, k, xpc_endpoint_create(c)); }
XPC_EXPORT void xpc_array_set_connection(xpc_object_t a, size_t i, xpc_connection_t c) { array_set_owned(a, i, xpc_endpoint_create(c)); }

// a pointer of this process (it cannot be sent)
XPC_EXPORT void xpc_dictionary_set_pointer(xpc_object_t d, const char *k, void *p)
{
	struct xpc_num_s *o = num(XT(pointer));
	o->v.u = (uintptr_t)p;
	set_owned(d, k, (xpc_object_t)o);
}
XPC_EXPORT void *xpc_dictionary_get_pointer(xpc_object_t d, const char *k)
{
	xpc_object_t v = xpc_dictionary_get_value(d, k);
	return IS(v, pointer) ? (void *)(uintptr_t)((struct xpc_num_s *)v)->v.u : NULL;
}
XPC_EXPORT xpc_object_t xpc_pointer_create(void *p)
{
	struct xpc_num_s *o = num(XT(pointer));
	o->v.u = (uintptr_t)p;
	return (xpc_object_t)o;
}
XPC_EXPORT void *xpc_pointer_get_value(xpc_object_t o) { return IS(o, pointer) ? (void *)(uintptr_t)((struct xpc_num_s *)o)->v.u : NULL; }
XPC_EXPORT void xpc_array_set_pointer(xpc_object_t a, size_t i, void *p)
{
	struct xpc_num_s *o = num(XT(pointer));
	o->v.u = (uintptr_t)p;
	array_set_owned(a, i, (xpc_object_t)o);
}
XPC_EXPORT void *xpc_array_get_pointer(xpc_object_t a, size_t i)
{
	xpc_object_t v = xpc_array_get_value(a, i);
	return IS(v, pointer) ? (void *)(uintptr_t)((struct xpc_num_s *)v)->v.u : NULL;
}
// the Objective-C class of a type, which NSXPC asks for: the type pointer is the class
XPC_EXPORT const void *xpc_get_class4NSXPC(xpc_type_t t) { return t; }

/* ---- copy, equality, hash ---- */
XPC_EXPORT xpc_object_t xpc_copy(xpc_object_t o)
{
	null_argument(o);
	if (IS(o, null) || IS(o, bool)) return o;
	if (IS(o, int64) || IS(o, uint64) || IS(o, double) || IS(o, date) || IS(o, pointer)) {
		struct xpc_num_s *c = num(o->isa);
		c->v = ((struct xpc_num_s *)o)->v;
		return (xpc_object_t)c;
	}
	if (IS(o, data)) return xpc_data_create(((struct xpc_data_s *)o)->p, ((struct xpc_data_s *)o)->len);
	if (IS(o, string)) return xpc_string_create(((struct xpc_string_s *)o)->s);
	if (IS(o, uuid)) return xpc_uuid_create(((struct xpc_uuid_s *)o)->u);
	if (IS(o, array)) {
		struct xpc_array_s *a = array(o);
		xpc_object_t c = xpc_array_create(NULL, 0);
		for (size_t i = 0; i < a->n; i++) {
			xpc_object_t v = xpc_copy(a->v[i]);
			if (!v) { xpc_release(c); return NULL; }
			array_put_owned((struct xpc_array_s *)c, v);
		}
		return c;
	}
	if (dict(o)) {
		struct xpc_dict_s *d = dict(o);
		xpc_object_t c = xpc_dictionary_create(NULL, NULL, 0);
		for (size_t i = 0; i < d->n; i++) {
			xpc_object_t v = xpc_copy(d->e[i].val);
			if (!v) { xpc_release(c); return NULL; }
			dict_put_owned((struct xpc_dict_s *)c, d->e[i].key, v);
		}
		return c;
	}
	// ports, connections: the object itself
	return xpc_retain(o);
}
XPC_EXPORT bool xpc_equal(xpc_object_t a, xpc_object_t b)
{
	if (!a || !b) { if (a == b) null_argument(a); return false; }
	if (a == b) return true;
	if (!a || !b || a->isa != b->isa) return false;
	if (IS(a, int64) || IS(a, uint64) || IS(a, double) || IS(a, date)) return ((struct xpc_num_s *)a)->v.u == ((struct xpc_num_s *)b)->v.u;
	if (IS(a, data)) {
		struct xpc_data_s *x = (void *)a, *y = (void *)b;
		return x->len == y->len && !memcmp(x->p, y->p, x->len);
	}
	if (IS(a, string)) return !strcmp(((struct xpc_string_s *)a)->s, ((struct xpc_string_s *)b)->s);
	if (IS(a, uuid)) return !memcmp(((struct xpc_uuid_s *)a)->u, ((struct xpc_uuid_s *)b)->u, 16);
	// one port is one name in a task: two endpoints of the same name are equal (Apple's __xpc_endpoint_equal, _mach_send_, _mach_recv_).  BoardServices keys its
	// connections by the endpoint: without this every NSStatusItem of a process made a connection of its own and FrontBoard refused all but the first
	if (IS(a, mach_send) || IS(a, endpoint) || IS(a, mach_recv)) return ((struct xpc_port_s *)a)->port == ((struct xpc_port_s *)b)->port;
	if (IS(a, pointer)) return ((struct xpc_num_s *)a)->v.u == ((struct xpc_num_s *)b)->v.u;
	if (IS(a, array)) {
		struct xpc_array_s *x = (void *)a, *y = (void *)b;
		if (x->n != y->n) return false;
		for (size_t i = 0; i < x->n; i++)
			if (!xpc_equal(x->v[i], y->v[i])) return false;
		return true;
	}
	if (dict(a)) {
		struct xpc_dict_s *x = dict(a), *y = dict(b);
		if (x->n != y->n) return false;
		for (size_t i = 0; i < x->n; i++) {
			struct xpc_entry *e = find(y, x->e[i].key);
			if (!e || !xpc_equal(x->e[i].val, e->val)) return false;
		}
		return true;
	}
	return false;
}
static size_t hash_bytes(const void *p, size_t n)	// djb2; 5381 for nothing, as Apple's
{
	size_t h = 5381;
	for (size_t i = 0; i < n; i++) h = h * 33 + ((const unsigned char *)p)[i];
	return h;
}
XPC_EXPORT size_t xpc_hash(xpc_object_t o)
{
	null_argument(o);
	if (IS(o, int64) || IS(o, uint64) || IS(o, double) || IS(o, date)) return hash_bytes(&((struct xpc_num_s *)o)->v, 8);
	if (IS(o, data)) return hash_bytes(((struct xpc_data_s *)o)->p, ((struct xpc_data_s *)o)->len);
	if (IS(o, string)) return hash_bytes(((struct xpc_string_s *)o)->s, ((struct xpc_string_s *)o)->len);
	if (IS(o, uuid)) return hash_bytes(((struct xpc_uuid_s *)o)->u, 16);
	if (IS(o, array)) {
		size_t h = 0;
		for (size_t i = 0; i < array(o)->n; i++) h = h * 33 + xpc_hash(array(o)->v[i]);
		return h;
	}
	if (dict(o)) {
		size_t h = 0;	// independent of the order, as equality is
		for (size_t i = 0; i < dict(o)->n; i++) h ^= hash_bytes(dict(o)->e[i].key, strlen(dict(o)->e[i].key)) * 31 + xpc_hash(dict(o)->e[i].val);
		return h;
	}
	// Apple's: the port name (mach_send, mach_recv, fd, shmem); for an endpoint mixed with the address of the hash function; a pointer: its 8 bytes
	if (IS(o, mach_send) || IS(o, mach_recv) || IS(o, fd)) return ((struct xpc_port_s *)o)->port;
	if (IS(o, shmem)) return ((struct xpc_shmem_s *)o)->port;
	if (IS(o, endpoint)) return (size_t)&xpc_hash ^ ((struct xpc_port_s *)o)->port;
	if (IS(o, pointer)) return hash_bytes(&((struct xpc_num_s *)o)->v, 8);
	return (size_t)o;
}

/* ---- errors ---- */
XPC_EXPORT const char *const _xpc_error_key_description = "XPCErrorDescription";
#define ERRSTR(who, text) \
	static struct xpc_string_s who##_s = { ISA(string), .s = (char *)text, .len = sizeof text - 1 }; \
	static struct xpc_entry who##_e[1] = { { (char *)"XPCErrorDescription", (xpc_object_t)&who##_s } }; \
	XPC_EXPORT struct xpc_dict_s _xpc_error_##who = { ISA(error), .e = who##_e, .n = 1, .cap = 1 };
ERRSTR(connection_invalid, "Connection invalid")
ERRSTR(connection_interrupted, "Connection interrupted")
ERRSTR(termination_imminent, "Termination imminent")
ERRSTR(peer_code_signing_requirement, "Peer Forbidden")

/* ---- the end of an object ---- */
void xpc_dispose_contents(xpc_object_t o)
{
	if (IS(o, data)) free(((struct xpc_data_s *)o)->p);
	else if (IS(o, string_cache)) xpc_string_cache_dispose(o);
	else if (IS(o, string)) { if (((struct xpc_string_s *)o)->cache) xpc_string_cache_forget((struct xpc_string_s *)o); if (!((struct xpc_string_s *)o)->borrowed) free(((struct xpc_string_s *)o)->s); }
	else if (IS(o, fd) || IS(o, mach_send) || IS(o, mach_send_once) || IS(o, endpoint)) {
		mach_port_t p = ((struct xpc_port_s *)o)->port;
		if (MACH_PORT_VALID(p)) mach_port_deallocate(mach_task_self(), p);
	} else if (IS(o, shmem)) {
		mach_port_deallocate(mach_task_self(), ((struct xpc_shmem_s *)o)->port);
	} else if (IS(o, mach_recv)) {
		mach_port_t p = ((struct xpc_port_s *)o)->port;
		if (MACH_PORT_VALID(p)) mach_port_mod_refs(mach_task_self(), p, MACH_PORT_RIGHT_RECEIVE, -1);
	} else if (IS(o, array)) {
		struct xpc_array_s *a = (void *)o;
		for (size_t i = 0; i < a->n; i++) xpc_release(a->v[i]);
		free(a->v);
	} else if (o->isa == XT(dictionary)) {
		struct xpc_dict_s *d = (void *)o;
		for (size_t i = 0; i < d->n; i++) {
			free(d->e[i].key);
			if (d->e[i].keyobj) xpc_release(d->e[i].keyobj);
			xpc_release(d->e[i].val);
		}
		free(d->e);
		xpc_dictionary_request_dispose(d);
		// a reply that was never made: destroying the send-once right tells the sender
		if (MACH_PORT_VALID(d->reply_port)) mach_port_deallocate(mach_task_self(), d->reply_port);
		if (d->conn) xpc_release(d->conn);
	} else if (IS(o, service)) {
		xpc_service_dispose(o);
	} else if (IS(o, service_instance)) {
		xpc_service_instance_dispose(o);
	} else if (IS(o, activity)) {
		xpc_activity_dispose(o);
	} else if (IS(o, bundle)) {
		xpc_bundle_dispose(o);
	} else if (IS(o, connection)) {
		xpc_connection_dispose(o);
	} else if (IS(o, pipe)) {
		xpc_pipe_dispose(o);
	} else if (IS(o, transaction)) {
		xpc_transaction_object_dispose(o);
	} else if (IS(o, event_publisher)) {
		xpc_event_publisher_dispose(o);
	} else if (IS(o, rich_error)) {
		free(((struct xpc_rich_error_s *)o)->s);
	} else if (IS(o, session) || IS(o, listener) || IS(o, peer_requirement)) {
		xpc_session_dispose(o);
	} else if (IS(o, file_transfer)) {
		xpc_file_transfer_dispose(o);
	}
}
