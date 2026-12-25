#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# run-mac.sh libxpc.dylib   (on macOS with the command line tools)
# Runs test/xpc_test.c with Apple's libxpc and with ours in its place (DYLD_LIBRARY_PATH; nothing on the system is changed), checks that ours
# was loaded and compares the output.  Then the four pairs of client and server over a launchd job of the current user (removed afterwards).
D=$(cd "$(dirname "$0")" && pwd); LIB=$1; [ -f "$LIB" ] || { echo "usage: $0 libxpc.dylib"; exit 2; }
T=$(mktemp -d /tmp/pear-xpc.XXXXXX) || exit 1; T=$(cd $T && pwd -P); dom=gui/$(id -u)
trap 'launchctl bootout $dom/org.pearos.xpctest 2>/dev/null; rm -rf $T' EXIT
mkdir $T/lib; cp "$LIB" $T/lib/libxpc.dylib; codesign -f -s - $T/lib/libxpc.dylib || exit 1
clang -w -O1 $D/xpc_test.c -framework CoreFoundation -o $T/xpc_test || rc=1
export XPC_WHICH=1
rc=0
loaded() { grep -q "xpc_dictionary_create is in $T/lib/libxpc.dylib" $1 || { echo "FAIL: ours was not the library in use ($1)"; rc=1; }; }
# a GitHub runner enforces AMFI: a program signed ad hoc with a com.apple.private.* entitlement is killed at launch (exit 137), with Apple's library
# as with ours.  Only there, and only when the run with Apple's library was killed, the test is skipped; anywhere else 137 is a failure.
refused() { [ -n "$GITHUB_ACTIONS" ] && [ $1 = 137 ]; }
# macOS 26 is what we copy.  The libxpc of macOS 15 (the second runner) is an older library: what it does differently is normalised, what it
# does not have is skipped, each with the evidence; nothing of this applies on macOS 26
old=0; [ "$(sw_vers -productVersion | cut -d. -f1)" -lt 26 ] && old=1
lacks() {	# title source flags...: true (macOS 15 only) when the program does not link because Apple's libxpc there lacks names it calls
	[ $old = 1 ] || return 1; title=$1; shift
	clang -w -O0 -fblocks "$@" -o $T/lacks.bin 2> $T/lacks.err && return 1
	grep -q 'Undefined symbols' $T/lacks.err || return 1
	echo "== $title: SKIPPED, Apple's libxpc of this macOS does not have: $(sed -n 's/^  "_\(.*\)", referenced from:/\1/p' $T/lacks.err | tr '\n' ' ')"
}
oldcrash() {	# files: macOS 15 stops a misusing process with SIGILL where 26 (and ours) use SIGABRT
	[ $old = 0 ] || sed -i '' 's/signal [46]/signal (misuse)/' "$@"
}
report() {	# name expected got status
	if diff $2 $3 > $T/diff && [ $4 = 0 ]; then echo "== $1: same output as Apple's ($(grep -c '^ok' $3) ok, $(grep -c '^FAIL' $3) FAIL)"
	else echo "== $1: DIFFERENT (exit $4)"; cat $T/diff; rc=1; fi
}
$T/xpc_test > $T/apple 2> $T/apple.err; a=$?
DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 $T/xpc_test > $T/ours 2> $T/ours.err; o=$?
echo "-- Apple's (exit $a)"; cat $T/apple
loaded $T/ours.err
# macOS 26 prints a "string cache" in the description of a string; we print what macOS 26 does
if [ "$(sw_vers -productVersion | cut -d. -f1)" -lt 26 ]; then sed -i '' 's/string cache = 0x0, //' $T/ours; fi
report "one process" $T/apple $T/ours $o
grep "not implemented" $T/ours.err | sort | uniq -c
if [ $o != 0 ]; then
	lldb --batch -o "settings set target.env-vars DYLD_LIBRARY_PATH=$T/lib" -o run -k "bt all" -k quit $T/xpc_test 2>&1 | tail -60
fi

# the names that were stubs: values, replies, transactions (each case in a forked child), invalidation reasons, launch_data
clang -w -O0 $D/names_test.c -o $T/names_test || rc=1
$T/names_test > $T/names.apple 2> $T/names.apple.err; a=$?
DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 $T/names_test > $T/names.ours 2> $T/names.ours.err; o=$?
# macOS 26 is what we copy: macOS 15 has fewer launchd error texts (163 and up) and says "failed at lookup" without "Connection init"
if [ "$(sw_vers -productVersion | cut -d. -f1)" -lt 26 ]; then
	for f in $T/names.apple $T/names.ours; do sed -i '' -e '/^strerror 16[3-9]/d' -e '/^reason of a missing service/d' $f; done
fi
report "names_test" $T/names.apple $T/names.ours $o
grep "not implemented" $T/names.ours.err | sort | uniq -c

# the short and clean descriptions of every value type
clang -w -O0 $D/desc_test.c -o $T/desc_test || rc=1
$T/desc_test > $T/desc.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/desc_test > $T/desc.ours 2> /dev/null; o=$?
report "desc_test" $T/desc.apple $T/desc.ours $o

# bootstrap_* beyond look_up and check_in (register, per user, root, the ones launchd refuses)
clang -w -O0 $D/bs_test.c -o $T/bs_test || rc=1
$T/bs_test > $T/bs.apple 2> $T/bs.apple.err; a=$?
DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 $T/bs_test > $T/bs.ours 2> $T/bs.ours.err; o=$?
report "bs_test" $T/bs.apple $T/bs.ours $o

# the pipe to launchd in libplatform's os_alloc_once table (test/globals_test.c)
clang -w -O0 $D/globals_test.c -o $T/globals_test || rc=1
$T/globals_test > $T/globals.apple 2> $T/globals.apple.err; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/globals_test > $T/globals.ours 2> $T/globals.ours.err; o=$?
report "globals_test" $T/globals.apple $T/globals.ours $o

# equality and hash of the objects that hold a port (test/equal_test.c): BoardServices finds its connections by the endpoint
clang -w -O0 $D/equal_test.c -o $T/equal_test || rc=1
$T/equal_test > $T/equal.apple 2> $T/equal.apple.err; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/equal_test > $T/equal.ours 2> $T/equal.ours.err; o=$?
report "equal_test" $T/equal.apple $T/equal.ours $o

# the order of a dictionary's keys (test/dict_order_test.c)
clang -w -O0 -fblocks $D/dict_order_test.c -o $T/dict_order_test || rc=1
$T/dict_order_test > $T/order.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/dict_order_test > $T/order.ours 2> /dev/null; o=$?
report "dict_order_test" $T/order.apple $T/order.ours $o

# xpc_connection_activate looks a named service up at once (a missing service: the connection is invalid before any send)
clang -w -O0 $D/activate_lookup_test.c -o $T/activate_lookup_test || rc=1
$T/activate_lookup_test > $T/actl.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/activate_lookup_test > $T/actl.ours 2> /dev/null; o=$?
report "activate_lookup_test" $T/actl.apple $T/actl.ours $o

# xpc_pipe_create by name: the handshake of a pipe (containermanagerd answers Apple's request; it dropped ours before the handshake was written)
clang -w -O0 $D/pipe_test.c -o $T/pipe_test || rc=1
$T/pipe_test > $T/pipe.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/pipe_test > $T/pipe.ours 2> /dev/null; o=$?
report "pipe_test" $T/pipe.apple $T/pipe.ours $o

# xpc_endpoint_create_bs_*, xpc_connection_set/get_bs_type, seal, set_logging, kill ... (names that were stubs)
clang -w -O0 $D/bs_names_test.c -o $T/bs_names_test || rc=1
$T/bs_names_test > $T/bsn.apple 2> $T/bsn.apple.err; a=$?
DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 $T/bs_names_test > $T/bsn.ours 2> $T/bsn.ours.err; o=$?
report "bs_names_test" $T/bsn.apple $T/bsn.ours $o

# bundles: xpc_bundle_create, _create_main, _get_property
clang -w -O0 $D/bundle_test.c -o $T/bundle_test || rc=1
$T/bundle_test > $T/bundle.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/bundle_test > $T/bundle.ours 2> /dev/null; o=$?
report "bundle_test" $T/bundle.apple $T/bundle.ours $o
# sessions, listeners, rich errors and peer requirements; the test carries an entitlement (a requirement is made against the calling process, which needs a code signature)
cat > $T/session.entitlements <<'EOF'
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd"><plist version="1.0"><dict><key>com.apple.security.get-task-allow</key><true/></dict></plist>
EOF
clang -w -O0 -fblocks $D/session_test.c -o $T/session_test || rc=1
codesign -f -s - --entitlements $T/session.entitlements $T/session_test || rc=1
$T/session_test > $T/session.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 $T/session_test > $T/session.ours 2> $T/session.ours.err; o=$?
# two handlers on different queues print one line each, their order is not fixed (Apple's library differs from run to run as well): compare the sorted lines
[ $old = 0 ] || sed -i '' 's/Reason: Client is gone/Reason: client is gone/' $T/session.ours
sort -o $T/session.apple $T/session.apple; sort -o $T/session.ours $T/session.ours
report "session_test (lines sorted)" $T/session.apple $T/session.ours $o
grep "not implemented" $T/session.ours.err | sort | uniq -c

# xpc_connection_copy_bundle_id, xpc_is_kind_of_xpc_object4NSXPC
clang -w -O0 $D/bundle_id_test.c -o $T/bundle_id_test || rc=1
$T/bundle_id_test > $T/bid.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/bundle_id_test > $T/bid.ours 2> /dev/null; o=$?
report "bundle_id_test" $T/bid.apple $T/bid.ours $o

# xpc_dictionary_handoff_reply
clang -w -O0 $D/handoff_test.c -o $T/handoff_test || rc=1
$T/handoff_test > $T/hand.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/handoff_test > $T/hand.ours 2> /dev/null; o=$?
report "handoff_test" $T/hand.apple $T/hand.ours $o

# xpc_copy_entitlement_for_token with a NULL name (BiomeFoundation) and a token of -1
clang -w -O0 $D/entitlement_test.c -o $T/entitlement_test || rc=1
$T/entitlement_test > $T/ent.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/entitlement_test > $T/ent.ours 2> /dev/null; o=$?
report "entitlement_test" $T/ent.apple $T/ent.ours $o

# xpc_array_set_pointer, xpc_array_get_pointer
clang -w -O0 $D/array_pointer_test.c -o $T/array_pointer_test || rc=1
$T/array_pointer_test > $T/ap.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/array_pointer_test > $T/ap.ours 2> /dev/null; o=$?
report "array_pointer_test" $T/ap.apple $T/ap.ours $o

if [ "$(xcrun --sdk macosx --show-sdk-version | cut -d. -f1)" -lt 26 ]; then
	echo "== peer_test: SKIPPED, peer requirements (xpc/peer_requirement.h) are not in the SDK or the libxpc of this macOS"
else
# peer requirements checked against a peer (the test is its own peer: a listener and a client of its endpoint)
clang -w -O0 -fblocks $D/peer_test.c -o $T/peer_test || rc=1
codesign -f -s - --entitlements $T/session.entitlements $T/peer_test || rc=1
$T/peer_test > $T/peer.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 $T/peer_test > $T/peer.ours 2> $T/peer.ours.err; o=$?
report "peer_test" $T/peer.apple $T/peer.ours $o
grep "not implemented" $T/peer.ours.err | sort | uniq -c

fi
# xpc_copy_entitlements_data_for_token: unsigned and signed ad hoc with an entitlement
clang -w -O0 $D/entitlement_data_test.c -o $T/entdata || rc=1
printf '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>org.pearos.test</key><true/></dict></plist>' > $T/ent.plist
# (the signed one is a new file: signing in place a program that already ran gets it killed, the kernel keeps the old signature of the file)
cp $T/entdata $T/entdata.signed; codesign -f -s - --entitlements $T/ent.plist $T/entdata.signed || exit 1
for v in plain signed; do
	p=$T/entdata; [ $v = signed ] && p=$T/entdata.signed
	$p > $T/entd.$v.apple 2> /dev/null; a=$?
	if refused $a; then echo "== entitlement_data_test ($v): SKIPPED, the runner kills the program with Apple's libxpc too (exit 137)"; continue; fi
	DYLD_LIBRARY_PATH=$T/lib $p > $T/entd.$v.ours 2> /dev/null; o=$?
	report "entitlement_data_test ($v)" $T/entd.$v.apple $T/entd.$v.ours $o
done

# the string constants (XPC_ACTIVITY_*, ...): the value each exported pointer has
clang -w -O0 $D/data_test.c -o $T/data_test || rc=1
$T/data_test < $D/data-names.txt > $T/data.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/data_test < $D/data-names.txt > $T/data.ours 2> /dev/null; o=$?
# a constant that this macOS does not have (the list is macOS 26's) is left out on both sides
for n in $(grep '	MISSING' $T/data.apple | cut -f1); do sed -i '' "/^$n	/d" $T/data.apple $T/data.ours; done
report "data_test ($(wc -l < $D/data-names.txt | tr -d ' ') constants)" $T/data.apple $T/data.ours $o

# Apple's frameworks and tools on top of each library; the tools are copies signed ad hoc, so that DYLD_LIBRARY_PATH applies to them
clang -w -O1 -fobjc-arc $D/foundation_test.m -framework Foundation -o $T/foundation_test || rc=1
for p in /usr/bin/defaults /usr/bin/plutil /usr/bin/curl /usr/bin/sips; do cp $p $T/ && codesign -f -s - $T/$(basename $p) 2>/dev/null; done
printf 'P6 64 64 255\n' > $T/in.ppm; head -c 12288 /dev/zero >> $T/in.ppm
cat > $T/tools.sh <<EOF
#!/bin/sh
[ -z "\$LIBDIR" ] || export DYLD_LIBRARY_PATH=\$LIBDIR
$T/defaults write org.pearos.xpc-tools k -int 5; $T/defaults read org.pearos.xpc-tools k; $T/defaults delete org.pearos.xpc-tools; echo defaults \$?
echo '{"a":[1,2]}' | $T/plutil -convert xml1 -o - -
$T/curl -s file:///etc/shells
$T/curl -sS -o /dev/null -w 'https %{http_code}\n' https://github.com/robots.txt
$T/sips -s format png $T/in.ppm --out $T/out.png >/dev/null && $T/sips -g pixelWidth -g format $T/out.png | tail -2
EOF
chmod +x $T/tools.sh
for t in foundation_test tools.sh; do
	$T/$t > $T/$t.apple 2> $T/$t.apple.err; a=$?
	if [ $t = tools.sh ]; then LIBDIR=$T/lib PEAR_XPC_TRACE=1 DYLD_PRINT_LIBRARIES=1 $T/$t > $T/$t.ours 2> $T/$t.ours.err; o=$?
	else DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 DYLD_PRINT_LIBRARIES=1 $T/$t > $T/$t.ours 2> $T/$t.ours.err; o=$?; fi
	grep -q "<.*> .*$(basename $T)/lib/libxpc.dylib" $T/$t.ours.err || { echo "FAIL: $t did not load ours"; rc=1; }
	echo "-- $t with Apple's (exit $a):"; cat $T/$t.apple
	report "$t" $T/$t.apple $T/$t.ours $o
	[ -s $T/diff ] && grep -v '^dyld' $T/$t.ours.err | grep -v '^libxpc:' | tail -5
	grep -h "^libxpc:" $T/$t.ours.err | sort | uniq -c
	if [ $o != 0 ] && [ $t = foundation_test ]; then
		lldb --batch -o "settings set target.env-vars DYLD_LIBRARY_PATH=$T/lib" -o run -k "bt all" -k quit $T/$t 2>&1 | grep -E 'stop reason|frame #' | head -30
	fi
done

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
	launchctl bootstrap $dom $T/j.plist || { dom=user/$(id -u); launchctl bootstrap $dom $T/j.plist; }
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
# xpc_activity: the names in an unmanaged process (no scheduler answers), same output as Apple's
clang -w -O1 $D/activity_names_test.c -o $T/actn || rc=1
$T/actn > $T/actn.apple 2>&1
DYLD_LIBRARY_PATH=$T/lib $T/actn > $T/actn.ours 2>&1
if diff $T/actn.apple $T/actn.ours > $T/diff; then echo "== xpc_activity names: same output as Apple's"; else echo "== xpc_activity names: DIFFERENT"; cat $T/diff; rc=1; fi
# values: setters, absolute dates, appliers, binprefs, spawn attribute blob, mach right objects, calls that macOS refuses
clang -w -O0 -fblocks $D/values2_test.c -o $T/values2 || rc=1
$T/values2 > $T/values2.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/values2 > $T/values2.ours 2>/dev/null
oldcrash $T/values2.apple $T/values2.ours
[ $old = 0 ] || sed -i '' -e '/^plain date range /d' -e '/^audit token: /d' $T/values2.apple $T/values2.ours	# 15: another answer for both
if diff $T/values2.apple $T/values2.ours > $T/diff; then echo "== values2_test: same output as Apple's ($(wc -l < $T/values2.apple | tr -d ' ') lines)"; else echo "== values2_test: DIFFERENT"; cat $T/diff; rc=1; fi
# questions to launchd: launch_msg, launch_get_service_enabled, vproc*, routines
clang -w -O0 -fblocks $D/launchd_test.c -o $T/launchd_test || rc=1
$T/launchd_test > $T/launchd.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/launchd_test > $T/launchd.ours 2>/dev/null
if diff $T/launchd.apple $T/launchd.ours > $T/diff; then echo "== launchd_test: same output as Apple's ($(wc -l < $T/launchd.apple | tr -d ' ') lines)"; else echo "== launchd_test: DIFFERENT"; cat $T/diff; rc=1; fi
if ! lacks "launchd2_test" $D/launchd2_test.c; then
clang -w -O0 -fblocks $D/launchd2_test.c -o $T/launchd2_test || rc=1
$T/launchd2_test > $T/launchd2.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/launchd2_test > $T/launchd2.ours 2>/dev/null
if diff $T/launchd2.apple $T/launchd2.ours > $T/diff; then echo "== launchd2_test: same output as Apple's ($(wc -l < $T/launchd2.apple | tr -d ' ') lines)"; else echo "== launchd2_test: DIFFERENT"; cat $T/diff; rc=1; fi
fi
clang -w -O0 -fblocks $D/system_test.c -o $T/system_test || rc=1
$T/system_test > $T/system.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/system_test > $T/system.ours 2>/dev/null
if diff $T/system.apple $T/system.ours > $T/diff; then echo "== system_test: same output as Apple's ($(wc -l < $T/system.apple | tr -d ' ') lines)"; else echo "== system_test: DIFFERENT"; cat $T/diff; rc=1; fi
clang -w -O0 -fblocks $D/connection2_test.c -o $T/connection2_test || rc=1
$T/connection2_test > $T/connection2.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/connection2_test > $T/connection2.ours 2>/dev/null
if diff $T/connection2.apple $T/connection2.ours > $T/diff; then echo "== connection2_test: same output as Apple's ($(wc -l < $T/connection2.apple | tr -d ' ') lines)"; else echo "== connection2_test: DIFFERENT"; cat $T/diff; rc=1; fi
clang -w -O0 -fblocks $D/launchd3_test.c -o $T/launchd3_test || rc=1
$T/launchd3_test > $T/launchd3.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/launchd3_test > $T/launchd3.ours 2>/dev/null
if diff $T/launchd3.apple $T/launchd3.ours > $T/diff; then echo "== launchd3_test: same output as Apple's ($(wc -l < $T/launchd3.apple | tr -d ' ') lines)"; else echo "== launchd3_test: DIFFERENT"; cat $T/diff; rc=1; fi
clang -w -O0 -fblocks $D/der_test.c -o $T/der_test || rc=1
$T/der_test > $T/der.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/der_test > $T/der.ours 2>/dev/null
if diff $T/der.apple $T/der.ours > $T/diff; then echo "== der_test: same output as Apple's ($(wc -l < $T/der.apple | tr -d ' ') lines)"; else echo "== der_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
clang -w -O0 -fblocks $D/serialization_test.c -o $T/serialization_test || rc=1
$T/serialization_test > $T/serialization.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/serialization_test > $T/serialization.ours 2>/dev/null
if diff $T/serialization.apple $T/serialization.ours > $T/diff; then echo "== serialization_test: same output as Apple's ($(wc -l < $T/serialization.apple | tr -d ' ') lines)"; else echo "== serialization_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
if ! lacks "string_cache_test" $D/string_cache_test.c; then
clang -w -O0 -fblocks $D/string_cache_test.c -o $T/string_cache_test || rc=1
$T/string_cache_test > $T/string_cache.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/string_cache_test > $T/string_cache.ours 2>/dev/null
if diff $T/string_cache.apple $T/string_cache.ours > $T/diff; then echo "== string_cache_test: same output as Apple's ($(wc -l < $T/string_cache.apple | tr -d ' ') lines)"; else echo "== string_cache_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
fi
clang -w -O0 -fblocks $D/format_test.c -o $T/format_test || rc=1
$T/format_test > $T/format.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/format_test > $T/format.ours 2>/dev/null
oldcrash $T/format.apple $T/format.ours
if diff $T/format.apple $T/format.ours > $T/diff; then echo "== format_test: same output as Apple's ($(wc -l < $T/format.apple | tr -d ' ') lines)"; else echo "== format_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
if ! lacks "plist_cache_test" $D/plist_cache_test.c -framework CoreFoundation; then
clang -w -O0 -fblocks $D/plist_cache_test.c -framework CoreFoundation -o $T/plist_cache_test || rc=1
$T/plist_cache_test > $T/plist_cache.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/plist_cache_test > $T/plist_cache.ours 2>/dev/null
if diff $T/plist_cache.apple $T/plist_cache.ours > $T/diff; then echo "== plist_cache_test: same output as Apple's ($(wc -l < $T/plist_cache.apple | tr -d ' ') lines)"; else echo "== plist_cache_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
fi
clang -w -O0 -fblocks $D/listener_test.c -o $T/listener_test || rc=1
$T/listener_test > $T/listener.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/listener_test > $T/listener.ours 2>/dev/null
[ $old = 0 ] || sed -i '' 's/Connection init failed at /failed at /' $T/listener.apple $T/listener.ours
if diff $T/listener.apple $T/listener.ours > $T/diff; then echo "== listener_test: same output as Apple's ($(wc -l < $T/listener.apple | tr -d ' ') lines)"; else echo "== listener_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
# xpc_service_set_attach_handler: launchd asks for an entitlement of the caller (AMFI is off in the test VM)
cat > $T/attach.ent <<'ENT'
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>com.apple.private.xpc.service-attach</key><true/><key>com.apple.private.xpc.service-configure</key><true/></dict></plist>
ENT
clang -w -O0 -fblocks $D/attach_test.c -o $T/attach_test || rc=1
codesign -f -s - --entitlements $T/attach.ent $T/attach_test 2>/dev/null
$T/attach_test > $T/attach.apple 2>/dev/null; a=$?
if refused $a; then
	echo "== attach_test: SKIPPED, the runner kills the program with Apple's libxpc too (exit 137, com.apple.private.xpc.service-attach)"
else
	DYLD_LIBRARY_PATH=$T/lib $T/attach_test > $T/attach.ours 2>/dev/null; o=$?
	report attach_test $T/attach.apple $T/attach.ours $o
fi
# the table of xpc_extension_type_init, and the lines of os_transaction_log_active in the log (Apple: os_log, ours: syslog, the text is the same)
if ! lacks "txn_ext_test" $D/txn_ext_test.c; then
clang -w -O0 $D/txn_ext_test.c -o $T/txn_ext_test || rc=1
$T/txn_ext_test > $T/txn_ext.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/txn_ext_test > $T/txn_ext.ours 2>/dev/null
if diff $T/txn_ext.apple $T/txn_ext.ours > $T/diff; then echo "== txn_ext_test (table): same output as Apple's ($(wc -l < $T/txn_ext.apple | tr -d ' ') lines)"; else echo "== txn_ext_test (table): DIFFERENT"; cat $T/diff | head -20; rc=1; fi
txnlog() { sleep 2; /usr/bin/log show --last 60s --style compact --predicate "processID == $1" | grep -o "Remaining.*\|os_transaction: .*\|Extension objects.*"; }
txnlog $($T/txn_ext_test log | head -1) > $T/txn_log.apple 2>/dev/null
txnlog $(DYLD_LIBRARY_PATH=$T/lib $T/txn_ext_test log | head -1) > $T/txn_log.ours 2>/dev/null
if diff $T/txn_log.apple $T/txn_log.ours > $T/diff; then echo "== txn_ext_test (log): same lines as Apple's ($(wc -l < $T/txn_log.apple | tr -d ' ') lines)"; else echo "== txn_ext_test (log): DIFFERENT"; cat $T/diff | head -20; rc=1; fi
fi
clang -w -O0 -fblocks $D/pipe2_test.c -o $T/pipe2_test || rc=1
$T/pipe2_test > $T/pipe2.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/pipe2_test > $T/pipe2.ours 2>/dev/null
if diff $T/pipe2.apple $T/pipe2.ours > $T/diff; then echo "== pipe2_test: same output as Apple's ($(wc -l < $T/pipe2.apple | tr -d ' ') lines)"; else echo "== pipe2_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
clang -w -O0 -fblocks $D/pipe3_test.c -o $T/pipe3_test || rc=1
$T/pipe3_test > $T/pipe3.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/pipe3_test > $T/pipe3.ours 2>/dev/null
if diff $T/pipe3.apple $T/pipe3.ours > $T/diff; then echo "== pipe3_test: same output as Apple's ($(wc -l < $T/pipe3.apple | tr -d ' ') lines)"; else echo "== pipe3_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
clang -w -O0 -fblocks $D/reply4swift_test.c -o $T/reply4swift_test || rc=1
$T/reply4swift_test > $T/r4s.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/reply4swift_test > $T/r4s.ours 2>/dev/null
if diff $T/r4s.apple $T/r4s.ours > $T/diff; then echo "== reply4swift_test: same output as Apple's ($(wc -l < $T/r4s.apple | tr -d ' ') lines)"; else echo "== reply4swift_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
clang -w -O0 $D/validate_hdr_test.c -o $T/validate_hdr_test || rc=1
$T/validate_hdr_test > $T/vh.apple 2>/dev/null
DYLD_LIBRARY_PATH=$T/lib $T/validate_hdr_test > $T/vh.ours 2>/dev/null
if diff $T/vh.apple $T/vh.ours > $T/diff; then echo "== validate_hdr_test: same output as Apple's ($(wc -l < $T/vh.apple | tr -d ' ') lines)"; else echo "== validate_hdr_test: DIFFERENT"; cat $T/diff | head -20; rc=1; fi
# xpc_activity_run/list/debug (control channel), xpc_activity_set_network_threshold
clang -w -O1 -fblocks $D/activity_control_test.c -o $T/actc || rc=1
$T/actc > $T/actc.apple 2>&1
DYLD_LIBRARY_PATH=$T/lib $T/actc > $T/actc.ours 2>&1
if diff $T/actc.apple $T/actc.ours > $T/diff; then echo "== xpc_activity control: same output as Apple's"; else echo "== xpc_activity control: DIFFERENT"; cat $T/diff; rc=1; fi
# xpc_track_activity: dirty tracking of the kernel, SIGTERM, the dirty state with a transaction
clang -w -O1 $D/track_activity_test.c -o $T/trk || rc=1
$T/trk > $T/trk.apple 2>&1
DYLD_LIBRARY_PATH=$T/lib $T/trk > $T/trk.ours 2>&1
if diff $T/trk.apple $T/trk.ours > $T/diff; then echo "== xpc_track_activity: same output as Apple's"; else echo "== xpc_track_activity: DIFFERENT"; cat $T/diff; rc=1; fi
# xpc_activity with a scheduler that does not answer (the mach lookup is denied): no handler call, no crash, the same as Apple's
clang -w -O1 $D/activity_test.c -o $T/act || rc=1
clang -w -O1 $D/sandbox_run.c -o $T/sbrun || rc=1
$T/sbrun $T/act 3 > $T/empty.apple 2>&1
DYLD_LIBRARY_PATH=$T/lib $T/sbrun $T/act 3 > $T/empty.ours 2>&1
if diff $T/empty.apple $T/empty.ours > $T/diff && [ "$(tr '\n' ' ' < $T/empty.apple)" = "registered unregistered " ]; then echo "== xpc_activity without a scheduler: same as Apple's (no handler call)"; else echo "== xpc_activity without a scheduler: DIFFERENT"; cat $T/diff; rc=1; fi
# XPC services: an application with an XPC service built with xpc_main (test/service), the four pairs of client and service, then the names of the bundles
# and the service machinery (test/service_names_test.c); the service gets our library through EnvironmentVariables of its Info.plist
cp -R $D/service $T/svc && ( cd $T/svc && OURS=$T/lib T=90 sh run4.sh > $T/svc.out 2>&1 )
for k in "client ours, service apple" "client apple, service ours" "client ours, service ours"; do
	awk -v k="== client apple, service apple" '$0 == k {p=1; next} /^==/ {p=0} p' $T/svc.out > $T/svc.base
	awk -v k="== $k" '$0 == k {p=1; next} /^==/ {p=0} p' $T/svc.out > $T/svc.one
	if diff $T/svc.base $T/svc.one > $T/diff && [ -s $T/svc.base ]; then echo "== XPC service, $k: same output as Apple's pair"; else echo "== XPC service, $k: DIFFERENT"; cat $T/diff; rc=1; fi
done
if ! lacks "bundles, bootstrap, service names" $D/service_names_test.c; then
clang -w -O0 $D/service_names_test.c -o $T/svn || rc=1
$T/svn $T/svc/App.app > $T/svn.apple 2>&1
DYLD_LIBRARY_PATH=$T/lib $T/svn $T/svc/App.app > $T/svn.ours 2>&1
if diff $T/svn.apple $T/svn.ours > $T/diff; then echo "== bundles, bootstrap, service names: same output as Apple's"; else echo "== bundles, bootstrap, service names: DIFFERENT"; cat $T/diff; rc=1; fi
fi
# event publisher: a publisher job (EventMonitor) fires events to a subscriber job (LaunchEvents), the four pairs of Apple's library and ours print the same lines
cp -R $D/publisher $T/pub && ( cd $T/pub && OURS=$T/lib sh run.sh > $T/pub.out 2>&1 ); p=$?
[ $p = 77 ] && grep SKIPPED $T/pub.out
[ $p = 77 ] || for k in "subscriber apple, publisher ours" "subscriber ours, publisher apple" "subscriber ours, publisher ours"; do
	awk '$0 == "== subscriber apple, publisher apple" {p=1; next} /^==/ {p=0} p' $T/pub.out > $T/pub.base
	awk -v k="== $k" '$0 == k {p=1; next} /^==/ {p=0} p' $T/pub.out > $T/pub.one
	if diff $T/pub.base $T/pub.one > $T/diff && [ -s $T/pub.base ]; then echo "== event publisher, $k: same output as Apple's pair"; else echo "== event publisher, $k: DIFFERENT"; cat $T/diff; rc=1; fi
done
# file transfers (xpc_file_transfer_*): made from a descriptor and a path, ids, sizes, the wire form, the callbacks of the writer and the reader, the cases that stop the process
clang -w -O0 -fblocks $D/transfer_test.c -o $T/transfer_test || rc=1
$T/transfer_test > $T/transfer.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/transfer_test > $T/transfer.ours 2> /dev/null; o=$?
oldcrash $T/transfer.apple $T/transfer.ours
report "transfer_test" $T/transfer.apple $T/transfer.ours $o
# xpc_traverse_serialized_data: the events of the walk over bytes of Apple's serialization, the answers of the handler, damaged bytes
clang -w -O0 $D/traverse_test.c -o $T/traverse_test || rc=1
$T/traverse_test > $T/traverse.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/traverse_test > $T/traverse.ours 2> /dev/null; o=$?
report "traverse_test" $T/traverse.apple $T/traverse.ours $o
# __xpc_vtables: the table of the types (ids, names, which operations, sizes) and what copy, equal and hash through it give
clang -w -O0 $D/vtables_test.c -o $T/vtables_test || rc=1
$T/vtables_test > $T/vtables.apple 2> /dev/null; a=$?
if [ $old = 1 ] && [ $a = 139 ]; then echo "== vtables_test: SKIPPED, the program segfaults with Apple's libxpc of this macOS (another layout of __xpc_vtables)"; else
DYLD_LIBRARY_PATH=$T/lib $T/vtables_test > $T/vtables.ours 2> /dev/null; o=$?
report "vtables_test" $T/vtables.apple $T/vtables.ours $o
fi
# xpc_receive_mach_msg, __xpc_payload_create_from_mach_msg (OS_xpc_payload), the accessors of a received dictionary's request
clang -w -O0 $D/receive_test.c -lobjc -o $T/receive_test || rc=1
$T/receive_test > $T/receive.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/receive_test > $T/receive.ours 2> /dev/null; o=$?
oldcrash $T/receive.apple $T/receive.ours
report "receive_test" $T/receive.apple $T/receive.ours $o
# the remote transport: xpc_install_remote_hooks, xpc_receive_remote_msg, xpc_get_attachment_endpoint, the reply message id
clang -w -O0 $D/remote_test.c -o $T/remote_test || rc=1
$T/remote_test > $T/remote.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/remote_test > $T/remote.ours 2> /dev/null; o=$?
oldcrash $T/remote.apple $T/remote.ours
report "remote_test" $T/remote.apple $T/remote.ours $o
# __xpc_pipe_handle_mig and xpc_pipe_routine_forward on real ports
clang -w -O0 $D/mig_test.c -o $T/mig_test || rc=1
$T/mig_test > $T/mig.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/mig_test > $T/mig.ours 2> /dev/null; o=$?
report "mig_test" $T/mig.apple $T/mig.ours $o
# the request of a dictionary that a connection received: its transaction, the reply that takes it over
clang -w -O0 -fblocks $D/request_test.c -o $T/request_test || rc=1
$T/request_test > $T/request.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/request_test > $T/request.ours 2> /dev/null; o=$?
report "request_test" $T/request.apple $T/request.ours $o
# NULL and objects of another type given to getters, setters, retain, copy, equal, hash: a value or the end of the process (each in a forked child)
clang -w -O0 -fblocks $D/misuse_test.c -o $T/misuse_test || rc=1
$T/misuse_test > $T/misuse.apple 2> /dev/null; a=$?
DYLD_LIBRARY_PATH=$T/lib $T/misuse_test > $T/misuse.ours 2> /dev/null; o=$?
report "misuse_test" $T/misuse.apple $T/misuse.ours $o
exit $rc
