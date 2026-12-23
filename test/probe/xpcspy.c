// SPDX-License-Identifier: BSD-2-Clause
// DYLD_INSERT_LIBRARIES spy: prints (stderr) the xpc messages a process sends and the events its handlers get, with the time.  For Apple's libxpc on macOS.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <Block.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <string.h>
#define INTERPOSE(r, o) __attribute__((used)) static struct { const void *a, *b; } _ip_##o __attribute__((section("__DATA,__interpose"))) = { (const void *)(r), (const void *)(o) }
typedef void (^h_t)(xpc_object_t);
extern int xpc_pipe_routine(void *, xpc_object_t, xpc_object_t *);
extern int xpc_pipe_routine_with_flags(void *, xpc_object_t, xpc_object_t *, uint32_t);
extern void xpc_set_event_stream_handler(const char *, dispatch_queue_t, h_t);
static double t0;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); double v = t.tv_sec + t.tv_nsec / 1e9; if (!t0) t0 = v; return v - t0; }
static void show(const char *w, xpc_object_t o) { char *d = o ? xpc_copy_description(o) : strdup("(null)"); fprintf(stderr, "SPY %7.2f %s %s\n", now(), w, d); free(d); }
static h_t wrap(const char *w, h_t h) { char *ww = strdup(w); h_t c = Block_copy(h); return Block_copy(^(xpc_object_t e) { show(ww, e); c(e); }); }
static int my_pr(void *p, xpc_object_t m, xpc_object_t *r) { show("pipe_routine->", m); int rc = xpc_pipe_routine(p, m, r); show("pipe_routine<-", r ? *r : NULL); return rc; }
static int my_prf(void *p, xpc_object_t m, xpc_object_t *r, uint32_t f) { show("pipe_routine_flags->", m); int rc = xpc_pipe_routine_with_flags(p, m, r, f); show("pipe_routine_flags<-", r ? *r : NULL); return rc; }
static void my_send(xpc_connection_t c, xpc_object_t m) { show("send", m); xpc_connection_send_message(c, m); }
static void my_sendr(xpc_connection_t c, xpc_object_t m, dispatch_queue_t q, h_t h) { show("send_reply", m); xpc_connection_send_message_with_reply(c, m, q, wrap("  reply", h)); }
static xpc_object_t my_sendrs(xpc_connection_t c, xpc_object_t m) { show("send_reply_sync", m); xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, m); show("  reply", r); return r; }
static void my_seh(xpc_connection_t c, h_t h) { xpc_connection_set_event_handler(c, wrap("conn_event", h)); }
static void my_sesh(const char *s, dispatch_queue_t q, h_t h) { char b[200]; snprintf(b, sizeof b, "stream_event(%s)", s); xpc_set_event_stream_handler(s, q, wrap(b, h)); }
INTERPOSE(my_pr, xpc_pipe_routine);
INTERPOSE(my_prf, xpc_pipe_routine_with_flags);
INTERPOSE(my_send, xpc_connection_send_message);
INTERPOSE(my_sendr, xpc_connection_send_message_with_reply);
INTERPOSE(my_sendrs, xpc_connection_send_message_with_reply_sync);
INTERPOSE(my_seh, xpc_connection_set_event_handler);
INTERPOSE(my_sesh, xpc_set_event_stream_handler);
// mach_msg2_internal: raw arguments and the first bytes of the buffer before and after the call (see docs/WIRE.md for the body)
extern int mach_msg2_internal(void *data, uint64_t options, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t timeout);
static void hex(const char *w, const void *p, unsigned n)
{
	const unsigned char *b = p; if (n > 1200) n = 1200;
	fprintf(stderr, "SPYMSG %7.2f %s:", now(), w);
	for (unsigned i = 0; i < n; i++) fprintf(stderr, "%s%02x", i % 4 ? "" : " ", b[i]);
	fprintf(stderr, "\n   ascii: ");
	for (unsigned i = 0; i < n; i++) fputc(b[i] >= 32 && b[i] < 127 ? b[i] : '.', stderr);
	fputc('\n', stderr);
}
static int my_m2(void *data, uint64_t o, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t to)
{
	fprintf(stderr, "SPYMSG %7.2f mach_msg2 options 0x%llx a3 0x%llx a4 0x%llx a5 0x%llx a6 0x%llx a7 0x%llx timeout %llu\n", now(), o, a3, a4, a5, a6, a7, to);
	if (o & 1) hex("send", data, (unsigned)(a3 & 0xffffffff));
	int kr = mach_msg2_internal(data, o, a3, a4, a5, a6, a7, to);
	if ((o & 2) && !kr) hex("recv", data, 400);
	return kr;
}
INTERPOSE(my_m2, mach_msg2_internal);
