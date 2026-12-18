#!/bin/sh
cd "$(dirname "$0")"
make
insmod tsulab.ko
cat /proc/tsulab
rmmod tsulab
dmesg | tail -n 5
