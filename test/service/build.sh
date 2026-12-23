# SPDX-License-Identifier: BSD-2-Clause
# sh build.sh [ENVXML]   ENVXML: contents of the EnvironmentVariables dict of the service
set -e
cd $(dirname $0)
A=App.app; S=$A/Contents/XPCServices/org.pearos.dsvc.xpc/Contents; rm -rf $A; mkdir -p $S/MacOS $A/Contents/MacOS
E=""; [ -n "$1" ] && E="<key>EnvironmentVariables</key><dict>$1</dict>"
sed "s|@ENV@|$E|" Info.plist > $S/Info.plist
cp App-Info.plist $A/Contents/Info.plist
clang -w -O1 svc.c -o $S/MacOS/dsvc
clang -w -O1 client.c -o $A/Contents/MacOS/client
[ -f spy.dylib ] || { clang -w -dynamiclib -fblocks spy.c -o spy.dylib; codesign -f -s - spy.dylib; }
codesign -f -s - $A/Contents/XPCServices/org.pearos.dsvc.xpc
codesign -f -s - $A
echo built
