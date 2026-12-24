// SPDX-License-Identifier: BSD-2-Clause
// xpc_service and xpc_service_instance (libxpc: the control of a launchd service; decompiled from Apple's libxpc 3102.160.5, macOS 26.7.2): a service is named by a
// domain type (system, user, login, gui, loginwindow, pid), a handle and a name; kickstart and attach are launchd's service routines 0x2be and 0x2bf.  An instance (what
// the attach handler gets, and launch_service_instance_create) is configured with the setters and started with xpc_service_instance_run (routine 0x2c1).
// The tokens of event streams (xpc_get_service_identifier_for_token, ..._uid_for_token) are launchd's event routines 0x19a and 0x19b.
#include "internal.h"
#include <syslog.h>
#include <pwd.h>
#include <errno.h>
extern int xpc_pipe_receive(mach_port_t port, xpc_object_t *msg, uint64_t flags);
extern xpc_object_t xpc_mach_send_once_create(mach_port_t name);

extern xpc_object_t xpc_dictionary_create_empty(void);
extern xpc_object_t xpc_array_create_empty(void);
extern void xpc_dictionary_set_bool(xpc_object_t d, const char *key, bool v);
extern void xpc_dictionary_set_value(xpc_object_t d, const char *key, xpc_object_t v);
extern void xpc_array_append_value(xpc_object_t a, xpc_object_t v);
extern xpc_object_t xpc_fd_create(int fd);
extern bool pear_dictionary_get_bool(xpc_object_t d, const char *key);

extern void *_os_object_retain_internal(void *);
extern void _os_object_release_internal(void *);
struct xpc_service_s {
	XPC_HEADER;
	dispatch_queue_t q;
	uint64_t handle;
	int type, domain;
	pthread_mutex_t lock;		// the attach port and its source
	mach_port_t aport;		// xpc_service_set_attach_handler: where launchd tells about the instances (a guarded receive right, the guard is the service)
	dispatch_source_t asource;
	void (^ahandler)(xpc_object_t);
	char name[];
};
#define S(x) ((struct xpc_service_s *)(x))

// libxpc: __xpc_service_routine(routine, request, &reply): a service routine of launchd; 0 or its error
XPC_EXPORT int _xpc_service_routine(int routine, xpc_object_t request, xpc_object_t *reply) { return xpc_launchd_routine(routine, request, reply); }

static struct xpc_service_s *service_create_internal(const char *name, dispatch_queue_t q)
{
	struct xpc_service_s *s = xpc_alloc(XT(service), sizeof *s + (name ? strlen(name) : 36) + 1);
	if (!q) q = dispatch_get_global_queue(0, 0);
	pthread_mutex_init(&s->lock, NULL);
	s->q = q;
	dispatch_retain(q);
	if (name) strcpy(s->name, name);
	else { unsigned char u[16]; for (int i = 0; i < 16; i++) u[i] = (unsigned char)arc4random(); u[6] = (u[6] & 0x0f) | 0x40; u[8] = (u[8] & 0x3f) | 0x80;
		snprintf(s->name, 37, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]); }
	return s;
}
// the dictionary of the service routines about a service: {type, handle, name, unidomain}
static xpc_object_t service_request(struct xpc_service_s *s)
{
	xpc_object_t d = xpc_dictionary_create_empty();
	xpc_dictionary_set_uint64(d, "type", (uint64_t)(int64_t)s->domain);
	xpc_dictionary_set_uint64(d, "handle", s->handle);
	xpc_dictionary_set_string(d, "name", s->name);
	xpc_dictionary_set_bool(d, "unidomain", true);
	return d;
}
XPC_EXPORT xpc_object_t xpc_service_create(int type, const char *name, uint64_t handle, dispatch_queue_t q)
{
	struct xpc_service_s *s = service_create_internal(name, q);
	s->type = type;
	s->domain = type != 1 ? 6 : 5;
	s->handle = handle;
	return (xpc_object_t)s;
}
// "system/name", "user/501/name", "login/<asid>/name", "gui/501/name", "pid/123/name", "loginwindow/name": the domain, its handle and the name (libxpc: __xpc_parse_service_specifier)
static int parse_specifier(const char *spec, int *domain, uint64_t *handle, char **name)
{
	char *copy = strdup(spec), *rest = copy, *part[3] = { NULL, NULL, NULL };
	for (int i = 0; i < 3; i++) { char *p = strsep(&rest, "/"); if (!p) break; part[i] = p; }
	int err = 0x8c, dom = 0;
	uint64_t h = 0;
	const char *nm = NULL;
	if (!part[0]) goto done;
	if (!strcmp(part[0], "system")) { dom = 1; nm = part[1]; }
	else if (!strcmp(part[0], "loginwindow")) { dom = 2; h = (uint64_t)-1; nm = part[1]; }
	else {
		if (!strcmp(part[0], "user")) dom = 2;
		else if (!strcmp(part[0], "login")) dom = 3;
		else if (!strcmp(part[0], "gui")) dom = 8;
		else if (!strcmp(part[0], "pid")) dom = 5;
		else goto done;
		if (!part[1]) goto done;
		char *end = NULL;
		long v = strtol(part[1], &end, 10);
		if (!end || *end || (unsigned long)v > 0x7ffffffffffffffeul) goto done;
		h = (uint64_t)v;
		nm = part[2];
	}
	*domain = dom;
	*handle = h;
	*name = nm && *nm ? strdup(nm) : NULL;
	err = 0;
done:
	free(copy);
	return err;
}
XPC_EXPORT xpc_object_t xpc_service_create_from_specifier(const char *specifier, dispatch_queue_t q)
{
	int dom = 0; uint64_t h = 0; char *name = NULL;
	if (parse_specifier(specifier, &dom, &h, &name) || !name) return NULL;
	struct xpc_service_s *s = service_create_internal(name, q);
	free(name);
	s->type = 3;
	s->domain = dom;
	s->handle = h;
	return (xpc_object_t)s;
}
XPC_EXPORT const char *xpc_service_get_rendezvous_token(xpc_object_t s) { return S(s)->name; }
XPC_EXPORT int xpc_service_kickstart_with_flags(xpc_object_t s, uint64_t flags)
{
	xpc_object_t d = service_request(S(s)), reply = NULL;
	xpc_dictionary_set_bool(d, "suspended", flags & 1);
	xpc_dictionary_set_bool(d, "kill", (flags >> 1) & 1);
	xpc_dictionary_set_bool(d, "unthrottle", true);
	int e = _xpc_service_routine(0x2be, d, &reply);
	if (e) syslog(LOG_ERR, "Could not kickstart service: %d: %s", e, xpc_strerror(e));
	else xpc_release(reply);
	xpc_release(d);
	return e;
}
XPC_EXPORT int xpc_service_kickstart(xpc_object_t s, uint32_t flags, int kill) { return xpc_service_kickstart_with_flags(s, kill ? flags + 2 : flags); }
XPC_EXPORT int xpc_service_attach_with_flags(xpc_object_t s, uint64_t flags)
{
	xpc_object_t d = service_request(S(s)), reply = NULL;
	xpc_dictionary_set_bool(d, "run", flags & 1);
	xpc_dictionary_set_bool(d, "kill", (flags >> 1) & 1);
	int e = _xpc_service_routine(0x2bf, d, &reply);
	if (e) syslog(LOG_ERR, "Could not attach service: %d: %s", e, xpc_strerror(e));
	else xpc_release(reply);
	xpc_release(d);
	return e;
}
XPC_EXPORT int xpc_service_attach(xpc_object_t s, uint32_t flags, int kill) { return xpc_service_attach_with_flags(s, kill ? flags + 2 : flags); }
// libxpc: __xpc_service_dispose (the source and its queue, the handler) and __xpc_service_instance_dispose (what was not run, then the finalizer
// is given the context)
void xpc_service_dispose(xpc_object_t x)
{
	struct xpc_service_s *s = S(x);
	if (s->asource) dispatch_release(s->asource);
	dispatch_release(s->q);
	if (s->ahandler) Block_release(s->ahandler);
	pthread_mutex_destroy(&s->lock);
}
// libxpc: the last external reference of a service ends the attachment at launchd (routine 0x2c2) and cancels the source (-[OS_xpc_service _xref_dispose])
XPC_EXPORT void _xpc_service_last_xref_cancel(xpc_object_t s)
{
	xpc_object_t d = service_request(S(s)), reply = NULL;
	if (!_xpc_service_routine(0x2c2, d, &reply)) xpc_release(reply);
	xpc_release(d);
	if (S(s)->asource) dispatch_source_cancel(S(s)->asource);
}

/* ---- tokens of event streams ---- */
XPC_EXPORT bool xpc_get_service_identifier_for_token(uint64_t token, char *identifier)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "token", token);
	int e = xpc_launchd_routine(0x19a, d, &reply);
	xpc_release(d);
	if (!e) {
		const char *id = pear_dictionary_get_string(reply, "identifier");
		if (id) { strlcpy(identifier, id, 0x80); xpc_release(reply); return true; }
		xpc_release(reply);
		e = 0x76;
	}
	syslog(LOG_ERR, "Could not get service identifier for token: %llu: %d: %s", token, e, xpc_strerror(e));
	return false;
}
XPC_EXPORT uid_t xpc_get_service_uid_for_token(uint64_t token)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "token", token);
	int e = xpc_launchd_routine(0x19b, d, &reply);
	xpc_release(d);
	if (e) { syslog(LOG_ERR, "Could not get uid for token: %llu: %d: %s", token, e, xpc_strerror(e)); return (uid_t)-1; }
	const char *user = pear_dictionary_get_string(reply, "user");
	uid_t uid;
	if (user) { struct passwd *pw = getpwnam(user); uid = pw ? pw->pw_uid : (uid_t)-1; }
	else uid = (uid_t)pear_dictionary_get_uint64(reply, "uid");
	xpc_release(reply);
	return uid;
}

/* ---- a service instance (what an attach handler gets, launchd_service_instance_create): configured, then run (routine 0x2c1) ---- */
struct xpc_instance_s {
	XPC_HEADER;
	int type, binpref, archpref;
	dispatch_queue_t q;
	int pid, host_pid;
	bool start_suspended, configurable, use_sec_transition_shims;
	xpc_object_t env, fds;
	char *path, *cwd;
	xpc_object_t endpoint;
	int jetsam_flags, jetsam_priority, jetsam_memlimit;
	xpc_object_t request;	// NULL once it was run
	void *context;
	void (*finalizer)(void *);
};
#define I(x) ((struct xpc_instance_s *)(x))
void xpc_service_instance_dispose(xpc_object_t x)
{
	struct xpc_instance_s *i = I(x);
	if (i->q) dispatch_release(i->q);
	free(i->path);
	free(i->cwd);
	if (i->env) xpc_release(i->env);
	if (i->endpoint) xpc_release(i->endpoint);
	if (i->fds) xpc_release(i->fds);
	if (i->request) xpc_release(i->request);
	if (i->finalizer) i->finalizer(i->context);
}
static void configure_check(struct xpc_instance_s *i)
{
	if (!i->configurable) xpc_api_misuse("Attempt to configure non-configurable service instance.");
	if (!i->request) xpc_api_misuse("Attempt to configure a service after it has been run.");
}
XPC_EXPORT int xpc_service_instance_get_type(xpc_object_t i) { return I(i)->type; }
XPC_EXPORT int xpc_service_instance_get_pid(xpc_object_t i) { return I(i)->pid; }
XPC_EXPORT int xpc_service_instance_get_host_pid(xpc_object_t i) { return I(i)->host_pid; }
XPC_EXPORT bool xpc_service_instance_is_configurable(xpc_object_t i) { return I(i)->configurable; }
XPC_EXPORT void *xpc_service_instance_get_context(xpc_object_t i) { return I(i)->context; }
XPC_EXPORT void xpc_service_instance_set_context(xpc_object_t i, void *ctx)
{
	if (I(i)->finalizer) I(i)->finalizer(ctx);	// (libxpc calls the finalizer on the new context when one is set: disassembly)
	I(i)->context = ctx;
}
XPC_EXPORT void xpc_service_instance_set_finalizer_f(xpc_object_t i, void (*f)(void *)) { I(i)->finalizer = f; }
XPC_EXPORT void xpc_service_instance_set_binpref(xpc_object_t i, int v) { I(i)->binpref = v; }
XPC_EXPORT void xpc_service_instance_set_archpref(xpc_object_t i, int v) { I(i)->archpref = v; }
XPC_EXPORT void xpc_service_instance_set_start_suspended(xpc_object_t i) { I(i)->start_suspended = true; }
XPC_EXPORT void xpc_service_instance_set_use_sec_transition_shims(xpc_object_t i) { I(i)->use_sec_transition_shims = true; }
XPC_EXPORT void xpc_service_instance_set_jetsam_properties(xpc_object_t i, int flags, int priority, int memlimit)
{
	I(i)->jetsam_flags = flags;
	I(i)->jetsam_priority = priority;
	if (memlimit == 0) memlimit = -1;
	if (memlimit >= 0 || memlimit == -1) I(i)->jetsam_memlimit = memlimit;
}
XPC_EXPORT void xpc_service_instance_set_path(xpc_object_t x, const char *path) { struct xpc_instance_s *i = I(x); configure_check(i); free(i->path); i->path = strdup(path); }
XPC_EXPORT void xpc_service_instance_set_cwd(xpc_object_t x, const char *path) { struct xpc_instance_s *i = I(x); configure_check(i); free(i->cwd); i->cwd = strdup(path); }
XPC_EXPORT void xpc_service_instance_set_environment(xpc_object_t x, xpc_object_t env)
{
	struct xpc_instance_s *i = I(x);
	configure_check(i);
	xpc_object_t old = i->env;
	i->env = xpc_retain(env);
	if (old) xpc_release(old);
}
XPC_EXPORT void xpc_service_instance_set_endpoint(xpc_object_t x, xpc_object_t e)
{
	struct xpc_instance_s *i = I(x);
	configure_check(i);
	xpc_object_t old = i->endpoint;
	i->endpoint = xpc_retain(e);
	if (old) xpc_release(old);
}
XPC_EXPORT void xpc_service_instance_dup2(xpc_object_t x, int from, int to)
{
	struct xpc_instance_s *i = I(x);
	configure_check(i);
	dispatch_sync(i->q, ^{
		if (!i->fds) i->fds = xpc_array_create_empty();
		xpc_object_t f = xpc_fd_create(from), t = xpc_int64_create(to);
		xpc_array_append_value(i->fds, f);
		xpc_array_append_value(i->fds, t);
		xpc_release(f); xpc_release(t);
	});
}
// libxpc: the settings are put into the request of the instance and sent with the service routine 0x2c1 {the request, ...}; every setting is taken out of the object
XPC_EXPORT void xpc_service_instance_run(xpc_object_t x)
{
	struct xpc_instance_s *i = I(x);
	configure_check(i);
	xpc_object_t d = i->request, reply = NULL;
	if (i->path) { xpc_dictionary_set_string(d, "program", i->path); free(i->path); i->path = NULL; }
	if (i->start_suspended) xpc_dictionary_set_bool(d, "suspended", true);
	if (i->binpref) xpc_dictionary_set_uint64(d, "binpref", (uint64_t)(int64_t)i->binpref);
	if (i->archpref) xpc_dictionary_set_uint64(d, "archpref", (uint64_t)(int64_t)i->archpref);
	if (i->env) { xpc_dictionary_set_value(d, "environment", i->env); xpc_release(i->env); i->env = NULL; }
	if (i->cwd) { xpc_dictionary_set_string(d, "cwd", i->cwd); free(i->cwd); i->cwd = NULL; }
	if (i->fds) { xpc_dictionary_set_value(d, "fds", i->fds); xpc_release(i->fds); i->fds = NULL; }
	if (i->endpoint) {
		extern mach_port_t xpc_endpoint_get_port(xpc_object_t);
		xpc_dictionary_set_mach_send(d, "endpoint", ((struct xpc_port_s *)i->endpoint)->port);
		xpc_release(i->endpoint); i->endpoint = NULL;
	}
	if (i->jetsam_flags) xpc_dictionary_set_int64(d, "jetsam-flags", i->jetsam_flags);
	if (i->jetsam_priority >= 0) xpc_dictionary_set_int64(d, "jetsam-priority", i->jetsam_priority);
	if (i->jetsam_memlimit) xpc_dictionary_set_int64(d, "jetsam-memlimit", i->jetsam_memlimit);
	if (i->use_sec_transition_shims) xpc_dictionary_set_bool(d, "checked-allocations", true);
	int e = _xpc_service_routine(0x2c1, d, &reply);
	if (e) syslog(LOG_ERR, "Could not configure service: %d: %s", e, xpc_strerror(e));
	else xpc_release(reply);
	xpc_release(d);
	i->request = NULL;
}

/* ---- xpc_service_set_attach_handler: launchd tells about every instance that it starts of the service ---- */
#ifndef MPO_CONTEXT_AS_GUARD
#define MPO_CONTEXT_AS_GUARD 0x01
#define MPO_QLIMIT 0x02
#define MPO_INSERT_SEND_RIGHT 0x10
#define MPO_STRICT 0x20
#endif
// libxpc: __xpc_service_attach_cancel: the guarded receive right goes with its guard, the source's reference of the service ends
static void attach_cancel(struct xpc_service_s *s)
{
	if (mach_port_destruct(mach_task_self(), s->aport, -1, (mach_port_context_t)s)) syslog(LOG_ERR, "attach port destruct failed");
	_os_object_release_internal(s);
}
static xpc_object_t service_instance_new(struct xpc_service_s *s, int pid, int host_pid, bool configurable, xpc_object_t request)
{
	struct xpc_instance_s *i = xpc_alloc(XT(service_instance), sizeof *i);
	i->type = s->type;
	i->pid = pid;
	i->host_pid = host_pid;
	i->jetsam_flags = 0;
	i->jetsam_priority = -1;
	i->jetsam_memlimit = 0;
	i->configurable = configurable;
	i->request = request;
	i->q = dispatch_queue_create("com.apple.xpc.service-instance", NULL);
	return (xpc_object_t)i;
}
// libxpc: __xpc_service_attach_event: the message of launchd {error} or {pid, hostpid, configurable}
static void attach_event(struct xpc_service_s *s)
{
	xpc_object_t m = NULL;
	int err = xpc_pipe_receive(s->aport, &m, 0);
	if (!err) err = (int)pear_dictionary_get_int64(m, "error");
	if (err) {
		if (m) xpc_release(m);
		syslog(LOG_ERR, "Could not attach to service: %d: %s", err, xpc_strerror(err));
		return;
	}
	int pid = (int)pear_dictionary_get_int64(m, "pid"), host_pid = (int)pear_dictionary_get_int64(m, "hostpid");
	bool configurable = pear_dictionary_get_bool(m, "configurable");
	if (!s->handle && s->type == 1 && configurable) s->handle = (uint64_t)(int64_t)host_pid;
	xpc_object_t request = NULL;
	if (configurable) {
		request = service_request(s);
		xpc_dictionary_set_int64(request, "pid", pid);
	}
	xpc_object_t inst = service_instance_new(s, pid, host_pid, configurable, request);
	void (^h)(xpc_object_t) = s->ahandler;
	if (h) h(inst);
	xpc_release(inst);
	xpc_release(m);
}
XPC_EXPORT void xpc_service_set_attach_handler(xpc_object_t x, void (^handler)(xpc_object_t))
{
	struct xpc_service_s *s = S(x);
	if (!handler) {
		pthread_mutex_lock(&s->lock);
		void (^old)(xpc_object_t) = s->ahandler;
		s->ahandler = NULL;
		dispatch_source_t src = s->asource;
		pthread_mutex_unlock(&s->lock);
		if (!old) xpc_api_misuse("Attach handler is already NULL.");
		Block_release(old);
		if (src) dispatch_source_cancel(src);
		return;
	}
	pthread_mutex_lock(&s->lock);
	if (!s->aport) {
		mach_port_options_t o = { .flags = MPO_CONTEXT_AS_GUARD | MPO_QLIMIT | MPO_INSERT_SEND_RIGHT | MPO_STRICT, .mpl = { .mpl_qlimit = 6 } };
		mach_port_t port = MACH_PORT_NULL;
		kern_return_t kr = mach_port_construct(mach_task_self(), &o, (mach_port_context_t)s, &port);
		if (kr || !MACH_PORT_VALID(port)) xpc_api_misuse("Kernel bug: Unexpected error from service attach port mach_port_construct()");
		s->aport = port;
		dispatch_source_t src = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_RECV, port, 0, s->q);
		s->asource = src;
		_os_object_retain_internal(s);
		dispatch_set_context(src, s);
		dispatch_source_set_event_handler_f(src, (dispatch_function_t)attach_event);
		dispatch_source_set_cancel_handler_f(src, (dispatch_function_t)attach_cancel);
		dispatch_activate(src);
	}
	pthread_mutex_unlock(&s->lock);
	void (^nh)(xpc_object_t) = Block_copy(handler);
	pthread_mutex_lock(&s->lock);
	bool taken = s->ahandler == NULL;
	if (taken) s->ahandler = nh;
	pthread_mutex_unlock(&s->lock);
	if (!taken) { Block_release(nh); xpc_api_misuse("Attempt to reset attach handler."); }
	xpc_object_t d = service_request(s);
	xpc_dictionary_set_mach_send(d, "port", s->aport);
	mach_port_t once = MACH_PORT_NULL;
	mach_msg_type_name_t how = 0;
	if (!mach_port_extract_right(mach_task_self(), s->aport, MACH_MSG_TYPE_MAKE_SEND_ONCE, &once, &how) && MACH_PORT_VALID(once))
		xpc_dictionary_set_value(d, "service-ctl-reply-port", xpc_mach_send_once_create(once));
	int e = xpc_launchd_routine_async(0x2c0, d, MACH_PORT_NULL);
	if (e) {
		char *desc = xpc_copy_description(x);
		syslog(LOG_ERR, "Could not attach to service: %d: %s:\n%s", e, xpc_strerror(e), desc);
		free(desc);
	}
	xpc_release(d);
}
