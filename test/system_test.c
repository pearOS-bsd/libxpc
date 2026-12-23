// SPDX-License-Identifier: BSD-2-Clause
// AMFI queries, the system version, exit reason labels, os_transaction_get_ra: Apple's and ours print the same.  Calls that change something (restricted
// execution mode, reboot, signing keys) are not made.
#include <xpc/xpc.h>
#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct ver { unsigned major, minor, patch; };
extern int os_system_version_get_current_version(struct ver *);
extern int os_system_version_get_ios_support_version(struct ver *);
extern int os_system_version_sim_get_current_host_version(struct ver *);
extern bool amfi_developer_mode_resolved(void);
extern bool amfi_developer_mode_status(void);
extern bool amfi_restricted_execution_mode_status(void);
extern int amfi_interface_query_bootarg_state(uint64_t *);
extern int amfi_interface_cdhash_in_trustcache(const void *, size_t, uint64_t *);
extern int amfi_launch_constraint_set_spawnattr(posix_spawnattr_t *, void *, size_t);
extern const char *xpc_exit_reason_get_label(int);
extern void *os_transaction_get_ra(xpc_object_t);
extern xpc_object_t os_transaction_create(const char *);
extern bool amfi_launch_constraint_matches_process(const void *, size_t, void *, audit_token_t);
extern void *reboot2(void);

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	struct ver v = { 9, 9, 9 };
	printf("current %d: %u.%u\n", os_system_version_get_current_version(&v), v.major, v.minor);
	os_system_version_get_ios_support_version(&v); printf("ios support: %u.%u\n", v.major, v.minor);
	os_system_version_sim_get_current_host_version(&v); printf("sim host: %u.%u\n", v.major, v.minor);
	printf("developer mode resolved %d status %d, restricted execution %d\n", amfi_developer_mode_resolved(), amfi_developer_mode_status(), amfi_restricted_execution_mode_status());
	uint64_t b = 7; int e = amfi_interface_query_bootarg_state(&b); printf("bootarg state: %d %llu\n", e, (unsigned long long)b);
	printf("bootarg state NULL: %d\n", amfi_interface_query_bootarg_state(NULL));
	unsigned char h[20] = { 1, 2, 3 }; uint64_t t = 7;
	printf("cdhash in trustcache: %d %llu; wrong length %d; NULL out %d\n", amfi_interface_cdhash_in_trustcache(h, 20, &t), (unsigned long long)t, amfi_interface_cdhash_in_trustcache(h, 19, &t), amfi_interface_cdhash_in_trustcache(h, 20, NULL));
	posix_spawnattr_t attr; posix_spawnattr_init(&attr);
	printf("set_spawnattr: NULL attr %d, NULL constraint %d, length 0 %d, too long %d\n", amfi_launch_constraint_set_spawnattr(NULL, h, 4), amfi_launch_constraint_set_spawnattr(&attr, NULL, 4), amfi_launch_constraint_set_spawnattr(&attr, h, 0), amfi_launch_constraint_set_spawnattr(&attr, h, 0x4000));
	struct { int code; char msg[0x400]; } err; audit_token_t tok; memset(&tok, 0, sizeof tok); memset(&err, 0, sizeof err);
	printf("constraint NULL: %d code %d '%s'\n", amfi_launch_constraint_matches_process(NULL, 0, &err, tok), err.code, err.msg);
	printf("constraint big: %d code %d '%s'\n", amfi_launch_constraint_matches_process(h, 0x4001, &err, tok), err.code, err.msg);
	for (int i = -1; i <= 11; i++) printf("exit reason %d: %s\n", i, xpc_exit_reason_get_label(i) ? xpc_exit_reason_get_label(i) : "NULL");
	xpc_object_t o = os_transaction_create("test");
	printf("ra is in this program: %d\n", os_transaction_get_ra(o) != NULL && (char *)os_transaction_get_ra(o) >= (char *)main - 0x4000 && (char *)os_transaction_get_ra(o) <= (char *)main + 0x4000);
	return 0;
}
