// SPDX-License-Identifier: BSD-2-Clause
// The initializer that libSystem calls, the fork hooks, transactions.
#include "internal.h"
#include <stdatomic.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

extern mach_port_t bootstrap_port;

// The global data of libxpc is slot 1 of libplatform's os_alloc_once table (OS_ALLOC_ONCE_KEY_LIBXPC), 0xd8 bytes, with the pipe to launchd at offset 0x18
// (Apple's __libxpc_initializer and __xpc_interface_routine).  Other libraries of the cache read that pipe from the table and call _xpc_pipe_interface_routine
// with it, so it has to be there: without it they pass NULL (openAndSavePanelService died in the routine, request 0x32b).
struct os_alloc_once_s { long once; void *ptr; };
extern struct os_alloc_once_s _os_alloc_once_table[];
extern void *_os_alloc_once(struct os_alloc_once_s *slot, size_t size, void (*init)(void *));
struct xpc_global_data { uint64_t unused0[3]; xpc_pipe_t bootstrap_pipe; uint8_t unused1[0xd8 - 0x20]; };

extern xpc_pipe_t xpc_pipe_create_from_port(mach_port_t port, uint64_t flags);

static void set_bootstrap_pipe(void)
{
	struct xpc_global_data *g = _os_alloc_once(&_os_alloc_once_table[1], sizeof *g, NULL);
	g->bootstrap_pipe = xpc_pipe_create_from_port(bootstrap_port, 0);
}

extern void xpc_service_init(void);
XPC_EXPORT void _libxpc_initializer(void)
{
	if (!MACH_PORT_VALID(bootstrap_port)) task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &bootstrap_port);
	set_bootstrap_pipe();
	xpc_service_init();
}
XPC_EXPORT void xpc_atfork_prepare(void) {}
XPC_EXPORT void xpc_atfork_parent(void) {}
XPC_EXPORT void xpc_atfork_child(void)
{
	task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &bootstrap_port);
	set_bootstrap_pipe();	// the send right of the parent's pipe is not the child's
}

// A name of Apple's libxpc that this library does not implement answers 0 (tools/stubs.sh).  PEAR_XPC_TRACE=1 says so on stderr at every call;
// PEAR_XPC_STUBLOG=file appends one line "first<TAB>pid<TAB>program<TAB>name" at the first call of each stub in a process, and at the exit of the process one line
// "count<TAB>pid<TAB>program<TAB>name<TAB>calls" per stub that was called (a process that is killed leaves the first lines only).  Used to find out which stubs real
// programs hit (docs/development/LIBXPC.md).
#define STUB_SLOTS 1024
static struct { _Atomic(const char *) name; atomic_ulong calls; } stub_slots[STUB_SLOTS];
static atomic_int stub_log_fd = -2;

static int stub_log_open(void)
{
	int fd = atomic_load(&stub_log_fd);
	if (fd != -2) return fd;
	const char *path = getenv("PEAR_XPC_STUBLOG");
	int n = path ? open(path, O_WRONLY | O_APPEND | O_CREAT, 0666) : -1;
	int expect = -2;
	if (!atomic_compare_exchange_strong(&stub_log_fd, &expect, n)) { if (n >= 0) close(n); return expect; }
	return n;
}

static void stub_log_line(const char *kind, const char *name, unsigned long calls)
{
	int fd = stub_log_open();
	if (fd < 0) return;
	char line[512];
	int len = calls ? snprintf(line, sizeof line, "%s\t%d\t%s\t%s\t%lu\n", kind, getpid(), getprogname(), name, calls)
	                : snprintf(line, sizeof line, "%s\t%d\t%s\t%s\n", kind, getpid(), getprogname(), name);
	if (len > 0) (void)!write(fd, line, (size_t)(len < (int)sizeof line ? len : (int)sizeof line - 1));
}

static void stub_log_exit(void)
{
	for (int i = 0; i < STUB_SLOTS; i++) {
		const char *n = atomic_load(&stub_slots[i].name);
		if (n) stub_log_line("count", n, atomic_load(&stub_slots[i].calls));
	}
}

XPC_EXPORT uint64_t _pear_xpc_stub(const char *name)
{
	static int trace = -1;
	if (trace < 0) trace = getenv("PEAR_XPC_TRACE") != NULL;
	if (trace) fprintf(stderr, "libxpc: %s is not implemented\n", name);
	if (stub_log_open() >= 0) {
		for (unsigned i = (unsigned)((uintptr_t)name >> 4) % STUB_SLOTS, k = 0; k < STUB_SLOTS; k++, i = (i + 1) % STUB_SLOTS) {
			const char *cur = atomic_load(&stub_slots[i].name);
			if (!cur) {
				const char *none = NULL;
				if (atomic_compare_exchange_strong(&stub_slots[i].name, &none, name)) {
					static atomic_flag exit_hook = ATOMIC_FLAG_INIT;
					if (!atomic_flag_test_and_set(&exit_hook)) atexit(stub_log_exit);
					stub_log_line("first", name, 0);
					cur = name;
				} else cur = none;
			}
			if (cur == name) { atomic_fetch_add(&stub_slots[i].calls, 1); break; }
		}
	}
	return 0;
}

#ifndef MPO_REPLY_PORT
#define MPO_REPLY_PORT 0x1000
#endif
mach_port_t xpc_new_reply_port(void)
{
	mach_port_t p = MACH_PORT_NULL;
	mach_port_options_t o = { .flags = MPO_REPLY_PORT };
	if (mach_port_construct(mach_task_self(), &o, 0, &p) == KERN_SUCCESS) return p;
	if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &p)) return MACH_PORT_NULL;	// a kernel without reply ports
	return p;
}
