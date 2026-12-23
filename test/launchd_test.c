// SPDX-License-Identifier: BSD-2-Clause
// Questions to launchd (launch_*, vproc*, _xpc_*_routine) that were stubs: run against the launchd of the machine, Apple's and ours print the same.
// Only calls that change nothing.
#include <xpc/xpc.h>
#include <launch.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern xpc_object_t _launch_msg2(xpc_object_t, int, uid_t);
extern int launch_get_service_enabled(const char *, bool *, bool *);
extern int launch_get_system_service_enabled(const char *, bool *, bool *);
extern bool launch_service_stats_is_enabled(const char *);
extern bool launch_service_stats_is_enabled_4ppse(void);
extern void *_vproc_send_signal_by_label(const char *, int);
extern int _spawn_via_launchd(const char *, void *, int);
extern void *_vproc_get_last_exit_status(int *);
extern int _vproc_grab_subset(void);
extern void *_vproc_kickstart_by_label(void);
extern int _vproc_pid_is_managed(void);
extern int _vproc_standby_count(void);
extern int _vproc_transaction_count(void);
extern int _vproc_transaction_count_for_pid(void);
extern void _vproc_transaction_begin(void);
extern void _vproc_transaction_end(void);
extern void *_vprocmgr_init(void);
extern void *_vprocmgr_log_forward(void);
extern void *_vprocmgr_move_subset_to_user(void);
extern void *vprocmgr_lookup_vproc(const char *);
extern int _vprocmgr_getsocket(void);
extern int mpm_wait(void);
extern int mpm_uncork_fork(void);
extern int launch_wait(void);
extern int launchd_getfd(void);
extern void *launchd_fdopen(void);
extern int launchd_msg_send(void);
extern int _xpc_domain_routine(int, xpc_object_t, xpc_object_t *);
extern int _xpc_service_routine(int, xpc_object_t, xpc_object_t *);
extern int _launch_job_routine(int, xpc_object_t, xpc_object_t *);
extern char *xpc_copy_clean_description(xpc_object_t);
extern xpc_object_t xpc_copy_domain(void);

static const char *tn(xpc_object_t o) { return o ? xpc_type_get_name(xpc_get_type(o)) : "NULL"; }
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	xpc_object_t r = (xpc_object_t)launch_msg((launch_data_t)xpc_string_create("GetUserEnvironment"));
	printf("launch_msg GetUserEnvironment: %s\n", tn(r));
	r = (xpc_object_t)launch_msg((launch_data_t)xpc_string_create("NoSuchRequest"));
	printf("launch_msg NoSuchRequest: %s %s\n", tn(r), xpc_get_type(r) == XPC_TYPE_UINT64 ? "(errno)" : "");
	if (xpc_get_type(r) == XPC_TYPE_UINT64) printf("  value %llu\n", (unsigned long long)xpc_uint64_get_value(r));
	for (int dom = 0; dom < 4; dom++) {
		r = _launch_msg2(xpc_string_create("GetJobs"), dom, (uid_t)-1);
		printf("_launch_msg2 domain %d: %s", dom, tn(r));
		if (xpc_get_type(r) == XPC_TYPE_UINT64) printf(" %llu", (unsigned long long)xpc_uint64_get_value(r));
		printf("\n");
	}
	bool loaded = true, enabled = true;
	int e = launch_get_service_enabled("org.pearos.no.such.service", &loaded, &enabled);
	printf("get_service_enabled: %d loaded %d enabled %d\n", e, loaded, enabled);
	e = launch_get_system_service_enabled("org.pearos.no.such.service", &loaded, &enabled);
	printf("get_system_service_enabled: %d loaded %d enabled %d\n", e, loaded, enabled);
	printf("stats enabled %d, 4ppse %d\n", launch_service_stats_is_enabled("org.pearos.nomonitor"), launch_service_stats_is_enabled_4ppse());
	printf("signal by label: %s\n", _vproc_send_signal_by_label("org.pearos.no.such.service", 0) ? "failed" : "ok");
	errno = 0; printf("spawn_via_launchd: %d errno %d\n", _spawn_via_launchd("org.pearos.no.such.service", NULL, 0), errno);
	int st = 99; printf("last exit status: %s %d\n", _vproc_get_last_exit_status(&st) ? "failed" : "ok", st);
	printf("grab_subset %d, kickstart %s, pid_is_managed %d, standby %d, tcount %d tcount_pid %d\n", _vproc_grab_subset(), _vproc_kickstart_by_label() ? "failed" : "ok", _vproc_pid_is_managed(), _vproc_standby_count(), _vproc_transaction_count(), _vproc_transaction_count_for_pid());
	_vproc_transaction_begin(); _vproc_transaction_end();
	printf("getsocket %d init %s log_forward %s move_subset %s lookup %p\n", _vprocmgr_getsocket(), _vprocmgr_init() ? "failed" : "ok", _vprocmgr_log_forward() ? "failed" : "ok", _vprocmgr_move_subset_to_user() ? "failed" : "ok", vprocmgr_lookup_vproc("x"));
	errno = 0; printf("mpm %d %d launch_wait %d errno %d, getfd %d fdopen %p msg_send %d\n", mpm_wait(), mpm_uncork_fork(), launch_wait(), errno, launchd_getfd(), launchd_fdopen(), launchd_msg_send());
	// the routine functions: a routine number that does not exist
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 7); xpc_dictionary_set_uint64(d, "handle", 0);
	e = _xpc_domain_routine(0x3ff, d, &reply); printf("domain routine 0x3ff: %d reply %s\n", e, tn(reply));
	reply = NULL; e = _xpc_service_routine(0x2ff, d, &reply); printf("service routine 0x2ff: %d reply %s\n", e, tn(reply));
	reply = NULL; e = _launch_job_routine(0xaff, d, &reply); printf("job routine 0xaff: %d reply %s\n", e, tn(reply));
	return 0;
}
