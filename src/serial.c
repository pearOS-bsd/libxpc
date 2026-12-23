// SPDX-License-Identifier: BSD-2-Clause
// The wire format of Apple's XPC (observed on macOS 26, docs/WIRE.md): a Mach message whose body is "CPX@", the version 5 and one value;
// port rights travel as port descriptors of the complex message, in the order of the values.  Data above 16 KiB travels as a memory entry.
#include "internal.h"
#include <errno.h>

#define OOL_LIMIT 0x4000
// a message of this size or more (header, descriptors and payload) carries its whole payload out of line (libxpc: __xpc_serializer_pack)
#define INLINE_LIMIT 0x3fbd

struct out {
	uint8_t *p;
	size_t n, cap;
	mach_msg_port_descriptor_t *ports;
	size_t nports, pcap;
	bool failed;
};
static void *grow(struct out *o, size_t n)
{
	size_t pad = (n + 3) & ~(size_t)3;
	if (o->n + pad > o->cap) {
		o->cap = (o->n + pad) * 2 + 256;
		o->p = realloc(o->p, o->cap);
		if (!o->p) abort();
	}
	void *r = o->p + o->n;
	memset(r, 0, pad);
	o->n += pad;
	return r;
}
static void put(struct out *o, const void *p, size_t n) { if (n) memcpy(grow(o, n), p, n); }
static void put32(struct out *o, uint32_t v) { put(o, &v, 4); }
static void put64(struct out *o, uint64_t v) { put(o, &v, 8); }
static void put_port(struct out *o, mach_port_t port, mach_msg_type_name_t disp)
{
	if (o->nports == o->pcap) {
		o->pcap = o->pcap ? o->pcap * 2 : 8;
		o->ports = realloc(o->ports, o->pcap * sizeof *o->ports);
		if (!o->ports) abort();
	}
	mach_msg_port_descriptor_t *d = &o->ports[o->nports++];
	memset(d, 0, sizeof *d);
	d->name = port;
	d->disposition = disp;
	d->type = MACH_MSG_PORT_DESCRIPTOR;
}

extern mach_port_t xpc_mach_send_once_extract_right(xpc_object_t o);
static void put_value(struct out *o, xpc_object_t v)
{
	xpc_type_t t = v->isa;
	if (t == XT(null)) {
		put32(o, 0x1000);
	} else if (t == XT(bool)) {
		put32(o, 0x2000);
		put32(o, ((struct xpc_bool_s *)v)->v);
	} else if (t == XT(int64) || t == XT(uint64) || t == XT(double) || t == XT(date)) {
		put32(o, t == XT(int64) ? 0x3000 : t == XT(uint64) ? 0x4000 : t == XT(double) ? 0x5000 : 0x7000);
		put64(o, t == XT(date) ? (uint64_t)xpc_date_get_value(v) : ((struct xpc_num_s *)v)->v.u);
	} else if (t == XT(data)) {
		struct xpc_data_s *d = (void *)v;
		if (d->len > UINT32_MAX) { o->failed = true; return; }
		put32(o, 0x8000);
		put32(o, (uint32_t)d->len);
		if (d->len > OOL_LIMIT) {
			memory_object_size_t size = d->len;
			mach_port_t entry = MACH_PORT_NULL;
			// a memory entry starts at a page: copy the bytes to pages of their own first
			vm_address_t pages = 0;
			if (vm_allocate(mach_task_self(), &pages, d->len, VM_FLAGS_ANYWHERE)) { o->failed = true; return; }
			memcpy((void *)pages, d->p, d->len);
			kern_return_t kr = mach_make_memory_entry_64(mach_task_self(), &size, (memory_object_offset_t)pages, VM_PROT_DEFAULT | VM_PROT_IS_MASK | MAP_MEM_VM_COPY, &entry, MACH_PORT_NULL);
			vm_deallocate(mach_task_self(), pages, d->len);
			if (kr) { o->failed = true; return; }
			put_port(o, entry, MACH_MSG_TYPE_MOVE_SEND);
		} else {
			put(o, d->p, d->len);
		}
	} else if (t == XT(string)) {
		struct xpc_string_s *s = (void *)v;
		put32(o, 0x9000);
		put32(o, (uint32_t)s->len + 1);
		put(o, s->s, s->len + 1);
	} else if (t == XT(uuid)) {
		put32(o, 0xa000);
		put(o, ((struct xpc_uuid_s *)v)->u, 16);
	} else if (t == XT(fd)) {
		put32(o, 0xb000);
		put_port(o, ((struct xpc_port_s *)v)->port, MACH_MSG_TYPE_COPY_SEND);
	} else if (t == XT(shmem)) {
		put32(o, 0xc000);
		put64(o, ((struct xpc_shmem_s *)v)->size);
		put_port(o, ((struct xpc_shmem_s *)v)->port, MACH_MSG_TYPE_COPY_SEND);
	} else if (t == XT(mach_send)) {
		put32(o, 0xd000);
		put_port(o, ((struct xpc_port_s *)v)->port, MACH_MSG_TYPE_COPY_SEND);
	} else if (t == XT(mach_send_once)) {
		// libxpc: __xpc_mach_send_once_serialize: the right is taken out of the object and moved (disposition 0x12)
		put32(o, 0x1b000);
		put_port(o, xpc_mach_send_once_extract_right(v), MACH_MSG_TYPE_MOVE_SEND_ONCE);
	} else if (t == XT(endpoint)) {
		put32(o, 0x12000);
		put_port(o, ((struct xpc_port_s *)v)->port, MACH_MSG_TYPE_COPY_SEND);
	} else if (t == XT(array)) {
		struct xpc_array_s *a = (void *)v;
		put32(o, 0xe000);
		size_t at = o->n;
		put32(o, 0);
		put32(o, (uint32_t)a->n);
		for (size_t i = 0; i < a->n; i++) put_value(o, a->v[i]);
		uint32_t len = (uint32_t)(o->n - at - 4);
		memcpy(o->p + at, &len, 4);
	} else if (t == XT(dictionary) || t == XT(error)) {
		struct xpc_dict_s *d = (void *)v;
		put32(o, 0xf000);
		size_t at = o->n;
		put32(o, 0);
		put32(o, (uint32_t)d->n);
		for (size_t i = 0; i < d->n; i++) {
			put(o, d->e[i].key, strlen(d->e[i].key) + 1);
			put_value(o, d->e[i].val);
		}
		uint32_t len = (uint32_t)(o->n - at - 4);
		memcpy(o->p + at, &len, 4);
	} else {
		o->failed = true;	// connections and other objects cannot be sent
	}
}

int xpc_send(mach_port_t dest, mach_msg_type_name_t dest_disp, mach_port_t reply, mach_msg_type_name_t reply_disp, mach_msg_id_t id, xpc_object_t msg, mach_msg_option_t opts, mach_msg_timeout_t timeout)
{
	struct out o = { 0 };
	put32(&o, XPC_WIRE_MAGIC);
	put32(&o, XPC_WIRE_VERSION);
	put_value(&o, msg);
	if (o.failed) {
		free(o.p);
		free(o.ports);
		return MACH_SEND_INVALID_DATA;
	}
	size_t head = sizeof(mach_msg_header_t) + (o.nports ? sizeof(mach_msg_body_t) + o.nports * sizeof *o.ports : 0);
	bool ool = head + o.n >= INLINE_LIMIT;
	vm_address_t region = 0;
	if (ool) {
		// the descriptor of the payload comes first, the ports after it
		head = sizeof(mach_msg_header_t) + sizeof(mach_msg_body_t) + sizeof(mach_msg_ool_descriptor_t) + o.nports * sizeof *o.ports;
		if (vm_allocate(mach_task_self(), &region, o.n, VM_FLAGS_ANYWHERE)) abort();
		memcpy((void *)region, o.p, o.n);
	}
	size_t size = head + (ool ? 0 : o.n);
	mach_msg_header_t *h = calloc(1, size);
	if (!h) abort();
	h->msgh_bits = MACH_MSGH_BITS(dest_disp, reply ? reply_disp : 0) | (o.nports || ool ? MACH_MSGH_BITS_COMPLEX : 0);
	h->msgh_size = (mach_msg_size_t)size;
	h->msgh_remote_port = dest;
	h->msgh_local_port = reply;
	h->msgh_id = id;
	if (o.nports || ool) {
		mach_msg_body_t *b = (void *)(h + 1);
		b->msgh_descriptor_count = (mach_msg_size_t)(o.nports + ool);
		char *d = (char *)(b + 1);
		if (ool) {
			mach_msg_ool_descriptor_t od = { .address = (void *)region, .deallocate = TRUE, .copy = MACH_MSG_VIRTUAL_COPY, .type = MACH_MSG_OOL_DESCRIPTOR,
			    .size = (mach_msg_size_t)((o.n + vm_page_size - 1) & ~(size_t)(vm_page_size - 1)) };
			memcpy(d, &od, sizeof od);
			d += sizeof od;
		}
		if (o.nports) memcpy(d, o.ports, o.nports * sizeof *o.ports);
	}
	if (!ool) memcpy((char *)h + head, o.p, o.n);
	kern_return_t kr = mach_msg(h, MACH_SEND_MSG | opts, (mach_msg_size_t)size, 0, MACH_PORT_NULL, timeout, MACH_PORT_NULL);
	// after a timeout the kernel gives the message back with its rights; mach_msg_destroy releases them
	if (kr == MACH_SEND_TIMED_OUT || kr == MACH_SEND_INTERRUPTED || kr == MACH_SEND_INVALID_DEST) {
		h->msgh_remote_port = MACH_PORT_NULL;
		h->msgh_bits &= ~MACH_MSGH_BITS_REMOTE_MASK;
		mach_msg_destroy(h);
	}
	free(h);
	free(o.p);
	free(o.ports);
	return kr;
}

/* ---- reading ---- */
struct in {
	const uint8_t *p, *end;
	mach_msg_port_descriptor_t *ports;
	size_t nports, next;
	bool failed;
	int depth;
};
static const void *take(struct in *s, size_t n)
{
	size_t pad = (n + 3) & ~(size_t)3;
	if (s->failed || pad < n || (size_t)(s->end - s->p) < pad) { s->failed = true; return NULL; }
	const void *r = s->p;
	s->p += pad;
	return r;
}
static uint32_t get32(struct in *s) { const void *p = take(s, 4); uint32_t v = 0; if (p) memcpy(&v, p, 4); return v; }
static uint64_t get64(struct in *s) { const void *p = take(s, 8); uint64_t v = 0; if (p) memcpy(&v, p, 8); return v; }
static mach_port_t get_port(struct in *s)	// the right moves to the object
{
	if (s->next >= s->nports) { s->failed = true; return MACH_PORT_NULL; }
	mach_port_t p = s->ports[s->next].name;
	s->ports[s->next++].name = MACH_PORT_NULL;
	return p;
}
static xpc_object_t port_value(struct in *s, xpc_type_t t)
{
	mach_port_t p = get_port(s);
	if (s->failed) return NULL;
	struct xpc_port_s *o = xpc_alloc(t, sizeof *o);
	o->port = p;
	return (xpc_object_t)o;
}

static xpc_object_t get_value(struct in *s)
{
	uint32_t type = get32(s);
	if (s->failed || ++s->depth > 64) { s->failed = true; return NULL; }
	xpc_object_t r = NULL;
	switch (type) {
	case 0x1000: r = xpc_null_create(); break;
	case 0x2000: r = xpc_bool_create(get32(s) != 0); break;
	case 0x3000: r = xpc_int64_create((int64_t)get64(s)); break;
	case 0x4000: r = xpc_uint64_create(get64(s)); break;
	case 0x5000: { uint64_t u = get64(s); double d; memcpy(&d, &u, 8); r = xpc_double_create(d); break; }
	case 0x7000: r = xpc_date_create((int64_t)get64(s)); break;
	case 0x8000: {
		uint32_t n = get32(s);
		if (n > OOL_LIMIT) {
			mach_port_t entry = get_port(s);
			vm_address_t a = 0;
			if (s->failed) break;
			kern_return_t kr = vm_map(mach_task_self(), &a, n, 0, VM_FLAGS_ANYWHERE, entry, 0, TRUE,
			    VM_PROT_DEFAULT | VM_PROT_IS_MASK, VM_PROT_DEFAULT | VM_PROT_IS_MASK, VM_INHERIT_NONE);
			if (kr && getenv("PEAR_XPC_TRACE")) fprintf(stderr, "libxpc: vm_map of %u bytes: %s (port %x)\n", n, mach_error_string(kr), entry);
			if (!kr) {
				r = xpc_data_create((const void *)a, n);
				vm_deallocate(mach_task_self(), a, n);
			} else {
				s->failed = true;
			}
			mach_port_deallocate(mach_task_self(), entry);
		} else {
			const void *p = take(s, n);
			if (p) r = xpc_data_create(p, n);
		}
		break;
	}
	case 0x9000: {
		uint32_t n = get32(s);
		const char *p = take(s, n);
		if (p && n && p[n - 1] == 0) r = xpc_string_create(p);
		else s->failed = true;
		break;
	}
	case 0xa000: { const void *p = take(s, 16); if (p) r = xpc_uuid_create(p); break; }
	case 0xb000: r = port_value(s, XT(fd)); break;
	case 0xd000: r = port_value(s, XT(mach_send)); break;
	case 0x12000: r = port_value(s, XT(endpoint)); break;
	case 0x15000: r = port_value(s, XT(mach_recv)); break;
	case 0x1b000: r = port_value(s, XT(mach_send_once)); break;
	case 0xc000: {
		uint64_t size = get64(s);
		mach_port_t p = get_port(s);
		if (s->failed) break;
		struct xpc_shmem_s *o = xpc_alloc(XT(shmem), sizeof *o);
		o->size = size;
		o->port = p;
		r = (xpc_object_t)o;
		break;
	}
	case 0xe000:
	case 0xf000: {
		uint32_t len = get32(s);
		if (s->failed || len > (size_t)(s->end - s->p)) { s->failed = true; break; }
		uint32_t count = get32(s);
		r = type == 0xe000 ? xpc_array_create(NULL, 0) : xpc_dictionary_create(NULL, NULL, 0);
		if (type == 0xe000 && count > 0 && count <= len) {	// measured: a deserialized array has the capacity of its count
			struct xpc_array_s *a = (void *)r;
			a->cap = count;
			a->v = realloc(a->v, count * sizeof *a->v);
			if (!a->v) abort();
		}
		for (uint32_t i = 0; i < count && !s->failed; i++) {
			const char *key = NULL;
			if (type == 0xf000) {
				size_t left = (size_t)(s->end - s->p), k = strnlen((const char *)s->p, left);
				if (k == left) { s->failed = true; break; }
				key = take(s, k + 1);
				if (!key) break;
			}
			xpc_object_t v = get_value(s);
			if (!v) break;
			if (key) dict_put_owned((struct xpc_dict_s *)r, key, v);
			else array_put_owned((struct xpc_array_s *)r, v);
		}
		break;
	}
	default: s->failed = true;
	}
	s->depth--;
	if (s->failed && r) { xpc_release(r); r = NULL; }
	return r;
}

kern_return_t xpc_recv(mach_port_t port, mach_msg_option_t opts, mach_msg_timeout_t timeout, struct xpc_received *out)
{
	size_t size = 4096;
	mach_msg_header_t *h = malloc(size);
	kern_return_t kr;
	memset(out, 0, sizeof *out);
	for (;;) {
		if (!h) abort();
		kr = mach_msg(h, MACH_RCV_MSG | MACH_RCV_LARGE | opts | MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) |
		    MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT), 0, (mach_msg_size_t)size, port, timeout, MACH_PORT_NULL);
		if (kr != MACH_RCV_TOO_LARGE) break;
		size = h->msgh_size + sizeof(mach_msg_audit_trailer_t);
		h = realloc(h, size);
	}
	if (kr) { free(h); return kr; }
	return xpc_parse_message(h, true, out);
}

// reads a received message (header, body and an audit trailer).  The rights and memory of the message are taken; owned: h is freed here
// (a message of a dispatch_mach channel belongs to its dispatch_mach_msg object, which frees it).
kern_return_t xpc_parse_message(mach_msg_header_t *h, bool owned, struct xpc_received *out)
{
	memset(out, 0, sizeof *out);
#define FREE_H() do { if (owned) free(h); } while (0)
	out->id = h->msgh_id;
	mach_msg_audit_trailer_t *tr = (void *)((char *)h + ((h->msgh_size + 3) & ~3u));
	out->token = tr->msgh_audit;

	size_t off = sizeof *h, nports = 0;
	mach_msg_port_descriptor_t *ports = NULL;
	const uint8_t *ool = NULL;
	size_t ool_size = 0;
	if (h->msgh_bits & MACH_MSGH_BITS_COMPLEX) {
		mach_msg_body_t *b = (void *)(h + 1);
		size_t n = b->msgh_descriptor_count;
		off += sizeof *b;
		for (size_t i = 0; i < n; i++) {
			mach_msg_type_descriptor_t *t = (void *)((char *)h + off);
			if (off + sizeof(mach_msg_port_descriptor_t) > h->msgh_size) goto foreign;
			if (i == 0 && t->type == MACH_MSG_OOL_DESCRIPTOR) {
				mach_msg_ool_descriptor_t *od = (void *)t;
				ool = od->address;
				ool_size = od->size;
				off += sizeof *od;
			} else if (t->type == MACH_MSG_PORT_DESCRIPTOR) {
				if (!ports) ports = (void *)t;
				nports++;
				off += sizeof *ports;
			} else {
				goto foreign;	// not a message of XPC
			}
		}
	}
	if (h->msgh_id == XPC_HANDSHAKE_MSGID) {
		if (nports == 2) {
			out->ports[0] = ports[0].name;
			out->ports[1] = ports[1].name;
			out->nports = 2;
		}
		FREE_H();
		return KERN_SUCCESS;
	}
	const uint8_t *body = ool ? ool : (const uint8_t *)h + off;
	size_t body_size = ool ? ool_size : h->msgh_size - off;
	uint32_t magic[2] = { 0, 0 };
	if (body_size >= 8) memcpy(magic, body, 8);
	if (magic[0] == XPC_WIRE_MAGIC && magic[1] == XPC_WIRE_VERSION) {
		struct in s = { body + 8, body + body_size, ports, nports, 0, false, 0 };
		out->msg = get_value(&s);
		if (!out->msg && getenv("PEAR_XPC_TRACE")) fprintf(stderr, "libxpc: cannot read a message (offset %zu of %zu, port %zu of %zu)\n",
		    (size_t)(s.p - body), body_size, s.next, s.nports);
		for (size_t i = 0; i < nports; i++)	// rights that no value took
			if (ports[i].name) mach_port_deallocate(mach_task_self(), ports[i].name);
		// the reply port is the send-once right of the header
		if (out->msg && MACH_MSGH_BITS_REMOTE(h->msgh_bits) == MACH_MSG_TYPE_MOVE_SEND_ONCE) {
			out->reply = h->msgh_remote_port;
			h->msgh_remote_port = MACH_PORT_NULL;
		}
	}
	if (ool) vm_deallocate(mach_task_self(), (vm_address_t)ool, ool_size);
	if (MACH_PORT_VALID(h->msgh_remote_port)) mach_port_deallocate(mach_task_self(), h->msgh_remote_port);
	FREE_H();
	return KERN_SUCCESS;
foreign:
	mach_msg_destroy(h);
	FREE_H();
	return KERN_SUCCESS;
}

/* ---- xpc_make_serialization, xpc_create_from_serialization: the body of a message with the magic 0x42133742 (Apple's graph serializer; measured: test/serialization_test.c) ---- */
#define XPC_SERIALIZATION_MAGIC 0x42133742u
static bool contains_ool(xpc_object_t v, int depth)
{
	xpc_type_t t = v->isa;
	if (depth > 512) return true;
	if (t == XT(fd) || t == XT(shmem) || t == XT(mach_send) || t == XT(mach_recv) || t == XT(mach_send_once) || t == XT(endpoint) || t == XT(connection)) return true;
	if (t == XT(array)) { struct xpc_array_s *a = (void *)v; for (size_t i = 0; i < a->n; i++) if (contains_ool(a->v[i], depth + 1)) return true; }
	else if (t == XT(dictionary)) { struct xpc_dict_s *d = (void *)v; for (size_t i = 0; i < d->n; i++) if (contains_ool(d->e[i].val, depth + 1)) return true; }
	return false;
}
XPC_EXPORT void *xpc_make_serialization_with_ool(xpc_object_t obj, size_t *size, void *ool)
{
	if (ool || contains_ool(obj, 0)) return NULL;	// rights and descriptors have no place in plain bytes; Apple hands them to the "ool" context, which is not supported here
	struct out o = { 0 };
	put32(&o, XPC_SERIALIZATION_MAGIC);
	put32(&o, XPC_WIRE_VERSION);
	put_value(&o, obj);
	if (o.failed || o.nports) { free(o.p); free(o.ports); return NULL; }
	free(o.ports);
	*size = o.n;
	return o.p;
}
XPC_EXPORT void *xpc_make_serialization(xpc_object_t obj, size_t *size) { return xpc_make_serialization_with_ool(obj, size, NULL); }
XPC_EXPORT xpc_object_t xpc_create_from_serialization_with_ool(const void *data, size_t size, void *a, void *b, void *c)
{
	(void)a; (void)b; (void)c;
	uint32_t magic[2] = { 0, 0 };
	if (!data || size < 8) return NULL;
	memcpy(magic, data, 8);
	if (magic[0] != XPC_SERIALIZATION_MAGIC || magic[1] != XPC_WIRE_VERSION) return NULL;
	struct in s = { (const uint8_t *)data + 8, (const uint8_t *)data + size, NULL, 0, 0, false, 0 };
	return get_value(&s);
}
XPC_EXPORT xpc_object_t xpc_create_from_serialization(const void *data, size_t size) { return xpc_create_from_serialization_with_ool(data, size, NULL, NULL, NULL); }
XPC_EXPORT xpc_object_t xpc_create_from_serialization_with_string_cache(const void *data, size_t size, void *cache) { (void)cache; return xpc_create_from_serialization_with_ool(data, size, NULL, NULL, NULL); }
