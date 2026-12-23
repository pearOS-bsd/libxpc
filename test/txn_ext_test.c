// SPDX-License-Identifier: BSD-2-Clause
// os_transaction_log_active (the lines it writes to the log) and xpc_extension_type_init (the table it fills): Apple's and ours print the same (test/run-mac.sh).
#include <xpc/xpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern void *os_transaction_create(const char *);
extern void os_transaction_log_active(const char *);
extern void xpc_transaction_begin(void);
extern void xpc_extension_type_init(void *t, const char *name);

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc > 1) {	// the log lines: the process is found in the log by its pid
		printf("%d\n", getpid());
		os_transaction_log_active("on a test");
		void *a = os_transaction_create("first transaction");
		xpc_transaction_begin();
		sleep(2);
		void *b = os_transaction_create("second transaction");
		os_transaction_log_active("with three");
		return a && b ? 0 : 1;
	}
	unsigned long *t = malloc(0xa0 + 8);
	memset(t, 0xaa, 0xa0 + 8);
	xpc_extension_type_init(t, "the name");
	printf("version slot %lu, name slot is the argument %d, past the table 0x%lx\n", t[0], (const char *)t[1] != NULL && strcmp((const char *)t[1], "the name") == 0, t[0xa0 / 8]);
	for (int i = 2; i < 0x14; i++) printf("slot %#x: %s\n", i * 8, t[i] ? "function" : "NULL");
	void *(*copy)(void *) = (void *)t[2];
	int (*equal)(void *, void *) = (void *)t[3];
	size_t (*hash)(void *) = (void *)t[4];
	void (*serialize)(void *, void *) = (void *)t[9];
	void *(*deserialize)(void *) = (void *)t[10];
	size_t (*wire)(void *) = (void *)t[11];
	printf("copy %p, equal %d %d, hash %#zx, deserialize %p, wire length %zd\n", copy((void *)1), equal((void *)5, (void *)5), equal((void *)5, (void *)6), hash((void *)0x1234), deserialize((void *)1), (ssize_t)wire((void *)1));
	serialize((void *)1, (void *)2);
	printf("serialize returned\n");
	return 0;
}
