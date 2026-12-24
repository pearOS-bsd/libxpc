// SPDX-License-Identifier: BSD-2-Clause
// The pipe to launchd that other libraries take from libxpc's slot of libplatform's os_alloc_once table (slot 1, offset 0x18): it is there, it is a pipe,
// and it still is one in a forked child.
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <xpc/xpc.h>
struct os_alloc_once_s { long once; void **ptr; };
extern struct os_alloc_once_s _os_alloc_once_table[];
extern char *xpc_copy_description(xpc_object_t);
static void show(const char *who)
{
	void **g = _os_alloc_once_table[1].ptr;
	if (!g || !g[3]) { printf("%s: no bootstrap pipe\n", who); return; }
	printf("%s: bootstrap pipe, description starts '%.6s'\n", who, xpc_copy_description((xpc_object_t)g[3]));
}
int main(void)
{
	show("parent"); fflush(stdout);
	pid_t p = fork();
	if (!p) { show("child"); fflush(stdout); _exit(0); }
	waitpid(p, NULL, 0);
	return 0;
}
