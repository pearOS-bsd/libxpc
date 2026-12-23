#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# stubs.sh OBJDIR: OBJDIR/stubs.s defines every name of libxpc.exports that no object defines (and that is not an alias of a class).
R=$(cd "$(dirname "$0")/.." && pwd); B=$1
{ $NM -gU $B/*.o | awk 'NF == 3 { print $3 }'
  echo __xpc_type_base
  for n in null bool int64 uint64 double pointer date data string uuid fd shmem mach_send array dictionary error connection endpoint serializer pipe mach_recv bundle service service_instance activity file_transfer rich_error session mach_send_once string_cache; do echo __xpc_type_$n; done
  echo _OBJC_METACLASS_\$_OS_xpc_object; } | sort -u > $B/defined
sort -u $R/tools/libxpc.exports | comm -23 - $B/defined > $B/missing
sort -u $R/tools/libxpc.data | comm -12 $B/missing - > $B/missing.data
comm -23 $B/missing $B/missing.data > $B/missing.text
awk -v data=$B/missing.data '
BEGIN { print "\t.text" }
{ printf "\t.globl %s\n%s:\n\tleaq L%d(%%rip), %%rdi\n\tjmp __pear_xpc_stub\n", "\"" $0 "\"", "\"" $0 "\"", NR; names[NR] = $0; n = NR }
END {
	print "\t.section __TEXT,__cstring,cstring_literals"
	for (i = 1; i <= n; i++) printf "L%d:\n\t.asciz \"%s\"\n", i, substr(names[i], 2)
	print "\t.data\n\t.p2align 4"
	while ((getline s < data) > 0) printf "\t.globl \"%s\"\n\"%s\":\n\t.space 64\n", s, s
}' $B/missing.text > $B/stubs.s
echo "implemented: $(comm -12 $B/defined $R/tools/libxpc.exports 2>/dev/null | wc -l | tr -d ' ') of $(wc -l < $R/tools/libxpc.exports | tr -d ' ') names; stubs: $(wc -l < $B/missing | tr -d ' ')"
