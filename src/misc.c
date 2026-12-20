// SPDX-License-Identifier: BSD-2-Clause
// The initializer that libSystem calls, the fork hooks, transactions.
#include "internal.h"
#include <stdatomic.h>

extern mach_port_t bootstrap_port;

XPC_EXPORT void _libxpc_initializer(void)
{
	if (!MACH_PORT_VALID(bootstrap_port)) task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &bootstrap_port);
}
XPC_EXPORT void xpc_atfork_prepare(void) {}
XPC_EXPORT void xpc_atfork_parent(void) {}
XPC_EXPORT void xpc_atfork_child(void) { task_get_special_port(mach_task_self(), TASK_BOOTSTRAP_PORT, &bootstrap_port); }

XPC_EXPORT uint64_t _pear_xpc_stub(const char *name)
{
	static int trace = -1;
	if (trace < 0) trace = getenv("PEAR_XPC_TRACE") != NULL;
	if (trace) fprintf(stderr, "libxpc: %s is not implemented\n", name);
	return 0;
}
