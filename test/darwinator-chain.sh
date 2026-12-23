#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# On the pearOS lab VM (FreeBSD + darwinator + the Mac's dyld cache): a chain of programs on OUR libxpc in place of the cache's, one process after the other.
#   sh test/darwinator-chain.sh MODE LIBDIR      MODE apple | ours; LIBDIR holds our libxpc.dylib (built with tools/build.sh OUT /root/oss)
# Own launchd tree (d/darwin/launchd) with notifyd, cfprefsd (daemon and agent) and opendirectoryd of d, and a client job that runs foundation_test
# (NSUserDefaults, CFPreferences, NSXPCConnection; built on the Mac by CI).  In MODE ours, launchd gets DYLD_LIBRARY_PATH, so that launchd's children (the daemons
# and the client) all load ours.  dyld 1387 refuses a replacement of libxpc ("cannot override a protected system dylib") unless AMFI allows 0x200
# (AMFI_DYLD_OUTPUT_ALLOW_LIBSYSTEM_OVERRIDE): kern.darwinator.amfi_dyld_extra=0x200 for the run only (darwinator branch feat/xpc-replace), set back to 0 at the end.
# Nothing of other users of the VM is touched: only the processes of this launchd are stopped.  PEAR_XPC_STUBLOG lists the stubs that were called.
M=${1:-ours}; LIB=${2:-/root/xpc-replace/lp}; R=${WORK:-/root/xpc-replace}; C=${DOUT:-/root/cur/dout}; T=${TESTS:-/root/xpc-replace/t}
cd $R || exit 1
rm -f chain-$M.out chain-$M.err chain-$M.log chain-stubs.log
cat > chain-client.plist <<P
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>Label</key><string>org.pearos.xprclient</string><key>RunAtLoad</key><true/>
<key>ProgramArguments</key><array><string>$T/foundation_test</string></array>
<key>EnvironmentVariables</key><dict><key>XPC_WHICH</key><string>1</string></dict>
<key>StandardOutPath</key><string>$R/chain-$M.out</string><key>StandardErrorPath</key><string>$R/chain-$M.err</string>
</dict></plist>
P
if [ $M = ours ]; then ENVV="DYLD_LIBRARY_PATH=$LIB PEAR_XPC_STUBLOG=$R/chain-stubs.log PEAR_XPC_TRACE=1"; else ENVV="X=1"; fi
old=$(sysctl -n kern.darwinator.amfi_dyld_extra); sysctl kern.darwinator.amfi_dyld_extra=0x200 >/dev/null
J=/usr/libexec/pearos/jobs
env $ENVV $C/launchd/launchd $C/notifyd/notifyd $J/com.apple.cfprefsd.xpc.daemon.plist $J/com.apple.cfprefsd.xpc.agent.plist $J/com.apple.opendirectoryd.plist $R/chain-client.plist > chain-$M.log 2>&1 &
LP=$!
sleep ${WAIT:-25}
echo "== $M: processes of this launchd"; ps -axo pid,ppid,command | awk -v p=$LP '$2==p' | cut -c1-120
for c in $(ps -axo pid,ppid | awk -v p=$LP '$2==p{print $1}'); do kill $c 2>/dev/null; done; kill $LP 2>/dev/null
sysctl kern.darwinator.amfi_dyld_extra=$old >/dev/null
echo "== client output"; cat chain-$M.out
echo "== client stderr (first lines)"; head -5 chain-$M.err
echo "== stubs called"; [ -f chain-stubs.log ] && awk -F'\t' '$1 == "first" { print $3, $4 }' chain-stubs.log | sort | uniq -c || echo "(none: no stub was called)"
