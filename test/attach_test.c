// SPDX-License-Identifier: BSD-2-Clause
// xpc_service_set_attach_handler: the handler of a launchd service that is started: Apple's and ours print the same (test/run-mac.sh).  A job of the user is
// loaded, the handler is set, the job is kicked, the handler is told about the instance.
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern xpc_object_t xpc_service_create_from_specifier(const char *, dispatch_queue_t);
extern void xpc_service_set_attach_handler(xpc_object_t, void (^)(xpc_object_t));
extern int xpc_service_instance_get_type(xpc_object_t), xpc_service_instance_get_pid(xpc_object_t), xpc_service_instance_get_host_pid(xpc_object_t);
extern bool xpc_service_instance_is_configurable(xpc_object_t);
extern int xpc_service_kickstart(xpc_object_t, unsigned, int);
extern char *xpc_copy_clean_description(xpc_object_t);

extern void xpc_service_instance_set_context(xpc_object_t, void *), xpc_service_instance_set_finalizer_f(xpc_object_t, void (*)(void *));
static dispatch_semaphore_t gone;
static void finalizer(void *ctx) { printf("instance finalizer: %s\n", (const char *)ctx); dispatch_semaphore_signal(gone); }
static void child(const char *what, void (^body)(void))
{
	printf("%s: ", what); fflush(stdout);
	pid_t p = fork();
	if (!p) { alarm(20); body(); fflush(stdout); _exit(0); }
	int st = 0; waitpid(p, &st, 0);
	if (WIFSIGNALED(st)) printf("crashed (signal %d)\n", WTERMSIG(st)); else if (WEXITSTATUS(st)) printf("exit %d\n", WEXITSTATUS(st));
}
int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	char label[64], spec[128], plist[160], cmd[512];
	snprintf(label, sizeof label, "org.pearos.attachtest%d", getpid());
	snprintf(spec, sizeof spec, "gui/%d/%s", getuid(), label);
	snprintf(plist, sizeof plist, "/tmp/%s.plist", label);
	FILE *f = fopen(plist, "w");
	fprintf(f, "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>Label</key><string>%s</string><key>ProgramArguments</key><array><string>/bin/sleep</string><string>6</string></array></dict></plist>\n", label);
	fclose(f);
	snprintf(cmd, sizeof cmd, "env -u DYLD_LIBRARY_PATH launchctl bootstrap gui/%d %s", getuid(), plist);
	if (system(cmd)) { printf("no gui domain\n"); return 1; }
	dispatch_queue_t q = dispatch_queue_create("t", NULL);
	xpc_object_t svc = xpc_service_create_from_specifier(spec, q);
	dispatch_semaphore_t sem = dispatch_semaphore_create(0);
	gone = dispatch_semaphore_create(0);
	__block int pid_seen = 0, told = 0;
	xpc_service_set_attach_handler(svc, ^(xpc_object_t inst) {
		if (told++) return;	// launchd tells about the next instances too, when it likes
		xpc_service_instance_set_context(inst, "the context");
		xpc_service_instance_set_finalizer_f(inst, finalizer);
		pid_seen = xpc_service_instance_get_pid(inst);
		printf("attach handler: type %s, pid %s, host pid %d, configurable %d\n", xpc_type_get_name(xpc_get_type(inst)), pid_seen > 0 ? "set" : "unset", xpc_service_instance_get_host_pid(inst), xpc_service_instance_is_configurable(inst));
		dispatch_semaphore_signal(sem);
	});
	usleep(300000);
	snprintf(cmd, sizeof cmd, "env -u DYLD_LIBRARY_PATH launchctl kickstart gui/%d/%s >/dev/null 2>&1", getuid(), label);
	system(cmd);
	if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC))) printf("the handler was not called\n");
	if (dispatch_semaphore_wait(gone, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC))) printf("the finalizer was not called\n");
	usleep(1500000);	// the events of launchd for the instance that was kicked
	printf("handler pid is a running process: %d\n", pid_seen > 0 && kill(pid_seen, 0) == 0);
	child("set the handler again", ^{ xpc_service_set_attach_handler(svc, ^(xpc_object_t i) {}); printf("survived\n"); });
	xpc_service_set_attach_handler(svc, NULL);
	printf("handler reset\n");
	child("reset the handler again", ^{ xpc_service_set_attach_handler(svc, NULL); printf("survived\n"); });
	xpc_object_t svc2 = xpc_service_create_from_specifier(spec, q);
	child("reset a handler that was never set", ^{ xpc_service_set_attach_handler(svc2, NULL); printf("survived\n"); });
	const char *sp = spec;
	child("release a service with a handler", ^{
		xpc_object_t s3 = xpc_service_create_from_specifier(sp, q);
		xpc_service_set_attach_handler(s3, ^(xpc_object_t i) {});
		xpc_release(s3); xpc_release(svc2); usleep(500000); printf("survived\n");
	});
	snprintf(cmd, sizeof cmd, "env -u DYLD_LIBRARY_PATH launchctl bootout gui/%d/%s >/dev/null 2>&1; rm -f %s", getuid(), label, plist);
	system(cmd);
	return 0;
}
