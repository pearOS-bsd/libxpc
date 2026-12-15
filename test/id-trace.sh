#!/bin/sh
# prints what ours does for `id` (informative)
LIB=$1; T=$(mktemp -d /tmp/pear-xpc3.XXXXXX); trap 'rm -rf $T' EXIT
mkdir $T/lib; cp $LIB $T/lib/libxpc.dylib; codesign -f -s - $T/lib/libxpc.dylib
cp /usr/bin/id $T/id; codesign -f -s - $T/id
$T/id; DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=2 $T/id
cp /usr/bin/dscacheutil $T/d; codesign -f -s - $T/d
DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=2 $T/d -q user -a name $(id -un)
