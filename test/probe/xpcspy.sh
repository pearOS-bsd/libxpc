#!/bin/sh
# xpcspy.sh DIR   builds the spy next to DIR/act and runs the activity job with it
D=$1; clang -w -dynamiclib -fblocks test/probe/xpcspy.c -o $D/xpcspy.dylib && codesign -f -s - $D/xpcspy.dylib
