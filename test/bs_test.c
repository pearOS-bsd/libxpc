#include <unistd.h>
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern kern_return_t bootstrap_register2(mach_port_t, name_t, mach_port_t, uint64_t);
extern kern_return_t bootstrap_check_in2(mach_port_t, const name_t, mach_port_t *, uint64_t);
extern kern_return_t bootstrap_look_up_per_user(mach_port_t, const name_t, uid_t, mach_port_t *);
extern kern_return_t bootstrap_get_root(mach_port_t, mach_port_t *);
extern kern_return_t bootstrap_unprivileged(mach_port_t, mach_port_t *);
extern kern_return_t bootstrap_status(mach_port_t, name_t, bootstrap_status_t *);
extern kern_return_t bootstrap_create_service(mach_port_t, name_t, mach_port_t *);
extern kern_return_t bootstrap_create_server(mach_port_t, cmd_t, uid_t, boolean_t, mach_port_t *);
extern kern_return_t bootstrap_info(mach_port_t, name_array_t *, mach_msg_type_number_t *, name_array_t *, mach_msg_type_number_t *, bootstrap_status_array_t *, mach_msg_type_number_t *);
#define P(x) do { kern_return_t kr = (x); printf("%-44s -> %d (%s)\n", #x, kr, kr ? bootstrap_strerror(kr) : "ok"); } while (0)
int main(void)
{
	mach_port_t rp, sp = MACH_PORT_NULL, out = MACH_PORT_NULL; uint64_t fl = 0; bootstrap_status_t st = 0;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &rp);
	mach_port_insert_right(mach_task_self(), rp, rp, MACH_MSG_TYPE_MAKE_SEND);
	P(bootstrap_register(bootstrap_port, "org.pearos.bs.reg1", rp));
	P(bootstrap_register2(bootstrap_port, "org.pearos.bs.reg2", rp, 0));
	P(bootstrap_register2(bootstrap_port, "org.pearos.bs.reg3", rp, 1));
	P(bootstrap_check_in2(bootstrap_port, "org.pearos.bs.nope", &out, 0));
	P(bootstrap_check_in2(bootstrap_port, "org.pearos.bs.nope", &out, 0));
	P(bootstrap_look_up_per_user(bootstrap_port, "org.pearos.bs.nope", getuid(), &out));
	P(bootstrap_get_root(bootstrap_port, &out));
	P(bootstrap_unprivileged(bootstrap_port, &out));
	P(bootstrap_status(bootstrap_port, "org.pearos.bs.nope", &st));
	P(bootstrap_status(bootstrap_port, "com.apple.system.notification_center", &st)); printf("status %d\n", st);
	P(bootstrap_create_service(bootstrap_port, "org.pearos.bs.svc", &out));
	P(bootstrap_create_server(bootstrap_port, "/usr/bin/true", getuid(), 0, &out));
	name_array_t a; mach_msg_type_number_t an, bn, cn; name_array_t b; bootstrap_status_array_t c;
	P(bootstrap_info(bootstrap_port, &a, &an, &b, &bn, &c, &cn));
	return 0;
}
