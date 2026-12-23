#!/bin/sh
# logrun.sh DIR  runs the activity job and streams the os_log of the activity machinery (client and dasd) into DIR/log.txt
D=$1
/usr/bin/log stream --level debug --style compact --predicate 'subsystem == "com.apple.xpc.activity" OR process == "dasd" OR eventMessage CONTAINS "com.pearos.test"' > $D/log.txt 2>&1 &
lp=$!
sleep 2
SECS=${SECS:-20} sh $D/test/activity-job.sh $D
kill $lp
