// interposes mach_msg / mach_msg_overwrite: prints id, size and printable bytes of what is sent
#include <mach/mach.h>
#include <stdio.h>
#include <ctype.h>
#include <unistd.h>
#define INTERPOSE(r, o) __attribute__((used)) static struct { const void *a, *b; } _ip_##o __attribute__((section("__DATA,__interpose"))) = { (const void *)(r), (const void *)(o) }
static void dump(const char *w, mach_msg_header_t *h)
{
	if (!h) return;
	char buf[8192]; int n = 0; unsigned char *p = (unsigned char *)h;
	for (unsigned i = 0; i < h->msgh_size && n < 8000; i++) buf[n++] = isprint(p[i]) ? p[i] : '.';
	buf[n] = 0;
	if (h->msgh_size < 400) { fprintf(stderr, "HEX %s id 0x%x:", w, h->msgh_id); for (unsigned i = 24; i < h->msgh_size; i++) fprintf(stderr, "%s%02x", (i - 24) % 4 ? "" : " ", p[i]); fprintf(stderr, "\n"); }
	fprintf(stderr, "SPY[%d] %s id 0x%x size %u: %s\n", getpid(), w, h->msgh_id, h->msgh_size, buf);
}
mach_msg_return_t my_mach_msg(mach_msg_header_t *m, mach_msg_option_t o, mach_msg_size_t s, mach_msg_size_t r, mach_port_name_t rp, mach_msg_timeout_t t, mach_port_name_t n)
{
	if (o & MACH_SEND_MSG) dump("send", m);
	mach_msg_return_t kr = mach_msg(m, o, s, r, rp, t, n);
	if ((o & MACH_RCV_MSG) && !kr) dump("recv", m);
	return kr;
}
mach_msg_return_t my_overwrite(mach_msg_header_t *m, mach_msg_option_t o, mach_msg_size_t s, mach_msg_size_t r, mach_port_name_t rp, mach_msg_timeout_t t, mach_port_name_t n, mach_msg_header_t *rm, mach_msg_size_t rs)
{
	if (o & MACH_SEND_MSG) dump("send", m);
	mach_msg_return_t kr = mach_msg_overwrite(m, o, s, r, rp, t, n, rm, rs);
	if ((o & MACH_RCV_MSG) && !kr) dump("recv", rm ? rm : m);
	return kr;
}
INTERPOSE(my_mach_msg, mach_msg);
INTERPOSE(my_overwrite, mach_msg_overwrite);
