// SPDX-License-Identifier: BSD-2-Clause
// The questions to launchd that Apple's libxpc asks with launch_*, vproc*, _xpc_*_routine: each builds a dictionary and sends it as a routine of launchd's
// bootstrap port (docs/WIRE.md).  Read in Apple's libxpc (macOS 26.7.2, decompiled: tmp/xpc.dis) and measured with test/launchd_test.c against the launchd
// of the Mac VM (Apple's and ours print the same).
#include "internal.h"
#include <errno.h>
#include <signal.h>
#include <syslog.h>

extern mach_port_t bootstrap_port;
extern int xpc_launchd_routine(int number, xpc_object_t d, xpc_object_t *reply);	// bootstrap.c
extern xpc_object_t xpc_dictionary_create_empty(void);
extern xpc_object_t xpc_dictionary_get_value(xpc_object_t, const char *);
extern bool xpc_dictionary_get_bool(xpc_object_t, const char *);
extern void xpc_dictionary_set_bool(xpc_object_t, const char *, bool);
extern void xpc_dictionary_set_value(xpc_object_t, const char *, xpc_object_t);
extern void xpc_dictionary_set_int64(xpc_object_t, const char *, int64_t);
extern void xpc_array_set_string(xpc_object_t, size_t, const char *);
extern void xpc_transaction_begin(void);
extern void xpc_transaction_end(void);
extern void xpc_transactions_enable(void);
extern int launch_data_get_type(xpc_object_t);
extern int64_t xpc_int64_get_value(xpc_object_t);

#define IS(o, n) ((o) && (o)->isa == (xpc_type_t)&OBJC_CLASS_$_OS_xpc_##n)
// vproc_err_t: NULL is success; these always answer failure with a pointer to the object of false (libxpc: __xpc_bool_false)
#define VPROC_ERR ((void *)&_xpc_bool_false)

/* ---- the routines of the subsystems of launchd (libxpc: __xpc_interface_routine): the number is launchd's routine number ---- */
XPC_EXPORT int _xpc_domain_routine(int routine, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(routine, d, reply); }
XPC_EXPORT int _xpc_service_routine(int routine, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(routine, d, reply); }
XPC_EXPORT int _launch_job_routine(int routine, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(routine, d, reply); }
XPC_EXPORT int _launch_job_query_routine(int routine, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(routine, d, reply); }
XPC_EXPORT int _launch_server_test_routine(int routine, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(routine, d, reply); }
XPC_EXPORT int _launch_trial_factors_routine(int routine, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(routine, d, reply); }
static int control_routine(int routine, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(routine, d, reply); }
// subsystem 7: the launch_data requests; the answer is d["response"], an error is the number as a uint64
static void launch_routine(int routine, xpc_object_t d, xpc_object_t *out)
{
	xpc_object_t reply = NULL;
	int err = xpc_launchd_routine(routine, d, &reply);
	if (err) { *out = xpc_uint64_create((uint64_t)(int64_t)err); return; }
	xpc_object_t r = xpc_dictionary_get_value(reply, "response");
	if (r) { *out = xpc_retain(r); xpc_release(reply); return; }
	xpc_release(reply);
	*out = xpc_uint64_create(0x76);
}

/* ---- launch_msg ---- */
XPC_EXPORT xpc_object_t launch_msg(xpc_object_t request)
{
	xpc_object_t d = xpc_dictionary_create_empty(), out = NULL;
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_value(d, "request", request);
	if (request->isa == XT(dictionary) && xpc_dictionary_get_bool(request, "_TargetLocalDomain")) xpc_dictionary_set_uint64(d, "type", 6);
	launch_routine(100, d, &out);
	if (out->isa == XT(dictionary)) ((uint32_t *)out)[7] |= 4;	// libxpc: __xpc_dictionary_set_15663819_hack (a flag of the dictionary: no meaning here)
	xpc_release(d);
	return out;
}
// domain 0: system (type 1), 1: user (type 2, handle the uid), 2: session (type 3, handle the uid given), others: type 7 (libxpc: __launch_msg2)
XPC_EXPORT xpc_object_t _launch_msg2(xpc_object_t request, int domain, uint64_t uid)
{
	xpc_object_t d = xpc_dictionary_create_empty(), out = NULL;
	uint64_t type = 7, handle = 0;
	if (domain == 0) { type = 1; handle = 0; }
	else if (domain == 1) { type = 2; handle = uid == (uint64_t)-1 ? getuid() : uid; }
	else if (domain == 2) { type = 3; handle = uid; }
	xpc_dictionary_set_uint64(d, "type", type);
	xpc_dictionary_set_uint64(d, "handle", handle);
	xpc_dictionary_set_value(d, "request", request);
	launch_routine(100, d, &out);
	xpc_release(d);
	return out;
}
XPC_EXPORT xpc_object_t launch_socket_service_check_in(void)
{
	xpc_object_t d = xpc_dictionary_create_empty(), out = NULL;
	xpc_dictionary_set_uint64(d, "type", 6);
	xpc_dictionary_set_uint64(d, "handle", 0);
	launch_routine(101, d, &out);
	xpc_release(d);
	return out;
}
XPC_EXPORT int launch_wait(void) { errno = ENOTSUP; return -1; }
XPC_EXPORT void launch_data_set_fd(void) { xpc_api_misuse("This API is functionally useless."); }
XPC_EXPORT void launch_data_set_machport(void) { xpc_api_misuse("This API is functionally useless."); }
XPC_EXPORT int launchd_msg_send(void) { return -1; }
XPC_EXPORT int launchd_msg_recv(void) { return -1; }
XPC_EXPORT int launchd_getfd(void) { return -1; }
XPC_EXPORT void launchd_close(void) {}
XPC_EXPORT void *launchd_fdopen(void) { return NULL; }
XPC_EXPORT int mpm_wait(void) { return 0x2e; }
XPC_EXPORT int mpm_uncork_fork(void) { return 0x2e; }

/* ---- the old vproc interface ---- */
static xpc_object_t vproc_request(void)	// libxpc: __vproc_create_request
{
	xpc_object_t d = xpc_dictionary_create_empty();
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_mach_send(d, "domain-port", bootstrap_port);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_bool(d, "self", true);
	return d;
}
XPC_EXPORT void *vproc_swap_complex(void *vp, int key, xpc_object_t in, xpc_object_t *out)
{
	(void)vp;
	xpc_object_t d = vproc_request(), reply = NULL;
	if (in) {
		xpc_dictionary_set_uint64(d, "ingsk", (uint64_t)(uint32_t)key);
		xpc_dictionary_set_bool(d, "set", true);
		xpc_dictionary_set_value(d, "in", in);
	}
	if (out) {
		xpc_dictionary_set_uint64(d, "outgsk", (uint64_t)(uint32_t)key);
		xpc_dictionary_set_bool(d, "get", true);
	}
	int err = control_routine(0x12d, d, &reply);
	void *r = (void *)vproc_swap_complex;
	if (err == 0x87) { /* not supported: failure */ }
	else if (err == 0x2d) { syslog(LOG_ERR, "Swap operation not supported: %d", key); }
	else if (err == 0) {
		if (out) {
			xpc_object_t v = xpc_dictionary_get_value(reply, "out");
			if (v) {
				int t = launch_data_get_type(v);
				if (t == 7 || t == 1) { *out = xpc_retain(v); r = NULL; }
			}
		} else r = NULL;
		xpc_release(reply);
	}
	xpc_release(d);
	return r;
}
extern void *vproc_swap_integer(void *vp, int key, const int64_t *in, int64_t *out);
XPC_EXPORT void *_vproc_get_last_exit_status(int *status)
{
	int64_t v = 0;
	void *r = vproc_swap_integer(NULL, 1, NULL, &v);
	if (r) return r;
	*status = (int)v;
	return NULL;
}
XPC_EXPORT int _vproc_grab_subset(void) { return 0x2e; }
XPC_EXPORT void *_vproc_kickstart_by_label(void) { return VPROC_ERR; }
XPC_EXPORT void _vproc_log(void) {}
XPC_EXPORT void _vproc_log_error(void) {}
XPC_EXPORT void _vproc_logv(void) {}
XPC_EXPORT int _vproc_pid_is_managed(void) { return 0; }
XPC_EXPORT void *_vprocmgr_switch_to_session(const char *session, int flags)
{
	(void)flags;
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_mach_send(d, "domain-port", bootstrap_port);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_string(d, "session", session);
	int err = _xpc_domain_routine(0x338, d, &reply);
	void *r;
	if (err) {
		syslog(LOG_ERR, "Could not adopt Background session: %d: %s", err, xpc_strerror(err));
		r = VPROC_ERR;
	} else {
		extern mach_port_t _xpc_dictionary_extract_mach_send(xpc_object_t, const char *);
		mach_port_t exc = _xpc_dictionary_extract_mach_send(reply, "exc-port");
		if (MACH_PORT_VALID(exc)) {
			task_set_exception_ports(mach_task_self(), EXC_MASK_CRASH | EXC_MASK_GUARD | EXC_MASK_RESOURCE, exc, EXCEPTION_DEFAULT | MACH_EXCEPTION_CODES, THREAD_STATE_NONE);
			mach_port_deallocate(mach_task_self(), exc);
		}
		xpc_release(reply);
		r = NULL;
	}
	xpc_release(d);
	return r;
}
XPC_EXPORT void *_vproc_post_fork_ping(void) { return _vprocmgr_switch_to_session("Background", 0); }
XPC_EXPORT void *_vprocmgr_detach_from_console(void) { return _vprocmgr_switch_to_session("Background", 0); }
XPC_EXPORT int _vproc_standby_begin(void) { return 0; }
XPC_EXPORT void _vproc_standby_end(void) {}
XPC_EXPORT int _vproc_standby_count(void) { return 0; }
XPC_EXPORT int _vproc_standby_timeout(void) { return 0; }
XPC_EXPORT void _vproc_transaction_begin(void) { xpc_transaction_begin(); }
XPC_EXPORT void _vproc_transaction_end(void) { xpc_transaction_end(); }
XPC_EXPORT int _vproc_transaction_count(void) { return 0; }
XPC_EXPORT int _vproc_transaction_count_for_pid(void) { return 5; }
XPC_EXPORT void _vproc_transaction_set_clean_callback(void) {}
XPC_EXPORT void _vproc_transactions_enable(void) { xpc_transactions_enable(); }
XPC_EXPORT void *_vproc_set_global_on_demand(int state)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_uint64(d, "handle", 0);
	int err = _xpc_domain_routine(state ^ 0x327, d, &reply);
	void *r = VPROC_ERR;
	if (!err) { xpc_release(reply); r = NULL; }
	xpc_release(d);
	return r;
}
XPC_EXPORT void *_vproc_send_signal_by_label(const char *label, int sig)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_mach_send(d, "domain-port", bootstrap_port);
	xpc_dictionary_set_int64(d, "signal", sig);
	xpc_dictionary_set_string(d, "name", label);
	int err = _xpc_domain_routine(0x32c, d, &reply);
	void *r;
	if (err) { syslog(LOG_ERR, "Could not signal service: %d: %s", err, xpc_strerror(err)); r = VPROC_ERR; }
	else { xpc_release(reply); r = NULL; }
	xpc_release(d);
	return r;
}
XPC_EXPORT int _vprocmgr_getsocket(void) { return 0x2e; }
XPC_EXPORT void *_vprocmgr_init(void) { return VPROC_ERR; }
XPC_EXPORT void *_vprocmgr_log_forward(void) { return VPROC_ERR; }
XPC_EXPORT void *_vprocmgr_move_subset_to_user(void) { return VPROC_ERR; }
XPC_EXPORT void *_vprocmgr_log_drain(void) { sleep(0xffffffffu); return VPROC_ERR; }
XPC_EXPORT void *vprocmgr_lookup_vproc(const char *label) { (void)label; return NULL; }
XPC_EXPORT int _spawn_via_launchd(const char *label, void *attr, int version)
{
	if (attr) xpc_api_misuse("_spawn_via_launchd() no longer supports spawn_via_launchd_attr");
	(void)version;
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_string(d, "label", label);
	int err = _xpc_domain_routine(0x331, d, &reply);
	xpc_release(d);
	if (err) { errno = err; return -1; }
	int pid = (int)xpc_dictionary_get_int64(reply, "pid");
	xpc_release(reply);
	return pid;
}
XPC_EXPORT void bootstrap_init(void) {}

/* ---- services and directories ---- */
XPC_EXPORT int launch_active_user_login(void)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 1);
	xpc_dictionary_set_uint64(d, "handle", 0);
	int err = _xpc_domain_routine(0x34a, d, &reply);
	if (reply) xpc_release(reply);
	xpc_release(d);
	return err;
}
XPC_EXPORT int launch_active_user_logout(void)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 1);
	xpc_dictionary_set_uint64(d, "handle", 0);
	int err = _xpc_domain_routine(0x34b, d, &reply);
	if (reply) xpc_release(reply);
	xpc_release(d);
	return err;
}
static int get_service_enabled(const char *name, bool *loaded, bool *enabled, int domain_type)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", (uint64_t)domain_type);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_string(d, "name", name);
	int err = _xpc_domain_routine(0x32b, d, &reply);
	if (!err) {
		if (loaded) *loaded = xpc_dictionary_get_bool(reply, "loaded");
		if (enabled) *enabled = xpc_dictionary_get_bool(reply, "enabled");
		xpc_release(reply);
	}
	xpc_release(d);
	return err;
}
XPC_EXPORT int launch_get_service_enabled(const char *name, bool *loaded, bool *enabled) { return get_service_enabled(name, loaded, enabled, 6); }
XPC_EXPORT int launch_get_system_service_enabled(const char *name, bool *loaded, bool *enabled) { return get_service_enabled(name, loaded, enabled, 1); }
static int set_service_enabled(const char *name, int enable, int domain_type)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", (uint64_t)domain_type);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_object_t names = xpc_array_create(NULL, 0);
	xpc_array_set_string(names, (size_t)-1, name);
	xpc_dictionary_set_value(d, "names", names);
	xpc_release(names);
	int err = _xpc_domain_routine(enable ^ 0x329, d, &reply);
	if (!err) xpc_release(reply);
	xpc_release(d);
	return err;
}
XPC_EXPORT int launch_set_service_enabled(const char *name, int enable) { return set_service_enabled(name, enable, 6); }
XPC_EXPORT int launch_set_system_service_enabled(const char *name, int enable) { return set_service_enabled(name, enable, 1); }
static void print_enable_error(const char *k, xpc_object_t v) { fprintf(stderr, "%s: %s\n", k, xpc_strerror((int)xpc_int64_get_value(v))); }
static bool enable_error_cb(const char *k, xpc_object_t v, void *ctx) { (void)ctx; print_enable_error(k, v); return true; }
static int enable_or_disable_directory(const char *path, int routine)
{
	xpc_object_t paths = xpc_dictionary_create_empty();
	xpc_dictionary_set_uint64(paths, path, 0);
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_value(d, "paths", paths);
	xpc_dictionary_set_bool(d, routine == 0x320 ? "enable" : "disable", true);
	int err = _xpc_domain_routine(routine, d, &reply);
	if (!err) {
		err = (int)xpc_dictionary_get_int64(reply, routine == 0x320 ? "bootstrap-error" : "bootout-error");
		xpc_object_t errors = xpc_dictionary_get_value(reply, "errors");
		extern void xpc_dictionary_apply_f(xpc_object_t, void *, bool (*)(const char *, xpc_object_t, void *));
		if (errors) xpc_dictionary_apply_f(errors, NULL, enable_error_cb);
		xpc_release(reply);
	}
	xpc_release(d);
	xpc_release(paths);
	return err;
}
XPC_EXPORT int launch_enable_directory(const char *path) { return enable_or_disable_directory(path, 0x320); }
XPC_EXPORT int launch_disable_directory(const char *path) { return enable_or_disable_directory(path, 0x321); }

/* ---- service statistics (launchd's control subsystem) ---- */
XPC_EXPORT int launch_service_stats_enable(const char *monitor, uint32_t capacity)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_string(d, "monitor_id", monitor);
	xpc_dictionary_set_uint64(d, "capacity", capacity);
	int err = control_routine(0x389, d, &reply);
	if (reply) xpc_release(reply);
	xpc_release(d);
	return err;
}
XPC_EXPORT int launch_service_stats_disable(const char *monitor)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_string(d, "monitor_id", monitor);
	int err = control_routine(0x38a, d, &reply);
	if (reply) xpc_release(reply);
	xpc_release(d);
	return err;
}
XPC_EXPORT bool launch_service_stats_is_enabled(const char *monitor)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	bool r = false;
	xpc_dictionary_set_string(d, "monitor_id", monitor);
	if (control_routine(0x387, d, &reply) == 0) r = xpc_dictionary_get_bool(reply, "enabled");
	if (reply) xpc_release(reply);
	xpc_release(d);
	return r;
}
XPC_EXPORT int launch_service_stats_enable_4ppse(void) { return launch_service_stats_enable("com.apple.launchd.service-stats-default", 0x1000); }
XPC_EXPORT int launch_service_stats_disable_4ppse(void) { return launch_service_stats_disable("com.apple.launchd.service-stats-default"); }
XPC_EXPORT bool launch_service_stats_is_enabled_4ppse(void) { return launch_service_stats_is_enabled("com.apple.launchd.service-stats-default"); }
XPC_EXPORT char *launch_path_for_user_service_4coresim(void) { return NULL; }
