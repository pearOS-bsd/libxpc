// SPDX-License-Identifier: BSD-2-Clause
// xpc_receive_mach_msg, __xpc_payload_create_from_mach_msg (OS_xpc_payload), __xpc_dictionary_get_transaction, __xpc_dictionary_set_remote_connection,
// __xpc_dictionary_set_reply_msg_id: a message that is made by hand (header, "CPX@", version 5, a dictionary) in a dispatch_mach_msg, what each does with a good
// message and with damaged ones, what happens to the transaction of the caller, and what stops the process.  Apple's and ours print the same.
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <objc/objc.h>
#include <objc/runtime.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xpc/xpc.h>

typedef struct dispatch_mach_msg_s *dispatch_mach_msg_t;
extern dispatch_mach_msg_t dispatch_mach_msg_create(mach_msg_header_t *, size_t, unsigned, mach_msg_header_t **);
extern mach_msg_header_t *dispatch_mach_msg_get_msg(dispatch_mach_msg_t, size_t *);
extern int xpc_receive_mach_msg(dispatch_mach_msg_t, _Bool, void *, xpc_connection_t, xpc_object_t *);
extern void *_xpc_payload_create_from_mach_msg(dispatch_mach_msg_t, int);
extern unsigned char _xpc_dictionary_get_transaction(xpc_object_t);
extern void _xpc_dictionary_set_remote_connection(xpc_object_t, xpc_connection_t);
extern void _xpc_dictionary_set_reply_msg_id(xpc_object_t, uint64_t);
extern void xpc_transaction_begin(void);
extern void xpc_transaction_end(void);
extern void xpc_transaction_exit_clean(void);
extern void os_release(void *);

static unsigned char body[256];
static size_t body_len;

// "CPX@", the version, a dictionary { "k" => "v" } or a bare value
static void make_body(int kind)
{
	uint32_t w[16]; int n = 0;
	w[n++] = 0x40585043; w[n++] = 5;
	if (kind == 0) { w[n++] = 0xf000; w[n++] = 20; w[n++] = 1; w[n++] = 'k'; w[n++] = 0x9000; w[n++] = 2; w[n++] = 'v'; }
	else if (kind == 1) { w[n++] = 0x9000; w[n++] = 2; w[n++] = 'v'; }	// a string: no dictionary at the top
	else if (kind == 2) { w[n++] = 0xf000; w[n++] = 20; w[n++] = 1; w[n++] = 'k'; w[n++] = 0x9000; w[n++] = 200; w[n++] = 'v'; }	// the string is longer than the bytes
	else if (kind == 3) { w[n++] = 0xf000; w[n++] = 4; w[n++] = 0; }	// an empty dictionary
	else if (kind == 4) { w[0] = 0x42133742; w[n++] = 0xf000; w[n++] = 4; w[n++] = 0; }	// the magic of a serialization
	memcpy(body, w, n * 4);
	body_len = n * 4;
}

// a message (bits 0: simple) with the body inline, and an audit trailer after it; the dispatch message owns a copy
static dispatch_mach_msg_t make_msg(mach_msg_id_t id, mach_msg_bits_t bits, int kind, mach_msg_header_t **hp)
{
	make_body(kind);
	size_t size = sizeof(mach_msg_header_t) + body_len;
	mach_msg_header_t *h = NULL;
	dispatch_mach_msg_t m = dispatch_mach_msg_create(NULL, size + 0x34, 0, &h);
	memset(h, 0, size + 0x34);
	h->msgh_bits = bits;
	h->msgh_size = (mach_msg_size_t)size;
	h->msgh_id = id;
	memcpy(h + 1, body, body_len);
	mach_msg_audit_trailer_t *t = (void *)((char *)h + size);
	t->msgh_trailer_type = 0; t->msgh_trailer_size = 0x34;
	t->msgh_audit.val[5] = 4242;	// a pid in the audit token
	if (hp) *hp = h;
	return m;
}

static void show_dict(const char *label, xpc_object_t d)
{
	if (!d) { printf("%s: none\n", label); return; }
	printf("%s: %s count %zu k=%s\n", label, xpc_type_get_name(xpc_get_type(d)), (size_t)xpc_dictionary_get_count(d), xpc_dictionary_get_string(d, "k") ? xpc_dictionary_get_string(d, "k") : "-");
}

static void receive_case(const char *label, mach_msg_id_t id, int kind, int txn)
{
	xpc_object_t out = (xpc_object_t)0x77;
	dispatch_mach_msg_t m = make_msg(id, 0, kind, NULL);
	if (txn) xpc_transaction_begin();	// the caller begins it; the message owns it when it is made, the call ends it when it is not
	int r = xpc_receive_mach_msg(m, txn, NULL, NULL, &out);
	printf("%s: result %d out %s\n", label, r, out == (xpc_object_t)0x77 ? "untouched" : out ? "set" : "NULL");
	if (r == 0) {
		show_dict("  message", out);
		printf("  transaction %d\n", _xpc_dictionary_get_transaction(out) & 0xff);
		xpc_release(out);
	}
	dispatch_release((dispatch_object_t)m);
}

// the child: the transaction of the caller (begun before the call) after the call, and after the release of the message
static void transaction_case(int c)
{
	xpc_object_t out = NULL;
	xpc_transaction_begin();
	dispatch_mach_msg_t m = make_msg(c == 2 ? 0x77 : 0x10000000, 0, 0, NULL);
	int r = xpc_receive_mach_msg(m, c != 3, NULL, NULL, &out);
	if (c == 1 && r == 0) xpc_release(out);	// released: the transaction of the message ends
	// c 0: not released; c 2: a message that is no message of XPC; c 3: success without a transaction of the message
	if (c == 3 && r == 0) xpc_release(out);
	xpc_transaction_exit_clean();	// exits at once when no transaction is left
	_exit(77);
}

static void payload_case(const char *label, int variant)
{
	make_body(0);
	size_t size = sizeof(mach_msg_header_t) + sizeof(mach_msg_body_t);
	mach_msg_header_t *h = NULL;
	size_t total = size + 16 + 3 * 12 + body_len + 0x34;
	dispatch_mach_msg_t m = dispatch_mach_msg_create(NULL, total, 0, &h);
	memset(h, 0, total);
	h->msgh_bits = 0x80000000;
	mach_msg_body_t *b = (void *)(h + 1);
	char *d = (char *)(b + 1);
	size_t used = size;
	if (variant == 0) {	// the bytes are out of line
		vm_address_t region = 0;
		vm_allocate(mach_task_self(), &region, vm_page_size, VM_FLAGS_ANYWHERE);
		memcpy((void *)region, body, body_len);
		mach_msg_ool_descriptor_t od = { .address = (void *)region, .deallocate = TRUE, .copy = MACH_MSG_VIRTUAL_COPY, .type = MACH_MSG_OOL_DESCRIPTOR, .size = (mach_msg_size_t)vm_page_size };
		memcpy(d, &od, sizeof od); used += sizeof od; b->msgh_descriptor_count = 1;
	} else if (variant == 1) {	// two ports, the bytes inline after them
		mach_msg_port_descriptor_t pd[2];
		memset(pd, 0, sizeof pd);
		pd[0].name = 0x103; pd[0].disposition = 19; pd[0].type = MACH_MSG_PORT_DESCRIPTOR;
		pd[1].name = 0x203; pd[1].disposition = 19; pd[1].type = MACH_MSG_PORT_DESCRIPTOR;
		memcpy(d, pd, sizeof pd); used += sizeof pd; b->msgh_descriptor_count = 2;
		memcpy((char *)h + used, body, body_len); used += body_len;
	} else if (variant == 2) {	// a descriptor of another type after the first
		mach_msg_port_descriptor_t pd[2];
		memset(pd, 0, sizeof pd);
		pd[0].name = 0x103; pd[0].disposition = 19; pd[0].type = MACH_MSG_PORT_DESCRIPTOR;
		pd[1].name = 0x203; pd[1].disposition = 19; pd[1].type = MACH_MSG_OOL_VOLATILE_DESCRIPTOR;
		memcpy(d, pd, sizeof pd); used += sizeof pd; b->msgh_descriptor_count = 2;
		memcpy((char *)h + used, body, body_len); used += body_len;
	} else if (variant == 3) {	// no descriptor at all
		b->msgh_descriptor_count = 0;
		memcpy((char *)h + used, body, body_len); used += body_len;
	}
	h->msgh_size = (mach_msg_size_t)used;
	void *p = _xpc_payload_create_from_mach_msg(m, 1);
	printf("%s: %s", label, p ? class_getName(object_getClass((id)p)) : "NULL");
	if (p) {
		unsigned char *q = p;
		void *ptr = *(void **)(q + 0x10); size_t len = *(size_t *)(q + 0x18);
		printf(" bytes at %s%zd length %zu transport %d ports %zu ports at %zd", variant == 0 ? "ool+" : "msg+", variant == 0 ? (ptrdiff_t)0 : (char *)ptr - (char *)h, len, q[0x20], *(size_t *)(q + 0x38),
		    *(void **)(q + 0x30) ? (char *)*(void **)(q + 0x30) - (char *)h : (ptrdiff_t)-1);
		os_release(p);
	}
	printf("\n");
	// the ports of the message were never ours: the message is dropped with the descriptors cleared
	h->msgh_bits = 0;
	dispatch_release((dispatch_object_t)m);
}

static void crash_case(int n)
{
	xpc_object_t out = NULL;
	xpc_object_t plain = xpc_dictionary_create(NULL, NULL, 0);
	dispatch_mach_msg_t m = make_msg(0x10000000, 0, 0, NULL);
	xpc_receive_mach_msg(m, 0, NULL, NULL, &out);
	switch (n) {
	case 0: _xpc_dictionary_set_reply_msg_id(plain, 5); break;	// a dictionary that was not received: no request
	case 1: _xpc_dictionary_set_reply_msg_id(out, 5); break;	// a request of a mach message: not a remote one
	case 2: _xpc_dictionary_set_remote_connection(plain, NULL); break;	// not a received message
	case 3: _xpc_dictionary_set_remote_connection(out, NULL); break;	// not a remote one
	case 4: printf("plain: %d\n", _xpc_dictionary_get_transaction(plain) & 0xff); break;	// 0, no stop
	}
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	receive_case("good", 0x10000000, 0, 0);
	receive_case("good with a transaction", 0x10000000, 0, 1);
	receive_case("empty dictionary", 0x10000000, 3, 0);
	receive_case("reply id", 0x20000000, 0, 0);
	receive_case("notification id", 0x30000000, 0, 0);
	receive_case("routine id", 0x40000000, 0, 1);
	receive_case("unknown id", 0x77, 0, 0);
	receive_case("string at the top", 0x10000000, 1, 0);
	receive_case("magic of a serialization", 0x10000000, 4, 0);
	for (int c = 0; c < 4; c++) {
		pid_t pid = fork();
		if (pid == 0) { transaction_case(c); }
		int status = 0;
		waitpid(pid, &status, 0);
		printf("transaction case %d: exit %d\n", c, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
	}
	payload_case("payload out of line", 0);
	payload_case("payload with two ports", 1);
	payload_case("payload with a bad descriptor", 2);
	payload_case("payload without a descriptor", 3);
	for (int i = 0; i <= 4; i++) {
		pid_t pid = fork();
		if (pid == 0) { freopen("/dev/null", "w", stderr); crash_case(i); fflush(stdout); _exit(0); }
		int status = 0;
		waitpid(pid, &status, 0);
		printf("crash case %d: %s %d\n", i, WIFSIGNALED(status) ? "signal" : "exit", WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
	}
	return 0;
}
