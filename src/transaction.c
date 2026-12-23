// SPDX-License-Identifier: BSD-2-Clause
// Transactions: a process with a transaction open must not be ended by launchd.  As Apple's libxpc (decompiled, macOS 26.7.2):
// one counter under a lock; the process is marked dirty (libproc) while the counter is above 0 and transactions are enabled;
// xpc_transaction_exit_clean ends the process as soon as the counter is 0 (at once when it is 0 already); an os_transaction object
// is one count that its last release gives back.  Not done: the launchd routine 0x2cb that tells an XPC service about exit_clean
// (there are no XPC services yet), the SIGTERM handler that Apple installs once a second thread exists.
#include "internal.h"
#include <dlfcn.h>
#include <signal.h>
#include <time.h>
#include <syslog.h>
extern void xpc_dictionary_set_bool(xpc_object_t d, const char *key, bool v);

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int count;
static bool enabled, tracked, exit_clean;

static void set_dirty(bool dirty)
{
	XPC_LOG("transaction: dirty %d\n", dirty);
	static int (*fn)(pid_t, uint32_t);
	if (!fn) fn = (int (*)(pid_t, uint32_t))dlsym(RTLD_DEFAULT, "proc_set_dirty");
	if (fn) fn(getpid(), dirty);
}
static int track_dirty_flags(uint32_t flags)
{
	static int (*fn)(pid_t, uint32_t);
	if (!fn) fn = (int (*)(pid_t, uint32_t))dlsym(RTLD_DEFAULT, "proc_track_dirty");
	return fn ? fn(getpid(), flags) : 0;
}
static void track_dirty(void) { track_dirty_flags(1); }	// PROC_DIRTY_TRACK

// an XPC service (XPC_FLAGS bit 2) tells launchd that it exits when it is clean (service routine 0x2cb {type 6, handle 0, self, yesno}); launchd then ends it
// when its transactions are over (libxpc: _xpc_transaction_exit_clean, _xpc_transaction_interrupt_clean_exit)
extern xpc_object_t xpc_service_create_request(void);
static void service_exit_clean(bool yes)
{
	if (!(xpc_init_flags() & 4)) return;
	xpc_object_t d = xpc_service_create_request(), reply = NULL;
	xpc_dictionary_set_bool(d, "yesno", yes);
	int e = xpc_launchd_routine(0x2cb, d, &reply);
	if (e && e != 0x7c && (yes || e != 0x25)) fprintf(stderr, "libxpc: exit-clean routine: %d\n", e);
	if (reply) xpc_release(reply);
	xpc_release(d);
}
static void begin_locked(void)
{
	int before = count++;
	if (count == 0) xpc_api_misuse("Underflow of transaction count.");
	if (before < 1 && enabled) set_dirty(true);
}
static void end_locked(void)
{
	int before = count--;
	if (before < 1) fprintf(stderr, "BUG IN CLIENT OF libxpc: Underflow of transaction count.\n");	// Apple's process goes on after it (measured)
	if (before == 1 && enabled) {
		set_dirty(false);
		if (exit_clean) _exit(0);
	}
}

XPC_EXPORT void xpc_transaction_begin(void) { XPC_LOG("transaction begin\n"); pthread_mutex_lock(&lock); begin_locked(); pthread_mutex_unlock(&lock); }
XPC_EXPORT void xpc_transaction_end(void) { XPC_LOG("transaction end\n"); pthread_mutex_lock(&lock); end_locked(); pthread_mutex_unlock(&lock); }
XPC_EXPORT void xpc_transactions_enable(void)
{
	XPC_LOG("transactions enable\n");
	pthread_mutex_lock(&lock);
	if (!enabled) {
		if (!tracked) { track_dirty(); tracked = true; }
		enabled = true;
		if (count) set_dirty(true);
	}
	pthread_mutex_unlock(&lock);
}
// xpc_track_activity (decompiled, macOS 26.7.2): once per process: the kernel tracks the dirty state of the process (PROC_DIRTY_TRACK | ALLOW_IDLE_EXIT |
// DEFER, and 0x10 more when bit 13 of XPC_FLAGS is set), transactions are enabled and SIGTERM is ignored (launchd ends the process with the kernel's
// idle exit).  libxpc calls it at load when bit 4 of XPC_FLAGS is set (not done here: the constructor is not written).
XPC_EXPORT void xpc_track_activity(void)
{
	pthread_mutex_lock(&lock);
	if (tracked) { pthread_mutex_unlock(&lock); return; }
	tracked = true;
	pthread_mutex_unlock(&lock);
	const char *f = getenv("XPC_FLAGS");
	long long flags = strtoll(f ? f : "0x0", NULL, 16);
	int r = track_dirty_flags((flags & 0x2000) ? 0x13 : 7);
	if (r & ~0x10) fprintf(stderr, "libxpc: proc_track_dirty failed: %d\n", r);
	xpc_transactions_enable();
	signal(SIGTERM, SIG_IGN);
}
XPC_EXPORT void xpc_transaction_exit_clean(void)
{
	XPC_LOG("transaction exit_clean (count %d)\n", count);
	pthread_mutex_lock(&lock);
	exit_clean = true;
	if (!count) _exit(0);
	service_exit_clean(true);
	pthread_mutex_unlock(&lock);
}
XPC_EXPORT int xpc_transaction_try_exit_clean(void)
{
	pthread_mutex_lock(&lock);
	if (!count) _exit(0);
	pthread_mutex_unlock(&lock);
	return 0;
}
XPC_EXPORT void xpc_transaction_interrupt_clean_exit(void)
{
	pthread_mutex_lock(&lock);
	exit_clean = false;
	service_exit_clean(false);
	pthread_mutex_unlock(&lock);
}

/* ---- os_transaction objects ---- */
struct os_txn { XPC_HEADER; uint64_t timestamp; char *description; void *ra; struct os_txn *prev, *next; };
static struct os_txn *live;	// the os_transaction objects that are alive, for os_transaction_log_active (libxpc: __transaction_snapshot_new_locked)
static int live_count;	// ra: the return address of os_transaction_create (libxpc: os_transaction_get_ra)

XPC_EXPORT xpc_object_t os_transaction_create(const char *description)
{
	struct os_txn *t = xpc_alloc(XT(transaction), sizeof *t);
	t->description = strdup(description ? description : "");
	t->ra = __builtin_return_address(0);
	static uint64_t (*nsec)(int);
	if (!nsec) nsec = (uint64_t (*)(int))dlsym(RTLD_DEFAULT, "clock_gettime_nsec_np");
	if (nsec) t->timestamp = nsec(5);	// CLOCK_MONOTONIC_RAW_APPROX, as Apple's
	else { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); t->timestamp = (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec; }
	pthread_mutex_lock(&lock);
	begin_locked();
	t->next = live;
	if (live) live->prev = t;
	live = t;
	live_count++;
	pthread_mutex_unlock(&lock);
	return (xpc_object_t)t;
}
void xpc_transaction_object_dispose(xpc_object_t o)
{
	struct os_txn *t = (struct os_txn *)o;
	pthread_mutex_lock(&lock);
	if (t->prev) t->prev->next = t->next; else if (live == t) live = t->next;
	if (t->next) t->next->prev = t->prev;
	live_count--;
	pthread_mutex_unlock(&lock);
	free(((struct os_txn *)o)->description);
	xpc_transaction_end();
}
XPC_EXPORT const char *os_transaction_get_description(xpc_object_t t) { return ((struct os_txn *)t)->description; }
XPC_EXPORT char *os_transaction_copy_description(xpc_object_t t) { return strdup(((struct os_txn *)t)->description); }
XPC_EXPORT uint64_t os_transaction_get_timestamp(xpc_object_t t) { return ((struct os_txn *)t)->timestamp; }
XPC_EXPORT int os_transaction_needs_more_time(void) { return 0; }
XPC_EXPORT void *os_transaction_get_ra(xpc_object_t t) { return ((struct os_txn *)t)->ra; }

/* ---- vproc: the old names, decompiled: a vproc transaction is an XPC one; the "handle" is the address of the function ---- */
XPC_EXPORT void *vproc_transaction_begin(void *vproc) { (void)vproc; xpc_transaction_begin(); return (void *)vproc_transaction_begin; }
XPC_EXPORT void vproc_transaction_end(void *vproc, void *handle) { (void)vproc; (void)handle; xpc_transaction_end(); }
XPC_EXPORT void *vproc_standby_begin(void *vproc) { (void)vproc; return (void *)vproc_standby_begin; }
XPC_EXPORT void vproc_standby_end(void *vproc, void *handle) { (void)vproc; (void)handle; }
extern struct xpc_bool_s _xpc_bool_false;
XPC_EXPORT void *vproc_retain(void *vproc) { (void)vproc; return &_xpc_bool_false; }	// (Apple's library returns the object false)
XPC_EXPORT void vproc_release(void *vproc) { (void)vproc; }

// libxpc: __vproc_transaction_try_exit: the process ends when no transaction is open
XPC_EXPORT void _vproc_transaction_try_exit(void)
{
	pthread_mutex_lock(&lock);
	if (count == 0) _exit(0);
	pthread_mutex_unlock(&lock);
}

// libxpc: os_transaction_log_active(reason): the transactions that are still open go to the log: "Remaining transactions <reason>: <n> (<a> os_transaction +
// <b> xpc_transaction_begin)" (", list follows" when there are os_transaction objects) and one line "os_transaction: '<description>', created <s> sec ago" for each
// of them.  Apple writes with os_log (category of libxpc); the log of this library is syslog, as everywhere in it
XPC_EXPORT void os_transaction_log_active(const char *reason)
{
	pthread_mutex_lock(&lock);
	int os = live_count, xpc = count - live_count;
	size_t n = (size_t)os;
	char **desc = calloc(n + 1, sizeof *desc);
	uint64_t *age = calloc(n + 1, sizeof *age);
	static uint64_t (*nsec)(int);
	if (!nsec) nsec = (uint64_t (*)(int))dlsym(RTLD_DEFAULT, "clock_gettime_nsec_np");
	uint64_t now = 0;
	if (nsec) now = nsec(5); else { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); now = (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec; }
	size_t i = 0;
	for (struct os_txn *t = live; t && i < n; t = t->next, i++) { desc[i] = strdup(t->description); age[i] = (now - t->timestamp) / 1000000000; }
	pthread_mutex_unlock(&lock);
	syslog(LOG_NOTICE, "Remaining transactions %s: %d (%d os_transaction + %d xpc_transaction_begin)%s", reason, os + xpc, os, xpc, os ? ", list follows" : "");
	for (i = 0; i < n; i++) { syslog(LOG_NOTICE, "os_transaction: '%s', created %llu sec ago", desc[i], (unsigned long long)age[i]); free(desc[i]); }
	free(desc); free(age);
}
