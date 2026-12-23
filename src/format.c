// SPDX-License-Identifier: BSD-2-Clause
// xpc_create_with_format, xpc_create_reply_with_format and the _and_arguments forms.  The grammar is the one of Apple's parser (macOS 26.7.2, libxpc
// __create_with_format_and_arguments and its blocks, decompiled; the table of the specifiers is _xpc_format_specifiers_lookup, a perfect hash); every rule
// was measured with test/format_test.c (Apple's library and ours must print the same):
//
//   top      '{' dictionary   |   '[' array   |   string '(' elements ')'  (an array whose first element is the string)      white space is skipped
//   array    '[' element {',' element} ']'        an element is  value  followed by  ','  or the end  (a ',' before ']' is allowed, so is ',,': an empty string)
//   dict     '{' key ':' value {',' key ':' value} '}'
//   value    '{' dictionary '}'  |  '[' array ']'  |  '%' specifier [suffix]  |  string
//   string   'text' "text" `text` ~text~ \text\ (up to the same character, no escapes)  or a bare word of letters, digits and !-_;./?  (it may be empty)
//   specifier  int uint int64 uint64 bool double date fd uuid string data/length (pointer, then length) value array dictionary release-value release-array
//              release-dictionary (the object is released after it was added); int and uint read an int, the others a 64 bit value
//   suffix   '*' (zero or more) '+' (one or more): in an array only, for value string uuid data/length and their release forms: the arguments are read until
//            a NULL pointer; 'bool' 'date' 'double' 'fd' 'int' 'uint' 'int64' 'uint64' refuse a suffix
// The mistakes: the library's API misuse (SIGILL: unknown specifier, a suffix where it is not allowed, a NULL argument, 'one or more' without one, a reply
// format that is not a dictionary) or an assertion failure (SIGABRT: a character that the grammar does not allow).  What Apple's parser does at the end of the
// format string (it reads on, past the terminator) is not defined: this one stops with the assertion.
#include "internal.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>

xpc_object_t xpc_dictionary_create_reply(xpc_object_t m);
void xpc_array_set_value(xpc_object_t a, size_t i, xpc_object_t v);
void xpc_array_set_bool(xpc_object_t a, size_t i, bool v);
void xpc_array_set_int64(xpc_object_t a, size_t i, int64_t v);
void xpc_array_set_uint64(xpc_object_t a, size_t i, uint64_t v);
void xpc_array_set_double(xpc_object_t a, size_t i, double v);
void xpc_array_set_date(xpc_object_t a, size_t i, int64_t v);
void xpc_array_set_string(xpc_object_t a, size_t i, const char *v);
void xpc_array_set_uuid(xpc_object_t a, size_t i, const unsigned char u[16]);
void xpc_array_set_data(xpc_object_t a, size_t i, const void *p, size_t n);
void xpc_array_set_fd(xpc_object_t a, size_t i, int fd);
void xpc_dictionary_set_bool(xpc_object_t d, const char *key, bool v);
void xpc_dictionary_set_double(xpc_object_t d, const char *key, double v);
void xpc_dictionary_set_date(xpc_object_t d, const char *key, int64_t v);
void xpc_dictionary_set_data(xpc_object_t d, const char *key, const void *p, size_t n);
void xpc_dictionary_set_fd(xpc_object_t d, const char *key, int fd);

enum kind { K_VALUE = 1, K_BOOL, K_DATA, K_DATE, K_DOUBLE, K_FD, K_INT, K_STRING, K_UINT, K_UUID };
static const struct spec { const char *name; int release; int wide; enum kind kind; } specs[] = {
	{ "int", 0, 0, K_INT }, { "uint", 0, 0, K_UINT }, { "array", 0, 0, K_VALUE }, { "date", 0, 0, K_DATE }, { "value", 0, 0, K_VALUE },
	{ "double", 0, 0, K_DOUBLE }, { "fd", 0, 0, K_FD }, { "dictionary", 0, 0, K_VALUE }, { "uuid", 0, 0, K_UUID }, { "bool", 0, 0, K_BOOL },
	{ "release-array", 1, 0, K_VALUE }, { "data/length", 0, 0, K_DATA }, { "release-value", 1, 0, K_VALUE }, { "int64", 0, 1, K_INT },
	{ "uint64", 0, 1, K_UINT }, { "release-dictionary", 1, 0, K_VALUE }, { "string", 0, 0, K_STRING },
};
static const struct spec *spec_lookup(const char *name, size_t len)
{
	for (size_t i = 0; i < sizeof specs / sizeof *specs; i++) if (strlen(specs[i].name) == len && !memcmp(specs[i].name, name, len)) return &specs[i];
	return NULL;
}

struct fmt {
	const char *s;		// the format as the caller wrote it: the structure is read from here
	char *buf;		// a copy: the tokens are cut out of it
	size_t pos;
	va_list *ap;
};
static void assertion(const char *what) __attribute__((noreturn));
static void assertion(const char *what) { fprintf(stderr, "assertion failure: \"%s\" -> 0\n", what); abort(); }	// measured: SIGABRT
static void skip_space(struct fmt *f) { while (f->s[f->pos] && isspace((unsigned char)f->s[f->pos])) f->pos++; }
// the character c (if c is not 0), then the white space
static void expect(struct fmt *f, char c, const char *what)
{
	if (c) { if (f->s[f->pos] != c) assertion(what); f->pos++; }
	skip_space(f);
}
static const char *quoted(struct fmt *f, char q)
{
	expect(f, q, "format[foi] == delimiter");
	size_t start = f->pos;
	while (f->s[f->pos] && f->s[f->pos] != q) f->pos++;
	f->buf[f->pos] = 0;
	expect(f, q, "format[foi] == delimiter");
	return f->buf + start;
}
static const char *bare(struct fmt *f)
{
	size_t start = f->pos;
	for (;;) {
		unsigned char c = f->s[f->pos];
		if (isalnum(c) || (c && strchr("!-_;./?", c))) f->pos++; else break;
	}
	f->buf[f->pos] = 0;
	skip_space(f);
	return f->buf + start;
}
static const char *string(struct fmt *f)
{
	char c = f->s[f->pos];
	if (!c) assertion("format[foi] == delimiter");	// Apple's parser goes on past the end of the string here
	return c && strchr("'\"`~\\", c) ? quoted(f, c) : bare(f);
}
static void value_of(struct fmt *f, xpc_object_t arr, xpc_object_t dict, const char *key);
static void elements(struct fmt *f, xpc_object_t arr, const char *delim);

static void dictionary(struct fmt *f, xpc_object_t d)
{
	expect(f, '{', "format[foi] == delimiter");
	while (f->s[f->pos] != '}') {
		const char *key = string(f);
		expect(f, ':', "format[foi] == delimiter");
		value_of(f, NULL, d, key);
		char c = f->s[f->pos];
		if (c == ',') expect(f, ',', "format[foi] == delimiter"); else if (c != '}') assertion("format[foi] == '}'");
	}
	expect(f, '}', "format[foi] == delimiter");
}
// the value after "%name" of a dictionary: one argument
static void dict_spec(struct fmt *f, const struct spec *sp, xpc_object_t d, const char *key)
{
	va_list *ap = f->ap;
	bool null = false;
	switch (sp->kind) {
	case K_VALUE: { xpc_object_t v = va_arg(*ap, xpc_object_t); if (!v) null = true; else { xpc_dictionary_set_value(d, key, v); if (sp->release) xpc_release(v); } break; }
	case K_BOOL: xpc_dictionary_set_bool(d, key, va_arg(*ap, int) != 0); break;
	case K_DATA: { const void *p = va_arg(*ap, const void *); size_t n; if (!p) null = true; else { n = va_arg(*ap, size_t); xpc_dictionary_set_data(d, key, p, n); } break; }
	case K_DATE: xpc_dictionary_set_date(d, key, va_arg(*ap, int64_t)); break;
	case K_DOUBLE: xpc_dictionary_set_double(d, key, va_arg(*ap, double)); break;
	case K_FD: xpc_dictionary_set_fd(d, key, va_arg(*ap, int)); break;
	case K_INT: xpc_dictionary_set_int64(d, key, sp->wide ? va_arg(*ap, int64_t) : (int64_t)va_arg(*ap, int)); break;
	case K_UINT: xpc_dictionary_set_uint64(d, key, sp->wide ? va_arg(*ap, uint64_t) : (uint64_t)va_arg(*ap, unsigned int)); break;
	case K_STRING: { const char *s = va_arg(*ap, const char *); if (!s) null = true; else xpc_dictionary_set_string(d, key, s); break; }
	case K_UUID: { const unsigned char *u = va_arg(*ap, const unsigned char *); if (!u) null = true; else xpc_dictionary_set_uuid(d, key, u); break; }
	}
	if (null) xpc_api_misuse("Null required format arg!");
}
// one argument for an array; false when the argument was NULL (the end of a '*' or '+' list)
static bool array_spec(struct fmt *f, const struct spec *sp, xpc_object_t a)
{
	va_list *ap = f->ap;
	switch (sp->kind) {
	case K_VALUE: { xpc_object_t v = va_arg(*ap, xpc_object_t); if (!v) return false; xpc_array_set_value(a, (size_t)-1, v); if (sp->release) xpc_release(v); return true; }
	case K_BOOL: xpc_array_set_bool(a, (size_t)-1, va_arg(*ap, int) != 0); return true;
	case K_DATA: { const void *p = va_arg(*ap, const void *); if (!p) return false; size_t n = va_arg(*ap, size_t); xpc_array_set_data(a, (size_t)-1, p, n); return true; }
	case K_DATE: xpc_array_set_date(a, (size_t)-1, va_arg(*ap, int64_t)); return true;
	case K_DOUBLE: xpc_array_set_double(a, (size_t)-1, va_arg(*ap, double)); return true;
	case K_FD: xpc_array_set_fd(a, (size_t)-1, va_arg(*ap, int)); return true;
	case K_INT: xpc_array_set_int64(a, (size_t)-1, sp->wide ? va_arg(*ap, int64_t) : (int64_t)va_arg(*ap, int)); return true;
	case K_UINT: xpc_array_set_uint64(a, (size_t)-1, sp->wide ? va_arg(*ap, uint64_t) : (uint64_t)va_arg(*ap, unsigned int)); return true;
	case K_STRING: { const char *s = va_arg(*ap, const char *); if (!s) return false; xpc_array_set_string(a, (size_t)-1, s); return true; }
	case K_UUID: { const unsigned char *u = va_arg(*ap, const unsigned char *); if (!u) return false; xpc_array_set_uuid(a, (size_t)-1, u); return true; }
	}
	return false;
}
static void rest_refused(const struct spec *sp)
{
	char buf[96];
	const char *n = sp->kind == K_BOOL ? "bool" : sp->kind == K_DATE ? "date" : sp->kind == K_DOUBLE ? "double" : sp->kind == K_FD ? "fd" : sp->kind == K_INT ? "int{64}" : "uint{64}";
	snprintf(buf, sizeof buf, "Invalid rest suffix for '%s' format specifier!", n);
	xpc_api_misuse(buf);
}
// a value: of an array (arr) or of a dictionary under key
static void value_of(struct fmt *f, xpc_object_t arr, xpc_object_t dict, const char *key)
{
	char c = f->s[f->pos];
	if (c == '{' || c == '[') {
		xpc_object_t o = c == '{' ? xpc_dictionary_create(NULL, NULL, 0) : xpc_array_create(NULL, 0);
		if (arr) xpc_array_set_value(arr, (size_t)-1, o); else xpc_dictionary_set_value(dict, key, o);
		if (c == '{') dictionary(f, o); else elements(f, o, "[]");
		xpc_release(o);
	} else if (c == '%') {
		f->pos++;
		const char *name = bare(f);
		size_t n = strlen(name);
		if (!n) assertion("speclen > 0");
		char suffix = f->s[f->pos];
		bool rest = suffix == '*' || suffix == '+';
		if (rest) expect(f, suffix, "format[foi] == delimiter");
		if (rest && !arr) xpc_api_misuse("Invalid rest suffix in dictionary element format specifier!");
		const struct spec *sp = spec_lookup(name, n);
		if (!sp) xpc_api_misuse("Invalid format specifier!");
		if (!arr) dict_spec(f, sp, dict, key);
		else {
			if (rest && sp->kind != K_VALUE && sp->kind != K_DATA && sp->kind != K_STRING && sp->kind != K_UUID) rest_refused(sp);
			unsigned count = 0;
			if (rest) { while (array_spec(f, sp, arr)) count++; } else if (array_spec(f, sp, arr)) count = 1;
			if ((!rest || suffix == '+') && !count) xpc_api_misuse("Missing required format arg!");
		}
	} else {
		const char *s = string(f);
		if (arr) xpc_array_set_string(arr, (size_t)-1, s); else xpc_dictionary_set_string(dict, key, s);
	}
	if (!arr) return;
	c = f->s[f->pos];
	if (c == ',') expect(f, ',', "format[foi] == delimiter"); else if (c && c != ')' && c != ']') assertion("(bool)strchr(\"])\", format[foi])");
}
static void elements(struct fmt *f, xpc_object_t arr, const char *delim)
{
	expect(f, delim[0], "format[foi] == delimiter");
	while (f->s[f->pos] != delim[1]) {
		if (!f->s[f->pos]) assertion("format[foi] == delimiter");	// Apple's parser goes on past the end of the string here
		value_of(f, arr, NULL, NULL);
	}
	expect(f, delim[1], "format[foi] == delimiter");
}

static xpc_object_t create(xpc_object_t original, const char *format, va_list *ap)
{
	struct fmt f = { format, strdup(format), 0, ap };
	if (!f.buf) abort();
	skip_space(&f);
	xpc_object_t r;
	if (f.s[f.pos] == '{') {
		r = original ? xpc_dictionary_create_reply(original) : xpc_dictionary_create(NULL, NULL, 0);
		dictionary(&f, r);
	} else {
		if (original) xpc_api_misuse("Reply format must specify a dictionary!");
		r = xpc_array_create(NULL, 0);
		if (f.s[f.pos] == '[') elements(&f, r, "[]");
		else { xpc_array_set_string(r, (size_t)-1, string(&f)); elements(&f, r, "()"); }
	}
	free(f.buf);
	return r;
}
XPC_EXPORT xpc_object_t xpc_create_with_format_and_arguments(const char *format, va_list ap)
{
	va_list cp; va_copy(cp, ap);
	xpc_object_t r = create(NULL, format, &cp);
	va_end(cp);
	return r;
}
XPC_EXPORT xpc_object_t xpc_create_reply_with_format_and_arguments(xpc_object_t original, const char *format, va_list ap)
{
	va_list cp; va_copy(cp, ap);
	xpc_object_t r = create(original, format, &cp);
	va_end(cp);
	return r;
}
XPC_EXPORT xpc_object_t xpc_create_with_format(const char *format, ...)
{
	va_list ap; va_start(ap, format);
	xpc_object_t r = xpc_create_with_format_and_arguments(format, ap);
	va_end(ap);
	return r;
}
XPC_EXPORT xpc_object_t xpc_create_reply_with_format(xpc_object_t original, const char *format, ...)
{
	va_list ap; va_start(ap, format);
	xpc_object_t r = xpc_create_reply_with_format_and_arguments(original, format, ap);
	va_end(ap);
	return r;
}
