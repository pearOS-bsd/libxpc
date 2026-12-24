# SPDX-License-Identifier: BSD-2-Clause
cd $(dirname $0)
App.app/Contents/MacOS/client "$@" & p=$!
( sleep ${T:-60}; kill $p 2>/dev/null ) & k=$!
wait $p 2>/dev/null; kill $k 2>/dev/null; wait $k 2>/dev/null
