// SPDX-License-Identifier: BSD-2-Clause
// xpc_extension_type_init: the table of an extension type of the remote (RemoteXPC) objects.  Apple's library (macOS 26.7.2, decompiled) fills a 0xa0 byte table:
// the name, and the functions of every extension object until the type says otherwise: copy (answers NULL), equal (the same object), hash (the address),
// serialize (syslog "Extension objects cannot be serialized."), deserialize (NULL), wire length (-1); description and debug description are those of the type's
// own table (xpc_install_remote_hooks), none until a remote implementation installs it.
#include "internal.h"
#include <syslog.h>

static void *ext_copy(void *o) { (void)o; return NULL; }
static bool ext_equal(void *a, void *b) { return a == b; }
static size_t ext_hash(void *o) { return (size_t)o; }
static size_t ext_desc(void *o, char *buf, size_t n) { (void)o; (void)buf; (void)n; return 0; }
static void ext_serialize(void *o, void *s) { (void)o; (void)s; syslog(LOG_ERR, "Extension objects cannot be serialized."); }
static void *ext_deserialize(void *s) { (void)s; return NULL; }
static size_t ext_wire_length(void *o) { (void)o; return (size_t)-1; }

struct ext_type {
	void *version;			// 0x00
	const void *name;		// 0x08
	void *copy, *equal, *hash;	// 0x10 0x18 0x20
	void *reserved1;		// 0x28
	void *desc, *debug_desc;	// 0x30 0x38
	void *reserved2;		// 0x40
	void *serialize, *deserialize, *wire_length;	// 0x48 0x50 0x58
	char rest[0x40];		// 0x60..0x9f
};
XPC_EXPORT void xpc_extension_type_init(struct ext_type *t, const void *name)
{
	t->version = NULL;
	t->name = name;
	t->copy = (void *)ext_copy; t->equal = (void *)ext_equal; t->hash = (void *)ext_hash;
	t->reserved1 = NULL;
	t->desc = (void *)ext_desc; t->debug_desc = (void *)ext_desc;
	t->reserved2 = NULL;
	t->serialize = (void *)ext_serialize; t->deserialize = (void *)ext_deserialize; t->wire_length = (void *)ext_wire_length;
	memset(t->rest, 0, sizeof t->rest);
}
