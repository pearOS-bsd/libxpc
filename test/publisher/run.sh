# SPDX-License-Identifier: BSD-2-Clause
# sh run.sh: on macOS, the publisher and the subscriber for each pair of Apple's library and ours (DYLD_LIBRARY_PATH=$OURS); the lines of both must be the same
cd $(dirname $0); OURS=${OURS:-$HOME/xpc-d/out}; D=$PWD/work; mkdir -p $D
clang -w -O1 -fblocks pubsub.c -o $D/pubsub && codesign -f -s - --entitlements ents.plist $D/pubsub || exit 1
# its entitlement (com.apple.private.xpc.launchd.event-monitor) is one that AMFI refuses to an ad hoc signature: a GitHub runner kills the program
# at launch, with Apple's library.  Skipped there only (exit 77).
$D/pubsub probe 2>/dev/null; rc=$?
if [ -n "$GITHUB_ACTIONS" ] && [ $rc = 137 ]; then echo "== event publisher: SKIPPED, the runner kills the publisher with Apple's libxpc too (exit 137, com.apple.private.xpc.launchd.event-monitor)"; exit 77; fi
[ $rc = 0 ] || { echo "the publisher program does not run (exit $rc)"; exit 1; }
dom=gui/$(id -u); L=org.pearos.dpubsub
for subl in apple ours; do
  for publ in apple ours; do
    out=$D/out.$subl.$publ; rm -f $out
    env=""; [ $subl = ours ] && env="<key>EnvironmentVariables</key><dict><key>DYLD_LIBRARY_PATH</key><string>$OURS</string></dict>"
    cat > $D/job.plist <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>Label</key><string>$L</string>
<key>ProgramArguments</key><array><string>$D/pubsub</string><string>sub</string><string>$out</string></array>
<key>LaunchEvents</key><dict><key>org.pearos.dpub</key><dict><key>evA</key><dict><key>k</key><string>v</string></dict></dict></dict>
$env</dict></plist>
P
    penv=""; [ $publ = ours ] && penv="<key>EnvironmentVariables</key><dict><key>DYLD_LIBRARY_PATH</key><string>$OURS</string></dict>"
    cat > $D/pubjob.plist <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>Label</key><string>$L.pub</string><key>EventMonitor</key><true/><key>RunAtLoad</key><true/>
<key>ProgramArguments</key><array><string>$D/pubsub</string><string>pub</string><string>$out</string></array>
$penv</dict></plist>
P
    launchctl bootout $dom/$L 2>/dev/null; launchctl bootout $dom/$L.pub 2>/dev/null
    launchctl bootstrap $dom $D/job.plist || { echo "bootstrap failed"; exit 1; }
    launchctl bootstrap $dom $D/pubjob.plist || { echo "bootstrap of the publisher failed"; exit 1; }
    for i in $(seq 1 60); do grep -q "publisher: action 2" $out 2>/dev/null && grep -q "subscriber got evA n=2" $out && break; sleep 1; done
    launchctl bootout $dom/$L.pub 2>/dev/null; launchctl bootout $dom/$L 2>/dev/null
    awk '/publisher: new subscription/ { n++ } n < 2' $out > $out.1
    echo "== subscriber $subl, publisher $publ"; sort $out.1
  done
done
