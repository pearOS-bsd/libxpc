// SPDX-License-Identifier: BSD-2-Clause
// xpc_create_from_plist: XML and binary ("bplist00") property lists to XPC objects (the formats of Apple's CFPropertyList).
#include "internal.h"
#include <time.h>

#define DEPTH 32
#define EPOCH_2001 978307200

/* ---- binary ---- */
struct bin { const uint8_t *p; size_t n; size_t table; unsigned osize, rsize; uint64_t count; unsigned budget; };
static uint64_t be(const uint8_t *p, unsigned n) { uint64_t v = 0; while (n--) v = v << 8 | *p++; return v; }
// the length of a marker: its low nibble, or an int object that follows
static bool length(struct bin *b, size_t *at, uint64_t *n)
{
	unsigned low = b->p[(*at)++] & 0xf;
	*n = low;
	if (low != 0xf) return true;
	if (*at >= b->n || (b->p[*at] & 0xf0) != 0x10) return false;
	unsigned w = 1u << (b->p[(*at)++] & 0xf);
	if (w > 8 || b->n - *at < w) return false;
	*n = be(b->p + *at, w);
	*at += w;
	return *n <= b->n;
}
static void utf8(char **out, uint32_t c)
{
	char *o = *out;
	if (c < 0x80) *o++ = c;
	else if (c < 0x800) *o++ = 0xc0 | c >> 6, *o++ = 0x80 | (c & 63);
	else if (c < 0x10000) *o++ = 0xe0 | c >> 12, *o++ = 0x80 | (c >> 6 & 63), *o++ = 0x80 | (c & 63);
	else *o++ = 0xf0 | c >> 18, *o++ = 0x80 | (c >> 12 & 63), *o++ = 0x80 | (c >> 6 & 63), *o++ = 0x80 | (c & 63);
	*out = o;
}
static xpc_object_t bin_object(struct bin *b, uint64_t index, int depth)
{
	if (index >= b->count || depth > DEPTH || !b->budget) return NULL;
	b->budget--;
	size_t at = be(b->p + b->table + index * b->osize, b->osize);
	if (at >= b->n) return NULL;
	uint8_t m = b->p[at];
	uint64_t n;
	switch (m >> 4) {
	case 0x0: return m == 0x08 || m == 0x09 ? xpc_bool_create(m == 0x09) : m == 0 ? xpc_null_create() : NULL;
	case 0x1: {
		unsigned w = 1u << (m & 0xf);
		if (w > 16 || b->n - at - 1 < w) return NULL;
		return xpc_int64_create((int64_t)be(b->p + at + 1 + (w > 8 ? w - 8 : 0), w > 8 ? 8 : w));
	}
	case 0x2: case 0x3: {
		unsigned w = 1u << (m & 0xf);
		if ((w != 4 && w != 8) || b->n - at - 1 < w) return NULL;
		uint64_t u = be(b->p + at + 1, w);
		double d;
		if (w == 4) { uint32_t u32 = (uint32_t)u; float f; memcpy(&f, &u32, 4); d = f; }
		else memcpy(&d, &u, 8);
		return m >> 4 == 2 ? xpc_double_create(d) : xpc_date_create((int64_t)((d + EPOCH_2001) * 1e9));
	}
	}
	if (!length(b, &at, &n)) return NULL;
	switch (m >> 4) {
	case 0x4: return n <= b->n - at ? xpc_data_create(b->p + at, n) : NULL;
	case 0x5: case 0x7: {
		if (n > b->n - at) return NULL;
		char *s = strndup((const char *)b->p + at, n);
		xpc_object_t r = xpc_string_create(s);
		free(s);
		return r;
	}
	case 0x6: {
		if (n > (b->n - at) / 2) return NULL;
		char *s = malloc(n * 4 + 1), *o = s;
		for (uint64_t i = 0; i < n; i++) {
			uint32_t c = (uint32_t)be(b->p + at + 2 * i, 2);
			if (c >= 0xd800 && c < 0xdc00 && i + 1 < n) c = 0x10000 + ((c - 0xd800) << 10) + ((uint32_t)be(b->p + at + 2 * ++i, 2) - 0xdc00);
			utf8(&o, c);
		}
		*o = 0;
		xpc_object_t r = xpc_string_create(s);
		free(s);
		return r;
	}
	case 0xa: case 0xd: {
		bool isdict = m >> 4 == 0xd;
		if (n > (b->n - at) / ((isdict ? 2 : 1) * b->rsize)) return NULL;
		xpc_object_t r = isdict ? xpc_dictionary_create(NULL, NULL, 0) : xpc_array_create(NULL, 0);
		for (uint64_t i = 0; i < n; i++) {
			xpc_object_t key = NULL, v;
			if (isdict) {
				key = bin_object(b, be(b->p + at + i * b->rsize, b->rsize), depth + 1);
				v = bin_object(b, be(b->p + at + (n + i) * b->rsize, b->rsize), depth + 1);
			} else {
				v = bin_object(b, be(b->p + at + i * b->rsize, b->rsize), depth + 1);
			}
			if (!v || (isdict && (!key || xpc_get_type(key) != XT(string)))) {
				if (v) xpc_release(v);
				if (key) xpc_release(key);
				xpc_release(r);
				return NULL;
			}
			if (isdict) { dict_put_owned((struct xpc_dict_s *)r, ((struct xpc_string_s *)key)->s, v); xpc_release(key); }
			else array_put_owned((struct xpc_array_s *)r, v);
		}
		return r;
	}
	}
	return NULL;
}

/* ---- XML ---- */
struct xml { const char *p, *end; };
// the next tag: its name in name[], *empty for <x/>, *close for </x>; comments, declarations and text before it are skipped
static bool tag(struct xml *x, char name[16], bool *close, bool *empty)
{
	for (;;) {
		while (x->p < x->end && *x->p != '<') x->p++;
		if (x->end - x->p < 2) return false;
		x->p++;
		if (*x->p == '!' && x->end - x->p > 2 && x->p[1] == '-' && x->p[2] == '-') {
			while (x->end - x->p > 2 && memcmp(x->p, "-->", 3)) x->p++;
			continue;
		}
		if (*x->p == '!' || *x->p == '?') continue;
		*close = *x->p == '/';
		if (*close) x->p++;
		int n = 0;
		while (x->p < x->end && *x->p != '>' && *x->p != '/' && *x->p != ' ' && n < 15) name[n++] = *x->p++;
		name[n] = 0;
		while (x->p < x->end && *x->p != '>') x->p++;
		if (x->p >= x->end) return false;
		*empty = x->p[-1] == '/';
		x->p++;
		return true;
	}
}
// the text up to the next '<', entities decoded
static char *text(struct xml *x)
{
	const char *s = x->p;
	while (x->p < x->end && *x->p != '<') x->p++;
	char *r = malloc((size_t)(x->p - s) + 1), *o = r;
	while (s < x->p) {
		const char *semi = *s == '&' ? memchr(s, ';', (size_t)(x->p - s)) : NULL;
		if (!semi) { *o++ = *s++; continue; }
		if (!strncmp(s, "&amp;", 5)) *o++ = '&';
		else if (!strncmp(s, "&lt;", 4)) *o++ = '<';
		else if (!strncmp(s, "&gt;", 4)) *o++ = '>';
		else if (!strncmp(s, "&quot;", 6)) *o++ = '"';
		else if (!strncmp(s, "&apos;", 6)) *o++ = '\'';
		else if (s[1] == '#') utf8(&o, (uint32_t)(s[2] == 'x' ? strtoul(s + 3, NULL, 16) : strtoul(s + 2, NULL, 10)) & 0x1fffff);
		s = semi + 1;
	}
	*o = 0;
	return r;
}
static xpc_object_t base64(const char *s)
{
	uint8_t *out = malloc(strlen(s) * 3 / 4 + 3);
	size_t n = 0;
	uint32_t acc = 0;
	int bits = 0;
	for (; *s && *s != '='; s++) {
		int c = *s;
		int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
		if (v < 0) continue;
		acc = acc << 6 | (uint32_t)v;
		if ((bits += 6) >= 8) out[n++] = acc >> (bits -= 8);
	}
	xpc_object_t r = xpc_data_create(out, n);
	free(out);
	return r;
}
static xpc_object_t xml_value(struct xml *x, const char *name, bool empty, int depth)
{
	char n[16];
	bool close, e;
	if (depth > DEPTH) return NULL;
	if (!strcmp(name, "true") || !strcmp(name, "false")) {
		if (!empty) tag(x, n, &close, &e);
		return xpc_bool_create(name[0] == 't');
	}
	bool isdict = !strcmp(name, "dict");
	if (isdict || !strcmp(name, "array")) {
		xpc_object_t r = isdict ? xpc_dictionary_create(NULL, NULL, 0) : xpc_array_create(NULL, 0);
		char *key = NULL;
		while (!empty) {
			if (!tag(x, n, &close, &e)) goto bad;
			if (close) break;
			if (isdict && !key) {
				if (strcmp(n, "key")) goto bad;
				key = e ? strdup("") : text(x);
				if (!e) tag(x, n, &close, &e);
				continue;
			}
			xpc_object_t v = xml_value(x, n, e, depth + 1);
			if (!v) goto bad;
			if (isdict) { dict_put_owned((struct xpc_dict_s *)r, key, v); free(key); key = NULL; }
			else array_put_owned((struct xpc_array_s *)r, v);
		}
		free(key);
		return r;
	bad:
		free(key);
		xpc_release(r);
		return NULL;
	}
	char *s = empty ? strdup("") : text(x);
	if (!empty) tag(x, n, &close, &e);
	xpc_object_t r = NULL;
	if (!strcmp(name, "string")) r = xpc_string_create(s);
	else if (!strcmp(name, "integer")) r = xpc_int64_create((int64_t)strtoull(s, NULL, 0));
	else if (!strcmp(name, "real")) r = xpc_double_create(strtod(s, NULL));
	else if (!strcmp(name, "data")) r = base64(s);
	else if (!strcmp(name, "date")) {
		struct tm tm = { 0 };
		if (sscanf(s, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) == 6) {
			tm.tm_year -= 1900;
			tm.tm_mon--;
			r = xpc_date_create((int64_t)timegm(&tm) * 1000000000);
		}
	}
	free(s);
	return r;
}

XPC_EXPORT xpc_object_t xpc_create_from_plist(const void *data, size_t len)
{
	const uint8_t *p = data;
	if (len >= 40 && !memcmp(p, "bplist0", 7)) {
		const uint8_t *t = p + len - 32;
		struct bin b = { p, len - 32, 0, t[6], t[7], be(t + 8, 8), 100000 };
		uint64_t top = be(t + 16, 8);
		b.table = be(t + 24, 8);
		if (!b.osize || b.osize > 8 || !b.rsize || b.rsize > 8 || b.table >= b.n || b.count > (b.n - b.table) / b.osize) return NULL;
		return bin_object(&b, top, 0);
	}
	struct xml x = { data, (const char *)data + len };
	char n[16];
	bool close, empty;
	while (tag(&x, n, &close, &empty)) {
		if (close) return NULL;
		if (strcmp(n, "plist")) return xml_value(&x, n, empty, 0);
	}
	return NULL;
}
