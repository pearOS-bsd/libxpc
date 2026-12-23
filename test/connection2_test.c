// SPDX-License-Identifier: BSD-2-Clause
// Connection names that were stubs: Apple's and ours print the same.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern mach_port_t _xpc_connection_get_recvp_4test(xpc_connection_t);
extern xpc_connection_t _xpc_connection_get_parent_4test(xpc_connection_t);
extern uint64_t xpc_connection_get_filter_policy_id_4test(xpc_connection_t);
extern void xpc_connection_set_qos_class_floor(xpc_connection_t, qos_class_t, int);
extern void xpc_connection_set_qos_class_fallback(xpc_connection_t, qos_class_t);
extern void xpc_connection_enable_termination_imminent_event(xpc_connection_t);
extern void xpc_connection_enable_sim2host_4sim(xpc_connection_t);
extern void xpc_connection_set_distorter(xpc_connection_t, void *);
extern bool xpc_connection_get_peer_instance(xpc_connection_t, unsigned char *);
extern bool xpc_get_instance(unsigned char *);
extern xpc_object_t xpc_endpoint_create_bs_from_port(mach_port_t);
extern xpc_object_t xpc_endpoint_create_mach_port_4sim(mach_port_t);
extern mach_port_t xpc_endpoint_copy_listener_port_4sim(xpc_object_t);

static void child(const char *what, void (^f)(void))
{
	fflush(stdout);
	pid_t p = fork();
	if (p == 0) { freopen("/dev/null", "w", stderr); f(); fflush(stdout); _exit(0); }
	int st = 0;
	waitpid(p, &st, 0);
	if (WIFSIGNALED(st)) printf("%s: signal %d\n", what, WTERMSIG(st));
	else printf("%s: exit %d\n", what, WEXITSTATUS(st));
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	dispatch_queue_t q = dispatch_queue_create("c2.q", NULL);
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	xpc_connection_t listener = xpc_connection_create(NULL, q);
	xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
			printf("peer: recv port valid %d, parent is the listener %d, filter policy id %llu\n", _xpc_connection_get_recvp_4test(peer) != 0, _xpc_connection_get_parent_4test(peer) == listener,
			    (unsigned long long)xpc_connection_get_filter_policy_id_4test(peer));
			unsigned char u[16] = { 0 };
			printf("peer instance of a process that is no service: %d\n", xpc_connection_get_peer_instance(peer, u));
			dispatch_semaphore_signal(done);
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(listener);
	xpc_connection_t c = xpc_connection_create_from_endpoint(xpc_endpoint_create(listener));
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) {});
	xpc_connection_enable_termination_imminent_event(c);
	xpc_connection_set_qos_class_floor(c, QOS_CLASS_USER_INITIATED, 0);
	xpc_connection_set_qos_class_fallback(c, QOS_CLASS_UTILITY);
	xpc_connection_t c3 = xpc_connection_create_from_endpoint(xpc_endpoint_create(listener));
	xpc_connection_enable_sim2host_4sim(c3);
	xpc_connection_set_distorter(c, ^{ });
	xpc_connection_resume(c);
	xpc_connection_send_message(c, xpc_dictionary_create(NULL, NULL, 0));
	printf("waited: %s\n", dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)) ? "timeout" : "answered");
	child("enable_termination_imminent on a live connection", ^{ xpc_connection_enable_termination_imminent_event(c); });
	xpc_connection_set_event_handler(c3, ^(xpc_object_t e) {}); xpc_connection_resume(c3);
	child("enable_sim2host on a live connection", ^{ xpc_connection_enable_sim2host_4sim(c3); });
	child("qos floor on a string", ^{ xpc_connection_set_qos_class_floor((xpc_connection_t)xpc_string_create("x"), QOS_CLASS_UTILITY, 0); });
	child("peer instance on a client", ^{ unsigned char u[16]; xpc_connection_get_peer_instance(c, u); });
	child("filter policy id of a client", ^{ xpc_connection_get_filter_policy_id_4test(c); });
	unsigned char u[16] = { 0 };
	printf("instance of this process: %d\n", xpc_get_instance(u));
	mach_port_t rp; mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &rp);
	mach_port_insert_right(mach_task_self(), rp, rp, MACH_MSG_TYPE_MAKE_SEND);
	xpc_object_t ep = xpc_endpoint_create_bs_from_port(rp);
	printf("endpoint type %s\n", xpc_type_get_name(xpc_get_type(ep)));
	mach_port_t lp = xpc_endpoint_copy_listener_port_4sim(ep);
	printf("listener port is the port %d\n", lp == rp);
	mach_port_urefs_t urefs = 0; mach_port_get_refs(mach_task_self(), rp, MACH_PORT_RIGHT_SEND, &urefs);
	printf("send urefs %u\n", urefs);
	child("endpoint from an invalid port", ^{ xpc_endpoint_create_bs_from_port(MACH_PORT_NULL); });
	child("4sim endpoint from an invalid port", ^{ xpc_endpoint_create_mach_port_4sim(MACH_PORT_DEAD); });
	xpc_object_t ep2 = xpc_endpoint_create_mach_port_4sim(rp);
	printf("4sim endpoint type %s\n", xpc_type_get_name(xpc_get_type(ep2)));
	return 0;
}
