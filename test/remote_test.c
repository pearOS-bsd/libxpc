// SPDX-License-Identifier: BSD-2-Clause
// The remote transport's side: xpc_install_remote_hooks, xpc_receive_remote_msg (the bytes of a serialization, the id of the answer), the accessors of the request
// of a received dictionary (transaction, reply message id, remote connection) and xpc_get_attachment_endpoint.  Each case runs in a child (the hooks are installed
// once per process, and some cases stop it).  Apple's and ours print the same.
#include <dispatch/dispatch.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xpc/xpc.h>

extern xpc_object_t xpc_receive_remote_msg(const void *, size_t, _Bool, uint64_t, xpc_connection_t, void *);
extern void xpc_install_remote_hooks(void *);
extern xpc_object_t xpc_get_attachment_endpoint(void);
extern unsigned char _xpc_dictionary_get_transaction(xpc_object_t);
extern void _xpc_dictionary_set_remote_connection(xpc_object_t, xpc_connection_t);
extern void _xpc_dictionary_set_reply_msg_id(xpc_object_t, uint64_t);
extern uint64_t _xpc_dictionary_get_reply_msg_id(xpc_object_t);
extern uint64_t _xpc_dictionary_extract_reply_msg_id(xpc_object_t);
extern void xpc_transaction_begin(void);
extern void xpc_transaction_exit_clean(void);

static xpc_connection_t conn;
static uint32_t dict_bytes[] = { 0x42133742, 5, 0xf000, 20, 1, 'k', 0x9000, 2, 'v' };
static uint32_t string_bytes[] = { 0x42133742, 5, 0x9000, 2, 'v' };
static uint32_t empty_bytes[] = { 0x42133742, 5, 0xf000, 4, 0 };

struct hooks { size_t size; void (*msg_dispose)(xpc_connection_t, uint64_t); void *send_reply; void *cls; void *xet; };
static void hook_dispose(xpc_connection_t c, uint64_t id) { printf("  hook msg_dispose: connection %s, id %llu\n", c == conn ? "the same" : c ? "other" : "NULL", (unsigned long long)id); }
static void hook_reply(void) {}
static struct hooks good_hooks = { sizeof(struct hooks), hook_dispose, (void *)hook_reply, (void *)hook_reply, (void *)hook_reply };

static xpc_object_t recv(const void *b, size_t n, int txn, uint64_t id, xpc_connection_t c)
{
	if (txn) xpc_transaction_begin();
	return xpc_receive_remote_msg(b, n, txn, id, c, NULL);
}
static void show(const char *label, xpc_object_t d)
{
	if (!d) { printf("%s: NULL\n", label); return; }
	printf("%s: %s count %zu k=%s transaction %d reply id %llu\n", label, xpc_type_get_name(xpc_get_type(d)), (size_t)xpc_dictionary_get_count(d), xpc_dictionary_get_string(d, "k") ? xpc_dictionary_get_string(d, "k") : "-",
	    _xpc_dictionary_get_transaction(d) & 0xff, (unsigned long long)_xpc_dictionary_get_reply_msg_id(d));
}

static void run(int n)
{
	xpc_object_t d;
	switch (n) {
	case 0:
		printf("attachment endpoint: %p\n", (void *)xpc_get_attachment_endpoint());
		show("good", recv(dict_bytes, sizeof dict_bytes, 0, 42, conn));
		show("with a transaction", recv(dict_bytes, sizeof dict_bytes, 1, 43, NULL));
		show("no answer wanted", recv(dict_bytes, sizeof dict_bytes, 0, 0, conn));
		show("empty", recv(empty_bytes, sizeof empty_bytes, 0, 5, conn));
		show("a string", recv(string_bytes, sizeof string_bytes, 0, 5, conn));
		show("NULL", xpc_receive_remote_msg(NULL, 0, 0, 5, conn, NULL));
		show("a mach message's magic", recv((uint32_t[]){ 0x40585043, 5, 0xf000, 4, 0 }, 20, 0, 5, conn));
		break;
	case 1:
		d = recv(dict_bytes, sizeof dict_bytes, 1, 42, conn);
		printf("id %llu\n", (unsigned long long)_xpc_dictionary_get_reply_msg_id(d));
		_xpc_dictionary_set_reply_msg_id(d, 43);
		printf("after set %llu\n", (unsigned long long)_xpc_dictionary_get_reply_msg_id(d));
		printf("extract %llu\n", (unsigned long long)_xpc_dictionary_extract_reply_msg_id(d));
		printf("after extract %llu\n", (unsigned long long)_xpc_dictionary_get_reply_msg_id(d));
		printf("extract again %llu\n", (unsigned long long)_xpc_dictionary_extract_reply_msg_id(d));
		_xpc_dictionary_set_reply_msg_id(d, 0);
		printf("plain dictionary: get %llu extract %llu\n", (unsigned long long)_xpc_dictionary_get_reply_msg_id(xpc_dictionary_create(NULL, NULL, 0)), (unsigned long long)_xpc_dictionary_extract_reply_msg_id(xpc_dictionary_create(NULL, NULL, 0)));
		break;
	case 2:	// a connection for a message that came without one
		d = recv(dict_bytes, sizeof dict_bytes, 0, 42, NULL);
		_xpc_dictionary_set_remote_connection(d, conn);
		printf("set once\n");
		_xpc_dictionary_set_remote_connection(d, conn);	// stops: it has one
		break;
	case 3: d = recv(dict_bytes, sizeof dict_bytes, 0, 0, NULL); _xpc_dictionary_set_remote_connection(d, conn); break;	// no answer to wait for
	case 4: xpc_install_remote_hooks(&good_hooks); printf("installed\n"); xpc_install_remote_hooks(&good_hooks); break;	// twice
	case 5: { struct hooks h = good_hooks; h.size = 0x20; xpc_install_remote_hooks(&h); break; }
	case 6: { struct hooks h = good_hooks; h.msg_dispose = NULL; xpc_install_remote_hooks(&h); break; }
	case 7: { struct hooks h = good_hooks; h.send_reply = NULL; xpc_install_remote_hooks(&h); break; }
	case 8: { struct hooks h = good_hooks; h.cls = NULL; xpc_install_remote_hooks(&h); break; }
	case 9: { struct hooks h = good_hooks; h.xet = NULL; xpc_install_remote_hooks(&h); break; }
	case 10:	// the hook hears of an answer that was never sent
		xpc_install_remote_hooks(&good_hooks);
		d = recv(dict_bytes, sizeof dict_bytes, 0, 7, conn);
		printf("release with an answer owed\n"); xpc_release(d);
		d = recv(dict_bytes, sizeof dict_bytes, 0, 0, conn);
		printf("release with no answer owed\n"); xpc_release(d);
		d = recv(dict_bytes, sizeof dict_bytes, 0, 8, conn);
		_xpc_dictionary_extract_reply_msg_id(d);
		printf("release after the id was taken\n"); xpc_release(d);
		printf("a string at the top\n"); recv(string_bytes, sizeof string_bytes, 0, 9, conn);
		printf("garbage\n"); recv("garbagegarbage", 14, 0, 10, conn);
		d = recv(dict_bytes, sizeof dict_bytes, 0, 11, NULL);
		printf("release, no connection\n"); xpc_release(d);
		break;
	case 11:	// the transaction of the message ends when it goes
		xpc_install_remote_hooks(&good_hooks);
		d = recv(dict_bytes, sizeof dict_bytes, 1, 0, conn);
		xpc_release(d);
		xpc_transaction_exit_clean();
		_exit(77);
	case 12: d = recv(dict_bytes, sizeof dict_bytes, 1, 0, conn); xpc_transaction_exit_clean(); _exit(77);	// the message is not released
	case 13: recv(string_bytes, sizeof string_bytes, 1, 0, conn); xpc_transaction_exit_clean(); _exit(77);	// no message comes of it: the transaction ends at once
	}
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	conn = xpc_connection_create(NULL, dispatch_queue_create("t", NULL));
	for (int i = 0; i <= 13; i++) {
		pid_t pid = fork();
		if (pid == 0) { freopen("/dev/null", "w", stderr); printf("-- case %d\n", i); run(i); fflush(stdout); _exit(0); }
		int status = 0;
		waitpid(pid, &status, 0);
		printf("case %d: %s %d\n", i, WIFSIGNALED(status) ? "signal" : "exit", WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
	}
	return 0;
}
