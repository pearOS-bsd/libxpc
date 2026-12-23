# SPDX-License-Identifier: BSD-2-Clause
# sh run4.sh: the four pairs of client and XPC service (Apple's libxpc and ours, DYLD_LIBRARY_PATH=$OURS); every pair prints the same
cd $(dirname $0); OURS=${OURS:-$HOME/xpc-d/out}
for svc in apple ours; do
  if [ $svc = ours ]; then sh build.sh "<key>DYLD_LIBRARY_PATH</key><string>$OURS</string><key>DSVC_ERR</key><string>/tmp/dsvc.err</string><key>PEAR_XPC_TRACE</key><string>2</string>" >/dev/null; else sh build.sh >/dev/null; fi
  for cl in apple ours; do
    echo "== client $cl, service $svc"
    if [ $cl = ours ]; then DYLD_LIBRARY_PATH=$OURS T=${T:-25} sh run.sh; else T=${T:-25} sh run.sh; fi 2>&1
  done
done
