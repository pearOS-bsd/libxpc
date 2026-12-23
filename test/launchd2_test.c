// SPDX-License-Identifier: BSD-2-Clause
// More questions to launchd that were stubs (activate_socket, user context, services, extension properties of a pid, bootout, removal): Apple's and ours print
// the same.  Names that do not exist, calls that cannot change anything.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int launch_activate_socket(const char *, int **, size_t *);
extern int launch_get_user_context(uid_t, bool, mach_port_t *, mach_port_t *, mach_port_t *);
extern xpc_object_t launch_job_query_get_additional_job_properties(int *);
extern xpc_object_t launch_service_instance_copy_uuids(const char *, int *);
extern xpc_object_t launch_copy_properties_for_pid_4assertiond(int);
extern xpc_object_t launch_copy_extension_properties_for_pid(int);
extern xpc_object_t launch_copy_endpoints_properties_for_pid(int);
extern char *launch_version_for_user_service_4coresim(const char *);
extern int launch_bootout_user_service_4coresim(const char *);
extern int launch_bootout_user_service_4coresim_with_flags(const char *, uint64_t);
extern void launch_remove_external_service(const char *, const char *, dispatch_queue_t, void (^)(int));
extern void launch_cryptex_terminate(const char *, dispatch_queue_t, void (^)(int));
extern int launch_urgent_log_submission_completed(int, int);
extern int launch_load_jetsam_properties_path(const char *);
extern int launch_load_mounted_jetsam_properties(const char *);
extern int launch_service_instance_create(const char *, const unsigned char *);
extern xpc_object_t launch_copy_busy_extension_instances(const char **, size_t);
extern int launch_get_system_service_enabled(const char *, bool *, bool *);
extern char *xpc_copy_clean_description(xpc_object_t);
extern bool xpc_connection_is_extension(xpc_connection_t);
extern xpc_object_t launch_copy_extension_properties(xpc_connection_t);

static const char *tn(xpc_object_t o) { return o ? xpc_type_get_name(xpc_get_type(o)) : "NULL"; }
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	int *fds = NULL; size_t cnt = 99;
	printf("activate_socket: %d cnt %zu fds %p\n", launch_activate_socket("org.pearos.no.such.socket", &fds, &cnt), cnt, (void *)fds);
	mach_port_t b = 0, e = 0, a = 0;
	printf("get_user_context: %d\n", launch_get_user_context(getuid(), false, &b, &e, &a));
	int err = 77; xpc_object_t r = launch_job_query_get_additional_job_properties(&err);
	printf("additional job properties: %s err %d\n", tn(r), err);
	err = 77; r = launch_service_instance_copy_uuids("org.pearos.no.such.service", &err); printf("instance_copy_uuids: %s err %d\n", tn(r), err);
	r = launch_copy_properties_for_pid_4assertiond(getpid()); printf("properties for pid: %s\n", tn(r));
	r = launch_copy_extension_properties_for_pid(getpid()); printf("extension properties for pid: %s\n", tn(r));
	r = launch_copy_endpoints_properties_for_pid(getpid()); printf("endpoints properties for pid: %s\n", tn(r));
	r = launch_copy_properties_for_pid_4assertiond(1); printf("properties for pid 1: %s\n", tn(r));
	char *v = launch_version_for_user_service_4coresim("org.pearos.no.such.service"); printf("version for user service: %s\n", v ? v : "NULL");
	printf("bootout: %d, with wait flag %d\n", launch_bootout_user_service_4coresim("org.pearos.no.such.service"), launch_bootout_user_service_4coresim_with_flags("org.pearos.no.such.service", 1));
	dispatch_semaphore_t s = dispatch_semaphore_create(0);
	launch_remove_external_service("org.pearos.no.such.service", NULL, dispatch_get_global_queue(0, 0), ^(int er) { printf("remove_external_service handler: %d\n", er); dispatch_semaphore_signal(s); });
	printf("remove waited: %s\n", dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)) ? "timeout" : "answered");
	launch_cryptex_terminate("org.pearos.no.such.cryptex", dispatch_get_global_queue(0, 0), ^(int er) { printf("cryptex_terminate handler: %d\n", er); dispatch_semaphore_signal(s); });
	printf("cryptex waited: %s\n", dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)) ? "timeout" : "answered");
	printf("urgent log: %d\n", launch_urgent_log_submission_completed(getpid(), 0));
	printf("jetsam path %d, mounted %d\n", launch_load_jetsam_properties_path("/nonexistent"), launch_load_mounted_jetsam_properties("/nonexistent"));
	unsigned char u[16] = { 1 };
	printf("service_instance_create %d\n", launch_service_instance_create("org.pearos.no.such.service", u));
	const char *names[] = { "org.pearos.no.such.service" };
	r = launch_copy_busy_extension_instances(names, 1); printf("busy instances: %s\n", tn(r));
	xpc_connection_t c = xpc_connection_create_mach_service("com.apple.cfprefsd.daemon", dispatch_get_global_queue(0, 0), 0);
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) {});
	xpc_connection_resume(c);
	xpc_object_t ping = xpc_dictionary_create(NULL, NULL, 0);
	xpc_connection_send_message_with_reply_sync(c, ping);
	printf("is_extension %d, extension properties %s\n", xpc_connection_is_extension(c), tn(launch_copy_extension_properties(c)));
	return 0;
}
