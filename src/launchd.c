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

/* ---- more routines of the domain subsystem ---- */
extern const char *xpc_dictionary_get_string(xpc_object_t, const char *);
extern mach_port_t xpc_dictionary_copy_mach_send(xpc_object_t, const char *);
extern int xpc_pipe_receive(mach_port_t port, xpc_object_t *msg, uint64_t flags);
extern int xpc_array_dup_fd(xpc_object_t, size_t);
extern xpc_object_t xpc_null_create(void);
extern xpc_object_t xpc_copy(xpc_object_t);
extern void xpc_array_append_value(xpc_object_t, xpc_object_t);
extern void xpc_dictionary_set_uuid(xpc_object_t, const char *, const unsigned char *);
extern uint64_t xpc_dictionary_get_uint64(xpc_object_t, const char *);
#include <bsm/audit.h>
#include <dispatch/dispatch.h>
extern size_t xpc_array_get_count(xpc_object_t);
extern xpc_object_t xpc_array_get_value(xpc_object_t, size_t);

static xpc_object_t request_type(uint64_t type, uint64_t handle)
{
	xpc_object_t d = xpc_dictionary_create_empty();
	xpc_dictionary_set_uint64(d, "type", type);
	xpc_dictionary_set_uint64(d, "handle", handle);
	return d;
}
// a routine that only answers with an error number (the reply is dropped)
static int domain_error(int routine, xpc_object_t d)
{
	xpc_object_t reply = NULL;
	int err = _xpc_domain_routine(routine, d, &reply);
	if (reply) xpc_release(reply);
	xpc_release(d);
	return err;
}
XPC_EXPORT int launch_add_external_service(int uid, const char *path, xpc_object_t overlay)
{
	xpc_object_t d = request_type(5, (uint64_t)(int64_t)uid);
	xpc_dictionary_set_string(d, "path", path);
	xpc_dictionary_set_value(d, "overlay", overlay);
	return domain_error(0x33f, d);
}
XPC_EXPORT int launch_create_persona(int uid)
{
	xpc_object_t d = request_type(1, 0);
	xpc_dictionary_set_uint64(d, "uid", (uint64_t)(int64_t)uid);
	return domain_error(0x346, d);
}
XPC_EXPORT int launch_destroy_persona(int persona) { return domain_error(0x321, request_type(2, (uint64_t)(int64_t)persona)); }
XPC_EXPORT int launch_userspace_reboot_with_purpose(uint64_t purpose)
{
	xpc_object_t d = request_type(1, 0);
	xpc_dictionary_set_uint64(d, "flags", 0x2100000000000000ull);
	xpc_dictionary_set_uint64(d, "userreboot_purpose", purpose);
	return domain_error(0x335, d);
}
XPC_EXPORT int launch_load_jetsam_properties_path(const char *path)
{
	xpc_object_t d = request_type(1, 0);
	xpc_dictionary_set_string(d, "path", path);
	return domain_error(0x352, d);
}
XPC_EXPORT int launch_load_mounted_jetsam_properties(const char *mount_point)
{
	xpc_object_t d = request_type(1, 0);
	xpc_dictionary_set_string(d, "mount-point", mount_point);
	return domain_error(0x34e, d);
}
extern kern_return_t audit_session_port(au_asid_t asid, mach_port_t *portname);
XPC_EXPORT int launch_get_user_context(uid_t uid, bool loginwindow, mach_port_t *bootstrap, mach_port_t *exception, mach_port_t *audit_session)
{
	xpc_object_t d = request_type(1, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "uid", uid);
	xpc_dictionary_set_bool(d, "loginwindow", loginwindow);
	int err = _xpc_domain_routine(0x343, d, &reply);
	if (!err) {
		*bootstrap = xpc_dictionary_copy_mach_send(reply, "bootstrap");
		*exception = xpc_dictionary_copy_mach_send(reply, "exception");
		err = audit_session_port((au_asid_t)xpc_dictionary_get_uint64(reply, "audit"), audit_session);
		xpc_release(reply);
	}
	xpc_release(d);
	return err;
}
XPC_EXPORT xpc_object_t launch_job_query_get_additional_job_properties(int *err)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	int e = _launch_job_query_routine(0x4b0, d, &reply);
	xpc_object_t r = NULL;
	if (e == 0) {
		xpc_object_t v = xpc_dictionary_get_value(reply, "additional-properties");
		if (v && v->isa == XT(dictionary)) r = xpc_retain(v);
	}
	if (reply) xpc_release(reply);
	xpc_release(d);
	*err = e;
	return r;
}
XPC_EXPORT xpc_object_t launch_service_instance_copy_uuids(const char *name, int *err)
{
	xpc_object_t d = request_type(7, 0), reply = NULL;
	xpc_dictionary_set_string(d, "name", name);
	int e = _xpc_service_routine(0x2d3, d, &reply);
	xpc_release(d);
	if (e) { if (err) *err = e; return NULL; }
	xpc_object_t v = xpc_dictionary_get_value(reply, "uuids");
	xpc_object_t r = v && v->isa == XT(array) ? xpc_retain(v) : NULL;	// libxpc retains what xpc_dictionary_get_array gave: NULL is a crash there, here a NULL
	xpc_release(reply);
	return r;
}
XPC_EXPORT int launch_trial_factors_active_reload(xpc_object_t *errors)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	int e = _launch_trial_factors_routine(0x514, d, &reply);
	xpc_release(d);
	if (e) return e;
	if (!reply) return 0x76;
	int64_t re = xpc_dictionary_get_int64(reply, "reload-error");
	xpc_object_t v = xpc_dictionary_get_value(reply, "errors");
	if (re == 0) { xpc_release(reply); return 0x76; }	// libxpc: the answer is kept only when there was an error to tell
	*errors = v && v->isa == XT(dictionary) ? xpc_retain(v) : NULL;
	xpc_release(reply);
	return (int)re;
}
XPC_EXPORT int launch_activate_socket(const char *name, int **fds, size_t *cnt)
{
	xpc_object_t d = request_type(6, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "flags", 0x20);
	xpc_dictionary_set_string(d, "name", name);
	int err = _xpc_domain_routine(0x325, d, &reply);	// libxpc: __xpc_domain_routine_activate
	if (err == 0) {
		xpc_object_t a = xpc_dictionary_get_value(reply, "port");
		err = 0x76;
		if (a && a->isa == XT(array)) {
			size_t n = xpc_array_get_count(a);
			int *v = malloc(n * sizeof(int) ? n * sizeof(int) : 1);
			for (size_t i = 0; i < n; i++) v[i] = xpc_array_dup_fd(a, i);
			*fds = v;
			*cnt = n;
			err = 0;
		}
	}
	if (reply) xpc_release(reply);
	xpc_release(d);
	return err;
}
// the answer of a routine that was sent with a port for it: libxpc _xpc_domain_routine_async (a send-once right made from our receive right)
static int domain_routine_async(int routine, xpc_object_t d, mach_port_t port)
{
	kern_return_t kr = xpc_send(bootstrap_port, MACH_MSG_TYPE_COPY_SEND, port, MACH_MSG_TYPE_MAKE_SEND_ONCE, 0x40000000 | routine, d, 0, 0);
	return kr ? EPIPE : 0;
}
// the reply on the port is {error}; the handler gets it on the queue and the port ends
static void async_error_to(int routine, xpc_object_t d, dispatch_queue_t q, void (^handler)(int))
{
	mach_port_t port = xpc_new_reply_port();
	int err = domain_routine_async(routine, d, port);
	handler = Block_copy(handler);
	if (err) {
		mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
		dispatch_async(q, ^{ handler(err); Block_release(handler); });
		return;
	}
	dispatch_source_t s = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_RECV, port, 0, q);
	dispatch_source_set_event_handler(s, ^{
		xpc_object_t m = NULL;
		int e = xpc_pipe_receive(port, &m, 0);
		if (!e) { e = (int)xpc_dictionary_get_int64(m, "error"); xpc_release(m); }
		handler(e);
		dispatch_source_cancel(s);
		Block_release(handler);
	});
	dispatch_source_set_cancel_handler(s, ^{ mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1); dispatch_release(s); });
	dispatch_activate(s);
}
XPC_EXPORT void launch_remove_external_service(const char *name, const char *version, dispatch_queue_t q, void (^handler)(int))
{
	xpc_object_t d = request_type(1, 0);
	xpc_dictionary_set_string(d, "name", name);
	if (version) xpc_dictionary_set_string(d, "version", version);
	async_error_to(0x340, d, q, handler);
	xpc_release(d);
}
XPC_EXPORT void launch_cryptex_terminate(const char *cryptex, dispatch_queue_t q, void (^handler)(int))
{
	xpc_object_t d = xpc_dictionary_create_empty();
	xpc_dictionary_set_uint64(d, "type", 1);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_string(d, "cryptex", cryptex);
	async_error_to(0x34f, d, q, handler);
	xpc_release(d);
}
XPC_EXPORT int launch_urgent_log_submission_completed(int pid, int pid_version)
{
	xpc_object_t d = request_type(1, 0);
	xpc_dictionary_set_int64(d, "pid", pid);
	xpc_dictionary_set_int64(d, "pid-version", pid_version);
	mach_port_t port = xpc_new_reply_port();
	int err = domain_routine_async(0x350, d, port);
	mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
	xpc_release(d);
	return err;
}
static bool print_disable_error_cb(const char *k, xpc_object_t v, void *ctx) { (void)ctx; fprintf(stderr, "%s: %s\n", k, xpc_strerror((int)xpc_int64_get_value(v))); return true; }
// waits until the service is gone: the "monitor" right of the answer dies
static void bootout_wait(xpc_object_t reply)
{
	mach_port_t monitor = xpc_dictionary_copy_mach_send(reply, "monitor");
	if (!MACH_PORT_VALID(monitor)) return;
	dispatch_semaphore_t sem = dispatch_semaphore_create(0);
	dispatch_source_t s = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_SEND, monitor, DISPATCH_MACH_SEND_DEAD, dispatch_get_global_queue(0, 0));
	dispatch_source_set_event_handler(s, ^{ dispatch_semaphore_signal(sem); });
	dispatch_source_set_cancel_handler(s, ^{ mach_port_deallocate(mach_task_self(), monitor); });
	dispatch_activate(s);
	dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
	dispatch_source_cancel(s);
	dispatch_release(s);
}
XPC_EXPORT int launch_bootout_user_service_4coresim_with_flags(const char *name, uint64_t flags)
{
	xpc_object_t d = request_type(2, geteuid()), reply = NULL;
	xpc_dictionary_set_string(d, "name", name);
	if (flags & 1) xpc_dictionary_set_bool(d, "wait", true);
	int err = _xpc_domain_routine(0x321, d, &reply);
	if (!err) {
		bootout_wait(reply);
		err = (int)xpc_dictionary_get_int64(reply, "bootout-error");
		xpc_object_t errors = xpc_dictionary_get_value(reply, "errors");
		extern void xpc_dictionary_apply_f(xpc_object_t, void *, bool (*)(const char *, xpc_object_t, void *));
		if (errors) xpc_dictionary_apply_f(errors, NULL, print_disable_error_cb);
		xpc_release(reply);
	}
	xpc_release(d);
	return err;
}
XPC_EXPORT int launch_bootout_user_service_4coresim(const char *name) { return launch_bootout_user_service_4coresim_with_flags(name, 0); }
XPC_EXPORT char *launch_version_for_user_service_4coresim(const char *name)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 2);
	xpc_dictionary_set_uint64(d, "handle", geteuid());
	xpc_dictionary_set_string(d, "name", name);
	int err = _xpc_service_routine(0x2c8, d, &reply);
	xpc_release(d);
	if (err) return NULL;
	xpc_object_t attrs = xpc_dictionary_get_value(reply, "attrs");
	const char *v = attrs ? xpc_dictionary_get_string(attrs, "version") : NULL;
	char *r = v ? strdup(v) : NULL;
	xpc_release(reply);
	return r;
}
static xpc_object_t instance_request(const char *name, const unsigned char *uuid)
{
	xpc_object_t d = request_type(7, 0);
	xpc_dictionary_set_string(d, "name", name);
	xpc_dictionary_set_uuid(d, "instance", uuid);
	return d;
}
XPC_EXPORT int launch_service_instance_create(const char *name, const unsigned char *uuid)
{
	xpc_object_t d = instance_request(name, uuid), reply = NULL;
	int err = _xpc_service_routine(0x2d1, d, &reply);
	if (reply) xpc_release(reply);
	xpc_release(d);
	return err;
}
XPC_EXPORT int launch_service_instance_remove(const char *name, const unsigned char *uuid, dispatch_queue_t q, void (^handler)(int))
{
	xpc_object_t d = instance_request(name, uuid), reply = NULL;
	int err = _xpc_service_routine(0x2d2, d, &reply);
	handler = Block_copy(handler);
	mach_port_t monitor = err == 0 ? xpc_dictionary_copy_mach_send(reply, "monitor") : MACH_PORT_NULL;
	if (err == 0 && MACH_PORT_VALID(monitor)) {
		// the handler runs when the instance is gone: its monitor right dies
		dispatch_source_t s = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_SEND, monitor, DISPATCH_MACH_SEND_DEAD, q);
		dispatch_source_set_event_handler(s, ^{ handler(0); Block_release(handler); dispatch_source_cancel(s); });
		dispatch_source_set_cancel_handler(s, ^{ mach_port_deallocate(mach_task_self(), monitor); dispatch_release(s); });
		dispatch_activate(s);
	} else dispatch_async(q, ^{ handler(err); Block_release(handler); });
	if (reply) xpc_release(reply);
	xpc_release(d);
	return err;
}
// attributes of a process, as extension properties (libxpc: __translate_attrs)
static xpc_object_t translate_attrs(xpc_object_t a)
{
	xpc_object_t r = xpc_dictionary_create(NULL, NULL, 0);
	const char *s;
	static const struct { const char *from, *to; } strs[] = { { "path", "XPCExtensionPath" }, { "bundle-id", "XPCExtensionBundleIdentifier" }, { "version", "XPCExtensionBundleVersion" },
	    { "XPCExtensionHostBundleIdentifier", "XPCExtensionHostBundleIdentifier" } };
	for (int i = 0; i < 4; i++) if ((s = xpc_dictionary_get_string(a, strs[i].from))) xpc_dictionary_set_string(r, strs[i].to, s);
	int host = (int)xpc_dictionary_get_int64(a, "XPCExtensionHostPID"), pid = (int)xpc_dictionary_get_int64(a, "XPCExtensionPID");
	if (host) xpc_dictionary_set_int64(r, "XPCExtensionHostPID", host);
	if (pid) xpc_dictionary_set_int64(r, "XPCExtensionPID", pid);
	if (xpc_dictionary_get_bool(a, "XPCExtensionXPCBundle")) xpc_dictionary_set_bool(r, "XPCExtensionXPCBundle", true);
	return r;
}
// the attributes launchd keeps for a process (libxpc: __xpc_connection_copy_attrs, here for a process number: a connection gives its peer's pid)
XPC_EXPORT xpc_object_t xpc_connection_copy_attrs_for_pid(int pid)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL, attrs = NULL;
	if (pid == 0) xpc_api_misuse("Attempt to get connection property with no connection and no target PID.");
	xpc_dictionary_set_int64(d, "pid", pid);
	int err = _xpc_service_routine(0x2c8, d, &reply);
	if (err == 0) {
		xpc_object_t v = xpc_dictionary_get_value(reply, "attrs");
		if (v) attrs = xpc_retain(v);
		xpc_release(reply);
	} else if (err != 0x71) syslog(LOG_ERR, "Could not get attrs using %s for pid %d: %d: %s", "pid", pid, err, xpc_strerror(err));
	xpc_release(d);
	return attrs;
}
// the attributes of the peer of a connection (libxpc: __xpc_connection_copy_attrs): by the pid of the peer, or by the service port of a client
XPC_EXPORT xpc_object_t xpc_connection_copy_attrs_for_connection(xpc_connection_t c)
{
	extern int xpc_connection_peer_pid(xpc_connection_t);
	extern mach_port_t xpc_connection_service_port(xpc_connection_t);
	int pid = xpc_connection_peer_pid(c);
	if (pid > 0) return xpc_connection_copy_attrs_for_pid(pid);
	mach_port_t sp = xpc_connection_service_port(c);
	if (!MACH_PORT_VALID(sp)) return NULL;
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL, attrs = NULL;
	xpc_dictionary_set_mach_send(d, "service-port", sp);
	int err = _xpc_service_routine(0x2c8, d, &reply);
	if (err == 0) { xpc_object_t v = xpc_dictionary_get_value(reply, "attrs"); if (v) attrs = xpc_retain(v); xpc_release(reply); }
	else if (err != 0x71) syslog(LOG_ERR, "Could not get attrs using %s for connection %s, pid %d: %d: %s", "bssendp", "", 0, err, xpc_strerror(err));
	xpc_release(d);
	return attrs;
}
XPC_EXPORT xpc_object_t launch_copy_extension_properties(xpc_connection_t c)
{
	xpc_object_t a = xpc_connection_copy_attrs_for_connection(c), r = NULL;
	if (!a) return NULL;
	if (xpc_dictionary_get_bool(a, "extension")) r = translate_attrs(a);
	xpc_release(a);
	return r;
}
XPC_EXPORT bool xpc_connection_is_extension(xpc_connection_t c)
{
	xpc_object_t a = xpc_connection_copy_attrs_for_connection(c);
	if (!a) return false;
	bool r = xpc_dictionary_get_bool(a, "extension");
	xpc_release(a);
	return r;
}
XPC_EXPORT xpc_object_t launch_copy_properties_for_pid_4assertiond(int pid)
{
	xpc_object_t a = xpc_connection_copy_attrs_for_pid(pid);
	if (!a) return NULL;
	xpc_object_t r = translate_attrs(a);
	xpc_release(a);
	return r;
}
XPC_EXPORT xpc_object_t launch_copy_extension_properties_for_pid(int pid)
{
	xpc_object_t a = xpc_connection_copy_attrs_for_pid(pid), r = NULL;
	if (!a) return NULL;
	if (xpc_dictionary_get_bool(a, "extension")) r = translate_attrs(a);
	xpc_release(a);
	return r;
}
XPC_EXPORT xpc_object_t launch_copy_endpoints_properties_for_pid(int pid)
{
	xpc_object_t a = xpc_connection_copy_attrs_for_pid(pid), r = NULL;
	if (!a) return NULL;
	xpc_object_t v = xpc_dictionary_get_value(a, "XPCServiceEndpoints");
	if (v) r = xpc_copy(v);
	xpc_release(a);
	return r;
}
XPC_EXPORT xpc_object_t launch_copy_busy_extension_instances(const char **names, size_t count)
{
	xpc_object_t d = request_type(1, 0), reply = NULL;
	xpc_object_t arr = xpc_array_create(NULL, 0);
	for (size_t i = 0; i < count; i++) xpc_array_set_string(arr, (size_t)-1, names[i]);
	xpc_dictionary_set_value(d, "names", arr);
	xpc_release(arr);
	xpc_object_t r = NULL;
	if (_xpc_domain_routine(0x341, d, &reply) == 0) {
		r = xpc_array_create(NULL, 0);
		xpc_object_t inst = xpc_dictionary_get_value(reply, "instances");
		for (size_t i = 0, n = xpc_array_get_count(inst); i < n; i++) {
			xpc_object_t t = translate_attrs(xpc_array_get_value(inst, i));
			xpc_array_append_value(r, t);
			xpc_release(t);
		}
		xpc_release(reply);
	}
	xpc_release(d);
	return r;
}

/* ---- bootstrap subsets and the loginwindow's own calls (not run on a live system: they change launchd's state) ---- */
extern mach_port_t _xpc_dictionary_extract_mach_send(xpc_object_t, const char *);
XPC_EXPORT kern_return_t bootstrap_subset(mach_port_t bp, mach_port_t requestor, mach_port_t *subset)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 7);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_mach_send(d, "domain-port", bp);
	if (mach_port_mod_refs(mach_task_self(), requestor, MACH_PORT_RIGHT_SEND, 1)) { xpc_release(d); return 0x11; }
	xpc_dictionary_set_mach_send(d, "reqport", requestor);
	int err = xpc_launchd_routine(0xc9, d, &reply);
	if (reply) { *subset = _xpc_dictionary_extract_mach_send(reply, "subsetport"); xpc_release(reply); }
	mach_port_deallocate(mach_task_self(), requestor);
	xpc_release(d);
	return err;
}
XPC_EXPORT int create_and_switch_to_per_session_launchd(uid_t uid, int flags)
{
	(void)uid;
	xpc_object_t d = request_type(7, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "flags", (uint64_t)(int64_t)flags);
	int err = _xpc_domain_routine(0x337, d, &reply), r;
	if (err) { syslog(LOG_ERR, "Could not switch to per-user context: %d: %s", err, xpc_strerror(err)); r = -1; }
	else { xpc_release(reply); r = 1; }
	xpc_release(d);
	return r;
}
XPC_EXPORT void load_launchd_jobs_at_loginwindow_prompt(void)
{
	xpc_object_t d = request_type(7, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "uid", (uint32_t)-1);
	int err = _xpc_domain_routine(0x337, d, &reply);
	if (err) syslog(LOG_ERR, "Could not load launchd jobs at loginwindow prompt: %d: %s", err, xpc_strerror(err));
	else {
		mach_port_t port = _xpc_dictionary_extract_mach_send(reply, "port");
		if (MACH_PORT_VALID(port)) {
			task_set_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, port);
			bootstrap_port = port;
		} else syslog(LOG_ERR, "Bad response from launchd.");
		xpc_release(reply);
	}
	xpc_release(d);
}
XPC_EXPORT xpc_object_t place_hold_on_real_loginwindow(void)
{
	xpc_object_t d = request_type(1, 0), reply = NULL;
	mach_port_t port = MACH_PORT_NULL;
	mach_port_options_t o = { .flags = 0x6 };
	(void)o;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
	extern xpc_object_t xpc_mach_recv_create(mach_port_t);
	xpc_object_t recv = xpc_mach_recv_create(port);
	xpc_dictionary_set_mach_send(d, "port", port);
	xpc_dictionary_set_string(d, "name", "com.apple.loginwindow");
	int err = _xpc_service_routine(0x2cd, d, &reply);
	xpc_release(d);
	if (err) { syslog(LOG_ERR, "Could not place hold on loginwindow: %d: %s", err, xpc_strerror(err)); xpc_release(recv); return NULL; }
	if (reply) xpc_release(reply);
	return recv;
}
// bootstrap_lookup_children is not implemented in Apple's library either: it stops the process ("Unimplemented routine")
XPC_EXPORT kern_return_t bootstrap_lookup_children(void)
{
	fprintf(stderr, "Unimplemented routine: %s\n", "bootstrap_lookup_children");
	__builtin_trap();
}

/* ---- the event subsystem's questions and the service attributes ---- */
static int event_routine_dict(int routine, xpc_object_t d, xpc_object_t *reply) { return xpc_launchd_routine(routine, d, reply); }
XPC_EXPORT xpc_object_t xpc_copy_event_entitlements(const char *stream, uint64_t token)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL, r = NULL;
	xpc_dictionary_set_string(d, "stream", stream);
	xpc_dictionary_set_uint64(d, "token", token);
	int err = event_routine_dict(0x195, d, &reply);
	if (err == 0) {
		xpc_object_t v = reply ? xpc_dictionary_get_value(reply, "out-entitlements") : NULL;
		if (v && v->isa == XT(dictionary)) r = xpc_retain(v);
		else err = 0x76;
	}
	if (err) syslog(LOG_ERR, "Could not get entitlements for stream/token: %s/%llu: %d: %s", stream, (unsigned long long)token, err, xpc_strerror(err));
	if (reply) xpc_release(reply);
	xpc_release(d);
	return r;
}
XPC_EXPORT bool xpc_get_event_name(const char *stream, uint64_t token, char *name)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	bool ok = false;
	xpc_dictionary_set_string(d, "stream", stream);
	xpc_dictionary_set_uint64(d, "token", token);
	int err = event_routine_dict(0x192, d, &reply);
	if (err == 0) {
		const char *n = xpc_dictionary_get_string(reply, "name");
		if (n) { strlcpy(name, n, 0x80); ok = true; } else err = 0x76;
	}
	if (err) syslog(LOG_ERR, "Could not get event name for stream/token: %s/%llu: %d: %s", stream, (unsigned long long)token, err, xpc_strerror(err));
	if (reply) xpc_release(reply);
	xpc_release(d);
	return ok;
}
XPC_EXPORT bool xpc_get_service_identifier_for_token(uint64_t token, char *identifier)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	bool ok = false;
	xpc_dictionary_set_uint64(d, "token", token);
	int err = event_routine_dict(0x19a, d, &reply);
	if (err == 0) {
		const char *n = xpc_dictionary_get_string(reply, "identifier");
		if (n) { strlcpy(identifier, n, 0x80); ok = true; } else err = 0x76;
	}
	if (err) syslog(LOG_ERR, "Could not get service identifier for token: %llu: %d: %s", (unsigned long long)token, err, xpc_strerror(err));
	if (reply) xpc_release(reply);
	xpc_release(d);
	return ok;
}
#include <pwd.h>
static uid_t uid_for_name(const char *name)
{
	struct passwd pw, *res = NULL;
	char buf[4096];
	int e = getpwnam_r(name, &pw, buf, sizeof buf, &res);
	if (e == 0 && res) return pw.pw_uid;
	syslog(LOG_ERR, "Could not get uid for user %s: %s", name, strerror(e));
	return (uid_t)-1;
}
XPC_EXPORT uid_t xpc_get_service_uid_for_token(uint64_t token)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	uid_t uid = (uid_t)-1;
	xpc_dictionary_set_uint64(d, "token", token);
	int err = event_routine_dict(0x19b, d, &reply);
	if (err) syslog(LOG_ERR, "Could not get uid for token: %llu: %d: %s", (unsigned long long)token, err, xpc_strerror(err));
	else {
		const char *user = xpc_dictionary_get_string(reply, "user");
		uid = user ? uid_for_name(user) : (uid_t)xpc_dictionary_get_uint64(reply, "uid");
		xpc_release(reply);
	}
	xpc_release(d);
	return uid;
}
XPC_EXPORT char *xpc_get_service_name_from_pid(int pid)
{
	if (pid == 0) return NULL;
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	char *r = NULL;
	xpc_dictionary_set_int64(d, "pid", pid);
	int err = _xpc_service_routine(0x2d5, d, &reply);
	xpc_release(d);
	if (err) { if (reply) xpc_release(reply); return NULL; }
	const char *n = xpc_dictionary_get_string(reply, "service-name");
	if (n) r = strdup(n);
	xpc_release(reply);
	return r;
}
XPC_EXPORT xpc_object_t xpc_coalition_copy_info(uint64_t cid)
{
	if (cid == 0) return xpc_null_create();
	xpc_object_t d = request_type(1, 0), reply = NULL;
	xpc_dictionary_set_uint64(d, "cid", cid);
	int err = _xpc_domain_routine(0x33d, d, &reply);
	xpc_release(d);
	return err ? NULL : reply;
}
XPC_EXPORT int xpc_coalition_history_pipe_async(mach_port_t port)
{
	xpc_object_t d = request_type(1, 0);
	int err = domain_routine_async(0x33e, d, port);
	xpc_release(d);
	return err;
}
// the dictionary of the process's bootstrap (libxpc: xpc_copy_bootstrap): the answer of launchd's service routine 0x2c7, copied, with the creator's audit token
XPC_EXPORT xpc_object_t xpc_copy_bootstrap(void)
{
	xpc_object_t d = request_type(5, (uint64_t)getpid()), reply = NULL, r = NULL;
	xpc_dictionary_set_bool(d, "self", true);
	int err = _xpc_service_routine(0x2c7, d, &reply);
	xpc_release(d);
	if (err) return NULL;
	xpc_object_t b = xpc_dictionary_get_value(reply, "bootstrap");
	extern const void *xpc_dictionary_get_data(xpc_object_t, const char *, size_t *);
	size_t n = 0;
	const void *creator = xpc_dictionary_get_data(reply, "creator", &n);
	if (n == 32) {
		extern bool xpc_dictionary_apply(xpc_object_t, bool (^)(const char *, xpc_object_t));
		r = xpc_dictionary_create(NULL, NULL, 0);
		struct xpc_dict_s *x = (void *)r;
		memcpy(&x->token, creator, 32);
		x->has_token = true;
		if (b) xpc_dictionary_apply(b, ^bool(const char *k, xpc_object_t v) { xpc_dictionary_set_value(r, k, v); return true; });
	}
	xpc_release(reply);
	return r;
}

/* ---- service statistics: the records that launchd collected (libxpc: __launch_service_stats_copy_impl, routine 0x386 of the control subsystem) ---- */
struct launch_service_stats { xpc_object_t labels; void *data; uint32_t count, dropped; };
XPC_EXPORT int _launch_service_stats_copy_impl(const char *monitor, uint32_t capacity, struct launch_service_stats *out, int version)
{
	static const size_t entry_size[] = { 37, 45, 49, 51, 59 };	// the size of a record by version 2...6 (measured on macOS 26.7.2: the table of libxpc)
	if (!out) { /* libxpc: assertion failure */ abort(); }
	if (version < 2 || version > 6) { char b[64]; snprintf(b, sizeof b, "Unsupported service stats version %d", version); xpc_api_misuse(b); }
	size_t es = entry_size[version - 2], size = ((size_t)capacity * 0x3b + vm_page_size - 1) & ~(vm_page_size - 1);
	vm_address_t buf = 0;
	if (vm_allocate(mach_task_self(), &buf, size, VM_FLAGS_ANYWHERE | VM_FLAGS_PURGABLE)) abort();
	extern xpc_object_t xpc_shmem_create(void *, size_t);
	xpc_object_t shmem = xpc_shmem_create((void *)buf, size), d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_string(d, "monitor_id", monitor);
	xpc_dictionary_set_value(d, "shmem", shmem);
	xpc_release(shmem);
	int err = control_routine(0x386, d, &reply);
	if (err == 0) {
		out->count = (uint32_t)xpc_dictionary_get_uint64(reply, "count");
		out->dropped = (uint32_t)xpc_dictionary_get_uint64(reply, "dropped-count");
		xpc_object_t labels = xpc_dictionary_get_value(reply, "labels");
		out->labels = labels;
		if (labels) xpc_retain(labels);
		if (out->count) {
			unsigned char *data = malloc(es * out->count);
			for (uint32_t i = 0; i < out->count; i++) memcpy(data + es * i, (unsigned char *)buf + 0x3b * i, es);
			out->data = data;
		}
	}
	if (reply) xpc_release(reply);
	xpc_release(d);
	vm_deallocate(mach_task_self(), buf, size);
	return err;
}
XPC_EXPORT int _launch_service_stats_copy_4ppse_impl(struct launch_service_stats *out, int version) { return _launch_service_stats_copy_impl("com.apple.launchd.service-stats-default", 0x1000, out, version); }
XPC_EXPORT int _launch_job_routine_async(int routine, xpc_object_t d, mach_port_t port) { return domain_routine_async(routine, d, port); }
XPC_EXPORT void xpc_set_event_state(const char *stream, uint64_t token, bool state)
{
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0), reply = NULL;
	xpc_dictionary_set_string(d, "stream", stream);
	xpc_dictionary_set_uint64(d, "token", token);
	xpc_dictionary_set_bool(d, "state", state);
	int err = event_routine_dict(0x194, d, &reply);
	if (reply) xpc_release(reply);
	xpc_release(d);
	if (err) syslog(LOG_ERR, "Could not set event state: %s: %d: %s", stream, err, xpc_strerror(err));
}
