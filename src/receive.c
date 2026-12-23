// SPDX-License-Identifier: BSD-2-Clause
// The receiving end of a message that a dispatch_mach channel or a remote transport brought: xpc_receive_mach_msg, the payload (OS_xpc_payload) that cuts a Mach
// message into its bytes and rights, xpc_receive_remote_msg, the hooks of a remote transport, the accessors of the request that a received dictionary carries,
// __xpc_pipe_handle_mig.  What Apple's library does was read in its code (macOS 26.7.2) and measured with test/receive_test.c and test/remote_test.c.
#include "internal.h"
#include <errno.h>
#include <objc/message.h>
#include <objc/runtime.h>

extern void _os_object_release(void *);
extern xpc_object_t xpc_create_from_serialization_with_ool(const void *data, size_t size, void *ool);
extern void xpc_transaction_end(void);
extern bool xpc_receive_mach_msg_validate_hdr(mach_msg_header_t *h);
extern const dispatch_block_t _dispatch_data_destructor_vm_deallocate;	// libdispatch: the destructor that vm_deallocates

/* ---- OS_xpc_payload: a class below NSObject whose instance (0x40 bytes) holds the bytes of a message and where its rights are (libxpc: __xpc_payload_alloc) ---- */
struct payload {
	Class isa;
	dispatch_data_t data;		// 0x08 the memory when the bytes came out of line (it is given back with the payload)
	const uint8_t *ptr;		// 0x10 the bytes
	size_t len;			// 0x18
	uint8_t transport;		// 0x20 1: a Mach message (dispatch_mach_msg at 0x28), 0: bytes
	dispatch_mach_msg_t dmsg;	// 0x28
	mach_msg_port_descriptor_t *ports;	// 0x30 the port descriptors of the message
	size_t nports;			// 0x38
};
static Class payload_class;
static void payload_dealloc(id self, SEL cmd)	// libxpc: __xpc_payload_dispose
{
	struct payload *p = (void *)self;
	if (p->data) dispatch_release(p->data);
	if (p->transport == 1 && p->dmsg) {	// the rights that are left in the message go back
		mach_msg_destroy(dispatch_mach_msg_get_msg(p->dmsg, NULL));
		dispatch_release(p->dmsg);
	}
	struct objc_super sup = { self, class_getSuperclass(payload_class) };
	((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, cmd);
}
static dispatch_once_t payload_once;
static void payload_class_make(void *unused)
{
	(void)unused;
	Class c = objc_allocateClassPair(objc_getClass("NSObject"), "OS_xpc_payload", 0);
	if (!c) abort();
	class_addIvar(c, "_data", sizeof(void *), 3, "@");
	class_addIvar(c, "_ptr", sizeof(void *), 3, "^v");
	class_addIvar(c, "_len", sizeof(size_t), 3, "Q");
	class_addIvar(c, "_transport", 1, 0, "C");
	class_addIvar(c, "_dmsg", sizeof(void *), 3, "@");
	class_addIvar(c, "_ports", sizeof(void *), 3, "^v");
	class_addIvar(c, "_nports", sizeof(size_t), 3, "Q");
	class_addMethod(c, sel_registerName("dealloc"), (IMP)payload_dealloc, "v@:");
	objc_registerClassPair(c);
	payload_class = c;
}
static struct payload *payload_alloc(void)
{
	dispatch_once_f(&payload_once, NULL, payload_class_make);
	return (struct payload *)class_createInstance(payload_class, 0);
}
extern void objc_release(id);
static void payload_release(struct payload *p) { objc_release((id)p); }

// libxpc: __xpc_payload_create_from_mach_msg.  The second argument must be true ("dictionary": the payload of a message of Mach is the dictionary).
// A message with descriptors has the bytes out of line (the first descriptor) or after its descriptors; only port descriptors may follow the first.
XPC_EXPORT void *_xpc_payload_create_from_mach_msg(dispatch_mach_msg_t dmsg, int dictionary)
{
	struct payload *p = payload_alloc();
	p->transport = 1;
	dispatch_retain(dmsg);
	p->dmsg = dmsg;
	if (!dictionary) xpc_assert_fail("dictionary");
	size_t size = 0;
	mach_msg_header_t *h = dispatch_mach_msg_get_msg(dmsg, &size);
	if (!(h->msgh_bits & MACH_MSGH_BITS_COMPLEX)) {
		p->ptr = (const uint8_t *)(h + 1);
		p->len = size - sizeof *h;
		return p;
	}
	mach_msg_body_t *b = (void *)(h + 1);
	uint32_t n = b->msgh_descriptor_count;
	char *d = (char *)(b + 1);
	if (n) {
		mach_msg_port_descriptor_t *ports;
		if (((mach_msg_type_descriptor_t *)d)->type == MACH_MSG_OOL_DESCRIPTOR) {
			mach_msg_ool_descriptor_t *od = (void *)d;
			p->data = dispatch_data_create(od->address, od->size, NULL, _dispatch_data_destructor_vm_deallocate);
			od->deallocate = 0;	// the data object gives the memory back
			p->ptr = od->address;
			p->len = od->size;
			ports = (void *)(d + sizeof *od);
			p->ports = ports;
			n--;
		} else {
			ports = (void *)d;
			p->ports = ports;
		}
		for (uint32_t i = 0; i < n; i++)
			if (ports[i].type != MACH_MSG_PORT_DESCRIPTOR) { payload_release(p); return NULL; }
		p->nports = n;
		if (!p->data) {
			p->ptr = (const uint8_t *)(ports + n);
			p->len = (size_t)((char *)h + size - (char *)(ports + n));
		}
		return p;
	}
	payload_release(p);
	return NULL;
}

/* ---- the request of a received dictionary (libxpc: the received message that sits in the dictionary: reply right or reply id, voucher, flags) ---- */
struct xpc_remote_hooks { size_t size; void (*msg_dispose)(xpc_connection_t, uint64_t); void *send_reply; void *extension_cls; void *extension_xet; };
static struct xpc_remote_hooks *remote_hooks;

// libxpc: __xpc_message_request_destroy: what a received dictionary gives back when it goes: the answer that was never sent (a remote one tells the hook), the
// voucher, the transaction.  The mach reply right is given back by the code that disposes a dictionary.
void xpc_dictionary_request_dispose(struct xpc_dict_s *d)
{
	if (d->subtype != 1 && d->subtype != 2) return;
	if ((d->req_flags & 1) && d->remote_reply_id && remote_hooks) remote_hooks->msg_dispose(d->conn, d->remote_reply_id);
	if (d->voucher) _os_object_release(d->voucher);
	if (d->req_flags & 2) xpc_transaction_end();
}

// a message that a connection received (libxpc: __xpc_connection_unpack_message): a request holds a transaction until its dictionary goes (or until the reply that
// takes its place goes)
void xpc_dictionary_mark_received(struct xpc_dict_s *d, mach_msg_id_t id)
{
	d->subtype = 1;
	d->req_flags = (uint8_t)((id == 0x40000000) << 2);
	if (id == XPC_MSGID) { xpc_transaction_begin(); d->req_flags |= 2; }
}
static void received_set(struct xpc_dict_s *d, uint8_t flags, xpc_connection_t conn, void *voucher)
{
	d->subtype = 1;
	d->req_flags = flags;
	d->voucher = voucher;
	if (conn) d->conn = xpc_retain(conn);
}

// libxpc: xpc_receive_mach_msg.  dmsg stays the caller's.  transaction: the caller began a transaction for this message; it goes to the message, or ends here
// when no message comes of it.  voucher is given to the message, or released.  Returns 0 and the dictionary in *out, or -1.
XPC_EXPORT int xpc_receive_mach_msg(dispatch_mach_msg_t dmsg, bool transaction, void *voucher, xpc_connection_t conn, xpc_object_t *out)
{
	mach_msg_header_t *h = dispatch_mach_msg_get_msg(dmsg, NULL);
	if (!xpc_receive_mach_msg_validate_hdr(h)) {
		if (transaction) xpc_transaction_end();
		if (voucher) _os_object_release(voucher);
		mach_msg_destroy(h);
		return -1;
	}
	mach_port_t reply = h->msgh_remote_port;	// the request takes the right of the answer out of the header
	h->msgh_remote_port = MACH_PORT_NULL;
	uint8_t flags = (uint8_t)(((h->msgh_id == 0x40000000) << 2) | ((transaction ? 1 : 0) << 1));
	struct payload *p = _xpc_payload_create_from_mach_msg(dmsg, 1);
	struct xpc_received r;
	memset(&r, 0, sizeof r);
	if (p) {
		xpc_unpack_payload(h, p->ptr, p->len, p->ports, p->nports, &r);
		payload_release(p);
	}
	if (!r.msg || r.msg->isa != XT(dictionary)) {
		if (r.msg) xpc_release(r.msg);
		if (MACH_PORT_VALID(reply)) mach_port_deallocate(mach_task_self(), reply);
		if (voucher) _os_object_release(voucher);
		if (transaction) xpc_transaction_end();
		return -1;
	}
	struct xpc_dict_s *d = (void *)r.msg;
	d->reply_port = reply;
	d->reply_id = r.id;
	d->token = r.token;
	d->has_token = true;
	received_set(d, flags, conn, voucher);
	*out = r.msg;
	return 0;
}

// libxpc: xpc_receive_remote_msg: the bytes of a message of a remote transport (a serialization), the id its answer has to carry
XPC_EXPORT xpc_object_t xpc_receive_remote_msg(const void *data, size_t len, bool transaction, uint64_t reply_id, xpc_connection_t conn, void *ool)
{
	xpc_object_t o = data ? xpc_create_from_serialization_with_ool(data, len, ool) : NULL;
	if (!o || o->isa != XT(dictionary)) {	// what the request gives back for a message that was never made
		if (o) xpc_release(o);
		if (reply_id && remote_hooks) remote_hooks->msg_dispose(conn, reply_id);
		if (transaction) xpc_transaction_end();
		return NULL;
	}
	struct xpc_dict_s *d = (void *)o;
	d->remote_reply_id = reply_id;
	received_set(d, (uint8_t)(1 | ((transaction ? 1 : 0) << 1)), conn, NULL);
	return o;
}

// libxpc: xpc_install_remote_hooks: once per process, all four hooks
XPC_EXPORT void xpc_install_remote_hooks(struct xpc_remote_hooks *h)
{
	if (remote_hooks) xpc_assert_fail("!globals->remote_hooks");
	if (h->size != sizeof *h) xpc_assert_fail("hooks->size == sizeof(*hooks)");
	if (!h->msg_dispose) xpc_assert_fail("hooks->msg_dispose");
	if (!h->send_reply) xpc_assert_fail("hooks->send_reply");
	if (!h->extension_cls) xpc_assert_fail("hooks->extension.cls");
	if (!h->extension_xet) xpc_assert_fail("hooks->extension.xet");
	remote_hooks = h;
}
// libxpc: xpc_get_attachment_endpoint: a field of the state of the process that nothing in the library sets
XPC_EXPORT xpc_object_t xpc_get_attachment_endpoint(void) { return NULL; }

/* ---- the accessors of the request ---- */
// libxpc: __xpc_dictionary_get_transaction: whether the received message holds a transaction; 0 for a dictionary that was not received
XPC_EXPORT bool _xpc_dictionary_get_transaction(xpc_object_t o)
{
	struct xpc_dict_s *d = (void *)o;
	return d->subtype == 1 || d->subtype == 2 ? (d->req_flags >> 1) & 1 : false;
}
XPC_EXPORT void _xpc_dictionary_set_reply_msg_id(xpc_object_t o, uint64_t id)
{
	struct xpc_dict_s *d = (void *)o;
	if (d->subtype != 1 && d->subtype != 2) xpc_assert_fail("xmrq");
	if (!(d->req_flags & 1)) xpc_assert_fail("xmrq->_transport == XMSG_TRANSPORT_REMOTE");
	d->remote_reply_id = id;
}
XPC_EXPORT void _xpc_dictionary_set_remote_connection(xpc_object_t o, xpc_connection_t conn)
{
	struct xpc_dict_s *d = (void *)o;
	if (d->subtype != 1) xpc_assert_fail("self->_subtype == XPC_DICTIONARY_SUBTYPE_RECEIVED");
	if (!(d->req_flags & 1)) xpc_assert_fail("_xpc_message_request_get_transport(xmrq) == XMSG_TRANSPORT_REMOTE");
	if (!d->remote_reply_id) xpc_assert_fail("_xpc_message_request_expects_reply(xmrq)");
	if (d->conn) xpc_assert_fail("!xrm->_conn");
	d->conn = xpc_retain(conn);
}
XPC_EXPORT uint64_t _xpc_dictionary_get_reply_msg_id(xpc_object_t o)
{
	struct xpc_dict_s *d = (void *)o;
	return (d->subtype == 1 || d->subtype == 2) && (d->req_flags & 1) ? d->remote_reply_id : 0;
}
XPC_EXPORT uint64_t _xpc_dictionary_extract_reply_msg_id(xpc_object_t o)
{
	uint64_t id = _xpc_dictionary_get_reply_msg_id(o);
	if (id) _xpc_dictionary_set_reply_msg_id(o, 0);
	return id;
}

// libxpc: __xpc_pipe_handle_mig: the reply of a MIG routine is sent, what the routine could not do is given back
XPC_EXPORT int _xpc_pipe_handle_mig(mach_msg_header_t *in, mach_msg_header_t *out, int (*demux)(mach_msg_header_t *, mach_msg_header_t *))
{
	int r = 0;
	if (!demux(in, out)) {
		r = EINVAL;
	} else {
		if (!(out->msgh_bits & MACH_MSGH_BITS_COMPLEX)) {
			kern_return_t rc = ((kern_return_t *)out)[8];	// mig_reply_error_t.RetCode
			if (rc == (kern_return_t)0xfffffecf) out->msgh_remote_port = MACH_PORT_NULL;	// MIG_NO_REPLY
			else if (rc != KERN_SUCCESS && (in->msgh_bits & MACH_MSGH_BITS_COMPLEX)) { in->msgh_remote_port = MACH_PORT_NULL; mach_msg_destroy(in); }
		}
		if (!out->msgh_remote_port) return 0;
		kern_return_t kr = mach_msg(out, MACH_SEND_MSG, out->msgh_size, 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
		if (kr == KERN_SUCCESS) return 0;
		if (kr != MACH_SEND_INVALID_DEST) r = 5;
	}
	mach_msg_destroy(out);
	return r;
}
