#include <dlfcn.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
static sigjmp_buf jb;
static void h(int s) { siglongjmp(jb, 1); }
int main(int argc, char **argv)
{
	signal(SIGSEGV, h); signal(SIGBUS, h);
	char line[256];
	while (fgets(line, sizeof line, stdin)) {
		line[strcspn(line, "\n")] = 0;
		void *p = dlsym(RTLD_DEFAULT, line);
		if (!p) { printf("%s\tMISSING\n", line); continue; }
		if (strstr(line, "INTERVAL_")) { printf("%s\tINT64\t%lld\n", line, *(long long *)p); continue; }	// values, not pointers
		if (sigsetjmp(jb, 1)) { printf("%s\tPTR-NOT-STRING\n", line); continue; }
		const char *s = *(const char **)p;
		if (!s) { printf("%s\tNULL\n", line); continue; }
		int ok = 1, i;
		for (i = 0; i < 200 && s[i]; i++) if (!isprint((unsigned char)s[i])) ok = 0;
		if (ok && i > 0) printf("%s\tSTR\t%s\n", line, s); else printf("%s\tRAW\t%016lx\n", line, *(unsigned long *)p);
	}
	return 0;
}
