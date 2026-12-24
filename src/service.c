// SPDX-License-Identifier: BSD-2-Clause
// XPC services (libxpc: xpc_main, xpc_handle_service, the pid domain of a process, xpc_add_bundle): decompiled from Apple's libxpc 3102.160.5 and measured on
// macOS 26.7.2 (lldb on mach_msg2_internal of a client; a service bundle started by launchd; test/service_test.sh).
//
// A process that uses services first makes its "pid domain" at launchd (libxpc: __xpc_uncork_domain, at the first look-up of a service):
//   0x322 {type 5, handle pid, paths {frameworks of the system: 2}, environment {HOME, PATH, TMPDIR, ... and the variables __XPC_*}, origin: path of the bundle of the
//          executable}, then 0x320 {type 5, handle pid, paths {the other images that are no dylibs, the executable included: 2}}, then 0x323 {type 5, handle pid}.
// A client that asks for a service of its bundle (xpc_connection_create(name)) looks it up with 0x324 {type 5, handle pid, flags 0, name, lookup-handle 0}.
// launchd starts the service (XPC_SERVICE_NAME in its environment, XPC_FLAGS bit 0); the service asks launchd who it is (service routine 0x2ce {type 6, self}: {identifier,
// xpcservice-dict}), checks in as a listener (0x325 {type 6, handle 0, flags 0, name}) and answers the clients that connect.
#include "internal.h"
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <syslog.h>
#include <errno.h>
#include <objc/runtime.h>
#include <objc/message.h>

extern char **environ;
extern int *_NSGetArgc(void);
extern char ***_NSGetArgv(void);
extern xpc_object_t xpc_bundle_create(const char *path, int flags);
extern xpc_object_t xpc_bundle_create_main(void);
extern xpc_object_t xpc_bundle_get_info_dictionary(xpc_object_t b);
extern uintptr_t xpc_bundle_get_property(xpc_object_t b, int property);
extern xpc_object_t xpc_dictionary_create_empty(void);
extern xpc_object_t xpc_array_create_empty(void);
extern bool pear_dictionary_get_bool(xpc_object_t d, const char *key);
extern void xpc_dictionary_set_bool(xpc_object_t d, const char *key, bool v);
extern xpc_object_t xpc_array_get_value(xpc_object_t a, size_t i);
extern size_t xpc_array_get_count(xpc_object_t a);
extern size_t xpc_dictionary_get_count(xpc_object_t d);
extern bool pear_dictionary_apply(xpc_object_t o, bool (^f)(const char *, xpc_object_t));
extern void xpc_dictionary_set_value(xpc_object_t d, const char *key, xpc_object_t v);
extern void xpc_transactions_enable(void);
extern void xpc_track_activity(void);
extern void xpc_connection_activate_internal(xpc_connection_t c);
extern void xpc_connection_set_event_handler(xpc_connection_t c, void (^h)(xpc_object_t));

typedef void (*handler_t)(xpc_object_t);	// xpc_connection_handler_t of <xpc/xpc.h> is a function pointer

/* ---- the state libxpc makes at load (_libxpc_initializer): XPC_FLAGS ---- */
static uint64_t init_flags;
static bool is_service_flag;		// XPC_FLAGS bit 0: launchd started the process as a job
static xpc_object_t initial_images;	// {path: 2} of the images that were loaded before the pid domain was made
static xpc_object_t environment;	// the variables that launchd gets: HOME, PATH, TMPDIR, ... and __XPC_*
static pthread_mutex_t dom_lock = PTHREAD_MUTEX_INITIALIZER;
static bool dom_corked = true, dom_init_done;
static xpc_object_t pending_images;	// images loaded after the init, waiting for the uncork

uint64_t xpc_init_flags(void) { return init_flags; }
// libxpc: __xpc_services_unavailable: XPC_NULL_BOOTSTRAP=1 (flag 2) or a launchd job with the flag 0x80
bool xpc_services_unavailable(void) { return (init_flags & 2) != 0; }

static const char *const interesting_env[] = { "HOME", "PATH", "TMPDIR", "__CF_USER_TEXT_ENCODING", "CFFIXED_USER_HOME", "SSH_AUTH_SOCK", "LANG" };
static bool has_prefix(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
static bool has_suffix(const char *s, const char *x) { size_t a = strlen(s), b = strlen(x); return a >= b && !strcmp(s + a - b, x); }

static void collect_environment(void)	// libxpc: __xpc_collect_environment
{
	xpc_object_t d = xpc_dictionary_create_empty();
	for (size_t i = 0; i < sizeof interesting_env / sizeof *interesting_env; i++) {
		const char *v = getenv(interesting_env[i]);
		if (v) xpc_dictionary_set_string(d, interesting_env[i], v);
	}
	for (char **e = environ; e && *e; e++) {	// __xpc_envdict_putenv: "__XPC_NAME=value" is {NAME: value}, the name cut at 0x7f characters
		if (!has_prefix(*e, "__XPC_")) continue;
		const char *eq = strchr(*e, '=');
		if (!eq) continue;
		char name[0x80];
		size_t n = (size_t)(eq - (*e + 6)); if (n > sizeof name - 1) n = sizeof name - 1;
		memcpy(name, *e + 6, n); name[n] = 0;
		xpc_dictionary_set_string(d, name, eq + 1);
	}
	environment = d;
}

// the 0x320 request of a dictionary of paths (libxpc: __xpc_bootstrap_services)
static int bootstrap_services(xpc_object_t paths)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 5);
	xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid());
	xpc_dictionary_set_value(d, "paths", paths);
	int e = xpc_launchd_routine(0x320, d, &reply);
	xpc_release(d);
	if (reply) xpc_release(reply);
	return e;
}

// libxpc: __xpc_dyld_image_callback, called by dyld for every image that is or will be loaded: the images that are no libraries (no /usr/lib, /usr/local/lib, no .dylib)
// are the places where bundles with services can be
static void image_callback(const struct mach_header *mh, intptr_t slide)
{
	(void)slide;
	Dl_info info;
	if (!dladdr(mh, &info) || !info.dli_fname) return;
	const char *path = info.dli_fname;
	if (has_prefix(path, "/usr/lib") || has_prefix(path, "/usr/local/lib") || has_suffix(path, ".dylib")) return;
	XPC_LOG("image %s (init done %d)\n", path, dom_init_done);
	pthread_mutex_lock(&dom_lock);
	if (!dom_init_done) {
		if (!initial_images) initial_images = xpc_dictionary_create_empty();
		xpc_dictionary_set_uint64(initial_images, path, 2);
	} else if (!xpc_services_unavailable()) {
		xpc_object_t d = xpc_dictionary_create_empty();
		xpc_dictionary_set_uint64(d, path, 2);
		if (!dom_corked) bootstrap_services(d);
		else {
			if (!pending_images) pending_images = xpc_array_create_empty();
			xpc_array_append_value(pending_images, d);
		}
		xpc_release(d);
	}
	pthread_mutex_unlock(&dom_lock);
}

// libxpc: __xpc_init_pid_domain + __xpc_uncork_pid_domain_locked
static void uncork_locked(void)
{
	if (!dom_corked) return;
	dom_corked = false;
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 5);
	xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid());
	xpc_object_t sys = xpc_dictionary_create_empty(), rest = xpc_dictionary_create_empty();
	dom_init_done = true;
	if (initial_images) {
		pear_dictionary_apply(initial_images, ^bool(const char *path, xpc_object_t v) {
			(void)v;
			xpc_dictionary_set_uint64(has_prefix(path, "/System/Library/Frameworks/") || has_prefix(path, "/System/Library/PrivateFrameworks/") ? sys : rest, path, 2);
			return true;
		});
		xpc_release(initial_images);
		initial_images = NULL;
	}
	xpc_dictionary_set_value(d, "paths", sys);
	if (environment) xpc_dictionary_set_value(d, "environment", environment);
	xpc_object_t own = xpc_bundle_create_main();
	const char *origin = (const char *)xpc_bundle_get_property(own, 2);
	if (origin) xpc_dictionary_set_string(d, "origin", origin);
	xpc_release(own);
	if (!xpc_services_unavailable()) {
		int e = xpc_launchd_routine(0x322, d, &reply);
		XPC_LOG("pid domain: 0x322 %d\n", e);
		if (reply) xpc_release(reply);
		reply = NULL;
		if (xpc_dictionary_get_count(rest)) bootstrap_services(rest);
		if (pending_images) {
			for (size_t i = 0; i < xpc_array_get_count(pending_images); i++) bootstrap_services(xpc_array_get_value(pending_images, i));
			xpc_release(pending_images);
			pending_images = NULL;
		}
		xpc_object_t u = xpc_dictionary_create_empty();
		xpc_dictionary_set_uint64(u, "type", 5);
		xpc_dictionary_set_uint64(u, "handle", (uint64_t)getpid());
		xpc_launchd_routine(0x323, u, &reply);
		xpc_release(u);
		if (reply) xpc_release(reply);
	}
	xpc_release(sys);
	xpc_release(rest);
	xpc_release(d);
}
void xpc_uncork_domain(void)
{
	pthread_mutex_lock(&dom_lock);
	uncork_locked();
	pthread_mutex_unlock(&dom_lock);
}

// libxpc: _libxpc_initializer after the bootstrap port: XPC_FLAGS, the environment, the image callback, transactions
void xpc_service_init(void)
{
	const char *f = getenv("XPC_FLAGS");
	init_flags = (uint64_t)strtoll(f ? f : "0x0", NULL, 16);
	const char *nb = getenv("XPC_NULL_BOOTSTRAP");
	if (nb && nb[0] == '1' && !nb[1]) init_flags |= 2;
	const char *su = getenv("XPC_SERVICES_UNAVAILABLE");
	if (su && su[0] == '1' && !su[1]) init_flags |= 0x80;
	is_service_flag = (init_flags & 1) != 0;
	collect_environment();
	_dyld_register_func_for_add_image(image_callback);
	if (init_flags & 0x10) xpc_track_activity();
	else if (init_flags & 8) xpc_transactions_enable();
}

/* ---- xpc_add_bundle and friends ---- */
// libxpc: xpc_add_bundle(path, flags): the services of the bundle at path (an application, a framework) join the pid domain; the error 0x24 and 0x7c (the bundle is known) are fine
XPC_EXPORT void xpc_add_bundle(const char *path, uint64_t flags)
{
	xpc_uncork_domain();
	xpc_object_t paths = xpc_dictionary_create_empty();
	xpc_dictionary_set_uint64(paths, path, ((flags & 2) << 11) + 1);
	int e = bootstrap_services(paths);
	xpc_release(paths);
	if (e && e != 0x24 && e != 0x7c) syslog(LOG_ERR, "xpc_add_bundle: could not add bundle %s: %d: %s", path, e, xpc_strerror(e));
}
// libxpc: the same with a light weight code requirement: 0x320 {type 5, handle pid, paths, lwcr}; the answer is {bootstrap-error}
XPC_EXPORT int xpc_add_bundle_with_lwcr(const char *path, uint64_t flags, xpc_object_t lwcr)
{
	xpc_uncork_domain();
	xpc_object_t paths = xpc_dictionary_create_empty(), d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(paths, path, ((flags & 2) << 11) + 1);
	xpc_dictionary_set_uint64(d, "type", 5);
	xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid());
	xpc_dictionary_set_value(d, "paths", paths);
	xpc_dictionary_set_value(d, "lwcr", lwcr);
	int e = xpc_launchd_routine(0x320, d, &reply);
	xpc_release(d);
	if (!e && reply) e = (int)pear_dictionary_get_int64(reply, "bootstrap-error");
	if (reply) xpc_release(reply);
	xpc_release(paths);
	return e == 0x7c || e == 0x24 ? 0 : e;
}
// libxpc: a domain object {pid}: the services of other processes' bundles (a launchd job extends the domain of a pid)
XPC_EXPORT void xpc_add_bundles_for_domain(xpc_object_t domain, xpc_object_t paths)
{
	xpc_uncork_domain();
	int64_t pid = pear_dictionary_get_int64(domain, "pid");
	if (!pid) xpc_api_misuse("Bogus domain object.");
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 5);
	xpc_dictionary_set_uint64(d, "handle", (uint64_t)pid);
	xpc_dictionary_set_value(d, "paths", paths);
	int e = xpc_launchd_routine(0x320, d, &reply);
	if (e) syslog(LOG_ERR, "Failed to extend PID domain: %d: %s", e, xpc_strerror(e));
	if (reply) xpc_release(reply);
	xpc_release(d);
}
XPC_EXPORT void xpc_init_services(void) { xpc_uncork_domain(); }

/* ---- the process of a service ---- */
static pthread_once_t fetch_once = PTHREAD_ONCE_INIT;
static char *svc_identifier;
static xpc_object_t svc_dict;
static char *svc_error;

// libxpc: __fetch_xpcservice_info: service routine 0x2ce {type 6, self}: {identifier, xpcservice-dict}
static void fetch_info(void)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 6);
	xpc_dictionary_set_bool(d, "self", true);
	int e = xpc_launchd_routine(0x2ce, d, &reply);
	xpc_release(d);
	if (e) { svc_error = strdup(xpc_strerror(e)); return; }
	const char *id = pear_dictionary_get_string(reply, "identifier");
	svc_identifier = id ? strdup(id) : NULL;
	xpc_object_t v = xpc_dictionary_get_value(reply, "xpcservice-dict");
	svc_dict = v ? xpc_retain(v) : NULL;
	xpc_release(reply);
}
// Apple stops the process with a message in the crash report ("Configuration error: ..."); the text goes to stderr here
static void config_error(const char *what) __attribute__((noreturn));
static void config_error(const char *what)
{
	fprintf(stderr, "%s\n", what);
	abort();
}
// libxpc: __xpc_copy_xpcservice_dictionary
static xpc_object_t copy_xpcservice_dictionary(void)
{
	pthread_once(&fetch_once, fetch_info);
	if (svc_dict) return xpc_retain(svc_dict);
	if (is_service_flag) {
		char b[300];
		snprintf(b, sizeof b, "Couldn't retrieve XPCService dictionary from service bundle. Cause: %s", svc_error ? svc_error : "");
		config_error(b);
	}
	fwrite("An XPC Service cannot be run directly.\n", 1, 39, stderr);
	abort();
}
XPC_EXPORT bool xpc_is_xpcservice(void)
{
	if (!is_service_flag) return false;
	pthread_once(&fetch_once, fetch_info);
	return svc_identifier != NULL;
}

// libxpc: __xpc_connection_create_service_listener(subservice, queue)
static xpc_connection_t create_service_listener(const char *sub, dispatch_queue_t q)
{
	xpc_object_t dict = copy_xpcservice_dictionary();
	if (!dict || xpc_get_type(dict) != XT(dictionary)) config_error("Configuration error: XPCService is not a dictionary.");
	pthread_once(&fetch_once, fetch_info);
	if (!svc_identifier) config_error("Configuration error: Couldn't retrieve XPCService identifier from service bundle.");
	char *name = strdup(svc_identifier);
	char *full = NULL;
	if (sub) {
		xpc_object_t add = xpc_dictionary_get_value(dict, "_AdditionalSubServices");
		if (!add || xpc_get_type(add) != XT(dictionary)) config_error("Configuration error: Bundle XPCService dictionary does not declare additional subservices.");
		xpc_object_t e = xpc_dictionary_get_value(add, sub);
		if (!e || xpc_get_type(e) != XT(dictionary)) {
			if (e == xpc_null_create()) config_error("Configuration error: Specified subservice is disabled.");
			config_error("Configuration error: Bundle XPCService dictionary does not declare specified subservice.");
		}
		asprintf(&full, "%s.%s", name, sub);
	}
	xpc_connection_t c = xpc_connection_create_internal_listener(full ? full : name, q);
	xpc_release(dict);
	free(full);
	free(name);
	return c;
}

static pthread_mutex_t lst_lock = PTHREAD_MUTEX_INITIALIZER;
static bool listeners_started;
static xpc_object_t main_listener, other_listeners;

// libxpc: __xpc_register_service_listener_with_handler(listener, handler, is_main, started_by_caller)
static void register_listener(xpc_connection_t c, handler_t handler, bool is_main, bool start_later)
{
	if (handler) {
		xpc_connection_set_event_handler(c, ^(xpc_object_t ev) {
			if (xpc_get_type(ev) != XT(connection)) {
				char *s = xpc_copy_description(ev);
				syslog(LOG_ERR, "Bogus event received by listener connection:\n%s", s);
				free(s);
				return;
			}
			handler(ev);
		});
	}
	pthread_mutex_lock(&lst_lock);
	if (start_later && listeners_started) { pthread_mutex_unlock(&lst_lock); xpc_api_misuse("must be called before _xpc_start_listeners"); }
	if (is_main) {
		if (main_listener) config_error("Configuration error: Already have a main service listener.");
		main_listener = xpc_retain(c);
	} else {
		if (!other_listeners) other_listeners = xpc_array_create_empty();
		xpc_array_append_value(other_listeners, c);
	}
	if (!start_later) {
		xpc_retain(c);
		dispatch_async(dispatch_get_global_queue(0, 0), ^{ xpc_connection_activate_internal(c); xpc_release(c); });
	}
	pthread_mutex_unlock(&lst_lock);
}

// libxpc: __xpc_start_listeners: the main listener and the others are activated once
static void start_listeners(void)
{
	pthread_mutex_lock(&lst_lock);
	if (listeners_started) { pthread_mutex_unlock(&lst_lock); xpc_api_misuse("_xpc_start_listeners may only be called once"); }
	listeners_started = true;
	xpc_object_t all = xpc_array_create_empty();
	for (size_t i = 0; other_listeners && i < xpc_array_get_count(other_listeners); i++) xpc_array_append_value(all, xpc_array_get_value(other_listeners, i));
	if (main_listener) xpc_array_append_value(all, main_listener);
	dispatch_async(dispatch_get_global_queue(0, 0), ^{
		for (size_t i = 0; i < xpc_array_get_count(all); i++) xpc_connection_activate_internal(xpc_array_get_value(all, i));
		xpc_release(all);
	});
	pthread_mutex_unlock(&lst_lock);
}

// libxpc: __get_autorelease_pool
static id make_pool(void)
{
	Class c = objc_getClass("NSAutoreleasePool");
	if (!c) config_error("Configuration error: NSAutoreleasePool does not exist.");
	return ((id (*)(id, SEL))objc_msgSend)(((id (*)(id, SEL))objc_msgSend)((id)c, sel_registerName("alloc")), sel_registerName("init"));
}
static id ns_string_for_key(xpc_object_t d, const char *key)
{
	const char *s = pear_dictionary_get_string(d, key);
	Class c = objc_getClass("NSString");
	if (!s || !c) return NULL;
	return ((id (*)(id, SEL, const char *))objc_msgSend)((id)c, sel_registerName("stringWithUTF8String:"), s);
}

// libxpc: __xpc_objc_main: the sandbox and the run loop the service asked for; it does not return
static void objc_main(xpc_object_t dict)
{
	if (!dict || xpc_get_type(dict) != XT(dictionary)) config_error("Configuration error: Invalid XPCService dictionary.");
	xpc_retain(dict);
	const char *profile = pear_dictionary_get_string(dict, "_SandboxProfile");
	if (profile) {	// the sandbox calls exist on macOS only
		bool omit = pear_dictionary_get_bool(dict, "_OmitSandboxParameters");
		int (*sbx_check)(pid_t, const char *, int, ...) = dlsym(RTLD_DEFAULT, "sandbox_check");
		int (*sbx_init)(const char *, uint64_t, char **) = dlsym(RTLD_DEFAULT, "sandbox_init");
		if (omit && sbx_check && !sbx_check(getpid(), NULL, 0)) config_error("Configuration error: XPC service requested sandbox, but is not sandboxed!");
		if (!omit && sbx_init) {
			xpc_object_t b = xpc_bundle_create_main();
			extern char *xpc_bundle_copy_resource_path(xpc_object_t, const char *, const char *);
			char *path = xpc_bundle_copy_resource_path(b, profile, "sb");
			xpc_release(b);
			if (!path) config_error("Configuration error: Service specifies a sandbox but does not have any Resources.");
			char *err = NULL;
			if (sbx_init(path, 1, &err)) {
				char m[160];
				snprintf(m, sizeof m, "Could not enter sandbox %s: %s", path, err ? err : "");
				config_error(m);
			}
			free(path);
		}
	}
	const char *type = pear_dictionary_get_string(dict, "RunLoopType");
	if (!type) type = "dispatch_main";
	if (!strcmp(type, "_UIApplicationMain")) {
		id pool = make_pool();
		id cls = ns_string_for_key(dict, "_UIApplicationClass"), del = ns_string_for_key(dict, "_UIApplicationDelegateClass");
		xpc_release(dict);
		void *h = dlopen("/System/iOSSupport/System/Library/Frameworks/UIKit.framework/UIKit", RTLD_LAZY);
		if (!h) config_error("Configuration error: UIKit does not exist.");
		int (*uimain)(int, char **, id, id) = dlsym(h, "UIApplicationMain");
		if (!uimain) config_error("Configuration error: Service specifies UIApplicationMain() for run loop but does not have symbol UIApplicationMain.");
		(void)pool;
		uimain(*_NSGetArgc(), *_NSGetArgv(), cls, del);
		config_error("Bug in libxpc: _xpc_objc_uimain() is not supposed to return");
	}
	if (!strcmp(type, "_NSApplicationMain")) {
		xpc_release(dict);
		void *h = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_LAZY);
		if (!h) config_error("Configuration error: AppKit does not exist.");
		int (*appmain)(int, char **) = dlsym(h, "NSApplicationMain");
		if (!appmain) config_error("Configuration error: Service specifies NSApplicationMain() for run loop but does not have symbol NSApplicationMain.");
		make_pool();
		appmain(*_NSGetArgc(), *_NSGetArgv());
		config_error("Bug in libxpc: _xpc_objc_main() is not supposed to return");
	}
	if (!strcmp(type, "NSRunLoop") || !strcmp(type, "_WebKit")) {
		xpc_release(dict);
		make_pool();
		Class c = objc_getClass("NSRunLoop");
		if (!c) config_error("Configuration error: Service specifies NSRunLoop for run loop but does not have class NSRunLoop.");
		id rl = ((id (*)(id, SEL))objc_msgSend)((id)c, sel_registerName("currentRunLoop"));
		((void (*)(id, SEL))objc_msgSend)(rl, sel_registerName("run"));
		config_error("Bug in libxpc: _xpc_objc_main() is not supposed to return");
	}
	if (!strcmp(type, "dispatch_main")) {
		xpc_release(dict);
		dispatch_main();
	}
	config_error("Configuration error: Service specifies unknown RunLoopType.");
}

// libxpc: __xpc_main
static void service_main(void)
{
	xpc_object_t dict = copy_xpcservice_dictionary();
	if (xpc_get_type(dict) != XT(dictionary)) config_error("Configuration error: XPCService is not a dictionary.");
	bool role = pear_dictionary_get_bool(dict, "_RoleAccount");
	xpc_object_t allowed = xpc_dictionary_get_value(dict, "_AllowedClients");
	bool has_allowed = allowed && xpc_get_type(allowed) == XT(array);
	if (role && !has_allowed) config_error("Configuration error: RoleAccount service does not have an AllowedClients array.");
	if (role || has_allowed) dlopen("/System/Library/PrivateFrameworks/XPCSupport.framework/XPCSupport", RTLD_LAZY);
	start_listeners();
	objc_main(dict);
}

// libxpc: _xpc_bs_main (BoardServices): what xpc_main does once the main listener is there: the XPCService dictionary of the bundle, the listeners, the run loop
XPC_EXPORT void xpc_bs_main(void)
{
	service_main();
	abort();
}
XPC_EXPORT void xpc_main(handler_t handler)
{
	xpc_connection_t l = create_service_listener(NULL, NULL);
	register_listener(l, handler, true, true);
	xpc_release(l);
	service_main();
	abort();
}
// libxpc: a service of the main bundle that is not the one of this process: Info.plist -> XPCService -> _AdditionalServices -> name
XPC_EXPORT void xpc_handle_service(const char *name, handler_t handler, void *evaluator)
{
	if (evaluator) xpc_api_misuse("The evaluator doesn't do anything. Pass NULL.");
	xpc_object_t b = xpc_bundle_create_main();
	xpc_object_t info = xpc_bundle_get_info_dictionary(b);
	if (!info) config_error("Configuration error: Bundle has no Info.plist");
	xpc_object_t svc = xpc_dictionary_get_value(info, "XPCService");
	if (!svc || xpc_get_type(svc) != XT(dictionary)) config_error("Configuration error: Bundle Info.plist has no XPCService dictionary.");
	xpc_object_t add = xpc_dictionary_get_value(svc, "_AdditionalServices");
	if (!add || xpc_get_type(add) != XT(dictionary)) config_error("Configuration error: Bundle XPCService dictionary does not declare additional services.");
	xpc_object_t e = xpc_dictionary_get_value(add, name);
	if (!e || xpc_get_type(e) != XT(dictionary)) {
		if (e == xpc_null_create()) config_error("Configuration error: Specified service name is disabled.");
		config_error("Configuration error: Bundle XPCService dictionary does not declare specified service name.");
	}
	xpc_connection_t l = xpc_connection_create_internal_listener(name, NULL);
	register_listener(l, handler, false, false);
	xpc_release(l);
	xpc_release(b);
}
XPC_EXPORT void xpc_handle_subservice(const char *sub, handler_t handler)
{
	xpc_connection_t l = create_service_listener(sub, NULL);
	register_listener(l, handler, false, false);
	xpc_release(l);
}

/* ---- service routines of launchd ---- */
// libxpc: __service_create_request: {type 6, handle 0, self}
xpc_object_t xpc_service_create_request(void)
{
	xpc_object_t d = xpc_dictionary_create_empty();
	xpc_dictionary_set_uint64(d, "type", 6);
	xpc_dictionary_set_uint64(d, "handle", 0);
	xpc_dictionary_set_bool(d, "self", true);
	return d;
}
// libxpc: xpc_get_service_name_from_pid: service routine 0x2d5 {pid}: {service-name}
XPC_EXPORT char *xpc_get_service_name_from_pid(pid_t pid)
{
	if (!pid) return NULL;
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_int64(d, "pid", pid);
	int e = xpc_launchd_routine(0x2d5, d, &reply);
	xpc_release(d);
	if (e) return NULL;
	const char *n = pear_dictionary_get_string(reply, "service-name");
	char *r = n ? strdup(n) : NULL;
	xpc_release(reply);
	return r;
}

// libxpc: xpc_copy_bootstrap: service routine 0x2c7 {type 5, handle pid, self}: {bootstrap: dictionary, creator: data (an audit token)}; the dictionary is copied
// with the token of the creator (__xpc_dictionary_create_bootstrap_copy); an error is logged (os_assumes) and answers NULL
XPC_EXPORT xpc_object_t xpc_copy_bootstrap(void)
{
	xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
	xpc_dictionary_set_uint64(d, "type", 5);
	xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid());
	xpc_dictionary_set_bool(d, "self", true);
	int e = xpc_launchd_routine(0x2c7, d, &reply);
	xpc_release(d);
	if (e) { XPC_LOG("xpc_copy_bootstrap: %d\n", e); return NULL; }
	xpc_object_t b = xpc_dictionary_get_value(reply, "bootstrap");
	size_t n = 0;
	extern const void *pear_dictionary_get_data(xpc_object_t, const char *, size_t *);
	const void *creator = pear_dictionary_get_data(reply, "creator", &n);
	if (n != sizeof(audit_token_t)) xpc_api_misuse("Bug in libxpc: Invalid audit token in bootstrap dictionary");
	xpc_object_t copy = b ? xpc_copy(b) : xpc_dictionary_create_empty();
	if (copy && copy->isa == XT(dictionary)) {
		memcpy(&((struct xpc_dict_s *)copy)->token, creator, n);
		((struct xpc_dict_s *)copy)->has_token = true;
	}
	xpc_release(reply);
	return copy;
}
// libxpc: xpc_connection_set_bootstrap(connection, dictionary): sent in the background, service routine 0x2c6 {type 5, handle pid, name: the label of the connection, bootstrap}
XPC_EXPORT void xpc_connection_set_bootstrap(xpc_connection_t c, xpc_object_t bootstrap)
{
	xpc_retain(c);
	xpc_retain(bootstrap);
	dispatch_async(dispatch_get_global_queue(0, 0), ^{
		xpc_object_t d = xpc_dictionary_create_empty(), reply = NULL;
		xpc_dictionary_set_uint64(d, "type", 5);
		xpc_dictionary_set_uint64(d, "handle", (uint64_t)getpid());
		const char *label = xpc_connection_pretty_name(c);
		xpc_dictionary_set_string(d, "name", label);
		xpc_dictionary_set_value(d, "bootstrap", bootstrap);
		int e = xpc_launchd_routine(0x2c6, d, &reply);
		if (e) XPC_LOG("xpc_connection_set_bootstrap: %d\n", e);
		if (reply) xpc_release(reply);
		xpc_release(d);
		xpc_release(c);
		xpc_release(bootstrap);
	});
}

// libxpc: xpc_connection_create_bs_service_listener(subservice): a listener of the service (or of its sub service) that is registered without a handler; the caller sets
// the handler and activates it (the main listener when no subservice is given)
XPC_EXPORT xpc_connection_t xpc_connection_create_bs_service_listener(const char *sub)
{
	xpc_connection_t l = create_service_listener(sub, NULL);
	register_listener(l, NULL, sub == NULL, true);
	return l;
}
