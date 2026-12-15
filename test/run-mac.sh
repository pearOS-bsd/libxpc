#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# run-mac.sh libxpc.dylib   (on macOS with the command line tools)
# Runs test/xpc_test.c with Apple's libxpc and with ours in its place (DYLD_LIBRARY_PATH; nothing on the system is changed), checks that ours
# was loaded and compares the output.  Then the four pairs of client and server over a launchd job of the current user (removed afterwards).
D=$(cd "$(dirname "$0")" && pwd); LIB=$1; [ -f "$LIB" ] || { echo "usage: $0 libxpc.dylib"; exit 2; }
T=$(mktemp -d /tmp/pear-xpc.XXXXXX) || exit 1; T=$(cd $T && pwd -P); dom=gui/$(id -u)
trap 'launchctl bootout $dom/org.pearos.xpctest 2>/dev/null; rm -rf $T' EXIT
mkdir $T/lib; cp "$LIB" $T/lib/libxpc.dylib; codesign -f -s - $T/lib/libxpc.dylib || exit 1
clang -w -O1 $D/xpc_test.c -o $T/xpc_test || exit 1
export XPC_WHICH=1
rc=0
loaded() { grep -q "xpc_dictionary_create is in $T/lib/libxpc.dylib" $1 || { echo "FAIL: ours was not the library in use ($1)"; rc=1; }; }
report() {	# name expected got status
	if diff $2 $3 > $T/diff && [ $4 = 0 ]; then echo "== $1: same output as Apple's ($(grep -c '^ok' $3) ok, $(grep -c '^FAIL' $3) FAIL)"
	else echo "== $1: DIFFERENT (exit $4)"; cat $T/diff; rc=1; fi
}
$T/xpc_test > $T/apple 2> $T/apple.err; a=$?
DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 $T/xpc_test > $T/ours 2> $T/ours.err; o=$?
echo "-- Apple's (exit $a)"; cat $T/apple
loaded $T/ours.err
report "one process" $T/apple $T/ours $o
grep "not implemented" $T/ours.err | sort | uniq -c
if [ $o != 0 ]; then
	lldb --batch -o "settings set target.env-vars DYLD_LIBRARY_PATH=$T/lib" -o run -k "bt all" -k quit $T/xpc_test 2>&1 | tail -60
fi

# both libraries in one process: large data each way
if [ -d "$(dirname $LIB)/obj" ]; then
	clang -w $D/probe/diag.c $(ls $(dirname $LIB)/obj/*.o | grep -v stubs.o) $(dirname $LIB)/obj/stubs.o -lobjc -o $T/diag 2>&1 | tail -5
	PEAR_XPC_TRACE=1 $T/diag > $T/diag.out 2>&1; sed 's/^/diag: /' $T/diag.out
	grep -q BAD $T/diag.out && rc=1
fi

job() {	# DYLD_LIBRARY_PATH of the server
	launchctl bootout $dom/org.pearos.xpctest 2>/dev/null; sleep 1
	cat > $T/j.plist <<P
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>Label</key><string>org.pearos.xpctest</string>
<key>ProgramArguments</key><array><string>$T/xpc_test</string><string>server</string><string>org.pearos.xpctest</string></array>
<key>MachServices</key><dict><key>org.pearos.xpctest</key><true/></dict>
<key>EnvironmentVariables</key><dict><key>XPC_WHICH</key><string>1</string><key>PEAR_XPC_TRACE</key><string>1</string>$1</dict>
<key>StandardOutPath</key><string>$T/server.log</string><key>StandardErrorPath</key><string>$T/server.err</string></dict></plist>
P
	rm -f $T/server.log $T/server.err
	launchctl bootstrap $dom $T/j.plist
}
ourenv="<key>DYLD_LIBRARY_PATH</key><string>$T/lib</string>"
for pair in apple:apple apple:ours ours:apple ours:ours; do
	c=${pair%:*}; s=${pair#*:}
	if [ $s = ours ]; then job "$ourenv"; else job ""; fi
	if [ $c = ours ]; then PEAR_XPC_TRACE=1 DYLD_LIBRARY_PATH=$T/lib $T/xpc_test client org.pearos.xpctest > $T/c.$pair 2> $T/c.err; o=$?; loaded $T/c.err
	else $T/xpc_test client org.pearos.xpctest > $T/c.$pair 2> $T/c.err; o=$?; fi
	sleep 1
	if [ $o != 0 ]; then
		echo "-- the client of $pair ended with $o:"; grep -v "^xpc_dictionary" $T/c.err | tail -5; echo "-- server stderr:"; tail -5 $T/server.err
		env=""; [ $c = ours ] && env="-o 'settings set target.env-vars DYLD_LIBRARY_PATH=$T/lib'"
		if [ $s = ours ]; then job "$ourenv"; else job ""; fi
		eval "lldb --batch $env -o run -k 'bt all' -k quit -- $T/xpc_test client org.pearos.xpctest" 2>&1 | grep -E 'stop reason|frame #|error|API' | head -30
	fi
	[ $s = ours ] && loaded $T/server.err
	grep -h "^libxpc: [cv]" $T/c.err $T/server.err | sort | uniq -c
	sort $T/server.log > $T/s.$pair
	if [ $pair = apple:apple ]; then echo "-- Apple client, Apple server (exit $o)"; cat $T/c.$pair; echo "-- server:"; cat $T/s.$pair; [ $o = 0 ] || rc=1
	else report "$c client, $s server" $T/c.apple:apple $T/c.$pair $o; report "$c client, $s server: server side" $T/s.apple:apple $T/s.$pair 0; fi
done
exit $rc
