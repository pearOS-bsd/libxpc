// SPDX-License-Identifier: BSD-2-Clause
// sandbox_run PROGRAM [ARGS]: runs PROGRAM in a sandbox that denies the mach lookup of the service of the activity scheduler (the state of a machine whose
// scheduler does not answer: pearOS has none).  Not sandbox-exec: that program removes DYLD_LIBRARY_PATH.
#include <sandbox.h>
#include <stdio.h>
#include <unistd.h>
int main(int c, char **v)
{
	char *e = 0;
	const char *p = "(version 1)(allow default)(deny mach-lookup (global-name \"com.apple.xpc.activity.unmanaged\") (global-name \"com.apple.xpc.activity.control\"))";
	if (c < 2 || sandbox_init(p, 0, &e)) { fprintf(stderr, "sandbox_run: %s\n", e ? e : "usage"); return 1; }
	execv(v[1], v + 1);
	return 1;
}
