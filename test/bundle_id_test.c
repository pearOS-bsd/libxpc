// xpc_connection_copy_bundle_id on connections to services (launchd's attributes of the peer); NULL for most of them.  Apple's and ours must print the same.
#include <xpc/xpc.h>
#include <stdio.h>
#include <stdlib.h>
extern char *xpc_connection_copy_bundle_id(xpc_connection_t);
extern int xpc_is_kind_of_xpc_object4NSXPC(void *);
int main(int argc, char **argv)
{
	const char *names[] = { "com.apple.cfprefsd.daemon", "com.apple.cfprefsd.agent", "com.apple.containermanagerd", "org.pearos.no.such.service" };
	for (int i = 0; i < 4; i++) {
		xpc_connection_t c = xpc_connection_create_mach_service(names[i], NULL, 0);
		xpc_connection_set_event_handler(c, ^(xpc_object_t e) {});
		char *before = xpc_connection_copy_bundle_id(c);
		xpc_connection_resume(c);
		xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, xpc_dictionary_create(NULL, NULL, 0));
		char *after = xpc_connection_copy_bundle_id(c);
		printf("%s: before %s after %s reply %s\n", names[i], before ? before : "(null)", after ? after : "(null)", xpc_get_type(r) == XPC_TYPE_ERROR ? "error" : "dictionary");
		xpc_connection_cancel(c);
	}
	xpc_object_t d = xpc_dictionary_create(NULL, NULL, 0);
	printf("kind of xpc object: dictionary %d, NULL %d\n", xpc_is_kind_of_xpc_object4NSXPC(d), xpc_is_kind_of_xpc_object4NSXPC(NULL));
	return 0;
}
