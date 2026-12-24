#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# libxpc.dylib (Mach-O) of pearOS.
#   sh tools/build.sh OUT                on macOS, with the public SDK
#   sh tools/build.sh OUT HDRS           elsewhere: HDRS is the work directory of pearOS-bsd/dyld tools/sdk/build-dyld.sh (open headers, no Apple file)
# Every name of tools/libxpc.exports (the exports of Apple's libxpc) is exported.  What src/ does not define is a stub that answers 0
# (PEAR_XPC_TRACE=1 names it when called); tools/stubs.sh writes them and prints how many.
set -e
R=$(cd "$(dirname "$0")/.." && pwd); OUT=$1; W=$2
[ -n "$OUT" ] || { echo "usage: $0 OUT [HDRS]"; exit 1; }
B=$OUT/obj; rm -rf $B; mkdir -p $B
CFL="-DOS_OBJECT_USE_OBJC=0 -fblocks -fvisibility=default -O1 -g0 -Wall -Wno-unused-function -I$R/src"
if [ -z "$W" ]; then
	CC=${CC:-clang}; NM=nm
	TGT="--target=x86_64-apple-macosx14.0"
else
	CC=${CC:-/usr/local/llvm21/bin/clang}; NM=${NM:-/usr/local/llvm21/bin/llvm-nm}; LD=${LD64:-/usr/local/llvm21/bin/ld64.lld}
	C=$W/libcxx-cfg; RES=$($CC --print-resource-dir)/include
	TGT="--target=x86_64-apple-macosx14.0 -ffreestanding -nostdinc -isystem $C/avail -isystem $C -isystem $RES -isystem $W/dyld-sdk/usr/include -include $C/dyld_prelude.h -DDYLD_EXCLAVEKIT_UNAVAILABLE= -DDYLD_DRIVERKIT_UNAVAILABLE= -D__DARWIN_UNIX03=1 -D__DARWIN_64_BIT_INO_T=1 -D__DARWIN_VERS_1050=1 -D__DARWIN_ONLY_UNIX_CONFORMANCE=1 -D__DARWIN_ONLY_64_BIT_INO_T=0 -D__DARWIN_ONLY_VERS_1050=0"
fi
for f in $R/src/*.c; do $CC $TGT $CFL -std=gnu11 -c $f -o $B/$(basename $f .c).o; done
$CC $TGT $CFL -fobjc-runtime=macosx-14.0 -fno-objc-arc -c $R/src/object.m -o $B/object_m.o
NM=$NM sh $R/tools/stubs.sh $B
$CC --target=x86_64-apple-macosx14.0 -c $B/stubs.s -o $B/stubs.o

# the type pointers are the class objects
ALIAS="-alias _OBJC_CLASS_\$_OS_xpc_object __xpc_type_base"
for n in null bool int64 uint64 double pointer date data string uuid fd shmem mach_send array dictionary error connection endpoint serializer pipe mach_recv bundle service service_instance activity file_transfer rich_error session mach_send_once string_cache; do
	ALIAS="$ALIAS -alias _OBJC_CLASS_\$_OS_xpc_$n __xpc_type_$n"
done
VER="-compatibility_version 1 -current_version 3102.160.5"
LIB=$OUT/libxpc.dylib
if [ -z "$W" ]; then
	$CC -dynamiclib -arch x86_64 -mmacosx-version-min=14.0 -install_name ${INSTALL_NAME_LINK:-/usr/local/lib/libxpc.dylib} $VER -o $LIB $B/*.o -lobjc \
		-Wl,-exported_symbols_list,$R/tools/libxpc.exports $(for a in $ALIAS; do printf -- '-Wl,%s ' "$a"; done)
	# the name is set afterwards: given /usr/lib/system/ to link with, Apple's linker looks for sibling libraries the public SDK lacks
	install_name_tool -id ${INSTALL_NAME:-/usr/lib/system/libxpc.dylib} $LIB
	codesign -f -s - $LIB
else
	$LD -arch x86_64 -platform_version macos 14.0 14.0 -dylib -install_name ${INSTALL_NAME:-/usr/lib/system/libxpc.dylib} $VER -undefined dynamic_lookup \
		-exported_symbols_list $R/tools/libxpc.exports $PEAR_LDEXTRA $ALIAS -o $LIB $B/*.o
fi
# x86_64: stat, readdir ... must bind the 64-bit inode variants; the plain names are the old layout
if $NM -u $LIB | grep -qxE ' *(U )?_(stat|fstat|lstat|opendir|readdir)'; then echo "build: old 32-bit inode symbols bound (stat/readdir without \$INODE64)"; exit 1; fi
cp $B/missing $OUT/stubs.txt
echo "built: $LIB, $($NM -gU $LIB | wc -l | tr -d ' ') exports"
