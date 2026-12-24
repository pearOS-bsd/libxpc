// SPDX-License-Identifier: BSD-2-Clause
// The classes of the XPC objects.  As on the Mac they are Objective-C classes below OS_object of libdispatch, so that xpc_retain, -retain,
// objc_retain and ARC are the same thing.  A type pointer (XPC_TYPE_*) is the class object itself (_xpc_type_X is an alias of the class).
#include "internal.h"
#include <objc/message.h>
#include <objc/runtime.h>

__attribute__((objc_root_class))
@interface OS_object {
@public
	Class isa;
	int ref_cnt;
	int xref_cnt;
}
- (void)dealloc;
@end

@interface OS_xpc_object : OS_object
@end

extern void *_os_object_alloc_realized(const void *cls, size_t size);

void *xpc_alloc(xpc_type_t cls, size_t size)
{
	struct xpc_obj *o = _os_object_alloc_realized(cls, size);
	if (!o) abort();
	// the class pointer itself, never a packed one: libobjc may give an instance a non-pointer isa (the retain count and flags in the same word), and
	// xpc_get_type answers this word.  Seen in the swift overlay: XPCSession's cancellation handler compares it with XPC_TYPE_RICH_ERROR and traps
	// (SIGILL in Calculator, System Settings, Notes at launch)
	*(Class *)o = (Class)cls;
	return o;
}

static id description_string(void *o)
{
	char *d = xpc_copy_description((xpc_object_t)o);
	Class s = objc_getClass("NSString");
	id r = nil;
	if (s) r = ((id (*)(Class, SEL, const char *))objc_msgSend)(s, sel_registerName("stringWithUTF8String:"), d);
	free(d);
	return r;
}

@implementation OS_xpc_object
// libdispatch ends an os_object with -dealloc when its last reference goes
- (void)dealloc { xpc_dispose_contents((xpc_object_t)self); [super dealloc]; }
- (id)description { return description_string((void *)self); }
- (id)debugDescription { return description_string((void *)self); }
@end

#define XPC_CLASS(n, id) @interface OS_xpc_##n : OS_xpc_object @end @implementation OS_xpc_##n @end
XPC_CLASSES(XPC_CLASS)

// libdispatch sends -_xref_dispose when the last external reference goes (internal ones may remain)
extern void _xpc_service_last_xref_cancel(xpc_object_t s);
@interface OS_xpc_service (PearXref) @end
@implementation OS_xpc_service (PearXref)
- (void)_xref_dispose
{
	_xpc_service_last_xref_cancel((xpc_object_t)self);
	struct objc_super up = { self, class_getSuperclass(objc_getClass("OS_xpc_service")) };
	((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&up, _cmd);
}
@end

// libxpc: objc_opt_isKindOfClass(object, [OS_xpc_object class]); NSXPC asks it before it takes a value for an xpc object
XPC_EXPORT bool xpc_is_kind_of_xpc_object4NSXPC(id o)
{
	extern bool objc_opt_isKindOfClass(id, Class);
	static Class base; if (!base) base = objc_getClass("OS_xpc_object");
	return base && objc_opt_isKindOfClass(o, base);
}
