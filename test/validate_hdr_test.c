// SPDX-License-Identifier: BSD-2-Clause
// xpc_receive_mach_msg_validate_hdr over ids, remote ports and dispositions; Apple's and ours print the same.
#include <mach/mach.h>
#include <stdio.h>
#include <string.h>
extern _Bool xpc_receive_mach_msg_validate_hdr(mach_msg_header_t *);
int main(void)
{
	unsigned ids[] = { 0, 1, 0x10000000, 0x10000001, 0x20000000, 0x30000000, 0x40000000, 0x40000005, 0x50000000, 0x77303074, 0xffffffff, 0x0fffffff, 0x60000000 };
	unsigned bits[] = { 0x11, 0x12, 0x13, 0x1112 };
	for (unsigned i = 0; i < sizeof ids / sizeof *ids; i++)
		for (int rp = 0; rp < 2; rp++)
			for (unsigned b = 0; b < sizeof bits / sizeof *bits; b++) {
				mach_msg_header_t h; memset(&h, 0, sizeof h);
				h.msgh_id = ids[i]; h.msgh_remote_port = rp ? 0x103 : 0; h.msgh_bits = bits[b];
				printf("id %#x remote %d bits %#x: %d\n", ids[i], rp, bits[b], xpc_receive_mach_msg_validate_hdr(&h));
			}
	return 0;
}
