#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause
# activity-names.sh DIR LIBDIR: activity_names_test with Apple's libxpc and with ours (DYLD_LIBRARY_PATH=LIBDIR), diff of the output
D=$1; L=$2
clang -w -O1 $D/test/activity_names_test.c -o $D/actn || exit 1
$D/actn > $D/actn.apple 2>&1
DYLD_LIBRARY_PATH=$L $D/actn > $D/actn.ours 2>&1
cat $D/actn.apple; echo ----; diff $D/actn.apple $D/actn.ours && echo SAME
