// SPDX-License-Identifier: BSD-2-Clause
// xpc_equal and xpc_hash of the objects that hold a port or a pointer: two endpoints of one listener are equal and hash alike (BoardServices keys its
// connections by them).  Apple's and ours print the same (test/run-mac.sh).
#include <stdio.h>
#include <unistd.h>
#include <mach/mach.h>
#include <dispatch/dispatch.h>
#include <xpc/xpc.h>
#include <xpc/session.h>
extern const struct _xpc_type_s _xpc_type_rich_error;

extern int xpc_endpoint_compare(xpc_object_t a, xpc_object_t b);
extern xpc_object_t xpc_mach_send_create(mach_port_t p);
extern xpc_object_t xpc_pointer_create(const void *p);

static void show(const char *what, xpc_object_t a, xpc_object_t b)
{
	printf("%s: equal %d, hash equal %d, self equal %d\n", what, xpc_equal(a, b), xpc_hash(a) == xpc_hash(b), xpc_equal(a, a));
}
static xpc_connection_t listener(void)
{
	xpc_connection_t l = xpc_connection_create(NULL, NULL);
	xpc_connection_set_event_handler(l, ^(xpc_object_t e) { (void)e; });
	xpc_connection_resume(l);
	return l;
}
int main(void)
{
	xpc_connection_t l = listener(), m = listener();
	xpc_object_t a = xpc_endpoint_create(l), b = xpc_endpoint_create(l), c = xpc_endpoint_create(m);
	show("endpoints of one listener", a, b);
	show("endpoints of two listeners", a, c);
	printf("compare: same %d, others %d\n", xpc_endpoint_compare(a, b), xpc_endpoint_compare(a, c) != 0);
	mach_port_t p = MACH_PORT_NULL;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p);
	mach_port_insert_right(mach_task_self(), p, p, MACH_MSG_TYPE_MAKE_SEND);
	show("mach_send of one port", xpc_mach_send_create(p), xpc_mach_send_create(p));
	int x, y;
	show("pointer, same", xpc_pointer_create(&x), xpc_pointer_create(&x));
	show("pointer, others", xpc_pointer_create(&x), xpc_pointer_create(&y));
	show("fd of one file", xpc_fd_create(0), xpc_fd_create(0));
	show("connections", (xpc_object_t)l, (xpc_object_t)m);
	// the type of a rich error is the type itself (XPCSession of Swift compares the two)
	xpc_rich_error_t err = NULL;
	xpc_session_t s = xpc_session_create_mach_service("org.pearos.nonexistent.equal", NULL, XPC_SESSION_CREATE_NONE, &err);
	printf("session of a missing service: %s, error %d, rich error type %d\n", s ? "made" : "none", err != NULL, err && xpc_get_type(err) == (xpc_type_t)&_xpc_type_rich_error);
	return 0;
}
