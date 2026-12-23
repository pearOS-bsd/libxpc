// SPDX-License-Identifier: BSD-2-Clause
// xpc_create_with_format, xpc_create_reply_with_format and the _and_arguments forms: the grammar of Apple's parser, measured (test/run-mac.sh runs this with
// Apple's libxpc and with ours; the output must be identical).  Every case runs in a forked child: the errors of the grammar crash the process.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern xpc_object_t xpc_create_with_format(const char *format, ...);
extern xpc_object_t xpc_create_with_format_and_arguments(const char *format, va_list ap);
extern xpc_object_t xpc_create_reply_with_format(xpc_object_t original, const char *format, ...);
extern xpc_object_t xpc_create_reply_with_format_and_arguments(xpc_object_t original, const char *format, va_list ap);

static int cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void dump(xpc_object_t o)
{
	if (!o) { printf("NULL"); return; }
	xpc_type_t t = xpc_get_type(o);
	if (t == XPC_TYPE_DICTIONARY) {
		size_t n = xpc_dictionary_get_count(o); const char **k = calloc(n + 1, sizeof *k); __block size_t i = 0;
		xpc_dictionary_apply(o, ^bool(const char *key, xpc_object_t v) { k[i++] = key; return true; });
		qsort(k, n, sizeof *k, cmp);
		printf("{");
		for (size_t j = 0; j < n; j++) { printf("%s\"%s\": ", j ? ", " : "", k[j]); dump(xpc_dictionary_get_value(o, k[j])); }
		printf("}");
	} else if (t == XPC_TYPE_ARRAY) {
		printf("[");
		for (size_t j = 0; j < xpc_array_get_count(o); j++) { printf("%s", j ? ", " : ""); dump(xpc_array_get_value(o, j)); }
		printf("]");
	} else if (t == XPC_TYPE_STRING) printf("string \"%s\" len %zu", xpc_string_get_string_ptr(o), xpc_string_get_length(o));
	else if (t == XPC_TYPE_INT64) printf("int64 %lld", xpc_int64_get_value(o));
	else if (t == XPC_TYPE_UINT64) printf("uint64 %llu", xpc_uint64_get_value(o));
	else if (t == XPC_TYPE_DOUBLE) printf("double %g", xpc_double_get_value(o));
	else if (t == XPC_TYPE_BOOL) printf("bool %d", xpc_bool_get_value(o));
	else if (t == XPC_TYPE_DATE) printf("date %lld", (long long)xpc_date_get_value(o));
	else if (t == XPC_TYPE_DATA) { printf("data %zu:", xpc_data_get_length(o)); const unsigned char *p = xpc_data_get_bytes_ptr(o); for (size_t j = 0; j < xpc_data_get_length(o); j++) printf("%02x", p[j]); }
	else if (t == XPC_TYPE_UUID) { const unsigned char *u = xpc_uuid_get_bytes(o); printf("uuid "); for (int j = 0; j < 16; j++) printf("%02x", u[j]); }
	else if (t == XPC_TYPE_FD) { int f = xpc_fd_dup(o); printf("fd %d", f >= 0); if (f >= 0) close(f); }
	else printf("%s", xpc_type_get_name(t));
}
static void result(xpc_object_t o) { dump(o); printf("\n"); }
static void child(const char *fmt, void (^body)(void))
{
	printf("%-52s ", fmt); fflush(stdout);
	pid_t p = fork();
	if (!p) { alarm(10); body(); fflush(stdout); _exit(0); }
	int st = 0; waitpid(p, &st, 0);
	if (WIFSIGNALED(st)) printf("crashed (signal %d)\n", WTERMSIG(st)); else if (WEXITSTATUS(st)) printf("exit %d\n", WEXITSTATUS(st));
}
static xpc_object_t va(const char *fmt, ...) { va_list ap; va_start(ap, fmt); xpc_object_t o = xpc_create_with_format_and_arguments(fmt, ap); va_end(ap); return o; }
static xpc_object_t vr(xpc_object_t orig, const char *fmt, ...) { va_list ap; va_start(ap, fmt); xpc_object_t o = xpc_create_reply_with_format_and_arguments(orig, fmt, ap); va_end(ap); return o; }

#define C(fmt, ...) child(fmt, ^{ result(xpc_create_with_format(fmt, ##__VA_ARGS__)); })

int main(void)
{
	setvbuf(stdout, NULL, _IOFBF, 1 << 16);
	static const unsigned char uu[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
	xpc_object_t sub = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(sub, "k", "v");
	xpc_object_t arr = xpc_array_create(NULL, 0); xpc_array_append_value(arr, sub);
	int fd = dup(1);
	printf("-- dictionaries, one value each\n");
	C("{}");
	C("{ }");
	C("{a: %string}", "text");
	C("{a: %string}", "");
	C("{a: %int}", -5);
	C("{a: %uint}", 7u);
	C("{a: %int64}", (long long)-1234567890123LL);
	C("{a: %uint64}", (unsigned long long)12345678901234ULL);
	C("{a: %int}", 0x7fffffff);
	C("{a: %uint}", 0xffffffffu);
	C("{a: %double}", 2.5);
	C("{a: %bool}", 1);
	C("{a: %bool}", 0);
	C("{a: %bool}", 256);
	C("{a: %date}", (long long)1700000000000000000LL);
	C("{a: %uuid}", uu);
	C("{a: %data/length}", "abc", (size_t)3);
	C("{a: %data/length}", "abc", (size_t)0);
	C("{a: %fd}", fd);
	C("{a: %value}", sub);
	C("{a: %array}", arr);
	C("{a: %dictionary}", sub);
	C("{a: %release-value}", xpc_string_create("rel"));
	C("{a: %release-array}", xpc_array_create(NULL, 0));
	C("{a: %release-dictionary}", xpc_dictionary_create(NULL, NULL, 0));
	C("{a: %s}", "text");
	C("{a: %S}", "x");
	C("[%s]", "x");
	printf("-- dictionaries, syntax\n");
	C("{a: %string, b: %int, c: %bool}", "x", 1, 1);
	C("{a:%string,b:%int}", "x", 2);
	C("{  a  :  %string  ,  b  :  %string  }", "x", "y");
	C("{a: %string, }", "x");
	C("{a: %string,, b: %string}", "x", "y");
	C("{a: %string b: %string}", "x", "y");
	C("{a: %string}garbage", "x");
	C("{a: %string}{b: %string}", "x", "y");
	C("{a: plain}");
	C("{a: plain-text_1.2/3;4?5!}");
	C("{a: 'quoted text'}");
	C("{a: \"double quoted\"}");
	C("{a: `back quoted`}");
	C("{a: ~tilde quoted~}");
	C("{a: \\back slash\\}");
	C("{a: 'unterminated}");
	C("{'k e y': 1}");
	C("{'k e y': 'v'}");
	C("{\"k:y\": %string}", "x");
	C("{a: ''}");
	C("{'': 'x'}");
	C("{: x}");
	C("{a: }");
	C("{a}");
	C("{a: b: c}");
	C("{a: x y}");
	C("{a: 12}");
	C("{a: -1}");
	C("{a: a%sb}", "X");
	C("{a: %string, a: %string}", "first", "second");
	C("{a: {}}");
	C("{a: { b: %string }}", "deep");
	C("{a: {b: {c: {d: %int}}}}", 4);
	C("{a: []}");
	C("{a: [ ]}");
	C("{a: [%string, %int, plain]}", "s", 3);
	C("{a: [{x: %string}, {y: %string}]}", "p", "q");
	C("{a: [[1, 2], [3]]}");
	C("{a: {b: [%string]}, c: %string}", "in", "out");
	C("{a: [%string}", "x");
	C("{a: {b: %string]}", "x");
	C("{a: %string*}", "x");
	C("{a: %string+}", "x");
	C("{a: %int*}", 1);
	C("{a: %value*}", sub);
	C("{a: %}");
	C("{a: %unknown}", 1);
	C("{a: %string}", NULL);
	C("{a: %value}", NULL);
	C("{a: %uuid}", NULL);
	C("{a: %data/length}", NULL, (size_t)0);
	C("{a: %release-value}", NULL);
	C("{a: %S}", "x");
	C("{a: %string}", "x");
	C("{a: %sx}", "x");
	C("{a: %d}", 1);
	C("{a: % s}", "x");
	C("{a: %str}", "x");
	printf("-- arrays\n");
	C("[]");
	C("[ ]");
	C("[%string]", "text");
	C("[%string, %int, %uint, %int64, %uint64]", "s", -1, 2u, (long long)-3, (unsigned long long)4);
	C("[%bool, %bool, %double, %date]", 1, 0, 0.5, (long long)99);
	C("[%uuid, %data/length, %fd]", uu, "xyz", (size_t)3, fd);
	C("[%value, %array, %dictionary]", sub, arr, sub);
	C("[%release-value]", xpc_string_create("r"));
	C("[a, b, c]");
	C("[a b c]");
	C("[a,b,c]");
	C("[a, b, c,]");
	C("[a,, b]");
	C("[,a]");
	C("['q 1', \"q 2\"]");
	C("[{}, [], {a: 1}]");
	C("[[[[]]]]");
	C("[[%string]]", "n");
	C("[%string}", "x");
	C("[%string]trailing", "x");
	C("[%string*]", "a", "b", "c", (char *)NULL);
	C("[%string*, z]", "a", "b", (char *)NULL);
	C("[%string*]", (char *)NULL);
	C("[%string+]", "a", (char *)NULL);
	C("[%string+]", (char *)NULL);
	C("[%value*]", sub, sub, (xpc_object_t)NULL);
	C("[%value+]", (xpc_object_t)NULL);
	C("[%release-value*]", xpc_string_create("a"), xpc_string_create("b"), (xpc_object_t)NULL);
	C("[%uuid*]", uu, uu, (void *)NULL);
	C("[%data/length*]", "ab", (size_t)2, "c", (size_t)1, (void *)NULL);
	C("[%data/length+]", "ab", (size_t)2, (void *)NULL);
	C("[%int*]", 1, 2);
	C("[%uint+]", 1u);
	C("[%int64*]", (long long)1);
	C("[%uint64+]", (unsigned long long)1);
	C("[%bool*]", 1);
	C("[%bool+]", 1);
	C("[%double*]", 1.0);
	C("[%double+]", 1.0);
	C("[%date*]", (long long)1);
	C("[%date+]", (long long)1);
	C("[%fd*]", fd);
	C("[%fd+]", fd);
	C("[%string]", NULL);
	C("[%string, %string]", NULL, "after");
	C("[%value]", NULL);
	C("[%uuid]", NULL);
	C("[%data/length]", NULL, (size_t)0);
	C("[%data/length, %string]", NULL, "after");
	C("[%release-value]", NULL);
	C("[%unknown]", 1);
	C("[%]");
	C("[% s]", "x");
	C("[%string%string]", "a", "b");
	C("[%string %string]", "a", "b");
	C("[%string , %string]", "a", "b");
	C("[%string*%string]", "a", (char *)NULL, "b");
	C("[%string* , %string]", "a", (char *)NULL, "b");
	C("[**]");
	C("[]*");
	printf("-- the other first characters\n");
	C("   {a: %string}", "ws");
	C("\t\n{a: %string}", "ws");
	C("name");
	C("name()");
	C("name(a)");
	C("name(a, b, %string)", "c");
	C("name(%int)", 5);
	C("name (a)");
	C("name ( a , b )");
	C("name(a}");
	C("name)");
	C("'quoted name'(a)");
	C("\"q\"(%string)", "arg");
	C("name(a)trailing");
	C("name(%string*)", "a", "b", (char *)NULL);
	C("name(%string+)", (char *)NULL);
	C("(a)");
	C("%string", "alone");
	C("%int", 3);
	C("%value", sub);
	C("}");
	C("]");
	C(")");
	C(":");
	C(",");
	C("*");
	C("a: b");
	C("1");
	C("-");
	C("'");
	C("'x");
	C("'x'");
	C("'x'(y)");
	printf("-- the _and_arguments forms\n");
	child("va {a: %string, b: %int}", ^{ result(va("{a: %string, b: %int}", "x", 9)); });
	child("va [%string, %double, %uuid]", ^{ result(va("[%string, %double, %uuid]", "x", 1.5, uu)); });
	child("va name(%string*)", ^{ result(va("name(%string*)", "a", "b", (char *)NULL)); });
	printf("-- replies\n");
	child("reply of a non-message, {}", ^{ result(xpc_create_reply_with_format(sub, "{}")); });
	child("reply of NULL, {a: %string}", ^{ result(xpc_create_reply_with_format(NULL, "{a: %string}", "x")); });
	child("reply of NULL, [a]", ^{ result(xpc_create_reply_with_format(NULL, "[a]")); });
	child("reply of NULL, name(a)", ^{ result(xpc_create_reply_with_format(NULL, "name(a)")); });
	child("reply of a non-message, [a]", ^{ result(xpc_create_reply_with_format(sub, "[a]")); });
	child("reply of a non-message, name(a)", ^{ result(xpc_create_reply_with_format(sub, "name(a)")); });
	child("reply of a non-message, ''", ^{ result(xpc_create_reply_with_format(sub, "")); });
	child("reply of a non-message, {a: %string}", ^{ result(xpc_create_reply_with_format(sub, "{a: %string}", "x")); });
	child("reply of an array, {}", ^{ result(xpc_create_reply_with_format(arr, "{}")); });
	child("reply of a string, {}", ^{ xpc_object_t s = xpc_string_create("x"); result(xpc_create_reply_with_format(s, "{}")); });
	child("reply of NULL, {a: %string} (va)", ^{ result(vr(NULL, "{a: %string}", "x")); });
	child("reply of NULL, [a] (va)", ^{ result(vr(NULL, "[a]")); });
	child("reply of a non-message, {a: %int} (va)", ^{ result(vr(sub, "{a: %int}", 4)); });
	printf("-- a real reply: the server answers a request with xpc_create_reply_with_format\n");
	{
		xpc_connection_t l = xpc_connection_create(NULL, dispatch_queue_create("srv", NULL));
		xpc_connection_set_event_handler(l, ^(xpc_object_t peer) {
			if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
			xpc_connection_set_event_handler(peer, ^(xpc_object_t m) {
				if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) return;
				xpc_object_t r = xpc_create_reply_with_format(m, "{echo: %string, ok: %bool, list: [%int, %uint64], nested: {a: b}}", xpc_dictionary_get_string(m, "q"), 1, -4, (unsigned long long)5);
				xpc_connection_send_message(xpc_dictionary_get_remote_connection(m), r);
			});
			xpc_connection_resume(peer);
		});
		xpc_connection_resume(l);
		xpc_connection_t c = xpc_connection_create_from_endpoint(xpc_endpoint_create(l));
		xpc_connection_set_event_handler(c, ^(xpc_object_t e) {});
		xpc_connection_resume(c);
		xpc_object_t q = xpc_create_with_format("{q: %string, n: %int}", "hello", 3);
		xpc_object_t a = xpc_connection_send_message_with_reply_sync(c, q);
		printf("reply: "); result(a);
	}
	return 0;
}
