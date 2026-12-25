// SPDX-License-Identifier: BSD-2-Clause
// libxpc of pearOS: written from the public headers and from the observed behaviour of Apple's library (docs/WIRE.md).
// The public <xpc/*.h> headers are not used here: inside the library an object is a plain C structure.
#ifndef PEAR_XPC_INTERNAL_H
#define PEAR_XPC_INTERNAL_H
#include <Block.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <mach/message.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#define XPC_EXPORT __attribute__((visibility("default")))

// dispatch_mach (libdispatch's <dispatch/mach_private.h>, which the SDK does not ship): the channel that Apple's libxpc receives with
typedef struct dispatch_mach_s *dispatch_mach_t;
typedef struct dispatch_mach_msg_s *dispatch_mach_msg_t;
typedef unsigned long dispatch_mach_reason_t;
enum { DISPATCH_MACH_CONNECTED = 1, DISPATCH_MACH_MESSAGE_RECEIVED, DISPATCH_MACH_MESSAGE_SENT, DISPATCH_MACH_MESSAGE_SEND_FAILED, DISPATCH_MACH_MESSAGE_NOT_SENT,
	DISPATCH_MACH_BARRIER_COMPLETED, DISPATCH_MACH_DISCONNECTED, DISPATCH_MACH_CANCELED };
typedef void (*dispatch_mach_handler_function_t)(void *context, dispatch_mach_reason_t reason, dispatch_mach_msg_t message, mach_error_t error);
dispatch_mach_t dispatch_mach_create_f(const char *label, dispatch_queue_t queue, void *context, dispatch_mach_handler_function_t handler);
void dispatch_mach_connect(dispatch_mach_t dm, mach_port_t receive, mach_port_t send, dispatch_mach_msg_t checkin);
void dispatch_mach_cancel(dispatch_mach_t dm);
mach_msg_header_t *dispatch_mach_msg_get_msg(dispatch_mach_msg_t message, size_t *size_ptr);
void dispatch_mach_handoff_reply(dispatch_queue_t queue, mach_port_t port, dispatch_block_t block);
bool dispatch_mach_can_handoff_4libxpc(void);
int dispatch_set_qos_class_fallback(dispatch_object_t object, qos_class_t qos);
void dispatch_mach_handoff_reply_f(dispatch_queue_t queue, mach_port_t port, void *context, dispatch_function_t function);

typedef struct xpc_obj *xpc_object_t;
typedef const void *xpc_type_t;
typedef struct xpc_obj *xpc_connection_t;
typedef struct xpc_obj *xpc_endpoint_t;
typedef struct xpc_obj *xpc_pipe_t;

// The order is Apple's: the wire id of a type is (index << 12) (libxpc: __xpc_type_from_id).
#define XPC_CLASSES(X) \
	X(null, 0x1000) X(bool, 0x2000) X(int64, 0x3000) X(uint64, 0x4000) X(double, 0x5000) X(pointer, 0x6000) X(date, 0x7000) \
	X(data, 0x8000) X(string, 0x9000) X(uuid, 0xa000) X(fd, 0xb000) X(shmem, 0xc000) X(mach_send, 0xd000) X(array, 0xe000) \
	X(dictionary, 0xf000) X(error, 0x10000) X(connection, 0x11000) X(endpoint, 0x12000) X(serializer, 0x13000) X(pipe, 0x14000) \
	X(mach_recv, 0x15000) X(bundle, 0x16000) X(service, 0x17000) X(service_instance, 0x18000) X(activity, 0x19000) X(file_transfer, 0x1a000) \
	X(mach_send_once, 0) X(string_cache, 0) X(transaction, 0) X(event_publisher, 0) X(rich_error, 0) X(session, 0) X(listener, 0) X(peer_requirement, 0)

struct objc_class;
#define DECLCLS(n, id) extern struct objc_class OBJC_CLASS_$_OS_xpc_##n;
XPC_CLASSES(DECLCLS)
#undef DECLCLS
#define XT(n) ((xpc_type_t)&OBJC_CLASS_$_OS_xpc_##n)

// layout of an os_object (libdispatch): isa, internal and external reference counts
#define XPC_HEADER const void *isa; int ref_cnt; int xref_cnt
#define XPC_GLOBAL_REFCNT 0x7fffffff

struct xpc_obj { XPC_HEADER; };
struct xpc_rich_error_s { XPC_HEADER; bool can_retry; size_t len; char *s; };	// libxpc: _xpc_rich_error_create_no_copy
struct xpc_bool_s { XPC_HEADER; bool v; };
struct xpc_num_s { XPC_HEADER; union { int64_t i; uint64_t u; double d; } v; bool absolute; };	// absolute: a date that is seconds since 2001 (a double)	// int64, uint64, double, date, pointer
struct xpc_data_s { XPC_HEADER; void *p; size_t len; size_t set_len; bool is_set; };
struct xpc_string_s { XPC_HEADER; char *s; size_t len; bool borrowed; struct xpc_cache_s *cache; };	// borrowed: xpc_string_create_no_copy
struct xpc_uuid_s { XPC_HEADER; unsigned char u[16]; };
struct xpc_port_s { XPC_HEADER; mach_port_t port; };					// fd (a fileport), mach_send, mach_recv, endpoint
struct xpc_shmem_s { XPC_HEADER; mach_port_t port; uint64_t size; void *region; };
struct xpc_array_s { XPC_HEADER; xpc_object_t *v; size_t n, cap; };
struct xpc_entry { char *key; xpc_object_t val; xpc_object_t keyobj; bool wire; };	// wire: came in a message (value.c, dictionaries)
//	// keyobj: the string of a string cache that is the key (xpc_dictionary_set_value_with_key_string_cache), retained
struct xpc_dict_s {
	XPC_HEADER;
	struct xpc_entry *e; size_t n, cap;
	// context of a received message
	mach_port_t reply_port;		// send-once right of the sender, MACH_PORT_NULL when none or already used
	mach_msg_id_t reply_id;
	xpc_connection_t conn;		// retained
	audit_token_t token; bool has_token;
	// the request of a received message (libxpc: the received message at +0x58 of a dictionary)
	uint8_t subtype;		// 0 made here, 1 received, 2 a reply made from a received one (it holds the request)
	uint8_t req_flags;		// bit 0 the transport is remote, bit 1 a transaction is held, bit 2 the id was 0x40000000
	uint64_t remote_reply_id;	// remote transport: the id the answer has to carry (reply_port is the mach one)
	void *voucher;
};

struct xpc_cache_s;
void xpc_string_cache_forget(struct xpc_string_s *s);
void xpc_string_cache_dispose(xpc_object_t o);	// strcache.c: a cached string is going away
// object.m
void *xpc_alloc(xpc_type_t cls, size_t size);
void xpc_dispose_contents(xpc_object_t o);
extern struct xpc_bool_s _xpc_bool_true, _xpc_bool_false;

// values
xpc_object_t xpc_retain(xpc_object_t o);
void xpc_release(xpc_object_t o);
xpc_type_t xpc_get_type(xpc_object_t o);
const char *xpc_type_get_name(xpc_type_t t);
xpc_object_t xpc_null_create(void);
xpc_object_t xpc_bool_create(bool v);
xpc_object_t xpc_int64_create(int64_t v);
xpc_object_t xpc_uint64_create(uint64_t v);
xpc_object_t xpc_double_create(double v);
xpc_object_t xpc_date_create(int64_t v);
int64_t xpc_date_get_value(xpc_object_t o);
xpc_object_t xpc_data_create(const void *p, size_t n);
xpc_object_t xpc_string_create(const char *s);
xpc_object_t xpc_uuid_create(const unsigned char u[16]);
xpc_object_t xpc_array_create(const xpc_object_t *v, size_t n);
xpc_object_t xpc_dictionary_create(const char *const *keys, const xpc_object_t *values, size_t n);
void xpc_dictionary_set_value(xpc_object_t d, const char *key, xpc_object_t v);
xpc_object_t xpc_dictionary_get_value(xpc_object_t d, const char *key);
void xpc_dictionary_set_string(xpc_object_t d, const char *key, const char *v);
const char *pear_dictionary_get_string(xpc_object_t d, const char *key);
void xpc_dictionary_set_uint64(xpc_object_t d, const char *key, uint64_t v);
uint64_t pear_dictionary_get_uint64(xpc_object_t d, const char *key);
int64_t pear_dictionary_get_int64(xpc_object_t d, const char *key);
void xpc_array_append_value(xpc_object_t a, xpc_object_t v);
void xpc_service_dispose(xpc_object_t o);
void xpc_service_instance_dispose(xpc_object_t o);
bool pear_dictionary_apply(xpc_object_t o, bool (^f)(const char *, xpc_object_t));
bool pear_array_apply(xpc_object_t o, bool (^f)(size_t, xpc_object_t));
void xpc_dictionary_set_int64(xpc_object_t d, const char *key, int64_t v);
void xpc_dictionary_set_uuid(xpc_object_t d, const char *key, const unsigned char u[16]);
const unsigned char *pear_dictionary_get_uuid(xpc_object_t d, const char *key);
void xpc_dictionary_set_mach_send(xpc_object_t d, const char *key, mach_port_t p);
bool xpc_send_reply(xpc_object_t reply);		// true when reply carried the right of a received message
xpc_object_t xpc_copy(xpc_object_t o);
void dict_put_owned_keyobj(struct xpc_dict_s *d, xpc_object_t keystring, xpc_object_t v);	// takes the reference of the key string and of v
void dict_put_owned(struct xpc_dict_s *d, const char *key, xpc_object_t v);	// takes the reference
void array_put_owned(struct xpc_array_s *a, xpc_object_t v);
void dict_put_owned_wire(struct xpc_dict_s *d, const char *key, xpc_object_t v);	// the deserializer: after what is there, in the message's order

// errors (global dictionaries)
extern struct xpc_dict_s _xpc_error_connection_invalid, _xpc_error_connection_interrupted, _xpc_error_termination_imminent;
extern const char *const _xpc_error_key_description;
extern struct xpc_dict_s _xpc_error_peer_code_signing_requirement;

// serial.c
#define XPC_WIRE_MAGIC 0x40585043u	// "CPX@"
#define XPC_WIRE_VERSION 5u
#define XPC_MSGID 0x10000000
#define XPC_REPLY_MSGID 0x20000000
#define XPC_HANDSHAKE_MSGID 0x77303074	// 'w00t'
int xpc_send(mach_port_t dest, mach_msg_type_name_t dest_disp, mach_port_t reply, mach_msg_type_name_t reply_disp, mach_msg_id_t id, xpc_object_t msg, mach_msg_option_t opts, mach_msg_timeout_t timeout);
void xpc_check_sendable(xpc_object_t m);	// the process stops when m has a file transfer (what Apple's connection does at the send)
// receives one message; returns a mach_msg_return_t. *msg is NULL for messages without an XPC payload (the caller looks at *id).
struct xpc_received { mach_msg_id_t id; xpc_object_t msg; mach_port_t reply; audit_token_t token; mach_port_t ports[2]; int nports; };
kern_return_t xpc_recv(mach_port_t port, mach_msg_option_t opts, mach_msg_timeout_t timeout, struct xpc_received *out);
kern_return_t xpc_parse_message(mach_msg_header_t *h, bool owned, struct xpc_received *out);
kern_return_t xpc_unpack_payload(mach_msg_header_t *h, const uint8_t *body, size_t body_size, mach_msg_port_descriptor_t *ports, size_t nports, struct xpc_received *out);	// a message that is already received (dispatch_mach)

// connection.c
void xpc_connection_cancel(xpc_connection_t c);
// sessions (session.c) use the connection code: these are the members that Apple's libxpc has as _xpc_connection_*
bool xpc_connection_is_invalid(xpc_connection_t c);
bool xpc_connection_activate_checked(xpc_connection_t c);	// activate; a client that cannot reach its service is invalid on return
xpc_connection_t xpc_connection_extract(xpc_connection_t c, bool *is_peer);
const char *xpc_connection_pretty_name(xpc_connection_t c);
void xpc_connection_set_peer_requirement(xpc_connection_t c, xpc_object_t requirement);
bool xpc_connection_has_peer_requirement(xpc_connection_t c);
xpc_object_t xpc_entitlements_for_token(audit_token_t *token);	// self.c: NULL when the process has none
// session.c: peer requirements
bool xpc_peer_requirement_match_token(xpc_object_t requirement, audit_token_t *token, char **why);
void xpc_session_dispose(xpc_object_t o);
xpc_object_t xpc_rich_error_create(const char *description, bool can_retry);
void xpc_connection_dispose(xpc_connection_t c);
kern_return_t xpc_send_handshake(mach_port_t service, mach_port_t server, mach_port_t client);
mach_port_t xpc_new_receive_port(void);
void xpc_pipe_dispose(xpc_object_t p);
xpc_object_t xpc_endpoint_create(xpc_connection_t c);

void xpc_dictionary_request_dispose(struct xpc_dict_s *d);
void xpc_dictionary_mark_received(struct xpc_dict_s *d, mach_msg_id_t id);
void xpc_transaction_begin(void);
void xpc_transaction_end(void);	// receive.c: what a received dictionary gives back
int _xpc_pipe_handle_mig(mach_msg_header_t *in, mach_msg_header_t *out, int (*demux)(mach_msg_header_t *, mach_msg_header_t *));
mach_port_t _xpc_dictionary_extract_reply_port(xpc_object_t m);
// plist.c, self.c
xpc_object_t xpc_create_from_plist(const void *data, size_t len);
void xpc_connection_get_audit_token(xpc_connection_t c, audit_token_t *token);
void xpc_bundle_dispose(xpc_object_t o);
void xpc_activity_dispose(xpc_object_t o);	// activity.c

// bootstrap.c
int xpc_launchd_lookup(const char *name, mach_port_t *port, uint64_t flags, uid_t uid, const unsigned char *instance);
int xpc_launchd_checkin(const char *name, mach_port_t *port, uint64_t flags, bool event_channel);
// the services of the bundle of the process (launchd's pid domain, type 5): the look-up of a client of xpc_connection_create(name), the check-in of an XPC service
int xpc_launchd_lookup_service(const char *name, mach_port_t *port, uint64_t flags);
int xpc_launchd_checkin_service(const char *name, mach_port_t *port);
int xpc_launchd_lookup_channel(const char *name, mach_port_t *port, uint64_t token);
int xpc_launchd_routine_async(int number, xpc_object_t d, mach_port_t reply_port);
void xpc_event_publisher_dispose(xpc_object_t o);
xpc_connection_t xpc_connection_create_internal_listener(const char *name, dispatch_queue_t target);
void xpc_uncork_domain(void);
bool xpc_services_unavailable(void);
uint64_t xpc_init_flags(void);

int xpc_launchd_routine(int number, xpc_object_t d, xpc_object_t *reply);	// a routine of launchd on the bootstrap port: 0 or its error
char *xpc_strerror(int e);
// a receive right for a reply: launchd and other hardened receivers kill a sender whose reply port lacks reply-port semantics
// (EXC_GUARD, kGUARD_EXC_REQUIRE_REPLY_PORT_SEMANTICS): Apple's library makes it with mach_port_construct(MPO_REPLY_PORT)
mach_port_t xpc_new_reply_port(void);
// transaction.c
void xpc_transaction_object_dispose(xpc_object_t o);
// an API misuse of the caller: Apple's libxpc stops the process with a message
void xpc_api_misuse(const char *what) __attribute__((noreturn));

// a file transfer (libxpc: _xpc_file_transfer_*; the offsets are Apple's: id at 0x18, state at 0x58)
struct xpc_file_transfer_s {
	XPC_HEADER; uint8_t flags; uint64_t id; xpc_object_t props;
	void *start_writing, *cancel_writing;	// blocks of the transport (xpc_file_transfer_set_transport_writing_callbacks)
	void *send_cb, *write_cb;		// completion blocks of the sender and of the receiver
	xpc_object_t txn; dispatch_io_t io; int state;
};
enum { XPC_FT_INIT = 0, XPC_FT_IN_PROGRESS = 1, XPC_FT_DONE = 2 };
void xpc_file_transfer_serialize(xpc_object_t ft, void *out);	// serial.c calls these two, with its own writer and reader
void xpc_file_transfer_dispose(xpc_object_t ft);
struct xpc_file_transfer_s *xpc_file_transfer_new(void);	// libxpc: __xpc_file_transfer_create: takes the next id
char *xpc_file_transfer_describe(xpc_object_t ft, bool debug);

// names.c: what Apple's library does on a call that is wrong: it stops the process
void xpc_assert_fail(const char *what) __attribute__((noreturn));		// "assertion failure: ...": SIGABRT
void xpc_wrong_type(xpc_object_t o, xpc_type_t required) __attribute__((noreturn));	// "Given object not of required type": SIGILL

// serial.c: the table of the types (libxpc: __xpc_vtables, one entry of 160 bytes per wire id >> 12)
struct xpc_vtable {
	uint64_t id; const char *name;
	void *copy, *equal, *hash, *short_desc, *desc, *debug_desc, *debug, *serialize, *deserialize, *wire_length, *dispose;
	uint64_t size, reserved[6];
};
extern struct xpc_vtable _xpc_vtables[30];

// description.c
char *xpc_copy_description(xpc_object_t o);
// PEAR_XPC_TRACE=2 says what the library does with launchd and pipes
#define XPC_LOG(...) do { static int lv = -1; if (lv < 0) { const char *e = getenv("PEAR_XPC_TRACE"); lv = e ? atoi(e) : 0; } if (lv > 1) fprintf(stderr, "libxpc: " __VA_ARGS__); } while (0)
#endif
