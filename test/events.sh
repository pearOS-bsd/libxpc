#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# events.sh libxpc.dylib   (macOS): a job with LaunchEvents for the notifyd stream gets an event; Apple's library and ours print the same.
D=$(cd "$(dirname "$0")" && pwd); LIB=$1; [ -f "$LIB" ] || { echo "usage: $0 libxpc.dylib"; exit 2; }
T=$(mktemp -d /tmp/pear-xpcev.XXXXXX) || exit 1; T=$(cd $T && pwd -P); dom=gui/$(id -u); rc=0
trap 'launchctl bootout $dom/org.pearos.xpcevent 2>/dev/null; rm -rf $T' EXIT
mkdir $T/lib; cp "$LIB" $T/lib/libxpc.dylib; codesign -f -s - $T/lib/libxpc.dylib || exit 1
clang -w -O1 $D/events_test.c -o $T/events_test || exit 1
run() {	# env dict
	launchctl bootout $dom/org.pearos.xpcevent 2>/dev/null; sleep 1
	cat > $T/e.plist <<P
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>Label</key><string>org.pearos.xpcevent</string>
<key>ProgramArguments</key><array><string>$T/events_test</string></array>
<key>LaunchEvents</key><dict><key>com.apple.notifyd.matching</key><dict><key>org.pearos.event</key><dict><key>Notification</key><string>org.pearos.xpcevent.go</string></dict></dict></dict>
<key>EnvironmentVariables</key><dict>$1</dict>
<key>StandardOutPath</key><string>$T/out</string><key>StandardErrorPath</key><string>$T/err</string></dict></plist>
P
	rm -f $T/out $T/err
	launchctl bootstrap $dom $T/e.plist || { dom=user/$(id -u); launchctl bootstrap $dom $T/e.plist; }
	sleep 1; notifyutil -p org.pearos.xpcevent.go
	for i in 1 2 3 4 5 6 7 8 9 10; do grep -q "^count\|^timeout" $T/out 2>/dev/null && break; sleep 1; done
	cat $T/out 2>/dev/null
}
run "" > $T/apple; run "<key>DYLD_LIBRARY_PATH</key><string>$T/lib</string><key>PEAR_XPC_TRACE</key><string>2</string>" > $T/ours
echo "-- Apple's:"; cat $T/apple; echo "-- ours:"; cat $T/ours; tail -8 $T/err
if grep -q '^event: ' $T/apple && diff $T/apple $T/ours; then echo "== events: same output as Apple's"; else echo "== events: DIFFERENT or no event"; rc=1; fi
exit $rc
