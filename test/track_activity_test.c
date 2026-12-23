// SPDX-License-Identifier: BSD-2-Clause
// xpc_track_activity: the dirty tracking of the kernel, SIGTERM and the dirty state while a transaction is open.  Apple's and ours must print the same.
#include <xpc/xpc.h>
#include <libproc.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
extern void xpc_track_activity(void);
static void state(const char *w)
{
	uint32_t f = 0; int r = proc_get_dirty(getpid(), &f);
	struct sigaction sa; sigaction(SIGTERM, NULL, &sa);
	printf("%s: proc_get_dirty %d flags 0x%x, SIGTERM %s\n", w, r, f, sa.sa_handler == SIG_IGN ? "ignored" : sa.sa_handler == SIG_DFL ? "default" : "handler");
}
int main(void)
{
	state("start");
	xpc_track_activity();
	state("tracked");
	xpc_track_activity();
	xpc_transaction_begin();
	state("transaction open");
	xpc_transaction_end();
	state("transaction closed");
	return 0;
}
