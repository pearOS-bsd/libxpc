#include <xpc/xpc.h>
#include <stdio.h>
#include <stdlib.h>
#include <uuid/uuid.h>
#include <mach/mach.h>
extern char *xpc_copy_short_description(xpc_object_t);
extern char *xpc_copy_clean_description(xpc_object_t);
extern char *xpc_copy_debug_description(xpc_object_t);
static void show(const char *n, xpc_object_t o)
{
	printf("[%s]\n short: %s\n clean: %s\n", n, xpc_copy_short_description(o), xpc_copy_clean_description(o));
}
int main(void)
{
	show("int", xpc_int64_create(-3)); show("uint", xpc_uint64_create(7)); show("bool", xpc_bool_create(true)); show("double", xpc_double_create(2.5));
	show("string", xpc_string_create("pear")); show("data", xpc_data_create("abc", 3)); show("null", xpc_null_create());
	xpc_object_t a = xpc_array_create(NULL, 0); xpc_array_append_value(a, xpc_int64_create(1)); show("array", a);
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_string(d, "k", "v"); show("dict", d);
	show("date", xpc_date_create(1700000000000000000));
	show("error", XPC_ERROR_CONNECTION_INVALID);
	uuid_t u = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 }; show("uuid", xpc_uuid_create(u));
	xpc_object_t n = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_value(n, "arr", a); 
	xpc_object_t a2 = xpc_array_create(NULL, 0); xpc_array_append_value(a2, d); xpc_array_append_value(a2, a); xpc_array_append_value(a2, xpc_string_create("s")); show("nested array", a2);
	xpc_object_t one = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_value(one, "x", n); show("nested dict", one);
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_value(m, "d", d); show("dict of dict", m);
	xpc_object_t m2 = xpc_dictionary_create(NULL, NULL, 0); xpc_dictionary_set_data(m2, "d", "xy", 2); show("dict of data", m2);
	show("empty array", xpc_array_create(NULL, 0)); show("empty dict", xpc_dictionary_create(NULL, NULL, 0)); show("empty data", xpc_data_create("", 0)); show("empty string", xpc_string_create(""));
	show("negative double", xpc_double_create(-0.5)); show("big uint", xpc_uint64_create(~0ull)); show("false", xpc_bool_create(false));
	return 0;
}
