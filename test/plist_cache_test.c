// SPDX-License-Identifier: BSD-2-Clause
// xpc_create_from_plist_with_string_cache and xpc_create_from_plist_descriptor: which strings go through which cache, UTF-16 text, the descriptor read
// (test/run-mac.sh runs this with Apple's libxpc and with ours; the output must be identical).
#include <xpc/xpc.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
typedef xpc_object_t cache_t;
extern cache_t xpc_string_cache_create(const char *);
extern size_t xpc_string_cache_get_count(cache_t);
extern void xpc_string_cache_for_each(cache_t, bool (^)(xpc_object_t, unsigned long));
extern xpc_object_t xpc_create_from_plist(const void *, size_t);
extern xpc_object_t xpc_create_from_plist_with_string_cache(const void *, size_t, cache_t, cache_t);
extern void xpc_create_from_plist_descriptor(int fd, dispatch_queue_t q, void (^)(xpc_object_t));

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
	} else if (t == XPC_TYPE_STRING) printf("string \"%s\"", xpc_string_get_string_ptr(o));
	else if (t == XPC_TYPE_INT64) printf("int64 %lld", xpc_int64_get_value(o));
	else if (t == XPC_TYPE_BOOL) printf("bool %d", xpc_bool_get_value(o));
	else if (t == XPC_TYPE_DOUBLE) printf("double %g", xpc_double_get_value(o));
	else if (t == XPC_TYPE_DATA) printf("data %zu", xpc_data_get_length(o));
	else printf("%s", xpc_type_get_name(t));
}
static void list(const char *what, cache_t c)
{
	if (!c) return;
	__block int n = 0;
	char **names = calloc(32, sizeof *names); unsigned long *hits = calloc(32, sizeof *hits);
	xpc_string_cache_for_each(c, ^bool(xpc_object_t s, unsigned long h) { if (n < 32) { names[n] = strdup(xpc_string_get_string_ptr(s)); hits[n] = h; n++; } return true; });
	// the order of entries with the same count is the hash table's: sort by count then text
	for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (hits[j] > hits[i] || (hits[j] == hits[i] && strcmp(names[j], names[i]) < 0)) { unsigned long h = hits[i]; hits[i] = hits[j]; hits[j] = h; char *s = names[i]; names[i] = names[j]; names[j] = s; }
	printf("  %s: %zu entries:", what, xpc_string_cache_get_count(c));
	for (int i = 0; i < n; i++) printf(" %s=%lu", names[i], hits[i]);
	printf("\n");
}
static void parse(const char *label, const void *p, size_t n, int use1, int use2)
{
	cache_t c1 = use1 ? xpc_string_cache_create("one") : NULL, c2 = use2 ? xpc_string_cache_create("two") : NULL;
	xpc_object_t o = xpc_create_from_plist_with_string_cache(p, n, c1, c2);
	printf("%s (cache1 %d, cache2 %d): ", label, use1, use2); dump(o); printf("\n");
	list("cache1", c1); list("cache2", c2);
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	const char *xml = "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>alpha</key><string>val</string><key>beta</key><array><string>val</string><string>x</string><dict><key>alpha</key><string>val</string></dict></array>"
	    "<key>gamma</key><integer>5</integer><key>delta</key><dict><key>alpha</key><true/></dict></dict></plist>";
	for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) parse("xml", xml, strlen(xml), a, b);
	CFPropertyListRef pl = CFPropertyListCreateWithData(NULL, CFDataCreate(NULL, (const UInt8 *)xml, strlen(xml)), 0, NULL, NULL);
	CFDataRef bin = CFPropertyListCreateData(NULL, pl, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
	for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) parse("binary", CFDataGetBytePtr(bin), CFDataGetLength(bin), a, b);
	// UTF-16 text (what the data transform of the library converts)
	CFStringRef s = CFStringCreateWithCString(NULL, xml, kCFStringEncodingUTF8);
	CFDataRef u16 = CFStringCreateExternalRepresentation(NULL, s, kCFStringEncodingUTF16, 0);
	parse("utf16 with a BOM", CFDataGetBytePtr(u16), CFDataGetLength(u16), 0, 0);
	CFDataRef u16le = CFStringCreateExternalRepresentation(NULL, s, kCFStringEncodingUTF16LE, 0);
	parse("utf16 little endian, no BOM", CFDataGetBytePtr(u16le), CFDataGetLength(u16le), 0, 0);
	const char *bom = "\xef\xbb\xbf<plist><dict><key>k</key><string>v</string></dict></plist>";
	parse("utf8 with a BOM", bom, strlen(bom), 0, 0);
	parse("garbage", "garbage text", 12, 1, 1);
	parse("empty", "", 0, 0, 0);
	parse("short", "<plist/>", 8, 0, 0);
	parse("not a plist, a string", "<plist><string>x</string></plist>", 33, 1, 0);
	// what may and may not stand around <plist>
#define PL "<plist version=\"1.0\"><dict><key>a</key><true/></dict></plist>"
	static const char *const around[] = { PL, "<?xml version=\"1.0\"?>" PL, "garbageersion=\"1.0\"?>" PL, "x" PL, "  \n\t" PL,
	    "\xef\xbb\xbf" PL, "<!-- c -->" PL, "<!DOCTYPE plist>" PL, "  <?xml version=\"1.0\"?>" PL, PL "garbage",
	    "<?xml version=\"1.0\"?>x" PL, "<foo>" PL, "<dict><key>a</key><true/></dict>" };
	for (unsigned i = 0; i < sizeof(around) / sizeof(around[0]); i++) parse("around", around[i], strlen(around[i]), 0, 0);
	xpc_object_t same = xpc_create_from_plist(xml, strlen(xml)); printf("xpc_create_from_plist: "); dump(same); printf("\n");
	// the descriptor form
	char path[] = "/tmp/pear-plist-XXXXXX"; int fd = mkstemp(path); write(fd, xml, strlen(xml)); close(fd);
	dispatch_semaphore_t sem = dispatch_semaphore_create(0);
	fd = open(path, O_RDONLY);
	xpc_create_from_plist_descriptor(fd, dispatch_get_global_queue(0, 0), ^(xpc_object_t o) { printf("descriptor: "); dump(o); printf("\n"); dispatch_semaphore_signal(sem); });
	if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC))) printf("descriptor: no answer\n");
	close(fd);
	fd = open(path, O_RDONLY); fd = open(path, O_WRONLY | O_APPEND); // a descriptor that cannot be read
	xpc_create_from_plist_descriptor(fd, dispatch_get_global_queue(0, 0), ^(xpc_object_t o) { printf("write-only descriptor: "); dump(o); printf("\n"); dispatch_semaphore_signal(sem); });
	if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC))) printf("write-only descriptor: no answer\n");
	xpc_create_from_plist_descriptor(-1, dispatch_get_global_queue(0, 0), ^(xpc_object_t o) { printf("bad descriptor: "); dump(o); printf("\n"); dispatch_semaphore_signal(sem); });
	if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC))) printf("bad descriptor: no answer\n");
	unlink(path);
	return 0;
}
