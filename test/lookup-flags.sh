#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# lookup-flags.sh libxpc.dylib   (macOS): the look-up request (launchd routine 0x324) that a connection sends after set_instance, set_oneshot_instance,
# set_non_launching and set_privileged, read with the mach_msg spy (test/probe/spy.c) with Apple's library and with ours: the same words (Apple orders the keys of a dictionary by hash, we by insertion).
D=$(cd "$(dirname "$0")" && pwd); LIB=$1; [ -f "$LIB" ] || { echo "usage: $0 libxpc.dylib"; exit 2; }
T=$(mktemp -d /tmp/pear-xpcls.XXXXXX) || exit 1; T=$(cd $T && pwd -P); trap 'rm -rf $T' EXIT; rc=0
mkdir $T/lib; cp "$LIB" $T/lib/libxpc.dylib; codesign -f -s - $T/lib/libxpc.dylib || exit 1
clang -dynamiclib -o $T/spy.dylib $D/probe/spy.c && codesign -f -s - $T/spy.dylib || exit 1
clang -w -O0 $D/set_test.c -o $T/set_test || exit 1
for w in none instance oneshot nonlaunch priv; do
	DYLD_INSERT_LIBRARIES=$T/spy.dylib $T/set_test $w 2>&1 | grep -a '^HEX send id 0x40000324' > $T/$w.apple
	DYLD_INSERT_LIBRARIES=$T/spy.dylib DYLD_LIBRARY_PATH=$T/lib $T/set_test $w 2>&1 | grep -a '^HEX send id 0x40000324' > $T/$w.ours
	if [ -s $T/$w.apple ] && [ "$(tr ' ' '\n' < $T/$w.apple | sort)" = "$(tr ' ' '\n' < $T/$w.ours | sort)" ]; then echo "== lookup request after $w: same content as Apple's"
	else echo "== lookup request after $w: DIFFERENT"; cat $T/$w.apple $T/$w.ours | cut -c1-400; rc=1; fi
done
exit $rc
