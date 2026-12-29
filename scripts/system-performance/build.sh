#!/bin/sh
# build.sh -- sysbench.exe and the two processes it starts.
set -e
cd "$(dirname "$0")"
CC=x86_64-w64-mingw32-gcc
$CC -O2 -Wall -o sysbench.exe sysbench.c -liphlpapi -lws2_32
$CC -O2 -Wall -o child.exe child.c
$CC -O2 -Wall -DGUI -o childgui.exe child.c
