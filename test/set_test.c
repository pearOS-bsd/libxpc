#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <uuid/uuid.h>
extern void xpc_connection_set_instance(xpc_connection_t, uuid_t);
extern void xpc_connection_set_oneshot_instance(xpc_connection_t, uuid_t);
extern void xpc_connection_set_non_launching(xpc_connection_t, bool);
extern void xpc_connection_set_privileged(xpc_connection_t);
int main(int argc, char **argv)
{
	xpc_connection_t c = xpc_connection_create_mach_service("org.pearos.noservice", NULL, 0);
	uuid_t u = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
	const char *w = argc > 1 ? argv[1] : "";
	if (!strcmp(w, "instance")) xpc_connection_set_instance(c, u);
	if (!strcmp(w, "oneshot")) xpc_connection_set_oneshot_instance(c, u);
	if (!strcmp(w, "nonlaunch")) xpc_connection_set_non_launching(c, true);
	if (!strcmp(w, "priv")) xpc_connection_set_privileged(c);
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) { });
	xpc_connection_resume(c);
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_connection_send_message(c, m);
	sleep(1);
	return 0;
}
