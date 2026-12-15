#!/bin/sh
# Runs wiredump on macOS against Apple's libxpc. Changes nothing but a launchd job of the current user that it removes again.
set -x
D=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d /tmp/pear-xpc.XXXXXX)
clang -w -fno-objc-arc $D/wiredump.c -o $T/wiredump || exit 1
$T/wiredump launchd
cat > $T/j.plist <<P
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>Label</key><string>org.pearos.wiredump</string>
<key>ProgramArguments</key><array><string>$T/wiredump</string><string>server</string><string>org.pearos.wiredump</string></array>
<key>MachServices</key><dict><key>org.pearos.wiredump</key><true/></dict>
<key>StandardOutPath</key><string>$T/server.log</string></dict></plist>
P
dom=gui/$(id -u); launchctl bootstrap $dom $T/j.plist || { dom=user/$(id -u); launchctl bootstrap $dom $T/j.plist; }
$T/wiredump client org.pearos.wiredump
sleep 6
cat $T/server.log
launchctl bootout $dom/org.pearos.wiredump
rm -rf $T
