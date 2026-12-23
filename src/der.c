// SPDX-License-Identifier: BSD-2-Clause
// Entitlements in DER (CoreEntitlements): xpc_create_from_ce_der, xpc_create_from_ce_der_with_key and the entitlements of the process itself.  Format read from
// the bytes csops(CS_OPS_DER_ENTITLEMENTS_BLOB) gives on macOS 26.7.2: [APPLICATION 0] { INTEGER version 1, [CONTEXT 16] { SEQUENCE { UTF8String key, value }* } }; a value is
// BOOLEAN, INTEGER, UTF8String, OCTET STRING (data), SEQUENCE (array) or [CONTEXT 16] (dictionary).  Measured with test/der_test.c (Apple's library on the
// launchd blob of the machine and the entitlements of the test itself).
#include "internal.h"
#include <errno.h>
#include <dispatch/dispatch.h>

extern int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);
extern xpc_object_t xpc_dictionary_create(const char *const *, const xpc_object_t *, size_t);
extern xpc_object_t xpc_array_create(const xpc_object_t *, size_t);
extern void xpc_array_append_value(xpc_object_t, xpc_object_t);
extern xpc_object_t xpc_bool_create(bool);
extern xpc_object_t xpc_int64_create(int64_t);
extern xpc_object_t xpc_string_create(const char *);
extern xpc_object_t xpc_data_create(const void *, size_t);
extern void xpc_dictionary_set_value(xpc_object_t, const char *, xpc_object_t);
extern xpc_object_t xpc_dictionary_get_value(xpc_object_t, const char *);
extern const void *xpc_data_get_bytes_ptr(xpc_object_t);
extern size_t xpc_data_get_length(xpc_object_t);

struct der { const uint8_t *p, *end; };
// one TLV: tag, content; false when it does not fit
static bool der_next(struct der *d, uint8_t *tag, struct der *content)
{
	if (d->end - d->p < 2) return false;
	*tag = d->p[0];
	size_t len = d->p[1], hdr = 2;
	if (len & 0x80) {
		size_t n = len & 0x7f;
		if (n == 0 || n > 4 || (size_t)(d->end - d->p) < 2 + n) return false;
		len = 0;
		for (size_t i = 0; i < n; i++) len = len << 8 | d->p[2 + i];
		hdr += n;
	}
	if ((size_t)(d->end - d->p) < hdr + len) return false;
	content->p = d->p + hdr;
	content->end = content->p + len;
	d->p += hdr + len;
	return true;
}
static xpc_object_t der_value(uint8_t tag, struct der c, int depth);
static xpc_object_t der_dictionary(struct der c, int depth)
{
	xpc_object_t r = xpc_dictionary_create(NULL, NULL, 0);
	while (c.p < c.end) {
		uint8_t t; struct der e;
		if (!der_next(&c, &t, &e) || t != 0x30) goto bad;
		uint8_t kt, vt; struct der k, v;
		if (!der_next(&e, &kt, &k) || kt != 0x0c || !der_next(&e, &vt, &v) || e.p != e.end) goto bad;
		char *key = strndup((const char *)k.p, (size_t)(k.end - k.p));
		xpc_object_t val = der_value(vt, v, depth + 1);
		if (!val) { free(key); goto bad; }
		xpc_dictionary_set_value(r, key, val);
		xpc_release(val);
		free(key);
	}
	return r;
bad:
	xpc_release(r);
	return NULL;
}
static xpc_object_t der_value(uint8_t tag, struct der c, int depth)
{
	if (depth > 64) return NULL;
	switch (tag) {
	case 0x01: return c.end - c.p == 1 ? xpc_bool_create(c.p[0] != 0) : NULL;
	case 0x02: {
		if (c.end == c.p || c.end - c.p > 8) return NULL;
		int64_t v = (c.p[0] & 0x80) ? -1 : 0;
		for (const uint8_t *p = c.p; p < c.end; p++) v = (int64_t)((uint64_t)v << 8 | *p);
		return xpc_int64_create(v);
	}
	case 0x0c: { char *s = strndup((const char *)c.p, (size_t)(c.end - c.p)); xpc_object_t o = xpc_string_create(s); free(s); return o; }
	case 0x04: return xpc_data_create(c.p, (size_t)(c.end - c.p));
	case 0x30: {
		xpc_object_t a = xpc_array_create(NULL, 0);
		while (c.p < c.end) {
			uint8_t t; struct der e;
			xpc_object_t v;
			if (!der_next(&c, &t, &e) || !(v = der_value(t, e, depth + 1))) { xpc_release(a); return NULL; }
			xpc_array_append_value(a, v);
			xpc_release(v);
		}
		return a;
	}
	case 0xb0: return der_dictionary(c, depth);
	default: return NULL;
	}
}
// the whole blob: [APPLICATION 0] { version, dictionary }
static xpc_object_t der_entitlements(const void *bytes, size_t len)
{
	struct der d = { bytes, (const uint8_t *)bytes + len };
	uint8_t t; struct der top;
	if (!bytes || !der_next(&d, &t, &top) || t != 0x70 || d.p != d.end) return NULL;
	struct der v; uint8_t vt, dt; struct der dict;
	if (!der_next(&top, &vt, &v) || vt != 0x02 || !der_next(&top, &dt, &dict) || dt != 0xb0 || top.p != top.end) return NULL;
	return der_dictionary(dict, 0);
}
XPC_EXPORT xpc_object_t xpc_create_from_ce_der(const void *bytes, size_t len) { return der_entitlements(bytes, len); }
XPC_EXPORT xpc_object_t xpc_create_from_ce_der_with_key(const void *bytes, size_t len, const char *key)
{
	xpc_object_t d = der_entitlements(bytes, len);
	if (!d) return NULL;
	xpc_object_t v = xpc_dictionary_get_value(d, key), r = v ? xpc_retain(v) : NULL;
	xpc_release(d);
	return r;
}

/* ---- the entitlements of this process (libxpc: _xpc_runtime_get_entitlements_data, _xpc_runtime_get_self_entitlements): once, from csops(16) ---- */
static xpc_object_t self_data, self_entitlements;
static pthread_once_t data_once = PTHREAD_ONCE_INIT, ent_once = PTHREAD_ONCE_INIT;
static void data_fn(void)
{
	size_t n = 0x408;
	for (int again = 0; again < 2; again++) {
		uint8_t *b = calloc(1, n);
		int r = csops(getpid(), 16, b, n);
		size_t len = (size_t)b[4] << 24 | (size_t)b[5] << 16 | (size_t)b[6] << 8 | b[7];
		if (r && errno == ERANGE && !again && len > 8 && len < 16u * 1024 * 1024) { free(b); n = len; continue; }
		if (!r && len > 8 && len <= n && (b[0] | b[1] | b[2] | b[3])) self_data = xpc_data_create(b + 8, len - 8);
		free(b);
		return;
	}
}
XPC_EXPORT xpc_object_t _xpc_runtime_get_entitlements_data(void) { pthread_once(&data_once, data_fn); return self_data; }
static void ent_fn(void)
{
	xpc_object_t d = _xpc_runtime_get_entitlements_data();
	if (d) self_entitlements = xpc_create_from_ce_der(xpc_data_get_bytes_ptr(d), xpc_data_get_length(d));
	else self_entitlements = xpc_dictionary_create(NULL, NULL, 0);
}
XPC_EXPORT xpc_object_t _xpc_runtime_get_self_entitlements(void) { pthread_once(&ent_once, ent_fn); return self_entitlements; }
