// xpc_array_set_pointer / xpc_array_get_pointer (exchangesyncd calls the first): same answers as Apple's
#include <xpc/xpc.h>
#include <stdio.h>
extern struct _xpc_type_s _xpc_type_pointer;
extern void xpc_array_set_pointer(xpc_object_t, size_t, void *);
extern void *xpc_array_get_pointer(xpc_object_t, size_t);
extern void *xpc_pointer_get_value(xpc_object_t);
int main(void)
{
	int x;
	xpc_object_t a = xpc_array_create(NULL, 0);
	xpc_array_set_pointer(a, XPC_ARRAY_APPEND, &x);
	xpc_array_set_string(a, XPC_ARRAY_APPEND, "s");
	printf("xpc_pointer_get_value: %d\n", xpc_pointer_get_value(xpc_array_get_value(a, 0)) == &x);
	printf("count %zu\n", xpc_array_get_count(a));
	printf("first is x: %d, string as pointer is NULL: %d, out of range is NULL: %d\n", xpc_array_get_pointer(a, 0) == &x, xpc_array_get_pointer(a, 1) == NULL, xpc_array_get_pointer(a, 9) == NULL);
	printf("type of first: %s\n", xpc_get_type(xpc_array_get_value(a, 0)) == (xpc_type_t)&_xpc_type_pointer ? "pointer" : "other");
	char *d = xpc_copy_description(a);
	printf("%s\n", d ? "described" : "no description");
	return 0;
}
