// SPDX-License-Identifier: BSD-2-Clause
// xpc_traverse_serialized_data: the events of the walk over bytes that Apple's xpc_make_serialization made (the bytes are in this file, so both libraries read
// the same), what each answer of the handler does (go on, skip, make the object, stop, an answer that does not exist), and damaged bytes.
// Apple's and ours print the same; a case that stops the process runs in a child.
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xpc/xpc.h>

extern void xpc_traverse_serialized_data(const void *, size_t, void *);
struct trav { void *a, *b; int (*cb)(struct trav *, int, void *); void *d; };
static const unsigned char blob[] = {
	66,55,19,66,5,0,0,0,0,240,0,0,220,0,0,0,10,0,0,0,115,0,0,0,
	0,144,0,0,6,0,0,0,104,101,108,108,111,0,0,0,110,117,108,0,0,16,0,0,
	117,117,0,0,0,160,0,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,
	100,97,116,0,0,128,0,0,5,0,0,0,97,98,99,100,101,0,0,0,117,0,0,0,
	0,64,0,0,7,0,0,0,0,0,0,0,97,114,114,0,0,224,0,0,56,0,0,0,
	3,0,0,0,0,48,0,0,1,0,0,0,0,0,0,0,0,240,0,0,20,0,0,0,
	1,0,0,0,107,0,0,0,0,144,0,0,2,0,0,0,118,0,0,0,0,144,0,0,
	2,0,0,0,120,0,0,0,105,0,0,0,0,48,0,0,251,255,255,255,255,255,255,255,
	98,0,0,0,0,32,0,0,1,0,0,0,100,116,0,0,0,112,0,0,99,0,0,0,
	0,0,0,0,100,0,0,0,0,80,0,0,0,0,0,0,0,0,248,63,
};
static const unsigned char ablob[] = {
	66,55,19,66,5,0,0,0,0,224,0,0,56,0,0,0,3,0,0,0,0,48,0,0,
	1,0,0,0,0,0,0,0,0,240,0,0,20,0,0,0,1,0,0,0,107,0,0,0,
	0,144,0,0,2,0,0,0,118,0,0,0,0,144,0,0,2,0,0,0,120,0,0,0,
};

static int policy, events;
static int quiet;
static int cb(struct trav *t, int ev, void *arg)
{
	uint64_t *w = arg;
	events++;
	int answer = 0;
	if (!quiet) {
		printf("ev %d", ev);
		if (arg) {
			if (ev == 1) printf(" status %d", *(int *)arg);
			else if (ev == 2) printf(" type %s count %llu", xpc_type_get_name((xpc_type_t)w[0]), w[1]);
			else if (ev == 4) printf(" idx %llu type %s", w[0], xpc_type_get_name((xpc_type_t)w[1]));
			else if (ev == 5) printf(" key %s type %s", (char *)w[0], xpc_type_get_name((xpc_type_t)w[1]));
			else if (ev == 6) {
				const char *tn = xpc_type_get_name((xpc_type_t)w[0]);
				printf(" type %s length %llu", tn, w[1]);
				if (!strcmp(tn, "string") || !strcmp(tn, "data")) { printf(" bytes "); for (unsigned long long i = 0; i < w[1]; i++) printf("%02x", ((unsigned char *)w[2])[i]); }
				else if (!strcmp(tn, "uuid")) { printf(" bytes "); for (int i = 0; i < 16; i++) printf("%02x", ((unsigned char *)w[2])[i]); }
				else printf(" value %llx", w[2]);
			}
			else if (ev == 7) printf(" object %s", xpc_type_get_name(xpc_get_type(arg)));
		}
		printf("\n");
	}
	switch (policy) {
	case 1: if (ev == 5 && !strcmp((char *)w[0], "arr")) answer = 1; break;	// skip the array
	case 2: if (ev == 5 && !strcmp((char *)w[0], "s")) answer = 2; break;	// make the string
	case 3: if (ev == 5 && !strcmp((char *)w[0], "u")) answer = 3; break;	// stop
	case 4: if (ev == 6) answer = 3; break;	// stop at the first value
	case 5: if (ev == 2 && w[0] == (uint64_t)XPC_TYPE_ARRAY) answer = 3; break;
	case 6: if (ev == 3) answer = 3; break;	// stop at the first end
	case 7: if (ev == 6) answer = 5; break;	// an answer that does not exist, for a value
	case 8: if (ev == 2) answer = 7; break;	// the same, for the start of a container
	case 9: if (ev == 5 && !strcmp((char *)w[0], "b")) answer = 9; break;	// an element answer that does not exist
	case 10: if (ev == 5 && !strcmp((char *)w[0], "arr")) answer = 2; break;	// make the array
	case 11: if (ev == 4 && w[0] == 1) answer = 1; break;	// skip the dictionary inside the array
	case 12: if (ev == 3) answer = 4; break;	// an answer that does not exist at the end of a container
	case 13: if (ev == 5) answer = 2; break;	// make everything (the nested containers too)
	case 14: if (ev == 5 || ev == 4) answer = 1; break;	// skip everything
	}
	return answer;
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	struct trav t = { 0, 0, cb, 0 };
	for (policy = 0; policy <= 14; policy++) {
		pid_t pid = fork();
		if (pid == 0) {
			freopen("/dev/null", "w", stderr);
			printf("-- policy %d\n", policy);
			xpc_traverse_serialized_data(blob, sizeof blob, &t);
			_exit(0);
		}
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFSIGNALED(status)) printf("policy %d: signal %d\n", policy, WTERMSIG(status));
	}
	policy = 0;
	printf("-- array at the top\n");
	xpc_traverse_serialized_data(ablob, sizeof ablob, &t);
	printf("-- a scalar at the top\n");
	{ uint32_t v[] = { 0x42133742, 5, 0x3000, 3, 0 }; xpc_traverse_serialized_data(v, 16, &t); }
	{ uint32_t v[] = { 0x42133742, 5, 0x1000 }; printf("-- null\n"); xpc_traverse_serialized_data(v, 12, &t); }
	{ uint32_t v[] = { 0x42133742, 5, 0x6000, 0, 0 }; printf("-- a pointer (no event)\n"); xpc_traverse_serialized_data(v, 16, &t); }
	{ uint32_t v[] = { 0x42133742, 5, 0x10000, 4, 0, 0 }; printf("-- an error type id\n"); xpc_traverse_serialized_data(v, 24, &t); }
	{ uint32_t v[] = { 0x42133742, 5, 0x1234 }; printf("-- an id that is no type\n"); xpc_traverse_serialized_data(v, 12, &t); }
	printf("-- garbage\n");
	xpc_traverse_serialized_data("garbagegarbage", 14, &t);
	printf("-- NULL\n");
	xpc_traverse_serialized_data(NULL, 0, &t);
	printf("-- the wrong magic (a message of a connection)\n");
	{ uint32_t v[] = { 0x40585043, 5, 0x1000 }; xpc_traverse_serialized_data(v, 12, &t); }
	printf("-- each prefix of the bytes: events and status\n");
	quiet = 1;
	for (size_t n = 0; n <= sizeof blob; n += 3) {
		events = 0;
		int status = -1;
		struct trav t2 = { 0, 0, cb, 0 };
		policy = 0;
		// the status is the argument of the last event
		xpc_traverse_serialized_data(blob, n, &t2);
		printf("%zu: %d events\n", n, events);
		(void)status;
	}
	return 0;
}
