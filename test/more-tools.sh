#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# more-tools.sh libxpc.dylib: more of Apple's tools, each once with Apple's libxpc and once with ours in its place; prints which ones differ.
# Copies of the tools signed ad hoc (so that DYLD_LIBRARY_PATH applies).  Not a gate: a tool may say different things for other reasons.
LIB=$1; T=$(mktemp -d /tmp/pear-xpc2.XXXXXX); trap 'rm -rf $T' EXIT
mkdir $T/lib; cp $LIB $T/lib/libxpc.dylib; codesign -f -s - $T/lib/libxpc.dylib
n=0; bad=0
run() {	# name, command
	name=$1; shift
	p=$(command -v $name) || return
	cp $p $T/$name 2>/dev/null && codesign -f -s - $T/$name 2>/dev/null || return
	( cd $T; "$T/$name" "$@" > $T/a.out 2>&1; echo "exit $?" >> $T/a.out )
	( cd $T; DYLD_LIBRARY_PATH=$T/lib PEAR_XPC_TRACE=1 DYLD_PRINT_LIBRARIES=1 "$T/$name" "$@" > $T/o.raw 2>&1; echo "exit $?" >> $T/o.raw )
	grep -q "$T/lib/libxpc.dylib" $T/o.raw || echo "   ($name did not load ours)"
	grep -v '^dyld\[' $T/o.raw | grep -v '^libxpc:' > $T/o.out; grep -h '^libxpc:' $T/o.raw | sort | uniq -c > $T/o.trace
	n=$((n+1))
	if cmp -s $T/a.out $T/o.out; then echo "same   $name $*"; else bad=$((bad+1)); echo "DIFFER $name $*"; diff $T/a.out $T/o.out | head -6; cat $T/o.trace; fi
}
run sw_vers
run id
run uname -a
run scutil --get ComputerName
run dscl . -read /Users/$(id -un) UniqueID
run dscacheutil -q user -a name $(id -un)
run launchctl list
run launchctl print system
run security list-keychains
run notifyutil -g com.apple.system.timezone
run plutil -p /System/Library/CoreServices/SystemVersion.plist
run defaults read -g AppleLocale
run mdutil -s /
run pmset -g
run networksetup -listallnetworkservices
run diskutil list
run system_profiler SPSoftwareDataType
run lsregister -dump
run ps -ax
run date
echo "$bad of $n differ"
