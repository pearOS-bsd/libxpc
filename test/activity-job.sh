#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# activity-job.sh DIR [LIBDIR]  runs DIR/act as a RunAtLoad launchd job of the user, with Apple's libxpc or (LIBDIR given) ours; prints its output.
D=$1; L=$2; id=$(id -u); dom=gui/$id; lab=org.pearos.acttest$$
launchctl print $dom >/dev/null 2>&1 || dom=user/$id
env=""; [ -n "$L" ] && env="<key>EnvironmentVariables</key><dict><key>DYLD_LIBRARY_PATH</key><string>$L</string><key>PEAR_XPC_TRACE</key><string>1</string></dict>"
[ -n "$SPY" ] && env="<key>EnvironmentVariables</key><dict><key>DYLD_INSERT_LIBRARIES</key><string>$SPY</string></dict>"
cat > $D/job.plist <<P
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>Label</key><string>$lab</string><key>ProgramArguments</key><array><string>$D/act</string><string>${SECS:-25}</string></array>
<key>RunAtLoad</key><true/><key>StandardOutPath</key><string>$D/job.out</string><key>StandardErrorPath</key><string>$D/job.err</string>$env</dict></plist>
P
rm -f $D/job.out $D/job.err
launchctl bootstrap $dom $D/job.plist || exit 1
sleep $((${SECS:-25}+4)); cat $D/job.out; cat $D/job.err | grep -v "^\s*$" | head -${LINES_ERR:-400}
launchctl bootout $dom/$lab 2>/dev/null
