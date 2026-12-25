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
	void *ool;	// block for file transfers (xpc_make_serialization_with_ool)
	bool message;	// the bytes of a message of a connection or a pipe (the buffer of Apple's is sized from the wire lengths; a file transfer has none)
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

/* ---- the writers of the types: the entry `serialize` of the table of types (libxpc: __xpc_<type>_serialize); each puts the wire id first ---- */
extern xpc_object_t os_transaction_create(const char *description);
static void put_value(struct out *o, xpc_object_t v);
static const struct xpc_vtable *vtable_of(xpc_object_t v);
static void ser_unsupported(xpc_object_t v, struct out *o) { (void)v; o->failed = true; }	// connections, pipes, bundles... cannot be sent
static void ser_null(xpc_object_t v, struct out *o) { (void)v; put32(o, 0x1000); }
static void ser_bool(xpc_object_t v, struct out *o) { put32(o, 0x2000); put32(o, ((struct xpc_bool_s *)v)->v); }
static void ser_int64(xpc_object_t v, struct out *o) { put32(o, 0x3000); put64(o, ((struct xpc_num_s *)v)->v.u); }
static void ser_uint64(xpc_object_t v, struct out *o) { put32(o, 0x4000); put64(o, ((struct xpc_num_s *)v)->v.u); }
static void ser_double(xpc_object_t v, struct out *o) { put32(o, 0x5000); put64(o, ((struct xpc_num_s *)v)->v.u); }
static void ser_date(xpc_object_t v, struct out *o) { put32(o, 0x7000); put64(o, (uint64_t)xpc_date_get_value(v)); }
static void ser_data(xpc_object_t v, struct out *o)
{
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
}
static void ser_string(xpc_object_t v, struct out *o)
{
	struct xpc_string_s *s = (void *)v;
	put32(o, 0x9000);
	put32(o, (uint32_t)s->len + 1);
	put(o, s->s, s->len + 1);
}
static void ser_uuid(xpc_object_t v, struct out *o) { put32(o, 0xa000); put(o, ((struct xpc_uuid_s *)v)->u, 16); }
static void ser_fd(xpc_object_t v, struct out *o) { put32(o, 0xb000); put_port(o, ((struct xpc_port_s *)v)->port, MACH_MSG_TYPE_COPY_SEND); }
static void ser_shmem(xpc_object_t v, struct out *o)
{
	put32(o, 0xc000);
	put64(o, ((struct xpc_shmem_s *)v)->size);
	put_port(o, ((struct xpc_shmem_s *)v)->port, MACH_MSG_TYPE_COPY_SEND);
}
extern mach_port_t xpc_mach_send_once_extract_right(xpc_object_t o);
// libxpc: __xpc_mach_send_once_serialize: the right is taken out of the object and moved (disposition 0x12)
static void ser_mach_send_once(xpc_object_t v, struct out *o) { put32(o, 0x1b000); put_port(o, xpc_mach_send_once_extract_right(v), MACH_MSG_TYPE_MOVE_SEND_ONCE); }
static void ser_mach_send(xpc_object_t v, struct out *o) { put32(o, 0xd000); put_port(o, ((struct xpc_port_s *)v)->port, MACH_MSG_TYPE_COPY_SEND); }
static void ser_endpoint(xpc_object_t v, struct out *o) { put32(o, 0x12000); put_port(o, ((struct xpc_port_s *)v)->port, MACH_MSG_TYPE_COPY_SEND); }
static void ser_array(xpc_object_t v, struct out *o)
{
	struct xpc_array_s *a = (void *)v;
	put32(o, 0xe000);
	size_t at = o->n;
	put32(o, 0);
	put32(o, (uint32_t)a->n);
	for (size_t i = 0; i < a->n; i++) put_value(o, a->v[i]);
	uint32_t len = (uint32_t)(o->n - at - 4);
	memcpy(o->p + at, &len, 4);
}
static void ser_dictionary(xpc_object_t v, struct out *o)	// also an error
{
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
}
// libxpc: __xpc_file_transfer_serialize: the wire id, the number of the transfer, its properties; the transport is started by the callback of the writer
static void ser_file_transfer(xpc_object_t v, struct out *o)
{
	struct xpc_file_transfer_s *ft = (void *)v;
	if (ft->state != XPC_FT_INIT) xpc_assert_fail("self->state == XPC_FILE_TRANSFER_STATE_INIT");
	ft->state = XPC_FT_IN_PROGRESS;
	ft->txn = os_transaction_create("com.apple.xpc.file_transfer.outgoing");
	if (o->message) {	// measured: a message of a connection stops the process in the first append (libxpc: __xpc_serializer_append)
		fprintf(stderr, "Data corruption: Expansion of a non-description/data serializer.\n");
		__builtin_trap();
	}
	put32(o, 0x1a000);
	if (!ft->id) xpc_assert_fail("self->file_transfer_id != 0");
	put64(o, ft->id);
	if (!ft->props) xpc_assert_fail("object");
	put_value(o, ft->props);
	if (!o->ool) xpc_assert_fail("serializer->_ool_serialize_callback != ((void*)0)");
	if (!((bool (^)(xpc_object_t))o->ool)(v)) xpc_assert_fail("success");
}

static void put_value(struct out *o, xpc_object_t v)
{
	const struct xpc_vtable *vt = vtable_of(v);
	if (!vt || !vt->serialize) { o->failed = true; return; }
	((void (*)(xpc_object_t, struct out *))vt->serialize)(v, o);
}

// Apple's connection writes the message in the thread of the caller, so a message with a file transfer stops the caller at xpc_connection_send_message
// (the connection has no transport for it); here the write is later, on the queue of the connection, so the caller asks first
static bool has_file_transfer(xpc_object_t v, int depth)
{
	if (depth > 512) return false;
	if (v->isa == XT(file_transfer)) return true;
	if (v->isa == XT(array)) { struct xpc_array_s *a = (void *)v; for (size_t i = 0; i < a->n; i++) if (has_file_transfer(a->v[i], depth + 1)) return true; }
	else if (v->isa == XT(dictionary)) { struct xpc_dict_s *d = (void *)v; for (size_t i = 0; i < d->n; i++) if (has_file_transfer(d->e[i].val, depth + 1)) return true; }
	return false;
}
void xpc_check_sendable(xpc_object_t m)
{
	if (!has_file_transfer(m, 0)) return;
	struct out o = { 0 };
	o.message = true;
	put_value(&o, m);	// stops the process
	free(o.p);
}
int xpc_send(mach_port_t dest, mach_msg_type_name_t dest_disp, mach_port_t reply, mach_msg_type_name_t reply_disp, mach_msg_id_t id, xpc_object_t msg, mach_msg_option_t opts, mach_msg_timeout_t timeout)
{
	struct out o = { 0 };
	o.message = true;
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
	void *ool;	// block that is given each file transfer that is read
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

/* ---- the readers of the types: the entry `deserialize` of the table (libxpc: __xpc_<type>_deserialize); the wire id was read already ---- */
static xpc_object_t get_value(struct in *s);
static xpc_object_t deser_unsupported(struct in *s) { s->failed = true; return NULL; }
static xpc_object_t deser_null(struct in *s) { (void)s; return xpc_null_create(); }
static xpc_object_t deser_bool(struct in *s) { return xpc_bool_create(get32(s) != 0); }
static xpc_object_t deser_int64(struct in *s) { uint64_t u = get64(s); return s->failed ? NULL : xpc_int64_create((int64_t)u); }
static xpc_object_t deser_uint64(struct in *s) { uint64_t u = get64(s); return s->failed ? NULL : xpc_uint64_create(u); }
static xpc_object_t deser_double(struct in *s) { uint64_t u = get64(s); double d; memcpy(&d, &u, 8); return s->failed ? NULL : xpc_double_create(d); }
static xpc_object_t deser_date(struct in *s) { uint64_t u = get64(s); return s->failed ? NULL : xpc_date_create((int64_t)u); }
static xpc_object_t deser_data(struct in *s)
{
	xpc_object_t r = NULL;
	uint32_t n = get32(s);
	if (n > OOL_LIMIT) {
		mach_port_t entry = get_port(s);
		vm_address_t a = 0;
		if (s->failed) return NULL;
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
	return r;
}
static xpc_object_t deser_string(struct in *s)
{
	uint32_t n = get32(s);
	const char *p = take(s, n);
	if (p && n && p[n - 1] == 0) return xpc_string_create(p);
	s->failed = true;
	return NULL;
}
static xpc_object_t deser_uuid(struct in *s) { const void *p = take(s, 16); return p ? xpc_uuid_create(p) : NULL; }
static xpc_object_t deser_fd(struct in *s) { return port_value(s, XT(fd)); }
static xpc_object_t deser_mach_send(struct in *s) { return port_value(s, XT(mach_send)); }
static xpc_object_t deser_endpoint(struct in *s) { return port_value(s, XT(endpoint)); }
static xpc_object_t deser_mach_recv(struct in *s) { return port_value(s, XT(mach_recv)); }
static xpc_object_t deser_mach_send_once(struct in *s) { return port_value(s, XT(mach_send_once)); }
static xpc_object_t deser_shmem(struct in *s)
{
	uint64_t size = get64(s);
	mach_port_t p = get_port(s);
	if (s->failed) return NULL;
	struct xpc_shmem_s *o = xpc_alloc(XT(shmem), sizeof *o);
	o->size = size;
	o->port = p;
	return (xpc_object_t)o;
}
static xpc_object_t deser_container(struct in *s, bool is_array)
{
	uint32_t len = get32(s);
	if (s->failed || len > (size_t)(s->end - s->p)) { s->failed = true; return NULL; }
	uint32_t count = get32(s);
	xpc_object_t r = is_array ? xpc_array_create(NULL, 0) : xpc_dictionary_create(NULL, NULL, 0);
	if (is_array && count > 0 && count <= len) {	// measured: a deserialized array has the capacity of its count
		struct xpc_array_s *a = (void *)r;
		a->cap = count;
		a->v = realloc(a->v, count * sizeof *a->v);
		if (!a->v) abort();
	}
	for (uint32_t i = 0; i < count && !s->failed; i++) {
		const char *key = NULL;
		if (!is_array) {
			size_t left = (size_t)(s->end - s->p), k = strnlen((const char *)s->p, left);
			if (k == left) { s->failed = true; break; }
			key = take(s, k + 1);
			if (!key) break;
		}
		xpc_object_t v = get_value(s);
		if (!v) break;
		if (key) dict_put_owned_wire((struct xpc_dict_s *)r, key, v);
		else array_put_owned((struct xpc_array_s *)r, v);
	}
	return r;
}
static xpc_object_t deser_array(struct in *s) { return deser_container(s, true); }
static xpc_object_t deser_dictionary(struct in *s) { return deser_container(s, false); }
// libxpc: __xpc_file_transfer_deserialize: without a callback of the reader there is no transport, the message is not read
static xpc_object_t deser_file_transfer(struct in *s)
{
	void *cb = s->ool;
	if (!cb) { s->failed = true; return NULL; }
	uint64_t id = get64(s);
	if (s->failed || !id) { s->failed = true; return NULL; }
	struct xpc_file_transfer_s *ft = xpc_file_transfer_new();	// takes a number of this process, which the wire one replaces
	ft->id = id;
	uint32_t cls = get32(s);
	if (s->failed || cls != 0xf000) { xpc_release((xpc_object_t)ft); s->failed = true; return NULL; }
	xpc_object_t props = deser_dictionary(s);
	if (!props || s->failed) { if (props) xpc_release(props); xpc_release((xpc_object_t)ft); s->failed = true; return NULL; }
	xpc_release(ft->props);
	ft->props = props;
	((void (^)(xpc_object_t))cb)((xpc_object_t)ft);
	return (xpc_object_t)ft;
}

static bool class_id_valid(uint32_t id) { return !(id & 0xfff00fff) && id >= 0x1000 && id < 0x1e000; }	// libxpc: __xpc_class_id_valid
static xpc_object_t get_value(struct in *s)
{
	uint32_t type = get32(s);
	if (s->failed || ++s->depth > 64) { s->failed = true; return NULL; }
	xpc_object_t r = NULL;
	const struct xpc_vtable *vt = class_id_valid(type) ? &_xpc_vtables[type >> 12] : NULL;
	if (vt && vt->deserialize) r = ((xpc_object_t (*)(struct in *))vt->deserialize)(s);
	else s->failed = true;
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

// the body of a message that __xpc_payload_create_from_mach_msg cut into its parts (libxpc: _xpc_graph_unpack): the payload owns the bytes, the message its rights;
// the rights that no value takes are given back here and cleared in the descriptors, so that the destruction of the message does not give them back twice (the reply right was taken from the header by the caller)
kern_return_t xpc_unpack_payload(mach_msg_header_t *h, const uint8_t *body, size_t body_size, mach_msg_port_descriptor_t *ports, size_t nports, struct xpc_received *out)
{
	memset(out, 0, sizeof *out);
	out->id = h->msgh_id;
	mach_msg_audit_trailer_t *tr = (void *)((char *)h + ((h->msgh_size + 3) & ~3u));
	out->token = tr->msgh_audit;
	uint32_t magic[2] = { 0, 0 };
	if (body_size >= 8) memcpy(magic, body, 8);
	if (magic[0] == XPC_WIRE_MAGIC && magic[1] == XPC_WIRE_VERSION) {
		struct in s = { body + 8, body + body_size, ports, nports, 0, false, 0, NULL };
		out->msg = get_value(&s);
		for (size_t i = 0; i < nports; i++)
			if (ports[i].name) { mach_port_deallocate(mach_task_self(), ports[i].name); ports[i].name = MACH_PORT_NULL; }
	}
	return KERN_SUCCESS;
}

/* ---- xpc_make_serialization, xpc_create_from_serialization: the body of a message with the magic 0x42133742 (Apple's graph serializer; measured: test/serialization_test.c).
   The "ool" argument is a block: the writer calls it with each file transfer (bool (^)(xpc_object_t), true when the transport was started), the reader calls
   its block with each file transfer it made (void (^)(xpc_object_t)); without one a message with a file transfer is not made and not read. ---- */
#define XPC_SERIALIZATION_MAGIC 0x42133742u
static bool contains_ool(xpc_object_t v, int depth)
{
	xpc_type_t t = v->isa;
	if (depth > 512) return true;
	if (t == XT(fd) || t == XT(shmem) || t == XT(mach_send) || t == XT(mach_recv) || t == XT(mach_send_once) || t == XT(endpoint) || t == XT(connection) || t == XT(file_transfer)) return true;
	if (t == XT(array)) { struct xpc_array_s *a = (void *)v; for (size_t i = 0; i < a->n; i++) if (contains_ool(a->v[i], depth + 1)) return true; }
	else if (t == XT(dictionary)) { struct xpc_dict_s *d = (void *)v; for (size_t i = 0; i < d->n; i++) if (contains_ool(d->e[i].val, depth + 1)) return true; }
	return false;
}
XPC_EXPORT void *xpc_make_serialization_with_ool(xpc_object_t obj, size_t *size, void *ool)
{
	if (!ool && contains_ool(obj, 0)) return NULL;	// rights and descriptors have no place in plain bytes
	struct out o = { 0 };
	o.ool = ool;
	put32(&o, XPC_SERIALIZATION_MAGIC);
	put32(&o, XPC_WIRE_VERSION);
	put_value(&o, obj);
	if (o.failed || o.nports) { free(o.p); free(o.ports); return NULL; }
	free(o.ports);
	*size = o.n;
	return o.p;
}
XPC_EXPORT void *xpc_make_serialization(xpc_object_t obj, size_t *size) { return xpc_make_serialization_with_ool(obj, size, NULL); }
XPC_EXPORT xpc_object_t xpc_create_from_serialization_with_ool(const void *data, size_t size, void *ool)
{
	uint32_t magic[2] = { 0, 0 };
	if (!data || size < 8) return NULL;
	memcpy(magic, data, 8);
	if (magic[0] != XPC_SERIALIZATION_MAGIC || magic[1] != XPC_WIRE_VERSION) return NULL;
	struct in s = { (const uint8_t *)data + 8, (const uint8_t *)data + size, NULL, 0, 0, false, 0, ool };
	return get_value(&s);
}
XPC_EXPORT xpc_object_t xpc_create_from_serialization(const void *data, size_t size) { return xpc_create_from_serialization_with_ool(data, size, NULL); }
XPC_EXPORT xpc_object_t xpc_create_from_serialization_with_string_cache(const void *data, size_t size, void *cache) { (void)cache; return xpc_create_from_serialization_with_ool(data, size, NULL); }

/* ---- the length of a value on the wire (the entry `wire_length`: what follows the wire id, up to padding; -1 when the type cannot be skipped) ---- */
static size_t wl_fixed(struct in *s, size_t n) { (void)s; return n; }
static size_t wl_0(struct in *s) { return wl_fixed(s, 0); }
static size_t wl_4(struct in *s) { return wl_fixed(s, 4); }
static size_t wl_8(struct in *s) { return wl_fixed(s, 8); }
static size_t wl_16(struct in *s) { return wl_fixed(s, 16); }
static size_t wl_minus1(struct in *s) { (void)s; return (size_t)-1; }
static size_t wl_var(struct in *s)	// libxpc: __xpc_wire_length: the 4 bytes of the length are taken, the length is the answer
{
	if ((size_t)(s->end - s->p) < 4) return 0;
	uint32_t n;
	memcpy(&n, s->p, 4);
	s->p += 4;
	return n;
}

/* ---- the table of types (libxpc: __xpc_vtables): an entry of 160 bytes for each wire id >> 12.  Columns as Apple's: wire id, name, copy, equal, hash, short description,
   description, debug description, debug (text into a buffer), serialize, deserialize, wire length, dispose, size of the object.  The functions of the operations
   that every type shares are the same here; the descriptions return a text (char *) where Apple's append to their serializer, and the object sizes are
   Apple's, not the sizes of our structures. ---- */
extern xpc_object_t xpc_copy(xpc_object_t o);
extern bool xpc_equal(xpc_object_t a, xpc_object_t b);
extern size_t xpc_hash(xpc_object_t o);
extern char *xpc_copy_short_description(xpc_object_t o);
static xpc_object_t vt_copy(xpc_object_t o) { return xpc_copy(o); }
static bool vt_equal(xpc_object_t a, xpc_object_t b) { return xpc_equal(a, b); }
static size_t vt_hash(xpc_object_t o) { return xpc_hash(o); }
static char *vt_short_desc(xpc_object_t o) { return xpc_copy_short_description(o); }
static char *vt_desc(xpc_object_t o) { return xpc_copy_short_description(o); }
static char *vt_debug_desc(xpc_object_t o) { return xpc_copy_description(o); }
static void vt_debug(xpc_object_t o, char *buf, size_t n)
{
	char *d = xpc_copy_description(o);
	snprintf(buf, n, "%s", d);
	free(d);
}
static void vt_dispose(xpc_object_t o) { xpc_dispose_contents(o); }
#define VT(idx, nm, eq, sh, dd, dbg, sz, ser, de, wl) \
	[idx] = { (uint64_t)(idx) << 12, nm, (void *)vt_copy, (eq) ? (void *)vt_equal : NULL, (void *)vt_hash, (sh) ? (void *)vt_short_desc : NULL, (void *)vt_desc, \
	    (dd) ? (void *)vt_debug_desc : NULL, (dbg) ? (void *)vt_debug : NULL, (void *)ser, (void *)de, (void *)wl, (void *)vt_dispose, sz, { 0 } }
struct xpc_vtable _xpc_vtables[30] = {
	VT(0, "base", 0, 0, 1, 1, 0x18, ser_unsupported, deser_unsupported, wl_minus1),
	VT(1, "null", 1, 0, 1, 1, 0x18, ser_null, deser_null, wl_0),
	VT(2, "bool", 1, 0, 1, 1, 0x20, ser_bool, deser_bool, wl_4),
	VT(3, "int64", 1, 0, 1, 1, 0x20, ser_int64, deser_int64, wl_8),
	VT(4, "uint64", 1, 0, 1, 1, 0x20, ser_uint64, deser_uint64, wl_8),
	VT(5, "double", 1, 0, 1, 1, 0x20, ser_double, deser_double, wl_8),
	VT(6, "pointer", 1, 0, 0, 1, 0x20, ser_unsupported, deser_unsupported, wl_minus1),
	VT(7, "date", 1, 0, 1, 1, 0x20, ser_date, deser_date, wl_8),
	VT(8, "data", 1, 0, 1, 1, 0x38, ser_data, deser_data, wl_var),
	VT(9, "string", 1, 0, 1, 1, 0x28, ser_string, deser_string, wl_var),
	VT(10, "uuid", 1, 0, 1, 1, 0x28, ser_uuid, deser_uuid, wl_16),
	VT(11, "fd", 1, 0, 0, 1, 0x20, ser_fd, deser_fd, wl_minus1),
	VT(12, "shmem", 1, 0, 0, 1, 0x30, ser_shmem, deser_shmem, wl_minus1),
	VT(13, "mach send right", 1, 0, 0, 1, 0x20, ser_mach_send, deser_mach_send, wl_minus1),
	VT(14, "array", 1, 1, 1, 1, 0x30, ser_array, deser_array, wl_var),
	VT(15, "dictionary", 1, 0, 1, 1, 0x58, ser_dictionary, deser_dictionary, wl_var),
	VT(16, "error", 1, 0, 1, 0, 0x58, ser_dictionary, deser_dictionary, wl_var),
	VT(17, "connection", 1, 0, 0, 1, 0x110, ser_unsupported, deser_unsupported, wl_minus1),
	VT(18, "endpoint", 1, 0, 0, 1, 0x20, ser_endpoint, deser_endpoint, wl_minus1),
	VT(19, "serializer", 0, 0, 0, 1, 0xa0, ser_unsupported, deser_unsupported, wl_0),
	VT(20, "pipe", 0, 0, 0, 1, 0x38, ser_unsupported, deser_unsupported, wl_minus1),
	VT(21, "mach receive right", 1, 0, 0, 1, 0x28, ser_unsupported, deser_mach_recv, wl_minus1),
	VT(22, "bundle", 1, 0, 0, 1, 0x140, ser_unsupported, deser_unsupported, wl_minus1),
	VT(23, "service", 1, 0, 0, 1, 0x50, ser_unsupported, deser_unsupported, wl_minus1),
	VT(24, "service instance", 1, 0, 0, 1, 0x98, ser_unsupported, deser_unsupported, wl_minus1),
	VT(25, "activity", 1, 0, 1, 1, 0x98, ser_unsupported, deser_unsupported, wl_minus1),
	VT(26, "file transfer", 1, 0, 1, 1, 0, ser_file_transfer, deser_file_transfer, wl_minus1),
	VT(27, "mach send once right", 1, 0, 0, 1, 0x20, ser_mach_send_once, deser_mach_send_once, wl_minus1),
	VT(28, "rich error", 1, 0, 1, 1, 0x30, ser_unsupported, deser_unsupported, wl_var),
	VT(29, "string cache", 1, 0, 1, 1, 0x48, ser_unsupported, deser_unsupported, wl_minus1),
};
// the class of each entry; the base entry has none
static const struct { xpc_type_t t; unsigned idx; } vt_classes[] = {
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_null, 1 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_bool, 2 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_int64, 3 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_uint64, 4 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_double, 5 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_pointer, 6 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_date, 7 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_data, 8 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_string, 9 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_uuid, 10 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_fd, 11 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_shmem, 12 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_mach_send, 13 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_array, 14 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_dictionary, 15 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_error, 16 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_connection, 17 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_endpoint, 18 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_serializer, 19 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_pipe, 20 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_mach_recv, 21 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_bundle, 22 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_service, 23 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_service_instance, 24 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_activity, 25 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_file_transfer, 26 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_mach_send_once, 27 },
	{ (xpc_type_t)&OBJC_CLASS_$_OS_xpc_rich_error, 28 }, { (xpc_type_t)&OBJC_CLASS_$_OS_xpc_string_cache, 29 },
};
static const struct xpc_vtable *vtable_of(xpc_object_t v)
{
	for (size_t i = 0; i < sizeof vt_classes / sizeof *vt_classes; i++)
		if (vt_classes[i].t == v->isa) return &_xpc_vtables[vt_classes[i].idx];
	return NULL;
}
// the name of a type as xpc_type_get_name prints it (value.c): NULL when the type is not in the table
const char *xpc_vtable_name(xpc_type_t t)
{
	for (size_t i = 0; i < sizeof vt_classes / sizeof *vt_classes; i++)
		if (vt_classes[i].t == t) return _xpc_vtables[vt_classes[i].idx].name;
	return NULL;
}
static xpc_type_t type_from_id(uint32_t id)
{
	for (size_t i = 0; i < sizeof vt_classes / sizeof *vt_classes; i++)
		if (vt_classes[i].idx == id >> 12) return vt_classes[i].t;
	return NULL;
}

/* ---- xpc_traverse_serialized_data (libxpc: __xpc_traverse_dictionary, __xpc_traverse_array, __xpc_traverse_simple, __xt_do_container_element_action; measured:
   test/traverse_test.c): the bytes of a serialization (xpc_make_serialization) are walked without making objects; the handler of the traverser (at +0x10) is
   called with an event.  What it answers to the events of a value says what happens to it. ---- */
struct xpc_traverser { void *a, *b; int (*handler)(struct xpc_traverser *, int, void *); };
enum { XT_BEGIN = 0, XT_END = 1, XT_CONTAINER_BEGIN = 2, XT_CONTAINER_END = 3, XT_ARRAY_ELEMENT = 4, XT_DICTIONARY_KEY = 5, XT_SIMPLE = 6, XT_OBJECT = 7 };
// answers: 0 go on, 1 skip the value (element events), 2 make the object and give it with XT_OBJECT, 3 stop
struct xt_container { xpc_type_t type; uint64_t count; };
struct xt_element { uint64_t index_or_key; xpc_type_t type; };
struct xt_simple { xpc_type_t type; uint64_t length; uint64_t value; uint64_t unused; };
static int xt_traverse_dictionary(struct in *s, struct xpc_traverser *t);
static int xt_traverse_array(struct in *s, struct xpc_traverser *t);
static int xt_traverse_simple(struct in *s, uint32_t id, struct xpc_traverser *t);
static bool skip_value(struct in *s, uint32_t id)	// libxpc: __xpc_graph_deserializer_skip_value
{
	if (!class_id_valid(id)) return false;
	size_t n = ((size_t (*)(struct in *))_xpc_vtables[id >> 12].wire_length)(s);
	if (n == (size_t)-1) return false;
	size_t pad = (n + 3) & ~(size_t)3;
	if (pad < n || (size_t)(s->end - s->p) < pad) return false;
	s->p += pad;
	return true;
}
static int xt_element_action(struct in *s, int action, struct xpc_traverser *t, uint32_t id, int depth)
{
	if (action > 3) return 0;
	if (action == 3) return 2;
	if (action == 1) return skip_value(s, id) ? 0 : 1;
	bool container = (id & 0xffffefffu) == 0xe000;
	if (container && s->depth >= 0x200) return 0;	// libxpc: __xpc_graph_deserializer_enter_container (512 levels)
	if (container) s->depth++;
	int r;
	if (action == 2) {
		const struct xpc_vtable *vt = &_xpc_vtables[id >> 12];
		xpc_object_t obj = vt->deserialize ? ((xpc_object_t (*)(struct in *))vt->deserialize)(s) : NULL;
		if (s->failed && obj) { xpc_release(obj); obj = NULL; }
		if (!obj) return 1;
		int a = t->handler(t, XT_OBJECT, obj);
		xpc_release(obj);
		if (a == 3) return 2;
		r = 0;
	} else {
		r = id == 0xf000 ? xt_traverse_dictionary(s, t) : id == 0xe000 ? xt_traverse_array(s, t) : xt_traverse_simple(s, id, t);
		if (r) return r;
	}
	if (container) s->depth = depth;
	return 0;
}
static bool xt_read_u32(struct in *s, uint32_t *v)
{
	if ((size_t)(s->end - s->p) < 4) return false;
	memcpy(v, s->p, 4);
	s->p += 4;
	return true;
}
static int xt_traverse_dictionary(struct in *s, struct xpc_traverser *t)
{
	uint32_t count;
	size_t len = ((size_t (*)(struct in *))_xpc_vtables[15].wire_length)(s);
	if (len == (size_t)-1 || !xt_read_u32(s, &count) || count > 0x1000000) return 1;
	struct xt_container c = { XT(dictionary), count };
	int r = t->handler(t, XT_CONTAINER_BEGIN, &c);
	if (r) { if (r != 3) xpc_api_misuse("Client returned invalid action for dictionary container start event"); return 2; }
	int depth = s->depth;
	for (uint32_t i = 0; i < count; i++) {
		size_t left = (size_t)(s->end - s->p), k = strnlen((const char *)s->p, left);
		size_t padded = (k + 1 + 3) & ~(size_t)3;
		if (k == left || padded > left) return 1;
		const char *key = (const char *)s->p;
		s->p += padded;
		uint32_t id;
		if (!xt_read_u32(s, &id) || !class_id_valid(id)) return 1;
		struct xt_element e = { (uint64_t)(uintptr_t)key, type_from_id(id) };
		int action = t->handler(t, XT_DICTIONARY_KEY, &e);
		r = xt_element_action(s, action, t, id, depth);
		if (r) return r;
	}
	r = t->handler(t, XT_CONTAINER_END, NULL);
	if (!r) return 0;
	if (r != 3) xpc_api_misuse("Client returned invalid action for dictionary container end event");
	return 2;
}
static int xt_traverse_array(struct in *s, struct xpc_traverser *t)
{
	uint32_t count;
	size_t len = ((size_t (*)(struct in *))_xpc_vtables[14].wire_length)(s);
	if (len == (size_t)-1 || !xt_read_u32(s, &count) || count > 0x1000000) return 1;
	struct xt_container c = { XT(array), count };
	int r = t->handler(t, XT_CONTAINER_BEGIN, &c);
	if (r) { if (r != 3) xpc_api_misuse("Client returned invalid action for array container start event"); return 2; }
	int depth = s->depth;
	for (uint64_t i = 0; i < count; i++) {
		uint32_t id;
		if (!xt_read_u32(s, &id) || !class_id_valid(id)) return 1;
		struct xt_element e = { i, type_from_id(id) };
		int action = t->handler(t, XT_ARRAY_ELEMENT, &e);
		r = xt_element_action(s, action, t, id, depth);
		if (r) return r;
	}
	r = t->handler(t, XT_CONTAINER_END, NULL);
	if (!r) return 0;
	if (r != 3) xpc_api_misuse("Client returned invalid action for array container end event");
	return 2;
}
static int xt_traverse_simple(struct in *s, uint32_t id, struct xpc_traverser *t)
{
	struct xt_simple v = { type_from_id(id), 0, 0, 0 };
	size_t left = (size_t)(s->end - s->p);
	switch (id) {
	case 0x2000: v.length = 4; if (left < 4) return 1; { uint32_t b; memcpy(&b, s->p, 4); v.value = b; } s->p += 4; break;
	case 0x3000: case 0x4000: case 0x5000: case 0x7000: v.length = 8; if (left < 8) return 1; memcpy(&v.value, s->p, 8); s->p += 8; break;
	case 0xa000: v.length = 16; if (left < 16) return 1; v.value = (uint64_t)(uintptr_t)s->p; s->p += 16; break;
	case 0x8000: case 0x9000: {
		uint32_t n;
		if (!xt_read_u32(s, &n)) return 1;
		size_t padded = ((size_t)n + 3) & ~(size_t)3;
		if (padded < n || padded > (size_t)(s->end - s->p) || n > OOL_LIMIT) return 1;
		if (id == 0x9000 && (!n || s->p[n - 1])) return 1;
		v.length = n; v.value = (uint64_t)(uintptr_t)s->p; s->p += padded;
		break;
	}
	default:	// the other types have no element event: they are skipped
		return skip_value(s, id) ? 0 : 1;
	}
	int r = t->handler(t, XT_SIMPLE, &v);
	if (!r) return 0;
	if (r != 3) xpc_api_misuse("Client returned invalid action for simple element event");
	return 2;
}
XPC_EXPORT void xpc_traverse_serialized_data(const void *data, size_t size, struct xpc_traverser *t)
{
	int status = 1;
	t->handler(t, XT_BEGIN, NULL);
	struct in s = { data, (const uint8_t *)data + size, NULL, 0, 0, false, 0, NULL };
	uint32_t magic, version, id;
	if (data && xt_read_u32(&s, &magic) && magic == XPC_SERIALIZATION_MAGIC && xt_read_u32(&s, &version) && version == XPC_WIRE_VERSION && xt_read_u32(&s, &id) && class_id_valid(id))
		status = id == 0xf000 ? xt_traverse_dictionary(&s, t) : id == 0xe000 ? xt_traverse_array(&s, t) : xt_traverse_simple(&s, id, t);
	t->handler(t, XT_END, &status);
}
